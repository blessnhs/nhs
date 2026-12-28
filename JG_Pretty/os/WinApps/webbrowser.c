/*
 * webbrowser.c - JG Mini Web Browser Pro v7.0 (Standalone Windows 64-bit PE32+ .exe)
 *
 * Pure WinApps executable (zero browser bloat in OS kernel):
 *   - HTTPS (TLS 1.3 & TLS 1.2, X25519 + AES-128-GCM / ChaCha20-Poly1305 + SNI) via tls_client.c
 *   - HTTP/1.1 (DNS, 301/302/307/308 redirects, chunked transfer, gzip, GET & POST)
 *   - Embedded JavaScript + DOM Engine + Interactive JS Console via js_engine.c
 *   - In-Browser Video Engine (MP4 H.264 Baseline + AAC-LC Audio + YouTube Storyboard Cinema + HTML5 <video>) via web_video.c
 *   - Live www.youtube.com Search, Thumbnails & Watch Player + www.google.com Web & Image Search
 *   - Multi-format Web Images (PNG, JPEG, GIF, BMP, WebP, Base64) via img_decode.c
 *   - Private tabs, session restore, tracker blocking, downloads, menu (browser_core.h, browser_modern.h)
 */

#include "tls_client.h"
#include "img_decode.h"
#include "js_engine.h"
#include "yt_decipher.h"
#include "web_video.h"
#include "web_auth.h"
#include "web_html5.h"
#include "web_layout.h"
#include "Brotli/include/brotli/decode.h"
#define JG_EUCKR_LEAD_MIN 0xA1
#include "utf8_euckr.h"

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
#define WM_KEYUP             0x0101
#define WM_CHAR              0x0102
#define WM_TIMER             0x0113
#define WM_MOUSEMOVE         0x0200
#define WM_LBUTTONDOWN       0x0201
#define WM_LBUTTONUP         0x0202
#define WM_RBUTTONDOWN       0x0204
#define WM_MOUSEWHEEL        0x020A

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
#define VK_UP                0x26
#define VK_DOWN              0x28
#define VK_DELETE            0x2E
#define VK_F5                0x74
#define VK_F11               0x7A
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
typedef struct {
    WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds;
} SYSTEMTIME;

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
DLLIMP HDC     GetDC(HWND hwnd);
DLLIMP int     ReleaseDC(HWND hwnd, HDC hdc);
DLLIMP int     InvalidateRect(HWND hwnd, const RECT* rc, int erase);
DLLIMP int     GetClientRect(HWND hwnd, RECT* rc);
DLLIMP int     SetWindowPos(HWND hwnd, HWND after, int x, int y, int cx, int cy, UINT flags);
DLLIMP int     GetSystemMetrics(int nIndex);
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
DLLIMP int     DeleteFileA(const char* path);
DLLIMP int     GetSaveFileNameA(OPENFILENAMEA* ofn);

DLLIMP HANDLE  CreateFileA(const char* name, DWORD acc, DWORD share, void* sec, DWORD disp, DWORD flg, HANDLE tmpl);
DLLIMP int     ReadFile(HANDLE h, void* buf, DWORD n, DWORD* rd, void* ov);
DLLIMP int     WriteFile(HANDLE h, const void* buf, DWORD n, DWORD* wr, void* ov);
DLLIMP int     CloseHandle(HANDLE h);
DLLIMP DWORD   GetFileSize(HANDLE h, DWORD* hi);
DLLIMP DWORD   GetLogicalDrives(void);
DLLIMP DWORD   GetTickCount(void);
DLLIMP HANDLE  CreateThread(void* sec, size_t stack, DWORD (*start)(void*), void* arg, DWORD flags, DWORD* id);
DLLIMP void*   GetModuleHandleA(const char* name);
DLLIMP void*   GetProcAddress(void* module, const char* name);
DLLIMP void    GetLocalTime(SYSTEMTIME* st);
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
typedef struct { unsigned long long fd; short events, revents; } POLLFD_T;
DLLIMP int      WSAPoll(POLLFD_T* fds, DWORD n, int timeout);

DLLIMP void*   malloc(size_t sz);
DLLIMP void*   calloc(size_t n, size_t sz);
DLLIMP void*   realloc(void* p, size_t sz);
DLLIMP void    free(void* p);
DLLIMP void*   memcpy(void* d, const void* s, size_t n);
DLLIMP void*   memmove(void* d, const void* s, size_t n);
DLLIMP void*   memset(void* d, int v, size_t n);
DLLIMP int     memcmp(const void* a, const void* b, size_t n);
DLLIMP size_t  strlen(const char* s);
DLLIMP int     strcmp(const char* a, const char* b);
DLLIMP char*   strchr(const char* s, int c);
DLLIMP char*   strstr(const char* h, const char* n);
DLLIMP int     atoi(const char* s);
DLLIMP int     snprintf(char* buf, size_t cap, const char* fmt, ...);
DLLIMP int     JG_ImeIsKorean(void);
DLLIMP int     JG_ImeToggle(void);
DLLIMP int     JG_LaunchFile(const char* path, char* errBuf, int errCap);
DLLIMP void    JG_WriteDebugLog(const char* tag, const char* text);

/* ============================================================================
 * Browser Configuration & Rich Document Model
 * ============================================================================ */
#define WIN_W               960
#define WIN_H               640
#define CLIENT_W            (g_clientW)
#define CLIENT_H            (g_clientH)
#define CHAR_W              8
#define CHAR_H              16

#define MAX_TABS            8
#define MAX_URL             2048
#define MAX_TITLE           64
#define MAX_LINES           2304
#define MAX_LINE_TEXT       124
#define MAX_SPANS_PER_LINE  16
#define MAX_LINKS           384
#define MAX_FORMS           48
#define MAX_FORM_OPTS       8
#define MAX_IMAGES          56
#define MAX_CANVASES        16
#define PAGE_CANVASES       96
#define MAX_DETAILS         16
#define MAX_CSS_RULES       64
#define MAX_HIST_PER_TAB    24
#define MAX_GLOBAL_HIST     200
#define MAX_BOOKMARKS       24
#define HTTP_MAX_BODY       (24 * 1024 * 1024)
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
    LK_IMG_ROW,
    LK_VIDEO,
    LK_AUDIO,
    LK_CANVAS,
    LK_IFRAME,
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
    FC_RESET,
    FC_HIDDEN,
    FC_BUTTON,
    FC_RANGE,
    FC_COLOR,
    FC_DATE,
    FC_NUMBER
};

/* Focus Targets */
enum { FOC_NONE = 0, FOC_URL, FOC_FIND, FOC_FORM, FOC_JS, FOC_PAGE };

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
    short    canvasIdx;    /* -1 if none */
    short    rowImgs[6];   /* Images side-by-side for LK_IMG_ROW: up to 4, 6 when rowTall */
    BYTE     rowImgCount;
    BYTE     rowTall;      /* 9:16 pictures (YouTube Shorts) */
    short    detailsIdx;   /* >=0 if inside or header of a <details> block */
    BYTE     isDetailsHdr; /* 1 if <summary> header line */
    short    progVal;      /* 0..100 for LK_PROGRESS / meter */
    BYTE     isMeter;
    BYTE     hasBorder;
    DWORD    borderColor;
    char     elemId[32];   /* HTML id="..." for JS document.getElementById() */
    char     tagName[16];
    char     className[48];
    char     onclick[160];
    BYTE     jsHidden;     /* 1 if JS set elem.style.display = "none" */
    int      yPos;
    int      height;
} DOC_LINE;

typedef struct { char href[MAX_URL]; } DOC_LINK;

typedef struct {
    BYTE  kind;       /* FC_* */
    BYTE  formGroup;
    BYTE  checked;    /* checkbox / radio */
    BYTE  isPost;
    BYTE  disabled;
    BYTE  readonly;
    int   rangeMin, rangeMax, rangeStep;
    DWORD colorVal;
    char  id[32];
    char  className[48];
    char  onclick[160];
    char  onchange[160];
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
    char        id[32];
    char        className[48];
    int         w, h;
    WEB_CANVAS* cv;
    short       lineIdx;
} DOC_CANVAS;

typedef struct {
    char  src[MAX_URL];
    char  alt[64];
    char  fmt[8];
    int   w, h;
    int   reqW, reqH;
    short linkIdx;
    BYTE  fullView;
    BYTE  hasBlendBg;
    BYTE  failed;
    BYTE  inFlight;
    DWORD blendBg;
    BYTE* bgra;
} DOC_IMAGE;

typedef struct {
    char  selector[40]; /* "h1", ".note", "#hero", "div.card" */
    BYTE  hasFg, hasBg, hasBorder, bold, italic, underline, strike, align, hidden;
    DWORD fg, bg, borderCol;
} CSS_RULE;

typedef struct {
    char      url[MAX_URL];
    char      title[MAX_TITLE];
    char      status[180];
    char      tlsInfo[48];
    char      cert[128];        /* who vouches for the server */
    char      certHost[128];    /* the warning about the certificate of this host is shown */
    char      certUrl[MAX_URL];
    int       tlsVer;
    char      headers[8192];
    char      referrer[MAX_URL];    /* document.referrer */
    int       navFrom;              /* the next address comes from the page, not from the user */
    char*     navLong;              /* the next address if it is longer than MAX_URL */
    char      contentType[64];
    int       httpStatus;

    char      hist[MAX_HIST_PER_TAB][MAX_URL];
    int       histCount;
    int       histPos;
    int       histScroll[MAX_HIST_PER_TAB]; /* where each page was left */

    int       isPrivate;     /* no history, no stored cookies */
    int       sleeping;      /* restored tab: url is known, page not loaded yet */
    int       blockedCount;  /* tracker requests blocked on this page */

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

    DOC_CANVAS canvases[MAX_CANVASES];
    int        canvasCount;

    BYTE      detailsOpen[MAX_DETAILS];
    int       detailsCount;

    BYTE*      rawBody;
    DWORD      rawLen;
    int        viewSource;

    JS_ENGINE* js;
    WEB_VIDEO* video;
    char       ytVidId[24];
    char       shAuthor[48];   /* YouTube Shorts: shown next to the video */
    char       shViews[24];
    int        driveApp;       /* shows about:drive (web_drive.h) */
    int        ytPrefQuality;
    int        ytPage;         /* the page is one of web_youtube.h */
    int        ytWide;         /* how the list of that page looks (web_yt_page.h) */
    char       ytApi[16];
    DWORD      ytTick;
    int        audioActive;
    int        audioPlaying;
    int        audioMuted;
    unsigned int audioLastTickMs;
    unsigned int audioPosMs;
    unsigned int audioDurMs;
    char       audioSrc[MAX_URL];
    char       audioTitle[64];
    char       audioId[32];
    char       docCookie[1024];
    int        nextDynId;
    int        jsNeedsRepaint;
    int        jsConsoleOpen;
    int        logCount;        /* lines of this page in JGOSDBG.LOG */
    char       jsAlertMsg[128];
    char       jsDocWrite[4096];
    char       jsPendingNav[MAX_URL];
    int        scriptCount;
    int        extScriptCount;
    int        isNaverPortal;
    struct NAVER_PORTAL_TAG* naver;
    int        isWebtoonPortal;
    struct WEBTOON_PORTAL_TAG* webtoon;
    int        isModernPage;
    struct MODERN_PAGE_TAG* modern;

    WL_PAGE*   page;          /* laid out page, see web_view.h */
    int        pageSerial;    /* counts pages, so late answers can be told apart */
    int        pageNews;      /* images arrived since the last paint */
    DWORD      pagePaintTick;
    char       pageFrag[64];  /* "#name" of the address, until the first layout */
    int        pageSheet;     /* next style sheet to fetch */
    int        pageRan;       /* the scripts of the page have been started */
    int        pageZoom;      /* percent, 0 = 100 */
    int        pageLastY, pageLastW;
    int        jsHistory;     /* history.go() of a script */
    int        histDoc[MAX_HIST_PER_TAB];     /* pageSerial of entries that need no loading */
    int        histKey[MAX_HIST_PER_TAB];
    struct { int node; WEB_CANVAS* cv; } pageCv[PAGE_CANVASES];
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
static int        g_clientW = 956;
static int        g_clientH = 610;
static int        g_memBmpW = 0;
static int        g_memBmpH = 0;
static int        g_isMaximized = 0;
static int        g_savedWinW = WIN_W;
static int        g_savedWinH = WIN_H;
static int        g_resizeDragging = 0;
static int        g_resizeStartX = 0;
static int        g_resizeStartY = 0;
static int        g_resizeBaseW = WIN_W;
static int        g_resizeBaseH = WIN_H;

static TAB_STATE* g_tabs[MAX_TABS];
static int        g_tabCount = 0;
static int        g_activeTab = 0;

static int        g_darkMode = 0;
static int        g_readerMode = 0;
static THEME      g_th;

static int        g_focus = FOC_NONE;
static int        g_mouseX = 0, g_mouseY = 0;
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
static RECT g_rcNewTab, g_rcWinSmall, g_rcWinBig, g_rcWinMax, g_rcThemeBtn, g_rcReaderBtn, g_rcResizeGrip, g_rcImeBtn;
static RECT g_rcBack, g_rcFwd, g_rcReload, g_rcHome, g_rcSecBadge;
static RECT g_rcUrlBox, g_rcGo, g_rcStar, g_rcFindBtn, g_rcJsBtn, g_rcSrcBtn, g_rcOpenBtn, g_rcSaveBtn, g_rcAcctBtn;
static WEB_AUTH* g_auth = 0;
static RECT g_rcBmPill[12];
static int  g_bmPillCount = 0;
static char g_bmPillUrl[12][MAX_URL];
static RECT g_rcFindBox, g_rcFindPrev, g_rcFindNext, g_rcFindClose;
static RECT g_rcJsBox, g_rcJsRun, g_rcJsClear, g_rcJsClose, g_rcAlertClose;
static char g_jsEdit[160];
static int  g_jsEditLen = 0;
static int  g_timerTickCount = 0;
static int  g_vidRectValid = 0;
static RECT g_rcVidBox, g_rcVidCanvas, g_rcVidCanvasFull, g_rcVidBar, g_rcVidPlay, g_rcVidBack, g_rcVidFwd, g_rcVidStop, g_rcVidMute, g_rcVidSpeed;
static RECT g_rcShPrev, g_rcShNext;
static int  g_audioRectValid = 0;
static RECT g_rcAudioBox, g_rcAudioPlay, g_rcAudioStop, g_rcAudioMute, g_rcAudioBar;
static RECT g_rcView, g_rcScrollUp, g_rcScrollDown, g_rcScrollTrack, g_rcScrollThumb;

static void tab_navigate(TAB_STATE* t, const char* targetUrl, int pushHist);
static void tab_navigate_ex(TAB_STATE* t, const char* targetUrl, int pushHist, const char* postBody);
static void paint_all(void);
static int  page_on(const TAB_STATE* t);
static void page_open(TAB_STATE* t);
static int  g_engineOn;
static int  yt_webIn;
static int  g_ytBot;                    /* YouTube wants to know that this is a person */
static void page_run_scripts(TAB_STATE* t);
static void do_save_file(void);
static int  js_cb_dom(void* ctx, int op, int node, int num, const char* a, const char* b, char** out);
static WEB_CANVAS* page_canvas(TAB_STATE* t, int node);
static int js_cb_canvas_draw(void* ctx, int node, int kind, const double* s, int ns, const double* path, int np, const char* text, const double* paint, int nq, int srcNode, double* out);
static void page_fresh(TAB_STATE* t);
static int  js_cb_module(void* ctx, const char* base, const char* name, char* outUrl, int cap, char** body, int* len);
static void page_drop(TAB_STATE* t);
static void page_find(TAB_STATE* t, int dir);
static void page_toggle(TAB_STATE* t);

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
    int first = s_tolower((unsigned char)needle[0]);
    for (const char* p = hay; *p; p++)
    {
        if (s_tolower((unsigned char)*p) != first) continue;
        int i = 1;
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
    for (int i = 0; src[i] && o < cap - 10; i++)
    {
        unsigned char c = (unsigned char)src[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~')
            dst[o++] = (char)c;
        else if (c == ' ') dst[o++] = '+';
        else if ((c & 0xF0U) == 0xE0U && src[i + 1] && src[i + 2] &&
                 (((unsigned char)src[i + 1] & 0xC0U) == 0x80U) &&
                 (((unsigned char)src[i + 2] & 0xC0U) == 0x80U))
        {
            /* Already valid 3-byte UTF-8 (e.g. decoded from URL query param): percent-encode verbatim */
            for (int k = 0; k < 3; k++)
            {
                unsigned char b = (unsigned char)src[i + k];
                dst[o++] = '%'; dst[o++] = hx[(b >> 4) & 0xF]; dst[o++] = hx[b & 0xF];
            }
            i += 2;
        }
        else if ((c & 0xE0U) == 0xC0U && src[i + 1] && (((unsigned char)src[i + 1] & 0xC0U) == 0x80U) &&
                 !(jg_euckr_is_lead(c) && (unsigned char)src[i + 1] >= 0xA1U)) /* Korean letters such as C1 A1 look the same */
        {
            for (int k = 0; k < 2; k++)
            {
                unsigned char b = (unsigned char)src[i + k];
                dst[o++] = '%'; dst[o++] = hx[(b >> 4) & 0xF]; dst[o++] = hx[b & 0xF];
            }
            i += 1;
        }
        else if (jg_euckr_is_lead(c) && src[i + 1])
        {
            unsigned short ek = ((unsigned short)c << 8) | (unsigned char)src[i + 1];
            unsigned short ucs = jg_euckr_to_ucs(ek);
            if (ucs >= 0x0800U)
            {
                unsigned char u[3] = {
                    (unsigned char)(0xE0U | (ucs >> 12)),
                    (unsigned char)(0x80U | ((ucs >> 6) & 0x3FU)),
                    (unsigned char)(0x80U | (ucs & 0x3FU))
                };
                for (int k = 0; k < 3; k++) { dst[o++] = '%'; dst[o++] = hx[(u[k] >> 4) & 0xF]; dst[o++] = hx[u[k] & 0xF]; }
            }
            i++;
        }
        else { dst[o++] = '%'; dst[o++] = hx[(c >> 4) & 0xF]; dst[o++] = hx[c & 0xF]; }
    }
    dst[o] = '\0';
}

static void url_decode(const char* src, char* dst, int cap)
{
    int o = 0;
    for (int i = 0; src && src[i] && o < cap - 1; i++)
    {
        if (src[i] == '+') dst[o++] = ' ';
        else if (src[i] == '%' && src[i + 1] && src[i + 2])
        {
            int h1 = hex_val(src[i + 1]), h2 = hex_val(src[i + 2]);
            if (h1 >= 0 && h2 >= 0) { dst[o++] = (char)((h1 << 4) | h2); i += 2; }
            else dst[o++] = src[i];
        }
        else dst[o++] = src[i];
    }
    dst[o] = '\0';
}

static int extract_query_param(const char* url, const char* key, char* out, int cap)
{
    out[0] = '\0';
    if (!url || !key || !key[0]) return 0;
    const char* q = strchr(url, '?');
    if (!q) return 0;
    q++;
    int klen = (int)strlen(key);
    while (*q)
    {
        const char* amp = strchr(q, '&');
        int segLen = amp ? (int)(amp - q) : (int)strlen(q);
        if (segLen > klen && q[klen] == '=' && s_istarts(q, key))
        {
            char raw[MAX_URL];
            int vlen = segLen - klen - 1;
            if (vlen >= (int)sizeof(raw)) vlen = (int)sizeof(raw) - 1;
            memcpy(raw, q + klen + 1, (size_t)vlen);
            raw[vlen] = '\0';
            url_decode(raw, out, cap);
            return 1;
        }
        if (!amp) break;
        q = amp + 1;
    }
    return 0;
}

static void html_unescape_inplace(char* s)
{
    if (!s) return;
    char* r = s;
    char* w = s;
    while (*r)
    {
        if (*r == '&')
        {
            if (s_istarts(r, "&amp;"))       { *w++ = '&';  r += 5; continue; }
            if (s_istarts(r, "&quot;"))      { *w++ = '"';  r += 6; continue; }
            if (s_istarts(r, "&#39;") || s_istarts(r, "&apos;")) { *w++ = '\''; r += (r[1] == '#' ? 5 : 6); continue; }
            if (s_istarts(r, "&lt;"))        { *w++ = '<';  r += 4; continue; }
            if (s_istarts(r, "&gt;"))        { *w++ = '>';  r += 4; continue; }
            if (s_istarts(r, "&nbsp;"))      { *w++ = ' ';  r += 6; continue; }
            if (r[1] == '#')
            {
                const char* q = r + 2; int val = 0;
                if (*q == 'x' || *q == 'X') { q++; while (hex_val(*q) >= 0) { val = (val << 4) | hex_val(*q); q++; } }
                else { while (*q >= '0' && *q <= '9') { val = val * 10 + (*q - '0'); q++; } }
                if (*q == ';')
                {
                    if (val >= 32 && val < 127) *w++ = (char)val;
                    else if (val == 183) *w++ = '*';
                    else if (val == 174) *w++ = 'R';
                    else if (val == 169) *w++ = 'c';
                    else *w++ = ' ';
                    r = (char*)(q + 1);
                    continue;
                }
            }
        }
        *w++ = *r++;
    }
    *w = '\0';
}

/* Rewrite Bing ts*.mm.bing.net thumbnails to th.bing.com (verified TLS 1.3 ChaCha20) */
static void rewrite_bing_thumb_url(const char* inUrl, char* outUrl, int cap, int reqW, int reqH)
{
    if (!inUrl || !inUrl[0]) { outUrl[0] = '\0'; return; }
    const char* mm = s_istrstr(inUrl, ".mm.bing.net/th");
    if (mm)
    {
        const char* tail = mm + 12; /* points to "/th..." */
        if (reqW > 0 && reqH > 0)
        {
            char sep = strchr(tail, '?') ? '&' : '?';
            snprintf(outUrl, (size_t)cap, "https://th.bing.com%s%cw=%d&h=%d&c=7", tail, sep, reqW, reqH);
        }
        else snprintf(outUrl, (size_t)cap, "https://th.bing.com%s", tail);
        return;
    }
    if (reqW > 0 && reqH > 0 && s_istrstr(inUrl, "th.bing.com/th"))
    {
        char sep = strchr(inUrl, '?') ? '&' : '?';
        snprintf(outUrl, (size_t)cap, "%s%cw=%d&h=%d&c=7", inUrl, sep, reqW, reqH);
        return;
    }
    s_copy(outUrl, inUrl, cap);
}

/* Unwrap Google /url?q=... and Bing /ck/a?...&u=a1<base64url> redirect URLs */
static void unwrap_redirect_url(const char* inUrl, char* outUrl, int cap)
{
    if (!inUrl || !inUrl[0]) { outUrl[0] = '\0'; return; }
    if (s_istrstr(inUrl, "bing.com/ck/a"))
    {
        char uval[MAX_URL];
        if (extract_query_param(inUrl, "u", uval, sizeof(uval)) && uval[0] == 'a' && uval[1] == '1')
        {
            char b64[MAX_URL];
            int n = 0;
            for (const char* p = uval + 2; *p && n < (int)sizeof(b64) - 4; p++)
            {
                if (*p == '-') b64[n++] = '+';
                else if (*p == '_') b64[n++] = '/';
                else b64[n++] = *p;
            }
            while ((n & 3) != 0 && n < (int)sizeof(b64) - 1) b64[n++] = '=';
            b64[n] = '\0';
            img_u8* dec = 0; img_u32 decLen = 0;
            if (img_base64_decode(b64, (img_u32)n, &dec, &decLen) && dec && decLen > 7)
            {
                DWORD cl = (decLen < (DWORD)(cap - 1)) ? decLen : (DWORD)(cap - 1);
                memcpy(outUrl, dec, cl);
                outUrl[cl] = '\0';
                free(dec);
                if (s_istarts(outUrl, "http://") || s_istarts(outUrl, "https://")) return;
            }
            else if (dec) free(dec);
        }
    }
    if (s_istrstr(inUrl, "google.com/url?") || s_istarts(inUrl, "/url?"))
    {
        char qv[MAX_URL];
        if ((extract_query_param(inUrl, "q", qv, sizeof(qv)) || extract_query_param(inUrl, "url", qv, sizeof(qv))) &&
            (s_istarts(qv, "http://") || s_istarts(qv, "https://")))
        {
            s_copy(outUrl, qv, cap);
            return;
        }
    }
    s_copy(outUrl, inUrl, cap);
}

/* Map common UTF-8 Korean UI tokens to readable ASCII (for JG OS 8x16 ASCII font) */
static const char* map_utf8_token(const char* p, DWORD rem, int* outConsume)
{
    static const struct { const BYTE seq[12]; int len; const char* ascii; } kMap[] = {
        { {0xEC,0x9D,0xB4,0xEB,0xAF,0xB8,0xEC,0xA7,0x80}, 9, "Images" },
        { {0xEA,0xB2,0x80,0xEC,0x83,0x89}, 6, "Search" },
        { {0xEB,0xA1,0x9C,0xEA,0xB7,0xB8,0xEC,0x9D,0xB8}, 9, "Sign in" },
        { {0xED,0x95,0x9C,0xEA,0xB5,0xAD,0xEC,0x96,0xB4}, 9, "Korean" },
        { {0xEB,0x89,0xB4,0xEC,0x8A,0xA4}, 6, "News" },
        { {0xEB,0x8F,0x99,0xEC,0x98,0x81,0xEC,0x83,0x81}, 9, "Videos" },
        { {0xEC,0xA7,0x80,0xEB,0x8F,0x84}, 6, "Maps" },
        { {0xEC,0x87,0xBC,0xED,0x95,0x91}, 6, "Shopping" },
        { {0xEB,0x8B,0xA4,0xEC,0x9D,0x8C}, 6, "Next" },
        { {0xEC,0x9D,0xB4,0xEC,0xA0,0x84}, 6, "Prev" }
    };
    for (int i = 0; i < (int)(sizeof(kMap) / sizeof(kMap[0])); i++)
    {
        if (rem >= (DWORD)kMap[i].len)
        {
            int eq = 1;
            for (int j = 0; j < kMap[i].len; j++)
                if ((BYTE)p[j] != kMap[i].seq[j]) { eq = 0; break; }
            if (eq) { *outConsume = kMap[i].len; return kMap[i].ascii; }
        }
    }
    return 0;
}

static void strip_html_to_ascii(const char* src, DWORD len, char* out, int cap)
{
    int o = 0, inTag = 0;
    DWORD i = 0;
    while (i < len && o < cap - 1)
    {
        BYTE c = (BYTE)src[i];
        if (c == '<') { inTag = 1; i++; continue; }
        if (c == '>') { inTag = 0; i++; if (o > 0 && out[o - 1] != ' ') out[o++] = ' '; continue; }
        if (inTag) { i++; continue; }
        if (c == '&')
        {
            if (s_istarts(src + i, "&amp;"))       { out[o++] = '&'; i += 5; continue; }
            if (s_istarts(src + i, "&quot;"))      { out[o++] = '"'; i += 6; continue; }
            if (s_istarts(src + i, "&lt;"))        { out[o++] = '<'; i += 4; continue; }
            if (s_istarts(src + i, "&gt;"))        { out[o++] = '>'; i += 4; continue; }
            if (s_istarts(src + i, "&nbsp;"))      { if (o > 0 && out[o - 1] != ' ') out[o++] = ' '; i += 6; continue; }
            if (s_istarts(src + i, "&#39;") || s_istarts(src + i, "&apos;")) { out[o++] = '\''; i += (src[i + 1] == '#' ? 5 : 6); continue; }
            if (i + 2 < len && src[i + 1] == '#')
            {
                DWORD q = i + 2; int val = 0;
                if (q < len && (src[q] == 'x' || src[q] == 'X')) { q++; while (q < len && hex_val(src[q]) >= 0) { val = (val << 4) | hex_val(src[q]); q++; } }
                else { while (q < len && src[q] >= '0' && src[q] <= '9') { val = val * 10 + (src[q] - '0'); q++; } }
                if (q < len && src[q] == ';')
                {
                    if (val >= 32 && val < 127) out[o++] = (char)val;
                    else if (val == 183) out[o++] = '*';
                    else if (o > 0 && out[o - 1] != ' ') out[o++] = ' ';
                    i = q + 1; continue;
                }
            }
            out[o++] = '&'; i++; continue;
        }
        if (c >= 0x80)
        {
            char tmp[4]; int cons = 0;
            int w = jg_utf8_step_to_euckr(src + i, len - i, tmp, sizeof(tmp), &cons);
            if (cons <= 0) cons = 1;
            if (w > 0 && o + w < cap)
            {
                for (int k = 0; k < w; k++) out[o++] = tmp[k];
            }
            i += (DWORD)cons;
            continue;
        }
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
        if (c == ' ' && (o == 0 || out[o - 1] == ' ')) { i++; continue; }
        if (c >= 0x20 && c < 0x7F) out[o++] = (char)c;
        i++;
    }
    while (o > 0 && out[o - 1] == ' ') o--;
    out[o] = '\0';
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
        g_th.chromeBg     = RGB_W32(226, 232, 240);
        g_th.tabBg        = RGB_W32(212, 220, 232);
        g_th.tabActiveBg  = RGB_W32(255, 255, 255);
        g_th.tabBorder    = RGB_W32(186, 198, 214);
        g_th.accent       = RGB_W32(37, 99, 235);
        g_th.toolbarBg    = RGB_W32(248, 250, 252);
        g_th.btnBg        = RGB_W32(238, 242, 248);
        g_th.btnText      = RGB_W32(15, 23, 42);
        g_th.inputBg      = RGB_W32(255, 255, 255);
        g_th.inputBorder  = RGB_W32(190, 202, 218);
        g_th.inputFocus   = RGB_W32(37, 99, 235);
        g_th.inputText    = RGB_W32(15, 23, 42);
        g_th.bmBarBg      = RGB_W32(241, 245, 249);
        g_th.bmPillBg     = RGB_W32(255, 255, 255);
        g_th.viewBg       = RGB_W32(255, 255, 255);
        g_th.viewBorder   = RGB_W32(214, 222, 234);
        g_th.textNormal   = RGB_W32(18, 24, 38);
        g_th.textMuted    = RGB_W32(100, 116, 139);
        g_th.h1Color      = RGB_W32(15, 23, 42);
        g_th.h2Color      = RGB_W32(29, 78, 216);
        g_th.h3Color      = RGB_W32(15, 118, 110);
        g_th.h4Color      = RGB_W32(109, 40, 217);
        g_th.linkColor    = RGB_W32(37, 99, 235);
        g_th.linkHover    = RGB_W32(29, 78, 216);
        g_th.hrColor      = RGB_W32(226, 232, 240);
        g_th.quoteBg      = RGB_W32(241, 245, 249);
        g_th.quoteBar     = RGB_W32(37, 99, 235);
        g_th.codeBg       = RGB_W32(241, 245, 249);
        g_th.codeText     = RGB_W32(15, 118, 110);
        g_th.markBg       = RGB_W32(254, 240, 138);
        g_th.markText     = RGB_W32(15, 23, 42);
        g_th.kbdBg        = RGB_W32(241, 245, 249);
        g_th.kbdBorder    = RGB_W32(186, 198, 214);
        g_th.asideBg      = RGB_W32(245, 243, 255);
        g_th.asideBar     = RGB_W32(124, 58, 237);
        g_th.headerBg     = RGB_W32(241, 245, 252);
        g_th.navBg        = RGB_W32(241, 245, 249);
        g_th.footerBg     = RGB_W32(248, 250, 252);
        g_th.tableHdrBg   = RGB_W32(236, 242, 250);
        g_th.tableRowAlt  = RGB_W32(248, 250, 252);
        g_th.tableBorder  = RGB_W32(214, 222, 234);
        g_th.findMatchBg  = RGB_W32(254, 240, 138);
        g_th.findMatchCur = RGB_W32(250, 204, 21);
        g_th.statusBg     = RGB_W32(236, 241, 248);
        g_th.statusText   = RGB_W32(51, 65, 85);
        g_th.scrollTrack  = RGB_W32(241, 245, 249);
        g_th.scrollThumb  = RGB_W32(168, 182, 202);
    }
}

#include "browser_core.h"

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
    for (int i = 0; i < g_bookmarkCount; i++)
        disk_put_pair(h, g_bookmarks[i].title, g_bookmarks[i].url);
    CloseHandle(h);
}

static void bm_load_disk(void)
{
    g_bookmarkCount = 0;
    bm_add_entry("Home",     "about:home");
    bm_add_entry("Naver",    "https://www.naver.com/");
    bm_add_entry("Webtoon",  "https://comic.naver.com/index");
    bm_add_entry("YouTube",  "https://www.youtube.com/");
    bm_add_entry("Google",   "https://www.google.com/?hl=en");
    bm_add_entry("Drive",    "about:drive");
    bm_add_entry("Images",   "https://www.google.com/imghp?hl=en");
    bm_add_entry("Account",  "about:account");
    bm_add_entry("JS+Video", "about:js");
    bm_add_entry("History",  "about:history");

    HANDLE h = CreateFileA("C:/bookmarks.txt", GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD sz = GetFileSize(h, 0);
    if (sz > 0 && sz < 32768)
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
                bm_add_entry("Naver",    "https://www.naver.com/");
                bm_add_entry("Webtoon",  "https://comic.naver.com/index");
                bm_add_entry("YouTube",  "https://www.youtube.com/");
                bm_add_entry("JS+Video", "about:js");
            }
            free(buf);
        }
    }
    CloseHandle(h);
}

static void ghist_record(const char* title, const char* url)
{
    persist_mark(); /* the session changes with every page */
    if (!url || !url[0] || s_istarts(url, "about:")) return;
    if (!g_opt.saveHistory || net_is_private()) return;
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
    char  location[8192];
    char  finalUrl[MAX_URL];
    char  headers[8192];
    int   noCookies;    /* do not keep cookies of the answer */
    char  errorMsg[180];
    char  cert[128];    /* see tls_get_cert */
    char  badHost[128]; /* host with a wrong certificate */
    BYTE* body;
    DWORD bodyLen;
    int   incomplete;   /* the connection ended before the whole body arrived */
} HTTP_RESP;

/* An address may hold spaces, quotes and letters of other languages; in a request they are written as %20 and so on.
   whole: the part behind '#' too, and letters stay as they are (for the address that is shown) */
static void url_encode_part(const char* s, char* out, int cap, int whole)
{
    static const char hex[] = "0123456789ABCDEF"; int o = 0;
    for (; *s && (whole || *s != '#') && o < cap - 1; ++s)
    {
        unsigned char c = (unsigned char)*s;
        if (c == '\t' || c == '\r' || c == '\n') continue;
        if (c > ' ' && c != '"' && c != '<' && c != '>' && c != 0x7F && (whole || c < 0x80)) { out[o++] = (char)c; continue; }
        if (o + 3 >= cap) break;
        out[o++] = '%'; out[o++] = hex[c >> 4]; out[o++] = hex[c & 15];
    }
    out[o] = '\0';
}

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

    if (*p == '/') url_encode_part(p, path, pathCap, 0);
    else if (*p == '?' && pathCap > 1) { path[0] = '/'; url_encode_part(p, path + 1, pathCap - 1, 0); }
    else s_copy(path, "/", pathCap);
    return 1;
}

/* Address that href means on the page baseUrl: http(s) and file, "//host", "/path", "?query", "../" */
static void resolve_rel_raw(const char* baseUrl, const char* href, char* out, int cap)
{
    char tmp[MAX_URL * 4]; int n = 0, start, o, isFile = s_istarts(baseUrl, "file://");
    while (href && s_isspace(*href)) href++;
    if (!href || !href[0]) { s_copy(out, baseUrl, cap); return; }
    /* A scheme: letters up to the first ':' */
    for (n = 0; (href[n] >= 'a' && href[n] <= 'z') || (href[n] >= 'A' && href[n] <= 'Z') || (n && ((href[n] >= '0' && href[n] <= '9') || href[n] == '+' || href[n] == '-' || href[n] == '.')); n++) {}
    if ((n > 1 && href[n] == ':') || (!isFile && !s_istarts(baseUrl, "http://") && !s_istarts(baseUrl, "https://"))) { s_copy(out, href, cap); return; }

    const char* host = strstr(baseUrl, "://") + 3;
    if (href[0] == '/' && href[1] == '/' && !isFile) { snprintf(out, (size_t)cap, "%.*s%s", (int)(host - 2 - baseUrl), baseUrl, href); return; }
    const char* path = host;
    while (*path && *path != '/' && *path != '?' && *path != '#') path++;
    const char* end = path;                     /* the part of the base that stays */
    if (href[0] == '#') while (*end && *end != '#') end++;
    else if (href[0] == '?') while (*end && *end != '?' && *end != '#') end++;
    else if (href[0] != '/')
        for (const char* c = path; *c && *c != '?' && *c != '#'; c++) if (*c == '/') end = c + 1;
    int slash = end == path && href[0] != '/' && href[0] != '#';
    snprintf(tmp, sizeof(tmp), "%.*s%s%s", (int)(end - baseUrl), baseUrl, slash ? "/" : "", href);

    /* "./" and "../" in the path */
    start = (int)(path - baseUrl);
    o = start;
    for (int i = start; tmp[i]; )
    {
        if (tmp[i] == '?' || tmp[i] == '#') { while (tmp[i]) tmp[o++] = tmp[i++]; break; }
        if (tmp[i] == '/' && tmp[i + 1] == '.')
        {
            int up = tmp[i + 2] == '.', k = i + 2 + up; char z = tmp[k];
            if (z == '/' || z == '\0' || z == '?' || z == '#')
            {
                if (up) while (o > start && tmp[--o] != '/') {}
                if (z != '/') tmp[o++] = '/';
                i = k;
                continue;
            }
        }
        tmp[o++] = tmp[i++];
    }
    tmp[o] = '\0';
    s_copy(out, tmp, cap);
}
static void resolve_rel_url(const char* baseUrl, const char* href, char* out, int cap)
{
    int n = 0; char* tmp = (char*)malloc((size_t)cap + 1);
    if (!tmp) { resolve_rel_raw(baseUrl, href, out, cap); return; }
    resolve_rel_raw(baseUrl, href, tmp, cap);
    while (tmp[n]) n++;
    while (n && s_isspace(tmp[n - 1])) tmp[--n] = '\0';
    if (s_istarts(tmp, "http://") || s_istarts(tmp, "https://")) url_encode_part(tmp, out, cap, 1);
    else s_copy(out, tmp, cap);
    free(tmp);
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

/* Forward hooks for parallel async downloader cancellation */
static void par_cancel_tab(TAB_STATE* t);
static void par_cleanup_all(void);

/* 1: the other side has closed the connection and everything has been read, 0: it is open, -1: not known (older kernel) */
static int net_closed(int fd)
{
    POLLFD_T p = { (unsigned long long)fd, 0x0110, 0 };
    if (WSAPoll(&p, 1, 0) <= 0) return -1;
    return (p.revents & 0x0100) ? 0 : (p.revents & 0x0002) ? 1 : 0;
}
/* recv of this system says 0 for "nothing yet" and for "closed". Here: bytes, 0 nothing yet, -1 closed. */
static int net_recv(int fd, void* buf, int len)
{
    int r = recv(fd, (char*)buf, len, 0);
    return r ? r : net_closed(fd) == 1 ? -1 : 0;
}

/* TLS_IO Winsock2 Non-Blocking Callbacks */
static int ws_tls_send(void* ctx, const tls_u8* buf, int len)
{
    int fd = (int)(long long)ctx;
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
            Sleep(1);
        }
    }
    return sent;
}

static int ws_tls_recv(void* ctx, tls_u8* buf, int len, tls_u32 timeoutMs)
{
    int fd = (int)(long long)ctx;
    if (timeoutMs == 0)
    {
        int r = net_recv(fd, buf, len);
        if (r > 0) return r;
        if (r < 0) return -1;
        return TLS_ERR_WOULDBLOCK;
    }
    DWORD start = GetTickCount();
    while (1)
    {
        int r = net_recv(fd, buf, len);
        if (r > 0) return r;
        if (r < 0) return -1;
        if (GetTickCount() - start >= timeoutMs) return -1;
        Sleep(1);
    }
}

static tls_u32 ws_tls_tick(void) { return (tls_u32)GetTickCount(); }

#define CERT_ERROR "Certificate problem"        /* start of the error text, see tls_client.h */

/* The clock of the computer shows the local time and says nothing about the zone. Servers tell the real time (Date), the
   difference is the zone. Until the first answer: Korea. */
void qjs_set_clock(long long unixMs, int zoneMinutes);
static int64_t g_clockOff = -9 * 3600;      /* UTC = clock of the computer + this */
static int g_clockKnown;                    /* 1: from http, 2: from https */
static uint64_t browser_local_now(void)
{
    SYSTEMTIME st;
    memset(&st, 0, sizeof(st));
    GetLocalTime(&st);
    return wa_civil_to_unix(st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}
static uint64_t browser_unix_now(void) { return browser_local_now() + (uint64_t)g_clockOff; }
static void browser_set_script_clock(void)
{
    int64_t zone = (-g_clockOff + (g_clockOff < 0 ? 450 : -450)) / 900 * 15;
    if (zone < -720 || zone > 840) zone = 540;          /* the clock of the computer is simply wrong */
    qjs_set_clock((long long)browser_unix_now() * 1000, (int)zone);
}
static void browser_check_token(void);
/* A stored answer can carry an old Date, never a later one */
static void browser_learn_clock(uint64_t server, int https)
{
    int64_t off;
    if (server < 1782864000ULL || server > 4102444800ULL) return;
    off = (int64_t)server - (int64_t)browser_local_now();
    if (g_clockKnown > (https ? 2 : 1) || (g_clockKnown == (https ? 2 : 1) && off < g_clockOff + 5)) return;
    if (!g_clockKnown)
    {
        char s[80];
        snprintf(s, sizeof(s), "the clock of the computer is %d minutes from UTC", (int)(-off / 60));
        JG_WriteDebugLog("WEB", s);
    }
    g_clockKnown = https ? 2 : 1;
    g_clockOff = off;
    browser_set_script_clock();
    browser_check_token();
}
/* For the validity period of certificates; a clock that is obviously wrong counts as no clock */
static tls_u64 browser_tls_clock(void)
{
    uint64_t now = browser_unix_now();
    return now > 1782864000ULL && now < 2208988800ULL ? (tls_u64)now : 0;     /* July 2026 to 2040 */
}

/* ============================================================================
 * Client DNS Cache + HTTP/1.1 Keep-Alive TLS Pool + Chunked Stream Tracker
 * ============================================================================ */
#define DNS_CACHE_MAX  32
#define KA_POOL_MAX    24

typedef struct {
    int   valid;
    char  host[128];
    DWORD ip4;
    DWORD tick;
} DNS_CACHE_ENTRY;

typedef struct {
    int       valid;
    int       isHttps;
    char      host[128];
    WORD      port;
    int       fd;
    TLS_CONN* tls;
    DWORD     lastTick;
} KA_CONN;

static DNS_CACHE_ENTRY g_dnsCache[DNS_CACHE_MAX];
static KA_CONN         g_kaPool[KA_POOL_MAX];

static int dns_resolve(const char* host, DWORD* outIp4)
{
    if (!host || !host[0] || !outIp4) return 0;
    DWORD ip4 = inet_addr(host);
    if (ip4 != 0xFFFFFFFFU) { *outIp4 = ip4; return 1; }

    DWORD now = GetTickCount();
    int emptyIdx = -1, oldestIdx = 0;
    DWORD oldestTick = 0xFFFFFFFFU;
    for (int i = 0; i < DNS_CACHE_MAX; i++)
    {
        if (g_dnsCache[i].valid && (now - g_dnsCache[i].tick) < 300000U)
        {
            if (s_ieq(g_dnsCache[i].host, host))
            {
                *outIp4 = g_dnsCache[i].ip4;
                return 1;
            }
        }
        else if (emptyIdx < 0) emptyIdx = i;
        if (g_dnsCache[i].tick < oldestTick) { oldestTick = g_dnsCache[i].tick; oldestIdx = i; }
    }

    HOSTENT* he = gethostbyname(host);
    if (!he || !he->h_addr_list || !he->h_addr_list[0]) return 0;
    memcpy(&ip4, he->h_addr_list[0], 4);

    int slot = (emptyIdx >= 0) ? emptyIdx : oldestIdx;
    g_dnsCache[slot].valid = 1;
    s_copy(g_dnsCache[slot].host, host, sizeof(g_dnsCache[slot].host));
    g_dnsCache[slot].ip4 = ip4;
    g_dnsCache[slot].tick = now;
    *outIp4 = ip4;
    return 1;
}

static int web_dns_resolve(const char* host, DWORD* outIp4)       /* also called by the threads of web_net.h */
{
    static int busy = 0; int r;
    while (__atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE)) Sleep(1);
    r = dns_resolve(host, outIp4);
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
    return r;
}

static void ka_close_conn(int fd, TLS_CONN* tls)
{
    if (tls) tls_close(tls);
    if (fd >= 0) closesocket(fd);
}

static int ka_acquire(int isHttps, const char* host, WORD port, int* outFd, TLS_CONN** outTls)
{
    DWORD now = GetTickCount();
    int best = -1;
    DWORD bestTick = 0;
    for (int i = 0; i < KA_POOL_MAX; i++)
    {
        if (!g_kaPool[i].valid) continue;
        if ((now - g_kaPool[i].lastTick) > 45000U || net_closed(g_kaPool[i].fd) == 1)
        {
            ka_close_conn(g_kaPool[i].fd, g_kaPool[i].tls);
            g_kaPool[i].valid = 0;
            continue;
        }
        if (g_kaPool[i].isHttps == isHttps && g_kaPool[i].port == port && s_ieq(g_kaPool[i].host, host))
        {
            if (best < 0 || g_kaPool[i].lastTick >= bestTick)
            {
                best = i;
                bestTick = g_kaPool[i].lastTick;
            }
        }
    }
    if (best < 0) return 0;
    *outFd = g_kaPool[best].fd;
    *outTls = g_kaPool[best].tls;
    g_kaPool[best].valid = 0;
    g_kaPool[best].fd = -1;
    g_kaPool[best].tls = 0;
    return 1;
}

static void ka_checkin(int isHttps, const char* host, WORD port, int fd, TLS_CONN* tls)
{
    if (fd < 0 || (isHttps && !tls)) { ka_close_conn(fd, tls); return; }
    int slot = -1, oldest = 0;
    DWORD oldestTick = 0xFFFFFFFFU;
    for (int i = 0; i < KA_POOL_MAX; i++)
    {
        if (!g_kaPool[i].valid) { slot = i; break; }
        if (g_kaPool[i].lastTick < oldestTick) { oldestTick = g_kaPool[i].lastTick; oldest = i; }
    }
    if (slot < 0)
    {
        ka_close_conn(g_kaPool[oldest].fd, g_kaPool[oldest].tls);
        slot = oldest;
    }
    g_kaPool[slot].valid = 1;
    g_kaPool[slot].isHttps = isHttps;
    s_copy(g_kaPool[slot].host, host, sizeof(g_kaPool[slot].host));
    g_kaPool[slot].port = port;
    g_kaPool[slot].fd = fd;
    g_kaPool[slot].tls = tls;
    g_kaPool[slot].lastTick = GetTickCount();
}

static void ka_close_all(void)
{
    for (int i = 0; i < KA_POOL_MAX; i++)
    {
        if (g_kaPool[i].valid)
        {
            ka_close_conn(g_kaPool[i].fd, g_kaPool[i].tls);
            g_kaPool[i].valid = 0;
            g_kaPool[i].fd = -1;
            g_kaPool[i].tls = 0;
        }
    }
}

/* Streaming Transfer-Encoding: chunked EOF detector */
enum { CS_SIZE = 0, CS_DATA, CS_DATA_CR, CS_TR_START, CS_TR_SKIP };
typedef struct {
    int   state;
    DWORD pos;
    DWORD chunkRem;
    int   hasHex;
    int   done;
} CHUNK_TRACK;

static void chunk_track_advance(CHUNK_TRACK* ct, const BYTE* raw, DWORD headerEnd, DWORD total)
{
    if (ct->done || headerEnd == 0 || total <= headerEnd) return;
    if (ct->pos < headerEnd) ct->pos = headerEnd;
    while (ct->pos < total && !ct->done)
    {
        if (ct->state == CS_DATA)
        {
            DWORD avail = total - ct->pos;
            if (avail >= ct->chunkRem)
            {
                ct->pos += ct->chunkRem;
                ct->chunkRem = 0;
                ct->state = CS_DATA_CR;
            }
            else
            {
                ct->chunkRem -= avail;
                ct->pos = total;
            }
            continue;
        }
        BYTE ch = raw[ct->pos++];
        if (ct->state == CS_SIZE)
        {
            if (ch == '\n')
            {
                if (!ct->hasHex) continue;
                if (ct->chunkRem == 0) ct->state = CS_TR_START;
                else ct->state = CS_DATA;
                ct->hasHex = 0;
            }
            else if (ch == ';' || ch == '\r' || ch == ' ')
            {
                /* skip extension / CR before LF */
            }
            else
            {
                int hv = hex_val((char)ch);
                if (hv >= 0) { ct->chunkRem = (ct->chunkRem << 4) | (DWORD)hv; ct->hasHex = 1; }
            }
        }
        else if (ct->state == CS_DATA_CR)
        {
            if (ch == '\n') { ct->chunkRem = 0; ct->hasHex = 0; ct->state = CS_SIZE; }
        }
        else if (ct->state == CS_TR_START)
        {
            if (ch == '\r') continue;
            if (ch == '\n') { ct->done = 1; break; }
            ct->state = CS_TR_SKIP;
        }
        else if (ct->state == CS_TR_SKIP)
        {
            if (ch == '\n') ct->state = CS_TR_START;
        }
    }
}

static int has_header(const char* h, const char* name)
{
    for (; h && *h; h++) { if (s_istarts(h, name)) return 1; while (*h && *h != '\n') h++; if (!*h) break; }
    return 0;
}

static const char* site_ua(const char* host)
{
    return (s_istrstr(host, "bing.com") || s_istrstr(host, "bing.net") ||
            s_istrstr(host, "naver.com") || s_istrstr(host, "pstatic.net"))
           ? "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36" : 0;
}
/* What the browser calls itself everywhere else. Pages choose their scripts by the number behind "Chrome/" */
#define BROWSER_UA "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36 JGBrowser/6.0"
static const char* page_ua(const char* host)
{
    const char* s = site_ua(host);
    return s ? s : s_istrstr(host, "google.") || s_istrstr(host, "youtube.com") || s_istrstr(host, "gstatic.com") || s_istrstr(host, "googlevideo.com") ? 0 : BROWSER_UA;
}

/* The name sent with a request. Google gives a browser that it does not know the sign-in page made of plain forms. */
#define PLAIN_UA "JG-MiniBrowser-PE64/5.0"
static const char* sent_ua(const char* host) { const char* s = page_ua(host); return s ? s : PLAIN_UA; }

/* Google's own sign-in page. Afterwards it goes to youtube.com/signin, which signs in there too */
#define GOOGLE_SIGNIN_URL "https://accounts.google.com/ServiceLogin?service=youtube&uilel=3&passive=true&hl=ko&continue=" \
    "https%3A%2F%2Fwww.youtube.com%2Fsignin%3Faction_handle_signin%3Dtrue%26app%3Ddesktop%26hl%3Dko%26next%3Dhttps%253A%252F%252Fwww.youtube.com%252F"
static int is_youtube_host(const char* h) { int n = (int)strlen(h); return s_ieq(h, "youtube.com") || (n > 12 && s_ieq(h + n - 12, ".youtube.com")); }
/* Pages on the way of a sign-in. They set cookies, so they are loaded as they are and not replaced by pages of our own */
static int is_signin_url(const char* url)
{
    char h[256]; const char* p = strstr(url, "://");
    if (!s_istarts(url, "https://")) return 0;
    url_host(url, h, sizeof(h));
    if (s_istarts(h, "accounts.google.") || s_ieq(h, "accounts.youtube.com") || s_ieq(h, "myaccount.google.com")) return 1;
    p = strchr(p + 3, '/');
    return p && is_youtube_host(h) && (s_istarts(p, "/signin") || s_istarts(p, "/logout"));
}

/* Headers of a request that a web page causes. The first line, starting with \1, is not sent: it tells
 * http_build_request who asks, so that cookies follow the SameSite rules.
 * mode: 't' new page, 's' part of a page or script with cookies, 'n' without cookies. page 0: the user asks. */
static void req_from(const char* page, const char* url, char mode, const char* method, int origin, char* out, int cap)
{
    int ps = 0, us = 0, o = 0; WORD pp = 0, up = 0; char ph[256], uh[256], port[8]; char* tmp = (char*)malloc(8192);
    out[0] = '\0';
    if (tmp && page && parse_url(page, &ps, ph, sizeof(ph), &pp, tmp, 8192) && (s_istarts(page, "http://") || s_istarts(page, "https://")))
    {
        port[0] = '\0';
        if (pp != (ps ? 443 : 80)) snprintf(port, sizeof(port), ":%d", (int)pp);
        int same = parse_url(url, &us, uh, sizeof(uh), &up, tmp, 8192) && us == ps && up == pp && s_ieq(uh, ph);
        o = snprintf(out, (size_t)cap, "\1%c;%s;%s\r\n", mode, method, ph);
        if (origin || !s_ieq(method, "GET")) o += snprintf(out + o, (size_t)(cap - o), "Origin: %s://%s%s\r\n", ps ? "https" : "http", ph, port);
        if (!ps || us)      /* an address of a secure page is not told to an open one */
        {
            const char* h = strchr(page, '#'); int n = h ? (int)(h - page) : (int)strlen(page);
            if (same && o + n + 80 < cap) o += snprintf(out + o, (size_t)(cap - o), "Referer: %.*s\r\n", n, page);
            else o += snprintf(out + o, (size_t)(cap - o), "Referer: %s://%s%s/\r\n", ps ? "https" : "http", ph, port);
        }
    }
    else if (page) o = snprintf(out, (size_t)cap, "\1%c;%s;\r\n", 'n', method);
    if (o + 60 < cap) snprintf(out + o, (size_t)(cap - o), "Accept-Language: ko-KR,ko;q=0.9,en-US;q=0.8,en;q=0.7\r\n");
    if (tmp) free(tmp);
}

static char* http_build_request(const char* host, WORD port, int isHttps, const char* path,
                                const char* postBody, int pbLen, const char* contentType,
                                const char* customUA, const char* extraHeaders, int* outReqLen)
{
    size_t reqCap = 24576 + strlen(path) + (postBody ? (size_t)pbLen : 0) + (extraHeaders ? strlen(extraHeaders) : 0);
    char* req = (char*)malloc(reqCap);
    char* cookieHdr = (char*)calloc(1, 16384);
    char* ytAuthHdr = (char*)calloc(1, 256);
    if (!req || !cookieHdr || !ytAuthHdr)
    {
        if (req) free(req); if (cookieHdr) free(cookieHdr); if (ytAuthHdr) free(ytAuthHdr);
        return 0;
    }
    WORD defPort = isHttps ? 443 : 80;
    char hostHdr[288];
    if (port == defPort) s_copy(hostHdr, host, sizeof(hostHdr));
    else snprintf(hostHdr, sizeof(hostHdr), "%s:%d", host, (int)port);

    const char* ua = (customUA && customUA[0]) ? customUA : sent_ua(host);
    const char* ct = (contentType && contentType[0]) ? contentType : "application/x-www-form-urlencoded";
    const char* eh = (extraHeaders && extraHeaders[0]) ? extraHeaders : "";

    char mode = 0, method[16] = "", from[256] = "";
    if (eh[0] == '\1')
    {
        int i = 0, k = 0;
        mode = eh[1];
        for (i = 3; eh[i] && eh[i] != ';' && eh[i] != '\r'; i++) if (k < 15) method[k++] = eh[i];
        method[k] = '\0'; k = 0;
        if (eh[i] == ';') i++;
        for (; eh[i] && eh[i] != '\r'; i++) if (k < 255) from[k++] = eh[i];
        from[k] = '\0';
        while (eh[i] == '\r' || eh[i] == '\n') i++;
        eh += i;
    }
    char accLang[48] = "", ctLine[160] = "";
    if (!has_header(eh, "Accept-Language:")) s_copy(accLang, "Accept-Language: en-US,en;q=0.9\r\n", sizeof(accLang));
    if (!has_header(eh, "Content-Type:")) snprintf(ctLine, sizeof(ctLine), "Content-Type: %s\r\n", ct);
    int site = !mode || wa_same_site(host, from) ? 0 : (mode == 't' && !postBody) ? 1 : 2;

    int skipCookies = (mode == 'n' || s_istrstr(eh, "X-YouTube-Client-Name: 5") ||
                       s_istrstr(eh, "X-YouTube-Client-Name: 28") ||
                       s_istrstr(eh, "X-YouTube-Client-Name: 101") ||
                       (customUA && (s_istrstr(customUA, "com.google.ios.youtube") ||
                                     s_istrstr(customUA, "youtube.vr.oculus"))));
    if (g_auth && !skipCookies && !net_is_private())
    {
        uint64_t nowU = browser_unix_now();
        wa_build_cookie_site(g_auth, host, path, isHttps, nowU, site, cookieHdr, 16384);
        if (postBody && g_auth->cookieSignedIn && s_istrstr(host, "youtube.com") && !s_istrstr(eh, "Authorization:"))
            wa_build_yt_sapisidhash(g_auth, nowU, ytAuthHdr, 256);
    }

    int reqLen = 0;
    if (postBody)
    {
        reqLen = snprintf(req, reqCap,
            "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: %s\r\n"
            "%s%s"
            "Accept-Encoding: gzip, br\r\n"
            "%s%s%s"
            "%s"
            "Content-Length: %d\r\nConnection: keep-alive\r\n\r\n",
            method[0] && !s_ieq(method, "GET") ? method : "POST", path, hostHdr, ua, has_header(eh, "Accept:") ? "" : "Accept: */*\r\n",
            accLang, cookieHdr, ytAuthHdr, eh, ctLine, pbLen);
        if (reqLen > 0 && (size_t)reqLen + (size_t)pbLen < reqCap) { memcpy(req + reqLen, postBody, (size_t)pbLen); reqLen += pbLen; }
    }
    else
    {
        reqLen = snprintf(req, reqCap,
            "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: %s\r\n"
            "%s%s"
            "%s"
            "%s%s%s%sConnection: %s\r\n\r\n",
            method[0] ? method : "GET", path, hostHdr, ua, has_header(eh, "Accept:") ? "" : "Accept: text/html,image/webp,image/jpeg,image/png,image/gif,image/bmp,*/*;q=0.8\r\n",
            accLang, has_header(eh, "Upgrade:") ? "" : "Accept-Encoding: gzip, br\r\n", cookieHdr, eh,
            (g_opt.gpc && !(customUA && customUA[0])) ? "Sec-GPC: 1\r\nDNT: 1\r\n" : "",
            method[0] && !s_ieq(method, "GET") && !s_ieq(method, "HEAD") && !s_ieq(method, "OPTIONS") ? "Content-Length: 0\r\n" : "",
            has_header(eh, "Upgrade:") ? "Upgrade" : "keep-alive");
    }
    if (reqLen < 0) reqLen = 0;
    if (reqLen >= (int)reqCap) reqLen = (int)reqCap - 1; /* truncated: never send past the buffer */
    free(cookieHdr);
    free(ytAuthHdr);
    if (outReqLen) *outReqLen = reqLen;
    return req;
}

static void http_scan_headers_info(BYTE** rawPtr, DWORD* capPtr, DWORD total, DWORD maxCap,
                                   DWORD* ioHeaderEnd, int* ioContentLen, int* ioIsChunked, int* ioServerClose)
{
    if (*ioHeaderEnd != 0 || total < 4) return;
    BYTE* raw = *rawPtr;
    for (DWORD i = 0; i + 3 < total; i++)
    {
        if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n')
        {
            DWORD headerEnd = i + 4;
            *ioHeaderEnd = headerEnd;
            DWORD pos = 0;
            while (pos < headerEnd)
            {
                DWORD le = pos;
                while (le < headerEnd && raw[le] != '\r' && raw[le] != '\n') le++;
                const char* line = (const char*)(raw + pos);
                DWORD lsz = le - pos;
                if (lsz > 15 && s_istarts(line, "Content-Length:"))
                {
                    const char* vp = line + 15;
                    while (vp < line + lsz && (*vp == ' ' || *vp == '\t')) vp++;
                    *ioContentLen = atoi(vp);
                }
                else if (lsz > 18 && s_istarts(line, "Transfer-Encoding:"))
                {
                    for (DWORD k = 18; k + 7 <= lsz; k++)
                        if (s_istarts(line + k, "chunked")) { *ioIsChunked = 1; break; }
                }
                else if (lsz > 11 && s_istarts(line, "Connection:"))
                {
                    for (DWORD k = 11; k + 5 <= lsz; k++)
                        if (s_istarts(line + k, "close")) { *ioServerClose = 1; break; }
                }
                pos = le;
                while (pos < headerEnd && (raw[pos] == '\r' || raw[pos] == '\n')) pos++;
            }
            if (*ioContentLen > 0)
            {
                DWORD needCap = headerEnd + (DWORD)(*ioContentLen);
                if (needCap > maxCap) needCap = maxCap;
                if (needCap > *capPtr)
                {
                    BYTE* nb = (BYTE*)realloc(raw, needCap + 1);
                    if (nb) { *rawPtr = nb; *capPtr = needCap; }
                }
            }
            break;
        }
    }
}

static void* br_alloc(void* o, size_t n) { (void)o; return malloc(n); }
static void  br_free(void* o, void* p) { (void)o; if (p) free(p); }
static int http_unbrotli(const BYTE* in, DWORD len, BYTE** out, DWORD* outLen)
{
    BrotliDecoderState* s = BrotliDecoderCreateInstance(br_alloc, br_free, 0); BrotliDecoderResult r = BROTLI_DECODER_RESULT_ERROR;
    size_t left = len, cap = (size_t)len * 4 + 65536, have = 0; const uint8_t* ip = in; BYTE* b = s ? (BYTE*)malloc(cap + 1) : 0;
    while (b)
    {
        size_t room = cap - have; uint8_t* op = b + have; BYTE* nb;
        r = BrotliDecoderDecompressStream(s, &left, &ip, &room, &op, 0);
        have = (size_t)(op - b);
        if (r != BROTLI_DECODER_RESULT_NEEDS_MORE_OUTPUT || cap >= HTTP_MAX_BODY) break;
        cap = cap * 2 > HTTP_MAX_BODY ? HTTP_MAX_BODY : cap * 2;
        if (!(nb = (BYTE*)realloc(b, cap + 1))) break;
        b = nb;
    }
    if (s) BrotliDecoderDestroyInstance(s);
    if (!b || (r == BROTLI_DECODER_RESULT_ERROR && !have)) { if (b) free(b); return 0; }
    b[have] = '\0'; *out = b; *outLen = (DWORD)have;
    return 1;
}

static int http_finalize_response(BYTE* raw, DWORD total, DWORD headerEnd, const char* host, int isHttps, HTTP_RESP* resp)
{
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

    int isChunked = 0, isGzip = 0, isBr = 0;
    uint64_t serverNow = 0; int aged = 0;
    for (DWORD i = 0; i + 40 < headerEnd && !serverNow; i++)
        if (raw[i] == '\n' && s_istarts((const char*)raw + i + 1, "Date:")) serverNow = wa_parse_date((const char*)raw + i + 6, 32);
    for (DWORD i = 0; i + 5 < headerEnd && !aged; i++) aged = raw[i] == '\n' && s_istarts((const char*)raw + i + 1, "Age:");
    if (!aged) browser_learn_clock(serverNow, isHttps);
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
                char enc[24]; int ei = 0;
                for (DWORD k = 17; k < lsz && ei < 23; k++) if (line[k] != ' ') enc[ei++] = line[k];
                enc[ei] = '\0';
                isBr = s_ieq(enc, "br");
            }
            else if (lsz > 11 && s_istarts(line, "Set-Cookie:") && g_auth && !net_is_private() && !resp->noCookies)
            {
                BYTE keep = raw[lineEnd];
                raw[lineEnd] = '\0';
                wa_set_cookie(g_auth, host, line + 11, browser_unix_now(), serverNow, 0);
                raw[lineEnd] = keep;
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

    if (isBr && bodyLen > 0)
    {
        BYTE* dec = 0; DWORD decLen = 0;
        if (http_unbrotli(body, bodyLen, &dec, &decLen)) { free(body); body = dec; bodyLen = decLen; }
    }

    resp->body = body;
    resp->bodyLen = bodyLen;
    return 1;
}

static int g_postLen = -1;     /* length of a body that may hold zero bytes; -1: it is a text */
static int http_fetch_once_ex(const char* url, const char* postBody,
                              const char* contentType, const char* customUA, const char* extraHeaders,
                              HTTP_RESP* resp, DWORD timeoutMs)
{
    int isHttps = 0;
    char host[256];
    resp->noCookies = extraHeaders && extraHeaders[0] == '\1' && extraHeaders[1] == 'n';
    char* path = (char*)malloc(8192);
    if (!path) { s_copy(resp->errorMsg, "OOM allocating URL path", sizeof(resp->errorMsg)); return 0; }
    WORD port = 80;
    if (!parse_url(url, &isHttps, host, sizeof(host), &port, path, 8192))
    {
        free(path);
        s_copy(resp->errorMsg, "Invalid URL format (expected http:// or https://)", sizeof(resp->errorMsg));
        return 0;
    }

    DWORD ip4 = 0;
    if (!web_dns_resolve(host, &ip4))
    {
        free(path);
        snprintf(resp->errorMsg, sizeof(resp->errorMsg), "DNS lookup failed for '%s'", host);
        return 0;
    }

    int reqLen = 0;
    char* req = http_build_request(host, port, isHttps, path, postBody, !postBody ? 0 : g_postLen >= 0 ? g_postLen : (int)strlen(postBody), contentType, customUA, extraHeaders, &reqLen);
    free(path);
    if (!req) { s_copy(resp->errorMsg, "OOM building HTTP request", sizeof(resp->errorMsg)); return 0; }

    for (int connTry = 0; connTry < 2; connTry++)
    {
        int fd = -1;
        TLS_CONN* tls = 0;
        int reused = ka_acquire(isHttps, host, port, &fd, &tls);
        if (!reused)
        {
            fd = socket(AF_INET, SOCK_STREAM, 0);
            if (fd < 0) { free(req); s_copy(resp->errorMsg, "TCP socket() failed", sizeof(resp->errorMsg)); return 0; }

            SOCKADDR_IN sa;
            memset(&sa, 0, sizeof(sa));
            sa.sin_family = AF_INET;
            sa.sin_port = htons(port);
            sa.sin_addr = ip4;

            if (connect(fd, &sa, (int)sizeof(sa)) != 0)
            {
                closesocket(fd);
                free(req);
                snprintf(resp->errorMsg, sizeof(resp->errorMsg), "TCP connect failed: %s:%d", host, (int)port);
                return 0;
            }
            DWORD nb = 1;
            ioctlsocket(fd, (int)FIONBIO, &nb);

            if (isHttps)
            {
                TLS_IO io = { ws_tls_send, ws_tls_recv, ws_tls_tick, (void*)(long long)fd };
                tls = tls_connect(&io, host, timeoutMs, resp->errorMsg, sizeof(resp->errorMsg));
                if (!tls)
                {
                    if (s_istarts(resp->errorMsg, CERT_ERROR)) s_copy(resp->badHost, host, sizeof(resp->badHost));
                    closesocket(fd); free(req); return 0;
                }
            }
        }
        if (tls)
        {
            resp->tlsVer = tls_get_version(tls);
            s_copy(resp->tlsInfo, tls_get_info(tls), sizeof(resp->tlsInfo));
            s_copy(resp->cert, tls_get_cert(tls), sizeof(resp->cert));
        }

        int sendOk = tls ? (tls_write(tls, (const tls_u8*)req, reqLen) == reqLen)
                         : (ws_tls_send((void*)(long long)fd, (const tls_u8*)req, reqLen) == reqLen);
        if (!sendOk)
        {
            ka_close_conn(fd, tls);
            if (reused && connTry == 0) continue;
            free(req);
            s_copy(resp->errorMsg, "Failed sending HTTP(S) request", sizeof(resp->errorMsg));
            return 0;
        }

        DWORD maxCap = HTTP_MAX_BODY + 8192;
        DWORD cap = 65536;
        BYTE* raw = (BYTE*)malloc(cap + 1);
        if (!raw)
        {
            ka_close_conn(fd, tls);
            free(req);
            s_copy(resp->errorMsg, "Out of memory allocating response buffer", sizeof(resp->errorMsg));
            return 0;
        }

        DWORD total = 0;
        DWORD startTick = GetTickCount(), lastDataTick = startTick;
        int contentLen = -1, isChunked = 0, serverClose = 0;
        DWORD headerEnd = 0;
        CHUNK_TRACK ct;
        memset(&ct, 0, sizeof(ct));

        while (total < maxCap)
        {
            if (cap - total < 16384 && cap < maxCap)
            {
                DWORD nextCap = cap * 2;
                if (nextCap > maxCap) nextCap = maxCap;
                BYTE* nb = (BYTE*)realloc(raw, nextCap + 1);
                if (!nb) break;
                raw = nb;
                cap = nextCap;
            }
            int r;
            if (tls)
            {
                DWORD now = GetTickCount();
                DWORD rem = (now - startTick < timeoutMs) ? (timeoutMs - (now - startTick)) : 100;
                if (total > 0 && rem > 3500) rem = 3500;
                r = tls_read(tls, raw + total, (int)(cap - total), rem);
                if (r <= 0) break;
            }
            else
            {
                r = net_recv(fd, raw + total, (int)(cap - total));
                if (r < 0) break;
                if (r == 0)
                {
                    DWORD now = GetTickCount();
                    if ((now - startTick) >= timeoutMs) break;
                    if (total > 0 && (now - lastDataTick) >= (net_closed(fd) < 0 ? 1100U : 8000U)) break;
                    Sleep(1);
                    continue;
                }
            }

            total += (DWORD)r;
            lastDataTick = GetTickCount();
            raw[total] = '\0';

            http_scan_headers_info(&raw, &cap, total, maxCap, &headerEnd, &contentLen, &isChunked, &serverClose);
            if (headerEnd > 0 && extraHeaders && s_istarts(extraHeaders, "\1") && s_istarts(extraHeaders + 2, ";HEAD;")) { contentLen = 0; isChunked = 0; }
            if (headerEnd > 0 && isChunked)
                chunk_track_advance(&ct, raw, headerEnd, total);

            if (headerEnd > 0 && contentLen >= 0 && total >= headerEnd + (DWORD)contentLen)
            {
                if (total > headerEnd + (DWORD)contentLen) total = headerEnd + (DWORD)contentLen;
                break;
            }
            if (headerEnd > 0 && isChunked && ct.done)
                break;
        }

        if (total == 0)
        {
            free(raw);
            ka_close_conn(fd, tls);
            if (reused && connTry == 0) continue;
            free(req);
            s_copy(resp->errorMsg, "No response from server (timeout)", sizeof(resp->errorMsg));
            return 0;
        }

        free(req);
        int canReuse = (!serverClose && headerEnd > 0 &&
                        ((contentLen >= 0 && total == headerEnd + (DWORD)contentLen) || (isChunked && ct.done)));
        if (canReuse) ka_checkin(isHttps, host, port, fd, tls);
        else ka_close_conn(fd, tls);

        resp->incomplete = (headerEnd > 0) &&
                           ((contentLen >= 0 && !isChunked && total < headerEnd + (DWORD)contentLen) || (isChunked && !ct.done));
        return http_finalize_response(raw, total, headerEnd, host, isHttps, resp);
    }

    free(req);
    return 0;
}

/* The headers of req_from for the address that an answer points to. toGet: what follows a sent form is an ordinary GET;
 * another site is only told the origin of the page. 0: no memory */
static char* hop_headers(const char* h, int toGet, const char* next)
{
    char from[256], to[256]; char* out = (char*)malloc(strlen(h) + 8); int o, n = 0; const char* e;
    if (!out) return 0;
    if (toGet && !s_istarts(h + 3, "HEAD;") && (e = strchr(h + 3, ';')) != 0) { o = snprintf(out, 8, "\1%c;GET", h[1]); h = e; } else { out[0] = *h++; o = 1; }
    url_host(next, to, sizeof(to));
    for (; *h; h = e)
    {
        e = strchr(h, '\n'); e = e ? e + 1 : h + strlen(h); n = (int)(e - h);
        if (toGet && s_istarts(h, "Origin: ")) continue;
        if (s_istarts(h, "Referer: "))
        {
            url_host(h + 9, from, sizeof(from));
            const char* p = strstr(h, "://"); p = p && p < e ? p + 3 : 0;
            while (p && p < e && *p != '/') p++;
            if (p && p < e && !s_ieq(from, to)) { memcpy(out + o, h, (size_t)(p - h)); o += (int)(p - h); memcpy(out + o, "/\r\n", 3); o += 3; continue; }
        }
        memcpy(out + o, h, (size_t)n); o += n;
    }
    out[o] = '\0';
    return out;
}

static int http_fetch_ex(const char* url, const char* postBody,
                         const char* contentType, const char* customUA, const char* extraHeaders,
                         HTTP_RESP* resp, DWORD timeoutMs)
{
    char* cur = (char*)malloc(8192);
    char* nextUrl = (char*)malloc(8192);
    char* hopHdr = 0;
    if (!cur || !nextUrl)
    {
        if (cur) free(cur);
        if (nextUrl) free(nextUrl);
        return 0;
    }
    s_copy(cur, url, 8192);
    const char* curPost = postBody;

    for (int hop = 0; hop <= HTTP_MAX_REDIRECTS; hop++)
    {
        int ok = 0;
        int maxTry = curPost ? 1 : 2;
        if (net_is_blocked(cur))
        {
            memset(resp, 0, sizeof(HTTP_RESP));
            s_copy(resp->finalUrl, cur, sizeof(resp->finalUrl));
            s_copy(resp->errorMsg, "Blocked by tracker protection", sizeof(resp->errorMsg));
            free(cur); free(nextUrl); if (hopHdr) free(hopHdr);
            return 0;
        }
        for (int attempt = 0; attempt < maxTry; attempt++)
        {
            memset(resp, 0, sizeof(HTTP_RESP));
            s_copy(resp->finalUrl, cur, sizeof(resp->finalUrl));

            if (http_fetch_once_ex(cur, curPost, contentType, customUA, extraHeaders, resp, timeoutMs))
            {
                ok = 1;
                break;
            }
            if (resp->body) { free(resp->body); resp->body = 0; }
            if (resp->statusCode != 0 || resp->badHost[0] || attempt + 1 >= maxTry) break;
            Sleep(120);
        }
        if (!ok)
        {
            free(cur); free(nextUrl); if (hopHdr) free(hopHdr);
            return 0;
        }

        if ((resp->statusCode == 301 || resp->statusCode == 302 || resp->statusCode == 303 ||
             resp->statusCode == 307 || resp->statusCode == 308) && resp->location[0])
        {
            int toGet = 0; char* o;
            resolve_rel_url(cur, resp->location, nextUrl, 8192);
            if (resp->body) { free(resp->body); resp->body = 0; }
            if (extraHeaders && s_istrstr(extraHeaders, "Authorization:"))
            {
                /* A sign-in token must not follow a redirect to another host */
                char h1[128], h2[128];
                url_host(cur, h1, sizeof(h1)); url_host(nextUrl, h2, sizeof(h2));
                if (!s_ieq(h1, h2) || !s_istarts(nextUrl, "https://")) extraHeaders = 0;
            }
            s_copy(cur, nextUrl, 8192);
            if (resp->statusCode == 301 || resp->statusCode == 302 || resp->statusCode == 303)
            {
                curPost = 0; toGet = 1;
            }
            if (extraHeaders && extraHeaders[0] == '\1' && (o = hop_headers(extraHeaders, toGet, nextUrl)) != 0)
            {
                if (hopHdr) free(hopHdr);
                extraHeaders = hopHdr = o;
            }
            continue;
        }
        free(cur); free(nextUrl); if (hopHdr) free(hopHdr);
        return 1;
    }
    free(cur); free(nextUrl); if (hopHdr) free(hopHdr);
    s_copy(resp->errorMsg, "Too many HTTP(S) redirects", sizeof(resp->errorMsg));
    return 0;
}

static int http_fetch(const char* url, const char* postBody, HTTP_RESP* resp, DWORD timeoutMs)
{
    return http_fetch_ex(url, postBody, 0, 0, 0, resp, timeoutMs);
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

/* ============================================================================
 * Decoded Image LRU Cache (Instant Repeat Navigation) + 4-Way Parallel Loader
 * ============================================================================ */
#define IMG_CACHE_MAX       48
#define IMG_CACHE_MAX_BYTES (36U * 1024U * 1024U)
#define IMG_CACHE_ITEM_CAP  (1600U * 1024U)

typedef struct {
    int   valid;
    char  url[MAX_URL];
    char  fmt[8];
    int   w, h;
    BYTE* bgra;
    DWORD byteSize;
    DWORD lastTick;
} IMG_CACHE_ITEM;

static IMG_CACHE_ITEM g_imgCache[IMG_CACHE_MAX];
static DWORD          g_imgCacheBytes = 0;

static void img_cache_free_slot(int i)
{
    if (!g_imgCache[i].valid) return;
    if (g_imgCache[i].bgra) { free(g_imgCache[i].bgra); g_imgCache[i].bgra = 0; }
    if (g_imgCacheBytes >= g_imgCache[i].byteSize) g_imgCacheBytes -= g_imgCache[i].byteSize;
    else g_imgCacheBytes = 0;
    g_imgCache[i].valid = 0;
    g_imgCache[i].byteSize = 0;
}

static void img_cache_clear(void)
{
    for (int i = 0; i < IMG_CACHE_MAX; i++) img_cache_free_slot(i);
}

static void web_log(TAB_STATE* t, const char* what, const char* text);
static int header_value(const char* h, const char* name, char* out, int cap);
/* May a picture be used again without asking? Sign-in questions have a new picture at the same address. */
static int net_may_keep(const HTTP_RESP* r)
{
    char v[256]; const char* m;
    if (!header_value(r->headers, "Cache-Control", v, sizeof(v))) return !header_value(r->headers, "Pragma", v, sizeof(v)) || !s_istrstr(v, "no-cache");
    if (s_istrstr(v, "no-store") || s_istrstr(v, "no-cache")) return 0;
    m = s_istrstr(v, "max-age=");
    return !m || atoi(m + 8) > 0;
}

static int img_cache_lookup(const char* url, int* outW, int* outH, BYTE** outBgra, char* outFmt, int fmtCap)
{
    if (!url || !url[0] || !outBgra) return 0;
    for (int i = 0; i < IMG_CACHE_MAX; i++)
    {
        if (!g_imgCache[i].valid || !g_imgCache[i].bgra) continue;
        if (strcmp(g_imgCache[i].url, url) == 0)
        {
            BYTE* copy = (BYTE*)malloc(g_imgCache[i].byteSize);
            if (!copy) return 0;
            memcpy(copy, g_imgCache[i].bgra, g_imgCache[i].byteSize);
            g_imgCache[i].lastTick = GetTickCount();
            *outW = g_imgCache[i].w;
            *outH = g_imgCache[i].h;
            *outBgra = copy;
            if (outFmt && fmtCap > 0) s_copy(outFmt, g_imgCache[i].fmt, fmtCap);
            return 1;
        }
    }
    return 0;
}

static void img_cache_store(const char* url, int w, int h, const BYTE* bgra, const char* fmt)
{
    if (!url || !url[0] || !bgra || w <= 0 || h <= 0) return;
    DWORD bsz = (DWORD)w * (DWORD)h * 4U;
    if (bsz == 0 || bsz > IMG_CACHE_ITEM_CAP) return;

    int freeIdx = -1;
    for (int i = 0; i < IMG_CACHE_MAX; i++)
    {
        if (g_imgCache[i].valid && strcmp(g_imgCache[i].url, url) == 0)
        {
            g_imgCache[i].lastTick = GetTickCount();
            return;
        }
        if (!g_imgCache[i].valid && freeIdx < 0) freeIdx = i;
    }

    while ((freeIdx < 0 || g_imgCacheBytes + bsz > IMG_CACHE_MAX_BYTES))
    {
        int oldest = -1;
        DWORD oldestTick = 0xFFFFFFFFU;
        for (int i = 0; i < IMG_CACHE_MAX; i++)
        {
            if (g_imgCache[i].valid && g_imgCache[i].lastTick <= oldestTick)
            {
                oldestTick = g_imgCache[i].lastTick;
                oldest = i;
            }
        }
        if (oldest < 0) break;
        img_cache_free_slot(oldest);
        if (freeIdx < 0) freeIdx = oldest;
    }
    if (freeIdx < 0) return;

    BYTE* copy = (BYTE*)malloc(bsz);
    if (!copy) return;
    memcpy(copy, bgra, bsz);
    g_imgCache[freeIdx].valid = 1;
    s_copy(g_imgCache[freeIdx].url, url, MAX_URL);
    s_copy(g_imgCache[freeIdx].fmt, fmt ? fmt : "IMG", sizeof(g_imgCache[freeIdx].fmt));
    g_imgCache[freeIdx].w = w;
    g_imgCache[freeIdx].h = h;
    g_imgCache[freeIdx].bgra = copy;
    g_imgCache[freeIdx].byteSize = bsz;
    g_imgCache[freeIdx].lastTick = GetTickCount();
    g_imgCacheBytes += bsz;
}

/* Pictures for the page engine keep their transparency: premultiplied pixels, fmt "PNG+A" or "SVG".
 * The decoders only know a background colour, so such a file is read once on white and once on black. */
static void page_fit(BYTE** bgra, int* w, int* h)      /* photos larger than the screen need not stay that large in memory */
{
    img_shrink(bgra, w, h, IMG_ANY_DIM, *w > 2048 ? 6000000U : 16000000U);
}
static int page_decode(const BYTE* body, DWORD len, int maxDim, int* w, int* h, BYTE** bgra, const char** fmt)
{
    DWORD i = 0; int w2 = 0, h2 = 0; img_u8* dark = 0; const char* f2 = "";
    while (i < len && i < 400 && (body[i] <= ' ' || body[i] >= 0xEF)) i++;
    if (i < len && body[i] == '<')
    {
        *bgra = (BYTE*)wl_svg_image((const char*)body, (int)len, w, h); *fmt = "SVG";
        return *bgra != 0;
    }
    if (img_is_webp(body, len))
    {
        int alpha = 0;
        if (!img_webp(body, (img_u32)len, maxDim, 1, 0, w, h, bgra, &alpha)) return 0;
        *fmt = alpha ? "PNG+A" : "WEBP";
        page_fit(bgra, w, h);
        return 1;
    }
    if (!img_decode_any(body, len, maxDim, RGB_W32(255, 255, 255), w, h, bgra, fmt) || !*bgra) return 0;
    if (len > 3 && body[0] == 0xFF && body[1] == 0xD8) { page_fit(bgra, w, h); return 1; }      /* JPEG has none */
    if (img_decode_any(body, len, maxDim, RGB_W32(0, 0, 0), &w2, &h2, &dark, &f2) && dark && w2 == *w && h2 == *h)
    {
        int n = w2 * h2, any = 0; BYTE* a = *bgra;
        for (int k = 0; k < n && !any; k++) any = a[k * 4 + 1] != dark[k * 4 + 1] || a[k * 4] != dark[k * 4];
        if (any)
        {
            for (int k = 0; k < n; k++)
            {
                int d = 255 - (a[k * 4 + 1] - dark[k * 4 + 1]), m = dark[k * 4] > dark[k * 4 + 1] ? dark[k * 4] : dark[k * 4 + 1];
                if (dark[k * 4 + 2] > m) m = dark[k * 4 + 2];
                dark[k * 4 + 3] = (BYTE)(d > 255 ? 255 : d < m ? m : d);
            }
            free(*bgra); *bgra = dark; *fmt = "PNG+A";
            page_fit(bgra, w, h);
            return 1;
        }
    }
    if (dark) free(dark);
    page_fit(bgra, w, h);
    return 1;
}
static int  header_value(const char* h, const char* name, char* out, int cap);
#include "web_net.h"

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
        char fetchUrl[MAX_URL];
        rewrite_bing_thumb_url(im->src, fetchUrl, sizeof(fetchUrl), 0, 0);
        int maxDim = im->fullView ? 1600 : 1024;
        if (maxDim <= 1024 && img_cache_lookup(fetchUrl, &im->w, &im->h, &im->bgra, im->fmt, sizeof(im->fmt)))
            return;
        HTTP_RESP* r = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
        if (r)
        {
            int isComicImg = (s_istrstr(fetchUrl, "image-comic.pstatic.net") ||
                              s_istrstr(fetchUrl, "comic.naver.net"));
            char from[512];
            from[0] = '\0';
            if (!isComicImg && (s_istarts(t->url, "http://") || s_istarts(t->url, "https://"))) req_from(t->url, fetchUrl, 's', "GET", 0, from, sizeof(from));
            const char* eh = isComicImg ? "Referer: https://m.comic.naver.com/\r\n" : from[0] ? from : 0;
            DWORD imgTo = isComicImg ? 8000 : 4000;
            if (http_fetch_ex(fetchUrl, 0, 0, 0, eh, r, imgTo) && r->body && r->bodyLen > 8)
            {
                DWORD bgCol = im->hasBlendBg ? im->blendBg : g_th.viewBg;
                if (img_decode_any(r->body, r->bodyLen, maxDim, bgCol, &im->w, &im->h, &im->bgra, &fmt))
                {
                    s_copy(im->fmt, fmt, sizeof(im->fmt));
                    if (maxDim <= 1024 && net_may_keep(r)) img_cache_store(fetchUrl, im->w, im->h, im->bgra, fmt);
                }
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
    unsigned int argb = 0;
    if (!val || !web_parse_color_argb(val, &argb)) return 0;
    if (outCol) *outCol = RGB_W32((argb >> 16) & 255, (argb >> 8) & 255, argb & 255);
    return 1;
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
        else if (s_istarts(p, "border:") || s_istarts(p, "border-color:"))
        {
            const char* v = strchr(p, ':');
            if (v)
            {
                v++;
                /* Scan whitespace-delimited tokens in border shorthand for color */
                char tok[64];
                while (*v && *v != ';')
                {
                    while (*v == ' ' || *v == '\t') v++;
                    if (!*v || *v == ';') break;
                    int ti = 0;
                    if (s_istarts(v, "rgb(") || s_istarts(v, "rgba(") || s_istarts(v, "hsl(") || s_istarts(v, "hsla("))
                    {
                        while (*v && *v != ')' && *v != ';' && ti < 62) tok[ti++] = *v++;
                        if (*v == ')' && ti < 62) tok[ti++] = *v++;
                    }
                    else
                    {
                        while (*v && *v != ' ' && *v != '\t' && *v != ';' && ti < 62) tok[ti++] = *v++;
                    }
                    tok[ti] = '\0';
                    DWORD bc = 0;
                    if (parse_css_color(tok, &bc)) { r->hasBorder = 1; r->borderCol = bc; }
                }
            }
        }
        else if (s_istarts(p, "font-weight:"))
        {
            const char* v = p + 12; while (*v == ' ') v++;
            if (s_istarts(v, "bold") || atoi(v) >= 600) r->bold = 1;
        }
        else if (s_istarts(p, "font-style:"))
        {
            const char* v = p + 11; while (*v == ' ') v++;
            if (s_istarts(v, "italic") || s_istarts(v, "oblique")) r->italic = 1;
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
                html_unescape_inplace(out);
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
        const char* dot = strchr(r->selector, '.');
        if (r->selector[0] == '.' && cls[0])
        {
            if (s_istrstr(cls, r->selector + 1)) match = 1;
        }
        else if (dot && dot != r->selector && cls[0])
        {
            int tl = (int)(dot - r->selector);
            if ((int)strlen(tname) == tl && s_istarts(tname, r->selector) && s_istrstr(cls, dot + 1)) match = 1;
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
            if (r->hasBorder) { out->hasBorder = 1; out->borderCol = r->borderCol; }
            if (r->bold)      out->bold = 1;
            if (r->italic)    out->italic = 1;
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

static void tab_free_canvases(TAB_STATE* t)
{
    for (int i = 0; i < t->canvasCount; i++)
        if (t->canvases[i].cv) { web_canvas_destroy(t->canvases[i].cv); t->canvases[i].cv = 0; }
    t->canvasCount = 0;
}

static void tab_free_images(TAB_STATE* t)
{
    par_cancel_tab(t);
    for (int i = 0; i < t->imageCount; i++)
        if (t->images[i].bgra) { free(t->images[i].bgra); t->images[i].bgra = 0; }
    t->imageCount = 0;
    tab_free_canvases(t);
}

static void doc_compute_layout(TAB_STATE* t);
static DOC_LINE* doc_new_line(TAB_STATE* t, BYTE kind, BYTE indent, BYTE align, BYTE hasBg, DWORD bg,
                              short detailsIdx, BYTE isDetHdr);

/* JavaScript <-> Live DOM Host Callbacks */
static unsigned int js_cb_tick(void* ctx) { (void)ctx; return (unsigned int)GetTickCount(); }

static void js_cb_busy(void* ctx, unsigned int ms);

/* Problems of a page go into the log of the system (JGOSDBG.LOG), a few for each page. No addresses with their
 * parameters, nothing that was typed, and nothing of private tabs. */
static void web_log(TAB_STATE* t, const char* what, const char* text)
{
    char host[128], line[420]; int o;
    if (!t || t->isPrivate || t->logCount >= 12) return;
    t->logCount++;
    url_host(t->url, host, sizeof(host));
    snprintf(line, sizeof(line), "%s: %s: ", host, what);
    o = (int)strlen(line);
    for (int skip = 0; *text && o < (int)sizeof(line) - 1; text++)
    {
        if (*text == '?') skip = 1;
        else if (*text == ' ' || *text == '\n' || *text == ')' || *text == '"') skip = 0;
        if (!skip) line[o++] = (unsigned char)*text < ' ' ? ' ' : *text;
    }
    line[o] = '\0';
    JG_WriteDebugLog("WEB", line);
}

static void js_cb_console(void* ctx, int level, const char* msg)
{
    if (level == 2) web_log((TAB_STATE*)ctx, "script error", msg);
}

static void js_cb_alert(void* ctx, const char* msg)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    if (!t || !msg) return;
    s_copy(t->jsAlertMsg, msg, sizeof(t->jsAlertMsg));
    snprintf(t->status, sizeof(t->status), "JS Alert: %s", msg);
    t->jsNeedsRepaint = 1;
}

static int js_cb_confirm(void* ctx, const char* msg)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    if (t && msg)
    {
        s_copy(t->jsAlertMsg, msg, sizeof(t->jsAlertMsg));
        snprintf(t->status, sizeof(t->status), "JS Confirm (OK): %s", msg);
        t->jsNeedsRepaint = 1;
    }
    return 1;
}

static int js_cb_prompt(void* ctx, const char* msg, const char* defVal, char* out, int cap)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    if (out && cap > 0) s_copy(out, defVal ? defVal : "", cap);
    if (t && msg)
    {
        snprintf(t->status, sizeof(t->status), "JS Prompt: %s", msg);
        t->jsNeedsRepaint = 1;
    }
    return 1;
}

static void js_cb_doc_write(void* ctx, const char* html)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    if (!t || !html) return;
    int cur = (int)strlen(t->jsDocWrite);
    int rem = (int)sizeof(t->jsDocWrite) - 1 - cur;
    if (rem > 0)
    {
        int n = (int)strlen(html);
        if (n > rem) n = rem;
        memcpy(t->jsDocWrite + cur, html, (size_t)n);
        t->jsDocWrite[cur + n] = '\0';
    }
}

static void js_cb_get_title(void* ctx, char* out, int cap)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    s_copy(out, t ? t->title : "", cap);
}

static void js_cb_set_title(void* ctx, const char* title)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    if (!t || !title) return;
    s_copy(t->title, title, MAX_TITLE);
    if (g_tabCount > 0 && t == g_tabs[g_activeTab])
    {
        char wt[128];
        snprintf(wt, sizeof(wt), "%s - JG Mini Web Browser Pro v7", t->title);
        SetWindowTextA(g_hwnd, wt);
    }
    t->jsNeedsRepaint = 1;
}

static void js_cb_get_url(void* ctx, char* out, int cap)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    s_copy(out, t ? t->url : "", cap);
}

static void js_cb_navigate(void* ctx, const char* url)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    if (!t || !url || !url[0]) return;
    resolve_rel_url(t->url, url, t->jsPendingNav, MAX_URL);
    if (t->navLong) { free(t->navLong); t->navLong = 0; }
    if (strlen(t->jsPendingNav) + 1 >= MAX_URL && s_istarts(url, "http") && strlen(url) < 8192)
    {
        /* Sign-in pages hand over long addresses */
        t->navLong = (char*)malloc(strlen(url) + 1);
        if (t->navLong) s_copy(t->navLong, url, (int)strlen(url) + 1);
    }
}

/* Resolve synthetic ("__ln12", "__fm3", "__cv0") or named element IDs */
static int js_find_line_idx(TAB_STATE* t, const char* id)
{
    if (!t || !id || !id[0]) return -1;
    if (s_istarts(id, "__ln"))
    {
        int idx = atoi(id + 4);
        if (idx >= 0 && idx < t->lineCount) return idx;
        return -1;
    }
    for (int i = 0; i < t->lineCount; i++)
        if (s_ieq(t->lines[i].elemId, id)) return i;
    return -1;
}

static int js_find_form_idx(TAB_STATE* t, const char* id)
{
    if (!t || !id || !id[0]) return -1;
    if (s_istarts(id, "__fm"))
    {
        int idx = atoi(id + 4);
        if (idx >= 0 && idx < t->formCount) return idx;
        return -1;
    }
    for (int i = 0; i < t->formCount; i++)
        if (s_ieq(t->forms[i].id, id)) return i;
    return -1;
}

static int js_find_canvas_idx(TAB_STATE* t, const char* id)
{
    if (!t || !id || !id[0]) return -1;
    if (s_istarts(id, "__cv"))
    {
        int idx = atoi(id + 4);
        if (idx >= 0 && idx < t->canvasCount) return idx;
        return -1;
    }
    for (int i = 0; i < t->canvasCount; i++)
        if (s_ieq(t->canvases[i].id, id)) return i;
    return -1;
}

static int js_cb_elem_get(void* ctx, const char* id, const char* prop, char* out, int cap)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    if (!t || !id || !id[0]) return 0;
    if (s_ieq(id, "body") || s_ieq(id, "head") || s_ieq(id, "html"))
    {
        if (s_ieq(prop, "__exists")) { s_copy(out, "1", cap); return 1; }
        if (s_ieq(prop, "tagName")) { s_copy(out, s_ieq(id, "body") ? "BODY" : (s_ieq(id, "head") ? "HEAD" : "HTML"), cap); return 1; }
        if (s_ieq(prop, "innerHTML") || s_ieq(prop, "textContent") || s_ieq(prop, "innerText")) { s_copy(out, t->title, cap); return 1; }
        return 0;
    }
    int ci = js_find_canvas_idx(t, id);
    if (ci >= 0)
    {
        DOC_CANVAS* cv = &t->canvases[ci];
        if (s_ieq(prop, "__exists")) { s_copy(out, "1", cap); return 1; }
        if (s_ieq(prop, "tagName")) { s_copy(out, "CANVAS", cap); return 1; }
        if (s_ieq(prop, "className")) { s_copy(out, cv->className, cap); return 1; }
        if (s_ieq(prop, "width")) { snprintf(out, cap, "%d", cv->cv ? cv->cv->w : cv->w); return 1; }
        if (s_ieq(prop, "height")) { snprintf(out, cap, "%d", cv->cv ? cv->cv->h : cv->h); return 1; }
    }
    int fi = js_find_form_idx(t, id);
    if (fi >= 0)
    {
        DOC_FORM* fm = &t->forms[fi];
        if (s_ieq(prop, "__exists")) { s_copy(out, "1", cap); return 1; }
        if (s_ieq(prop, "value")) { s_copy(out, fm->value, cap); return 1; }
        if (s_ieq(prop, "checked")) { s_copy(out, fm->checked ? "1" : "0", cap); return 1; }
        if (s_ieq(prop, "disabled")) { s_copy(out, fm->disabled ? "1" : "0", cap); return 1; }
        if (s_ieq(prop, "className")) { s_copy(out, fm->className, cap); return 1; }
        if (s_ieq(prop, "tagName")) { s_copy(out, (fm->kind == FC_SELECT) ? "SELECT" : ((fm->kind == FC_TEXTAREA) ? "TEXTAREA" : "INPUT"), cap); return 1; }
        if (s_ieq(prop, "innerHTML") || s_ieq(prop, "textContent") || s_ieq(prop, "innerText"))
        {
            s_copy(out, fm->label[0] ? fm->label : fm->value, cap);
            return 1;
        }
    }
    int li = js_find_line_idx(t, id);
    if (li >= 0)
    {
        DOC_LINE* ln = &t->lines[li];
        if (s_ieq(prop, "__exists")) { s_copy(out, "1", cap); return 1; }
        if (s_ieq(prop, "innerHTML") || s_ieq(prop, "textContent") || s_ieq(prop, "innerText"))
        {
            s_copy(out, ln->text, cap); return 1;
        }
        if (s_ieq(prop, "className")) { s_copy(out, ln->className, cap); return 1; }
        if (s_ieq(prop, "hidden")) { s_copy(out, ln->jsHidden ? "1" : "0", cap); return 1; }
        if (s_ieq(prop, "tagName")) { s_copy(out, ln->tagName[0] ? ln->tagName : "DIV", cap); return 1; }
        if (s_ieq(prop, "style.display")) { s_copy(out, ln->jsHidden ? "none" : "block", cap); return 1; }
        if (s_ieq(prop, "src") && ln->kind == LK_IMAGE && ln->imgIdx >= 0 && ln->imgIdx < t->imageCount)
        {
            s_copy(out, t->images[ln->imgIdx].src, cap); return 1;
        }
        if (s_ieq(prop, "src") && ln->kind == LK_AUDIO)
        {
            s_copy(out, t->audioSrc, cap); return 1;
        }
    }
    return 0;
}

static int js_cb_elem_set(void* ctx, const char* id, const char* prop, const char* val)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    if (!t || !id || !id[0] || !val) return 0;
    int hit = 0;
    int ci = js_find_canvas_idx(t, id);
    int fi = js_find_form_idx(t, id);
    int li = js_find_line_idx(t, id);
    if (ci >= 0 && t->canvases[ci].lineIdx >= 0 && li < 0) li = t->canvases[ci].lineIdx;

    if (s_ieq(prop, "id"))
    {
        if (ci >= 0) { s_copy(t->canvases[ci].id, val, sizeof(t->canvases[ci].id)); hit = 1; }
        if (fi >= 0) { s_copy(t->forms[fi].id, val, sizeof(t->forms[fi].id)); hit = 1; }
        if (li >= 0) { s_copy(t->lines[li].elemId, val, sizeof(t->lines[li].elemId)); hit = 1; }
        return hit;
    }
    if (ci >= 0)
    {
        DOC_CANVAS* cv = &t->canvases[ci];
        if (s_ieq(prop, "width") || s_ieq(prop, "style.width"))
        {
            int nw = atoi(val);
            if (nw >= 16 && nw <= 1200 && cv->cv) { web_canvas_resize(cv->cv, nw, cv->cv->h); cv->w = nw; hit = 1; }
        }
        else if (s_ieq(prop, "height") || s_ieq(prop, "style.height"))
        {
            int nh = atoi(val);
            if (nh >= 16 && nh <= 800 && cv->cv) { web_canvas_resize(cv->cv, cv->cv->w, nh); cv->h = nh; doc_compute_layout(t); hit = 1; }
        }
        else if (s_ieq(prop, "className")) { s_copy(cv->className, val, sizeof(cv->className)); hit = 1; }
    }
    if (fi >= 0)
    {
        DOC_FORM* fm = &t->forms[fi];
        if (s_ieq(prop, "value"))
        {
            s_copy(fm->value, val, sizeof(fm->value));
            if (fm->kind == FC_COLOR) parse_css_color(val, &fm->colorVal);
            hit = 1;
        }
        else if (s_ieq(prop, "checked")) { fm->checked = (val[0] == '1' || s_ieq(val, "true")) ? 1 : 0; hit = 1; }
        else if (s_ieq(prop, "disabled")) { fm->disabled = (val[0] == '1' || s_ieq(val, "true")) ? 1 : 0; hit = 1; }
        else if (s_ieq(prop, "className")) { s_copy(fm->className, val, sizeof(fm->className)); hit = 1; }
        else if (s_ieq(prop, "innerHTML") || s_ieq(prop, "textContent") || s_ieq(prop, "innerText"))
        {
            s_copy(fm->label, val, sizeof(fm->label)); hit = 1;
        }
    }
    if (li >= 0)
    {
        DOC_LINE* ln = &t->lines[li];
        hit = 1;
        if (s_ieq(prop, "innerHTML") || s_ieq(prop, "textContent") || s_ieq(prop, "innerText"))
        {
            if (ln->kind != LK_CANVAS)
            {
                char clean[MAX_LINE_TEXT];
                strip_html_to_ascii(val, (DWORD)strlen(val), clean, sizeof(clean));
                s_copy(ln->text, clean, MAX_LINE_TEXT);
                int slen = (int)strlen(ln->text);
                if (ln->spanCount == 0)
                {
                    memset(&ln->spans[0], 0, sizeof(DOC_SPAN));
                    ln->spans[0].linkIdx = -1;
                }
                ln->spanCount = (slen > 0) ? 1 : 0;
                ln->spans[0].start = 0;
                ln->spans[0].len = (BYTE)slen;
            }
        }
        else if (s_ieq(prop, "className")) { s_copy(ln->className, val, sizeof(ln->className)); }
        else if (s_ieq(prop, "hidden")) { ln->jsHidden = (val[0] == '1' || s_ieq(val, "true")) ? 1 : 0; doc_compute_layout(t); }
        else if (s_ieq(prop, "style.color"))
        {
            DWORD col = 0;
            if (parse_css_color(val, &col))
            {
                if (ln->spanCount == 0 && ln->text[0]) { ln->spanCount = 1; ln->spans[0].start = 0; ln->spans[0].len = (BYTE)strlen(ln->text); ln->spans[0].linkIdx = -1; }
                for (int s = 0; s < ln->spanCount; s++) { ln->spans[s].flags |= SF_HAS_FG; ln->spans[s].fgColor = col; }
            }
        }
        else if (s_ieq(prop, "style.backgroundColor") || s_ieq(prop, "style.background"))
        {
            DWORD col = 0;
            if (parse_css_color(val, &col)) { ln->hasBg = 1; ln->bgColor = col; }
        }
        else if (s_ieq(prop, "style.borderColor"))
        {
            DWORD col = 0;
            if (parse_css_color(val, &col)) { ln->hasBorder = 1; ln->borderColor = col; }
        }
        else if (s_ieq(prop, "style.fontWeight"))
        {
            BYTE b = (s_istarts(val, "bold") || atoi(val) >= 600) ? 1 : 0;
            for (int s = 0; s < ln->spanCount; s++) { if (b) ln->spans[s].flags |= SF_BOLD; else ln->spans[s].flags &= ~SF_BOLD; }
        }
        else if (s_ieq(prop, "style.textDecoration"))
        {
            BYTE u = s_istrstr(val, "underline") ? 1 : 0;
            BYTE st = s_istrstr(val, "line-through") ? 1 : 0;
            for (int s = 0; s < ln->spanCount; s++)
            {
                if (u) ln->spans[s].flags |= SF_UNDERLINE; else ln->spans[s].flags &= ~SF_UNDERLINE;
                if (st) ln->spans[s].flags |= SF_STRIKE; else ln->spans[s].flags &= ~SF_STRIKE;
            }
        }
        else if (s_ieq(prop, "style.textAlign"))
        {
            ln->align = s_ieq(val, "center") ? 1 : (s_ieq(val, "right") ? 2 : 0);
        }
        else if (s_ieq(prop, "style.display"))
        {
            ln->jsHidden = s_ieq(val, "none") ? 1 : 0;
            doc_compute_layout(t);
        }
    }
    if (hit) t->jsNeedsRepaint = 1;
    return hit;
}

static void js_cb_viewport(void* ctx, int* outW, int* outH, int* outScrollY)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    int vw = g_rcView.right - g_rcView.left; if (vw <= 0) vw = g_clientW - 24;
    int vh = g_rcView.bottom - g_rcView.top; if (vh <= 0) vh = g_clientH - 96;
    if (t && t->page)
    {
        int z = t->pageZoom ? t->pageZoom : 100;
        if (outW) *outW = (vw - 2) * 100 / z;
        if (outH) *outH = (vh - 2) * 100 / z;
        if (outScrollY) *outScrollY = t->scrollY * 100 / z;
        return;
    }
    if (outW) *outW = vw;
    if (outH) *outH = vh;
    if (outScrollY) *outScrollY = t ? t->scrollY : 0;
}

static void js_cb_scroll_to(void* ctx, int x, int y)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    (void)x;
    if (!t) return;
    int vh = g_rcView.bottom - g_rcView.top; if (vh <= 0) vh = g_clientH - 96;
    if (t->page) { page_fresh(t); if (t->pageZoom) y = y * t->pageZoom / 100; }
    int maxS = t->docHeight - vh; if (maxS < 0) maxS = 0;
    if (y < 0) y = 0;
    if (y > maxS) y = maxS;
    t->scrollY = y;
    t->jsNeedsRepaint = 1;
}

static void js_cb_history_nav(void* ctx, int delta)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    if (!t || delta == 0) return;
    if (t->page) { t->jsHistory = delta; t->jsNeedsRepaint = 1; return; }
    int np = t->histPos + delta;
    if (np >= 0 && np < t->histCount)
    {
        t->histPos = np;
        s_copy(t->jsPendingNav, t->hist[np], MAX_URL);
    }
}

static void js_cb_repaint(void* ctx)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    if (t) t->jsNeedsRepaint = 1;
}

/* Headers of a script that it may set itself. A line "\1cred=..." says which cookies it wants. */
static char* script_headers(const char* h, int* cred)
{
    static const char* no[] = { "cookie", "host", "origin", "referer", "content-length", "connection", "keep-alive", "user-agent", "accept-encoding",
                                "transfer-encoding", "te", "upgrade", "expect", "trailer", "via", "date", "dnt", "proxy-", "sec-", "set-cookie", 0 };
    size_t n = h ? strlen(h) : 0, o = 0; char* out = (char*)malloc(n + 3);
    *cred = 1;
    if (!out) return 0;
    while (h && *h)
    {
        const char *e = h, *c; int bad = 0;
        while (*e && *e != '\r' && *e != '\n') e++;
        if (s_istarts(h, "\1cred=")) *cred = h[6] == 'i' ? 2 : h[6] == 'o' ? 0 : 1;
        else
        {
            for (c = h; c < e && *c != ':'; c++) if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '-' || *c == '_' || *c == '.')) bad = 1;
            if (c == h || c == e) bad = 1;
            for (int i = 0; no[i] && !bad; i++)
            {
                int l = (int)strlen(no[i]);
                if (s_istarts(h, no[i]) && (no[i][l - 1] == '-' || h[l] == ':')) bad = 1;
            }
            if (!bad) { memcpy(out + o, h, (size_t)(e - h)); o += (size_t)(e - h); out[o++] = '\r'; out[o++] = '\n'; }
        }
        while (*e == '\r' || *e == '\n') e++;
        h = e;
    }
    out[o] = '\0';
    return out;
}

static void url_origin(const char* url, char* out, int cap)
{
    int s = 0; WORD port = 0; char host[256]; char* path = (char*)malloc(8192);
    out[0] = '\0';
    if (path && parse_url(url, &s, host, sizeof(host), &port, path, 8192))
    {
        if (port == (s ? 443 : 80)) snprintf(out, (size_t)cap, "%s://%s", s ? "https" : "http", host);
        else snprintf(out, (size_t)cap, "%s://%s:%d", s ? "https" : "http", host, (int)port);
    }
    if (path) free(path);
}

static int header_value(const char* h, const char* name, char* out, int cap)
{
    int n = (int)strlen(name), i = 0;
    out[0] = '\0';
    for (; h && *h; h++)
    {
        if (s_istarts(h, name) && h[n] == ':')
        {
            for (h += n + 1; *h == ' '; h++) {}
            while (h[i] && h[i] != '\r' && h[i] != '\n' && i < cap - 1) { out[i] = h[i]; i++; }
            while (i > 0 && out[i - 1] == ' ') i--;
            out[i] = '\0';
            return 1;
        }
        while (*h && *h != '\n') h++;
        if (!*h) break;
    }
    return 0;
}

static int js_cb_net(void* ctx, int op, int id, const char* method, const char* url, const char* hdrs, const void* body, int len, int flags);
static int js_cb_http_request(void* ctx, const char* method, const char* url,
                              const char* reqHdrs, const char* reqBody,
                              int* outStatus, char* outHdrs, int hdrCap,
                              char** outBody, int* outLen)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    if (!url || !url[0] || !outStatus || !outBody || !outLen) return 0;
    *outStatus = 0; *outBody = 0; *outLen = 0;
    if (outHdrs && hdrCap > 0) outHdrs[0] = '\0';

    static char absUrl[8192];
    if (s_istarts(url, "http://") || s_istarts(url, "https://")) s_copy(absUrl, url, sizeof(absUrl));
    else resolve_rel_url(t ? t->url : "about:home", url, absUrl, sizeof(absUrl));

    /* Built-in offline JSON/text test endpoint for local scripts & diagnostics */
    if (s_istarts(absUrl, "about:api/"))
    {
        const char* json = "{\"ok\":true,\"browser\":\"JG Mini Web Browser Pro\",\"engine\":\"QuickJS ES2023\",\"features\":[\"Canvas2D\",\"SVG\",\"Audio\",\"Video\",\"Fetch\",\"Storage\",\"LiveDOM\"]}";
        int jl = (int)strlen(json);
        char* b = (char*)malloc((size_t)jl + 1);
        if (!b) return 0;
        memcpy(b, json, (size_t)jl + 1);
        *outBody = b; *outLen = jl; *outStatus = 200;
        if (outHdrs && hdrCap > 0) s_copy(outHdrs, "Content-Type: application/json\r\n", hdrCap);
        return 1;
    }
    if (!s_istarts(absUrl, "http://") && !s_istarts(absUrl, "https://")) return 0;

    HTTP_RESP* resp = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!resp) return 0;
    int plain = s_ieq(method, "GET") || s_ieq(method, "HEAD"), cred = 1, web = t && (s_istarts(t->url, "http://") || s_istarts(t->url, "https://"));
    const char* postPtr = plain ? 0 : reqBody ? reqBody : "";
    char *own = script_headers(reqHdrs, &cred), mine[300], theirs[300], val[300];
    char* hdrs = own ? (char*)malloc(strlen(own) + MAX_URL + 800) : 0;
    if (!hdrs) { if (own) free(own); free(resp); return 0; }
    mine[0] = '\0';
    if (web) url_origin(t->url, mine, sizeof(mine));
    url_origin(absUrl, theirs, sizeof(theirs));
    int cross = strcmp(mine, theirs) != 0, cookies = web && (cred == 2 || (cred == 1 && !cross));
    req_from(t ? t->url : "about:blank", absUrl, cookies ? 's' : 'n', plain ? "GET" : method, cross, hdrs, MAX_URL + 700);
    snprintf(hdrs + strlen(hdrs), strlen(own) + 1, "%s", own);
    int ok = http_fetch_ex(absUrl, postPtr, "text/plain;charset=UTF-8", 0, hdrs, resp, 6000);
    free(own); free(hdrs);
    if (ok && web)
    {
        /* Pages of other sites are only readable if they allow it. Without this rule any page could
         * read the mail of somebody who is signed in. */
        url_origin(resp->finalUrl, theirs, sizeof(theirs));
        if (cross || strcmp(mine, theirs) != 0)
        {
            header_value(resp->headers, "Access-Control-Allow-Origin", val, sizeof(val));
            ok = strcmp(val, mine) == 0 || (strcmp(val, "*") == 0 && !(cookies && cred == 2));
            if (ok && cookies && cred == 2) ok = header_value(resp->headers, "Access-Control-Allow-Credentials", val, sizeof(val)) && s_ieq(val, "true");
        }
    }
    if (!ok) { if (resp->body) free(resp->body); free(resp); return 0; }
    *outStatus = resp->statusCode;
    if (outHdrs && hdrCap > 0)
    {
        /* Cookies are not for scripts */
        int o = 0;
        for (const char* h = resp->headers; *h; )
        {
            const char* e = h; while (*e && *e != '\n') e++;
            if (*e) e++;
            if (!s_istarts(h, "Set-Cookie:") && o + (int)(e - h) < hdrCap) { memcpy(outHdrs + o, h, (size_t)(e - h)); o += (int)(e - h); }
            h = e;
        }
        outHdrs[o] = '\0';
    }
    *outBody = (char*)resp->body;
    *outLen = (int)resp->bodyLen;
    free(resp);
    return 1;
}

static void js_append_id_csv(char* buf, int cap, const char* id)
{
    if (!buf || !id || !id[0]) return;
    int cur = (int)strlen(buf);
    int add = (int)strlen(id);
    int need = cur + (cur > 0 ? 1 : 0) + add;
    if (need >= cap - 1) return;
    if (cur > 0) buf[cur++] = '\n';
    memcpy(buf + cur, id, (size_t)add);
    buf[cur + add] = '\0';
}

static int js_cb_dom_query(void* ctx, const char* query, int mode, char* outIdsCsv, int bufCap)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    if (!t || !query || !query[0] || !outIdsCsv || bufCap <= 1) return 0;
    outIdsCsv[0] = '\0';

    if (mode == 0 && query[0] == '#')
    {
        char probe[8];
        if (js_cb_elem_get(t, query + 1, "__exists", probe, sizeof(probe)))
        {
            js_append_id_csv(outIdsCsv, bufCap, query + 1);
            return 1;
        }
        return 0;
    }

    int count = 0;
    int wantClass = (mode == 2) || (mode == 0 && query[0] == '.');
    const char* clsQ = (mode == 0 && query[0] == '.') ? (query + 1) : query;
    const char* dot = (mode == 0 && query[0] != '#' && query[0] != '.') ? strchr(query, '.') : 0;

    /* Match lines */
    for (int i = 0; i < t->lineCount && count < 48; i++)
    {
        DOC_LINE* ln = &t->lines[i];
        int match = 0;
        if (wantClass)
        {
            if (ln->className[0] && s_istrstr(ln->className, clsQ)) match = 1;
        }
        else if (dot)
        {
            int tl = (int)(dot - query);
            if ((int)strlen(ln->tagName) == tl && s_istarts(ln->tagName, query) &&
                ln->className[0] && s_istrstr(ln->className, dot + 1)) match = 1;
        }
        else
        {
            if (s_ieq(ln->tagName, query)) match = 1;
        }
        if (match)
        {
            char idb[32];
            if (ln->elemId[0]) s_copy(idb, ln->elemId, sizeof(idb));
            else snprintf(idb, sizeof(idb), "__ln%d", i);
            js_append_id_csv(outIdsCsv, bufCap, idb);
            count++;
        }
    }
    /* Match forms (if tag/class query matches input/button/select/textarea) */
    for (int i = 0; i < t->formCount && count < 48; i++)
    {
        DOC_FORM* fm = &t->forms[i];
        const char* ft = (fm->kind == FC_SELECT) ? "select" : ((fm->kind == FC_TEXTAREA) ? "textarea" : ((fm->kind == FC_BUTTON || fm->kind == FC_SUBMIT || fm->kind == FC_RESET) ? "button" : "input"));
        int match = wantClass ? (fm->className[0] && s_istrstr(fm->className, clsQ)) : s_ieq(ft, query);
        if (match)
        {
            char idb[32];
            if (fm->id[0]) s_copy(idb, fm->id, sizeof(idb));
            else snprintf(idb, sizeof(idb), "__fm%d", i);
            js_append_id_csv(outIdsCsv, bufCap, idb);
            count++;
        }
    }
    return count;
}

static int js_cb_dom_create(void* ctx, const char* tag, const char* parentId, char* outId, int idCap)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    (void)parentId;
    if (!t || !tag || !outId || idCap <= 0 || t->lineCount >= MAX_LINES - 1) return 0;

    snprintf(outId, idCap, "__dyn%d", ++t->nextDynId);
    BYTE kind = LK_TEXT;
    if (tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6' && tag[2] == '\0') kind = (BYTE)(LK_H1 + (tag[1] - '1'));
    else if (s_ieq(tag, "hr")) kind = LK_HR;
    else if (s_ieq(tag, "pre") || s_ieq(tag, "code")) kind = LK_CODE;
    else if (s_ieq(tag, "blockquote")) kind = LK_QUOTE;
    else if (s_ieq(tag, "canvas") && t->canvasCount < MAX_CANVASES) kind = LK_CANVAS;
    else if ((s_ieq(tag, "button") || s_ieq(tag, "input")) && t->formCount < MAX_FORMS) kind = LK_FORM_CTRL;
    else if (s_ieq(tag, "audio")) kind = LK_AUDIO;

    int lineIdx = t->lineCount;
    DOC_LINE* ln = doc_new_line(t, kind, 0, 0, 0, 0, -1, 0);
    if (!ln) return 0;
    s_copy(ln->elemId, outId, sizeof(ln->elemId));
    s_copy(ln->tagName, tag, sizeof(ln->tagName));

    if (kind == LK_CANVAS)
    {
        int ci = t->canvasCount++;
        memset(&t->canvases[ci], 0, sizeof(DOC_CANVAS));
        s_copy(t->canvases[ci].id, outId, sizeof(t->canvases[ci].id));
        t->canvases[ci].w = 300; t->canvases[ci].h = 150;
        t->canvases[ci].cv = web_canvas_create(300, 150);
        t->canvases[ci].lineIdx = (short)lineIdx;
        ln->canvasIdx = (short)ci;
    }
    else if (kind == LK_FORM_CTRL)
    {
        int fi = t->formCount++;
        memset(&t->forms[fi], 0, sizeof(DOC_FORM));
        DOC_FORM* fm = &t->forms[fi];
        s_copy(fm->id, outId, sizeof(fm->id));
        s_copy(fm->action, t->url, sizeof(fm->action));
        fm->kind = s_ieq(tag, "button") ? FC_BUTTON : FC_TEXT;
        s_copy(fm->label, "Button", sizeof(fm->label));
        ln->formIdx = (short)fi;
    }
    else if (kind == LK_AUDIO)
    {
        t->audioActive = 1;
        s_copy(t->audioId, outId, sizeof(t->audioId));
        if (!t->audioDurMs) t->audioDurMs = 15000;
    }

    doc_compute_layout(t);
    t->jsNeedsRepaint = 1;
    return 1;
}

static int js_cb_dom_remove(void* ctx, const char* id)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    int li = js_find_line_idx(t, id);
    if (li < 0)
    {
        int ci = js_find_canvas_idx(t, id);
        if (ci >= 0) li = t->canvases[ci].lineIdx;
    }
    if (li >= 0)
    {
        t->lines[li].jsHidden = 1;
        doc_compute_layout(t);
        t->jsNeedsRepaint = 1;
        return 1;
    }
    return 0;
}

static int js_cb_elem_attr(void* ctx, const char* id, int op, const char* attr, const char* setVal, char* outVal, int cap)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    if (!t || !id || !id[0] || !attr || !attr[0]) return 0;
    if (op == 0 || op == 3)
    {
        char tmp[256]; tmp[0] = '\0';
        const char* p = s_ieq(attr, "class") ? "className" : attr;
        int ok = js_cb_elem_get(t, id, p, tmp, sizeof(tmp));
        if (ok && op == 0 && outVal && cap > 0) s_copy(outVal, tmp, cap);
        return ok;
    }
    if (op == 1)
    {
        const char* p = s_ieq(attr, "class") ? "className" : attr;
        return js_cb_elem_set(t, id, p, setVal ? setVal : "");
    }
    if (op == 2)
    {
        const char* p = s_ieq(attr, "class") ? "className" : attr;
        return js_cb_elem_set(t, id, p, "");
    }
    return 0;
}

static void* js_cb_canvas_get(void* ctx, const char* id, int* outW, int* outH)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    if (t && s_istarts(id, "__w")) return page_canvas(t, atoi(id + 3));
    int ci = js_find_canvas_idx(t, id);
    if (ci < 0 || !t->canvases[ci].cv) return 0;
    if (outW) *outW = t->canvases[ci].cv->w;
    if (outH) *outH = t->canvases[ci].cv->h;
    t->jsNeedsRepaint = 1;
    return t->canvases[ci].cv;
}

static int js_cb_media_cmd(void* ctx, const char* id, const char* cmd, double val, double* outVal, char* outStr, int cap)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    (void)val; (void)outVal; (void)outStr; (void)cap;
    if (!t || !cmd) return 0;
    DWORD now = GetTickCount();
    if (s_ieq(cmd, "click"))
    {
        int fi = js_find_form_idx(t, id);
        if (fi >= 0 && t->forms[fi].onclick[0] && t->js)
        {
            js_eval(t->js, t->forms[fi].onclick, (int)strlen(t->forms[fi].onclick), 0, 0);
            t->jsNeedsRepaint = 1;
            return 1;
        }
        return 0;
    }
    if (t->audioActive && (s_ieq(id, t->audioId) || !id[0] || !t->video || wv_mode(t->video) == WV_MODE_NONE))
    {
        if (s_ieq(cmd, "play")) { t->audioPlaying = 1; t->audioLastTickMs = now; t->jsNeedsRepaint = 1; return 1; }
        if (s_ieq(cmd, "pause")) { t->audioPlaying = 0; t->jsNeedsRepaint = 1; return 1; }
    }
    if (t->video && wv_mode(t->video) != WV_MODE_NONE)
    {
        if (s_ieq(cmd, "play") && !wv_is_playing(t->video)) { wv_toggle_play(t->video, now); t->jsNeedsRepaint = 1; return 1; }
        if (s_ieq(cmd, "pause") && wv_is_playing(t->video)) { wv_toggle_play(t->video, now); t->jsNeedsRepaint = 1; return 1; }
    }
    return 0;
}

#include "web_store.h"

static int js_cb_cookie(void* ctx, int isSet, const char* val, char* out, int cap)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    if (!t) return 0;
    if (g_auth && !t->isPrivate && !net_is_private() && (s_istarts(t->url, "http://") || s_istarts(t->url, "https://")))
    {
        /* The same cookies that the servers get, except those meant only for them */
        int https = 0; WORD port = 0; char host[256]; char* path = (char*)malloc(8192); int r = 0;
        if (path && parse_url(t->url, &https, host, sizeof(host), &port, path, 8192))
        {
            if (!isSet) { if (out && cap > 0) wa_script_cookies(g_auth, host, path, https, browser_unix_now(), out, cap); r = 1; }
            else if (val && val[0]) r = wa_set_cookie(g_auth, host, val, browser_unix_now(), 0, 1);
        }
        if (path) free(path);
        return r;
    }
    if (!isSet)
    {
        if (out && cap > 0) s_copy(out, t->docCookie, cap);
        return 1;
    }
    if (!val || !val[0]) return 0;
    /* Keep just key=value part before ';' */
    char pair[192];
    int pi = 0;
    while (val[pi] && val[pi] != ';' && pi < (int)sizeof(pair) - 1) { pair[pi] = val[pi]; pi++; }
    while (pi > 0 && pair[pi - 1] == ' ') pi--;
    pair[pi] = '\0';
    if (!pair[0]) return 0;

    int cur = (int)strlen(t->docCookie);
    int rem = (int)sizeof(t->docCookie) - 1 - cur;
    if (rem > pi + 2)
    {
        if (cur > 0) { t->docCookie[cur++] = ';'; t->docCookie[cur++] = ' '; }
        memcpy(t->docCookie + cur, pair, (size_t)pi);
        t->docCookie[cur + pi] = '\0';
    }
    return 1;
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
    JS_HOST host;
    memset(&host, 0, sizeof(host));
    host.userCtx = t;
    host.get_tick = js_cb_tick;
    host.on_console = js_cb_console;
    host.on_alert = js_cb_alert;
    host.on_confirm = js_cb_confirm;
    host.on_prompt = js_cb_prompt;
    host.on_doc_write = js_cb_doc_write;
    host.on_get_title = js_cb_get_title;
    host.on_set_title = js_cb_set_title;
    host.on_get_url = js_cb_get_url;
    host.on_navigate = js_cb_navigate;
    host.on_elem_get = js_cb_elem_get;
    host.on_elem_set = js_cb_elem_set;
    host.on_viewport = js_cb_viewport;
    host.on_scroll_to = js_cb_scroll_to;
    host.on_history_nav = js_cb_history_nav;
    host.on_repaint = js_cb_repaint;
    host.on_busy = js_cb_busy;
    host.on_http_request = js_cb_http_request;
    host.on_dom_query = js_cb_dom_query;
    host.on_dom_create = js_cb_dom_create;
    host.on_dom_remove = js_cb_dom_remove;
    host.on_elem_attr = js_cb_elem_attr;
    host.on_canvas_get = js_cb_canvas_get;
    host.on_dom = js_cb_dom;
    host.on_net = js_cb_net;
    host.on_canvas_draw = js_cb_canvas_draw;
    host.on_module = js_cb_module;
    host.on_media_cmd = js_cb_media_cmd;
    host.on_storage = js_cb_storage;
    host.on_cookie = js_cb_cookie;
    t->js = js_create(&host);
    t->video = wv_create();
    t->histPos = -1;
    s_copy(t->title, "New Tab", sizeof(t->title));
    return t;
}

static void wt_destroy_portal(struct WEBTOON_PORTAL_TAG* wt);
static void wt_free_cuts(struct WEBTOON_PORTAL_TAG* wt);

static void tab_destroy(TAB_STATE* t)
{
    if (!t) return;
    page_drop(t);
    net_cancel(t, -1);
    store_forget_tab(t);
    if (t->video) wv_destroy(t->video);
    if (t->js) js_destroy(t->js);
    tab_free_images(t);
    if (t->naver) free(t->naver);
    if (t->webtoon) wt_destroy_portal(t->webtoon);
    if (t->modern) free(t->modern);
    if (t->rawBody) free(t->rawBody);
    if (t->lines) free(t->lines);
    if (t->links) free(t->links);
    free(t);
}

#define IMG_TALL_H 284   /* card with a 9:16 picture */

static int yt_is_short(const TAB_STATE* t)
{
    return t && s_istrstr(t->url, "youtube.com/shorts/") != 0;
}

static void video_box_dims(const TAB_STATE* t, int* outBoxW, int* outCvH, int* outBoxH)
{
    if (yt_is_short(t))
    {
        /* Upright video: as high as the page, the controls stay visible */
        int ch = (g_rcView.bottom - g_rcView.top) - 56 - 16;
        if (ch < 240) ch = 240;
        int bw = (ch * 9) / 16 + 8;
        if (bw < 340) bw = 340;                 /* room for the buttons */
        if (bw > g_clientW - 60) bw = g_clientW - 60;
        if (outBoxW) *outBoxW = bw;
        if (outCvH)  *outCvH  = ch;
        if (outBoxH) *outBoxH = ch + 56;
        return;
    }
    int availW = g_clientW - 44;
    int availH = g_clientH - 120;
    /* Allow up to 1280x720 exact 1:1 native HD canvas when browser window is maximized */
    int boxW = availW - 24;
    if (boxW > 1288) boxW = 1288;
    if (boxW < 460) boxW = 460;
    int maxCvH = availH - 108;
    if (maxCvH < 200) maxCvH = 200;
    if (maxCvH > 720) maxCvH = 720;
    int cvH = ((boxW - 8) * 9) / 16;
    if (cvH > maxCvH)
    {
        cvH = maxCvH;
        boxW = (cvH * 16) / 9 + 8;
        if (boxW > availW - 16) boxW = availW - 16;
        if (boxW < 460) boxW = 460;
    }
    if (cvH < 200) cvH = 200;
    int boxH = cvH + 56;
    if (outBoxW) *outBoxW = boxW;
    if (outCvH)  *outCvH  = cvH;
    if (outBoxH) *outBoxH = boxH;
}

static void doc_compute_layout(TAB_STATE* t)
{
    int y = 10;
    for (int i = 0; i < t->lineCount; i++)
    {
        DOC_LINE* ln = &t->lines[i];
        if (ln->jsHidden)
        {
            ln->yPos = y;
            ln->height = 0;
            continue;
        }
        /* Collapse lines belonging to a closed <details> block (keep its <summary> visible!) */
        if (ln->detailsIdx >= 0 && ln->detailsIdx < MAX_DETAILS &&
            !ln->isDetailsHdr && !t->detailsOpen[ln->detailsIdx])
        {
            ln->yPos = y;
            ln->height = 0;
            continue;
        }
        ln->yPos = y;
        int h = 23;
        if (ln->kind == LK_H1) h = 34;
        else if (ln->kind == LK_H2) h = 29;
        else if (ln->kind == LK_H3 || ln->kind == LK_H4) h = 25;
        else if (ln->kind == LK_H5 || ln->kind == LK_H6) h = 21;
        else if (ln->kind == LK_HR) h = 14;
        else if (ln->kind == LK_SPACER) h = 9;
        else if (ln->kind == LK_VIDEO) { int bh = 320; video_box_dims(t, 0, 0, &bh); h = bh + 10; }
        else if (ln->kind == LK_AUDIO) { h = 44; }
        else if (ln->kind == LK_IFRAME) { h = 68; }
        else if (ln->kind == LK_CANVAS)
        {
            if (ln->canvasIdx >= 0 && ln->canvasIdx < t->canvasCount && t->canvases[ln->canvasIdx].cv)
            {
                int ch = t->canvases[ln->canvasIdx].cv->h;
                if (ch > 460) ch = 460;
                if (ch < 40) ch = 40;
                h = ch + 18;
            }
            else h = 60;
        }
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
        else if (ln->kind == LK_IMG_ROW) h = ln->rowTall ? IMG_TALL_H + 8 : 194;
        else if (ln->kind == LK_IMAGE)
        {
            if (ln->imgIdx >= 0 && ln->imgIdx < t->imageCount && t->images[ln->imgIdx].bgra)
            {
                int maxW = t->images[ln->imgIdx].fullView ? 820 : 780;
                int maxH = t->images[ln->imgIdx].fullView ? 430 : 260;
                int ih = t->images[ln->imgIdx].reqH > 0 ? t->images[ln->imgIdx].reqH : t->images[ln->imgIdx].h;
                int iw = t->images[ln->imgIdx].reqW > 0 ? t->images[ln->imgIdx].reqW : t->images[ln->imgIdx].w;
                if (iw > maxW) { ih = (ih * maxW) / iw; iw = maxW; }
                if (ih > maxH) { iw = (iw * maxH) / ih; ih = maxH; }
                if (ih < 20) ih = 20;
                h = ih + 26;
            }
            else h = 32;
        }
        ln->height = h;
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
    ln->canvasIdx = -1;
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

static void naver_lb_u8(LINE_BLD* lb, const char* u8, BYTE flags, DWORD fg, BYTE hasBg, DWORD bg, short linkIdx);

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

static void lb_flush_ex(TAB_STATE* t, LINE_BLD* lb, BYTE kind, BYTE indent, BYTE align,
                        BYTE blkBg, DWORD blkBgCol, BYTE hasBorder, DWORD borderCol,
                        short detIdx, BYTE isDetHdr, int inPre,
                        const char* elemId, const char* tagName, const char* className, const char* onclick)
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
            ln->hasBorder = hasBorder;
            ln->borderColor = borderCol;
            if (elemId && elemId[0]) s_copy(ln->elemId, elemId, sizeof(ln->elemId));
            if (tagName && tagName[0]) s_copy(ln->tagName, tagName, sizeof(ln->tagName));
            if (className && className[0]) s_copy(ln->className, className, sizeof(ln->className));
            if (onclick && onclick[0]) s_copy(ln->onclick, onclick, sizeof(ln->onclick));
        }
    }
    lb->len = 0; lb->buf[0] = '\0'; lb->spanCount = 0;
}

static void lb_flush_id(TAB_STATE* t, LINE_BLD* lb, BYTE kind, BYTE indent, BYTE align,
                        BYTE blkBg, DWORD blkBgCol, short detIdx, BYTE isDetHdr, int inPre, const char* elemId)
{
    lb_flush_ex(t, lb, kind, indent, align, blkBg, blkBgCol, 0, 0, detIdx, isDetHdr, inPre, elemId, "", "", "");
}

static void doc_emit_written_html(TAB_STATE* t, const char* frag, DWORD flen, short detIdx)
{
    LINE_BLD flb;
    memset(&flb, 0, sizeof(flb));
    BYTE fkind = LK_TEXT, fflags = SF_BOLD;
    DWORD ffg = RGB_W32(22, 163, 74);
    char fid[32], fcls[48], ftag[16];
    fid[0] = fcls[0] = ftag[0] = '\0';
    DWORD p = 0;
    while (p < flen && t->lineCount < MAX_LINES)
    {
        if (frag[p] == '<')
        {
            DWORD ts = p + 1, te = ts;
            while (te < flen && frag[te] != '>' && (te - ts) < 250) te++;
            if (te < flen && frag[te] == '>')
            {
                char tbuf[256];
                DWORD tl = te - ts;
                memcpy(tbuf, frag + ts, tl); tbuf[tl] = '\0';
                p = te + 1;
                char tn[16]; int ti = 0; const char* q = tbuf;
                while (*q == ' ') q++;
                if (*q == '/') { tn[ti++] = '/'; q++; }
                while (*q && !s_isspace(*q) && *q != '/' && ti < 14) tn[ti++] = (char)s_tolower((unsigned char)*q++);
                tn[ti] = '\0';

                if (strcmp(tn, "br") == 0) { lb_flush_ex(t, &flb, fkind, 1, 0, 0, 0, 0, 0, detIdx, 0, 0, fid, ftag, fcls, ""); }
                else if (strcmp(tn, "hr") == 0) { lb_flush_ex(t, &flb, fkind, 1, 0, 0, 0, 0, 0, detIdx, 0, 0, fid, ftag, fcls, ""); doc_new_line(t, LK_HR, 0, 0, 0, 0, detIdx, 0); }
                else if (strcmp(tn, "p") == 0 || strcmp(tn, "div") == 0 || strcmp(tn, "li") == 0 || (tn[0] == 'h' && tn[1] >= '1' && tn[1] <= '6' && !tn[2]))
                {
                    lb_flush_ex(t, &flb, fkind, 1, 0, 0, 0, 0, 0, detIdx, 0, 0, fid, ftag, fcls, "");
                    extract_attr(tbuf, "id", fid, sizeof(fid));
                    extract_attr(tbuf, "class", fcls, sizeof(fcls));
                    s_copy(ftag, tn, sizeof(ftag));
                    fkind = (tn[0] == 'h') ? (BYTE)(LK_H1 + (tn[1] - '1')) : LK_QUOTE;
                }
                else if (strcmp(tn, "/p") == 0 || strcmp(tn, "/div") == 0 || strcmp(tn, "/li") == 0 || (tn[0] == '/' && tn[1] == 'h'))
                {
                    lb_flush_ex(t, &flb, fkind, 1, 0, 0, 0, 0, 0, detIdx, 0, 0, fid, ftag, fcls, "");
                    fid[0] = fcls[0] = ftag[0] = '\0'; fkind = LK_QUOTE;
                }
                else if (strcmp(tn, "b") == 0 || strcmp(tn, "strong") == 0) fflags |= SF_BOLD;
                else if (strcmp(tn, "/b") == 0 || strcmp(tn, "/strong") == 0) fflags &= ~SF_BOLD;
                else if (strcmp(tn, "i") == 0 || strcmp(tn, "em") == 0) fflags |= SF_ITALIC;
                else if (strcmp(tn, "/i") == 0 || strcmp(tn, "/em") == 0) fflags &= ~SF_ITALIC;
                else if (strcmp(tn, "code") == 0) fflags |= SF_CODE;
                else if (strcmp(tn, "/code") == 0) fflags &= ~SF_CODE;
                else if (strcmp(tn, "canvas") == 0 && t->canvasCount < MAX_CANVASES)
                {
                    lb_flush_ex(t, &flb, fkind, 1, 0, 0, 0, 0, 0, detIdx, 0, 0, fid, ftag, fcls, "");
                    char cid[32], cws[16], chs[16];
                    extract_attr(tbuf, "id", cid, sizeof(cid));
                    extract_attr(tbuf, "width", cws, sizeof(cws));
                    extract_attr(tbuf, "height", chs, sizeof(chs));
                    int cw = cws[0] ? atoi(cws) : 300, ch = chs[0] ? atoi(chs) : 150;
                    if (cw < 16) cw = 16; if (cw > 900) cw = 900;
                    if (ch < 16) ch = 16; if (ch > 500) ch = 500;
                    int ci = t->canvasCount++;
                    memset(&t->canvases[ci], 0, sizeof(DOC_CANVAS));
                    s_copy(t->canvases[ci].id, cid[0] ? cid : "canvas", 32);
                    t->canvases[ci].w = cw; t->canvases[ci].h = ch;
                    t->canvases[ci].cv = web_canvas_create(cw, ch);
                    t->canvases[ci].lineIdx = (short)t->lineCount;
                    DOC_LINE* cln = doc_new_line(t, LK_CANVAS, 1, 0, 0, 0, detIdx, 0);
                    if (cln) { cln->canvasIdx = (short)ci; s_copy(cln->elemId, t->canvases[ci].id, 32); s_copy(cln->tagName, "canvas", 16); }
                }
                continue;
            }
        }
        BYTE ch = (BYTE)frag[p];
        if (ch >= 0x80)
        {
            char mb[4]; int cons = 0;
            int ml = jg_utf8_step_to_euckr(frag + p, flen - p, mb, sizeof(mb), &cons);
            p += (DWORD)(cons > 0 ? cons : 1);
            for (int k = 0; k < ml; k++) lb_append_char(&flb, mb[k], fflags | SF_HAS_FG, ffg, 0, 0, -1);
            continue;
        }
        p++;
        if (ch == '\r' || ch == '\n') continue;
        if (ch >= 0x20 && ch < 0x7F)
        {
            lb_append_char(&flb, (char)ch, fflags | SF_HAS_FG, ffg, 0, 0, -1);
            if (flb.len >= 94) lb_flush_ex(t, &flb, fkind, 1, 0, 0, 0, 0, 0, detIdx, 0, 0, fid, ftag, fcls, "");
        }
    }
    lb_flush_ex(t, &flb, fkind, 1, 0, 0, 0, 0, 0, detIdx, 0, 0, fid, ftag, fcls, "");
}

static void load_video_source_for_tab(TAB_STATE* t, const char* rawSrc, const char* title)
{
    if (!t || !t->video || !rawSrc || !rawSrc[0]) return;
    DWORD now = GetTickCount();
    if (s_ieq(rawSrc, "about:demo.mp4") || s_ieq(rawSrc, "about:sample.mp4"))
    {
        wv_open_demo(t->video, title && title[0] ? title : "HTML5 <video> Demo", now);
        return;
    }
    char absUrl[MAX_URL];
    resolve_rel_url(t->url, rawSrc, absUrl, sizeof(absUrl));
    if (s_istarts(absUrl, "file://"))
    {
        const char* path = absUrl + 7;
        HANDLE h = CreateFileA(path, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
        if (h != INVALID_HANDLE_VALUE)
        {
            DWORD sz = GetFileSize(h, 0);
            if (sz > 0 && sz <= HTTP_MAX_BODY)
            {
                BYTE* buf = (BYTE*)malloc(sz);
                DWORD rd = 0;
                if (buf && ReadFile(h, buf, sz, &rd, 0) && rd > 0)
                    wv_open_mp4(t->video, buf, rd, title && title[0] ? title : path, now);
                if (buf) free(buf);
            }
            CloseHandle(h);
        }
    }
    else if (s_istarts(absUrl, "http://") || s_istarts(absUrl, "https://"))
    {
        HTTP_RESP* r = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
        if (r)
        {
            if (http_fetch(absUrl, 0, r, 9000) && r->body && r->bodyLen > 32)
                wv_open_mp4(t->video, r->body, r->bodyLen, title && title[0] ? title : absUrl, now);
            if (r->body) free(r->body);
            free(r);
        }
    }
}

static void parse_html_document(TAB_STATE* t, const char* html, DWORD len, char* outMetaRefresh, int mrCap)
{
    if (outMetaRefresh && mrCap > 0) outMetaRefresh[0] = '\0';
    t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
    tab_free_images(t);
    if (t->video) wv_close(t->video);
    /* The page keeps its running scripts when only the line view is made again */
    if (t->js && !(t->page && t->pageRan)) js_reset(t->js);
    t->jsAlertMsg[0] = '\0';
    t->jsDocWrite[0] = '\0';
    t->jsPendingNav[0] = '\0';
    t->scriptCount = 0;
    t->extScriptCount = 0;
    t->audioActive = 0; t->audioPlaying = 0; t->audioPosMs = 0; t->audioDurMs = 0;
    t->audioSrc[0] = '\0'; t->audioTitle[0] = '\0'; t->audioId[0] = '\0';
    t->nextDynId = 0;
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

    int inScript = 0, inStyle = 0, inSvg = 0, inTitle = 0, inPre = 0, inQuote = 0, inAside = 0, inHeader = 0, inNav = 0, inFooter = 0;
    int inNoscript = 0, scriptSkipEval = 0, ogImageAdded = 0;
    int hiddenDepth = 0;
    DWORD scriptStartPos = 0, svgStartPos = 0;
    int scriptIsExt = 0;
    int inButton = 0, curBtnIdx = -1;
    char btnBuf[48]; int btnLen = 0;
    int inVideo = 0, videoLoaded = 0, inAudio = 0, audioLoaded = 0;
    char curVideoTitle[64]; curVideoTitle[0] = '\0';
    char curAudioTitle[64]; curAudioTitle[0] = '\0';
    char curSvgTitle[64]; curSvgTitle[0] = '\0';
    char curElemId[32]; curElemId[0] = '\0';
    char curElemTag[16]; curElemTag[0] = '\0';
    char curElemCls[48]; curElemCls[0] = '\0';
    char curElemOnclk[160]; curElemOnclk[0] = '\0';
    char curLinkAria[64]; curLinkAria[0] = '\0';
    int curLinkChars = 0;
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
    BYTE blkHasBg = 0, blkHasBorder = 0; DWORD blkBg = 0, blkBorderCol = 0;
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
    #define DO_FLUSH() lb_flush_ex(t, &lb, ACTIVE_KIND(), ACTIVE_INDENT(), curAlign, blkHasBg, blkBg, blkHasBorder, blkBorderCol, curDetailsIdx, (BYTE)inSummary, inPre, curElemId, curElemTag, curElemCls, curElemOnclk)
    #define DO_FLUSH_TR() do { \
        if (trRowLen > 0) { \
            trRowBuf[trRowLen] = '\0'; \
            doc_add_simple(t, trRowBuf, trIsHdr ? LK_TABLE_HDR : LK_TABLE_ROW, 1, 0, \
                           trIsHdr ? SF_BOLD : 0, 0, 0, 0, 0, trLinkIdx, curDetailsIdx, 0); \
            trRowLen = 0; trColCount = 0; trIsHdr = 0; trLinkIdx = -1; \
        } \
    } while (0)

    DWORD i = 0;
    /* Smart Reader Mode: jump past noisy header/sidebar chrome straight to <article>/<main>/#dic_area/#mw-content-text */
    if (g_readerMode || s_istrstr(t->url, "n.news.naver.com/") || s_istrstr(t->url, ".wikipedia.org/wiki/"))
    {
        static const char* kArticleMarkers[5] = {
            "id=\"dic_area\"", "id=\"newsct_article\"", "id=\"mw-content-text\"", "<article", "<main"
        };
        /* First grab <title> quickly before jumping */
        const char* tOpen = s_istrstr(html, "<title>");
        if (tOpen)
        {
            const char* tClose = s_istrstr(tOpen + 7, "</title>");
            if (tClose && tClose > tOpen + 7)
                strip_html_to_ascii(tOpen + 7, (DWORD)(tClose - (tOpen + 7)), t->title, MAX_TITLE);
        }
        for (int m = 0; m < 5; m++)
        {
            const char* hit = s_istrstr(html, kArticleMarkers[m]);
            if (hit && (DWORD)(hit - html) < len - 64)
            {
                const char* backLt = hit;
                while (backLt > html && *backLt != '<') backLt--;
                i = (DWORD)(backLt - html);
                break;
            }
        }
    }
    while (i < len && t->lineCount < MAX_LINES)
    {
        BYTE uc = (BYTE)html[i];

        if (uc == '<')
        {
            if (inScript)
            {
                if (i + 8 < len && html[i + 1] == '/' && s_istarts(html + i + 2, "script") &&
                    (html[i + 8] == '>' || s_isspace(html[i + 8])))
                {
                    DWORD closeStart = i;
                    DWORD ce = i + 8;
                    while (ce < len && html[ce] != '>') ce++;
                    if (!scriptIsExt && !scriptSkipEval && t->js && !t->page && closeStart > scriptStartPos)
                    {
                        DWORD slen = closeStart - scriptStartPos;
                        if (slen < 131072)
                        {
                            t->scriptCount++;
                            t->jsDocWrite[0] = '\0';
                            js_eval(t->js, html + scriptStartPos, (int)slen, 0, 0);
                            if (t->jsDocWrite[0])
                            {
                                doc_emit_written_html(t, t->jsDocWrite, (DWORD)strlen(t->jsDocWrite), curDetailsIdx);
                                t->jsDocWrite[0] = '\0';
                            }
                        }
                    }
                    inScript = 0; scriptIsExt = 0; scriptSkipEval = 0;
                    i = (ce < len) ? (ce + 1) : len;
                    continue;
                }
                i++;
                continue;
            }
            if (inStyle)
            {
                if (i + 7 < len && html[i + 1] == '/' && s_istarts(html + i + 2, "style") &&
                    (html[i + 7] == '>' || s_isspace(html[i + 7])))
                {
                    DWORD ce = i + 7;
                    while (ce < len && html[ce] != '>') ce++;
                    inStyle = 0;
                    i = (ce < len) ? (ce + 1) : len;
                    continue;
                }
                i++;
                continue;
            }
            if (i + 3 < len && html[i + 1] == '!' && html[i + 2] == '-' && html[i + 3] == '-')
            {
                i += 4;
                while (i + 2 < len && !(html[i] == '-' && html[i + 1] == '-' && html[i + 2] == '>')) i++;
                if (i + 2 < len) i += 3;
                continue;
            }
            DWORD tStart = i + 1, tEnd = tStart;
            while (tEnd < len && html[tEnd] != '>' && (tEnd - tStart) < 1020) tEnd++;
            if (tEnd < len && html[tEnd] == '>')
            {
                char tag[1024];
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

                if (strcmp(tname, "script") == 0)
                {
                    DO_FLUSH();
                    inScript = 1;
                    char ssrc[MAX_URL], stype[64];
                    stype[0] = '\0';
                    extract_attr(tag, "type", stype, sizeof(stype));
                    scriptSkipEval = (stype[0] && !s_istrstr(stype, "javascript") && !s_istrstr(stype, "ecmascript"));
                    if (extract_attr(tag, "src", ssrc, sizeof(ssrc)) && ssrc[0])
                    {
                        scriptIsExt = 1;
                        if (!scriptSkipEval && t->js && !t->page && t->extScriptCount < 8)
                        {
                            t->extScriptCount++;
                            char absJs[MAX_URL];
                            resolve_rel_url(t->url, ssrc, absJs, sizeof(absJs));
                            if (s_istarts(absJs, "file://"))
                            {
                                HANDLE fh = CreateFileA(absJs + 7, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
                                if (fh != INVALID_HANDLE_VALUE)
                                {
                                    DWORD fz = GetFileSize(fh, 0);
                                    if (fz > 0 && fz <= 131072)
                                    {
                                        char* jbuf = (char*)malloc(fz + 1);
                                        DWORD rd = 0;
                                        if (jbuf && ReadFile(fh, jbuf, fz, &rd, 0) && rd > 0)
                                        {
                                            jbuf[rd] = '\0'; t->scriptCount++; t->jsDocWrite[0] = '\0';
                                            js_eval(t->js, jbuf, (int)rd, 0, 0);
                                            if (t->jsDocWrite[0]) { doc_emit_written_html(t, t->jsDocWrite, (DWORD)strlen(t->jsDocWrite), curDetailsIdx); t->jsDocWrite[0] = '\0'; }
                                        }
                                        if (jbuf) free(jbuf);
                                    }
                                    CloseHandle(fh);
                                }
                            }
                            else if (s_istarts(absJs, "http://") || s_istarts(absJs, "https://"))
                            {
                                HTTP_RESP* jr = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
                                if (jr)
                                {
                                    char from[MAX_URL + 700]; req_from(t->url, absJs, 's', "GET", 0, from, sizeof(from));
                                    if (http_fetch_ex(absJs, 0, 0, 0, from, jr, 4500) && jr->body && jr->bodyLen > 0 && jr->bodyLen <= 131072)
                                    {
                                        t->scriptCount++; t->jsDocWrite[0] = '\0';
                                        js_eval(t->js, (const char*)jr->body, (int)jr->bodyLen, 0, 0);
                                        if (t->jsDocWrite[0]) { doc_emit_written_html(t, t->jsDocWrite, (DWORD)strlen(t->jsDocWrite), curDetailsIdx); t->jsDocWrite[0] = '\0'; }
                                    }
                                    if (jr->body) free(jr->body);
                                    free(jr);
                                }
                            }
                        }
                    }
                    else
                    {
                        scriptIsExt = 0;
                        scriptStartPos = i;
                    }
                    continue;
                }
                if (strcmp(tname, "/script") == 0)
                {
                    if (inScript && !scriptIsExt && !scriptSkipEval && t->js && !t->page && tStart > scriptStartPos)
                    {
                        DWORD slen = (tStart - 1) - scriptStartPos;
                        if (slen < 131072)
                        {
                            t->scriptCount++;
                            t->jsDocWrite[0] = '\0';
                            js_eval(t->js, html + scriptStartPos, (int)slen, 0, 0);
                            if (t->jsDocWrite[0])
                            {
                                doc_emit_written_html(t, t->jsDocWrite, (DWORD)strlen(t->jsDocWrite), curDetailsIdx);
                                t->jsDocWrite[0] = '\0';
                            }
                        }
                    }
                    inScript = 0; scriptIsExt = 0; scriptSkipEval = 0;
                    continue;
                }
                if (strcmp(tname, "noscript") == 0 || strcmp(tname, "template") == 0) { inNoscript = 1; continue; }
                if (strcmp(tname, "/noscript") == 0 || strcmp(tname, "/template") == 0) { inNoscript = 0; continue; }
                if (strcmp(tname, "style") == 0)   { inStyle = 1; continue; }
                if (strcmp(tname, "/style") == 0)  { inStyle = 0; continue; }
                if (strcmp(tname, "svg") == 0)
                {
                    DO_FLUSH();
                    if (tLen > 0 && tag[tLen - 1] != '/')
                    {
                        inSvg = 1;
                        svgStartPos = tStart - 1;
                        if (!extract_attr(tag, "aria-label", curSvgTitle, sizeof(curSvgTitle)))
                            extract_attr(tag, "id", curSvgTitle, sizeof(curSvgTitle));
                    }
                    continue;
                }
                if (strcmp(tname, "/svg") == 0)
                {
                    if (inSvg && svgStartPos < i && t->imageCount < MAX_IMAGES)
                    {
                        int sw = 0, sh = 0; unsigned char* sbgra = 0;
                        if (web_svg_render_to_bgra(html + svgStartPos, (int)(i - svgStartPos), g_th.viewBg, &sw, &sh, &sbgra) && sbgra)
                        {
                            int ii = t->imageCount++;
                            memset(&t->images[ii], 0, sizeof(DOC_IMAGE));
                            s_copy(t->images[ii].src, "inline:svg", MAX_URL);
                            s_copy(t->images[ii].alt, curSvgTitle[0] ? curSvgTitle : "Inline SVG", 64);
                            s_copy(t->images[ii].fmt, "SVG", 8);
                            t->images[ii].w = sw; t->images[ii].h = sh;
                            t->images[ii].linkIdx = curLinkIdx;
                            t->images[ii].bgra = sbgra;
                            DOC_LINE* iln = doc_new_line(t, LK_IMAGE, ACTIVE_INDENT(), curAlign, 0, 0, curDetailsIdx, 0);
                            if (iln)
                            {
                                iln->imgIdx = (short)ii;
                                s_copy(iln->tagName, "svg", sizeof(iln->tagName));
                                if (curSvgTitle[0]) s_copy(iln->elemId, curSvgTitle, sizeof(iln->elemId));
                                snprintf(iln->text, MAX_LINE_TEXT, "[SVG %dx%d] %s", sw, sh, t->images[ii].alt);
                            }
                        }
                    }
                    inSvg = 0; curSvgTitle[0] = '\0';
                    continue;
                }
                if (strcmp(tname, "title") == 0)   { inTitle = 1; titleLen = 0; continue; }
                if (strcmp(tname, "/title") == 0)  { inTitle = 0; titleBuf[titleLen] = '\0'; if (titleLen > 0) s_copy(t->title, titleBuf, MAX_TITLE); continue; }
                if (inScript || inStyle || inSvg || inNoscript) continue;

                /* Extract OpenGraph / Twitter lead article image (<meta property="og:image" content="...">) */
                if (strcmp(tname, "meta") == 0 && !ogImageAdded && t->imageCount < MAX_IMAGES)
                {
                    char prop[48], mcnt[MAX_URL];
                    if ((extract_attr(tag, "property", prop, sizeof(prop)) || extract_attr(tag, "name", prop, sizeof(prop))) &&
                        (s_ieq(prop, "og:image") || s_ieq(prop, "twitter:image")) &&
                        extract_attr(tag, "content", mcnt, sizeof(mcnt)) && s_istarts(mcnt, "http"))
                    {
                        ogImageAdded = 1;
                        int ii = t->imageCount++;
                        memset(&t->images[ii], 0, sizeof(DOC_IMAGE));
                        s_copy(t->images[ii].src, mcnt, MAX_URL);
                        s_copy(t->images[ii].alt, "Article Featured Photo", 64);
                        t->images[ii].linkIdx = -1;
                        load_inline_image(t, ii);
                        if (t->images[ii].bgra && t->images[ii].w >= 120)
                        {
                            DOC_LINE* iln = doc_new_line(t, LK_IMAGE, 0, 1, 0, 0, -1, 0);
                            if (iln) { iln->imgIdx = (short)ii; s_copy(iln->text, "[Featured Photo]", MAX_LINE_TEXT); }
                        }
                        continue;
                    }
                }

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
                         strcmp(tname, "article") == 0 || strcmp(tname, "main") == 0 || strcmp(tname, "figure") == 0 ||
                         strcmp(tname, "fieldset") == 0)
                {
                    DO_FLUSH();
                    extract_attr(tag, "id", curElemId, sizeof(curElemId));
                    extract_attr(tag, "class", curElemCls, sizeof(curElemCls));
                    extract_attr(tag, "onclick", curElemOnclk, sizeof(curElemOnclk));
                    s_copy(curElemTag, tname, sizeof(curElemTag));
                    curAlign = cs.align;
                    blkHasBg = cs.hasBg; blkBg = cs.bg;
                    blkHasBorder = cs.hasBorder; blkBorderCol = cs.borderCol;
                    if (cs.hasFg) { spanHasFg = 1; spanFg = cs.fg; }
                    if (cs.bold) boldD++;
                    if (cs.italic) italD++;
                    /* Render CSS background:url(...) logo images (e.g. Google Images imghp hplogo!) */
                    char styBuf[384];
                    if (t->imageCount < MAX_IMAGES && extract_attr(tag, "style", styBuf, sizeof(styBuf)))
                    {
                        const char* up = s_istrstr(styBuf, "url(");
                        if (up)
                        {
                            up += 4;
                            while (*up == ' ' || *up == '"' || *up == '\'') up++;
                            char bgUrl[MAX_URL]; int bi = 0;
                            while (*up && *up != ')' && *up != '"' && *up != '\'' && bi < MAX_URL - 1) bgUrl[bi++] = *up++;
                            bgUrl[bi] = '\0';
                            if (bgUrl[0] && (s_istrstr(bgUrl, ".png") || s_istrstr(bgUrl, ".jpg") ||
                                             s_istrstr(bgUrl, ".jpeg") || s_istrstr(bgUrl, ".gif")))
                            {
                                char titleA[64];
                                extract_attr(tag, "title", titleA, sizeof(titleA));
                                int ii = t->imageCount++;
                                memset(&t->images[ii], 0, sizeof(DOC_IMAGE));
                                resolve_rel_url(t->url, bgUrl, t->images[ii].src, MAX_URL);
                                s_copy(t->images[ii].alt, titleA[0] ? titleA : "Logo", 64);
                                t->images[ii].linkIdx = curLinkIdx;
                                load_inline_image(t, ii);
                                DOC_LINE* iln = doc_new_line(t, LK_IMAGE, ACTIVE_INDENT(), 1, 0, 0, curDetailsIdx, 0);
                                if (iln) { iln->imgIdx = (short)ii; snprintf(iln->text, MAX_LINE_TEXT, "[IMG] %s", t->images[ii].alt); }
                            }
                        }
                    }
                }
                else if (strcmp(tname, "/p") == 0 || strcmp(tname, "/div") == 0 || strcmp(tname, "/section") == 0 ||
                         strcmp(tname, "/article") == 0 || strcmp(tname, "/main") == 0 || strcmp(tname, "/figure") == 0 ||
                         strcmp(tname, "/fieldset") == 0)
                {
                    DO_FLUSH();
                    curElemId[0] = '\0'; curElemTag[0] = '\0'; curElemCls[0] = '\0'; curElemOnclk[0] = '\0';
                    curAlign = 0; blkHasBg = 0; blkHasBorder = 0; spanHasFg = 0;
                    if (strcmp(tname, "/p") == 0 || strcmp(tname, "/article") == 0 || strcmp(tname, "/fieldset") == 0)
                        doc_new_line(t, LK_SPACER, 0, 0, 0, 0, curDetailsIdx, 0);
                }
                else if (strcmp(tname, "legend") == 0) { DO_FLUSH(); boldD++; spanHasFg = 1; spanFg = g_th.accent; }
                else if (strcmp(tname, "/legend") == 0) { DO_FLUSH(); if (boldD > 0) boldD--; spanHasFg = 0; }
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
                    extract_attr(tag, "id", curElemId, sizeof(curElemId));
                    extract_attr(tag, "class", curElemCls, sizeof(curElemCls));
                    extract_attr(tag, "onclick", curElemOnclk, sizeof(curElemOnclk));
                    s_copy(curElemTag, tname, sizeof(curElemTag));
                    curKind = (BYTE)(LK_H1 + (tname[1] - '1'));
                    boldD++;
                    curAlign = cs.align;
                    if (cs.hasFg) { spanHasFg = 1; spanFg = cs.fg; }
                }
                else if (tname[0] == '/' && tname[1] == 'h' && tname[2] >= '1' && tname[2] <= '6' && tname[3] == '\0')
                {
                    DO_FLUSH();
                    curElemId[0] = '\0'; curElemTag[0] = '\0'; curElemCls[0] = '\0'; curElemOnclk[0] = '\0';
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
                else if (strcmp(tname, "span") == 0 || strcmp(tname, "font") == 0 || strcmp(tname, "small") == 0 ||
                         strcmp(tname, "output") == 0 || strcmp(tname, "time") == 0 || strcmp(tname, "label") == 0 ||
                         strcmp(tname, "abbr") == 0 || strcmp(tname, "sub") == 0 || strcmp(tname, "sup") == 0)
                {
                    if (!curElemId[0]) extract_attr(tag, "id", curElemId, sizeof(curElemId));
                    if (!curElemCls[0]) extract_attr(tag, "class", curElemCls, sizeof(curElemCls));
                    if (cs.hasFg) { spanHasFg = 1; spanFg = cs.fg; }
                    if (cs.hasBg) { spanHasBg = 1; spanBg = cs.bg; }
                    if (cs.bold) boldD++;
                    if (cs.italic) italD++;
                    if (cs.underline) underD++;
                    if (cs.strike) strikeD++;
                }
                else if (strcmp(tname, "/span") == 0 || strcmp(tname, "/font") == 0 || strcmp(tname, "/small") == 0 ||
                         strcmp(tname, "/output") == 0 || strcmp(tname, "/time") == 0 || strcmp(tname, "/label") == 0 ||
                         strcmp(tname, "/abbr") == 0 || strcmp(tname, "/sub") == 0 || strcmp(tname, "/sup") == 0)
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
                        char absHref[MAX_URL];
                        resolve_rel_url(t->url, rawHref, absHref, sizeof(absHref));
                        unwrap_redirect_url(absHref, t->links[curLinkIdx].href, MAX_URL);
                        if (inTr && trLinkIdx < 0) trLinkIdx = curLinkIdx;
                        curLinkChars = 0;
                        if (!extract_attr(tag, "aria-label", curLinkAria, sizeof(curLinkAria)))
                            extract_attr(tag, "title", curLinkAria, sizeof(curLinkAria));
                    }
                }
                else if (strcmp(tname, "/a") == 0)
                {
                    if (curLinkIdx >= 0 && curLinkChars == 0 && curLinkAria[0])
                    {
                        if (lb.len > 0 && lb.buf[lb.len - 1] != ' ')
                            lb_append_char(&lb, ' ', ACTIVE_SFLAGS(), spanFg, spanHasBg, spanBg, -1);
                        for (int k = 0; curLinkAria[k]; k++)
                            if ((unsigned char)curLinkAria[k] >= 0x20 && (unsigned char)curLinkAria[k] < 0x7F)
                                lb_append_char(&lb, curLinkAria[k], ACTIVE_SFLAGS(), spanFg, spanHasBg, spanBg, curLinkIdx);
                    }
                    curLinkIdx = -1; curLinkAria[0] = '\0'; curLinkChars = 0;
                }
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
                    char itype[24], iname[48], ival[128], iph[48], ititle[48], ichk[8], iid[32], icls[48];
                    char ionclk[160], ionchg[160], imin[16], imax[16], istep[16], idis[8], iro[8];
                    extract_attr(tag, "type", itype, sizeof(itype));
                    extract_attr(tag, "name", iname, sizeof(iname));
                    extract_attr(tag, "value", ival, sizeof(ival));
                    extract_attr(tag, "placeholder", iph, sizeof(iph));
                    extract_attr(tag, "title", ititle, sizeof(ititle));
                    extract_attr(tag, "id", iid, sizeof(iid));
                    extract_attr(tag, "class", icls, sizeof(icls));
                    extract_attr(tag, "onclick", ionclk, sizeof(ionclk));
                    extract_attr(tag, "onchange", ionchg, sizeof(ionchg));
                    extract_attr(tag, "min", imin, sizeof(imin));
                    extract_attr(tag, "max", imax, sizeof(imax));
                    extract_attr(tag, "step", istep, sizeof(istep));
                    int isDis = extract_attr(tag, "disabled", idis, sizeof(idis));
                    int isRo  = extract_attr(tag, "readonly", iro, sizeof(iro));
                    int isChk = extract_attr(tag, "checked", ichk, sizeof(ichk));
                    if (s_ieq(itype, "hidden"))
                    {
                        if (iname[0] && ival[0])
                        {
                            int fi = t->formCount++;
                            DOC_FORM* fm = &t->forms[fi];
                            memset(fm, 0, sizeof(DOC_FORM));
                            fm->kind = FC_HIDDEN;
                            fm->formGroup = curFormGroup;
                            fm->isPost = curFormPost;
                            s_copy(fm->id, iid, sizeof(fm->id));
                            s_copy(fm->action, curFormAction, MAX_URL);
                            s_copy(fm->name, iname, 48);
                            s_copy(fm->value, ival, 128);
                        }
                    }
                    else
                    {
                        DO_FLUSH();
                        int fi = t->formCount++;
                        DOC_FORM* fm = &t->forms[fi];
                        memset(fm, 0, sizeof(DOC_FORM));
                        fm->formGroup = curFormGroup;
                        fm->isPost = curFormPost;
                        fm->disabled = (BYTE)isDis;
                        fm->readonly = (BYTE)isRo;
                        s_copy(fm->id, iid, sizeof(fm->id));
                        s_copy(fm->className, icls, sizeof(fm->className));
                        s_copy(fm->onclick, ionclk, sizeof(fm->onclick));
                        s_copy(fm->onchange, ionchg, sizeof(fm->onchange));
                        s_copy(fm->action, curFormAction, MAX_URL);
                        s_copy(fm->name, iname[0] ? iname : "q", 48);
                        s_copy(fm->value, ival, 128);
                        const char* defPh = s_ieq(itype, "date") ? "YYYY-MM-DD" : (s_ieq(itype, "number") ? "0" : (s_ieq(itype, "email") ? "user@example.com" : "Type here..."));
                        s_copy(fm->placeholder, iph[0] ? iph : (ititle[0] ? ititle : defPh), 48);
                        fm->checked = (BYTE)isChk;

                        if (s_ieq(itype, "password")) fm->kind = FC_PASSWORD;
                        else if (s_ieq(itype, "checkbox")) { fm->kind = FC_CHECKBOX; s_copy(fm->label, ival[0] ? ival : fm->name, 48); }
                        else if (s_ieq(itype, "radio"))    { fm->kind = FC_RADIO;    s_copy(fm->label, ival[0] ? ival : fm->name, 48); }
                        else if (s_ieq(itype, "submit"))   { fm->kind = FC_SUBMIT;   s_copy(fm->label, ival[0] ? ival : "Submit", 48); }
                        else if (s_ieq(itype, "reset"))    { fm->kind = FC_RESET;    s_copy(fm->label, ival[0] ? ival : "Reset", 48); }
                        else if (s_ieq(itype, "button"))   { fm->kind = FC_BUTTON;   s_copy(fm->label, ival[0] ? ival : "Button", 48); }
                        else if (s_ieq(itype, "range"))
                        {
                            fm->kind = FC_RANGE;
                            fm->rangeMin = imin[0] ? atoi(imin) : 0;
                            fm->rangeMax = imax[0] ? atoi(imax) : 100;
                            if (fm->rangeMax <= fm->rangeMin) fm->rangeMax = fm->rangeMin + 100;
                            fm->rangeStep = istep[0] ? atoi(istep) : 1;
                            if (fm->rangeStep < 1) fm->rangeStep = 1;
                            if (!fm->value[0]) snprintf(fm->value, sizeof(fm->value), "%d", (fm->rangeMin + fm->rangeMax) / 2);
                        }
                        else if (s_ieq(itype, "color"))
                        {
                            fm->kind = FC_COLOR;
                            if (!fm->value[0]) s_copy(fm->value, "#38bdf8", sizeof(fm->value));
                            if (!parse_css_color(fm->value, &fm->colorVal)) fm->colorVal = RGB_W32(56, 189, 248);
                        }
                        else if (s_ieq(itype, "date") || s_ieq(itype, "time") || s_ieq(itype, "datetime-local"))
                        {
                            fm->kind = FC_DATE;
                            if (!fm->value[0]) s_copy(fm->value, "2026-12-22", sizeof(fm->value));
                        }
                        else if (s_ieq(itype, "number")) { fm->kind = FC_NUMBER; }
                        else fm->kind = FC_TEXT;

                        DOC_LINE* fln = doc_new_line(t, LK_FORM_CTRL, ACTIVE_INDENT(), 0, 0, 0, curDetailsIdx, 0);
                        if (fln) { fln->formIdx = (short)fi; if (iid[0]) s_copy(fln->elemId, iid, 32); s_copy(fln->tagName, "input", 16); if (icls[0]) s_copy(fln->className, icls, 48); }
                    }
                }
                else if (strcmp(tname, "button") == 0 && t->formCount < MAX_FORMS)
                {
                    DO_FLUSH();
                    char btype[16], bid[32], bonclk[160], baria[64];
                    extract_attr(tag, "type", btype, sizeof(btype));
                    extract_attr(tag, "id", bid, sizeof(bid));
                    extract_attr(tag, "onclick", bonclk, sizeof(bonclk));
                    if (!extract_attr(tag, "aria-label", baria, sizeof(baria)))
                        extract_attr(tag, "title", baria, sizeof(baria));
                    int fi = t->formCount++;
                    DOC_FORM* fm = &t->forms[fi];
                    memset(fm, 0, sizeof(DOC_FORM));
                    fm->formGroup = curFormGroup; fm->isPost = curFormPost;
                    s_copy(fm->id, bid, sizeof(fm->id));
                    s_copy(fm->onclick, bonclk, sizeof(fm->onclick));
                    s_copy(fm->action, curFormAction, MAX_URL);
                    if (bonclk[0] || s_ieq(btype, "button")) fm->kind = FC_BUTTON;
                    else fm->kind = s_ieq(btype, "reset") ? FC_RESET : FC_SUBMIT;
                    s_copy(fm->label, baria[0] ? baria : (fm->kind == FC_RESET ? "Reset" : (fm->kind == FC_BUTTON ? "Action" : "Submit")), 48);
                    DOC_LINE* fln = doc_new_line(t, LK_FORM_CTRL, ACTIVE_INDENT(), 0, 0, 0, curDetailsIdx, 0);
                    if (fln) fln->formIdx = (short)fi;
                    inButton = 1; curBtnIdx = fi; btnLen = 0;
                }
                else if (strcmp(tname, "/button") == 0)
                {
                    if (inButton && curBtnIdx >= 0 && btnLen > 0)
                    {
                        while (btnLen > 0 && btnBuf[btnLen - 1] == ' ') btnLen--;
                        if (btnLen > 0)
                        {
                            btnBuf[btnLen] = '\0';
                            s_copy(t->forms[curBtnIdx].label, btnBuf, sizeof(t->forms[curBtnIdx].label));
                        }
                    }
                    inButton = 0; curBtnIdx = -1; btnLen = 0;
                }
                /* HTML5 <canvas> Native 2D Drawing Element */
                else if (strcmp(tname, "canvas") == 0 && t->canvasCount < MAX_CANVASES)
                {
                    DO_FLUSH();
                    char cid[32], ccls[48], cws[16], chs[16], conclk[160];
                    extract_attr(tag, "id", cid, sizeof(cid));
                    extract_attr(tag, "class", ccls, sizeof(ccls));
                    extract_attr(tag, "width", cws, sizeof(cws));
                    extract_attr(tag, "height", chs, sizeof(chs));
                    extract_attr(tag, "onclick", conclk, sizeof(conclk));
                    int cw = cws[0] ? atoi(cws) : 300;
                    int ch = chs[0] ? atoi(chs) : 150;
                    if (cw < 16) cw = 16; if (cw > 960) cw = 960;
                    if (ch < 16) ch = 16; if (ch > 600) ch = 600;
                    int ci = t->canvasCount++;
                    memset(&t->canvases[ci], 0, sizeof(DOC_CANVAS));
                    if (cid[0]) s_copy(t->canvases[ci].id, cid, sizeof(t->canvases[ci].id));
                    else snprintf(t->canvases[ci].id, sizeof(t->canvases[ci].id), "__cv%d", ci);
                    s_copy(t->canvases[ci].className, ccls, sizeof(t->canvases[ci].className));
                    t->canvases[ci].w = cw; t->canvases[ci].h = ch;
                    t->canvases[ci].cv = web_canvas_create(cw, ch);
                    if (t->canvases[ci].cv) web_canvas_clear(t->canvases[ci].cv, 0xFF0F172A);
                    t->canvases[ci].lineIdx = (short)t->lineCount;
                    DOC_LINE* cln = doc_new_line(t, LK_CANVAS, ACTIVE_INDENT(), curAlign, 0, 0, curDetailsIdx, 0);
                    if (cln)
                    {
                        cln->canvasIdx = (short)ci;
                        s_copy(cln->elemId, t->canvases[ci].id, sizeof(cln->elemId));
                        s_copy(cln->className, ccls, sizeof(cln->className));
                        s_copy(cln->tagName, "canvas", sizeof(cln->tagName));
                        s_copy(cln->onclick, conclk, sizeof(cln->onclick));
                    }
                }
                /* HTML5 <audio> Media Widget */
                else if (strcmp(tname, "audio") == 0)
                {
                    DO_FLUSH();
                    inAudio = 1; audioLoaded = 0;
                    t->audioActive = 1;
                    t->audioPosMs = 0;
                    t->audioDurMs = 24000;
                    extract_attr(tag, "id", t->audioId, sizeof(t->audioId));
                    if (!t->audioId[0]) s_copy(t->audioId, "audio0", sizeof(t->audioId));
                    extract_attr(tag, "title", curAudioTitle, sizeof(curAudioTitle));
                    s_copy(t->audioTitle, curAudioTitle[0] ? curAudioTitle : "HTML5 <audio> Stream", sizeof(t->audioTitle));
                    if (extract_attr(tag, "src", t->audioSrc, sizeof(t->audioSrc)) && t->audioSrc[0]) audioLoaded = 1;
                    char ap[8]; if (extract_attr(tag, "autoplay", ap, sizeof(ap))) { t->audioPlaying = 1; t->audioLastTickMs = GetTickCount(); }
                    DOC_LINE* aln = doc_new_line(t, LK_AUDIO, ACTIVE_INDENT(), 0, 0, 0, curDetailsIdx, 0);
                    if (aln) { s_copy(aln->elemId, t->audioId, sizeof(aln->elemId)); s_copy(aln->tagName, "audio", sizeof(aln->tagName)); }
                }
                else if (strcmp(tname, "/audio") == 0) { inAudio = 0; }
                /* HTML5 <iframe> Embedded Card */
                else if (strcmp(tname, "iframe") == 0)
                {
                    DO_FLUSH();
                    char fsrc[MAX_URL], ftit[64], fid[32];
                    extract_attr(tag, "src", fsrc, sizeof(fsrc));
                    extract_attr(tag, "title", ftit, sizeof(ftit));
                    extract_attr(tag, "id", fid, sizeof(fid));
                    short flk = -1;
                    if (fsrc[0] && t->linkCount < MAX_LINKS)
                    {
                        flk = (short)(t->linkCount++);
                        resolve_rel_url(t->url, fsrc, t->links[flk].href, MAX_URL);
                    }
                    DOC_LINE* fln = doc_new_line(t, LK_IFRAME, ACTIVE_INDENT(), 0, 0, 0, curDetailsIdx, 0);
                    if (fln)
                    {
                        if (fid[0]) s_copy(fln->elemId, fid, sizeof(fln->elemId));
                        s_copy(fln->tagName, "iframe", sizeof(fln->tagName));
                        snprintf(fln->text, MAX_LINE_TEXT, "%s (%s)", ftit[0] ? ftit : "Embedded Frame", fsrc[0] ? fsrc : "about:blank");
                        fln->spanCount = 1;
                        fln->spans[0].start = 0;
                        fln->spans[0].len = (BYTE)strlen(fln->text);
                        fln->spans[0].linkIdx = flk;
                    }
                }
                /* HTML5 <video> & <source> In-Browser Video Player */
                else if (strcmp(tname, "video") == 0)
                {
                    DO_FLUSH();
                    inVideo = 1; videoLoaded = 0;
                    char vsrc[MAX_URL];
                    extract_attr(tag, "title", curVideoTitle, sizeof(curVideoTitle));
                    if (extract_attr(tag, "src", vsrc, sizeof(vsrc)) && vsrc[0])
                    {
                        load_video_source_for_tab(t, vsrc, curVideoTitle);
                        videoLoaded = 1;
                    }
                    doc_new_line(t, LK_VIDEO, 0, 1, 0, 0, curDetailsIdx, 0);
                }
                else if (strcmp(tname, "source") == 0)
                {
                    char vsrc[MAX_URL];
                    if (extract_attr(tag, "src", vsrc, sizeof(vsrc)) && vsrc[0])
                    {
                        if (inVideo && !videoLoaded) { load_video_source_for_tab(t, vsrc, curVideoTitle); videoLoaded = 1; }
                        else if (inAudio && !audioLoaded) { s_copy(t->audioSrc, vsrc, sizeof(t->audioSrc)); audioLoaded = 1; }
                    }
                }
                else if (strcmp(tname, "/video") == 0) { inVideo = 0; }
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
                    isrc[0] = ialt[0] = iw[0] = ih[0] = '\0';
                    /* Support modern lazy-loaded images (data-src, data-original, data-lazy-src, srcset) */
                    if (!extract_attr(tag, "data-src", isrc, sizeof(isrc)) || !isrc[0])
                        if (!extract_attr(tag, "data-original", isrc, sizeof(isrc)) || !isrc[0])
                            if (!extract_attr(tag, "data-lazy-src", isrc, sizeof(isrc)) || !isrc[0])
                                extract_attr(tag, "src", isrc, sizeof(isrc));
                    if ((!isrc[0] || s_istarts(isrc, "data:image/gif")) && extract_attr(tag, "srcset", isrc, sizeof(isrc)))
                    {
                        char* spc = strchr(isrc, ' ');
                        char* cma = strchr(isrc, ',');
                        if (spc) *spc = '\0';
                        if (cma && (!spc || cma < spc)) *cma = '\0';
                    }
                    extract_attr(tag, "alt", ialt, sizeof(ialt));
                    extract_attr(tag, "width", iw, sizeof(iw));
                    extract_attr(tag, "height", ih, sizeof(ih));
                    int rw = atoi(iw), rh = atoi(ih);
                    int isTinyPixel = ((rw == 1 && rh == 1) || s_istrstr(isrc, ".svg") != 0);
                    if (!isTinyPixel && t->imageCount < MAX_IMAGES && (isrc[0] || ialt[0]))
                    {
                        int ii = t->imageCount++;
                        memset(&t->images[ii], 0, sizeof(DOC_IMAGE));
                        resolve_rel_url(t->url, isrc, t->images[ii].src, MAX_URL);
                        s_copy(t->images[ii].alt, ialt[0] ? ialt : isrc, 64);
                        t->images[ii].reqW = atoi(iw);
                        t->images[ii].reqH = atoi(ih);
                        if (curLinkIdx >= 0) t->images[ii].linkIdx = curLinkIdx;
                        else if (t->linkCount < MAX_LINKS && (s_istarts(t->images[ii].src, "http://") || s_istarts(t->images[ii].src, "https://")))
                        {
                            short il = (short)(t->linkCount++);
                            char encSrc[MAX_URL]; url_encode(t->images[ii].src, encSrc, sizeof(encSrc));
                            snprintf(t->links[il].href, MAX_URL, "about:imgview?m=%s", encSrc);
                            t->images[ii].linkIdx = il;
                        }
                        else t->images[ii].linkIdx = -1;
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

        if (inScript || inStyle || inSvg || inNoscript || hiddenDepth > 0) { i++; continue; }

        /* Decode UTF-8 (full KS X 1001 Korean Hangul -> EUC-KR) & HTML Entities */
        char outCh = (char)uc;
        char mbBuf[4]; int mbLen = 0;
        if (uc >= 0x80)
        {
            int cons = 0;
            mbLen = jg_utf8_step_to_euckr(html + i, len - i, mbBuf, sizeof(mbBuf), &cons);
            if (cons <= 0) cons = 1;
            i += (DWORD)cons;
            if (mbLen <= 0) continue;
            if (mbLen == 1) { outCh = mbBuf[0]; mbLen = 0; }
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
                if (*q == ';')
                {
                    if (val >= 32 && val < 127) outCh = (char)val;
                    else
                    {
                        unsigned short ek = jg_ucs_to_euckr((unsigned int)val);
                        if (ek) { mbBuf[0] = (char)((ek >> 8) & 0xFF); mbBuf[1] = (char)(ek & 0xFF); mbLen = 2; }
                        else outCh = ' ';
                    }
                    i = (DWORD)(q - html) + 1;
                }
                else i++;
            }
            else i++;
        }
        else i++;

        if (mbLen > 0)
        {
            if (inTitle) { if (titleLen + mbLen < MAX_TITLE - 1) { memcpy(titleBuf + titleLen, mbBuf, (size_t)mbLen); titleLen += mbLen; } continue; }
            if (inButton) { if (btnLen + mbLen < 46) { memcpy(btnBuf + btnLen, mbBuf, (size_t)mbLen); btnLen += mbLen; } continue; }
            if (inOption) { if (optLen + mbLen < 31) { memcpy(optBuf + optLen, mbBuf, (size_t)mbLen); optLen += mbLen; } continue; }
            if (inTextarea && curTaIdx >= 0)
            {
                int vl = (int)strlen(t->forms[curTaIdx].value);
                if (vl + mbLen < 126) { memcpy(t->forms[curTaIdx].value + vl, mbBuf, (size_t)mbLen); t->forms[curTaIdx].value[vl + mbLen] = '\0'; }
                continue;
            }
            if (inTr)
            {
                if (trRowLen + mbLen < MAX_LINE_TEXT - 2) { memcpy(trRowBuf + trRowLen, mbBuf, (size_t)mbLen); trRowLen += mbLen; }
                continue;
            }
            int limit = maxChars - ACTIVE_INDENT();
            if (limit < 44) limit = 44;
            if (lb.len + mbLen > limit) DO_FLUSH();
            for (int k = 0; k < mbLen; k++)
                lb_append_char(&lb, mbBuf[k], ACTIVE_SFLAGS(), spanFg, spanHasBg, spanBg, curLinkIdx);
            if (curLinkIdx >= 0) curLinkChars += mbLen;
            continue;
        }

        if (inTitle) { if ((unsigned char)outCh >= 0x20 && (unsigned char)outCh < 0x7F && titleLen < MAX_TITLE - 1) titleBuf[titleLen++] = outCh; continue; }
        if (inButton)
        {
            if (outCh == '\r' || outCh == '\n' || outCh == '\t') outCh = ' ';
            if (outCh == ' ' && (btnLen == 0 || btnBuf[btnLen - 1] == ' ')) continue;
            if ((unsigned char)outCh >= 0x20 && (unsigned char)outCh < 0x7F && btnLen < 46) btnBuf[btnLen++] = outCh;
            continue;
        }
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
        if (curLinkIdx >= 0) curLinkChars++;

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
    if (t->page) page_run_scripts(t);
    else if (t->js)
    {
        js_dispatch_event(t->js, "__document__", "DOMContentLoaded", 0, 0, 0);
        js_dispatch_event(t->js, "__window__", "load", 0, 0, 0);
        if (t->jsNeedsRepaint) { t->jsNeedsRepaint = 0; doc_compute_layout(t); }
    }
}

/* ============================================================================
 * Built-In Pages (about:home, about:demo, about:bookmarks, about:history, about:headers)
 * ============================================================================ */
/* Verified 32x32 RGBA Shield PNG icon (with transparency) encoded in Base64 */
static const char kDemoPngB64[] =
    "data:image/png;base64,"
    "iVBORw0KGgoAAAANSUhEUgAAACAAAAAgCAYAAABzenr0AAAAgklEQVR42mNgGEqg7f2aE8TgAbOY6g5B"
    "N1DpaNx/YjBVHEKOxfgcQnfLyXYEtSzG5RC6+ZyskCDWclyAolAgxefkOgCvIwbUAaTGOyUOwOqIQe0A"
    "SsGoA0YdMPQdMDLKgdG6YFBUx4OiQTLgTbJB0SgdFM3yQdExGRRds0HTOaUlAACjkvXWUMTlTwAAAABJ"
    "RU5ErkJggg==";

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
    char* html = (char*)malloc(14336);
    if (!html) return;
    int pos = snprintf(html, 14336,
        "<html><head><title>JG Browser Pro v5 - Home</title>"
        "<style>.lead{color:#38bdf8;font-weight:bold;} .yt{color:#f87171;font-weight:bold;}</style></head><body>"
        "<header><h1>JG Mini Web Browser Pro v5.0 (JS + Video + YouTube + HTTPS)</h1>"
        "<p class=\"lead\">Live HTTPS (TLS 1.3/1.2), JavaScript + DOM + Console, MP4 H.264/AAC Video, YouTube &amp; Google Search!</p></header>"
        "<nav><a href=\"https://www.youtube.com/\">YouTube</a> | "
        "<a href=\"about:js\">JS + Video Demo</a> | "
        "<a href=\"https://www.google.com/?hl=en\">Google Web</a> | "
        "<a href=\"https://www.google.com/imghp?hl=en\">Google Images</a> | "
        "<a href=\"about:demo\">HTML5/CSS</a> | <a href=\"about:bookmarks\">Bookmarks</a> | "
        "<a href=\"about:history\">History</a></nav>"
        "<img src=\"about:banner\" alt=\"JG Mini Web Browser Pro v5.0 Banner\">"
        "<hr><h2 class=\"yt\">YouTube Video Search (www.youtube.com)</h2>"
        "<form action=\"https://www.youtube.com/results\" method=\"get\">"
        "<input type=\"text\" name=\"search_query\" placeholder=\"Search YouTube videos (e.g. blender 4k, nature, space, music)...\">"
        "<input type=\"submit\" value=\"YouTube Search\">"
        "</form>"
        "<p>Quick Watch: <a href=\"https://www.youtube.com/watch?v=aqz-KE-bpKQ\">Big Buck Bunny 4K</a> | "
        "<a href=\"https://www.youtube.com/results?search_query=nature+4k\">Nature 4K</a> | "
        "<a href=\"https://www.youtube.com/results?search_query=space+nasa+4k\">NASA Space</a> | "
        "<a href=\"https://www.youtube.com/results?search_query=korea+travel+4k\">Korea 4K</a></p>"
        "<hr><h2>Google Web &amp; Image Search</h2>"
        "<form action=\"https://www.google.com/search\" method=\"get\">"
        "<input type=\"text\" name=\"q\" placeholder=\"Search Google web...\">"
        "<input type=\"submit\" value=\"Google Search\">"
        "</form>"
        "<form action=\"https://www.google.com/search\" method=\"get\">"
        "<input type=\"hidden\" name=\"tbm\" value=\"isch\">"
        "<input type=\"text\" name=\"q\" placeholder=\"Search Google images (cat, sunset, rocket)...\">"
        "<input type=\"submit\" value=\"Search Images\">"
        "</form><hr><h2>Bookmarks (%d)</h2><ul>", g_bookmarkCount);

    for (int i = 0; i < g_bookmarkCount && pos < 12600; i++)
        pos += snprintf(html + pos, 14336 - pos, "<li><a href=\"%s\">%s</a> &mdash; <code>%s</code></li>",
                        g_bookmarks[i].url, g_bookmarks[i].title, g_bookmarks[i].url);

    snprintf(html + pos, 14336 - pos,
        "</ul><footer>Shortcuts: <kbd>Ctrl+T</kbd> New Tab | <kbd>Ctrl+W</kbd> Close | <kbd>Ctrl+L</kbd> URL | "
        "<kbd>Ctrl+J</kbd> JS Console | <kbd>Ctrl+F</kbd> Find | <kbd>Ctrl+U</kbd> Source | <kbd>F5</kbd> Reload</footer></body></html>");

    load_virtual_html(t, "about:home", html, "Ready | v5.0: JavaScript + MP4 Video + YouTube + Google + TLS 1.3");
    free(html);
}

static void load_about_js(TAB_STATE* t)
{
    static const char kJsDemoHtml[] =
        "<html><head><title>QuickJS ES2023 + Live DOM + Canvas 2D Playground</title>"
        "<style>"
        ".hl{color:#38bdf8;font-weight:bold;}"
        ".card{background:#111827;border:1px solid #334155;color:#e2e8f0;}"
        ".badge{color:hsl(152,76%,52%);font-weight:bold;}"
        "</style></head><body>"
        "<header><h1>QuickJS ES2023 + Live DOM + Canvas 2D + HTML5 Playground</h1></header>"
        "<nav><a href=\"about:home\">&larr; Start Page</a> | "
        "<a href=\"about:html5\">HTML5 + SVG + Audio Showcase</a> | "
        "<a href=\"about:demo\">CSS3 &amp; Forms</a> | "
        "<a href=\"https://www.youtube.com/\">Open YouTube</a></nav>"
        "<hr><h2>1. ES2023 Engine, Promise/Fetch, Storage, Crypto &amp; document.write()</h2>"
        "<canvas id=\"animCv\" width=\"480\" height=\"160\"></canvas>"
        "<p>Slider (Canvas Speed/Radius): <input id=\"speedRange\" type=\"range\" min=\"1\" max=\"20\" value=\"6\"> "
        "Color Picker: <input id=\"themeColor\" type=\"color\" value=\"#38bdf8\"></p>"
        "<p id=\"counter\" class=\"hl\">Interactive JS Counter: 0 (click buttons below!)</p>"
        "<button type=\"button\" onclick=\"addCount(1)\">JS: +1 Counter</button>"
        "<button type=\"button\" onclick=\"addCount(10)\">JS: +10 Counter</button>"
        "<button type=\"button\" onclick=\"appendNodeDemo()\">DOM: createElement + appendChild</button>"
        "<button type=\"button\" onclick=\"testFetchApi()\">Async: fetch('about:api/info')</button>"
        "<button type=\"button\" onclick=\"startTimerDemo()\">Timer: setTimeout(800ms)</button>"
        "<button type=\"button\" onclick=\"alert('Hello from JG QuickJS ES2023!')\">JS: alert()</button>"
        "<button type=\"button\" onclick=\"resetCount()\">Reset</button>"
        "<p id=\"timerStatus\">Status: Initializing ES2023 + DOMContentLoaded...</p>"
        "<p id=\"webApiReport\" class=\"badge\">Web APIs: checking...</p>"
        "<div id=\"dynHost\" class=\"card\">Dynamic DOM Container (click createElement above):</div>"
        "<script>"
        "var clicks = parseInt(localStorage.getItem('jg_clicks') || '0', 10);"
        "var fibs = [1, 1];"
        "for (var i = 2; i < 8; i++) fibs.push(fibs[i-1] + fibs[i-2]);"
        "var u = new URL('https://jg-os.local/app?lang=ko&ver=6');"
        "var te = new TextEncoder().encode('JG-JS');"
        "var uuid = crypto.randomUUID();"
        "console.log('QuickJS ES2023 booted! Fib:', fibs.join(', '), 'URL lang=', u.searchParams.get('lang'));"
        "document.write('<p><b>document.write() HTML:</b> Fib(1..8) = <code>' + fibs.join(', ') + '</code> | UTF-8 bytes=' + te.length + ' | UUID=<code>' + uuid.slice(0,18) + '...</code></p>');"
        "function addCount(n) {"
        "  clicks += n;"
        "  localStorage.setItem('jg_clicks', String(clicks));"
        "  var el = document.getElementById('counter');"
        "  el.textContent = 'Interactive JS Counter: ' + clicks + ' (saved in localStorage, sq=' + (clicks*clicks) + ')';"
        "  console.log('clicks=' + clicks);"
        "}"
        "function resetCount() {"
        "  clicks = 0; localStorage.setItem('jg_clicks', '0');"
        "  var el = document.getElementById('counter');"
        "  el.textContent = 'Interactive JS Counter: 0 (reset)'; el.style.color = '#38bdf8';"
        "}"
        "function appendNodeDemo() {"
        "  var p = document.createElement('p');"
        "  p.textContent = 'Live DOM Node #' + (Math.floor(performance.now()) % 1000) + ' via createElement + appendChild!';"
        "  p.style.color = '#a78bfa';"
        "  document.getElementById('dynHost').appendChild(p);"
        "}"
        "function testFetchApi() {"
        "  fetch('about:api/info').then(function(r){ return r.json(); }).then(function(d){"
        "    document.getElementById('webApiReport').textContent = 'fetch() -> ' + d.engine + ' [' + d.features.join(', ') + ']';"
        "    console.log('fetch about:api/info OK:', d.engine);"
        "  });"
        "}"
        "function startTimerDemo() {"
        "  var st = document.getElementById('timerStatus');"
        "  st.textContent = 'Timer armed... waiting 800ms...'; st.style.color = '#facc15';"
        "  setTimeout(function(){ var s = document.getElementById('timerStatus'); s.textContent = 'setTimeout() FIRED via Promise/Timer! t=' + Date.now(); s.style.color = '#4ade80'; }, 800);"
        "}"
        "var frameN = 0;"
        "function drawFrame() {"
        "  frameN++;"
        "  var cv = document.getElementById('animCv');"
        "  if (!cv) return;"
        "  var ctx = cv.getContext('2d');"
        "  var spdEl = document.getElementById('speedRange');"
        "  var colEl = document.getElementById('themeColor');"
        "  var spd = spdEl ? parseInt(spdEl.value || '6', 10) : 6;"
        "  var col = (colEl && colEl.value) ? colEl.value : '#38bdf8';"
        "  var g = ctx.createLinearGradient(0, 0, 480, 160);"
        "  g.addColorStop(0, '#0f172a'); g.addColorStop(1, '#1e293b');"
        "  ctx.fillStyle = g; ctx.fillRect(0, 0, 480, 160);"
        "  ctx.strokeStyle = 'rgba(148,163,184,0.2)'; ctx.lineWidth = 1;"
        "  for (var x = 0; x < 480; x += 32) { ctx.beginPath(); ctx.moveTo(x, 0); ctx.lineTo(x, 160); ctx.stroke(); }"
        "  var cx = 80 + ((frameN * spd) % 320);"
        "  var cy = 80 + Math.sin(frameN * 0.12) * 34;"
        "  ctx.fillStyle = col; ctx.beginPath(); ctx.arc(cx, cy, 24, 0, Math.PI * 2); ctx.fill();"
        "  ctx.strokeStyle = '#facc15'; ctx.lineWidth = 3; ctx.beginPath();"
        "  ctx.moveTo(30, 125); ctx.quadraticCurveTo(240, 20 + Math.cos(frameN*0.1)*25, 450, 125); ctx.stroke();"
        "  ctx.fillStyle = '#f8fafc'; ctx.font = '14px sans-serif';"
        "  ctx.fillText('Canvas 2D Live RAF #' + frameN + ' | color=' + col + ' | spd=' + spd, 14, 22);"
        "  if (frameN < 600) requestAnimationFrame(drawFrame);"
        "}"
        "document.addEventListener('DOMContentLoaded', function(){"
        "  var els = document.querySelectorAll('h2');"
        "  document.getElementById('timerStatus').textContent = 'DOMContentLoaded fired! querySelectorAll(h2)=' + els.length;"
        "  testFetchApi();"
        "  drawFrame();"
        "});"
        "</script>"
        "<hr><h2>2. Embedded HTML5 &lt;video&gt; Player</h2>"
        "<video src=\"about:demo.mp4\" title=\"HTML5 Embedded Video Stream\"></video>"
        "<footer>Shortcuts: Ctrl+J to toggle JS Console REPL | Click slider/color/buttons above!</footer>"
        "</body></html>";

    load_virtual_html(t, "about:js", kJsDemoHtml, "QuickJS ES2023 + Canvas 2D + Live DOM active");
    t->jsConsoleOpen = 1;
}

static void load_about_html5(TAB_STATE* t)
{
    static const char kHtml5Showcase[] =
        "<html><head><title>HTML5 + CSS3 + SVG + Audio + Canvas2D Showcase</title>"
        "<style>"
        "h1 { text-align: center; color: #38bdf8; }"
        ".pill { color: #22c55e; font-weight: bold; border: 1px solid #22c55e; }"
        ".hslbox { background: hsl(222, 47%, 15%); color: rgba(248,250,252,0.95); border: 1px solid #38bdf8; }"
        "p.italicnote { font-style: italic; color: #fbbf24; }"
        "</style></head><body>"
        "<header><h1>HTML5, CSS3, Inline SVG, Canvas 2D &amp; Media Showcase</h1></header>"
        "<nav><a href=\"about:home\">&larr; Start Page</a> | "
        "<a href=\"about:js\">JS ES2023 + RAF Playground</a> | "
        "<a href=\"about:demo\">Classic Demo</a></nav>"
        "<hr>"
        "<h2>1. Inline Vector &lt;svg&gt; Graphics</h2>"
        "<svg width=\"420\" height=\"110\" viewBox=\"0 0 420 110\" aria-label=\"HTML5 Vector Badge\">"
        "<rect x=\"4\" y=\"4\" width=\"412\" height=\"102\" rx=\"12\" fill=\"#0f172a\" stroke=\"#38bdf8\" stroke-width=\"2\"/>"
        "<circle cx=\"56\" cy=\"55\" r=\"34\" fill=\"#2563eb\" stroke=\"#93c5fd\" stroke-width=\"3\"/>"
        "<polygon points=\"56,28 76,72 36,72\" fill=\"#facc15\"/>"
        "<path d=\"M 115 80 Q 175 18 235 76 T 350 42\" fill=\"none\" stroke=\"#34d399\" stroke-width=\"4\"/>"
        "<line x1=\"115\" y1=\"90\" x2=\"390\" y2=\"90\" stroke=\"rgba(255,255,255,0.25)\" stroke-width=\"2\"/>"
        "<text x=\"118\" y=\"34\" fill=\"#f8fafc\" font-size=\"16\">JG OS Inline SVG Vector Renderer</text>"
        "</svg>"
        "<h2>2. HTML5 &lt;canvas&gt; 2D API (Gradients, Arcs, Curves &amp; Text)</h2>"
        "<canvas id=\"html5Cv\" width=\"420\" height=\"120\"></canvas>"
        "<script>"
        "var c = document.getElementById('html5Cv').getContext('2d');"
        "var g = c.createLinearGradient(0, 0, 420, 120);"
        "g.addColorStop(0, '#1e1b4b'); g.addColorStop(1, '#064e3b');"
        "c.fillStyle = g; c.fillRect(0, 0, 420, 120);"
        "c.fillStyle = '#38bdf8'; c.fillRect(18, 22, 70, 70);"
        "c.strokeStyle = '#f472b6'; c.lineWidth = 4; c.strokeRect(24, 28, 58, 58);"
        "c.fillStyle = '#facc15'; c.beginPath(); c.arc(155, 58, 32, 0, Math.PI * 1.65); c.lineTo(155, 58); c.closePath(); c.fill();"
        "c.strokeStyle = '#34d399'; c.lineWidth = 3; c.beginPath();"
        "c.moveTo(215, 92); c.bezierCurveTo(255, 10, 315, 110, 395, 30); c.stroke();"
        "c.fillStyle = '#ffffff'; c.font = '13px sans-serif';"
        "c.fillText('HTML5 Canvas 2D: Gradient + Rect + Arc + Bezier', 112, 108);"
        "</script>"
        "<h2>3. HTML5 &lt;audio&gt; Player &amp; &lt;iframe&gt; Embed</h2>"
        "<audio id=\"bgm1\" src=\"about:tone\" title=\"JG OS HTML5 Audio Demo Track (Play/Pause/Seek/Mute)\"></audio>"
        "<iframe id=\"fr1\" src=\"about:demo\" title=\"Embedded Subframe Document (Click to Navigate)\"></iframe>"
        "<h2>4. HTML5 Form Controls &amp; CSS3 Selectors</h2>"
        "<div class=\"hslbox\">CSS3 Box: hsl(222,47%%,15%%) + rgba() + tag.class + border shorthand!</div>"
        "<p class=\"italicnote\">CSS tag.class selector with font-style: italic &amp; #rgb color.</p>"
        "<form action=\"about:html5\" method=\"get\">"
        "<fieldset><legend>HTML5 Input Types</legend>"
        "<label>Volume Range: </label><input type=\"range\" min=\"0\" max=\"100\" value=\"72\" onchange=\"document.getElementById('rngOut').textContent='Range='+this.value;\">"
        "<output id=\"rngOut\" class=\"pill\">Range=72</output>"
        "<label>Theme Color: </label><input type=\"color\" value=\"#22c55e\">"
        "<label>Date: </label><input type=\"date\" name=\"dt\" value=\"2026-12-22\">"
        "<label>Number: </label><input type=\"number\" name=\"qty\" value=\"42\">"
        "<label>Email: </label><input type=\"email\" name=\"mail\" placeholder=\"dev@jgos.local\">"
        "<select name=\"mode\"><option>Hardware Render</option><option>QuickJS ES2023</option><option>Canvas 2D</option></select>"
        "<input type=\"submit\" value=\"Submit HTML5 Form\">"
        "</fieldset></form>"
        "<details open><summary>HTML5 &amp; CSS3 Support Matrix</summary>"
        "<progress value=\"95\" max=\"100\"></progress>"
        "<meter value=\"88\" max=\"100\"></meter>"
        "</details>"
        "</body></html>";

    load_virtual_html(t, "about:html5", kHtml5Showcase, "HTML5 Showcase: SVG + Canvas 2D + Audio + CSS3 + Forms");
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
        "<p id=\"badge\">TLS 1.3 (X25519 + AES-128-GCM / ChaCha20-Poly1305) + PNG/JPEG/GIF/BMP/WebP + Gzip!</p>"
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
        "<tr><td>img_decode.c</td><td>PNG, JPEG, GIF, BMP, WebP, Gzip, Base64</td><td>Active</td></tr>"
        "</table>"
        "<pre>GET / HTTP/1.1\nHost: example.com\nAccept-Encoding: gzip, identity</pre>"
        "<footer>JG Mini Web Browser Pro v3.0 &copy; JG OS WinApps</footer></body></html>",
        kDemoPngB64);

    load_virtual_html(t, "about:demo", html, "Loaded about:demo (Click <summary>, checkboxes, select!)");
    free(html);
}

static void load_about_bookmarks(TAB_STATE* t)
{
    SBUF b;
    if (!sb_init(&b, 65536)) return;
    sb_add(&b, "<html><head><title>Bookmarks</title></head><body><h1>Saved Bookmarks (");
    sb_int(&b, g_bookmarkCount);
    sb_add(&b, ")</h1><nav><a href=\"about:home\">&larr; Start Page</a></nav><hr><table><tr><th>Title</th><th>URL</th></tr>");
    for (int i = 0; i < g_bookmarkCount; i++)
    {
        sb_add(&b, "<tr><td>"); sb_esc(&b, g_bookmarks[i].title);
        sb_add(&b, "</td><td><a href=\""); sb_esc(&b, g_bookmarks[i].url);
        sb_add(&b, "\">"); sb_esc(&b, g_bookmarks[i].url);
        sb_add(&b, "</a></td></tr>");
    }
    sb_add(&b, "</table></body></html>");
    load_virtual_html(t, "about:bookmarks", b.p, "Loaded about:bookmarks");
    free(b.p);
}

static void load_about_history(TAB_STATE* t)
{
    SBUF b;
    if (!sb_init(&b, 262144)) return;
    sb_add(&b, "<html><head><title>History</title></head><body><h1>History (");
    sb_int(&b, g_gHistCount);
    sb_add(&b, ")</h1><nav><a href=\"about:home\">&larr; Start Page</a> | <a href=\"about:settings\">Settings</a> | "
               "<a href=\"about:clear?what=history\">Clear history</a></nav><hr><ul>");
    for (int i = 0; i < g_gHistCount; i++)
    {
        sb_add(&b, "<li><a href=\""); sb_esc(&b, g_gHist[i].url);
        sb_add(&b, "\">"); sb_esc(&b, g_gHist[i].title);
        sb_add(&b, "</a> <code>("); sb_esc(&b, g_gHist[i].url);
        sb_add(&b, ")</code></li>");
    }
    sb_add(&b, "</ul></body></html>");
    load_virtual_html(t, "about:history", b.p, "Loaded about:history");
    free(b.p);
}

static void load_about_headers(TAB_STATE* t)
{
    /* The headers are written by the server: show them as text, not as markup */
    SBUF hb;
    if (!sb_init(&hb, 8192)) return;
    sb_esc(&hb, t->headers[0] ? t->headers : "(No HTTP/HTTPS headers captured in this tab yet.)");
    char* html = (char*)malloc(12288);
    if (!html) { free(hb.p); return; }
    snprintf(html, 12288,
        "<html><head><title>HTTP / TLS Inspector</title></head><body><h1>HTTP &amp; TLS Response Inspector</h1>"
        "<nav><a href=\"about:home\">&larr; Start Page</a></nav><hr>"
        "<p><b>Status:</b> %d | <b>TLS:</b> %s | <b>Content-Type:</b> %s | <b>Bytes:</b> %d</p><p><b>Certificate:</b> %s</p>"
        "<pre>%s</pre></body></html>",
        t->httpStatus, t->tlsInfo[0] ? t->tlsInfo : "Plain HTTP / Local",
        t->contentType[0] ? t->contentType : "(none)", (int)t->rawLen, t->tlsInfo[0] && t->cert[0] ? t->cert : "(none)", hb.p);
    load_virtual_html(t, "about:headers", html, "Inspecting HTTP/TLS headers");
    free(html);
    free(hb.p);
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

    /* Check if local MP4 video file (ISO BMFF 'ftyp' header or .mp4 extension) */
    int isMp4 = (rd >= 12 && buf[4] == 'f' && buf[5] == 't' && buf[6] == 'y' && buf[7] == 'p');
    if (isMp4 && t->video)
    {
        t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
        tab_free_images(t);
        if (t->js) js_reset(t->js);
        s_copy(t->contentType, "video/mp4", sizeof(t->contentType));
        if (wv_open_mp4(t->video, buf, rd, path, GetTickCount()))
        {
            doc_add_simple(t, path, LK_H2, 0, 1, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);
            doc_new_line(t, LK_VIDEO, 0, 1, 0, 0, -1, 0);
            doc_add_simple(t, wv_codec_info(t->video), LK_FOOTER, 0, 1, 0, 0, 0, 0, 0, -1, -1, 0);
            doc_compute_layout(t);
            s_copy(t->title, "MP4 Video Player", MAX_TITLE);
            snprintf(t->status, sizeof(t->status), "Playing Local MP4: %s (%s)", path, wv_codec_info(t->video));
            return;
        }
    }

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

    int isHtml = (s_istrstr(path, ".htm") || s_istrstr((const char*)buf, "<!doctype html") || s_istrstr((const char*)buf, "<html") || s_istrstr((const char*)buf, "<body") ||
                  s_istrstr((const char*)buf, "<h1") || s_istrstr((const char*)buf, "<p"));
    if (isHtml && !t->viewSource)
    {
        s_copy(t->contentType, "text/html (local file)", sizeof(t->contentType));
        page_open(t);
        parse_html_document(t, (const char*)buf, rd, 0, 0);
    }
    else parse_source_view(t, (const char*)buf, rd);
    snprintf(t->status, sizeof(t->status), "Local File: %s (%d bytes)", path, (int)rd);
}

/* ============================================================================
 * Live Google-Compatible Web Search, Image Gallery Search & Full Image Viewer
 * ============================================================================ */
static void sync_url_bar_from_active(void);

static int extract_json_str(const char* js, const char* key, char* out, int cap)
{
    out[0] = '\0';
    char pat[40];
    snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    const char* p = s_istrstr(js, pat);
    if (!p) return 0;
    p += strlen(pat);
    int o = 0;
    while (*p && *p != '"' && o < cap - 1)
    {
        if (*p == '\\' && p[1])
        {
            p++;
            if (*p == 'u' && p[1] && p[2] && p[3] && p[4])
            {
                int v = (hex_val(p[1]) << 12) | (hex_val(p[2]) << 8) | (hex_val(p[3]) << 4) | hex_val(p[4]);
                if (v >= 32 && v < 127) out[o++] = (char)v;
                else if (v == 0x26) out[o++] = '&';
                p += 5; continue;
            }
            out[o++] = (*p == 'n') ? ' ' : *p;
            p++; continue;
        }
        out[o++] = *p++;
    }
    out[o] = '\0';
    html_unescape_inplace(out);
    return (o > 0);
}

typedef struct {
    char title[64];
    char turl[MAX_URL];
    char murl[MAX_URL];
    char purl[MAX_URL];
} IMG_RESULT_ITEM;

static int parse_bing_image_results(const char* html, DWORD len, IMG_RESULT_ITEM* items, int maxItems)
{
    int count = 0;
    DWORD i = 0;
    while (i + 16 < len && count < maxItems)
    {
        if (html[i] == 'm' && html[i + 1] == '=' && html[i + 2] == '"' && html[i + 3] == '{')
        {
            DWORD st = i + 3, ed = st;
            while (ed < len && html[ed] != '"' && (ed - st) < 2040) ed++;
            if (ed < len && html[ed] == '"')
            {
                char jbuf[2048];
                DWORD jl = ed - st;
                if (jl >= sizeof(jbuf)) jl = sizeof(jbuf) - 1;
                memcpy(jbuf, html + st, jl);
                jbuf[jl] = '\0';
                html_unescape_inplace(jbuf);

                char turl[MAX_URL], murl[MAX_URL], purl[MAX_URL], rawTitle[128];
                if (extract_json_str(jbuf, "turl", turl, sizeof(turl)) &&
                    extract_json_str(jbuf, "murl", murl, sizeof(murl)))
                {
                    int dup = 0;
                    for (int k = 0; k < count; k++)
                        if (strcmp(items[k].murl, murl) == 0 || strcmp(items[k].turl, turl) == 0) { dup = 1; break; }
                    if (!dup)
                    {
                        IMG_RESULT_ITEM* it = &items[count++];
                        memset(it, 0, sizeof(*it));
                        s_copy(it->turl, turl, MAX_URL);
                        s_copy(it->murl, murl, MAX_URL);
                        extract_json_str(jbuf, "purl", purl, sizeof(purl));
                        s_copy(it->purl, purl, MAX_URL);
                        if (extract_json_str(jbuf, "t", rawTitle, sizeof(rawTitle)))
                            strip_html_to_ascii(rawTitle, (DWORD)strlen(rawTitle), it->title, sizeof(it->title));
                        if (!it->title[0])
                        {
                            const char* sl = 0;
                            for (const char* c = murl; *c; c++) if (*c == '/') sl = c;
                            s_copy(it->title, (sl && sl[1]) ? (sl + 1) : "Image", sizeof(it->title));
                        }
                    }
                }
                i = ed + 1;
                continue;
            }
        }
        i++;
    }
    return count;
}

static short doc_add_link(TAB_STATE* t, const char* href)
{
    if (t->linkCount >= MAX_LINKS) return -1;
    short idx = (short)(t->linkCount++);
    s_copy(t->links[idx].href, href, MAX_URL);
    return idx;
}

static void doc_add_wrapped_text(TAB_STATE* t, const char* text, BYTE kind, BYTE indent, BYTE flags,
                                 BYTE hasFg, DWORD fg, short linkIdx)
{
    if (!text || !text[0]) return;
    int maxC = 94 - (int)indent;
    if (maxC < 40) maxC = 40;
    const char* p = text;
    while (*p && t->lineCount < MAX_LINES)
    {
        while (*p == ' ') p++;
        if (!*p) break;
        int rem = (int)strlen(p);
        int take = rem;
        if (take > maxC)
        {
            take = jg_euckr_safe_len(p, maxC);
            for (int k = take - 1; k > maxC / 2; k--)
                if (p[k] == ' ') { take = k; break; }
            if (take <= 0) take = jg_euckr_safe_len(p, MAX_LINE_TEXT - 1);
            if (take <= 0) take = 1;
        }
        char line[MAX_LINE_TEXT];
        int cl = (take < MAX_LINE_TEXT - 1) ? take : jg_euckr_safe_len(p, MAX_LINE_TEXT - 1);
        memcpy(line, p, (size_t)cl);
        line[cl] = '\0';
        doc_add_simple(t, line, kind, indent, 0, flags, hasFg, fg, 0, 0, linkIdx, -1, 0);
        p += take;
    }
}

static void add_search_header_ui(TAB_STATE* t, const char* query, int isImgMode)
{
    char encQ[256];
    url_encode(query, encQ, sizeof(encQ));
    char webUrl[MAX_URL], imgUrl[MAX_URL];
    snprintf(webUrl, sizeof(webUrl), "https://www.google.com/search?q=%s", encQ);
    snprintf(imgUrl, sizeof(imgUrl), "https://www.google.com/search?q=%s&tbm=isch", encQ);

    /* Top Nav Bar: Google Home | All Web | Images | Account */
    DOC_LINE* nav = doc_new_line(t, LK_NAV, 0, 0, 0, 0, -1, 0);
    if (nav)
    {
        LINE_BLD lb; memset(&lb, 0, sizeof(lb));
        short lHome = doc_add_link(t, "https://www.google.com/?hl=en");
        short lWeb  = doc_add_link(t, webUrl);
        short lImg  = doc_add_link(t, imgUrl);
        short lAcc  = doc_add_link(t, "about:account");
        const char* s1 = "Google Home";
        const char* s2 = isImgMode ? "All Web" : "[All Web]";
        const char* s3 = isImgMode ? "[Images]" : "Images";
        char s4[48];
        if (g_auth && wa_has_google_session(g_auth))
        {
            if (g_auth->userEmail[0]) snprintf(s4, sizeof(s4), "[%s]", g_auth->userEmail);
            else if (g_auth->userName[0]) snprintf(s4, sizeof(s4), "[%s]", g_auth->userName);
            else s_copy(s4, g_auth->cookieSignedIn ? "[Signed In: Cookie]" : "[Signed In: OAuth]", sizeof(s4));
        }
        else s_copy(s4, "[Sign In]", sizeof(s4));
        for (int k = 0; s1[k]; k++) lb_append_char(&lb, s1[k], SF_BOLD, 0, 0, 0, lHome);
        lb_append_char(&lb, ' ', 0, 0, 0, 0, -1); lb_append_char(&lb, '|', 0, 0, 0, 0, -1); lb_append_char(&lb, ' ', 0, 0, 0, 0, -1);
        for (int k = 0; s2[k]; k++) lb_append_char(&lb, s2[k], isImgMode ? 0 : SF_BOLD, 0, 0, 0, lWeb);
        lb_append_char(&lb, ' ', 0, 0, 0, 0, -1); lb_append_char(&lb, '|', 0, 0, 0, 0, -1); lb_append_char(&lb, ' ', 0, 0, 0, 0, -1);
        for (int k = 0; s3[k]; k++) lb_append_char(&lb, s3[k], isImgMode ? SF_BOLD : 0, 0, 0, 0, lImg);
        lb_append_char(&lb, ' ', 0, 0, 0, 0, -1); lb_append_char(&lb, '|', 0, 0, 0, 0, -1); lb_append_char(&lb, ' ', 0, 0, 0, 0, -1);
        for (int k = 0; s4[k]; k++) lb_append_char(&lb, s4[k], SF_BOLD, 0, 0, 0, lAcc);
        memcpy(nav->text, lb.buf, (size_t)lb.len + 1);
        nav->spanCount = (BYTE)lb.spanCount;
        for (int k = 0; k < lb.spanCount; k++) nav->spans[k] = lb.spans[k];
    }

    /* Interactive Search Box + Submit Button */
    if (t->formCount + 3 <= MAX_FORMS)
    {
        if (isImgMode)
        {
            DOC_FORM* fh = &t->forms[t->formCount++];
            memset(fh, 0, sizeof(*fh));
            fh->kind = FC_HIDDEN; fh->formGroup = 1;
            s_copy(fh->action, "https://www.google.com/search", MAX_URL);
            s_copy(fh->name, "tbm", 48); s_copy(fh->value, "isch", 128);
        }
        int fTxt = t->formCount++;
        DOC_FORM* ft = &t->forms[fTxt];
        memset(ft, 0, sizeof(*ft));
        ft->kind = FC_TEXT; ft->formGroup = 1;
        s_copy(ft->action, "https://www.google.com/search", MAX_URL);
        s_copy(ft->name, "q", 48);
        s_copy(ft->value, query, 128);
        s_copy(ft->placeholder, isImgMode ? "Search images..." : "Search Google...", 48);
        DOC_LINE* l1 = doc_new_line(t, LK_FORM_CTRL, 0, 0, 0, 0, -1, 0);
        if (l1) l1->formIdx = (short)fTxt;

        int fSub = t->formCount++;
        DOC_FORM* fs = &t->forms[fSub];
        memset(fs, 0, sizeof(*fs));
        fs->kind = FC_SUBMIT; fs->formGroup = 1;
        s_copy(fs->action, "https://www.google.com/search", MAX_URL);
        s_copy(fs->label, isImgMode ? "Search Images" : "Google Search", 48);
        DOC_LINE* l2 = doc_new_line(t, LK_FORM_CTRL, 0, 0, 0, 0, -1, 0);
        if (l2) l2->formIdx = (short)fSub;
    }

    /* Modern YouTube Topic Filter Chips Row */
    DOC_LINE* chips = doc_new_line(t, LK_NAV, 0, 0, 0, 0, -1, 0);
    if (chips)
    {
        LINE_BLD cb; memset(&cb, 0, sizeof(cb));
        static const struct { const char* lbl; const char* url; } kChips[8] = {
            { "전체",      "https://www.youtube.com/" },
            { "인기 음악", "https://www.youtube.com/results?search_query=kpop+music+mv" },
            { "4K 자연",   "https://www.youtube.com/results?search_query=4k+nature+documentary" },
            { "실시간뉴스","https://www.youtube.com/results?search_query=korea+news+live" },
            { "한국 여행", "https://www.youtube.com/results?search_query=korea+travel+4k" },
            { "게임",      "https://www.youtube.com/results?search_query=gaming+highlights" },
            { "우주/과학", "https://www.youtube.com/results?search_query=nasa+space+4k" },
            { "코딩/테크", "https://www.youtube.com/results?search_query=programming+tech" }
        };
        for (int i = 0; i < 8; i++)
        {
            if (i > 0) naver_lb_u8(&cb, "   |   ", 0, 0, 0, 0, -1);
            short lk = doc_add_link(t, kChips[i].url);
            naver_lb_u8(&cb, kChips[i].lbl, (i == 0) ? (SF_BOLD | SF_HAS_FG) : SF_BOLD,
                        (i == 0) ? RGB_W32(239, 68, 68) : 0, 0, 0, lk);
        }
        memcpy(chips->text, cb.buf, (size_t)cb.len + 1);
        chips->spanCount = (BYTE)cb.spanCount;
        for (int k = 0; k < cb.spanCount; k++) chips->spans[k] = cb.spans[k];
    }
    doc_new_line(t, LK_HR, 0, 0, 0, 0, -1, 0);
}

static void build_imgview_url(const IMG_RESULT_ITEM* it, const char* query, char* out, int cap)
{
    char et[160], eq[64], etl[64], em[260], ep[160];
    url_encode(it->turl, et, sizeof(et));
    url_encode(query, eq, sizeof(eq));
    url_encode(it->title, etl, sizeof(etl));
    url_encode(it->murl, em, sizeof(em));
    url_encode(it->purl, ep, sizeof(ep));
    snprintf(out, (size_t)cap, "about:imgview?t=%s&q=%s&title=%s&m=%s&p=%s", et, eq, etl, em, ep);
}

static void load_live_image_search(TAB_STATE* t, const char* query, int first)
{
    if (first < 1) first = 1;
    char dispQ[128];
    jg_utf8_to_euckr_copy(query ? query : "", query ? (unsigned int)strlen(query) : 0U, dispQ, sizeof(dispQ));
    if (!dispQ[0] && query) s_copy(dispQ, query, sizeof(dispQ));
    char encQ[256]; url_encode(query, encQ, sizeof(encQ));
    char dispUrl[MAX_URL];
    if (first > 1) snprintf(dispUrl, sizeof(dispUrl), "https://www.google.com/search?q=%s&tbm=isch&first=%d", encQ, first);
    else snprintf(dispUrl, sizeof(dispUrl), "https://www.google.com/search?q=%s&tbm=isch", encQ);

    s_copy(t->url, dispUrl, MAX_URL);
    snprintf(t->title, MAX_TITLE, "Images: %s", dispQ);
    snprintf(t->status, sizeof(t->status), "Searching images for '%s'...", dispQ);
    if (t == g_tabs[g_activeTab]) { sync_url_bar_from_active(); paint_all(); }

    char fetchUrl[MAX_URL];
    snprintf(fetchUrl, sizeof(fetchUrl),
             "https://www.bing.com/images/async?q=%s&first=%d&count=16&adlt=moderate", encQ, first);

    HTTP_RESP* resp = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!resp) return;
    if (!http_fetch(fetchUrl, 0, resp, 8000) || !resp->body)
    {
        char err[768];
        snprintf(err, sizeof(err),
            "<html><head><title>Image Search Error</title></head><body><h1>Image Search Unavailable</h1>"
            "<blockquote>%s</blockquote><p><a href=\"https://www.google.com/imghp?hl=en\">&larr; Back to Google Images</a></p></body></html>",
            resp->errorMsg);
        load_virtual_html(t, dispUrl, err, resp->errorMsg);
        if (resp->body) free(resp->body);
        free(resp);
        return;
    }

    if (t->rawBody) free(t->rawBody);
    t->rawBody = resp->body; t->rawLen = resp->bodyLen;
    t->httpStatus = resp->statusCode;
    t->tlsVer = resp->tlsVer;
    s_copy(t->tlsInfo, resp->tlsInfo, sizeof(t->tlsInfo));
    s_copy(t->contentType, resp->contentType, sizeof(t->contentType));
    s_copy(t->headers, resp->headers, sizeof(t->headers));
    free(resp);

    t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
    tab_free_images(t);
    t->scrollY = 0;

    add_search_header_ui(t, dispQ, 1);

    IMG_RESULT_ITEM* items = (IMG_RESULT_ITEM*)calloc(16, sizeof(IMG_RESULT_ITEM));
    int found = items ? parse_bing_image_results((const char*)t->rawBody, t->rawLen, items, 12) : 0;

    char hdr[104];
    snprintf(hdr, sizeof(hdr), "Image Gallery for \"%s\" (%d HD photos - click any card to zoom)", dispQ, found);
    doc_add_simple(t, hdr, LK_H2, 0, 0, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);

    if (found == 0)
    {
        doc_add_simple(t, "No images found for this query. Try another English or general keyword.", LK_QUOTE, 1, 0, 0, 0, 0, 0, 0, -1, -1, 0);
        doc_compute_layout(t);
        if (items) free(items);
        snprintf(t->status, sizeof(t->status), "%s | 0 images found", t->tlsInfo);
        return;
    }

    /* Pre-create 4-column gallery rows so incremental thumbnails appear live as they download */
    int imgIndices[12];
    int rowCount = (found + 3) / 4;
    for (int r = 0; r < rowCount; r++)
    {
        DOC_LINE* rln = doc_new_line(t, LK_IMG_ROW, 0, 0, 0, 0, -1, 0);
        if (!rln) break;
        rln->rowImgCount = 0;
        for (int c = 0; c < 4 && (r * 4 + c) < found && t->imageCount < MAX_IMAGES; c++)
        {
            int idx = r * 4 + c;
            int ii = t->imageCount++;
            imgIndices[idx] = ii;
            memset(&t->images[ii], 0, sizeof(DOC_IMAGE));
            rewrite_bing_thumb_url(items[idx].turl, t->images[ii].src, MAX_URL, 200, 145);
            s_copy(t->images[ii].alt, items[idx].title, 64);
            char vurl[MAX_URL];
            build_imgview_url(&items[idx], query, vurl, sizeof(vurl));
            t->images[ii].linkIdx = doc_add_link(t, vurl);
            rln->rowImgs[rln->rowImgCount++] = (short)ii;
        }
    }

    /* Pagination Links */
    doc_new_line(t, LK_HR, 0, 0, 0, 0, -1, 0);
    DOC_LINE* pg = doc_new_line(t, LK_NAV, 0, 1, 0, 0, -1, 0);
    if (pg)
    {
        LINE_BLD lb; memset(&lb, 0, sizeof(lb));
        if (first > 1)
        {
            char prevU[MAX_URL];
            int pf = (first > 12) ? (first - 12) : 1;
            snprintf(prevU, sizeof(prevU), "https://www.google.com/search?q=%s&tbm=isch&first=%d", encQ, pf);
            short lp = doc_add_link(t, prevU);
            const char* sp = "< Previous Page";
            for (int k = 0; sp[k]; k++) lb_append_char(&lb, sp[k], SF_BOLD, 0, 0, 0, lp);
            lb_append_char(&lb, ' ', 0,0,0,0,-1); lb_append_char(&lb, '|', 0,0,0,0,-1); lb_append_char(&lb, ' ', 0,0,0,0,-1);
        }
        char nextU[MAX_URL];
        snprintf(nextU, sizeof(nextU), "https://www.google.com/search?q=%s&tbm=isch&first=%d", encQ, first + 12);
        short ln = doc_add_link(t, nextU);
        const char* sn = "Next Page >";
        for (int k = 0; sn[k]; k++) lb_append_char(&lb, sn[k], SF_BOLD, 0, 0, 0, ln);
        memcpy(pg->text, lb.buf, (size_t)lb.len + 1);
        pg->spanCount = (BYTE)lb.spanCount;
        for (int k = 0; k < lb.spanCount; k++) pg->spans[k] = lb.spans[k];
    }

    doc_compute_layout(t);

    /* Download & decode thumbnails with live visual feedback */
    int loaded = 0;
    for (int i = 0; i < found; i++)
    {
        snprintf(t->status, sizeof(t->status), "Loading image %d/%d (%s)...", i + 1, found, query);
        if (t == g_tabs[g_activeTab] && (i == 0 || (i & 1) == 0)) paint_all();
        load_inline_image(t, imgIndices[i]);
        if (t->images[imgIndices[i]].bgra) loaded++;
    }

    free(items);
    snprintf(t->status, sizeof(t->status), "%s | Image Search '%s': %d/%d thumbnails loaded | Click image to view full-size",
             t->tlsInfo[0] ? t->tlsInfo : "HTTPS", query, loaded, found);
}

/* Parse Google basic HTML (/url?q=http...) results when authenticated with Google cookies */
static int render_google_web_results(TAB_STATE* t, const char* html, DWORD len, int first)
{
    if (!html || len < 512) return 0;
    if (s_istrstr(html, "/sorry/") || s_istrstr(html, "unusual traffic")) return 0;

    typedef struct { char url[MAX_URL]; char title[104]; char snip[220]; } G_ITEM;
    G_ITEM* items = (G_ITEM*)calloc(12, sizeof(G_ITEM));
    if (!items) return 0;
    int cnt = 0;
    DWORD p = 0;
    while (p + 20 < len && cnt < 12)
    {
        const char* hit = s_istrstr(html + p, "href=\"/url?q=http");
        if (!hit) break;
        DWORD off = (DWORD)(hit - html);
        const char* uSt = hit + 13; /* starts at "http..." */
        const char* uEd = uSt;
        while ((DWORD)(uEd - html) < len && *uEd != '"' && *uEd != '&') uEd++;
        char encU[MAX_URL], decU[MAX_URL];
        DWORD ul = (DWORD)(uEd - uSt);
        if (ul >= sizeof(encU)) ul = sizeof(encU) - 1;
        memcpy(encU, uSt, ul); encU[ul] = '\0';
        url_decode(encU, decU, sizeof(decU));

        const char* aGt = strchr(uEd, '>');
        const char* aEnd = aGt ? s_istrstr(aGt + 1, "</a>") : 0;
        p = aEnd ? (DWORD)(aEnd - html) + 4 : (off + 20);
        if (!aGt || !aEnd) continue;
        if (s_istrstr(decU, "accounts.google.com") || s_istrstr(decU, "support.google.com") ||
            s_istrstr(decU, "policies.google.com") || s_istrstr(decU, "maps.google.com"))
            continue;

        char title[104];
        strip_html_to_ascii(aGt + 1, (DWORD)(aEnd - (aGt + 1)), title, sizeof(title));
        if (strlen(title) < 3) continue;

        int dup = 0;
        for (int k = 0; k < cnt; k++) if (strcmp(items[k].url, decU) == 0) { dup = 1; break; }
        if (dup) continue;

        s_copy(items[cnt].url, decU, MAX_URL);
        s_copy(items[cnt].title, title, sizeof(items[cnt].title));

        /* Optional short snippet right after </a> */
        const char* sSt = aEnd + 4;
        DWORD rem = (DWORD)((html + len) - sSt);
        if (rem > 600) rem = 600;
        const char* nextRes = s_istrstr(sSt, "href=\"/url?q=http");
        if (nextRes && (DWORD)(nextRes - sSt) < rem) rem = (DWORD)(nextRes - sSt);
        if (rem > 20)
            strip_html_to_ascii(sSt, rem, items[cnt].snip, sizeof(items[cnt].snip));
        cnt++;
    }

    if (cnt < 2) { free(items); return 0; }
    for (int i = 0; i < cnt && t->lineCount < MAX_LINES - 6; i++)
    {
        short lIdx = doc_add_link(t, items[i].url);
        char numTitle[MAX_LINE_TEXT];
        snprintf(numTitle, sizeof(numTitle), "%d. %s", first + i, items[i].title);
        doc_add_simple(t, numTitle, LK_H3, 0, 0, SF_BOLD, 0, 0, 0, 0, lIdx, -1, 0);
        doc_add_simple(t, items[i].url, LK_TEXT, 1, 0, 0, 1, g_th.codeText, 0, 0, -1, -1, 0);
        if (items[i].snip[0])
            doc_add_wrapped_text(t, items[i].snip, LK_TEXT, 1, 0, 0, 0, -1);
        doc_new_line(t, LK_SPACER, 0, 0, 0, 0, -1, 0);
    }
    free(items);
    return cnt;
}

static void load_live_web_search(TAB_STATE* t, const char* query, int first)
{
    if (first < 1) first = 1;
    char encQ[256]; url_encode(query, encQ, sizeof(encQ));
    char dispUrl[MAX_URL];
    if (first > 1) snprintf(dispUrl, sizeof(dispUrl), "https://www.google.com/search?q=%s&first=%d", encQ, first);
    else snprintf(dispUrl, sizeof(dispUrl), "https://www.google.com/search?q=%s", encQ);

    s_copy(t->url, dispUrl, MAX_URL);
    snprintf(t->title, MAX_TITLE, "%s - Search", query);
    snprintf(t->status, sizeof(t->status), "Searching web for '%s'...", query);
    if (t == g_tabs[g_activeTab]) { sync_url_bar_from_active(); paint_all(); }

    /* If Google cookies are loaded (Method 2), try live authenticated Google Search first! */
    int usedGoogleCookie = 0;
    HTTP_RESP* resp = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!resp) return;
    if (g_auth && g_auth->cookieSignedIn)
    {
        char gUrl[MAX_URL];
        snprintf(gUrl, sizeof(gUrl), "https://www.google.com/search?q=%s&gbv=1&start=%d&hl=en", encQ, first - 1);
        if (http_fetch(gUrl, 0, resp, 8000) && resp->body && resp->bodyLen > 1024 &&
            s_istrstr((const char*)resp->body, "href=\"/url?q=http") &&
            !s_istrstr((const char*)resp->body, "/sorry/"))
        {
            usedGoogleCookie = 1;
        }
        else
        {
            if (resp->body) { free(resp->body); resp->body = 0; }
        }
    }

    if (!usedGoogleCookie)
    {
        char fetchUrl[MAX_URL];
        snprintf(fetchUrl, sizeof(fetchUrl), "https://www.bing.com/search?q=%s&first=%d&setlang=en&cc=US", encQ, first);
        if (!http_fetch(fetchUrl, 0, resp, 8000) || !resp->body)
        {
            char err[768];
            snprintf(err, sizeof(err),
                "<html><head><title>Search Error</title></head><body><h1>Search Failed</h1>"
                "<blockquote>%s</blockquote><p><a href=\"https://www.google.com/?hl=en\">&larr; Back to Google</a></p></body></html>",
                resp->errorMsg);
            load_virtual_html(t, dispUrl, err, resp->errorMsg);
            if (resp->body) free(resp->body);
            free(resp);
            return;
        }
    }

    if (t->rawBody) free(t->rawBody);
    t->rawBody = resp->body; t->rawLen = resp->bodyLen;
    t->httpStatus = resp->statusCode;
    t->tlsVer = resp->tlsVer;
    s_copy(t->tlsInfo, resp->tlsInfo, sizeof(t->tlsInfo));
    s_copy(t->contentType, resp->contentType, sizeof(t->contentType));
    s_copy(t->headers, resp->headers, sizeof(t->headers));
    free(resp);

    t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
    tab_free_images(t);
    t->scrollY = 0;

    add_search_header_ui(t, query, 0);

    /* Quick 4-image preview strip on page 1 */
    if (first == 1)
    {
        char imgFetch[MAX_URL];
        snprintf(imgFetch, sizeof(imgFetch),
                 "https://www.bing.com/images/async?q=%s&first=1&count=8&adlt=moderate", encQ);
        HTTP_RESP* ir = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
        if (ir)
        {
            if (http_fetch(imgFetch, 0, ir, 5000) && ir->body && ir->bodyLen > 100)
            {
                IMG_RESULT_ITEM prevItems[4];
                int nPrev = parse_bing_image_results((const char*)ir->body, ir->bodyLen, prevItems, 4);
                if (nPrev > 0)
                {
                    char moreUrl[MAX_URL];
                    snprintf(moreUrl, sizeof(moreUrl), "https://www.google.com/search?q=%s&tbm=isch", encQ);
                    short lMore = doc_add_link(t, moreUrl);
                    char ihdr[96]; snprintf(ihdr, sizeof(ihdr), "Images for \"%s\"  ->  View All Images", query);
                    doc_add_simple(t, ihdr, LK_H3, 0, 0, SF_BOLD, 0, 0, 0, 0, lMore, -1, 0);

                    DOC_LINE* rln = doc_new_line(t, LK_IMG_ROW, 0, 0, 0, 0, -1, 0);
                    if (rln)
                    {
                        rln->rowImgCount = 0;
                        for (int c = 0; c < nPrev && t->imageCount < MAX_IMAGES; c++)
                        {
                            int ii = t->imageCount++;
                            memset(&t->images[ii], 0, sizeof(DOC_IMAGE));
                            rewrite_bing_thumb_url(prevItems[c].turl, t->images[ii].src, MAX_URL, 195, 138);
                            s_copy(t->images[ii].alt, prevItems[c].title, 64);
                            char vurl[MAX_URL]; build_imgview_url(&prevItems[c], query, vurl, sizeof(vurl));
                            t->images[ii].linkIdx = doc_add_link(t, vurl);
                            load_inline_image(t, ii);
                            rln->rowImgs[rln->rowImgCount++] = (short)ii;
                        }
                    }
                    doc_new_line(t, LK_HR, 0, 0, 0, 0, -1, 0);
                }
            }
            if (ir->body) free(ir->body);
            free(ir);
        }
    }

    /* Parse Google cookie-authenticated results OR fallback <li class="b_algo"> results */
    const char* html = (const char*)t->rawBody;
    DWORD len = t->rawLen;
    int resCount = 0;
    if (usedGoogleCookie)
        resCount = render_google_web_results(t, html, len, first);
    if (resCount == 0 && usedGoogleCookie)
    {
        /* Seamless fallback to Bing if Google returned a non-standard page */
        usedGoogleCookie = 0;
        char fetchUrl[MAX_URL];
        snprintf(fetchUrl, sizeof(fetchUrl), "https://www.bing.com/search?q=%s&first=%d&setlang=en&cc=US", encQ, first);
        HTTP_RESP* fb = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
        if (fb)
        {
            if (http_fetch(fetchUrl, 0, fb, 8000) && fb->body)
            {
                if (t->rawBody) free(t->rawBody);
                t->rawBody = fb->body; t->rawLen = fb->bodyLen;
                html = (const char*)t->rawBody; len = t->rawLen;
            }
            else if (fb->body) free(fb->body);
            free(fb);
        }
    }
    DWORD p = 0;
    while (!usedGoogleCookie && p + 20 < len && resCount < 12 && t->lineCount < MAX_LINES - 8)
    {
        const char* li = s_istrstr(html + p, "class=\"b_algo\"");
        if (!li) break;
        DWORD liOff = (DWORD)(li - html);
        const char* liEnd = s_istrstr(li, "</li>");
        DWORD blockLen = liEnd ? (DWORD)(liEnd - li) : (len - liOff);
        if (blockLen > 12000) blockLen = 12000;
        p = liOff + blockLen;

        /* Find <h2>...<a href="...">Title</a> */
        const char* h2 = s_istrstr(li, "<h2");
        if (!h2 || (DWORD)(h2 - li) >= blockLen) continue;
        const char* aTag = s_istrstr(h2, "<a ");
        if (!aTag || (DWORD)(aTag - li) >= blockLen) continue;
        const char* aGt = strchr(aTag, '>');
        const char* aEnd = aGt ? s_istrstr(aGt + 1, "</a>") : 0;
        if (!aGt || !aEnd || (DWORD)(aEnd - li) >= blockLen) continue;

        char aOpen[1024];
        DWORD aOpenLen = (DWORD)(aGt - aTag);
        if (aOpenLen >= sizeof(aOpen)) aOpenLen = sizeof(aOpen) - 1;
        memcpy(aOpen, aTag, aOpenLen); aOpen[aOpenLen] = '\0';

        char rawHref[MAX_URL], realHref[MAX_URL], titleTxt[104];
        if (!extract_attr(aOpen, "href", rawHref, sizeof(rawHref)) || !rawHref[0]) continue;
        unwrap_redirect_url(rawHref, realHref, sizeof(realHref));
        strip_html_to_ascii(aGt + 1, (DWORD)(aEnd - (aGt + 1)), titleTxt, sizeof(titleTxt));
        if (!titleTxt[0]) s_copy(titleTxt, realHref, sizeof(titleTxt));

        short lIdx = doc_add_link(t, realHref);
        char numTitle[MAX_LINE_TEXT];
        snprintf(numTitle, sizeof(numTitle), "%d. %s", first + resCount, titleTxt);
        doc_add_simple(t, numTitle, LK_H3, 0, 0, SF_BOLD, 0, 0, 0, 0, lIdx, -1, 0);

        /* Display URL / <cite> */
        char citeTxt[104]; citeTxt[0] = '\0';
        const char* ct = s_istrstr(li, "<cite");
        if (ct && (DWORD)(ct - li) < blockLen)
        {
            const char* cGt = strchr(ct, '>');
            const char* cEnd = cGt ? s_istrstr(cGt + 1, "</cite>") : 0;
            if (cGt && cEnd && (DWORD)(cEnd - li) < blockLen)
                strip_html_to_ascii(cGt + 1, (DWORD)(cEnd - (cGt + 1)), citeTxt, sizeof(citeTxt));
        }
        if (!citeTxt[0]) s_copy(citeTxt, realHref, sizeof(citeTxt));
        doc_add_simple(t, citeTxt, LK_TEXT, 1, 0, 0, 1, g_th.codeText, 0, 0, -1, -1, 0);

        /* Snippet <p> */
        const char* pTag = s_istrstr(aEnd, "<p");
        if (pTag && (DWORD)(pTag - li) < blockLen)
        {
            const char* pGt = strchr(pTag, '>');
            const char* pEnd = pGt ? s_istrstr(pGt + 1, "</p>") : 0;
            if (pGt && pEnd && (DWORD)(pEnd - li) < blockLen)
            {
                char snip[320];
                strip_html_to_ascii(pGt + 1, (DWORD)(pEnd - (pGt + 1)), snip, sizeof(snip));
                if (snip[0]) doc_add_wrapped_text(t, snip, LK_TEXT, 1, 0, 0, 0, -1);
            }
        }
        doc_new_line(t, LK_SPACER, 0, 0, 0, 0, -1, 0);
        resCount++;
    }

    if (resCount == 0)
        doc_add_simple(t, "No web results parsed for this query. Try another search term or switch to [Images].", LK_QUOTE, 1, 0, 0, 0, 0, 0, 0, -1, -1, 0);

    /* Pagination */
    doc_new_line(t, LK_HR, 0, 0, 0, 0, -1, 0);
    DOC_LINE* pg = doc_new_line(t, LK_NAV, 0, 1, 0, 0, -1, 0);
    if (pg)
    {
        LINE_BLD lb; memset(&lb, 0, sizeof(lb));
        if (first > 1)
        {
            char prevU[MAX_URL];
            int pf = (first > 10) ? (first - 10) : 1;
            snprintf(prevU, sizeof(prevU), "https://www.google.com/search?q=%s&first=%d", encQ, pf);
            short lp = doc_add_link(t, prevU);
            const char* sp = "< Previous Page";
            for (int k = 0; sp[k]; k++) lb_append_char(&lb, sp[k], SF_BOLD, 0, 0, 0, lp);
            lb_append_char(&lb, ' ', 0,0,0,0,-1); lb_append_char(&lb, '|', 0,0,0,0,-1); lb_append_char(&lb, ' ', 0,0,0,0,-1);
        }
        char nextU[MAX_URL];
        snprintf(nextU, sizeof(nextU), "https://www.google.com/search?q=%s&first=%d", encQ, first + 10);
        short ln = doc_add_link(t, nextU);
        const char* sn = "Next Page >";
        for (int k = 0; sn[k]; k++) lb_append_char(&lb, sn[k], SF_BOLD, 0, 0, 0, ln);
        memcpy(pg->text, lb.buf, (size_t)lb.len + 1);
        pg->spanCount = (BYTE)lb.spanCount;
        for (int k = 0; k < lb.spanCount; k++) pg->spans[k] = lb.spans[k];
    }

    doc_compute_layout(t);
    snprintf(t->status, sizeof(t->status), "%s | %s '%s': %d web results + %d preview images",
             t->tlsInfo[0] ? t->tlsInfo : "HTTPS",
             usedGoogleCookie ? "Google Search (Signed In)" : "Search",
             query, resCount, t->imageCount);
}

static void load_image_viewer(TAB_STATE* t, const char* viewerUrl)
{
    char murl[MAX_URL], turl[MAX_URL], purl[MAX_URL], query[128], title[64];
    extract_query_param(viewerUrl, "m", murl, sizeof(murl));
    extract_query_param(viewerUrl, "t", turl, sizeof(turl));
    extract_query_param(viewerUrl, "p", purl, sizeof(purl));
    extract_query_param(viewerUrl, "q", query, sizeof(query));
    extract_query_param(viewerUrl, "title", title, sizeof(title));
    if (!title[0]) s_copy(title, "Full-Size Image", sizeof(title));

    s_copy(t->url, viewerUrl, MAX_URL);
    snprintf(t->title, MAX_TITLE, "Image: %s", title);
    snprintf(t->status, sizeof(t->status), "Downloading full-size image...");
    if (t == g_tabs[g_activeTab]) { sync_url_bar_from_active(); paint_all(); }

    BYTE* imgBytes = 0; DWORD imgLen = 0;
    int iw = 0, ih = 0; img_u8* bgra = 0; const char* fmt = "?";
    char usedUrl[MAX_URL]; usedUrl[0] = '\0';
    int tlsVer = 0; char tlsInfo[48]; tlsInfo[0] = '\0';
    char errDetail[160]; errDetail[0] = '\0';

    /* 1. Try direct full-resolution image URL first */
    if (murl[0] && (s_istarts(murl, "http://") || s_istarts(murl, "https://")))
    {
        HTTP_RESP* r = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
        if (r)
        {
            if (http_fetch(murl, 0, r, 5500) && r->body && r->bodyLen > 16)
            {
                if (img_decode_any(r->body, r->bodyLen, 1600, g_th.viewBg, &iw, &ih, &bgra, &fmt))
                {
                    imgBytes = r->body; imgLen = r->bodyLen; r->body = 0;
                    tlsVer = r->tlsVer; s_copy(tlsInfo, r->tlsInfo, sizeof(tlsInfo));
                    s_copy(usedUrl, r->finalUrl, sizeof(usedUrl));
                }
                else s_copy(errDetail, "Original image format unsupported (e.g. AVIF), using JPEG preview", sizeof(errDetail));
            }
            else s_copy(errDetail, r->errorMsg[0] ? r->errorMsg : "Original host unreachable", sizeof(errDetail));
            if (r->body) free(r->body);
            free(r);
        }
    }

    /* 2. Automatic high-resolution JPEG fallback via th.bing.com (TLS 1.3 ChaCha20) */
    if (!bgra && turl[0])
    {
        char hiUrl[MAX_URL];
        rewrite_bing_thumb_url(turl, hiUrl, sizeof(hiUrl), 780, 460);
        HTTP_RESP* r = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
        if (r)
        {
            if (http_fetch(hiUrl, 0, r, 5500) && r->body && r->bodyLen > 16)
            {
                if (img_decode_any(r->body, r->bodyLen, 1600, g_th.viewBg, &iw, &ih, &bgra, &fmt))
                {
                    imgBytes = r->body; imgLen = r->bodyLen; r->body = 0;
                    tlsVer = r->tlsVer; s_copy(tlsInfo, r->tlsInfo, sizeof(tlsInfo));
                    s_copy(usedUrl, hiUrl, sizeof(usedUrl));
                }
            }
            if (r->body) free(r->body);
            free(r);
        }
    }

    t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
    tab_free_images(t);
    t->scrollY = 0;
    t->tlsVer = tlsVer;
    s_copy(t->tlsInfo, tlsInfo, sizeof(t->tlsInfo));
    t->httpStatus = bgra ? 200 : 502;
    if (t->rawBody) free(t->rawBody);
    t->rawBody = imgBytes; t->rawLen = imgLen;
    snprintf(t->contentType, sizeof(t->contentType), "image/%s", fmt);

    /* Action Bar */
    DOC_LINE* nav = doc_new_line(t, LK_NAV, 0, 0, 0, 0, -1, 0);
    if (nav)
    {
        LINE_BLD lb; memset(&lb, 0, sizeof(lb));
        char backUrl[MAX_URL];
        if (query[0])
        {
            char eq[160]; url_encode(query, eq, sizeof(eq));
            snprintf(backUrl, sizeof(backUrl), "https://www.google.com/search?q=%s&tbm=isch", eq);
        }
        else s_copy(backUrl, "https://www.google.com/imghp?hl=en", sizeof(backUrl));

        short lBack = doc_add_link(t, backUrl);
        const char* sb = "< Back to Images";
        for (int k = 0; sb[k]; k++) lb_append_char(&lb, sb[k], SF_BOLD, 0, 0, 0, lBack);
        if (purl[0])
        {
            short lSrc = doc_add_link(t, purl);
            const char* ss = "  |  Open Source Page";
            for (int k = 0; ss[k]; k++) lb_append_char(&lb, ss[k], k >= 5 ? SF_BOLD : 0, 0, 0, 0, k >= 5 ? lSrc : -1);
        }
        if (murl[0])
        {
            short lDir = doc_add_link(t, murl);
            const char* sd = "  |  Direct Image URL";
            for (int k = 0; sd[k]; k++) lb_append_char(&lb, sd[k], k >= 5 ? SF_BOLD : 0, 0, 0, 0, k >= 5 ? lDir : -1);
        }
        memcpy(nav->text, lb.buf, (size_t)lb.len + 1);
        nav->spanCount = (BYTE)lb.spanCount;
        for (int k = 0; k < lb.spanCount; k++) nav->spans[k] = lb.spans[k];
    }

    doc_add_simple(t, title, LK_H2, 0, 1, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);

    if (bgra)
    {
        t->imageCount = 1;
        memset(&t->images[0], 0, sizeof(DOC_IMAGE));
        s_copy(t->images[0].src, usedUrl, MAX_URL);
        s_copy(t->images[0].alt, title, 64);
        s_copy(t->images[0].fmt, fmt, sizeof(t->images[0].fmt));
        t->images[0].w = iw; t->images[0].h = ih;
        t->images[0].fullView = 1;
        t->images[0].linkIdx = -1;
        t->images[0].bgra = bgra;

        DOC_LINE* iln = doc_new_line(t, LK_IMAGE, 0, 1, 0, 0, -1, 0);
        if (iln) { iln->imgIdx = 0; snprintf(iln->text, MAX_LINE_TEXT, "[%s] %dx%d", fmt, iw, ih); }

        char meta[MAX_LINE_TEXT];
        snprintf(meta, sizeof(meta), "Format: %s  |  Resolution: %dx%d  |  Size: %d KB  |  Click toolbar [Save] to save image",
                 fmt, iw, ih, (int)((imgLen + 1023) / 1024));
        doc_add_simple(t, meta, LK_FOOTER, 0, 1, 0, 0, 0, 0, 0, -1, -1, 0);
        if (usedUrl[0]) doc_add_wrapped_text(t, usedUrl, LK_CODE, 1, 0, 0, 0, -1);
        snprintf(t->status, sizeof(t->status), "%s | %s %dx%d (%d KB) | Toolbar [Save] saves image file",
                 tlsInfo[0] ? tlsInfo : "HTTPS", fmt, iw, ih, (int)((imgLen + 1023) / 1024));
    }
    else
    {
        doc_add_simple(t, "Unable to decode or fetch this image.", LK_QUOTE, 1, 0, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);
        if (errDetail[0]) doc_add_wrapped_text(t, errDetail, LK_TEXT, 1, 0, 0, 0, -1);
        if (murl[0]) doc_add_wrapped_text(t, murl, LK_CODE, 1, 0, 0, 0, -1);
        snprintf(t->status, sizeof(t->status), "Image viewer error: %s", errDetail[0] ? errDetail : "fetch failed");
    }

    doc_compute_layout(t);
}

/* ============================================================================
 * Live YouTube Engine (www.youtube.com Search, Thumbnails, Watch & Storyboard Cinema)
 * ============================================================================ */
typedef struct {
    char id[16];
    char title[72];
    char channel[40];
    char duration[16];
    char views[28];
} YT_VIDEO_ITEM;

static int yt_extract_quoted_after(const char* p, const char* limit, const char* needle, char* out, int cap)
{
    out[0] = '\0';
    int nlen = (int)strlen(needle);
    while (p + nlen < limit)
    {
        if (memcmp(p, needle, (size_t)nlen) == 0)
        {
            p += nlen;
            int o = 0;
            while (p < limit && *p && *p != '"' && o < cap - 1)
            {
                if (*p == '\\' && p + 1 < limit)
                {
                    p++;
                    if (*p == 'u' && p + 4 < limit)
                    {
                        int v = (hex_val(p[1]) << 12) | (hex_val(p[2]) << 8) | (hex_val(p[3]) << 4) | hex_val(p[4]);
                        if (v >= 32 && v < 127) out[o++] = (char)v;
                        else if (v == 0x26) out[o++] = '&';
                        else
                        {
                            unsigned short ek = jg_ucs_to_euckr((unsigned int)v);
                            if (ek && o + 2 < cap)
                            {
                                out[o++] = (char)((ek >> 8) & 0xFF);
                                out[o++] = (char)(ek & 0xFF);
                            }
                        }
                        p += 5; continue;
                    }
                    if (*p == 'n' || *p == 'r' || *p == 't') out[o++] = ' ';
                    else out[o++] = *p;
                    p++; continue;
                }
                if ((unsigned char)*p >= 0x20 && (unsigned char)*p < 0x7F) out[o++] = *p++;
                else if ((unsigned char)*p >= 0x80)
                {
                    char tmp[4]; int cons = 0;
                    int w = jg_utf8_step_to_euckr(p, (unsigned int)(limit - p), tmp, sizeof(tmp), &cons);
                    if (cons <= 0) cons = 1;
                    if (w > 0 && o + w < cap)
                    {
                        for (int k = 0; k < w; k++) out[o++] = tmp[k];
                    }
                    p += cons;
                }
                else p++;
            }
            out[o] = '\0';
            html_unescape_inplace(out);
            return (o > 0);
        }
        p++;
    }
    return 0;
}

static int parse_youtube_videos(const char* html, DWORD len, YT_VIDEO_ITEM* items, int maxItems)
{
    int count = 0;
    const char* end = html + len;
    const char* p = html;
    static const char kP1[] = "\"videoRenderer\":{\"videoId\":\"";
    static const char kP2[] = "\"compactVideoRenderer\":{\"videoId\":\"";
    int l1 = (int)sizeof(kP1) - 1;
    int l2 = (int)sizeof(kP2) - 1;

    while (p + 40 < end && count < maxItems)
    {
        int matchLen = 0;
        if (*p == '"')
        {
            if (p + l1 < end && memcmp(p, kP1, (size_t)l1) == 0) matchLen = l1;
            else if (p + l2 < end && memcmp(p, kP2, (size_t)l2) == 0) matchLen = l2;
        }
        if (matchLen > 0)
        {
            const char* idp = p + matchLen;
            char vid[16]; int vi = 0;
            while (idp + vi < end && idp[vi] != '"' && vi < 15) { vid[vi] = idp[vi]; vi++; }
            vid[vi] = '\0';
            if (vi == 11)
            {
                int dup = 0;
                for (int k = 0; k < count; k++) if (strcmp(items[k].id, vid) == 0) { dup = 1; break; }
                if (!dup)
                {
                    const char* winEnd = idp + 4096;
                    if (winEnd > end) winEnd = end;
                    YT_VIDEO_ITEM* it = &items[count];
                    memset(it, 0, sizeof(*it));
                    s_copy(it->id, vid, sizeof(it->id));

                    /* Title: try "title":{"runs":[{"text":" then "title":{"simpleText":" */
                    const char* tp = idp;
                    if (!yt_extract_quoted_after(tp, winEnd, "\"title\":{\"runs\":[{\"text\":\"", it->title, sizeof(it->title)))
                        yt_extract_quoted_after(tp, winEnd, "\"title\":{\"simpleText\":\"", it->title, sizeof(it->title));

                    /* Channel */
                    if (!yt_extract_quoted_after(tp, winEnd, "\"ownerText\":{\"runs\":[{\"text\":\"", it->channel, sizeof(it->channel)))
                        yt_extract_quoted_after(tp, winEnd, "\"longBylineText\":{\"runs\":[{\"text\":\"", it->channel, sizeof(it->channel));

                    /* Duration */
                    const char* lp = tp;
                    while (lp + 14 < winEnd)
                    {
                        if (memcmp(lp, "\"lengthText\":{", 14) == 0)
                        {
                            const char* le = lp + 300; if (le > winEnd) le = winEnd;
                            yt_extract_quoted_after(lp, le, "\"simpleText\":\"", it->duration, sizeof(it->duration));
                            break;
                        }
                        lp++;
                    }
                    /* Views */
                    const char* vp = tp;
                    while (vp + 22 < winEnd)
                    {
                        if (memcmp(vp, "\"shortViewCountText\":{", 22) == 0)
                        {
                            const char* ve = vp + 300; if (ve > winEnd) ve = winEnd;
                            yt_extract_quoted_after(vp, ve, "\"simpleText\":\"", it->views, sizeof(it->views));
                            break;
                        }
                        vp++;
                    }
                    if (!it->title[0]) snprintf(it->title, sizeof(it->title), "YouTube Video (%s)", vid);
                    if (!it->channel[0]) s_copy(it->channel, "YouTube", sizeof(it->channel));
                    count++;
                }
            }
            p = idp + vi;
            continue;
        }
        p++;
    }
    return count;
}

static int str_is_printable_ascii(const char* s)
{
    if (!s || !s[0]) return 0;
    for (int i = 0; s[i]; i++)
    {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c > 0x7E) return 0;
    }
    return 1;
}

static void yt_add_header_ui(TAB_STATE* t, const char* query)
{
    DOC_LINE* nav = doc_new_line(t, LK_NAV, 0, 0, 0, 0, -1, 0);
    if (nav)
    {
        LINE_BLD lb; memset(&lb, 0, sizeof(lb));
        const char* acctLbl = "Sign In";
        if (g_auth && wa_has_google_session(g_auth))
        {
            if (str_is_printable_ascii(g_auth->userName)) acctLbl = g_auth->userName;
            else if (str_is_printable_ascii(g_auth->userEmail)) acctLbl = g_auth->userEmail;
            else acctLbl = "Google ON";
        }
        const char* labels[] = { "YouTube", "Shorts", "My Subs", "Liked", "Playlists", "Nature 4K", "Music", acctLbl };
        const char* urls[]   = {
            "https://www.youtube.com/",
            "https://www.youtube.com/shorts",
            "about:yt-subs",
            "about:yt-liked",
            "about:yt-playlists",
            "https://www.youtube.com/results?search_query=nature+4k+video",
            "https://www.youtube.com/results?search_query=lofi+chill+music",
            "about:account"
        };
        for (int i = 0; i < 8; i++)
        {
            if (i > 0)
            {
                lb_append_char(&lb, ' ', 0, 0, 0, 0, -1);
                lb_append_char(&lb, '|', 0, 0, 0, 0, -1);
                lb_append_char(&lb, ' ', 0, 0, 0, 0, -1);
            }
            short lk = doc_add_link(t, urls[i]);
            DWORD fg = (i <= 1) ? RGB_W32(248, 113, 113)
                     : ((i == 7) ? ((g_auth && wa_has_google_session(g_auth)) ? RGB_W32(74, 222, 128) : RGB_W32(96, 165, 250)) : 0);
            BYTE fl = (i <= 1 || i == 7) ? (SF_BOLD | SF_HAS_FG) : 0;
            for (int k = 0; labels[i][k]; k++) lb_append_char(&lb, labels[i][k], fl, fg, 0, 0, lk);
        }
        memcpy(nav->text, lb.buf, (size_t)lb.len + 1);
        nav->spanCount = (BYTE)lb.spanCount;
        for (int k = 0; k < lb.spanCount; k++) nav->spans[k] = lb.spans[k];
    }

    if (t->formCount + 2 <= MAX_FORMS)
    {
        int fTxt = t->formCount++;
        DOC_FORM* ft = &t->forms[fTxt];
        memset(ft, 0, sizeof(*ft));
        ft->kind = FC_TEXT; ft->formGroup = 1;
        s_copy(ft->action, "https://www.youtube.com/results", MAX_URL);
        s_copy(ft->name, "search_query", 48);
        s_copy(ft->value, query ? query : "", 128);
        s_copy(ft->placeholder, "Search YouTube videos...", 48);
        DOC_LINE* l1 = doc_new_line(t, LK_FORM_CTRL, 0, 0, 0, 0, -1, 0);
        if (l1) l1->formIdx = (short)fTxt;

        int fSub = t->formCount++;
        DOC_FORM* fs = &t->forms[fSub];
        memset(fs, 0, sizeof(*fs));
        fs->kind = FC_SUBMIT; fs->formGroup = 1;
        s_copy(fs->action, "https://www.youtube.com/results", MAX_URL);
        s_copy(fs->label, "Search YouTube", 48);
        DOC_LINE* l2 = doc_new_line(t, LK_FORM_CTRL, 0, 0, 0, 0, -1, 0);
        if (l2) l2->formIdx = (short)fSub;
    }

    /* Modern YouTube Topic Filter Chips Row */
    DOC_LINE* chips = doc_new_line(t, LK_NAV, 0, 0, 0, 0, -1, 0);
    if (chips)
    {
        LINE_BLD cb; memset(&cb, 0, sizeof(cb));
        static const struct { const char* lbl; const char* url; } kChips[8] = {
            { "전체",      "https://www.youtube.com/" },
            { "인기 음악", "https://www.youtube.com/results?search_query=kpop+music+mv" },
            { "4K 자연",   "https://www.youtube.com/results?search_query=4k+nature+documentary" },
            { "실시간뉴스","https://www.youtube.com/results?search_query=korea+news+live" },
            { "한국 여행", "https://www.youtube.com/results?search_query=korea+travel+4k" },
            { "게임",      "https://www.youtube.com/results?search_query=gaming+highlights" },
            { "우주/과학", "https://www.youtube.com/results?search_query=nasa+space+4k" },
            { "코딩/테크", "https://www.youtube.com/results?search_query=programming+tech" }
        };
        for (int i = 0; i < 8; i++)
        {
            if (i > 0) naver_lb_u8(&cb, "   |   ", 0, 0, 0, 0, -1);
            short lk = doc_add_link(t, kChips[i].url);
            naver_lb_u8(&cb, kChips[i].lbl, (i == 0) ? (SF_BOLD | SF_HAS_FG) : SF_BOLD,
                        (i == 0) ? RGB_W32(239, 68, 68) : 0, 0, 0, lk);
        }
        memcpy(chips->text, cb.buf, (size_t)cb.len + 1);
        chips->spanCount = (BYTE)cb.spanCount;
        for (int k = 0; k < cb.spanCount; k++) chips->spans[k] = cb.spans[k];
    }
    doc_new_line(t, LK_HR, 0, 0, 0, 0, -1, 0);
}

static void yt_append_video_grid(TAB_STATE* t, const YT_VIDEO_ITEM* items, int count, int maxCards)
{
    if (count > maxCards) count = maxCards;
    int firstImg = t->imageCount;
    for (int i = 0; i < count && t->imageCount < MAX_IMAGES; i++)
    {
        int ii = t->imageCount++;
        DOC_IMAGE* im = &t->images[ii];
        memset(im, 0, sizeof(*im));
        snprintf(im->src, MAX_URL, "https://i.ytimg.com/vi/%s/mqdefault.jpg", items[i].id);
        char watchUrl[MAX_URL];
        snprintf(watchUrl, sizeof(watchUrl), "https://www.youtube.com/watch?v=%s", items[i].id);
        im->linkIdx = doc_add_link(t, watchUrl);
        if (items[i].duration[0])
            snprintf(im->alt, sizeof(im->alt), "[%s] %s", items[i].duration, items[i].title);
        else
            s_copy(im->alt, items[i].title, sizeof(im->alt));
    }

    int added = t->imageCount - firstImg;
    for (int i = 0; i < added; i += 4)
    {
        DOC_LINE* rln = doc_new_line(t, LK_IMG_ROW, 0, 0, 0, 0, -1, 0);
        if (!rln) break;
        rln->rowImgCount = 0;
        for (int c = 0; c < 4 && (i + c) < added; c++)
            rln->rowImgs[rln->rowImgCount++] = (short)(firstImg + i + c);
    }
    doc_compute_layout(t);

    /* Fetch real JPEG thumbnails from i.ytimg.com over TLS 1.3 with progressive repaint */
    for (int i = 0; i < added; i++)
    {
        int ii = firstImg + i;
        snprintf(t->status, sizeof(t->status), "YouTube: loading thumbnail %d/%d...", i + 1, added);
        load_inline_image(t, ii);
        if (t == g_tabs[g_activeTab] && ((i % 2) == 1 || i + 1 == added)) paint_all();
    }
}

/* ---------------------------------------------------------------------------
 * YouTube Shorts: list of upright videos, played one after the other
 * --------------------------------------------------------------------------- */
#define SH_MAX 200
static YT_VIDEO_ITEM* g_sh;          /* the list the player walks through */
static int            g_shCount;
static DWORD          g_shTick;      /* end of the last change of the video */

static int yt_id_ok(const char* s, const char* end)
{
    int i;
    if (s + 11 >= end) return 0;
    for (i = 0; i < 11; i++)
    {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-' || c == '_')) return 0;
    }
    return s[11] == '"' || s[11] == '?' || s[11] == '&' || s[11] == '\\';
}

static const char* yt_find(const char* p, const char* end, const char* needle)
{
    int n = (int)strlen(needle);
    for (; p + n <= end; p++) if (*p == *needle && memcmp(p, needle, (size_t)n) == 0) return p;
    return 0;
}

/* Finds Shorts in an answer of YouTube (page or JSON). Known forms: shortsLockupViewModel, reelItemRenderer,
 * a videoRenderer that leads to /shorts/, and the bare list of the player (reelWatchEndpoint). */
static int parse_youtube_shorts(const char* html, DWORD len, YT_VIDEO_ITEM* items, int have, int maxItems)
{
    static const char* const keys[4] = { "\"shortsLockupViewModel\":{", "\"reelItemRenderer\":{", "\"videoRenderer\":{\"videoId\":\"", "\"reelWatchEndpoint\":{\"videoId\":\"" };
    const char* end = html + len;
    const char* p = html;
    int count = have;
    while (p + 40 < end && count < maxItems)
    {
        int k, kl = 0;
        if (*p != '"') { p++; continue; }
        for (k = 0; k < 4; k++)
        {
            kl = (int)strlen(keys[k]);
            if (p + kl < end && memcmp(p, keys[k], (size_t)kl) == 0) break;
        }
        if (k == 4) { p++; continue; }

        /* Up to the next entry of the same kind, so nothing of a neighbour is taken */
        const char* q = p + kl;
        const char* lim = (end - q > 16000) ? q + 16000 : end;
        const char* nx = yt_find(q, lim, keys[k]);
        const char* id = 0;
        if (nx) lim = nx;
        if (k == 3) id = q;
        else
        {
            id = yt_find(q, lim, "\"/shorts/");
            if (id) id += 9;
            else if (k != 2)
            {
                id = yt_find(q, lim, "\"videoId\":\"");
                if (id) id += 11;
            }
        }
        p = q;
        if (!id || !yt_id_ok(id, end)) continue;
        if (k == 2 && memcmp(id, q, 11) != 0) continue;     /* an ordinary video, the address belongs to a neighbour */

        YT_VIDEO_ITEM it;
        memset(&it, 0, sizeof(it));
        memcpy(it.id, id, 11);
        int dup = 0;
        for (int i = 0; i < count; i++) if (strcmp(items[i].id, it.id) == 0) { dup = 1; break; }
        if (dup) continue;
        if (k == 0)
        {
            yt_extract_quoted_after(q, lim, "\"primaryText\":{\"content\":\"", it.title, sizeof(it.title));
            yt_extract_quoted_after(q, lim, "\"secondaryText\":{\"content\":\"", it.views, sizeof(it.views));
        }
        else if (k != 3)
        {
            if (!yt_extract_quoted_after(q, lim, "\"headline\":{\"simpleText\":\"", it.title, sizeof(it.title)) &&
                !yt_extract_quoted_after(q, lim, "\"headline\":{\"runs\":[{\"text\":\"", it.title, sizeof(it.title)))
                yt_extract_quoted_after(q, lim, "\"title\":{\"runs\":[{\"text\":\"", it.title, sizeof(it.title));
            yt_extract_quoted_after(q, lim, "\"viewCountText\":{\"simpleText\":\"", it.views, sizeof(it.views));
        }
        items[count++] = it;
    }
    return count - have;
}

static int sh_index(const char* vid)
{
    for (int i = 0; i < g_shCount; i++) if (strcmp(g_sh[i].id, vid) == 0) return i;
    return -1;
}

static void sh_set(const YT_VIDEO_ITEM* items, int count)
{
    if (!g_sh) g_sh = (YT_VIDEO_ITEM*)calloc(SH_MAX, sizeof(YT_VIDEO_ITEM));
    if (!g_sh) return;
    if (count > SH_MAX) count = SH_MAX;
    memcpy(g_sh, items, (size_t)count * sizeof(*items));
    g_shCount = count;
}

/* Search with the filter "Shorts". Adds to the list, returns how many. */
static int sh_search(const char* query, YT_VIDEO_ITEM* items, int have, int maxItems)
{
    char enc[256], url[MAX_URL];
    int n = 0;
    HTTP_RESP* r = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!r) return 0;
    url_encode(query, enc, sizeof(enc));
    snprintf(url, sizeof(url), "https://www.youtube.com/results?search_query=%s&sp=EgIQCQ%%253D%%253D", enc);
    if (http_fetch(url, 0, r, 12000) && r->body) n = parse_youtube_shorts((const char*)r->body, r->bodyLen, items, have, maxItems);
    if (r->body) free(r->body);
    free(r);
    return n;
}

/* More videos behind the end of the list: what YouTube suggests after this video, else a search */
static int sh_more(const char* vid)
{
    static const char* const topics[4] = { "\xEC\x87\xBC\xEC\xB8\xA0" /* Shorts, in Korean */, "shorts funny", "shorts animals", "shorts music" };
    static int s_topic;
    static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int n = 0, i, o = 0;
    if (!g_sh) sh_set(0, 0);
    if (!g_sh) return 0;
    if (g_shCount >= SH_MAX - 20)
    {
        memmove(g_sh, g_sh + SH_MAX / 2, (size_t)(g_shCount - SH_MAX / 2) * sizeof(*g_sh));
        g_shCount -= SH_MAX / 2;
    }
    HTTP_RESP* r = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (r && vid && strlen(vid) == 11)
    {
        /* Position in the feed: field 1 = video, the others as the web page sends them */
        BYTE raw[21];
        char seq[32], body[512];
        raw[0] = 0x0A; raw[1] = 11;
        memcpy(raw + 2, vid, 11);
        memcpy(raw + 13, "\x2A\x02\x18\x06\x50\x19\x68\x00", 8);
        for (i = 0; i < 21; i += 3)
        {
            unsigned v = ((unsigned)raw[i] << 16) | ((unsigned)raw[i + 1] << 8) | raw[i + 2];
            seq[o++] = b64[v >> 18]; seq[o++] = b64[(v >> 12) & 63]; seq[o++] = b64[(v >> 6) & 63]; seq[o++] = b64[v & 63];
        }
        seq[o] = '\0';
        snprintf(body, sizeof(body), "{\"context\":{\"client\":{\"clientName\":\"WEB\",\"clientVersion\":\"2.20250923.01.00\",\"hl\":\"ko\",\"gl\":\"KR\"}},\"sequenceParams\":\"%s\"}", seq);
        if (http_fetch_ex("https://www.youtube.com/youtubei/v1/reel/reel_watch_sequence?prettyPrint=false", body, "application/json", 0,
                          "X-YouTube-Client-Name: 1\r\nX-YouTube-Client-Version: 2.20250923.01.00\r\nOrigin: https://www.youtube.com\r\n", r, 8000) && r->body)
            n = parse_youtube_shorts((const char*)r->body, r->bodyLen, g_sh, g_shCount, SH_MAX);
        if (r->body) free(r->body);
    }
    if (r) free(r);
    for (i = 0; n == 0 && i < 4; i++, s_topic++) n = sh_search(topics[s_topic & 3], g_sh, g_shCount, SH_MAX);
    g_shCount += n;
    return n;
}

/* Cards with upright pictures. A click plays the video, the rest of the list follows. */
static void sh_append_shelf(TAB_STATE* t, const YT_VIDEO_ITEM* items, int count, int maxCards)
{
    int first = t->imageCount;
    if (count > maxCards) count = maxCards;
    for (int i = 0; i < count && t->imageCount < MAX_IMAGES; i++)
    {
        char u[96];
        DOC_IMAGE* im = &t->images[t->imageCount++];
        memset(im, 0, sizeof(*im));
        /* The page names an upright picture, but that one is WebP. The middle of this JPEG shows the same. */
        snprintf(im->src, MAX_URL, "https://i.ytimg.com/vi/%s/hqdefault.jpg", items[i].id);
        snprintf(u, sizeof(u), "https://www.youtube.com/shorts/%s", items[i].id);
        im->linkIdx = doc_add_link(t, u);
        s_copy(im->alt, items[i].title[0] ? items[i].title : "YouTube Shorts", sizeof(im->alt));
    }
    int added = t->imageCount - first;
    for (int i = 0; i < added; i += 6)
    {
        DOC_LINE* ln = doc_new_line(t, LK_IMG_ROW, 0, 0, 0, 0, -1, 0);
        if (!ln) break;
        ln->rowTall = 1;
        for (int c = 0; c < 6 && i + c < added; c++) ln->rowImgs[ln->rowImgCount++] = (short)(first + i + c);
    }
    doc_compute_layout(t);
    for (int i = 0; i < added; i++)
    {
        snprintf(t->status, sizeof(t->status), "YouTube Shorts: loading picture %d/%d...", i + 1, added);
        load_inline_image(t, first + i);
        if (t == g_tabs[g_activeTab] && ((i % 3) == 2 || i + 1 == added)) paint_all();
    }
}

static int yt_home_page(TAB_STATE* t);
static int yt_search_page(TAB_STATE* t, const char* query, const char* url);
static int yt_video_page(TAB_STATE* t, const char* vid, int q, int isShort);
static int yt_browse_page(TAB_STATE* t, const char* url);
static void yt_no_video(TAB_STATE* t, const char* why);
static void yt_title_late(TAB_STATE* t, const char* title);
static void load_youtube_search(TAB_STATE* t, const char* query, int isHome)
{
    const char* effQ = (query && query[0]) ? query : "blender 4k nature documentary";
    char dispQ[256];
    jg_utf8_to_euckr_copy(effQ, (int)strlen(effQ), dispQ, (int)sizeof(dispQ));
    char encQ[256]; url_encode(effQ, encQ, sizeof(encQ));
    char fetchUrl[MAX_URL], dispUrl[MAX_URL];
    snprintf(fetchUrl, sizeof(fetchUrl), "https://www.youtube.com/results?search_query=%s", encQ);
    if (isHome && (!query || !query[0])) s_copy(dispUrl, "https://www.youtube.com/", sizeof(dispUrl));
    else s_copy(dispUrl, fetchUrl, sizeof(dispUrl));

    s_copy(t->url, dispUrl, MAX_URL);
    if (isHome && (!query || !query[0])) s_copy(t->title, "YouTube", MAX_TITLE);
    else snprintf(t->title, MAX_TITLE, "YouTube: %s", dispQ);
    snprintf(t->status, sizeof(t->status), "Connecting to www.youtube.com (%s)...", dispQ);
    if (t == g_tabs[g_activeTab]) { sync_url_bar_from_active(); paint_all(); }
    if (isHome && !(query && query[0]) ? yt_home_page(t) : yt_search_page(t, effQ, fetchUrl)) return;

    HTTP_RESP* resp = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!resp) return;
    if (!http_fetch(fetchUrl, 0, resp, 12000) || !resp->body)
    {
        char err[768];
        snprintf(err, sizeof(err),
            "<html><head><title>YouTube Unavailable</title></head><body><h1>Unable to reach YouTube</h1>"
            "<blockquote>%s</blockquote><p><a href=\"about:home\">&larr; Start Page</a></p></body></html>",
            resp->errorMsg);
        load_virtual_html(t, dispUrl, err, resp->errorMsg);
        if (resp->body) free(resp->body);
        free(resp);
        return;
    }

    if (t->rawBody) free(t->rawBody);
    t->rawBody = resp->body; t->rawLen = resp->bodyLen;
    t->httpStatus = resp->statusCode;
    t->tlsVer = resp->tlsVer;
    s_copy(t->tlsInfo, resp->tlsInfo, sizeof(t->tlsInfo));
    s_copy(t->contentType, resp->contentType, sizeof(t->contentType));
    s_copy(t->headers, resp->headers, sizeof(t->headers));

    t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
    tab_free_images(t);
    if (t->video) wv_close(t->video);
    if (t->js) js_reset(t->js);
    t->jsConsoleOpen = 0;
    t->scrollY = 0;

    yt_add_header_ui(t, isHome ? "" : effQ);

    char hdr[MAX_LINE_TEXT];
    if (isHome && (!query || !query[0]))
        s_copy(hdr, "YouTube Featured Videos (Click any video thumbnail to Watch & Play!)", sizeof(hdr));
    else
        snprintf(hdr, sizeof(hdr), "YouTube Search Results for '%s' (Click any video to Watch!)", effQ);
    doc_add_simple(t, hdr, LK_H2, 0, 0, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);

    YT_VIDEO_ITEM* items = (YT_VIDEO_ITEM*)calloc(16, sizeof(YT_VIDEO_ITEM));
    int count = items ? parse_youtube_videos((const char*)t->rawBody, t->rawLen, items, 12) : 0;

    if (count > 0)
    {
        yt_append_video_grid(t, items, count, 12);
        {
            YT_VIDEO_ITEM* sh = (YT_VIDEO_ITEM*)calloc(24, sizeof(YT_VIDEO_ITEM));
            int sc = sh ? parse_youtube_shorts((const char*)t->rawBody, t->rawLen, sh, 0, 24) : 0;
            if (sh && sc < 3) sc += sh_search(isHome ? "\xEC\x87\xBC\xEC\xB8\xA0" : effQ, sh, sc, 24);
            if (sc > 0)
            {
                sh_set(sh, sc);
                doc_add_simple(t, "Shorts", LK_H3, 0, 0, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);
                sh_append_shelf(t, sh, sc, 6);
            }
            if (sh) free(sh);
        }
        doc_add_simple(t, "Video Index:", LK_H3, 0, 0, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);
        for (int i = 0; i < count; i++)
        {
            char watchUrl[MAX_URL];
            snprintf(watchUrl, sizeof(watchUrl), "https://www.youtube.com/watch?v=%s", items[i].id);
            short lk = doc_add_link(t, watchUrl);
            char row[MAX_LINE_TEXT];
            snprintf(row, sizeof(row), "%2d. [%s] %s  -  %s (%s)",
                     i + 1, items[i].duration[0] ? items[i].duration : "VID",
                     items[i].title, items[i].channel, items[i].views[0] ? items[i].views : "YouTube");
            doc_add_simple(t, row, LK_TEXT, 1, 0, 0, 0, 0, 0, 0, lk, -1, 0);
        }
        snprintf(t->status, sizeof(t->status), "%s | YouTube: %d videos loaded | Click any video to play!",
                 t->tlsInfo[0] ? t->tlsInfo : "HTTPS", count);
    }
    else
    {
        doc_add_simple(t, "No videos found in YouTube response. Try searching another keyword.", LK_QUOTE, 1, 0, 0, 0, 0, 0, 0, -1, -1, 0);
        snprintf(t->status, sizeof(t->status), "%s | YouTube: 0 videos parsed (%d B)", t->tlsInfo, (int)t->rawLen);
    }

    if (items) free(items);
    doc_compute_layout(t);
    free(resp);
}

/* A channel, a playlist or a feed: not the start page, a search or a video */
static int yt_is_browse(const char* url)
{
    const char* p = s_istrstr(url, "youtube.com/");
    if (!p) return 0;
    p += 12;
    return *p == '@' || s_istarts(p, "channel/") || s_istarts(p, "c/") || s_istarts(p, "user/") || s_istarts(p, "playlist?") || s_istarts(p, "feed/") || s_istarts(p, "hashtag/") || s_istarts(p, "gaming");
}

/* youtube.com/@name/shorts and /channel/ID/shorts: all Shorts of a channel */
static int load_youtube_channel_shorts(TAB_STATE* t, const char* url)
{
    const char* e = s_istrstr(url, "/shorts");
    if (!e || (e[7] && e[7] != '?' && e[7] != '/') || s_istrstr(url, "youtube.com/shorts")) return 0;
    HTTP_RESP* r = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    YT_VIDEO_ITEM* sh = (YT_VIDEO_ITEM*)calloc(48, sizeof(YT_VIDEO_ITEM));
    int n = 0;
    char name[128];
    if (r && sh)
    {
        name[0] = '\0';
        if (http_fetch(url, 0, r, 12000) && r->body)
        {
            const char* b = (const char*)r->body;
            n = parse_youtube_shorts(b, r->bodyLen, sh, 0, 48);
            yt_extract_quoted_after(b, b + r->bodyLen, "\"channelMetadataRenderer\":{\"title\":\"", name, sizeof(name));
        }
        if (r->body) free(r->body);
    }
    if (n > 0)
    {
        t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
        tab_free_images(t);
        if (t->video) wv_close(t->video);
        if (t->js) js_reset(t->js);
        t->scrollY = 0;
        s_copy(t->url, url, MAX_URL);
        snprintf(t->title, MAX_TITLE, "%s - Shorts", name[0] ? name : "YouTube");
        sh_set(sh, n);
        yt_add_header_ui(t, "");
        doc_add_simple(t, t->title, LK_H2, 0, 0, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);
        sh_append_shelf(t, sh, n, 24);
        snprintf(t->status, sizeof(t->status), "YouTube: %d Shorts", n);
    }
    if (r) free(r);
    if (sh) free(sh);
    return n > 0;
}

static int yt_build_storyboard_url(const char* base, int lvlIdx, const char* namePat,
                                   int sheetIdx, const char* sigh, char* out, int cap)
{
    /* Expand namePat replacing "$M" with sheetIdx */
    char expName[48]; int ni = 0;
    for (int i = 0; namePat[i] && ni < (int)sizeof(expName) - 8; i++)
    {
        if (namePat[i] == '$' && namePat[i + 1] == 'M')
        {
            ni += snprintf(expName + ni, sizeof(expName) - (size_t)ni, "%d", sheetIdx);
            i++;
        }
        else expName[ni++] = namePat[i];
    }
    expName[ni] = '\0';

    int o = 0;
    for (int i = 0; base[i] && o < cap - 32; i++)
    {
        if (base[i] == '$' && base[i + 1] == 'L')
        {
            o += snprintf(out + o, (size_t)(cap - o), "%d", lvlIdx);
            i++;
        }
        else if (base[i] == '$' && base[i + 1] == 'N')
        {
            o += snprintf(out + o, (size_t)(cap - o), "%s", expName);
            i++;
        }
        else out[o++] = base[i];
    }
    out[o] = '\0';
    if (sigh && sigh[0])
    {
        char sep = strchr(out, '?') ? '&' : '?';
        snprintf(out + o, (size_t)(cap - o), "%csigh=%s", sep, sigh);
    }
    return (out[0] != '\0');
}

static const char* YT_VR_UA       = "com.google.android.apps.youtube.vr.oculus/1.61.48 (Linux; U; Android 12L; eureka-user Build/SQ3A.220605.009.A1) gzip";
static const char* YT_VR_HDR      = "X-YouTube-Client-Name: 28\r\nX-YouTube-Client-Version: 1.61.48\r\n";
static const char* YT_VISIONOS_UA = "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.5 Safari/605.1.15";
static const char* YT_VISIONOS_HDR= "X-YouTube-Client-Name: 101\r\nX-YouTube-Client-Version: 0.1\r\n";
static const char* YT_TV_UA       = "Mozilla/5.0 (SMART-TV; LINUX; Tizen 6.5) AppleWebKit/537.36 (KHTML, like Gecko) 85.0.4183.93/6.5 TV Safari/537.36";
static const char* YT_TV_HDR      = "X-YouTube-Client-Name: 7\r\nX-YouTube-Client-Version: 7.20250923.13.00\r\n";
static const char* YT_IOS_UA      = "com.google.ios.youtube/20.10.4 (iPhone16,2; U; CPU iOS 18_3_2 like Mac OS X;)";
static const char* YT_IOS_HDR     = "X-YouTube-Client-Name: 5\r\nX-YouTube-Client-Version: 20.10.4\r\n";
static const char* g_ytStreamUA   = "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.5 Safari/605.1.15";
static char        g_ytVisitorData[640] = "";
static DWORD       g_ytVisitorTick = 0;

/* Persistent HTTP/1.1 Keep-Alive TLS connection cache for YouTube googlevideo.com DASH segments.
 * Protected by atomic g_ytKaLock so background prefetch thread and main UI thread NEVER race! */
static volatile int g_ytKaLock = 0;
static int       g_ytKaFd = -1;
static TLS_CONN* g_ytKaTls = 0;
static char      g_ytKaHost[128] = "";
static WORD      g_ytKaPort = 0;
static DWORD     g_ytKaLastTick = 0;
static int       g_ytLastHttpStatus = 0;

static void yt_ka_close_locked(void)
{
    if (g_ytKaTls) { tls_close(g_ytKaTls); g_ytKaTls = 0; }
    if (g_ytKaFd >= 0) { closesocket(g_ytKaFd); g_ytKaFd = -1; }
    g_ytKaHost[0] = '\0';
    g_ytKaPort = 0;
}

static void yt_ka_close(void)
{
    int guard = 0;
    while (__sync_lock_test_and_set(&g_ytKaLock, 1) != 0)
    {
        if (++guard > 400) return;
        Sleep(5);
    }
    yt_ka_close_locked();
    __sync_lock_release(&g_ytKaLock);
}

extern volatile int g_wvFetchCancel;

/* outNeedFallback = 3: the connection broke, outBuf/outLen hold the part that arrived */
static int yt_ka_fetch_once_locked(const char* url, unsigned char** outBuf, unsigned int* outLen, int* outNeedFallback)
{
    *outNeedFallback = 0;
    g_ytLastHttpStatus = 0;
    int isHttps = 0;
    WORD port = 443;
    char host[128];
    char* path = (char*)malloc(8192);
    if (!path) return 0;
    if (!parse_url(url, &isHttps, host, sizeof(host), &port, path, 8192) || !isHttps)
    {
        free(path);
        *outNeedFallback = 1;
        return 0;
    }

    DWORD nowTick = GetTickCount();
    if (!g_ytKaTls || g_ytKaFd < 0 ||
        !s_ieq(g_ytKaHost, host) || g_ytKaPort != port ||
        (nowTick - g_ytKaLastTick) > 25000U)
    {
        yt_ka_close_locked();
        DWORD ip4 = inet_addr(host);
        if (ip4 == 0xFFFFFFFFU)
        {
            HOSTENT* he = gethostbyname(host);
            if (!he || !he->h_addr_list || !he->h_addr_list[0]) { free(path); return 0; }
            memcpy(&ip4, he->h_addr_list[0], 4);
        }
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) { free(path); return 0; }
        SOCKADDR_IN sa;
        memset(&sa, 0, sizeof(sa));
        sa.sin_family = AF_INET;
        sa.sin_port = htons(port);
        sa.sin_addr = ip4;
        if (connect(fd, &sa, (int)sizeof(sa)) != 0)
        {
            closesocket(fd);
            free(path);
            return 0;
        }
        DWORD nb = 1;
        ioctlsocket(fd, (int)FIONBIO, &nb);
        g_ytKaFd = fd;
        char errTmp[96];
        TLS_IO io = { ws_tls_send, ws_tls_recv, ws_tls_tick, (void*)(long long)g_ytKaFd };
        g_ytKaTls = tls_connect(&io, host, 10000, errTmp, sizeof(errTmp));
        if (!g_ytKaTls)
        {
            closesocket(g_ytKaFd);
            g_ytKaFd = -1;
            free(path);
            return 0;
        }
        s_copy(g_ytKaHost, host, sizeof(g_ytKaHost));
        g_ytKaPort = port;
    }

    char* req = (char*)malloc(3072);
    if (!req) { free(path); return 0; }
    int reqLen = snprintf(req, 3072,
        "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: %s\r\nAccept: */*\r\nConnection: keep-alive\r\n\r\n",
        path, host, g_ytStreamUA);
    free(path);

    if (tls_write(g_ytKaTls, (const tls_u8*)req, reqLen) != reqLen)
    {
        free(req);
        yt_ka_close_locked();
        return 0;
    }
    free(req);

    /* Read HTTP response headers first (tight 5s timeout detects stale Keep-Alive quickly) */
    BYTE hdrBuf[4096];
    DWORD hdrTotal = 0, hdrEnd = 0;
    DWORD t0 = GetTickCount();
    while (hdrTotal < sizeof(hdrBuf) - 1 && hdrEnd == 0)
    {
        DWORD el = GetTickCount() - t0;
        if (el >= 5000U) break;
        int r = tls_read(g_ytKaTls, hdrBuf + hdrTotal, (int)(sizeof(hdrBuf) - 1 - hdrTotal), 5000U - el);
        if (r <= 0) break;
        hdrTotal += (DWORD)r;
        hdrBuf[hdrTotal] = '\0';
        for (DWORD i = 0; i + 3 < hdrTotal; i++)
        {
            if (hdrBuf[i] == '\r' && hdrBuf[i + 1] == '\n' && hdrBuf[i + 2] == '\r' && hdrBuf[i + 3] == '\n')
            {
                hdrEnd = i + 4;
                break;
            }
        }
    }
    if (hdrEnd == 0) { yt_ka_close_locked(); return 0; }

    /* Parse status code, Content-Length, and Connection: close */
    int statusCode = 0, contentLen = -1, serverClose = 0;
    const char* sp = strchr((const char*)hdrBuf, ' ');
    if (sp) statusCode = atoi(sp + 1);
    g_ytLastHttpStatus = statusCode;
    for (DWORD j = 0; j < hdrEnd; j++)
    {
        if (j == 0 || hdrBuf[j - 1] == '\n')
        {
            const char* ln = (const char*)(hdrBuf + j);
            if (s_istarts(ln, "Content-Length:"))
            {
                const char* vp = ln + 15;
                while (*vp == ' ' || *vp == '\t') vp++;
                contentLen = atoi(vp);
            }
            else if (s_istarts(ln, "Connection:"))
            {
                const char* vp = ln + 11;
                while (*vp == ' ' || *vp == '\t') vp++;
                if (s_istarts(vp, "close")) serverClose = 1;
            }
        }
    }

    if ((statusCode != 200 && statusCode != 206) || contentLen <= 0 || (DWORD)contentLen > HTTP_MAX_BODY)
    {
        yt_ka_close_locked();
        if (statusCode == 301 || statusCode == 302 || statusCode == 303 || statusCode == 307 || statusCode == 308)
            *outNeedFallback = 1;
        else if (statusCode == 403 || statusCode == 404 || statusCode == 410)
            *outNeedFallback = 2; /* Hard HTTP error: skip redundant retries and let player refresh URL */
        return 0;
    }

    /* Single exact-size allocation for the DASH segment body (zero realloc copies!) */
    unsigned char* body = (unsigned char*)malloc((DWORD)contentLen + 1);
    if (!body) { yt_ka_close_locked(); return 0; }

    DWORD got = hdrTotal - hdrEnd;
    if (got > (DWORD)contentLen) got = (DWORD)contentLen;
    if (got > 0) memcpy(body, hdrBuf + hdrEnd, got);

    DWORD lastProgTick = t0;
    while (got < (DWORD)contentLen)
    {
        DWORD now = GetTickCount();
        DWORD el = now - t0;
        DWORD idle = now - lastProgTick;
        if (idle >= 5000U || el >= 28000U || g_wvFetchCancel) break;
        DWORD rem = 5000U - idle;
        if (28000U - el < rem) rem = 28000U - el;
        if (rem > 3500U) rem = 3500U;
        int r = tls_read(g_ytKaTls, body + got, (int)((DWORD)contentLen - got), rem);
        if (r <= 0) break;
        got += (DWORD)r;
        lastProgTick = GetTickCount();
    }

    if (got < (DWORD)contentLen)
    {
        yt_ka_close_locked();
        if (got == 0) { free(body); return 0; }
        *outBuf = body;
        *outLen = got;
        *outNeedFallback = 3;
        return 0;
    }

    body[got] = '\0';
    g_ytKaLastTick = GetTickCount();
    if (serverClose) yt_ka_close_locked();

    *outBuf = body;
    *outLen = got;
    return 1;
}

static void yt_dbg_log(const char* msg)
{
    if (!msg || !msg[0]) return;
    static char s_logPath[64] = "";
    static char s_logBuf[4096];
    static int  s_logLen = 0;
    if (!s_logPath[0])
    {
        static const char* drives = "FDEC";
        for (int i = 0; i < 4; i++)
        {
            char testp[64];
            snprintf(testp, sizeof(testp), "%c:/WinApps/webbrowser/webbrowser.exe", drives[i]);
            HANDLE ht = CreateFileA(testp, GENERIC_READ, 1, 0, OPEN_EXISTING, 0, 0);
            if (ht && ht != INVALID_HANDLE_VALUE)
            {
                CloseHandle(ht);
                snprintf(s_logPath, sizeof(s_logPath), "%c:/WinApps/webbrowser/yt_dbg.log", drives[i]);
                break;
            }
        }
        if (!s_logPath[0]) s_copy(s_logPath, "F:/WinApps/webbrowser/yt_dbg.log", sizeof(s_logPath));
    }
    int ml = (int)strlen(msg);
    if (s_logLen + ml >= (int)sizeof(s_logBuf) - 1) s_logLen = 0;
    memcpy(s_logBuf + s_logLen, msg, (size_t)ml);
    s_logLen += ml;
    s_logBuf[s_logLen] = '\0';
    HANDLE h = CreateFileA(s_logPath, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    if (h && h != INVALID_HANDLE_VALUE)
    {
        DWORD wr = 0;
        WriteFile(h, s_logBuf, (DWORD)s_logLen, &wr, 0);
        CloseHandle(h);
    }
}

static int yt_fetch_piece(void* ctx, int* outPartial, const char* url,
                             unsigned long long rangeStart, unsigned long long rangeEnd,
                             unsigned char** outBuf, unsigned int* outLen)
{
    (void)ctx;
    *outPartial = 0;
    *outBuf = 0;
    *outLen = 0;
    char* rurl = (char*)malloc(8192);
    if (!rurl) return 0;
    snprintf(rurl, 8192, "%s&range=%llu-%llu", url, rangeStart, rangeEnd);

    /* Fast path: reuse persistent Keep-Alive TLS connection if lock is free (zero thread race!) */
    int needFb = 0;
    int kaTried = 0;
    if (__sync_lock_test_and_set(&g_ytKaLock, 1) == 0)
    {
        kaTried = 1;
        int hadKa = (g_ytKaTls != 0 && g_ytKaFd >= 0);
        int maxAtt = hadKa ? 2 : 1;
        for (int attempt = 0; attempt < maxAtt; attempt++)
        {
            if (yt_ka_fetch_once_locked(rurl, outBuf, outLen, &needFb))
            {
                __sync_lock_release(&g_ytKaLock);
                free(rurl);
                return 1;
            }
            if (needFb != 0) break;
        }
        __sync_lock_release(&g_ytKaLock);
        if (needFb == 3)
        {
            *outPartial = 1;
            free(rurl);
            return 1;
        }
        if (g_wvFetchCancel) { free(rurl); return 0; }
        if (needFb == 2)
        {
            /* Hard HTTP 403/404/410: fail fast so web_video.c can refresh URLs immediately */
            char dmsg[160];
            snprintf(dmsg, sizeof(dmsg), "[YT] range FAIL (KA fast) http=%d range=%llu-%llu\n",
                     g_ytLastHttpStatus, rangeStart, rangeEnd);
            yt_dbg_log(dmsg);
            free(rurl);
            return 0;
        }
    }

    /* Independent single-shot fallback path (handles concurrent thread, 302 redirects, chunked) */
    HTTP_RESP* sr = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    int ok = 0;
    int fbStatus = 0;
    unsigned int fbLen = 0;
    if (sr)
    {
        memset(sr, 0, sizeof(HTTP_RESP));
        if (http_fetch_once_ex(rurl, 0, 0, g_ytStreamUA, 0, sr, 14000) && sr->body && sr->bodyLen > 0 &&
            (sr->statusCode == 200 || sr->statusCode == 206))
        {
            *outBuf = sr->body;
            *outLen = sr->bodyLen;
            *outPartial = sr->incomplete;
            sr->body = 0;
            ok = 1;
        }
        fbStatus = sr->statusCode;
        fbLen = sr->bodyLen;
        if (sr->statusCode > 0) g_ytLastHttpStatus = sr->statusCode;
        if (sr->body) free(sr->body);
        free(sr);
    }
    if (!ok)
    {
        char dmsg[192];
        snprintf(dmsg, sizeof(dmsg), "[YT] range FAIL http=%d last=%d len=%u ka=%d fb=%d range=%llu-%llu\n",
                 fbStatus, g_ytLastHttpStatus, fbLen, kaTried, needFb, rangeStart, rangeEnd);
        yt_dbg_log(dmsg);
    }
    if (ok && *outBuf && *outLen >= 16)
    {
        unsigned char* b = *outBuf;
        int isMp4 = (memcmp(b + 4, "ftyp", 4) == 0 || memcmp(b + 4, "styp", 4) == 0 ||
                     memcmp(b + 4, "moof", 4) == 0 || memcmp(b + 4, "sidx", 4) == 0);
        if (!isMp4 && (b[0] == YT_UMP_MEDIA_HEADER || b[0] == YT_UMP_MEDIA ||
                       b[0] == YT_UMP_STREAM_PROTECTION_STATUS))
        {
            yt_u8* raw = 0;
            yt_u32 rlen = 0, prot = 0;
            if (yt_ump_extract_media(b, *outLen, &raw, &rlen, &prot) && raw && rlen > 16)
            {
                free(*outBuf);
                *outBuf = raw;
                *outLen = rlen;
            }
            else if (raw) free(raw);
        }
    }
    free(rurl);
    return ok;
}

/* Gets a range of a stream. When the connection breaks, continues behind the part that already
 * arrived instead of starting over: a segment of a 1080p video is about 2MB. */
static int yt_fetch_range_cb(void* ctx, const char* url,
                             unsigned long long rangeStart, unsigned long long rangeEnd,
                             unsigned char** outBuf, unsigned int* outLen)
{
    if (!url || !url[0] || !outBuf || !outLen || rangeEnd < rangeStart) return 0;
    unsigned int want = (unsigned int)(rangeEnd - rangeStart + 1ULL), have = 0;
    unsigned char* all = 0;
    int stuck = 0;
    DWORD t0 = GetTickCount();

    *outBuf = 0;
    *outLen = 0;
    while (stuck < 3 && !g_wvFetchCancel && GetTickCount() - t0 < 60000U)
    {
        unsigned char* part = 0;
        unsigned int n = 0;
        int partial = 0;
        if (!yt_fetch_piece(ctx, &partial, url, rangeStart + have, rangeEnd, &part, &n) || !part || n == 0)
        {
            if (part) free(part);
            if (have == 0 || g_ytLastHttpStatus >= 400) break;
            stuck++;
            Sleep(300);
            continue;
        }
        if (have == 0 && !partial) { *outBuf = part; *outLen = n; return 1; }
        /* Only plain MP4 data can be put together from pieces */
        if (have == 0 && (n < 8 || (memcmp(part + 4, "ftyp", 4) != 0 && memcmp(part + 4, "styp", 4) != 0 &&
                                    memcmp(part + 4, "moof", 4) != 0 && memcmp(part + 4, "sidx", 4) != 0)))
        {
            free(part);
            stuck++;
            continue;
        }
        if (!all) all = (unsigned char*)malloc(want + 1);
        if (!all) { free(part); break; }
        if (n > want - have) n = want - have;
        memcpy(all + have, part, n);
        free(part);
        have += n;
        stuck = 0;
        if (have == want)
        {
            all[have] = '\0';
            *outBuf = all;
            *outLen = have;
            return 1;
        }
    }
    if (all) free(all);
    return 0;
}

static void yt_status_cb(void* ctx, const char* msg)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    if (!t || !msg) return;
    s_copy(t->status, msg, sizeof(t->status));
    if (t == g_tabs[g_activeTab]) paint_all();
}

/* Parse a single adaptiveFormat JSON entry for target itag (e.g. 134=360p, 133=240p, 160=144p, 140=AAC) */
static char g_ytSigHelper[4096] = "";
static char g_ytSigFn[32] = "";
static char g_ytSabrUrl[2048] = "";

static int yt_extract_adaptive_itag(const char* json, const char* end, int targetItag,
                                    char* outUrl, int urlCap,
                                    unsigned int* outIdxEnd, int* outW, int* outH, int* outFps)
{
    char key[32];
    snprintf(key, sizeof(key), "\"itag\":%d,", targetItag);
    const char* p = json;
    while (p < end)
    {
        const char* hit = strstr(p, key);
        if (!hit || hit >= end) return 0;
        const char* objEnd = hit + 3072;
        if (objEnd > end) objEnd = end;
        /* Limit search to the current format object (stops at next "itag":) */
        const char* nextItag = strstr(hit + 8, "\"itag\":");
        if (nextItag && nextItag < objEnd) objEnd = nextItag;

        char urlBuf[2048];
        urlBuf[0] = '\0';
        int haveUrl = (yt_extract_quoted_after(hit, objEnd, "\"url\":\"", urlBuf, sizeof(urlBuf)) && urlBuf[0]);
        if (!haveUrl && g_ytSigHelper[0] && g_ytSigFn[0])
        {
            char ciphBuf[2048];
            if ((yt_extract_quoted_after(hit, objEnd, "\"signatureCipher\":\"", ciphBuf, sizeof(ciphBuf)) ||
                 yt_extract_quoted_after(hit, objEnd, "\"cipher\":\"", ciphBuf, sizeof(ciphBuf))) && ciphBuf[0])
            {
                haveUrl = yt_decode_signature_cipher(ciphBuf, g_ytSigHelper, g_ytSigFn, urlBuf, (int)sizeof(urlBuf));
            }
        }
        if (haveUrl)
        {
            const char* ir = strstr(hit, "\"indexRange\":{");
            unsigned int idxEnd = 0;
            if (ir && ir < objEnd)
            {
                char numBuf[32];
                if (yt_extract_quoted_after(ir, objEnd, "\"end\":\"", numBuf, sizeof(numBuf)))
                    idxEnd = (unsigned int)atoi(numBuf);
            }
            if (idxEnd >= 64)
            {
                s_copy(outUrl, urlBuf, urlCap);
                *outIdxEnd = idxEnd;
                if (outW)
                {
                    const char* wp = strstr(hit, "\"width\":");
                    *outW = (wp && wp < objEnd) ? atoi(wp + 8) : 0;
                }
                if (outH)
                {
                    const char* hp = strstr(hit, "\"height\":");
                    *outH = (hp && hp < objEnd) ? atoi(hp + 9) : 0;
                }
                if (outFps)
                {
                    const char* fp = strstr(hit, "\"fps\":");
                    *outFps = (fp && fp < objEnd) ? atoi(fp + 6) : 30;
                }
                return 1;
            }
        }
        p = hit + 8;
    }
    return 0;
}

/* Multi-client Innertube query: tries unrestricted full-length clients first
 * (VISIONOS -> authenticated TVHTML5 -> IOS -> VR) to support up to 4K H.264 + AAC */
static int yt_extract_best_avc_adaptive(const char* json, const char* end, int maxH,
                                        char* outUrl, int urlCap,
                                        unsigned int* outIdxEnd, int* outW, int* outH, int* outFps)
{
    int bestH = 0, bestFps = 0, found = 0;
    const char* p = json;
    while (p < end)
    {
        const char* hit = strstr(p, "\"itag\":");
        if (!hit || hit >= end) break;
        const char* objEnd = hit + 3072;
        if (objEnd > end) objEnd = end;
        const char* nextItag = strstr(hit + 8, "\"itag\":");
        if (nextItag && nextItag < objEnd) objEnd = nextItag;

        const char* mp = strstr(hit, "\"mimeType\":");
        int isAvc = (mp && mp < objEnd && strstr(mp, "video/mp4") && strstr(mp, "video/mp4") < objEnd &&
                     strstr(mp, "avc1") && strstr(mp, "avc1") < objEnd);
        if (isAvc)
        {
            const char* hp = strstr(hit, "\"height\":");
            int h = (hp && hp < objEnd) ? atoi(hp + 9) : 0;
            if (h > 0 && h <= maxH && h >= bestH)
            {
                const char* fp = strstr(hit, "\"fps\":");
                int fps = (fp && fp < objEnd) ? atoi(fp + 6) : 30;
                if (h > bestH || fps > bestFps)
                {
                    char urlBuf[2048]; urlBuf[0] = '\0';
                    int haveUrl = (yt_extract_quoted_after(hit, objEnd, "\"url\":\"", urlBuf, sizeof(urlBuf)) && urlBuf[0]);
                    if (!haveUrl && g_ytSigHelper[0] && g_ytSigFn[0])
                    {
                        char ciphBuf[2048];
                        if ((yt_extract_quoted_after(hit, objEnd, "\"signatureCipher\":\"", ciphBuf, sizeof(ciphBuf)) ||
                             yt_extract_quoted_after(hit, objEnd, "\"cipher\":\"", ciphBuf, sizeof(ciphBuf))) && ciphBuf[0])
                            haveUrl = yt_decode_signature_cipher(ciphBuf, g_ytSigHelper, g_ytSigFn, urlBuf, (int)sizeof(urlBuf));
                    }
                    if (haveUrl)
                    {
                        const char* ir = strstr(hit, "\"indexRange\":{");
                        unsigned int idxEnd = 0;
                        if (ir && ir < objEnd)
                        {
                            char numBuf[32];
                            if (yt_extract_quoted_after(ir, objEnd, "\"end\":\"", numBuf, sizeof(numBuf)))
                                idxEnd = (unsigned int)atoi(numBuf);
                        }
                        if (idxEnd >= 64)
                        {
                            const char* wp = strstr(hit, "\"width\":");
                            s_copy(outUrl, urlBuf, urlCap);
                            *outIdxEnd = idxEnd;
                            if (outW) *outW = (wp && wp < objEnd) ? atoi(wp + 8) : 0;
                            if (outH) *outH = h;
                            if (outFps) *outFps = fps;
                            bestH = h; bestFps = fps; found = 1;
                        }
                    }
                }
            }
        }
        p = hit + 8;
    }
    return found;
}

static int yt_load_po_token(char* out, int cap)
{
    static int s_checked = 0;
    static int s_has = 0;
    static char s_cached[512];
    if (!out || cap < 24) return 0;
    out[0] = '\0';
    if (s_checked)
    {
        if (s_has) { s_copy(out, s_cached, cap); return 1; }
        return 0;
    }
    s_checked = 1;
    static const char* drives = "FDEC";
    for (int pass = 0; pass < 2; pass++)
    {
        for (int i = 0; i < 4; i++)
        {
            char p[80];
            const char* sub = (pass == 0) ? "webbrowser/" : "";
            snprintf(p, sizeof(p), "%c:/WinApps/%spo_token.cfg", drives[i], sub);
            HANDLE h = CreateFileA(p, GENERIC_READ, 1, 0, OPEN_EXISTING, 0, 0);
        if (h && h != INVALID_HANDLE_VALUE)
        {
            char buf[512];
            DWORD rd = 0;
            memset(buf, 0, sizeof(buf));
            ReadFile(h, buf, sizeof(buf) - 1, &rd, 0);
            CloseHandle(h);
            int n = 0;
            while (buf[n] == ' ' || buf[n] == '\t' || buf[n] == '\r' || buf[n] == '\n') n++;
            int o = 0;
            while (buf[n] && buf[n] != '\r' && buf[n] != '\n' && buf[n] != ' ' && buf[n] != '\t' && o < cap - 1)
                out[o++] = buf[n++];
            out[o] = '\0';
            if (o >= 24 && !s_istarts(out, "PASTE_"))
            {
                s_copy(s_cached, out, sizeof(s_cached));
                s_has = 1;
                return 1;
            }
            out[0] = '\0';
        }
    }
    }
    return 0;
}

static void yt_append_pot(char* url, int cap, const char* pot)
{
    if (!url || !url[0] || !pot || !pot[0] || strstr(url, "pot=")) return;
    int len = (int)strlen(url);
    int need = (int)strlen(pot) + 6;
    if (len + need < cap)
        snprintf(url + len, (size_t)(cap - len), "%cpot=%s", strchr(url, '?') ? '&' : '?', pot);
}

static int yt_is_vdata_char(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '%' || c == '=';
}

static const char* yt_ensure_visitor_data(int forceRefresh)
{
    DWORD now = GetTickCount();
    if (!forceRefresh && g_ytVisitorData[0] && (now - g_ytVisitorTick) < 1800000U)
        return g_ytVisitorData;

    HTTP_RESP* vr = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!vr) return g_ytVisitorData;
    if (http_fetch_ex("https://www.youtube.com/sw.js_data", 0, 0,
                      YT_VISIONOS_UA, "X-YouTube-Client-Name: 101\r\n", vr, 8000)
        && vr->body && vr->bodyLen > 32)
    {
        const char* p = (const char*)vr->body;
        const char* end = p + vr->bodyLen;
        while (p + 16 < end)
        {
            const char* hit = strstr(p, "\"Cg");
            if (!hit || hit >= end) break;
            const char* s = hit + 1;
            const char* q = s;
            while (q < end && yt_is_vdata_char(*q)) q++;
            int len = (int)(q - s);
            if (q < end && *q == '"' && len >= 20 && len < (int)sizeof(g_ytVisitorData) - 1)
            {
                memcpy(g_ytVisitorData, s, (size_t)len);
                g_ytVisitorData[len] = '\0';
                g_ytVisitorTick = now;
                break;
            }
            p = hit + 3;
        }
    }
    if (vr->body) free(vr->body);
    free(vr);
    return g_ytVisitorData;
}

static int  g_ytFirstClient = 0;        /* the query starts with this client */
static int  g_ytUsedClient = -1;        /* the client that gave the streams, -1 none */
static char g_ytWhy[200] = "";          /* why there is no video, for the page */

static int yt_query_player_streams(const char* vid, int prefQuality,
                                   char* vUrl, int vCap, unsigned int* vIdxEnd, int* vW, int* vH, int* vFps,
                                   char* aUrl, int aCap, unsigned int* aIdxEnd,
                                   char* vTitle, int titleCap, char* vAuthor, int authCap,
                                   char* vLenStr, int lenCap, char* vViews, int viewsCap,
                                   char* vDesc, int descCap,
                                   const char** outClientTag, TAB_STATE* t)
{
    if (!vid || !vid[0] || !vUrl || !aUrl) return 0;
    vUrl[0] = '\0'; aUrl[0] = '\0';
    if (vIdxEnd) *vIdxEnd = 0;
    if (aIdxEnd) *aIdxEnd = 0;
    if (outClientTag) *outClientTag = "";

    typedef struct {
        const char* tag;
        const char* ua;
        const char* hdr;
        int         needCookies;
    } YT_CLIENT_SPEC;

    /* VisionOS + visitorData FIRST: verified unrestricted full-length HTTP 200/206 Range
     * across multi-hour 720p/1080p H.264 + AAC streams with zero cookies and zero relay! */
    const YT_CLIENT_SPEC clients[4] = {
        { "VisionOS", YT_VISIONOS_UA, YT_VISIONOS_HDR, 0 },
        { "TV",       YT_TV_UA,       YT_TV_HDR,       1 },
        { "iOS",      YT_IOS_UA,      YT_IOS_HDR,      0 },
        { "VR",       YT_VR_UA,       YT_VR_HDR,       0 },
    };

    const char* vdata = yt_ensure_visitor_data(0);
    char vdJson[700];
    if (vdata && vdata[0])
        snprintf(vdJson, sizeof(vdJson), ",\"visitorData\":\"%s\"", vdata);
    else
        vdJson[0] = '\0';

    char poToken[512];
    int hasPoToken = yt_load_po_token(poToken, (int)sizeof(poToken));
    char sidJson[600];
    if (hasPoToken)
        snprintf(sidJson, sizeof(sidJson), ",\"serviceIntegrityDimensions\":{\"poToken\":\"%s\"}", poToken);
    else
        sidJson[0] = '\0';

    HTTP_RESP* apiResp = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!apiResp) return 0;

    int pq = (prefQuality > 0) ? prefQuality : 720;
    int gotAny = 0;
    g_ytUsedClient = -1;
    g_ytBot = 0;

    for (int ci = g_ytFirstClient; ci < 4; ci++)
    {
        if (clients[ci].needCookies && (!g_auth || !g_auth->cookieSignedIn))
            continue;

        char postJson[2304];
        char reqHdr[960];
        if (vdata && vdata[0] && !clients[ci].needCookies)
            snprintf(reqHdr, sizeof(reqHdr), "%sX-Goog-Visitor-Id: %s\r\nOrigin: https://www.youtube.com\r\n",
                     clients[ci].hdr, vdata);
        else
            s_copy(reqHdr, clients[ci].hdr, sizeof(reqHdr));

        if (ci == 0)
        {
            snprintf(postJson, sizeof(postJson),
                "{\"videoId\":\"%s\",\"contentCheckOk\":true,\"racyCheckOk\":true%s,"
                "\"context\":{\"client\":{\"clientName\":\"VISIONOS\","
                "\"clientVersion\":\"0.1\",\"hl\":\"en\",\"gl\":\"US\","
                "\"deviceMake\":\"Apple\",\"deviceModel\":\"RealityDevice14,1\","
                "\"osName\":\"visionOS\",\"osVersion\":\"1.3.21O771\"%s}}}", vid, sidJson, vdJson);
        }
        else if (ci == 1)
        {
            snprintf(postJson, sizeof(postJson),
                "{\"videoId\":\"%s\",\"contentCheckOk\":true,\"racyCheckOk\":true%s,"
                "\"context\":{\"client\":{\"clientName\":\"TVHTML5\","
                "\"clientVersion\":\"7.20250923.13.00\",\"hl\":\"en\",\"gl\":\"US\","
                "\"deviceMake\":\"Samsung\",\"deviceModel\":\"Tizen\","
                "\"osName\":\"Tizen\",\"osVersion\":\"6.5\"}}}", vid, sidJson);
        }
        else if (ci == 2)
        {
            snprintf(postJson, sizeof(postJson),
                "{\"videoId\":\"%s\",\"contentCheckOk\":true,\"racyCheckOk\":true%s,"
                "\"context\":{\"client\":{\"clientName\":\"IOS\","
                "\"clientVersion\":\"20.10.4\",\"hl\":\"en\",\"gl\":\"US\","
                "\"deviceMake\":\"Apple\",\"deviceModel\":\"iPhone16,2\","
                "\"osName\":\"iPhone\",\"osVersion\":\"18.3.2.22D82\"%s}}}", vid, sidJson, vdJson);
        }
        else
        {
            snprintf(postJson, sizeof(postJson),
                "{\"videoId\":\"%s\",\"contentCheckOk\":true,\"racyCheckOk\":true%s,"
                "\"context\":{\"client\":{\"clientName\":\"ANDROID_VR\","
                "\"clientVersion\":\"1.61.48\",\"hl\":\"en\",\"gl\":\"US\","
                "\"deviceMake\":\"Oculus\",\"deviceModel\":\"Quest 3\","
                "\"osName\":\"Android\",\"osVersion\":\"12L\",\"androidSdkVersion\":32%s}}}", vid, sidJson, vdJson);
        }

        if (http_fetch_ex("https://www.youtube.com/youtubei/v1/player?prettyPrint=false",
                          postJson, "application/json", clients[ci].ua, reqHdr, apiResp, 8500)
            && apiResp->body && apiResp->bodyLen > 256)
        {
            const char* js = (const char*)apiResp->body;
            const char* je = js + apiResp->bodyLen;

            if (vTitle && !vTitle[0])
            {
                const char* vd = strstr(js, "\"videoDetails\":{");
                if (vd)
                {
                    const char* vde = vd + 12000; if (vde > je) vde = je;
                    yt_extract_quoted_after(vd, vde, "\"title\":\"", vTitle, titleCap);
                    if (vAuthor) yt_extract_quoted_after(vd, vde, "\"author\":\"", vAuthor, authCap);
                    if (vLenStr) yt_extract_quoted_after(vd, vde, "\"lengthSeconds\":\"", vLenStr, lenCap);
                    if (vViews)  yt_extract_quoted_after(vd, vde, "\"viewCount\":\"", vViews, viewsCap);
                    if (vDesc)   yt_extract_quoted_after(vd, vde, "\"shortDescription\":\"", vDesc, descCap);
                }
            }

            const char* sd = strstr(js, "\"adaptiveFormats\":[");
            if (strstr(js, "\"serverAbrStreamingUrl\":\""))
                yt_extract_server_abr_url(js, (int)apiResp->bodyLen, g_ytSabrUrl, (int)sizeof(g_ytSabrUrl));
            if (sd)
            {
                unsigned int ie = 0; int w = 0, h = 0, fps = 30;
                int gotV = 0;
                if (pq >= 2160)
                {
                    gotV = yt_extract_adaptive_itag(sd, je, 266, vUrl, vCap, &ie, &w, &h, &fps);
                    if (!gotV) gotV = yt_extract_adaptive_itag(sd, je, 138, vUrl, vCap, &ie, &w, &h, &fps);
                    if (!gotV) gotV = yt_extract_best_avc_adaptive(sd, je, 2160, vUrl, vCap, &ie, &w, &h, &fps);
                }
                if (!gotV && pq >= 1440)
                {
                    gotV = yt_extract_adaptive_itag(sd, je, 264, vUrl, vCap, &ie, &w, &h, &fps);
                    if (!gotV) gotV = yt_extract_best_avc_adaptive(sd, je, 1440, vUrl, vCap, &ie, &w, &h, &fps);
                }
                if (!gotV && pq >= 1080)
                {
                    gotV = yt_extract_adaptive_itag(sd, je, 137, vUrl, vCap, &ie, &w, &h, &fps);
                    if (!gotV) gotV = yt_extract_adaptive_itag(sd, je, 299, vUrl, vCap, &ie, &w, &h, &fps);
                }
                if (!gotV && pq >= 720)
                {
                    gotV = yt_extract_adaptive_itag(sd, je, 136, vUrl, vCap, &ie, &w, &h, &fps);
                    if (!gotV) gotV = yt_extract_adaptive_itag(sd, je, 298, vUrl, vCap, &ie, &w, &h, &fps);
                }
                if (!gotV && pq >= 480)
                    gotV = yt_extract_adaptive_itag(sd, je, 135, vUrl, vCap, &ie, &w, &h, &fps);
                if (!gotV) gotV = yt_extract_adaptive_itag(sd, je, 134, vUrl, vCap, &ie, &w, &h, &fps);
                if (!gotV) gotV = yt_extract_adaptive_itag(sd, je, 133, vUrl, vCap, &ie, &w, &h, &fps);
                if (!gotV) gotV = yt_extract_adaptive_itag(sd, je, 160, vUrl, vCap, &ie, &w, &h, &fps);
                if (gotV && ie >= 64)
                {
                    if (vIdxEnd) *vIdxEnd = ie;
                    if (vW) *vW = w;
                    if (vH) *vH = h;
                    if (vFps) *vFps = fps;
                    unsigned int aie = 0;
                    if (yt_extract_adaptive_itag(sd, je, 140, aUrl, aCap, &aie, 0, 0, 0) && aIdxEnd)
                        *aIdxEnd = aie;
                    if (hasPoToken)
                    {
                        yt_append_pot(vUrl, vCap, poToken);
                        if (aUrl[0]) yt_append_pot(aUrl, aCap, poToken);
                    }
                    g_ytStreamUA = clients[ci].ua;
                    yt_ka_close();
                    if (outClientTag) *outClientTag = clients[ci].tag;
                    if (t)
                    {
                        t->httpStatus = apiResp->statusCode;
                        t->tlsVer = apiResp->tlsVer;
                        s_copy(t->tlsInfo, apiResp->tlsInfo, sizeof(t->tlsInfo));
                        if (t->rawBody) free(t->rawBody);
                        t->rawBody = apiResp->body; t->rawLen = apiResp->bodyLen;
                        apiResp->body = 0;
                    }
                    gotAny = 1;
                    g_ytUsedClient = ci;
                }
            }
            if (!gotAny)
            {
                char st[40], why[120]; st[0] = why[0] = '\0';
                const char* ps = strstr(js, "\"playabilityStatus\":{");
                if (ps)
                {
                    const char* pe = ps + 1500; if (pe > je) pe = je;
                    yt_extract_quoted_after(ps, pe, "\"status\":\"", st, sizeof(st));
                    yt_extract_quoted_after(ps, pe, "\"reason\":\"", why, sizeof(why));
                }
                snprintf(g_ytWhy, sizeof(g_ytWhy), "YouTube refused (%s, HTTP %d): %s %s", clients[ci].tag, apiResp->statusCode,
                         st[0] ? st : "no answer about the video", why[0] ? why : (sd ? "(no H.264 stream)" : "(no stream)"));
                if (s_ieq(st, "LOGIN_REQUIRED") && s_istrstr(why, "not a bot")) g_ytBot = 1;
                yt_dbg_log(g_ytWhy); yt_dbg_log("\n");
            }
            {
                char cmsg[160];
                snprintf(cmsg, sizeof(cmsg), "[YT] player=%s http=%d len=%u got=%d ie=%u\n",
                         clients[ci].tag, apiResp->statusCode, apiResp->bodyLen, gotAny,
                         vIdxEnd ? *vIdxEnd : 0);
                yt_dbg_log(cmsg);
            }
            if (apiResp->body) { free(apiResp->body); apiResp->body = 0; }
            if (gotAny) break;
        }
        else
        {
            char cmsg[160];
            snprintf(cmsg, sizeof(cmsg), "[YT] player=%s FAIL http=%d len=%u\n",
                     clients[ci].tag, apiResp->statusCode, apiResp->bodyLen);
            yt_dbg_log(cmsg);
            snprintf(g_ytWhy, sizeof(g_ytWhy), "No answer from the YouTube player service (%s, HTTP %d) %s", clients[ci].tag, apiResp->statusCode, apiResp->errorMsg);
            if (apiResp->body)
            {
                free(apiResp->body);
                apiResp->body = 0;
            }
        }
    }

    free(apiResp);
    return gotAny;
}

static int yt_refresh_stream_cb(void* ctx, char* outVideoUrl, int vCap, char* outAudioUrl, int aCap)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    if (!t || !t->ytVidId[0]) return 0;
    yt_ka_close();
    const char* ctag = "";
    int ok = yt_query_player_streams(t->ytVidId, t->ytPrefQuality,
                                     outVideoUrl, vCap, 0, 0, 0, 0,
                                     outAudioUrl, aCap, 0,
                                     0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                     &ctag, 0);
    char dmsg[128];
    snprintf(dmsg, sizeof(dmsg), "[YT] refresh vid=%s q=%d ok=%d client=%s\n",
             t->ytVidId, t->ytPrefQuality, ok, ctag ? ctag : "");
    yt_dbg_log(dmsg);
    return ok;
}

int yt_get_last_http_status(void)
{
    return g_ytLastHttpStatus;
}

static void load_youtube_watch(TAB_STATE* t, const char* vid, int prefQuality, int isShort)
{
    char watchUrl[MAX_URL];
    if (isShort && prefQuality != 480)
        snprintf(watchUrl, sizeof(watchUrl), "https://www.youtube.com/shorts/%s?q=%d", vid, prefQuality);
    else if (isShort)
        snprintf(watchUrl, sizeof(watchUrl), "https://www.youtube.com/shorts/%s", vid);
    else if (prefQuality > 0 && prefQuality != 720)
        snprintf(watchUrl, sizeof(watchUrl), "https://www.youtube.com/watch?v=%s&q=%d", vid, prefQuality);
    else
        snprintf(watchUrl, sizeof(watchUrl), "https://www.youtube.com/watch?v=%s", vid);
    s_copy(t->url, watchUrl, MAX_URL);
    if (isShort) snprintf(watchUrl, sizeof(watchUrl), "https://www.youtube.com/watch?v=%s", vid);  /* for the fallback page */
    t->shAuthor[0] = t->shViews[0] = '\0';
    s_copy(t->ytVidId, vid, sizeof(t->ytVidId));
    t->ytPrefQuality = (prefQuality > 0) ? prefQuality : 720;
    snprintf(t->title, MAX_TITLE, "YouTube: %s", vid);
    snprintf(t->status, sizeof(t->status), "Connecting YouTube %dp HD H.264 stream (%s)...",
             t->ytPrefQuality, vid);
    if (t == g_tabs[g_activeTab]) { sync_url_bar_from_active(); paint_all(); }

    t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
    tab_free_images(t);
    if (t->video) wv_close(t->video);
    if (t->js) js_reset(t->js);
    t->jsConsoleOpen = 0;
    t->scrollY = 0;
    int page = yt_video_page(t, vid, t->ytPrefQuality, isShort);    /* 1: the page is there already, only the video is missing */

    char vTitle[96], vAuthor[48], vLenStr[16], vViews[24], vDesc[320];
    vTitle[0] = vAuthor[0] = vLenStr[0] = vViews[0] = vDesc[0] = '\0';

    /* Step 1: Query YouTube Innertube API (VR / VisionOS / TV / iOS cascade) for H.264 + AAC DASH streams */
    int videoStarted = 0;
    char* vUrl = (char*)calloc(1, 2048);
    char* aUrl = (char*)calloc(1, 2048);
    unsigned int vIdxEnd = 0, aIdxEnd = 0;
    int vW = 0, vH = 0, vFps = 30;
    const char* clientTag = "";
    int freshTried = 0, lowTried = 0;

    g_ytFirstClient = 0;
    g_ytWhy[0] = '\0';
again:
    if (vUrl && aUrl && t->video)
    {
        yt_query_player_streams(vid, prefQuality,
                                vUrl, 2048, &vIdxEnd, &vW, &vH, &vFps,
                                aUrl, 2048, &aIdxEnd,
                                vTitle, sizeof(vTitle), vAuthor, sizeof(vAuthor),
                                vLenStr, sizeof(vLenStr), vViews, sizeof(vViews),
                                vDesc, sizeof(vDesc),
                                &clientTag, t);
    }

    if (vUrl && vUrl[0] && vIdxEnd >= 64 && t->video)
    {
        if (!vTitle[0]) snprintf(vTitle, sizeof(vTitle), "YouTube Video (%s)", vid);
        int lenSec = vLenStr[0] ? atoi(vLenStr) : 0;
        s_copy(t->title, vTitle, MAX_TITLE);

        if (!isShort)
        {
            yt_add_header_ui(t, "");
            doc_add_simple(t, vTitle, LK_H2, 0, 0, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);
        }
        s_copy(t->shAuthor, vAuthor, sizeof(t->shAuthor));
        s_copy(t->shViews, vViews, sizeof(t->shViews));
        doc_new_line(t, LK_VIDEO, 0, 1, 0, 0, -1, 0);

        char meta[MAX_LINE_TEXT];
        snprintf(meta, sizeof(meta), "Channel: %s | %d:%02d | %s views | %dx%d %dfps H.264%s [%s]",
                 vAuthor[0] ? vAuthor : "YouTube", lenSec / 60, lenSec % 60,
                 vViews[0] ? vViews : "N/A", vW, vH, vFps, (aUrl && aUrl[0]) ? "+AAC" : "",
                 (clientTag && clientTag[0]) ? clientTag : "YT");
        doc_add_simple(t, meta, LK_ASIDE, 0, 0, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);

        /* 1-click Quality Switcher bar (4K 2160p | 1440p | 1080p FHD | 720p HD | 480p | 360p) */
        {
            DOC_LINE* qnav = doc_new_line(t, LK_NAV, 0, 0, 0, 0, -1, 0);
            if (qnav)
            {
                LINE_BLD lb; memset(&lb, 0, sizeof(lb));
                const char* qlbl = "Quality: ";
                for (int k = 0; qlbl[k]; k++) lb_append_char(&lb, qlbl[k], SF_BOLD, 0, 0, 0, -1);
                const char* qnames[6] = { "4K 2160p", "1440p", "1080p FHD", "720p HD", "480p", "360p" };
                const int qvals[6] = { 2160, 1440, 1080, 720, 480, 360 };
                for (int qi = 0; qi < 6; qi++)
                {
                    if (qi > 0)
                    {
                        lb_append_char(&lb, ' ', 0, 0, 0, 0, -1);
                        lb_append_char(&lb, '|', 0, 0, 0, 0, -1);
                        lb_append_char(&lb, ' ', 0, 0, 0, 0, -1);
                    }
                    char qu[128];
                    snprintf(qu, sizeof(qu), isShort ? "https://www.youtube.com/shorts/%s?q=%d" : "https://www.youtube.com/watch?v=%s&q=%d", vid, qvals[qi]);
                    short lk = doc_add_link(t, qu);
                    int vLow = (vW > 0 && vW < vH) ? vW : vH;       /* upright videos are named after the width */
                    int active = (vLow == qvals[qi]) || (qvals[qi] == 2160 && vLow >= 2000);
                    DWORD fg = active ? RGB_W32(74, 222, 128) : 0;
                    BYTE fl = active ? (SF_BOLD | SF_HAS_FG) : 0;
                    for (int k = 0; qnames[qi][k]; k++) lb_append_char(&lb, qnames[qi][k], fl, fg, 0, 0, lk);
                }
                memcpy(qnav->text, lb.buf, (size_t)lb.len + 1);
                qnav->spanCount = (BYTE)lb.spanCount;
                for (int k = 0; k < lb.spanCount; k++) qnav->spans[k] = lb.spans[k];
            }
        }
        if (vDesc[0]) doc_add_wrapped_text(t, vDesc, LK_QUOTE, 1, 0, 0, 0, -1);
        if (isShort) yt_add_header_ui(t, "");
        doc_compute_layout(t);

        int openOk = wv_open_yt_stream(t->video, vTitle,
                              vUrl, vIdxEnd, vW, vH, vFps,
                              (aUrl && aUrl[0]) ? aUrl : 0, aIdxEnd,
                              (unsigned int)(lenSec > 0 ? lenSec : 0) * 1000U,
                              yt_fetch_range_cb, yt_status_cb, t, GetTickCount());
        {
            char omsg[160];
            snprintf(omsg, sizeof(omsg), "[YT] open vid=%s ok=%d %dx%d ie=%u aie=%u client=%s http=%d\n",
                     vid, openOk, vW, vH, vIdxEnd, aIdxEnd, clientTag ? clientTag : "", g_ytLastHttpStatus);
            yt_dbg_log(omsg);
        }
        if (openOk)
        {
            wv_set_refresh_fn(t->video, yt_refresh_stream_cb);
            videoStarted = 1;
        }
        else
        {
            snprintf(g_ytWhy, sizeof(g_ytWhy), "%s (%s %dx%d, HTTP %d)", t->status, clientTag ? clientTag : "", vW, vH, g_ytLastHttpStatus);
            yt_dbg_log(g_ytWhy); yt_dbg_log("\n");
        }
    }
    if (!videoStarted && vUrl && aUrl && t->video)
    {
        /* Before the preview pictures are used: the next client, a new visitor number, a small picture */
        int more = 0;
        if (g_ytUsedClient >= 0 && g_ytUsedClient < 3) { g_ytFirstClient = g_ytUsedClient + 1; more = 1; }
        else if (g_ytBot) more = 0;         /* asking again as a new visitor only makes YouTube more careful */
        else if (!freshTried) { freshTried = 1; g_ytFirstClient = 0; yt_ensure_visitor_data(1); more = 1; }
        else if (!lowTried && prefQuality != 360 && vIdxEnd >= 64) { lowTried = 1; g_ytFirstClient = 0; prefQuality = 360; more = 1; }
        if (more)
        {
            char keep[sizeof(g_ytWhy)]; s_copy(keep, g_ytWhy, sizeof(keep));
            t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
            snprintf(t->status, sizeof(t->status), "Trying again: %s", keep);
            if (t == g_tabs[g_activeTab]) paint_all();
            goto again;
        }
    }
    g_ytFirstClient = 0;
    if (vUrl) free(vUrl);
    if (aUrl) free(aUrl);

    if (page) yt_title_late(t, vTitle);
    if (page && !videoStarted)      /* like YouTube: the reason in the player */
    {
        if (t->video) wv_close(t->video);
        yt_no_video(t, g_ytWhy);
        JG_WriteDebugLog("WEB", g_ytWhy);
        s_copy(t->status, g_ytWhy, sizeof(t->status));
        return;
    }
    if (videoStarted)
    {
        doc_compute_layout(t);
        snprintf(t->status, sizeof(t->status), "%s | %s | %s",
                 t->tlsInfo[0] ? t->tlsInfo : "TLS 1.3", vTitle, wv_codec_info(t->video));
        return;
    }

    /* Fallback: classic watch page + Storyboard preview (fast 4-sheet cap) */
    t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
    HTTP_RESP* resp = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!resp) return;
    if (!http_fetch(watchUrl, 0, resp, 14000) || !resp->body)
    {
        char err[768];
        snprintf(err, sizeof(err),
            "<html><head><title>YouTube Watch Error</title></head><body><h1>Cannot Load Video</h1>"
            "<blockquote>%s</blockquote><p><a href=\"https://www.youtube.com/\">&larr; Back to YouTube</a></p></body></html>",
            resp->errorMsg);
        load_virtual_html(t, watchUrl, err, resp->errorMsg);
        if (resp->body) free(resp->body);
        free(resp);
        return;
    }

    if (t->rawBody) free(t->rawBody);
    t->rawBody = resp->body; t->rawLen = resp->bodyLen;
    t->httpStatus = resp->statusCode;
    t->tlsVer = resp->tlsVer;
    s_copy(t->tlsInfo, resp->tlsInfo, sizeof(t->tlsInfo));
    s_copy(t->contentType, resp->contentType, sizeof(t->contentType));
    s_copy(t->headers, resp->headers, sizeof(t->headers));

    const char* html = (const char*)t->rawBody;
    const char* end  = html + t->rawLen;

    const char* vd = s_istrstr(html, "\"videoDetails\":{");
    if (vd)
    {
        const char* vde = vd + 12000; if (vde > end) vde = end;
        yt_extract_quoted_after(vd, vde, "\"title\":\"", vTitle, sizeof(vTitle));
        yt_extract_quoted_after(vd, vde, "\"author\":\"", vAuthor, sizeof(vAuthor));
        yt_extract_quoted_after(vd, vde, "\"lengthSeconds\":\"", vLenStr, sizeof(vLenStr));
        yt_extract_quoted_after(vd, vde, "\"viewCount\":\"", vViews, sizeof(vViews));
        yt_extract_quoted_after(vd, vde, "\"shortDescription\":\"", vDesc, sizeof(vDesc));
    }
    if (!vTitle[0]) snprintf(vTitle, sizeof(vTitle), "YouTube Video (%s)", vid);
    int lenSec = vLenStr[0] ? atoi(vLenStr) : 0;
    s_copy(t->title, vTitle, MAX_TITLE);

    if (!isShort)
    {
        yt_add_header_ui(t, "");
        doc_add_simple(t, vTitle, LK_H2, 0, 0, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);
    }
    s_copy(t->shAuthor, vAuthor, sizeof(t->shAuthor));
    s_copy(t->shViews, vViews, sizeof(t->shViews));
    doc_new_line(t, LK_VIDEO, 0, 1, 0, 0, -1, 0);

    char meta[MAX_LINE_TEXT];
    snprintf(meta, sizeof(meta), "Channel: %s  |  Duration: %d:%02d  |  Views: %s  |  ID: %s",
             vAuthor[0] ? vAuthor : "YouTube", lenSec / 60, lenSec % 60,
             vViews[0] ? vViews : "N/A", vid);
    doc_add_simple(t, meta, LK_ASIDE, 0, 0, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);
    doc_add_simple(t, "Preview pictures only: the video itself could not be opened.", LK_ASIDE, 0, 0, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);
    if (g_ytWhy[0]) doc_add_wrapped_text(t, g_ytWhy, LK_QUOTE, 1, 0, 0, 0, -1);
    if (vDesc[0]) doc_add_wrapped_text(t, vDesc, LK_QUOTE, 1, 0, 0, 0, -1);

    const char* sbp = s_istrstr(html, "\"playerStoryboardSpecRenderer\":{\"spec\":\"");
    if (sbp && t->video)
    {
        char* spec = (char*)malloc(1536);
        if (spec)
        {
            const char* sbe = sbp + 2048; if (sbe > end) sbe = end;
            if (yt_extract_quoted_after(sbp, sbe, "\"spec\":\"", spec, 1536) && spec[0])
            {
                char* parts[8]; int nParts = 0;
                char* sp = spec;
                while (*sp && nParts < 8)
                {
                    parts[nParts++] = sp;
                    while (*sp && *sp != '|') sp++;
                    if (*sp == '|') *sp++ = '\0';
                }
                if (nParts >= 2)
                {
                    const char* base = parts[0];
                    int bestLvl = -1, bW = 0, bH = 0, bCnt = 0, bCols = 0, bRows = 0;
                    char bName[32], bSigh[96];
                    bName[0] = bSigh[0] = '\0';

                    for (int li = nParts - 2; li >= 1; li--)
                    {
                        char lcopy[256]; s_copy(lcopy, parts[1 + li], sizeof(lcopy));
                        char* f[8]; int nf = 0;
                        char* fp = lcopy;
                        while (*fp && nf < 8)
                        {
                            f[nf++] = fp;
                            while (*fp && *fp != '#') fp++;
                            if (*fp == '#') *fp++ = '\0';
                        }
                        if (nf >= 8)
                        {
                            int tw = atoi(f[0]), th = atoi(f[1]), cnt = atoi(f[2]);
                            int cols = atoi(f[3]), rows = atoi(f[4]);
                            int perSh = cols * rows;
                            int sheets = (perSh > 0) ? ((cnt + perSh - 1) / perSh) : 0;
                            if (tw >= 160 && sheets > 0)
                            {
                                if (bestLvl < 0 || tw > bW)
                                {
                                    bestLvl = li; bW = tw; bH = th; bCnt = cnt; bCols = cols; bRows = rows;
                                    s_copy(bName, f[6], sizeof(bName));
                                    s_copy(bSigh, f[7], sizeof(bSigh));
                                }
                            }
                        }
                    }

                    if (bestLvl >= 0 && bCols > 0 && bRows > 0)
                    {
                        int perSheet = bCols * bRows;
                        int totalSheets = (bCnt + perSheet - 1) / perSheet;
                        if (totalSheets > 4) totalSheets = 4;
                        if (totalSheets > WV_MAX_SB_SHEETS) totalSheets = WV_MAX_SB_SHEETS;
                        int maxFrames = totalSheets * perSheet;
                        if (bCnt > 0 && bCnt < maxFrames) maxFrames = bCnt;

                        wv_open_storyboard(t->video, vTitle, bW, bH, bCols, bRows,
                                           maxFrames, (unsigned int)(lenSec > 0 ? lenSec : 60) * 1000U, GetTickCount());
                        doc_compute_layout(t);

                        int loadedSheets = 0;
                        for (int si = 0; si < totalSheets; si++)
                        {
                            char sbUrl[MAX_URL];
                            if (!yt_build_storyboard_url(base, bestLvl, bName, si, bSigh, sbUrl, sizeof(sbUrl))) break;
                            snprintf(t->status, sizeof(t->status), "YouTube fallback preview sheet %d/%d...",
                                     si + 1, totalSheets);
                            if (t == g_tabs[g_activeTab]) paint_all();

                            HTTP_RESP* sr = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
                            if (!sr) break;
                            int gotSheet = 0;
                            if (http_fetch(sbUrl, 0, sr, 8000) && sr->body && sr->bodyLen > 128)
                            {
                                int sw = 0, sh = 0; img_u8* bgra = 0; const char* fmt = "?";
                                if (img_decode_any(sr->body, sr->bodyLen, 1600, RGB_W32(0, 0, 0), &sw, &sh, &bgra, &fmt) && bgra)
                                {
                                    wv_storyboard_add_sheet(t->video, si, bgra, sw, sh);
                                    loadedSheets++;
                                    gotSheet = 1;
                                }
                            }
                            if (sr->body) free(sr->body);
                            free(sr);
                            if (!gotSheet && si == 0) break;
                            if (t == g_tabs[g_activeTab]) paint_all();
                        }
                        if (loadedSheets > 0) videoStarted = 1;
                        else wv_close(t->video);
                    }
                }
            }
            free(spec);
        }
    }

    if (!videoStarted && t->video)
    {
        char hqUrl[MAX_URL];
        snprintf(hqUrl, sizeof(hqUrl), "https://i.ytimg.com/vi/%s/hqdefault.jpg", vid);
        HTTP_RESP* hr = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
        if (hr)
        {
            if (http_fetch(hqUrl, 0, hr, 6000) && hr->body && hr->bodyLen > 128)
            {
                int sw = 0, sh = 0; img_u8* bgra = 0; const char* fmt = "?";
                if (img_decode_any(hr->body, hr->bodyLen, 800, RGB_W32(0, 0, 0), &sw, &sh, &bgra, &fmt) && bgra)
                {
                    wv_open_storyboard(t->video, vTitle, sw, sh, 1, 1, 1,
                                       (unsigned int)(lenSec > 0 ? lenSec : 60) * 1000U, GetTickCount());
                    wv_storyboard_add_sheet(t->video, 0, bgra, sw, sh);
                    wv_pause(t->video);
                    videoStarted = 1;
                }
            }
            if (hr->body) free(hr->body);
            free(hr);
        }
    }

    YT_VIDEO_ITEM* rel = (YT_VIDEO_ITEM*)calloc(12, sizeof(YT_VIDEO_ITEM));
    int relCount = rel ? parse_youtube_videos(html, t->rawLen, rel, 8) : 0;
    if (relCount > 0)
    {
        doc_new_line(t, LK_HR, 0, 0, 0, 0, -1, 0);
        doc_add_simple(t, "Up Next / Related YouTube Videos", LK_H3, 0, 0, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);
        yt_append_video_grid(t, rel, relCount, 8);
    }
    if (rel) free(rel);

    doc_compute_layout(t);
    snprintf(t->status, sizeof(t->status), "%s | YouTube Watch: %s | %s",
             t->tlsInfo[0] ? t->tlsInfo : "HTTPS", vTitle,
             videoStarted ? wv_codec_info(t->video) : "Preview ready");
    free(resp);
}

/* ============================================================================
 * Google / YouTube Sign-In Engine (Cookie Jar + OAuth 2.0 Device Flow + cookies.txt)
 * ============================================================================ */
static void auth_save_disk(void)
{
    if (!g_auth) return;
    const int cap = 1024 * 1024;
    char* buf = (char*)malloc(cap);
    if (!buf) return;
    g_auth->dirty = 0;
    int n = wa_serialize_session(g_auth, buf, cap);
    if (n > 0)
    {
        char path[96];
        snprintf(path, sizeof(path), "%s/jgos_session.dat", g_auth->storageDir);
        HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
        if (h == INVALID_HANDLE_VALUE)
            h = CreateFileA("C:/jgos_session.dat", GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
        if (h != INVALID_HANDLE_VALUE)
        {
            DWORD wr = 0;
            WriteFile(h, buf, (DWORD)n, &wr, 0);
            CloseHandle(h);
        }
    }
    free(buf);
}

static void auth_try_load_file(const char* path, int kind) /* 0=session, 1=oauth_cfg, 2=cookies_txt */
{
    HANDLE h = CreateFileA(path, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD sz = GetFileSize(h, 0);
    if (sz > 0 && sz <= 1024 * 1024)
    {
        char* buf = (char*)malloc(sz + 1);
        if (buf)
        {
            DWORD rd = 0;
            if (ReadFile(h, buf, sz, &rd, 0) && rd > 0)
            {
                buf[rd] = '\0';
                if (kind == 0) wa_deserialize_session(g_auth, buf, rd);
                else if (kind == 1) wa_parse_oauth_cfg(g_auth, buf, rd);
                else if (kind == 2) wa_import_cookies_txt(g_auth, buf, rd);
            }
            free(buf);
        }
    }
    CloseHandle(h);
}

static void auth_init_and_load(void)
{
    browser_set_script_clock();
    if (!g_auth) g_auth = wa_create();
    if (!g_auth) return;

    /* Probe only actually-mounted drives (avoids slow misses on unmounted drive letters) */
    DWORD drvMask = GetLogicalDrives();
    static const char candLetters[7] = { 'H', 'I', 'D', 'E', 'F', 'G', 'C' };
    int foundWinApps = 0;
    for (int i = 0; i < 7 && !foundWinApps; i++)
    {
        char ch = candLetters[i];
        if (!(drvMask & (1U << (ch - 'A')))) continue;
        char probe[80];
        snprintf(probe, sizeof(probe), "%c:/WinApps/webbrowser/webbrowser.exe", ch);
        HANDLE h = CreateFileA(probe, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
        if (h != INVALID_HANDLE_VALUE)
        {
            CloseHandle(h);
            snprintf(g_auth->storageDir, sizeof(g_auth->storageDir), "%c:/WinApps/webbrowser", ch);
            foundWinApps = 1;
            break;
        }
        snprintf(probe, sizeof(probe), "%c:/WinApps/webbrowser.exe", ch);
        h = CreateFileA(probe, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
        if (h != INVALID_HANDLE_VALUE)
        {
            CloseHandle(h);
            snprintf(g_auth->storageDir, sizeof(g_auth->storageDir), "%c:/WinApps", ch);
            foundWinApps = 1;
            break;
        }
    }

    char p[96];
    snprintf(p, sizeof(p), "%s/jgos_session.dat", g_auth->storageDir);
    auth_try_load_file(p, 0);
    if (!foundWinApps) auth_try_load_file("C:/jgos_session.dat", 0);

    snprintf(p, sizeof(p), "%s/google_oauth.cfg", g_auth->storageDir);
    auth_try_load_file(p, 1);

    /* Auto-import cookies.txt if placed in WinApps folder on USB */
    snprintf(p, sizeof(p), "%s/cookies.txt", g_auth->storageDir);
    auth_try_load_file(p, 2);
}

/* A stored time that is too far ahead comes from another clock: ask for a new token */
static void browser_check_token(void) { if (g_auth && g_auth->tokenExpireUnix > browser_unix_now() + 7200) g_auth->tokenExpireUnix = 1; }
static int auth_oauth_refresh_if_needed(void)
{
    if (!g_auth || !g_auth->oauthSignedIn) return 0;
    uint64_t nowU = browser_unix_now();
    if (g_auth->accessToken[0] && (g_auth->tokenExpireUnix == 0 || nowU + 60ULL < g_auth->tokenExpireUnix))
        return 1;
    if (!g_auth->refreshToken[0] || !g_auth->clientId[0]) return (g_auth->accessToken[0] != '\0');

    char body[2400];
    char ecid[256], esec[160], ert[1600];
    url_encode(g_auth->clientId, ecid, sizeof(ecid));
    url_encode(g_auth->clientSecret, esec, sizeof(esec));
    url_encode(g_auth->refreshToken, ert, sizeof(ert));
    snprintf(body, sizeof(body),
             "client_id=%s&client_secret=%s&refresh_token=%s&grant_type=refresh_token",
             ecid, esec, ert);

    HTTP_RESP* r = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!r) return 0;
    int ok = 0;
    if (http_fetch_ex("https://oauth2.googleapis.com/token", body,
                      "application/x-www-form-urlencoded", 0, 0, r, 8000) && r->body)
    {
        char at[2048];
        if (wa_json_extract_str((const char*)r->body, "access_token", at, sizeof(at)))
        {
            s_copy(g_auth->accessToken, at, sizeof(g_auth->accessToken));
            int expIn = wa_json_extract_int((const char*)r->body, "expires_in", 3500);
            g_auth->tokenExpireUnix = nowU + (uint64_t)(expIn > 60 ? expIn : 3500);
            auth_save_disk();
            ok = 1;
        }
    }
    if (r->body) free(r->body);
    free(r);
    return ok;
}

static void auth_oauth_fetch_profile(void)
{
    if (!g_auth || !auth_oauth_refresh_if_needed()) return;
    char hdr[2200];
    snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", g_auth->accessToken);

    HTTP_RESP* r = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!r) return;
    if (http_fetch_ex("https://www.googleapis.com/oauth2/v2/userinfo", 0, 0, 0, hdr, r, 8000) && r->body)
    {
        const char* js = (const char*)r->body;
        wa_json_extract_str(js, "name", g_auth->userName, sizeof(g_auth->userName));
        wa_json_extract_str(js, "email", g_auth->userEmail, sizeof(g_auth->userEmail));
    }
    if (r->body) { free(r->body); r->body = 0; }

    if (http_fetch_ex("https://www.googleapis.com/youtube/v3/channels?part=snippet,statistics&mine=true",
                      0, 0, 0, hdr, r, 8000) && r->body)
    {
        const char* js = (const char*)r->body;
        wa_json_extract_str(js, "title", g_auth->channelTitle, sizeof(g_auth->channelTitle));
        wa_json_extract_str(js, "subscriberCount", g_auth->channelSubs, sizeof(g_auth->channelSubs));
    }
    if (r->body) free(r->body);
    free(r);
    auth_save_disk();
}

static int g_authDrive;         /* the sign-in also asks for Google Drive */
static int auth_oauth_start_device(void)
{
    if (!g_auth) return 0;
    if (!g_auth->clientId[0])
    {
        s_copy(g_auth->lastMsg, "고급 설정에 클라이언트 ID를 먼저 넣으세요.", sizeof(g_auth->lastMsg));
        return 0;
    }
    char ecid[256], body[640];
    url_encode(g_auth->clientId, ecid, sizeof(ecid));
    snprintf(body, sizeof(body),
             "client_id=%s&scope=openid%%20email%%20profile%%20https%%3A%%2F%%2Fwww.googleapis.com%%2Fauth%%2Fyoutube.readonly%s",
             ecid, g_authDrive ? "%20https%3A%2F%2Fwww.googleapis.com%2Fauth%2Fdrive.file" : "");

    HTTP_RESP* r = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!r) return 0;
    int ok = 0;
    if (http_fetch_ex("https://oauth2.googleapis.com/device/code", body,
                      "application/x-www-form-urlencoded", 0, 0, r, 9000) && r->body)
    {
        const char* js = (const char*)r->body;
        char dc[256], uc[32], vu[128];
        if (wa_json_extract_str(js, "device_code", dc, sizeof(dc)) &&
            wa_json_extract_str(js, "user_code", uc, sizeof(uc)))
        {
            if (!wa_json_extract_str(js, "verification_url", vu, sizeof(vu)))
                s_copy(vu, "https://www.google.com/device", sizeof(vu));
            s_copy(g_auth->deviceCode, dc, sizeof(g_auth->deviceCode));
            s_copy(g_auth->userCode, uc, sizeof(g_auth->userCode));
            s_copy(g_auth->verifyUrl, vu, sizeof(g_auth->verifyUrl));
            int iv = wa_json_extract_int(js, "interval", 5);
            int expIn = wa_json_extract_int(js, "expires_in", 1800);
            g_auth->pollIntervalSec = (iv >= 5 && iv <= 30) ? iv : 5;
            g_auth->deviceExpireUnix = browser_unix_now() + (uint64_t)(expIn > 60 ? expIn : 1800);
            g_auth->lastPollTickMs = GetTickCount();
            g_auth->devicePending = 1;
            g_auth->lastMsg[0] = '\0';
            ok = 1;
        }
        else
        {
            char err[120];
            if (!wa_json_extract_str(js, "error_description", err, sizeof(err)))
                wa_json_extract_str(js, "error", err, sizeof(err));
            snprintf(g_auth->lastMsg, sizeof(g_auth->lastMsg), "Google OAuth error: %s", err[0] ? err : "Invalid Client ID");
        }
    }
    else
    {
        snprintf(g_auth->lastMsg, sizeof(g_auth->lastMsg), "Network error: %s", r->errorMsg);
    }
    if (r->body) free(r->body);
    free(r);
    return ok;
}

/* Returns 1 if sign-in completed, 0 if still pending or error */
static int auth_oauth_poll_token(void)
{
    if (!g_auth || !g_auth->devicePending || !g_auth->deviceCode[0]) return 0;
    if (browser_unix_now() > g_auth->deviceExpireUnix)
    {
        g_auth->devicePending = 0;
        s_copy(g_auth->lastMsg, "코드의 유효 시간이 지났습니다. 다시 시작하세요.", sizeof(g_auth->lastMsg));
        return 0;
    }

    char ecid[256], esec[160], edc[384], body[1024];
    url_encode(g_auth->clientId, ecid, sizeof(ecid));
    url_encode(g_auth->clientSecret, esec, sizeof(esec));
    url_encode(g_auth->deviceCode, edc, sizeof(edc));
    snprintf(body, sizeof(body),
             "client_id=%s&client_secret=%s&device_code=%s&grant_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Agrant-type%%3Adevice_code",
             ecid, esec, edc);

    HTTP_RESP* r = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!r) return 0;
    int signedIn = 0;
    if (http_fetch_ex("https://oauth2.googleapis.com/token", body,
                      "application/x-www-form-urlencoded", 0, 0, r, 7000) && r->body)
    {
        const char* js = (const char*)r->body;
        char at[2048], rt[512], err[120];
        if (wa_json_extract_str(js, "access_token", at, sizeof(at)))
        {
            s_copy(g_auth->accessToken, at, sizeof(g_auth->accessToken));
            if (wa_json_extract_str(js, "refresh_token", rt, sizeof(rt)))
                s_copy(g_auth->refreshToken, rt, sizeof(g_auth->refreshToken));
            int expIn = wa_json_extract_int(js, "expires_in", 3500);
            g_auth->tokenExpireUnix = browser_unix_now() + (uint64_t)(expIn > 60 ? expIn : 3500);
            g_auth->oauthSignedIn = 1;
            g_auth->devicePending = 0;
            auth_oauth_fetch_profile();
            snprintf(g_auth->lastMsg, sizeof(g_auth->lastMsg), "%s (%s) 계정으로 로그인했습니다.",
                     g_auth->userName[0] ? g_auth->userName : "Google",
                     g_auth->userEmail[0] ? g_auth->userEmail : "-");
            signedIn = 1;
        }
        else if (wa_json_extract_str(js, "error", err, sizeof(err)))
        {
            if (s_ieq(err, "slow_down")) g_auth->pollIntervalSec += 3;
            else if (!s_ieq(err, "authorization_pending"))
            {
                g_auth->devicePending = 0;
                if (s_ieq(err, "access_denied")) s_copy(err, "the request was refused on the phone / PC", sizeof(err));
                else if (!wa_json_extract_str(js, "error_description", err, sizeof(err))) wa_json_extract_str(js, "error", err, sizeof(err));
                snprintf(g_auth->lastMsg, sizeof(g_auth->lastMsg), "Google sign-in failed: %s", err);
            }
        }
    }
    if (r->body) free(r->body);
    free(r);
    return signedIn;
}

static void auth_import_cookies_dialog(TAB_STATE* t)
{
    if (!g_auth) return;
    OPENFILENAMEA ofn; memset(&ofn, 0, sizeof(ofn));
    char path[256];
    snprintf(path, sizeof(path), "%s/cookies.txt", g_auth->storageDir);
    ofn.lStructSize = sizeof(ofn); ofn.hwndOwner = g_hwnd;
    ofn.lpstrFile = path; ofn.nMaxFile = sizeof(path);
    ofn.lpstrTitle = "Select Netscape cookies.txt (Google / YouTube Session)";
    if (!GetOpenFileNameA(&ofn) || !path[0]) return;

    HANDLE h = CreateFileA(path, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE)
    {
        snprintf(g_auth->lastMsg, sizeof(g_auth->lastMsg), "Cannot open file: %s", path);
        return;
    }
    DWORD sz = GetFileSize(h, 0);
    if (sz > 0 && sz < 262144)
    {
        char* buf = (char*)malloc(sz + 1);
        if (buf)
        {
            DWORD rd = 0;
            if (ReadFile(h, buf, sz, &rd, 0) && rd > 0)
            {
                buf[rd] = '\0';
                int cnt = wa_import_cookies_txt(g_auth, buf, rd);
                auth_save_disk();
                snprintf(g_auth->lastMsg, sizeof(g_auth->lastMsg),
                         "Imported %d cookies from %s (%s)", cnt, path,
                         g_auth->cookieSignedIn ? "Google/YouTube Session ACTIVE!" : "Stored in Cookie Jar");
            }
            free(buf);
        }
    }
    CloseHandle(h);
    (void)t;
}

/* A page of our own, shown by the page engine if it is on */
static void load_own_page(TAB_STATE* t, const char* url, const char* html, const char* status)
{
    if (!g_engineOn) { load_virtual_html(t, url, html, status); return; }
    s_copy(t->url, url, MAX_URL);
    t->tlsVer = 0; t->tlsInfo[0] = '\0'; t->headers[0] = '\0';
    if (t->rawBody) free(t->rawBody);
    t->rawLen = (DWORD)strlen(html);
    if (!(t->rawBody = (BYTE*)malloc(t->rawLen + 1))) { t->rawLen = 0; return; }
    memcpy(t->rawBody, html, t->rawLen + 1);
    s_copy(t->contentType, "text/html; charset=utf-8", sizeof(t->contentType));
    t->httpStatus = 200; t->scrollY = 0;
    page_open(t);
    parse_html_document(t, (const char*)t->rawBody, t->rawLen, 0, 0);
    s_copy(t->status, status, sizeof(t->status));
}

static void load_about_account(TAB_STATE* t)
{
    SBUF b;
    if (!g_auth) auth_init_and_load();
    if (!g_auth || !sb_init(&b, 16384)) return;
    int in = g_auth->oauthSignedIn || (g_auth->cookieSignedIn && yt_webIn != 0);     /* YouTube may have ended the session */
    sb_add(&b, "<!DOCTYPE html><html lang=\"ko\"><head><meta charset=\"utf-8\"><title>Google 계정</title><style>"
        "body{margin:0;background:#f0f4f9;color:#1f1f1f;font:14px/1.6 sans-serif}main{max-width:560px;margin:40px auto;background:#fff;border-radius:24px;padding:32px 36px}"
        "h1{font-size:26px;font-weight:400;margin:0 0 6px}h2{font-size:15px;margin:26px 0 6px}p{margin:6px 0}.g{color:#5f6368}"
        ".b{display:block;text-align:center;text-decoration:none;border-radius:22px;padding:10px 0;margin:12px 0;font-weight:500;background:#0b57d0;color:#fff}"
        ".b.w{background:#fff;color:#0b57d0;border:1px solid #747775}.n{background:#e8f0fe;border-radius:12px;padding:10px 14px;margin:14px 0}"
        ".c{font-size:38px;font-weight:700;letter-spacing:4px;text-align:center;margin:10px 0}.l a{margin-right:18px;color:#0b57d0}"
        "details{margin-top:24px;border-top:1px solid #e0e0e0;padding-top:12px}summary{color:#5f6368}input{width:100%;box-sizing:border-box;padding:8px;margin:4px 0 10px;border:1px solid #747775;border-radius:6px}"
        "input[type=submit]{width:auto;padding:8px 20px}code{font-size:12px}</style></head><body><main><h1>Google 계정</h1>");
    if (g_auth->lastMsg[0]) { sb_add(&b, "<p class=\"n\">"); sb_esc(&b, g_auth->lastMsg); sb_add(&b, "</p>"); }

    if (g_auth->devicePending && g_auth->userCode[0])
    {
        sb_add(&b, "<p>휴대폰이나 다른 컴퓨터에서 아래 주소를 열고 코드를 넣은 뒤 허용을 누르세요.</p><p style=\"text-align:center\"><b>");
        sb_esc(&b, g_auth->verifyUrl); sb_add(&b, "</b></p><div class=\"c\">"); sb_esc(&b, g_auth->userCode);
        sb_add(&b, "</div><p class=\"g\">허용하면 이 화면이 저절로 바뀝니다.</p><a class=\"b w\" href=\"about:oauth-poll\">지금 확인</a>");
    }
    else if (in)
    {
        sb_add(&b, "<p>로그인되어 있습니다.");
        if (g_auth->userName[0] || g_auth->userEmail[0]) { sb_add(&b, " <b>"); sb_esc(&b, g_auth->userName); sb_add(&b, "</b> "); sb_esc(&b, g_auth->userEmail); }
        sb_add(&b, "</p>");
        if (g_auth->channelTitle[0]) { sb_add(&b, "<p class=\"g\">YouTube 채널: "); sb_esc(&b, g_auth->channelTitle); sb_add(&b, "</p>"); }
        sb_add(&b, "<p class=\"l\"><a href=\"https://www.youtube.com/\">YouTube</a>");
        sb_add(&b, g_auth->oauthSignedIn ? "<a href=\"about:yt-subs\">구독</a><a href=\"about:yt-liked\">좋아요 표시한 동영상</a><a href=\"about:yt-playlists\">재생목록</a>"
                                         : "<a href=\"https://www.youtube.com/feed/subscriptions\">구독</a>");
        sb_add(&b, "<a href=\"about:drive\">Drive</a></p>");
        if (!g_auth->cookieSignedIn || !yt_webIn) sb_add(&b, "<p class=\"g\">코드로 로그인했습니다. YouTube 첫 화면까지 내 계정으로 보려면 아래로도 로그인하세요.</p><a class=\"b\" href=\"" GOOGLE_SIGNIN_URL "\">Google 화면에서 로그인</a>");
        sb_add(&b, "<a class=\"b w\" href=\"about:auth-signout\">로그아웃</a>");
    }
    else
        sb_add(&b, "<p class=\"g\">한 번 로그인하면 YouTube에서도 로그인되고, 브라우저를 껐다 켜도 유지됩니다.</p>"
                   "<a class=\"b\" href=\"" GOOGLE_SIGNIN_URL "\">Google 계정으로 로그인</a>");
    if (!g_auth->oauthSignedIn && !g_auth->devicePending)
    {
        sb_add(&b, "<h2>Google이 이 브라우저를 거부하면</h2>");
        sb_add(&b, g_auth->clientId[0] ? "<p class=\"g\">휴대폰에서 코드로 허용하는 방법입니다. 비밀번호를 여기에 넣지 않습니다.</p><a class=\"b w\" href=\"about:oauth-start\">휴대폰으로 코드 로그인</a>"
                                       : "<p class=\"g\">휴대폰에서 코드로 허용하는 방법이 있습니다. 처음 한 번 아래 고급 설정에 클라이언트 ID를 넣어야 합니다.</p>");
    }
    sb_add(&b, "<details><summary>고급 설정</summary><form action=\"about:oauth-save\" method=\"get\"><p>클라이언트 ID (유형: TV 및 입력 제한 기기)</p><input type=\"text\" name=\"cid\" placeholder=\"xxxx.apps.googleusercontent.com\" value=\"");
    sb_esc(&b, g_auth->clientId);
    sb_add(&b, "\"><p>클라이언트 보안 비밀</p><input type=\"password\" name=\"csec\" placeholder=\"");
    sb_add(&b, g_auth->clientSecret[0] ? "저장되어 있음" : "GOCSPX-...");
    sb_add(&b, "\"><input type=\"submit\" value=\"저장\"></form><p class=\"l\"><a href=\"about:auth-reload-cookies\">cookies.txt 다시 읽기</a><a href=\"about:auth-import-cookies\">cookies.txt 고르기</a><a href=\"about:auth-clear-cookies\">쿠키 모두 지우기</a></p><p class=\"g\">쿠키 ");
    sb_int(&b, g_auth->cookieCount);
    sb_add(&b, "개, 저장 위치 <code>"); sb_esc(&b, g_auth->storageDir); sb_add(&b, "/jgos_session.dat</code></p></details></main></body></html>");
    load_own_page(t, "about:account", b.p, in ? "Google: signed in" : "Google: not signed in");
    free(b.p);
}

/* Parse YouTube Data API v3 JSON items into YT_VIDEO_ITEM grid */
static int parse_yt_api_videos(const char* json, DWORD len, YT_VIDEO_ITEM* items, int maxItems, int isPlaylistItem)
{
    int count = 0;
    const char* p = json;
    const char* end = json + len;
    const char* idKey = isPlaylistItem ? "\"videoId\"" : "\"id\"";

    while (p < end && count < maxItems)
    {
        const char* sn = strstr(p, "\"snippet\"");
        if (!sn || sn >= end) break;
        const char* itemStart = (sn > json + 260) ? (sn - 260) : json;
        const char* itemEnd = sn + 2400;
        if (itemEnd > end) itemEnd = end;
        const char* nextSn = strstr(sn + 10, "\"snippet\"");
        if (nextSn && nextSn < itemEnd) itemEnd = nextSn;

        char vid[32]; vid[0] = '\0';
        /* Search videoId inside snippet (playlistItems) or id right before snippet (videos?myRating=like) */
        const char* searchBase = isPlaylistItem ? sn : itemStart;
        char chunk[2600];
        int clen = (int)(itemEnd - searchBase);
        if (clen >= (int)sizeof(chunk)) clen = (int)sizeof(chunk) - 1;
        if (clen > 0)
        {
            memcpy(chunk, searchBase, (size_t)clen);
            chunk[clen] = '\0';
            if (wa_json_extract_str(chunk, isPlaylistItem ? "videoId" : "id", vid, sizeof(vid)) && strlen(vid) >= 10 && strlen(vid) <= 15)
            {
                YT_VIDEO_ITEM* it = &items[count];
                memset(it, 0, sizeof(*it));
                s_copy(it->id, vid, sizeof(it->id));
                const char* snRel = chunk + (isPlaylistItem ? 0 : (int)(sn - searchBase));
                wa_json_extract_str(snRel, "title", it->title, sizeof(it->title));
                wa_json_extract_str(snRel, "channelTitle", it->channel, sizeof(it->channel));
                if (!it->title[0]) snprintf(it->title, sizeof(it->title), "YouTube Video (%s)", vid);
                if (!it->channel[0]) s_copy(it->channel, "YouTube", sizeof(it->channel));
                s_copy(it->views, "My Account", sizeof(it->views));
                count++;
            }
        }
        (void)idKey;
        p = sn + 10;
    }
    return count;
}

/* An empty list, or the reason why Google refused to send it */
static void yt_account_note(TAB_STATE* t, const HTTP_RESP* r, const char* empty)
{
    char why[400], line[440];
    const char* e = r->body ? strstr((const char*)r->body, "\"error\"") : 0;
    if (!r->body) snprintf(line, sizeof(line), "Network error: %s", r->errorMsg);
    else if (e && wa_json_extract_str(e, "message", why, sizeof(why))) snprintf(line, sizeof(line), "Google refused: %s", why);
    else s_copy(line, empty, sizeof(line));
    doc_add_simple(t, line, LK_QUOTE, 1, 0, 0, 0, 0, 0, 0, -1, -1, 0);
}

static void load_yt_account_feed(TAB_STATE* t, const char* route)
{
    if (!g_auth || !wa_has_google_session(g_auth))
    {
        if (g_auth) s_copy(g_auth->lastMsg, "Please sign in to Google/YouTube first to view Subscriptions, Liked Videos, and Playlists.", sizeof(g_auth->lastMsg));
        load_about_account(t);
        return;
    }

    t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
    tab_free_images(t);
    if (t->video) wv_close(t->video);
    if (t->js) js_reset(t->js);
    t->scrollY = 0;
    s_copy(t->url, route, MAX_URL);
    yt_add_header_ui(t, "");

    /* OAuth Data API v3 path */
    if (g_auth->oauthSignedIn && auth_oauth_refresh_if_needed())
    {
        char hdr[2200];
        snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", g_auth->accessToken);
        HTTP_RESP* r = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
        if (!r) return;

        if (s_ieq(route, "about:yt-subs"))
        {
            s_copy(t->title, "My YouTube Subscriptions", MAX_TITLE);
            doc_add_simple(t, "My YouTube Subscriptions (Google OAuth)", LK_H2, 0, 0, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);
            if (http_fetch_ex("https://www.googleapis.com/youtube/v3/subscriptions?part=snippet&mine=true&maxResults=16",
                              0, 0, 0, hdr, r, 9000) && r->body)
            {
                const char* js = (const char*)r->body;
                const char* p = js;
                int shown = 0;
                while (shown < 16)
                {
                    const char* sn = strstr(p, "\"snippet\"");
                    if (!sn) break;
                    char blk[1200];
                    int bl = (int)strlen(sn); if (bl > 1199) bl = 1199;
                    memcpy(blk, sn, (size_t)bl); blk[bl] = '\0';
                    char chTitle[64], chDesc[96];
                    if (wa_json_extract_str(blk, "title", chTitle, sizeof(chTitle)))
                    {
                        wa_json_extract_str(blk, "description", chDesc, sizeof(chDesc));
                        char eq[128], searchUrl[256], lineTxt[180];
                        url_encode(chTitle, eq, sizeof(eq));
                        snprintf(searchUrl, sizeof(searchUrl), "https://www.youtube.com/results?search_query=%s", eq);
                        short lk = doc_add_link(t, searchUrl);
                        snprintf(lineTxt, sizeof(lineTxt), "%d. %s - Browse Channel Videos", shown + 1, chTitle);
                        doc_add_simple(t, lineTxt, LK_TEXT, 1, 0, SF_BOLD, 0, 0, 0, 0, lk, -1, 0);
                        shown++;
                    }
                    p = sn + 10;
                }
                if (shown == 0)
                    yt_account_note(t, r, "No subscriptions found on this Google account.");
            }
        }
        else if (s_ieq(route, "about:yt-playlists"))
        {
            s_copy(t->title, "My YouTube Playlists", MAX_TITLE);
            doc_add_simple(t, "My YouTube Playlists (Google OAuth)", LK_H2, 0, 0, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);
            if (http_fetch_ex("https://www.googleapis.com/youtube/v3/playlists?part=snippet,contentDetails&mine=true&maxResults=16",
                              0, 0, 0, hdr, r, 9000) && r->body)
            {
                const char* js = (const char*)r->body;
                const char* p = js;
                int shown = 0;
                while (shown < 16)
                {
                    const char* sn = strstr(p, "\"snippet\"");
                    if (!sn) break;
                    const char* st = (sn > js + 160) ? (sn - 160) : js;
                    char blk[1200];
                    int bl = (int)strlen(st); if (bl > 1199) bl = 1199;
                    memcpy(blk, st, (size_t)bl); blk[bl] = '\0';
                    char plId[64], plTitle[64];
                    if (wa_json_extract_str(blk, "id", plId, sizeof(plId)) &&
                        wa_json_extract_str(blk + (int)(sn - st), "title", plTitle, sizeof(plTitle)))
                    {
                        char plUrl[160], lineTxt[160];
                        snprintf(plUrl, sizeof(plUrl), "about:yt-pl?id=%s", plId);
                        short lk = doc_add_link(t, plUrl);
                        snprintf(lineTxt, sizeof(lineTxt), "%d. [Playlist] %s", shown + 1, plTitle);
                        doc_add_simple(t, lineTxt, LK_TEXT, 1, 0, SF_BOLD, 0, 0, 0, 0, lk, -1, 0);
                        shown++;
                    }
                    p = sn + 10;
                }
                if (shown == 0)
                    yt_account_note(t, r, "No playlists found on this account.");
            }
        }
        else if (s_istarts(route, "about:yt-pl?"))
        {
            char plId[64]; plId[0] = '\0';
            extract_query_param(route, "id", plId, sizeof(plId));
            s_copy(t->title, "YouTube Playlist", MAX_TITLE);
            doc_add_simple(t, "YouTube Playlist Videos", LK_H2, 0, 0, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);
            char apiUrl[256];
            snprintf(apiUrl, sizeof(apiUrl),
                     "https://www.googleapis.com/youtube/v3/playlistItems?part=snippet&playlistId=%s&maxResults=12", plId);
            if (http_fetch_ex(apiUrl, 0, 0, 0, hdr, r, 9000) && r->body)
            {
                YT_VIDEO_ITEM* items = (YT_VIDEO_ITEM*)calloc(12, sizeof(YT_VIDEO_ITEM));
                int cnt = items ? parse_yt_api_videos((const char*)r->body, r->bodyLen, items, 12, 1) : 0;
                if (cnt > 0) yt_append_video_grid(t, items, cnt, 12);
                else yt_account_note(t, r, "Playlist is empty or private.");
                if (items) free(items);
            }
        }
        else /* about:yt-liked */
        {
            s_copy(t->title, "My Liked Videos", MAX_TITLE);
            doc_add_simple(t, "My Liked YouTube Videos (Google OAuth)", LK_H2, 0, 0, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);
            if (http_fetch_ex("https://www.googleapis.com/youtube/v3/videos?part=snippet,statistics&myRating=like&maxResults=12",
                              0, 0, 0, hdr, r, 9000) && r->body)
            {
                YT_VIDEO_ITEM* items = (YT_VIDEO_ITEM*)calloc(12, sizeof(YT_VIDEO_ITEM));
                int cnt = items ? parse_yt_api_videos((const char*)r->body, r->bodyLen, items, 12, 0) : 0;
                if (cnt > 0) yt_append_video_grid(t, items, cnt, 12);
                else yt_account_note(t, r, "No liked videos returned.");
                if (items) free(items);
            }
        }
        if (r->body) free(r->body);
        else yt_account_note(t, r, "");
        free(r);
        doc_compute_layout(t);
        snprintf(t->status, sizeof(t->status), "YouTube Account (%s) | %s",
                 g_auth->userName[0] ? g_auth->userName : "OAuth", t->title);
        return;
    }

    /* Cookie-session path (cookies.txt imported!) */
    const char* ytUrl = s_ieq(route, "about:yt-liked") ? "https://www.youtube.com/playlist?list=LL"
                      : (s_ieq(route, "about:yt-playlists") ? "https://www.youtube.com/feed/playlists"
                                                            : "https://www.youtube.com/feed/subscriptions");
    s_copy(t->title, s_ieq(route, "about:yt-liked") ? "My Liked Videos (Cookies)" : "My Subscriptions (Cookies)", MAX_TITLE);
    doc_add_simple(t, t->title, LK_H2, 0, 0, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);

    HTTP_RESP* r = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (r)
    {
        if (http_fetch(ytUrl, 0, r, 10000) && r->body)
        {
            YT_VIDEO_ITEM* items = (YT_VIDEO_ITEM*)calloc(12, sizeof(YT_VIDEO_ITEM));
            int cnt = items ? parse_youtube_videos((const char*)r->body, r->bodyLen, items, 12) : 0;
            if (cnt > 0) yt_append_video_grid(t, items, cnt, 12);
            else doc_add_simple(t, "No videos parsed from YouTube feed (session cookies may be expired — re-import cookies.txt in Account).",
                                LK_QUOTE, 1, 0, 0, 0, 0, 0, 0, -1, -1, 0);
            if (items) free(items);
        }
        else doc_add_simple(t, "Failed fetching authenticated YouTube feed.", LK_QUOTE, 1, 0, 0, 0, 0, 0, 0, -1, -1, 0);
        if (r->body) free(r->body);
        free(r);
    }
    doc_compute_layout(t);
    snprintf(t->status, sizeof(t->status), "YouTube Cookie Session | %s", t->title);
}

/* ============================================================================
 * Live Naver Portal Engine (www.naver.com EAGER-DATA SSR + Real Thumbnails)
 * ============================================================================ */
static void naver_u8(const char* u8, char* dst, int cap)
{
    jg_utf8_to_euckr_copy(u8, u8 ? (unsigned int)strlen(u8) : 0U, dst, cap);
}

static void naver_lb_u8(LINE_BLD* lb, const char* u8, BYTE flags, DWORD fg, BYTE hasBg, DWORD bg, short linkIdx)
{
    char ek[128];
    naver_u8(u8, ek, sizeof(ek));
    for (int i = 0; ek[i]; i++)
        lb_append_char(lb, ek[i], flags, fg, hasBg, bg, linkIdx);
}

static int naver_extract_raw_str(const char* p, const char* limit, const char* needle, char* out, int cap)
{
    out[0] = '\0';
    int nlen = (int)strlen(needle);
    while (p + nlen < limit)
    {
        if (memcmp(p, needle, (size_t)nlen) == 0)
        {
            p += nlen;
            int o = 0;
            while (p < limit && *p && *p != '"' && o < cap - 1)
            {
                if (*p == '\\' && p + 1 < limit)
                {
                    p++;
                    if (*p == 'u' && p + 4 < limit)
                    {
                        int v = (hex_val(p[1]) << 12) | (hex_val(p[2]) << 8) | (hex_val(p[3]) << 4) | hex_val(p[4]);
                        if (v >= 32 && v < 127) out[o++] = (char)v;
                        p += 5; continue;
                    }
                    if (*p == '/') out[o++] = '/';
                    else if (*p == '\\') out[o++] = '\\';
                    else if (*p == '"') out[o++] = '"';
                    p++; continue;
                }
                out[o++] = *p++;
            }
            out[o] = '\0';
            return (o > 0);
        }
        p++;
    }
    return 0;
}

static int naver_is_home_url(const char* url)
{
    int isHttps = 0;
    char host[128], path[512];
    WORD port = 443;
    if (!parse_url(url, &isHttps, host, sizeof(host), &port, path, sizeof(path)))
        return 0;
    if (!s_ieq(host, "www.naver.com") && !s_ieq(host, "naver.com") && !s_ieq(host, "m.naver.com"))
        return 0;
    return (path[0] == '\0' || strcmp(path, "/") == 0 || (path[0] == '/' && path[1] == '?'));
}

static void naver_add_header_ui(TAB_STATE* t)
{
    DWORD naverGreen = RGB_W32(3, 199, 90);
    DWORD hdrBg = g_darkMode ? RGB_W32(8, 36, 22) : RGB_W32(230, 250, 238);

    /* Top Naver Service Bar */
    DOC_LINE* nav = doc_new_line(t, LK_NAV, 0, 0, 1, hdrBg, -1, 0);
    if (nav)
    {
        LINE_BLD lb; memset(&lb, 0, sizeof(lb));
        struct { const char* lbl; const char* url; } kSvcs[] = {
            { "NAVER", "https://www.naver.com/" },
            { "메일", "https://mail.naver.com/" },
            { "카페", "https://section.cafe.naver.com/" },
            { "블로그", "https://section.blog.naver.com/" },
            { "쇼핑", "https://shopping.naver.com/" },
            { "뉴스", "https://news.naver.com/" },
            { "증권", "https://finance.naver.com/" },
            { "부동산", "https://land.naver.com/" },
            { "지도", "https://map.naver.com/" },
            { "웹툰", "https://comic.naver.com/" },
            { "로그인", "https://nid.naver.com/nidlogin.login" }
        };
        for (int i = 0; i < (int)(sizeof(kSvcs) / sizeof(kSvcs[0])); i++)
        {
            if (i > 0) naver_lb_u8(&lb, " | ", 0, 0, 0, 0, -1);
            short lk = doc_add_link(t, kSvcs[i].url);
            BYTE fl = (i == 0) ? (SF_BOLD | SF_HAS_FG) : 0;
            DWORD fg = (i == 0) ? naverGreen : 0;
            naver_lb_u8(&lb, kSvcs[i].lbl, fl, fg, 0, 0, lk);
        }
        memcpy(nav->text, lb.buf, (size_t)lb.len + 1);
        nav->spanCount = (BYTE)lb.spanCount;
        for (int k = 0; k < lb.spanCount; k++) nav->spans[k] = lb.spans[k];
    }

    /* Brand Header */
    {
        char hbuf[96];
        naver_u8("NAVER - 네이버 메인 (실시간 포털)", hbuf, sizeof(hbuf));
        doc_add_simple(t, hbuf, LK_H1, 0, 0, SF_BOLD, 1, naverGreen, 1, hdrBg, -1, -1, 0);
    }

    /* Live Search Form -> https://search.naver.com/search.naver?query=... */
    if (t->formCount + 2 <= MAX_FORMS)
    {
        int fTxt = t->formCount++;
        DOC_FORM* ft = &t->forms[fTxt];
        memset(ft, 0, sizeof(*ft));
        ft->kind = FC_TEXT; ft->formGroup = 1;
        s_copy(ft->action, "https://search.naver.com/search.naver", MAX_URL);
        s_copy(ft->name, "query", 48);
        naver_u8("검색어를 입력해 주세요", ft->placeholder, sizeof(ft->placeholder));
        DOC_LINE* l1 = doc_new_line(t, LK_FORM_CTRL, 0, 0, 0, 0, -1, 0);
        if (l1) l1->formIdx = (short)fTxt;

        int fSub = t->formCount++;
        DOC_FORM* fs = &t->forms[fSub];
        memset(fs, 0, sizeof(*fs));
        fs->kind = FC_SUBMIT; fs->formGroup = 1;
        s_copy(fs->action, "https://search.naver.com/search.naver", MAX_URL);
        naver_u8("검색", fs->label, sizeof(fs->label));
        DOC_LINE* l2 = doc_new_line(t, LK_FORM_CTRL, 0, 0, 0, 0, -1, 0);
        if (l2) l2->formIdx = (short)fSub;
    }

    /* Modern YouTube Topic Filter Chips Row */
    DOC_LINE* chips = doc_new_line(t, LK_NAV, 0, 0, 0, 0, -1, 0);
    if (chips)
    {
        LINE_BLD cb; memset(&cb, 0, sizeof(cb));
        static const struct { const char* lbl; const char* url; } kChips[8] = {
            { "전체",      "https://www.youtube.com/" },
            { "인기 음악", "https://www.youtube.com/results?search_query=kpop+music+mv" },
            { "4K 자연",   "https://www.youtube.com/results?search_query=4k+nature+documentary" },
            { "실시간뉴스","https://www.youtube.com/results?search_query=korea+news+live" },
            { "한국 여행", "https://www.youtube.com/results?search_query=korea+travel+4k" },
            { "게임",      "https://www.youtube.com/results?search_query=gaming+highlights" },
            { "우주/과학", "https://www.youtube.com/results?search_query=nasa+space+4k" },
            { "코딩/테크", "https://www.youtube.com/results?search_query=programming+tech" }
        };
        for (int i = 0; i < 8; i++)
        {
            if (i > 0) naver_lb_u8(&cb, "   |   ", 0, 0, 0, 0, -1);
            short lk = doc_add_link(t, kChips[i].url);
            naver_lb_u8(&cb, kChips[i].lbl, (i == 0) ? (SF_BOLD | SF_HAS_FG) : SF_BOLD,
                        (i == 0) ? RGB_W32(239, 68, 68) : 0, 0, 0, lk);
        }
        memcpy(chips->text, cb.buf, (size_t)cb.len + 1);
        chips->spanCount = (BYTE)cb.spanCount;
        for (int k = 0; k < cb.spanCount; k++) chips->spans[k] = cb.spans[k];
    }
    doc_new_line(t, LK_HR, 0, 0, 0, 0, -1, 0);
}

static void load_naver_home(TAB_STATE* t, const char* reqUrl)
{
    const char* fetchUrl = "https://www.naver.com/";
    s_copy(t->url, reqUrl && reqUrl[0] ? reqUrl : fetchUrl, MAX_URL);
    s_copy(t->title, "NAVER", MAX_TITLE);
    snprintf(t->status, sizeof(t->status), "Connecting to www.naver.com (TLS 1.3)...");
    if (t == g_tabs[g_activeTab]) { sync_url_bar_from_active(); paint_all(); }

    HTTP_RESP* resp = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!resp) return;
    if (!http_fetch(fetchUrl, 0, resp, 12000) || !resp->body || resp->bodyLen < 256)
    {
        char err[768];
        snprintf(err, sizeof(err),
            "<html><head><title>NAVER Error</title></head><body><h1>Unable to reach www.naver.com</h1>"
            "<blockquote>%s</blockquote><p><a href=\"about:home\">&larr; Start Page</a></p></body></html>",
            resp->errorMsg);
        load_virtual_html(t, fetchUrl, err, resp->errorMsg);
        if (resp->body) free(resp->body);
        free(resp);
        return;
    }

    if (t->rawBody) free(t->rawBody);
    t->rawBody = resp->body; t->rawLen = resp->bodyLen;
    t->httpStatus = resp->statusCode;
    t->tlsVer = resp->tlsVer;
    s_copy(t->tlsInfo, resp->tlsInfo, sizeof(t->tlsInfo));
    s_copy(t->contentType, resp->contentType, sizeof(t->contentType));
    s_copy(t->headers, resp->headers, sizeof(t->headers));
    free(resp);

    const char* html = (const char*)t->rawBody;
    const char* end  = html + t->rawLen;

    /* If Naver ever stops embedding EAGER-DATA JSON, fall back to upgraded Hangul HTML parser */
    if (!strstr(html, "window[\"EAGER-DATA\"]"))
    {
        char mr[MAX_URL];
        parse_html_document(t, html, t->rawLen, mr, sizeof(mr));
        snprintf(t->status, sizeof(t->status), "%s | %s | %d B", t->tlsInfo, t->title, (int)t->rawLen);
        return;
    }

    t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
    tab_free_images(t);
    if (t->video) wv_close(t->video);
    if (t->js) js_reset(t->js);
    t->jsConsoleOpen = 0;
    t->scrollY = 0;
    s_copy(t->title, "NAVER", MAX_TITLE);

    naver_add_header_ui(t);
    DWORD naverGreen = RGB_W32(3, 199, 90);
    int newsCount = 0, pressCount = 0, feedCount = 0;

    /* 1. Live Breaking News (PC-NEWSSTAND-YONHAP) */
    const char* yPos = strstr(html, "window[\"EAGER-DATA\"][\"PC-NEWSSTAND-YONHAP\"]");
    if (yPos)
    {
        const char* yEnd = strstr(yPos + 40, "window[\"EAGER-DATA\"]");
        if (!yEnd || yEnd > end) yEnd = yPos + 12000;
        if (yEnd > end) yEnd = end;

        char hdr[96];
        naver_u8("[실시간 연합뉴스 속보]", hdr, sizeof(hdr));
        doc_add_simple(t, hdr, LK_H2, 0, 0, SF_BOLD, 1, naverGreen, 0, 0, -1, -1, 0);

        const char* p = yPos;
        while (p < yEnd && newsCount < 10)
        {
            const char* hit = strstr(p, "\"MATERIAL-PC-NEWS-ONELINE\"");
            if (!hit || hit >= yEnd) break;
            const char* objEnd = hit + 900;
            if (objEnd > yEnd) objEnd = yEnd;
            char nTitle[120], nUrl[MAX_URL];
            if (yt_extract_quoted_after(hit, objEnd, "\"title\":\"", nTitle, sizeof(nTitle)) &&
                naver_extract_raw_str(hit, objEnd, "\"url\":\"", nUrl, sizeof(nUrl)))
            {
                short lk = doc_add_link(t, nUrl);
                char row[MAX_LINE_TEXT];
                int pre = snprintf(row, sizeof(row), "%2d. ", newsCount + 1);
                int maxT = jg_euckr_safe_len(nTitle, MAX_LINE_TEXT - pre - 1);
                if (maxT > 0) memcpy(row + pre, nTitle, (size_t)maxT);
                row[pre + maxT] = '\0';
                doc_add_simple(t, row, LK_TEXT, 1, 0, 0, 0, 0, 0, 0, lk, -1, 0);
                newsCount++;
            }
            p = hit + 26;
        }
        doc_new_line(t, LK_HR, 0, 0, 0, 0, -1, 0);
    }

    /* 2. Newsstand Category Tabs + Press Outlets (CAS-MINICONTENT-PC-TAB-META + PC-MEDIA-WRAPPER) */
    const char* tPos = strstr(html, "window[\"EAGER-DATA\"][\"CAS-MINICONTENT-PC-TAB-META\"]");
    if (tPos)
    {
        const char* tEnd = strstr(tPos + 40, "window[\"EAGER-DATA\"]");
        if (!tEnd || tEnd > end) tEnd = tPos + 6000;
        if (tEnd > end) tEnd = end;
        DOC_LINE* tabLn = doc_new_line(t, LK_ASIDE, 0, 0, 0, 0, -1, 0);
        if (tabLn)
        {
            LINE_BLD lb; memset(&lb, 0, sizeof(lb));
            naver_lb_u8(&lb, "뉴스스탠드: ", SF_BOLD, naverGreen, 0, 0, -1);
            const char* p = tPos;
            int tc = 0;
            while (p < tEnd && tc < 10)
            {
                const char* hit = strstr(p, "\"name\":\"");
                if (!hit || hit >= tEnd) break;
                char tName[32];
                if (yt_extract_quoted_after(hit, tEnd, "\"name\":\"", tName, sizeof(tName)) && tName[0])
                {
                    if (tc > 0) naver_lb_u8(&lb, " | ", 0, 0, 0, 0, -1);
                    for (int k = 0; tName[k]; k++)
                        lb_append_char(&lb, tName[k], 0, 0, 0, 0, -1);
                    tc++;
                }
                p = hit + 8;
            }
            memcpy(tabLn->text, lb.buf, (size_t)lb.len + 1);
            tabLn->spanCount = (BYTE)lb.spanCount;
            for (int k = 0; k < lb.spanCount; k++) tabLn->spans[k] = lb.spans[k];
        }
    }

    const char* mPos = strstr(html, "window[\"EAGER-DATA\"][\"PC-MEDIA-WRAPPER\"]");
    if (mPos)
    {
        const char* mEnd = strstr(mPos + 40, "window[\"EAGER-DATA\"]");
        if (!mEnd || mEnd > end) mEnd = end;
        char hdr[96];
        naver_u8("[주요 언론사] (클릭하여 네이버 뉴스 이동)", hdr, sizeof(hdr));
        doc_add_simple(t, hdr, LK_H3, 0, 0, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);

        LINE_BLD lb; memset(&lb, 0, sizeof(lb));
        const char* p = mPos;
        int col = 0;
        while (p < mEnd && pressCount < 24)
        {
            const char* hit = strstr(p, "\"PC-NEWSSTAND-PRESS-BLOCK\"");
            if (!hit || hit >= mEnd) break;
            const char* objEnd = hit + 700;
            if (objEnd > mEnd) objEnd = mEnd;
            char pName[40], pId[16];
            if (yt_extract_quoted_after(hit, objEnd, "\"name\":\"", pName, sizeof(pName)))
            {
                naver_extract_raw_str(hit, objEnd, "\"pid\":\"", pId, sizeof(pId));
                char pUrl[MAX_URL];
                if (pId[0]) snprintf(pUrl, sizeof(pUrl), "https://news.naver.com/main/list.naver?mode=LPOD&mid=sec&oid=%s", pId);
                else s_copy(pUrl, "https://news.naver.com/", sizeof(pUrl));
                short lk = doc_add_link(t, pUrl);
                if (col > 0) naver_lb_u8(&lb, "  |  ", 0, 0, 0, 0, -1);
                int take = jg_euckr_safe_len(pName, 20);
                for (int k = 0; k < take; k++)
                    lb_append_char(&lb, pName[k], 0, 0, 0, 0, lk);
                col++; pressCount++;
                if (col >= 4 || lb.len >= 76)
                {
                    lb_flush_id(t, &lb, LK_TEXT, 1, 0, 0, 0, -1, 0, 0, 0);
                    col = 0;
                }
            }
            p = hit + 26;
        }
        if (lb.len > 0) lb_flush_id(t, &lb, LK_TEXT, 1, 0, 0, 0, -1, 0, 0, 0);
        doc_new_line(t, LK_HR, 0, 0, 0, 0, -1, 0);
    }

    /* 3. Live Interest Feed / Webtoon Cards with Real JPEG/PNG Thumbnails (PC-FEED-WRAPPER) */
    const char* fPos = strstr(html, "window[\"EAGER-DATA\"][\"PC-FEED-WRAPPER\"]");
    int firstImg = t->imageCount;
    if (fPos)
    {
        const char* fEnd = strstr(fPos + 40, "window[\"EAGER-DATA\"]");
        if (!fEnd || fEnd > end) fEnd = end;
        char hdr[96];
        naver_u8("[추천*관심사 피드 & 웹툰]", hdr, sizeof(hdr));
        doc_add_simple(t, hdr, LK_H2, 0, 0, SF_BOLD, 1, naverGreen, 0, 0, -1, -1, 0);

        char fTitles[12][96];
        char fUrls[12][MAX_URL];
        const char* p = fPos;
        while (p < fEnd && feedCount < 12)
        {
            const char* hit = strstr(p, "\"MATERIAL-PC-FEED\"");
            if (!hit || hit >= fEnd) break;
            const char* objEnd = hit + 2048;
            if (objEnd > fEnd) objEnd = fEnd;
            char fTitle[120], fUrl[MAX_URL], imgUrl[MAX_URL];
            fUrl[0] = imgUrl[0] = '\0';
            if (yt_extract_quoted_after(hit, objEnd, "\"title\":\"", fTitle, sizeof(fTitle)) &&
                naver_extract_raw_str(hit, objEnd, "\"url\":\"", fUrl, sizeof(fUrl)))
            {
                const char* imgObj = strstr(hit, "\"image\":{");
                if (imgObj && imgObj < objEnd)
                    naver_extract_raw_str(imgObj, objEnd, "\"url\":\"", imgUrl, sizeof(imgUrl));

                s_copy(fTitles[feedCount], fTitle, sizeof(fTitles[0]));
                s_copy(fUrls[feedCount], fUrl, sizeof(fUrls[0]));

                if (imgUrl[0] && (t->imageCount - firstImg) < 8 && t->imageCount < MAX_IMAGES)
                {
                    int ii = t->imageCount++;
                    DOC_IMAGE* im = &t->images[ii];
                    memset(im, 0, sizeof(*im));
                    s_copy(im->src, imgUrl, MAX_URL);
                    im->linkIdx = doc_add_link(t, fUrl);
                    int altLen = jg_euckr_safe_len(fTitle, (int)sizeof(im->alt) - 1);
                    memcpy(im->alt, fTitle, (size_t)altLen);
                    im->alt[altLen] = '\0';
                }
                feedCount++;
            }
            p = hit + 18;
        }

        int added = t->imageCount - firstImg;
        for (int i = 0; i < added; i += 4)
        {
            DOC_LINE* rln = doc_new_line(t, LK_IMG_ROW, 0, 0, 0, 0, -1, 0);
            if (!rln) break;
            rln->rowImgCount = 0;
            for (int c = 0; c < 4 && (i + c) < added; c++)
                rln->rowImgs[rln->rowImgCount++] = (short)(firstImg + i + c);
        }

        for (int i = 0; i < feedCount; i++)
        {
            short lk = doc_add_link(t, fUrls[i]);
            char row[MAX_LINE_TEXT];
            int pre = snprintf(row, sizeof(row), "%2d. ", i + 1);
            int maxT = jg_euckr_safe_len(fTitles[i], MAX_LINE_TEXT - pre - 1);
            if (maxT > 0) memcpy(row + pre, fTitles[i], (size_t)maxT);
            row[pre + maxT] = '\0';
            doc_add_simple(t, row, LK_TEXT, 1, 0, 0, 0, 0, 0, 0, lk, -1, 0);
        }
    }

    doc_compute_layout(t);

    /* Progressive load of live JPEG/PNG thumbnails from s.pstatic.net */
    int addedImgs = t->imageCount - firstImg;
    for (int i = 0; i < addedImgs; i++)
    {
        snprintf(t->status, sizeof(t->status), "NAVER: loading thumbnail %d/%d...", i + 1, addedImgs);
        load_inline_image(t, firstImg + i);
        if (t == g_tabs[g_activeTab] && ((i % 2) == 1 || i + 1 == addedImgs)) paint_all();
    }

    snprintf(t->status, sizeof(t->status), "%s | NAVER (%d news, %d press, %d feed, %d B)",
             t->tlsInfo[0] ? t->tlsInfo : "TLS 1.3", newsCount, pressCount, feedCount, (int)t->rawLen);
}

/* ============================================================================
 * Native Naver Webtoon Reader (comic.naver.com / m.comic.naver.com)
 * Uses weekday titlelist JSON API + Mobile HTML episode/viewer pages (no JS).
 * ============================================================================ */
static const char* WT_MOBILE_UA =
    "Mozilla/5.0 (iPhone; CPU iPhone OS 17_0 like Mac OS X) AppleWebKit/605.1.15 "
    "(KHTML, like Gecko) Version/17.0 Mobile/15E148 Safari/604.1";

static void webtoon_add_header_ui(TAB_STATE* t, const char* activeWeek)
{
    DWORD naverGreen = RGB_W32(3, 199, 90);
    DWORD hdrBg = g_darkMode ? RGB_W32(8, 36, 22) : RGB_W32(230, 250, 238);

    DOC_LINE* nav = doc_new_line(t, LK_NAV, 0, 0, 1, hdrBg, -1, 0);
    if (nav)
    {
        LINE_BLD lb; memset(&lb, 0, sizeof(lb));
        struct { const char* lbl; const char* key; const char* url; } kDays[] = {
            { "NAVER", "",    "https://www.naver.com/" },
            { "월",    "mon", "https://comic.naver.com/webtoon?week=mon" },
            { "화",    "tue", "https://comic.naver.com/webtoon?week=tue" },
            { "수",    "wed", "https://comic.naver.com/webtoon?week=wed" },
            { "목",    "thu", "https://comic.naver.com/webtoon?week=thu" },
            { "금",    "fri", "https://comic.naver.com/webtoon?week=fri" },
            { "토",    "sat", "https://comic.naver.com/webtoon?week=sat" },
            { "일",    "sun", "https://comic.naver.com/webtoon?week=sun" }
        };
        for (int i = 0; i < (int)(sizeof(kDays) / sizeof(kDays[0])); i++)
        {
            if (i > 0) naver_lb_u8(&lb, " | ", 0, 0, 0, 0, -1);
            short lk = doc_add_link(t, kDays[i].url);
            int isAct = (activeWeek && activeWeek[0] && kDays[i].key[0] && s_ieq(activeWeek, kDays[i].key));
            BYTE fl = (isAct || i == 0) ? (SF_BOLD | SF_HAS_FG) : 0;
            DWORD fg = (isAct || i == 0) ? naverGreen : 0;
            naver_lb_u8(&lb, kDays[i].lbl, fl, fg, 0, 0, lk);
        }
        memcpy(nav->text, lb.buf, (size_t)lb.len + 1);
        nav->spanCount = (BYTE)lb.spanCount;
        for (int k = 0; k < lb.spanCount; k++) nav->spans[k] = lb.spans[k];
    }
}

static int wt_parse_int_after(const char* p, const char* limit, const char* needle)
{
    const char* hit = strstr(p, needle);
    if (!hit || hit >= limit) return 0;
    hit += strlen(needle);
    while (hit < limit && (*hit == ' ' || *hit == '\t' || *hit == '"')) hit++;
    int val = 0, got = 0;
    while (hit < limit && *hit >= '0' && *hit <= '9') { val = val * 10 + (*hit - '0'); got = 1; hit++; }
    return got ? val : 0;
}

static void load_webtoon_home(TAB_STATE* t, const char* reqUrl)
{
    char week[16];
    week[0] = '\0';
    extract_query_param(reqUrl, "week", week, sizeof(week));
    if (!week[0]) s_copy(week, "mon", sizeof(week));
    if (s_ieq(week, "dailyPlus") || s_ieq(week, "finish")) s_copy(week, "mon", sizeof(week));

    char apiUrl[256];
    snprintf(apiUrl, sizeof(apiUrl),
             "https://comic.naver.com/api/webtoon/titlelist/weekday?week=%s&order=user", week);
    s_copy(t->url, reqUrl && reqUrl[0] ? reqUrl : "https://comic.naver.com/webtoon?week=mon", MAX_URL);
    s_copy(t->title, "NAVER Webtoon", MAX_TITLE);
    snprintf(t->status, sizeof(t->status), "Loading NAVER Webtoon (%s)...", week);
    if (t == g_tabs[g_activeTab]) { sync_url_bar_from_active(); paint_all(); }

    HTTP_RESP* resp = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!resp) return;
    if (!http_fetch_ex(apiUrl, 0, 0, 0, "Referer: https://comic.naver.com/\r\n", resp, 12000)
        || !resp->body || resp->bodyLen < 64)
    {
        char err[768];
        snprintf(err, sizeof(err),
            "<html><head><title>Webtoon Error</title></head><body><h1>Unable to load NAVER Webtoon</h1>"
            "<blockquote>%s (HTTP %d)</blockquote><p><a href=\"https://www.naver.com/\">&larr; NAVER</a></p></body></html>",
            resp->errorMsg, resp->statusCode);
        load_virtual_html(t, t->url, err, resp->errorMsg);
        if (resp->body) free(resp->body);
        free(resp);
        return;
    }

    if (t->rawBody) free(t->rawBody);
    t->rawBody = resp->body; t->rawLen = resp->bodyLen;
    t->httpStatus = resp->statusCode;
    t->tlsVer = resp->tlsVer;
    s_copy(t->tlsInfo, resp->tlsInfo, sizeof(t->tlsInfo));
    s_copy(t->contentType, resp->contentType, sizeof(t->contentType));
    s_copy(t->headers, resp->headers, sizeof(t->headers));
    free(resp);

    t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
    tab_free_images(t);
    if (t->video) wv_close(t->video);
    if (t->js) js_reset(t->js);
    t->jsConsoleOpen = 0;
    t->scrollY = 0;

    DWORD naverGreen = RGB_W32(3, 199, 90);
    DWORD hdrBg = g_darkMode ? RGB_W32(8, 36, 22) : RGB_W32(230, 250, 238);
    webtoon_add_header_ui(t, week);

    {
        char hbuf[96];
        char tmp[64];
        snprintf(tmp, sizeof(tmp), "NAVER 웹툰 - 요일별 인기순 (%s)", week);
        naver_u8(tmp, hbuf, sizeof(hbuf));
        doc_add_simple(t, hbuf, LK_H1, 0, 0, SF_BOLD, 1, naverGreen, 1, hdrBg, -1, -1, 0);
    }
    doc_new_line(t, LK_HR, 0, 0, 0, 0, -1, 0);

    const char* js = (const char*)t->rawBody;
    const char* end = js + t->rawLen;
    const char* arr = strstr(js, "\"titleList\":[");
    const char* p = arr ? (arr + 13) : js;

    int firstImg = t->imageCount;
    int count = 0;
    char wTitles[24][96];
    char wUrls[24][MAX_URL];

    while (p < end && count < 24)
    {
        const char* hit = strstr(p, "\"titleId\":");
        if (!hit || hit >= end) break;
        const char* objEnd = strchr(hit, '}');
        if (!objEnd || objEnd > end) objEnd = hit + 1024;
        if (objEnd > end) objEnd = end;

        int tid = wt_parse_int_after(hit, objEnd, "\"titleId\":");
        char tName[120], thumbUrl[MAX_URL];
        tName[0] = thumbUrl[0] = '\0';
        if (tid > 0 && yt_extract_quoted_after(hit, objEnd, "\"titleName\":\"", tName, sizeof(tName)))
        {
            naver_extract_raw_str(hit, objEnd, "\"thumbnailUrl\":\"", thumbUrl, sizeof(thumbUrl));
            snprintf(wUrls[count], MAX_URL, "https://m.comic.naver.com/webtoon/list?titleId=%d", tid);
            s_copy(wTitles[count], tName, sizeof(wTitles[0]));

            if (thumbUrl[0] && (t->imageCount - firstImg) < 12 && t->imageCount < MAX_IMAGES)
            {
                int ii = t->imageCount++;
                DOC_IMAGE* im = &t->images[ii];
                memset(im, 0, sizeof(*im));
                s_copy(im->src, thumbUrl, MAX_URL);
                im->linkIdx = doc_add_link(t, wUrls[count]);
                int al = jg_euckr_safe_len(tName, (int)sizeof(im->alt) - 1);
                if (al > 0) memcpy(im->alt, tName, (size_t)al);
                im->alt[al] = '\0';
            }
            count++;
        }
        p = (objEnd > hit) ? (objEnd + 1) : (hit + 10);
    }

    int added = t->imageCount - firstImg;
    for (int i = 0; i < added; i += 4)
    {
        DOC_LINE* rln = doc_new_line(t, LK_IMG_ROW, 0, 0, 0, 0, -1, 0);
        if (!rln) break;
        rln->rowImgCount = 0;
        for (int c = 0; c < 4 && (i + c) < added; c++)
            rln->rowImgs[rln->rowImgCount++] = (short)(firstImg + i + c);
    }
    doc_new_line(t, LK_HR, 0, 0, 0, 0, -1, 0);

    for (int i = 0; i < count; i++)
    {
        short lk = doc_add_link(t, wUrls[i]);
        char row[MAX_LINE_TEXT];
        int pre = snprintf(row, sizeof(row), "%2d. ", i + 1);
        int maxT = jg_euckr_safe_len(wTitles[i], MAX_LINE_TEXT - pre - 1);
        if (maxT > 0) memcpy(row + pre, wTitles[i], (size_t)maxT);
        row[pre + maxT] = '\0';
        doc_add_simple(t, row, LK_TEXT, 1, 0, 0, 0, 0, 0, 0, lk, -1, 0);
    }

    doc_compute_layout(t);

    for (int i = 0; i < added; i++)
    {
        snprintf(t->status, sizeof(t->status), "Webtoon: loading cover %d/%d...", i + 1, added);
        load_inline_image(t, firstImg + i);
        if (t == g_tabs[g_activeTab] && ((i % 2) == 1 || i + 1 == added)) paint_all();
    }

    snprintf(t->status, sizeof(t->status), "%s | NAVER Webtoon [%s] (%d titles)",
             t->tlsInfo[0] ? t->tlsInfo : "TLS 1.3", week, count);
}

static void load_webtoon_list(TAB_STATE* t, const char* titleId)
{
    char fetchUrl[256];
    snprintf(fetchUrl, sizeof(fetchUrl), "https://m.comic.naver.com/webtoon/list?titleId=%s", titleId);
    s_copy(t->url, fetchUrl, MAX_URL);
    s_copy(t->title, "Webtoon Episodes", MAX_TITLE);
    snprintf(t->status, sizeof(t->status), "Loading episode list (titleId=%s)...", titleId);
    if (t == g_tabs[g_activeTab]) { sync_url_bar_from_active(); paint_all(); }

    HTTP_RESP* resp = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!resp) return;
    if (!http_fetch_ex(fetchUrl, 0, 0, WT_MOBILE_UA, "Referer: https://m.comic.naver.com/\r\n", resp, 12000)
        || !resp->body || resp->bodyLen < 256)
    {
        char err[768];
        snprintf(err, sizeof(err),
            "<html><head><title>Webtoon Error</title></head><body><h1>Unable to load episode list</h1>"
            "<blockquote>%s (HTTP %d)</blockquote><p><a href=\"https://comic.naver.com/webtoon?week=mon\">&larr; Webtoon</a></p></body></html>",
            resp->errorMsg, resp->statusCode);
        load_virtual_html(t, fetchUrl, err, resp->errorMsg);
        if (resp->body) free(resp->body);
        free(resp);
        return;
    }

    if (t->rawBody) free(t->rawBody);
    t->rawBody = resp->body; t->rawLen = resp->bodyLen;
    t->httpStatus = resp->statusCode;
    t->tlsVer = resp->tlsVer;
    s_copy(t->tlsInfo, resp->tlsInfo, sizeof(t->tlsInfo));
    s_copy(t->contentType, resp->contentType, sizeof(t->contentType));
    s_copy(t->headers, resp->headers, sizeof(t->headers));
    free(resp);

    t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
    tab_free_images(t);
    if (t->video) wv_close(t->video);
    if (t->js) js_reset(t->js);
    t->jsConsoleOpen = 0;
    t->scrollY = 0;

    DWORD naverGreen = RGB_W32(3, 199, 90);
    DWORD hdrBg = g_darkMode ? RGB_W32(8, 36, 22) : RGB_W32(230, 250, 238);
    webtoon_add_header_ui(t, "");

    const char* html = (const char*)t->rawBody;
    const char* end = html + t->rawLen;

    /* Extract <title>...</title> */
    char pageTitle[96]; pageTitle[0] = '\0';
    const char* ts = strstr(html, "<title>");
    if (ts)
    {
        ts += 7;
        const char* te = strstr(ts, "</title>");
        if (te && te > ts)
        {
            int tl = (int)(te - ts);
            if (tl > 90) tl = 90;
            char rawT[96];
            memcpy(rawT, ts, (size_t)tl); rawT[tl] = '\0';
            jg_utf8_to_euckr_copy(rawT, (unsigned int)tl, pageTitle, sizeof(pageTitle));
        }
    }
    if (pageTitle[0]) s_copy(t->title, pageTitle, MAX_TITLE);

    doc_add_simple(t, pageTitle[0] ? pageTitle : "NAVER Webtoon", LK_H1, 0, 0, SF_BOLD, 1, naverGreen, 1, hdrBg, -1, -1, 0);

    {
        char backLbl[48];
        naver_u8("<- 요일별 웹툰 목록으로", backLbl, sizeof(backLbl));
        short blk = doc_add_link(t, "https://comic.naver.com/webtoon?week=mon");
        doc_add_simple(t, backLbl, LK_TEXT, 1, 0, SF_BOLD, 1, naverGreen, 0, 0, blk, -1, 0);
    }
    doc_new_line(t, LK_HR, 0, 0, 0, 0, -1, 0);

    int eps[32];
    int epCount = 0;
    char needle[64];
    snprintf(needle, sizeof(needle), "/webtoon/detail?titleId=%s", titleId);
    const char* p = html;
    while (p < end && epCount < 24)
    {
        const char* hit = strstr(p, needle);
        if (!hit || hit >= end) break;
        const char* np = hit + strlen(needle);
        int epNo = 0;
        if (memcmp(np, "&amp;no=", 8) == 0) np += 8;
        else if (memcmp(np, "&no=", 4) == 0) np += 4;
        else { p = hit + 10; continue; }
        while (np < end && *np >= '0' && *np <= '9') { epNo = epNo * 10 + (*np - '0'); np++; }
        if (epNo > 0)
        {
            int dup = 0;
            for (int i = 0; i < epCount; i++) if (eps[i] == epNo) { dup = 1; break; }
            if (!dup) eps[epCount++] = epNo;
        }
        p = np;
    }

    for (int i = 0; i < epCount; i++)
    {
        char epUrl[256], epLbl[64], epLblU8[64];
        snprintf(epUrl, sizeof(epUrl), "https://m.comic.naver.com/webtoon/detail?titleId=%s&no=%d&p=1", titleId, eps[i]);
        snprintf(epLblU8, sizeof(epLblU8), "%d화 보기", eps[i]);
        naver_u8(epLblU8, epLbl, sizeof(epLbl));
        short lk = doc_add_link(t, epUrl);
        doc_add_simple(t, epLbl, LK_TEXT, 1, 0, 0, 0, 0, 0, 0, lk, -1, 0);
    }

    /* Quick 1화 button if not in first page */
    {
        char ep1Url[256], ep1Lbl[48];
        snprintf(ep1Url, sizeof(ep1Url), "https://m.comic.naver.com/webtoon/detail?titleId=%s&no=1&p=1", titleId);
        naver_u8("1화부터 처음 보기", ep1Lbl, sizeof(ep1Lbl));
        doc_new_line(t, LK_HR, 0, 0, 0, 0, -1, 0);
        short lk = doc_add_link(t, ep1Url);
        doc_add_simple(t, ep1Lbl, LK_TEXT, 1, 0, SF_BOLD, 1, naverGreen, 0, 0, lk, -1, 0);
    }

    doc_compute_layout(t);
    snprintf(t->status, sizeof(t->status), "%s | %s (%d episodes)",
             t->tlsInfo[0] ? t->tlsInfo : "TLS 1.3", t->title, epCount);
}

static void wt_add_viewer_nav(TAB_STATE* t, const char* titleId, int epNo, int page, int totalPages)
{
    DWORD naverGreen = RGB_W32(3, 199, 90);
    DWORD hdrBg = g_darkMode ? RGB_W32(8, 36, 22) : RGB_W32(230, 250, 238);
    DOC_LINE* ln = doc_new_line(t, LK_NAV, 0, 0, 1, hdrBg, -1, 0);
    if (!ln) return;
    LINE_BLD lb; memset(&lb, 0, sizeof(lb));
    char u[256], lbl[64];

    if (epNo > 1)
    {
        snprintf(u, sizeof(u), "https://m.comic.naver.com/webtoon/detail?titleId=%s&no=%d&p=1", titleId, epNo - 1);
        naver_lb_u8(&lb, "이전화", SF_BOLD | SF_HAS_FG, naverGreen, 0, 0, doc_add_link(t, u));
        naver_lb_u8(&lb, " | ", 0, 0, 0, 0, -1);
    }
    snprintf(u, sizeof(u), "https://m.comic.naver.com/webtoon/list?titleId=%s", titleId);
    naver_lb_u8(&lb, "목록", 0, 0, 0, 0, doc_add_link(t, u));
    naver_lb_u8(&lb, " | ", 0, 0, 0, 0, -1);

    snprintf(lbl, sizeof(lbl), "[%d화 p.%d/%d]", epNo, page, totalPages);
    naver_lb_u8(&lb, lbl, SF_BOLD, 0, 0, 0, -1);

    if (page > 1)
    {
        naver_lb_u8(&lb, " | ", 0, 0, 0, 0, -1);
        snprintf(u, sizeof(u), "https://m.comic.naver.com/webtoon/detail?titleId=%s&no=%d&p=%d", titleId, epNo, page - 1);
        naver_lb_u8(&lb, "이전컷", SF_BOLD | SF_HAS_FG, naverGreen, 0, 0, doc_add_link(t, u));
    }
    if (page < totalPages)
    {
        naver_lb_u8(&lb, " | ", 0, 0, 0, 0, -1);
        snprintf(u, sizeof(u), "https://m.comic.naver.com/webtoon/detail?titleId=%s&no=%d&p=%d", titleId, epNo, page + 1);
        naver_lb_u8(&lb, "다음컷", SF_BOLD | SF_HAS_FG, naverGreen, 0, 0, doc_add_link(t, u));
    }
    naver_lb_u8(&lb, " | ", 0, 0, 0, 0, -1);
    snprintf(u, sizeof(u), "https://m.comic.naver.com/webtoon/detail?titleId=%s&no=%d&p=1", titleId, epNo + 1);
    naver_lb_u8(&lb, "다음화", SF_BOLD | SF_HAS_FG, naverGreen, 0, 0, doc_add_link(t, u));

    memcpy(ln->text, lb.buf, (size_t)lb.len + 1);
    ln->spanCount = (BYTE)lb.spanCount;
    for (int k = 0; k < lb.spanCount; k++) ln->spans[k] = lb.spans[k];
}

static void load_webtoon_viewer(TAB_STATE* t, const char* titleId, int epNo, int page)
{
    if (epNo < 1) epNo = 1;
    if (page < 1) page = 1;
    char fetchUrl[256];
    snprintf(fetchUrl, sizeof(fetchUrl), "https://m.comic.naver.com/webtoon/detail?titleId=%s&no=%d", titleId, epNo);
    snprintf(t->url, MAX_URL, "%s&p=%d", fetchUrl, page);
    snprintf(t->title, MAX_TITLE, "Webtoon %d", epNo);
    snprintf(t->status, sizeof(t->status), "Loading episode %d (page %d)...", epNo, page);
    if (t == g_tabs[g_activeTab]) { sync_url_bar_from_active(); paint_all(); }

    HTTP_RESP* resp = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!resp) return;
    if (!http_fetch_ex(fetchUrl, 0, 0, WT_MOBILE_UA, "Referer: https://m.comic.naver.com/\r\n", resp, 12000)
        || !resp->body || resp->bodyLen < 256)
    {
        char err[768];
        snprintf(err, sizeof(err),
            "<html><head><title>Webtoon Error</title></head><body><h1>Unable to load episode %d</h1>"
            "<blockquote>%s (HTTP %d)</blockquote><p><a href=\"https://m.comic.naver.com/webtoon/list?titleId=%s\">&larr; Episode List</a></p></body></html>",
            epNo, resp->errorMsg, resp->statusCode, titleId);
        load_virtual_html(t, t->url, err, resp->errorMsg);
        if (resp->body) free(resp->body);
        free(resp);
        return;
    }

    if (t->rawBody) free(t->rawBody);
    t->rawBody = resp->body; t->rawLen = resp->bodyLen;
    t->httpStatus = resp->statusCode;
    t->tlsVer = resp->tlsVer;
    s_copy(t->tlsInfo, resp->tlsInfo, sizeof(t->tlsInfo));
    s_copy(t->contentType, resp->contentType, sizeof(t->contentType));
    s_copy(t->headers, resp->headers, sizeof(t->headers));
    free(resp);

    t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
    tab_free_images(t);
    if (t->video) wv_close(t->video);
    if (t->js) js_reset(t->js);
    t->jsConsoleOpen = 0;
    t->scrollY = 0;

    /* Extract all comic cut JPEGs (skip static/agerate icons) */
    const char* html = (const char*)t->rawBody;
    const char* end = html + t->rawLen;
    static char cutUrls[256][192];
    int cutCount = 0;
    const char* p = html;
    while (p < end && cutCount < 256)
    {
        const char* hit = strstr(p, "https://image-comic.pstatic.net/mobilewebimg/");
        if (!hit || hit >= end) break;
        const char* q = hit;
        int len = 0;
        while (q < end && *q != '"' && *q != '\'' && *q != ')' && *q != ' ' && *q != '<' && len < 190)
        {
            q++; len++;
        }
        if (len > 48 && len < 190)
        {
            char cand[192];
            memcpy(cand, hit, (size_t)len); cand[len] = '\0';
            if ((strstr(cand, ".jpg") || strstr(cand, ".png") || strstr(cand, ".jpeg")) &&
                !strstr(cand, "static/agerate"))
            {
                int dup = 0;
                for (int i = 0; i < cutCount; i++) if (strcmp(cutUrls[i], cand) == 0) { dup = 1; break; }
                if (!dup) s_copy(cutUrls[cutCount++], cand, sizeof(cutUrls[0]));
            }
        }
        p = (q > hit) ? q : (hit + 16);
    }

    const int perPage = 20;
    int totalPages = (cutCount > 0) ? ((cutCount + perPage - 1) / perPage) : 1;
    if (page > totalPages) page = totalPages;
    int startCut = (page - 1) * perPage;
    int endCut = startCut + perPage;
    if (endCut > cutCount) endCut = cutCount;

    wt_add_viewer_nav(t, titleId, epNo, page, totalPages);

    int firstImg = t->imageCount;
    for (int i = startCut; i < endCut && t->imageCount < MAX_IMAGES; i++)
    {
        int ii = t->imageCount++;
        DOC_IMAGE* im = &t->images[ii];
        memset(im, 0, sizeof(*im));
        s_copy(im->src, cutUrls[i], MAX_URL);
        im->fullView = 1;
        im->linkIdx = -1;
        snprintf(im->alt, sizeof(im->alt), "Cut %d/%d", i + 1, cutCount);
        DOC_LINE* ln = doc_new_line(t, LK_IMAGE, 0, 0, 0, 0, -1, 0);
        if (ln) ln->imgIdx = (short)ii;
    }

    if (cutCount == 0)
    {
        char msg[96];
        naver_u8("이 회차는 로그인/유료 회차이거나 이미지가 없습니다.", msg, sizeof(msg));
        doc_add_simple(t, msg, LK_QUOTE, 0, 0, 0, 0, 0, 0, 0, -1, -1, 0);
    }

    wt_add_viewer_nav(t, titleId, epNo, page, totalPages);
    doc_compute_layout(t);

    int addedImgs = t->imageCount - firstImg;
    for (int i = 0; i < addedImgs; i++)
    {
        snprintf(t->status, sizeof(t->status), "Webtoon ep.%d p.%d/%d: loading cut %d/%d...",
                 epNo, page, totalPages, i + 1, addedImgs);
        load_inline_image(t, firstImg + i);
        doc_compute_layout(t);
        if (t == g_tabs[g_activeTab] && ((i % 2) == 1 || i + 1 == addedImgs)) paint_all();
    }

    snprintf(t->status, sizeof(t->status), "%s | Webtoon ep.%d (cuts %d-%d of %d, p.%d/%d)",
             t->tlsInfo[0] ? t->tlsInfo : "TLS 1.3", epNo,
             cutCount ? (startCut + 1) : 0, endCut, cutCount, page, totalPages);
}

static void load_webtoon_dispatch(TAB_STATE* t, const char* fullUrl)
{
    char titleId[32], noStr[16], pStr[16];
    titleId[0] = noStr[0] = pStr[0] = '\0';
    extract_query_param(fullUrl, "titleId", titleId, sizeof(titleId));
    extract_query_param(fullUrl, "no", noStr, sizeof(noStr));
    extract_query_param(fullUrl, "p", pStr, sizeof(pStr));

    if (s_istrstr(fullUrl, "/webtoon/detail") && titleId[0] && noStr[0])
    {
        int epNo = atoi(noStr);
        int pg = pStr[0] ? atoi(pStr) : 1;
        load_webtoon_viewer(t, titleId, epNo > 0 ? epNo : 1, pg > 0 ? pg : 1);
    }
    else if (s_istrstr(fullUrl, "/webtoon/list") && titleId[0])
    {
        load_webtoon_list(t, titleId);
    }
    else
    {
        load_webtoon_home(t, fullUrl);
    }
}

/* ============================================================================
 * Navigation & History
 * ============================================================================ */
/* tells the desktop which site is shown, it counts the time of use of every site. Not for private tabs. */
static void usage_site(const TAB_STATE* t)
{
    static int (*setSite)(const char*) = 0;
    static int asked = 0;
    char host[64];
    int n = 0;
    if (!asked) { asked = 1; setSite = (int (*)(const char*))GetProcAddress(GetModuleHandleA("kernel32.dll"), "JG_SetUsageSite"); }
    if (!setSite) return;       /* an older kernel */
    const char* p = s_istarts(t->url, "https://") ? t->url + 8 : s_istarts(t->url, "http://") ? t->url + 7 : "";
    if (t->isPrivate) p = "";
    while (n < 63 && p[n] && p[n] != '/' && p[n] != ':' && p[n] != '?' && p[n] != '#') { host[n] = p[n]; n++; }
    host[n] = 0;
    setSite(host);
}

static void sync_url_bar_from_active(void)
{
    if (g_tabCount <= 0) return;
    TAB_STATE* t = g_tabs[g_activeTab];
    s_copy(g_urlEdit, t->url, sizeof(g_urlEdit));
    g_urlEditLen = (int)strlen(g_urlEdit);
    usage_site(t);
    char wt[128];
    snprintf(wt, sizeof(wt), "%s%s - JG Mini Web Browser Pro v7", t->isPrivate ? "[Private] " : "", t->title);
    SetWindowTextA(g_hwnd, wt);
}

#include "web_gmail.h"
static void page_first_pictures(TAB_STATE* t);
static void tab_push_history(TAB_STATE* t, const char* url)
{
    if (!url || !url[0]) return;
    if (t->histPos >= 0 && t->histPos < t->histCount && strcmp(t->hist[t->histPos], url) == 0) return;
    if (t->histPos + 1 < MAX_HIST_PER_TAB)
    {
        t->histPos++;
        t->histScroll[t->histPos] = 0; t->histDoc[t->histPos] = t->histKey[t->histPos] = 0;
        s_copy(t->hist[t->histPos], url, MAX_URL);
        t->histCount = t->histPos + 1;
    }
    else
    {
        memmove(&t->hist[0], &t->hist[1], (MAX_HIST_PER_TAB - 1) * MAX_URL);
        memmove(&t->histScroll[0], &t->histScroll[1], (MAX_HIST_PER_TAB - 1) * sizeof(int));
        memmove(&t->histDoc[0], &t->histDoc[1], (MAX_HIST_PER_TAB - 1) * sizeof(int));
        memmove(&t->histKey[0], &t->histKey[1], (MAX_HIST_PER_TAB - 1) * sizeof(int));
        t->histScroll[MAX_HIST_PER_TAB - 1] = 0; t->histDoc[MAX_HIST_PER_TAB - 1] = t->histKey[MAX_HIST_PER_TAB - 1] = 0;
        s_copy(t->hist[MAX_HIST_PER_TAB - 1], url, MAX_URL);
        t->histPos = MAX_HIST_PER_TAB - 1; t->histCount = MAX_HIST_PER_TAB;
    }
}

static void submit_form_group(TAB_STATE* t, int formIdx);
static void load_naver_portal_modern(TAB_STATE* t, const char* reqUrl);
static void load_webtoon_modern_dispatch(TAB_STATE* t, const char* fullUrl);
static void load_modern_home(TAB_STATE* t);
static void load_modern_google_home(TAB_STATE* t, int isImgMode);
static void load_modern_web_search(TAB_STATE* t, const char* rawQuery, int first, int isNaverBrand);

static int  drive_route(const char* url, char* out, int cap);
static void load_about_drive(TAB_STATE* t, const char* url);
static int  download_wanted(const HTTP_RESP* r);
static void download_save(const HTTP_RESP* r);

static void tab_load(TAB_STATE* t, const char* targetUrl, int pushHist, const char* postBody)
{
    static int s_autoNavDepth = 0; /* pages that send the user on by themselves */
    if (!t || !targetUrl || !targetUrl[0]) return;
    char clean[MAX_URL];
    int fromPage = t->navFrom;
    t->navFrom = 0;
    const char* p = targetUrl;
    while (*p == ' ' || *p == '\t') p++;
    s_copy(clean, p, sizeof(clean));
    int cl = (int)strlen(clean);
    while (cl > 0 && (clean[cl - 1] == ' ' || clean[cl - 1] == '\t')) clean[--cl] = '\0';
    if (!clean[0]) return;

    if (pushHist && s_autoNavDepth == 0 && t->histPos >= 0) t->histScroll[t->histPos] = t->scrollY;
    if (s_autoNavDepth == 0) t->blockedCount = 0;
    t->sleeping = 0;
    if (s_istarts(clean, "about:home?") || s_istarts(clean, "about:demo?") || s_istarts(clean, "about:html5?"))
        *strchr(clean, '?') = '\0'; /* the demo forms send their fields along */

    g_activeFormIdx = -1; g_hoverLinkIdx = -1;
    t->isNaverPortal = 0;
    t->isWebtoonPortal = 0;
    t->isModernPage = 0;
    if (t->webtoon) wt_free_cuts(t->webtoon);

    if (s_ieq(clean, "about:allow-cert"))
    {
        /* Works only on the warning page: a web page never has certHost set */
        char host[sizeof(t->certHost)], back[MAX_URL];
        s_copy(host, t->certHost, sizeof(host)); s_copy(back, t->certUrl, sizeof(back));
        t->certHost[0] = '\0';
        if (host[0]) { tls_allow_host(host); tab_load(t, back, 0, 0); }
        return;
    }
    t->certHost[0] = '\0';
    t->driveApp = 0;
    g_gmailWeb = s_ieq(clean, "about:gmail-web");
    if (g_gmailWeb) s_copy(clean, GMAIL_PAGE, sizeof(clean));
    if (!s_istrstr(clean, "jgview=1") && !is_signin_url(clean)) drive_route(clean, clean, sizeof(clean));
    if (s_ieq(clean, "about:home"))      load_modern_home(t);
    else if (s_ieq(clean, "about:js") || s_ieq(clean, "about:video")) load_about_js(t);
    else if (s_ieq(clean, "about:html5")) load_about_html5(t);
    else if (s_ieq(clean, "about:demo")) load_about_demo(t);
    else if (s_ieq(clean, "about:bookmarks")) load_about_bookmarks(t);
    else if (s_ieq(clean, "about:history"))   load_about_history(t);
    else if (s_ieq(clean, "about:headers"))   load_about_headers(t);
    else if (s_ieq(clean, "about:account"))   load_about_account(t);
    else if (s_ieq(clean, "about:downloads")) load_about_downloads(t);
    else if (s_ieq(clean, "about:drive") || s_istarts(clean, "about:drive?")) load_about_drive(t, clean);
    else if (s_ieq(clean, "about:settings") || s_istarts(clean, "about:set?")) load_about_settings(t, clean);
    else if (s_istarts(clean, "about:clear?")) load_about_clear(t, clean);
    else if (s_ieq(clean, "about:blank"))
        load_virtual_html(t, "about:blank", "<html><head><title>New Tab</title></head><body></body></html>", "Ready");
    else if (s_istarts(clean, "about:oauth-save"))
    {
        if (g_auth)
        {
            char cid[160], csec[96];
            if (extract_query_param(clean, "cid", cid, sizeof(cid)) && cid[0])
                s_copy(g_auth->clientId, cid, sizeof(g_auth->clientId));
            if (extract_query_param(clean, "csec", csec, sizeof(csec)) && csec[0])
                s_copy(g_auth->clientSecret, csec, sizeof(g_auth->clientSecret));
            auth_save_disk();
            s_copy(g_auth->lastMsg, "저장했습니다. 이제 휴대폰으로 코드 로그인을 누르세요.", sizeof(g_auth->lastMsg));
        }
        load_about_account(t);
    }
    else if (s_ieq(clean, "about:oauth-start"))
    {
        auth_oauth_start_device();
        load_about_account(t);
    }
    else if (s_ieq(clean, "about:oauth-poll"))
    {
        if (!auth_oauth_poll_token() && g_auth && g_auth->devicePending)
            s_copy(g_auth->lastMsg, "아직 허용되지 않았습니다.", sizeof(g_auth->lastMsg));
        load_about_account(t);
    }
    else if (s_ieq(clean, "about:auth-reload-cookies"))
    {
        if (g_auth)
        {
            char cp[96];
            snprintf(cp, sizeof(cp), "%s/cookies.txt", g_auth->storageDir);
            int before = g_auth->cookieCount;
            auth_try_load_file(cp, 2);
            if (g_auth->cookieCount > before || g_auth->cookieSignedIn)
            {
                auth_save_disk();
                snprintf(g_auth->lastMsg, sizeof(g_auth->lastMsg),
                         "Loaded %s (%d active cookies, Google/YouTube Cookie Auth: %s)",
                         cp, g_auth->cookieCount, g_auth->cookieSignedIn ? "ACTIVE" : "Stored");
            }
            else
            {
                snprintf(g_auth->lastMsg, sizeof(g_auth->lastMsg),
                         "File not found or empty: %s (see WinApps/cookies.txt.example)", cp);
            }
        }
        load_about_account(t);
    }
    else if (s_ieq(clean, "about:auth-import-cookies"))
    {
        auth_import_cookies_dialog(t);
        load_about_account(t);
    }
    else if (s_ieq(clean, "about:auth-clear-cookies"))
    {
        if (g_auth) { wa_clear_cookies(g_auth); auth_save_disk(); s_copy(g_auth->lastMsg, "쿠키를 모두 지웠습니다.", sizeof(g_auth->lastMsg)); }
        load_about_account(t);
    }
    else if (s_ieq(clean, "about:auth-signout"))
    {
        if (g_auth) { wa_sign_out(g_auth); auth_save_disk(); }
        load_about_account(t);
    }
    else if (s_ieq(clean, "about:yt-subs") || s_ieq(clean, "about:yt-liked") ||
             s_ieq(clean, "about:yt-playlists") || s_istarts(clean, "about:yt-pl?"))
    {
        load_yt_account_feed(t, clean);
    }
    else if (s_istarts(clean, "about:imgview")) load_image_viewer(t, clean);
    else if (s_istarts(clean, "file://"))     load_local_file(t, clean);
    else
    {
        char fullUrl[MAX_URL];
        int assumedHttps = omni_resolve(clean, fullUrl, sizeof(fullUrl));

        /* Normalize Google home & Google Images URLs to hl=en for crisp ASCII UI labels */
        if (s_ieq(fullUrl, "https://www.google.com") || s_ieq(fullUrl, "https://www.google.com/") ||
            s_ieq(fullUrl, "https://google.com") || s_ieq(fullUrl, "https://google.com/") ||
            s_ieq(fullUrl, "http://www.google.com") || s_ieq(fullUrl, "http://www.google.com/"))
        {
            s_copy(fullUrl, "https://www.google.com/?hl=en", sizeof(fullUrl));
        }
        else if (s_istarts(fullUrl, "https://www.google.com/imghp") ||
                 s_istarts(fullUrl, "https://images.google.com"))
        {
            s_copy(fullUrl, "https://www.google.com/imghp?hl=en", sizeof(fullUrl));
        }

        /* Stop active video prefetch & Keep-Alive socket BEFORE opening a new page TLS connection */
        if (t->video) wv_close(t->video);
        yt_ka_close();

        /* The address of a sign-in page names other sites (continue=...): none of the pages of our own below */
        int signIn = is_signin_url(fullUrl);
        if (signIn) goto fetch_page;

        /* Live Naver Webtoon Reader (comic.naver.com / m.comic.naver.com) */
        if (s_istrstr(fullUrl, "comic.naver.com") && !postBody)
        {
            load_webtoon_modern_dispatch(t, fullUrl);
            if (pushHist) tab_push_history(t, t->url);
            ghist_record(t->title, t->url);
            if (t == g_tabs[g_activeTab]) sync_url_bar_from_active();
            return;
        }

        /* Live Naver Portal Support (www.naver.com / naver.com / m.naver.com) */
        if (naver_is_home_url(fullUrl) && !postBody)
        {
            load_naver_portal_modern(t, fullUrl);
            if (pushHist) tab_push_history(t, t->url);
            ghist_record(t->title, t->url);
            if (t == g_tabs[g_activeTab]) sync_url_bar_from_active();
            return;
        }

        /* Live YouTube Support (www.youtube.com, youtube.com, m.youtube.com, youtu.be) */
        if ((s_istrstr(fullUrl, "youtube.com") || s_istrstr(fullUrl, "youtu.be/")) && !postBody)
        {
            char vid[32], sq[256];
            int isShort = 0;
            vid[0] = sq[0] = '\0';
            if (s_istrstr(fullUrl, "youtu.be/"))
            {
                const char* vp = s_istrstr(fullUrl, "youtu.be/") + 9;
                int vi = 0;
                while (vp[vi] && vp[vi] != '?' && vp[vi] != '&' && vp[vi] != '/' && vi < 15) { vid[vi] = vp[vi]; vi++; }
                vid[vi] = '\0';
            }
            else if (s_istrstr(fullUrl, "youtube.com/watch"))
            {
                extract_query_param(fullUrl, "v", vid, sizeof(vid));
            }
            else if (s_istrstr(fullUrl, "youtube.com/shorts/"))
            {
                const char* vp = s_istrstr(fullUrl, "youtube.com/shorts/") + 19;
                int vi = 0;
                while (vp[vi] && vp[vi] != '?' && vp[vi] != '&' && vp[vi] != '/' && vi < 15) { vid[vi] = vp[vi]; vi++; }
                vid[vi] = '\0';
                isShort = 1;
            }
            else if (s_istrstr(fullUrl, "youtube.com/shorts"))
            {
                /* The feed starts with its first video */
                snprintf(t->status, sizeof(t->status), "Looking for YouTube Shorts...");
                if (t == g_tabs[g_activeTab]) paint_all();
                g_shCount = 0;
                if (sh_more(0) > 0) { s_copy(vid, g_sh[0].id, sizeof(vid)); isShort = 1; }
            }

            if (vid[0] && strlen(vid) >= 10)
            {
                char qParam[16]; qParam[0] = '\0';
                extract_query_param(fullUrl, "q", qParam, sizeof(qParam));
                int prefQ = qParam[0] ? atoi(qParam) : (isShort ? 480 : 720);
                load_youtube_watch(t, vid, prefQ, isShort);
                g_shTick = GetTickCount();
            }
            else if (yt_is_browse(fullUrl) && yt_browse_page(t, fullUrl)) { }
            else if (load_youtube_channel_shorts(t, fullUrl)) { }
            else if (s_istrstr(fullUrl, "youtube.com/results") &&
                     extract_query_param(fullUrl, "search_query", sq, sizeof(sq)) && sq[0])
            {
                load_youtube_search(t, sq, 0);
            }
            else
            {
                load_youtube_search(t, "", 1);
            }
            if (pushHist) tab_push_history(t, t->url);
            ghist_record(t->title, t->url);
            if (t == g_tabs[g_activeTab]) sync_url_bar_from_active();
            return;
        }

        /* Modern Graphical Google Home & Google Images Home */
        if (!postBody && (s_ieq(fullUrl, "https://www.google.com/?hl=en") || s_ieq(fullUrl, "https://www.google.co.kr/") ||
                          s_ieq(fullUrl, "https://www.google.co.kr")))
        {
            load_modern_google_home(t, 0);
            if (pushHist) tab_push_history(t, t->url);
            ghist_record(t->title, t->url);
            if (t == g_tabs[g_activeTab]) sync_url_bar_from_active();
            return;
        }
        if (!postBody && s_ieq(fullUrl, "https://www.google.com/imghp?hl=en"))
        {
            load_modern_google_home(t, 1);
            if (pushHist) tab_push_history(t, t->url);
            ghist_record(t->title, t->url);
            if (t == g_tabs[g_activeTab]) sync_url_bar_from_active();
            return;
        }

        /* Modern Card-Based Web Search for NAVER (search.naver.com/search.naver?query=...) */
        if (!postBody && s_istrstr(fullUrl, "search.naver.com/search.naver"))
        {
            char qVal[256], firstVal[16];
            qVal[0] = firstVal[0] = '\0';
            if (extract_query_param(fullUrl, "query", qVal, sizeof(qVal)) && qVal[0])
            {
                extract_query_param(fullUrl, "first", firstVal, sizeof(firstVal));
                int firstN = firstVal[0] ? atoi(firstVal) : 1;
                load_modern_web_search(t, qVal, firstN, 1);
                if (pushHist) tab_push_history(t, t->url);
                ghist_record(t->title, t->url);
                if (t == g_tabs[g_activeTab]) sync_url_bar_from_active();
                return;
            }
        }

        /* Live Web Search & Image Gallery Search for Google /search?q=... */
        if ((s_istrstr(fullUrl, "google.com/search?") || s_istrstr(fullUrl, "google.co.kr/search?")) && !postBody)
        {
            char qVal[256], tbmVal[32], firstVal[16];
            if (extract_query_param(fullUrl, "q", qVal, sizeof(qVal)) && qVal[0])
            {
                extract_query_param(fullUrl, "tbm", tbmVal, sizeof(tbmVal));
                extract_query_param(fullUrl, "first", firstVal, sizeof(firstVal));
                int firstN = firstVal[0] ? atoi(firstVal) : 1;
                if (s_ieq(tbmVal, "isch")) load_live_image_search(t, qVal, firstN);
                else load_modern_web_search(t, qVal, firstN, 0);
                if (pushHist) tab_push_history(t, t->url);
                ghist_record(t->title, t->url);
                if (t == g_tabs[g_activeTab]) sync_url_bar_from_active();
                return;
            }
        }

fetch_page:;
        char from[MAX_URL + 700]; char* real = fullUrl; char* longUrl = 0;
        if (t->navLong && strlen(fullUrl) + 1 >= sizeof(fullUrl) && memcmp(t->navLong, fullUrl, strlen(fullUrl)) == 0) { longUrl = real = t->navLong; t->navLong = 0; }
        req_from(fromPage ? t->url : 0, real, 't', postBody ? "POST" : "GET", 0, from, sizeof(from));
        t->referrer[0] = '\0';
        { const char* rf = strstr(from, "Referer: "); if (rf) { int n = 0; rf += 9; while (rf[n] && rf[n] != '\r' && n < MAX_URL - 1) { t->referrer[n] = rf[n]; n++; } t->referrer[n] = '\0'; } }
        s_copy(t->url, fullUrl, MAX_URL);
        snprintf(t->status, sizeof(t->status), "Connecting %s ...", fullUrl);
        if (t == g_tabs[g_activeTab]) { sync_url_bar_from_active(); paint_all(); }

        HTTP_RESP* resp = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
        if (!resp) return;
        g_topNav++;
        int fetched = http_fetch_ex(real, postBody, 0, 0, from, resp, longUrl || postBody ? 12000 : 7500);
        if (longUrl) free(longUrl);
        /* Not after a certificate warning: somebody in between could force the open connection */
        if (!fetched && assumedHttps && resp->statusCode == 0 && !resp->badHost[0])
        {
            /* The address was typed without a scheme and there is no HTTPS: try plain HTTP */
            char plain[MAX_URL];
            snprintf(plain, sizeof(plain), "http://%s", fullUrl + 8);
            if (resp->body) free(resp->body);
            fetched = http_fetch(plain, postBody, resp, 7500);
        }
        g_topNav--;
        if (fetched && signIn && !is_signin_url(resp->finalUrl) && s_autoNavDepth < 5)
        {
            char h[256]; url_host(resp->finalUrl, h, sizeof(h));
            if (is_youtube_host(h))         /* signed in: on to the YouTube page of our own */
            {
                s_copy(fullUrl, resp->finalUrl, sizeof(fullUrl));
                if (resp->body) free(resp->body);
                free(resp);
                auth_save_disk();
                s_autoNavDepth++;
                tab_navigate_ex(t, fullUrl, pushHist, 0);
                s_autoNavDepth--;
                return;
            }
        }
        if (!fetched && resp->badHost[0])
        {
            SBUF b;
            if (sb_init(&b, 4096))
            {
                sb_add(&b, "<html><head><title>Security warning</title></head><body><h1>This connection is not safe</h1><blockquote>The server says that it is <b>");
                sb_esc(&b, resp->badHost);
                sb_add(&b, "</b>, but this could not be confirmed. Somebody may be reading along or pretending to be this site.</blockquote><p><b>");
                sb_esc(&b, resp->errorMsg);
                sb_add(&b, "</b></p><p>Do not enter passwords or card numbers. Also check that the date and time of this computer are right.</p><hr>"
                           "<p><a href=\"about:home\">&larr; Back to safety</a></p>"
                           "<p>A device of your own, such as a router, often has no official certificate: "
                           "<a href=\"about:allow-cert\">open it anyway until the browser is closed</a></p></body></html>");
                load_virtual_html(t, fullUrl, b.p, resp->errorMsg);
                s_copy(t->certHost, resp->badHost, sizeof(t->certHost));
                s_copy(t->certUrl, fullUrl, sizeof(t->certUrl));
                free(b.p);
            }
            if (resp->body) free(resp->body);
            free(resp);
        }
        else if (!fetched)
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
        else if (download_wanted(resp) &&
                 !(resp->bodyLen >= 12 && memcmp(resp->body + 4, "ftyp", 4) == 0))
        {
            download_save(resp);
            free(resp->body);
            free(resp);
            load_about_downloads(t);
        }
        else
        {
            if (!postBody && resp->statusCode == 200 && gmail_is_app(resp->finalUrl))
            {
                int n = 0; char* own = g_gmailWeb ? 0 : gmail_page(&n);
                g_gmailWeb = 0;
                if (own) { if (resp->body) free(resp->body); resp->body = (BYTE*)own; resp->bodyLen = (DWORD)n; s_copy(resp->contentType, "text/html; charset=utf-8", sizeof(resp->contentType)); }
            }
            if (t->rawBody) free(t->rawBody);
            t->rawBody = resp->body; t->rawLen = resp->bodyLen;
            t->httpStatus = resp->statusCode;
            t->tlsVer = resp->tlsVer;
            s_copy(t->tlsInfo, resp->tlsInfo, sizeof(t->tlsInfo));
            s_copy(t->cert, resp->cert, sizeof(t->cert));
            s_copy(t->contentType, resp->contentType, sizeof(t->contentType));
            s_copy(t->headers, resp->headers, sizeof(t->headers));
            s_copy(t->url, resp->finalUrl, MAX_URL);

            int isMp4Resp = (s_istarts(resp->contentType, "video/mp4") ||
                             (t->rawLen >= 12 && t->rawBody[4] == 'f' && t->rawBody[5] == 't' && t->rawBody[6] == 'y' && t->rawBody[7] == 'p'));
            int iw = 0, ih = 0; img_u8* bgra = 0; const char* fmt = "?";
            if (isMp4Resp && t->video && wv_open_mp4(t->video, t->rawBody, t->rawLen, t->url, GetTickCount()))
            {
                t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
                tab_free_images(t);
                if (t->js) js_reset(t->js);
                doc_add_simple(t, t->url, LK_H2, 0, 1, SF_BOLD, 0, 0, 0, 0, -1, -1, 0);
                doc_new_line(t, LK_VIDEO, 0, 1, 0, 0, -1, 0);
                doc_add_simple(t, wv_codec_info(t->video), LK_FOOTER, 0, 1, 0, 0, 0, 0, 0, -1, -1, 0);
                doc_compute_layout(t);
                s_copy(t->title, "MP4 Video", MAX_TITLE);
            }
            else if (s_istarts(resp->contentType, "image/") &&
                img_decode_any(t->rawBody, t->rawLen, IMG_ANY_DIM, g_th.viewBg, &iw, &ih, &bgra, &fmt))
            {
                img_shrink(&bgra, &iw, &ih, iw > ih ? 1600 : IMG_ANY_DIM, 8000000);
                t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
                tab_free_images(t);
                t->imageCount = 1;
                memset(&t->images[0], 0, sizeof(DOC_IMAGE));
                s_copy(t->images[0].src, t->url, MAX_URL);
                s_copy(t->images[0].alt, t->url, 64);
                s_copy(t->images[0].fmt, fmt, sizeof(t->images[0].fmt));
                t->images[0].w = iw; t->images[0].h = ih; t->images[0].fullView = 1; t->images[0].bgra = bgra; t->images[0].linkIdx = -1;
                DOC_LINE* ln = doc_new_line(t, LK_IMAGE, 0, 1, 0, 0, -1, 0);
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
                /* On screen before the scripts and images of the line view are loaded */
                t->scrollY = 0;
                /* Before the scripts: history.replaceState() of the page belongs to its own entry, not to the last page */
                int entry = t->histPos;
                if (pushHist) tab_push_history(t, t->url);
                entry = t->histPos != entry || t->histPos < 0;
                page_open(t);
                if (t == g_tabs[g_activeTab] && page_on(t)) { paint_all(); page_first_pictures(t); }
                parse_html_document(t, (const char*)t->rawBody, t->rawLen, metaRedir, sizeof(metaRedir));
                /* <meta refresh>, or a script that set location while the page was loading */
                if (!metaRedir[0] && t->jsPendingNav[0]) s_copy(metaRedir, t->jsPendingNav, sizeof(metaRedir));
                t->jsPendingNav[0] = '\0';
                if (metaRedir[0] && !s_ieq(metaRedir, t->url) && s_autoNavDepth < 5 && nav_allowed(t, metaRedir))
                {
                    free(resp);
                    if (entry && t->histPos >= 0) { t->histPos--; t->histCount = t->histPos + 1; }      /* a page that only leads on is no entry */
                    s_autoNavDepth++;
                    t->navFrom = 1;
                    tab_navigate_ex(t, metaRedir, pushHist, 0);
                    s_autoNavDepth--;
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

static void tab_navigate_ex(TAB_STATE* t, const char* targetUrl, int pushHist, const char* postBody)
{
    if (!t) return;
    /* The old page stays on screen while the next one loads; it goes away if that is
     * something the page engine does not show */
    int serial = t->pageSerial;
    if (g_focus == FOC_PAGE) g_focus = FOC_NONE;
    tab_load(t, targetUrl, pushHist, postBody);
    if (t->pageSerial == serial) page_drop(t);
}

static void tab_navigate(TAB_STATE* t, const char* targetUrl, int pushHist)
{
    tab_navigate_ex(t, targetUrl, pushHist, 0);
}


static void find_update(int dir)
{
    TAB_STATE* t = g_tabs[g_activeTab];
    g_findTotal = 0;
    if (page_on(t)) { page_find(t, dir); return; }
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
    else if (g_findCurLine < 0 || g_findCurLine >= t->lineCount || !s_istrstr(t->lines[g_findCurLine].text, g_findQuery)) g_findCurLine = first;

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
    if (len > maxChars) len = jg_euckr_safe_len(s, maxChars);
    if (len <= 0) return;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, col);
    TextOutA(dc, x, y, s, len);
}

static void draw_btn(HDC dc, const RECT* r, const char* label, DWORD bg, DWORD fg, DWORD border)
{
    int l = r->left, t = r->top, ri = r->right, b = r->bottom;
    if (ri - l >= 6 && b - t >= 6)
    {
        fill_box(dc, l + 1, t, ri - 1, b, bg);
        fill_box(dc, l, t + 1, ri, b - 1, bg);
        draw_hline(dc, l + 1, ri - 1, t, border);
        draw_hline(dc, l + 1, ri - 1, b - 1, border);
        fill_box(dc, l, t + 1, l + 1, b - 1, border);
        fill_box(dc, ri - 1, t + 1, ri, b - 1, border);
    }
    else
    {
        fill_box(dc, l, t, ri, b, bg);
        draw_border(dc, l, t, ri, b, border);
    }
    int len = (int)strlen(label);
    int tx = l + ((ri - l) - len * CHAR_W) / 2;
    int ty = t + ((b - t) - CHAR_H) / 2;
    if (tx < l + 2) tx = l + 2;
    draw_str(dc, tx, ty, label, (ri - l - 4) / CHAR_W, fg);
}

#include "naver_portal.h"
#include "webtoon_portal.h"
#include "modern_pages.h"
#include "browser_modern.h"
static int drive_page(const TAB_STATE* t);
static char* drive_api(TAB_STATE* t, const char* url);
static char* drive_bearer(const TAB_STATE* t, const char* url);
#include "web_view.h"
#include "web_drive.h"
#include "web_yt_page.h"
#include "web_youtube.h"

static void doc_surface_bounds(int* outL, int* outR)
{
    int vw = g_rcView.right - g_rcView.left;
    int sw = (vw > 1148) ? 1120 : (vw - 12);
    if (sw < 300) sw = vw;
    int sl = g_rcView.left + (vw - sw) / 2;
    if (outL) *outL = sl;
    if (outR) *outR = sl + sw;
}

/* Length of the part of s that fits into cols columns. Korean letters have two bytes and are not cut. */
static int str_fit(const char* s, int cols)
{
    int n = 0;
    while (s[n])
    {
        int step = ((unsigned char)s[n] >= 0x80 && s[n + 1]) ? 2 : 1;
        if (n + step > cols) break;
        n += step;
    }
    return n;
}

/* Right of a Short: buttons for the previous and next one, title, channel */
static void sh_draw_side(HDC dc, TAB_STATE* t, int x, int y)
{
    int sl = 0, sr = 0;
    doc_surface_bounds(&sl, &sr);
    int w = sr - 12 - x, cols, idx = sh_index(t->ytVidId), line;
    char buf[120];
    const char* s = t->title;
    set_rc(&g_rcShPrev, 0, 0, 0, 0);
    set_rc(&g_rcShNext, 0, 0, 0, 0);
    if (w < 80 || y < g_rcView.top || y + 250 > g_rcView.bottom) return;
    set_rc(&g_rcShPrev, x, y, x + 76, y + 30);
    set_rc(&g_rcShNext, x, y + 36, x + 76, y + 66);
    draw_btn(dc, &g_rcShPrev, "Prev", g_th.btnBg, idx > 0 ? g_th.btnText : g_th.textMuted, g_th.tabBorder);
    draw_btn(dc, &g_rcShNext, "Next", RGB_W32(220, 38, 38), RGB_W32(255, 255, 255), g_th.tabBorder);
    y += 80;
    cols = w / CHAR_W;
    if (cols > (int)sizeof(buf) - 2) cols = (int)sizeof(buf) - 2;
    for (line = 0; *s && line < 4; line++, y += 20)
    {
        int n = str_fit(s, cols);
        if (n == 0) break;
        memcpy(buf, s, (size_t)n); buf[n] = '\0';
        draw_str(dc, x, y, buf, cols, g_th.textNormal);
        s += n;
    }
    y += 6;
    if (t->shAuthor[0]) { draw_str(dc, x, y, t->shAuthor, cols, g_th.accent); y += 20; }
    if (t->shViews[0]) { snprintf(buf, sizeof(buf), "%s views", t->shViews); draw_str(dc, x, y, buf, cols, g_th.textMuted); y += 20; }
    draw_str(dc, x, y, "Wheel, Up, Down: change", cols, g_th.textMuted);
}

/* Next (dir > 0) or previous Short */
static void sh_go(TAB_STATE* t, int dir)
{
    int i = sh_index(t->ytVidId);
    char u[96];
    if (dir < 0 && i <= 0) return;
    if (dir > 0 && (i < 0 || i + 1 >= g_shCount))
    {
        if (i < 0)
        {
            /* Opened by its address: the list starts here */
            YT_VIDEO_ITEM it;
            memset(&it, 0, sizeof(it));
            s_copy(it.id, t->ytVidId, sizeof(it.id));
            sh_set(&it, 1);
        }
        snprintf(t->status, sizeof(t->status), "Looking for more Shorts...");
        paint_all();
        if (sh_more(t->ytVidId) == 0) { snprintf(t->status, sizeof(t->status), "No more Shorts found"); g_shTick = GetTickCount(); return; }
        i = sh_index(t->ytVidId);
    }
    snprintf(u, sizeof(u), "https://www.youtube.com/shorts/%s", g_sh[i + dir].id);
    tab_navigate(t, u, 1);
    g_shTick = GetTickCount();
}

static void img_row_metrics(int tall, int* outBaseX, int* outCardW, int* outGap)
{
    int sl = 0, sr = 0;
    doc_surface_bounds(&sl, &sr);
    int avail = (sr - sl) - 32;
    int gap = 12;
    int cols = tall ? 6 : 4;
    int cw = (avail - gap * (cols - 1)) / cols;
    if (!tall && cw < 190) cw = 190;
    if (tall && cw < 100) cw = 100;
    if (tall && cw > 142) cw = 142;
    if (cw > 262) cw = 262;
    int rowW = cw * cols + gap * (cols - 1);
    int bx = sl + ((sr - sl) - rowW) / 2;
    if (bx < g_rcView.left + 8) bx = g_rcView.left + 8;
    if (outBaseX) *outBaseX = bx;
    if (outCardW) *outCardW = cw;
    if (outGap)   *outGap   = gap;
}

static int line_start_x(const DOC_LINE* ln)
{
    int sl = 0, sr = 0;
    doc_surface_bounds(&sl, &sr);
    int lx = sl + 20 + ln->indent * CHAR_W;
    int avail = (sr - 20) - lx;
    int tw = (int)strlen(ln->text) * CHAR_W;
    if (ln->align == 1 && tw < avail) lx += (avail - tw) / 2;
    else if (ln->align == 2 && tw < avail) lx = (sr - 20) - tw;
    return lx;
}

static void ensure_backbuffer(void)
{
    if (!g_hwnd || !g_memDC) return;
    RECT rc;
    if (GetClientRect(g_hwnd, &rc))
    {
        int cw = rc.right - rc.left;
        int ch = rc.bottom - rc.top;
        if (cw >= 320 && ch >= 240 && (cw != g_clientW || ch != g_clientH))
        {
            g_clientW = cw;
            g_clientH = ch;
            for (int i = 0; i < g_tabCount; i++) doc_compute_layout(g_tabs[i]);
        }
    }
    if (!g_memBmp || g_memBmpW != g_clientW || g_memBmpH != g_clientH)
    {
        HBITMAP nb = CreateCompatibleBitmap(0, g_clientW, g_clientH);
        if (nb)
        {
            SelectObject(g_memDC, nb);
            if (g_memBmp) DeleteObject(g_memBmp);
            g_memBmp = nb;
            g_memBmpW = g_clientW;
            g_memBmpH = g_clientH;
        }
    }
}

static void resize_browser_window(int newWinW, int newWinH)
{
    if (!g_hwnd) return;
    int sw = GetSystemMetrics(0);
    int sh = GetSystemMetrics(1);
    if (sw < 800) sw = 1280;
    if (sh < 600) sh = 800;
    int maxW = sw - 16;
    int maxH = sh - 40;
    if (newWinW < 680) newWinW = 680;
    if (newWinH < 460) newWinH = 460;
    if (newWinW > maxW) newWinW = maxW;
    if (newWinH > maxH) newWinH = maxH;

    SetWindowPos(g_hwnd, 0, 0, 0, newWinW, newWinH, 0x0002 /* SWP_NOMOVE */);
    ensure_backbuffer();
    for (int i = 0; i < g_tabCount; i++) doc_compute_layout(g_tabs[i]);
    if (g_tabCount > 0)
        snprintf(g_tabs[g_activeTab]->status, sizeof(g_tabs[g_activeTab]->status),
                 "Window resized: %dx%d (F11 or [Max] for fullscreen, drag bottom-right corner)",
                 g_clientW, g_clientH);
}

static void toggle_maximize_window(void)
{
    int sw = GetSystemMetrics(0);
    int sh = GetSystemMetrics(1);
    if (sw < 800) sw = 1280;
    if (sh < 600) sh = 800;
    if (!g_isMaximized)
    {
        g_savedWinW = g_clientW + 4;
        g_savedWinH = g_clientH + 30;
        g_isMaximized = 1;
        int nw = sw - 16, nh = sh - 40;
        SetWindowPos(g_hwnd, 0, 8, 4, nw, nh, 0);
        ensure_backbuffer();
        for (int i = 0; i < g_tabCount; i++) doc_compute_layout(g_tabs[i]);
    }
    else
    {
        g_isMaximized = 0;
        int nx = (sw - g_savedWinW) / 2; if (nx < 10) nx = 10;
        int ny = (sh - g_savedWinH) / 2; if (ny < 10) ny = 10;
        SetWindowPos(g_hwnd, 0, nx, ny, g_savedWinW, g_savedWinH, 0);
        ensure_backbuffer();
        for (int i = 0; i < g_tabCount; i++) doc_compute_layout(g_tabs[i]);
    }
}

static void compose_frame(void)
{
    ensure_backbuffer();
    HDC dc = g_memDC;
    if (!dc || g_tabCount <= 0) return;
    TAB_STATE* t = g_tabs[g_activeTab];

    /* 1. Tab Bar (y: 0..28) + Window Size Controls [-][+][Max][Reader][Light/Dark] */
    fill_box(dc, 0, 0, CLIENT_W, 28, g_th.chromeBg);
    int ctrlRight = CLIENT_W - 6;
    set_rc(&g_rcThemeBtn,  ctrlRight - 52, 4, ctrlRight, 25); ctrlRight -= 56;
    set_rc(&g_rcReaderBtn, ctrlRight - 56, 4, ctrlRight, 25); ctrlRight -= 60;
    set_rc(&g_rcWinMax,    ctrlRight - 44, 4, ctrlRight, 25); ctrlRight -= 48;
    set_rc(&g_rcWinBig,    ctrlRight - 24, 4, ctrlRight, 25); ctrlRight -= 28;
    set_rc(&g_rcWinSmall,  ctrlRight - 24, 4, ctrlRight, 25); ctrlRight -= 30;

    int availTabW = ctrlRight - 34;
    int tabW = (g_tabCount > 0) ? (availTabW / g_tabCount - 3) : 152;
    if (tabW > 156) tabW = 156;
    if (tabW < 44) tabW = 44;
    int tabChars = (tabW - 26) / CHAR_W;
    if (tabChars < 2) tabChars = 2;

    for (int i = 0; i < g_tabCount; i++)
    {
        int x1 = 4 + i * (tabW + 3), x2 = x1 + tabW;
        set_rc(&g_rcTab[i], x1, 3, x2, 28);
        set_rc(&g_rcTabClose[i], x2 - 20, 6, x2 - 4, 24);
        int active = (i == g_activeTab);
        int priv = g_tabs[i]->isPrivate;
        DWORD tabBg = priv ? (active ? RGB_W32(91, 33, 182) : RGB_W32(59, 22, 117)) : (active ? g_th.tabActiveBg : g_th.tabBg);
        DWORD tabFg = priv ? RGB_W32(237, 233, 254) : (active ? g_th.btnText : g_th.textMuted);
        fill_box(dc, x1, 3, x2, 28, tabBg);
        draw_border(dc, x1, 3, x2, 28, g_th.tabBorder);
        if (active) fill_box(dc, x1 + 1, 3, x2 - 1, 6, g_th.accent);
        draw_str(dc, x1 + 7, 8, g_tabs[i]->title, tabChars, tabFg);
        draw_str(dc, x2 - 16, 8, "x", 1, tabFg);
    }
    int plusX = 4 + g_tabCount * (tabW + 3) + 2;
    set_rc(&g_rcNewTab, plusX, 5, plusX + 26, 25);
    if (g_tabCount < MAX_TABS && plusX + 26 < ctrlRight) draw_btn(dc, &g_rcNewTab, "+", g_th.btnBg, g_th.btnText, g_th.tabBorder);
    else set_rc(&g_rcNewTab, 0, 0, 0, 0);

    draw_btn(dc, &g_rcWinSmall, "-", g_th.btnBg, g_th.btnText, g_th.tabBorder);
    draw_btn(dc, &g_rcWinBig,   "+", g_th.btnBg, g_th.btnText, g_th.tabBorder);
    draw_btn(dc, &g_rcWinMax,    g_isMaximized ? "Norm" : "Max", g_isMaximized ? g_th.accent : g_th.btnBg,
             g_isMaximized ? RGB_W32(255, 255, 255) : g_th.btnText, g_th.tabBorder);
    draw_btn(dc, &g_rcReaderBtn, "Reader", g_readerMode ? RGB_W32(16, 185, 129) : g_th.btnBg,
             g_readerMode ? RGB_W32(255, 255, 255) : g_th.btnText, g_th.tabBorder);
    draw_btn(dc, &g_rcThemeBtn,  g_darkMode ? "Light" : "Dark", g_th.btnBg, g_th.btnText, g_th.tabBorder);

    /* 2. Navigation Toolbar + Security Badge (y: 28..62) */
    fill_box(dc, 0, 28, CLIENT_W, 62, g_th.toolbarBg);
    draw_hline(dc, 0, CLIENT_W, 61, g_th.viewBorder);

    set_rc(&g_rcBack,     6, 33,  32, 57);
    set_rc(&g_rcFwd,     36, 33,  62, 57);
    set_rc(&g_rcReload,  66, 33,  92, 57);
    set_rc(&g_rcHome,    96, 33, 138, 57);
    set_rc(&g_rcSecBadge, 142, 33, 204, 57);

    int rightX = CLIENT_W - 6;
    set_rc(&g_rcMenuBtn, rightX - 42, 33, rightX, 57); rightX -= 46;
    draw_btn(dc, &g_rcMenuBtn, "Menu", g_menuOpen ? g_th.accent : g_th.btnBg,
             g_menuOpen ? RGB_W32(15, 23, 42) : g_th.btnText, g_th.tabBorder);
    set_rc(&g_rcAcctBtn, rightX - 62, 33, rightX, 57); rightX -= 66;
    set_rc(&g_rcSaveBtn, rightX - 42, 33, rightX, 57); rightX -= 46;
    set_rc(&g_rcOpenBtn, rightX - 42, 33, rightX, 57); rightX -= 46;
    set_rc(&g_rcSrcBtn,  rightX - 34, 33, rightX, 57); rightX -= 38;
    set_rc(&g_rcJsBtn,   rightX - 30, 33, rightX, 57); rightX -= 34;
    set_rc(&g_rcFindBtn, rightX - 40, 33, rightX, 57); rightX -= 44;
    set_rc(&g_rcStar,    rightX - 24, 33, rightX, 57); rightX -= 28;
    set_rc(&g_rcGo,      rightX - 32, 33, rightX, 57); rightX -= 36;
    set_rc(&g_rcUrlBox,  208, 33, rightX, 57);

    int canBack = (t->histPos > 0);
    int canFwd  = (t->histPos >= 0 && t->histPos + 1 < t->histCount);
    draw_btn(dc, &g_rcBack,   "<", g_th.btnBg, canBack ? g_th.btnText : g_th.textMuted, g_th.tabBorder);
    draw_btn(dc, &g_rcFwd,    ">", g_th.btnBg, canFwd  ? g_th.btnText : g_th.textMuted, g_th.tabBorder);
    draw_btn(dc, &g_rcReload, "R", g_th.btnBg, g_th.btnText, g_th.tabBorder);
    draw_btn(dc, &g_rcHome, "Home", g_th.btnBg, g_th.btnText, g_th.tabBorder);

    /* HTTPS / HTTP / LOCAL Security Badge */
    if (t->certHost[0] || (t->tlsVer && strstr(t->tlsInfo, "NOT VERIFIED")))
        draw_btn(dc, &g_rcSecBadge, "UNSAFE", RGB_W32(185, 28, 28), RGB_W32(255, 255, 255), RGB_W32(248, 113, 113));
    else if (t->tlsVer == 0x0304)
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
    if (g_focus == FOC_URL && g_urlSelAll && g_urlEditLen > 0)
        fill_box(dc, g_rcUrlBox.left + 5, g_rcUrlBox.top + 3,
                 g_rcUrlBox.left + 7 + (g_urlEditLen - urlStart) * CHAR_W, g_rcUrlBox.bottom - 3, g_th.btnBg);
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
    draw_btn(dc, &g_rcJsBtn,   "JS",   t->jsConsoleOpen ? RGB_W32(22, 163, 74) : g_th.btnBg,
             t->jsConsoleOpen ? RGB_W32(255, 255, 255) : g_th.btnText, g_th.tabBorder);
    draw_btn(dc, &g_rcSrcBtn,  "Src",  t->viewSource ? g_th.accent : g_th.btnBg,
             t->viewSource ? RGB_W32(15, 23, 42) : g_th.btnText, g_th.tabBorder);
    draw_btn(dc, &g_rcOpenBtn, "Open", g_th.btnBg, g_th.btnText, g_th.tabBorder);
    draw_btn(dc, &g_rcSaveBtn, "Save", RGB_W32(22, 138, 86), RGB_W32(255, 255, 255), g_th.tabBorder);
    {
        int signedIn = (g_auth && wa_has_google_session(g_auth));
        const char* albl = signedIn ? "Acct ON" : "Sign In";
        draw_btn(dc, &g_rcAcctBtn, albl,
                 signedIn ? RGB_W32(22, 163, 74) : RGB_W32(37, 99, 235),
                 RGB_W32(255, 255, 255), g_th.tabBorder);
    }

    /* 3. Bookmarks Bar (y: 62..86) */
    fill_box(dc, 0, 62, CLIENT_W, 86, g_th.bmBarBg);
    draw_hline(dc, 0, CLIENT_W, 85, g_th.viewBorder);
    g_bmPillCount = 0;
    int bx = 6;
    for (int i = 0; i < g_bookmarkCount && g_bmPillCount < 10; i++)
    {
        int tlen = jg_euckr_safe_len(g_bookmarks[i].title, 11);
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

    /* 4b. Optional JS Alert Banner */
    if (t->jsAlertMsg[0])
    {
        fill_box(dc, 0, viewTop, CLIENT_W, viewTop + 26, RGB_W32(161, 98, 7));
        draw_hline(dc, 0, CLIENT_W, viewTop + 25, RGB_W32(250, 204, 21));
        char abuf[140];
        snprintf(abuf, sizeof(abuf), "JS Alert: %s", t->jsAlertMsg);
        draw_str(dc, 10, viewTop + 5, abuf, 98, RGB_W32(255, 255, 255));
        set_rc(&g_rcAlertClose, CLIENT_W - 58, viewTop + 3, CLIENT_W - 8, viewTop + 23);
        draw_btn(dc, &g_rcAlertClose, "OK", RGB_W32(113, 63, 18), RGB_W32(255, 255, 255), RGB_W32(250, 204, 21));
        viewTop += 26;
    }
    else set_rc(&g_rcAlertClose, 0, 0, 0, 0);

    /* 5. Main Document Viewport (shrinks cleanly when bottom JS Console is open) */
    int viewBottom = CLIENT_H - 24 - (t->jsConsoleOpen ? 116 : 0);
    set_rc(&g_rcView, 4, viewTop + 2, CLIENT_W - 22, viewBottom - 2);
    if (yt_is_short(t)) doc_compute_layout(t);      /* the video is as high as the view */
    g_vidRectValid = 0;
    g_audioRectValid = 0;
    int viewH = g_rcView.bottom - g_rcView.top;
    int viewW = g_rcView.right - g_rcView.left;

    if (page_on(t)) page_layout(t, viewW - 2, viewH - 2);
    int maxScroll = t->docHeight - viewH;
    if (maxScroll < 0) maxScroll = 0;
    if (t->scrollY > maxScroll) t->scrollY = maxScroll;
    if (t->scrollY < 0) t->scrollY = 0;

    fill_box(dc, 0, viewTop, CLIENT_W, viewBottom, g_th.chromeBg);
    DWORD outerCanvas = g_darkMode ? RGB_W32(10, 15, 26) : RGB_W32(238, 242, 248);
    fill_box(dc, g_rcView.left, g_rcView.top, g_rcView.right, g_rcView.bottom, outerCanvas);

    int sL = 0, sR = 0;
    doc_surface_bounds(&sL, &sR);
    int isCustomPortal = ((t->isNaverPortal && t->naver) || (t->isWebtoonPortal && t->webtoon) || (t->isModernPage && t->modern)) && !t->viewSource;
    int enginePage = page_on(t);
    if (enginePage) isCustomPortal = 1;     /* paints the whole view itself */
    if (!isCustomPortal)
    {
        fill_box(dc, sL, g_rcView.top + 1, sR, g_rcView.bottom - 1, g_th.viewBg);
        draw_border(dc, sL, g_rcView.top + 1, sR, g_rcView.bottom - 1, g_th.viewBorder);
    }
    draw_border(dc, g_rcView.left, g_rcView.top, g_rcView.right, g_rcView.bottom, g_th.viewBorder);

    int rowAlt = 0;
    if (enginePage) { page_paint(dc, t); if (t->ytPage) yt_player_paint(dc, t); }
    else if (t->isNaverPortal && t->naver && !t->viewSource)
    {
        paint_naver_portal(dc, t);
    }
    else if (t->isWebtoonPortal && t->webtoon && !t->viewSource)
    {
        paint_webtoon_portal(dc, t);
    }
    else if (t->isModernPage && t->modern && !t->viewSource)
    {
        paint_modern_page(dc, t);
    }
    for (int i = 0; !isCustomPortal && i < t->lineCount; i++)
    {
        DOC_LINE* ln = &t->lines[i];
        if (ln->height <= 0) continue;
        int sy = g_rcView.top + ln->yPos - t->scrollY;
        if (sy + ln->height < g_rcView.top + 2) continue;
        if (sy > g_rcView.bottom - 4) break;

        /* Clip block/widget vertical bounds strictly inside viewport */
        int cy1 = (sy < g_rcView.top + 1) ? (g_rcView.top + 1) : sy;
        int cy2 = (sy + ln->height > g_rcView.bottom - 1) ? (g_rcView.bottom - 1) : (sy + ln->height);
        if (cy2 <= cy1) continue;

        int lx = line_start_x(ln);

        /* Block-level backgrounds & chrome (clipped neatly inside centered document sheet [sL..sR]) */
        if (g_findOpen && g_findQuery[0] && s_istrstr(ln->text, g_findQuery))
            fill_box(dc, sL + 8, cy1, sR - 8, cy2,
                     (i == g_findCurLine) ? g_th.findMatchCur : g_th.findMatchBg);
        else if (ln->hasBg)
            fill_box(dc, sL + 12, cy1, sR - 12, cy2, ln->bgColor);
        if (ln->hasBorder)
            draw_border(dc, sL + 12, cy1, sR - 12, cy2, ln->borderColor);
        else if (ln->kind == LK_QUOTE)
        {
            fill_box(dc, sL + 16, cy1, sR - 16, cy2, g_th.quoteBg);
            fill_box(dc, sL + 16, cy1, sL + 20, cy2, g_th.quoteBar);
        }
        else if (ln->kind == LK_ASIDE)
        {
            fill_box(dc, sL + 16, cy1, sR - 16, cy2, g_th.asideBg);
            fill_box(dc, sL + 16, cy1, sL + 20, cy2, g_th.asideBar);
        }
        else if (ln->kind == LK_CODE)
            fill_box(dc, sL + 16, cy1, sR - 16, cy2, g_th.codeBg);
        else if (ln->kind == LK_HEADER)
            fill_box(dc, sL + 12, cy1, sR - 12, cy2, g_th.headerBg);
        else if (ln->kind == LK_NAV)
            fill_box(dc, sL + 12, cy1, sR - 12, cy2, g_th.navBg);
        else if (ln->kind == LK_FOOTER)
            fill_box(dc, sL + 12, cy1, sR - 12, cy2, g_th.footerBg);
        else if (ln->kind == LK_TABLE_HDR)
        {
            fill_box(dc, sL + 16, cy1, sR - 16, cy2, g_th.tableHdrBg);
            draw_border(dc, sL + 16, cy1, sR - 16, cy2, g_th.tableBorder);
            rowAlt = 0;
        }
        else if (ln->kind == LK_TABLE_ROW)
        {
            if (rowAlt & 1) fill_box(dc, sL + 16, cy1, sR - 16, cy2, g_th.tableRowAlt);
            draw_border(dc, sL + 16, cy1, sR - 16, cy2, g_th.tableBorder);
            rowAlt++;
        }

        if (ln->kind == LK_HR) { if (sy + 6 >= g_rcView.top + 2 && sy + 6 <= g_rcView.bottom - 2) draw_hline(dc, sL + 18, sR - 18, sy + 6, g_th.hrColor); continue; }
        if (ln->kind == LK_SPACER) continue;

        /* <summary> Accordion Header */
        if (ln->kind == LK_SUMMARY)
        {
            if (sy < g_rcView.top + 1 || sy + ln->height > g_rcView.bottom - 1) continue;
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
            if (sy < g_rcView.top + 1 || sy + ln->height > g_rcView.bottom - 1) continue;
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
            if (sy < g_rcView.top + 1 || sy + ln->height > g_rcView.bottom - 1) continue;
            DOC_FORM* fm = &t->forms[ln->formIdx];
            if (fm->kind == FC_TEXT || fm->kind == FC_PASSWORD || fm->kind == FC_TEXTAREA ||
                fm->kind == FC_DATE || fm->kind == FC_NUMBER)
            {
                int boxX2 = lx + (fm->kind == FC_DATE || fm->kind == FC_NUMBER ? 200 : 340);
                if (boxX2 > g_rcView.right - 30) boxX2 = g_rcView.right - 30;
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
            else if (fm->kind == FC_RANGE)
            {
                int trackX1 = lx + 4, trackX2 = lx + 244, trackY1 = sy + 12, trackY2 = sy + 18;
                int span = fm->rangeMax - fm->rangeMin; if (span <= 0) span = 100;
                int v = atoi(fm->value);
                if (v < fm->rangeMin) v = fm->rangeMin; if (v > fm->rangeMax) v = fm->rangeMax;
                int pct = ((v - fm->rangeMin) * 100) / span;
                int thumbX = trackX1 + ((trackX2 - trackX1) * pct) / 100;
                fill_box(dc, trackX1, trackY1, trackX2, trackY2, g_th.inputBg);
                draw_border(dc, trackX1, trackY1, trackX2, trackY2, g_th.tabBorder);
                if (thumbX > trackX1) fill_box(dc, trackX1 + 1, trackY1 + 1, thumbX, trackY2 - 1, g_th.accent);
                fill_box(dc, thumbX - 5, sy + 7, thumbX + 5, sy + 23, RGB_W32(248, 250, 252));
                draw_border(dc, thumbX - 5, sy + 7, thumbX + 5, sy + 23, g_th.accent);
                char rlbl[32]; snprintf(rlbl, sizeof(rlbl), "%d (%d..%d)", v, fm->rangeMin, fm->rangeMax);
                draw_str(dc, trackX2 + 12, sy + 6, rlbl, 24, g_th.textNormal);
            }
            else if (fm->kind == FC_COLOR)
            {
                fill_box(dc, lx, sy + 4, lx + 34, sy + 26, fm->colorVal);
                draw_border(dc, lx, sy + 4, lx + 34, sy + 26, g_th.inputBorder);
                char clbl[48]; snprintf(clbl, sizeof(clbl), "%s (Click to change)", fm->value[0] ? fm->value : "#38bdf8");
                draw_str(dc, lx + 44, sy + 6, clbl, 36, g_th.textNormal);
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
            else if (fm->kind == FC_SUBMIT || fm->kind == FC_RESET || fm->kind == FC_BUTTON)
            {
                int bw = (int)strlen(fm->label) * CHAR_W + 24;
                if (bw < 110) bw = 110;
                if (bw > 280) bw = 280;
                RECT rb; set_rc(&rb, lx, sy + 3, lx + bw, sy + 27);
                DWORD bg = (fm->kind == FC_SUBMIT) ? RGB_W32(34, 118, 214)
                         : (fm->kind == FC_BUTTON ? RGB_W32(15, 118, 110) : g_th.btnBg);
                DWORD fg = (fm->kind == FC_RESET) ? g_th.btnText : RGB_W32(255, 255, 255);
                draw_btn(dc, &rb, fm->label, bg, fg, g_th.accent);
            }
            continue;
        }

        /* HTML5 <canvas> 2D Native Bitmap Rendering */
        if (ln->kind == LK_CANVAS && ln->canvasIdx >= 0 && ln->canvasIdx < t->canvasCount)
        {
            DOC_CANVAS* cv = &t->canvases[ln->canvasIdx];
            if (cv->cv && cv->cv->pixels && cv->cv->w > 0 && cv->cv->h > 0)
            {
                int cw = cv->cv->w, ch = cv->cv->h;
                int dw = cw, dh = ch;
                if (dw > viewW - 36) { dh = (dh * (viewW - 36)) / dw; dw = viewW - 36; }
                int cx = (ln->align == 1) ? (g_rcView.left + (viewW - dw) / 2) : lx;
                if (cx < g_rcView.left + 8) cx = g_rcView.left + 8;
                int cy = sy + 6;
                if (cy >= g_rcView.top + 2 && cy + dh <= g_rcView.bottom - 2)
                {
                    BITMAPINFO bmi;
                    memset(&bmi, 0, sizeof(bmi));
                    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                    bmi.bmiHeader.biWidth = cw;
                    bmi.bmiHeader.biHeight = -ch;
                    bmi.bmiHeader.biPlanes = 1;
                    bmi.bmiHeader.biBitCount = 32;
                    StretchDIBits(dc, cx, cy, dw, dh, 0, 0, cw, ch, cv->cv->pixels, &bmi, 0, SRCCOPY);
                    draw_border(dc, cx - 1, cy - 1, cx + dw + 1, cy + dh + 1, g_th.accent);
                }
            }
            continue;
        }

        /* HTML5 <audio> Widget */
        if (ln->kind == LK_AUDIO)
        {
            if (sy + 2 >= g_rcView.top + 2 && sy + 40 <= g_rcView.bottom - 2)
            {
                int bx1 = lx, bx2 = lx + 560;
                if (bx2 > sR - 18) bx2 = sR - 18;
                int by1 = sy + 3, by2 = sy + 40;
                set_rc(&g_rcAudioBox, bx1, by1, bx2, by2);
                g_audioRectValid = 1;
                fill_box(dc, bx1, by1, bx2, by2, RGB_W32(15, 23, 42));
                draw_border(dc, bx1, by1, bx2, by2, g_th.accent);
                set_rc(&g_rcAudioPlay, bx1 + 8, by1 + 6, bx1 + 66, by2 - 6);
                set_rc(&g_rcAudioStop, bx1 + 70, by1 + 6, bx1 + 118, by2 - 6);
                set_rc(&g_rcAudioMute, bx1 + 122, by1 + 6, bx1 + 174, by2 - 6);
                draw_btn(dc, &g_rcAudioPlay, t->audioPlaying ? "Pause" : "Play",
                         t->audioPlaying ? RGB_W32(220, 38, 38) : RGB_W32(22, 163, 74), RGB_W32(255, 255, 255), g_th.tabBorder);
                draw_btn(dc, &g_rcAudioStop, "Stop", g_th.btnBg, g_th.btnText, g_th.tabBorder);
                draw_btn(dc, &g_rcAudioMute, t->audioMuted ? "Muted" : "Sound",
                         t->audioMuted ? RGB_W32(185, 28, 28) : g_th.btnBg, RGB_W32(255, 255, 255), g_th.tabBorder);
                int barX1 = bx1 + 184, barX2 = bx2 - 110;
                if (barX2 > barX1 + 40)
                {
                    set_rc(&g_rcAudioBar, barX1, by1 + 13, barX2, by1 + 23);
                    fill_box(dc, barX1, by1 + 13, barX2, by1 + 23, RGB_W32(51, 65, 85));
                    unsigned int dur = t->audioDurMs ? t->audioDurMs : 24000;
                    int fw = (int)(((QWORD)(barX2 - barX1) * (QWORD)t->audioPosMs) / (QWORD)dur);
                    if (fw > barX2 - barX1) fw = barX2 - barX1;
                    if (fw > 0) fill_box(dc, barX1, by1 + 13, barX1 + fw, by1 + 23, g_th.accent);
                }
                else set_rc(&g_rcAudioBar, 0, 0, 0, 0);
                char atime[48];
                snprintf(atime, sizeof(atime), "%02d:%02d/%02d:%02d",
                         (t->audioPosMs / 60000) % 100, (t->audioPosMs / 1000) % 60,
                         (t->audioDurMs / 60000) % 100, (t->audioDurMs / 1000) % 60);
                draw_str(dc, bx2 - 102, by1 + 10, atime, 13, RGB_W32(226, 232, 240));
            }
            continue;
        }

        /* HTML5 <iframe> Card */
        if (ln->kind == LK_IFRAME)
        {
            if (sy + 2 >= g_rcView.top + 2 && sy + 58 <= g_rcView.bottom - 2)
            {
                int bx1 = lx, bx2 = sR - 18;
                fill_box(dc, bx1, sy + 4, bx2, sy + 58, g_th.asideBg);
                draw_border(dc, bx1, sy + 4, bx2, sy + 58, g_th.accent);
                fill_box(dc, bx1 + 1, sy + 5, bx2 - 1, sy + 24, g_th.tabActiveBg);
                draw_str(dc, bx1 + 8, sy + 7, "IFRAME (Click link to open frame)", 40, g_th.accent);
                draw_str(dc, bx1 + 10, sy + 32, ln->text, (bx2 - bx1 - 20) / CHAR_W, g_th.linkColor);
            }
            continue;
        }

        /* In-Browser Video Player Block (MP4 H.264/AAC, YouTube Storyboard Cinema, HTML5 <video>)
         * Uses true vertical viewport clipping so the video ALWAYS renders at any window size or scrollY! */
        if (ln->kind == LK_VIDEO)
        {
            int boxW = 540, cvH = 264, boxH = 320;
            video_box_dims(t, &boxW, &cvH, &boxH);
            if (boxW > viewW - 16) boxW = viewW - 16;
            int bx1 = g_rcView.left + (viewW - boxW) / 2;
            if (bx1 < g_rcView.left + 8) bx1 = g_rcView.left + 8;
            int by1 = sy + 4;
            int bx2 = bx1 + boxW, by2 = by1 + boxH;

            int vTop = g_rcView.top + 2;
            int vBot = g_rcView.bottom - 2;
            int clipY1 = (by1 < vTop) ? vTop : by1;
            int clipY2 = (by2 > vBot) ? vBot : by2;

            if (clipY2 > clipY1 + 4)
            {
                set_rc(&g_rcVidBox, bx1, clipY1, bx2, clipY2);
                fill_box(dc, bx1, clipY1, bx2, clipY2, RGB_W32(9, 13, 24));
                draw_border(dc, bx1, clipY1, bx2, clipY2, g_th.accent);

                /* 16:9 Cinema Frame Area (clipped smoothly against viewport!) */
                int cvX = bx1 + 4, cvY = by1 + 4, cvW = boxW - 8;
                int cvVis1 = (cvY < vTop) ? vTop : cvY;
                int cvVis2 = (cvY + cvH > vBot) ? vBot : (cvY + cvH);
                if (cvVis2 > cvVis1)
                {
                    fill_box(dc, cvX, cvVis1, cvX + cvW, cvVis2, RGB_W32(0, 0, 0));
                    set_rc(&g_rcVidCanvas, cvX, cvVis1, cvX + cvW, cvVis2);
                    set_rc(&g_rcVidCanvasFull, cvX, cvY, cvX + cvW, cvY + cvH);

                    int fw = 0, fh = 0;
                    const unsigned char* bgra = t->video ? wv_frame_bgra(t->video, &fw, &fh) : 0;
                    if (bgra && fw > 0 && fh > 0)
                    {
                        int dw = cvW, dh = (fh * cvW) / fw;
                        if (dh > cvH) { dh = cvH; dw = (fw * cvH) / fh; }
                        if (dw < 16) dw = 16;
                        if (dh < 16) dh = 16;
                        int dx = cvX + (cvW - dw) / 2;
                        int dy = cvY + (cvH - dh) / 2;
                        int dVis1 = (dy < vTop) ? vTop : dy;
                        int dVis2 = (dy + dh > vBot) ? vBot : (dy + dh);
                        if (dVis2 > dVis1)
                        {
                            int srcY = ((dVis1 - dy) * fh) / dh;
                            int srcH = ((dVis2 - dVis1) * fh) / dh;
                            if (srcH < 1) srcH = 1;
                            if (srcY + srcH > fh) srcH = fh - srcY;
                            BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
                            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                            bmi.bmiHeader.biWidth = fw;
                            bmi.bmiHeader.biHeight = -fh;
                            bmi.bmiHeader.biPlanes = 1;
                            bmi.bmiHeader.biBitCount = 32;
                            StretchDIBits(dc, dx, dVis1, dw, dVis2 - dVis1, 0, srcY, fw, srcH, bgra, &bmi, 0, SRCCOPY);
                        }
                    }
                    else if (cvY + cvH / 2 >= vTop && cvY + cvH / 2 + 16 <= vBot)
                    {
                        draw_str(dc, cvX + 60, cvY + cvH / 2 - 8, "No Video Stream Loaded (Open .mp4 or YouTube)", 48, g_th.textMuted);
                    }
                }
                else set_rc(&g_rcVidCanvas, 0, 0, 0, 0);

                /* Clickable Timeline Scrubber Bar */
                int barY1 = cvY + cvH + 6, barY2 = barY1 + 12;
                int barX1 = bx1 + 10, barX2 = bx2 - 10;
                unsigned int posMs = t->video ? wv_pos_ms(t->video) : 0;
                unsigned int durMs = t->video ? wv_duration_ms(t->video) : 0;
                if (barY1 >= vTop && barY2 <= vBot)
                {
                    set_rc(&g_rcVidBar, barX1, barY1, barX2, barY2);
                    fill_box(dc, barX1, barY1, barX2, barY2, RGB_W32(34, 46, 72));
                    draw_border(dc, barX1, barY1, barX2, barY2, RGB_W32(68, 92, 134));
                    if (durMs > 0)
                    {
                        int fillW = (int)((QWORD)(barX2 - barX1 - 2) * (QWORD)posMs / (QWORD)durMs);
                        if (fillW > barX2 - barX1 - 2) fillW = barX2 - barX1 - 2;
                        if (fillW > 0) fill_box(dc, barX1 + 1, barY1 + 1, barX1 + 1 + fillW, barY2 - 1, RGB_W32(239, 68, 68));
                    }
                }
                else set_rc(&g_rcVidBar, 0, 0, 0, 0);

                /* Playback Control Buttons Row */
                int ctlY1 = barY2 + 6, ctlY2 = ctlY1 + 26;
                if (ctlY1 >= vTop && ctlY2 <= vBot)
                {
                    int cx = bx1 + 10;
                    set_rc(&g_rcVidPlay,  cx, ctlY1, cx + 56, ctlY2); cx += 60;
                    set_rc(&g_rcVidBack,  cx, ctlY1, cx + 38, ctlY2); cx += 42;
                    set_rc(&g_rcVidFwd,   cx, ctlY1, cx + 38, ctlY2); cx += 42;
                    set_rc(&g_rcVidStop,  cx, ctlY1, cx + 44, ctlY2); cx += 48;
                    set_rc(&g_rcVidMute,  cx, ctlY1, cx + 50, ctlY2); cx += 54;
                    set_rc(&g_rcVidSpeed, cx, ctlY1, cx + 34, ctlY2); cx += 38;

                    int isPlay = t->video && wv_is_playing(t->video);
                    int isMute = t->video && wv_is_muted(t->video);
                    draw_btn(dc, &g_rcVidPlay, isPlay ? "Pause" : "Play",
                             isPlay ? RGB_W32(220, 38, 38) : RGB_W32(22, 163, 74),
                             RGB_W32(255, 255, 255), g_th.tabBorder);
                    draw_btn(dc, &g_rcVidBack, "<<", g_th.btnBg, g_th.btnText, g_th.tabBorder);
                    draw_btn(dc, &g_rcVidFwd,  ">>", g_th.btnBg, g_th.btnText, g_th.tabBorder);
                    draw_btn(dc, &g_rcVidStop, "Stop", g_th.btnBg, g_th.btnText, g_th.tabBorder);
                    draw_btn(dc, &g_rcVidMute, isMute ? "Muted" : "Audio",
                             isMute ? RGB_W32(127, 29, 29) : g_th.btnBg, g_th.btnText, g_th.tabBorder);
                    char spLbl[8]; snprintf(spLbl, sizeof(spLbl), "%dx", t->video ? wv_speed(t->video) : 1);
                    draw_btn(dc, &g_rcVidSpeed, spLbl, g_th.btnBg, g_th.accent, g_th.tabBorder);

                    unsigned int ps = posMs / 1000U, ds = durMs / 1000U;
                    char tbuf[80];
                    if (t->video && wv_mode(t->video) == WV_MODE_STORYBOARD)
                        snprintf(tbuf, sizeof(tbuf), "%u:%02u/%u:%02u [F%d/%d]",
                                 ps / 60U, ps % 60U, ds / 60U, ds % 60U,
                                 wv_sb_frame_index(t->video) + 1, wv_sb_frame_total(t->video));
                    else
                        snprintf(tbuf, sizeof(tbuf), "%u:%02u/%u:%02u %s",
                                 ps / 60U, ps % 60U, ds / 60U, ds % 60U,
                                 t->video ? wv_codec_info(t->video) : "");
                    draw_str(dc, cx + 4, ctlY1 + 5, tbuf, (bx2 - cx - 8) / CHAR_W, RGB_W32(226, 232, 240));
                }
                else
                {
                    set_rc(&g_rcVidPlay, 0, 0, 0, 0); set_rc(&g_rcVidBack, 0, 0, 0, 0);
                    set_rc(&g_rcVidFwd, 0, 0, 0, 0);  set_rc(&g_rcVidStop, 0, 0, 0, 0);
                    set_rc(&g_rcVidMute, 0, 0, 0, 0); set_rc(&g_rcVidSpeed, 0, 0, 0, 0);
                }
                g_vidRectValid = 1;
                if (yt_is_short(t)) sh_draw_side(dc, t, bx2 + 16, by1);
            }
            continue;
        }

        /* 4-Column Responsive Image & Video Gallery Grid Row */
        if (ln->kind == LK_IMG_ROW)
        {
            int cardW = 216, cardH = ln->rowTall ? IMG_TALL_H : 186, gap = 12, baseX = g_rcView.left + 10;
            img_row_metrics(ln->rowTall, &baseX, &cardW, &gap);
            for (int c = 0; c < ln->rowImgCount && c < 6; c++)
            {
                int ii = ln->rowImgs[c];
                if (ii < 0 || ii >= t->imageCount) continue;
                DOC_IMAGE* im = &t->images[ii];
                int cx1 = baseX + c * (cardW + gap);
                int cx2 = cx1 + cardW;
                int cyTop = sy + 4, cyBot = sy + 4 + cardH;
                int cut = (cyTop < g_rcView.top + 1 || cyBot > g_rcView.bottom - 1);
                if (cut && !ln->rowTall) continue;

                int isHov = (im->linkIdx >= 0 && im->linkIdx == g_hoverLinkIdx);
                if (!cut) mp_pill(dc, cx1, cyTop, cx2, cyBot, g_th.viewBg, isHov ? g_th.accent : g_th.tableBorder);

                int thumbBoxW = cardW - 12, thumbBoxH = cardH - 48;
                int tx1 = cx1 + 6, ty1 = cyTop + 6;
                /* A tall card at the edge of the view is shown in part: v1..v2 of its picture box */
                int v1 = ty1, v2 = ty1 + thumbBoxH;
                if (v1 < g_rcView.top + 1) v1 = g_rcView.top + 1;
                if (v2 > g_rcView.bottom - 1) v2 = g_rcView.bottom - 1;
                if (v2 > v1) fill_box(dc, tx1, v1, tx1 + thumbBoxW, v2, g_th.quoteBg);
                if (im->bgra && im->w > 0 && im->h > 0)
                {
                    int dw = thumbBoxW, dh = (im->h * thumbBoxW) / im->w;
                    if (dh > thumbBoxH) { dh = thumbBoxH; dw = (im->w * thumbBoxH) / im->h; }
                    if (dw < 8) dw = 8; if (dh < 8) dh = 8;
                    int dx = tx1 + (thumbBoxW - dw) / 2;
                    int dy = ty1 + (thumbBoxH - dh) / 2;
                    int srcX = 0, srcY = 0, srcW = im->w, srcH = im->h;
                    if (ln->rowTall)
                    {
                        /* Fill the card; what sticks out is cut off on both sides */
                        dw = thumbBoxW; dh = thumbBoxH; dx = tx1; dy = ty1;
                        if (im->w * dh > im->h * dw) { srcW = im->h * dw / dh; if (srcW < 1) srcW = 1; srcX = (im->w - srcW) / 2; }
                        else { srcH = im->w * dh / dw; if (srcH < 1) srcH = 1; srcY = (im->h - srcH) / 2; }
                        if (cut)
                        {
                            int top = srcY + srcH * (v1 - ty1) / thumbBoxH, bot = srcY + srcH * (v2 - ty1) / thumbBoxH;
                            dy = v1; dh = v2 - v1; srcY = top; srcH = bot - top;
                        }
                    }
                    BITMAPINFO bmi;
                    memset(&bmi, 0, sizeof(bmi));
                    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                    bmi.bmiHeader.biWidth = im->w;
                    bmi.bmiHeader.biHeight = -im->h;
                    bmi.bmiHeader.biPlanes = 1;
                    bmi.bmiHeader.biBitCount = 32;
                    if (dh > 0 && srcH > 0) StretchDIBits(dc, dx, dy, dw, dh, srcX, srcY, srcW, srcH, im->bgra, &bmi, 0, SRCCOPY);
                }
                else if (!cut)
                {
                    draw_str(dc, tx1 + (thumbBoxW - 80) / 2, ty1 + 60, "Loading...", 12, g_th.textMuted);
                }
                int maxCap = (cardW - 14) / CHAR_W;
                if (cut && (cyTop + cardH - 37 < g_rcView.top + 1 || cyBot > g_rcView.bottom - 1)) continue;
                draw_str(dc, cx1 + 7, cyTop + cardH - 37, im->alt, maxCap, isHov ? g_th.linkHover : g_th.textNormal);
                if (ln->rowTall)
                {
                    draw_str(dc, cx1 + 7, cyTop + cardH - 19, im->alt + str_fit(im->alt, maxCap), maxCap, isHov ? g_th.linkHover : g_th.textNormal);
                    continue;
                }
                char dimBuf[32];
                if (im->w > 0) snprintf(dimBuf, sizeof(dimBuf), "%s %dx%d", im->fmt, im->w, im->h);
                else s_copy(dimBuf, "Click to open", sizeof(dimBuf));
                draw_str(dc, cx1 + 7, cyTop + cardH - 19, dimBuf, maxCap, g_th.textMuted);
            }
            continue;
        }

        /* Multi-Format Image Rendering (Inline & Full-Size Viewer) */
        if (ln->kind == LK_IMAGE && ln->imgIdx >= 0 && ln->imgIdx < t->imageCount)
        {
            DOC_IMAGE* im = &t->images[ln->imgIdx];
            if (im->bgra && im->w > 0 && im->h > 0)
            {
                int maxW = im->fullView ? (viewW - 28) : (viewW - 36);
                int maxH = im->fullView ? 430 : 260;
                int dw = (im->reqW > 0) ? im->reqW : im->w;
                int dh = (im->reqH > 0) ? im->reqH : im->h;
                if (dw > maxW) { dh = (dh * maxW) / dw; dw = maxW; }
                if (dh > maxH) { dw = (dw * maxH) / dh; dh = maxH; }
                if (dw < 8) dw = 8; if (dh < 8) dh = 8;
                int ix = (ln->align == 1 || im->fullView) ? (g_rcView.left + (viewW - dw) / 2) : lx;
                if (ix < g_rcView.left + 8) ix = g_rcView.left + 8;
                if (sy + 2 >= g_rcView.top + 2 && sy + 2 + dh <= g_rcView.bottom - 2)
                {
                    BITMAPINFO bmi;
                    memset(&bmi, 0, sizeof(bmi));
                    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                    bmi.bmiHeader.biWidth = im->w;
                    bmi.bmiHeader.biHeight = -im->h;
                    bmi.bmiHeader.biPlanes = 1;
                    bmi.bmiHeader.biBitCount = 32;
                    StretchDIBits(dc, ix, sy + 2, dw, dh, 0, 0, im->w, im->h, im->bgra, &bmi, 0, SRCCOPY);
                    draw_border(dc, ix - 1, sy + 1, ix + dw + 1, sy + 3 + dh,
                                (im->linkIdx >= 0 && im->linkIdx == g_hoverLinkIdx) ? g_th.accent : g_th.viewBorder);
                    char cap[96];
                    snprintf(cap, sizeof(cap), "[%s %dx%d] %s", im->fmt, im->w, im->h, im->alt);
                    draw_str(dc, ix, sy + 5 + dh, cap, (g_rcView.right - 14 - ix) / CHAR_W, g_th.textMuted);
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
            int drawLen = (sp->len < maxC) ? sp->len : jg_euckr_safe_len(ln->text + sp->start, maxC);
            if (drawLen <= 0) continue;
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

    /* 5b. Interactive Bottom JavaScript Console Panel */
    if (t->jsConsoleOpen)
    {
        int py1 = CLIENT_H - 24 - 116;
        int py2 = CLIENT_H - 24;
        fill_box(dc, 0, py1, CLIENT_W, py2, RGB_W32(11, 17, 30));
        draw_hline(dc, 0, CLIENT_W, py1, g_th.accent);
        fill_box(dc, 0, py1 + 1, CLIENT_W, py1 + 22, RGB_W32(22, 34, 56));
        char chdr[96];
        snprintf(chdr, sizeof(chdr), "JavaScript Console | Inline scripts: %d | External: %d | Logs: %d",
                 t->scriptCount, t->extScriptCount, t->js ? js_console_count(t->js) : 0);
        draw_str(dc, 8, py1 + 4, chdr, 86, g_th.accent);

        set_rc(&g_rcJsClear, CLIENT_W - 112, py1 + 2, CLIENT_W - 62, py1 + 20);
        set_rc(&g_rcJsClose, CLIENT_W - 58,  py1 + 2, CLIENT_W - 8,  py1 + 20);
        draw_btn(dc, &g_rcJsClear, "Clear", g_th.btnBg, g_th.btnText, g_th.tabBorder);
        draw_btn(dc, &g_rcJsClose, "Close", g_th.btnBg, g_th.btnText, g_th.tabBorder);

        int cnt = t->js ? js_console_count(t->js) : 0;
        int start = (cnt > 4) ? (cnt - 4) : 0;
        int ly = py1 + 25;
        for (int i = start; i < cnt && ly < py2 - 28; i++, ly += 16)
        {
            int lvl = 0;
            const char* line = js_console_line(t->js, i, &lvl);
            DWORD lc = (lvl == 2) ? RGB_W32(248, 113, 113) : (lvl == 1 ? RGB_W32(250, 204, 21) : RGB_W32(134, 239, 172));
            draw_str(dc, 10, ly, line, (CLIENT_W - 20) / CHAR_W, lc);
        }
        if (cnt == 0)
            draw_str(dc, 10, py1 + 32, "Type JavaScript below (e.g. 2+2*10, console.log('hi'), document.title='JG!') and press Enter", 104, g_th.textMuted);

        /* REPL Input Box + Run Button */
        draw_str(dc, 8, py2 - 22, ">", 1, g_th.accent);
        set_rc(&g_rcJsBox, 22, py2 - 25, CLIENT_W - 66, py2 - 3);
        set_rc(&g_rcJsRun, CLIENT_W - 60, py2 - 25, CLIENT_W - 8, py2 - 3);
        fill_box(dc, g_rcJsBox.left, g_rcJsBox.top, g_rcJsBox.right, g_rcJsBox.bottom, g_th.inputBg);
        draw_border(dc, g_rcJsBox.left, g_rcJsBox.top, g_rcJsBox.right, g_rcJsBox.bottom,
                    (g_focus == FOC_JS) ? g_th.inputFocus : g_th.inputBorder);
        draw_str(dc, g_rcJsBox.left + 6, g_rcJsBox.top + 3, g_jsEdit, (g_rcJsBox.right - g_rcJsBox.left - 12) / CHAR_W, g_th.inputText);
        if (g_focus == FOC_JS && g_caretBlink)
        {
            int cx = g_rcJsBox.left + 6 + g_jsEditLen * CHAR_W;
            if (cx < g_rcJsBox.right - 4) fill_box(dc, cx, g_rcJsBox.top + 3, cx + 2, g_rcJsBox.bottom - 3, g_th.accent);
        }
        draw_btn(dc, &g_rcJsRun, "Run", RGB_W32(22, 163, 74), RGB_W32(255, 255, 255), g_th.tabBorder);
    }

    /* 6. Status Bar + Bottom-Right Resize Drag Grip */
    fill_box(dc, 0, CLIENT_H - 24, CLIENT_W, CLIENT_H, g_th.statusBg);
    draw_hline(dc, 0, CLIENT_W, CLIENT_H - 24, g_th.viewBorder);
    char stBuf[200];
    if (g_hoverLinkIdx >= 0 && g_hoverLinkIdx < t->linkCount)
        snprintf(stBuf, sizeof(stBuf), "Link: %s  (L-Click: Open | R-Click: New Tab)", t->links[g_hoverLinkIdx].href);
    else
    {
        int pct = (maxScroll > 0) ? ((t->scrollY * 100) / maxScroll) : 100;
        if (t->blockedCount > 0)
            snprintf(stBuf, sizeof(stBuf), "%d%%  |  %d blocked  |  %s", pct, t->blockedCount, g_pageHover[0] ? g_pageHover : t->status);
        else
            snprintf(stBuf, sizeof(stBuf), "%s  |  %dx%d  |  %d%%", g_pageHover[0] ? g_pageHover : t->status, g_clientW, g_clientH, pct);
    }
    draw_str(dc, 10, CLIENT_H - 20, stBuf, (CLIENT_W - 88) / CHAR_W, g_th.statusText);

    set_rc(&g_rcImeBtn, CLIENT_W - 68, CLIENT_H - 22, CLIENT_W - 26, CLIENT_H - 2);
    {
        int kr = JG_ImeIsKorean();
        draw_btn(dc, &g_rcImeBtn, kr ? "KR" : "EN",
                 kr ? RGB_W32(37, 99, 235) : g_th.btnBg,
                 kr ? RGB_W32(255, 255, 255) : g_th.statusText,
                 g_th.tabBorder);
    }

    set_rc(&g_rcResizeGrip, CLIENT_W - 22, CLIENT_H - 22, CLIENT_W - 2, CLIENT_H - 2);
    fill_box(dc, g_rcResizeGrip.left, g_rcResizeGrip.top, g_rcResizeGrip.right, g_rcResizeGrip.bottom, g_th.btnBg);
    draw_border(dc, g_rcResizeGrip.left, g_rcResizeGrip.top, g_rcResizeGrip.right, g_rcResizeGrip.bottom, g_th.tabBorder);
    HGDIOBJ gpen = CreatePen(0, 1, g_th.accent);
    SelectObject(dc, gpen);
    MoveToEx(dc, CLIENT_W - 16, CLIENT_H - 5, 0); LineTo(dc, CLIENT_W - 5, CLIENT_H - 16);
    MoveToEx(dc, CLIENT_W - 11, CLIENT_H - 5, 0); LineTo(dc, CLIENT_W - 5, CLIENT_H - 11);
    MoveToEx(dc, CLIENT_W - 6,  CLIENT_H - 5, 0); LineTo(dc, CLIENT_W - 5, CLIENT_H - 6);
    DeleteObject(gpen);

    /* 7. Overlays */
    paint_suggestions(dc);
    paint_menu(dc);
    paint_ctx(dc);
}

static void paint_all(void)
{
    compose_frame();
    InvalidateRect(g_hwnd, 0, 0);
    UpdateWindow(g_hwnd);
}

/* A script of the page takes long, and nothing else happens in that time: says so in the status bar.
 * Straight to the window: the page is half changed now, and the next painting brings the old line back. */
static void js_cb_busy(void* ctx, unsigned int ms)
{
    TAB_STATE* t = (TAB_STATE*)ctx; char line[80]; HDC dc;
    if (!g_hwnd || g_tabCount <= 0 || t != g_tabs[g_activeTab] || !(dc = GetDC(g_hwnd))) return;
    snprintf(line, sizeof(line), "The page is working ... %d s", (int)(ms / 1000));
    fill_box(dc, 0, CLIENT_H - 23, CLIENT_W - 70, CLIENT_H, g_th.statusBg);
    draw_str(dc, 10, CLIENT_H - 20, line, (CLIENT_W - 88) / CHAR_W, g_th.statusText);
    ReleaseDC(g_hwnd, dc);
    InvalidateRect(g_hwnd, 0, 0);
}

/* Fast partial video-only blit: updates ONLY the video canvas + scrubber bar directly
 * to screen without redrawing tabs, toolbar, text, or copying full 1280x960 framebuffer! */
static void paint_video_only(void)
{
    static unsigned int s_lastStretchMs = 0;
    static unsigned int s_lastBlitMs = 0;
    unsigned int tSt0 = GetTickCount();
    if (!g_hwnd || !g_memDC || !g_vidRectValid || g_tabCount <= 0 ||
        g_menuOpen || g_sugCount > 0) { paint_all(); return; } /* the video must not cover the overlays */
    TAB_STATE* t = g_tabs[g_activeTab];
    if (!t->video || wv_mode(t->video) == WV_MODE_NONE) return;

    HDC dc = g_memDC;
    int fw = 0, fh = 0, ytp = yt_is_page(t);
    if (ytp) { if (g_ctxOpen) return; yt_player_paint(dc, t); }
    const unsigned char* bgra = wv_frame_bgra(t->video, &fw, &fh);
    if (!ytp && bgra && fw > 0 && fh > 0 && g_rcVidCanvas.right > g_rcVidCanvas.left && g_rcVidCanvas.bottom > g_rcVidCanvas.top)
    {
        int cvX = g_rcVidCanvasFull.left, cvY = g_rcVidCanvasFull.top;
        int cvW = g_rcVidCanvasFull.right - g_rcVidCanvasFull.left;
        int cvH = g_rcVidCanvasFull.bottom - g_rcVidCanvasFull.top;
        int dw = cvW, dh = (fh * cvW) / fw;
        if (dh > cvH) { dh = cvH; dw = (fw * cvH) / fh; }
        if (dw < 16) dw = 16; if (dh < 16) dh = 16;
        int dx = cvX + (cvW - dw) / 2;
        int dy = cvY + (cvH - dh) / 2;

        int clipTop = g_rcVidCanvas.top;
        int clipBot = g_rcVidCanvas.bottom;
        int dVis1 = dy < clipTop ? clipTop : dy;
        int dVis2 = (dy + dh) > clipBot ? clipBot : (dy + dh);
        if (dVis2 > dVis1)
        {
            int srcY = ((dVis1 - dy) * fh) / dh;
            int srcH = ((dVis2 - dVis1) * fh) / dh;
            if (srcY < 0) srcY = 0;
            if (srcH < 1) srcH = 1;
            if (srcY + srcH > fh) srcH = fh - srcY;
            BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = fw;
            bmi.bmiHeader.biHeight = -fh;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            StretchDIBits(dc, dx, dVis1, dw, dVis2 - dVis1, 0, srcY, fw, srcH, bgra, &bmi, 0, SRCCOPY);
        }
    }
    s_lastStretchMs = GetTickCount() - tSt0;

    if (!ytp && g_rcVidBar.right > g_rcVidBar.left && g_rcVidBar.bottom > g_rcVidBar.top &&
        g_rcVidBar.top >= g_rcView.top && g_rcVidBar.bottom <= g_rcView.bottom)
    {
        int barX1 = g_rcVidBar.left, barY1 = g_rcVidBar.top, barX2 = g_rcVidBar.right, barY2 = g_rcVidBar.bottom;
        fill_box(dc, barX1 + 1, barY1 + 1, barX2 - 1, barY2 - 1, RGB_W32(34, 46, 72));
        unsigned int posMs = wv_pos_ms(t->video);
        unsigned int durMs = wv_duration_ms(t->video);
        if (durMs > 0)
        {
            int fillW = (int)((QWORD)(barX2 - barX1 - 2) * (QWORD)posMs / (QWORD)durMs);
            if (fillW > barX2 - barX1 - 2) fillW = barX2 - barX1 - 2;
            if (fillW > 0) fill_box(dc, barX1 + 1, barY1 + 1, barX1 + 1 + fillW, barY2 - 1, RGB_W32(239, 68, 68));
        }
        /* Update timestamp text area to right of Speed button */
        if (g_rcVidSpeed.right > 0 && g_rcVidBox.right > g_rcVidSpeed.right + 12 &&
            g_rcVidSpeed.bottom <= g_rcView.bottom)
        {
            int tx = g_rcVidSpeed.right + 8;
            int ty = g_rcVidSpeed.top;
            int tw = g_rcVidBox.right - 6 - tx;
            fill_box(dc, tx, ty, g_rcVidBox.right - 4, g_rcVidSpeed.bottom, RGB_W32(9, 13, 24));
            unsigned int ps = posMs / 1000U, ds = durMs / 1000U;
            char tbuf[80];
            if (wv_mode(t->video) == WV_MODE_STORYBOARD)
                snprintf(tbuf, sizeof(tbuf), "%u:%02u/%u:%02u [F%d/%d]",
                         ps / 60U, ps % 60U, ds / 60U, ds % 60U,
                         wv_sb_frame_index(t->video) + 1, wv_sb_frame_total(t->video));
            else
            {
                unsigned int pfFps = 0, pfDec = 0, pfYuv = 0;
                wv_get_perf(t->video, &pfFps, &pfDec, &pfYuv);
                unsigned int nAhead = 0, nKbps = 0;
                wv_get_net(t->video, &nAhead, &nKbps);
                if (nKbps > 0)
                    snprintf(tbuf, sizeof(tbuf), "%u:%02u/%u:%02u %ufps +%us %u.%uMbps",
                             ps / 60U, ps % 60U, ds / 60U, ds % 60U, pfFps, nAhead / 1000U, nKbps / 1000U, nKbps % 1000U / 100U);
                else if (pfFps > 0 || pfDec > 0)
                    snprintf(tbuf, sizeof(tbuf), "%u:%02u/%u:%02u %ufps d:%u y:%u s:%u b:%u",
                             ps / 60U, ps % 60U, ds / 60U, ds % 60U,
                             pfFps, pfDec, pfYuv, s_lastStretchMs, s_lastBlitMs);
                else
                    snprintf(tbuf, sizeof(tbuf), "%u:%02u/%u:%02u %s",
                             ps / 60U, ps % 60U, ds / 60U, ds % 60U, wv_codec_info(t->video));
            }
            draw_str(dc, tx, ty + 5, tbuf, tw / CHAR_W, RGB_W32(226, 232, 240));
        }
    }

    int bx1 = g_rcVidBox.left < g_rcView.left ? g_rcView.left : g_rcVidBox.left;
    int by1 = g_rcVidBox.top < g_rcView.top ? g_rcView.top : g_rcVidBox.top;
    int bx2 = g_rcVidBox.right > g_rcView.right ? g_rcView.right : g_rcVidBox.right;
    int by2 = g_rcVidBox.bottom > g_rcView.bottom ? g_rcView.bottom : g_rcVidBox.bottom;
    int bw = bx2 - bx1;
    int bh = by2 - by1;
    if (bw > 0 && bh > 0)
    {
        unsigned int tBlit0 = GetTickCount();
        HDC hdc = GetDC(g_hwnd);
        if (hdc)
        {
            BitBlt(hdc, bx1, by1, bw, bh, g_memDC, bx1, by1, SRCCOPY);
            ReleaseDC(g_hwnd, hdc);
        }
        s_lastBlitMs = GetTickCount() - tBlit0;
    }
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
        if (docY < t->lines[i].yPos) break; /* sorted: nothing further down can match */
        if (docY < t->lines[i].yPos + t->lines[i].height) return i;
    }
    return -1;
}

static int find_link_at(TAB_STATE* t, int mx, int my)
{
    int li = find_line_at(t, mx, my);
    if (li < 0) return -1;
    DOC_LINE* ln = &t->lines[li];
    if (ln->kind == LK_IMG_ROW)
    {
        int cardW = 216, gap = 12, baseX = g_rcView.left + 10;
        img_row_metrics(ln->rowTall, &baseX, &cardW, &gap);
        for (int c = 0; c < ln->rowImgCount && c < 6; c++)
        {
            int cx1 = baseX + c * (cardW + gap);
            if (mx >= cx1 && mx < cx1 + cardW)
            {
                int ii = ln->rowImgs[c];
                if (ii >= 0 && ii < t->imageCount) return t->images[ii].linkIdx;
            }
        }
        return -1;
    }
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

    char query[2048]; int qp = 0; query[0] = '\0';
    for (int i = 0; i < t->formCount; i++)
    {
        DOC_FORM* fm = &t->forms[i];
        if (fm->formGroup != grp) continue;
        if (fm->kind == FC_SUBMIT || fm->kind == FC_RESET) continue;
        if ((fm->kind == FC_CHECKBOX || fm->kind == FC_RADIO) && !fm->checked) continue;
        if (fm->kind == FC_HIDDEN && (!fm->value[0] || s_ieq(fm->name, "iflsig") || s_ieq(fm->name, "biw") || s_ieq(fm->name, "bih"))) continue;
        char en[128], ev[512], pair[648];
        url_encode(fm->name, en, sizeof(en));
        url_encode(fm->value[0] ? fm->value : (fm->kind == FC_CHECKBOX || fm->kind == FC_RADIO ? "on" : ""), ev, sizeof(ev));
        snprintf(pair, sizeof(pair), "%s=%s", en, ev);
        int pl = (int)strlen(pair);
        if (qp + pl + 2 > (int)sizeof(query)) break; /* a field is sent whole or not at all */
        if (qp > 0) query[qp++] = '&';
        memcpy(query + qp, pair, (size_t)pl + 1);
        qp += pl;
    }

    g_focus = FOC_NONE; g_activeFormIdx = -1;
    if (!nav_allowed(t, action))
    {
        s_copy(t->status, "Blocked: a web page may not open local files or browser actions", sizeof(t->status));
    }
    else if (isPost)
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
    ofn.lpstrTitle = "Open Local HTML / MP4 Video / PNG / JPEG / GIF / BMP / TXT";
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
    char path[256];
    if (s_istarts(t->contentType, "video/mp4")) s_copy(path, "C:/video.mp4", sizeof(path));
    else if (s_istarts(t->contentType, "image/PNG") || s_istarts(t->contentType, "image/png")) s_copy(path, "C:/image.png", sizeof(path));
    else if (s_istarts(t->contentType, "image/GIF") || s_istarts(t->contentType, "image/gif")) s_copy(path, "C:/image.gif", sizeof(path));
    else if (s_istarts(t->contentType, "image/")) s_copy(path, "C:/image.jpg", sizeof(path));
    else s_copy(path, "C:/page.html", sizeof(path));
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

static void run_js_repl(TAB_STATE* t)
{
    if (!t || !t->js || !g_jsEdit[0]) return;
    char echo[JS_CONSOLE_LINE];
    snprintf(echo, sizeof(echo), "> %s", g_jsEdit);
    js_console_push(t->js, 0, echo);

    char res[256];
    js_eval(t->js, g_jsEdit, g_jsEditLen, res, sizeof(res));
    if (res[0] && strcmp(res, "undefined") != 0)
    {
        char out[JS_CONSOLE_LINE];
        snprintf(out, sizeof(out), "<- %s", res);
        js_console_push(t->js, 1, out);
    }
    g_jsEdit[0] = '\0'; g_jsEditLen = 0;
    if (t->jsPendingNav[0])
    {
        char nav[MAX_URL]; s_copy(nav, t->jsPendingNav, sizeof(nav));
        t->jsPendingNav[0] = '\0';
        content_navigate(t, nav);
    }
}

/* ============================================================================
 * Main Window Procedure
 * ============================================================================ */
static LRESULT BrowserWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    static JG_HANGUL_IME g_ime = { -1, -1, 0, 0, 0 };
    if (msg == WM_CREATE)
    {
        g_hwnd = hwnd;
        g_memDC = CreateCompatibleDC(0);
        ensure_backbuffer();
        opt_load();
        apply_theme(g_opt.dark);
        auth_init_and_load();
        wl_fonts(font_file);
        store_load();
        bm_load_disk();
        history_load();

        char startUrl[MAX_URL]; startUrl[0] = '\0';
        const char* cmd = GetCommandLineA();
        if (cmd && cmd[0])
        {
            const char* sp = strchr(cmd, ' ');
            if (sp) { while (*sp == ' ') sp++; if (*sp) s_copy(startUrl, sp, sizeof(startUrl)); }
        }
        int front = session_load();
        if (startUrl[0] || front < 0) open_new_tab(startUrl[0] ? startUrl : "about:home");
        else
        {
            g_activeTab = front;
            s_copy(g_tabs[front]->status, "Restoring the last session ...", sizeof(g_tabs[front]->status));
            g_deferTab = front; /* loaded from the timer, after the window is on screen */
        }
        SetTimer(hwnd, 1, 10, 0);
        compose_frame();
        return 0;
    }
    else if (msg == WM_TIMER)
    {
        g_timerTickCount++;
        int needFullPaint = 0;
        int needVideoPaint = 0;
        DWORD now = GetTickCount();
        if (g_deferTab >= 0)
        {
            int idx = g_deferTab;
            g_deferTab = -1;
            if (idx < g_tabCount && idx == g_activeTab && g_tabs[idx]->sleeping) tab_activate(idx);
            needFullPaint = 1;
        }
        if (g_persistDirty && (now - g_persistTick) >= 3000) persist_now();
        store_tick(now);
        if (g_auth && g_auth->dirty)
        {
            /* Stay signed in even if the computer is just switched off; not more than every 20 seconds */
            static DWORD s_seen = 0, s_saved = 0;
            if (!s_seen) s_seen = now ? now : 1;
            else if (now - s_seen >= 4000 && (!s_saved || now - s_saved >= 20000)) { auth_save_disk(); s_seen = 0; s_saved = now ? now : 1; }
        }
        if (g_tabCount > 0)
        {
            TAB_STATE* t = g_tabs[g_activeTab];
            if (t->video && wv_is_playing(t->video))
            {
                if (wv_tick(t->video, now)) needVideoPaint = 1;
                /* Shorts start again at the end */
                if (!wv_is_playing(t->video) && yt_is_short(t) && wv_duration_ms(t->video) > 0 &&
                    wv_pos_ms(t->video) + 1500U >= wv_duration_ms(t->video))
                {
                    wv_play(t->video, now);
                    s_copy(t->status, t->title, sizeof(t->status));
                    needFullPaint = 1;
                }
            }
            yt_tick(t, now);
            if (page_tick(t, now)) needFullPaint = 1;
            if (t->isWebtoonPortal && t->webtoon)
            {
                if (webtoon_tick_prefetch(t)) needFullPaint = 1;
            }
            if (t->audioActive && t->audioPlaying)
            {
                unsigned int dt = (unsigned int)(now - t->audioLastTickMs);
                t->audioLastTickMs = now;
                if (dt > 0 && dt < 2000)
                {
                    unsigned int dur = t->audioDurMs ? t->audioDurMs : 24000;
                    t->audioPosMs = (t->audioPosMs + dt) % dur;
                    needFullPaint = 1;
                }
            }
            if (t->js && js_has_pending_timers(t->js))
            {
                if (js_tick_timers(t->js, now) > 0 || t->jsNeedsRepaint)
                {
                    t->jsNeedsRepaint = 0;
                    needFullPaint = 1;
                }
            }
            if (page_after_js(t)) needFullPaint = 1;
        }
        if (g_auth && g_auth->devicePending && (now - g_auth->lastPollTickMs) >= (DWORD)(g_auth->pollIntervalSec * 1000))
        {
            g_auth->lastPollTickMs = now;
            if ((auth_oauth_poll_token() || !g_auth->devicePending) && g_tabCount > 0)
            {
                if (s_ieq(g_tabs[g_activeTab]->url, "about:account"))
                    load_about_account(g_tabs[g_activeTab]);
                needFullPaint = 1;
            }
        }
        if (g_focus != FOC_NONE && (g_timerTickCount % 50) == 0) /* 0.5 s: every blink repaints the window */
        {
            g_caretBlink = !g_caretBlink;
            needFullPaint = 1;
        }
        if (needFullPaint) paint_all();
        else if (needVideoPaint) paint_video_only();
        return 0;
    }
    else if (msg == WM_MOUSEWHEEL)
    {
        if (g_tabCount > 0)
        {
            TAB_STATE* t = g_tabs[g_activeTab];
            int delta = (int)(short)((wp >> 16) & 0xFFFF);
            g_ctxOpen = 0;
            if (page_on(t))
            {
                if (GetKeyState(VK_CONTROL) & 0x8000) { page_zoom(t, delta > 0 ? 1 : -1); paint_all(); return 0; }
                if (page_wheel(t, g_mouseX, g_mouseY, delta > 0 ? -60 : 60)) { paint_all(); return 0; }
            }
            if (yt_is_short(t) && t->scrollY == 0)
            {
                /* One video per turn; what was turned while it was loading does not count */
                if (GetTickCount() - g_shTick > 600U) { sh_go(t, delta > 0 ? -1 : 1); paint_all(); }
                return 0;
            }
            t->scrollY += (delta > 0) ? -60 : 60;
            if (t->scrollY < 0) t->scrollY = 0;
            paint_all();
        }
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

        g_pageDrag = 0;
        /* Overlays are on top of everything else */
        if (g_ctxOpen) { ctx_click(t, mx, my); paint_all(); return 0; }
        if (g_menuOpen)
        {
            int row = (my - g_rcMenu.top - 3) / MENU_ROW_H;
            if (pt_in(&g_rcMenu, mx, my) && my >= g_rcMenu.top + 3 && row < MI_COUNT) menu_command(row);
            else g_menuOpen = 0;
            paint_all(); return 0;
        }
        if (g_focus == FOC_URL && g_sugCount > 0 && pt_in(&g_rcSug, mx, my))
        {
            int row = (my - g_rcSug.top - 2) / SUG_ROW_H;
            jg_ime_commit(&g_ime);
            if (my >= g_rcSug.top + 2 && row < g_sugCount) url_go(t, row);
            paint_all(); return 0;
        }
        if (!pt_in(&g_rcUrlBox, mx, my) && !pt_in(&g_rcGo, mx, my))
        {
            if (g_focus == FOC_URL) { jg_ime_commit(&g_ime); g_focus = FOC_NONE; }
            url_focus_end();
        }
        if (pt_in(&g_rcMenuBtn, mx, my)) { g_menuOpen = 1; paint_all(); return 0; }

        for (int i = 0; i < g_tabCount; i++)
        {
            if (pt_in(&g_rcTabClose[i], mx, my)) { close_tab(i); paint_all(); return 0; }
            if (pt_in(&g_rcTab[i], mx, my)) { tab_activate(i); paint_all(); return 0; }
        }
        if (pt_in(&g_rcNewTab, mx, my))   { open_new_tab("about:home"); paint_all(); return 0; }
        if (pt_in(&g_rcWinSmall, mx, my)) { g_isMaximized = 0; resize_browser_window(g_clientW + 4 - 120, g_clientH + 30 - 80); paint_all(); return 0; }
        if (pt_in(&g_rcWinBig, mx, my))   { g_isMaximized = 0; resize_browser_window(g_clientW + 4 + 120, g_clientH + 30 + 80); paint_all(); return 0; }
        if (pt_in(&g_rcWinMax, mx, my))    { toggle_maximize_window(); paint_all(); return 0; }
        if (pt_in(&g_rcReaderBtn, mx, my))
        {
            g_readerMode = !g_readerMode;
            if (!t->isNaverPortal && !t->isWebtoonPortal && !t->isModernPage && t->rawBody)
            {
                parse_html_document(t, (const char*)t->rawBody, t->rawLen, 0, 0);
            }
            snprintf(t->status, sizeof(t->status), "Reader View: %s", g_readerMode ? "ON (Clean Article Focus)" : "OFF (Full Page)");
            paint_all();
            return 0;
        }
        if (pt_in(&g_rcThemeBtn, mx, my))  { apply_theme(!g_darkMode); g_opt.dark = g_darkMode; opt_save(); yt_theme(t); paint_all(); return 0; }
        if (pt_in(&g_rcImeBtn, mx, my))
        {
            jg_ime_commit(&g_ime);
            int kr = JG_ImeToggle();
            snprintf(t->status, sizeof(t->status), "IME: %s (Shift+Space / Han-Eng)", kr ? "Korean (2-Beolsik)" : "English");
            paint_all();
            return 0;
        }
        if (pt_in(&g_rcResizeGrip, mx, my))
        {
            g_resizeDragging = 1;
            g_resizeStartX = mx; g_resizeStartY = my;
            g_resizeBaseW = g_clientW + 4; g_resizeBaseH = g_clientH + 30;
            return 0;
        }

        if (pt_in(&g_rcBack, mx, my))     { tab_go_history(t, -1); paint_all(); return 0; }
        if (pt_in(&g_rcFwd, mx, my))      { tab_go_history(t, 1); paint_all(); return 0; }
        if (pt_in(&g_rcReload, mx, my))   { tab_navigate(t, t->url, 0); paint_all(); return 0; }
        if (pt_in(&g_rcHome, mx, my))     { tab_navigate(t, "about:home", 1); paint_all(); return 0; }
        if (pt_in(&g_rcSecBadge, mx, my)) { tab_navigate(t, "about:headers", 1); paint_all(); return 0; }
        if (pt_in(&g_rcUrlBox, mx, my))
        {
            /* First click selects the address, the second one puts the caret at its end */
            if (g_focus == FOC_URL) { g_urlSelAll = 0; g_caretBlink = 1; }
            else url_focus_begin();
            paint_all(); return 0;
        }
        if (pt_in(&g_rcGo, mx, my))       { jg_ime_commit(&g_ime); url_go(t, -1); paint_all(); return 0; }
        if (pt_in(&g_rcStar, mx, my))     { bookmark_toggle(t); paint_all(); return 0; }
        if (pt_in(&g_rcFindBtn, mx, my)) { g_findOpen = !g_findOpen; g_focus = g_findOpen ? FOC_FIND : FOC_NONE; if (g_findOpen) find_update(0); paint_all(); return 0; }
        if (pt_in(&g_rcJsBtn, mx, my))   { t->jsConsoleOpen = !t->jsConsoleOpen; g_focus = t->jsConsoleOpen ? FOC_JS : FOC_NONE; g_caretBlink = 1; paint_all(); return 0; }
        if (pt_in(&g_rcSrcBtn, mx, my))  { t->viewSource = !t->viewSource; if (t->rawBody) parse_html_document(t, (const char*)t->rawBody, t->rawLen, 0, 0); paint_all(); return 0; }
        if (pt_in(&g_rcOpenBtn, mx, my)) { do_open_file(); return 0; }
        if (pt_in(&g_rcSaveBtn, mx, my)) { do_save_file(); return 0; }
        if (pt_in(&g_rcAcctBtn, mx, my)) { tab_navigate(t, "about:account", 1); paint_all(); return 0; }

        if (t->jsAlertMsg[0] && pt_in(&g_rcAlertClose, mx, my)) { t->jsAlertMsg[0] = '\0'; paint_all(); return 0; }

        if (t->jsConsoleOpen)
        {
            if (pt_in(&g_rcJsBox, mx, my))   { g_focus = FOC_JS; g_caretBlink = 1; paint_all(); return 0; }
            if (pt_in(&g_rcJsRun, mx, my))   { run_js_repl(t); paint_all(); return 0; }
            if (pt_in(&g_rcJsClear, mx, my)) { if (t->js) js_console_clear(t->js); paint_all(); return 0; }
            if (pt_in(&g_rcJsClose, mx, my)) { t->jsConsoleOpen = 0; if (g_focus == FOC_JS) g_focus = FOC_NONE; paint_all(); return 0; }
        }

        if (g_audioRectValid && t->audioActive)
        {
            DWORD now = GetTickCount();
            if (pt_in(&g_rcAudioPlay, mx, my))
            {
                t->audioPlaying = !t->audioPlaying;
                t->audioLastTickMs = now;
                if (t->js && t->audioId[0]) js_dispatch_event(t->js, t->audioId, t->audioPlaying ? "play" : "pause", 0, 0, 0);
                paint_all(); return 0;
            }
            if (pt_in(&g_rcAudioStop, mx, my)) { t->audioPlaying = 0; t->audioPosMs = 0; paint_all(); return 0; }
            if (pt_in(&g_rcAudioMute, mx, my)) { t->audioMuted = !t->audioMuted; paint_all(); return 0; }
            if (pt_in(&g_rcAudioBar, mx, my))
            {
                int bw = g_rcAudioBar.right - g_rcAudioBar.left;
                unsigned int dur = t->audioDurMs ? t->audioDurMs : 24000;
                if (bw > 0) t->audioPosMs = (unsigned int)((QWORD)(mx - g_rcAudioBar.left) * (QWORD)dur / (QWORD)bw);
                paint_all(); return 0;
            }
        }

        if (yt_is_short(t) && pt_in(&g_rcShPrev, mx, my)) { sh_go(t, -1); paint_all(); return 0; }
        if (yt_is_short(t) && pt_in(&g_rcShNext, mx, my)) { sh_go(t, 1); paint_all(); return 0; }
        if (yt_player_click(t, mx, my)) { paint_all(); return 0; }
        if (g_vidRectValid && !t->ytPage && t->video && wv_mode(t->video) != WV_MODE_NONE)
        {
            DWORD now = GetTickCount();
            if (pt_in(&g_rcVidPlay, mx, my) || pt_in(&g_rcVidCanvas, mx, my)) { wv_toggle_play(t->video, now); paint_all(); return 0; }
            if (pt_in(&g_rcVidBack, mx, my))  { wv_seek_rel(t->video, -5000, now); paint_all(); return 0; }
            if (pt_in(&g_rcVidFwd, mx, my))   { wv_seek_rel(t->video,  5000, now); paint_all(); return 0; }
            if (pt_in(&g_rcVidStop, mx, my))  { wv_stop(t->video, now); paint_all(); return 0; }
            if (pt_in(&g_rcVidMute, mx, my))  { wv_toggle_mute(t->video); paint_all(); return 0; }
            if (pt_in(&g_rcVidSpeed, mx, my)) { wv_cycle_speed(t->video); paint_all(); return 0; }
            if (pt_in(&g_rcVidBar, mx, my))
            {
                int bw = g_rcVidBar.right - g_rcVidBar.left;
                unsigned int dur = wv_duration_ms(t->video);
                if (bw > 0 && dur > 0)
                {
                    unsigned int tgt = (unsigned int)((QWORD)(mx - g_rcVidBar.left) * (QWORD)dur / (QWORD)bw);
                    wv_seek_ms(t->video, tgt, now);
                }
                paint_all(); return 0;
            }
        }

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

        if (t->isNaverPortal && t->naver && !t->viewSource && click_naver_portal(t, mx, my, &g_ime))
            return 0;
        if (t->isWebtoonPortal && t->webtoon && !t->viewSource && click_webtoon_portal(t, mx, my, &g_ime))
            return 0;
        if (t->isModernPage && t->modern && !t->viewSource && click_modern_page(t, mx, my, &g_ime))
            return 0;

        if (page_on(t))
        {
            jg_ime_commit(&g_ime); g_activeFormIdx = -1;
            if (pt_in(&g_rcView, mx, my)) page_down(t, mx, my, (GetKeyState(VK_CONTROL) & 0x8000) ? 1 : 0); else g_focus = FOC_NONE;
            paint_all(); return 0;
        }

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
                char fidBuf[32];
                if (fm->id[0]) s_copy(fidBuf, fm->id, sizeof(fidBuf));
                else snprintf(fidBuf, sizeof(fidBuf), "__fm%d", ln->formIdx);

                if (fm->kind == FC_RANGE)
                {
                    int lx = line_start_x(ln);
                    int tx1 = lx + 4, tx2 = lx + 244;
                    int px = mx; if (px < tx1) px = tx1; if (px > tx2) px = tx2;
                    int val = fm->rangeMin + ((px - tx1) * (fm->rangeMax - fm->rangeMin)) / (tx2 - tx1);
                    snprintf(fm->value, sizeof(fm->value), "%d", val);
                    if (fm->onchange[0] && t->js) js_eval(t->js, fm->onchange, (int)strlen(fm->onchange), 0, 0);
                    if (t->js) { js_dispatch_event(t->js, fidBuf, "input", mx, my, val); js_dispatch_event(t->js, fidBuf, "change", mx, my, val); }
                    paint_all(); return 0;
                }
                if (fm->kind == FC_COLOR)
                {
                    static const char* kPal[8] = { "#38bdf8", "#22c55e", "#facc15", "#f87171", "#c084fc", "#fb923c", "#f472b6", "#e2e8f0" };
                    int next = 0;
                    for (int p = 0; p < 8; p++) if (s_ieq(fm->value, kPal[p])) { next = (p + 1) % 8; break; }
                    s_copy(fm->value, kPal[next], sizeof(fm->value));
                    parse_css_color(fm->value, &fm->colorVal);
                    if (fm->onchange[0] && t->js) js_eval(t->js, fm->onchange, (int)strlen(fm->onchange), 0, 0);
                    if (t->js) js_dispatch_event(t->js, fidBuf, "change", mx, my, 0);
                    paint_all(); return 0;
                }
                if (fm->kind == FC_CHECKBOX)
                {
                    fm->checked = !fm->checked;
                    if (fm->onchange[0] && t->js) js_eval(t->js, fm->onchange, (int)strlen(fm->onchange), 0, 0);
                    if (t->js) { js_dispatch_event(t->js, fidBuf, "click", mx, my, 0); js_dispatch_event(t->js, fidBuf, "change", mx, my, 0); }
                    paint_all(); return 0;
                }
                if (fm->kind == FC_RADIO)
                {
                    for (int k = 0; k < t->formCount; k++)
                        if (t->forms[k].kind == FC_RADIO && t->forms[k].formGroup == fm->formGroup && s_ieq(t->forms[k].name, fm->name))
                            t->forms[k].checked = 0;
                    fm->checked = 1;
                    if (fm->onchange[0] && t->js) js_eval(t->js, fm->onchange, (int)strlen(fm->onchange), 0, 0);
                    if (t->js) js_dispatch_event(t->js, fidBuf, "change", mx, my, 0);
                    paint_all(); return 0;
                }
                if (fm->kind == FC_SELECT && fm->optCount > 0)
                {
                    fm->optSel = (fm->optSel + 1) % fm->optCount;
                    s_copy(fm->value, fm->opts[fm->optSel], sizeof(fm->value));
                    if (fm->onchange[0] && t->js) js_eval(t->js, fm->onchange, (int)strlen(fm->onchange), 0, 0);
                    if (t->js) js_dispatch_event(t->js, fidBuf, "change", mx, my, 0);
                    paint_all(); return 0;
                }
                if (fm->kind == FC_BUTTON)
                {
                    if (fm->onclick[0] && t->js)
                    {
                        js_eval(t->js, fm->onclick, (int)strlen(fm->onclick), 0, 0);
                        if (t->jsPendingNav[0])
                        {
                            char nav[MAX_URL]; s_copy(nav, t->jsPendingNav, sizeof(nav));
                            t->jsPendingNav[0] = '\0';
                            content_navigate(t, nav);
                        }
                    }
                    if (t->js) js_dispatch_event(t->js, fidBuf, "click", mx, my, 0);
                    paint_all(); return 0;
                }
                if (fm->kind == FC_SUBMIT) { submit_form_group(t, ln->formIdx); return 0; }
                if (fm->kind == FC_RESET)
                {
                    for (int k = 0; k < t->formCount; k++)
                        if (t->forms[k].formGroup == fm->formGroup && (t->forms[k].kind == FC_TEXT || t->forms[k].kind == FC_PASSWORD || t->forms[k].kind == FC_TEXTAREA || t->forms[k].kind == FC_DATE || t->forms[k].kind == FC_NUMBER))
                            t->forms[k].value[0] = '\0';
                    paint_all(); return 0;
                }
                g_focus = FOC_FORM; g_activeFormIdx = ln->formIdx; g_caretBlink = 1;
                paint_all(); return 0;
            }
            if (ln->onclick[0] && t->js) js_eval(t->js, ln->onclick, (int)strlen(ln->onclick), 0, 0);
            if (ln->elemId[0] && t->js) js_dispatch_event(t->js, ln->elemId, "click", mx, my, 0);
            int lidx = find_link_at(t, mx, my);
            if (lidx >= 0 && lidx < t->linkCount)
            {
                char href[MAX_URL]; s_copy(href, t->links[lidx].href, sizeof(href));
                if (!open_magnet(t, href)) content_navigate(t, href);
                paint_all(); return 0;
            }
        }
        paint_all(); return 0;
    }
    else if (msg == WM_RBUTTONDOWN)
    {
        int mx = (int)(lp & 0xFFFF), my = (int)((lp >> 16) & 0xFFFF);
        TAB_STATE* t = g_tabs[g_activeTab];
        if (page_on(t))
        {
            g_menuOpen = 0;
            ctx_open(t, mx, my); paint_all();
            return 0;
        }
        int lidx = find_link_at(t, mx, my);
        if (lidx >= 0 && lidx < t->linkCount)
        {
            char href[MAX_URL]; s_copy(href, t->links[lidx].href, sizeof(href));
            if (nav_allowed(t, href)) open_new_tab_ex(href, t->isPrivate);
            paint_all();
        }
        return 0;
    }
    else if (msg == WM_LBUTTONUP)
    {
        if (g_resizeDragging)
        {
            int mx = (int)(lp & 0xFFFF), my = (int)((lp >> 16) & 0xFFFF);
            g_resizeDragging = 0;
            g_isMaximized = 0;
            resize_browser_window(g_resizeBaseW + (mx - g_resizeStartX), g_resizeBaseH + (my - g_resizeStartY));
            paint_all();
            return 0;
        }
        g_scrollDragging = 0;
        if (g_pageDrag) { page_up(g_tabs[g_activeTab], (int)(lp & 0xFFFF), (int)((lp >> 16) & 0xFFFF), (GetKeyState(VK_CONTROL) & 0x8000) ? 1 : 0); paint_all(); }
        return 0;
    }
    else if (msg == WM_MOUSEMOVE)
    {
        int mx = (int)(lp & 0xFFFF), my = (int)((lp >> 16) & 0xFFFF);
        TAB_STATE* t = g_tabs[g_activeTab];
        g_mouseX = mx; g_mouseY = my;
        if (g_resizeDragging)
        {
            int dw = mx - g_resizeStartX, dh = my - g_resizeStartY;
            if (dw >= 24 || dw <= -24 || dh >= 20 || dh <= -20)
            {
                g_isMaximized = 0;
                resize_browser_window(g_resizeBaseW + dw, g_resizeBaseH + dh);
                g_resizeStartX = mx; g_resizeStartY = my;
                g_resizeBaseW = g_clientW + 4; g_resizeBaseH = g_clientH + 30;
                paint_all();
            }
            return 0;
        }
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
        if (page_on(t))
        {
            char href[MAX_URL]; int again;
            if (g_pageDrag) { if (page_move(t, mx, my)) paint_all(); return 0; }
            if (yt_player_move(t, mx, my)) return 0;
            if (g_ctxOpen || g_menuOpen) return 0;
            again = page_hover(t, mx, my);
            if (!page_on(t)) { paint_all(); return 0; }
            page_link_at(t, mx, my, href, sizeof(href));
            if (s_istarts(href, "jgyt:")) href[0] = '\0';
            if (strcmp(href, g_pageHover) != 0) { s_copy(g_pageHover, href, sizeof(g_pageHover)); again = 1; }
            if (again) paint_all();
            return 0;
        }
        g_pageHover[0] = '\0';
        int nh = find_link_at(t, mx, my);
        if (nh != g_hoverLinkIdx) { g_hoverLinkIdx = nh; paint_all(); }
        return 0;
    }
    else if (msg == WM_KEYDOWN)
    {
        int vk = (int)(wp & 0xFF);
        int ctrl = (GetKeyState(VK_CONTROL) & 0x8000) ? 1 : 0;
        int shift = (GetKeyState(0x10 /* VK_SHIFT */) & 0x8000) ? 1 : 0;
        TAB_STATE* t = g_tabs[g_activeTab];

        /* Korean / English toggle: VK_HANGUL (0x15) or Shift+Space */
        if (vk == 0x15 || (shift && vk == 0x20))
        {
            jg_ime_commit(&g_ime);
            int kr = JG_ImeToggle();
            snprintf(t->status, sizeof(t->status), "IME: %s (Shift+Space to switch)", kr ? "Korean (Hangul)" : "English");
            paint_all();
            return 0;
        }

        if (g_menuOpen && vk == VK_ESCAPE) { g_menuOpen = 0; paint_all(); return 0; }
        if (g_ctxOpen && vk == VK_ESCAPE) { g_ctxOpen = 0; paint_all(); return 0; }
        if (!ctrl && yt_player_key(t, vk)) { paint_all(); return 0; }
        if (page_on(t) && (g_focus == FOC_PAGE || g_focus == FOC_NONE))
        {
            if (page_key_script(t, vk, ctrl, shift)) { jg_ime_commit(&g_ime); paint_all(); return 0; }
            if (ctrl && page_ctrl(t, vk, &g_ime)) { paint_all(); return 0; }
            if (!ctrl && page_key(t, vk, shift, &g_ime)) { paint_all(); return 0; }
        }
        if (vk == 0x72 /* VK_F3 */ && g_findOpen) { find_update(shift ? -1 : 1); paint_all(); return 0; }

        if (ctrl)
        {
            if (vk == 'L') { jg_ime_commit(&g_ime); url_focus_begin(); paint_all(); return 0; }
            if (vk == 'S') { do_save_file(); return 0; }
            if (modern_ctrl_key(t, vk, shift)) { jg_ime_commit(&g_ime); paint_all(); return 0; }
            if (vk == 'T') { jg_ime_commit(&g_ime); open_new_tab("about:home"); paint_all(); return 0; }
            if (vk == 'W') { jg_ime_commit(&g_ime); close_tab(g_activeTab); paint_all(); return 0; }
            if (vk == 'F') { jg_ime_commit(&g_ime); g_findOpen = 1; g_focus = FOC_FIND; g_caretBlink = 1; paint_all(); return 0; }
            if (vk == 'J') { jg_ime_commit(&g_ime); t->jsConsoleOpen = !t->jsConsoleOpen; g_focus = t->jsConsoleOpen ? FOC_JS : FOC_NONE; g_caretBlink = 1; paint_all(); return 0; }
            if (vk == 'U') { t->viewSource = !t->viewSource; if (t->rawBody) parse_html_document(t, (const char*)t->rawBody, t->rawLen, 0, 0); paint_all(); return 0; }
            if (vk == 0xBB || vk == '+') { g_isMaximized = 0; resize_browser_window(g_clientW + 4 + 120, g_clientH + 30 + 80); paint_all(); return 0; }
            if (vk == 0xBD || vk == '-') { g_isMaximized = 0; resize_browser_window(g_clientW + 4 - 120, g_clientH + 30 - 80); paint_all(); return 0; }
            if (vk == 'A' && g_focus == FOC_URL) { jg_ime_commit(&g_ime); g_urlSelAll = 1; paint_all(); return 0; }
            if (vk == 'C' && g_focus == FOC_URL)
            {
                if (OpenClipboard(hwnd)) { EmptyClipboard(); SetClipboardData(CF_TEXT, (HANDLE)g_urlEdit); CloseClipboard(); s_copy(t->status, "Copied URL", sizeof(t->status)); paint_all(); }
                return 0;
            }
            if (vk == 'V' && g_focus == FOC_URL)
            {
                if (OpenClipboard(hwnd)) { const char* c = (const char*)GetClipboardData(CF_TEXT); if (c && c[0]) { jg_ime_commit(&g_ime); s_copy(g_urlEdit, c, sizeof(g_urlEdit)); g_urlEditLen = (int)strlen(g_urlEdit); g_urlSelAll = 0; g_urlTyped = 1; sug_update(); } CloseClipboard(); paint_all(); }
                return 0;
            }
        }
        if (vk == VK_F5)  { jg_ime_commit(&g_ime); tab_navigate(t, t->url, 0); paint_all(); return 0; }
        if (vk == VK_F11) { toggle_maximize_window(); paint_all(); return 0; }

        if (g_focus == FOC_URL)
        {
            if (vk == VK_RETURN) { jg_ime_commit(&g_ime); url_go(t, g_sugSel); paint_all(); return 0; }
            if (vk == VK_ESCAPE) { jg_ime_commit(&g_ime); g_focus = FOC_NONE; url_focus_end(); sync_url_bar_from_active(); paint_all(); return 0; }
            if (vk == VK_DELETE || (vk == VK_BACK && g_urlSelAll))
            {
                jg_ime_commit(&g_ime);
                g_urlEdit[0] = '\0'; g_urlEditLen = 0; g_urlSelAll = 0;
                sug_update(); paint_all(); return 0;
            }
            if (vk == VK_BACK && g_urlEditLen > 0)
            {
                jg_ime_backspace(&g_ime, g_urlEdit, MAX_URL, &g_urlEditLen);
                g_urlTyped = 1; sug_update(); paint_all(); return 0;
            }
            if (g_sugCount > 0 && (vk == VK_DOWN || vk == VK_UP))
            {
                if (vk == VK_DOWN) g_sugSel = (g_sugSel + 1 < g_sugCount) ? g_sugSel + 1 : -1;
                else g_sugSel = (g_sugSel >= 0) ? g_sugSel - 1 : g_sugCount - 1;
                paint_all(); return 0;
            }
            if (g_urlSelAll && (vk == JG_KEY_END || vk == 0x27)) { g_urlSelAll = 0; paint_all(); return 0; }
            return 0;
        }
        if (g_focus == FOC_FIND)
        {
            if (vk == VK_RETURN) { jg_ime_commit(&g_ime); find_update(1); paint_all(); return 0; }
            if (vk == VK_ESCAPE) { jg_ime_commit(&g_ime); g_findOpen = 0; g_focus = FOC_NONE; paint_all(); return 0; }
            if (vk == VK_BACK && g_findLen > 0) { jg_ime_backspace(&g_ime, g_findQuery, (int)sizeof(g_findQuery), &g_findLen); find_update(0); paint_all(); return 0; }
            return 0;
        }
        if (g_focus == FOC_JS)
        {
            if (vk == VK_RETURN) { jg_ime_commit(&g_ime); run_js_repl(t); paint_all(); return 0; }
            if (vk == VK_ESCAPE) { jg_ime_commit(&g_ime); g_focus = FOC_NONE; paint_all(); return 0; }
            if (vk == VK_BACK && g_jsEditLen > 0) { g_jsEdit[--g_jsEditLen] = '\0'; paint_all(); return 0; }
            return 0;
        }
        if (g_focus == FOC_FORM && g_activeFormIdx >= 0 && g_activeFormIdx < t->formCount)
        {
            DOC_FORM* fm = &t->forms[g_activeFormIdx];
            int fl = (int)strlen(fm->value);
            if (vk == VK_RETURN) { jg_ime_commit(&g_ime); submit_form_group(t, g_activeFormIdx); return 0; }
            if (vk == VK_ESCAPE) { jg_ime_commit(&g_ime); g_focus = FOC_NONE; g_activeFormIdx = -1; paint_all(); return 0; }
            if (vk == VK_BACK && fl > 0) { jg_ime_backspace(&g_ime, fm->value, (int)sizeof(fm->value), &fl); paint_all(); return 0; }
            return 0;
        }

        int viewH = g_rcView.bottom - g_rcView.top;
        if ((vk == VK_UP || vk == VK_DOWN) && yt_is_short(t) && t->scrollY == 0)
        {
            if (GetTickCount() - g_shTick > 300U) { sh_go(t, vk == VK_UP ? -1 : 1); paint_all(); }
        }
        else if (vk == VK_UP)   { t->scrollY -= 32; paint_all(); }
        else if (vk == VK_DOWN) { t->scrollY += 32; paint_all(); }
        else if (vk == 0x25 && t->video && wv_mode(t->video) != WV_MODE_NONE) { wv_seek_rel(t->video, -10000, GetTickCount()); paint_all(); }
        else if (vk == 0x27 && t->video && wv_mode(t->video) != WV_MODE_NONE) { wv_seek_rel(t->video, 10000, GetTickCount()); paint_all(); }
        else if (vk == VK_PRIOR || vk == JG_KEY_PAGEUP)   { t->scrollY -= (viewH - 40); paint_all(); }
        else if (vk == VK_NEXT  || vk == JG_KEY_PAGEDOWN) { t->scrollY += (viewH - 40); paint_all(); }
        else if (vk == JG_KEY_HOME)     { t->scrollY = 0; paint_all(); }
        else if (vk == JG_KEY_END)      { t->scrollY = t->docHeight; paint_all(); }
        else if (vk == 0x20 && t->video && wv_mode(t->video) != WV_MODE_NONE) { wv_toggle_play(t->video, GetTickCount()); paint_all(); }
        else if (vk == VK_BACK && t->histPos > 0) { tab_go_history(t, -1); paint_all(); }
        return 0;
    }
    else if (msg == WM_KEYUP)
    {
        TAB_STATE* t = g_tabs[g_activeTab];
        if (page_on(t) && (g_focus == FOC_PAGE || g_focus == FOC_NONE) && page_key_up(t, (int)(wp & 0xFF))) paint_all();
        return 0;
    }
    else if (msg == WM_CHAR)
    {
        int ch = (int)(wp & 0xFF);
        int ctrl = (GetKeyState(VK_CONTROL) & 0x8000) ? 1 : 0;
        if (ctrl || ch < 0x20 || ch >= 0x7F) return 0;
        int kr = JG_ImeIsKorean();

        if (g_focus == FOC_URL)
        {
            if (g_urlSelAll)
            {
                jg_ime_commit(&g_ime);
                g_urlEdit[0] = '\0'; g_urlEditLen = 0; g_urlSelAll = 0;
            }
            if (jg_ime_input_char(&g_ime, g_urlEdit, MAX_URL, &g_urlEditLen, ch, kr))
            {
                g_urlTyped = 1; sug_update(); paint_all();
            }
        }
        else if (g_focus == FOC_FIND)
        {
            if (jg_ime_input_char(&g_ime, g_findQuery, (int)sizeof(g_findQuery), &g_findLen, ch, kr)) { find_update(0); paint_all(); }
        }
        else if (g_focus == FOC_PAGE && page_on(g_tabs[g_activeTab])) { page_char(g_tabs[g_activeTab], ch, kr, &g_ime); paint_all(); }
        else if (g_focus == FOC_JS && g_jsEditLen < (int)sizeof(g_jsEdit) - 1)
        {
            g_jsEdit[g_jsEditLen++] = (char)ch; g_jsEdit[g_jsEditLen] = '\0'; paint_all();
        }
        else if (g_focus == FOC_FORM && g_activeFormIdx >= 0 && g_activeFormIdx < g_tabs[g_activeTab]->formCount)
        {
            TAB_STATE* ft = g_tabs[g_activeTab];
            DOC_FORM* fm = &ft->forms[g_activeFormIdx];
            int fl = (int)strlen(fm->value);
            if (jg_ime_input_char(&g_ime, fm->value, (int)sizeof(fm->value), &fl, ch, kr))
            {
                if (ft->js && fm->id[0]) js_dispatch_event(ft->js, fm->id, "input", 0, 0, ch);
                paint_all();
            }
        }
        return 0;
    }
    else if (msg == WM_DESTROY)
    {
        KillTimer(hwnd, 1);
        persist_now();
        if (g_storeDirty) store_save();
        par_cleanup_all();
        ka_close_all();
        img_cache_clear();
        if (g_auth) { auth_save_disk(); wa_destroy(g_auth); g_auth = 0; }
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
    tls_set_clock(browser_tls_clock);
    img_webp_decoder = img_webp;

    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = BrowserWndProc;
    wc.hbrBackground = CreateSolidBrush(RGB_W32(15, 23, 42));
    wc.lpszClassName = "JGMiniWebBrowserPro3";
    RegisterClassA(&wc);

    HWND hwnd = CreateWindowExA(0, "JGMiniWebBrowserPro3", "JG Mini Web Browser Pro v7",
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
