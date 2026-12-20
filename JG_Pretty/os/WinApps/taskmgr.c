/*
 * taskmgr.c - JG OS Task Manager, Live Network Speed Monitor & Log Viewer (PE32+)
 *
 * Tabs:
 *   1. Performance: Live CPU load graph, RAM usage, real-time RX/TX network speed (KB/s), uptime, volume, IME
 *   2. Tasks:       Live kernel/Win32 task list with End Task control
 *   3. Logs:        Live in-memory JGOSDBG.LOG viewer & wifi_stage2.log reader (mouse-wheel scrollable)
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

#define WM_CREATE      0x0001
#define WM_DESTROY     0x0002
#define WM_PAINT       0x000F
#define WM_TIMER       0x0113
#define WM_LBUTTONDOWN 0x0201
#define WM_MOUSEWHEEL  0x020A
#define WM_KEYDOWN     0x0100

#define WS_OVERLAPPEDWINDOW 0x00CF0000U
#define WS_VISIBLE          0x10000000U
#define CW_USEDEFAULT       ((int)0x80000000)
#define SRCCOPY             0x00CC0020U
#define TRANSPARENT         1
#define GENERIC_READ        0x80000000U
#define OPEN_EXISTING       3
#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)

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
    DWORD cpuCount;
    DWORD cpuLoadPct;
    DWORD taskCount;
    DWORD uptimeMs;
    QWORD memTotalBytes;
    QWORD memUsedBytes;
    QWORD memFreeBytes;
    DWORD netLinkUp;
    DWORD netIp;
    DWORD netRxBytes;
    DWORD netTxBytes;
    char  netIfName[16];
    int   audioVol;
    int   audioMuted;
    int   imeKorean;
} JG_SYS_STATS;

typedef struct {
    QWORD taskId;
    QWORD flags;
    WORD  coreId;
    BYTE  priority;
    BYTE  isCurrent;
    QWORD stackSize;
    QWORD memSize;
} JG_TASK_INFO;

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
DLLIMP HDC     GetDC(HWND hwnd);
DLLIMP int     ReleaseDC(HWND hwnd, HDC hdc);
DLLIMP int     GetClientRect(HWND hwnd, RECT* rc);
DLLIMP int     FillRect(HDC hdc, const RECT* rc, HBRUSH hbr);
DLLIMP void    PostQuitMessage(int code);
DLLIMP QWORD   SetTimer(HWND hwnd, QWORD id, UINT elapse, void* fn);
DLLIMP HDC     CreateCompatibleDC(HDC hdc);
DLLIMP HBITMAP CreateCompatibleBitmap(HDC hdc, int cx, int cy);
DLLIMP HGDIOBJ SelectObject(HDC hdc, HGDIOBJ obj);
DLLIMP int     DeleteObject(HGDIOBJ obj);
DLLIMP int     BitBlt(HDC dst, int x, int y, int cx, int cy, HDC src, int x1, int y1, DWORD rop);
DLLIMP HBRUSH  CreateSolidBrush(DWORD col);
DLLIMP HGDIOBJ CreatePen(int style, int width, DWORD col);
DLLIMP DWORD   SetTextColor(HDC hdc, DWORD col);
DLLIMP int     SetBkMode(HDC hdc, int mode);
DLLIMP int     TextOutA(HDC hdc, int x, int y, const char* str, int len);
DLLIMP int     MoveToEx(HDC hdc, int x, int y, POINT* prev);
DLLIMP int     LineTo(HDC hdc, int x, int y);
DLLIMP HINSTANCE GetModuleHandleA(const char* name);
DLLIMP DWORD   GetTickCount(void);
DLLIMP HANDLE  CreateFileA(const char* name, DWORD acc, DWORD share, void* sec, DWORD disp, DWORD flg, HANDLE tmpl);
DLLIMP int     ReadFile(HANDLE h, void* buf, DWORD n, DWORD* rd, void* ov);
DLLIMP int     CloseHandle(HANDLE h);
DLLIMP DWORD   GetFileSize(HANDLE h, DWORD* hi);
DLLIMP void*   memset(void* d, int v, size_t n);
DLLIMP void*   memcpy(void* d, const void* s, size_t n);
DLLIMP size_t  strlen(const char* s);
DLLIMP int     snprintf(char* buf, size_t cap, const char* fmt, ...);

DLLIMP int JG_GetSystemStats(JG_SYS_STATS* out);
DLLIMP int JG_EnumTasks(JG_TASK_INFO* outBuf, int maxCount);
DLLIMP int JG_KillTask(QWORD taskId);
DLLIMP int JG_ReadDebugLog(char* outBuf, DWORD cap, DWORD* outLen);

#define WIN_W 760
#define WIN_H 520
#define HIST_LEN 60
#define MAX_TASKS 64
#define MAX_LOG_BUF 32768
#define MAX_LOG_LINES 512

static HWND    g_hwnd = 0;
static HDC     g_memDC = 0;
static HBITMAP g_memBmp = 0;
static int     g_cw = WIN_W, g_ch = WIN_H;

static int g_tab = 0; /* 0=Performance, 1=Tasks, 2=Logs */
static int g_logMode = 0; /* 0=JGOSDBG.LOG, 1=wifi_stage2.log */
static int g_logScroll = 0;
static int g_taskScroll = 0;
static int g_selTask = -1;

static JG_SYS_STATS g_stats;
static JG_TASK_INFO g_tasks[MAX_TASKS];
static int g_taskCount = 0;

static DWORD g_prevTick = 0;
static DWORD g_prevRx = 0, g_prevTx = 0;
static DWORD g_rxKbps = 0, g_txKbps = 0;
static int   g_cpuHist[HIST_LEN];
static int   g_netHist[HIST_LEN];
static int   g_histPos = 0;

static char  g_logBuf[MAX_LOG_BUF];
static char* g_logLines[MAX_LOG_LINES];
static int   g_logLineCount = 0;

static RECT g_rcTab[3];
static RECT g_rcKillBtn;
static RECT g_rcLogKern, g_rcLogWifi, g_rcLogRef;

static int pt_in(const RECT* r, int x, int y)
{
    return (x >= r->left && x < r->right && y >= r->top && y < r->bottom);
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

static void parse_log_lines(DWORD len)
{
    g_logLineCount = 0;
    if (len >= MAX_LOG_BUF) len = MAX_LOG_BUF - 1;
    g_logBuf[len] = '\0';

    char* p = g_logBuf;
    char* end = g_logBuf + len;
    while (p < end && g_logLineCount < MAX_LOG_LINES)
    {
        char* ls = p;
        while (p < end && *p != '\n' && *p != '\r') p++;
        if (p > ls)
        {
            /* Trim pure trailing spaces from pre-allocated 64KB debug buffer */
            char* tr = p;
            while (tr > ls && tr[-1] == ' ') tr--;
            *tr = '\0';
            if (tr > ls) g_logLines[g_logLineCount++] = ls;
        }
        while (p < end && (*p == '\n' || *p == '\r')) { *p = '\0'; p++; }
    }
    if (g_logScroll > g_logLineCount - 20) g_logScroll = g_logLineCount - 20;
    if (g_logScroll < 0) g_logScroll = 0;
}

static void reload_logs(void)
{
    DWORD len = 0;
    memset(g_logBuf, 0, 16);
    if (g_logMode == 0)
    {
        JG_ReadDebugLog(g_logBuf, MAX_LOG_BUF, &len);
    }
    else
    {
        const char* cands[6] = {
            "C:/wifi_stage2.log", "D:/wifi_stage2.log", "E:/wifi_stage2.log",
            "F:/wifi_stage2.log", "G:/wifi_stage2.log", "H:/wifi_stage2.log"
        };
        for (int i = 0; i < 6; i++)
        {
            HANDLE h = CreateFileA(cands[i], GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
            if (h != INVALID_HANDLE_VALUE)
            {
                DWORD sz = GetFileSize(h, 0);
                if (sz > MAX_LOG_BUF - 1) sz = MAX_LOG_BUF - 1;
                if (sz > 0) ReadFile(h, g_logBuf, sz, &len, 0);
                CloseHandle(h);
                break;
            }
        }
    }
    parse_log_lines(len);
    if (g_logLineCount > 20) g_logScroll = g_logLineCount - 20;
}

static void sample_stats(void)
{
    DWORD now = GetTickCount();
    JG_GetSystemStats(&g_stats);
    if (g_prevTick != 0 && now > g_prevTick)
    {
        DWORD dt = now - g_prevTick;
        DWORD dRx = (g_stats.netRxBytes >= g_prevRx) ? (g_stats.netRxBytes - g_prevRx) : 0;
        DWORD dTx = (g_stats.netTxBytes >= g_prevTx) ? (g_stats.netTxBytes - g_prevTx) : 0;
        g_rxKbps = (DWORD)(((QWORD)dRx * 1000ULL) / ((QWORD)dt * 1024ULL));
        g_txKbps = (DWORD)(((QWORD)dTx * 1000ULL) / ((QWORD)dt * 1024ULL));
    }
    g_prevTick = now;
    g_prevRx = g_stats.netRxBytes;
    g_prevTx = g_stats.netTxBytes;

    g_cpuHist[g_histPos] = (int)g_stats.cpuLoadPct;
    g_netHist[g_histPos] = (int)(g_rxKbps + g_txKbps);
    g_histPos = (g_histPos + 1) % HIST_LEN;

    if (g_tab == 1)
        g_taskCount = JG_EnumTasks(g_tasks, MAX_TASKS);
}

static void draw_graph(HDC dc, int x1, int y1, int x2, int y2, const int* data, int maxVal, DWORD col)
{
    fill_box(dc, x1, y1, x2, y2, RGB_W32(10, 15, 28));
    draw_border(dc, x1, y1, x2, y2, RGB_W32(45, 65, 102));
    int w = x2 - x1 - 4;
    int h = y2 - y1 - 4;
    if (w <= 4 || h <= 4 || maxVal <= 0) return;

    for (int g = 1; g < 4; g++)
    {
        int gy = y1 + 2 + (h * g) / 4;
        HGDIOBJ pen = CreatePen(0, 1, RGB_W32(22, 34, 56));
        SelectObject(dc, pen);
        MoveToEx(dc, x1 + 2, gy, 0); LineTo(dc, x2 - 2, gy);
        DeleteObject(pen);
    }

    int barW = w / HIST_LEN;
    if (barW < 2) barW = 2;
    for (int i = 0; i < HIST_LEN; i++)
    {
        int idx = (g_histPos + i) % HIST_LEN;
        int v = data[idx];
        if (v < 0) v = 0;
        if (v > maxVal) v = maxVal;
        int bh = (v * h) / maxVal;
        if (bh > 0)
        {
            int bx = x1 + 2 + (i * w) / HIST_LEN;
            fill_box(dc, bx, y2 - 2 - bh, bx + barW - 1, y2 - 2, col);
        }
    }
}

static void paint_all(void)
{
    if (!g_hwnd || !g_memDC) return;
    HDC dc = g_memDC;
    RECT cr;
    if (GetClientRect(g_hwnd, &cr))
    {
        int nw = cr.right - cr.left, nh = cr.bottom - cr.top;
        if (nw >= 400 && nh >= 300 && (nw != g_cw || nh != g_ch))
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
    DWORD cardBg = RGB_W32(22, 33, 56);
    DWORD border = RGB_W32(52, 74, 112);
    DWORD fg = RGB_W32(236, 242, 250);
    DWORD muted = RGB_W32(148, 168, 198);
    DWORD accent = RGB_W32(56, 189, 248);
    DWORD green = RGB_W32(74, 222, 128);

    fill_box(dc, 0, 0, g_cw, g_ch, bg);
    fill_box(dc, 0, 0, g_cw, 42, RGB_W32(12, 18, 34));
    draw_border(dc, 0, 41, g_cw, 42, border);

    const char* tnames[3] = { "Performance & Net", "Tasks", "Logs (Debug/WiFi)" };
    int tx = 10;
    for (int i = 0; i < 3; i++)
    {
        int tw = (int)strlen(tnames[i]) * 8 + 24;
        g_rcTab[i].left = tx; g_rcTab[i].top = 8; g_rcTab[i].right = tx + tw; g_rcTab[i].bottom = 36;
        draw_btn(dc, &g_rcTab[i], tnames[i],
                 g_tab == i ? accent : cardBg,
                 g_tab == i ? RGB_W32(12, 18, 34) : fg,
                 g_tab == i ? accent : border);
        tx += tw + 8;
    }

    char upBuf[48];
    DWORD sec = g_stats.uptimeMs / 1000U;
    snprintf(upBuf, sizeof(upBuf), "Up %u:%02u:%02u | %u CPU | %s",
             sec / 3600U, (sec / 60U) % 60U, sec % 60U,
             g_stats.cpuCount, g_stats.imeKorean ? "KR" : "EN");
    draw_str(dc, g_cw - 245, 14, upBuf, 30, muted);

    if (g_tab == 0)
    {
        /* CPU Card */
        fill_box(dc, 12, 54, g_cw - 12, 186, cardBg);
        draw_border(dc, 12, 54, g_cw - 12, 186, border);
        char cbuf[96];
        snprintf(cbuf, sizeof(cbuf), "CPU Usage: %u%%  (%u cores, %u tasks)",
                 g_stats.cpuLoadPct, g_stats.cpuCount, g_stats.taskCount);
        draw_str(dc, 24, 62, cbuf, 80, accent);
        draw_graph(dc, 24, 84, g_cw - 24, 174, g_cpuHist, 100, accent);

        /* RAM Card */
        fill_box(dc, 12, 198, g_cw - 12, 266, cardBg);
        draw_border(dc, 12, 198, g_cw - 12, 266, border);
        DWORD totMB = (DWORD)(g_stats.memTotalBytes / (1024ULL * 1024ULL));
        DWORD usdMB = (DWORD)(g_stats.memUsedBytes  / (1024ULL * 1024ULL));
        DWORD freMB = (DWORD)(g_stats.memFreeBytes  / (1024ULL * 1024ULL));
        int pct = totMB > 0 ? (int)((usdMB * 100U) / totMB) : 0;
        char mbuf[96];
        snprintf(mbuf, sizeof(mbuf), "Memory: %u MB used / %u MB total (%u MB free, %d%%)",
                 usdMB, totMB, freMB, pct);
        draw_str(dc, 24, 206, mbuf, 84, fg);
        int bw = g_cw - 48;
        fill_box(dc, 24, 230, 24 + bw, 250, RGB_W32(10, 15, 28));
        fill_box(dc, 24, 230, 24 + (bw * pct) / 100, 250, RGB_W32(168, 85, 247));
        draw_border(dc, 24, 230, 24 + bw, 250, border);

        /* Network Speed Card */
        fill_box(dc, 12, 278, g_cw - 12, g_ch - 14, cardBg);
        draw_border(dc, 12, 278, g_cw - 12, g_ch - 14, border);
        BYTE* ipb = (BYTE*)&g_stats.netIp;
        char nbuf[128];
        snprintf(nbuf, sizeof(nbuf), "Net [%s]: %s %u.%u.%u.%u | RX: %u KB/s | TX: %u KB/s",
                 g_stats.netIfName[0] ? g_stats.netIfName : "none",
                 g_stats.netLinkUp ? "UP" : "DOWN",
                 (DWORD)ipb[0], (DWORD)ipb[1], (DWORD)ipb[2], (DWORD)ipb[3],
                 g_rxKbps, g_txKbps);
        draw_str(dc, 24, 286, nbuf, 88, green);

        int maxNet = 100;
        for (int i = 0; i < HIST_LEN; i++) if (g_netHist[i] > maxNet) maxNet = g_netHist[i];
        maxNet = ((maxNet + 99) / 100) * 100;
        draw_graph(dc, 24, 308, g_cw - 24, g_ch - 50, g_netHist, maxNet, green);

        char tbuf[96];
        snprintf(tbuf, sizeof(tbuf), "Total RX: %u KB | Total TX: %u KB | Scale: %d KB/s | Audio: %d%%%s",
                 g_stats.netRxBytes / 1024U, g_stats.netTxBytes / 1024U, maxNet,
                 g_stats.audioVol, g_stats.audioMuted ? " (Muted)" : "");
        draw_str(dc, 24, g_ch - 40, tbuf, 88, muted);
    }
    else if (g_tab == 1)
    {
        draw_str(dc, 16, 52, "TASK ID            CORE  PRIO  TYPE      STACK(KB)  MEM(KB)", 70, accent);
        draw_border(dc, 12, 70, g_cw - 12, 71, border);
        int maxRows = (g_ch - 122) / 20;
        for (int r = 0; r < maxRows && (g_taskScroll + r) < g_taskCount; r++)
        {
            int idx = g_taskScroll + r;
            const JG_TASK_INFO* t = &g_tasks[idx];
            int y = 76 + r * 20;
            if (idx == g_selTask) fill_box(dc, 12, y, g_cw - 12, y + 19, RGB_W32(36, 58, 96));
            const char* kind = (t->flags & 0x0800000000000000ULL) ? "IDLE"
                             : (t->flags & 0x1000000000000000ULL) ? "THREAD"
                             : "PROCESS";
            char row[100];
            snprintf(row, sizeof(row), "0x%016llX  %2u    %2u   %-8s   %5llu     %5llu%s",
                     t->taskId, (DWORD)t->coreId, (DWORD)t->priority, kind,
                     t->stackSize / 1024ULL, t->memSize / 1024ULL,
                     t->isCurrent ? " *" : "");
            draw_str(dc, 16, y + 2, row, 88, t->isCurrent ? green : fg);
        }
        g_rcKillBtn.left = g_cw - 140; g_rcKillBtn.top = g_ch - 40;
        g_rcKillBtn.right = g_cw - 14; g_rcKillBtn.bottom = g_ch - 12;
        draw_btn(dc, &g_rcKillBtn, "End Task", RGB_W32(185, 28, 28), fg, RGB_W32(239, 68, 68));
        char sbuf[64];
        snprintf(sbuf, sizeof(sbuf), "Total tasks: %d  (Click row, then End Task)", g_taskCount);
        draw_str(dc, 16, g_ch - 34, sbuf, 60, muted);
    }
    else
    {
        g_rcLogKern.left = 12;  g_rcLogKern.top = 50; g_rcLogKern.right = 152; g_rcLogKern.bottom = 76;
        g_rcLogWifi.left = 160; g_rcLogWifi.top = 50; g_rcLogWifi.right = 310; g_rcLogWifi.bottom = 76;
        g_rcLogRef.left  = g_cw - 110; g_rcLogRef.top = 50; g_rcLogRef.right = g_cw - 12; g_rcLogRef.bottom = 76;
        draw_btn(dc, &g_rcLogKern, "JGOSDBG.LOG", g_logMode == 0 ? accent : cardBg, g_logMode == 0 ? RGB_W32(12,18,34) : fg, border);
        draw_btn(dc, &g_rcLogWifi, "wifi_stage2.log", g_logMode == 1 ? accent : cardBg, g_logMode == 1 ? RGB_W32(12,18,34) : fg, border);
        draw_btn(dc, &g_rcLogRef,  "Refresh", cardBg, fg, border);

        fill_box(dc, 12, 84, g_cw - 12, g_ch - 14, RGB_W32(10, 14, 24));
        draw_border(dc, 12, 84, g_cw - 12, g_ch - 14, border);
        int maxRows = (g_ch - 108) / 16;
        int maxChars = (g_cw - 36) / 8;
        if (g_logLineCount == 0)
            draw_str(dc, 20, 96, "(No log entries yet)", 40, muted);
        for (int r = 0; r < maxRows && (g_logScroll + r) < g_logLineCount; r++)
        {
            draw_str(dc, 18, 88 + r * 16, g_logLines[g_logScroll + r], maxChars, fg);
        }
    }

    HDC hdc = GetDC(g_hwnd);
    if (hdc) { BitBlt(hdc, 0, 0, g_cw, g_ch, dc, 0, 0, SRCCOPY); ReleaseDC(g_hwnd, hdc); }
}

static LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CREATE)
    {
        g_hwnd = hwnd;
        HDC sc = GetDC(hwnd);
        g_memDC = CreateCompatibleDC(sc);
        g_memBmp = CreateCompatibleBitmap(sc, g_cw, g_ch);
        ReleaseDC(hwnd, sc);
        SelectObject(g_memDC, g_memBmp);
        sample_stats();
        reload_logs();
        SetTimer(hwnd, 1, 500, 0);
        paint_all();
        return 0;
    }
    if (msg == WM_TIMER)
    {
        sample_stats();
        paint_all();
        return 0;
    }
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps; HDC hdc = BeginPaint(hwnd, &ps);
        BitBlt(hdc, 0, 0, g_cw, g_ch, g_memDC, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_LBUTTONDOWN)
    {
        int mx = (int)(lp & 0xFFFF), my = (int)((lp >> 16) & 0xFFFF);
        for (int i = 0; i < 3; i++)
        {
            if (pt_in(&g_rcTab[i], mx, my))
            {
                g_tab = i;
                if (i == 1) g_taskCount = JG_EnumTasks(g_tasks, MAX_TASKS);
                if (i == 2) reload_logs();
                paint_all();
                return 0;
            }
        }
        if (g_tab == 1)
        {
            if (pt_in(&g_rcKillBtn, mx, my) && g_selTask >= 0 && g_selTask < g_taskCount)
            {
                if (!g_tasks[g_selTask].isCurrent)
                    JG_KillTask(g_tasks[g_selTask].taskId);
                g_taskCount = JG_EnumTasks(g_tasks, MAX_TASKS);
                g_selTask = -1;
                paint_all();
                return 0;
            }
            if (my >= 76 && my < g_ch - 48)
            {
                int idx = g_taskScroll + (my - 76) / 20;
                if (idx >= 0 && idx < g_taskCount) g_selTask = idx;
                paint_all();
                return 0;
            }
        }
        else if (g_tab == 2)
        {
            if (pt_in(&g_rcLogKern, mx, my)) { g_logMode = 0; reload_logs(); paint_all(); return 0; }
            if (pt_in(&g_rcLogWifi, mx, my)) { g_logMode = 1; reload_logs(); paint_all(); return 0; }
            if (pt_in(&g_rcLogRef, mx, my))  { reload_logs(); paint_all(); return 0; }
        }
        return 0;
    }
    if (msg == WM_MOUSEWHEEL)
    {
        int delta = (int)(short)((wp >> 16) & 0xFFFF);
        int step = (delta > 0) ? -3 : 3;
        if (g_tab == 1)
        {
            g_taskScroll += step;
            if (g_taskScroll < 0) g_taskScroll = 0;
            if (g_taskScroll >= g_taskCount) g_taskScroll = (g_taskCount > 0) ? g_taskCount - 1 : 0;
        }
        else if (g_tab == 2)
        {
            g_logScroll += step;
            if (g_logScroll < 0) g_logScroll = 0;
            if (g_logScroll >= g_logLineCount) g_logScroll = (g_logLineCount > 0) ? g_logLineCount - 1 : 0;
        }
        paint_all();
        return 0;
    }
    if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int WinMain(HINSTANCE hInst, HINSTANCE hPrev, char* lpCmd, int nShow)
{
    (void)hPrev; (void)lpCmd; (void)nShow;
    WNDCLASSA wc; memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = "JGTaskMgr";
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowExA(0, "JGTaskMgr", "JG OS Task Manager & Logs",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, WIN_W, WIN_H, 0, 0, hInst, 0);
    if (!hwnd) return 1;
    ShowWindow(hwnd, 1);
    UpdateWindow(hwnd);
    MSG msg;
    while (GetMessageA(&msg, 0, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return 0;
}

void WinMainCRTStartup(void)
{
    WinMain(GetModuleHandleA(0), 0, "", 1);
}
