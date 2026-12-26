/* clock.c - clock with calendar, alarms, stopwatch and timer for JG OS. */
#include "jgapp.h"

DLLIMP int PlaySoundA(const char* name, void* mod, DWORD flags);

#define WIN_W 564
#define WIN_H 420
#define MAX_ALARMS 6
#define MAX_LAPS 100
#define ALARM_FILE "C:/clock_alarms.txt"
#define RING_MS 60000U

enum { TAB_CLOCK, TAB_ALARM, TAB_WATCH, TAB_TIMER, TAB_COUNT };
enum {
    ID_PREV = 1, ID_NEXT, ID_TODAY,
    ID_WATCH_RUN, ID_WATCH_LAP, ID_WATCH_RESET,
    ID_TIMER_RUN, ID_TIMER_RESET, ID_H_UP, ID_H_DOWN, ID_M_UP, ID_M_DOWN, ID_S_UP, ID_S_DOWN,
    ID_STOP
};

typedef struct { int used, on, hour, minute; } ALARM;

static int g_tab;
static SYSTEMTIME g_now;
static int g_calYear, g_calMonth;
static ALARM g_alarm[MAX_ALARMS];
static int g_lastMinute = -1;       /* minute of the day whose alarms were already checked */
static const char* g_status = "";

static int g_watchOn;
static DWORD g_watchStart, g_watchSum;
static DWORD g_lap[MAX_LAPS];
static int g_lapCount, g_lapScroll;

static int g_timerOn, g_timerSet = 300;
static DWORD g_timerEnd, g_timerLeft = 300000;

static int g_ringing;
static DWORD g_ringStart, g_lastBeep;
static char g_ringText[64];

static int is_leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

static int month_days(int y, int m)
{
    static const BYTE days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return m == 2 && is_leap(y) ? 29 : days[m - 1];
}

/* 0 = Sunday */
static int week_day(int y, int m, int d)
{
    static const BYTE t[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) --y;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

static void clean_now(void)
{
    GetLocalTime(&g_now);
    if (g_now.month < 1 || g_now.month > 12) g_now.month = 1;
    if (g_now.day < 1 || g_now.day > 31) g_now.day = 1;
    g_now.hour %= 24; g_now.minute %= 60; g_now.second %= 60;
}

/* ---------------------------------------------------------------- alarms */
static void alarms_load(void)
{
    DWORD size = 0;
    char* text = (char*)file_load(ALARM_FILE, 4096, &size);
    if (!text) return;
    int count = 0;
    /* One line per alarm: "HH:MM 1" */
    for (DWORD i = 0; i + 7 <= size && count < MAX_ALARMS; )
    {
        const char* p = text + i;
        int h = (p[0] - '0') * 10 + p[1] - '0', m = (p[3] - '0') * 10 + p[4] - '0';
        if (p[2] == ':' && h >= 0 && h < 24 && m >= 0 && m < 60)
        {
            g_alarm[count].used = 1; g_alarm[count].on = p[6] == '1';
            g_alarm[count].hour = h; g_alarm[count].minute = m;
            ++count;
        }
        while (i < size && text[i] != '\n') ++i;
        ++i;
    }
    free(text);
}

static void alarms_save(void)
{
    char out[MAX_ALARMS * 16];
    int n = 0;
    for (int i = 0; i < MAX_ALARMS; ++i)
        if (g_alarm[i].used)
            n += snprintf(out + n, sizeof(out) - (unsigned)n, "%02d:%02d %d\n",
                          g_alarm[i].hour, g_alarm[i].minute, g_alarm[i].on);
    g_status = file_save(ALARM_FILE, out, (DWORD)n) ? "저장했습니다." : "알람을 디스크에 저장하지 못했습니다.";
}

static void ring(const char* text)
{
    g_ringing = 1;
    g_ringStart = GetTickCount();
    g_lastBeep = g_ringStart - 1000;
    str_copy(g_ringText, text, sizeof(g_ringText));
    ShowWindow(g_win, 1);
}

static void alarms_check(void)
{
    int minute = g_now.hour * 60 + g_now.minute;
    if (minute == g_lastMinute) return;
    int first = g_lastMinute < 0;
    g_lastMinute = minute;
    if (first) return;              /* do not ring for the minute the app was started in */
    for (int i = 0; i < MAX_ALARMS; ++i)
        if (g_alarm[i].used && g_alarm[i].on && g_alarm[i].hour * 60 + g_alarm[i].minute == minute)
        {
            char text[64];
            snprintf(text, sizeof(text), "알람 %02d:%02d", g_alarm[i].hour, g_alarm[i].minute);
            ring(text);
        }
}

static int alarm_free_slot(void)
{
    for (int i = 0; i < MAX_ALARMS; ++i) if (!g_alarm[i].used) return i;
    return -1;
}

/* ------------------------------------------------------ stopwatch, timer */
static DWORD watch_ms(void) { return g_watchSum + (g_watchOn ? GetTickCount() - g_watchStart : 0); }

static DWORD timer_ms(void)
{
    if (!g_timerOn) return g_timerLeft;
    int left = (int)(g_timerEnd - GetTickCount());
    return left > 0 ? (DWORD)left : 0;
}

static void watch_toggle(void)
{
    if (g_watchOn) { g_watchSum = watch_ms(); g_watchOn = 0; }
    else { g_watchStart = GetTickCount(); g_watchOn = 1; }
}

static void timer_toggle(void)
{
    if (g_timerOn) { g_timerLeft = timer_ms(); g_timerOn = 0; }
    else if (g_timerLeft) { g_timerEnd = GetTickCount() + g_timerLeft; g_timerOn = 1; }
}

static void timer_change(int seconds)
{
    if (g_timerOn) return;
    int v = g_timerSet + seconds;
    if (v < 0 || v > 99 * 3600 + 59 * 60 + 59) return;
    g_timerSet = v;
    g_timerLeft = (DWORD)v * 1000;
}

/* --------------------------------------------------------------- drawing */
/* Seven segment digit, 5 : 9 shape */
static void digit(int x, int y, int w, int h, int t, int value, DWORD col)
{
    static const BYTE seg[10] = {0x77, 0x24, 0x5D, 0x6D, 0x2E, 0x6B, 0x7B, 0x25, 0x7F, 0x6F};
    int s = seg[value % 10], half = h / 2;
    if (s & 0x01) cv_fill(x + t, y, w - 2 * t, t, col);
    if (s & 0x02) cv_fill(x, y + t, t, half - t, col);
    if (s & 0x04) cv_fill(x + w - t, y + t, t, half - t, col);
    if (s & 0x08) cv_fill(x + t, y + half - t / 2, w - 2 * t, t, col);
    if (s & 0x10) cv_fill(x, y + half, t, half - t, col);
    if (s & 0x20) cv_fill(x + w - t, y + half, t, half - t, col);
    if (s & 0x40) cv_fill(x + t, y + h - t, w - 2 * t, t, col);
}

/* Draws "12:34:56" or "12.3" with big digits; returns the width used */
static int big_text(int x, int y, int w, int h, int t, const char* s, DWORD col)
{
    int start = x;
    for (; *s; ++s)
    {
        if (*s >= '0' && *s <= '9') { digit(x, y, w, h, t, *s - '0', col); x += w + t + 2; }
        else
        {
            if (*s == ':') cv_fill(x + 2, y + h / 3 - t / 2, t, t, col);
            cv_fill(x + 2, *s == ':' ? y + 2 * h / 3 - t / 2 : y + h - t, t, t, col);
            x += t + 8;
        }
    }
    return x - start;
}

static int sin60(int i)
{
    static const short t[16] = {0, 107, 213, 316, 416, 512, 602, 685, 761, 828, 887, 935, 974, 1002, 1018, 1024};
    i = ((i % 60) + 60) % 60;
    if (i < 15) return t[i];
    if (i < 30) return t[30 - i];
    if (i < 45) return -t[i - 30];
    return -t[60 - i];
}

/* pos counts 1/60 turns; part/of moves between two positions */
static void hand(int cx, int cy, int len, int pos, int part, int of, int width, DWORD col)
{
    int sx = sin60(pos) + (sin60(pos + 1) - sin60(pos)) * part / of;
    int sy = sin60(pos + 15) + (sin60(pos + 16) - sin60(pos + 15)) * part / of;
    cv_line(cx, cy, cx + sx * len / 1024, cy - sy * len / 1024, width, col);
}

static const char* const g_weekName[7] = {"일", "월", "화", "수", "목", "금", "토"};
static const BUTTON g_calButtons[] = {
    {300, 60, 30, 26, ID_PREV, "<"}, {506, 60, 30, 26, ID_NEXT, ">"}, {476, 336, 60, 26, ID_TODAY, "오늘"}
};
static const BUTTON g_watchButtons[] = {
    {120, 150, 100, 32, ID_WATCH_RUN, ""}, {230, 150, 100, 32, ID_WATCH_LAP, "기록"}, {340, 150, 100, 32, ID_WATCH_RESET, "초기화"}
};
static const BUTTON g_timerButtons[] = {
    {150, 90, 60, 28, ID_H_UP, "+1시간"}, {250, 90, 60, 28, ID_M_UP, "+1분"}, {350, 90, 60, 28, ID_S_UP, "+10초"},
    {150, 200, 60, 28, ID_H_DOWN, "-1시간"}, {250, 200, 60, 28, ID_M_DOWN, "-1분"}, {350, 200, 60, 28, ID_S_DOWN, "-10초"},
    {170, 260, 100, 34, ID_TIMER_RUN, ""}, {290, 260, 100, 34, ID_TIMER_RESET, "초기화"}
};
static const BUTTON g_stopButton = {220, 216, 120, 34, ID_STOP, "알람 끄기"};
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

static void draw_clock(void)
{
    char text[64];
    const int cx = 146, cy = 176, r = 104;
    for (int i = 0; i < 60; ++i)
    {
        int in = i % 5 ? r - 4 : r - 12, sx = sin60(i), sy = sin60(i + 15);
        cv_line(cx + sx * in / 1024, cy - sy * in / 1024, cx + sx * r / 1024, cy - sy * r / 1024,
                i % 5 ? 1 : 3, i % 5 ? COL_MUTED : COL_TEXT);
    }
    hand(cx, cy, 56, (g_now.hour % 12) * 5 + g_now.minute / 12, g_now.minute % 12, 12, 5, COL_TEXT);
    hand(cx, cy, 82, g_now.minute, g_now.second, 60, 3, COL_TEXT);
    hand(cx, cy, 92, g_now.second, 0, 1, 1, COL_DANGER);
    cv_fill(cx - 4, cy - 4, 8, 8, COL_DANGER);

    snprintf(text, sizeof(text), "%02d:%02d:%02d", g_now.hour, g_now.minute, g_now.second);
    big_text(50, 302, 20, 38, 4, text, COL_ACCENT);
    snprintf(text, sizeof(text), "%d년 %d월 %d일 (%s)", g_now.year, g_now.month, g_now.day,
             g_weekName[week_day(g_now.year, g_now.month, g_now.day)]);
    cv_center(20, 352, 252, 20, COL_TEXT, text);

    cv_box(288, 50, 260, 322, COL_PANEL, COL_BORDER);
    snprintf(text, sizeof(text), "%d년 %d월", g_calYear, g_calMonth);
    cv_center(330, 60, 176, 26, COL_TEXT, text);
    int first = week_day(g_calYear, g_calMonth, 1), days = month_days(g_calYear, g_calMonth);
    for (int i = 0; i < 7; ++i)
        cv_center(300 + i * 34, 96, 34, 20, i == 0 ? COL_DANGER : i == 6 ? COL_ACCENT : COL_MUTED, g_weekName[i]);
    for (int d = 1; d <= days; ++d)
    {
        int cell = first + d - 1, x = 300 + cell % 7 * 34, y = 122 + cell / 7 * 34;
        int today = d == g_now.day && g_calMonth == g_now.month && g_calYear == g_now.year;
        if (today) cv_fill(x + 3, y + 3, 28, 28, COL_ACCENT);
        snprintf(text, sizeof(text), "%d", d);
        cv_center(x, y, 34, 34, today ? COL_WHITE : cell % 7 == 0 ? COL_DANGER : cell % 7 == 6 ? COL_ACCENT : COL_TEXT, text);
    }
    for (int i = 0; i < COUNT(g_calButtons); ++i) cv_button(&g_calButtons[i], 0);
}

static void draw_alarm(void)
{
    char text[32];
    for (int i = 0; i < MAX_ALARMS; ++i)
    {
        int y = 54 + i * 48;
        const ALARM* a = &g_alarm[i];
        cv_box(20, y, 520, 42, COL_PANEL, COL_BORDER);
        if (!a->used)
        {
            if (i == alarm_free_slot()) cv_center(20, y, 520, 42, COL_ACCENT, "+ 알람 추가");
            continue;
        }
        snprintf(text, sizeof(text), "%02d:%02d", a->hour, a->minute);
        big_text(34, y + 8, 14, 26, 3, text, a->on ? COL_TEXT : COL_BORDER);
        const BUTTON b[] = {
            {130, y + 8, 56, 26, 0, "시 -"}, {190, y + 8, 56, 26, 0, "시 +"},
            {254, y + 8, 56, 26, 0, "분 -"}, {314, y + 8, 56, 26, 0, "분 +"},
            {384, y + 8, 70, 26, 0, a->on ? "켜짐" : "꺼짐"}, {462, y + 8, 66, 26, 0, "삭제"}
        };
        for (int k = 0; k < COUNT(b); ++k) cv_button(&b[k], k == 4 && a->on);
    }
    cv_text(20, 346, COL_MUTED, "앱을 닫아도 알람 시각에 알림이 뜹니다. 계속 울리게 하려면 앱을 열어 두세요.");
    cv_text(20, 366, COL_MUTED, g_status);
}

static void format_ms(char* out, int cap, DWORD ms, int tenths)
{
    DWORD s = ms / 1000;
    if (tenths) snprintf(out, (unsigned)cap, "%02u:%02u:%02u.%u", s / 3600, s / 60 % 60, s % 60, ms / 100 % 10);
    else        snprintf(out, (unsigned)cap, "%02u:%02u:%02u", s / 3600, s / 60 % 60, s % 60);
}

static void draw_watch(void)
{
    char text[64], time[24];
    format_ms(time, sizeof(time), watch_ms(), 1);
    big_text(104, 70, 34, 60, 6, time, COL_TEXT);
    for (int i = 0; i < COUNT(g_watchButtons); ++i)
    {
        BUTTON b = g_watchButtons[i];
        if (b.id == ID_WATCH_RUN) b.label = g_watchOn ? "정지" : "시작";
        cv_button(&b, b.id == ID_WATCH_RUN);
    }
    cv_box(120, 196, 320, 176, COL_PANEL, COL_BORDER);
    if (!g_lapCount) cv_center(120, 196, 320, 176, COL_MUTED, "기록이 없습니다.");
    for (int row = 0; row < 8 && row + g_lapScroll < g_lapCount; ++row)
    {
        int i = g_lapCount - 1 - row - g_lapScroll;
        char part[24];
        format_ms(time, sizeof(time), g_lap[i], 1);
        format_ms(part, sizeof(part), g_lap[i] - (i ? g_lap[i - 1] : 0), 1);
        snprintf(text, sizeof(text), "%3d   %s   +%s", i + 1, time, part);
        cv_text(140, 202 + row * 20, COL_TEXT, text);
    }
}

static void draw_timer(void)
{
    char time[24];
    DWORD left = timer_ms();
    format_ms(time, sizeof(time), left ? left + 999 : 0, 0);
    big_text(150, 130, 32, 56, 6, time, left ? COL_TEXT : COL_DANGER);
    for (int i = 0; i < COUNT(g_timerButtons); ++i)
    {
        BUTTON b = g_timerButtons[i];
        if (b.id == ID_TIMER_RUN) b.label = g_timerOn ? "일시정지" : "시작";
        cv_button(&b, b.id == ID_TIMER_RUN);
    }
    cv_center(0, 312, g_w, 20, COL_MUTED, g_timerOn ? "멈추면 시간을 바꿀 수 있습니다." : "스페이스 키로 시작하고 멈춥니다.");
}

static void draw(void)
{
    static const char* const tabs[TAB_COUNT] = {"시계", "알람", "스톱워치", "타이머"};
    if (!cv_ensure()) return;
    cv_fill(0, 0, g_w, g_h, COL_BG);
    for (int i = 0; i < TAB_COUNT; ++i)
    {
        BUTTON b = {12 + i * 100, 8, 94, 28, 0, tabs[i]};
        cv_button(&b, i == g_tab);
    }
    if (g_tab == TAB_CLOCK) draw_clock();
    else if (g_tab == TAB_ALARM) draw_alarm();
    else if (g_tab == TAB_WATCH) draw_watch();
    else draw_timer();
    if (g_ringing)
    {
        cv_box(150, 140, 260, 130, COL_PANEL, COL_DANGER);
        cv_center(150, 160, 260, 30, COL_DANGER, g_ringText);
        cv_button(&g_stopButton, 1);
    }
}

/* ----------------------------------------------------------------- input */
static void calendar_step(int by)
{
    int m = g_calYear * 12 + g_calMonth - 1 + by;
    if (m < 1900 * 12 || m >= 2200 * 12) return;
    g_calYear = m / 12; g_calMonth = m % 12 + 1;
}

static void alarm_click(int mx, int my)
{
    int i = (my - 54) / 48, y = 54 + i * 48;
    if (my < 54 || i >= MAX_ALARMS || !in_box(mx, my, 20, y, 520, 42)) return;
    ALARM* a = &g_alarm[i];
    if (!a->used)
    {
        if (i != alarm_free_slot()) return;
        a->used = a->on = 1; a->hour = g_now.hour; a->minute = g_now.minute;
    }
    else if (my < y + 8 || my >= y + 34) return;
    else if (mx >= 130 && mx < 186) a->hour = (a->hour + 23) % 24;
    else if (mx >= 190 && mx < 246) a->hour = (a->hour + 1) % 24;
    else if (mx >= 254 && mx < 310) a->minute = (a->minute + 59) % 60;
    else if (mx >= 314 && mx < 370) a->minute = (a->minute + 1) % 60;
    else if (mx >= 384 && mx < 454) a->on = !a->on;
    else if (mx >= 462 && mx < 528)
    {
        for (int k = i; k < MAX_ALARMS - 1; ++k) g_alarm[k] = g_alarm[k + 1];
        g_alarm[MAX_ALARMS - 1].used = 0;
    }
    else return;
    alarms_save();
}

static void command(int id)
{
    switch (id)
    {
        case ID_PREV: calendar_step(-1); break;
        case ID_NEXT: calendar_step(1); break;
        case ID_TODAY: g_calYear = g_now.year; g_calMonth = g_now.month; break;
        case ID_WATCH_RUN: watch_toggle(); break;
        case ID_WATCH_LAP:
            if (g_watchOn && g_lapCount < MAX_LAPS) { g_lap[g_lapCount++] = watch_ms(); g_lapScroll = 0; }
            break;
        case ID_WATCH_RESET: g_watchOn = 0; g_watchSum = 0; g_lapCount = g_lapScroll = 0; break;
        case ID_TIMER_RUN: timer_toggle(); break;
        case ID_TIMER_RESET: g_timerOn = 0; g_timerLeft = (DWORD)g_timerSet * 1000; break;
        case ID_H_UP: timer_change(3600); break;
        case ID_H_DOWN: timer_change(-3600); break;
        case ID_M_UP: timer_change(60); break;
        case ID_M_DOWN: timer_change(-60); break;
        case ID_S_UP: timer_change(10); break;
        case ID_S_DOWN: timer_change(-10); break;
        case ID_STOP: g_ringing = 0; break;
    }
}

static void click(int mx, int my)
{
    if (g_ringing) { command(button_hit(&g_stopButton, 1, mx, my)); return; }
    if (my >= 8 && my < 36 && mx >= 12 && mx < 12 + TAB_COUNT * 100) { g_tab = (mx - 12) / 100; return; }
    if (g_tab == TAB_CLOCK) command(button_hit(g_calButtons, COUNT(g_calButtons), mx, my));
    else if (g_tab == TAB_ALARM) alarm_click(mx, my);
    else if (g_tab == TAB_WATCH) command(button_hit(g_watchButtons, COUNT(g_watchButtons), mx, my));
    else command(button_hit(g_timerButtons, COUNT(g_timerButtons), mx, my));
}

static void tick(void)
{
    static int shownSecond = -1;
    clean_now();
    alarms_check();
    if (g_timerOn && !timer_ms())
    {
        g_timerOn = 0;
        g_timerLeft = 0;
        { ring("타이머가 끝났습니다."); JG_Notify(g_win, "타이머", "타이머가 끝났습니다."); }
    }
    DWORD t = GetTickCount();
    if (g_ringing)
    {
        if (t - g_ringStart >= RING_MS) { g_ringing = 0; redraw(); }
        else if (t - g_lastBeep >= 700) { g_lastBeep = t; PlaySoundA("alarm", 0, 0); redraw(); }
    }
    if (g_now.second != shownSecond || (g_tab == TAB_WATCH && g_watchOn))
    {
        shownSecond = g_now.second;
        redraw();
    }
}

static LRESULT clock_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_PAINT: draw(); cv_present(w); return 0;
        case WM_TIMER: tick(); return 0;
        case WM_LBUTTONDOWN: click(LP_X(lp), LP_Y(lp)); redraw(); return 0;
        case WM_MOUSEWHEEL:
            if (g_tab == TAB_CLOCK) calendar_step(WP_WHEEL(wp) > 0 ? -1 : 1);
            else if (g_tab == TAB_WATCH)
            {
                g_lapScroll += WP_WHEEL(wp) > 0 ? -1 : 1;
                if (g_lapScroll > g_lapCount - 8) g_lapScroll = g_lapCount - 8;
                if (g_lapScroll < 0) g_lapScroll = 0;
            }
            redraw();
            return 0;
        case WM_KEYDOWN:
            if (g_ringing) command(ID_STOP);
            else if (wp == VK_TAB) g_tab = (g_tab + 1) % TAB_COUNT;
            else if (wp == ' ' && g_tab == TAB_WATCH) command(ID_WATCH_RUN);
            else if (wp == ' ' && g_tab == TAB_TIMER) command(ID_TIMER_RUN);
            else if (wp == VK_RETURN && g_tab == TAB_WATCH) command(ID_WATCH_LAP);
            else if (wp == VK_LEFT && g_tab == TAB_CLOCK) calendar_step(-1);
            else if (wp == VK_RIGHT && g_tab == TAB_CLOCK) calendar_step(1);
            redraw();
            return 0;
        case WM_DESTROY: cv_free(); PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(w, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    clean_now();
    g_calYear = g_now.year; g_calMonth = g_now.month;
    alarms_load();
    app_run(clock_proc, "JGClock", "Clock", WIN_W, WIN_H);
    SetTimer(g_win, 1, 100, 0);
    app_loop();
}
