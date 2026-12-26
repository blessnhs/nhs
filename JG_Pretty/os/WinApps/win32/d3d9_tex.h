// Pictures: formats, DXT blocks, texture sampling for 2x2 pixels at a time
enum { F_R8G8B8 = 20, F_ARGB, F_XRGB, F_565, F_X555, F_1555, F_4444, F_332, F_A8, F_A332, F_X444, F_A2BGR10, F_ABGR, F_XBGR, F_G16R16, F_A2RGB10, F_ABGR16,
       F_P8 = 41, F_L8 = 50, F_A8L8, F_A4L4, F_V8U8 = 60, F_L6V5U5, F_X8L8V8U8, F_QWVU8, F_V16U16, F_D16L = 70, F_D32 = 71, F_D24S8 = 75, F_D24X8 = 77, F_D24X4S4 = 79,
       F_D16 = 80, F_L16 = 81, F_D32F = 82, F_D24FS8 = 83, F_QWVU16 = 110, F_R16F, F_G16R16F, F_ABGR16F, F_R32F, F_G32R32F, F_ABGR32F };
#define F_DXT(n) (0x00545844u | ((u32)('0' + (n)) << 24))

static int fmt_dxt(u32 f) { return (f & 0xFFFFFF) == 0x545844 && f >= F_DXT(1) && f <= F_DXT(5); }
static int fmt_block(u32 f) { return f == F_DXT(1) ? 8 : 16; }
static int fmt_depth(u32 f) { return f >= 70 && f <= 83 && f != F_L16; }
static int fmt_bytes(u32 f)         // 0: unknown
{
    switch (f)
    {
        case F_332: case F_A8: case F_P8: case F_L8: case F_A4L4: return 1;
        case F_565: case F_X555: case F_1555: case F_4444: case F_A332: case F_X444: case F_A8L8: case F_V8U8: case F_L6V5U5: case F_L16: case F_R16F: case F_D16: case F_D16L: return 2;
        case F_R8G8B8: return 3;
        case F_ARGB: case F_XRGB: case F_A2BGR10: case F_ABGR: case F_XBGR: case F_G16R16: case F_A2RGB10: case F_X8L8V8U8: case F_QWVU8: case F_V16U16: case F_G16R16F: case F_R32F:
        case F_D32: case F_D24S8: case F_D24X8: case F_D24X4S4: case F_D32F: case F_D24FS8: return 4;
        case F_ABGR16: case F_QWVU16: case F_ABGR16F: case F_G32R32F: return 8;
        case F_ABGR32F: return 16;
    }
    return 0;
}
static int fmt_wide(u32 f)          // more than 8 bits, or signed: read as float
{
    return f == F_A2BGR10 || f == F_A2RGB10 || f == F_G16R16 || f == F_ABGR16 || (f >= 60 && f <= 64) || f == F_L16 || (f >= 110 && f <= 116);
}
static u32 fmt_pitch(u32 f, int w) { return fmt_dxt(f) ? (u32)((w + 3) / 4) * (u32)fmt_block(f) : ((u32)(w * fmt_bytes(f)) + 3u) & ~3u; }
static u32 fmt_rows(u32 f, int h) { return fmt_dxt(f) ? (u32)((h + 3) / 4) : (u32)h; }

static float half_get(u16 h)
{
    union { u32 u; float f; } v;
    u32 e = (h >> 10) & 31, m = h & 1023;
    if (e == 0) { v.f = (float)m * 5.9604645e-8f; v.u |= (u32)(h & 0x8000) << 16; return v.f; }
    v.u = ((u32)(h & 0x8000) << 16) | ((e == 31 ? 255 : e + 112) << 23) | (m << 13);
    return v.f;
}
static u16 half_put(float f)
{
    union { float f; u32 u; } v = { f };
    u32 s = (v.u >> 16) & 0x8000;
    int e = (int)((v.u >> 23) & 255) - 112;
    if (e >= 31) return (u16)(s | (((v.u & 0x7FFFFFFF) > 0x7F800000) ? 0 : 0x7BFF));
    if (e <= 0) return (u16)(e < -10 ? s : s | (((v.u & 0x7FFFFF) | 0x800000) >> (14 - e)));
    return (u16)(s | ((u32)e << 10) | ((v.u >> 13) & 1023));
}

static u32 rgb565(u32 v) { u32 r = v >> 11, g = (v >> 5) & 63, b = v & 31; return 0xFF000000u | ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2); }

static void dxt_decode(u32 f, const u8* p, u32* out)
{
    u32 c[4], i, k, bits;
    const u8* q = f == F_DXT(1) ? p : p + 8;
    u32 a = *(const u16*)q, b = *(const u16*)(q + 2);
    c[0] = rgb565(a); c[1] = rgb565(b); c[2] = c[3] = 0;
    for (i = 0; i < 24; i += 8)
    {
        u32 x = (c[0] >> i) & 255, y = (c[1] >> i) & 255;
        if (f != F_DXT(1) || a > b) { c[2] |= ((2 * x + y) / 3) << i; c[3] |= ((x + 2 * y) / 3) << i; }
        else c[2] |= ((x + y) / 2) << i;
    }
    c[2] |= 0xFF000000u;
    if (f != F_DXT(1) || a > b) c[3] |= 0xFF000000u;
    for (i = 0, bits = *(const u32*)(q + 4); i < 16; i++, bits >>= 2) out[i] = c[bits & 3];
    if (f == F_DXT(1)) return;
    if (f <= F_DXT(3))
        for (i = 0; i < 16; i++) out[i] = (out[i] & 0xFFFFFF) | (((u32)((p[i / 2] >> ((i & 1) * 4)) & 15) * 17) << 24);
    else
    {
        u32 t[8]; u32 lo = p[2] | (u32)p[3] << 8 | (u32)p[4] << 16, hi = p[5] | (u32)p[6] << 8 | (u32)p[7] << 16;
        t[0] = p[0]; t[1] = p[1];
        if (t[0] > t[1]) for (k = 1; k < 7; k++) t[k + 1] = ((7 - k) * t[0] + k * t[1]) / 7;
        else { for (k = 1; k < 5; k++) t[k + 1] = ((5 - k) * t[0] + k * t[1]) / 5; t[6] = 0; t[7] = 255; }
        for (i = 0; i < 16; i++) { u32 n = i < 8 ? (lo >> (i * 3)) & 7 : (hi >> ((i - 8) * 3)) & 7; out[i] = (out[i] & 0xFFFFFF) | (t[n] << 24); }
    }
}

// One pixel in A8R8G8B8 for the formats with at most 8 bits
static u32 px_get8(u32 f, const u8* p)
{
    u32 v;
    switch (f)
    {
        case F_ARGB: return *(const u32*)p;
        case F_XRGB: return *(const u32*)p | 0xFF000000u;
        case F_R8G8B8: return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | 0xFF000000u;
        case F_565: return rgb565(*(const u16*)p);
        case F_X555: case F_1555: v = *(const u16*)p; { u32 r = (v >> 10) & 31, g = (v >> 5) & 31, b = v & 31;
            return ((f == F_X555 || (v & 0x8000)) ? 0xFF000000u : 0) | (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2); }
        case F_4444: case F_X444: v = *(const u16*)p; return (f == F_X444 ? 0xFF000000u : (v >> 12) * 0x11000000u) | ((v >> 8) & 15) * 0x110000u | ((v >> 4) & 15) * 0x1100u | (v & 15) * 0x11u;
        case F_332: v = *p; return 0xFF000000u | ((v >> 5) * 73 >> 1) << 16 | (((v >> 2) & 7) * 73 >> 1) << 8 | (v & 3) * 85;
        case F_A8: return (u32)*p << 24;
        case F_ABGR: case F_XBGR: v = *(const u32*)p; return (v & 0xFF00FF00u) | ((v & 255) << 16) | ((v >> 16) & 255) | (f == F_XBGR ? 0xFF000000u : 0);
        case F_L8: case F_P8: return *p * 0x010101u | 0xFF000000u;
        case F_A8L8: return p[0] * 0x010101u | (u32)p[1] << 24;
        case F_A4L4: return (*p & 15) * 0x111111u | (u32)(*p >> 4) * 0x11000000u;
    }
    return 0xFFFF00FFu;
}
static __m128 px_getf(u32 f, const u8* p)       // red, green, blue, alpha
{
    const u16* w = (const u16*)p; const short* s = (const short*)p; const float* fl = (const float*)p;
    u32 v;
    switch (f)
    {
        case F_R32F: return _mm_setr_ps(fl[0], 1, 1, 1);
        case F_G32R32F: return _mm_setr_ps(fl[0], fl[1], 1, 1);
        case F_ABGR32F: return _mm_loadu_ps(fl);
        case F_R16F: return _mm_setr_ps(half_get(w[0]), 1, 1, 1);
        case F_G16R16F: return _mm_setr_ps(half_get(w[0]), half_get(w[1]), 1, 1);
        case F_ABGR16F: return _mm_setr_ps(half_get(w[0]), half_get(w[1]), half_get(w[2]), half_get(w[3]));
        case F_G16R16: return _mm_setr_ps(w[0] / 65535.0f, w[1] / 65535.0f, 1, 1);
        case F_ABGR16: return _mm_setr_ps(w[0] / 65535.0f, w[1] / 65535.0f, w[2] / 65535.0f, w[3] / 65535.0f);
        case F_L16: { float l = w[0] / 65535.0f; return _mm_setr_ps(l, l, l, 1); }
        case F_V8U8: return _mm_setr_ps((signed char)p[0] / 127.0f, (signed char)p[1] / 127.0f, 1, 1);
        case F_L6V5U5: v = w[0]; return _mm_setr_ps(((int)(v << 27) >> 27) / 15.0f, ((int)(v << 22) >> 27) / 15.0f, (v >> 10) / 63.0f, 1);
        case F_X8L8V8U8: return _mm_setr_ps((signed char)p[0] / 127.0f, (signed char)p[1] / 127.0f, p[2] / 255.0f, 1);
        case F_QWVU8: return _mm_setr_ps((signed char)p[0] / 127.0f, (signed char)p[1] / 127.0f, (signed char)p[2] / 127.0f, (signed char)p[3] / 127.0f);
        case F_V16U16: return _mm_setr_ps(s[0] / 32767.0f, s[1] / 32767.0f, 1, 1);
        case F_QWVU16: return _mm_setr_ps(s[0] / 32767.0f, s[1] / 32767.0f, s[2] / 32767.0f, s[3] / 32767.0f);
        case F_A2BGR10: v = *(const u32*)p; return _mm_setr_ps((v & 1023) / 1023.0f, ((v >> 10) & 1023) / 1023.0f, ((v >> 20) & 1023) / 1023.0f, (v >> 30) / 3.0f);
        case F_A2RGB10: v = *(const u32*)p; return _mm_setr_ps(((v >> 20) & 1023) / 1023.0f, ((v >> 10) & 1023) / 1023.0f, (v & 1023) / 1023.0f, (v >> 30) / 3.0f);
    }
    v = px_get8(f, p);
    return _mm_mul_ps(_mm_setr_ps((float)((v >> 16) & 255), (float)((v >> 8) & 255), (float)(v & 255), (float)(v >> 24)), _mm_set1_ps(1 / 255.0f));
}
static u32 unorm(float x, float m) { return (u32)((x > 0 ? (x < 1 ? x : 1) : 0) * m + 0.5f); }
static void px_put(u32 f, u8* p, const float* c)
{
    switch (f)
    {
        case F_ARGB: case F_XRGB: *(u32*)p = unorm(c[2], 255) | unorm(c[1], 255) << 8 | unorm(c[0], 255) << 16 | unorm(c[3], 255) << 24; break;
        case F_ABGR: case F_XBGR: *(u32*)p = unorm(c[0], 255) | unorm(c[1], 255) << 8 | unorm(c[2], 255) << 16 | unorm(c[3], 255) << 24; break;
        case F_R8G8B8: p[0] = (u8)unorm(c[2], 255); p[1] = (u8)unorm(c[1], 255); p[2] = (u8)unorm(c[0], 255); break;
        case F_565: *(u16*)p = (u16)(unorm(c[2], 31) | unorm(c[1], 63) << 5 | unorm(c[0], 31) << 11); break;
        case F_X555: case F_1555: *(u16*)p = (u16)(unorm(c[2], 31) | unorm(c[1], 31) << 5 | unorm(c[0], 31) << 10 | unorm(c[3], 1) << 15); break;
        case F_4444: case F_X444: *(u16*)p = (u16)(unorm(c[2], 15) | unorm(c[1], 15) << 4 | unorm(c[0], 15) << 8 | unorm(c[3], 15) << 12); break;
        case F_A8: *p = (u8)unorm(c[3], 255); break;
        case F_L8: *p = (u8)unorm(c[0], 255); break;
        case F_A8L8: p[0] = (u8)unorm(c[0], 255); p[1] = (u8)unorm(c[3], 255); break;
        case F_L16: *(u16*)p = (u16)unorm(c[0], 65535); break;
        case F_V8U8: case F_QWVU8: { int i, n = f == F_V8U8 ? 2 : 4; for (i = 0; i < n; i++) p[i] = (u8)(int)(c[i] * 127.0f + (c[i] < 0 ? -0.5f : 0.5f)); break; }
        case F_G16R16: ((u16*)p)[0] = (u16)unorm(c[0], 65535); ((u16*)p)[1] = (u16)unorm(c[1], 65535); break;
        case F_ABGR16: { int i; for (i = 0; i < 4; i++) ((u16*)p)[i] = (u16)unorm(c[i], 65535); break; }
        case F_A2BGR10: *(u32*)p = unorm(c[0], 1023) | unorm(c[1], 1023) << 10 | unorm(c[2], 1023) << 20 | unorm(c[3], 3) << 30; break;
        case F_A2RGB10: *(u32*)p = unorm(c[2], 1023) | unorm(c[1], 1023) << 10 | unorm(c[0], 1023) << 20 | unorm(c[3], 3) << 30; break;
        case F_R16F: *(u16*)p = half_put(c[0]); break;
        case F_G16R16F: ((u16*)p)[0] = half_put(c[0]); ((u16*)p)[1] = half_put(c[1]); break;
        case F_ABGR16F: { int i; for (i = 0; i < 4; i++) ((u16*)p)[i] = half_put(c[i]); break; }
        case F_R32F: *(float*)p = c[0]; break;
        case F_G32R32F: ((float*)p)[0] = c[0]; ((float*)p)[1] = c[1]; break;
        case F_ABGR32F: memcpy(p, c, 16); break;
    }
}

#define MAX_LEVELS 13
typedef struct { u8* bits; int w, h, d; u32 pitch, slice; } IMG;
typedef struct {
    u32 fmt; int kind, levels; IMG img[6][MAX_LEVELS];      // kind: 0 plain, 1 cube, 2 volume
    void* gp; u8 cpuNew, gpuNew, gpuBad, linear;            // d3d9_gen9.h: the copy for the graphics unit
} PICTURE;

typedef struct {
    const PICTURE* pic;
    u32   addr[3];              // 1 wrap, 2 mirror, 3 clamp, 4 border, 5 mirror once
    int   mag, min, mip;        // 0 none, 1 point, 2 or more linear
    int   top, last, wide, block, proj, srgb, aniso;
    float bias;
    u32   border;
} SAMPLER;

#define BLOCKS 512
typedef struct { const u8* at; u32 gen; u32 px[16]; } BLOCK;
typedef struct TEXTHREAD { const SAMPLER* samp; BLOCK* cache; } TEXTHREAD;
static volatile u32 g_texGen = 1;           // changes whenever the program writes to a texture

static int wrap(int x, int n, u32 mode)     // -1: border
{
    switch (mode)
    {
        case 2:
            if (x < 0) x = -1 - x;
            x %= 2 * n;
            return x < n ? x : 2 * n - 1 - x;
        case 3: return x < 0 ? 0 : x >= n ? n - 1 : x;
        case 4: return (x < 0 || x >= n) ? -1 : x;
        case 5: if (x < 0) x = -1 - x; return x >= n ? n - 1 : x;
    }
    if (!(n & (n - 1))) return x & (n - 1);
    x %= n;
    return x < 0 ? x + n : x;
}

static inline u32 texel8(TEXTHREAD* th, const SAMPLER* s, const IMG* m, const u8* base, int x, int y)
{
    if ((x | y) < 0) return s->border;
    if (s->block)
    {
        const u8* p = base + (u32)(y >> 2) * m->pitch + (u32)(x >> 2) * (u32)s->block;
        BLOCK* b = &th->cache[((u32)p >> 3 ^ (u32)p >> 12) & (BLOCKS - 1)];
        if (b->at != p || b->gen != g_texGen) { dxt_decode(s->pic->fmt, p, b->px); b->at = p; b->gen = g_texGen; }
        return b->px[(y & 3) * 4 + (x & 3)];
    }
    const u8* r = base + (u32)y * m->pitch;
    if (s->pic->fmt == F_ARGB) return ((const u32*)r)[x];
    return px_get8(s->pic->fmt, r + x * fmt_bytes(s->pic->fmt));
}
static __m128 px_f(u32 v)       // to red, green, blue, alpha 0..1
{
    __m128i z = _mm_setzero_si128(), a = _mm_unpacklo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)v), z), z);
    return _mm_mul_ps(_mm_cvtepi32_ps(_mm_shuffle_epi32(a, 0xC6)), _mm_set1_ps(1 / 255.0f));
}

// one sample of one level
static __m128 tex_level(TEXTHREAD* th, const SAMPLER* s, const IMG* m, float u, float v, float w, int linear)
{
    const u8* base = m->bits;
    int x0, y0, x1, y1;
    if (!base) return _mm_setzero_ps();
    if (!(u > -8e6f && u < 8e6f)) u = 0;
    if (!(v > -8e6f && v < 8e6f)) v = 0;
    u *= (float)m->w; v *= (float)m->h;
    if (m->d > 1)
    {
        // two slices of a volume
        float z = (w > -1e5f && w < 1e5f ? w : 0) * (float)m->d - (linear ? 0.5f : 0);
        int z0 = ffloor(z), z1 = wrap(z0 + 1, m->d, s->addr[2]);
        float fz = z - (float)z0;
        IMG t = *m;
        t.d = 1;
        z0 = wrap(z0, m->d, s->addr[2]);
        __m128 a = px_f(s->border), b = a;
        u /= (float)m->w; v /= (float)m->h;
        if (z0 >= 0) { t.bits = m->bits + (u32)z0 * m->slice; a = tex_level(th, s, &t, u, v, 0, linear); }
        if (!linear) return a;
        if (z1 >= 0) { t.bits = m->bits + (u32)z1 * m->slice; b = tex_level(th, s, &t, u, v, 0, linear); }
        return _mm_add_ps(a, _mm_mul_ps(_mm_sub_ps(b, a), _mm_set1_ps(fz)));
    }
    if (!linear)
    {
        x0 = wrap(ffloor(u), m->w, s->addr[0]); y0 = wrap(ffloor(v), m->h, s->addr[1]);
        if (s->wide) return (x0 | y0) < 0 ? px_f(s->border) : px_getf(s->pic->fmt, base + (u32)y0 * m->pitch + x0 * fmt_bytes(s->pic->fmt));
        return px_f(texel8(th, s, m, base, x0, y0));
    }
    u -= 0.5f; v -= 0.5f;
    x0 = ffloor(u); y0 = ffloor(v);
    float fx = u - (float)x0, fy = v - (float)y0;
    x1 = wrap(x0 + 1, m->w, s->addr[0]); x0 = wrap(x0, m->w, s->addr[0]);
    y1 = wrap(y0 + 1, m->h, s->addr[1]); y0 = wrap(y0, m->h, s->addr[1]);
    if (s->wide)
    {
        u32 f = s->pic->fmt; int n = fmt_bytes(f);
        __m128 bo = px_f(s->border), X = _mm_set1_ps(fx);
        __m128 a = (x0 | y0) < 0 ? bo : px_getf(f, base + (u32)y0 * m->pitch + x0 * n), b = (x1 | y0) < 0 ? bo : px_getf(f, base + (u32)y0 * m->pitch + x1 * n);
        __m128 c = (x0 | y1) < 0 ? bo : px_getf(f, base + (u32)y1 * m->pitch + x0 * n), d = (x1 | y1) < 0 ? bo : px_getf(f, base + (u32)y1 * m->pitch + x1 * n);
        a = _mm_add_ps(a, _mm_mul_ps(_mm_sub_ps(b, a), X)); c = _mm_add_ps(c, _mm_mul_ps(_mm_sub_ps(d, c), X));
        return _mm_add_ps(a, _mm_mul_ps(_mm_sub_ps(c, a), _mm_set1_ps(fy)));
    }
    u32 a = texel8(th, s, m, base, x0, y0), b = texel8(th, s, m, base, x1, y0), c = texel8(th, s, m, base, x0, y1), d = texel8(th, s, m, base, x1, y1);
    int ix = (int)(fx * 256.0f);
    __m128i z = _mm_setzero_si128(), k = _mm_set1_epi32((256 - ix) | (ix << 16));
    __m128i t = _mm_madd_epi16(_mm_unpacklo_epi8(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)a), _mm_cvtsi32_si128((int)b)), z), k);
    __m128i o = _mm_madd_epi16(_mm_unpacklo_epi8(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)c), _mm_cvtsi32_si128((int)d)), z), k);
    __m128 T = _mm_cvtepi32_ps(t), O = _mm_cvtepi32_ps(o);
    T = _mm_mul_ps(_mm_add_ps(T, _mm_mul_ps(_mm_sub_ps(O, T), _mm_set1_ps(fy))), _mm_set1_ps(1.0f / (255.0f * 256.0f)));
    return _mm_shuffle_ps(T, T, 0xC6);
}

static float lod_log2(float x)              // log2 of x, near enough for the choice of a level
{
    union { float f; int i; } v = { x };
    return (float)(v.i - 0x3F800000) * (1.0f / 8388608.0f);
}

static void cube_face(const float* d, int* face, float* u, float* v, int fixed)
{
    float ax = fabs_(d[0]), ay = fabs_(d[1]), az = fabs_(d[2]), m, s, t;
    int f = fixed;
    if (f < 0) f = (ax >= ay && ax >= az) ? (d[0] >= 0 ? 0 : 1) : (ay >= az) ? (d[1] >= 0 ? 2 : 3) : (d[2] >= 0 ? 4 : 5);
    switch (f)
    {
        case 0: m = ax; s = -d[2]; t = -d[1]; break;
        case 1: m = ax; s = d[2];  t = -d[1]; break;
        case 2: m = ay; s = d[0];  t = d[2];  break;
        case 3: m = ay; s = d[0];  t = -d[2]; break;
        case 4: m = az; s = d[0];  t = -d[1]; break;
        default: m = az; s = -d[0]; t = -d[1]; break;
    }
    m = 0.5f / (m > 1e-20f ? m : 1e-20f);
    *face = f; *u = s * m + 0.5f; *v = t * m + 0.5f;
}

HELPER hp_tex(SHCTX* x, u32 arg)
{
    TEXTHREAD* th = (TEXTHREAD*)x->user;
    const SAMPLER* s = &th->samp[arg & 15];
    u32 fl = arg >> 8;
    __m128* in = x->r[R_TMP];
    __m128 out[4];
    float c[3][4] __attribute__((aligned(16))), wv[4] __attribute__((aligned(16)));
    int i, face[4] = { 0, 0, 0, 0 };
    if (!s->pic)
    {
        x->r[R_TMP + 1][0] = x->r[R_TMP + 1][1] = x->r[R_TMP + 1][2] = _mm_setzero_ps();
        x->r[R_TMP + 1][3] = x->one;
        return;
    }
    _mm_store_ps(wv, in[3]);
    if ((fl & 1) || ((fl & 8) && s->proj)) { __m128 q = _mm_div_ps(x->one, in[3]); in[0] = _mm_mul_ps(in[0], q); in[1] = _mm_mul_ps(in[1], q); in[2] = _mm_mul_ps(in[2], q); }
    if (fl & 4) { __m128 q = _mm_div_ps(x->one, in[2]); in[0] = _mm_mul_ps(in[0], q); in[1] = _mm_mul_ps(in[1], q); }
    _mm_store_ps(c[0], in[0]); _mm_store_ps(c[1], in[1]); _mm_store_ps(c[2], in[2]);
    const IMG* m = &s->pic->img[0][s->top];
    float dx[3], dy[3];
    if (s->pic->kind == 1)
    {
        float d[4][3], fu[4], fv[4];
        for (i = 0; i < 4; i++) { d[i][0] = c[0][i]; d[i][1] = c[1][i]; d[i][2] = c[2][i]; cube_face(d[i], &face[i], &c[0][i], &c[1][i], -1); }
        for (i = 0; i < 3; i++) { int f; cube_face(d[i], &f, &fu[i], &fv[i], face[0]); }
        dx[0] = fu[1] - fu[0]; dx[1] = fv[1] - fv[0]; dy[0] = fu[2] - fu[0]; dy[1] = fv[2] - fv[0]; dx[2] = dy[2] = 0;
    }
    else for (i = 0; i < 3; i++) { dx[i] = c[i][1] - c[i][0]; dy[i] = c[i][2] - c[i][0]; }
    dx[0] *= (float)m->w; dy[0] *= (float)m->w; dx[1] *= (float)m->h; dy[1] *= (float)m->h;
    float a = dx[0] * dx[0] + dx[1] * dx[1], b = dy[0] * dy[0] + dy[1] * dy[1];
    if (m->d > 1) { a += dx[2] * dx[2] * (float)(m->d * m->d); b += dy[2] * dy[2] * (float)(m->d * m->d); }
    if (b > a) a = b;
    float lod = (a > 1e-12f && a < 1e30f) ? 0.5f * lod_log2(a) : (a >= 1e30f ? 20.0f : -20.0f);
    lod += s->bias;
    if (fl & 2) lod += wv[0];
    int lin = (lod > 0 ? s->min : s->mag) >= 2, l0 = s->top, l1 = -1;
    float f = 0;
    if (lod > 0 && s->mip)
    {
        float top = (float)(s->last - s->top);
        if (lod > top) lod = top;
        if (s->mip >= 2) { int n = (int)lod; f = lod - (float)n; l0 += n; if (f > 0.02f && l0 < s->last) l1 = l0 + 1; }
        else l0 += (int)(lod + 0.5f);
    }
    for (i = 0; i < 4; i++)
    {
        out[i] = tex_level(th, s, &s->pic->img[face[i]][l0], c[0][i], c[1][i], c[2][i], lin);
        if (l1 >= 0)
            out[i] = _mm_add_ps(out[i], _mm_mul_ps(_mm_sub_ps(tex_level(th, s, &s->pic->img[face[i]][l1], c[0][i], c[1][i], c[2][i], lin), out[i]), _mm_set1_ps(f)));
    }
    _MM_TRANSPOSE4_PS(out[0], out[1], out[2], out[3]);
    if (s->srgb) for (i = 0; i < 3; i++) out[i] = _mm_and_ps(_mm_cmpgt_ps(out[i], _mm_setzero_ps()), v_exp2(_mm_mul_ps(v_log2(out[i]), _mm_set1_ps(2.2f))));
    for (i = 0; i < 4; i++) x->r[R_TMP + 1][i] = out[i];
}
