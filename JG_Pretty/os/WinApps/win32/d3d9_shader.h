// Direct3D 9 shaders (vs 1.1 - 2.0, ps 1.1 - 2.1) translated to SSE2 code that handles four vertices or a
// block of 2x2 pixels at a time. A register is four vectors: x of all four, then y, z and w.
#define R_TEMP  0       // r0-r31
#define R_IN    32      // v0-v15
#define R_TEX   48      // t0-t15 of pixel shaders, a0 of vertex shaders
#define R_OUT   64      // vs: position, fog, point size, 68/69 colors, 72-79 texture coordinates; ps: colors, 68 depth
#define R_TMP   96
#define R_COUNT 108     // 104: rows of a matrix by relative address

typedef struct SHCTX {
    __m128 r[R_COUNT][4];
    float  c[256][4];
    __m128 one, half, sign, absm, fmax, kill, two, four, eight, m2, m4, m8, sat8;
    void*  fn[8];                       // helper functions
    void*  user;
    const u32* stage;                   // bump matrices: [stage * 6]
} SHCTX;

typedef void (*SHFUNC)(SHCTX*);
typedef struct { u8 usage, index, reg, type; } SHDCL;

typedef struct {
    SHFUNC code;
    int    isPS, major, minor, count, usesKill, usesDepth, texFirst;
    u32    inputs;                      // vs: bit = v register read, ps: bits 0-1 colors, 8-15 texture coordinates
    u32    outputs;                     // vs: bits 0-1 colors, 8-15 texture coordinates, 16 fog, 17 point size
    u32    samplers;
    SHDCL  dcl[16];
    int    dclCount, defCount;
    struct { u32 reg; float v[4]; } def[64];
    u8*    pool;
    const u32* tokens; u32 serial;      // d3d9_gen9.h
} SHADER;

enum { H_REL, H_TEX, H_POW, H_EXP, H_LOG, H_BEM, H_SINCOS };

typedef struct { u8* p; u8* end; SHADER* s; const char* err; } GEN;

static void g1(GEN* g, u32 b) { if (g->p < g->end) *g->p = (u8)b; g->p++; }
static void g4(GEN* g, u32 v) { g1(g, v); g1(g, v >> 8); g1(g, v >> 16); g1(g, v >> 24); }
#define OFFC(f)  ((u32)__builtin_offsetof(SHCTX, f))
#define OFFR(reg, comp) ((u32)((reg) * 64 + (comp) * 16))
// op xmmA, xmmB   and   op xmmA, [ebx + off]
static void op_rr(GEN* g, int pre, int op, int a, int b) { if (pre) g1(g, pre); g1(g, 0x0F); g1(g, op); g1(g, 0xC0 | (a << 3) | b); }
static void op_rm(GEN* g, int pre, int op, int a, u32 off) { if (pre) g1(g, pre); g1(g, 0x0F); g1(g, op); g1(g, 0x83 | (a << 3)); g4(g, off); }
#define MOVAPS 0x28
#define STAPS  0x29
#define ADDPS  0x58
#define MULPS  0x59
#define SUBPS  0x5C
#define MINPS  0x5D
#define DIVPS  0x5E
#define MAXPS  0x5F
#define SQRTPS 0x51
#define ANDPS  0x54
#define ANDNPS 0x55
#define ORPS   0x56
#define XORPS  0x57
static void cmp_rr(GEN* g, int a, int b, int how) { op_rr(g, 0, 0xC2, a, b); g1(g, how); }     // 1 less, 2 less or equal, 5 not less
static void g_call(GEN* g, int fn, u32 arg)
{
    g1(g, 0x89); g1(g, 0xD9);                                   // mov ecx, ebx
    g1(g, 0xBA); g4(g, arg);                                    // mov edx, arg
    g1(g, 0xFF); g1(g, 0x93); g4(g, OFFC(fn) + (u32)fn * 4);    // call [ebx + fn]
}

static int src_reg(GEN* g, u32 t, int* isConst)
{
    int ty = ((t >> 28) & 7) | ((t >> 8) & 0x18), n = t & 0x7FF;
    *isConst = 0;
    switch (ty)
    {
        case 0:  if (n < 32) return R_TEMP + n; break;
        case 1:  if (n < 16) { if (g->s->isPS) g->s->inputs |= 1u << n; else g->s->inputs |= 1u << n; return R_IN + n; } break;
        case 2:  if (n < 256) { *isConst = 1; return n; } break;
        case 3:  if (n < 16) { if (g->s->isPS) g->s->inputs |= 0x100u << n; return R_TEX + n; } break;
    }
    g->err = "source register";
    return 0;
}
// loads one component of a source, with swizzle and modifier
static void src_load(GEN* g, int x, u32 t, int comp, int rel)
{
    int k, sw = (t >> (16 + comp * 2)) & 3, mod = (t >> 24) & 15, r;
    if (rel >= 0) op_rm(g, 0, MOVAPS, x, OFFR(rel, sw));
    else
    {
        r = src_reg(g, t, &k);
        if (k)
        {
            op_rm(g, 0xF3, 0x10, x, OFFC(c) + (u32)r * 16 + (u32)sw * 4);     // movss
            op_rr(g, 0, 0xC6, x, x); g1(g, 0);                                // shufps
        }
        else op_rm(g, 0, MOVAPS, x, OFFR(r, sw));
    }
    switch (mod)
    {
        case 0: break;
        case 1: op_rm(g, 0, XORPS, x, OFFC(sign)); break;
        case 2: op_rm(g, 0, SUBPS, x, OFFC(half)); break;
        case 3: op_rm(g, 0, SUBPS, x, OFFC(half)); op_rm(g, 0, XORPS, x, OFFC(sign)); break;
        case 4: case 5: op_rr(g, 0, ADDPS, x, x); op_rm(g, 0, SUBPS, x, OFFC(one)); if (mod == 5) op_rm(g, 0, XORPS, x, OFFC(sign)); break;
        case 6: op_rm(g, 0, XORPS, x, OFFC(sign)); op_rm(g, 0, ADDPS, x, OFFC(one)); break;
        case 7: case 8: op_rr(g, 0, ADDPS, x, x); if (mod == 8) op_rm(g, 0, XORPS, x, OFFC(sign)); break;
        case 9: case 10: break;     // divided by z or w: handled by the texture instructions
        case 11: op_rm(g, 0, ANDPS, x, OFFC(absm)); break;
        case 12: op_rm(g, 0, ORPS, x, OFFC(sign)); break;
        default: g->err = "source modifier";
    }
}
static int dst_reg(GEN* g, u32 t)
{
    int ty = ((t >> 28) & 7) | ((t >> 8) & 0x18), n = t & 0x7FF;
    SHADER* s = g->s;
    switch (ty)
    {
        case 0: if (n < 32) return R_TEMP + n; break;
        case 3: if (n < 16) return R_TEX + n; break;
        case 4: if (!s->isPS && n < 3) { if (n) s->outputs |= 0x8000u << n; return R_OUT + n; } break;
        case 5: if (!s->isPS && n < 2) { s->outputs |= 1u << n; return R_OUT + 4 + n; } break;
        case 6: if (!s->isPS && n < 8) { s->outputs |= 0x100u << n; return R_OUT + 8 + n; } break;
        case 8: if (s->isPS && n < 4) return R_OUT + n; break;
        case 9: if (s->isPS) { s->usesDepth = 1; return R_OUT + 4; } break;
    }
    g->err = "destination register";
    return 0;
}
// results: component i is in xmm(4 + i), or all of them in xmm4 (scalar)
static void dst_store(GEN* g, u32 t, int scalar, int forceSat)
{
    int r = dst_reg(g, t), m = (t >> 16) & 15, sh = (t >> 24) & 15, i;
    for (i = 0; i < 4; i++)
    {
        int x = scalar ? 4 : 4 + i;
        if (!((m >> i) & 1)) continue;
        if (sh && !(scalar && (m & ((1 << i) - 1))))
            op_rm(g, 0, MULPS, x, sh == 1 ? OFFC(two) : sh == 2 ? OFFC(four) : sh == 3 ? OFFC(eight) : sh == 15 ? OFFC(m2) : sh == 14 ? OFFC(m4) : OFFC(m8));
        if (((t >> 20) & 1) || forceSat)
        {
            op_rr(g, 0, XORPS, 0, 0); op_rr(g, 0, MAXPS, x, 0); op_rm(g, 0, MINPS, x, OFFC(one));
        }
        op_rm(g, 0, STAPS, x, OFFR(r, i));
    }
}
static void g_dot(GEN* g, int out, u32 a, int ra, u32 b, int rb, int n)
{
    int i;
    for (i = 0; i < n; i++)
    {
        src_load(g, i ? 0 : out, a, i, ra);
        src_load(g, 1, b, i, rb);
        op_rr(g, 0, MULPS, i ? 0 : out, 1);
        if (i) op_rr(g, 0, ADDPS, out, 0);
    }
}
static void g_rsq(GEN* g, int x)     // x = 1 / sqrt(|x|), limited
{
    op_rm(g, 0, ANDPS, x, OFFC(absm));
    op_rr(g, 0, SQRTPS, x, x);
    op_rm(g, 0, MOVAPS, 1, OFFC(one));
    op_rr(g, 0, DIVPS, 1, x);
    op_rm(g, 0, MINPS, 1, OFFC(fmax));
    op_rr(g, 0, MOVAPS, x, 1);
}
static void g_floor(GEN* g, int x, int t, int u)
{
    op_rr(g, 0xF3, 0x5B, t, x);                 // cvttps2dq
    op_rr(g, 0, 0x5B, t, t);                    // cvtdq2ps
    op_rr(g, 0, MOVAPS, u, x);
    cmp_rr(g, u, t, 1);                         // x < t
    op_rm(g, 0, ANDPS, u, OFFC(one));
    op_rr(g, 0, SUBPS, t, u);
}

static int sh_operands(int op, int isPS, int minor)        // for shader models below 2
{
    switch (op)
    {
        case 0: case 0xFFFD: return 0;
        case 1: case 6: case 7: case 14: case 15: case 16: case 19: case 31: case 67: case 68: case 69: case 70: case 71: case 72:
        case 73: case 74: case 77: case 78: case 79: case 82: case 83: case 84: case 85: case 86: return 2;
        case 4: case 18: case 80: case 88: return 4;
        case 64: case 66: return (isPS && minor == 4) ? 2 : 1;
        case 65: case 87: return 1;
        case 81: return 5;
    }
    return 3;
}

// a texture coordinate from register t (with division by z or w) into R_TMP, sampled into R_TMP + 1
static void g_sample(GEN* g, u32 coord, int rel, int sampler, int flags)
{
    int i, mod = (coord >> 24) & 15;
    for (i = 0; i < 4; i++) { src_load(g, 0, coord, i, rel); op_rm(g, 0, STAPS, 0, OFFR(R_TMP, i)); }
    if (mod == 9) flags |= 4;
    if (mod == 10) flags |= 1;
    g->s->samplers |= 1u << sampler;
    g_call(g, H_TEX, (u32)sampler | ((u32)flags << 8));
}
static void g_copy(GEN* g, int dst, int src, int mask)
{
    int i;
    for (i = 0; i < 4; i++) if ((mask >> i) & 1) { op_rm(g, 0, MOVAPS, 0, OFFR(src, i)); op_rm(g, 0, STAPS, 0, OFFR(dst, i)); }
}

static const char* sh_translate(GEN* g, const u32* p)
{
    SHADER* s = g->s;
    int i, k, phase2 = 1;
    const u32* q;
    s->isPS = (p[0] >> 16) == 0xFFFF; s->major = (p[0] >> 8) & 255; s->minor = p[0] & 255;
    if (s->major < 1 || s->major > 2) return "shader model";
    if (s->isPS && s->major == 1 && s->minor == 4)
        for (phase2 = 1, q = p + 1; *q != 0xFFFF; )
        {
            int o = *q & 0xFFFF;
            if (o == 0xFFFE) { q += 1 + ((*q >> 16) & 0x7FFF); continue; }
            if (o == 0xFFFD) phase2 = 0;
            q += 1 + sh_operands(o, 1, 4);
        }
    g1(g, 0x53); g1(g, 0x8B); g1(g, 0x5C); g1(g, 0x24); g1(g, 8);     // push ebx; mov ebx, [esp + 8]
    // the calls need an aligned stack: push ebp; mov ebp, esp; and esp, -16
    g1(g, 0x55); g1(g, 0x89); g1(g, 0xE5); g1(g, 0x83); g1(g, 0xE4); g1(g, 0xF0);
    for (p++; *p != 0xFFFF; )
    {
        u32 t = *p, op = t & 0xFFFF;
        if (op == 0xFFFE) { p += 1 + ((t >> 16) & 0x7FFF); continue; }
        int n = s->major >= 2 ? (int)((t >> 24) & 15) : sh_operands((int)op, s->isPS, s->minor);
        const u32* a = p + 1;
        p += 1 + n;
        s->count++;
        if (g->err) return g->err;
        if (g->p > g->end - 2048) return "too long";
        if (op == 0) continue;
        if (op == 0xFFFD) { phase2 = 1; continue; }
        if (op == 31)
        {
            int ty = ((a[1] >> 28) & 7) | ((a[1] >> 8) & 0x18);
            if (!s->isPS && ty == 1 && s->dclCount < 16)
            {
                SHDCL* d = &s->dcl[s->dclCount++];
                d->usage = a[0] & 15; d->index = (a[0] >> 16) & 15; d->reg = a[1] & 15;
            }
            continue;
        }
        if (op == 81)
        {
            if (s->defCount >= 64) return "constants";
            s->def[s->defCount].reg = a[0] & 0x7FF;
            memcpy(s->def[s->defCount++].v, a + 1, 16);
            continue;
        }
        if (t & 0x10000000u) return "predicate";
        // relative addresses: c[a0.x + n]. vs 1.1 has no extra word, vs 2.0 names the register in one.
        u32 src[4]; int rel[4] = { -1, -1, -1, -1 }, ns = 0;
        for (i = 1; i < n && ns < 4; i++)
        {
            src[ns] = a[i];
            if (!s->isPS && (a[i] & 0x2000) && op != 65)
            {
                u32 which = 0;
                if (s->major >= 2) { i++; which = (a[i] >> 16) & 3; }
                rel[ns] = R_TMP + 4 + ns;
                k = op == 20 ? 4 : op == 21 ? 3 : op == 22 ? 4 : op == 23 ? 3 : op == 24 ? 2 : 1;
                if (ns == 1 && k > 1)
                {
                    int row;
                    rel[1] = R_TMP + 8;
                    for (row = 0; row < k; row++)
                        g_call(g, H_REL, ((src[1] + (u32)row) & 255) | (which << 8) | ((u32)(R_TMP + 8 + row) << 16));
                }
                else g_call(g, H_REL, (src[ns] & 255) | (which << 8) | ((u32)rel[ns] << 16));
            }
            ns++;
        }
        int mask = n ? (int)(a[0] >> 16) & 15 : 0, x;
        switch (op)
        {
        case 1: case 46:            // mov, mova
        {
            int toAddr = !s->isPS && (((a[0] >> 28) & 7) | ((a[0] >> 8) & 0x18)) == 3;
            for (i = 0; i < 4; i++) if ((mask >> i) & 1)
            {
                x = 4 + i;
                src_load(g, x, src[0], i, rel[0]);
                if (toAddr && op == 46) op_rr(g, 0x66, 0x5B, x, x);                                        // cvtps2dq
                else if (toAddr) { g_floor(g, x, 0, 1); op_rr(g, 0xF3, 0x5B, x, 0); }
            }
            dst_store(g, a[0], 0, 0);
            break;
        }
        case 2: case 3: case 5: case 10: case 11:
        {
            static const u8 code[12] = { 0, 0, ADDPS, SUBPS, 0, MULPS, 0, 0, 0, 0, MINPS, MAXPS };
            for (i = 0; i < 4; i++) if ((mask >> i) & 1)
            {
                src_load(g, 4 + i, src[0], i, rel[0]);
                src_load(g, 0, src[1], i, rel[1]);
                op_rr(g, 0, code[op], 4 + i, 0);
            }
            dst_store(g, a[0], 0, 0);
            break;
        }
        case 4:
            for (i = 0; i < 4; i++) if ((mask >> i) & 1)
            {
                src_load(g, 4 + i, src[0], i, rel[0]);
                src_load(g, 0, src[1], i, rel[1]);
                op_rr(g, 0, MULPS, 4 + i, 0);
                src_load(g, 0, src[2], i, rel[2]);
                op_rr(g, 0, ADDPS, 4 + i, 0);
            }
            dst_store(g, a[0], 0, 0);
            break;
        case 6:                     // rcp
            src_load(g, 0, src[0], 3, rel[0]);
            op_rm(g, 0, MOVAPS, 4, OFFC(one));
            op_rr(g, 0, DIVPS, 4, 0);
            op_rm(g, 0, MINPS, 4, OFFC(fmax));
            dst_store(g, a[0], 1, 0);
            break;
        case 7: src_load(g, 4, src[0], 3, rel[0]); g_rsq(g, 4); dst_store(g, a[0], 1, 0); break;
        case 8: g_dot(g, 4, src[0], rel[0], src[1], rel[1], 3); dst_store(g, a[0], 1, 0); break;
        case 9: g_dot(g, 4, src[0], rel[0], src[1], rel[1], 4); dst_store(g, a[0], 1, 0); break;
        case 12: case 13:           // slt, sge
            for (i = 0; i < 4; i++) if ((mask >> i) & 1)
            {
                src_load(g, 4 + i, src[0], i, rel[0]);
                src_load(g, 0, src[1], i, rel[1]);
                cmp_rr(g, 4 + i, 0, op == 12 ? 1 : 5);
                op_rm(g, 0, ANDPS, 4 + i, OFFC(one));
            }
            dst_store(g, a[0], 0, 0);
            break;
        case 14: case 15: case 78: case 79:
            if (op >= 78 && s->major == 1 && op == 78) return "expp";
            src_load(g, 0, src[0], 3, rel[0]);
            op_rm(g, 0, STAPS, 0, OFFR(R_TMP, 0));
            g_call(g, (op == 14 || op == 78) ? H_EXP : H_LOG, 0);
            op_rm(g, 0, MOVAPS, 4, OFFR(R_TMP, 0));
            dst_store(g, a[0], 1, 0);
            break;
        case 32:                    // pow
            src_load(g, 0, src[0], 3, rel[0]); op_rm(g, 0, STAPS, 0, OFFR(R_TMP, 0));
            src_load(g, 0, src[1], 3, rel[1]); op_rm(g, 0, STAPS, 0, OFFR(R_TMP, 1));
            g_call(g, H_POW, 0);
            op_rm(g, 0, MOVAPS, 4, OFFR(R_TMP, 0));
            dst_store(g, a[0], 1, 0);
            break;
        case 37:                    // sincos
            src_load(g, 0, src[0], 3, rel[0]); op_rm(g, 0, STAPS, 0, OFFR(R_TMP, 0));
            g_call(g, H_SINCOS, 0);
            op_rm(g, 0, MOVAPS, 4, OFFR(R_TMP, 0)); op_rm(g, 0, MOVAPS, 5, OFFR(R_TMP, 1));
            dst_store(g, a[0] & ~0xC0000u, 0, 0);
            break;
        case 16:                    // lit
            src_load(g, 0, src[0], 0, rel[0]); op_rm(g, 0, STAPS, 0, OFFR(R_TMP + 1, 0));
            src_load(g, 0, src[0], 1, rel[0]); op_rm(g, 0, STAPS, 0, OFFR(R_TMP, 0)); op_rm(g, 0, STAPS, 0, OFFR(R_TMP + 1, 1));
            src_load(g, 0, src[0], 3, rel[0]); op_rm(g, 0, STAPS, 0, OFFR(R_TMP, 1));
            g_call(g, H_POW, 0);
            op_rm(g, 0, MOVAPS, 4, OFFC(one)); op_rr(g, 0, MOVAPS, 7, 4);
            op_rr(g, 0, XORPS, 0, 0);
            op_rm(g, 0, MOVAPS, 5, OFFR(R_TMP + 1, 0)); op_rr(g, 0, MAXPS, 5, 0);
            op_rr(g, 0, XORPS, 6, 6); op_rr(g, 0, MOVAPS, 1, 6);
            op_rm(g, 0, MOVAPS, 2, OFFR(R_TMP + 1, 0)); cmp_rr(g, 6, 2, 1);
            op_rm(g, 0, MOVAPS, 2, OFFR(R_TMP + 1, 1)); cmp_rr(g, 1, 2, 1);
            op_rr(g, 0, ANDPS, 6, 1); op_rm(g, 0, ANDPS, 6, OFFR(R_TMP, 0));
            dst_store(g, a[0], 0, 0);
            break;
        case 17:                    // dst
            op_rm(g, 0, MOVAPS, 4, OFFC(one));
            src_load(g, 5, src[0], 1, rel[0]); src_load(g, 0, src[1], 1, rel[1]); op_rr(g, 0, MULPS, 5, 0);
            src_load(g, 6, src[0], 2, rel[0]); src_load(g, 7, src[1], 3, rel[1]);
            dst_store(g, a[0], 0, 0);
            break;
        case 18:                    // lrp
            for (i = 0; i < 4; i++) if ((mask >> i) & 1)
            {
                src_load(g, 4 + i, src[1], i, rel[1]);
                src_load(g, 0, src[2], i, rel[2]);
                op_rr(g, 0, SUBPS, 4 + i, 0);
                src_load(g, 1, src[0], i, rel[0]);
                op_rr(g, 0, MULPS, 4 + i, 1);
                op_rr(g, 0, ADDPS, 4 + i, 0);
            }
            dst_store(g, a[0], 0, 0);
            break;
        case 19:                    // frc
            for (i = 0; i < 4; i++) if ((mask >> i) & 1)
            {
                src_load(g, 4 + i, src[0], i, rel[0]);
                g_floor(g, 4 + i, 0, 1);
                op_rr(g, 0, SUBPS, 4 + i, 0);
            }
            dst_store(g, a[0], 0, 0);
            break;
        case 20: case 21: case 22: case 23: case 24:
        {
            static const u8 dim[5][2] = { { 4, 4 }, { 4, 3 }, { 3, 4 }, { 3, 3 }, { 3, 2 } };
            for (i = 0; i < dim[op - 20][1]; i++)
                if ((mask >> i) & 1) g_dot(g, 4 + i, src[0], rel[0], rel[1] >= 0 ? src[1] : src[1] + (u32)i, rel[1] >= 0 ? rel[1] + i : -1, dim[op - 20][0]);
            dst_store(g, a[0], 0, 0);
            break;
        }
        case 33:                    // crs
            for (i = 0; i < 3; i++) if ((mask >> i) & 1)
            {
                int y = (i + 1) % 3, z = (i + 2) % 3;
                src_load(g, 4 + i, src[0], y, rel[0]); src_load(g, 0, src[1], z, rel[1]); op_rr(g, 0, MULPS, 4 + i, 0);
                src_load(g, 0, src[0], z, rel[0]); src_load(g, 1, src[1], y, rel[1]); op_rr(g, 0, MULPS, 0, 1);
                op_rr(g, 0, SUBPS, 4 + i, 0);
            }
            dst_store(g, a[0], 0, 0);
            break;
        case 35:
            for (i = 0; i < 4; i++) if ((mask >> i) & 1) { src_load(g, 4 + i, src[0], i, rel[0]); op_rm(g, 0, ANDPS, 4 + i, OFFC(absm)); }
            dst_store(g, a[0], 0, 0);
            break;
        case 36:                    // nrm
            g_dot(g, 3, src[0], rel[0], src[0], rel[0], 3);
            g_rsq(g, 3);
            for (i = 0; i < 4; i++) if ((mask >> i) & 1) { src_load(g, 4 + i, src[0], i, rel[0]); op_rr(g, 0, MULPS, 4 + i, 3); }
            dst_store(g, a[0], 0, 0);
            break;
        case 80: case 88:           // cnd, cmp
            for (i = 0; i < 4; i++) if ((mask >> i) & 1)
            {
                int co = (op == 80 && s->minor < 4) ? 3 : i;     // cnd of ps 1.1 - 1.3 looks at r0.a only
                src_load(g, 2, src[0], co, rel[0]);
                if (op == 80) { op_rm(g, 0, MOVAPS, 0, OFFC(half)); cmp_rr(g, 0, 2, 1); }
                else { op_rr(g, 0, XORPS, 0, 0); cmp_rr(g, 0, 2, 2); }
                src_load(g, 4 + i, src[1], i, rel[1]);
                op_rr(g, 0, ANDPS, 4 + i, 0);
                src_load(g, 1, src[2], i, rel[2]);
                op_rr(g, 0, ANDNPS, 0, 1);
                op_rr(g, 0, ORPS, 4 + i, 0);
            }
            dst_store(g, a[0], 0, 0);
            break;
        case 90:                    // dp2add
            g_dot(g, 4, src[0], rel[0], src[1], rel[1], 2);
            src_load(g, 0, src[2], 0, rel[2]);
            op_rr(g, 0, ADDPS, 4, 0);
            dst_store(g, a[0], 1, 0);
            break;
        case 65:                    // texkill
        {
            int r = dst_reg(g, a[0]), m = s->major >= 2 ? mask : 7;
            if (r >= R_TEX && r < R_TEX + 16) s->inputs |= 0x100u << (r - R_TEX);
            s->usesKill = 1;
            for (i = 0; i < 4; i++) if ((m >> i) & 1)
            {
                op_rm(g, 0, MOVAPS, 0, OFFR(r, i));
                op_rr(g, 0, XORPS, 1, 1);
                cmp_rr(g, 0, 1, 1);
                op_rm(g, 0, ORPS, 0, OFFC(kill)); op_rm(g, 0, STAPS, 0, OFFC(kill));
            }
            break;
        }
        case 64:                    // texcoord (1.1), texcrd (1.4)
            if (s->minor == 4)
            {
                int mod = (src[0] >> 24) & 15;
                for (i = 0; i < 3; i++) if ((mask >> i) & 1) src_load(g, 4 + i, src[0], i, -1);
                if (mod == 9 || mod == 10)
                {
                    src_load(g, 0, src[0], mod == 9 ? 2 : 3, -1);
                    op_rr(g, 0, DIVPS, 4, 0); op_rr(g, 0, DIVPS, 5, 0);
                }
                dst_store(g, a[0] & ~0x80000u, 0, 0);
            }
            else
            {
                k = a[0] & 15; s->inputs |= 0x100u << k;
                for (i = 0; i < 3; i++) op_rm(g, 0, MOVAPS, 4 + i, OFFR(R_TEX + k, i));
                op_rm(g, 0, MOVAPS, 7, OFFC(one));
                dst_store(g, a[0], 0, 1);
            }
            break;
        case 66:                    // tex, texld
            if (s->major >= 2) g_sample(g, src[0], -1, src[1] & 15, (int)((t >> 16) & 3));
            else if (s->minor == 4) g_sample(g, src[0], -1, a[0] & 15, 0);
            else
            {
                k = a[0] & 15; s->inputs |= 0x100u << k;
                g_sample(g, 0xB0E40000u | (u32)k, -1, k, 8);      // 8: projection by the stage state
            }
            g_copy(g, dst_reg(g, a[0]), R_TMP + 1, mask);
            break;
        case 67: case 68:           // texbem, texbeml
            k = a[0] & 15; s->inputs |= 0x100u << k;
            g_copy(g, R_TMP, R_TEX + k, 15);
            g_copy(g, R_TMP + 1, R_TEX + (int)(src[0] & 15), 15);
            s->samplers |= 1u << k;
            g_call(g, H_BEM, (u32)k | (op == 68 ? 0x100u : 0));
            g_copy(g, R_TEX + k, R_TMP + 1, 15);
            break;
        case 89:                    // bem (1.4)
            for (i = 0; i < 2; i++) { src_load(g, 0, src[0], i, -1); op_rm(g, 0, STAPS, 0, OFFR(R_TMP, i)); src_load(g, 0, src[1], i, -1); op_rm(g, 0, STAPS, 0, OFFR(R_TMP + 1, i)); }
            g_call(g, H_BEM, (a[0] & 15) | 0x200u);
            op_rm(g, 0, MOVAPS, 4, OFFR(R_TMP, 0)); op_rm(g, 0, MOVAPS, 5, OFFR(R_TMP, 1));
            dst_store(g, a[0] & ~0xC0000u, 0, 0);
            break;
        case 71: case 72: case 73: case 74: case 76: case 77: case 85: case 86:
        {
            // rows of a matrix; the results are collected in R_TMP + 2
            int row, last = (op == 72 || op == 74 || op == 76 || op == 77 || op == 86);
            k = a[0] & 15; s->inputs |= 0x100u << k;
            if (op == 71 || op == 73) { if (s->texFirst < 0) s->texFirst = k; }
            if (op == 85) s->texFirst = k;
            row = s->texFirst < 0 ? 0 : k - s->texFirst;
            if (row > 2) return "texm3x3";
            g_dot(g, 4, 0xB0E40000u | (u32)k, -1, src[0], -1, 3);
            op_rm(g, 0, STAPS, 4, OFFR(R_TMP + 2, row));
            if (op == 85) { for (i = 0; i < 4; i++) op_rm(g, 0, STAPS, 4, OFFR(R_TEX + k, i)); s->texFirst = -1; break; }
            if (!last) break;
            if (op == 72) { op_rr(g, 0, XORPS, 0, 0); op_rm(g, 0, STAPS, 0, OFFR(R_TMP + 2, 2)); }
            op_rm(g, 0, MOVAPS, 0, OFFC(one)); op_rm(g, 0, STAPS, 0, OFFR(R_TMP + 2, 3));
            if (op == 76 || op == 77)
            {
                // reflection of the eye vector: 2 * (n.e / n.n) * n - e
                for (i = 0; i < 3; i++)
                {
                    if (op == 77) op_rm(g, 0, MOVAPS, 0, OFFR(R_TEX + k - 2 + i, 3)); else src_load(g, 0, src[1], i, -1);
                    op_rm(g, 0, STAPS, 0, OFFR(R_TMP + 3, i));
                }
                op_rr(g, 0, XORPS, 4, 4); op_rr(g, 0, XORPS, 5, 5);
                for (i = 0; i < 3; i++)
                {
                    op_rm(g, 0, MOVAPS, 0, OFFR(R_TMP + 2, i)); op_rr(g, 0, MOVAPS, 1, 0);
                    op_rm(g, 0, MULPS, 0, OFFR(R_TMP + 3, i)); op_rr(g, 0, ADDPS, 4, 0);
                    op_rr(g, 0, MULPS, 1, 1); op_rr(g, 0, ADDPS, 5, 1);
                }
                op_rr(g, 0, DIVPS, 4, 5); op_rr(g, 0, ADDPS, 4, 4); op_rm(g, 0, MINPS, 4, OFFC(fmax));
                for (i = 0; i < 3; i++)
                {
                    op_rm(g, 0, MOVAPS, 0, OFFR(R_TMP + 2, i)); op_rr(g, 0, MULPS, 0, 4);
                    op_rm(g, 0, SUBPS, 0, OFFR(R_TMP + 3, i)); op_rm(g, 0, STAPS, 0, OFFR(R_TMP + 2, i));
                }
            }
            if (op != 86)
            {
                g_copy(g, R_TMP, R_TMP + 2, 15);
                s->samplers |= 1u << k;
                g_call(g, H_TEX, (u32)k);
                g_copy(g, R_TEX + k, R_TMP + 1, 15);
            }
            else g_copy(g, R_TEX + k, R_TMP + 2, 15);
            s->texFirst = -1;
            break;
        }
        default: return "instruction";
        }
        (void)phase2;
    }
    if (s->isPS && s->major == 1) g_copy(g, R_OUT, R_TEMP, 15);
    g1(g, 0x89); g1(g, 0xEC); g1(g, 0x5D); g1(g, 0x5B); g1(g, 0xC3);     // mov esp, ebp; pop ebp; pop ebx; ret
    return g->err;
}

// Helpers called by the generated code: context in ecx, argument in edx
#define HELPER static __attribute__((fastcall, force_align_arg_pointer)) void
HELPER hp_rel(SHCTX* x, u32 arg)
{
    const int* a = (const int*)&x->r[R_TEX][(arg >> 8) & 3];
    float* o = (float*)x->r[arg >> 16];
    int i, k;
    for (i = 0; i < 4; i++)
    {
        int n = (int)(arg & 255) + a[i];
        for (k = 0; k < 4; k++) o[k * 4 + i] = (n >= 0 && n < 256) ? x->c[n][k] : 0.0f;
    }
}
HELPER hp_exp(SHCTX* x, u32 arg) { (void)arg; x->r[R_TMP][0] = v_exp2(x->r[R_TMP][0]); }
HELPER hp_log(SHCTX* x, u32 arg) { (void)arg; x->r[R_TMP][0] = v_log2(_mm_and_ps(x->r[R_TMP][0], x->absm)); }
HELPER hp_pow(SHCTX* x, u32 arg)
{
    __m128 b = _mm_and_ps(x->r[R_TMP][0], x->absm), e = x->r[R_TMP][1], z = _mm_cmpeq_ps(b, _mm_setzero_ps());
    __m128 r = v_exp2(_mm_mul_ps(v_log2(b), e));
    (void)arg;
    x->r[R_TMP][0] = v_sel(z, _mm_and_ps(_mm_cmple_ps(e, _mm_setzero_ps()), x->one), r);
}
HELPER hp_sincos(SHCTX* x, u32 arg)         // out: cosine, sine
{
    int k;
    __m128 v = x->r[R_TMP][0];
    (void)arg;
    for (k = 0; k < 2; k++)
    {
        __m128 a = _mm_mul_ps(k ? v : _mm_add_ps(v, _mm_set1_ps(1.57079633f)), _mm_set1_ps(0.159154943f));
        a = _mm_sub_ps(a, v_floor(_mm_add_ps(a, x->half)));                                // -0.5 .. 0.5
        a = _mm_mul_ps(a, _mm_set1_ps(6.28318531f));
        __m128 over = _mm_cmpgt_ps(_mm_and_ps(a, x->absm), _mm_set1_ps(1.57079633f)), s = _mm_and_ps(a, x->sign);
        a = v_sel(over, _mm_sub_ps(_mm_or_ps(_mm_set1_ps(3.14159265f), s), a), a);
        __m128 z = _mm_mul_ps(a, a), p = _mm_set1_ps(-2.3889859e-8f);
        p = _mm_add_ps(_mm_mul_ps(p, z), _mm_set1_ps(2.7525562e-6f));
        p = _mm_add_ps(_mm_mul_ps(p, z), _mm_set1_ps(-1.9840874e-4f));
        p = _mm_add_ps(_mm_mul_ps(p, z), _mm_set1_ps(8.3333310e-3f));
        p = _mm_add_ps(_mm_mul_ps(p, z), _mm_set1_ps(-1.6666667e-1f));
        x->r[R_TMP][k] = _mm_add_ps(_mm_mul_ps(_mm_mul_ps(p, z), a), a);
    }
}
HELPER hp_tex(SHCTX* x, u32 arg);           // d3d9_tex.h
HELPER hp_bem(SHCTX* x, u32 arg)
{
    const float* m = (const float*)(x->stage + (arg & 7) * 6);      // 00 01 10 11 lscale loffset
    __m128 *u = &x->r[R_TMP][0], *v = &x->r[R_TMP][1], du = x->r[R_TMP + 1][0], dv = x->r[R_TMP + 1][1], l = x->r[R_TMP + 1][2];
    *u = _mm_add_ps(*u, _mm_add_ps(_mm_mul_ps(du, _mm_set1_ps(m[0])), _mm_mul_ps(dv, _mm_set1_ps(m[2]))));
    *v = _mm_add_ps(*v, _mm_add_ps(_mm_mul_ps(du, _mm_set1_ps(m[1])), _mm_mul_ps(dv, _mm_set1_ps(m[3]))));
    if (arg & 0x200) return;
    hp_tex(x, arg & 15);
    if (arg & 0x100)
    {
        int i;
        l = _mm_max_ps(_mm_setzero_ps(), _mm_min_ps(x->one, _mm_add_ps(_mm_mul_ps(l, _mm_set1_ps(m[4])), _mm_set1_ps(m[5]))));
        for (i = 0; i < 3; i++) x->r[R_TMP + 1][i] = _mm_mul_ps(x->r[R_TMP + 1][i], l);
    }
}

static void sh_context(SHCTX* x)
{
    memset(x, 0, sizeof(*x));
    x->one = _mm_set1_ps(1); x->half = _mm_set1_ps(0.5f); x->two = _mm_set1_ps(2); x->four = _mm_set1_ps(4); x->eight = _mm_set1_ps(8);
    x->m2 = _mm_set1_ps(0.5f); x->m4 = _mm_set1_ps(0.25f); x->m8 = _mm_set1_ps(0.125f);
    x->sign = _mm_castsi128_ps(_mm_set1_epi32((int)0x80000000)); x->absm = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
    x->fmax = _mm_set1_ps(3.4028234e38f);
    x->fn[H_REL] = (void*)hp_rel; x->fn[H_TEX] = (void*)hp_tex; x->fn[H_POW] = (void*)hp_pow; x->fn[H_EXP] = (void*)hp_exp;
    x->fn[H_LOG] = (void*)hp_log; x->fn[H_BEM] = (void*)hp_bem; x->fn[H_SINCOS] = (void*)hp_sincos;
}

static u32 sh_length(const u32* p)          // in words, with the end token
{
    const u32* q = p + 1;
    int isPS = (p[0] >> 16) == 0xFFFF, major = (p[0] >> 8) & 255, minor = p[0] & 255, guard = 0;
    while (*q != 0xFFFF && guard++ < 20000)
        q += (*q & 0xFFFF) == 0xFFFE ? 1 + ((*q >> 16) & 0x7FFF) : major >= 2 ? 1 + ((*q >> 24) & 15) : 1 + (u32)sh_operands(*q & 0xFFFF, isPS, minor);
    return (u32)(q - p) + 1;
}

static const char* sh_compile(SHADER* s, const u32* p, u8* buf, u32 cap, u32* used)
{
    GEN g = { buf, buf + cap, s, NULL };
    memset(s, 0, sizeof(*s));
    s->texFirst = -1;
    const char* e = sh_translate(&g, p);
    if (e) return e;
    s->code = (SHFUNC)buf;
    *used = (u32)(g.p - buf);
    return NULL;
}
