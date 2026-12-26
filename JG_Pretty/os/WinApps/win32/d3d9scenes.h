// Small pictures of 128 x 128 points that use everything the graphics unit has to do. Each one is drawn by the
// graphics unit and by the processor, then compared ("d3d9test.exe compare"). Before including: dev, VT, fb().
#define SC 128
#define D_(i, ret, args) VT(dev, i, ret, args)
typedef struct { float x, y, z, rw; u32 c, c2; float t[2][4]; } PV;       // D3DFVF_XYZRHW | DIFFUSE | SPECULAR | TEX2, 4 numbers each
#define PVF (0x4u | 0x40 | 0x80 | 0x200 | 2u << 16 | 2u << 18)
static void *sc_rt, *sc_zs, *sc_tex[8], *sc_ps[8]; static u32 sc_seed;
static u32 sc_rnd(void) { sc_seed = sc_seed * 1103515245u + 12345; return (sc_seed >> 16) & 0x7FFF; }
static void rs(u32 a, u32 b) { D_(57, int, (void*, u32, u32))(dev, a, b); }
static void ts(u32 s, u32 a, u32 b) { D_(67, int, (void*, u32, u32, u32))(dev, s, a, b); }
static void ss(u32 s, u32 a, u32 b) { D_(69, int, (void*, u32, u32, u32))(dev, s, a, b); }
static void st(u32 s, void* t) { D_(65, int, (void*, u32, void*))(dev, s, t); }
static void sclear(u32 what, u32 color, float z, u32 s) { D_(43, int, (void*, u32, void*, u32, u32, float, u32))(dev, 0, NULL, what, color, z, s); }
static void up(int n, const PV* v) { D_(83, int, (void*, u32, u32, const void*, u32))(dev, 4, (u32)n, v, sizeof(PV)); }
static void target(void* s) { D_(37, int, (void*, u32, void*))(dev, 0, s); }
static void setps(void* s) { D_(107, int, (void*, void*))(dev, s); }
static void quad(float x0, float y0, float x1, float y1, float z, float rw, u32 c, float u, float v)     // texture coordinates 0 .. u, 0 .. v
{
    PV p[6]; int i; static const u8 at[6] = { 0, 1, 3, 0, 3, 2 };
    memset(p, 0, sizeof(p));
    for (i = 0; i < 6; i++)
    {
        int r = at[i] & 1, b = at[i] >> 1; PV* q = &p[i];
        q->x = (r ? x1 : x0) - 0.5f; q->y = (b ? y1 : y0) - 0.5f; q->z = z; q->rw = b ? rw : 1; q->c = r && b ? c ^ 0x00FF0000 : c; q->c2 = b ? 0x00402010 : 0x00001030;
        q->t[0][0] = q->t[1][1] = (float)r * u; q->t[0][1] = q->t[1][0] = (float)b * v; q->t[0][2] = (float)b * 0.7f; q->t[0][3] = 1 + (float)r; q->t[1][2] = 0.5f; q->t[1][3] = 1;
    }
    up(2, p);
}
static void sc_defaults(void)
{
    int i; static const u8 off[] = { 7, 15, 27, 28, 29, 52, 174, 185, 194, 195, 175, 206, 137 };
    for (i = 0; i < (int)sizeof(off); i++) rs(off[i], 0);
    rs(8, 3); rs(9, 2); rs(14, 1); rs(22, 1); rs(23, 4); rs(168, 15); rs(171, 1); rs(60, 0x80C0A040); rs(193, 0x60A03070); rs(35, 0); rs(140, 0); rs(34, 0x3060C0);
    rs(36, fb(0.2f)); rs(37, fb(0.9f)); rs(38, fb(1.5f)); rs(58, 255); rs(59, 255); rs(24, 128); rs(25, 8);
    for (i = 0; i < 4; i++)
    {
        ts((u32)i, 1, 1); ts((u32)i, 4, 1); ts((u32)i, 2, 2); ts((u32)i, 3, 1); ts((u32)i, 5, 2); ts((u32)i, 6, 1); ts((u32)i, 28, 1); ts((u32)i, 24, 0); ts((u32)i, 11, (u32)i); ts((u32)i, 32, 0x80204060); st((u32)i, NULL);
        ss((u32)i, 1, 1); ss((u32)i, 2, 1); ss((u32)i, 3, 1); ss((u32)i, 4, 0xFF20C040); ss((u32)i, 5, 2); ss((u32)i, 6, 2); ss((u32)i, 7, 0); ss((u32)i, 8, 0); ss((u32)i, 9, 0); ss((u32)i, 11, 0);
    }
    ts(0, 1, 2); ts(0, 2, 0); ts(0, 4, 2); ts(0, 5, 0);
    setps(NULL); D_(92, int, (void*, void*))(dev, NULL); D_(89, int, (void*, u32))(dev, PVF);
    target(sc_rt); D_(39, int, (void*, void*))(dev, sc_zs);
}
typedef struct { int pitch; u8* bits; } SCLOCK;
static void* sc_texture(int w, int h, u32 levels, u32 usage, u32 fmt, int bytes)       // filled with a pattern
{
    void* t = NULL; u32 l, n; int x, y; SCLOCK k;
    if (D_(23, int, (void*, u32, u32, u32, u32, u32, u32, void**, void*))(dev, (u32)w, (u32)h, levels, usage, fmt, usage ? 0 : 1, &t, NULL)) return NULL;
    if (usage) return t;
    n = VT(t, 13, u32, (void*))(t);
    for (l = 0; l < n; l++)
    {
        int lw = w >> l > 0 ? w >> l : 1, lh = h >> l > 0 ? h >> l : 1;
        if (VT(t, 19, int, (void*, u32, void*, void*, u32))(t, l, &k, NULL, 0)) continue;
        if ((fmt & 0xFFFFFF) == 0x545844) { for (y = 0; y < (lh + 3) / 4; y++) for (x = 0; x < (lw + 3) / 4 * bytes; x++) k.bits[y * k.pitch + x] = (u8)sc_rnd(); }
        else for (y = 0; y < lh; y++) for (x = 0; x < lw; x++)
        {
            u32 c = ((x * 8 / lw) ^ (y * 8 / lh)) & 1 ? 0xFF000000u | (u32)(x * 255 / lw) << 16 | (u32)(y * 255 / lh) << 8 | l * 60 : 0x80F0D0A0u ^ (l * 0x301040);
            u8* p = k.bits + y * k.pitch + x * bytes; int i;
            if (fmt == 113) { u16* q = (u16*)p; for (i = 0; i < 4; i++) q[i] = (u16)(0x3400 + ((c >> (i * 8)) & 255) * 8); }      // 16-bit floating point
            else if (fmt == 114) *(float*)p = (float)(c & 255) / 200.0f;
            else for (i = 0; i < bytes; i++) p[i] = (u8)(c >> (i * 8));
        }
        VT(t, 20, int, (void*, u32))(t, l);
    }
    return t;
}
static const u32 sc_ps11[] = { 0xFFFF0101, 66, 0xB00F0000, 66, 0xB00F0001, 5, 0x800F0000, 0xB0E40000, 0x90E40000, 2, 0x800F0000, 0x80E40000, 0xB1E40001, 0xFFFF };       // tex t0, t1; mul r0, t0, v0; add r0, r0, t1_bias
static const u32 sc_ps20[] = { 0xFFFF0200, 0x0200001F, 0x80000000, 0xB00F0000, 0x0200001F, 0x80000000, 0xB00F0001, 0x0200001F, 0x80000000, 0x900F0000, 0x0200001F, 0x90000000, 0xA00F0800, 0x0200001F, 0x90000000, 0xA00F0801,
    0x05000051, 0xA00F0004, 0x3F000000, 0x40000000, 0x3E800000, 0x3F800000, 0x03000042, 0x800F0000, 0xB0E40000, 0xA0E40800, 0x03000042, 0x800F0001, 0xB0E40001, 0xA0E40801,
    0x03000002, 0x800F0002, 0xB0E40000, 0xA1000004, 0x01000041, 0x800F0002,                                                                  // texkill t0 - 0.5
    0x04000012, 0x800F0000, 0xB0000001, 0x80E40000, 0x80E40001, 0x04000004, 0x800F0000, 0x80E40000, 0x90E40000, 0xA0E40000, 0x02000001, 0x800F0800, 0x80E40000, 0xFFFF };
static const u32 sc_psproj[] = { 0xFFFF0200, 0x0200001F, 0x80000000, 0xB00F0000, 0x0200001F, 0x90000000, 0xA00F0800, 0x03010042, 0x800F0000, 0xB0E40000, 0xA0E40800,      // texldp
    0x02000006, 0x80010001, 0xB0FF0000, 0x02000023, 0x80020001, 0x80000001, 0x02000001, 0x80080000, 0x80550001, 0x02000001, 0x800F0800, 0x80E40000, 0xFFFF };                  // rcp, abs
static const u32 sc_pscube[] = { 0xFFFF0200, 0x0200001F, 0x80000000, 0xB0070000, 0x0200001F, 0x98000000, 0xA00F0800, 0x03000042, 0x800F0000, 0xB0E40000, 0xA0E40800, 0x02000001, 0x800F0800, 0x80E40000, 0xFFFF };

#define SCENES 26
static const char* const sc_name[SCENES] = { "clear", "triangles", "depth", "texture smooth", "texture points", "mipmaps", "address modes", "DXT", "formats", "blending", "blending 2", "alpha test", "stencil", "fog vertex",
    "fog table", "texture stages", "stage constants", "shader 1.1", "shader 2.0", "projected", "draw to texture", "stretch", "cube map", "float target", "masks and bias", "lines and points" };
static void scene(int n)
{
    PV v[3 * 40]; int i, k; sc_seed = 77 + (u32)n;
    sc_defaults();
    sclear(7, 0xFF203040, 1.0f, 0);
    memset(v, 0, sizeof(v));
    for (i = 0; i < 120; i++) { v[i].x = (float)(sc_rnd() % 1600) / 10 - 16; v[i].y = (float)(sc_rnd() % 1600) / 10 - 16; v[i].z = (float)(sc_rnd() % 1000) / 1000; v[i].rw = 0.2f + (float)(sc_rnd() % 800) / 1000; v[i].c = sc_rnd() << 17 ^ sc_rnd() << 8 ^ sc_rnd(); }
    switch (n)
    {
        case 0:
        {
            RECT r = { 20, 30, 71, 99 };
            D_(43, int, (void*, u32, const void*, u32, u32, float, u32))(dev, 1, &r, 7, 0x80FF8010, 0.5f, 9);
            rs(7, 1); quad(0, 0, 128, 128, 0.7f, 1, 0xFF00FF00, 1, 1);                              // only outside of the cleared part
            rs(7, 0); rs(52, 1); rs(56, 3); rs(57, 9); quad(40, 0, 60, 128, 0, 1, 0xFF0000FF, 1, 1);   // only inside
            break;
        }
        case 1: up(8, v); rs(9, 1); up(6, v + 24); break;
        case 2: rs(7, 1); for (i = 0; i < 120; i++) v[i].c |= 0xFF000000; up(20, v); rs(23, 5); rs(14, 0); up(10, v + 60); rs(23, 7); rs(14, 1); up(10, v + 90); break;
        case 3: st(0, sc_tex[0]); ts(0, 1, 4); ts(0, 2, 2); ts(0, 3, 0); quad(0, 0, 128, 128, 0, 0.3f, 0xFFFFC080, 2.3f, 1.7f); break;
        case 4: st(0, sc_tex[0]); ts(0, 2, 2); ss(0, 5, 1); ss(0, 6, 1); quad(3, 5, 120, 101, 0, 1, 0xFFFFFFFF, 1.0f, 1.0f); break;
        case 5: st(0, sc_tex[0]); ts(0, 2, 2); ss(0, 7, 2); quad(0, 0, 128, 64, 0, 0.1f, ~0u, 9, 9); ss(0, 7, 1); ss(0, 8, fb(-0.6f)); quad(0, 64, 64, 128, 0, 0.1f, ~0u, 9, 9); ss(0, 8, 0); ss(0, 9, 2); quad(64, 64, 128, 128, 0, 1, ~0u, 1, 1); break;
        case 6: st(0, sc_tex[0]); ts(0, 2, 2); for (i = 0; i < 8; i++) { static const u8 m[4] = { 1, 2, 3, 4 }; float x = (float)(i & 3) * 32, y = (float)(i >> 2) * 64; ss(0, 1, m[i & 3]); ss(0, 2, m[(i + (i >> 2)) & 3]); ss(0, 5, 1 + (u32)(i >> 2)); ss(0, 6, 1 + (u32)(i >> 2)); quad(x, y, x + 32, y + 64, 0, 1, ~0u, 3.1f, 2.9f); } break;
        case 7: for (i = 0; i < 3; i++) { st(0, sc_tex[1 + i]); ts(0, 2, 2); ts(0, 5, 2); rs(27, 1); rs(19, 5); rs(20, 6); quad((float)i * 42, 0, (float)i * 42 + 42, 128, 0, 0.6f, ~0u, 1.2f, 1.5f); } break;
        case 8:
        {
            static const u32 f[8][2] = { { 23, 2 }, { 26, 2 }, { 25, 2 }, { 50, 1 }, { 28, 1 }, { 51, 2 }, { 22, 4 }, { 113, 8 } };
            for (i = 0; i < 8; i++) { void* t = sc_texture(32, 32, 1, 0, f[i][0], (int)f[i][1]); float x = (float)(i & 3) * 32, y = (float)(i >> 2) * 64; st(0, t); ts(0, 2, 2); ts(0, 5, 2); rs(27, 1); rs(19, 5); rs(20, 6); quad(x, y, x + 32, y + 64, 0, 1, ~0u, 1, 1); st(0, NULL); if (t) VT(t, 2, int, (void*))(t); }
            break;
        }
        case 9: case 10:
            st(0, sc_tex[0]); ts(0, 2, 2); ts(0, 1, 4); ts(0, 3, 0); ts(0, 5, 2);
            quad(0, 0, 128, 128, 0, 1, 0xC0FF8040, 1, 1); rs(27, 1); st(0, NULL); ts(0, 1, 2); ts(0, 2, 0); ts(0, 5, 0);
            for (i = 0; i < 16; i++)
            {
                static const u8 b[16][3] = { { 2, 2, 1 }, { 5, 6, 1 }, { 5, 2, 1 }, { 9, 1, 1 }, { 1, 3, 1 }, { 10, 2, 1 }, { 2, 4, 3 }, { 2, 2, 2 }, { 9, 3, 1 }, { 11, 2, 1 }, { 14, 15, 1 }, { 1, 1, 4 }, { 1, 1, 5 }, { 7, 8, 1 }, { 6, 5, 1 }, { 2, 10, 1 } };
                float x = (float)(i & 3) * 32, y = (float)(i >> 2) * 32;
                rs(19, b[i][0]); rs(20, b[i][1]); rs(171, b[i][2]);
                if (n == 10) { rs(206, 1); rs(207, b[15 - i][0] == 11 ? 2 : b[15 - i][0]); rs(208, b[15 - i][1]); rs(209, b[(i + 5) & 15][2]); }
                quad(x, y, x + 32, y + 32, 0, 1, 0x90604080, 1, 1);
            }
            break;
        case 11: rs(15, 1); for (i = 0; i < 8; i++) { rs(25, (u32)i + 1); quad((float)i * 16, 0, (float)i * 16 + 16, 64, 0, 1, 0x80FFFF00, 1, 1); v[0].x = v[2].x = (float)i * 16; v[1].x = v[0].x + 16; v[0].y = v[1].y = 64; v[2].y = 128; v[0].c = 0x00FF00FF; v[1].c = 0xFFFF00FF; v[2].c = 0xFF00FFFF; v[0].rw = v[1].rw = v[2].rw = 1; up(1, v); } break;
        case 12:
            rs(52, 1); rs(7, 1); rs(14, 0);
            for (i = 0; i < 8; i++) { rs(56, 8); rs(57, 0xF0 + (u32)i); rs(55, 1 + (u32)i); rs(54, 8 - (u32)i); rs(53, 1); rs(168, 0); quad((float)i * 16, 0, (float)i * 16 + 16, 128, 0.5f, 1, ~0u, 1, 1); up(3, v + i * 9); }
            rs(185, 1); rs(55, 7); rs(188, 8); rs(189, 8); rs(59, 0x7F); up(20, v + 60); rs(185, 0);
            rs(168, 15); rs(7, 0); rs(55, 1); rs(54, 1); rs(56, 7); for (i = 0; i < 8; i++) { rs(57, 0xE0 >> i); rs(56, 2 + (u32)(i % 6)); rs(58, 0xFF >> i); quad(0, (float)i * 16, 128, (float)i * 16 + 16, 0, 1, 0xFF000000u | (u32)i * 0x1F2F0F, 1, 1); }
            break;
        case 13: rs(28, 1); for (i = 0; i < 60; i++) { v[i].c2 = sc_rnd() << 17; } up(20, v); break;
        case 14: rs(28, 1); for (i = 0; i < 4; i++) { rs(35, (u32)(i & 3) ? (u32)(i & 3) : 3); if (!i) { rs(36, fb(0.9f)); rs(37, fb(0.1f)); } else { rs(36, fb(0.2f)); rs(37, fb(1.4f)); } quad((float)i * 32, 0, (float)i * 32 + 32, 128, (float)i * 0.25f, 0.4f, 0xFFFFE020, 1, 1); } break;
        case 15:
            for (i = 0; i < 24; i++)
            {
                static const u8 op[24] = { 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 18, 19, 20, 21, 24, 25, 26, 4, 17 }; float x = (float)(i % 6) * 21, y = (float)(i / 6) * 32;
                if (op[i] == 17) continue;
                st(0, sc_tex[0]); st(1, sc_tex[2]); ts(0, 1, 4); ts(0, 2, 2); ts(0, 3, 0); ts(0, 4, 2); ts(0, 5, 2); ts(1, 1, op[i]); ts(1, 2, 2); ts(1, 3, 1); ts(1, 26, i & 1 ? 3 : 0x30); ts(1, 4, op[i] == 24 ? 4 : op[i]); ts(1, 5, 2); ts(1, 6, 0x11);
                quad(x, y, x + 21, y + 32, 0, 0.5f, 0xA0C0A060, 1, 1);
            }
            break;
        case 16: rs(29, 1); st(0, sc_tex[0]); for (i = 0; i < 4; i++) { ts(0, 1, 7); ts(0, 2, 2); ts(0, 3, (u32)(i == 0 ? 3 : i == 1 ? 6 : i == 2 ? 4 : 0x13)); ts(0, 28, i == 3 ? 5 : 1); ts(1, 1, i == 3 ? 4 : 1); ts(1, 2, 5); ts(1, 3, 0); quad((float)i * 32, 0, (float)i * 32 + 32, 128, 0, 0.5f, 0xFF806020, 1, 1); } break;
        case 17: st(0, sc_tex[0]); st(1, sc_tex[1]); setps(sc_ps[0]); quad(0, 0, 128, 128, 0, 0.4f, 0xFFFFC0A0, 1.5f, 1.5f); break;
        case 18: { float c[4] = { 0.1f, 0.2f, 0.05f, 0 }; st(0, sc_tex[0]); st(1, sc_tex[3]); setps(sc_ps[1]); D_(109, int, (void*, u32, const float*, u32))(dev, 0, c, 1); rs(7, 1); quad(0, 0, 128, 128, 0.4f, 0.4f, 0xFFA0C0FF, 2, 2); setps(NULL); st(0, NULL); quad(0, 0, 128, 128, 0.6f, 1, 0xFF404040, 1, 1); break; }
        case 19: st(0, sc_tex[0]); setps(sc_ps[2]); rs(27, 1); rs(19, 5); rs(20, 6); quad(0, 0, 128, 128, 0, 0.5f, ~0u, 1.4f, 1.8f); break;
        case 20:
        {
            void *t = sc_texture(64, 64, 1, 1, 21, 4), *s = NULL;
            if (!t || VT(t, 18, int, (void*, u32, void**))(t, 0, &s)) break;
            D_(39, int, (void*, void*))(dev, NULL); target(s); sclear(1, 0xFF00A0A0, 1, 0); up(6, v);
            target(sc_rt); st(0, t); ts(0, 2, 2); quad(8, 8, 100, 90, 0, 0.7f, ~0u, 1, 1);
            st(0, NULL); target(s); quad(10, 10, 50, 50, 0, 1, 0xFFFF00FF, 1, 1); target(sc_rt); st(0, t); quad(64, 64, 128, 128, 0, 1, ~0u, 1, 1);
            st(0, NULL); VT(s, 2, int, (void*))(s); VT(t, 2, int, (void*))(t);
            break;
        }
        case 21:
        {
            void *t = sc_texture(64, 64, 1, 1, 21, 4), *s = NULL; RECT a = { 10, 4, 100, 120 }, b = { 3, 5, 60, 61 }, d = { 70, 70, 127, 126 };
            if (!t || VT(t, 18, int, (void*, u32, void**))(t, 0, &s)) break;
            up(20, v); D_(34, int, (void*, void*, const void*, void*, const void*, u32))(dev, sc_rt, &a, s, NULL, 2); up(6, v + 60); D_(34, int, (void*, void*, const void*, void*, const void*, u32))(dev, s, &b, sc_rt, &d, 1);
            VT(s, 2, int, (void*))(s); VT(t, 2, int, (void*))(t);
            break;
        }
        case 22:
        {
            void* t = NULL; SCLOCK l; int f, x, y;
            if (D_(25, int, (void*, u32, u32, u32, u32, u32, void**, void*))(dev, 32, 0, 0, 21, 1, &t, NULL)) break;
            for (f = 0; f < 6; f++) for (k = 0; k < 6; k++) { if (VT(t, 19, int, (void*, u32, u32, void*, void*, u32))(t, (u32)f, (u32)k, &l, NULL, 0)) continue; int w = 32 >> k; for (y = 0; y < w; y++) for (x = 0; x < w; x++) *(u32*)(l.bits + y * l.pitch + x * 4) = 0xFF000000u | (u32)f << 21 | (u32)(x * 255 / w) << 8 | (u32)(y * 255 / w); VT(t, 20, int, (void*, u32, u32))(t, (u32)f, (u32)k); }
            st(0, t); ss(0, 5, 1); ss(0, 6, 1); setps(sc_ps[3]);
            for (i = 0; i < 6; i++) { static const signed char q[4][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 } }; static const u8 at[6] = { 0, 1, 3, 0, 3, 2 }; int ax = i / 2; for (k = 0; k < 6; k++) { PV* p = &v[k]; int r = q[at[k]][0], b = q[at[k]][1]; p->x = (float)(i % 3 * 42 + r * 42) - 0.5f; p->y = (float)(i / 3 * 64 + b * 64) - 0.5f; p->z = 0; p->rw = 1; p->t[0][ax] = i & 1 ? -1.0f : 1.0f; p->t[0][(ax + 1) % 3] = (float)r * 1.8f - 0.9f; p->t[0][(ax + 2) % 3] = (float)b * 1.8f - 0.9f; } up(2, v); }
            st(0, NULL); VT(t, 2, int, (void*))(t);
            break;
        }
        case 23:
        {
            void *t = sc_texture(64, 64, 1, 1, 113, 8), *s = NULL;
            if (!t || VT(t, 18, int, (void*, u32, void**))(t, 0, &s)) break;
            D_(39, int, (void*, void*))(dev, NULL); target(s); sclear(1, 0x40203040, 1, 0); up(6, v); rs(27, 1); rs(19, 2); rs(20, 2); up(6, v + 18); rs(27, 0);
            target(sc_rt); st(0, t); ts(0, 2, 2); ss(0, 5, 1); ss(0, 6, 1); quad(0, 0, 128, 128, 0, 1, ~0u, 1, 1);
            st(0, NULL); VT(s, 2, int, (void*))(s); VT(t, 2, int, (void*))(t);
            break;
        }
        case 24:
        {
            RECT r = { 13, 7, 90, 77 };
            rs(168, 5); up(6, v); rs(168, 10); up(6, v + 18); rs(168, 15);
            D_(75, int, (void*, const void*))(dev, &r); rs(174, 1); up(4, v + 36); rs(174, 0);
            rs(7, 1); quad(20, 90, 110, 120, 0.5f, 1, 0xFFFF0000, 1, 1); rs(195, fb(-0.001f)); quad(30, 85, 60, 125, 0.5005f, 1, 0xFF00FF00, 1, 1); rs(195, fb(0.001f)); quad(70, 85, 100, 125, 0.4995f, 1, 0xFF0000FF, 1, 1); rs(195, 0);
            break;
        }
        case 25: D_(83, int, (void*, u32, u32, const void*, u32))(dev, 2, 12, v, sizeof(PV)); rs(154, fb(7)); D_(83, int, (void*, u32, u32, const void*, u32))(dev, 1, 20, v + 30, sizeof(PV)); break;
    }
}
static int sc_prepare(void)
{
    static const u32* const p[4] = { sc_ps11, sc_ps20, sc_psproj, sc_pscube }; int i, bad = 0;
    sc_seed = 5;
    bad |= D_(28, int, (void*, u32, u32, u32, u32, u32, BOOL, void**, void*))(dev, SC, SC, 21, 0, 0, 1, &sc_rt, NULL);
    bad |= D_(29, int, (void*, u32, u32, u32, u32, u32, BOOL, void**, void*))(dev, SC, SC, 75, 0, 0, 1, &sc_zs, NULL);
    sc_tex[0] = sc_texture(64, 32, 0, 0, 21, 4);
    for (i = 0; i < 3; i++) sc_tex[1 + i] = sc_texture(32, 32, 0, 0, i == 0 ? 0x31545844u : i == 1 ? 0x33545844u : 0x35545844u, i ? 16 : 8);
    for (i = 0; i < 4; i++) { int r = D_(106, int, (void*, const u32*, void**))(dev, p[i], &sc_ps[i]); if (r) { log_hex("d3d9test: shader ", (u32)i); bad = 1; } }
    return bad;
}
static u32 sc_visible;
static int sc_render(int n, u32* out)                          // the picture as 32-bit colours
{
    SCLOCK l; int y; void* q = NULL;
    if (VT(sc_rt, 13, int, (void*, void*, const void*, u32))(sc_rt, &l, NULL, 0)) return 0;
    for (y = 0; y < SC; y++) memset(l.bits + y * l.pitch, 0x5A + y, SC * 4);      // nothing of the last picture may remain
    VT(sc_rt, 14, int, (void*))(sc_rt);
    D_(118, int, (void*, u32, void**))(dev, 9, &q);
    if (q) VT(q, 6, int, (void*, u32))(q, 2);
    scene(n);
    if (q) { VT(q, 6, int, (void*, u32))(q, 1); VT(q, 7, int, (void*, void*, u32, u32))(q, &sc_visible, 4, 1); VT(q, 2, int, (void*))(q); }
    if (VT(sc_rt, 13, int, (void*, void*, const void*, u32))(sc_rt, &l, NULL, 0x10)) return 0;
    for (y = 0; y < SC; y++) memcpy(out + y * SC, l.bits + y * l.pitch, SC * 4);
    VT(sc_rt, 14, int, (void*))(sc_rt);
    return 1;
}
static void sc_compare(const u32* a, const u32* b, u32 r[3])   // points that differ by more than 3 and by more than 24 steps, largest difference
{
    int i, k; r[0] = r[1] = r[2] = 0;
    for (i = 0; i < SC * SC; i++)
    {
        int m = 0;
        for (k = 0; k < 32; k += 8) { int d = (int)((a[i] >> k) & 255) - (int)((b[i] >> k) & 255); if (d < 0) d = -d; if (d > m) m = d; }
        if (m > 3) r[0]++;
        if (m > 24) r[1]++;
        if ((u32)m > r[2]) r[2] = (u32)m;
    }
}
