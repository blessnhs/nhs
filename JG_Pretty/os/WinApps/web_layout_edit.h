/* web_layout_edit.h - part of web_layout.c: text selection, text controls, :hover, zoom, inner scrolling. */

static NODE* node_at(WL_PAGE* p, int x, int y, int vy);

static int attached(const WL_PAGE* p, const NODE* n) { while (n && n != p->root) n = n->parent; return n != 0; }
static void set_focus(WL_PAGE* p, int ctl)
{
    if (p->focus == ctl) return;
    p->focus = ctl;
    if (p->hasFocus) p->dirty = maxi(p->dirty, 1);
}

/* ============================================================ text selection */
typedef struct { NODE* n; int off, score; } SPOT;

static void find_spot(WL_PAGE* p, NODE* n, int x, int y, int vy, SPOT* b)
{
    if (!n->tag || skip_node(n)) return;
    if (!is_fixed(n)) y -= sticky_dy(n, y - vy);
    int yy = is_fixed(n) ? vy : y;
    for (FRAG* f = n->frag; f; f = f->next)
    {
        if (f->node->tag || f->node->synth || !f->n || n->st->hidden) continue;
        int fx = n->ax + f->x, fy = n->ay - n->scy + f->y;
        if (fy + f->h < n->ct || fy > n->cb) continue;
        int dy = yy < fy - 2 ? fy - 2 - yy : yy > fy + f->h + 4 ? yy - fy - f->h - 4 : 0, dx = x < fx ? fx - x : x > fx + f->w ? x - fx - f->w : 0;
        int score = mini(dy, 100000) * 4000 + mini(dx, 3999);
        if (score >= b->score) continue;
        const STYLE* s = f->node->parent->st; float w = (float)fx + f->fx; int i = 0, prev = ' ';
        while (i < f->n)
        {
            int c, k = text_next(f->s + i, f->n - i, s, prev, &c); float cw = char_adv(c, prev, s); prev = c;
            if ((float)x < w + cw / 2) break;
            w += cw; i += k;
        }
        b->n = f->node; b->off = (int)(f->s - f->node->text) + i; b->score = score;
    }
    for (NODE* q = n->first; q; q = q->next) find_spot(p, q, x, y, vy, b);
}
/* state: 0 before the selection, 1 inside, 2 behind it */
static void mark_range(WL_PAGE* p, NODE* n, int* state)
{
    if (!n->tag)
    {
        int a = n == p->selA, b = n == p->selB, len = slen(n->text);
        n->sa = n->sb = 0;
        if (n->synth) return;
        if (a && b) { n->sa = mini(p->selAo, p->selBo); n->sb = maxi(p->selAo, p->selBo); *state = 2; }
        else if (a || b)
        {
            int off = a ? p->selAo : p->selBo;
            if (*state) { n->sb = off; *state = 2; } else { n->sa = off; n->sb = len; *state = 1; }
        }
        else if (*state == 1) n->sb = len;
        return;
    }
    for (NODE* q = n->first; q; q = q->next) mark_range(p, q, state);
}
static void mark_selection(WL_PAGE* p) { int st = p->selA && p->selB ? 0 : 2; mark_range(p, p->root, &st); }

void wl_sel_none(WL_PAGE* p)
{
    if (!p || !p->selA) return;
    p->selA = p->selB = 0;
    mark_selection(p);
}
/* Starts a selection at a point; word: selects the word there */
void wl_sel_start(WL_PAGE* p, int x, int y, int viewY, int word)
{
    if (!p || p->dirty) return;
    SPOT s = {0, 0, 0x7FFFFFFF};
    if (p->root->st) find_spot(p, p->root, x, y, viewY, &s);
    wl_sel_none(p);
    if (!s.n) return;
    p->selA = p->selB = s.n; p->selAo = p->selBo = s.off;
    if (!word || s.score >= 4000 * 20) return;
    const char* t = s.n->text;
    while (p->selAo > 0 && (is_name((u8)t[p->selAo - 1]))) --p->selAo;
    while (t[p->selBo] && is_name((u8)t[p->selBo])) ++p->selBo;
    mark_selection(p);
}
void wl_sel_drag(WL_PAGE* p, int x, int y, int viewY)
{
    SPOT s = {0, 0, 0x7FFFFFFF};
    if (!p || p->dirty || !p->selA) return;
    find_spot(p, p->root, x, y, viewY, &s);
    if (!s.n) return;
    p->selB = s.n; p->selBo = s.off;
    mark_selection(p);
}
static void edge_text(NODE* n, NODE** first, NODE** last)
{
    if (skip_node(n)) return;
    if (!n->tag) { if (!n->synth && n->text[0]) { if (!*first) *first = n; *last = n; } return; }
    if (is_replaced(n)) return;
    for (NODE* q = n->first; q; q = q->next) edge_text(q, first, last);
}
void wl_sel_all(WL_PAGE* p)
{
    NODE *a = 0, *b = 0;
    if (!p || p->dirty) return;
    edge_text(p->root, &a, &b);
    if (!a) return;
    p->selA = a; p->selAo = 0; p->selB = b; p->selBo = slen(b->text);
    mark_selection(p);
}

typedef struct { char* out; int cap, n, sp; const NODE* blk; } COPY;
static void copy_byte(COPY* c, const char* s, int k) { if (c->out && c->n + k < c->cap) memcpy(c->out + c->n, s, (unsigned)k); c->n += k; }
static void copy_sel(NODE* n, COPY* c)
{
    if (skip_node(n) || (n->tag && is_replaced(n))) return;
    if (tag_is(n, "br") && c->blk && c->n) { copy_byte(c, "\r\n", 2); c->sp = 1; }
    if (!n->tag && n->sb > n->sa && !n->synth)
    {
        const NODE* b = n->parent; int pre = n->parent->st->ws >= WS_PRE;
        while (b->parent && (disp_of(b) == D_INLINE || disp_of(b) == D_CONTENTS)) b = b->parent;
        if (blank_text(n->text) && !pre && b != c->blk) return;
        if (c->blk && b != c->blk)
        {
            if (disp_of(b) == D_CELL && b->prev && b->parent == c->blk->parent) copy_byte(c, "\t", 1); else copy_byte(c, "\r\n", 2);
            c->sp = 1;
        }
        c->blk = b;
        for (int i = n->sa; i < n->sb && n->text[i]; )
        {
            int cp, k = utf8_next(n->text + i, slen(n->text + i) < 4 ? slen(n->text + i) : 4, &cp); char o[2]; i += k;
            if (is_sp(cp) && !pre) { if (!c->sp) copy_byte(c, " ", 1); c->sp = 1; continue; }
            c->sp = 0; cp = cp == '\n' ? '\n' : ucs_to_kr(cp) ? cp : plain_char(cp);
            if (cp < 0x80) { o[0] = (char)cp; if (cp == '\n') copy_byte(c, "\r", 1); copy_byte(c, o, 1); continue; }
            int kr = ucs_to_kr(cp); o[0] = kr ? (char)(kr >> 8) : '?'; o[1] = (char)kr;
            copy_byte(c, o, kr ? 2 : 1);
        }
    }
    for (NODE* q = n->first; q; q = q->next) copy_sel(q, c);
}
/* Selected text in two-byte Korean; returns the length it needs (out may be 0) */
int wl_sel_text(WL_PAGE* p, char* out, int cap)
{
    COPY c = {out, cap, 0, 1, 0};
    if (!p || p->dirty || !p->selA) return 0;
    copy_sel(p->root, &c);
    if (out && cap > 0) out[mini(c.n, cap - 1)] = 0;
    return c.n;
}

/* ============================================================ text controls */
static int char_before(const char* t, int pos) { int i = 0, last = 0, c; while (t[i] && i < pos) { last = i; i += local_next(t + i, &c); } return last; }
static CTL* edit_ctl(WL_PAGE* p) { CTL* c = p && p->focus >= 0 ? &p->ctl[p->focus] : 0; return c && c->kind <= C_AREA ? c : 0; }

static void edit_erase(CTL* c)          /* removes what is selected */
{
    int a = mini(c->caret, c->mark), b = maxi(c->caret, c->mark), i = a;
    if (a != b) while ((c->val[i] = c->val[i + b - a])) ++i;
    c->caret = c->mark = a;
}
static int edit_width(const NODE* n) { return n->w - edge_w(n); }
static void area_pos(const CTL* c, const STYLE* s, int cw, int x, int y, int* pos)
{
    float fx = 0; int yy = 0, lh = maxi(1, (int)line_h(s)), i = 0, row = maxi(0, y) / lh * lh;
    *pos = 0;
    while (c->val[i])
    {
        int u, at = i; i += local_next(c->val + i, &u); float w = u >= ' ' ? char_width(u, s) : 0;
        if (u == '\n' || fx + w > (float)cw) { if (yy == row) return; fx = 0; yy += lh; if (u != '\n' && yy == row) *pos = at; }
        if (u == '\n') { if (yy == row) *pos = i; continue; }
        if (yy == row) { if ((float)x < fx + w / 2) return; *pos = i; }
        fx += w;
    }
    if (yy < row) *pos = i;
}
static int g_clickY;                    /* where the click was, for text areas */
static void edit_click(WL_PAGE* p, int x)
{
    CTL* c = edit_ctl(p); NODE* n = c ? c->node : 0;
    if (!n || !n->st || p->width <= 0) return;
    x -= n->ax + n->bd[3] + n->pd[3];
    if (c->kind == C_AREA)
    {
        int cx, cy, up; area_at(c, n->st, edit_width(n), c->caret, &cx, &cy);
        up = maxi(0, cy + (int)line_h(n->st) - (n->h - edge_h(n)));
        area_pos(c, n->st, edit_width(n), x, g_clickY - n->ay - n->bd[0] - n->pd[0] + (up > 0 ? up : 0), &c->caret);
    }
    else
    {
        float w = 0; int i = 0, u; x += line_shift(c, n->st, edit_width(n));
        while (c->val[i])
        {
            int k = local_next(c->val + i, &u); float cw = char_width(c->kind == C_PASS ? 0x2022 : u, n->st);
            if ((float)x < w + cw / 2) break;
            w += cw; i += k;
        }
        c->caret = i;
    }
    c->mark = c->caret;
}

/* The input helper works on the end of a buffer: the text behind the caret is taken away meanwhile */
char* wl_edit_open(WL_PAGE* p, int* cap)
{
    CTL* c = edit_ctl(p);
    if (!c) return 0;
    edit_erase(c);
    copy_out(p->tail, sizeof(p->tail), c->val + c->caret);
    c->val[c->caret] = 0;
    *cap = (int)sizeof(c->val) - slen(p->tail);
    return c->val;
}
void wl_edit_close(WL_PAGE* p)
{
    CTL* c = edit_ctl(p);
    if (!c) return;
    c->caret = c->mark = slen(c->val);
    copy_out(c->val + c->caret, (int)sizeof(c->val) - c->caret, p->tail);
    p->tail[0] = 0;
}
int wl_edit_kind(const WL_PAGE* p)      /* 0 none, 1 one line, 2 several lines, 3 no text: a button, box or list */
{
    if (!p || p->focus < 0) return 0;
    return p->ctl[p->focus].kind == C_AREA ? 2 : p->ctl[p->focus].kind < C_AREA ? 1 : 3;
}
int wl_edit_selected(const WL_PAGE* p) { return wl_edit_kind(p) && wl_edit_kind(p) < 3 && p->ctl[p->focus].caret != p->ctl[p->focus].mark; }

void wl_edit_insert(WL_PAGE* p, const char* text)
{
    int cap, o, u; char* v = wl_edit_open(p, &cap);
    if (!v) return;
    o = slen(v);
    for (int i = 0; text[i]; )
    {
        int k = local_next(text + i, &u);
        if (o + k >= cap) break;
        if (u == '\r' || (u == '\n' && p->ctl[p->focus].kind != C_AREA)) { i += k; continue; }
        v[o++] = text[i];
        if (k == 2) v[o++] = text[i + 1];
        i += k;
    }
    v[o] = 0;
    wl_edit_close(p);
}
int wl_edit_copy(WL_PAGE* p, char* out, int cap, int cut)
{
    CTL* c = edit_ctl(p); int a, b;
    if (!c || c->kind == C_PASS || c->caret == c->mark) return 0;
    a = mini(c->caret, c->mark); b = maxi(c->caret, c->mark);
    b = mini(b, a + cap - 1);
    memcpy(out, c->val + a, (unsigned)(b - a)); out[b - a] = 0;
    if (cut) edit_erase(c);
    return b - a;
}
/* key: 'L' 'R' 'U' 'D' arrows, 'H' home, 'E' end, 'X' delete, 'B' backspace, 'A' all. Returns 1 if the text changed. */
int wl_edit_key(WL_PAGE* p, int key, int shift)
{
    CTL* c = edit_ctl(p); int u, was;
    if (!c) return 0;
    NODE* n = c->node; was = c->caret;
    if (key == 'A') { c->mark = 0; c->caret = slen(c->val); return 0; }
    if (key == 'X' || key == 'B')
    {
        if (c->caret == c->mark)
        {
            if (key == 'B') c->caret = char_before(c->val, c->caret);
            else if (c->val[c->caret]) c->mark = c->caret + local_next(c->val + c->caret, &u);
        }
        was = c->caret != c->mark;
        edit_erase(c);
        return was;
    }
    if (key == 'L') c->caret = c->caret != c->mark && !shift ? mini(c->caret, c->mark) : char_before(c->val, c->caret);
    if (key == 'R') { if (c->caret != c->mark && !shift) c->caret = maxi(c->caret, c->mark); else if (c->val[c->caret]) c->caret += local_next(c->val + c->caret, &u); }
    if ((key == 'U' || key == 'D') && c->kind == C_AREA && n->st)
    {
        int x, y; area_at(c, n->st, edit_width(n), c->caret, &x, &y);
        y += (key == 'U' ? -1 : 1) * (int)line_h(n->st);
        if (y < 0) c->caret = 0; else area_pos(c, n->st, edit_width(n), x, y, &c->caret);
    }
    if (key == 'H') while (c->caret > 0 && !(c->kind == C_AREA && c->val[c->caret - 1] == '\n')) --c->caret;
    if (key == 'E') while (c->val[c->caret] && !(c->kind == C_AREA && c->val[c->caret] == '\n')) ++c->caret;
    if (!shift) c->mark = c->caret;
    (void)was;
    return 0;
}
/* Tab key: goes to the next control; returns its page y, -1 if there is none */
int wl_focus_next(WL_PAGE* p, int dir)
{
    if (!p || p->nctl == 0) return -1;
    for (int k = 1, i = p->focus < 0 ? (dir > 0 ? -1 : p->nctl) : p->focus; k <= p->nctl; ++k)
    {
        i = (i + dir + p->nctl) % p->nctl;
        CTL* c = &p->ctl[i];
        if (!c->node || c->kind == C_HIDDEN || c->disabled || !attached(p, c->node)) continue;
        NODE* q = c->node;
        while (q && q->st && q->st->disp != D_NONE) q = q->parent;
        if (q || c->node->st->hidden || c->node->w <= 0) continue;
        p->openSel = -1;
        set_focus(p, i);
        c->mark = 0; c->caret = slen(c->val);
        return is_fixed(c->node) ? -1 : c->node->ay;
    }
    return -1;
}

/* ============================================================ zoom, :hover, inner scrolling */
void wl_zoom(WL_PAGE* p, int percent)
{
    float z = (float)maxi(25, mini(500, percent)) / 100;
    if (p && p->zoom != z) { p->zoom = z; p->dirty = 2; }
}
/* The mouse moved; returns 1 if a :hover rule changes something */
int wl_hover(WL_PAGE* p, int x, int y, int viewY)
{
    int hit = 0;
    if (!p || p->dirty) return 0;
    NODE* t = x < 0 ? 0 : node_at(p, x, y, viewY);
    while (t && t->synth) t = t->parent;        /* those are gone after the next layout */
    if (t == p->hovNode) return 0;
    for (NODE* q = t; q; q = q->parent) q->hov |= 2;
    for (int pass = 0; pass < 2; ++pass)
        for (NODE* q = pass ? t : p->hovNode; q; q = q->parent)
        {
            int was = q->hov & 1, now = q->hov >> 1 & 1;
            if (was != now && !hit)
            {
                q->hov = 1;
                for (int i = 0; i < p->nhovc && !hit; ++i) hit = match_self(p, q, p->hovc[i]);
            }
            q->hov = (u8)(now | now << 1);
        }
    for (NODE* q = t; q; q = q->parent) q->hov = 1;
    p->hovNode = t;
    if (hit) p->dirty = maxi(p->dirty, 1);
    return hit;
}
/* Mouse wheel over a box that scrolls by itself; returns 0 if the page has to scroll */
int wl_wheel(WL_PAGE* p, int x, int y, int viewY, int dy)
{
    if (!p || p->dirty) return 0;
    for (NODE* n = node_at(p, x, y, viewY); n; n = n->parent)
    {
        FRAME* f = frame_of(p, n);
        if (f) { int ch = n->h - edge_h(n), to = maxi(0, mini(f->scroll + dy, f->sub->height - ch)); if (to != f->scroll) { f->scroll = to; return 1; } }
        if (n->st->ovf != 2 || n->sch <= n->h || !clips(p, n)) continue;
        int to = maxi(0, mini(n->scy + dy, n->sch - n->h));
        if (to == n->scy) continue;
        n->scy = to; place_all(p);
        return 1;
    }
    return 0;
}
/* Address of the picture at a point, as written in the page */
int wl_image_at(WL_PAGE* p, int x, int y, int viewY, char* out, int cap)
{
    NODE* n = p && !p->dirty ? node_at(p, x, y, viewY) : 0; const char* s = n && tag_is(n, "img") ? best_src(p, n) : 0;
    copy_out(out, cap, s ? s : "");
    return out[0] != 0;
}
