// Drawing of triangles. The calling thread only prepares vertices; the pixels are drawn later by all processor
// cores together (gpu_flush), each core taking the next band of BAND lines.
API void* STD CreateThread(void*, u32, void*, void*, u32, u32*);
API void* STD CreateEventA(void*, BOOL, BOOL, const char*);
API BOOL  STD SetEvent(void*);
API u32   STD WaitForSingleObject(void*, u32);
API BOOL  STD CloseHandle(void*);

#define BAND      32
#define MAX_ATTR  12
#define MAX_TRIS  65536
#define MAX_CMDS  1024
#define VTX_BYTES (24u << 20)
#define MAX_THREADS 16

typedef struct { float x, y, z, rw; float cx, cy, cz, cw; float a[1][4]; } VTX;     // screen, clip space, attributes
typedef struct { u8* bits; u32 pitch, fmt; int w, h; PICTURE* pic; int face, level; } TARGET;
typedef struct { u8 op[2], arg[2][3], result; float constant[4]; } STAGE;
typedef struct { u8 func, fail, zfail, pass; } STENCIL;

typedef struct {
    TARGET  rt[4];
    u8*     z;
    u32     zpitch;
    PICTURE* zpic;
    int     x0, y0, x1, y1;
    u32     clear, clearColor, clearZS;         // clear: 1 color, 2 depth, 4 stencil
    SHADER* ps;                                 // NULL: texture stages
    int     nattr, nstage;
    u8      areg[MAX_ATTR];                     // shader register of each attribute; 255: fog
    u32     vsize;                              // bytes of a vertex
    u32     flat;                               // attributes with one value for the triangle
    u8      zfunc, zwrite, afunc, stencil, twoSided, smask, swmask, sref, quiet;       // zfunc 0: no test. quiet: its points are not counted
    STENCIL st[2];
    u8      blend, src, dst, bop, asrc, adst, abop, srgb, wmask[4];
    u8      fog, fogTable, specular, zfuncEarly;
    float   aref, fogStart, fogEnd, fogDensity, fogColor[3], bias, slope;
    float   factor[4], tfactor[4];
    STAGE   stage[8];
    SAMPLER samp[16];
    u32     bem[48];
    float   c[32][4];
} CMD;

typedef struct { VTX *v[3]; u16 cmd; short y0, y1; u8 back; } TRI;       // v[0] NULL: clear

typedef struct __attribute__((aligned(16))) { SHCTX x; TEXTHREAD th; BLOCK cache[BLOCKS]; u32 visible; void* go; void* done; } WORKER;

static struct {
    TRI*  tri;  int ntri;
    CMD*  cmd;  int ncmd;
    u8*   vtx;  u32 used;
    WORKER* w[MAX_THREADS];
    int   threads;
    volatile int band, bandEnd;
    int   y0, y1, first, last;      // lines and triangles for the threads
    u32   visible, tris, flushes;
} g;

static __m128 blend_factor(int f, int alpha, const __m128* s, const __m128* d, int k, const CMD* c, __m128 one)
{
    __m128 r;
    switch (f)
    {
        case 1: return _mm_setzero_ps();
        case 3: return s[k];
        case 4: return _mm_sub_ps(one, s[k]);
        case 5: return s[3];
        case 6: return _mm_sub_ps(one, s[3]);
        case 7: return d[3];
        case 8: return _mm_sub_ps(one, d[3]);
        case 9: return d[k];
        case 10: return _mm_sub_ps(one, d[k]);
        case 11: r = _mm_min_ps(s[3], _mm_sub_ps(one, d[3])); return alpha ? one : r;
        case 14: return _mm_set1_ps(c->factor[k]);
        case 15: return _mm_set1_ps(1.0f - c->factor[k]);
    }
    return one;
}
static __m128 blend_op(int op, __m128 s, __m128 sf, __m128 d, __m128 df)
{
    switch (op)
    {
        case 2: return _mm_sub_ps(_mm_mul_ps(s, sf), _mm_mul_ps(d, df));
        case 3: return _mm_sub_ps(_mm_mul_ps(d, df), _mm_mul_ps(s, sf));
        case 4: return _mm_min_ps(s, d);
        case 5: return _mm_max_ps(s, d);
    }
    return _mm_add_ps(_mm_mul_ps(s, sf), _mm_mul_ps(d, df));
}
static __m128 v_test(int f, __m128 a, __m128 b)       // the comparisons of Direct3D: 1 never .. 8 always
{
    switch (f)
    {
        case 1: return _mm_setzero_ps();
        case 2: return _mm_cmplt_ps(a, b);
        case 3: return _mm_cmpeq_ps(a, b);
        case 4: return _mm_cmple_ps(a, b);
        case 5: return _mm_cmpgt_ps(a, b);
        case 6: return _mm_cmpneq_ps(a, b);
        case 7: return _mm_cmpge_ps(a, b);
    }
    return _mm_castsi128_ps(_mm_set1_epi32(-1));
}
static u32 st_op(int op, u32 v, u32 ref)
{
    switch (op)
    {
        case 2: return 0;
        case 3: return ref;
        case 4: return v < 255 ? v + 1 : v;
        case 5: return v ? v - 1 : 0;
        case 6: return ~v & 255;
        case 7: return (v + 1) & 255;
        case 8: return (v - 1) & 255;
    }
    return v;
}

// The texture stages of the fixed pipeline; the result goes to R_OUT
static __m128 st_arg(SHCTX* x, const CMD* c, int arg, int stage, int k, const __m128* cur, const __m128* tmp)
{
    __m128 v; const __m128* r = NULL; const float* f = c->tfactor;
    switch (arg & 15)
    {
        case 0: r = x->r[R_IN]; break;
        case 1: r = cur; break;
        case 2: r = x->r[R_TEMP + 8 + stage]; break;
        case 4: r = x->r[R_IN + 1]; break;
        case 5: r = tmp; break;
        case 6: f = c->stage[stage].constant; break;
    }
    if (arg & 0x20) k = 3;
    v = r ? r[k] : _mm_set1_ps(f[k]);
    return (arg & 0x10) ? _mm_sub_ps(x->one, v) : v;
}
static void ff_shade(SHCTX* x, const CMD* c)
{
    __m128 cur[4], tmp[4], one = x->one, half = x->half, z = _mm_setzero_ps();
    int i, k, bump = 0;
    for (k = 0; k < 4; k++) { cur[k] = x->r[R_IN][k]; tmp[k] = z; }
    for (i = 0; i < c->nstage; i++)
    {
        const STAGE* s = &c->stage[i];
        __m128 n[4], *t = x->r[R_TEMP + 8 + i];
        if (c->samp[i].pic)
        {
            for (k = 0; k < 4; k++) x->r[R_TMP][k] = x->r[R_TEX + i][k];
            if (bump)
            {
                for (k = 0; k < 4; k++) x->r[R_TMP + 1][k] = x->r[R_TEMP + 7 + i][k];
                hp_bem(x, (u32)(i - 1) | 0x200u);
            }
            hp_tex(x, (u32)i | 0x800u);
            for (k = 0; k < 4; k++) t[k] = x->r[R_TMP + 1][k];
            if (bump == 2)
            {
                __m128 l = _mm_add_ps(_mm_mul_ps(x->r[R_TEMP + 7 + i][2], _mm_set1_ps(*(const float*)&c->bem[(i - 1) * 6 + 4])), _mm_set1_ps(*(const float*)&c->bem[(i - 1) * 6 + 5]));
                for (k = 0; k < 3; k++) t[k] = _mm_mul_ps(t[k], l);
            }
        }
        else { t[0] = t[1] = t[2] = t[3] = one; }
        bump = s->op[0] == 22 ? 1 : s->op[0] == 23 ? 2 : 0;
        for (k = 0; k < 4; k++)
        {
            int al = k == 3, op = s->op[al];
            const u8* g3 = s->arg[al];
            __m128 a, b, d, v;
            if (op <= 1 || op == 22 || op == 23) { n[k] = cur[k]; continue; }
            if (al && s->op[0] == 24) { n[3] = n[0]; continue; }
            a = st_arg(x, c, g3[1], i, k, cur, tmp); b = st_arg(x, c, g3[2], i, k, cur, tmp);
            switch (op)
            {
                case 2: v = a; break;
                case 3: v = b; break;
                case 5: v = _mm_mul_ps(a, b); v = _mm_add_ps(v, v); break;
                case 6: v = _mm_mul_ps(_mm_mul_ps(a, b), x->four); break;
                case 7: v = _mm_add_ps(a, b); break;
                case 8: v = _mm_sub_ps(_mm_add_ps(a, b), half); break;
                case 9: v = _mm_sub_ps(_mm_add_ps(a, b), half); v = _mm_add_ps(v, v); break;
                case 10: v = _mm_sub_ps(a, b); break;
                case 11: v = _mm_sub_ps(_mm_add_ps(a, b), _mm_mul_ps(a, b)); break;
                case 12: case 13: case 14: case 16:
                    d = op == 12 ? x->r[R_IN][3] : op == 13 ? t[3] : op == 14 ? _mm_set1_ps(c->tfactor[3]) : cur[3];
                    v = _mm_add_ps(_mm_mul_ps(_mm_sub_ps(a, b), d), b); break;
                case 15: v = _mm_add_ps(a, _mm_mul_ps(b, _mm_sub_ps(one, t[3]))); break;
                case 18: v = _mm_add_ps(a, _mm_mul_ps(b, st_arg(x, c, g3[1] | 0x20, i, k, cur, tmp))); break;
                case 19: v = _mm_add_ps(_mm_mul_ps(a, b), st_arg(x, c, g3[1] | 0x20, i, k, cur, tmp)); break;
                case 20: v = _mm_add_ps(a, _mm_mul_ps(b, _mm_sub_ps(one, st_arg(x, c, g3[1] | 0x20, i, k, cur, tmp)))); break;
                case 21: v = _mm_add_ps(_mm_mul_ps(_mm_sub_ps(one, a), b), st_arg(x, c, g3[1] | 0x20, i, k, cur, tmp)); break;
                case 24:
                {
                    int j;
                    v = z;
                    for (j = 0; j < 3; j++)
                        v = _mm_add_ps(v, _mm_mul_ps(_mm_sub_ps(st_arg(x, c, g3[1], i, j, cur, tmp), half), _mm_sub_ps(st_arg(x, c, g3[2], i, j, cur, tmp), half)));
                    v = _mm_mul_ps(v, x->four);
                    break;
                }
                case 25: v = _mm_add_ps(st_arg(x, c, g3[0], i, k, cur, tmp), _mm_mul_ps(a, b)); break;
                case 26: d = st_arg(x, c, g3[0], i, k, cur, tmp); v = _mm_add_ps(_mm_mul_ps(_mm_sub_ps(a, b), d), b); break;
                default: v = _mm_mul_ps(a, b); break;       // 4 modulate
            }
            n[k] = _mm_min_ps(_mm_max_ps(v, z), one);
        }
        for (k = 0; k < 4; k++) if (s->result == 5) tmp[k] = n[k]; else cur[k] = n[k];
    }
    if (c->specular) for (k = 0; k < 3; k++) cur[k] = _mm_min_ps(_mm_add_ps(cur[k], x->r[R_IN + 1][k]), one);
    for (k = 0; k < 4; k++) x->r[R_OUT][k] = cur[k];
}

typedef struct { float v, dx, dy; } PLANE;
#define PL(p) _mm_add_ps(_mm_add_ps(_mm_set1_ps((p).v), _mm_mul_ps(_mm_set1_ps((p).dx), qx)), _mm_mul_ps(_mm_set1_ps((p).dy), qy))

static void draw_tri(WORKER* w, const CMD* c, const TRI* t, int by0, int by1)
{
    const VTX *v0 = t->v[0], *v1 = t->v[1], *v2 = t->v[2], *a = v0, *b = v1, *d = v2, *s;
    SHCTX* x = &w->x;
    PLANE pz, pw, pa[MAX_ATTR][4];
    int i, k, y, yy;
    if (b->y < a->y) { s = a; a = b; b = s; }
    if (d->y < a->y) { s = a; a = d; d = s; }
    if (d->y < b->y) { s = b; b = d; d = s; }
    // a top, b middle, d bottom. Points with the same y: the sides are still found from the same two points
    double area = ((double)v1->x - v0->x) * ((double)v2->y - v0->y) - ((double)v2->x - v0->x) * ((double)v1->y - v0->y);
    float ia = (float)(1.0 / area);
    float ex1 = (v1->x - v0->x) * ia, ey1 = (v1->y - v0->y) * ia, ex2 = (v2->x - v0->x) * ia, ey2 = (v2->y - v0->y) * ia;
#define SETUP(p, A0, A1, A2) { float q0 = (A0), q1 = (A1) - q0, q2 = (A2) - q0; (p).v = q0; (p).dx = q1 * ey2 - q2 * ey1; (p).dy = q2 * ex1 - q1 * ex2; }
    SETUP(pz, v0->z, v1->z, v2->z);
    SETUP(pw, v0->rw, v1->rw, v2->rw);
    if (c->bias != 0 || c->slope != 0) { float m = fabs_(pz.dx), n = fabs_(pz.dy); pz.v += c->bias + c->slope * (m > n ? m : n); }
    for (i = 0; i < c->nattr; i++)
        for (k = 0; k < 4; k++)
        {
            if ((c->flat >> i) & 1) SETUP(pa[i][k], v0->a[i][k] * v0->rw, v0->a[i][k] * v1->rw, v0->a[i][k] * v2->rw)
            else SETUP(pa[i][k], v0->a[i][k] * v0->rw, v1->a[i][k] * v1->rw, v2->a[i][k] * v2->rw)
        }
    double sl = ((double)d->x - a->x) / ((double)d->y - a->y);
    double s1 = b->y > a->y ? ((double)b->x - a->x) / ((double)b->y - a->y) : 0, s2 = d->y > b->y ? ((double)d->x - b->x) / ((double)d->y - b->y) : 0;
    int midRight = a->x + sl * ((double)b->y - a->y) < b->x;
    int top = t->y0 > by0 ? t->y0 : by0, bot = t->y1 < by1 ? t->y1 : by1;
    const __m128i m24 = _mm_set1_epi32(0xFFFFFF);
    const __m128 zscale = _mm_set1_ps(16777215.0f), zero = _mm_setzero_ps(), one = x->one;
    int late = !c->ps ? c->afunc != 0 : (c->afunc || c->ps->usesKill || c->ps->usesDepth);
    (void)late;
    for (y = top & ~1; y < bot; y += 2)
    {
        int xs[2], xe[2], mn = 0x7FFFFFFF, mx = -0x7FFFFFFF;
        for (i = 0; i < 2; i++)
        {
            yy = y + i; xs[i] = xe[i] = 0;
            if (yy < top || yy >= bot) continue;
            double l = a->x + sl * ((double)yy - a->y), r = (float)yy < b->y ? a->x + s1 * ((double)yy - a->y) : b->x + s2 * ((double)yy - b->y);
            if (!midRight) { double q = l; l = r; r = q; }
            int il = (int)l, ir = (int)r;
            if ((double)il < l) il++;
            if ((double)ir < r) ir++;
            if (il < c->x0) il = c->x0;
            if (ir > c->x1) ir = c->x1;
            if (il >= ir) continue;
            xs[i] = il; xe[i] = ir;
            if (il < mn) mn = il;
            if (ir > mx) mx = ir;
        }
        if (mn >= mx) continue;
        const __m128 qy = _mm_sub_ps(_mm_setr_ps((float)y, (float)y, (float)(y + 1), (float)(y + 1)), _mm_set1_ps(v0->y));
        for (int px = mn & ~1; px < mx; px += 2)
        {
            int mask = (px >= xs[0] && px < xe[0]) | (px + 1 >= xs[0] && px + 1 < xe[0]) << 1 | (px >= xs[1] && px < xe[1]) << 2 | (px + 1 >= xs[1] && px + 1 < xe[1]) << 3;
            if (!mask) continue;
            const __m128 qx = _mm_sub_ps(_mm_setr_ps((float)px, (float)(px + 1), (float)px, (float)(px + 1)), _mm_set1_ps(v0->x));
            __m128 z = _mm_min_ps(_mm_max_ps(PL(pz), zero), one);
            __m128i zo = _mm_setzero_si128(), zi = zo;
            u32 *z0 = NULL, *z1 = NULL;
            int zpass = 15;
            if (c->zfunc || c->stencil)
            {
                z0 = (u32*)(c->z + (u32)y * c->zpitch) + px; z1 = (u32*)((u8*)z0 + c->zpitch);
                zo = _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)z0), _mm_loadl_epi64((const __m128i*)z1));
                zi = _mm_cvtps_epi32(_mm_mul_ps(z, zscale));
                if (c->zfunc)
                {
                    zpass = _mm_movemask_ps(v_test(c->zfunc, _mm_cvtepi32_ps(zi), _mm_cvtepi32_ps(_mm_srli_epi32(zo, 8))));
                    if (!c->stencil && !(c->ps && c->ps->usesDepth) && !(mask &= zpass)) continue;
                }
            }
            __m128 W = _mm_div_ps(one, PL(pw)), fog = one;
            for (i = 0; i < c->nattr; i++)
            {
                if (c->areg[i] == 255) { fog = _mm_mul_ps(PL(pa[i][0]), W); continue; }
                __m128* r = x->r[c->areg[i]];
                r[0] = _mm_mul_ps(PL(pa[i][0]), W); r[1] = _mm_mul_ps(PL(pa[i][1]), W); r[2] = _mm_mul_ps(PL(pa[i][2]), W); r[3] = _mm_mul_ps(PL(pa[i][3]), W);
            }
            __m128* o = x->r[R_OUT];
            if (c->ps)
            {
                x->kill = zero;
                c->ps->code(x);
                if (c->ps->usesKill && !(mask &= ~_mm_movemask_ps(x->kill))) continue;
                if (c->ps->usesDepth && z0)
                {
                    zi = _mm_cvtps_epi32(_mm_mul_ps(_mm_min_ps(_mm_max_ps(x->r[R_OUT + 4][0], zero), one), zscale));
                    if (c->zfunc) zpass = _mm_movemask_ps(v_test(c->zfunc, _mm_cvtepi32_ps(zi), _mm_cvtepi32_ps(_mm_srli_epi32(zo, 8))));
                    if (!c->stencil && !(mask &= zpass)) continue;
                }
            }
            else ff_shade(x, c);
            if (c->afunc && !(mask &= _mm_movemask_ps(v_test(c->afunc, o[3], _mm_set1_ps(c->aref))))) continue;
            if (z0)
            {
                if (c->stencil)
                {
                    const STENCIL* st = &c->st[c->twoSided && t->back];
                    u32 zv[4] __attribute__((aligned(16))), nz[4] __attribute__((aligned(16)));
                    int pass = 0;
                    _mm_store_si128((__m128i*)zv, zo); _mm_store_si128((__m128i*)nz, zi);
                    for (i = 0; i < 4; i++)
                    {
                        if (!((mask >> i) & 1)) continue;
                        u32 old = zv[i] & 255, r = c->sref & c->smask, q = old & c->smask, n;
                        int ok = st->func == 8 || (st->func == 2 && r < q) || (st->func == 3 && r == q) || (st->func == 4 && r <= q) || (st->func == 5 && r > q) || (st->func == 6 && r != q) || (st->func == 7 && r >= q);
                        int zok = (zpass >> i) & 1;
                        n = st_op(!ok ? st->fail : zok ? st->pass : st->zfail, old, c->sref);
                        n = (old & ~(u32)c->swmask) | (n & c->swmask);
                        zv[i] = (zv[i] & 0xFFFFFF00u) | n;
                        if (ok && zok) { pass |= 1 << i; if (c->zwrite) zv[i] = (nz[i] << 8) | n; }
                    }
                    if (mask & 1) z0[0] = zv[0];
                    if (mask & 2) z0[1] = zv[1];
                    if (mask & 4) z1[0] = zv[2];
                    if (mask & 8) z1[1] = zv[3];
                    if (!(mask = pass)) continue;
                }
                else if (c->zwrite)
                {
                    __m128i n = _mm_or_si128(_mm_slli_epi32(_mm_and_si128(zi, m24), 8), _mm_and_si128(zo, _mm_set1_epi32(255)));
                    __m128i mm = _mm_cmpeq_epi32(_mm_and_si128(_mm_set1_epi32(mask), _mm_setr_epi32(1, 2, 4, 8)), _mm_setzero_si128());
                    n = _mm_or_si128(_mm_andnot_si128(mm, n), _mm_and_si128(mm, zo));
                    _mm_storel_epi64((__m128i*)z0, n); _mm_storel_epi64((__m128i*)z1, _mm_srli_si128(n, 8));
                }
            }
            for (i = c->quiet ? 0 : mask; i; i &= i - 1) w->visible++;
            if (c->fog)
            {
                if (c->fogTable)
                {
                    __m128 q = c->fogTable > 3 ? W : z;
                    int m = c->fogTable & 3;
                    if (m == 3) fog = _mm_mul_ps(_mm_sub_ps(_mm_set1_ps(c->fogEnd), q), _mm_set1_ps(1.0f / (c->fogEnd - c->fogStart != 0 ? c->fogEnd - c->fogStart : 1e-6f)));
                    else { q = _mm_mul_ps(q, _mm_set1_ps(c->fogDensity)); if (m == 2) q = _mm_mul_ps(q, q); fog = v_exp2(_mm_mul_ps(q, _mm_set1_ps(-1.44269504f))); }
                }
                fog = _mm_min_ps(_mm_max_ps(fog, zero), one);
                for (k = 0; k < 3; k++) { __m128 fc = _mm_set1_ps(c->fogColor[k]); o[k] = _mm_add_ps(_mm_mul_ps(_mm_sub_ps(o[k], fc), fog), fc); }
            }
            for (int n = 0; n < 4; n++)
            {
                const TARGET* rt = &c->rt[n];
                __m128 S[4], D[4];
                int wm = c->wmask[n], fast = rt->fmt == F_ARGB || rt->fmt == F_XRGB;
                if (!rt->bits || !wm) continue;
                o = x->r[R_OUT + n];
                u8 *p0, *p1;
                __m128i old = _mm_setzero_si128();
                if (fast)
                {
                    p0 = rt->bits + (u32)y * rt->pitch + (u32)px * 4; p1 = p0 + rt->pitch;
                    if (mask != 15 || wm != 15 || c->blend) old = _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)p0), _mm_loadl_epi64((const __m128i*)p1));
                    if (c->blend)
                    {
                        const __m128i ff = _mm_set1_epi32(255); const __m128 q = _mm_set1_ps(1 / 255.0f);
                        D[0] = _mm_mul_ps(_mm_cvtepi32_ps(_mm_and_si128(_mm_srli_epi32(old, 16), ff)), q);
                        D[1] = _mm_mul_ps(_mm_cvtepi32_ps(_mm_and_si128(_mm_srli_epi32(old, 8), ff)), q);
                        D[2] = _mm_mul_ps(_mm_cvtepi32_ps(_mm_and_si128(old, ff)), q);
                        D[3] = rt->fmt == F_XRGB ? one : _mm_mul_ps(_mm_cvtepi32_ps(_mm_srli_epi32(old, 24)), q);
                    }
                }
                else
                {
                    int bp = fmt_bytes(rt->fmt);
                    p0 = rt->bits + (u32)y * rt->pitch + (u32)(px * bp); p1 = p0 + rt->pitch;
                    if (wm != 15 || c->blend)
                    {
                        D[0] = px_getf(rt->fmt, p0); D[1] = px_getf(rt->fmt, p0 + bp); D[2] = px_getf(rt->fmt, p1); D[3] = px_getf(rt->fmt, p1 + bp);
                        _MM_TRANSPOSE4_PS(D[0], D[1], D[2], D[3]);
                    }
                }
                for (k = 0; k < 4; k++) S[k] = o[k];
                if (c->srgb) for (k = 0; k < 3; k++) S[k] = _mm_and_ps(_mm_cmpgt_ps(S[k], zero), v_exp2(_mm_mul_ps(v_log2(S[k]), _mm_set1_ps(1 / 2.2f))));
                if (fast || c->rt[n].fmt < F_R16F) for (k = 0; k < 4; k++) S[k] = _mm_min_ps(_mm_max_ps(S[k], zero), one);
                if (c->blend)
                {
                    __m128 R[4];
                    for (k = 0; k < 3; k++) R[k] = blend_op(c->bop, S[k], blend_factor(c->src, 0, S, D, k, c, one), D[k], blend_factor(c->dst, 0, S, D, k, c, one));
                    R[3] = blend_op(c->abop, S[3], blend_factor(c->asrc, 1, S, D, 3, c, one), D[3], blend_factor(c->adst, 1, S, D, 3, c, one));
                    for (k = 0; k < 4; k++) S[k] = R[k];
                }
                if (fast)
                {
                    const __m128 q = _mm_set1_ps(255.0f);
                    __m128i r = _mm_packs_epi32(_mm_cvtps_epi32(_mm_mul_ps(S[2], q)), _mm_cvtps_epi32(_mm_mul_ps(S[0], q)));
                    __m128i h = _mm_packs_epi32(_mm_cvtps_epi32(_mm_mul_ps(S[1], q)), _mm_cvtps_epi32(_mm_mul_ps(S[3], q)));
                    r = _mm_packus_epi16(r, h);                                     // bbbb rrrr gggg aaaa
                    h = _mm_unpackhi_epi64(r, r);                                   // gggg aaaa
                    r = _mm_unpacklo_epi8(r, h);                                    // bgbgbgbg rarararara
                    r = _mm_unpacklo_epi16(r, _mm_unpackhi_epi64(r, r));
                    if (mask != 15 || wm != 15)
                    {
                        __m128i mm = _mm_cmpeq_epi32(_mm_and_si128(_mm_set1_epi32(mask), _mm_setr_epi32(1, 2, 4, 8)), _mm_setzero_si128());
                        u32 keep = ((wm & 1) ? 0 : 0xFF0000u) | ((wm & 2) ? 0 : 0xFF00u) | ((wm & 4) ? 0 : 0xFFu) | ((wm & 8) ? 0 : 0xFF000000u);
                        mm = _mm_or_si128(mm, _mm_set1_epi32((int)keep));
                        r = _mm_or_si128(_mm_andnot_si128(mm, r), _mm_and_si128(mm, old));
                    }
                    _mm_storel_epi64((__m128i*)p0, r); _mm_storel_epi64((__m128i*)p1, _mm_srli_si128(r, 8));
                }
                else
                {
                    int bp = fmt_bytes(rt->fmt);
                    float f[4][4] __attribute__((aligned(16)));
                    for (k = 0; k < 4; k++) if (!((wm >> k) & 1)) S[k] = D[k];
                    _MM_TRANSPOSE4_PS(S[0], S[1], S[2], S[3]);
                    for (k = 0; k < 4; k++) if ((mask >> k) & 1) { _mm_store_ps(f[k], S[k]); px_put(rt->fmt, (k & 2 ? p1 : p0) + (k & 1) * bp, f[k]); }
                }
            }
        }
    }
}

static void draw_clear(const CMD* c, int y0, int y1)
{
    int y, i;
    if (c->y0 > y0) y0 = c->y0;
    if (c->y1 < y1) y1 = c->y1;
    if (c->x0 >= c->x1) return;
    for (y = y0; y < y1; y++)
    {
        u32 n = (u32)(c->x1 - c->x0);
        if ((c->clear & 1) && c->rt[0].bits)
        {
            const TARGET* t = &c->rt[0];
            u32 bp = (u32)fmt_bytes(t->fmt); u8* p = t->bits + (u32)y * t->pitch + (u32)c->x0 * bp;
            if (t->fmt == F_ARGB || t->fmt == F_XRGB) { void* d = p; u32 k = n; __asm__ volatile("rep stosl" : "+D"(d), "+c"(k) : "a"(c->clearColor) : "memory"); }
            else
            {
                u32 v = c->clearColor;
                float f[4] = { ((v >> 16) & 255) / 255.0f, ((v >> 8) & 255) / 255.0f, (v & 255) / 255.0f, (v >> 24) / 255.0f };
                for (i = 0; i < (int)n; i++, p += bp) px_put(t->fmt, p, f);
            }
        }
        if ((c->clear & 6) && c->z)
        {
            u32* p = (u32*)(c->z + (u32)y * c->zpitch) + c->x0;
            if ((c->clear & 6) == 6) { void* d = p; u32 k = n; __asm__ volatile("rep stosl" : "+D"(d), "+c"(k) : "a"(c->clearZS) : "memory"); }
            else { u32 m = (c->clear & 2) ? 0xFFFFFF00u : 255u; for (i = 0; i < (int)n; i++) p[i] = (p[i] & ~m) | (c->clearZS & m); }
        }
    }
}

static void gpu_work(WORKER* w)
{
    int b;
    while ((b = __sync_fetch_and_add(&g.band, 1)) < g.bandEnd)
    {
        int y0 = b * BAND, y1 = y0 + BAND, i, cur = -1;
        const CMD* c = NULL;
        for (i = g.first; i < g.last; i++)
        {
            const TRI* t = &g.tri[i];
            if (t->y0 >= y1 || t->y1 <= y0) continue;
            if (t->cmd != cur)
            {
                cur = t->cmd; c = &g.cmd[cur];
                if (!c->clear)
                {
                    if (c->ps) memcpy(w->x.c, c->c, sizeof(c->c));
                    w->th.samp = c->samp; w->x.stage = c->bem;
                    w->x.r[R_IN][0] = w->x.r[R_IN][1] = w->x.r[R_IN][2] = w->x.r[R_IN][3] = w->x.one;
                    memset(w->x.r[R_IN + 1], 0, 64);
                    memset(w->x.r[R_TEX], 0, 8 * 64);
                }
            }
            if (!t->v[0]) draw_clear(c, y0, y1); else draw_tri(w, c, t, y0, y1);
        }
    }
}
static u32 STD __attribute__((force_align_arg_pointer)) gpu_thread(void* p)
{
    WORKER* w = (WORKER*)p;
    for (;;)
    {
        WaitForSingleObject(w->go, 0xFFFFFFFFu);
        gpu_work(w);
        SetEvent(w->done);
    }
    return 0;
}
static BOOL gpu_init(int threads)
{
    int i;
    if (g.tri) return 1;
    g.tri = (TRI*)mem_new(MAX_TRIS * sizeof(TRI));
    g.cmd = (CMD*)mem_new(MAX_CMDS * sizeof(CMD));
    g.vtx = (u8*)mem_new(VTX_BYTES);
    if (!g.tri || !g.cmd || !g.vtx) return 0;
    if (threads > MAX_THREADS) threads = MAX_THREADS;
    for (i = 0; i < threads || i == 0; i++)
    {
        WORKER* w = (WORKER*)mem_new(sizeof(WORKER));
        if (!w) break;
        sh_context(&w->x);
        w->x.user = &w->th; w->th.cache = w->cache;
        g.w[i] = w;
        if (i)
        {
            w->go = CreateEventA(NULL, 0, 0, NULL); w->done = CreateEventA(NULL, 0, 0, NULL);
            void* h = CreateThread(NULL, 65536, (void*)gpu_thread, w, 0, NULL);
            if (!w->go || !w->done || !h) break;
            CloseHandle(h);
        }
    }
    g.threads = i ? i : 1;
    g.y0 = 0x7FFF; g.y1 = 0;
    return g.w[0] != NULL;
}
static void* gpu_vtx(u32 bytes)
{
    void* p = g.vtx + g.used;
    if (g.used + bytes > VTX_BYTES) return NULL;
    g.used += (bytes + 15) & ~15u;
    return p;
}
static void gpu_run(int y0, int y1)
{
    int i, n;
    g.band = y0 / BAND; g.bandEnd = (y1 + BAND - 1) / BAND;
    n = g.bandEnd - g.band;
    if (n > g.threads) n = g.threads;
    for (i = 1; i < n; i++) SetEvent(g.w[i]->go);
    gpu_work(g.w[0]);
    for (i = 1; i < n; i++) WaitForSingleObject(g.w[i]->done, 0xFFFFFFFFu);
    for (i = 0; i < g.threads; i++) { g.visible += g.w[i]->visible; g.w[i]->visible = 0; }
}
static void gpu_cpu(TRI* t, int n)
{
    int i, y0 = 0x7FFF, y1 = 0;
    for (i = 0; i < n; i++) { if (t[i].y0 < y0) y0 = t[i].y0; if (t[i].y1 > y1) y1 = t[i].y1; }
    g.first = (int)(t - g.tri); g.last = g.first + n;
    if (y0 < y1) gpu_run(y0, y1);
}
#include "d3d9_eu.h"
#include "d3d9_gen9.h"
static void gpu_flush(void)
{
    if (g.ntri)
    {
        if (!g9.on) { g.first = 0; g.last = g.ntri; gpu_run(g.y0, g.y1); } else g9_flush();
        g.tris += (u32)g.ntri; g.flushes++;
    }
    g.ntri = 0; g.ncmd = 0; g.used = 0; g.y0 = 0x7FFF; g.y1 = 0;
}
static void gpu_push(VTX* a, VTX* b, VTX* c, int y0, int y1, int back)
{
    TRI* t = &g.tri[g.ntri++];
    t->v[0] = a; t->v[1] = b; t->v[2] = c; t->cmd = (u16)(g.ncmd - 1); t->y0 = (short)y0; t->y1 = (short)y1; t->back = (u8)back;
    if (y0 < g.y0) g.y0 = y0;
    if (y1 > g.y1) g.y1 = y1;
}
static int fceil(float x) { int i = (int)x; return (float)i < x ? i + 1 : i; }
// cull: 1 none, 2 clockwise, 3 counterclockwise
static void gpu_tri(VTX* a, VTX* b, VTX* d, int cull)
{
    const CMD* c = &g.cmd[g.ncmd - 1];
    double area = ((double)b->x - a->x) * ((double)d->y - a->y) - ((double)d->x - a->x) * ((double)b->y - a->y);
    float mn = a->y, mx = a->y, l = a->x, r = a->x;
    int y0, y1;
    if (!(area > 1e-7 || area < -1e-7)) return;
    if ((cull == 2 && area > 0) || (cull == 3 && area < 0)) return;
    if (b->y < mn) mn = b->y;
    if (b->y > mx) mx = b->y;
    if (d->y < mn) mn = d->y;
    if (d->y > mx) mx = d->y;
    if (b->x < l) l = b->x;
    if (b->x > r) r = b->x;
    if (d->x < l) l = d->x;
    if (d->x > r) r = d->x;
    if (l > (float)c->x1 || r < (float)c->x0) return;
    y0 = fceil(mn); y1 = fceil(mx);
    if (y0 < c->y0) y0 = c->y0;
    if (y1 > c->y1) y1 = c->y1;
    if (y0 >= y1 || g.ntri >= MAX_TRIS) return;
    gpu_push(a, b, d, y0, y1, area < 0);
}
