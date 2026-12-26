// d3dx9_33.dll for 32-bit programs of JG OS: matrices and quaternions, pictures from memory (DDS, TGA, PNG, JPEG,
// BMP, GIF) into textures, smaller levels. It uses the device only through its interfaces.
#define RT32_IMPL
#include "rt32.h"
#include "d3d9_shader.h"
#include "d3d9_tex.h"
#include "d3d9_math.h"
#include "../img_decode.h"

void* malloc(u32 n) { return mem_new(n + 16); }
void  free(void* p) { mem_del(p); }
void* calloc(u32 n, u32 z) { return mem_new(n * z + 16); }          // mem_new gives zeros
void* realloc(void* p, u32 n)
{
    u8* q = (u8*)mem_new(n + 16);
    if (q && p)
    {
        u8* base = (u8*)((void**)p)[-1]; u32 have = HeapSize(GetProcessHeap(), 0, base) - (u32)((u8*)p - base);
        memcpy(q, p, have < n ? have : n);
        mem_del(p);
    }
    return q;
}

#ifndef __linux__
// 64-bit divisions of the compiler: arguments on the stack, removed by the function
#define DIV64 __attribute__((stdcall, used))
u64 DIV64 div64u(u64 a, u64 b) __asm__("__aulldiv");
long long DIV64 div64s(long long a, long long b) __asm__("__alldiv");
u64 div64u(u64 a, u64 b)
{
    u64 q = 0, r = 0; int i;
    if (!(b >> 32))
    {
        u32 d = (u32)b, hi = (u32)(a >> 32), qh = hi / d, rm = hi % d, ql;
        __asm__("divl %3" : "=a"(ql), "+d"(rm) : "0"((u32)a), "r"(d));
        return (u64)qh << 32 | ql;
    }
    for (i = 63; i >= 0; i--) { r = r << 1 | ((a >> i) & 1); if (r >= b) { r -= b; q |= 1ull << i; } }
    return q;
}
long long div64s(long long a, long long b) { u64 q = div64u(a < 0 ? -(u64)a : (u64)a, b < 0 ? -(u64)b : (u64)b); return (a < 0) != (b < 0) ? -(long long)q : (long long)q; }
#endif

#define OK_    0
#define E_CALL ((int)0x8876086C)
#define E_DATA ((int)0x88760B59)            // D3DXERR_INVALIDDATA
#define E_MEM  ((int)0x8007000E)
#define VT(o, i, ret, args) ((ret (STD*) args)((*(void***)(o))[i]))
typedef struct { int pitch; void* bits; } LOCKED;

// ---------------------------------------------------------------------------------------------------------------
// Mathematics
// ---------------------------------------------------------------------------------------------------------------
static float sin_(float x)  { float r; __asm__("fsin" : "=t"(r) : "0"(x)); return r; }
static float cos_(float x)  { float r; __asm__("fcos" : "=t"(r) : "0"(x)); return r; }
static float atan2_(float y, float x) { float r; __asm__("fpatan" : "=t"(r) : "0"(x), "u"(y) : "st(1)"); return r; }
static float acos_(float x) { return x >= 1 ? 0 : x <= -1 ? 3.14159265f : atan2_(fsqrt(1 - x * x), x); }
static float dot3(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static float dot4(const float* a, const float* b) { return dot3(a, b) + a[3] * b[3]; }
static void cross(float* o, const float* a, const float* b) { float t[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] }; memcpy(o, t, 12); }
static void mid(float* m) { memset(m, 0, 64); m[0] = m[5] = m[10] = m[15] = 1; }

float* STD D3DXVec3Normalize(float* o, const float* v)
{
    float l = fsqrt(dot3(v, v)); int i;
    for (i = 0; i < 3; i++) o[i] = l > 0 ? v[i] / l : 0;
    return o;
}
float* STD D3DXVec3TransformCoord(float* o, const float* v, const float* m)
{
    float r[4];
    _mm_storeu_ps(r, m_row(m, _mm_setr_ps(v[0], v[1], v[2], 1)));
    o[0] = r[0] / r[3]; o[1] = r[1] / r[3]; o[2] = r[2] / r[3];
    return o;
}
float* STD D3DXVec4Transform(float* o, const float* v, const float* m) { _mm_storeu_ps(o, m_row(m, _mm_loadu_ps(v))); return o; }
float* STD D3DXMatrixMultiply(float* o, const float* a, const float* b) { m_mul(o, a, b); return o; }
float* STD D3DXMatrixTranspose(float* o, const float* m)
{
    float t[16]; int i;
    for (i = 0; i < 16; i++) t[i] = m[(i & 3) * 4 + (i >> 2)];
    memcpy(o, t, 64);
    return o;
}
float STD D3DXMatrixDeterminant(const float* m) { float t[16]; return m_inv(t, m); }
float* STD D3DXMatrixInverse(float* o, float* det, const float* m)
{
    float t[16], d = m_inv(t, m);
    if (d == 0) return NULL;
    if (det) *det = d;
    memcpy(o, t, 64);
    return o;
}
float* STD D3DXMatrixRotationX(float* o, float a) { float c = cos_(a), s = sin_(a); mid(o); o[5] = c; o[6] = s; o[9] = -s; o[10] = c; return o; }
float* STD D3DXMatrixRotationY(float* o, float a) { float c = cos_(a), s = sin_(a); mid(o); o[0] = c; o[2] = -s; o[8] = s; o[10] = c; return o; }
float* STD D3DXMatrixRotationZ(float* o, float a) { float c = cos_(a), s = sin_(a); mid(o); o[0] = c; o[1] = s; o[4] = -s; o[5] = c; return o; }
float* STD D3DXMatrixRotationQuaternion(float* o, const float* q)
{
    float x = q[0], y = q[1], z = q[2], w = q[3];
    mid(o);
    o[0] = 1 - 2 * (y * y + z * z); o[1] = 2 * (x * y + z * w); o[2] = 2 * (x * z - y * w);
    o[4] = 2 * (x * y - z * w); o[5] = 1 - 2 * (x * x + z * z); o[6] = 2 * (y * z + x * w);
    o[8] = 2 * (x * z + y * w); o[9] = 2 * (y * z - x * w); o[10] = 1 - 2 * (x * x + y * y);
    return o;
}
float* STD D3DXQuaternionRotationAxis(float* o, const float* v, float a)
{
    float n[3], s = sin_(a * 0.5f);
    D3DXVec3Normalize(n, v);
    o[0] = n[0] * s; o[1] = n[1] * s; o[2] = n[2] * s; o[3] = cos_(a * 0.5f);
    return o;
}
float* STD D3DXMatrixRotationAxis(float* o, const float* v, float a) { float q[4]; D3DXQuaternionRotationAxis(q, v, a); return D3DXMatrixRotationQuaternion(o, q); }
float* STD D3DXMatrixRotationYawPitchRoll(float* o, float yaw, float pitch, float roll)
{
    float x[16], y[16], z[16];
    D3DXMatrixRotationZ(z, roll); D3DXMatrixRotationX(x, pitch); D3DXMatrixRotationY(y, yaw);
    m_mul(z, z, x); m_mul(o, z, y);
    return o;
}
static void mtr(float* m, const float* v, float k) { mid(m); if (v) { m[12] = v[0] * k; m[13] = v[1] * k; m[14] = v[2] * k; } }
float* STD D3DXMatrixTransformation(float* o, const float* sc, const float* sr, const float* s, const float* rc, const float* r, const float* t)
{
    float m[16], a[16], b[16];
    mtr(m, sc, -1);
    if (sr) { D3DXMatrixRotationQuaternion(a, sr); D3DXMatrixTranspose(b, a); m_mul(m, m, b); }
    mid(b);
    if (s) { b[0] = s[0]; b[5] = s[1]; b[10] = s[2]; }
    m_mul(m, m, b);
    if (sr) m_mul(m, m, a);
    mtr(b, sc, 1); m_mul(m, m, b);
    mtr(b, rc, -1); m_mul(m, m, b);
    if (r) { D3DXMatrixRotationQuaternion(a, r); m_mul(m, m, a); }
    mtr(b, rc, 1); m_mul(m, m, b);
    mtr(b, t, 1); m_mul(m, m, b);
    memcpy(o, m, 64);
    return o;
}
float* STD D3DXMatrixPerspectiveFovLH(float* o, float fov, float aspect, float n, float f)
{
    float y = cos_(fov * 0.5f) / sin_(fov * 0.5f);
    memset(o, 0, 64);
    o[0] = y / aspect; o[5] = y; o[10] = f / (f - n); o[11] = 1; o[14] = -n * f / (f - n);
    return o;
}
float* STD D3DXMatrixOrthoLH(float* o, float w, float h, float n, float f) { mid(o); o[0] = 2 / w; o[5] = 2 / h; o[10] = 1 / (f - n); o[14] = n / (n - f); return o; }
float* STD D3DXMatrixOrthoOffCenterLH(float* o, float l, float r, float b, float t, float n, float f)
{
    mid(o);
    o[0] = 2 / (r - l); o[5] = 2 / (t - b); o[10] = 1 / (f - n); o[12] = (l + r) / (l - r); o[13] = (t + b) / (b - t); o[14] = n / (n - f);
    return o;
}
float* STD D3DXMatrixLookAtLH(float* o, const float* e, const float* at, const float* up)
{
    float x[3], y[3], z[3]; int i;
    for (i = 0; i < 3; i++) z[i] = at[i] - e[i];
    D3DXVec3Normalize(z, z);
    cross(x, up, z); D3DXVec3Normalize(x, x);
    cross(y, z, x);
    float t[3] = { -dot3(x, e), -dot3(y, e), -dot3(z, e) };
    for (i = 0; i < 3; i++) { o[i * 4] = x[i]; o[i * 4 + 1] = y[i]; o[i * 4 + 2] = z[i]; o[i * 4 + 3] = 0; o[12 + i] = t[i]; }
    o[15] = 1;
    return o;
}

float* STD D3DXQuaternionNormalize(float* o, const float* q)
{
    float l = fsqrt(dot4(q, q)); int i;
    for (i = 0; i < 4; i++) o[i] = l > 0 ? q[i] / l : 0;
    return o;
}
float* STD D3DXQuaternionRotationMatrix(float* o, const float* m)
{
    float t = m[0] + m[5] + m[10], s; int i, j, k;
    if (t > 0)
    {
        s = 2 * fsqrt(t + 1);
        o[3] = 0.25f * s; o[0] = (m[6] - m[9]) / s; o[1] = (m[8] - m[2]) / s; o[2] = (m[1] - m[4]) / s;
        return o;
    }
    i = 0;
    if (m[5] > m[0]) i = 1;
    if (m[10] > m[i * 5]) i = 2;
    j = (i + 1) % 3; k = (i + 2) % 3;
    s = 2 * fsqrt(1 + m[i * 5] - m[j * 5] - m[k * 5]);
    o[i] = 0.25f * s;
    o[j] = (m[i * 4 + j] + m[j * 4 + i]) / s; o[k] = (m[i * 4 + k] + m[k * 4 + i]) / s;
    o[3] = (m[j * 4 + k] - m[k * 4 + j]) / s;
    return o;
}
float* STD D3DXQuaternionSlerp(float* o, const float* a, const float* b, float t)
{
    float d = dot4(a, b), e = 1, s = 1 - t, u = t; int i;
    if (d < 0) { e = -1; d = -d; }
    if (1 - d > 0.001f) { float w = acos_(d), q = 1 / sin_(w); s = sin_(w * (1 - t)) * q; u = sin_(w * t) * q; }
    for (i = 0; i < 4; i++) o[i] = s * a[i] + e * u * b[i];
    return o;
}
float* STD D3DXQuaternionSquad(float* o, const float* q, const float* a, const float* b, const float* c, float t)
{
    float x[4], y[4];
    D3DXQuaternionSlerp(x, q, c, t); D3DXQuaternionSlerp(y, a, b, t);
    return D3DXQuaternionSlerp(o, x, y, 2 * t * (1 - t));
}
static void q_mul(float* o, const float* a, const float* b)
{
    float r[4] = { b[3] * a[0] + b[0] * a[3] + b[1] * a[2] - b[2] * a[1], b[3] * a[1] - b[0] * a[2] + b[1] * a[3] + b[2] * a[0],
                   b[3] * a[2] + b[0] * a[1] - b[1] * a[0] + b[2] * a[3], b[3] * a[3] - b[0] * a[0] - b[1] * a[1] - b[2] * a[2] };
    memcpy(o, r, 16);
}
static void q_ln(float* q) { float s = 1, k; if (q[3] < 1 && q[3] > -1) { k = acos_(q[3]); s = k / sin_(k); } q[0] *= s; q[1] *= s; q[2] *= s; q[3] = 0; }
static void q_exp(float* q) { float n = fsqrt(dot3(q, q)), s = n > 1e-9f ? sin_(n) / n : 1; q[0] *= s; q[1] *= s; q[2] *= s; q[3] = cos_(n); }
static void q_inner(float* o, const float* q, const float* a, const float* b)     // q * exp(-(ln(q'a) + ln(q'b)) / 4)
{
    float n = dot4(q, q), i[4] = { -q[0] / n, -q[1] / n, -q[2] / n, q[3] / n }, x[4], y[4]; int k;
    q_mul(x, i, a); q_ln(x); q_mul(y, i, b); q_ln(y);
    for (k = 0; k < 4; k++) x[k] = -0.25f * (x[k] + y[k]);
    q_exp(x); q_mul(o, q, x);
}
void STD D3DXQuaternionSquadSetup(float* ao, float* bo, float* co, const float* q0, const float* q1, const float* q2, const float* q3)
{
    float a[4], c[4], d[4], one[4], r[4]; int k, s = dot4(q0, q1) < 0, t = dot4(q1, q2) < 0;
    for (k = 0; k < 4; k++) { a[k] = s ? -q0[k] : q0[k]; c[k] = t ? -q2[k] : q2[k]; one[k] = q1[k]; }
    s = dot4(c, q3) < 0;
    for (k = 0; k < 4; k++) d[k] = s ? -q3[k] : q3[k];
    q_inner(r, one, a, c); q_inner(bo, c, one, d);
    memcpy(ao, r, 16); memcpy(co, c, 16);
}

float* STD D3DXPlaneFromPointNormal(float* o, const float* p, const float* n) { float d = -dot3(p, n); o[0] = n[0]; o[1] = n[1]; o[2] = n[2]; o[3] = d; return o; }
float* STD D3DXPlaneFromPoints(float* o, const float* a, const float* b, const float* c)
{
    float u[3], v[3], n[3]; int i;
    for (i = 0; i < 3; i++) { u[i] = b[i] - a[i]; v[i] = c[i] - a[i]; }
    cross(n, u, v); D3DXVec3Normalize(n, n);
    return D3DXPlaneFromPointNormal(o, a, n);
}
float* STD D3DXPlaneTransform(float* o, const float* p, const float* m) { return D3DXVec4Transform(o, p, m); }
float* STD D3DXPlaneIntersectLine(float* o, const float* p, const float* a, const float* b)
{
    float d[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, k = dot3(p, d), t; int i;
    if (k == 0) return NULL;
    t = (p[3] + dot3(p, a)) / k;
    for (i = 0; i < 3; i++) d[i] = a[i] - t * d[i];
    memcpy(o, d, 12);
    return o;
}
int STD D3DXComputeBoundingSphere(const u8* p, u32 n, u32 stride, float* c, float* r)
{
    float mn[3] = { 1e30f, 1e30f, 1e30f }, mx[3] = { -1e30f, -1e30f, -1e30f }, m = 0; u32 i; int k;
    if (!p || !n || !c || !r) return E_CALL;
    for (i = 0; i < n; i++) for (k = 0; k < 3; k++) { float v = ((const float*)(p + i * stride))[k]; if (v < mn[k]) mn[k] = v; if (v > mx[k]) mx[k] = v; }
    for (k = 0; k < 3; k++) c[k] = (mn[k] + mx[k]) * 0.5f;
    for (i = 0; i < n; i++) { const float* v = (const float*)(p + i * stride); float d[3] = { v[0] - c[0], v[1] - c[1], v[2] - c[2] }, q = dot3(d, d); if (q > m) m = q; }
    *r = fsqrt(m);
    return OK_;
}

// ---------------------------------------------------------------------------------------------------------------
// Pictures. Between formats and sizes they are kept as four floats a pixel
// ---------------------------------------------------------------------------------------------------------------
typedef struct { u32 w, h, d, levels, fmt, type, file; } INFO;
typedef struct { INFO i; const u8* data; u32 size; u8* own; int faces; } SRC;

static u32 level_size(u32 f, int w, int h, int d) { u32 p = fmt_dxt(f) ? (u32)((w + 3) / 4 * fmt_block(f)) : (u32)(w * fmt_bytes(f)); return p * fmt_rows(f, h) * (u32)d; }
static int lv(u32 n, u32 l) { return (int)(n >> l ? n >> l : 1); }

static int dds_format(const u32* h)
{
    static const struct { u32 f, bits, r, g, b, a; } t[] = {
        { F_ARGB, 32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000 }, { F_XRGB, 32, 0xFF0000, 0xFF00, 0xFF, 0 }, { F_ABGR, 32, 0xFF, 0xFF00, 0xFF0000, 0xFF000000 }, { F_XBGR, 32, 0xFF, 0xFF00, 0xFF0000, 0 },
        { F_R8G8B8, 24, 0xFF0000, 0xFF00, 0xFF, 0 }, { F_565, 16, 0xF800, 0x7E0, 0x1F, 0 }, { F_1555, 16, 0x7C00, 0x3E0, 0x1F, 0x8000 }, { F_X555, 16, 0x7C00, 0x3E0, 0x1F, 0 },
        { F_4444, 16, 0xF00, 0xF0, 0xF, 0xF000 }, { F_X444, 16, 0xF00, 0xF0, 0xF, 0 }, { F_G16R16, 32, 0xFFFF, 0xFFFF0000, 0, 0 }, { F_A2BGR10, 32, 0x3FF00000, 0xFFC00, 0x3FF, 0xC0000000 },
        { F_A2RGB10, 32, 0x3FF, 0xFFC00, 0x3FF00000, 0xC0000000 }, { F_332, 8, 0xE0, 0x1C, 3, 0 } };
    u32 fl = h[20], bits = h[22], i;
    if (fl & 4) return (int)(h[21] == 0x30315844 ? 0 : h[21]);
    if (fl & 0x80000) return bits == 16 ? F_V8U8 : (h[26] ? F_QWVU8 : F_V16U16);
    if (fl & 0x40000) return bits == 16 ? F_L6V5U5 : F_X8L8V8U8;
    if (fl & 0x20000) return bits == 8 ? ((fl & 1) ? F_A4L4 : F_L8) : (fl & 1) ? F_A8L8 : F_L16;
    if ((fl & 2) && !(fl & 0x40)) return F_A8;
    for (i = 0; i < sizeof(t) / sizeof(t[0]); i++)
        if (t[i].bits == bits && t[i].r == h[23] && t[i].g == h[24] && t[i].b == h[25] && t[i].a == ((fl & 1) ? h[26] : 0)) return (int)t[i].f;
    return 0;
}

static int load_tga(SRC* s, const u8* p, u32 n, int infoOnly)
{
    u32 type, w, h, bits, cm, i, at, bp, run = 0, raw = 0; const u8* pal; u32 v = 0;
    if (n < 18) return 0;
    type = p[2]; w = p[12] | (u32)p[13] << 8; h = p[14] | (u32)p[15] << 8; bits = p[16]; cm = p[1] ? (u32)(p[5] | p[6] << 8) * ((p[7] + 7u) / 8) : 0;
    u32 kind = type & 7;
    if (p[1] > 1 || (type & ~8u) < 1 || (type & ~8u) > 3 || !w || !h || w > 8192 || h > 8192 || (bits != 8 && bits != 15 && bits != 16 && bits != 24 && bits != 32)) return 0;
    if (kind == 1 && (bits != 8 || p[7] < 24)) return 0;
    if (kind == 3 && bits != 8) return 0;
    s->i.w = w; s->i.h = h; s->i.d = s->i.levels = 1; s->i.type = 3; s->i.file = 2;
    s->i.fmt = kind == 3 ? F_L8 : (bits == 32 || (kind == 1 && p[7] == 32)) ? F_ARGB : (bits == 15 || bits == 16) ? F_1555 : F_XRGB;
    if (infoOnly) return 1;
    u32 of = s->i.fmt; u32 ob = (u32)fmt_bytes(of);
    if (18u + p[0] + cm > n) return 0;
    pal = p + 18 + p[0]; at = 18u + p[0] + cm; bp = (bits + 7) / 8;
    if (!(s->own = (u8*)mem_new(w * h * ob + 16))) return 0;
    for (i = 0; i < w * h; i++)
    {
        int read = 1;
        if (type & 8)                       // packets: one value many times, or many values
        {
            if (run) { run--; read = 0; }
            else if (raw) raw--;
            else { if (at >= n) break; u32 c = p[at++]; if (c & 128) run = c & 127; else raw = c & 127; }
        }
        if (read)
        {
            if (at + bp > n) break;
            v = p[at];
            if (kind == 1) { u32 z = (p[7] + 7u) / 8, k = (v - (p[3] | (u32)p[4] << 8)) * z; if (k + z > cm) k = 0; v = pal[k] | (u32)pal[k + 1] << 8 | (u32)pal[k + 2] << 16 | (z == 4 ? (u32)pal[k + 3] << 24 : 0xFF000000u); }
            else { if (bp > 1) v |= (u32)p[at + 1] << 8; if (bp > 2) v |= (u32)p[at + 2] << 16; v |= bp > 3 ? (u32)p[at + 3] << 24 : bp == 3 ? 0xFF000000u : 0; }
            at += bp;
        }
        u32 x = i % w, y = i / w;
        if (!(p[17] & 0x20)) y = h - 1 - y;
        if (p[17] & 0x10) x = w - 1 - x;
        u8* o = s->own + (y * w + x) * ob;
        if (ob == 4) *(u32*)o = v; else if (ob == 2) *(u16*)o = (u16)v; else *o = (u8)v;
    }
    s->data = s->own; s->size = w * h * ob;
    return 1;
}

static int src_open(SRC* s, const u8* p, u32 n, int infoOnly)
{
    const u32* h = (const u32*)p;
    int w, ht; u8 *b = NULL, *c = NULL; const char* name = NULL;
    memset(s, 0, sizeof(*s));
    s->faces = 1;
    if (!p || n < 16) return 0;
    if (h[0] == 0x20534444 && n >= 128)
    {
        u32 l, total = 0, f = (u32)dds_format(h);
        if (!f || (!fmt_bytes(f) && !fmt_dxt(f))) { log_hex("d3dx9: DDS format ", h[21]); return 0; }
        s->i.fmt = f; s->i.w = h[4]; s->i.h = h[3]; s->i.d = (h[28] & 0x200000) && h[6] ? h[6] : 1; s->i.levels = h[7] ? h[7] : 1; s->i.file = 4;
        s->i.type = (h[28] & 0x200) ? 5 : (h[28] & 0x200000) ? 4 : 3; s->faces = (h[28] & 0x200) ? 6 : 1;
        if (!s->i.w || !s->i.h || s->i.w > 8192 || s->i.h > 8192 || s->i.d > 2048 || s->i.levels > 14) return 0;
        for (l = 0; l < s->i.levels; l++) { u32 z = level_size(f, lv(s->i.w, l), lv(s->i.h, l), lv(s->i.d, l)) * (u32)s->faces; if (total + z > n - 128) { if (s->faces > 1 || !l) return infoOnly; s->i.levels = l; break; } total += z; }
        s->data = p + 128; s->size = n - 128;
        return 1;
    }
    s->i.d = s->i.levels = 1; s->i.type = 3;
    if (img_decode_any(p, n, 8192, 0, &w, &ht, &b, &name))
    {
        u32 i, k = (u32)w * (u32)ht, *q = (u32*)b;
        s->i.w = (u32)w; s->i.h = (u32)ht; s->i.fmt = F_XRGB; s->i.file = name[0] == 'P' ? 3 : name[0] == 'J' ? 1 : 0;
        if (name[0] == 'P' || name[0] == 'G')
        {
            // the decoder mixes with a background; the transparency follows from two of them
            if (img_decode_any(p, n, 8192, 0xFFFFFF, &w, &ht, &c, &name))
                for (i = 0; i < k; i++)
                {
                    u32 u = q[i], v = ((u32*)c)[i], a = 255 - (((v >> 8) & 255) - ((u >> 8) & 255));
                    if (a >= 255) continue;
                    s->i.fmt = F_ARGB;
                    if (!a) { q[i] = 0; continue; }
                    u32 r0 = ((u >> 16) & 255) * 255 / a, g0 = ((u >> 8) & 255) * 255 / a, b0 = (u & 255) * 255 / a;
                    q[i] = a << 24 | (r0 > 255 ? 255 : r0) << 16 | (g0 > 255 ? 255 : g0) << 8 | (b0 > 255 ? 255 : b0);
                }
            free(c);
        }
        s->own = b; s->data = b; s->size = k * 4;
        return 1;
    }
    return load_tga(s, p, n, infoOnly);
}
static const u8* src_level(const SRC* s, int face, u32 level)
{
    u32 at = 0, l, one = 0;
    for (l = 0; l < s->i.levels; l++) { if (l == level) at = one; one += level_size(s->i.fmt, lv(s->i.w, l), lv(s->i.h, l), lv(s->i.d, l)); }
    return s->data + (u32)face * one + at;
}

// Pixels of a rectangle as floats
static float* img_read(u32 f, const u8* bits, u32 pitch, int x0, int y0, int w, int h)
{
    float* o = (float*)mem_new((u32)(w * h) * 16 + 16); int x, y, bp = fmt_bytes(f);
    u32 px[16]; const u8* last = NULL;
    if (!o) return NULL;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++)
        {
            __m128 v;
            if (fmt_dxt(f))
            {
                const u8* p = bits + (u32)((y + y0) >> 2) * pitch + (u32)(((x + x0) >> 2) * fmt_block(f));
                if (p != last) { dxt_decode(f, p, px); last = p; }
                v = px_getf(F_ARGB, (const u8*)&px[((y + y0) & 3) * 4 + ((x + x0) & 3)]);
            }
            else v = px_getf(f, bits + (u32)(y + y0) * pitch + (u32)((x + x0) * bp));
            _mm_store_ps(o + (y * w + x) * 4, v);
        }
    return o;
}
static void dxt_encode(u32 f, const float* c, u8* out)          // c: 16 pixels
{
    float mn[3] = { 9, 9, 9 }, mx[3] = { -9, -9, -9 }; int i, k, any = 0; u32 idx = 0; u16 e[2]; float pal[4][3]; u8* q = f == F_DXT(1) ? out : out + 8;
    for (i = 0; i < 16; i++)
    {
        if (f == F_DXT(1) && c[i * 4 + 3] < 0.5f) { any = 1; continue; }
        for (k = 0; k < 3; k++) { if (c[i * 4 + k] < mn[k]) mn[k] = c[i * 4 + k]; if (c[i * 4 + k] > mx[k]) mx[k] = c[i * 4 + k]; }
    }
    if (mn[0] > 8) { mn[0] = mn[1] = mn[2] = mx[0] = mx[1] = mx[2] = 0; }
    // the diagonal of the box that fits the colours
    float cg = 0, cb = 0, m[3]; for (k = 0; k < 3; k++) m[k] = (mn[k] + mx[k]) * 0.5f;
    int big = 0; for (k = 1; k < 3; k++) if (mx[k] - mn[k] > mx[big] - mn[big]) big = k;
    int o1 = (big + 1) % 3, o2 = (big + 2) % 3;
    for (i = 0; i < 16; i++) { cg += (c[i * 4 + big] - m[big]) * (c[i * 4 + o1] - m[o1]); cb += (c[i * 4 + big] - m[big]) * (c[i * 4 + o2] - m[o2]); }
    if (cg < 0) { float t = mn[o1]; mn[o1] = mx[o1]; mx[o1] = t; }
    if (cb < 0) { float t = mn[o2]; mn[o2] = mx[o2]; mx[o2] = t; }
    e[0] = (u16)(unorm(mx[0], 31) << 11 | unorm(mx[1], 63) << 5 | unorm(mx[2], 31)); e[1] = (u16)(unorm(mn[0], 31) << 11 | unorm(mn[1], 63) << 5 | unorm(mn[2], 31));
    if (any ? e[0] > e[1] : e[0] < e[1]) { u16 t = e[0]; e[0] = e[1]; e[1] = t; }
    for (i = 0; i < 2; i++) { u32 v = rgb565(e[i]); pal[i][0] = (float)((v >> 16) & 255) / 255; pal[i][1] = (float)((v >> 8) & 255) / 255; pal[i][2] = (float)(v & 255) / 255; }
    int four = f != F_DXT(1) || e[0] > e[1];
    for (k = 0; k < 3; k++) { pal[2][k] = four ? (2 * pal[0][k] + pal[1][k]) / 3 : (pal[0][k] + pal[1][k]) / 2; pal[3][k] = (pal[0][k] + 2 * pal[1][k]) / 3; }
    for (i = 0; i < 16; i++)
    {
        int best = 0, j; float d = 1e9f;
        if (any && c[i * 4 + 3] < 0.5f) best = 3;
        else for (j = 0; j < (four ? 4 : 3); j++) { float a = 0; for (k = 0; k < 3; k++) { float t = c[i * 4 + k] - pal[j][k]; a += t * t; } if (a < d) { d = a; best = j; } }
        idx |= (u32)best << (i * 2);
    }
    *(u16*)q = e[0]; *(u16*)(q + 2) = e[1]; *(u32*)(q + 4) = idx;
    if (f == F_DXT(1)) return;
    if (f <= F_DXT(3)) { for (i = 0; i < 8; i++) out[i] = (u8)(unorm(c[i * 8 + 3], 15) | unorm(c[i * 8 + 7], 15) << 4); return; }
    u32 lo = 255, hi = 0, bits[2] = { 0, 0 }, t[8];
    for (i = 0; i < 16; i++) { u32 a = unorm(c[i * 4 + 3], 255); if (a < lo) lo = a; if (a > hi) hi = a; }
    out[0] = (u8)hi; out[1] = (u8)lo; t[0] = hi; t[1] = lo;
    for (k = 1; k < 7; k++) t[k + 1] = ((u32)(7 - k) * hi + (u32)k * lo) / 7;
    if (hi > lo) for (i = 0; i < 16; i++) { u32 a = unorm(c[i * 4 + 3], 255), best = 0, d = 999, j; for (j = 0; j < 8; j++) { u32 z = a > t[j] ? a - t[j] : t[j] - a; if (z < d) { d = z; best = j; } } bits[i >> 3] |= best << ((i & 7) * 3); }
    for (i = 0; i < 6; i++) out[2 + i] = (u8)(bits[i / 3] >> ((i % 3) * 8));
}
static void img_write(u32 f, u8* bits, u32 pitch, int x0, int y0, int w, int h, const float* c)
{
    int x, y, i;
    if (fmt_dxt(f))
        for (y = 0; y < h; y += 4)
            for (x = 0; x < w; x += 4)
            {
                float b[64];
                for (i = 0; i < 16; i++) { int xx = x + (i & 3), yy = y + (i >> 2); if (xx >= w) xx = w - 1; if (yy >= h) yy = h - 1; memcpy(b + i * 4, c + (yy * w + xx) * 4, 16); }
                dxt_encode(f, b, bits + (u32)((y + y0) >> 2) * pitch + (u32)(((x + x0) >> 2) * fmt_block(f)));
            }
    else
        for (y = 0; y < h; y++) for (x = 0; x < w; x++) px_put(f, bits + (u32)(y + y0) * pitch + (u32)((x + x0) * fmt_bytes(f)), c + (y * w + x) * 4);
}
static float* img_scale(const float* s, int sw, int sh, int w, int h, u32 filter)
{
    float* o = (float*)mem_new((u32)(w * h) * 16 + 16); int x, y, i, j, point = (filter & 255) == 2;
    if (!o) return NULL;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++)
        {
            __m128 v = _mm_setzero_ps();
            int x0 = x * sw / w, x1 = (x + 1) * sw / w, y0 = y * sh / h, y1 = (y + 1) * sh / h;
            if (x1 <= x0) x1 = x0 + 1;
            if (y1 <= y0) y1 = y0 + 1;
            if (point) v = _mm_load_ps(s + (y0 * sw + x0) * 4);
            else if (w >= sw && h >= sh)
            {
                float fx = ((float)x + 0.5f) * (float)sw / (float)w - 0.5f, fy = ((float)y + 0.5f) * (float)sh / (float)h - 0.5f;
                int ix = ffloor(fx), iy = ffloor(fy); fx -= (float)ix; fy -= (float)iy;
#define AT(a, b) _mm_load_ps(s + (((b) < 0 ? 0 : (b) >= sh ? sh - 1 : (b)) * sw + ((a) < 0 ? 0 : (a) >= sw ? sw - 1 : (a))) * 4)
                __m128 a = AT(ix, iy), b = AT(ix + 1, iy), c = AT(ix, iy + 1), d = AT(ix + 1, iy + 1), X = _mm_set1_ps(fx);
                a = _mm_add_ps(a, _mm_mul_ps(_mm_sub_ps(b, a), X)); c = _mm_add_ps(c, _mm_mul_ps(_mm_sub_ps(d, c), X));
                v = _mm_add_ps(a, _mm_mul_ps(_mm_sub_ps(c, a), _mm_set1_ps(fy)));
            }
            else
            {
                for (j = y0; j < y1; j++) for (i = x0; i < x1; i++) v = _mm_add_ps(v, _mm_load_ps(s + (j * sw + i) * 4));
                v = _mm_mul_ps(v, _mm_set1_ps(1.0f / (float)((x1 - x0) * (y1 - y0))));
            }
            _mm_store_ps(o + (y * w + x) * 4, v);
        }
    return o;
}
// The heart of all loading functions
static int img_move(u32 df, u8* d, u32 dp, RECT dr, u32 sf, const u8* s, u32 sp, RECT sr, u32 filter, u32 key)
{
    int w = dr.r - dr.l, h = dr.b - dr.t, sw = sr.r - sr.l, sh = sr.b - sr.t, i;
    if (w <= 0 || h <= 0 || sw <= 0 || sh <= 0) return OK_;
    if (w == sw && h == sh && df == sf && !key && !((sr.l | sr.t | dr.l | dr.t) & (fmt_dxt(df) ? 3 : 0)))
    {
        u32 bl = fmt_dxt(df) ? (u32)fmt_block(df) : (u32)fmt_bytes(df), n = fmt_dxt(df) ? (u32)((w + 3) / 4) * bl : (u32)w * bl, q = fmt_dxt(df) ? 4 : 1, y;
        s += (u32)sr.t / q * sp + (u32)sr.l / q * bl; d += (u32)dr.t / q * dp + (u32)dr.l / q * bl;
        for (y = fmt_rows(df, h); y; y--, s += sp, d += dp) memcpy(d, s, n);
        return OK_;
    }
    if ((filter & 255) == 1 && (w != sw || h != sh)) { if (w > sw) w = sw; if (h > sh) h = sh; sw = w; sh = h; }      // no scaling
    float* a = img_read(sf, s, sp, sr.l, sr.t, sw, sh), *b = a;
    if (!a) return E_MEM;
    if (key)
    {
        u8 kb[4]; float k[4]; memcpy(kb, &key, 4);
        _mm_storeu_ps(k, px_getf(F_ARGB, kb));
        for (i = 0; i < sw * sh; i++) if (fabs_(a[i * 4] - k[0]) + fabs_(a[i * 4 + 1] - k[1]) + fabs_(a[i * 4 + 2] - k[2]) < 0.002f) a[i * 4] = a[i * 4 + 1] = a[i * 4 + 2] = a[i * 4 + 3] = 0;
    }
    if (w != sw || h != sh) { b = img_scale(a, sw, sh, w, h, filter); mem_del(a); if (!b) return E_MEM; }
    img_write(df, d, dp, dr.l, dr.t, w, h, b);
    mem_del(b);
    return OK_;
}

int STD D3DXGetImageInfoFromFileInMemory(const u8* p, u32 n, INFO* i)
{
    SRC s;
    if (!src_open(&s, p, n, 1)) return E_DATA;
    if (i) *i = s.i;
    mem_del(s.own);
    return OK_;
}
int STD D3DXLoadSurfaceFromMemory(void* d, const void* dpal, const RECT* dr, const u8* bits, u32 f, u32 pitch, const u32* pal, const RECT* sr, u32 filter, u32 key)
{
    u32 de[8]; LOCKED l; RECT q; u8* tmp = NULL; int r;
    (void)dpal;
    if (!d || !bits || !sr) return E_CALL;
    if (VT(d, 12, int, (void*, u32*))(d, de)) return E_CALL;
    if (dr) q = *dr; else { q.l = q.t = 0; q.r = (int)de[6]; q.b = (int)de[7]; }
    RECT s = *sr;
    if (f == F_P8 && pal)
    {
        int x, y, w = s.r - s.l, h = s.b - s.t;
        if (!(tmp = (u8*)mem_new((u32)(w * h) * 4))) return E_MEM;
        for (y = 0; y < h; y++) for (x = 0; x < w; x++) { u32 v = pal[bits[(u32)(y + s.t) * pitch + (u32)(x + s.l)]]; ((u32*)tmp)[y * w + x] = (v & 0xFF00FF00u) | (v & 255) << 16 | ((v >> 16) & 255); }
        bits = tmp; f = F_ARGB; pitch = (u32)w * 4; s.l = s.t = 0; s.r = w; s.b = h;
    }
    if ((!fmt_bytes(f) && !fmt_dxt(f)) || VT(d, 13, int, (void*, LOCKED*, const RECT*, u32))(d, &l, NULL, 0)) { mem_del(tmp); return E_CALL; }
    r = img_move(de[0], (u8*)l.bits, (u32)l.pitch, q, f, bits, pitch, s, filter, key);
    VT(d, 14, int, (void*))(d);
    mem_del(tmp);
    return r;
}
int STD D3DXLoadSurfaceFromSurface(void* d, const void* dpal, const RECT* dr, void* s, const void* spal, const RECT* sr, u32 filter, u32 key)
{
    u32 de[8]; LOCKED l; RECT q; int r;
    (void)spal;
    if (!d || !s || VT(s, 12, int, (void*, u32*))(s, de) || VT(s, 13, int, (void*, LOCKED*, const RECT*, u32))(s, &l, NULL, 0x10)) return E_CALL;
    if (sr) q = *sr; else { q.l = q.t = 0; q.r = (int)de[6]; q.b = (int)de[7]; }
    r = D3DXLoadSurfaceFromMemory(d, dpal, dr, (const u8*)l.bits, de[0], (u32)l.pitch, NULL, &q, filter, key);
    VT(s, 14, int, (void*))(s);
    return r;
}
int STD D3DXLoadSurfaceFromFileInMemory(void* d, const void* dpal, const RECT* dr, const u8* p, u32 n, const RECT* sr, u32 filter, u32 key, INFO* info)
{
    SRC s; RECT q; int r;
    if (!src_open(&s, p, n, 0)) return E_DATA;
    if (sr) q = *sr; else { q.l = q.t = 0; q.r = (int)s.i.w; q.b = (int)s.i.h; }
    r = D3DXLoadSurfaceFromMemory(d, dpal, dr, src_level(&s, 0, 0), s.i.fmt, level_size(s.i.fmt, (int)s.i.w, 1, 1), NULL, &q, filter, key);
    if (info) *info = s.i;
    mem_del(s.own);
    return r;
}

// Every level after `from` out of the one before. type: 3 texture, 4 volume, 5 cube
int STD D3DXFilterTexture(void* t, const void* pal, u32 from, u32 filter)
{
    u32 type, n, l; int f;
    (void)pal;
    if (!t) return E_CALL;
    type = VT(t, 10, u32, (void*))(t); n = VT(t, 13, u32, (void*))(t);
    if (from == 0xFFFFFFFFu) from = 0;
    if (filter == 0xFFFFFFFFu) filter = 5;
    if (from >= n) return E_CALL;
    if (type == 4)
    {
        for (l = from; l + 1 < n; l++)
        {
            u32 a[7], b[7], sb[3], db[3], z;
            VT(t, 17, int, (void*, u32, u32*))(t, l, a); VT(t, 17, int, (void*, u32, u32*))(t, l + 1, b);
            if (VT(t, 19, int, (void*, u32, u32*, const void*, u32))(t, l, sb, NULL, 0x10) || VT(t, 19, int, (void*, u32, u32*, const void*, u32))(t, l + 1, db, NULL, 0)) return E_CALL;
            RECT sr = { 0, 0, (int)a[4], (int)a[5] }, dr = { 0, 0, (int)b[4], (int)b[5] };
            for (z = 0; z < b[6]; z++) img_move(b[0], (u8*)db[2] + z * db[1], db[0], dr, a[0], (u8*)sb[2] + (z * 2 < a[6] ? z * 2 : a[6] - 1) * sb[1], sb[0], sr, filter, 0);
            VT(t, 20, int, (void*, u32))(t, l); VT(t, 20, int, (void*, u32))(t, l + 1);
        }
        return OK_;
    }
    for (f = 0; f < (type == 5 ? 6 : 1); f++)
        for (l = from; l + 1 < n; l++)
        {
            void *a = NULL, *b = NULL; int r;
            if (type == 5) { VT(t, 18, int, (void*, u32, u32, void**))(t, (u32)f, l, &a); VT(t, 18, int, (void*, u32, u32, void**))(t, (u32)f, l + 1, &b); }
            else { VT(t, 18, int, (void*, u32, void**))(t, l, &a); VT(t, 18, int, (void*, u32, void**))(t, l + 1, &b); }
            r = D3DXLoadSurfaceFromSurface(b, NULL, NULL, a, NULL, NULL, filter, 0);
            if (a) VT(a, 2, u32, (void*))(a);
            if (b) VT(b, 2, u32, (void*))(b);
            if (r) return r;
        }
    return OK_;
}

static u32 pow2(u32 n) { u32 p = 1; while (p < n) p <<= 1; return p; }
static u32 real_size(u32 want, u32 file) { return (want == 0 || want == 0xFFFFFFFFu) ? pow2(file) : (want == 0xFFFFFFFEu || want == 0xFFFFFFFDu) ? file : want; }
static int make(void* dev, int type, u32 w, u32 h, u32 d, u32 levels, u32 usage, u32 f, u32 pool, void** out)
{
    if (type == 5) return VT(dev, 25, int, (void*, u32, u32, u32, u32, u32, void**, void*))(dev, w, levels, usage, f, pool, out, NULL);
    if (type == 4) return VT(dev, 24, int, (void*, u32, u32, u32, u32, u32, u32, u32, void**, void*))(dev, w, h, d, levels, usage, f, pool, out, NULL);
    return VT(dev, 23, int, (void*, u32, u32, u32, u32, u32, u32, void**, void*))(dev, w, h, levels, usage, f, pool, out, NULL);
}
int STD D3DXCreateTexture(void* dev, u32 w, u32 h, u32 levels, u32 usage, u32 f, u32 pool, void** out)
{
    if (!dev || !out) return E_CALL;
    return make(dev, 3, w == 0xFFFFFFFFu ? 256 : w ? w : 1, h == 0xFFFFFFFFu ? 256 : h ? h : 1, 1, levels == 0xFFFFFFFFu ? 0 : levels, usage, f && f != 0xFFFFFFFFu ? f : F_ARGB, pool, out);
}
int STD D3DXCreateVolumeTexture(void* dev, u32 w, u32 h, u32 d, u32 levels, u32 usage, u32 f, u32 pool, void** out)
{
    if (!dev || !out) return E_CALL;
    return make(dev, 4, w, h, d, levels == 0xFFFFFFFFu ? 0 : levels, usage, f && f != 0xFFFFFFFFu ? f : F_ARGB, pool, out);
}
static int from_file(void* dev, int type, const u8* p, u32 n, u32 w, u32 h, u32 levels, u32 usage, u32 f, u32 pool, u32 filter, u32 mfilter, u32 key, INFO* info, void** out)
{
    SRC s; void* t = NULL; u32 l, have, d; int face, r;
    if (!dev || !out) return E_CALL;
    *out = NULL;
    if (!src_open(&s, p, n, 0)) return E_DATA;
    if ((type == 5) != (s.faces == 6)) { mem_del(s.own); return E_DATA; }
    if (filter == 0xFFFFFFFFu) filter = 4;
    if (mfilter == 0xFFFFFFFFu) mfilter = 5;
    w = real_size(w, s.i.w); h = real_size(h, s.i.h); d = type == 4 ? s.i.d : 1;
    if (levels == 0xFFFFFFFDu) levels = s.i.levels;
    if (levels == 0xFFFFFFFFu) levels = 0;
    if (!f || f == 0xFFFFFFFFu || f == 0xFFFFFFFDu) f = s.i.fmt == F_R8G8B8 ? F_XRGB : s.i.fmt;
    r = make(dev, type, w, h, d, levels, usage, f, pool, &t);
    if (r) { mem_del(s.own); return r; }
    have = VT(t, 13, u32, (void*))(t);
    for (l = 0; l < have && l < s.i.levels && !r; l++)
    {
        RECT sr = { 0, 0, lv(s.i.w, l), lv(s.i.h, l) }, dr = { 0, 0, lv(w, l), lv(h, l) };
        u32 sp = level_size(s.i.fmt, sr.r, 1, 1);
        if (l && (w != s.i.w || h != s.i.h)) break;             // scaled: the small levels are made again
        if (type == 4)
        {
            u32 b[3], z;
            if (VT(t, 19, int, (void*, u32, u32*, const void*, u32))(t, l, b, NULL, 0)) { r = E_CALL; break; }
            for (z = 0; z < (u32)lv(d, l); z++) img_move(f, (u8*)b[2] + z * b[1], b[0], dr, s.i.fmt, src_level(&s, 0, l) + z * level_size(s.i.fmt, sr.r, sr.b, 1), sp, sr, filter, key);
            VT(t, 20, int, (void*, u32))(t, l);
        }
        else for (face = 0; face < s.faces && !r; face++)
        {
            LOCKED k;
            r = type == 5 ? VT(t, 19, int, (void*, u32, u32, LOCKED*, const RECT*, u32))(t, (u32)face, l, &k, NULL, 0) : VT(t, 19, int, (void*, u32, LOCKED*, const RECT*, u32))(t, l, &k, NULL, 0);
            if (r) break;
            r = img_move(f, (u8*)k.bits, (u32)k.pitch, dr, s.i.fmt, src_level(&s, face, l), sp, sr, filter, key);
            if (type == 5) VT(t, 20, int, (void*, u32, u32))(t, (u32)face, l); else VT(t, 20, int, (void*, u32))(t, l);
        }
    }
    if (!r && l < have) r = D3DXFilterTexture(t, NULL, l - 1, mfilter);
    if (info) *info = s.i;
    mem_del(s.own);
    if (r) { VT(t, 2, u32, (void*))(t); return r; }
    *out = t;
    return OK_;
}
int STD D3DXCreateTextureFromFileInMemoryEx(void* dev, const u8* p, u32 n, u32 w, u32 h, u32 levels, u32 usage, u32 f, u32 pool, u32 filter, u32 mf, u32 key, INFO* info, void* pal, void** out)
{ (void)pal; return from_file(dev, 3, p, n, w, h, levels, usage, f, pool, filter, mf, key, info, out); }
int STD D3DXCreateCubeTextureFromFileInMemory(void* dev, const u8* p, u32 n, void** out) { return from_file(dev, 5, p, n, 0, 0, 0xFFFFFFFFu, 0, 0, 1, 0xFFFFFFFFu, 0xFFFFFFFFu, 0, NULL, out); }
int STD D3DXCreateVolumeTextureFromFileInMemory(void* dev, const u8* p, u32 n, void** out) { return from_file(dev, 4, p, n, 0, 0, 0xFFFFFFFFu, 0, 0, 1, 0xFFFFFFFFu, 0xFFFFFFFFu, 0, NULL, out); }

// ---------------------------------------------------------------------------------------------------------------
// Pictures into memory
// ---------------------------------------------------------------------------------------------------------------
typedef struct { const void* const* vt; int ref; u32 size; u8* data; } BUFFER;
static int STD bf_QI(BUFFER* b, const void* iid, void** out) { (void)iid; if (!out) return E_CALL; b->ref++; *out = b; return OK_; }
static int STD bf_AddRef(BUFFER* b) { return ++b->ref; }
static int STD bf_Release(BUFFER* b) { int r = --b->ref; if (r <= 0) { mem_del(b->data); mem_del(b); return 0; } return r; }
static void* STD bf_Ptr(BUFFER* b) { return b->data; }
static u32 STD bf_Size(BUFFER* b) { return b->size; }
static const void* const vt_buf[] = { (const void*)bf_QI, (const void*)bf_AddRef, (const void*)bf_Release, (const void*)bf_Ptr, (const void*)bf_Size };

// PNG with the pixels as they are ("stored" blocks). Programs read these files with a reader of their own, so a file
// asked for as PNG must be one: King's Bounty shows the picture of a saved game with libpng and stops at anything else
static u32 crc32(const u8* p, u32 n)
{
    static u32 t[256]; u32 c, i, k;
    if (!t[1]) for (i = 0; i < 256; i++) { for (c = i, k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; t[i] = c; }
    for (c = 0xFFFFFFFFu, i = 0; i < n; i++) c = t[(c ^ p[i]) & 255] ^ (c >> 8);
    return ~c;
}
static u8* be32(u8* p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; return p + 4; }
static u8* png_end(u8* chunk, u8* p) { be32(chunk, (u32)(p - chunk) - 8); return be32(p, crc32(chunk + 4, (u32)(p - chunk) - 4)); }
static u32 png_size(u32 w, u32 h, u32 bp) { u32 raw = h * (1 + w * bp); return 8 + 25 + 12 + 2 + raw + (raw / 65535 + 1) * 5 + 4 + 12; }
static u32 png_write(u8* o, const float* c, u32 w, u32 h, u32 bp)
{
    static const u8 sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
    u32 raw = h * (1 + w * bp), row = 1 + w * bp, at, x, y, s1 = 1, s2 = 0; u8 *p = o + 8, *k = p;
    memcpy(o, sig, 8);
    memcpy(p + 4, "IHDR", 4); be32(p + 8, w); be32(p + 12, h);
    p[16] = 8; p[17] = bp == 4 ? 6 : 2; p[18] = p[19] = p[20] = 0;
    p = k = png_end(k, p + 21);
    memcpy(p + 4, "IDAT", 4); p[8] = 0x78; p[9] = 1; p += 10;
    for (at = 0; at < raw; at++)
    {
        u8 v = 0;
        if (at % 65535 == 0)
        {
            u32 n = raw - at < 65535 ? raw - at : 65535;
            p[0] = at + n == raw; p[1] = (u8)n; p[2] = (u8)(n >> 8); p[3] = (u8)~n; p[4] = (u8)(~n >> 8); p += 5;
        }
        y = at / row; x = at % row;
        if (x)
        {
            u8 q[4]; u32 b = (x - 1) % bp;
            px_put(F_ARGB, q, c + (y * w + (x - 1) / bp) * 4);
            v = q[b == 3 ? 3 : 2 - b];
        }
        *p++ = v; s1 = (s1 + v) % 65521; s2 = (s2 + s1) % 65521;
    }
    p = k = png_end(k, be32(p, s2 << 16 | s1));
    memcpy(p + 4, "IEND", 4);
    return (u32)(png_end(k, p + 8) - o);
}

int STD D3DXSaveSurfaceToFileInMemory(BUFFER** out, u32 file, void* s, const void* pal, const RECT* rc)
{
    u32 de[8], head, bp, x, y; LOCKED l; RECT r; BUFFER* b; float* c;
    (void)pal;
    if (!out || !s || VT(s, 12, int, (void*, u32*))(s, de)) return E_CALL;
    *out = NULL;
    if (rc) r = *rc; else { r.l = r.t = 0; r.r = (int)de[6]; r.b = (int)de[7]; }
    u32 w = (u32)(r.r - r.l), h = (u32)(r.b - r.t);
    if (!(b = (BUFFER*)mem_new(sizeof(BUFFER)))) return E_MEM;
    b->vt = vt_buf; b->ref = 1;
    if (file != 2 && file != 3 && file != 4) file = 0;          // JPEG becomes BMP
    bp = file == 0 ? 3 : 4; head = file == 0 ? 54 : file == 2 ? 18 : 128;
    u32 row = file == 0 ? (w * 3 + 3) & ~3u : w * 4;
    b->size = head + row * h;
    if (file == 3) { bp = de[0] == F_XRGB || de[0] == F_R8G8B8 || de[0] == F_565 || de[0] == F_X555 ? 3 : 4; b->size = png_size(w, h, bp); }
    b->data = (u8*)mem_new(b->size + 16);
    if (!b->data || VT(s, 13, int, (void*, LOCKED*, const RECT*, u32))(s, &l, NULL, 0x10)) { bf_Release(b); return E_MEM; }
    c = img_read(de[0], (const u8*)l.bits, (u32)l.pitch, r.l, r.t, (int)w, (int)h);
    VT(s, 14, int, (void*))(s);
    if (!c) { bf_Release(b); return E_MEM; }
    u8* p = b->data;
    if (file == 3) { b->size = png_write(p, c, w, h, bp); mem_del(c); *out = b; return OK_; }
    if (file == 0)
    {
        u32 v[13] = { b->size, 0, 54, 40, w, h, 1 | 24 << 16, 0, row * h, 0, 0, 0, 0 };
        p[0] = 'B'; p[1] = 'M'; memcpy(p + 2, v, 52);
    }
    else if (file == 2) { p[2] = 2; p[12] = (u8)w; p[13] = (u8)(w >> 8); p[14] = (u8)h; p[15] = (u8)(h >> 8); p[16] = 32; p[17] = 0x28; }
    else { u32* q = (u32*)p; q[0] = 0x20534444; q[1] = 124; q[2] = 0x100F; q[3] = h; q[4] = w; q[5] = row; q[19] = 32; q[20] = 0x41; q[22] = 32; q[23] = 0xFF0000; q[24] = 0xFF00; q[25] = 0xFF; q[26] = 0xFF000000; q[27] = 0x1000; }
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) px_put(bp == 3 ? F_R8G8B8 : F_ARGB, p + head + (file == 0 ? h - 1 - y : y) * row + x * bp, c + (y * w + x) * 4);
    mem_del(c);
    *out = b;
    return OK_;
}
#ifndef __linux__
BOOL STD DllMain(void* h, u32 reason, void* r) { (void)h; (void)reason; (void)r; return 1; }
#endif
