/*
 * webbrowser.c - JG Mini Web Browser Pro v3.0 (Standalone Windows 64-bit PE32+ .exe)
 *
 * Pure WinApps executable (zero browser bloat in OS kernel):
 *   - HTTPS (TLS 1.3 & TLS 1.2, X25519 + AES-128-GCM / ChaCha20-Poly1305 + SNI) via tls_client.c
 *   - HTTP/1.1 (DNS, 301/302/307/308 redirects, chunked transfer, Content-Encoding: gzip, GET & POST)
 *   - Multi-format Web Images (PNG w/ alpha, JPEG, GIF w/ LZW, BMP, Base64 data:image) via img_decode.c
 *   - Rich Inline-Span HTML5 + CSS Engine:
 *       Inline mixed-style runs (b/strong, i/em, u/ins, s/del, mark, code, kbd, span, a[href]),
 *       <style> tag/class/id CSS + inline style="", h1..h6, header/nav/article/section/aside/footer,
 *       blockquote, pre, ul/ol/li (nested), dl/dt/dd, table/caption/thead/tbody/tr/th/td,
 *       interactive <details>/<summary> accordions, <progress>/<meter> bars,
 *       rich <form> controls (text, password, checkbox, radio, select/option, textarea, submit/reset),
 *       clickable <img>, <meta http-equiv="refresh">, UTF-8 punctuation & HTML entities
 *   - Multi-tab (5 tabs), Back/Forward, Persistent Bookmarks (C:/bookmarks.txt),
 *     Find-in-Page (Ctrl+F), View Source (Ctrl+U), Dark/Light Theme, Open/Save, Clipboard
 */

#include "tls_client.h"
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

/* Win32 Constants */
#define WM_CREATE            0x0001
#define WM_DESTROY           0x0002
#define WM_PAINT             0x000F
#define WM_KEYDOWN           0x0100
#define WM_CHAR              0x0102
#define WM_TIMER             0x0113
#define WM_MOUSEMOVE         0x0200
#define WM_LBUTTONDOWN       0x0201
#define WM_LBUTTONUP         0x0202
#define WM_RBUTTONDOWN       0x0204

#define WS_OVERLAPPEDWINDOW  0x00CF0000U
#define WS_VISIBLE           0x10000000U
#define CW_USEDEFAULT        ((int)0x80000000)

#define SRCCOPY              0x00CC0020U
#define TRANSPARENT          1
#define CF_TEXT              1

#define GENERIC_READ         0x80000000U
#define GENERIC_WRITE        0x40000000U
#define CREATE_ALWAYS        2
#define OPEN_EXISTING        3
#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)

#define VK_BACK              0x08
#define VK_RETURN            0x0D
#define VK_CONTROL           0x11
#define VK_ESCAPE            0x1B
#define VK_PRIOR             0x21
#define VK_NEXT              0x22
#define VK_END               0x23
#define VK_HOME              0x24
#define VK_UP                0x26
#define VK_DOWN              0x28
#define VK_DELETE            0x2E
#define VK_F5                0x74
#define JG_KEY_HOME          0x93
#define JG_KEY_PAGEUP        0x95
#define JG_KEY_END           0x99
#define JG_KEY_PAGEDOWN      0x9B

#define AF_INET              2
#define SOCK_STREAM          1
#define FIONBIO              0x8004667EU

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
    const char* lpstrFilter; char* lpstrCustomFilter; DWORD nMaxCustFilter; DWORD nFilterIndex;
    char* lpstrFile; DWORD nMaxFile; char* lpstrFileTitle; DWORD nMaxFileTitle;
    const char* lpstrInitialDir; const char* lpstrTitle; DWORD Flags;
    WORD nFileOffset; WORD nFileExtension; const char* lpstrDefExt;
    LPARAM lCustData; void* lpfnHook; const char* lpTemplateName;
} OPENFILENAMEA;

typedef struct {
    DWORD biSize; int biWidth; int biHeight; WORD biPlanes; WORD biBitCount;
    DWORD biCompression; DWORD biSizeImage; int biXPelsPerMeter; int biYPelsPerMeter;
    DWORD biClrUsed; DWORD biClrImportant;
} BITMAPINFOHEADER;

typedef struct { BITMAPINFOHEADER bmiHeader; DWORD bmiColors[1]; } BITMAPINFO;
typedef struct { WORD sin_family; WORD sin_port; DWORD sin_addr; char sin_zero[8]; } SOCKADDR_IN;
typedef struct { char* h_name; char** h_aliases; short h_addrtype; short h_length; char** h_addr_list; } HOSTENT;

/* Win32 / GDI32 / ComDlg32 / Kernel32 / WS2_32 / MSVCRT Imports */
DLLIMP WORD    RegisterClassA(const WNDCLASSA* wc);
DLLIMP HWND    CreateWindowExA(DWORD ex, const char* cls, const char* name, DWORD style,
                               int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, void* param);
DLLIMP int     ShowWindow(HWND hwnd, int cmd);
DLLIMP int     UpdateWindow(HWND hwnd);
DLLIMP int     SetWindowTextA(HWND hwnd, const char* txt);
DLLIMP int     GetMessageA(MSG* msg, HWND hwnd, UINT fMin, UINT fMax);
DLLIMP int     TranslateMessage(const MSG* msg);
DLLIMP LRESULT DispatchMessageA(const MSG* msg);
DLLIMP LRESULT DefWindowProcA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
DLLIMP HDC     BeginPaint(HWND hwnd, PAINTSTRUCT* ps);
DLLIMP int     EndPaint(HWND hwnd, const PAINTSTRUCT* ps);
DLLIMP int     InvalidateRect(HWND hwnd, const RECT* rc, int erase);
DLLIMP int     FillRect(HDC hdc, const RECT* rc, HBRUSH hbr);
DLLIMP void    PostQuitMessage(int code);
DLLIMP int     MessageBoxA(HWND hwnd, const char* text, const char* cap, UINT type);
DLLIMP QWORD   SetTimer(HWND hwnd, QWORD id, UINT elapse, void* fn);
DLLIMP int     KillTimer(HWND hwnd, QWORD id);
DLLIMP short   GetKeyState(int vk);
DLLIMP int     OpenClipboard(HWND hwnd);
DLLIMP int     CloseClipboard(void);
DLLIMP int     EmptyClipboard(void);
DLLIMP HANDLE  SetClipboardData(UINT fmt, HANDLE hMem);
DLLIMP HANDLE  GetClipboardData(UINT fmt);

DLLIMP HDC     CreateCompatibleDC(HDC hdc);
DLLIMP HBITMAP CreateCompatibleBitmap(HDC hdc, int cx, int cy);
DLLIMP HGDIOBJ SelectObject(HDC hdc, HGDIOBJ obj);
DLLIMP int     DeleteObject(HGDIOBJ obj);
DLLIMP int     DeleteDC(HDC hdc);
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

DLLIMP int     GetOpenFileNameA(OPENFILENAMEA* ofn);
DLLIMP int     GetSaveFileNameA(OPENFILENAMEA* ofn);

DLLIMP HANDLE  CreateFileA(const char* name, DWORD acc, DWORD share, void* sec, DWORD disp, DWORD flg, HANDLE tmpl);
DLLIMP int     ReadFile(HANDLE h, void* buf, DWORD n, DWORD* rd, void* ov);
DLLIMP int     WriteFile(HANDLE h, const void* buf, DWORD n, DWORD* wr, void* ov);
DLLIMP int     CloseHandle(HANDLE h);
DLLIMP DWORD   GetFileSize(HANDLE h, DWORD* hi);
DLLIMP DWORD   GetTickCount(void);
DLLIMP void    Sleep(DWORD ms);
DLLIMP const char* GetCommandLineA(void);
DLLIMP void    ExitProcess(UINT code);

DLLIMP int      WSAStartup(WORD ver, void* data);
DLLIMP int      WSACleanup(void);
DLLIMP int      socket(int af, int type, int proto);
DLLIMP int      connect(int s, const void* name, int namelen);
DLLIMP int      send(int s, const char* buf, int len, int flags);
DLLIMP int      recv(int s, char* buf, int len, int flags);
DLLIMP int      closesocket(int s);
DLLIMP WORD     htons(WORD v);
DLLIMP DWORD    inet_addr(const char* cp);
DLLIMP int      ioctlsocket(int s, int cmd, DWORD* argp);
DLLIMP HOSTENT* gethostbyname(const char* name);

DLLIMP void*   malloc(size_t sz);
DLLIMP void*   calloc(size_t n, size_t sz);
DLLIMP void*   realloc(void* p, size_t sz);
DLLIMP void    free(void* p);
DLLIMP void*   memcpy(void* d, const void* s, size_t n);
DLLIMP void*   memmove(void* d, const void* s, size_t n);
DLLIMP void*   memset(void* d, int v, size_t n);
DLLIMP size_t  strlen(const char* s);
DLLIMP int     strcmp(const char* a, const char* b);
DLLIMP char*   strchr(const char* s, int c);
DLLIMP int     atoi(const char* s);
DLLIMP int     snprintf(char* buf, size_t cap, const char* fmt, ...);

/* ============================================================================
 * Browser Configuration & Rich Document Model
 * ============================================================================ */
#define WIN_W               900
#define WIN_H               600
#define CLIENT_W            896
#define CLIENT_H            570
#define CHAR_W              8
#define CHAR_H              16

#define MAX_TABS            5
#define MAX_URL             320
#define MAX_TITLE           64
#define MAX_LINES           1024
#define MAX_LINE_TEXT       104
#define MAX_SPANS_PER_LINE  12
#define MAX_LINKS           256
#define MAX_FORMS           32
#define MAX_FORM_OPTS       8
#define MAX_IMAGES          16
#define MAX_DETAILS         16
#define MAX_CSS_RULES       48
#define MAX_HIST_PER_TAB    24
#define MAX_GLOBAL_HIST     48
#define MAX_BOOKMARKS       24
#define HTTP_MAX_BODY       (384 * 1024)
#define HTTP_MAX_REDIRECTS  5

/* Line / Block Kinds */
enum {
    LK_TEXT = 0,
    LK_H1, LK_H2, LK_H3, LK_H4, LK_H5, LK_H6,
    LK_HR,
    LK_QUOTE,
    LK_CODE,
    LK_ASIDE,
    LK_HEADER,
    LK_NAV,
    LK_FOOTER,
    LK_TABLE_HDR,
    LK_TABLE_ROW,
    LK_FORM_CTRL,
    LK_IMAGE,
    LK_PROGRESS,
    LK_SUMMARY,
    LK_SPACER
};

/* Inline Style Bitflags */
#define SF_BOLD        0x01
#define SF_ITALIC      0x02
#define SF_UNDERLINE   0x04
#define SF_STRIKE      0x08
#define SF_MARK        0x10
#define SF_CODE        0x20
#define SF_KBD         0x40
#define SF_HAS_FG      0x80

/* Form Control Kinds */
enum {
    FC_TEXT = 0,
    FC_PASSWORD,
    FC_CHECKBOX,
    FC_RADIO,
    FC_SELECT,
    FC_TEXTAREA,
    FC_SUBMIT,
    FC_RESET
};

/* Focus Targets */
enum { FOC_NONE = 0, FOC_URL, FOC_FIND, FOC_FORM };

typedef struct {
    BYTE  start;      /* char index inside DOC_LINE.text */
    BYTE  len;
    BYTE  flags;      /* SF_* */
    BYTE  hasBg;
    DWORD fgColor;
    DWORD bgColor;
    short linkIdx;    /* -1 if none */
} DOC_SPAN;

typedef struct {
    char     text[MAX_LINE_TEXT];
    DOC_SPAN spans[MAX_SPANS_PER_LINE];
    BYTE     spanCount;
    BYTE     kind;
    BYTE     indent;       /* in chars */
    BYTE     align;        /* 0=left, 1=center, 2=right */
    BYTE     hasBg;
    DWORD    bgColor;
    short    formIdx;      /* -1 if none */
    short    imgIdx;       /* -1 if none */
    short    detailsIdx;   /* >=0 if inside or header of a <details> block */
    BYTE     isDetailsHdr; /* 1 if <summary> header line */
    short    progVal;      /* 0..100 for LK_PROGRESS / meter */
    BYTE     isMeter;
    short    yPos;
    short    height;
} DOC_LINE;

typedef struct { char href[MAX_URL]; } DOC_LINK;

typedef struct {
    BYTE  kind;       /* FC_* */
    BYTE  formGroup;
    BYTE  checked;    /* checkbox / radio */
    BYTE  isPost;
    char  action[MAX_URL];
    char  name[48];
    char  value[128];
    char  placeholder[48];
    char  label[48];
    char  opts[MAX_FORM_OPTS][32];
    int   optCount;
    int   optSel;
} DOC_FORM;

typedef struct {
    char  src[MAX_URL];
    char  alt[64];
    char  fmt[8];
    int   w, h;
    int   reqW, reqH;
    short linkIdx;
    BYTE* bgra;
} DOC_IMAGE;

typedef struct {
    char  selector[40]; /* "h1", ".note", "#hero" */
    BYTE  hasFg, hasBg, bold, underline, strike, align, hidden;
    DWORD fg, bg;
} CSS_RULE;

typedef struct {
    char      url[MAX_URL];
    char      title[MAX_TITLE];
    char      status[180];
    char      tlsInfo[48];
    int       tlsVer;
    char      headers[2048];
    char      contentType[64];
    int       httpStatus;

    char      hist[MAX_HIST_PER_TAB][MAX_URL];
    int       histCount;
    int       histPos;

    DOC_LINE* lines;
    int       lineCount;
    int       docHeight;
    int       scrollY;

    DOC_LINK* links;
    int       linkCount;

    DOC_FORM  forms[MAX_FORMS];
    int       formCount;

    DOC_IMAGE images[MAX_IMAGES];
    int       imageCount;

    BYTE      detailsOpen[MAX_DETAILS];
    int       detailsCount;

    BYTE*     rawBody;
    DWORD     rawLen;
    int       viewSource;
} TAB_STATE;

typedef struct { char title[32]; char url[MAX_URL]; } BOOKMARK_ITEM;
typedef struct { char title[48]; char url[MAX_URL]; } GLOBAL_HIST_ITEM;

typedef struct {
    DWORD chromeBg, tabBg, tabActiveBg, tabBorder, accent;
    DWORD toolbarBg, btnBg, btnText, inputBg, inputBorder, inputFocus, inputText;
    DWORD bmBarBg, bmPillBg, viewBg, viewBorder;
    DWORD textNormal, textMuted, h1Color, h2Color, h3Color, h4Color;
    DWORD linkColor, linkHover, hrColor;
    DWORD quoteBg, quoteBar, codeBg, codeText, markBg, markText, kbdBg, kbdBorder;
    DWORD asideBg, asideBar, headerBg, navBg, footerBg;
    DWORD tableHdrBg, tableRowAlt, tableBorder;
    DWORD findMatchBg, findMatchCur, statusBg, statusText, scrollTrack, scrollThumb;
} THEME;

/* ============================================================================
 * Global Application State
 * ============================================================================ */
static HWND       g_hwnd = 0;
static HDC        g_memDC = 0;
static HBITMAP    g_memBmp = 0;

static TAB_STATE* g_tabs[MAX_TABS];
static int        g_tabCount = 0;
static int        g_activeTab = 0;

static int        g_darkMode = 1;
static THEME      g_th;

static int        g_focus = FOC_NONE;
static char       g_urlEdit[MAX_URL];
static int        g_urlEditLen = 0;
static int        g_findOpen = 0;
static char       g_findQuery[64];
static int        g_findLen = 0;
static int        g_findCurLine = -1;
static int        g_findTotal = 0;
static int        g_activeFormIdx = -1;
static int        g_caretBlink = 1;
static int        g_hoverLinkIdx = -1;
static int        g_scrollDragging = 0;
static int        g_scrollDragOffY = 0;

static BOOKMARK_ITEM    g_bookmarks[MAX_BOOKMARKS];
static int              g_bookmarkCount = 0;
static GLOBAL_HIST_ITEM g_gHist[MAX_GLOBAL_HIST];
static int              g_gHistCount = 0;

static RECT g_rcTab[MAX_TABS], g_rcTabClose[MAX_TABS];
static RECT g_rcNewTab, g_rcThemeBtn;
static RECT g_rcBack, g_rcFwd, g_rcReload, g_rcHome, g_rcSecBadge;
static RECT g_rcUrlBox, g_rcGo, g_rcStar, g_rcFindBtn, g_rcSrcBtn, g_rcOpenBtn, g_rcSaveBtn;
static RECT g_rcBmPill[12];
static int  g_bmPillCount = 0;
static char g_bmPillUrl[12][MAX_URL];
static RECT g_rcFindBox, g_rcFindPrev, g_rcFindNext, g_rcFindClose;
static RECT g_rcView, g_rcScrollUp, g_rcScrollDown, g_rcScrollTrack, g_rcScrollThumb;

static void tab_navigate(TAB_STATE* t, const char* targetUrl, int pushHist);
static void tab_navigate_ex(TAB_STATE* t, const char* targetUrl, int pushHist, const char* postBody);
static void paint_all(void);

/* ============================================================================
 * String & Utility Helpers
 * ============================================================================ */
static int s_tolower(int c) { return (c >= 'A' && c <= 'Z') ? (c + 32) : c; }
static int s_isspace(int c) { return (c == ' ' || c == '\t' || c == '\r' || c == '\n'); }

static void s_copy(char* dst, const char* src, int cap)
{
    if (!dst || cap <= 0) return;
    if (!src) { dst[0] = '\0'; return; }
    int i = 0;
    while (i < cap - 1 && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static int s_istarts(const char* s, const char* p)
{
    if (!s || !p) return 0;
    while (*p)
    {
        if (s_tolower((unsigned char)*s) != s_tolower((unsigned char)*p)) return 0;
        s++; p++;
    }
    return 1;
}

static int s_ieq(const char* a, const char* b)
{
    if (!a || !b) return 0;
    while (*a && *b)
    {
        if (s_tolower((unsigned char)*a) != s_tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return (*a == '\0' && *b == '\0');
}

static const char* s_istrstr(const char* hay, const char* needle)
{
    if (!hay || !needle || !needle[0]) return 0;
    int nlen = (int)strlen(needle);
    for (const char* p = hay; *p; p++)
    {
        int i = 0;
        while (i < nlen && p[i] && s_tolower((unsigned char)p[i]) == s_tolower((unsigned char)needle[i])) i++;
        if (i == nlen) return p;
    }
    return 0;
}

static int pt_in(const RECT* r, int x, int y) { return (x >= r->left && x < r->right && y >= r->top && y < r->bottom); }
static void set_rc(RECT* r, int l, int t, int ri, int b) { r->left = l; r->top = t; r->right = ri; r->bottom = b; }

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_encode(const char* src, char* dst, int cap)
{
    static const char hx[] = "0123456789ABCDEF";
    int o = 0;
    for (int i = 0; src[i] && o < cap - 4; i++)
    {
        unsigned char c = (unsigned char)src[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~')
            dst[o++] = (char)c;
        else if (c == ' ') dst[o++] = '+';
        else { dst[o++] = '%'; dst[o++] = hx[(c >> 4) & 0xF]; dst[o++] = hx[c & 0xF]; }
    }
    dst[o] = '\0';
}

/* ============================================================================
 * Theme Setup (Dark Slate & Clean Paper Light)
 * ============================================================================ */
static void apply_theme(int dark)
{
    g_darkMode = dark;
    if (dark)
    {
        g_th.chromeBg     = RGB_W32(15, 23, 42);
        g_th.tabBg        = RGB_W32(26, 38, 62);
        g_th.tabActiveBg  = RGB_W32(36, 54, 88);
        g_th.tabBorder    = RGB_W32(58, 82, 122);
        g_th.accent       = RGB_W32(56, 189, 248);
        g_th.toolbarBg    = RGB_W32(30, 44, 72);
        g_th.btnBg        = RGB_W32(46, 68, 108);
        g_th.btnText      = RGB_W32(238, 246, 255);
        g_th.inputBg      = RGB_W32(14, 21, 36);
        g_th.inputBorder  = RGB_W32(72, 102, 148);
        g_th.inputFocus   = RGB_W32(56, 189, 248);
        g_th.inputText    = RGB_W32(242, 248, 255);
        g_th.bmBarBg      = RGB_W32(22, 34, 58);
        g_th.bmPillBg     = RGB_W32(36, 54, 88);
        g_th.viewBg       = RGB_W32(16, 23, 38);
        g_th.viewBorder   = RGB_W32(52, 76, 114);
        g_th.textNormal   = RGB_W32(224, 234, 248);
        g_th.textMuted    = RGB_W32(148, 168, 198);
        g_th.h1Color      = RGB_W32(110, 224, 255);
        g_th.h2Color      = RGB_W32(252, 211, 77);
        g_th.h3Color      = RGB_W32(134, 239, 172);
        g_th.h4Color      = RGB_W32(196, 181, 253);
        g_th.linkColor    = RGB_W32(86, 198, 255);
        g_th.linkHover    = RGB_W32(180, 238, 255);
        g_th.hrColor      = RGB_W32(64, 94, 142);
        g_th.quoteBg      = RGB_W32(24, 36, 58);
        g_th.quoteBar     = RGB_W32(56, 189, 248);
        g_th.codeBg       = RGB_W32(11, 16, 28);
        g_th.codeText     = RGB_W32(156, 236, 178);
        g_th.markBg       = RGB_W32(202, 138, 4);
        g_th.markText     = RGB_W32(255, 255, 255);
        g_th.kbdBg        = RGB_W32(42, 58, 90);
        g_th.kbdBorder    = RGB_W32(108, 136, 182);
        g_th.asideBg      = RGB_W32(28, 34, 62);
        g_th.asideBar     = RGB_W32(168, 85, 247);
        g_th.headerBg     = RGB_W32(22, 36, 64);
        g_th.navBg        = RGB_W32(26, 42, 72);
        g_th.footerBg     = RGB_W32(13, 19, 32);
        g_th.tableHdrBg   = RGB_W32(34, 54, 88);
        g_th.tableRowAlt  = RGB_W32(21, 31, 50);
        g_th.tableBorder  = RGB_W32(60, 86, 128);
        g_th.findMatchBg  = RGB_W32(120, 92, 20);
        g_th.findMatchCur = RGB_W32(180, 128, 16);
        g_th.statusBg     = RGB_W32(18, 28, 48);
        g_th.statusText   = RGB_W32(168, 204, 242);
        g_th.scrollTrack  = RGB_W32(20, 30, 50);
        g_th.scrollThumb  = RGB_W32(68, 102, 152);
    }
    else
    {
        g_th.chromeBg     = RGB_W32(218, 226, 238);
        g_th.tabBg        = RGB_W32(204, 214, 228);
        g_th.tabActiveBg  = RGB_W32(244, 247, 252);
        g_th.tabBorder    = RGB_W32(164, 178, 198);
        g_th.accent       = RGB_W32(29, 78, 216);
        g_th.toolbarBg    = RGB_W32(240, 244, 250);
        g_th.btnBg        = RGB_W32(224, 231, 242);
        g_th.btnText      = RGB_W32(22, 32, 48);
        g_th.inputBg      = RGB_W32(255, 255, 255);
        g_th.inputBorder  = RGB_W32(156, 172, 196);
        g_th.inputFocus   = RGB_W32(37, 99, 235);
        g_th.inputText    = RGB_W32(18, 26, 40);
        g_th.bmBarBg      = RGB_W32(232, 238, 246);
        g_th.bmPillBg     = RGB_W32(216, 226, 240);
        g_th.viewBg       = RGB_W32(252, 253, 255);
        g_th.viewBorder   = RGB_W32(176, 188, 206);
        g_th.textNormal   = RGB_W32(24, 34, 48);
        g_th.textMuted    = RGB_W32(96, 112, 134);
        g_th.h1Color      = RGB_W32(24, 68, 172);
        g_th.h2Color      = RGB_W32(162, 64, 18);
        g_th.h3Color      = RGB_W32(22, 118, 68);
        g_th.h4Color      = RGB_W32(109, 40, 217);
        g_th.linkColor    = RGB_W32(24, 92, 210);
        g_th.linkHover    = RGB_W32(12, 54, 152);
        g_th.hrColor      = RGB_W32(194, 204, 218);
        g_th.quoteBg      = RGB_W32(238, 244, 252);
        g_th.quoteBar     = RGB_W32(37, 99, 235);
        g_th.codeBg       = RGB_W32(236, 240, 246);
        g_th.codeText     = RGB_W32(22, 92, 54);
        g_th.markBg       = RGB_W32(254, 240, 138);
        g_th.markText     = RGB_W32(24, 34, 48);
        g_th.kbdBg        = RGB_W32(228, 234, 244);
        g_th.kbdBorder    = RGB_W32(148, 163, 184);
        g_th.asideBg      = RGB_W32(243, 238, 255);
        g_th.asideBar     = RGB_W32(126, 34, 206);
        g_th.headerBg     = RGB_W32(236, 242, 252);
        g_th.navBg        = RGB_W32(230, 238, 250);
        g_th.footerBg     = RGB_W32(238, 242, 248);
        g_th.tableHdrBg   = RGB_W32(222, 232, 246);
        g_th.tableRowAlt  = RGB_W32(242, 246, 252);
        g_th.tableBorder  = RGB_W32(176, 190, 210);
        g_th.findMatchBg  = RGB_W32(254, 240, 138);
        g_th.findMatchCur = RGB_W32(250, 204, 21);
        g_th.statusBg     = RGB_W32(226, 232, 242);
        g_th.statusText   = RGB_W32(38, 52, 74);
        g_th.scrollTrack  = RGB_W32(232, 236, 244);
        g_th.scrollThumb  = RGB_W32(148, 164, 188);
    }
}

/* ============================================================================
 * Bookmarks & Global History
 * ============================================================================ */
static void bm_add_entry(const char* title, const char* url)
{
    if (!url || !url[0] || g_bookmarkCount >= MAX_BOOKMARKS) return;
    for (int i = 0; i < g_bookmarkCount; i++) if (s_ieq(g_bookmarks[i].url, url)) return;
    s_copy(g_bookmarks[g_bookmarkCount].title, (title && title[0]) ? title : url, 32);
    s_copy(g_bookmarks[g_bookmarkCount].url, url, MAX_URL);
    g_bookmarkCount++;
}

static int bm_find(const char* url)
{
    for (int i = 0; i < g_bookmarkCount; i++) if (s_ieq(g_bookmarks[i].url, url)) return i;
    return -1;
}

static void bm_save_disk(void)
{
    HANDLE h = CreateFileA("C:/bookmarks.txt", GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    char line[384];
    for (int i = 0; i < g_bookmarkCount; i++)
    {
        int n = snprintf(line, sizeof(line), "%s|%s\n", g_bookmarks[i].title, g_bookmarks[i].url);
        if (n > 0) { DWORD wr = 0; WriteFile(h, line, (DWORD)n, &wr, 0); }
    }
    CloseHandle(h);
}

static void bm_load_disk(void)
{
    g_bookmarkCount = 0;
    bm_add_entry("Home",     "about:home");
    bm_add_entry("HTML5",    "about:demo");
    bm_add_entry("HTTPS:Ex", "https://example.com/");
    bm_add_entry("CERN",     "http://info.cern.ch/");
    bm_add_entry("NeverSSL", "http://neverssl.com/");
    bm_add_entry("Local",    "http://10.0.2.2:8080/");
    bm_add_entry("History",  "about:history");
    bm_add_entry("Headers",  "about:headers");

    HANDLE h = CreateFileA("C:/bookmarks.txt", GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD sz = GetFileSize(h, 0);
    if (sz > 0 && sz < 16384)
    {
        char* buf = (char*)malloc(sz + 1);
        if (buf)
        {
            DWORD rd = 0;
            if (ReadFile(h, buf, sz, &rd, 0) && rd > 0)
            {
                buf[rd] = '\0';
                g_bookmarkCount = 0;
                char* p = buf;
                while (*p && g_bookmarkCount < MAX_BOOKMARKS)
                {
                    char* nl = p;
                    while (*nl && *nl != '\n' && *nl != '\r') nl++;
                    char saved = *nl; *nl = '\0';
                    char* bar = strchr(p, '|');
                    if (bar && bar > p && bar[1]) { *bar = '\0'; bm_add_entry(p, bar + 1); }
                    if (!saved) break;
                    p = nl + 1;
                    while (*p == '\r' || *p == '\n') p++;
                }
                if (g_bookmarkCount == 0) { bm_add_entry("Home", "about:home"); bm_add_entry("HTML5", "about:demo"); }
            }
            free(buf);
        }
    }
    CloseHandle(h);
}

static void ghist_record(const char* title, const char* url)
{
    if (!url || !url[0]) return;
    if (g_gHistCount > 0 && strcmp(g_gHist[0].url, url) == 0)
    {
        if (title && title[0]) s_copy(g_gHist[0].title, title, 48);
        return;
    }
    int move = (g_gHistCount < MAX_GLOBAL_HIST) ? g_gHistCount : (MAX_GLOBAL_HIST - 1);
    if (move > 0) memmove(&g_gHist[1], &g_gHist[0], (size_t)move * sizeof(GLOBAL_HIST_ITEM));
    s_copy(g_gHist[0].title, (title && title[0]) ? title : url, 48);
    s_copy(g_gHist[0].url, url, MAX_URL);
    if (g_gHistCount < MAX_GLOBAL_HIST) g_gHistCount++;
}

/* ============================================================================
 * HTTP/1.1 + HTTPS (TLS 1.3 / TLS 1.2) + Gzip Engine
 * ============================================================================ */
typedef struct {
    int   statusCode;
    int   tlsVer;
    char  tlsInfo[48];
    char  contentType[64];
    char  location[MAX_URL];
    char  finalUrl[MAX_URL];
    char  headers[2048];
    char  errorMsg[180];
    BYTE* body;
    DWORD bodyLen;
} HTTP_RESP;

static int parse_url(const char* url, int* isHttps, char* host, int hostCap, WORD* port, char* path, int pathCap)
{
    const char* p = url;
    *isHttps = 0;
    if (s_istarts(p, "https://")) { *isHttps = 1; p += 8; }
    else if (s_istarts(p, "http://")) { p += 7; }

    int hi = 0;
    WORD pt = *isHttps ? 443 : 80;
    while (*p && *p != '/' && *p != ':' && *p != '?' && *p != '#')
    {
        if (hi < hostCap - 1) host[hi++] = *p;
        p++;
    }
    host[hi] = '\0';
    if (hi == 0) return 0;

    if (*p == ':')
    {
        p++;
        DWORD pv = 0;
        while (*p >= '0' && *p <= '9') { pv = pv * 10 + (DWORD)(*p - '0'); p++; }
        if (pv > 0 && pv <= 65535) pt = (WORD)pv;
    }
    *port = pt;

    if (*p == '/')
    {
        int pi = 0;
        while (*p && *p != '#' && pi < pathCap - 1) path[pi++] = *p++;
        path[pi] = '\0';
    }
    else if (*p == '?')
    {
        int pi = 0;
        if (pathCap > 1) path[pi++] = '/';
        while (*p && *p != '#' && pi < pathCap - 1) path[pi++] = *p++;
        path[pi] = '\0';
    }
    else s_copy(path, "/", pathCap);
    return 1;
}

static void resolve_rel_url(const char* baseUrl, const char* href, char* out, int cap)
{
    if (!href || !href[0]) { s_copy(out, baseUrl, cap); return; }
    if (s_istarts(href, "http://") || s_istarts(href, "https://") ||
        s_istarts(href, "about:") || s_istarts(href, "file://") || s_istarts(href, "data:"))
    {
        s_copy(out, href, cap);
        return;
    }
    int isHttps = 0;
    char host[128], path[256];
    WORD port = 80;
    if (parse_url(baseUrl, &isHttps, host, sizeof(host), &port, path, sizeof(path)))
    {
        const char* sch = isHttps ? "https" : "http";
        WORD defPort = isHttps ? 443 : 80;
        if (href[0] == '/' && href[1] == '/')
        {
            snprintf(out, (size_t)cap, "%s:%s", sch, href);
            return;
        }
        if (href[0] == '/')
        {
            if (port == defPort) snprintf(out, (size_t)cap, "%s://%s%s", sch, host, href);
            else snprintf(out, (size_t)cap, "%s://%s:%d%s", sch, host, (int)port, href);
            return;
        }
        char dir[256];
        s_copy(dir, path, sizeof(dir));
        char* q = strchr(dir, '?'); if (q) *q = '\0';
        char* slash = 0;
        for (char* c = dir; *c; c++) if (*c == '/') slash = c;
        if (slash) slash[1] = '\0'; else s_copy(dir, "/", sizeof(dir));

        const char* rel = href;
        if (rel[0] == '.' && rel[1] == '/') rel += 2;
        if (port == defPort) snprintf(out, (size_t)cap, "%s://%s%s%s", sch, host, dir, rel);
        else snprintf(out, (size_t)cap, "%s://%s:%d%s%s", sch, host, (int)port, dir, rel);
        return;
    }
    s_copy(out, href, cap);
}

static DWORD decode_chunked_inplace(BYTE* buf, DWORD len)
{
    DWORD r = 0, w = 0;
    while (r < len)
    {
        DWORD chunkSz = 0;
        int hasDigit = 0;
        while (r < len && buf[r] != '\r' && buf[r] != '\n' && buf[r] != ';')
        {
            int hv = hex_val((char)buf[r++]);
            if (hv >= 0) { chunkSz = (chunkSz << 4) | (DWORD)hv; hasDigit = 1; }
        }
        while (r < len && buf[r] != '\n') r++;
        if (r < len && buf[r] == '\n') r++;
        if (!hasDigit || chunkSz == 0) break;
        if (r + chunkSz > len) chunkSz = len - r;
        if (w != r) memmove(buf + w, buf + r, chunkSz);
        w += chunkSz; r += chunkSz;
        if (r < len && buf[r] == '\r') r++;
        if (r < len && buf[r] == '\n') r++;
    }
    buf[w] = '\0';
    return w;
}

/* TLS_IO Winsock2 Non-Blocking Callbacks */
static int ws_tls_send(void* ctx, const tls_u8* buf, int len)
{
    int fd = *(int*)ctx;
    int sent = 0;
    DWORD start = GetTickCount();
    while (sent < len)
    {
        int r = send(fd, (const char*)(buf + sent), len - sent, 0);
        if (r > 0) sent += r;
        else if (r < 0) return -1;
        else
        {
            if (GetTickCount() - start >= 5000U) return -1;
            Sleep(2);
        }
    }
    return sent;
}

static int ws_tls_recv(void* ctx, tls_u8* buf, int len, tls_u32 timeoutMs)
{
    int fd = *(int*)ctx;
    DWORD start = GetTickCount();
    while (1)
    {
        int r = recv(fd, (char*)buf, len, 0);
        if (r > 0) return r;
        if (r < 0) return -1;
        if (GetTickCount() - start >= timeoutMs) return -1;
        Sleep(4);
    }
}

static tls_u32 ws_tls_tick(void) { return (tls_u32)GetTickCount(); }

static int http_fetch_once(const char* url, const char* postBody, HTTP_RESP* resp, DWORD timeoutMs)
{
    int isHttps = 0;
    char host[128], path[256];
    WORD port = 80;
    if (!parse_url(url, &isHttps, host, sizeof(host), &port, path, sizeof(path)))
    {
        s_copy(resp->errorMsg, "Invalid URL format (expected http:// or https://)", sizeof(resp->errorMsg));
        return 0;
    }

    DWORD ip4 = inet_addr(host);
    if (ip4 == 0xFFFFFFFFU)
    {
        HOSTENT* he = gethostbyname(host);
        if (!he || !he->h_addr_list || !he->h_addr_list[0])
        {
            snprintf(resp->errorMsg, sizeof(resp->errorMsg), "DNS lookup failed for '%s'", host);
            return 0;
        }
        memcpy(&ip4, he->h_addr_list[0], 4);
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { s_copy(resp->errorMsg, "TCP socket() failed", sizeof(resp->errorMsg)); return 0; }

    SOCKADDR_IN sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    sa.sin_addr = ip4;

    if (connect(fd, &sa, (int)sizeof(sa)) != 0)
    {
        closesocket(fd);
        snprintf(resp->errorMsg, sizeof(resp->errorMsg), "TCP connect failed: %s:%d", host, (int)port);
        return 0;
    }

    DWORD nb = 1;
    ioctlsocket(fd, (int)FIONBIO, &nb);

    TLS_CONN* tls = 0;
    if (isHttps)
    {
        TLS_IO io = { ws_tls_send, ws_tls_recv, ws_tls_tick, &fd };
        tls = tls_connect(&io, host, timeoutMs, resp->errorMsg, sizeof(resp->errorMsg));
        if (!tls) { closesocket(fd); return 0; }
        resp->tlsVer = tls_get_version(tls);
        s_copy(resp->tlsInfo, tls_get_info(tls), sizeof(resp->tlsInfo));
    }

    /* Build HTTP/1.1 GET or POST Request */
    char* req = (char*)malloc(2048);
    if (!req) { if (tls) tls_close(tls); closesocket(fd); return 0; }
    WORD defPort = isHttps ? 443 : 80;
    char hostHdr[160];
    if (port == defPort) s_copy(hostHdr, host, sizeof(hostHdr));
    else snprintf(hostHdr, sizeof(hostHdr), "%s:%d", host, (int)port);

    int reqLen = 0;
    if (postBody)
    {
        int pbLen = (int)strlen(postBody);
        reqLen = snprintf(req, 2048,
            "POST %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: JG-MiniBrowser-PE64/3.0\r\n"
            "Accept: text/html,image/png,image/jpeg,image/gif,image/bmp,*/*\r\n"
            "Accept-Encoding: gzip, identity\r\n"
            "Content-Type: application/x-www-form-urlencoded\r\n"
            "Content-Length: %d\r\nConnection: close\r\n\r\n%s",
            path, hostHdr, pbLen, postBody);
    }
    else
    {
        reqLen = snprintf(req, 2048,
            "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: JG-MiniBrowser-PE64/3.0\r\n"
            "Accept: text/html,image/png,image/jpeg,image/gif,image/bmp,*/*\r\n"
            "Accept-Encoding: gzip, identity\r\nConnection: close\r\n\r\n",
            path, hostHdr);
    }

    int sendOk = 0;
    if (tls) sendOk = (tls_write(tls, (const tls_u8*)req, reqLen) == reqLen);
    else sendOk = (ws_tls_send(&fd, (const tls_u8*)req, reqLen) == reqLen);
    free(req);

    if (!sendOk)
    {
        if (tls) tls_close(tls);
        closesocket(fd);
        s_copy(resp->errorMsg, "Failed sending HTTP(S) request", sizeof(resp->errorMsg));
        return 0;
    }

    DWORD cap = HTTP_MAX_BODY + 8192;
    BYTE* raw = (BYTE*)malloc(cap + 1);
    if (!raw)
    {
        if (tls) tls_close(tls);
        closesocket(fd);
        s_copy(resp->errorMsg, "Out of memory allocating response buffer", sizeof(resp->errorMsg));
        return 0;
    }

    DWORD total = 0;
    DWORD startTick = GetTickCount(), lastDataTick = startTick;
    int contentLen = -1;
    DWORD headerEnd = 0;

    while (total < cap)
    {
        int r;
        if (tls)
        {
            DWORD now = GetTickCount();
            DWORD rem = (now - startTick < timeoutMs) ? (timeoutMs - (now - startTick)) : 100;
            if (total > 0 && rem > 1500) rem = 1500;
            r = tls_read(tls, raw + total, (int)(cap - total), rem);
            if (r <= 0) break;
        }
        else
        {
            r = recv(fd, (char*)(raw + total), (int)(cap - total), 0);
            if (r < 0) break;
            if (r == 0)
            {
                DWORD now = GetTickCount();
                if ((now - startTick) >= timeoutMs) break;
                if (total > 0 && (now - lastDataTick) >= 1100) break;
                Sleep(5);
                continue;
            }
        }

        total += (DWORD)r;
        lastDataTick = GetTickCount();
        raw[total] = '\0';

        if (headerEnd == 0 && total >= 4)
        {
            for (DWORD i = 0; i + 3 < total; i++)
            {
                if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n')
                {
                    headerEnd = i + 4;
                    for (DWORD j = 0; j < headerEnd; j++)
                    {
                        if (s_istarts((const char*)(raw + j), "Content-Length:"))
                        {
                            const char* vp = (const char*)(raw + j + 15);
                            while (*vp == ' ' || *vp == '\t') vp++;
                            contentLen = atoi(vp);
                            break;
                        }
                    }
                    break;
                }
            }
        }
        if (headerEnd > 0 && contentLen >= 0 && total >= headerEnd + (DWORD)contentLen) break;
    }

    if (tls) tls_close(tls);
    closesocket(fd);

    if (total == 0)
    {
        free(raw);
        s_copy(resp->errorMsg, "No response from server (timeout)", sizeof(resp->errorMsg));
        return 0;
    }
    raw[total] = '\0';

    if (headerEnd > 0)
    {
        DWORD hcopy = (headerEnd < sizeof(resp->headers) - 1) ? headerEnd : (sizeof(resp->headers) - 1);
        memcpy(resp->headers, raw, hcopy);
        resp->headers[hcopy] = '\0';
    }

    const char* sp = (const char*)raw;
    while (*sp && *sp != ' ' && *sp != '\r') sp++;
    while (*sp == ' ') sp++;
    resp->statusCode = atoi(sp);

    int isChunked = 0, isGzip = 0;
    if (headerEnd > 0)
    {
        DWORD pos = 0;
        while (pos < headerEnd)
        {
            DWORD lineEnd = pos;
            while (lineEnd < headerEnd && raw[lineEnd] != '\r' && raw[lineEnd] != '\n') lineEnd++;
            const char* line = (const char*)(raw + pos);
            DWORD lsz = lineEnd - pos;

            if (lsz > 13 && s_istarts(line, "Content-Type:"))
            {
                const char* v = line + 13;
                while (v < line + lsz && (*v == ' ' || *v == '\t')) v++;
                int ci = 0;
                while (v < line + lsz && ci < (int)sizeof(resp->contentType) - 1) resp->contentType[ci++] = *v++;
                resp->contentType[ci] = '\0';
            }
            else if (lsz > 9 && s_istarts(line, "Location:"))
            {
                const char* v = line + 9;
                while (v < line + lsz && (*v == ' ' || *v == '\t')) v++;
                int li = 0;
                while (v < line + lsz && li < (int)sizeof(resp->location) - 1) resp->location[li++] = *v++;
                resp->location[li] = '\0';
            }
            else if (lsz > 18 && s_istarts(line, "Transfer-Encoding:"))
            {
                for (DWORD k = 18; k + 7 <= lsz; k++)
                    if (s_istarts(line + k, "chunked")) { isChunked = 1; break; }
            }
            else if (lsz > 17 && s_istarts(line, "Content-Encoding:"))
            {
                for (DWORD k = 17; k + 4 <= lsz; k++)
                    if (s_istarts(line + k, "gzip")) { isGzip = 1; break; }
            }
            pos = lineEnd;
            while (pos < headerEnd && (raw[pos] == '\r' || raw[pos] == '\n')) pos++;
        }
    }

    DWORD bodyOff = headerEnd;
    DWORD bodyLen = (total > bodyOff) ? (total - bodyOff) : 0;
    if (bodyLen > HTTP_MAX_BODY) bodyLen = HTTP_MAX_BODY;

    BYTE* body = (BYTE*)malloc(bodyLen + 1);
    if (!body) { free(raw); s_copy(resp->errorMsg, "OOM storing body", sizeof(resp->errorMsg)); return 0; }
    if (bodyLen > 0) memcpy(body, raw + bodyOff, bodyLen);
    body[bodyLen] = '\0';
    free(raw);

    if (isChunked && bodyLen > 0) bodyLen = decode_chunked_inplace(body, bodyLen);
    if (isGzip && bodyLen > 18)
    {
        img_u8* dec = 0; img_u32 decLen = 0;
        if (img_gzip_decompress(body, bodyLen, &dec, &decLen, HTTP_MAX_BODY))
        {
            BYTE* nb = (BYTE*)realloc(dec, decLen + 1);
            if (nb) { nb[decLen] = '\0'; free(body); body = nb; bodyLen = decLen; }
            else free(dec);
        }
    }

    resp->body = body;
    resp->bodyLen = bodyLen;
    return 1;
}

static int http_fetch(const char* url, const char* postBody, HTTP_RESP* resp, DWORD timeoutMs)
{
    char cur[MAX_URL];
    s_copy(cur, url, sizeof(cur));
    const char* curPost = postBody;

    for (int hop = 0; hop <= HTTP_MAX_REDIRECTS; hop++)
    {
        memset(resp, 0, sizeof(HTTP_RESP));
        s_copy(resp->finalUrl, cur, sizeof(resp->finalUrl));

        if (!http_fetch_once(cur, curPost, resp, timeoutMs)) return 0;

        if ((resp->statusCode == 301 || resp->statusCode == 302 || resp->statusCode == 303 ||
             resp->statusCode == 307 || resp->statusCode == 308) && resp->location[0])
        {
            char nextUrl[MAX_URL];
            resolve_rel_url(cur, resp->location, nextUrl, sizeof(nextUrl));
            if (resp->body) { free(resp->body); resp->body = 0; }
            s_copy(cur, nextUrl, sizeof(cur));
            if (resp->statusCode == 301 || resp->statusCode == 302 || resp->statusCode == 303)
                curPost = 0;
            continue;
        }
        return 1;
    }
    s_copy(resp->errorMsg, "Too many HTTP(S) redirects", sizeof(resp->errorMsg));
    return 0;
}

/* ============================================================================
 * Image Loader (HTTP / HTTPS / file:// / data:image;base64 / about:banner)
 * ============================================================================ */
static void make_demo_banner(DOC_IMAGE* img)
{
    int w = 380, h = 68;
    BYTE* px = (BYTE*)malloc((size_t)w * (size_t)h * 4);
    if (!px) return;
    for (int y = 0; y < h; y++)
    {
        for (int x = 0; x < w; x++)
        {
            int r = 16 + (x * 58) / w;
            int g = 56 + (y * 102) / h;
            int b = 148 + ((x + y) * 85) / (w + h);
            if (((x + y * 2) % 34) < 3) { r += 26; g += 40; b += 30; }
            if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255;
            BYTE* p = px + ((size_t)y * w + x) * 4;
            p[0] = (BYTE)b; p[1] = (BYTE)g; p[2] = (BYTE)r; p[3] = 255;
        }
    }
    img->w = w; img->h = h; img->bgra = px;
    s_copy(img->fmt, "GEN", sizeof(img->fmt));
}

static void load_inline_image(TAB_STATE* t, int imgIdx)
{
    DOC_IMAGE* im = &t->images[imgIdx];
    const char* fmt = "?";

    if (s_ieq(im->src, "about:banner")) { make_demo_banner(im); return; }

    /* data:image/...;base64,... */
    if (s_istarts(im->src, "data:"))
    {
        const char* comma = strchr(im->src, ',');
        if (comma && s_istrstr(im->src, ";base64"))
        {
            img_u8* raw = 0; img_u32 rawLen = 0;
            if (img_base64_decode(comma + 1, (img_u32)strlen(comma + 1), &raw, &rawLen))
            {
                if (img_decode_any(raw, rawLen, 1024, g_th.viewBg, &im->w, &im->h, &im->bgra, &fmt))
                    s_copy(im->fmt, fmt, sizeof(im->fmt));
                free(raw);
            }
        }
        return;
    }

    if (s_istarts(im->src, "file://"))
    {
        HANDLE h = CreateFileA(im->src + 7, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
        if (h != INVALID_HANDLE_VALUE)
        {
            DWORD sz = GetFileSize(h, 0);
            if (sz > 8 && sz <= HTTP_MAX_BODY)
            {
                BYTE* buf = (BYTE*)malloc(sz);
                if (buf)
                {
                    DWORD rd = 0;
                    if (ReadFile(h, buf, sz, &rd, 0) && rd > 8)
                    {
                        if (img_decode_any(buf, rd, 1024, g_th.viewBg, &im->w, &im->h, &im->bgra, &fmt))
                            s_copy(im->fmt, fmt, sizeof(im->fmt));
                    }
                    free(buf);
                }
            }
            CloseHandle(h);
        }
        return;
    }

    if (s_istarts(im->src, "http://") || s_istarts(im->src, "https://"))
    {
        HTTP_RESP* r = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
        if (r)
        {
            if (http_fetch(im->src, 0, r, 3500) && r->body && r->bodyLen > 8)
            {
                if (img_decode_any(r->body, r->bodyLen, 1024, g_th.viewBg, &im->w, &im->h, &im->bgra, &fmt))
                    s_copy(im->fmt, fmt, sizeof(im->fmt));
            }
            if (r->body) free(r->body);
            free(r);
        }
    }
}

/* ============================================================================
 * CSS Parser (<style> Rules + Inline style="" + Colors)
 * ============================================================================ */
static int parse_css_color(const char* val, DWORD* outCol)
{
    while (*val == ' ' || *val == '\t') val++;
    if (*val == '#')
    {
        val++;
        int d[6], n = 0;
        while (n < 6) { int hv = hex_val(val[n]); if (hv < 0) break; d[n++] = hv; }
        if (n == 6) { *outCol = RGB_W32((d[0]<<4)|d[1], (d[2]<<4)|d[3], (d[4]<<4)|d[5]); return 1; }
        if (n == 3) { *outCol = RGB_W32((d[0]<<4)|d[0], (d[1]<<4)|d[1], (d[2]<<4)|d[2]); return 1; }
        return 0;
    }
    if (s_istarts(val, "rgb("))
    {
        const char* p = val + 4;
        int r = atoi(p); p = strchr(p, ','); if (!p) return 0; p++;
        int g = atoi(p); p = strchr(p, ','); if (!p) return 0; p++;
        int b = atoi(p);
        *outCol = RGB_W32(r & 255, g & 255, b & 255);
        return 1;
    }
    static const struct { const char* name; BYTE r, g, b; } named[] = {
        { "red", 239,68,68 }, { "crimson", 220,38,38 }, { "green", 34,197,94 }, { "emerald", 16,185,129 },
        { "blue", 59,130,246 }, { "navy", 30,58,138 }, { "skyblue", 56,189,248 }, { "orange", 249,115,22 },
        { "yellow", 250,204,21 }, { "gold", 245,180,40 }, { "cyan", 34,211,238 }, { "teal", 20,184,166 },
        { "purple", 168,85,247 }, { "violet", 139,92,246 }, { "pink", 236,72,153 }, { "magenta", 217,70,239 },
        { "white", 248,250,252 }, { "black", 15,23,42 }, { "gray", 148,163,184 }, { "grey", 148,163,184 },
        { "silver", 203,213,225 }, { "lime", 132,204,22 }, { "coral", 251,113,133 }, { "aqua", 34,211,238 }
    };
    for (int i = 0; i < (int)(sizeof(named) / sizeof(named[0])); i++)
        if (s_istarts(val, named[i].name)) { *outCol = RGB_W32(named[i].r, named[i].g, named[i].b); return 1; }
    return 0;
}

static void parse_css_decls(const char* decls, CSS_RULE* r)
{
    const char* p = decls;
    while (*p)
    {
        while (*p == ' ' || *p == ';' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (!*p) break;
        if (s_istarts(p, "background-color:") || s_istarts(p, "background:"))
        {
            const char* c = strchr(p, ':');
            if (c && parse_css_color(c + 1, &r->bg)) r->hasBg = 1;
        }
        else if (s_istarts(p, "color:"))
        {
            if (parse_css_color(p + 6, &r->fg)) r->hasFg = 1;
        }
        else if (s_istarts(p, "font-weight:"))
        {
            const char* v = p + 12; while (*v == ' ') v++;
            if (s_istarts(v, "bold") || atoi(v) >= 600) r->bold = 1;
        }
        else if (s_istarts(p, "text-decoration:"))
        {
            const char* v = p + 16; while (*v == ' ') v++;
            if (s_istarts(v, "underline")) r->underline = 1;
            else if (s_istarts(v, "line-through")) r->strike = 1;
        }
        else if (s_istarts(p, "text-align:"))
        {
            const char* v = p + 11; while (*v == ' ') v++;
            if (s_istarts(v, "center")) r->align = 1;
            else if (s_istarts(v, "right")) r->align = 2;
        }
        else if (s_istarts(p, "display:"))
        {
            const char* v = p + 8; while (*v == ' ') v++;
            if (s_istarts(v, "none")) r->hidden = 1;
        }
        while (*p && *p != ';') p++;
    }
}

static void parse_stylesheet(const char* css, DWORD len, CSS_RULE* rules, int* ruleCount)
{
    DWORD i = 0;
    while (i < len && *ruleCount < MAX_CSS_RULES)
    {
        while (i < len && s_isspace(css[i])) i++;
        if (i + 1 < len && css[i] == '/' && css[i + 1] == '*')
        {
            i += 2;
            while (i + 1 < len && !(css[i] == '*' && css[i + 1] == '/')) i++;
            i += 2;
            continue;
        }
        DWORD selStart = i;
        while (i < len && css[i] != '{' && css[i] != '}') i++;
        if (i >= len || css[i] != '{') { i++; continue; }
        DWORD selEnd = i;
        i++; /* skip '{' */
        DWORD bodyStart = i;
        while (i < len && css[i] != '}') i++;
        DWORD bodyEnd = i;
        if (i < len) i++;

        /* Trim selector */
        while (selStart < selEnd && s_isspace(css[selStart])) selStart++;
        while (selEnd > selStart && s_isspace(css[selEnd - 1])) selEnd--;
        if (selEnd <= selStart || bodyEnd <= bodyStart) continue;

        char declBuf[256];
        DWORD blen = bodyEnd - bodyStart;
        if (blen >= sizeof(declBuf)) blen = sizeof(declBuf) - 1;
        memcpy(declBuf, css + bodyStart, blen);
        declBuf[blen] = '\0';

        /* Split comma-separated selectors */
        DWORD sp = selStart;
        while (sp < selEnd && *ruleCount < MAX_CSS_RULES)
        {
            DWORD sc = sp;
            while (sc < selEnd && css[sc] != ',') sc++;
            DWORD a = sp, b = sc;
            while (a < b && s_isspace(css[a])) a++;
            while (b > a && s_isspace(css[b - 1])) b--;
            if (b > a && (b - a) < 38)
            {
                CSS_RULE* r = &rules[(*ruleCount)++];
                memset(r, 0, sizeof(CSS_RULE));
                for (DWORD k = 0; k < b - a; k++) r->selector[k] = (char)s_tolower((unsigned char)css[a + k]);
                r->selector[b - a] = '\0';
                parse_css_decls(declBuf, r);
            }
            sp = (sc < selEnd) ? (sc + 1) : selEnd;
        }
    }
}

static int extract_attr(const char* tag, const char* attrName, char* out, int cap)
{
    int nlen = (int)strlen(attrName);
    const char* p = tag;
    while (*p)
    {
        while (*p && !s_isspace(*p)) p++;
        while (*p && s_isspace(*p)) p++;
        if (!*p) break;
        if (s_istarts(p, attrName))
        {
            const char* q = p + nlen;
            while (*q == ' ' || *q == '\t') q++;
            if (*q == '=')
            {
                q++;
                while (*q == ' ' || *q == '\t') q++;
                char quote = 0;
                if (*q == '"' || *q == '\'') quote = *q++;
                int i = 0;
                while (*q && (quote ? (*q != quote) : (!s_isspace(*q) && *q != '>' && *q != '/')) && i < cap - 1)
                    out[i++] = *q++;
                out[i] = '\0';
                return 1;
            }
            else if (s_isspace(*q) || *q == '/' || *q == '\0')
            {
                s_copy(out, "1", cap);
                return 1; /* boolean attribute like checked, open, selected */
            }
        }
    }
    out[0] = '\0';
    return 0;
}

static void match_css_for_tag(const CSS_RULE* rules, int ruleCount, const char* tname, const char* tag, CSS_RULE* out)
{
    memset(out, 0, sizeof(CSS_RULE));
    char cls[64], id[48], sty[256], alignA[16], bgA[32], colA[32];
    extract_attr(tag, "class", cls, sizeof(cls));
    extract_attr(tag, "id", id, sizeof(id));

    for (int i = 0; i < ruleCount; i++)
    {
        const CSS_RULE* r = &rules[i];
        int match = 0;
        if (r->selector[0] == '.' && cls[0])
        {
            if (s_istrstr(cls, r->selector + 1)) match = 1;
        }
        else if (r->selector[0] == '#' && id[0])
        {
            if (s_ieq(id, r->selector + 1)) match = 1;
        }
        else if (s_ieq(tname, r->selector))
        {
            match = 1;
        }
        if (match)
        {
            if (r->hasFg)     { out->hasFg = 1; out->fg = r->fg; }
            if (r->hasBg)     { out->hasBg = 1; out->bg = r->bg; }
            if (r->bold)      out->bold = 1;
            if (r->underline) out->underline = 1;
            if (r->strike)    out->strike = 1;
            if (r->align)     out->align = r->align;
            if (r->hidden)    out->hidden = 1;
        }
    }
    if (extract_attr(tag, "style", sty, sizeof(sty))) parse_css_decls(sty, out);
    if (extract_attr(tag, "color", colA, sizeof(colA)) && parse_css_color(colA, &out->fg)) out->hasFg = 1;
    if (extract_attr(tag, "bgcolor", bgA, sizeof(bgA)) && parse_css_color(bgA, &out->bg)) out->hasBg = 1;
    if (extract_attr(tag, "align", alignA, sizeof(alignA)))
    {
        if (s_ieq(alignA, "center")) out->align = 1;
        else if (s_ieq(alignA, "right")) out->align = 2;
    }
}

/* ============================================================================
 * Tab Management & Rich Inline-Span HTML5 Parser / Layout Engine
 * ============================================================================ */
static void tab_free_images(TAB_STATE* t)
{
    for (int i = 0; i < t->imageCount; i++)
        if (t->images[i].bgra) { free(t->images[i].bgra); t->images[i].bgra = 0; }
    t->imageCount = 0;
}

static TAB_STATE* tab_create(void)
{
    TAB_STATE* t = (TAB_STATE*)calloc(1, sizeof(TAB_STATE));
    if (!t) return 0;
    t->lines = (DOC_LINE*)calloc(MAX_LINES, sizeof(DOC_LINE));
    t->links = (DOC_LINK*)calloc(MAX_LINKS, sizeof(DOC_LINK));
    if (!t->lines || !t->links)
    {
        if (t->lines) free(t->lines);
        if (t->links) free(t->links);
        free(t); return 0;
    }
    t->histPos = -1;
    s_copy(t->title, "New Tab", sizeof(t->title));
    return t;
}

static void tab_destroy(TAB_STATE* t)
{
    if (!t) return;
    tab_free_images(t);
    if (t->rawBody) free(t->rawBody);
    if (t->lines) free(t->lines);
    if (t->links) free(t->links);
    free(t);
}

static void doc_compute_layout(TAB_STATE* t)
{
    int y = 10;
    for (int i = 0; i < t->lineCount; i++)
    {
        DOC_LINE* ln = &t->lines[i];
        /* Collapse lines belonging to a closed <details> block (keep its <summary> visible!) */
        if (ln->detailsIdx >= 0 && ln->detailsIdx < MAX_DETAILS &&
            !ln->isDetailsHdr && !t->detailsOpen[ln->detailsIdx])
        {
            ln->yPos = (short)y;
            ln->height = 0;
            continue;
        }
        ln->yPos = (short)y;
        int h = 21;
        if (ln->kind == LK_H1) h = 30;
        else if (ln->kind == LK_H2) h = 26;
        else if (ln->kind == LK_H3 || ln->kind == LK_H4) h = 23;
        else if (ln->kind == LK_H5 || ln->kind == LK_H6) h = 21;
        else if (ln->kind == LK_HR) h = 14;
        else if (ln->kind == LK_SPACER) h = 9;
        else if (ln->kind == LK_FORM_CTRL)
        {
            if (ln->formIdx >= 0 && ln->formIdx < t->formCount && t->forms[ln->formIdx].kind == FC_TEXTAREA)
                h = 56;
            else
                h = 32;
        }
        else if (ln->kind == LK_PROGRESS) h = 28;
        else if (ln->kind == LK_SUMMARY) h = 26;
        else if (ln->kind == LK_TABLE_HDR || ln->kind == LK_TABLE_ROW) h = 24;
        else if (ln->kind == LK_IMAGE)
        {
            if (ln->imgIdx >= 0 && ln->imgIdx < t->imageCount && t->images[ln->imgIdx].bgra)
            {
                int ih = t->images[ln->imgIdx].reqH > 0 ? t->images[ln->imgIdx].reqH : t->images[ln->imgIdx].h;
                int iw = t->images[ln->imgIdx].reqW > 0 ? t->images[ln->imgIdx].reqW : t->images[ln->imgIdx].w;
                if (iw > 780) { ih = (ih * 780) / iw; }
                if (ih > 260) ih = 260;
                if (ih < 20) ih = 20;
                h = ih + 24;
            }
            else h = 32;
        }
        ln->height = (short)h;
        y += h;
    }
    t->docHeight = y + 24;
}

static DOC_LINE* doc_new_line(TAB_STATE* t, BYTE kind, BYTE indent, BYTE align, BYTE hasBg, DWORD bg,
                              short detailsIdx, BYTE isDetHdr)
{
    if (t->lineCount >= MAX_LINES) return 0;
    DOC_LINE* ln = &t->lines[t->lineCount++];
    memset(ln, 0, sizeof(DOC_LINE));
    ln->kind = kind;
    ln->indent = indent;
    ln->align = align;
    ln->hasBg = hasBg;
    ln->bgColor = bg;
    ln->formIdx = -1;
    ln->imgIdx = -1;
    ln->detailsIdx = detailsIdx;
    ln->isDetailsHdr = isDetHdr;
    return ln;
}

static void doc_add_simple(TAB_STATE* t, const char* txt, BYTE kind, BYTE indent, BYTE align,
                           BYTE flags, BYTE hasFg, DWORD fg, BYTE hasBg, DWORD bg,
                           short linkIdx, short detailsIdx, BYTE isDetHdr)
{
    DOC_LINE* ln = doc_new_line(t, kind, indent, align, hasBg, bg, detailsIdx, isDetHdr);
    if (!ln) return;
    s_copy(ln->text, txt ? txt : "", MAX_LINE_TEXT);
    int slen = (int)strlen(ln->text);
    if (slen > 0)
    {
        ln->spanCount = 1;
        ln->spans[0].start = 0;
        ln->spans[0].len = (BYTE)slen;
        ln->spans[0].flags = flags | (hasFg ? SF_HAS_FG : 0);
        ln->spans[0].fgColor = fg;
        ln->spans[0].linkIdx = linkIdx;
    }
}

static void parse_source_view(TAB_STATE* t, const char* src, DWORD len)
{
    t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
    tab_free_images(t);
    t->scrollY = 0;
    int lineNum = 1;
    DWORD i = 0;
    char buf[MAX_LINE_TEXT];
    while (i < len && t->lineCount < MAX_LINES)
    {
        int n = snprintf(buf, sizeof(buf), "%4d | ", lineNum++);
        int col = n;
        while (i < len && src[i] != '\n' && col < MAX_LINE_TEXT - 1)
        {
            char c = src[i++];
            if (c == '\r') continue;
            if (c == '\t') c = ' ';
            if ((unsigned char)c < 0x20 || (unsigned char)c >= 0x7F) c = '.';
            buf[col++] = c;
        }
        if (i < len && src[i] == '\n') i++;
        buf[col] = '\0';
        doc_add_simple(t, buf, LK_CODE, 0, 0, 0, 0, 0, 0, 0, -1, -1, 0);
    }
    doc_compute_layout(t);
}

/* Inline Span Line Builder */
typedef struct {
    char     buf[MAX_LINE_TEXT];
    int      len;
    DOC_SPAN spans[MAX_SPANS_PER_LINE];
    int      spanCount;
} LINE_BLD;

static void lb_append_char(LINE_BLD* lb, char ch, BYTE flags, DWORD fg, BYTE hasBg, DWORD bg, short linkIdx)
{
    if (lb->len >= MAX_LINE_TEXT - 1) return;
    if (lb->spanCount > 0)
    {
        DOC_SPAN* last = &lb->spans[lb->spanCount - 1];
        if (last->flags == flags && last->fgColor == fg && last->hasBg == hasBg &&
            last->bgColor == bg && last->linkIdx == linkIdx &&
            (int)last->start + (int)last->len == lb->len)
        {
            lb->buf[lb->len++] = ch;
            lb->buf[lb->len] = '\0';
            last->len++;
            return;
        }
    }
    if (lb->spanCount >= MAX_SPANS_PER_LINE)
    {
        lb->buf[lb->len++] = ch;
        lb->buf[lb->len] = '\0';
        lb->spans[lb->spanCount - 1].len++;
        return;
    }
    DOC_SPAN* sp = &lb->spans[lb->spanCount++];
    sp->start = (BYTE)lb->len;
    sp->len = 1;
    sp->flags = flags;
    sp->hasBg = hasBg;
    sp->bgColor = bg;
    sp->fgColor = fg;
    sp->linkIdx = linkIdx;
    lb->buf[lb->len++] = ch;
    lb->buf[lb->len] = '\0';
}

static void lb_flush(TAB_STATE* t, LINE_BLD* lb, BYTE kind, BYTE indent, BYTE align,
                     BYTE blkBg, DWORD blkBgCol, short detIdx, BYTE isDetHdr, int inPre)
{
    if (lb->len <= 0) return;
    while (lb->len > 0 && lb->buf[lb->len - 1] == ' ' && !inPre)
    {
        lb->len--;
        if (lb->spanCount > 0 && lb->spans[lb->spanCount - 1].len > 0)
            lb->spans[lb->spanCount - 1].len--;
    }
    lb->buf[lb->len] = '\0';
    if (lb->len > 0)
    {
        DOC_LINE* ln = doc_new_line(t, kind, indent, align, blkBg, blkBgCol, detIdx, isDetHdr);
        if (ln)
        {
            memcpy(ln->text, lb->buf, (size_t)lb->len + 1);
            ln->spanCount = (BYTE)lb->spanCount;
            for (int k = 0; k < lb->spanCount; k++) ln->spans[k] = lb->spans[k];
        }
    }
    lb->len = 0; lb->buf[0] = '\0'; lb->spanCount = 0;
}

static void parse_html_document(TAB_STATE* t, const char* html, DWORD len, char* outMetaRefresh, int mrCap)
{
    if (outMetaRefresh && mrCap > 0) outMetaRefresh[0] = '\0';
    t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
    tab_free_images(t);
    t->scrollY = 0;

    if (t->viewSource) { parse_source_view(t, html, len); return; }
    s_copy(t->title, "JG Web Page", sizeof(t->title));

    /* Pre-pass: collect <style> CSS rules */
    CSS_RULE* rules = (CSS_RULE*)calloc(MAX_CSS_RULES, sizeof(CSS_RULE));
    int ruleCount = 0;
    if (rules)
    {
        DWORD p = 0;
        while (p + 7 < len)
        {
            if (html[p] == '<' && s_istarts(html + p + 1, "style"))
            {
                while (p < len && html[p] != '>') p++;
                if (p < len) p++;
                DWORD cs = p;
                while (p + 8 <= len && !(html[p] == '<' && s_istarts(html + p + 1, "/style"))) p++;
                parse_stylesheet(html + cs, p - cs, rules, &ruleCount);
            }
            p++;
        }
    }

    LINE_BLD lb;
    memset(&lb, 0, sizeof(lb));
    int maxChars = 98;

    int inScript = 0, inStyle = 0, inTitle = 0, inPre = 0, inQuote = 0, inAside = 0, inHeader = 0, inNav = 0, inFooter = 0;
    int hiddenDepth = 0;
    int inTable = 0, inTr = 0, trColCount = 0, trIsHdr = 0;
    int inSelect = 0, curSelectIdx = -1, inOption = 0;
    int inTextarea = 0, curTaIdx = -1;
    int inSummary = 0;
    short curDetailsIdx = -1;

    char optBuf[32]; int optLen = 0;
    char trRowBuf[MAX_LINE_TEXT]; int trRowLen = 0; short trLinkIdx = -1;

    /* Inline style state stack (simple depth counters + active color/bg) */
    int boldD = 0, italD = 0, underD = 0, strikeD = 0, markD = 0, codeD = 0, kbdD = 0;
    int listDepth = 0, olCounters[6] = {0}, listIsOl[6] = {0};
    BYTE curKind = LK_TEXT, curAlign = 0;
    BYTE blkHasBg = 0; DWORD blkBg = 0;
    BYTE spanHasFg = 0, spanHasBg = 0; DWORD spanFg = 0, spanBg = 0;
    short curLinkIdx = -1;

    char curFormAction[MAX_URL]; s_copy(curFormAction, t->url, sizeof(curFormAction));
    BYTE curFormPost = 0, curFormGroup = 0;
    char titleBuf[MAX_TITLE]; int titleLen = 0;

    #define ACTIVE_KIND() (inSummary ? LK_SUMMARY : (inPre ? LK_CODE : (curKind != LK_TEXT ? curKind : \
                          (inQuote ? LK_QUOTE : (inAside ? LK_ASIDE : (inHeader ? LK_HEADER : \
                          (inNav ? LK_NAV : (inFooter ? LK_FOOTER : LK_TEXT))))))))
    #define ACTIVE_INDENT() ((BYTE)((listDepth > 0 ? listDepth * 2 : 0) + (inQuote || inAside ? 2 : 0)))
    #define ACTIVE_SFLAGS() ((BYTE)((boldD > 0 ? SF_BOLD : 0) | (italD > 0 ? SF_ITALIC : 0) | \
                            (underD > 0 ? SF_UNDERLINE : 0) | (strikeD > 0 ? SF_STRIKE : 0) | \
                            (markD > 0 ? SF_MARK : 0) | (codeD > 0 ? SF_CODE : 0) | \
                            (kbdD > 0 ? SF_KBD : 0) | (spanHasFg ? SF_HAS_FG : 0)))
    #define DO_FLUSH() lb_flush(t, &lb, ACTIVE_KIND(), ACTIVE_INDENT(), curAlign, blkHasBg, blkBg, curDetailsIdx, (BYTE)inSummary, inPre)
    #define DO_FLUSH_TR() do { \
        if (trRowLen > 0) { \
            trRowBuf[trRowLen] = '\0'; \
            doc_add_simple(t, trRowBuf, trIsHdr ? LK_TABLE_HDR : LK_TABLE_ROW, 1, 0, \
                           trIsHdr ? SF_BOLD : 0, 0, 0, 0, 0, trLinkIdx, curDetailsIdx, 0); \
            trRowLen = 0; trColCount = 0; trIsHdr = 0; trLinkIdx = -1; \
        } \
    } while (0)

    DWORD i = 0;
    while (i < len && t->lineCount < MAX_LINES)
    {
        BYTE uc = (BYTE)html[i];

        if (uc == '<')
        {
            if (i + 3 < len && html[i + 1] == '!' && html[i + 2] == '-' && html[i + 3] == '-')
            {
                i += 4;
                while (i + 2 < len && !(html[i] == '-' && html[i + 1] == '-' && html[i + 2] == '>')) i++;
                if (i + 2 < len) i += 3;
                continue;
            }
            DWORD tStart = i + 1, tEnd = tStart;
            while (tEnd < len && html[tEnd] != '>' && (tEnd - tStart) < 512) tEnd++;
            if (tEnd < len && html[tEnd] == '>')
            {
                char tag[516];
                DWORD tLen = tEnd - tStart;
                if (tLen >= sizeof(tag)) tLen = sizeof(tag) - 1;
                memcpy(tag, html + tStart, tLen);
                tag[tLen] = '\0';
                i = tEnd + 1;

                char tname[24]; int tn = 0;
                const char* tp = tag;
                while (*tp == ' ' || *tp == '\t') tp++;
                if (*tp == '/') { tname[tn++] = '/'; tp++; }
                while (*tp && !s_isspace(*tp) && *tp != '/' && tn < 22)
                    tname[tn++] = (char)s_tolower((unsigned char)*tp++);
                tname[tn] = '\0';

                if (strcmp(tname, "script") == 0)  { inScript = 1; continue; }
                if (strcmp(tname, "/script") == 0) { inScript = 0; continue; }
                if (strcmp(tname, "style") == 0)   { inStyle = 1; continue; }
                if (strcmp(tname, "/style") == 0)  { inStyle = 0; continue; }
                if (strcmp(tname, "title") == 0)   { inTitle = 1; titleLen = 0; continue; }
                if (strcmp(tname, "/title") == 0)  { inTitle = 0; titleBuf[titleLen] = '\0'; if (titleLen > 0) s_copy(t->title, titleBuf, MAX_TITLE); continue; }
                if (inScript || inStyle) continue;

                /* Meta refresh redirect support */
                if (strcmp(tname, "meta") == 0 && outMetaRefresh && !outMetaRefresh[0])
                {
                    char eq[32], ct[192];
                    if (extract_attr(tag, "http-equiv", eq, sizeof(eq)) && s_ieq(eq, "refresh") &&
                        extract_attr(tag, "content", ct, sizeof(ct)))
                    {
                        const char* u = s_istrstr(ct, "url=");
                        if (u)
                        {
                            u += 4;
                            if (*u == '\'' || *u == '"') u++;
                            char rawU[MAX_URL]; s_copy(rawU, u, sizeof(rawU));
                            int rl = (int)strlen(rawU);
                            while (rl > 0 && (rawU[rl-1] == '\'' || rawU[rl-1] == '"' || rawU[rl-1] == ' ')) rawU[--rl] = '\0';
                            if (rawU[0]) resolve_rel_url(t->url, rawU, outMetaRefresh, mrCap);
                        }
                    }
                    continue;
                }

                /* Match CSS rules for opening tags */
                CSS_RULE cs;
                if (tname[0] != '/' && rules) match_css_for_tag(rules, ruleCount, tname, tag, &cs);
                else memset(&cs, 0, sizeof(cs));

                if (cs.hidden && tname[0] != '/') { hiddenDepth++; continue; }
                if (hiddenDepth > 0)
                {
                    if (tname[0] == '/') hiddenDepth--;
                    continue;
                }

                if (strcmp(tname, "br") == 0) { DO_FLUSH(); }
                else if (strcmp(tname, "hr") == 0) { DO_FLUSH(); doc_new_line(t, LK_HR, 0, 0, 0, 0, curDetailsIdx, 0); }
                else if (strcmp(tname, "p") == 0 || strcmp(tname, "div") == 0 || strcmp(tname, "section") == 0 ||
                         strcmp(tname, "article") == 0 || strcmp(tname, "main") == 0 || strcmp(tname, "figure") == 0)
                {
                    DO_FLUSH();
                    curAlign = cs.align;
                    blkHasBg = cs.hasBg; blkBg = cs.bg;
                    if (cs.hasFg) { spanHasFg = 1; spanFg = cs.fg; }
                    if (cs.bold) boldD++;
                }
                else if (strcmp(tname, "/p") == 0 || strcmp(tname, "/div") == 0 || strcmp(tname, "/section") == 0 ||
                         strcmp(tname, "/article") == 0 || strcmp(tname, "/main") == 0 || strcmp(tname, "/figure") == 0)
                {
                    DO_FLUSH();
                    curAlign = 0; blkHasBg = 0; spanHasFg = 0;
                    if (strcmp(tname, "/p") == 0 || strcmp(tname, "/article") == 0)
                        doc_new_line(t, LK_SPACER, 0, 0, 0, 0, curDetailsIdx, 0);
                }
                else if (strcmp(tname, "header") == 0) { DO_FLUSH(); inHeader = 1; curAlign = cs.align; }
                else if (strcmp(tname, "/header") == 0) { DO_FLUSH(); inHeader = 0; curAlign = 0; doc_new_line(t, LK_SPACER, 0, 0, 0, 0, curDetailsIdx, 0); }
                else if (strcmp(tname, "nav") == 0)    { DO_FLUSH(); inNav = 1; }
                else if (strcmp(tname, "/nav") == 0)   { DO_FLUSH(); inNav = 0; doc_new_line(t, LK_SPACER, 0, 0, 0, 0, curDetailsIdx, 0); }
                else if (strcmp(tname, "aside") == 0)  { DO_FLUSH(); inAside = 1; }
                else if (strcmp(tname, "/aside") == 0) { DO_FLUSH(); inAside = 0; doc_new_line(t, LK_SPACER, 0, 0, 0, 0, curDetailsIdx, 0); }
                else if (strcmp(tname, "footer") == 0) { DO_FLUSH(); doc_new_line(t, LK_HR, 0, 0, 0, 0, curDetailsIdx, 0); inFooter = 1; }
                else if (strcmp(tname, "/footer") == 0){ DO_FLUSH(); inFooter = 0; }
                else if (strcmp(tname, "figcaption") == 0) { DO_FLUSH(); italD++; }
                else if (strcmp(tname, "/figcaption") == 0) { DO_FLUSH(); if (italD > 0) italD--; }
                else if (tname[0] == 'h' && tname[1] >= '1' && tname[1] <= '6' && tname[2] == '\0')
                {
                    DO_FLUSH();
                    curKind = (BYTE)(LK_H1 + (tname[1] - '1'));
                    boldD++;
                    curAlign = cs.align;
                    if (cs.hasFg) { spanHasFg = 1; spanFg = cs.fg; }
                }
                else if (tname[0] == '/' && tname[1] == 'h' && tname[2] >= '1' && tname[2] <= '6' && tname[3] == '\0')
                {
                    DO_FLUSH();
                    curKind = LK_TEXT; curAlign = 0; spanHasFg = 0;
                    if (boldD > 0) boldD--;
                    doc_new_line(t, LK_SPACER, 0, 0, 0, 0, curDetailsIdx, 0);
                }
                /* Inline Formatting Tags (Stay on SAME Line!) */
                else if (strcmp(tname, "b") == 0 || strcmp(tname, "strong") == 0) boldD++;
                else if (strcmp(tname, "/b") == 0 || strcmp(tname, "/strong") == 0) { if (boldD > 0) boldD--; }
                else if (strcmp(tname, "i") == 0 || strcmp(tname, "em") == 0) italD++;
                else if (strcmp(tname, "/i") == 0 || strcmp(tname, "/em") == 0) { if (italD > 0) italD--; }
                else if (strcmp(tname, "u") == 0 || strcmp(tname, "ins") == 0) underD++;
                else if (strcmp(tname, "/u") == 0 || strcmp(tname, "/ins") == 0) { if (underD > 0) underD--; }
                else if (strcmp(tname, "s") == 0 || strcmp(tname, "del") == 0 || strcmp(tname, "strike") == 0) strikeD++;
                else if (strcmp(tname, "/s") == 0 || strcmp(tname, "/del") == 0 || strcmp(tname, "/strike") == 0) { if (strikeD > 0) strikeD--; }
                else if (strcmp(tname, "mark") == 0) markD++;
                else if (strcmp(tname, "/mark") == 0) { if (markD > 0) markD--; }
                else if (strcmp(tname, "kbd") == 0) kbdD++;
                else if (strcmp(tname, "/kbd") == 0) { if (kbdD > 0) kbdD--; }
                else if (strcmp(tname, "q") == 0 || strcmp(tname, "/q") == 0)
                    lb_append_char(&lb, '"', ACTIVE_SFLAGS(), spanFg, spanHasBg, spanBg, curLinkIdx);
                else if (strcmp(tname, "code") == 0) { if (!inPre) codeD++; }
                else if (strcmp(tname, "/code") == 0) { if (codeD > 0) codeD--; }
                else if (strcmp(tname, "span") == 0 || strcmp(tname, "font") == 0 || strcmp(tname, "small") == 0)
                {
                    if (cs.hasFg) { spanHasFg = 1; spanFg = cs.fg; }
                    if (cs.hasBg) { spanHasBg = 1; spanBg = cs.bg; }
                    if (cs.bold) boldD++;
                    if (cs.underline) underD++;
                    if (cs.strike) strikeD++;
                }
                else if (strcmp(tname, "/span") == 0 || strcmp(tname, "/font") == 0 || strcmp(tname, "/small") == 0)
                {
                    spanHasFg = 0; spanHasBg = 0;
                }
                else if (strcmp(tname, "blockquote") == 0) { DO_FLUSH(); inQuote = 1; }
                else if (strcmp(tname, "/blockquote") == 0) { DO_FLUSH(); inQuote = 0; doc_new_line(t, LK_SPACER, 0, 0, 0, 0, curDetailsIdx, 0); }
                else if (strcmp(tname, "pre") == 0) { DO_FLUSH(); inPre = 1; }
                else if (strcmp(tname, "/pre") == 0) { DO_FLUSH(); inPre = 0; doc_new_line(t, LK_SPACER, 0, 0, 0, 0, curDetailsIdx, 0); }
                /* Lists & Definition Lists */
                else if (strcmp(tname, "ul") == 0 || strcmp(tname, "ol") == 0)
                {
                    DO_FLUSH();
                    if (listDepth < 5)
                    {
                        listIsOl[listDepth] = (tname[0] == 'o');
                        olCounters[listDepth] = 0;
                        listDepth++;
                    }
                }
                else if (strcmp(tname, "/ul") == 0 || strcmp(tname, "/ol") == 0)
                {
                    DO_FLUSH();
                    if (listDepth > 0) listDepth--;
                    if (listDepth == 0) doc_new_line(t, LK_SPACER, 0, 0, 0, 0, curDetailsIdx, 0);
                }
                else if (strcmp(tname, "li") == 0)
                {
                    DO_FLUSH();
                    char pfx[12];
                    int lv = (listDepth > 0) ? (listDepth - 1) : 0;
                    if (listDepth > 0 && listIsOl[lv])
                        snprintf(pfx, sizeof(pfx), "%d. ", ++olCounters[lv]);
                    else
                        s_copy(pfx, (lv == 0) ? "* " : (lv == 1 ? "o " : "- "), sizeof(pfx));
                    for (int k = 0; pfx[k]; k++) lb_append_char(&lb, pfx[k], SF_BOLD, 0, 0, 0, -1);
                }
                else if (strcmp(tname, "dt") == 0) { DO_FLUSH(); boldD++; }
                else if (strcmp(tname, "/dt") == 0) { DO_FLUSH(); if (boldD > 0) boldD--; }
                else if (strcmp(tname, "dd") == 0) { DO_FLUSH(); lb_append_char(&lb, ' ', 0,0,0,0,-1); lb_append_char(&lb, ' ', 0,0,0,0,-1); }
                else if (strcmp(tname, "/dd") == 0) { DO_FLUSH(); }
                /* Interactive <details> & <summary> */
                else if (strcmp(tname, "details") == 0)
                {
                    DO_FLUSH();
                    if (t->detailsCount < MAX_DETAILS)
                    {
                        curDetailsIdx = (short)(t->detailsCount++);
                        char op[8];
                        t->detailsOpen[curDetailsIdx] = extract_attr(tag, "open", op, sizeof(op)) ? 1 : 0;
                    }
                }
                else if (strcmp(tname, "/details") == 0) { DO_FLUSH(); curDetailsIdx = -1; doc_new_line(t, LK_SPACER, 0, 0, 0, 0, -1, 0); }
                else if (strcmp(tname, "summary") == 0) { DO_FLUSH(); inSummary = 1; boldD++; }
                else if (strcmp(tname, "/summary") == 0) { DO_FLUSH(); inSummary = 0; if (boldD > 0) boldD--; }
                /* Graphical <progress> & <meter> */
                else if (strcmp(tname, "progress") == 0 || strcmp(tname, "meter") == 0)
                {
                    DO_FLUSH();
                    char vs[24], ms[24];
                    int val = extract_attr(tag, "value", vs, sizeof(vs)) ? atoi(vs) : 50;
                    int mx  = extract_attr(tag, "max", ms, sizeof(ms)) ? atoi(ms) : 100;
                    if (mx <= 0) mx = 100;
                    /* Support fractional meter like value="0.75" max="1" */
                    if (vs[0] == '0' && vs[1] == '.') { val = atoi(vs + 2); if (val < 10) val *= 10; mx = 100; }
                    int pct = (val * 100) / mx;
                    if (pct < 0) pct = 0; if (pct > 100) pct = 100;
                    DOC_LINE* pln = doc_new_line(t, LK_PROGRESS, ACTIVE_INDENT(), 0, 0, 0, curDetailsIdx, 0);
                    if (pln)
                    {
                        pln->progVal = (short)pct;
                        pln->isMeter = (tname[0] == 'm') ? 1 : 0;
                        snprintf(pln->text, MAX_LINE_TEXT, "%s: %d%%", pln->isMeter ? "Meter" : "Progress", pct);
                    }
                }
                /* Tables */
                else if (strcmp(tname, "table") == 0) { DO_FLUSH(); inTable = 1; }
                else if (strcmp(tname, "/table") == 0) { DO_FLUSH_TR(); inTable = 0; inTr = 0; doc_new_line(t, LK_SPACER, 0, 0, 0, 0, curDetailsIdx, 0); }
                else if (strcmp(tname, "caption") == 0) { DO_FLUSH(); boldD++; curAlign = 1; }
                else if (strcmp(tname, "/caption") == 0) { DO_FLUSH(); if (boldD > 0) boldD--; curAlign = 0; }
                else if (strcmp(tname, "tr") == 0) { DO_FLUSH_TR(); inTr = 1; trColCount = 0; trRowLen = 0; trIsHdr = 0; trLinkIdx = -1; }
                else if (strcmp(tname, "/tr") == 0) { DO_FLUSH_TR(); inTr = 0; }
                else if (strcmp(tname, "th") == 0 || strcmp(tname, "td") == 0)
                {
                    if (inTable && !inTr) { inTr = 1; trColCount = 0; trRowLen = 0; trIsHdr = 0; }
                    if (strcmp(tname, "th") == 0) trIsHdr = 1;
                    if (trColCount > 0 && trRowLen < MAX_LINE_TEXT - 4)
                    {
                        trRowBuf[trRowLen++] = ' '; trRowBuf[trRowLen++] = '|'; trRowBuf[trRowLen++] = ' ';
                    }
                    trColCount++;
                }
                /* Inline Links (<a href="..."> — stays on the SAME line!) */
                else if (strcmp(tname, "a") == 0)
                {
                    char rawHref[MAX_URL];
                    if (extract_attr(tag, "href", rawHref, sizeof(rawHref)) && rawHref[0] && t->linkCount < MAX_LINKS)
                    {
                        curLinkIdx = (short)(t->linkCount++);
                        resolve_rel_url(t->url, rawHref, t->links[curLinkIdx].href, MAX_URL);
                        if (inTr && trLinkIdx < 0) trLinkIdx = curLinkIdx;
                    }
                }
                else if (strcmp(tname, "/a") == 0) { curLinkIdx = -1; }
                /* Rich Interactive Forms */
                else if (strcmp(tname, "form") == 0)
                {
                    DO_FLUSH();
                    curFormGroup++;
                    char act[MAX_URL], meth[16];
                    if (extract_attr(tag, "action", act, sizeof(act)) && act[0])
                        resolve_rel_url(t->url, act, curFormAction, sizeof(curFormAction));
                    else s_copy(curFormAction, t->url, sizeof(curFormAction));
                    curFormPost = (extract_attr(tag, "method", meth, sizeof(meth)) && s_ieq(meth, "post")) ? 1 : 0;
                }
                else if (strcmp(tname, "input") == 0 && t->formCount < MAX_FORMS)
                {
                    char itype[24], iname[48], ival[128], iph[48], ichk[8];
                    extract_attr(tag, "type", itype, sizeof(itype));
                    extract_attr(tag, "name", iname, sizeof(iname));
                    extract_attr(tag, "value", ival, sizeof(ival));
                    extract_attr(tag, "placeholder", iph, sizeof(iph));
                    int isChk = extract_attr(tag, "checked", ichk, sizeof(ichk));
                    if (!s_ieq(itype, "hidden"))
                    {
                        DO_FLUSH();
                        int fi = t->formCount++;
                        DOC_FORM* fm = &t->forms[fi];
                        memset(fm, 0, sizeof(DOC_FORM));
                        fm->formGroup = curFormGroup;
                        fm->isPost = curFormPost;
                        s_copy(fm->action, curFormAction, MAX_URL);
                        s_copy(fm->name, iname[0] ? iname : "q", 48);
                        s_copy(fm->value, ival, 128);
                        s_copy(fm->placeholder, iph[0] ? iph : "Type here...", 48);
                        fm->checked = (BYTE)isChk;

                        if (s_ieq(itype, "password")) fm->kind = FC_PASSWORD;
                        else if (s_ieq(itype, "checkbox")) { fm->kind = FC_CHECKBOX; s_copy(fm->label, ival[0] ? ival : fm->name, 48); }
                        else if (s_ieq(itype, "radio"))    { fm->kind = FC_RADIO;    s_copy(fm->label, ival[0] ? ival : fm->name, 48); }
                        else if (s_ieq(itype, "submit"))   { fm->kind = FC_SUBMIT;   s_copy(fm->label, ival[0] ? ival : "Submit", 48); }
                        else if (s_ieq(itype, "reset"))    { fm->kind = FC_RESET;    s_copy(fm->label, ival[0] ? ival : "Reset", 48); }
                        else fm->kind = FC_TEXT;

                        DOC_LINE* fln = doc_new_line(t, LK_FORM_CTRL, ACTIVE_INDENT(), 0, 0, 0, curDetailsIdx, 0);
                        if (fln) fln->formIdx = (short)fi;
                    }
                }
                else if (strcmp(tname, "button") == 0 && t->formCount < MAX_FORMS)
                {
                    DO_FLUSH();
                    char btype[16]; extract_attr(tag, "type", btype, sizeof(btype));
                    int fi = t->formCount++;
                    DOC_FORM* fm = &t->forms[fi];
                    memset(fm, 0, sizeof(DOC_FORM));
                    fm->formGroup = curFormGroup; fm->isPost = curFormPost;
                    s_copy(fm->action, curFormAction, MAX_URL);
                    fm->kind = s_ieq(btype, "reset") ? FC_RESET : FC_SUBMIT;
                    s_copy(fm->label, fm->kind == FC_RESET ? "Reset" : "Submit", 48);
                    DOC_LINE* fln = doc_new_line(t, LK_FORM_CTRL, ACTIVE_INDENT(), 0, 0, 0, curDetailsIdx, 0);
                    if (fln) fln->formIdx = (short)fi;
                }
                else if (strcmp(tname, "select") == 0 && t->formCount < MAX_FORMS)
                {
                    DO_FLUSH();
                    char iname[48]; extract_attr(tag, "name", iname, sizeof(iname));
                    int fi = t->formCount++;
                    DOC_FORM* fm = &t->forms[fi];
                    memset(fm, 0, sizeof(DOC_FORM));
                    fm->formGroup = curFormGroup; fm->isPost = curFormPost;
                    s_copy(fm->action, curFormAction, MAX_URL);
                    s_copy(fm->name, iname[0] ? iname : "choice", 48);
                    fm->kind = FC_SELECT;
                    inSelect = 1; curSelectIdx = fi;
                    DOC_LINE* fln = doc_new_line(t, LK_FORM_CTRL, ACTIVE_INDENT(), 0, 0, 0, curDetailsIdx, 0);
                    if (fln) fln->formIdx = (short)fi;
                }
                else if (strcmp(tname, "/select") == 0) { inSelect = 0; curSelectIdx = -1; }
                else if (strcmp(tname, "option") == 0 && inSelect) { inOption = 1; optLen = 0; }
                else if (strcmp(tname, "/option") == 0 && inSelect && inOption)
                {
                    inOption = 0; optBuf[optLen] = '\0';
                    if (curSelectIdx >= 0 && t->forms[curSelectIdx].optCount < MAX_FORM_OPTS)
                    {
                        DOC_FORM* fm = &t->forms[curSelectIdx];
                        s_copy(fm->opts[fm->optCount++], optBuf[0] ? optBuf : "Option", 32);
                        if (fm->optCount == 1) s_copy(fm->value, fm->opts[0], sizeof(fm->value));
                    }
                }
                else if (strcmp(tname, "textarea") == 0 && t->formCount < MAX_FORMS)
                {
                    DO_FLUSH();
                    char iname[48], iph[48];
                    extract_attr(tag, "name", iname, sizeof(iname));
                    extract_attr(tag, "placeholder", iph, sizeof(iph));
                    int fi = t->formCount++;
                    DOC_FORM* fm = &t->forms[fi];
                    memset(fm, 0, sizeof(DOC_FORM));
                    fm->formGroup = curFormGroup; fm->isPost = curFormPost;
                    s_copy(fm->action, curFormAction, MAX_URL);
                    s_copy(fm->name, iname[0] ? iname : "text", 48);
                    s_copy(fm->placeholder, iph[0] ? iph : "Enter text...", 48);
                    fm->kind = FC_TEXTAREA;
                    inTextarea = 1; curTaIdx = fi;
                    DOC_LINE* fln = doc_new_line(t, LK_FORM_CTRL, ACTIVE_INDENT(), 0, 0, 0, curDetailsIdx, 0);
                    if (fln) fln->formIdx = (short)fi;
                }
                else if (strcmp(tname, "/textarea") == 0) { inTextarea = 0; curTaIdx = -1; }
                /* Multi-Format Images (PNG / JPEG / GIF / BMP / data:base64) */
                else if (strcmp(tname, "img") == 0)
                {
                    DO_FLUSH();
                    char isrc[MAX_URL], ialt[64], iw[16], ih[16];
                    extract_attr(tag, "src", isrc, sizeof(isrc));
                    extract_attr(tag, "alt", ialt, sizeof(ialt));
                    extract_attr(tag, "width", iw, sizeof(iw));
                    extract_attr(tag, "height", ih, sizeof(ih));
                    if (t->imageCount < MAX_IMAGES && (isrc[0] || ialt[0]))
                    {
                        int ii = t->imageCount++;
                        memset(&t->images[ii], 0, sizeof(DOC_IMAGE));
                        resolve_rel_url(t->url, isrc, t->images[ii].src, MAX_URL);
                        s_copy(t->images[ii].alt, ialt[0] ? ialt : isrc, 64);
                        t->images[ii].reqW = atoi(iw);
                        t->images[ii].reqH = atoi(ih);
                        t->images[ii].linkIdx = curLinkIdx;
                        load_inline_image(t, ii);
                        DOC_LINE* iln = doc_new_line(t, LK_IMAGE, ACTIVE_INDENT(), curAlign, 0, 0, curDetailsIdx, 0);
                        if (iln)
                        {
                            iln->imgIdx = (short)ii;
                            snprintf(iln->text, MAX_LINE_TEXT, "[IMG] %s", t->images[ii].alt);
                        }
                    }
                }
                continue;
            }
        }

        if (inScript || inStyle || hiddenDepth > 0) { i++; continue; }

        /* Decode UTF-8 common typography & HTML Entities */
        char outCh = (char)uc;
        if (uc >= 0x80)
        {
            if (uc == 0xC2 && i + 1 < len)
            {
                BYTE b2 = (BYTE)html[i + 1];
                if (b2 == 0xA0) outCh = ' ';
                else if (b2 == 0xA9) outCh = 'c';
                else if (b2 == 0xAE) outCh = 'R';
                else if (b2 == 0xB7) outCh = '*';
                else outCh = ' ';
                i += 2;
            }
            else if (uc == 0xC3 && i + 1 < len)
            {
                BYTE b2 = (BYTE)html[i + 1];
                outCh = (b2 == 0x97) ? 'x' : '?';
                i += 2;
            }
            else if (uc == 0xE2 && i + 2 < len)
            {
                BYTE b2 = (BYTE)html[i + 1], b3 = (BYTE)html[i + 2];
                if (b2 == 0x80 && (b3 == 0x93 || b3 == 0x94)) outCh = '-';
                else if (b2 == 0x80 && (b3 == 0x98 || b3 == 0x99)) outCh = '\'';
                else if (b2 == 0x80 && (b3 == 0x9C || b3 == 0x9D)) outCh = '"';
                else if (b2 == 0x80 && b3 == 0xA2) outCh = '*';
                else if (b2 == 0x80 && b3 == 0xA6) outCh = '.';
                else if (b2 == 0x86 && b3 == 0x92) outCh = '>';
                else if (b2 == 0x86 && b3 == 0x90) outCh = '<';
                else outCh = ' ';
                i += 3;
            }
            else
            {
                /* Skip other multibyte UTF-8 sequence cleanly */
                if ((uc & 0xE0) == 0xC0) i += 2;
                else if ((uc & 0xF0) == 0xE0) i += 3;
                else if ((uc & 0xF8) == 0xF0) i += 4;
                else i++;
                continue;
            }
        }
        else if (uc == '&')
        {
            const char* ep = html + i;
            if (s_istarts(ep, "&amp;"))        { outCh = '&';  i += 5; }
            else if (s_istarts(ep, "&lt;"))    { outCh = '<';  i += 4; }
            else if (s_istarts(ep, "&gt;"))    { outCh = '>';  i += 4; }
            else if (s_istarts(ep, "&quot;"))  { outCh = '"';  i += 6; }
            else if (s_istarts(ep, "&apos;"))  { outCh = '\''; i += 6; }
            else if (s_istarts(ep, "&#39;"))   { outCh = '\''; i += 5; }
            else if (s_istarts(ep, "&nbsp;"))  { outCh = ' ';  i += 6; }
            else if (s_istarts(ep, "&copy;"))  { outCh = 'c';  i += 6; }
            else if (s_istarts(ep, "&reg;"))   { outCh = 'R';  i += 5; }
            else if (s_istarts(ep, "&mdash;") || s_istarts(ep, "&ndash;")) { outCh = '-'; i += 7; }
            else if (s_istarts(ep, "&rarr;"))  { outCh = '>';  i += 6; }
            else if (s_istarts(ep, "&larr;"))  { outCh = '<';  i += 6; }
            else if (s_istarts(ep, "&bull;"))  { outCh = '*';  i += 6; }
            else if (s_istarts(ep, "&times;")) { outCh = 'x';  i += 7; }
            else if (s_istarts(ep, "&hellip;")){ outCh = '.';  i += 8; }
            else if (ep[1] == '#')
            {
                const char* q = ep + 2; int val = 0;
                if (*q == 'x' || *q == 'X') { q++; while (hex_val(*q) >= 0) { val = (val << 4) | hex_val(*q); q++; } }
                else { while (*q >= '0' && *q <= '9') { val = val * 10 + (*q - '0'); q++; } }
                if (*q == ';') { outCh = (val >= 32 && val < 127) ? (char)val : ' '; i = (DWORD)(q - html) + 1; }
                else i++;
            }
            else i++;
        }
        else i++;

        if (inTitle) { if ((unsigned char)outCh >= 0x20 && (unsigned char)outCh < 0x7F && titleLen < MAX_TITLE - 1) titleBuf[titleLen++] = outCh; continue; }
        if (inOption) { if ((unsigned char)outCh >= 0x20 && optLen < 31) optBuf[optLen++] = outCh; continue; }
        if (inTextarea && curTaIdx >= 0)
        {
            int vl = (int)strlen(t->forms[curTaIdx].value);
            if ((unsigned char)outCh >= 0x20 && vl < 126) { t->forms[curTaIdx].value[vl] = outCh; t->forms[curTaIdx].value[vl + 1] = '\0'; }
            continue;
        }
        if (inTr)
        {
            if (outCh == '\r' || outCh == '\n' || outCh == '\t') outCh = ' ';
            if (outCh == ' ' && (trRowLen == 0 || trRowBuf[trRowLen - 1] == ' ')) continue;
            if ((unsigned char)outCh >= 0x20 && (unsigned char)outCh < 0x7F && trRowLen < MAX_LINE_TEXT - 2) trRowBuf[trRowLen++] = outCh;
            continue;
        }

        if (inPre && outCh == '\n') { DO_FLUSH(); continue; }
        if (outCh == '\r' || outCh == '\n' || outCh == '\t') outCh = ' ';
        if (outCh == ' ' && !inPre && (lb.len == 0 || lb.buf[lb.len - 1] == ' ')) continue;
        if ((unsigned char)outCh < 0x20 || (unsigned char)outCh >= 0x7F) continue;

        lb_append_char(&lb, outCh, ACTIVE_SFLAGS(), spanFg, spanHasBg, spanBg, curLinkIdx);

        int limit = maxChars - ACTIVE_INDENT();
        if (limit < 44) limit = 44;
        if (lb.len >= limit)
        {
            /* Word wrap cleanly preserving per-char span attributes */
            int split = -1;
            if (!inPre)
            {
                for (int k = lb.len - 1; k > limit / 2; k--)
                    if (lb.buf[k] == ' ') { split = k; break; }
            }
            if (split > 0)
            {
                LINE_BLD rem;
                memset(&rem, 0, sizeof(rem));
                /* Copy characters after split into rem with their exact original span styles */
                for (int s = 0; s < lb.spanCount; s++)
                {
                    DOC_SPAN* sp = &lb.spans[s];
                    int sStart = sp->start, sEnd = sp->start + sp->len;
                    if (sEnd <= split) continue;
                    int copyFrom = (sStart > split + 1) ? sStart : (split + 1);
                    for (int c = copyFrom; c < sEnd; c++)
                        lb_append_char(&rem, lb.buf[c], sp->flags, sp->fgColor, sp->hasBg, sp->bgColor, sp->linkIdx);
                    if (sStart >= split) { sp->len = 0; }
                    else if (sEnd > split) { sp->len = (BYTE)(split - sStart); }
                }
                while (lb.spanCount > 0 && lb.spans[lb.spanCount - 1].len == 0) lb.spanCount--;
                lb.len = split; lb.buf[split] = '\0';
                DO_FLUSH();
                lb = rem;
            }
            else DO_FLUSH();
        }
    }

    DO_FLUSH_TR();
    DO_FLUSH();
    #undef ACTIVE_KIND
    #undef ACTIVE_INDENT
    #undef ACTIVE_SFLAGS
    #undef DO_FLUSH
    #undef DO_FLUSH_TR

    if (rules) free(rules);
    doc_compute_layout(t);
}

/* ============================================================================
 * Built-In Pages (about:home, about:demo, about:bookmarks, about:history, about:headers)
 * ============================================================================ */
/* Real 16x16 RGBA PNG icon (cyan/blue shield with transparency) encoded in Base64 */
static const char kDemoPngB64[] =
    "data:image/png;base64,"
    "iVBORw0KGgoAAAANSUhEUgAAABAAAAAQCAYAAAAf8/9hAAAAWElEQVR4nGNgGAWjABf4z8DA8J+BgYGR"
    "gYHhPzY1//+/YcBQw8jAwMAPV0NMw/8fMDUY4v///0e3EKb4////R2mG2w+mBuI6RgYGhiE3oY1iQgAA"
    "tO0f8gP3Q80AAAAASUVORK5CYII=";

static void load_virtual_html(TAB_STATE* t, const char* url, const char* html, const char* status)
{
    s_copy(t->url, url, MAX_URL);
    t->tlsVer = 0; t->tlsInfo[0] = '\0';
    if (t->rawBody) free(t->rawBody);
    DWORD len = (DWORD)strlen(html);
    t->rawBody = (BYTE*)malloc(len + 1);
    if (t->rawBody) { memcpy(t->rawBody, html, len + 1); t->rawLen = len; }
    s_copy(t->contentType, "text/html (built-in)", sizeof(t->contentType));
    t->httpStatus = 200;
    parse_html_document(t, html, len, 0, 0);
    s_copy(t->status, status, sizeof(t->status));
}

static void load_about_home(TAB_STATE* t)
{
    char* html = (char*)malloc(10240);
    if (!html) return;
    int pos = snprintf(html, 10240,
        "<html><head><title>JG Browser Pro v3 - Home</title>"
        "<style>.lead{color:#38bdf8;font-weight:bold;} .pill{color:gold;}</style></head><body>"
        "<header><h1>JG Mini Web Browser Pro v3.0 (HTTPS + Images + HTML5)</h1>"
        "<p class=\"lead\">Standalone PE64 WinApp with TLS 1.3/1.2, PNG/JPEG/GIF/BMP, Gzip, Inline Spans &amp; CSS!</p></header>"
        "<nav><a href=\"about:demo\">HTML5/CSS Showcase</a> | <a href=\"https://example.com/\">https://example.com/</a> | "
        "<a href=\"about:bookmarks\">Bookmarks</a> | <a href=\"about:history\">History</a> | <a href=\"about:headers\">TLS/HTTP Headers</a></nav>"
        "<img src=\"about:banner\" alt=\"JG Mini Web Browser Pro v3.0 Banner\">"
        "<hr><h2>Quick Web Search / Local HTTP Form</h2>"
        "<form action=\"http://10.0.2.2:8080/search\" method=\"get\">"
        "<input type=\"text\" name=\"q\" placeholder=\"Search or submit to local server...\">"
        "<input type=\"submit\" value=\"Search\">"
        "</form><hr><h2>Bookmarks (%d)</h2><ul>", g_bookmarkCount);

    for (int i = 0; i < g_bookmarkCount && pos < 8600; i++)
        pos += snprintf(html + pos, 10240 - pos, "<li><a href=\"%s\">%s</a> &mdash; <code>%s</code></li>",
                        g_bookmarks[i].url, g_bookmarks[i].title, g_bookmarks[i].url);

    snprintf(html + pos, 10240 - pos,
        "</ul><footer>Shortcuts: <kbd>Ctrl+T</kbd> New Tab | <kbd>Ctrl+W</kbd> Close | <kbd>Ctrl+L</kbd> URL | "
        "<kbd>Ctrl+F</kbd> Find | <kbd>Ctrl+U</kbd> Source | <kbd>F5</kbd> Reload</footer></body></html>");

    load_virtual_html(t, "about:home", html, "Ready | HTTPS (TLS 1.3/1.2) + PNG/JPEG/GIF/BMP + HTML5");
    free(html);
}

static void load_about_demo(TAB_STATE* t)
{
    char* html = (char*)malloc(12288);
    if (!html) return;
    snprintf(html, 12288,
        "<html><head><title>HTML5, CSS &amp; Image Showcase</title>"
        "<style>"
        "h1 { text-align: center; }"
        ".accent { color: #38bdf8; font-weight: bold; }"
        ".warn { color: orange; font-weight: bold; }"
        "#badge { color: #4ade80; }"
        "</style></head><body>"
        "<header><h1>HTML5, CSS3 &amp; Multi-Image Showcase</h1></header>"
        "<nav><a href=\"about:home\">&larr; Start Page</a> | <a href=\"https://example.com/\">Test HTTPS</a> | <a href=\"about:headers\">Inspect Headers</a></nav>"
        "<img src=\"about:banner\" alt=\"Procedural 32-bit Banner\">"
        "<img src=\"%s\" width=\"48\" height=\"48\" alt=\"Inline Base64 RGBA PNG Icon\">"
        "<hr>"
        "<h2>1. True Inline Mixed-Style Runs</h2>"
        "<p>Normal text with <b>bold</b>, <i>italic</i>, <u>underlined</u>, <s>strikethrough</s>, "
        "<mark>highlighted mark</mark>, <code>inline_code()</code>, <kbd>Ctrl+F</kbd>, "
        "<span class=\"accent\">CSS .accent</span>, and <a href=\"about:home\">an inline link</a> all on ONE line!</p>"
        "<aside><span class=\"warn\">Aside Callout:</span> Semantic tags &lt;header&gt;, &lt;nav&gt;, &lt;aside&gt;, &lt;footer&gt;, &lt;dl&gt;, &lt;details&gt;, &lt;progress&gt;, &lt;meter&gt; are all supported!</aside>"
        "<h2>2. Interactive Accordion (&lt;details&gt; &amp; &lt;summary&gt;)</h2>"
        "<details><summary>Click here to expand/collapse TLS 1.3 &amp; Image details!</summary>"
        "<p id=\"badge\">TLS 1.3 (X25519 + AES-128-GCM / ChaCha20-Poly1305) + PNG/JPEG/GIF/BMP + Gzip!</p>"
        "<dl><dt>TLS Engine</dt><dd>Standalone RFC 8446 &amp; RFC 5246 client in WinApps/tls_client.c</dd>"
        "<dt>Image Engine</dt><dd>PNG (Deflate + Alpha), Baseline JPEG, GIF (LZW), BMP, Base64</dd></dl>"
        "</details>"
        "<h2>3. Progress &amp; Meter Bars + Rich Forms</h2>"
        "<progress value=\"85\" max=\"100\"></progress>"
        "<meter value=\"62\" max=\"100\"></meter>"
        "<form action=\"about:home\" method=\"get\">"
        "<input type=\"text\" name=\"user\" placeholder=\"Username\">"
        "<input type=\"password\" name=\"pw\" value=\"secret\" placeholder=\"Password\">"
        "<input type=\"checkbox\" name=\"tls\" value=\"Enable TLS 1.3\" checked>"
        "<input type=\"radio\" name=\"img\" value=\"PNG/JPEG/GIF\" checked>"
        "<select name=\"theme\"><option>Dark Slate</option><option>Paper Light</option><option>High Contrast</option></select>"
        "<input type=\"submit\" value=\"Submit Form\">"
        "</form>"
        "<h2>4. Tables &amp; Code</h2>"
        "<table><caption>Supported Web Protocols &amp; Codecs</caption>"
        "<tr><th>Module</th><th>Formats / Ciphers</th><th>Status</th></tr>"
        "<tr><td>tls_client.c</td><td>TLS 1.3 / 1.2, X25519, AES-GCM, ChaCha20</td><td>Active</td></tr>"
        "<tr><td>img_decode.c</td><td>PNG, JPEG, GIF, BMP, Gzip, Base64</td><td>Active</td></tr>"
        "</table>"
        "<pre>GET / HTTP/1.1\nHost: example.com\nAccept-Encoding: gzip, identity</pre>"
        "<footer>JG Mini Web Browser Pro v3.0 &copy; JG OS WinApps</footer></body></html>",
        kDemoPngB64);

    load_virtual_html(t, "about:demo", html, "Loaded about:demo (Click <summary>, checkboxes, select!)");
    free(html);
}

static void load_about_bookmarks(TAB_STATE* t)
{
    char* html = (char*)malloc(8192);
    if (!html) return;
    int pos = snprintf(html, 8192,
        "<html><head><title>Bookmarks</title></head><body><h1>Saved Bookmarks (%d)</h1>"
        "<nav><a href=\"about:home\">&larr; Start Page</a></nav><hr><table><tr><th>Title</th><th>URL</th></tr>", g_bookmarkCount);
    for (int i = 0; i < g_bookmarkCount && pos < 7600; i++)
        pos += snprintf(html + pos, 8192 - pos, "<tr><td>%s</td><td><a href=\"%s\">%s</a></td></tr>",
                        g_bookmarks[i].title, g_bookmarks[i].url, g_bookmarks[i].url);
    snprintf(html + pos, 8192 - pos, "</table></body></html>");
    load_virtual_html(t, "about:bookmarks", html, "Loaded about:bookmarks");
    free(html);
}

static void load_about_history(TAB_STATE* t)
{
    char* html = (char*)malloc(12288);
    if (!html) return;
    int pos = snprintf(html, 12288,
        "<html><head><title>History</title></head><body><h1>Session History (%d)</h1>"
        "<nav><a href=\"about:home\">&larr; Start Page</a></nav><hr><ul>", g_gHistCount);
    for (int i = 0; i < g_gHistCount && pos < 11600; i++)
        pos += snprintf(html + pos, 12288 - pos, "<li><a href=\"%s\">%s</a> <code>(%s)</code></li>",
                        g_gHist[i].url, g_gHist[i].title, g_gHist[i].url);
    snprintf(html + pos, 12288 - pos, "</ul></body></html>");
    load_virtual_html(t, "about:history", html, "Loaded about:history");
    free(html);
}

static void load_about_headers(TAB_STATE* t)
{
    char* html = (char*)malloc(4096);
    if (!html) return;
    snprintf(html, 4096,
        "<html><head><title>HTTP / TLS Inspector</title></head><body><h1>HTTP &amp; TLS Response Inspector</h1>"
        "<nav><a href=\"about:home\">&larr; Start Page</a></nav><hr>"
        "<p><b>Status:</b> %d | <b>TLS:</b> %s | <b>Content-Type:</b> %s | <b>Bytes:</b> %d</p>"
        "<pre>%s</pre></body></html>",
        t->httpStatus, t->tlsInfo[0] ? t->tlsInfo : "Plain HTTP / Local",
        t->contentType[0] ? t->contentType : "(none)", (int)t->rawLen,
        t->headers[0] ? t->headers : "(No HTTP/HTTPS headers captured in this tab yet.)");
    load_virtual_html(t, "about:headers", html, "Inspecting HTTP/TLS headers");
    free(html);
}

static void load_local_file(TAB_STATE* t, const char* fileUrl)
{
    const char* path = s_istarts(fileUrl, "file://") ? (fileUrl + 7) : fileUrl;
    HANDLE h = CreateFileA(path, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE)
    {
        char err[512];
        snprintf(err, sizeof(err), "<html><head><title>File Not Found</title></head><body><h1>File Not Found</h1><p>Cannot open <code>%s</code></p><p><a href=\"about:home\">&larr; Start Page</a></p></body></html>", path);
        load_virtual_html(t, fileUrl, err, "Error: local file not found");
        return;
    }
    DWORD sz = GetFileSize(h, 0);
    if (sz > HTTP_MAX_BODY) sz = HTTP_MAX_BODY;
    BYTE* buf = (BYTE*)malloc(sz + 1);
    DWORD rd = 0;
    if (buf && sz > 0) ReadFile(h, buf, sz, &rd, 0);
    CloseHandle(h);
    if (!buf) return;
    buf[rd] = '\0';

    if (t->rawBody) free(t->rawBody);
    t->rawBody = buf; t->rawLen = rd; t->tlsVer = 0; t->tlsInfo[0] = '\0';
    s_copy(t->url, fileUrl, MAX_URL);
    s_copy(t->contentType, "local/file", sizeof(t->contentType));
    t->httpStatus = 200;

    /* Check if direct image file (PNG/JPEG/GIF/BMP) */
    int iw = 0, ih = 0; img_u8* bgra = 0; const char* fmt = "?";
    if (img_decode_any(buf, rd, 1024, g_th.viewBg, &iw, &ih, &bgra, &fmt))
    {
        t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
        tab_free_images(t);
        t->imageCount = 1;
        memset(&t->images[0], 0, sizeof(DOC_IMAGE));
        s_copy(t->images[0].src, fileUrl, MAX_URL);
        s_copy(t->images[0].alt, path, 64);
        s_copy(t->images[0].fmt, fmt, sizeof(t->images[0].fmt));
        t->images[0].w = iw; t->images[0].h = ih; t->images[0].bgra = bgra; t->images[0].linkIdx = -1;
        DOC_LINE* ln = doc_new_line(t, LK_IMAGE, 1, 0, 0, 0, -1, 0);
        if (ln) { ln->imgIdx = 0; snprintf(ln->text, MAX_LINE_TEXT, "[%s] %dx%d", fmt, iw, ih); }
        doc_compute_layout(t);
        snprintf(t->title, MAX_TITLE, "%s Image (%dx%d)", fmt, iw, ih);
        snprintf(t->status, sizeof(t->status), "Local %s Image: %dx%d (%d bytes)", fmt, iw, ih, (int)rd);
        return;
    }

    int isHtml = (s_istrstr((const char*)buf, "<html") || s_istrstr((const char*)buf, "<body") ||
                  s_istrstr((const char*)buf, "<h1") || s_istrstr((const char*)buf, "<p"));
    if (isHtml && !t->viewSource) parse_html_document(t, (const char*)buf, rd, 0, 0);
    else parse_source_view(t, (const char*)buf, rd);
    snprintf(t->status, sizeof(t->status), "Local File: %s (%d bytes)", path, (int)rd);
}

/* ============================================================================
 * Navigation & History
 * ============================================================================ */
static void sync_url_bar_from_active(void)
{
    if (g_tabCount <= 0) return;
    TAB_STATE* t = g_tabs[g_activeTab];
    s_copy(g_urlEdit, t->url, sizeof(g_urlEdit));
    g_urlEditLen = (int)strlen(g_urlEdit);
    char wt[128];
    snprintf(wt, sizeof(wt), "%s - JG Mini Web Browser Pro v3", t->title);
    SetWindowTextA(g_hwnd, wt);
}

static void tab_push_history(TAB_STATE* t, const char* url)
{
    if (!url || !url[0]) return;
    if (t->histPos >= 0 && t->histPos < t->histCount && strcmp(t->hist[t->histPos], url) == 0) return;
    if (t->histPos + 1 < MAX_HIST_PER_TAB)
    {
        t->histPos++;
        s_copy(t->hist[t->histPos], url, MAX_URL);
        t->histCount = t->histPos + 1;
    }
    else
    {
        memmove(&t->hist[0], &t->hist[1], (MAX_HIST_PER_TAB - 1) * MAX_URL);
        s_copy(t->hist[MAX_HIST_PER_TAB - 1], url, MAX_URL);
        t->histPos = MAX_HIST_PER_TAB - 1; t->histCount = MAX_HIST_PER_TAB;
    }
}

static void tab_navigate_ex(TAB_STATE* t, const char* targetUrl, int pushHist, const char* postBody)
{
    if (!t || !targetUrl || !targetUrl[0]) return;
    char clean[MAX_URL];
    const char* p = targetUrl;
    while (*p == ' ' || *p == '\t') p++;
    s_copy(clean, p, sizeof(clean));
    int cl = (int)strlen(clean);
    while (cl > 0 && (clean[cl - 1] == ' ' || clean[cl - 1] == '\t')) clean[--cl] = '\0';
    if (!clean[0]) return;

    g_activeFormIdx = -1; g_hoverLinkIdx = -1;

    if (s_ieq(clean, "about:home"))      load_about_home(t);
    else if (s_ieq(clean, "about:demo")) load_about_demo(t);
    else if (s_ieq(clean, "about:bookmarks")) load_about_bookmarks(t);
    else if (s_ieq(clean, "about:history"))   load_about_history(t);
    else if (s_ieq(clean, "about:headers"))   load_about_headers(t);
    else if (s_istarts(clean, "file://"))     load_local_file(t, clean);
    else
    {
        char fullUrl[MAX_URL];
        if (!s_istarts(clean, "http://") && !s_istarts(clean, "https://"))
            snprintf(fullUrl, sizeof(fullUrl), "https://%s", clean);
        else s_copy(fullUrl, clean, sizeof(fullUrl));

        s_copy(t->url, fullUrl, MAX_URL);
        snprintf(t->status, sizeof(t->status), "Connecting %s ...", fullUrl);
        if (t == g_tabs[g_activeTab]) { sync_url_bar_from_active(); paint_all(); }

        HTTP_RESP* resp = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
        if (!resp) return;
        if (!http_fetch(fullUrl, postBody, resp, 7500))
        {
            char errHtml[1024];
            snprintf(errHtml, sizeof(errHtml),
                "<html><head><title>Connection Error</title></head><body>"
                "<h1>Unable to Load Page</h1><blockquote>%s</blockquote>"
                "<p>URL: <code>%s</code></p><hr>"
                "<p><a href=\"about:home\">&larr; Start Page</a> | <a href=\"about:demo\">HTML5 Demo</a></p></body></html>",
                resp->errorMsg, fullUrl);
            load_virtual_html(t, fullUrl, errHtml, resp->errorMsg);
            if (resp->body) free(resp->body);
            free(resp);
        }
        else
        {
            if (t->rawBody) free(t->rawBody);
            t->rawBody = resp->body; t->rawLen = resp->bodyLen;
            t->httpStatus = resp->statusCode;
            t->tlsVer = resp->tlsVer;
            s_copy(t->tlsInfo, resp->tlsInfo, sizeof(t->tlsInfo));
            s_copy(t->contentType, resp->contentType, sizeof(t->contentType));
            s_copy(t->headers, resp->headers, sizeof(t->headers));
            s_copy(t->url, resp->finalUrl, MAX_URL);

            int iw = 0, ih = 0; img_u8* bgra = 0; const char* fmt = "?";
            if (s_istarts(resp->contentType, "image/") &&
                img_decode_any(t->rawBody, t->rawLen, 1024, g_th.viewBg, &iw, &ih, &bgra, &fmt))
            {
                t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
                tab_free_images(t);
                t->imageCount = 1;
                memset(&t->images[0], 0, sizeof(DOC_IMAGE));
                s_copy(t->images[0].src, t->url, MAX_URL);
                s_copy(t->images[0].alt, t->url, 64);
                s_copy(t->images[0].fmt, fmt, sizeof(t->images[0].fmt));
                t->images[0].w = iw; t->images[0].h = ih; t->images[0].bgra = bgra; t->images[0].linkIdx = -1;
                DOC_LINE* ln = doc_new_line(t, LK_IMAGE, 1, 0, 0, 0, -1, 0);
                if (ln) { ln->imgIdx = 0; snprintf(ln->text, MAX_LINE_TEXT, "[%s] %dx%d", fmt, iw, ih); }
                doc_compute_layout(t);
                snprintf(t->title, MAX_TITLE, "%s (%dx%d)", fmt, iw, ih);
            }
            else if (s_istarts(resp->contentType, "text/plain") && !t->viewSource)
            {
                parse_source_view(t, (const char*)t->rawBody, t->rawLen);
                s_copy(t->title, "Plain Text", sizeof(t->title));
            }
            else
            {
                char metaRedir[MAX_URL];
                parse_html_document(t, (const char*)t->rawBody, t->rawLen, metaRedir, sizeof(metaRedir));
                if (metaRedir[0] && !s_ieq(metaRedir, t->url))
                {
                    free(resp);
                    tab_navigate_ex(t, metaRedir, pushHist, 0);
                    return;
                }
            }

            snprintf(t->status, sizeof(t->status), "%s%sHTTP %d | %d B | %d imgs | %d links",
                     t->tlsInfo[0] ? t->tlsInfo : "", t->tlsInfo[0] ? " | " : "",
                     t->httpStatus, (int)t->rawLen, t->imageCount, t->linkCount);
            free(resp);
        }
    }

    if (pushHist) tab_push_history(t, t->url);
    ghist_record(t->title, t->url);
    if (t == g_tabs[g_activeTab]) sync_url_bar_from_active();
}

static void tab_navigate(TAB_STATE* t, const char* targetUrl, int pushHist)
{
    tab_navigate_ex(t, targetUrl, pushHist, 0);
}

static int open_new_tab(const char* url)
{
    if (g_tabCount >= MAX_TABS) return -1;
    TAB_STATE* t = tab_create();
    if (!t) return -1;
    int idx = g_tabCount++;
    g_tabs[idx] = t; g_activeTab = idx;
    tab_navigate(t, url ? url : "about:home", 1);
    return idx;
}

static void close_tab(int idx)
{
    if (idx < 0 || idx >= g_tabCount) return;
    if (g_tabCount == 1) { tab_navigate(g_tabs[0], "about:home", 1); return; }
    tab_destroy(g_tabs[idx]);
    for (int i = idx; i < g_tabCount - 1; i++) g_tabs[i] = g_tabs[i + 1];
    g_tabCount--;
    if (g_activeTab >= g_tabCount) g_activeTab = g_tabCount - 1;
    sync_url_bar_from_active();
}

static void find_update(int dir)
{
    TAB_STATE* t = g_tabs[g_activeTab];
    g_findTotal = 0;
    if (!g_findQuery[0]) { g_findCurLine = -1; return; }
    int first = -1, next = -1, prev = -1;
    for (int i = 0; i < t->lineCount; i++)
    {
        if (t->lines[i].height == 0) continue;
        if (s_istrstr(t->lines[i].text, g_findQuery))
        {
            g_findTotal++;
            if (first < 0) first = i;
            if (i > g_findCurLine && next < 0) next = i;
            if (i < g_findCurLine) prev = i;
        }
    }
    if (g_findTotal == 0) { g_findCurLine = -1; return; }
    if (dir > 0) g_findCurLine = (next >= 0) ? next : first;
    else if (dir < 0)
    {
        if (prev >= 0) g_findCurLine = prev;
        else for (int i = t->lineCount - 1; i >= 0; i--)
            if (t->lines[i].height > 0 && s_istrstr(t->lines[i].text, g_findQuery)) { g_findCurLine = i; break; }
    }
    else if (g_findCurLine < 0 || !s_istrstr(t->lines[g_findCurLine].text, g_findQuery)) g_findCurLine = first;

    if (g_findCurLine >= 0 && g_findCurLine < t->lineCount)
    {
        int ty = t->lines[g_findCurLine].yPos - 60;
        t->scrollY = (ty < 0) ? 0 : ty;
    }
}

/* ============================================================================
 * Double-Buffered GDI Drawing Primitives & Rich Inline Span Renderer
 * ============================================================================ */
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

static void draw_hline(HDC dc, int x1, int x2, int y, DWORD col)
{
    HGDIOBJ pen = CreatePen(0, 1, col);
    SelectObject(dc, pen);
    MoveToEx(dc, x1, y, 0); LineTo(dc, x2, y);
    DeleteObject(pen);
}

static void draw_str(HDC dc, int x, int y, const char* s, int maxChars, DWORD col)
{
    if (!s || !s[0] || maxChars <= 0) return;
    int len = (int)strlen(s);
    if (len > maxChars) len = maxChars;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, col);
    TextOutA(dc, x, y, s, len);
}

static void draw_btn(HDC dc, const RECT* r, const char* label, DWORD bg, DWORD fg, DWORD border)
{
    fill_box(dc, r->left, r->top, r->right, r->bottom, bg);
    draw_border(dc, r->left, r->top, r->right, r->bottom, border);
    int len = (int)strlen(label);
    int tx = r->left + ((r->right - r->left) - len * CHAR_W) / 2;
    int ty = r->top + ((r->bottom - r->top) - CHAR_H) / 2;
    if (tx < r->left + 2) tx = r->left + 2;
    draw_str(dc, tx, ty, label, (r->right - r->left - 4) / CHAR_W, fg);
}

static int line_start_x(const DOC_LINE* ln)
{
    int lx = g_rcView.left + 12 + ln->indent * CHAR_W;
    int avail = (g_rcView.right - 14) - lx;
    int tw = (int)strlen(ln->text) * CHAR_W;
    if (ln->align == 1 && tw < avail) lx += (avail - tw) / 2;
    else if (ln->align == 2 && tw < avail) lx = (g_rcView.right - 14) - tw;
    return lx;
}

static void compose_frame(void)
{
    HDC dc = g_memDC;
    if (!dc || g_tabCount <= 0) return;
    TAB_STATE* t = g_tabs[g_activeTab];

    /* 1. Tab Bar (y: 0..28) */
    fill_box(dc, 0, 0, CLIENT_W, 28, g_th.chromeBg);
    int tabW = 152;
    for (int i = 0; i < g_tabCount; i++)
    {
        int x1 = 4 + i * (tabW + 3), x2 = x1 + tabW;
        set_rc(&g_rcTab[i], x1, 3, x2, 28);
        set_rc(&g_rcTabClose[i], x2 - 20, 6, x2 - 4, 24);
        int active = (i == g_activeTab);
        fill_box(dc, x1, 3, x2, 28, active ? g_th.tabActiveBg : g_th.tabBg);
        draw_border(dc, x1, 3, x2, 28, g_th.tabBorder);
        if (active) fill_box(dc, x1 + 1, 3, x2 - 1, 6, g_th.accent);
        draw_str(dc, x1 + 7, 8, g_tabs[i]->title, 15, active ? g_th.btnText : g_th.textMuted);
        draw_str(dc, x2 - 16, 8, "x", 1, g_th.textMuted);
    }
    int plusX = 4 + g_tabCount * (tabW + 3) + 2;
    set_rc(&g_rcNewTab, plusX, 5, plusX + 26, 25);
    if (g_tabCount < MAX_TABS) draw_btn(dc, &g_rcNewTab, "+", g_th.btnBg, g_th.btnText, g_th.tabBorder);
    else set_rc(&g_rcNewTab, 0, 0, 0, 0);

    set_rc(&g_rcThemeBtn, CLIENT_W - 68, 4, CLIENT_W - 6, 25);
    draw_btn(dc, &g_rcThemeBtn, g_darkMode ? "Light" : "Dark", g_th.btnBg, g_th.btnText, g_th.tabBorder);

    /* 2. Navigation Toolbar + Security Badge (y: 28..62) */
    fill_box(dc, 0, 28, CLIENT_W, 62, g_th.toolbarBg);
    draw_hline(dc, 0, CLIENT_W, 61, g_th.viewBorder);

    set_rc(&g_rcBack,     6, 33,  32, 57);
    set_rc(&g_rcFwd,     36, 33,  62, 57);
    set_rc(&g_rcReload,  66, 33,  92, 57);
    set_rc(&g_rcHome,    96, 33, 138, 57);
    set_rc(&g_rcSecBadge, 142, 33, 204, 57);

    int rightX = CLIENT_W - 6;
    set_rc(&g_rcSaveBtn, rightX - 44, 33, rightX, 57); rightX -= 48;
    set_rc(&g_rcOpenBtn, rightX - 44, 33, rightX, 57); rightX -= 48;
    set_rc(&g_rcSrcBtn,  rightX - 36, 33, rightX, 57); rightX -= 40;
    set_rc(&g_rcFindBtn, rightX - 42, 33, rightX, 57); rightX -= 46;
    set_rc(&g_rcStar,    rightX - 26, 33, rightX, 57); rightX -= 30;
    set_rc(&g_rcGo,      rightX - 34, 33, rightX, 57); rightX -= 38;
    set_rc(&g_rcUrlBox,  208, 33, rightX, 57);

    int canBack = (t->histPos > 0);
    int canFwd  = (t->histPos >= 0 && t->histPos + 1 < t->histCount);
    draw_btn(dc, &g_rcBack,   "<", g_th.btnBg, canBack ? g_th.btnText : g_th.textMuted, g_th.tabBorder);
    draw_btn(dc, &g_rcFwd,    ">", g_th.btnBg, canFwd  ? g_th.btnText : g_th.textMuted, g_th.tabBorder);
    draw_btn(dc, &g_rcReload, "R", g_th.btnBg, g_th.btnText, g_th.tabBorder);
    draw_btn(dc, &g_rcHome, "Home", g_th.btnBg, g_th.btnText, g_th.tabBorder);

    /* HTTPS / HTTP / LOCAL Security Badge */
    if (t->tlsVer == 0x0304)
        draw_btn(dc, &g_rcSecBadge, "TLS1.3", RGB_W32(20, 128, 72), RGB_W32(255, 255, 255), RGB_W32(74, 222, 128));
    else if (t->tlsVer == 0x0303)
        draw_btn(dc, &g_rcSecBadge, "TLS1.2", RGB_W32(24, 118, 92), RGB_W32(255, 255, 255), RGB_W32(52, 211, 153));
    else if (s_istarts(t->url, "http://"))
        draw_btn(dc, &g_rcSecBadge, "HTTP", g_th.btnBg, g_th.textMuted, g_th.tabBorder);
    else
        draw_btn(dc, &g_rcSecBadge, "LOCAL", g_th.btnBg, g_th.accent, g_th.tabBorder);

    fill_box(dc, g_rcUrlBox.left, g_rcUrlBox.top, g_rcUrlBox.right, g_rcUrlBox.bottom, g_th.inputBg);
    draw_border(dc, g_rcUrlBox.left, g_rcUrlBox.top, g_rcUrlBox.right, g_rcUrlBox.bottom,
                (g_focus == FOC_URL) ? g_th.inputFocus : g_th.inputBorder);
    int maxUrlVis = (g_rcUrlBox.right - g_rcUrlBox.left - 12) / CHAR_W;
    int urlStart = (g_urlEditLen > maxUrlVis) ? (g_urlEditLen - maxUrlVis) : 0;
    draw_str(dc, g_rcUrlBox.left + 6, g_rcUrlBox.top + 4, g_urlEdit + urlStart, maxUrlVis, g_th.inputText);
    if (g_focus == FOC_URL && g_caretBlink)
    {
        int cx = g_rcUrlBox.left + 6 + (g_urlEditLen - urlStart) * CHAR_W;
        if (cx < g_rcUrlBox.right - 4) fill_box(dc, cx, g_rcUrlBox.top + 4, cx + 2, g_rcUrlBox.bottom - 4, g_th.accent);
    }

    int isStarred = (bm_find(t->url) >= 0);
    draw_btn(dc, &g_rcGo,      "Go",   RGB_W32(34, 118, 214), RGB_W32(255, 255, 255), g_th.accent);
    draw_btn(dc, &g_rcStar,    "*",    isStarred ? RGB_W32(202, 138, 4) : g_th.btnBg,
             isStarred ? RGB_W32(255, 255, 255) : g_th.btnText, g_th.tabBorder);
    draw_btn(dc, &g_rcFindBtn, "Find", g_findOpen ? g_th.accent : g_th.btnBg,
             g_findOpen ? RGB_W32(15, 23, 42) : g_th.btnText, g_th.tabBorder);
    draw_btn(dc, &g_rcSrcBtn,  "Src",  t->viewSource ? g_th.accent : g_th.btnBg,
             t->viewSource ? RGB_W32(15, 23, 42) : g_th.btnText, g_th.tabBorder);
    draw_btn(dc, &g_rcOpenBtn, "Open", g_th.btnBg, g_th.btnText, g_th.tabBorder);
    draw_btn(dc, &g_rcSaveBtn, "Save", RGB_W32(22, 138, 86), RGB_W32(255, 255, 255), g_th.tabBorder);

    /* 3. Bookmarks Bar (y: 62..86) */
    fill_box(dc, 0, 62, CLIENT_W, 86, g_th.bmBarBg);
    draw_hline(dc, 0, CLIENT_W, 85, g_th.viewBorder);
    g_bmPillCount = 0;
    int bx = 6;
    for (int i = 0; i < g_bookmarkCount && g_bmPillCount < 10; i++)
    {
        int tlen = (int)strlen(g_bookmarks[i].title); if (tlen > 11) tlen = 11;
        int pw = tlen * CHAR_W + 14;
        if (bx + pw > CLIENT_W - 8) break;
        set_rc(&g_rcBmPill[g_bmPillCount], bx, 65, bx + pw, 83);
        s_copy(g_bmPillUrl[g_bmPillCount], g_bookmarks[i].url, MAX_URL);
        fill_box(dc, bx, 65, bx + pw, 83, g_th.bmPillBg);
        draw_border(dc, bx, 65, bx + pw, 83, g_th.tabBorder);
        draw_str(dc, bx + 7, 66, g_bookmarks[i].title, tlen, g_th.btnText);
        bx += pw + 5; g_bmPillCount++;
    }

    /* 4. Optional Find Bar */
    int viewTop = 86;
    if (g_findOpen)
    {
        fill_box(dc, 0, 86, CLIENT_W, 114, g_th.toolbarBg);
        draw_hline(dc, 0, CLIENT_W, 113, g_th.viewBorder);
        draw_str(dc, 10, 92, "Find:", 5, g_th.btnText);
        set_rc(&g_rcFindBox, 56, 89, 286, 111);
        fill_box(dc, g_rcFindBox.left, g_rcFindBox.top, g_rcFindBox.right, g_rcFindBox.bottom, g_th.inputBg);
        draw_border(dc, g_rcFindBox.left, g_rcFindBox.top, g_rcFindBox.right, g_rcFindBox.bottom,
                    (g_focus == FOC_FIND) ? g_th.inputFocus : g_th.inputBorder);
        draw_str(dc, g_rcFindBox.left + 6, g_rcFindBox.top + 3, g_findQuery, 26, g_th.inputText);
        if (g_focus == FOC_FIND && g_caretBlink)
        {
            int cx = g_rcFindBox.left + 6 + g_findLen * CHAR_W;
            if (cx < g_rcFindBox.right - 4) fill_box(dc, cx, g_rcFindBox.top + 3, cx + 2, g_rcFindBox.bottom - 3, g_th.accent);
        }
        set_rc(&g_rcFindPrev, 294, 89, 344, 111);
        set_rc(&g_rcFindNext, 350, 89, 400, 111);
        set_rc(&g_rcFindClose, CLIENT_W - 60, 89, CLIENT_W - 8, 111);
        draw_btn(dc, &g_rcFindPrev, "Prev", g_th.btnBg, g_th.btnText, g_th.tabBorder);
        draw_btn(dc, &g_rcFindNext, "Next", g_th.btnBg, g_th.btnText, g_th.tabBorder);
        draw_btn(dc, &g_rcFindClose, "Close", g_th.btnBg, g_th.btnText, g_th.tabBorder);
        char mstat[48];
        if (g_findQuery[0]) snprintf(mstat, sizeof(mstat), "%d match(es)", g_findTotal);
        else s_copy(mstat, "Type text to highlight in page", sizeof(mstat));
        draw_str(dc, 412, 92, mstat, 40, g_th.textMuted);
        viewTop = 114;
    }

    /* 5. Main Document Viewport */
    int viewBottom = CLIENT_H - 24;
    set_rc(&g_rcView, 4, viewTop + 2, CLIENT_W - 22, viewBottom - 2);
    int viewH = g_rcView.bottom - g_rcView.top;
    int viewW = g_rcView.right - g_rcView.left;

    int maxScroll = t->docHeight - viewH;
    if (maxScroll < 0) maxScroll = 0;
    if (t->scrollY > maxScroll) t->scrollY = maxScroll;
    if (t->scrollY < 0) t->scrollY = 0;

    fill_box(dc, 0, viewTop, CLIENT_W, viewBottom, g_th.chromeBg);
    fill_box(dc, g_rcView.left, g_rcView.top, g_rcView.right, g_rcView.bottom, g_th.viewBg);
    draw_border(dc, g_rcView.left, g_rcView.top, g_rcView.right, g_rcView.bottom, g_th.viewBorder);

    int rowAlt = 0;
    for (int i = 0; i < t->lineCount; i++)
    {
        DOC_LINE* ln = &t->lines[i];
        if (ln->height <= 0) continue;
        int sy = g_rcView.top + ln->yPos - t->scrollY;
        if (sy + ln->height < g_rcView.top + 2) continue;
        if (sy > g_rcView.bottom - 4) break;

        int lx = line_start_x(ln);

        /* Block-level backgrounds & chrome */
        if (g_findOpen && g_findQuery[0] && s_istrstr(ln->text, g_findQuery))
            fill_box(dc, g_rcView.left + 4, sy, g_rcView.right - 4, sy + ln->height - 1,
                     (i == g_findCurLine) ? g_th.findMatchCur : g_th.findMatchBg);
        else if (ln->hasBg)
            fill_box(dc, g_rcView.left + 8, sy, g_rcView.right - 10, sy + ln->height, ln->bgColor);
        else if (ln->kind == LK_QUOTE)
        {
            fill_box(dc, g_rcView.left + 12, sy, g_rcView.right - 14, sy + ln->height, g_th.quoteBg);
            fill_box(dc, g_rcView.left + 12, sy, g_rcView.left + 16, sy + ln->height, g_th.quoteBar);
        }
        else if (ln->kind == LK_ASIDE)
        {
            fill_box(dc, g_rcView.left + 12, sy, g_rcView.right - 14, sy + ln->height, g_th.asideBg);
            fill_box(dc, g_rcView.left + 12, sy, g_rcView.left + 16, sy + ln->height, g_th.asideBar);
        }
        else if (ln->kind == LK_CODE)
            fill_box(dc, g_rcView.left + 10, sy, g_rcView.right - 12, sy + ln->height, g_th.codeBg);
        else if (ln->kind == LK_HEADER)
            fill_box(dc, g_rcView.left + 8, sy, g_rcView.right - 10, sy + ln->height, g_th.headerBg);
        else if (ln->kind == LK_NAV)
            fill_box(dc, g_rcView.left + 8, sy, g_rcView.right - 10, sy + ln->height, g_th.navBg);
        else if (ln->kind == LK_FOOTER)
            fill_box(dc, g_rcView.left + 8, sy, g_rcView.right - 10, sy + ln->height, g_th.footerBg);
        else if (ln->kind == LK_TABLE_HDR)
        {
            fill_box(dc, g_rcView.left + 12, sy, g_rcView.right - 14, sy + ln->height, g_th.tableHdrBg);
            draw_border(dc, g_rcView.left + 12, sy, g_rcView.right - 14, sy + ln->height, g_th.tableBorder);
            rowAlt = 0;
        }
        else if (ln->kind == LK_TABLE_ROW)
        {
            if (rowAlt & 1) fill_box(dc, g_rcView.left + 12, sy, g_rcView.right - 14, sy + ln->height, g_th.tableRowAlt);
            draw_border(dc, g_rcView.left + 12, sy, g_rcView.right - 14, sy + ln->height, g_th.tableBorder);
            rowAlt++;
        }

        if (ln->kind == LK_HR) { draw_hline(dc, g_rcView.left + 12, g_rcView.right - 12, sy + 6, g_th.hrColor); continue; }
        if (ln->kind == LK_SPACER) continue;

        /* <summary> Accordion Header */
        if (ln->kind == LK_SUMMARY)
        {
            int isOpen = (ln->detailsIdx >= 0 && ln->detailsIdx < MAX_DETAILS) ? t->detailsOpen[ln->detailsIdx] : 0;
            fill_box(dc, g_rcView.left + 12, sy + 1, g_rcView.right - 14, sy + ln->height - 2, g_th.tabActiveBg);
            draw_border(dc, g_rcView.left + 12, sy + 1, g_rcView.right - 14, sy + ln->height - 2, g_th.tabBorder);
            draw_str(dc, g_rcView.left + 18, sy + 4, isOpen ? "[v]" : "[>]", 3, g_th.accent);
            draw_str(dc, g_rcView.left + 48, sy + 4, ln->text, 86, g_th.btnText);
            continue;
        }

        /* <progress> / <meter> Graphical Bar */
        if (ln->kind == LK_PROGRESS)
        {
            int bx1 = lx, bx2 = lx + 260, by1 = sy + 4, by2 = sy + 22;
            fill_box(dc, bx1, by1, bx2, by2, g_th.inputBg);
            draw_border(dc, bx1, by1, bx2, by2, g_th.tabBorder);
            int fw = ((bx2 - bx1 - 2) * ln->progVal) / 100;
            DWORD barCol = ln->isMeter ? (ln->progVal > 75 ? RGB_W32(34, 197, 94) : RGB_W32(234, 179, 8))
                                       : RGB_W32(56, 189, 248);
            if (fw > 0) fill_box(dc, bx1 + 1, by1 + 1, bx1 + 1 + fw, by2 - 1, barCol);
            draw_str(dc, bx2 + 10, by1 + 1, ln->text, 32, g_th.textMuted);
            continue;
        }

        /* Rich Interactive Form Controls */
        if (ln->kind == LK_FORM_CTRL && ln->formIdx >= 0 && ln->formIdx < t->formCount)
        {
            DOC_FORM* fm = &t->forms[ln->formIdx];
            if (fm->kind == FC_TEXT || fm->kind == FC_PASSWORD || fm->kind == FC_TEXTAREA)
            {
                int boxX2 = lx + 340; if (boxX2 > g_rcView.right - 30) boxX2 = g_rcView.right - 30;
                int boxY1 = sy + 3, boxY2 = sy + ln->height - 4;
                fill_box(dc, lx, boxY1, boxX2, boxY2, g_th.inputBg);
                draw_border(dc, lx, boxY1, boxX2, boxY2,
                            (g_focus == FOC_FORM && g_activeFormIdx == ln->formIdx) ? g_th.inputFocus : g_th.inputBorder);
                char disp[128];
                if (fm->value[0])
                {
                    if (fm->kind == FC_PASSWORD)
                    {
                        int vl = (int)strlen(fm->value); if (vl > 60) vl = 60;
                        for (int k = 0; k < vl; k++) disp[k] = '*';
                        disp[vl] = '\0';
                    }
                    else s_copy(disp, fm->value, sizeof(disp));
                    draw_str(dc, lx + 6, boxY1 + 4, disp, (boxX2 - lx - 12) / CHAR_W, g_th.inputText);
                }
                else
                {
                    draw_str(dc, lx + 6, boxY1 + 4, fm->placeholder, (boxX2 - lx - 12) / CHAR_W, g_th.textMuted);
                }
                if (g_focus == FOC_FORM && g_activeFormIdx == ln->formIdx && g_caretBlink)
                {
                    int cx = lx + 6 + (int)strlen(fm->value) * CHAR_W;
                    if (cx < boxX2 - 4) fill_box(dc, cx, boxY1 + 4, cx + 2, boxY1 + 20, g_th.accent);
                }
            }
            else if (fm->kind == FC_CHECKBOX || fm->kind == FC_RADIO)
            {
                const char* box = (fm->kind == FC_CHECKBOX) ? (fm->checked ? "[x]" : "[ ]") : (fm->checked ? "(o)" : "( )");
                draw_str(dc, lx, sy + 6, box, 3, fm->checked ? g_th.accent : g_th.textMuted);
                draw_str(dc, lx + 32, sy + 6, fm->label, 52, g_th.textNormal);
            }
            else if (fm->kind == FC_SELECT)
            {
                RECT rs; set_rc(&rs, lx, sy + 3, lx + 220, sy + 27);
                char slbl[44];
                snprintf(slbl, sizeof(slbl), "%s  [v]", (fm->optCount > 0) ? fm->opts[fm->optSel] : "Select");
                draw_btn(dc, &rs, slbl, g_th.inputBg, g_th.inputText, g_th.inputBorder);
            }
            else if (fm->kind == FC_SUBMIT || fm->kind == FC_RESET)
            {
                RECT rb; set_rc(&rb, lx, sy + 3, lx + 128, sy + 27);
                draw_btn(dc, &rb, fm->label,
                         (fm->kind == FC_SUBMIT) ? RGB_W32(34, 118, 214) : g_th.btnBg,
                         (fm->kind == FC_SUBMIT) ? RGB_W32(255, 255, 255) : g_th.btnText, g_th.accent);
            }
            continue;
        }

        /* Multi-Format Image Rendering */
        if (ln->kind == LK_IMAGE && ln->imgIdx >= 0 && ln->imgIdx < t->imageCount)
        {
            DOC_IMAGE* im = &t->images[ln->imgIdx];
            if (im->bgra && im->w > 0 && im->h > 0)
            {
                int dw = (im->reqW > 0) ? im->reqW : im->w;
                int dh = (im->reqH > 0) ? im->reqH : im->h;
                if (dw > viewW - 36) { dh = (dh * (viewW - 36)) / dw; dw = viewW - 36; }
                if (dh > 260) { dw = (dw * 260) / dh; dh = 260; }
                if (dw < 8) dw = 8; if (dh < 8) dh = 8;
                if (sy + 2 >= g_rcView.top + 2 && sy + 2 + dh <= g_rcView.bottom - 2)
                {
                    BITMAPINFO bmi;
                    memset(&bmi, 0, sizeof(bmi));
                    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                    bmi.bmiHeader.biWidth = im->w;
                    bmi.bmiHeader.biHeight = -im->h;
                    bmi.bmiHeader.biPlanes = 1;
                    bmi.bmiHeader.biBitCount = 32;
                    StretchDIBits(dc, lx, sy + 2, dw, dh, 0, 0, im->w, im->h, im->bgra, &bmi, 0, SRCCOPY);
                    draw_border(dc, lx - 1, sy + 1, lx + dw + 1, sy + 3 + dh,
                                (im->linkIdx >= 0 && im->linkIdx == g_hoverLinkIdx) ? g_th.accent : g_th.viewBorder);
                    char cap[96];
                    snprintf(cap, sizeof(cap), "[%s %dx%d] %s", im->fmt, im->w, im->h, im->alt);
                    draw_str(dc, lx, sy + 5 + dh, cap, (g_rcView.right - 14 - lx) / CHAR_W, g_th.textMuted);
                }
            }
            else
            {
                fill_box(dc, lx, sy + 3, lx + 340, sy + 27, g_th.quoteBg);
                draw_border(dc, lx, sy + 3, lx + 340, sy + 27, g_th.tableBorder);
                draw_str(dc, lx + 8, sy + 7, ln->text, 40, g_th.textMuted);
            }
            continue;
        }

        /* Rich Inline-Span Text Rendering! */
        int textY = sy + ((ln->kind == LK_H1) ? 5 : (ln->kind == LK_TABLE_HDR || ln->kind == LK_TABLE_ROW ? 4 : 2));
        if (textY < g_rcView.top + 1 || textY + CHAR_H > g_rcView.bottom - 1) continue;

        for (int s = 0; s < ln->spanCount; s++)
        {
            const DOC_SPAN* sp = &ln->spans[s];
            if (sp->len == 0) continue;
            int sx = lx + sp->start * CHAR_W;
            int maxC = (g_rcView.right - 10 - sx) / CHAR_W;
            if (maxC <= 0) break;
            int drawLen = (sp->len < maxC) ? sp->len : maxC;
            int sw = drawLen * CHAR_W;

            /* Per-span background pills (<mark>, <code>, <kbd>, inline bg) */
            if (sp->flags & SF_MARK)
                fill_box(dc, sx - 1, textY - 1, sx + sw + 1, textY + CHAR_H, g_th.markBg);
            else if (sp->flags & SF_KBD)
            {
                fill_box(dc, sx - 2, textY - 1, sx + sw + 2, textY + CHAR_H, g_th.kbdBg);
                draw_border(dc, sx - 2, textY - 1, sx + sw + 2, textY + CHAR_H, g_th.kbdBorder);
            }
            else if (sp->flags & SF_CODE)
                fill_box(dc, sx - 1, textY - 1, sx + sw + 1, textY + CHAR_H, g_th.codeBg);
            else if (sp->hasBg)
                fill_box(dc, sx, textY - 1, sx + sw, textY + CHAR_H, sp->bgColor);

            DWORD col = g_th.textNormal;
            if (sp->flags & SF_MARK) col = g_th.markText;
            else if (sp->flags & SF_HAS_FG) col = sp->fgColor;
            else if (sp->linkIdx >= 0) col = (sp->linkIdx == g_hoverLinkIdx) ? g_th.linkHover : g_th.linkColor;
            else if (sp->flags & SF_CODE || ln->kind == LK_CODE) col = g_th.codeText;
            else if (ln->kind == LK_H1) col = g_th.h1Color;
            else if (ln->kind == LK_H2) col = g_th.h2Color;
            else if (ln->kind == LK_H3) col = g_th.h3Color;
            else if (ln->kind == LK_H4 || ln->kind == LK_H5 || ln->kind == LK_H6) col = g_th.h4Color;
            else if (ln->kind == LK_FOOTER) col = g_th.textMuted;

            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, col);
            TextOutA(dc, sx, textY, ln->text + sp->start, drawLen);
            if ((sp->flags & SF_BOLD) || ln->kind == LK_H1 || ln->kind == LK_H2)
                TextOutA(dc, sx + 1, textY, ln->text + sp->start, drawLen);
            if ((sp->flags & SF_UNDERLINE) || sp->linkIdx >= 0)
                draw_hline(dc, sx, sx + sw, textY + CHAR_H - 1, col);
            if (sp->flags & SF_STRIKE)
                draw_hline(dc, sx, sx + sw, textY + CHAR_H / 2, col);
        }

        if (ln->kind == LK_H1)
            draw_hline(dc, g_rcView.left + 12, g_rcView.right - 14, sy + ln->height - 3, g_th.hrColor);
    }

    /* Scrollbar */
    int sbX1 = CLIENT_W - 20, sbX2 = CLIENT_W - 4;
    set_rc(&g_rcScrollUp,    sbX1, g_rcView.top, sbX2, g_rcView.top + 20);
    set_rc(&g_rcScrollDown,  sbX1, g_rcView.bottom - 20, sbX2, g_rcView.bottom);
    set_rc(&g_rcScrollTrack, sbX1, g_rcView.top + 20, sbX2, g_rcView.bottom - 20);
    fill_box(dc, g_rcScrollTrack.left, g_rcScrollTrack.top, g_rcScrollTrack.right, g_rcScrollTrack.bottom, g_th.scrollTrack);
    draw_btn(dc, &g_rcScrollUp,   "^", g_th.btnBg, g_th.btnText, g_th.tabBorder);
    draw_btn(dc, &g_rcScrollDown, "v", g_th.btnBg, g_th.btnText, g_th.tabBorder);

    int trackH = g_rcScrollTrack.bottom - g_rcScrollTrack.top;
    if (trackH > 24)
    {
        int thumbH = (t->docHeight > viewH) ? (trackH * viewH) / t->docHeight : trackH;
        if (thumbH < 24) thumbH = 24; if (thumbH > trackH) thumbH = trackH;
        int thumbY = g_rcScrollTrack.top;
        if (maxScroll > 0 && trackH > thumbH) thumbY += (t->scrollY * (trackH - thumbH)) / maxScroll;
        set_rc(&g_rcScrollThumb, sbX1 + 2, thumbY, sbX2 - 2, thumbY + thumbH);
        fill_box(dc, g_rcScrollThumb.left, g_rcScrollThumb.top, g_rcScrollThumb.right, g_rcScrollThumb.bottom, g_th.scrollThumb);
    }

    /* 6. Status Bar */
    fill_box(dc, 0, CLIENT_H - 24, CLIENT_W, CLIENT_H, g_th.statusBg);
    draw_hline(dc, 0, CLIENT_W, CLIENT_H - 24, g_th.viewBorder);
    char stBuf[200];
    if (g_hoverLinkIdx >= 0 && g_hoverLinkIdx < t->linkCount)
        snprintf(stBuf, sizeof(stBuf), "Link: %s  (L-Click: Open | R-Click: New Tab)", t->links[g_hoverLinkIdx].href);
    else
    {
        int pct = (maxScroll > 0) ? ((t->scrollY * 100) / maxScroll) : 100;
        snprintf(stBuf, sizeof(stBuf), "%s  |  Tab %d/%d  |  %d%%", t->status, g_activeTab + 1, g_tabCount, pct);
    }
    draw_str(dc, 10, CLIENT_H - 20, stBuf, (CLIENT_W - 20) / CHAR_W, g_th.statusText);
}

static void paint_all(void)
{
    compose_frame();
    InvalidateRect(g_hwnd, 0, 0);
    UpdateWindow(g_hwnd);
}

/* ============================================================================
 * Per-Span Hit-Testing & Form Submission (GET & POST)
 * ============================================================================ */
static int find_line_at(TAB_STATE* t, int mx, int my)
{
    if (!pt_in(&g_rcView, mx, my)) return -1;
    int docY = my - g_rcView.top + t->scrollY;
    for (int i = 0; i < t->lineCount; i++)
    {
        if (t->lines[i].height <= 0) continue;
        if (docY >= t->lines[i].yPos && docY < t->lines[i].yPos + t->lines[i].height) return i;
    }
    return -1;
}

static int find_link_at(TAB_STATE* t, int mx, int my)
{
    int li = find_line_at(t, mx, my);
    if (li < 0) return -1;
    DOC_LINE* ln = &t->lines[li];
    if (ln->kind == LK_IMAGE && ln->imgIdx >= 0 && ln->imgIdx < t->imageCount)
        return t->images[ln->imgIdx].linkIdx;
    int lx = line_start_x(ln);
    for (int s = 0; s < ln->spanCount; s++)
    {
        if (ln->spans[s].linkIdx < 0) continue;
        int sx1 = lx + ln->spans[s].start * CHAR_W;
        int sx2 = sx1 + ln->spans[s].len * CHAR_W;
        if (mx >= sx1 && mx <= sx2) return ln->spans[s].linkIdx;
    }
    return -1;
}

static void submit_form_group(TAB_STATE* t, int formIdx)
{
    if (formIdx < 0 || formIdx >= t->formCount) return;
    BYTE grp = t->forms[formIdx].formGroup;
    BYTE isPost = t->forms[formIdx].isPost;
    char action[MAX_URL]; s_copy(action, t->forms[formIdx].action, sizeof(action));

    char query[512]; int qp = 0; query[0] = '\0';
    for (int i = 0; i < t->formCount; i++)
    {
        DOC_FORM* fm = &t->forms[i];
        if (fm->formGroup != grp) continue;
        if (fm->kind == FC_SUBMIT || fm->kind == FC_RESET) continue;
        if ((fm->kind == FC_CHECKBOX || fm->kind == FC_RADIO) && !fm->checked) continue;
        char ev[160];
        url_encode(fm->value[0] ? fm->value : "on", ev, sizeof(ev));
        if (qp > 0 && qp < (int)sizeof(query) - 2) query[qp++] = '&';
        qp += snprintf(query + qp, sizeof(query) - (size_t)qp, "%s=%s", fm->name, ev);
    }

    g_focus = FOC_NONE; g_activeFormIdx = -1;
    if (isPost)
    {
        tab_navigate_ex(t, action, 1, query);
    }
    else
    {
        char target[MAX_URL];
        char sep = strchr(action, '?') ? '&' : '?';
        snprintf(target, sizeof(target), "%s%c%s", action, sep, query);
        tab_navigate_ex(t, target, 1, 0);
    }
    paint_all();
}

static void do_open_file(void)
{
    OPENFILENAMEA ofn; memset(&ofn, 0, sizeof(ofn));
    char path[256]; memset(path, 0, sizeof(path));
    ofn.lStructSize = sizeof(ofn); ofn.hwndOwner = g_hwnd;
    ofn.lpstrFile = path; ofn.nMaxFile = sizeof(path);
    ofn.lpstrTitle = "Open Local HTML / PNG / JPEG / GIF / BMP / TXT";
    if (GetOpenFileNameA(&ofn) && path[0])
    {
        char furl[MAX_URL]; snprintf(furl, sizeof(furl), "file://%s", path);
        tab_navigate(g_tabs[g_activeTab], furl, 1);
        paint_all();
    }
}

static void do_save_file(void)
{
    TAB_STATE* t = g_tabs[g_activeTab];
    if (!t->rawBody || t->rawLen == 0) { MessageBoxA(g_hwnd, "No page content loaded.", "Save", 0); return; }
    OPENFILENAMEA ofn; memset(&ofn, 0, sizeof(ofn));
    char path[256]; s_copy(path, "C:/page.html", sizeof(path));
    ofn.lStructSize = sizeof(ofn); ofn.hwndOwner = g_hwnd;
    ofn.lpstrFile = path; ofn.nMaxFile = sizeof(path);
    ofn.lpstrTitle = "Save Page / Image As";
    if (GetSaveFileNameA(&ofn) && path[0])
    {
        HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
        if (h != INVALID_HANDLE_VALUE)
        {
            DWORD wr = 0; WriteFile(h, t->rawBody, t->rawLen, &wr, 0); CloseHandle(h);
            snprintf(t->status, sizeof(t->status), "Saved %d bytes to %s", (int)wr, path);
        }
        else snprintf(t->status, sizeof(t->status), "Failed saving to %s", path);
        paint_all();
    }
}

/* ============================================================================
 * Main Window Procedure
 * ============================================================================ */
static LRESULT BrowserWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CREATE)
    {
        g_hwnd = hwnd;
        g_memDC = CreateCompatibleDC(0);
        g_memBmp = CreateCompatibleBitmap(0, CLIENT_W, CLIENT_H);
        SelectObject(g_memDC, g_memBmp);
        apply_theme(1);
        bm_load_disk();

        char startUrl[MAX_URL]; s_copy(startUrl, "about:home", sizeof(startUrl));
        const char* cmd = GetCommandLineA();
        if (cmd && cmd[0])
        {
            const char* sp = strchr(cmd, ' ');
            if (sp) { while (*sp == ' ') sp++; if (*sp) s_copy(startUrl, sp, sizeof(startUrl)); }
        }
        open_new_tab(startUrl);
        SetTimer(hwnd, 1, 520, 0);
        compose_frame();
        return 0;
    }
    else if (msg == WM_TIMER)
    {
        if (g_focus != FOC_NONE) { g_caretBlink = !g_caretBlink; paint_all(); }
        return 0;
    }
    else if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps; HDC hdc = BeginPaint(hwnd, &ps);
        BitBlt(hdc, 0, 0, CLIENT_W, CLIENT_H, g_memDC, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    else if (msg == WM_LBUTTONDOWN)
    {
        int mx = (int)(lp & 0xFFFF), my = (int)((lp >> 16) & 0xFFFF);
        TAB_STATE* t = g_tabs[g_activeTab];

        for (int i = 0; i < g_tabCount; i++)
        {
            if (pt_in(&g_rcTabClose[i], mx, my)) { close_tab(i); paint_all(); return 0; }
            if (pt_in(&g_rcTab[i], mx, my)) { g_activeTab = i; g_focus = FOC_NONE; g_hoverLinkIdx = -1; sync_url_bar_from_active(); paint_all(); return 0; }
        }
        if (pt_in(&g_rcNewTab, mx, my))   { open_new_tab("about:home"); paint_all(); return 0; }
        if (pt_in(&g_rcThemeBtn, mx, my)) { apply_theme(!g_darkMode); paint_all(); return 0; }

        if (pt_in(&g_rcBack, mx, my))     { if (t->histPos > 0) { t->histPos--; tab_navigate(t, t->hist[t->histPos], 0); paint_all(); } return 0; }
        if (pt_in(&g_rcFwd, mx, my))      { if (t->histPos + 1 < t->histCount) { t->histPos++; tab_navigate(t, t->hist[t->histPos], 0); paint_all(); } return 0; }
        if (pt_in(&g_rcReload, mx, my))   { tab_navigate(t, t->url, 0); paint_all(); return 0; }
        if (pt_in(&g_rcHome, mx, my))     { tab_navigate(t, "about:home", 1); paint_all(); return 0; }
        if (pt_in(&g_rcSecBadge, mx, my)) { tab_navigate(t, "about:headers", 1); paint_all(); return 0; }
        if (pt_in(&g_rcUrlBox, mx, my))   { g_focus = FOC_URL; g_caretBlink = 1; paint_all(); return 0; }
        if (pt_in(&g_rcGo, mx, my))       { g_focus = FOC_NONE; tab_navigate(t, g_urlEdit, 1); paint_all(); return 0; }
        if (pt_in(&g_rcStar, mx, my))
        {
            int idx = bm_find(t->url);
            if (idx >= 0) { for (int k = idx; k < g_bookmarkCount - 1; k++) g_bookmarks[k] = g_bookmarks[k + 1]; g_bookmarkCount--; s_copy(t->status, "Removed bookmark", sizeof(t->status)); }
            else { bm_add_entry(t->title, t->url); s_copy(t->status, "Saved bookmark (C:/bookmarks.txt)", sizeof(t->status)); }
            bm_save_disk(); paint_all(); return 0;
        }
        if (pt_in(&g_rcFindBtn, mx, my)) { g_findOpen = !g_findOpen; g_focus = g_findOpen ? FOC_FIND : FOC_NONE; if (g_findOpen) find_update(0); paint_all(); return 0; }
        if (pt_in(&g_rcSrcBtn, mx, my))  { t->viewSource = !t->viewSource; if (t->rawBody) parse_html_document(t, (const char*)t->rawBody, t->rawLen, 0, 0); paint_all(); return 0; }
        if (pt_in(&g_rcOpenBtn, mx, my)) { do_open_file(); return 0; }
        if (pt_in(&g_rcSaveBtn, mx, my)) { do_save_file(); return 0; }

        for (int i = 0; i < g_bmPillCount; i++)
            if (pt_in(&g_rcBmPill[i], mx, my)) { g_focus = FOC_NONE; tab_navigate(t, g_bmPillUrl[i], 1); paint_all(); return 0; }

        if (g_findOpen)
        {
            if (pt_in(&g_rcFindBox, mx, my))   { g_focus = FOC_FIND; g_caretBlink = 1; paint_all(); return 0; }
            if (pt_in(&g_rcFindPrev, mx, my))  { find_update(-1); paint_all(); return 0; }
            if (pt_in(&g_rcFindNext, mx, my))  { find_update(1); paint_all(); return 0; }
            if (pt_in(&g_rcFindClose, mx, my)) { g_findOpen = 0; g_focus = FOC_NONE; paint_all(); return 0; }
        }

        if (pt_in(&g_rcScrollUp, mx, my))    { t->scrollY -= 60; paint_all(); return 0; }
        if (pt_in(&g_rcScrollDown, mx, my))  { t->scrollY += 60; paint_all(); return 0; }
        if (pt_in(&g_rcScrollThumb, mx, my)) { g_scrollDragging = 1; g_scrollDragOffY = my - g_rcScrollThumb.top; return 0; }
        if (pt_in(&g_rcScrollTrack, mx, my)) { int vh = g_rcView.bottom - g_rcView.top; t->scrollY += (my < g_rcScrollThumb.top) ? -(vh - 40) : (vh - 40); paint_all(); return 0; }

        /* Document Interaction (<summary>, Forms, Per-Span Links) */
        g_focus = FOC_NONE; g_activeFormIdx = -1;
        int li = find_line_at(t, mx, my);
        if (li >= 0)
        {
            DOC_LINE* ln = &t->lines[li];
            if (ln->kind == LK_SUMMARY && ln->detailsIdx >= 0 && ln->detailsIdx < MAX_DETAILS)
            {
                t->detailsOpen[ln->detailsIdx] = !t->detailsOpen[ln->detailsIdx];
                doc_compute_layout(t);
                paint_all();
                return 0;
            }
            if (ln->kind == LK_FORM_CTRL && ln->formIdx >= 0 && ln->formIdx < t->formCount)
            {
                DOC_FORM* fm = &t->forms[ln->formIdx];
                if (fm->kind == FC_CHECKBOX) { fm->checked = !fm->checked; paint_all(); return 0; }
                if (fm->kind == FC_RADIO)
                {
                    for (int k = 0; k < t->formCount; k++)
                        if (t->forms[k].kind == FC_RADIO && t->forms[k].formGroup == fm->formGroup && s_ieq(t->forms[k].name, fm->name))
                            t->forms[k].checked = 0;
                    fm->checked = 1; paint_all(); return 0;
                }
                if (fm->kind == FC_SELECT && fm->optCount > 0)
                {
                    fm->optSel = (fm->optSel + 1) % fm->optCount;
                    s_copy(fm->value, fm->opts[fm->optSel], sizeof(fm->value));
                    paint_all(); return 0;
                }
                if (fm->kind == FC_SUBMIT) { submit_form_group(t, ln->formIdx); return 0; }
                if (fm->kind == FC_RESET)
                {
                    for (int k = 0; k < t->formCount; k++)
                        if (t->forms[k].formGroup == fm->formGroup && (t->forms[k].kind == FC_TEXT || t->forms[k].kind == FC_PASSWORD || t->forms[k].kind == FC_TEXTAREA))
                            t->forms[k].value[0] = '\0';
                    paint_all(); return 0;
                }
                g_focus = FOC_FORM; g_activeFormIdx = ln->formIdx; g_caretBlink = 1;
                paint_all(); return 0;
            }
            int lidx = find_link_at(t, mx, my);
            if (lidx >= 0 && lidx < t->linkCount)
            {
                char href[MAX_URL]; s_copy(href, t->links[lidx].href, sizeof(href));
                tab_navigate(t, href, 1); paint_all(); return 0;
            }
        }
        paint_all(); return 0;
    }
    else if (msg == WM_RBUTTONDOWN)
    {
        int mx = (int)(lp & 0xFFFF), my = (int)((lp >> 16) & 0xFFFF);
        TAB_STATE* t = g_tabs[g_activeTab];
        int lidx = find_link_at(t, mx, my);
        if (lidx >= 0 && lidx < t->linkCount)
        {
            char href[MAX_URL]; s_copy(href, t->links[lidx].href, sizeof(href));
            open_new_tab(href); paint_all();
        }
        return 0;
    }
    else if (msg == WM_LBUTTONUP) { g_scrollDragging = 0; return 0; }
    else if (msg == WM_MOUSEMOVE)
    {
        int mx = (int)(lp & 0xFFFF), my = (int)((lp >> 16) & 0xFFFF);
        TAB_STATE* t = g_tabs[g_activeTab];
        if (g_scrollDragging)
        {
            int trackH = g_rcScrollTrack.bottom - g_rcScrollTrack.top;
            int thumbH = g_rcScrollThumb.bottom - g_rcScrollThumb.top;
            int maxScroll = t->docHeight - (g_rcView.bottom - g_rcView.top);
            if (maxScroll > 0 && trackH > thumbH)
            {
                int rel = (my - g_scrollDragOffY) - g_rcScrollTrack.top;
                if (rel < 0) rel = 0; if (rel > trackH - thumbH) rel = trackH - thumbH;
                t->scrollY = (rel * maxScroll) / (trackH - thumbH);
                paint_all();
            }
            return 0;
        }
        int nh = find_link_at(t, mx, my);
        if (nh != g_hoverLinkIdx) { g_hoverLinkIdx = nh; paint_all(); }
        return 0;
    }
    else if (msg == WM_KEYDOWN)
    {
        int vk = (int)(wp & 0xFF);
        int ctrl = (GetKeyState(VK_CONTROL) & 0x8000) ? 1 : 0;
        TAB_STATE* t = g_tabs[g_activeTab];

        if (ctrl)
        {
            if (vk == 'L') { g_focus = FOC_URL; g_caretBlink = 1; paint_all(); return 0; }
            if (vk == 'T') { open_new_tab("about:home"); paint_all(); return 0; }
            if (vk == 'W') { close_tab(g_activeTab); paint_all(); return 0; }
            if (vk == 'F') { g_findOpen = 1; g_focus = FOC_FIND; g_caretBlink = 1; paint_all(); return 0; }
            if (vk == 'U') { t->viewSource = !t->viewSource; if (t->rawBody) parse_html_document(t, (const char*)t->rawBody, t->rawLen, 0, 0); paint_all(); return 0; }
            if (vk == 'C' && g_focus == FOC_URL)
            {
                if (OpenClipboard(hwnd)) { EmptyClipboard(); SetClipboardData(CF_TEXT, (HANDLE)g_urlEdit); CloseClipboard(); s_copy(t->status, "Copied URL", sizeof(t->status)); paint_all(); }
                return 0;
            }
            if (vk == 'V' && g_focus == FOC_URL)
            {
                if (OpenClipboard(hwnd)) { const char* c = (const char*)GetClipboardData(CF_TEXT); if (c && c[0]) { s_copy(g_urlEdit, c, sizeof(g_urlEdit)); g_urlEditLen = (int)strlen(g_urlEdit); } CloseClipboard(); paint_all(); }
                return 0;
            }
        }
        if (vk == VK_F5) { tab_navigate(t, t->url, 0); paint_all(); return 0; }

        if (g_focus == FOC_URL)
        {
            if (vk == VK_RETURN) { g_focus = FOC_NONE; tab_navigate(t, g_urlEdit, 1); paint_all(); return 0; }
            if (vk == VK_ESCAPE) { g_focus = FOC_NONE; sync_url_bar_from_active(); paint_all(); return 0; }
            if (vk == VK_BACK && g_urlEditLen > 0) { g_urlEdit[--g_urlEditLen] = '\0'; paint_all(); return 0; }
            if (vk == VK_DELETE) { g_urlEdit[0] = '\0'; g_urlEditLen = 0; paint_all(); return 0; }
            return 0;
        }
        if (g_focus == FOC_FIND)
        {
            if (vk == VK_RETURN) { find_update(1); paint_all(); return 0; }
            if (vk == VK_ESCAPE) { g_findOpen = 0; g_focus = FOC_NONE; paint_all(); return 0; }
            if (vk == VK_BACK && g_findLen > 0) { g_findQuery[--g_findLen] = '\0'; find_update(0); paint_all(); return 0; }
            return 0;
        }
        if (g_focus == FOC_FORM && g_activeFormIdx >= 0 && g_activeFormIdx < t->formCount)
        {
            DOC_FORM* fm = &t->forms[g_activeFormIdx];
            int fl = (int)strlen(fm->value);
            if (vk == VK_RETURN) { submit_form_group(t, g_activeFormIdx); return 0; }
            if (vk == VK_ESCAPE) { g_focus = FOC_NONE; g_activeFormIdx = -1; paint_all(); return 0; }
            if (vk == VK_BACK && fl > 0) { fm->value[fl - 1] = '\0'; paint_all(); return 0; }
            return 0;
        }

        int viewH = g_rcView.bottom - g_rcView.top;
        if (vk == VK_UP)   { t->scrollY -= 32; paint_all(); }
        else if (vk == VK_DOWN) { t->scrollY += 32; paint_all(); }
        else if (vk == VK_PRIOR || vk == JG_KEY_PAGEUP)   { t->scrollY -= (viewH - 40); paint_all(); }
        else if (vk == VK_NEXT  || vk == JG_KEY_PAGEDOWN) { t->scrollY += (viewH - 40); paint_all(); }
        else if (vk == VK_HOME  || vk == JG_KEY_HOME)     { t->scrollY = 0; paint_all(); }
        else if (vk == VK_END   || vk == JG_KEY_END)      { t->scrollY = t->docHeight; paint_all(); }
        else if (vk == VK_BACK && t->histPos > 0) { t->histPos--; tab_navigate(t, t->hist[t->histPos], 0); paint_all(); }
        return 0;
    }
    else if (msg == WM_CHAR)
    {
        int ch = (int)(wp & 0xFF);
        int ctrl = (GetKeyState(VK_CONTROL) & 0x8000) ? 1 : 0;
        if (ctrl || ch < 0x20 || ch >= 0x7F) return 0;

        if (g_focus == FOC_URL && g_urlEditLen < MAX_URL - 1)
        {
            g_urlEdit[g_urlEditLen++] = (char)ch; g_urlEdit[g_urlEditLen] = '\0'; paint_all();
        }
        else if (g_focus == FOC_FIND && g_findLen < (int)sizeof(g_findQuery) - 1)
        {
            g_findQuery[g_findLen++] = (char)ch; g_findQuery[g_findLen] = '\0'; find_update(0); paint_all();
        }
        else if (g_focus == FOC_FORM && g_activeFormIdx >= 0 && g_activeFormIdx < g_tabs[g_activeTab]->formCount)
        {
            DOC_FORM* fm = &g_tabs[g_activeTab]->forms[g_activeFormIdx];
            int fl = (int)strlen(fm->value);
            if (fl < (int)sizeof(fm->value) - 1) { fm->value[fl] = (char)ch; fm->value[fl + 1] = '\0'; paint_all(); }
        }
        return 0;
    }
    else if (msg == WM_DESTROY)
    {
        KillTimer(hwnd, 1);
        for (int i = 0; i < g_tabCount; i++) tab_destroy(g_tabs[i]);
        g_tabCount = 0;
        if (g_memBmp) DeleteObject(g_memBmp);
        if (g_memDC) DeleteDC(g_memDC);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    BYTE wsaBuf[32];
    WSAStartup(0x0202, wsaBuf);

    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = BrowserWndProc;
    wc.hbrBackground = CreateSolidBrush(RGB_W32(15, 23, 42));
    wc.lpszClassName = "JGMiniWebBrowserPro3";
    RegisterClassA(&wc);

    HWND hwnd = CreateWindowExA(0, "JGMiniWebBrowserPro3", "JG Mini Web Browser Pro v3",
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

    WSACleanup();
    ExitProcess(0);
}
