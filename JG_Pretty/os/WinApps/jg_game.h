/*
 * jg_game.h - JG OS 게임 공용 틀 (jgblocks.c, jgrobot.c)
 *
 * 포함하기 전에 VIEW_W, VIEW_H, GAME_TITLE을 정의하고
 * game_init(), game_key(vk), game_step(), game_draw()를 구현한다.
 *  - game_step()은 16ms마다 한 번 호출된다(고정 간격).
 *  - game_key()는 키를 새로 눌렀을 때만 호출된다(자동 반복 제외). 누름 상태는 g_held[vk].
 */
#ifndef JG_GAME_H
#define JG_GAME_H

typedef unsigned short     WORD;
typedef unsigned int       DWORD;
typedef unsigned int       UINT;
typedef unsigned long long WPARAM;
typedef long long          LPARAM;
typedef long long          LRESULT;
typedef void* HANDLE; typedef void* HWND; typedef void* HDC; typedef void* HINSTANCE;
typedef void* HICON; typedef void* HCURSOR; typedef void* HBRUSH;
typedef void* HMENU; typedef void* HGDIOBJ; typedef void* HBITMAP;

#ifndef DLLIMP
#define DLLIMP __declspec(dllimport)
#endif
#define WM_CREATE   0x0001
#define WM_DESTROY  0x0002
#define WM_PAINT    0x000F
#define WM_KEYDOWN  0x0100
#define WM_KEYUP    0x0101
#define WM_TIMER    0x0113
#define VK_RETURN   0x0D
#define VK_ESCAPE   0x1B
#define VK_LEFT     0x25
#define VK_UP       0x26
#define VK_RIGHT    0x27
#define VK_DOWN     0x28
#define SRCCOPY     0x00CC0020U
#define INVALID_HANDLE ((HANDLE)(long long)-1)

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
typedef struct {
    DWORD size; int width, height; WORD planes, bits;
    DWORD compression, sizeImage; int xppm, yppm; DWORD used, important, colors[1];
} BITMAPINFO;

DLLIMP WORD    RegisterClassA(const WNDCLASSA* wc);
DLLIMP HWND    CreateWindowExA(DWORD ex, const char* cls, const char* name, DWORD style,
                               int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, void* param);
DLLIMP int     ShowWindow(HWND hwnd, int cmd);
DLLIMP int     UpdateWindow(HWND hwnd);
DLLIMP int     GetMessageA(MSG* msg, HWND hwnd, UINT fMin, UINT fMax);
DLLIMP LRESULT DispatchMessageA(const MSG* msg);
DLLIMP LRESULT DefWindowProcA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
DLLIMP HDC     GetDC(HWND hwnd);
DLLIMP int     ReleaseDC(HWND hwnd, HDC hdc);
DLLIMP HDC     BeginPaint(HWND hwnd, PAINTSTRUCT* ps);
DLLIMP int     EndPaint(HWND hwnd, const PAINTSTRUCT* ps);
DLLIMP unsigned long long SetTimer(HWND hwnd, unsigned long long id, UINT ms, void* fn);
DLLIMP int     KillTimer(HWND hwnd, unsigned long long id);
DLLIMP void    PostQuitMessage(int code);
DLLIMP int     wsprintfA(char* out, const char* fmt, ...);
DLLIMP HDC     CreateCompatibleDC(HDC hdc);
DLLIMP HBITMAP CreateDIBSection(HDC hdc, const BITMAPINFO* bi, UINT usage, void** bits, HANDLE sec, DWORD off);
DLLIMP HGDIOBJ SelectObject(HDC hdc, HGDIOBJ obj);
DLLIMP int     DeleteObject(HGDIOBJ obj);
DLLIMP int     DeleteDC(HDC hdc);
DLLIMP int     BitBlt(HDC dst, int x, int y, int cx, int cy, HDC src, int x1, int y1, DWORD rop);
DLLIMP HBRUSH  CreateSolidBrush(DWORD col);
DLLIMP DWORD   SetTextColor(HDC hdc, DWORD col);
DLLIMP int     SetBkMode(HDC hdc, int mode);
DLLIMP int     TextOutA(HDC hdc, int x, int y, const char* s, int c);
DLLIMP int     GetTextExtentPoint32A(HDC hdc, const char* s, int c, POINT* size);
DLLIMP DWORD   GetTickCount(void);
DLLIMP void    ExitProcess(UINT code);
DLLIMP const char* GetCommandLineA(void);
DLLIMP HANDLE  CreateFileA(const char*, DWORD, DWORD, void*, DWORD, DWORD, HANDLE);
DLLIMP int     ReadFile(HANDLE, void*, DWORD, DWORD*, void*);
DLLIMP int     WriteFile(HANDLE, const void*, DWORD, DWORD*, void*);
DLLIMP int     CloseHandle(HANDLE);

static void game_init(void);
static void game_key(int vk);
static void game_step(void);
static void game_draw(void);

#define STEP_MS 16

static HDC           g_dc;
static HBITMAP       g_bmp;
static DWORD*        g_px;              /* VIEW_W x VIEW_H, 0x00RRGGBB, 위에서 아래로 */
static unsigned char g_held[256];
static DWORD         g_last;
static DWORD         g_seed = 1;
static char          g_scorePath[272];

/* ---- 도구 ---- */
static inline int random_to(int n)             /* 0 .. n-1 */
{
    g_seed = g_seed * 1664525U + 1013904223U;
    return (int)((g_seed >> 16) % (DWORD)n);
}

static void fill(int x, int y, int w, int h, DWORD rgb)
{
    int r = x + w, b = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (r > VIEW_W) r = VIEW_W;
    if (b > VIEW_H) b = VIEW_H;
    for (; y < b; ++y)
        for (int i = x; i < r; ++i) g_px[y * VIEW_W + i] = rgb;
}

static void shade(int x, int y, int w, int h)   /* 어둡게 덮기 */
{
    for (int j = y; j < y + h && j < VIEW_H; ++j)
        for (int i = x; i < x + w && i < VIEW_W; ++i)
            g_px[j * VIEW_W + i] = (g_px[j * VIEW_W + i] >> 2) & 0x3F3F3F;
}

static int text_len(const char* s) { int n = 0; while (s[n]) ++n; return n; }

static void text(int x, int y, const char* s, DWORD rgb)
{
    SetTextColor(g_dc, ((rgb >> 16) & 0xFF) | (rgb & 0xFF00) | ((rgb & 0xFF) << 16));
    TextOutA(g_dc, x, y, s, text_len(s));
}

static void text_center(int cx, int y, const char* s, DWORD rgb)
{
    POINT size = { 0, 0 };
    GetTextExtentPoint32A(g_dc, s, text_len(s), &size);
    text(cx - size.x / 2, y, s, rgb);
}

/* ---- 최고 점수: 실행 파일 폴더의 score.txt (커널 레지스트리는 재부팅하면 지워진다) ---- */
static void score_path(void)
{
    const char* cmd = GetCommandLineA();
    int n = 0, slash = -1;
    if (!cmd) return;
    int quoted = *cmd == '"';
    if (quoted) ++cmd;
    while (cmd[n] && n < 255 && cmd[n] != '"' && (quoted || cmd[n] != ' '))
    {
        g_scorePath[n] = cmd[n];
        if (cmd[n] == '/' || cmd[n] == '\\') slash = n;
        ++n;
    }
    if (n < 4 || g_scorePath[1] != ':' || slash < 2) { g_scorePath[0] = 0; return; }
    const char* name = "score.txt";
    for (n = 0; name[n]; ++n) g_scorePath[slash + 1 + n] = name[n];
    g_scorePath[slash + 1 + n] = 0;
}

static int score_load(void)
{
    char buf[16];
    DWORD got = 0;
    int v = 0;
    if (!g_scorePath[0]) return 0;
    HANDLE f = CreateFileA(g_scorePath, 0x80000000U, 1, 0, 3, 0, 0);
    if (f == INVALID_HANDLE) return 0;
    if (!ReadFile(f, buf, sizeof(buf), &got, 0)) got = 0;
    CloseHandle(f);
    for (DWORD i = 0; i < got && i < 9 && buf[i] >= '0' && buf[i] <= '9'; ++i) v = v * 10 + buf[i] - '0';
    return v;
}

static void score_save(int score)
{
    char buf[16];
    DWORD wrote = 0;
    if (!g_scorePath[0]) return;
    HANDLE f = CreateFileA(g_scorePath, 0x40000000U, 0, 0, 2, 0x80, 0);
    if (f == INVALID_HANDLE) return;
    int n = wsprintfA(buf, "%d\r\n", score);
    WriteFile(f, buf, (DWORD)n, &wrote, 0);
    CloseHandle(f);
}

/* ---- 창과 고정 간격 루프 ---- */
static void present(HDC target)
{
    game_draw();
    BitBlt(target, 2, 0, VIEW_W, VIEW_H, g_dc, 0, 0, SRCCOPY);
}

static LRESULT GameProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CREATE)
    {
        BITMAPINFO bi = { 0 };
        bi.size = 40; bi.width = VIEW_W; bi.height = -VIEW_H; bi.planes = 1; bi.bits = 32;
        g_dc = CreateCompatibleDC(0);
        g_bmp = CreateDIBSection(g_dc, &bi, 0, (void**)&g_px, 0, 0);
        if (!g_bmp || !g_px) ExitProcess(1);
        SelectObject(g_dc, g_bmp);
        SetBkMode(g_dc, 1);
        g_last = GetTickCount();
        g_seed = g_last | 1;
        score_path();
        game_init();
        SetTimer(hwnd, 1, STEP_MS, 0);
        return 0;
    }
    if (msg == WM_TIMER)
    {
        DWORD now = GetTickCount();
        int steps = 0;
        while (now - g_last >= STEP_MS && steps < 5) { game_step(); g_last += STEP_MS; ++steps; }
        if (now - g_last >= STEP_MS) g_last = now;      /* 너무 밀렸으면 따라잡지 않는다 */
        if (steps)
        {
            HDC dc = GetDC(hwnd);
            if (dc) { present(dc); ReleaseDC(hwnd, dc); }
        }
        return 0;
    }
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        present(BeginPaint(hwnd, &ps));
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_KEYDOWN)
    {
        int vk = (int)(wp & 0xFF);
        if (!g_held[vk]) { g_held[vk] = 1; game_key(vk); }
        return 0;
    }
    if (msg == WM_KEYUP) { g_held[wp & 0xFF] = 0; return 0; }
    if (msg == WM_DESTROY)
    {
        KillTimer(hwnd, 1);
        if (g_bmp) DeleteObject(g_bmp);
        if (g_dc) DeleteDC(g_dc);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    WNDCLASSA wc = { 0 };
    MSG msg;
    wc.lpfnWndProc = GameProc;
    wc.hbrBackground = CreateSolidBrush(0);
    wc.lpszClassName = "JGGame";
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowExA(0, "JGGame", GAME_TITLE, 0x10CF0000U, (int)0x80000000, (int)0x80000000,
                                VIEW_W + 4, VIEW_H + 30, 0, 0, 0, 0);
    if (!hwnd) ExitProcess(1);
    ShowWindow(hwnd, 1);
    UpdateWindow(hwnd);
    while (GetMessageA(&msg, 0, 0, 0) > 0) DispatchMessageA(&msg);
    ExitProcess(0);
}

#endif
