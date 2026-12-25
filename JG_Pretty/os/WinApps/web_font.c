/* web_font.c - outline fonts for the page engine. See web_font.h */
#include "web_font.h"
#include "img_decode.h"
#include "Brotli/include/brotli/decode.h"

#ifdef WL_HOST_TEST
#define IMP extern
#else
#define IMP __declspec(dllimport)
#endif
IMP void* malloc(unsigned long long n);
IMP void  free(void* p);
IMP void* memcpy(void* d, const void* s, unsigned long long n);
IMP void* memset(void* d, int v, unsigned long long n);

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef short s16;

typedef struct { float x, y; u8 on, end; } FPT;             /* point of an outline; end: last one of its contour */
typedef struct { FPT* p; int n, cap, bad; } OUTLINE;
typedef struct { const u8* p; u32 n; } SPAN;

struct FONT
{
    u8* d; u32 n;
    SPAN glyf, loca, hmtx, cmap, gvar, cff, colr, cpal, kern, gsub, gpos;
    u32 cmapAt; int cmapFmt;
    int nglyph, nhm, locLong, upm, weight, italic;
    int axis, naxis, wmin, wdef, wmax; SPAN avar;           /* weight axis; axis < 0: none */
    float asc, desc, gap, xh;
    SPAN csidx, gsidx, lsidx, fdarr, fdsel; float cffScale;    /* CFF */
    SPAN kernSub[8]; int nkern;
};

/* ------------------------------------------------------------ reading */
static u32 g8(const SPAN* s, u32 o) { return o < s->n ? s->p[o] : 0; }
static u32 g16(const SPAN* s, u32 o) { return o + 2 <= s->n && o + 2 > o ? (u32)s->p[o] << 8 | s->p[o + 1] : 0; }
static int i16(const SPAN* s, u32 o) { return (s16)g16(s, o); }
static u32 g32(const SPAN* s, u32 o) { return g16(s, o) << 16 | g16(s, o + 2); }
static SPAN sub(const SPAN* s, u32 o, u32 n) { SPAN r = {0, 0}; if (o <= s->n) { r.p = s->p + o; r.n = n > s->n - o ? s->n - o : n; } return r; }
static SPAN rest(const SPAN* s, u32 o) { return sub(s, o, 0xFFFFFFFFu); }
static void p16(u8* p, u32 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }
static void p32(u8* p, u32 v) { p16(p, v >> 16); p16(p + 2, v); }
static float fabsf_(float v) { return v < 0 ? -v : v; }
static int ifloor(float v) { int i = (int)v; return (float)i > v ? i - 1 : i; }
#define TAG(a, b, c, d) ((u32)(a) << 24 | (u32)(b) << 16 | (u32)(c) << 8 | (u32)(d))

/* ------------------------------------------------------------ WOFF */
static u8* woff1(const u8* d, u32 n, u32* outLen)
{
    SPAN s = {d, n}; u32 nt = g16(&s, 12), total = 12 + nt * 16;
    if (!nt || nt > 128) return 0;
    for (u32 i = 0; i < nt; ++i) { u32 o = g32(&s, 44 + i * 20 + 12); if (o > 60000000) return 0; total += (o + 3) & ~3u; }
    if (total > 80000000) return 0;
    u8* out = (u8*)malloc(total); u32 at = 12 + nt * 16;
    if (!out) return 0;
    memset(out, 0, total);
    p32(out, g32(&s, 4)); p16(out + 4, nt);
    for (u32 i = 0; i < nt; ++i)
    {
        u32 e = 44 + i * 20, off = g32(&s, e + 4), clen = g32(&s, e + 8), olen = g32(&s, e + 12);
        if (off > n || clen > n - off) { free(out); return 0; }
        p32(out + 12 + i * 16, g32(&s, e)); p32(out + 12 + i * 16 + 8, at); p32(out + 12 + i * 16 + 12, olen);
        if (clen >= olen) memcpy(out + at, d + off, olen);
        else
        {
            img_u8* b = 0; img_u32 bl = 0;
            if (clen < 6 || !img_inflate_raw(d + off + 2, clen - 2, &b, &bl, olen + 16) || !b) { if (b) free(b); free(out); return 0; }
            memcpy(out + at, b, bl < olen ? bl : olen); free(b);
        }
        at += (olen + 3) & ~3u;
    }
    *outLen = total;
    return out;
}

typedef struct { const u8 *p, *e; int bad; } RD;
static u32 r8(RD* r) { if (r->p >= r->e) { r->bad = 1; return 0; } return *r->p++; }
static u32 r16(RD* r) { u32 a = r8(r); return a << 8 | r8(r); }
static u32 r32(RD* r) { u32 a = r16(r); return a << 16 | r16(r); }
static u32 r255(RD* r) { u32 c = r8(r); if (c == 253) return r16(r); if (c == 255) return r8(r) + 253; if (c == 254) return r8(r) + 506; return c; }
static u32 r128(RD* r) { u32 v = 0; for (int i = 0; i < 5; ++i) { u32 b = r8(r); if (v & 0xFE000000) { r->bad = 1; return 0; } v = v << 7 | (b & 127); if (!(b & 128)) return v; } r->bad = 1; return 0; }

typedef struct { u8* p; u32 n, cap; int bad; } WR;
static u8* w_room(WR* w, u32 k)
{
    if (w->n + k > w->cap)
    {
        u32 c = (w->cap + k) * 2 + 1024; u8* q = c < 100000000 ? (u8*)malloc(c) : 0;
        if (!q) { w->bad = 1; return 0; }
        if (w->p) { memcpy(q, w->p, w->n); free(w->p); }
        w->p = q; w->cap = c;
    }
    u8* r = w->p + w->n; w->n += k; return r;
}
static void w8(WR* w, u32 v) { u8* p = w_room(w, 1); if (p) *p = (u8)v; }
static void w16(WR* w, u32 v) { u8* p = w_room(w, 2); if (p) p16(p, v); }

/* The outlines of a WOFF2 file are stored apart; this puts the tables glyf and loca together again */
static int woff2_glyf(const u8* d, u32 n, WR* glyf, WR* loca, int* locLong, s16** xmins, u32* count)
{
    RD h = {d, d + n, 0}; u32 size[7], at = 36, ng; const u8* s[7]; RD nc, np, fl, gs, cs, bb, in; const u8* bits; u32 ov;
    r16(&h); ov = r16(&h); ng = r16(&h); *locLong = (int)r16(&h);
    for (int i = 0; i < 7; ++i) size[i] = r32(&h);
    if (h.bad) return 0;
    for (int i = 0; i < 7; ++i) { if (size[i] > n - at) return 0; s[i] = d + at; at += size[i]; }
    #define ST(k) {s[k], s[k] + size[k], 0}
    { RD a = ST(0), b = ST(1), c = ST(2), e = ST(3), f = ST(4), g = ST(5), i = ST(6); nc = a; np = b; fl = c; gs = e; cs = f; bb = g; in = i; }
    #undef ST
    u32 bl = ((ng + 31) >> 5) << 2;
    if (size[5] < bl) return 0;
    bits = bb.p; bb.p += bl; *count = ng;
    const u8* ovl = (ov & 1) && at + (ng + 7) / 8 <= n ? d + at : 0;
    if (!(*xmins = (s16*)malloc(ng * 2 + 2))) return 0;
    memset(*xmins, 0, ng * 2 + 2);
    int cap = 0; FPT* pt = 0;
    for (u32 g = 0; g < ng; ++g)
    {
        u32 start = glyf->n; int k = (s16)r16(&nc), hasBox = bits[g >> 3] >> (7 - (g & 7)) & 1;
        if (*locLong) { w16(loca, start >> 16); w16(loca, start); } else w16(loca, start / 2);
        if (nc.bad || glyf->bad || loca->bad) break;
        if (!k) continue;
        if (k < 0)
        {
            const u8* c = cs.p; int more = 1, instr = 0;
            while (more && !cs.bad) { u32 f = r16(&cs); r16(&cs); int m = f & 1 ? 4 : 2; m += f & 8 ? 2 : f & 0x40 ? 4 : f & 0x80 ? 8 : 0; while (m--) r8(&cs); more = f & 0x20; instr |= (int)(f & 0x100); }
            if (cs.bad || bb.e - bb.p < 8) { nc.bad = 1; break; }
            w16(glyf, 0xFFFF); (*xmins)[g] = (s16)(bb.p[0] << 8 | bb.p[1]);
            { u8* q = w_room(glyf, 8); if (q) memcpy(q, bb.p, 8); } bb.p += 8;
            { u8* q = w_room(glyf, (u32)(cs.p - c)); if (q) memcpy(q, c, (u32)(cs.p - c)); }
            if (instr) { u32 il = r255(&gs); if ((u32)(in.e - in.p) < il) { nc.bad = 1; break; } w16(glyf, il); u8* q = w_room(glyf, il); if (q) memcpy(q, in.p, il); in.p += il; }
        }
        else
        {
            int tot = 0; u32 ends = glyf->n + 10; short x = 0, y = 0; int x0 = 32767, y0 = 32767, x1 = -32768, y1 = -32768;
            w_room(glyf, 10);
            for (int i = 0; i < k; ++i) { tot += (int)r255(&np); w16(glyf, (u32)(tot - 1)); }
            (void)ends;
            if (np.bad || glyf->bad || tot > 60000) { nc.bad = 1; break; }
            if (tot > cap) { if (pt) free(pt); cap = tot + 256; pt = (FPT*)malloc(sizeof(FPT) * (unsigned)cap); if (!pt) { nc.bad = 1; break; } }
            for (int i = 0; i < tot; ++i)
            {
                u32 f = r8(&fl); int on = !(f >> 7), dx, dy; f &= 127;
                #define SG(b, v) ((b) & 1 ? (int)(v) : -(int)(v))
                if (f < 10) { dx = 0; dy = SG(f, ((f & 14) << 7) + r8(&gs)); }
                else if (f < 20) { dx = SG(f, (((f - 10) & 14) << 7) + r8(&gs)); dy = 0; }
                else if (f < 84) { u32 b0 = f - 20, b1 = r8(&gs); dx = SG(f, 1 + (b0 & 0x30) + (b1 >> 4)); dy = SG(f >> 1, 1 + ((b0 & 0x0C) << 2) + (b1 & 15)); }
                else if (f < 120) { u32 b0 = f - 84; dx = SG(f, 1 + ((b0 / 12) << 8) + r8(&gs)); dy = SG(f >> 1, 1 + (((b0 % 12) >> 2) << 8) + r8(&gs)); }
                else if (f < 124) { u32 a = r8(&gs), b = r8(&gs), c = r8(&gs); dx = SG(f, (a << 4) + (b >> 4)); dy = SG(f >> 1, ((b & 15) << 8) + c); }
                else { u32 a = r16(&gs), b = r16(&gs); dx = SG(f, a); dy = SG(f >> 1, b); }
                #undef SG
                x = (short)(x + dx); y = (short)(y + dy); pt[i].x = x; pt[i].y = y; pt[i].on = (u8)on;
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
            }
            u32 il = r255(&gs);
            if (fl.bad || gs.bad || (u32)(in.e - in.p) < il) { nc.bad = 1; break; }
            w16(glyf, il); { u8* q = w_room(glyf, il); if (q) memcpy(q, in.p, il); } in.p += il;
            /* Flags without repeats, and coordinates of two bytes or none, are allowed too */
            for (int i = 0; i < tot; ++i) { int px = i ? (int)pt[i - 1].x : 0, py = i ? (int)pt[i - 1].y : 0; w8(glyf, (u32)(pt[i].on | ((int)pt[i].x == px ? 16 : 0) | ((int)pt[i].y == py ? 32 : 0) | (!i && ovl && (ovl[g >> 3] >> (7 - (g & 7)) & 1) ? 64 : 0))); }
            for (int i = 0; i < tot; ++i) { int q = (int)pt[i].x - (i ? (int)pt[i - 1].x : 0); if (q) w16(glyf, (u32)q); }
            for (int i = 0; i < tot; ++i) { int q = (int)pt[i].y - (i ? (int)pt[i - 1].y : 0); if (q) w16(glyf, (u32)q); }
            if (glyf->bad) break;
            u8* q = glyf->p + start; p16(q, (u32)k);
            if (hasBox) { if (bb.e - bb.p < 8) { nc.bad = 1; break; } memcpy(q + 2, bb.p, 8); bb.p += 8; }
            else { p16(q + 2, (u32)x0); p16(q + 4, (u32)y0); p16(q + 6, (u32)x1); p16(q + 8, (u32)y1); }
            (*xmins)[g] = (s16)(q[2] << 8 | q[3]);
        }
        while (glyf->n & 3) w8(glyf, 0);
    }
    if (pt) free(pt);
    if (*locLong) { w16(loca, glyf->n >> 16); w16(loca, glyf->n); } else w16(loca, glyf->n / 2);
    if (!*locLong && glyf->n > 131070) return 0;
    return !nc.bad && !glyf->bad && !loca->bad;
}
static u8* woff2(const u8* d, u32 n, u32* outLen)
{
    static const char known[] = "cmapheadhheahmtxmaxpnameOS/2postcvt fpgmglyflocaprepCFF VORGEBDTEBLCgasphdmxkernLTSHPCLTVDMXvheavmtxBASEGDEFGPOSGSUBEBSCJSTFMATHCBDTCBLCCOLRCPALSVG sbixacntavarbdatblocbslncvarfdscfeatfmtxfvargvarhstyjustlcarmortmorxopbdproptrakZapfSilfGlatGlocFeatSill";
    typedef struct { u32 tag, xf, olen, tlen, at; u8* p; u32 n; } T;
    RD r = {d, d + n, 0}; T t[64]; u32 nt, flavor, raw = 0, clen; u8 *buf = 0, *out = 0; int locLong = 0, glyf = -1, loca = -1, hmtx = -1, hhea = -1, head = -1; WR G = {0, 0, 0, 0}, L = {0, 0, 0, 0}, M = {0, 0, 0, 0}; s16* xm = 0; u32 ng = 0;
    r32(&r); flavor = r32(&r); r32(&r); nt = r16(&r); r16(&r); r32(&r); clen = r32(&r); r.p = d + 48;
    if (n < 48 || !nt || nt > 64 || flavor == TAG('t', 't', 'c', 'f')) return 0;
    for (u32 i = 0; i < nt; ++i)
    {
        u32 f = r8(&r), k = f & 63; T* x = &t[i];
        x->tag = k == 63 ? r32(&r) : TAG(known[k * 4], known[k * 4 + 1], known[k * 4 + 2], known[k * 4 + 3]);
        x->olen = r128(&r); x->p = 0; x->n = x->olen;
        int gl = x->tag == TAG('g', 'l', 'y', 'f') || x->tag == TAG('l', 'o', 'c', 'a');
        x->xf = gl ? (f >> 6) != 3 : (f >> 6) != 0;
        x->tlen = x->xf ? r128(&r) : x->olen; x->at = raw; raw += x->tlen;
        if (r.bad || raw > 80000000 || x->olen > 80000000) return 0;
        if (x->tag == TAG('g', 'l', 'y', 'f')) glyf = (int)i;
        if (x->tag == TAG('l', 'o', 'c', 'a')) loca = (int)i;
        if (x->tag == TAG('h', 'm', 't', 'x')) hmtx = (int)i;
        if (x->tag == TAG('h', 'h', 'e', 'a')) hhea = (int)i;
        if (x->tag == TAG('h', 'e', 'a', 'd')) head = (int)i;
    }
    if (clen > (u32)(r.e - r.p) || !raw || !(buf = (u8*)malloc(raw))) return 0;
    size_t got = raw;
    if (BrotliDecoderDecompress(clen, r.p, &got, buf) != BROTLI_DECODER_RESULT_SUCCESS || got != raw) goto done;
    for (u32 i = 0; i < nt; ++i) t[i].p = buf + t[i].at;
    if (glyf >= 0 && loca >= 0 && t[glyf].xf)
    {
        if (!woff2_glyf(t[glyf].p, t[glyf].tlen, &G, &L, &locLong, &xm, &ng)) goto done;
        t[glyf].p = G.p; t[glyf].n = G.n; t[loca].p = L.p; t[loca].n = L.n;
        if (head >= 0 && t[head].n >= 52) p16(t[head].p + 50, (u32)locLong);
    }
    if (hmtx >= 0 && t[hmtx].xf)
    {
        RD h = {t[hmtx].p, t[hmtx].p + t[hmtx].tlen, 0}; u32 f = r8(&h), nh = hhea >= 0 && t[hhea].n >= 36 ? (u32)(t[hhea].p[34] << 8 | t[hhea].p[35]) : 0; RD l;
        if (!xm || !nh || nh > ng) goto done;
        l = h; l.p += nh * 2;
        for (u32 i = 0; i < ng; ++i) { if (i < nh) w16(&M, r16(&h)); w16(&M, (i < nh ? f & 1 : f & 2) ? (u32)(int)xm[i] : r16(&l)); }
        if (h.bad || M.bad) goto done;
        t[hmtx].p = M.p; t[hmtx].n = M.n;
    }
    { u32 total = 12 + nt * 16, at = total; for (u32 i = 0; i < nt; ++i) total += (t[i].n + 3) & ~3u;
      if (!(out = (u8*)malloc(total))) goto done;
      memset(out, 0, total); p32(out, flavor); p16(out + 4, nt);
      for (u32 i = 0; i < nt; ++i) { p32(out + 12 + i * 16, t[i].tag); p32(out + 12 + i * 16 + 8, at); p32(out + 12 + i * 16 + 12, t[i].n); memcpy(out + at, t[i].p, t[i].n); at += (t[i].n + 3) & ~3u; }
      *outLen = total; }
done:
    if (buf) free(buf);
    if (G.p) free(G.p);
    if (L.p) free(L.p);
    if (M.p) free(M.p);
    if (xm) free(xm);
    return out;
}

/* ------------------------------------------------------------ CFF: indexes and dictionaries */
static SPAN idx_get(const SPAN* ix, int i)
{
    SPAN r = {0, 0}; u32 cnt = g16(ix, 0), os = g8(ix, 2);
    if (i < 0 || (u32)i >= cnt || os < 1 || os > 4) return r;
    u32 a = 0, b = 0, base = 3 + (cnt + 1) * os - 1;
    for (u32 k = 0; k < os; ++k) { a = a << 8 | g8(ix, 3 + (u32)i * os + k); b = b << 8 | g8(ix, 3 + ((u32)i + 1) * os + k); }
    return b > a ? sub(ix, base + a, b - a) : r;
}
static u32 idx_len(const SPAN* ix)
{
    u32 cnt = g16(ix, 0), os = g8(ix, 2), b = 0;
    if (!cnt) return 2;
    for (u32 k = 0; k < os; ++k) b = b << 8 | g8(ix, 3 + cnt * os + k);
    return 3 + (cnt + 1) * os - 1 + b;
}
/* Numbers in front of an operator of a dictionary; returns how many */
static int dict_get(const SPAN* d, int op, double* v, int max)
{
    double st[48]; int n = 0;
    for (u32 i = 0; i < d->n; )
    {
        int b = d->p[i++];
        if (b <= 21) { int o = b == 12 ? 1200 + (int)g8(d, i++) : b; if (o == op) { for (int k = 0; k < n && k < max; ++k) v[k] = st[k]; return n; } n = 0; continue; }
        double x = 0;
        if (b == 28) { x = i16(d, i); i += 2; }
        else if (b == 29) { x = (int)g32(d, i); i += 4; }
        else if (b == 30)
        {
            double f = 0; int neg = 0, eneg = 0, e = 0, st2 = 0, dec = 0, stop = 0;
            while (!stop && i < d->n) { int q = d->p[i++]; for (int k = 0; k < 2; ++k) { int c = k ? q & 15 : q >> 4; if (c < 10) { if (st2 == 2) e = e * 10 + c; else { f = f * 10 + c; if (st2) ++dec; } } else if (c == 10) st2 = 1; else if (c == 11) st2 = 2; else if (c == 12) { st2 = 2; eneg = 1; } else if (c == 14) neg = 1; else if (c == 15) { stop = 1; break; } } }
            e = (eneg ? -e : e) - dec; if (e < -60) e = -60; if (e > 60) e = 60;
            while (e < 0) { f /= 10; ++e; }
            while (e > 0) { f *= 10; --e; }
            x = neg ? -f : f;
        }
        else if (b >= 32 && b <= 246) x = b - 139;
        else if (b >= 247 && b <= 250) x = (b - 247) * 256 + (int)g8(d, i++) + 108;
        else if (b >= 251 && b <= 254) x = -(b - 251) * 256 - (int)g8(d, i++) - 108;
        if (n < 48) st[n++] = x;
    }
    return 0;
}
static SPAN priv_subrs(const SPAN* cff, const SPAN* dict)
{
    SPAN r = {0, 0}; double v[2], o;
    if (dict_get(dict, 18, v, 2) < 2 || v[0] < 0 || v[1] < 0) return r;
    SPAN pd = sub(cff, (u32)v[1], (u32)v[0]);
    if (dict_get(&pd, 19, &o, 1) >= 1 && o > 0) r = rest(cff, (u32)v[1] + (u32)o);
    return r;
}
static int cff_open(FONT* f)
{
    SPAN c = f->cff, nameIx = rest(&c, g8(&c, 2)), topIx = rest(&nameIx, idx_len(&nameIx)), strIx = rest(&topIx, idx_len(&topIx)); double v[6];
    f->gsidx = rest(&strIx, idx_len(&strIx));
    SPAN top = idx_get(&topIx, 0);
    if (!top.n || dict_get(&top, 17, v, 1) < 1) return 0;
    f->csidx = rest(&c, (u32)v[0]); f->lsidx = priv_subrs(&c, &top);
    if (dict_get(&top, 1236, v, 1) >= 1) { f->fdarr = rest(&c, (u32)v[0]); if (dict_get(&top, 1237, v, 1) >= 1) f->fdsel = rest(&c, (u32)v[0]); }
    f->cffScale = dict_get(&top, 1207, v, 6) >= 1 && v[0] > 0 ? (float)(v[0] * 1000) * 0.001f : 0;
    f->nglyph = (int)g16(&f->csidx, 0);
    return f->nglyph > 0;
}

/* ------------------------------------------------------------ opening */
static SPAN table(const FONT* f, u32 base, u32 tag)
{
    SPAN a = {f->d, f->n}, r = {0, 0}; u32 nt = g16(&a, base + 4);
    for (u32 i = 0; i < nt; ++i) { u32 e = base + 12 + i * 16; if (g32(&a, e) == tag) return sub(&a, g32(&a, e + 8), g32(&a, e + 12)); }
    return r;
}
static void find_kern(FONT* f);
FONT* font_open(const unsigned char* data, unsigned len)
{
    FONT* f; u32 sig, base = 0; u8* own = 0; u32 n = len;
    if (!data || len < 44) return 0;
    sig = (u32)data[0] << 24 | (u32)data[1] << 16 | (u32)data[2] << 8 | data[3];
    if (sig == TAG('w', 'O', 'F', 'F')) own = woff1(data, len, &n);
    else if (sig == TAG('w', 'O', 'F', '2')) own = woff2(data, len, &n);
    else if (sig == TAG('t', 't', 'c', 'f') || sig == 0x00010000 || sig == TAG('O', 'T', 'T', 'O') || sig == TAG('t', 'r', 'u', 'e')) { own = (u8*)malloc(len); if (own) memcpy(own, data, len); }
    if (!own) return 0;
    if (!(f = (FONT*)malloc(sizeof(FONT)))) { free(own); return 0; }
    memset(f, 0, sizeof(*f)); f->d = own; f->n = n; f->axis = -1;
    SPAN a = {own, n}; if (g32(&a, 0) == TAG('t', 't', 'c', 'f')) base = g32(&a, 12);
    #define TB(a, b, c, d) table(f, base, TAG(a, b, c, d))
    SPAN head = TB('h', 'e', 'a', 'd'), hhea = TB('h', 'h', 'e', 'a'), maxp = TB('m', 'a', 'x', 'p'), os2 = TB('O', 'S', '/', '2'), fvar = TB('f', 'v', 'a', 'r');
    f->glyf = TB('g', 'l', 'y', 'f'); f->loca = TB('l', 'o', 'c', 'a'); f->hmtx = TB('h', 'm', 't', 'x'); f->cmap = TB('c', 'm', 'a', 'p'); f->cff = TB('C', 'F', 'F', ' ');
    f->colr = TB('C', 'O', 'L', 'R'); f->cpal = TB('C', 'P', 'A', 'L'); f->kern = TB('k', 'e', 'r', 'n'); f->gsub = TB('G', 'S', 'U', 'B'); f->gpos = TB('G', 'P', 'O', 'S'); f->gvar = TB('g', 'v', 'a', 'r'); f->avar = TB('a', 'v', 'a', 'r');
    f->upm = (int)g16(&head, 18); f->locLong = (int)g16(&head, 50); f->nglyph = (int)g16(&maxp, 4); f->nhm = (int)g16(&hhea, 34);
    if (f->upm < 16) f->upm = 1000;
    if (!(f->cff.n ? cff_open(f) : f->glyf.n && f->loca.n) || !f->nhm || !f->cmap.n) { font_close(f); return 0; }
    /* The map of characters: full Unicode first, then the basic plane, then symbols */
    { int best = 0; u32 cnt = g16(&f->cmap, 2);
      for (u32 i = 0; i < cnt; ++i)
      {
          u32 pl = g16(&f->cmap, 4 + i * 8), en = g16(&f->cmap, 6 + i * 8), at = g32(&f->cmap, 8 + i * 8), fm = g16(&f->cmap, at);
          int q = fm == 12 || fm == 13 ? 5 : fm == 4 ? (pl == 3 && en == 1 ? 4 : pl == 0 ? 3 : pl == 3 && !en ? 2 : 1) : fm == 6 || fm == 0 ? 1 : 0;
          if (q > best) { best = q; f->cmapAt = at; f->cmapFmt = (int)fm; }
      }
      if (!best) { font_close(f); return 0; } }
    float u = (float)f->upm; int as = i16(&hhea, 4), de = i16(&hhea, 6), lg = i16(&hhea, 8);
    if (os2.n >= 74 && ((g16(&os2, 62) & 128) || (!as && !de))) { as = i16(&os2, 68); de = i16(&os2, 70); lg = i16(&os2, 72); }
    if (!as && !de) { as = f->upm * 4 / 5; de = -f->upm / 5; }
    f->asc = (float)as / u; f->desc = (float)-de / u; f->gap = lg > 0 ? (float)lg / u : 0; f->xh = os2.n >= 88 && g16(&os2, 0) >= 2 ? (float)i16(&os2, 86) / u : 0.5f;
    f->weight = os2.n >= 6 ? (int)g16(&os2, 4) : 400; f->italic = (os2.n >= 64 && (g16(&os2, 62) & 1)) || (g16(&head, 44) & 2);
    if (f->weight < 100 || f->weight > 1000) f->weight = 400;
    if (fvar.n && f->gvar.n)
    {
        u32 at = g16(&fvar, 4), sz = g16(&fvar, 10); f->naxis = (int)g16(&fvar, 8);
        for (int i = 0; i < f->naxis; ++i)
        { u32 e = at + (u32)i * sz; if (g32(&fvar, e) == TAG('w', 'g', 'h', 't')) { f->axis = i; f->wmin = i16(&fvar, e + 4); f->wdef = i16(&fvar, e + 8); f->wmax = i16(&fvar, e + 12); } }
        if (f->naxis > 32) f->axis = -1;
    }
    find_kern(f);
    return f;
}
void font_close(FONT* f) { if (f) { if (f->d) free(f->d); free(f); } }
void font_metrics(const FONT* f, float* a, float* d, float* g, float* x) { if (a) *a = f->asc; if (d) *d = f->desc; if (g) *g = f->gap; if (x) *x = f->xh; }
int font_weights(const FONT* f, int* lo, int* hi) { *lo = f->axis >= 0 ? f->wmin : f->weight; *hi = f->axis >= 0 ? f->wmax : f->weight; return f->axis >= 0; }
int font_italic(const FONT* f) { return f->italic; }

/* ------------------------------------------------------------ characters */
int font_glyph(const FONT* f, int cp)
{
    const SPAN* c = &f->cmap; u32 a = f->cmapAt, v = (u32)cp;
    if (cp < 0) return 0;
    if (f->cmapFmt == 12 || f->cmapFmt == 13)
    {
        u32 lo = 0, hi = g32(c, a + 12);
        if (hi > c->n / 12) hi = c->n / 12;
        while (lo < hi) { u32 m = (lo + hi) / 2, e = a + 16 + m * 12; if (v < g32(c, e)) hi = m; else if (v > g32(c, e + 4)) lo = m + 1; else { u32 g = g32(c, e + 8) + (f->cmapFmt == 12 ? v - g32(c, e) : 0); return (int)g < f->nglyph ? (int)g : 0; } }
        return 0;
    }
    if (f->cmapFmt == 4)
    {
        u32 sg = g16(c, a + 6) / 2, lo = 0, hi = sg, g;
        if (v > 0xFFFF) return 0;
        while (lo < hi) { u32 m = (lo + hi) / 2; if (g16(c, a + 14 + m * 2) < v) lo = m + 1; else hi = m; }
        if (lo >= sg) return 0;
        u32 st = g16(c, a + 16 + sg * 2 + lo * 2), dl = g16(c, a + 16 + sg * 4 + lo * 2), rp = a + 16 + sg * 6 + lo * 2, ro = g16(c, rp);
        if (v < st) return cp < 256 && st >= 0xF000 ? 0 : 0;
        if (!ro) g = (v + dl) & 0xFFFF; else { g = g16(c, rp + ro + (v - st) * 2); if (g) g = (g + dl) & 0xFFFF; }
        return (int)g < f->nglyph ? (int)g : 0;
    }
    if (f->cmapFmt == 6) { u32 s = g16(c, a + 6), n = g16(c, a + 8); return v >= s && v - s < n ? (int)g16(c, a + 10 + (v - s) * 2) : 0; }
    return v < 256 ? (int)g8(c, a + 6 + v) : 0;
}
/* Place of a glyph in a coverage table, -1 if it is not there */
static int covered(const SPAN* t, u32 o, int gl)
{
    u32 fm = g16(t, o), lo = 0, hi = g16(t, o + 2), g = (u32)gl;
    while (lo < hi)
    {
        u32 m = (lo + hi) / 2;
        if (fm == 1) { u32 x = g16(t, o + 4 + m * 2); if (x == g) return (int)m; if (x < g) lo = m + 1; else hi = m; }
        else { u32 e = o + 4 + m * 6; if (g < g16(t, e)) hi = m; else if (g > g16(t, e + 2)) lo = m + 1; else return (int)(g16(t, e + 4) + g - g16(t, e)); }
    }
    return -1;
}
int font_ligature(const FONT* f, const char* s, int n, int* used)
{
    const SPAN* t = &f->gsub; u32 ll = g16(t, 8), nl = g16(t, ll); int gs[64], k = 0, best = 0, len = 0;
    if (!t->n) return 0;
    u8 end[64];
    for (int i = 0; i < n && k < 64; ++k)
    {
        u32 c = (u8)s[i++], more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        for (c &= more ? 0x3Fu >> more : 0x7Fu; more && i < n; --more) c = c << 6 | ((u8)s[i++] & 63);
        gs[k] = font_glyph(f, (int)c); end[k] = (u8)(i > 255 ? 255 : i);
        if (!gs[k]) break;
    }
    for (u32 i = 0; i < nl; ++i)
    {
        u32 lk = ll + g16(t, ll + 2 + i * 2), ty = g16(t, lk), ns = g16(t, lk + 4);
        for (u32 j = 0; j < ns; ++j)
        {
            u32 st = lk + g16(t, lk + 6 + j * 2), y = ty;
            if (y == 7) { y = g16(t, st + 2); st += g32(t, st + 4); }
            if (y != 4 || k < 1) continue;
            int c = covered(t, st + g16(t, st + 2), gs[0]);
            if (c < 0) continue;
            u32 set = st + g16(t, st + 6 + (u32)c * 2), m = g16(t, set);
            for (u32 q = 0; q < m; ++q)
            {
                u32 lg = set + g16(t, set + 2 + q * 2); int cn = (int)g16(t, lg + 2), ok = cn > 1 && cn <= k && cn > len;
                for (int x = 1; ok && x < cn; ++x) ok = (int)g16(t, lg + 4 + (u32)(x - 1) * 2) == gs[x];
                if (ok) { best = (int)g16(t, lg); len = cn; *used = end[cn - 1]; }
            }
        }
    }
    return best;
}
/* Pairs of letters that move together: subtables of the GPOS feature "kern" (first script), or the old table */
static void find_kern(FONT* f)
{
    const SPAN* t = &f->gpos; u32 fl = g16(t, 6), nf = g16(t, fl), ll = g16(t, 8);
    if (!t->n) return;
    for (u32 i = 0; i < nf; ++i)
    {
        if (g32(t, fl + 2 + i * 6) != TAG('k', 'e', 'r', 'n')) continue;
        u32 fe = fl + g16(t, fl + 2 + i * 6 + 4), n = g16(t, fe + 2);
        for (u32 j = 0; j < n; ++j)
        {
            u32 lk = ll + g16(t, ll + 2 + g16(t, fe + 4 + j * 2) * 2), ty = g16(t, lk), ns = g16(t, lk + 4);
            for (u32 k = 0; k < ns && f->nkern < 8; ++k)
            {
                u32 st = lk + g16(t, lk + 6 + k * 2);
                if (ty == 9) { if (g16(t, st + 2) != 2) continue; st += g32(t, st + 4); } else if (ty != 2) continue;
                if (g16(t, st + 4) & 4) f->kernSub[f->nkern++] = rest(t, st);
            }
        }
        break;
    }
}
static int class_of(const SPAN* t, u32 o, int gl)
{
    u32 g = (u32)gl;
    if (g16(t, o) == 1) { u32 s = g16(t, o + 2); return g >= s && g - s < g16(t, o + 4) ? (int)g16(t, o + 6 + (g - s) * 2) : 0; }
    u32 lo = 0, hi = g16(t, o + 2);
    while (lo < hi) { u32 m = (lo + hi) / 2, e = o + 4 + m * 6; if (g < g16(t, e)) hi = m; else if (g > g16(t, e + 2)) lo = m + 1; else return (int)g16(t, e + 4); }
    return 0;
}
static u32 bits16(u32 v) { u32 n = 0; for (v &= 0xFF; v; v &= v - 1) ++n; return n * 2; }
float font_kern(const FONT* f, int l, int r)
{
    for (int i = 0; i < f->nkern; ++i)
    {
        const SPAN* t = &f->kernSub[i]; u32 v1 = g16(t, 4), s1 = bits16(v1), s2 = bits16(g16(t, 6)), skip = bits16(v1 & 3); int c = covered(t, g16(t, 2), l);
        if (c < 0) continue;
        if (g16(t, 0) == 1)
        {
            u32 ps = g16(t, 10 + (u32)c * 2), lo = 0, hi = g16(t, ps), rec = 2 + s1 + s2;
            while (lo < hi) { u32 m = (lo + hi) / 2, x = g16(t, ps + 2 + m * rec); if (x == (u32)r) return (float)i16(t, ps + 2 + m * rec + 2 + skip) / (float)f->upm; if (x < (u32)r) lo = m + 1; else hi = m; }
        }
        else if (g16(t, 0) == 2)
        {
            u32 a = (u32)class_of(t, g16(t, 8), l), b = (u32)class_of(t, g16(t, 10), r), n2 = g16(t, 14);
            if (a >= g16(t, 12) || b >= n2) continue;
            int v = i16(t, 16 + (a * n2 + b) * (s1 + s2) + skip);
            return (float)v / (float)f->upm;
        }
    }
    if (!f->nkern && f->kern.n && !g16(&f->kern, 0) && (g16(&f->kern, 8) & 0xFF01) == 1)
    {
        u32 lo = 0, hi = g16(&f->kern, 10), key = (u32)l << 16 | (u32)r;
        while (lo < hi) { u32 m = (lo + hi) / 2, x = g32(&f->kern, 18 + m * 6); if (x == key) return (float)i16(&f->kern, 18 + m * 6 + 4) / (float)f->upm; if (x < key) lo = m + 1; else hi = m; }
    }
    return 0;
}

/* ------------------------------------------------------------ variable weight */
/* Place on the axis: -1 lightest, 0 as drawn, 1 heaviest */
static float axis_at(const FONT* f, int w)
{
    float v, x; if (f->axis < 0) return 0;
    if (w < f->wmin) w = f->wmin;
    if (w > f->wmax) w = f->wmax;
    v = w == f->wdef ? 0 : w < f->wdef ? -(float)(f->wdef - w) / (float)(f->wdef - f->wmin) : (float)(w - f->wdef) / (float)(f->wmax - f->wdef);
    if (f->avar.n)
    {
        u32 o = 8; for (int i = 0; i < f->axis; ++i) o += 2 + g16(&f->avar, o) * 4;
        u32 n = g16(&f->avar, o); float pa = -1, pb = -1; x = v;
        for (u32 i = 0; i < n; ++i)
        { float a = (float)i16(&f->avar, o + 2 + i * 4) / 16384, b = (float)i16(&f->avar, o + 4 + i * 4) / 16384; if (v <= a) { x = i && a > pa ? pb + (b - pb) * (v - pa) / (a - pa) : b; break; } pa = a; pb = b; }
        v = x;
    }
    return v;
}
static u32 packed_points(const SPAN* s, u32 o, u16* out, int max, int* cnt)
{
    u32 n = g8(s, o++); if (n & 128) n = (n & 127) << 8 | g8(s, o++);
    *cnt = n ? (int)n : -1; int v = 0, k = 0;
    while (k < (int)n && o < s->n) { u32 c = g8(s, o++), run = (c & 127) + 1; while (run-- && k < (int)n) { if (c & 128) { v += (int)g16(s, o); o += 2; } else v += (int)g8(s, o++); if (k < max) out[k] = (u16)v; ++k; } }
    if (*cnt > max) *cnt = max;
    return o;
}
static u32 packed_deltas(const SPAN* s, u32 o, float* out, int n)
{
    int k = 0;
    while (k < n && o < s->n) { u32 c = g8(s, o++); int run = (int)(c & 63) + 1; while (run-- && k < n) { if (c & 128) out[k++] = 0; else if (c & 64) { out[k++] = (float)i16(s, o); o += 2; } else out[k++] = (float)(signed char)g8(s, o++); } }
    while (k < n) out[k++] = 0;
    return o;
}
static float iup(float v, float a, float b, float da, float db)
{
    if (a > b) { float t = a; a = b; b = t; t = da; da = db; db = t; }
    if (a == b) return da == db ? da : 0;
    return v <= a ? da : v >= b ? db : da + (db - da) * (v - a) / (b - a);
}
/* Moves the points (n of them, then four for the edges of the letter) to the wanted weight */
static void vary(const FONT* f, int gl, float at, FPT* p, int n)
{
    const SPAN* g = &f->gvar; u32 na = g16(g, 4), so = g32(g, 8), fl = g16(g, 14), da = g32(g, 16), a, b;
    if (at == 0 || (u32)gl >= g16(g, 12) || (int)na != f->naxis) return;
    if (fl & 1) { a = g32(g, 20 + (u32)gl * 4); b = g32(g, 24 + (u32)gl * 4); } else { a = g16(g, 20 + (u32)gl * 2) * 2; b = g16(g, 22 + (u32)gl * 2) * 2; }
    if (b <= a) return;
    SPAN s = sub(g, da + a, b - a); u32 tc = g16(&s, 0), cnt = tc & 0xFFF, o = 4, d = g16(&s, 2); int tot = n + 4;
    float* dl = (float*)malloc(sizeof(float) * (unsigned)tot * 5); u16* pn = (u16*)malloc(2 * (unsigned)tot * 2 + 4); int shared = -1;
    if (!dl || !pn) { if (dl) free(dl); if (pn) free(pn); return; }
    float *dx = dl + tot, *dy = dx + tot, *ax = dy + tot, *ay = ax + tot;
    memset(ax, 0, sizeof(float) * (unsigned)tot * 2);
    if (tc & 0x8000) d = packed_points(&s, d, pn, tot, &shared);
    for (u32 t = 0; t < cnt; ++t)
    {
        u32 sz = g16(&s, o), ti = g16(&s, o + 2), pk, is = 0; const SPAN* ps = &s; float k = 1; o += 4;
        if (ti & 0x8000) { pk = o; o += na * 2; } else { ps = g; pk = so + (ti & 0xFFF) * na * 2; }
        if (ti & 0x4000) { is = o; o += na * 4; }
        for (u32 x = 0; x < na && k != 0; ++x)
        {
            float peak = (float)i16(ps, pk + x * 2) / 16384, v = (int)x == f->axis ? at : 0;
            if (peak == 0) continue;
            float st = is ? (float)i16(&s, is + x * 2) / 16384 : peak < 0 ? peak : 0, en = is ? (float)i16(&s, is + na * 2 + x * 2) / 16384 : peak > 0 ? peak : 0;
            if (v == peak) continue;
            if (v <= st || v >= en) k = 0; else k *= v < peak ? (v - st) / (peak - st) : (en - v) / (en - peak);
        }
        u32 q = d, next = d + sz; int np = shared; u16* use = pn; d = next;
        if (k == 0) continue;
        if (ti & 0x2000) { use = pn + tot; q = packed_points(&s, q, use, tot, &np); }
        int m = np < 0 ? tot : np;
        q = packed_deltas(&s, q, dl, m);
        if (np < 0) { for (int i = 0; i < tot; ++i) ax[i] += dl[i] * k; packed_deltas(&s, q, dl, m); for (int i = 0; i < tot; ++i) ay[i] += dl[i] * k; continue; }
        /* Points without a value of their own follow their neighbours */
        for (int i = 0; i < tot; ++i) { dx[i] = 1e9f; dy[i] = 0; }
        for (int i = 0; i < m; ++i) if (use[i] < tot) dx[use[i]] = dl[i];
        packed_deltas(&s, q, dl, m);
        for (int i = 0; i < m; ++i) if (use[i] < tot) dy[use[i]] = dl[i];
        for (int c0 = 0; c0 < n; )
        {
            int c1 = c0, first = -1; while (c1 < n - 1 && !p[c1].end) ++c1;
            for (int i = c0; i <= c1; ++i) if (dx[i] < 1e8f) { first = i; break; }
            if (first >= 0)
            {
                int len = c1 - c0 + 1, pr = first;
                for (int s1 = 1; s1 <= len; ++s1)
                {
                    int i = c0 + (first - c0 + s1) % len;
                    if (!(dx[i] < 1e8f)) continue;
                    for (int j = c0 + (pr - c0 + 1) % len; j != i; j = c0 + (j - c0 + 1) % len) { ax[j] += k * iup(p[j].x, p[pr].x, p[i].x, dx[pr], dx[i]); ay[j] += k * iup(p[j].y, p[pr].y, p[i].y, dy[pr], dy[i]); }
                    pr = i;
                }
            }
            c0 = c1 + 1;
        }
        for (int i = 0; i < tot; ++i) if (dx[i] < 1e8f) { ax[i] += dx[i] * k; ay[i] += dy[i] * k; }
    }
    for (int i = 0; i < tot; ++i) { p[i].x += ax[i]; p[i].y += ay[i]; }
    free(dl); free(pn);
}

/* ------------------------------------------------------------ outlines */
static FPT* o_room(OUTLINE* o, int k)
{
    if (o->n + k > o->cap)
    {
        int c = (o->n + k) * 2 + 64; FPT* q = c < 400000 ? (FPT*)malloc(sizeof(FPT) * (unsigned)c) : 0;
        if (!q) { o->bad = 1; return 0; }
        if (o->p) { memcpy(q, o->p, sizeof(FPT) * (unsigned)o->n); free(o->p); }
        o->p = q; o->cap = c;
    }
    return o->p + o->n;
}
static int adv_units(const FONT* f, int gl) { return (int)g16(&f->hmtx, (u32)(gl < f->nhm ? gl : f->nhm - 1) * 4); }
static SPAN glyf_at(const FONT* f, int gl)
{
    SPAN r = {0, 0}; u32 a, b;
    if (gl < 0 || gl >= f->nglyph) return r;
    if (f->locLong) { a = g32(&f->loca, (u32)gl * 4); b = g32(&f->loca, (u32)gl * 4 + 4); } else { a = g16(&f->loca, (u32)gl * 2) * 2; b = g16(&f->loca, (u32)gl * 2 + 2) * 2; }
    return b > a ? sub(&f->glyf, a, b - a) : r;
}
/* Adds the glyph; adv: width, changed by the weight. In units of the font */
static void tt_outline(const FONT* f, int gl, float at, OUTLINE* o, int depth, float* adv)
{
    SPAN g = glyf_at(f, gl); int k = i16(&g, 0), base = o->n; FPT* p; float w = (float)adv_units(f, gl);
    if (adv) *adv = w;
    if (depth > 6 || o->bad) return;
    if (!g.n) k = 0;
    if (k >= 0)
    {
        int n = k && g.n ? (int)g16(&g, 10 + (u32)(k - 1) * 2) + 1 : 0; u32 q = 10 + (u32)k * 2, fl; int x = 0, y = 0;
        if (n > (int)g.n * 256 || !(p = o_room(o, n + 4))) return;
        q += 2 + g16(&g, q);
        for (int i = 0; i < n; ) { u32 v = g8(&g, q++), rep = v & 8 ? g8(&g, q++) : 0; do { p[i].on = (u8)v; p[i].end = 0; ++i; } while (rep-- && i < n); }
        for (int i = 0; i < k; ++i) { u32 e = g16(&g, 10 + (u32)i * 2); if ((int)e < n) p[e].end = 1; }
        for (int i = 0; i < n; ++i) { fl = p[i].on; if (fl & 2) { int v = (int)g8(&g, q++); x += fl & 16 ? v : -v; } else if (!(fl & 16)) { x += i16(&g, q); q += 2; } p[i].x = (float)x; }
        for (int i = 0; i < n; ++i) { fl = p[i].on; if (fl & 4) { int v = (int)g8(&g, q++); y += fl & 32 ? v : -v; } else if (!(fl & 32)) { y += i16(&g, q); q += 2; } p[i].y = (float)y; p[i].on = fl & 1; }
        for (int i = 0; i < 4; ++i) { p[n + i].x = i == 1 ? w : 0; p[n + i].y = 0; p[n + i].on = p[n + i].end = 1; }
        if (f->axis >= 0 && at != 0) { vary(f, gl, at, p, n); if (adv) *adv = p[n + 1].x - p[n].x; }
        o->n += n;
        return;
    }
    /* Made of other glyphs. The weight moves the parts */
    FPT pos[68]; int np = 0; u32 q = 10, fl;
    do { fl = g16(&g, q); int wide = fl & 1, a = wide ? i16(&g, q + 4) : (signed char)g8(&g, q + 4), b = wide ? i16(&g, q + 6) : (signed char)g8(&g, q + 5); if (np < 64) { pos[np].x = fl & 2 ? (float)a : 0; pos[np].y = fl & 2 ? (float)b : 0; pos[np].end = 1; pos[np].on = 1; ++np; } q += wide ? 8 : 6; q += fl & 8 ? 2 : fl & 0x40 ? 4 : fl & 0x80 ? 8 : 0; } while ((fl & 0x20) && q < g.n);
    for (int i = 0; i < 4; ++i) { pos[np + i].x = i == 1 ? w : 0; pos[np + i].y = 0; pos[np + i].on = pos[np + i].end = 1; }
    if (f->axis >= 0 && at != 0) { vary(f, gl, at, pos, np); if (adv) *adv = pos[np + 1].x - pos[np].x; }
    q = 10;
    for (int c = 0; c < np; ++c)
    {
        fl = g16(&g, q); int ch = (int)g16(&g, q + 2), from = o->n; float m[4] = {1, 0, 0, 1}; u32 z = q + (fl & 1 ? 8 : 6);
        #define F2(x) ((float)i16(&g, x) / 16384)
        if (fl & 8) { m[0] = m[3] = F2(z); z += 2; } else if (fl & 0x40) { m[0] = F2(z); m[3] = F2(z + 2); z += 4; } else if (fl & 0x80) { m[0] = F2(z); m[1] = F2(z + 2); m[2] = F2(z + 4); m[3] = F2(z + 6); z += 8; }
        #undef F2
        tt_outline(f, ch, at, o, depth + 1, fl & 0x200 ? adv : 0);
        float dx = pos[c].x, dy = pos[c].y;
        for (int i = from; i < o->n; ++i) { float x = o->p[i].x, y = o->p[i].y; o->p[i].x = x * m[0] + y * m[2]; o->p[i].y = x * m[1] + y * m[3]; }
        if (!(fl & 2)) { u32 a = fl & 1 ? g16(&g, q + 4) : g8(&g, q + 4), b = fl & 1 ? g16(&g, q + 6) : g8(&g, q + 5); if ((int)a < from - base && (int)b < o->n - from) { dx = o->p[base + (int)a].x - o->p[from + (int)b].x; dy = o->p[base + (int)a].y - o->p[from + (int)b].y; } }
        for (int i = from; i < o->n; ++i) { o->p[i].x += dx; o->p[i].y += dy; }
        q = z;
    }
}

/* Type 2 charstrings. Points of cubic curves get on = 2 */
typedef struct { const FONT* f; OUTLINE* o; SPAN ls; float st[49], tr[32], x, y; int n, hints, open, wide, steps, done; } CS;
static void cs_pt(CS* c, float dx, float dy, int on) { FPT* p = o_room(c->o, 1); c->x += dx; c->y += dy; if (p) { p->x = c->x; p->y = c->y; p->on = (u8)on; p->end = 0; c->o->n++; } }
static void cs_end(CS* c) { if (c->open && c->o->n) c->o->p[c->o->n - 1].end = 1; c->open = 0; }
static void cs_move(CS* c, float dx, float dy) { cs_end(c); cs_pt(c, dx, dy, 1); c->open = 1; }
static void cs_curve(CS* c, float a, float b, float d, float e, float f, float g) { cs_pt(c, a, b, 2); cs_pt(c, d, e, 2); cs_pt(c, f, g, 1); }
static void cs_run(CS* c, SPAN s, int depth)
{
    float* v = c->st; u32 i = 0;
    while (i < s.n && !c->done && ++c->steps < 200000 && !c->o->bad)
    {
        int b = s.p[i++], n = c->n, k = 0;
        if (b >= 32 || b == 28)
        {
            float x;
            if (b == 28) { x = (float)i16(&s, i); i += 2; } else if (b < 247) x = (float)(b - 139); else if (b < 251) x = (float)((b - 247) * 256 + (int)g8(&s, i++) + 108); else if (b < 255) x = (float)(-(b - 251) * 256 - (int)g8(&s, i++) - 108); else { x = (float)(int)g32(&s, i) / 65536; i += 4; }
            if (c->n < 48) v[c->n++] = x;
            continue;
        }
        switch (b)
        {
        case 1: case 3: case 18: case 23: c->hints += n / 2; c->n = 0; c->wide = 1; break;
        case 19: case 20: c->hints += n / 2; i += (u32)(c->hints + 7) / 8; c->n = 0; c->wide = 1; break;
        case 21: if (n >= 2) cs_move(c, v[n - 2], v[n - 1]); c->n = 0; c->wide = 1; break;
        case 22: if (n >= 1) cs_move(c, v[n - 1], 0); c->n = 0; c->wide = 1; break;
        case 4: if (n >= 1) cs_move(c, 0, v[n - 1]); c->n = 0; c->wide = 1; break;
        case 5: for (; k + 1 < n; k += 2) cs_pt(c, v[k], v[k + 1], 1); c->n = 0; break;
        case 6: case 7: for (int h = b == 6; k < n; ++k, h = !h) cs_pt(c, h ? v[k] : 0, h ? 0 : v[k], 1); c->n = 0; break;
        case 8: for (; k + 5 < n; k += 6) cs_curve(c, v[k], v[k + 1], v[k + 2], v[k + 3], v[k + 4], v[k + 5]); c->n = 0; break;
        case 24: for (; k + 7 < n; k += 6) cs_curve(c, v[k], v[k + 1], v[k + 2], v[k + 3], v[k + 4], v[k + 5]); if (k + 1 < n) cs_pt(c, v[k], v[k + 1], 1); c->n = 0; break;
        case 25: for (; k + 7 < n; k += 2) cs_pt(c, v[k], v[k + 1], 1); if (k + 5 < n) cs_curve(c, v[k], v[k + 1], v[k + 2], v[k + 3], v[k + 4], v[k + 5]); c->n = 0; break;
        case 26: { float d = 0; if (n & 1) d = v[k++]; for (; k + 3 < n; k += 4) { cs_curve(c, d, v[k], v[k + 1], v[k + 2], 0, v[k + 3]); d = 0; } c->n = 0; break; }
        case 27: { float d = 0; if (n & 1) d = v[k++]; for (; k + 3 < n; k += 4) { cs_curve(c, v[k], d, v[k + 1], v[k + 2], v[k + 3], 0); d = 0; } c->n = 0; break; }
        case 30: case 31:
            for (int h = b == 31; k + 3 < n; k += 4, h = !h) { float l = n - k == 5 ? v[k + 4] : 0; if (h) cs_curve(c, v[k], 0, v[k + 1], v[k + 2], l, v[k + 3]); else cs_curve(c, 0, v[k], v[k + 1], v[k + 2], v[k + 3], l); }
            c->n = 0; break;
        case 10: case 29:
        {
            const SPAN* ix = b == 10 ? &c->ls : &c->f->gsidx; int cnt = (int)g16(ix, 0), bias = cnt < 1240 ? 107 : cnt < 33900 ? 1131 : 32768;
            if (n < 1 || depth > 10) { c->done = 1; break; }
            c->n--; cs_run(c, idx_get(ix, (int)v[n - 1] + bias), depth + 1); break;
        }
        case 11: return;
        case 14: cs_end(c); c->done = 1; break;
        case 12:
        {
            int e = (int)g8(&s, i++);
            #define BIN(op) if (n >= 2) { float a = v[n - 2], d = v[n - 1]; (void)a; (void)d; v[n - 2] = (op); c->n--; } break
            switch (e)
            {
            case 35: if (n >= 12) { cs_curve(c, v[0], v[1], v[2], v[3], v[4], v[5]); cs_curve(c, v[6], v[7], v[8], v[9], v[10], v[11]); } c->n = 0; break;
            case 34: if (n >= 7) { cs_curve(c, v[0], 0, v[1], v[2], v[3], 0); cs_curve(c, v[4], 0, v[5], -v[2], v[6], 0); } c->n = 0; break;
            case 36: if (n >= 9) { cs_curve(c, v[0], v[1], v[2], v[3], v[4], 0); cs_curve(c, v[5], 0, v[6], v[7], v[8], -(v[1] + v[3] + v[7])); } c->n = 0; break;
            case 37: if (n >= 11) { float dx = v[0] + v[2] + v[4] + v[6] + v[8], dy = v[1] + v[3] + v[5] + v[7] + v[9]; int h = fabsf_(dx) > fabsf_(dy); cs_curve(c, v[0], v[1], v[2], v[3], v[4], v[5]); cs_curve(c, v[6], v[7], v[8], v[9], h ? v[10] : -dx, h ? -dy : v[10]); } c->n = 0; break;
            case 9: if (n) v[n - 1] = fabsf_(v[n - 1]); break;
            case 10: BIN(a + d); case 11: BIN(a - d); case 12: BIN(d != 0 ? a / d : 0); case 24: BIN(a * d); case 15: BIN((float)(a == d));
            case 14: if (n) v[n - 1] = -v[n - 1]; break;
            case 18: if (n) c->n--; break;
            case 20: if (n >= 2) { int q = (int)v[n - 1]; if (q >= 0 && q < 32) c->tr[q] = v[n - 2]; c->n -= 2; } break;
            case 21: if (n) { int q = (int)v[n - 1]; v[n - 1] = q >= 0 && q < 32 ? c->tr[q] : 0; } break;
            case 22: if (n >= 4) { v[n - 4] = v[n - 2] <= v[n - 1] ? v[n - 4] : v[n - 3]; c->n -= 3; } break;
            case 27: if (n && n < 48) { v[n] = v[n - 1]; c->n++; } break;
            case 28: if (n >= 2) { float t = v[n - 1]; v[n - 1] = v[n - 2]; v[n - 2] = t; } break;
            default: c->n = 0;
            }
            #undef BIN
            break;
        }
        default: c->n = 0;
        }
    }
}
static void cff_outline(const FONT* f, int gl, OUTLINE* o)
{
    CS c; memset(&c, 0, sizeof(c)); c.f = f; c.o = o; c.ls = f->lsidx;
    if (f->fdarr.n)
    {
        u32 fd = 0;
        if (g8(&f->fdsel, 0) == 0) fd = g8(&f->fdsel, 1 + (u32)gl);
        else if (g8(&f->fdsel, 0) == 3) { u32 n = g16(&f->fdsel, 1), lo = 0, hi = n; while (lo + 1 < hi) { u32 m = (lo + hi) / 2; if (g16(&f->fdsel, 3 + m * 3) <= (u32)gl) lo = m; else hi = m; } fd = g8(&f->fdsel, 3 + lo * 3 + 2); }
        SPAN d = idx_get(&f->fdarr, (int)fd); c.ls = priv_subrs(&f->cff, &d);
    }
    cs_run(&c, idx_get(&f->csidx, gl), 0); cs_end(&c);
}
float font_advance(FONT* f, int gl, int weight)
{
    float at = axis_at(f, weight), w = (float)adv_units(f, gl);
    if (at != 0 && !f->cff.n) { OUTLINE o = {0, 0, 0, 0}; tt_outline(f, gl, at, &o, 0, &w); if (o.p) free(o.p); }
    return w / (float)f->upm;
}

/* ------------------------------------------------------------ drawing: covered area, summed along each row */
typedef struct { float* a; int w, h; } ACC;
static void edge(ACC* A, float x0, float y0, float x1, float y1)
{
    float dir = 1; if (y0 == y1) return;
    if (y0 > y1) { float t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; dir = -1; }
    float dxdy = (x1 - x0) / (y1 - y0), x = x0; int ys = y0 > 0 ? (int)y0 : 0;
    if (y0 < 0) x -= y0 * dxdy;
    for (int y = ys; y < A->h && (float)y < y1; ++y)
    {
        float* row = A->a + y * (A->w + 2), top = y0 > (float)y ? y0 : (float)y, bot = y1 < (float)(y + 1) ? y1 : (float)(y + 1), dy = bot - top, xn = x + dxdy * dy, d = dy * dir, xa = x < xn ? x : xn, xb = x < xn ? xn : x;
        if (xa < 0) xa = 0;
        if (xb < 0) xb = 0;
        if (xa > (float)A->w) xa = (float)A->w;
        if (xb > (float)A->w) xb = (float)A->w;
        int i0 = (int)xa, i1 = (int)xb; if ((float)i1 < xb) ++i1;
        if (i1 <= i0 + 1) { float m = 0.5f * (xa + xb) - (float)i0; row[i0] += d - d * m; row[i0 + 1] += d * m; }
        else
        {
            float s = 1 / (xb - xa), f0 = xa - (float)i0, a0 = 0.5f * s * (1 - f0) * (1 - f0), f1 = xb - (float)i1 + 1, am = 0.5f * s * f1 * f1;
            row[i0] += d * a0;
            if (i1 == i0 + 2) row[i0 + 1] += d * (1 - a0 - am);
            else { float a1 = s * (1.5f - f0); row[i0 + 1] += d * (a1 - a0); for (int i = i0 + 2; i < i1 - 1; ++i) row[i] += d * s; { float a2 = a1 + (float)(i1 - i0 - 3) * s; row[i1 - 1] += d * (1 - a2 - am); } }
            row[i1] += d * am;
        }
        x = xn;
    }
}
static void quad(ACC* A, FPT a, float cx, float cy, FPT b)
{
    float dd = fabsf_(a.x - 2 * cx + b.x) + fabsf_(a.y - 2 * cy + b.y); int n = 1; while (n < 24 && dd > 0.6f * (float)(n * n)) ++n;
    float px = a.x, py = a.y;
    for (int i = 1; i <= n; ++i) { float t = (float)i / (float)n, u = 1 - t, x = u * u * a.x + 2 * u * t * cx + t * t * b.x, y = u * u * a.y + 2 * u * t * cy + t * t * b.y; edge(A, px, py, x, y); px = x; py = y; }
}
static void cubic(ACC* A, FPT a, FPT c, FPT d, FPT b)
{
    float dd = fabsf_(a.x - 2 * c.x + d.x) + fabsf_(a.y - 2 * c.y + d.y) + fabsf_(c.x - 2 * d.x + b.x) + fabsf_(c.y - 2 * d.y + b.y); int n = 1; while (n < 32 && dd > 0.35f * (float)(n * n)) ++n;
    float px = a.x, py = a.y;
    for (int i = 1; i <= n; ++i) { float t = (float)i / (float)n, u = 1 - t, x = u * u * u * a.x + 3 * u * u * t * c.x + 3 * u * t * t * d.x + t * t * t * b.x, y = u * u * u * a.y + 3 * u * u * t * c.y + 3 * u * t * t * d.y + t * t * t * b.y; edge(A, px, py, x, y); px = x; py = y; }
}
static void contours(ACC* A, const OUTLINE* o)
{
    for (int a = 0; a < o->n; )
    {
        int b = a; while (b < o->n - 1 && !o->p[b].end) ++b;
        const FPT* p = o->p + a; int n = b - a + 1; a = b + 1;
        if (n < 2) continue;
        if (o->p[b].on == 2 || p[0].on == 1)
        {
            FPT cur = p[0]; int i = 1;
            for (; i < n; )
            {
                if (p[i].on == 1) { edge(A, cur.x, cur.y, p[i].x, p[i].y); cur = p[i++]; }
                else if (p[i].on == 2) { if (i + 1 >= n) break; FPT e = i + 2 < n ? p[i + 2] : p[0]; cubic(A, cur, p[i], p[i + 1], e); cur = e; i += 3; }
                else { FPT nx = i + 1 < n ? p[i + 1] : p[0], e = nx; if (nx.on != 1) { e.x = (p[i].x + nx.x) / 2; e.y = (p[i].y + nx.y) / 2; } quad(A, cur, p[i].x, p[i].y, e); cur = e; i += nx.on == 1 ? 2 : 1; }
            }
            edge(A, cur.x, cur.y, p[0].x, p[0].y);
        }
        else
        {
            /* Starts with a point beside the line: begin half way */
            FPT s = p[n - 1], cur; if (s.on != 1) { s.x = (p[0].x + s.x) / 2; s.y = (p[0].y + s.y) / 2; }
            cur = s;
            for (int i = 0; i < n; )
            {
                if (p[i].on == 1) { edge(A, cur.x, cur.y, p[i].x, p[i].y); cur = p[i++]; continue; }
                FPT nx = i + 1 < n ? p[i + 1] : s, e = nx; if (i + 1 < n && nx.on != 1) { e.x = (p[i].x + nx.x) / 2; e.y = (p[i].y + nx.y) / 2; }
                quad(A, cur, p[i].x, p[i].y, e); cur = e; i += i + 1 < n && nx.on == 1 ? 2 : 1;
            }
            edge(A, cur.x, cur.y, s.x, s.y);
        }
    }
}
static float invsqrt(float v) { union { float f; u32 i; } u; u.f = v; u.i = 0x5F3759DF - (u.i >> 1); u.f *= 1.5f - 0.5f * v * u.f * u.f; u.f *= 1.5f - 0.5f * v * u.f * u.f; return u.f; }
/* Moves every point outwards: letters for which there is no bold font */
static void embolden(OUTLINE* o, float by)
{
    float area = 0; FPT* q = (FPT*)malloc(sizeof(FPT) * (unsigned)(o->n + 1));
    if (!q) return;
    memcpy(q, o->p, sizeof(FPT) * (unsigned)o->n);
    for (int a = 0; a < o->n; ) { int b = a; while (b < o->n - 1 && !q[b].end) ++b; for (int i = a; i <= b; ++i) { FPT s = q[i], t = q[i < b ? i + 1 : a]; area += s.x * t.y - t.x * s.y; } a = b + 1; }
    if (area < 0) by = -by;
    for (int a = 0; a < o->n; )
    {
        int b = a; while (b < o->n - 1 && !q[b].end) ++b;
        for (int i = a; i <= b; ++i)
        {
            FPT p = q[i > a ? i - 1 : b], n = q[i < b ? i + 1 : a]; float ax = q[i].x - p.x, ay = q[i].y - p.y, bx = n.x - q[i].x, by2 = n.y - q[i].y, la = ax * ax + ay * ay, lb = bx * bx + by2 * by2;
            if (la < 1e-6f || lb < 1e-6f) { if (la < 1e-6f) { ax = bx; ay = by2; la = lb; } else { bx = ax; by2 = ay; lb = la; } if (la < 1e-6f) continue; }
            la = invsqrt(la); lb = invsqrt(lb); ax *= la; ay *= la; bx *= lb; by2 *= lb;
            float nx = ay + by2, ny = -(ax + bx), d = 1 + ax * bx + ay * by2; if (d < 0.35f) d = 0.35f;
            o->p[i].x = q[i].x + nx / d * by; o->p[i].y = q[i].y + ny / d * by * 0.6f;
        }
        a = b + 1;
    }
    free(q);
}
static int one_glyph(FONT* f, int gl, float at, OUTLINE* o)
{
    o->n = 0; o->bad = 0;
    if (f->cff.n) cff_outline(f, gl, o); else tt_outline(f, gl, at, o, 0, 0);
    return o->n > 1 && !o->bad;
}
static void place(OUTLINE* o, const FONT* f, float size, float subx, float bold, int slant)
{
    float k = f->cff.n && f->cffScale > 0 ? size * f->cffScale : size / (float)f->upm;
    for (int i = 0; i < o->n; ++i) { float x = o->p[i].x * k, y = o->p[i].y * k; o->p[i].x = x + (slant ? y * 0.2126f : 0) + subx; o->p[i].y = -y; }
    if (bold > 0) embolden(o, bold * size * 0.5f);
}
static void bounds(const OUTLINE* o, float* b) { for (int i = 0; i < o->n; ++i) { float x = o->p[i].x, y = o->p[i].y; if (x < b[0]) b[0] = x; if (y < b[1]) b[1] = y; if (x > b[2]) b[2] = x; if (y > b[3]) b[3] = y; } }

int font_draw(FONT* f, int gl, float size, float subx, int weight, float bold, int slant, unsigned fg, FONT_BITMAP* out)
{
    OUTLINE o = {0, 0, 0, 0}; float at = axis_at(f, weight), b[4] = {1e9f, 1e9f, -1e9f, -1e9f}; int lay = -1, nlay = 0; ACC A;
    memset(out, 0, sizeof(*out));
    if (size < 1 || size > 600) return 0;
    if (f->colr.n && f->cpal.n)
    {
        u32 lo = 0, hi = g16(&f->colr, 2), bo = g32(&f->colr, 4);
        while (lo < hi) { u32 m = (lo + hi) / 2, e = bo + m * 6, g = g16(&f->colr, e); if (g == (u32)gl) { lay = (int)g16(&f->colr, e + 2); nlay = (int)g16(&f->colr, e + 4); break; } if (g < (u32)gl) lo = m + 1; else hi = m; }
    }
    u32 lr = g32(&f->colr, 8);
    if (nlay) { for (int i = 0; i < nlay; ++i) if (one_glyph(f, (int)g16(&f->colr, lr + (u32)(lay + i) * 4), at, &o)) { place(&o, f, size, subx, 0, slant); bounds(&o, b); } }
    else if (one_glyph(f, gl, at, &o)) { place(&o, f, size, subx, bold, slant); bounds(&o, b); }
    if (b[2] < b[0] || b[2] - b[0] > 4000 || b[3] - b[1] > 4000 || fabsf_(b[0]) > 20000 || fabsf_(b[1]) > 20000) { if (o.p) free(o.p); return 0; }
    int x0 = ifloor(b[0]), y0 = ifloor(b[1]), w = ifloor(b[2]) + 1 - x0, h = ifloor(b[3]) + 1 - y0;
    A.w = w; A.h = h; A.a = (float*)malloc(sizeof(float) * (unsigned)((w + 2) * h)); out->px = (u8*)malloc((unsigned)(w * h) * (nlay ? 4U : 1U));
    if (!A.a || !out->px) { if (A.a) free(A.a); if (out->px) free(out->px); out->px = 0; if (o.p) free(o.p); return 0; }
    out->w = w; out->h = h; out->x = x0; out->y = y0; out->color = nlay > 0;
    if (nlay) memset(out->px, 0, (unsigned)(w * h) * 4U);
    for (int i = 0; i < (nlay ? nlay : 1); ++i)
    {
        u32 c = 0xFF000000;
        if (nlay)
        {
            u32 rec = lr + (u32)(lay + i) * 4, pi = g16(&f->colr, rec + 2);
            if (!one_glyph(f, (int)g16(&f->colr, rec), at, &o)) continue;
            place(&o, f, size, subx, 0, slant);
            c = pi == 0xFFFF ? fg : 0; if (pi != 0xFFFF) { u32 q = g32(&f->cpal, 8) + (g16(&f->cpal, 12) + pi) * 4; c = g8(&f->cpal, q + 3) << 24 | g8(&f->cpal, q + 2) << 16 | g8(&f->cpal, q + 1) << 8 | g8(&f->cpal, q); }
        }
        for (int k = 0; k < o.n; ++k) { o.p[k].x -= (float)x0; o.p[k].y -= (float)y0; }
        memset(A.a, 0, sizeof(float) * (unsigned)((w + 2) * h));
        contours(&A, &o);
        for (int y = 0; y < h; ++y)
        {
            float s = 0, *r = A.a + y * (w + 2);
            for (int x = 0; x < w; ++x)
            {
                s += r[x]; float v = fabsf_(s); int a = v >= 1 ? 255 : (int)(v * 255 + 0.5f);
                if (!nlay) out->px[y * w + x] = (u8)a;
                else if (a)
                {
                    u8* d = out->px + (y * w + x) * 4; u32 ca = (c >> 24) * (u32)a / 255, inv = 255 - ca;
                    d[0] = (u8)((c & 255) * ca / 255 + d[0] * inv / 255); d[1] = (u8)((c >> 8 & 255) * ca / 255 + d[1] * inv / 255); d[2] = (u8)((c >> 16 & 255) * ca / 255 + d[2] * inv / 255); d[3] = (u8)(ca + d[3] * inv / 255);
                }
            }
        }
    }
    free(A.a); if (o.p) free(o.p);
    return 1;
}
