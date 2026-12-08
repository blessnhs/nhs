// StarCraft: JG Edition — Real Windows 64-bit DirectDraw 8-bit 256-Color RTS
// Exercises: ddraw.dll (IDirectDraw, IDirectDrawSurface, IDirectDrawPalette,
//            8bpp Lock/Unlock/Flip, animated water palette cycling),
//            dsound.dll (IDirectSound, IDirectSoundBuffer),
//            winmm.dll (timeGetTime, timeBeginPeriod),
//            kernel32.dll (CreateThread SMP heartbeat),
//            user32.dll (left-drag box selection, right-click orders, hotkeys).

typedef unsigned char      BYTE;
typedef unsigned short     WORD;
typedef unsigned int       DWORD;
typedef unsigned long long QWORD;
typedef int                BOOL;
typedef int                HRESULT;
typedef void*              HANDLE;
typedef void*              HWND;
typedef void*              HINSTANCE;
typedef void*              HICON;
typedef void*              HCURSOR;
typedef void*              HBRUSH;
typedef void*              HMENU;
typedef unsigned int       UINT;
typedef QWORD              WPARAM;
typedef long long          LPARAM;
typedef long long          LRESULT;

#define DLLIMPORT __declspec(dllimport)
#define NULL ((void*)0)

#define WM_CREATE      0x0001
#define WM_DESTROY     0x0002
#define WM_CLOSE       0x0010
#define WM_QUIT        0x0012
#define WM_KEYDOWN     0x0100
#define WM_KEYUP       0x0101
#define WM_MOUSEMOVE   0x0200
#define WM_LBUTTONDOWN 0x0201
#define WM_LBUTTONUP   0x0202
#define WM_RBUTTONDOWN 0x0204
#define WM_RBUTTONUP   0x0205
#define WS_VISIBLE     0x10000000U
#define WS_OVERLAPPEDWINDOW 0x00CF0000U
#define PM_REMOVE      1

#define VK_ESCAPE      0x1B
#define VK_LEFT        0x25
#define VK_UP          0x26
#define VK_RIGHT       0x27
#define VK_DOWN        0x28

typedef LRESULT (*WNDPROC)(HWND, UINT, WPARAM, LPARAM);
typedef DWORD (*THREADPROC)(void*);

typedef struct { int left, top, right, bottom; } RECT;
typedef struct { int x, y; } POINT;
typedef struct { HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt; } MSG;
typedef struct {
    UINT style; WNDPROC lpfnWndProc; int cbClsExtra; int cbWndExtra;
    HINSTANCE hInstance; HICON hIcon; HCURSOR hCursor; HBRUSH hbrBackground;
    const char* lpszMenuName; const char* lpszClassName;
} WNDCLASSA;

typedef struct { BYTE peRed, peGreen, peBlue, peFlags; } PALETTEENTRY;
typedef struct { DWORD dwCaps; } DDSCAPS;
typedef struct { DWORD dwLow, dwHigh; } DDCOLORKEY;
typedef struct {
    DWORD dwSize, dwFlags, dwFourCC, dwRGBBitCount;
    DWORD dwRBitMask, dwGBitMask, dwBBitMask, dwRGBAlphaBitMask;
} DDPIXELFORMAT;
typedef struct {
    DWORD dwSize, dwFlags, dwHeight, dwWidth;
    int lPitch;
    DWORD dwBackBufferCount, dwMipMapCount, dwAlphaBitDepth, dwReserved;
    void* lpSurface;
    DDCOLORKEY ck1, ck2, ck3, ck4;
    DDPIXELFORMAT ddpfPixelFormat;
    DDSCAPS ddsCaps;
} DDSURFACEDESC;

typedef struct {
    WORD wFormatTag, nChannels;
    DWORD nSamplesPerSec, nAvgBytesPerSec;
    WORD nBlockAlign, wBitsPerSample, cbSize;
} WAVEFORMATEX;

typedef struct {
    DWORD dwSize, dwFlags, dwBufferBytes, dwReserved;
    WAVEFORMATEX* lpwfxFormat;
} DSBUFFERDESC;

// DirectDraw COM Vtables (exact Windows SDK order)
typedef struct IDirectDraw        IDirectDraw;
typedef struct IDirectDrawSurface IDirectDrawSurface;
typedef struct IDirectDrawPalette IDirectDrawPalette;
typedef struct IDirectSound       IDirectSound;
typedef struct IDirectSoundBuffer IDirectSoundBuffer;

typedef struct {
    HRESULT (*QueryInterface)(IDirectDrawPalette*, const void*, void**);
    DWORD   (*AddRef)(IDirectDrawPalette*);
    DWORD   (*Release)(IDirectDrawPalette*);
    HRESULT (*GetCaps)(IDirectDrawPalette*, DWORD*);
    HRESULT (*GetEntries)(IDirectDrawPalette*, DWORD, DWORD, DWORD, PALETTEENTRY*);
    HRESULT (*Initialize)(IDirectDrawPalette*, IDirectDraw*, DWORD, PALETTEENTRY*);
    HRESULT (*SetEntries)(IDirectDrawPalette*, DWORD, DWORD, DWORD, const PALETTEENTRY*);
} IDirectDrawPaletteVtbl;
struct IDirectDrawPalette { IDirectDrawPaletteVtbl* lpVtbl; };

typedef struct {
    HRESULT (*QueryInterface)(IDirectDrawSurface*, const void*, void**);
    DWORD   (*AddRef)(IDirectDrawSurface*);
    DWORD   (*Release)(IDirectDrawSurface*);
    HRESULT (*AddAttachedSurface)(IDirectDrawSurface*, IDirectDrawSurface*);
    HRESULT (*AddOverlayDirtyRect)(IDirectDrawSurface*, RECT*);
    HRESULT (*Blt)(IDirectDrawSurface*, RECT*, IDirectDrawSurface*, RECT*, DWORD, void*);
    HRESULT (*BltBatch)(IDirectDrawSurface*, void*, DWORD, DWORD);
    HRESULT (*BltFast)(IDirectDrawSurface*, DWORD, DWORD, IDirectDrawSurface*, RECT*, DWORD);
    HRESULT (*DeleteAttachedSurface)(IDirectDrawSurface*, DWORD, IDirectDrawSurface*);
    HRESULT (*EnumAttachedSurfaces)(IDirectDrawSurface*, void*, void*);
    HRESULT (*EnumOverlayZOrders)(IDirectDrawSurface*, DWORD, void*, void*);
    HRESULT (*Flip)(IDirectDrawSurface*, IDirectDrawSurface*, DWORD);
    HRESULT (*GetAttachedSurface)(IDirectDrawSurface*, DDSCAPS*, IDirectDrawSurface**);
    HRESULT (*GetBltStatus)(IDirectDrawSurface*, DWORD);
    HRESULT (*GetCaps)(IDirectDrawSurface*, DDSCAPS*);
    HRESULT (*GetClipper)(IDirectDrawSurface*, void**);
    HRESULT (*GetColorKey)(IDirectDrawSurface*, DWORD, DDCOLORKEY*);
    HRESULT (*GetDC)(IDirectDrawSurface*, void**);
    HRESULT (*GetFlipStatus)(IDirectDrawSurface*, DWORD);
    HRESULT (*GetOverlayPosition)(IDirectDrawSurface*, int*, int*);
    HRESULT (*GetPalette)(IDirectDrawSurface*, IDirectDrawPalette**);
    HRESULT (*GetPixelFormat)(IDirectDrawSurface*, DDPIXELFORMAT*);
    HRESULT (*GetSurfaceDesc)(IDirectDrawSurface*, DDSURFACEDESC*);
    HRESULT (*Initialize)(IDirectDrawSurface*, IDirectDraw*, DDSURFACEDESC*);
    HRESULT (*IsLost)(IDirectDrawSurface*);
    HRESULT (*Lock)(IDirectDrawSurface*, RECT*, DDSURFACEDESC*, DWORD, HANDLE);
    HRESULT (*ReleaseDC)(IDirectDrawSurface*, void*);
    HRESULT (*Restore)(IDirectDrawSurface*);
    HRESULT (*SetClipper)(IDirectDrawSurface*, void*);
    HRESULT (*SetColorKey)(IDirectDrawSurface*, DWORD, DDCOLORKEY*);
    HRESULT (*SetOverlayPosition)(IDirectDrawSurface*, int, int);
    HRESULT (*SetPalette)(IDirectDrawSurface*, IDirectDrawPalette*);
    HRESULT (*Unlock)(IDirectDrawSurface*, void*);
} IDirectDrawSurfaceVtbl;
struct IDirectDrawSurface { IDirectDrawSurfaceVtbl* lpVtbl; };

typedef struct {
    HRESULT (*QueryInterface)(IDirectDraw*, const void*, void**);
    DWORD   (*AddRef)(IDirectDraw*);
    DWORD   (*Release)(IDirectDraw*);
    HRESULT (*Compact)(IDirectDraw*);
    HRESULT (*CreateClipper)(IDirectDraw*, DWORD, void**, void*);
    HRESULT (*CreatePalette)(IDirectDraw*, DWORD, PALETTEENTRY*, IDirectDrawPalette**, void*);
    HRESULT (*CreateSurface)(IDirectDraw*, DDSURFACEDESC*, IDirectDrawSurface**, void*);
    HRESULT (*DuplicateSurface)(IDirectDraw*, IDirectDrawSurface*, IDirectDrawSurface**);
    HRESULT (*EnumDisplayModes)(IDirectDraw*, DWORD, DDSURFACEDESC*, void*, void*);
    HRESULT (*EnumSurfaces)(IDirectDraw*, DWORD, DDSURFACEDESC*, void*, void*);
    HRESULT (*FlipToGDISurface)(IDirectDraw*);
    HRESULT (*GetCaps)(IDirectDraw*, void*, void*);
    HRESULT (*GetDisplayMode)(IDirectDraw*, DDSURFACEDESC*);
    HRESULT (*GetFourCCCodes)(IDirectDraw*, DWORD*, DWORD*);
    HRESULT (*GetGDISurface)(IDirectDraw*, IDirectDrawSurface**);
    HRESULT (*GetMonitorFrequency)(IDirectDraw*, DWORD*);
    HRESULT (*GetScanLine)(IDirectDraw*, DWORD*);
    HRESULT (*GetVerticalBlankStatus)(IDirectDraw*, BOOL*);
    HRESULT (*Initialize)(IDirectDraw*, void*);
    HRESULT (*RestoreDisplayMode)(IDirectDraw*);
    HRESULT (*SetCooperativeLevel)(IDirectDraw*, HWND, DWORD);
    HRESULT (*SetDisplayMode)(IDirectDraw*, DWORD, DWORD, DWORD);
    HRESULT (*WaitForVerticalBlank)(IDirectDraw*, DWORD, HANDLE);
} IDirectDrawVtbl;
struct IDirectDraw { IDirectDrawVtbl* lpVtbl; };

typedef struct {
    HRESULT (*QueryInterface)(IDirectSoundBuffer*, const void*, void**);
    DWORD   (*AddRef)(IDirectSoundBuffer*);
    DWORD   (*Release)(IDirectSoundBuffer*);
    HRESULT (*GetCaps)(IDirectSoundBuffer*, void*);
    HRESULT (*GetCurrentPosition)(IDirectSoundBuffer*, DWORD*, DWORD*);
    HRESULT (*GetFormat)(IDirectSoundBuffer*, WAVEFORMATEX*, DWORD, DWORD*);
    HRESULT (*GetVolume)(IDirectSoundBuffer*, int*);
    HRESULT (*GetPan)(IDirectSoundBuffer*, int*);
    HRESULT (*GetFrequency)(IDirectSoundBuffer*, DWORD*);
    HRESULT (*GetStatus)(IDirectSoundBuffer*, DWORD*);
    HRESULT (*Initialize)(IDirectSoundBuffer*, IDirectSound*, DSBUFFERDESC*);
    HRESULT (*Lock)(IDirectSoundBuffer*, DWORD, DWORD, void**, DWORD*, void**, DWORD*, DWORD);
    HRESULT (*Play)(IDirectSoundBuffer*, DWORD, DWORD, DWORD);
    HRESULT (*SetCurrentPosition)(IDirectSoundBuffer*, DWORD);
    HRESULT (*SetFormat)(IDirectSoundBuffer*, const WAVEFORMATEX*);
    HRESULT (*SetVolume)(IDirectSoundBuffer*, int);
    HRESULT (*SetPan)(IDirectSoundBuffer*, int);
    HRESULT (*SetFrequency)(IDirectSoundBuffer*, DWORD);
    HRESULT (*Stop)(IDirectSoundBuffer*);
    HRESULT (*Unlock)(IDirectSoundBuffer*, void*, DWORD, void*, DWORD);
} IDirectSoundBufferVtbl;
struct IDirectSoundBuffer { IDirectSoundBufferVtbl* lpVtbl; };

typedef struct {
    HRESULT (*QueryInterface)(IDirectSound*, const void*, void**);
    DWORD   (*AddRef)(IDirectSound*);
    DWORD   (*Release)(IDirectSound*);
    HRESULT (*CreateSoundBuffer)(IDirectSound*, const DSBUFFERDESC*, IDirectSoundBuffer**, void*);
    HRESULT (*GetCaps)(IDirectSound*, void*);
    HRESULT (*DuplicateSoundBuffer)(IDirectSound*, IDirectSoundBuffer*, IDirectSoundBuffer**);
    HRESULT (*SetCooperativeLevel)(IDirectSound*, HWND, DWORD);
} IDirectSoundVtbl;
struct IDirectSound { IDirectSoundVtbl* lpVtbl; };

// DLL Imports
DLLIMPORT void   Sleep(DWORD ms);
DLLIMPORT void   ExitProcess(UINT code);
DLLIMPORT HANDLE CreateThread(void*, QWORD, THREADPROC, void*, DWORD, DWORD*);
DLLIMPORT BOOL   CloseHandle(HANDLE);
DLLIMPORT HINSTANCE GetModuleHandleA(const char*);

DLLIMPORT WORD   RegisterClassA(const WNDCLASSA*);
DLLIMPORT HWND   CreateWindowExA(DWORD, const char*, const char*, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, void*);
DLLIMPORT BOOL   ShowWindow(HWND, int);
DLLIMPORT BOOL   PeekMessageA(MSG*, HWND, UINT, UINT, UINT);
DLLIMPORT BOOL   TranslateMessage(const MSG*);
DLLIMPORT LRESULT DispatchMessageA(const MSG*);
DLLIMPORT LRESULT DefWindowProcA(HWND, UINT, WPARAM, LPARAM);
DLLIMPORT void   PostQuitMessage(int);
DLLIMPORT short  GetAsyncKeyState(int);

DLLIMPORT HRESULT DirectDrawCreate(void*, IDirectDraw**, void*);
DLLIMPORT HRESULT DirectSoundCreate(void*, IDirectSound**, void*);
DLLIMPORT DWORD   timeGetTime(void);
DLLIMPORT DWORD   timeBeginPeriod(DWORD);

// ============================================================================
// Constants & Palette Layout (256-color StarCraft Badlands Palette)
// ============================================================================
#define SCR_W       640
#define SCR_H       480
#define VIEW_TOP    20
#define VIEW_H      336
#define HUD_Y       (VIEW_TOP + VIEW_H) // 356
#define MAP_W       1280
#define MAP_H       960

// Palette indices
#define C_BLACK       0
#define C_HUD_DARK    1
#define C_HUD_MID     2
#define C_HUD_LIGHT   3
#define C_HUD_BORDER  4
#define C_WHITE       5
#define C_TEXT_GREEN  6
#define C_TEXT_GOLD   7
#define C_TEXT_CYAN   8
#define C_TEXT_RED    9
#define C_SEL_GREEN   10
#define C_HP_GREEN    11
#define C_HP_YELLOW   12
#define C_HP_RED      13
#define C_TRACER      14
#define C_EXPLODE1    15
#define C_EXPLODE2    16
#define C_MINERAL1    17
#define C_MINERAL2    18
#define C_MINERAL3    19

// Terrain 32..63 (Badlands dirt/sand/grass/cliff)
#define C_DIRT_BASE   32
#define C_GRASS_BASE  40
#define C_CLIFF_BASE  48
#define C_CREEP_BASE  56

// Terran Blue 64..71, Steel 72..79
#define C_TERRAN_DARK  64
#define C_TERRAN_MID   66
#define C_TERRAN_BRIGHT 69
#define C_STEEL_DARK   72
#define C_STEEL_MID    75
#define C_STEEL_LIGHT  78

// Zerg Purple/Red 80..95
#define C_ZERG_DARK    80
#define C_ZERG_MID     83
#define C_ZERG_BRIGHT  86
#define C_ZERG_RED     90
#define C_ZERG_ACID    93

// Animated Water 192..199 (cycled live via IDirectDrawPalette::SetEntries!)
#define C_WATER_BASE   192

// ============================================================================
// Game Data Structures
// ============================================================================
enum UnitKind {
    U_NONE = 0,
    U_SCV,
    U_MARINE,
    U_CMD_CENTER,
    U_BARRACKS,
    U_ZERGLING,
    U_HYDRALISK,
    U_HATCHERY,
    U_MINERAL
};

enum OrderKind {
    O_IDLE = 0,
    O_MOVE,
    O_ATTACK_MOVE,
    O_HARVEST,
    O_RETURN_MINERAL,
    O_ATTACK_UNIT
};

#define MAX_UNITS 72
#define MAX_SHOTS 40

typedef struct {
    int  active;
    int  kind;
    int  team;        // 0=neutral, 1=Terran(Player), 2=Zerg(AI)
    int  x, y;        // map coordinates (fixed x1)
    int  hp, maxHp;
    int  radius;
    int  selected;
    int  order;
    int  tx, ty;
    int  targetIdx;
    int  cooldown;
    int  carry;       // SCV carrying minerals
    int  harvestTimer;
    int  stimTimer;
    int  anim;
} UNIT;

typedef struct {
    int active;
    int x0, y0, x1, y1;
    int life;
    BYTE color;
} SHOT;

typedef struct {
    int active;
    int x, y;
    int life;
    BYTE color;
} RIPPLE;

static UNIT   g_units[MAX_UNITS];
static SHOT   g_shots[MAX_SHOTS];
static RIPPLE g_ripples[8];

static int g_camX = 0, g_camY = MAP_H - VIEW_H;
static int g_minerals = 150;
static int g_kills = 0;
static int g_waveNum = 1;
static int g_gameState = 0; // 0=playing, 1=victory, 2=defeat
static char g_statusMsg[64] = "COMMANDER ONLINE - DESTROY ZERG HATCHERY";
static DWORD g_statusTick = 0;

static int g_dragging = 0;
static int g_dragX0 = 0, g_dragY0 = 0, g_dragX1 = 0, g_dragY1 = 0;
static int g_attackMode = 0;
static int g_mouseX = 320, g_mouseY = 200;
static volatile int g_running = 1;
static volatile int g_aiThreadTicks = 0;
static DWORD g_rng = 0x57A4C4AFU;
static int g_fps = 60;
static int g_dsReady = 0;

static IDirectDraw*        g_pDD = NULL;
static IDirectDrawSurface* g_pPrimary = NULL;
static IDirectDrawSurface* g_pBack = NULL;
static IDirectDrawPalette* g_pPal = NULL;
static IDirectSound*       g_pDS = NULL;
static IDirectSoundBuffer* g_pDSBuf = NULL;
static PALETTEENTRY        g_pal[256];

static DWORD rng_next(void) { g_rng = g_rng * 1664525U + 1013904223U; return g_rng; }
static int iabs(int v) { return v < 0 ? -v : v; }

static void set_status(const char* s)
{
    int i = 0;
    while (s[i] && i < 63) { g_statusMsg[i] = s[i]; i++; }
    g_statusMsg[i] = 0;
    g_statusTick = timeGetTime();
}

static void play_sfx(void)
{
    if (g_pDSBuf)
    {
        g_pDSBuf->lpVtbl->SetCurrentPosition(g_pDSBuf, 0);
        g_pDSBuf->lpVtbl->Play(g_pDSBuf, 0, 0, 0);
    }
}

// ============================================================================
// Compact 5x7 Pixel Font (direct 8-bit backbuffer text rendering)
// ============================================================================
static const BYTE g_font5x7[][5] = {
    // 0-9 (indices 0..9)
    {0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},{0x42,0x61,0x51,0x49,0x46},
    {0x21,0x41,0x45,0x4B,0x31},{0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},
    {0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},{0x36,0x49,0x49,0x49,0x36},
    {0x06,0x49,0x49,0x29,0x1E},
    // A-Z (indices 10..35)
    {0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},
    {0x3E,0x41,0x49,0x49,0x7A},{0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},
    {0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},{0x7F,0x40,0x40,0x40,0x40},
    {0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31},{0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},
    {0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},{0x63,0x14,0x08,0x14,0x63},
    {0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43},
    // Symbols: ':'(36) '/'(37) '-'(38) '['(39) ']'(40) '+'(41) '.'(42) '!'(43)
    {0x00,0x36,0x36,0x00,0x00},{0x20,0x10,0x08,0x04,0x02},{0x08,0x08,0x08,0x08,0x08},
    {0x00,0x7F,0x41,0x41,0x00},{0x00,0x41,0x41,0x7F,0x00},{0x08,0x08,0x3E,0x08,0x08},
    {0x00,0x60,0x60,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00}
};

static void fb_px(BYTE* fb, int pitch, int x, int y, BYTE c)
{
    if ((unsigned)x < SCR_W && (unsigned)y < SCR_H) fb[y * pitch + x] = c;
}

static void fb_rect(BYTE* fb, int pitch, int x0, int y0, int x1, int y1, BYTE c)
{
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > SCR_W) x1 = SCR_W;
    if (y1 > SCR_H) y1 = SCR_H;
    for (int y = y0; y < y1; y++)
    {
        BYTE* row = fb + y * pitch;
        for (int x = x0; x < x1; x++) row[x] = c;
    }
}

static void fb_box(BYTE* fb, int pitch, int x0, int y0, int x1, int y1, BYTE c)
{
    for (int x = x0; x <= x1; x++) { fb_px(fb, pitch, x, y0, c); fb_px(fb, pitch, x, y1, c); }
    for (int y = y0; y <= y1; y++) { fb_px(fb, pitch, x0, y, c); fb_px(fb, pitch, x1, y, c); }
}

static void fb_circle(BYTE* fb, int pitch, int cx, int cy, int r, BYTE c, int fill)
{
    int r2 = r * r;
    for (int dy = -r; dy <= r; dy++)
    {
        int py = cy + dy;
        if (py < VIEW_TOP || py >= HUD_Y) continue;
        for (int dx = -r; dx <= r; dx++)
        {
            int px = cx + dx;
            if (px < 0 || px >= SCR_W) continue;
            int d2 = dx * dx + dy * dy;
            if (fill ? (d2 <= r2) : (d2 <= r2 && d2 >= (r - 1) * (r - 1)))
                fb[py * pitch + px] = c;
        }
    }
}

static void fb_line(BYTE* fb, int pitch, int x0, int y0, int x1, int y1, BYTE c)
{
    int dx = iabs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -iabs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;)
    {
        if (y0 >= VIEW_TOP && y0 < HUD_Y) fb_px(fb, pitch, x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void fb_char(BYTE* fb, int pitch, int x, int y, char ch, BYTE c)
{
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
    else if (ch == '.') idx = 42;
    else if (ch == '!') idx = 43;
    if (idx < 0) return;
    for (int col = 0; col < 5; col++)
    {
        BYTE bits = g_font5x7[idx][col];
        for (int row = 0; row < 7; row++)
            if (bits & (1 << row)) fb_px(fb, pitch, x + col, y + row, c);
    }
}

static void fb_text(BYTE* fb, int pitch, int x, int y, const char* s, BYTE c)
{
    while (*s) { fb_char(fb, pitch, x, y, *s++, c); x += 6; }
}

static void fb_int(BYTE* fb, int pitch, int x, int y, int val, BYTE c)
{
    char buf[16];
    int n = 0;
    if (val < 0) { buf[n++] = '-'; val = -val; }
    if (val == 0) { buf[n++] = '0'; }
    else
    {
        char rev[12]; int r = 0;
        while (val > 0 && r < 11) { rev[r++] = (char)('0' + (val % 10)); val /= 10; }
        while (r > 0) buf[n++] = rev[--r];
    }
    buf[n] = 0;
    fb_text(fb, pitch, x, y, buf, c);
}

// ============================================================================
// Palette Setup + Water Palette Cycling (Classic StarCraft 8-bit Technique!)
// ============================================================================
static void set_pal_rgb(int i, BYTE r, BYTE g, BYTE b)
{
    g_pal[i].peRed = r; g_pal[i].peGreen = g; g_pal[i].peBlue = b; g_pal[i].peFlags = 0;
}

static void init_palette(void)
{
    for (int i = 0; i < 256; i++) set_pal_rgb(i, 0, 0, 0);
    set_pal_rgb(C_BLACK,       6,   8,  12);
    set_pal_rgb(C_HUD_DARK,   18,  22,  30);
    set_pal_rgb(C_HUD_MID,    36,  44,  58);
    set_pal_rgb(C_HUD_LIGHT,  64,  78,  96);
    set_pal_rgb(C_HUD_BORDER, 96, 114, 138);
    set_pal_rgb(C_WHITE,     244, 248, 255);
    set_pal_rgb(C_TEXT_GREEN, 64, 240, 100);
    set_pal_rgb(C_TEXT_GOLD, 250, 212,  76);
    set_pal_rgb(C_TEXT_CYAN,  88, 224, 255);
    set_pal_rgb(C_TEXT_RED,  255,  84,  84);
    set_pal_rgb(C_SEL_GREEN,  32, 255,  64);
    set_pal_rgb(C_HP_GREEN,   36, 224,  56);
    set_pal_rgb(C_HP_YELLOW, 248, 224,  44);
    set_pal_rgb(C_HP_RED,    236,  48,  48);
    set_pal_rgb(C_TRACER,    255, 244, 150);
    set_pal_rgb(C_EXPLODE1,  255, 160,  32);
    set_pal_rgb(C_EXPLODE2,  255,  68,  24);
    set_pal_rgb(C_MINERAL1,   38, 152, 232);
    set_pal_rgb(C_MINERAL2,   96, 216, 255);
    set_pal_rgb(C_MINERAL3,  196, 244, 255);

    // Badlands dirt (32..39)
    for (int i = 0; i < 8; i++)
        set_pal_rgb(C_DIRT_BASE + i, (BYTE)(96 + i * 7), (BYTE)(80 + i * 6), (BYTE)(52 + i * 4));
    // Badlands grass (40..47)
    for (int i = 0; i < 8; i++)
        set_pal_rgb(C_GRASS_BASE + i, (BYTE)(54 + i * 5), (BYTE)(86 + i * 7), (BYTE)(44 + i * 4));
    // Cliffs/rock (48..55)
    for (int i = 0; i < 8; i++)
        set_pal_rgb(C_CLIFF_BASE + i, (BYTE)(62 + i * 8), (BYTE)(58 + i * 7), (BYTE)(54 + i * 7));
    // Zerg creep (56..63)
    for (int i = 0; i < 8; i++)
        set_pal_rgb(C_CREEP_BASE + i, (BYTE)(66 + i * 7), (BYTE)(26 + i * 4), (BYTE)(76 + i * 8));

    // Terran Blue (64..71) & Steel (72..79)
    for (int i = 0; i < 8; i++)
    {
        set_pal_rgb(64 + i, (BYTE)(20 + i * 10), (BYTE)(68 + i * 18), (BYTE)(148 + i * 15));
        set_pal_rgb(72 + i, (BYTE)(78 + i * 20), (BYTE)(88 + i * 20), (BYTE)(98 + i * 20));
    }
    // Zerg Purple/Crimson (80..95)
    for (int i = 0; i < 8; i++)
    {
        set_pal_rgb(80 + i, (BYTE)(108 + i * 16), (BYTE)(36 + i * 10), (BYTE)(116 + i * 14));
        set_pal_rgb(88 + i, (BYTE)(160 + i * 13), (BYTE)(32 + i * 12), (BYTE)(40 + i * 8));
    }
    set_pal_rgb(C_ZERG_ACID, 128, 255, 64);

    // Water cycling indices 192..199
    for (int i = 0; i < 8; i++)
        set_pal_rgb(C_WATER_BASE + i, (BYTE)(16 + i * 6), (BYTE)(62 + i * 14), (BYTE)(128 + i * 15));
}

// ============================================================================
// Terrain Procedural Function (1280x960 Badlands + River + Zerg Creep)
// ============================================================================
static BYTE terrain_color(int mx, int my)
{
    // Diagonal river across center of map (bridge gap in the middle!)
    int diag = (mx + my) - 1120;
    int bridge = (mx > 520 && mx < 720 && my > 400 && my < 580);
    if (!bridge && diag > -64 && diag < 64)
    {
        int ripple = ((mx >> 3) + (my >> 3)) & 7;
        return (BYTE)(C_WATER_BASE + ripple);
    }
    // Zerg creep around Hatchery (top-right: 1020, 180)
    int dx = mx - 1020, dy = my - 180;
    if (dx * dx + dy * dy < 210 * 210)
        return (BYTE)(C_CREEP_BASE + (((mx >> 4) ^ (my >> 4)) & 7));

    // Badlands dirt + grass patches
    int h = ((mx >> 4) * 37 + (my >> 4) * 73) & 31;
    if (h < 12) return (BYTE)(C_GRASS_BASE + (h & 7));
    return (BYTE)(C_DIRT_BASE + (h & 7));
}

// ============================================================================
// Units & Spawning
// ============================================================================
static int spawn_unit(int kind, int team, int x, int y)
{
    for (int i = 0; i < MAX_UNITS; i++)
    {
        if (!g_units[i].active)
        {
            UNIT* u = &g_units[i];
            u->active = 1; u->kind = kind; u->team = team;
            u->x = x; u->y = y; u->selected = 0;
            u->order = O_IDLE; u->tx = x; u->ty = y; u->targetIdx = -1;
            u->cooldown = 0; u->carry = 0; u->harvestTimer = 0; u->stimTimer = 0; u->anim = 0;
            if (kind == U_SCV)        { u->hp = u->maxHp = 60;  u->radius = 8; }
            else if (kind == U_MARINE){ u->hp = u->maxHp = 45;  u->radius = 8; }
            else if (kind == U_CMD_CENTER){ u->hp = u->maxHp = 600; u->radius = 28; }
            else if (kind == U_BARRACKS)  { u->hp = u->maxHp = 400; u->radius = 24; }
            else if (kind == U_ZERGLING)  { u->hp = u->maxHp = 35;  u->radius = 7; }
            else if (kind == U_HYDRALISK) { u->hp = u->maxHp = 80;  u->radius = 9; }
            else if (kind == U_HATCHERY)  { u->hp = u->maxHp = 650; u->radius = 30; }
            else if (kind == U_MINERAL)   { u->hp = u->maxHp = 1500;u->radius = 14; }
            return i;
        }
    }
    return -1;
}

static void add_shot(int x0, int y0, int x1, int y1, BYTE col)
{
    for (int i = 0; i < MAX_SHOTS; i++)
    {
        if (!g_shots[i].active)
        {
            g_shots[i].active = 1;
            g_shots[i].x0 = x0; g_shots[i].y0 = y0;
            g_shots[i].x1 = x1; g_shots[i].y1 = y1;
            g_shots[i].life = 5; g_shots[i].color = col;
            return;
        }
    }
}

static void add_ripple(int x, int y, BYTE col)
{
    for (int i = 0; i < 8; i++)
    {
        if (!g_ripples[i].active)
        {
            g_ripples[i].active = 1; g_ripples[i].x = x; g_ripples[i].y = y;
            g_ripples[i].life = 14; g_ripples[i].color = col;
            return;
        }
    }
}

static void init_battlefield(void)
{
    for (int i = 0; i < MAX_UNITS; i++) g_units[i].active = 0;
    for (int i = 0; i < MAX_SHOTS; i++) g_shots[i].active = 0;
    for (int i = 0; i < 8; i++) g_ripples[i].active = 0;

    // Terran Base (bottom-left)
    int cc = spawn_unit(U_CMD_CENTER, 1, 210, 770);
    spawn_unit(U_BARRACKS, 1, 340, 720);

    // Mineral patches near Command Center
    int m0 = spawn_unit(U_MINERAL, 0, 75, 700);
    int m1 = spawn_unit(U_MINERAL, 0, 68, 745);
    int m2 = spawn_unit(U_MINERAL, 0, 72, 795);
    int m3 = spawn_unit(U_MINERAL, 0, 88, 845);
    int mins[4] = { m0, m1, m2, m3 };

    // 4 SCVs already harvesting!
    for (int i = 0; i < 4; i++)
    {
        int s = spawn_unit(U_SCV, 1, 145 + i * 16, 750 + (i & 1) * 20);
        if (s >= 0) { g_units[s].order = O_HARVEST; g_units[s].targetIdx = mins[i]; }
    }

    // 5 Starting Marines (pre-selected so player can move immediately!)
    for (int i = 0; i < 5; i++)
    {
        int m = spawn_unit(U_MARINE, 1, 290 + i * 24, 650 + (i & 1) * 16);
        if (m >= 0) g_units[m].selected = 1;
    }

    // Zerg Enemy Base (top-right)
    spawn_unit(U_HATCHERY, 2, 1020, 180);
    for (int i = 0; i < 5; i++)
        spawn_unit(U_ZERGLING, 2, 920 + i * 24, 240 + (i & 1) * 20);
    spawn_unit(U_HYDRALISK, 2, 950, 290);
    spawn_unit(U_HYDRALISK, 2, 1010, 290);

    // Forward Zerg scouting pack near the bridge!
    spawn_unit(U_ZERGLING, 2, 560, 520);
    spawn_unit(U_ZERGLING, 2, 595, 505);
    spawn_unit(U_ZERGLING, 2, 620, 535);
    (void)cc;
}

static int count_supply(void)
{
    int s = 0;
    for (int i = 0; i < MAX_UNITS; i++)
        if (g_units[i].active && g_units[i].team == 1 && (g_units[i].kind == U_SCV || g_units[i].kind == U_MARINE))
            s++;
    return s;
}

static void train_scv(void)
{
    if (g_minerals < 50) { set_status("NOT ENOUGH MINERALS! (NEED 50)"); return; }
    int ccIdx = -1, minIdx = -1;
    for (int i = 0; i < MAX_UNITS; i++)
    {
        if (g_units[i].active && g_units[i].kind == U_CMD_CENTER) ccIdx = i;
        if (g_units[i].active && g_units[i].kind == U_MINERAL && minIdx < 0) minIdx = i;
    }
    if (ccIdx < 0) { set_status("NO COMMAND CENTER!"); return; }
    int s = spawn_unit(U_SCV, 1, g_units[ccIdx].x - 32 + (int)(rng_next() % 24), g_units[ccIdx].y + 32);
    if (s >= 0)
    {
        g_minerals -= 50;
        if (minIdx >= 0) { g_units[s].order = O_HARVEST; g_units[s].targetIdx = minIdx; }
        set_status("SCV GOOD TO GO SIR!");
        play_sfx();
    }
}

static void train_marine(void)
{
    if (g_minerals < 50) { set_status("NOT ENOUGH MINERALS! (NEED 50)"); return; }
    int barIdx = -1;
    for (int i = 0; i < MAX_UNITS; i++)
        if (g_units[i].active && g_units[i].kind == U_BARRACKS) { barIdx = i; break; }
    if (barIdx < 0) { set_status("NO BARRACKS!"); return; }
    int m = spawn_unit(U_MARINE, 1, g_units[barIdx].x - 24 + (int)(rng_next() % 48), g_units[barIdx].y + 34);
    if (m >= 0)
    {
        g_minerals -= 50;
        g_units[m].selected = 1;
        set_status("YOU WANNA PIECE OF ME BOY?");
        play_sfx();
    }
}

static void trigger_stimpack(void)
{
    int any = 0;
    for (int i = 0; i < MAX_UNITS; i++)
    {
        UNIT* u = &g_units[i];
        if (u->active && u->selected && u->kind == U_MARINE && u->hp > 12)
        {
            u->hp -= 10; u->stimTimer = 120; any = 1;
        }
    }
    if (any) { set_status("AHHH! THATS THE STUFF! (STIMPACK)"); play_sfx(); }
}

// ============================================================================
// SMP Background Thread (verifies kernel32 CreateThread on 4-core JG OS!)
// ============================================================================
static DWORD ai_heartbeat_thread(void* param)
{
    (void)param;
    while (g_running)
    {
        g_aiThreadTicks++;
        Sleep(100);
    }
    return 0;
}

// ============================================================================
// Simulation Tick (25 Hz)
// ============================================================================
static void update_simulation(int tick)
{
    if (g_gameState != 0) return;

    int terranAlive = 0, zergHatchAlive = 0, zergAlive = 0;
    int ccIdx = -1;
    for (int i = 0; i < MAX_UNITS; i++)
    {
        if (!g_units[i].active) continue;
        if (g_units[i].team == 1) terranAlive++;
        if (g_units[i].kind == U_CMD_CENTER) ccIdx = i;
        if (g_units[i].team == 2) zergAlive++;
        if (g_units[i].kind == U_HATCHERY) zergHatchAlive = 1;
    }
    if (!zergHatchAlive && zergAlive == 0) { g_gameState = 1; set_status("VICTORY! ZERG HIVE ERADICATED!"); return; }
    if (terranAlive == 0) { g_gameState = 2; set_status("DEFEAT! TERRAN FORCES LOST!"); return; }

    // Periodic Zerg spawn wave from Hatchery
    if (zergHatchAlive && (tick % 320) == 280)
    {
        int zc = 0;
        for (int i = 0; i < MAX_UNITS; i++) if (g_units[i].active && g_units[i].team == 2) zc++;
        if (zc < 18)
        {
            for (int w = 0; w < 2; w++)
            {
                int z = spawn_unit((w == 0) ? U_ZERGLING : U_HYDRALISK, 2, 980 + w * 28, 225);
                if (z >= 0) { g_units[z].order = O_ATTACK_MOVE; g_units[z].tx = 260; g_units[z].ty = 720; }
            }
            g_waveNum++;
            set_status("WARNING: ZERG WAVE APPROACHING!");
        }
    }

    for (int i = 0; i < MAX_UNITS; i++)
    {
        UNIT* u = &g_units[i];
        if (!u->active) continue;
        if (u->cooldown > 0) u->cooldown--;
        if (u->stimTimer > 0) u->stimTimer--;
        u->anim++;

        if (u->kind == U_CMD_CENTER || u->kind == U_BARRACKS || u->kind == U_HATCHERY || u->kind == U_MINERAL)
            continue;

        int speed = (u->kind == U_ZERGLING) ? 4 : ((u->kind == U_MARINE && u->stimTimer > 0) ? 4 : 3);
        int range = (u->kind == U_MARINE) ? 105 : ((u->kind == U_HYDRALISK) ? 95 : 20);
        int dmg   = (u->kind == U_MARINE) ? 7 : ((u->kind == U_HYDRALISK) ? 10 : ((u->kind == U_ZERGLING) ? 5 : 4));

        // SCV Harvesting state machine
        if (u->kind == U_SCV && (u->order == O_HARVEST || u->order == O_RETURN_MINERAL))
        {
            if (u->order == O_HARVEST)
            {
                if (u->targetIdx < 0 || !g_units[u->targetIdx].active) { u->order = O_IDLE; continue; }
                UNIT* m = &g_units[u->targetIdx];
                int dx = m->x - u->x, dy = m->y - u->y;
                if (dx * dx + dy * dy > 24 * 24)
                {
                    if (dx > speed) u->x += speed; else if (dx < -speed) u->x -= speed; else u->x = m->x;
                    if (dy > speed) u->y += speed; else if (dy < -speed) u->y -= speed; else u->y = m->y;
                }
                else
                {
                    u->harvestTimer++;
                    if (u->harvestTimer >= 32)
                    {
                        u->harvestTimer = 0; u->carry = 8; u->order = O_RETURN_MINERAL;
                    }
                }
            }
            else if (u->order == O_RETURN_MINERAL && ccIdx >= 0)
            {
                UNIT* cc = &g_units[ccIdx];
                int dx = cc->x - u->x, dy = cc->y - u->y;
                if (dx * dx + dy * dy > 38 * 38)
                {
                    if (dx > speed) u->x += speed; else if (dx < -speed) u->x -= speed; else u->x = cc->x;
                    if (dy > speed) u->y += speed; else if (dy < -speed) u->y -= speed; else u->y = cc->y;
                }
                else
                {
                    g_minerals += u->carry;
                    u->carry = 0;
                    u->order = O_HARVEST;
                }
            }
            continue;
        }

        // Auto-acquire nearby enemy for idle or attack-moving combat units
        int enemyIdx = -1;
        if (u->order == O_ATTACK_UNIT && u->targetIdx >= 0 && g_units[u->targetIdx].active)
        {
            enemyIdx = u->targetIdx;
        }
        else if (u->order == O_IDLE || u->order == O_ATTACK_MOVE)
        {
            int bestD2 = 175 * 175;
            for (int j = 0; j < MAX_UNITS; j++)
            {
                UNIT* e = &g_units[j];
                if (!e->active || e->team == 0 || e->team == u->team) continue;
                int dx = e->x - u->x, dy = e->y - u->y;
                int d2 = dx * dx + dy * dy;
                if (d2 < bestD2) { bestD2 = d2; enemyIdx = j; }
            }
        }

        if (enemyIdx >= 0)
        {
            UNIT* e = &g_units[enemyIdx];
            int dx = e->x - u->x, dy = e->y - u->y;
            int effR = range + e->radius;
            if (dx * dx + dy * dy <= effR * effR)
            {
                if (u->cooldown == 0)
                {
                    u->cooldown = (u->stimTimer > 0) ? 7 : 13;
                    e->hp -= dmg;
                    BYTE shotCol = (u->team == 1) ? C_TRACER : ((u->kind == U_HYDRALISK) ? C_ZERG_ACID : C_EXPLODE2);
                    add_shot(u->x, u->y, e->x, e->y, shotCol);
                    if (e->hp <= 0)
                    {
                        if (e->team == 2) g_kills++;
                        add_ripple(e->x, e->y, C_EXPLODE1);
                        e->active = 0;
                    }
                }
                continue;
            }
            else if (u->order == O_ATTACK_UNIT || u->order == O_ATTACK_MOVE || u->team == 2)
            {
                if (dx > speed) u->x += speed; else if (dx < -speed) u->x -= speed; else u->x = e->x;
                if (dy > speed) u->y += speed; else if (dy < -speed) u->y -= speed; else u->y = e->y;
                continue;
            }
        }

        // Move toward waypoint
        if (u->order == O_MOVE || u->order == O_ATTACK_MOVE)
        {
            int dx = u->tx - u->x, dy = u->ty - u->y;
            if (dx * dx + dy * dy <= 10 * 10)
            {
                u->order = O_IDLE;
            }
            else
            {
                if (dx > speed) u->x += speed; else if (dx < -speed) u->x -= speed; else u->x = u->tx;
                if (dy > speed) u->y += speed; else if (dy < -speed) u->y -= speed; else u->y = u->ty;
            }
        }
    }

    // Soft separation between mobile units so squads form clean formations
    for (int i = 0; i < MAX_UNITS; i++)
    {
        UNIT* a = &g_units[i];
        if (!a->active || a->radius > 12) continue;
        for (int j = i + 1; j < MAX_UNITS; j++)
        {
            UNIT* b = &g_units[j];
            if (!b->active || b->radius > 12) continue;
            int dx = b->x - a->x, dy = b->y - a->y;
            int minD = a->radius + b->radius;
            if (dx * dx + dy * dy < minD * minD)
            {
                if (dx >= 0) { a->x--; b->x++; } else { a->x++; b->x--; }
                if (dy >= 0) { a->y--; b->y++; } else { a->y++; b->y--; }
            }
        }
        if (a->x < 16) a->x = 16; if (a->x > MAP_W - 16) a->x = MAP_W - 16;
        if (a->y < 16) a->y = 16; if (a->y > MAP_H - 16) a->y = MAP_H - 16;
    }

    for (int i = 0; i < MAX_SHOTS; i++) if (g_shots[i].active && --g_shots[i].life <= 0) g_shots[i].active = 0;
    for (int i = 0; i < 8; i++) if (g_ripples[i].active && --g_ripples[i].life <= 0) g_ripples[i].active = 0;
}

// ============================================================================
// DirectDraw 8-bit Renderer (640x480x8 Backbuffer)
// ============================================================================
static void render_frame(BYTE* fb, int pitch)
{
    // 1. Top Resource Bar (y=0..19)
    fb_rect(fb, pitch, 0, 0, SCR_W, VIEW_TOP, C_HUD_DARK);
    fb_rect(fb, pitch, 0, VIEW_TOP - 1, SCR_W, VIEW_TOP, C_HUD_BORDER);
    fb_text(fb, pitch, 8, 6, "STARCRAFT:JG", C_TEXT_GOLD);
    fb_text(fb, pitch, 96, 6, "DDRAW 640X480X8", C_TEXT_CYAN);

    // Mineral icon + count
    fb_rect(fb, pitch, 214, 5, 224, 15, C_MINERAL2);
    fb_box(fb, pitch, 214, 5, 224, 15, C_MINERAL3);
    fb_text(fb, pitch, 228, 6, "MIN:", C_TEXT_CYAN);
    fb_int(fb, pitch, 254, 6, g_minerals, C_WHITE);

    fb_text(fb, pitch, 304, 6, "SUP:", C_TEXT_GREEN);
    fb_int(fb, pitch, 330, 6, count_supply(), C_WHITE);
    fb_text(fb, pitch, 348, 6, "/24", C_HUD_BORDER);

    fb_text(fb, pitch, 386, 6, "KILLS:", C_TEXT_GOLD);
    fb_int(fb, pitch, 424, 6, g_kills, C_WHITE);

    fb_text(fb, pitch, 466, 6, "SMP:", C_TEXT_GREEN);
    fb_int(fb, pitch, 492, 6, g_aiThreadTicks & 999, C_TEXT_CYAN);

    fb_text(fb, pitch, 536, 6, "DS:", C_TEXT_GOLD);
    fb_text(fb, pitch, 556, 6, g_dsReady ? "OK" : "--", C_TEXT_GREEN);

    fb_text(fb, pitch, 582, 6, "FPS:", C_HUD_BORDER);
    fb_int(fb, pitch, 608, 6, g_fps, C_WHITE);

    // 2. Terrain Viewport (4x4 macro-blocks for super-fast 60fps rendering)
    for (int sy = VIEW_TOP; sy < HUD_Y; sy += 4)
    {
        int my = g_camY + (sy - VIEW_TOP);
        for (int sx = 0; sx < SCR_W; sx += 4)
        {
            int mx = g_camX + sx;
            BYTE c = terrain_color(mx, my);
            fb_rect(fb, pitch, sx, sy, sx + 4, sy + 4, c);
        }
    }

    // 3. Draw Units & Buildings
    for (int i = 0; i < MAX_UNITS; i++)
    {
        UNIT* u = &g_units[i];
        if (!u->active) continue;
        int sx = u->x - g_camX;
        int sy = VIEW_TOP + (u->y - g_camY);
        if (sx < -36 || sx > SCR_W + 36 || sy < VIEW_TOP - 36 || sy > HUD_Y + 36) continue;

        if (u->selected)
            fb_circle(fb, pitch, sx, sy + 2, u->radius + 3, C_SEL_GREEN, 0);

        if (u->kind == U_MINERAL)
        {
            fb_rect(fb, pitch, sx - 10, sy - 6, sx + 10, sy + 7, C_MINERAL1);
            fb_rect(fb, pitch, sx - 6,  sy - 11, sx + 4,  sy + 4, C_MINERAL2);
            fb_rect(fb, pitch, sx - 2,  sy - 9,  sx + 8,  sy + 1, C_MINERAL3);
        }
        else if (u->kind == U_CMD_CENTER)
        {
            fb_rect(fb, pitch, sx - 26, sy - 22, sx + 26, sy + 22, C_STEEL_DARK);
            fb_rect(fb, pitch, sx - 22, sy - 18, sx + 22, sy + 18, C_STEEL_MID);
            fb_rect(fb, pitch, sx - 14, sy - 12, sx + 14, sy + 10, C_TERRAN_MID);
            fb_rect(fb, pitch, sx - 8,  sy - 6,  sx + 8,  sy + 4,  C_STEEL_LIGHT);
            fb_box(fb, pitch, sx - 26, sy - 22, sx + 26, sy + 22, C_HUD_BORDER);
            fb_rect(fb, pitch, sx - 2, sy - 2, sx + 2, sy + 2, (u->anim & 16) ? C_TEXT_CYAN : C_TEXT_GOLD);
        }
        else if (u->kind == U_BARRACKS)
        {
            fb_rect(fb, pitch, sx - 22, sy - 18, sx + 22, sy + 18, C_STEEL_DARK);
            fb_rect(fb, pitch, sx - 18, sy - 14, sx + 18, sy + 14, C_STEEL_MID);
            fb_rect(fb, pitch, sx - 12, sy - 8,  sx + 12, sy + 6,  C_TERRAN_DARK);
            fb_rect(fb, pitch, sx - 6,  sy + 8,  sx + 6,  sy + 16, C_BLACK);
            fb_box(fb, pitch, sx - 22, sy - 18, sx + 22, sy + 18, C_STEEL_LIGHT);
        }
        else if (u->kind == U_HATCHERY)
        {
            fb_circle(fb, pitch, sx, sy, 26, C_ZERG_DARK, 1);
            fb_circle(fb, pitch, sx, sy, 20, C_ZERG_MID, 1);
            fb_circle(fb, pitch, sx, sy, 11, C_ZERG_RED, 1);
            fb_circle(fb, pitch, sx, sy, 5,  (u->anim & 8) ? C_EXPLODE1 : C_ZERG_BRIGHT, 1);
        }
        else if (u->kind == U_SCV)
        {
            fb_circle(fb, pitch, sx, sy, 7, C_STEEL_MID, 1);
            fb_rect(fb, pitch, sx - 5, sy - 5, sx + 5, sy + 2, C_TERRAN_BRIGHT);
            if (u->carry > 0) fb_rect(fb, pitch, sx + 4, sy - 3, sx + 9, sy + 3, C_MINERAL3);
        }
        else if (u->kind == U_MARINE)
        {
            fb_circle(fb, pitch, sx, sy, 6, C_TERRAN_DARK, 1);
            fb_circle(fb, pitch, sx, sy - 1, 4, u->stimTimer > 0 ? C_TEXT_CYAN : C_TERRAN_BRIGHT, 1);
            fb_rect(fb, pitch, sx + 2, sy - 2, sx + 8, sy + 1, C_STEEL_LIGHT);
        }
        else if (u->kind == U_ZERGLING)
        {
            fb_circle(fb, pitch, sx, sy, 6, C_ZERG_DARK, 1);
            fb_circle(fb, pitch, sx, sy, 4, C_ZERG_RED, 1);
        }
        else if (u->kind == U_HYDRALISK)
        {
            fb_circle(fb, pitch, sx, sy, 8, C_ZERG_DARK, 1);
            fb_circle(fb, pitch, sx, sy - 1, 5, C_ZERG_BRIGHT, 1);
            fb_rect(fb, pitch, sx - 3, sy - 7, sx + 3, sy - 3, C_ZERG_ACID);
        }

        // HP bar when selected or damaged
        if (u->kind != U_MINERAL && (u->selected || u->hp < u->maxHp))
        {
            int bw = u->radius * 2;
            int bx = sx - u->radius, by = sy - u->radius - 6;
            if (by >= VIEW_TOP + 2)
            {
                int fill = (u->hp * bw) / u->maxHp;
                BYTE hcol = (u->hp * 3 > u->maxHp * 2) ? C_HP_GREEN : ((u->hp * 3 > u->maxHp) ? C_HP_YELLOW : C_HP_RED);
                fb_rect(fb, pitch, bx, by, bx + bw, by + 3, C_BLACK);
                fb_rect(fb, pitch, bx, by, bx + fill, by + 3, hcol);
            }
        }
    }

    // 4. Weapon tracers & click ripples
    for (int i = 0; i < MAX_SHOTS; i++)
    {
        if (!g_shots[i].active) continue;
        fb_line(fb, pitch, g_shots[i].x0 - g_camX, VIEW_TOP + g_shots[i].y0 - g_camY,
                g_shots[i].x1 - g_camX, VIEW_TOP + g_shots[i].y1 - g_camY, g_shots[i].color);
    }
    for (int i = 0; i < 8; i++)
    {
        if (!g_ripples[i].active) continue;
        int r = 16 - g_ripples[i].life;
        fb_circle(fb, pitch, g_ripples[i].x - g_camX, VIEW_TOP + g_ripples[i].y - g_camY, r, g_ripples[i].color, 0);
    }

    // 5. Left-drag green selection box
    if (g_dragging)
    {
        int x0 = g_dragX0 < g_dragX1 ? g_dragX0 : g_dragX1;
        int y0 = g_dragY0 < g_dragY1 ? g_dragY0 : g_dragY1;
        int x1 = g_dragX0 > g_dragX1 ? g_dragX0 : g_dragX1;
        int y1 = g_dragY0 > g_dragY1 ? g_dragY0 : g_dragY1;
        if (y0 < VIEW_TOP) y0 = VIEW_TOP;
        if (y1 >= HUD_Y) y1 = HUD_Y - 1;
        fb_box(fb, pitch, x0, y0, x1, y1, C_SEL_GREEN);
    }

    // Victory / Defeat banner
    if (g_gameState != 0)
    {
        fb_rect(fb, pitch, 170, 140, 470, 210, C_HUD_DARK);
        fb_box(fb, pitch, 170, 140, 470, 210, g_gameState == 1 ? C_TEXT_GOLD : C_TEXT_RED);
        fb_text(fb, pitch, 240, 158, g_gameState == 1 ? "VICTORY! MISSION COMPLETE!" : "DEFEAT! BASE DESTROYED!",
                g_gameState == 1 ? C_TEXT_GOLD : C_TEXT_RED);
        fb_text(fb, pitch, 212, 182, "PRESS [R] TO RESTART OR [ESC] EXIT", C_WHITE);
    }

    // 6. Classic Bottom StarCraft Console (y=356..479)
    fb_rect(fb, pitch, 0, HUD_Y, SCR_W, SCR_H, C_HUD_DARK);
    fb_rect(fb, pitch, 0, HUD_Y, SCR_W, HUD_Y + 3, C_HUD_BORDER);

    // Minimap (left: x=8..136, y=364..468)
    int mmX = 8, mmY = HUD_Y + 8, mmW = 128, mmH = 96;
    fb_rect(fb, pitch, mmX - 1, mmY - 1, mmX + mmW + 1, mmY + mmH + 1, C_HUD_BORDER);
    for (int py = 0; py < mmH; py += 2)
    {
        for (int px = 0; px < mmW; px += 2)
        {
            BYTE tc = terrain_color((px * MAP_W) / mmW, (py * MAP_H) / mmH);
            fb_rect(fb, pitch, mmX + px, mmY + py, mmX + px + 2, mmY + py + 2, tc);
        }
    }
    for (int i = 0; i < MAX_UNITS; i++)
    {
        UNIT* u = &g_units[i];
        if (!u->active) continue;
        int ux = mmX + (u->x * mmW) / MAP_W;
        int uy = mmY + (u->y * mmH) / MAP_H;
        BYTE mc = (u->team == 1) ? C_TEXT_GREEN : ((u->team == 2) ? C_TEXT_RED : C_MINERAL2);
        int sz = (u->radius > 20) ? 4 : 2;
        fb_rect(fb, pitch, ux - sz / 2, uy - sz / 2, ux + sz / 2 + 1, uy + sz / 2 + 1, mc);
    }
    // White camera viewport rect on minimap
    int vx0 = mmX + (g_camX * mmW) / MAP_W;
    int vy0 = mmY + (g_camY * mmH) / MAP_H;
    int vx1 = mmX + ((g_camX + SCR_W) * mmW) / MAP_W;
    int vy1 = mmY + ((g_camY + VIEW_H) * mmH) / MAP_H;
    fb_box(fb, pitch, vx0, vy0, vx1, vy1, C_WHITE);
    fb_text(fb, pitch, 14, 470, "MINIMAP [CLICK]", C_HUD_BORDER);

    // Center Unit Status Panel (x=148..452)
    fb_rect(fb, pitch, 148, HUD_Y + 8, 452, SCR_H - 8, C_BLACK);
    fb_box(fb, pitch, 148, HUD_Y + 8, 452, SCR_H - 8, C_HUD_LIGHT);
    fb_text(fb, pitch, 158, HUD_Y + 14, g_statusMsg, C_TEXT_GOLD);

    int selCount = 0, firstSel = -1;
    for (int i = 0; i < MAX_UNITS; i++)
        if (g_units[i].active && g_units[i].selected) { if (firstSel < 0) firstSel = i; selCount++; }

    if (selCount > 0)
    {
        UNIT* su = &g_units[firstSel];
        const char* nm = (su->kind == U_MARINE) ? "TERRAN MARINE" :
                         (su->kind == U_SCV) ? "TERRAN SCV" :
                         (su->kind == U_CMD_CENTER) ? "COMMAND CENTER" : "BARRACKS";
        fb_text(fb, pitch, 158, HUD_Y + 34, nm, C_TEXT_GREEN);
        fb_text(fb, pitch, 158, HUD_Y + 48, "SELECTED:", C_HUD_BORDER);
        fb_int(fb, pitch, 218, HUD_Y + 48, selCount, C_WHITE);
        fb_text(fb, pitch, 250, HUD_Y + 48, "HP:", C_TEXT_GREEN);
        fb_int(fb, pitch, 272, HUD_Y + 48, su->hp, C_WHITE);
        fb_text(fb, pitch, 296, HUD_Y + 48, "/", C_HUD_BORDER);
        fb_int(fb, pitch, 304, HUD_Y + 48, su->maxHp, C_WHITE);
        fb_text(fb, pitch, 158, HUD_Y + 66, "L-DRAG: BOX SELECT   R-CLICK: MOVE/ATTACK", C_TEXT_CYAN);
        fb_text(fb, pitch, 158, HUD_Y + 80, "ARROWS: SCROLL MAP   [A]+R-CLICK: ATTACK", C_TEXT_CYAN);
        fb_text(fb, pitch, 158, HUD_Y + 96, g_attackMode ? "MODE: ATTACK-MOVE READY" : "MODE: STANDARD COMMAND",
                g_attackMode ? C_TEXT_RED : C_TEXT_GREEN);
    }
    else
    {
        fb_text(fb, pitch, 158, HUD_Y + 40, "NO UNITS SELECTED", C_HUD_BORDER);
        fb_text(fb, pitch, 158, HUD_Y + 60, "CLICK OR DRAG OVER BLUE UNITS TO SELECT", C_TEXT_CYAN);
        fb_text(fb, pitch, 158, HUD_Y + 78, "HOTKEYS: [S] SCV  [M] MARINE  [T] STIM", C_TEXT_GOLD);
    }

    // Right Command Card (3x2 buttons, x=462..632)
    static const char* btnLabels[6] = { "[S] SCV", "[M] MRN", "[A] ATK", "[T] STM", "[H] STP", "[R] RST" };
    for (int b = 0; b < 6; b++)
    {
        int bx = 462 + (b % 3) * 57;
        int by = HUD_Y + 10 + (b / 3) * 52;
        fb_rect(fb, pitch, bx, by, bx + 53, by + 46, C_HUD_MID);
        fb_box(fb, pitch, bx, by, bx + 53, by + 46, (b == 2 && g_attackMode) ? C_TEXT_RED : C_HUD_BORDER);
        fb_text(fb, pitch, bx + 6, by + 18, btnLabels[b], C_TEXT_GOLD);
    }
}

// ============================================================================
// Input Handling (Win32 WndProc)
// ============================================================================
static void issue_right_click(int mx, int my)
{
    int targetEnemy = -1, targetMin = -1;
    for (int i = 0; i < MAX_UNITS; i++)
    {
        UNIT* u = &g_units[i];
        if (!u->active) continue;
        int dx = u->x - mx, dy = u->y - my;
        int r = u->radius + 10;
        if (dx * dx + dy * dy <= r * r)
        {
            if (u->team == 2) targetEnemy = i;
            else if (u->kind == U_MINERAL) targetMin = i;
        }
    }

    int idx = 0;
    for (int i = 0; i < MAX_UNITS; i++)
    {
        UNIT* u = &g_units[i];
        if (!u->active || !u->selected || u->team != 1 || u->radius > 12) continue;
        int ox = ((idx % 3) - 1) * 18;
        int oy = ((idx / 3) - 1) * 18;
        idx++;
        if (targetEnemy >= 0)
        {
            u->order = O_ATTACK_UNIT; u->targetIdx = targetEnemy;
        }
        else if (targetMin >= 0 && u->kind == U_SCV)
        {
            u->order = O_HARVEST; u->targetIdx = targetMin;
        }
        else
        {
            u->order = g_attackMode ? O_ATTACK_MOVE : O_MOVE;
            u->tx = mx + ox; u->ty = my + oy;
            u->targetIdx = -1;
        }
    }
    if (idx > 0)
    {
        add_ripple(mx, my, (targetEnemy >= 0 || g_attackMode) ? C_TEXT_RED : C_SEL_GREEN);
        g_attackMode = 0;
        play_sfx();
    }
}

static LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    int cx = (int)(lParam & 0xFFFF);
    int cy = (int)((lParam >> 16) & 0xFFFF);

    if (msg == WM_MOUSEMOVE)
    {
        g_mouseX = cx; g_mouseY = cy;
        if (g_dragging) { g_dragX1 = cx; g_dragY1 = cy; }
        return 0;
    }
    if (msg == WM_LBUTTONDOWN)
    {
        // Minimap click -> jump camera!
        if (cx >= 8 && cx < 136 && cy >= HUD_Y + 8 && cy < HUD_Y + 104)
        {
            int mx = ((cx - 8) * MAP_W) / 128;
            int my = ((cy - (HUD_Y + 8)) * MAP_H) / 96;
            g_camX = mx - SCR_W / 2; g_camY = my - VIEW_H / 2;
            if (g_camX < 0) g_camX = 0; if (g_camX > MAP_W - SCR_W) g_camX = MAP_W - SCR_W;
            if (g_camY < 0) g_camY = 0; if (g_camY > MAP_H - VIEW_H) g_camY = MAP_H - VIEW_H;
            return 0;
        }
        // Command card click
        if (cx >= 462 && cx < 632 && cy >= HUD_Y + 10 && cy < SCR_H - 6)
        {
            int col = (cx - 462) / 57;
            int row = (cy - (HUD_Y + 10)) / 52;
            int btn = row * 3 + col;
            if (btn == 0) train_scv();
            else if (btn == 1) train_marine();
            else if (btn == 2) { g_attackMode = !g_attackMode; set_status("ATTACK-MOVE: RIGHT-CLICK TARGET"); }
            else if (btn == 3) trigger_stimpack();
            else if (btn == 4) { for (int i = 0; i < MAX_UNITS; i++) if (g_units[i].selected) g_units[i].order = O_IDLE; }
            else if (btn == 5) { g_minerals = 150; g_kills = 0; g_gameState = 0; init_battlefield(); set_status("BATTLEFIELD RESET!"); }
            return 0;
        }
        // Viewport drag selection start
        if (cy >= VIEW_TOP && cy < HUD_Y)
        {
            g_dragging = 1;
            g_dragX0 = g_dragX1 = cx;
            g_dragY0 = g_dragY1 = cy;
        }
        return 0;
    }
    if (msg == WM_LBUTTONUP && g_dragging)
    {
        g_dragging = 0;
        int x0 = (g_dragX0 < cx ? g_dragX0 : cx) + g_camX;
        int x1 = (g_dragX0 > cx ? g_dragX0 : cx) + g_camX;
        int y0 = (g_dragY0 < cy ? g_dragY0 : cy) - VIEW_TOP + g_camY;
        int y1 = (g_dragY0 > cy ? g_dragY0 : cy) - VIEW_TOP + g_camY;
        int single = (x1 - x0 < 6 && y1 - y0 < 6);
        int found = 0;
        for (int i = 0; i < MAX_UNITS; i++)
        {
            UNIT* u = &g_units[i];
            if (!u->active) continue;
            u->selected = 0;
            if (u->team != 1) continue;
            if (single)
            {
                int dx = u->x - x0, dy = u->y - y0;
                if (!found && dx * dx + dy * dy <= (u->radius + 6) * (u->radius + 6))
                { u->selected = 1; found = 1; }
            }
            else if (u->radius <= 12 && u->x >= x0 && u->x <= x1 && u->y >= y0 && u->y <= y1)
            {
                u->selected = 1; found = 1;
            }
        }
        if (found) set_status("STANDING BY - AWAITING ORDERS");
        return 0;
    }
    if (msg == WM_RBUTTONDOWN && cy >= VIEW_TOP && cy < HUD_Y)
    {
        issue_right_click(cx + g_camX, (cy - VIEW_TOP) + g_camY);
        return 0;
    }
    if (msg == WM_KEYDOWN)
    {
        if (wParam == VK_ESCAPE) { g_running = 0; PostQuitMessage(0); }
        else if (wParam == 'S') train_scv();
        else if (wParam == 'M') train_marine();
        else if (wParam == 'T') trigger_stimpack();
        else if (wParam == 'A') { g_attackMode = 1; set_status("ATTACK-MOVE: RIGHT-CLICK TARGET"); }
        else if (wParam == 'H') { for (int i = 0; i < MAX_UNITS; i++) if (g_units[i].selected) g_units[i].order = O_IDLE; }
        else if (wParam == 'R') { g_minerals = 150; g_kills = 0; g_gameState = 0; init_battlefield(); set_status("BATTLEFIELD RESET!"); }
        return 0;
    }
    if (msg == WM_CLOSE || msg == WM_DESTROY)
    {
        g_running = 0;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

// ============================================================================
// Entry Point (MS x64 WinMainCRTStartup)
// ============================================================================
void WinMainCRTStartup(void)
{
    HINSTANCE hInst = GetModuleHandleA(NULL);
    timeBeginPeriod(1);

    WNDCLASSA wc;
    for (int i = 0; i < (int)sizeof(wc); i++) ((BYTE*)&wc)[i] = 0;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = "StarCraftJGClass";
    RegisterClassA(&wc);

    HWND hwnd = CreateWindowExA(0, "StarCraftJGClass",
                                "StarCraft: JG Edition (DirectDraw 640x480x8)",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                100, 60, SCR_W + 4, SCR_H + 26,
                                NULL, NULL, hInst, NULL);
    ShowWindow(hwnd, 1);

    // 1. Initialize DirectDraw 640x480 8-bit 256-Color Flip Chain!
    if (DirectDrawCreate(NULL, &g_pDD, NULL) == 0 && g_pDD)
    {
        g_pDD->lpVtbl->SetCooperativeLevel(g_pDD, hwnd, 8); // DDSCL_NORMAL
        g_pDD->lpVtbl->SetDisplayMode(g_pDD, SCR_W, SCR_H, 8);

        init_palette();
        g_pDD->lpVtbl->CreatePalette(g_pDD, 4, g_pal, &g_pPal, NULL); // DDPCAPS_8BIT

        DDSURFACEDESC ddsd;
        for (int i = 0; i < (int)sizeof(ddsd); i++) ((BYTE*)&ddsd)[i] = 0;
        ddsd.dwSize = sizeof(ddsd);
        ddsd.dwFlags = 1 | 0x20; // DDSD_CAPS | DDSD_BACKBUFFERCOUNT
        ddsd.ddsCaps.dwCaps = 0x200 | 0x10 | 0x08; // PRIMARY | FLIP | COMPLEX
        ddsd.dwBackBufferCount = 1;
        g_pDD->lpVtbl->CreateSurface(g_pDD, &ddsd, &g_pPrimary, NULL);
        if (g_pPrimary)
        {
            if (g_pPal) g_pPrimary->lpVtbl->SetPalette(g_pPrimary, g_pPal);
            DDSCAPS caps = { 4 }; // DDSCAPS_BACKBUFFER
            g_pPrimary->lpVtbl->GetAttachedSurface(g_pPrimary, &caps, &g_pBack);
        }
    }

    // 2. Initialize DirectSound PCM Buffer + Synthesize Retro Sci-Fi SFX!
    if (DirectSoundCreate(NULL, &g_pDS, NULL) == 0 && g_pDS)
    {
        g_pDS->lpVtbl->SetCooperativeLevel(g_pDS, hwnd, 2);
        WAVEFORMATEX wfx = { 1, 1, 22050, 22050, 1, 8, 0 };
        DSBUFFERDESC dsbd = { sizeof(dsbd), 0, 3200, 0, &wfx };
        if (g_pDS->lpVtbl->CreateSoundBuffer(g_pDS, &dsbd, &g_pDSBuf, NULL) == 0 && g_pDSBuf)
        {
            void *p1 = NULL, *p2 = NULL;
            DWORD b1 = 0, b2 = 0;
            if (g_pDSBuf->lpVtbl->Lock(g_pDSBuf, 0, 3200, &p1, &b1, &p2, &b2, 0) == 0 && p1)
            {
                BYTE* pcm = (BYTE*)p1;
                for (DWORD i = 0; i < b1; i++)
                {
                    // Punchy Terran sci-fi descending pulse (880Hz -> 320Hz)
                    DWORD per = 12 + (i * 26) / (b1 + 1);
                    int env = 70 - (int)((i * 64) / (b1 + 1));
                    pcm[i] = (BYTE)(128 + (((i / per) & 1) ? env : -env));
                }
                g_pDSBuf->lpVtbl->Unlock(g_pDSBuf, p1, b1, p2, b2);
            }
            g_dsReady = 1;
            play_sfx(); // Startup AC97 sound check!
        }
    }

    // 3. Spawn real SMP background thread via kernel32 CreateThread!
    HANDLE hThr = CreateThread(NULL, 0, ai_heartbeat_thread, NULL, 0, NULL);

    init_battlefield();

    DWORD lastSim = timeGetTime();
    DWORD lastFpsTick = lastSim;
    DWORD lastWaterTick = lastSim;
    int frames = 0, simTick = 0;

    MSG msg;
    while (g_running)
    {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT) { g_running = 0; break; }
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        if (!g_running) break;

        // Smooth camera scroll via GetAsyncKeyState()
        if (GetAsyncKeyState(VK_LEFT)  & 0x8000) g_camX -= 10;
        if (GetAsyncKeyState(VK_RIGHT) & 0x8000) g_camX += 10;
        if (GetAsyncKeyState(VK_UP)    & 0x8000) g_camY -= 10;
        if (GetAsyncKeyState(VK_DOWN)  & 0x8000) g_camY += 10;
        if (g_camX < 0) g_camX = 0; if (g_camX > MAP_W - SCR_W) g_camX = MAP_W - SCR_W;
        if (g_camY < 0) g_camY = 0; if (g_camY > MAP_H - VIEW_H) g_camY = MAP_H - VIEW_H;

        DWORD now = timeGetTime();
        if (now - lastSim >= 40)
        {
            lastSim = now;
            update_simulation(simTick++);
        }

        // Classic StarCraft 8-bit Water Palette Cycling via IDirectDrawPalette::SetEntries!
        if (g_pPal && now - lastWaterTick >= 180)
        {
            lastWaterTick = now;
            PALETTEENTRY tmp = g_pal[C_WATER_BASE + 7];
            for (int k = 7; k > 0; k--) g_pal[C_WATER_BASE + k] = g_pal[C_WATER_BASE + k - 1];
            g_pal[C_WATER_BASE] = tmp;
            g_pPal->lpVtbl->SetEntries(g_pPal, 0, C_WATER_BASE, 8, &g_pal[C_WATER_BASE]);
        }

        // Lock DirectDraw Backbuffer -> Render 640x480x8 -> Unlock -> Flip!
        if (g_pPrimary && g_pBack)
        {
            DDSURFACEDESC desc;
            desc.dwSize = sizeof(desc);
            if (g_pBack->lpVtbl->Lock(g_pBack, NULL, &desc, 1, NULL) == 0 && desc.lpSurface)
            {
                render_frame((BYTE*)desc.lpSurface, desc.lPitch);
                g_pBack->lpVtbl->Unlock(g_pBack, NULL);
                g_pPrimary->lpVtbl->Flip(g_pPrimary, NULL, 1);
            }
        }

        frames++;
        if (now - lastFpsTick >= 1000)
        {
            g_fps = frames;
            frames = 0;
            lastFpsTick = now;
        }
        Sleep(16);
    }

    if (hThr) CloseHandle(hThr);
    ExitProcess(0);
}
