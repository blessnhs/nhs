/* filediff.c - compares two text files side by side for JG OS (Myers O(ND) line diff). */
#include "jgapp.h"

#define WIN_W 964
#define WIN_H 600
#define MAX_FILE (8U * 1024 * 1024)
#define MAX_LINES 200000
#define MAX_D 1500              /* more differences than this: the middle is shown as one block */
#define TOP_Y 72
#define ROW_H 17

enum { ID_LEFT = 1, ID_RIGHT, ID_SWAP, ID_PREV, ID_NEXT, ID_RELOAD, ID_SPACE };

typedef struct { const char* s; int n; DWORD hash; } LINE;
typedef struct { char path[PATH_CAP]; char* data; LINE* line; int count; } SIDE;
typedef struct { int a, b; BYTE same; } ROW;    /* line numbers, -1 = nothing on this side */

static SIDE g_side[2];
static ROW* g_row;
static int g_rows, g_top, g_left, g_blocks, g_block = -1, g_rough, g_ignoreSpace;
static char g_status[160] = "비교할 두 파일을 여세요.";

static const BUTTON g_buttons[] = {
    {8, 7, 96, 26, ID_LEFT, "왼쪽 파일"}, {108, 7, 112, 26, ID_RIGHT, "오른쪽 파일"}, {228, 7, 88, 26, ID_SWAP, "좌우 바꿈"},
    {332, 7, 88, 26, ID_PREV, "이전 차이"}, {424, 7, 88, 26, ID_NEXT, "다음 차이"},
    {528, 7, 96, 26, ID_RELOAD, "다시 읽기"}, {632, 7, 96, 26, ID_SPACE, "공백 무시"}
};
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

static void say(const char* s) { str_copy(g_status, s, sizeof(g_status)); }
static int is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }
static int rows(void) { return (g_h - TOP_Y - 26) / ROW_H; }
static int text_cols(void) { return (g_w / 2 - 56) / 8; }

static void side_free(SIDE* s)
{
    if (s->line) free(s->line);
    if (s->data) free(s->data);
    s->line = 0; s->data = 0; s->count = 0;
}

static void hash_lines(SIDE* s)
{
    for (int i = 0; i < s->count; ++i)
    {
        DWORD h = 2166136261U;
        for (int k = 0; k < s->line[i].n; ++k)
        {
            char c = s->line[i].s[k];
            if (g_ignoreSpace && is_space(c)) continue;
            h = (h ^ (BYTE)c) * 16777619U;
        }
        s->line[i].hash = h;
    }
}

static int side_load(SIDE* s, const char* path)
{
    DWORD size;
    char* d = (char*)file_load(path, MAX_FILE, &size);
    if (!d) { say("열 수 없습니다 (없음, 빈 파일, 8 MB 초과)."); return 0; }
    int count = 0;
    for (DWORD i = 0; i < size; ++i)
    {
        if (!d[i]) { free(d); say("글 파일이 아닙니다."); return 0; }
        if (d[i] == '\n' || i + 1 == size) ++count;
    }
    LINE* l = count <= MAX_LINES ? (LINE*)malloc(sizeof(LINE) * ((unsigned)count + 1)) : 0;
    if (!l) { free(d); say("줄이 너무 많습니다."); return 0; }
    int n = 0;
    for (DWORD i = 0; i < size && n < count; )
    {
        DWORD e = i;
        while (e < size && d[e] != '\n') ++e;
        l[n].s = d + i;
        l[n].n = (int)(e - i);
        /* Windows and Unix line ends count as equal */
        if (e > i && d[e - 1] == '\r') --l[n].n;
        ++n;
        i = e + 1;
    }
    side_free(s);
    s->data = d; s->line = l; s->count = n;
    if (path != s->path) str_copy(s->path, path, sizeof(s->path));
    return 1;
}

static int same_line(int a, int b)
{
    const LINE *x = &g_side[0].line[a], *y = &g_side[1].line[b];
    if (x->hash != y->hash) return 0;
    if (!g_ignoreSpace) return x->n == y->n && !memcmp(x->s, y->s, (unsigned)x->n);
    int i = 0, k = 0;
    while (1)
    {
        while (i < x->n && is_space(x->s[i])) ++i;
        while (k < y->n && is_space(y->s[k])) ++k;
        if (i == x->n || k == y->n) return i == x->n && k == y->n;
        if (x->s[i++] != y->s[k++]) return 0;
    }
}

/*
 * Marks the lines of [a0, a1) and [b0, b1) that match. Myers' greedy search: v[k] is the
 * furthest point on diagonal k; a copy of v per step lets the path be walked back.
 */
static int match_middle(int a0, int a1, int b0, int b1, BYTE* keepA, BYTE* keepB)
{
    int n = a1 - a0, m = b1 - b0, limit = n + m < MAX_D ? n + m : MAX_D, found = -1;
    if (!n || !m) return 1;
    int* v = (int*)malloc(sizeof(int) * (unsigned)(2 * limit + 3));
    int** trace = (int**)malloc(sizeof(int*) * (unsigned)(limit + 1));
    int steps = 0;
    if (v && trace)
    {
        int* mid = v + limit + 1;
        mid[1] = 0;
        for (int d = 0; d <= limit && found < 0; ++d)
        {
            /* State before step d, diagonals -d..d */
            int* copy = (int*)malloc(sizeof(int) * (unsigned)(2 * d + 1));
            if (!copy) break;
            for (int k = -d; k <= d; ++k) copy[k + d] = d ? mid[k] : 0;
            trace[steps++] = copy;
            for (int k = -d; k <= d; k += 2)
            {
                int x = k == -d || (k != d && mid[k - 1] < mid[k + 1]) ? mid[k + 1] : mid[k - 1] + 1;
                int y = x - k;
                while (x < n && y < m && y >= 0 && same_line(a0 + x, b0 + y)) { ++x; ++y; }
                mid[k] = x;
                if (x >= n && y >= m) { found = d; break; }
            }
        }
    }
    if (found >= 0)
    {
        int x = n, y = m;
        for (int d = found; d > 0; --d)
        {
            const int* p = trace[d] + d;
            int k = x - y;
            int down = k == -d || (k != d && p[k - 1] < p[k + 1]);
            int pk = down ? k + 1 : k - 1;
            int px = p[pk], py = px - pk;
            while (x > px && y > py && x > 0 && y > 0 && (down ? y > py + 1 : x > px + 1)) { --x; --y; keepA[a0 + x] = keepB[b0 + y] = 1; }
            x = px; y = py;
        }
        while (x > 0 && y > 0) { --x; --y; keepA[a0 + x] = keepB[b0 + y] = 1; }
    }
    for (int i = 0; i < steps; ++i) free(trace[i]);
    if (trace) free(trace);
    if (v) free(v);
    return found >= 0;
}

static void compare(void)
{
    SIDE *l = &g_side[0], *r = &g_side[1];
    if (g_row) free(g_row);
    g_row = 0;
    g_rows = g_top = g_left = g_blocks = g_rough = 0;
    g_block = -1;
    if (!l->data || !r->data) { say(l->data || r->data ? "나머지 한 파일을 여세요." : "비교할 두 파일을 여세요."); return; }
    hash_lines(l); hash_lines(r);

    BYTE* keepA = (BYTE*)malloc((unsigned)l->count + 1);
    BYTE* keepB = (BYTE*)malloc((unsigned)r->count + 1);
    g_row = (ROW*)malloc(sizeof(ROW) * (unsigned)(l->count + r->count + 1));
    if (!keepA || !keepB || !g_row)
    {
        if (keepA) free(keepA);
        if (keepB) free(keepB);
        if (g_row) free(g_row);
        g_row = 0;
        say("메모리가 부족합니다.");
        return;
    }
    memset(keepA, 0, (unsigned)l->count + 1);
    memset(keepB, 0, (unsigned)r->count + 1);
    int a0 = 0, b0 = 0, a1 = l->count, b1 = r->count;
    while (a0 < a1 && b0 < b1 && same_line(a0, b0)) { keepA[a0++] = 1; keepB[b0++] = 1; }
    while (a1 > a0 && b1 > b0 && same_line(a1 - 1, b1 - 1)) { keepA[--a1] = 1; keepB[--b1] = 1; }
    g_rough = !match_middle(a0, a1, b0, b1, keepA, keepB);

    int a = 0, b = 0, added = 0, removed = 0;
    while (a < l->count || b < r->count)
    {
        if (a < l->count && b < r->count && keepA[a] && keepB[b])
        {
            ROW w = {a++, b++, 1};
            g_row[g_rows++] = w;
            continue;
        }
        /* A block of changes: removed and added lines next to each other */
        ++g_blocks;
        while ((a < l->count && !keepA[a]) || (b < r->count && !keepB[b]))
        {
            ROW w = {-1, -1, 0};
            if (a < l->count && !keepA[a]) { w.a = a++; ++removed; }
            if (b < r->count && !keepB[b]) { w.b = b++; ++added; }
            g_row[g_rows++] = w;
        }
    }
    free(keepA); free(keepB);
    if (!g_blocks) say("두 파일의 내용이 같습니다.");
    else snprintf(g_status, sizeof(g_status), "차이 %d곳, 왼쪽에만 %d줄, 오른쪽에만 %d줄%s", g_blocks, removed, added,
                  g_rough ? " (차이가 많아 대략 비교)" : "");
}

static void scroll_to(int row)
{
    int last = g_rows - rows();
    if (row > last) row = last;
    g_top = row > 0 ? row : 0;
}

static void jump(int by)
{
    if (!g_blocks) return;
    g_block = g_block < 0 ? (by > 0 ? 0 : g_blocks - 1) : (g_block + by + g_blocks) % g_blocks;
    for (int i = 0, n = -1; i < g_rows; ++i)
        if (!g_row[i].same && (!i || g_row[i - 1].same) && ++n == g_block)
        {
            scroll_to(i > 3 ? i - 3 : 0);
            return;
        }
}

/* Part of a line from column g_left, tabs as spaces */
static void draw_line(int x, int y, const LINE* l, DWORD col)
{
    char text[512];
    int o = 0, c = 0, first = -1, max = text_cols();
    for (int i = 0; i < l->n; )
    {
        int k = ch_bytes(l->s + i, l->n - i);
        char ch = l->s[i];
        int w = ch == '\t' ? 4 - c % 4 : k > 1 ? 2 : 1;
        if (c + w > g_left + max || o > (int)sizeof(text) - 8) break;
        if (c >= g_left)
        {
            if (first < 0) first = c;
            if (ch == '\t') for (int t = 0; t < w; ++t) text[o++] = ' ';
            else if (k == 1 && ((BYTE)ch < 0x20 || (BYTE)ch >= 0x7F)) text[o++] = '.';
            else for (int t = 0; t < k; ++t) text[o++] = l->s[i + t];
        }
        c += w; i += k;
    }
    if (o) cv_textn(x + (first - g_left) * 8, y, col, text, o);
}

static void draw(void)
{
    static const DWORD tint[2] = {RGB_W32(254, 226, 226), RGB_W32(220, 252, 231)};
    char s[32];
    if (!cv_ensure()) return;
    int half = g_w / 2;
    cv_fill(0, 0, g_w, g_h, COL_BG);
    for (int i = 0; i < COUNT(g_buttons); ++i) cv_button(&g_buttons[i], g_buttons[i].id == ID_SPACE && g_ignoreSpace);
    for (int k = 0; k < 2; ++k)
    {
        const SIDE* side = &g_side[k];
        int x = k * half;
        cv_text_fit(x + 10, 44, half - 20, side->data ? COL_ACCENT : COL_MUTED, side->data ? side->path : "(파일 없음)");
        cv_fill(x + 4, TOP_Y - 4, half - 8, rows() * ROW_H + 8, COL_PANEL);
        for (int r = 0; r < rows() && g_top + r < g_rows; ++r)
        {
            const ROW* w = &g_row[g_top + r];
            int n = k ? w->b : w->a, y = TOP_Y + r * ROW_H;
            if (!w->same) cv_fill(x + 4, y, half - 8, ROW_H, n < 0 ? COL_BORDER : tint[k]);
            if (n < 0) continue;
            snprintf(s, sizeof(s), "%5d", n + 1);
            cv_text(x + 6, y, COL_MUTED, s);
            draw_line(x + 52, y, &side->line[n], COL_TEXT);
        }
    }
    cv_text_fit(10, g_h - 20, 620, g_blocks ? COL_DANGER : COL_MUTED, g_status);
    if (g_blocks && g_block >= 0)
    {
        snprintf(s, sizeof(s), "%d / %d", g_block + 1, g_blocks);
        cv_text(g_w - 12 - text_width(s, (int)strlen(s)), g_h - 20, COL_MUTED, s);
    }
}

static void command(int id)
{
    char path[PATH_CAP] = "";
    switch (id)
    {
        case ID_LEFT: case ID_RIGHT:
            if (ask_path(path, id == ID_LEFT ? "Left file" : "Right file", 0) && side_load(&g_side[id == ID_RIGHT], path)) compare();
            break;
        case ID_SWAP: { SIDE t = g_side[0]; g_side[0] = g_side[1]; g_side[1] = t; compare(); break; }
        case ID_RELOAD:
        {
            int ok = 1;
            for (int k = 0; k < 2; ++k) if (g_side[k].data && !side_load(&g_side[k], g_side[k].path)) ok = 0;
            if (ok) compare();
            break;
        }
        case ID_SPACE: g_ignoreSpace = !g_ignoreSpace; compare(); break;
        case ID_PREV: jump(-1); break;
        case ID_NEXT: jump(1); break;
    }
}

static LRESULT diff_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_PAINT: draw(); cv_present(w); return 0;
        case WM_LBUTTONDOWN: command(button_hit(g_buttons, COUNT(g_buttons), LP_X(lp), LP_Y(lp))); redraw(); return 0;
        case WM_MOUSEWHEEL: scroll_to(g_top + (WP_WHEEL(wp) > 0 ? -3 : 3)); redraw(); return 0;
        case WM_KEYDOWN:
            switch ((int)wp)
            {
                case VK_UP: scroll_to(g_top - 1); break;
                case VK_DOWN: scroll_to(g_top + 1); break;
                case VK_JGPGUP: scroll_to(g_top - rows()); break;
                case VK_JGPGDN: scroll_to(g_top + rows()); break;
                case VK_JGHOME: g_left = 0; scroll_to(0); break;
                case VK_JGEND: scroll_to(g_rows); break;
                case VK_LEFT: g_left = g_left > 8 ? g_left - 8 : 0; break;
                case VK_RIGHT: if (g_left < 4000) g_left += 8; break;
                case 'N': jump(1); break;
                case 'P': jump(-1); break;
            }
            redraw();
            return 0;
        case WM_DESTROY:
            side_free(&g_side[0]); side_free(&g_side[1]);
            if (g_row) free(g_row);
            g_row = 0; g_rows = 0;
            cv_free();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcA(w, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    char path[PATH_CAP];
    app_run(diff_proc, "JGFileDiff", "File Compare", WIN_W, WIN_H);
    app_resizable();
    cv_ensure();
    if (arg_path(path, sizeof(path)) && side_load(&g_side[0], path)) compare();
    app_loop();
}
