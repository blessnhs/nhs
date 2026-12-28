/*
 * explorer.c - JG OS 파일 탐색기 (PE32+)
 *
 * 화면
 *   - 뒤로/앞으로/위로, 클릭할 수 있는 경로, 현재 폴더 검색, 도구 모음, 상태 표시줄
 *   - 드라이브와 폴더 트리, 이름/종류/크기 정렬 목록, 마우스를 올린 항목 강조
 * 기능
 *   - 여러 항목 선택(Ctrl/Shift+클릭, Ctrl+A), 복사/이동/삭제/이름 변경/속성, 한글 이름 입력
 *
 * 파일 작업의 안전 규칙
 *   - 같은 드라이브 안의 이동과 이름 변경은 커널이 이름표만 옮긴다. 다른 드라이브로는
 *     [복사 -> 크기 확인 -> 원본 삭제]를 앱이 직접 한다. 확인에 실패하면 원본을 지우지 않는다.
 *   - 삭제는 휴지통으로 옮긴다. 휴지통은 드라이브마다 X:/.jgtrash/시각-번호/ 폴더이고, 그 안에
 *     지운 항목과 원래 위치를 적은 jgtrash.inf가 있다. Shift+Delete는 바로 지운다.
 *   - 폴더는 안의 항목을 먼저 지운 뒤에 지운다. 커널도 비어 있지 않은 폴더는 지우지 않는다.
 *   - 한 폴더에서 MAX_ENTRIES개까지 읽는다. 잘린 목록으로는 폴더를 복사하거나 이동하지 않는다.
 *   - 리눅스 드라이브(ext2/3/4)와 커널이 보호하는 드라이브는 읽기 전용이다.
 *   - 같은 이름은 덮어쓰지 않고 "이름 (2)"로 만든다.
 */
#include "utf8_euckr.h"

typedef unsigned char      BYTE;
typedef unsigned short     WORD;
typedef unsigned int       DWORD;
typedef unsigned int       UINT;
typedef unsigned long long QWORD;
typedef unsigned long long WPARAM;
typedef long long          LPARAM;
typedef long long          LRESULT;
#ifndef EXPLORER_HOST
typedef unsigned long long size_t;
#endif

typedef void* HWND;
typedef void* HDC;
typedef void* HINSTANCE;
typedef void* HICON;
typedef void* HCURSOR;
typedef void* HBRUSH;
typedef void* HMENU;
typedef void* HGDIOBJ;
typedef void* HBITMAP;

#ifndef DLLIMP
#define DLLIMP __declspec(dllimport)
#endif
#define RGB_W32(r,g,b) ((DWORD)((r) | ((g) << 8) | ((b) << 16)))

#define WM_CREATE            0x0001
#define WM_DESTROY           0x0002
#define WM_PAINT             0x000F
#define WM_KEYDOWN           0x0100
#define WM_CHAR              0x0102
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

#define VK_BACK              0x08
#define VK_RETURN            0x0D
#define VK_SHIFT             0x10
#define VK_CONTROL           0x11
#define VK_HANGUL            0x15
#define VK_ESCAPE            0x1B
#define VK_LEFT              0x25
#define VK_UP                0x26
#define VK_RIGHT             0x27
#define VK_DOWN              0x28
#define VK_DELETE            0x2E
#define VK_F2                0x71
#define VK_F5                0x74
#define JG_KEY_HOME          0x93    /* JG OS가 그대로 넘겨주는 키 코드 */
#define JG_KEY_PAGEUP        0x95
#define JG_KEY_END           0x99
#define JG_KEY_PAGEDOWN      0x9B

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
    char  letter;
    BYTE  isUsb;
    BYTE  readOnly;     /* 0이 아니면 커널이 쓰기를 거절한다 */
    BYTE  pad;
    char  fsName[16];
    char  busName[16];
    char  devName[24];
    QWORD sizeMB;
} JG_VOL_INFO;

typedef struct {
    char  name[128];
    DWORD isDir;
    DWORD pad;
    QWORD size;
} JG_DIR_ENTRY;

typedef struct { WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds; } SYSTEMTIME;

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
DLLIMP int     GetClientRect(HWND hwnd, RECT* rc);
DLLIMP int     SetWindowPos(HWND hwnd, HWND after, int x, int y, int cx, int cy, UINT flags);
DLLIMP int     GetSystemMetrics(int nIndex);
DLLIMP short   GetKeyState(int vk);
DLLIMP int     FillRect(HDC hdc, const RECT* rc, HBRUSH hbr);
DLLIMP void    PostQuitMessage(int code);
DLLIMP HDC     CreateCompatibleDC(HDC hdc);
DLLIMP HBITMAP CreateCompatibleBitmap(HDC hdc, int cx, int cy);
DLLIMP HGDIOBJ SelectObject(HDC hdc, HGDIOBJ obj);
DLLIMP int     DeleteObject(HGDIOBJ obj);
DLLIMP int     DeleteDC(HDC hdc);
DLLIMP int     BitBlt(HDC dst, int x, int y, int cx, int cy, HDC src, int x1, int y1, DWORD rop);
DLLIMP HBRUSH  CreateSolidBrush(DWORD color);
DLLIMP int     SetBkMode(HDC hdc, int mode);
DLLIMP DWORD   SetTextColor(HDC hdc, DWORD color);
DLLIMP int     TextOutA(HDC hdc, int x, int y, const char* str, int len);
DLLIMP DWORD   GetTickCount(void);
DLLIMP char*   GetCommandLineA(void);
#include "run_print.h"
DLLIMP void    GetLocalTime(SYSTEMTIME* st);
DLLIMP void*   CreateFileA(const char* name, DWORD access, DWORD share, void* sec, DWORD disp, DWORD flags, void* tmpl);
DLLIMP int     ReadFile(void* h, void* buf, DWORD len, DWORD* done, void* ov);
DLLIMP int     CloseHandle(void* h);
DLLIMP void    ExitProcess(UINT code);
DLLIMP int     JG_GetVolumes(JG_VOL_INFO* outBuf, int maxCount, int bRescan);
DLLIMP int     JG_ListDir(const char* path, JG_DIR_ENTRY* outBuf, int maxCount);
DLLIMP int     JG_FileOp(int op, const char* src, const char* dst);
DLLIMP int     JG_LaunchFile(const char* path, char* errBuf, int errCap);
DLLIMP int     JG_WriteNewFile(const char* path, const void* data, DWORD size);
DLLIMP int     JG_CreateNewDirectory(const char* path);
DLLIMP int     JG_ImeIsKorean(void);
DLLIMP int     JG_ImeToggle(void);

#ifndef EXPLORER_HOST
DLLIMP void*   calloc(size_t n, size_t sz);
DLLIMP void    free(void* p);
DLLIMP void*   memcpy(void* d, const void* s, size_t n);
DLLIMP void*   memset(void* d, int c, size_t n);
DLLIMP size_t  strlen(const char* s);
DLLIMP int     strcmp(const char* a, const char* b);
DLLIMP char*   strrchr(const char* s, int c);
DLLIMP int     snprintf(char* buf, size_t cap, const char* fmt, ...);
#endif

/* ============================================================================
 * 배치와 상태
 * ============================================================================ */
#define INIT_WIN_W     864
#define INIT_WIN_H     590
#define MIN_WIN_W      724
#define MIN_WIN_H      420
#define NAV_Y          6
#define TOOL_Y         38
#define BTN_H          26
#define PANE_TOP       70
#define HDR_H          24
#define LIST_TOP       (PANE_TOP + HDR_H)
#define ROW_H          22
#define STATUS_H       24
#define TREE_X         6
#define LEFT_W         240
#define SCROLL_W       12
#define SEARCH_W       200
#define MENU_W         188
#define MENU_ROW       24

#define MAX_VOLS       16
#define MAX_ENTRIES    4096         /* 한 폴더에서 다루는 항목 수 */
#define MAX_TREE_NODES 512
#define MAX_EXPANDED   128
#define MAX_TREE_DEPTH 10
#define MAX_TREE_WALK  16           /* 파일 작업이 내려가는 최대 깊이 (커널과 같음) */
#define MAX_PATH_LEN   256
#define MAX_NAME_LEN   120
#define MAX_HISTORY    32
#define MAX_CRUMBS     16
#define INPUT_CAP      240
#define TRASH_DIR      ".jgtrash"
#define TRASH_INFO     "jgtrash.inf"
#define TRASH_PATH     "휴지통/"    /* 드라이브가 아닌, 화면에만 있는 폴더 */
#define MAX_TRASH      1024

#define COL_BG         RGB_W32(15, 23, 42)
#define COL_PANE       RGB_W32(20, 30, 52)
#define COL_ALT        RGB_W32(24, 36, 61)
#define COL_HEAD       RGB_W32(30, 43, 70)
#define COL_LINE       RGB_W32(51, 71, 105)
#define COL_BTN        RGB_W32(36, 51, 82)
#define COL_BTN_HOT    RGB_W32(55, 78, 122)
#define COL_HOVER      RGB_W32(38, 56, 92)
#define COL_SEL        RGB_W32(37, 99, 235)
#define COL_CUR        RGB_W32(30, 64, 118)
#define COL_TEXT       RGB_W32(238, 244, 255)
#define COL_DIM        RGB_W32(148, 170, 204)
#define COL_OFF        RGB_W32(86, 104, 134)
#define COL_ACCENT     RGB_W32(96, 196, 255)
#define COL_FOLDER     RGB_W32(250, 204, 21)
#define COL_INPUT      RGB_W32(248, 250, 252)
#define COL_INK        RGB_W32(15, 23, 42)
#define COL_DANGER     RGB_W32(200, 45, 45)

enum { B_BACK, B_FWD, B_UP, B_RELOAD, B_NEWDIR, B_NEWFILE, B_CUT, B_COPY, B_PASTE,
       B_RENAME, B_DELETE, B_PROPS, B_PRINT, B_RESTORE, B_EMPTY, B_SMALL, B_BIG, B_MAX, B_COUNT };
enum { IN_NONE, IN_SEARCH, IN_PATH, IN_RENAME };
enum { DLG_NONE, DLG_DELETE, DLG_PROPS, DLG_EMPTY };
enum { SORT_NAME, SORT_TYPE, SORT_SIZE };
enum { HOT_NONE, HOT_BTN, HOT_ROW, HOT_TREE, HOT_CRUMB, HOT_HEAD, HOT_MENU, HOT_OK, HOT_CANCEL };

typedef struct { char box[48], from[MAX_PATH_LEN]; } TRASH_ITEM;     /* 보관 폴더와 원래 경로 */
typedef struct { int depth, isDrive, expanded; char path[MAX_PATH_LEN]; char label[128]; } TREE_NODE;
typedef struct { RECT rc; char path[MAX_PATH_LEN]; } CRUMB;
typedef struct { int files, dirs, cut, badName; QWORD bytes; } TREE_STAT;
typedef struct { RECT track, thumb; } SCROLLBAR;

typedef struct {
    HWND    hwnd;
    HDC     dc;
    HBITMAP bmp;
    int     w, h, isMax;

    JG_VOL_INFO vols[MAX_VOLS];
    int     volCount;

    char    path[MAX_PATH_LEN];             /* 항상 '/'로 끝난다 */
    JG_DIR_ENTRY entry[MAX_ENTRIES];
    int     count;
    BYTE    sel[MAX_ENTRIES];               /* entry 인덱스 기준 */
    int     view[MAX_ENTRIES], viewCount;   /* 검색과 정렬을 거친 entry 인덱스 */
    int     cur, anchor, scroll;            /* view 인덱스 */
    int     sortKey, sortDesc;

    char    history[MAX_HISTORY][MAX_PATH_LEN];
    int     histPos, histCount;

    char    expanded[MAX_EXPANDED][MAX_PATH_LEN];
    int     expandedCount;
    TREE_NODE tree[MAX_TREE_NODES];
    int     treeCount, treeScroll;

    CRUMB   crumb[MAX_CRUMBS];
    int     crumbCount;
    RECT    btn[B_COUNT], rcPath, rcSearch, rcHead[3], rcOk, rcCancel;
    SCROLLBAR treeBar, listBar;
    int     drag, dragOffset;               /* 1 = 트리, 2 = 목록 */

    int     input;                          /* 입력 중인 곳 */
    char    head[INPUT_CAP], tail[INPUT_CAP];   /* 커서 앞/뒤 글자 (EUC-KR) */
    int     headLen;
    JG_HANGUL_IME ime;
    char    filter[INPUT_CAP * 2];          /* 검색어 (UTF-8) */

    TRASH_ITEM trash[MAX_TRASH];            /* 휴지통을 볼 때 entry와 짝이 맞는다 */
    char    undo[32];                       /* 마지막 삭제의 보관 폴더 이름 앞부분 */

    char    clipDir[MAX_PATH_LEN];
    char    clipName[MAX_ENTRIES][128];
    int     clipCount, clipMove;

    int     menu, menuX, menuY;
    int     dialog;
    TREE_STAT dlgStat;
    int     dlgCount;
    char    dlgName[128];
    int     hotKind, hotIndex;

    DWORD   clickTick, launchTick;
    int     clickView;
    char    launchPath[MAX_PATH_LEN];
    char    status[320];
} APP;

static APP g;

/* ============================================================================
 * 문자열 (화면과 파일 이름은 UTF-8, 입력창 안에서만 EUC-KR)
 * ============================================================================ */
static char low(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static void s_copy(char* dst, const char* src, int cap)
{
    int i = 0;
    while (i < cap - 1 && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static int s_icmp(const char* a, const char* b)
{
    while (*a && low(*a) == low(*b)) { a++; b++; }
    return (int)(BYTE)low(*a) - (int)(BYTE)low(*b);
}

static int s_contains(const char* s, const char* part)
{
    for (; ; s++)
    {
        int i = 0;
        while (part[i] && low(s[i]) == low(part[i])) i++;
        if (!part[i]) return 1;
        if (!*s) return 0;
    }
}

/* path가 dir 자신이거나 그 아래인가 (둘 다 끝에 '/'가 있을 수 있다) */
static int is_inside(const char* dir, const char* path)
{
    int n = (int)strlen(dir);
    while (n > 0 && dir[n - 1] == '/') n--;
    for (int i = 0; i < n; i++) if (low(dir[i]) != low(path[i])) return 0;
    return path[n] == '\0' || path[n] == '/';
}

/* 길이가 넘치면 잘린 경로를 쓰지 않고 실패한다. 잘린 경로는 다른 파일을 가리킬 수 있다. */
static int join(char* out, const char* dir, const char* name)
{
    int a = (int)strlen(dir), b = (int)strlen(name);
    int slash = a > 0 && dir[a - 1] != '/';
    if (a + slash + b >= MAX_PATH_LEN - 2) return 0;
    memcpy(out, dir, (size_t)a);
    if (slash) out[a++] = '/';
    memcpy(out + a, name, (size_t)b + 1);
    return 1;
}

/* 한 글자의 바이트 수와 화면 폭. 커널 글꼴의 규칙과 같다. EUC-KR 두 바이트 한글도 처리한다. */
static int char_step(const char* s, int* width)
{
    BYTE c = (BYTE)s[0];
    *width = 8;
    if (c < 0x80 || !s[1]) return 1;
    if ((c & 0xF0) == 0xE0 && ((BYTE)s[1] & 0xC0) == 0x80 && ((BYTE)s[2] & 0xC0) == 0x80)
    {
        if (jg_ucs_to_euckr(((unsigned)(c & 15) << 12) | ((unsigned)(s[1] & 63) << 6) | (unsigned)(s[2] & 63))) *width = 16;
        return 3;
    }
    if (c >= 0xA4 && c <= 0xC8 && (BYTE)s[1] >= 0xA1) { *width = 16; return 2; }
    return (c & 0xE0) == 0xC0 ? 2 : 1;
}

static int text_width(const char* s)
{
    int total = 0, w;
    while (*s) { s += char_step(s, &w); total += w; }
    return total;
}

static void utf8_to_input(const char* src, char* dst, int cap)
{
    int n = 0, w;
    while (*src && n < cap - 2)
    {
        int step = char_step(src, &w);
        if (step == 1 && (BYTE)*src < 0x80) dst[n++] = *src;
        else if (step == 3 && w == 16)
        {
            unsigned short ek = jg_ucs_to_euckr(((unsigned)(src[0] & 15) << 12) |
                                                ((unsigned)(src[1] & 63) << 6) | (unsigned)(src[2] & 63));
            dst[n++] = (char)(ek >> 8); dst[n++] = (char)ek;
        }
        else dst[n++] = '?';            /* 입력할 수 없는 글자. '?'는 이름 검사에서 걸러진다. */
        src += step;
    }
    dst[n] = '\0';
}

static void input_to_utf8(char* dst, int cap)
{
    char all[INPUT_CAP * 2];
    int n = 0;
    s_copy(all, g.head, sizeof(all));
    s_copy(all + strlen(all), g.tail, INPUT_CAP);
    for (int i = 0; all[i] && n < cap - 4; )
    {
        BYTE c = (BYTE)all[i];
        if (c < 0x80 || !all[i + 1]) { dst[n++] = all[i++]; continue; }
        unsigned u = jg_euckr_to_ucs((unsigned short)(c << 8 | (BYTE)all[i + 1]));
        dst[n++] = (char)(0xE0 | u >> 12); dst[n++] = (char)(0x80 | (u >> 6 & 63)); dst[n++] = (char)(0x80 | (u & 63));
        i += 2;
    }
    dst[n] = '\0';
}

static void format_size(char* out, int cap, QWORD bytes)
{
    static const char* unit[4] = { "B", "KB", "MB", "GB" };
    int u = 0;
    QWORD tenth = bytes * 10;
    while (u < 3 && tenth >= 10240) { tenth /= 1024; u++; }
    if (!u || tenth >= 1000) snprintf(out, (size_t)cap, "%u %s", (unsigned)(tenth / 10), unit[u]);
    else snprintf(out, (size_t)cap, "%u.%u %s", (unsigned)(tenth / 10), (unsigned)(tenth % 10), unit[u]);
}

static void say(const char* s) { s_copy(g.status, s, sizeof(g.status)); }

/* ============================================================================
 * 파일 작업
 * ============================================================================ */
static JG_DIR_ENTRY* list_dir(const char* path, int* count)
{
    JG_DIR_ENTRY* e = (JG_DIR_ENTRY*)calloc(MAX_ENTRIES, sizeof(JG_DIR_ENTRY));
    *count = e ? JG_ListDir(path, e, MAX_ENTRIES) : -1;
    if (*count < 0 && e) { free(e); e = 0; }
    for (int i = 0; i < *count; i++)            /* 자신과 상위 폴더는 어떤 작업에도 넘기지 않는다 */
        if (strcmp(e[i].name, ".") == 0 || strcmp(e[i].name, "..") == 0 ||
            (strlen(path) <= 3 && s_icmp(e[i].name, TRASH_DIR) == 0)) e[i--] = e[--*count];
    return e;
}

static int find_name(const JG_DIR_ENTRY* e, int count, const char* name)
{
    for (int i = 0; i < count; i++) if (s_icmp(e[i].name, name) == 0) return i;
    return -1;
}

/* 커널은 127바이트가 넘는 이름을 줄여서 보여 주므로 어느 파일인지 확신할 수 없다. */
static int exact_name(const char* name)
{
    return name[0] && strlen(name) < 126;
}

/* 다른 컴퓨터의 공유 폴더. 휴지통을 두지 않는다. */
static int is_network(const char* path)
{
    for (int i = 0; i < g.volCount; i++)
        if (low(g.vols[i].letter) == low(path[0])) return strcmp(g.vols[i].busName, "Network") == 0;
    return 0;
}

/* 리눅스 파일 시스템, 쉬고 있는 Windows의 디스크, 보호하는 내장 디스크 */
static int is_readonly(const char* path)
{
    for (int i = 0; i < g.volCount; i++)
        if (low(g.vols[i].letter) == low(path[0]))
            return g.vols[i].readOnly != 0;
    return 0;
}

static const char* check_name(const char* dir, const char* name)
{
    int n = (int)strlen(name);
    if (is_readonly(dir)) return "이 드라이브는 읽기 전용입니다. 이유는 구조 도구에 있습니다.";
    if (!n) return "이름을 입력하세요.";
    if (n > MAX_NAME_LEN) return "이름이 너무 깁니다.";
    if (name[n - 1] == '.' || name[n - 1] == ' ' || name[0] == ' ') return "이름의 처음이나 끝에 공백, 끝에 점을 쓸 수 없습니다.";
    for (int i = 0; i < n; i++)
    {
        for (const char* bad = "\\/:*?\"<>|"; *bad; bad++)
            if (name[i] == *bad) return "이름에 \\ / : * ? \" < > | 는 쓸 수 없습니다.";
    }
    return 0;
}

static void stat_tree(const char* path, int depth, TREE_STAT* st)
{
    int n;
    JG_DIR_ENTRY* e = list_dir(path, &n);
    if (!e || depth > MAX_TREE_WALK) { st->cut = 1; free(e); return; }
    if (n >= MAX_ENTRIES) st->cut = 1;
    for (int i = 0; i < n; i++)
    {
        char child[MAX_PATH_LEN];
        if (!exact_name(e[i].name)) st->badName = 1;
        if (!e[i].isDir) { st->files++; st->bytes += e[i].size; continue; }
        st->dirs++;
        if (join(child, path, e[i].name)) stat_tree(child, depth + 1, st); else st->cut = 1;
    }
    free(e);
}

static void stat_item(const char* path, const JG_DIR_ENTRY* e, TREE_STAT* st)
{
    if (!exact_name(e->name)) st->badName = 1;
    if (!e->isDir) { st->files++; st->bytes += e->size; return; }
    st->dirs++;
    stat_tree(path, 1, st);
}

/* 폴더 안을 모두 비운 뒤에만 폴더를 지운다. 하나라도 실패하면 멈춘다. */
static int delete_item(const char* path, int isDir, int depth)
{
    if (!isDir) return JG_FileOp(2, path, 0);
    if (depth > MAX_TREE_WALK) return 0;
    for (int pass = 0; pass < 64; pass++)       /* 한 번에 MAX_ENTRIES개까지 읽히므로 빌 때까지 반복한다 */
    {
        int n, ok = 1;
        JG_DIR_ENTRY* e = list_dir(path, &n);
        if (!e) return 0;
        for (int i = 0; ok && i < n; i++)
        {
            char child[MAX_PATH_LEN];
            ok = exact_name(e[i].name) && join(child, path, e[i].name) &&
                 delete_item(child, (int)e[i].isDir, depth + 1);
        }
        free(e);
        if (!ok) return 0;
        if (n == 0) return JG_FileOp(2, path, 0);
    }
    return 0;
}

/* 복사한 항목이 모두 같은 크기로 생겼는지 목록을 다시 읽어 확인한다. */
static int verify_copy(const char* dstDir, const char* dstName, const JG_DIR_ENTRY* src, int count)
{
    int n, ok = 1;
    JG_DIR_ENTRY* d = list_dir(dstDir, &n);
    if (!d) return 0;
    for (int i = 0; ok && i < count; i++)
    {
        int k = find_name(d, n, dstName ? dstName : src[i].name);
        ok = k >= 0 && d[k].isDir == src[i].isDir && (src[i].isDir || d[k].size == src[i].size);
    }
    free(d);
    return ok;
}

static int copy_dir(const char* src, const char* dst, int depth)
{
    int n, ok = 1;
    if (depth > MAX_TREE_WALK || !JG_CreateNewDirectory(dst)) return 0;
    JG_DIR_ENTRY* e = list_dir(src, &n);
    if (!e) return 0;
    if (n >= MAX_ENTRIES) ok = 0;
    for (int i = 0; ok && i < n; i++)
    {
        char a[MAX_PATH_LEN], b[MAX_PATH_LEN];
        ok = exact_name(e[i].name) && join(a, src, e[i].name) && join(b, dst, e[i].name) &&
             (e[i].isDir ? copy_dir(a, b, depth + 1) : JG_FileOp(0, a, b));
    }
    if (ok) ok = verify_copy(dst, 0, e, n);
    free(e);
    return ok;
}

/* 0 = 성공, 아니면 이유. dstDir/dstName이 비어 있는 이름인 것은 호출한 쪽이 확인한다. */
static const char* transfer(const char* src, const JG_DIR_ENTRY* e, const char* dstDir, const char* dstName, int move)
{
    char dst[MAX_PATH_LEN];
    TREE_STAT st;
    memset(&st, 0, sizeof(st));
    if (!join(dst, dstDir, dstName)) return "경로가 너무 깁니다.";
    if (e->isDir && is_inside(src, dst)) return "폴더를 자기 안으로 옮기거나 복사할 수 없습니다.";
    if (move && low(src[0]) == low(dst[0]) && JG_FileOp(4, src, dst)) return 0;     /* 이름표만 옮긴다 */
    stat_item(src, e, &st);
    if (st.badName) return "너무 긴 이름이 있습니다.";
    if (st.cut) return "항목이 4096개 이상이거나 너무 깊은 폴더입니다.";
    if (!(e->isDir ? copy_dir(src, dst, 1) : JG_FileOp(0, src, dst)) || !verify_copy(dstDir, dstName, e, 1))
    {
        if (!e->isDir) JG_FileOp(2, dst, 0);    /* 방금 만든 불완전한 사본. 폴더는 남겨 둔다. */
        return move ? "복사가 완전하지 않아 원본을 그대로 두었습니다." : "복사가 완전하지 않습니다. 공간과 쓰기 가능 여부를 확인하세요.";
    }
    if (move && !delete_item(src, (int)e->isDir, 1)) return "복사는 끝났지만 원본을 모두 지우지 못했습니다.";
    return 0;
}

/* name이 이미 있으면 "이름 (2).확장자"처럼 비어 있는 이름을 만든다. */
static int free_name(const JG_DIR_ENTRY* e, int count, const char* name, int isDir, char* out)
{
    const char* dot = isDir ? 0 : strrchr(name, '.');
    int stem = dot && dot != name ? (int)(dot - name) : (int)strlen(name);
    s_copy(out, name, 128);
    for (int i = 2; find_name(e, count, out) >= 0; i++)
    {
        char num[16];
        snprintf(num, sizeof(num), " (%d)", i);
        if (i > 200 || strlen(name) + strlen(num) > MAX_NAME_LEN) return 0;
        memcpy(out, name, (size_t)stem);
        s_copy(out + stem, num, 16);
        s_copy(out + strlen(out), name + stem, 128 - (int)strlen(out));
    }
    return 1;
}

/* ============================================================================
 * 휴지통
 * ============================================================================ */
static int in_trash(void) { return strcmp(g.path, TRASH_PATH) == 0; }

/* 화면에 보이는 i번째 항목이 실제로 있는 경로 */
static int item_path(char* out, int i)
{
    return join(out, in_trash() ? g.trash[i].box : g.path, g.entry[i].name);
}

static int read_text(const char* path, char* out, int cap)
{
    DWORD n = 0;
    void* h = CreateFileA(path, 0x80000000U, 1, 0, 3, 0, 0);
    out[0] = '\0';
    if (h == (void*)-1 || !h) return 0;
    if (!ReadFile(h, out, (DWORD)cap - 1, &n, 0)) n = 0;
    CloseHandle(h);
    out[n] = '\0';
    for (int i = 0; out[i]; i++) if (out[i] == '\r' || out[i] == '\n') out[i] = '\0';
    return out[0] != 0;
}

/* 비어 버린 보관 폴더를 치운다. 안에 항목이 남아 있으면 커널이 폴더를 지우지 않는다. */
static void drop_box(const char* box)
{
    char info[MAX_PATH_LEN];
    int n;
    JG_DIR_ENTRY* e = list_dir(box, &n);
    int left = 0;
    for (int i = 0; i < n; i++) if (s_icmp(e[i].name, TRASH_INFO) != 0) left++;
    if (!e || left) { free(e); return; }
    free(e);
    if (join(info, box, TRASH_INFO)) JG_FileOp(2, info, 0);
    JG_FileOp(2, box, 0);
}

/* 모든 드라이브의 휴지통을 읽는다. out이 0이면 개수만 센다. */
static int list_trash(JG_DIR_ENTRY* out, TRASH_ITEM* item)
{
    int count = 0;
    for (int v = 0; v < g.volCount; v++)
    {
        char root[16];
        int n;
        snprintf(root, sizeof(root), "%c:/" TRASH_DIR, g.vols[v].letter);
        if (is_readonly(root) || is_network(root)) continue;
        JG_DIR_ENTRY* box = list_dir(root, &n);
        for (int i = 0; i < n && count < MAX_TRASH; i++)
        {
            char path[MAX_PATH_LEN], info[MAX_PATH_LEN];
            int k, files;
            if (!box[i].isDir || strlen(box[i].name) > 30 || !join(path, root, box[i].name)) continue;
            if (!out) { count++; continue; }
            JG_DIR_ENTRY* e = list_dir(path, &files);
            for (k = 0; k < files; k++) if (s_icmp(e[k].name, TRASH_INFO) != 0) break;
            if (e && k < files)
            {
                out[count] = e[k];
                s_copy(item[count].box, path, sizeof(item[count].box));
                if (!join(info, path, TRASH_INFO) || !read_text(info, item[count].from, MAX_PATH_LEN)) item[count].from[0] = '\0';
                count++;
            }
            free(e);
            if (e && k == files) drop_box(path);    /* 중간에 꺼져서 빈 폴더만 남은 것 */
        }
        free(box);
    }
    return count;
}

/* 한 항목을 휴지통으로 옮긴다. 0 = 성공, 아니면 이유. stamp는 한 번에 지운 것들이 함께 쓴다. */
static const char* to_trash(const char* path, const JG_DIR_ENTRY* e, const char* stamp, int number)
{
    char root[16], box[64], info[MAX_PATH_LEN];
    snprintf(root, sizeof(root), "%c:/" TRASH_DIR, path[0]);
    snprintf(box, sizeof(box), "%s/%s-%d", root, stamp, number);
    JG_CreateNewDirectory(root);                    /* 이미 있으면 실패하지만 괜찮다 */
    if (!JG_CreateNewDirectory(box)) return "휴지통 폴더를 만들지 못했습니다.";
    const char* why = 0;
    if (!join(info, box, TRASH_INFO) || !JG_WriteNewFile(info, path, (DWORD)strlen(path))) why = "휴지통에 쓰지 못했습니다.";
    if (!why) why = transfer(path, e, box, e->name, 1);
    if (why) drop_box(box);
    return why;
}

/* 원래 폴더로 돌려놓는다. 폴더가 없어졌으면 다시 만들고, 같은 이름이 있으면 "이름 (2)"가 된다. */
static const char* restore(int i, char* where)
{
    char dir[MAX_PATH_LEN], src[MAX_PATH_LEN], name[128];
    const JG_DIR_ENTRY e = g.entry[i];
    int n, end;
    s_copy(dir, g.trash[i].from, sizeof(dir));
    if (dir[0] && dir[1] == ':') dir[0] = g.trash[i].box[0];        /* 드라이브 글자는 바뀔 수 있다 */
    else snprintf(dir, sizeof(dir), "%c:/x", g.trash[i].box[0]);
    for (end = (int)strlen(dir); end > 0 && dir[end - 1] != '/'; end--) { }
    dir[end] = '\0';
    for (int k = 3; dir[k]; k++)
        if (dir[k] == '/') { dir[k] = '\0'; JG_CreateNewDirectory(dir); dir[k] = '/'; }
    JG_DIR_ENTRY* d = list_dir(dir, &n);
    if (!d) return "원래 폴더를 열 수 없습니다.";
    int ok = free_name(d, n, e.name, (int)e.isDir, name) && join(src, g.trash[i].box, e.name);
    free(d);
    if (!ok) return "비어 있는 이름이 없습니다.";
    const char* why = transfer(src, &e, dir, name, 1);
    if (!why) { drop_box(g.trash[i].box); s_copy(where, dir, MAX_PATH_LEN); }
    return why;
}

/* ============================================================================
 * 목록, 트리, 이동
 * ============================================================================ */
static int pane_bottom(void) { return g.h - STATUS_H - 4; }
static int rows_visible(void) { int n = (pane_bottom() - LIST_TOP) / ROW_H; return n > 0 ? n : 1; }

static int clamp(int v, int max) { if (v > max) v = max; return v < 0 ? 0 : v; }

static void clamp_scroll(void)
{
    g.treeScroll = clamp(g.treeScroll, g.treeCount - rows_visible());
    g.scroll = clamp(g.scroll, g.viewCount - rows_visible());
}

static void show_cur(void)
{
    if (g.cur < g.scroll) g.scroll = g.cur;
    if (g.cur >= g.scroll + rows_visible()) g.scroll = g.cur - rows_visible() + 1;
    clamp_scroll();
}

static const char* extension(const char* name)
{
    const char* dot = strrchr(name, '.');
    return dot && dot != name ? dot : "";
}

enum { T_DIR, T_APP, T_DRIVER, T_VIDEO, T_IMAGE, T_AUDIO, T_WEB, T_TEXT, T_ZIP, T_PDF, T_DOC, T_SHEET, T_CODE, T_FILE };
static const struct { const char* label; DWORD color; const char* ext; } kType[] = {
    { "폴더",       COL_FOLDER,               "" },
    { "프로그램",   RGB_W32(96, 165, 250),    ".exe " },
    { "드라이버",   RGB_W32(148, 163, 184),   ".sys .inf .dll " },
    { "동영상",     RGB_W32(244, 114, 182),   ".mp4 .mkv .avi .flv .mov .m4v " },
    { "이미지",     RGB_W32(74, 222, 128),    ".jpg .jpeg .png .bmp .gif " },
    { "소리",       RGB_W32(192, 132, 252),   ".wav .mp3 .flac .ogg " },
    { "웹 문서",    RGB_W32(251, 146, 60),    ".html .htm " },
    { "텍스트",     RGB_W32(203, 213, 225),   ".txt .log .cfg .ini .md .csv .json " },
    { "압축 파일",  RGB_W32(234, 179, 8),     ".zip " },
    { "PDF 문서",   RGB_W32(248, 113, 113),   ".pdf " },
    { "문서",       RGB_W32(59, 130, 246),    ".docx .doc " },
    { "시트",       RGB_W32(34, 197, 94),     ".xlsx .xls " },
    { "소스 코드",  RGB_W32(45, 212, 191),    ".c .h .cpp .py .js .css .asm .s " },
    { "파일",       RGB_W32(100, 116, 139),   "" }
};

static int type_of(const JG_DIR_ENTRY* e)
{
    char key[12];
    if (e->isDir) return T_DIR;
    int n = (int)strlen(extension(e->name));
    if (n < 2 || n > 9) return T_FILE;
    s_copy(key, extension(e->name), sizeof(key));
    key[n] = ' '; key[n + 1] = '\0';
    for (int t = T_APP; t < T_FILE; t++) if (s_contains(kType[t].ext, key)) return t;
    return T_FILE;
}

static int before(const JG_DIR_ENTRY* a, const JG_DIR_ENTRY* b)     /* a가 앞이면 음수 */
{
    int c = 0;
    if (a->isDir != b->isDir) return a->isDir ? -1 : 1;             /* 폴더는 항상 위 */
    if (g.sortKey == SORT_TYPE) c = type_of(a) - type_of(b);
    if (g.sortKey == SORT_TYPE && !c) c = s_icmp(extension(a->name), extension(b->name));
    if (g.sortKey == SORT_SIZE) c = a->size < b->size ? -1 : a->size > b->size;
    if (!c) c = s_icmp(a->name, b->name);
    return g.sortDesc ? -c : c;
}

/* 검색어와 정렬 기준으로 보이는 순서를 다시 만든다. keep은 계속 가리킬 entry 인덱스(-1 = 없음). */
static void build_view(int keep)
{
    g.viewCount = 0;
    for (int i = 0; i < g.count; i++)
    {
        if (!s_contains(g.entry[i].name, g.filter)) { g.sel[i] = 0; continue; }
        int at = g.viewCount++;
        while (at > 0 && before(&g.entry[i], &g.entry[g.view[at - 1]]) < 0) { g.view[at] = g.view[at - 1]; at--; }
        g.view[at] = i;
    }
    g.cur = 0;
    for (int v = 0; v < g.viewCount; v++) if (g.view[v] == keep) g.cur = v;
    g.anchor = g.cur;
    show_cur();
}

static void select_only(int v)
{
    memset(g.sel, 0, sizeof(g.sel));
    if (v >= 0 && v < g.viewCount) { g.sel[g.view[v]] = 1; g.cur = g.anchor = v; show_cur(); }
}

static int selected_count(QWORD* bytes)
{
    int n = 0;
    *bytes = 0;
    for (int i = 0; i < g.count; i++) if (g.sel[i]) { n++; *bytes += g.entry[i].isDir ? 0 : g.entry[i].size; }
    return n;
}

static int is_expanded(const char* path)
{
    for (int i = 0; i < g.expandedCount; i++) if (s_icmp(g.expanded[i], path) == 0) return 1;
    return 0;
}

static void set_expanded(const char* path, int on)
{
    for (int i = 0; i < g.expandedCount; i++)
        if (s_icmp(g.expanded[i], path) == 0)
        {
            if (!on) s_copy(g.expanded[i], g.expanded[--g.expandedCount], MAX_PATH_LEN);
            return;
        }
    if (on && g.expandedCount < MAX_EXPANDED) s_copy(g.expanded[g.expandedCount++], path, MAX_PATH_LEN);
}

static void add_tree(const char* dir, int depth)
{
    int n;
    if (depth > MAX_TREE_DEPTH) return;
    JG_DIR_ENTRY* e = list_dir(dir, &n);
    if (!e) return;
    int dirs = 0;
    for (int i = 0; i < n; i++) if (e[i].isDir) e[dirs++] = e[i];
    n = dirs;
    for (int i = 1; i < n; i++)                 /* 이름순 삽입 정렬 */
    {
        JG_DIR_ENTRY item = e[i];
        int at = i;
        while (at > 0 && s_icmp(e[at - 1].name, item.name) > 0) { e[at] = e[at - 1]; at--; }
        e[at] = item;
    }
    for (int i = 0; i < n && g.treeCount < MAX_TREE_NODES; i++)
    {
        TREE_NODE* t = &g.tree[g.treeCount];
        if (!join(t->path, dir, e[i].name)) continue;
        s_copy(t->path + strlen(t->path), "/", 2);
        s_copy(t->label, e[i].name, sizeof(t->label));
        t->depth = depth; t->isDrive = 0;
        t->expanded = is_expanded(t->path);
        g.treeCount++;
        if (t->expanded) add_tree(t->path, depth + 1);
    }
    free(e);
}

static void build_tree(void)
{
    g.treeCount = 0;
    for (int v = 0; v < g.volCount && g.treeCount < MAX_TREE_NODES; v++)
    {
        TREE_NODE* t = &g.tree[g.treeCount++];
        const JG_VOL_INFO* vol = &g.vols[v];
        char size[24];
        format_size(size, sizeof(size), vol->sizeMB * 1024 * 1024);
        snprintf(t->path, sizeof(t->path), "%c:/", vol->letter);
        if (is_network(t->path)) snprintf(t->label, sizeof(t->label), "%c: %s (공유)", vol->letter, vol->devName);
        else snprintf(t->label, sizeof(t->label), "%c: %s%s  %s", vol->letter, vol->readOnly ? "읽기전용 " : "", vol->isUsb ? "USB" : vol->fsName, size);
        t->depth = 0; t->isDrive = 1;
        t->expanded = is_expanded(t->path);
        if (t->expanded) add_tree(t->path, 1);
    }
    if (g.treeCount < MAX_TREE_NODES)
    {
        TREE_NODE* t = &g.tree[g.treeCount++];
        int n = list_trash(0, 0);
        s_copy(t->path, TRASH_PATH, sizeof(t->path));
        if (n) snprintf(t->label, sizeof(t->label), "휴지통 (%d)", n); else s_copy(t->label, "휴지통", sizeof(t->label));
        t->depth = 0; t->isDrive = 2; t->expanded = 0;
    }
    clamp_scroll();
}

static void show_in_tree(void)
{
    for (int i = 0; i < g.treeCount; i++)
        if (s_icmp(g.tree[i].path, g.path) == 0)
        {
            if (i < g.treeScroll) g.treeScroll = i;
            if (i >= g.treeScroll + rows_visible()) g.treeScroll = i - rows_visible() + 1;
        }
    clamp_scroll();
}

static void end_input(void)
{
    g.input = IN_NONE;
    g.head[0] = g.tail[0] = '\0';
    g.headLen = 0;
    jg_ime_commit(&g.ime);
}

/* 현재 폴더를 다시 읽는다. name이 있으면 그 항목을 고른다. */
static int reload(const char* name)
{
    int n;
    if (in_trash())
    {
        memset(g.sel, 0, sizeof(g.sel));
        g.count = list_trash(g.entry, g.trash);
        build_view(-1);
        return 1;
    }
    JG_DIR_ENTRY* e = list_dir(g.path, &n);
    memset(g.sel, 0, sizeof(g.sel));
    g.count = 0;
    if (!e) { build_view(-1); snprintf(g.status, sizeof(g.status), "읽지 못했습니다: %s", g.path); return 0; }
    memcpy(g.entry, e, sizeof(JG_DIR_ENTRY) * (size_t)n);
    free(e);
    g.count = n;
    int at = name ? find_name(g.entry, n, name) : -1;
    build_view(at);
    if (at >= 0 && g.viewCount && g.view[g.cur] == at) g.sel[at] = 1;   /* 검색에 가려진 항목은 고르지 않는다 */
    return 1;
}

static int go(const char* path, int remember)
{
    char next[MAX_PATH_LEN], old[MAX_PATH_LEN];
    int n, trash = strcmp(path, TRASH_PATH) == 0;
    s_copy(next, path, sizeof(next) - 1);
    n = (int)strlen(next);
    if (!trash)
    {
    for (int i = 0; i < n; i++) if (next[i] == '\\') next[i] = '/';
    if (n < 2 || next[1] != ':') { say("경로는 C:/폴더 처럼 입력하세요."); return 0; }
    if (next[n - 1] != '/') { next[n] = '/'; next[n + 1] = '\0'; }
    if (next[0] >= 'a' && next[0] <= 'z') next[0] = (char)(next[0] - 32);

    JG_DIR_ENTRY* probe = list_dir(next, &n);
    if (!probe) { snprintf(g.status, sizeof(g.status), "열 수 없는 폴더입니다: %s", next); return 0; }
    free(probe);
    }

    end_input();
    g.filter[0] = '\0';
    s_copy(old, g.path, sizeof(old));
    s_copy(g.path, next, sizeof(g.path));
    g.scroll = 0;
    /* 위로 갔다면 방금 있던 폴더를 가리킨다 */
    char from[128] = "";
    if (is_inside(next, old) && strlen(old) > strlen(next))
    {
        s_copy(from, old + strlen(next), sizeof(from));
        for (int i = 0; from[i]; i++) if (from[i] == '/') from[i] = '\0';
    }
    reload(from[0] ? from : 0);
    if (g.count >= MAX_ENTRIES) say("항목이 많아 처음 4096개만 보입니다.");
    else if (trash) say(g.count ? "원래 자리로 돌리려면 고르고 [복원]을 누르세요." : "휴지통이 비어 있습니다.");
    else g.status[0] = '\0';

    if (remember && s_icmp(old, next) != 0)
    {
        if (g.histCount && g.histPos + 1 < MAX_HISTORY) g.histPos++;
        else if (g.histCount)
            for (int i = 1; i < MAX_HISTORY; i++) s_copy(g.history[i - 1], g.history[i], MAX_PATH_LEN);
        s_copy(g.history[g.histPos], next, MAX_PATH_LEN);
        g.histCount = g.histPos + 1;
    }

    /* 트리에서 상위 폴더를 모두 펼친다 */
    for (int i = 0; !trash && next[i + 1]; i++)
        if (next[i] == '/')
        {
            char up[MAX_PATH_LEN];
            s_copy(up, next, i + 2);
            set_expanded(up, 1);
        }
    build_tree();
    show_in_tree();
    return 1;
}

static void go_history(int step)
{
    int to = g.histPos + step;
    if (to < 0 || to >= g.histCount) return;
    if (go(g.history[to], 0)) g.histPos = to;
}

static void go_up(void)
{
    char up[MAX_PATH_LEN];
    int n = (int)strlen(g.path) - 1;
    if (n <= 2 || in_trash()) return;
    s_copy(up, g.path, sizeof(up));
    while (n > 0 && up[n - 1] != '/') n--;
    up[n] = '\0';
    go(up, 1);
}

static void refresh_volumes(int rescan)
{
    g.volCount = JG_GetVolumes(g.vols, MAX_VOLS, rescan);
    if (g.volCount <= 0) { g.volCount = g.treeCount = g.count = g.viewCount = 0; say("저장 장치를 찾지 못했습니다."); return; }
    if (in_trash()) { reload(0); build_tree(); return; }
    int pick = -1;
    for (int i = 0; i < g.volCount; i++) if (low(g.vols[i].letter) == low(g.path[0])) pick = i;
    if (pick >= 0 && reload(0)) { build_tree(); g.status[0] = '\0'; return; }
    char root[4] = "C:/";
    pick = 0;
    for (int i = g.volCount - 1; i >= 0; i--) if (g.vols[i].isUsb) pick = i;   /* USB가 있으면 먼저 연다 */
    root[0] = g.vols[pick].letter;
    set_expanded(root, 1);
    go(root, 1);
}

/* ============================================================================
 * 명령
 * ============================================================================ */
static void compose(void);

static void redraw(void)
{
    compose();
    InvalidateRect(g.hwnd, 0, 0);
    UpdateWindow(g.hwnd);
}

static int button_on(int id)
{
    QWORD bytes;
    int n = selected_count(&bytes), readonly = is_readonly(g.path);
    if (in_trash())
        switch (id)
        {
            case B_PRINT: case B_UP: case B_NEWDIR: case B_NEWFILE: case B_CUT: case B_COPY: case B_PASTE: case B_RENAME: return 0;
            case B_EMPTY: return g.count > 0;
            case B_RESTORE: return n > 0;
        }
    switch (id)
    {
        case B_BACK:  return g.histPos > 0;
        case B_FWD:   return g.histPos + 1 < g.histCount;
        case B_UP:    return strlen(g.path) > 3;
        case B_NEWDIR: case B_NEWFILE: return g.path[0] && !readonly && g.count < MAX_ENTRIES - 1;
        case B_PASTE: return g.clipCount > 0 && !readonly && g.count < MAX_ENTRIES - 1;
        case B_RENAME: return n == 1 && !readonly && g.count < MAX_ENTRIES;
        case B_CUT: case B_DELETE: return n > 0 && !readonly;
        case B_RESTORE: case B_EMPTY: return 0;
        case B_PRINT: return n == 1 && g.cur < g.viewCount && !g.entry[g.view[g.cur]].isDir;
        case B_COPY: case B_PROPS: return n > 0;
        default: return 1;
    }
}

static void begin_input(int kind, const char* head, const char* tail)
{
    end_input();
    g.input = kind;
    utf8_to_input(head, g.head, INPUT_CAP);
    utf8_to_input(tail, g.tail, INPUT_CAP);
    g.headLen = (int)strlen(g.head);
}

static void begin_rename(void)
{
    char stem[128];
    if (!button_on(B_RENAME)) return;
    for (int v = 0; v < g.viewCount; v++) if (g.sel[g.view[v]]) g.cur = g.anchor = v;
    show_cur();
    const JG_DIR_ENTRY* e = &g.entry[g.view[g.cur]];
    if (!exact_name(e->name)) { say("읽을 수 없는 글자가 든 이름은 바꿀 수 없습니다."); return; }
    const char* ext = e->isDir ? "" : extension(e->name);
    s_copy(stem, e->name, (int)(strlen(e->name) - strlen(ext)) + 1);
    begin_input(IN_RENAME, stem, ext);          /* 커서는 확장자 앞에 둔다 */
    say("새 이름을 입력하고 Enter. 취소는 Esc.");
}

static void finish_rename(void)
{
    char name[INPUT_CAP * 2], src[MAX_PATH_LEN], old[128];
    JG_DIR_ENTRY e = g.entry[g.view[g.cur]];
    input_to_utf8(name, sizeof(name));
    s_copy(old, e.name, sizeof(old));
    if (strcmp(name, old) == 0) { end_input(); g.status[0] = '\0'; return; }
    const char* why = check_name(g.path, name);
    if (!why && s_icmp(name, old) != 0 && find_name(g.entry, g.count, name) >= 0) why = "같은 이름이 이미 있습니다.";
    if (why) { say(why); return; }              /* 입력을 그대로 두고 고치게 한다 */
    if (!join(src, g.path, old)) { say("경로가 너무 깁니다."); return; }
    end_input();
    say("이름을 바꾸는 중...");
    redraw();
    if (s_icmp(name, old) == 0)                 /* 대소문자만 바뀌면 복사로는 할 수 없다 */
    {
        char dst[MAX_PATH_LEN];
        why = join(dst, g.path, name) && JG_FileOp(4, src, dst) ? 0 : "바꾸지 못했습니다.";
    }
    else why = transfer(src, &e, g.path, name, 1);
    reload(why ? old : name);
    build_tree();
    if (why) snprintf(g.status, sizeof(g.status), "이름 변경 실패: %s", why);
    else snprintf(g.status, sizeof(g.status), "이름을 바꿨습니다: %s", name);
}

static void make_new(int isDir)
{
    char name[128], path[MAX_PATH_LEN];
    if (!button_on(B_NEWDIR)) return;
    const char* base = isDir ? "새 폴더" : "새 파일.txt";
    if (!free_name(g.entry, g.count, base, isDir, name) || !join(path, g.path, name)) { say("만들 수 있는 이름이 없습니다."); return; }
    if (!(isDir ? JG_CreateNewDirectory(path) : JG_WriteNewFile(path, "\r\n", 2)))
    {
        say("만들지 못했습니다. 쓰기가 막힌 드라이브인지 확인하세요.");
        return;
    }
    end_input();
    g.filter[0] = '\0';
    reload(name);
    if (isDir) build_tree();
    begin_rename();
}

static void open_cur(void)
{
    char full[MAX_PATH_LEN], err[128] = "";
    if (g.cur >= g.viewCount) return;
    if (in_trash()) { snprintf(g.status, sizeof(g.status), "원래 위치: %s", g.trash[g.view[g.cur]].from); return; }
    const JG_DIR_ENTRY* e = &g.entry[g.view[g.cur]];
    if (!join(full, g.path, e->name)) { say("경로가 너무 깁니다."); return; }
    if (e->isDir) { go(full, 1); return; }
    DWORD now = GetTickCount();
    if (s_icmp(g.launchPath, full) == 0 && now - g.launchTick < 3500U) { say("이미 실행하고 있습니다. 잠시만 기다리세요."); return; }
    s_copy(g.launchPath, full, sizeof(g.launchPath));
    g.launchTick = now;
    if (JG_LaunchFile(full, err, sizeof(err))) snprintf(g.status, sizeof(g.status), "실행: %s", e->name);
    else snprintf(g.status, sizeof(g.status), "열지 못했습니다: %s %s", e->name, err);
}

static void put_clip(int move)
{
    QWORD bytes;
    if (!selected_count(&bytes)) return;
    g.clipCount = 0;
    g.clipMove = move;
    s_copy(g.clipDir, g.path, sizeof(g.clipDir));
    for (int v = 0; v < g.viewCount; v++)
        if (g.sel[g.view[v]]) s_copy(g.clipName[g.clipCount++], g.entry[g.view[v]].name, 128);
    snprintf(g.status, sizeof(g.status), "%d개 항목을 %s. 옮길 폴더에서 Ctrl+V를 누르세요.", g.clipCount, move ? "잘라냈습니다" : "복사했습니다");
}

static void paste(void)
{
    const char* why = 0;
    int done = 0, total = g.clipCount, srcCount;
    char last[128] = "";
    if (!button_on(B_PASTE)) return;
    if (g.clipMove && s_icmp(g.clipDir, g.path) == 0) { say("이미 이 폴더에 있습니다."); return; }
    JG_DIR_ENTRY* src = list_dir(g.clipDir, &srcCount);
    if (!src) { say("원본 폴더를 읽지 못했습니다."); return; }
    for (int i = 0; i < total && !why; i++)
    {
        char from[MAX_PATH_LEN], name[128];
        int at = find_name(src, srcCount, g.clipName[i]);
        snprintf(g.status, sizeof(g.status), "%s 중 (%d/%d): %s", g.clipMove ? "이동" : "복사", i + 1, total, g.clipName[i]);
        redraw();
        if (at < 0) why = "원본이 없어졌습니다.";
        else if (!join(from, g.clipDir, src[at].name)) why = "경로가 너무 깁니다.";
        else if (!free_name(g.entry, g.count, src[at].name, (int)src[at].isDir, name)) why = "비어 있는 이름이 없습니다.";
        else if (g.count >= MAX_ENTRIES - 1) why = "이 폴더에는 더 넣을 수 없습니다 (4096개 제한).";
        else why = transfer(from, &src[at], g.path, name, g.clipMove);
        if (!why) { done++; s_copy(last, name, sizeof(last)); }
        reload(last[0] ? last : 0);
    }
    free(src);
    if (g.clipMove) g.clipCount = 0;            /* 일부만 옮겼어도 남은 것은 다시 고르게 한다 */
    build_tree();
    if (why) snprintf(g.status, sizeof(g.status), "%d/%d개 완료 후 멈춤: %s", done, total, why);
    else snprintf(g.status, sizeof(g.status), "%d개 항목을 붙여넣었습니다.", done);
}

static void open_dialog(int kind)
{
    QWORD bytes;
    int n = selected_count(&bytes), all = kind == DLG_EMPTY;
    if (all) n = g.count;
    if (!n) return;
    end_input();
    memset(&g.dlgStat, 0, sizeof(g.dlgStat));
    say("항목을 확인하는 중...");
    redraw();
    for (int i = 0; i < g.count; i++)
    {
        char full[MAX_PATH_LEN];
        if (!g.sel[i] && !all) continue;
        s_copy(g.dlgName, g.entry[i].name, sizeof(g.dlgName));
        if (item_path(full, i)) stat_item(full, &g.entry[i], &g.dlgStat); else g.dlgStat.cut = 1;
    }
    g.status[0] = '\0';
    g.dlgCount = n;
    g.dialog = kind;
}

/* 고른 항목을 휴지통으로. 되돌릴 수 있으므로 묻지 않는다. */
static void trash_selected(void)
{
    SYSTEMTIME t;
    QWORD bytes;
    char stamp[32];
    const char* why = 0;
    int done = 0, total = selected_count(&bytes);
    GetLocalTime(&t);
    snprintf(stamp, sizeof(stamp), "%c%04d%02d%02d%02d%02d%02d%03d", g.path[0], t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    for (int i = 0; i < g.count && !why; i++)
    {
        char full[MAX_PATH_LEN];
        if (!g.sel[i]) continue;
        snprintf(g.status, sizeof(g.status), "휴지통으로 옮기는 중 (%d/%d): %s", done + 1, total, g.entry[i].name);
        redraw();
        if (!exact_name(g.entry[i].name)) why = "읽을 수 없는 글자가 든 이름입니다.";
        else if (!join(full, g.path, g.entry[i].name)) why = "경로가 너무 깁니다.";
        else why = to_trash(full, &g.entry[i], stamp, done + 1);
        if (!why) done++;
    }
    if (done) s_copy(g.undo, stamp, sizeof(g.undo));
    reload(0);
    build_tree();
    if (why) snprintf(g.status, sizeof(g.status), "%d/%d개를 옮기고 멈춤: %s 바로 지우기는 Shift+Delete.", done, total, why);
    else snprintf(g.status, sizeof(g.status), "%d개 항목을 휴지통으로 옮겼습니다. 되돌리기는 Ctrl+Z.", done);
}

/* 휴지통에서 고른 항목을, 또는 prefix로 시작하는 보관 폴더를 모두 복원한다. */
static void restore_items(const char* prefix)
{
    const char* why = 0;
    int done = 0;
    char where[MAX_PATH_LEN] = "";
    for (int i = 0; i < g.count && !why; i++)
    {
        if (prefix)
        {
            const char* name = strrchr(g.trash[i].box, '/') + 1;
            int k = 0;
            while (prefix[k] && prefix[k] == name[k]) k++;
            if (prefix[k] || name[k] != '-') continue;
        }
        else if (!g.sel[i]) continue;
        snprintf(g.status, sizeof(g.status), "복원하는 중: %s", g.entry[i].name);
        if (!prefix) redraw();
        why = restore(i, where);
        if (!why) done++;
    }
    if (!prefix) { reload(0); build_tree(); }
    if (why) snprintf(g.status, sizeof(g.status), "%d개를 복원하고 멈춤: %s", done, why);
    else if (!done) say("되돌릴 삭제가 없습니다.");
    else snprintf(g.status, sizeof(g.status), "%d개 항목을 복원했습니다: %s", done, where);
}

static void undo_delete(void)
{
    char keep[MAX_PATH_LEN], result[320];
    if (!g.undo[0]) { say("되돌릴 삭제가 없습니다."); return; }
    s_copy(keep, g.path, sizeof(keep));
    s_copy(g.path, TRASH_PATH, sizeof(g.path));
    reload(0);
    restore_items(g.undo);
    g.undo[0] = '\0';
    s_copy(result, g.status, sizeof(result));
    s_copy(g.path, keep, sizeof(g.path));
    reload(0);
    build_tree();
    say(result);
}

static void delete_selected(void)
{
    int done = 0, total = g.dlgCount, fail = 0, all = g.dialog == DLG_EMPTY;
    g.dialog = DLG_NONE;
    for (int i = 0; i < g.count && !fail; i++)
    {
        char full[MAX_PATH_LEN];
        if (!g.sel[i] && !all) continue;
        snprintf(g.status, sizeof(g.status), "삭제 중 (%d/%d): %s", done + 1, total, g.entry[i].name);
        redraw();
        if (exact_name(g.entry[i].name) && item_path(full, i) && delete_item(full, (int)g.entry[i].isDir, 1))
        {
            done++;
            if (in_trash()) drop_box(g.trash[i].box);
        }
        else fail = 1;
    }
    reload(0);
    build_tree();
    if (fail) snprintf(g.status, sizeof(g.status), "%d/%d개를 지우고 멈췄습니다. 쓰기 가능 여부와 이름을 확인하세요.", done, total);
    else snprintf(g.status, sizeof(g.status), "%d개 항목을 삭제했습니다.", done);
}

static void sort_by(int key)
{
    if (g.sortKey == key) g.sortDesc = !g.sortDesc; else { g.sortKey = key; g.sortDesc = 0; }
    build_view(g.viewCount ? g.view[g.cur] : -1);
}

static void select_all(void)
{
    for (int v = 0; v < g.viewCount; v++) g.sel[g.view[v]] = 1;
}

static void press(int id)
{
    if (!button_on(id)) return;
    if (id != B_PROPS && id != B_DELETE && g.input == IN_RENAME) end_input();
    switch (id)
    {
        case B_BACK:    go_history(-1); break;
        case B_FWD:     go_history(1); break;
        case B_UP:      go_up(); break;
        case B_RELOAD:  refresh_volumes(1); break;
        case B_NEWDIR:  make_new(1); break;
        case B_NEWFILE: make_new(0); break;
        case B_CUT:     put_clip(1); break;
        case B_COPY:    put_clip(0); break;
        case B_PASTE:   paste(); break;
        case B_RENAME:  begin_rename(); break;
        case B_DELETE:
            /* 휴지통 안, 공유 폴더에서나 Shift를 누른 채로는 바로 지운다. 먼저 묻는다. */
            if (in_trash() || is_network(g.path) || GetKeyState(VK_SHIFT) || (strlen(g.path) > 12 && s_contains(g.path, ":/" TRASH_DIR "/"))) open_dialog(DLG_DELETE);
            else { end_input(); trash_selected(); }
            break;
        case B_PRINT:
        {
            char full[MAX_PATH_LEN];
            if (join(full, g.path, g.entry[g.view[g.cur]].name)) say(run_print(full) ? "인쇄 앱을 열었습니다." : "인쇄 앱을 열지 못했습니다.");
            break;
        }
        case B_RESTORE: restore_items(0); break;
        case B_EMPTY:   open_dialog(DLG_EMPTY); break;
        case B_PROPS:   open_dialog(DLG_PROPS); break;
    }
}

/* ============================================================================
 * 그리기
 * ============================================================================ */
static int pt_in(const RECT* r, int x, int y) { return x >= r->left && x < r->right && y >= r->top && y < r->bottom; }
static void set_rc(RECT* r, int l, int t, int ri, int b) { r->left = l; r->top = t; r->right = ri; r->bottom = b; }

static void box(int l, int t, int r, int b, DWORD color)
{
    if (r <= l || b <= t) return;
    RECT rc = { l, t, r, b };
    HBRUSH br = CreateSolidBrush(color);
    FillRect(g.dc, &rc, br);
    DeleteObject(br);
}

static void frame(int l, int t, int r, int b, DWORD color)
{
    box(l, t, r, t + 1, color); box(l, b - 1, r, b, color);
    box(l, t, l + 1, b, color); box(r - 1, t, r, b, color);
}

/* max 픽셀을 넘으면 글자를 쪼개지 않고 ".."로 줄인다. 그린 폭을 돌려준다. */
static int text(int x, int y, const char* s, int max, DWORD color)
{
    int n = 0, w = 0, cw, full = text_width(s), room = full <= max ? max : max - 16;
    if (room <= 0) return 0;
    while (s[n])
    {
        int step = char_step(s + n, &cw);
        if (w + cw > room) break;
        n += step; w += cw;
    }
    SetBkMode(g.dc, TRANSPARENT);
    SetTextColor(g.dc, color);
    if (n) TextOutA(g.dc, x, y, s, n);
    if (full > max) { TextOutA(g.dc, x + w, y, "..", 2); w += 16; }
    return w;
}

static void text_mid(const RECT* r, const char* s, DWORD color)
{
    int w = text_width(s), room = r->right - r->left - 4;
    if (w > room) w = room;
    text((r->left + r->right - w) / 2, (r->top + r->bottom - 16) / 2, s, room, color);
}

/* dir: 0 왼쪽, 1 오른쪽, 2 위, 3 아래 */
static void arrow(int cx, int cy, int dir, int size, DWORD color)
{
    for (int i = 0; i < size; i++)
    {
        int d = dir == 0 || dir == 2 ? i - size / 2 : size / 2 - i;
        if (dir < 2) box(cx + d, cy - i, cx + d + 1, cy + i + 1, color);
        else box(cx - i, cy + d, cx + i + 1, cy + d + 1, color);
    }
}

static void draw_icon(int x, int y, int type)       /* 16 x 16 */
{
    DWORD c = kType[type].color;
    if (type == T_DIR)
    {
        box(x, y + 2, x + 7, y + 5, RGB_W32(217, 160, 10));
        box(x, y + 4, x + 16, y + 14, RGB_W32(217, 160, 10));
        box(x, y + 6, x + 16, y + 14, c);
        return;
    }
    if (type == T_APP)
    {
        box(x, y + 1, x + 16, y + 15, RGB_W32(226, 232, 240));
        box(x, y + 1, x + 16, y + 5, c);
        box(x + 3, y + 8, x + 8, y + 12, c);
        return;
    }
    box(x + 2, y, x + 14, y + 16, RGB_W32(226, 232, 240));
    box(x + 10, y, x + 14, y + 4, RGB_W32(148, 163, 184));
    box(x + 2, y + 9, x + 14, y + 14, c);
    box(x + 4, y + 4, x + 9, y + 5, RGB_W32(148, 163, 184));
    box(x + 4, y + 6, x + 12, y + 7, RGB_W32(148, 163, 184));
}

static void draw_button(int id, const char* label)
{
    const RECT* r = &g.btn[id];
    int on = button_on(id), hot = on && g.hotKind == HOT_BTN && g.hotIndex == id;
    DWORD ink = on ? COL_TEXT : COL_OFF;
    box(r->left, r->top, r->right, r->bottom, hot ? COL_BTN_HOT : COL_BTN);
    if (id == B_DELETE && on) ink = RGB_W32(252, 165, 165);
    if (id <= B_UP) arrow((r->left + r->right) / 2, (r->top + r->bottom) / 2, id, 6, ink);
    else if (label) text_mid(r, label, ink);
}

static void draw_scrollbar(SCROLLBAR* s, int x, int total, int pos, int active)
{
    int top = LIST_TOP, bottom = pane_bottom() - 1, vis = rows_visible(), span = bottom - top;
    set_rc(&s->track, x, top, x + SCROLL_W, bottom);
    set_rc(&s->thumb, 0, 0, 0, 0);
    box(x, top, x + SCROLL_W, bottom, COL_BG);
    if (total <= vis) return;
    int h = span * vis / total;
    if (h < 28) h = 28;
    int y = top + (span - h) * pos / (total - vis);
    set_rc(&s->thumb, x + 2, y, x + SCROLL_W - 2, y + h);
    box(x + 2, y, x + SCROLL_W - 2, y + h, active ? COL_ACCENT : RGB_W32(74, 100, 146));
}

static void draw_input(int l, int t, int r, int b)
{
    char head[INPUT_CAP];
    int skip = 0, w, max = r - l - 12;
    box(l, t, r, b, COL_INPUT);
    frame(l, t, r, b, COL_SEL);
    s_copy(head, g.head, sizeof(head));
    while (text_width(head + skip) > max) skip += char_step(head + skip, &w);   /* 커서가 항상 보이게 */
    int x = l + 5 + text(l + 5, (t + b - 16) / 2, head + skip, max + 16, COL_INK);
    if (r - x - 10 > 16) text(x + 2, (t + b - 16) / 2, g.tail, r - x - 8, COL_INK);
    box(x, t + 3, x + 2, b - 3, COL_SEL);
}

static void draw_nav(void)
{
    const int trash = in_trash();
    const struct { int id, w; const char* label; } tool[] = {
        { trash ? B_RESTORE : B_NEWDIR, 64, trash ? "복원" : "새 폴더" }, { trash ? B_EMPTY : B_NEWFILE, 64, trash ? "비우기" : "새 파일" }, { B_CUT, 72, "잘라내기" }, { B_COPY, 44, "복사" },
        { B_PASTE, 72, "붙여넣기" }, { B_RENAME, 80, "이름 변경" }, { B_DELETE, 44, "삭제" }, { B_PROPS, 44, "속성" }
    };
    int x = 6;
    for (int i = B_BACK; i <= B_UP; i++, x += 32) { set_rc(&g.btn[i], x, NAV_Y, x + 28, NAV_Y + BTN_H); draw_button(i, 0); }
    set_rc(&g.btn[B_RELOAD], x, NAV_Y, x + 68, NAV_Y + BTN_H);
    draw_button(B_RELOAD, "새로고침");
    x += 74;

    /* 경로: 조각을 누르면 그 폴더로 가고, 빈 곳을 누르면 직접 입력한다 */
    set_rc(&g.rcSearch, g.w - 6 - SEARCH_W, NAV_Y, g.w - 6, NAV_Y + BTN_H);
    set_rc(&g.rcPath, x, NAV_Y, g.rcSearch.left - 6, NAV_Y + BTN_H);
    g.crumbCount = 0;
    if (g.input == IN_PATH) draw_input(g.rcPath.left, g.rcPath.top, g.rcPath.right, g.rcPath.bottom);
    else
    {
        char part[MAX_CRUMBS][128];
        int n = 0, start = 0, first = 0, room = g.rcPath.right - g.rcPath.left - 40, used = 0;
        box(g.rcPath.left, g.rcPath.top, g.rcPath.right, g.rcPath.bottom, COL_PANE);
        frame(g.rcPath.left, g.rcPath.top, g.rcPath.right, g.rcPath.bottom, COL_LINE);
        for (int i = 0; g.path[i]; i++)
        {
            if (g.path[i] != '/') continue;
            if (n == MAX_CRUMBS)                    /* 너무 깊으면 앞쪽 조각을 버린다 */
            {
                for (int k = 1; k < n; k++) { s_copy(part[k - 1], part[k], 128); g.crumb[k - 1] = g.crumb[k]; }
                n--;
            }
            s_copy(part[n], g.path + start, i - start + 1 < 128 ? i - start + 1 : 128);
            s_copy(g.crumb[n].path, g.path, i + 2);
            set_rc(&g.crumb[n].rc, 0, 0, 0, 0);
            n++;
            start = i + 1;
        }
        g.crumbCount = n;
        for (int i = n - 1; i >= 0; i--)
        {
            int w = text_width(part[i]);
            used += (w > 200 ? 200 : w) + 24;
            if (used > room && i < n - 1) { first = i + 1; break; }
        }
        int cx = g.rcPath.left + 6;
        if (first) cx += text(cx, NAV_Y + 5, "..", 16, COL_DIM) + 4;
        for (int i = first; i < n; i++)
        {
            int w = text_width(part[i]), hot = g.hotKind == HOT_CRUMB && g.hotIndex == i;
            if (w > 200) w = 200;
            set_rc(&g.crumb[i].rc, cx, NAV_Y + 2, cx + w + 8, NAV_Y + BTN_H - 2);
            if (hot) box(cx, NAV_Y + 2, cx + w + 8, NAV_Y + BTN_H - 2, COL_BTN_HOT);
            text(cx + 4, NAV_Y + 5, part[i], w, i == n - 1 ? COL_TEXT : COL_ACCENT);
            cx += w + 8;
            if (i < n - 1) { arrow(cx + 7, NAV_Y + BTN_H / 2, 1, 4, COL_DIM); cx += 14; }
        }
    }

    if (g.input == IN_SEARCH) draw_input(g.rcSearch.left, g.rcSearch.top, g.rcSearch.right, g.rcSearch.bottom);
    else
    {
        box(g.rcSearch.left, g.rcSearch.top, g.rcSearch.right, g.rcSearch.bottom, COL_PANE);
        frame(g.rcSearch.left, g.rcSearch.top, g.rcSearch.right, g.rcSearch.bottom, g.filter[0] ? COL_ACCENT : COL_LINE);
        text(g.rcSearch.left + 8, NAV_Y + 5, g.filter[0] ? g.filter : "이 폴더에서 검색", SEARCH_W - 34, g.filter[0] ? COL_TEXT : COL_OFF);
    }
    if (g.filter[0]) text(g.rcSearch.right - 16, NAV_Y + 5, "x", 8, g.input == IN_SEARCH ? COL_INK : COL_DIM);

    x = 6;
    for (int i = B_NEWDIR; i <= B_EMPTY; i++) set_rc(&g.btn[i], 0, 0, 0, 0);
    for (int i = 0; i < 8; i++)
    {
        set_rc(&g.btn[tool[i].id], x, TOOL_Y, x + tool[i].w, TOOL_Y + BTN_H);
        draw_button(tool[i].id, tool[i].label);
        x += tool[i].w + 4;
        if (i == 1 || i == 4) x += 8;
    }
    set_rc(&g.btn[B_MAX],   g.w - 50,  TOOL_Y, g.w - 6,  TOOL_Y + BTN_H); draw_button(B_MAX, g.isMax ? "복원" : "최대");
    set_rc(&g.btn[B_BIG],   g.w - 78,  TOOL_Y, g.w - 54, TOOL_Y + BTN_H); draw_button(B_BIG, "+");
    set_rc(&g.btn[B_SMALL], g.w - 106, TOOL_Y, g.w - 82, TOOL_Y + BTN_H); draw_button(B_SMALL, "-");
}

static void draw_tree(void)
{
    int right = LEFT_W - SCROLL_W - 1, bottom = pane_bottom();
    box(TREE_X, PANE_TOP, LEFT_W, bottom, COL_PANE);
    box(TREE_X, PANE_TOP, LEFT_W, LIST_TOP, COL_HEAD);
    text(TREE_X + 8, PANE_TOP + 4, "드라이브와 폴더", 200, COL_DIM);
    for (int r = 0; r < rows_visible() && g.treeScroll + r < g.treeCount; r++)
    {
        int i = g.treeScroll + r, y = LIST_TOP + r * ROW_H;
        const TREE_NODE* t = &g.tree[i];
        int cur = s_icmp(t->path, g.path) == 0, x = TREE_X + 6 + (t->depth > 8 ? 8 : t->depth) * 14;
        if (cur) box(TREE_X, y, right, y + ROW_H, COL_CUR);
        else if (g.hotKind == HOT_TREE && g.hotIndex == i) box(TREE_X, y, right, y + ROW_H, COL_HOVER);
        if (t->isDrive != 2) arrow(x + 4, y + ROW_H / 2, t->expanded ? 3 : 1, 4, COL_DIM);
        if (t->isDrive == 2)
        {
            box(x + 14, y + 5, x + 27, y + 7, RGB_W32(148, 163, 184));
            box(x + 18, y + 3, x + 23, y + 5, RGB_W32(148, 163, 184));
            box(x + 15, y + 8, x + 26, y + 19, RGB_W32(100, 140, 190));
            for (int k = 17; k < 26; k += 3) box(x + k, y + 10, x + k + 1, y + 17, COL_PANE);
        }
        else if (t->isDrive)
        {
            box(x + 13, y + 7, x + 28, y + 16, RGB_W32(148, 163, 184));
            box(x + 24, y + 12, x + 27, y + 14, RGB_W32(74, 222, 128));
        }
        else draw_icon(x + 12, y + 3, T_DIR);
        text(x + 33, y + 3, t->label, right - x - 36, cur ? COL_TEXT : t->isDrive ? COL_ACCENT : COL_TEXT);
    }
    draw_scrollbar(&g.treeBar, right, g.treeCount, g.treeScroll, g.drag == 1);
    frame(TREE_X, PANE_TOP, LEFT_W, bottom, COL_LINE);
}

static void draw_list(void)
{
    static const char* head[3] = { "이름", "종류", "크기" };
    int left = LEFT_W + 6, end = g.w - 6, right = end - SCROLL_W - 1, bottom = pane_bottom();
    const int trash = in_trash();
    int typeX = right - (trash ? 370 : 190), sizeX = right - 90;
    int col[4] = { left, typeX, sizeX, right };
    box(left, PANE_TOP, end, bottom, COL_PANE);
    box(left, PANE_TOP, end, LIST_TOP, COL_HEAD);
    for (int i = 0; i < 3; i++)
    {
        set_rc(&g.rcHead[i], col[i], PANE_TOP, col[i + 1], LIST_TOP);
        if (g.hotKind == HOT_HEAD && g.hotIndex == i) box(col[i], PANE_TOP, col[i + 1], LIST_TOP, COL_BTN_HOT);
        text(col[i] + 8, PANE_TOP + 4, trash && i == 1 ? "원래 위치" : head[i], 72, g.sortKey == i ? COL_TEXT : COL_DIM);
        if (g.sortKey == i) arrow(col[i] + (trash && i == 1 ? 88 : 50), PANE_TOP + HDR_H / 2, g.sortDesc ? 3 : 2, 4, COL_ACCENT);
        if (i) box(col[i], PANE_TOP + 4, col[i] + 1, LIST_TOP - 4, COL_LINE);
    }
    if (!g.viewCount)
    {
        RECT r = { left, LIST_TOP + 30, right, LIST_TOP + 60 };
        text_mid(&r, !g.volCount ? "저장 장치가 없습니다" : g.filter[0] ? "검색 결과가 없습니다" : trash ? "휴지통이 비어 있습니다" : "빈 폴더입니다", COL_DIM);
    }
    for (int r = 0; r < rows_visible() && g.scroll + r < g.viewCount; r++)
    {
        int v = g.scroll + r, i = g.view[v], y = LIST_TOP + r * ROW_H, sel = g.sel[i];
        const JG_DIR_ENTRY* e = &g.entry[i];
        int type = type_of(e);
        int cut = g.clipMove && g.clipCount && s_icmp(g.clipDir, g.path) == 0;
        for (int k = 0; cut && k <= g.clipCount; k++)
        {
            if (k == g.clipCount) cut = 0;
            else if (strcmp(g.clipName[k], e->name) == 0) break;
        }
        box(left, y, right, y + ROW_H, sel ? COL_SEL : g.hotKind == HOT_ROW && g.hotIndex == v ? COL_HOVER : r & 1 ? COL_ALT : COL_PANE);
        if (v == g.cur && !sel) frame(left, y, right, y + ROW_H, COL_LINE);
        draw_icon(left + 8, y + 3, type);
        if (g.input == IN_RENAME && v == g.cur) draw_input(left + 28, y, typeX - 4, y + ROW_H);
        else text(left + 31, y + 3, e->name, typeX - left - 40, cut ? COL_OFF : sel ? COL_TEXT : e->isDir ? COL_ACCENT : COL_TEXT);
        text(typeX + 8, y + 3, trash ? g.trash[i].from : kType[type].label, sizeX - typeX - 20, sel ? COL_TEXT : COL_DIM);
        if (!e->isDir)
        {
            char size[24];
            format_size(size, sizeof(size), e->size);
            text(right - 10 - text_width(size), y + 3, size, 80, sel ? COL_TEXT : COL_DIM);
        }
    }
    draw_scrollbar(&g.listBar, right, g.viewCount, g.scroll, g.drag == 2);
    frame(left, PANE_TOP, end, bottom, COL_LINE);
}

static void draw_status(void)
{
    char info[96], size[24];
    QWORD bytes;
    int n = selected_count(&bytes), top = g.h - STATUS_H;
    box(0, top, g.w, g.h, COL_HEAD);
    format_size(size, sizeof(size), bytes);
    if (n) snprintf(info, sizeof(info), "%d개 중 %d개 선택  %s", g.viewCount, n, size);
    else snprintf(info, sizeof(info), "%d개 항목%s", g.viewCount, g.count >= MAX_ENTRIES ? " (4096개까지 표시)" : "");
    int w = text_width(info);
    text(g.w - 10 - w, top + 4, info, w, COL_DIM);
    if (g.input) { text(g.w - 56 - w, top + 4, JG_ImeIsKorean() ? "한글" : "영문", 32, COL_ACCENT); w += 46; }
    text(10, top + 4, g.status, g.w - w - 36, COL_TEXT);
}

typedef struct { int id; const char* label; const char* key; } MENU_ITEM;
static const MENU_ITEM kFileMenu[] = {
    { -1, "열기", "Enter" }, { B_CUT, "잘라내기", "Ctrl+X" }, { B_COPY, "복사", "Ctrl+C" }, { B_PASTE, "붙여넣기", "Ctrl+V" },
    { B_RENAME, "이름 변경", "F2" }, { B_DELETE, "삭제", "Del" }, { B_NEWDIR, "새 폴더", "" }, { B_NEWFILE, "새 파일", "" },
    { B_PRINT, "인쇄", "" }, { B_PROPS, "속성", "" }
};
static const MENU_ITEM kTrashMenu[] = {
    { B_RESTORE, "복원", "Enter" }, { B_DELETE, "완전히 삭제", "Del" }, { B_PROPS, "속성", "" }, { B_EMPTY, "휴지통 비우기", "" }
};
#define kMenu      (in_trash() ? kTrashMenu : kFileMenu)
#define MENU_COUNT (in_trash() ? 4 : 10)

static int menu_on(int i)
{
    QWORD bytes;
    return kMenu[i].id < 0 ? selected_count(&bytes) == 1 : button_on(kMenu[i].id);
}

static void draw_menu(void)
{
    int h = MENU_COUNT * MENU_ROW + 8;
    g.menuX = clamp(g.menuX, g.w - MENU_W - 4);
    g.menuY = clamp(g.menuY, g.h - h - 4);
    box(g.menuX + 4, g.menuY + 4, g.menuX + MENU_W + 4, g.menuY + h + 4, RGB_W32(6, 10, 20));
    box(g.menuX, g.menuY, g.menuX + MENU_W, g.menuY + h, COL_HEAD);
    frame(g.menuX, g.menuY, g.menuX + MENU_W, g.menuY + h, COL_LINE);
    for (int i = 0; i < MENU_COUNT; i++)
    {
        int y = g.menuY + 4 + i * MENU_ROW, on = menu_on(i);
        if (on && g.hotKind == HOT_MENU && g.hotIndex == i) box(g.menuX + 2, y, g.menuX + MENU_W - 2, y + MENU_ROW, COL_SEL);
        text(g.menuX + 14, y + 4, kMenu[i].label, 110, on ? COL_TEXT : COL_OFF);
        text(g.menuX + MENU_W - 12 - text_width(kMenu[i].key), y + 4, kMenu[i].key, 60, on ? COL_DIM : COL_OFF);
    }
}

static void draw_dialog(void)
{
    char line[200], size[24];
    int w = 460, h = 190, x = (g.w - w) / 2, y = (g.h - h) / 2, del = g.dialog != DLG_PROPS;
    const TREE_STAT* st = &g.dlgStat;
    box(x + 5, y + 5, x + w + 5, y + h + 5, RGB_W32(6, 10, 20));
    box(x, y, x + w, y + h, COL_HEAD);
    box(x, y, x + w, y + 30, del ? COL_DANGER : COL_CUR);
    frame(x, y, x + w, y + h, COL_LINE);
    text(x + 14, y + 7, g.dialog == DLG_EMPTY ? "휴지통 비우기" : del ? "완전히 삭제" : "속성", 200, COL_TEXT);

    if (g.dlgCount == 1) text(x + 18, y + 44, g.dlgName, w - 36, COL_ACCENT);
    else { snprintf(line, sizeof(line), "%d개 항목", g.dlgCount); text(x + 18, y + 44, line, w - 36, COL_ACCENT); }
    snprintf(line, sizeof(line), "파일 %d개, 폴더 %d개%s", st->files, st->dirs, st->cut ? " 이상" : "");
    text(x + 18, y + 68, line, w - 36, COL_TEXT);
    format_size(size, sizeof(size), st->bytes);
    snprintf(line, sizeof(line), "전체 크기 %s%s", size, st->cut ? " 이상" : "");
    text(x + 18, y + 88, line, w - 36, COL_TEXT);
    if (del) text(x + 18, y + 114, "완전히 지워지며 되돌릴 수 없습니다.", w - 36, RGB_W32(252, 165, 165));
    else text(x + 18, y + 114, g.path, w - 36, COL_DIM);

    set_rc(&g.rcOk, x + w - (del ? 184 : 96), y + h - 40, x + w - (del ? 104 : 16), y + h - 12);
    set_rc(&g.rcCancel, x + w - 96, y + h - 40, x + w - 16, y + h - 12);
    box(g.rcOk.left, g.rcOk.top, g.rcOk.right, g.rcOk.bottom, del ? COL_DANGER : COL_SEL);
    if (g.hotKind == HOT_OK) frame(g.rcOk.left, g.rcOk.top, g.rcOk.right, g.rcOk.bottom, COL_TEXT);
    text_mid(&g.rcOk, del ? "삭제" : "닫기", COL_TEXT);
    if (!del) { set_rc(&g.rcCancel, 0, 0, 0, 0); return; }
    box(g.rcCancel.left, g.rcCancel.top, g.rcCancel.right, g.rcCancel.bottom, COL_BTN);
    if (g.hotKind == HOT_CANCEL) frame(g.rcCancel.left, g.rcCancel.top, g.rcCancel.right, g.rcCancel.bottom, COL_TEXT);
    text_mid(&g.rcCancel, "취소", COL_TEXT);
}

static void compose(void)
{
    if (!g.bmp) return;
    clamp_scroll();
    box(0, 0, g.w, g.h, COL_BG);
    draw_nav();
    draw_tree();
    draw_list();
    draw_status();
    if (g.menu) draw_menu();
    if (g.dialog) draw_dialog();
}

/* ============================================================================
 * 입력
 * ============================================================================ */
static void fit_buffer(void)
{
    RECT rc;
    GetClientRect(g.hwnd, &rc);
    int w = rc.right < 320 ? INIT_WIN_W - 4 : rc.right, h = rc.bottom < 240 ? INIT_WIN_H - 30 : rc.bottom;
    if (g.bmp && w == g.w && h == g.h) return;
    HBITMAP next = CreateCompatibleBitmap(g.dc, w, h);
    if (!next) return;
    SelectObject(g.dc, next);
    if (g.bmp) DeleteObject(g.bmp);
    g.bmp = next; g.w = w; g.h = h;
    compose();
}

static void resize(int id)
{
    int sw = GetSystemMetrics(0), sh = GetSystemMetrics(1), w = g.w + 4, h = g.h + 30;
    if (id == B_MAX) { g.isMax = !g.isMax; w = g.isMax ? sw : INIT_WIN_W; h = g.isMax ? sh : INIT_WIN_H; }
    else { g.isMax = 0; w += id == B_BIG ? 100 : -100; h += id == B_BIG ? 70 : -70; }
    if (w > sw - 12) w = sw - 12;
    if (h > sh - 40) h = sh - 40;
    if (w < MIN_WIN_W) w = MIN_WIN_W;
    if (h < MIN_WIN_H) h = MIN_WIN_H;
    SetWindowPos(g.hwnd, 0, 0, 0, w, h, 0x0002);
    fit_buffer();
    show_cur();
}

static int list_at(int x, int y)            /* view 인덱스, 빈 곳이면 -1, 목록 밖이면 -2 */
{
    if (x < LEFT_W + 6 || x >= g.listBar.track.left || y < LIST_TOP || y >= pane_bottom()) return -2;
    int row = (y - LIST_TOP) / ROW_H, v = g.scroll + row;
    return row < rows_visible() && v < g.viewCount ? v : -1;
}

static int tree_at(int x, int y)
{
    if (x < TREE_X || x >= g.treeBar.track.left || y < LIST_TOP || y >= pane_bottom()) return -1;
    int row = (y - LIST_TOP) / ROW_H, i = g.treeScroll + row;
    return row < rows_visible() && i < g.treeCount ? i : -1;
}

static int menu_at(int x, int y)
{
    if (x < g.menuX || x >= g.menuX + MENU_W || y < g.menuY + 4 || y >= g.menuY + 4 + MENU_COUNT * MENU_ROW) return -1;
    return (y - g.menuY - 4) / MENU_ROW;
}

static void hover(int x, int y)
{
    int kind = HOT_NONE, index = 0, i;
    if (g.dialog) kind = pt_in(&g.rcOk, x, y) ? HOT_OK : pt_in(&g.rcCancel, x, y) ? HOT_CANCEL : HOT_NONE;
    else if (g.menu) { index = menu_at(x, y); if (index >= 0) kind = HOT_MENU; }
    else
    {
        for (i = 0; i < B_COUNT; i++) if (pt_in(&g.btn[i], x, y)) { kind = HOT_BTN; index = i; }
        for (i = 0; i < g.crumbCount; i++) if (pt_in(&g.crumb[i].rc, x, y)) { kind = HOT_CRUMB; index = i; }
        for (i = 0; i < 3; i++) if (pt_in(&g.rcHead[i], x, y)) { kind = HOT_HEAD; index = i; }
        if ((i = tree_at(x, y)) >= 0) { kind = HOT_TREE; index = i; }
        if ((i = list_at(x, y)) >= 0) { kind = HOT_ROW; index = i; }
    }
    if (kind == g.hotKind && index == g.hotIndex) return;
    g.hotKind = kind;
    g.hotIndex = index;
    redraw();
}

static void drag_scroll(int y)
{
    SCROLLBAR* s = g.drag == 1 ? &g.treeBar : &g.listBar;
    int* pos = g.drag == 1 ? &g.treeScroll : &g.scroll;
    int max = (g.drag == 1 ? g.treeCount : g.viewCount) - rows_visible();
    int span = (s->track.bottom - s->track.top) - (s->thumb.bottom - s->thumb.top);
    if (max <= 0 || span <= 0) return;
    *pos = clamp(((y - g.dragOffset - s->track.top) * max + span / 2) / span, max);
}

static int press_scrollbar(int which, int x, int y)
{
    SCROLLBAR* s = which == 1 ? &g.treeBar : &g.listBar;
    int* pos = which == 1 ? &g.treeScroll : &g.scroll;
    if (!pt_in(&s->track, x, y)) return 0;
    if (y >= s->thumb.top && y < s->thumb.bottom) { g.drag = which; g.dragOffset = y - s->thumb.top; }
    else *pos += y < s->thumb.top ? -rows_visible() : rows_visible();
    clamp_scroll();
    return 1;
}

static void click_row(int v)
{
    int ctrl = GetKeyState(VK_CONTROL), shift = GetKeyState(VK_SHIFT);
    DWORD now = GetTickCount();
    if (shift)
    {
        int a = g.anchor < v ? g.anchor : v, b = g.anchor < v ? v : g.anchor;
        if (!ctrl) memset(g.sel, 0, sizeof(g.sel));
        for (int i = a; i <= b; i++) g.sel[g.view[i]] = 1;
        g.cur = v;
        return;
    }
    if (ctrl) { g.sel[g.view[v]] = !g.sel[g.view[v]]; g.cur = g.anchor = v; g.clickView = -1; return; }
    int twice = v == g.clickView && now - g.clickTick < 480U;
    select_only(v);
    g.clickView = twice ? -1 : v;
    g.clickTick = now;
    if (twice) open_cur();
}

static void click(int x, int y)
{
    int i;
    if (g.dialog)
    {
        if (pt_in(&g.rcOk, x, y)) { if (g.dialog != DLG_PROPS) delete_selected(); else g.dialog = DLG_NONE; }
        else if (pt_in(&g.rcCancel, x, y)) g.dialog = DLG_NONE;
        return;
    }
    if (g.menu)
    {
        i = menu_at(x, y);
        g.menu = 0;
        if (i >= 0 && menu_on(i)) { if (kMenu[i].id < 0) open_cur(); else press(kMenu[i].id); }
        return;
    }
    for (i = 0; i < B_COUNT; i++)
        if (pt_in(&g.btn[i], x, y)) { if (i >= B_SMALL) resize(i); else press(i); return; }
    if (pt_in(&g.rcSearch, x, y))
    {
        if (g.filter[0] && x >= g.rcSearch.right - 22) { end_input(); g.filter[0] = '\0'; build_view(g.viewCount ? g.view[g.cur] : -1); }
        else if (g.input != IN_SEARCH) begin_input(IN_SEARCH, g.filter, "");
        return;
    }
    if (pt_in(&g.rcPath, x, y) && g.input == IN_PATH) return;
    end_input();                                /* 다른 곳을 누르면 입력을 끝낸다 (검색어는 남는다) */
    for (i = 0; i < g.crumbCount; i++) if (pt_in(&g.crumb[i].rc, x, y)) { go(g.crumb[i].path, 1); return; }
    if (pt_in(&g.rcPath, x, y)) { begin_input(IN_PATH, g.path, ""); return; }
    for (i = 0; i < 3; i++) if (pt_in(&g.rcHead[i], x, y)) { sort_by(i); return; }
    if (press_scrollbar(1, x, y) || press_scrollbar(2, x, y)) return;
    if ((i = tree_at(x, y)) >= 0)
    {
        char path[MAX_PATH_LEN];
        s_copy(path, g.tree[i].path, sizeof(path));
        if (x < TREE_X + 6 + (g.tree[i].depth > 8 ? 8 : g.tree[i].depth) * 14 + 11)
        {
            set_expanded(path, !g.tree[i].expanded);
            build_tree();
        }
        else go(path, 1);
        return;
    }
    i = list_at(x, y);
    if (i >= 0) click_row(i);
    else if (i == -1 && !GetKeyState(VK_CONTROL)) select_only(-1);
}

static void right_click(int x, int y)
{
    int v = list_at(x, y);
    g.menu = 0;
    if (g.dialog || v == -2) return;
    if (v < 0 && in_trash() && !g.count) return;
    end_input();
    if (v < 0) select_only(-1);
    else if (!g.sel[g.view[v]]) select_only(v);     /* 이미 여러 개를 골랐으면 그대로 둔다 */
    else g.cur = v;
    g.menu = 1; g.menuX = x; g.menuY = y;
    g.hotKind = HOT_NONE;
}

/* 입력창: 커서 앞(head)은 한글 조합기가 다루고, 커서를 옮기면 글자를 앞뒤로 나른다 */
static void move_caret(int right)
{
    int w, n;
    jg_ime_commit(&g.ime);
    if (right)
    {
        if (!g.tail[0]) return;
        n = char_step(g.tail, &w);
        memcpy(g.head + g.headLen, g.tail, (size_t)n);
        g.headLen += n;
        g.head[g.headLen] = '\0';
        for (int i = 0; ; i++) { g.tail[i] = g.tail[i + n]; if (!g.tail[i]) break; }
    }
    else
    {
        if (!g.headLen) return;
        int at = 0;
        while (at + (n = char_step(g.head + at, &w)) < g.headLen) at += n;
        for (int i = (int)strlen(g.tail); i >= 0; i--) g.tail[i + n] = g.tail[i];
        memcpy(g.tail, g.head + at, (size_t)n);
        g.headLen = at;
        g.head[at] = '\0';
    }
}

static void update_filter(void)
{
    if (g.input != IN_SEARCH) return;
    int keep = g.viewCount ? g.view[g.cur] : -1;
    input_to_utf8(g.filter, sizeof(g.filter));
    build_view(keep);
}

static void input_key(int vk)
{
    int room = INPUT_CAP - (int)strlen(g.tail);
    if (vk == VK_HANGUL || (vk == ' ' && GetKeyState(VK_SHIFT))) { jg_ime_commit(&g.ime); JG_ImeToggle(); }
    else if (vk == VK_ESCAPE)
    {
        if (g.input == IN_SEARCH) { g.filter[0] = '\0'; build_view(g.viewCount ? g.view[g.cur] : -1); }
        end_input();
        g.status[0] = '\0';
    }
    else if (vk == VK_RETURN)
    {
        if (g.input == IN_RENAME) finish_rename();
        else if (g.input == IN_PATH)
        {
            char path[INPUT_CAP * 2];
            input_to_utf8(path, sizeof(path));
            if (strlen(path) >= MAX_PATH_LEN - 2) say("경로가 너무 깁니다."); else go(path, 1);
        }
        else { end_input(); if (g.viewCount) select_only(g.cur); }
    }
    else if (vk == VK_BACK) { jg_ime_backspace(&g.ime, g.head, room, &g.headLen); update_filter(); }
    else if (vk == VK_DELETE)
    {
        if (g.tail[0]) { int w, n = char_step(g.tail, &w); for (int i = 0; ; i++) { g.tail[i] = g.tail[i + n]; if (!g.tail[i]) break; } }
        update_filter();
    }
    else if (vk == VK_LEFT || vk == VK_RIGHT) move_caret(vk == VK_RIGHT);
    else if (vk == JG_KEY_HOME) while (g.headLen) move_caret(0);
    else if (vk == JG_KEY_END) while (g.tail[0]) move_caret(1);
}

static void list_key(int vk)
{
    int ctrl = GetKeyState(VK_CONTROL), to = g.cur;
    if (ctrl)
    {
        if (vk == 'C') press(B_COPY);
        else if (vk == 'X') press(B_CUT);
        else if (vk == 'V') press(B_PASTE);
        else if (vk == 'A') select_all();
        else if (vk == 'Z') undo_delete();
        else if (vk == 'F') begin_input(IN_SEARCH, g.filter, "");
        else if (vk == 'L') begin_input(IN_PATH, g.path, "");
        return;
    }
    if (vk == VK_ESCAPE)
    {
        if (g.filter[0]) { g.filter[0] = '\0'; build_view(g.viewCount ? g.view[g.cur] : -1); }
        else select_only(-1);
        return;
    }
    if (vk == VK_RETURN) { if (in_trash()) press(B_RESTORE); else open_cur(); return; }
    if (vk == VK_BACK)   { go_up(); return; }
    if (vk == VK_DELETE) { press(B_DELETE); return; }
    if (vk == VK_F2)     { press(B_RENAME); return; }
    if (vk == VK_F5)     { press(B_RELOAD); return; }
    if (vk == VK_LEFT)   { press(B_BACK); return; }
    if (vk == VK_RIGHT)  { press(B_FWD); return; }
    if (vk == VK_UP) to--;
    else if (vk == VK_DOWN) to++;
    else if (vk == JG_KEY_PAGEUP) to -= rows_visible();
    else if (vk == JG_KEY_PAGEDOWN) to += rows_visible();
    else if (vk == JG_KEY_HOME) to = 0;
    else if (vk == JG_KEY_END) to = g.viewCount - 1;
    else return;
    if (!g.viewCount) return;
    to = clamp(to, g.viewCount - 1);
    if (GetKeyState(VK_SHIFT))
    {
        int a = g.anchor < to ? g.anchor : to, b = g.anchor < to ? to : g.anchor;
        memset(g.sel, 0, sizeof(g.sel));
        for (int i = a; i <= b; i++) g.sel[g.view[i]] = 1;
        g.cur = to;
        show_cur();
    }
    else select_only(to);
}

static void type_jump(int ch)       /* 글자를 누르면 그 글자로 시작하는 다음 항목으로 */
{
    for (int i = 1; i <= g.viewCount; i++)
    {
        int v = (g.cur + i) % g.viewCount;
        if (low(g.entry[g.view[v]].name[0]) == low((char)ch)) { select_only(v); return; }
    }
}

static LRESULT ExplorerProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    int x = (int)(short)(lp & 0xFFFF), y = (int)(short)((lp >> 16) & 0xFFFF);
    if (msg == WM_CREATE)
    {
        g.hwnd = hwnd;
        g.dc = CreateCompatibleDC(0);
        g.clickView = -1;
        jg_ime_commit(&g.ime);
        fit_buffer();
        refresh_volumes(0);
        const char* c = GetCommandLineA();          /* explorer.exe Z:/ : 그 폴더를 연다 */
        for (int i = (int)strlen(c) - 1; i > 0; i--)
            if (c[i] == ' ' && c[i + 1] && c[i + 2] == ':')
            {
                char dir[MAX_PATH_LEN];
                s_copy(dir, c + i + 1, sizeof(dir));
                if (strlen(dir) <= 3) { set_expanded(dir, 1); go(dir, 1); }
                break;
            }
        compose();
        return 0;
    }
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        fit_buffer();
        HDC hdc = BeginPaint(hwnd, &ps);
        /* 마우스 좌표가 창 테두리 2픽셀을 뺀 값이므로 그림도 2픽셀 안쪽에 맞춘다 */
        BitBlt(hdc, 2, 0, g.w, g.h, g.dc, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_MOUSEWHEEL)
    {
        int step = (int)(short)((wp >> 16) & 0xFFFF) > 0 ? -3 : 3;
        if (g.dialog || g.menu) return 0;
        if (x < LEFT_W) g.treeScroll += step; else g.scroll += step;
        clamp_scroll();
        redraw();
        return 0;
    }
    if (msg == WM_LBUTTONDOWN) { click(x, y); redraw(); return 0; }
    if (msg == WM_RBUTTONDOWN) { right_click(x, y); redraw(); return 0; }
    if (msg == WM_LBUTTONUP) { if (g.drag) { g.drag = 0; redraw(); } return 0; }
    if (msg == WM_MOUSEMOVE)
    {
        if (g.drag) { drag_scroll(y); redraw(); } else hover(x, y);
        return 0;
    }
    if (msg == WM_KEYDOWN)
    {
        int vk = (int)(wp & 0xFF);
        if (g.dialog)
        {
            if (vk == VK_ESCAPE) g.dialog = DLG_NONE;
            else if (vk == VK_RETURN) { if (g.dialog != DLG_PROPS) delete_selected(); else g.dialog = DLG_NONE; }
            else return 0;
        }
        else if (g.menu) { if (vk != VK_ESCAPE) return 0; g.menu = 0; }
        else if (g.input) input_key(vk);
        else list_key(vk);
        redraw();
        return 0;
    }
    if (msg == WM_CHAR)
    {
        int ch = (int)(wp & 0xFF);
        if (g.dialog || g.menu || GetKeyState(VK_CONTROL)) return 0;
        if (ch == ' ' && GetKeyState(VK_SHIFT)) return 0;           /* 한/영 전환 */
        if (g.input)
        {
            jg_ime_input_char(&g.ime, g.head, INPUT_CAP - (int)strlen(g.tail), &g.headLen, ch, JG_ImeIsKorean());
            update_filter();
        }
        else if (g.viewCount) type_jump(ch);
        redraw();
        return 0;
    }
    if (msg == WM_DESTROY)
    {
        if (g.bmp) DeleteObject(g.bmp);
        if (g.dc) DeleteDC(g.dc);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    WNDCLASSA wc;
    MSG msg;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = ExplorerProc;
    wc.hbrBackground = CreateSolidBrush(COL_BG);
    wc.lpszClassName = "JGExplorerClass";
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowExA(0, "JGExplorerClass", "JG File Explorer", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, INIT_WIN_W, INIT_WIN_H, 0, 0, 0, 0);
    if (!hwnd) ExitProcess(1);
    ShowWindow(hwnd, 1);
    UpdateWindow(hwnd);
    while (GetMessageA(&msg, 0, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    ExitProcess(0);
}
