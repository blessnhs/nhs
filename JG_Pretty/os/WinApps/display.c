/*
 * display.c - JG OS Display Resolution & Scaling Manager (Standalone Win64 PE .exe)
 *
 * Launched from the Desktop "Display" quick-launch card (WinApps/display.exe).
 * Uses minimal kernel bridge JG_GetDisplayInfo() & JG_SetDisplayResolution().
 */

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
#define WS_OVERLAPPEDWINDOW 0x00CF0000U
#define WS_VISIBLE          0x10000000U
#define CW_USEDEFAULT       ((int)0x80000000)
#define SRCCOPY             0x00CC0020U
#define TRANSPARENT         1
#define VK_RETURN           0x0D
#define VK_ESCAPE           0x1B
#define VK_UP               0x26
#define VK_DOWN             0x28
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

DLLIMP int     JG_GetDisplayInfo(int* outCurW, int* outCurH, int* outPhysW, int* outPhysH, int* outBpp);
DLLIMP int     JG_SetDisplayResolution(int width, int height);
DLLIMP void    ExitProcess(UINT code);

DLLIMP void*   memset(void* d, int v, size_t n);
DLLIMP size_t  strlen(const char* s);
DLLIMP int     snprintf(char* buf, size_t cap, const char* fmt, ...);

#define WIN_W    580
#define WIN_H    440
#define CLI_W    576
#define CLI_H    410
#define CHAR_W   8
#define CHAR_H   16

typedef struct {
    int         w, h;
    const char* tag;
    const char* desc;
} RES_PRESET;

#define PRESET_COUNT 8
static RES_PRESET g_presets[PRESET_COUNT] = {
    {    0,    0, "Native (Monitor)", "Hardware UEFI GOP 1:1" },
    {  800,  600, "SVGA (Large UI)",  "4:3 Crisp & Large" },
    { 1024,  768, "XGA Classic",      "4:3 Balanced Desktop" },
    { 1280,  720, "HD 720p",          "16:9 Widescreen HD" },
    { 1280,  800, "WXGA",             "16:10 Laptop Standard" },
    { 1440,  900, "WXGA+",            "16:10 Wide Workspace" },
    { 1600,  900, "HD+",              "16:9 High Density" },
    { 1920, 1080, "Full HD 1080p",    "16:9 Maximum Workspace" }
};

static HWND    g_hwnd = 0;
static HDC     g_memDC = 0;
static HBITMAP g_memBmp = 0;

static int  g_curW = 1280, g_curH = 1024;
static int  g_physW = 1280, g_physH = 1024, g_bpp = 32;
static int  g_sel = 0;
static char g_status[120] = "Select a resolution preset and click [Apply Resolution]";

static RECT g_rcCard[PRESET_COUNT];
static RECT g_rcApply, g_rcNative, g_rcClose;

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
    if (!s || !s[0]) return;
    int len = (int)strlen(s);
    if (len > maxC) len = maxC;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, col);
    TextOutA(dc, x, y, s, len);
}

static void draw_btn(HDC dc, const RECT* r, const char* lbl, DWORD bg, DWORD fg, DWORD bdr)
{
    int x1 = r->left, y1 = r->top, x2 = r->right, y2 = r->bottom;
    fill_box(dc, x1 + 1, y1, x2 - 1, y2, bg);
    fill_box(dc, x1, y1 + 1, x2, y2 - 1, bg);
    draw_border(dc, x1, y1, x2, y2, bdr);
    if (x2 - x1 > 6 && y2 - y1 > 4)
    {
        HGDIOBJ pen = CreatePen(0, 1, RGB_W32(104, 146, 206));
        SelectObject(dc, pen);
        MoveToEx(dc, x1 + 2, y1 + 1, 0); LineTo(dc, x2 - 2, y1 + 1);
        DeleteObject(pen);
    }
    int len = (int)strlen(lbl);
    int tx = r->left + ((r->right - r->left) - len * CHAR_W) / 2;
    int ty = r->top + ((r->bottom - r->top) - CHAR_H) / 2;
    draw_str(dc, tx, ty, lbl, 40, fg);
}

static void refresh_display_info(void)
{
    JG_GetDisplayInfo(&g_curW, &g_curH, &g_physW, &g_physH, &g_bpp);
    if (g_physW <= 0) g_physW = g_curW;
    if (g_physH <= 0) g_physH = g_curH;
    g_presets[0].w = g_physW;
    g_presets[0].h = g_physH;
    g_sel = 0;
    for (int i = 0; i < PRESET_COUNT; i++)
    {
        if (g_presets[i].w == g_curW && g_presets[i].h == g_curH) { g_sel = i; break; }
    }
}

static void apply_selected_resolution(void)
{
    int tw = g_presets[g_sel].w;
    int th = g_presets[g_sel].h;
    if (tw <= 0 || th <= 0) return;
    if (JG_SetDisplayResolution(tw, th))
    {
        refresh_display_info();
        snprintf(g_status, sizeof(g_status), "Applied %dx%d %d-bit (%s)",
                 g_curW, g_curH, g_bpp,
                 (g_curW == g_physW && g_curH == g_physH) ? "Native 1:1" : "Scaled GOP");
    }
    else
    {
        snprintf(g_status, sizeof(g_status), "Failed switching to %dx%d", tw, th);
    }
}

static void compose_ui(void)
{
    HDC dc = g_memDC;
    if (!dc) return;

    DWORD bgMain = RGB_W32(15, 23, 42);
    DWORD bgCard = RGB_W32(26, 38, 62);
    DWORD bgSel  = RGB_W32(30, 64, 118);
    DWORD bdr    = RGB_W32(62, 90, 134);
    DWORD accent = RGB_W32(56, 189, 248);
    DWORD green  = RGB_W32(74, 222, 128);
    DWORD txtW   = RGB_W32(242, 248, 255);
    DWORD txtM   = RGB_W32(154, 178, 208);

    fill_box(dc, 0, 0, CLI_W, CLI_H, bgMain);

    /* Header Banner */
    fill_box(dc, 12, 10, CLI_W - 12, 74, RGB_W32(22, 36, 64));
    draw_border(dc, 12, 10, CLI_W - 12, 74, accent);
    draw_str(dc, 24, 18, "JG OS Display Resolution & Scaling Settings", 60, accent);
    char info1[96], info2[96];
    snprintf(info1, sizeof(info1), "Active : %dx%d  (%s)", g_curW, g_curH,
             (g_curW == g_physW && g_curH == g_physH) ? "Native 1:1 Fast-Path" : "Scaled UEFI GOP");
    snprintf(info2, sizeof(info2), "Monitor: %dx%d %d-bit TrueColor (UEFI GOP)", g_physW, g_physH, g_bpp);
    draw_str(dc, 24, 38, info1, 64, green);
    draw_str(dc, 24, 54, info2, 64, txtM);

    /* 2x4 Resolution Preset Grid */
    int cardW = 268, cardH = 56, gapX = 16, gapY = 10;
    int startX = 12, startY = 86;
    for (int i = 0; i < PRESET_COUNT; i++)
    {
        int col = i & 1;
        int row = i >> 1;
        int x1 = startX + col * (cardW + gapX);
        int y1 = startY + row * (cardH + gapY);
        int x2 = x1 + cardW;
        int y2 = y1 + cardH;
        set_rc(&g_rcCard[i], x1, y1, x2, y2);

        int isCur = (g_presets[i].w == g_curW && g_presets[i].h == g_curH);
        int isSel = (i == g_sel);
        fill_box(dc, x1, y1, x2, y2, isSel ? bgSel : bgCard);
        draw_border(dc, x1, y1, x2, y2, isSel ? accent : (isCur ? green : bdr));
        if (isSel) fill_box(dc, x1 + 1, y1 + 1, x1 + 5, y2 - 1, accent);

        char title[48];
        snprintf(title, sizeof(title), "%d x %d%s", g_presets[i].w, g_presets[i].h, isCur ? "  [ACTIVE]" : "");
        draw_str(dc, x1 + 12, y1 + 7, title, 32, isCur ? green : txtW);
        draw_str(dc, x1 + 12, y1 + 24, g_presets[i].tag, 32, accent);
        draw_str(dc, x1 + 12, y1 + 39, g_presets[i].desc, 32, txtM);
    }

    /* Action Buttons */
    int btnY1 = CLI_H - 64, btnY2 = CLI_H - 34;
    set_rc(&g_rcApply,  12,        btnY1, 200,        btnY2);
    set_rc(&g_rcNative, 212,       btnY1, 384,        btnY2);
    set_rc(&g_rcClose,  CLI_W-120, btnY1, CLI_W - 12, btnY2);

    draw_btn(dc, &g_rcApply,  "Apply Resolution", RGB_W32(22, 163, 74),  txtW, green);
    draw_btn(dc, &g_rcNative, "Restore Native",   RGB_W32(34, 118, 214), txtW, accent);
    draw_btn(dc, &g_rcClose,  "Close",            bgCard,                txtW, bdr);

    /* Status Bar */
    fill_box(dc, 0, CLI_H - 24, CLI_W, CLI_H, RGB_W32(18, 28, 48));
    draw_str(dc, 12, CLI_H - 20, g_status, 68, txtM);
}

static void repaint(void)
{
    compose_ui();
    InvalidateRect(g_hwnd, 0, 0);
    UpdateWindow(g_hwnd);
}

static LRESULT DisplayWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CREATE)
    {
        g_hwnd = hwnd;
        g_memDC = CreateCompatibleDC(0);
        g_memBmp = CreateCompatibleBitmap(0, CLI_W, CLI_H);
        SelectObject(g_memDC, g_memBmp);
        refresh_display_info();
        compose_ui();
        return 0;
    }
    else if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps; HDC hdc = BeginPaint(hwnd, &ps);
        BitBlt(hdc, 0, 0, CLI_W, CLI_H, g_memDC, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    else if (msg == WM_LBUTTONDOWN)
    {
        int mx = (int)(lp & 0xFFFF), my = (int)((lp >> 16) & 0xFFFF);
        for (int i = 0; i < PRESET_COUNT; i++)
        {
            if (pt_in(&g_rcCard[i], mx, my))
            {
                if (g_sel == i) apply_selected_resolution();
                else
                {
                    g_sel = i;
                    snprintf(g_status, sizeof(g_status), "Selected %dx%d (%s) - click again or press [Apply]",
                             g_presets[i].w, g_presets[i].h, g_presets[i].tag);
                }
                repaint();
                return 0;
            }
        }
        if (pt_in(&g_rcApply, mx, my))  { apply_selected_resolution(); repaint(); return 0; }
        if (pt_in(&g_rcNative, mx, my)) { g_sel = 0; apply_selected_resolution(); repaint(); return 0; }
        if (pt_in(&g_rcClose, mx, my))  { DestroyWindow(hwnd); return 0; }
        return 0;
    }
    else if (msg == WM_KEYDOWN)
    {
        int vk = (int)(wp & 0xFF);
        if (vk == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        if (vk == VK_RETURN) { apply_selected_resolution(); repaint(); return 0; }
        if (vk == VK_UP && g_sel >= 2)    { g_sel -= 2; repaint(); return 0; }
        if (vk == VK_DOWN && g_sel + 2 < PRESET_COUNT) { g_sel += 2; repaint(); return 0; }
        if (vk == VK_LEFT && (g_sel & 1)) { g_sel -= 1; repaint(); return 0; }
        if (vk == VK_RIGHT && !(g_sel & 1) && g_sel + 1 < PRESET_COUNT) { g_sel += 1; repaint(); return 0; }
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

void WinMainCRTStartup(void)
{
    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = DisplayWndProc;
    wc.hbrBackground = CreateSolidBrush(RGB_W32(15, 23, 42));
    wc.lpszClassName = "JGDisplaySettingsApp";
    RegisterClassA(&wc);

    HWND hwnd = CreateWindowExA(0, "JGDisplaySettingsApp", "JG OS Display Resolution",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, WIN_W, WIN_H, 0, 0, 0, 0);
    ShowWindow(hwnd, 1);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageA(&msg, 0, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    ExitProcess(0);
}
