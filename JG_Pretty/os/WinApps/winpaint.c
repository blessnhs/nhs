/*
 * winpaint.c - Genuine Windows 64-bit PE32+ Paint (.exe)
 * Uses gdi32.dll offscreen CreateCompatibleDC + CreateCompatibleBitmap + BitBlt + mouse drawing!
 */
typedef unsigned short     WORD;
typedef unsigned int       DWORD;
typedef unsigned int       UINT;
typedef unsigned long long WPARAM;
typedef long long          LPARAM;
typedef long long          LRESULT;
typedef void* HWND; typedef void* HDC; typedef void* HINSTANCE;
typedef void* HICON; typedef void* HCURSOR; typedef void* HBRUSH;
typedef void* HMENU; typedef void* HGDIOBJ; typedef void* HBITMAP;

#define DLLIMP __declspec(dllimport)
#define RGB_W32(r,g,b) ((DWORD)((r) | ((g) << 8) | ((b) << 16)))
#define WM_CREATE 0x0001
#define WM_DESTROY 0x0002
#define WM_PAINT 0x000F
#define WM_COMMAND 0x0111
#define WM_MOUSEMOVE 0x0200
#define WM_LBUTTONDOWN 0x0201
#define WM_LBUTTONUP 0x0202
#define WS_OVERLAPPEDWINDOW 0x00CF0000U
#define WS_CHILD 0x40000000U
#define WS_VISIBLE 0x10000000U
#define CW_USEDEFAULT ((int)0x80000000)
#define SRCCOPY 0x00CC0020U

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
DLLIMP void    PostQuitMessage(int code);

DLLIMP HDC     CreateCompatibleDC(HDC hdc);
DLLIMP HBITMAP CreateCompatibleBitmap(HDC hdc, int cx, int cy);
DLLIMP HGDIOBJ SelectObject(HDC hdc, HGDIOBJ obj);
DLLIMP int     DeleteObject(HGDIOBJ obj);
DLLIMP int     DeleteDC(HDC hdc);
DLLIMP int     BitBlt(HDC dst, int x, int y, int cx, int cy, HDC src, int x1, int y1, DWORD rop);
DLLIMP HBRUSH  CreateSolidBrush(DWORD col);
DLLIMP HGDIOBJ CreatePen(int style, int width, DWORD col);
DLLIMP int     MoveToEx(HDC hdc, int x, int y, POINT* prev);
DLLIMP int     LineTo(HDC hdc, int x, int y);
DLLIMP int     Ellipse(HDC hdc, int l, int t, int r, int b);
DLLIMP int     Rectangle(HDC hdc, int l, int t, int r, int b);
DLLIMP void    ExitProcess(UINT code);

#define CANVAS_X 12
#define CANVAS_Y 46
#define CANVAS_W 540
#define CANVAS_H 340

static HDC     g_memDC = 0;
static HBITMAP g_memBmp = 0;
static DWORD   g_color = RGB_W32(220, 38, 38);
static int     g_brushW = 4;
static int     g_drawing = 0;
static int     g_lastX = 0, g_lastY = 0;

static void clear_canvas(void)
{
    RECT rc = { 0, 0, CANVAS_W, CANVAS_H };
    HBRUSH hW = CreateSolidBrush(RGB_W32(255, 255, 255));
    FillRect(g_memDC, &rc, hW);
    DeleteObject(hW);
    /* Draw a welcoming sample mini artwork on startup */
    HGDIOBJ p = CreatePen(0, 3, RGB_W32(37, 99, 235));
    SelectObject(g_memDC, p);
    HBRUSH b = CreateSolidBrush(RGB_W32(219, 234, 254));
    SelectObject(g_memDC, b);
    Ellipse(g_memDC, 40, 40, 140, 140);
    DeleteObject(p); DeleteObject(b);

    HGDIOBJ p2 = CreatePen(0, 3, RGB_W32(22, 163, 74));
    SelectObject(g_memDC, p2);
    HBRUSH b2 = CreateSolidBrush(RGB_W32(220, 252, 231));
    SelectObject(g_memDC, b2);
    Rectangle(g_memDC, 180, 50, 340, 140);
    DeleteObject(p2); DeleteObject(b2);
}

static LRESULT PaintWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CREATE)
    {
        g_memDC = CreateCompatibleDC(0);
        g_memBmp = CreateCompatibleBitmap(0, CANVAS_W, CANVAS_H);
        SelectObject(g_memDC, g_memBmp);
        clear_canvas();

        CreateWindowExA(0, "BUTTON", "Black",  WS_CHILD|WS_VISIBLE,  12, 8, 56, 28, hwnd, (HMENU)101, 0, 0);
        CreateWindowExA(0, "BUTTON", "Red",    WS_CHILD|WS_VISIBLE,  74, 8, 50, 28, hwnd, (HMENU)102, 0, 0);
        CreateWindowExA(0, "BUTTON", "Blue",   WS_CHILD|WS_VISIBLE, 130, 8, 54, 28, hwnd, (HMENU)103, 0, 0);
        CreateWindowExA(0, "BUTTON", "Green",  WS_CHILD|WS_VISIBLE, 190, 8, 58, 28, hwnd, (HMENU)104, 0, 0);
        CreateWindowExA(0, "BUTTON", "Orange", WS_CHILD|WS_VISIBLE, 254, 8, 64, 28, hwnd, (HMENU)105, 0, 0);
        CreateWindowExA(0, "BUTTON", "Thin",   WS_CHILD|WS_VISIBLE, 336, 8, 52, 28, hwnd, (HMENU)201, 0, 0);
        CreateWindowExA(0, "BUTTON", "Bold",   WS_CHILD|WS_VISIBLE, 394, 8, 52, 28, hwnd, (HMENU)202, 0, 0);
        CreateWindowExA(0, "BUTTON", "Clear",  WS_CHILD|WS_VISIBLE, 464, 8, 66, 28, hwnd, (HMENU)300, 0, 0);
        return 0;
    }
    else if (msg == WM_COMMAND)
    {
        int id = (int)(wp & 0xFFFF);
        if (id == 101) g_color = RGB_W32(15, 23, 42);
        else if (id == 102) g_color = RGB_W32(220, 38, 38);
        else if (id == 103) g_color = RGB_W32(37, 99, 235);
        else if (id == 104) g_color = RGB_W32(22, 163, 74);
        else if (id == 105) g_color = RGB_W32(249, 115, 22);
        else if (id == 201) g_brushW = 2;
        else if (id == 202) g_brushW = 6;
        else if (id == 300) { clear_canvas(); InvalidateRect(hwnd, 0, 0); UpdateWindow(hwnd); }
        return 0;
    }
    else if (msg == WM_LBUTTONDOWN)
    {
        int mx = (int)(lp & 0xFFFF) - CANVAS_X;
        int my = (int)((lp >> 16) & 0xFFFF) - CANVAS_Y;
        if (mx >= 0 && mx < CANVAS_W && my >= 0 && my < CANVAS_H)
        {
            g_drawing = 1; g_lastX = mx; g_lastY = my;
            HGDIOBJ pen = CreatePen(0, g_brushW, g_color);
            SelectObject(g_memDC, pen);
            MoveToEx(g_memDC, mx, my, 0);
            LineTo(g_memDC, mx, my);
            DeleteObject(pen);
            InvalidateRect(hwnd, 0, 0);
            UpdateWindow(hwnd);
        }
        return 0;
    }
    else if (msg == WM_MOUSEMOVE && g_drawing)
    {
        int mx = (int)(lp & 0xFFFF) - CANVAS_X;
        int my = (int)((lp >> 16) & 0xFFFF) - CANVAS_Y;
        if (mx >= 0 && mx < CANVAS_W && my >= 0 && my < CANVAS_H)
        {
            HGDIOBJ pen = CreatePen(0, g_brushW, g_color);
            SelectObject(g_memDC, pen);
            MoveToEx(g_memDC, g_lastX, g_lastY, 0);
            LineTo(g_memDC, mx, my);
            DeleteObject(pen);
            g_lastX = mx; g_lastY = my;
            InvalidateRect(hwnd, 0, 0);
            UpdateWindow(hwnd);
        }
        return 0;
    }
    else if (msg == WM_LBUTTONUP)
    {
        g_drawing = 0;
        return 0;
    }
    else if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        BitBlt(hdc, CANVAS_X, CANVAS_Y, CANVAS_W, CANVAS_H, g_memDC, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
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
    unsigned char* p = (unsigned char*)&wc; int i;
    for (i = 0; i < (int)sizeof(wc); i++) p[i] = 0;
    wc.lpfnWndProc = PaintWndProc;
    wc.hbrBackground = CreateSolidBrush(RGB_W32(228, 234, 244));
    wc.lpszClassName = "JGWinPaintClass";
    RegisterClassA(&wc);

    HWND hwnd = CreateWindowExA(0, "JGWinPaintClass", "WinPaint.exe - Windows Paint (PE64 GDI)",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, 570, 424, 0, 0, 0, 0);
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
