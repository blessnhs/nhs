/*
 * explorer.c - JG OS Standalone File Explorer (Windows 64-bit PE32+ .exe)
 *
 * Features:
 *   - Collapsible Drive & Folder Tree (Left Pane) with FULL interactive vertical scrollbar
 *   - File & Folder Detail List (Right Pane) with FULL interactive vertical scrollbar
 *   - Mouse Wheel (WM_MOUSEWHEEL) scrolling independently on Left Pane & Right Pane
 *   - Full Toolbar: Up, Rescan, Open/View, Copy, Cut/Move, Paste, New Dir, New File, Delete
 *   - Right-click context menu, double-click to launch .exe / .mp4 / .jpg / .html / text files
 *   - Keyboard navigation (Up/Down/PgUp/PgDn/Home/End/Enter/Backspace/F5/Delete)
 *   - Resizable window ([-], [+], [Max])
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

#define WM_CREATE            0x0001
#define WM_DESTROY           0x0002
#define WM_PAINT             0x000F
#define WM_KEYDOWN           0x0100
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
#define GENERIC_WRITE        0x40000000U
#define CREATE_ALWAYS        2
#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)

#define VK_BACK              0x08
#define VK_RETURN            0x0D
#define VK_ESCAPE            0x1B
#define VK_PRIOR             0x21
#define VK_NEXT              0x22
#define VK_END               0x23
#define VK_HOME              0x24
#define VK_UP                0x26
#define VK_DOWN              0x28
#define VK_DELETE            0x2E
#define VK_F5                0x74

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
    BYTE  pad[2];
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

/* Win32 / GDI32 / Kernel32 / MSVCRT Imports */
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
DLLIMP int     FillRect(HDC hdc, const RECT* rc, HBRUSH hbr);
DLLIMP void    PostQuitMessage(int code);
DLLIMP HDC     CreateCompatibleDC(HDC hdc);
DLLIMP HBITMAP CreateCompatibleBitmap(HDC hdc, int cx, int cy);
DLLIMP HGDIOBJ SelectObject(HDC hdc, HGDIOBJ obj);
DLLIMP int     DeleteObject(HGDIOBJ obj);
DLLIMP int     DeleteDC(HDC hdc);
DLLIMP int     BitBlt(HDC dst, int x, int y, int cx, int cy, HDC src, int x1, int y1, DWORD rop);
DLLIMP HBRUSH  CreateSolidBrush(DWORD color);
DLLIMP HGDIOBJ CreatePen(int style, int width, DWORD color);
DLLIMP int     MoveToEx(HDC hdc, int x, int y, POINT* prev);
DLLIMP int     LineTo(HDC hdc, int x, int y);
DLLIMP int     SetBkMode(HDC hdc, int mode);
DLLIMP DWORD   SetTextColor(HDC hdc, DWORD color);
DLLIMP int     TextOutA(HDC hdc, int x, int y, const char* str, int len);

DLLIMP HANDLE  CreateFileA(const char* name, DWORD access, DWORD share, void* sa, DWORD disp, DWORD flags, HANDLE tmpl);
DLLIMP int     WriteFile(HANDLE h, const void* buf, DWORD n, DWORD* wr, void* ov);
DLLIMP int     CloseHandle(HANDLE h);
DLLIMP DWORD   GetTickCount(void);
DLLIMP void    ExitProcess(UINT code);
DLLIMP int     JG_GetVolumes(JG_VOL_INFO* outBuf, int maxCount, int bRescan);
DLLIMP int     JG_ListDir(const char* path, JG_DIR_ENTRY* outBuf, int maxCount);
DLLIMP int     JG_FileOp(int op, const char* src, const char* dst);
DLLIMP int     JG_LaunchFile(const char* path, char* errBuf, int errCap);

DLLIMP void*   calloc(size_t n, size_t sz);
DLLIMP void    free(void* p);
DLLIMP void*   memcpy(void* d, const void* s, size_t n);
DLLIMP void*   memset(void* d, int c, size_t n);
DLLIMP size_t  strlen(const char* s);
DLLIMP int     strcmp(const char* a, const char* b);
DLLIMP int     snprintf(char* buf, size_t cap, const char* fmt, ...);

/* ============================================================================
 * Layout & Constants
 * ============================================================================ */
#define INIT_WIN_W         840
#define INIT_WIN_H         560
#define MIN_WIN_W          640
#define MIN_WIN_H          420
#define CHAR_W             8

#define MAX_VOLS           16
#define MAX_ENTRIES        128
#define MAX_TREE_NODES     512
#define MAX_EXPANDED       128
#define MAX_TREE_DEPTH     5
#define MAX_PATH_LEN       256

#define ROW_H              21
#define TREE_ROW_H         21
#define SCROLL_W           16

#define TOOLBAR_H          32
#define ADDR_Y             34
#define ADDR_H             24
#define PANE_TOP           64
#define HDR_H              22
#define LIST_TOP           (PANE_TOP + HDR_H)
#define STATUS_H           24
#define LEFT_W             246

#define COL_BG             RGB_W32(15, 23, 42)
#define COL_WHITE          RGB_W32(20, 30, 52)
#define COL_BORDER         RGB_W32(58, 86, 130)
#define COL_HDR_BG         RGB_W32(26, 40, 70)
#define COL_BTN_BG         RGB_W32(34, 52, 88)
#define COL_SEL_BG         RGB_W32(37, 99, 235)
#define COL_DRV_SEL        RGB_W32(30, 64, 118)
#define COL_TEXT           RGB_W32(238, 244, 255)
#define COL_DIM            RGB_W32(148, 170, 204)
#define COL_DIR            RGB_W32(96, 196, 255)
#define COL_FOLDER         RGB_W32(250, 204, 21)
#define COL_STATUS_BG      RGB_W32(18, 28, 50)
#define COL_SCR_TRACK      RGB_W32(14, 22, 40)
#define COL_SCR_THUMB      RGB_W32(58, 86, 132)
#define COL_SCR_THUMB_ACT  RGB_W32(56, 189, 248)
#define COL_MENU_BG        RGB_W32(24, 36, 62)
#define COL_MENU_HOVER     RGB_W32(37, 99, 235)

typedef struct {
    int  volIdx;
    int  depth;
    int  isDrive;
    int  expanded;
    char path[MAX_PATH_LEN];
    char label[72];
} TREE_NODE;

typedef struct {
    HWND         hwnd;
    HDC          memDC;
    HBITMAP      memBmp;
    int          clientW;
    int          clientH;
    int          isMax;

    JG_VOL_INFO  vols[MAX_VOLS];
    int          volCount;
    int          curVolIdx;

    char         curPath[MAX_PATH_LEN];
    JG_DIR_ENTRY entries[MAX_ENTRIES];
    int          entryCount;
    int          selIdx;
    int          fileScroll;

    /* Left Tree state + Left Scrollbar state */
    char         expanded[MAX_EXPANDED][MAX_PATH_LEN];
    int          expandedCount;
    TREE_NODE    tree[MAX_TREE_NODES];
    int          treeCount;
    int          treeScroll;

    /* Scrollbar rects & dragging (0=none, 1=left tree, 2=right files) */
    RECT         rcTreePane, rcTreeTrack, rcTreeUp, rcTreeDn, rcTreeThumb;
    RECT         rcFilePane, rcFileTrack, rcFileUp, rcFileDn, rcFileThumb;
    int          dragScrollWhich;
    int          dragOffsetY;

    /* Toolbar buttons */
    RECT         rcBtn[9];
    RECT         rcWinSmall, rcWinBig, rcWinMax;

    /* Clipboard */
    char         clipPath[MAX_PATH_LEN];
    char         clipName[128];
    int          clipIsMove;
    int          hasClip;

    /* Context menu */
    int          ctxVis;
    int          ctxX, ctxY;
    int          ctxHover;

    /* Double-click & launch debounce tracking */
    DWORD        lastClickTick;
    int          lastClickIdx;
    DWORD        lastLaunchTick;
    char         lastLaunchPath[MAX_PATH_LEN];

    int          newDirSeq;
    int          newFileSeq;
    char         status[320];
} APP_STATE;

static APP_STATE* g_app = 0;

/* ============================================================================
 * Helpers
 * ============================================================================ */
static char to_low(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static void s_copy(char* dst, const char* src, int cap)
{
    if (!dst || cap <= 0) return;
    if (!src) { dst[0] = '\0'; return; }
    int i = 0;
    while (i < cap - 1 && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static int s_icmp(const char* a, const char* b)
{
    while (*a && *b)
    {
        char ca = to_low(*a), cb = to_low(*b);
        if (ca != cb) return (int)(unsigned char)ca - (int)(unsigned char)cb;
        a++; b++;
    }
    return (int)(unsigned char)to_low(*a) - (int)(unsigned char)to_low(*b);
}

static int s_ends_ci(const char* s, const char* suf)
{
    size_t sl = strlen(s), fl = strlen(suf);
    if (sl < fl) return 0;
    return s_icmp(s + sl - fl, suf) == 0;
}

static int pt_in(const RECT* r, int x, int y)
{
    return (x >= r->left && x < r->right && y >= r->top && y < r->bottom);
}

static void set_rc(RECT* r, int l, int t, int ri, int b)
{
    r->left = l; r->top = t; r->right = ri; r->bottom = b;
}

static void fill_box(HDC dc, int x1, int y1, int x2, int y2, DWORD col)
{
    if (x2 <= x1 || y2 <= y1) return;
    RECT r = { x1, y1, x2, y2 };
    HBRUSH br = CreateSolidBrush(col);
    FillRect(dc, &r, br);
    DeleteObject(br);
}

static void draw_rect_outline(HDC dc, int x1, int y1, int x2, int y2, DWORD col)
{
    HGDIOBJ pen = CreatePen(0, 1, col);
    HGDIOBJ old = SelectObject(dc, pen);
    MoveToEx(dc, x1, y1, 0); LineTo(dc, x2 - 1, y1);
    LineTo(dc, x2 - 1, y2 - 1); LineTo(dc, x1, y2 - 1); LineTo(dc, x1, y1);
    SelectObject(dc, old);
    DeleteObject(pen);
}

static void draw_str(HDC dc, int x, int y, const char* s, int maxCh, DWORD col)
{
    if (!s || !s[0] || maxCh <= 0) return;
    int len = (int)strlen(s);
    if (len > maxCh) len = maxCh;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, col);
    TextOutA(dc, x, y, s, len);
}

static void draw_btn(HDC dc, const RECT* r, const char* lbl, DWORD bg, DWORD fg)
{
    int x1 = r->left, y1 = r->top, x2 = r->right, y2 = r->bottom;
    fill_box(dc, x1 + 1, y1, x2 - 1, y2, bg);
    fill_box(dc, x1, y1 + 1, x2, y2 - 1, bg);
    draw_rect_outline(dc, x1, y1, x2, y2, COL_BORDER);
    if (x2 - x1 > 6 && y2 - y1 > 4)
    {
        HGDIOBJ pen = CreatePen(0, 1, RGB_W32(92, 132, 192));
        HGDIOBJ old = SelectObject(dc, pen);
        MoveToEx(dc, x1 + 2, y1 + 1, 0); LineTo(dc, x2 - 2, y1 + 1);
        SelectObject(dc, old);
        DeleteObject(pen);
    }
    int len = (int)strlen(lbl);
    int tx = r->left + ((r->right - r->left) - len * CHAR_W) / 2;
    int ty = r->top + ((r->bottom - r->top) - 16) / 2;
    if (tx < r->left + 2) tx = r->left + 2;
    draw_str(dc, tx, ty, lbl, (r->right - r->left - 4) / CHAR_W, fg);
}

static int pane_bottom(const APP_STATE* a) { return a->clientH - STATUS_H - 4; }
static int visible_tree_rows(const APP_STATE* a)
{
    int h = pane_bottom(a) - LIST_TOP;
    return (h > TREE_ROW_H) ? (h / TREE_ROW_H) : 1;
}
static int visible_file_rows(const APP_STATE* a)
{
    int h = pane_bottom(a) - LIST_TOP;
    return (h > ROW_H) ? (h / ROW_H) : 1;
}

static void clamp_scrolls(APP_STATE* a)
{
    int tVis = visible_tree_rows(a);
    int tMax = a->treeCount - tVis;
    if (tMax < 0) tMax = 0;
    if (a->treeScroll < 0) a->treeScroll = 0;
    if (a->treeScroll > tMax) a->treeScroll = tMax;

    int fVis = visible_file_rows(a);
    int fMax = a->entryCount - fVis;
    if (fMax < 0) fMax = 0;
    if (a->fileScroll < 0) a->fileScroll = 0;
    if (a->fileScroll > fMax) a->fileScroll = fMax;
}

/* ============================================================================
 * Tree & Directory Management
 * ============================================================================ */
static int is_expanded(const APP_STATE* a, const char* path)
{
    for (int i = 0; i < a->expandedCount; i++)
        if (s_icmp(a->expanded[i], path) == 0) return 1;
    return 0;
}

static void set_expanded(APP_STATE* a, const char* path, int exp)
{
    int idx = -1;
    for (int i = 0; i < a->expandedCount; i++)
        if (s_icmp(a->expanded[i], path) == 0) { idx = i; break; }
    if (exp && idx < 0 && a->expandedCount < MAX_EXPANDED)
    {
        s_copy(a->expanded[a->expandedCount++], path, MAX_PATH_LEN);
    }
    else if (!exp && idx >= 0)
    {
        for (int i = idx; i < a->expandedCount - 1; i++)
            s_copy(a->expanded[i], a->expanded[i + 1], MAX_PATH_LEN);
        a->expandedCount--;
    }
}

static void sort_entries(JG_DIR_ENTRY* arr, int count)
{
    for (int i = 0; i < count - 1; i++)
    {
        for (int j = i + 1; j < count; j++)
        {
            int swap = 0;
            if (arr[i].isDir != arr[j].isDir)
                swap = (!arr[i].isDir && arr[j].isDir);
            else
                swap = (s_icmp(arr[i].name, arr[j].name) > 0);
            if (swap)
            {
                JG_DIR_ENTRY tmp = arr[i];
                arr[i] = arr[j];
                arr[j] = tmp;
            }
        }
    }
}

static void build_tree_children(APP_STATE* a, int volIdx, const char* dirPath, int depth)
{
    if (depth > MAX_TREE_DEPTH || a->treeCount >= MAX_TREE_NODES) return;
    JG_DIR_ENTRY* tmp = (JG_DIR_ENTRY*)calloc(MAX_ENTRIES, sizeof(JG_DIR_ENTRY));
    if (!tmp) return;
    int cnt = JG_ListDir(dirPath, tmp, MAX_ENTRIES);
    if (cnt > 0)
    {
        sort_entries(tmp, cnt);
        for (int i = 0; i < cnt && a->treeCount < MAX_TREE_NODES; i++)
        {
            if (!tmp[i].isDir) continue;
            if (strcmp(tmp[i].name, ".") == 0 || strcmp(tmp[i].name, "..") == 0) continue;
            TREE_NODE* n = &a->tree[a->treeCount++];
            memset(n, 0, sizeof(*n));
            n->volIdx = volIdx;
            n->depth = depth;
            n->isDrive = 0;
            snprintf(n->path, sizeof(n->path), "%s%s/", dirPath, tmp[i].name);
            s_copy(n->label, tmp[i].name, sizeof(n->label));
            n->expanded = is_expanded(a, n->path);
            if (n->expanded)
                build_tree_children(a, volIdx, n->path, depth + 1);
        }
    }
    free(tmp);
}

static void rebuild_tree(APP_STATE* a)
{
    a->treeCount = 0;
    for (int v = 0; v < a->volCount && a->treeCount < MAX_TREE_NODES; v++)
    {
        TREE_NODE* n = &a->tree[a->treeCount++];
        memset(n, 0, sizeof(*n));
        n->volIdx = v;
        n->depth = 0;
        n->isDrive = 1;
        snprintf(n->path, sizeof(n->path), "%c:/", a->vols[v].letter);
        snprintf(n->label, sizeof(n->label), "%c: [%s] %s (%uM)",
                 a->vols[v].letter, a->vols[v].fsName, a->vols[v].busName,
                 (unsigned)a->vols[v].sizeMB);
        n->expanded = is_expanded(a, n->path);
        if (n->expanded)
            build_tree_children(a, v, n->path, 1);
    }
    clamp_scrolls(a);
}

static void open_dir(APP_STATE* a, const char* path)
{
    char norm[MAX_PATH_LEN];
    s_copy(norm, path, sizeof(norm));
    int len = (int)strlen(norm);
    if (len > 0 && norm[len - 1] != '/' && len < MAX_PATH_LEN - 1) { norm[len] = '/'; norm[len + 1] = '\0'; }
    s_copy(a->curPath, norm, sizeof(a->curPath));

    /* Sync active volume index */
    for (int i = 0; i < a->volCount; i++)
    {
        if (to_low(a->vols[i].letter) == to_low(a->curPath[0])) { a->curVolIdx = i; break; }
    }

    int cnt = JG_ListDir(a->curPath, a->entries, MAX_ENTRIES);
    if (cnt < 0)
    {
        a->entryCount = 0;
        snprintf(a->status, sizeof(a->status), "Failed reading %s", a->curPath);
    }
    else
    {
        a->entryCount = cnt;
        sort_entries(a->entries, a->entryCount);
        snprintf(a->status, sizeof(a->status), "Opened %s (%d items)", a->curPath, a->entryCount);
    }
    a->selIdx = (a->entryCount > 0) ? 0 : -1;
    a->fileScroll = 0;
    clamp_scrolls(a);
}

static void refresh_volumes(APP_STATE* a, int doRescan)
{
    a->volCount = JG_GetVolumes(a->vols, MAX_VOLS, doRescan);
    if (a->volCount > 0)
    {
        /* On initial launch, prefer USB volume (H:) if present, else volume 0 */
        if (!a->curPath[0])
        {
            int pick = 0;
            for (int i = 0; i < a->volCount; i++)
                if (a->vols[i].isUsb) { pick = i; break; }
            a->curVolIdx = pick;
            snprintf(a->curPath, sizeof(a->curPath), "%c:/", a->vols[pick].letter);
            set_expanded(a, a->curPath, 1);
        }
        rebuild_tree(a);
        open_dir(a, a->curPath);
    }
    else
    {
        a->treeCount = 0; a->entryCount = 0;
        s_copy(a->status, "No storage volumes detected.", sizeof(a->status));
    }
}

static void go_up(APP_STATE* a)
{
    int len = (int)strlen(a->curPath);
    if (len <= 3) return; /* already at "X:/" */
    char up[MAX_PATH_LEN];
    s_copy(up, a->curPath, sizeof(up));
    if (up[len - 1] == '/') up[--len] = '\0';
    while (len > 3 && up[len - 1] != '/') up[--len] = '\0';
    open_dir(a, up);
}

static void open_selected(APP_STATE* a)
{
    if (a->selIdx < 0 || a->selIdx >= a->entryCount) return;
    JG_DIR_ENTRY* e = &a->entries[a->selIdx];
    char full[MAX_PATH_LEN];
    snprintf(full, sizeof(full), "%s%s", a->curPath, e->name);
    if (e->isDir)
    {
        set_expanded(a, a->curPath, 1);
        open_dir(a, full);
        rebuild_tree(a);
    }
    else
    {
        DWORD now = GetTickCount();
        if (s_icmp(a->lastLaunchPath, full) == 0 && (now - a->lastLaunchTick) < 3500U)
        {
            snprintf(a->status, sizeof(a->status), "Already launching %s (please wait...)", e->name);
            return;
        }
        s_copy(a->lastLaunchPath, full, sizeof(a->lastLaunchPath));
        a->lastLaunchTick = now;
        char err[128]; err[0] = '\0';
        if (JG_LaunchFile(full, err, sizeof(err)))
            snprintf(a->status, sizeof(a->status), "Launching %s...", e->name);
        else
            snprintf(a->status, sizeof(a->status), "Failed opening %s %s", e->name, err);
    }
}

static void do_copy_cut(APP_STATE* a, int isMove)
{
    if (a->selIdx < 0 || a->selIdx >= a->entryCount) return;
    JG_DIR_ENTRY* e = &a->entries[a->selIdx];
    snprintf(a->clipPath, sizeof(a->clipPath), "%s%s", a->curPath, e->name);
    s_copy(a->clipName, e->name, sizeof(a->clipName));
    a->clipIsMove = isMove;
    a->hasClip = 1;
    snprintf(a->status, sizeof(a->status), "%s: %s", isMove ? "Cut" : "Copied", a->clipPath);
}

static void do_paste(APP_STATE* a)
{
    if (!a->hasClip || !a->clipPath[0]) { s_copy(a->status, "Clipboard is empty.", sizeof(a->status)); return; }
    char dst[MAX_PATH_LEN];
    snprintf(dst, sizeof(dst), "%s%s", a->curPath, a->clipName);
    int ok = JG_FileOp(a->clipIsMove ? 1 : 0, a->clipPath, dst);
    if (ok)
    {
        snprintf(a->status, sizeof(a->status), "%s -> %s", a->clipIsMove ? "Moved" : "Copied", dst);
        if (a->clipIsMove) a->hasClip = 0;
        open_dir(a, a->curPath);
        rebuild_tree(a);
    }
    else
    {
        snprintf(a->status, sizeof(a->status), "Paste failed (read-only volume or name exists)");
    }
}

static void do_new_dir(APP_STATE* a)
{
    char dst[MAX_PATH_LEN];
    a->newDirSeq++;
    snprintf(dst, sizeof(dst), "%sNewFolder_%d", a->curPath, a->newDirSeq);
    if (JG_FileOp(3, dst, 0))
    {
        snprintf(a->status, sizeof(a->status), "Created folder NewFolder_%d", a->newDirSeq);
        open_dir(a, a->curPath);
        rebuild_tree(a);
    }
    else s_copy(a->status, "New Dir failed (volume may be read-only)", sizeof(a->status));
}

static void do_new_file(APP_STATE* a)
{
    char dst[MAX_PATH_LEN];
    a->newFileSeq++;
    snprintf(dst, sizeof(dst), "%sNewFile_%d.txt", a->curPath, a->newFileSeq);
    HANDLE h = CreateFileA(dst, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    if (h != INVALID_HANDLE_VALUE)
    {
        const char* msg = "Created by JG OS Explorer\r\n";
        DWORD wr = 0; WriteFile(h, msg, (DWORD)strlen(msg), &wr, 0);
        CloseHandle(h);
        snprintf(a->status, sizeof(a->status), "Created NewFile_%d.txt", a->newFileSeq);
        open_dir(a, a->curPath);
    }
    else s_copy(a->status, "New File failed (volume may be read-only)", sizeof(a->status));
}

static void do_delete(APP_STATE* a)
{
    if (a->selIdx < 0 || a->selIdx >= a->entryCount) return;
    char target[MAX_PATH_LEN];
    snprintf(target, sizeof(target), "%s%s", a->curPath, a->entries[a->selIdx].name);
    if (JG_FileOp(2, target, 0))
    {
        snprintf(a->status, sizeof(a->status), "Deleted %s", a->entries[a->selIdx].name);
        open_dir(a, a->curPath);
        rebuild_tree(a);
    }
    else s_copy(a->status, "Delete failed (read-only or non-empty dir)", sizeof(a->status));
}

/* ============================================================================
 * Backbuffer & Scrollbar Geometry
 * ============================================================================ */
static void ensure_backbuffer(APP_STATE* a)
{
    RECT rc;
    GetClientRect(a->hwnd, &rc);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w < 320) w = INIT_WIN_W;
    if (h < 240) h = INIT_WIN_H;
    if (a->memBmp && w == a->clientW && h == a->clientH) return;
    a->clientW = w; a->clientH = h;
    if (a->memBmp) DeleteObject(a->memBmp);
    a->memBmp = CreateCompatibleBitmap(a->memDC, w, h);
    SelectObject(a->memDC, a->memBmp);
}

static void draw_vscrollbar(HDC dc, int x1, int yTop, int yBot,
                            int totalItems, int visItems, int scrollPos, int dragging,
                            RECT* outUp, RECT* outDn, RECT* outTrack, RECT* outThumb)
{
    int x2 = x1 + SCROLL_W;
    set_rc(outUp, x1, yTop, x2, yTop + 18);
    set_rc(outDn, x1, yBot - 18, x2, yBot);
    set_rc(outTrack, x1, yTop + 18, x2, yBot - 18);

    draw_btn(dc, outUp, "^", COL_BTN_BG, COL_TEXT);
    draw_btn(dc, outDn, "v", COL_BTN_BG, COL_TEXT);
    fill_box(dc, outTrack->left, outTrack->top, outTrack->right, outTrack->bottom, COL_SCR_TRACK);
    draw_rect_outline(dc, outTrack->left, outTrack->top, outTrack->right, outTrack->bottom, COL_BORDER);

    int trackH = outTrack->bottom - outTrack->top;
    if (trackH < 12) { set_rc(outThumb, 0, 0, 0, 0); return; }

    int thumbH = trackH;
    int thumbY = outTrack->top;
    if (totalItems > visItems && visItems > 0)
    {
        thumbH = (trackH * visItems) / totalItems;
        if (thumbH < 22) thumbH = 22;
        if (thumbH > trackH) thumbH = trackH;
        int maxSc = totalItems - visItems;
        thumbY = outTrack->top + ((trackH - thumbH) * scrollPos) / maxSc;
    }
    set_rc(outThumb, x1 + 2, thumbY + 1, x2 - 2, thumbY + thumbH - 1);
    fill_box(dc, outThumb->left, outThumb->top, outThumb->right, outThumb->bottom,
             dragging ? COL_SCR_THUMB_ACT : COL_SCR_THUMB);
}

static const char* file_type_label(const JG_DIR_ENTRY* e)
{
    if (e->isDir) return "<DIR>";
    if (s_ends_ci(e->name, ".exe")) return "Win64 App";
    if (s_ends_ci(e->name, ".sys") || s_ends_ci(e->name, ".inf")) return "Driver";
    if (s_ends_ci(e->name, ".mp4") || s_ends_ci(e->name, ".mkv") || s_ends_ci(e->name, ".avi") ||
        s_ends_ci(e->name, ".flv") || s_ends_ci(e->name, ".mov") || s_ends_ci(e->name, ".m4v")) return "Video";
    if (s_ends_ci(e->name, ".jpg") || s_ends_ci(e->name, ".jpeg") ||
        s_ends_ci(e->name, ".png") || s_ends_ci(e->name, ".bmp")) return "Image";
    if (s_ends_ci(e->name, ".html") || s_ends_ci(e->name, ".htm")) return "Web Page";
    if (s_ends_ci(e->name, ".txt") || s_ends_ci(e->name, ".log") || s_ends_ci(e->name, ".cfg")) return "Text";
    return "File";
}

static void compose_ui(APP_STATE* a)
{
    if (!a || !a->memDC || !a->memBmp) return;
    HDC dc = a->memDC;
    int W = a->clientW, H = a->clientH;
    int pBot = pane_bottom(a);

    fill_box(dc, 0, 0, W, H, COL_BG);

    /* 1. Top Toolbar */
    static const char* kBtnLabels[9] = {
        "Up", "Rescan", "Open", "Copy", "Cut", "Paste", "New Dir", "New File", "Delete"
    };
    static const int kBtnW[9] = { 38, 60, 48, 48, 42, 52, 66, 72, 58 };
    int bx = 6;
    for (int i = 0; i < 9; i++)
    {
        set_rc(&a->rcBtn[i], bx, 5, bx + kBtnW[i], 27);
        draw_btn(dc, &a->rcBtn[i], kBtnLabels[i], COL_BTN_BG, COL_TEXT);
        bx += kBtnW[i] + 5;
    }

    /* Window Resize Buttons on top-right: [-] [+] [Max] */
    set_rc(&a->rcWinMax,   W - 44, 5, W - 6,  27);
    set_rc(&a->rcWinBig,   W - 72, 5, W - 48, 27);
    set_rc(&a->rcWinSmall, W - 100, 5, W - 76, 27);
    draw_btn(dc, &a->rcWinSmall, "-", COL_BTN_BG, COL_TEXT);
    draw_btn(dc, &a->rcWinBig,   "+", COL_BTN_BG, COL_TEXT);
    draw_btn(dc, &a->rcWinMax, a->isMax ? "Res" : "Max", COL_BTN_BG, COL_TEXT);

    /* 2. Address Bar */
    fill_box(dc, 6, ADDR_Y, W - 6, ADDR_Y + ADDR_H, COL_WHITE);
    draw_rect_outline(dc, 6, ADDR_Y, W - 6, ADDR_Y + ADDR_H, COL_BORDER);
    char addr[320];
    if (a->curVolIdx >= 0 && a->curVolIdx < a->volCount)
    {
        JG_VOL_INFO* v = &a->vols[a->curVolIdx];
        snprintf(addr, sizeof(addr), "Path: %s    [%s | %s %s | %u MB]",
                 a->curPath, v->fsName, v->busName, v->devName, (unsigned)v->sizeMB);
    }
    else snprintf(addr, sizeof(addr), "Path: %s", a->curPath);
    draw_str(dc, 12, ADDR_Y + 4, addr, (W - 24) / CHAR_W, COL_TEXT);

    /* 3. Left Pane: Drives & Folder Tree + Dedicated Left Vertical Scrollbar */
    int treeX1 = 6;
    int treeX2 = LEFT_W;
    int treeContentX2 = treeX2 - SCROLL_W;
    set_rc(&a->rcTreePane, treeX1, PANE_TOP, treeX2, pBot);

    fill_box(dc, treeX1, PANE_TOP, treeX2, pBot, COL_WHITE);
    fill_box(dc, treeX1, PANE_TOP, treeX2, LIST_TOP, COL_HDR_BG);
    draw_rect_outline(dc, treeX1, PANE_TOP, treeX2, pBot, COL_BORDER);
    draw_rect_outline(dc, treeX1, PANE_TOP, treeX2, LIST_TOP, COL_BORDER);
    draw_str(dc, treeX1 + 6, PANE_TOP + 3, "Drives & Tree (Wheel)", 26, COL_TEXT);

    int tVis = visible_tree_rows(a);
    clamp_scrolls(a);
    for (int r = 0; r < tVis; r++)
    {
        int idx = a->treeScroll + r;
        if (idx >= a->treeCount) break;
        TREE_NODE* n = &a->tree[idx];
        int ry = LIST_TOP + r * TREE_ROW_H;
        int isCur = (s_icmp(n->path, a->curPath) == 0);
        if (isCur)
            fill_box(dc, treeX1 + 1, ry, treeContentX2 - 1, ry + TREE_ROW_H, COL_DRV_SEL);

        int indent = treeX1 + 6 + n->depth * 14;
        /* [+] / [-] toggle box */
        int bx1 = indent, by1 = ry + 5;
        fill_box(dc, bx1, by1, bx1 + 11, by1 + 11, COL_WHITE);
        draw_rect_outline(dc, bx1, by1, bx1 + 11, by1 + 11, COL_BORDER);
        HGDIOBJ p = CreatePen(0, 1, COL_TEXT);
        HGDIOBJ op = SelectObject(dc, p);
        MoveToEx(dc, bx1 + 2, by1 + 5, 0); LineTo(dc, bx1 + 9, by1 + 5);
        if (!n->expanded) { MoveToEx(dc, bx1 + 5, by1 + 2, 0); LineTo(dc, bx1 + 5, by1 + 9); }
        SelectObject(dc, op); DeleteObject(p);

        /* Small folder/drive icon */
        int ix = bx1 + 15;
        if (n->isDrive)
            fill_box(dc, ix, ry + 6, ix + 11, ry + 15, RGB_W32(72, 134, 212));
        else
            fill_box(dc, ix, ry + 6, ix + 11, ry + 15, COL_FOLDER);

        int tx = ix + 15;
        int maxCh = (treeContentX2 - tx - 4) / CHAR_W;
        draw_str(dc, tx, ry + 3, n->label, maxCh, isCur ? COL_DIR : COL_TEXT);
    }

    draw_vscrollbar(dc, treeContentX2, LIST_TOP, pBot,
                    a->treeCount, tVis, a->treeScroll, (a->dragScrollWhich == 1),
                    &a->rcTreeUp, &a->rcTreeDn, &a->rcTreeTrack, &a->rcTreeThumb);

    /* 4. Right Pane: File List + Dedicated Right Vertical Scrollbar */
    int rightX1 = treeX2 + 6;
    int rightX2 = W - 6;
    int fileContentX2 = rightX2 - SCROLL_W;
    set_rc(&a->rcFilePane, rightX1, PANE_TOP, rightX2, pBot);

    fill_box(dc, rightX1, PANE_TOP, rightX2, pBot, COL_WHITE);
    fill_box(dc, rightX1, PANE_TOP, rightX2, LIST_TOP, COL_HDR_BG);
    draw_rect_outline(dc, rightX1, PANE_TOP, rightX2, pBot, COL_BORDER);
    draw_rect_outline(dc, rightX1, PANE_TOP, rightX2, LIST_TOP, COL_BORDER);

    int colTypeX = fileContentX2 - 175;
    int colSizeX = fileContentX2 - 86;
    if (colTypeX < rightX1 + 160) colTypeX = rightX1 + 160;
    if (colSizeX < colTypeX + 76) colSizeX = colTypeX + 76;

    draw_str(dc, rightX1 + 8,  PANE_TOP + 3, "Name (Double-click / Right-click)", (colTypeX - rightX1 - 12) / CHAR_W, COL_TEXT);
    draw_str(dc, colTypeX + 4, PANE_TOP + 3, "Type", 10, COL_TEXT);
    draw_str(dc, colSizeX + 4, PANE_TOP + 3, "Size", 10, COL_TEXT);

    int fVis = visible_file_rows(a);
    for (int r = 0; r < fVis; r++)
    {
        int idx = a->fileScroll + r;
        if (idx >= a->entryCount) break;
        JG_DIR_ENTRY* e = &a->entries[idx];
        int ry = LIST_TOP + r * ROW_H;
        int sel = (idx == a->selIdx);
        if (sel)
            fill_box(dc, rightX1 + 1, ry, fileContentX2 - 1, ry + ROW_H, COL_SEL_BG);
        else if (r & 1)
            fill_box(dc, rightX1 + 1, ry, fileContentX2 - 1, ry + ROW_H, RGB_W32(24, 36, 62));

        DWORD fg = sel ? COL_TEXT : (e->isDir ? COL_DIR : COL_TEXT);
        if (e->isDir)
            fill_box(dc, rightX1 + 8, ry + 5, rightX1 + 20, ry + 15, COL_FOLDER);
        else
            draw_rect_outline(dc, rightX1 + 9, ry + 4, rightX1 + 19, ry + 16, sel ? COL_TEXT : COL_DIM);

        char nameDisp[140];
        if (e->isDir) snprintf(nameDisp, sizeof(nameDisp), "[%s]", e->name);
        else s_copy(nameDisp, e->name, sizeof(nameDisp));

        draw_str(dc, rightX1 + 26, ry + 3, nameDisp, (colTypeX - rightX1 - 30) / CHAR_W, fg);
        draw_str(dc, colTypeX + 4, ry + 3, file_type_label(e), 10, sel ? COL_TEXT : COL_DIM);
        if (!e->isDir)
        {
            char szBuf[24];
            if (e->size >= 1024ULL * 1024ULL)
                snprintf(szBuf, sizeof(szBuf), "%u MB", (unsigned)(e->size / (1024ULL * 1024ULL)));
            else if (e->size >= 1024ULL)
                snprintf(szBuf, sizeof(szBuf), "%u KB", (unsigned)(e->size / 1024ULL));
            else
                snprintf(szBuf, sizeof(szBuf), "%u B", (unsigned)e->size);
            draw_str(dc, colSizeX + 4, ry + 3, szBuf, 10, sel ? COL_TEXT : COL_DIM);
        }
    }

    draw_vscrollbar(dc, fileContentX2, LIST_TOP, pBot,
                    a->entryCount, fVis, a->fileScroll, (a->dragScrollWhich == 2),
                    &a->rcFileUp, &a->rcFileDn, &a->rcFileTrack, &a->rcFileThumb);

    /* 5. Status Bar */
    fill_box(dc, 0, H - STATUS_H, W, H, COL_STATUS_BG);
    draw_rect_outline(dc, 0, H - STATUS_H, W, H, COL_BORDER);
    draw_str(dc, 8, H - STATUS_H + 4, a->status, (W - 16) / CHAR_W, COL_TEXT);

    /* 6. Right-Click Context Menu */
    if (a->ctxVis)
    {
        static const char* kCtx[6] = { "Open / Run", "Copy", "Cut (Move)", "Paste Here", "New Folder", "Delete" };
        int mw = 148, mh = 6 * 22 + 4;
        int mx = a->ctxX, my = a->ctxY;
        if (mx + mw > W - 4) mx = W - mw - 4;
        if (my + mh > H - 4) my = H - mh - 4;
        if (mx < 4) mx = 4; if (my < 4) my = 4;
        a->ctxX = mx; a->ctxY = my;

        fill_box(dc, mx, my, mx + mw, my + mh, COL_MENU_BG);
        draw_rect_outline(dc, mx, my, mx + mw, my + mh, COL_TEXT);
        for (int i = 0; i < 6; i++)
        {
            int iy = my + 2 + i * 22;
            if (i == a->ctxHover)
                fill_box(dc, mx + 2, iy, mx + mw - 2, iy + 22, COL_MENU_HOVER);
            draw_str(dc, mx + 10, iy + 3, kCtx[i], 16, COL_TEXT);
        }
    }
}

static void redraw(APP_STATE* a)
{
    compose_ui(a);
    InvalidateRect(a->hwnd, 0, 0);
    UpdateWindow(a->hwnd);
}

static void resize_win(APP_STATE* a, int nw, int nh)
{
    int sw = GetSystemMetrics(0), sh = GetSystemMetrics(1);
    if (sw < 640) sw = 1024;
    if (sh < 480) sh = 768;
    if (nw < MIN_WIN_W) nw = MIN_WIN_W;
    if (nh < MIN_WIN_H) nh = MIN_WIN_H;
    if (nw > sw - 12) nw = sw - 12;
    if (nh > sh - 40) nh = sh - 40;
    SetWindowPos(a->hwnd, 0, 0, 0, nw, nh, 0x0002); /* SWP_NOMOVE */
    a->clientW = 0; /* force backbuffer realloc */
    ensure_backbuffer(a);
    clamp_scrolls(a);
}

/* ============================================================================
 * Window Procedure
 * ============================================================================ */
static LRESULT ExplorerWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    APP_STATE* a = g_app;
    if (msg == WM_CREATE)
    {
        a->hwnd = hwnd;
        a->memDC = CreateCompatibleDC(0);
        ensure_backbuffer(a);
        refresh_volumes(a, 0);
        compose_ui(a);
        return 0;
    }
    if (msg == WM_PAINT)
    {
        ensure_backbuffer(a);
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        BitBlt(hdc, 0, 0, a->clientW, a->clientH, a->memDC, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_MOUSEWHEEL)
    {
        int mx = (int)(short)(lp & 0xFFFF);
        int my = (int)(short)((lp >> 16) & 0xFFFF);
        int delta = (int)(short)((wp >> 16) & 0xFFFF);
        int steps = (delta > 0) ? -3 : 3; /* wheel up -> scroll up (decrease offset) */
        if (pt_in(&a->rcTreePane, mx, my))
            a->treeScroll += steps;
        else
            a->fileScroll += steps;
        clamp_scrolls(a);
        redraw(a);
        return 0;
    }
    if (msg == WM_LBUTTONDOWN)
    {
        int mx = (int)(short)(lp & 0xFFFF);
        int my = (int)(short)((lp >> 16) & 0xFFFF);

        if (a->ctxVis)
        {
            int mw = 148, mh = 6 * 22 + 4;
            if (mx >= a->ctxX && mx < a->ctxX + mw && my >= a->ctxY && my < a->ctxY + mh)
            {
                int item = (my - a->ctxY - 2) / 22;
                a->ctxVis = 0;
                if (item == 0) open_selected(a);
                else if (item == 1) do_copy_cut(a, 0);
                else if (item == 2) do_copy_cut(a, 1);
                else if (item == 3) do_paste(a);
                else if (item == 4) do_new_dir(a);
                else if (item == 5) do_delete(a);
                redraw(a);
                return 0;
            }
            a->ctxVis = 0;
            redraw(a);
            return 0;
        }

        /* Toolbar buttons */
        for (int i = 0; i < 9; i++)
        {
            if (pt_in(&a->rcBtn[i], mx, my))
            {
                if (i == 0) go_up(a);
                else if (i == 1) { refresh_volumes(a, 1); snprintf(a->status, sizeof(a->status), "Rescanned: %d volumes", a->volCount); }
                else if (i == 2) open_selected(a);
                else if (i == 3) do_copy_cut(a, 0);
                else if (i == 4) do_copy_cut(a, 1);
                else if (i == 5) do_paste(a);
                else if (i == 6) do_new_dir(a);
                else if (i == 7) do_new_file(a);
                else if (i == 8) do_delete(a);
                redraw(a);
                return 0;
            }
        }
        if (pt_in(&a->rcWinSmall, mx, my)) { a->isMax = 0; resize_win(a, a->clientW + 4 - 100, a->clientH + 30 - 70); redraw(a); return 0; }
        if (pt_in(&a->rcWinBig, mx, my))   { a->isMax = 0; resize_win(a, a->clientW + 4 + 100, a->clientH + 30 + 70); redraw(a); return 0; }
        if (pt_in(&a->rcWinMax, mx, my))
        {
            a->isMax = !a->isMax;
            if (a->isMax)
            {
                int sw = GetSystemMetrics(0), sh = GetSystemMetrics(1);
                SetWindowPos(a->hwnd, 0, 4, 4, sw - 8, sh - 36, 0);
                a->clientW = 0; ensure_backbuffer(a); clamp_scrolls(a);
            }
            else resize_win(a, INIT_WIN_W, INIT_WIN_H);
            redraw(a);
            return 0;
        }

        /* Left Tree Scrollbar controls */
        if (pt_in(&a->rcTreeUp, mx, my))    { a->treeScroll -= 2; clamp_scrolls(a); redraw(a); return 0; }
        if (pt_in(&a->rcTreeDn, mx, my))    { a->treeScroll += 2; clamp_scrolls(a); redraw(a); return 0; }
        if (pt_in(&a->rcTreeThumb, mx, my)) { a->dragScrollWhich = 1; a->dragOffsetY = my - a->rcTreeThumb.top; redraw(a); return 0; }
        if (pt_in(&a->rcTreeTrack, mx, my))
        {
            int vis = visible_tree_rows(a);
            a->treeScroll += (my < a->rcTreeThumb.top) ? -vis : vis;
            clamp_scrolls(a); redraw(a); return 0;
        }

        /* Right File Scrollbar controls */
        if (pt_in(&a->rcFileUp, mx, my))    { a->fileScroll -= 2; clamp_scrolls(a); redraw(a); return 0; }
        if (pt_in(&a->rcFileDn, mx, my))    { a->fileScroll += 2; clamp_scrolls(a); redraw(a); return 0; }
        if (pt_in(&a->rcFileThumb, mx, my)) { a->dragScrollWhich = 2; a->dragOffsetY = my - a->rcFileThumb.top; redraw(a); return 0; }
        if (pt_in(&a->rcFileTrack, mx, my))
        {
            int vis = visible_file_rows(a);
            a->fileScroll += (my < a->rcFileThumb.top) ? -vis : vis;
            clamp_scrolls(a); redraw(a); return 0;
        }

        /* Left Tree Row Click */
        if (mx >= a->rcTreePane.left && mx < a->rcTreeTrack.left && my >= LIST_TOP && my < pane_bottom(a))
        {
            int row = (my - LIST_TOP) / TREE_ROW_H;
            int idx = a->treeScroll + row;
            if (idx >= 0 && idx < a->treeCount)
            {
                TREE_NODE* n = &a->tree[idx];
                int toggleX1 = a->rcTreePane.left + 6 + n->depth * 14;
                if (mx >= toggleX1 - 2 && mx <= toggleX1 + 14)
                {
                    set_expanded(a, n->path, !n->expanded);
                    rebuild_tree(a);
                }
                else
                {
                    set_expanded(a, n->path, 1);
                    open_dir(a, n->path);
                    rebuild_tree(a);
                }
                redraw(a);
            }
            return 0;
        }

        /* Right File Row Click / Double-Click */
        if (mx >= a->rcFilePane.left && mx < a->rcFileTrack.left && my >= LIST_TOP && my < pane_bottom(a))
        {
            int row = (my - LIST_TOP) / ROW_H;
            int idx = a->fileScroll + row;
            if (idx >= 0 && idx < a->entryCount)
            {
                DWORD now = GetTickCount();
                int isDbl = (idx == a->lastClickIdx && (now - a->lastClickTick) < 480U);
                a->selIdx = idx;
                a->lastClickIdx = idx;
                a->lastClickTick = now;
                if (isDbl) open_selected(a);
                redraw(a);
            }
            return 0;
        }
        return 0;
    }
    if (msg == WM_MOUSEMOVE)
    {
        int mx = (int)(short)(lp & 0xFFFF);
        int my = (int)(short)((lp >> 16) & 0xFFFF);
        if (a->dragScrollWhich == 1)
        {
            int vis = visible_tree_rows(a);
            int maxSc = a->treeCount - vis;
            int thumbH = a->rcTreeThumb.bottom - a->rcTreeThumb.top;
            int span = (a->rcTreeTrack.bottom - a->rcTreeTrack.top) - thumbH;
            if (maxSc > 0 && span > 0)
            {
                int rel = my - a->dragOffsetY - a->rcTreeTrack.top;
                if (rel < 0) rel = 0; if (rel > span) rel = span;
                a->treeScroll = (rel * maxSc) / span;
                clamp_scrolls(a);
                redraw(a);
            }
            return 0;
        }
        if (a->dragScrollWhich == 2)
        {
            int vis = visible_file_rows(a);
            int maxSc = a->entryCount - vis;
            int thumbH = a->rcFileThumb.bottom - a->rcFileThumb.top;
            int span = (a->rcFileTrack.bottom - a->rcFileTrack.top) - thumbH;
            if (maxSc > 0 && span > 0)
            {
                int rel = my - a->dragOffsetY - a->rcFileTrack.top;
                if (rel < 0) rel = 0; if (rel > span) rel = span;
                a->fileScroll = (rel * maxSc) / span;
                clamp_scrolls(a);
                redraw(a);
            }
            return 0;
        }
        if (a->ctxVis)
        {
            int mw = 148, mh = 6 * 22 + 4;
            int nh = (mx >= a->ctxX && mx < a->ctxX + mw && my >= a->ctxY && my < a->ctxY + mh)
                     ? ((my - a->ctxY - 2) / 22) : -1;
            if (nh != a->ctxHover) { a->ctxHover = nh; redraw(a); }
        }
        return 0;
    }
    if (msg == WM_LBUTTONUP)
    {
        if (a->dragScrollWhich != 0) { a->dragScrollWhich = 0; redraw(a); }
        return 0;
    }
    if (msg == WM_RBUTTONDOWN)
    {
        int mx = (int)(short)(lp & 0xFFFF);
        int my = (int)(short)((lp >> 16) & 0xFFFF);
        if (mx >= a->rcFilePane.left && mx < a->rcFileTrack.left && my >= LIST_TOP && my < pane_bottom(a))
        {
            int row = (my - LIST_TOP) / ROW_H;
            int idx = a->fileScroll + row;
            if (idx >= 0 && idx < a->entryCount) a->selIdx = idx;
            a->ctxVis = 1; a->ctxX = mx; a->ctxY = my; a->ctxHover = -1;
            redraw(a);
        }
        else if (a->ctxVis) { a->ctxVis = 0; redraw(a); }
        return 0;
    }
    if (msg == WM_KEYDOWN)
    {
        int vk = (int)wp;
        int fVis = visible_file_rows(a);
        if (vk == VK_ESCAPE && a->ctxVis) { a->ctxVis = 0; redraw(a); return 0; }
        if (vk == VK_UP && a->selIdx > 0)
        {
            a->selIdx--;
            if (a->selIdx < a->fileScroll) a->fileScroll = a->selIdx;
            redraw(a); return 0;
        }
        if (vk == VK_DOWN && a->selIdx + 1 < a->entryCount)
        {
            a->selIdx++;
            if (a->selIdx >= a->fileScroll + fVis) a->fileScroll = a->selIdx - fVis + 1;
            redraw(a); return 0;
        }
        if (vk == VK_PRIOR) { a->fileScroll -= fVis; clamp_scrolls(a); redraw(a); return 0; }
        if (vk == VK_NEXT)  { a->fileScroll += fVis; clamp_scrolls(a); redraw(a); return 0; }
        if (vk == VK_HOME)  { a->fileScroll = 0; if (a->entryCount > 0) a->selIdx = 0; redraw(a); return 0; }
        if (vk == VK_END)   { a->fileScroll = a->entryCount; if (a->entryCount > 0) a->selIdx = a->entryCount - 1; clamp_scrolls(a); redraw(a); return 0; }
        if (vk == VK_RETURN) { open_selected(a); redraw(a); return 0; }
        if (vk == VK_BACK)   { go_up(a); redraw(a); return 0; }
        if (vk == VK_F5)     { refresh_volumes(a, 1); redraw(a); return 0; }
        if (vk == VK_DELETE) { do_delete(a); redraw(a); return 0; }
        return 0;
    }
    if (msg == WM_DESTROY)
    {
        if (a->memBmp) DeleteObject(a->memBmp);
        if (a->memDC) DeleteDC(a->memDC);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    g_app = (APP_STATE*)calloc(1, sizeof(APP_STATE));
    if (!g_app) ExitProcess(1);

    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = ExplorerWndProc;
    wc.lpszClassName = "JGExplorerClass";
    RegisterClassA(&wc);

    HWND hwnd = CreateWindowExA(0, "JGExplorerClass", "File Explorer (WinApps)",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, INIT_WIN_W, INIT_WIN_H,
                                0, 0, 0, 0);
    if (!hwnd) { free(g_app); ExitProcess(1); }
    ShowWindow(hwnd, 1);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageA(&msg, 0, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    free(g_app);
    ExitProcess(0);
}
