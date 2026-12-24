/* web_layout_css.h - part of web_layout.c: style sheets, selectors, values and the cascade */

enum {
    PR_NONE, PR_VAR, PR_DISPLAY, PR_POSITION, PR_FLOAT, PR_CLEAR, PR_WIDTH, PR_HEIGHT, PR_MINW, PR_MINH, PR_MAXW, PR_MAXH, PR_MARGIN, PR_MT, PR_MR, PR_MB, PR_ML,
    PR_PADDING, PR_PT, PR_PR, PR_PB, PR_PL, PR_BORDER, PR_BT, PR_BR, PR_BB, PR_BL, PR_BW, PR_BS, PR_BC, PR_BTW, PR_BRW, PR_BBW, PR_BLW, PR_BTC, PR_BRC, PR_BBC, PR_BLC,
    PR_BTS, PR_BRS, PR_BBS, PR_BLS, PR_BOXS, PR_COLOR, PR_BG, PR_BGC, PR_BGI, PR_BGS, PR_BGR, PR_BGP, PR_FONT, PR_FS, PR_FW, PR_FSTYLE, PR_FF, PR_LH, PR_TA, PR_TD, PR_TT, PR_WS, PR_OVF,
    PR_OPAC, PR_VIS, PR_Z, PR_TOP, PR_RIGHT, PR_BOTTOM, PR_LEFT, PR_INSET, PR_FLEX, PR_FDIR, PR_FWRAP, PR_FFLOW, PR_GROW, PR_SHRINK, PR_BASIS, PR_JC, PR_AI, PR_AS, PR_AC, PR_ORDER,
    PR_GAP, PR_CGAP, PR_RGAP, PR_GTC, PR_GTR, PR_GTA, PR_GC, PR_GR, PR_GA, PR_LST, PR_VA, PR_RAD, PR_FIT, PR_TO, PR_SHADOW, PR_TRANSFORM, PR_CONTENT, PR_RATIO, PR_LSP,
    PR_WB, PR_PI, PR_PLACEC, PR_MI, PR_MBL, PR_PIN, PR_PBL
};
static const struct { const char* n; int id; } g_props[] = {
    {"display", PR_DISPLAY}, {"position", PR_POSITION}, {"float", PR_FLOAT}, {"clear", PR_CLEAR}, {"width", PR_WIDTH}, {"height", PR_HEIGHT}, {"min-width", PR_MINW}, {"min-height", PR_MINH},
    {"max-width", PR_MAXW}, {"max-height", PR_MAXH}, {"margin", PR_MARGIN}, {"margin-top", PR_MT}, {"margin-right", PR_MR}, {"margin-bottom", PR_MB}, {"margin-left", PR_ML},
    {"margin-inline-start", PR_ML}, {"margin-inline-end", PR_MR}, {"margin-block-start", PR_MT}, {"margin-block-end", PR_MB}, {"margin-inline", PR_MI}, {"margin-block", PR_MBL},
    {"padding", PR_PADDING}, {"padding-top", PR_PT}, {"padding-right", PR_PR}, {"padding-bottom", PR_PB}, {"padding-left", PR_PL}, {"padding-inline", PR_PIN}, {"padding-block", PR_PBL},
    {"padding-inline-start", PR_PL}, {"padding-inline-end", PR_PR}, {"border", PR_BORDER}, {"border-top", PR_BT}, {"border-right", PR_BR}, {"border-bottom", PR_BB}, {"border-left", PR_BL},
    {"border-width", PR_BW}, {"border-style", PR_BS}, {"border-color", PR_BC}, {"border-top-width", PR_BTW}, {"border-right-width", PR_BRW}, {"border-bottom-width", PR_BBW}, {"border-left-width", PR_BLW},
    {"border-top-color", PR_BTC}, {"border-right-color", PR_BRC}, {"border-bottom-color", PR_BBC}, {"border-left-color", PR_BLC}, {"border-top-style", PR_BTS}, {"border-right-style", PR_BRS},
    {"border-bottom-style", PR_BBS}, {"border-left-style", PR_BLS}, {"box-sizing", PR_BOXS}, {"color", PR_COLOR}, {"background", PR_BG}, {"background-color", PR_BGC}, {"background-image", PR_BGI},
    {"background-size", PR_BGS}, {"background-repeat", PR_BGR}, {"background-position", PR_BGP}, {"font", PR_FONT}, {"font-size", PR_FS}, {"font-weight", PR_FW}, {"font-style", PR_FSTYLE},
    {"font-family", PR_FF}, {"line-height", PR_LH}, {"text-align", PR_TA}, {"text-decoration", PR_TD}, {"text-decoration-line", PR_TD}, {"text-transform", PR_TT}, {"white-space", PR_WS},
    {"overflow", PR_OVF}, {"overflow-x", PR_OVF}, {"overflow-y", PR_OVF}, {"opacity", PR_OPAC}, {"visibility", PR_VIS}, {"z-index", PR_Z}, {"top", PR_TOP}, {"right", PR_RIGHT}, {"bottom", PR_BOTTOM},
    {"left", PR_LEFT}, {"inset", PR_INSET}, {"flex", PR_FLEX}, {"flex-direction", PR_FDIR}, {"flex-wrap", PR_FWRAP}, {"flex-flow", PR_FFLOW}, {"flex-grow", PR_GROW}, {"flex-shrink", PR_SHRINK},
    {"flex-basis", PR_BASIS}, {"justify-content", PR_JC}, {"align-items", PR_AI}, {"align-self", PR_AS}, {"align-content", PR_AC}, {"order", PR_ORDER}, {"gap", PR_GAP}, {"grid-gap", PR_GAP},
    {"column-gap", PR_CGAP}, {"row-gap", PR_RGAP}, {"grid-template-columns", PR_GTC}, {"grid-template-rows", PR_GTR}, {"grid-template-areas", PR_GTA}, {"grid-column", PR_GC}, {"grid-row", PR_GR},
    {"grid-area", PR_GA}, {"list-style", PR_LST}, {"list-style-type", PR_LST}, {"vertical-align", PR_VA}, {"border-radius", PR_RAD}, {"object-fit", PR_FIT}, {"text-overflow", PR_TO},
    {"box-shadow", PR_SHADOW}, {"transform", PR_TRANSFORM}, {"content", PR_CONTENT}, {"aspect-ratio", PR_RATIO}, {"letter-spacing", PR_LSP}, {"word-break", PR_WB},
    {"overflow-wrap", PR_WB}, {"word-wrap", PR_WB}, {"place-items", PR_PI}, {"place-content", PR_PLACEC}
};

/* ============================================================ parsing */
static const char* css_skip(const char* s, const char* e)
{
    for (;;)
    {
        while (s < e && is_sp((u8)*s)) ++s;
        if (s + 1 >= e || s[0] != '/' || s[1] != '*') return s < e ? s : e;
        s += 2;
        while (s + 1 < e && !(s[0] == '*' && s[1] == '/')) ++s;
        s = s + 2 < e ? s + 2 : e;
    }
}
/* First of the stop characters outside brackets and quotes, or the end */
static const char* css_until(const char* s, const char* e, const char* stop)
{
    int d = 0;
    while (s < e)
    {
        char c = *s;
        if (c == '"' || c == '\'') { ++s; while (s < e && *s != c && *s != '\n') s += *s == '\\' ? 2 : 1; ++s; continue; }
        if (c == '/' && s + 1 < e && s[1] == '*') { s = css_skip(s, e); continue; }
        if (c == '\\') { s += 2; continue; }
        if (!d) for (const char* q = stop; *q; ++q) if (*q == c) return s;
        if (c == '(' || c == '[' || c == '{') ++d;
        else if ((c == ')' || c == ']' || c == '}') && d) --d;
        ++s;
    }
    return e;
}

static DECL* parse_decls(WL_PAGE* p, CHUNK** m, const char* s, const char* e)
{
    DECL *first = 0, *last = 0;
    while ((s = css_skip(s, e)) < e)
    {
        const char *semi = css_until(s, e, ";"), *c = s;
        while (c < semi && *c != ':') ++c;
        const char* ne = c;
        while (ne > s && is_sp((u8)ne[-1])) --ne;
        if (c < semi && ne > s)
        {
            int id = PR_NONE, imp = 0;
            if (ne - s > 2 && s[0] == '-' && s[1] == '-') id = PR_VAR;
            else for (unsigned i = 0; i < sizeof(g_props) / sizeof(g_props[0]); ++i)
                if (ieqn(s, (int)(ne - s), g_props[i].n)) { id = g_props[i].id; break; }
            const char *v = css_skip(c + 1, semi), *ve = semi;
            while (ve > v && is_sp((u8)ve[-1])) --ve;
            for (const char* q = ve; q > v && ve - q < 14; )
                if (*--q == '!') { imp = 1; ve = q; while (ve > v && is_sp((u8)ve[-1])) --ve; break; }
            if (id && (ve > v || id == PR_VAR) && ve - v < 60000)
            {
                DECL* d = (DECL*)chunk_alloc(m, sizeof(DECL));
                if (!d) return first;
                d->prop = id; d->imp = (u8)imp;
                d->val = pstr(m, v, (int)(ve - v));
                if (id == PR_VAR) d->name = name_of(p, s, (int)(ne - s), 0);
                if (last) last->next = d; else first = d;
                last = d;
            }
        }
        s = semi + 1;
    }
    return first;
}

static void nth_arg(const char* a, int n, int* A, int* B)
{
    while (n && is_sp((u8)*a)) { ++a; --n; }
    while (n && is_sp((u8)a[n - 1])) --n;
    if (ieqn(a, n, "odd")) { *A = 2; *B = 1; return; }
    if (ieqn(a, n, "even")) { *A = 2; *B = 0; return; }
    int sign = 1, v = 0, have = 0; *A = 0; *B = 0;
    for (int i = 0; i < n; ++i)
    {
        if (a[i] == '-') sign = -1;
        else if (a[i] == '+') sign = 1;
        else if (is_digit(a[i])) { if (v < 100000) v = v * 10 + a[i] - '0'; have = 1; }
        else if (low(a[i]) == 'n') { *A = have ? sign * v : sign; v = 0; have = 0; sign = 1; }
    }
    if (have) *B = sign * v;
}

static COMP* parse_selector(WL_PAGE* p, const char* s, const char* e, int* spec, u8* pseudo, int depth)
{
    COMP* cur = 0; char comb = 0;
    *spec = 0; *pseudo = 0;
    if (depth > 6) return 0;
    for (;;)
    {
        int sp = 0;
        while (s < e && is_sp((u8)*s)) { ++s; sp = 1; }
        if (s >= e) break;
        if (*s == '>' || *s == '+' || *s == '~') { if (!cur) return 0; comb = *s++; continue; }
        if (cur && !comb) { if (!sp) return 0; comb = ' '; }
        SIMPLE tmp[16]; int n = 0;
        while (s < e && !is_sp((u8)*s) && *s != '>' && *s != '+' && *s != '~')
        {
            if (n >= 16) return 0;
            SIMPLE* q = &tmp[n]; memset(q, 0, sizeof(*q));
            if (*s == '*') { ++s; continue; }
            if (*s == '#' || *s == '.' || is_name((u8)*s))
            {
                char k = *s, buf[128]; int bn = 0;
                if (k == '#' || k == '.') ++s;
                while (s < e && (is_name((u8)*s) || *s == '\\')) { if (*s == '\\' && s + 1 < e) ++s; if (bn < 127) buf[bn++] = *s; ++s; }
                if (!bn) return 0;
                q->kind = k == '#' ? S_ID : k == '.' ? S_CLASS : S_TAG;
                q->a = name_of(p, buf, bn, q->kind == S_TAG);
                *spec += k == '#' ? 10000 : k == '.' ? 100 : 1;
                ++n; continue;
            }
            if (*s == '[')
            {
                const char *end = css_until(s + 1, e, "]"), *a = css_skip(s + 1, end), *b = a;
                while (b < end && is_name((u8)*b)) ++b;
                q->kind = S_ATTR; q->a = name_of(p, a, (int)(b - a), 1);
                b = css_skip(b, end);
                if (b < end)
                {
                    q->op = (u8)*b;
                    if (*b != '=') ++b;
                    if (b < end && *b == '=') ++b;
                    b = css_skip(b, end);
                    char qt = b < end && (*b == '"' || *b == '\'') ? *b++ : 0;
                    const char* c = b;
                    while (c < end && (qt ? *c != qt : !is_sp((u8)*c))) ++c;
                    q->b = pstr(&p->sheetMem, b, (int)(c - b));
                }
                *spec += 100; ++n; s = end < e ? end + 1 : e;
                continue;
            }
            if (*s != ':') return 0;
            ++s;
            if (s < e && *s == ':') ++s;
            const char *a = s, *arg = 0, *argE = 0;
            while (s < e && is_name((u8)*s)) ++s;
            int an = (int)(s - a);
            if (s < e && *s == '(') { arg = s + 1; argE = css_until(arg, e, ")"); s = argE < e ? argE + 1 : e; }
            *spec += 100; ++n;
            #define PS(x) ieqn(a, an, x)
            if (PS("before")) { *pseudo = 1; --n; }
            else if (PS("after")) { *pseudo = 2; --n; }
            else if (PS("first-child")) q->kind = S_FIRST;
            else if (PS("last-child")) q->kind = S_LAST;
            else if (PS("only-child")) q->kind = S_ONLY;
            else if (PS("empty")) q->kind = S_EMPTY;
            else if (PS("checked")) q->kind = S_CHECKED;
            else if (PS("disabled")) q->kind = S_DISABLED;
            else if (PS("root")) q->kind = S_ROOT;
            else if (PS("link") || PS("any-link")) q->kind = S_LINK;
            else if (PS("enabled")) --n;
            else if (PS("first-of-type")) { q->kind = S_NTHTYPE; q->m = 1; }
            else if (PS("last-of-type")) q->kind = S_LASTTYPE;
            else if (arg && (PS("nth-child") || PS("nth-last-child") || PS("nth-of-type")))
            { q->kind = PS("nth-child") ? S_NTH : PS("nth-of-type") ? S_NTHTYPE : S_NTHLAST; nth_arg(arg, (int)(argE - arg), &q->n, &q->m); }
            else if (arg && (PS("not") || PS("is") || PS("where")))
            {
                int best = 0, ss; u8 px;
                q->kind = PS("not") ? S_NOT : S_IS;
                while (arg < argE)
                {
                    const char* c = css_until(arg, argE, ",");
                    COMP* one = parse_selector(p, arg, c, &ss, &px, depth + 1);
                    if (one) { one->alt = q->list; q->list = one; best = maxi(best, ss); }
                    arg = c + 1;
                }
                *spec += (PS("where") ? 0 : best) - 100;
            }
            else if (PS("hover")) q->kind = S_HOVER;
            else if (PS("focus") || PS("focus-visible")) { q->kind = S_FOCUS; p->hasFocus = 1; }
            else if (PS("focus-within")) { q->kind = S_FOCUSIN; p->hasFocus = 1; }
            else q->kind = S_NEVER;         /* :active, ::placeholder ... */
            #undef PS
        }
        COMP* c = (COMP*)chunk_alloc(&p->sheetMem, sizeof(COMP));
        if (!c) return 0;
        c->s = (SIMPLE*)chunk_alloc(&p->sheetMem, (unsigned)sizeof(SIMPLE) * (unsigned)(n + 1));
        if (!c->s) return 0;
        memcpy(c->s, tmp, sizeof(SIMPLE) * (unsigned)n);
        for (int i = 0; i < n && p->regHover; ++i) if (tmp[i].kind == S_HOVER && p->nhovc < MAXHOVER) { p->hovc[p->nhovc++] = c; break; }
        c->n = n; c->left = cur; c->comb = comb; comb = 0;
        cur = c;
    }
    return comb ? 0 : cur;
}

static float css_num(const char** s)
{
    const char* q = *s; float v = 0, f = 0.1f; int neg = 0;
    if (*q == '-' || *q == '+') neg = *q++ == '-';
    while (is_digit(*q)) { if (v < 1e9f) v = v * 10 + (float)(*q - '0'); ++q; }
    if (*q == '.' && is_digit(q[1])) { ++q; while (is_digit(*q)) { v += (float)(*q++ - '0') * f; f *= 0.1f; } }
    *s = q;
    return neg ? -v : v;
}
static int num_attr(const NODE* n, const char* a, int def) { const char* v = attr_of(n, a); return v && is_digit(*v) ? mini(100000, (int)css_num(&v)) : def; }
static int has_in(const char* s, const char* e, const char* what) { const char* f = find_i(s, what); return f && f < e; }

/* One condition in brackets */
static int media_cond(WL_PAGE* p, const char* a, const char* end)
{
    const char* v = a;
    while (v < end && *v != ':' && *v != '<' && *v != '>') ++v;
    int gt = v < end && *v == '>', lt = v < end && *v == '<';
    const char* w = v < end ? css_skip(v + 1 + ((gt || lt) && v[1] == '='), end) : end;
    float n = w < end ? css_num(&w) : 0;
    if (starts(w, "em") || starts(w, "rem")) n *= 16;
    float vw = (float)p->width / p->zoom, vh = (float)p->viewH / p->zoom;
    if (starts(a, "min-width")) return vw >= n;
    if (starts(a, "max-width")) return vw <= n;
    if (starts(a, "min-height")) return vh >= n;
    if (starts(a, "max-height")) return vh <= n;
    if (starts(a, "width")) return gt ? vw >= n : lt ? vw <= n : 1;
    if (starts(a, "prefers-color-scheme")) return p->dark == has_in(a, end, "dark");
    if (starts(a, "orientation")) return (vw >= vh) == has_in(a, end, "landscape");
    if (starts(a, "hover") || starts(a, "any-hover")) return !has_in(a, end, "none");
    if (starts(a, "pointer") || starts(a, "any-pointer")) return has_in(a, end, "fine");
    return 0;
}
static int media_ok(WL_PAGE* p, const char* s, const char* e)
{
    while (s < e)               /* alternatives, each a chain of conditions */
    {
        const char* c = css_until(s, e, ","); int ok = 1, neg = 0;
        for (const char* q = css_skip(s, c); q < c; q = css_skip(q, c))
        {
            const char* a = q;
            if (*q == '(') { q = css_until(q + 1, c, ")"); if (!media_cond(p, css_skip(a + 1, q), q)) ok = 0; if (q < c) ++q; continue; }
            while (q < c && !is_sp((u8)*q) && *q != '(') ++q;
            if (ieqn(a, (int)(q - a), "not")) neg = 1;
            else if (ieqn(a, (int)(q - a), "print") || ieqn(a, (int)(q - a), "speech")) ok = 0;
        }
        if (ok != neg) return 1;
        s = c + 1;
    }
    return 0;
}

static void parse_sheet(WL_PAGE* p, const char* s, const char* e, int origin, int depth)
{
    while ((s = css_skip(s, e)) < e)
    {
        if (*s == '}' || *s == ';') { ++s; continue; }
        if (starts(s, "<!--")) { s += 4; continue; }
        if (starts(s, "-->")) { s += 3; continue; }
        const char* open = css_until(s, e, "{;");
        if (open >= e || *open == ';') { s = open + 1; continue; }
        const char* end = css_until(open + 1, e, "}");
        if (*s == '@')
        {
            int use = 0;
            if (starts(s, "@media")) { const char* q = css_skip(s + 6, open); use = q == open || media_ok(p, q, open); }
            else if (starts(s, "@supports")) use = !has_in(s, open, "not");
            else if (starts(s, "@layer")) use = 1;
            if (use && depth < 8) parse_sheet(p, open + 1, end, origin, depth + 1);
            s = end + 1;
            continue;
        }
        DECL* d = parse_decls(p, &p->sheetMem, open + 1, end);
        while (d && s < open)
        {
            const char *c = css_until(s, open, ","), *a = css_skip(s, c), *b = c;
            while (b > a && is_sp((u8)b[-1])) --b;
            int spec; u8 pse;
            COMP* sel = b > a ? parse_selector(p, a, b, &spec, &pse, 0) : 0;
            if (sel)
            {
                RULE* r = (RULE*)chunk_alloc(&p->sheetMem, sizeof(RULE));
                if (!r) return;
                r->sel = sel; r->decl = d; r->spec = spec + origin; r->order = p->nrule++; r->pseudo = pse;
                const char* key = 0; int rank = 0;      /* filed under its id, class or tag */
                for (int i = 0; i < sel->n; ++i)
                {
                    int k = sel->s[i].kind == S_ID ? 3 : sel->s[i].kind == S_CLASS ? 2 : sel->s[i].kind == S_TAG ? 1 : 0;
                    if (k > rank) { rank = k; key = sel->s[i].a; }
                }
                RULE** at = key ? &p->bucket[hash_ptr(key)] : &p->any;
                r->next = *at; *at = r;
            }
            s = c + 1;
        }
        s = end + 1;
    }
}

/* ============================================================ matching */
static int nth_ok(int i, int A, int B) { i -= B; return A ? i / A >= 0 && i % A == 0 : i == 0; }
static NODE* prev_el(const NODE* n) { NODE* q = n->prev; while (q && (!q->tag || q->synth || q->tag[0] == '#')) q = q->prev; return q; }
static NODE* next_el(const NODE* n) { NODE* q = n->next; while (q && (!q->tag || q->synth || q->tag[0] == '#')) q = q->next; return q; }

static int attr_ok(const NODE* n, const SIMPLE* s)
{
    const char* v = 0;
    for (ATTR* a = n->attr; a && !v; a = a->next) if (a->name == s->a) v = a->val;
    if (!v || !s->b) return v != 0;
    int vn = slen(v), bn = slen(s->b);
    if (s->op == '=') return vn == bn && !memcmp(v, s->b, (unsigned)bn);
    if (!bn) return 0;
    if (s->op == '^') return vn >= bn && !memcmp(v, s->b, (unsigned)bn);
    if (s->op == '$') return vn >= bn && !memcmp(v + vn - bn, s->b, (unsigned)bn);
    for (int j = 0; j + bn <= vn; ++j)
        if (!memcmp(v + j, s->b, (unsigned)bn))
        {
            char z = v[j + bn];
            if (s->op == '*' || (s->op == '|' && !j && (!z || z == '-')) || (s->op == '~' && (!j || is_sp((u8)v[j - 1])) && (!z || is_sp((u8)z)))) return 1;
        }
    return 0;
}
static int match(WL_PAGE* p, const NODE* n, const COMP* c);
static int in_node(const NODE* n, const NODE* top) { while (n && n != top) n = n->parent; return n != 0; }
/* The part of a selector that is about the element itself */
static int match_self(WL_PAGE* p, const NODE* n, const COMP* c)
{
    for (int i = 0; i < c->n; ++i)
    {
        const SIMPLE* s = &c->s[i]; const NODE* q = n; int ok = 0, k = 1;
        switch (s->kind)
        {
            case S_TAG: ok = n->tag == s->a; break;
            case S_ID: ok = n->id == s->a; break;
            case S_CLASS: for (int j = 0; j < n->ncls && !ok; ++j) ok = n->cls[j] == s->a; break;
            case S_ATTR: ok = attr_ok(n, s); break;
            case S_FIRST: ok = !prev_el(n); break;
            case S_LAST: ok = !next_el(n); break;
            case S_ONLY: ok = !prev_el(n) && !next_el(n); break;
            case S_NTH: while ((q = prev_el(q))) ++k; ok = nth_ok(k, s->n, s->m); break;
            case S_NTHLAST: while ((q = next_el(q))) ++k; ok = nth_ok(k, s->n, s->m); break;
            case S_NTHTYPE: while ((q = prev_el(q))) k += q->tag == n->tag; ok = nth_ok(k, s->n, s->m); break;
            case S_LASTTYPE: ok = 1; while ((q = next_el(q))) if (q->tag == n->tag) ok = 0; break;
            case S_EMPTY: ok = !n->first; break;
            case S_CHECKED: ok = n->ctl ? p->ctl[n->ctl - 1].on : attr_of(n, "selected") != 0; break;
            case S_DISABLED: ok = attr_of(n, "disabled") != 0; break;
            case S_ROOT: ok = n == p->root; break;
            case S_HOVER: ok = n->hov; break;
            case S_FOCUS: ok = n->ctl && p->focus == n->ctl - 1; break;
            case S_FOCUSIN: ok = p->focus >= 0 && in_node(p->ctl[p->focus].node, n); break;
            case S_LINK: ok = tag_is(n, "a") && attr_of(n, "href"); break;
            case S_NOT: case S_IS:
                for (const COMP* a = s->list; a && !ok; a = a->alt) ok = match(p, n, a);
                if (s->kind == S_NOT) ok = !ok;
                break;
        }
        if (!ok) return 0;
    }
    return 1;
}
static int match(WL_PAGE* p, const NODE* n, const COMP* c)
{
    if (!match_self(p, n, c)) return 0;
    if (!c->left) return 1;
    const NODE* q = n;
    switch (c->comb)
    {
        case '>': return n->parent && match(p, n->parent, c->left);
        case '+': q = prev_el(n); return q && match(p, q, c->left);
        case '~': while ((q = prev_el(q))) if (match(p, q, c->left)) return 1; return 0;
        default:  while ((q = q->parent)) if (match(p, q, c->left)) return 1; return 0;
    }
}

/* ============================================================ values */
typedef struct { WL_PAGE* p; STYLE* s; const STYLE* up; } CX;

static LEN len_px(float v) { LEN l = {1, v, 0}; return l; }
static LEN len_auto(void) { LEN l = {0, 0, 0}; return l; }
static int len_calc(CX* c, const char** ps, LEN* out, int depth);

static int len_atom(CX* c, const char** ps, LEN* out, int depth)
{
    static const struct { const char* n; int kind; float k; } unit[] = {
        {"px", 0, 1}, {"rem", 1, 1}, {"em", 2, 1}, {"ex", 2, 0.5f}, {"ch", 2, 0.5f}, {"vw", 3, 0.01f}, {"dvw", 3, 0.01f}, {"vh", 4, 0.01f}, {"dvh", 4, 0.01f}, {"svh", 4, 0.01f}, {"lvh", 4, 0.01f},
        {"vmin", 5, 0.01f}, {"vmax", 6, 0.01f}, {"pt", 0, 1.3333f}, {"cm", 0, 37.8f}, {"mm", 0, 3.78f}, {"in", 0, 96}
    };
    const char* s = *ps; LEN r = {1, 0, 0}; float vw = (float)c->p->width, vh = (float)c->p->viewH;
    while (is_sp((u8)*s)) ++s;
    if (*s == '(' || starts(s, "calc("))
    {
        s += *s == '(' ? 1 : 5;
        if (!len_calc(c, &s, &r, depth + 1)) return 0;
        while (is_sp((u8)*s)) ++s;
        if (*s == ')') ++s;
    }
    else if (starts(s, "min(") || starts(s, "max(") || starts(s, "clamp("))
    {
        int kind = starts(s, "min(") ? 0 : starts(s, "max(") ? 1 : 2, n = 0; LEN a[3]; float at[3];
        s += kind == 2 ? 6 : 4;
        while (n < 3 && len_calc(c, &s, &a[n], depth + 1)) { at[n] = a[n].v + a[n].p * vw / 100; ++n; while (is_sp((u8)*s)) ++s; if (*s != ',') break; ++s; }
        if (*s == ')') ++s;
        if (!n) return 0;
        int b = 0;
        if (kind == 2 && n == 3) { b = 1; if (at[1] > at[2]) b = 2; if (at[b] < at[0]) b = 0; }
        else for (int i = 1; i < n; ++i) if (kind ? at[i] > at[b] : at[i] < at[b]) b = i;
        r = a[b];
    }
    else
    {
        int neg = 0; float v;
        if (*s == '-' || *s == '+') neg = *s++ == '-';
        if (!is_digit(*s) && !(*s == '.' && is_digit(s[1]))) return 0;
        v = css_num(&s); if (neg) v = -v;
        if (*s == '%') { ++s; r.p = v; }
        else if (is_name((u8)*s))
        {
            int n = 0, k = -1;
            while (is_name((u8)s[n]) && !is_digit(s[n]) && s[n] != '-') ++n;
            for (unsigned i = 0; i < sizeof(unit) / sizeof(unit[0]); ++i) if (ieqn(s, n, unit[i].n)) k = (int)i;
            if (k < 0) return 0;
            float base = c->p->zoom;
            switch (unit[k].kind)
            {
                case 1: base = c->p->root->st ? c->p->root->st->fs : 16 * c->p->zoom; break;
                case 2: base = c->s->fs; break;
                case 3: base = vw; break;
                case 4: base = vh; break;
                case 5: base = vw < vh ? vw : vh; break;
                case 6: base = vw > vh ? vw : vh; break;
            }
            r.v = v * unit[k].k * base; s += n;
        }
        else r.v = v;
    }
    *out = r; *ps = s;
    return 1;
}
static int len_calc(CX* c, const char** ps, LEN* out, int depth)
{
    const char* s = *ps; LEN a, b, sum = {1, 0, 0};
    if (depth > 12 || !len_atom(c, &s, &a, depth)) return 0;
    for (;;)
    {
        while (is_sp((u8)*s)) ++s;
        if (*s == '*') { ++s; if (!len_atom(c, &s, &b, depth)) return 0; float k = b.v; if (b.p != 0) { k = a.v; a = b; } a.v *= k; a.p *= k; }
        else if (*s == '/') { ++s; if (!len_atom(c, &s, &b, depth) || b.v == 0) return 0; a.v /= b.v; a.p /= b.v; }
        else if (*s == '+' || *s == '-')
        {
            int neg = *s++ == '-';
            sum.v += a.v; sum.p += a.p;
            if (!len_atom(c, &s, &a, depth)) return 0;
            if (neg) { a.v = -a.v; a.p = -a.p; }
        }
        else break;
    }
    out->set = 1; out->v = sum.v + a.v; out->p = sum.p + a.p; *ps = s;
    return 1;
}
static float bound(float v, float m) { return v > m ? m : v < -m ? -m : v == v ? v : 0; }
static void set_len(CX* c, const char* v, LEN* out)
{
    LEN l;
    while (is_sp((u8)*v)) ++v;
    if (len_atom(c, &v, &l, 0)) { l.v = bound(l.v, 100000); l.p = bound(l.p, 10000); *out = l; }
    else if (starts(v, "auto") || starts(v, "none") || starts(v, "normal") || starts(v, "initial") || starts(v, "unset") || find_i(v, "-content")) *out = len_auto();
}

/* Next value of a list; function calls stay in one piece */
static int word(const char** ps, char* out, int cap)
{
    const char* s = *ps; int d = 0, n = 0; char q = 0;
    while (is_sp((u8)*s) || *s == ',') ++s;
    if (!*s) { *ps = s; return 0; }
    for (; *s && (d || q || !(is_sp((u8)*s) || *s == ',')); ++s)
    {
        if (q) { if (*s == q) q = 0; }
        else if (*s == '"' || *s == '\'') q = *s;
        else if (*s == '(') ++d;
        else if (*s == ')' && d) --d;
        if (n < cap - 1) out[n++] = *s;
    }
    out[n] = 0; *ps = s;
    return 1;
}

static int color_of(CX* c, const char* v, u32* out)
{
    unsigned argb; char t[96]; int n = 0;
    while (is_sp((u8)*v)) ++v;
    if (ieq(v, "transparent")) { *out = 0; return 1; }
    if (starts(v, "currentcolor")) { *out = c->s->color; return 1; }
    if (*v == '#')
    {
        if (slen(v) == 5) { t[n++] = '#'; for (int i = 1; i < 5; ++i) { t[n++] = v[i]; t[n++] = v[i]; } t[n] = 0; v = t; }
    }
    else if (starts(v, "rgb") || starts(v, "hsl"))
    {
        /* Bring "rgb(0 0 0 / 50%)" into the notation with commas */
        if (!find_i(v, ","))
        {
            int slash = find_i(v, "/") != 0;
            for (int i = 0; i < 3; ++i) t[n++] = v[i];
            if (slash) t[n++] = 'a';
            for (const char* s = v + (low(v[3]) == 'a' ? 4 : 3); *s && n < 80; )
            {
                if (is_sp((u8)*s)) { while (is_sp((u8)*s)) ++s; if (*s && *s != '/' && *s != ')' && t[n - 1] != '(' && t[n - 1] != ',') t[n++] = ','; }
                else if (*s == '/')
                {
                    LEN a; ++s; t[n++] = ',';
                    if (!len_atom(c, &s, &a, 0)) return 0;
                    int k = maxi(0, mini(100, (int)((a.p != 0 ? a.p : a.v * 100) + 0.5f)));
                    n += snprintf(t + n, 8, k == 100 ? "1" : "0.%02d", k);
                }
                else t[n++] = *s++;
            }
            t[n] = 0; v = t;
        }
    }
    else
    {
        for (int i = 0; v[i]; ++i) if (low((u8)v[i]) < 'a' || low((u8)v[i]) > 'z') return 0;
        if (!*v || in_list(v, "none auto solid dashed dotted double groove ridge inset outset hidden repeat fixed scroll center left right top bottom cover contain inherit initial unset local thin thick medium normal")) return 0;
    }
    if (!web_parse_color_argb(v, &argb)) return 0;
    *out = argb;
    return 1;
}

/* Replaces var(); returns 0 if a variable is missing and has no fallback */
static const char* var_expand(CX* c, const char* v, int depth)
{
    const char* at = find_i(v, "var(");
    if (!at) return v;
    if (depth > 12) return 0;
    const char *end = v + slen(v), *close = css_until(at + 4, end, ")"), *a = css_skip(at + 4, close), *b = a, *val = 0;
    while (b < close && !is_sp((u8)*b) && *b != ',') ++b;
    const char* name = name_of(c->p, a, (int)(b - a), 0);
    for (VAR* q = c->s->vars; q && !val; q = q->next) if (q->name == name) val = q->val;
    int vn = val ? slen(val) : 0;
    if (!val)
    {
        const char* comma = css_until(b, close, ",");
        if (comma >= close) return 0;
        val = css_skip(comma + 1, close); vn = (int)(close - val);
    }
    int l = (int)(at - v), r = close < end ? (int)(end - close - 1) : 0;
    if (l + vn + r > 20000) return 0;
    char* o = (char*)lmem(c->p, (unsigned)(l + vn + r) + 1);
    if (!o) return 0;
    memcpy(o, v, (unsigned)l); memcpy(o + l, val, (unsigned)vn); memcpy(o + l + vn, end - r, (unsigned)r);
    return var_expand(c, o, depth + 1);
}

static GRAD* gradient(CX* c, const char* v)
{
    const char* s = find_i(v, "gradient(");
    GRAD* g = s ? (GRAD*)lmem(c->p, sizeof(GRAD)) : 0;
    if (!g) return 0;
    int radial = !!find_i(v, "radial-") || !!find_i(v, "conic-");
    s += 9;
    const char* end = css_until(s, s + slen(s), ")");
    g->angle = 180;
    for (int part = 0; s < end; ++part)
    {
        const char* e = css_until(s, end, ","); char t[128], w[100]; int n = mini(127, (int)(e - s)); u32 col;
        memcpy(t, s, (unsigned)n); t[n] = 0; s = e + 1;
        const char* q = t;
        while (is_sp((u8)*q)) ++q;
        if (!part && starts(q, "to "))
        {
            int r = !!find_i(q, "right"), l = !!find_i(q, "left"), u = !!find_i(q, "top"), d = !!find_i(q, "bottom");
            g->angle = r ? (u ? 45 : d ? 135 : 90) : l ? (u ? 315 : d ? 225 : 270) : u ? 0 : 180;
        }
        else if (!part && !find_i(q, "(") && find_i(q, "deg")) g->angle = ((int)bound(css_num(&q), 100000) % 360 + 360) % 360;
        else if (word(&q, w, sizeof(w)) && color_of(c, w, &col))
        {
            LEN l; int k = mini(g->n, 3);
            g->c[k] = col; g->at[k] = len_atom(c, &q, &l, 0) && l.p != 0 ? bound(l.p, 1000) : g->n == 3 ? 100 : -1;
            g->n = k + 1;
        }
    }
    if (!g->n) return 0;
    if (radial) g->angle = -1;
    if (g->at[0] < 0) g->at[0] = 0;
    if (g->n > 1 && g->at[g->n - 1] < 0) g->at[g->n - 1] = 100;
    for (int i = 1; i < g->n - 1; ++i) if (g->at[i] < 0) g->at[i] = g->at[i - 1] + (100 - g->at[i - 1]) / (float)(g->n - i);
    return g;
}
static const char* css_url(CX* c, const char* v)
{
    const char* s = find_i(v, "url(");
    if (!s) return 0;
    s += 4;
    while (is_sp((u8)*s) || *s == '"' || *s == '\'') ++s;
    const char* e = s;
    while (*e && *e != ')' && *e != '"' && *e != '\'') ++e;
    return e > s ? name_of(c->p, s, (int)(e - s), 0) : 0;
}
static int align_kw(const char* v)
{
    if (find_i(v, "center")) return A_CENTER;
    if (find_i(v, "between")) return A_BETWEEN;
    if (find_i(v, "around")) return A_AROUND;
    if (find_i(v, "evenly")) return A_EVENLY;
    if (find_i(v, "stretch") || starts(v, "normal")) return A_STRETCH;
    if (find_i(v, "baseline")) return A_BASELINE;
    if (starts(v, "auto")) return A_AUTO;
    return find_i(v, "end") || starts(v, "right") ? A_END : A_START;
}
static int border_w(CX* c, const char* v, float* out)
{
    LEN l;
    if (ieq(v, "thin")) *out = 1;
    else if (ieq(v, "medium")) *out = 3;
    else if (ieq(v, "thick")) *out = 5;
    else if (len_atom(c, &v, &l, 0) && !*v) *out = l.v > 0 && l.v < 1 ? 1 : l.v < 0 ? 0 : bound(l.v, 2000);
    else return 0;
    return 1;
}
static int border_style(const char* v)      /* 1 none, 2 solid, 3 dashed, 4 dotted */
{
    if (in_list(v, "none hidden")) return 1;
    if (in_list(v, "solid double groove ridge inset outset")) return 2;
    return ieq(v, "dashed") ? 3 : ieq(v, "dotted") ? 4 : 0;
}
static void set_border(CX* c, const char* v, int from, int to)
{
    char w[128]; float bw = 3, x; int bs = 1; u32 col = c->s->color, t;
    while (word(&v, w, sizeof(w)))
    {
        if (border_w(c, w, &x)) bw = x;
        else if (border_style(w)) bs = border_style(w);
        else if (color_of(c, w, &t)) col = t;
    }
    for (int i = from; i < to; ++i) { c->s->bw[i] = bw; c->s->bs[i] = (u8)bs; c->s->bc[i] = col; }
}
/* 1 to 4 values: top right bottom left */
static int box4(const char* v, char w[4][96])
{
    int n = 0;
    while (n < 4 && word(&v, w[n], 96)) ++n;
    if (!n) return 0;
    if (n < 2) memcpy(w[1], w[0], 96);
    if (n < 3) memcpy(w[2], w[0], 96);
    if (n < 4) memcpy(w[3], w[1], 96);
    return 1;
}
static void font_size(CX* c, const char* v)
{
    static const struct { const char* n; float px; } k[] = {{"xx-small", 9}, {"x-small", 10}, {"small", 13}, {"medium", 16}, {"large", 18}, {"x-large", 24}, {"xx-large", 32}, {"xxx-large", 48}};
    float up = c->up ? c->up->fs : 16 * c->p->zoom, own = c->s->fs; LEN l;
    for (int i = 0; i < 8; ++i) if (ieq(v, k[i].n)) { c->s->fs = k[i].px * c->p->zoom; return; }
    if (ieq(v, "smaller")) own = up * 0.83f;
    else if (ieq(v, "larger")) own = up * 1.2f;
    else { c->s->fs = up; if (len_atom(c, &v, &l, 0)) own = l.v + l.p * up / 100; }
    c->s->fs = !(own > 0) ? 0 : own > 180 ? 180 : own;
}
static int has_unit(const char* v) { for (; *v; ++v) if (*v == '%' || low((u8)*v) >= 'a') return 1; return 0; }
static void line_height(CX* c, const char* v)
{
    const char* s = v; LEN l;
    if (starts(v, "normal")) c->s->lh = -1.35f;
    else if (len_atom(c, &s, &l, 0)) c->s->lh = !has_unit(v) ? -(l.v > 0 ? bound(l.v, 50) : 0.001f) : bound(l.v + l.p * c->s->fs / 100, 5000);
}

static void apply_inherit(STYLE* s, const STYLE* up, int prop)
{
    switch (prop)
    {
        case PR_COLOR: s->color = up->color; break;
        case PR_FS: s->fs = up->fs; break;
        case PR_LH: s->lh = up->lh; break;
        case PR_FW: s->bold = up->bold; break;
        case PR_FF: s->mono = up->mono; break;
        case PR_FONT: s->fs = up->fs; s->bold = up->bold; s->mono = up->mono; s->lh = up->lh; s->italic = up->italic; break;
        case PR_TA: s->align = up->align; break;
        case PR_BG: case PR_BGC: s->bg = up->bg; break;
        case PR_DISPLAY: s->disp = up->disp; break;
        case PR_WIDTH: s->w = up->w; break;
        case PR_HEIGHT: s->h = up->h; break;
        case PR_VA: s->valign = up->valign; break;
        case PR_BOXS: s->bbox = up->bbox; break;
        case PR_TD: s->deco = up->deco; break;
    }
}
static int display_kw(const char* v, int old)
{
    static const struct { const char* n; int d; } k[] = {
        {"none", D_NONE}, {"block", D_BLOCK}, {"flow-root", D_BLOCK}, {"-webkit-box", D_BLOCK}, {"inline", D_INLINE}, {"ruby", D_INLINE}, {"inline-block", D_IBLOCK}, {"flex", D_FLEX}, {"-webkit-flex", D_FLEX},
        {"inline-flex", D_IFLEX}, {"inline-grid", D_IFLEX}, {"grid", D_GRID}, {"table", D_TABLE}, {"inline-table", D_TABLE}, {"table-row", D_ROW}, {"table-cell", D_CELL}, {"table-row-group", D_ROWGROUP},
        {"table-header-group", D_ROWGROUP}, {"table-footer-group", D_ROWGROUP}, {"contents", D_CONTENTS}, {"list-item", D_LISTITEM}, {"table-caption", D_BLOCK}, {"table-column", D_NONE}, {"table-column-group", D_NONE}
    };
    for (unsigned i = 0; i < sizeof(k) / sizeof(k[0]); ++i) if (ieq(v, k[i].n)) return k[i].d;
    return old;
}

static void apply(CX* c, int prop, const char* v)
{
    STYLE* s = c->s; char w[4][96], one[256]; LEN l; u32 col; float x;
    if (ieq(v, "inherit")) { if (c->up) apply_inherit(s, c->up, prop); return; }
    #define IS(x) ieq(v, x)
    switch (prop)
    {
        case PR_DISPLAY: s->disp = (u8)display_kw(v, s->disp); break;
        case PR_POSITION: s->sticky = !!find_i(v, "sticky"); s->pos = IS("relative") || s->sticky ? P_REL : IS("absolute") ? P_ABS : IS("fixed") ? P_FIXED : P_STATIC; break;
        case PR_FLOAT: s->flt = IS("left") || IS("inline-start") ? 1 : IS("right") || IS("inline-end") ? 2 : 0; break;
        case PR_CLEAR: s->clr = IS("left") ? 1 : IS("right") ? 2 : IS("both") ? 3 : 0; break;
        case PR_WIDTH: set_len(c, v, &s->w); break;
        case PR_HEIGHT: set_len(c, v, &s->h); break;
        case PR_MINW: set_len(c, v, &s->minw); break;
        case PR_MINH: set_len(c, v, &s->minh); break;
        case PR_MAXW: set_len(c, v, &s->maxw); break;
        case PR_MAXH: set_len(c, v, &s->maxh); break;
        case PR_MARGIN: if (box4(v, w)) for (int i = 0; i < 4; ++i) set_len(c, w[i], &s->mg[i]); break;
        case PR_MT: case PR_MR: case PR_MB: case PR_ML: set_len(c, v, &s->mg[prop - PR_MT]); break;
        case PR_MI: if (box4(v, w)) { set_len(c, w[0], &s->mg[3]); set_len(c, w[1], &s->mg[1]); } break;
        case PR_MBL: if (box4(v, w)) { set_len(c, w[0], &s->mg[0]); set_len(c, w[1], &s->mg[2]); } break;
        case PR_PADDING: if (box4(v, w)) for (int i = 0; i < 4; ++i) set_len(c, w[i], &s->pd[i]); break;
        case PR_PT: case PR_PR: case PR_PB: case PR_PL: set_len(c, v, &s->pd[prop - PR_PT]); break;
        case PR_PIN: if (box4(v, w)) { set_len(c, w[0], &s->pd[3]); set_len(c, w[1], &s->pd[1]); } break;
        case PR_PBL: if (box4(v, w)) { set_len(c, w[0], &s->pd[0]); set_len(c, w[1], &s->pd[2]); } break;
        case PR_BORDER: set_border(c, v, 0, 4); break;
        case PR_BT: case PR_BR: case PR_BB: case PR_BL: set_border(c, v, prop - PR_BT, prop - PR_BT + 1); break;
        case PR_BW: if (box4(v, w)) for (int i = 0; i < 4; ++i) if (border_w(c, w[i], &x)) s->bw[i] = x; break;
        case PR_BS: if (box4(v, w)) for (int i = 0; i < 4; ++i) if (border_style(w[i])) s->bs[i] = (u8)border_style(w[i]); break;
        case PR_BC: if (box4(v, w)) for (int i = 0; i < 4; ++i) if (color_of(c, w[i], &col)) s->bc[i] = col; break;
        case PR_BTW: case PR_BRW: case PR_BBW: case PR_BLW: if (border_w(c, v, &x)) s->bw[prop - PR_BTW] = x; break;
        case PR_BTC: case PR_BRC: case PR_BBC: case PR_BLC: if (color_of(c, v, &col)) s->bc[prop - PR_BTC] = col; break;
        case PR_BTS: case PR_BRS: case PR_BBS: case PR_BLS: if (border_style(v)) s->bs[prop - PR_BTS] = (u8)border_style(v); break;
        case PR_BOXS: s->bbox = IS("border-box"); break;
        case PR_COLOR: if (color_of(c, v, &col)) s->color = col; break;
        case PR_BG:
            s->bg = 0; s->bgfit = s->bgpos = s->bgrep = 0;
            s->grad = gradient(c, v); s->bgimg = s->grad ? 0 : css_url(c, v);
            for (const char* q = v; word(&q, one, sizeof(one)); )
            {
                if (ieq(one, "no-repeat")) s->bgrep = 1;
                else if (find_i(one, "(") && !starts(one, "rgb") && !starts(one, "hsl")) continue;
                else if (find_i(one, "cover")) s->bgfit = 1;
                else if (find_i(one, "contain")) s->bgfit = 2;
                else if (find_i(one, "center") || starts(one, "50%")) s->bgpos = 1;
                else if (color_of(c, one, &col)) s->bg = col;
            }
            break;
        case PR_BGC: if (color_of(c, v, &col)) s->bg = col; break;
        case PR_BGI: s->grad = gradient(c, v); s->bgimg = s->grad ? 0 : css_url(c, v); break;
        case PR_BGS: s->bgfit = find_i(v, "cover") ? 1 : find_i(v, "contain") ? 2 : starts(v, "100%") ? 3 : 0; break;
        case PR_BGR: s->bgrep = !!find_i(v, "no-repeat"); break;
        case PR_BGP: s->bgpos = find_i(v, "center") || find_i(v, "50%"); break;
        case PR_FONT:
        {
            const char* q = v; int sized = 0;
            s->bold = s->italic = 0;
            while (!sized && word(&q, one, sizeof(one)))
            {
                if (in_list(one, "bold bolder 600 700 800 900")) s->bold = 1;
                else if (in_list(one, "italic oblique")) s->italic = 1;
                else if ((is_digit(*one) || *one == '.') && has_unit(one))
                {
                    char* z = one;
                    while (*z && *z != '/') ++z;
                    int has = *z; *z = 0;
                    font_size(c, one); sized = 1;
                    if (has) line_height(c, z + 1); else s->lh = -1.35f;
                }
            }
            s->mono = !!find_i(q, "mono");
            break;
        }
        case PR_FS: font_size(c, v); break;
        case PR_FW: s->bold = starts(v, "bold") || (*v >= '6' && *v <= '9') || IS("1000"); break;
        case PR_FSTYLE: s->italic = !IS("normal"); break;
        case PR_FF: s->mono = find_i(v, "mono") || find_i(v, "consolas") || find_i(v, "courier"); break;
        case PR_LH: line_height(c, v); break;
        case PR_TA: s->align = find_i(v, "center") ? 1 : IS("right") || IS("end") ? 2 : 0; break;
        case PR_TD: s->deco = (u8)((find_i(v, "underline") ? 1 : 0) | (find_i(v, "line-through") ? 2 : 0)); break;
        case PR_TT: s->transform = IS("uppercase") ? 1 : IS("lowercase") ? 2 : IS("capitalize") ? 3 : 0; break;
        case PR_WS: s->ws = IS("nowrap") ? WS_NOWRAP : IS("pre") ? WS_PRE : IS("pre-wrap") || IS("break-spaces") ? WS_PREWRAP : IS("pre-line") ? WS_PRELINE : WS_NORMAL; break;
        case PR_OVF: s->ovf = starts(v, "visible") ? 0 : find_i(v, "auto") || find_i(v, "scroll") ? 2 : 1; break;
        case PR_OPAC: if (len_atom(c, &v, &l, 0)) { x = l.p != 0 ? l.p / 100 : l.v; s->opac = !(x > 0) ? 0 : x > 1 ? 1 : x; } break;
        case PR_VIS: s->hidden = !IS("visible"); break;
        case PR_Z: s->zset = !IS("auto"); s->z = s->zset ? (int)bound(css_num(&v), 1000000) : 0; break;
        case PR_TOP: case PR_RIGHT: case PR_BOTTOM: case PR_LEFT: set_len(c, v, &s->off[prop - PR_TOP]); break;
        case PR_INSET: if (box4(v, w)) for (int i = 0; i < 4; ++i) set_len(c, w[i], &s->off[i]); break;
        case PR_FLEX:
        {
            int k = 0;
            s->grow = s->shrink = 1; s->basis = len_px(0);
            if (IS("none") || IS("initial") || IS("auto")) { s->basis = len_auto(); s->grow = IS("auto"); s->shrink = !IS("none"); break; }
            while (word(&v, one, sizeof(one)))
            {
                const char* z = one;
                if (ieq(one, "auto")) s->basis = len_auto();
                else if (len_atom(c, &z, &l, 0)) { if (has_unit(one) || k == 2) s->basis = l; else if (k++) s->shrink = bound(l.v, 1000); else s->grow = bound(l.v, 1000); }
            }
            break;
        }
        case PR_FDIR: s->col = starts(v, "column"); s->rev = !!find_i(v, "reverse"); break;
        case PR_FWRAP: s->wrap = starts(v, "wrap"); break;
        case PR_FFLOW: s->col = !!find_i(v, "column"); s->rev = find_i(v, "row-reverse") || find_i(v, "column-reverse"); s->wrap = find_i(v, "wrap") && !find_i(v, "nowrap"); break;
        case PR_GROW: if (len_atom(c, &v, &l, 0)) s->grow = bound(l.v, 1000); break;
        case PR_SHRINK: if (len_atom(c, &v, &l, 0)) s->shrink = bound(l.v, 1000); break;
        case PR_BASIS: set_len(c, v, &s->basis); break;
        case PR_JC: s->justify = (u8)align_kw(v); break;
        case PR_AI: case PR_PI: s->aitems = (u8)align_kw(v); if (prop == PR_PI && s->aitems == A_CENTER) s->justify = A_CENTER; break;
        case PR_AS: s->aself = (u8)align_kw(v); break;
        case PR_AC: s->acontent = (u8)align_kw(v); break;
        case PR_PLACEC: s->acontent = s->justify = (u8)align_kw(v); break;
        case PR_ORDER: s->order = (int)bound(css_num(&v), 100000); break;
        case PR_GAP: if (box4(v, w)) { set_len(c, w[0], &s->gapy); set_len(c, w[1], &s->gapx); } break;
        case PR_CGAP: set_len(c, v, &s->gapx); break;
        case PR_RGAP: set_len(c, v, &s->gapy); break;
        case PR_GTC: s->gcols = v; break;
        case PR_GTR: s->grows = v; break;
        case PR_GTA: s->gareas = v; break;
        case PR_GC: s->gcol = v; break;
        case PR_GR: s->growp = v; break;
        case PR_GA: s->garea = v; break;
        case PR_LST: if (find_i(v, "none")) s->lstyle = 0; else if (find_i(v, "decimal")) s->lstyle = 2; else if (find_i(v, "disc") || find_i(v, "circle") || find_i(v, "square")) s->lstyle = 1; break;
        case PR_VA: s->valign = IS("middle") ? 1 : IS("top") || IS("text-top") ? 2 : IS("bottom") || IS("text-bottom") ? 3 : IS("super") ? 4 : IS("sub") ? 5 : 0; break;
        case PR_RAD: if (box4(v, w)) set_len(c, w[0], &s->rad); break;
        case PR_FIT: s->fit = IS("cover") ? 1 : IS("contain") || IS("scale-down") ? 2 : 0; break;
        case PR_TO: s->ellipsis = !!find_i(v, "ellipsis"); break;
        case PR_SHADOW:
        {
            int k = 0; float n[4] = {0, 0, 0, 0}; const char *q = v, *e = css_until(v, v + slen(v), ",");
            s->shcol = 0;
            if (IS("none") || find_i(v, "inset")) break;
            s->shcol = 0x40000000;
            while (q < e && word(&q, one, sizeof(one))) { const char* z = one; if (color_of(c, one, &col)) s->shcol = col; else if (k < 4 && len_atom(c, &z, &l, 0)) n[k++] = bound(l.v, 200); }
            s->shy = (int)n[1]; s->shblur = maxi(0, mini(40, (int)(n[2] + n[3])));
            if (!s->shblur && !s->shy) s->shcol = 0;
            break;
        }
        case PR_TRANSFORM:
        {
            const char* t = find_i(v, "translate");
            s->tx = s->ty = len_auto();
            if (!t) break;
            int ax = low(t[9]);
            while (*t && *t != '(') ++t;
            if (*t) ++t;
            if (len_atom(c, &t, &l, 0)) { l.v = bound(l.v, 100000); l.p = bound(l.p, 10000); if (ax == 'y') s->ty = l; else s->tx = l; }
            while (is_sp((u8)*t)) ++t;
            if ((ax == '(' || ax == '3') && *t == ',') { ++t; if (len_atom(c, &t, &l, 0)) { l.v = bound(l.v, 100000); l.p = bound(l.p, 10000); s->ty = l; } }
            break;
        }
        case PR_CONTENT: s->content = v; break;
        case PR_RATIO:
        {
            float a = css_num(&v), b = 1;
            while (is_sp((u8)*v)) ++v;
            if (*v == '/') { ++v; while (is_sp((u8)*v)) ++v; b = css_num(&v); }
            s->ratio = a > 0 && b > 0 ? a / b : 0;
            if (s->ratio > 1000 || s->ratio < 0.001f) s->ratio = 0;
            break;
        }
        case PR_LSP: if (IS("normal")) s->lspace = 0; else if (len_atom(c, &v, &l, 0)) s->lspace = bound(l.v, 100); break;
        case PR_WB: s->wbreak = IS("break-all") || IS("break-word") || IS("anywhere") ? 1 : IS("keep-all") ? 2 : 0; break;
    }
    #undef IS
}

/* ============================================================ cascade */
static const char g_ua[] =
"html,body,div,p,h1,h2,h3,h4,h5,h6,ul,ol,dl,dt,dd,form,header,footer,nav,section,article,aside,main,figure,figcaption,blockquote,pre,hr,fieldset,address,details,summary,center,legend,menu,hgroup,search,xmp{display:block}"
"head,script,style,title,meta,link,template,base,source,track,param,area,datalist,option,optgroup,dialog,noframes{display:none}dialog[open]{display:block}"
"body{margin:8px}p,ul,ol,dl,pre{margin:1em 0}blockquote,figure{margin:1em 40px}ul,ol,menu{padding-left:40px;list-style:disc}ol{list-style:decimal}ul ul,ol ul,ul ol,ol ol{margin:0}dd{margin-left:40px}"
"h1{font-size:2em;margin:.67em 0}h2{font-size:1.5em;margin:.83em 0}h3{font-size:1.17em;margin:1em 0}h4{margin:1.33em 0}h5{font-size:.83em;margin:1.67em 0}h6{font-size:.67em;margin:2.33em 0}"
"h1,h2,h3,h4,h5,h6,b,strong,th{font-weight:bold}i,em,cite,var,address,dfn{font-style:italic}u,ins,a[href]{text-decoration:underline}s,strike,del{text-decoration:line-through}"
"a[href]{color:#1a56db}small{font-size:.83em}big{font-size:1.2em}sub{vertical-align:sub;font-size:.75em}sup{vertical-align:super;font-size:.75em}mark{background:#ff0;color:#000}"
"code,kbd,samp,tt,pre,xmp{font-family:monospace;font-size:.9em}pre,xmp{white-space:pre}pre code{font-size:1em}hr{border:1px solid #ccc;border-width:1px 0 0;margin:8px 0}li{display:list-item}center{text-align:center}"
"table{display:table}tr{display:table-row}td,th{display:table-cell;padding:1px;vertical-align:middle}th{text-align:center}thead,tbody,tfoot{display:table-row-group}caption{display:block;text-align:center}col,colgroup{display:none}"
"img,svg,canvas,video,iframe,object,embed,audio{display:inline-block;vertical-align:bottom}iframe,video,canvas,object,embed{background:#e5e7eb;color:#555}"
"input,button,select,textarea{display:inline-block;font-size:13.33px;font-weight:normal;font-style:normal;line-height:normal;color:#111;background:#fff;border:1px solid #888;border-radius:3px;padding:3px 6px;box-sizing:border-box;text-align:left;letter-spacing:0;text-transform:none;white-space:nowrap}"
"button,input[type=submit],input[type=button],input[type=reset]{background:#eee;padding:3px 10px;text-align:center}textarea{white-space:pre-wrap}input[type=hidden]{display:none}"
"input[type=checkbox],input[type=radio]{width:14px;height:14px;padding:0;margin:3px 4px;vertical-align:middle}input[type=radio]{border-radius:7px}input[type=image]{border:0;padding:0}fieldset{border:1px solid #bbb;padding:8px;margin:0 2px}"
"[hidden]{display:none}q::before,q::after{content:'\"'}";
#define UA_SPEC (-100000000)

static int collect(WL_PAGE* p, NODE* n, RULE** out, int cap, int pseudo)
{
    int c = 0;
    for (int i = -1; i < 2 + n->ncls; ++i)
    {
        const char* k = i < 0 ? 0 : i == 0 ? n->tag : i == 1 ? n->id : n->cls[i - 2];
        if (i >= 0 && !k) continue;
        for (RULE* r = i < 0 ? p->any : p->bucket[hash_ptr(k)]; r && c < cap; r = r->next)
        {
            if (r->pseudo != pseudo || !match(p, n, r->sel)) continue;
            int at = c, dup = 0;            /* two names can share a bucket */
            while (at && (out[at - 1]->spec > r->spec || (out[at - 1]->spec == r->spec && out[at - 1]->order > r->order))) --at;
            if (at && out[at - 1] == r) dup = 1;
            if (dup) continue;
            for (int j = c++; j > at; --j) out[j] = out[j - 1];
            out[at] = r;
        }
    }
    return c;
}

static void style_defaults(STYLE* s, const STYLE* up)
{
    memset(s, 0, sizeof(*s));
    s->color = 0xFF111111; s->fs = 16; s->lh = -1.35f;
    if (up)
    {
        s->color = up->color; s->fs = up->fs; s->lh = up->lh; s->bold = up->bold; s->italic = up->italic; s->mono = up->mono; s->align = up->align; s->ws = up->ws;
        s->lstyle = up->lstyle; s->transform = up->transform; s->hidden = up->hidden; s->wbreak = up->wbreak; s->lspace = up->lspace; s->vars = up->vars;
    }
    s->disp = D_INLINE; s->shrink = 1; s->opac = 1; s->aitems = s->acontent = A_STRETCH; s->aself = A_AUTO;
    for (int i = 0; i < 4; ++i) { s->mg[i].set = s->pd[i].set = 1; s->bs[i] = 1; s->bw[i] = 3; }
}

static void cascade(CX* c, RULE** m, int n, DECL* inl)
{
    /* Variables, then font size and colour (em and currentColor refer to them), then the rest;
     * inside a step normal declarations come before the important ones */
    for (int step = 0; step < 6; ++step)
    {
        if (step == 4) for (int i = 0; i < 4; ++i) if (c->s->bs[i] == 1) c->s->bc[i] = c->s->color;
        for (int i = 0; i <= n; ++i)
            for (DECL* d = i < n ? m[i]->decl : inl; d; d = d->next)
            {
                int kind = d->prop == PR_VAR ? 0 : d->prop == PR_FS || d->prop == PR_FONT || d->prop == PR_COLOR ? 1 : 2;
                if (kind != step / 2 || d->imp != step % 2) continue;
                if (!kind)
                {
                    VAR* v = (VAR*)lmem(c->p, sizeof(VAR));
                    if (!v) return;
                    v->name = d->name; v->val = d->val; v->next = c->s->vars; c->s->vars = v;
                    continue;
                }
                const char* v = var_expand(c, d->val, 0);
                if (!v) continue;
                while (is_sp((u8)*v)) ++v;
                apply(c, d->prop, v);
            }
    }
}

static void attr_len(NODE* n, const char* a, LEN* out, float zoom)
{
    const char* v = attr_of(n, a);
    if (!v || !is_digit(*v)) return;
    float x = bound(css_num(&v), 20000);
    out->set = 1; out->v = *v == '%' ? 0 : x * zoom; out->p = *v == '%' ? x : 0;
}
/* Attributes from the time before style sheets */
static void attr_styles(CX* c, NODE* n)
{
    STYLE* s = c->s; const char* v; u32 col;
    if (!n->attr && !in_list(n->tag, "td th")) return;
    if (in_list(n->tag, "table td th img iframe video canvas embed object hr")) { attr_len(n, "width", &s->w, c->p->zoom); if (!tag_is(n, "hr")) attr_len(n, "height", &s->h, c->p->zoom); }
    if (in_list(n->tag, "table td th tr body font"))
    {
        if ((v = attr_of(n, "bgcolor")) && color_of(c, v, &col)) s->bg = col;
        if ((v = attr_of(n, tag_is(n, "body") ? "text" : "color")) && color_of(c, v, &col)) s->color = col;
        if (tag_is(n, "font") && (v = attr_of(n, "size")) && *v >= '1' && *v <= '7') { static const float k[] = {10, 13, 16, 18, 24, 32, 48}; s->fs = k[*v - '1'] * c->p->zoom; }
        if ((v = attr_of(n, "valign"))) s->valign = ieq(v, "top") ? 2 : ieq(v, "bottom") ? 3 : 1;
        NODE* t = n;
        while (t && !tag_is(t, "table")) t = t->parent;
        if (t && (t == n || in_list(n->tag, "td th")))
        {
            if (num_attr(t, "border", 0)) for (int i = 0; i < 4; ++i) { s->bw[i] = 1; s->bs[i] = 2; s->bc[i] = 0xFF999999; }
            if (t != n && attr_of(t, "cellpadding")) for (int i = 0; i < 4; ++i) s->pd[i] = len_px((float)num_attr(t, "cellpadding", 0));
        }
    }
    if ((v = attr_of(n, "align")))
    {
        if (tag_is(n, "table")) { if (ieq(v, "center")) s->mg[1].set = s->mg[3].set = 0; }
        else if (tag_is(n, "img")) s->flt = ieq(v, "left") ? 1 : ieq(v, "right") ? 2 : 0;
        else s->align = ieq(v, "center") || ieq(v, "middle") ? 1 : ieq(v, "right") ? 2 : 0;
    }
    if (attr_of(n, "nowrap")) s->ws = WS_NOWRAP;
}

static int img_slot(WL_PAGE* p, const char* url)
{
    if (!url || !url[0] || url[0] == '#' || starts(url, "about:") || slen(url) > 760) return 0;
    for (int i = 0; i < p->nimg; ++i) if (slen(p->img[i].url) == slen(url) && !memcmp(p->img[i].url, url, strlen(url))) return i + 1;
    if (p->nimg >= MAXIMG) return 0;
    memset(&p->img[p->nimg], 0, sizeof(IMG));
    p->img[p->nimg].url = url;              /* lives as long as the page: attribute or name */
    return ++p->nimg;
}
/* Address of an image; pages that load late keep it in another attribute */
static const char* best_src(WL_PAGE* p, NODE* n)
{
    static const char* const lazy[] = {"data-src", "data-original", "data-lazy-src", "data-lazy", "data-image-src"};
    const char* s = attr_of(n, "src");
    if (!s || !s[0] || starts(s, "data:") || find_i(s, "blank.") || find_i(s, "spacer") || find_i(s, "placeholder"))
        for (int i = 0; i < 5; ++i) { const char* l = attr_of(n, lazy[i]); if (l && l[0]) return l; }
    if (s && s[0]) return s;
    s = attr_of(n, "srcset");
    if (!s) s = attr_of(n, "data-srcset");
    if (!s) return 0;
    while (is_sp((u8)*s)) ++s;
    int k = 0;
    while (s[k] && !is_sp((u8)s[k])) ++k;
    while (k && s[k - 1] == ',') --k;
    return name_of(p, s, k, 0);
}
static int is_replaced(const NODE* n) { return n->tag && !n->synth && in_list(n->tag, "img svg canvas video iframe input select textarea embed object audio"); }

/* Number of the video of an embedded YouTube player, 0 if it is something else */
static int youtube_id(const char* src, char id[12])
{
    const char* e = src ? find_i(src, "youtube") : 0; int n = 0;
    if (e) e = find_i(e, "/embed/");
    if (!e) return 0;
    for (e += 7; n < 11 && (is_name((u8)e[n]) && (u8)e[n] < 0x80); ++n) id[n] = e[n];
    id[n] = 0;
    return n == 11;
}
static const char* embed_picture(WL_PAGE* p, NODE* n)
{
    char id[12], u[80];
    if (!youtube_id(attr_of(n, "src"), id)) return 0;
    snprintf(u, sizeof(u), "https://i.ytimg.com/vi/%s/hqdefault.jpg", id);
    return nm(p, u);
}
/* Where a click on an embedded page or video leads */
static const char* embed_link(WL_PAGE* p, NODE* n)
{
    char id[12], u[64]; const char* s = attr_of(n, "src");
    if (tag_is(n, "iframe"))
    {
        if (!s) s = attr_of(n, "data-src");
        if (youtube_id(s, id)) { snprintf(u, sizeof(u), "https://www.youtube.com/watch?v=%s", id); return nm(p, u); }
    }
    else if (tag_is(n, "video")) { for (NODE* q = n->first; q && !s; q = q->next) if (tag_is(q, "source")) s = attr_of(q, "src"); }
    else return 0;
    return s && *s && !starts(s, "about:") && !starts(s, "javascript:") && !starts(s, "blob:") && !starts(s, "data:") ? s : 0;
}

static NODE* synth_node(WL_PAGE* p, NODE* parent, NODE* before, int kind)
{
    NODE* n = (NODE*)lmem(p, sizeof(NODE));
    if (!n) return 0;
    p->synths = 1;
    n->synth = (u8)kind; n->parent = parent; n->tag = nm(p, "span"); n->colspan = n->rowspan = 1; n->minc = -1;
    n->next = before; n->prev = before ? before->prev : parent->last;
    if (n->prev) n->prev->next = n; else parent->first = n;
    if (before) before->prev = n; else parent->last = n;
    return n;
}

static void settle_style(STYLE* s, const STYLE* up, int item)
{
    for (int i = 0; i < 4; ++i) if (s->bs[i] == 1) s->bw[i] = 0;
    if (s->disp == D_NONE) return;
    if (s->pos >= P_ABS || item) s->flt = 0;
    if (s->flt || s->pos >= P_ABS || item)          /* floats, absolute boxes and flex items are blocks */
    {
        if (s->disp == D_IFLEX) s->disp = D_FLEX;
        else if (s->disp != D_BLOCK && s->disp != D_FLEX && s->disp != D_GRID && s->disp != D_TABLE && !(item && s->disp == D_CONTENTS)) s->disp = s->disp == D_LISTITEM ? D_LISTITEM : D_BLOCK;
    }
    if (up && s->disp != D_IBLOCK && !s->flt && s->pos < P_ABS) s->deco |= up->deco;
    if (up) s->opac *= up->opac;
}

/* Text of the content property */
static int content_text(WL_PAGE* p, NODE* n, const char* v, char* out, int cap)
{
    int o = 0;
    while (*v && o < cap - 8)
    {
        if (starts(v, "attr("))
        {
            const char* e = v + 5;
            while (*e && *e != ')') ++e;
            const char* a = attr_of(n, name_of(p, v + 5, (int)(e - v - 5), 1));
            for (; a && *a && o < cap - 8; ++a) out[o++] = *a;
            v = *e ? e + 1 : e;
            continue;
        }
        if (*v != '"' && *v != '\'') { ++v; continue; }
        char q = *v++;
        while (*v && *v != q && o < cap - 8)
        {
            if (*v != '\\') { out[o++] = *v++; continue; }
            int code = 0, d = 0; ++v;
            for (; d < 6 && (is_digit(*v) || (low(*v) >= 'a' && low(*v) <= 'f')); ++v, ++d) code = code * 16 + (is_digit(*v) ? *v - '0' : low(*v) - 'a' + 10);
            if (!d) { if (*v) out[o++] = *v++; continue; }
            if (*v == ' ') ++v;
            if (code >= 32 && code < 0x110000 && !(code >= 0xE000 && code < 0xF900)) o += utf8_put(code, out + o);     /* no icon fonts */
        }
        if (*v) ++v;
    }
    out[o] = 0;
    return o;
}

#define MAXMATCH 300
static void style_pseudo(WL_PAGE* p, NODE* n, int box)
{
    RULE* m[MAXMATCH]; char out[256];
    for (int ps = 1; ps <= 2; ++ps)
    {
        int k = collect(p, n, m, MAXMATCH, ps);
        if (!k) continue;
        STYLE* t = (STYLE*)lmem(p, sizeof(STYLE));
        if (!t) return;
        style_defaults(t, n->st);
        CX c = {p, t, n->st};
        cascade(&c, m, k, 0);
        if (!t->content || ieq(t->content, "none") || ieq(t->content, "normal") || t->disp == D_NONE) continue;
        settle_style(t, n->st, box);
        NODE* q = synth_node(p, n, ps == 1 ? n->first : 0, 1);
        if (!q) return;
        q->st = t;
        if (t->bgimg) q->bgi = img_slot(p, t->bgimg);
        int o = content_text(p, n, t->content, out, sizeof(out));
        NODE* x = o ? (NODE*)lmem(p, sizeof(NODE)) : 0;
        if (x) { x->text = pstr(&p->lay, out, o); x->parent = q; x->synth = 1; q->first = q->last = x; }
    }
}

/* Styles live in the memory of one layout: a box that is not shown must not keep an old one */
static void drop_style(NODE* n) { n->st = 0; n->frag = n->fragLast = 0; n->lp = 0; for (NODE* q = n->first; q; q = q->next) drop_style(q); }

static void style_node(WL_PAGE* p, NODE* n, int item)
{
    RULE* m[MAXMATCH]; const STYLE* up = n->parent ? n->parent->st : 0;
    STYLE* s = (STYLE*)lmem(p, sizeof(STYLE));
    n->st = s; n->frag = n->fragLast = 0; n->minc = -1; n->hasBlock = 0; n->lp = 0; n->img = n->bgi = 0;
    if (!s) return;
    style_defaults(s, up);
    if (!up) s->fs *= p->zoom;
    if (n->synth) s->disp = D_BLOCK;
    else
    {
        CX c = {p, s, up}; const char* inl = attr_of(n, "style");
        int k = collect(p, n, m, MAXMATCH, 0), ua = 0;
        while (ua < k && m[ua]->spec < 0) ++ua;
        cascade(&c, m, ua, 0);
        attr_styles(&c, n);
        cascade(&c, m + ua, k - ua, inl ? parse_decls(p, &p->lay, inl, inl + slen(inl)) : 0);
        if (tag_is(n->parent, "details") && !tag_is(n, "summary") && !attr_of(n->parent, "open")) s->disp = D_NONE;
        if (n->ctl && p->ctl[n->ctl - 1].kind == C_HIDDEN) s->disp = D_NONE;
    }
    settle_style(s, up, item);
    if (n->tag[0] == '#') s->disp = D_NONE;     /* comment */
    if (s->disp == D_NONE) { for (NODE* q = n->first; q; q = q->next) drop_style(q); return; }

    if (tag_is(n, "img") || (n->ctl && attr_of(n, "src"))) n->img = img_slot(p, best_src(p, n));
    if (tag_is(n, "video")) n->img = img_slot(p, attr_of(n, "poster"));
    if (tag_is(n, "iframe")) n->img = img_slot(p, embed_picture(p, n));
    if (tag_is(n, "svg") || tag_is(n, "canvas")) n->img = n->svg;
    if (s->bgimg) n->bgi = img_slot(p, s->bgimg);
    n->colspan = maxi(1, mini(100, num_attr(n, "colspan", 1)));
    n->rowspan = maxi(1, mini(100, num_attr(n, "rowspan", 1)));
    if (is_replaced(n)) return;

    int box = s->disp == D_FLEX || s->disp == D_IFLEX || s->disp == D_GRID;
    if (!n->synth) style_pseudo(p, n, box);
    if (box)        /* text directly in a flex or grid container becomes an item of its own */
        for (NODE* q = n->first; q; q = q->next)
        {
            if (q->tag || blank_text(q->text)) continue;
            NODE* w = synth_node(p, n, q, 2);
            if (!w) break;
            node_unlink(q);
            q->parent = w; q->prev = q->next = 0; w->first = w->last = q;
            q = w;
        }
    int num = tag_is(n, "ol") ? num_attr(n, "start", 1) : 1;
    for (NODE* q = n->first; q; q = q->next)
    {
        if (!q->tag) continue;
        if (q->synth != 1) style_node(p, q, box);
        if (!q->st) continue;
        int d = q->st->disp;
        if (d == D_LISTITEM) { num = num_attr(q, "value", num); q->index = num++; }
        if (s->disp == D_INLINE && !q->st->flt && q->st->pos < P_ABS && (q->hasBlock || d == D_BLOCK || d == D_FLEX || d == D_GRID || d == D_TABLE || d == D_LISTITEM)) n->hasBlock = 1;
    }
}

/* Puts the tree back to what the parser made */
static void unsynth(NODE* n)
{
    for (NODE *q = n->first, *next; q; q = next)
    {
        next = q->next;
        if (q->synth == 1) node_unlink(q);
        else if (q->synth == 2)
        {
            NODE* t = q->first;
            t->parent = n; t->prev = q->prev; t->next = q->next;
            if (t->prev) t->prev->next = t; else n->first = t;
            if (t->next) t->next->prev = t; else n->last = t;
        }
        else if (q->tag) unsynth(q);
    }
}
