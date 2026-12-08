/*
 * winsnake.c - Genuine Windows 64-bit PE32+ Snake Arcade Game (.exe)
 * Uses SetTimer + offscreen double-buffered CreateCompatibleDC/BitBlt + WM_KEYDOWN + advapi32 Registry!
 */
typedef unsigned short     WORD;
typedef unsigned int       DWORD;
typedef unsigned int       UINT;
typedef unsigned long long WPARAM;
typedef long long          LPARAM;
typedef long long          LRESULT;
typedef void* HWND; typedef void* HDC; typedef void* HINSTANCE;
typedef void* HICON; typedef void* HCURSOR; typedef void* HBRUSH;
typedef void* HMENU; typedef void* HGDIOBJ; typedef void* HBITMAP; typedef void* HKEY;

#define DLLIMP __declspec(dllimport)
#define RGB_W32(r,g,b) ((DWORD)((r) | ((g) << 8) | ((b) << 16)))
#define WM_CREATE 0x0001
#define WM_DESTROY 0x0002
#define WM_PAINT 0x000F
#define WM_KEYDOWN 0x0100
#define WM_COMMAND 0x0111
#define WM_TIMER 0x0113
#define VK_LEFT 0x25
#define VK_UP 0x26
#define VK_RIGHT 0x27
#define VK_DOWN 0x28
#define WS_OVERLAPPEDWINDOW 0x00CF0000U
#define WS_CHILD 0x40000000U
#define WS_VISIBLE 0x10000000U
#define CW_USEDEFAULT ((int)0x80000000)
#define SRCCOPY 0x00CC0020U
#define TRANSPARENT 1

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
    HDC hdc; int fErase; RECT rcPaint; int fRestore; int fIncUpdate; unsigned char rgbReserved[32];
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
DLLIMP unsigned long long SetTimer(HWND hwnd, unsigned long long id, UINT ms, void* fn);
DLLIMP void    PostQuitMessage(int code);
DLLIMP int     wsprintfA(char* out, const char* fmt, ...);

DLLIMP HDC     CreateCompatibleDC(HDC hdc);
DLLIMP HBITMAP CreateCompatibleBitmap(HDC hdc, int cx, int cy);
DLLIMP HGDIOBJ SelectObject(HDC hdc, HGDIOBJ obj);
DLLIMP int     DeleteObject(HGDIOBJ obj);
DLLIMP int     DeleteDC(HDC hdc);
DLLIMP int     BitBlt(HDC dst, int x, int y, int cx, int cy, HDC src, int x1, int y1, DWORD rop);
DLLIMP HBRUSH  CreateSolidBrush(DWORD col);
DLLIMP DWORD   SetTextColor(HDC hdc, DWORD col);
DLLIMP int     SetBkMode(HDC hdc, int mode);
DLLIMP int     TextOutA(HDC hdc, int x, int y, const char* s, int c);
DLLIMP DWORD   GetTickCount(void);
DLLIMP void    ExitProcess(UINT code);
DLLIMP void    srand(unsigned int s);
DLLIMP int     rand(void);
DLLIMP int     RegCreateKeyExA(HKEY hk, const char* sub, DWORD rsv, char* cls, DWORD opt, DWORD sam, void* sec, HKEY* out, DWORD* disp);
DLLIMP int     RegSetValueExA(HKEY hk, const char* name, DWORD rsv, DWORD type, const unsigned char* data, DWORD cb);
DLLIMP int     RegQueryValueExA(HKEY hk, const char* name, DWORD* rsv, DWORD* type, unsigned char* data, DWORD* cb);
DLLIMP int     RegCloseKey(HKEY hk);

#define GRID_W 24
#define GRID_H 18
#define CELL   18
#define BOARD_W (GRID_W * CELL)
#define BOARD_H (GRID_H * CELL)

static HDC g_dc = 0;
static HBITMAP g_bmp = 0;
static int g_sx[512], g_sy[512], g_len = 5;
static int g_dx = 1, g_dy = 0;
static int g_fx = 15, g_fy = 9;
static int g_score = 0, g_best = 0, g_gameOver = 0;

static void spawn_food(void)
{
    g_fx = 1 + (rand() % (GRID_W - 2));
    g_fy = 1 + (rand() % (GRID_H - 2));
}

static void reset_game(void)
{
    g_len = 5; g_dx = 1; g_dy = 0; g_score = 0; g_gameOver = 0;
    int i;
    for (i = 0; i < g_len; i++) { g_sx[i] = 8 - i; g_sy[i] = 9; }
    spawn_food();
}

static void save_best(void)
{
    HKEY hk = 0;
    if (RegCreateKeyExA(0, "Software\\JGOS\\WinSnake", 0, 0, 0, 0, 0, &hk, 0) == 0)
    {
        RegSetValueExA(hk, "HighScore", 0, 4, (const unsigned char*)&g_best, sizeof(g_best));
        RegCloseKey(hk);
    }
}

static void load_best(void)
{
    HKEY hk = 0;
    if (RegCreateKeyExA(0, "Software\\JGOS\\WinSnake", 0, 0, 0, 0, 0, &hk, 0) == 0)
    {
        DWORD sz = sizeof(g_best);
        RegQueryValueExA(hk, "HighScore", 0, 0, (unsigned char*)&g_best, &sz);
        RegCloseKey(hk);
    }
}

static void render_board(void)
{
    RECT full = { 0, 0, BOARD_W, BOARD_H };
    HBRUSH hBg = CreateSolidBrush(RGB_W32(15, 23, 42));
    FillRect(g_dc, &full, hBg);
    DeleteObject(hBg);

    /* Food */
    RECT fr = { g_fx * CELL + 2, g_fy * CELL + 2, (g_fx + 1) * CELL - 2, (g_fy + 1) * CELL - 2 };
    HBRUSH hFood = CreateSolidBrush(RGB_W32(244, 63, 94));
    FillRect(g_dc, &fr, hFood);
    DeleteObject(hFood);

    /* Snake */
    HBRUSH hHead = CreateSolidBrush(RGB_W32(52, 211, 153));
    HBRUSH hBody = CreateSolidBrush(RGB_W32(16, 185, 129));
    int i;
    for (i = 0; i < g_len; i++)
    {
        RECT sr = { g_sx[i] * CELL + 1, g_sy[i] * CELL + 1, (g_sx[i] + 1) * CELL - 1, (g_sy[i] + 1) * CELL - 1 };
        FillRect(g_dc, &sr, (i == 0) ? hHead : hBody);
    }
    DeleteObject(hHead);
    DeleteObject(hBody);

    /* HUD */
    char hud[64];
    wsprintfA(hud, "Score: %d  |  Best: %d  (Arrows/WASD)", g_score, g_best);
    int hlen = 0; while (hud[hlen]) hlen++;
    SetBkMode(g_dc, TRANSPARENT);
    SetTextColor(g_dc, RGB_W32(226, 232, 240));
    TextOutA(g_dc, 8, 6, hud, hlen);

    if (g_gameOver)
    {
        const char* go = "GAME OVER - Click [Restart]!";
        int gl = 0; while (go[gl]) gl++;
        SetTextColor(g_dc, RGB_W32(251, 191, 36));
        TextOutA(g_dc, 100, BOARD_H / 2 - 8, go, gl);
    }
}

static LRESULT SnakeWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CREATE)
    {
        srand(GetTickCount());
        load_best();
        reset_game();
        g_dc = CreateCompatibleDC(0);
        g_bmp = CreateCompatibleBitmap(0, BOARD_W, BOARD_H);
        SelectObject(g_dc, g_bmp);
        CreateWindowExA(0, "BUTTON", "Restart", WS_CHILD|WS_VISIBLE, 12, BOARD_H + 16, 90, 26, hwnd, (HMENU)101, 0, 0);
        SetTimer(hwnd, 1, 95, 0);
        return 0;
    }
    else if (msg == WM_COMMAND)
    {
        if ((wp & 0xFFFF) == 101) { reset_game(); InvalidateRect(hwnd, 0, 0); UpdateWindow(hwnd); }
        return 0;
    }
    else if (msg == WM_KEYDOWN)
    {
        if ((wp == VK_UP || wp == 'W') && g_dy == 0) { g_dx = 0; g_dy = -1; }
        else if ((wp == VK_DOWN || wp == 'S') && g_dy == 0) { g_dx = 0; g_dy = 1; }
        else if ((wp == VK_LEFT || wp == 'A') && g_dx == 0) { g_dx = -1; g_dy = 0; }
        else if ((wp == VK_RIGHT || wp == 'D') && g_dx == 0) { g_dx = 1; g_dy = 0; }
        return 0;
    }
    else if (msg == WM_TIMER)
    {
        if (!g_gameOver)
        {
            int nx = g_sx[0] + g_dx, ny = g_sy[0] + g_dy;
            if (nx < 0 || nx >= GRID_W || ny < 0 || ny >= GRID_H)
            {
                g_gameOver = 1;
            }
            else
            {
                int i;
                for (i = 0; i < g_len; i++) if (g_sx[i] == nx && g_sy[i] == ny) g_gameOver = 1;
                if (!g_gameOver)
                {
                    if (nx == g_fx && ny == g_fy)
                    {
                        if (g_len < 500) g_len++;
                        g_score += 10;
                        if (g_score > g_best) { g_best = g_score; save_best(); }
                        spawn_food();
                    }
                    for (i = g_len - 1; i > 0; i--) { g_sx[i] = g_sx[i - 1]; g_sy[i] = g_sy[i - 1]; }
                    g_sx[0] = nx; g_sy[0] = ny;
                }
            }
            InvalidateRect(hwnd, 0, 0);
            UpdateWindow(hwnd);
        }
        return 0;
    }
    else if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        render_board();
        BitBlt(hdc, 12, 10, BOARD_W, BOARD_H, g_dc, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    else if (msg == WM_DESTROY)
    {
        if (g_bmp) DeleteObject(g_bmp);
        if (g_dc) DeleteDC(g_dc);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    WNDCLASSA wc;
    unsigned char* p = (unsigned char*)&wc; int i;
    for (i = 0; i < (int)sizeof(wc); i++) p[i] = 0;
    wc.lpfnWndProc = SnakeWndProc;
    wc.hbrBackground = CreateSolidBrush(RGB_W32(30, 41, 59));
    wc.lpszClassName = "JGWinSnakeClass";
    RegisterClassA(&wc);

    HWND hwnd = CreateWindowExA(0, "JGWinSnakeClass", "WinSnake.exe - Windows Game (PE64)",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, BOARD_W + 28, BOARD_H + 74, 0, 0, 0, 0);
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
