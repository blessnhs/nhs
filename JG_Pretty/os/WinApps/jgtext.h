/*
 * jgtext.h - a box with many lines of UTF-8 text: wrapping, selecting, copying, and typing with Korean input unless it is
 * read-only. Include after jgfield.h.
 */
#ifndef JGTEXT_H
#define JGTEXT_H

#define TEXT_CLIP 16000                                 /* bytes the clipboard of the system holds */
#define TEXT_UNDO 20

typedef struct {
    char* s; int len, cap, cur, anchor, limit, ro;
    int*  line; int lines, lineCap, width, dirty, top;  /* line: where the lines on the screen start */
    int   x, y, w, h, goalX;
    char  part[12]; int partLen, shown; JG_HANGUL_IME ime;
    struct { char* s; int len, cur; } undo[TEXT_UNDO]; int undos, lastKind;
} TEXTBOX;

static void tx_commit(TEXTBOX* t) { jg_ime_commit(&t->ime); t->partLen = t->shown = 0; t->part[0] = 0; }
static int  tx_rows(const TEXTBOX* t) { return (t->h - 8) / 18; }

static int tx_room(TEXTBOX* t, int more)
{
    if (t->len + more > t->limit) return 0;
    if (t->len + more + 1 <= t->cap) return 1;
    int cap = (t->len + more) * 3 / 2 + 256;
    char* p = (char*)malloc((QWORD)cap);
    if (!p) return 0;
    if (t->s) { memcpy(p, t->s, (QWORD)t->len + 1); free(t->s); } else p[0] = 0;
    t->s = p; t->cap = cap;
    return 1;
}

static void tx_undo_clear(TEXTBOX* t) { for (int i = 0; i < t->undos; ++i) free(t->undo[i].s); t->undos = t->lastKind = 0; }

/* kind: letters typed one after the other are one step; 0 is always a step of its own */
static void tx_undo_save(TEXTBOX* t, int kind)
{
    if (kind && kind == t->lastKind) return;
    char* c = (char*)malloc((QWORD)t->len + 1);
    if (!c) return;
    if (t->len) memcpy(c, t->s, (QWORD)t->len);
    c[t->len] = 0;
    if (t->undos == TEXT_UNDO) { free(t->undo[0].s); memmove(t->undo, t->undo + 1, sizeof(t->undo[0]) * (TEXT_UNDO - 1)); --t->undos; }
    t->undo[t->undos].s = c; t->undo[t->undos].len = t->len; t->undo[t->undos].cur = t->cur; ++t->undos;
    t->lastKind = kind;
}

static void tx_undo(TEXTBOX* t)
{
    tx_commit(t);
    if (!t->undos) return;
    --t->undos;
    free(t->s);
    t->s = t->undo[t->undos].s; t->len = t->undo[t->undos].len; t->cap = t->len + 1;
    t->cur = t->anchor = t->undo[t->undos].cur; t->lastKind = 0; t->dirty = 1;
}

static void tx_cut(TEXTBOX* t, int from, int n)
{
    memmove(t->s + from, t->s + from + n, (QWORD)(t->len - from - n) + 1);
    t->len -= n; t->dirty = 1;
    t->cur = t->anchor = from;
}

static int tx_put(TEXTBOX* t, const char* s, int n)     /* at the cursor */
{
    if (n <= 0 || !tx_room(t, n)) return 0;
    memmove(t->s + t->cur + n, t->s + t->cur, (QWORD)(t->len - t->cur) + 1);
    memcpy(t->s + t->cur, s, (QWORD)n);
    t->len += n; t->cur += n; t->anchor = t->cur; t->dirty = 1;
    return 1;
}

static void tx_set(TEXTBOX* t, const char* s, int n)
{
    tx_commit(t); tx_undo_clear(t);
    t->len = t->cur = t->anchor = t->top = 0; t->dirty = 1;
    if (tx_room(t, 0)) t->s[0] = 0;
    if (n > t->limit) { n = t->limit; while (n && ((BYTE)s[n] & 0xC0) == 0x80) --n; }
    if (n) tx_put(t, s, n);
    t->cur = t->anchor = 0;
}

static void tx_layout(TEXTBOX* t)                       /* long lines break behind a space when there is one */
{
    int w = t->w - 28;
    if (!t->dirty && w == t->width) return;
    t->width = w; t->dirty = 0; t->lines = 0;
    for (int i = 0; ; )
    {
        if (t->lines >= t->lineCap)
        {
            int cap = t->lineCap ? t->lineCap * 2 : 256;
            int* p = (int*)malloc((QWORD)cap * sizeof(int));
            if (!p) break;
            if (t->line) { memcpy(p, t->line, (QWORD)t->lines * sizeof(int)); free(t->line); }
            t->line = p; t->lineCap = cap;
        }
        t->line[t->lines++] = i;
        int x = 0, space = -1, k = i;
        while (k < t->len && t->s[k] != '\n')
        {
            int b = fd_bytes(t->s + k), cw = b > 1 ? 16 : 8;
            if (x + cw > w && k > i) break;
            x += cw; k += b;
            if (t->s[k - 1] == ' ') space = k;
        }
        if (k >= t->len) break;
        i = t->s[k] == '\n' ? k + 1 : space > i && t->s[k] != ' ' ? space : k;
    }
}

static int tx_line_of(const TEXTBOX* t, int at)
{
    int a = 0, b = t->lines - 1;
    while (a < b) { int m = (a + b + 1) / 2; if (t->line[m] <= at) a = m; else b = m - 1; }
    return a;
}

static int tx_line_end(const TEXTBOX* t, int l)         /* without the \n */
{
    int e = l + 1 < t->lines ? t->line[l + 1] : t->len;
    return l + 1 < t->lines && e > t->line[l] && t->s[e - 1] == '\n' ? e - 1 : e;
}

static int tx_at_x(const TEXTBOX* t, int l, int x)
{
    int at = t->line[l], e = tx_line_end(t, l), px = 0;
    while (at < e)
    {
        int b = fd_bytes(t->s + at), cw = b > 1 ? 16 : 8;
        if (px + cw / 2 > x) break;
        px += cw; at += b;
    }
    /* the end of a wrapped line is the start of the next one: stay on this one */
    if (at == e && l + 1 < t->lines && at > t->line[l] && t->line[l + 1] == at) { --at; while (at > t->line[l] && ((BYTE)t->s[at] & 0xC0) == 0x80) --at; }
    return at;
}

static void tx_scroll(TEXTBOX* t, int top)
{
    int max = t->lines - tx_rows(t);
    if (top > max) top = max;
    t->top = top < 0 ? 0 : top;
}

static void tx_show(TEXTBOX* t)                         /* the cursor into view */
{
    tx_layout(t);
    int l = tx_line_of(t, t->cur);
    if (l < t->top) tx_scroll(t, l);
    if (l >= t->top + tx_rows(t)) tx_scroll(t, l - tx_rows(t) + 1);
}

static int tx_sel(const TEXTBOX* t, int* a, int* b) { *a = t->cur < t->anchor ? t->cur : t->anchor; *b = t->cur < t->anchor ? t->anchor : t->cur; return *a < *b; }

static void tx_draw(TEXTBOX* t, int x, int y, int w, int h, int focus)
{
    int a, b;
    t->x = x; t->y = y; t->w = w; t->h = h;
    tx_layout(t); tx_scroll(t, t->top);
    tx_sel(t, &a, &b);
    cv_box(x, y, w, h, COL_PANEL, focus ? COL_ACCENT : COL_BORDER);
    for (int r = 0; r < tx_rows(t) && t->top + r < t->lines; ++r)
    {
        int l = t->top + r, s = t->line[l], e = tx_line_end(t, l), ly = y + 4 + r * 18;
        int f = a > s ? a : s, g = b < e ? b : e;
        if (f < g) cv_fill(x + 8 + fd_width(t->s + s, f - s, 0), ly, fd_width(t->s + f, g - f, 0), 18, COL_SELECT);
        cv_textn(x + 8, ly + 1, COL_TEXT, t->s + s, e - s);
        if (focus && !t->ro && tx_line_of(t, t->cur) == l) cv_fill(x + 8 + fd_width(t->s + s, t->cur - s, 0), ly + 1, 2, 16, COL_ACCENT);
    }
    if (t->lines > tx_rows(t))
    {
        int bar = (h - 4) * tx_rows(t) / t->lines;
        if (bar < 20) bar = 20;
        cv_fill(x + w - 12, y + 2, 10, h - 4, COL_BG);
        cv_fill(x + w - 11, y + 2 + (int)((long long)(h - 4 - bar) * t->top / (t->lines - tx_rows(t))), 8, bar, COL_MUTED);
    }
}

static int tx_from_mouse(TEXTBOX* t, int mx, int my)
{
    int l = t->top + (my < t->y + 4 ? -1 : (my - t->y - 4) / 18);
    tx_layout(t);
    if (l < 0) l = 0;
    if (l >= t->lines) return t->len;
    return tx_at_x(t, l, mx - t->x - 8);
}

static void tx_mouse(TEXTBOX* t, int mx, int my, int drag)      /* drag: the button is held; the selection grows */
{
    tx_commit(t); t->lastKind = 0; t->goalX = -1;
    if (mx >= t->x + t->w - 14 && t->lines > tx_rows(t) && !drag) { tx_scroll(t, (int)((long long)(my - t->y) * t->lines / t->h) - tx_rows(t) / 2); return; }
    if (!t->s) return;
    t->cur = tx_from_mouse(t, mx, my);
    if (!drag) t->anchor = t->cur;
    tx_show(t);
}

static void tx_drop_sel(TEXTBOX* t) { int a, b; if (tx_sel(t, &a, &b)) tx_cut(t, a, b - a); }

static void tx_ime_show(TEXTBOX* t)                     /* as fd_show in jgfield.h */
{
    char u[40];
    if (t->shown) tx_cut(t, t->cur - t->shown, t->shown);
    t->shown = 0;
    int done = t->ime.hasComp ? t->ime.compPos : t->partLen;
    if (done) tx_put(t, u, utf8_from_euckr(t->part, done, u, sizeof(u)));
    if (t->ime.hasComp)
    {
        int n = utf8_from_euckr(t->part + done, t->partLen - done, u, sizeof(u));
        if (tx_put(t, u, n)) t->shown = n;
        memmove(t->part, t->part + done, (QWORD)(t->partLen - done) + 1);
        t->partLen -= done; t->ime.compPos = 0;
    }
    else { t->partLen = 0; t->part[0] = 0; }
}

static void tx_char(TEXTBOX* t, int c)                  /* WM_CHAR */
{
    if (t->ro || c < 32 || c > 126) return;
    if (t->cur != t->anchor) { tx_commit(t); tx_undo_save(t, 0); tx_drop_sel(t); t->lastKind = 1; }
    else tx_undo_save(t, 1);
    jg_ime_input_char(&t->ime, t->part, sizeof(t->part), &t->partLen, c, JG_ImeIsKorean());
    tx_ime_show(t); tx_show(t);
    t->goalX = -1;
    if (c == ' ') t->lastKind = 0;
}

static int tx_copy(TEXTBOX* t)                          /* the selection, or everything when nothing is selected; 0 = too long */
{
    int a, b;
    if (!tx_sel(t, &a, &b)) { a = 0; b = t->len; }
    if (b - a > TEXT_CLIP) return 0;
    char* c = (char*)malloc((QWORD)(b - a) + 1);
    if (!c) return 0;
    if (b > a) memcpy(c, t->s + a, (QWORD)(b - a));
    c[b - a] = 0;
    if (b > a) clip_copy(c);
    free(c);
    return 1;
}

static void tx_paste(TEXTBOX* t)
{
    if (!OpenClipboard(g_win)) return;
    const char* c = (const char*)GetClipboardData(CF_TEXT);
    int n = c ? (int)strlen(c) : 0, k = 0;
    char *u = 0, *o = n ? (char*)malloc((QWORD)n * 4 + 8) : 0;
    if (o)
    {
        if (!utf8_valid(c, n) && (u = (char*)malloc((QWORD)n * 2 + 8)) != 0) { n = utf8_from_euckr(c, n, u, n * 2 + 8); c = u; }
        for (int i = 0; i < n; ++i)
            if (c[i] == '\t') { for (int j = 0; j < 4; ++j) o[k++] = ' '; } else if (c[i] == '\n' || (BYTE)c[i] >= 32) o[k++] = c[i];
        tx_undo_save(t, 0);
        tx_drop_sel(t); tx_put(t, o, k);
        free(o);
    }
    if (u) free(u);
    CloseClipboard();
}

static int tx_key(TEXTBOX* t, int vk)                   /* WM_KEYDOWN. 1 when the box used the key */
{
    int ctrl = key_down(VK_CONTROL), shift = key_down(VK_SHIFT), a, b, l;
    if (!t->s) return 0;
    if (ctrl && vk != VK_JGHOME && vk != VK_JGEND)
    {
        if (vk != 'A' && vk != 'C' && (t->ro || (vk != 'X' && vk != 'V' && vk != 'Z'))) return 0;
        tx_commit(t); t->goalX = -1;
        if (vk == 'A') { t->anchor = 0; t->cur = t->len; return 1; }
        if (vk == 'C') tx_copy(t);
        if (vk == 'X' && tx_sel(t, &a, &b) && tx_copy(t)) { tx_undo_save(t, 0); tx_drop_sel(t); }
        if (vk == 'V') tx_paste(t);
        if (vk == 'Z') tx_undo(t);
        if (vk != 'C') tx_show(t);
        return 1;
    }
    if (vk == VK_BACK && t->shown && !t->ro)
    {
        jg_ime_backspace(&t->ime, t->part, sizeof(t->part), &t->partLen);
        tx_ime_show(t); tx_show(t);
        return 1;
    }
    if (vk == VK_RETURN || vk == VK_BACK || vk == VK_DELETE)
    {
        if (t->ro) return 0;
        tx_commit(t); t->goalX = -1;
        tx_undo_save(t, vk == VK_RETURN || t->cur != t->anchor ? 0 : 2);
        if (tx_sel(t, &a, &b)) { tx_drop_sel(t); if (vk != VK_RETURN) { tx_show(t); return 1; } }
        if (vk == VK_RETURN) tx_put(t, "\n", 1);
        else if (vk == VK_BACK && t->cur > 0) { a = t->cur - 1; while (a > 0 && ((BYTE)t->s[a] & 0xC0) == 0x80) --a; tx_cut(t, a, t->cur - a); }
        else if (vk == VK_DELETE && t->cur < t->len) tx_cut(t, t->cur, fd_bytes(t->s + t->cur));
        tx_show(t);
        return 1;
    }
    if (vk != VK_LEFT && vk != VK_RIGHT && vk != VK_UP && vk != VK_DOWN && vk != VK_JGHOME && vk != VK_JGEND && vk != VK_JGPGUP && vk != VK_JGPGDN) return 0;
    tx_commit(t); tx_layout(t); t->lastKind = 0;
    if (t->ro && !shift)                                /* reading: the keys move the page */
    {
        if (vk == VK_UP || vk == VK_DOWN) tx_scroll(t, t->top + (vk == VK_UP ? -1 : 1));
        else if (vk == VK_JGPGUP || vk == VK_JGPGDN) tx_scroll(t, t->top + (vk == VK_JGPGUP ? -1 : 1) * (tx_rows(t) - 1));
        else if (vk == VK_JGHOME || vk == VK_JGEND) tx_scroll(t, vk == VK_JGHOME ? 0 : t->lines);
        return 1;
    }
    l = tx_line_of(t, t->cur);
    if (vk == VK_UP || vk == VK_DOWN || vk == VK_JGPGUP || vk == VK_JGPGDN)
    {
        int step = vk == VK_UP ? -1 : vk == VK_DOWN ? 1 : (vk == VK_JGPGUP ? -1 : 1) * (tx_rows(t) - 1);
        if (t->goalX < 0) t->goalX = fd_width(t->s + t->line[l], t->cur - t->line[l], 0);
        l += step;
        t->cur = l < 0 ? 0 : l >= t->lines ? t->len : tx_at_x(t, l, t->goalX);
    }
    else
    {
        t->goalX = -1;
        if (vk == VK_LEFT) { if (!shift && tx_sel(t, &a, &b)) t->cur = a; else if (t->cur > 0) { --t->cur; while (t->cur > 0 && ((BYTE)t->s[t->cur] & 0xC0) == 0x80) --t->cur; } }
        else if (vk == VK_RIGHT) { if (!shift && tx_sel(t, &a, &b)) t->cur = b; else if (t->cur < t->len) t->cur += fd_bytes(t->s + t->cur); }
        else if (vk == VK_JGHOME) t->cur = ctrl ? 0 : t->line[l];
        else t->cur = ctrl ? t->len : tx_line_end(t, l) == t->len ? t->len : tx_at_x(t, l, 1 << 20);
    }
    if (!shift) t->anchor = t->cur;
    tx_show(t);
    return 1;
}
#endif
