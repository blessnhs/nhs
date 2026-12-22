#include "Win32DirectX.h"
#include "Win32API.h"
#include "../AUDIO/ac97.h"
#include "../AUDIO/hda.h"
#include "../USB/usb_audio.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Window.h"
#include "../Graphics.h"
#include "../Synchronization.h"
#include "../DebugLog.h"

#define DX_MAX_SURFACES   16
#define DX_MAX_PALETTES   8
#define DX_MAX_CLIPPERS   4
#define DX_MAX_DSBUFFERS  16

typedef struct W32_DD_OBJ        W32_DD_OBJ;
typedef struct W32_DDSURF_OBJ    W32_DDSURF_OBJ;
typedef struct W32_DDPAL_OBJ     W32_DDPAL_OBJ;
typedef struct W32_DDCLIP_OBJ    W32_DDCLIP_OBJ;
typedef struct W32_DS_OBJ        W32_DS_OBJ;
typedef struct W32_DSBUF_OBJ     W32_DSBUF_OBJ;
typedef struct W32_DI_OBJ        W32_DI_OBJ;
typedef struct W32_DIDEV_OBJ     W32_DIDEV_OBJ;

typedef struct {
    void* lpVtbl;
    int   refCount;
    DWORD caps;
    DWORD entriesJG[256];      // Precomputed 32-bit JG OS RGB(r,g,b)
    W32_PALETTEENTRY entries[256];
    W32_DD_OBJ* ownerDD;
} W32_DDPAL_IMPL;

typedef struct {
    void*    lpVtbl;
    int      refCount;
    W32_HWND hwnd;
} W32_DDCLIP_IMPL;

typedef struct W32_DDSURF_IMPL {
    void*    lpVtbl;
    int      refCount;
    BOOL     used;
    DWORD    caps;
    int      width;
    int      height;
    int      bpp;              // 8, 16, or 32
    int      pitch;
    BYTE*    pixels;
    BOOL     hasSrcKey;
    DWORD    srcKeyLow;
    DWORD    srcKeyHigh;
    W32_DDPAL_IMPL*  palette;
    W32_DDCLIP_IMPL* clipper;
    struct W32_DDSURF_IMPL* backBuffer;
    W32_DD_OBJ* ownerDD;
} W32_DDSURF_IMPL;

struct W32_DD_OBJ {
    void*    lpVtbl;
    int      refCount;
    WIN32_PROCESS* ownerProc;
    W32_HWND hwnd;
    DWORD    coopFlags;
    int      dispW;
    int      dispH;
    int      dispBpp;
    W32_DDSURF_IMPL* primary;
};

typedef struct {
    void*  lpVtbl;
    int    refCount;
    BOOL   used;
    DWORD  flags;
    DWORD  size;
    BYTE*  data;
    BOOL   playing;
    BOOL   looping;
    QWORD  playStartTick;
    DWORD  playCursor;
    int    volume;
    int    pan;
    DWORD  freq;
    W32_WAVEFORMATEX fmt;
} W32_DSBUF_IMPL;

struct W32_DS_OBJ {
    void* lpVtbl;
    int   refCount;
    WIN32_PROCESS* ownerProc;
    W32_HWND hwnd;
};

struct W32_DIDEV_OBJ {
    void* lpVtbl;
    int   refCount;
    int   devKind; // 1=keyboard, 2=mouse
    WIN32_PROCESS* ownerProc;
};

struct W32_DI_OBJ {
    void* lpVtbl;
    int   refCount;
    WIN32_PROCESS* ownerProc;
};

typedef struct {
    W32_DD_OBJ*     ddObj;
    W32_DDSURF_IMPL surfaces[DX_MAX_SURFACES];
    W32_DDPAL_IMPL  palettes[DX_MAX_PALETTES];
    W32_DDCLIP_IMPL clippers[DX_MAX_CLIPPERS];
    W32_DS_OBJ*     dsObj;
    W32_DSBUF_IMPL  dsBufs[DX_MAX_DSBUFFERS];
    W32_DI_OBJ*     diObj;
    W32_DIDEV_OBJ   diDevs[2];
    DWORD           mmPeriodMs;
} WIN32_DX_STATE;

static WIN32_DX_STATE* dx_get_state(WIN32_PROCESS* pProc)
{
    if (!pProc) return NULL;
    if (!pProc->dxState)
    {
        WIN32_DX_STATE* st = (WIN32_DX_STATE*)AllocateMemory(sizeof(WIN32_DX_STATE));
        if (!st) return NULL;
        MemSet(st, 0, sizeof(WIN32_DX_STATE));
        pProc->dxState = st;
    }
    return (WIN32_DX_STATE*)pProc->dxState;
}

void Win32_CleanupDirectX(WIN32_PROCESS* pProc)
{
    if (!pProc || !pProc->dxState) return;
    WIN32_DX_STATE* st = (WIN32_DX_STATE*)pProc->dxState;
    int i;
    for (i = 0; i < DX_MAX_SURFACES; i++)
    {
        if (st->surfaces[i].pixels)
        {
            FreeMemory(st->surfaces[i].pixels);
            st->surfaces[i].pixels = NULL;
        }
    }
    for (i = 0; i < DX_MAX_DSBUFFERS; i++)
    {
        if (st->dsBufs[i].data)
        {
            FreeMemory(st->dsBufs[i].data);
            st->dsBufs[i].data = NULL;
        }
    }
    if (st->ddObj) FreeMemory(st->ddObj);
    if (st->dsObj) FreeMemory(st->dsObj);
    if (st->diObj) FreeMemory(st->diObj);
    FreeMemory(st);
    pProc->dxState = NULL;
}

// ============================================================================
// Fast Present: DirectDraw Surface -> JG OS Window Framebuffer (8bpp / 32bpp)
// ============================================================================
static void dd_present_surface(W32_DDSURF_IMPL* pSurf)
{
    if (!pSurf || !pSurf->pixels || !pSurf->ownerDD) return;
    W32_DD_OBJ* pDD = pSurf->ownerDD;
    WIN32_PROCESS* pProc = pDD->ownerProc;
    if (!pProc) return;

    W32_HWND targetHwnd = pDD->hwnd;
    if (pSurf->clipper && pSurf->clipper->hwnd)
        targetHwnd = pSurf->clipper->hwnd;

    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, targetHwnd);
    if (!pWin || pWin->isChild || pWin->jgWinId == WINDOW_INVALIDID)
    {
        // Fallback: first top-level window of this process
        int i;
        for (i = 0; i < WIN32_MAX_WINDOWS; i++)
        {
            if (pProc->windows[i].used && !pProc->windows[i].isChild &&
                pProc->windows[i].jgWinId != WINDOW_INVALIDID)
            {
                pWin = &pProc->windows[i];
                break;
            }
        }
    }
    if (!pWin || pWin->jgWinId == WINDOW_INVALIDID) return;

    WINDOW* pstJgWin = GetWindowWithWindowLock(pWin->jgWinId);
    if (!pstJgWin) return;
    if (!pstJgWin->pstWindowBuffer)
    {
        Unlock(&pstJgWin->stLock);
        return;
    }

    int winW = GetRectangleWidth(&pstJgWin->stArea);
    int winH = GetRectangleHeight(&pstJgWin->stArea);
    int dstOffX = 2;
    int dstOffY = WINDOW_TITLEBAR_HEIGHT;
    int availW = winW - 4;
    int availH = winH - WINDOW_TITLEBAR_HEIGHT - 2;
    if (availW <= 0 || availH <= 0)
    {
        Unlock(&pstJgWin->stLock);
        return;
    }

    int copyW = (pSurf->width < availW) ? pSurf->width : availW;
    int copyH = (pSurf->height < availH) ? pSurf->height : availH;
    COLOR* dstBase = pstJgWin->pstWindowBuffer;

    if (pSurf->bpp == 8)
    {
        DWORD defaultPal[256];
        DWORD* pal = NULL;
        if (pSurf->palette)
        {
            pal = pSurf->palette->entriesJG;
        }
        else
        {
            int c;
            for (c = 0; c < 256; c++) defaultPal[c] = RGB(c, c, c);
            pal = defaultPal;
        }

        int y, x;
        for (y = 0; y < copyH; y++)
        {
            const BYTE* srcRow = pSurf->pixels + (QWORD)y * pSurf->pitch;
            COLOR* dstRow = dstBase + (QWORD)(dstOffY + y) * winW + dstOffX;
            for (x = 0; x < copyW; x++)
                dstRow[x] = pal[srcRow[x]];
        }
    }
    else if (pSurf->bpp == 16)
    {
        int y, x;
        for (y = 0; y < copyH; y++)
        {
            const WORD* srcRow = (const WORD*)(pSurf->pixels + (QWORD)y * pSurf->pitch);
            COLOR* dstRow = dstBase + (QWORD)(dstOffY + y) * winW + dstOffX;
            for (x = 0; x < copyW; x++)
            {
                WORD px = srcRow[x];
                BYTE r5 = (BYTE)((px >> 11) & 0x1F);
                BYTE g6 = (BYTE)((px >> 5)  & 0x3F);
                BYTE b5 = (BYTE)(px & 0x1F);
                BYTE r = (BYTE)((r5 << 3) | (r5 >> 2));
                BYTE g = (BYTE)((g6 << 2) | (g6 >> 4));
                BYTE b = (BYTE)((b5 << 3) | (b5 >> 2));
                dstRow[x] = RGB(r, g, b);
            }
        }
    }
    else // 32-bit X8R8G8B8 (matches JG OS COLOR 0x00RRGGBB directly!)
    {
        int y;
        for (y = 0; y < copyH; y++)
        {
            const DWORD* srcRow = (const DWORD*)(pSurf->pixels + (QWORD)y * pSurf->pitch);
            COLOR* dstRow = dstBase + (QWORD)(dstOffY + y) * winW + dstOffX;
            MemCpy(dstRow, srcRow, copyW * 4);
        }
    }

    Unlock(&pstJgWin->stLock);
    UpdateScreenByID(pWin->jgWinId);
}

// ============================================================================
// IDirectDrawPalette COM Implementation
// ============================================================================
static W32_HRESULT WIN32_ABI ddp_QueryInterface(W32_DDPAL_IMPL* self, const W32_GUID* riid, void** ppv)
{ (void)riid; if (ppv) { *ppv = self; self->refCount++; } return DD_OK; }
static DWORD WIN32_ABI ddp_AddRef(W32_DDPAL_IMPL* self) { return (DWORD)(++self->refCount); }
static DWORD WIN32_ABI ddp_Release(W32_DDPAL_IMPL* self) { if (self->refCount > 0) self->refCount--; return (DWORD)self->refCount; }
static W32_HRESULT WIN32_ABI ddp_GetCaps(W32_DDPAL_IMPL* self, DWORD* lpdwCaps)
{ if (lpdwCaps) *lpdwCaps = self->caps; return DD_OK; }
static W32_HRESULT WIN32_ABI ddp_GetEntries(W32_DDPAL_IMPL* self, DWORD dwFlags, DWORD dwBase, DWORD dwNum, W32_PALETTEENTRY* lpEnt)
{
    (void)dwFlags;
    if (!lpEnt || dwBase >= 256) return DDERR_INVALIDPARAMS;
    DWORD i;
    for (i = 0; i < dwNum && (dwBase + i) < 256; i++)
        lpEnt[i] = self->entries[dwBase + i];
    return DD_OK;
}
static W32_HRESULT WIN32_ABI ddp_Initialize(W32_DDPAL_IMPL* self, void* lpDD, DWORD flags, W32_PALETTEENTRY* lpEnt)
{ (void)self; (void)lpDD; (void)flags; (void)lpEnt; return DD_OK; }
static W32_HRESULT WIN32_ABI ddp_SetEntries(W32_DDPAL_IMPL* self, DWORD dwFlags, DWORD dwStart, DWORD dwCount, const W32_PALETTEENTRY* lpEnt)
{
    (void)dwFlags;
    if (!lpEnt || dwStart >= 256) return DDERR_INVALIDPARAMS;
    DWORD i;
    for (i = 0; i < dwCount && (dwStart + i) < 256; i++)
    {
        self->entries[dwStart + i] = lpEnt[i];
        self->entriesJG[dwStart + i] = RGB(lpEnt[i].peRed, lpEnt[i].peGreen, lpEnt[i].peBlue);
    }
    if (self->ownerDD && self->ownerDD->primary && self->ownerDD->primary->palette == self)
        dd_present_surface(self->ownerDD->primary);
    return DD_OK;
}

static void* gs_vDDPalVtbl[] = {
    (void*)ddp_QueryInterface,
    (void*)ddp_AddRef,
    (void*)ddp_Release,
    (void*)ddp_GetCaps,
    (void*)ddp_GetEntries,
    (void*)ddp_Initialize,
    (void*)ddp_SetEntries
};

// ============================================================================
// IDirectDrawClipper COM Implementation
// ============================================================================
static W32_HRESULT WIN32_ABI ddc_QueryInterface(W32_DDCLIP_IMPL* self, const W32_GUID* riid, void** ppv)
{ (void)riid; if (ppv) { *ppv = self; self->refCount++; } return DD_OK; }
static DWORD WIN32_ABI ddc_AddRef(W32_DDCLIP_IMPL* self) { return (DWORD)(++self->refCount); }
static DWORD WIN32_ABI ddc_Release(W32_DDCLIP_IMPL* self) { if (self->refCount > 0) self->refCount--; return (DWORD)self->refCount; }
static W32_HRESULT WIN32_ABI ddc_GetClipList(W32_DDCLIP_IMPL* self, const W32_RECT* r, void* l, DWORD* s)
{ (void)self;(void)r;(void)l; if (s) *s = 0; return DD_OK; }
static W32_HRESULT WIN32_ABI ddc_GetHWnd(W32_DDCLIP_IMPL* self, W32_HWND* lphWnd)
{ if (lphWnd) *lphWnd = self->hwnd; return DD_OK; }
static W32_HRESULT WIN32_ABI ddc_Initialize(W32_DDCLIP_IMPL* self, void* dd, DWORD f)
{ (void)self;(void)dd;(void)f; return DD_OK; }
static W32_HRESULT WIN32_ABI ddc_IsClipListChanged(W32_DDCLIP_IMPL* self, W32_BOOL* ch)
{ (void)self; if (ch) *ch = 0; return DD_OK; }
static W32_HRESULT WIN32_ABI ddc_SetClipList(W32_DDCLIP_IMPL* self, void* l, DWORD f)
{ (void)self;(void)l;(void)f; return DD_OK; }
static W32_HRESULT WIN32_ABI ddc_SetHWnd(W32_DDCLIP_IMPL* self, DWORD flags, W32_HWND hwnd)
{ (void)flags; self->hwnd = hwnd; return DD_OK; }

static void* gs_vDDClipVtbl[] = {
    (void*)ddc_QueryInterface,
    (void*)ddc_AddRef,
    (void*)ddc_Release,
    (void*)ddc_GetClipList,
    (void*)ddc_GetHWnd,
    (void*)ddc_Initialize,
    (void*)ddc_IsClipListChanged,
    (void*)ddc_SetClipList,
    (void*)ddc_SetHWnd
};

// ============================================================================
// IDirectDrawSurface COM Implementation (Exact Windows SDK vtable order!)
// ============================================================================
static W32_HRESULT WIN32_ABI dds_QueryInterface(W32_DDSURF_IMPL* self, const W32_GUID* riid, void** ppv)
{ (void)riid; if (ppv) { *ppv = self; self->refCount++; } return DD_OK; }
static DWORD WIN32_ABI dds_AddRef(W32_DDSURF_IMPL* self) { return (DWORD)(++self->refCount); }
static DWORD WIN32_ABI dds_Release(W32_DDSURF_IMPL* self) { if (self->refCount > 0) self->refCount--; return (DWORD)self->refCount; }
static W32_HRESULT WIN32_ABI dds_AddAttachedSurface(W32_DDSURF_IMPL* self, W32_DDSURF_IMPL* pAttach)
{ self->backBuffer = pAttach; return DD_OK; }
static W32_HRESULT WIN32_ABI dds_AddOverlayDirtyRect(W32_DDSURF_IMPL* self, W32_RECT* r) { (void)self;(void)r; return DD_OK; }

static W32_HRESULT WIN32_ABI dds_Blt(W32_DDSURF_IMPL* self, W32_RECT* lpDestRect,
                                     W32_DDSURF_IMPL* lpSrc, W32_RECT* lpSrcRect,
                                     DWORD dwFlags, W32_DDBLTFX* lpBltFx)
{
    if (!self || !self->pixels) return DDERR_INVALIDPARAMS;
    int dx0 = lpDestRect ? lpDestRect->left   : 0;
    int dy0 = lpDestRect ? lpDestRect->top    : 0;
    int dx1 = lpDestRect ? lpDestRect->right  : self->width;
    int dy1 = lpDestRect ? lpDestRect->bottom : self->height;
    if (dx0 < 0) dx0 = 0;
    if (dy0 < 0) dy0 = 0;
    if (dx1 > self->width) dx1 = self->width;
    if (dy1 > self->height) dy1 = self->height;
    if (dx0 >= dx1 || dy0 >= dy1) return DD_OK;

    if ((dwFlags & DDBLT_COLORFILL) && lpBltFx)
    {
        DWORD fill = lpBltFx->dwFillColor;
        int y, x;
        for (y = dy0; y < dy1; y++)
        {
            if (self->bpp == 8)
                MemSet(self->pixels + (QWORD)y * self->pitch + dx0, (BYTE)(fill & 0xFF), dx1 - dx0);
            else if (self->bpp == 32)
            {
                DWORD* row = (DWORD*)(self->pixels + (QWORD)y * self->pitch);
                for (x = dx0; x < dx1; x++) row[x] = fill;
            }
            else if (self->bpp == 16)
            {
                WORD* row = (WORD*)(self->pixels + (QWORD)y * self->pitch);
                for (x = dx0; x < dx1; x++) row[x] = (WORD)(fill & 0xFFFF);
            }
        }
    }
    else if (lpSrc && lpSrc->pixels)
    {
        int sx0 = lpSrcRect ? lpSrcRect->left   : 0;
        int sy0 = lpSrcRect ? lpSrcRect->top    : 0;
        int sx1 = lpSrcRect ? lpSrcRect->right  : lpSrc->width;
        int sy1 = lpSrcRect ? lpSrcRect->bottom : lpSrc->height;
        int sw = sx1 - sx0, sh = sy1 - sy0;
        int dw = dx1 - dx0, dh = dy1 - dy0;
        if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return DD_OK;
        BOOL useKey = ((dwFlags & DDBLT_KEYSRC) && lpSrc->hasSrcKey) ? TRUE : FALSE;

        int y, x;
        for (y = 0; y < dh; y++)
        {
            int sy = sy0 + (y * sh) / dh;
            if (sy < 0 || sy >= lpSrc->height) continue;
            if (self->bpp == 8 && lpSrc->bpp == 8)
            {
                const BYTE* srow = lpSrc->pixels + (QWORD)sy * lpSrc->pitch;
                BYTE* drow = self->pixels + (QWORD)(dy0 + y) * self->pitch + dx0;
                if (sw == dw && !useKey && sx0 >= 0 && sx0 + dw <= lpSrc->width)
                {
                    MemCpy(drow, srow + sx0, dw);
                }
                else
                {
                    for (x = 0; x < dw; x++)
                    {
                        int sx = sx0 + (x * sw) / dw;
                        if (sx < 0 || sx >= lpSrc->width) continue;
                        BYTE px = srow[sx];
                        if (useKey && px >= lpSrc->srcKeyLow && px <= lpSrc->srcKeyHigh) continue;
                        drow[x] = px;
                    }
                }
            }
            else if (self->bpp == 16 && lpSrc->bpp == 16)
            {
                const WORD* srow = (const WORD*)(lpSrc->pixels + (QWORD)sy * lpSrc->pitch);
                WORD* drow = (WORD*)(self->pixels + (QWORD)(dy0 + y) * self->pitch) + dx0;
                if (sw == dw && !useKey && sx0 >= 0 && sx0 + dw <= lpSrc->width)
                {
                    MemCpy(drow, srow + sx0, dw * 2);
                }
                else
                {
                    for (x = 0; x < dw; x++)
                    {
                        int sx = sx0 + (x * sw) / dw;
                        if (sx < 0 || sx >= lpSrc->width) continue;
                        WORD px = srow[sx];
                        if (useKey && px >= lpSrc->srcKeyLow && px <= lpSrc->srcKeyHigh) continue;
                        drow[x] = px;
                    }
                }
            }
            else if (self->bpp == 32 && lpSrc->bpp == 32)
            {
                const DWORD* srow = (const DWORD*)(lpSrc->pixels + (QWORD)sy * lpSrc->pitch);
                DWORD* drow = (DWORD*)(self->pixels + (QWORD)(dy0 + y) * self->pitch) + dx0;
                if (sw == dw && !useKey && sx0 >= 0 && sx0 + dw <= lpSrc->width)
                {
                    MemCpy(drow, srow + sx0, dw * 4);
                }
                else
                {
                    for (x = 0; x < dw; x++)
                    {
                        int sx = sx0 + (x * sw) / dw;
                        if (sx < 0 || sx >= lpSrc->width) continue;
                        DWORD px = srow[sx];
                        if (useKey && px >= lpSrc->srcKeyLow && px <= lpSrc->srcKeyHigh) continue;
                        drow[x] = px;
                    }
                }
            }
        }
    }

    if (self->caps & DDSCAPS_PRIMARYSURFACE)
        dd_present_surface(self);
    return DD_OK;
}

static W32_HRESULT WIN32_ABI dds_BltBatch(W32_DDSURF_IMPL* self, void* a, DWORD b, DWORD c)
{ (void)self;(void)a;(void)b;(void)c; return DD_OK; }

static W32_HRESULT WIN32_ABI dds_BltFast(W32_DDSURF_IMPL* self, DWORD dwX, DWORD dwY,
                                         W32_DDSURF_IMPL* lpSrc, W32_RECT* lpSrcRect, DWORD dwTrans)
{
    if (!self || !lpSrc) return DDERR_INVALIDPARAMS;
    int sw = lpSrcRect ? (lpSrcRect->right - lpSrcRect->left) : lpSrc->width;
    int sh = lpSrcRect ? (lpSrcRect->bottom - lpSrcRect->top) : lpSrc->height;
    W32_RECT dr = { (int)dwX, (int)dwY, (int)dwX + sw, (int)dwY + sh };
    DWORD flags = (dwTrans & DDBLTFAST_SRCCOLORKEY) ? DDBLT_KEYSRC : 0;
    return dds_Blt(self, &dr, lpSrc, lpSrcRect, flags, NULL);
}

static W32_HRESULT WIN32_ABI dds_DeleteAttachedSurface(W32_DDSURF_IMPL* self, DWORD f, W32_DDSURF_IMPL* s)
{ (void)f; if (self->backBuffer == s) self->backBuffer = NULL; return DD_OK; }
static W32_HRESULT WIN32_ABI dds_EnumAttachedSurfaces(W32_DDSURF_IMPL* self, void* ctx, void* cb)
{ (void)self;(void)ctx;(void)cb; return DD_OK; }
static W32_HRESULT WIN32_ABI dds_EnumOverlayZOrders(W32_DDSURF_IMPL* self, DWORD f, void* ctx, void* cb)
{ (void)self;(void)f;(void)ctx;(void)cb; return DD_OK; }

static W32_HRESULT WIN32_ABI dds_Flip(W32_DDSURF_IMPL* self, W32_DDSURF_IMPL* lpOverride, DWORD dwFlags)
{
    (void)dwFlags;
    if (!self) return DDERR_INVALIDPARAMS;
    W32_DDSURF_IMPL* back = lpOverride ? lpOverride : self->backBuffer;
    if (back && back->pixels && self->pixels && back->pitch == self->pitch && back->height == self->height)
    {
        MemCpy(self->pixels, back->pixels, (int)((QWORD)self->pitch * self->height));
    }
    dd_present_surface(self);
    return DD_OK;
}

static W32_HRESULT WIN32_ABI dds_GetAttachedSurface(W32_DDSURF_IMPL* self, W32_DDSCAPS* lpCaps, W32_DDSURF_IMPL** lplpAttached)
{
    (void)lpCaps;
    if (!self || !lplpAttached) return DDERR_INVALIDPARAMS;
    if (!self->backBuffer) return DDERR_NOTFOUND;
    *lplpAttached = self->backBuffer;
    self->backBuffer->refCount++;
    return DD_OK;
}

static W32_HRESULT WIN32_ABI dds_GetBltStatus(W32_DDSURF_IMPL* self, DWORD f) { (void)self;(void)f; return DD_OK; }
static W32_HRESULT WIN32_ABI dds_GetCaps(W32_DDSURF_IMPL* self, W32_DDSCAPS* lpCaps)
{ if (lpCaps) lpCaps->dwCaps = self->caps; return DD_OK; }
static W32_HRESULT WIN32_ABI dds_GetClipper(W32_DDSURF_IMPL* self, W32_DDCLIP_IMPL** pp)
{ if (pp) *pp = self->clipper; return self->clipper ? DD_OK : DDERR_NOTFOUND; }
static W32_HRESULT WIN32_ABI dds_GetColorKey(W32_DDSURF_IMPL* self, DWORD f, W32_DDCOLORKEY* ck)
{ (void)f; if (ck) { ck->dwColorSpaceLowValue = self->srcKeyLow; ck->dwColorSpaceHighValue = self->srcKeyHigh; } return DD_OK; }
static W32_HRESULT WIN32_ABI dds_GetDC(W32_DDSURF_IMPL* self, W32_HDC* lphDC)
{ (void)self; if (lphDC) *lphDC = NULL; return DDERR_UNSUPPORTED; }
static W32_HRESULT WIN32_ABI dds_GetFlipStatus(W32_DDSURF_IMPL* self, DWORD f) { (void)self;(void)f; return DD_OK; }
static W32_HRESULT WIN32_ABI dds_GetOverlayPosition(W32_DDSURF_IMPL* self, int* x, int* y)
{ (void)self; if (x) *x = 0; if (y) *y = 0; return DD_OK; }
static W32_HRESULT WIN32_ABI dds_GetPalette(W32_DDSURF_IMPL* self, W32_DDPAL_IMPL** pp)
{ if (pp) *pp = self->palette; return self->palette ? DD_OK : DDERR_NOTFOUND; }

static void dds_fill_pixel_format(W32_DDSURF_IMPL* self, W32_DDPIXELFORMAT* pf)
{
    MemSet(pf, 0, sizeof(W32_DDPIXELFORMAT));
    pf->dwSize = sizeof(W32_DDPIXELFORMAT);
    pf->dwRGBBitCount = (DWORD)self->bpp;
    if (self->bpp == 8)
    {
        pf->dwFlags = DDPF_RGB | DDPF_PALETTEINDEXED8;
    }
    else if (self->bpp == 16)
    {
        pf->dwFlags = DDPF_RGB;
        pf->dwRBitMask = 0xF800; pf->dwGBitMask = 0x07E0; pf->dwBBitMask = 0x001F;
    }
    else
    {
        pf->dwFlags = DDPF_RGB;
        pf->dwRBitMask = 0x00FF0000; pf->dwGBitMask = 0x0000FF00; pf->dwBBitMask = 0x000000FF;
    }
}

static W32_HRESULT WIN32_ABI dds_GetPixelFormat(W32_DDSURF_IMPL* self, W32_DDPIXELFORMAT* lpPF)
{
    if (!lpPF) return DDERR_INVALIDPARAMS;
    dds_fill_pixel_format(self, lpPF);
    return DD_OK;
}

static W32_HRESULT WIN32_ABI dds_GetSurfaceDesc(W32_DDSURF_IMPL* self, W32_DDSURFACEDESC* lpDesc)
{
    if (!lpDesc) return DDERR_INVALIDPARAMS;
    lpDesc->dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT;
    lpDesc->dwWidth = (DWORD)self->width;
    lpDesc->dwHeight = (DWORD)self->height;
    lpDesc->lPitch = self->pitch;
    lpDesc->ddsCaps.dwCaps = self->caps;
    dds_fill_pixel_format(self, &lpDesc->ddpfPixelFormat);
    return DD_OK;
}

static W32_HRESULT WIN32_ABI dds_Initialize(W32_DDSURF_IMPL* self, void* dd, W32_DDSURFACEDESC* d)
{ (void)self;(void)dd;(void)d; return DD_OK; }
static W32_HRESULT WIN32_ABI dds_IsLost(W32_DDSURF_IMPL* self) { (void)self; return DD_OK; }

static W32_HRESULT WIN32_ABI dds_Lock(W32_DDSURF_IMPL* self, W32_RECT* lpDestRect,
                                      W32_DDSURFACEDESC* lpDesc, DWORD dwFlags, W32_HANDLE hEvent)
{
    (void)dwFlags; (void)hEvent;
    if (!self || !self->pixels || !lpDesc) return DDERR_INVALIDPARAMS;
    dds_GetSurfaceDesc(self, lpDesc);
    lpDesc->dwFlags |= DDSD_LPSURFACE;
    if (lpDestRect)
    {
        int bppBytes = self->bpp / 8;
        lpDesc->lpSurface = self->pixels + (QWORD)lpDestRect->top * self->pitch + (QWORD)lpDestRect->left * bppBytes;
    }
    else
    {
        lpDesc->lpSurface = self->pixels;
    }
    return DD_OK;
}

static W32_HRESULT WIN32_ABI dds_ReleaseDC(W32_DDSURF_IMPL* self, W32_HDC hDC) { (void)self;(void)hDC; return DD_OK; }
static W32_HRESULT WIN32_ABI dds_Restore(W32_DDSURF_IMPL* self) { (void)self; return DD_OK; }
static W32_HRESULT WIN32_ABI dds_SetClipper(W32_DDSURF_IMPL* self, W32_DDCLIP_IMPL* lpClip)
{ self->clipper = lpClip; return DD_OK; }
static W32_HRESULT WIN32_ABI dds_SetColorKey(W32_DDSURF_IMPL* self, DWORD dwFlags, W32_DDCOLORKEY* lpCK)
{
    (void)dwFlags;
    if (lpCK)
    {
        self->hasSrcKey = TRUE;
        self->srcKeyLow = lpCK->dwColorSpaceLowValue;
        self->srcKeyHigh = lpCK->dwColorSpaceHighValue;
    }
    return DD_OK;
}
static W32_HRESULT WIN32_ABI dds_SetOverlayPosition(W32_DDSURF_IMPL* self, int x, int y) { (void)self;(void)x;(void)y; return DD_OK; }
static W32_HRESULT WIN32_ABI dds_SetPalette(W32_DDSURF_IMPL* self, W32_DDPAL_IMPL* lpPal)
{
    self->palette = lpPal;
    if (self->backBuffer) self->backBuffer->palette = lpPal;
    if (self->caps & DDSCAPS_PRIMARYSURFACE) dd_present_surface(self);
    return DD_OK;
}
static W32_HRESULT WIN32_ABI dds_Unlock(W32_DDSURF_IMPL* self, void* lpRectOrSurf)
{
    (void)lpRectOrSurf;
    if (self && (self->caps & DDSCAPS_PRIMARYSURFACE))
        dd_present_surface(self);
    return DD_OK;
}
static W32_HRESULT WIN32_ABI dds_UpdateOverlay(W32_DDSURF_IMPL* self, W32_RECT* a, void* b, W32_RECT* c, DWORD d, void* e)
{ (void)self;(void)a;(void)b;(void)c;(void)d;(void)e; return DD_OK; }
static W32_HRESULT WIN32_ABI dds_UpdateOverlayDisplay(W32_DDSURF_IMPL* self, DWORD f) { (void)self;(void)f; return DD_OK; }
static W32_HRESULT WIN32_ABI dds_UpdateOverlayZOrder(W32_DDSURF_IMPL* self, DWORD f, void* s) { (void)self;(void)f;(void)s; return DD_OK; }

static void* gs_vDDSurfVtbl[] = {
    (void*)dds_QueryInterface,
    (void*)dds_AddRef,
    (void*)dds_Release,
    (void*)dds_AddAttachedSurface,
    (void*)dds_AddOverlayDirtyRect,
    (void*)dds_Blt,
    (void*)dds_BltBatch,
    (void*)dds_BltFast,
    (void*)dds_DeleteAttachedSurface,
    (void*)dds_EnumAttachedSurfaces,
    (void*)dds_EnumOverlayZOrders,
    (void*)dds_Flip,
    (void*)dds_GetAttachedSurface,
    (void*)dds_GetBltStatus,
    (void*)dds_GetCaps,
    (void*)dds_GetClipper,
    (void*)dds_GetColorKey,
    (void*)dds_GetDC,
    (void*)dds_GetFlipStatus,
    (void*)dds_GetOverlayPosition,
    (void*)dds_GetPalette,
    (void*)dds_GetPixelFormat,
    (void*)dds_GetSurfaceDesc,
    (void*)dds_Initialize,
    (void*)dds_IsLost,
    (void*)dds_Lock,
    (void*)dds_ReleaseDC,
    (void*)dds_Restore,
    (void*)dds_SetClipper,
    (void*)dds_SetColorKey,
    (void*)dds_SetOverlayPosition,
    (void*)dds_SetPalette,
    (void*)dds_Unlock,
    (void*)dds_UpdateOverlay,
    (void*)dds_UpdateOverlayDisplay,
    (void*)dds_UpdateOverlayZOrder
};

// ============================================================================
// IDirectDraw COM Implementation (Exact Windows SDK vtable order!)
// ============================================================================
static W32_DDSURF_IMPL* dd_alloc_surface(W32_DD_OBJ* pDD, int w, int h, int bpp, DWORD caps)
{
    WIN32_DX_STATE* st = dx_get_state(pDD->ownerProc);
    if (!st) return NULL;
    int i;
    for (i = 0; i < DX_MAX_SURFACES; i++)
    {
        if (!st->surfaces[i].used)
        {
            W32_DDSURF_IMPL* s = &st->surfaces[i];
            MemSet(s, 0, sizeof(W32_DDSURF_IMPL));
            int bytesPerPx = (bpp == 8) ? 1 : ((bpp == 16) ? 2 : 4);
            int pitch = ((w * bytesPerPx) + 3) & ~3;
            QWORD total = (QWORD)pitch * h;
            BYTE* buf = (BYTE*)AllocateMemory(total);
            if (!buf)
            {
                DebugLog_Write("WIN32DX", "DD_SURF_OOM w=%d h=%d bpp=%d bytes=%u", w, h, bpp, (DWORD)total);
                DebugLog_Flush();
                return NULL;
            }
            MemSet(buf, 0, (int)total);
            s->lpVtbl = gs_vDDSurfVtbl;
            s->refCount = 1;
            s->used = TRUE;
            s->caps = caps;
            s->width = w;
            s->height = h;
            s->bpp = bpp;
            s->pitch = pitch;
            s->pixels = buf;
            s->ownerDD = pDD;
            return s;
        }
    }
    return NULL;
}

static W32_HRESULT WIN32_ABI dd_QueryInterface(W32_DD_OBJ* self, const W32_GUID* riid, void** ppv)
{ (void)riid; if (ppv) { *ppv = self; self->refCount++; } return DD_OK; }
static DWORD WIN32_ABI dd_AddRef(W32_DD_OBJ* self) { return (DWORD)(++self->refCount); }
static DWORD WIN32_ABI dd_Release(W32_DD_OBJ* self) { if (self->refCount > 0) self->refCount--; return (DWORD)self->refCount; }
static W32_HRESULT WIN32_ABI dd_Compact(W32_DD_OBJ* self) { (void)self; return DD_OK; }

static W32_HRESULT WIN32_ABI dd_CreateClipper(W32_DD_OBJ* self, DWORD dwFlags, W32_DDCLIP_IMPL** lplpClip, void* pUnk)
{
    (void)dwFlags; (void)pUnk;
    WIN32_DX_STATE* st = dx_get_state(self->ownerProc);
    if (!st || !lplpClip) return DDERR_INVALIDPARAMS;
    int i;
    for (i = 0; i < DX_MAX_CLIPPERS; i++)
    {
        if (st->clippers[i].lpVtbl == NULL)
        {
            st->clippers[i].lpVtbl = gs_vDDClipVtbl;
            st->clippers[i].refCount = 1;
            st->clippers[i].hwnd = self->hwnd;
            *lplpClip = &st->clippers[i];
            return DD_OK;
        }
    }
    return DDERR_OUTOFMEMORY;
}

static W32_HRESULT WIN32_ABI dd_CreatePalette(W32_DD_OBJ* self, DWORD dwFlags, W32_PALETTEENTRY* lpColorTable,
                                              W32_DDPAL_IMPL** lplpPal, void* pUnk)
{
    (void)pUnk;
    WIN32_DX_STATE* st = dx_get_state(self->ownerProc);
    if (!st || !lplpPal) return DDERR_INVALIDPARAMS;
    int i;
    for (i = 0; i < DX_MAX_PALETTES; i++)
    {
        if (st->palettes[i].lpVtbl == NULL)
        {
            W32_DDPAL_IMPL* p = &st->palettes[i];
            MemSet(p, 0, sizeof(W32_DDPAL_IMPL));
            p->lpVtbl = gs_vDDPalVtbl;
            p->refCount = 1;
            p->caps = dwFlags;
            p->ownerDD = self;
            if (lpColorTable)
                ddp_SetEntries(p, 0, 0, 256, lpColorTable);
            *lplpPal = p;
            return DD_OK;
        }
    }
    return DDERR_OUTOFMEMORY;
}

static W32_HRESULT WIN32_ABI dd_CreateSurface(W32_DD_OBJ* self, W32_DDSURFACEDESC* lpDesc,
                                              W32_DDSURF_IMPL** lplpSurf, void* pUnk)
{
    (void)pUnk;
    if (!self || !lpDesc || !lplpSurf) return DDERR_INVALIDPARAMS;
    DWORD caps = (lpDesc->dwFlags & DDSD_CAPS) ? lpDesc->ddsCaps.dwCaps : DDSCAPS_OFFSCREENPLAIN;
    int w = ((lpDesc->dwFlags & DDSD_WIDTH) && lpDesc->dwWidth > 0) ? (int)lpDesc->dwWidth : self->dispW;
    int h = ((lpDesc->dwFlags & DDSD_HEIGHT) && lpDesc->dwHeight > 0) ? (int)lpDesc->dwHeight : self->dispH;
    int bpp = self->dispBpp;
    if ((lpDesc->dwFlags & DDSD_PIXELFORMAT) && lpDesc->ddpfPixelFormat.dwRGBBitCount > 0)
        bpp = (int)lpDesc->ddpfPixelFormat.dwRGBBitCount;
    if (w <= 0) w = 640;
    if (h <= 0) h = 480;
    if (bpp != 8 && bpp != 16 && bpp != 32) bpp = 32;

    W32_DDSURF_IMPL* surf = dd_alloc_surface(self, w, h, bpp, caps);
    if (!surf) return DDERR_OUTOFMEMORY;

    if (caps & DDSCAPS_PRIMARYSURFACE)
    {
        self->primary = surf;
        if ((caps & (DDSCAPS_FLIP | DDSCAPS_COMPLEX)) ||
            ((lpDesc->dwFlags & DDSD_BACKBUFFERCOUNT) && lpDesc->dwBackBufferCount > 0))
        {
            W32_DDSURF_IMPL* back = dd_alloc_surface(self, w, h, bpp, DDSCAPS_BACKBUFFER);
            surf->backBuffer = back;
        }
    }
    *lplpSurf = surf;
    return DD_OK;
}

static W32_HRESULT WIN32_ABI dd_DuplicateSurface(W32_DD_OBJ* self, W32_DDSURF_IMPL* src, W32_DDSURF_IMPL** dst)
{ (void)self; if (dst) { *dst = src; if (src) src->refCount++; } return DD_OK; }
static W32_HRESULT WIN32_ABI dd_EnumDisplayModes(W32_DD_OBJ* self, DWORD f, W32_DDSURFACEDESC* d, void* ctx, void* cb)
{ (void)self;(void)f;(void)d;(void)ctx;(void)cb; return DD_OK; }
static W32_HRESULT WIN32_ABI dd_EnumSurfaces(W32_DD_OBJ* self, DWORD f, W32_DDSURFACEDESC* d, void* ctx, void* cb)
{ (void)self;(void)f;(void)d;(void)ctx;(void)cb; return DD_OK; }
static W32_HRESULT WIN32_ABI dd_FlipToGDISurface(W32_DD_OBJ* self) { (void)self; return DD_OK; }
static W32_HRESULT WIN32_ABI dd_GetCaps(W32_DD_OBJ* self, void* hal, void* hel) { (void)self;(void)hal;(void)hel; return DD_OK; }
static W32_HRESULT WIN32_ABI dd_GetDisplayMode(W32_DD_OBJ* self, W32_DDSURFACEDESC* lpDesc)
{
    if (!lpDesc) return DDERR_INVALIDPARAMS;
    lpDesc->dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    lpDesc->dwWidth = (DWORD)self->dispW;
    lpDesc->dwHeight = (DWORD)self->dispH;
    MemSet(&lpDesc->ddpfPixelFormat, 0, sizeof(W32_DDPIXELFORMAT));
    lpDesc->ddpfPixelFormat.dwSize = sizeof(W32_DDPIXELFORMAT);
    lpDesc->ddpfPixelFormat.dwRGBBitCount = (DWORD)self->dispBpp;
    if (self->dispBpp == 8)
    {
        lpDesc->ddpfPixelFormat.dwFlags = DDPF_RGB | DDPF_PALETTEINDEXED8;
    }
    else if (self->dispBpp == 16)
    {
        lpDesc->ddpfPixelFormat.dwFlags = DDPF_RGB;
        lpDesc->ddpfPixelFormat.dwRBitMask = 0xF800;
        lpDesc->ddpfPixelFormat.dwGBitMask = 0x07E0;
        lpDesc->ddpfPixelFormat.dwBBitMask = 0x001F;
    }
    else
    {
        lpDesc->ddpfPixelFormat.dwFlags = DDPF_RGB;
        lpDesc->ddpfPixelFormat.dwRBitMask = 0x00FF0000;
        lpDesc->ddpfPixelFormat.dwGBitMask = 0x0000FF00;
        lpDesc->ddpfPixelFormat.dwBBitMask = 0x000000FF;
    }
    return DD_OK;
}
static W32_HRESULT WIN32_ABI dd_GetFourCCCodes(W32_DD_OBJ* self, DWORD* num, DWORD* codes)
{ (void)self;(void)codes; if (num) *num = 0; return DD_OK; }
static W32_HRESULT WIN32_ABI dd_GetGDISurface(W32_DD_OBJ* self, W32_DDSURF_IMPL** pp)
{ if (pp) *pp = self->primary; return self->primary ? DD_OK : DDERR_NOTFOUND; }
static W32_HRESULT WIN32_ABI dd_GetMonitorFrequency(W32_DD_OBJ* self, DWORD* freq) { (void)self; if (freq) *freq = 60; return DD_OK; }
static W32_HRESULT WIN32_ABI dd_GetScanLine(W32_DD_OBJ* self, DWORD* line) { (void)self; if (line) *line = 0; return DD_OK; }
static W32_HRESULT WIN32_ABI dd_GetVerticalBlankStatus(W32_DD_OBJ* self, W32_BOOL* inVB) { (void)self; if (inVB) *inVB = 1; return DD_OK; }
static W32_HRESULT WIN32_ABI dd_Initialize(W32_DD_OBJ* self, W32_GUID* guid) { (void)self;(void)guid; return DD_OK; }
static W32_HRESULT WIN32_ABI dd_RestoreDisplayMode(W32_DD_OBJ* self) { (void)self; return DD_OK; }

static W32_HRESULT WIN32_ABI dd_SetCooperativeLevel(W32_DD_OBJ* self, W32_HWND hWnd, DWORD dwFlags)
{
    self->hwnd = hWnd;
    self->coopFlags = dwFlags;
    return DD_OK;
}

static W32_HRESULT WIN32_ABI dd_SetDisplayMode(W32_DD_OBJ* self, DWORD dwWidth, DWORD dwHeight, DWORD dwBPP)
{
    if (dwWidth < 160 || dwWidth > 1600 || dwHeight < 120 || dwHeight > 1000)
        return DDERR_INVALIDPARAMS;
    self->dispW = (int)dwWidth;
    self->dispH = (int)dwHeight;
    self->dispBpp = (dwBPP == 8 || dwBPP == 16 || dwBPP == 32) ? (int)dwBPP : 32;
    if (self->hwnd && self->ownerProc)
        Win32_ResizeWindowClient(self->ownerProc, self->hwnd, self->dispW, self->dispH);
    return DD_OK;
}

static W32_HRESULT WIN32_ABI dd_WaitForVerticalBlank(W32_DD_OBJ* self, DWORD dwFlags, W32_HANDLE hEvent)
{
    (void)self; (void)dwFlags; (void)hEvent;
    Sleep(1);
    return DD_OK;
}

static void* gs_vDDVtbl[] = {
    (void*)dd_QueryInterface,
    (void*)dd_AddRef,
    (void*)dd_Release,
    (void*)dd_Compact,
    (void*)dd_CreateClipper,
    (void*)dd_CreatePalette,
    (void*)dd_CreateSurface,
    (void*)dd_DuplicateSurface,
    (void*)dd_EnumDisplayModes,
    (void*)dd_EnumSurfaces,
    (void*)dd_FlipToGDISurface,
    (void*)dd_GetCaps,
    (void*)dd_GetDisplayMode,
    (void*)dd_GetFourCCCodes,
    (void*)dd_GetGDISurface,
    (void*)dd_GetMonitorFrequency,
    (void*)dd_GetScanLine,
    (void*)dd_GetVerticalBlankStatus,
    (void*)dd_Initialize,
    (void*)dd_RestoreDisplayMode,
    (void*)dd_SetCooperativeLevel,
    (void*)dd_SetDisplayMode,
    (void*)dd_WaitForVerticalBlank
};

static W32_HRESULT WIN32_ABI w32_DirectDrawCreate(W32_GUID* lpGUID, W32_DD_OBJ** lplpDD, void* pUnkOuter)
{
    (void)lpGUID; (void)pUnkOuter;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_DX_STATE* st = dx_get_state(pProc);
    if (!st || !lplpDD) return DDERR_INVALIDPARAMS;
    if (!st->ddObj)
    {
        W32_DD_OBJ* dd = (W32_DD_OBJ*)AllocateMemory(sizeof(W32_DD_OBJ));
        if (!dd) return DDERR_OUTOFMEMORY;
        MemSet(dd, 0, sizeof(W32_DD_OBJ));
        dd->lpVtbl = gs_vDDVtbl;
        dd->refCount = 1;
        dd->ownerProc = pProc;
        dd->dispW = 640;
        dd->dispH = 480;
        dd->dispBpp = 16;
        st->ddObj = dd;
    }
    else
    {
        st->ddObj->refCount++;
    }
    *lplpDD = st->ddObj;
    return DD_OK;
}

static W32_HRESULT WIN32_ABI w32_DirectDrawCreateEx(W32_GUID* lpGUID, void** lplpDD, const W32_GUID* iid, void* pUnkOuter)
{
    (void)iid;
    return w32_DirectDrawCreate(lpGUID, (W32_DD_OBJ**)lplpDD, pUnkOuter);
}

static W32_HRESULT WIN32_ABI w32_DirectDrawEnumerateA(void* lpCallback, void* lpContext)
{ (void)lpCallback; (void)lpContext; return DD_OK; }

// ============================================================================
// DirectSound (dsound.dll) COM Implementation (Real PCM Buffer + Live Cursor)
// ============================================================================
static W32_HRESULT WIN32_ABI dsb_QueryInterface(W32_DSBUF_IMPL* self, const W32_GUID* riid, void** ppv)
{ (void)riid; if (ppv) { *ppv = self; self->refCount++; } return DS_OK; }
static DWORD WIN32_ABI dsb_AddRef(W32_DSBUF_IMPL* self) { return (DWORD)(++self->refCount); }
static DWORD WIN32_ABI dsb_Release(W32_DSBUF_IMPL* self) { if (self->refCount > 0) self->refCount--; return (DWORD)self->refCount; }
static W32_HRESULT WIN32_ABI dsb_GetCaps(W32_DSBUF_IMPL* self, void* caps) { (void)self;(void)caps; return DS_OK; }
static W32_HRESULT WIN32_ABI dsb_GetCurrentPosition(W32_DSBUF_IMPL* self, DWORD* lpdwPlay, DWORD* lpdwWrite)
{
    DWORD pos = self->playCursor;
    if (self->playing && self->size > 0)
    {
        QWORD elapsed = GetTickCount() - self->playStartTick;
        DWORD bytesPerSec = self->fmt.nAvgBytesPerSec ? self->fmt.nAvgBytesPerSec : 44100;
        QWORD adv = (elapsed * (QWORD)bytesPerSec) / 1000ULL;
        if (self->looping)
            pos = (DWORD)((self->playCursor + adv) % self->size);
        else if (self->playCursor + adv >= self->size)
        {
            pos = 0;
            self->playing = FALSE;
        }
        else
            pos = (DWORD)(self->playCursor + adv);
    }
    if (lpdwPlay) *lpdwPlay = pos;
    if (lpdwWrite) *lpdwWrite = (self->size > 0) ? ((pos + 1024) % self->size) : 0;
    return DS_OK;
}
static W32_HRESULT WIN32_ABI dsb_GetFormat(W32_DSBUF_IMPL* self, W32_WAVEFORMATEX* pwfx, DWORD sz, DWORD* written)
{
    if (pwfx && sz >= sizeof(W32_WAVEFORMATEX)) *pwfx = self->fmt;
    if (written) *written = sizeof(W32_WAVEFORMATEX);
    return DS_OK;
}
static W32_HRESULT WIN32_ABI dsb_GetVolume(W32_DSBUF_IMPL* self, int* v) { if (v) *v = self->volume; return DS_OK; }
static W32_HRESULT WIN32_ABI dsb_GetPan(W32_DSBUF_IMPL* self, int* p) { if (p) *p = self->pan; return DS_OK; }
static W32_HRESULT WIN32_ABI dsb_GetFrequency(W32_DSBUF_IMPL* self, DWORD* f) { if (f) *f = self->freq; return DS_OK; }
static W32_HRESULT WIN32_ABI dsb_GetStatus(W32_DSBUF_IMPL* self, DWORD* st)
{
    DWORD dummy = 0;
    dsb_GetCurrentPosition(self, &dummy, NULL);
    if (st) *st = self->playing ? (DSBSTATUS_PLAYING | (self->looping ? DSBSTATUS_LOOPING : 0)) : 0;
    return DS_OK;
}
static W32_HRESULT WIN32_ABI dsb_Initialize(W32_DSBUF_IMPL* self, void* ds, W32_DSBUFFERDESC* d) { (void)self;(void)ds;(void)d; return DS_OK; }
static W32_HRESULT WIN32_ABI dsb_Lock(W32_DSBUF_IMPL* self, DWORD off, DWORD bytes,
                                      void** pp1, DWORD* pb1, void** pp2, DWORD* pb2, DWORD flags)
{
    (void)flags;
    if (!self->data || self->size == 0) return DDERR_INVALIDPARAMS;
    if (off >= self->size) off %= self->size;
    if (bytes == 0 || bytes > self->size) bytes = self->size;
    DWORD first = self->size - off;
    if (first > bytes) first = bytes;
    if (pp1) *pp1 = self->data + off;
    if (pb1) *pb1 = first;
    if (bytes > first)
    {
        if (pp2) *pp2 = self->data;
        if (pb2) *pb2 = bytes - first;
    }
    else
    {
        if (pp2) *pp2 = NULL;
        if (pb2) *pb2 = 0;
    }
    return DS_OK;
}
static W32_HRESULT WIN32_ABI dsb_Play(W32_DSBUF_IMPL* self, DWORD rsv, DWORD prio, DWORD flags)
{
    (void)rsv; (void)prio;
    self->playing = TRUE;
    self->looping = (flags & DSBPLAY_LOOPING) ? TRUE : FALSE;
    self->playStartTick = GetTickCount();
    if (self->data && self->size > 0)
    {
        DWORD rate = self->freq ? self->freq : 22050;
        WORD ch    = self->fmt.nChannels ? self->fmt.nChannels : 1;
        WORD bits  = self->fmt.wBitsPerSample ? self->fmt.wBitsPerSample : 8;
        if (HDA_IsAvailable())
            HDA_PlayPCM(self->data, self->size, rate, ch, bits);
        if (AC97_IsAvailable())
            AC97_PlayPCM(self->data, self->size, rate, ch, bits);
        if (USB_Audio_IsAvailable())
            USB_Audio_PlayPCM(self->data, self->size, rate, ch, bits);
    }
    return DS_OK;
}
static W32_HRESULT WIN32_ABI dsb_SetCurrentPosition(W32_DSBUF_IMPL* self, DWORD pos)
{
    self->playCursor = (self->size > 0) ? (pos % self->size) : 0;
    self->playStartTick = GetTickCount();
    return DS_OK;
}
static W32_HRESULT WIN32_ABI dsb_SetFormat(W32_DSBUF_IMPL* self, const W32_WAVEFORMATEX* pwfx)
{ if (pwfx) { self->fmt = *pwfx; self->freq = pwfx->nSamplesPerSec; } return DS_OK; }
static W32_HRESULT WIN32_ABI dsb_SetVolume(W32_DSBUF_IMPL* self, int v) { self->volume = v; return DS_OK; }
static W32_HRESULT WIN32_ABI dsb_SetPan(W32_DSBUF_IMPL* self, int p) { self->pan = p; return DS_OK; }
static W32_HRESULT WIN32_ABI dsb_SetFrequency(W32_DSBUF_IMPL* self, DWORD f) { self->freq = f; return DS_OK; }
static W32_HRESULT WIN32_ABI dsb_Stop(W32_DSBUF_IMPL* self) { self->playing = FALSE; return DS_OK; }
static W32_HRESULT WIN32_ABI dsb_Unlock(W32_DSBUF_IMPL* self, void* p1, DWORD b1, void* p2, DWORD b2)
{ (void)self;(void)p1;(void)b1;(void)p2;(void)b2; return DS_OK; }
static W32_HRESULT WIN32_ABI dsb_Restore(W32_DSBUF_IMPL* self) { (void)self; return DS_OK; }

static void* gs_vDSBufVtbl[] = {
    (void*)dsb_QueryInterface, (void*)dsb_AddRef, (void*)dsb_Release,
    (void*)dsb_GetCaps, (void*)dsb_GetCurrentPosition, (void*)dsb_GetFormat,
    (void*)dsb_GetVolume, (void*)dsb_GetPan, (void*)dsb_GetFrequency,
    (void*)dsb_GetStatus, (void*)dsb_Initialize, (void*)dsb_Lock,
    (void*)dsb_Play, (void*)dsb_SetCurrentPosition, (void*)dsb_SetFormat,
    (void*)dsb_SetVolume, (void*)dsb_SetPan, (void*)dsb_SetFrequency,
    (void*)dsb_Stop, (void*)dsb_Unlock, (void*)dsb_Restore
};

static W32_HRESULT WIN32_ABI ds_QueryInterface(W32_DS_OBJ* self, const W32_GUID* riid, void** ppv)
{ (void)riid; if (ppv) { *ppv = self; self->refCount++; } return DS_OK; }
static DWORD WIN32_ABI ds_AddRef(W32_DS_OBJ* self) { return (DWORD)(++self->refCount); }
static DWORD WIN32_ABI ds_Release(W32_DS_OBJ* self) { if (self->refCount > 0) self->refCount--; return (DWORD)self->refCount; }
static W32_HRESULT WIN32_ABI ds_CreateSoundBuffer(W32_DS_OBJ* self, const W32_DSBUFFERDESC* desc, W32_DSBUF_IMPL** ppBuf, void* pUnk)
{
    (void)pUnk;
    WIN32_DX_STATE* st = dx_get_state(self->ownerProc);
    if (!st || !desc || !ppBuf) return DDERR_INVALIDPARAMS;
    int i;
    for (i = 0; i < DX_MAX_DSBUFFERS; i++)
    {
        if (!st->dsBufs[i].used)
        {
            W32_DSBUF_IMPL* b = &st->dsBufs[i];
            MemSet(b, 0, sizeof(W32_DSBUF_IMPL));
            DWORD sz = (desc->dwBufferBytes > 0) ? desc->dwBufferBytes : 16384;
            if (sz > 512 * 1024) sz = 512 * 1024;
            b->data = (BYTE*)AllocateMemory(sz);
            if (!b->data) return DDERR_OUTOFMEMORY;
            MemSet(b->data, 0, (int)sz);
            b->lpVtbl = gs_vDSBufVtbl;
            b->refCount = 1;
            b->used = TRUE;
            b->flags = desc->dwFlags;
            b->size = sz;
            b->freq = 22050;
            if (desc->lpwfxFormat) { b->fmt = *desc->lpwfxFormat; b->freq = b->fmt.nSamplesPerSec; }
            else { b->fmt.wFormatTag = 1; b->fmt.nChannels = 2; b->fmt.nSamplesPerSec = 22050; b->fmt.wBitsPerSample = 16; b->fmt.nAvgBytesPerSec = 88200; b->fmt.nBlockAlign = 4; }
            *ppBuf = b;
            return DS_OK;
        }
    }
    return DDERR_OUTOFMEMORY;
}
static W32_HRESULT WIN32_ABI ds_GetCaps(W32_DS_OBJ* self, void* caps) { (void)self;(void)caps; return DS_OK; }
static W32_HRESULT WIN32_ABI ds_DuplicateSoundBuffer(W32_DS_OBJ* self, W32_DSBUF_IMPL* src, W32_DSBUF_IMPL** dst)
{ (void)self; if (dst) { *dst = src; if (src) src->refCount++; } return DS_OK; }
static W32_HRESULT WIN32_ABI ds_SetCooperativeLevel(W32_DS_OBJ* self, W32_HWND hwnd, DWORD level)
{ (void)level; self->hwnd = hwnd; return DS_OK; }
static W32_HRESULT WIN32_ABI ds_Compact(W32_DS_OBJ* self) { (void)self; return DS_OK; }
static W32_HRESULT WIN32_ABI ds_GetSpeakerConfig(W32_DS_OBJ* self, DWORD* cfg) { (void)self; if (cfg) *cfg = 2; return DS_OK; }
static W32_HRESULT WIN32_ABI ds_SetSpeakerConfig(W32_DS_OBJ* self, DWORD cfg) { (void)self;(void)cfg; return DS_OK; }
static W32_HRESULT WIN32_ABI ds_Initialize(W32_DS_OBJ* self, W32_GUID* g) { (void)self;(void)g; return DS_OK; }

static void* gs_vDSVtbl[] = {
    (void*)ds_QueryInterface, (void*)ds_AddRef, (void*)ds_Release,
    (void*)ds_CreateSoundBuffer, (void*)ds_GetCaps, (void*)ds_DuplicateSoundBuffer,
    (void*)ds_SetCooperativeLevel, (void*)ds_Compact, (void*)ds_GetSpeakerConfig,
    (void*)ds_SetSpeakerConfig, (void*)ds_Initialize
};

static W32_HRESULT WIN32_ABI w32_DirectSoundCreate(W32_GUID* guid, W32_DS_OBJ** ppDS, void* pUnk)
{
    (void)guid; (void)pUnk;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_DX_STATE* st = dx_get_state(pProc);
    if (!st || !ppDS) return DDERR_INVALIDPARAMS;
    if (!st->dsObj)
    {
        W32_DS_OBJ* ds = (W32_DS_OBJ*)AllocateMemory(sizeof(W32_DS_OBJ));
        if (!ds) return DDERR_OUTOFMEMORY;
        MemSet(ds, 0, sizeof(W32_DS_OBJ));
        ds->lpVtbl = gs_vDSVtbl;
        ds->refCount = 1;
        ds->ownerProc = pProc;
        st->dsObj = ds;
    }
    *ppDS = st->dsObj;
    return DS_OK;
}
static W32_HRESULT WIN32_ABI w32_DirectSoundEnumerateA(void* cb, void* ctx) { (void)cb;(void)ctx; return DS_OK; }

// ============================================================================
// DirectInput (dinput.dll / dinput8.dll) & DirectPlay (dplayx.dll)
// ============================================================================
static W32_HRESULT WIN32_ABI did_QueryInterface(W32_DIDEV_OBJ* self, const W32_GUID* r, void** p)
{ (void)r; if (p) { *p = self; self->refCount++; } return DD_OK; }
static DWORD WIN32_ABI did_AddRef(W32_DIDEV_OBJ* self) { return (DWORD)(++self->refCount); }
static DWORD WIN32_ABI did_Release(W32_DIDEV_OBJ* self) { if (self->refCount > 0) self->refCount--; return (DWORD)self->refCount; }
static W32_HRESULT WIN32_ABI did_StubOk(void* self) { (void)self; return DD_OK; }
static W32_HRESULT WIN32_ABI did_GetDeviceState(W32_DIDEV_OBJ* self, DWORD cbData, void* lpvData)
{
    if (!lpvData || cbData == 0) return DDERR_INVALIDPARAMS;
    MemSet(lpvData, 0, (int)cbData);
    WIN32_PROCESS* pProc = self->ownerProc;
    if (pProc && self->devKind == 1 && cbData >= 256)
    {
        BYTE* dst = (BYTE*)lpvData;
        int i;
        for (i = 0; i < 256; i++) dst[i] = pProc->keyState[i] ? 0x80 : 0x00;
    }
    return DD_OK;
}
static void* gs_vDIDevVtbl[] = {
    (void*)did_QueryInterface, (void*)did_AddRef, (void*)did_Release,
    (void*)did_StubOk, (void*)did_StubOk, (void*)did_StubOk,
    (void*)did_StubOk, (void*)did_StubOk, (void*)did_StubOk,
    (void*)did_GetDeviceState, (void*)did_StubOk, (void*)did_StubOk,
    (void*)did_StubOk, (void*)did_StubOk, (void*)did_StubOk
};

static W32_HRESULT WIN32_ABI di_QueryInterface(W32_DI_OBJ* self, const W32_GUID* r, void** p)
{ (void)r; if (p) { *p = self; self->refCount++; } return DD_OK; }
static DWORD WIN32_ABI di_AddRef(W32_DI_OBJ* self) { return (DWORD)(++self->refCount); }
static DWORD WIN32_ABI di_Release(W32_DI_OBJ* self) { if (self->refCount > 0) self->refCount--; return (DWORD)self->refCount; }
static W32_HRESULT WIN32_ABI di_CreateDevice(W32_DI_OBJ* self, const W32_GUID* rguid, W32_DIDEV_OBJ** ppDev, void* pUnk)
{
    (void)rguid; (void)pUnk;
    WIN32_DX_STATE* st = dx_get_state(self->ownerProc);
    if (!st || !ppDev) return DDERR_INVALIDPARAMS;
    W32_DIDEV_OBJ* d = &st->diDevs[0];
    d->lpVtbl = gs_vDIDevVtbl;
    d->refCount = 1;
    d->devKind = 1;
    d->ownerProc = self->ownerProc;
    *ppDev = d;
    return DD_OK;
}
static void* gs_vDIVtbl[] = {
    (void*)di_QueryInterface, (void*)di_AddRef, (void*)di_Release,
    (void*)di_CreateDevice, (void*)did_StubOk, (void*)did_StubOk, (void*)did_StubOk, (void*)did_StubOk
};

static W32_HRESULT WIN32_ABI w32_DirectInputCreateA(W32_HINSTANCE hinst, DWORD ver, W32_DI_OBJ** ppDI, void* pUnk)
{
    (void)hinst; (void)ver; (void)pUnk;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_DX_STATE* st = dx_get_state(pProc);
    if (!st || !ppDI) return DDERR_INVALIDPARAMS;
    if (!st->diObj)
    {
        W32_DI_OBJ* di = (W32_DI_OBJ*)AllocateMemory(sizeof(W32_DI_OBJ));
        if (!di) return DDERR_OUTOFMEMORY;
        MemSet(di, 0, sizeof(W32_DI_OBJ));
        di->lpVtbl = gs_vDIVtbl;
        di->refCount = 1;
        di->ownerProc = pProc;
        st->diObj = di;
    }
    *ppDI = st->diObj;
    return DD_OK;
}
static W32_HRESULT WIN32_ABI w32_DirectInput8Create(W32_HINSTANCE h, DWORD v, const W32_GUID* iid, void** pp, void* u)
{ (void)iid; return w32_DirectInputCreateA(h, v, (W32_DI_OBJ**)pp, u); }
static W32_HRESULT WIN32_ABI w32_DirectPlayCreate(W32_GUID* g, void** pp, void* u)
{ (void)g;(void)u; if (pp) *pp = NULL; return DDERR_UNSUPPORTED; }

// ============================================================================
// WinMM (winmm.dll) — High-Res Game Clock & WaveOut / Sound APIs
// ============================================================================
static DWORD WIN32_ABI w32_timeGetTime(void) { return (DWORD)GetTickCount(); }
static DWORD WIN32_ABI w32_timeBeginPeriod(DWORD uPeriod)
{
    WIN32_DX_STATE* st = dx_get_state(Win32_GetCurrentProcess());
    if (st) st->mmPeriodMs = uPeriod;
    return 0;
}
static DWORD WIN32_ABI w32_timeEndPeriod(DWORD uPeriod) { (void)uPeriod; return 0; }
static DWORD WIN32_ABI w32_timeGetDevCaps(DWORD* lpCaps, DWORD cb)
{
    if (lpCaps && cb >= 8) { lpCaps[0] = 1; lpCaps[1] = 1000000; }
    return 0;
}
static DWORD WIN32_ABI w32_timeSetEvent(DWORD delay, DWORD res, void* cb, QWORD user, DWORD flags)
{ (void)delay;(void)res;(void)cb;(void)user;(void)flags; return 1; }
static DWORD WIN32_ABI w32_timeKillEvent(DWORD id) { (void)id; return 0; }

static DWORD WIN32_ABI w32_waveOutGetNumDevs(void)
{
    return (HDA_IsAvailable() || AC97_IsAvailable() || USB_Audio_IsAvailable()) ? 1 : 0;
}
static DWORD WIN32_ABI w32_waveOutOpen(W32_HANDLE* phwo, DWORD devId, const W32_WAVEFORMATEX* pwfx,
                                       QWORD cb, QWORD inst, DWORD fdwOpen)
{
    (void)devId; (void)cb; (void)inst; (void)fdwOpen;
    WIN32_PROCESS* process = Win32_GetCurrentProcess();
    if (!process || !phwo || !pwfx) return 6;
    if (!HDA_IsAvailable() && !AC97_IsAvailable() && !USB_Audio_IsAvailable()) return 6;
    if (pwfx->wFormatTag != 1 || (pwfx->nChannels != 1 && pwfx->nChannels != 2) ||
        (pwfx->wBitsPerSample != 8 && pwfx->wBitsPerSample != 16) ||
        pwfx->nSamplesPerSec < 4000 || pwfx->nSamplesPerSec > 96000) return 32;
    process->waveChannels = pwfx->nChannels;
    process->waveRate = pwfx->nSamplesPerSec;
    process->waveBits = pwfx->wBitsPerSample;
    *phwo = (W32_HANDLE)0x9100ULL;
    return 0;
}
static DWORD WIN32_ABI w32_waveOutPrepareHeader(W32_HANDLE hwo, W32_WAVEHDR* pwh, DWORD cb)
{ (void)hwo;(void)cb; if (pwh) pwh->dwFlags |= 2; return 0; }
static DWORD WIN32_ABI w32_waveOutWrite(W32_HANDLE hwo, W32_WAVEHDR* pwh, DWORD cb)
{
    (void)cb;
    WIN32_PROCESS* process = Win32_GetCurrentProcess();
    if (hwo != (W32_HANDLE)0x9100ULL || !process || !process->waveRate) return 5;
    if (!pwh || !(pwh->dwFlags & 2) || !pwh->lpData || !pwh->dwBufferLength) return 11;
    BOOL ok = FALSE;
    if (HDA_IsAvailable())
        ok = HDA_PlayPCM(pwh->lpData, pwh->dwBufferLength, process->waveRate,
                         process->waveChannels, process->waveBits);
    if (!ok && AC97_IsAvailable())
        ok = AC97_PlayPCM(pwh->lpData, pwh->dwBufferLength, process->waveRate,
                          process->waveChannels, process->waveBits);
    if (!ok && USB_Audio_IsAvailable())
        ok = USB_Audio_PlayPCM(pwh->lpData, pwh->dwBufferLength, process->waveRate,
                               process->waveChannels, process->waveBits);
    if (!ok) return 1;
    pwh->dwFlags |= 1;
    return 0;
}
static DWORD WIN32_ABI w32_waveOutUnprepareHeader(W32_HANDLE hwo, W32_WAVEHDR* pwh, DWORD cb)
{ (void)hwo;(void)cb; if (pwh) pwh->dwFlags &= ~2U; return 0; }
static DWORD WIN32_ABI w32_waveOutReset(W32_HANDLE hwo)
{
    (void)hwo;
    if (HDA_IsAvailable()) HDA_Stop();
    return 0;
}
static DWORD WIN32_ABI w32_waveOutClose(W32_HANDLE hwo)
{
    WIN32_PROCESS* process = Win32_GetCurrentProcess();
    if (hwo != (W32_HANDLE)0x9100ULL || !process || !process->waveRate) return 5;
    if (HDA_IsAvailable()) HDA_Stop();
    process->waveRate = 0;
    return 0;
}
static DWORD WIN32_ABI w32_waveOutGetVolume(W32_HANDLE hwo, DWORD* vol) { (void)hwo; if (vol) *vol = 0xFFFFFFFFU; return 0; }
static DWORD WIN32_ABI w32_waveOutSetVolume(W32_HANDLE hwo, DWORD vol) { (void)hwo;(void)vol; return 0; }
static DWORD WIN32_ABI w32_waveOutPause(W32_HANDLE hwo) { (void)hwo; return 0; }
static DWORD WIN32_ABI w32_waveOutRestart(W32_HANDLE hwo) { (void)hwo; return 0; }
static W32_BOOL WIN32_ABI w32_PlaySoundA(const char* pszSound, W32_HMODULE hmod, DWORD fdwSound)
{
    (void)pszSound;(void)hmod;(void)fdwSound;
    if (HDA_IsAvailable()) HDA_PlayTone(660, 80);
    else if (AC97_IsAvailable()) AC97_PlayTone(660, 80);
    else if (USB_Audio_IsAvailable()) USB_Audio_PlayTone(660, 80);
    return 1;
}
static DWORD WIN32_ABI w32_mciSendCommandA(DWORD id, DWORD msg, QWORD p1, QWORD p2)
{ (void)id;(void)msg;(void)p1;(void)p2; return 0; }
static DWORD WIN32_ABI w32_mciSendStringA(const char* cmd, char* ret, DWORD retLen, W32_HWND cb)
{ (void)cmd;(void)cb; if (ret && retLen > 0) ret[0] = '\0'; return 0; }

// ============================================================================
// DirectX / WinMM Export Table
// ============================================================================
typedef struct { const char* name; void* func; } WIN32_DX_EXPORT;

static const WIN32_DX_EXPORT gs_vDXExports[] = {
    // ddraw.dll
    { "DirectDrawCreate",       (void*)w32_DirectDrawCreate },
    { "DirectDrawCreateEx",     (void*)w32_DirectDrawCreateEx },
    { "DirectDrawEnumerateA",   (void*)w32_DirectDrawEnumerateA },

    // dsound.dll
    { "DirectSoundCreate",      (void*)w32_DirectSoundCreate },
    { "DirectSoundEnumerateA",  (void*)w32_DirectSoundEnumerateA },

    // dinput.dll / dinput8.dll
    { "DirectInputCreateA",     (void*)w32_DirectInputCreateA },
    { "DirectInput8Create",     (void*)w32_DirectInput8Create },

    // dplayx.dll
    { "DirectPlayCreate",       (void*)w32_DirectPlayCreate },

    // winmm.dll
    { "timeGetTime",            (void*)w32_timeGetTime },
    { "timeBeginPeriod",        (void*)w32_timeBeginPeriod },
    { "timeEndPeriod",          (void*)w32_timeEndPeriod },
    { "timeGetDevCaps",         (void*)w32_timeGetDevCaps },
    { "timeSetEvent",           (void*)w32_timeSetEvent },
    { "timeKillEvent",          (void*)w32_timeKillEvent },
    { "waveOutGetNumDevs",      (void*)w32_waveOutGetNumDevs },
    { "waveOutOpen",            (void*)w32_waveOutOpen },
    { "waveOutPrepareHeader",   (void*)w32_waveOutPrepareHeader },
    { "waveOutWrite",           (void*)w32_waveOutWrite },
    { "waveOutUnprepareHeader", (void*)w32_waveOutUnprepareHeader },
    { "waveOutReset",           (void*)w32_waveOutReset },
    { "waveOutClose",           (void*)w32_waveOutClose },
    { "waveOutGetVolume",       (void*)w32_waveOutGetVolume },
    { "waveOutSetVolume",       (void*)w32_waveOutSetVolume },
    { "waveOutPause",           (void*)w32_waveOutPause },
    { "waveOutRestart",         (void*)w32_waveOutRestart },
    { "PlaySoundA",             (void*)w32_PlaySoundA },
    { "sndPlaySoundA",          (void*)w32_PlaySoundA },
    { "mciSendCommandA",        (void*)w32_mciSendCommandA },
    { "mciSendStringA",         (void*)w32_mciSendStringA },
    { NULL, NULL }
};

void* Win32_ResolveDirectXImport(const char* szFuncName)
{
    if (!szFuncName) return NULL;
    int i;
    for (i = 0; gs_vDXExports[i].name != NULL; i++)
    {
        if (strcmp(gs_vDXExports[i].name, szFuncName) == 0)
            return gs_vDXExports[i].func;
    }
    return NULL;
}
