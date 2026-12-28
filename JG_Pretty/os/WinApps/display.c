/*
 * display.c - JG OS Display Resolution & Scaling Manager (Standalone Win64 PE .exe)
 *
 * Launched from the Desktop "Display" quick-launch card (WinApps/display.exe).
 * Two pages: the resolution, and the monitors (one, duplicate, extend, rotate).
 * Uses the kernel bridge JG_GetDisplayInfo(), JG_GetDisplayLayout() and JG_SetDisplayLayout().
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

#define WM_CREATE           0x0001
#define WM_DESTROY          0x0002
#define WM_PAINT            0x000F
#define WM_KEYDOWN          0x0100
#define WM_LBUTTONDOWN      0x0201
#define WM_TIMER            0x0113
#define WS_OVERLAPPEDWINDOW 0x00CF0000U
#define WS_VISIBLE          0x10000000U
#define CW_USEDEFAULT       ((int)0x80000000)
#define SRCCOPY             0x00CC0020U
#define TRANSPARENT         1
#define VK_TAB              0x09
#define VK_RETURN           0x0D
#define VK_ESCAPE           0x1B
#define VK_UP               0x26
#define VK_DOWN             0x28
#define VK_LEFT             0x25
#define VK_RIGHT            0x27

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
DLLIMP QWORD   SetTimer(HWND hwnd, QWORD id, UINT ms, void* fn);
DLLIMP int     KillTimer(HWND hwnd, QWORD id);
DLLIMP int     DestroyWindow(HWND hwnd);

DLLIMP HDC     CreateCompatibleDC(HDC hdc);
DLLIMP HBITMAP CreateCompatibleBitmap(HDC hdc, int cx, int cy);
DLLIMP HGDIOBJ SelectObject(HDC hdc, HGDIOBJ obj);
DLLIMP int     DeleteObject(HGDIOBJ obj);
DLLIMP int     DeleteDC(HDC hdc);
DLLIMP int     BitBlt(HDC dst, int x, int y, int cx, int cy, HDC src, int x1, int y1, DWORD rop);
DLLIMP HBRUSH  CreateSolidBrush(DWORD col);
DLLIMP HGDIOBJ CreatePen(int style, int width, DWORD col);
DLLIMP DWORD   SetTextColor(HDC hdc, DWORD col);
DLLIMP int     SetBkMode(HDC hdc, int mode);
DLLIMP int     TextOutA(HDC hdc, int x, int y, const char* str, int len);
DLLIMP int     MoveToEx(HDC hdc, int x, int y, POINT* prev);
DLLIMP int     LineTo(HDC hdc, int x, int y);

DLLIMP int     JG_GetDisplayInfo(int* outCurW, int* outCurH, int* outPhysW, int* outPhysH, int* outBpp);
DLLIMP int     JG_GetDisplayLayout(int* v, int count);
DLLIMP int     JG_SetDisplayLayout(const int* v, int save);
DLLIMP int     JG_IdentifyDisplays(void);
DLLIMP void    ExitProcess(UINT code);

DLLIMP void*   memset(void* d, int v, size_t n);
DLLIMP void*   memcpy(void* d, const void* s, size_t n);
DLLIMP size_t  strlen(const char* s);
DLLIMP int     snprintf(char* buf, size_t cap, const char* fmt, ...);

#define WIN_W    580
#define WIN_H    440
#define CLI_W    576
#define CLI_H    410
#define CHAR_W   8
#define CHAR_H   16

typedef struct {
    int         w, h;
    const char* tag;
    const char* desc;
} RES_PRESET;

#define PRESET_COUNT 8
static RES_PRESET g_presets[PRESET_COUNT] = {
    {    0,    0, "모니터 기본 크기",  "가장 선명함" },
    {  800,  600, "SVGA (큰 글자)",    "4:3" },
    { 1024,  768, "XGA",               "4:3" },
    { 1280,  720, "HD 720p",           "16:9" },
    { 1280,  800, "WXGA",              "16:10 노트북" },
    { 1440,  900, "WXGA+",             "16:10" },
    { 1600,  900, "HD+",               "16:9" },
    { 1920, 1080, "Full HD 1080p",     "16:9 넓은 화면" }
};

static HWND    g_hwnd = 0;
static HDC     g_memDC = 0;
static HBITMAP g_memBmp = 0;

static int  g_curW = 1280, g_curH = 1024;
static int  g_physW = 1280, g_physH = 1024, g_bpp = 32;
static int  g_sel = 0;
static char g_status[120] = "해상도를 고르고 [적용]을 누르세요";

static RECT g_rcCard[PRESET_COUNT];
static RECT g_rcApply, g_rcNative, g_rcClose;

/* v[] of JG_GetDisplayLayout: 0 monitors, 1 mode, 2 side, 3 4 rotation, 5 main, 6 7 resolution,
   8 9 size of the first, 10 11 size of the second, 12 how the second one gets its picture */
enum { V_COUNT, V_MODE, V_SIDE, V_ROT1, V_ROT2, V_MAIN, V_W, V_H, V_W1, V_H1, V_W2, V_H2, V_KIND, V_SIZE };
enum { MODE_FIRST, MODE_DUPLICATE, MODE_EXTEND, MODE_SECOND };
#define CONFIRM_SECONDS 15
static int  g_now[V_SIZE];          /* in use */
static int  g_new[V_SIZE];          /* chosen on the page */
static int  g_old[V_SIZE];          /* to go back to */
static int  g_page = 0;             /* 0 resolution, 1 monitors */
static int  g_confirm = 0;          /* seconds left to keep the new layout, 0: nothing to confirm */
static RECT g_rcTab[2], g_rcMonitor[2];
#define ROWS 5
static const char* const g_rowName[ROWS] = { "화면", "2번의 자리", "주 모니터", "1번 회전", "2번 회전" };
static const int g_rowValue[ROWS] = { V_MODE, V_SIDE, V_MAIN, V_ROT1, V_ROT2 };
static const char* const g_rowText[ROWS][4] = {
    { "1번만", "복사", "확장", "2번만" }, { "오른쪽", "왼쪽", "위", "아래" }, { "1번", "2번", 0, 0 },
    { "안 돌림", "90도", "180도", "270도" }, { "안 돌림", "90도", "180도", "270도" } };
static RECT g_rcRow[ROWS][4];

static void set_rc(RECT* r, int l, int t, int ri, int b) { r->left = l; r->top = t; r->right = ri; r->bottom = b; }
static int  pt_in(const RECT* r, int x, int y) { return (x >= r->left && x < r->right && y >= r->top && y < r->bottom); }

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
    if (!s || !s[0]) return;
    int len = (int)strlen(s);
    if (len > maxC) len = maxC;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, col);
    TextOutA(dc, x, y, s, len);
}

/* a Korean letter has three bytes and is as wide as two others */
static int text_w(const char* s)
{
    int w = 0;
    for (; *s; s++) if (((BYTE)*s & 0xC0) != 0x80) w += ((BYTE)*s & 0x80) ? CHAR_W * 2 : CHAR_W;
    return w;
}

static void draw_btn(HDC dc, const RECT* r, const char* lbl, DWORD bg, DWORD fg, DWORD bdr)
{
    int x1 = r->left, y1 = r->top, x2 = r->right, y2 = r->bottom;
    fill_box(dc, x1 + 1, y1, x2 - 1, y2, bg);
    fill_box(dc, x1, y1 + 1, x2, y2 - 1, bg);
    draw_border(dc, x1, y1, x2, y2, bdr);
    if (x2 - x1 > 6 && y2 - y1 > 4)
    {
        HGDIOBJ pen = CreatePen(0, 1, RGB_W32(104, 146, 206));
        SelectObject(dc, pen);
        MoveToEx(dc, x1 + 2, y1 + 1, 0); LineTo(dc, x2 - 2, y1 + 1);
        DeleteObject(pen);
    }
    int tx = r->left + ((r->right - r->left) - text_w(lbl)) / 2;
    int ty = r->top + ((r->bottom - r->top) - CHAR_H) / 2;
    draw_str(dc, tx, ty, lbl, 90, fg);
}

static int main_monitor(const int* v) { return v[V_MODE] == MODE_FIRST ? 0 : v[V_MODE] == MODE_SECOND ? 1 : v[V_MAIN]; }

static void refresh_display_info(void)
{
    int w, h;
    JG_GetDisplayInfo(&g_curW, &g_curH, &w, &h, &g_bpp);
    if (!JG_GetDisplayLayout(g_now, V_SIZE)) { memset(g_now, 0, sizeof(g_now)); g_now[V_COUNT] = 1; g_now[V_W1] = w; g_now[V_H1] = h; }
    int m = main_monitor(g_now);
    g_physW = g_now[m ? V_W2 : V_W1];
    g_physH = g_now[m ? V_H2 : V_H1];
    g_curW = g_now[V_W] ? g_now[V_W] : g_physW;
    g_curH = g_now[V_H] ? g_now[V_H] : g_physH;
    memcpy(g_new, g_now, sizeof(g_new));
    g_presets[0].w = g_physW;
    g_presets[0].h = g_physH;
    g_sel = 0;
    for (int i = 0; i < PRESET_COUNT; i++)
    {
        if (g_presets[i].w == g_curW && g_presets[i].h == g_curH) { g_sel = i; break; }
    }
}

static void apply_selected_resolution(void)
{
    int tw = g_presets[g_sel].w;
    int th = g_presets[g_sel].h;
    int v[V_SIZE];
    if (tw <= 0 || th <= 0) return;
    memcpy(v, g_now, sizeof(v));
    v[V_W] = g_sel ? tw : 0;
    v[V_H] = g_sel ? th : 0;
    if (JG_SetDisplayLayout(v, 1))
    {
        refresh_display_info();
        snprintf(g_status, sizeof(g_status), "%d x %d로 바꾸었습니다", g_curW, g_curH);
    }
    else
    {
        snprintf(g_status, sizeof(g_status), "%d x %d로 바꾸지 못했습니다", tw, th);
    }
}

/* ---- the monitors ---- */
static int row_enabled(int row)
{
    int two = g_now[V_COUNT] > 1, mode = g_new[V_MODE];
    if (row == 0) return two;
    if (row == 1) return two && mode == MODE_EXTEND;
    if (row == 2) return two && (mode == MODE_EXTEND || mode == MODE_DUPLICATE);
    if (row == 3) return !two || mode != MODE_SECOND;
    return two && mode != MODE_FIRST;
}

/* the seven chosen values are the same? */
static int same_layout(const int* a, const int* b)
{
    for (int i = V_MODE; i <= V_H; i++) if (a[i] != b[i]) return 0;
    return 1;
}

static void apply_layout(void)
{
    if (same_layout(g_new, g_now)) { snprintf(g_status, sizeof(g_status), "바뀐 것이 없습니다"); return; }
    memcpy(g_old, g_now, sizeof(g_old));
    /* a resolution chosen for the other monitor does not fit this one */
    if (main_monitor(g_new) != main_monitor(g_now)) g_new[V_W] = g_new[V_H] = 0;
    if (!JG_SetDisplayLayout(g_new, 0))
    {
        snprintf(g_status, sizeof(g_status), "이 배치로 바꾸지 못했습니다");
        return;
    }
    refresh_display_info();
    g_confirm = CONFIRM_SECONDS;
    SetTimer(g_hwnd, 1, 1000, 0);
}

static void end_confirm(int keep)
{
    KillTimer(g_hwnd, 1);
    g_confirm = 0;
    if (keep)
    {
        JG_SetDisplayLayout(g_now, 1);
        snprintf(g_status, sizeof(g_status), "이 배치를 저장했습니다. 다음에 켤 때도 씁니다");
    }
    else
    {
        JG_SetDisplayLayout(g_old, 0);
        snprintf(g_status, sizeof(g_status), "예전 배치로 되돌렸습니다");
    }
    refresh_display_info();
}

static void compose_monitors(HDC dc, DWORD bgCard, DWORD bgSel, DWORD bdr, DWORD accent, DWORD green, DWORD txtW, DWORD txtM)
{
    /* the monitors as they will stand */
    int two = g_now[V_COUNT] > 1, mode = g_new[V_MODE], m = main_monitor(g_new), o = 1 - m;
    int w[2], h[2], x[2] = { 0, 0 }, y[2] = { 0, 0 };
    for (int i = 0; i < 2; i++)
    {
        int turned = g_new[V_ROT1 + i] & 1;
        w[i] = g_now[(i ? V_W2 : V_W1) + turned];
        h[i] = g_now[(i ? V_H2 : V_H1) - turned];
    }
    if (g_new[V_W] && m == main_monitor(g_now)) { int t = g_new[V_ROT1 + m] & 1; w[m] = g_new[V_W + t]; h[m] = g_new[V_H - t]; }
    int side = mode == MODE_EXTEND ? g_new[V_SIDE] : 0;
    if (side == 0) x[o] = w[m] + (mode == MODE_EXTEND ? 0 : w[m] / 10);
    if (side == 1) x[o] = -w[o];
    if (side == 2) y[o] = -h[o];
    if (side == 3) y[o] = h[m];
    int l = 0, t = 0, r = w[m], b = h[m];
    if (two)
    {
        if (x[o] < l) l = x[o];
        if (y[o] < t) t = y[o];
        if (x[o] + w[o] > r) r = x[o] + w[o];
        if (y[o] + h[o] > b) b = y[o] + h[o];
    }
    fill_box(dc, 12, 44, CLI_W - 12, 172, RGB_W32(22, 36, 64));
    draw_border(dc, 12, 44, CLI_W - 12, 172, bdr);
    int k = (r - l) * 116 > (b - t) * 528 ? (r - l) * 1000 / 528 : (b - t) * 1000 / 116;
    if (k < 1) k = 1;
    int left = 12 + (552 - (r - l) * 1000 / k) / 2, top = 44 + (128 - (b - t) * 1000 / k) / 2;
    for (int i = 0; i < 2; i++)
    {
        set_rc(&g_rcMonitor[i], 0, 0, 0, 0);
        if (i && !two) break;
        int on = !two || mode == MODE_DUPLICATE || mode == MODE_EXTEND || i == m;
        RECT* q = &g_rcMonitor[i];
        set_rc(q, left + (x[i] - l) * 1000 / k + 1, top + (y[i] - t) * 1000 / k + 1,
               left + (x[i] + w[i] - l) * 1000 / k - 1, top + (y[i] + h[i] - t) * 1000 / k - 1);
        fill_box(dc, q->left, q->top, q->right, q->bottom, on ? bgSel : RGB_W32(18, 24, 36));
        draw_border(dc, q->left, q->top, q->right, q->bottom, on ? (i == m ? green : accent) : bdr);
        char name[48];
        int cx = (q->left + q->right) / 2, cy = (q->top + q->bottom) / 2;
        snprintf(name, sizeof(name), "%d", i + 1);
        draw_str(dc, cx - 4, cy - (q->bottom - q->top > 36 ? 16 : 8), name, 4, on ? txtW : txtM);
        snprintf(name, sizeof(name), "%dx%d", w[i], h[i]);
        if (q->bottom - q->top > 36 && text_w(name) < q->right - q->left - 4)
            draw_str(dc, cx - text_w(name) / 2, cy, name, 40, txtM);
        /* the edge that is the top of the monitor, when it stands turned */
        int turn = g_new[V_ROT1 + i];
        if (turn == 1) fill_box(dc, q->left + 1, q->top + 1, q->left + 4, q->bottom - 1, txtM);
        if (turn == 2) fill_box(dc, q->left + 1, q->bottom - 4, q->right - 1, q->bottom - 1, txtM);
        if (turn == 3) fill_box(dc, q->right - 4, q->top + 1, q->right - 1, q->bottom - 1, txtM);
    }

    for (int row = 0; row < ROWS; row++)
    {
        int yy = 180 + row * 31, on = row_enabled(row);
        const char* name = row == 1 && m ? "1번의 자리" : g_rowName[row];
        draw_str(dc, 16, yy + 5, name, 40, on ? txtW : bdr);
        for (int i = 0; i < 4; i++)
        {
            RECT* q = &g_rcRow[row][i];
            set_rc(q, 0, 0, 0, 0);
            if (!g_rowText[row][i]) continue;
            set_rc(q, 120 + i * 112, yy, 120 + i * 112 + 106, yy + 26);
            int sel = on && g_new[g_rowValue[row]] == i;
            draw_btn(dc, q, g_rowText[row][i], sel ? bgSel : bgCard, on ? (sel ? green : txtW) : bdr, sel ? accent : bdr);
        }
    }
}

static void compose_ui(void)
{
    HDC dc = g_memDC;
    if (!dc) return;

    DWORD bgMain = RGB_W32(15, 23, 42);
    DWORD bgCard = RGB_W32(26, 38, 62);
    DWORD bgSel  = RGB_W32(30, 64, 118);
    DWORD bdr    = RGB_W32(62, 90, 134);
    DWORD accent = RGB_W32(56, 189, 248);
    DWORD green  = RGB_W32(74, 222, 128);
    DWORD txtW   = RGB_W32(242, 248, 255);
    DWORD txtM   = RGB_W32(154, 178, 208);
    char line[128];

    fill_box(dc, 0, 0, CLI_W, CLI_H, bgMain);
    for (int i = 0; i < 2; i++)
    {
        set_rc(&g_rcTab[i], 12 + i * 140, 8, 12 + i * 140 + 134, 38);
        draw_btn(dc, &g_rcTab[i], i ? "모니터 배치" : "해상도", i == g_page ? bgSel : bgCard, i == g_page ? green : txtW, i == g_page ? accent : bdr);
    }
    snprintf(line, sizeof(line), "모니터 %d대  지금 %dx%d", g_now[V_COUNT], g_curW, g_curH);
    draw_str(dc, CLI_W - 14 - text_w(line), 15, line, 90, txtM);

    int btnY1 = CLI_H - 64, btnY2 = CLI_H - 34;
    set_rc(&g_rcApply,  12,        btnY1, 200,        btnY2);
    set_rc(&g_rcNative, 212,       btnY1, 384,        btnY2);
    set_rc(&g_rcClose,  CLI_W-120, btnY1, CLI_W - 12, btnY2);
    if (g_page)
    {
        compose_monitors(dc, bgCard, bgSel, bdr, accent, green, txtW, txtM);
    }
    else
    {
        /* 2x4 Resolution Preset Grid */
        int cardW = 268, cardH = 62, gapX = 16, gapY = 10;
        int startX = 12, startY = 50;
        for (int i = 0; i < PRESET_COUNT; i++)
        {
            int x1 = startX + (i & 1) * (cardW + gapX);
            int y1 = startY + (i >> 1) * (cardH + gapY);
            int x2 = x1 + cardW;
            int y2 = y1 + cardH;
            set_rc(&g_rcCard[i], x1, y1, x2, y2);

            int isCur = (g_presets[i].w == g_curW && g_presets[i].h == g_curH);
            int isSel = (i == g_sel);
            fill_box(dc, x1, y1, x2, y2, isSel ? bgSel : bgCard);
            draw_border(dc, x1, y1, x2, y2, isSel ? accent : (isCur ? green : bdr));
            if (isSel) fill_box(dc, x1 + 1, y1 + 1, x1 + 5, y2 - 1, accent);

            snprintf(line, sizeof(line), "%d x %d%s", g_presets[i].w, g_presets[i].h, isCur ? "  [사용 중]" : "");
            draw_str(dc, x1 + 12, y1 + 7, line, 60, isCur ? green : txtW);
            draw_str(dc, x1 + 12, y1 + 25, g_presets[i].tag, 60, accent);
            draw_str(dc, x1 + 12, y1 + 42, g_presets[i].desc, 60, txtM);
        }
    }

    /* Action Buttons */
    if (g_confirm)
    {
        fill_box(dc, 0, btnY1 - 6, CLI_W, CLI_H, RGB_W32(92, 64, 16));
        draw_btn(dc, &g_rcApply,  "이대로 쓰기", RGB_W32(22, 163, 74), txtW, green);
        draw_btn(dc, &g_rcNative, "되돌리기",    RGB_W32(180, 60, 50), txtW, bdr);
        snprintf(line, sizeof(line), "화면이 잘 보이면 [이대로 쓰기]를 누르세요. %d초 뒤에 되돌립니다.", g_confirm);
        draw_str(dc, 12, CLI_H - 22, line, 120, txtW);
        return;
    }
    draw_btn(dc, &g_rcApply,  "적용", RGB_W32(22, 163, 74),  txtW, green);
    draw_btn(dc, &g_rcNative, g_page ? "번호 보기" : "모니터 기본 크기", RGB_W32(34, 118, 214), txtW, accent);
    draw_btn(dc, &g_rcClose,  "닫기", bgCard,                txtW, bdr);

    /* Status Bar */
    fill_box(dc, 0, CLI_H - 24, CLI_W, CLI_H, RGB_W32(18, 28, 48));
    draw_str(dc, 12, CLI_H - 20, g_status, 118, txtM);
}

static const char* page_hint(void)
{
    if (!g_page) return "해상도를 고르고 [적용]을 누르세요";
    if (g_now[V_COUNT] < 2) return "두 번째 모니터를 찾지 못했습니다. 연결한 채로 PC를 다시 켜 보세요";
    return "배치를 고르고 [적용]을 누르세요";
}

static void show_page(int page)
{
    g_page = page;
    memcpy(g_new, g_now, sizeof(g_new));
    snprintf(g_status, sizeof(g_status), "%s", page_hint());
}

static void repaint(void)
{
    compose_ui();
    InvalidateRect(g_hwnd, 0, 0);
    UpdateWindow(g_hwnd);
}

static LRESULT DisplayWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CREATE)
    {
        g_hwnd = hwnd;
        g_memDC = CreateCompatibleDC(0);
        g_memBmp = CreateCompatibleBitmap(0, CLI_W, CLI_H);
        SelectObject(g_memDC, g_memBmp);
        refresh_display_info();
        compose_ui();
        return 0;
    }
    else if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps; HDC hdc = BeginPaint(hwnd, &ps);
        BitBlt(hdc, 0, 0, CLI_W, CLI_H, g_memDC, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    else if (msg == WM_LBUTTONDOWN)
    {
        int mx = (int)(lp & 0xFFFF), my = (int)((lp >> 16) & 0xFFFF);
        if (g_confirm)
        {
            if (pt_in(&g_rcApply, mx, my)) { end_confirm(1); repaint(); }
            else if (pt_in(&g_rcNative, mx, my)) { end_confirm(0); repaint(); }
            return 0;
        }
        for (int i = 0; i < 2; i++)
            if (pt_in(&g_rcTab[i], mx, my)) { show_page(i); repaint(); return 0; }
        if (pt_in(&g_rcClose, mx, my))  { DestroyWindow(hwnd); return 0; }
        if (g_page)
        {
            for (int row = 0; row < ROWS; row++)
                for (int i = 0; i < 4; i++)
                    if (row_enabled(row) && pt_in(&g_rcRow[row][i], mx, my))
                    {
                        g_new[g_rowValue[row]] = i;
                        /* one picture cannot fit a standing and a lying monitor */
                        snprintf(g_status, sizeof(g_status), "%s",
                                 g_new[V_MODE] == MODE_DUPLICATE && ((g_new[V_ROT1] ^ g_new[V_ROT2]) & 1)
                                 ? "복사는 그림을 늘려서 채웁니다. 선명하게 넓게 쓰려면 [확장]" : page_hint());
                        repaint();
                        return 0;
                    }
            if (pt_in(&g_rcNative, mx, my)) { JG_IdentifyDisplays(); return 0; }
            if (pt_in(&g_rcApply, mx, my))  { apply_layout(); repaint(); }
            return 0;
        }
        for (int i = 0; i < PRESET_COUNT; i++)
        {
            if (pt_in(&g_rcCard[i], mx, my))
            {
                if (g_sel == i) apply_selected_resolution();
                else
                {
                    g_sel = i;
                    snprintf(g_status, sizeof(g_status), "%d x %d - 한 번 더 누르거나 [적용]을 누르세요",
                             g_presets[i].w, g_presets[i].h);
                }
                repaint();
                return 0;
            }
        }
        if (pt_in(&g_rcApply, mx, my))  { apply_selected_resolution(); repaint(); return 0; }
        if (pt_in(&g_rcNative, mx, my)) { g_sel = 0; apply_selected_resolution(); repaint(); return 0; }
        return 0;
    }
    else if (msg == WM_TIMER && g_confirm)
    {
        if (--g_confirm <= 0) end_confirm(0);
        repaint();
        return 0;
    }
    else if (msg == WM_KEYDOWN)
    {
        int vk = (int)(wp & 0xFF);
        if (g_confirm)
        {
            if (vk == VK_RETURN || vk == VK_ESCAPE) { end_confirm(vk == VK_RETURN); repaint(); }
            return 0;
        }
        if (vk == VK_TAB) { show_page(!g_page); repaint(); return 0; }
        if (g_page)
        {
            if (vk == VK_ESCAPE) DestroyWindow(hwnd);
            if (vk == VK_RETURN) { apply_layout(); repaint(); }
            return 0;
        }
        if (vk == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        if (vk == VK_RETURN) { apply_selected_resolution(); repaint(); return 0; }
        if (vk == VK_UP && g_sel >= 2)    { g_sel -= 2; repaint(); return 0; }
        if (vk == VK_DOWN && g_sel + 2 < PRESET_COUNT) { g_sel += 2; repaint(); return 0; }
        if (vk == VK_LEFT && (g_sel & 1)) { g_sel -= 1; repaint(); return 0; }
        if (vk == VK_RIGHT && !(g_sel & 1) && g_sel + 1 < PRESET_COUNT) { g_sel += 1; repaint(); return 0; }
        return 0;
    }
    else if (msg == WM_DESTROY)
    {
        if (g_confirm) end_confirm(0);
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
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = DisplayWndProc;
    wc.hbrBackground = CreateSolidBrush(RGB_W32(15, 23, 42));
    wc.lpszClassName = "JGDisplaySettingsApp";
    RegisterClassA(&wc);

    HWND hwnd = CreateWindowExA(0, "JGDisplaySettingsApp", "해상도와 모니터",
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
    ExitProcess(0);
}
