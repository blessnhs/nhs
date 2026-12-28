/* web_layout_box.h - part of web_layout.c: sizes and positions of all boxes.
 * Widths and heights are those of the border box. */

typedef struct { int l, r, t, b, side; } FLT;
typedef struct { FLT* f; int n, cap; } BFC;      /* floats, in coordinates of the box that owns the context */

static void lay(WL_PAGE* p, NODE* n, int w, int cbh, BFC* bf, int bx, int by);
static void lay_own(WL_PAGE* p, NODE* n, int w, int cbh) { BFC f = {0, 0, 0}; lay(p, n, w, cbh, &f, 0, 0); }

static float len_f(LEN l, float base)
{
    float v = l.v + l.p * base / 100, x;
    if (l.m && l.m->hi && v > (x = l.m->hiv + l.m->hip * base / 100)) v = x;
    if (l.m && l.m->lo && v < (x = l.m->lov + l.m->lop * base / 100)) v = x;
    return v;
}
static int len_at(LEN l, int base) { float v = len_f(l, (float)base); return (int)(v >= 0 ? v + 0.5f : v - 0.5f); }
static int disp_of(const NODE* n) { return n->st ? (n->st->disp == D_INLINE && n->hasBlock ? D_BLOCK : n->st->disp) : D_NONE; }
static int is_inline(const NODE* n) { int d = n->tag ? disp_of(n) : D_INLINE; return d == D_INLINE || d == D_IBLOCK || d == D_IFLEX || (d == D_CONTENTS && !n->hasBlock); }
static int skip_node(const NODE* n) { return n->tag && (!n->st || n->st->disp == D_NONE); }
static int is_abs(const NODE* n) { return n->tag && n->st->pos >= P_ABS; }
static int is_flexbox(int d) { return d == D_FLEX || d == D_IFLEX; }

static void box_edges(NODE* n, int cbw)
{
    STYLE* s = n->st;
    n->mgauto = 0;
    for (int i = 0; i < 4; ++i)
    {
        n->bd[i] = (int)s->bw[i];
        n->pd[i] = maxi(0, len_at(s->pd[i], cbw));
        n->mg[i] = s->mg[i].set ? len_at(s->mg[i], cbw) : 0;
        if (!s->mg[i].set) n->mgauto |= (u8)(1 << i);
    }
}
static int edge_w(const NODE* n) { return n->bd[1] + n->bd[3] + n->pd[1] + n->pd[3]; }
static int edge_h(const NODE* n) { return n->bd[0] + n->bd[2] + n->pd[0] + n->pd[2]; }
static int mg_w(const NODE* n) { return n->mg[1] + n->mg[3]; }
static int mg_h(const NODE* n) { return n->mg[0] + n->mg[2]; }
static int clamp_w(const NODE* n, int w, int cbw)
{
    const STYLE* s = n->st; int e = s->bbox ? 0 : edge_w(n);
    if (s->maxw.set) w = mini(w, len_at(s->maxw, cbw) + e);
    if (s->minw.set) w = maxi(w, len_at(s->minw, cbw) + e);
    return mini(200000, maxi(w, edge_w(n)));
}
static int spec_w(const NODE* n, int cbw) { return len_at(n->st->w, cbw) + (n->st->bbox ? 0 : edge_w(n)); }
static int clamp_h(const NODE* n, int h, int cbh)
{
    const STYLE* s = n->st; int e = s->bbox ? 0 : edge_h(n);
    if (s->maxh.set && (s->maxh.p == 0 || cbh >= 0)) h = mini(h, len_at(s->maxh, maxi(0, cbh)) + e);
    if (s->minh.set && (s->minh.p == 0 || cbh >= 0)) h = maxi(h, len_at(s->minh, maxi(0, cbh)) + e);
    return mini(4000000, maxi(h, edge_h(n)));
}
/* The height if the style gives one; cbh -1: height of the container is not known yet */
static int spec_h(const NODE* n, int cbh, int* out)
{
    const STYLE* s = n->st;
    if (!s->h.set || (s->h.p != 0 && cbh < 0)) return 0;
    *out = len_at(s->h, maxi(0, cbh)) + (s->bbox ? 0 : edge_h(n));
    return 1;
}

/* ============================================================ images and form controls */
static NODE* option_at(NODE* sel, int k)
{
    for (NODE* o = sel->first; o; o = o->next)
    {
        if (tag_is(o, "option")) { if (!k--) return o; }
        else if (tag_is(o, "optgroup")) for (NODE* q = o->first; q; q = q->next) if (tag_is(q, "option") && !k--) return q;
    }
    return 0;
}
static const char* option_text(NODE* o) { return o && o->first && o->first->text ? o->first->text : ""; }

static void svg_size(NODE* n, int* w, int* h)
{
    const char *a = attr_of(n, "width"), *b = attr_of(n, "height"), *v = attr_of(n, "viewbox"); float box[4] = {0, 0, 0, 0};
    for (int i = 0; v && i < 4; ++i) { while (is_sp((u8)*v) || *v == ',') ++v; box[i] = bound(css_num(&v), 10000); }
    *w = a && is_digit(*a) && !find_i(a, "%") ? num_attr(n, "width", 0) : 0;
    *h = b && is_digit(*b) && !find_i(b, "%") ? num_attr(n, "height", 0) : 0;
    if (!*w && *h && box[3] > 0) *w = (int)((float)*h * box[2] / box[3]);
    if (*w && !*h && box[2] > 0) *h = (int)((float)*w * box[3] / box[2]);
    if (!*w) *w = box[2] >= 1 ? (int)box[2] : 24;
    if (!*h) *h = box[3] >= 1 ? (int)box[3] : 24;
}
/* A list that is always open: how many lines it shows, 0 for the usual one */
static int list_rows(const NODE* n) { int k = num_attr(n, "size", attr_of(n, "multiple") ? 4 : 1); return k > 1 ? mini(k, 100) : 0; }
static void control_size(WL_PAGE* p, NODE* n, int* w, int* h)
{
    CTL* c = &p->ctl[n->ctl - 1]; STYLE* s = n->st; float ch = s->fs * 0.55f; NODE* o;
    *h = (int)line_h(s);
    switch (c->kind)
    {
        case C_RANGE: *w = 129; *h = 16; break;
        case C_COLOR: *w = 44; *h = 22; break;
        case C_CHECK: case C_RADIO: *w = *h = (int)(12 * p->zoom + 0.5f); break;
        case C_SUBMIT: case C_BUTTON: case C_RESET: *w = ieq(attr_of(n, "type") ? attr_of(n, "type") : "", "file") ? (*h += 6, 250) : local_px(c->val, s, 0); break;
        case C_AREA: *w = (int)((float)num_attr(n, "cols", 20) * char_width('0', s)) + 15; *h = (int)((float)num_attr(n, "rows", 2) * line_h(s)); break;
        case C_SELECT:
            *w = 0; *h += 3;
            for (int i = 0; i < 500 && (o = option_at(n, i)); ++i) *w = maxi(*w, text_px(option_text(o), slen(option_text(o)), s));
            *w += s->noapp ? 0 : 23;
            if (s->noapp) *h -= 3;
            else if (list_rows(n)) { *w -= 19; for (int i = 0; i < 500 && (o = option_at(n, i)); ++i) if (tag_is(o->parent, "optgroup")) { *w += 20; break; } *h = list_rows(n) * ((int)line_h(s) + 2); }
            break;
        default: *w = (int)((float)num_attr(n, "size", 20) * ch) + 8; break;
    }
}
static int zoomed(const WL_PAGE* p, int v) { return p->zoom == 1 ? v : (int)((float)v * p->zoom + 0.5f); }
static void replaced_size(WL_PAGE* p, NODE* n, int cbw, int cbh, int* ow, int* oh)
{
    STYLE* s = n->st; int iw = 300, ih = 150, ratio = 1; float keepz = p->zoom; if (s->zm > 0) p->zoom = s->zm; IMG* im = n->img ? &p->img[n->img - 1] : 0;
    if (n->ctl && !im) { ratio = 0; control_size(p, n, &iw, &ih); }
    else if (tag_is(n, "svg")) { svg_size(n, &iw, &ih); iw = zoomed(p, iw); ih = zoomed(p, ih); }
    else if (im && im->state == 2 && !tag_is(n, "canvas")) { iw = zoomed(p, im->w); ih = zoomed(p, im->h); }
    else if (tag_is(n, "img"))
    {
        const char* alt = attr_of(n, "alt");
        iw = zoomed(p, num_attr(n, "width", 0)); ih = zoomed(p, num_attr(n, "height", 0));        /* room for an image that is still loading */
        if (!iw || !ih) { iw = ih = ratio = 0; if ((!im || im->state == 3) && alt && *alt) { iw = mini(200, text_px(alt, slen(alt), s)); ih = (int)line_h(s); } }
    }
    else if (tag_is(n, "audio")) { ih = attr_of(n, "controls") ? 40 : 0; ratio = 0; }
    else { iw = zoomed(p, maxi(1, num_attr(n, "width", 300))); ih = zoomed(p, maxi(1, num_attr(n, "height", 150))); }

    int ew = edge_w(n), eh = edge_h(n), h = 0, w, haveH = spec_h(n, cbh, &h), haveW = s->w.set;
    if (s->ratio > 0) { iw = (int)(1000 * s->ratio); ih = 1000; ratio = 1; }
    float k = ratio && iw && ih ? (float)ih / (float)iw : 0;
    if (haveW) w = spec_w(n, cbw);
    else if (haveH && k > 0) w = (int)((float)(h - eh) / k + 0.5f) + ew;
    else if (s->ratio > 0) w = cbw - mg_w(n);
    else w = iw + ew;
    int cw = clamp_w(n, w, cbw);
    if (!haveH) h = k > 0 ? (int)((float)(cw - ew) * k + 0.5f) + eh : ih + eh;
    int hh = clamp_h(n, h, cbh);
    if (hh != h && !haveW && k > 0) cw = clamp_w(n, (int)((float)(hh - eh) / k + 0.5f) + ew, cbw);
    *ow = cw; *oh = hh; p->zoom = keepz;
}

/* ============================================================ narrowest and widest useful width */
static int cjk(int c) { return (c >= 0x1100 && c < 0x2000) || (c >= 0x2E80 && c < 0xD7B0) || (c >= 0xF900 && c < 0xFB00) || (c >= 0xFF00 && c < 0xFFF0); }
static void minmax(WL_PAGE* p, NODE* n, int* mn, int* mx);

typedef struct { int mn, mx; float line, word; } MM;
static int up_px(float w) { return (int)(w + 0.98f); }
static void mm_word(MM* m) { m->mn = maxi(m->mn, up_px(m->word)); m->word = 0; }
static void mm_line(MM* m) { mm_word(m); m->mx = maxi(m->mx, up_px(m->line)); m->line = 0; }
static void mm_add(MM* m, float w) { m->line += w; m->word += w; }

static void mm_text(NODE* q, MM* m)
{
    const STYLE* s = q->parent->st; int n = slen(q->text), nb = s->ws == WS_NOWRAP || s->ws == WS_PRE, keep = s->ws == WS_PRE || s->ws == WS_PREWRAP, sp = m->line == 0, prev = ' ', d; float w = 0;
    for (int i = q->skip; i < n; )
    {
        int c, k = utf8_next(q->text + i, n - i, &c);
        if (is_sp(c))
        {
            i += k; prev = ' ';
            mm_add(m, w); w = 0;
            if (c == '\n' && s->ws >= WS_PRE) { mm_line(m); sp = 1; continue; }
            if (sp && !keep) continue;
            sp = 1;
            if (!nb) mm_word(m);
            m->line += char_width(' ', s);
            if (nb) m->word += char_width(' ', s);
            continue;
        }
        sp = 0;
        if (!nb && ((c == 0xAD && !s->hyph) || c == 0x200B)) { mm_add(m, w); if (c == 0xAD) { m->word += char_width('-', s); mm_word(m); } else mm_word(m); w = 0; i += k; continue; }
        if (!nb && ((cjk(c) && s->wbreak != 2) || s->wbreak == 1)) { mm_add(m, w); w = 0; mm_word(m); }
        i += text_next(q->text + i, n - i, s, prev, &d);
        w += char_adv(d, prev, s); prev = d;
    }
    mm_add(m, w);
}
static void mm_inline(WL_PAGE* p, NODE* q, MM* m)
{
    if (!q->tag) { mm_text(q, m); return; }
    if (skip_node(q) || is_abs(q)) return;
    if (tag_is(q, "br")) { mm_line(m); return; }
    int d = disp_of(q);
    if ((d == D_INLINE || d == D_CONTENTS) && !is_replaced(q))
    {
        box_edges(q, 0);
        mm_add(m, q->mg[3] + q->pd[3] + q->bd[3]);
        for (NODE* k = q->first; k; k = k->next) mm_inline(p, k, m);
        mm_add(m, q->mg[1] + q->pd[1] + q->bd[1]);
        return;
    }
    int a, b, nb = q->parent->st->ws == WS_NOWRAP; minmax(p, q, &a, &b);
    if (!nb) mm_word(m);
    m->word += a + mg_w(q); m->line += b + mg_w(q);
    if (!nb) mm_word(m);
}
/* border-collapse: neighbours share a border when every cell of the first row has one on both sides */
static void cell_overlap(const NODE* t, int* ox, int* oy)
{
    int x = 1000, y = 1000, k = 0; const NODE* r = t;
    *ox = *oy = 0;
    if (!t->st->collapse) return;
    while (r && !(r->tag && r->st && disp_of(r) == D_ROW)) { const NODE* q = r->first; while (q && !(q->tag && q->st && (disp_of(q) == D_ROW || disp_of(q) == D_ROWGROUP))) q = q->next; r = q; }
    for (const NODE* q = r ? r->first : 0; q; q = q->next) if (q->tag && q->st && disp_of(q) == D_CELL) { ++k; x = mini(x, mini((int)q->st->bw[1], (int)q->st->bw[3])); y = mini(y, mini((int)q->st->bw[0], (int)q->st->bw[2])); }
    if (k) { *ox = x; *oy = y; }
}
/* The width of a cell is a wish: the column may become as narrow as the content (after minmax) */
static int cell_min(const NODE* q, int a)
{
    const STYLE* s = q->st;
    if (!s->w.set || s->w.p != 0) return a;
    int m = q->minin;
    if (s->minw.set && s->minw.p == 0) m = maxi(m, len_at(s->minw, 0) + (s->bbox ? 0 : edge_w(q)));
    return m;
}
static void mm_row(WL_PAGE* p, NODE* r, int* cmn, int* cmx, int* nc)
{
    int c = 0, a, b;
    for (NODE* q = r->first; q && c < 64; q = q->next)
    {
        if (!q->tag || skip_node(q) || is_abs(q)) continue;
        int k = mini(q->colspan, 64 - c); minmax(p, q, &a, &b); a = cell_min(q, a);
        for (int i = 0; i < k; ++i) { cmn[c + i] = maxi(cmn[c + i], a / k); cmx[c + i] = maxi(cmx[c + i], b / k); }
        c += k;
    }
    *nc = maxi(*nc, c);
}
/* Widths from <col>: px (0 none) and percent */
static void table_cols(const NODE* n, int* px, float* pc, int cap)
{
    int c = 0;
    for (const NODE* g = n->first; g && c < cap; g = g->next)
    {
        int grp = tag_is(g, "colgroup"), any = 0;
        if (!grp && !tag_is(g, "col")) continue;
        for (const NODE* q = grp ? g->first : g; q && c < cap; q = grp ? q->next : 0)
        {
            if (!tag_is(q, "col")) continue;
            any = 1;
            for (int k = maxi(1, mini(cap, num_attr(q, "span", 1))); k > 0 && c < cap; --k, ++c)
                if (q->st && q->st->w.set) { if (q->st->w.p > 0) pc[c] = q->st->w.p; else px[c] = (int)(q->st->w.v + 0.5f); }
        }
        if (grp && !any)
            for (int k = maxi(1, mini(cap, num_attr(g, "span", 1))); k > 0 && c < cap; --k, ++c)
                if (g->st && g->st->w.set) { if (g->st->w.p > 0) pc[c] = g->st->w.p; else px[c] = (int)(g->st->w.v + 0.5f); }
    }
}
static void mm_table(WL_PAGE* p, NODE* n, MM* m)
{
    int cmn[64], cmx[64], nc = 0, a, b;
    memset(cmn, 0, sizeof(cmn)); memset(cmx, 0, sizeof(cmx));
    if (n->cells == 1) mm_row(p, n, cmn, cmx, &nc);
    else for (NODE* g = n->first; g; g = g->next)
    {
        if (!g->tag || skip_node(g) || is_abs(g)) continue;
        int gd = disp_of(g);
        if (gd == D_BLOCK) { minmax(p, g, &a, &b); m->mn = maxi(m->mn, a); continue; }
        for (NODE* r = gd == D_ROWGROUP && !g->cells ? g->first : g; r; r = gd == D_ROWGROUP && !g->cells ? r->next : 0)
        {
            if (r->tag && !skip_node(r)) mm_row(p, r, cmn, cmx, &nc);
        }
    }
    if (tag_is(n, "table")) { int px[64]; float pc[64]; memset(px, 0, sizeof(px)); memset(pc, 0, sizeof(pc)); table_cols(n, px, pc, 64); for (int i = 0; i < nc; ++i) cmx[i] = maxi(cmx[i], px[i]); }
    int ox, oy, gap; cell_overlap(n, &ox, &oy); gap = n->st->collapse ? -ox * maxi(0, nc - 1) : n->st->bspx * (nc + 1); a = b = gap;
    for (int i = 0; i < nc; ++i) { a += cmn[i]; b += maxi(cmx[i], cmn[i]); }
    m->mn = maxi(m->mn, a); m->mx = maxi(m->mx, b);
}
static void mm_grid(WL_PAGE* p, NODE* n, MM* m);
static void mm_flex(WL_PAGE* p, NODE* n, MM* m)
{
    STYLE* s = n->st; int gap = len_at(s->gapx, 0), k = 0, grid = disp_of(n) == D_GRID || s->igrid, row = !grid && !s->col, a, b;
    if (grid && (s->gcols || s->gareas || (s->gflow & 1))) { mm_grid(p, n, m); return; }
    for (NODE* q = n->first; q; q = q->next)
    {
        if (!q->tag || skip_node(q) || is_abs(q)) continue;
        minmax(p, q, &a, &b); a += mg_w(q); b += mg_w(q);
        if (row && q->st->basis.set && q->st->basis.p == 0) b = maxi(b, len_at(q->st->basis, 0) + mg_w(q));
        if (row) { m->mx += b + (k ? gap : 0); m->mn = s->wrap ? maxi(m->mn, a) : m->mn + a + (k ? gap : 0); }
        else { m->mn = maxi(m->mn, a); m->mx = maxi(m->mx, b); }
        ++k;
    }
}
static void minmax(WL_PAGE* p, NODE* n, int* mn, int* mx)
{
    STYLE* s = n->st; MM m = {0, 0, 0, 0}; int d = disp_of(n);
    if (n->minc >= 0) { *mn = n->minc; *mx = n->maxc; return; }
    box_edges(n, 0);
    int e = edge_w(n), rep = is_replaced(n);
    if (s->ctype && !rep) d = D_NONE;           /* what is in a container does not make it wider */
    if (d == D_NONE) {}
    else if (rep) { int w, h; replaced_size(p, n, 0, -1, &w, &h); m.mx = w - e; m.mn = s->w.p != 0 || s->maxw.p != 0 ? 0 : m.mx; if (s->maxw.p != 0) { LEN keep = s->maxw; s->maxw = len_auto(); replaced_size(p, n, 0, -1, &w, &h); s->maxw = keep; m.mx = w - e; } }
    else if (is_flexbox(d) || d == D_GRID) mm_flex(p, n, &m);
    else if (n->cells == 1 || (d == D_TABLE && !n->cells)) mm_table(p, n, &m);
    else
    {
        int fl = 0, a, b;
        for (NODE* q = n->first; q; q = q->next)
        {
            if (skip_node(q) || is_abs(q)) continue;
            if (q->tag && q->st->flt) { minmax(p, q, &a, &b); m.mn = maxi(m.mn, a + mg_w(q)); fl += b + mg_w(q); continue; }
            if (is_inline(q)) { mm_inline(p, q, &m); continue; }
            m.line += fl; fl = 0; mm_line(&m);
            minmax(p, q, &a, &b);
            m.mn = maxi(m.mn, a + mg_w(q)); m.mx = maxi(m.mx, b + mg_w(q));
        }
        m.line += fl; mm_line(&m);
    }
    box_edges(n, 0);
    int a = mini(200000, m.mn + e), b = mini(200000, maxi(m.mx, m.mn) + e), x;
    if (s->ovf && !rep) a = mini(a, e + 20);
    n->minin = maxi(0, a);
    if (!rep)
    {
        if (s->w.set && s->w.p == 0) a = b = spec_w(n, 0);
        else if (!s->w.set && s->ratio > 0 && s->h.set && s->h.p == 0) a = b = (int)(len_at(s->h, 0) * s->ratio + 0.5f) + (s->bbox ? 0 : e);
        if (s->maxw.set && s->maxw.p == 0) { x = len_at(s->maxw, 0) + (s->bbox ? 0 : e); a = mini(a, x); b = mini(b, x); }
        if (s->minw.set && s->minw.p == 0) { x = len_at(s->minw, 0) + (s->bbox ? 0 : e); a = maxi(a, x); b = maxi(b, x); }
    }
    *mn = n->minc = maxi(0, a); *mx = n->maxc = maxi(n->minc, b);
}
static int shrink_fit(WL_PAGE* p, NODE* n, int cbw)
{
    int a, b;
    if (n->st->w.set) { box_edges(n, cbw); return clamp_w(n, spec_w(n, cbw), cbw); }
    minmax(p, n, &a, &b); box_edges(n, cbw);
    return clamp_w(n, mini(b, maxi(a, cbw - mg_w(n))), cbw);
}
/* Size of a box that fits its content: float, inline block, flex item without stretching */
static void lay_fit(WL_PAGE* p, NODE* n, int cbw, int cbh)
{
    box_edges(n, cbw);
    if (is_replaced(n)) { replaced_size(p, n, cbw, cbh, &n->w, &n->h); n->base = -1; return; }
    int w = shrink_fit(p, n, cbw);
    lay_own(p, n, w, cbh); box_edges(n, cbw);
}

/* ============================================================ floats */
static void float_band(const BFC* f, int y, int h, int* l, int* r)
{
    for (int i = 0; i < f->n; ++i)
        if (f->f[i].t < y + maxi(h, 1) && f->f[i].b > y) { if (f->f[i].side == 1) *l = maxi(*l, f->f[i].r); else *r = mini(*r, f->f[i].l); }
}
static int float_next(const BFC* f, int y) { int b = 0x7FFFFFFF; for (int i = 0; i < f->n; ++i) if (f->f[i].b > y) b = mini(b, f->f[i].b); return b == 0x7FFFFFFF ? y : b; }
static int float_clear(const BFC* f, int side, int y) { for (int i = 0; i < f->n; ++i) if (side & f->f[i].side) y = maxi(y, f->f[i].b); return y; }
static void float_add(WL_PAGE* p, BFC* f, FLT x)
{
    if (f->n == f->cap)
    {
        int cap = f->cap ? f->cap * 2 : 16; FLT* k = (FLT*)lmem(p, (unsigned)cap * (unsigned)sizeof(FLT));
        if (!k) return;
        if (f->n) memcpy(k, f->f, (unsigned)f->n * sizeof(FLT));
        f->f = k; f->cap = cap;
    }
    f->f[f->n++] = x;
}

/* ============================================================ lines of text */
typedef struct {
    WL_PAGE* p; NODE* blk; BFC* bf; int bx, by;     /* position of blk in the float context */
    int x0, w, cbh;                                 /* content box of blk */
    int y, l, r; float cx;                          /* current line: top, edges, pen (relative to blk) */
    FRAG *first, *last;
    int space; const STYLE* spst;                   /* a space waits before the next word */
} LINE;

static void line_open(LINE* L)
{
    int l = L->bx + L->x0, r = l + L->w;
    float_band(L->bf, L->by + L->y, 1, &l, &r);
    r -= L->blk->bal;
    L->l = l - L->bx; L->r = r - L->bx; L->cx = (float)L->l;
    L->first = L->last = 0; L->space = 0;
}
/* Ascent and descent of one piece around the baseline; returns 0 if it hangs at the top or bottom */
static int frag_extent(const NODE* blk, FRAG* f, int* up, int* dn)
{
    NODE* n = f->node;
    if (!n->tag)
    {
        const STYLE* s = n->parent->st; float lh = line_h(s); int shift = 0;
        for (NODE* q = n->parent; q && q != blk; q = q->parent) shift += q->st->valign == 4 ? (int)(q->st->fs * 0.4f) : q->st->valign == 5 ? -(int)(q->st->fs * 0.2f) : 0;
        *up = line_up(s, lh) + shift; *dn = (int)(lh + 0.5f) - *up;
        f->asc = base_px(s) + shift;
        return 1;
    }
    int full = f->h + mg_h(n), va = n->st->valign;
    f->asc = -1;
    if (va == 2 || va == 3) return 0;
    if (va == 1) *up = full / 2 + (int)(blk->st->fs * fmet(blk->st)->xh / 2 + 0.5f);
    else if (n->ctl && !tag_is(n, "textarea")) *up = n->mg[0] + (f->h + (int)(n->st->fs * (2 * TXT_ASC - 1))) / 2;
    else *up = n->base >= 0 ? n->base + n->mg[0] : full;
    *dn = full - *up; f->asc = *up;
    return 1;
}
/* Both edges of the line in one row: the room goes into the spaces */
static void line_justify(LINE* L, float room)
{
    int k = 0; float end = 0, add, more = 0;
    for (FRAG* f = L->first; f; f = f->next)
    {
        float x = (float)f->x + f->fx;
        if (f != L->first && x - end > 1.5f) ++k;
        if (f->n) for (int i = 0; i < f->n; ++i) k += is_sp((u8)f->s[i]) && (!i || !is_sp((u8)f->s[i - 1]));
        end = x + f->fw;
    }
    if (!k || room <= 0) return;
    add = room / (float)k; end = 0;
    for (FRAG* f = L->first; f; f = f->next)
    {
        float x = (float)f->x + f->fx, w = f->fw; int in = 0;
        if (f != L->first && x - end > 1.5f) more += add;
        if (f->n) for (int i = 0; i < f->n; ++i) in += is_sp((u8)f->s[i]) && (!i || !is_sp((u8)f->s[i - 1]));
        end = x + w; x += more; f->x = (int)x; f->fx = x - (float)f->x;
        if (f->node->tag) { f->fx = 0; continue; }
        f->sp = in ? add : 0; more += add * (float)in; f->fw = w + add * (float)in; f->w = up_px(f->fx + f->fw);
    }
}
/* force: 1 the line ends here even if it is empty, 2 the text goes on in the next line */
static void line_close(LINE* L, int force)
{
    STYLE* bs = L->blk->st; float lh = line_h(bs);
    if (!L->first) { if (force) L->y += (int)(lh + 0.5f); line_open(L); return; }
    int asc = line_up(bs, lh), desc = (int)(lh + 0.5f) - asc, tall = 0, up, dn;
    for (FRAG* f = L->first; f; f = f->next)
    {
        if (frag_extent(L->blk, f, &up, &dn)) { asc = maxi(asc, up); desc = maxi(desc, dn); }
        else tall = maxi(tall, f->h + mg_h(f->node));
    }
    int h = maxi(asc + desc, tall), room = L->r + L->blk->bal - (int)(L->cx + 0.6f), al = force == 2 || !bs->tal ? bs->align : bs->tal & 3, shift = room <= 0 ? 0 : al == 1 ? room / 2 : al == 2 ? room : 0;
    if (!al && bs->rtl && !bs->aleft && room > 0) shift = room;
    ++L->blk->nlines;
    if (al == 3 && (force == 2 || bs->tal) && bs->ws < WS_PRE) line_justify(L, (float)L->r - L->cx);
    if (L->blk->base < 0) L->blk->base = L->y + asc;
    for (FRAG* f = L->first; f; f = f->next)
    {
        NODE* q = f->node;
        f->x += shift;
        if (!q->tag) { f->y = L->y + asc - f->asc; continue; }
        f->y = L->y + q->mg[0] + (f->asc >= 0 ? asc - f->asc : q->st->valign == 2 ? 0 : h - f->h - mg_h(q));
        q->x = f->x; q->y = f->y;
    }
    if (L->blk->fragLast) L->blk->fragLast->next = L->first; else L->blk->frag = L->first;
    L->blk->fragLast = L->last;
    L->y += h;
    if (bs->clampn && ++L->blk->nline == bs->clampn) { L->blk->clampH = L->y; L->blk->clampF = L->last; }
    else if (bs->clampn && L->blk->nline == bs->clampn + 1 && L->blk->clampF) L->blk->clampF->dots = 1;     /* only if there is more */
    line_open(L);
}
static void line_put(LINE* L, NODE* n, const char* s, int len, float w, int h)
{
    FRAG* f = (FRAG*)lmem(L->p, sizeof(FRAG));
    if (!f) return;
    f->node = n; f->s = s; f->n = len; f->x = (int)L->cx; f->fx = L->cx - (float)f->x; f->fw = w; f->w = s ? up_px(f->fx + w) : (int)w; f->h = h;
    if (L->cx < 0) { f->x = (int)(L->cx - 0.5f); f->fx = 0; }
    if (L->last) L->last->next = f; else L->first = f;
    L->last = f; L->cx += w;
}
/* An empty line moves down until the piece fits beside the floats */
static void line_fit(LINE* L, float w)
{
    while (!L->first && L->cx + w > (float)L->r + 0.6f && (L->l > L->x0 || L->r < L->x0 + L->w))
    {
        int y = float_next(L->bf, L->by + L->y) - L->by;
        if (y <= L->y) break;
        L->y = y; line_open(L);
    }
}
static float line_space(LINE* L) { return L->space && L->first ? char_width(' ', L->spst) : 0; }

static void place_float(LINE* L, NODE* q)
{
    int l, r, y = L->by + L->y;
    lay_fit(L->p, q, L->w, L->cbh);
    int full = q->w + mg_w(q), fh = q->h + mg_h(q);
    if (L->first && L->cx + (float)full > (float)L->r) y += (int)line_h(L->blk->st);      /* no room left in this line */
    for (int i = 0; i < L->bf->n; ++i) y = maxi(y, L->bf->f[i].t);
    if (q->st->clr) y = float_clear(L->bf, q->st->clr, y);
    for (;;)
    {
        l = L->bx + L->x0; r = l + L->w;
        float_band(L->bf, y, maxi(1, fh), &l, &r);
        int ny = float_next(L->bf, y);
        if (r - l >= full || ny <= y) break;
        y = ny;
    }
    int x = q->st->flt == 1 ? l : r - full;
    q->x = x - L->bx + q->mg[3]; q->y = y - L->by + q->mg[0]; q->lp = L->blk;
    if (fh > 0) { FLT f = {x, x + full, y, y + fh, q->st->flt}; float_add(L->p, L->bf, f); }
    if (y <= L->by + L->y)
    {
        /* The rest of the current line goes beside it */
        l = L->bx + L->x0; r = l + L->w; float_band(L->bf, L->by + L->y, 1, &l, &r);
        int d = l - L->bx - L->l;
        L->l += d; L->r = r - L->bx; L->cx += (float)d;
        for (FRAG* f = L->first; f; f = f->next) f->x += d;
    }
}

static void line_text(LINE* L, NODE* q)
{
    const STYLE* s = q->parent->st; const char* t = q->text;
    int n = slen(t), keep = s->ws == WS_PRE || s->ws == WS_PREWRAP, nb = s->ws == WS_NOWRAP || s->ws == WS_PRE, fh = (int)(s->fs + 0.5f);
    if (s->fs < 1) return;
    for (int i = q->skip; i < n; )
    {
        int c, k = utf8_next(t + i, n - i, &c), a = i; float w = 0;
        if (is_sp(c))
        {
            if (c == '\n' && s->ws >= WS_PRE) { line_close(L, 1); i += k; continue; }
            if (!keep) { L->space = 1; L->spst = s; i += k; continue; }
            for (; i < n && is_sp((u8)t[i]) && t[i] != '\n'; ++i)
            {
                float sp = char_width(' ', s), stop = sp * (float)(s->tabs ? s->tabs : 8), at = L->cx + w - (float)L->l;
                w += t[i] == '\t' ? stop * (floor_f(at / stop + 0.001f) + 1) - at : sp;
            }
            line_put(L, q, t + a, 0, w, fh);
            continue;
        }
        int prev = ' ', d, shy = 0;
        while (i < n)                   /* one unbreakable piece */
        {
            k = utf8_next(t + i, n - i, &c);
            if (is_sp(c) || (i > a && !nb && s->wbreak != 2 && cjk(c) && c != 0x3001 && c != 0x3002)) break;
            i += text_next(t + i, n - i, s, prev, &d); w += char_adv(d, prev, s); prev = d;
            if (nb) continue;
            if (c == 0xAD && !s->hyph) { shy = 1; break; }
            if (c == 0x200B) break;
            if (s->wbreak == 2) continue;
            if (cjk(c))
            {
                /* Closing punctuation stays with the character before it */
                while (i < n && (t[i] == '.' || t[i] == ',' || t[i] == '!' || t[i] == '?' || t[i] == ')' || t[i] == ']' || t[i] == '"' || t[i] == '\'' || t[i] == ':')) w += char_width((u8)t[i++], s);
                break;
            }
            if (((c == '-' || c == '/') && i - a > 3) || c == 0x2014 || c == 0x2013) break;
        }
        float sw = line_space(L); int wrap = L->first && L->cx + sw + w + (shy ? char_width('-', s) : 0) > (float)L->r + 0.6f && (!nb || (!a && L->blk->st->ws != s->ws));
        if (wrap) { FRAG* f = L->last; if (f->n > 2 && !L->space && (u8)f->s[f->n - 1] == 0xAD && (u8)f->s[f->n - 2] == 0xC2 && !f->node->parent->st->hyph) { f->hyph = 1; L->cx += char_width('-', f->node->parent->st); } line_close(L, 2); sw = 0; }
        if (!L->first) line_fit(L, w);
        if (!nb && s->wbreak == 1 && !L->first && w > (float)L->r + 0.6f - L->cx)
        {
            float x = 0; i = a; prev = ' ';    /* longer than a whole line: cut where the line ends */
            while (i < n)
            {
                utf8_next(t + i, n - i, &c); k = text_next(t + i, n - i, s, prev, &d);
                if (is_sp(c) || (i > a && x + char_adv(d, prev, s) > (float)L->r + 0.1f - L->cx)) break;
                x += char_adv(d, prev, s); i += k; prev = d;
            }
            w = x;
        }
        L->space = 0;
        FRAG* f = L->last;
        /* Words of one text in one line become one piece */
        if (f && f->node == q && f->n && !keep && fabs_((float)f->x + f->fx + f->fw - L->cx) < 0.05f && t + a - (f->s + f->n) == (sw > 0 ? 1 : 0))
        {
            f->n = (int)(t + i - f->s); f->fw = text_w(f->s, f->n, s); f->w = up_px(f->fx + f->fw); L->cx = (float)f->x + f->fx + f->fw;
            continue;
        }
        L->cx += sw;
        line_put(L, q, t + a, i - a, w, fh);
    }
}
static void line_node(LINE* L, NODE* q)
{
    if (!q->tag) { line_text(L, q); return; }
    if (skip_node(q)) return;
    STYLE* s = q->st; int d = disp_of(q);
    q->lp = L->blk;
    if (s->pos >= P_ABS) { q->x = (int)L->cx; q->y = L->y; return; }     /* where it would be; placed at the end */
    if (s->flt) { place_float(L, q); return; }
    if (tag_is(q, "br")) { line_close(L, 1); if (s->clr) { L->y = float_clear(L->bf, s->clr, L->by + L->y) - L->by; line_open(L); } return; }
    if ((d == D_CONTENTS || d == D_INLINE) && !is_replaced(q))
    {
        box_edges(q, L->w);
        q->w = q->h = 0; q->x = (int)L->cx; q->y = L->y;
        int a = q->mg[3] + q->pd[3] + q->bd[3];
        if (a) { L->cx += line_space(L); L->space = 0; }
        L->cx += (float)a;
        for (NODE* k = q->first; k; k = k->next) line_node(L, k);
        L->cx += (float)(q->mg[1] + q->pd[1] + q->bd[1]);
        return;
    }
    lay_fit(L->p, q, L->w, L->cbh);
    if (s->ovf) q->base = -1;
    float sw = line_space(L), full = (float)(q->w + mg_w(q));
    if (L->first && L->cx + sw + full > (float)L->r + 0.6f && L->blk->st->ws != WS_NOWRAP) { line_close(L, 2); sw = 0; }
    line_fit(L, full);
    L->cx = (float)(int)(L->cx + sw + 1000.5f) - 1000.0f + (float)q->mg[3]; L->space = 0;
    line_put(L, q, 0, 0, (float)q->w, q->h);
    L->cx += (float)q->mg[1];
}

/* ============================================================ blocks */
static int new_bfc(const NODE* n)
{
    const STYLE* s = n->st; int d = disp_of(n);
    return s->ovf || s->ctype || s->cols > 1 || s->colw.set || s->flt || s->pos >= P_ABS || (d != D_BLOCK && d != D_INLINE && d != D_LISTITEM) || is_replaced(n);
}
static NODE* edge_child(NODE* n, int last)
{
    for (NODE* q = last ? n->last : n->first; q; q = last ? q->prev : q->next)
    {
        if (!q->tag) { if (!blank_text(q->text)) return 0; continue; }
        if (skip_node(q) || is_abs(q) || q->st->flt) continue;
        return is_inline(q) ? 0 : q;
    }
    return 0;
}
/* Margin above (side 0) or below (2), with those of the first or last child that collapse into it */
static int margin_edge(NODE* n, int side, int cbw, int depth)
{
    STYLE* s = n->st; int m = s->mg[side].set ? len_at(s->mg[side], cbw) : 0;
    if (depth > 20 || new_bfc(n) || (int)s->bw[side] || len_at(s->pd[side], cbw) || (side == 2 && (s->h.set || s->minh.set))) return m;
    NODE* q = edge_child(n, side == 2);
    if (!q || (side == 0 && q->st->clr)) return m;
    int k = margin_edge(q, side, cbw, depth + 1);
    return m >= 0 && k >= 0 ? maxi(m, k) : m < 0 && k < 0 ? mini(m, k) : m + k;
}
static void lay_child(WL_PAGE* p, NODE* n, NODE* q, BFC* bf, int bx, int by, int x0, int w, int cbh, int top)
{
    int left = x0, avail = w, own = new_bfc(q), rep = is_replaced(q), cell = disp_of(q) == D_CELL, bw;
    if (own)
        for (;;)            /* beside the floats, or below them if there is no room */
        {
            int l = bx + x0, r = l + w;
            float_band(bf, by + top, 1, &l, &r);
            int need = cell ? minmax(p, q, &bw, &avail), mini(w, maxi(q->minin, 20)) : rep || q->st->w.set || disp_of(q) == D_TABLE ? shrink_fit(p, q, w) : mini(w, 60), ny = float_next(bf, by + top) - by;
            if (r - l >= need || ny <= top) { left = l - bx; avail = r - l; break; }
            top = ny;
        }
    box_edges(q, w);
    if (rep) { replaced_size(p, q, w, cbh, &q->w, &q->h); q->base = -1; bw = q->w; }
    else if (q->st->w.set) { bw = clamp_w(q, spec_w(q, w), w); if (cell) bw = mini(bw, avail); }
    else if (cell || disp_of(q) == D_TABLE || q->st->wfit) { bw = shrink_fit(p, q, avail); box_edges(q, w); }
    else bw = clamp_w(q, avail - mg_w(q), w);
    int room = maxi(0, avail - bw - mg_w(q));
    q->x = left + q->mg[3] + ((q->mgauto & 10) == 10 || (!(q->mgauto & 10) && tag_is(n, "center")) ? room / 2 : q->mgauto & 8 ? room : 0);
    q->y = top; q->lp = n;
    if (rep) return;
    if (own) lay_own(p, q, bw, cbh);
    else lay(p, q, bw, cbh, bf, bx + q->x, by + top);
}
static int join_margins(int a, int b) { return a >= 0 && b >= 0 ? maxi(a, b) : a < 0 && b < 0 ? mini(a, b) : a + b; }

static int lay_flow(WL_PAGE* p, NODE* n, int cbh, BFC* bf, int bx, int by)
{
    int x0 = n->bd[3] + n->pd[3], w = n->w - edge_w(n), y0 = n->bd[0] + n->pd[0], own = new_bfc(n) || n == p->root || tag_is(n, "fieldset"), prev = 0, first = 1, lead = 0;
    int openTop = !own && !y0, openBot = !own && !n->bd[2] && !n->pd[2] && !n->st->h.set && !n->st->minh.set;
    LINE L; memset(&L, 0, sizeof(L));
    L.p = p; L.blk = n; L.bf = bf; L.bx = bx; L.by = by; L.x0 = x0; L.w = w; L.cbh = cbh; L.y = y0;
    line_open(&L);
    for (NODE* q = n->first; q; q = q->next)
    {
        if (skip_node(q)) continue;
        int out = q->tag && (q->st->flt || q->st->pos >= P_ABS);
        if (out || is_inline(q))
        {
            if (prev && !L.first)
            {
                if (!q->tag && blank_text(q->text) && n->st->ws != WS_PRE) continue;
                L.y += prev; line_open(&L);
                if (out) { line_node(&L, q); L.y -= prev; line_open(&L); continue; }
                prev = 0;
            }
            line_node(&L, q);
            if (L.first || L.y != y0) first = 0;
            continue;
        }
        if (L.first) line_close(&L, 0);
        if (first && tag_is(q, "legend") && tag_is(n, "fieldset"))      /* stands on the border */
        {
            box_edges(q, w); lay_child(p, n, q, bf, bx, by, x0, w, cbh, 0);
            q->y = maxi(0, n->bd[0] - q->h) / 2; n->capt = maxi(0, q->h - n->bd[0]) / 2; n->coln = -1;
            if (q->st->align == 1 || ((q->mgauto & 10) == 10)) q->x = x0 + maxi(0, w - q->w) / 2;
            L.y = y0 = maxi(q->h, n->bd[0]) + n->pd[0]; line_open(&L); lead = y0 - n->bd[0] - n->pd[0]; first = 0;
            continue;
        }
        int mt = margin_edge(q, 0, w, 0), mb = margin_edge(q, 2, w, 0), gap = first && openTop ? 0 : join_margins(prev, mt), top = L.y + gap;
        first = 0;
        int low = q->st->clr ? float_clear(bf, q->st->clr, by + top) - by : top, moved = low > top;
        top = maxi(top, low);
        lay_child(p, n, q, bf, bx, by, x0, w, cbh, top);
        if (n->base < 0 && q->base >= 0) n->base = q->y + q->base;
        /* The margins of an empty block collapse through it */
        if (!q->h && !new_bfc(q) && !moved) prev = join_margins(gap, mb);
        else { L.y = q->y + q->h; prev = mb; }
        line_open(&L);
    }
    if (L.first) { line_close(&L, 0); prev = 0; }
    if (!openBot) L.y += prev;
    if (own || n == p->body) L.y = maxi(L.y, float_clear(bf, 3, by + L.y) - by);
    return maxi(0, L.y - y0 + lead);
}

/* Everything inside a box moves down */
static void move_content(NODE* q, int sh)
{
    for (FRAG* f = q->frag; f; f = f->next) f->y += sh;
    if (q->base >= 0) q->base += sh;
    /* lp also reaches boxes inside inline elements */
    for (NODE* z = q->first; z; )
    {
        if (z->tag && z->st && z->lp == q) z->y += sh;
        if (z->tag && z->st && z->lp == q && disp_of(z) == D_INLINE && z->first) { z = z->first; continue; }
        while (z != q && !z->next) z = z->parent;
        z = z == q ? 0 : z->next;
    }
}

/* ============================================================ flex */
typedef struct { NODE* n; int base, main, mn, mx, line; u8 frozen; int r, c, rs, cs; } ITEM;
static int count_items(NODE* n) { int k = 0; for (NODE* q = n->first; q; q = q->next) k += q->tag && disp_of(q) == D_CONTENTS ? count_items(q) : 1; return k; }
static int gather(NODE* n, NODE* box, ITEM* it)
{
    int k = 0;
    for (NODE* q = n->first; q; q = q->next)
    {
        if (!q->tag || skip_node(q)) continue;
        q->lp = box;
        if (is_abs(q)) { q->x = box->bd[3] + box->pd[3]; q->y = box->bd[0] + box->pd[0]; continue; }
        if (disp_of(q) == D_CONTENTS) { q->w = q->h = q->x = q->y = 0; k += gather(q, box, it + k); continue; }
        it[k++].n = q;
    }
    for (int i = 1; i < k; ++i) { ITEM t = it[i]; int j = i; while (j && it[j - 1].n->st->order > t.n->st->order) { it[j] = it[j - 1]; --j; } it[j] = t; }
    return k;
}
static void lay_item(WL_PAGE* p, NODE* q, int w, int cbw, int cbh)
{
    if (!is_replaced(q)) { lay_own(p, q, w, cbh); box_edges(q, cbw); return; }
    int a, b; replaced_size(p, q, cbw, cbh, &a, &b);
    q->w = w; q->h = b; q->base = -1;
    if (w != a && !q->st->h.set && a > edge_w(q) && !q->ctl) q->h = (int)((float)(b - edge_h(q)) * (float)(w - edge_w(q)) / (float)(a - edge_w(q)) + 0.5f) + edge_h(q);
}
static void stretch_to(WL_PAGE* p, NODE* q, int h, int cbw)
{
    int old = q->h, d = disp_of(q); STYLE* s = q->st;
    q->h = h;
    if (h > old && tag_is(q, "button") && !(is_flexbox(d) || d == D_GRID)) { move_content(q, (h - old) / 2); return; }
    if (h <= old || is_replaced(q) || !(is_flexbox(d) || d == D_GRID) || p->depth > 60) return;
    LEN keep = s->h; u8 bb = s->bbox;           /* its own items may share the new height */
    s->h = len_px((float)h); s->bbox = 1;
    lay_own(p, q, q->w, -1); box_edges(q, cbw);
    s->h = keep; s->bbox = bb;
}
static void spread(int kind, int room, int n, int* start, int* gap)
{
    *start = *gap = 0;
    if (kind == A_CENTER) *start = room / 2;
    else if (kind == A_END) *start = room;
    else if (room <= 0) return;
    else if (kind == A_BETWEEN && n > 1) *gap = room / (n - 1);
    else if (kind == A_AROUND) { *gap = room / n; *start = *gap / 2; }
    else if (kind == A_EVENLY) { *gap = room / (n + 1); *start = *gap; }
}
static int align_of(const NODE* box, const NODE* q) { return q->st->aself != A_AUTO ? q->st->aself : box->st->aitems; }
/* Offset for the free room of an item; lo, hi: bits of the automatic margins on both sides */
static int align_off(int kind, int room, int autos, int lo, int hi)
{
    if (autos & lo) return room > 0 ? (autos & hi ? room / 2 : room) : 0;
    return autos & hi ? 0 : kind == A_CENTER ? room / 2 : kind == A_END ? room : 0;
}
static void keep_base(NODE* n, const NODE* q) { if (n->base < 0 && q->base >= 0) n->base = q->y + q->base; }

static int lay_column(WL_PAGE* p, NODE* n, ITEM* it, int k, int w, int innerH, int minH)
{
    STYLE* s = n->st; int x0 = n->bd[3] + n->pd[3], y = n->bd[0] + n->pd[0], gy = len_at(s->gapy, w), total = gy * maxi(0, k - 1), autos = 0, start, gap; float grow = 0;
    for (int i = 0; i < k; ++i)
    {
        NODE* q = it[i].n; STYLE* t = q->st; int al = align_of(n, q);
        box_edges(q, w);
        if (is_replaced(q) || t->w.set || al != A_STRETCH || (q->mgauto & 10)) lay_fit(p, q, w, innerH);
        else lay_item(p, q, clamp_w(q, w - mg_w(q), w), w, innerH);
        if (t->basis.set && !t->h.set && (t->basis.p == 0 || innerH >= 0)) q->h = maxi(q->h, len_at(t->basis, maxi(0, innerH)));
        q->x = x0 + q->mg[3] + align_off(al, w - q->w - mg_w(q), q->mgauto, 8, 2);
        total += q->h + mg_h(q); grow += t->grow; autos += (q->mgauto & 1) + (q->mgauto >> 2 & 1);
    }
    int H = innerH >= 0 ? innerH : maxi(total, minH), room = H - total;
    if (room > 0 && grow > 0)
    {
        int all = room;
        for (int i = 0; i < k; ++i) if (it[i].n->st->grow > 0) { int a = (int)((float)all * it[i].n->st->grow / (grow < 1 ? 1 : grow)); room -= a; stretch_to(p, it[i].n, it[i].n->h + a, w); }
    }
    else if (room < 0)
        for (int pass = 0; pass < 6 && room < 0; ++pass)       /* no smaller than the content, unless it can scroll */
        {
            float sum = 0; int all = room;
            #define LOW(q) maxi(clamp_h(q, 0, innerH), maxi(edge_h(q), (q)->st->ovf || (q)->st->minh.set ? 0 : mini((q)->h, (q)->sch)))
            for (int i = 0; i < k; ++i) { NODE* q = it[i].n; if (!is_replaced(q) && q->h > LOW(q)) sum += q->st->shrink * (float)q->h; }
            if (sum <= 0) break;
            for (int i = 0; i < k && room < 0; ++i)
            {
                NODE* q = it[i].n; int low = LOW(q), cut;
                if (is_replaced(q) || q->h <= low || !(q->st->shrink > 0)) continue;
                cut = mini(-room, mini(q->h - low, (int)((float)-all * q->st->shrink * (float)q->h / sum + 0.99f)));
                q->h -= cut; room += cut; it[i].frozen = 1;
            }
            #undef LOW
        }
    if (H - total < 0) for (int i = 0; i < k; ++i) if (it[i].frozen && (is_flexbox(disp_of(it[i].n)) || disp_of(it[i].n) == D_GRID)) { NODE* q = it[i].n; int h = q->h; q->h = h - 1; stretch_to(p, q, h, w); }
    if (room > 0 && autos) { for (int i = 0; i < k; ++i) { NODE* q = it[i].n; if (q->mgauto & 1) q->mg[0] = room / autos; if (q->mgauto & 4) q->mg[2] = room / autos; } room = 0; }
    spread(k ? s->justify : A_START, room, k, &start, &gap);
    y += start;
    for (int z = 0; z < k; ++z)
    {
        NODE* q = it[s->rev ? k - 1 - z : z].n;
        q->y = y + q->mg[0]; y += q->h + mg_h(q) + gy + gap;
        keep_base(n, q);
    }
    return H;
}
/* Shares the room of one line according to grow or shrink, within the limits of each item */
static void flex_share(ITEM* it, int m, int w)
{
    int room = w;
    for (int i = 0; i < m; ++i) room -= it[i].main + mg_w(it[i].n);
    int growing = room > 0;
    for (int pass = 0; pass < 10; ++pass)
    {
        float sum = 0, acc = 0; int left = w, given = 0, hit = 0;
        for (int i = 0; i < m; ++i)
        {
            left -= (it[i].frozen ? it[i].main : it[i].base) + mg_w(it[i].n);
            if (!it[i].frozen) sum += growing ? it[i].n->st->grow : it[i].n->st->shrink * (float)it[i].base;
        }
        if (sum <= 0 || growing != (left > 0)) left = 0;
        if (growing && sum < 1) left = (int)((float)left * sum);
        for (int i = 0; i < m; ++i)
        {
            if (it[i].frozen) continue;
            acc += sum > 0 ? (float)left * (growing ? it[i].n->st->grow : it[i].n->st->shrink * (float)it[i].base) / sum : 0;
            int v = it[i].base + (int)acc - given, c = maxi(it[i].mn, mini(it[i].mx, v));
            given = (int)acc; it[i].main = c;
            if (c != v) it[i].frozen = 1, hit = 1;
        }
        if (!hit) return;
    }
}
static int lay_flex(WL_PAGE* p, NODE* n, int cbh)
{
    STYLE* s = n->st; int w = n->w - edge_w(n), x0 = n->bd[3] + n->pd[3], y = n->bd[0] + n->pd[0], innerH = -1, sh, a, b;
    ITEM* it = (ITEM*)lmem(p, (unsigned)(count_items(n) + 1) * (unsigned)sizeof(ITEM));
    if (!it) return 0;
    int k = gather(n, n, it), gx = len_at(s->gapx, w), gy = len_at(s->gapy, w), minH = maxi(0, clamp_h(n, 0, cbh) - edge_h(n));
    if (spec_h(n, cbh, &sh)) innerH = clamp_h(n, sh, cbh) - edge_h(n);
    if (s->col) return lay_column(p, n, it, k, w, innerH, minH);
    int line = 0, used = 0, inLine = 0, sum = 0, start, gap;
    for (int i = 0; i < k; ++i)
    {
        NODE* q = it[i].n; STYLE* t = q->st;
        minmax(p, q, &a, &b); box_edges(q, w);
        it[i].base = t->basis.set ? maxi(edge_w(q), len_at(t->basis, w) + (t->bbox ? 0 : edge_w(q))) : t->w.set ? spec_w(q, w) : b;
        if (is_replaced(q) && !t->basis.set) { int h; replaced_size(p, q, w, innerH, &it[i].base, &h); }
        /* An item gets no narrower than its content unless min-width or overflow allows it */
        it[i].mx = t->maxw.set ? clamp_w(q, 200000, w) : 200000;
        it[i].mn = mini(it[i].mx, t->minw.set ? clamp_w(q, 0, w) : t->ovf ? edge_w(q) : t->w.set ? mini(is_replaced(q) ? a : maxi(q->minin, edge_w(q)), spec_w(q, w)) : a);
        it[i].main = maxi(it[i].mn, mini(it[i].mx, it[i].base));
        int full = it[i].main + mg_w(q);
        if (s->wrap && inLine && used + gx + full > w) { ++line; used = inLine = 0; }
        used += full + (inLine++ ? gx : 0);
        it[i].line = line;
    }
    int lines = k ? line + 1 : 0; int* lh = (int*)lmem(p, (unsigned)(lines + 1) * 4);
    if (!lh) return 0;
    for (int from = 0, to; from < k; from = to)
    {
        int ln = it[from].line;
        for (to = from; to < k && it[to].line == ln; ++to) {}
        flex_share(it + from, to - from, w - gx * (to - from - 1));
        for (int i = from; i < to; ++i) { NODE* q = it[i].n; lay_item(p, q, it[i].main, w, innerH); lh[ln] = maxi(lh[ln], q->h + mg_h(q)); }
        sum += lh[ln] + (ln ? gy : 0);
    }
    if (lines == 1 && !s->wrap) sum = lh[0] = innerH >= 0 ? innerH : maxi(lh[0], minH);
    int H = innerH >= 0 ? innerH : maxi(sum, minH), lgap = 0;
    if (lines && H > sum)
    {
        if (s->acontent == A_STRETCH) for (int i = 0; i < lines; ++i) lh[i] += (H - sum) / lines;
        else { spread(s->acontent, H - sum, lines, &start, &lgap); y += start; }
    }
    for (int from = 0, to; from < k; from = to)
    {
        int ln = it[from].line, room = w, autos = 0, basel = 0;
        for (to = from; to < k && it[to].line == ln; ++to)
        {
            NODE* q = it[to].n;
            room -= q->w + mg_w(q) + (to > from ? gx : 0); autos += (q->mgauto >> 1 & 1) + (q->mgauto >> 3 & 1);
            if (q->base >= 0) basel = maxi(basel, q->base + q->mg[0]);
        }
        if (autos && room > 0) { for (int i = from; i < to; ++i) { NODE* q = it[i].n; if (q->mgauto & 8) q->mg[3] = room / autos; if (q->mgauto & 2) q->mg[1] = room / autos; } room = 0; }
        spread(s->rev && s->justify == A_START ? A_END : s->rev && s->justify == A_END ? A_START : s->justify, room, to - from, &start, &gap);
        int x = x0 + start;
        for (int z = 0; z < to - from; ++z)
        {
            NODE* q = it[s->rev ? to - 1 - z : from + z].n; int al = align_of(n, q), rh = lh[ln] - mg_h(q);
            q->x = x + q->mg[3]; x += q->w + mg_w(q) + gx + gap;
            if (al == A_STRETCH && !q->st->h.set && !(q->mgauto & 5) && !is_replaced(q)) { int h = clamp_h(q, rh, innerH); if (h != q->h) stretch_to(p, q, h, w); }
            q->y = y + q->mg[0] + (al == A_BASELINE && q->base >= 0 ? basel - q->base - q->mg[0] : align_off(al, rh - q->h, q->mgauto, 1, 4));
            keep_base(n, q);
        }
        y += lh[ln] + gy + lgap;
    }
    return H;
}

/* ============================================================ grid */
#define MAXTRACK 160
#define MAXROW 400
typedef struct { float fr; int px, mn, fit, cap; u8 kind, afit, lim; } TRACK;      /* fit: as wide as the content; kind 1 min-content, 2 max-content; cap: fit-content(); lim: from mn to px; afit: gone when empty */
#define MAXLINE 96
typedef struct { const char* s[MAXLINE]; int at[MAXLINE], n; const char* areas; int row, cnt; } GLINES;     /* names of the lines of one direction; cnt: number of written tracks */
typedef struct SUBG { int *w, *h, nw, nh, gx, gy; int *own, nown; } SUBG;      /* what a grid gives to a grid inside (subgrid), own: the heights that one wants */
static int is_subgrid(const char* v) { return v && starts(v, "subgrid"); }

static int tracks(CX* c, const char* v, TRACK* t, int cap, int base, int gap, int depth, GLINES* g)
{
    int n = 0; char w[512]; LEN l;
    if (!v || starts(v, "none") || starts(v, "subgrid") || depth > 2) return 0;
    while (n < cap && word(&v, w, sizeof(w)))
    {
        const char* s = w;
        if (w[0] == '[')
        {
            /* [a b]: comes in pieces or as a whole */
            for (char* q = w + 1; g && *q && g->n < MAXLINE; )
            {
                char* a;
                while (is_sp((u8)*q)) ++q;
                for (a = q; *q && !is_sp((u8)*q) && *q != ']'; ++q) {}
                if (q > a) { g->s[g->n] = name_of(c->p, a, (int)(q - a), 0); g->at[g->n++] = n + 1; }
                if (*q == ']') break;
            }
            continue;
        }
        if (starts(s, "repeat("))
        {
            TRACK u[12]; char in[400]; int cnt = 0, each = 0; GLINES sub; sub.n = 0;
            s += 7;
            while (is_sp((u8)*s)) ++s;
            int fill = starts(s, "auto-fit") ? 2 : starts(s, "auto-") ? 1 : 0;
            if (!fill) cnt = mini(cap, (int)css_num(&s));
            while (*s && *s != ',') ++s;
            if (*s) ++s;
            int k = mini(399, slen(s)); if (k && s[k - 1] == ')') --k;
            memcpy(in, s, (unsigned)k); in[k] = 0;
            int m = tracks(c, in, u, 12, base, gap, depth + 1, &sub), room = base;
            for (int i = 0; i < m; ++i) each += maxi(u[i].px, u[i].mn) + gap;
            for (int i = 0; i < n; ++i) room -= maxi(t[i].px, t[i].mn) + gap;
            if (fill) cnt = each > 0 ? maxi(1, (room + gap) / each) : 1;
            for (int r = 0; r < cnt; ++r)
            {
                for (int i = 0; g && i < sub.n && g->n < MAXLINE; ++i) { g->s[g->n] = sub.s[i]; g->at[g->n++] = n + sub.at[i]; }
                for (int i = 0; i < m && n < cap; ++i) { t[n] = u[i]; t[n++].afit = fill == 2; }
            }
            continue;
        }
        TRACK k; memset(&k, 0, sizeof(k)); int given = 0;
        if (starts(s, "minmax("))
        {
            s += 7;
            if (len_atom(c, &s, &l, 0)) { k.mn = maxi(0, len_at(l, base)); given = 1; } else k.fit = 1;
            while (*s && *s != ',') ++s;
            if (*s) ++s;
            while (is_sp((u8)*s)) ++s;
        }
        const char* z = s; float f = is_digit(*z) || (*z == '.' && is_digit(z[1])) ? css_num(&z) : 0;
        if (starts(z, "fr") && z > s) { k.fr = f > 0 ? f : 0.01f; k.fit = !given; }     /* a given minimum is not measured */
        else if (len_atom(c, &s, &l, 0)) { k.px = maxi(0, len_at(l, base)); k.lim = given && k.px > k.mn; k.fit = 0; }
        else
        {
            k.fit = 1; k.kind = starts(s, "min-content") ? 1 : starts(s, "max-content") ? 2 : 0;
            if (starts(s, "fit-content(")) { s += 12; if (len_atom(c, &s, &l, 0)) k.cap = maxi(1, len_at(l, base)); }
        }
        t[n++] = k;
    }
    return n;
}
static int area_find(const char* areas, const char* name, int n, ITEM* it, int* cols, int* rows)
{
    int row = 0, found = 0;
    for (const char* s = areas; *s; ++s)
    {
        if (*s != '"' && *s != '\'') continue;
        char q = *s++; int col = 0;
        while (*s && *s != q)
        {
            const char* a;
            while (is_sp((u8)*s)) ++s;
            for (a = s; *s && *s != q && !is_sp((u8)*s); ++s) {}
            if (s == a) break;
            if (n && s - a == n && !memcmp(a, name, (unsigned)n))
            {
                if (!found) { it->r = row; it->c = col; it->rs = it->cs = 1; found = 1; }
                it->rs = maxi(it->rs, row - it->r + 1); it->cs = maxi(it->cs, col - it->c + 1);
            }
            ++col;
        }
        *cols = maxi(*cols, col); ++row;
        if (!*s) break;
    }
    *rows = row;
    return found;
}
/* One side of a position: "2", "-1", "name", "name 2" give a line (0: automatic), "span 2" goes to span */
static int grid_side(const GLINES* g, const char* v, int end, int* span)
{
    int num = 0, sp = 0, dummy = 0, d2 = 0; const char* nam = 0; int nn = 0;
    while (v && *v)
    {
        if (is_sp((u8)*v)) { ++v; continue; }
        if (is_digit(*v) || ((*v == '-' || *v == '+') && is_digit(v[1]))) { num = (int)bound(css_num(&v), MAXROW - 1); continue; }
        const char* a = v;
        while (*v && !is_sp((u8)*v)) ++v;
        if (ieqn(a, (int)(v - a), "span")) sp = 1; else if (!ieqn(a, (int)(v - a), "auto")) { nam = a; nn = (int)(v - a); }
    }
    if (sp) { *span = maxi(1, num ? num : 1); return 0; }
    if (!nam) { if (num < 0) num = maxi(1, g->cnt + 2 + num); return num; }
    ITEM it; int k = 0, last = 0, want = num ? num : 1;
    if (!num && g->areas)
    {
        int cut = nn > 6 && ieqn(nam + nn - 6, 6, "-start") ? 6 : nn > 4 && ieqn(nam + nn - 4, 4, "-end") ? 4 : 0;
        if (area_find(g->areas, nam, nn, &it, &dummy, &d2)) return g->row ? (end ? it.r + it.rs : it.r) + 1 : (end ? it.c + it.cs : it.c) + 1;
        if (cut && area_find(g->areas, nam, nn - cut, &it, &dummy, &d2)) return g->row ? (cut == 4 ? it.r + it.rs : it.r) + 1 : (cut == 4 ? it.c + it.cs : it.c) + 1;
    }
    for (int i = 0; i < g->n; ++i)
    {
        const char* s = g->s[i]; int l = slen(s);
        if ((l == nn && !memcmp(s, nam, (unsigned)nn)) || (!num && l == nn + (end ? 4 : 6) && !memcmp(s, nam, (unsigned)nn) && ieq(s + nn, end ? "-end" : "-start"))) { last = g->at[i]; if (++k == want) return last; }
    }
    return last;
}
static void grid_line(const GLINES* g, const char* a, const char* b, int* start, int* span)
{
    int sa = 0, sb = 0, A = grid_side(g, a, 0, &sa), B = grid_side(g, b, 1, &sb);
    if (A && B) { if (B < A) { int t = A; A = B; B = t; } *start = A; *span = maxi(1, B - A); }
    else if (A) { *start = A; *span = maxi(1, sb); }
    else if (B) { *span = maxi(1, sa); *start = maxi(1, B - *span); }
    else { *start = 0; *span = maxi(1, sa ? sa : sb); }
}
/* Gives every item its cells. nc: columns that are written; returns the rows and the columns that are used */
static int grid_place(WL_PAGE* p, STYLE* s, ITEM* it, int k, const GLINES* gc, const GLINES* gr, int* pnc)
{
    int flow = s->gflow & 1, dense = s->gflow & 2, lines = flow ? MAXTRACK : MAXROW, mc = maxi(1, flow ? gr->cnt : gc->cnt), rows = 0, cols = gc->cnt;
    int* d = (int*)lmem(p, (unsigned)(k + 1) * 16);
    if (!d) return 0;
    #define D(i, j) d[(i) * 4 + (j)]        /* major start, span, minor start, span */
    for (int i = 0; i < k; ++i)
    {
        STYLE* q = it[i].n->st; int r0, rs, c0, cs;
        grid_line(gc, q->gcol, q->gce, &c0, &cs); grid_line(gr, q->growp, q->gre, &r0, &rs);
        c0 = mini(c0, MAXTRACK - 1); cs = mini(cs, c0 ? MAXTRACK - c0 : MAXTRACK - 1); r0 = mini(r0, MAXROW - 1); rs = mini(rs, r0 ? MAXROW - r0 : MAXROW - 1);
        D(i, 0) = flow ? c0 : r0; D(i, 1) = flow ? cs : rs; D(i, 2) = flow ? r0 : c0; D(i, 3) = flow ? rs : cs;
        mc = maxi(mc, (D(i, 2) ? D(i, 2) - 1 : 0) + D(i, 3));
    }
    u8* occ = (u8*)lmem(p, (unsigned)(lines * mc));
    if (!occ) return 0;
    for (int pass = 0; pass < 3; ++pass)        /* given positions first, then given lines, the others fill the free cells */
        for (int i = 0, cur = 0; i < k; ++i)
        {
            int a0 = D(i, 0), as = D(i, 1), b0 = D(i, 2), bs = D(i, 3), a = a0 - 1, b = b0 - 1;
            if (pass != (a0 ? (b0 ? 0 : 1) : 2)) continue;
            if (pass)
                for (int z = a0 ? (a0 - 1) * mc : dense ? 0 : cur; ; ++z)
                {
                    int hit = 0; a = z / mc; b = z % mc;
                    if (a + as >= lines || (a0 && a != a0 - 1)) { a = a0 ? a0 - 1 : maxi(0, lines - as); b = b0 ? b0 - 1 : 0; bs = mini(bs, mc - b); break; }
                    if ((b0 && b != b0 - 1) || b + bs > mc) continue;
                    for (int x = 0; x < as && !hit; ++x) for (int y = 0; y < bs; ++y) hit |= occ[(a + x) * mc + b + y];
                    if (!hit) { if (!a0) cur = z; break; }
                }
            for (int x = 0; x < as; ++x) for (int y = 0; y < bs; ++y) occ[(a + x) * mc + b + y] = 1;
            it[i].r = flow ? b : a; it[i].rs = flow ? bs : as; it[i].c = flow ? a : b; it[i].cs = flow ? as : bs;
            rows = maxi(rows, it[i].r + it[i].rs); cols = maxi(cols, it[i].c + it[i].cs);
        }
    #undef D
    *pnc = maxi(1, cols);
    return rows;
}
static void grid_need(WL_PAGE* p, ITEM* it, TRACK* t, int gx, int* cw, int* want, int off, int span)
{
    int a, b, c = it->c + off, cs = mini(it->cs, span - it->c), e1, e2, f = 0;
    if (cs < 1) return;
    for (int i = c; i < c + cs; ++i) { if (t[i].fr > 0 && cs > 1) return; f += t[i].fit; }
    if (!f) return;
    minmax(p, it->n, &a, &b); a += mg_w(it->n); b += mg_w(it->n);
    if (cs == 1) { if (t[c].cap) b = maxi(a, mini(b, t[c].cap)); cw[c] = maxi(cw[c], t[c].kind == 2 ? b : a); want[c] = maxi(want[c], t[c].kind == 1 ? a : b); return; }
    e1 = a - gx * (cs - 1); e2 = b - gx * (cs - 1);
    for (int i = c; i < c + cs; ++i) { e1 -= cw[i]; e2 -= maxi(cw[i], want[i]); }
    for (int i = c; i < c + cs; ++i) if (t[i].fit) { want[i] = maxi(want[i], cw[i]); if (e1 > 0) cw[i] += e1 / f; if (e2 > 0) want[i] += e2 / f; want[i] = maxi(want[i], cw[i]); }
}
static void grid_columns(WL_PAGE* p, ITEM* it, int k, TRACK* t, int nc, int gx, int w, int stretch, int* cw, int* left)
{
    int want[MAXTRACK], fits = 0, wish = 0; float fr = 0;
    *left = w - gx * (nc - 1);
    for (int i = 0; i < nc; ++i) { cw[i] = t[i].lim ? t[i].mn : maxi(t[i].px, t[i].mn); want[i] = maxi(t[i].px, t[i].mn); }
    for (int two = 0; two < 2; ++two) for (int i = 0; i < k; ++i)
    {
        NODE* q = it[i].n;
        if (q->st->disp == D_GRID && is_subgrid(q->st->gcols))      /* what is in there counts for these columns */
        {
            GLINES a, b; memset(&a, 0, sizeof(a)); memset(&b, 0, sizeof(b)); a.cnt = it[i].cs; b.row = 1; int nn = 0;
            ITEM* u = (ITEM*)lmem(p, (unsigned)(count_items(q) + 1) * (unsigned)sizeof(ITEM)); int m = u ? gather(q, q, u) : 0;
            grid_place(p, q->st, u, m, &a, &b, &nn);
            for (int z = 0; z < m; ++z) if ((u[z].cs > 1) == two) { box_edges(u[z].n, w); grid_need(p, &u[z], t, gx, cw, want, it[i].c, it[i].cs); }
            continue;
        }
        if ((it[i].cs > 1) == two) grid_need(p, &it[i], t, gx, cw, want, 0, nc);
    }
    for (int i = 0; i < nc; ++i) if (t[i].fr > 0) fr += t[i].fr; else { *left -= cw[i]; if (t[i].fit || t[i].lim) { fits += t[i].fit && !t[i].kind && !t[i].cap; wish += want[i] - cw[i]; } }
    if (*left > 0 && wish > 0)
    {
        int g;                              /* all grow by the same until they have what they want */
        do
        {
            int more = 0; g = 0;
            for (int i = 0; i < nc; ++i) more += (t[i].fit || t[i].lim) && t[i].fr <= 0 && want[i] > cw[i];
            for (int i = 0; i < nc && more && *left > 0; ++i) if ((t[i].fit || t[i].lim) && t[i].fr <= 0 && want[i] > cw[i]) { int a = mini(want[i] - cw[i], (*left + more - 1) / more); cw[i] += a; *left -= a; --more; ++g; }
        } while (g && *left > 0);
    }
    if (fr > 0)
    {
        u8 fixed[MAXTRACK]; int hit = 1; float acc = 0; int given = 0;
        memset(fixed, 0, sizeof(fixed));
        while (hit)         /* a column that needs more than its share gets that */
        {
            hit = 0;
            for (int i = 0; i < nc; ++i) if (t[i].fr > 0 && !fixed[i] && (float)*left * t[i].fr < (float)cw[i] * fr) { fixed[i] = 1; *left -= cw[i]; fr -= t[i].fr; hit = 1; break; }
        }
        float all = fr < 1 ? 1 : fr;         /* 0.5fr alone takes half of the room */
        for (int i = 0; i < nc; ++i) if (t[i].fr > 0 && !fixed[i]) { acc += (float)*left * t[i].fr / all; cw[i] = maxi(cw[i], (int)(acc + 0.01f) - given); given += cw[i]; }
        *left = 0;
    }
    else if (*left > 0 && fits && stretch) { int g = *left; for (int i = 0, z = 0; i < nc; ++i) if (t[i].fit && !t[i].kind && !t[i].cap) { cw[i] += g * (z + 1) / fits - g * z / fits; ++z; } *left = 0; }
}
/* Tells a grid inside how wide (or high) the tracks are that it lies on */
static int* sub_tracks(WL_PAGE* p, const int* all, int from, int n, int gap, int a, int b)
{
    int* o = (int*)lmem(p, (unsigned)(n + 1) * 4);
    for (int i = 0; o && i < n; ++i) o[i] = all[from + i] + gap;
    if (o && n) { o[n - 1] -= gap; o[0] = maxi(0, o[0] - a); o[n - 1] = maxi(0, o[n - 1] - b); }
    return o;
}
/* Widths of a grid for its surroundings */
static void mm_grid(WL_PAGE* p, NODE* n, MM* m)
{
    STYLE* s = n->st; CX c = {p, s, 0}; GLINES gc, gr; int cw[MAXTRACK], want[MAXTRACK], nc = 0, an = 0, ar = 0, gx = len_at(s->gapx, 0); float fr[MAXTRACK], u = 0;
    ITEM* it = (ITEM*)lmem(p, (unsigned)(count_items(n) + 1) * (unsigned)sizeof(ITEM)); TRACK* t = (TRACK*)lmem(p, (unsigned)sizeof(TRACK) * MAXTRACK * 2);
    if (!it || !t) return;
    memset(&gc, 0, sizeof(gc)); memset(&gr, 0, sizeof(gr)); gr.row = 1; gc.areas = gr.areas = s->gareas;
    int k = gather(n, n, it), nt = tracks(&c, s->gcols, t, MAXTRACK, 0, gx, 0, &gc), nac = tracks(&c, s->gacols, t + MAXTRACK, MAXTRACK, 0, gx, 0, 0);
    gr.cnt = tracks(&c, s->grows, t + (nt < MAXTRACK - 60 ? nt : 0), s->gflow & 1 ? 60 : 0, 0, 0, 0, &gr);
    if (s->gflow & 1) nt = tracks(&c, s->gcols, t, MAXTRACK, 0, gx, 0, 0);
    if (s->gareas) { ITEM none; area_find(s->gareas, 0, 0, &none, &an, &ar); }
    gc.cnt = mini(MAXTRACK, maxi(nt, an)); gr.cnt = maxi(gr.cnt, ar);
    if (!k) return;
    grid_place(p, s, it, k, &gc, &gr, &nc);
    for (int i = nt; i < nc; ++i) { if (nac) t[i] = t[MAXTRACK + (i - nt) % nac]; else { memset(&t[i], 0, sizeof(TRACK)); t[i].fit = 1; } }
    for (int i = 0; i < nc; ++i) { fr[i] = t[i].fr; if (t[i].fr > 0) { t[i].fr = 0; if (!t[i].fit) t[i].fit = 1; } cw[i] = t[i].lim ? t[i].mn : maxi(t[i].px, t[i].mn); want[i] = maxi(t[i].px, t[i].mn); }
    for (int two = 0; two < 2; ++two) for (int i = 0; i < k; ++i) if ((it[i].cs > 1) == two) grid_need(p, &it[i], t, gx, cw, want, 0, nc);
    for (int i = 0; i < nc; ++i) if (fr[i] > 0) { float v = (float)maxi(cw[i], want[i]) / (fr[i] < 1 ? 1 : fr[i]); if (v > u) u = v; }
    for (int i = 0; i < nc; ++i) if (fr[i] > 0) want[i] = maxi(want[i], (int)(u * fr[i] + 0.5f));
    for (int i = 0; i < nc; ++i) { m->mn += cw[i] + (i ? gx : 0); m->mx += maxi(cw[i], want[i]) + (i ? gx : 0); }
}
static int lay_grid(WL_PAGE* p, NODE* n, int cbh)
{
    STYLE* s = n->st; CX c = {p, s, 0}; int cw[MAXTRACK], nc = 0, sh, left, gap, start, ygap = 0, innerH = -1; SUBG* sg = s->sub; GLINES gc, gr;
    int w = n->w - edge_w(n), x0 = n->bd[3] + n->pd[3], y0 = n->bd[0] + n->pd[0], gx = len_at(s->gapx, w), gy = len_at(s->gapy, w);
    ITEM* it = (ITEM*)lmem(p, (unsigned)(count_items(n) + 1) * (unsigned)sizeof(ITEM));
    TRACK* t = (TRACK*)lmem(p, (unsigned)sizeof(TRACK) * MAXTRACK * 4);
    if (!it || !t) return 0;
    TRACK *rt = t + MAXTRACK, *at = rt + MAXTRACK, *ac = at + MAXTRACK; int subw = is_subgrid(s->gcols) && sg && sg->w, subh = is_subgrid(s->grows) && sg;
    if (subw && !s->gapx.set) gx = sg->gx;
    if (subh && !s->gapy.set) gy = sg->gy;
    if (spec_h(n, cbh, &sh)) innerH = clamp_h(n, sh, cbh) - edge_h(n);
    memset(&gc, 0, sizeof(gc)); memset(&gr, 0, sizeof(gr)); gr.row = 1; gc.areas = gr.areas = s->gareas;
    int k = gather(n, n, it), nr = tracks(&c, s->grows, rt, MAXTRACK, maxi(0, innerH), gy, 0, &gr);
    int na = tracks(&c, s->gauto, at, MAXTRACK, maxi(0, innerH), gy, 0, 0), nac = tracks(&c, s->gacols, ac, MAXTRACK, w, gx, 0, 0), nt = tracks(&c, s->gcols, t, MAXTRACK, w, gx, 0, &gc), ar = 0, an = 0;
    if (s->gareas) { ITEM none; area_find(s->gareas, 0, 0, &none, &an, &ar); }
    if (subw) nt = mini(sg->nw, MAXTRACK);
    gc.cnt = mini(MAXTRACK, maxi(nt, an)); gr.cnt = mini(MAXROW - 1, maxi(nr, ar)); if (subh) gr.cnt = maxi(gr.cnt, sg->nh);
    int rows = k ? grid_place(p, s, it, k, &gc, &gr, &nc) : 0;
    if (!k) { nc = maxi(1, gc.cnt); }
    rows = maxi(rows, gr.cnt);
    for (int i = nt; i < nc; ++i) { if (nac) t[i] = ac[(i - nt) % nac]; else { memset(&t[i], 0, sizeof(TRACK)); t[i].fit = 1; } }
    for (int i = nc - 1; i >= 0; --i)       /* auto-fit: columns without anything in them do not count */
    {
        int used = !t[i].afit;
        for (int z = 0; z < k && !used; ++z) used = it[z].c <= i && it[z].c + it[z].cs > i;
        if (used || nc < 2) continue;
        for (int z = i; z + 1 < nc; ++z) t[z] = t[z + 1];
        for (int z = 0; z < k; ++z) if (it[z].c > i) --it[z].c;
        --nc;
    }
    int* rh = (int*)lmem(p, (unsigned)(rows + 1) * 4); int stretch = !s->jset || s->justify == A_STRETCH;
    if (!rh) return 0;
    if (nc == 1 && !nt && t[0].fit && !t[0].kind && !t[0].cap && t[0].fr <= 0 && stretch) t[0].fr = 1;
    for (int i = 0; i < k; ++i) box_edges(it[i].n, w);
    if (subw) { for (int i = 0; i < nc; ++i) cw[i] = i < nt ? sg->w[i] - (i + 1 < nt ? gx : 0) : 0; left = 0; }
    else grid_columns(p, it, k, t, nc, gx, w, stretch, cw, &left);
    spread(s->justify, left, nc, &start, &gap);
    #define ROWT(i) ((i) < nr ? &rt[i] : na ? &at[((i) - nr) % na] : 0)
    for (int i = 0; i < rows; ++i) if (ROWT(i)) rh[i] = maxi(ROWT(i)->px, ROWT(i)->mn);
    #define AUTOROW(i) (!ROWT(i) || (ROWT(i)->fit && ROWT(i)->fr <= 0 && !ROWT(i)->kind))
    for (int i = 0; i < k; ++i)
    {
        NODE* q = it[i].n; int x = x0 + start, aw = (gx + gap) * (it[i].cs - 1);
        for (int b = 0; b < it[i].c; ++b) x += cw[b] + gx + gap;
        for (int b = 0; b < it[i].cs; ++b) aw += cw[it[i].c + b];
        int ja = q->st->jself != A_AUTO ? q->st->jself : s->jitems;
        box_edges(q, aw);
        if (q->st->disp == D_GRID && (is_subgrid(q->st->gcols) || is_subgrid(q->st->grows)) && (q->st->sub = (SUBG*)lmem(p, sizeof(SUBG))))
        {
            SUBG* u = q->st->sub;
            u->gx = gx + gap; u->gy = gy; u->nw = it[i].cs; u->nh = is_subgrid(q->st->grows) ? it[i].rs : 0;
            u->w = is_subgrid(q->st->gcols) ? sub_tracks(p, cw, it[i].c, it[i].cs, u->gx, q->mg[3] + q->bd[3] + q->pd[3], q->mg[1] + q->bd[1] + q->pd[1]) : 0;
        }
        if (is_replaced(q) || q->st->w.set || (q->mgauto & 10) || ja != A_STRETCH) lay_fit(p, q, aw, -1);
        else lay_item(p, q, clamp_w(q, aw - mg_w(q), aw), aw, -1);
        q->x = x + q->mg[3] + align_off(ja, aw - q->w - mg_w(q), q->mgauto, 8, 2);
        it[i].main = aw;
        if (q->st->sub && q->st->sub->own)       /* its rows are ours */
            for (int r = 0, m = mini(it[i].rs, q->st->sub->nown); r < m; ++r) rh[it[i].r + r] = maxi(rh[it[i].r + r], q->st->sub->own[r] + (r ? 0 : q->mg[0] + q->bd[0] + q->pd[0]) + (r + 1 == it[i].rs ? q->mg[2] + q->bd[2] + q->pd[2] : 0));
        else if (it[i].rs == 1) rh[it[i].r] = maxi(rh[it[i].r], ROWT(it[i].r) && !ROWT(it[i].r)->fit && ROWT(it[i].r)->px ? 0 : q->h + mg_h(q));
    }
    for (int i = 0; i < k; ++i)
    {
        int sum = gy * (it[i].rs - 1), last = it[i].r + it[i].rs - 1, f = 0, more;
        if (it[i].rs < 2) continue;
        for (int a = it[i].r; a <= last; ++a) { sum += rh[a]; f += AUTOROW(a); }
        if ((more = it[i].n->h + mg_h(it[i].n) - sum) <= 0) continue;
        if (!f) { TRACK* z = ROWT(last); if (!z || z->fit || z->fr > 0) rh[last] += more; continue; }
        for (int a = it[i].r, z = 0; a <= last; ++a) if (AUTOROW(a)) { rh[a] += more * (z + 1) / f - more * z / f; ++z; }
    }
    if (subh)
    {
        if (!sg->h) { sg->own = rh; sg->nown = rows; }
        else for (int i = 0; i < rows && i < sg->nh; ++i) rh[i] = sg->h[i] - (i + 1 < sg->nh ? gy : 0);
    }
    int total = gy * maxi(0, rows - 1); float fr = 0;
    for (int i = 0; i < rows; ++i) if (ROWT(i)) fr += ROWT(i)->fr;
    if (fr > 0 && innerH < 0) { float u = 0; for (int i = 0; i < rows; ++i) if (ROWT(i) && ROWT(i)->fr > 0 && (float)rh[i] / ROWT(i)->fr > u) u = (float)rh[i] / ROWT(i)->fr; for (int i = 0; i < rows; ++i) if (ROWT(i) && ROWT(i)->fr > 0) rh[i] = maxi(rh[i], (int)(u * ROWT(i)->fr + 0.5f)); }
    for (int i = 0; i < rows; ++i) total += rh[i];
    int H = innerH >= 0 ? innerH : maxi(total, clamp_h(n, 0, cbh) - edge_h(n)), room = H - total;
    if (rows && fr > 0 && room > 0)         /* equal parts, except for rows whose content needs more */
    {
        u8* big = (u8*)lmem(p, (unsigned)rows + 1); int again = big != 0; float u = 0;
        while (again)
        {
            float f = 0, rest = (float)(H - gy * (rows - 1)); again = 0;
            for (int i = 0; i < rows; ++i) if (ROWT(i) && ROWT(i)->fr > 0 && !big[i]) f += ROWT(i)->fr; else rest -= (float)rh[i];
            u = f > 0 ? rest / f : 0;
            for (int i = 0; i < rows; ++i) if (ROWT(i) && ROWT(i)->fr > 0 && !big[i] && (float)rh[i] > u * ROWT(i)->fr + 0.5f) big[i] = 1, again = 1;
        }
        for (int i = 0; i < rows && big; ++i) if (ROWT(i) && ROWT(i)->fr > 0 && !big[i]) rh[i] = (int)(u * ROWT(i)->fr);
    }
    else if (rows && room)
    {
        int f = 0;
        if (s->acontent == A_STRETCH) { for (int i = 0; i < rows; ++i) f += AUTOROW(i); if (f && room > 0) for (int i = 0, z = 0; i < rows; ++i) if (AUTOROW(i)) { rh[i] += room * (z + 1) / f - room * z / f; ++z; } }
        else { spread(s->acontent, room, rows, &start, &ygap); y0 += start; }
    }
    for (int i = 0; i < k; ++i)
    {
        NODE* q = it[i].n; int y = y0, h = (gy + ygap) * (it[i].rs - 1) - mg_h(q), al = align_of(n, q);
        for (int a = 0; a < it[i].r; ++a) y += rh[a] + gy + ygap;
        for (int a = 0; a < it[i].rs; ++a) h += rh[it[i].r + a];
        if (q->st->sub && q->st->sub->own)
        {
            SUBG* u = q->st->sub;
            u->h = sub_tracks(p, rh, it[i].r, it[i].rs, gy, q->mg[0] + q->bd[0] + q->pd[0], q->mg[2] + q->bd[2] + q->pd[2]); u->own = 0;
            if (u->h) lay_item(p, q, q->w, it[i].main, h);
        }
        else if (al == A_STRETCH && !q->st->h.set && !is_replaced(q)) { int z = clamp_h(q, h, -1); if (z != q->h) stretch_to(p, q, z, it[i].main); }
        q->y = y + q->mg[0] + align_off(al, h - q->h, q->mgauto, 1, 4);
        keep_base(n, q);
    }
    #undef ROWT
    #undef AUTOROW
    return maxi(0, H);
}

/* ============================================================ tables */
#define MAXCOL 64
static int table_rows(NODE* t, NODE* table, NODE** rows)
{
    int n = 0;
    if (t->cells == 1) { rows[0] = t; return 1; }     /* cells without a row: the box itself is the row */
    for (NODE* q = t->first; q; q = q->next)
    {
        if (!q->tag || skip_node(q)) continue;
        q->lp = table;
        if (is_abs(q)) continue;
        if (disp_of(q) == D_ROW) rows[n++] = q;
        else if (disp_of(q) == D_ROWGROUP) { q->x = q->y = q->w = q->h = 0; n += table_rows(q, table, rows + n); }
    }
    return n;
}
static int is_cell(const NODE* q) { return q->tag && !skip_node(q) && !is_abs(q); }

static void table_columns(int avail, int nc, const int* mn, int* mx, const int* sw, const float* pc, int* cw)
{
    int sum = 0, wish = 0, slack = 0, flex = 0;
    for (int i = 0; i < nc; ++i)
    {
        mx[i] = maxi(mx[i], mn[i]);
        cw[i] = pc[i] > 0 ? maxi(mn[i], (int)((float)avail * pc[i] / 100)) : sw[i] ? maxi(sw[i], mn[i]) : mn[i];
        sum += cw[i]; slack += cw[i] - mn[i];
        if (!(pc[i] > 0) && !sw[i]) { ++flex; wish += mx[i] - cw[i]; }
    }
    int rest = avail - sum;
    if (rest < 0) { for (int i = 0; i < nc && slack > 0; ++i) cw[i] -= (int)((long long)(cw[i] - mn[i]) * mini(-rest, slack) / slack); return; }
    if (wish > 0)
    {
        int give = mini(wish, rest);
        for (int i = 0; i < nc; ++i) if (!(pc[i] > 0) && !sw[i]) { int a = (int)((long long)(mx[i] - cw[i]) * give / wish); cw[i] += a; rest -= a; }
    }
    long long tot = 0; int left = rest, last = -1;
    for (int i = 0; i < nc; ++i) if (!flex || (!(pc[i] > 0) && !sw[i])) { tot += maxi(1, cw[i]); last = i; }
    for (int i = 0; i < nc && tot; ++i) if (!flex || (!(pc[i] > 0) && !sw[i])) { int a = (int)((long long)rest * maxi(1, cw[i]) / tot); cw[i] += a; left -= a; }
    if (last >= 0) cw[last] += left;
}
static int lay_table(WL_PAGE* p, NODE* n, int cbh)
{
    int w = n->w - edge_w(n), x0 = n->bd[3] + n->pd[3], y = n->bd[0] + n->pd[0], nc = 0, cnt = 1, a, b;
    for (NODE* q = n->first; q; q = q->next) { ++cnt; for (NODE* r = q->first; r; r = r->next) ++cnt; }
    NODE** rows = (NODE**)lmem(p, (unsigned)cnt * 8); int* rh = (int*)lmem(p, (unsigned)cnt * 4);
    int mn[MAXCOL], mx[MAXCOL], sw[MAXCOL], busy[MAXCOL], cw[MAXCOL]; float pc[MAXCOL];
    if (!rows || !rh) return 0;
    memset(mn, 0, sizeof(mn)); memset(mx, 0, sizeof(mx)); memset(sw, 0, sizeof(sw)); memset(busy, 0, sizeof(busy)); memset(cw, 0, sizeof(cw)); memset(pc, 0, sizeof(pc));
    for (NODE* q = n->first; q; q = q->next)            /* caption */
        if (is_cell(q) && disp_of(q) == D_BLOCK && !q->st->capb) { box_edges(q, n->w); lay_own(p, q, n->w - mg_w(q), -1); q->x = q->mg[3]; q->y = n->capt + q->mg[0]; q->lp = n; n->capt += q->h + mg_h(q); }
    y += n->capt;
    int nr = table_rows(n, n, rows), gap = n->st->bspx, gy = n->st->bspy, lead = gap, top = gy, end = gy, self = n->cells == 1, y1 = y, sh;
    if (self && disp_of(n) != D_TABLE)      /* a table without a name around the cells: as wide as they need */
    {
        float part = 0, need = 0, fixed = 0;
        for (NODE* q = n->first; q; q = q->next)
        {
            if (!is_cell(q)) continue;
            minmax(p, q, &a, &b);
            if (q->st->w.p > 0) { part += q->st->w.p; if ((float)b * 100 / q->st->w.p > need) need = (float)b * 100 / q->st->w.p; } else fixed += (float)b;
        }
        if (part < 100) { fixed = fixed * 100 / (100 - part); if (fixed > need) need = fixed; if (need < (float)w) w = (int)(need + 0.5f); }
    }
    if (n->st->collapse)
    {
        cell_overlap(n, &gap, &gy); lead = top = end = 0;
        if (gap && n->bd[3]) { x0 = 0; w = n->w; }
        if (gy && n->bd[0]) { y -= n->bd[0]; end = -n->bd[2]; }
        gap = -gap; gy = -gy;
    }
    int fixed = n->st->tfix && n->st->w.set;       /* widths come from <col> and the first row only */
    if (tag_is(n, "table")) table_cols(n, sw, pc, MAXCOL);
    for (int r = 0; r < nr; ++r)
    {
        int c = 0;
        for (NODE* q = rows[r]->first; q; q = q->next)
        {
            if (!is_cell(q)) continue;
            while (c < MAXCOL && busy[c] > 0) ++c;
            q->index = c < MAXCOL ? c : -1;
            if (c >= MAXCOL) continue;
            q->colspan = maxi(1, mini(q->colspan, MAXCOL - c)); q->rowspan = maxi(1, mini(q->rowspan, nr - r));
            minmax(p, q, &a, &b);
            if (fixed)
            {
                if (!r && q->st->w.set) for (int i = 0; i < q->colspan; ++i) if (!sw[c + i] && !(pc[c + i] > 0)) { if (q->st->w.p > 0) pc[c + i] = q->st->w.p / (float)q->colspan; else sw[c + i] = maxi(1, b / q->colspan); }
            }
            else if (q->colspan == 1)
            {
                mn[c] = maxi(mn[c], cell_min(q, a)); mx[c] = maxi(mx[c], b);
                if (q->st->w.p > pc[c]) pc[c] = q->st->w.p;
                else if (q->st->w.set && q->st->w.p == 0) sw[c] = maxi(sw[c], b);
            }
            for (int i = 0; i < q->colspan; ++i) busy[c + i] = q->rowspan;
            c += q->colspan; nc = maxi(nc, c);
        }
        for (int i = 0; i < MAXCOL; ++i) if (busy[i] > 0) --busy[i];
    }
    for (int r = 0; r < nr; ++r) for (NODE* q = rows[r]->first; q; q = q->next)
    {
        if (fixed || !is_cell(q) || q->index < 0 || q->colspan == 1) continue;
        int s1 = 0, s2 = 0, k = q->colspan; minmax(p, q, &a, &b);
        for (int i = 0; i < k; ++i) { s1 += mn[q->index + i]; s2 += mx[q->index + i]; }
        for (int i = 0; i < k; ++i) { mn[q->index + i] += maxi(0, a - s1 + k - 1) / k; mx[q->index + i] += maxi(0, b - s2) / k; }
    }
    table_columns(w - gap * maxi(0, nc - 1) - 2 * lead, nc, mn, mx, sw, pc, cw);
    for (int r = 0; r < nr; ++r)
    {
        if (!self) { box_edges(rows[r], w); spec_h(rows[r], -1, &rh[r]); }
        for (NODE* q = rows[r]->first; q; q = q->next)
        {
            if (!q->tag || skip_node(q)) continue;
            q->lp = rows[r]; q->x = q->y = 0;
            if (is_abs(q)) continue;
            if (q->index < 0) { q->w = q->h = 0; q->st->disp = D_NONE; continue; }
            int bw = gap * (q->colspan - 1); q->x = lead;
            for (int i = 0; i < q->colspan; ++i) bw += cw[q->index + i];
            for (int i = 0; i < q->index; ++i) q->x += cw[i] + gap;
            lay_own(p, q, bw, -1);
            if (q->rowspan == 1) rh[r] = maxi(rh[r], q->h);
        }
    }
    for (int r = 0; r < nr; ++r) for (NODE* q = rows[r]->first; q; q = q->next)
    {
        if (!is_cell(q) || q->rowspan == 1) continue;
        int h = gy * (q->rowspan - 1);
        for (int i = 0; i < q->rowspan; ++i) h += rh[r + i];
        rh[r + q->rowspan - 1] += maxi(0, q->h - h);
    }
    if (nr) y += top;
    if (nr && disp_of(n) == D_TABLE && ((spec_h(n, cbh, &sh) && (sh = clamp_h(n, sh, cbh)) > 0) || (sh = clamp_h(n, 0, cbh)) > edge_h(n)))      /* a higher table shares the rest among its rows */
    {
        int sum = y - y1 + (n->st->collapse ? 0 : end) + gy * (nr - 1), room; long long all = 0;
        for (int r = 0; r < nr; ++r) { sum += rh[r]; all += maxi(1, rh[r]); }
        room = sh - edge_h(n) - sum + n->capt;
        for (int r = 0, left = room; r < nr && room > 0; ++r) { int a = r + 1 < nr ? (int)((long long)room * maxi(1, rh[r]) / all) : left; rh[r] += a; left -= a; }
    }
    for (int r = 0; r < nr; ++r)
    {
        NODE* t = rows[r]; if (!self) { t->x = x0; t->y = y; t->w = w; t->h = rh[r]; }
        for (NODE* q = t->first; q; q = q->next)
        {
            if (!is_cell(q)) continue;
            int h = gy * (q->rowspan - 1), va = q->st->valign;
            for (int i = 0; i < q->rowspan; ++i) h += rh[r + i];
            int d = maxi(0, h - q->h), sh = va == 1 ? d / 2 : va == 3 ? d : 0;
            q->h += d;
            if (sh) move_content(q, sh);
            if (self) { q->x += x0; q->y = y; }
        }
        y += rh[r] + (r + 1 < nr ? gy : end);
    }
    for (NODE* g = n->first; g; g = g->next)        /* the box of a group is that of its rows */
    {
        if (!is_cell(g) || disp_of(g) != D_ROWGROUP || g->cells) continue;
        int lo = 0x7FFFFFFF, hi = 0;
        for (NODE* q = g->first; q; q = q->next) if (is_cell(q) && disp_of(q) == D_ROW) { lo = mini(lo, q->y); hi = maxi(hi, q->y + q->h); }
        if (hi > lo) { g->x = x0; g->y = lo; g->w = w; g->h = hi - lo; }
    }
    int bot = y + n->bd[2] + n->pd[2];
    for (NODE* q = n->first; q; q = q->next)
        if (is_cell(q) && disp_of(q) == D_BLOCK && q->st->capb) { box_edges(q, n->w); lay_own(p, q, n->w - mg_w(q), -1); q->x = q->mg[3]; q->y = bot + n->capb + q->mg[0]; q->lp = n; n->capb += q->h + mg_h(q); }
    y += n->capb;
    return maxi(0, y - n->bd[0] - n->pd[0]);
}

/* Lays out the content for a given width and sets the height */
/* Text in several columns: laid out as one narrow column, then cut into pieces of the same height */
static int lay_columns(WL_PAGE* p, NODE* n, int cbh)
{
    STYLE* s = n->st; int w = n->w, inner = w - edge_w(n), gap = s->gapx.set ? len_at(s->gapx, inner) : (int)s->fs, k = maxi(1, s->cols), y0 = n->bd[0] + n->pd[0], top[21] = {0}, c, high = 0;
    if (s->colw.set && s->colw.v > 0) { int fit = maxi(1, (inner + gap) / ((int)s->colw.v + gap)); k = s->cols ? mini(k, fit) : fit; }
    k = mini(k, 20);
    int cw = maxi(20, (inner - gap * (k - 1)) / k); BFC f = {0, 0, 0};
    n->w = cw + edge_w(n);
    int h = lay_flow(p, n, cbh, &f, 0, 0), nu = 0, cap = 1, part, need = 0, line = 1;
    typedef struct { int t, b, c, line; } UNIT;       /* a line or a box: stays in one piece */
    for (FRAG* q = n->frag; q; q = q->next) ++cap;
    for (NODE* q = n->first; q; q = q->next) ++cap;
    UNIT* u = (UNIT*)lmem(p, (unsigned)cap * sizeof(UNIT));
    if (!u) { n->w = w; return h; }
    #define ADD(top_, h_) do { int t_ = (top_), b_ = t_ + (h_), i_ = nu; if (i_ && t_ < u[i_ - 1].b && t_ >= u[i_ - 1].t) { u[i_ - 1].b = maxi(u[i_ - 1].b, b_); break; } for (; i_ && u[i_ - 1].t > t_; --i_) u[i_] = u[i_ - 1]; u[i_].t = t_; u[i_].b = b_; u[i_].line = line; ++nu; } while (0)
    for (FRAG* q = n->frag; q; q = q->next) { int more = q->node->tag ? 0 : maxi(0, (int)line_h(q->node->parent->st) - q->h); ADD(q->y - more / 2, q->h + more); }
    line = 0;
    for (NODE* q = n->first; q; q = q->next) if (q->tag && !skip_node(q) && !is_abs(q) && !is_inline(q) && q->h > 0) ADD(q->y, q->h);
    #undef ADD
    for (int i = 0; i < nu; ++i) need = maxi(need, u[i].b - u[i].t);
    part = maxi(need, (h + k - 1) / k);
    for (int pass = 0; pass < 400; ++pass)      /* the smallest height for which all of it fits into the columns */
    {
        int next = 0x7FFFFFFF, from = y0; c = 0;
        for (int i = 0; i < nu; ++i)
        {
            if (u[i].b - from > part && u[i].t > from) { next = mini(next, u[i].b - from); ++c; from = u[i].t; if (i == nu - 1 && i > 2 && u[i].line && u[i - 1].line && u[i - 2].line && u[i - 2].c == c - 1 && u[i - 1].c == c - 1 && c < k) { u[i - 1].c = c; from = u[i - 1].t; } }
            u[i].c = mini(c, k - 1);
        }
        if (c < k || next == 0x7FFFFFFF) break;
        part = next;
    }
    for (int i = nu - 1; i >= 0; --i) top[u[i].c] = u[i].t;
    top[0] = y0;
    #define MOVE(q, mid) do { int m_ = (mid), i_ = 0; while (i_ + 1 < nu && u[i_ + 1].t <= m_) ++i_; c = nu ? u[i_].c : 0; (q)->x += c * (cw + gap); (q)->y += y0 - top[c]; } while (0)
    for (FRAG* q = n->frag; q; q = q->next) { MOVE(q, q->y + q->h / 2); if (q->node->tag) { q->node->x = q->x; q->node->y = q->y; } }
    for (NODE* q = n->first; q; q = q->next) if (q->tag && !skip_node(q) && !is_abs(q) && !is_inline(q)) MOVE(q, q->y);
    #undef MOVE
    for (int i = 0; i < nu; ++i) { high = maxi(high, u[i].b - top[u[i].c]); n->coln = u[i].c + 1; }
    n->colw = cw + gap; n->colh = high;
    n->w = w;
    return high;
}
static int all_inline(const NODE* n) { for (const NODE* q = n->first; q; q = q->next) if (q->tag && !skip_node(q) && (!is_inline(q) || q->st->flt || q->st->pos >= P_ABS || !all_inline(q))) return 0; return 1; }
static void lay(WL_PAGE* p, NODE* n, int w, int cbh, BFC* bf, int bx, int by)
{
    int h, sh, d = disp_of(n), have = spec_h(n, cbh, &sh);
    n->capt = n->capb = n->coln = n->bal = n->nlines = 0;
    n->w = w; n->base = -1; n->frag = n->fragLast = 0; n->nline = n->clampH = 0; n->clampF = 0;
    int rh = !have && n->st->ratio > 0 ? (int)((float)w / n->st->ratio) : 0;     /* children may use it for their percentages */
    ++p->depth;
    if (d == D_GRID || (d == D_IFLEX && n->st->igrid)) h = lay_grid(p, n, cbh);
    else if (is_flexbox(d)) h = lay_flex(p, n, cbh);
    else if (n->cells == 1 || (d == D_TABLE && !n->cells)) h = lay_table(p, n, cbh);
    else if ((n->st->cols > 1 || (n->st->colw.set && n->st->colw.v > 0)) && !n->st->clampn) h = lay_columns(p, n, cbh);
    else h = lay_flow(p, n, have ? clamp_h(n, sh, cbh) - edge_h(n) : rh > 0 ? maxi(0, clamp_h(n, rh, cbh) - edge_h(n)) : -1, bf, bx, by);
    if (n->st->tbal && n->nlines > 1 && n->nlines < 7 && !n->clampH && (d == D_BLOCK || d == D_LISTITEM || d == D_IBLOCK) && all_inline(n))
    {
        int want = n->nlines, lo = 0, hi = (w - edge_w(n)) / 2;     /* the narrowest lines that are not more */
        for (int i = 0; i < 9; ++i)
        {
            n->bal = i < 8 ? (lo + hi + 1) / 2 : lo; n->base = -1; n->frag = n->fragLast = 0; n->nlines = 0;
            h = lay_flow(p, n, -1, bf, bx, by);
            if (n->nlines <= want) lo = n->bal; else hi = n->bal - 1;
        }
    }
    --p->depth;
    if (n->clampH) { h = mini(h, n->clampH - n->bd[0] - n->pd[0]); if (!n->st->ovf) n->st->ovf = 1; }
    h += edge_h(n);
    n->sch = h;
    if (have) h = d == D_TABLE || d == D_CELL ? maxi(h, sh + n->capt + n->capb) : sh;
    else if (n->st->ratio > 0) h = maxi(n->st->ovf ? 0 : h, rh);
    n->h = clamp_h(n, h, cbh);
    if (n->h > n->sch + 1 && tag_is(n, "button") && !is_flexbox(d) && d != D_GRID) move_content(n, (n->h - n->sch) / 2);     /* its text stays in the middle */
}

/* ============================================================ positioned boxes, page coordinates */
static NODE* containing(WL_PAGE* p, NODE* n)
{
    if (n->st->pos != P_FIXED)
        for (NODE* q = n->parent; q; q = q->parent) if (q->st->pos != P_STATIC || q->st->tx.set || q->st->ty.set) return q;
    return p->root;
}
static void origin(const NODE* n, int* x, int* y) { *x = *y = 0; for (; n; n = n->lp) { *x += n->x; *y += n->y; } }
static int is_fixed(const NODE* n) { for (; n; n = n->parent) if (n->st && n->st->pos == P_FIXED) return 1; return 0; }

static void place_abs(WL_PAGE* p, NODE* n)
{
    STYLE* s = n->st; NODE* cb = containing(p, n); int cx, cy, px, py, cw = p->width, ch = p->viewH, w, sx = n->x, sy = n->y;
    int l = s->off[3].set, r = s->off[1].set, t = s->off[0].set, b = s->off[2].set;
    origin(cb, &cx, &cy); origin(n->lp, &px, &py);
    if (cb == p->root) cx = cy = 0;
    else if (disp_of(cb) == D_INLINE && !is_replaced(cb)) { cw = cb->lp ? cb->lp->w : cw; ch = (int)line_h(cb->st); }
    else { cx += cb->bd[3]; cy += cb->bd[0]; cw = cb->w - cb->bd[1] - cb->bd[3]; ch = cb->h - cb->bd[0] - cb->bd[2]; }
    int lv = len_at(s->off[3], cw), rv = len_at(s->off[1], cw), tv = len_at(s->off[0], ch), bv = len_at(s->off[2], ch);
    box_edges(n, cw);
    if (is_replaced(n)) lay_fit(p, n, cw, ch);
    else
    {
        if (!s->w.set && !s->wfit && l && r) w = clamp_w(n, cw - lv - rv - mg_w(n), cw);
        else { w = shrink_fit(p, n, cw - (l ? lv : r ? rv : 0)); if (s->w.set) w = clamp_w(n, spec_w(n, cw), cw); box_edges(n, cw); }
        LEN keep = s->h; u8 bb = s->bbox;
        if (!s->h.set && t && b) { s->h = len_px((float)maxi(0, ch - tv - bv - mg_h(n))); s->bbox = 1; }
        lay_own(p, n, w, ch); box_edges(n, cw);
        s->h = keep; s->bbox = bb;
    }
    int x = l ? cx + lv + n->mg[3] : r ? cx + cw - rv - n->mg[1] - n->w : px + sx + n->mg[3];
    int y = t ? cy + tv + n->mg[0] : b ? cy + ch - bv - n->mg[2] - n->h : py + sy + n->mg[0];
    if (l && r && (n->mgauto & 10) == 10) x = cx + lv + (cw - lv - rv - n->w) / 2;
    if (t && b && (n->mgauto & 5) == 5) y = cy + tv + (ch - tv - bv - n->h) / 2;
    n->x = x - px; n->y = y - py;
}
static void lay_abs(WL_PAGE* p, NODE* n)
{
    if (!n->tag || skip_node(n)) return;
    STYLE* s = n->st; int box = disp_of(n) != D_INLINE || is_replaced(n);
    if (is_abs(n) && n->lp) place_abs(p, n);
    else if (s->pos == P_REL && !s->sticky && box)
    {
        int cw = n->lp ? n->lp->w : p->width, ch = n->lp ? n->lp->h : p->viewH;
        n->x += s->off[3].set ? len_at(s->off[3], cw) : s->off[1].set ? -len_at(s->off[1], cw) : 0;
        n->y += s->off[0].set ? len_at(s->off[0], ch) : s->off[2].set ? -len_at(s->off[2], ch) : 0;
    }
    if (box) { if (s->tx.set) n->x += len_at(s->tx, n->w); if (s->ty.set) n->y += len_at(s->ty, n->h); }
    for (NODE* q = n->first; q; q = q->next) lay_abs(p, q);
}
static void clip_inside(const NODE* n, int* l, int* t, int* r, int* b)
{
    *l = maxi(*l, n->ax + n->bd[3]); *t = maxi(*t, n->ay + n->bd[0]);
    *r = mini(*r, n->ax + n->w - n->bd[1]); *b = mini(*b, n->ay + n->h - n->bd[2]);
}
static int clips(const WL_PAGE* p, const NODE* n) { return n->st->ovf && disp_of(n) != D_INLINE && n != p->root && n != p->body; }

static void finish(WL_PAGE* p, NODE* n, int l, int t, int r, int b, int fixed)
{
    if (!n->tag || skip_node(n)) return;
    n->ax = n->x + (n->lp ? n->lp->ax : 0); n->ay = n->y + (n->lp ? n->lp->ay - n->lp->scy : 0);
    n->scy = n->st->ovf == 2 && clips(p, n) ? maxi(0, mini(n->scy, n->sch - n->h)) : 0;
    fixed |= n->st->pos == P_FIXED;
    if (is_abs(n))          /* clipped only by its containing block and what lies outside of that */
    {
        NODE* c = containing(p, n);
        l = t = -1000000; r = b = 100000000;
        if (c != p->root) { l = c->cl; t = c->ct; r = c->cr; b = c->cb; if (clips(p, c)) clip_inside(c, &l, &t, &r, &b); }
    }
    n->cl = l; n->ct = t; n->cr = r; n->cb = b;
    if (clips(p, n)) clip_inside(n, &l, &t, &r, &b);
    if (!fixed && !n->st->hidden && n != p->root && (disp_of(n) != D_INLINE || is_replaced(n))) p->height = maxi(p->height, mini(n->ay + n->h, n->cb));
    for (NODE* q = n->first; q; q = q->next) finish(p, q, l, t, r, b, fixed);
}

/* How far a sticky box is moved down when the page is scrolled to sy */
static int sticky_dy(const NODE* n, int sy)
{
    const NODE* c = n->lp;
    if (!n->st->sticky || !n->st->off[0].set || !c) return 0;
    for (const NODE* q = c; q; q = q->lp) if (q->st->ovf && q->parent && !tag_is(q, "body")) return 0;
    while (c->lp && (disp_of(c) == D_ROW || disp_of(c) == D_ROWGROUP)) c = c->lp;
    return maxi(0, mini(sy + len_at(n->st->off[0], 0) - n->ay, c->ay + c->h - c->bd[2] - c->pd[2] - n->ay - n->h));
}
static void unsynth_all(WL_PAGE* p) { if (p->synths) unsynth(p->root); p->synths = 0; }
static void place_all(WL_PAGE* p)
{
    p->height = 0;
    finish(p, p->root, -1000000, -1000000, 100000000, 100000000, 0);
    p->height = mini(p->height, 2000000);
}

/* The style sheets in the order of the page. The text of a style element can also be in text nodes that a script put into it */
static void parse_sheets(WL_PAGE* p)
{
    for (NODE* n = p->root; n; )
    {
        int st = n->tag && tag_is(n, "style"); const char *t = 0, *media;
        if (st)
        {
            t = n->text;
            if (n->first) { GROW g = {0, 0, 0}; text_of(n, &g); t = g.s ? pstr(&p->sheetMem, g.s, g.n) : 0; if (g.s) free(g.s); }
        }
        else if (n->tag && n->svg && tag_is(n, "link")) t = p->sheetText[n->svg - 1];
        if (t && (!(media = attr_of(n, "media")) || !*media || media_ok(p, media, media + slen(media)))) parse_sheet(p, t, t + slen(t), 0, 0);
        if (n->first && !st) { n = n->first; continue; }
        while (n && !n->next) n = n->parent;
        if (n) n = n->next;
    }
}

static int cq_moved(NODE* n)
{
    int r = 0;
    if (!n->tag || !n->st || n->st->disp == D_NONE) return 0;
    if (n->st->ctype)
    {
        int w = maxi(1, n->w - edge_w(n)), h = n->st->ctype == 2 ? maxi(1, n->h - edge_h(n)) : 0;
        r = w != n->cqw || h != n->cqh; n->cqw = w; n->cqh = h;
    }
    for (NODE* q = n->first; q; q = q->next) r |= cq_moved(q);
    return r;
}
int wl_layout(WL_PAGE* p, int width, int viewHeight)
{
    if (!p) return 0;
    int resized = p->width != width || p->viewH != viewHeight, pass = 0;
    if (!p->dirty && !resized) return p->height;
    unsynth_all(p);
    chunk_free(&p->lay);
    p->width = width; p->viewH = viewHeight; p->depth = 0; p->height = 0;
    p->nanim = p->ncnt = 0; p->am = &p->lay; unsigned t0 = GetTickCount();
    if (p->dirty == 2 || resized)           /* media queries depend on the window */
    {
        chunk_free(&p->sheetMem);
        memset(p->bucket, 0, sizeof(p->bucket)); p->any = 0; p->nrule = 0; p->keys = 0; p->props = 0; p->hasZoom = p->hasLetter = 0; p->cq = 0; p->hasCq = p->impDepth = 0; p->nhovc = p->hasFocus = p->nlayer = p->layer = 0; p->regHover = 1;
        parse_sheet(p, g_ua, g_ua + sizeof(g_ua) - 1, UA_SPEC, 0);
        parse_sheets(p);
        p->regHover = 0;
    }
    p->root->st = 0;
    style_node(p, p->root, 0);
    NODE* r = p->root; u32 bg = 0;
    again:
    if (!skip_node(r))
    {
        if (r->st->disp == D_INLINE) r->st->disp = D_BLOCK;
        box_edges(r, width); r->x = r->y = 0; r->lp = 0;
        lay_own(p, r, width, viewHeight);
        r->h = maxi(r->h, viewHeight);
        lay_abs(p, r);
        if (p->hasCq && pass++ < 4 && cq_moved(r))      /* containers have another size than their queries were answered for */
        {
            unsynth_all(p); chunk_free(&p->lay); p->nanim = p->ncnt = 0; p->depth = 0; r->st = 0;
            style_node(p, r, 0);
            goto again;
        }
        place_all(p);
        bg = r->st->bg;
        if (!(bg >> 24) && p->body->st) bg = p->body->st->bg;
    }
    p->pageBg = bg >> 24 ? bg | 0xFF000000 : 0xFFFFFFFF;
    p->layMs = GetTickCount() - t0; p->layT = p->now;
    p->dirty = 0;
    return p->height;
}
