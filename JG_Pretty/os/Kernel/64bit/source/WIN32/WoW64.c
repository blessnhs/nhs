#include "WoW64.h"
#include "Win32API.h"
#include "Win32DirectX.h"
#include "../Descriptor.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Console.h"
#include "../Task.h"
#include "../MultiProcessor.h"
#include "../FS/vfs.h"
#include "../DebugLog.h"

static volatile BOOL gs_bFixed4MBInUse = FALSE;

#define WOW64_MAX_THUNKS     384
#define WOW64_THUNK_SIZE     16
#define WOW64_MAX_COM32      64

typedef QWORD (*WOW64_CUSTOM_HANDLER)(DWORD* args32);

typedef struct {
    BOOL                 used;
    void*                fn64;       // direct 64-bit WIN32_ABI target (if custom == NULL)
    WOW64_CUSTOM_HANDLER custom;     // struct-translating / COM32 wrapper handler
    BYTE                 argCount;
    BYTE                 isCdecl;
} WOW64_THUNK_ENTRY;

typedef struct {
    DWORD lpVtbl32;                  // 32-bit pointer to DWORD vtable array
    void* realObj64;                 // underlying 64-bit COM object pointer
    int   kind;                      // 1=DD, 2=DDSurf, 3=DDPal, 4=DS, 5=DSBuf
} WOW64_COM32_OBJ;

typedef struct {
    BYTE*            teb32;          // 4KB 32-bit Windows TEB (FS:[0])
    BYTE*            peb32;          // 4KB 32-bit Windows PEB (FS:[0x30])
    BYTE*            thunkCodeBuf;   // executable 32-bit thunk code pool (< 4GB)
    int              thunkCount;
    WOW64_THUNK_ENTRY thunks[WOW64_MAX_THUNKS];
    WOW64_COM32_OBJ* comObjs;        // array of WOW64_MAX_COM32 wrappers (< 4GB)
    DWORD*           vtblDD32;
    DWORD*           vtblDDSurf32;
    DWORD*           vtblDDPal32;
    DWORD*           vtblDS32;
    DWORD*           vtblDSBuf32;
    BOOL             usedFixed4MB;
} WOW64_STATE;

// 32-bit Windows struct definitions (exact x86 32-bit layout)
typedef struct {
    DWORD style, lpfnWndProc, cbClsExtra, cbWndExtra, hInstance;
    DWORD hIcon, hCursor, hbrBackground, lpszMenuName, lpszClassName;
} W32_WNDCLASSA32;

typedef struct {
    DWORD cbSize, style, lpfnWndProc, cbClsExtra, cbWndExtra, hInstance;
    DWORD hIcon, hCursor, hbrBackground, lpszMenuName, lpszClassName, hIconSm;
} W32_WNDCLASSEXA32;

typedef struct {
    DWORD hwnd, message, wParam, lParam, time;
    int   ptX, ptY;
} W32_MSG32;

typedef struct {
    DWORD hdc;
    int   fErase;
    W32_RECT rcPaint;
    int   fRestore, fIncUpdate;
    BYTE  rgbReserved[32];
} W32_PAINTSTRUCT32;

typedef struct {
    DWORD dwSize, dwFlags, dwHeight, dwWidth;
    int   lPitch;
    DWORD dwBackBufferCount, dwMipMapCount, dwAlphaBitDepth, dwReserved;
    DWORD lpSurface; // offset 36 on x86!
    W32_DDCOLORKEY ck1, ck2, ck3, ck4;
    W32_DDPIXELFORMAT ddpfPixelFormat;
    W32_DDSCAPS ddsCaps;
} W32_DDSURFACEDESC32;

typedef struct {
    DWORD dwSize, dwFlags, dwBufferBytes, dwReserved, lpwfxFormat;
} W32_DSBUFFERDESC32;

static int w64_tolower(int c) { return (c >= 'A' && c <= 'Z') ? (c + 32) : c; }
static int w64_stricmp(const char* a, const char* b)
{
    while (*a && *b)
    {
        int d = w64_tolower((unsigned char)*a) - w64_tolower((unsigned char)*b);
        if (d) return d;
        a++; b++;
    }
    return w64_tolower((unsigned char)*a) - w64_tolower((unsigned char)*b);
}

static WOW64_STATE* wow64_get_state(WIN32_PROCESS* pProc)
{
    return pProc ? (WOW64_STATE*)pProc->wow64State : NULL;
}

// Emit a 10-byte 32-bit thunk stub: mov eax, idx; jmp rel32 WoW64_Thunk32To64
static DWORD wow64_alloc_thunk(WOW64_STATE* st, void* fn64, WOW64_CUSTOM_HANDLER custom, BYTE argCount, BYTE isCdecl)
{
    if (!st || st->thunkCount >= WOW64_MAX_THUNKS) return 0;
    int idx = st->thunkCount++;
    st->thunks[idx].used     = TRUE;
    st->thunks[idx].fn64     = fn64;
    st->thunks[idx].custom   = custom;
    st->thunks[idx].argCount = argCount;
    st->thunks[idx].isCdecl  = isCdecl;

    BYTE* p = st->thunkCodeBuf + (QWORD)idx * WOW64_THUNK_SIZE;
    DWORD stubAddr = (DWORD)(QWORD)p;
    DWORD target   = (DWORD)(QWORD)&WoW64_Thunk32To64;
    int   rel      = (int)(target - (stubAddr + 10));

    p[0] = 0xB8; // mov eax, imm32
    p[1] = (BYTE)(idx & 0xFF);
    p[2] = (BYTE)((idx >> 8) & 0xFF);
    p[3] = (BYTE)((idx >> 16) & 0xFF);
    p[4] = (BYTE)((idx >> 24) & 0xFF);
    p[5] = 0xE9; // jmp rel32
    p[6] = (BYTE)(rel & 0xFF);
    p[7] = (BYTE)((rel >> 8) & 0xFF);
    p[8] = (BYTE)((rel >> 16) & 0xFF);
    p[9] = (BYTE)((rel >> 24) & 0xFF);
    return stubAddr;
}

static DWORD wow64_wrap_com32(WOW64_STATE* st, void* realObj64, int kind, DWORD* vtbl32)
{
    if (!st || !realObj64 || !st->comObjs) return 0;
    int i;
    for (i = 0; i < WOW64_MAX_COM32; i++)
    {
        if (st->comObjs[i].realObj64 == realObj64 && st->comObjs[i].kind == kind)
            return (DWORD)(QWORD)&st->comObjs[i];
    }
    for (i = 0; i < WOW64_MAX_COM32; i++)
    {
        if (st->comObjs[i].realObj64 == NULL)
        {
            st->comObjs[i].lpVtbl32  = (DWORD)(QWORD)vtbl32;
            st->comObjs[i].realObj64 = realObj64;
            st->comObjs[i].kind      = kind;
            return (DWORD)(QWORD)&st->comObjs[i];
        }
    }
    return 0;
}

// ============================================================================
// Generic MS x64 ABI Caller (passes up to 12 zero-extended 32-bit args!)
// ============================================================================
typedef QWORD (WIN32_ABI *FN_MSABI_12)(QWORD, QWORD, QWORD, QWORD, QWORD, QWORD,
                                       QWORD, QWORD, QWORD, QWORD, QWORD, QWORD);

static QWORD call_msabi_with_32args(void* fn64, const DWORD* args32, int argc)
{
    QWORD a[12];
    int i;
    for (i = 0; i < 12; i++) a[i] = (i < argc) ? (QWORD)args32[i] : 0ULL;
    FN_MSABI_12 f = (FN_MSABI_12)fn64;
    return f(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11]);
}

// ============================================================================
// Struct-Translating 32-bit Custom Handlers (User32 + DirectDraw32 + DirectSound32)
// ============================================================================
static QWORD h32_RegisterClassA(DWORD* a)
{
    const W32_WNDCLASSA32* src = (const W32_WNDCLASSA32*)(QWORD)a[0];
    if (!src) return 0;
    W32_WNDCLASSA dst;
    MemSet(&dst, 0, sizeof(dst));
    dst.style         = src->style;
    dst.lpfnWndProc   = (W32_WNDPROC)(QWORD)src->lpfnWndProc;
    dst.cbClsExtra    = (int)src->cbClsExtra;
    dst.cbWndExtra    = (int)src->cbWndExtra;
    dst.hInstance     = (W32_HINSTANCE)(QWORD)src->hInstance;
    dst.hIcon         = (W32_HICON)(QWORD)src->hIcon;
    dst.hCursor       = (W32_HCURSOR)(QWORD)src->hCursor;
    dst.hbrBackground = (W32_HBRUSH)(QWORD)src->hbrBackground;
    dst.lpszMenuName  = (const char*)(QWORD)src->lpszMenuName;
    dst.lpszClassName = (const char*)(QWORD)src->lpszClassName;
    typedef WORD (WIN32_ABI *FN)(const W32_WNDCLASSA*);
    FN fn = (FN)Win32_ResolveImport("user32.dll", "RegisterClassA");
    return (QWORD)fn(&dst);
}

static QWORD h32_RegisterClassExA(DWORD* a)
{
    const W32_WNDCLASSEXA32* src = (const W32_WNDCLASSEXA32*)(QWORD)a[0];
    if (!src) return 0;
    W32_WNDCLASSEXA dst;
    MemSet(&dst, 0, sizeof(dst));
    dst.cbSize        = sizeof(dst);
    dst.style         = src->style;
    dst.lpfnWndProc   = (W32_WNDPROC)(QWORD)src->lpfnWndProc;
    dst.hInstance     = (W32_HINSTANCE)(QWORD)src->hInstance;
    dst.hbrBackground = (W32_HBRUSH)(QWORD)src->hbrBackground;
    dst.lpszClassName = (const char*)(QWORD)src->lpszClassName;
    typedef WORD (WIN32_ABI *FN)(const W32_WNDCLASSEXA*);
    FN fn = (FN)Win32_ResolveImport("user32.dll", "RegisterClassExA");
    return (QWORD)fn(&dst);
}

static QWORD h32_GetMessageA(DWORD* a)
{
    W32_MSG32* m32 = (W32_MSG32*)(QWORD)a[0];
    W32_MSG m64;
    MemSet(&m64, 0, sizeof(m64));
    typedef W32_BOOL (WIN32_ABI *FN)(W32_MSG*, W32_HWND, W32_UINT, W32_UINT);
    FN fn = (FN)Win32_ResolveImport("user32.dll", "GetMessageA");
    W32_BOOL r = fn(&m64, (W32_HWND)(QWORD)a[1], a[2], a[3]);
    if (m32)
    {
        m32->hwnd = (DWORD)(QWORD)m64.hwnd;
        m32->message = m64.message;
        m32->wParam = (DWORD)m64.wParam;
        m32->lParam = (DWORD)m64.lParam;
        m32->time = m64.time;
        m32->ptX = m64.pt.x; m32->ptY = m64.pt.y;
    }
    return (QWORD)(DWORD)r;
}

static QWORD h32_PeekMessageA(DWORD* a)
{
    W32_MSG32* m32 = (W32_MSG32*)(QWORD)a[0];
    W32_MSG m64;
    MemSet(&m64, 0, sizeof(m64));
    typedef W32_BOOL (WIN32_ABI *FN)(W32_MSG*, W32_HWND, W32_UINT, W32_UINT, W32_UINT);
    FN fn = (FN)Win32_ResolveImport("user32.dll", "PeekMessageA");
    W32_BOOL r = fn(&m64, (W32_HWND)(QWORD)a[1], a[2], a[3], a[4]);
    if (r && m32)
    {
        m32->hwnd = (DWORD)(QWORD)m64.hwnd;
        m32->message = m64.message;
        m32->wParam = (DWORD)m64.wParam;
        m32->lParam = (DWORD)m64.lParam;
        m32->time = m64.time;
        m32->ptX = m64.pt.x; m32->ptY = m64.pt.y;
    }
    return (QWORD)(DWORD)r;
}

static QWORD h32_TranslateMessage(DWORD* a) { (void)a; return 1; }

static QWORD h32_DispatchMessageA(DWORD* a)
{
    const W32_MSG32* m32 = (const W32_MSG32*)(QWORD)a[0];
    if (!m32) return 0;
    W32_MSG m64;
    MemSet(&m64, 0, sizeof(m64));
    m64.hwnd = (W32_HWND)(QWORD)m32->hwnd;
    m64.message = m32->message;
    m64.wParam = (W32_WPARAM)m32->wParam;
    m64.lParam = (W32_LPARAM)(int)m32->lParam;
    m64.time = m32->time;
    m64.pt.x = m32->ptX; m64.pt.y = m32->ptY;
    typedef W32_LRESULT (WIN32_ABI *FN)(const W32_MSG*);
    FN fn = (FN)Win32_ResolveImport("user32.dll", "DispatchMessageA");
    return (QWORD)(DWORD)fn(&m64);
}

static QWORD h32_BeginPaint(DWORD* a)
{
    W32_PAINTSTRUCT32* ps32 = (W32_PAINTSTRUCT32*)(QWORD)a[1];
    W32_PAINTSTRUCT ps64;
    MemSet(&ps64, 0, sizeof(ps64));
    typedef W32_HDC (WIN32_ABI *FN)(W32_HWND, W32_PAINTSTRUCT*);
    FN fn = (FN)Win32_ResolveImport("user32.dll", "BeginPaint");
    W32_HDC hdc = fn((W32_HWND)(QWORD)a[0], &ps64);
    if (ps32)
    {
        ps32->hdc = (DWORD)(QWORD)hdc;
        ps32->fErase = ps64.fErase;
        ps32->rcPaint = ps64.rcPaint;
    }
    return (QWORD)(DWORD)(QWORD)hdc;
}

static QWORD h32_EndPaint(DWORD* a)
{
    W32_PAINTSTRUCT32* ps32 = (W32_PAINTSTRUCT32*)(QWORD)a[1];
    W32_PAINTSTRUCT ps64;
    MemSet(&ps64, 0, sizeof(ps64));
    if (ps32) ps64.hdc = (W32_HDC)(QWORD)ps32->hdc;
    typedef W32_BOOL (WIN32_ABI *FN)(W32_HWND, const W32_PAINTSTRUCT*);
    FN fn = (FN)Win32_ResolveImport("user32.dll", "EndPaint");
    return (QWORD)(DWORD)fn((W32_HWND)(QWORD)a[0], &ps64);
}

static QWORD h32_GetProcAddress(DWORD* a)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WOW64_STATE* st = wow64_get_state(pProc);
    const char* name = (const char*)(QWORD)a[1];
    if (!st || !name) return 0;
    void* fn64 = Win32_ResolveImport("", name);
    return (QWORD)wow64_alloc_thunk(st, fn64, NULL, 4, 0);
}

// ============================================================================
// DirectDraw32 & DirectSound32 COM Wrapper Thunks
// ============================================================================
static void ddsd_32_to_64(const W32_DDSURFACEDESC32* s, W32_DDSURFACEDESC* d)
{
    MemSet(d, 0, sizeof(W32_DDSURFACEDESC));
    d->dwSize = sizeof(W32_DDSURFACEDESC);
    d->dwFlags = s->dwFlags;
    d->dwHeight = s->dwHeight;
    d->dwWidth = s->dwWidth;
    d->lPitch = s->lPitch;
    d->dwBackBufferCount = s->dwBackBufferCount;
    d->lpSurface = (void*)(QWORD)s->lpSurface;
    d->ddpfPixelFormat = s->ddpfPixelFormat;
    d->ddsCaps = s->ddsCaps;
}

static void ddsd_64_to_32(const W32_DDSURFACEDESC* s, W32_DDSURFACEDESC32* d)
{
    d->dwFlags = s->dwFlags;
    d->dwHeight = s->dwHeight;
    d->dwWidth = s->dwWidth;
    d->lPitch = s->lPitch;
    d->dwBackBufferCount = s->dwBackBufferCount;
    d->lpSurface = (DWORD)(QWORD)s->lpSurface;
    d->ddpfPixelFormat = s->ddpfPixelFormat;
    d->ddsCaps = s->ddsCaps;
}

typedef W32_HRESULT (WIN32_ABI *COM64_FN0)(void*);
typedef W32_HRESULT (WIN32_ABI *COM64_FN1)(void*, QWORD);
typedef W32_HRESULT (WIN32_ABI *COM64_FN2)(void*, QWORD, QWORD);
typedef W32_HRESULT (WIN32_ABI *COM64_FN3)(void*, QWORD, QWORD, QWORD);
typedef W32_HRESULT (WIN32_ABI *COM64_FN4)(void*, QWORD, QWORD, QWORD, QWORD);
typedef W32_HRESULT (WIN32_ABI *COM64_FN5)(void*, QWORD, QWORD, QWORD, QWORD, QWORD);

static void** com64_vtbl(DWORD obj32)
{
    WOW64_COM32_OBJ* w = (WOW64_COM32_OBJ*)(QWORD)obj32;
    if (!w || !w->realObj64) return NULL;
    return *(void***)w->realObj64;
}

static void* com64_self(DWORD obj32)
{
    WOW64_COM32_OBJ* w = (WOW64_COM32_OBJ*)(QWORD)obj32;
    return w ? w->realObj64 : NULL;
}

// Generic COM32 OK / AddRef / Release
static QWORD com32_ok(DWORD* a) { (void)a; return 0; }
static QWORD com32_addref(DWORD* a) { (void)a; return 1; }

// IDirectDraw32 methods
static QWORD dd32_SetCooperativeLevel(DWORD* a)
{
    void** vt = com64_vtbl(a[0]);
    if (!vt) return DDERR_INVALIDPARAMS;
    return (QWORD)(DWORD)((COM64_FN2)vt[20])(com64_self(a[0]), (QWORD)a[1], (QWORD)a[2]);
}
static QWORD dd32_SetDisplayMode(DWORD* a)
{
    void** vt = com64_vtbl(a[0]);
    if (!vt) return DDERR_INVALIDPARAMS;
    return (QWORD)(DWORD)((COM64_FN3)vt[21])(com64_self(a[0]), (QWORD)a[1], (QWORD)a[2], (QWORD)a[3]);
}
static QWORD dd32_CreatePalette(DWORD* a)
{
    WOW64_STATE* st = wow64_get_state(Win32_GetCurrentProcess());
    void** vt = com64_vtbl(a[0]);
    DWORD* outPal32 = (DWORD*)(QWORD)a[3];
    if (!st || !vt || !outPal32) return DDERR_INVALIDPARAMS;
    void* pal64 = NULL;
    W32_HRESULT hr = ((COM64_FN4)vt[5])(com64_self(a[0]), (QWORD)a[1], (QWORD)a[2], (QWORD)&pal64, (QWORD)a[4]);
    if (hr == 0 && pal64) *outPal32 = wow64_wrap_com32(st, pal64, 3, st->vtblDDPal32);
    return (QWORD)(DWORD)hr;
}
static QWORD dd32_CreateSurface(DWORD* a)
{
    WOW64_STATE* st = wow64_get_state(Win32_GetCurrentProcess());
    void** vt = com64_vtbl(a[0]);
    const W32_DDSURFACEDESC32* d32 = (const W32_DDSURFACEDESC32*)(QWORD)a[1];
    DWORD* outSurf32 = (DWORD*)(QWORD)a[2];
    if (!st || !vt || !d32 || !outSurf32) return DDERR_INVALIDPARAMS;
    W32_DDSURFACEDESC d64;
    ddsd_32_to_64(d32, &d64);
    void* surf64 = NULL;
    W32_HRESULT hr = ((COM64_FN3)vt[6])(com64_self(a[0]), (QWORD)&d64, (QWORD)&surf64, (QWORD)a[3]);
    if (hr == 0 && surf64) *outSurf32 = wow64_wrap_com32(st, surf64, 2, st->vtblDDSurf32);
    return (QWORD)(DWORD)hr;
}

// IDirectDrawPalette32 methods
static QWORD ddp32_SetEntries(DWORD* a)
{
    void** vt = com64_vtbl(a[0]);
    if (!vt) return DDERR_INVALIDPARAMS;
    return (QWORD)(DWORD)((COM64_FN4)vt[6])(com64_self(a[0]), (QWORD)a[1], (QWORD)a[2], (QWORD)a[3], (QWORD)a[4]);
}

// IDirectDrawSurface32 methods
static QWORD dds32_Flip(DWORD* a)
{
    void** vt = com64_vtbl(a[0]);
    if (!vt) return DDERR_INVALIDPARAMS;
    void* ov64 = a[1] ? com64_self(a[1]) : NULL;
    return (QWORD)(DWORD)((COM64_FN2)vt[11])(com64_self(a[0]), (QWORD)ov64, (QWORD)a[2]);
}
static QWORD dds32_GetAttachedSurface(DWORD* a)
{
    WOW64_STATE* st = wow64_get_state(Win32_GetCurrentProcess());
    void** vt = com64_vtbl(a[0]);
    DWORD* outSurf32 = (DWORD*)(QWORD)a[2];
    if (!st || !vt || !outSurf32) return DDERR_INVALIDPARAMS;
    void* surf64 = NULL;
    W32_HRESULT hr = ((COM64_FN2)vt[12])(com64_self(a[0]), (QWORD)a[1], (QWORD)&surf64);
    if (hr == 0 && surf64) *outSurf32 = wow64_wrap_com32(st, surf64, 2, st->vtblDDSurf32);
    return (QWORD)(DWORD)hr;
}
static QWORD dds32_Lock(DWORD* a)
{
    void** vt = com64_vtbl(a[0]);
    W32_DDSURFACEDESC32* d32 = (W32_DDSURFACEDESC32*)(QWORD)a[2];
    if (!vt || !d32) return DDERR_INVALIDPARAMS;
    W32_DDSURFACEDESC d64;
    ddsd_32_to_64(d32, &d64);
    W32_HRESULT hr = ((COM64_FN4)vt[25])(com64_self(a[0]), (QWORD)a[1], (QWORD)&d64, (QWORD)a[3], (QWORD)a[4]);
    if (hr == 0) ddsd_64_to_32(&d64, d32);
    return (QWORD)(DWORD)hr;
}
static QWORD dds32_SetPalette(DWORD* a)
{
    void** vt = com64_vtbl(a[0]);
    if (!vt) return DDERR_INVALIDPARAMS;
    void* pal64 = a[1] ? com64_self(a[1]) : NULL;
    return (QWORD)(DWORD)((COM64_FN1)vt[31])(com64_self(a[0]), (QWORD)pal64);
}
static QWORD dds32_Unlock(DWORD* a)
{
    void** vt = com64_vtbl(a[0]);
    if (!vt) return DDERR_INVALIDPARAMS;
    return (QWORD)(DWORD)((COM64_FN1)vt[32])(com64_self(a[0]), (QWORD)a[1]);
}
static QWORD dds32_BltFast(DWORD* a)
{
    void** vt = com64_vtbl(a[0]);
    if (!vt) return DDERR_INVALIDPARAMS;
    void* src64 = a[3] ? com64_self(a[3]) : NULL;
    return (QWORD)(DWORD)((COM64_FN5)vt[7])(com64_self(a[0]), (QWORD)a[1], (QWORD)a[2], (QWORD)src64, (QWORD)a[4], (QWORD)a[5]);
}

// DirectSound32 COM methods
static QWORD ds32_CreateSoundBuffer(DWORD* a)
{
    WOW64_STATE* st = wow64_get_state(Win32_GetCurrentProcess());
    void** vt = com64_vtbl(a[0]);
    const W32_DSBUFFERDESC32* d32 = (const W32_DSBUFFERDESC32*)(QWORD)a[1];
    DWORD* outBuf32 = (DWORD*)(QWORD)a[2];
    if (!st || !vt || !d32 || !outBuf32) return DDERR_INVALIDPARAMS;
    W32_DSBUFFERDESC d64;
    d64.dwSize = sizeof(d64);
    d64.dwFlags = d32->dwFlags;
    d64.dwBufferBytes = d32->dwBufferBytes;
    d64.dwReserved = 0;
    d64.lpwfxFormat = (W32_WAVEFORMATEX*)(QWORD)d32->lpwfxFormat;
    void* buf64 = NULL;
    W32_HRESULT hr = ((COM64_FN3)vt[3])(com64_self(a[0]), (QWORD)&d64, (QWORD)&buf64, (QWORD)a[3]);
    if (hr == 0 && buf64) *outBuf32 = wow64_wrap_com32(st, buf64, 5, st->vtblDSBuf32);
    return (QWORD)(DWORD)hr;
}
static QWORD ds32_SetCooperativeLevel(DWORD* a)
{
    void** vt = com64_vtbl(a[0]);
    if (!vt) return DDERR_INVALIDPARAMS;
    return (QWORD)(DWORD)((COM64_FN2)vt[6])(com64_self(a[0]), (QWORD)a[1], (QWORD)a[2]);
}
static QWORD dsb32_Lock(DWORD* a)
{
    void** vt = com64_vtbl(a[0]);
    if (!vt) return DDERR_INVALIDPARAMS;
    void *p1 = NULL, *p2 = NULL;
    DWORD b1 = 0, b2 = 0;
    typedef W32_HRESULT (WIN32_ABI *FN)(void*, DWORD, DWORD, void**, DWORD*, void**, DWORD*, DWORD);
    W32_HRESULT hr = ((FN)vt[11])(com64_self(a[0]), a[1], a[2], &p1, &b1, &p2, &b2, a[7]);
    if (a[3]) *(DWORD*)(QWORD)a[3] = (DWORD)(QWORD)p1;
    if (a[4]) *(DWORD*)(QWORD)a[4] = b1;
    if (a[5]) *(DWORD*)(QWORD)a[5] = (DWORD)(QWORD)p2;
    if (a[6]) *(DWORD*)(QWORD)a[6] = b2;
    return (QWORD)(DWORD)hr;
}
static QWORD dsb32_Play(DWORD* a)
{
    void** vt = com64_vtbl(a[0]);
    if (!vt) return DDERR_INVALIDPARAMS;
    return (QWORD)(DWORD)((COM64_FN3)vt[12])(com64_self(a[0]), (QWORD)a[1], (QWORD)a[2], (QWORD)a[3]);
}
static QWORD dsb32_SetCurrentPosition(DWORD* a)
{
    void** vt = com64_vtbl(a[0]);
    if (!vt) return DDERR_INVALIDPARAMS;
    return (QWORD)(DWORD)((COM64_FN1)vt[13])(com64_self(a[0]), (QWORD)a[1]);
}
static QWORD dsb32_Stop(DWORD* a)
{
    void** vt = com64_vtbl(a[0]);
    if (!vt) return DDERR_INVALIDPARAMS;
    return (QWORD)(DWORD)((COM64_FN0)vt[18])(com64_self(a[0]));
}

static QWORD h32_DirectDrawCreate(DWORD* a)
{
    WOW64_STATE* st = wow64_get_state(Win32_GetCurrentProcess());
    DWORD* outDD32 = (DWORD*)(QWORD)a[1];
    if (!st || !outDD32) return DDERR_INVALIDPARAMS;
    typedef W32_HRESULT (WIN32_ABI *FN)(void*, void**, void*);
    FN fn = (FN)Win32_ResolveImport("ddraw.dll", "DirectDrawCreate");
    void* dd64 = NULL;
    W32_HRESULT hr = fn((void*)(QWORD)a[0], &dd64, (void*)(QWORD)a[2]);
    if (hr == 0 && dd64) *outDD32 = wow64_wrap_com32(st, dd64, 1, st->vtblDD32);
    return (QWORD)(DWORD)hr;
}

static QWORD h32_DirectSoundCreate(DWORD* a)
{
    WOW64_STATE* st = wow64_get_state(Win32_GetCurrentProcess());
    DWORD* outDS32 = (DWORD*)(QWORD)a[1];
    if (!st || !outDS32) return DDERR_INVALIDPARAMS;
    typedef W32_HRESULT (WIN32_ABI *FN)(void*, void**, void*);
    FN fn = (FN)Win32_ResolveImport("dsound.dll", "DirectSoundCreate");
    void* ds64 = NULL;
    W32_HRESULT hr = fn((void*)(QWORD)a[0], &ds64, (void*)(QWORD)a[2]);
    if (hr == 0 && ds64) *outDS32 = wow64_wrap_com32(st, ds64, 4, st->vtblDS32);
    return (QWORD)(DWORD)hr;
}

static void wow64_init_com_vtables(WOW64_STATE* st)
{
    int i;
    st->vtblDD32     = (DWORD*)AllocateMemory(24 * sizeof(DWORD));
    st->vtblDDSurf32 = (DWORD*)AllocateMemory(36 * sizeof(DWORD));
    st->vtblDDPal32  = (DWORD*)AllocateMemory(8 * sizeof(DWORD));
    st->vtblDS32     = (DWORD*)AllocateMemory(12 * sizeof(DWORD));
    st->vtblDSBuf32  = (DWORD*)AllocateMemory(22 * sizeof(DWORD));

    DWORD thOk1 = wow64_alloc_thunk(st, NULL, com32_ok, 1, 0);
    DWORD thOk2 = wow64_alloc_thunk(st, NULL, com32_ok, 2, 0);
    DWORD thOk3 = wow64_alloc_thunk(st, NULL, com32_ok, 3, 0);
    DWORD thOk4 = wow64_alloc_thunk(st, NULL, com32_ok, 4, 0);
    DWORD thOk5 = wow64_alloc_thunk(st, NULL, com32_ok, 5, 0);
    DWORD thRef = wow64_alloc_thunk(st, NULL, com32_addref, 1, 0);

    // IDirectDraw32 (23 entries)
    for (i = 0; i < 23; i++) st->vtblDD32[i] = thOk1;
    st->vtblDD32[0]  = thOk3; st->vtblDD32[1] = thRef; st->vtblDD32[2] = thRef;
    st->vtblDD32[4]  = thOk4;
    st->vtblDD32[5]  = wow64_alloc_thunk(st, NULL, dd32_CreatePalette, 5, 0);
    st->vtblDD32[6]  = wow64_alloc_thunk(st, NULL, dd32_CreateSurface, 4, 0);
    st->vtblDD32[20] = wow64_alloc_thunk(st, NULL, dd32_SetCooperativeLevel, 3, 0);
    st->vtblDD32[21] = wow64_alloc_thunk(st, NULL, dd32_SetDisplayMode, 4, 0);
    st->vtblDD32[22] = thOk3;

    // IDirectDrawSurface32 (36 entries)
    for (i = 0; i < 36; i++) st->vtblDDSurf32[i] = thOk1;
    st->vtblDDSurf32[0]  = thOk3; st->vtblDDSurf32[1] = thRef; st->vtblDDSurf32[2] = thRef;
    st->vtblDDSurf32[7]  = wow64_alloc_thunk(st, NULL, dds32_BltFast, 6, 0);
    st->vtblDDSurf32[11] = wow64_alloc_thunk(st, NULL, dds32_Flip, 3, 0);
    st->vtblDDSurf32[12] = wow64_alloc_thunk(st, NULL, dds32_GetAttachedSurface, 3, 0);
    st->vtblDDSurf32[25] = wow64_alloc_thunk(st, NULL, dds32_Lock, 5, 0);
    st->vtblDDSurf32[31] = wow64_alloc_thunk(st, NULL, dds32_SetPalette, 2, 0);
    st->vtblDDSurf32[32] = wow64_alloc_thunk(st, NULL, dds32_Unlock, 2, 0);

    // IDirectDrawPalette32 (7 entries)
    for (i = 0; i < 7; i++) st->vtblDDPal32[i] = thOk1;
    st->vtblDDPal32[0] = thOk3; st->vtblDDPal32[1] = thRef; st->vtblDDPal32[2] = thRef;
    st->vtblDDPal32[6] = wow64_alloc_thunk(st, NULL, ddp32_SetEntries, 5, 0);

    // IDirectSound32 (11 entries)
    for (i = 0; i < 11; i++) st->vtblDS32[i] = thOk1;
    st->vtblDS32[0] = thOk3; st->vtblDS32[1] = thRef; st->vtblDS32[2] = thRef;
    st->vtblDS32[3] = wow64_alloc_thunk(st, NULL, ds32_CreateSoundBuffer, 4, 0);
    st->vtblDS32[6] = wow64_alloc_thunk(st, NULL, ds32_SetCooperativeLevel, 3, 0);

    // IDirectSoundBuffer32 (21 entries)
    for (i = 0; i < 21; i++) st->vtblDSBuf32[i] = thOk1;
    st->vtblDSBuf32[0]  = thOk3; st->vtblDSBuf32[1] = thRef; st->vtblDSBuf32[2] = thRef;
    st->vtblDSBuf32[11] = wow64_alloc_thunk(st, NULL, dsb32_Lock, 8, 0);
    st->vtblDSBuf32[12] = wow64_alloc_thunk(st, NULL, dsb32_Play, 4, 0);
    st->vtblDSBuf32[13] = wow64_alloc_thunk(st, NULL, dsb32_SetCurrentPosition, 2, 0);
    st->vtblDSBuf32[18] = wow64_alloc_thunk(st, NULL, dsb32_Stop, 1, 0);
    st->vtblDSBuf32[19] = thOk5;
}

// ============================================================================
// 32-bit x86 API Signature Table (exact stdcall argCount / cdecl flag)
// ============================================================================
typedef struct {
    const char*          name;
    BYTE                 argCount;
    BYTE                 isCdecl;
    WOW64_CUSTOM_HANDLER custom;
} WOW64_SIG;

static const WOW64_SIG gs_vWoW64Sigs[] = {
    // Custom struct-translating / COM32 wrappers
    { "RegisterClassA",         1, 0, h32_RegisterClassA },
    { "RegisterClassExA",       1, 0, h32_RegisterClassExA },
    { "GetMessageA",            4, 0, h32_GetMessageA },
    { "PeekMessageA",           5, 0, h32_PeekMessageA },
    { "TranslateMessage",       1, 0, h32_TranslateMessage },
    { "DispatchMessageA",       1, 0, h32_DispatchMessageA },
    { "BeginPaint",             2, 0, h32_BeginPaint },
    { "EndPaint",               2, 0, h32_EndPaint },
    { "GetProcAddress",         2, 0, h32_GetProcAddress },
    { "DirectDrawCreate",       3, 0, h32_DirectDrawCreate },
    { "DirectSoundCreate",      3, 0, h32_DirectSoundCreate },

    // kernel32.dll stdcall arg counts
    { "GetStdHandle",           1, 0, NULL },
    { "WriteConsoleA",          5, 0, NULL },
    { "ReadConsoleA",           5, 0, NULL },
    { "SetConsoleTitleA",       1, 0, NULL },
    { "CreateFileA",            7, 0, NULL },
    { "ReadFile",               5, 0, NULL },
    { "WriteFile",              5, 0, NULL },
    { "CloseHandle",            1, 0, NULL },
    { "SetFilePointer",         4, 0, NULL },
    { "GetFileSize",            2, 0, NULL },
    { "GetFileAttributesA",     1, 0, NULL },
    { "DeleteFileA",            1, 0, NULL },
    { "CreateDirectoryA",       2, 0, NULL },
    { "GetProcessHeap",         0, 0, NULL },
    { "HeapAlloc",              3, 0, NULL },
    { "HeapReAlloc",            4, 0, NULL },
    { "HeapFree",               3, 0, NULL },
    { "VirtualAlloc",           4, 0, NULL },
    { "VirtualFree",            3, 0, NULL },
    { "GlobalAlloc",            2, 0, NULL },
    { "GlobalFree",             1, 0, NULL },
    { "GlobalLock",             1, 0, NULL },
    { "GlobalUnlock",           1, 0, NULL },
    { "GetTickCount",           0, 0, NULL },
    { "Sleep",                  1, 0, NULL },
    { "GetLocalTime",           1, 0, NULL },
    { "QueryPerformanceCounter",1, 0, NULL },
    { "QueryPerformanceFrequency",1,0,NULL },
    { "GetCommandLineA",        0, 0, NULL },
    { "GetModuleHandleA",       1, 0, NULL },
    { "LoadLibraryA",           1, 0, NULL },
    { "FreeLibrary",            1, 0, NULL },
    { "GetLastError",           0, 0, NULL },
    { "SetLastError",           1, 0, NULL },
    { "GetCurrentProcessId",    0, 0, NULL },
    { "GetCurrentThreadId",     0, 0, NULL },
    { "OutputDebugStringA",     1, 0, NULL },
    { "ExitProcess",            1, 0, NULL },
    { "CreateThread",           6, 0, NULL },
    { "WaitForSingleObject",    2, 0, NULL },
    { "CreateEventA",           4, 0, NULL },
    { "SetEvent",               1, 0, NULL },
    { "ResetEvent",             1, 0, NULL },
    { "CreateMutexA",           3, 0, NULL },
    { "ReleaseMutex",           1, 0, NULL },
    { "CreateFileMappingA",     6, 0, NULL },
    { "MapViewOfFile",          5, 0, NULL },
    { "UnmapViewOfFile",        1, 0, NULL },
    { "InitializeCriticalSection",1,0,NULL },
    { "EnterCriticalSection",   1, 0, NULL },
    { "LeaveCriticalSection",   1, 0, NULL },
    { "DeleteCriticalSection",  1, 0, NULL },
    { "lstrlenA",               1, 0, NULL },
    { "lstrcpyA",               2, 0, NULL },
    { "lstrcatA",               2, 0, NULL },
    { "lstrcmpA",               2, 0, NULL },

    // user32.dll stdcall arg counts
    { "CreateWindowExA",       12, 0, NULL },
    { "ShowWindow",             2, 0, NULL },
    { "UpdateWindow",           1, 0, NULL },
    { "DestroyWindow",          1, 0, NULL },
    { "SetWindowTextA",         2, 0, NULL },
    { "GetWindowTextA",         3, 0, NULL },
    { "GetClientRect",          2, 0, NULL },
    { "GetWindowRect",          2, 0, NULL },
    { "InvalidateRect",         3, 0, NULL },
    { "GetDC",                  1, 0, NULL },
    { "ReleaseDC",              2, 0, NULL },
    { "FillRect",               3, 0, NULL },
    { "DrawTextA",              5, 0, NULL },
    { "DefWindowProcA",         4, 0, NULL },
    { "PostMessageA",           4, 0, NULL },
    { "SendMessageA",           4, 0, NULL },
    { "PostQuitMessage",        1, 0, NULL },
    { "MessageBoxA",            4, 0, NULL },
    { "SetTimer",               4, 0, NULL },
    { "KillTimer",              2, 0, NULL },
    { "GetAsyncKeyState",       1, 0, NULL },
    { "GetKeyState",            1, 0, NULL },
    { "GetCursorPos",           1, 0, NULL },
    { "SetCursorPos",           2, 0, NULL },
    { "ScreenToClient",         2, 0, NULL },
    { "ShowCursor",             1, 0, NULL },
    { "GetSystemMetrics",       1, 0, NULL },
    { "LoadCursorA",            2, 0, NULL },
    { "LoadIconA",              2, 0, NULL },
    { "wsprintfA",              0, 1, NULL }, // cdecl!

    // gdi32.dll stdcall arg counts
    { "GetStockObject",         1, 0, NULL },
    { "CreateSolidBrush",       1, 0, NULL },
    { "CreatePen",              3, 0, NULL },
    { "CreateCompatibleDC",     1, 0, NULL },
    { "DeleteDC",               1, 0, NULL },
    { "CreateCompatibleBitmap", 3, 0, NULL },
    { "CreateDIBSection",       6, 0, NULL },
    { "SelectObject",           2, 0, NULL },
    { "DeleteObject",           1, 0, NULL },
    { "SetTextColor",           2, 0, NULL },
    { "SetBkColor",             2, 0, NULL },
    { "SetBkMode",              2, 0, NULL },
    { "TextOutA",               5, 0, NULL },
    { "Rectangle",              5, 0, NULL },
    { "Ellipse",                5, 0, NULL },
    { "MoveToEx",               4, 0, NULL },
    { "LineTo",                 3, 0, NULL },
    { "SetPixel",               4, 0, NULL },
    { "GetPixel",               3, 0, NULL },
    { "BitBlt",                 9, 0, NULL },
    { "StretchBlt",            11, 0, NULL },
    { "StretchDIBits",         13, 0, NULL },
    { "SetDIBitsToDevice",     12, 0, NULL },
    { "SetStretchBltMode",      2, 0, NULL },
    { "PatBlt",                 6, 0, NULL },
    { "GetDeviceCaps",          2, 0, NULL },
    { "GetTextMetricsA",        2, 0, NULL },

    // user32.dll Phase 3 additions (Clipboard, Menus, Scrollbars, Frames)
    { "OpenClipboard",          1, 0, NULL },
    { "CloseClipboard",         0, 0, NULL },
    { "EmptyClipboard",         0, 0, NULL },
    { "SetClipboardData",       2, 0, NULL },
    { "GetClipboardData",       1, 0, NULL },
    { "IsClipboardFormatAvailable", 1, 0, NULL },
    { "EnumClipboardFormats",   1, 0, NULL },
    { "CreateMenu",             0, 0, NULL },
    { "CreatePopupMenu",        0, 0, NULL },
    { "DestroyMenu",            1, 0, NULL },
    { "AppendMenuA",            4, 0, NULL },
    { "AppendMenuW",            4, 0, NULL },
    { "InsertMenuA",            5, 0, NULL },
    { "SetMenu",                2, 0, NULL },
    { "GetMenu",                1, 0, NULL },
    { "DrawMenuBar",            1, 0, NULL },
    { "GetSubMenu",             2, 0, NULL },
    { "EnableMenuItem",         3, 0, NULL },
    { "CheckMenuItem",          3, 0, NULL },
    { "TrackPopupMenu",         7, 0, NULL },
    { "SetScrollInfo",          4, 0, NULL },
    { "GetScrollInfo",          3, 0, NULL },
    { "SetScrollRange",         5, 0, NULL },
    { "GetScrollRange",         4, 0, NULL },
    { "SetScrollPos",           4, 0, NULL },
    { "GetScrollPos",           2, 0, NULL },
    { "ShowScrollBar",          3, 0, NULL },
    { "FrameRect",              3, 0, NULL },
    { "DrawEdge",               4, 0, NULL },
    { "DrawFocusRect",          2, 0, NULL },
    { "InvertRect",             2, 0, NULL },
    { "MoveWindow",             6, 0, NULL },
    { "SetWindowPos",           7, 0, NULL },
    { "IsWindow",               1, 0, NULL },
    { "IsWindowVisible",        1, 0, NULL },
    { "IsIconic",               1, 0, NULL },
    { "IsZoomed",               1, 0, NULL },
    { "BringWindowToTop",       1, 0, NULL },
    { "GetDoubleClickTime",     0, 0, NULL },
    { "GetSysColor",            1, 0, NULL },
    { "GetSysColorBrush",       1, 0, NULL },
    { "SystemParametersInfoA",  4, 0, NULL },
    { "MapVirtualKeyA",         2, 0, NULL },
    { "MessageBeep",            1, 0, NULL },
    { "GetSystemInfo",          1, 0, NULL },
    { "GetSystemTimeAsFileTime",1, 0, NULL },
    { "GetEnvironmentVariableA",3, 0, NULL },
    { "ShellExecuteA",          6, 0, NULL },

    // winmm.dll stdcall arg counts
    { "timeGetTime",            0, 0, NULL },
    { "timeBeginPeriod",        1, 0, NULL },
    { "timeEndPeriod",          1, 0, NULL },
    { "PlaySoundA",             3, 0, NULL },
    { "waveOutGetNumDevs",      0, 0, NULL },
    { "waveOutOpen",            6, 0, NULL },
    { "waveOutPrepareHeader",   3, 0, NULL },
    { "waveOutWrite",           3, 0, NULL },
    { "waveOutUnprepareHeader", 3, 0, NULL },
    { "waveOutReset",           1, 0, NULL },
    { "waveOutClose",           1, 0, NULL },

    // msvcrt.dll cdecl
    { "printf",                 0, 1, NULL },
    { "sprintf",                0, 1, NULL },
    { "puts",                   1, 1, NULL },
    { "malloc",                 1, 1, NULL },
    { "free",                   1, 1, NULL },
    { "memcpy",                 3, 1, NULL },
    { "memset",                 3, 1, NULL },
    { "strlen",                 1, 1, NULL },
    { "strcpy",                 2, 1, NULL },
    { "strcmp",                 2, 1, NULL },
    { "exit",                   1, 1, NULL },
    { NULL, 0, 0, NULL }
};

static DWORD wow64_resolve_import32(WOW64_STATE* st, const char* dllName, const char* funcName, BOOL* missing)
{
    // Normalize 32-bit stdcall decoration (e.g. "_Sleep@4" or "Sleep@4" -> "Sleep")
    char clean[128];
    const char* s = funcName ? funcName : "";
    if (s[0] == '_' && s[1] >= 'A' && s[1] <= 'Z') s++;
    int n = 0;
    while (s[n] && s[n] != '@' && n < 127) { clean[n] = s[n]; n++; }
    clean[n] = '\0';

    int i;
    for (i = 0; gs_vWoW64Sigs[i].name != NULL; i++)
    {
        if (strcmp(gs_vWoW64Sigs[i].name, clean) == 0)
        {
            void* fn64 = gs_vWoW64Sigs[i].custom ? NULL : Win32_ResolveImport(dllName, clean);
            *missing = !gs_vWoW64Sigs[i].custom && Win32_IsMissingImport(fn64);
            if (*missing) return 0;
            return wow64_alloc_thunk(st, fn64, gs_vWoW64Sigs[i].custom,
                                     gs_vWoW64Sigs[i].argCount, gs_vWoW64Sigs[i].isCdecl);
        }
    }
    BOOL isCrt = (w64_stricmp(dllName, "msvcrt.dll") == 0 || w64_stricmp(dllName, "ucrtbase.dll") == 0);
    void* fn64 = Win32_ResolveImport(dllName, clean);
    *missing = Win32_IsMissingImport(fn64);
    if (*missing) return 0;
    return wow64_alloc_thunk(st, fn64, NULL, 0, isCrt ? 1 : 0);
}

// ============================================================================
// Master C Dispatcher Invoked by WoW64Trampoline.asm
// ============================================================================
QWORD WoW64_DispatchAPI(DWORD thunkIdx, DWORD* pArgs32)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WOW64_STATE* st = wow64_get_state(pProc);
    if (!st || thunkIdx >= (DWORD)st->thunkCount)
        return 0;

    WOW64_THUNK_ENTRY* e = &st->thunks[thunkIdx];
    QWORD ret = 0;
    if (e->custom)
        ret = e->custom(pArgs32);
    else if (e->fn64)
        ret = call_msabi_with_32args(e->fn64, pArgs32, e->isCdecl ? 8 : (int)e->argCount);

    DWORD popBytes = e->isCdecl ? 0U : ((DWORD)e->argCount * 4U);
    return ((QWORD)popBytes << 32) | (ret & 0xFFFFFFFFULL);
}

// ============================================================================
// PE32 (32-bit x86) Detector, Loader, Relocator & IAT Binder
// ============================================================================
BOOL WoW64_IsPE32File(const BYTE* pbFile, QWORD qwFileSize)
{
    if (!pbFile || qwFileSize < sizeof(IMAGE_DOS_HEADER) + sizeof(IMAGE_NT_HEADERS32))
        return FALSE;
    const IMAGE_DOS_HEADER* pDos = (const IMAGE_DOS_HEADER*)pbFile;
    if (pDos->e_magic != IMAGE_DOS_SIGNATURE) return FALSE;
    if (pDos->e_lfanew < 0 || (QWORD)pDos->e_lfanew + sizeof(IMAGE_NT_HEADERS32) > qwFileSize) return FALSE;
    const IMAGE_NT_HEADERS32* pNt = (const IMAGE_NT_HEADERS32*)(pbFile + pDos->e_lfanew);
    return (pNt->Signature == IMAGE_NT_SIGNATURE &&
            pNt->FileHeader.Machine == IMAGE_FILE_MACHINE_I386 &&
            pNt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC) ? TRUE : FALSE;
}

BOOL WoW64_LoadPE32(const BYTE* pbFile, QWORD qwFileSize, WIN32_PROCESS* pProc, BOOL bSyncShell)
{
    if (!WoW64_IsPE32File(pbFile, qwFileSize) || !pProc)
        return FALSE;

    const IMAGE_DOS_HEADER* pDos = (const IMAGE_DOS_HEADER*)pbFile;
    const IMAGE_NT_HEADERS32* pNt = (const IMAGE_NT_HEADERS32*)(pbFile + pDos->e_lfanew);
    DWORD sizeOfImage = pNt->OptionalHeader.SizeOfImage;
    DWORD prefBase    = pNt->OptionalHeader.ImageBase;
    if (sizeOfImage == 0 || sizeOfImage > 32 * 1024 * 1024) return FALSE;

    IMAGE_DATA_DIRECTORY relDir = pNt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    BOOL hasReloc = (relDir.VirtualAddress != 0 && relDir.Size > 0) ? TRUE : FALSE;

    BYTE* imageBase = NULL;
    void* rawAlloc  = NULL;
    BOOL  usedFixed4MB = FALSE;

    // Non-relocatable 1998 PE32 binaries at 0x00400000 (up to 2MB) map directly in free 4MB..6MB region!
    if (!hasReloc && prefBase == 0x00400000U && sizeOfImage <= 0x200000U)
    {
        if (__sync_lock_test_and_set(&gs_bFixed4MBInUse, TRUE))
        {
            strcpy(pProc->loadError, "Another non-relocatable 32-bit PE32 app is already running");
            DebugLog_Write("WOW64", "FIXED4MB_BUSY path=%s", pProc->exePath);
            DebugLog_Flush();
            return FALSE;
        }
        imageBase = (BYTE*)0x00400000ULL;
        usedFixed4MB = TRUE;
    }
    else
    {
        rawAlloc = AllocateMemory((QWORD)sizeOfImage + 0x10000ULL);
        if (!rawAlloc) return FALSE;
        imageBase = (BYTE*)(((QWORD)rawAlloc + 0xFFFFULL) & ~0xFFFFULL);
    }
    MemSet(imageBase, 0, (int)sizeOfImage);

    // Copy headers + sections
    DWORD hdrBytes = pNt->OptionalHeader.SizeOfHeaders;
    if (hdrBytes > qwFileSize) hdrBytes = (DWORD)qwFileSize;
    if (hdrBytes > sizeOfImage) hdrBytes = sizeOfImage;
    MemCpy(imageBase, pbFile, (int)hdrBytes);

    const IMAGE_SECTION_HEADER* pSec = (const IMAGE_SECTION_HEADER*)(
        pbFile + pDos->e_lfanew + 4 + sizeof(IMAGE_FILE_HEADER) + pNt->FileHeader.SizeOfOptionalHeader);
    WORD s;
    for (s = 0; s < pNt->FileHeader.NumberOfSections; s++)
    {
        if (pSec[s].SizeOfRawData == 0) continue;
        if ((QWORD)pSec[s].PointerToRawData + pSec[s].SizeOfRawData > qwFileSize) continue;
        if ((QWORD)pSec[s].VirtualAddress + pSec[s].SizeOfRawData > sizeOfImage) continue;
        MemCpy(imageBase + pSec[s].VirtualAddress, pbFile + pSec[s].PointerToRawData, (int)pSec[s].SizeOfRawData);
    }

    // Apply 32-bit HIGHLOW base relocations
    int delta32 = (int)((DWORD)(QWORD)imageBase - prefBase);
    if (delta32 != 0 && hasReloc)
    {
        DWORD off = 0;
        while (off + sizeof(IMAGE_BASE_RELOCATION) <= relDir.Size)
        {
            IMAGE_BASE_RELOCATION* pRel = (IMAGE_BASE_RELOCATION*)(imageBase + relDir.VirtualAddress + off);
            if (pRel->SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION)) break;
            DWORD count = (pRel->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(WORD);
            WORD* entries = (WORD*)((BYTE*)pRel + sizeof(IMAGE_BASE_RELOCATION));
            DWORD j;
            for (j = 0; j < count; j++)
            {
                WORD type = entries[j] >> 12;
                WORD roff = entries[j] & 0x0FFF;
                if (type == IMAGE_REL_BASED_HIGHLOW)
                {
                    DWORD rva = pRel->VirtualAddress + roff;
                    if (rva + 4 <= sizeOfImage)
                        *(DWORD*)(imageBase + rva) += (DWORD)delta32;
                }
            }
            off += pRel->SizeOfBlock;
        }
    }

    // Allocate WoW64 per-process state (TEB32, PEB32, executable thunk pool, COM32 wrappers)
    WOW64_STATE* st = (WOW64_STATE*)AllocateMemory(sizeof(WOW64_STATE));
    if (!st)
    {
        if (usedFixed4MB) __sync_lock_release(&gs_bFixed4MBInUse);
        if (rawAlloc) FreeMemory(rawAlloc);
        return FALSE;
    }
    MemSet(st, 0, sizeof(WOW64_STATE));
    pProc->wow64State = st;
    st->usedFixed4MB = usedFixed4MB;
    st->teb32        = (BYTE*)AllocateMemory(4096);
    st->peb32        = (BYTE*)AllocateMemory(4096);
    st->thunkCodeBuf = (BYTE*)AllocateMemory(WOW64_MAX_THUNKS * WOW64_THUNK_SIZE);
    st->comObjs      = (WOW64_COM32_OBJ*)AllocateMemory(sizeof(WOW64_COM32_OBJ) * WOW64_MAX_COM32);
    if (!st->teb32 || !st->peb32 || !st->thunkCodeBuf || !st->comObjs)
    {
        WoW64_CleanupProcess(pProc);
        if (rawAlloc) FreeMemory(rawAlloc);
        return FALSE;
    }
    MemSet(st->teb32, 0, 4096);
    MemSet(st->peb32, 0, 4096);
    MemSet(st->thunkCodeBuf, 0xCC, WOW64_MAX_THUNKS * WOW64_THUNK_SIZE);
    MemSet(st->comObjs, 0, sizeof(WOW64_COM32_OBJ) * WOW64_MAX_COM32);

    // Populate real 32-bit Windows TEB32 (FS:[0]=SEH, FS:[0x18]=Self, FS:[0x30]=PEB32)
    DWORD* teb = (DWORD*)st->teb32;
    teb[0x00 / 4] = 0xFFFFFFFFU;
    teb[0x18 / 4] = (DWORD)(QWORD)st->teb32;
    teb[0x20 / 4] = 0x1001U;
    teb[0x24 / 4] = 0x1001U;
    teb[0x30 / 4] = (DWORD)(QWORD)st->peb32;
    DWORD* peb = (DWORD*)st->peb32;
    peb[0x08 / 4] = (DWORD)(QWORD)imageBase;

    wow64_init_com_vtables(st);

    IMAGE_DATA_DIRECTORY impDir = pNt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (impDir.VirtualAddress)
    {
        QWORD end = (QWORD)impDir.VirtualAddress + impDir.Size;
        if (end > sizeOfImage) goto invalidImports;
        BOOL terminated = FALSE;
        for (QWORD offset = impDir.VirtualAddress; offset + sizeof(IMAGE_IMPORT_DESCRIPTOR) <= end;
             offset += sizeof(IMAGE_IMPORT_DESCRIPTOR))
        {
            const IMAGE_IMPORT_DESCRIPTOR* desc = (const IMAGE_IMPORT_DESCRIPTOR*)(imageBase + offset);
            if (!desc->Name) { terminated = TRUE; break; }
            const char* dll = Win32_PEString(imageBase, sizeOfImage, desc->Name);
            QWORD ilt = desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk;
            QWORD iat = desc->FirstThunk;
            if (!dll || !ilt || !iat) goto invalidImports;
            for (;; ilt += sizeof(DWORD), iat += sizeof(DWORD))
            {
                if (ilt + sizeof(DWORD) > sizeOfImage || iat + sizeof(DWORD) > sizeOfImage)
                    goto invalidImports;
                DWORD import = *(DWORD*)(imageBase + ilt);
                if (!import) break;
                if (import & 0x80000000U)
                {
                    Win32_SetImportError(pProc, dll, NULL, import & 0xFFFF);
                    goto bindFailed;
                }

                const char* symbol = Win32_PEString(imageBase, sizeOfImage, (QWORD)import + sizeof(WORD));
                if (!symbol) goto invalidImports;
                BOOL missing = FALSE;
                DWORD thunk = wow64_resolve_import32(st, dll, symbol, &missing);
                if (!thunk)
                {
                    if (missing) Win32_SetImportError(pProc, dll, symbol, 0);
                    else strcpy(pProc->loadError, "WoW64 import thunk allocation failed");
                    goto bindFailed;
                }
                *(DWORD*)(imageBase + iat) = thunk;
            }
        }
        if (!terminated) goto invalidImports;
    }

    pProc->isPE32      = TRUE;
    pProc->wow64State  = st;
    pProc->imageBase   = imageBase;
    pProc->rawAlloc    = rawAlloc;
    pProc->imageSize   = sizeOfImage;
    pProc->entryPoint  = imageBase + pNt->OptionalHeader.AddressOfEntryPoint;
    pProc->subsystem   = pNt->OptionalHeader.Subsystem;
    if (bSyncShell)
        Printf("[WoW64] Loaded 32-bit PE32: %s @ 0x%X (Entry 0x%X, %d thunks)\n",
               pProc->exePath, (DWORD)(QWORD)imageBase, (DWORD)(QWORD)pProc->entryPoint, st->thunkCount);
    DebugLog_Write("WOW64", "LOAD_OK path=%s base=0x%X entry=0x%X thunks=%d fixed4m=%d",
                   pProc->exePath, (DWORD)(QWORD)imageBase, (DWORD)(QWORD)pProc->entryPoint,
                   st->thunkCount, usedFixed4MB ? 1 : 0);
    return TRUE;

invalidImports:
    strcpy(pProc->loadError, "PE32 import table is invalid");
bindFailed:
    DebugLog_Write("WOW64", "LOAD_FAIL path=%s err=%s", pProc->exePath, pProc->loadError);
    DebugLog_Flush();
    WoW64_CleanupProcess(pProc);
    if (rawAlloc) FreeMemory(rawAlloc);
    return FALSE;
}

DWORD WoW64_RunEntry32(WIN32_PROCESS* pProc)
{
    WOW64_STATE* st = wow64_get_state(pProc);
    if (!st) return 0;
    SetGDTCompat32FSBase((DWORD)(QWORD)st->teb32);
    DWORD args[4] = { (DWORD)(QWORD)pProc->imageBase, 0, (DWORD)(QWORD)pProc->cmdLine, 1 };
    return WoW64_Call32((DWORD)(QWORD)pProc->entryPoint, 4, args);
}

W32_LRESULT WoW64_CallWndProc32(DWORD wndProc32, W32_HWND hwnd, W32_UINT msg, W32_WPARAM wParam, W32_LPARAM lParam)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WOW64_STATE* st = wow64_get_state(pProc);
    if (st) SetGDTCompat32FSBase((DWORD)(QWORD)st->teb32);
    DWORD args[4] = { (DWORD)(QWORD)hwnd, (DWORD)msg, (DWORD)wParam, (DWORD)lParam };
    return (W32_LRESULT)(int)WoW64_Call32(wndProc32, 4, args);
}

void WoW64_CleanupProcess(WIN32_PROCESS* pProc)
{
    if (!pProc || !pProc->wow64State) return;
    WOW64_STATE* st = (WOW64_STATE*)pProc->wow64State;
    BOOL releaseFixed = st->usedFixed4MB;
    if (st->teb32)        FreeMemory(st->teb32);
    if (st->peb32)        FreeMemory(st->peb32);
    if (st->thunkCodeBuf) FreeMemory(st->thunkCodeBuf);
    if (st->comObjs)      FreeMemory(st->comObjs);
    if (st->vtblDD32)     FreeMemory(st->vtblDD32);
    if (st->vtblDDSurf32) FreeMemory(st->vtblDDSurf32);
    if (st->vtblDDPal32)  FreeMemory(st->vtblDDPal32);
    if (st->vtblDS32)     FreeMemory(st->vtblDS32);
    if (st->vtblDSBuf32)  FreeMemory(st->vtblDSBuf32);
    FreeMemory(st);
    pProc->wow64State = NULL;
    if (releaseFixed)
        __sync_lock_release(&gs_bFixed4MBInUse);
}
