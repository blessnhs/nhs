/*
 * calc.c - a calculator that reads whole expressions: 2*(3+4)^2, sin 30, 100+10%. The arithmetic is in calc_math.h.
 */
#include "utf8_euckr.h"
#include "jgapp.h"
#include "jgfield.h"
#include "textmask.h"
#include "calc_math.h"

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define WIN_W 760
#define WIN_H 520
#define COLS  6
#define PAD_W 456
#define PAD_Y 150
#define HIST  100

typedef struct { char expr[FIELD_CAP]; char value[40]; } PAST;

int _fltused;                                           /* the linker asks for it where double is used */
static FIELD g_f;
static CALC  g_c = {.deg = 1};
static PAST  g_past[HIST];
static int   g_pasts, g_scroll, g_done;
static char  g_msg[80];

/* What a key puts in, or a command in capitals */
static const char* const g_key[] = {
    "DEG", "(", ")", "%", "BACK", "CLEAR",
    "sin(", "cos(", "tan(", "^", "sqrt(", "!",
    "asin(", "acos(", "atan(", "ln(", "log(", "exp(",
    "7", "8", "9", "/", "pi", "MC",
    "4", "5", "6", "*", "e", "M+",
    "1", "2", "3", "-", "ans", "M-",
    "0", ".", "E", "+", " mod ", "=",
};

static void put(const char* s)
{
    int c = s[0];
    if (g_done)
    {
        fd_set(&g_f, c == '+' || c == '-' || c == '*' || c == '/' || c == '^' || c == '!' || c == '%' || c == ' ' ? "ans" : "");
        g_done = 0;
    }
    g_msg[0] = 0;
    fd_drop_all(&g_f);
    if (!fd_insert(&g_f, s, (int)strlen(s))) str_copy(g_msg, "식이 너무 깁니다", sizeof(g_msg));
}

static void equals(void)
{
    double v;
    if (!g_f.len) return;
    const char* err = calc_run(&g_c, g_f.s, &v);
    if (err) { str_copy(g_msg, err, sizeof(g_msg)); g_done = 0; return; }
    g_msg[0] = 0;
    if (g_pasts == HIST) { memmove(g_past, g_past + 1, sizeof(PAST) * (HIST - 1)); --g_pasts; }
    str_copy(g_past[g_pasts].expr, g_f.s, FIELD_CAP);
    num_text(v, g_past[g_pasts].value);
    ++g_pasts;
    g_c.ans = v;
    g_done = 1; g_scroll = 0;
    g_f.cur = g_f.len;
}

static void memory(int sign)
{
    double v;
    if (g_done) v = g_c.ans;
    else { const char* err = calc_run(&g_c, g_f.s, &v); if (err) { str_copy(g_msg, err, sizeof(g_msg)); return; } }
    g_c.mem = m_add(g_c.mem, sign * v);
}

static void press(int i)
{
    const char* k = g_key[i];
    if (i == 0) g_c.deg = !g_c.deg;
    else if (i == 4) { g_done = 0; g_msg[0] = 0; fd_key(&g_f, VK_BACK); }
    else if (i == 5) { g_done = 0; g_msg[0] = 0; fd_set(&g_f, ""); }
    else if (i == 23) g_c.mem = 0;
    else if (i == 29) memory(1);
    else if (i == 35) memory(-1);
    else if (i == 41) equals();
    else put(k);
}

/* ----------------------------------------------------------------- drawing */
static BUTTON key_box(int i)
{
    int h = (g_h - PAD_Y - 10) / 7;
    BUTTON b = {12 + i % COLS * ((PAD_W - 12) / COLS), PAD_Y + i / COLS * h, (PAD_W - 12) / COLS - 6, h - 6, i + 1, g_key[i]};
    if (i == 0) b.label = g_c.deg ? "도" : "라디안";
    else if (i == 4) b.label = "지움";
    else if (i == 5) b.label = "C";
    else if (i == 40) b.label = "mod";
    return b;
}

static int digit_key(int i) { return i >= 18 && i % COLS < 3; }

static void commas(const char* s, char* out)            /* 1234567.5 as 1,234,567.5 */
{
    int n = 0, k;
    if (*s == '-') *out++ = *s++;
    while (c_digit(s[n])) ++n;
    for (k = 0; k < n; ++k) { if (k && (n - k) % 3 == 0) *out++ = ','; *out++ = s[k]; }
    while ((*out++ = s[k++]) != 0) {}
}

static void draw(void)
{
    char t[80], big[80] = "";
    double v = 0;
    const char* err = 0;
    if (!cv_ensure()) return;
    cv_fill(0, 0, g_w, g_h, COL_BG);
    cv_box(12, 10, PAD_W - 18, 130, COL_PANEL, COL_BORDER);
    fd_draw(&g_f, 20, 18, PAD_W - 34, !g_done);
    if (g_done) v = g_c.ans; else err = g_f.len ? calc_run(&g_c, g_f.s, &v) : "";
    if (!err) { num_text(v, t); commas(t, big); }
    int n = (int)strlen(big), scale = n * 24 <= PAD_W - 40 ? 3 : 2;
    if (n * 16 > PAD_W - 40) num_text(v, big), n = (int)strlen(big);
    if (g_msg[0]) cv_text(24, 66, COL_DANGER, g_msg);
    else if (!err) cv_text_big(PAD_W - 20 - n * 8 * scale, 56 + (scale == 2 ? 8 : 0), scale, g_done ? COL_TEXT : COL_MUTED, big);
    if (!err && m_whole(v) == v && m_abs(v) >= 1 && m_abs(v) < 9007199254740992.0)
    {
        QWORD u = (QWORD)m_abs(v);
        char hex[24]; int h = 0;
        for (int s = 60; s >= 0; s -= 4) { int d = (int)(u >> s & 15); if (h || d) hex[h++] = "0123456789ABCDEF"[d]; }
        hex[h] = 0;
        snprintf(t, sizeof(t), "16진수 %s%s", v < 0 ? "-" : "", hex);
        cv_text(24, 114, COL_MUTED, t);
    }
    if (g_c.mem != 0) { char m[40]; num_text(g_c.mem, m); snprintf(t, sizeof(t), "M = %s", m); cv_text(PAD_W - 20 - text_width(t, (int)strlen(t)), 114, COL_ACCENT, t); }
    for (int i = 0; i < COUNT(g_key); ++i)
    {
        BUTTON b = key_box(i);
        if (i == COUNT(g_key) - 1) { cv_button(&b, 1); continue; }
        cv_box(b.x, b.y, b.w, b.h, digit_key(i) ? COL_PANEL : RGB_W32(226, 232, 240), COL_BORDER);
        cv_center(b.x, b.y, b.w, b.h, i == 5 ? COL_DANGER : COL_TEXT, b.label);
    }
    int x = PAD_W + 8, w = g_w - x - 12, rows = (g_h - 58) / 44;
    cv_text(x, 14, COL_TEXT, "계산 기록");
    cv_box(x, 36, w, g_h - 48, COL_PANEL, COL_BORDER);
    if (!g_pasts) cv_text_fit(x + 10, 46, w - 20, COL_MUTED, "예: 2*(3+4)^2,  sin 30,  100+10%");
    if (g_scroll > g_pasts - rows) g_scroll = g_pasts - rows;
    if (g_scroll < 0) g_scroll = 0;
    for (int i = 0; i < rows && i + g_scroll < g_pasts; ++i)
    {
        PAST* p = &g_past[g_pasts - 1 - g_scroll - i];
        commas(p->value, t);
        cv_text_fit(x + 10, 42 + i * 44, w - 20, COL_MUTED, p->expr);
        snprintf(big, sizeof(big), "= %s", t);
        cv_text_fit(x + 10, 60 + i * 44, w - 20, COL_TEXT, big);
    }
}

/* ------------------------------------------------------------------- input */
static void click(int mx, int my)
{
    for (int i = 0; i < COUNT(g_key); ++i)
    {
        BUTTON b = key_box(i);
        if (in_box(mx, my, b.x, b.y, b.w, b.h)) { press(i); return; }
    }
    if (in_box(mx, my, 20, 18, PAD_W - 34, 26)) { g_done = 0; fd_click(&g_f, 20, PAD_W - 34, mx); return; }
    int i = g_scroll + (my - 40) / 44, x = PAD_W + 8;
    if (my < 40 || mx < x || i < 0 || i >= g_pasts) return;
    PAST* p = &g_past[g_pasts - 1 - i];
    if ((my - 40) % 44 < 20) { fd_set(&g_f, p->expr); g_done = 0; g_msg[0] = 0; }     /* the expression, or its value */
    else put(p->value);
}

static LRESULT calc_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_PAINT: draw(); cv_present(w); return 0;
        case WM_LBUTTONDOWN: click(LP_X(lp), LP_Y(lp)); redraw(); return 0;
        case WM_MOUSEWHEEL: g_scroll -= WP_WHEEL(wp) / 120; redraw(); return 0;
        case WM_KEYDOWN:
            if (wp == VK_RETURN) equals();
            else if (wp == VK_ESCAPE) press(5);
            else if (wp == VK_UP && g_pasts) { fd_set(&g_f, g_past[g_pasts - 1].expr); g_done = 0; }
            else if (wp == 'C' && key_down(VK_CONTROL)) { char t[40]; if (g_done) { num_text(g_c.ans, t); clip_copy(t); } else clip_copy(g_f.s); }
            else if (fd_key(&g_f, (int)wp)) { g_done = 0; g_msg[0] = 0; }
            redraw();
            return 0;
        case WM_CHAR:
        {
            char s[2] = {(char)wp, 0};
            if (key_down(VK_CONTROL) || wp < 32 || wp > 126) return 0;
            if (wp == '=') equals(); else put(s);
            redraw();
            return 0;
        }
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(w, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    g_f.ascii = 1;
    fd_commit(&g_f);
    app_run(calc_proc, "JGCalc", "Calculator", WIN_W, WIN_H);
    app_resizable();
    app_loop();
}
