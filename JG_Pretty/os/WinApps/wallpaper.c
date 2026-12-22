/*
 * wallpaper.c - JG OS Desktop Wallpaper & Master Volume Studio (Win64 PE32+)
 *
 * Launched from the Desktop "Wallpaper" quick-launch card or Bottom Taskbar [BG] button.
 * Allows switching between 6 built-in wallpapers or any custom JPG/PNG/BMP image,
 * adjusting HDA/AC97 master audio volume + mute, and saving defaults to WinApps/desktop_cfg.ini.
 */

#include "img_decode.h"

typedef unsigned char      BYTE;
typedef unsigned short     WORD;
typedef unsigned int       DWORD;
typedef unsigned int       UINT;
typedef unsigned long long QWORD;
typedef unsigned long long WPARAM;
typedef long long          LPARAM;
typedef long long          LRESULT;
typedef unsigned long long size_t;

typedef void* HANDLE;
typedef void* HWND;
typedef void* HDC;
typedef void* HINSTANCE;
typedef void* HICON;
typedef void* HCURSOR;
typedef void* HBRUSH;
typedef void* HMENU;
typedef void* HGDIOBJ;
typedef void* HBITMAP;

#define DLLIMP __declspec(dllimport)
#define RGB_W32(r,g,b) ((DWORD)(((BYTE)(r)) | (((DWORD)(BYTE)(g)) << 8) | (((DWORD)(BYTE)(b)) << 16)))

#define WM_CREATE           0x0001
#define WM_DESTROY          0x0002
#define WM_PAINT            0x000F
#define WM_KEYDOWN          0x0100
#define WM_LBUTTONDOWN      0x0201
#define WM_LBUTTONUP        0x0202
#define WM_MOUSEMOVE        0x0200
#define WM_MOUSEWHEEL       0x020A

#define WS_OVERLAPPEDWINDOW 0x00CF0000U
#define WS_VISIBLE          0x10000000U
#define CW_USEDEFAULT       ((int)0x80000000)
#define SRCCOPY             0x00CC0020U
#define TRANSPARENT         1

#define GENERIC_READ        0x80000000U
#define GENERIC_WRITE       0x40000000U
#define CREATE_ALWAYS       2
#define OPEN_EXISTING       3
#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)

#define VK_ESCAPE           0x1B
#define VK_LEFT             0x25
#define VK_RIGHT            0x27

typedef struct { int left, top, right, bottom; } RECT;
typedef struct { int x, y; } POINT;
typedef struct { HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt; } MSG;
typedef LRESULT (*WNDPROC)(HWND, UINT, WPARAM, LPARAM);

typedef struct {
    UINT style; WNDPROC lpfnWndProc; int cbClsExtra; int cbWndExtra;
    HINSTANCE hInstance; HICON hIcon; HCURSOR hCursor; HBRUSH hbrBackground;
    const char* lpszMenuName; const char* lpszClassName;
} WNDCLASSA;

typedef struct {
    HDC hdc; int fErase; RECT rcPaint; int fRestore; int fIncUpdate; BYTE rgbReserved[32];
} PAINTSTRUCT;

typedef struct {
    DWORD lStructSize; HWND hwndOwner; HINSTANCE hInstance;
    const char* lpstrFilter; char* lpstrCustomFilter; DWORD nMaxCustFilter;
    DWORD nFilterIndex; char* lpstrFile; DWORD nMaxFile;
    char* lpstrFileTitle; DWORD nMaxFileTitle; const char* lpstrInitialDir;
    const char* lpstrTitle; DWORD Flags;
    WORD nFileOffset; WORD nFileExtension; const char* lpstrDefExt;
    LPARAM lCustData; void* lpfnHook; const char* lpTemplateName;
} OPENFILENAMEA;

DLLIMP WORD    RegisterClassA(const WNDCLASSA* wc);
DLLIMP HWND    CreateWindowExA(DWORD ex, const char* cls, const char* name, DWORD style,
                               int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, void* param);
DLLIMP int     ShowWindow(HWND hwnd, int cmd);
DLLIMP int     UpdateWindow(HWND hwnd);
DLLIMP int     GetMessageA(MSG* msg, HWND hwnd, UINT fMin, UINT fMax);
DLLIMP int     TranslateMessage(const MSG* msg);
DLLIMP LRESULT DispatchMessageA(const MSG* msg);
DLLIMP LRESULT DefWindowProcA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
DLLIMP HDC     BeginPaint(HWND hwnd, PAINTSTRUCT* ps);
DLLIMP int     EndPaint(HWND hwnd, const PAINTSTRUCT* ps);
DLLIMP int     InvalidateRect(HWND hwnd, const RECT* rc, int erase);
DLLIMP int     FillRect(HDC hdc, const RECT* rc, HBRUSH hbr);
DLLIMP void    PostQuitMessage(int code);
DLLIMP int     DestroyWindow(HWND hwnd);

DLLIMP HDC     CreateCompatibleDC(HDC hdc);
DLLIMP HBITMAP CreateCompatibleBitmap(HDC hdc, int cx, int cy);
DLLIMP HGDIOBJ SelectObject(HDC hdc, HGDIOBJ obj);
DLLIMP int     DeleteObject(HGDIOBJ obj);
DLLIMP int     DeleteDC(HDC hdc);
DLLIMP int     BitBlt(HDC dst, int x, int y, int cx, int cy, HDC src, int x1, int y1, DWORD rop);
DLLIMP HBRUSH  CreateSolidBrush(DWORD col);
DLLIMP HGDIOBJ CreatePen(int style, int width, DWORD col);
DLLIMP DWORD   SetTextColor(HDC hdc, DWORD col);
DLLIMP int     SetBkMode(HDC hdc, int mode);
DLLIMP int     TextOutA(HDC hdc, int x, int y, const char* str, int len);
DLLIMP int     MoveToEx(HDC hdc, int x, int y, POINT* prev);
DLLIMP int     LineTo(HDC hdc, int x, int y);

DLLIMP int     GetOpenFileNameA(OPENFILENAMEA* ofn);
DLLIMP HANDLE  CreateFileA(const char* name, DWORD acc, DWORD share, void* sec, DWORD disp, DWORD flg, HANDLE tmpl);
DLLIMP int     ReadFile(HANDLE h, void* buf, DWORD n, DWORD* rd, void* ov);
DLLIMP int     WriteFile(HANDLE h, const void* buf, DWORD n, DWORD* wr, void* ov);
DLLIMP int     CloseHandle(HANDLE h);
DLLIMP DWORD   GetFileSize(HANDLE h, DWORD* hi);
DLLIMP DWORD   GetLogicalDrives(void);

typedef struct {
    WORD  wFormatTag;
    WORD  nChannels;
    DWORD nSamplesPerSec;
    DWORD nAvgBytesPerSec;
    WORD  nBlockAlign;
    WORD  wBitsPerSample;
    WORD  cbSize;
} WAVEFORMATEX;

typedef struct {
    char*  lpData;
    DWORD  dwBufferLength;
    DWORD  dwBytesRecorded;
    QWORD  dwUser;
    DWORD  dwFlags;
    DWORD  dwLoops;
    void*  lpNext;
    QWORD  reserved;
} WAVEHDR;

DLLIMP UINT    waveOutOpen(HANDLE* phwo, UINT uDeviceID, const WAVEFORMATEX* pwfx, QWORD dwCallback, QWORD dwInstance, DWORD fdwOpen);
DLLIMP UINT    waveOutPrepareHeader(HANDLE hwo, WAVEHDR* pwh, UINT cbwh);
DLLIMP UINT    waveOutWrite(HANDLE hwo, WAVEHDR* pwh, UINT cbwh);
DLLIMP UINT    waveOutUnprepareHeader(HANDLE hwo, WAVEHDR* pwh, UINT cbwh);
DLLIMP UINT    waveOutClose(HANDLE hwo);
DLLIMP void    Sleep(DWORD dwMilliseconds);

DLLIMP int     JG_GetAudioVolume(int* outVol, int* outMuted);
DLLIMP int     JG_SetAudioVolume(int vol, int muted);
DLLIMP int     JG_GetWallpaperStyle(void);
DLLIMP int     JG_SetWallpaperStyle(int style);
DLLIMP int     JG_SetWallpaperPixels(const DWORD* bgra, int width, int height);
DLLIMP void    ExitProcess(UINT code);

DLLIMP void*   malloc(size_t sz);
DLLIMP void    free(void* p);
DLLIMP void*   memset(void* d, int v, size_t n);
DLLIMP size_t  strlen(const char* s);
DLLIMP int     snprintf(char* buf, size_t cap, const char* fmt, ...);

#define WIN_W    660
#define WIN_H    490
#define CLI_W    656
#define CLI_H    460
#define CHAR_W   8
#define CHAR_H   16

#define PRESET_COUNT 6

typedef struct {
    const char* name;
    const char* desc;
    DWORD       topCol;
    DWORD       botCol;
    DWORD       accentCol;
} WP_PRESET;

static const WP_PRESET g_wp[PRESET_COUNT] = {
    { "Aurora Night",   "Midnight Northern Lights", RGB_W32(12, 22, 54),  RGB_W32(20, 74, 108),  RGB_W32(72, 212, 200) },
    { "Sunset Horizon", "Warm Amber & Dusk Sea",    RGB_W32(44, 20, 62),  RGB_W32(214, 108, 64), RGB_W32(255, 208, 112) },
    { "Cyber Grid",     "Neon Synthwave Horizon",   RGB_W32(18, 10, 48),  RGB_W32(84, 20, 112),  RGB_W32(42, 226, 240) },
    { "Emerald Forest", "Misty Pine Silhouettes",   RGB_W32(10, 32, 34),  RGB_W32(26, 86, 72),   RGB_W32(96, 232, 168) },
    { "Minimal Slate",  "Clean Studio Graphite",    RGB_W32(20, 24, 34),  RGB_W32(36, 42, 56),   RGB_W32(118, 178, 255) },
    { "Ocean Breeze",   "Bright Daylight Coast",    RGB_W32(118, 186, 234), RGB_W32(48, 138, 186), RGB_W32(255, 246, 198) }
};

static HWND    g_hwnd = 0;
static HDC     g_memDC = 0;
static HBITMAP g_memBmp = 0;

static int  g_curStyle = 0;
static int  g_vol = 80;
static int  g_muted = 0;
static int  g_draggingVol = 0;
static char g_status[128] = "Select a Desktop Wallpaper or adjust Master Audio Volume";

static RECT g_rcPreset[PRESET_COUNT];
static RECT g_rcCustomImg, g_rcSaveCfg, g_rcClose;
static RECT g_rcVolDown, g_rcVolTrack, g_rcVolUp, g_rcMuteBtn, g_rcTestBtn;

static void set_rc(RECT* r, int l, int t, int ri, int b) { r->left = l; r->top = t; r->right = ri; r->bottom = b; }
static int  pt_in(const RECT* r, int x, int y) { return (x >= r->left && x < r->right && y >= r->top && y < r->bottom); }

static void fill_box(HDC dc, int l, int t, int r, int b, DWORD col)
{
    if (r <= l || b <= t) return;
    RECT rc = { l, t, r, b };
    HBRUSH br = CreateSolidBrush(col);
    FillRect(dc, &rc, br);
    DeleteObject(br);
}

static void draw_border(HDC dc, int l, int t, int r, int b, DWORD col)
{
    HGDIOBJ pen = CreatePen(0, 1, col);
    SelectObject(dc, pen);
    MoveToEx(dc, l, t, 0); LineTo(dc, r - 1, t); LineTo(dc, r - 1, b - 1);
    LineTo(dc, l, b - 1); LineTo(dc, l, t);
    DeleteObject(pen);
}

static void draw_str(HDC dc, int x, int y, const char* s, int maxC, DWORD col)
{
    int len = (int)strlen(s);
    if (len > maxC) len = maxC;
    if (len <= 0) return;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, col);
    TextOutA(dc, x, y, s, len);
}

static void draw_btn(HDC dc, const RECT* r, const char* txt, DWORD bg, DWORD fg, DWORD bd)
{
    int x1 = r->left, y1 = r->top, x2 = r->right, y2 = r->bottom;
    fill_box(dc, x1 + 1, y1, x2 - 1, y2, bg);
    fill_box(dc, x1, y1 + 1, x2, y2 - 1, bg);
    draw_border(dc, x1, y1, x2, y2, bd);
    if (x2 - x1 > 6 && y2 - y1 > 4)
    {
        HGDIOBJ pen = CreatePen(0, 1, RGB_W32(104, 146, 206));
        SelectObject(dc, pen);
        MoveToEx(dc, x1 + 2, y1 + 1, 0); LineTo(dc, x2 - 2, y1 + 1);
        DeleteObject(pen);
    }
    int len = (int)strlen(txt);
    int tx = r->left + ((r->right - r->left) - len * CHAR_W) / 2;
    int ty = r->top + ((r->bottom - r->top) - CHAR_H) / 2;
    draw_str(dc, tx, ty, txt, 40, fg);
}

static void save_desktop_config(void)
{
    char buf[160];
    int styleToSave = (g_curStyle >= 0 && g_curStyle < PRESET_COUNT) ? g_curStyle : 0;
    int len = snprintf(buf, sizeof(buf), "vol=%d\nmuted=%d\nstyle=%d\n",
                       g_vol, g_muted ? 1 : 0, styleToSave);
    DWORD drives = GetLogicalDrives();
    for (int d = 25; d >= 2; d--)
    {
        if (!(drives & (1U << d))) continue;
        char probe[64], path[80];
        snprintf(probe, sizeof(probe), "%c:/WinApps/wallpaper/wallpaper.exe", 'A' + d);
        HANDLE hp = CreateFileA(probe, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
        if (hp != INVALID_HANDLE_VALUE)
        {
            CloseHandle(hp);
            snprintf(path, sizeof(path), "%c:/WinApps/wallpaper/desktop_cfg.ini", 'A' + d);
        }
        else
        {
            snprintf(path, sizeof(path), "%c:/WinApps/desktop_cfg.ini", 'A' + d);
        }
        HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
        if (h != INVALID_HANDLE_VALUE)
        {
            DWORD wr = 0;
            WriteFile(h, buf, (DWORD)len, &wr, 0);
            CloseHandle(h);
            snprintf(g_status, sizeof(g_status), "Saved settings to %s (vol=%d%%, style=%s)",
                     path, g_vol, g_wp[styleToSave].name);
            return;
        }
    }
    snprintf(g_status, sizeof(g_status), "Applied live (no writable WinApps/ folder found to save)");
}

static void apply_custom_image_dialog(void)
{
    char filePath[260];
    memset(filePath, 0, sizeof(filePath));
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = "Images (*.jpg;*.png;*.bmp)\0*.jpg;*.jpeg;*.png;*.bmp\0All Files\0*.*\0";
    ofn.lpstrFile = filePath;
    ofn.nMaxFile = sizeof(filePath);
    ofn.lpstrTitle = "Select Desktop Wallpaper Image";
    if (!GetOpenFileNameA(&ofn) || !filePath[0]) return;

    HANDLE h = CreateFileA(filePath, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE)
    {
        snprintf(g_status, sizeof(g_status), "Cannot open image: %s", filePath);
        return;
    }
    DWORD sz = GetFileSize(h, 0);
    if (sz < 16 || sz > 6U * 1024U * 1024U)
    {
        CloseHandle(h);
        snprintf(g_status, sizeof(g_status), "Image size invalid (%u bytes, max 6MB)", sz);
        return;
    }
    img_u8* raw = (img_u8*)malloc(sz);
    if (!raw) { CloseHandle(h); return; }
    DWORD rd = 0;
    ReadFile(h, raw, sz, &rd, 0);
    CloseHandle(h);

    int iw = 0, ih = 0;
    img_u8* bgra = 0;
    const char* fmt = "?";
    if (img_decode_any(raw, rd, 1920, RGB_W32(10, 16, 36), &iw, &ih, &bgra, &fmt) && bgra)
    {
        if (JG_SetWallpaperPixels((const DWORD*)bgra, iw, ih))
        {
            g_curStyle = -1;
            snprintf(g_status, sizeof(g_status), "Custom wallpaper applied: %dx%d (%s)", iw, ih, fmt);
        }
        else
        {
            snprintf(g_status, sizeof(g_status), "Failed to apply custom wallpaper pixels");
        }
        free(bgra);
    }
    else
    {
        snprintf(g_status, sizeof(g_status), "Unsupported or corrupt image: %s", filePath);
    }
    free(raw);
}

static void render_ui(void)
{
    if (!g_memDC) return;
    HDC dc = g_memDC;

    fill_box(dc, 0, 0, CLI_W, CLI_H, RGB_W32(13, 19, 34));
    fill_box(dc, 0, 0, CLI_W, 44, RGB_W32(20, 32, 58));
    draw_border(dc, 0, 0, CLI_W, 44, RGB_W32(58, 96, 152));
    draw_str(dc, 16, 8,  "JG OS Personalization & Audio Studio", 64, RGB_W32(240, 248, 255));
    draw_str(dc, 16, 25, "Desktop Wallpaper Switcher + Taskbar Master Volume Mixer", 72, RGB_W32(136, 198, 242));

    /* Section 1: Desktop Wallpaper Grid (2 cols x 3 rows) */
    draw_str(dc, 16, 56, "1. Desktop Wallpaper Presets (Click to apply immediately):", 68, RGB_W32(210, 232, 255));

    int cardW = 304, cardH = 68, gapX = 16, gapY = 10;
    int startX = 16, startY = 80;
    for (int i = 0; i < PRESET_COUNT; i++)
    {
        int col = i % 2;
        int row = i / 2;
        int x1 = startX + col * (cardW + gapX);
        int y1 = startY + row * (cardH + gapY);
        int x2 = x1 + cardW;
        int y2 = y1 + cardH;
        set_rc(&g_rcPreset[i], x1, y1, x2, y2);

        int sel = (g_curStyle == i);
        fill_box(dc, x1, y1, x2, y2, sel ? RGB_W32(28, 56, 98) : RGB_W32(20, 30, 52));
        draw_border(dc, x1, y1, x2, y2, sel ? RGB_W32(74, 222, 128) : RGB_W32(52, 82, 128));

        /* Mini two-tone wallpaper preview swatch */
        int px1 = x1 + 8, py1 = y1 + 8, px2 = px1 + 78, py2 = y2 - 8;
        int pmid = (py1 + py2) / 2;
        fill_box(dc, px1, py1, px2, pmid, g_wp[i].topCol);
        fill_box(dc, px1, pmid, px2, py2, g_wp[i].botCol);
        fill_box(dc, px1 + 6, pmid - 2, px2 - 6, pmid + 1, g_wp[i].accentCol);
        draw_border(dc, px1, py1, px2, py2, RGB_W32(120, 152, 196));

        draw_str(dc, px2 + 12, y1 + 14, g_wp[i].name, 26, sel ? RGB_W32(110, 245, 168) : RGB_W32(236, 244, 255));
        draw_str(dc, px2 + 12, y1 + 36, g_wp[i].desc, 26, RGB_W32(154, 184, 218));
    }

    set_rc(&g_rcCustomImg, 16, 314, 250, 344);
    draw_btn(dc, &g_rcCustomImg, "Load Custom Image (.jpg/.png)...", RGB_W32(34, 92, 168), RGB_W32(255, 255, 255), RGB_W32(96, 178, 255));

    /* Section 2: Master Volume Control */
    draw_str(dc, 16, 358, "2. Master Audio Volume (Syncs live with Bottom Taskbar [VOL]):", 72, RGB_W32(210, 232, 255));

    set_rc(&g_rcVolDown, 16, 382, 54, 412);
    set_rc(&g_rcVolTrack, 62, 382, 412, 412);
    set_rc(&g_rcVolUp, 420, 382, 458, 412);
    set_rc(&g_rcMuteBtn, 468, 382, 548, 412);
    set_rc(&g_rcTestBtn, 556, 382, 640, 412);

    draw_btn(dc, &g_rcVolDown, "-10", RGB_W32(28, 46, 82), RGB_W32(235, 245, 255), RGB_W32(66, 108, 168));
    draw_btn(dc, &g_rcVolUp,   "+10", RGB_W32(28, 46, 82), RGB_W32(235, 245, 255), RGB_W32(66, 108, 168));
    draw_btn(dc, &g_rcMuteBtn, g_muted ? "Unmute" : "Mute",
             g_muted ? RGB_W32(156, 42, 52) : RGB_W32(42, 64, 102),
             RGB_W32(255, 255, 255),
             g_muted ? RGB_W32(248, 113, 113) : RGB_W32(74, 128, 198));
    draw_btn(dc, &g_rcTestBtn, "Test Beep", RGB_W32(24, 122, 92), RGB_W32(255, 255, 255), RGB_W32(74, 222, 128));

    fill_box(dc, g_rcVolTrack.left, g_rcVolTrack.top, g_rcVolTrack.right, g_rcVolTrack.bottom, RGB_W32(18, 28, 48));
    int trackW = g_rcVolTrack.right - g_rcVolTrack.left - 4;
    int fillW = (trackW * g_vol) / 100;
    if (fillW > 0)
    {
        fill_box(dc, g_rcVolTrack.left + 2, g_rcVolTrack.top + 2,
                 g_rcVolTrack.left + 2 + fillW, g_rcVolTrack.bottom - 2,
                 g_muted ? RGB_W32(142, 68, 76) : RGB_W32(34, 168, 118));
    }
    draw_border(dc, g_rcVolTrack.left, g_rcVolTrack.top, g_rcVolTrack.right, g_rcVolTrack.bottom, RGB_W32(78, 134, 204));
    char vbuf[32];
    snprintf(vbuf, sizeof(vbuf), g_muted ? "MUTED (%d%%)" : "Master Volume: %d%%", g_vol);
    draw_str(dc, g_rcVolTrack.left + 96, g_rcVolTrack.top + 7, vbuf, 28, RGB_W32(245, 250, 255));

    /* Footer bar + Save / Close */
    set_rc(&g_rcSaveCfg, 434, 314, 560, 344);
    set_rc(&g_rcClose,   568, 314, 640, 344);
    draw_btn(dc, &g_rcSaveCfg, "Save Defaults", RGB_W32(22, 148, 92), RGB_W32(255, 255, 255), RGB_W32(74, 222, 128));
    draw_btn(dc, &g_rcClose,   "Close",         RGB_W32(42, 54, 78),  RGB_W32(230, 240, 255), RGB_W32(82, 108, 148));

    fill_box(dc, 0, CLI_H - 30, CLI_W, CLI_H, RGB_W32(18, 28, 48));
    draw_border(dc, 0, CLI_H - 30, CLI_W, CLI_H, RGB_W32(48, 76, 122));
    draw_str(dc, 12, CLI_H - 22, g_status, 78, RGB_W32(174, 220, 255));
}

static void repaint(void)
{
    render_ui();
    InvalidateRect(g_hwnd, 0, 0);
    UpdateWindow(g_hwnd);
}

static void set_vol_from_track_x(int mx)
{
    int left = g_rcVolTrack.left + 2;
    int width = (g_rcVolTrack.right - g_rcVolTrack.left) - 4;
    int pct = (width > 0) ? ((mx - left) * 100) / width : 0;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    g_vol = pct;
    g_muted = (pct == 0) ? 1 : 0;
    JG_SetAudioVolume(g_vol, g_muted);
    snprintf(g_status, sizeof(g_status), "Master Volume: %d%%%s", g_vol, g_muted ? " (Muted)" : "");
}

static LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CREATE)
    {
        g_hwnd = hwnd;
        g_memDC = CreateCompatibleDC(0);
        g_memBmp = CreateCompatibleBitmap(0, CLI_W, CLI_H);
        SelectObject(g_memDC, g_memBmp);
        g_curStyle = JG_GetWallpaperStyle();
        JG_GetAudioVolume(&g_vol, &g_muted);
        render_ui();
        return 0;
    }
    else if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        BitBlt(hdc, 0, 0, CLI_W, CLI_H, g_memDC, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    else if (msg == WM_LBUTTONDOWN)
    {
        int mx = (int)(lp & 0xFFFF), my = (int)((lp >> 16) & 0xFFFF);
        for (int i = 0; i < PRESET_COUNT; i++)
        {
            if (pt_in(&g_rcPreset[i], mx, my))
            {
                if (JG_SetWallpaperStyle(i))
                {
                    g_curStyle = i;
                    snprintf(g_status, sizeof(g_status), "Applied wallpaper: %s", g_wp[i].name);
                }
                repaint();
                return 0;
            }
        }
        if (pt_in(&g_rcCustomImg, mx, my)) { apply_custom_image_dialog(); repaint(); return 0; }
        if (pt_in(&g_rcSaveCfg, mx, my))   { save_desktop_config(); repaint(); return 0; }
        if (pt_in(&g_rcClose, mx, my))     { DestroyWindow(hwnd); return 0; }
        if (pt_in(&g_rcVolDown, mx, my))
        {
            g_vol = (g_vol >= 10) ? (g_vol - 10) : 0;
            if (g_vol == 0) g_muted = 1;
            JG_SetAudioVolume(g_vol, g_muted);
            snprintf(g_status, sizeof(g_status), "Master Volume: %d%%", g_vol);
            repaint(); return 0;
        }
        if (pt_in(&g_rcVolUp, mx, my))
        {
            g_vol = (g_vol <= 90) ? (g_vol + 10) : 100;
            g_muted = 0;
            JG_SetAudioVolume(g_vol, g_muted);
            snprintf(g_status, sizeof(g_status), "Master Volume: %d%%", g_vol);
            repaint(); return 0;
        }
        if (pt_in(&g_rcMuteBtn, mx, my))
        {
            g_muted = !g_muted;
            JG_SetAudioVolume(g_vol, g_muted);
            snprintf(g_status, sizeof(g_status), g_muted ? "Audio Muted" : "Audio Unmuted (%d%%)", g_vol);
            repaint(); return 0;
        }
        if (pt_in(&g_rcTestBtn, mx, my))
        {
            static short chimePcm[6720 * 2];
            for (int i = 0; i < 6720; i++)
            {
                int half = (i < 3360) ? 45 : 30; /* 528Hz -> 792Hz pleasant two-note chime @ 48kHz */
                short v = ((i / half) & 1) ? 9000 : -9000;
                chimePcm[i * 2] = v;
                chimePcm[i * 2 + 1] = v;
            }
            HANDLE hwo = 0;
            WAVEFORMATEX wfx = { 1, 2, 48000, 192000, 4, 16, 0 };
            if (waveOutOpen(&hwo, 0xFFFFFFFFU, &wfx, 0, 0, 0) == 0 && hwo)
            {
                WAVEHDR wh;
                memset(&wh, 0, sizeof(wh));
                wh.lpData = (char*)chimePcm;
                wh.dwBufferLength = sizeof(chimePcm);
                waveOutPrepareHeader(hwo, &wh, sizeof(wh));
                waveOutWrite(hwo, &wh, sizeof(wh));
                Sleep(150);
                waveOutUnprepareHeader(hwo, &wh, sizeof(wh));
                waveOutClose(hwo);
            }
            snprintf(g_status, sizeof(g_status), "Played test chime at %d%% volume", g_muted ? 0 : g_vol);
            repaint(); return 0;
        }
        if (pt_in(&g_rcVolTrack, mx, my))
        {
            g_draggingVol = 1;
            set_vol_from_track_x(mx);
            repaint(); return 0;
        }
        return 0;
    }
    else if (msg == WM_MOUSEMOVE)
    {
        if (g_draggingVol)
        {
            int mx = (int)(lp & 0xFFFF);
            set_vol_from_track_x(mx);
            repaint();
        }
        return 0;
    }
    else if (msg == WM_LBUTTONUP)
    {
        g_draggingVol = 0;
        return 0;
    }
    else if (msg == WM_MOUSEWHEEL)
    {
        int delta = (int)(short)((wp >> 16) & 0xFFFF);
        g_vol += (delta > 0) ? 5 : -5;
        if (g_vol < 0) g_vol = 0;
        if (g_vol > 100) g_vol = 100;
        g_muted = (g_vol == 0) ? 1 : 0;
        JG_SetAudioVolume(g_vol, g_muted);
        snprintf(g_status, sizeof(g_status), "Master Volume: %d%%", g_vol);
        repaint();
        return 0;
    }
    else if (msg == WM_KEYDOWN)
    {
        if (wp == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        if (wp == VK_LEFT || wp == VK_RIGHT)
        {
            g_vol += (wp == VK_RIGHT) ? 5 : -5;
            if (g_vol < 0) g_vol = 0;
            if (g_vol > 100) g_vol = 100;
            g_muted = (g_vol == 0) ? 1 : 0;
            JG_SetAudioVolume(g_vol, g_muted);
            repaint();
        }
        return 0;
    }
    else if (msg == WM_DESTROY)
    {
        if (g_memBmp) DeleteObject(g_memBmp);
        if (g_memDC) DeleteDC(g_memDC);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int WinMainCRTStartup(void)
{
    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = WndProc;
    wc.lpszClassName = "JGWallpaperAudioCls";
    RegisterClassA(&wc);

    HWND hwnd = CreateWindowExA(0, "JGWallpaperAudioCls", "Wallpaper & Audio Studio",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, WIN_W, WIN_H, 0, 0, 0, 0);
    if (!hwnd) { ExitProcess(1); return 1; }
    ShowWindow(hwnd, 1);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageA(&msg, 0, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    ExitProcess(0);
    return 0;
}
