/*
 * print_core.h - printing over the network: pages from text and pictures, the two raster formats of driverless
 * printers (PWG Raster for IPP Everywhere / Mopria, Apple Raster for AirPrint), IPP over HTTP, and mDNS to find
 * printers. Nothing here depends on the window system. Include after the types, malloc and snprintf exist.
 */
#ifndef PRINT_CORE_H
#define PRINT_CORE_H
#include "web_font.h"

#define PC_COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

/* ------------------------------------------------------------------ growing buffer */
typedef struct { BYTE* p; int n, cap, bad; } BUF;

static BYTE* buf_room(BUF* b, int n)
{
    if (b->bad || n < 0 || b->n > 0x30000000 - n) { b->bad = 1; return 0; }
    if (b->n + n > b->cap)
    {
        int cap = b->cap ? b->cap * 2 : 4096;
        while (cap < b->n + n) cap *= 2;
        BYTE* p = (BYTE*)malloc((QWORD)cap);
        if (!p) { b->bad = 1; return 0; }
        if (b->n) memcpy(p, b->p, (QWORD)b->n);
        free(b->p);
        b->p = p;
        b->cap = cap;
    }
    b->n += n;
    return b->p + b->n - n;
}
static void buf_add(BUF* b, const void* d, int n) { BYTE* p = buf_room(b, n); if (p && n) memcpy(p, d, (QWORD)n); }
static void buf_text(BUF* b, const char* s) { buf_add(b, s, (int)strlen(s)); }
static void buf_be(BUF* b, DWORD v, int bytes) { BYTE* p = buf_room(b, bytes); while (p && bytes--) { p[bytes] = (BYTE)v; v >>= 8; } }
static void buf_free(BUF* b) { free(b->p); memset(b, 0, sizeof(*b)); }

static void pc_copy(char* d, const char* s, int n, int cap)
{
    if (n > cap - 1) n = cap - 1;
    memcpy(d, s, (QWORD)n);
    d[n] = 0;
}
static int pc_same(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }
static int pc_begins(const char* s, const char* with) { while (*with) if (*s++ != *with++) return 0; return 1; }
static int pc_num(const char* s) { int v = 0; while (*s >= '0' && *s <= '9' && v < 100000000) v = v * 10 + *s++ - '0'; return v; }

/* ------------------------------------------------------------------ paper */
typedef struct { const char *ipp, *label; int w, h; } PAPER;            /* hundredths of a millimetre */
static const PAPER g_paper[] = {
    {"iso_a4_210x297mm", "A4", 21000, 29700}, {"na_letter_8.5x11in", "Letter", 21590, 27940}, {"iso_a5_148x210mm", "A5", 14800, 21000},
    {"jis_b5_182x257mm", "B5", 18200, 25700}, {"na_legal_8.5x14in", "Legal", 21590, 35560}, {"iso_a3_297x420mm", "A3", 29700, 42000},
    {"na_index-4x6_4x6in", "사진 4x6", 10160, 15240}, {"na_5x7_5x7in", "사진 5x7", 12700, 17780},
};

/* ------------------------------------------------------------------ the document */
enum { DOC_NONE, DOC_TEXT, DOC_IMAGE, DOC_PDF };
enum { FONT_NORMAL, FONT_MONO, FONTS = 7 };                             /* the others stand in for characters that are missing */
static const char* const g_fontFile[FONTS] = {"Pretendard-Regular.woff2", "JetBrainsMono-Regular.woff2", "PretendardJP-Regular.woff2",
    "NotoSansSC.woff2", "NotoSansSymbols.woff2", "NotoSansSymbols2.woff2", "NotoSansMath.woff2"};

typedef struct { int at, len; } TLINE;
typedef struct { int cp, font, big; FONT_BITMAP b; } GLYPH;

typedef struct {
    int    kind, paper, pages;
    char   title[128];
    /* text, UTF-8 */
    char*  text; int len;
    TLINE* line; int lines, perPage;
    int    mono; float size;                                            /* points */
    /* picture, BGRA */
    BYTE*  px; int pw, ph;
    int    margin;                                                      /* the part of the paper that is not printed */
    /* the file itself */
    BYTE*  raw; int rawLen;
    FONT*  font[FONTS]; BYTE tried[FONTS];
    FONT*  (*loadFont)(int which);
    GLYPH  cache[512];
    float  cacheScale;
} DOC;

typedef struct { int w, h; BYTE* rgb; } PAGE;

static int utf8_next(const char* s, int n, int* cp)
{
    BYTE c = (BYTE)s[0];
    int k = c < 0x80 ? 1 : c < 0xC2 ? 0 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : c < 0xF5 ? 4 : 0;
    if (k == 0 || k > n) { *cp = 0xFFFD; return 1; }
    int v = k == 1 ? c : c & (0xFF >> (k + 1));
    for (int i = 1; i < k; ++i)
    {
        if (((BYTE)s[i] & 0xC0) != 0x80) { *cp = 0xFFFD; return 1; }
        v = v << 6 | ((BYTE)s[i] & 0x3F);
    }
    *cp = v;
    return k;
}

static FONT* doc_font(DOC* d, int i)
{
    if (!d->tried[i]) { d->tried[i] = 1; d->font[i] = d->loadFont ? d->loadFont(i) : 0; }
    return d->font[i];
}

/* The font that has the character, and its glyph */
static int doc_glyph(DOC* d, int cp, int* glyph)
{
    static const BYTE order[2][FONTS] = {{0, 2, 3, 4, 5, 6, 1}, {1, 0, 2, 3, 4, 5, 6}};
    for (int i = 0; i < FONTS; ++i)
    {
        int f = order[d->mono ? 1 : 0][i];
        FONT* font = doc_font(d, f);
        if (font && (*glyph = font_glyph(font, cp)) != 0) return f;
    }
    return -1;
}

static int wide_char(int cp) { return cp >= 0x1100 && (cp < 0x2000 || cp >= 0x2E80); }

/* Width as a part of the font size */
static float char_width(DOC* d, int cp)
{
    static float ascii[2][128];
    int glyph, mono = d->mono ? 1 : 0;
    if (cp < 32) return 0;
    if (mono) return wide_char(cp) ? 1.2f : 0.6f;
    if (cp < 128 && ascii[mono][cp] > 0) return ascii[mono][cp];
    int f = doc_glyph(d, cp, &glyph);
    float w = f < 0 ? 0.6f : font_advance(d->font[f], glyph, 400);
    if (cp < 128) ascii[mono][cp] = w;
    return w;
}

#define TEXT_MARGIN 1500                                                /* 15 mm */
static float doc_points(int hundredths) { return (float)hundredths * 72.0f / 2540.0f; }
static float doc_line_height(const DOC* d) { return d->size * 1.45f; }

/* Breaks the text into lines and counts the pages. 0: no memory */
static int doc_layout(DOC* d)
{
    const PAPER* p = &g_paper[d->paper];
    if (d->kind != DOC_TEXT) { d->pages = d->kind == DOC_IMAGE ? 1 : 0; return 1; }
    float width = doc_points(p->w - 2 * TEXT_MARGIN) / d->size, height = doc_points(p->h - 2 * TEXT_MARGIN - 700);
    BUF b = {0, 0, 0, 0};
    int i = 0;
    d->perPage = (int)(height / doc_line_height(d));
    if (d->perPage < 1) d->perPage = 1;
    while (i < d->len)
    {
        TLINE l = {i, 0};
        float x = 0;
        int space = -1, next = -1;
        while (i < d->len && d->text[i] != '\n' && d->text[i] != '\f')
        {
            int cp, k = utf8_next(d->text + i, d->len - i, &cp);
            float w = cp == '\t' ? 0 : char_width(d, cp);
            if (cp == '\t') { float tab = 4 * char_width(d, ' '); w = tab - (x - (float)(int)(x / tab) * tab); }
            if (x + w > width && i > l.at)
            {
                /* at the last space; a word that is longer than the line, and Korean and Chinese, anywhere */
                if (space > l.at && !wide_char(cp)) { l.len = space - l.at; next = space + 1; }
                else { l.len = i - l.at; next = i; while (next < d->len && d->text[next] == ' ') ++next; }
                break;
            }
            if (cp == ' ' || cp == '\t') space = i;
            x += w;
            i += k;
        }
        int form = 0;
        if (next >= 0) i = next;
        else { l.len = i - l.at; form = i < d->len && d->text[i] == '\f'; if (i < d->len) ++i; }
        if (l.len && d->text[l.at + l.len - 1] == '\r') --l.len;
        buf_add(&b, &l, sizeof(l));
        if (form) while (b.n / (int)sizeof(TLINE) % d->perPage) { l.len = 0; buf_add(&b, &l, sizeof(l)); }
    }
    if (b.bad) { buf_free(&b); return 0; }
    free(d->line);
    d->line = (TLINE*)b.p;
    d->lines = b.n / (int)sizeof(TLINE);
    d->pages = d->lines ? (d->lines + d->perPage - 1) / d->perPage : 1;
    return 1;
}

static void cache_clear(DOC* d) { for (int i = 0; i < PC_COUNT(d->cache); ++i) { free(d->cache[i].b.px); memset(&d->cache[i], 0, sizeof(GLYPH)); } }

static void doc_free(DOC* d)
{
    cache_clear(d);
    free(d->text); free(d->line); free(d->px); free(d->raw);
    d->text = 0; d->line = 0; d->px = d->raw = 0;
    d->kind = DOC_NONE; d->pages = d->lines = d->len = d->rawLen = 0;
}

static void page_char(DOC* d, PAGE* p, int cp, float x, float y, float size)
{
    int big = (int)(size * 16), h = (int)((unsigned)(cp * 31 + big) % PC_COUNT(d->cache));
    GLYPH* g = &d->cache[h];
    if (cp <= 32) return;
    if (!g->cp || g->cp != cp || g->big != big)
    {
        int glyph = 0, f = doc_glyph(d, cp, &glyph);
        free(g->b.px);
        memset(g, 0, sizeof(*g));
        if (f < 0) return;
        if (!font_draw(d->font[f], glyph, size, 0, 400, 0, 0, 0, &g->b)) memset(&g->b, 0, sizeof(g->b));
        g->cp = cp; g->big = big; g->font = f;
    }
    if (!g->b.px || g->b.color) return;
    if (d->mono) x += (char_width(d, cp) * size - font_advance(d->font[g->font], font_glyph(d->font[g->font], cp), 400) * size) / 2;
    int px = (int)(x + 0.5f) + g->b.x, py = (int)(y + 0.5f) + g->b.y;
    for (int j = 0; j < g->b.h; ++j)
    {
        if (py + j < 0 || py + j >= p->h) continue;
        for (int i = 0; i < g->b.w; ++i)
        {
            int a = g->b.px[j * g->b.w + i];
            if (!a || px + i < 0 || px + i >= p->w) continue;
            BYTE* o = p->rgb + ((long long)(py + j) * p->w + px + i) * 3;
            for (int c = 0; c < 3; ++c) o[c] = (BYTE)(o[c] * (255 - a) / 255);
        }
    }
}

static float page_text(DOC* d, PAGE* p, const char* s, int n, float x, float y, float size)
{
    float start = x, tab = 4 * char_width(d, ' ') * size;
    for (int i = 0; i < n; )
    {
        int cp, k = utf8_next(s + i, n - i, &cp);
        i += k;
        if (cp == '\t') { x += tab - (x - start - (float)(int)((x - start) / tab) * tab); continue; }
        page_char(d, p, cp, x, y, size);
        x += char_width(d, cp) * size;
    }
    return x;
}

/* The picture as large as the printable part, turned if that makes it larger */
static void page_image(DOC* d, PAGE* p, float dpi)
{
    int m = (int)((float)d->margin * dpi / 2540.0f);
    int aw = p->w - 2 * m, ah = p->h - 2 * m, turn = (d->pw > d->ph) != (aw > ah), sw = turn ? d->ph : d->pw, sh = turn ? d->pw : d->ph;
    if (aw < 1 || ah < 1 || !d->px) return;
    long long w = aw, h = (long long)sh * aw / sw;
    if (h > ah) { h = ah; w = (long long)sw * ah / sh; }
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    int x0 = (p->w - (int)w) / 2, y0 = (p->h - (int)h) / 2;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            /* 16.16 box of the source: averaged when it is larger than a pixel, else between four pixels */
            long long fx = ((long long)x << 16) * sw / w, fy = ((long long)y << 16) * sh / h, stepx = ((long long)sw << 16) / w, stepy = ((long long)sh << 16) / h;
            long long c[3] = {0, 0, 0}, sum = 0;
            if (stepx < 65536) { fx += stepx / 2 - 32768; stepx = 65536; }
            if (stepy < 65536) { fy += stepy / 2 - 32768; stepy = 65536; }
            for (long long v = fy >> 16; v * 65536 < fy + stepy; ++v)
            {
                long long t = v * 65536, wy = (t + 65536 < fy + stepy ? t + 65536 : fy + stepy) - (t > fy ? t : fy);
                for (long long u = fx >> 16; u * 65536 < fx + stepx; ++u)
                {
                    long long s = u * 65536, wx = (s + 65536 < fx + stepx ? s + 65536 : fx + stepx) - (s > fx ? s : fx), k = (wx >> 4) * (wy >> 4);
                    int ux = (int)(u < 0 ? 0 : u >= sw ? sw - 1 : u), vy = (int)(v < 0 ? 0 : v >= sh ? sh - 1 : v);
                    const BYTE* q = d->px + (turn ? (long long)ux * d->pw + (d->pw - 1 - vy) : (long long)vy * d->pw + ux) * 4;
                    c[0] += q[2] * k; c[1] += q[1] * k; c[2] += q[0] * k;
                    sum += k;
                }
            }
            BYTE* o = p->rgb + ((long long)(y0 + y) * p->w + x0 + x) * 3;
            for (int i = 0; i < 3 && sum; ++i) o[i] = (BYTE)((c[i] + sum / 2) / sum);
        }
}

/* Draws page number `number` (from 0, -1 an empty one). 0: no memory */
static int doc_render(DOC* d, int number, float dpi, PAGE* p)
{
    const PAPER* paper = &g_paper[d->paper];
    p->w = (int)((float)paper->w * dpi / 2540.0f + 0.5f);
    p->h = (int)((float)paper->h * dpi / 2540.0f + 0.5f);
    p->rgb = (BYTE*)malloc((QWORD)p->w * (QWORD)p->h * 3);
    if (!p->rgb) return 0;
    memset(p->rgb, 255, (QWORD)p->w * (QWORD)p->h * 3);
    if (number < 0) return 1;
    if (d->kind == DOC_IMAGE) page_image(d, p, dpi);
    if (d->kind != DOC_TEXT) return 1;
    if (d->cacheScale != dpi) { cache_clear(d); d->cacheScale = dpi; }
    float k = dpi / 72.0f, x = doc_points(TEXT_MARGIN) * k, y = doc_points(TEXT_MARGIN) * k + d->size * k;
    for (int i = number * d->perPage; i < d->lines && i < (number + 1) * d->perPage; ++i, y += doc_line_height(d) * k)
        page_text(d, p, d->text + d->line[i].at, d->line[i].len, x, y, d->size * k);
    char foot[180];
    snprintf(foot, sizeof(foot), "%s   %d / %d", d->title, number + 1, d->pages);
    page_text(d, p, foot, (int)strlen(foot), x, doc_points(paper->h - 1000) * k, 8 * k);
    return 1;
}

/* ------------------------------------------------------------------ raster formats */
typedef struct { int urf, color, dpi, duplex, back, pages; } RASTER;   /* back: 0 as it is, 1 upside down, 2 turned by 180 degrees */

/* Equal lines once with a count, then runs of equal pixels and of different ones */
static void raster_line(BUF* b, const BYTE* s, int w, int bpp)
{
    for (int x = 0; x < w; )
    {
        int n = 1;
        const BYTE* p = s + x * bpp;
        #define SAME(i) (memcmp(s + (i) * bpp, s + ((i) + 1) * bpp, (QWORD)bpp) == 0)
        if (x + 1 < w && SAME(x))
        {
            while (n < 128 && x + n < w && SAME(x + n - 1)) ++n;
            BYTE* o = buf_room(b, 1 + bpp);
            if (!o) return;
            o[0] = (BYTE)(n - 1);
            memcpy(o + 1, p, (QWORD)bpp);
        }
        else
        {
            while (n < 128 && x + n < w && !(x + n + 1 < w && SAME(x + n))) ++n;
            BYTE* o = buf_room(b, 1 + n * bpp);
            if (!o) return;
            o[0] = (BYTE)(n == 1 ? 0 : 257 - n);
            memcpy(o + 1, p, (QWORD)(n * bpp));
        }
        #undef SAME
        x += n;
    }
}

static void put_be32(BYTE* p, DWORD v) { p[0] = (BYTE)(v >> 24); p[1] = (BYTE)(v >> 16); p[2] = (BYTE)(v >> 8); p[3] = (BYTE)v; }

static void raster_start(BUF* b, const RASTER* r)
{
    if (r->urf) { buf_add(b, "UNIRAST", 8); buf_be(b, (DWORD)r->pages, 4); }
    else buf_text(b, "RaS2");
}

/* Changes the picture of the page: it is grey afterwards when the job is, and turned when it is a back side */
static void raster_page(BUF* b, const RASTER* r, PAGE* p, int number, const char* media)
{
    int w = p->w, h = p->h, bpp = r->color ? 3 : 1, line = w * bpp;
    if (!r->color)
        for (long long i = 0, n = (long long)w * h; i < n; ++i) p->rgb[i] = (BYTE)((p->rgb[i * 3] * 77 + p->rgb[i * 3 + 1] * 150 + p->rgb[i * 3 + 2] * 29 + 128) >> 8);
    int back = r->duplex && (number & 1) ? r->back : 0;
    if (r->urf)
    {
        BYTE* o = buf_room(b, 32);
        if (!o) return;
        memset(o, 0, 32);
        o[0] = (BYTE)(bpp * 8); o[1] = (BYTE)(r->color ? 1 : 0); o[2] = (BYTE)(r->duplex ? 3 : 1); o[3] = 4;
        put_be32(o + 12, (DWORD)w); put_be32(o + 16, (DWORD)h); put_be32(o + 20, (DWORD)r->dpi);
    }
    else
    {
        BYTE* o = buf_room(b, 1796);
        if (!o) return;
        memset(o, 0, 1796);
        memcpy(o, "PwgRaster", 9);
        put_be32(o + 272, (DWORD)(r->duplex ? 1 : 0));
        put_be32(o + 276, (DWORD)r->dpi); put_be32(o + 280, (DWORD)r->dpi);
        put_be32(o + 340, 1);
        put_be32(o + 352, (DWORD)((w * 72 + r->dpi / 2) / r->dpi)); put_be32(o + 356, (DWORD)((h * 72 + r->dpi / 2) / r->dpi));
        put_be32(o + 372, (DWORD)w); put_be32(o + 376, (DWORD)h);
        put_be32(o + 384, 8); put_be32(o + 388, (DWORD)(bpp * 8)); put_be32(o + 392, (DWORD)line);
        put_be32(o + 400, (DWORD)(r->color ? 19 : 18));
        put_be32(o + 420, (DWORD)bpp);
        put_be32(o + 452, (DWORD)r->pages);
        put_be32(o + 456, back == 2 ? 0xFFFFFFFFU : 1);
        put_be32(o + 460, back ? 0xFFFFFFFFU : 1);
        put_be32(o + 480, 0xFFFFFF);                                    /* the other primary is white */
        put_be32(o + 484, 4);                                           /* normal quality */
        pc_copy((char*)o + 1732, media, (int)strlen(media), 64);
    }
    if (back == 2)
        for (long long i = 0, j = (long long)w * h - 1; i < j; ++i, --j)
            for (int c = 0; c < bpp; ++c) { BYTE t = p->rgb[i * bpp + c]; p->rgb[i * bpp + c] = p->rgb[j * bpp + c]; p->rgb[j * bpp + c] = t; }
    for (int y = 0; y < h && !b->bad; )
    {
        const BYTE* s = p->rgb + (long long)(back == 1 ? h - 1 - y : y) * line;
        int n = 1;
        while (n < 256 && y + n < h && !memcmp(s, p->rgb + (long long)(back == 1 ? h - 1 - y - n : y + n) * line, (QWORD)line)) ++n;
        buf_be(b, (DWORD)(n - 1), 1);
        raster_line(b, s, w, bpp);
        y += n;
    }
}

/* ------------------------------------------------------------------ IPP */
typedef struct {
    void* ctx;
    int  (*open)(void* ctx, const char* host, int port);                /* 0: failed */
    int  (*send)(void* ctx, const void* data, int len);                 /* 0: failed */
    int  (*recv)(void* ctx, void* data, int cap, DWORD ms);             /* bytes, 0 nothing in time, -1 closed */
    void (*close)(void* ctx);
} PIO;

typedef struct {
    char  host[80], path[100], name[100];
    int   port, version;                                                /* 0x200 or 0x101 */
    int   known;                                                        /* it has answered */
    int   pwg, urf, pdf, jpeg;
    int   color, pwgGray, pwgColor, urfColor, pwgDpi, urfDpi, duplex, pwgBack, urfBack, copies;
    WORD  papers;                                                       /* bits of g_paper */
    int   paper, margin;                                                /* the paper that is loaded, hundredths of a millimetre */
    int   state, refuses;
    char  reasons[160];
} PRINTER;

typedef struct { int status, jobId, jobState; char message[160]; char reasons[120]; } IPP_RESULT;

static void ipp_attr(BUF* b, int tag, const char* name, const void* v, int len)
{
    buf_be(b, (DWORD)tag, 1);
    buf_be(b, (DWORD)strlen(name), 2); buf_text(b, name);
    buf_be(b, (DWORD)len, 2); buf_add(b, v, len);
}
static void ipp_str(BUF* b, int tag, const char* name, const char* v) { ipp_attr(b, tag, name, v, (int)strlen(v)); }
static void ipp_int(BUF* b, int tag, const char* name, DWORD v) { BYTE t[4]; put_be32(t, v); ipp_attr(b, tag, name, t, 4); }

static void ipp_begin(BUF* b, const PRINTER* p, int operation)
{
    char uri[240];
    buf_be(b, (DWORD)(p->version ? p->version : 0x200), 2);
    buf_be(b, (DWORD)operation, 2);
    buf_be(b, 1, 4);
    buf_be(b, 1, 1);
    ipp_str(b, 0x47, "attributes-charset", "utf-8");
    ipp_str(b, 0x48, "attributes-natural-language", "ko");
    snprintf(uri, sizeof(uri), "ipp://%s:%d%s", p->host, p->port, p->path);
    ipp_str(b, 0x45, "printer-uri", uri);
}

typedef struct { const BYTE* p; int n, at, group; const char* name; int nameLen; int tag; const BYTE* v; int len; } IPP_READ;

/* The next value. Further values of an attribute have its name again. */
static int ipp_next(IPP_READ* r)
{
    while (r->at < r->n)
    {
        int tag = r->p[r->at++];
        if (tag == 3) return 0;
        if (tag < 0x10) { r->group = tag; r->nameLen = 0; continue; }
        if (r->at + 2 > r->n) return 0;
        int n = r->p[r->at] << 8 | r->p[r->at + 1];
        if (n) { r->name = (const char*)r->p + r->at + 2; r->nameLen = n; }
        r->at += 2 + n;
        if (r->at + 2 > r->n) return 0;
        r->len = r->p[r->at] << 8 | r->p[r->at + 1];
        r->v = r->p + r->at + 2;
        r->at += 2 + r->len;
        if (r->at > r->n) return 0;
        r->tag = tag;
        return 1;
    }
    return 0;
}
static int ipp_is(const IPP_READ* r, const char* name) { return r->nameLen == (int)strlen(name) && !memcmp(r->name, name, (QWORD)r->nameLen); }
static int ipp_value(const IPP_READ* r) { return r->len >= 4 ? (int)((DWORD)r->v[0] << 24 | (DWORD)r->v[1] << 16 | (DWORD)r->v[2] << 8 | r->v[3]) : r->len == 1 ? r->v[0] : 0; }

/* Reads an answer of HTTP. Its status, 0: none. The body is in out. */
static int http_answer(const PIO* io, BUF* out, DWORD ms)
{
    BUF b = {0, 0, 0, 0};
    int head = 0, status = 0, length = -1, chunked = 0, closed = 0;
    out->n = 0;
    while (1)
    {
        for (int i = head ? 0 : 3; !head && i < b.n; ++i)
            if (b.p[i] == '\n' && ((b.p[i - 1] == '\r' && b.p[i - 2] == '\n') || b.p[i - 1] == '\n'))
            {
                head = i + 1;
                b.p[i] = 0;
                char* h = (char*)b.p;
                while (*h && *h != ' ') ++h;
                status = pc_num(h + (*h == ' '));
                length = -1; chunked = 0;
                for (char* l = h; *l; ++l)
                    if (*l == '\n')
                    {
                        char low[64];
                        int k = 0;
                        for (; k < 63 && l[k + 1] && l[k + 1] != '\n'; ++k) low[k] = l[k + 1] >= 'A' && l[k + 1] <= 'Z' ? (char)(l[k + 1] + 32) : l[k + 1];
                        low[k] = 0;
                        if (pc_begins(low, "content-length:")) { const char* v = low + 15; while (*v == ' ') ++v; length = pc_num(v); }
                        if (pc_begins(low, "transfer-encoding:")) for (k = 18; low[k]; ++k) if (pc_begins(low + k, "chunked")) chunked = 1;
                    }
                if (status == 100)                                      /* "go on": the answer comes after it */
                {
                    memmove(b.p, b.p + head, (QWORD)(b.n - head));
                    b.n -= head;
                    head = 0; i = 2;
                }
            }
        if (head && chunked)
        {
            int at = head, done = 0;
            out->n = 0;
            while (1)
            {
                int size = 0, i = at;
                for (; i < b.n && b.p[i] != '\n'; ++i)
                {
                    BYTE c = b.p[i];
                    int v = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
                    if (v < 0) { while (i < b.n && b.p[i] != '\n') ++i; break; }
                    if (size < 0x1000000) size = size * 16 + v;
                }
                if (i >= b.n) break;
                if (size == 0) { done = 1; break; }
                if (i + 1 + size + 2 > b.n) break;
                buf_add(out, b.p + i + 1, size);
                at = i + 1 + size + 2;
            }
            if (done) break;
        }
        else if (head && ((length >= 0 && b.n >= head + length) || (closed && length < 0)))
        {
            buf_add(out, b.p + head, length >= 0 ? length : b.n - head);
            break;
        }
        if (closed || b.bad || b.n > 4 * 1024 * 1024) { status = 0; break; }
        int old = b.n;
        BYTE* p = buf_room(&b, 4096);
        int k = p ? io->recv(io->ctx, p, 4096, ms) : -1;
        b.n = old + (k > 0 ? k : 0);
        if (k == 0) { status = 0; break; }
        if (k < 0) closed = 1;
    }
    buf_free(&b);
    return status;
}

typedef int (*PRODUCER)(void* ctx, int step, BUF* out);                 /* the next part of the document: 1 more, 0 end, -1 stop */

/* One request with its answer. 0: it did not work, why is in r->message */
static int ipp_call(const PIO* io, PRINTER* p, BUF* request, PRODUCER more, void* ctx, BUF* answer, IPP_RESULT* r)
{
    char head[400];
    int ok = 1, stopped = 0;
    memset(r, 0, sizeof(*r));
    answer->n = 0;
    if (request->bad) { snprintf(r->message, sizeof(r->message), "메모리가 부족합니다."); return 0; }
    if (!io->open(io->ctx, p->host, p->port)) { snprintf(r->message, sizeof(r->message), "프린터에 연결할 수 없습니다. 전원과 주소를 확인하세요."); return 0; }
    int n = snprintf(head, sizeof(head), "POST %s HTTP/1.1\r\nHost: %s:%d\r\nContent-Type: application/ipp\r\nUser-Agent: JGOS\r\nConnection: close\r\n",
                     p->path, p->host, p->port);
    if (more) n += snprintf(head + n, sizeof(head) - (QWORD)n, "Transfer-Encoding: chunked\r\n\r\n%x\r\n", (DWORD)request->n);
    else n += snprintf(head + n, sizeof(head) - (QWORD)n, "Content-Length: %d\r\n\r\n", request->n);
    ok = io->send(io->ctx, head, n) && io->send(io->ctx, request->p, request->n) && (!more || io->send(io->ctx, "\r\n", 2));
    BUF b = {0, 0, 0, 0};
    for (int step = 0; ok && more; ++step)
    {
        b.n = 0;
        int go = more(ctx, step, &b);
        if (b.bad || go < 0) { stopped = b.bad ? 2 : 1; break; }
        for (int at = 0; ok && at < b.n; )
        {
            int part = b.n - at > 65536 ? 65536 : b.n - at;
            n = snprintf(head, sizeof(head), "%x\r\n", (DWORD)part);
            ok = io->send(io->ctx, head, n) && io->send(io->ctx, b.p + at, part) && io->send(io->ctx, "\r\n", 2);
            at += part;
        }
        if (!go) { ok = ok && io->send(io->ctx, "0\r\n\r\n", 5); break; }
    }
    buf_free(&b);
    int status = stopped ? 0 : http_answer(io, answer, 60000);          /* even after a failed send: the printer may say why */
    io->close(io->ctx);
    if (stopped) { snprintf(r->message, sizeof(r->message), stopped == 2 ? "메모리가 부족합니다." : "멈췄습니다."); return 0; }
    if (status != 200 || answer->n < 8)
    {
        if (status == 401 || status == 403) snprintf(r->message, sizeof(r->message), "프린터가 로그인을 요구합니다. 지원하지 않습니다.");
        else if (status == 426) snprintf(r->message, sizeof(r->message), "프린터가 암호화된 연결만 받습니다. 지원하지 않습니다.");
        else if (status) snprintf(r->message, sizeof(r->message), "프린터가 요청을 받지 않았습니다 (HTTP %d).", status);
        else snprintf(r->message, sizeof(r->message), "프린터와 연결이 끊어졌습니다.");
        r->status = -status;
        return 0;
    }
    r->status = answer->p[2] << 8 | answer->p[3];
    IPP_READ a = {answer->p, answer->n, 8};
    while (ipp_next(&a))
    {
        if (ipp_is(&a, "job-id") && !r->jobId) r->jobId = ipp_value(&a);
        else if (ipp_is(&a, "job-state")) r->jobState = ipp_value(&a);
        else if (ipp_is(&a, "job-state-reasons") && strlen(r->reasons) + (QWORD)a.len + 2 < sizeof(r->reasons))
        {
            int k = (int)strlen(r->reasons);
            if (k) r->reasons[k++] = ' ';
            pc_copy(r->reasons + k, (const char*)a.v, a.len, (int)sizeof(r->reasons) - k);
        }
    }
    if (r->status >= 0x400)
    {
        const char* t = r->status == 0x409 || r->status == 0x40A ? "프린터가 이 파일 형식을 받지 않습니다." : r->status == 0x50B || r->status == 0x507 ? "프린터가 바쁩니다. 잠시 뒤에 다시 하세요."
                      : r->status == 0x506 ? "프린터가 지금 인쇄를 받지 않습니다." : r->status == 0x403 || r->status == 0x401 || r->status == 0x402 ? "프린터가 이 컴퓨터를 허용하지 않습니다."
                      : r->status == 0x406 ? "프린터가 이 주소를 모릅니다." : 0;
        if (t) snprintf(r->message, sizeof(r->message), "%s", t);
        else snprintf(r->message, sizeof(r->message), "프린터가 거절했습니다 (IPP %x).", (DWORD)r->status);
        return 0;
    }
    return 1;
}

static int near_dpi(int have, int now)                                  /* 300 is best, else the next higher one */
{
    if (!now || have == 300) return have;
    if (now == 300) return now;
    if (have > 300) return now > 300 && now < have ? now : have;
    return now > 300 || now > have ? now : have;
}

static void printer_read(PRINTER* p, const BUF* answer)
{
    IPP_READ a = {answer->p, answer->n, 8};
    int ready = 0, def = -1, rasterDpi = 0, seenRefuse = 0;
    p->pwg = p->urf = p->pdf = p->jpeg = p->color = p->pwgGray = p->pwgColor = p->urfColor = p->pwgDpi = p->urfDpi = p->duplex = 0;
    p->pwgBack = p->urfBack = p->refuses = p->state = 0;
    p->copies = 1; p->papers = 0; p->margin = 0; p->reasons[0] = 0; p->paper = -1;
    while (ipp_next(&a))
    {
        char v[120];
        pc_copy(v, (const char*)a.v, a.len, sizeof(v));
        if (ipp_is(&a, "document-format-supported"))
        {
            p->pwg |= pc_same(v, "image/pwg-raster"); p->urf |= pc_same(v, "image/urf");
            p->pdf |= pc_same(v, "application/pdf"); p->jpeg |= pc_same(v, "image/jpeg");
        }
        else if (ipp_is(&a, "printer-make-and-model") || (ipp_is(&a, "printer-info") && !p->name[0])) pc_copy(p->name, v, (int)strlen(v), sizeof(p->name));
        else if (ipp_is(&a, "color-supported")) p->color = ipp_value(&a) != 0;
        else if (ipp_is(&a, "pwg-raster-document-type-supported")) { p->pwgGray |= pc_same(v, "sgray_8"); p->pwgColor |= pc_same(v, "srgb_8"); }
        else if (ipp_is(&a, "pwg-raster-document-resolution-supported") && a.len == 9)
        {
            int x = ipp_value(&a), unit = a.v[8];
            if (unit == 4) x = (x * 254 + 50) / 100;
            p->pwgDpi = near_dpi(x, p->pwgDpi);
        }
        else if (ipp_is(&a, "printer-resolution-supported") && a.len == 9) rasterDpi = near_dpi(a.v[8] == 4 ? (ipp_value(&a) * 254 + 50) / 100 : ipp_value(&a), rasterDpi);
        else if (ipp_is(&a, "pwg-raster-document-sheet-back")) p->pwgBack = pc_same(v, "flipped") ? 1 : pc_same(v, "rotated") ? 2 : 0;
        else if (ipp_is(&a, "urf-supported"))
        {
            if (pc_begins(v, "SRGB24")) p->urfColor = 1;
            if (pc_same(v, "DM2")) p->urfBack = 1;
            if (pc_same(v, "DM3")) p->urfBack = 2;
            if (pc_begins(v, "RS"))
                for (const char* s = v + 2; *s; ) { p->urfDpi = near_dpi(pc_num(s), p->urfDpi); while (*s >= '0' && *s <= '9') ++s; if (*s) ++s; }
        }
        else if (ipp_is(&a, "sides-supported")) p->duplex |= pc_same(v, "two-sided-long-edge");
        else if (ipp_is(&a, "copies-supported") && a.len == 8) p->copies = ipp_value(&(IPP_READ){.v = a.v + 4, .len = 4});
        else if (ipp_is(&a, "media-supported") || ipp_is(&a, "media-ready") || ipp_is(&a, "media-default"))
        {
            for (int i = 0; i < PC_COUNT(g_paper); ++i)
                if (pc_same(v, g_paper[i].ipp))
                {
                    p->papers |= (WORD)(1 << i);
                    if (ipp_is(&a, "media-ready") && !ready) { ready = 1; p->paper = i; }
                    if (ipp_is(&a, "media-default")) def = i;
                }
        }
        else if ((ipp_is(&a, "media-left-margin-supported") || ipp_is(&a, "media-top-margin-supported") || ipp_is(&a, "media-bottom-margin-supported"))
                 && ipp_value(&a) > p->margin && ipp_value(&a) < 2500) p->margin = ipp_value(&a);
        else if (ipp_is(&a, "printer-state")) p->state = ipp_value(&a);
        else if (ipp_is(&a, "printer-is-accepting-jobs") && !seenRefuse) { seenRefuse = 1; p->refuses = !ipp_value(&a); }
        else if (ipp_is(&a, "printer-state-reasons") && !pc_same(v, "none") && strlen(p->reasons) + strlen(v) + 2 < sizeof(p->reasons))
        {
            int k = (int)strlen(p->reasons);
            if (k) p->reasons[k++] = ' ';
            pc_copy(p->reasons + k, v, (int)strlen(v), (int)sizeof(p->reasons) - k);
        }
    }
    if (!p->pwgDpi) p->pwgDpi = rasterDpi ? rasterDpi : 300;
    if (!p->urfDpi) p->urfDpi = rasterDpi ? rasterDpi : 300;
    if (p->paper < 0) p->paper = def >= 0 ? def : 0;
    if (!p->papers) p->papers = 3;
    if (!p->margin) p->margin = 423;
    p->known = 1;
}

/* Asks the printer what it can do. An address without a path: the usual ones are tried. */
static int printer_ask(const PIO* io, PRINTER* p, IPP_RESULT* r)
{
    static const char* const path[] = {"/ipp/print", "/ipp", "/", "/ipp/printer", "/ipp/lp", "/printers/lp"};
    static const char* const want[] = {"document-format-supported", "printer-make-and-model", "printer-info", "color-supported", "pwg-raster-document-type-supported",
        "pwg-raster-document-resolution-supported", "pwg-raster-document-sheet-back", "printer-resolution-supported", "urf-supported", "sides-supported",
        "copies-supported", "media-supported", "media-ready", "media-default", "media-left-margin-supported", "media-top-margin-supported",
        "media-bottom-margin-supported", "printer-state", "printer-is-accepting-jobs", "printer-state-reasons"};
    BUF q = {0, 0, 0, 0}, a = {0, 0, 0, 0};
    int fixed = p->path[0] != 0, ok = 0;
    for (int i = 0; i < (fixed ? 1 : PC_COUNT(path)) && !ok; ++i)
    {
        if (!fixed) pc_copy(p->path, path[i], (int)strlen(path[i]), sizeof(p->path));
        for (int old = 0; old < 2 && !ok; ++old)
        {
            if (old) p->version = 0x101;
            q.n = 0;
            ipp_begin(&q, p, 0x000B);
            for (int k = 0; k < PC_COUNT(want); ++k) ipp_str(&q, 0x44, k ? "" : "requested-attributes", want[k]);
            buf_be(&q, 3, 1);
            ok = ipp_call(io, p, &q, 0, 0, &a, r);
            if (!ok && r->status != 0x503 && r->status != 0x400) break;
        }
        if (!ok && !r->status) break;                                   /* nobody there: no use to try other paths */
    }
    if (ok) printer_read(p, &a);
    else if (!fixed) p->path[0] = 0;
    buf_free(&q); buf_free(&a);
    return ok;
}

/* ------------------------------------------------------------------ a job */
typedef struct {
    DOC* d; RASTER r; int copies, from, to, repeat; volatile int *stop, *page, *total;
} JOB;

static int job_part(void* ctx, int step, BUF* out)
{
    JOB* j = (JOB*)ctx;
    int pages = j->to - j->from + 1, blank = j->r.duplex && (pages & 1) && j->repeat > 1, total = (pages + blank) * j->repeat, at = step % (pages + blank);
    if (*j->stop) return -1;
    if (j->d->kind == DOC_PDF) { buf_add(out, j->d->raw, j->d->rawLen); return 0; }
    PAGE p;
    if (!step) { j->r.pages = total; raster_start(out, &j->r); }
    *j->page = step + 1;
    *j->total = total;
    if (!doc_render(j->d, at < pages ? j->from + at : -1, (float)j->r.dpi, &p)) { out->bad = 1; return -1; }    /* -1: every copy starts on a new sheet */
    raster_page(out, &j->r, &p, at, g_paper[j->d->paper].ipp);
    free(p.rgb);
    return step + 1 < total;
}

/* Sends the document. 1: the printer has it, the number of the job is in r */
static int job_send(const PIO* io, PRINTER* p, JOB* j, IPP_RESULT* r)
{
    BUF q = {0, 0, 0, 0}, a = {0, 0, 0, 0};
    const char* format = "application/pdf";
    if (j->d->kind != DOC_PDF)
    {
        j->r.urf = !p->pwg;
        format = p->pwg ? "image/pwg-raster" : "image/urf";
        if (!p->pwg && !p->urf) { memset(r, 0, sizeof(*r)); snprintf(r->message, sizeof(r->message), "드라이버 없이 인쇄하는 방식(IPP Everywhere, AirPrint)을 지원하지 않는 프린터입니다."); return 0; }
        j->r.dpi = p->pwg ? p->pwgDpi : p->urfDpi;
        if (!(p->pwg ? p->pwgColor : p->urfColor)) j->r.color = 0;
        else if (p->pwg && !p->pwgGray) j->r.color = 1;
        j->r.back = p->pwg ? p->pwgBack : p->urfBack;
    }
    else if (!p->pdf) { memset(r, 0, sizeof(*r)); snprintf(r->message, sizeof(r->message), "이 프린터는 PDF를 직접 인쇄하지 못합니다."); return 0; }
    if (!p->duplex) j->r.duplex = 0;
    j->repeat = p->copies < j->copies && j->d->kind != DOC_PDF ? j->copies : 1;
    ipp_begin(&q, p, 0x0002);
    ipp_str(&q, 0x42, "requesting-user-name", "JG OS");
    ipp_str(&q, 0x42, "job-name", j->d->title);
    ipp_str(&q, 0x49, "document-format", format);
    buf_be(&q, 2, 1);
    if (j->copies > 1 && j->repeat == 1) ipp_int(&q, 0x21, "copies", (DWORD)j->copies);
    ipp_str(&q, 0x44, "media", g_paper[j->d->paper].ipp);
    ipp_str(&q, 0x44, "sides", j->r.duplex ? "two-sided-long-edge" : "one-sided");
    ipp_str(&q, 0x44, "print-color-mode", j->r.color ? "color" : "monochrome");
    ipp_int(&q, 0x23, "print-quality", 4);
    if (j->d->kind == DOC_PDF && (j->from > 0 || j->to > 0))
    {
        BYTE range[8];
        put_be32(range, (DWORD)(j->from + 1)); put_be32(range + 4, (DWORD)(j->to + 1));
        ipp_attr(&q, 0x33, "page-ranges", range, 8);
    }
    buf_be(&q, 3, 1);
    int ok = ipp_call(io, p, &q, job_part, j, &a, r);
    buf_free(&q); buf_free(&a);
    return ok;
}

/* operation: 9 how the job is, 8 cancel it */
static int job_ask(const PIO* io, PRINTER* p, int job, int operation, IPP_RESULT* r)
{
    BUF q = {0, 0, 0, 0}, a = {0, 0, 0, 0};
    ipp_begin(&q, p, operation);
    ipp_int(&q, 0x21, "job-id", (DWORD)job);
    ipp_str(&q, 0x42, "requesting-user-name", "JG OS");
    if (operation == 9) { ipp_str(&q, 0x44, "requested-attributes", "job-state"); ipp_str(&q, 0x44, "", "job-state-reasons"); }
    buf_be(&q, 3, 1);
    int ok = ipp_call(io, p, &q, 0, 0, &a, r);
    buf_free(&q); buf_free(&a);
    return ok;
}

/* What the printer complains about, in words. 0: nothing that matters */
static const char* reason_text(const char* s)
{
    static const char* const word[][2] = {{"media-jam", "용지가 걸렸습니다"}, {"media-empty", "용지가 없습니다"}, {"media-needed", "용지를 넣으세요"}, {"door-open", "덮개가 열려 있습니다"},
        {"cover-open", "덮개가 열려 있습니다"}, {"input-tray-missing", "용지함이 빠져 있습니다"}, {"toner-empty", "토너가 없습니다"}, {"marker-supply-empty", "잉크나 토너가 없습니다"},
        {"output-area-full", "나온 종이를 치우세요"}, {"marker-waste-full", "폐토너통이 가득 찼습니다"}, {"offline", "프린터가 꺼져 있거나 연결되지 않았습니다"}, {"paused", "프린터가 멈춰 있습니다"},
        {"toner-low", "토너가 얼마 남지 않았습니다"}, {"marker-supply-low", "잉크나 토너가 얼마 남지 않았습니다"}, {"media-low", "용지가 얼마 남지 않았습니다"}};
    for (int i = 0; i < PC_COUNT(word); ++i)
        for (const char* p = s; *p; ++p) if (pc_begins(p, word[i][0])) return word[i][1];
    return 0;
}

/* ------------------------------------------------------------------ finding printers (mDNS) */
typedef struct { char id[128], host[128], path[100], model[100]; DWORD ip; int port, answered; } FOUND;
typedef struct { FOUND f[24]; int n; struct { char name[128]; DWORD ip; } a[24]; int as; } FINDER;

static int dns_put_name(BYTE* o, const char* s)                         /* "a.b", a \. inside a label is a dot */
{
    int n = 0, len = n++;
    o[len] = 0;
    for (; *s; ++s)
    {
        if (*s == '.') { len = n++; o[len] = 0; continue; }
        if (*s == '\\' && s[1]) ++s;
        o[n++] = (BYTE)*s;
        ++o[len];
    }
    if (o[len]) o[n++] = 0;
    return n;
}

static int dns_name(const BYTE* p, int n, int at, char* out, int cap)   /* the place after the name, -1: broken */
{
    int o = 0, end = -1, jumps = 0;
    while (1)
    {
        if (at >= n) return -1;
        int l = p[at++];
        if (!l) break;
        if (l >= 0xC0)
        {
            if (at >= n || ++jumps > 20) return -1;
            if (end < 0) end = at + 1;
            at = (l & 63) << 8 | p[at];
            continue;
        }
        if (l > 63 || at + l > n) return -1;
        if (o && o < cap - 1) out[o++] = '.';
        for (int i = 0; i < l; ++i)
        {
            char c = (char)p[at + i];
            if ((c == '.' || c == '\\') && o < cap - 2) out[o++] = '\\';
            if (o < cap - 1) out[o++] = c;
        }
        at += l;
    }
    out[o] = 0;
    return end < 0 ? at : end;
}

static int name_same(const char* a, const char* b)
{
    for (; *a && *b; ++a, ++b) if (*a != *b && !((*a ^ *b) == 32 && (*a | 32) >= 'a' && (*a | 32) <= 'z')) return 0;
    return *a == *b;
}

/* A question. type 12: which printers are there, 33 and 16: where is this one */
static int mdns_question(BYTE* o, const char* name)
{
    int n = 12, all = !name;
    memset(o, 0, 12);
    o[5] = (BYTE)(all ? 1 : 2);
    for (int i = 0; i < o[5]; ++i)
    {
        n += dns_put_name(o + n, all ? "_ipp._tcp.local" : name);
        o[n++] = 0; o[n++] = (BYTE)(all ? 12 : i ? 16 : 33);
        o[n++] = 0x80; o[n++] = 1;                                      /* the answer may come to us alone */
    }
    return n;
}

static FOUND* finder_get(FINDER* f, const char* id)
{
    for (int i = 0; i < f->n; ++i) if (name_same(f->f[i].id, id)) return &f->f[i];
    if (f->n >= PC_COUNT(f->f)) return 0;
    memset(&f->f[f->n], 0, sizeof(FOUND));
    pc_copy(f->f[f->n].id, id, (int)strlen(id), sizeof(f->f[0].id));
    return &f->f[f->n++];
}

static void mdns_answer(FINDER* f, const BYTE* p, int n, DWORD from)
{
    if (n < 12 || !(p[2] & 0x80)) return;
    int at = 12, questions = p[4] << 8 | p[5], records = (p[6] << 8 | p[7]) + (p[8] << 8 | p[9]) + (p[10] << 8 | p[11]);
    char name[128], to[128];
    while (questions-- > 0) { at = dns_name(p, n, at, name, sizeof(name)); if (at < 0 || (at += 4) > n) return; }
    while (records-- > 0)
    {
        at = dns_name(p, n, at, name, sizeof(name));
        if (at < 0 || at + 10 > n) return;
        int type = p[at] << 8 | p[at + 1], len = p[at + 8] << 8 | p[at + 9], d = at + 10;
        at = d + len;
        if (at > n) return;
        int k = (int)strlen(name), ours = k > 16 && name_same(name + k - 16, "._ipp._tcp.local");
        if (type == 12 && name_same(name, "_ipp._tcp.local")) { if (dns_name(p, n, d, to, sizeof(to)) > 0) { FOUND* x = finder_get(f, to); if (x && !x->ip) x->ip = from; } }
        else if (type == 33 && ours && len > 6)
        {
            FOUND* x = finder_get(f, name);
            if (x && dns_name(p, n, d + 6, x->host, sizeof(x->host)) > 0) { x->port = p[d + 4] << 8 | p[d + 5]; if (!x->ip) x->ip = from; }
        }
        else if (type == 16 && ours)
        {
            FOUND* x = finder_get(f, name);
            for (int i = d; x && i < d + len; i += p[i] + 1)
            {
                int l = p[i];
                const char* s = (const char*)p + i + 1;
                if (i + 1 + l > d + len) break;
                x->answered = 1;
                if (l > 3 && !memcmp(s, "rp=", 3)) { x->path[0] = '/'; pc_copy(x->path + 1, s + 3, l - 3, sizeof(x->path) - 1); }
                if (l > 3 && !memcmp(s, "ty=", 3)) pc_copy(x->model, s + 3, l - 3, sizeof(x->model));
            }
        }
        else if (type == 1 && len == 4 && f->as < PC_COUNT(f->a)) { pc_copy(f->a[f->as].name, name, (int)strlen(name), 128); memcpy(&f->a[f->as++].ip, p + d, 4); }
    }
    for (int i = 0; i < f->n; ++i) for (int k = 0; k < f->as; ++k) if (f->f[i].host[0] && name_same(f->f[i].host, f->a[k].name)) f->f[i].ip = f->a[k].ip;
}

#endif
