/*
 * wincalc.c - Genuine Windows 64-bit PE32+ GUI Calculator (.exe)
 * Uses user32.dll + gdi32.dll + kernel32.dll — runs on JG OS AND Windows 10/11!
 */
typedef unsigned short     WORD;
typedef unsigned int       DWORD;
typedef unsigned int       UINT;
typedef unsigned long long WPARAM;
typedef long long          LPARAM;
typedef long long          LRESULT;
typedef void*              HWND;
typedef void*              HDC;
typedef void*              HINSTANCE;
typedef void*              HICON;
typedef void*              HCURSOR;
typedef void*              HBRUSH;
typedef void*              HMENU;
typedef void*              HGDIOBJ;

#define DLLIMP __declspec(dllimport)
#define RGB_W32(r,g,b) ((DWORD)((r) | ((g) << 8) | ((b) << 16)))

#define WM_CREATE      0x0001
#define WM_DESTROY     0x0002
#define WM_PAINT       0x000F
#define WM_COMMAND     0x0111
#define WS_OVERLAPPEDWINDOW 0x00CF0000U
#define WS_CHILD       0x40000000U
#define WS_VISIBLE     0x10000000U
#define BS_PUSHBUTTON  0x00000000U
#define CW_USEDEFAULT  ((int)0x80000000)
#define MB_OK          0x00000000U
#define TRANSPARENT    1
#define DT_RIGHT       0x0002
#define DT_VCENTER     0x0004
#define DT_SINGLELINE  0x0020

typedef struct { int left, top, right, bottom; } RECT;
typedef struct { int x, y; } POINT;
typedef struct {
    HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt;
} MSG;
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
DLLIMP int     FillRect(HDC hdc, const RECT* rc, HBRUSH hbr);
DLLIMP int     DrawTextA(HDC hdc, const char* str, int len, RECT* rc, UINT fmt);
DLLIMP int     InvalidateRect(HWND hwnd, const RECT* rc, int erase);
DLLIMP int     MessageBoxA(HWND hwnd, const char* text, const char* cap, UINT type);
DLLIMP void    PostQuitMessage(int code);
DLLIMP int     wsprintfA(char* out, const char* fmt, ...);

DLLIMP HBRUSH  CreateSolidBrush(DWORD color);
DLLIMP int     DeleteObject(HGDIOBJ obj);
DLLIMP DWORD   SetTextColor(HDC hdc, DWORD color);
DLLIMP int     SetBkMode(HDC hdc, int mode);
DLLIMP int     TextOutA(HDC hdc, int x, int y, const char* s, int c);

DLLIMP void    ExitProcess(UINT code);

static long long g_acc = 0;
static long long g_cur = 0;
static char      g_op  = 0;
static int       g_newEntry = 1;
static char      g_disp[64] = "0";
static char      g_expr[64] = "Win32 PE64 Calculator";

static void update_display(HWND hwnd)
{
    wsprintfA(g_disp, "%d", (int)g_cur);
    InvalidateRect(hwnd, 0, 1);
    UpdateWindow(hwnd);
}

static void apply_op(void)
{
    if (g_op == '+') g_acc += g_cur;
    else if (g_op == '-') g_acc -= g_cur;
    else if (g_op == '*') g_acc *= g_cur;
    else if (g_op == '/') g_acc = (g_cur != 0) ? (g_acc / g_cur) : 0;
    else g_acc = g_cur;
    g_cur = g_acc;
}

static LRESULT CalcWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CREATE)
    {
        const char* labels[16] = {
            "7","8","9","/",
            "4","5","6","*",
            "1","2","3","-",
            "C","0","=","+"
        };
        int ids[16] = {
            107,108,109,204,
            104,105,106,203,
            101,102,103,202,
            301,100,302,201
        };
        int r, c;
        for (r = 0; r < 4; r++)
        {
            for (c = 0; c < 4; c++)
            {
                int idx = r * 4 + c;
                CreateWindowExA(0, "BUTTON", labels[idx], WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                16 + c * 68, 92 + r * 46, 60, 38,
                                hwnd, (HMENU)(unsigned long long)ids[idx], 0, 0);
            }
        }
        CreateWindowExA(0, "BUTTON", "About Win32...", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                        16, 282, 264, 32, hwnd, (HMENU)400, 0, 0);
        return 0;
    }
    else if (msg == WM_COMMAND)
    {
        int id = (int)(wp & 0xFFFF);
        if (id >= 100 && id <= 109)
        {
            int d = id - 100;
            if (g_newEntry) { g_cur = d; g_newEntry = 0; }
            else { g_cur = g_cur * 10 + d; }
            update_display(hwnd);
        }
        else if (id >= 201 && id <= 204)
        {
            const char ops[4] = { '+', '-', '*', '/' };
            if (!g_newEntry && g_op != 0) apply_op();
            else g_acc = g_cur;
            g_op = ops[id - 201];
            wsprintfA(g_expr, "%d %c", (int)g_acc, g_op);
            g_newEntry = 1;
            update_display(hwnd);
        }
        else if (id == 302) /* '=' */
        {
            long long rhs = g_cur;
            if (g_op != 0)
            {
                wsprintfA(g_expr, "%d %c %d =", (int)g_acc, g_op, (int)rhs);
                apply_op();
                g_op = 0;
            }
            g_newEntry = 1;
            update_display(hwnd);
        }
        else if (id == 301) /* 'C' */
        {
            g_acc = 0; g_cur = 0; g_op = 0; g_newEntry = 1;
            wsprintfA(g_expr, "Cleared");
            update_display(hwnd);
        }
        else if (id == 400) /* About */
        {
            MessageBoxA(hwnd,
                        "Win32 PE64 Calculator (.exe)\nRunning natively on JG OS\nvia user32.dll + gdi32.dll!",
                        "About WinCalc.exe", MB_OK);
        }
        return 0;
    }
    else if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);

        /* Display panel */
        RECT dispBg = { 16, 14, 280, 78 };
        HBRUSH hDark = CreateSolidBrush(RGB_W32(22, 28, 40));
        FillRect(hdc, &dispBg, hDark);
        DeleteObject(hDark);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB_W32(140, 180, 220));
        int elen = 0; while (g_expr[elen]) elen++;
        TextOutA(hdc, 24, 22, g_expr, elen);

        RECT numRc = { 24, 44, 270, 72 };
        SetTextColor(hdc, RGB_W32(255, 255, 255));
        DrawTextA(hdc, g_disp, -1, &numRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

        EndPaint(hwnd, &ps);
        return 0;
    }
    else if (msg == WM_DESTROY)
    {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    WNDCLASSA wc;
    unsigned char* p = (unsigned char*)&wc;
    int i;
    for (i = 0; i < (int)sizeof(wc); i++) p[i] = 0;

    wc.lpfnWndProc   = CalcWndProc;
    wc.hbrBackground = CreateSolidBrush(RGB_W32(240, 244, 248));
    wc.lpszClassName = "JGWinCalcClass";
    RegisterClassA(&wc);

    HWND hwnd = CreateWindowExA(0, "JGWinCalcClass", "WinCalc.exe (Windows PE64)",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, 300, 355,
                                0, 0, 0, 0);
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
