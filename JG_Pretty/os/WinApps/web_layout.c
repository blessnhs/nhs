/* web_layout.c - HTML tree, CSS cascade, box layout and painting. See web_layout.h.
 * This file: memory, names, characters, glyphs, the HTML parser and the public functions.
 * web_layout_css.h: style sheets. web_layout_box.h: layout. web_layout_paint.h: painting. */
#include "web_layout.h"
#include "web_html5.h"
#include "utf8_euckr.h"

#ifdef WL_HOST_TEST
#define IMP extern
#else
#define IMP __declspec(dllimport)
#endif
IMP void* malloc(unsigned long long n);
IMP void  free(void* p);
IMP void* memcpy(void* d, const void* s, unsigned long long n);
IMP void* memset(void* d, int v, unsigned long long n);
IMP int   memcmp(const void* a, const void* b, unsigned long long n);
IMP unsigned long long strlen(const char* s);
IMP int   snprintf(char* out, unsigned long long cap, const char* fmt, ...);
IMP unsigned GetTickCount(void);
IMP void* calloc(unsigned long long n, unsigned long long size);

#include "../Kernel/64bit/source/EnglishFont.c"
#include "../Kernel/64bit/source/HangulFont.c"

typedef unsigned char u8;
typedef unsigned int  u32;
typedef unsigned short u16;
typedef struct FSET FSET;

static int maxi(int a, int b) { return a > b ? a : b; }
static int mini(int a, int b) { return a < b ? a : b; }
static float fabs_(float v) { return v < 0 ? -v : v; }
static int low(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int is_sp(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
static int is_digit(int c) { return c >= '0' && c <= '9'; }
static int is_name(int c) { return (low(c) >= 'a' && low(c) <= 'z') || is_digit(c) || c == '-' || c == '_' || c >= 0x80; }
static int slen(const char* s) { return (int)strlen(s); }
static int ieq(const char* a, const char* b)
{
    while (*a && low((u8)*a) == low((u8)*b)) { ++a; ++b; }
    return !*a && !*b;
}
static int ieqn(const char* a, int n, const char* b)
{
    int i = 0;
    for (; i < n && b[i]; ++i) if (low((u8)a[i]) != low((u8)b[i])) return 0;
    return i == n && !b[i];
}
/* p is lower case */
static int starts(const char* s, const char* p) { while (*p) if (low((u8)*s++) != *p++) return 0; return 1; }
static const char* find_i(const char* s, const char* what)
{
    for (; *s; ++s) if (starts(s, what)) return s;
    return 0;
}
static int in_list(const char* t, const char* list)
{
    int n = slen(t);
    for (const char* s = list; *s; )
    {
        const char* e = s;
        while (*e && *e != ' ') ++e;
        if (e - s == n && !memcmp(s, t, (unsigned)n)) return 1;
        s = *e ? e + 1 : e;
    }
    return 0;
}

/* ============================================================ data */
typedef struct CHUNK { struct CHUNK* next; unsigned used, size; } CHUNK;
typedef struct NAME { struct NAME* next; char s[1]; } NAME;

typedef struct { float lov, lop, hiv, hip; u8 lo, hi; } LIM;
typedef struct { u8 set; float v, p; const LIM* m; } LEN;    /* v pixels + p percent; set 0 = auto; m: not less than lo and not more than hi, for min(100%, 600px) */

enum { D_NONE, D_INLINE, D_BLOCK, D_IBLOCK, D_FLEX, D_IFLEX, D_GRID, D_TABLE, D_ROWGROUP, D_ROW, D_CELL, D_CONTENTS, D_LISTITEM };
enum { P_STATIC, P_REL, P_ABS, P_FIXED };
enum { A_START, A_CENTER, A_END, A_STRETCH, A_BETWEEN, A_AROUND, A_EVENLY, A_BASELINE, A_AUTO };
enum { WS_NORMAL, WS_NOWRAP, WS_PRE, WS_PREWRAP, WS_PRELINE };

#define MAXSTOP 32
typedef struct { int kind, n, circle, repeat, lab, size; float angle; u8 corner; u32 hint; LEN cx, cy, rx, ry, at[MAXSTOP]; u32 c[MAXSTOP]; } GRAD;     /* kind 0 linear, 1 radial, 2 conic; size 0 farthest-corner, 1 closest-side, 2 closest-corner, 3 farthest-side, 4 rx ry; lab: mixed as 1 oklab, 2 oklch; hint: "red, 20%, blue" */
typedef struct { const char *img, *pos, *size, *rep, *clip, *orig, *px, *py, *blend; } BGV;       /* the lists as written */
typedef struct BGL { struct BGL* next; GRAD* grad; const char* url; int img; LEN px, py, w, h; u8 fit, rx, ry, clip, orig, blend; } BGL;     /* one layer; rx, ry 0 repeat, 1 once, 2 round, 3 space; clip, orig 1 border, 2 padding, 3 content, 4 text */
typedef struct { int x, y, blur, spread, inset; u32 col; } SHADOW;
typedef struct VAR { struct VAR* next; const char* name; const char* val; } VAR;

typedef struct STYLE {
    /* inherited */
    u32   color;
    float fs, lh;           /* lh < 0: factor of the font size, else pixels */
    struct FSET* font; const char* ff; short wght;     /* resolved fonts; family as written; weight */
    u8    bold, italic, mono, align, ws, lstyle, transform, hidden, wbreak, pixel, tal, lsin, capb, hyph, tabs, uofs, rtl, aleft, fsabs, tbal;      /* tal: text-align-last, 4 left; lsin: list marker inside; hyph 1: no hyphens; uofs: uoff is set */
    float uoff; u32 accent; const char *lstr, *quotes;
    float cqw, cqh, cqwi, cqhi;         /* size of the container around it, 0 = none: for itself, for what is inside */
    float lspace, wspace;
    u8    collapse; short bspx, bspy;   /* borders of tables */
    int   tsx, tsy, tsb; u32 tscol;     /* text-shadow */
    VAR*  vars;
    /* not inherited */
    u8    wfit;                         /* width: fit-content and the like */
    u8    disp, pos, sticky, flt, clr, bbox, ovf, deco, valign, wrap, col, rev, ellipsis, fit;
    u8    justify, aitems, aself, acontent, zset, jitems, jself, tfix;
    int   z, order;
    LEN   w, h, minw, minh, maxw, maxh, mg[4], pd[4], off[4], basis, gapx, gapy, rr[4], ry[4], tx, ty;     /* rr: round corners from the top left on, ry: their height if it differs */
    float bw[4], grow, shrink, opac, ratio;
    u32   bc[4], bg;
    u8    bs[4];
    BGV   bgv, mkv; BGL *bgl, *mkl, *bil;     /* background, mask, border-image */
    const char *bimg, *bislice, *birep, *opos, *content, *gcols, *grows, *gareas, *garea, *gcol, *growp, *gauto, *gce, *gre, *gacols;
    u8    gflow, igrid, jset, dstyle, dcolset, noapp, msc, fsnew, crs, mark;       /* dstyle, crs: 2 solid 3 dashed 4 dotted 5 double 6 wavy; mark: shape of a list marker */
    u32 dcol, crc; float dthick, crw, fsraw, zm; struct STYLE* mk;        /* line of text-decoration, rule between columns, style of ::marker */
    u8 ctype;    /* container-type: 1 inline-size, 2 size */
    const char* cname;     /* grid-auto-flow: 1 column, 2 dense; inline-grid */
    struct SUBG* sub;
    int   shy, shblur;      /* how far the shadows reach */
    SHADOW* sh; int nsh;
    u8    blend, bgclip, bgdirty, clampn, cols, outs, adir, afill, apause;
    LEN   colw;
    const char *xform, *xorg, *filter, *clipp, *back, *aname, *aease, *creset, *cinc;
    const char *rot, *scl, *trl;
    float trd, trw; u8 trm; const char* trez;      /* transition: length, delay, 1 opacity 2 transform 4 colour 8 background */
    float lop, adur, adelay, aiter;     /* lop: opacity of the whole group */
    float ow, ooff; u32 ocol;           /* outline */
} STYLE;

typedef struct ATTR { struct ATTR* next; const char* name; const char* val; } ATTR;
typedef struct TRANS { float op[2]; unsigned col[2], bg[2], t0; const char* xf[2]; unsigned char on, have; } TRANS;       /* a change of style on its way: from, to */
typedef struct NODE NODE;
typedef struct FRAG { struct FRAG* next; NODE* node; const char* s; int n, x, y, w, h, asc; float fx, fw, sp; u8 dots, hyph; } FRAG;     /* fx: part of a pixel right of x; fw: exact width; sp: added to every space (justify) */

struct NODE {
    NODE *parent, *first, *last, *next, *prev;
    const char* tag;        /* 0 for text */
    const char* text;
    const char* id;
    const char** cls; int ncls;
    ATTR* attr;
    STYLE* st;
    u8    synth;            /* made by the style pass: 1 = ::before/::after, 2 = wrapper around text */
    u8    hasBlock;         /* an inline element with a block inside is laid out as a block */
    u8    mgauto;
    u8    cells;            /* its children are table cells without a row (1); a table without rows and cells (2) */
    int   ctl, img;    /* number + 1 */
    int   svg;              /* kept image of an svg or canvas; link: sheet number + 1 */
    int   scy, sch;         /* scroll position and height of the content (overflow: auto) */
    int   sa, sb;           /* selected part of a text */
    int   hid, formno;      /* handle for scripts */
    u8    hov;              /* the mouse is over it */
    struct TRANS* tr;
    STYLE* stb; const char* anN; unsigned anT; u8 anEnd;    /* style without the animation, its name and start */
    int   frm;              /* page inside an iframe, number + 1 */
    int   nline, clampH; struct FRAG* clampF;    /* line-clamp */
    u32   phc;              /* colour of the placeholder */
    int   index;            /* list item number; column of a table cell */
    int   colspan, rowspan;
    int   bal, nlines;      /* text-wrap: balance makes the lines this much shorter; how many there are */
    u8    skip;             /* so much of the text stands in ::first-letter */
    int   capt, capb;       /* room above and below its border: captions, half of a legend */
    int   coln, colw, colh; /* text in columns: how many, how far apart, how high */
    int   cqw, cqh;         /* a container: size of the content that its queries were answered with */
    /* layout; x, y relative to the box lp that contains this one, ax, ay to the page */
    int   x, y, w, h, ax, ay;
    int   mg[4], pd[4], bd[4];
    int   minc, maxc, minin, base; /* base: first baseline from the top, -1 none */
    int   cl, ct, cr, cb;   /* clip */
    FRAG  *frag, *fragLast;
    NODE* lp;
};

enum { S_TAG, S_ID, S_CLASS, S_ATTR, S_FIRST, S_LAST, S_NTH, S_NTHLAST, S_ONLY, S_NOT, S_EMPTY, S_CHECKED, S_ROOT, S_NEVER, S_NTHTYPE, S_LASTTYPE, S_DISABLED, S_LINK, S_IS, S_HOVER, S_FOCUS, S_FOCUSIN, S_HAS, S_SCOPE, S_FORM, S_NTHLASTTYPE };
typedef struct COMP COMP;
typedef struct { u8 kind, op; const char* a; const char* b; COMP* list; int n, m; } SIMPLE;
struct COMP { COMP* left; char comb; int n; SIMPLE* s; COMP* alt; };
typedef struct DECL { struct DECL* next; int prop; const char* name; const char* val; u8 imp; } DECL;
typedef struct CQ { struct CQ* up; const char *name, *a, *e; } CQ;       /* @container */
typedef struct PROP { struct PROP* next; const char *name, *val; u8 inh; } PROP;      /* @property */
typedef struct RULE { struct RULE* next; const CQ* cq; COMP* sel; DECL* decl; int spec, order; u8 pseudo; u8 nneed, need[4]; const char* key; } RULE;      /* need: names that an element around must have, see around_bit() */

enum { C_TEXT, C_PASS, C_AREA, C_CHECK, C_RADIO, C_SELECT, C_SUBMIT, C_BUTTON, C_HIDDEN, C_RESET, C_RANGE, C_COLOR };
typedef struct { u8 kind, on, disabled, set; NODE* node; int form, sel; const char* name; int caret, mark; char val[1024]; char* raw; u32 rawSum; } CTL;      /* mark..caret is selected; raw: see ctl_store() */
typedef struct { const char* url; int state, w, h; u8* px; u8 alpha; u32 tint, sig; int noref; } IMG;     /* alpha: px is premultiplied */       /* state: 0 wanted, 1 asked for, 2 here, 3 failed */

#define NHASH 4096
#define MAXCTL 400
#define MAXANIM 300
#define MAXFRAME 12
typedef struct KEYSTEP { struct KEYSTEP* next; float at; DECL* decl; } KEYSTEP;
typedef struct KEYS { struct KEYS* next; const char* name; KEYSTEP* step; } KEYS;
typedef struct { NODE* n; WL_PAGE* sub; int state, scroll, sheet; char url[768]; } FRAME;
#define MAXIMG 2048
#define MAXLAYER 190
#define MAXSHEET 64
#define MAXHOVER 1024

struct WL_PAGE {
    CHUNK *mem, *sheetMem, *lay;    /* page, parsed rules, one layout */
    NAME*  names[NHASH];
    NODE  *root, *body;
    char   title[128];
    const char* base;
    RULE*  bucket[NHASH]; RULE* any; int nrule;
    const char *sheetUrl[MAXSHEET], *sheetText[MAXSHEET]; int nsheet;
    CTL*   ctl; int nctl;
    IMG    img[MAXIMG]; int nimg;
    int    focus, openSel;          /* control numbers, -1 none */
    int    width, viewH, height, depth, dark, nnode;
    int    dirty;                   /* 1: layout, 2: the sheets changed too */
    u32    pageBg;
    char   hl[128]; int hlLen;
    float  zoom;
    struct FACE* face; struct FSET* fset; int nface, wantFont; u32 faceGen;    /* web_layout_text.h */
    COMP*  hovc[MAXHOVER]; int nhovc, regHover, hasFocus;   /* selectors with :hover */
    NODE*  hovNode;
    NODE  *selA, *selB; int selAo, selBo;
    char   tail[1024];              /* text behind the caret while the input helper works */
    int    synths, forms;
    NODE*  freeNodes;
    NODE** hnd; int nhnd, capHnd;   /* nodes that scripts know, by number */
    CHUNK* qmem;
    const NODE* scope; int badSel;  /* :scope; the last selector was wrong */
    const char* target;             /* :target */
    const char* layers[MAXLAYER]; int nlayer, layer;
    int    wantSubmit;
    CQ* cq; int hasZoom, hasLetter, hasCq, impDepth; PROP* props;
    KEYS*  keys; NODE* anim[MAXANIM]; int nanim, anmTicks; NODE* ended[32]; int nended;
    CHUNK* anm; CHUNK** am;         /* values of the current moment */
    unsigned now, layT, layMs;
    FRAME  frame[MAXFRAME]; int nframe, inner;
    struct { const char* n; int v; } cnt[48]; int ncnt, cntBase;     /* counters */
};

/* ============================================================ memory and names */
static void* chunk_alloc(CHUNK** list, unsigned n)
{
    /* Out of memory ends in this block: the page is then wrong, but nothing else is overwritten */
    static long long spare[8192];
    n = (n + 7) & ~7U;
    CHUNK* c = *list;
    if (!c || c->used + n > c->size)
    {
        unsigned size = n > 120000 ? n : 120000;
        c = (CHUNK*)malloc(sizeof(CHUNK) + (unsigned long long)size);
        if (!c) { if (n > sizeof(spare)) return 0; memset(spare, 0, n); return spare; }
        c->next = *list; c->used = 0; c->size = size;
        *list = c;
    }
    void* r = (char*)(c + 1) + c->used;
    c->used += n;
    memset(r, 0, n);
    return r;
}
static void chunk_free(CHUNK** list) { while (*list) { CHUNK* n = (*list)->next; free(*list); *list = n; } }
static void* pmem(WL_PAGE* p, unsigned n) { return chunk_alloc(&p->mem, n); }
static void* lmem(WL_PAGE* p, unsigned n) { return chunk_alloc(&p->lay, n); }

static char* pstr(CHUNK** m, const char* s, int n)
{
    char* d = (char*)chunk_alloc(m, (unsigned)n + 1);
    if (!d) { static char none[1]; return none; }
    memcpy(d, s, (unsigned)n);
    return d;
}

static u32 hash_ptr(const void* v) { unsigned long long x = (unsigned long long)v; return (u32)((x >> 3) * 2654435761ULL >> 14) % NHASH; }

static u8 around_bit(const char* name) { unsigned long long x = (unsigned long long)name; return (u8)((x >> 3) * 2654435761ULL >> 20); }

/* One pointer per distinct name, so names compare as pointers. fold: to lower case. */
static const char* name_of(WL_PAGE* p, const char* s, int n, int fold)
{
    u32 h = 5381;
    for (int i = 0; i < n; ++i) h = h * 33 + (u32)(fold ? low((u8)s[i]) : (u8)s[i]);
    h %= NHASH;
    for (NAME* e = p->names[h]; e; e = e->next)
    {
        int i = 0;
        while (i < n && e->s[i] && (u8)e->s[i] == (fold ? low((u8)s[i]) : (u8)s[i])) ++i;
        if (i == n && !e->s[i]) return e->s;
    }
    NAME* e = (NAME*)pmem(p, (unsigned)sizeof(NAME) + (unsigned)n);
    if (!e) return "";
    for (int i = 0; i < n; ++i) e->s[i] = (char)(fold ? low((u8)s[i]) : s[i]);
    e->next = p->names[h]; p->names[h] = e;
    return e->s;
}
static const char* nm(WL_PAGE* p, const char* s) { return name_of(p, s, slen(s), 0); }

/* ============================================================ characters and glyphs */
static int utf8_next(const char* s, int left, int* cp)
{
    u8 c = (u8)s[0];
    if (c < 0x80) { *cp = c; return 1; }
    int n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 0;
    if (!n || n > left) { *cp = '?'; return 1; }
    int v = n == 2 ? c & 31 : n == 3 ? c & 15 : c & 7;
    for (int i = 1; i < n; ++i) { if (((u8)s[i] & 0xC0) != 0x80) { *cp = '?'; return 1; } v = v << 6 | (s[i] & 63); }
    *cp = v;
    return n;
}
static int utf8_put(int c, char* o)
{
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | c >> 6); o[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { o[0] = (char)(0xE0 | c >> 12); o[1] = (char)(0x80 | (c >> 6 & 63)); o[2] = (char)(0x80 | (c & 63)); return 3; }
    o[0] = (char)(0xF0 | c >> 18); o[1] = (char)(0x80 | (c >> 12 & 63)); o[2] = (char)(0x80 | (c >> 6 & 63)); o[3] = (char)(0x80 | (c & 63));
    return 4;
}
#include "web_ksx_sym.h"
static int kr_to_ucs(int k)
{
    static unsigned short t[(0xC9 - 0xA1) * 256]; static int ready;
    if (!ready)
    {
        for (unsigned i = 0; i < sizeof(g_ksx1001Map) / sizeof(g_ksx1001Map[0]); ++i)
            if (g_ksx1001Map[i].euckr >= 0xA100 && g_ksx1001Map[i].euckr < 0xC900) t[g_ksx1001Map[i].euckr - 0xA100] = g_ksx1001Map[i].ucs;
        for (unsigned i = 0; i < sizeof(kKsxSym) / sizeof(kKsxSym[0]); ++i) t[kKsxSym[i][1] - 0xA100] = kKsxSym[i][0];
        ready = 1;
    }
    return k >= 0xA100 && k < 0xC900 ? t[k - 0xA100] : 0;
}
static int ucs_to_kr(int c)
{
    int lo = 0, hi = (int)(sizeof(g_ksx1001Map) / sizeof(g_ksx1001Map[0])) - 1;
    while (lo <= hi)
    {
        int m = (lo + hi) / 2;
        if (g_ksx1001Map[m].ucs == c) return g_ksx1001Map[m].euckr;
        if (g_ksx1001Map[m].ucs < c) lo = m + 1; else hi = m - 1;
    }
    lo = 0; hi = (int)(sizeof(kKsxSym) / sizeof(kKsxSym[0])) - 1;
    while (lo <= hi)
    {
        int m = (lo + hi) / 2;
        if (kKsxSym[m][0] == c) return kKsxSym[m][1];
        if (kKsxSym[m][0] < c) lo = m + 1; else hi = m - 1;
    }
    return 0;
}
int wl_can_type(int c) { return c < 0x80 || ucs_to_kr(c) != 0; }

/* Substitutes for characters the fonts do not have */
static int plain_char(int c)
{
    if (c < 0x80) return c == '`' ? '\'' : c;
    if (c >= 0xAC00 && c < 0xD7A4) return c;
    if (c >= 0xFF01 && c <= 0xFF5E) return c - 0xFEE0;
    if (c >= 0xC0 && c <= 0xFF)
        return "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPsaaaaaaaceeeeiiiidnooooo/ouuuuypy"[c - 0xC0];
    switch (c)
    {
        case 0xA0: case 0x2002: case 0x2003: case 0x2009: case 0x202F: case 0x3000: return ' ';
        case 0x2018: case 0x2019: case 0x2032: return '\'';
        case 0x201C: case 0x201D: case 0x2033: return '"';
        case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2015: case 0x2212: case 0x2500: return '-';
        case 0x3010: case 0x300C: case 0x300E: return '[';
        case 0x3011: case 0x300D: case 0x300F: return ']';
        case 0x3001: return ',';
        case 0x3002: return '.';
        case 0xA9: return 'c';
        case 0xAE: return 'r';
    }
    return c;
}
/* Shapes drawn by hand instead of a glyph */
enum { SH_NONE, SH_DISC, SH_DOT, SH_SQUARE, SH_RIGHT, SH_LEFT, SH_DOWN, SH_UP, SH_CHECK, SH_STAR, SH_CROSS, SH_RING, SH_DOTS };
static int shape_of(int c)
{
    if (c == 0xB7) return SH_DOT;
    if (c < 0x2000 || c > 0x30FB) return 0;
    switch (c)
    {
        case 0x2022: case 0x25CF: case 0x26AB: return SH_DISC;
        case 0x30FB: case 0x22C5: return SH_DOT;
        case 0x25A0: case 0x25AA: return SH_SQUARE;
        case 0x25B6: case 0x25BA: case 0x203A: case 0x276F: case 0x2192: case 0x3009: return SH_RIGHT;
        case 0x25C0: case 0x25C4: case 0x2039: case 0x276E: case 0x2190: case 0x3008: return SH_LEFT;
        case 0x25BC: case 0x25BE: case 0x2193: return SH_DOWN;
        case 0x25B2: case 0x25B4: case 0x2191: return SH_UP;
        case 0x2713: case 0x2714: return SH_CHECK;
        case 0x2605: case 0x2606: return SH_STAR;
        case 0x2715: case 0x2716: case 0x2717: return SH_CROSS;
        case 0x25CB: return SH_RING;
        case 0x2026: return SH_DOTS;
    }
    return 0;
}

/* First and last column with ink of an English letter */
static int ink(int cp, int* l, int* r)
{
    static signed char tl[95], tr[95]; static int ready;
    if (!ready)
    {
        for (int g = 0; g < 95; ++g)
        {
            int a = 8, b = -1;
            for (int y = 0; y < 16; ++y) for (int x = 0; x < 8; ++x)
                if (g_vucEnglishFontAA[g * 128 + y * 8 + x] > 60) { if (x < a) a = x; if (x > b) b = x; }
            tl[g] = (signed char)a; tr[g] = (signed char)b;
        }
        ready = 1;
    }
    if (cp <= 0x20 || cp > 0x7E) return 0;
    *l = tl[cp - 32]; *r = tr[cp - 32];
    return *r >= *l;
}

typedef struct { int key; short fs, w, h; u8 bold; u8* px; } GLYPH;
#define NGLYPH 2048
static GLYPH g_glyph[NGLYPH];

static int src_cov(int cp, int kidx, int x, int y)
{
    if (y < 0 || y > 15 || x < 0) return 0;
    if (kidx >= 0) return x > 15 ? 0 : (g_vusHangulFont[kidx * 16 + y] >> (15 - x) & 1) * 255;
    return x > 7 ? 0 : g_vucEnglishFontAA[(cp - 32) * 128 + y * 8 + x];
}
static const GLYPH* glyph(int cp, int fs, int bold, int mono)
{
    cp = plain_char(cp);
    int key = cp | mono << 30;
    GLYPH* g = &g_glyph[((u32)cp * 131U + (u32)fs * 7919U + (u32)bold * 31U + (u32)mono * 57U) % NGLYPH];
    if (g->px && g->key == key && g->fs == fs && g->bold == bold) return g;
    int kidx = -1, cells = 8, x0 = 0;
    if (cp >= 0x7F || cp < 32)
    {
        int k = ucs_to_kr(cp);
        if (k >= 0xB0A1 && k <= 0xC8FE) kidx = ((k >> 8) - 0xB0) * 94 + (k & 0xFF) - 0xA1 + 51;
        else if (k >= 0xA4A1 && k <= 0xA4D3) kidx = k - 0xA4A1;
        if (kidx < 0 || kidx >= 2401) return 0;
        cells = 16;
    }
    else if (!mono) { int l, r; if (ink(cp, &l, &r)) x0 = l; }
    float sc = (float)fs / 16, gap = cells == 8 && !mono ? 0.6f : 0;    /* half of the room between letters */
    int w = mini(200, (int)((float)cells * sc) + 2 + (bold ? fs / 20 : 0)), h = mini(200, (int)(16 * sc) + 1);
    u8* px = (u8*)malloc((unsigned)(w * h));
    if (!px) return 0;
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x)
    {
        int sum = 0;
        for (int sy = 0; sy < 3; ++sy) for (int sx = 0; sx < 3; ++sx)
        {
            float fx = ((float)x + ((float)sx + 0.5f) / 3) / sc + 15.5f + (float)x0 - gap, fy = ((float)y + ((float)sy + 0.5f) / 3) / sc + 15.5f;
            int ix = (int)fx, iy = (int)fy;
            float ax = fx - (float)ix, ay = fy - (float)iy;
            ix -= 16; iy -= 16;
            float c = ((float)src_cov(cp, kidx, ix, iy) * (1 - ax) + (float)src_cov(cp, kidx, ix + 1, iy) * ax) * (1 - ay)
                    + ((float)src_cov(cp, kidx, ix, iy + 1) * (1 - ax) + (float)src_cov(cp, kidx, ix + 1, iy + 1) * ax) * ay;
            if (sc > 1.2f) { c = (c - 118) * sc + 118; c = c < 0 ? 0 : c > 255 ? 255 : c; }    /* large text: sharpen the edge */
            sum += (int)c;
        }
        px[y * w + x] = (u8)(sum / 9);
    }
    if (bold)
        for (int y = 0; y < h; ++y) for (int x = w - 1; x >= 0; --x)
            for (int k = 1; k <= maxi(1, fs / 20) && k <= x; ++k) if (px[y * w + x - k] > px[y * w + x]) px[y * w + x] = px[y * w + x - k];
    if (g->px) free(g->px);
    g->key = key; g->fs = (short)fs; g->bold = (u8)bold; g->w = (short)w; g->h = (short)h; g->px = px;
    return g;
}

static const char* css_skip(const char* s, const char* e);
static const char* css_until(const char* s, const char* e, const char* stop);
static float css_num(const char** s);
#include "web_layout_text.h"

/* ============================================================ HTML */
static const char* attr_of(const NODE* n, const char* name)
{
    for (ATTR* a = n->attr; a; a = a->next) if (ieq(a->name, name)) return a->val;
    return 0;
}
static int tag_is(const NODE* n, const char* t) { return n && n->tag && ieq(n->tag, t); }

static NODE* node_new(WL_PAGE* p, NODE* parent, const char* tag)
{
    if (p->nnode >= 60000) return 0;
    NODE* n = p->freeNodes;
    if (n) { p->freeNodes = n->next; memset(n, 0, sizeof(*n)); }
    else n = (NODE*)pmem(p, sizeof(NODE));
    if (!n) return 0;
    ++p->nnode;
    n->tag = tag; n->parent = parent;
    if (parent)
    {
        n->prev = parent->last;
        if (parent->last) parent->last->next = n; else parent->first = n;
        parent->last = n;
    }
    return n;
}
static void node_unlink(NODE* n)
{
    if (n->prev) n->prev->next = n->next; else n->parent->first = n->next;
    if (n->next) n->next->prev = n->prev; else n->parent->last = n->prev;
}

#include "web_entities.h"
/* "&amp;" and the like: the character, 0 if it is none; *two is a second one that a few names have */
static int entity(const char* s, int left, int inAttr, int* used, int* two)
{
    static const u16 win[32] = {0x20AC, 0x81, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160, 0x2039, 0x152, 0x8D, 0x17D, 0x8F,
                                0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122, 0x161, 0x203A, 0x153, 0x9D, 0x17E, 0x178};
    int i = 1, v = 0;
    *two = 0;
    if (left < 3) return 0;
    if (s[1] == '#')
    {
        int hex = low(s[2]) == 'x', d = 0;
        for (i = hex ? 3 : 2; i < left; ++i, ++d)
        {
            int c = low((u8)s[i]);
            if (is_digit(c)) c -= '0';
            else if (hex && c >= 'a' && c <= 'f') c -= 'a' - 10;
            else break;
            v = v > 0x10FFFF ? v : v * (hex ? 16 : 10) + c;
        }
        if (!d) return 0;
        *used = i + (i < left && s[i] == ';');
        if (v >= 0x80 && v < 0xA0) return win[v - 0x80];
        return !v || v > 0x10FFFF || (v >= 0xD800 && v < 0xE000) ? 0xFFFD : v;
    }
    while (i < left && i < 32 && (is_digit((u8)s[i]) || (low((u8)s[i]) >= 'a' && low((u8)s[i]) <= 'z'))) ++i;
    /* The whole name with ';', else the longest old name that it starts with */
    for (int n = i - 1; n > 1; --n)
    {
        int whole = n == i - 1 && i < left && s[i] == ';', a = 0, b = (int)(sizeof(g_entities) / sizeof(g_entities[0])) - 1;
        if (!whole && n > 6) continue;
        while (a <= b)
        {
            int m = (a + b) / 2, k = 0; const char* t = g_entities[m];
            while (k < n && t[k] == s[1 + k]) ++k;
            int c = k < n ? (u8)s[1 + k] - (u8)t[k] : t[k] == ' ' || t[k] == '!' ? 0 : -1;
            if (c < 0) b = m - 1;
            else if (c > 0) a = m + 1;
            else
            {
                if (!whole && t[k] != '!') break;
                if (!whole && inAttr && n + 1 < left && (s[n + 1] == '=' || is_digit((u8)s[n + 1]) || (low((u8)s[n + 1]) >= 'a' && low((u8)s[n + 1]) <= 'z'))) return 0;
                int* to = &v;
                for (t += k + (t[k] == '!') + 1; *t; ++t) if (*t == '+') to = two; else *to = *to * 16 + (*t <= '9' ? *t - '0' : *t - 'A' + 10);
                *used = n + 1 + whole;
                return v;
            }
        }
    }
    return 0;
}
static char* decode_text(WL_PAGE* p, const char* s, int n, int inAttr)
{
    char* d = (char*)pmem(p, (unsigned)(n + n / 4 + 8));    /* two names are shorter than what they stand for */
    int o = 0;
    if (!d) return pstr(&p->mem, "", 0);
    for (int i = 0; i < n; )
    {
        int used = 0, two, c = s[i] == '&' ? entity(s + i, n - i, inAttr, &used, &two) : 0;
        if (c) { o += utf8_put(c, d + o); if (two) o += utf8_put(two, d + o); i += used; }
        else { d[o++] = s[i] ? s[i] : ' '; ++i; }
    }
    d[o] = 0;
    return d;
}
static int blank_text(const char* t) { while (is_sp((u8)*t)) ++t; return !*t; }

static void add_text(WL_PAGE* p, NODE* cur, const char* s, int n)
{
    int k = 0;
    while (k < n && is_sp((u8)s[k])) ++k;
    if (n <= 0 || (k == n && in_list(cur->tag, "html head table tbody thead tfoot tr ul ol select colgroup dl"))) return;
    NODE* t = node_new(p, cur, 0);
    if (t) t->text = decode_text(p, s, n, 0);
}
static int tag_start(const char* h, int i, int len)
{
    int c = i + 1 < len && h[i] == '<' ? low((u8)h[i + 1]) : 0;
    return c == '/' || c == '!' || c == '?' || (c >= 'a' && c <= 'z');
}

static void read_classes(WL_PAGE* p, NODE* n, const char* v)
{
    int c = 0;
    for (int k = 0; v[k]; ++k) if (!is_sp((u8)v[k]) && (!k || is_sp((u8)v[k - 1]))) ++c;
    n->cls = (const char**)pmem(p, (unsigned)c * 8 + 8);
    for (int k = 0; v[k] && n->cls; )
    {
        if (is_sp((u8)v[k])) { ++k; continue; }
        int b = k;
        while (v[k] && !is_sp((u8)v[k])) ++k;
        n->cls[n->ncls++] = name_of(p, v + b, k - b, 0);
    }
}

/* "<b>a<p>b</b>c": b, i and the like that were still open when the element around them ended go on behind it */
#define FORMATS "b i u a em strong font small s strike code big tt nobr"
static int still_open(NODE* cur, NODE* q, NODE** re, int n)
{
    NODE* t[8]; int k = 0;
    for (; cur && cur != q; cur = cur->parent) if (k < 8 && in_list(cur->tag, FORMATS)) t[k++] = cur;
    while (k && n < 8) re[n++] = t[--k];
    return n;
}
static NODE* reopen(WL_PAGE* p, NODE* cur, NODE** re, int* n)
{
    for (int i = 0; i < *n; ++i)
    {
        NODE* c = node_new(p, cur, re[i]->tag);
        if (!c) break;
        c->attr = re[i]->attr; c->id = re[i]->id; c->cls = re[i]->cls; c->ncls = re[i]->ncls;
        cur = c;
    }
    *n = 0;
    return cur;
}
/* into: 0 for a whole page, else the element that gets the content */
static void parse_html(WL_PAGE* p, const char* h, int len, NODE* into)
{
    NODE *head = 0, *cur = into, *top = into, *re[8]; int nre = 0, inSvg = 0;
    if (!into)
    {
        p->root = node_new(p, 0, nm(p, "html"));
        if (!p->root) return;
        cur = head = node_new(p, p->root, nm(p, "head"));
        top = p->body = node_new(p, p->root, nm(p, "body"));
        if (!head || !top) return;
    }
    for (int i = 0; i < len; )
    {
        int s = i;
        while (i < len && !tag_start(h, i, len)) ++i;
        if (i > s)
        {
            int k = s;
            while (k < i && is_sp((u8)h[k])) ++k;
            if (cur == head && k < i) cur = top;
            if (k < i && nre) cur = reopen(p, cur, re, &nre);
            add_text(p, cur, h + s, i - s);
        }
        if (i >= len) break;
        if (h[i + 1] == '!' || h[i + 1] == '?')
        {
            if (i + 3 < len && h[i + 2] == '-' && h[i + 3] == '-')
            {
                i += 4;
                int a = i;
                if (h[i] == '>' || (h[i] == '-' && i + 1 < len && h[i + 1] == '>')) { NODE* t = node_new(p, cur, nm(p, "#comment")); if (t) t->text = ""; i += h[i] == '>' ? 1 : 2; continue; }   /* <!--> is a whole comment */
                while (i + 2 < len && !(h[i] == '-' && h[i + 1] == '-' && h[i + 2] == '>')) ++i;
                NODE* t = i - a < 4000 ? node_new(p, cur, nm(p, "#comment")) : 0;      /* frameworks mark places with them */
                if (t) t->text = pstr(&p->mem, h + a, i + 2 < len ? i - a : maxi(0, len - a));
                i += 3;
            }
            else
            {
                int a = i + (h[i + 1] == '!' ? 2 : 1);
                while (i < len && h[i] != '>') ++i;
                NODE* t = i - a < 400 && i > a && !(i - a > 6 && ieqn(h + a, 7, "doctype")) && h[a] != '[' ? node_new(p, cur, nm(p, "#comment")) : 0;    /* <?mark> is a comment too */
                if (t) t->text = pstr(&p->mem, h + a, i - a);
                ++i;
            }
            continue;
        }
        int close = h[i + 1] == '/';
        i += 1 + close;
        int a = i;
        while (i < len && is_name((u8)h[i])) ++i;
        const char* tag = name_of(p, h + a, i - a, 1);
        if (close)
        {
            while (i < len && h[i] != '>') ++i;
            ++i;
            if (in_list(tag, "html body")) continue;
            if (in_list(tag, "head")) { if (cur == head) cur = top; continue; }
            NODE* q = cur;
            /* A stray end tag does not close the table cell around it */
            while (q && q->tag != tag && q != top && q != head &&
                   !(in_list(q->tag, "td th table") && !in_list(tag, "table tr td th tbody thead tfoot"))) q = q->parent;
            int fmt = in_list(tag, FORMATS), had = 0;
            for (int k = nre; k-- && fmt && !had; ) if (re[k]->tag == tag) { for (int z = k; z + 1 < nre; ++z) re[z] = re[z + 1]; --nre; had = 1; }
            if (had) continue;
            if (q && q->tag == tag && q != top && q != head)
            {
                if (in_list(tag, "td th tr table tbody caption button")) nre = 0;
                else if (!inSvg) nre = still_open(cur, q, re, nre);
                cur = q->parent;
                if (tag_is(q, "svg")) inSvg = 0;
            }
            else if (in_list(tag, "br")) node_new(p, cur, tag);
            continue;
        }
        ATTR *first = 0, *last = 0;
        int selfClose = 0;
        while (i < len && h[i] != '>')
        {
            if (is_sp((u8)h[i]) || h[i] == '/') { if (h[i] == '/') selfClose = 1; ++i; continue; }
            int k = i++;
            while (i < len && h[i] != '=' && h[i] != '>' && h[i] != '/' && !is_sp((u8)h[i])) ++i;
            const char* an = name_of(p, h + k, i - k, 1); const char* av = "";
            while (i < len && is_sp((u8)h[i])) ++i;
            if (i < len && h[i] == '=')
            {
                ++i;
                while (i < len && is_sp((u8)h[i])) ++i;
                char q = i < len && (h[i] == '"' || h[i] == '\'') ? h[i++] : 0;
                int v = i;
                while (i < len && (q ? h[i] != q : !is_sp((u8)h[i]) && h[i] != '>')) ++i;
                av = decode_text(p, h + v, i - v, 1);
                if (q && i < len) ++i;
            }
            selfClose = 0;
            ATTR* at = (ATTR*)pmem(p, sizeof(ATTR));
            if (!at) return;
            at->name = an; at->val = av;
            ATTR* twin = first;
            while (twin && twin->name != an) twin = twin->next;
            if (twin) continue;             /* the first one counts */
            if (last) last->next = at; else first = at;
            last = at;
        }
        ++i;
        NODE* n = 0;
        if (in_list(tag, "html body")) { if (into) continue; n = tag == p->root->tag ? p->root : p->body; if (n == p->body) cur = n; if (n->attr) continue; }
        else if (in_list(tag, "head")) continue;
        else
        {
            if (cur == head && !in_list(tag, "title meta link style script base noscript template")) cur = top;
            /* End tags that may be left out */
            const char *stop = 0, *shut = 0;
            if (in_list(tag, "li")) { shut = "li"; stop = "ul ol menu"; }
            else if (in_list(tag, "dt dd")) { shut = "dt dd"; stop = "dl"; }
            else if (in_list(tag, "a") && !inSvg) { shut = "a"; stop = "table td th button"; }
            else if (in_list(tag, "button")) { shut = "button"; stop = "table"; }
            else if (in_list(tag, "tr")) { shut = "tr td th caption"; stop = "table"; }
            else if (in_list(tag, "td th")) { shut = "td th caption"; stop = "tr table"; }
            else if (in_list(tag, "tbody thead tfoot")) { shut = "tbody thead tfoot tr td th caption"; stop = "table"; }
            else if (in_list(tag, "option optgroup")) { shut = "option"; stop = "select"; }
            if (shut && shut[0] == 't') nre = 0;
            for (NODE* q = cur; shut && q && q != top && !in_list(q->tag, stop); q = q->parent)
                if (in_list(q->tag, shut)) cur = q->parent;
            /* Parts of a table that may be left out */
            if (in_list(tag, "tr") && tag_is(cur, "table")) cur = node_new(p, cur, nm(p, "tbody"));
            else if (in_list(tag, "td th") && in_list(cur->tag, "table tbody thead tfoot"))
            {
                if (tag_is(cur, "table")) cur = node_new(p, cur, nm(p, "tbody"));
                if (cur) cur = node_new(p, cur, nm(p, "tr"));
            }
            else if (in_list(tag, "col") && tag_is(cur, "table")) cur = node_new(p, cur, nm(p, "colgroup"));
            else if (tag_is(cur, "colgroup") && !in_list(tag, "col template")) cur = cur->parent;
            if (!cur) return;
            if (in_list(tag, "address article aside blockquote details div dl fieldset figure footer form h1 h2 h3 h4 h5 h6 header hr main nav ol p pre section table ul"))
                for (NODE* q = cur; q && q != top && !in_list(q->tag, "td th div button li section article"); q = q->parent)
                    if (in_list(q->tag, "p")) { nre = still_open(cur, q, re, nre); cur = q->parent; break; }
            if (in_list(tag, "h1 h2 h3 h4 h5 h6") && cur != top && in_list(cur->tag, "h1 h2 h3 h4 h5 h6")) cur = cur->parent;
            if (nre && !in_list(tag, "script style link meta template noscript table tr td th tbody thead tfoot caption col colgroup p div ul ol li dl dt dd h1 h2 h3 h4 h5 h6 section article header footer nav main aside form fieldset blockquote pre hr address center figure details summary")) cur = reopen(p, cur, re, &nre);
            int depth = 0;
            for (NODE* q = cur; q; q = q->parent) ++depth;
            if (depth > 300) continue;
            n = node_new(p, cur, tag);
            if (!n) return;
        }
        n->attr = first;
        for (ATTR* at = first; at; at = at->next)
        {
            if (ieq(at->name, "id") && !n->id) n->id = nm(p, at->val);
            if (ieq(at->name, "class") && !n->cls) read_classes(p, n, at->val);
        }
        if (n == p->root || n == p->body) continue;
        if (in_list(tag, "svg")) inSvg = 1;
        if (inSvg && selfClose) { if (in_list(tag, "svg")) inSvg = 0; continue; }
        if (in_list(tag, "script style title textarea template xmp iframe noscript"))
        {
            if (tag_is(n, "textarea")) { if (i < len && h[i] == '\r') ++i; if (i < len && h[i] == '\n') ++i; }
            int b = i, tl = slen(tag);
            if (!(selfClose && in_list(tag, "iframe")))
                while (i < len && !(h[i] == '<' && i + 2 + tl <= len && h[i + 1] == '/' && ieqn(h + i + 2, tl, tag))) ++i;
            /* Scripts run here, so what is in <noscript> is a text that nobody sees */
            if (in_list(tag, "style script template noscript")) n->text = pstr(&p->mem, h + b, i - b);
            else if (in_list(tag, "title textarea xmp")) { NODE* t = node_new(p, n, 0); if (t) t->text = decode_text(p, h + b, i - b, 0); }
            if (i > b || !selfClose) { while (i < len && h[i] != '>') ++i; ++i; }
            continue;
        }
        if (!in_list(tag, "br hr img input meta link area base col embed source track wbr param")) cur = n;
    }
}

static void copy_out(char* out, int cap, const char* s) { int i = 0; for (; s[i] && i < cap - 1; ++i) out[i] = s[i]; out[i] = 0; }

typedef struct { char* s; int n, cap; } GROW;
static void text_of(NODE* n, GROW* g);
static NODE* option_at(NODE* sel, int k);
static const char* option_text(NODE* o);
static int attached(const WL_PAGE* p, const NODE* n);
#include "web_layout_css.h"
#include "web_layout_box.h"
#include "web_layout_svg.h"
#include "web_layout_canvas.h"
#include "web_layout_paint.h"
#include "web_layout_fx.h"

/* ============================================================ page set-up */
static void to_local(const char* s, char* out, int cap)
{
    int o = 0, n = slen(s);
    for (int i = 0; i < n && o < cap - 2; )
    {
        int c, k; i += utf8_next(s + i, n - i, &c); if (!ucs_to_kr(c)) c = plain_char(c);
        if (c < 0x80) out[o++] = (char)c;
        else if ((k = ucs_to_kr(c))) { out[o++] = (char)(k >> 8); out[o++] = (char)k; }
        else out[o++] = '?';
    }
    out[o] = 0;
}

static u32 text_sum(const char* s) { u32 h = 2166136261U; while (*s) h = (h ^ (u8)*s++) * 16777619U; return h; }
/* The value of a control as it was given, in UTF-8 and of any length: val holds what fits and what the local encoding has.
   raw counts as long as nobody has typed, that is as long as val still has the same sum. */
static void ctl_store(CTL* c, const char* v)
{
    unsigned n = strlen(v) + 1; char* t = (char*)malloc(n);
    to_local(v, c->val, sizeof(c->val));
    if (t) memcpy(t, v, n);
    if (c->raw) free(c->raw);
    c->raw = t; c->rawSum = text_sum(c->val);
    c->caret = c->mark = slen(c->val);
}
static const char* ctl_raw(const CTL* c) { return c->raw && text_sum(c->val) == c->rawSum ? c->raw : 0; }
/* A script or the user gave it a value: "value", the text and "selected" no longer change it */
static int ctl_own(const CTL* c) { return c->set || (c->raw && !ctl_raw(c)); }
static void ctl_clear(CTL* c) { if (c->raw) free(c->raw); memset(c, 0, sizeof(*c)); }
/* The option that a list shows at first: the last one marked as selected, or the first that can be chosen */
static int first_choice(NODE* n)
{
    NODE* o; int sel = -1, free1 = -1, many = attr_of(n, "multiple") || num_attr(n, "size", 1) > 1, all = attr_of(n, "multiple") != 0;
    for (int i = 0; (o = option_at(n, i)); ++i)
    {
        if (attr_of(o, "selected") && !(all && sel >= 0)) sel = i;
        if (free1 < 0 && !attr_of(o, "disabled") && !(tag_is(o->parent, "optgroup") && attr_of(o->parent, "disabled"))) free1 = i;
    }
    return sel >= 0 ? sel : many ? -1 : free1;
}
static void ctl_setup(CTL* c)
{
    NODE* n = c->node; const char *t = attr_of(n, "type"), *v = attr_of(n, "value"); GROW g = {0, 0, 0}; int own = ctl_own(c), was = c->kind;
    if (!t) t = "";
    if (tag_is(n, "textarea")) { c->kind = C_AREA; if (own) return; text_of(n, &g); v = g.s; }
    else if (tag_is(n, "select")) { c->kind = C_SELECT; if (!own) c->sel = first_choice(n); v = 0; }
    else if (tag_is(n, "button")) c->kind = ieq(t, "button") ? C_BUTTON : ieq(t, "reset") ? C_RESET : C_SUBMIT;
    else if (ieq(t, "password")) c->kind = C_PASS;
    else if (ieq(t, "checkbox")) c->kind = C_CHECK;
    else if (ieq(t, "radio")) c->kind = C_RADIO;
    else if (ieq(t, "hidden")) c->kind = C_HIDDEN;
    else if (ieq(t, "range")) { c->kind = C_RANGE; if (!v) v = "50"; }
    else if (ieq(t, "color")) { c->kind = C_COLOR; if (!v) v = "#000000"; }
    else if (ieq(t, "submit") || ieq(t, "image")) { c->kind = C_SUBMIT; if (!v) v = ieq(t, "image") ? "" : "Submit"; }
    else if (ieq(t, "button")) c->kind = C_BUTTON;
    else if (ieq(t, "reset")) { c->kind = C_RESET; if (!v) v = "Reset"; }
    else if (ieq(t, "file")) { c->kind = C_BUTTON; v = "No file chosen"; }
    else c->kind = C_TEXT;
    if (own && (c->kind == C_SELECT || (was == c->kind || (was <= C_PASS && c->kind <= C_PASS)))) return;
    c->set = 0;
    ctl_store(c, v ? v : "");
    if (g.s) free(g.s);
}
/* What is in a <textarea> or <select> has changed. shown: the option that the list showed before, 0 for none; add: a new one */
static void inside_changed(WL_PAGE* p, NODE* n, NODE* shown, NODE* add)
{
    if (n && tag_is(n, "optgroup")) n = n->parent;
    CTL* c = n && n->ctl ? &p->ctl[n->ctl - 1] : 0; NODE* o;
    if (!c || (c->kind != C_AREA && c->kind != C_SELECT)) return;
    if (c->kind == C_AREA || !c->set) { ctl_setup(c); return; }
    if (add && tag_is(add, "option") && attr_of(add, "selected")) shown = add;
    for (int i = 0; shown && (o = option_at(n, i)); ++i) if (o == shown) { c->sel = i; return; }
    c->sel = shown ? first_choice(n) : -1;
}
static NODE* shown_option(WL_PAGE* p, NODE* n)
{
    if (n && tag_is(n, "optgroup")) n = n->parent;
    CTL* c = n && n->ctl ? &p->ctl[n->ctl - 1] : 0;
    return c && c->kind == C_SELECT && c->set && c->sel >= 0 ? option_at(n, c->sel) : 0;
}

/* The sheets that a sheet starts with are asked for like the others, but only used where they are named */
static void imports_of(WL_PAGE* p, const char* s)
{
    const char* e = s + slen(s); char u[1200];
    while ((s = css_skip(s, e)) < e && *s == '@')
    {
        const char *z = css_until(s, e, ";{"), *q; int i = 0;
        if (starts(s, "@import") && (q = import_url(s + 7, z, u, sizeof(u))) && !(has_in(q, z, "print") && !has_in(q, z, "screen")))
        {
            while (i < p->nsheet && !(p->sheetUrl[i] && ieq(p->sheetUrl[i], u))) ++i;
            if (i == p->nsheet && p->nsheet < MAXSHEET) p->sheetUrl[p->nsheet++] = pstr(&p->mem, u, slen(u));
        }
        else if (!starts(s, "@charset") && !starts(s, "@layer") && !starts(s, "@import")) break;
        if (z < e && *z == '{') break;
        s = z + 1;
    }
}
/* Registers titles, style sheets and form controls */
static void scan(WL_PAGE* p, NODE* n, int form)
{
    if (tag_is(n, "form")) form = n->formno = ++p->forms;
    if (tag_is(n, "title") && n->first && !p->title[0] && n->parent && in_list(n->parent->tag, "head body html"))
    {
        const char* t = n->first->text;
        while (is_sp((u8)*t)) ++t;
        to_local(t, p->title, sizeof(p->title));
        for (char* q = p->title; *q; ++q) if (is_sp((u8)*q)) *q = ' ';
    }
    if (tag_is(n, "base") && !p->base && attached(p, n)) p->base = attr_of(n, "href");
    const char *media = attr_of(n, "media"), *rel = attr_of(n, "rel"), *href = attr_of(n, "href");
    if (tag_is(n, "style")) { p->dirty = 2; if (n->text && find_i(n->text, "@import")) imports_of(p, n->text); if (n->first && n->first->text && find_i(n->first->text, "@import")) imports_of(p, n->first->text); }       /* read in the order of the page by the next layout */
    if (p->nsheet < MAXSHEET && !(n->svg && tag_is(n, "link")) && !(media && find_i(media, "print")))
    {
        if (tag_is(n, "link") && rel && href && href[0] && find_i(rel, "stylesheet") && !find_i(rel, "alternate")) { p->sheetUrl[p->nsheet++] = href; n->svg = p->nsheet; }
    }
    if (in_list(n->tag, "input button select textarea") && !n->ctl)
    {
        int i = 0;
        while (i < p->nctl && p->ctl[i].node) ++i;
        if (i < MAXCTL)
        {
            CTL* c = &p->ctl[i];
            if (i == p->nctl) { ++p->nctl; memset(c, 0, sizeof(*c)); }     /* never used before: nothing in it is valid */
            else ctl_clear(c);
            c->node = n; n->ctl = i + 1;
            c->name = attr_of(n, "name"); c->disabled = attr_of(n, "disabled") != 0; c->on = attr_of(n, "checked") != 0;
            ctl_setup(c);
        }
    }
    if (n->ctl) p->ctl[n->ctl - 1].form = form;
    if (tag_is(n, "iframe") && !n->frm && p->nframe < MAXFRAME && !p->inner) { FRAME* f = &p->frame[p->nframe++]; memset(f, 0, sizeof(*f)); f->n = n; n->frm = p->nframe; }
    for (NODE* q = n->first; q; q = q->next) if (q->tag) scan(p, q, form);
}

static int valid_utf8(const char* s, unsigned n)
{
    for (unsigned i = 0; i < n; )
    {
        u8 c = (u8)s[i]; unsigned k = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC2 ? 2 : 0;
        if (!k) return 0;
        if (i + k > n) return 1;            /* cut off at the end */
        for (unsigned j = 1; j < k; ++j) if (((u8)s[i + j] & 0xC0) != 0x80) return 0;
        i += k;
    }
    return 1;
}
/* EUC-KR page to UTF-8; out needs 2 * len + 8 bytes */
static unsigned from_euckr(const char* s, unsigned len, char* out)
{
    unsigned o = 0;
    for (unsigned i = 0; i < len; )
    {
        u8 c = (u8)s[i], d = i + 1 < len ? (u8)s[i + 1] : 0;
        if (c < 0x80 || !d) { out[o++] = c < 0x80 ? (char)c : '?'; ++i; continue; }
        int u = kr_to_ucs(c << 8 | d);
        if (!u && c == 0xA1) u = d == 0xA4 ? 0xB7 : d == 0xAE ? 0x2018 : d == 0xAF ? 0x2019 : d == 0xB0 ? 0x201C : d == 0xB1 ? 0x201D : d == 0xA6 ? 0x2026 : d == 0xA1 ? 0x3000 : 0;
        if (!u && c == 0xA3 && d > 0xA0) u = d - 0x80;
        o += (unsigned)utf8_put(u ? u : 0x25A1, out + o);
        i += 2;
    }
    return o;
}

WL_PAGE* wl_create(const char* html, unsigned len, int dark)
{
    if (!html || len > 24U * 1024 * 1024) return 0;
    WL_PAGE* p = (WL_PAGE*)malloc(sizeof(WL_PAGE));
    if (!p) return 0;
    memset(p, 0, sizeof(*p));
    p->focus = p->openSel = -1; p->dirty = 2; p->dark = dark;
    p->ctl = (CTL*)malloc(sizeof(CTL) * MAXCTL);
    char* conv = 0;
    if (len >= 3 && !memcmp(html, "\xEF\xBB\xBF", 3)) { html += 3; len -= 3; }
    if (!valid_utf8(html, len) && (conv = (char*)malloc((unsigned long long)len * 2 + 8))) { len = from_euckr(html, len, conv); html = conv; }
    if (p->ctl) parse_html(p, html, (int)len, 0);
    if (conv) free(conv);
    if (!p->ctl || !p->root || !p->body) { wl_destroy(p); return 0; }
    p->zoom = 1;
    scan(p, p->root, 0);
    return p;
}
void wl_destroy(WL_PAGE* p)
{
    if (!p) return;
    for (int i = 0; i < p->nimg; ++i) if (p->img[i].px) free(p->img[i].px);
    faces_drop(p); fsets_drop(p);
    chunk_free(&p->lay); chunk_free(&p->sheetMem); chunk_free(&p->mem);
    chunk_free(&p->qmem); chunk_free(&p->anm);
    for (int i = 0; i < p->nframe; ++i) if (p->frame[i].sub) wl_destroy(p->frame[i].sub);
    if (p->hnd) free(p->hnd);
    for (int i = 0; p->ctl && i < p->nctl; ++i) if (p->ctl[i].raw) free(p->ctl[i].raw);
    if (p->ctl) free(p->ctl);
    free(p);
}

int wl_sheet_url(WL_PAGE* p, int i, char* out, int cap)
{
    if (!p || i < 0 || i >= p->nsheet) return 0;
    copy_out(out, cap, p->sheetUrl[i] ? p->sheetUrl[i] : "");
    return 1;
}
void wl_sheet_set(WL_PAGE* p, int i, const char* css, unsigned len)
{
    if (!p || i < 0 || i >= p->nsheet || !css || len > 4U * 1024 * 1024) return;
    /* A relative url() refers to the sheet, not to the page: put the folder of the sheet in front */
    const char* base = p->sheetUrl[i] ? p->sheetUrl[i] : "";
    unsigned cut = 0, cnt = 0, o = 0;
    for (unsigned k = 0; base[k] && base[k] != '?'; ++k) if (base[k] == '/') cut = k + 1;
    for (unsigned k = 0; k + 4 < len; ++k) cnt += !memcmp(css + k, "url(", 4) || css[k] == '@';
    char* d = (char*)pmem(p, len + cnt * cut + 1);
    if (!d) return;
    for (unsigned k = 0; k < len && css[k]; )
    {
        if (css[k] == '@' && k + 9 < len && ieqn(css + k, 7, "@import"))
        {
            memcpy(d + o, css + k, 7); o += 7; k += 7;
            while (k < len && is_sp((u8)css[k])) d[o++] = css[k++];
            if (k >= len || (css[k] != '"' && css[k] != '\'')) continue;
        }
        else if (k + 5 >= len || memcmp(css + k, "url(", 4)) { d[o++] = css[k++]; continue; }
        else { memcpy(d + o, "url(", 4); o += 4; k += 4; }
        while (k < len && (is_sp((u8)css[k]) || css[k] == '"' || css[k] == '\'')) d[o++] = css[k++];
        int whole = k < len && (css[k] == '/' || css[k] == '#');
        for (unsigned z = k; z < len && z < k + 10 && css[z] != '/' && css[z] != '.'; ++z) if (css[z] == ':') whole = 1;
        if (!whole) { memcpy(d + o, base, cut); o += cut; }
    }
    p->sheetText[i] = d; p->dirty = 2;
    imports_of(p, d);
}

int wl_image_next(WL_PAGE* p, char* out, int cap)
{
    for (int i = 0; p && i < p->nimg; ++i)
        if (!p->img[i].state) { p->img[i].state = 1; copy_out(out, cap, p->img[i].url); return i; }
    return -1;
}
void wl_image_retry(WL_PAGE* p, int i) { if (p && i >= 0 && i < p->nimg && p->img[i].state == 1) p->img[i].state = 0; }
void wl_image_set(WL_PAGE* p, int i, int w, int h, unsigned char* bgra)
{
    if (!p || i < 0 || i >= p->nimg || p->img[i].px || !bgra || w <= 0 || h <= 0)
    {
        if (bgra) free(bgra);
        if (p && i >= 0 && i < p->nimg && !p->img[i].px) p->img[i].state = 3;
    }
    else { IMG* m = &p->img[i]; m->state = 2; m->w = w; m->h = h; m->px = bgra; }
    if (p) p->dirty = maxi(p->dirty, 1);
}
void wl_image_alpha(WL_PAGE* p, int i) { if (p && i >= 0 && i < p->nimg && p->img[i].px) p->img[i].alpha = 1; }
int wl_image_noref(WL_PAGE* p, int i) { return p && i >= 0 && i < p->nimg && p->img[i].noref; }
const char* wl_image_url(WL_PAGE* p, int i) { return p && i >= 0 && i < p->nimg ? p->img[i].url : ""; }
unsigned* wl_svg_image(const char* s, int len, int* w, int* h) { *w = *h = 0; return s && len > 8 && len < 8 * 1024 * 1024 ? svg_draw(0, s, len, w, h, 0xFF000000) : 0; }
const char* wl_title(WL_PAGE* p) { return p ? p->title : ""; }
const char* wl_base(WL_PAGE* p) { return p && p->base ? p->base : ""; }

#include "web_layout_edit.h"

/* ============================================================ mouse and forms */
/* Finds what is drawn last at a point: higher z wins, then later in the page */
static void hit_test(NODE* n, int x, int y, int vy, int z, int* best, NODE** out)
{
    if (skip_node(n) || !n->tag) return;
    if (!is_fixed(n)) y -= sticky_dy(n, y - vy);
    int yy = is_fixed(n) ? vy : y;
    if (n->st->zset) z = n->st->z * 2 + 1; else if (n->st->pos != P_STATIC) z = maxi(z, 1);
    if (x >= n->cl && x < n->cr && yy >= n->ct && yy < n->cb && !n->st->hidden && z >= *best)
    {
        if (disp_of(n) != D_INLINE && x >= n->ax && x < n->ax + n->w && yy >= n->ay && yy < n->ay + n->h) { *out = n; *best = z; }
        for (FRAG* f = n->frag; f; f = f->next)
            if (!f->node->tag && x >= n->ax + f->x - 1 && x <= n->ax + f->x + f->w && yy + n->scy >= n->ay + f->y - 3 && yy + n->scy < n->ay + f->y + f->h + 4) { *out = f->node->parent; *best = z; }
    }
    for (NODE* q = n->first; q; q = q->next) hit_test(q, x, y, vy, z, best, out);
}
static NODE* node_at(WL_PAGE* p, int x, int y, int vy)
{
    int best = -0x7FFFFFFF; NODE* r = 0;
    if (p->root->st) hit_test(p->root, x, y, vy, 0, &best, &r);
    return r;
}
int wl_hover_link(WL_PAGE* p, int x, int y, int viewY, char* out, int cap)
{
    if (!p || p->dirty) return 0;
    for (NODE* n = node_at(p, x, y, viewY); n; n = n->parent)
        if (tag_is(n, "a") && attr_of(n, "href")) { copy_out(out, cap, attr_of(n, "href")); return 1; }
        else if (embed_link(p, n)) { copy_out(out, cap, embed_link(p, n)); return 1; }
    return 0;
}
static NODE* by_id(NODE* n, const char* id)
{
    const char* a = tag_is(n, "a") ? attr_of(n, "name") : 0;
    if ((n->id && ieq(n->id, id)) || (a && ieq(a, id))) return n;
    for (NODE* q = n->first; q; q = q->next) if (q->tag) { NODE* r = by_id(q, id); if (r) return r; }
    return 0;
}
int wl_anchor_y(WL_PAGE* p, const char* id)
{
    NODE* n = p && id && *id ? by_id(p->root, id) : 0;
    return n && n->st && n->st->disp != D_NONE ? n->ay : -1;
}
static void toggle_attr(WL_PAGE* p, NODE* n, const char* name)
{
    ATTR** a = &n->attr;
    while (*a && !ieq((*a)->name, name)) a = &(*a)->next;
    if (*a) { *a = (*a)->next; return; }
    ATTR* k = (ATTR*)pmem(p, sizeof(ATTR));
    if (k) { k->name = nm(p, name); k->val = ""; *a = k; }
}
static NODE* label_target(WL_PAGE* p, NODE* n)
{
    const char* f = attr_of(n, "for");
    if (f) return by_id(p->root, f);
    for (int i = 0; i < p->nctl; ++i)
        for (NODE* q = p->ctl[i].node; q; q = q->parent) if (q == n) return p->ctl[i].node;
    return 0;
}

static void act_on(WL_PAGE* p, NODE* n, int x, WL_HIT* hit);

void wl_click(WL_PAGE* p, int x, int y, int viewY, WL_HIT* hit)
{
    memset(hit, 0, sizeof(*hit));
    if (!p || p->dirty) return;
    if (p->openSel >= 0)
    {
        MENU m; menu_rect(p, &m); CTL* c = &p->ctl[p->openSel];
        int yy = is_fixed(c->node) ? viewY : y;
        if (x >= m.x && x < m.x + m.w && yy >= m.y + 2 && yy < m.y + 2 + m.rows * MENU_ROW) { c->sel = m.top + (yy - m.y - 2) / MENU_ROW; c->set = 1;
            if (attr_of(c->node, "multiple")) { NODE* o = option_at(c->node, c->sel); if (o) toggle_attr(p, o, "selected"); p->dirty = maxi(p->dirty, 1); } }
        hit->control = p->openSel; p->openSel = -1; hit->type = WL_HIT_CHANGED;
        return;
    }
    set_focus(p, -1);
    NODE* n = node_at(p, x, y, viewY); FRAME* f = n ? frame_of(p, n) : 0;
    if (f)
    {
        int fx = x - n->ax - n->bd[3] - n->pd[3], fy = (is_fixed(n) ? viewY : y) - n->ay - n->bd[0] - n->pd[0];
        wl_click(f->sub, fx, fy + f->scroll, fy, hit); hit->frame = n->frm;
        return;
    }
    act_on(p, n, x, hit);
}
static void act_on(WL_PAGE* p, NODE* n, int x, WL_HIT* hit)
{
    for (; n; n = n->parent)
    {
        if (tag_is(n, "label")) { NODE* t = label_target(p, n); if (t && t->ctl) n = t; }
        if (n->ctl)
        {
            CTL* c = &p->ctl[n->ctl - 1];
            hit->control = n->ctl - 1;
            if (c->disabled) return;
            hit->type = WL_HIT_CHANGED;
            switch (c->kind)
            {
                case C_CHECK: c->on = !c->on; p->dirty = maxi(p->dirty, 1); break;
                case C_RADIO:
                    for (int i = 0; i < p->nctl; ++i)
                        if (p->ctl[i].kind == C_RADIO && p->ctl[i].form == c->form && p->ctl[i].name && c->name && ieq(p->ctl[i].name, c->name)) p->ctl[i].on = 0;
                    c->on = 1; p->dirty = maxi(p->dirty, 1);
                    break;
                case C_SELECT: p->openSel = n->ctl - 1; break;
                case C_SUBMIT: hit->type = c->form ? WL_HIT_SUBMIT : WL_HIT_CONTROL; break;
                case C_RESET: for (int i = 0; i < p->nctl; ++i) if (p->ctl[i].form == c->form && p->ctl[i].kind <= C_AREA) { p->ctl[i].val[0] = 0; p->ctl[i].set = 0; if (p->ctl[i].raw) { free(p->ctl[i].raw); p->ctl[i].raw = 0; } ctl_setup(&p->ctl[i]); } break;
                case C_BUTTON: hit->type = WL_HIT_CONTROL; break;
                case C_COLOR: break;
                case C_RANGE:
                {
                    int lo = num_attr(n, "min", 0), hi = maxi(lo + 1, num_attr(n, "max", 100)), w = maxi(1, n->w - 16);
                    snprintf(c->val, sizeof(c->val), "%d", lo + (maxi(0, mini(w, x - n->ax - 8)) * (hi - lo) + w / 2) / w);
                    break;
                }
                default: set_focus(p, n->ctl - 1); edit_click(p, x); break;
            }
            return;
        }
        if (tag_is(n, "summary") && tag_is(n->parent, "details")) { toggle_attr(p, n->parent, "open"); p->dirty = maxi(p->dirty, 1); hit->type = WL_HIT_CHANGED; return; }
        if (embed_link(p, n)) { hit->type = WL_HIT_LINK; copy_out(hit->href, sizeof(hit->href), embed_link(p, n)); return; }
        if (tag_is(n, "a") && attr_of(n, "href")) { hit->type = WL_HIT_LINK; copy_out(hit->href, sizeof(hit->href), attr_of(n, "href")); return; }
    }
}
void  wl_focus_clear(WL_PAGE* p) { if (p) { set_focus(p, -1); p->openSel = -1; } }
int   wl_focus_control(const WL_PAGE* p) { return p ? p->focus : -1; }

/* A text of a script that val cannot hold: too long, or with letters that the local encoding does not have */
static int long_value(const CTL* c)
{
    const char *r = c->kind <= C_AREA ? ctl_raw(c) : 0, *v = c->val; int u, w, n;
    if (!r) return 0;
    for (n = slen(r); n > 0; ) { int k = utf8_next(r, n, &u); r += k; n -= k; if (!*v) return 1; v += local_next(v, &w); if (u != w && w == '?') return 1; }
    return 0;
}
int wl_submit(WL_PAGE* p, int control, char* action, int actionCap, char* data, int dataCap, int* isPost, void (*enc)(const char*, char*, int))
{
    int script = control >= WL_BY_SCRIPT;
    if (script) control -= WL_BY_SCRIPT;
    if (!p || control < 0 || control >= p->nctl || !p->ctl[control].form) return 0;
    NODE* f = p->ctl[control].node;
    while (f && !tag_is(f, "form")) f = f->parent;
    if (!f) return 0;
    const char *a = attr_of(f, "action"), *m = attr_of(f, "method"); int o = 0;
    
    if (!script && p->ctl[control].kind == C_SUBMIT) { const char *a2 = attr_of(p->ctl[control].node, "formaction"), *m2 = attr_of(p->ctl[control].node, "formmethod"); if (a2) a = a2; if (m2) m = m2; }
    copy_out(action, actionCap, a ? a : ""); *isPost = m && ieq(m, "post"); data[0] = 0;
    for (int i = 0; i < p->nctl; ++i)
    {
        CTL* c = &p->ctl[i]; char name[256], n2[800], v2[3100], val[1024];
        if (!attached(p, c->node) || c->form != p->ctl[control].form || !c->name || !c->name[0] || c->disabled) continue;
        if ((c->kind == C_SUBMIT && (script || i != control)) || c->kind == C_BUTTON || c->kind == C_RESET || ((c->kind == C_CHECK || c->kind == C_RADIO) && !c->on)) continue;
        if (c->kind == C_SELECT && attr_of(c->node, "multiple"))
        {
            NODE* q;
            for (int k = 0; (q = option_at(c->node, k)); ++k)
            {
                if (!attr_of(q, "selected")) continue;
                const char* t = attr_of(q, "value");
                if (!t) { t = option_text(q); while (is_sp((u8)*t)) ++t; }
                to_local(t, val, sizeof(val)); to_local(c->name, name, sizeof(name)); enc(name, n2, sizeof(n2)); enc(val, v2, sizeof(v2));
                if (o + slen(n2) + slen(v2) + 3 > dataCap) return 0;
                o += snprintf(data + o, (unsigned)(dataCap - o), "%s%s=%s", o ? "&" : "", n2, v2);
            }
            continue;
        }
        if (c->kind == C_HIDDEN || long_value(c))
        {
            /* Encrypted sign-in data can be many kilobytes long */
            static const char hex[] = "0123456789ABCDEF"; const char* v = c->kind == C_HIDDEN ? attr_of(c->node, "value") : ctl_raw(c);
            to_local(c->name, name, sizeof(name)); enc(name, n2, sizeof(n2));
            if (o + slen(n2) + 3 > dataCap) return 0;
            o += snprintf(data + o, (unsigned)(dataCap - o), "%s%s=", o ? "&" : "", n2);
            for (; v && *v; ++v)
            {
                u8 b = (u8)*v;
                if (o + 4 > dataCap) return 0;
                if ((b >= '0' && b <= '9') || (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || b == '-' || b == '_' || b == '.' || b == '*') data[o++] = (char)b;
                else if (b == ' ') data[o++] = '+';
                else { data[o++] = '%'; data[o++] = hex[b >> 4]; data[o++] = hex[b & 15]; }
            }
            data[o] = 0;
            continue;
        }
        copy_out(val, sizeof(val), c->val);
        if ((c->kind == C_CHECK || c->kind == C_RADIO) && !val[0]) copy_out(val, sizeof(val), "on");
        if (c->kind == C_SELECT)
        {
            NODE* q = option_at(c->node, c->sel);
            if (!q) continue;
            const char* t = attr_of(q, "value");
            if (!t) { t = option_text(q); while (is_sp((u8)*t)) ++t; }
            to_local(t, val, sizeof(val));
        }
        to_local(c->name, name, sizeof(name)); enc(name, n2, sizeof(n2)); enc(val, v2, sizeof(v2));
        if (o + slen(n2) + slen(v2) + 3 > dataCap) return 0;        /* never send half a form */
        o += snprintf(data + o, (unsigned)(dataCap - o), "%s%s=%s", o ? "&" : "", n2, v2);
    }
    return 1;
}

static void find_in(WL_PAGE* p, NODE* n, int* k, int want, int* y)
{
    if (skip_node(n) || !n->tag) return;
    for (FRAG* f = n->frag; f; f = f->next)
        for (int i = 0; !f->node->tag && i + p->hlLen <= f->n; ++i)
            if (same_text(f->s + i, p->hl, p->hlLen)) { if (*k == want) *y = n->ay - n->scy + f->y; ++*k; }
    for (NODE* q = n->first; q; q = q->next) find_in(p, q, k, want, y);
}
int wl_find(WL_PAGE* p, const char* utf8, int n, int* outCount)
{
    int k = 0, y = -1;
    if (outCount) *outCount = 0;
    if (!p) return -1;
    p->hlLen = 0;
    if (!utf8 || !*utf8) return -1;
    copy_out(p->hl, sizeof(p->hl), utf8); p->hlLen = slen(p->hl);
    find_in(p, p->root, &k, -1, &y);
    if (outCount) *outCount = k;
    if (!k) return -1;
    int want = (n % k + k) % k;
    k = 0; find_in(p, p->root, &k, want, &y);
    return y;
}

#include "web_layout_dom.h"
