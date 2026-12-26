/* web_layout_dom.h - part of web_layout.c: what page scripts can read and change.
 * js_dom.h builds the objects that a script sees on top of wl_dom(). */

static void put(GROW* g, const char* s, int n)
{
    if (g->n + n + 1 > g->cap)
    {
        int cap = maxi(256, (g->n + n + 1) * 2); char* d = (char*)malloc((unsigned)cap);
        if (!d) return;
        if (g->s) { memcpy(d, g->s, (unsigned)g->n); free(g->s); }
        g->s = d; g->cap = cap;
    }
    if (n) memcpy(g->s + g->n, s, (unsigned)n);
    g->n += n; g->s[g->n] = 0;
}
static void puts_(GROW* g, const char* s) { put(g, s, slen(s)); }

/* ---- handles */
static int handle(WL_PAGE* p, NODE* n)
{
    if (!n) return 0;
    if (n->hid) return n->hid;
    if (p->nhnd + 1 >= p->capHnd)
    {
        int cap = maxi(256, p->capHnd * 2); NODE** d = (NODE**)malloc((unsigned)cap * sizeof(NODE*));
        if (!d) return 0;
        if (p->hnd) { memcpy(d, p->hnd, (unsigned)p->capHnd * sizeof(NODE*)); free(p->hnd); }
        p->hnd = d; p->capHnd = cap;
    }
    p->hnd[++p->nhnd] = n;
    return n->hid = p->nhnd;
}
static NODE* node_of(WL_PAGE* p, int h) { return h > 0 && h <= p->nhnd ? p->hnd[h] : 0; }

/* ---- the tree without the boxes that the style pass adds */
static NODE* real_from(NODE* c)
{
    for (; c; c = c->next)
    {
        if (!c->synth) return c;
        if (c->synth == 2 && c->first) return c->first;
    }
    return 0;
}
static NODE* dom_first(NODE* n) { return n->tag ? real_from(n->first) : 0; }
static NODE* dom_next(NODE* n)
{
    if (n->next) return real_from(n->next);
    return n->parent && n->parent->synth == 2 ? real_from(n->parent->next) : 0;
}
static NODE* dom_parent(NODE* n) { n = n->parent; while (n && n->synth) n = n->parent; return n; }
static NODE* dom_prev(NODE* n)
{
    NODE *q = dom_parent(n), *last = 0;
    if (!q) return 0;
    for (q = dom_first(q); q && q != n; q = dom_next(q)) last = q;
    return last;
}
static NODE* dom_last(NODE* n) { NODE* l = 0; for (NODE* q = dom_first(n); q; q = dom_next(q)) l = q; return l; }

/* ---- changes */
static void changed(WL_PAGE* p, int how) { unsynth_all(p); p->dirty = maxi(p->dirty, how); }

static void forget(WL_PAGE* p, NODE* n)         /* the subtree leaves the page */
{
    if (n == p->selA || n == p->selB) p->selA = p->selB = 0;
    n->sa = n->sb = 0;
    if (n == p->hovNode) { for (NODE* q = n; q; q = q->parent) q->hov = 0; p->hovNode = 0; }
    if (n->ctl) { if (p->focus == n->ctl - 1) p->focus = -1; if (p->openSel == n->ctl - 1) p->openSel = -1; }
    if ((n->tag && tag_is(n, "style")) || (n->parent && n->parent->tag && tag_is(n->parent, "style"))) p->dirty = 2;
    if (n->svg && n->tag && tag_is(n, "link")) { p->sheetText[n->svg - 1] = p->sheetUrl[n->svg - 1] = 0; n->svg = 0; p->dirty = 2; }
    for (NODE* q = n->first; q; q = q->next) forget(p, q);
}
static void node_free(WL_PAGE* p, NODE* n)
{
    if (n->hid) return;                         /* a script still has it, and all that is in it */
    for (NODE *q = n->first, *next; q; q = next) { next = q->next; q->parent = q->prev = q->next = 0; node_free(p, q); }
    n->first = n->last = 0;
    if (n->ctl) { CTL* c = &p->ctl[n->ctl - 1]; ctl_clear(c); c->kind = C_HIDDEN; c->form = -1; }
    n->next = p->freeNodes; p->freeNodes = n; --p->nnode;
}
static void detach(WL_PAGE* p, NODE* n)
{
    NODE *box = n->parent, *shown = shown_option(p, box);
    if (!box) return;
    if (attached(p, n)) forget(p, n);
    drop_style(n);
    node_unlink(n);
    n->parent = n->prev = n->next = 0;
    inside_changed(p, box, shown, 0);
}
static int form_of(NODE* n) { for (; n; n = n->parent) if (tag_is(n, "form")) return n->formno; return 0; }
static void link_in(WL_PAGE* p, NODE* parent, NODE* n, NODE* before)
{
    NODE* shown = shown_option(p, parent);
    n->parent = parent; n->next = before; n->prev = before ? before->prev : parent->last;
    if (n->prev) n->prev->next = n; else parent->first = n;
    if (before) before->prev = n; else parent->last = n;
    if (n->tag && n->tag[0] != '#') scan(p, n, form_of(parent));
    if (tag_is(parent, "style")) p->dirty = 2;
    inside_changed(p, parent, shown, n);
}
static void insert_node(WL_PAGE* p, NODE* parent, NODE* n, NODE* before)
{
    if (!parent->tag || in_node(parent, n) || n == before || n == p->root || n == p->body || (before && before->parent != parent)) return;
    if (tag_is(n, "#fragment"))
    {
        while (n->first) { NODE* q = n->first; node_unlink(q); link_in(p, parent, q, before); }
        return;
    }
    detach(p, n);
    link_in(p, parent, n, before);
}
static void clear_node(WL_PAGE* p, NODE* n)
{
    while (n->first)
    {
        NODE* q = n->first;
        detach(p, q);
        node_free(p, q);
    }
}
static void set_attr(WL_PAGE* p, NODE* n, const char* name, const char* val, int caps)
{
    const char* k = name_of(p, name, slen(name), !caps); ATTR** a = &n->attr;
    while (*a && (*a)->name != k) a = &(*a)->next;
    if (!val) { if (!*a) return; *a = (*a)->next; }
    else
    {
        if (!*a) { *a = (ATTR*)pmem(p, sizeof(ATTR)); if (!*a) return; (*a)->name = k; }
        else if (slen((*a)->val) == slen(val) && !memcmp((*a)->val, val, strlen(val))) return;
        (*a)->val = pstr(&p->mem, val, slen(val));
    }
    if (ieq(k, "id")) n->id = val ? nm(p, val) : 0;
    if (ieq(k, "class")) { n->cls = 0; n->ncls = 0; if (val) read_classes(p, n, val); }
    if (n->ctl)
    {
        CTL* c = &p->ctl[n->ctl - 1];
        c->name = attr_of(n, "name"); c->disabled = attr_of(n, "disabled") != 0;
        if (ieq(k, "checked")) c->on = val != 0;
        if (ieq(k, "type") || ieq(k, "value") || ieq(k, "multiple")) ctl_setup(c);
    }
    if (tag_is(n, "option") && (ieq(k, "selected") || ieq(k, "disabled"))) inside_changed(p, n->parent, shown_option(p, n->parent), val ? n : 0);
    if (n->svg && tag_is(n, "link") && ieq(k, "href")) n->svg = 0;
    if (tag_is(n, "link") && attached(p, n)) scan(p, n, 0);
    if (in_list(n->tag, "style link") && ieq(k, "media")) p->dirty = 2;
    changed(p, 1);
}

/* ---- text and HTML */
static void text_of(NODE* n, GROW* g)
{
    if (n->text && !tag_is(n, "svg") && (!n->tag || in_list(n->tag, "script style noscript #comment"))) puts_(g, n->text);
    for (NODE* q = dom_first(n); q; q = dom_next(q)) if (!tag_is(q, "#comment")) text_of(q, g);
}
static void put_escaped(GROW* g, const char* s, int attr)
{
    for (; *s; ++s)
    {
        if (*s == '&') puts_(g, "&amp;");
        else if (*s == '<') puts_(g, "&lt;");
        else if (*s == '>') puts_(g, "&gt;");
        else if (*s == '"' && attr) puts_(g, "&quot;");
        else if ((u8)s[0] == 0xC2 && (u8)s[1] == 0xA0) { puts_(g, "&nbsp;"); ++s; }
        else put(g, s, 1);
    }
}
/* Names of SVG are written with capitals; the tree has them in small letters */
static const char* svg_name(const char* s)
{
    static const char list[] = "viewBox preserveAspectRatio gradientUnits gradientTransform spreadMethod clipPathUnits patternUnits patternTransform patternContentUnits maskUnits maskContentUnits markerWidth markerHeight markerUnits refX refY textLength lengthAdjust pathLength startOffset stdDeviation baseFrequency numOctaves tableValues attributeName repeatCount keyTimes keySplines calcMode linearGradient radialGradient clipPath textPath foreignObject feGaussianBlur feColorMatrix feOffset feBlend feFlood feMerge feMergeNode feComposite feDropShadow feTurbulence animateTransform animateMotion ";
    static char out[24];
    for (const char* q = list; *q; )
    {
        const char* e = q; int i = 0;
        while (*e != ' ') ++e;
        while (q + i < e && low(q[i]) == s[i]) ++i;
        if (q + i == e && !s[i]) { memcpy(out, q, (unsigned)i); out[i] = 0; return out; }
        q = e + 1;
    }
    return s;
}
static int g_inSvg;
static void html_of(NODE* n, GROW* g, int outer)
{
    if (!n->tag) { if (in_list(n->parent && n->parent->tag ? n->parent->tag : "", "script style")) puts_(g, n->text); else put_escaped(g, n->text, 0); return; }
    if (tag_is(n, "#comment")) { puts_(g, "<!--"); puts_(g, n->text); puts_(g, "-->"); return; }
    int svg = tag_is(n, "svg"); const char* tag = 0;
    if (svg) ++g_inSvg;
    if (outer && n->tag[0] != '#')
    {
        tag = g_inSvg ? svg_name(n->tag) : n->tag;
        puts_(g, "<"); puts_(g, tag);
        for (ATTR* a = n->attr; a; a = a->next) { puts_(g, " "); puts_(g, g_inSvg ? svg_name(a->name) : a->name); puts_(g, "=\""); put_escaped(g, a->val, 1); puts_(g, "\""); }
        puts_(g, ">");
        if (in_list(n->tag, "br hr img input meta link area base col embed source track wbr param")) return;
    }
    if (n->text && !svg) puts_(g, n->text);
    for (NODE* q = dom_first(n); q; q = dom_next(q)) html_of(q, g, 1);
    if (tag) { puts_(g, "</"); puts_(g, g_inSvg ? svg_name(n->tag) : n->tag); puts_(g, ">"); }
    if (svg) --g_inSvg;
}

/* An <svg> of the page as text for svg_draw(): the style sheets of the page are written into it, and what <use> takes from another <svg> */
static NODE* by_name(NODE* n, const char* id);
static void svg_put(WL_PAGE* p, NODE* n, NODE* top, GROW* g, GROW* defs, int depth)
{
    RULE* m[60]; const char* st = attr_of(n, "style"); int k;
    if (!n->tag) { put_escaped(g, n->text, 0); return; }
    if (n->tag[0] == '#' || depth > 40) return;
    puts_(g, "<"); puts_(g, n->tag);
    for (ATTR* a = n->attr; a; a = a->next) if (!ieq(a->name, "style")) { puts_(g, " "); puts_(g, a->name); puts_(g, "=\""); put_escaped(g, a->val, 1); puts_(g, "\""); }
    k = collect(p, n, m, 60, 0);
    CX c; memset(&c, 0, sizeof(c)); c.p = p; c.s = top->st;
    puts_(g, " style=\"");
    for (int i = 0; i < k; ++i)
        for (DECL* d = m[i]->decl; d; d = d->next)
            if (d->name && (d->prop == PR_OTHER ? starts(d->name, "fill") || starts(d->name, "stroke") || starts(d->name, "stop-") || starts(d->name, "text-anchor") || starts(d->name, "clip-rule") :
                            d->prop == PR_COLOR ? n != top : d->prop == PR_OPAC ? n != top : d->prop == PR_TRANSFORM ? n != top : d->prop == PR_DISPLAY ? n != top && starts(d->val, "none") : d->prop == PR_VIS || (n != top && (d->prop == PR_FS || d->prop == PR_FW || d->prop == PR_FF))))
            {
                const char* v = var_expand(&c, d->val, 0);
                if (v && slen(v) < 300) { puts_(g, d->name); puts_(g, ":"); put_escaped(g, v, 1); puts_(g, ";"); }
            }
    if (st) { const char* v = var_expand(&c, st, 0); put_escaped(g, v ? v : st, 1); }
    puts_(g, "\">");
    if (tag_is(n, "use") && depth < 30)
    {
        const char* h = attr_of(n, "href");
        if (!h) h = attr_of(n, "xlink:href");
        NODE* q = h && h[0] == '#' && h[1] ? by_name(p->root, nm(p, h + 1)) : 0;
        if (q && !in_node(q, top) && !in_node(n, q) && defs->n < 200000) svg_put(p, q, top, defs, defs, depth + 10);
    }
    if (n->text && n != top) put_escaped(g, n->text, 0);
    for (NODE* q = dom_first(n); q; q = dom_next(q)) svg_put(p, q, top, g, defs, depth + 1);
    if (n == top && defs->n) { puts_(g, "<defs>"); put(g, defs->s, defs->n); puts_(g, "</defs>"); }
    puts_(g, "</"); puts_(g, n->tag); puts_(g, ">");
}
static const char* svg_source(WL_PAGE* p, NODE* n)
{
    GROW g = {0, 0, 0}, d = {0, 0, 0}; const char* r;
    svg_put(p, n, n, &g, &d, 0);
    r = g.s ? pstr(&p->lay, g.s, g.n) : "";
    if (g.s) free(g.s);
    if (d.s) free(d.s);
    return r;
}
static NODE* clone(WL_PAGE* p, NODE* n, int deep)
{
    NODE* c = node_new(p, 0, n->tag);
    if (!c) return 0;
    c->text = tag_is(n, "svg") ? 0 : n->text; c->id = n->id; c->cls = n->cls; c->ncls = n->ncls;
    ATTR** to = &c->attr;
    for (ATTR* a = n->attr; a; a = a->next) { ATTR* b = (ATTR*)pmem(p, sizeof(ATTR)); if (!b) break; b->name = a->name; b->val = a->val; *to = b; to = &b->next; }
    for (NODE* q = deep ? dom_first(n) : 0; q; q = dom_next(q))
    {
        NODE* k = clone(p, q, 1);
        if (!k) break;
        k->parent = c; k->prev = c->last;
        if (c->last) c->last->next = k; else c->first = k;
        c->last = k;
    }
    return c;
}

/* ---- queries */
static COMP* query_parse(WL_PAGE* p, const char* sel)
{
    CHUNK* keep = p->sheetMem; COMP* list = 0; const char* e = sel + slen(sel);
    if (p->qmem && p->qmem->next) chunk_free(&p->qmem);
    if (p->qmem) p->qmem->used = 0;
    p->sheetMem = p->qmem; p->badSel = 0;
    while (sel < e)
    {
        const char *c = css_until(sel, e, ","), *a = css_skip(sel, c), *b = c; int spec; u8 ps;
        while (b > a && is_sp((u8)b[-1])) --b;
        COMP* one = b > a ? parse_selector(p, a, b, &spec, &ps, 0) : 0;
        if (!one) p->badSel = 1;
        if (one && !ps) { one->alt = list; list = one; }
        sel = c + 1;
    }
    p->qmem = p->sheetMem; p->sheetMem = keep;
    return list;
}
static int query_ok(WL_PAGE* p, NODE* n, COMP* list) { for (; list; list = list->alt) if (match(p, n, list)) return 1; return 0; }
static void query(WL_PAGE* p, NODE* n, COMP* list, int all, GROW* g, int* found)
{
    for (NODE* q = dom_first(n); q && (all || !*found); q = dom_next(q))
    {
        if (!q->tag || q->tag[0] == '#') continue;
        if (query_ok(p, q, list)) { char b[16]; *found = handle(p, q); if (all) { snprintf(b, sizeof(b), g->n ? ",%d" : "%d", *found); puts_(g, b); } else return; }
        query(p, q, list, all, g, found);
    }
}
static NODE* by_name(NODE* n, const char* id)
{
    if (n->id == id) return n;
    for (NODE* q = n->first; q; q = q->next) if (q->tag) { NODE* r = by_name(q, id); if (r) return r; }
    return 0;
}

static void box_of(NODE* n, int* x, int* y, int* w, int* h)
{
    *x = n->ax; *y = n->ay; *w = n->w; *h = n->h;
    if (n->tag && (disp_of(n) != D_INLINE || is_replaced(n))) return;
    NODE* b = n->parent; int l = 0x7FFFFFF, t = l, r = -l, u = -l;
    while (b && disp_of(b) == D_INLINE && !b->hasBlock) b = b->parent;
    for (FRAG* f = b ? b->frag : 0; f; f = f->next)
        if (in_node(f->node, n)) { int fx = b->ax + f->x, fy = b->ay - b->scy + f->y; l = mini(l, fx); t = mini(t, fy); r = maxi(r, fx + f->w); u = maxi(u, fy + f->h); }
    if (n->tag && n->st && r >= l) { l -= n->bd[3] + n->pd[3]; r += n->bd[1] + n->pd[1]; t -= n->bd[0] + n->pd[0]; u += n->bd[2] + n->pd[2]; }
    if (r >= l) { *x = l; *y = t; *w = r - l; *h = u - t; } else *w = *h = 0;
}
static void put_color(GROW* g, u32 c)
{
    char b[48]; int a = (int)((float)(c >> 24) * 1000 / 255 + 0.5f), n = 3;
    if (c >> 24 == 255) snprintf(b, sizeof(b), "rgb(%u, %u, %u)", c >> 16 & 255, c >> 8 & 255, c & 255);
    else
    {
        int two = (a + 5) / 10;     /* two digits if they give the same byte again */
        if ((int)((float)two * 2.55f + 0.5f) == (int)(c >> 24)) { a = two; n = 2; }
        while (n > 1 && a % 10 == 0) { a /= 10; --n; }
        if (!a) snprintf(b, sizeof(b), "rgba(%u, %u, %u, 0)", c >> 16 & 255, c >> 8 & 255, c & 255);
        else snprintf(b, sizeof(b), n == 1 ? "rgba(%u, %u, %u, 0.%d)" : n == 2 ? "rgba(%u, %u, %u, 0.%02d)" : "rgba(%u, %u, %u, 0.%03d)", c >> 16 & 255, c >> 8 & 255, c & 255, a);
    }
    puts_(g, b);
}
/* What the style sheets say about a property that the engine has no value of its own for */
static void declared(WL_PAGE* p, NODE* n, const char* k, GROW* g, int depth, int ps)
{
    static const char first[] = "cursor:auto;pointer-events:auto;user-select:auto;text-overflow:clip;justify-content:normal;align-items:normal;align-self:auto;align-content:normal;flex-grow:0;flex-shrink:1;flex-basis:auto;order:0;"
        "object-fit:fill;vertical-align:baseline;letter-spacing:normal;word-spacing:0px;box-shadow:none;text-shadow:none;filter:none;backdrop-filter:none;clip-path:none;background-image:none;background-repeat:repeat;background-size:auto;background-position:0% 0%;"
        "animation-name:none;animation-duration:0s;animation-delay:0s;transition-timing-function:ease;will-change:auto;scroll-behavior:auto;touch-action:auto;top:auto;left:auto;right:auto;bottom:auto;min-width:auto;min-height:auto;max-width:none;max-height:none;"
        "row-gap:normal;column-gap:normal;grid-template-columns:none;grid-template-rows:none;content:normal;resize:none;direction:ltr;clear:none;word-break:normal;overflow-wrap:normal;border-collapse:separate;border-spacing:0px 0px;translate:none;rotate:none;scale:none;"
        "border-top-left-radius:0px;border-top-right-radius:0px;border-bottom-right-radius:0px;border-bottom-left-radius:0px;border-radius:0px;outline-style:none;outline-width:0px;text-decoration-line:none;writing-mode:horizontal-tb;isolation:auto;mix-blend-mode:normal;"
        "text-indent:0px;tab-size:8;aspect-ratio:auto;contain:none;container-type:normal;appearance:none;fill:rgb(0, 0, 0);stroke:none;stroke-width:1px;caret-color:auto;color-scheme:normal;overscroll-behavior:auto;font-stretch:100%;font-variant:normal;";
    RULE* m[MAXMATCH]; const char *best = 0, *inl = ps ? 0 : attr_of(n, "style"); int imp = 0, c = collect(p, n, m, MAXMATCH, ps), id = PR_OTHER, kn = slen(k); CX cx; STYLE t;
    for (unsigned i = 0; i < sizeof(g_props) / sizeof(g_props[0]); ++i) if (ieq(k, g_props[i].n)) { id = g_props[i].id; break; }
    for (int i = 0; i <= c; ++i)
        for (DECL* d = i < c ? m[i]->decl : inl ? parse_decls(p, &p->lay, inl, inl + slen(inl)) : 0; d; d = d->next)
            if (d->prop == id && (id != PR_OTHER || (d->name && ieq(d->name, k))) && d->imp >= imp) { best = d->val; imp = d->imp; }
    if (best && n->st) { t = *n->st; cx.p = p; cx.s = &t; cx.up = 0; cx.anim = 0; best = var_expand(&cx, best, 0); }
    if ((!best || starts(best, "inherit")) && depth < 200 && in_list(k, "cursor pointer-events user-select letter-spacing word-spacing text-shadow direction word-break overflow-wrap text-indent fill stroke stroke-width color-scheme quotes"))
    {
        NODE* q = dom_parent(n);
        if (q && q->st) { declared(p, q, k, g, depth + 1, 0); return; }
    }
    if (best && !in_list(best, "inherit initial unset revert"))
    {
        u32 col;
        if ((find_i(k, "color") || ieq(k, "fill") || ieq(k, "stroke")) && n->st && color_of(&cx, best, &col)) put_color(g, col); else puts_(g, best);
        return;
    }
    for (const char* q = first; *q; )
    {
        const char *v = q, *e;
        while (*v != ':') ++v;
        for (e = v + 1; *e != ';'; ) ++e;
        if (ieqn(q, (int)(v - q), k) && kn == v - q) { put(g, v + 1, (int)(e - v - 1)); return; }
        q = e + 1;
    }
    puts_(g, "");
}
static void computed(WL_PAGE* p, NODE* n, const char* k, GROW* g)
{
    static const char* const disp[] = {"none", "inline", "block", "inline-block", "flex", "inline-flex", "grid", "table", "table-row-group", "table-row", "table-cell", "contents", "list-item"};
    static const char* const pos[] = {"static", "relative", "absolute", "fixed"};
    char b[64]; const STYLE* s = n->st; u32 c = 0; int px = -1, has = 0;
    NODE* q = n;
    while (q && q->st && q->st->disp != D_NONE) q = q->parent;
    b[0] = 0;
    if (q || !s)        /* not shown: what the style sheets say about the element itself */
    {
        int at = g->n;
        if (s && s->disp == D_NONE && ieq(k, "display")) { puts_(g, "none"); return; }
        if (!attached(p, n) || !in_list(k, "display position visibility opacity float")) { puts_(g, ""); return; }
        declared(p, n, k, g, 0, 0);
        if (g->n == at) puts_(g, ieq(k, "display") ? "inline" : ieq(k, "position") ? "static" : ieq(k, "visibility") ? "visible" : ieq(k, "opacity") ? "1" : "none");
        return;
    }
    if (k[0] == '-' && k[1] == '-')
    {
        const char* id = nm(p, k); const char* v = 0; CX cx; STYLE t = *s;
        cx.p = p; cx.s = &t; cx.up = 0; cx.anim = 0;
        for (VAR* q2 = s->vars; q2 && !v; q2 = q2->next) if (q2->name == id) v = q2->val;
        if (v) v = var_expand(&cx, v, 0);
        puts_(g, v ? v : "");
        return;
    }
    if (ieq(k, "display")) snprintf(b, sizeof(b), "%s", disp[s->disp]);
    else if (ieq(k, "position")) snprintf(b, sizeof(b), "%s", s->sticky ? "sticky" : pos[s->pos]);
    else if (ieq(k, "visibility")) snprintf(b, sizeof(b), "%s", s->hidden ? "hidden" : "visible");
    else if (ieq(k, "opacity")) { int o = (int)(s->opac * 100 + 0.5f); snprintf(b, sizeof(b), o % 100 == 0 ? "%d" : o % 10 == 0 ? "%d.%d" : "%d.%02d", o / 100, o % 10 == 0 ? o % 100 / 10 : o % 100); }
    else if (ieq(k, "font-weight")) snprintf(b, sizeof(b), "%d", s->wght);
    else if (ieq(k, "overflow") || ieq(k, "overflow-y")) snprintf(b, sizeof(b), "%s", s->ovf == 2 ? "auto" : s->ovf ? "hidden" : "visible");
    else if (ieq(k, "z-index")) { if (s->zset) snprintf(b, sizeof(b), "%d", s->z); else puts_(g, "auto"); }
    else if (ieq(k, "color") || ieq(k, "background-color"))
    {
        c = k[0] == 'c' || k[0] == 'C' ? s->color : s->bg;
        put_color(g, c);
        return;
    }
    else if (ieq(k, "transition-duration") || ieq(k, "transition-delay")) { float v = k[12] == 'u' ? s->trd : s->trw; snprintf(b, sizeof(b), "%d.%03ds", (int)v, (int)(v * 1000 + 0.5f) % 1000); }
    else if (ieq(k, "transition-property")) snprintf(b, sizeof(b), "%s", s->trm == 1 ? "opacity" : s->trm == 2 ? "transform" : s->trm == 4 ? "color" : s->trm == 8 ? "background-color" : "all");
    else if (ieq(k, "transform")) 
    {
        char o[120]; int any = (s->tx.set && (s->tx.v != 0 || s->tx.p != 0)) || (s->ty.set && (s->ty.v != 0 || s->ty.p != 0));
        snprintf(o, sizeof(o), "translate(%dpx,%dpx) ", (int)(s->tx.v + s->tx.p * (float)n->w / 100), (int)(s->ty.v + s->ty.p * (float)n->h / 100));
        puts_(g, any ? o : ""); puts_(g, s->xform ? s->xform : any ? "" : "none");
        return;
    }
    else if (ieq(k, "font-size") || ieq(k, "line-height"))
    {
        float v = s->fs / p->zoom; int i, f; char* z;
        if (k[0] == 'l' || k[0] == 'L') { if (s->lh == LH_NORMAL) { puts_(g, "normal"); return; } v = s->lh < 0 ? -s->lh * v : s->lh / p->zoom; }
        i = (int)v; f = (int)((v - (float)i) * 1000 + 0.5f);
        if (f > 999) { ++i; f = 0; }
        snprintf(b, sizeof(b), "%d.%03d", i, f);
        for (z = b + slen(b) - 1; *z == '0'; --z) *z = 0;
        if (*z == '.') *z = 0;
        puts_(g, b); puts_(g, "px");
        return;
    }
    else if (ieq(k, "box-sizing")) snprintf(b, sizeof(b), "%s", s->bbox ? "border-box" : "content-box");
    else if (ieq(k, "text-align")) snprintf(b, sizeof(b), "%s", s->align == 1 ? "center" : s->align == 2 ? "right" : s->align == 3 ? "justify" : "start");
    else if (ieq(k, "font-style")) snprintf(b, sizeof(b), "%s", s->italic ? "italic" : "normal");
    else if (ieq(k, "font-family")) { puts_(g, s->ff ? s->ff : "\"Times New Roman\""); return; }
    else if (ieq(k, "text-transform")) snprintf(b, sizeof(b), "%s", s->transform == 1 ? "uppercase" : s->transform == 2 ? "lowercase" : s->transform == 3 ? "capitalize" : "none");
    else if (ieq(k, "white-space")) snprintf(b, sizeof(b), "%s", s->ws == WS_NOWRAP ? "nowrap" : s->ws == WS_PRE ? "pre" : s->ws == WS_PREWRAP ? "pre-wrap" : s->ws == WS_PRELINE ? "pre-line" : "normal");
    else if (ieq(k, "float")) snprintf(b, sizeof(b), "%s", s->flt == 1 ? "left" : s->flt == 2 ? "right" : "none");
    else if (ieq(k, "flex-direction")) snprintf(b, sizeof(b), "%s%s", s->col ? "column" : "row", s->rev ? "-reverse" : "");
    else if (ieq(k, "flex-wrap")) snprintf(b, sizeof(b), "%s", s->wrap ? "wrap" : "nowrap");
    else if (ieq(k, "list-style-type")) snprintf(b, sizeof(b), "%s", s->lstyle == 2 ? "decimal" : s->lstyle ? "disc" : "none");
    else if (ieq(k, "outline-color")) { put_color(g, s->ocol ? s->ocol : s->color); return; }
    else if (ieq(k, "grid-template-columns") && s->disp == D_GRID && s->gcols)
    {
        int last = -0x7FFFFFF, row = 0, any = 0;        /* the boxes of the first line tell the widths */
        for (NODE* q2 = n->first; q2; q2 = q2->next)
        {
            if (!q2->st || q2->st->disp == D_NONE || q2->st->pos >= P_ABS) continue;
            if (any && (q2->ax <= last)) break;
            row = q2->w + q2->mg[1] + q2->mg[3]; last = q2->ax; any = 1;
            snprintf(b, sizeof(b), "%s%dpx", g->n ? " " : "", (int)((float)row / p->zoom + 0.5f)); puts_(g, b);
        }
        if (!any) puts_(g, s->gcols);
        return;
    }
    else if (ieq(k, "width")) px = n->w - (s->bbox ? 0 : edge_w(n));
    else if (ieq(k, "height")) px = n->h - (s->bbox ? 0 : edge_h(n));
    else
    {
        static const char* const side[] = {"top", "right", "bottom", "left"};
        for (int i = 0; i < 4; ++i)
        {
            snprintf(b, sizeof(b), "border-%s-color", side[i]); if (ieq(k, b)) { put_color(g, s->bs[i] == 1 ? s->color : s->bc[i]); return; }
            snprintf(b, sizeof(b), "border-%s-style", side[i]); if (ieq(k, b)) { static const char* const bs[] = {"hidden", "none", "solid", "dashed", "dotted", "double"}; puts_(g, s->bs[i] < 6 ? bs[s->bs[i]] : "solid"); return; }
            snprintf(b, sizeof(b), "margin-%s", side[i]); if (ieq(k, b)) { px = n->mg[i]; has = 1; }
            snprintf(b, sizeof(b), "padding-%s", side[i]); if (ieq(k, b)) px = n->pd[i];
            snprintf(b, sizeof(b), "border-%s-width", side[i]); if (ieq(k, b)) px = n->bd[i];
        }
        b[0] = 0;
    }
    if (px >= 0 || has) snprintf(b, sizeof(b), "%dpx", (int)((float)px / p->zoom + (px < 0 ? -0.5f : 0.5f)));
    if (!b[0]) { declared(p, n, k, g, 0, 0); return; }
    puts_(g, b);
}

static void from_local(const char* s, GROW* g) { while (*s) { int c; char b[5]; s += local_next(s, &c); put(g, b, utf8_put(c, b)); } }

/* One entry for all operations. n and m are handles or numbers. Text results go to *out (malloc'd). */
/* The picture of an <img>, also of one that is not in the page (new Image()) */
static IMG* dom_image(WL_PAGE* p, NODE* n)
{
    const char* u = tag_is(n, "img") || (n->ctl && attr_of(n, "src")) ? best_src(p, n) : tag_is(n, "video") ? attr_of(n, "poster") : 0; int i = u && *u ? img_slot(p, u) : 0;
    if (tag_is(n, "svg") && n->svg) i = n->svg;
    return i ? &p->img[i - 1] : 0;
}
const unsigned* wl_picture(WL_PAGE* p, int hn, int* w, int* h)
{
    NODE* n = node_of(p, hn); IMG* im = n && n->tag ? dom_image(p, n) : 0;
    if (!im || !im->px) return 0;
    if (!im->alpha) { for (int i = 0; i < im->w * im->h; ++i) ((u32*)im->px)[i] |= 0xFF000000; }
    *w = im->w; *h = im->h;
    return (const unsigned*)im->px;
}
/* Position in the text of a control, in letters; the value is kept in the local encoding */
static int ctl_letters(const CTL* c, int at) { int k = 0; for (int i = 0; i < at && c->val[i]; ++k) i += (u8)c->val[i] >= 0x81 && c->val[i + 1] ? 2 : 1; return k; }
static int ctl_place(const CTL* c, int k) { int i = 0; for (; k > 0 && c->val[i]; --k) i += (u8)c->val[i] >= 0x81 && c->val[i + 1] ? 2 : 1; return i; }
int wl_dom(WL_PAGE* p, int op, int hn, int m, const char* a, const char* b, char** out)
{
    GROW g = {0, 0, 0}; NODE* n = node_of(p, hn); int r = 0; char num[160];
    if (!p) return 0;
    if (!a) a = "";
    switch (op)
    {
        case 1: return handle(p, p->root);
        case 2: return handle(p, p->body);
        case 3: return handle(p, dom_first(p->root));
        case 4: return handle(p, node_new(p, 0, name_of(p, a, slen(a), m != 1)));        /* m: names of XML keep their capitals */
        case 5: { NODE* t = node_new(p, 0, 0); if (t) t->text = pstr(&p->mem, a, slen(a)); return handle(p, t); }
        case 34: return handle(p, by_name(p->root, nm(p, a)));
        case 39: r = p->wantSubmit; p->wantSubmit = 0; return r;
    }
    if (!n) return 0;
    CTL* c = n->ctl ? &p->ctl[n->ctl - 1] : 0;
    switch (op)
    {
        case 6: { NODE *k = node_of(p, m), *bf = b ? node_of(p, (int)css_num(&b)) : 0; if (k) { changed(p, 1); insert_node(p, n, k, bf); } return k != 0; }
        case 7: if (n != p->root && n != p->body) { changed(p, 1); detach(p, n); } return 1;
        case 8: return handle(p, dom_parent(n));
        case 9: return handle(p, dom_first(n));
        case 10: return handle(p, dom_last(n));
        case 11: return handle(p, dom_next(n));
        case 12: return handle(p, dom_prev(n));
        case 13: return !n->tag ? 3 : tag_is(n, "#comment") ? 8 : tag_is(n, "#fragment") ? 11 : 1;
        case 14: puts_(&g, n->tag ? n->tag : "#text"); break;
        case 15: { const char* v = attr_of(n, a); if (!v) return 0; puts_(&g, v); break; }
        case 16: set_attr(p, n, a, b ? b : "", m == 1); return 1;
        case 17: set_attr(p, n, a, 0, m == 1); return 1;
        case 18: puts_(&g, ""); for (ATTR* k = n->attr; k; k = k->next) { puts_(&g, k->name); if (k->next) puts_(&g, "\n"); } break;
        case 19: puts_(&g, ""); html_of(n, &g, m); break;
        case 20:
            if (!n->tag) return 0;
            changed(p, 1);
            if (in_list(n->tag, "script style template noscript")) { clear_node(p, n); n->text = pstr(&p->mem, a, slen(a)); if (tag_is(n, "style")) p->dirty = 2; return 1; }
            clear_node(p, n);
            if (in_list(n->tag, "title textarea")) { NODE* t = *a ? node_new(p, n, 0) : 0; if (t) t->text = decode_text(p, a, slen(a), 0); }    /* text only, no elements */
            else parse_html(p, a, slen(a), n);
            for (NODE* q = n->first; q; q = q->next) if (q->tag) scan(p, q, form_of(n));
            if (n->ctl && tag_is(n, "select")) c->set = 0;
            inside_changed(p, n, 0, 0);
            return 1;
        case 21: puts_(&g, ""); text_of(n, &g); break;
        case 22:
            changed(p, 1);
            if (!n->tag || in_list(n->tag, "script style noscript #comment"))
            {
                if (n == p->selA || n == p->selB) { p->selA = p->selB = 0; mark_selection(p); }
                clear_node(p, n);
                n->text = pstr(&p->mem, a, slen(a)); n->sa = n->sb = 0;
                if (tag_is(n->tag ? n : n->parent ? n->parent : n, "style")) p->dirty = 2;
                inside_changed(p, n->parent, 0, 0);
                return 1;
            }
            clear_node(p, n);
            if (*a) { NODE* t = node_new(p, n, 0); if (t) t->text = pstr(&p->mem, a, slen(a)); }
            inside_changed(p, n, 0, 0);
            return 1;
        case 23: case 24: case 25: if (blank_text(a)) return -1;
            if (op == 25) goto matches;
            { COMP* q = query_parse(p, a); if (op == 24) puts_(&g, ""); if (p->badSel) { if (g.s) free(g.s); return -1; } p->scope = n; if (q) query(p, n, q, op == 24, &g, &r); p->scope = 0; if (op == 23) return r; break; }
        matches: { if (!n->ctl && in_list(n->tag, "input select textarea button")) scan(p, n, 0); COMP* q = query_parse(p, a); if (p->badSel) return -1; p->scope = n; r = q && n->tag ? query_ok(p, n, q) : 0; p->scope = 0; return r; }
        case 55: { CHUNK* keep = p->sheetMem; query_parse(p, "a"); p->sheetMem = p->qmem; r = b ? css_known(a, a + slen(a)) : css_supports(p, a, a + slen(a), 0); p->qmem = p->sheetMem; p->sheetMem = keep; return r; }
        case 58: return media_ok(p, a, a + slen(a));
        case 56: p->target = *a ? nm(p, a) : 0; changed(p, 1); return 1;
        case 57: { u32 col; CX cx; STYLE st; memset(&st, 0, sizeof(st)); cx.p = p; cx.s = &st; cx.up = 0; cx.anim = 0; st.color = 0xFF000000; if (!*a || !color_of(&cx, a, &col)) return 0; put_color(&g, col); break; }
        case 26:
            puts_(&g, "");
            if (!c && tag_is(n, "select")) { scan(p, n, 0); c = n->ctl ? &p->ctl[n->ctl - 1] : 0; }
            if (tag_is(n, "textarea") && !(c && ctl_own(c))) text_of(n, &g);
            else if (!c || (c->kind >= C_CHECK && c->kind <= C_RESET && c->kind != C_SELECT)) { const char* v = attr_of(n, "value"); if (v) puts_(&g, v); else if (tag_is(n, "option")) text_of(n, &g); }
            else if (c->kind == C_SELECT)
            {
                NODE* o = option_at(n, c->sel); const char* v = o ? attr_of(o, "value") : 0;
                if (v) puts_(&g, v); else if (o) text_of(o, &g);
            }
            else if (ctl_raw(c)) puts_(&g, c->raw);
            else from_local(c->val, &g);
            break;
        case 27:
            if (!c && in_list(n->tag ? n->tag : "", "input textarea select")) { scan(p, n, 0); c = n->ctl ? &p->ctl[n->ctl - 1] : 0; }
            if (!c || (c->kind >= C_CHECK && c->kind <= C_RESET && c->kind != C_SELECT)) { set_attr(p, n, "value", a, 0); return 1; }
            if (c->kind == C_SELECT)
            {
                NODE* o; int an = slen(a);
                c->sel = -1; c->set = 1; changed(p, 1);
                for (int i = 0; (o = option_at(n, i)); ++i) { const char* v = attr_of(o, "value"); if (!v) v = option_text(o); if (slen(v) == an && !memcmp(v, a, (unsigned)an)) { c->sel = i; break; } }
            }
            else { ctl_store(c, a); c->set = 1; changed(p, c->kind == C_RANGE || c->kind == C_COLOR); }
            return 1;
        case 28: return c ? c->on : attr_of(n, "checked") != 0;
        case 29:
            if (!c && tag_is(n, "input")) { scan(p, n, 0); c = n->ctl ? &p->ctl[n->ctl - 1] : 0; }
            if (!c) return 0;
            if (m && c->kind == C_RADIO && c->name)
                for (int i = 0; i < p->nctl; ++i) if (p->ctl[i].kind == C_RADIO && p->ctl[i].form == c->form && p->ctl[i].name && ieq(p->ctl[i].name, c->name)) p->ctl[i].on = 0;
            c->on = m != 0; changed(p, 1);
            return 1;
        case 30: case 31:
            if (!c && tag_is(n, "select")) { scan(p, n, 0); c = n->ctl ? &p->ctl[n->ctl - 1] : 0; }
            if (op == 30) return c ? c->sel : -1;
            if (c) { c->sel = m >= 0 && option_at(n, m) ? m : -1; c->set = 1; changed(p, 1); }
            return 1;
        case 32: case 33: case 38:
            if (p->dirty && p->width > 0) wl_layout(p, p->width, p->viewH);
            if (op == 33 && m) { declared(p, n, a, &g, 0, m); break; }
            if (op == 33) { computed(p, n, a, &g); break; }
            if (op == 38) { if (m >= 0 && n->st) { n->scy = (int)((float)m * p->zoom); place_all(p); } return (int)((float)n->scy / p->zoom); }
            else
            {
                int x = 0, y = 0, w = 0, h = 0; NODE* q = n;
                while (q && (!q->tag || (q->st && q->st->disp != D_NONE))) q = q->parent;
                if (!q && attached(p, n)) box_of(n, &x, &y, &w, &h);
                int bx[4] = {0, 0, 0, 0};
                if (n->tag && w + h) memcpy(bx, n->bd, sizeof(bx));
                snprintf(num, sizeof(num), "%d %d %d %d %d %d %d %d %d %d", (int)((float)x / p->zoom), (int)((float)y / p->zoom), (int)((float)w / p->zoom + 0.5f), (int)((float)h / p->zoom + 0.5f),
                         (int)((float)(n->tag ? maxi(n->sch, h) : h) / p->zoom), n->tag && n->st && !q && is_fixed(n),
                         (int)((float)bx[0] / p->zoom + 0.5f), (int)((float)bx[1] / p->zoom + 0.5f), (int)((float)bx[2] / p->zoom + 0.5f), (int)((float)bx[3] / p->zoom + 0.5f));
                puts_(&g, num);
            }
            break;
        case 35: if (m) { if (c && !c->disabled) { set_focus(p, n->ctl - 1); c->caret = c->mark = slen(c->val); } } else if (c && p->focus == n->ctl - 1) set_focus(p, -1); return 1;
        case 36: return handle(p, clone(p, n, m));
        case 37: return attached(p, n);
        case 40: p->wantSubmit = hn; return 1;          /* a form, or the button that sends it */
        case 59: if (!c) return 0; c->set = 0; if (c->raw) { free(c->raw); c->raw = 0; } ctl_setup(c); changed(p, 1); return 1;
        case 42: for (; n; n = n->parent) if (tag_is(n, "button") || (n->ctl && !n->first)) return 1; return 0;
        case 43: { NODE* q = p->dirty ? 0 : node_at(p, (int)((float)m * p->zoom), (int)(css_num(&a) * p->zoom), b ? (int)(css_num(&b) * p->zoom) : 0); while (q && (q->synth || !q->tag)) q = q->parent; return q ? handle(p, q) : 0; }
        case 44: if (!c || c->kind == C_HIDDEN) return 0; if (b) { c->mark = ctl_place(c, m); c->caret = ctl_place(c, (int)css_num(&b)); changed(p, 0); return 1; }
            snprintf(num, sizeof(num), "%d %d", ctl_letters(c, mini(c->mark, c->caret)), ctl_letters(c, maxi(c->mark, c->caret))); puts_(&g, num); break;
        case 45: { IMG* im = dom_image(p, n); if (!im) return 0; snprintf(num, sizeof(num), "%d %d %d", im->state, im->state == 2 ? im->w : 0, im->state == 2 ? im->h : 0); puts_(&g, num); break; }
        case 46: return n->tr && n->tr->on;
        case 41: return p->focus >= 0 ? handle(p, p->ctl[p->focus].node) : 0;
    }
    if (out) *out = g.s; else if (g.s) free(g.s);
    return 1;
}

/* ---- for the browser window */
int wl_dirty(const WL_PAGE* p) { return p && p->dirty; }
int wl_node_at(WL_PAGE* p, int x, int y, int viewY) { NODE* n = p && !p->dirty ? node_at(p, x, y, viewY) : 0; while (n && n->synth) n = n->parent; return n ? handle(p, n) : 0; }
int wl_control_node(WL_PAGE* p, int control) { return p && control >= 0 && control < p->nctl && p->ctl[control].node ? handle(p, p->ctl[control].node) : 0; }
int wl_form_node(WL_PAGE* p, int control)
{
    NODE* n = p && control >= 0 && control < p->nctl ? p->ctl[control].node : 0;
    while (n && !tag_is(n, "form")) n = n->parent;
    return n ? handle(p, n) : 0;
}
int wl_edit_secret(const WL_PAGE* p) { return p && p->focus >= 0 && p->focus < p->nctl && p->ctl[p->focus].kind == C_PASS; }
int wl_default_button(WL_PAGE* p, int control)
{
    if (!p || control < 0 || control >= p->nctl || !p->ctl[control].form) return -1;
    for (int i = 0; i < p->nctl; ++i)
        if (p->ctl[i].kind == C_SUBMIT && p->ctl[i].form == p->ctl[control].form && attached(p, p->ctl[i].node)) return p->ctl[i].disabled ? -2 : i;
    return -1;
}
int wl_control_in(WL_PAGE* p, int form)         /* a control of a form, -1 if it has none */
{
    NODE* f = node_of(p, form);
    for (int i = 0; f && i < p->nctl; ++i) if (p->ctl[i].node && in_node(p->ctl[i].node, f) && attached(p, f)) return i;
    return -1;
}
/* What a click does to a node, after the scripts have seen it. (x, y): page position */
void wl_act(WL_PAGE* p, int hn, int x, int y, WL_HIT* hit)
{
    NODE* n = node_of(p, hn);
    memset(hit, 0, sizeof(*hit));
    if (!p) return;
    g_clickY = y;
    int f = p->focus, keep = 0;
    for (NODE* q = n; q; q = q->parent) if (q->ctl && q->ctl - 1 == f) keep = 1;
    if (!keep) set_focus(p, -1);
    if (n && attached(p, n)) act_on(p, n, x, hit);
}
int wl_list_open(const WL_PAGE* p) { return p && p->openSel >= 0; }
int wl_activate(WL_PAGE* p, WL_HIT* hit)        /* space or enter on the control with the focus */
{
    memset(hit, 0, sizeof(*hit));
    if (!p || p->focus < 0) return 0;
    act_on(p, p->ctl[p->focus].node, 0, hit);
    return 1;
}
void wl_list_step(WL_PAGE* p, int d)
{
    if (!p || p->focus < 0 || p->ctl[p->focus].kind != C_SELECT) return;
    CTL* c = &p->ctl[p->focus];
    if (c->sel + d >= 0 && option_at(c->node, c->sel + d)) { c->sel += d; c->set = 1; }
}

/* Scripts in document order. Returns the handle of number i, 0 at the end; src: its address, code: its text. */
static NODE* nth_script(NODE* n, int* i)
{
    if (tag_is(n, "script") && !(*i)--) return n;
    for (NODE* q = n->first; q; q = q->next) if (q->tag) { NODE* r = nth_script(q, i); if (r) return r; }
    return 0;
}
int wl_script(WL_PAGE* p, int i, const char** src, const char** type, const char** code)
{
    NODE* n = p ? nth_script(p->root, &i) : 0;
    if (!n) return 0;
    *src = attr_of(n, "src"); *type = attr_of(n, "type"); *code = n->text ? n->text : "";
    if (!*type) *type = "";
    if (attr_of(n, "nomodule")) *type = "nomodule";
    return handle(p, n);
}

/* Puts the picture of a canvas (0xAARRGGBB) into the page */
void wl_canvas(WL_PAGE* p, int hn, const unsigned* px, int w, int h)
{
    NODE* n = node_of(p, hn);
    if (!n || w <= 0 || h <= 0 || !tag_is(n, "canvas")) return;
    if (!n->svg)
    {
        if (p->nimg >= MAXIMG) return;
        memset(&p->img[p->nimg], 0, sizeof(IMG)); p->img[p->nimg].url = "";
        n->svg = n->img = ++p->nimg;
    }
    IMG* im = &p->img[n->svg - 1]; u32 bg = bg_behind(p, n->parent);
    if (!im->px || im->w != w || im->h != h)
    {
        if (im->px) free(im->px);
        im->px = (u8*)malloc((unsigned long long)w * (unsigned)h * 4); im->w = w; im->h = h; im->state = im->px ? 2 : 3;
        if (!im->px) return;
    }
    (void)bg; im->alpha = 1;
    memcpy(im->px, px, (unsigned)(w * h) * 4U);
}
