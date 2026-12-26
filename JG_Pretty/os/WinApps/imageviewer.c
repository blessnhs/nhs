/*
 * imageviewer.c - Modern JG OS Image Viewer (PE32+)
 *
 * Supports JPEG, PNG, GIF, BMP and WebP via shared img_decode.c.
 * Features:
 *   - Command-line file argument (opens directly from File Explorer)
 *   - Open File dialog (comdlg32 GetOpenFileNameA)
 *   - Prev / Next sibling image navigation in the same folder
 *   - Fit / 100% / Zoom + / Zoom - (toolbar buttons, mouse wheel, keyboard)
 *   - Drag-pan when zoomed larger than viewport
 *   - Dark slate UI matching JG OS Task Manager & File Explorer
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

#define WM_CREATE      0x0001
#define WM_DESTROY     0x0002
#define WM_SIZE        0x0005
#define WM_PAINT       0x000F
#define WM_KEYDOWN     0x0100
#define WM_LBUTTONDOWN 0x0201
#define WM_LBUTTONUP   0x0202
#define WM_MOUSEMOVE   0x0200
#define WM_MOUSEWHEEL  0x020A

#define WS_OVERLAPPEDWINDOW 0x00CF0000U
#define WS_VISIBLE          0x10000000U
#define CW_USEDEFAULT       ((int)0x80000000)
#define SRCCOPY             0x00CC0020U
#define TRANSPARENT         1
#define GENERIC_READ        0x80000000U
#define OPEN_EXISTING       3
#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)
#define FILE_ATTRIBUTE_DIRECTORY 0x10U

#define VK_LEFT  0x25
#define VK_UP    0x26
#define VK_RIGHT 0x27
#define VK_DOWN  0x28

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
    DWORD biSize; int biWidth; int biHeight; WORD biPlanes; WORD biBitCount;
    DWORD biCompression; DWORD biSizeImage; int biXPelsPerMeter; int biYPelsPerMeter;
    DWORD biClrUsed; DWORD biClrImportant;
} BITMAPINFOHEADER;
typedef struct {
    BITMAPINFOHEADER bmiHeader;
    DWORD bmiColors[1];
} BITMAPINFO;
typedef struct {
    DWORD dwFileAttributes;
    DWORD ftCreationTime[2];
    DWORD ftLastAccessTime[2];
    DWORD ftLastWriteTime[2];
    DWORD nFileSizeHigh;
    DWORD nFileSizeLow;
    DWORD dwReserved0;
    DWORD dwReserved1;
    char  cFileName[260];
    char  cAlternateFileName[14];
} WIN32_FIND_DATAA;
typedef struct {
    DWORD lStructSize; HWND hwndOwner; HINSTANCE hInstance;
    const char* lpstrFilter; char* lpstrCustomFilter; DWORD nMaxCustFilter;
    DWORD nFilterIndex; char* lpstrFile; DWORD nMaxFile;
    char* lpstrFileTitle; DWORD nMaxFileTitle; const char* lpstrInitialDir;
    const char* lpstrTitle; DWORD Flags; WORD nFileOffset; WORD nFileExtension;
    const char* lpstrDefExt; LPARAM lCustData; void* lpfnHook; const char* lpTemplateName;
} OPENFILENAMEA;

DLLIMP WORD    RegisterClassA(const WNDCLASSA* wc);
DLLIMP HWND    CreateWindowExA(DWORD ex, const char* cls, const char* name, DWORD style,
                               int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, void* param);
DLLIMP int     ShowWindow(HWND hwnd, int cmd);
DLLIMP int     UpdateWindow(HWND hwnd);
DLLIMP int     InvalidateRect(HWND hwnd, const RECT* rc, int erase);
DLLIMP int     GetMessageA(MSG* msg, HWND hwnd, UINT fMin, UINT fMax);
DLLIMP int     TranslateMessage(const MSG* msg);
DLLIMP LRESULT DispatchMessageA(const MSG* msg);
DLLIMP LRESULT DefWindowProcA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
DLLIMP HDC     BeginPaint(HWND hwnd, PAINTSTRUCT* ps);
DLLIMP int     EndPaint(HWND hwnd, const PAINTSTRUCT* ps);
DLLIMP HDC     GetDC(HWND hwnd);
DLLIMP int     ReleaseDC(HWND hwnd, HDC hdc);
DLLIMP int     GetClientRect(HWND hwnd, RECT* rc);
DLLIMP int     FillRect(HDC hdc, const RECT* rc, HBRUSH hbr);
DLLIMP void    PostQuitMessage(int code);
DLLIMP int     SetWindowTextA(HWND hwnd, const char* text);
DLLIMP HDC     CreateCompatibleDC(HDC hdc);
DLLIMP HBITMAP CreateCompatibleBitmap(HDC hdc, int cx, int cy);
DLLIMP HGDIOBJ SelectObject(HDC hdc, HGDIOBJ obj);
DLLIMP int     DeleteObject(HGDIOBJ obj);
DLLIMP int     BitBlt(HDC dst, int x, int y, int cx, int cy, HDC src, int x1, int y1, DWORD rop);
DLLIMP int     StretchDIBits(HDC hdc, int xD, int yD, int dW, int dH, int xS, int yS, int sW, int sH,
                             const void* bits, const BITMAPINFO* bmi, UINT usage, DWORD rop);
DLLIMP HBRUSH  CreateSolidBrush(DWORD col);
DLLIMP HGDIOBJ CreatePen(int style, int width, DWORD col);
DLLIMP DWORD   SetTextColor(HDC hdc, DWORD col);
DLLIMP int     SetBkMode(HDC hdc, int mode);
DLLIMP int     TextOutA(HDC hdc, int x, int y, const char* str, int len);
DLLIMP int     MoveToEx(HDC hdc, int x, int y, POINT* prev);
DLLIMP int     LineTo(HDC hdc, int x, int y);
DLLIMP HINSTANCE GetModuleHandleA(const char* name);
DLLIMP char*   GetCommandLineA(void);
#include "run_print.h"
DLLIMP HANDLE  CreateFileA(const char* name, DWORD acc, DWORD share, void* sec, DWORD disp, DWORD flg, HANDLE tmpl);
DLLIMP int     ReadFile(HANDLE h, void* buf, DWORD n, DWORD* rd, void* ov);
DLLIMP int     CloseHandle(HANDLE h);
DLLIMP DWORD   GetFileSize(HANDLE h, DWORD* hi);
DLLIMP HANDLE  FindFirstFileA(const char* pat, WIN32_FIND_DATAA* fd);
DLLIMP int     FindNextFileA(HANDLE h, WIN32_FIND_DATAA* fd);
DLLIMP int     FindClose(HANDLE h);
DLLIMP int     GetOpenFileNameA(OPENFILENAMEA* ofn);
DLLIMP void*   malloc(size_t n);
DLLIMP void    free(void* p);
DLLIMP void*   memset(void* d, int v, size_t n);
DLLIMP size_t  strlen(const char* s);
DLLIMP int     snprintf(char* buf, size_t cap, const char* fmt, ...);

#define WIN_W 900
#define WIN_H 620
#define TOOLBAR_H 42
#define STATUS_H  26
#define MAX_PATH_LEN 260
#define MAX_SIBLINGS 128

static HWND    g_hwnd = 0;
static HDC     g_memDC = 0;
static HBITMAP g_memBmp = 0;
static int     g_cw = WIN_W, g_ch = WIN_H;

static char    g_curPath[MAX_PATH_LEN] = "";
static char    g_curDir[MAX_PATH_LEN] = "";
static char    g_fmtName[24] = "";
static char    g_status[160] = "Click Open or launch an image from File Explorer (JPEG / PNG / GIF / BMP / WebP)";
static img_u8* g_bgra = 0;
static int     g_imgW = 0, g_imgH = 0;
static DWORD   g_fileBytes = 0;

static int     g_fitMode = 1;
static int     g_zoomPct = 100;
static int     g_panX = 0, g_panY = 0;
static int     g_dragging = 0;
static int     g_dragStartX = 0, g_dragStartY = 0;
static int     g_dragBaseX = 0, g_dragBaseY = 0;

static char    g_sibs[MAX_SIBLINGS][MAX_PATH_LEN];
static int     g_sibCount = 0;
static int     g_sibIdx = -1;

static RECT g_rcOpen, g_rcPrev, g_rcNext, g_rcFit, g_rc100, g_rcZoomOut, g_rcZoomIn, g_rcPrint;

static int pt_in(const RECT* r, int x, int y)
{
    return (x >= r->left && x < r->right && y >= r->top && y < r->bottom);
}

static void s_copy(char* dst, const char* src, int cap)
{
    if (!dst || cap <= 0) return;
    int i = 0;
    if (src) { while (src[i] && i < cap - 1) { dst[i] = src[i]; i++; } }
    dst[i] = '\0';
}

static char to_lower_c(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static int ends_with_ci(const char* s, const char* suf)
{
    int sl = (int)strlen(s), ul = (int)strlen(suf);
    if (sl < ul) return 0;
    for (int i = 0; i < ul; i++)
        if (to_lower_c(s[sl - ul + i]) != to_lower_c(suf[i])) return 0;
    return 1;
}

static int is_image_ext(const char* name)
{
    return ends_with_ci(name, ".jpg") || ends_with_ci(name, ".jpeg") ||
           ends_with_ci(name, ".png") || ends_with_ci(name, ".gif") ||
           ends_with_ci(name, ".bmp") || ends_with_ci(name, ".webp");
}

static const char* base_name(const char* path)
{
    const char* p = path;
    for (const char* s = path; *s; s++)
        if (*s == '/' || *s == '\\') p = s + 1;
    return p;
}

static void dir_name(const char* path, char* out, int cap)
{
    int last = -1;
    for (int i = 0; path[i]; i++)
        if (path[i] == '/' || path[i] == '\\') last = i;
    if (last <= 0) { s_copy(out, "", cap); return; }
    int n = (last + 1 < cap) ? (last + 1) : (cap - 1);
    for (int i = 0; i < n; i++) out[i] = path[i];
    out[n] = '\0';
}

static int str_eq_ci(const char* a, const char* b)
{
    while (*a && *b) { if (to_lower_c(*a) != to_lower_c(*b)) return 0; a++; b++; }
    return (*a == '\0' && *b == '\0');
}

static void scan_siblings(const char* fullPath)
{
    g_sibCount = 0;
    g_sibIdx = -1;
    dir_name(fullPath, g_curDir, sizeof(g_curDir));
    if (!g_curDir[0]) return;
    char pat[MAX_PATH_LEN + 8];
    snprintf(pat, sizeof(pat), "%s*", g_curDir);
    WIN32_FIND_DATAA fd;
    memset(&fd, 0, sizeof(fd));
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE || !h) return;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
        if (!is_image_ext(fd.cFileName)) continue;
        if (g_sibCount >= MAX_SIBLINGS) break;
        snprintf(g_sibs[g_sibCount], MAX_PATH_LEN, "%s%s", g_curDir, fd.cFileName);
        if (str_eq_ci(g_sibs[g_sibCount], fullPath)) g_sibIdx = g_sibCount;
        g_sibCount++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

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
    if (!s || !s[0] || maxC <= 0) return;
    int len = (int)strlen(s);
    if (len > maxC) len = maxC;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, col);
    TextOutA(dc, x, y, s, len);
}

static void draw_btn(HDC dc, const RECT* r, const char* lbl, DWORD bg, DWORD fg, DWORD border)
{
    fill_box(dc, r->left, r->top, r->right, r->bottom, bg);
    draw_border(dc, r->left, r->top, r->right, r->bottom, border);
    int len = (int)strlen(lbl);
    int tx = r->left + ((r->right - r->left) - len * 8) / 2;
    int ty = r->top + ((r->bottom - r->top) - 16) / 2;
    draw_str(dc, tx < r->left + 4 ? r->left + 4 : tx, ty, lbl, (r->right - r->left - 4) / 8, fg);
}

static int load_image_file(const char* path, int rescan)
{
    if (!path || !path[0]) return 0;
    HANDLE h = CreateFileA(path, GENERIC_READ, 1, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE || !h)
    {
        snprintf(g_status, sizeof(g_status), "Failed to open: %s", path);
        return 0;
    }
    DWORD sz = GetFileSize(h, 0);
    if (sz == 0 || sz > 24U * 1024U * 1024U)
    {
        CloseHandle(h);
        snprintf(g_status, sizeof(g_status), "Invalid image size (%u bytes): %s", sz, base_name(path));
        return 0;
    }
    img_u8* raw = (img_u8*)malloc(sz);
    if (!raw) { CloseHandle(h); s_copy(g_status, "Out of memory reading image", sizeof(g_status)); return 0; }
    DWORD rd = 0;
    ReadFile(h, raw, sz, &rd, 0);
    CloseHandle(h);
    if (rd == 0) { free(raw); s_copy(g_status, "Read failed", sizeof(g_status)); return 0; }

    int w = 0, hgt = 0;
    img_u8* bgra = 0;
    const char* fmt = "IMG";
    int ok = img_decode_any(raw, rd, IMG_ANY_DIM, RGB_W32(15, 23, 42), &w, &hgt, &bgra, &fmt);
    if (ok) img_shrink(&bgra, &w, &hgt, 4096, 8000000);
    free(raw);
    if (!ok || !bgra || w <= 0 || hgt <= 0)
    {
        if (bgra) free(bgra);
        snprintf(g_status, sizeof(g_status), "Unsupported or corrupt image: %s", base_name(path));
        return 0;
    }

    if (g_bgra) free(g_bgra);
    g_bgra = bgra;
    g_imgW = w;
    g_imgH = hgt;
    g_fileBytes = rd;
    s_copy(g_curPath, path, sizeof(g_curPath));
    s_copy(g_fmtName, fmt ? fmt : "IMG", sizeof(g_fmtName));
    g_fitMode = 1;
    g_zoomPct = 100;
    g_panX = 0;
    g_panY = 0;
    if (rescan) scan_siblings(path);
    if (g_hwnd)
    {
        char title[300];
        snprintf(title, sizeof(title), "%s - JG Image Viewer", base_name(path));
        SetWindowTextA(g_hwnd, title);
    }
    snprintf(g_status, sizeof(g_status), "%s  |  %s  %dx%d  |  %u KB  |  [%d/%d]",
             base_name(path), g_fmtName, g_imgW, g_imgH,
             (rd + 1023U) / 1024U,
             (g_sibIdx >= 0 ? g_sibIdx + 1 : 1),
             (g_sibCount > 0 ? g_sibCount : 1));
    return 1;
}

static void open_file_dialog(void)
{
    char fileBuf[MAX_PATH_LEN];
    memset(fileBuf, 0, sizeof(fileBuf));
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = "Images\0*.jpg;*.jpeg;*.png;*.gif;*.bmp;*.webp\0All Files\0*.*\0\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = sizeof(fileBuf);
    ofn.lpstrTitle = "Open Image";
    if (GetOpenFileNameA(&ofn) && fileBuf[0])
    {
        load_image_file(fileBuf, 1);
        InvalidateRect(g_hwnd, 0, 0);
    }
}

static void step_sibling(int delta)
{
    if (g_sibCount <= 1) return;
    int ni = (g_sibIdx < 0) ? 0 : (g_sibIdx + delta + g_sibCount) % g_sibCount;
    if (load_image_file(g_sibs[ni], 0))
    {
        g_sibIdx = ni;
        snprintf(g_status, sizeof(g_status), "%s  |  %s  %dx%d  |  %u KB  |  [%d/%d]",
                 base_name(g_curPath), g_fmtName, g_imgW, g_imgH,
                 (g_fileBytes + 1023U) / 1024U, g_sibIdx + 1, g_sibCount);
    }
    InvalidateRect(g_hwnd, 0, 0);
}

static void adjust_zoom(int delta)
{
    if (!g_bgra) return;
    if (g_fitMode)
    {
        int vw = g_cw - 24, vh = g_ch - TOOLBAR_H - STATUS_H - 24;
        if (vw < 32) vw = 32; if (vh < 32) vh = 32;
        int zx = (vw * 100) / g_imgW;
        int zy = (vh * 100) / g_imgH;
        g_zoomPct = (zx < zy) ? zx : zy;
        if (g_zoomPct > 100) g_zoomPct = 100;
        if (g_zoomPct < 10) g_zoomPct = 10;
        g_fitMode = 0;
    }
    g_zoomPct += delta;
    if (g_zoomPct < 10) g_zoomPct = 10;
    if (g_zoomPct > 400) g_zoomPct = 400;
    InvalidateRect(g_hwnd, 0, 0);
}

static void paint_all(void)
{
    if (!g_hwnd || !g_memDC) return;
    HDC dc = g_memDC;
    RECT cr;
    if (GetClientRect(g_hwnd, &cr))
    {
        int nw = cr.right - cr.left, nh = cr.bottom - cr.top;
        if (nw >= 320 && nh >= 240 && (nw != g_cw || nh != g_ch))
        {
            g_cw = nw; g_ch = nh;
            if (g_memBmp) DeleteObject(g_memBmp);
            HDC sc = GetDC(g_hwnd);
            g_memBmp = CreateCompatibleBitmap(sc, g_cw, g_ch);
            ReleaseDC(g_hwnd, sc);
            SelectObject(dc, g_memBmp);
        }
    }

    DWORD bg = RGB_W32(15, 23, 42);
    DWORD barBg = RGB_W32(20, 30, 52);
    DWORD border = RGB_W32(52, 74, 112);
    DWORD fg = RGB_W32(238, 244, 255);
    DWORD muted = RGB_W32(148, 168, 198);
    DWORD accent = RGB_W32(56, 189, 248);

    fill_box(dc, 0, 0, g_cw, g_ch, bg);
    fill_box(dc, 0, 0, g_cw, TOOLBAR_H, barBg);
    draw_border(dc, 0, TOOLBAR_H - 1, g_cw, TOOLBAR_H, border);

    int bx = 10;
    g_rcOpen    = (RECT){ bx, 7, bx + 68, 35 }; bx += 74;
    g_rcPrev    = (RECT){ bx, 7, bx + 54, 35 }; bx += 60;
    g_rcNext    = (RECT){ bx, 7, bx + 54, 35 }; bx += 68;
    g_rcFit     = (RECT){ bx, 7, bx + 52, 35 }; bx += 58;
    g_rc100     = (RECT){ bx, 7, bx + 54, 35 }; bx += 60;
    g_rcZoomOut = (RECT){ bx, 7, bx + 38, 35 }; bx += 44;
    g_rcZoomIn  = (RECT){ bx, 7, bx + 38, 35 }; bx += 44;
    g_rcPrint   = (RECT){ bx, 7, bx + 60, 35 };

    draw_btn(dc, &g_rcOpen,    "Open", RGB_W32(37, 99, 235), fg, accent);
    draw_btn(dc, &g_rcPrev,    "Prev", RGB_W32(30, 44, 72), fg, border);
    draw_btn(dc, &g_rcNext,    "Next", RGB_W32(30, 44, 72), fg, border);
    draw_btn(dc, &g_rcFit,     "Fit",  g_fitMode ? accent : RGB_W32(30, 44, 72), g_fitMode ? bg : fg, g_fitMode ? accent : border);
    draw_btn(dc, &g_rc100,     "100%", (!g_fitMode && g_zoomPct == 100) ? accent : RGB_W32(30, 44, 72), (!g_fitMode && g_zoomPct == 100) ? bg : fg, border);
    draw_btn(dc, &g_rcZoomOut, "-",    RGB_W32(30, 44, 72), fg, border);
    draw_btn(dc, &g_rcZoomIn,  "+",    RGB_W32(30, 44, 72), fg, border);
    draw_btn(dc, &g_rcPrint,   "Print", RGB_W32(30, 44, 72), fg, border);

    char zbuf[32];
    if (g_fitMode) s_copy(zbuf, "FIT", sizeof(zbuf));
    else snprintf(zbuf, sizeof(zbuf), "%d%%", g_zoomPct);
    draw_str(dc, g_cw - 70, 13, zbuf, 8, accent);

    int viewT = TOOLBAR_H;
    int viewB = g_ch - STATUS_H;
    int viewW = g_cw;
    int viewH = viewB - viewT;

    if (g_bgra && g_imgW > 0 && g_imgH > 0 && viewW > 20 && viewH > 20)
    {
        int dw = g_imgW, dh = g_imgH;
        if (g_fitMode)
        {
            int maxW = viewW - 24, maxH = viewH - 24;
            if (maxW < 16) maxW = 16; if (maxH < 16) maxH = 16;
            if (dw > maxW || dh > maxH)
            {
                if ((long long)dw * maxH >= (long long)dh * maxW)
                {
                    dh = (int)((long long)dh * maxW / dw);
                    dw = maxW;
                }
                else
                {
                    dw = (int)((long long)dw * maxH / dh);
                    dh = maxH;
                }
            }
        }
        else
        {
            dw = (g_imgW * g_zoomPct) / 100;
            dh = (g_imgH * g_zoomPct) / 100;
        }
        if (dw < 8) dw = 8; if (dh < 8) dh = 8;
        int dx = (viewW - dw) / 2 + g_panX;
        int dy = viewT + (viewH - dh) / 2 + g_panY;

        BITMAPINFO bmi;
        memset(&bmi, 0, sizeof(bmi));
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = g_imgW;
        bmi.bmiHeader.biHeight = -g_imgH;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        StretchDIBits(dc, dx, dy, dw, dh, 0, 0, g_imgW, g_imgH, g_bgra, &bmi, 0, SRCCOPY);
    }
    else
    {
        const char* hint1 = "JG OS Image Viewer (JPEG / PNG / GIF / BMP / WebP)";
        const char* hint2 = "Click [Open] or double-click an image in File Explorer.";
        draw_str(dc, (g_cw - (int)strlen(hint1) * 8) / 2, viewT + viewH / 2 - 20, hint1, 60, fg);
        draw_str(dc, (g_cw - (int)strlen(hint2) * 8) / 2, viewT + viewH / 2 + 4, hint2, 64, muted);
    }

    fill_box(dc, 0, viewB, g_cw, g_ch, barBg);
    draw_border(dc, 0, viewB, g_cw, viewB + 1, border);
    draw_str(dc, 12, viewB + 5, g_status, (g_cw - 24) / 8, muted);
}

static LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CREATE)
    {
        g_hwnd = hwnd;
        HDC sc = GetDC(hwnd);
        g_memDC = CreateCompatibleDC(sc);
        g_memBmp = CreateCompatibleBitmap(sc, WIN_W, WIN_H);
        ReleaseDC(hwnd, sc);
        SelectObject(g_memDC, g_memBmp);
        return 0;
    }
    if (msg == WM_SIZE)
    {
        InvalidateRect(hwnd, 0, 0);
        return 0;
    }
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        paint_all();
        BitBlt(hdc, 0, 0, g_cw, g_ch, g_memDC, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_LBUTTONDOWN)
    {
        int mx = (int)(short)(lp & 0xFFFF);
        int my = (int)(short)((lp >> 16) & 0xFFFF);
        if (pt_in(&g_rcOpen, mx, my)) { open_file_dialog(); return 0; }
        if (pt_in(&g_rcPrev, mx, my)) { step_sibling(-1); return 0; }
        if (pt_in(&g_rcNext, mx, my)) { step_sibling(1); return 0; }
        if (pt_in(&g_rcFit, mx, my))  { g_fitMode = 1; g_panX = 0; g_panY = 0; InvalidateRect(hwnd, 0, 0); return 0; }
        if (pt_in(&g_rc100, mx, my))  { g_fitMode = 0; g_zoomPct = 100; g_panX = 0; g_panY = 0; InvalidateRect(hwnd, 0, 0); return 0; }
        if (pt_in(&g_rcZoomOut, mx, my)) { adjust_zoom(-20); return 0; }
        if (pt_in(&g_rcZoomIn, mx, my))  { adjust_zoom(20); return 0; }
        if (pt_in(&g_rcPrint, mx, my))
        {
            if (g_bgra && !run_print(g_curPath)) s_copy(g_status, "Could not start the print app", sizeof(g_status));
            InvalidateRect(hwnd, 0, 0);
            return 0;
        }
        if (my >= TOOLBAR_H && my < g_ch - STATUS_H && g_bgra)
        {
            g_dragging = 1;
            g_dragStartX = mx; g_dragStartY = my;
            g_dragBaseX = g_panX; g_dragBaseY = g_panY;
        }
        return 0;
    }
    if (msg == WM_MOUSEMOVE)
    {
        if (g_dragging)
        {
            int mx = (int)(short)(lp & 0xFFFF);
            int my = (int)(short)((lp >> 16) & 0xFFFF);
            g_panX = g_dragBaseX + (mx - g_dragStartX);
            g_panY = g_dragBaseY + (my - g_dragStartY);
            InvalidateRect(hwnd, 0, 0);
        }
        return 0;
    }
    if (msg == WM_LBUTTONUP)
    {
        g_dragging = 0;
        return 0;
    }
    if (msg == WM_MOUSEWHEEL)
    {
        short delta = (short)((wp >> 16) & 0xFFFF);
        adjust_zoom(delta > 0 ? 20 : -20);
        return 0;
    }
    if (msg == WM_KEYDOWN)
    {
        int vk = (int)(wp & 0xFF);
        if (vk == VK_LEFT)  { step_sibling(-1); return 0; }
        if (vk == VK_RIGHT) { step_sibling(1); return 0; }
        if (vk == VK_UP || vk == 0xBB) { adjust_zoom(20); return 0; }
        if (vk == VK_DOWN || vk == 0xBD) { adjust_zoom(-20); return 0; }
        if (vk == 'F') { g_fitMode = 1; g_panX = 0; g_panY = 0; InvalidateRect(hwnd, 0, 0); return 0; }
        if (vk == 'O') { open_file_dialog(); return 0; }
        return 0;
    }
    if (msg == WM_DESTROY)
    {
        if (g_bgra) { free(g_bgra); g_bgra = 0; }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void parse_cmdline_path(const char* cmd, char* out, int cap)
{
    out[0] = '\0';
    if (!cmd) return;
    while (*cmd == ' ' || *cmd == '\t') cmd++;
    // GetCommandLineA includes the executable before the optional image path.
    if (*cmd == '"')
    {
        ++cmd;
        while (*cmd && *cmd != '"') ++cmd;
        if (*cmd) ++cmd;
    }
    else
    {
        while (*cmd && *cmd != ' ' && *cmd != '\t') ++cmd;
    }
    while (*cmd == ' ' || *cmd == '\t') ++cmd;
    if (!*cmd) return;
    int i = 0;
    if (*cmd == '"')
    {
        cmd++;
        while (*cmd && *cmd != '"' && i < cap - 1) out[i++] = *cmd++;
    }
    else
    {
        while (*cmd && i < cap - 1) out[i++] = *cmd++;
        while (i > 0 && (out[i - 1] == ' ' || out[i - 1] == '\t')) i--;
    }
    out[i] = '\0';
}

int WinMainCRTStartup(void)
{
    HINSTANCE hInst = GetModuleHandleA(0);
    img_webp_decoder = img_webp;
    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = "JGImageViewerCls";
    RegisterClassA(&wc);

    HWND hwnd = CreateWindowExA(0, "JGImageViewerCls", "JG Image Viewer",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, WIN_W, WIN_H,
                                0, 0, hInst, 0);
    if (!hwnd) return 1;

    char argPath[MAX_PATH_LEN];
    parse_cmdline_path(GetCommandLineA(), argPath, sizeof(argPath));
    if (argPath[0]) load_image_file(argPath, 1);

    ShowWindow(hwnd, 5);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageA(&msg, 0, 0, 0))
    {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return 0;
}
