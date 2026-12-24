/*
 * calendar.c - JG OS 달력·일정 (PE32+)
 *
 * 월간 달력에서 날짜를 고르고 날짜별 일정을 추가/수정/삭제한다.
 * 일정은 실행 파일과 같은 폴더의 calendar.txt에 저장한다.
 *   파일 형식: 첫 줄 "# JG Calendar v1", 이후 "YYYY-MM-DD 내용" (한글은 EUC-KR)
 * 기본 EDIT 컨트롤은 영문만 받으므로 입력창은 직접 그리고 utf8_euckr.h의 한글 조합기를 쓴다.
 */
#include "utf8_euckr.h"

typedef unsigned short     WORD;
typedef unsigned int       DWORD;
typedef unsigned int       UINT;
typedef unsigned long long WPARAM;
typedef long long          LPARAM;
typedef long long          LRESULT;
typedef void* HANDLE; typedef void* HWND; typedef void* HDC; typedef void* HINSTANCE;
typedef void* HICON; typedef void* HCURSOR; typedef void* HBRUSH;
typedef void* HMENU; typedef void* HGDIOBJ; typedef void* HBITMAP;

#ifndef DLLIMP
#define DLLIMP __declspec(dllimport)
#endif
#define RGB_W32(r,g,b) ((DWORD)((r) | ((g) << 8) | ((b) << 16)))
#define WM_CREATE      0x0001
#define WM_DESTROY     0x0002
#define WM_PAINT       0x000F
#define WM_KEYDOWN     0x0100
#define WM_CHAR        0x0102
#define WM_TIMER       0x0113
#define WM_LBUTTONDOWN 0x0201
#define WM_MOUSEWHEEL  0x020A
#define VK_BACK        0x08
#define VK_RETURN      0x0D
#define VK_SHIFT       0x10
#define VK_CONTROL     0x11
#define VK_HANGUL      0x15
#define VK_ESCAPE      0x1B
#define VK_LEFT        0x25
#define VK_UP          0x26
#define VK_RIGHT       0x27
#define VK_DOWN        0x28
#define JG_KEY_HOME     0x93    /* JG OS가 그대로 넘겨주는 키 코드 */
#define JG_KEY_PAGEUP   0x95
#define JG_KEY_PAGEDOWN 0x9B
#define WS_OVERLAPPEDWINDOW 0x00CF0000U
#define WS_VISIBLE     0x10000000U
#define CW_USEDEFAULT  ((int)0x80000000)
#define SRCCOPY        0x00CC0020U
#define TRANSPARENT    1
#define GENERIC_READ   0x80000000U
#define GENERIC_WRITE  0x40000000U
#define CREATE_ALWAYS  2
#define OPEN_EXISTING  3
#define INVALID_HANDLE ((HANDLE)(long long)-1)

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
typedef struct { WORD year, month, dayOfWeek, day, hour, minute, second, ms; } SYSTEMTIME;
typedef struct {
    DWORD attributes, times[6], sizeHigh, sizeLow, reserved[2];
    char name[260], alternateName[14];
} FindData;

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
DLLIMP unsigned long long SetTimer(HWND hwnd, unsigned long long id, UINT ms, void* fn);
DLLIMP int     KillTimer(HWND hwnd, unsigned long long id);
DLLIMP short   GetKeyState(int vk);
DLLIMP void    PostQuitMessage(int code);
DLLIMP int     wsprintfA(char* out, const char* fmt, ...);
DLLIMP HDC     CreateCompatibleDC(HDC hdc);
DLLIMP HBITMAP CreateCompatibleBitmap(HDC hdc, int cx, int cy);
DLLIMP HGDIOBJ SelectObject(HDC hdc, HGDIOBJ obj);
DLLIMP int     DeleteObject(HGDIOBJ obj);
DLLIMP int     DeleteDC(HDC hdc);
DLLIMP int     BitBlt(HDC dst, int x, int y, int cx, int cy, HDC src, int x1, int y1, DWORD rop);
DLLIMP HBRUSH  CreateSolidBrush(DWORD col);
DLLIMP DWORD   SetTextColor(HDC hdc, DWORD col);
DLLIMP int     SetBkMode(HDC hdc, int mode);
DLLIMP int     TextOutA(HDC hdc, int x, int y, const char* s, int c);
DLLIMP int     GetTextExtentPoint32A(HDC hdc, const char* s, int c, POINT* size);
DLLIMP void    ExitProcess(UINT code);
DLLIMP void    GetLocalTime(SYSTEMTIME* st);
DLLIMP const char* GetCommandLineA(void);
DLLIMP HANDLE  CreateFileA(const char*, DWORD, DWORD, void*, DWORD, DWORD, HANDLE);
DLLIMP int     ReadFile(HANDLE, void*, DWORD, DWORD*, void*);
DLLIMP int     WriteFile(HANDLE, const void*, DWORD, DWORD*, void*);
DLLIMP int     CloseHandle(HANDLE);
DLLIMP HANDLE  FindFirstFileA(const char*, FindData*);
DLLIMP int     FindClose(HANDLE);
DLLIMP int     JG_ImeIsKorean(void);
DLLIMP int     JG_ImeToggle(void);

/* ---- 화면 배치 ---- */
#define VIEW_W   828
#define VIEW_H   552
#define GRID_X   12
#define GRID_Y   76
#define CELL_W   78
#define CELL_H   74
#define SIDE_X   572
#define SIDE_W   244
#define LIST_Y   76
#define ROW_H    24
#define ROWS     12
#define INPUT_Y  398
#define INPUT_H  48
#define INPUT_COLS 29           /* 입력창 한 줄에 들어가는 영문 글자 수 */

/* ---- 데이터 ---- */
#define EVENT_LIMIT 1024
#define TEXT_CAP    57          /* 56바이트: 입력창 두 줄에 항상 들어가는 길이 */
#define YEAR_MIN    1901
#define YEAR_MAX    2099
#define FILE_HEADER "# JG Calendar v1\r\n"
#define FILE_CAP    (32 + EVENT_LIMIT * (11 + TEXT_CAP + 2))

typedef struct { int date; char text[TEXT_CAP]; } Event;    /* date = YYYYMMDD */
enum { B_PREV_YEAR, B_PREV, B_TODAY, B_NEXT, B_NEXT_YEAR, B_UP, B_DOWN,
       B_IME, B_SAVE, B_NEW, B_DELETE, B_COUNT };
typedef struct { RECT rc; const char* label; } Button;

static Button g_btn[B_COUNT] = {
    { { 224, 12, 266, 38 }, "<<" }, { { 272, 12, 314, 38 }, "<" },
    { { 320, 12, 384, 38 }, "오늘" },
    { { 390, 12, 432, 38 }, ">" }, { { 438, 12, 480, 38 }, ">>" },
    { { 748, 370, 780, 392 }, "" }, { { 784, 370, 816, 392 }, "" },
    { { 572, 370, 616, 392 }, "" },
    { { 572, 454, 648, 482 }, "" }, { { 656, 454, 732, 482 }, "취소" },
    { { 740, 454, 816, 482 }, "" }
};

static HDC     g_dc;
static HBITMAP g_bmp;
static Event   g_ev[EVENT_LIMIT];
static int     g_count;
static int     g_today, g_sel;          /* YYYYMMDD */
static int     g_top;                   /* 일정 목록 스크롤 위치 */
static int     g_edit = -1;             /* 수정 중인 일정의 g_ev 인덱스, -1 = 새 일정 */
static int     g_confirm;               /* 삭제 확인 대기 */
static int     g_locked;                /* 기존 파일을 온전히 읽지 못함: 덮어쓰지 않는다 */
static char    g_input[TEXT_CAP];
static int     g_inputLen;
static JG_HANGUL_IME g_ime = { -1, -1, 0, 0, 0 };
static const char* g_status = "";
static char    g_path[272] = "C:/WinApps/calendar/calendar.txt";
static char    g_file[FILE_CAP];

static int length(const char* s) { int n = 0; while (s[n]) ++n; return n; }

static void copy(char* to, const char* from, int cap)
{
    int i = 0;
    while (i < cap - 1 && from[i]) { to[i] = from[i]; ++i; }
    to[i] = 0;
}

static int compare(const char* a, const char* b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return (unsigned char)*a - (unsigned char)*b;
}

static int digits(const char* s, int n)
{
    int v = 0;
    for (int i = 0; i < n; ++i)
    {
        if (s[i] < '0' || s[i] > '9') return -1;
        v = v * 10 + s[i] - '0';
    }
    return v;
}

/* ---- 날짜 계산 ---- */
static int leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

static int month_days(int y, int m)
{
    static const int days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return days[m - 1] + (m == 2 && leap(y));
}

static int make_date(int y, int m, int d) { return y * 10000 + m * 100 + d; }

/* 0 = 일요일. RTC의 요일 값은 믿을 수 없으므로 직접 계산한다. */
static int weekday(int y, int m, int d)
{
    static const int t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) --y;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

static int valid_date(int date)
{
    int y = date / 10000, m = date / 100 % 100, d = date % 100;
    return y >= YEAR_MIN && y <= YEAR_MAX && m >= 1 && m <= 12 && d >= 1 && d <= month_days(y, m);
}

static int add_months(int date, int delta)
{
    int n = date / 10000 * 12 + date / 100 % 100 - 1 + delta, d = date % 100;
    int y = n / 12, m = n % 12 + 1;
    if (y < YEAR_MIN || y > YEAR_MAX) return date;
    if (d > month_days(y, m)) d = month_days(y, m);
    return make_date(y, m, d);
}

static int add_days(int date, int delta)
{
    int y = date / 10000, m = date / 100 % 100, d = date % 100 + delta;
    if (d < 1) { if (--m < 1) { m = 12; --y; } d += month_days(y, m); }
    else if (d > month_days(y, m)) { d -= month_days(y, m); if (++m > 12) { m = 1; ++y; } }
    return (y < YEAR_MIN || y > YEAR_MAX) ? date : make_date(y, m, d);
}

/* 양력으로 고정된 공휴일만 표시한다. 음력 명절과 대체공휴일은 포함하지 않는다. */
static const char* holiday(int date)
{
    switch (date % 10000)
    {
        case 101:  return "신정";
        case 301:  return "삼일절";
        case 505:  return "어린이날";
        case 606:  return "현충일";
        case 815:  return "광복절";
        case 1003: return "개천절";
        case 1009: return "한글날";
        case 1225: return "성탄절";
        default:   return 0;
    }
}

static int read_today(void)
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    int date = make_date(st.year, st.month, st.day);
    return valid_date(date) ? date : make_date(2026, 1, 1);
}

/* ---- 일정 목록: 날짜, 내용 순으로 정렬해 둔다 (내용을 09:30처럼 시작하면 시간순) ---- */
static int insert_event(int date, const char* text)
{
    if (g_count >= EVENT_LIMIT) return -1;
    Event item;
    int at = g_count;
    item.date = date;
    copy(item.text, text, TEXT_CAP);
    while (at > 0 && (g_ev[at - 1].date > date ||
           (g_ev[at - 1].date == date && compare(g_ev[at - 1].text, item.text) > 0)))
    {
        g_ev[at] = g_ev[at - 1];
        --at;
    }
    g_ev[at] = item;
    ++g_count;
    return at;
}

static void remove_event(int index)
{
    for (int i = index + 1; i < g_count; ++i) g_ev[i - 1] = g_ev[i];
    --g_count;
}

static int first_event(int date)
{
    int lo = 0, hi = g_count;
    while (lo < hi)
    {
        int mid = (lo + hi) / 2;
        if (g_ev[mid].date < date) lo = mid + 1; else hi = mid;
    }
    return lo;
}

static int day_count(int date)
{
    int first = first_event(date), n = 0;
    while (first + n < g_count && g_ev[first + n].date == date) ++n;
    return n;
}

/* ---- 저장 / 불러오기 ---- */
static void set_data_path(void)
{
    const char* cmd = GetCommandLineA();
    char full[256];
    int n = 0, slash = -1;
    if (!cmd) return;
    int quoted = *cmd == '"';
    if (quoted) ++cmd;
    while (cmd[n] && n < (int)sizeof(full) - 1 && cmd[n] != '"' && (quoted || cmd[n] != ' '))
    {
        full[n] = cmd[n];
        if (cmd[n] == '/' || cmd[n] == '\\') slash = n;
        ++n;
    }
    if (n < 4 || full[1] != ':' || slash < 2) return;
    full[slash + 1] = 0;
    copy(g_path, full, 257);
    copy(g_path + slash + 1, "calendar.txt", 13);
}

static int parse_line(const char* s)
{
    int n = length(s);
    if (n < 12 || n - 11 >= TEXT_CAP || s[4] != '-' || s[7] != '-' || s[10] != ' ') return 0;
    int y = digits(s, 4), m = digits(s + 5, 2), d = digits(s + 8, 2);
    if (y < 0 || m < 0 || d < 0 || !valid_date(make_date(y, m, d))) return 0;
    return insert_event(make_date(y, m, d), s + 11) >= 0;
}

static void load_events(void)
{
    FindData info;
    HANDLE find = FindFirstFileA(g_path, &info);
    if (find == INVALID_HANDLE) return;             /* 첫 실행 */
    FindClose(find);
    if (!info.sizeHigh && !info.sizeLow) return;    /* 빈 파일 */

    DWORD got = 0;
    int ok = 0;
    if (!info.sizeHigh && info.sizeLow < FILE_CAP)
    {
        HANDLE f = CreateFileA(g_path, GENERIC_READ, 1, 0, OPEN_EXISTING, 0, 0);
        if (f != INVALID_HANDLE)
        {
            ok = ReadFile(f, g_file, FILE_CAP - 1, &got, 0) && got == info.sizeLow;
            CloseHandle(f);
        }
    }
    if (!ok) got = 0;
    g_file[got] = 0;
    for (char* line = g_file; *line; )
    {
        char* next = line;
        while (*next && *next != '\n') ++next;
        if (*next) *next++ = 0;
        int n = length(line);
        if (n && line[n - 1] == '\r') line[--n] = 0;
        if (n && line[0] != '#' && !parse_line(line)) ok = 0;
        line = next;
    }
    if (!ok)
    {
        g_locked = 1;
        g_status = "calendar.txt에 읽지 못한 내용이 있어 저장을 막았습니다.";
    }
}

static int save_events(void)
{
    if (g_locked) return 0;
    int used = length(FILE_HEADER);
    copy(g_file, FILE_HEADER, FILE_CAP);
    for (int i = 0; i < g_count; ++i)
    {
        int date = g_ev[i].date;
        wsprintfA(g_file + used, "%04d-%02d-%02d ", date / 10000, date / 100 % 100, date % 100);
        used += 11;
        copy(g_file + used, g_ev[i].text, TEXT_CAP);
        used += length(g_ev[i].text);
        g_file[used++] = '\r';
        g_file[used++] = '\n';
    }
    HANDLE f = CreateFileA(g_path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0x80, 0);
    if (f == INVALID_HANDLE) return 0;
    DWORD wrote = 0;
    int ok = WriteFile(f, g_file, (DWORD)used, &wrote, 0) && wrote == (DWORD)used;
    return CloseHandle(f) && ok;                    /* 실제 디스크 기록은 CloseHandle에서 일어난다 */
}

static void report(const char* done)
{
    if (save_events()) g_status = done;
    else g_status = g_locked ? "저장이 막혀 있어 화면에만 반영했습니다."
                             : "파일 저장 실패! 화면에만 반영했습니다.";
}

/* ---- 그리기 ---- */
static void fill(int l, int t, int r, int b, DWORD color)
{
    RECT rc = { l, t, r, b };
    HBRUSH br = CreateSolidBrush(color);
    FillRect(g_dc, &rc, br);
    DeleteObject(br);
}

static void frame(int l, int t, int r, int b, DWORD color)
{
    fill(l, t, r, t + 1, color); fill(l, b - 1, r, b, color);
    fill(l, t, l + 1, b, color); fill(r - 1, t, r, b, color);
}

static void text_n(int x, int y, const char* s, int n, DWORD color)
{
    if (n <= 0) return;
    SetTextColor(g_dc, color);
    TextOutA(g_dc, x, y, s, n);
}

static void text(int x, int y, const char* s, DWORD color) { text_n(x, y, s, length(s), color); }

static int text_width(const char* s)
{
    POINT size = { 0, 0 };
    GetTextExtentPoint32A(g_dc, s, length(s), &size);
    return size.x;
}

/* 저장된 일정(EUC-KR)은 1바이트가 8픽셀이라 바이트 수로 폭을 자를 수 있다. */
static void text_clip(int x, int y, const char* s, int cols, DWORD color)
{
    if (length(s) <= cols) { text(x, y, s, color); return; }
    int n = jg_euckr_safe_len(s, cols - 2);
    text_n(x, y, s, n, color);
    text(x + n * 8, y, "..", color);
}

static int button_on(int id)
{
    if (id == B_UP) return g_top > 0;
    if (id == B_DOWN) return g_top + ROWS < day_count(g_sel);
    if (id == B_NEW) return g_edit >= 0 || g_inputLen > 0;
    if (id == B_DELETE) return g_edit >= 0;
    return 1;
}

static void draw_button(int id)
{
    const RECT* rc = &g_btn[id].rc;
    const char* label = g_btn[id].label;
    DWORD face = RGB_W32(51, 65, 85), ink = RGB_W32(226, 232, 240);
    if (id == B_IME) label = JG_ImeIsKorean() ? "한글" : "영문";
    if (id == B_SAVE) { label = g_edit >= 0 ? "저장" : "추가"; face = RGB_W32(37, 99, 235); }
    if (id == B_DELETE) { label = g_confirm ? "확인?" : "삭제"; face = RGB_W32(185, 28, 28); }
    if (!button_on(id)) { face = RGB_W32(30, 41, 59); ink = RGB_W32(100, 116, 139); }
    fill(rc->left, rc->top, rc->right, rc->bottom, face);
    if (id == B_UP || id == B_DOWN)         /* 글꼴에 화살표가 없어 직접 그린다 */
    {
        int cx = (rc->left + rc->right) / 2, cy = (rc->top + rc->bottom) / 2;
        for (int i = 0; i < 6; ++i)
        {
            int y = id == B_UP ? cy - 3 + i : cy + 2 - i;
            fill(cx - i, y, cx + i + 1, y + 1, ink);
        }
        return;
    }
    text((rc->left + rc->right - text_width(label)) / 2, (rc->top + rc->bottom - 16) / 2, label, ink);
}

static void draw_month(void)
{
    static const char* names[7] = { "일", "월", "화", "수", "목", "금", "토" };
    const DWORD red = RGB_W32(248, 113, 113), blue = RGB_W32(96, 165, 250);
    int y = g_sel / 10000, m = g_sel / 100 % 100;
    int start = weekday(y, m, 1), days = month_days(y, m);
    char buf[64];

    wsprintfA(buf, "%d년 %d월", y, m);
    text(GRID_X + 4, 17, buf, RGB_W32(248, 250, 252));
    for (int i = 0; i < 7; ++i)
        text(GRID_X + i * CELL_W + (CELL_W - 16) / 2, GRID_Y - 24, names[i],
             i == 0 ? red : i == 6 ? blue : RGB_W32(148, 163, 184));

    for (int cell = 0; cell < 42; ++cell)
    {
        int d = cell - start + 1, col = cell % 7;
        int x = GRID_X + col * CELL_W, top = GRID_Y + cell / 7 * CELL_H;
        if (d < 1 || d > days)
        {
            fill(x, top, x + CELL_W - 2, top + CELL_H - 2, RGB_W32(19, 28, 47));
            continue;
        }
        int date = make_date(y, m, d);
        const char* name = holiday(date);
        fill(x, top, x + CELL_W - 2, top + CELL_H - 2,
             date == g_sel ? RGB_W32(30, 58, 138) : RGB_W32(30, 41, 59));
        wsprintfA(buf, "%d", d);
        if (date == g_today) fill(x + 2, top + 2, x + 24, top + 20, RGB_W32(5, 150, 105));
        text(x + (d < 10 ? 9 : 5), top + 3, buf, date == g_today ? RGB_W32(255, 255, 255) :
             (col == 0 || name) ? red : col == 6 ? blue : RGB_W32(226, 232, 240));

        int first = first_event(date), n = day_count(date), line = top + 21;
        if (name) { text(x + 4, line, name, red); line += 17; }
        int room = name ? 2 : 3;
        for (int i = 0; i < n && i < room; ++i, line += 17)
        {
            if (i == room - 1 && n > room)
            {
                wsprintfA(buf, "+%d", n - i);
                text(x + 4, line, buf, RGB_W32(148, 163, 184));
            }
            else
            {
                /* 칸이 좁으므로 "09:30 회의"가 잘릴 때는 시간을 빼고 내용을 보여준다. */
                const char* s = g_ev[first + i].text;
                if (length(s) > 9 && digits(s, 2) >= 0 && s[2] == ':' && digits(s + 3, 2) >= 0 && s[5] == ' ') s += 6;
                text_clip(x + 4, line, s, 9, RGB_W32(253, 224, 71));
            }
        }
        if (date == g_sel) frame(x, top, x + CELL_W - 2, top + CELL_H - 2, RGB_W32(96, 165, 250));
    }
}

static void draw_side(void)
{
    static const char* names[7] = { "일", "월", "화", "수", "목", "금", "토" };
    int first = first_event(g_sel), n = day_count(g_sel);
    int y = g_sel / 10000, m = g_sel / 100 % 100, d = g_sel % 100;
    const char* name = holiday(g_sel);
    char buf[64];

    wsprintfA(buf, "%d월 %d일 (%s)", m, d, names[weekday(y, m, d)]);
    text(SIDE_X, 17, buf, RGB_W32(248, 250, 252));
    if (name) text(SIDE_X + SIDE_W - text_width(name), 17, name, RGB_W32(248, 113, 113));
    wsprintfA(buf, "일정 %d개", n);
    text(SIDE_X, GRID_Y - 24, buf, RGB_W32(148, 163, 184));

    fill(SIDE_X, LIST_Y, SIDE_X + SIDE_W, LIST_Y + ROWS * ROW_H, RGB_W32(19, 28, 47));
    if (!n) text(SIDE_X + 10, LIST_Y + 10, "등록된 일정이 없습니다.", RGB_W32(100, 116, 139));
    for (int i = 0; i < ROWS && g_top + i < n; ++i)
    {
        int index = first + g_top + i, top = LIST_Y + i * ROW_H;
        if (index == g_edit) fill(SIDE_X, top, SIDE_X + SIDE_W, top + ROW_H, RGB_W32(30, 58, 138));
        text_clip(SIDE_X + 6, top + 4, g_ev[index].text, 29, RGB_W32(226, 232, 240));
    }

    text(SIDE_X + 52, 373, g_edit >= 0 ? "일정 수정" : "새 일정", RGB_W32(148, 163, 184));
    fill(SIDE_X, INPUT_Y, SIDE_X + SIDE_W, INPUT_Y + INPUT_H, RGB_W32(248, 250, 252));
    frame(SIDE_X, INPUT_Y, SIDE_X + SIDE_W, INPUT_Y + INPUT_H, RGB_W32(59, 130, 246));
    int split = jg_euckr_safe_len(g_input, INPUT_COLS);
    int second = g_inputLen > split;
    text_n(SIDE_X + 6, INPUT_Y + 6, g_input, split, RGB_W32(15, 23, 42));
    if (second) text_n(SIDE_X + 6, INPUT_Y + 25, g_input + split, g_inputLen - split, RGB_W32(15, 23, 42));
    int caretX = SIDE_X + 6 + (second ? g_inputLen - split : split) * 8;
    int caretY = INPUT_Y + (second ? 25 : 6);
    fill(caretX, caretY, caretX + 2, caretY + 16, RGB_W32(37, 99, 235));
}

static void paint(HDC target)
{
    SetBkMode(g_dc, TRANSPARENT);
    fill(0, 0, VIEW_W, VIEW_H, RGB_W32(15, 23, 42));
    draw_month();
    draw_side();
    for (int i = 0; i < B_COUNT; ++i) draw_button(i);
    text(SIDE_X, 492, "Enter 추가/저장  Esc 취소", RGB_W32(100, 116, 139));
    text(SIDE_X, 510, "Shift+Space 한/영", RGB_W32(100, 116, 139));
    text(GRID_X, VIEW_H - 23, g_status, RGB_W32(251, 191, 36));
    /* 마우스 좌표가 창 테두리 2픽셀을 뺀 값이므로 그림도 2픽셀 안쪽에 맞춘다. */
    BitBlt(target, 2, 0, VIEW_W, VIEW_H, g_dc, 0, 0, SRCCOPY);
}

/* ---- 동작 ---- */
static void clear_input(void)
{
    jg_ime_commit(&g_ime);
    g_input[0] = 0;
    g_inputLen = 0;
    g_edit = -1;
}

static void select_date(int date)
{
    if (date == g_sel) return;
    if (g_edit >= 0) clear_input();     /* 새로 쓰던 내용은 날짜를 바꿔도 남긴다 */
    jg_ime_commit(&g_ime);
    g_sel = date;
    g_top = 0;
}

static void show_row(int index)
{
    int row = index - first_event(g_sel);
    if (row < g_top) g_top = row;
    if (row >= g_top + ROWS) g_top = row - ROWS + 1;
}

static void scroll(int delta)
{
    int max = day_count(g_sel) - ROWS;
    g_top += delta;
    if (g_top > max) g_top = max;
    if (g_top < 0) g_top = 0;
}

static void submit(void)
{
    char value[TEXT_CAP];
    int from = 0, at;
    jg_ime_commit(&g_ime);
    while (g_input[from] == ' ') ++from;
    copy(value, g_input + from, TEXT_CAP);
    if (!value[0]) { g_status = "내용을 입력하세요."; return; }
    if (g_edit >= 0)
    {
        remove_event(g_edit);
        at = insert_event(g_sel, value);
        report("일정을 수정했습니다.");
    }
    else
    {
        at = insert_event(g_sel, value);
        if (at < 0) { g_status = "일정이 1024개로 가득 찼습니다."; return; }
        report("일정을 추가했습니다.");
    }
    clear_input();
    show_row(at);
}

static void press(int id)
{
    if (!button_on(id)) return;
    switch (id)
    {
        case B_PREV_YEAR: select_date(add_months(g_sel, -12)); break;
        case B_PREV:      select_date(add_months(g_sel, -1)); break;
        case B_TODAY:     select_date(g_today); break;
        case B_NEXT:      select_date(add_months(g_sel, 1)); break;
        case B_NEXT_YEAR: select_date(add_months(g_sel, 12)); break;
        case B_UP:        scroll(-1); break;
        case B_DOWN:      scroll(1); break;
        case B_IME:       jg_ime_commit(&g_ime); JG_ImeToggle(); break;
        case B_SAVE:      submit(); break;
        case B_NEW:       clear_input(); break;
        case B_DELETE:
            if (!g_confirm) { g_confirm = 1; g_status = "삭제하려면 [확인?]을 한 번 더 누르세요."; return; }
            remove_event(g_edit);
            clear_input();
            scroll(0);
            report("일정을 삭제했습니다.");
            break;
    }
}

static void click(int x, int y)
{
    int confirming = g_confirm;
    if (!g_locked) g_status = "";
    for (int i = 0; i < B_COUNT; ++i)
    {
        const RECT* rc = &g_btn[i].rc;
        if (x >= rc->left && x < rc->right && y >= rc->top && y < rc->bottom)
        {
            if (i != B_DELETE) g_confirm = 0;
            press(i);
            if (confirming) g_confirm = 0;
            return;
        }
    }
    g_confirm = 0;
    if (x >= GRID_X && x < GRID_X + 7 * CELL_W && y >= GRID_Y && y < GRID_Y + 6 * CELL_H)
    {
        int year = g_sel / 10000, m = g_sel / 100 % 100;
        int d = (y - GRID_Y) / CELL_H * 7 + (x - GRID_X) / CELL_W - weekday(year, m, 1) + 1;
        if (d >= 1 && d <= month_days(year, m)) select_date(make_date(year, m, d));
    }
    else if (x >= SIDE_X && x < SIDE_X + SIDE_W && y >= LIST_Y && y < LIST_Y + ROWS * ROW_H)
    {
        int row = g_top + (y - LIST_Y) / ROW_H;
        if (row < day_count(g_sel))
        {
            clear_input();
            g_edit = first_event(g_sel) + row;
            copy(g_input, g_ev[g_edit].text, TEXT_CAP);
            g_inputLen = length(g_input);
        }
    }
}

static void key(int vk)
{
    g_confirm = 0;
    if (GetKeyState(VK_CONTROL)) return;
    if (vk == VK_HANGUL || (vk == ' ' && GetKeyState(VK_SHIFT))) press(B_IME);
    else if (vk == VK_RETURN) submit();
    else if (vk == VK_ESCAPE) clear_input();
    else if (vk == VK_BACK)   jg_ime_backspace(&g_ime, g_input, TEXT_CAP, &g_inputLen);
    else if (vk == VK_LEFT)   select_date(add_days(g_sel, -1));
    else if (vk == VK_RIGHT)  select_date(add_days(g_sel, 1));
    else if (vk == VK_UP)     select_date(add_days(g_sel, -7));
    else if (vk == VK_DOWN)   select_date(add_days(g_sel, 7));
    else if (vk == JG_KEY_PAGEUP)   select_date(add_months(g_sel, -1));
    else if (vk == JG_KEY_PAGEDOWN) select_date(add_months(g_sel, 1));
    else if (vk == JG_KEY_HOME)     select_date(g_today);
}

static LRESULT CalendarProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CREATE)
    {
        g_dc = CreateCompatibleDC(0);
        g_bmp = CreateCompatibleBitmap(0, VIEW_W, VIEW_H);
        SelectObject(g_dc, g_bmp);
        SetTimer(hwnd, 1, 1000, 0);
        return 0;
    }
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        paint(hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_TIMER)
    {
        int now = read_today();             /* 자정이 지나면 오늘 표시를 옮긴다 */
        if (now != g_today) { g_today = now; InvalidateRect(hwnd, 0, 0); }
        return 0;
    }
    if (msg == WM_LBUTTONDOWN)
    {
        click((int)(lp & 0xFFFF), (int)((lp >> 16) & 0xFFFF));
        InvalidateRect(hwnd, 0, 0);
        return 0;
    }
    if (msg == WM_MOUSEWHEEL)
    {
        int up = (short)((wp >> 16) & 0xFFFF) > 0;
        if ((int)(lp & 0xFFFF) >= SIDE_X) scroll(up ? -1 : 1);
        else select_date(add_months(g_sel, up ? -1 : 1));
        InvalidateRect(hwnd, 0, 0);
        return 0;
    }
    if (msg == WM_KEYDOWN)
    {
        key((int)(wp & 0xFF));
        InvalidateRect(hwnd, 0, 0);
        return 0;
    }
    if (msg == WM_CHAR)
    {
        int ch = (int)(wp & 0xFF);
        /* Shift+Space는 한/영 전환이므로 공백을 넣지 않는다. */
        if (!GetKeyState(VK_CONTROL) && !(ch == ' ' && GetKeyState(VK_SHIFT)))
            jg_ime_input_char(&g_ime, g_input, TEXT_CAP, &g_inputLen, ch, JG_ImeIsKorean());
        InvalidateRect(hwnd, 0, 0);
        return 0;
    }
    if (msg == WM_DESTROY)
    {
        KillTimer(hwnd, 1);
        if (g_bmp) DeleteObject(g_bmp);
        if (g_dc) DeleteDC(g_dc);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    WNDCLASSA wc = { 0 };
    MSG msg;
    set_data_path();
    g_today = g_sel = read_today();
    load_events();

    wc.lpfnWndProc = CalendarProc;
    wc.hbrBackground = CreateSolidBrush(RGB_W32(15, 23, 42));
    wc.lpszClassName = "JGCalendar";
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowExA(0, "JGCalendar", "JG Calendar", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, VIEW_W + 4, VIEW_H + 30, 0, 0, 0, 0);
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
