/* web_layout_text.h - fonts of a page: families, @font-face, which font has a character, widths, drawn glyphs.
 * Part of web_layout.c. The outlines come from web_font.c; without the font files the built-in bitmap font is used.
 *
 * The box of a piece of text is as high as the font size; its base line is TXT_ASC of the size below the top. */
#include "web_font.h"

#define TXT_ASC   0.8555f
#define LH_NORMAL (-1000.0f)

enum { SF_SANS, SF_SANSB, SF_SERIF, SF_SERIFB, SF_SERIFI, SF_MONO, SF_MONOB, SF_CJK, SF_SC, SF_MATH, SF_SYM2, SF_SYM, SF_EMOJI, NSF };
static struct { const char* file; FONT* f; u8 tried; } g_sys[NSF] = {
    {"Pretendard-Regular.woff2", 0, 0}, {"Pretendard-Bold.woff2", 0, 0}, {"NotoSerif-Regular.woff2", 0, 0}, {"NotoSerif-Bold.woff2", 0, 0}, {"NotoSerif-Italic.woff2", 0, 0},
    {"JetBrainsMono-Regular.woff2", 0, 0}, {"JetBrainsMono-Bold.woff2", 0, 0}, {"PretendardJP-Regular.woff2", 0, 0}, {"NotoSansSC.woff2", 0, 0},
    {"NotoSansMath.woff2", 0, 0}, {"NotoSansSymbols2.woff2", 0, 0}, {"NotoSansSymbols.woff2", 0, 0}, {"Twemoji.woff2", 0, 0}};
static unsigned char* (*g_fontLoad)(const char* name, unsigned* len);
static u32 g_fontGen = 1;       /* changes when a font arrives: everything kept about characters is old then */

static FONT* sysfont(int i)
{
    if (!g_sys[i].tried)
    {
        unsigned n = 0; g_sys[i].tried = 1;
        u8* d = g_fontLoad ? g_fontLoad(g_sys[i].file, &n) : 0;
        if (d) { g_sys[i].f = font_open(d, n); free(d); }
    }
    return g_sys[i].f;
}
void wl_fonts(unsigned char* (*load)(const char* name, unsigned* len))
{
    g_fontLoad = load; ++g_fontGen;
    for (int i = 0; i < NSF; ++i) if (!g_sys[i].f) g_sys[i].tried = 0;
}

/* Fonts of web pages, kept for the next page of the same site */
typedef struct WFONT { struct WFONT* next; FONT* f; int refs; unsigned bytes, stamp; char url[1]; } WFONT;
static WFONT* g_wfont; static unsigned g_wstamp;

typedef struct FACE {
    struct FACE* next;
    const char *text, *fam, *src;
    int   lo, hi, nr, at;       /* weights; ranges; how many sources have been tried */
    u8    italic, state;        /* 0 not needed yet, 1 wanted, 2 asked for, 3 here, 4 failed */
    WFONT* w;
    u32*  r;
    const char* url;
} FACE;
typedef struct { FACE* face; u8 sys, bold, slant; short wght; } FENT;
struct FSET { FSET* next; WL_PAGE* p; const char* fam; int wght, italic, n, cap; u32 gen, id, mgen; FENT* e; float asc, desc, gap, xh; u8 icon, iconed; };

/* What draws a character: how 0 bitmap font, 1 font, 2 shape, 3 nothing */
typedef struct { u32 set, gen; int cp, gid; FONT* f; short wght; u8 bold, slant, how; float adv; } PICK;
#define NPICK 8192
static PICK g_pick[NPICK];
typedef struct { FONT* f; int gid; unsigned size; u32 fg; short wght; u8 sub, bold, slant, color; int w, h, x, y; u8* px; } GLY;
#define NGLY 4096
static GLY g_gly[NGLY]; static unsigned g_glyBytes;

static void gly_clear(void)
{
    for (int i = 0; i < NGLY; ++i) if (g_gly[i].px) free(g_gly[i].px);
    memset(g_gly, 0, sizeof(g_gly)); g_glyBytes = 0;
}
static void wfont_trim(void)
{
    unsigned all = 0; int cut = 0;
    for (WFONT* w = g_wfont; w; w = w->next) all += w->bytes;
    while (all > 40U * 1024 * 1024)
    {
        WFONT **at = &g_wfont, **old = 0;
        for (; *at; at = &(*at)->next) if (!(*at)->refs && (!old || (*at)->stamp < (*old)->stamp)) old = at;
        if (!old) break;
        WFONT* w = *old; *old = w->next; all -= w->bytes; font_close(w->f); free(w); cut = 1;
    }
    if (cut) { ++g_fontGen; gly_clear(); }
}

/* ============================================================ @font-face */
static const char* unquote(const char* s, const char* e, const char** end)
{
    while (s < e && (is_sp((u8)*s) || *s == '"' || *s == '\'')) ++s;
    while (e > s && (is_sp((u8)e[-1]) || e[-1] == '"' || e[-1] == '\'')) --e;
    *end = e;
    return s;
}
static int weight_num(const char* v, const char* e) { return starts(v, "normal") ? 400 : starts(v, "bold") ? 700 : v < e && is_digit(*v) ? (int)css_num(&v) : 400; }
static void parse_face(WL_PAGE* p, const char* s, const char* e)
{
    const char* text = name_of(p, s, (int)(e - s), 0); FACE f; memset(&f, 0, sizeof(f)); f.lo = f.hi = 400; f.text = text;
    for (FACE* q = p->face; q; q = q->next) if (q->text == text) return;
    e = text + slen(text);
    for (s = text; (s = css_skip(s, e)) < e; )
    {
        const char *z = css_until(s, e, ";"), *c = css_until(s, z, ":"), *v = css_skip(c + (c < z), z), *q;
        if (starts(s, "font-family")) { v = unquote(v, z, &q); f.fam = name_of(p, v, (int)(q - v), 1); }
        else if (starts(s, "src") && !f.src && !(starts(v, "url") && (int)(z - v) < 6)) f.src = name_of(p, v, (int)(z - v), 0);
        else if (starts(s, "src")) f.src = name_of(p, v, (int)(z - v), 0);
        else if (starts(s, "font-style")) f.italic = starts(v, "italic") || starts(v, "oblique");
        else if (starts(s, "font-weight"))
        {
            f.lo = f.hi = weight_num(v, z);
            for (q = v; q < z && !is_sp((u8)*q); ++q) ;
            q = css_skip(q, z);
            if (q < z && *q != '!') f.hi = maxi(f.lo, weight_num(q, z));
        }
        else if (starts(s, "unicode-range"))
        {
            int cnt = 1;
            for (q = v; q < z; ++q) cnt += *q == ',';
            f.r = (u32*)pmem(p, (unsigned)cnt * 8); f.nr = 0;
            for (q = v; f.r && q < z; )
            {
                const char *k = css_until(q, z, ","); q = css_skip(q, k);
                if (low((u8)*q) == 'u' && q[1] == '+')
                {
                    u32 a = 0, b = 0; int two = 0;
                    for (q += 2; q < k; ++q)
                    {
                        int ch = low((u8)*q), h = is_digit(ch) ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : -1;
                        if (ch == '-') { two = 1; b = 0; } else if (ch == '?') { a = a * 16; b = b * 16 + 15; } else if (h >= 0) { if (!two) a = a * 16 + (u32)h; b = b * 16 + (u32)h; } else break;
                    }
                    f.r[f.nr * 2] = a; f.r[f.nr * 2 + 1] = b; ++f.nr;
                }
                q = k + 1;
            }
        }
        s = z + 1;
    }
    FACE* n = f.fam && f.src ? (FACE*)pmem(p, sizeof(FACE)) : 0;
    if (!n) return;
    *n = f; n->next = p->face; p->face = n; ++p->nface; ++p->faceGen;
}
/* The next source that could work. 0: none is left */
static const char* face_source(WL_PAGE* p, FACE* f)
{
    const char *s = f->src, *e = s + slen(s);
    for (int i = 0; s < e; ++i)
    {
        const char *z = css_until(s, e, ","), *q, *v = css_skip(s, z); s = z + 1;
        if (i < f->at) continue;
        f->at = i + 1;
        const char* fmt = 0;
        for (q = v; q < z; ++q) if (starts(q, "format(")) fmt = q + 7;
        if (fmt && (find_i(fmt, "svg") == fmt + 1 || find_i(fmt, "embedded") == fmt + 1 || find_i(fmt, "svg") == fmt || find_i(fmt, "embedded") == fmt)) continue;
        if (!starts(v, "url(")) continue;
        const char *a = v + 4, *b = css_until(a, z, ")"), *u = unquote(a, b, &q);
        if (!fmt && q - u > 4 && (starts(q - 4, ".eot") || starts(q - 4, ".svg"))) continue;
        return pstr(&p->mem, u, (int)(q - u));
    }
    return 0;
}
static WFONT* wfont_find(const char* url)
{
    for (WFONT* w = g_wfont; w; w = w->next) if (slen(w->url) == slen(url) && !memcmp(w->url, url, strlen(url))) return w;
    return 0;
}
static void face_take(WL_PAGE* p, FACE* f, WFONT* w)
{
    if (w) { ++w->refs; w->stamp = ++g_wstamp; f->w = w; f->state = 3; }
    else f->state = 1;                              /* the next source */
    ++g_fontGen; p->dirty = maxi(p->dirty, 1);
}
static FACE* face_at(WL_PAGE* p, int i) { FACE* f = p ? p->face : 0; for (i = p ? p->nface - 1 - i : 0; f && i > 0; --i) f = f->next; return f; }
int wl_font_next(WL_PAGE* p)
{
    int i = p ? p->nface - 1 : 0;
    if (!p || !p->wantFont) return -1;
    for (FACE* f = p->face; f; f = f->next, --i)
        if (f->state == 1)
        {
            f->url = face_source(p, f);
            if (f->url) { f->state = 2; return i; }
            f->state = 4;
        }
    p->wantFont = 0;
    return -1;
}
const char* wl_font_url(WL_PAGE* p, int i) { FACE* f = face_at(p, i); return f && f->url ? f->url : ""; }
void wl_font_retry(WL_PAGE* p, int i) { FACE* f = face_at(p, i); if (f && f->state == 2) { f->state = 1; --f->at; } }
int wl_font_have(WL_PAGE* p, int i, const char* url) { FACE* f = face_at(p, i); WFONT* w = f ? wfont_find(url) : 0; if (w) face_take(p, f, w); return w != 0; }
void wl_font_set(WL_PAGE* p, int i, const char* url, const unsigned char* data, unsigned len)
{
    FACE* f = face_at(p, i); WFONT* w = 0; FONT* o = f && data && len > 32 ? font_open(data, len) : 0; int n = slen(url);
    if (!f) return;
    if (o && !(w = (WFONT*)malloc(sizeof(WFONT) + (unsigned)n))) font_close(o);
    else if (o) { memset(w, 0, sizeof(*w)); w->f = o; w->bytes = len * 2 + 20000; memcpy(w->url, url, (unsigned)n + 1); w->next = g_wfont; g_wfont = w; }
    if (!w) p->wantFont = 1;
    face_take(p, f, w);
    wfont_trim();
}
int wl_fonts_loading(const WL_PAGE* p) { for (const FACE* f = p ? p->face : 0; f; f = f->next) if (f->state == 1 || f->state == 2) return 1; return 0; }
static void faces_drop(WL_PAGE* p) { for (FACE* f = p->face; f; f = f->next) if (f->w) --f->w->refs; wfont_trim(); }

/* ============================================================ families */
static int weight_gap(int want, int lo, int hi)
{
    if (want >= lo && want <= hi) return 0;
    int at = want < lo ? lo : hi, d = want > at ? want - at : at - want;
    if (want >= 400 && want <= 500) return at >= want && at <= 500 ? d : at < want ? 1000 + d : 2000 + d;
    return want < 400 ? (at < want ? d : 1000 + d) : (at > want ? d : 1000 + d);
}
static void fset_add(FSET* s, FACE* f, int sys, int bold, int slant, int wght)
{
    if (s->n >= s->cap)
    {
        int cap = s->cap ? s->cap * 2 : 4; FENT* e = (FENT*)malloc((unsigned)cap * sizeof(FENT));
        if (!e) return;
        if (s->n) memcpy(e, s->e, (unsigned)s->n * sizeof(FENT));
        if (s->e) free(s->e);
        s->e = e; s->cap = cap;
    }
    FENT* e = &s->e[s->n++]; memset(e, 0, sizeof(*e)); e->face = f; e->sys = (u8)sys; e->bold = (u8)bold; e->slant = (u8)slant; e->wght = (short)wght;
}
static int family_kind(const char* n)       /* 1 sans, 2 serif, 3 mono */
{
    static const char* const sans[] = {"sans-serif", "system-ui", "ui-sans-serif", "-apple-system", "blinkmacsystemfont", "arial", "helvetica", "helvetica neue", "segoe ui", "malgun gothic", "\xEB\xA7\x91\xEC\x9D\x80 \xEA\xB3\xA0\xEB\x94\x95",
        "\xEB\xA7\x91\xEC\x9D\x80\xEA\xB3\xA0\xEB\x94\x95", "dotum", "\xEB\x8F\x8B\xEC\x9B\x80", "gulim", "\xEA\xB5\xB4\xEB\xA6\xBC", "apple sd gothic neo", "tahoma", "verdana", "trebuchet ms", "pretendard", "pretendard variable", "cursive", "fantasy", "impact", "calibri", "arial black", 0};
    static const char* const serif[] = {"serif", "ui-serif", "georgia", "times", "times new roman", "cambria", "noto serif", "palatino", "palatino linotype", "batang", "\xEB\xB0\x94\xED\x83\x95", "book antiqua", 0};
    static const char* const mono[] = {"monospace", "ui-monospace", "consolas", "courier", "courier new", "menlo", "monaco", "sfmono-regular", "sf mono", "lucida console", "jetbrains mono", "cascadia code", "cascadia mono", "gulimche", "dotumche", 0};
    for (int i = 0; sans[i]; ++i) if (ieq(n, sans[i])) return 1;
    for (int i = 0; serif[i]; ++i) if (ieq(n, serif[i])) return 2;
    for (int i = 0; mono[i]; ++i) if (ieq(n, mono[i])) return 3;
    return 0;
}
static void fset_kind(FSET* s, int kind)
{
    int b = s->wght >= 600, i = s->italic != 0;
    if (kind == 3) fset_add(s, 0, b ? SF_MONOB : SF_MONO, 0, i, 400);
    else if (kind == 2) fset_add(s, 0, b ? SF_SERIFB : i ? SF_SERIFI : SF_SERIF, 0, i && b, 400);
    else fset_add(s, 0, b ? SF_SANSB : SF_SANS, 0, i, 400);
}
static void fset_build(FSET* s)
{
    static u32 ids; const char *t = s->fam, *e = t ? t + slen(t) : t; char n[80];
    s->n = 0; s->id = ++ids; s->mgen = 0; s->gen = s->p ? s->p->faceGen : 1;
    while (t && t < e)
    {
        const char *z = css_until(t, e, ","), *b, *a = unquote(t, z, &b); int l = mini((int)(b - a), 79), best = 0x7FFFFFFF, kind; FACE* w = 0;
        t = z + 1; memcpy(n, a, (unsigned)maxi(0, l)); n[maxi(0, l)] = 0;
        for (FACE* f = s->p ? s->p->face : 0; f; f = f->next)
            if (ieq(f->fam, n)) { int g = weight_gap(s->wght, f->lo, f->hi) + (f->italic != (s->italic != 0) ? 10000 : 0); if (g < best) { best = g; w = f; } }
        if (w)
        {
            for (FACE* f = s->p->face; f; f = f->next)
                if (f->lo == w->lo && f->hi == w->hi && f->italic == w->italic && ieq(f->fam, n))
                    fset_add(s, f, 0, s->wght >= 600 && w->hi < 600, s->italic && !w->italic, s->wght < w->lo ? w->lo : s->wght > w->hi ? w->hi : s->wght);
        }
        else if ((kind = family_kind(n))) fset_kind(s, kind);
    }
    if (!s->n || s->e[s->n - 1].face || s->e[s->n - 1].sys > SF_SANSB) fset_kind(s, 1);
}
/* fam: as written in the style sheet, 0 for the standard font */
static FSET* fset_of(WL_PAGE* p, const char* fam, int wght, int italic)
{
    static FSET* sys; FSET** list = p ? &p->fset : &sys; const char* k = !fam ? 0 : p ? name_of(p, fam, slen(fam), 1) : family_kind(fam) == 3 ? "monospace" : family_kind(fam) == 2 ? "serif" : 0;
    for (FSET* s = *list; s; s = s->next) if (s->fam == k && s->wght == wght && s->italic == italic) { if (p && s->gen != p->faceGen) fset_build(s); return s; }
    FSET* s = p ? (FSET*)pmem(p, sizeof(FSET)) : (FSET*)calloc(1, sizeof(FSET));
    if (!s) return 0;
    s->p = p; s->fam = k; s->wght = wght; s->italic = italic; s->next = *list; *list = s;
    fset_build(s);
    return s;
}
static void fsets_drop(WL_PAGE* p) { for (FSET* s = p->fset; s; s = s->next) if (s->e) free(s->e); }
static FSET* set_of(const STYLE* s)
{
    static FSET none; FSET* f = s->font;
    if (!f) f = fset_of(0, s->mono ? "monospace" : 0, s->bold ? 700 : 400, s->italic);
    else if (f->p && f->gen != f->p->faceGen) fset_build(f);
    return f ? f : &none;
}
static int face_has(const FACE* f, int cp)
{
    if (!f->nr) return 1;
    for (int i = 0; i < f->nr; ++i) if ((u32)cp >= f->r[i * 2] && (u32)cp <= f->r[i * 2 + 1]) return 1;
    return 0;
}
/* Height of the lines: from the first font of the list that is here */
static const FSET* fmet(const STYLE* s)
{
    FSET* f = set_of(s);
    if (f->mgen == g_fontGen) return f;
    f->mgen = g_fontGen; f->asc = 0.98f; f->desc = 0.37f; f->gap = 0; f->xh = 0.54f; f->icon = 0; f->iconed = 0;
    for (int i = 0; i < f->n; ++i)
    {
        FENT* e = &f->e[i]; FONT* o = !e->face ? sysfont(e->sys) : e->face->state == 3 ? e->face->w->f : 0; int used = 0;
        if (o && e->face && !f->iconed) { f->iconed = 1; if (font_ligature(o, "home", 4, &used) || font_ligature(o, "menu", 4, &used) || font_ligature(o, "search", 6, &used) || font_ligature(o, "close", 5, &used)) f->icon = (u8)(used >= 4); }
        if (o && (!e->face || face_has(e->face, ' '))) { font_metrics(o, &f->asc, &f->desc, &f->gap, &f->xh); break; }
    }
    return f;
}
static float line_h(const STYLE* s)
{
    if (s->lh != LH_NORMAL) return s->lh < 0 ? -s->lh * s->fs : s->lh;
    const FSET* f = fmet(s);
    return (float)((int)(f->asc * s->fs + 0.5f) + (int)(f->desc * s->fs + 0.5f)) + f->gap * s->fs;
}
static int base_px(const STYLE* s) { return (int)(s->fs * TXT_ASC + 0.5f); }
/* From the top of a line to the base line */
static int line_up(const STYLE* s, float lh)
{
    const FSET* f = fmet(s); int a = (int)(f->asc * s->fs + 0.5f), d = (int)(f->desc * s->fs + 0.5f); float v = (float)a + (lh - (float)(a + d)) / 2;
    return (int)(v + 1000.0f) - 1000;
}

/* ============================================================ characters */
static int is_zero(int c) { return (c >= 0x200B && c <= 0x200F) || c == 0xFEFF || c == 0x2060 || (c >= 0xFE00 && c <= 0xFE0F) || c == 0xAD || (c >= 0x1F3FB && c <= 0x1F3FF && 0); }
static int emoji_first(int c)       /* shown in colour without being asked to */
{
    static const u16 e[] = {0x231A, 0x231B, 0x23E9, 0x23EA, 0x23EB, 0x23EC, 0x23F0, 0x23F3, 0x25FD, 0x25FE, 0x2614, 0x2615, 0x267F, 0x2693, 0x26A1, 0x26AA, 0x26AB, 0x26BD, 0x26BE, 0x26C4, 0x26C5, 0x26CE, 0x26D4, 0x26EA, 0x26F2, 0x26F3, 0x26F5, 0x26FA,
        0x26FD, 0x2705, 0x270A, 0x270B, 0x2728, 0x274C, 0x274E, 0x2753, 0x2754, 0x2755, 0x2757, 0x2795, 0x2796, 0x2797, 0x27B0, 0x27BF, 0x2B1B, 0x2B1C, 0x2B50, 0x2B55};
    if (c >= 0x1F000) return c < 0x1FB00;
    if (c >= 0x2648 && c <= 0x2653) return 1;
    for (unsigned i = 0; c >= 0x231A && c < 0x2B60 && i < sizeof(e) / 2; ++i) if (e[i] == c) return 1;
    return 0;
}
static int pick_in(PICK* k, FONT* f, int cp, int wght, int bold, int slant)
{
    int g = f ? font_glyph(f, cp) : 0;
    if (!g) return 0;
    k->f = f; k->gid = g; k->wght = (short)wght; k->bold = (u8)bold; k->slant = (u8)slant; k->how = 1; k->adv = font_advance(f, g, wght);
    return 1;
}
static float old_width(int cp, int mono);
#define CP_ICON  0x110000       /* + glyph of the first font of a page */
#define CP_EMOJI 0x200000       /* + glyph of the emoji font */
static const PICK* pick(int cp, const STYLE* s)
{
    FSET* set = set_of(s); PICK* k = &g_pick[((u32)cp * 2654435761u >> 12 ^ set->id * 977u) % NPICK];
    if (k->set == set->id && k->cp == cp && k->gen == g_fontGen) return k;
    int b = set->wght >= 600, it = set->italic != 0, soft = 0;
    memset(k, 0, sizeof(*k)); k->cp = cp;
    if (cp >= CP_EMOJI) { FONT* f = sysfont(SF_EMOJI); k->f = f; k->gid = cp - CP_EMOJI; k->how = f ? 1 : 3; k->wght = 400; k->adv = f ? font_advance(f, k->gid, 400) : 0; }
    else if (cp >= CP_ICON)
    {
        k->how = 3;
        for (int i = 0; i < set->n; ++i) if (set->e[i].face && set->e[i].face->state == 3) { FENT* e = &set->e[i]; k->f = e->face->w->f; k->gid = cp - CP_ICON; k->how = 1; k->wght = e->wght; k->bold = e->bold; k->slant = e->slant; k->adv = font_advance(k->f, k->gid, k->wght); break; }
    }
    else if (is_zero(cp) || (cp < 32 && cp != '\t')) k->how = 3;
    else
    {
        int at = cp == 0xA0 || cp == '\t' || cp == 0x202F ? ' ' : cp == 0x2011 ? 0x2010 : cp, done = 0;
        for (int i = 0; !done && i < set->n; ++i)
        {
            FENT* e = &set->e[i]; FACE* f = e->face;
            if (f)
            {
                if (!face_has(f, at)) continue;
                if (f->state == 3) done = pick_in(k, f->w->f, at, e->wght, e->bold, e->slant);
                else if (f->state < 3) { soft = 1; if (!f->state) { f->state = 1; set->p->wantFont = 1; } }
            }
            else
            {
                if (emoji_first(at)) done = pick_in(k, sysfont(SF_EMOJI), at, 400, 0, 0);
                if (!done) done = pick_in(k, sysfont(e->sys), at, 400, e->bold, e->slant);
            }
        }
        for (int i = SF_CJK; !done && at > 0x7F && i < NSF; ++i) done = pick_in(k, sysfont(i), at, 400, i <= SF_SC && b, i != SF_EMOJI && it);
        if (!done) { k->how = shape_of(cp) ? 2 : cp >= 0xE000 && cp < 0xF900 ? 3 : 0; k->adv = old_width(cp, set->n && !set->e[0].face && set->e[0].sys >= SF_MONO && set->e[0].sys <= SF_MONOB); }
    }
    (void)soft;
    k->set = set->id; k->gen = g_fontGen;       /* loading a font on the way may have changed neither */
    return k;
}
static float old_width(int cp, int mono)
{
    float u; int l, r;                          /* in 1/16 of the font size */
    cp = plain_char(cp);
    if (cp < 0x7F) u = mono ? 8.6f : cp == ' ' ? 4.5f : is_digit(cp) ? 8.2f : ink(cp, &l, &r) ? (float)(r - l + 1) + 1.5f : 8;
    else if (shape_of(cp)) u = cp == 0xB7 ? 5 : 12;
    else u = cp < 0x1100 ? 8.5f : 16;
    return u / 16;
}
static float char_width(int cp, const STYLE* s)
{
    const PICK* k = pick(cp, s);
    return k->how == 3 ? 0 : k->adv * s->fs + s->lspace + (cp == ' ' ? s->wspace : 0);
}
/* prev: the character before it, so that pairs like "AV" move together; 0 or a space: none */
static float char_adv(int cp, int prev, const STYLE* s)
{
    static struct { FONT* f; u32 key, gen; float v; } keep[4096];
    const PICK* k = pick(cp, s); FONT* f = k->f; int g = k->gid; float w = k->how == 3 ? 0 : k->adv * s->fs + s->lspace + (cp == ' ' ? s->wspace : 0);
    if (prev <= ' ' || cp == ' ' || k->how != 1 || (cp >= 0x1100 && prev >= 0x1100)) return w;
    k = pick(prev, s);
    if (k->how != 1 || k->f != f) return w;
    u32 key = (u32)k->gid << 16 | (u32)(g & 0xFFFF), h = (key * 2654435761u >> 14 ^ (u32)((unsigned long long)f >> 5)) % 4096;
    if (keep[h].f != f || keep[h].key != key || keep[h].gen != g_fontGen) { keep[h].f = f; keep[h].key = key; keep[h].gen = g_fontGen; keep[h].v = font_kern(f, k->gid, g); }
    return w + keep[h].v * s->fs;
}
static int upper_of(int c)
{
    if (c < 0x80) return c >= 'a' && c <= 'z' ? c - 32 : c;
    if ((c >= 0xE0 && c <= 0xFE && c != 0xF7) || (c >= 0x3B1 && c <= 0x3C9 && c != 0x3C2) || (c >= 0x430 && c <= 0x44F)) return c - 32;
    if (c >= 0x450 && c <= 0x45F) return c - 80;
    return c >= 0x100 && c < 0x138 && c & 1 ? c - 1 : c;
}
static int lower_of(int c)
{
    if (c < 0x80) return low(c);
    if ((c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3A9) || (c >= 0x410 && c <= 0x42F)) return c + 32;
    if (c >= 0x400 && c <= 0x40F) return c + 80;
    return c >= 0x100 && c < 0x138 && !(c & 1) ? c + 1 : c;
}
/* Reads what is shown for the next letters: one character, a sign of an icon font or an emoji of several parts */
static int text_next(const char* t, int n, const STYLE* s, int prev, int* out)
{
    int c, k = utf8_next(t, n, &c);
    if (is_sp(c)) { *out = ' '; return k; }
    if (s->transform == 2) c = lower_of(c); else if (s->transform == 1 || (s->transform == 3 && prev <= ' ')) c = upper_of(c);
    *out = c;
    if (s->font && s->font->p && s->font->p->face && (is_name(c) && c < 0x80) && (prev <= ' ' || prev >= CP_ICON) && fmet(s)->icon)
    {
        int used = 0, len = 0, g = 0;
        while (len < n && len < 60 && is_name((u8)t[len]) && (u8)t[len] < 0x80) ++len;
        for (int i = 0; i < s->font->n && !g; ++i) if (s->font->e[i].face && s->font->e[i].face->state == 3) { used = 0; g = font_ligature(s->font->e[i].face->w->f, t, len, &used); break; }
        if (g && used) { *out = CP_ICON + g; return used; }
    }
    if (c >= 0x1100 && c <= 0x1112 && k < n)        /* Korean written in parts, as macOS names files */
    {
        int v, q = utf8_next(t + k, n - k, &v), f, r;
        if (v >= 0x1161 && v <= 0x1175)
        {
            c = 0xAC00 + ((c - 0x1100) * 21 + v - 0x1161) * 28; k += q;
            if (k < n) { r = utf8_next(t + k, n - k, &f); if (f >= 0x11A8 && f <= 0x11C2) { c += f - 0x11A7; k += r; } }
            *out = c;
        }
        return k;
    }
    const u8* z = (const u8*)t + k; int left = n - k, joined = left >= 3 && ((z[0] == 0xEF && z[1] == 0xB8 && z[2] == 0x8F) || (z[0] == 0xE2 && ((z[1] == 0x80 && z[2] == 0x8D) || (z[1] == 0x83 && z[2] == 0xA3))));
    if (joined || (c >= 0x1F1E6 && c <= 0x1F1FF) || c == 0x1F3F4 || (c >= 0x261D && left >= 4 && z[0] == 0xF0 && z[1] == 0x9F && z[2] == 0x8F && z[3] >= 0xBB))
    {
        FONT* f = sysfont(SF_EMOJI); int used = 0, g = f ? font_ligature(f, t, mini(n, 60), &used) : 0, q;
        if (g && used >= k) k = used;
        else if (!joined || z[0] != 0xEF || !f || !(g = font_glyph(f, c))) return k;
        while (k < n) { utf8_next(t + k, n - k, &q); if (q != 0xFE0F) break; k += 3; }
        *out = CP_EMOJI + g;
    }
    return k;
}
static float text_w(const char* t, int n, const STYLE* s)
{
    float w = 0; int prev = ' ';
    for (int i = 0; i < n; ) { int c; i += text_next(t + i, n - i, s, prev, &c); w += char_adv(c, prev, s); prev = c; }
    return w;
}
static int text_px(const char* t, int n, const STYLE* s) { return (int)(text_w(t, n, s) + 0.99f); }
static int local_next(const char* t, int* cp)   /* two-byte Korean */
{
    int c = (u8)*t;
    if (c < 0x80 || !t[1]) { *cp = c < 0x80 ? c : '?'; return 1; }
    c = kr_to_ucs(c << 8 | (u8)t[1]);
    *cp = c ? c : '?';
    return 2;
}
static int local_px(const char* t, const STYLE* s, int pass)
{
    float w = 0;
    while (*t) { int c; t += local_next(t, &c); w += char_width(pass ? 0x2022 : c, s); }
    return (int)(w + 0.99f);
}

/* ============================================================ drawn glyphs */
/* size in pixels, sub: quarters of a pixel to the right. x, y of the result: from the pen on the base line. 0: nothing to draw */
static const GLY* gly_of(const PICK* k, int cp, float size, int sub, u32 fg)
{
    static GLY old; unsigned sz = (unsigned)(size * 16 + 0.5f);
    if (k->how == 0)
    {
        int fs = maxi(1, (int)(size + 0.5f)), b = 0; const GLYPH* g = glyph(cp, fs, b, 0);
        if (!g) return 0;
        old.w = g->w; old.h = g->h; old.x = 0; old.y = -(int)(size * 0.8125f + 0.5f); old.color = 0; old.px = g->px;
        return &old;
    }
    if (k->how != 1 || !sz) return 0;
    GLY* g = &g_gly[((u32)k->gid * 2654435761u >> 9 ^ sz * 7919u ^ (u32)sub * 1031u ^ (u32)k->wght * 131u ^ (u32)((unsigned long long)k->f >> 5)) % NGLY];
    if (g->f == k->f && g->gid == k->gid && g->size == sz && g->sub == sub && g->wght == k->wght && g->bold == k->bold && g->slant == k->slant && (!g->color || g->fg == fg)) return g->px ? g : 0;
    FONT_BITMAP o; memset(&o, 0, sizeof(o));
    if (g_glyBytes > 16U * 1024 * 1024) gly_clear();
    if (g->px) { g_glyBytes -= (unsigned)(g->w * g->h * (g->color ? 4 : 1)); free(g->px); }
    memset(g, 0, sizeof(*g));
    g->f = k->f; g->gid = k->gid; g->size = sz; g->sub = (u8)sub; g->wght = k->wght; g->bold = k->bold; g->slant = k->slant; g->fg = fg;
    if (!font_draw(k->f, k->gid, size, (float)sub * 0.25f, k->wght, k->bold ? 1 / 24.0f : 0, k->slant, fg | 0xFF000000, &o) || !o.px) return 0;
    g->w = o.w; g->h = o.h; g->x = o.x; g->y = o.y; g->color = (u8)o.color; g->px = o.px; g_glyBytes += (unsigned)(o.w * o.h * (o.color ? 4 : 1));
    return g;
}
/* Covered part of a pixel as it is drawn: thin dark letters on white look too weak without this */
static int gly_cov(int c, u32 col)
{
    static u8 t[2][256];
    if (!t[0][255]) for (int k = 0; k < 2; ++k) for (int i = 0; i < 256; ++i) { int v = i + i * (255 - i) * (k ? 30 : 0) / 25500; t[k][i] = (u8)(v > 255 ? 255 : v); }
    return t[((col >> 16 & 255) * 3 + (col >> 8 & 255) * 6 + (col & 255)) / 10 > 140][c];
}
