/*
 * paint_core.h - the picture of the paint program: drawing into it, taking back, and writing PNG and BMP.
 * Needs malloc, free, memcpy, memset, calloc and the types of jgapp.h.
 */
#ifndef PAINT_CORE_H
#define PAINT_CORE_H
#include <stddef.h>
#include <stdint.h>
#include "z_deflate.h"

#define PIC_MAX   4096
#define UNDO_MAX  60
#define UNDO_MEM  (192ULL << 20)

typedef struct { int x, y, w, h; } BOX;
typedef struct { BOX at; int oldW, oldH, newW, newH; DWORD *before, *after; } STEP;    /* pixels of the box before and after */

static DWORD *p_px, *p_old;                             /* 0x00RRGGBB; p_old is the picture before the step being drawn */
static int    p_w, p_h;
static BOX    p_dirty;                                  /* what this step changed; w = 0 for nothing */
static STEP   p_step[UNDO_MAX];
static int    p_steps, p_at;                            /* steps kept; steps done of them */
static QWORD  p_mem;

static int p_min(int a, int b) { return a < b ? a : b; }
static int p_max(int a, int b) { return a > b ? a : b; }

static void p_touch(int x, int y, int w, int h)
{
    int x2 = p_min(x + w, p_w), y2 = p_min(y + h, p_h);
    x = p_max(x, 0); y = p_max(y, 0);
    if (x >= x2 || y >= y2) return;
    if (p_dirty.w)
    {
        x2 = p_max(x2, p_dirty.x + p_dirty.w); y2 = p_max(y2, p_dirty.y + p_dirty.h);
        x = p_min(x, p_dirty.x); y = p_min(y, p_dirty.y);
    }
    p_dirty.x = x; p_dirty.y = y; p_dirty.w = x2 - x; p_dirty.h = y2 - y;
}

static void p_span(int x1, int x2, int y, DWORD c)      /* x1..x2, both drawn */
{
    if (y < 0 || y >= p_h) return;
    x1 = p_max(x1, 0); x2 = p_min(x2, p_w - 1);
    for (DWORD* p = p_px + (QWORD)y * (QWORD)p_w; x1 <= x2; ++x1) p[x1] = c;
}

static void p_fill(int x, int y, int w, int h, DWORD c)
{
    p_touch(x, y, w, h);
    for (int i = p_max(y, 0); i < y + h && i < p_h; ++i) p_span(x, x + w - 1, i, c);
}

/* A round brush */
static void p_dot(int x, int y, int size, DWORD c)
{
    int r = size - 1, x0 = x - size / 2, y0 = y - size / 2;      /* in half pixels around the middle */
    p_touch(x0, y0, size, size);
    for (int i = 0; i < size; ++i)
    {
        int dy = 2 * i - r, k = 0;
        while (k < size / 2 && (2 * k - r) * (2 * k - r) + dy * dy > r * r + r) ++k;
        p_span(x0 + k, x0 + size - 1 - k, y0 + i, c);
    }
}

static void p_line(int x1, int y1, int x2, int y2, int size, DWORD c)
{
    int dx = x2 > x1 ? x2 - x1 : x1 - x2, dy = y2 > y1 ? y2 - y1 : y1 - y2, sx = x2 > x1 ? 1 : -1, sy = y2 > y1 ? 1 : -1, e = dx - dy;
    for (;;)
    {
        p_dot(x1, y1, size, c);
        if (x1 == x2 && y1 == y2) return;
        int d = 2 * e;
        if (d > -dy) { e -= dy; x1 += sx; }
        if (d < dx) { e += dx; y1 += sy; }
    }
}

static void p_order(int* a, int* b) { if (*a > *b) { int t = *a; *a = *b; *b = t; } }

static void p_rect(int x1, int y1, int x2, int y2, int size, int solid, DWORD c)
{
    p_order(&x1, &x2); p_order(&y1, &y2);
    int w = x2 - x1 + 1, h = y2 - y1 + 1;
    if (solid || size * 2 >= w || size * 2 >= h) { p_fill(x1, y1, w, h, c); return; }
    p_fill(x1, y1, w, size, c); p_fill(x1, y2 - size + 1, w, size, c);
    p_fill(x1, y1 + size, size, h - 2 * size, c); p_fill(x2 - size + 1, y1 + size, size, h - 2 * size, c);
}

/* First column of row y inside an ellipse of w x h pixels, or w when the row has none */
static int p_edge(int w, int h, int y, int from)
{
    long long dy = 2LL * y + 1 - h, left = (long long)w * w * ((long long)h * h - dy * dy);
    int k = from;
    while (k > 0 && (2LL * k - 1 - w) * (2LL * k - 1 - w) * h * h <= left) --k;
    while (k < (w + 1) / 2 && (2LL * k + 1 - w) * (2LL * k + 1 - w) * h * h > left) ++k;
    return k < (w + 1) / 2 ? k : w;
}

static void p_ellipse(int x1, int y1, int x2, int y2, int size, int solid, DWORD c)
{
    p_order(&x1, &x2); p_order(&y1, &y2);
    int w = x2 - x1 + 1, h = y2 - y1 + 1, iw = w - 2 * size, ih = h - 2 * size, a = w / 2, b = iw > 0 ? iw / 2 : 0;
    if (iw <= 0 || ih <= 0) solid = 1;
    p_touch(x1, y1, w, h);
    for (int y = 0; y < h; ++y)
    {
        int k = p_edge(w, h, y, a > w / 2 ? w / 2 : a), n = !solid && y >= size && y < size + ih ? p_edge(iw, ih, y - size, b > iw / 2 ? iw / 2 : b) : iw;
        a = k;
        if (k >= w) continue;
        if (solid || n >= iw) { p_span(x1 + k, x2 - k, y1 + y, c); continue; }
        b = n;
        p_span(x1 + k, x1 + size + n - 1, y1 + y, c);
        p_span(x2 - size - n + 1, x2 - k, y1 + y, c);
    }
}

/* Fills the area of one colour around x, y. 0: not enough memory, and nothing was drawn that is not in p_dirty */
static int p_flood(int x, int y, DWORD c)
{
    if (x < 0 || y < 0 || x >= p_w || y >= p_h) return 1;
    DWORD from = p_px[(QWORD)y * (QWORD)p_w + (QWORD)x];
    int cap = 1024, n = 0;
    if (from == c) return 1;
    int* st = (int*)malloc((QWORD)cap * 8);
    if (!st) return 0;
    st[0] = x; st[1] = y; n = 1;
    while (n)
    {
        --n;
        int px = st[2 * n], py = st[2 * n + 1], l = px, r = px;
        DWORD* row = p_px + (QWORD)py * (QWORD)p_w;
        if (row[px] != from) continue;
        while (l > 0 && row[l - 1] == from) --l;
        while (r < p_w - 1 && row[r + 1] == from) ++r;
        for (int i = l; i <= r; ++i) row[i] = c;
        p_touch(l, py, r - l + 1, 1);
        for (int d = -1; d <= 1; d += 2)
        {
            if (py + d < 0 || py + d >= p_h) continue;
            const DWORD* q = p_px + (QWORD)(py + d) * (QWORD)p_w;
            for (int i = l; i <= r; ++i)
            {
                if (q[i] != from || (i > l && q[i - 1] == from)) continue;     /* one for each run */
                if (n == cap)
                {
                    int* m = (int*)malloc((QWORD)cap * 16);
                    if (!m) { free(st); return 0; }
                    memcpy(m, st, (QWORD)cap * 8); free(st); st = m; cap *= 2;
                }
                st[2 * n] = i; st[2 * n + 1] = py + d; ++n;
            }
        }
    }
    free(st);
    return 1;
}

/* mask: rows of `stride` pixels, not 0 where the letters are */
static void p_text(int x, int y, const DWORD* mask, int stride, int w, int h, int scale, DWORD c)
{
    p_touch(x, y, w * scale, h * scale);
    for (int r = 0; r < h * scale; ++r)
        for (int i = 0; i < w; ++i) if (mask[r / scale * stride + i] & 0xFFFFFF) p_span(x + i * scale, x + i * scale + scale - 1, y + r, c);
}

/* -------------------------------------------------------------- undo, redo */
static DWORD* p_copy(const DWORD* from, int stride, BOX b)
{
    DWORD* m = (DWORD*)malloc((QWORD)b.w * (QWORD)b.h * 4 + 4);
    for (int i = 0; m && i < b.h; ++i) memcpy(m + (QWORD)i * (QWORD)b.w, from + (QWORD)(b.y + i) * (QWORD)stride + b.x, (QWORD)b.w * 4);
    return m;
}

static void p_paste(const DWORD* m, BOX b) { for (int i = 0; i < b.h; ++i) memcpy(p_px + (QWORD)(b.y + i) * (QWORD)p_w + b.x, m + (QWORD)i * (QWORD)b.w, (QWORD)b.w * 4); }
static QWORD p_size(const STEP* s) { return s->newW ? ((QWORD)s->oldW * (QWORD)s->oldH + (QWORD)s->newW * (QWORD)s->newH) * 4 : (QWORD)s->at.w * (QWORD)s->at.h * 8; }
static void p_drop(STEP* s) { p_mem -= p_size(s); free(s->before); free(s->after); }

static void p_forget(void) { while (p_steps) p_drop(&p_step[--p_steps]); p_at = 0; }

static int p_push(STEP s)
{
    if (!s.before || !s.after) { if (s.before) free(s.before); if (s.after) free(s.after); p_forget(); return 0; }
    while (p_steps > p_at) p_drop(&p_step[--p_steps]);
    p_mem += p_size(&s);
    while (p_steps && (p_steps == UNDO_MAX || p_mem > UNDO_MEM))
    {
        p_drop(&p_step[0]);
        for (int i = 1; i < p_steps; ++i) p_step[i - 1] = p_step[i];
        --p_steps;
    }
    p_step[p_steps++] = s;
    p_at = p_steps;
    return 1;
}

static void p_sync(BOX b) { for (int i = 0; i < b.h; ++i) { QWORD o = (QWORD)(b.y + i) * (QWORD)p_w + b.x; memcpy(p_old + o, p_px + o, (QWORD)b.w * 4); } }

/* Takes back what was drawn since the last p_done, to draw a shape again somewhere else */
static void p_reset(void)
{
    for (int i = 0; i < p_dirty.h; ++i) { QWORD o = (QWORD)(p_dirty.y + i) * (QWORD)p_w + p_dirty.x; memcpy(p_px + o, p_old + o, (QWORD)p_dirty.w * 4); }
    p_dirty.w = p_dirty.h = 0;
}

/* The step is finished. 1 when it can be taken back */
static int p_done(void)
{
    if (!p_dirty.w) return 1;
    STEP s = {p_dirty, 0, 0, 0, 0, p_copy(p_old, p_w, p_dirty), p_copy(p_px, p_w, p_dirty)};
    p_sync(p_dirty);
    p_dirty.w = p_dirty.h = 0;
    return p_push(s);
}

/* A picture of another size takes the place of this one. px comes from malloc and belongs to the picture then. 0: not enough memory */
static int p_replace(DWORD* px, int w, int h, int undo)
{
    BOX b = {0, 0, w, h};
    DWORD* old = p_copy(px, w, b);
    if (!old) return 0;
    if (undo && p_px)
    {
        STEP s = {{0, 0, 0, 0}, p_w, p_h, w, h, p_px, p_copy(px, w, b)};
        p_push(s);
    }
    else { p_forget(); if (p_px) free(p_px); }
    if (p_old) free(p_old);
    p_px = px; p_old = old; p_w = w; p_h = h;
    p_dirty.w = p_dirty.h = 0;
    return 1;
}

static int p_undo(int redo)
{
    if (redo ? p_at >= p_steps : !p_at) return 0;
    STEP* s = &p_step[redo ? p_at : p_at - 1];
    const DWORD* m = redo ? s->after : s->before;
    if (s->newW)
    {
        BOX b = {0, 0, redo ? s->newW : s->oldW, redo ? s->newH : s->oldH};
        DWORD *x = p_copy(m, b.w, b), *y = p_copy(m, b.w, b);
        if (!x || !y) { if (x) free(x); if (y) free(y); return 0; }
        free(p_px); free(p_old);
        p_px = x; p_old = y; p_w = b.w; p_h = b.h;
    }
    else { p_paste(m, s->at); p_sync(s->at); }
    p_at += redo ? 1 : -1;
    return 1;
}

static int p_new(int w, int h, int undo)
{
    DWORD* px = (DWORD*)malloc((QWORD)w * (QWORD)h * 4);
    if (!px) return 0;
    for (QWORD i = 0; i < (QWORD)w * (QWORD)h; ++i) px[i] = 0xFFFFFF;
    if (p_replace(px, w, h, undo)) return 1;
    free(px);
    return 0;
}

static int p_crop(int x1, int y1, int x2, int y2)
{
    p_order(&x1, &x2); p_order(&y1, &y2);
    x1 = p_max(x1, 0); y1 = p_max(y1, 0); x2 = p_min(x2, p_w - 1); y2 = p_min(y2, p_h - 1);
    if (x1 > x2 || y1 > y2) return 1;
    BOX b = {x1, y1, x2 - x1 + 1, y2 - y1 + 1};
    DWORD* m = p_copy(p_px, p_w, b);
    if (!m) return 0;
    if (p_replace(m, b.w, b.h, 1)) return 1;
    free(m);
    return 0;
}

static int p_turn(void)                                 /* a quarter to the right */
{
    DWORD* m = (DWORD*)malloc((QWORD)p_w * (QWORD)p_h * 4);
    if (!m) return 0;
    for (int y = 0; y < p_h; ++y) for (int x = 0; x < p_w; ++x) m[(QWORD)x * (QWORD)p_h + (QWORD)(p_h - 1 - y)] = p_px[(QWORD)y * (QWORD)p_w + (QWORD)x];
    if (p_replace(m, p_h, p_w, 1)) return 1;
    free(m);
    return 0;
}

/* ------------------------------------------------------------------- files */
static void be32(BYTE* p, DWORD v) { p[0] = (BYTE)(v >> 24); p[1] = (BYTE)(v >> 16); p[2] = (BYTE)(v >> 8); p[3] = (BYTE)v; }

static DWORD png_crc(const BYTE* p, QWORD n)
{
    static DWORD t[256];
    DWORD c = ~0U;
    if (!t[1]) for (DWORD i = 0; i < 256; ++i) { DWORD v = i; for (int k = 0; k < 8; ++k) v = v & 1 ? 0xEDB88320U ^ v >> 1 : v >> 1; t[i] = v; }
    while (n--) c = t[(c ^ *p++) & 255] ^ c >> 8;
    return ~c;
}

static BYTE* png_part(BYTE* p, const char* name, DWORD n)       /* the data is at p + 8 already */
{
    be32(p, n); memcpy(p + 4, name, 4); be32(p + 8 + n, png_crc(p + 4, (QWORD)n + 4));
    return p + 12 + n;
}

static BYTE* png_write(const DWORD* px, int w, int h, DWORD* size)
{
    QWORD row = (QWORD)w * 3 + 1, n = row * (QWORD)h, k = 0;
    BYTE *raw = (BYTE*)malloc(n), *out = (BYTE*)malloc(n / 8 * 9 + 200), *p = out;
    if (!raw || !out) { if (raw) free(raw); if (out) free(out); return 0; }
    for (int y = 0; y < h; ++y)                         /* each colour as the difference to the row above, or to the left in the first */
    {
        const DWORD *a = px + (QWORD)y * (QWORD)w, *up = y ? a - w : 0;
        raw[k++] = up ? 2 : 1;
        for (int x = 0; x < w; ++x)
        {
            DWORD v = a[x], o = up ? up[x] : x ? a[x - 1] : 0;
            raw[k++] = (BYTE)((v >> 16) - (o >> 16)); raw[k++] = (BYTE)((v >> 8) - (o >> 8)); raw[k++] = (BYTE)(v - o);
        }
    }
    memcpy(p, "\x89PNG\r\n\x1a\n", 8); p += 8;
    be32(p + 8, (DWORD)w); be32(p + 12, (DWORD)h); memcpy(p + 16, "\x08\x02\0\0\0", 5);
    p = png_part(p, "IHDR", 13);
    p[8] = 0x78; p[9] = 0x01;
    DWORD z = (DWORD)z_deflate(raw, n, p + 10) + 2, a = 1, b = 0;
    for (QWORD i = 0; i < n; ) { for (int c = 0; c < 5000 && i < n; ++c) { a += raw[i++]; b += a; } a %= 65521; b %= 65521; }
    be32(p + 8 + z, b << 16 | a);
    p = png_part(p, "IDAT", z + 4);
    p = png_part(p, "IEND", 0);
    free(raw);
    *size = (DWORD)(p - out);
    return out;
}

static BYTE* bmp_write(const DWORD* px, int w, int h, DWORD* size)
{
    DWORD row = ((DWORD)w * 3 + 3) & ~3U, n = 54 + row * (DWORD)h, head[13] = {0, 0, 54, 40, (DWORD)w, (DWORD)h, 1 | 24 << 16, 0, 0, 2835, 2835, 0, 0};
    BYTE* out = (BYTE*)malloc(n);
    if (!out) return 0;
    head[0] = n; head[7] = 0; head[8] = n - 54;
    memset(out, 0, n);
    out[0] = 'B'; out[1] = 'M';
    memcpy(out + 2, head, 52);
    for (int y = 0; y < h; ++y)
    {
        BYTE* q = out + 54 + (QWORD)(h - 1 - y) * row;
        for (int x = 0; x < w; ++x) { DWORD v = px[(QWORD)y * (QWORD)w + (QWORD)x]; *q++ = (BYTE)v; *q++ = (BYTE)(v >> 8); *q++ = (BYTE)(v >> 16); }
    }
    *size = n;
    return out;
}
#endif
