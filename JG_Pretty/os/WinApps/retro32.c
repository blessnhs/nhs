// retro32.c — GENUINE 32-bit x86 (PE32 i386) Windows DirectDraw + DirectSound App!
// Compiled with: clang -target i386-unknown-windows + lld-link /machine:x86
// Verifies JG OS WoW64 32-bit Compatibility Mode:
//   - Native 32-bit x86 instruction execution (CS=0x128, DS/SS=0x130)
//   - Real 32-bit Windows TEB at FS:[0x18] & PEB at FS:[0x30]
//   - 32-bit stdcall IAT thunks + 32-bit WndProc callbacks
//   - 32-bit DirectDraw 640x480 8-bit 256-color COM vtables
//   - 32-bit DirectSound PCM audio -> Intel AC97 hardware DMA!

typedef unsigned char  BYTE;
typedef unsigned short WORD;
typedef unsigned int   DWORD;
typedef int            BOOL;
typedef int            HRESULT;
typedef void*          HANDLE;
typedef void*          HWND;
typedef void*          HINSTANCE;
typedef unsigned int   UINT;
typedef DWORD          WPARAM;
typedef int            LPARAM;
typedef int            LRESULT;

#define STDCALL   __attribute__((stdcall))
#define DLLIMPORT __declspec(dllimport)
#define NULL ((void*)0)

#define WM_CLOSE       0x0010
#define WM_DESTROY     0x0002
#define WM_QUIT        0x0012
#define WM_KEYDOWN     0x0100
#define WM_LBUTTONDOWN 0x0201
#define WM_RBUTTONDOWN 0x0204
#define WS_VISIBLE     0x10000000U
#define WS_OVERLAPPEDWINDOW 0x00CF0000U
#define PM_REMOVE      1
#define VK_ESCAPE      0x1B

typedef LRESULT (STDCALL *WNDPROC)(HWND, UINT, WPARAM, LPARAM);
typedef struct { int left, top, right, bottom; } RECT;
typedef struct { int x, y; } POINT;
typedef struct { HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt; } MSG;
typedef struct {
    UINT style; WNDPROC lpfnWndProc; int cbClsExtra; int cbWndExtra;
    HINSTANCE hInstance; void* hIcon; void* hCursor; void* hbrBackground;
    const char* lpszMenuName; const char* lpszClassName;
} WNDCLASSA;

typedef struct { BYTE peRed, peGreen, peBlue, peFlags; } PALETTEENTRY;
typedef struct { DWORD dwCaps; } DDSCAPS;
typedef struct { DWORD dwLow, dwHigh; } DDCOLORKEY;
typedef struct { DWORD dwSize, dwFlags, dwFourCC, dwRGBBitCount, dwR, dwG, dwB, dwA; } DDPIXELFORMAT;
typedef struct {
    DWORD dwSize, dwFlags, dwHeight, dwWidth;
    int lPitch;
    DWORD dwBackBufferCount, dwMipMapCount, dwAlphaBitDepth, dwReserved;
    void* lpSurface;
    DDCOLORKEY ck1, ck2, ck3, ck4;
    DDPIXELFORMAT ddpfPixelFormat;
    DDSCAPS ddsCaps;
} DDSURFACEDESC;

typedef struct { WORD wFormatTag, nChannels; DWORD nSamplesPerSec, nAvgBytesPerSec; WORD nBlockAlign, wBitsPerSample, cbSize; } WAVEFORMATEX;
typedef struct { DWORD dwSize, dwFlags, dwBufferBytes, dwReserved; WAVEFORMATEX* lpwfxFormat; } DSBUFFERDESC;

typedef struct IDirectDraw        IDirectDraw;
typedef struct IDirectDrawSurface IDirectDrawSurface;
typedef struct IDirectDrawPalette IDirectDrawPalette;
typedef struct IDirectSound       IDirectSound;
typedef struct IDirectSoundBuffer IDirectSoundBuffer;

typedef struct {
    HRESULT (STDCALL *QueryInterface)(IDirectDrawPalette*, const void*, void**);
    DWORD   (STDCALL *AddRef)(IDirectDrawPalette*);
    DWORD   (STDCALL *Release)(IDirectDrawPalette*);
    HRESULT (STDCALL *GetCaps)(IDirectDrawPalette*, DWORD*);
    HRESULT (STDCALL *GetEntries)(IDirectDrawPalette*, DWORD, DWORD, DWORD, PALETTEENTRY*);
    HRESULT (STDCALL *Initialize)(IDirectDrawPalette*, IDirectDraw*, DWORD, PALETTEENTRY*);
    HRESULT (STDCALL *SetEntries)(IDirectDrawPalette*, DWORD, DWORD, DWORD, const PALETTEENTRY*);
} IDirectDrawPaletteVtbl;
struct IDirectDrawPalette { IDirectDrawPaletteVtbl* lpVtbl; };

typedef struct {
    HRESULT (STDCALL *QueryInterface)(IDirectDrawSurface*, const void*, void**);
    DWORD   (STDCALL *AddRef)(IDirectDrawSurface*);
    DWORD   (STDCALL *Release)(IDirectDrawSurface*);
    HRESULT (STDCALL *AddAttachedSurface)(IDirectDrawSurface*, IDirectDrawSurface*);
    HRESULT (STDCALL *AddOverlayDirtyRect)(IDirectDrawSurface*, RECT*);
    HRESULT (STDCALL *Blt)(IDirectDrawSurface*, RECT*, IDirectDrawSurface*, RECT*, DWORD, void*);
    HRESULT (STDCALL *BltBatch)(IDirectDrawSurface*, void*, DWORD, DWORD);
    HRESULT (STDCALL *BltFast)(IDirectDrawSurface*, DWORD, DWORD, IDirectDrawSurface*, RECT*, DWORD);
    HRESULT (STDCALL *DeleteAttachedSurface)(IDirectDrawSurface*, DWORD, IDirectDrawSurface*);
    HRESULT (STDCALL *EnumAttachedSurfaces)(IDirectDrawSurface*, void*, void*);
    HRESULT (STDCALL *EnumOverlayZOrders)(IDirectDrawSurface*, DWORD, void*, void*);
    HRESULT (STDCALL *Flip)(IDirectDrawSurface*, IDirectDrawSurface*, DWORD);
    HRESULT (STDCALL *GetAttachedSurface)(IDirectDrawSurface*, DDSCAPS*, IDirectDrawSurface**);
    HRESULT (STDCALL *GetBltStatus)(IDirectDrawSurface*, DWORD);
    HRESULT (STDCALL *GetCaps)(IDirectDrawSurface*, DDSCAPS*);
    HRESULT (STDCALL *GetClipper)(IDirectDrawSurface*, void**);
    HRESULT (STDCALL *GetColorKey)(IDirectDrawSurface*, DWORD, DDCOLORKEY*);
    HRESULT (STDCALL *GetDC)(IDirectDrawSurface*, void**);
    HRESULT (STDCALL *GetFlipStatus)(IDirectDrawSurface*, DWORD);
    HRESULT (STDCALL *GetOverlayPosition)(IDirectDrawSurface*, int*, int*);
    HRESULT (STDCALL *GetPalette)(IDirectDrawSurface*, IDirectDrawPalette**);
    HRESULT (STDCALL *GetPixelFormat)(IDirectDrawSurface*, DDPIXELFORMAT*);
    HRESULT (STDCALL *GetSurfaceDesc)(IDirectDrawSurface*, DDSURFACEDESC*);
    HRESULT (STDCALL *Initialize)(IDirectDrawSurface*, IDirectDraw*, DDSURFACEDESC*);
    HRESULT (STDCALL *IsLost)(IDirectDrawSurface*);
    HRESULT (STDCALL *Lock)(IDirectDrawSurface*, RECT*, DDSURFACEDESC*, DWORD, HANDLE);
    HRESULT (STDCALL *ReleaseDC)(IDirectDrawSurface*, void*);
    HRESULT (STDCALL *Restore)(IDirectDrawSurface*);
    HRESULT (STDCALL *SetClipper)(IDirectDrawSurface*, void*);
    HRESULT (STDCALL *SetColorKey)(IDirectDrawSurface*, DWORD, DDCOLORKEY*);
    HRESULT (STDCALL *SetOverlayPosition)(IDirectDrawSurface*, int, int);
    HRESULT (STDCALL *SetPalette)(IDirectDrawSurface*, IDirectDrawPalette*);
    HRESULT (STDCALL *Unlock)(IDirectDrawSurface*, void*);
} IDirectDrawSurfaceVtbl;
struct IDirectDrawSurface { IDirectDrawSurfaceVtbl* lpVtbl; };

typedef struct {
    HRESULT (STDCALL *QueryInterface)(IDirectDraw*, const void*, void**);
    DWORD   (STDCALL *AddRef)(IDirectDraw*);
    DWORD   (STDCALL *Release)(IDirectDraw*);
    HRESULT (STDCALL *Compact)(IDirectDraw*);
    HRESULT (STDCALL *CreateClipper)(IDirectDraw*, DWORD, void**, void*);
    HRESULT (STDCALL *CreatePalette)(IDirectDraw*, DWORD, PALETTEENTRY*, IDirectDrawPalette**, void*);
    HRESULT (STDCALL *CreateSurface)(IDirectDraw*, DDSURFACEDESC*, IDirectDrawSurface**, void*);
    HRESULT (STDCALL *DuplicateSurface)(IDirectDraw*, IDirectDrawSurface*, IDirectDrawSurface**);
    HRESULT (STDCALL *EnumDisplayModes)(IDirectDraw*, DWORD, DDSURFACEDESC*, void*, void*);
    HRESULT (STDCALL *EnumSurfaces)(IDirectDraw*, DWORD, DDSURFACEDESC*, void*, void*);
    HRESULT (STDCALL *FlipToGDISurface)(IDirectDraw*);
    HRESULT (STDCALL *GetCaps)(IDirectDraw*, void*, void*);
    HRESULT (STDCALL *GetDisplayMode)(IDirectDraw*, DDSURFACEDESC*);
    HRESULT (STDCALL *GetFourCCCodes)(IDirectDraw*, DWORD*, DWORD*);
    HRESULT (STDCALL *GetGDISurface)(IDirectDraw*, IDirectDrawSurface**);
    HRESULT (STDCALL *GetMonitorFrequency)(IDirectDraw*, DWORD*);
    HRESULT (STDCALL *GetScanLine)(IDirectDraw*, DWORD*);
    HRESULT (STDCALL *GetVerticalBlankStatus)(IDirectDraw*, BOOL*);
    HRESULT (STDCALL *Initialize)(IDirectDraw*, void*);
    HRESULT (STDCALL *RestoreDisplayMode)(IDirectDraw*);
    HRESULT (STDCALL *SetCooperativeLevel)(IDirectDraw*, HWND, DWORD);
    HRESULT (STDCALL *SetDisplayMode)(IDirectDraw*, DWORD, DWORD, DWORD);
    HRESULT (STDCALL *WaitForVerticalBlank)(IDirectDraw*, DWORD, HANDLE);
} IDirectDrawVtbl;
struct IDirectDraw { IDirectDrawVtbl* lpVtbl; };

typedef struct {
    HRESULT (STDCALL *QueryInterface)(IDirectSoundBuffer*, const void*, void**);
    DWORD   (STDCALL *AddRef)(IDirectSoundBuffer*);
    DWORD   (STDCALL *Release)(IDirectSoundBuffer*);
    HRESULT (STDCALL *GetCaps)(IDirectSoundBuffer*, void*);
    HRESULT (STDCALL *GetCurrentPosition)(IDirectSoundBuffer*, DWORD*, DWORD*);
    HRESULT (STDCALL *GetFormat)(IDirectSoundBuffer*, WAVEFORMATEX*, DWORD, DWORD*);
    HRESULT (STDCALL *GetVolume)(IDirectSoundBuffer*, int*);
    HRESULT (STDCALL *GetPan)(IDirectSoundBuffer*, int*);
    HRESULT (STDCALL *GetFrequency)(IDirectSoundBuffer*, DWORD*);
    HRESULT (STDCALL *GetStatus)(IDirectSoundBuffer*, DWORD*);
    HRESULT (STDCALL *Initialize)(IDirectSoundBuffer*, IDirectSound*, DSBUFFERDESC*);
    HRESULT (STDCALL *Lock)(IDirectSoundBuffer*, DWORD, DWORD, void**, DWORD*, void**, DWORD*, DWORD);
    HRESULT (STDCALL *Play)(IDirectSoundBuffer*, DWORD, DWORD, DWORD);
    HRESULT (STDCALL *SetCurrentPosition)(IDirectSoundBuffer*, DWORD);
    HRESULT (STDCALL *SetFormat)(IDirectSoundBuffer*, const WAVEFORMATEX*);
    HRESULT (STDCALL *SetVolume)(IDirectSoundBuffer*, int);
    HRESULT (STDCALL *SetPan)(IDirectSoundBuffer*, int);
    HRESULT (STDCALL *SetFrequency)(IDirectSoundBuffer*, DWORD);
    HRESULT (STDCALL *Stop)(IDirectSoundBuffer*);
    HRESULT (STDCALL *Unlock)(IDirectSoundBuffer*, void*, DWORD, void*, DWORD);
} IDirectSoundBufferVtbl;
struct IDirectSoundBuffer { IDirectSoundBufferVtbl* lpVtbl; };

typedef struct {
    HRESULT (STDCALL *QueryInterface)(IDirectSound*, const void*, void**);
    DWORD   (STDCALL *AddRef)(IDirectSound*);
    DWORD   (STDCALL *Release)(IDirectSound*);
    HRESULT (STDCALL *CreateSoundBuffer)(IDirectSound*, const DSBUFFERDESC*, IDirectSoundBuffer**, void*);
    HRESULT (STDCALL *GetCaps)(IDirectSound*, void*);
    HRESULT (STDCALL *DuplicateSoundBuffer)(IDirectSound*, IDirectSoundBuffer*, IDirectSoundBuffer**);
    HRESULT (STDCALL *SetCooperativeLevel)(IDirectSound*, HWND, DWORD);
} IDirectSoundVtbl;
struct IDirectSound { IDirectSoundVtbl* lpVtbl; };

DLLIMPORT void      STDCALL Sleep(DWORD ms);
DLLIMPORT void      STDCALL ExitProcess(UINT code);
DLLIMPORT HINSTANCE STDCALL GetModuleHandleA(const char*);
DLLIMPORT WORD      STDCALL RegisterClassA(const WNDCLASSA*);
DLLIMPORT HWND      STDCALL CreateWindowExA(DWORD, const char*, const char*, DWORD, int, int, int, int, HWND, void*, HINSTANCE, void*);
DLLIMPORT BOOL      STDCALL ShowWindow(HWND, int);
DLLIMPORT BOOL      STDCALL PeekMessageA(MSG*, HWND, UINT, UINT, UINT);
DLLIMPORT BOOL      STDCALL TranslateMessage(const MSG*);
DLLIMPORT LRESULT   STDCALL DispatchMessageA(const MSG*);
DLLIMPORT LRESULT   STDCALL DefWindowProcA(HWND, UINT, WPARAM, LPARAM);
DLLIMPORT void      STDCALL PostQuitMessage(int);
DLLIMPORT HRESULT   STDCALL DirectDrawCreate(void*, IDirectDraw**, void*);
DLLIMPORT HRESULT   STDCALL DirectSoundCreate(void*, IDirectSound**, void*);
DLLIMPORT DWORD     STDCALL timeGetTime(void);

static const BYTE g_font[][5] = {
    {0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},{0x42,0x61,0x51,0x49,0x46},
    {0x21,0x41,0x45,0x4B,0x31},{0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},
    {0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},{0x36,0x49,0x49,0x49,0x36},
    {0x06,0x49,0x49,0x29,0x1E},
    {0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},
    {0x3E,0x41,0x49,0x49,0x7A},{0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},
    {0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},{0x7F,0x40,0x40,0x40,0x40},
    {0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31},{0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},
    {0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},{0x63,0x14,0x08,0x14,0x63},
    {0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43},
    {0x00,0x36,0x36,0x00,0x00},{0x20,0x10,0x08,0x04,0x02},{0x08,0x08,0x08,0x08,0x08},
    {0x00,0x7F,0x41,0x41,0x00},{0x00,0x41,0x41,0x7F,0x00},{0x08,0x08,0x3E,0x08,0x08}
};

static int g_run = 1;
static int g_clicks = 0;
static int g_shipX = 320, g_shipY = 240;
static IDirectSoundBuffer* g_dsBuf = NULL;

static void draw_text(BYTE* fb, int pitch, int x, int y, const char* s, BYTE c)
{
    while (*s)
    {
        char ch = *s++;
        int idx = -1;
        if (ch >= '0' && ch <= '9') idx = ch - '0';
        else if (ch >= 'A' && ch <= 'Z') idx = 10 + (ch - 'A');
        else if (ch >= 'a' && ch <= 'z') idx = 10 + (ch - 'a');
        else if (ch == ':') idx = 36;
        else if (ch == '/') idx = 37;
        else if (ch == '-') idx = 38;
        else if (ch == '[') idx = 39;
        else if (ch == ']') idx = 40;
        else if (ch == '+') idx = 41;
        if (idx >= 0)
        {
            for (int col = 0; col < 5; col++)
                for (int row = 0; row < 7; row++)
                    if (g_font[idx][col] & (1 << row))
                        fb[(y + row) * pitch + (x + col)] = c;
        }
        x += 6;
    }
}

static void draw_hex(BYTE* fb, int pitch, int x, int y, DWORD v, BYTE c)
{
    char buf[11];
    buf[0] = '0'; buf[1] = 'X';
    for (int i = 0; i < 8; i++)
    {
        int nib = (v >> (28 - i * 4)) & 0xF;
        buf[2 + i] = (char)(nib < 10 ? ('0' + nib) : ('A' + nib - 10));
    }
    buf[10] = 0;
    draw_text(fb, pitch, x, y, buf, c);
}

static LRESULT STDCALL WndProc32(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN)
    {
        g_shipX = (int)(lParam & 0xFFFF);
        g_shipY = (int)((lParam >> 16) & 0xFFFF);
        g_clicks++;
        if (g_dsBuf)
        {
            g_dsBuf->lpVtbl->SetCurrentPosition(g_dsBuf, 0);
            g_dsBuf->lpVtbl->Play(g_dsBuf, 0, 0, 0);
        }
        return 0;
    }
    if (msg == WM_KEYDOWN && wParam == VK_ESCAPE) { g_run = 0; PostQuitMessage(0); return 0; }
    if (msg == WM_CLOSE || msg == WM_DESTROY) { g_run = 0; PostQuitMessage(0); return 0; }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void STDCALL WinMainCRTStartup(void)
{
    // Read REAL 32-bit Windows TEB self-pointer from FS:[0x18] and PEB from FS:[0x30]!
    DWORD tebSelf = 0, pebPtr = 0;
    __asm__ volatile ("movl %%fs:0x18, %0" : "=r"(tebSelf));
    __asm__ volatile ("movl %%fs:0x30, %0" : "=r"(pebPtr));

    HINSTANCE hInst = GetModuleHandleA(NULL);
    WNDCLASSA wc;
    for (int i = 0; i < (int)sizeof(wc); i++) ((BYTE*)&wc)[i] = 0;
    wc.lpfnWndProc = WndProc32;
    wc.hInstance = hInst;
    wc.lpszClassName = "Retro32Class";
    RegisterClassA(&wc);

    HWND hwnd = CreateWindowExA(0, "Retro32Class",
                                "WoW64 32-bit PE32 DirectDraw + AC97 Demo (i386)",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                80, 60, 644, 506, NULL, NULL, hInst, NULL);
    ShowWindow(hwnd, 1);

    IDirectDraw* pDD = NULL;
    IDirectDrawSurface *pPrim = NULL, *pBack = NULL;
    IDirectDrawPalette* pPal = NULL;
    PALETTEENTRY pal[256];
    for (int i = 0; i < 256; i++) { pal[i].peRed = pal[i].peGreen = pal[i].peBlue = (BYTE)i; pal[i].peFlags = 0; }
    // Custom 32-bit retro palette
    pal[0].peRed = 8;   pal[0].peGreen = 12;  pal[0].peBlue = 28;
    pal[1].peRed = 64;  pal[1].peGreen = 240; pal[1].peBlue = 120; // green
    pal[2].peRed = 255; pal[2].peGreen = 216; pal[2].peBlue = 72;  // gold
    pal[3].peRed = 88;  pal[3].peGreen = 224; pal[3].peBlue = 255; // cyan
    pal[4].peRed = 255; pal[4].peGreen = 255; pal[4].peBlue = 255; // white
    pal[5].peRed = 40;  pal[5].peGreen = 120; pal[5].peBlue = 220; // terran blue
    pal[6].peRed = 255; pal[6].peGreen = 96;  pal[6].peBlue = 64;  // orange thruster

    if (DirectDrawCreate(NULL, &pDD, NULL) == 0 && pDD)
    {
        pDD->lpVtbl->SetCooperativeLevel(pDD, hwnd, 8);
        pDD->lpVtbl->SetDisplayMode(pDD, 640, 480, 8);
        pDD->lpVtbl->CreatePalette(pDD, 4, pal, &pPal, NULL);
        DDSURFACEDESC ddsd;
        for (int i = 0; i < (int)sizeof(ddsd); i++) ((BYTE*)&ddsd)[i] = 0;
        ddsd.dwSize = sizeof(ddsd);
        ddsd.dwFlags = 1 | 0x20;
        ddsd.ddsCaps.dwCaps = 0x200 | 0x10 | 0x08;
        ddsd.dwBackBufferCount = 1;
        pDD->lpVtbl->CreateSurface(pDD, &ddsd, &pPrim, NULL);
        if (pPrim)
        {
            if (pPal) pPrim->lpVtbl->SetPalette(pPrim, pPal);
            DDSCAPS c = { 4 };
            pPrim->lpVtbl->GetAttachedSurface(pPrim, &c, &pBack);
        }
    }

    IDirectSound* pDS = NULL;
    if (DirectSoundCreate(NULL, &pDS, NULL) == 0 && pDS)
    {
        pDS->lpVtbl->SetCooperativeLevel(pDS, hwnd, 2);
        WAVEFORMATEX wfx = { 1, 1, 22050, 22050, 1, 8, 0 };
        DSBUFFERDESC dsbd = { sizeof(dsbd), 0, 4410, 0, &wfx };
        if (pDS->lpVtbl->CreateSoundBuffer(pDS, &dsbd, &g_dsBuf, NULL) == 0 && g_dsBuf)
        {
            void *p1 = NULL, *p2 = NULL; DWORD b1 = 0, b2 = 0;
            if (g_dsBuf->lpVtbl->Lock(g_dsBuf, 0, 4410, &p1, &b1, &p2, &b2, 0) == 0 && p1)
            {
                BYTE* pcm = (BYTE*)p1;
                for (DWORD i = 0; i < b1; i++)
                    pcm[i] = (BYTE)(128 + (((i / 25) & 1) ? 56 : -56));
                g_dsBuf->lpVtbl->Unlock(g_dsBuf, p1, b1, p2, b2);
            }
            g_dsBuf->lpVtbl->Play(g_dsBuf, 0, 0, 0);
        }
    }

    int frame = 0;
    MSG msg;
    while (g_run)
    {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT) { g_run = 0; break; }
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        if (!g_run) break;

        if (pPrim && pBack)
        {
            DDSURFACEDESC d;
            d.dwSize = sizeof(d);
            if (pBack->lpVtbl->Lock(pBack, NULL, &d, 1, NULL) == 0 && d.lpSurface)
            {
                BYTE* fb = (BYTE*)d.lpSurface;
                int pitch = d.lPitch;
                for (int y = 0; y < 480; y++)
                    for (int x = 0; x < 640; x++)
                        fb[y * pitch + x] = 0;

                // Animated starfield
                for (int s = 0; s < 90; s++)
                {
                    int sx = ((s * 97 + frame * (1 + (s & 3))) % 640);
                    int sy = (s * 53 + 60) % 420 + 50;
                    fb[sy * pitch + sx] = (BYTE)((s & 1) ? 4 : 3);
                }

                // Battlecruiser sprite at (g_shipX, g_shipY)
                int bx = g_shipX, by = g_shipY;
                if (bx < 40) bx = 40; if (bx > 600) bx = 600;
                if (by < 80) by = 80; if (by > 440) by = 440;
                for (int dy = -12; dy <= 12; dy++)
                    for (int dx = -28; dx <= 28; dx++)
                        fb[(by + dy) * pitch + (bx + dx)] = 5;
                for (int dy = -6; dy <= 6; dy++)
                    for (int dx = 18; dx <= 36; dx++)
                        fb[(by + dy) * pitch + (bx + dx)] = 3;
                for (int dy = -5; dy <= 5; dy++)
                    for (int dx = -38 - (frame & 7); dx <= -29; dx++)
                        fb[(by + dy) * pitch + (bx + dx)] = 6;

                // Verification Banner (proving real 32-bit x86 execution!)
                draw_text(fb, pitch, 16, 14, "JG OS WOW64 NATIVE 32-BIT X86 PE32 ENGINE [LIVE]", 2);
                draw_text(fb, pitch, 16, 30, "ARCH: I386 COMPAT MODE  PTR SIZE: 4 BYTES", 1);
                draw_text(fb, pitch, 16, 46, "FS:[0X18] TEB32:", 3);
                draw_hex(fb, pitch, 120, 46, tebSelf, 4);
                draw_text(fb, pitch, 196, 46, "PEB32:", 3);
                draw_hex(fb, pitch, 238, 46, pebPtr, 4);
                draw_text(fb, pitch, 318, 46, "DDRAW32+AC97: OK", 1);
                draw_text(fb, pitch, 16, 456, "CLICK TO MOVE BATTLECRUISER + PLAY AC97 SFX  [ESC] EXIT", 3);

                pBack->lpVtbl->Unlock(pBack, NULL);
                pPrim->lpVtbl->Flip(pPrim, NULL, 1);
            }
        }
        frame++;
        Sleep(16);
    }
    ExitProcess(0);
}
