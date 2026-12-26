// From vertex data to triangles on the screen: vertex shaders or the fixed pipeline, clipping
#include "d3d9_math.h"

typedef struct { u8 stream, usage, index, type; u16 offset; } ELEM;
typedef struct { const u8* p; u32 stride; } SRCBUF;

static __m128 load_elem(int type, const u8* p)
{
    const float* f = (const float*)p; const short* s = (const short*)p; const u16* w = (const u16*)p;
    u32 v;
    switch (type)
    {
        case 0: return _mm_setr_ps(f[0], 0, 0, 1);
        case 1: return _mm_setr_ps(f[0], f[1], 0, 1);
        case 2: return _mm_setr_ps(f[0], f[1], f[2], 1);
        case 3: return _mm_loadu_ps(f);
        case 4: return px_f(*(const u32*)p);
        case 5: return _mm_setr_ps(p[0], p[1], p[2], p[3]);
        case 6: return _mm_setr_ps(s[0], s[1], 0, 1);
        case 7: return _mm_setr_ps(s[0], s[1], s[2], s[3]);
        case 8: return _mm_setr_ps(p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f, p[3] / 255.0f);
        case 9: return _mm_setr_ps(s[0] / 32767.0f, s[1] / 32767.0f, 0, 1);
        case 10: return _mm_setr_ps(s[0] / 32767.0f, s[1] / 32767.0f, s[2] / 32767.0f, s[3] / 32767.0f);
        case 11: return _mm_setr_ps(w[0] / 65535.0f, w[1] / 65535.0f, 0, 1);
        case 12: return _mm_setr_ps(w[0] / 65535.0f, w[1] / 65535.0f, w[2] / 65535.0f, w[3] / 65535.0f);
        case 13: v = *(const u32*)p; return _mm_setr_ps((float)(v & 1023), (float)((v >> 10) & 1023), (float)((v >> 20) & 1023), 1);
        case 14: v = *(const u32*)p; return _mm_setr_ps((float)((int)(v << 22) >> 22) / 511.0f, (float)((int)(v << 12) >> 22) / 511.0f, (float)((int)(v << 2) >> 22) / 511.0f, 1);
        case 15: return _mm_setr_ps(half_get(w[0]), half_get(w[1]), 0, 1);
        case 16: return _mm_setr_ps(half_get(w[0]), half_get(w[1]), half_get(w[2]), half_get(w[3]));
    }
    return _mm_setr_ps(0, 0, 0, 1);
}
static int elem_size(int t) { static const u8 z[18] = { 4, 8, 12, 16, 4, 4, 4, 8, 4, 4, 8, 4, 8, 4, 4, 4, 8, 0 }; return t < 18 ? z[t] : 0; }

typedef struct { u32 type; float diffuse[4], specular[4], ambient[4], pos[3], dir[3], range, falloff, a0, a1, a2, theta, phi; } LIGHT;     // 104 bytes
typedef struct { float diffuse[4], ambient[4], specular[4], emissive[4], power; } MATERIAL;

typedef struct {
    const ELEM* el; int nel;
    SRCBUF  buf[16];
    SHADER* vs;                     // NULL: fixed pipeline
    SHCTX*  ctx;
    int     rhw;                    // positions are already on the screen
    float   world[4][16], view[16], proj[16], tex[8][16];
    const u32* rs;
    const u32 (*ts)[33];
    const LIGHT* light; const u8* lightOn;
    MATERIAL mat;
    float   vx, vy, vw, vh, z0, z1; // viewport
    int     nattr, size;            // size of a VTX
    u8      asrc[MAX_ATTR];         // R_OUT register of an attribute; 255: fog
    float   plane[6][4]; int nplane;
    float   psize;
    int     needPS;
} VERTS;

static float dot3(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static void norm3(float* v) { float l = dot3(v, v); if (l > 1e-30f) { l = 1.0f / fsqrt(l); v[0] *= l; v[1] *= l; v[2] *= l; } }
static float powf_(float x, float y) { return x <= 0 ? (y <= 0 ? 1.0f : 0.0f) : _mm_cvtss_f32(v_exp2(_mm_mul_ps(v_log2(_mm_set_ss(x)), _mm_set_ss(y)))); }
static float cosf_(float a)
{
    float x = a * 0.159154943f; x -= (float)ffloor(x + 0.5f); x *= 6.28318531f; x *= x;
    return 1 + x * (-0.5f + x * (4.1666667e-2f + x * (-1.3888889e-3f + x * (2.4801587e-5f + x * (-2.7557319e-7f + x * 2.0875723e-9f)))));
}

// Fixed pipeline for one vertex: out[] as the output registers of a vertex shader
static void ff_vertex(const VERTS* s, __m128 in[14][8], const u32* have, __m128 out[16])
{
    const u32* rs = s->rs;
    const __m128 one = _mm_set1_ps(1), zero = _mm_setzero_ps();
    __m128 pos = in[0][0], wp = zero, vp, c0 = (have[10] & 1) ? in[10][0] : one, c1 = (have[10] & 2) ? in[10][1] : zero;
    float n[4] __attribute__((aligned(16))) = { 0, 0, 0, 0 }, e[4] __attribute__((aligned(16)));
    int i, k;
    if (s->rhw)
    {
        out[0] = pos; out[4] = c0; out[5] = c1;
        for (i = 0; i < 8; i++) out[8 + i] = ((have[5] >> i) & 1) ? in[5][i] : _mm_setr_ps(0, 0, 0, 1);
        out[1] = (have[10] & 2) ? _mm_shuffle_ps(c1, c1, 0xFF) : one;
        return;
    }
    int nb = (int)rs[151];
    if (nb >= 1 && nb <= 3)
    {
        float w[4] __attribute__((aligned(16))), last = 1;
        __m128 nn = zero;
        _mm_store_ps(w, in[1][0]);
        for (i = 0; i <= nb; i++)
        {
            float q = i < nb ? w[i] : last;
            last -= q;
            wp = _mm_add_ps(wp, _mm_mul_ps(m_row(s->world[i], pos), _mm_set1_ps(q)));
            if (have[3]) nn = _mm_add_ps(nn, _mm_mul_ps(m_row(s->world[i], _mm_and_ps(in[3][0], _mm_castsi128_ps(_mm_setr_epi32(-1, -1, -1, 0)))), _mm_set1_ps(q)));
        }
        _mm_store_ps(n, m_row(s->view, nn));
    }
    else
    {
        wp = m_row(s->world[0], pos);
        if (have[3]) _mm_store_ps(n, m_row(s->view, m_row(s->world[0], _mm_and_ps(in[3][0], _mm_castsi128_ps(_mm_setr_epi32(-1, -1, -1, 0))))));
    }
    vp = m_row(s->view, wp);
    _mm_store_ps(e, vp);
    out[0] = m_row(s->proj, vp);
    if (rs[143] || rs[137]) norm3(n);
    if (rs[137])
    {
        // light in view space
        float d[4], a[4], sp[4], em[4], v0[4] __attribute__((aligned(16))), v1[4] __attribute__((aligned(16)));
        float od[3], os[3] = { 0, 0, 0 }, amb[3], dif[3] = { 0, 0, 0 };
        _mm_store_ps(v0, c0); _mm_store_ps(v1, c1);
        int cv = rs[141] != 0;
#define MATSRC(o, r, m) { u32 q = cv ? rs[r] : 0; const float* f = (q == 1 && (have[10] & 1)) ? v0 : (q == 2 && (have[10] & 2)) ? v1 : (m); for (k = 0; k < 4; k++) o[k] = f[k]; }
        MATSRC(d, 145, s->mat.diffuse); MATSRC(sp, 146, s->mat.specular); MATSRC(a, 147, s->mat.ambient); MATSRC(em, 148, s->mat.emissive);
        for (k = 0; k < 3; k++) amb[k] = (float)((rs[139] >> (16 - 8 * k)) & 255) / 255.0f;
        for (i = 0; i < 8; i++)
        {
            const LIGHT* l = &s->light[i];
            float L[4] __attribute__((aligned(16))), att = 1, nl;
            if (!s->lightOn[i]) continue;
            if (l->type == 3) { _mm_store_ps(L, m_row(s->view, _mm_setr_ps(-l->dir[0], -l->dir[1], -l->dir[2], 0))); norm3(L); }
            else
            {
                _mm_store_ps(L, m_row(s->view, _mm_setr_ps(l->pos[0], l->pos[1], l->pos[2], 1)));
                for (k = 0; k < 3; k++) L[k] -= e[k];
                float r = fsqrt(dot3(L, L));
                if (r > l->range) continue;
                norm3(L);
                att = l->a0 + r * (l->a1 + r * l->a2);
                att = att > 0 ? 1.0f / att : 1.0f;
                if (l->type == 2)
                {
                    float D[4] __attribute__((aligned(16)));
                    _mm_store_ps(D, m_row(s->view, _mm_setr_ps(-l->dir[0], -l->dir[1], -l->dir[2], 0))); norm3(D);
                    float rho = dot3(D, L), ct = cosf_(l->theta * 0.5f), cp = cosf_(l->phi * 0.5f);
                    if (rho <= cp) continue;
                    if (rho < ct) att *= powf_((rho - cp) / (ct - cp), l->falloff);
                }
            }
            for (k = 0; k < 3; k++) amb[k] += l->ambient[k] * att;
            nl = dot3(n, L);
            if (nl <= 0) continue;
            for (k = 0; k < 3; k++) dif[k] += l->diffuse[k] * nl * att;
            if (rs[29])
            {
                float H[3], ev[3] = { -e[0], -e[1], -e[2] };
                if (rs[142]) norm3(ev); else { ev[0] = ev[1] = 0; ev[2] = -1; }
                for (k = 0; k < 3; k++) H[k] = L[k] + ev[k];
                norm3(H);
                float nh = dot3(n, H);
                if (nh > 0) { nh = powf_(nh, s->mat.power) * att; for (k = 0; k < 3; k++) os[k] += l->specular[k] * nh; }
            }
        }
        for (k = 0; k < 3; k++) od[k] = em[k] + a[k] * amb[k] + d[k] * dif[k];
        c0 = _mm_setr_ps(od[0], od[1], od[2], d[3]);
        c1 = _mm_setr_ps(os[0] * sp[0], os[1] * sp[1], os[2] * sp[2], sp[3]);
    }
    out[4] = _mm_min_ps(_mm_max_ps(c0, zero), one);
    out[5] = _mm_min_ps(_mm_max_ps(c1, zero), one);
    for (i = 0; i < 8; i++)
    {
        u32 idx = s->ts[i][11], fl = s->ts[i][24], gen = idx >> 16, cnt = fl & 255;
        __m128 t;
        if (!gen) t = ((have[5] >> (idx & 7)) & 1) ? in[5][idx & 7] : _mm_setr_ps(0, 0, 0, 1);
        else if (gen == 1) t = _mm_setr_ps(n[0], n[1], n[2], 1);
        else if (gen == 2) t = _mm_setr_ps(e[0], e[1], e[2], 1);
        else
        {
            float v[3] = { e[0], e[1], e[2] }, q;
            norm3(v);
            q = 2 * dot3(v, n);
            t = _mm_setr_ps(v[0] - q * n[0], v[1] - q * n[1], v[2] - q * n[2], 1);
            if (gen == 4)
            {
                float r[4] __attribute__((aligned(16))), m;
                _mm_store_ps(r, t);
                m = 2 * fsqrt(r[0] * r[0] + r[1] * r[1] + (r[2] + 1) * (r[2] + 1));
                m = m > 1e-9f ? 1 / m : 0;
                t = _mm_setr_ps(r[0] * m + 0.5f, r[1] * m + 0.5f, 0, 1);
            }
        }
        if (cnt)
        {
            // two coordinates are treated as (u, v, 1)
            if (!gen && ((have[5] >> (16 + (idx & 7))) & 1)) t = _mm_shuffle_ps(t, _mm_shuffle_ps(t, _mm_setr_ps(1, 0, 0, 0), 0x05), 0x24 | 0x00);
            t = m_row(s->tex[i], t);
        }
        if ((fl & 256) && cnt == 3) t = _mm_shuffle_ps(t, t, 0xA4);
        if ((fl & 256) && cnt == 2) t = _mm_shuffle_ps(t, t, 0x54);
        out[8 + i] = t;
    }
    out[1] = one;
    if (rs[28])
    {
        int mode = (int)rs[140];
        float z = rs[48] ? fsqrt(dot3(e, e)) : fabs_(e[2]), f = 1, fs = *(const float*)&rs[36], fe = *(const float*)&rs[37], fd = *(const float*)&rs[38];
        if (mode == 3) f = fe != fs ? (fe - z) / (fe - fs) : 1;
        else if (mode == 1) f = powf_(2.0f, -1.44269504f * fd * z);
        else if (mode == 2) f = powf_(2.0f, -1.44269504f * fd * fd * z * z);
        else if (have[10] & 2) f = _mm_cvtss_f32(_mm_shuffle_ps(in[10][1], in[10][1], 0xFF));
        out[1] = _mm_set1_ps(f < 0 ? 0 : f > 1 ? 1 : f);
    }
    out[2] = _mm_set1_ps(s->psize);
    if (rs[157])
    {
        const float *A = (const float*)&rs[158], *B = (const float*)&rs[159], *C = (const float*)&rs[160];
        float r = fsqrt(dot3(e, e)), q = *A + r * (*B + r * *C);
        if (q > 0) out[2] = _mm_set1_ps(s->psize * s->vh / fsqrt(q));
    }
}

static void to_screen(const VERTS* s, VTX* v)
{
    float w = v->cw != 0 ? 1.0f / v->cw : 1.0f;
    v->rw = w;
    v->x = s->vx + (v->cx * w + 1.0f) * 0.5f * s->vw;
    v->y = s->vy + (1.0f - v->cy * w) * 0.5f * s->vh;
    v->z = s->z0 + v->cz * w * (s->z1 - s->z0);
}
static u32 outcode(const VERTS* s, const VTX* v)
{
    u32 o = 0; int i;
    if (v->cw < 1e-6f) o |= 1;
    if (v->cz < 0) o |= 2;
    if (v->cz > v->cw) o |= 4;
    if (v->cx < -8 * v->cw) o |= 8;
    if (v->cx > 8 * v->cw) o |= 16;
    if (v->cy < -8 * v->cw) o |= 32;
    if (v->cy > 8 * v->cw) o |= 64;
    for (i = 0; i < s->nplane; i++) if (v->cx * s->plane[i][0] + v->cy * s->plane[i][1] + v->cz * s->plane[i][2] + v->cw * s->plane[i][3] < 0) o |= 128u << i;
    return o;
}
static float clip_dist(const VERTS* s, const VTX* v, int p)
{
    switch (p)
    {
        case 0: return v->cw - 1e-6f;
        case 1: return v->cz;
        case 2: return v->cw - v->cz;
        case 3: return v->cx + 8 * v->cw;
        case 4: return 8 * v->cw - v->cx;
        case 5: return v->cy + 8 * v->cw;
        case 6: return 8 * v->cw - v->cy;
    }
    const float* q = s->plane[p - 7];
    return v->cx * q[0] + v->cy * q[1] + v->cz * q[2] + v->cw * q[3];
}

// Transforms n vertices with the given numbers. Returns them one after another, codes in clip[]
static VTX* run_vertices(const VERTS* s, const u32* index, int n, u32* clip)
{
    VTX* base = (VTX*)gpu_vtx((u32)(n * s->size));
    SHCTX* x = s->ctx;
    int i, j, k, e;
    static const float dflt[4] = { 0, 0, 0, 1 };
    if (!base) return NULL;
    u32 have[14]; memset(have, 0, sizeof(have));
    u8 reg[24]; memset(reg, 255, sizeof(reg));
    if (s->vs)
    {
        for (k = 0; k < s->vs->dclCount; k++)
        {
            const SHDCL* d = &s->vs->dcl[k];
            __m128* r = x->r[R_IN + d->reg];
            for (i = 0; i < 4; i++) r[i] = _mm_set1_ps(dflt[i]);
            for (e = 0; e < s->nel && e < 24; e++) if (s->el[e].usage == d->usage && s->el[e].index == d->index && s->buf[s->el[e].stream].p) reg[e] = d->reg;
        }
    }
    else for (e = 0; e < s->nel; e++)
    {
        const ELEM* l = &s->el[e];
        int u = l->usage == 9 ? 0 : l->usage;
        if (u < 14 && l->index < 8 && s->buf[l->stream].p) { have[u] |= 1u << l->index; if (u == 5 && l->type == 1) have[5] |= 0x10000u << l->index; }
    }
    for (i = 0; i < n; i += 4)
    {
        int m = n - i < 4 ? n - i : 4;
        __m128 out[4][16];
        if (s->vs)
        {
            for (e = 0; e < s->nel && e < 24; e++)
            {
                const ELEM* l = &s->el[e]; const SRCBUF* b = &s->buf[l->stream];
                __m128 v[4];
                if (reg[e] == 255) continue;
                for (j = 0; j < 4; j++) v[j] = load_elem(l->type, b->p + index[i + (j < m ? j : 0)] * b->stride + l->offset);
                _MM_TRANSPOSE4_PS(v[0], v[1], v[2], v[3]);
                __m128* r = x->r[R_IN + reg[e]];
                r[0] = v[0]; r[1] = v[1]; r[2] = v[2]; r[3] = v[3];
            }
            x->r[R_OUT + 1][0] = x->one;
            s->vs->code(x);
            for (k = 0; k < 16; k++)
            {
                __m128 v[4] = { x->r[R_OUT + k][0], x->r[R_OUT + k][1], x->r[R_OUT + k][2], x->r[R_OUT + k][3] };
                if (k == 3 || k == 6 || k == 7) continue;
                if (k == 4 || k == 5) for (j = 0; j < 4; j++) v[j] = _mm_min_ps(_mm_max_ps(v[j], _mm_setzero_ps()), x->one);
                _MM_TRANSPOSE4_PS(v[0], v[1], v[2], v[3]);
                for (j = 0; j < 4; j++) out[j][k] = v[j];
            }
        }
        else for (j = 0; j < m; j++)
        {
            __m128 in[14][8];
            for (e = 0; e < s->nel; e++)
            {
                const ELEM* l = &s->el[e]; const SRCBUF* b = &s->buf[l->stream];
                int u = l->usage == 9 ? 0 : l->usage;
                if (u < 14 && l->index < 8 && b->p) in[u][l->index] = load_elem(l->type, b->p + index[i + j] * b->stride + l->offset);
            }
            ff_vertex(s, in, have, out[j]);
        }
        for (j = 0; j < m; j++)
        {
            VTX* v = (VTX*)((u8*)base + (i + j) * s->size);
            _mm_store_ps(&v->cx, out[j][0]);
            for (k = 0; k < s->nattr; k++) _mm_store_ps(v->a[k], s->asrc[k] == 255 ? out[j][1] : out[j][s->asrc[k] - R_OUT]);
            if (s->needPS) v->a[s->nattr][0] = _mm_cvtss_f32(out[j][2]);
            if (s->rhw)
            {
                v->x = v->cx; v->y = v->cy; v->z = v->cz; v->rw = v->cw > 1e-30f ? v->cw : 1.0f;
                clip[i + j] = (v->x > -30000 && v->x < 30000 && v->y > -30000 && v->y < 30000) ? 0 : 0x80000000u;
            }
            else if (!((clip[i + j] = outcode(s, v)) & 3)) to_screen(s, v);
        }
    }
    return base;
}

static void clip_tri(const VERTS* s, VTX* a, VTX* b, VTX* c, u32 codes, int cull)
{
    VTX* p[2][20]; int n = 3, cur = 0, i, k, q;
    if (codes & 0x80000000u) return;
    p[0][0] = a; p[0][1] = b; p[0][2] = c;
    for (q = 0; q < 7 + s->nplane; q++)
    {
        int m = 0;
        if (!((codes >> q) & 1)) continue;
        for (i = 0; i < n && m < 18; i++)
        {
            VTX *u = p[cur][i], *v = p[cur][(i + 1) % n];
            float du = clip_dist(s, u, q), dv = clip_dist(s, v, q);
            if (du >= 0) p[!cur][m++] = u;
            if ((du >= 0) != (dv >= 0))
            {
                // always from the inner to the outer point, so that neighbours get the same corner
                VTX *in = du >= 0 ? u : v, *out = du >= 0 ? v : u, *r = (VTX*)gpu_vtx((u32)s->size);
                float t = du >= 0 ? du / (du - dv) : dv / (dv - du);
                if (!r) return;
                __m128 T = _mm_set1_ps(t), A = _mm_load_ps(&in->cx);
                _mm_store_ps(&r->cx, _mm_add_ps(A, _mm_mul_ps(_mm_sub_ps(_mm_load_ps(&out->cx), A), T)));
                for (k = 0; k < s->nattr; k++) { A = _mm_load_ps(in->a[k]); _mm_store_ps(r->a[k], _mm_add_ps(A, _mm_mul_ps(_mm_sub_ps(_mm_load_ps(out->a[k]), A), T))); }
                p[!cur][m++] = r;
            }
        }
        cur = !cur; n = m;
        if (n < 3) return;
    }
    for (i = 0; i < n; i++) to_screen(s, p[cur][i]);
    for (i = 1; i + 1 < n; i++) gpu_tri(p[cur][0], p[cur][i], p[cur][i + 1], cull);
}
static void emit_tri(const VERTS* s, const VTX* base, const u32* clip, u32 a, u32 b, u32 c, int cull)
{
#define VX(i) ((VTX*)((u8*)base + (i) * (u32)s->size))
    u32 o = clip[a] | clip[b] | clip[c];
    if (clip[a] & clip[b] & clip[c]) return;
    if (!o) gpu_tri(VX(a), VX(b), VX(c), cull); else clip_tri(s, VX(a), VX(b), VX(c), o, cull);
}
// A line or a point as two triangles
static void emit_quad(const VERTS* s, const VTX* a, const VTX* b, float hw, int sprite, u32 texMask)
{
    VTX* v[4]; int i, k;
    float dx = b->x - a->x, dy = b->y - a->y, nx, ny;
    if (sprite) { nx = hw; ny = hw; }
    else if (fabs_(dx) >= fabs_(dy)) { nx = 0; ny = 0.5f; } else { nx = 0.5f; ny = 0; }
    for (i = 0; i < 4; i++)
    {
        const VTX* f = i < 2 ? a : b;
        if (!(v[i] = (VTX*)gpu_vtx((u32)s->size))) return;
        memcpy(v[i], f, (u32)s->size);
        if (sprite)
        {
            int r = i == 1 || i == 2, d = i >= 2;
            v[i]->x += r ? nx : -nx; v[i]->y += d ? ny : -ny;
            for (k = 0; k < s->nattr; k++) if ((texMask >> k) & 1) { v[i]->a[k][0] = (float)r; v[i]->a[k][1] = (float)d; }
        }
        else { float q = (i == 0 || i == 3) ? -1.0f : 1.0f; v[i]->x += nx * q; v[i]->y += ny * q; }
    }
    gpu_tri(v[0], v[1], v[2], 1);
    gpu_tri(v[0], v[2], v[3], 1);
}
