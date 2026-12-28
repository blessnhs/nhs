/**
 *  파일 : WIN32/Win32DirectX.c
 *
 *  전체 기능 : 옛 Windows 게임이 쓰는 DirectDraw, DirectSound, DirectInput과 winmm(소리, 시계)을 JG OS의 창과 사운드 드라이버로 구현한다
 *    DirectX 개체는 COM 개체다. 개체의 첫 필드가 함수 표(gs_v…Vtbl)의 주소이고, 프로그램은 "표의 n번째 함수"로 부른다. 그래서 표의
 *    순서가 Windows SDK와 똑같아야 한다. 모든 함수의 첫 인자 self가 그 개체다.
 *    개체는 프로그램마다 하나인 WIN32_DX_STATE의 정해진 자리에 담기며, 프로그램이 끝날 때 한꺼번에 돌려준다. Release가 횟수를 0으로
 *    만들어도 그 자리에서 없애지는 않는다.
 *
 *    화면이 나오는 길 :
 *      게임이 표면(surface)에 그림 → Unlock, Blt, Flip → 보이는 표면(primary)이면 dd_present_surface() → 창의 버퍼 → 화면
 *    32비트 프로그램은 이 표의 함수를 WoW64Com.c를 거쳐 부른다. Direct3D 9는 여기에 없고 jgrt의 d3d9.dll이 한다.
 *
 *  이 파일을 쓰는 곳 : WIN32/PELoader.c, WIN32/Win32API.c
 */
#include "Win32DirectX.h"
#include "Win32API.h"
#include "WaveIn.h"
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

/**
 *  프로그램의 DirectX 상태 얻기. 처음 부를 때 만든다
 *
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *  반환   : WIN32_DX_STATE* - 상태. 메모리가 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_CreateClipper() → dx_get_state()
 *  호출하는 곳 : dd_alloc_surface(), dd_CreateClipper(), dd_CreatePalette(), w32_DirectDrawCreate(), ds_CreateSoundBuffer(), w32_DirectSoundCreate(), di_CreateDevice(), w32_DirectInputCreateA(), w32_timeBeginPeriod()
 *  호출하는 함수 : AllocateMemory(), memset()
 */
static WIN32_DX_STATE* dx_get_state(WIN32_PROCESS* pProc)
{
    if (!pProc) return NULL;
    if (!pProc->dxState)
    {
        WIN32_DX_STATE* st = (WIN32_DX_STATE*)AllocateMemory(sizeof(WIN32_DX_STATE));
        if (!st) return NULL;
        memset(st, 0, sizeof(WIN32_DX_STATE));
        pProc->dxState = st;
    }
    return (WIN32_DX_STATE*)pProc->dxState;
}

/**
 *  프로그램이 끝날 때 DirectX가 쓰던 메모리를 모두 돌려주기
 *
 *  기능   : 표면의 픽셀, 소리 버퍼, 개체를 돌려준다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Win32_CleanupProcess() → win32_free_process() → Win32_CleanupDirectX()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_RedirectToCrashExit() → (콜백) Win32_CrashExitThunk() → Win32_CleanupProcess() → win32_free_process() → Win32_CleanupDirectX()
 *  호출하는 곳 : win32_free_process()
 *  호출하는 함수 : FreeMemory()
 */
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
/**
 *  보이는 표면의 그림을 창에 그리기
 *
 *  기능   : 게임이 정한 창(clipper의 창 → 게임 창 → 프로그램의 첫 번째 창 차례)을 찾아, 표면을 창의 왼쪽 위에 맞춰 복사하고 화면에 내보낸다.
 *           창보다 큰 부분은 잘린다. 8비트는 팔레트로, 16비트는 RGB565로 색을 바꾸고, 32비트는 커널 색과 모양이 같아 그대로 복사한다.
 *  입력   : pSurf (W32_DDSURF_IMPL*) - 보이는 표면
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vDDPalVtbl] ddp_SetEntries() → dd_present_surface()
 *  호출하는 곳 : ddp_SetEntries(), dds_Blt(), dds_Flip(), dds_SetPalette(), dds_Unlock()
 *  호출하는 함수 : Win32_GetWindowByHwnd(), GetWindowWithWindowLock(), Unlock(), GetRectangleWidth(), GetRectangleHeight(), memcpy(), UpdateScreenByID()
 */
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
                // [비트] RGB565 : 비트 11~15 빨강, 5~10 초록, 0~4 파랑
                BYTE r5 = (BYTE)((px >> 11) & 0x1F);
                BYTE g6 = (BYTE)((px >> 5)  & 0x3F);
                BYTE b5 = (BYTE)(px & 0x1F);
                // [비트] 5비트나 6비트를 8비트로 늘린다. 위쪽에 놓고, 빈 아래쪽에는 자기의 위 비트를 다시 넣어 가장 밝은 값이 255가 되게 한다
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
            memcpy(dstRow, srcRow, copyW * 4);
        }
    }

    Unlock(&pstJgWin->stLock);
    UpdateScreenByID(pWin->jgWinId);
}

// ============================================================================
// IDirectDrawPalette COM Implementation
// ============================================================================
/**
 *  팔레트의 다른 인터페이스 얻기. 자기 자신을 준다
 *
 *  입력   : self (W32_DDPAL_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           riid (const W32_GUID*) - 바라는 인터페이스의 번호(GUID) (받기만 하고 쓰지 않는다)
 *  출력   : ppv (void**) - 인터페이스 포인터를 받을 곳
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDPalVtbl] ddp_QueryInterface()
 *  등록된 표 : gs_vDDPalVtbl
 */
static W32_HRESULT WIN32_ABI ddp_QueryInterface(W32_DDPAL_IMPL* self, const W32_GUID* riid, void** ppv)
{ (void)riid; if (ppv) { *ppv = self; self->refCount++; } return DD_OK; }
/**
 *  팔레트를 쓰는 횟수 늘리기
 *
 *  입력   : self (W32_DDPAL_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  반환   : DWORD - 늘린 뒤의 횟수
 *  콜스택 : Win32 앱 → [gs_vDDPalVtbl] ddp_AddRef()
 *  등록된 표 : gs_vDDPalVtbl
 */
static DWORD WIN32_ABI ddp_AddRef(W32_DDPAL_IMPL* self) { return (DWORD)(++self->refCount); }
/**
 *  팔레트를 쓰는 횟수 줄이기
 *
 *  입력   : self (W32_DDPAL_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  반환   : DWORD - 줄인 뒤의 횟수
 *  콜스택 : Win32 앱 → [gs_vDDPalVtbl] ddp_Release()
 *  등록된 표 : gs_vDDPalVtbl
 */
static DWORD WIN32_ABI ddp_Release(W32_DDPAL_IMPL* self) { if (self->refCount > 0) self->refCount--; return (DWORD)self->refCount; }
/**
 *  팔레트의 종류 얻기
 *
 *  입력   : self (W32_DDPAL_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  출력   : lpdwCaps (DWORD*) - 종류 비트
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDPalVtbl] ddp_GetCaps()
 *  등록된 표 : gs_vDDPalVtbl
 */
static W32_HRESULT WIN32_ABI ddp_GetCaps(W32_DDPAL_IMPL* self, DWORD* lpdwCaps)
{ if (lpdwCaps) *lpdwCaps = self->caps; return DD_OK; }
/**
 *  팔레트의 색 읽기
 *
 *  입력   : self (W32_DDPAL_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           dwFlags (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           dwBase (DWORD) - 첫 번호
 *           dwNum (DWORD) - 개수
 *  출력   : lpEnt (W32_PALETTEENTRY*) - 색 배열
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDDPalVtbl] ddp_GetEntries()
 *  등록된 표 : gs_vDDPalVtbl
 */
static W32_HRESULT WIN32_ABI ddp_GetEntries(W32_DDPAL_IMPL* self, DWORD dwFlags, DWORD dwBase, DWORD dwNum, W32_PALETTEENTRY* lpEnt)
{
    (void)dwFlags;
    if (!lpEnt || dwBase >= 256) return DDERR_INVALIDPARAMS;
    DWORD i;
    for (i = 0; i < dwNum && (dwBase + i) < 256; i++)
        lpEnt[i] = self->entries[dwBase + i];
    return DD_OK;
}
/**
 *  팔레트 준비. 할 일이 없다
 *
 *  입력   : self (W32_DDPAL_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           lpDD (void*) - DirectDraw 개체 (받기만 하고 쓰지 않는다)
 *           flags (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           lpEnt (W32_PALETTEENTRY*) - 색 배열 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDPalVtbl] ddp_Initialize()
 *  등록된 표 : gs_vDDPalVtbl
 */
static W32_HRESULT WIN32_ABI ddp_Initialize(W32_DDPAL_IMPL* self, void* lpDD, DWORD flags, W32_PALETTEENTRY* lpEnt)
{ (void)self; (void)lpDD; (void)flags; (void)lpEnt; return DD_OK; }
/**
 *  팔레트의 색 바꾸기
 *
 *  기능   : 화면에 보이는 팔레트이면 화면을 다시 그린다. 옛 게임은 이것만으로 밝아지고 어두워지는 효과를 낸다.
 *  입력   : self (W32_DDPAL_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           dwFlags (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           dwStart (DWORD) - 첫 번호
 *           dwCount (DWORD) - 개수
 *           lpEnt (const W32_PALETTEENTRY*) - 색 배열
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDDPalVtbl] ddp_SetEntries()
 *  등록된 표 : gs_vDDPalVtbl
 *  호출하는 곳 : dd_CreatePalette()
 *  호출하는 함수 : dd_present_surface()
 */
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
/**
 *  clipper의 다른 인터페이스 얻기. 자기 자신을 준다
 *
 *  입력   : self (W32_DDCLIP_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           riid (const W32_GUID*) - 바라는 인터페이스의 번호(GUID) (받기만 하고 쓰지 않는다)
 *  출력   : ppv (void**) - 인터페이스 포인터를 받을 곳
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDClipVtbl] ddc_QueryInterface()
 *  등록된 표 : gs_vDDClipVtbl
 */
static W32_HRESULT WIN32_ABI ddc_QueryInterface(W32_DDCLIP_IMPL* self, const W32_GUID* riid, void** ppv)
{ (void)riid; if (ppv) { *ppv = self; self->refCount++; } return DD_OK; }
/**
 *  clipper를 쓰는 횟수 늘리기
 *
 *  입력   : self (W32_DDCLIP_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  반환   : DWORD - 늘린 뒤의 횟수
 *  콜스택 : Win32 앱 → [gs_vDDClipVtbl] ddc_AddRef()
 *  등록된 표 : gs_vDDClipVtbl
 */
static DWORD WIN32_ABI ddc_AddRef(W32_DDCLIP_IMPL* self) { return (DWORD)(++self->refCount); }
/**
 *  clipper를 쓰는 횟수 줄이기
 *
 *  입력   : self (W32_DDCLIP_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  반환   : DWORD - 줄인 뒤의 횟수
 *  콜스택 : Win32 앱 → [gs_vDDClipVtbl] ddc_Release()
 *  등록된 표 : gs_vDDClipVtbl
 */
static DWORD WIN32_ABI ddc_Release(W32_DDCLIP_IMPL* self) { if (self->refCount > 0) self->refCount--; return (DWORD)self->refCount; }
/**
 *  그릴 수 있는 범위 목록 얻기. 빈 목록을 준다
 *
 *  입력   : self (W32_DDCLIP_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           r (const W32_RECT*) - 범위 (받기만 하고 쓰지 않는다)
 *           l (void*) - 목록을 받을 곳 (받기만 하고 쓰지 않는다)
 *  출력   : s (DWORD*) - 목록의 크기(0)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDClipVtbl] ddc_GetClipList()
 *  등록된 표 : gs_vDDClipVtbl
 */
static W32_HRESULT WIN32_ABI ddc_GetClipList(W32_DDCLIP_IMPL* self, const W32_RECT* r, void* l, DWORD* s)
{ (void)self;(void)r;(void)l; if (s) *s = 0; return DD_OK; }
/**
 *  clipper에 붙은 창 얻기
 *
 *  입력   : self (W32_DDCLIP_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  출력   : lphWnd (W32_HWND*) - 창 핸들
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDClipVtbl] ddc_GetHWnd()
 *  등록된 표 : gs_vDDClipVtbl
 */
static W32_HRESULT WIN32_ABI ddc_GetHWnd(W32_DDCLIP_IMPL* self, W32_HWND* lphWnd)
{ if (lphWnd) *lphWnd = self->hwnd; return DD_OK; }
/**
 *  clipper 준비. 할 일이 없다
 *
 *  입력   : self (W32_DDCLIP_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           dd (void*) - DirectDraw 개체 (받기만 하고 쓰지 않는다)
 *           f (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDClipVtbl] ddc_Initialize()
 *  등록된 표 : gs_vDDClipVtbl
 */
static W32_HRESULT WIN32_ABI ddc_Initialize(W32_DDCLIP_IMPL* self, void* dd, DWORD f)
{ (void)self;(void)dd;(void)f; return DD_OK; }
/**
 *  범위 목록이 바뀌었는지 묻기
 *
 *  입력   : self (W32_DDCLIP_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *  출력   : ch (W32_BOOL*) - 항상 0(바뀌지 않음)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDClipVtbl] ddc_IsClipListChanged()
 *  등록된 표 : gs_vDDClipVtbl
 */
static W32_HRESULT WIN32_ABI ddc_IsClipListChanged(W32_DDCLIP_IMPL* self, W32_BOOL* ch)
{ (void)self; if (ch) *ch = 0; return DD_OK; }
/**
 *  그릴 수 있는 범위 정하기. 기억하지 않는다
 *
 *  입력   : self (W32_DDCLIP_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           l (void*) - 범위 목록 (받기만 하고 쓰지 않는다)
 *           f (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDClipVtbl] ddc_SetClipList()
 *  등록된 표 : gs_vDDClipVtbl
 */
static W32_HRESULT WIN32_ABI ddc_SetClipList(W32_DDCLIP_IMPL* self, void* l, DWORD f)
{ (void)self;(void)l;(void)f; return DD_OK; }
/**
 *  clipper에 창 붙이기. 그림이 나올 창이 된다
 *
 *  입력   : self (W32_DDCLIP_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           flags (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           hwnd (W32_HWND) - 창 핸들
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDClipVtbl] ddc_SetHWnd()
 *  등록된 표 : gs_vDDClipVtbl
 */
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
/**
 *  표면의 다른 인터페이스 얻기. 자기 자신을 준다
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           riid (const W32_GUID*) - 바라는 인터페이스의 번호(GUID) (받기만 하고 쓰지 않는다)
 *  출력   : ppv (void**) - 인터페이스 포인터를 받을 곳
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_QueryInterface()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_QueryInterface(W32_DDSURF_IMPL* self, const W32_GUID* riid, void** ppv)
{ (void)riid; if (ppv) { *ppv = self; self->refCount++; } return DD_OK; }
/**
 *  표면을 쓰는 횟수 늘리기
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  반환   : DWORD - 늘린 뒤의 횟수
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_AddRef()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static DWORD WIN32_ABI dds_AddRef(W32_DDSURF_IMPL* self) { return (DWORD)(++self->refCount); }
/**
 *  표면을 쓰는 횟수 줄이기. 0이 되어도 픽셀은 남아 있다
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  반환   : DWORD - 줄인 뒤의 횟수
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_Release()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static DWORD WIN32_ABI dds_Release(W32_DDSURF_IMPL* self) { if (self->refCount > 0) self->refCount--; return (DWORD)self->refCount; }
/**
 *  뒷면(back buffer)으로 쓸 표면 붙이기
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           pAttach (W32_DDSURF_IMPL*) - 붙일 표면
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_AddAttachedSurface()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_AddAttachedSurface(W32_DDSURF_IMPL* self, W32_DDSURF_IMPL* pAttach)
{ self->backBuffer = pAttach; return DD_OK; }
/**
 *  겹쳐 보이는 표면의 바뀐 곳 알리기. 할 일이 없다
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           r (W32_RECT*) - 범위 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_AddOverlayDirtyRect()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_AddOverlayDirtyRect(W32_DDSURF_IMPL* self, W32_RECT* r) { (void)self;(void)r; return DD_OK; }

/**
 *  표면에 색을 채우거나 다른 표면의 그림을 늘리고 줄여 복사하기
 *
 *  기능   : 범위를 표면 안으로 자른 뒤, DDBLT_COLORFILL이면 한 색으로 채우고, 아니면 색 수가 같은 표면에서 복사한다. 크기가 같고 비워 둘
 *           색이 없으면 줄 단위로 복사하고, 아니면 가장 가까운 픽셀을 하나씩 고른다. DDBLT_KEYSRC이면 정해 둔 색(투명색)은 건너뛴다.
 *           색 수가 다른 표면끼리는 복사하지 않는다.
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           lpDestRect (W32_RECT*) - 그릴 범위. NULL이면 전체
 *           lpSrc (W32_DDSURF_IMPL*) - 가져올 표면
 *           lpSrcRect (W32_RECT*) - 가져올 범위. NULL이면 전체
 *           dwFlags (DWORD) - 옵션 비트
 *           lpBltFx (W32_DDBLTFX*) - 채울 색
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_Blt()
 *  등록된 표 : gs_vDDSurfVtbl
 *  호출하는 곳 : dds_BltFast()
 *  호출하는 함수 : memset(), memcpy(), dd_present_surface()
 */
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

    // [비트] DDBLT_COLORFILL 표시가 있는지 확인한다
    if ((dwFlags & DDBLT_COLORFILL) && lpBltFx)
    {
        DWORD fill = lpBltFx->dwFillColor;
        int y, x;
        for (y = dy0; y < dy1; y++)
        {
            if (self->bpp == 8)
                // [비트] 아래 8비트만 쓴다
                memset(self->pixels + (QWORD)y * self->pitch + dx0, (BYTE)(fill & 0xFF), dx1 - dx0);
            else if (self->bpp == 32)
            {
                DWORD* row = (DWORD*)(self->pixels + (QWORD)y * self->pitch);
                for (x = dx0; x < dx1; x++) row[x] = fill;
            }
            else if (self->bpp == 16)
            {
                WORD* row = (WORD*)(self->pixels + (QWORD)y * self->pitch);
                // [비트] 아래 16비트만 쓴다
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
        // [비트] DDBLT_KEYSRC 표시가 있는지 확인한다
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
                    memcpy(drow, srow + sx0, dw);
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
                    memcpy(drow, srow + sx0, dw * 2);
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
                    memcpy(drow, srow + sx0, dw * 4);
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

    // [비트] DDSCAPS_PRIMARYSURFACE 표시가 있는지 확인한다
    if (self->caps & DDSCAPS_PRIMARYSURFACE)
        dd_present_surface(self);
    return DD_OK;
}

/**
 *  여러 번의 복사를 한꺼번에 하기. Windows에도 없는 기능이라 할 일이 없다
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           a (void*) - 복사 목록 (받기만 하고 쓰지 않는다)
 *           b (DWORD) - 개수 (받기만 하고 쓰지 않는다)
 *           c (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_BltBatch()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_BltBatch(W32_DDSURF_IMPL* self, void* a, DWORD b, DWORD c)
{ (void)self;(void)a;(void)b;(void)c; return DD_OK; }

/**
 *  크기를 바꾸지 않고 복사하기
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           dwX (DWORD) - 그릴 곳의 X
 *           dwY (DWORD) - 그릴 곳의 Y
 *           lpSrc (W32_DDSURF_IMPL*) - 가져올 표면
 *           lpSrcRect (W32_RECT*) - 가져올 범위. NULL이면 전체
 *           dwTrans (DWORD) - 투명색을 쓸지(DDBLTFAST_…)
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_BltFast()
 *  등록된 표 : gs_vDDSurfVtbl
 *  호출하는 함수 : dds_Blt()
 */
static W32_HRESULT WIN32_ABI dds_BltFast(W32_DDSURF_IMPL* self, DWORD dwX, DWORD dwY,
                                         W32_DDSURF_IMPL* lpSrc, W32_RECT* lpSrcRect, DWORD dwTrans)
{
    if (!self || !lpSrc) return DDERR_INVALIDPARAMS;
    int sw = lpSrcRect ? (lpSrcRect->right - lpSrcRect->left) : lpSrc->width;
    int sh = lpSrcRect ? (lpSrcRect->bottom - lpSrcRect->top) : lpSrc->height;
    W32_RECT dr = { (int)dwX, (int)dwY, (int)dwX + sw, (int)dwY + sh };
    // [비트] DDBLTFAST_SRCCOLORKEY 표시가 있는지 확인한다
    DWORD flags = (dwTrans & DDBLTFAST_SRCCOLORKEY) ? DDBLT_KEYSRC : 0;
    return dds_Blt(self, &dr, lpSrc, lpSrcRect, flags, NULL);
}

/**
 *  붙인 뒷면 떼기
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           f (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           s (W32_DDSURF_IMPL*) - 뗄 표면
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_DeleteAttachedSurface()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_DeleteAttachedSurface(W32_DDSURF_IMPL* self, DWORD f, W32_DDSURF_IMPL* s)
{ (void)f; if (self->backBuffer == s) self->backBuffer = NULL; return DD_OK; }
/**
 *  붙은 표면 목록 얻기. 콜백을 부르지 않는다
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           ctx (void*) - 콜백에 넘길 값 (받기만 하고 쓰지 않는다)
 *           cb (void*) - 하나마다 부를 콜백 함수 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_EnumAttachedSurfaces()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_EnumAttachedSurfaces(W32_DDSURF_IMPL* self, void* ctx, void* cb)
{ (void)self;(void)ctx;(void)cb; return DD_OK; }
/**
 *  겹쳐 보이는 표면 목록 얻기. 콜백을 부르지 않는다
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           f (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           ctx (void*) - 콜백에 넘길 값 (받기만 하고 쓰지 않는다)
 *           cb (void*) - 하나마다 부를 콜백 함수 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_EnumOverlayZOrders()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_EnumOverlayZOrders(W32_DDSURF_IMPL* self, DWORD f, void* ctx, void* cb)
{ (void)self;(void)f;(void)ctx;(void)cb; return DD_OK; }

/**
 *  뒷면에 그린 그림을 앞면으로 보내 화면에 보이기
 *
 *  기능   : 뒷면과 크기가 같으면 내용을 앞면으로 복사한 뒤 창에 그린다. 실제로 두 면을 바꾸지는 않는다.
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           lpOverride (W32_DDSURF_IMPL*) - 뒷면 대신 쓸 표면(NULL 가능)
 *           dwFlags (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_Flip()
 *  등록된 표 : gs_vDDSurfVtbl
 *  호출하는 함수 : memcpy(), dd_present_surface()
 */
static W32_HRESULT WIN32_ABI dds_Flip(W32_DDSURF_IMPL* self, W32_DDSURF_IMPL* lpOverride, DWORD dwFlags)
{
    (void)dwFlags;
    if (!self) return DDERR_INVALIDPARAMS;
    W32_DDSURF_IMPL* back = lpOverride ? lpOverride : self->backBuffer;
    if (back && back->pixels && self->pixels && back->pitch == self->pitch && back->height == self->height)
    {
        memcpy(self->pixels, back->pixels, (int)((QWORD)self->pitch * self->height));
    }
    dd_present_surface(self);
    return DD_OK;
}

/**
 *  붙은 뒷면 얻기
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           lpCaps (W32_DDSCAPS*) - 찾는 표면의 종류 (받기만 하고 쓰지 않는다)
 *  출력   : lplpAttached (W32_DDSURF_IMPL**) - 뒷면
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_GetAttachedSurface()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_GetAttachedSurface(W32_DDSURF_IMPL* self, W32_DDSCAPS* lpCaps, W32_DDSURF_IMPL** lplpAttached)
{
    (void)lpCaps;
    if (!self || !lplpAttached) return DDERR_INVALIDPARAMS;
    if (!self->backBuffer) return DDERR_NOTFOUND;
    *lplpAttached = self->backBuffer;
    self->backBuffer->refCount++;
    return DD_OK;
}

/**
 *  복사를 할 수 있는지 묻기. 항상 된다고 답한다
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           f (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_GetBltStatus()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_GetBltStatus(W32_DDSURF_IMPL* self, DWORD f) { (void)self;(void)f; return DD_OK; }
/**
 *  표면의 종류 얻기
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  출력   : lpCaps (W32_DDSCAPS*) - 종류 비트
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_GetCaps()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_GetCaps(W32_DDSURF_IMPL* self, W32_DDSCAPS* lpCaps)
{ if (lpCaps) lpCaps->dwCaps = self->caps; return DD_OK; }
/**
 *  표면에 붙은 clipper 얻기
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  출력   : pp (W32_DDCLIP_IMPL**) - clipper
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_GetClipper()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_GetClipper(W32_DDSURF_IMPL* self, W32_DDCLIP_IMPL** pp)
{ if (pp) *pp = self->clipper; return self->clipper ? DD_OK : DDERR_NOTFOUND; }
/**
 *  투명색 얻기
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           f (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  출력   : ck (W32_DDCOLORKEY*) - 투명색의 범위
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_GetColorKey()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_GetColorKey(W32_DDSURF_IMPL* self, DWORD f, W32_DDCOLORKEY* ck)
{ (void)f; if (ck) { ck->dwColorSpaceLowValue = self->srcKeyLow; ck->dwColorSpaceHighValue = self->srcKeyHigh; } return DD_OK; }
/**
 *  표면에 GDI로 그릴 DC 얻기. 지원하지 않는다
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *  출력   : lphDC (W32_HDC*) - NULL
 *  반환   : W32_HRESULT - 항상 DDERR_UNSUPPORTED
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_GetDC()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_GetDC(W32_DDSURF_IMPL* self, W32_HDC* lphDC)
{ (void)self; if (lphDC) *lphDC = NULL; return DDERR_UNSUPPORTED; }
/**
 *  화면을 바꿀 수 있는지 묻기. 항상 된다고 답한다
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           f (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_GetFlipStatus()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_GetFlipStatus(W32_DDSURF_IMPL* self, DWORD f) { (void)self;(void)f; return DD_OK; }
/**
 *  겹쳐 보이는 표면의 위치 얻기. 항상 (0, 0)
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *  출력   : x (int*) - 0
 *           y (int*) - 0
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_GetOverlayPosition()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_GetOverlayPosition(W32_DDSURF_IMPL* self, int* x, int* y)
{ (void)self; if (x) *x = 0; if (y) *y = 0; return DD_OK; }
/**
 *  표면에 붙은 팔레트 얻기
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  출력   : pp (W32_DDPAL_IMPL**) - 팔레트
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_GetPalette()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_GetPalette(W32_DDSURF_IMPL* self, W32_DDPAL_IMPL** pp)
{ if (pp) *pp = self->palette; return self->palette ? DD_OK : DDERR_NOTFOUND; }

/**
 *  표면의 색 형식을 채우기
 *
 *  기능   : 8비트는 팔레트, 16비트는 RGB565, 32비트는 X8R8G8B8이라고 적는다.
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  출력   : pf (W32_DDPIXELFORMAT*) - 색 형식
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_GetPixelFormat() → dds_fill_pixel_format()
 *  호출하는 곳 : dds_GetPixelFormat(), dds_GetSurfaceDesc()
 *  호출하는 함수 : memset()
 */
static void dds_fill_pixel_format(W32_DDSURF_IMPL* self, W32_DDPIXELFORMAT* pf)
{
    memset(pf, 0, sizeof(W32_DDPIXELFORMAT));
    pf->dwSize = sizeof(W32_DDPIXELFORMAT);
    pf->dwRGBBitCount = (DWORD)self->bpp;
    if (self->bpp == 8)
    {
        // [비트] DDPF_RGB, DDPF_PALETTEINDEXED8 표시를 함께 쓴다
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

/**
 *  표면의 색 형식 얻기
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  출력   : lpPF (W32_DDPIXELFORMAT*) - 색 형식
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_GetPixelFormat()
 *  등록된 표 : gs_vDDSurfVtbl
 *  호출하는 함수 : dds_fill_pixel_format()
 */
static W32_HRESULT WIN32_ABI dds_GetPixelFormat(W32_DDSURF_IMPL* self, W32_DDPIXELFORMAT* lpPF)
{
    if (!lpPF) return DDERR_INVALIDPARAMS;
    dds_fill_pixel_format(self, lpPF);
    return DD_OK;
}

/**
 *  표면의 크기와 색 형식 얻기
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  출력   : lpDesc (W32_DDSURFACEDESC*) - 표면의 크기, 줄 간격, 색 형식
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_GetSurfaceDesc()
 *  등록된 표 : gs_vDDSurfVtbl
 *  호출하는 곳 : dds_Lock()
 *  호출하는 함수 : dds_fill_pixel_format()
 */
static W32_HRESULT WIN32_ABI dds_GetSurfaceDesc(W32_DDSURF_IMPL* self, W32_DDSURFACEDESC* lpDesc)
{
    if (!lpDesc) return DDERR_INVALIDPARAMS;
    // [비트] DDSD_CAPS, DDSD_WIDTH, DDSD_HEIGHT, DDSD_PITCH 등의 표시를 함께 쓴다
    lpDesc->dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT;
    lpDesc->dwWidth = (DWORD)self->width;
    lpDesc->dwHeight = (DWORD)self->height;
    lpDesc->lPitch = self->pitch;
    lpDesc->ddsCaps.dwCaps = self->caps;
    dds_fill_pixel_format(self, &lpDesc->ddpfPixelFormat);
    return DD_OK;
}

/**
 *  표면 준비. 할 일이 없다
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           dd (void*) - DirectDraw 개체 (받기만 하고 쓰지 않는다)
 *           d (W32_DDSURFACEDESC*) - 표면의 정보 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_Initialize()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_Initialize(W32_DDSURF_IMPL* self, void* dd, W32_DDSURFACEDESC* d)
{ (void)self;(void)dd;(void)d; return DD_OK; }
/**
 *  표면의 메모리를 잃었는지 묻기. 잃는 일이 없다
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_IsLost()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_IsLost(W32_DDSURF_IMPL* self) { (void)self; return DD_OK; }

/**
 *  표면의 픽셀에 직접 쓸 주소 얻기
 *
 *  기능   : 표면의 정보에 픽셀의 주소를 더해 준다. 범위를 주면 그 왼쪽 위 픽셀의 주소다.
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           lpDestRect (W32_RECT*) - 그릴 범위. NULL이면 전체
 *           dwFlags (DWORD) - 옵션 비트
 *           hEvent (W32_HANDLE) - 이벤트 핸들 (받기만 하고 쓰지 않는다)
 *  출력   : lpDesc (W32_DDSURFACEDESC*) - 표면의 크기, 줄 간격, 색 형식
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_Lock()
 *  등록된 표 : gs_vDDSurfVtbl
 *  호출하는 함수 : dds_GetSurfaceDesc()
 */
static W32_HRESULT WIN32_ABI dds_Lock(W32_DDSURF_IMPL* self, W32_RECT* lpDestRect,
                                      W32_DDSURFACEDESC* lpDesc, DWORD dwFlags, W32_HANDLE hEvent)
{
    (void)dwFlags; (void)hEvent;
    if (!self || !self->pixels || !lpDesc) return DDERR_INVALIDPARAMS;
    dds_GetSurfaceDesc(self, lpDesc);
    // [비트] DDSD_LPSURFACE 표시를 켠다 (다른 비트는 그대로)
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

/**
 *  GetDC로 얻은 DC 돌려주기. 할 일이 없다
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           hDC (W32_HDC) - DC 핸들 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_ReleaseDC()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_ReleaseDC(W32_DDSURF_IMPL* self, W32_HDC hDC) { (void)self;(void)hDC; return DD_OK; }
/**
 *  잃은 표면 되살리기. 할 일이 없다
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_Restore()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_Restore(W32_DDSURF_IMPL* self) { (void)self; return DD_OK; }
/**
 *  표면에 clipper 붙이기
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           lpClip (W32_DDCLIP_IMPL*) - clipper
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_SetClipper()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_SetClipper(W32_DDSURF_IMPL* self, W32_DDCLIP_IMPL* lpClip)
{ self->clipper = lpClip; return DD_OK; }
/**
 *  투명색 정하기. 이 범위의 색은 복사할 때 건너뛴다
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           dwFlags (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           lpCK (W32_DDCOLORKEY*) - 투명색의 범위
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_SetColorKey()
 *  등록된 표 : gs_vDDSurfVtbl
 */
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
/**
 *  겹쳐 보이는 표면의 위치 정하기. 할 일이 없다
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           x (int) - X 좌표 (받기만 하고 쓰지 않는다)
 *           y (int) - Y 좌표 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_SetOverlayPosition()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_SetOverlayPosition(W32_DDSURF_IMPL* self, int x, int y) { (void)self;(void)x;(void)y; return DD_OK; }
/**
 *  표면에 팔레트 붙이기. 뒷면에도 함께 붙이고, 보이는 표면이면 다시 그린다
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           lpPal (W32_DDPAL_IMPL*) - 팔레트
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_SetPalette()
 *  등록된 표 : gs_vDDSurfVtbl
 *  호출하는 함수 : dd_present_surface()
 */
static W32_HRESULT WIN32_ABI dds_SetPalette(W32_DDSURF_IMPL* self, W32_DDPAL_IMPL* lpPal)
{
    self->palette = lpPal;
    if (self->backBuffer) self->backBuffer->palette = lpPal;
    // [비트] DDSCAPS_PRIMARYSURFACE 표시가 있는지 확인한다
    if (self->caps & DDSCAPS_PRIMARYSURFACE) dd_present_surface(self);
    return DD_OK;
}
/**
 *  픽셀에 직접 쓰기 끝내기. 보이는 표면이면 화면에 내보낸다
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           lpRectOrSurf (void*) - Lock에 준 범위나 주소 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_Unlock()
 *  등록된 표 : gs_vDDSurfVtbl
 *  호출하는 함수 : dd_present_surface()
 */
static W32_HRESULT WIN32_ABI dds_Unlock(W32_DDSURF_IMPL* self, void* lpRectOrSurf)
{
    (void)lpRectOrSurf;
    if (self && (self->caps & DDSCAPS_PRIMARYSURFACE))
        dd_present_surface(self);
    return DD_OK;
}
/**
 *  겹쳐 보이는 표면 바꾸기. 할 일이 없다
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           a (W32_RECT*) - 가져올 범위 (받기만 하고 쓰지 않는다)
 *           b (void*) - 바탕이 될 표면 (받기만 하고 쓰지 않는다)
 *           c (W32_RECT*) - 그릴 범위 (받기만 하고 쓰지 않는다)
 *           d (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           e (void*) - 효과 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_UpdateOverlay()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_UpdateOverlay(W32_DDSURF_IMPL* self, W32_RECT* a, void* b, W32_RECT* c, DWORD d, void* e)
{ (void)self;(void)a;(void)b;(void)c;(void)d;(void)e; return DD_OK; }
/**
 *  겹쳐 보이는 표면 다시 그리기. 할 일이 없다
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           f (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_UpdateOverlayDisplay()
 *  등록된 표 : gs_vDDSurfVtbl
 */
static W32_HRESULT WIN32_ABI dds_UpdateOverlayDisplay(W32_DDSURF_IMPL* self, DWORD f) { (void)self;(void)f; return DD_OK; }
/**
 *  겹쳐 보이는 표면의 순서 바꾸기. 할 일이 없다
 *
 *  입력   : self (W32_DDSURF_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           f (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           s (void*) - 기준이 될 표면 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDSurfVtbl] dds_UpdateOverlayZOrder()
 *  등록된 표 : gs_vDDSurfVtbl
 */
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
/**
 *  표면 하나 만들기
 *
 *  기능   : 빈 자리(16개)를 찾아 픽셀 메모리를 얻고 검게 채운다.
 *  입력   : pDD (W32_DD_OBJ*) - DirectDraw 개체
 *           w (int) - 너비
 *           h (int) - 높이
 *           bpp (int) - 픽셀 하나의 비트 수(8, 16, 32)
 *           caps (DWORD) - 표면의 종류 비트
 *  반환   : W32_DDSURF_IMPL* - 표면. 자리나 메모리가 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_CreateSurface() → dd_alloc_surface()
 *  호출하는 곳 : dd_CreateSurface()
 *  호출하는 함수 : dx_get_state(), memset(), AllocateMemory(), DebugLog_Write(), DebugLog_Flush()
 */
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
            memset(s, 0, sizeof(W32_DDSURF_IMPL));
            int bytesPerPx = (bpp == 8) ? 1 : ((bpp == 16) ? 2 : 4);
            // [비트] 줄 간격을 4의 배수로 올린다(3을 더하고 아래 2비트를 지운다)
            int pitch = ((w * bytesPerPx) + 3) & ~3;
            QWORD total = (QWORD)pitch * h;
            BYTE* buf = (BYTE*)AllocateMemory(total);
            if (!buf)
            {
                DebugLog_Write("WIN32DX", "DD_SURF_OOM w=%d h=%d bpp=%d bytes=%u", w, h, bpp, (DWORD)total);
                DebugLog_Flush();
                return NULL;
            }
            memset(buf, 0, (int)total);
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

/**
 *  DirectDraw의 다른 인터페이스 얻기. 버전에 상관없이 자기 자신을 준다
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신
 *           riid (const W32_GUID*) - 바라는 인터페이스의 번호(GUID) (받기만 하고 쓰지 않는다)
 *  출력   : ppv (void**) - 인터페이스 포인터를 받을 곳
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_QueryInterface()
 *  등록된 표 : gs_vDDVtbl
 */
static W32_HRESULT WIN32_ABI dd_QueryInterface(W32_DD_OBJ* self, const W32_GUID* riid, void** ppv)
{ (void)riid; if (ppv) { *ppv = self; self->refCount++; } return DD_OK; }
/**
 *  DirectDraw를 쓰는 횟수 늘리기
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신
 *  반환   : DWORD - 늘린 뒤의 횟수
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_AddRef()
 *  등록된 표 : gs_vDDVtbl
 */
static DWORD WIN32_ABI dd_AddRef(W32_DD_OBJ* self) { return (DWORD)(++self->refCount); }
/**
 *  DirectDraw를 쓰는 횟수 줄이기
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신
 *  반환   : DWORD - 줄인 뒤의 횟수
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_Release()
 *  등록된 표 : gs_vDDVtbl
 */
static DWORD WIN32_ABI dd_Release(W32_DD_OBJ* self) { if (self->refCount > 0) self->refCount--; return (DWORD)self->refCount; }
/**
 *  비디오 메모리 정리하기. 할 일이 없다
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_Compact()
 *  등록된 표 : gs_vDDVtbl
 */
static W32_HRESULT WIN32_ABI dd_Compact(W32_DD_OBJ* self) { (void)self; return DD_OK; }

/**
 *  clipper 만들기(4개까지)
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신
 *           dwFlags (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           pUnk (void*) - 묶어 쓰기용 바깥 개체 (받기만 하고 쓰지 않는다)
 *  출력   : lplpClip (W32_DDCLIP_IMPL**) - clipper
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_CreateClipper()
 *  등록된 표 : gs_vDDVtbl
 *  호출하는 함수 : dx_get_state()
 */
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

/**
 *  팔레트 만들기(8개까지)
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신
 *           dwFlags (DWORD) - 옵션 비트
 *           lpColorTable (W32_PALETTEENTRY*) - 처음 색 256개(NULL 가능)
 *           pUnk (void*) - 묶어 쓰기용 바깥 개체 (받기만 하고 쓰지 않는다)
 *  출력   : lplpPal (W32_DDPAL_IMPL**) - 팔레트
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_CreatePalette()
 *  등록된 표 : gs_vDDVtbl
 *  호출하는 함수 : dx_get_state(), memset(), ddp_SetEntries()
 */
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
            memset(p, 0, sizeof(W32_DDPAL_IMPL));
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

/**
 *  표면 만들기
 *
 *  기능   : 크기와 색 수를 주지 않으면 SetDisplayMode로 정한 화면의 값을 쓴다. 보이는 표면이고 뒷면을 바라면 뒷면도 하나 만들어 붙인다.
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신
 *           lpDesc (W32_DDSURFACEDESC*) - 바라는 크기, 종류, 색 형식
 *           pUnk (void*) - 묶어 쓰기용 바깥 개체 (받기만 하고 쓰지 않는다)
 *  출력   : lplpSurf (W32_DDSURF_IMPL**) - 표면
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_CreateSurface()
 *  등록된 표 : gs_vDDVtbl
 *  호출하는 함수 : dd_alloc_surface()
 */
static W32_HRESULT WIN32_ABI dd_CreateSurface(W32_DD_OBJ* self, W32_DDSURFACEDESC* lpDesc,
                                              W32_DDSURF_IMPL** lplpSurf, void* pUnk)
{
    (void)pUnk;
    if (!self || !lpDesc || !lplpSurf) return DDERR_INVALIDPARAMS;
    // [비트] DDSD_CAPS 표시가 있는지 확인한다
    DWORD caps = (lpDesc->dwFlags & DDSD_CAPS) ? lpDesc->ddsCaps.dwCaps : DDSCAPS_OFFSCREENPLAIN;
    // [비트] DDSD_WIDTH 표시가 있는지 확인한다
    int w = ((lpDesc->dwFlags & DDSD_WIDTH) && lpDesc->dwWidth > 0) ? (int)lpDesc->dwWidth : self->dispW;
    // [비트] DDSD_HEIGHT 표시가 있는지 확인한다
    int h = ((lpDesc->dwFlags & DDSD_HEIGHT) && lpDesc->dwHeight > 0) ? (int)lpDesc->dwHeight : self->dispH;
    int bpp = self->dispBpp;
    // [비트] DDSD_PIXELFORMAT 표시가 있는지 확인한다
    if ((lpDesc->dwFlags & DDSD_PIXELFORMAT) && lpDesc->ddpfPixelFormat.dwRGBBitCount > 0)
        bpp = (int)lpDesc->ddpfPixelFormat.dwRGBBitCount;
    if (w <= 0) w = 640;
    if (h <= 0) h = 480;
    if (bpp != 8 && bpp != 16 && bpp != 32) bpp = 32;

    W32_DDSURF_IMPL* surf = dd_alloc_surface(self, w, h, bpp, caps);
    if (!surf) return DDERR_OUTOFMEMORY;

    // [비트] DDSCAPS_PRIMARYSURFACE 표시가 있는지 확인한다
    if (caps & DDSCAPS_PRIMARYSURFACE)
    {
        self->primary = surf;
        // [비트] DDSCAPS_FLIP 또는 DDSCAPS_COMPLEX 표시가 있는지 확인한다
        if ((caps & (DDSCAPS_FLIP | DDSCAPS_COMPLEX)) ||
            // [비트] DDSD_BACKBUFFERCOUNT에 해당하는 비트만 꺼낸다
            ((lpDesc->dwFlags & DDSD_BACKBUFFERCOUNT) && lpDesc->dwBackBufferCount > 0))
        {
            W32_DDSURF_IMPL* back = dd_alloc_surface(self, w, h, bpp, DDSCAPS_BACKBUFFER);
            surf->backBuffer = back;
        }
    }
    *lplpSurf = surf;
    return DD_OK;
}

/**
 *  표면을 하나 더 가리키기. 같은 표면을 준다
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           src (W32_DDSURF_IMPL*) - 원본 표면
 *  출력   : dst (W32_DDSURF_IMPL**) - 같은 표면
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_DuplicateSurface()
 *  등록된 표 : gs_vDDVtbl
 */
static W32_HRESULT WIN32_ABI dd_DuplicateSurface(W32_DD_OBJ* self, W32_DDSURF_IMPL* src, W32_DDSURF_IMPL** dst)
{ (void)self; if (dst) { *dst = src; if (src) src->refCount++; } return DD_OK; }
/**
 *  화면 해상도 목록 얻기. 콜백을 부르지 않는다
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           f (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           d (W32_DDSURFACEDESC*) - 표면의 크기와 색 형식 (받기만 하고 쓰지 않는다)
 *           ctx (void*) - 콜백에 넘길 값 (받기만 하고 쓰지 않는다)
 *           cb (void*) - 하나마다 부를 콜백 함수 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_EnumDisplayModes()
 *  등록된 표 : gs_vDDVtbl
 */
static W32_HRESULT WIN32_ABI dd_EnumDisplayModes(W32_DD_OBJ* self, DWORD f, W32_DDSURFACEDESC* d, void* ctx, void* cb)
{ (void)self;(void)f;(void)d;(void)ctx;(void)cb; return DD_OK; }
/**
 *  표면 목록 얻기. 콜백을 부르지 않는다
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           f (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           d (W32_DDSURFACEDESC*) - 표면의 크기와 색 형식 (받기만 하고 쓰지 않는다)
 *           ctx (void*) - 콜백에 넘길 값 (받기만 하고 쓰지 않는다)
 *           cb (void*) - 하나마다 부를 콜백 함수 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_EnumSurfaces()
 *  등록된 표 : gs_vDDVtbl
 */
static W32_HRESULT WIN32_ABI dd_EnumSurfaces(W32_DD_OBJ* self, DWORD f, W32_DDSURFACEDESC* d, void* ctx, void* cb)
{ (void)self;(void)f;(void)d;(void)ctx;(void)cb; return DD_OK; }
/**
 *  GDI가 그린 화면으로 바꾸기. 할 일이 없다
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_FlipToGDISurface()
 *  등록된 표 : gs_vDDVtbl
 */
static W32_HRESULT WIN32_ABI dd_FlipToGDISurface(W32_DD_OBJ* self) { (void)self; return DD_OK; }
/**
 *  그래픽 카드의 능력 얻기. 채우지 않고 성공했다고만 답한다
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           hal (void*) - 하드웨어의 능력을 받을 곳 (받기만 하고 쓰지 않는다)
 *           hel (void*) - 소프트웨어의 능력을 받을 곳 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_GetCaps()
 *  등록된 표 : gs_vDDVtbl
 */
static W32_HRESULT WIN32_ABI dd_GetCaps(W32_DD_OBJ* self, void* hal, void* hel) { (void)self;(void)hal;(void)hel; return DD_OK; }
/**
 *  지금 화면의 크기와 색 수 얻기. 게임이 정한 값을 돌려준다
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신
 *  출력   : lpDesc (W32_DDSURFACEDESC*) - 표면의 크기, 줄 간격, 색 형식
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_GetDisplayMode()
 *  등록된 표 : gs_vDDVtbl
 *  호출하는 함수 : memset()
 */
static W32_HRESULT WIN32_ABI dd_GetDisplayMode(W32_DD_OBJ* self, W32_DDSURFACEDESC* lpDesc)
{
    if (!lpDesc) return DDERR_INVALIDPARAMS;
    // [비트] DDSD_WIDTH, DDSD_HEIGHT, DDSD_PIXELFORMAT 표시를 함께 쓴다
    lpDesc->dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    lpDesc->dwWidth = (DWORD)self->dispW;
    lpDesc->dwHeight = (DWORD)self->dispH;
    memset(&lpDesc->ddpfPixelFormat, 0, sizeof(W32_DDPIXELFORMAT));
    lpDesc->ddpfPixelFormat.dwSize = sizeof(W32_DDPIXELFORMAT);
    lpDesc->ddpfPixelFormat.dwRGBBitCount = (DWORD)self->dispBpp;
    if (self->dispBpp == 8)
    {
        // [비트] DDPF_RGB, DDPF_PALETTEINDEXED8 표시를 함께 쓴다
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
/**
 *  쓸 수 있는 영상 형식 얻기. 하나도 없다
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           codes (DWORD*) - 목록을 받을 곳 (받기만 하고 쓰지 않는다)
 *  출력   : num (DWORD*) - 0
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_GetFourCCCodes()
 *  등록된 표 : gs_vDDVtbl
 */
static W32_HRESULT WIN32_ABI dd_GetFourCCCodes(W32_DD_OBJ* self, DWORD* num, DWORD* codes)
{ (void)self;(void)codes; if (num) *num = 0; return DD_OK; }
/**
 *  GDI가 쓰는 표면 얻기. 보이는 표면을 준다
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신
 *  출력   : pp (W32_DDSURF_IMPL**) - 표면
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_GetGDISurface()
 *  등록된 표 : gs_vDDVtbl
 */
static W32_HRESULT WIN32_ABI dd_GetGDISurface(W32_DD_OBJ* self, W32_DDSURF_IMPL** pp)
{ if (pp) *pp = self->primary; return self->primary ? DD_OK : DDERR_NOTFOUND; }
/**
 *  화면 주사율 얻기
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *  출력   : freq (DWORD*) - 항상 60(Hz)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_GetMonitorFrequency()
 *  등록된 표 : gs_vDDVtbl
 */
static W32_HRESULT WIN32_ABI dd_GetMonitorFrequency(W32_DD_OBJ* self, DWORD* freq) { (void)self; if (freq) *freq = 60; return DD_OK; }
/**
 *  지금 그리는 화면 줄 얻기
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *  출력   : line (DWORD*) - 항상 0
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_GetScanLine()
 *  등록된 표 : gs_vDDVtbl
 */
static W32_HRESULT WIN32_ABI dd_GetScanLine(W32_DD_OBJ* self, DWORD* line) { (void)self; if (line) *line = 0; return DD_OK; }
/**
 *  화면 그리기 사이의 쉬는 때인지 묻기
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *  출력   : inVB (W32_BOOL*) - 항상 1(쉬는 때)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_GetVerticalBlankStatus()
 *  등록된 표 : gs_vDDVtbl
 */
static W32_HRESULT WIN32_ABI dd_GetVerticalBlankStatus(W32_DD_OBJ* self, W32_BOOL* inVB) { (void)self; if (inVB) *inVB = 1; return DD_OK; }
/**
 *  DirectDraw 준비. 할 일이 없다
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           guid (W32_GUID*) - 바라는 장치나 인터페이스의 번호(GUID) (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_Initialize()
 *  등록된 표 : gs_vDDVtbl
 */
static W32_HRESULT WIN32_ABI dd_Initialize(W32_DD_OBJ* self, W32_GUID* guid) { (void)self;(void)guid; return DD_OK; }
/**
 *  원래 화면 해상도로 되돌리기. 할 일이 없다
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_RestoreDisplayMode()
 *  등록된 표 : gs_vDDVtbl
 */
static W32_HRESULT WIN32_ABI dd_RestoreDisplayMode(W32_DD_OBJ* self) { (void)self; return DD_OK; }

/**
 *  그림을 보일 창과 전체 화면 여부 정하기
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신
 *           hWnd (W32_HWND) - 게임의 창
 *           dwFlags (DWORD) - 전체 화면, 독차지 등
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_SetCooperativeLevel()
 *  등록된 표 : gs_vDDVtbl
 */
static W32_HRESULT WIN32_ABI dd_SetCooperativeLevel(W32_DD_OBJ* self, W32_HWND hWnd, DWORD dwFlags)
{
    self->hwnd = hWnd;
    self->coopFlags = dwFlags;
    return DD_OK;
}

/**
 *  화면 해상도 바꾸기
 *
 *  기능   : 실제 해상도는 그대로 두고 게임 창의 안쪽을 그 크기로 바꾼다. 160x120 ~ 1600x1000만 받는다.
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신
 *           dwWidth (DWORD) - 너비
 *           dwHeight (DWORD) - 높이
 *           dwBPP (DWORD) - 픽셀 하나의 비트 수
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_SetDisplayMode()
 *  등록된 표 : gs_vDDVtbl
 *  호출하는 함수 : Win32_ResizeWindowClient()
 */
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

/**
 *  화면 그리기가 끝날 때까지 기다리기. 1밀리초 쉰다
 *
 *  입력   : self (W32_DD_OBJ*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           dwFlags (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           hEvent (W32_HANDLE) - 끝나면 켤 이벤트 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_WaitForVerticalBlank()
 *  등록된 표 : gs_vDDVtbl
 *  호출하는 함수 : Sleep()
 */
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

/**
 *  DirectDraw 개체 만들기
 *
 *  기능   : 프로그램에 하나만 만들고, 다시 부르면 같은 개체를 준다. 처음 화면은 640x480 16비트다.
 *  입력   : lpGUID (W32_GUID*) - 바라는 장치나 인터페이스의 번호(GUID) (받기만 하고 쓰지 않는다)
 *           pUnkOuter (void*) - 묶어 쓰기용 바깥 개체 (받기만 하고 쓰지 않는다)
 *  출력   : lplpDD (W32_DD_OBJ**) - DirectDraw 개체
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_DirectDrawCreate() → (그 뒤로는 개체의 함수 표 gs_vDDVtbl로 직접 부른다)
 *  등록된 표 : gs_vDXExports
 *  호출하는 곳 : w32_DirectDrawCreateEx()
 *  호출하는 함수 : Win32_GetCurrentProcess(), dx_get_state(), AllocateMemory(), memset()
 */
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
        memset(dd, 0, sizeof(W32_DD_OBJ));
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

/**
 *  DirectDraw 개체 만들기(7판). DirectDrawCreate와 같다
 *
 *  입력   : lpGUID (W32_GUID*) - 바라는 장치나 인터페이스의 번호(GUID)
 *           iid (const W32_GUID*) - 바라는 장치나 인터페이스의 번호(GUID) (받기만 하고 쓰지 않는다)
 *           pUnkOuter (void*) - 묶어 쓰기용 바깥 개체
 *  출력   : lplpDD (void**) - DirectDraw 개체
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_DirectDrawCreateEx()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : w32_DirectDrawCreate()
 */
static W32_HRESULT WIN32_ABI w32_DirectDrawCreateEx(W32_GUID* lpGUID, void** lplpDD, const W32_GUID* iid, void* pUnkOuter)
{
    (void)iid;
    return w32_DirectDrawCreate(lpGUID, (W32_DD_OBJ**)lplpDD, pUnkOuter);
}

/**
 *  그래픽 카드 목록 얻기. 콜백을 부르지 않는다
 *
 *  입력   : lpCallback (void*) - 하나마다 부를 콜백 함수 (받기만 하고 쓰지 않는다)
 *           lpContext (void*) - 콜백에 넘길 값 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_DirectDrawEnumerateA()
 *  등록된 표 : gs_vDXExports
 */
static W32_HRESULT WIN32_ABI w32_DirectDrawEnumerateA(void* lpCallback, void* lpContext)
{ (void)lpCallback; (void)lpContext; return DD_OK; }

// ============================================================================
// DirectSound (dsound.dll) COM Implementation (Real PCM Buffer + Live Cursor)
// ============================================================================
/**
 *  소리 버퍼의 다른 인터페이스 얻기. 자기 자신을 준다
 *
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           riid (const W32_GUID*) - 바라는 인터페이스의 번호(GUID) (받기만 하고 쓰지 않는다)
 *  출력   : ppv (void**) - 인터페이스 포인터를 받을 곳
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_QueryInterface()
 *  등록된 표 : gs_vDSBufVtbl
 */
static W32_HRESULT WIN32_ABI dsb_QueryInterface(W32_DSBUF_IMPL* self, const W32_GUID* riid, void** ppv)
{ (void)riid; if (ppv) { *ppv = self; self->refCount++; } return DS_OK; }
/**
 *  소리 버퍼를 쓰는 횟수 늘리기
 *
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  반환   : DWORD - 늘린 뒤의 횟수
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_AddRef()
 *  등록된 표 : gs_vDSBufVtbl
 */
static DWORD WIN32_ABI dsb_AddRef(W32_DSBUF_IMPL* self) { return (DWORD)(++self->refCount); }
/**
 *  소리 버퍼를 쓰는 횟수 줄이기
 *
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  반환   : DWORD - 줄인 뒤의 횟수
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_Release()
 *  등록된 표 : gs_vDSBufVtbl
 */
static DWORD WIN32_ABI dsb_Release(W32_DSBUF_IMPL* self) { if (self->refCount > 0) self->refCount--; return (DWORD)self->refCount; }
/**
 *  소리 버퍼의 능력 얻기. 채우지 않는다
 *
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           caps (void*) - 능력 정보를 받을 곳 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_GetCaps()
 *  등록된 표 : gs_vDSBufVtbl
 */
static W32_HRESULT WIN32_ABI dsb_GetCaps(W32_DSBUF_IMPL* self, void* caps) { (void)self;(void)caps; return DS_OK; }
/**
 *  지금 소리가 나는 위치 얻기
 *
 *  기능   : 사운드 카드에 묻지 않고, 시작한 뒤 지난 시간과 1초당 바이트 수로 계산한다. 되풀이가 아니고 끝을 지났으면 멈춘 것으로 한다.
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  출력   : lpdwPlay (DWORD*) - 나고 있는 위치(NULL 가능)
 *           lpdwWrite (DWORD*) - 써도 되는 위치(1024바이트 뒤, NULL 가능)
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_GetCurrentPosition()
 *  등록된 표 : gs_vDSBufVtbl
 *  호출하는 곳 : dsb_GetStatus()
 *  호출하는 함수 : GetTickCount()
 */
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
/**
 *  소리 형식 얻기
 *
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           sz (DWORD) - pwfx의 크기
 *  출력   : pwfx (W32_WAVEFORMATEX*) - 소리 형식
 *           written (DWORD*) - 필요한 크기
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_GetFormat()
 *  등록된 표 : gs_vDSBufVtbl
 */
static W32_HRESULT WIN32_ABI dsb_GetFormat(W32_DSBUF_IMPL* self, W32_WAVEFORMATEX* pwfx, DWORD sz, DWORD* written)
{
    if (pwfx && sz >= sizeof(W32_WAVEFORMATEX)) *pwfx = self->fmt;
    if (written) *written = sizeof(W32_WAVEFORMATEX);
    return DS_OK;
}
/**
 *  소리 크기 얻기
 *
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  출력   : v (int*) - 소리 크기
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_GetVolume()
 *  등록된 표 : gs_vDSBufVtbl
 */
static W32_HRESULT WIN32_ABI dsb_GetVolume(W32_DSBUF_IMPL* self, int* v) { if (v) *v = self->volume; return DS_OK; }
/**
 *  좌우 균형 얻기
 *
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  출력   : p (int*) - 좌우 균형
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_GetPan()
 *  등록된 표 : gs_vDSBufVtbl
 */
static W32_HRESULT WIN32_ABI dsb_GetPan(W32_DSBUF_IMPL* self, int* p) { if (p) *p = self->pan; return DS_OK; }
/**
 *  재생 주파수 얻기
 *
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  출력   : f (DWORD*) - 주파수(Hz)
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_GetFrequency()
 *  등록된 표 : gs_vDSBufVtbl
 */
static W32_HRESULT WIN32_ABI dsb_GetFrequency(W32_DSBUF_IMPL* self, DWORD* f) { if (f) *f = self->freq; return DS_OK; }
/**
 *  소리가 나는 중인지 묻기
 *
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  출력   : st (DWORD*) - 재생 중, 되풀이 중 비트
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_GetStatus()
 *  등록된 표 : gs_vDSBufVtbl
 *  호출하는 함수 : dsb_GetCurrentPosition()
 */
static W32_HRESULT WIN32_ABI dsb_GetStatus(W32_DSBUF_IMPL* self, DWORD* st)
{
    DWORD dummy = 0;
    dsb_GetCurrentPosition(self, &dummy, NULL);
    // [비트] 두 값의 비트를 합친다
    if (st) *st = self->playing ? (DSBSTATUS_PLAYING | (self->looping ? DSBSTATUS_LOOPING : 0)) : 0;
    return DS_OK;
}
/**
 *  소리 버퍼 준비. 할 일이 없다
 *
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           ds (void*) - DirectSound 개체 (받기만 하고 쓰지 않는다)
 *           d (W32_DSBUFFERDESC*) - 버퍼의 정보 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_Initialize()
 *  등록된 표 : gs_vDSBufVtbl
 */
static W32_HRESULT WIN32_ABI dsb_Initialize(W32_DSBUF_IMPL* self, void* ds, W32_DSBUFFERDESC* d) { (void)self;(void)ds;(void)d; return DS_OK; }
/**
 *  소리 버퍼에 직접 쓸 주소 얻기
 *
 *  기능   : 버퍼는 고리처럼 이어져 있으므로, 끝을 넘어가면 두 부분으로 나눠 준다.
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           off (DWORD) - 시작 위치
 *           bytes (DWORD) - 바이트 수. 0이면 전체
 *           flags (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  출력   : pp1 (void**) - 첫 부분의 주소
 *           pb1 (DWORD*) - 첫 부분의 길이
 *           pp2 (void**) - 앞으로 돌아간 두 번째 부분의 주소. 없으면 NULL
 *           pb2 (DWORD*) - 두 번째 부분의 길이
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_Lock()
 *  등록된 표 : gs_vDSBufVtbl
 */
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
/**
 *  소리 내기 시작하기
 *
 *  기능   : 버퍼 전체를 있는 사운드 드라이버(HDA, AC97, USB)에 넘긴다. 되풀이 재생은 표시만 하고, 드라이버에 다시 넣지는 않는다.
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           rsv (DWORD) - 예약된 인자 (받기만 하고 쓰지 않는다)
 *           prio (DWORD) - 우선순위 (받기만 하고 쓰지 않는다)
 *           flags (DWORD) - 1(DSBPLAY_LOOPING)이면 되풀이
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_Play()
 *  등록된 표 : gs_vDSBufVtbl
 *  호출하는 함수 : GetTickCount(), HDA_IsAvailable(), HDA_PlayPCM(), AC97_IsAvailable(), AC97_PlayPCM(), USB_Audio_IsAvailable(), USB_Audio_PlayPCM()
 */
static W32_HRESULT WIN32_ABI dsb_Play(W32_DSBUF_IMPL* self, DWORD rsv, DWORD prio, DWORD flags)
{
    (void)rsv; (void)prio;
    self->playing = TRUE;
    // [비트] DSBPLAY_LOOPING 표시가 있는지 확인한다
    self->looping = (flags & DSBPLAY_LOOPING) ? TRUE : FALSE;
    self->playStartTick = GetTickCount();
    if (self->data && self->size > 0)
    {
        DWORD rate = self->freq ? self->freq : 22050;
        WORD ch    = self->fmt.nChannels ? self->fmt.nChannels : 1;
        WORD bits  = self->fmt.wBitsPerSample ? self->fmt.wBitsPerSample : 8;
        if (HDA_IsAvailable())
            HDA_PlayPCM(self, self->data, self->size, rate, ch, bits);
        if (AC97_IsAvailable())
            AC97_PlayPCM(self->data, self->size, rate, ch, bits);
        if (USB_Audio_IsAvailable())
            USB_Audio_PlayPCM(self->data, self->size, rate, ch, bits);
    }
    return DS_OK;
}
/**
 *  소리가 나는 위치 옮기기
 *
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           pos (DWORD) - 새 위치
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_SetCurrentPosition()
 *  등록된 표 : gs_vDSBufVtbl
 *  호출하는 함수 : GetTickCount()
 */
static W32_HRESULT WIN32_ABI dsb_SetCurrentPosition(W32_DSBUF_IMPL* self, DWORD pos)
{
    self->playCursor = (self->size > 0) ? (pos % self->size) : 0;
    self->playStartTick = GetTickCount();
    return DS_OK;
}
/**
 *  소리 형식 바꾸기
 *
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           pwfx (const W32_WAVEFORMATEX*) - 소리 형식(채널 수, 표본 주파수, 비트 수)
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_SetFormat()
 *  등록된 표 : gs_vDSBufVtbl
 */
static W32_HRESULT WIN32_ABI dsb_SetFormat(W32_DSBUF_IMPL* self, const W32_WAVEFORMATEX* pwfx)
{ if (pwfx) { self->fmt = *pwfx; self->freq = pwfx->nSamplesPerSec; } return DS_OK; }
/**
 *  소리 크기 바꾸기. 기억만 한다
 *
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           v (int) - 소리 크기
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_SetVolume()
 *  등록된 표 : gs_vDSBufVtbl
 */
static W32_HRESULT WIN32_ABI dsb_SetVolume(W32_DSBUF_IMPL* self, int v) { self->volume = v; return DS_OK; }
/**
 *  좌우 균형 바꾸기. 기억만 한다
 *
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           p (int) - 좌우 균형
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_SetPan()
 *  등록된 표 : gs_vDSBufVtbl
 */
static W32_HRESULT WIN32_ABI dsb_SetPan(W32_DSBUF_IMPL* self, int p) { self->pan = p; return DS_OK; }
/**
 *  재생 주파수 바꾸기. 다음 Play부터 쓰인다
 *
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *           f (DWORD) - 주파수(Hz)
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_SetFrequency()
 *  등록된 표 : gs_vDSBufVtbl
 */
static W32_HRESULT WIN32_ABI dsb_SetFrequency(W32_DSBUF_IMPL* self, DWORD f) { self->freq = f; return DS_OK; }
/**
 *  소리 멈추기. 표시만 바꾸며, 이미 드라이버에 넘긴 소리는 끝까지 난다
 *
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_Stop()
 *  등록된 표 : gs_vDSBufVtbl
 */
static W32_HRESULT WIN32_ABI dsb_Stop(W32_DSBUF_IMPL* self) { self->playing = FALSE; return DS_OK; }
/**
 *  소리 버퍼에 직접 쓰기 끝내기. 할 일이 없다
 *
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           p1 (void*) - 첫 부분의 주소 (받기만 하고 쓰지 않는다)
 *           b1 (DWORD) - 첫 부분의 길이 (받기만 하고 쓰지 않는다)
 *           p2 (void*) - 두 번째 부분의 주소 (받기만 하고 쓰지 않는다)
 *           b2 (DWORD) - 두 번째 부분의 길이 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_Unlock()
 *  등록된 표 : gs_vDSBufVtbl
 */
static W32_HRESULT WIN32_ABI dsb_Unlock(W32_DSBUF_IMPL* self, void* p1, DWORD b1, void* p2, DWORD b2)
{ (void)self;(void)p1;(void)b1;(void)p2;(void)b2; return DS_OK; }
/**
 *  잃은 버퍼 되살리기. 할 일이 없다
 *
 *  입력   : self (W32_DSBUF_IMPL*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_Restore()
 *  등록된 표 : gs_vDSBufVtbl
 */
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

/**
 *  DirectSound의 다른 인터페이스 얻기. 자기 자신을 준다
 *
 *  입력   : self (W32_DS_OBJ*) - 이 함수를 부른 COM 개체 자신
 *           riid (const W32_GUID*) - 바라는 인터페이스의 번호(GUID) (받기만 하고 쓰지 않는다)
 *  출력   : ppv (void**) - 인터페이스 포인터를 받을 곳
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSVtbl] ds_QueryInterface()
 *  등록된 표 : gs_vDSVtbl
 */
static W32_HRESULT WIN32_ABI ds_QueryInterface(W32_DS_OBJ* self, const W32_GUID* riid, void** ppv)
{ (void)riid; if (ppv) { *ppv = self; self->refCount++; } return DS_OK; }
/**
 *  DirectSound를 쓰는 횟수 늘리기
 *
 *  입력   : self (W32_DS_OBJ*) - 이 함수를 부른 COM 개체 자신
 *  반환   : DWORD - 늘린 뒤의 횟수
 *  콜스택 : Win32 앱 → [gs_vDSVtbl] ds_AddRef()
 *  등록된 표 : gs_vDSVtbl
 */
static DWORD WIN32_ABI ds_AddRef(W32_DS_OBJ* self) { return (DWORD)(++self->refCount); }
/**
 *  DirectSound를 쓰는 횟수 줄이기
 *
 *  입력   : self (W32_DS_OBJ*) - 이 함수를 부른 COM 개체 자신
 *  반환   : DWORD - 줄인 뒤의 횟수
 *  콜스택 : Win32 앱 → [gs_vDSVtbl] ds_Release()
 *  등록된 표 : gs_vDSVtbl
 */
static DWORD WIN32_ABI ds_Release(W32_DS_OBJ* self) { if (self->refCount > 0) self->refCount--; return (DWORD)self->refCount; }
/**
 *  소리 버퍼 만들기(16개까지, 하나에 512KB까지)
 *
 *  기능   : 형식을 주지 않으면 22050Hz 16비트 스테레오로 한다.
 *  입력   : self (W32_DS_OBJ*) - 이 함수를 부른 COM 개체 자신
 *           desc (const W32_DSBUFFERDESC*) - 버퍼의 크기와 소리 형식
 *           pUnk (void*) - 묶어 쓰기용 바깥 개체 (받기만 하고 쓰지 않는다)
 *  출력   : ppBuf (W32_DSBUF_IMPL**) - 소리 버퍼
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDSVtbl] ds_CreateSoundBuffer()
 *  등록된 표 : gs_vDSVtbl
 *  호출하는 함수 : dx_get_state(), memset(), AllocateMemory()
 */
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
            memset(b, 0, sizeof(W32_DSBUF_IMPL));
            DWORD sz = (desc->dwBufferBytes > 0) ? desc->dwBufferBytes : 16384;
            if (sz > 512 * 1024) sz = 512 * 1024;
            b->data = (BYTE*)AllocateMemory(sz);
            if (!b->data) return DDERR_OUTOFMEMORY;
            memset(b->data, 0, (int)sz);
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
/**
 *  사운드 카드의 능력 얻기. 채우지 않는다
 *
 *  입력   : self (W32_DS_OBJ*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           caps (void*) - 능력 정보를 받을 곳 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSVtbl] ds_GetCaps()
 *  등록된 표 : gs_vDSVtbl
 */
static W32_HRESULT WIN32_ABI ds_GetCaps(W32_DS_OBJ* self, void* caps) { (void)self;(void)caps; return DS_OK; }
/**
 *  소리 버퍼를 하나 더 가리키기. 같은 버퍼를 준다
 *
 *  입력   : self (W32_DS_OBJ*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           src (W32_DSBUF_IMPL*) - 원본 버퍼
 *  출력   : dst (W32_DSBUF_IMPL**) - 같은 버퍼
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSVtbl] ds_DuplicateSoundBuffer()
 *  등록된 표 : gs_vDSVtbl
 */
static W32_HRESULT WIN32_ABI ds_DuplicateSoundBuffer(W32_DS_OBJ* self, W32_DSBUF_IMPL* src, W32_DSBUF_IMPL** dst)
{ (void)self; if (dst) { *dst = src; if (src) src->refCount++; } return DS_OK; }
/**
 *  소리를 낼 창 정하기
 *
 *  입력   : self (W32_DS_OBJ*) - 이 함수를 부른 COM 개체 자신
 *           hwnd (W32_HWND) - 창 핸들
 *           level (DWORD) - 독차지 정도 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSVtbl] ds_SetCooperativeLevel()
 *  등록된 표 : gs_vDSVtbl
 */
static W32_HRESULT WIN32_ABI ds_SetCooperativeLevel(W32_DS_OBJ* self, W32_HWND hwnd, DWORD level)
{ (void)level; self->hwnd = hwnd; return DS_OK; }
/**
 *  사운드 메모리 정리하기. 할 일이 없다
 *
 *  입력   : self (W32_DS_OBJ*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSVtbl] ds_Compact()
 *  등록된 표 : gs_vDSVtbl
 */
static W32_HRESULT WIN32_ABI ds_Compact(W32_DS_OBJ* self) { (void)self; return DS_OK; }
/**
 *  스피커 구성 얻기
 *
 *  입력   : self (W32_DS_OBJ*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *  출력   : cfg (DWORD*) - 2
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSVtbl] ds_GetSpeakerConfig()
 *  등록된 표 : gs_vDSVtbl
 */
static W32_HRESULT WIN32_ABI ds_GetSpeakerConfig(W32_DS_OBJ* self, DWORD* cfg) { (void)self; if (cfg) *cfg = 2; return DS_OK; }
/**
 *  스피커 구성 바꾸기. 할 일이 없다
 *
 *  입력   : self (W32_DS_OBJ*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           cfg (DWORD) - 구성 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSVtbl] ds_SetSpeakerConfig()
 *  등록된 표 : gs_vDSVtbl
 */
static W32_HRESULT WIN32_ABI ds_SetSpeakerConfig(W32_DS_OBJ* self, DWORD cfg) { (void)self;(void)cfg; return DS_OK; }
/**
 *  DirectSound 준비. 할 일이 없다
 *
 *  입력   : self (W32_DS_OBJ*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *           g (W32_GUID*) - 바라는 장치나 인터페이스의 번호(GUID) (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDSVtbl] ds_Initialize()
 *  등록된 표 : gs_vDSVtbl
 */
static W32_HRESULT WIN32_ABI ds_Initialize(W32_DS_OBJ* self, W32_GUID* g) { (void)self;(void)g; return DS_OK; }

static void* gs_vDSVtbl[] = {
    (void*)ds_QueryInterface, (void*)ds_AddRef, (void*)ds_Release,
    (void*)ds_CreateSoundBuffer, (void*)ds_GetCaps, (void*)ds_DuplicateSoundBuffer,
    (void*)ds_SetCooperativeLevel, (void*)ds_Compact, (void*)ds_GetSpeakerConfig,
    (void*)ds_SetSpeakerConfig, (void*)ds_Initialize
};

/**
 *  DirectSound 개체 만들기. 프로그램에 하나만 만든다
 *
 *  입력   : guid (W32_GUID*) - 바라는 장치나 인터페이스의 번호(GUID) (받기만 하고 쓰지 않는다)
 *           pUnk (void*) - 묶어 쓰기용 바깥 개체 (받기만 하고 쓰지 않는다)
 *  출력   : ppDS (W32_DS_OBJ**) - DirectSound 개체
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_DirectSoundCreate() → (그 뒤로는 개체의 함수 표 gs_vDSVtbl로 직접 부른다)
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), dx_get_state(), AllocateMemory(), memset()
 */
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
        memset(ds, 0, sizeof(W32_DS_OBJ));
        ds->lpVtbl = gs_vDSVtbl;
        ds->refCount = 1;
        ds->ownerProc = pProc;
        st->dsObj = ds;
    }
    *ppDS = st->dsObj;
    return DS_OK;
}
/**
 *  사운드 카드 목록 얻기. 콜백을 부르지 않는다
 *
 *  입력   : cb (void*) - 하나마다 부를 콜백 함수 (받기만 하고 쓰지 않는다)
 *           ctx (void*) - 콜백에 넘길 값 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DS_OK
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_DirectSoundEnumerateA()
 *  등록된 표 : gs_vDXExports
 */
static W32_HRESULT WIN32_ABI w32_DirectSoundEnumerateA(void* cb, void* ctx) { (void)cb;(void)ctx; return DS_OK; }

// ============================================================================
// DirectInput (dinput.dll / dinput8.dll) & DirectPlay (dplayx.dll)
// ============================================================================
/**
 *  입력 장치의 다른 인터페이스 얻기. 자기 자신을 준다
 *
 *  입력   : self (W32_DIDEV_OBJ*) - 이 함수를 부른 COM 개체 자신
 *           r (const W32_GUID*) - 바라는 인터페이스의 번호(GUID) (받기만 하고 쓰지 않는다)
 *  출력   : p (void**) - 인터페이스 포인터를 받을 곳
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDIDevVtbl] did_QueryInterface()
 *  등록된 표 : gs_vDIDevVtbl
 */
static W32_HRESULT WIN32_ABI did_QueryInterface(W32_DIDEV_OBJ* self, const W32_GUID* r, void** p)
{ (void)r; if (p) { *p = self; self->refCount++; } return DD_OK; }
/**
 *  입력 장치를 쓰는 횟수 늘리기
 *
 *  입력   : self (W32_DIDEV_OBJ*) - 이 함수를 부른 COM 개체 자신
 *  반환   : DWORD - 늘린 뒤의 횟수
 *  콜스택 : Win32 앱 → [gs_vDIDevVtbl] did_AddRef()
 *  등록된 표 : gs_vDIDevVtbl
 */
static DWORD WIN32_ABI did_AddRef(W32_DIDEV_OBJ* self) { return (DWORD)(++self->refCount); }
/**
 *  입력 장치를 쓰는 횟수 줄이기
 *
 *  입력   : self (W32_DIDEV_OBJ*) - 이 함수를 부른 COM 개체 자신
 *  반환   : DWORD - 줄인 뒤의 횟수
 *  콜스택 : Win32 앱 → [gs_vDIDevVtbl] did_Release()
 *  등록된 표 : gs_vDIDevVtbl
 */
static DWORD WIN32_ABI did_Release(W32_DIDEV_OBJ* self) { if (self->refCount > 0) self->refCount--; return (DWORD)self->refCount; }
/**
 *  아직 하지 않는 입력 장치 함수들을 대신하는 빈 함수. 성공했다고만 답한다
 *
 *  입력   : self (void*) - 이 함수를 부른 COM 개체 자신 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDIDevVtbl] did_StubOk()
 *  등록된 표 : gs_vDIDevVtbl, gs_vDIVtbl
 */
static W32_HRESULT WIN32_ABI did_StubOk(void* self) { (void)self; return DD_OK; }
/**
 *  키보드의 모든 키 상태 읽기
 *
 *  기능   : 창이 받은 키(keyState)를 그대로 준다. 가상 키 번호 순서이며, DirectInput의 스캔 코드 순서로 바꾸지는 않는다. 키보드가 아니면
 *           0으로 채운다.
 *  입력   : self (W32_DIDEV_OBJ*) - 이 함수를 부른 COM 개체 자신
 *           cbData (DWORD) - 버퍼 크기
 *  출력   : lpvData (void*) - 키마다 1바이트(눌려 있으면 0x80)
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDIDevVtbl] did_GetDeviceState()
 *  등록된 표 : gs_vDIDevVtbl
 *  호출하는 함수 : memset()
 */
static W32_HRESULT WIN32_ABI did_GetDeviceState(W32_DIDEV_OBJ* self, DWORD cbData, void* lpvData)
{
    if (!lpvData || cbData == 0) return DDERR_INVALIDPARAMS;
    memset(lpvData, 0, (int)cbData);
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

/**
 *  DirectInput의 다른 인터페이스 얻기. 자기 자신을 준다
 *
 *  입력   : self (W32_DI_OBJ*) - 이 함수를 부른 COM 개체 자신
 *           r (const W32_GUID*) - 바라는 인터페이스의 번호(GUID) (받기만 하고 쓰지 않는다)
 *  출력   : p (void**) - 인터페이스 포인터를 받을 곳
 *  반환   : W32_HRESULT - 항상 DD_OK
 *  콜스택 : Win32 앱 → [gs_vDIVtbl] di_QueryInterface()
 *  등록된 표 : gs_vDIVtbl
 */
static W32_HRESULT WIN32_ABI di_QueryInterface(W32_DI_OBJ* self, const W32_GUID* r, void** p)
{ (void)r; if (p) { *p = self; self->refCount++; } return DD_OK; }
/**
 *  DirectInput을 쓰는 횟수 늘리기
 *
 *  입력   : self (W32_DI_OBJ*) - 이 함수를 부른 COM 개체 자신
 *  반환   : DWORD - 늘린 뒤의 횟수
 *  콜스택 : Win32 앱 → [gs_vDIVtbl] di_AddRef()
 *  등록된 표 : gs_vDIVtbl
 */
static DWORD WIN32_ABI di_AddRef(W32_DI_OBJ* self) { return (DWORD)(++self->refCount); }
/**
 *  DirectInput을 쓰는 횟수 줄이기
 *
 *  입력   : self (W32_DI_OBJ*) - 이 함수를 부른 COM 개체 자신
 *  반환   : DWORD - 줄인 뒤의 횟수
 *  콜스택 : Win32 앱 → [gs_vDIVtbl] di_Release()
 *  등록된 표 : gs_vDIVtbl
 */
static DWORD WIN32_ABI di_Release(W32_DI_OBJ* self) { if (self->refCount > 0) self->refCount--; return (DWORD)self->refCount; }
/**
 *  입력 장치 만들기. 무엇을 바라든 키보드를 준다
 *
 *  입력   : self (W32_DI_OBJ*) - 이 함수를 부른 COM 개체 자신
 *           rguid (const W32_GUID*) - 바라는 장치나 인터페이스의 번호(GUID) (받기만 하고 쓰지 않는다)
 *           pUnk (void*) - 묶어 쓰기용 바깥 개체 (받기만 하고 쓰지 않는다)
 *  출력   : ppDev (W32_DIDEV_OBJ**) - 입력 장치
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDIVtbl] di_CreateDevice()
 *  등록된 표 : gs_vDIVtbl
 *  호출하는 함수 : dx_get_state()
 */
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

/**
 *  DirectInput 개체 만들기. 프로그램에 하나만 만든다
 *
 *  입력   : hinst (W32_HINSTANCE) - 프로그램의 인스턴스 핸들 (받기만 하고 쓰지 않는다)
 *           ver (DWORD) - 바라는 버전 (받기만 하고 쓰지 않는다)
 *           pUnk (void*) - 묶어 쓰기용 바깥 개체 (받기만 하고 쓰지 않는다)
 *  출력   : ppDI (W32_DI_OBJ**) - DirectInput 개체
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_DirectInputCreateA() → (그 뒤로는 개체의 함수 표 gs_vDIVtbl로 직접 부른다)
 *  등록된 표 : gs_vDXExports
 *  호출하는 곳 : w32_DirectInput8Create()
 *  호출하는 함수 : Win32_GetCurrentProcess(), dx_get_state(), AllocateMemory(), memset()
 */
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
        memset(di, 0, sizeof(W32_DI_OBJ));
        di->lpVtbl = gs_vDIVtbl;
        di->refCount = 1;
        di->ownerProc = pProc;
        st->diObj = di;
    }
    *ppDI = st->diObj;
    return DD_OK;
}
/**
 *  DirectInput 8 개체 만들기. DirectInputCreate와 같다
 *
 *  입력   : h (W32_HINSTANCE) - 프로그램의 인스턴스 핸들
 *           v (DWORD) - 바라는 버전
 *           iid (const W32_GUID*) - 바라는 장치나 인터페이스의 번호(GUID) (받기만 하고 쓰지 않는다)
 *           u (void*) - 묶어 쓰기용 바깥 개체
 *  출력   : pp (void**) - DirectInput 개체
 *  반환   : W32_HRESULT - 성공하면 0(DD_OK), 실패하면 오류 번호
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_DirectInput8Create()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : w32_DirectInputCreateA()
 */
static W32_HRESULT WIN32_ABI w32_DirectInput8Create(W32_HINSTANCE h, DWORD v, const W32_GUID* iid, void** pp, void* u)
{ (void)iid; return w32_DirectInputCreateA(h, v, (W32_DI_OBJ**)pp, u); }
/**
 *  네트워크 대전 기능(DirectPlay) 만들기. 지원하지 않는다
 *
 *  입력   : g (W32_GUID*) - 바라는 장치나 인터페이스의 번호(GUID) (받기만 하고 쓰지 않는다)
 *           u (void*) - 묶어 쓰기용 바깥 개체 (받기만 하고 쓰지 않는다)
 *  출력   : pp (void**) - NULL
 *  반환   : W32_HRESULT - 항상 DDERR_UNSUPPORTED
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_DirectPlayCreate()
 *  등록된 표 : gs_vDXExports
 */
static W32_HRESULT WIN32_ABI w32_DirectPlayCreate(W32_GUID* g, void** pp, void* u)
{ (void)g;(void)u; if (pp) *pp = NULL; return DDERR_UNSUPPORTED; }

// ============================================================================
// WinMM (winmm.dll) — High-Res Game Clock & WaveOut / Sound APIs
// ============================================================================
/**
 *  켜진 뒤 지난 시간 얻기
 *
 *  입력   : 없음
 *  반환   : DWORD - 밀리초
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_timeGetTime()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : GetTickCount()
 */
static DWORD WIN32_ABI w32_timeGetTime(void) { return (DWORD)GetTickCount(); }
/**
 *  시계를 더 촘촘하게 해 달라고 하기. 기억만 한다
 *
 *  입력   : uPeriod (DWORD) - 간격(밀리초)
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_timeBeginPeriod()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : dx_get_state(), Win32_GetCurrentProcess()
 */
static DWORD WIN32_ABI w32_timeBeginPeriod(DWORD uPeriod)
{
    WIN32_DX_STATE* st = dx_get_state(Win32_GetCurrentProcess());
    if (st) st->mmPeriodMs = uPeriod;
    return 0;
}
/**
 *  촘촘한 시계 끝내기. 할 일이 없다
 *
 *  입력   : uPeriod (DWORD) - 간격(밀리초) (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_timeEndPeriod()
 *  등록된 표 : gs_vDXExports
 */
static DWORD WIN32_ABI w32_timeEndPeriod(DWORD uPeriod) { (void)uPeriod; return 0; }
/**
 *  시계의 범위 얻기
 *
 *  입력   : cb (DWORD) - 구조체의 크기
 *  출력   : lpCaps (DWORD*) - 최소 1, 최대 1000000(밀리초)
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_timeGetDevCaps()
 *  등록된 표 : gs_vDXExports
 */
static DWORD WIN32_ABI w32_timeGetDevCaps(DWORD* lpCaps, DWORD cb)
{
    if (lpCaps && cb >= 8) { lpCaps[0] = 1; lpCaps[1] = 1000000; }
    return 0;
}
/**
 *  정해진 시간 뒤에 함수를 부르게 하기. 흉내만 내며 함수는 불리지 않는다
 *
 *  입력   : delay (DWORD) - 기다릴 시간 (받기만 하고 쓰지 않는다)
 *           res (DWORD) - 허용 오차 (받기만 하고 쓰지 않는다)
 *           cb (void*) - 하나마다 부를 콜백 함수 (받기만 하고 쓰지 않는다)
 *           user (QWORD) - 함수에 넘길 값 (받기만 하고 쓰지 않는다)
 *           flags (DWORD) - 한 번인지 되풀이인지 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 항상 1(타이머 번호)
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_timeSetEvent()
 *  등록된 표 : gs_vDXExports
 */
static DWORD WIN32_ABI w32_timeSetEvent(DWORD delay, DWORD res, void* cb, QWORD user, DWORD flags)
{ (void)delay;(void)res;(void)cb;(void)user;(void)flags; return 1; }
/**
 *  타이머 없애기. 할 일이 없다
 *
 *  입력   : id (DWORD) - 타이머 번호 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_timeKillEvent()
 *  등록된 표 : gs_vDXExports
 */
static DWORD WIN32_ABI w32_timeKillEvent(DWORD id) { (void)id; return 0; }

/**
 *  소리를 낼 수 있는 장치 수 얻기
 *
 *  입력   : 없음
 *  반환   : DWORD - 사운드 장치가 있으면 1, 없으면 0
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveOutGetNumDevs()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : HDA_IsAvailable(), AC97_IsAvailable(), USB_Audio_IsAvailable()
 */
static DWORD WIN32_ABI w32_waveOutGetNumDevs(void)
{
    return (HDA_IsAvailable() || AC97_IsAvailable() || USB_Audio_IsAvailable()) ? 1 : 0;
}
/**
 *  소리 출력 열기
 *
 *  기능   : 8비트나 16비트, 1채널이나 2채널의 PCM만 받는다.
 *  입력   : devId (DWORD) - 장치 번호 (받기만 하고 쓰지 않는다)
 *           pwfx (const W32_WAVEFORMATEX*) - 소리 형식(채널 수, 표본 주파수, 비트 수)
 *           cb (QWORD) - 끝났을 때 알릴 곳 (받기만 하고 쓰지 않는다)
 *           inst (QWORD) - 알릴 때 넘길 값 (받기만 하고 쓰지 않는다)
 *           fdwOpen (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  출력   : phwo (W32_HANDLE*) - 소리 출력 핸들(0x9100)
 *  반환   : DWORD - 0 성공, 6 장치 없음, 32 지원하지 않는 형식
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveOutOpen()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), HDA_IsAvailable(), AC97_IsAvailable(), USB_Audio_IsAvailable()
 */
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
/**
 *  소리 자료를 보낼 준비하기
 *
 *  입력   : hwo (W32_HANDLE) - 소리 출력 핸들 (받기만 하고 쓰지 않는다)
 *           pwh (W32_WAVEHDR*) - 소리 자료 하나(주소, 길이, 상태)
 *           cb (DWORD) - 구조체의 크기 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveOutPrepareHeader()
 *  등록된 표 : gs_vDXExports
 */
static DWORD WIN32_ABI w32_waveOutPrepareHeader(W32_HANDLE hwo, W32_WAVEHDR* pwh, DWORD cb)
// [비트] 비트 1(WHDR_PREPARED) : 준비가 끝난 자료라는 표시
{ (void)hwo;(void)cb; if (pwh) pwh->dwFlags |= 2; return 0; }
/**
 *  소리 자료 내보내기
 *
 *  기능   : HDA → AC97 → USB 차례로 받아 주는 드라이버에 넘긴다. 드라이버가 자료를 자기 버퍼에 복사하므로 바로 "다 썼음"으로 표시한다.
 *  입력   : hwo (W32_HANDLE) - 소리 출력 핸들
 *           pwh (W32_WAVEHDR*) - 소리 자료 하나(주소, 길이, 상태)
 *           cb (DWORD) - 구조체의 크기 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 0 성공, 5 잘못된 핸들, 11 잘못된 자료, 1 실패
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveOutWrite()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), HDA_IsAvailable(), HDA_PlayPCM(), AC97_IsAvailable(), AC97_PlayPCM(), USB_Audio_IsAvailable(), USB_Audio_PlayPCM()
 */
static DWORD WIN32_ABI w32_waveOutWrite(W32_HANDLE hwo, W32_WAVEHDR* pwh, DWORD cb)
{
    (void)cb;
    WIN32_PROCESS* process = Win32_GetCurrentProcess();
    if (hwo != (W32_HANDLE)0x9100ULL || !process || !process->waveRate) return 5;
    // [비트] 비트 1(WHDR_PREPARED)이 꺼져 있으면 준비하지 않은 자료이므로 거절한다
    if (!pwh || !(pwh->dwFlags & 2) || !pwh->lpData || !pwh->dwBufferLength) return 11;
    BOOL ok = FALSE;
    if (HDA_IsAvailable())
        ok = HDA_PlayPCM(process, pwh->lpData, pwh->dwBufferLength, process->waveRate,
                         process->waveChannels, process->waveBits);
    if (!ok && AC97_IsAvailable())
        ok = AC97_PlayPCM(pwh->lpData, pwh->dwBufferLength, process->waveRate,
                          process->waveChannels, process->waveBits);
    if (!ok && USB_Audio_IsAvailable())
        ok = USB_Audio_PlayPCM(pwh->lpData, pwh->dwBufferLength, process->waveRate,
                               process->waveChannels, process->waveBits);
    if (!ok) return 1;
    // [비트] 비트 0(WHDR_DONE) : 다 썼으니 버퍼를 다시 써도 된다는 표시
    pwh->dwFlags |= 1;
    return 0;
}
/**
 *  소리 자료의 준비 풀기
 *
 *  입력   : hwo (W32_HANDLE) - 소리 출력 핸들 (받기만 하고 쓰지 않는다)
 *           pwh (W32_WAVEHDR*) - 소리 자료 하나(주소, 길이, 상태)
 *           cb (DWORD) - 구조체의 크기 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveOutUnprepareHeader()
 *  등록된 표 : gs_vDXExports
 */
static DWORD WIN32_ABI w32_waveOutUnprepareHeader(W32_HANDLE hwo, W32_WAVEHDR* pwh, DWORD cb)
// [비트] 비트 1(WHDR_PREPARED)을 지운다
{ (void)hwo;(void)cb; if (pwh) pwh->dwFlags &= ~2U; return 0; }
/**
 *  소리를 바로 멈추기(HDA만)
 *
 *  입력   : hwo (W32_HANDLE) - 소리 출력 핸들 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveOutReset()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : HDA_IsAvailable(), Win32_GetCurrentProcess(), HDA_Stop()
 */
static DWORD WIN32_ABI w32_waveOutReset(W32_HANDLE hwo)
{
    (void)hwo;
    if (HDA_IsAvailable()) HDA_Stop(Win32_GetCurrentProcess());
    return 0;
}
/**
 *  소리 출력 닫기
 *
 *  입력   : hwo (W32_HANDLE) - 소리 출력 핸들
 *  반환   : DWORD - 0 성공, 5 잘못된 핸들
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveOutClose()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), HDA_IsAvailable(), HDA_Stop()
 */
static DWORD WIN32_ABI w32_waveOutClose(W32_HANDLE hwo)
{
    WIN32_PROCESS* process = Win32_GetCurrentProcess();
    if (hwo != (W32_HANDLE)0x9100ULL || !process || !process->waveRate) return 5;
    if (HDA_IsAvailable()) HDA_Stop(process);
    process->waveRate = 0;
    return 0;
}
/**
 *  소리 크기 얻기. 항상 가장 크다고 답한다
 *
 *  입력   : hwo (W32_HANDLE) - 소리 출력 핸들 (받기만 하고 쓰지 않는다)
 *  출력   : vol (DWORD*) - 0xFFFFFFFF(왼쪽과 오른쪽 16비트씩)
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveOutGetVolume()
 *  등록된 표 : gs_vDXExports
 */
static DWORD WIN32_ABI w32_waveOutGetVolume(W32_HANDLE hwo, DWORD* vol) { (void)hwo; if (vol) *vol = 0xFFFFFFFFU; return 0; }
/**
 *  소리 크기 바꾸기. 할 일이 없다
 *
 *  입력   : hwo (W32_HANDLE) - 소리 출력 핸들 (받기만 하고 쓰지 않는다)
 *           vol (DWORD) - 소리 크기 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveOutSetVolume()
 *  등록된 표 : gs_vDXExports
 */
static DWORD WIN32_ABI w32_waveOutSetVolume(W32_HANDLE hwo, DWORD vol) { (void)hwo;(void)vol; return 0; }
/**
 *  소리 잠시 멈추기. 할 일이 없다
 *
 *  입력   : hwo (W32_HANDLE) - 소리 출력 핸들 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveOutPause()
 *  등록된 표 : gs_vDXExports
 */
static DWORD WIN32_ABI w32_waveOutPause(W32_HANDLE hwo) { (void)hwo; return 0; }
/**
 *  멈춘 소리 다시 내기. 할 일이 없다
 *
 *  입력   : hwo (W32_HANDLE) - 소리 출력 핸들 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveOutRestart()
 *  등록된 표 : gs_vDXExports
 */
static DWORD WIN32_ABI w32_waveOutRestart(W32_HANDLE hwo) { (void)hwo; return 0; }
/**
 *  소리 파일 틀기. 파일 대신 660Hz를 80밀리초 낸다
 *
 *  입력   : pszSound (const char*) - 파일 경로나 소리 이름 (받기만 하고 쓰지 않는다)
 *           hmod (W32_HMODULE) - 모듈(DLL 또는 프로그램) 핸들 (받기만 하고 쓰지 않는다)
 *           fdwSound (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_PlaySoundA()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : HDA_IsAvailable(), HDA_PlayTone(), AC97_IsAvailable(), AC97_PlayTone(), USB_Audio_IsAvailable(), USB_Audio_PlayTone()
 */
static W32_BOOL WIN32_ABI w32_PlaySoundA(const char* pszSound, W32_HMODULE hmod, DWORD fdwSound)
{
    (void)pszSound;(void)hmod;(void)fdwSound;
    if (HDA_IsAvailable()) HDA_PlayTone(660, 80);
    else if (AC97_IsAvailable()) AC97_PlayTone(660, 80);
    else if (USB_Audio_IsAvailable()) USB_Audio_PlayTone(660, 80);
    return 1;
}
/**
 *  미디어 장치에 명령 보내기. 할 일이 없다
 *
 *  입력   : id (DWORD) - 장치 번호 (받기만 하고 쓰지 않는다)
 *           msg (DWORD) - 명령 (받기만 하고 쓰지 않는다)
 *           p1 (QWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           p2 (QWORD) - 명령의 자료 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_mciSendCommandA()
 *  등록된 표 : gs_vDXExports
 */
static DWORD WIN32_ABI w32_mciSendCommandA(DWORD id, DWORD msg, QWORD p1, QWORD p2)
{ (void)id;(void)msg;(void)p1;(void)p2; return 0; }
/**
 *  미디어 장치에 글자로 명령 보내기. 할 일이 없다
 *
 *  입력   : cmd (const char*) - 명령 글자 (받기만 하고 쓰지 않는다)
 *           retLen (DWORD) - ret의 크기
 *           cb (W32_HWND) - 끝나면 알릴 창 (받기만 하고 쓰지 않는다)
 *  출력   : ret (char*) - 빈 글자
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_mciSendStringA()
 *  등록된 표 : gs_vDXExports
 */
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
    { "waveInGetNumDevs",       (void*)w32_waveInGetNumDevs },
    { "waveInGetDevCapsA",      (void*)w32_waveInGetDevCapsA },
    { "waveInGetDevCapsW",      (void*)w32_waveInGetDevCapsW },
    { "waveInOpen",             (void*)w32_waveInOpen },
    { "waveInPrepareHeader",    (void*)w32_waveInPrepareHeader },
    { "waveInUnprepareHeader",  (void*)w32_waveInUnprepareHeader },
    { "waveInAddBuffer",        (void*)w32_waveInAddBuffer },
    { "waveInStart",            (void*)w32_waveInStart },
    { "waveInStop",             (void*)w32_waveInStop },
    { "waveInReset",            (void*)w32_waveInReset },
    { "waveInClose",            (void*)w32_waveInClose },
    { "waveInGetPosition",      (void*)w32_waveInGetPosition },
    { "waveInGetID",            (void*)w32_waveInGetID },
    { "waveInGetErrorTextA",    (void*)w32_waveInGetErrorTextA },
    { "JG_MicInfo",             (void*)w32_JG_MicInfo },
    { "JG_MicGain",             (void*)w32_JG_MicGain },
    { "PlaySoundA",             (void*)w32_PlaySoundA },
    { "sndPlaySoundA",          (void*)w32_PlaySoundA },
    { "mciSendCommandA",        (void*)w32_mciSendCommandA },
    { "mciSendStringA",         (void*)w32_mciSendStringA },
    { NULL, NULL }
};

/**
 *  함수 이름으로 이 파일에 있는 함수의 주소 찾기
 *
 *  입력   : szFuncName (const char*) - 함수 이름
 *  반환   : void* - 함수 주소. 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetProcAddress() → Win32_ResolveImport() → Win32_ResolveDirectXImport()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetProcAddress() → wow_module_proc() → wow_get_import() → Win32_ResolveImport() → Win32_ResolveDirectXImport()
 *  호출하는 곳 : Win32_ResolveImport()
 *  호출하는 함수 : strcmp()
 */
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
