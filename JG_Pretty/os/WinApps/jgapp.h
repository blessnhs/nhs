/*
 * jgapp.h - small shared layer for JG OS window apps (clock, jgedit, hexedit, musicplayer, filediff).
 * One top-level window, one off-screen canvas, no floating point, bounded strings.
 */
#ifndef JGAPP_H
#define JGAPP_H

typedef unsigned char      BYTE;
typedef unsigned short     WORD;
typedef unsigned int       DWORD;
typedef unsigned int       UINT;
typedef unsigned long long QWORD;
typedef unsigned long long WPARAM;
typedef long long          LPARAM;
typedef long long          LRESULT;
typedef void* HANDLE; typedef void* HWND; typedef void* HDC;
typedef void* HINSTANCE; typedef void* HICON; typedef void* HCURSOR;
typedef void* HBRUSH; typedef void* HMENU; typedef void* HGDIOBJ; typedef void* HBITMAP;

#define DLLIMP __declspec(dllimport)
#define RGB_W32(r,g,b) ((DWORD)((r) | ((g) << 8) | ((b) << 16)))

#define WM_CREATE      0x0001
#define WM_DESTROY     0x0002
#define WM_PAINT       0x000F
#define WM_CLOSE       0x0010
#define WM_KEYDOWN     0x0100
#define WM_CHAR        0x0102
#define WM_TIMER       0x0113
#define WM_MOUSEMOVE   0x0200
#define WM_LBUTTONDOWN 0x0201
#define WM_LBUTTONUP   0x0202
#define WM_MOUSEWHEEL  0x020A
#define MK_LBUTTON     0x0001

/* Key codes as this system delivers them (Win32GUI.c, jg_key_to_vk) */
#define VK_BACK    0x08
#define VK_TAB     0x09
#define VK_RETURN  0x0D
#define VK_SHIFT   0x10
#define VK_CONTROL 0x11
#define VK_ESCAPE  0x1B
#define VK_LEFT    0x25
#define VK_UP      0x26
#define VK_RIGHT   0x27
#define VK_DOWN    0x28
#define VK_DELETE  0x2E
#define VK_F1      0x70
#define VK_F2      0x71
#define VK_F3      0x72
#define VK_JGHOME  0x93
#define VK_JGPGUP  0x95
#define VK_JGEND   0x99
#define VK_JGPGDN  0x9B

#define WS_OVERLAPPEDWINDOW 0x00CF0000U
#define WS_VISIBLE          0x10000000U
#define CW_USEDEFAULT       ((int)0x80000000)
#define SRCCOPY             0x00CC0020U
#define TRANSPARENT         1
#define CF_TEXT             1
#define MB_YESNO            4U
#define IDYES               6
#define GENERIC_READ        0x80000000U
#define GENERIC_WRITE       0x40000000U
#define CREATE_ALWAYS       2
#define OPEN_EXISTING       3
#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)
#define FILE_ATTRIBUTE_DIRECTORY 0x10U
#define FILE_ATTRIBUTE_REPARSE_POINT 0x400U      /* a symbolic link: following it could go round for ever */
#ifndef PATH_CAP
#define PATH_CAP 256
#endif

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
typedef struct { WORD year, month, dayOfWeek, day, hour, minute, second, ms; } SYSTEMTIME;
typedef struct {
    DWORD attributes, times[6], sizeHigh, sizeLow, reserved[2];
    char name[260], alternateName[14];
} FINDDATA;
typedef struct {
    DWORD lStructSize; HWND hwndOwner; HINSTANCE hInstance;
    const char* lpstrFilter; char* lpstrCustomFilter; DWORD nMaxCustFilter; DWORD nFilterIndex;
    char* lpstrFile; DWORD nMaxFile; char* lpstrFileTitle; DWORD nMaxFileTitle;
    const char* lpstrInitialDir; const char* lpstrTitle; DWORD Flags;
    WORD nFileOffset; WORD nFileExtension; const char* lpstrDefExt;
    LPARAM lCustData; void* lpfnHook; const char* lpTemplateName;
} OPENFILENAMEA;

DLLIMP WORD    RegisterClassA(const WNDCLASSA* wc);
DLLIMP HWND    CreateWindowExA(DWORD ex, const char* cls, const char* name, DWORD style,
                               int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, void* param);
DLLIMP int     ShowWindow(HWND hwnd, int cmd);
DLLIMP int     UpdateWindow(HWND hwnd);
DLLIMP int     GetClientRect(HWND hwnd, RECT* rc);
DLLIMP int     JG_SetResizable(HWND hwnd, int minClientW, int minClientH);
/* 화면 오른쪽 아래에 알림을 띄운다 (UTF-8). 누르면 hwnd 창이 앞으로 온다. */
DLLIMP int     JG_Notify(HWND hwnd, const char* title, const char* text);
DLLIMP int     GetMessageA(MSG* msg, HWND hwnd, UINT fMin, UINT fMax);
DLLIMP int     TranslateMessage(const MSG* msg);
DLLIMP LRESULT DispatchMessageA(const MSG* msg);
DLLIMP LRESULT DefWindowProcA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
DLLIMP int     SetWindowTextA(HWND hwnd, const char* txt);
DLLIMP int     MessageBoxA(HWND hwnd, const char* text, const char* cap, UINT type);
DLLIMP void    PostQuitMessage(int code);
DLLIMP HDC     BeginPaint(HWND hwnd, PAINTSTRUCT* ps);
DLLIMP int     EndPaint(HWND hwnd, const PAINTSTRUCT* ps);
DLLIMP int     InvalidateRect(HWND hwnd, const RECT* rc, int erase);
DLLIMP int     FillRect(HDC hdc, const RECT* rc, HBRUSH hbr);
DLLIMP QWORD   SetTimer(HWND hwnd, QWORD id, UINT ms, void* fn);
DLLIMP short   GetKeyState(int vk);
DLLIMP int     OpenClipboard(HWND hwnd);
DLLIMP int     CloseClipboard(void);
DLLIMP HANDLE  SetClipboardData(UINT fmt, HANDLE h);
DLLIMP HANDLE  GetClipboardData(UINT fmt);
DLLIMP HDC     CreateCompatibleDC(HDC hdc);
DLLIMP HBITMAP CreateCompatibleBitmap(HDC hdc, int cx, int cy);
DLLIMP HGDIOBJ SelectObject(HDC hdc, HGDIOBJ obj);
DLLIMP int     DeleteObject(HGDIOBJ obj);
DLLIMP int     DeleteDC(HDC hdc);
DLLIMP int     BitBlt(HDC dst, int x, int y, int cx, int cy, HDC src, int x1, int y1, DWORD rop);
DLLIMP HBRUSH  CreateSolidBrush(DWORD col);
DLLIMP HGDIOBJ CreatePen(int style, int width, DWORD col);
DLLIMP int     MoveToEx(HDC hdc, int x, int y, POINT* old);
DLLIMP int     LineTo(HDC hdc, int x, int y);
DLLIMP DWORD   SetTextColor(HDC hdc, DWORD col);
DLLIMP int     SetBkMode(HDC hdc, int mode);
DLLIMP int     TextOutA(HDC hdc, int x, int y, const char* s, int c);
DLLIMP int     GetOpenFileNameA(OPENFILENAMEA* ofn);
DLLIMP int     GetSaveFileNameA(OPENFILENAMEA* ofn);
DLLIMP HANDLE  CreateFileA(const char* name, DWORD acc, DWORD share, void* sec, DWORD disp, DWORD flg, HANDLE tmpl);
DLLIMP int     ReadFile(HANDLE h, void* buf, DWORD n, DWORD* rd, void* ov);
DLLIMP int     WriteFile(HANDLE h, const void* buf, DWORD n, DWORD* wr, void* ov);
DLLIMP DWORD   GetFileSize(HANDLE h, DWORD* high);
DLLIMP DWORD   SetFilePointer(HANDLE h, int dist, int* high, DWORD method);
DLLIMP int     CloseHandle(HANDLE h);
DLLIMP HANDLE  FindFirstFileA(const char* spec, FINDDATA* fd);
DLLIMP int     FindNextFileA(HANDLE h, FINDDATA* fd);
DLLIMP int     FindClose(HANDLE h);
DLLIMP char*   GetCommandLineA(void);
DLLIMP DWORD   GetTickCount(void);
DLLIMP void    GetLocalTime(SYSTEMTIME* st);
DLLIMP void    ExitProcess(UINT code);
DLLIMP void*   malloc(unsigned long long n);
DLLIMP void    free(void* p);
DLLIMP void*   memcpy(void* d, const void* s, unsigned long long n);
DLLIMP void*   memmove(void* d, const void* s, unsigned long long n);
DLLIMP void*   memset(void* d, int c, unsigned long long n);
DLLIMP int     memcmp(const void* a, const void* b, unsigned long long n);
DLLIMP unsigned long long strlen(const char* s);
DLLIMP int     snprintf(char* out, unsigned long long cap, const char* fmt, ...);

/* ---------------------------------------------------------------- colours */
#define COL_BG      RGB_W32(243, 246, 250)
#define COL_PANEL   RGB_W32(255, 255, 255)
#define COL_BORDER  RGB_W32(203, 213, 225)
#define COL_TEXT    RGB_W32(30, 41, 59)
#define COL_MUTED   RGB_W32(100, 116, 139)
#define COL_ACCENT  RGB_W32(37, 99, 235)
#define COL_SELECT  RGB_W32(191, 219, 254)
#define COL_DANGER  RGB_W32(220, 38, 38)
#define COL_GOOD    RGB_W32(22, 163, 74)
#define COL_WHITE   RGB_W32(255, 255, 255)

/* ----------------------------------------------------------------- canvas */
static HWND    g_win;
static HDC     g_dc;
static HBITMAP g_bmp;
static int     g_w, g_h;

/* Also follows a window that changed its size (app_resizable) */
static inline int cv_ensure(void)
{
    RECT rc = {0, 0, 0, 0};
    if (!g_win || !GetClientRect(g_win, &rc) || rc.right <= 0 || rc.bottom <= 0) return g_bmp != 0;
    if (g_bmp && rc.right == g_w && rc.bottom == g_h) return 1;
    if (!g_dc) g_dc = CreateCompatibleDC(0);
    if (!g_dc) return 0;
    HBITMAP old = g_bmp, bmp = CreateCompatibleBitmap(g_dc, rc.right, rc.bottom);
    if (!bmp) return old != 0;
    g_bmp = bmp;
    g_w = rc.right; g_h = rc.bottom;
    SelectObject(g_dc, g_bmp);
    if (old) DeleteObject(old);
    SetBkMode(g_dc, TRANSPARENT);
    return 1;
}

static inline void cv_free(void)
{
    if (g_dc) DeleteDC(g_dc);
    if (g_bmp) DeleteObject(g_bmp);
    g_dc = 0; g_bmp = 0;
}

static inline void cv_fill(int x, int y, int w, int h, DWORD col)
{
    if (w <= 0 || h <= 0) return;
    RECT r = {x, y, x + w, y + h};
    HBRUSH b = CreateSolidBrush(col);
    if (!b) return;
    FillRect(g_dc, &r, b);
    DeleteObject(b);
}

static inline void cv_box(int x, int y, int w, int h, DWORD fill, DWORD border)
{
    cv_fill(x, y, w, h, border);
    cv_fill(x + 1, y + 1, w - 2, h - 2, fill);
}

static inline void cv_line(int x1, int y1, int x2, int y2, int width, DWORD col)
{
    HGDIOBJ pen = CreatePen(0, width, col);
    if (!pen) return;
    SelectObject(g_dc, pen);
    MoveToEx(g_dc, x1, y1, 0);
    LineTo(g_dc, x2, y2);
    DeleteObject(pen);
}

/* Bytes of the character at s: ASCII 1, UTF-8 Hangul 3, two-byte Korean 2 */
static inline int ch_bytes(const char* s, int left)
{
    BYTE c = (BYTE)s[0];
    if (c < 0x80 || left < 2) return 1;
    if ((c & 0xF0) == 0xE0 && left >= 3 && ((BYTE)s[1] & 0xC0) == 0x80 && ((BYTE)s[2] & 0xC0) == 0x80) return 3;
    return 2;
}

static inline int text_width(const char* s, int n)
{
    int w = 0;
    for (int i = 0; i < n; )
    {
        int b = ch_bytes(s + i, n - i);
        w += b > 1 ? 16 : 8;
        i += b;
    }
    return w;
}

static inline void cv_textn(int x, int y, DWORD col, const char* s, int n)
{
    if (n <= 0) return;
    SetTextColor(g_dc, col);
    TextOutA(g_dc, x, y, s, n);
}

static inline void cv_text(int x, int y, DWORD col, const char* s) { cv_textn(x, y, col, s, (int)strlen(s)); }

/* Text cut to maxW pixels without splitting a character */
static inline void cv_text_fit(int x, int y, int maxW, DWORD col, const char* s)
{
    int n = (int)strlen(s), i = 0, w = 0;
    while (i < n)
    {
        int b = ch_bytes(s + i, n - i), cw = b > 1 ? 16 : 8;
        if (w + cw > maxW) break;
        w += cw; i += b;
    }
    cv_textn(x, y, col, s, i);
}

static inline void cv_center(int x, int y, int w, int h, DWORD col, const char* s)
{
    int n = (int)strlen(s);
    cv_textn(x + (w - text_width(s, n)) / 2, y + (h - 16) / 2, col, s, n);
}

typedef struct { int x, y, w, h, id; const char* label; } BUTTON;

static inline void cv_button(const BUTTON* b, int active)
{
    cv_box(b->x, b->y, b->w, b->h, active ? COL_ACCENT : COL_PANEL, active ? COL_ACCENT : COL_BORDER);
    cv_center(b->x, b->y, b->w, b->h, active ? COL_WHITE : COL_TEXT, b->label);
}

static inline int in_box(int mx, int my, int x, int y, int w, int h)
{
    return mx >= x && mx < x + w && my >= y && my < y + h;
}

static inline int button_hit(const BUTTON* b, int count, int mx, int my)
{
    for (int i = 0; i < count; ++i)
        if (in_box(mx, my, b[i].x, b[i].y, b[i].w, b[i].h)) return b[i].id;
    return 0;
}

static inline void redraw(void) { InvalidateRect(g_win, 0, 0); }

/* Mouse positions start 2 pixels right of the window edge, so the canvas does too */
static inline void cv_present(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    if (g_bmp) BitBlt(dc, 2, 0, g_w, g_h, g_dc, 0, 0, SRCCOPY);
    EndPaint(hwnd, &ps);
}

/* ------------------------------------------------------------ text, files */
static inline void str_copy(char* d, const char* s, int cap)
{
    int i = 0;
    while (i < cap - 1 && s[i]) { d[i] = s[i]; ++i; }
    d[i] = 0;
}

static inline char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

static inline int ends_with(const char* s, const char* ext)
{
    int n = (int)strlen(s), e = (int)strlen(ext);
    if (n < e) return 0;
    for (int i = 0; i < e; ++i) if (low(s[n - e + i]) != low(ext[i])) return 0;
    return 1;
}

static inline const char* base_name(const char* path)
{
    const char* b = path;
    for (const char* p = path; *p; ++p) if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}

static inline int key_down(int vk) { return (GetKeyState(vk) & 0x8000) != 0; }

/* The whole file plus a closing 0, or 0. Files over limit are refused, never cut. */
static inline BYTE* file_load(const char* path, DWORD limit, DWORD* size)
{
    *size = 0;
    HANDLE f = CreateFileA(path, GENERIC_READ, 1, 0, OPEN_EXISTING, 0, 0);
    if (f == INVALID_HANDLE_VALUE) return 0;
    DWORD high = 0, n = GetFileSize(f, &high), got = 0;
    BYTE* data = (high || n > limit) ? 0 : (BYTE*)malloc((QWORD)n + 1);
    while (data && got < n)
    {
        DWORD part = 0;
        if (!ReadFile(f, data + got, n - got, &part, 0) || !part) break;
        got += part;
    }
    CloseHandle(f);
    if (data && got != n) { free(data); data = 0; }
    if (data) { data[n] = 0; *size = n; }
    return data;
}

static inline int file_save(const char* path, const void* data, DWORD size)
{
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    if (f == INVALID_HANDLE_VALUE) return 0;
    DWORD done = 0;
    int ok = !size || (WriteFile(f, data, size, &done, 0) && done == size);
    /* The disk is written when the handle is closed, so that result counts */
    if (!CloseHandle(f)) ok = 0;
    return ok;
}

static inline int file_exists(const char* path)
{
    FINDDATA fd;
    HANDLE h = FindFirstFileA(path, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    FindClose(h);
    return 1;
}

static inline int ask_path(char* path, const char* title, int save)
{
    static char dir[PATH_CAP] = "C:/";
    OPENFILENAMEA d;
    memset(&d, 0, sizeof(d));
    d.lStructSize = sizeof(d);
    d.hwndOwner = g_win;
    d.lpstrFile = path;
    d.nMaxFile = PATH_CAP;
    d.lpstrInitialDir = dir;
    d.lpstrTitle = title;
    if (!(save ? GetSaveFileNameA(&d) : GetOpenFileNameA(&d)) || !path[0]) return 0;
    str_copy(dir, path, sizeof(dir));
    dir[base_name(dir) - dir] = 0;
    if (!dir[0]) str_copy(dir, "C:/", sizeof(dir));
    return 1;
}

/* First command line argument after the program name */
static inline int arg_path(char* out, int cap)
{
    const char* a = GetCommandLineA();
    out[0] = 0;
    if (!a) return 0;
    if (*a == '"') { ++a; while (*a && *a != '"') ++a; if (*a) ++a; }
    else while (*a && *a != ' ') ++a;
    while (*a == ' ') ++a;
    int quoted = *a == '"', n = 0;
    if (quoted) ++a;
    while (*a && !(quoted && *a == '"') && n < cap - 1) out[n++] = *a++;
    out[n] = 0;
    return n > 0;
}

/* The folder of the program with a / at the end, from how it was started. C:/ if that is not known. */
static inline void app_dir(char* out, int cap)
{
    const char* c = GetCommandLineA();
    char full[200];
    int n = 0, slash = -1, quoted;
    str_copy(out, "C:/", cap);
    if (!c) return;
    quoted = *c == '"';
    if (quoted) ++c;
    while (c[n] && n < (int)sizeof(full) - 1 && c[n] != '"' && (quoted || c[n] != ' '))
    {
        full[n] = c[n] == '\\' ? '/' : c[n];
        if (full[n] == '/') slash = n;
        ++n;
    }
    if (n < 4 || full[1] != ':' || slash < 2) return;
    full[slash + 1] = 0;
    str_copy(out, full, cap);
}

static inline void app_run(WNDPROC proc, const char* cls, const char* title, int w, int h)
{
    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = proc;
    wc.hbrBackground = CreateSolidBrush(COL_BG);
    wc.lpszClassName = cls;
    RegisterClassA(&wc);
    g_win = CreateWindowExA(0, cls, title, WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                            CW_USEDEFAULT, CW_USEDEFAULT, w, h, 0, 0, 0, 0);
    if (!g_win) ExitProcess(1);
}

/* The user may change the size; the size the window has now is the smallest. The app lays out from g_w and g_h. */
static inline void app_resizable(void)
{
    RECT rc;
    if (GetClientRect(g_win, &rc)) JG_SetResizable(g_win, rc.right, rc.bottom);
}

static inline void app_loop(void)
{
    ShowWindow(g_win, 1);
    UpdateWindow(g_win);
    MSG m;
    while (GetMessageA(&m, 0, 0, 0) > 0)
    {
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
    ExitProcess(0);
}

#define LP_X(lp) ((int)(short)((lp) & 0xFFFF))
#define LP_Y(lp) ((int)(short)(((lp) >> 16) & 0xFFFF))
#define WP_WHEEL(wp) ((int)(short)(((wp) >> 16) & 0xFFFF))

#endif
