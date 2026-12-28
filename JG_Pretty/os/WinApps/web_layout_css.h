/* web_layout_css.h - part of web_layout.c: style sheets, selectors, values and the cascade */

enum {
    PR_NONE, PR_VAR, PR_DISPLAY, PR_POSITION, PR_FLOAT, PR_CLEAR, PR_WIDTH, PR_HEIGHT, PR_MINW, PR_MINH, PR_MAXW, PR_MAXH, PR_MARGIN, PR_MT, PR_MR, PR_MB, PR_ML,
    PR_PADDING, PR_PT, PR_PR, PR_PB, PR_PL, PR_BORDER, PR_BT, PR_BR, PR_BB, PR_BL, PR_BW, PR_BS, PR_BC, PR_BTW, PR_BRW, PR_BBW, PR_BLW, PR_BTC, PR_BRC, PR_BBC, PR_BLC,
    PR_BTS, PR_BRS, PR_BBS, PR_BLS, PR_BOXS, PR_COLOR, PR_BG, PR_BGC, PR_BGI, PR_BGS, PR_BGR, PR_BGP, PR_FONT, PR_FS, PR_FW, PR_FSTYLE, PR_FF, PR_LH, PR_TA, PR_TD, PR_TT, PR_WS, PR_OVF,
    PR_OPAC, PR_VIS, PR_Z, PR_TOP, PR_RIGHT, PR_BOTTOM, PR_LEFT, PR_INSET, PR_FLEX, PR_FDIR, PR_FWRAP, PR_FFLOW, PR_GROW, PR_SHRINK, PR_BASIS, PR_JC, PR_AI, PR_AS, PR_AC, PR_ORDER,
    PR_GAP, PR_CGAP, PR_RGAP, PR_GTC, PR_GTR, PR_GTA, PR_GC, PR_GR, PR_GA, PR_LST, PR_VA, PR_RAD, PR_FIT, PR_TO, PR_SHADOW, PR_TRANSFORM, PR_CONTENT, PR_RATIO, PR_LSP,
    PR_WB, PR_PI, PR_PLACEC, PR_MI, PR_MBL, PR_PIN, PR_PBL,
    PR_XORG, PR_FILTER, PR_CLIP, PR_BACK, PR_BLEND, PR_OUT, PR_OUTW, PR_OUTS, PR_OUTC, PR_OUTO, PR_TSH, PR_BGCLIP, PR_CLAMP, PR_COLS, PR_COLC, PR_COLW, PR_CRESET, PR_CINC,
    PR_TRANS, PR_TRPROP, PR_TRDUR, PR_TRDEL, PR_TREASE, PR_ANIM, PR_ANAME, PR_ADUR, PR_ADELAY, PR_AITER, PR_ADIR, PR_AFILL, PR_AEASE, PR_ASTATE, PR_ROT, PR_SCL, PR_TRL, PR_RTL, PR_RTR, PR_RBR, PR_RBL, PR_TFILL, PR_BGPX, PR_BGPY, PR_TDC, PR_WSP, PR_BCOL, PR_BSP, PR_JI, PR_JS, PR_PSELF, PR_GAR, PR_TLAY,
    PR_GCS, PR_GCE, PR_GRS, PR_GRE, PR_GFLOW, PR_GAC, PR_GTEMP, PR_GRID,
    PR_BGO, PR_BGB, PR_MASK, PR_MKI, PR_MKP, PR_MKS, PR_MKR, PR_MKC, PR_MKO, PR_BIMG, PR_BIS, PR_BII, PR_BIR, PR_OPOS, PR_IREND,
    PR_BIN, PR_BBL, PR_BINW, PR_BBLW, PR_BINC, PR_BBLC, PR_BINS, PR_BBLS, PR_INSI, PR_INSB, PR_TAL, PR_LSTP, PR_LSTT, PR_CAPS, PR_HYPH, PR_TABS, PR_UOFF, PR_DCOL, PR_TDS, PR_TDT, PR_TDL, PR_ACC, PR_CRULE, PR_CRW, PR_CRS, PR_CRC, PR_QUOT, PR_ZOOM, PR_APP, PR_DIR, PR_TWRAP, PR_CONT, PR_CTYPE, PR_CNAME, PR_OTHER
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
    {"font-family", PR_FF}, {"line-height", PR_LH}, {"text-align", PR_TA}, {"text-decoration", PR_TD}, {"text-decoration-line", PR_TDL}, {"text-transform", PR_TT}, {"white-space", PR_WS},
    {"overflow", PR_OVF}, {"overflow-x", PR_OVF}, {"overflow-y", PR_OVF}, {"opacity", PR_OPAC}, {"visibility", PR_VIS}, {"z-index", PR_Z}, {"top", PR_TOP}, {"right", PR_RIGHT}, {"bottom", PR_BOTTOM},
    {"left", PR_LEFT}, {"inset", PR_INSET}, {"flex", PR_FLEX}, {"flex-direction", PR_FDIR}, {"flex-wrap", PR_FWRAP}, {"flex-flow", PR_FFLOW}, {"flex-grow", PR_GROW}, {"flex-shrink", PR_SHRINK},
    {"flex-basis", PR_BASIS}, {"justify-content", PR_JC}, {"align-items", PR_AI}, {"align-self", PR_AS}, {"align-content", PR_AC}, {"order", PR_ORDER}, {"gap", PR_GAP}, {"grid-gap", PR_GAP},
    {"column-gap", PR_CGAP}, {"row-gap", PR_RGAP}, {"grid-template-columns", PR_GTC}, {"grid-template-rows", PR_GTR}, {"grid-template-areas", PR_GTA}, {"grid-column", PR_GC}, {"grid-row", PR_GR},
    {"grid-area", PR_GA}, {"list-style", PR_LST}, {"list-style-type", PR_LSTT}, {"vertical-align", PR_VA}, {"border-radius", PR_RAD}, {"object-fit", PR_FIT}, {"text-overflow", PR_TO},
    {"box-shadow", PR_SHADOW}, {"transform", PR_TRANSFORM}, {"content", PR_CONTENT}, {"aspect-ratio", PR_RATIO}, {"letter-spacing", PR_LSP}, {"word-spacing", PR_WSP}, {"border-collapse", PR_BCOL}, {"border-spacing", PR_BSP}, {"word-break", PR_WB},
    {"overflow-wrap", PR_WB}, {"word-wrap", PR_WB}, {"place-items", PR_PI}, {"justify-items", PR_JI}, {"justify-self", PR_JS}, {"place-self", PR_PSELF}, {"grid-auto-rows", PR_GAR}, {"grid-auto-columns", PR_GAC}, {"grid-auto-flow", PR_GFLOW}, {"grid-template", PR_GTEMP}, {"grid", PR_GRID},
    {"grid-column-start", PR_GCS}, {"grid-column-end", PR_GCE}, {"grid-row-start", PR_GRS}, {"grid-row-end", PR_GRE}, {"table-layout", PR_TLAY}, {"place-content", PR_PLACEC},
    {"transform-origin", PR_XORG}, {"-webkit-transform", PR_TRANSFORM}, {"-webkit-transform-origin", PR_XORG}, {"filter", PR_FILTER}, {"-webkit-filter", PR_FILTER}, {"clip-path", PR_CLIP}, {"-webkit-clip-path", PR_CLIP},
    {"backdrop-filter", PR_BACK}, {"-webkit-backdrop-filter", PR_BACK}, {"mix-blend-mode", PR_BLEND}, {"outline", PR_OUT}, {"outline-width", PR_OUTW}, {"outline-style", PR_OUTS}, {"outline-color", PR_OUTC},
    {"outline-offset", PR_OUTO}, {"text-shadow", PR_TSH}, {"background-clip", PR_BGCLIP}, {"-webkit-background-clip", PR_BGCLIP}, {"-webkit-line-clamp", PR_CLAMP}, {"line-clamp", PR_CLAMP},
    {"columns", PR_COLS}, {"column-count", PR_COLC}, {"-webkit-column-count", PR_COLC}, {"column-width", PR_COLW}, {"counter-reset", PR_CRESET}, {"counter-increment", PR_CINC},
    {"transition", PR_TRANS}, {"-webkit-transition", PR_TRANS}, {"transition-property", PR_TRPROP}, {"transition-duration", PR_TRDUR}, {"transition-delay", PR_TRDEL}, {"transition-timing-function", PR_TREASE},
    {"animation", PR_ANIM}, {"-webkit-animation", PR_ANIM}, {"animation-name", PR_ANAME}, {"animation-duration", PR_ADUR}, {"animation-delay", PR_ADELAY}, {"animation-iteration-count", PR_AITER},
    {"animation-direction", PR_ADIR}, {"animation-fill-mode", PR_AFILL}, {"animation-timing-function", PR_AEASE}, {"animation-play-state", PR_ASTATE}, {"rotate", PR_ROT}, {"scale", PR_SCL}, {"translate", PR_TRL},
    {"border-top-left-radius", PR_RTL}, {"border-top-right-radius", PR_RTR}, {"border-bottom-right-radius", PR_RBR}, {"border-bottom-left-radius", PR_RBL}, {"-webkit-border-radius", PR_RAD}, {"-webkit-box-shadow", PR_SHADOW},
    {"-webkit-text-fill-color", PR_COLOR}, {"background-position-x", PR_BGPX}, {"background-position-y", PR_BGPY}, {"word-wrap", PR_WB}, {"inset-inline-start", PR_LEFT}, {"inset-inline-end", PR_RIGHT},
    {"-webkit-box-flex", PR_GROW}, {"-webkit-flex", PR_FLEX}, {"-webkit-justify-content", PR_JC}, {"-webkit-align-items", PR_AI}, {"-webkit-flex-direction", PR_FDIR}, {"inline-size", PR_WIDTH}, {"block-size", PR_HEIGHT},
    {"background-origin", PR_BGO}, {"-webkit-background-origin", PR_BGO}, {"-webkit-background-size", PR_BGS}, {"background-blend-mode", PR_BGB}, {"mask", PR_MASK}, {"-webkit-mask", PR_MASK}, {"mask-image", PR_MKI}, {"-webkit-mask-image", PR_MKI},
    {"mask-position", PR_MKP}, {"-webkit-mask-position", PR_MKP}, {"mask-size", PR_MKS}, {"-webkit-mask-size", PR_MKS}, {"mask-repeat", PR_MKR}, {"-webkit-mask-repeat", PR_MKR}, {"mask-clip", PR_MKC}, {"-webkit-mask-clip", PR_MKC},
    {"mask-origin", PR_MKO}, {"-webkit-mask-origin", PR_MKO}, {"border-image", PR_BIMG}, {"-webkit-border-image", PR_BIMG}, {"border-image-source", PR_BIS}, {"border-image-slice", PR_BII}, {"border-image-repeat", PR_BIR},
    {"object-position", PR_OPOS}, {"image-rendering", PR_IREND},
    {"border-inline", PR_BIN}, {"border-block", PR_BBL}, {"border-inline-start", PR_BL}, {"border-inline-end", PR_BR}, {"border-block-start", PR_BT}, {"border-block-end", PR_BB},
    {"border-inline-width", PR_BINW}, {"border-block-width", PR_BBLW}, {"border-inline-color", PR_BINC}, {"border-block-color", PR_BBLC}, {"border-inline-style", PR_BINS}, {"border-block-style", PR_BBLS},
    {"border-inline-start-width", PR_BLW}, {"border-inline-end-width", PR_BRW}, {"border-block-start-width", PR_BTW}, {"border-block-end-width", PR_BBW},
    {"border-inline-start-color", PR_BLC}, {"border-inline-end-color", PR_BRC}, {"border-block-start-color", PR_BTC}, {"border-block-end-color", PR_BBC},
    {"border-inline-start-style", PR_BLS}, {"border-inline-end-style", PR_BRS}, {"border-block-start-style", PR_BTS}, {"border-block-end-style", PR_BBS},
    {"border-start-start-radius", PR_RTL}, {"border-start-end-radius", PR_RTR}, {"border-end-end-radius", PR_RBR}, {"border-end-start-radius", PR_RBL},
    {"-webkit-border-top-left-radius", PR_RTL}, {"-webkit-border-top-right-radius", PR_RTR}, {"-webkit-border-bottom-right-radius", PR_RBR}, {"-webkit-border-bottom-left-radius", PR_RBL},
    {"text-align-last", PR_TAL}, {"list-style-position", PR_LSTP}, {"caption-side", PR_CAPS}, {"hyphens", PR_HYPH}, {"-webkit-hyphens", PR_HYPH}, {"tab-size", PR_TABS}, {"-moz-tab-size", PR_TABS}, {"text-underline-offset", PR_UOFF},
    {"text-decoration-color", PR_DCOL}, {"-webkit-text-decoration-color", PR_DCOL}, {"text-decoration-style", PR_TDS}, {"text-decoration-thickness", PR_TDT}, {"accent-color", PR_ACC}, {"column-rule", PR_CRULE}, {"column-rule-width", PR_CRW}, {"column-rule-style", PR_CRS}, {"column-rule-color", PR_CRC}, {"quotes", PR_QUOT},
    {"zoom", PR_ZOOM}, {"appearance", PR_APP}, {"-webkit-appearance", PR_APP}, {"direction", PR_DIR}, {"text-wrap", PR_TWRAP}, {"text-wrap-style", PR_TWRAP}, {"container", PR_CONT}, {"container-type", PR_CTYPE}, {"container-name", PR_CNAME}, {"inset-inline", PR_INSI}, {"inset-block", PR_INSB}, {"inset-block-start", PR_TOP}, {"inset-block-end", PR_BOTTOM}, {"padding-block-start", PR_PT}, {"padding-block-end", PR_PB},
    {"min-inline-size", PR_MINW}, {"max-inline-size", PR_MAXW}, {"min-block-size", PR_MINH}, {"max-block-size", PR_MAXH}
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
        const char *semi = css_until(s, e, s[0] == '-' && s[1] == '-' ? ";" : ";{"), *c = s;
        if (semi < e && *semi == '{') { s = css_until(semi + 1, e, "}") + 1; continue; }      /* a rule inside: see nested() */
        while (c < semi && *c != ':') ++c;
        const char* ne = c;
        while (ne > s && is_sp((u8)ne[-1])) --ne;
        if (c < semi && ne > s)
        {
            int id = PR_NONE, imp = 0;
            if (ne - s > 2 && s[0] == '-' && s[1] == '-') id = PR_VAR;
            else for (unsigned i = 0; i < sizeof(g_props) / sizeof(g_props[0]); ++i)
                if (ieqn(s, (int)(ne - s), g_props[i].n)) { id = g_props[i].id; break; }
            if (id == PR_ZOOM) p->hasZoom = 1;
            if (!id && low(*s) >= 'a' - 0 && low(*s) <= 'z') id = PR_OTHER;
            if (!id && s[0] == '-' && ne - s > 3) id = PR_OTHER;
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
                d->name = name_of(p, s, (int)(ne - s), id != PR_VAR);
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

static int in_list_n(const char* s, int n, const char* list) { char b[40]; int i = 0; for (; i < n && i < 39; ++i) b[i] = (char)low((u8)s[i]); b[i] = 0; return in_list(b, list); }
static COMP* parse_selector(WL_PAGE* p, const char* s, const char* e, int* spec, u8* pseudo, int depth)
{
    COMP* cur = 0; char comb = 0; int rel = depth & 256;       /* inside of :has(): starts at the element itself */
    depth &= 255;
    *spec = 0; *pseudo = 0;
    if (rel)
    {
        s = css_skip(s, e);
        comb = s < e && (*s == '>' || *s == '+' || *s == '~') ? *s++ : ' ';
        cur = (COMP*)chunk_alloc(&p->sheetMem, sizeof(COMP));
        if (!cur || !(cur->s = (SIMPLE*)chunk_alloc(&p->sheetMem, sizeof(SIMPLE)))) return 0;
        cur->n = 1; cur->s[0].kind = S_SCOPE;
    }
    if (depth > 6) return 0;
    const char* from = s;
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
                if (b == a && *a != '*' && *a != '|') p->badSel = 1;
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
                    if (qt && c < end) ++c;
                    c = css_skip(c, end);
                    if (c < end && low(*c) == 'i') q->n = 1;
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
            else if (PS("marker") || PS("-webkit-details-marker")) { *pseudo = PS("marker") ? 4 : 6; --n; }
            else if (PS("first-letter")) { *pseudo = 5; --n; p->hasLetter = 1; }
            else if (PS("first-child")) q->kind = S_FIRST;
            else if (PS("last-child")) q->kind = S_LAST;
            else if (PS("only-child")) q->kind = S_ONLY;
            else if (PS("empty")) q->kind = S_EMPTY;
            else if (PS("checked")) q->kind = S_CHECKED;
            else if (PS("scope")) q->kind = S_SCOPE;
            else if (PS("placeholder") || PS("-webkit-input-placeholder")) { *pseudo = 3; --n; }
            else if (PS("required") || PS("optional")) { q->kind = S_FORM; q->n = PS("required") ? 1 : 2; }
            else if (PS("read-only") || PS("read-write")) { q->kind = S_FORM; q->n = PS("read-only") ? 3 : 4; }
            else if (PS("placeholder-shown")) { q->kind = S_FORM; q->n = 5; p->hasFocus = 1; }
            else if (PS("valid") || PS("invalid")) { q->kind = S_FORM; q->n = PS("valid") ? 6 : 7; }
            else if (PS("target")) { q->kind = S_FORM; q->n = 8; }
            else if (PS("open")) { q->kind = S_FORM; q->n = 9; }
            else if (PS("popover-open")) { q->kind = S_FORM; q->n = 10; }
            else if (PS("modal")) { q->kind = S_FORM; q->n = 11; }
            else if (PS("defined") || PS("-webkit-any-link")) { if (PS("defined")) --n; else q->kind = S_LINK; }
            else if (PS("only-of-type")) { q->kind = S_FORM; q->n = 12; }
            else if (arg && PS("lang")) { q->kind = S_FORM; q->n = 13; while (arg < argE && (is_sp((u8)*arg) || *arg == '"')) ++arg; q->b = pstr(&p->sheetMem, arg, (int)(argE - arg) - (argE > arg && argE[-1] == '"')); }
            else if (arg && PS("nth-last-of-type")) { q->kind = S_NTHLASTTYPE; nth_arg(arg, (int)(argE - arg), &q->n, &q->m); }
            else if (PS("in-range") || PS("out-of-range")) { q->kind = S_FORM; q->n = PS("in-range") ? 15 : 16; }
            else if (PS("disabled")) q->kind = S_DISABLED;
            else if (PS("root")) q->kind = S_ROOT;
            else if (PS("link") || PS("any-link")) q->kind = S_LINK;
            else if (PS("enabled")) { q->kind = S_FORM; q->n = 14; }
            else if (PS("first-of-type")) { q->kind = S_NTHTYPE; q->m = 1; }
            else if (PS("last-of-type")) q->kind = S_LASTTYPE;
            else if (arg && (PS("nth-child") || PS("nth-last-child") || PS("nth-of-type")))
            { q->kind = PS("nth-child") ? S_NTH : PS("nth-of-type") ? S_NTHTYPE : S_NTHLAST; nth_arg(arg, (int)(argE - arg), &q->n, &q->m);
                /* "2 of .x": counts only what fits the list behind "of" */
                for (const char* f = arg; q->kind != S_NTHTYPE && f + 3 < argE; ++f)
                    if (is_sp((u8)f[0]) && ieqn(f + 1, 2, "of") && (is_sp((u8)f[3]) || f[3] == '.' || f[3] == '#'))
                    {
                        for (f += 3; f < argE; ) { int ss; u8 px; const char* c = css_until(f, argE, ","); COMP* one = parse_selector(p, f, c, &ss, &px, depth + 1); if (one) { one->alt = q->list; q->list = one; } f = c + 1; }
                        break;
                    }
            }
            else if (arg && (PS("not") || PS("is") || PS("where") || PS("has") || PS("-webkit-any") || PS("matches")))
            {
                int best = 0, ss; u8 px;
                q->kind = PS("not") ? S_NOT : PS("has") ? S_HAS : S_IS;
                while (arg < argE)
                {
                    const char* c = css_until(arg, argE, ",");
                    COMP* one = parse_selector(p, arg, c, &ss, &px, (depth + 1) | (PS("has") ? 256 : 0));
                    if (one) { one->alt = q->list; q->list = one; best = maxi(best, ss); }
                    arg = c + 1;
                }
                *spec += (PS("where") ? 0 : best) - 100;
            }
            else if (PS("hover")) q->kind = S_HOVER;
            else if (PS("focus") || PS("focus-visible")) { q->kind = S_FOCUS; p->hasFocus = 1; }
            else if (PS("focus-within")) { q->kind = S_FOCUSIN; p->hasFocus = 1; }
            else
            {
                q->kind = S_NEVER;
                if (an && !(a - 2 >= from && a[-2] == ':') && !in_list_n(a, an, "active visited target-within indeterminate default in-range out-of-range user-valid user-invalid fullscreen -webkit-full-screen autofill -webkit-autofill first-line first-letter paused playing current past future local-link picture-in-picture host host-context slotted part dir state active-view-transition nth-col before after"))  p->badSel = 1;
            }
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
static int media_ok(WL_PAGE* p, const char* s, const char* e);
static int media_cond(WL_PAGE* p, const char* a, const char* end)
{
    const char* v = a;
    if (*a == '(' || starts(a, "not ") || starts(a, "not(")) return media_ok(p, a, end);
    if (is_digit(*a) || *a == '.')          /* 400px <= width [<= 800px] */
    {
        const char *q = a, *z = a; float lo = css_num(&q), hi = 0; int down = 0, two = 0;
        if (starts(q, "em") || starts(q, "rem")) lo *= 16;
        while (z < end && *z != '<' && *z != '>') ++z;
        down = z < end && *z == '>';
        int s1 = z + 1 < end && z[1] != '=', s2 = 0;
        while (z < end && (*z == '<' || *z == '>' || *z == '=' || is_sp((u8)*z))) ++z;
        float x = starts(z, "height") || starts(z, "block-size") ? (float)p->viewH / p->zoom : (float)p->width / p->zoom;
        while (z < end && *z != '<' && *z != '>') ++z;
        s2 = z + 1 < end && z[1] != '=';
        while (z < end && (*z == '<' || *z == '>' || *z == '=' || is_sp((u8)*z))) { ++z; two = 1; }
        if (two) { hi = css_num(&z); if (starts(z, "em") || starts(z, "rem")) hi *= 16; }
        if ((s1 && x == lo) || (two && s2 && x == hi)) return 0;
        return down ? x <= lo && (!two || x >= hi) : x >= lo && (!two || x <= hi);
    }
    while (v < end && *v != ':' && *v != '<' && *v != '>') ++v;
    int gt = v < end && *v == '>', lt = v < end && *v == '<';
    int strict = (gt || lt) && v[1] != '=';
    const char* w = v < end ? css_skip(v + 1 + ((gt || lt) && v[1] == '='), end) : end;
    float n = w < end ? css_num(&w) : 0;
    if (starts(w, "em") || starts(w, "rem")) n *= 16;
    float vw = (float)p->width / p->zoom, vh = (float)p->viewH / p->zoom;
    if (starts(a, "min-inline-size")) return vw >= n;
    if (starts(a, "max-inline-size")) return vw <= n;
    if (starts(a, "min-block-size")) return vh >= n;
    if (starts(a, "max-block-size")) return vh <= n;
    if (starts(a, "min-width")) return vw >= n;
    if (starts(a, "max-width")) return vw <= n;
    if (starts(a, "min-height")) return vh >= n;
    if (starts(a, "max-height")) return vh <= n;
    if (starts(a, "width") || starts(a, "inline-size")) return strict && vw == n ? 0 : gt ? vw >= n : lt ? vw <= n : v >= end || vw == n;
    if (starts(a, "height") || starts(a, "block-size")) return strict && vh == n ? 0 : gt ? vh >= n : lt ? vh <= n : v >= end || vh == n;
    if (starts(a, "min-resolution") || starts(a, "-webkit-min-device-pixel-ratio")) return n <= (find_i(w, "dpi") && find_i(w, "dpi") < end ? 96 : 1);
    if (starts(a, "max-resolution") || starts(a, "-webkit-max-device-pixel-ratio")) return n >= (find_i(w, "dpi") && find_i(w, "dpi") < end ? 96 : 1);
    if (starts(a, "min-device-width")) return vw >= n;
    if (starts(a, "max-device-width")) return vw <= n;
    if (starts(a, "min-aspect-ratio") || starts(a, "max-aspect-ratio")) { while (w < end && (is_sp((u8)*w) || *w == '/')) ++w; float d = w < end ? css_num(&w) : 1; if (d <= 0) d = 1; return a[1] == 'i' ? vw * d >= n * vh : vw * d <= n * vh; }
    if (starts(a, "prefers-") || starts(a, "forced-colors") || starts(a, "inverted-colors")) if (!starts(a, "prefers-color-scheme")) return has_in(a, end, "no-preference") || has_in(v, end, "none");
    if (starts(a, "display-mode")) return has_in(a, end, "browser");
    if (starts(a, "scripting") || starts(a, "update")) return has_in(a, end, "enabled") || has_in(a, end, "fast");
    if (starts(a, "color") || starts(a, "min-color")) return !starts(a, "color-gamut") || has_in(a, end, "srgb");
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
        const char* c = css_until(s, e, ","); int ok = 1, neg = 0, was = 0;
        for (const char* q = css_skip(s, c); q < c; q = css_skip(q, c))
        {
            const char* a = q;
            if (*q == '(') { q = css_until(q + 1, c, ")"); if (!media_cond(p, css_skip(a + 1, q), q)) ok = 0; if (q < c) ++q; continue; }
            while (q < c && !is_sp((u8)*q) && *q != '(') ++q;
            if (ieqn(a, (int)(q - a), "not")) neg = 1;
            else if (ieqn(a, (int)(q - a), "or")) { was |= ok != neg; ok = 1; neg = 0; }
            else if (ieqn(a, (int)(q - a), "print") || ieqn(a, (int)(q - a), "speech")) ok = 0;
        }
        if (was || ok != neg) return 1;
        s = c + 1;
    }
    return 0;
}

#define UA_SPEC    (-1000000000)
#define LAYER_SPEC (-500000000)
/* What this engine knows, for @supports and CSS.supports(). s: "name: value" */
static int css_known(const char* s, const char* e)
{
    const char *c = s, *v; int id = 0;
    while (c < e && *c != ':') ++c;
    int n = (int)(c - s);
    while (n && is_sp((u8)s[n - 1])) --n;
    v = c < e ? css_skip(c + 1, e) : e;
    while (e > v && is_sp((u8)e[-1])) --e;
    if (n > 2 && s[0] == '-' && s[1] == '-') return 1;
    for (unsigned i = 0; i < sizeof(g_props) / sizeof(g_props[0]) && !id; ++i) if (ieqn(s, n, g_props[i].n)) id = g_props[i].id;
    if (v >= e || has_in(v, e, "-apple-") || starts(v, "-moz-") || starts(v, "-ms-")) return 0;
    if (in_list_n(v, (int)(e - v), "inherit initial unset revert revert-layer")) return id != 0;
    if (id == PR_DISPLAY) return in_list_n(v, (int)(e - v), "none inline block inline-block flex inline-flex grid inline-grid table table-row table-cell table-row-group contents list-item flow-root -webkit-box -webkit-flex");
    if (id == PR_POSITION) return in_list_n(v, (int)(e - v), "static relative absolute fixed sticky -webkit-sticky");
    if (id == PR_WIDTH || id == PR_HEIGHT || (id >= PR_MINW && id <= PR_MAXH)) return is_digit(*v) || *v == '.' || in_list_n(v, (int)(e - v), "auto none fit-content max-content min-content") || find_i(v, "(") || *v == '0';
    if (id == PR_GTC || id == PR_GTR) return !has_in(v, e, "masonry");
    return id || in_list_n(s, n, "cursor pointer-events user-select -webkit-user-select appearance -webkit-appearance scroll-behavior will-change object-position overscroll-behavior resize touch-action caret-color accent-color fill stroke text-rendering "
        "-webkit-font-smoothing -webkit-tap-highlight-color -webkit-overflow-scrolling direction unicode-bidi font-variant font-feature-settings font-display color-scheme isolation contain content-visibility -webkit-box-orient");
}
static int css_supports(WL_PAGE* p, const char* s, const char* e, int depth)
{
    int ok = -1, neg = 0, op = 0;
    if (depth > 8) return 0;
    while ((s = css_skip(s, e)) < e)
    {
        int one; const char* q;
        if (starts(s, "not") && !is_name((u8)s[3])) { neg = 1; s += 3; continue; }
        if (starts(s, "and") && !is_name((u8)s[3])) { op = 1; s += 3; continue; }
        if (starts(s, "or") && !is_name((u8)s[2])) { op = 2; s += 2; continue; }
        if (*s == '(')
        {
            q = css_until(s + 1, e, ")"); const char* a = css_skip(s + 1, q);
            one = *a == '(' || (starts(a, "not") && !is_name((u8)a[3])) || starts(a, "selector(") ? css_supports(p, a, q, depth + 1) : css_known(a, q);
        }
        else
        {
            const char* b = s;
            while (b < e && *b != '(') ++b;
            if (b >= e) return 0;
            q = css_until(b + 1, e, ")"); one = 0;
            if (starts(s, "selector(")) { int sp; u8 ps; p->badSel = 0; one = parse_selector(p, b + 1, q, &sp, &ps, 0) && !p->badSel; }
        }
        s = q + 1;
        if (neg) one = !one;
        neg = 0;
        ok = ok < 0 ? one : op == 2 ? ok || one : ok && one;
    }
    return ok > 0;
}

/* The address in "@import url(x.css) ..."; returns what follows */
static const char* import_url(const char* s, const char* e, char* out, int cap)
{
    int n = 0, fn = 0; char q = 0;
    s = css_skip(s, e);
    if (starts(s, "url(")) { s += 4; fn = 1; while (s < e && is_sp((u8)*s)) ++s; }
    if (s < e && (*s == '"' || *s == '\'')) q = *s++;
    if (!fn && !q) return 0;
    while (s < e && (q ? *s != q : *s != ')' && !is_sp((u8)*s)) && n < cap - 1) out[n++] = *s++;
    out[n] = 0;
    while (fn && s < e && *s != ')') ++s;
    return n ? s < e ? s + 1 : e : 0;
}
/* Rules inside of a rule. They are written out: "& b" in "a { }" becomes ":is(a) b", and "@media { x: y }" a rule for a */
static void parse_sheet(WL_PAGE* p, const char* s, const char* e, int origin, int depth);
static void nested(WL_PAGE* p, const char* sel, int sn, const char* s, const char* e, int origin, int depth)
{
    while ((s = css_skip(s, e)) < e)
    {
        const char* semi = css_until(s, e, s[0] == '-' && s[1] == '-' ? ";" : ";{");
        if (semi >= e || *semi == ';') { s = semi + 1; continue; }
        const char* end = css_until(semi + 1, e, "}"); int hn = (int)(semi - s), bn = (int)(end - semi - 1), cap, o = 0, amps = 0, parts = 1;
        for (const char* q = s; q < semi; ++q) { amps += *q == '&'; parts += *q == ','; }
        cap = hn + bn + (amps + parts + 1) * (sn + 8) + 16;
        char* b = (char*)chunk_alloc(&p->sheetMem, (unsigned)cap);
        if (!b || cap > 400000) return;
        if (*s == '@') { memcpy(b, s, (unsigned)hn); o = hn; b[o++] = '{'; memcpy(b + o, sel, (unsigned)sn); o += sn; }
        else
            for (const char* q = s; q < semi; )
            {
                const char *c = css_until(q, semi, ","), *a = css_skip(q, c); int amp = 0;
                for (const char* z = a; z < c; ++z) amp += *z == '&';
                if (!amp) { memcpy(b + o, ":is(", 4); o += 4; memcpy(b + o, sel, (unsigned)sn); o += sn; b[o++] = ')'; b[o++] = ' '; }
                for (; a < c; ++a) if (*a == '&') { memcpy(b + o, ":is(", 4); o += 4; memcpy(b + o, sel, (unsigned)sn); o += sn; b[o++] = ')'; } else b[o++] = *a;
                if (c < semi) b[o++] = ',';
                q = c + 1;
            }
        b[o++] = '{'; memcpy(b + o, semi + 1, (unsigned)bn); o += bn; b[o++] = '}';
        if (*s == '@') b[o++] = '}';
        parse_sheet(p, b, b + o, origin, depth + 1);
        s = end + 1;
    }
}
/* Number of a cascade layer; the ones that come later win, and rules outside of layers win over all of them */
static int layer_of(WL_PAGE* p, const char* s, const char* e)
{
    char b[96]; int n = 0;
    while (e > s && is_sp((u8)e[-1])) --e;
    if (p->layer) n = snprintf(b, sizeof(b), "%s.", p->layers[p->layer - 1]);
    if (n > 90) n = 90;
    while (s < e && n < 95) b[n++] = *s++;
    b[n] = 0;
    const char* k = nm(p, b);
    if (e > s || b[0]) for (int i = 0; i < p->nlayer; ++i) if (p->layers[i] == k && k[0] && k[slen(k) - 1] != '.') return i + 1;
    if (p->nlayer >= MAXLAYER) return MAXLAYER;
    p->layers[p->nlayer++] = k;
    return p->nlayer;
}

/* @import: the sheet was registered when this one came, see imports_of() */
static void import_sheet(WL_PAGE* p, const char* s, const char* e, int origin, int depth)
{
    char u[1200]; const char *q = import_url(s, e, u, sizeof(u)), *z; int keep = p->layer, use = 1, i = 0;
    if (!q || p->impDepth > 6) return;
    q = css_skip(q, e);
    if (starts(q, "layer"))
    {
        q += 5; z = q;
        if (q < e && *q == '(') { z = css_until(q + 1, e, ")"); p->layer = layer_of(p, css_skip(q + 1, z), z); q = z < e ? z + 1 : e; } else p->layer = layer_of(p, "-import-", "-import-" + 8);
        q = css_skip(q, e);
    }
    if (starts(q, "supports(")) { z = css_until(q + 9, e, ")"); use = has_in(q + 9, z, ":") && *css_skip(q + 9, z) != '(' && !starts(css_skip(q + 9, z), "not") ? css_known(css_skip(q + 9, z), z) : css_supports(p, q + 9, z, 0); q = css_skip(z < e ? z + 1 : e, e); }
    if (use && q < e) use = media_ok(p, q, e);
    while (i < p->nsheet && !(p->sheetUrl[i] && ieq(p->sheetUrl[i], u))) ++i;
    if (use && i < p->nsheet && p->sheetText[i]) { const char* t = p->sheetText[i]; ++p->impDepth; parse_sheet(p, t, t + slen(t), origin, depth > 0 ? depth : 0); --p->impDepth; }
    p->layer = keep;
}
/* @scope (a) to (b) { c { } } becomes ":is(a) c" without what lies in b */
static void scope_rules(WL_PAGE* p, const char* h, const char* he, const char* s, const char* e, int origin, int depth)
{
    const char *A = 0, *B = 0, *z; int an = 0, bn = 0;
    if (h < he && *h == '(') { z = css_until(h + 1, he, ")"); A = h + 1; an = (int)(z - A); h = css_skip(z < he ? z + 1 : he, he); }
    if (starts(h, "to")) { while (h < he && *h != '(') ++h; if (h < he) { z = css_until(h + 1, he, ")"); B = h + 1; bn = (int)(z - B); } }
    if (!A || an > 2000 || bn > 2000) { parse_sheet(p, s, e, origin, depth + 1); return; }
    while ((s = css_skip(s, e)) < e)
    {
        const char* semi = css_until(s, e, ";{");
        if (semi >= e || *semi == ';') { s = semi + 1; continue; }
        const char* end = css_until(semi + 1, e, "}"); int parts = 1, amps = 0, o = 0, cap;
        for (const char* q = s; q < semi; ++q) { parts += *q == ','; amps += *q == '&' || *q == ':'; }
        cap = (int)(end - s) * 2 + (parts * 6 + amps) * (an + bn + 32) + 200;
        char* b = cap < 400000 ? (char*)chunk_alloc(&p->sheetMem, (unsigned)cap) : 0;
        if (!b) return;
        #define OUT(t, n) do { int n_ = (int)(n); memcpy(b + o, (t), (unsigned)n_); o += n_; } while (0)
        #define ISA() do { OUT(":is(", 4); OUT(A, an); OUT(")", 1); } while (0)
        if (*s == '@') { OUT(s, semi - s); OUT("{@scope (", 9); OUT(A, an); OUT(")", 1); if (B) { OUT(" to (", 5); OUT(B, bn); OUT(")", 1); } OUT("{", 1); OUT(semi + 1, end - semi - 1); OUT("}}", 2); }
        else
        {
            for (const char* q = s; q < semi; )
            {
                const char *c = css_until(q, semi, ","), *a = css_skip(q, c), *x = c, *pe; int own = has_in(a, c, ":scope") || has_in(a, c, "&");
                while (x > a && is_sp((u8)x[-1])) --x;
                for (pe = a; pe + 1 < x && !(pe[0] == ':' && pe[1] == ':'); ++pe) {}
                if (pe + 1 >= x) pe = x;
                if (!own) { ISA(); OUT(" ", 1); }
                for (const char* y = a; y < pe; ) if (*y == '&') { ISA(); ++y; } else if (starts(y, ":scope") && y + 6 <= pe) { ISA(); y += 6; } else b[o++] = *y++;
                if (B) { OUT(":not(", 5); ISA(); OUT(" :is(", 5); OUT(B, bn); OUT(")):not(", 7); ISA(); OUT(" :is(", 5); OUT(B, bn); OUT(") *)", 4); }
                OUT(pe, x - pe);
                if (!own && pe == x) { OUT(",", 1); ISA(); OUT(":is(", 4); OUT(a, x - a); OUT(")", 1); }
                if (c < semi) b[o++] = ',';
                q = c + 1;
            }
            OUT(semi, end - semi); b[o++] = '}';
        }
        #undef OUT
        #undef ISA
        parse_sheet(p, b, b + o, origin, depth + 1);
        s = end + 1;
    }
}

static void parse_sheet(WL_PAGE* p, const char* s, const char* e, int origin, int depth)
{
    if (depth > 12) return;
    while ((s = css_skip(s, e)) < e)
    {
        if (*s == '}' || *s == ';') { ++s; continue; }
        if (starts(s, "<!--")) { s += 4; continue; }
        if (starts(s, "-->")) { s += 3; continue; }
        const char *open = css_until(s, e, "{;"), *tail = 0; int tailN = 0;
        if (open >= e || *open == ';')
        {
            if (starts(s, "@import")) import_sheet(p, s + 7, open, origin, depth);
            if (starts(s, "@layer")) for (s += 6; s < open; ) { const char *c = css_until(s, open, ","), *a = css_skip(s, c); if (a < c) layer_of(p, a, c); s = c + 1; }
            s = open + 1; continue;
        }
        const char* end = css_until(open + 1, e, "}");
        if (*s == '@')
        {
            int use = 0;
            if (starts(s, "@media")) { const char* q = css_skip(s + 6, open); use = q == open || media_ok(p, q, open); }
            else if (starts(s, "@supports")) use = css_supports(p, s + 9, open, 0);
            else if (starts(s, "@container"))
            {
                const char *q = css_skip(s + 10, open), *z = q; CQ* k = (CQ*)chunk_alloc(&p->sheetMem, sizeof(CQ)); CQ* keep = p->cq;
                while (z < open && *z != '(' && !is_sp((u8)*z)) ++z;
                if (k)
                {
                    k->up = p->cq; k->name = z > q && !ieqn(q, (int)(z - q), "not") && *z != '(' ? name_of(p, q, (int)(z - q), 0) : 0;
                    if (!k->name && z > q && !starts(q, "not") && !starts(q, "style(") && !starts(q, "scroll-state(")) { k->name = name_of(p, q, (int)(z - q), 0); }
                    if (k->name) q = css_skip(z, open);
                    k->a = pstr(&p->sheetMem, q, (int)(open - q)); k->e = k->a ? k->a + (open - q) : 0;
                    p->cq = k; p->hasCq = 1;
                    if (depth < 12 && k->a) parse_sheet(p, open + 1, end, origin, depth + 1);
                    p->cq = keep;
                }
            }
            else if (starts(s, "@scope")) scope_rules(p, css_skip(s + 6, open), open, open + 1, end, origin, depth);
            else if (starts(s, "@property"))
            {
                const char *q = css_skip(s + 9, open), *z = q; PROP* k = (PROP*)chunk_alloc(&p->sheetMem, sizeof(PROP));
                while (z < open && !is_sp((u8)*z)) ++z;
                if (k)
                {
                    k->name = name_of(p, q, (int)(z - q), 0); k->inh = 1; k->next = p->props; p->props = k;
                    for (DECL* d = parse_decls(p, &p->sheetMem, open + 1, end); d; d = d->next) if (ieq(d->name, "initial-value")) k->val = d->val; else if (ieq(d->name, "inherits")) k->inh = !starts(d->val, "false");
                }
            }
            else if (starts(s, "@starting-style")) use = 0;
            else if (starts(s, "@keyframes") || starts(s, "@-webkit-keyframes"))
            {
                const char *q = css_skip(s + (s[1] == '-' ? 18 : 10), open), *z = q; KEYS* k = (KEYS*)chunk_alloc(&p->sheetMem, sizeof(KEYS)); KEYSTEP** to = k ? &k->step : 0;
                if (*q == '"' || *q == '\'') z = ++q;
                while (z < open && is_name((u8)*z)) ++z;
                if (k) { k->name = name_of(p, q, (int)(z - q), 0); k->next = p->keys; p->keys = k; }
                for (q = open + 1; to && (q = css_skip(q, end)) < end; )
                {
                    const char *o2 = css_until(q, end, "{"), *e2 = o2 < end ? css_until(o2 + 1, end, "}") : end; DECL* d = o2 < end ? parse_decls(p, &p->sheetMem, o2 + 1, e2) : 0;
                    while (d && q < o2)
                    {
                        const char *c = css_until(q, o2, ","), *a = css_skip(q, c); KEYSTEP* st = (KEYSTEP*)chunk_alloc(&p->sheetMem, sizeof(KEYSTEP));
                        if (!st) break;
                        st->at = starts(a, "from") ? 0 : starts(a, "to") ? 1 : css_num(&a) / 100; st->decl = d;
                        *to = st; to = &st->next; q = c + 1;
                    }
                    q = e2 + 1;
                }
            }
            else if (starts(s, "@font-face")) parse_face(p, open + 1, end);
            else if (starts(s, "@layer"))
            {
                const char* q = css_skip(s + 6, open); int keep = p->layer;
                p->layer = layer_of(p, q, open);
                if (depth < 12) parse_sheet(p, open + 1, end, origin, depth + 1);
                p->layer = keep;
            }
            if (use && depth < 12) parse_sheet(p, open + 1, end, origin, depth + 1);
            s = end + 1;
            continue;
        }
        DECL* d = parse_decls(p, &p->sheetMem, open + 1, end);
        if (css_until(open + 1, end, "{") < end)
        {
            const char *a = css_skip(s, open), *b = open;
            while (b > a && is_sp((u8)b[-1])) --b;
            tail = a; tailN = (int)(b - a);
        }
        else tail = 0;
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
                r->sel = sel; r->decl = d; r->spec = mini(spec, 1999999) + origin + (p->layer && !origin ? LAYER_SPEC + p->layer * 2000000 : 0); r->order = p->nrule++; r->pseudo = pse; r->cq = p->cq;
                const char* key = 0; int rank = 0;      /* filed under its id, class or tag */
                for (int i = 0; i < sel->n; ++i)
                {
                    int k = sel->s[i].kind == S_ID ? 3 : sel->s[i].kind == S_CLASS ? 2 : sel->s[i].kind == S_TAG ? 1 : 0;
                    if (k > rank) { rank = k; key = sel->s[i].a; }
                }
                r->key = key; r->nneed = 0;
                for (const COMP* c1 = sel; c1->left && r->nneed < 4; c1 = c1->left)
                {
                    if (c1->comb == '+' || c1->comb == '~') continue;
                    for (int i = 0; i < c1->left->n && r->nneed < 4; ++i) { const SIMPLE* q = &c1->left->s[i]; if (q->kind == S_ID || q->kind == S_CLASS || q->kind == S_TAG) r->need[r->nneed++] = around_bit(q->a); }
                }
                RULE** at = key ? &p->bucket[hash_ptr(key)] : &p->any;
                r->next = *at; *at = r;
            }
            s = c + 1;
        }
        if (tail && tailN < 20000) nested(p, tail, tailN, open + 1, end, origin, depth);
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
    if (s->n)                   /* [type=text i] */
    {
        for (int j = 0; j + bn <= vn; ++j)
        {
            char z = v[j + bn];
            if (ieqn(v + j, bn, s->b) && (s->op == '=' ? vn == bn : bn && (s->op == '^' ? !j : s->op == '$' ? j + bn == vn : s->op == '*' || (s->op == '|' && !j && (!z || z == '-')) ||
                (s->op == '~' && (!j || is_sp((u8)v[j - 1])) && (!z || is_sp((u8)z)))))) return 1;
        }
        return 0;
    }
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
static int in_node(const NODE* n, const NODE* top);
static int of_list(WL_PAGE* p, const NODE* n, const COMP* list) { if (!list) return 1; for (; list; list = list->alt) if (match(p, n, list)) return 1; return 0; }
static int has_match(WL_PAGE* p, const NODE* n, const COMP* list, int depth)
{
    if (!depth)
    {
        const NODE* keep = p->scope; int sib = 0, r = 0;
        p->scope = n;
        for (const COMP *a = list, *c; a; a = a->alt) { for (c = a; c->left && c->left->left; c = c->left) {} sib |= c->comb == '+' || c->comb == '~'; }
        r = has_match(p, n, list, 1);
        if (sib) for (const NODE* q = next_el(n); q && !r; q = next_el(q)) { for (const COMP* a = list; a && !r; a = a->alt) r = match(p, q, a); if (!r) r = has_match(p, q, list, 1); }
        p->scope = keep;
        return r;
    }
    if (depth < 60) for (const NODE* q = n->first; q; q = q->next)
        if (q->tag && !q->synth) { for (const COMP* a = list; a; a = a->alt) if (match(p, q, a)) return 1; if (has_match(p, q, list, depth + 1)) return 1; }
    return 0;
}
static int valid_ctl(WL_PAGE* p, const NODE* n)
{
    const CTL* c = n->ctl ? &p->ctl[n->ctl - 1] : 0; const char *t = attr_of(n, "type"), *v; int l;
    if (tag_is(n, "form") || tag_is(n, "fieldset")) { for (int i = 0; i < p->nctl; ++i) if (p->ctl[i].node && in_node(p->ctl[i].node, n) && p->ctl[i].node != n && !valid_ctl(p, p->ctl[i].node)) return 0; return 1; }
    if (!c || c->disabled || c->kind == C_HIDDEN || c->kind == C_BUTTON || c->kind == C_RESET) return 1;
    if (c->kind == C_SELECT) { NODE* o = option_at(c->node, c->sel); const char* w = o ? attr_of(o, "value") : 0; return !attr_of(n, "required") || (o && (w ? w : option_text(o))[0]); }
    if (c->kind == C_CHECK || c->kind == C_RADIO) return !attr_of(n, "required") || c->on;
    v = c->val; l = slen(v);
    if (!l) return !attr_of(n, "required");
    if (num_attr(n, "minlength", 0) > l) return 0;
    if (t && ieq(t, "email")) { const char* at = find_i(v, "@"); return at && at > v && at[1] && !find_i(at + 1, "@") && !find_i(v, " "); }
    if (t && ieq(t, "url")) return find_i(v, ":") != 0;
    if (t && ieq(t, "number")) { const char *lo = attr_of(n, "min"), *hi = attr_of(n, "max"); float x = css_num(&v); return !(lo && x < css_num(&lo)) && !(hi && x > css_num(&hi)); }
    return 1;
}
/* An option is chosen: as its list says, or as written if the list is not one yet or allows several */
static int option_on(WL_PAGE* p, const NODE* n)
{
    const NODE* s = tag_is(n->parent, "optgroup") ? n->parent->parent : n->parent;
    if (!s || !tag_is(s, "select") || !s->ctl || attr_of(s, "multiple")) return attr_of(n, "selected") != 0;
    return p->ctl[s->ctl - 1].sel >= 0 && option_at((NODE*)s, p->ctl[s->ctl - 1].sel) == n;
}
/* Disabled itself or by the <fieldset> or <optgroup> around it */
static int is_off(const NODE* n)
{
    if (!in_list(n->tag, "input button select textarea option optgroup fieldset")) return attr_of(n, "disabled") != 0;
    if (attr_of(n, "disabled")) return 1;
    if (tag_is(n, "option")) return tag_is(n->parent, "optgroup") && attr_of(n->parent, "disabled");
    for (const NODE *q = n->parent, *c = n; q; c = q, q = q->parent) if (tag_is(q, "fieldset") && attr_of(q, "disabled") && !tag_is(c, "legend")) return 1;
    return 0;
}
static int form_state(WL_PAGE* p, const NODE* n, const SIMPLE* s)
{
    const CTL* c = n->ctl ? &p->ctl[n->ctl - 1] : 0; int text = c && c->kind <= C_AREA, field = in_list(n->tag, "input select textarea");
    switch (s->n)
    {
        case 1: return field && attr_of(n, "required") != 0;
        case 2: return field && !attr_of(n, "required");
        case 3: case 4: { int rw = text && !attr_of(n, "readonly") && !attr_of(n, "disabled"); return s->n == 4 ? rw : !rw; }
        case 5: return text && attr_of(n, "placeholder") && !c->val[0];
        case 6: case 7: return (field || tag_is(n, "form") || tag_is(n, "fieldset")) && valid_ctl(p, n) == (s->n == 6);
        case 8: return p->target && n->id == p->target;
        case 9: return attr_of(n, "open") != 0;
        case 10: return attr_of(n, "jgopen") != 0;
        case 11: return attr_of(n, "jgmodal") != 0;
        case 12: for (const NODE* q = n; (q = prev_el(q)); ) if (q->tag == n->tag) return 0; for (const NODE* q = n; (q = next_el(q)); ) if (q->tag == n->tag) return 0; return 1;
        case 13: for (const NODE* q = n; q; q = q->parent) { const char* l = attr_of(q, "lang"); int k = slen(s->b); if (l) { int i = 0; while (i < k && l[i] && low(l[i]) == low(s->b[i])) ++i; return i == k && (!l[i] || l[i] == '-'); } } return 0;
        case 15: case 16:
        {
            const char *t = attr_of(n, "type"), *lo = attr_of(n, "min"), *hi = attr_of(n, "max"), *v = c ? c->val : 0; int out;
            if (!t || !in_list(t, "number range") || !(lo || hi) || !v) return 0;
            float x = *v ? css_num(&v) : 0; out = c->val[0] && ((lo && x < css_num(&lo)) || (hi && x > css_num(&hi)));
            return out == (s->n == 16);
        }
        case 14: return in_list(n->tag, "input button select textarea option optgroup fieldset") && !is_off(n);
    }
    return 0;
}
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
            case S_NTH: while ((q = prev_el(q))) k += of_list(p, q, s->list); ok = nth_ok(k, s->n, s->m) && of_list(p, n, s->list); break;
            case S_NTHLAST: while ((q = next_el(q))) k += of_list(p, q, s->list); ok = nth_ok(k, s->n, s->m) && of_list(p, n, s->list); break;
            case S_NTHTYPE: while ((q = prev_el(q))) k += q->tag == n->tag; ok = nth_ok(k, s->n, s->m); break;
            case S_LASTTYPE: ok = 1; while ((q = next_el(q))) if (q->tag == n->tag) ok = 0; break;
            case S_NTHLASTTYPE: while ((q = next_el(q))) k += q->tag == n->tag; ok = nth_ok(k, s->n, s->m); break;
            case S_SCOPE: ok = n == (p->scope ? p->scope : p->root); break;
            case S_FORM: ok = form_state(p, n, s); break;
            case S_EMPTY: for (q = n->first; q && (q->synth || (q->tag && q->tag[0] == '#')); ) q = q->next; ok = !q; break;
            case S_CHECKED: ok = n->ctl ? p->ctl[n->ctl - 1].on : tag_is(n, "option") ? option_on(p, n) : 0; break;
            case S_DISABLED: ok = is_off(n); break;
            case S_ROOT: ok = n == p->root; break;
            case S_HOVER: ok = n->hov; break;
            case S_FOCUS: ok = n->ctl && p->focus == n->ctl - 1; break;
            case S_FOCUSIN: ok = p->focus >= 0 && in_node(p->ctl[p->focus].node, n); break;
            case S_LINK: ok = tag_is(n, "a") && attr_of(n, "href"); break;
            case S_HAS: ok = has_match(p, n, s->list, 0); break;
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
typedef struct { WL_PAGE* p; STYLE* s; const STYLE* up; int anim; } CX;
static float bound(float v, float m) { return v > m ? m : v < -m ? -m : v == v ? v : 0; }

static LEN len_px(float v) { LEN l = {1, v, 0, 0}; return l; }
static LEN len_auto(void) { LEN l = {0, 0, 0, 0}; return l; }
static int len_calc(CX* c, const char** ps, LEN* out, int depth);
static float line_h(const STYLE* s);
static float ln_(float x);
static float sin_(float a); static float cos_(float a); static float atan2_(float y, float x); static float sqrt_(float v);
static float pow_(float a, float b);
static float exp_(float x);
static void* amem(CX* c, unsigned n);
static int g_angle;         /* inside of sin() and the like: units of angles count */

/* a * k + b, where the limits of min(), max() and clamp() go along */
static LEN len_lin(CX* c, LEN a, float k, LEN b)
{
    LEN r = {1, 0, 0, 0}; const LIM* m = a.m; LIM* o;
    if (!m && b.m) { m = b.m; r = a; a = b; b = r; b.v *= k; b.p *= k; k = 1; }
    r.set = 1; r.v = a.v * k + b.v; r.p = a.p * k + b.p; r.m = 0;
    if (m && (o = (LIM*)amem(c, sizeof(LIM))))
    {
        *o = *m; o->lov = m->lov * k + b.v; o->lop = m->lop * k + b.p; o->hiv = m->hiv * k + b.v; o->hip = m->hip * k + b.p;
        if (k < 0) { LIM z = *o; o->lo = z.hi; o->lov = z.hiv; o->lop = z.hip; o->hi = z.lo; o->hiv = z.lov; o->hip = z.lop; }
        r.m = o;
    }
    return r;
}
/* The smaller (up 0) or larger one; what depends on the box around is decided later */
static LEN len_pick(CX* c, LEN a, LEN b, int up)
{
    LIM* o;
    if (a.p == 0 && b.p == 0 && !a.m && !b.m) return (a.v > b.v) == up ? a : b;
    if ((a.p == 0 && !a.m) || (b.m && !a.m)) { LEN t = a; a = b; b = t; }
    if (!(o = (LIM*)amem(c, sizeof(LIM)))) return a;
    if (a.m) *o = *a.m; else memset(o, 0, sizeof(*o));
    if (up) { if (!o->lo || (o->lop == 0 && b.p == 0 && b.v > o->lov)) { o->lo = 1; o->lov = b.v; o->lop = b.p; } if (o->hi && o->hip == 0 && b.p == 0 && b.v > o->hiv) o->hiv = b.v; }
    else { if (!o->hi || (o->hip == 0 && b.p == 0 && b.v < o->hiv)) { o->hi = 1; o->hiv = b.v; o->hip = b.p; } if (o->lo && o->lop == 0 && b.p == 0 && b.v < o->lov) o->lov = b.v; }
    a.m = o;
    return a;
}
static float floor_f(float v) { float i = (float)(int)v; return v < -2e9f || v > 2e9f ? v : i > v ? i - 1 : i; }
/* sin(), round(), hypot() and so on: 1 done, 0 wrong, -1 another name */
static int len_func(CX* c, const char** ps, LEN* out, int depth)
{
    static const char* const f[] = {"sin(", "cos(", "tan(", "asin(", "acos(", "atan(", "atan2(", "sqrt(", "pow(", "exp(", "log(", "hypot(", "abs(", "sign(", "round(", "mod(", "rem("};
    const char* s = *ps; int k = 0, n = 0, how = 0, keep = g_angle; LEN a[4]; float x, y, r = 0;
    while (k < 17 && !starts(s, f[k])) ++k;
    if (k == 17) return -1;
    s += slen(f[k]);
    while (is_sp((u8)*s)) ++s;
    if (k == 14) { how = starts(s, "up") ? 1 : starts(s, "down") ? 2 : starts(s, "to-zero") ? 3 : 0; if (how || starts(s, "nearest")) { while (*s && *s != ',') ++s; if (*s) ++s; } }
    g_angle = k < 3 ? 1 : k < 6 ? 0 : keep;
    while (n < 4 && len_calc(c, &s, &a[n], depth + 1)) { ++n; while (is_sp((u8)*s)) ++s; if (*s != ',') break; ++s; }
    g_angle = keep;
    if (!n || *s != ')') return 0;
    ++s; x = a[0].v; y = n > 1 ? a[1].v : k == 14 ? 1 : 0;
    switch (k)
    {
        case 0: r = sin_(x); break;
        case 1: r = cos_(x); break;
        case 2: r = cos_(x); r = r != 0 ? sin_(x) / r : 0; break;
        case 3: r = atan2_(x, sqrt_(1 - x * x)); break;
        case 4: r = atan2_(sqrt_(1 - x * x), x); break;
        case 5: r = atan2_(x, 1); break;
        case 6: r = atan2_(x, y); break;
        case 7: r = sqrt_(x); break;
        case 8: { int i = (int)y; if ((float)i == y && y >= 0 && y < 64) { r = 1; while (i--) r *= x; } else r = pow_(x, y); break; }
        case 9: r = exp_(x); break;
        case 10: r = x > 0 ? ln_(x) / (n > 1 && y > 0 && y != 1 ? ln_(y) : 1) : 0; break;
        case 11: for (int i = 0; i < n; ++i) r += a[i].v * a[i].v; r = sqrt_(r); break;
        case 12: if (a[0].v < 0 || a[0].p < 0) { a[0].v = -a[0].v; a[0].p = -a[0].p; } *out = a[0]; *ps = s; return 1;
        case 13: r = x > 0 || a[0].p > 0 ? 1 : x < 0 || a[0].p < 0 ? -1 : 0; break;
        case 14: if (y == 0) return 0; if (y < 0) y = -y; r = x / y; r = how == 1 ? -floor_f(-r) : how == 2 ? floor_f(r) : how == 3 ? (r < 0 ? -floor_f(-r) : floor_f(r)) : floor_f(r + 0.5f); r *= y; break;
        case 15: case 16: if (y == 0) return 0; r = x / y; r = x - y * (k == 15 || r >= 0 ? floor_f(r) : -floor_f(-r)); break;
    }
    if (k >= 3 && k <= 6 && !keep) { r *= 57.29578f; }
    *out = len_px(bound(r, 1e7f)); *ps = s;
    return 1;
}

static int len_atom(CX* c, const char** ps, LEN* out, int depth)
{
    static const struct { const char* n; int kind; float k; } unit[] = {
        {"px", 0, 1}, {"rem", 1, 1}, {"em", 2, 1}, {"ex", 2, 0.5f}, {"ch", 2, 0.556f}, {"vw", 3, 0.01f}, {"dvw", 3, 0.01f}, {"vh", 4, 0.01f}, {"dvh", 4, 0.01f}, {"svh", 4, 0.01f}, {"lvh", 4, 0.01f},
        {"vmin", 5, 0.01f}, {"vmax", 6, 0.01f}, {"pt", 0, 1.3333f}, {"cm", 0, 37.795f}, {"mm", 0, 3.7795f}, {"in", 0, 96}, {"q", 0, 0.94488f}, {"pc", 0, 16},
        {"svw", 3, 0.01f}, {"lvw", 3, 0.01f}, {"vi", 3, 0.01f}, {"svi", 3, 0.01f}, {"lvi", 3, 0.01f}, {"dvi", 3, 0.01f}, {"vb", 4, 0.01f}, {"svb", 4, 0.01f}, {"lvb", 4, 0.01f}, {"dvb", 4, 0.01f}, {"dvmin", 5, 0.01f}, {"svmin", 5, 0.01f},
        {"dvmax", 6, 0.01f}, {"cap", 2, 0.7f}, {"ic", 2, 1}, {"lh", 7, 1}, {"rlh", 8, 1}, {"cqw", 9, 0.01f}, {"cqi", 9, 0.01f}, {"cqh", 10, 0.01f}, {"cqb", 10, 0.01f}, {"cqmin", 11, 0.01f}, {"cqmax", 12, 0.01f}
    };
    const char* s = *ps; LEN r = {1, 0, 0, 0}; float vw = (float)c->p->width, vh = (float)c->p->viewH, qw = c->s->cqw > 0 ? c->s->cqw : vw, qh = c->s->cqh > 0 ? c->s->cqh : vh; int fn;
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
        int kind = starts(s, "min(") ? 0 : starts(s, "max(") ? 1 : 2, n = 0; LEN a[8];
        s += kind == 2 ? 6 : 4;
        while (n < 8)
        {
            while (is_sp((u8)*s)) ++s;
            if (kind == 2 && starts(s, "none")) { s += 4; a[n] = len_px(n ? 1e7f : -1e7f); } else if (!len_calc(c, &s, &a[n], depth + 1)) break;
            ++n; while (is_sp((u8)*s)) ++s; if (*s != ',') break; ++s;
        }
        if (*s == ')') ++s;
        if (!n) return 0;
        r = a[0];
        if (kind == 2 && n == 3) r = len_pick(c, len_pick(c, a[1], a[2], 0), a[0], 1);
        else for (int i = 1; i < n; ++i) r = len_pick(c, r, a[i], kind == 1);
    }
    else if (is_name((u8)*s) && !is_digit(*s) && *s != '-' && (fn = len_func(c, &s, &r, depth)) >= 0) { if (!fn) return 0; }
    else if (depth && (starts(s, "pi") || starts(s, "e")) && !is_name((u8)s[*s == 'p' ? 2 : 1])) { r.v = *s == 'p' ? 3.14159265f : 2.7182818f; s += *s == 'p' ? 2 : 1; }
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
            if (k < 0 && g_angle && (ieqn(s, n, "deg") || ieqn(s, n, "rad") || ieqn(s, n, "turn") || ieqn(s, n, "grad"))) { *out = len_px(ieqn(s, n, "deg") ? v * 0.01745329f : ieqn(s, n, "turn") ? v * 6.2831853f : ieqn(s, n, "grad") ? v * 0.01570796f : v); *ps = s + n; return 1; }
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
                case 7: base = line_h(c->s); break;
                case 8: base = line_h(c->p->root->st ? c->p->root->st : c->s); break;

                case 9: base = qw; break;
                case 10: base = qh; break;
                case 11: base = qw < qh ? qw : qh; break;
                case 12: base = qw > qh ? qw : qh; break;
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
    const char* s = *ps; LEN a, b, sum = {1, 0, 0, 0}; const LEN zero = {1, 0, 0, 0}; int any = 0;
    if (depth > 12 || !len_atom(c, &s, &a, depth)) return 0;
    for (;;)
    {
        while (is_sp((u8)*s)) ++s;
        if (*s == '*') { ++s; if (!len_atom(c, &s, &b, depth)) return 0; float k = b.v; if (b.p != 0 || b.m) { k = a.v; a = b; } if (a.m) a = len_lin(c, a, k, zero); else { a.v *= k; a.p *= k; } }
        else if (*s == '/') { ++s; if (!len_atom(c, &s, &b, depth) || b.v == 0) return 0; if (a.m) a = len_lin(c, a, 1 / b.v, zero); else { a.v /= b.v; a.p /= b.v; } }
        else if (*s == '+' || *s == '-')
        {
            int neg = *s++ == '-';
            sum = any ? sum.m || a.m ? len_lin(c, sum, 1, a) : (LEN){1, sum.v + a.v, sum.p + a.p, 0} : a; any = 1;
            if (!len_atom(c, &s, &a, depth)) return 0;
            if (neg) { if (a.m) a = len_lin(c, a, -1, zero); else { a.v = -a.v; a.p = -a.p; } }
        }
        else break;
    }
    if (!any) *out = a; else if (sum.m || a.m) *out = len_lin(c, sum, 1, a); else { out->v = sum.v + a.v; out->p = sum.p + a.p; out->m = 0; }
    out->set = 1; *ps = s;
    return 1;
}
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

/* ---- colours of CSS Color 4 and 5 */
static float ln_(float x)
{
    int k = 0; float y, z;
    if (!(x > 0)) return -100;
    while (x > 1.5f) { x *= 0.5f; ++k; }
    while (x < 0.75f) { x *= 2; --k; }
    y = (x - 1) / (x + 1); z = y * y;
    return (float)k * 0.69314718f + 2 * y * (1 + z * (1 / 3.0f + z * (0.2f + z * (1 / 7.0f + z * (1 / 9.0f + z / 11)))));
}
static float exp_(float x)
{
    int k = (int)(x / 0.69314718f); float r = x - (float)k * 0.69314718f, v = 1 + r * (1 + r * (0.5f + r * (1 / 6.0f + r * (1 / 24.0f + r * (1 / 120.0f + r / 720)))));
    if (x < -80) return 0;
    for (; k > 0; --k) v *= 2;
    for (; k < 0; ++k) v *= 0.5f;
    return v;
}
static float pow_(float a, float b) { return a > 0 ? exp_(b * ln_(a)) : 0; }
static float to_lin(float c) { return c <= 0.04045f ? c / 12.92f : pow_((c + 0.055f) / 1.055f, 2.4f); }
static float from_lin(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * pow_(c, 1 / 2.4f) - 0.055f; }
static float cbrt_(float v) { return v < 0 ? -pow_(-v, 1 / 3.0f) : pow_(v, 1 / 3.0f); }
static u32 rgb_pack(const float* c, float a)
{
    u32 r = 0;
    for (int i = 0; i < 3; ++i) { int k = (int)(c[i] * 255 + 0.5f); r = r << 8 | (u32)(c[i] <= 0 ? 0 : maxi(0, mini(255, k))); }
    return r | (u32)maxi(0, mini(255, (int)(a * 255 + 0.5f))) << 24;
}
static void lab_to_rgb(float L, float a, float b, float* o)     /* oklab */
{
    float l = L + 0.3963377774f * a + 0.2158037573f * b, m = L - 0.1055613458f * a - 0.0638541728f * b, s = L - 0.0894841775f * a - 1.2914855480f * b;
    l = l * l * l; m = m * m * m; s = s * s * s;
    o[0] = from_lin(4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s);
    o[1] = from_lin(-1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s);
    o[2] = from_lin(-0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s);
}
static void rgb_to_lab(u32 c, float* o)
{
    float r = to_lin((float)(c >> 16 & 255) / 255), g = to_lin((float)(c >> 8 & 255) / 255), b = to_lin((float)(c & 255) / 255);
    float l = cbrt_(0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b), m = cbrt_(0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b), s = cbrt_(0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b);
    o[0] = 0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s; o[1] = 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s; o[2] = 0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s;
}
static void cie_to_rgb(float L, float a, float b, float* o)     /* lab with D50 */
{
    float fy = (L + 16) / 116, f[3] = {fy + a / 500, fy, fy - b / 200}, w[3] = {0.96422f, 1, 0.82521f}, x[3];
    for (int i = 0; i < 3; ++i) { float q = f[i] * f[i] * f[i]; x[i] = (q > 0.008856f ? q : (116 * f[i] - 16) / 903.3f) * w[i]; }
    o[0] = from_lin(3.1338561f * x[0] - 1.6168667f * x[1] - 0.4906146f * x[2]);
    o[1] = from_lin(-0.9787684f * x[0] + 1.9161415f * x[1] + 0.0334540f * x[2]);
    o[2] = from_lin(0.0719453f * x[0] - 0.2289914f * x[1] + 1.4052427f * x[2]);
}
static int color_of(CX* c, const char* v, u32* out);
/* Up to 4 numbers of a colour function; none is 0. pc: percent values are of these */
static int color_nums(CX* c, const char* s, const float* pc, float* o)
{
    int n = 0; LEN l;
    o[3] = 1;
    while (*s && *s != ')' && n < 4)
    {
        while (is_sp((u8)*s) || *s == ',' || *s == '/') ++s;
        if (*s == ')' || !*s) break;
        if (starts(s, "none")) { s += 4; o[n++] = 0; continue; }
        const char* u = s;
        if (!len_atom(c, &s, &l, 0)) { u = s; float x = css_num(&s); if (s == u) return n; l.v = x; l.p = 0; }
        if (starts(s, "deg")) s += 3; else if (starts(s, "turn")) { s += 4; l.v *= 360; } else if (starts(s, "rad")) { s += 3; l.v *= 57.29578f; }
        o[n] = l.v + l.p * (n < 3 ? pc[n] : 1) / 100;
        ++n;
    }
    return n;
}
/* 1 found, 0 wrong, -1 no such function */
static int color_fn(CX* c, const char* v, u32* out)
{
    float o[4], r[3]; static const float okp[3] = {1, 0.4f, 0.4f}, cie[3] = {100, 125, 125}, lchp[3] = {100, 150, 360}, one[3] = {1, 1, 1}, hw[3] = {360, 1, 1};
    if (starts(v, "oklch(") || starts(v, "oklab(") || starts(v, "lab(") || starts(v, "lch("))
    {
        int ok = low(*v) == 'o', ch = low(v[ok ? 3 : 1]) == 'c'; const char* a = v + (ok ? 6 : 4);
        if (color_nums(c, a, ok ? okp : ch ? lchp : cie, o) < 3) return 0;
        if (ch) { float k = o[1], h = o[2] * 0.01745329f; o[1] = k * cos_(h); o[2] = k * sin_(h); }
        if (ok) lab_to_rgb(o[0], o[1], o[2], r); else cie_to_rgb(o[0], o[1], o[2], r);
        *out = rgb_pack(r, o[3]);
        return 1;
    }
    if (starts(v, "color("))
    {
        const char* a = v + 6; int lin = 0;
        while (is_sp((u8)*a)) ++a;
        lin = starts(a, "srgb-linear");
        while (*a && !is_sp((u8)*a)) ++a;
        if (color_nums(c, a, one, o) < 3) return 0;
        for (int i = 0; i < 3; ++i) r[i] = lin ? from_lin(o[i]) : o[i];
        *out = rgb_pack(r, o[3]);
        return 1;
    }
    if (starts(v, "hwb("))
    {
        u32 k; char t[40];
        if (color_nums(c, v + 4, hw, o) < 3) return 0;
        if (o[1] > 1 || o[2] > 1) { o[1] /= 100; o[2] /= 100; }
        if (o[1] + o[2] > 1) { float q = o[1] + o[2]; o[1] /= q; o[2] /= q; }
        snprintf(t, sizeof(t), "hsl(%d,100%%,50%%)", (int)o[0]);
        if (!color_of(c, t, &k)) return 0;
        for (int i = 0; i < 3; ++i) r[i] = (float)(k >> (16 - 8 * i) & 255) / 255 * (1 - o[1] - o[2]) + o[1];
        *out = rgb_pack(r, o[3]);
        return 1;
    }
    if (starts(v, "light-dark("))
    {
        const char *e = v + slen(v), *a = v + 11, *m = css_until(a, e, ","); char t[200]; int n = 0;
        if (c->p->dark && m < e) { a = m + 1; m = css_until(a, e, ")"); }
        a = css_skip(a, m);
        while (a < m && n < 199) t[n++] = *a++;
        t[n] = 0;
        return n && color_of(c, t, out);
    }
    if (starts(v, "color-mix("))
    {
        const char *e = v + slen(v), *a = v + 10, *m = css_until(a, e, ","); u32 col[2]; float w[2] = {-1, -1}, x[2][4], sum, k; int lab = has_in(a, m, "oklab") || has_in(a, m, "lab"), lch = has_in(a, m, "lch") || has_in(a, m, "hsl");
        for (int i = 0; i < 2; ++i)
        {
            char t[240]; int n = 0; const char* q;
            if (m >= e) return 0;
            a = css_skip(m + 1, e); m = css_until(a, e, ",)");
            if (is_digit(*a)) { w[i] = css_num(&a); if (*a == '%') ++a; a = css_skip(a, m); }
            q = m;
            while (q > a && is_sp((u8)q[-1])) --q;
            if (q > a && q[-1] == '%') { const char* z = q; while (z > a && !is_sp((u8)z[-1])) --z; if (z > a) { const char* y = z; w[i] = css_num(&y); q = z; } }
            while (q > a && is_sp((u8)q[-1])) --q;
            while (a < q && n < 239) t[n++] = *a++;
            t[n] = 0;
            if (!color_of(c, t, &col[i])) return 0;
        }
        if (w[0] < 0 && w[1] < 0) w[0] = w[1] = 50; else if (w[0] < 0) w[0] = 100 - w[1]; else if (w[1] < 0) w[1] = 100 - w[0];
        sum = w[0] + w[1];
        if (!(sum > 0)) return 0;
        k = sum < 100 ? sum / 100 : 1; w[0] /= sum; w[1] /= sum;
        for (int i = 0; i < 2; ++i)
        {
            x[i][3] = (float)(col[i] >> 24) / 255;
            if (lab || lch) rgb_to_lab(col[i], x[i]); else for (int j = 0; j < 3; ++j) x[i][j] = (float)(col[i] >> (16 - 8 * j) & 255) / 255;
            if (lch) { float C = sqrt_(x[i][1] * x[i][1] + x[i][2] * x[i][2]), h = atan2_(x[i][2], x[i][1]); x[i][1] = C; x[i][2] = h; }
        }
        if (lch)
        {
            if (x[0][1] < 0.002f || !(col[0] >> 24)) x[0][2] = x[1][2]; else if (x[1][1] < 0.002f || !(col[1] >> 24)) x[1][2] = x[0][2];
            if (x[1][2] - x[0][2] > 3.14159265f) x[0][2] += 6.2831853f; else if (x[0][2] - x[1][2] > 3.14159265f) x[1][2] += 6.2831853f;
        }
        o[3] = x[0][3] * w[0] + x[1][3] * w[1];
        if (!(o[3] > 0)) { *out = 0; return 1; }
        for (int j = 0; j < 3; ++j) o[j] = lch && j == 2 ? x[0][j] * w[0] + x[1][j] * w[1] : (x[0][j] * x[0][3] * w[0] + x[1][j] * x[1][3] * w[1]) / o[3];
        if (lch) { float C = o[1], h = o[2]; o[1] = C * cos_(h); o[2] = C * sin_(h); }
        if (lab || lch) lab_to_rgb(o[0], o[1], o[2], r); else memcpy(r, o, sizeof(r));
        *out = rgb_pack(r, o[3] * k);
        return 1;
    }
    return -1;
}
static float hue_part(float p, float q, float t) { if (t < 0) ++t; if (t > 1) --t; return t < 1.0f / 6 ? p + (q - p) * 6 * t : t < 0.5f ? q : t < 2.0f / 3 ? p + (q - p) * (2.0f / 3 - t) * 6 : p; }
/* rgb(from red r g b / 50%), oklch(from var(--x) calc(l + .1) c h): the parts of a colour with other values */
static int color_from(CX* c, const char* v, const char* s, u32* out)
{
    static const struct { const char *f, *ch; } kind[] = {{"rgb", "r\0g\0b\0"}, {"hsl", "h\0s\0l\0"}, {"oklch", "l\0c\0h\0"}, {"oklab", "l\0a\0b\0"}, {"color", "r\0g\0b\0"}, {"lch", "l\0c\0h\0"}, {"lab", "l\0a\0b\0"}, {"hwb", "h\0w\0b\0"}};
    int k = 0, n = 0, i; char t[240]; u32 src; float x[4], o[4], r[3]; const char *e = v + slen(v), *q;
    while (k < 8 && !starts(v, kind[k].f)) ++k;
    if (k >= 7) return 0;
    s = css_skip(s, e); q = s;
    while (q < e && !is_sp((u8)*q)) { if (*q == '(') q = css_until(q + 1, e, ")"); if (q < e) ++q; }
    while (s < q && n < 239) t[n++] = *s++;
    t[n] = 0;
    if (!color_of(c, t, &src)) return 0;
    x[3] = (float)(src >> 24) / 255;
    for (i = 0; i < 3; ++i) r[i] = x[i] = (float)(src >> (16 - 8 * i) & 255) / (k == 0 ? 1 : 255);
    if (k == 1)
    {
        float mx = r[0] > r[1] ? r[0] : r[1], mn = r[0] < r[1] ? r[0] : r[1], d; if (r[2] > mx) mx = r[2]; if (r[2] < mn) mn = r[2]; d = mx - mn;
        x[2] = (mx + mn) * 50; x[1] = d <= 0 ? 0 : d / (mx + mn > 1 ? 2 - mx - mn : mx + mn) * 100; x[0] = d <= 0 ? 0 : 60 * (mx == r[0] ? (r[1] - r[2]) / d + (r[1] < r[2] ? 6 : 0) : mx == r[1] ? (r[2] - r[0]) / d + 2 : (r[0] - r[1]) / d + 4);
    }
    else if (k == 2 || k == 3 || k >= 5)
    {
        rgb_to_lab(src, x);
        if (k >= 5) { x[0] *= 100; x[1] *= 250; x[2] *= 250; }      /* close enough for the few that use lab() */
        if (k == 2 || k == 5) { float C = sqrt_(x[1] * x[1] + x[2] * x[2]), h = atan2_(x[2], x[1]) * 57.29578f; x[1] = C; x[2] = h < 0 ? h + 360 : h; }
    }
    if (k == 4) { q = css_skip(q, e); while (q < e && !is_sp((u8)*q)) ++q; }        /* the space */
    /* the names become numbers */
    char b[400]; n = 0;
    while (q < e && n < 370)
    {
        const char* a = q;
        if (!is_name((u8)*q) || is_digit(*q) || *q == '-') { while (q < e && n < 370 && (is_digit(*q) || *q == '.' || *q == '-' || *q == '+' || *q == '%')) b[n++] = *q++; if (a == q) b[n++] = *q++; continue; }
        while (q < e && is_name((u8)*q)) ++q;
        const char* z = kind[k].ch; for (i = 0; i < 3 && !ieqn(a, (int)(q - a), z); ++i) z += 2;
        if (i == 3 && !ieqn(a, (int)(q - a), "alpha")) { while (a < q && n < 370) b[n++] = *a++; continue; }
        n += snprintf(b + n, 24, "%s%d.%04d", x[i] < 0 ? "-" : "", (int)fabs_(x[i]), (int)((fabs_(x[i]) - (float)(int)fabs_(x[i])) * 10000));
    }
    b[n] = 0; o[3] = 1; q = b;
    if (find_i(b, "/") == 0) o[3] = x[3];
    static const float full[8][3] = {{255, 255, 255}, {360, 100, 100}, {1, 0.4f, 360}, {1, 0.4f, 0.4f}, {1, 1, 1}, {100, 150, 360}, {100, 125, 125}, {0, 0, 0}};
    for (i = 0; i < 4; ++i)
    {
        LEN l;
        while (is_sp((u8)*q) || *q == '/' || *q == ',') ++q;
        if (starts(q, "none")) { q += 4; o[i] = 0; continue; }
        if (!len_atom(c, &q, &l, 1)) break;
        if (starts(q, "deg")) q += 3;
        o[i] = l.v + l.p * (i < 3 ? full[k][i] : 1) / 100;
    }
    if (i < 3) return 0;
    if (k == 0) for (i = 0; i < 3; ++i) r[i] = o[i] / 255;
    else if (k == 4) for (i = 0; i < 3; ++i) r[i] = o[i];
    else if (k == 1)
    {
        float h = o[0] / 360, S = o[1] / 100, L = o[2] / 100, p1, q1; h -= floor_f(h);
        q1 = L < 0.5f ? L * (1 + S) : L + S - L * S; p1 = 2 * L - q1;
        r[0] = hue_part(p1, q1, h + 1.0f / 3); r[1] = hue_part(p1, q1, h); r[2] = hue_part(p1, q1, h - 1.0f / 3);
    }
    else
    {
        if (k >= 5) { o[0] /= 100; o[1] /= 250; if (k == 6) o[2] /= 250; }
        if (k == 2 || k == 5) { float C = o[1], h = o[2] * 0.01745329f; o[1] = C * cos_(h); o[2] = C * sin_(h); }
        lab_to_rgb(o[0], o[1], o[2], r);
    }
    *out = rgb_pack(r, o[3] < 0 ? 0 : o[3] > 1 ? 1 : o[3]);
    return 1;
}
static int starts_n(const char* v, const char* lower, int n) { for (int i = 0; i < n; ++i) if (low((u8)v[i]) != lower[i]) return 0; return 1; }
static int color_of(CX* c, const char* v, u32* out)
{
    unsigned argb; char t[96]; int n = 0;
    while (is_sp((u8)*v)) ++v;
    if (ieq(v, "transparent")) { *out = 0; return 1; }
    if (starts(v, "currentcolor")) { *out = c->s->color; return 1; }
    { const char* q = v; while (is_name((u8)*q)) ++q; if (q > v && *q == '(') { ++q; while (is_sp((u8)*q)) ++q; if (starts(q, "from ")) return color_from(c, v, q + 5, out); } }
    if (low(*v) >= 'c' && low(*v) <= 'o' && find_i(v, "(")) { int k = color_fn(c, v, out); if (k >= 0) return k; }
    if (low(*v) >= 'a' && low(*v) <= 'z')
    {
        static const char k[] =
    "aliceblue f0f8ff,antiquewhite faebd7,aqua 00ffff,aquamarine 7fffd4,azure f0ffff,beige f5f5dc,bisque ffe4c4,black 000000,blanchedalmond ffebcd,blue 000"
    "0ff,blueviolet 8a2be2,brown a52a2a,burlywood deb887,cadetblue 5f9ea0,chartreuse 7fff00,chocolate d2691e,coral ff7f50,cornflowerblue 6495ed,cornsilk ff"
    "f8dc,crimson dc143c,cyan 00ffff,darkblue 00008b,darkcyan 008b8b,darkgoldenrod b8860b,darkgray a9a9a9,darkgreen 006400,darkgrey a9a9a9,darkkhaki bdb76b"
    ",darkmagenta 8b008b,darkolivegreen 556b2f,darkorange ff8c00,darkorchid 9932cc,darkred 8b0000,darksalmon e9967a,darkseagreen 8fbc8f,darkslateblue 483d8"
    "b,darkslategray 2f4f4f,darkslategrey 2f4f4f,darkturquoise 00ced1,darkviolet 9400d3,deeppink ff1493,deepskyblue 00bfff,dimgray 696969,dimgrey 696969,do"
    "dgerblue 1e90ff,firebrick b22222,floralwhite fffaf0,forestgreen 228b22,fuchsia ff00ff,gainsboro dcdcdc,ghostwhite f8f8ff,gold ffd700,goldenrod daa520,"
    "gray 808080,green 008000,greenyellow adff2f,grey 808080,honeydew f0fff0,hotpink ff69b4,indianred cd5c5c,indigo 4b0082,ivory fffff0,khaki f0e68c,lavend"
    "er e6e6fa,lavenderblush fff0f5,lawngreen 7cfc00,lemonchiffon fffacd,lightblue add8e6,lightcoral f08080,lightcyan e0ffff,lightgoldenrodyellow fafad2,li"
    "ghtgray d3d3d3,lightgreen 90ee90,lightgrey d3d3d3,lightpink ffb6c1,lightsalmon ffa07a,lightseagreen 20b2aa,lightskyblue 87cefa,lightslategray 778899,l"
    "ightslategrey 778899,lightsteelblue b0c4de,lightyellow ffffe0,lime 00ff00,limegreen 32cd32,linen faf0e6,magenta ff00ff,maroon 800000,mediumaquamarine "
    "66cdaa,mediumblue 0000cd,mediumorchid ba55d3,mediumpurple 9370db,mediumseagreen 3cb371,mediumslateblue 7b68ee,mediumspringgreen 00fa9a,mediumturquoise"
    " 48d1cc,mediumvioletred c71585,midnightblue 191970,mintcream f5fffa,mistyrose ffe4e1,moccasin ffe4b5,navajowhite ffdead,navy 000080,oldlace fdf5e6,oli"
    "ve 808000,olivedrab 6b8e23,orange ffa500,orangered ff4500,orchid da70d6,palegoldenrod eee8aa,palegreen 98fb98,paleturquoise afeeee,palevioletred db709"
    "3,papayawhip ffefd5,peachpuff ffdab9,peru cd853f,pink ffc0cb,plum dda0dd,powderblue b0e0e6,purple 800080,rebeccapurple 663399,red ff0000,rosybrown bc8"
    "f8f,royalblue 4169e1,saddlebrown 8b4513,salmon fa8072,sandybrown f4a460,seagreen 2e8b57,seashell fff5ee,sienna a0522d,silver c0c0c0,skyblue 87ceeb,sla"
    "teblue 6a5acd,slategray 708090,slategrey 708090,snow fffafa,springgreen 00ff7f,steelblue 4682b4,tan d2b48c,teal 008080,thistle d8bfd8,tomato ff6347,tu"
    "rquoise 40e0d0,violet ee82ee,wheat f5deb3,white ffffff,whitesmoke f5f5f5,yellow ffff00,yellowgreen 9acd32";
        int l = slen(v);
        while (l && is_sp((u8)v[l - 1])) --l;
        for (const char* q = k; *q; )
        {
            const char* e = q; u32 x = 0;
            while (*e != ' ') ++e;
            if ((int)(e - q) == l && starts_n(v, q, l)) { for (++e; *e && *e != ','; ++e) x = x * 16 + (u32)(is_digit(*e) ? *e - '0' : *e - 'a' + 10); *out = 0xFF000000 | x; return 1; }
            while (*e && *e != ',') ++e;
            q = *e ? e + 1 : e;
        }
    }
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
    const PROP* pr = c->p->props;
    while (pr && pr->name != name) pr = pr->next;
    for (VAR* q = c->s->vars; q && !val; q = q->next) { if (pr && !pr->inh && c->up && q == c->up->vars) break; if (q->name == name) val = q->val; }
    if (!val && pr && pr->val && css_until(b, close, ",") >= close) val = pr->val;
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

/* ---- backgrounds: the lists are kept as they are written and turned into layers when all properties are known */
static void* amem(CX* c, unsigned n) { return chunk_alloc(c->p->am ? c->p->am : &c->p->lay, n); }
static const char* piece(CX* c, const char* a, const char* b)
{
    while (a < b && is_sp((u8)*a)) ++a;
    while (b > a && is_sp((u8)b[-1])) --b;
    return pstr(c->p->am ? c->p->am : &c->p->lay, a, (int)(b - a));
}
/* Item i of a list with commas, from the start again if it is shorter. Returns the number of items */
static int list_item(const char* v, int i, const char** a, const char** b)
{
    int n = 0; const char* e = v ? v + slen(v) : 0;
    *a = *b = e;
    if (!v || !*v) return 0;
    for (const char* q = v; q < e; ++n) q = css_until(q, e, ",") + 1;
    i %= n;
    for (const char* q = v; q < e; --i) { const char* z = css_until(q, e, ","); if (!i) { *a = css_skip(q, z); *b = z; break; } q = z + 1; }
    return n;
}
/* "left", "center top 5px", "right 10px bottom 20%", "50% 0": percent of the free room */
static void bg_place(CX* c, const char* v, const char* e, LEN* x, LEN* y)
{
    char w[4][64]; int n = 0, axis[4]; LEN o[2]; const char* q = piece(c, v, e);
    *x = *y = len_px(0);
    while (q && n < 4 && word(&q, w[n], 64)) ++n;
    if (!n) return;
    for (int i = 0; i < n; ++i) axis[i] = in_list(w[i], "left right") ? 0 : in_list(w[i], "top bottom") ? 1 : ieq(w[i], "center") ? 2 : 3;
    int k = 0, set[2] = {0, 0}; o[0] = o[1] = len_px(0); o[0].p = o[1].p = 50;
    for (int i = 0; i < n; ++i)
    {
        int at = axis[i] < 2 ? axis[i] : set[0] ? 1 : k ? 1 : 0; LEN l = len_px(0); const char* z = w[i];
        if (axis[i] == 2 && !set[0] && i + 1 < n && axis[i + 1] == 0) at = 1;
        if (axis[i] == 3 && !i && n > 1 && axis[1] == 0) at = 1;
        if (axis[i] >= 2 && set[at]) at = !at;
        if (axis[i] < 2) l.p = ieq(w[i], "right") || ieq(w[i], "bottom") ? 100 : 0;
        else if (axis[i] == 2) l.p = 50;
        else if (!len_atom(c, &z, &l, 0)) continue;
        if (axis[i] < 2 && n > 2 && i + 1 < n && axis[i + 1] == 3)      /* the distance from that side */
        {
            LEN d; z = w[++i];
            if (len_atom(c, &z, &d, 0)) { if (l.p > 0) { l.p -= d.p; l.v = -d.v; } else l = d; }
        }
        l.v = bound(l.v, 100000); l.p = bound(l.p, 10000); l.set = 1;
        o[at] = l; set[at] = 1; ++k;
    }
    *x = o[0]; *y = o[1];
}
static float angle_num(const char** s)
{
    int neg = 0; float v;
    if (**s == '-' || **s == '+') neg = *(*s)++ == '-';
    v = bound(css_num(s), 1000000);
    if (starts(*s, "turn")) { v *= 360; *s += 4; } else if (starts(*s, "grad")) { v *= 0.9f; *s += 4; } else if (starts(*s, "rad")) { v *= 57.29578f; *s += 3; } else if (starts(*s, "deg")) *s += 3;
    return neg ? -v : v;
}
static int is_num(const char* s) { if (*s == '-' || *s == '+') ++s; return is_digit(*s) || (*s == '.' && is_digit(s[1])); }
/* v: "linear-gradient(...", "-webkit-radial-gradient(..." and so on */
static GRAD* gradient(CX* c, const char* v, const char* e)
{
    const char *s = v; char w[260]; int old = starts(v, "-webkit-"), first = 1; u32 col; LEN l;
    while (s < e && *s != '(') ++s;
    GRAD* g = s < e ? (GRAD*)amem(c, sizeof(GRAD)) : 0;
    if (!g) return 0;
    memset(g, 0, sizeof(*g));
    g->repeat = has_in(v, s, "repeating"); g->kind = has_in(v, s, "radial") ? 1 : has_in(v, s, "conic") ? 2 : 0;
    g->cx = g->cy = len_px(0); g->cx.p = g->cy.p = 50; g->angle = g->kind == 2 ? 0 : 180;
    const char* end = css_until(++s, e, ")");
    for (; s < end; first = 0)
    {
        const char *z = css_until(s, end, ","), *q = piece(c, s, z), *at; int n = 0;
        s = z + 1;
        if (!q || !*q) continue;
        at = q;
        if (first && !(word(&at, w, sizeof(w)) && color_of(c, w, &col)) && !(g->kind != 0 && 0))
        {
            int x = 0, y = 0, to = 0, k = 0;
            for (at = q; word(&at, w, sizeof(w)); )
            {
                const char* u = w;
                if (ieq(w, "to")) to = 1;
                else if (ieq(w, "left")) x = -1; else if (ieq(w, "right")) x = 1; else if (ieq(w, "top")) y = -1; else if (ieq(w, "bottom")) y = 1;
                else if (ieq(w, "in")) { if (word(&at, w, sizeof(w))) g->lab = find_i(w, "lch") || ieq(w, "hsl") || ieq(w, "hwb") ? 2 : find_i(w, "lab") ? 1 : 0; }
                else if (ieq(w, "from")) { if (word(&at, w, sizeof(w))) g->angle = angle_num(&u); }
                else if (ieq(w, "at")) { bg_place(c, at, at + slen(at), &g->cx, &g->cy); break; }
                else if (ieq(w, "circle")) g->circle = 1;
                else if (starts(w, "closest-")) g->size = find_i(w, "side") ? 1 : 2;
                else if (starts(w, "farthest-")) g->size = find_i(w, "side") ? 3 : 0;
                else if (is_num(w) || starts(w, "calc("))
                {
                    if (!g->kind) { g->angle = angle_num(&u); if (old) g->angle = 90 - g->angle; }
                    else if (len_atom(c, &u, &l, 0)) { if (k++) g->ry = l; else g->rx = g->ry = l; g->size = 4; }
                }
            }
            if (g->size == 4 && k < 2) g->circle = 1;
            if (x || y)
            {
                if (old && !to) { x = -x; y = -y; }
                if (x && y) { g->corner = (u8)(1 | (x > 0 ? 2 : 0) | (y > 0 ? 4 : 0)); } else g->angle = x ? (x > 0 ? 90 : 270) : y > 0 ? 180 : 0;
            }
            if (x || y || to || k || !is_num(q) || find_i(q, "deg") || find_i(q, "turn") || find_i(q, "rad")) continue;
        }
        at = q;
        if (is_num(q)) { if (g->n && g->n < MAXSTOP && len_atom(c, &q, &l, 0)) { g->hint |= 1U << g->n; g->c[g->n] = 0; g->at[g->n++] = l; } continue; }
        if (!word(&at, w, sizeof(w)) || !color_of(c, w, &col)) continue;
        if (!g->lab && (find_i(w, "lab(") || find_i(w, "lch("))) g->lab = 1;
        while (word(&at, w, sizeof(w)) && n < 2 && g->n < MAXSTOP)      /* red 10% 30%: the colour stays between the two */
        {
            const char* u = w; l = len_auto();
            if (g->kind == 2 && is_num(w) && (find_i(w, "deg") || find_i(w, "turn") || find_i(w, "rad"))) { l.set = 1; l.p = angle_num(&u) / 3.6f; }
            else if (!len_atom(c, &u, &l, 0)) continue;
            g->c[g->n] = col; l.v = bound(l.v, 100000); l.p = bound(l.p, 100000); g->at[g->n++] = l; ++n;
        }
        if (!n && g->n < MAXSTOP) { g->c[g->n] = col; g->at[g->n++] = len_auto(); }
    }
    return g->n ? g : 0;
}
static const char* css_url(CX* c, const char* v)
{
    const char* s = find_i(v, "url("); char q = 0;
    if (!s) return 0;
    s += 4;
    while (is_sp((u8)*s)) ++s;
    if (*s == '"' || *s == '\'') q = *s++;
    while (is_sp((u8)*s)) ++s;
    const char* e = s;
    while (*e && (q ? *e != q : *e != ')' && *e != '"' && *e != '\'')) e += *e == '\\' && e[1] ? 2 : 1;
    while (e > s && is_sp((u8)e[-1])) --e;
    return e > s ? name_of(c->p, s, (int)(e - s), 0) : 0;
}
static int box_kw(const char* w) { return ieq(w, "border-box") ? 1 : ieq(w, "padding-box") ? 2 : ieq(w, "content-box") ? 3 : ieq(w, "text") ? 4 : 0; }
/* The picture in one item of background-image */
static int bg_image(CX* c, const char* a, const char* b, BGL* l)
{
    const char *u = find_i(a, "url("), *g = find_i(a, "gradient("), *t = find_i(a, "image-set(");
    if (u && u >= b) u = 0;
    if (g && g >= b) g = 0;
    if (t && t >= b) t = 0;
    if (g && (!u || g < u)) { while (g > a && is_name((u8)g[-1])) --g; l->grad = gradient(c, g, b); return l->grad != 0; }
    if (!u && t) { while (t < b && *t != '"' && *t != '\'') ++t; const char* z = t + 1; while (z < b && *z != *t) ++z; if (z < b) l->url = name_of(c->p, t + 1, (int)(z - t - 1), 0); }
    else if (u) l->url = css_url(c, u);
    return l->url != 0;
}
static int blend_kw(const char* v) { return in_list(v, "multiply color-burn") ? 1 : in_list(v, "screen color-dodge plus-lighter") ? 2 : in_list(v, "overlay hard-light soft-light") ? 3 : ieq(v, "darken") ? 4 : ieq(v, "lighten") ? 5 : in_list(v, "difference exclusion") ? 6 : 0; }
static BGL* bg_layers(CX* c, const BGV* g)
{
    const char *a, *b; BGL *first = 0, **to = &first; char w[64]; int n = mini(12, list_item(g->img, 0, &a, &b));
    for (int i = 0; i < n; ++i)
    {
        BGL* l = (BGL*)amem(c, sizeof(BGL)); LEN d; const char* q;
        if (!l) break;
        memset(l, 0, sizeof(*l)); l->px = l->py = len_px(0);
        list_item(g->img, i, &a, &b);
        if (!bg_image(c, a, b, l)) continue;
        if (list_item(g->pos, i, &a, &b)) bg_place(c, a, b, &l->px, &l->py);
        if (list_item(g->px, i, &a, &b)) bg_place(c, a, b, &l->px, &d);
        if (list_item(g->py, i, &a, &b)) { bg_place(c, a, b, &d, &l->py); q = piece(c, a, b); if (q && is_num(q)) l->py = d; }
        if (list_item(g->size, i, &a, &b))
        {
            int k = 0;
            for (q = piece(c, a, b); q && k < 2 && word(&q, w, sizeof(w)); ++k) if (ieq(w, "cover")) l->fit = 1; else if (ieq(w, "contain")) l->fit = 2; else set_len(c, w, k ? &l->h : &l->w);
        }
        if (list_item(g->rep, i, &a, &b))
        {
            int k = 0;
            for (q = piece(c, a, b); q && k < 2 && word(&q, w, sizeof(w)); ++k)
            {
                int r = ieq(w, "no-repeat") ? 1 : ieq(w, "round") ? 2 : ieq(w, "space") ? 3 : 0;
                if (ieq(w, "repeat-x")) { l->rx = 0; l->ry = 1; } else if (ieq(w, "repeat-y")) { l->rx = 1; l->ry = 0; }
                else if (k) l->ry = (u8)r; else l->rx = l->ry = (u8)r;
            }
        }
        if (list_item(g->clip, i, &a, &b) && (q = piece(c, a, b))) l->clip = (u8)box_kw(q);
        if (list_item(g->orig, i, &a, &b) && (q = piece(c, a, b))) l->orig = (u8)box_kw(q);
        if (list_item(g->blend, i, &a, &b) && (q = piece(c, a, b))) l->blend = (u8)blend_kw(q);
        *to = l; to = &l->next;
    }
    return first;
}
/* background and mask */
static void bg_short(CX* c, const char* v, BGV* g, u32* bg)
{
    char o[5][500], w[260]; int n[5] = {0, 0, 0, 0, 0}; const char* e = v + slen(v); u32 col;
    memset(g, 0, sizeof(*g)); g->img = v;
    for (const char* s = v; s < e; )
    {
        const char* z = css_until(s, e, ","); int slash = 0, boxes = 0, k0[5]; memcpy(k0, n, sizeof(n));
        #define PUT(i, t) do { int l_ = slen(t); if (n[i] + l_ < 480) { memcpy(o[i] + n[i], t, (unsigned)l_); n[i] += l_; o[i][n[i]++] = ' '; } } while (0)
        while ((s = css_skip(s, z)) < z)
        {
            const char* q = css_until(s, z, " \t\r\n/"); int l = mini(259, (int)(q - s));
            if (*s == '/' ) { slash = 1; ++s; continue; }
            memcpy(w, s, (unsigned)l); w[l] = 0; s = q; const char* u = w;
            if (slash && slash < 3 && (in_list(w, "cover contain auto") || (len_atom(c, &u, &(LEN){0, 0, 0}, 0) && !*u))) { PUT(1, w); if (++slash > 2 || in_list(w, "cover contain")) slash = 0; continue; }
            slash = 0;
            if (find_i(w, "url(") || find_i(w, "gradient(") || find_i(w, "image-set(") || in_list(w, "none scroll fixed local")) continue;
            if (in_list(w, "left right top bottom center") || (u = w, len_atom(c, &u, &(LEN){0, 0, 0}, 0) && !*u)) PUT(0, w);
            else if (in_list(w, "repeat no-repeat repeat-x repeat-y round space")) PUT(2, w);
            else if (box_kw(w)) { if (ieq(w, "text")) { n[3] = k0[3]; PUT(3, w); boxes = 1; } else if (!boxes++) { PUT(3, w); PUT(4, w); } else { n[3] = k0[3]; PUT(3, w); } }
            else if (bg && color_of(c, w, &col)) *bg = col;
        }
        if (n[0] == k0[0]) PUT(0, "0% 0%");
        if (n[1] == k0[1]) PUT(1, "auto");
        if (n[2] == k0[2]) PUT(2, "repeat");
        if (n[3] == k0[3]) PUT(3, "border-box");
        if (n[4] == k0[4]) PUT(4, bg ? "padding-box" : "border-box");
        for (int i = 0; i < 5 && z < e; ++i) if (n[i] < 498) o[i][n[i]++] = ',';
        #undef PUT
        s = z + 1;
    }
    const char** to[5] = {&g->pos, &g->size, &g->rep, &g->clip, &g->orig};
    for (int i = 0; i < 5; ++i) *to[i] = piece(c, o[i], o[i] + n[i]);
}
static void bg_make(CX* c)
{
    STYLE* s = c->s; const char *a, *b, *q; int n = list_item(s->bgv.clip, 0, &a, &b);
    s->bgdirty = 0; s->bgclip = 0;
    if (n && list_item(s->bgv.clip, n - 1, &a, &b) && (q = piece(c, a, b))) s->bgclip = (u8)box_kw(q);     /* the one of the colour */
    s->bgl = s->bgv.img ? bg_layers(c, &s->bgv) : 0; s->mkl = s->mkv.img ? bg_layers(c, &s->mkv) : 0;
    s->bil = 0;
    if (s->bimg && (s->bil = (BGL*)amem(c, sizeof(BGL)))) { memset(s->bil, 0, sizeof(BGL)); if (!bg_image(c, s->bimg, s->bimg + slen(s->bimg), s->bil)) s->bil = 0; }
}
static int img_slot(WL_PAGE* p, const char* url);
static void bg_slots(WL_PAGE* p, STYLE* s)
{
    for (BGL* l = s->bgl; l; l = l->next) if (l->url) l->img = img_slot(p, l->url);
    for (BGL* l = s->mkl; l; l = l->next) if (l->url) l->img = img_slot(p, l->url);
    if (s->bil && s->bil->url) s->bil->img = img_slot(p, s->bil->url);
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
#define MAXMATCH 300
enum { L_STR = 15, L_OPEN, L_SHUT };
/* Kinds of list-style-type: 0 none 1 disc 2 decimal 3 circle 4 square 5 a 6 A 7 i 8 I 9 01 10 greek 11 hangul 12 hangul consonants 13 cjk 14 korean 15 a text 16 17 triangles; -1 unknown */
static int list_kind(const char* v)
{
    static const char* const k[] = {"none", "disc", "decimal", "circle", "square", "lower-alpha", "upper-alpha", "lower-roman", "upper-roman", "decimal-leading-zero", "lower-greek", "hangul", "hangul-consonant", "cjk-decimal", "korean-hangul-formal", "", "disclosure-open", "disclosure-closed"};
    for (int i = 0; i < 18; ++i) if (ieq(v, k[i])) return i;
    return ieq(v, "lower-latin") ? 5 : ieq(v, "upper-latin") ? 6 : in_list(v, "cjk-ideographic simp-chinese-informal trad-chinese-informal korean-hanja-informal") ? 13 : -1;
}
static int deco_style(const char* v) { return ieq(v, "solid") ? 2 : ieq(v, "dashed") ? 3 : ieq(v, "dotted") ? 4 : ieq(v, "double") ? 5 : ieq(v, "wavy") ? 6 : 0; }
static int border_style(const char* v)      /* 1 none, 2 solid, 3 dashed, 4 dotted, 5 double, 6 groove, 7 ridge, 8 inset, 9 outset */
{
    if (in_list(v, "none hidden")) return 1;
    if (ieq(v, "double")) return 5;
    if (ieq(v, "solid")) return 2;
    if (in_list(v, "groove ridge")) return low(*v) == 'g' ? 6 : 7;
    if (in_list(v, "inset outset")) return low(*v) == 'i' ? 8 : 9;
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
    float up = c->up ? c->up->fs : 16 * c->p->zoom, own = c->s->fs; LEN l; const char* z = v;
    c->s->fsnew = 1;
    while (*z && low(*z) != 'm' && *z != '%') ++z;
    if (is_num(v) && !(*z == '%' || (z > v && low(z[-1]) == 'e' && (z < v + 2 || low(z[-2]) != 'r' || 1)))) c->s->fsabs = 1;
    for (int i = 0; i < 8; ++i) if (ieq(v, k[i].n)) { c->s->fs = k[i].px * c->p->zoom; c->s->fsabs = 0; return; }
    if (ieq(v, "smaller")) own = up * 0.83f;
    else if (ieq(v, "larger")) own = up * 1.2f;
    else { c->s->fs = up; if (len_atom(c, &v, &l, 0)) own = l.v + l.p * up / 100; }
    c->s->fs = !(own > 0) ? 0 : own > 1000 ? 1000 : own;
}
static void font_weight(CX* c, const char* v)
{
    int up = c->up ? c->up->wght : 400;
    if (starts(v, "bolder")) c->s->wght = (short)(up < 400 ? 400 : up < 600 ? 700 : 900);
    else if (starts(v, "lighter")) c->s->wght = (short)(up >= 800 ? 700 : up >= 600 ? 400 : 100);
    else if (starts(v, "bold")) c->s->wght = 700;
    else if (starts(v, "normal")) c->s->wght = 400;
    else if (is_digit(*v)) { int w = (int)css_num(&v); if (w >= 1 && w <= 1000) c->s->wght = (short)w; }
}
static int has_unit(const char* v) { for (; *v; ++v) if (*v == '%' || low((u8)*v) >= 'a') return 1; return 0; }
static void line_height(CX* c, const char* v)
{
    const char* s = v; LEN l;
    if (starts(v, "normal")) c->s->lh = LH_NORMAL;
    else if (len_atom(c, &s, &l, 0)) c->s->lh = !has_unit(v) ? -(l.v > 0 ? bound(l.v, 50) : 0.001f) : bound(l.v + l.p * c->s->fs / 100, 5000);
}

static void apply_inherit(STYLE* s, const STYLE* up, int prop)
{
    switch (prop)
    {
        case PR_COLOR: s->color = up->color; break;
        case PR_FS: s->fs = up->fs; s->fsabs = up->fsabs; s->fsnew = 1; break;
        case PR_LH: s->lh = up->lh; break;
        case PR_FW: s->wght = up->wght; break;
        case PR_FF: s->ff = up->ff; break;
        case PR_FONT: s->fs = up->fs; s->fsabs = up->fsabs; s->fsnew = 1; s->wght = up->wght; s->ff = up->ff; s->lh = up->lh; s->italic = up->italic; break;
        case PR_TA: s->align = up->align; break;
        case PR_BG: case PR_BGC: s->bg = up->bg; break;
        case PR_DISPLAY: s->disp = up->disp; break;
        case PR_WIDTH: s->w = up->w; break;
        case PR_HEIGHT: s->h = up->h; break;
        case PR_VA: s->valign = up->valign; break;
        case PR_BOXS: s->bbox = up->bbox; break;
        case PR_TD: case PR_TDL: s->deco = up->deco; s->dcol = up->dcol; s->dcolset = up->dcolset; s->dstyle = up->dstyle; s->dthick = up->dthick; break;
        case PR_LST: case PR_LSTT: s->lstyle = up->lstyle; s->lsin = up->lsin; s->lstr = up->lstr; break;
        case PR_ACC: s->accent = up->accent; break;
        case PR_TAL: s->tal = up->tal; break;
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

static int trans_mask(const char* v) { return ieq(v, "all") ? 15 : ieq(v, "opacity") ? 1 : in_list(v, "transform translate rotate scale") ? 2 : ieq(v, "color") ? 4 : in_list(v, "background background-color") ? 8 : 0; }
static float secs(const char* v) { const char* e = v + slen(v); float x = 0; if (*v == '+') ++v; int neg = *v == '-'; if (neg) ++v; if (is_digit(*v) || *v == '.') x = css_num(&v); (void)e; if (starts(v, "ms")) x /= 1000; return neg ? -x : x; }
static void one_transform(STYLE* s, CX* c)      /* translate, rotate and scale as properties of their own */
{
    char o[400]; int n = 0;
    if (!s->rot && !s->scl && !s->trl) return;
    o[0] = 0;
    if (s->trl && !ieq(s->trl, "none")) { char w[4][96]; if (box4(s->trl, w)) n += snprintf(o + n, 120, "translate(%.50s,%.50s) ", w[0], ieq(w[0], w[1]) && !find_i(s->trl, " ") ? "0" : w[1]); }
    if (s->rot && !ieq(s->rot, "none")) n += snprintf(o + n, 80, "rotate(%.40s) ", s->rot);
    if (s->scl && !ieq(s->scl, "none")) { char w[4][96]; if (box4(s->scl, w)) n += snprintf(o + n, 100, "scale(%.40s,%.40s) ", w[0], w[1]); }
    if (s->xform) n += snprintf(o + n, 100, "%.99s", s->xform);
    if (n) s->xform = pstr(&c->p->lay, o, mini(n, 399));
}

/* "a / b" for one direction, or "row / column / row end / column end"; a name alone stands for all sides */
static void grid_sides(CX* c, const char* v, const char** a, const char** b, const char** a2, const char** b2)
{
    const char *part[4] = {0, 0, 0, 0}, *e = v + slen(v); int n = 0;
    while (v < e && n < 4) { const char *z = css_until(v, e, "/"), *t = css_skip(v, z); part[n++] = pstr(&c->p->lay, t, (int)(z - t)); v = z + 1; }
    #define NAMED(x) ((x) && (x)[0] && !is_digit((x)[0]) && (x)[0] != '-' && (x)[0] != '+' && !starts((x), "span") && !starts((x), "auto") ? (x) : 0)
    if (!part[1]) part[1] = NAMED(part[0]);
    if (a2) { if (!part[2]) part[2] = NAMED(part[0]); if (!part[3]) part[3] = NAMED(part[1]); *a2 = part[2]; *b2 = part[3]; }
    #undef NAMED
    *a = part[0]; *b = part[1];
}
/* grid-template and grid */
static void grid_short(CX* c, const char* v, int all)
{
    STYLE* s = c->s; const char *e = v + slen(v), *sl = css_until(v, e, "/"); int quoted = 0;
    const char *l = pstr(&c->p->lay, v, (int)(sl - v)), *r = sl < e ? css_skip(sl + 1, e) : 0;
    s->gcols = s->grows = s->gareas = 0;
    if (all) { s->gauto = s->gacols = 0; s->gflow = 0; }
    if (!l || ieq(v, "none") || ieq(v, "initial") || ieq(v, "unset")) return;
    for (const char* q = l; *q; ++q) quoted |= *q == '"' || *q == '\'';
    if (quoted)
    {
        int n = slen(l), k = 0, open = 0; char* o = (char*)lmem(c->p, (unsigned)(n * 7 + 8)); char w[256];
        if (!o) return;
        s->gareas = l;
        for (const char* q = l; word(&q, w, sizeof(w)); )      /* rows without a height are automatic */
        {
            if (w[0] == '"' || w[0] == '\'') { if (open) { memcpy(o + k, "auto ", 5); k += 5; } open = 1; }
            else { if (w[0] != '[') open = 0; int z = slen(w); memcpy(o + k, w, (unsigned)z); k += z; o[k++] = ' '; }
        }
        if (open) memcpy(o + k, "auto", 4);
        s->grows = o; s->gcols = r;
        return;
    }
    if (all && find_i(l, "auto-flow")) { const char* q = find_i(l, "auto-flow") + 9; s->gflow = find_i(l, "dense") ? 2 : 0; if (find_i(q, "dense")) q = find_i(q, "dense") + 5; while (is_sp((u8)*q)) ++q; s->gauto = *q ? q : 0; s->gcols = r; return; }
    s->grows = l;
    if (all && r && find_i(r, "auto-flow")) { const char* q = find_i(r, "auto-flow") + 9; s->gflow = (u8)(1 | (find_i(r, "dense") ? 2 : 0)); if (find_i(q, "dense")) q = find_i(q, "dense") + 5; while (is_sp((u8)*q)) ++q; s->gacols = *q ? q : 0; return; }
    s->gcols = r;
}

static void apply(CX* c, int prop, const char* v)
{
    STYLE* s = c->s; char w[4][96], one[256]; LEN l; u32 col; float x;
    if (ieq(v, "inherit")) { if (c->up) apply_inherit(s, c->up, prop); return; }
    #define IS(x) ieq(v, x)
    switch (prop)
    {
        case PR_DISPLAY: s->disp = (u8)display_kw(v, s->disp); s->igrid = (u8)IS("inline-grid"); break;
        case PR_POSITION: s->sticky = !!find_i(v, "sticky"); s->pos = IS("relative") || s->sticky ? P_REL : IS("absolute") ? P_ABS : IS("fixed") ? P_FIXED : P_STATIC; break;
        case PR_FLOAT: s->flt = IS("left") || IS("inline-start") ? 1 : IS("right") || IS("inline-end") ? 2 : 0; break;
        case PR_CLEAR: s->clr = IS("left") ? 1 : IS("right") ? 2 : IS("both") ? 3 : 0; break;
        case PR_WIDTH: s->wfit = find_i(v, "fit-content") == v || find_i(v, "-content") == v + 3 || find_i(v, "-moz-fit") == v; if (s->wfit) s->w = len_auto(); else set_len(c, v, &s->w); break;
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
            s->bg = 0; s->bgdirty = 1; memset(&s->bgv, 0, sizeof(s->bgv));
            { const char* z = v; if (word(&z, one, sizeof(one)) && !*css_skip(z, z + slen(z)) && color_of(c, v, &col)) { s->bg = col; break; } }
            if (!IS("none") && !IS("0")) bg_short(c, v, &s->bgv, &s->bg);
            break;
        case PR_BGC: if (color_of(c, v, &col)) s->bg = col; break;
        case PR_BGI: s->bgv.img = v; s->bgdirty = 1; break;
        case PR_BGS: s->bgv.size = v; s->bgdirty = 1; break;
        case PR_BGR: s->bgv.rep = v; s->bgdirty = 1; break;
        case PR_BGP: s->bgv.pos = v; s->bgv.px = s->bgv.py = 0; s->bgdirty = 1; break;
        case PR_BGPX: s->bgv.px = v; s->bgdirty = 1; break;
        case PR_BGPY: s->bgv.py = v; s->bgdirty = 1; break;
        case PR_BGCLIP: s->bgv.clip = v; s->bgdirty = 1; break;
        case PR_BGO: s->bgv.orig = v; s->bgdirty = 1; break;
        case PR_BGB: s->bgv.blend = v; s->bgdirty = 1; break;
        case PR_MASK: memset(&s->mkv, 0, sizeof(s->mkv)); if (!IS("none")) bg_short(c, v, &s->mkv, 0); s->bgdirty = 1; break;
        case PR_MKI: s->mkv.img = v; if (!s->mkv.orig) s->mkv.orig = "border-box"; s->bgdirty = 1; break;
        case PR_MKP: s->mkv.pos = v; s->bgdirty = 1; break;
        case PR_MKS: s->mkv.size = v; s->bgdirty = 1; break;
        case PR_MKR: s->mkv.rep = v; s->bgdirty = 1; break;
        case PR_MKC: s->mkv.clip = v; s->bgdirty = 1; break;
        case PR_MKO: s->mkv.orig = v; s->bgdirty = 1; break;
        case PR_BIS: s->bimg = IS("none") ? 0 : v; s->bgdirty = 1; break;
        case PR_BII: s->bislice = v; break;
        case PR_BIR: s->birep = v; break;
        case PR_BIMG:
        {
            const char *q = v, *e = v + slen(v), *num = 0, *numE = 0; int slash = 0;
            s->bimg = IS("none") ? 0 : v; s->bislice = s->birep = 0; s->bgdirty = 1;
            while ((q = css_skip(q, e)) < e)
            {
                const char* z = css_until(q, e, " \t\r\n/");
                if (*q == '/') { slash = 1; ++q; continue; }
                if (!slash && (is_num(q) || starts(q, "fill"))) { if (!num) num = q; numE = z; }
                else if (starts(q, "round") || starts(q, "repeat") || starts(q, "stretch") || starts(q, "space")) { if (starts(q, "repeating")) { q = z; continue; } s->birep = piece(c, q, e); break; }
                q = z;
            }
            if (num) s->bislice = piece(c, num, numE);
            break;
        }
        case PR_APP: s->noapp = IS("none"); break;
        case PR_DIR: s->rtl = IS("rtl"); break;
        case PR_TWRAP: s->tbal = IS("balance"); if (IS("nowrap")) s->ws = WS_NOWRAP; break;
        case PR_CONT: { const char *e = v + slen(v), *z = css_until(v, e, "/"); s->cname = piece(c, v, z); s->ctype = z < e ? (find_i(z, "inline-size") ? 1 : find_i(z, "size") ? 2 : 0) : 0; if (s->cname && ieq(s->cname, "none")) s->cname = 0; break; }
        case PR_CTYPE: s->ctype = IS("inline-size") ? 1 : IS("size") ? 2 : 0; break;
        case PR_CNAME: s->cname = IS("none") ? 0 : v; break;
        case PR_OPOS: s->opos = v; break;
        case PR_IREND: s->pixel = (u8)(IS("pixelated") || find_i(v, "crisp-edges")); break;
        case PR_BIN: set_border(c, v, 1, 2); set_border(c, v, 3, 4); break;
        case PR_BBL: set_border(c, v, 0, 1); set_border(c, v, 2, 3); break;
        case PR_BINW: case PR_BBLW: if (box4(v, w)) for (int i = 0; i < 2; ++i) if (border_w(c, w[i], &x)) s->bw[prop == PR_BINW ? 3 - 2 * i : 2 * i] = x; break;
        case PR_BINS: case PR_BBLS: if (box4(v, w)) for (int i = 0; i < 2; ++i) if (border_style(w[i])) s->bs[prop == PR_BINS ? 3 - 2 * i : 2 * i] = (u8)border_style(w[i]); break;
        case PR_BINC: case PR_BBLC: if (box4(v, w)) for (int i = 0; i < 2; ++i) if (color_of(c, w[i], &col)) s->bc[prop == PR_BINC ? 3 - 2 * i : 2 * i] = col; break;
        case PR_INSI: if (box4(v, w)) { set_len(c, w[0], &s->off[3]); set_len(c, w[1], &s->off[1]); } break;
        case PR_INSB: if (box4(v, w)) { set_len(c, w[0], &s->off[0]); set_len(c, w[1], &s->off[2]); } break;
        case PR_FONT:
        {
            const char* q = v; int sized = 0;
            s->wght = 400; s->italic = 0;
            while (!sized && word(&q, one, sizeof(one)))
            {
                if (in_list(one, "bold bolder lighter") || (is_digit(*one) && !has_unit(one))) font_weight(c, one);
                else if (in_list(one, "italic oblique")) s->italic = 1;
                else if ((is_digit(*one) || *one == '.') && has_unit(one))
                {
                    char* z = one;
                    while (*z && *z != '/') ++z;
                    int has = *z; *z = 0;
                    font_size(c, one); sized = 1;
                    if (has) line_height(c, z + 1); else s->lh = LH_NORMAL;
                }
            }
            while (is_sp((u8)*q)) ++q;
            if (*q == '/') { ++q; if (word(&q, one, sizeof(one))) line_height(c, one); while (is_sp((u8)*q)) ++q; }
            s->ff = *q ? name_of(c->p, q, slen(q), 0) : 0;
            break;
        }
        case PR_FS: font_size(c, v); break;
        case PR_FW: font_weight(c, v); break;
        case PR_FSTYLE: s->italic = !IS("normal"); break;
        case PR_FF: s->ff = name_of(c->p, v, slen(v), 0); break;
        case PR_LH: line_height(c, v); break;
        case PR_TA: s->aleft = IS("left"); s->align = find_i(v, "center") ? 1 : IS("right") || IS("end") ? 2 : IS("justify") ? 3 : 0; break;
        case PR_TD: s->dcolset = 0; s->dstyle = 0; s->dthick = 0;       /* fall through */
        case PR_TDL:
        {
            char w[128]; const char* z = v; u32 col; LEN l; const char* e; int k;
            s->deco = 0;
            while (word(&z, w, sizeof(w)))
            {
                if (ieq(w, "underline")) s->deco |= 1; else if (ieq(w, "line-through")) s->deco |= 2; else if (ieq(w, "overline")) s->deco |= 4;
                else if (prop == PR_TDL || in_list(w, "none auto from-font blink initial")) {}
                else if ((k = deco_style(w))) s->dstyle = (u8)k;
                else if (color_of(c, w, &col)) { s->dcol = col; s->dcolset = 1; }
                else if (e = w, len_calc(c, &e, &l, 0)) s->dthick = l.v + l.p * s->fs / 100;
            }
            break;
        }
        case PR_DCOL: if (color_of(c, v, &col)) { s->dcol = col; s->dcolset = 1; } break;
        case PR_TDS: s->dstyle = (u8)deco_style(v); break;
        case PR_TDT: { const char* e = v; LEN l; s->dthick = is_num(v) && len_calc(c, &e, &l, 0) ? l.v + l.p * s->fs / 100 : 0; break; }
        case PR_UOFF: { const char* e = v; LEN l; s->uofs = 0; if (is_num(v) && len_calc(c, &e, &l, 0)) { s->uoff = l.v + l.p * s->fs / 100; s->uofs = 1; } break; }
        case PR_TAL: s->tal = IS("center") ? 1 : IS("right") || IS("end") ? 2 : IS("justify") ? 3 : IS("left") || IS("start") ? 4 : 0; break;
        case PR_LSTP: s->lsin = IS("inside"); break;
        case PR_CAPS: s->capb = IS("bottom"); break;
        case PR_HYPH: s->hyph = IS("none"); break;
        case PR_TABS: { const char* e = v; float t = is_digit(*v) ? css_num(&e) : 8; s->tabs = (u8)(starts(e, "px") ? t / char_width(' ', s) + 0.5f : bound(t, 100)); if (!s->tabs) s->tabs = 1; break; }
        case PR_ACC: s->accent = color_of(c, v, &col) ? col : 0; break;
        case PR_QUOT: s->quotes = IS("auto") ? 0 : v; break;
        case PR_CRULE: { char w[128]; const char* z = v; float x; int k; s->crw = 3 * c->p->zoom; s->crs = 1; s->crc = 0; while (word(&z, w, sizeof(w))) if (border_w(c, w, &x)) s->crw = x; else if ((k = border_style(w))) s->crs = (u8)k; else if (color_of(c, w, &col)) s->crc = col; if (!s->crc) s->crc = s->color; break; }
        case PR_CRW: { float x; if (border_w(c, v, &x)) s->crw = x; break; }
        case PR_CRS: s->crs = (u8)border_style(v); if (s->crw <= 0) s->crw = 3 * c->p->zoom; if (!s->crc) s->crc = s->color; break;
        case PR_CRC: if (color_of(c, v, &col)) s->crc = col; break;

        case PR_TT: s->transform = IS("uppercase") ? 1 : IS("lowercase") ? 2 : IS("capitalize") ? 3 : 0; break;
        case PR_WS: s->ws = IS("nowrap") ? WS_NOWRAP : IS("pre") ? WS_PRE : IS("pre-wrap") || IS("break-spaces") ? WS_PREWRAP : IS("pre-line") ? WS_PRELINE : WS_NORMAL; break;
        case PR_OVF: s->ovf = starts(v, "visible") ? 0 : find_i(v, "auto") || find_i(v, "scroll") ? 2 : 1; break;
        case PR_OPAC: if (len_atom(c, &v, &l, 0)) { x = l.p != 0 ? l.p / 100 : l.v; x = !(x > 0) ? 0 : x > 1 ? 1 : x; if (c->anim) s->lop = x; else s->opac = x; } break;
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
        case PR_JC: s->justify = (u8)align_kw(v); s->jset = !starts(v, "normal"); break;
        case PR_AI: s->aitems = (u8)align_kw(v); break;
        case PR_PI: case PR_PSELF:
        {
            char one[40]; int a = A_STRETCH, b;
            if (!word(&v, one, sizeof(one))) break;
            a = b = align_kw(one); if (word(&v, one, sizeof(one))) b = align_kw(one);
            if (prop == PR_PI) { s->aitems = (u8)a; s->jitems = (u8)b; } else { s->aself = (u8)a; s->jself = (u8)b; }
            break;
        }
        case PR_JI: s->jitems = (u8)align_kw(v); break;
        case PR_JS: s->jself = (u8)align_kw(v); break;
        case PR_TLAY: s->tfix = (u8)IS("fixed"); break;
        case PR_GAR: s->gauto = IS("auto") ? 0 : pstr(&c->p->lay, v, slen(v)); break;
        case PR_AS: s->aself = (u8)align_kw(v); break;
        case PR_AC: s->acontent = (u8)align_kw(v); break;
        case PR_PLACEC: if (word(&v, one, sizeof(one))) { s->acontent = s->justify = (u8)align_kw(one); s->jset = !ieq(one, "normal"); if (word(&v, one, sizeof(one))) s->justify = (u8)align_kw(one); } break;
        case PR_ORDER: s->order = (int)bound(css_num(&v), 100000); break;
        case PR_GAP: if (box4(v, w)) { set_len(c, w[0], &s->gapy); set_len(c, w[1], &s->gapx); } break;
        case PR_CGAP: set_len(c, v, &s->gapx); break;
        case PR_RGAP: set_len(c, v, &s->gapy); break;
        case PR_GTC: s->gcols = v; break;
        case PR_GTR: s->grows = v; break;
        case PR_GTA: s->gareas = v; break;
        case PR_GC: grid_sides(c, v, &s->gcol, &s->gce, 0, 0); break;
        case PR_GR: grid_sides(c, v, &s->growp, &s->gre, 0, 0); break;
        case PR_GA: grid_sides(c, v, &s->growp, &s->gcol, &s->gre, &s->gce); break;
        case PR_GCS: s->gcol = v; break;
        case PR_GCE: s->gce = v; break;
        case PR_GRS: s->growp = v; break;
        case PR_GRE: s->gre = v; break;
        case PR_GAC: s->gacols = IS("auto") ? 0 : v; break;
        case PR_GFLOW: s->gflow = (u8)((find_i(v, "column") ? 1 : 0) | (find_i(v, "dense") ? 2 : 0)); break;
        case PR_GTEMP: case PR_GRID: grid_short(c, v, prop == PR_GRID); break;
        case PR_LST: case PR_LSTT:
        {
            char w[128]; const char* z = v; int k;
            if (prop == PR_LST) { s->lsin = 0; s->lstyle = 1; }
            while (word(&z, w, sizeof(w)))
                if (ieq(w, "inside") || ieq(w, "outside")) s->lsin = ieq(w, "inside");
                else if (*w == '"' || *w == '\'') { s->lstyle = L_STR; s->lstr = piece(c, v, v + slen(v)); while (s->lstr && *s->lstr && *s->lstr != *w) ++s->lstr; }
                else if ((k = list_kind(w)) >= 0) s->lstyle = (u8)k;
            break;
        }

        case PR_VA: s->valign = IS("middle") ? 1 : IS("top") || IS("text-top") ? 2 : IS("bottom") || IS("text-bottom") ? 3 : IS("super") ? 4 : IS("sub") ? 5 : 0; break;
        case PR_RAD:
        {
            const char *e = v + slen(v), *z = css_until(v, e, "/"), *q = piece(c, v, z);
            if (q && box4(q, w)) for (int i = 0; i < 4; ++i) { s->rr[i] = len_px(0); set_len(c, w[i], &s->rr[i]); s->ry[i] = len_auto(); }
            if (z < e && (q = piece(c, z + 1, e)) && box4(q, w)) for (int i = 0; i < 4; ++i) { s->ry[i] = len_px(0); set_len(c, w[i], &s->ry[i]); }
            break;
        }
        case PR_RTL: case PR_RTR: case PR_RBR: case PR_RBL:
            if (!box4(v, w)) break;
            s->rr[prop - PR_RTL] = len_px(0); set_len(c, w[0], &s->rr[prop - PR_RTL]); s->ry[prop - PR_RTL] = len_auto();
            if (!ieq(w[0], w[1])) set_len(c, w[1], &s->ry[prop - PR_RTL]);
            break;
        case PR_FIT: s->fit = IS("cover") ? 1 : IS("contain") ? 2 : IS("none") ? 3 : IS("scale-down") ? 4 : 0; break;
        case PR_TO: s->ellipsis = !!find_i(v, "ellipsis"); break;
        case PR_SHADOW:
        {
            const char *q = v, *end = v + slen(v);
            s->nsh = 0; s->shy = s->shblur = 0;
            if (IS("none")) break;
            s->sh = (SHADOW*)chunk_alloc(c->p->am ? c->p->am : &c->p->lay, 4 * sizeof(SHADOW));
            while (s->sh && q < end && s->nsh < 4)
            {
                const char* e = css_until(q, end, ","); int k = 0; float n[4] = {0, 0, 0, 0}; SHADOW* h = &s->sh[s->nsh];
                h->col = s->color; h->inset = 0;
                while (q < e && word(&q, one, sizeof(one))) { const char* z = one; if (ieq(one, "inset")) h->inset = 1; else if (color_of(c, one, &col)) h->col = col; else if (k < 4 && len_atom(c, &z, &l, 0)) { n[k] = bound(l.v, k == 3 ? 8000 : 300); ++k; } }
                h->x = (int)n[0]; h->y = (int)n[1]; h->blur = maxi(0, mini(80, (int)(n[2] + 0.5f))); h->spread = (int)n[3];
                if (k >= 2 && h->col >> 24)
                {
                    ++s->nsh;
                    if (!h->inset) { s->shy = maxi(s->shy, maxi(h->y < 0 ? -h->y : h->y, h->x < 0 ? -h->x : h->x)); s->shblur = maxi(s->shblur, h->blur + maxi(0, h->spread)); }
                }
                q = e < end ? e + 1 : e;
            }
            break;
        }
        case PR_TRANSFORM:
        {
            const char* t = find_i(v, "translate");
            s->tx = s->ty = len_auto(); s->xform = 0;
            if (IS("none") || IS("initial") || IS("unset")) break;
            /* A move at the start is part of the layout, so that clicks find the box; the rest is done when painting */
            if (c->anim || t != v) { s->xform = v; break; }
            { const char* e = v; int d = 0; while (*e) { if (*e == '(') ++d; if (*e++ == ')' && --d <= 0) break; } while (is_sp((u8)*e)) ++e; if (*e) s->xform = e; }
            int ax = low(t[9]);
            while (*t && *t != '(') ++t;
            if (*t) ++t;
            if (len_atom(c, &t, &l, 0)) { l.v = bound(l.v, 100000); l.p = bound(l.p, 10000); if (ax == 'y') s->ty = l; else s->tx = l; }
            while (is_sp((u8)*t)) ++t;
            if ((ax == '(' || ax == '3') && *t == ',') { ++t; if (len_atom(c, &t, &l, 0)) { l.v = bound(l.v, 100000); l.p = bound(l.p, 10000); s->ty = l; } }
            break;
        }
        case PR_CONTENT: s->content = v; break;
        case PR_XORG: s->xorg = v; break;
        case PR_ROT: s->rot = v; break;
        case PR_SCL: s->scl = v; break;
        case PR_TRL: s->trl = v; break;
        case PR_FILTER: s->filter = IS("none") || IS("initial") ? 0 : v; break;
        case PR_CLIP: s->clipp = starts(v, "polygon") || starts(v, "circle") || starts(v, "ellipse") || starts(v, "inset") ? v : 0; break;
        case PR_BACK: s->back = IS("none") ? 0 : v; break;
        case PR_BLEND: s->blend = IS("multiply") || IS("color-burn") ? 1 : IS("screen") || IS("color-dodge") || IS("plus-lighter") ? 2 : IS("overlay") || IS("hard-light") || IS("soft-light") ? 3 : IS("darken") ? 4 : IS("lighten") ? 5 : IS("difference") || IS("exclusion") ? 6 : 0; break;
        case PR_OUT:
            s->ow = 3; s->outs = 1; s->ocol = s->color;
            while (word(&v, one, sizeof(one))) { if (border_w(c, one, &x)) s->ow = x; else if (border_style(one) || ieq(one, "auto")) s->outs = (u8)(border_style(one) ? border_style(one) : 2); else if (color_of(c, one, &col)) s->ocol = col; }
            if (s->outs == 1) s->ow = 0;
            break;
        case PR_OUTW: if (border_w(c, v, &x)) s->ow = x; break;
        case PR_OUTS: s->outs = (u8)(border_style(v) ? border_style(v) : 2); if (!s->ow && s->outs > 1) s->ow = 3; if (s->outs == 1) s->ow = 0; break;
        case PR_OUTC: if (color_of(c, v, &col)) s->ocol = col; break;
        case PR_OUTO: if (len_atom(c, &v, &l, 0)) s->ooff = bound(l.v, 200); break;
        case PR_TSH:
        {
            int k = 0; float n[3] = {0, 0, 0}; const char *q = v, *e = css_until(v, v + slen(v), ",");
            s->tscol = 0;
            if (IS("none")) break;
            s->tscol = s->color;
            while (q < e && word(&q, one, sizeof(one))) { const char* z = one; if (color_of(c, one, &col)) s->tscol = col; else if (k < 3 && len_atom(c, &z, &l, 0)) n[k++] = bound(l.v, 60); }
            s->tsx = (int)n[0]; s->tsy = (int)n[1]; s->tsb = (int)n[2];
            break;
        }
        case PR_CLAMP: s->clampn = (u8)maxi(0, mini(200, (int)css_num(&v))); break;
        case PR_COLC: s->cols = (u8)(IS("auto") ? 0 : maxi(0, mini(20, (int)css_num(&v)))); break;
        case PR_COLW: set_len(c, v, &s->colw); break;
        case PR_COLS: while (word(&v, one, sizeof(one))) { if (is_digit(*one) && !has_unit(one)) { const char* z = one; s->cols = (u8)mini(20, (int)css_num(&z)); } else set_len(c, one, &s->colw); } break;
        case PR_CRESET: s->creset = v; break;
        case PR_CINC: s->cinc = v; break;
        case PR_TRANS:
        {
            /* The longest one counts for all that change */
            const char* e = v; s->trd = s->trw = 0; s->trm = 0; s->trez = 0;
            while (*e)
            {
                const char* z = css_until(e, e + slen(e), ","); float d = 0, w = 0; int k = 0, m = 15;
                while (e < z && word(&e, one, sizeof(one)))
                {
                    { int l = slen(one); if (l && one[l - 1] == ',') one[l - 1] = 0; }
                    if (is_digit(*one) || *one == '.') { if (k++) w = secs(one); else d = secs(one); }
                    else if (in_list(one, "ease ease-in ease-out ease-in-out linear step-start step-end") || starts(one, "cubic-") || starts(one, "steps(")) s->trez = nm(c->p, one);
                    else m = trans_mask(one);
                }
                if (d > 0) { s->trm |= (u8)m; if (d + w > s->trd + s->trw) { s->trd = d; s->trw = w; } }
                e = z; if (*e == ',') ++e;
            }
            break;
        }
        case PR_TRPROP: { const char* e = v; s->trm = 0; while (word(&e, one, sizeof(one))) { int l = slen(one); if (l && one[l - 1] == ',') one[l - 1] = 0; s->trm |= (u8)trans_mask(one); } break; }
        case PR_TRDUR: s->trd = secs(v); if (!s->trm) s->trm = 15; break;
        case PR_TRDEL: s->trw = secs(v); break;
        case PR_TREASE: s->trez = nm(c->p, v); break;
        case PR_ANIM:
        {
            const char* e = css_until(v, v + slen(v), ","); int k = 0;
            s->aname = 0; s->adur = s->adelay = 0; s->aiter = 1; s->adir = s->afill = s->apause = 0; s->aease = 0;
            while (v < e && word(&v, one, sizeof(one)))
            {
                if ((is_digit(*one) || *one == '.' || *one == '-') && one[1 + (one[1] != 0) * 0] != '-' && find_i(one, "s") && !find_i(one, "(")) { if (k++) s->adelay = secs(one); else s->adur = secs(one); }
                else if (is_digit(*one)) { const char* z = one; s->aiter = css_num(&z); }
                else if (ieq(one, "infinite")) s->aiter = -1;
                else if (in_list(one, "ease ease-in ease-out ease-in-out linear step-start step-end") || starts(one, "cubic-") || starts(one, "steps(")) s->aease = nm(c->p, one);
                else if (ieq(one, "reverse")) s->adir = 1; else if (ieq(one, "alternate")) s->adir = 2; else if (ieq(one, "alternate-reverse")) s->adir = 3;
                else if (ieq(one, "forwards")) s->afill |= 1; else if (ieq(one, "backwards")) s->afill |= 2; else if (ieq(one, "both")) s->afill = 3;
                else if (ieq(one, "paused")) s->apause = 1;
                else if (!in_list(one, "none normal running initial inherit unset")) s->aname = nm(c->p, one);
            }
            break;
        }
        case PR_ANAME: s->aname = IS("none") ? 0 : v; break;
        case PR_ADUR: s->adur = secs(v); break;
        case PR_ADELAY: s->adelay = secs(v); break;
        case PR_AITER: s->aiter = starts(v, "infinite") ? -1 : css_num(&v); break;
        case PR_ADIR: s->adir = starts(v, "reverse") ? 1 : starts(v, "alternate-") ? 3 : starts(v, "alternate") ? 2 : 0; break;
        case PR_AFILL: s->afill = starts(v, "forwards") ? 1 : starts(v, "backwards") ? 2 : starts(v, "both") ? 3 : 0; break;
        case PR_AEASE: s->aease = v; break;
        case PR_ASTATE: s->apause = starts(v, "paused"); break;
        case PR_RATIO:
        {
            float a = css_num(&v), b = 1;
            while (is_sp((u8)*v)) ++v;
            if (*v == '/') { ++v; while (is_sp((u8)*v)) ++v; b = css_num(&v); }
            s->ratio = a > 0 && b > 0 ? a / b : 0;
            if (s->ratio > 1000 || s->ratio < 0.001f) s->ratio = 0;
            break;
        }
        case PR_WSP: if (IS("normal")) s->wspace = 0; else if (len_atom(c, &v, &l, 0)) s->wspace = bound(l.v, 200); break;
        case PR_BCOL: s->collapse = starts(v, "collapse"); break;
        case PR_BSP: if (len_atom(c, &v, &l, 0)) { s->bspx = s->bspy = (short)bound(l.v, 200); while (is_sp((u8)*v)) ++v; if (*v && len_atom(c, &v, &l, 0)) s->bspy = (short)bound(l.v, 200); } break;
        case PR_LSP: if (IS("normal")) s->lspace = 0; else if (len_atom(c, &v, &l, 0)) s->lspace = bound(l.v, 100); break;
        case PR_WB: s->wbreak = IS("break-all") || IS("break-word") || IS("anywhere") ? 1 : IS("keep-all") ? 2 : 0; break;
    }
    #undef IS
}

/* ============================================================ cascade */
static const char g_ua[] =
"html,body,div,p,h1,h2,h3,h4,h5,h6,ul,ol,dl,dt,dd,form,header,footer,nav,section,article,aside,main,figure,figcaption,blockquote,pre,hr,fieldset,address,details,center,legend,menu,hgroup,search,xmp{display:block}"
"head,script,style,title,meta,link,template,base,source,track,param,area,datalist,option,optgroup,dialog,noframes,noscript{display:none}dialog[open]{display:block;position:absolute;left:0;right:0;margin:auto;width:fit-content;height:fit-content;background:#fff;color:#000;border:3px solid;padding:1em}"
"body{margin:8px}p,ul,ol,dl,pre{margin:1em 0}blockquote,figure{margin:1em 40px}ul,ol,menu{padding-left:40px;list-style:disc}ol{list-style:decimal}ul ul,ol ul,ul ol,ol ol{margin:0}ul ul,ol ul{list-style-type:circle}ul ul ul,ul ol ul,ol ul ul,ol ol ul{list-style-type:square}dd{margin-left:40px}"
"h1{font-size:2em;margin:.67em 0}h2{font-size:1.5em;margin:.83em 0}h3{font-size:1.17em;margin:1em 0}h4{margin:1.33em 0}h5{font-size:.83em;margin:1.67em 0}h6{font-size:.67em;margin:2.33em 0}"
"h1,h2,h3,h4,h5,h6,th{font-weight:bold}b,strong{font-weight:bolder}i,em,cite,var,address,dfn{font-style:italic}u,ins,a[href]{text-decoration:underline}s,strike,del{text-decoration:line-through}"
"a[href]{color:#0000ee}small{font-size:.83em}big{font-size:1.2em}sub{vertical-align:sub;font-size:smaller}sup{vertical-align:super;font-size:smaller}mark{background:#ff0;color:#000}"
"code,kbd,samp,tt,pre,xmp{font-family:monospace}pre,xmp{white-space:pre}hr{border:1px inset #eee;margin:.5em auto;color:#808080}li{display:list-item}summary{display:list-item;list-style:disclosure-closed inside}details[open]>summary{list-style-type:disclosure-open}center{text-align:center}"
"table{display:table;border-spacing:2px;border-collapse:separate}tr{display:table-row}td,th{display:table-cell;padding:1px;vertical-align:middle}th{text-align:center}thead,tbody,tfoot{display:table-row-group}caption{display:block;text-align:center}col,colgroup{display:none}"
"img,svg,canvas,video,iframe,object,embed,audio{display:inline-block}iframe,video,object,embed{background:#e5e7eb;color:#555}"
"input,button,select,textarea{display:inline-block;font-size:13.33px;font-family:sans-serif;font-weight:normal;font-style:normal;line-height:normal;color:#000;background:#fff;border:2px inset #767676;padding:1px 2px;box-sizing:border-box;text-align:left;letter-spacing:0;text-transform:none;white-space:nowrap}"
"button,input[type=submit],input[type=button],input[type=reset]{background:#efefef;padding:1px 6px;border:2px outset #000;text-align:center}select{border:1px solid #767676;padding:0;background:#efefef}textarea{white-space:pre-wrap;font-family:monospace;padding:2px;border:1px solid #767676}input:disabled,textarea:disabled{color:#545454;background:rgba(239,239,239,.3);border-color:rgba(118,118,118,.3)}button:disabled,input[type=submit]:disabled,input[type=button]:disabled,input[type=reset]:disabled{color:rgba(16,16,16,.3);background:rgba(239,239,239,.3);border-color:rgba(118,118,118,.3)}select:disabled{color:#808080;border-color:rgba(118,118,118,.3)}input[type=file]{border:0;background:transparent;padding:0;text-align:left}input[type=hidden]{display:none}"
"input[type=checkbox],input[type=radio]{width:13px;height:13px;padding:0;border:1px solid #767676;border-radius:2px;margin:3px 3px 3px 4px}input[type=checkbox]:disabled,input[type=radio]:disabled{background:#f8f8f8;border-color:#d1d1d1}input[type=radio]{border-radius:7px;margin:3px 3px 0 5px}input[type=image]{border:0;padding:0}fieldset{border:2px groove #efefef;padding:.35em .75em .625em;margin:0 2px;min-width:min-content}legend{width:fit-content;padding:0 2px}"
"progress,meter{display:inline-block;width:160px;height:16px;vertical-align:middle}meter{width:80px}input[type=range]{border:0;background:transparent;padding:0;margin:2px;vertical-align:middle}input[type=color]{padding:2px}rt{font-size:.5em}rp{display:none}abbr[title]{text-decoration:underline dotted}iframe{border:2px inset #eee;background:#fff}iframe[frameborder='0'],iframe[frameborder=no]{border:0}iframe:not([src]):not([srcdoc]):not([data-src]),iframe[src=''],iframe[src^='about:']{background:transparent}[popover]:not([jgopen]){display:none}[popover]{position:fixed;z-index:2147483000;left:0;right:0;top:20%;margin:0 auto;width:fit-content;border:1px solid #888;background:#fff;color:#000;padding:4px}dialog[jgmodal]{position:fixed;left:0;right:0;top:15%;margin:0 auto;width:fit-content;z-index:2147482000;box-shadow:0 0 0 4000px rgba(0,0,0,.35)}"
"[hidden]{display:none}q::before{content:open-quote}q::after{content:close-quote}";

/* @container: the nearest box around it that is a container (of that name) */
static int cq_ok(WL_PAGE* p, const NODE* n, const CQ* k)
{
    for (; k; k = k->up)
    {
        const NODE* q = n; int ok; const char* a = k->a;
        if (starts(a, "scroll-state(")) return 0;
        if (starts(a, "style("))        /* style(--x: y) */
        {
            const char *z = css_until(a + 6, k->e, ")"), *co = a + 6, *v = 0; const VAR* w;
            while (co < z && *co != ':') ++co;
            const char* e2 = co; while (e2 > a + 6 && is_sp((u8)e2[-1])) --e2;
            const char* nam = name_of(p, css_skip(a + 6, e2), (int)(e2 - css_skip(a + 6, e2)), 0);
            while (q && !q->st) q = q->parent;
            for (w = q ? q->st->vars : 0; w && !v; w = w->next) if (w->name == nam) v = w->val;
            if (!v) return 0;
            co = co < z ? css_skip(co + 1, z) : z; while (z > co && is_sp((u8)z[-1])) --z;
            if (co < z && !(slen(v) == (int)(z - co) && !memcmp(v, co, (unsigned)(z - co)))) return 0;
            continue;
        }
        for (; q; q = q->parent)
        {
            if (!q->st || !q->st->ctype) continue;
            if (!k->name) break;
            const char* c = q->st->cname; char w[64]; int hit = 0;
            while (c && word(&c, w, sizeof(w))) hit |= ieq(w, k->name);
            if (hit) break;
        }
        if (!q) return 0;
        int kw = p->width, kh = p->viewH;
        p->width = q->cqw; p->viewH = q->cqh > 0 ? q->cqh : kh;
        ok = a >= k->e || media_ok(p, a, k->e);
        p->width = kw; p->viewH = kh;
        if (!ok) return 0;
    }
    return 1;
}
static void around_add(u32* f, const char* name) { u8 b = around_bit(name); f[b >> 5] |= 1u << (b & 31); }
static int collect(WL_PAGE* p, NODE* n, RULE** out, int cap, int pseudo)
{
    int c = 0, have = 0; u32 f[8];      /* the names of all elements around n, as bits */
    for (int i = -1; i < 2 + n->ncls; ++i)
    {
        const char* k = i < 0 ? 0 : i == 0 ? n->tag : i == 1 ? n->id : n->cls[i - 2];
        if (i >= 0 && !k) continue;
        for (RULE* r = i < 0 ? p->any : p->bucket[hash_ptr(k)]; r && c < cap; r = r->next)
        {
            if (r->pseudo != pseudo || (r->key && r->key != k)) continue;
            if (r->nneed)       /* most rules end here, without a walk up the tree for each of them */
            {
                int j = 0;
                if (!have)
                {
                    have = 1; memset(f, 0, sizeof(f));
                    for (const NODE* q = n->parent; q; q = q->parent) { if (q->tag) around_add(f, q->tag); if (q->id) around_add(f, q->id); for (int x = 0; x < q->ncls; ++x) around_add(f, q->cls[x]); }
                }
                while (j < r->nneed && f[r->need[j] >> 5] >> (r->need[j] & 31) & 1) ++j;
                if (j < r->nneed) continue;
            }
            if (!match(p, n, r->sel) || (r->cq && !cq_ok(p, pseudo ? n : n->parent, r->cq))) continue;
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
    s->color = 0xFF000000; s->fs = 16; s->lh = LH_NORMAL; s->wght = 400;
    if (up)
    {
        s->color = up->color; s->fs = up->fs; s->lh = up->lh; s->wght = up->wght; s->ff = up->ff; s->font = up->font; s->italic = up->italic; s->align = up->align; s->ws = up->ws;
        s->lstyle = up->lstyle; s->transform = up->transform; s->hidden = up->hidden; s->wbreak = up->wbreak; s->pixel = up->pixel; s->rtl = up->rtl; s->aleft = up->aleft; s->fsabs = up->fsabs; s->fsraw = up->fs; s->tbal = up->tbal; s->tal = up->tal; s->lsin = up->lsin; s->capb = up->capb; s->hyph = up->hyph; s->tabs = up->tabs; s->uofs = up->uofs; s->uoff = up->uoff; s->accent = up->accent; s->lstr = up->lstr; s->quotes = up->quotes; s->cqw = s->cqwi = up->cqwi; s->cqh = s->cqhi = up->cqhi; s->lspace = up->lspace; s->wspace = up->wspace; s->collapse = up->collapse; s->bspx = up->bspx; s->bspy = up->bspy; s->vars = up->vars;
        s->tsx = up->tsx; s->tsy = up->tsy; s->tsb = up->tsb; s->tscol = up->tscol;
    }
    s->disp = D_INLINE; s->shrink = 1; s->opac = s->lop = s->aiter = 1; s->aitems = s->acontent = s->jitems = A_STRETCH; s->aself = s->jself = A_AUTO;
    for (int i = 0; i < 4; ++i) { s->mg[i].set = s->pd[i].set = 1; s->bs[i] = 1; s->bw[i] = 3; }
}

/* "monospace" alone has a smaller size of its own, but not if the size was given in pixels */
static void mono_size(CX* c)
{
    STYLE* s = c->s; int me = s->ff && ieq(s->ff, "monospace"), up = c->up && c->up->ff && ieq(c->up->ff, "monospace");
    if (s->fsnew) s->fsraw = s->fs;
    if (s->fsnew || s->msc || me != up) { s->msc = me != up && !s->fsabs; s->fs = s->fsraw * (!s->msc ? 1 : me ? 0.8125f : 1.2307692f); }
    s->fsnew = 0;
}
static void cascade(CX* c, RULE** m, int n, DECL* inl)
{
    /* Variables, then font size and colour (em and currentColor refer to them), then the rest;
     * inside a step normal declarations come before the important ones */
    for (int step = 0; step < 6; ++step)
    {
        if (step == 4) mono_size(c);
        if (step == 4) for (int i = 0; i < 4; ++i) if (c->s->bs[i] == 1) c->s->bc[i] = c->s->color;
        for (int i = 0; i <= n; ++i)
            for (DECL* d = i < n ? m[i]->decl : inl; d; d = d->next)
            {
                if (d->prop == PR_OTHER) continue;
                int kind = d->prop == PR_VAR ? 0 : d->prop == PR_FS || d->prop == PR_FONT || d->prop == PR_FF || d->prop == PR_COLOR ? 1 : 2;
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
    if (c->s->bgdirty) bg_make(c);
    c->s->font = fset_of(c->p, c->s->ff, c->s->wght, c->s->italic);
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
    if (in_list(n->tag, "ol ul li") && (v = attr_of(n, "type"))) { int k = !v[0] || v[1] ? list_kind(v) : *v == '1' ? 2 : *v == 'a' ? 5 : *v == 'A' ? 6 : *v == 'i' ? 7 : *v == 'I' ? 8 : -1; if (k >= 0) s->lstyle = (u8)k; }
    if (in_list(n->tag, "body table td th tr") && (v = attr_of(n, "background")) && *v)
    {
        int k = slen(v); char* t = (char*)amem(c, (unsigned)k + 8);
        if (t) { memcpy(t, "url(\"", 5); memcpy(t + 5, v, (unsigned)k); memcpy(t + 5 + k, "\")", 3); s->bgv.img = t; s->bgdirty = 1; }
    }
    if (tag_is(n, "caption") && (v = attr_of(n, "align"))) s->capb = ieq(v, "bottom");
    if (in_list(n->tag, "table td th col img iframe video canvas embed object hr")) { attr_len(n, "width", &s->w, c->p->zoom); if (!tag_is(n, "hr")) attr_len(n, "height", &s->h, c->p->zoom); }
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
            int bn = attr_of(t, "border") ? num_attr(t, "border", 1) : 0; const char* bcol = attr_of(t, "bordercolor");
            if (bn > 0) for (int i = 0; i < 4; ++i) { s->bw[i] = t == n ? (float)mini(bn, 60) * c->p->zoom : 1; s->bs[i] = 2; s->bc[i] = (i == 0 || i == 3) == (t == n) ? 0xFFA8A8A8 : 0xFF545454; if (bcol && color_of(c, bcol, &col)) s->bc[i] = col; }
            if (t == n && attr_of(t, "cellspacing")) s->bspx = s->bspy = (short)maxi(0, mini(100, num_attr(t, "cellspacing", 0)));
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
    if ((v = attr_of(n, "dir")) && in_list(v, "rtl ltr")) s->rtl = low(*v) == 'r';
    if (tag_is(n, "hr"))
    {
        int k = num_attr(n, "size", 0);
        if (attr_of(n, "noshade") || attr_of(n, "color")) { col = 0xFF808080; if ((v = attr_of(n, "color"))) color_of(c, v, &col); s->bg = col; for (int i = 0; i < 4; ++i) { s->bc[i] = col; s->bs[i] = 2; } }
        if (k == 1) s->bw[2] = 0; else if (k > 2) s->h = len_px((float)(k - 2) * c->p->zoom);
        if ((v = attr_of(n, "align"))) { s->align = c->up ? c->up->align : 0; if (ieq(v, "left")) s->mg[3] = len_px(0); if (ieq(v, "right")) s->mg[1] = len_px(0); }
    }
}

static int img_slot(WL_PAGE* p, const char* url)
{
    if (!url || !url[0] || url[0] == '#' || starts(url, "about:") || (slen(url) > 2000 && !starts(url, "data:"))) return 0;
    for (int i = 0; i < p->nimg; ++i) if (slen(p->img[i].url) == slen(url) && !memcmp(p->img[i].url, url, strlen(url))) return i + 1;
    if (p->nimg >= MAXIMG) return 0;
    memset(&p->img[p->nimg], 0, sizeof(IMG));
    p->img[p->nimg].url = url;              /* lives as long as the page: attribute or name */
    return ++p->nimg;
}
/* Address of an image; pages that load late keep it in another attribute */
static const char* best_src(WL_PAGE* p, NODE* n)
{
    static const char* const lazy[] = {"data-src", "data-original", "data-lazy-src", "data-lazy", "data-image-src", "data-lazyload", "data-echo"};
    const char* s = attr_of(n, "src");
    if (!s || !s[0] || starts(s, "data:") || find_i(s, "blank.") || find_i(s, "spacer") || find_i(s, "placeholder"))
        for (int i = 0; i < 7; ++i) { const char* l = attr_of(n, lazy[i]); if (l && l[0]) return l; }
    const char* own = s && s[0] ? s : 0;
    if (own && !starts(own, "data:")) return own;
    s = attr_of(n, "srcset");
    if (!s) s = attr_of(n, "data-srcset");
    if (!s && n->parent && tag_is(n->parent, "picture"))        /* a <picture> may name its files only in <source> */
        for (NODE* q = n->parent->first; q && q != n && !s; q = q->next)
        {
            const char* type = tag_is(q, "source") ? attr_of(q, "type") : "image/avif";
            if (type && (find_i(type, "avif") || find_i(type, "jxl") || find_i(type, "heic"))) continue;
            s = attr_of(q, "srcset");
            if (!s) s = attr_of(q, "data-srcset");
        }
    if (own && (!s || !s[0])) return own;
    if (!s) return 0;
    while (is_sp((u8)*s)) ++s;
    int k = 0;
    while (s[k] && !is_sp((u8)s[k])) ++k;
    while (k && s[k - 1] == ',') --k;
    return name_of(p, s, k, 0);
}
static int is_replaced(const NODE* n) { return n->tag && !n->synth && in_list(n->tag, "img svg canvas video iframe input select textarea embed object audio") && !(tag_is(n, "object") && n->first && !find_i(attr_of(n, "data") ? attr_of(n, "data") : "", "youtube")); }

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

static int anim_node(WL_PAGE* p, NODE* n);
static int trans_style(WL_PAGE* p, NODE* n);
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
    if (s->aname) { s->lop = s->opac; s->opac = 1; }       /* its opacity changes without a new layout */
    if (s->pos >= P_ABS || item) s->flt = 0;
    if (s->flt || s->pos >= P_ABS || item)          /* floats, absolute boxes and flex items are blocks */
    {
        if (s->disp == D_IFLEX) s->disp = s->igrid ? D_GRID : D_FLEX;
        else if (s->disp != D_BLOCK && s->disp != D_FLEX && s->disp != D_GRID && s->disp != D_TABLE && !(item && s->disp == D_CONTENTS)) s->disp = s->disp == D_LISTITEM ? D_LISTITEM : D_BLOCK;
    }
    if (up && up->deco && s->disp != D_IBLOCK && s->disp != D_IFLEX && !s->flt && s->pos < P_ABS)
    {
        if (!s->deco) { s->dstyle = up->dstyle; s->dthick = up->dthick; s->dcolset = up->dcolset; s->dcol = up->dcol; if (!s->dcolset && s->color != up->color) { s->dcol = up->color; s->dcolset = 1; } }
        s->deco |= up->deco;
    }
    if (up) s->opac *= up->opac;
}

static int list_num(int kind, int n, char* out)
{
    static const char ga[] = "가나다라마바사아자차카타파하", con[] = "ㄱㄴㄷㄹㅁㅂㅅㅇㅈㅊㅋㅌㅍㅎ", dig[] = "〇一二三四五六七八九", kor[] = "영일이삼사오육칠팔구"; int o = 0;
    if (kind == 0) { out[0] = 0; return 0; }
    if (kind == 1 || kind == 3 || kind == 4) return utf8_put(kind == 1 ? 0x2022 : kind == 3 ? 0x25E6 : 0x25AA, out);
    if (n > 0 && ((kind >= 5 && kind <= 6) || (kind >= 10 && kind <= 12)))
    {
        int base = kind < 7 ? 26 : kind == 10 ? 24 : 14, d[12], k = 0;
        for (; n && k < 12; n = (n - 1) / base) d[k++] = (n - 1) % base;
        while (k--)
            if (kind < 7) out[o++] = (char)((kind == 5 ? 'a' : 'A') + d[k]);
            else if (kind == 10) o += utf8_put(0x3B1 + d[k] + (d[k] > 16), out + o);
            else { memcpy(out + o, (kind == 11 ? ga : con) + 3 * d[k], 3); o += 3; }
        return o;
    }
    if ((kind == 7 || kind == 8) && n > 0 && n < 4000)
    {
        static const short v[] = {1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1}; static const char* const t[] = {"m", "cm", "d", "cd", "c", "xc", "l", "xl", "x", "ix", "v", "iv", "i"};
        for (int i = 0; i < 13; ++i) for (; n >= v[i]; n -= v[i]) for (const char* a = t[i]; *a; ++a) out[o++] = (char)(kind == 8 ? *a - 32 : *a);
        return o;
    }
    if (kind == 13 || kind == 14)
    {
        const char *t = kind == 13 ? dig : kor, *ten = kind == 13 ? "十" : "십";
        if (n >= 0 && n < 10) { memcpy(out, t + 3 * n, 3); return 3; }
        if (n > 0 && n < 100) { if (n >= 20 || kind == 14) { memcpy(out, t + 3 * (n / 10), 3); o = 3; } memcpy(out + o, ten, 3); o += 3; if (n % 10) { memcpy(out + o, t + 3 * (n % 10), 3); o += 3; } return o; }
    }
    return snprintf(out, 16, kind == 9 ? "%02d" : "%d", n);
}
static int content_text(WL_PAGE* p, NODE* n, const char* v, char* out, int cap);
static void counters(WL_PAGE* p, const char* v, int add)
{
    char w[64];
    if (!v || starts(v, "none")) return;
    while (word(&v, w, sizeof(w)))
    {
        const char *q = v, *nam = nm(p, w); int k = add, i = 0;
        while (is_sp((u8)*q)) ++q;
        if (is_digit(*q) || *q == '-') { k = (int)bound(css_num(&q), 1000000); v = q; }
        /* a reset makes a new one for the element, those after it and what is inside; counting goes on with the nearest */
        for (i = p->ncnt - 1; i >= (add ? 0 : p->cntBase) && p->cnt[i].n != nam; --i) {}
        if (i < (add ? 0 : p->cntBase)) { if (p->ncnt >= 48) return; i = p->ncnt++; p->cnt[i].n = nam; p->cnt[i].v = 0; }
        p->cnt[i].v = add ? p->cnt[i].v + k : k;
    }
}
/* The marker of an item: a shape, or its number and what follows it */
static void list_marker(WL_PAGE* p, NODE* n)
{
    STYLE* s = n->st; RULE* m[MAXMATCH]; char out[256]; int k, o = 0, shape = 0, sum = tag_is(n, "summary");
    if (sum && !(tag_is(n->parent, "details") && (n->parent->first == n || !prev_el(n)))) return;
    if ((k = collect(p, n, m, MAXMATCH, 4)))
    {
        STYLE* t = (STYLE*)lmem(p, sizeof(STYLE));
        if (!t) return;
        style_defaults(t, s); CX c = {p, t, s}; t->disp = D_INLINE; cascade(&c, m, k, 0); s->mk = t;
        if (t->disp == D_NONE || (t->content && ieq(t->content, "none"))) { s->lstyle = 0; return; }
        if (t->content && !ieq(t->content, "normal")) { o = content_text(p, n, t->content, out, 200); if (!o) { s->lstyle = 0; return; } }
    }
    if (!s->lstyle) return;
    if (!o)
    {
        if (s->lstyle == L_STR) o = content_text(p, n, s->lstr ? s->lstr : "", out, 200);
        else if (s->lstyle == 1 || s->lstyle == 3 || s->lstyle == 4 || s->lstyle == L_OPEN || s->lstyle == L_SHUT) shape = s->lstyle;
        else { o = list_num(s->lstyle, n->index, out); if (s->lstyle == 13) o += utf8_put(0x3001, out + o); else { out[o++] = s->lstyle == 14 ? ',' : '.'; out[o++] = ' '; } }
    }
    if (!s->lsin) { s->mark = (u8)shape; s->lstr = shape ? 0 : pstr(&p->lay, out, o); return; }
    s->lstyle = 0;
    NODE* q = synth_node(p, n, n->first, 1); STYLE* t = (STYLE*)lmem(p, sizeof(STYLE)); float f = s->fs;
    if (!q || !t) return;
    style_defaults(t, s->mk ? s->mk : s); q->st = t; q->hasBlock = q->cells = 0; q->minc = -1;
    if (!shape) { NODE* x = (NODE*)lmem(p, sizeof(NODE)); t->disp = D_INLINE; t->ws = WS_PRE; if (x) { x->text = pstr(&p->lay, out, o); x->parent = q; x->synth = 1; q->first = q->last = x; } return; }
    t->disp = D_IBLOCK; t->mark = (u8)shape; t->bbox = 1;
    if (shape >= L_OPEN) { t->w = len_px(f * 0.66f); t->h = len_px(f * 0.66f); t->mg[1] = len_px(f * 0.4f); }
    else { float z = (float)((int)(f * 0.93f + 0.5f) * 2 / 3 + 1) / 2; t->w = t->h = len_px((float)(int)z); t->mg[3] = len_px(-1); t->mg[1] = len_px(f); t->mg[2] = len_px((float)(int)(f * 0.2f)); }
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
        if (starts(v, "counter(") || starts(v, "counters("))
        {
            const char *a = v + (low(v[7]) == 's' ? 9 : 8), *e = a; int k = 0;
            while (is_sp((u8)*a)) ++a;
            for (e = a; is_name((u8)*e); ++e) {}
            const char *z = css_until(e, e + slen(e), ")"), *sep = 0; int sn = 0, kind = 2; char w[48];
            if (low(v[7]) == 's') { while (e < z && *e != '"' && *e != '\'') ++e; if (e < z) { char qt = *e++; sep = e; while (e < z && *e != qt) ++e; sn = (int)(e - sep); if (e < z) ++e; } }
            while (e < z && (*e == ',' || is_sp((u8)*e))) ++e;
            int wn = 0; while (e < z && is_name((u8)*e) && wn < 47) w[wn++] = *e++;
            w[wn] = 0; if (wn && (kind = list_kind(w)) < 0) kind = 2;
            const char* nam = name_of(p, a, 0, 0); { const char* y = a; while (is_name((u8)*y)) ++y; nam = name_of(p, a, (int)(y - a), 0); }
            for (int i = 0, any = 0; i <= p->ncnt && o < cap - 60; ++i)
            {
                if (i == p->ncnt ? any || sep : p->cnt[i].n != nam) continue;
                if (i < p->ncnt) k = p->cnt[i].v;
                if (!sep && i < p->ncnt) { int more = 0; for (int j = i + 1; j < p->ncnt; ++j) more |= p->cnt[j].n == nam; if (more) continue; }
                if (sep && any && sn < 20) { memcpy(out + o, sep, (unsigned)sn); o += sn; }
                o += list_num(kind, k, out + o); any = 1;
            }
            while (*v && *v != ')') ++v;
            if (*v) ++v;
            continue;
        }
        if (*v == '/') break;           /* text for screen readers */
        if (starts(v, "open-quote") || starts(v, "close-quote"))
        {
            int cl = low(*v) == 'c', dep = 0; const char* t = n->st->quotes;
            for (NODE* x = n->parent; x; x = x->parent) dep += tag_is(x, n->tag);
            v += cl ? 11 : 10;
            if (t && starts(t, "none")) continue;
            if (!t) o += utf8_put(dep & 1 ? (cl ? 0x2019 : 0x2018) : (cl ? 0x201D : 0x201C), out + o);
            else
            {
                const char *a[8], *z[8]; int k = 0;
                while (*t && k < 8) { if (*t != '"' && *t != '\'') { ++t; continue; } char qt = *t++; a[k] = t; while (*t && *t != qt) ++t; z[k++] = t; if (*t) ++t; }
                k /= 2; if (k) { dep = mini(dep, k - 1) * 2 + cl; if (z[dep] - a[dep] < 16) { memcpy(out + o, a[dep], (unsigned)(z[dep] - a[dep])); o += (int)(z[dep] - a[dep]); } }
            }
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
            if (code >= 32 && code < 0x110000) o += utf8_put(code, out + o);
        }
        if (*v) ++v;
    }
    out[o] = 0;
    return o;
}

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
        bg_slots(p, t);
        counters(p, t->creset, 0); counters(p, t->cinc, 1);
        int o = content_text(p, n, t->content, out, sizeof(out));
        NODE* x = o ? (NODE*)lmem(p, sizeof(NODE)) : 0;
        if (x) { x->text = pstr(&p->lay, out, o); x->parent = q; x->synth = 1; q->first = q->last = x; }
    }
}

/* Styles live in the memory of one layout: a box that is not shown must not keep an old one */
static void drop_style(NODE* n) { n->st = 0; n->anN = 0; n->anEnd = 0; n->frag = n->fragLast = 0; n->lp = 0; for (NODE* q = n->first; q; q = q->next) drop_style(q); }

static const char* svg_source(WL_PAGE* p, NODE* n);
/* A text field or button that the page did not paint itself: a thin round line instead of a raised one */
static void native_look(STYLE* s, const STYLE* u, int sel)
{
    int same = s->bg == u->bg && !s->bgl && !s->noapp;
    for (int i = 0; i < 4; ++i) same &= s->bw[i] == u->bw[i] && s->bs[i] == u->bs[i] && s->bc[i] == u->bc[i] && s->rr[i].v == u->rr[i].v && s->rr[i].p == u->rr[i].p;
    if (!same) return;
    if (sel && s->bg == 0xFFEFEFEF) s->bg = 0xFFFFFFFF;
    for (int i = 0; i < 4; ++i)
    {
        if (s->bs[i] > 7) { s->bw[i] /= 2; s->pd[i].v += s->bw[i]; s->bs[i] = 2; s->rr[i] = s->ry[i] = len_px(s->bg == 0xFFFFFFFF ? 2 : 3); if (s->bc[i] == 0xFF000000) s->bc[i] = 0xFF767676; }
        else if (sel) s->rr[i] = s->ry[i] = len_px(2);
    }
}
static void zoom_of(CX* c, RULE** m, int n, DECL* inl)
{
    float z = 1; const char* v = 0;
    for (int i = 0; i <= n; ++i) for (DECL* d = i < n ? m[i]->decl : inl; d; d = d->next) if (d->prop == PR_ZOOM) v = d->val;
    if (v && (v = var_expand(c, v, 0)) && is_num(v)) { z = css_num(&v); if (*v == '%') z /= 100; }
    if (!(z > 0.05f) || z > 20 || z == 1) return;
    c->p->zoom *= z; c->s->fs *= z; c->s->fsraw *= z; if (c->s->lh > 0) c->s->lh *= z;
}
/* ::first-letter: the letter becomes a box of its own, the text starts after it */
static void style_letter(WL_PAGE* p, NODE* n)
{
    RULE* m[MAXMATCH]; int k = collect(p, n, m, MAXMATCH, 5), i = 0, c, a; NODE* t = n->first;
    if (!k) return;
    while (t && (t->tag ? t->synth != 1 : blank_text(t->text))) t = t->tag && t->first ? t->first : t->next;
    if (!t || t->tag || t->parent->synth == 1) return;
    const char* s = t->text; int len = slen(s);
    while (is_sp((u8)s[i])) ++i;
    a = i;
    while (i < len) { int u = utf8_next(s + i, len - i, &c); i += u; if (!((c < 0x80 && !is_name(c)) || (c >= 0x2010 && c <= 0x201F) || c == 0xAB || c == 0xBF)) break; }
    STYLE* st = (STYLE*)lmem(p, sizeof(STYLE)); NODE *x = (NODE*)lmem(p, sizeof(NODE)), *w = i > a && i < 250 ? synth_node(p, t->parent, t, 1) : 0;
    if (!st || !x || !w) return;
    style_defaults(st, n->st); CX cx = {p, st, n->st}; cascade(&cx, m, k, 0); settle_style(st, n->st, 0); bg_slots(p, st);
    w->st = st; w->hasBlock = w->cells = 0; x->text = pstr(&p->lay, s + a, i - a); x->parent = w; x->synth = 1; w->first = w->last = x; t->skip = (u8)i;
}
static void style_node(WL_PAGE* p, NODE* n, int item)
{
    if (n->tag[0] == '#') { static STYLE none; n->st = &none; n->frag = n->fragLast = 0; n->lp = 0; return; }     /* comment; D_NONE is 0 */
    RULE* m[MAXMATCH]; const STYLE* up = n->parent ? n->parent->st : 0;
    STYLE* s = (STYLE*)lmem(p, sizeof(STYLE));
    n->st = s; n->frag = n->fragLast = 0; n->minc = -1; n->hasBlock = n->cells = 0; n->lp = 0; n->img = 0;
    if (!s) return;
    style_defaults(s, up);
    if (!up) s->fs *= p->zoom;
    float keepz = p->zoom; STYLE nat; nat.bg = 0;
    if (n->synth) s->disp = tag_is(n->parent, "details") && !attr_of(n->parent, "open") ? D_NONE : D_BLOCK;
    else
    {
        CX c = {p, s, up}; const char* inl = attr_of(n, "style");
        int k = collect(p, n, m, MAXMATCH, 0), ua = 0;
        while (ua < k && m[ua]->spec < LAYER_SPEC) ++ua;
        DECL* own = inl ? parse_decls(p, &p->lay, inl, inl + slen(inl)) : 0;
        if (p->hasZoom) zoom_of(&c, m + ua, k - ua, own);
        cascade(&c, m, ua, 0);
        attr_styles(&c, n);
        if (n->ctl) nat = *s;
        cascade(&c, m + ua, k - ua, own);
        if (s->collapse && in_list(n->tag, "td th table")) for (int i = 0; i < 4; ++i) if (s->bc[i] == 0xFF545454 || s->bc[i] == 0xFFA8A8A8) s->bc[i] = 0xFF000000;
        if (tag_is(n->parent, "details") && !tag_is(n, "summary") && !attr_of(n->parent, "open")) s->disp = D_NONE;
        if (n->ctl && p->ctl[n->ctl - 1].kind == C_HIDDEN) s->disp = D_NONE;
        if (n->ctl) native_look(s, &nat, tag_is(n, "select"));
    }
    { CX c = {p, s, up}; one_transform(s, &c); }
    settle_style(s, up, item);
    if (s->ctype) { if (!n->cqw) { n->cqw = s->cqw > 0 ? (int)s->cqw : p->width; n->cqh = 0; } s->cqwi = (float)n->cqw; if (s->ctype == 2 && n->cqh) s->cqhi = (float)n->cqh; p->hasCq = 1; } else n->cqw = 0;
    if (s->disp == D_NONE) { if (n->tr) n->tr->have = 0; for (NODE* q = n->first; q; q = q->next) if (tag_is(q, "col")) style_node(p, q, 0); else drop_style(q); p->zoom = keepz; return; }

    if (!n->synth && (s->creset || s->cinc)) { counters(p, s->creset, 0); counters(p, s->cinc, 1); }
    if (!s->aname) { n->anN = 0; n->anEnd = 0; if ((s->trd > 0 && s->trm) || n->tr) { if (trans_style(p, n) && p->nanim < MAXANIM) p->anim[p->nanim++] = n; } }
    else if ((n->stb = (STYLE*)lmem(p, sizeof(STYLE))))
    {
        *n->stb = *s;
        if (anim_node(p, n) && p->nanim < MAXANIM) p->anim[p->nanim++] = n;
    }
    if (tag_is(n, "img") || (n->ctl && attr_of(n, "src"))) n->img = img_slot(p, best_src(p, n));
    if (n->img && tag_is(n, "img")) { const char* rp = attr_of(n, "referrerpolicy"); if (rp && find_i(rp, "no-referrer") && slen(rp) == 11) p->img[n->img - 1].noref = 1; }
    if (tag_is(n, "video")) n->img = img_slot(p, attr_of(n, "poster"));
    if (tag_is(n, "iframe")) n->img = img_slot(p, embed_picture(p, n));
    if (tag_is(n, "svg") || tag_is(n, "canvas")) n->img = n->svg;
    if (tag_is(n, "svg")) n->text = svg_source(p, n);
    if (n->ctl && attr_of(n, "placeholder"))
    {
        int k = collect(p, n, m, MAXMATCH, 3); STYLE* t = k ? (STYLE*)lmem(p, sizeof(STYLE)) : 0;
        n->phc = 0xFF757575;
        if (t) { style_defaults(t, s); CX c = {p, t, s}; t->color = n->phc; cascade(&c, m, k, 0); n->phc = t->opac < 1 ? (t->color & 0xFFFFFF) | (u32)(t->opac * (float)(t->color >> 24)) << 24 : t->color; }
    }
    bg_slots(p, s);
    n->colspan = maxi(1, mini(100, num_attr(n, "colspan", 1)));
    n->rowspan = maxi(1, mini(100, num_attr(n, "rowspan", 1)));
    s->zm = p->zoom;
    if (is_replaced(n)) { p->zoom = keepz; return; }

    int box = s->disp == D_FLEX || s->disp == D_IFLEX || s->disp == D_GRID;
    int base = p->cntBase, had = p->ncnt; p->cntBase = had;
    if (!n->synth) style_pseudo(p, n, box);
    if (tag_is(n, "details") && !attr_of(n, "open")) box |= 2;
    if (p->hasLetter && !box && !n->synth && s->disp != D_INLINE && s->disp != D_CONTENTS) style_letter(p, n);
    if (box)        /* text directly in a flex or grid container becomes an item of its own */
        for (NODE* q = n->first; q; q = q->next)
        {
            if (q->tag || blank_text(q->text)) continue;       /* also text in a closed <details>: it is not shown */
            NODE* w = synth_node(p, n, q, 2);
            if (!w) break;
            node_unlink(q);
            q->parent = w; q->prev = q->next = 0; w->first = w->last = q;
            q = w;
        }
    int ncell = 0, nrow = 0, other = 0, num = tag_is(n, "ol") ? num_attr(n, "start", 1) : 1, step = 1;
    if (tag_is(n, "ol") && attr_of(n, "reversed")) { step = -1; if (!attr_of(n, "start")) { num = 0; for (NODE* q = n->first; q; q = q->next) num += q->tag && tag_is(q, "li"); } }
    for (NODE* q = n->first; q; q = q->next)
    {
        if (!q->tag) { other += !blank_text(q->text); continue; }
        if (q->synth != 1) style_node(p, q, box & 1);
        if (!q->st) continue;
        int d = q->st->disp;
        if (d == D_CELL) ++ncell; else if (d == D_ROW || d == D_ROWGROUP) ++nrow; else other += d != D_NONE && q->st->pos < P_ABS;
        if (d == D_LISTITEM) { num = num_attr(q, "value", num); q->index = num; num += step; list_marker(p, q); }
        if (s->disp == D_INLINE && !q->st->flt && q->st->pos < P_ABS && (q->hasBlock || d == D_BLOCK || d == D_FLEX || d == D_GRID || d == D_TABLE || d == D_CELL || d == D_LISTITEM)) n->hasBlock = 1;
    }
    p->ncnt = had; p->cntBase = base; p->zoom = keepz;
    if (s->disp == D_CONTENTS && (nrow || ncell || other)) for (NODE* q = n->first; q; q = q->next) if (q->tag && q->st && !q->st->flt && q->st->pos < P_ABS && q->st->disp != D_NONE && (q->hasBlock || (q->st->disp != D_INLINE && q->st->disp != D_IBLOCK && q->st->disp != D_IFLEX && q->st->disp != D_CONTENTS))) n->hasBlock = 1;
    if (s->disp == D_TABLE && !nrow && !ncell) n->cells = 2;
    else if (ncell && !nrow && s->disp != D_ROW && !(box & 1) && (!other || s->disp == D_TABLE)) n->cells = 1;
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
        else q->skip = 0;
    }
}
