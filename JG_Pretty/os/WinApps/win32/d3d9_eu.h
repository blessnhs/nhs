// Pixel shaders and texture stages translated to the machine code of the execution units of Intel graphics of the
// 9th generation (Skylake, Kaby Lake). A component of a register is one GRF (8 pixels) or two (16 pixels).
// The same translation serves AMD graphics: with EKEY.gcn set, d3d9_gcn.h writes the instructions.
// The meaning of every instruction is the one of d3d9_shader.h and ff_shade in d3d9_draw.h.
#define EU_CONST  72        // sources of push constants: 0-31 c, 32 texture factor, 40-47 stage constants,
#define EK_TFACT  32        // 48-63 bump matrices (two each), 64 fog color, 65 fog: scale, end, density
#define EK_STAGE  40
#define EK_BEM    48
#define EK_FOG    64
#define EK_ALPHA  66        // AMD: value of the alpha test
#define EU_MSG    112       // the last message has to be in the upper registers

typedef struct {            // everything the code depends on, compared as bytes
    const u32* tokens;      // NULL: texture stages
    u32   serial;           // number of the shader object
    u32   flat;
    u8    areg[MAX_ATTR];
    u8    nattr, nstage, specular, fog;     // fog: 0 none, 1 from the vertices, 1 + table mode (+ 4: by w)
    u8    rts, clear;       // targets that are written
    u16   have, proj, cube, volume;         // textures
    struct { u8 op[2], arg[2][3], result, pad; } st[8];
    u8    gcn, afunc, exf[4], pad2[2];      // AMD: the shader makes the alpha test; what a target gets: 0 half, 1 normalized 16 bits, 2 float
} EKEY;

typedef struct { u8 file, type, nr, sub, scalar, neg, abs; u32 imm; } EO;       // sub in bytes; file 0 ARF, 1 GRF, 3 immediate

typedef struct {
    u32  *p, *end;
    int   w;                // registers of a component: 1 or 2
    int   low, high;        // free registers: low .. high - 1; below: persistent, above: temporary
    u8    r[R_COUNT][4];    // GRF of a component, 0: none
    u8    read[R_COUNT];    // inputs that are read (components)
    u8    whole[R_COUNT];   // four components in a row are useful
    u8    kslot[EU_CONST]; u8 klist[64]; int nk;
    int   attr[R_COUNT];    // attribute of an input register, -1: none
    int   setup;            // first register of the attribute equations
    int   bary, zreg, wreg, start;
    int   kill, needZ, needW, needBary, count, lazy;    // lazy: inputs are interpolated where they are used
    const EKEY* k;
    const char* err;
    int   gcn, least, kload; u32 pend[8];   // AMD: fewest free registers; constants, results of samples are on their way
} EU;

enum { EOP_MOV = 1, EOP_SEL = 2, EOP_CMP = 16, EOP_SEND = 49, EOP_SENDC = 50, EOP_MATH = 56, EOP_ADD = 64, EOP_MUL = 65, EOP_FRC = 67, EOP_RNDD = 69, EOP_PLN = 90, EOP_MAD = 91, EOP_LRP = 92 };
enum { EC_Z = 1, EC_NZ, EC_G, EC_GE, EC_L, EC_LE };
enum { EM_INV = 1, EM_LOG = 2, EM_EXP = 3, EM_SQRT = 4, EM_RSQ = 5, EM_SIN = 6, EM_COS = 7, EM_POW = 10 };
#define E_SAT   (1u << 31)
#define E_COND(c) ((u32)(c) << 24)
#define E_PRED  (1u << 16)          // only pixels whose flag is set
#define E_F1    (1u << 1)           // second word: flag f1.0
#define E_ALL   (1u << 2)           // second word: also pixels that are switched off

static EO eo_g(int nr) { EO o; memset(&o, 0, sizeof(o)); o.file = 1; o.type = 7; o.nr = (u8)nr; return o; }
static EO eo_s(int nr, int comp) { EO o = eo_g(nr + (comp >> 3)); o.sub = (u8)((comp & 7) * 4); o.scalar = 1; return o; }
static EO eo_f(float f) { EO o = eo_g(0); union { float f; u32 u; } v = { f }; o.file = 3; o.imm = v.u; return o; }
static EO eo_null(void) { EO o = eo_g(0); o.file = 0; return o; }
static EO eo_neg(EO a) { if (a.file == 3) a.imm ^= 0x80000000u; else a.neg ^= 1; return a; }
static EO eo_abs(EO a) { if (a.file == 3) a.imm &= 0x7FFFFFFFu; else { a.abs = 1; a.neg = 0; } return a; }
static int eo_same(EO a, EO b) { return a.file == b.file && a.nr == b.nr && a.sub == b.sub && a.neg == b.neg && a.abs == b.abs && a.imm == b.imm && a.scalar == b.scalar; }

static void e_words(EU* e, u32 a, u32 b, u32 c, u32 d)
{
    if (e->p + 4 > e->end) { e->err = "too long"; return; }
    e->p[0] = a; e->p[1] = b; e->p[2] = c; e->p[3] = d; e->p += 4; e->count++;
}
static u32 e_src(EO o)
{
    return ((u32)o.sub & 31) | (u32)o.nr << 5 | (u32)o.abs << 13 | (u32)o.neg << 14 | (o.scalar ? 0 : (1u << 16 | 3u << 18 | 4u << 21));
}
static int e_temp(EU* e, int comps);
static void e_op(EU* e, int op, EO d, EO a, EO b, u32 fl, u32 fl2);
static EO e_k(EU* e, int id, int comp);
#include "d3d9_gcn.h"
static EO e_reg(EU* e, EO a) { EO t; if (a.file != 3) return a; t = eo_g(e_temp(e, 1)); e_op(e, EOP_MOV, t, a, eo_null(), 0, 0); return t; }
// dst = a op b. An immediate value is only possible in the last operand
static void e_op(EU* e, int op, EO d, EO a, EO b, u32 fl, u32 fl2)
{
    int two = op != EOP_MOV && op != EOP_FRC && op != EOP_RNDD;
    u32 w1, w2, w3;
    if (e->gcn) { gc_op(e, op, d, a, b, fl, fl2); return; }
    if (two && a.file == 3)
    {
        if ((op == EOP_ADD || op == EOP_MUL) && b.file != 3) { EO t = a; a = b; b = t; } else a = e_reg(e, a);
    }
    w1 = (u32)d.file << 3 | (u32)d.type << 5 | (u32)a.file << 9 | (u32)a.type << 11 | (u32)d.sub << 16 | (u32)d.nr << 21 | 1u << 29 | fl2;
    if (a.file == 3) { w2 = 0; w3 = a.imm; }
    else
    {
        w2 = e_src(a); w3 = 0;
        if (two) { w2 |= (u32)b.file << 25 | (u32)b.type << 27; w3 = b.file == 3 ? b.imm : e_src(b); }
    }
    e_words(e, (u32)op | (e->w == 2 ? 4u : 3u) << 21 | fl, w1, w2, w3);
}
#define E1(op, d, a, fl) e_op(e, op, d, a, eo_null(), fl, 0)
#define E2(op, d, a, b, fl) e_op(e, op, d, a, b, fl, 0)
static void e_mov(EU* e, EO d, EO a) { if (!eo_same(d, a)) E1(EOP_MOV, d, a, 0); }
// three operands: mad: a + b * c; lrp: a * b + (1 - a) * c
static void e_op3(EU* e, int op, EO d, EO a, EO b, EO c, u32 fl)
{
    u32 q[4];
    EO s[3];
    int i;
    static const u8 at[3] = { 64, 85, 106 };
    if (e->gcn) { gc_op3(e, op, d, a, b, c, fl); return; }
    s[0] = e_reg(e, a); s[1] = eo_same(b, a) ? s[0] : e_reg(e, b); s[2] = e_reg(e, c);
    q[0] = (u32)op | 1u << 8 | (e->w == 2 ? 4u : 3u) << 21 | fl;
    q[1] = (u32)s[0].abs << 5 | (u32)s[0].neg << 6 | (u32)s[1].abs << 7 | (u32)s[1].neg << 8 | (u32)s[2].abs << 9 | (u32)s[2].neg << 10 | 15u << 17 | (u32)d.nr << 24;
    q[2] = q[3] = 0;
#define EB(pos, v) { q[(pos) >> 5] |= (u32)(v) << ((pos) & 31); if (((pos) & 31) > 23) q[((pos) >> 5) + 1] |= (u32)(v) >> (32 - ((pos) & 31)); }
    for (i = 0; i < 3; i++)
    {
        int b0 = at[i];
        EB(b0, s[i].scalar) EB(b0 + 1, s[i].scalar ? 0 : 0xE4) EB(b0 + 9, s[i].sub >> 2) EB(b0 + 12, s[i].nr)
    }
    e_words(e, q[0], q[1], q[2], q[3]);
}
static void e_mad(EU* e, EO d, EO add, EO b, EO c, u32 fl) { e_op3(e, EOP_MAD, d, add, b, c, fl); }
static void e_math(EU* e, int fn, EO d, EO a, EO b, u32 fl) { a = e_reg(e, a); if (b.file == 3) b = e_reg(e, b); e_op(e, EOP_MATH, d, a, b, E_COND(fn) | fl, 0); }

static const char* const eg_regs = "registers";
// registers for the rest of this instruction (from above) and for the whole program (from below)
static int e_temp(EU* e, int comps)
{
    int n = comps * e->w;
    if (e->high - n < e->low) { e->err = eg_regs; return e->low; }
    e->high -= n;
    if (e->w == 2 && (e->high & 1)) e->high--;
    if (e->high < e->least) e->least = e->high;
    return e->high;
}
static int e_fixed(EU* e, int comps)
{
    int n = comps * e->w, r = (e->low + e->w - 1) & ~(e->w - 1);
    int most = e->gcn ? 192 : EU_MSG;
    if (r + n > most || r + n > e->high) { e->err = eg_regs; return r > most - 8 ? most - 8 : r; }
    e->low = r + n;
    return r;
}
static EO e_r(EU* e, int reg, int comp)
{
    if (!e->r[reg][comp])
    {
        int i, n;
        if (e->whole[reg]) { for (n = e_fixed(e, 4), i = 0; i < 4; i++) e->r[reg][i] = (u8)(n + i * e->w); }
        else e->r[reg][comp] = (u8)e_fixed(e, 1);
    }
    return eo_g(e->r[reg][comp]);
}
static void e_input(EU* e, EO d, int reg, int comp)
{
    int a = e->attr[reg];
    if (a < 0) E1(EOP_MOV, d, eo_f(reg == R_IN ? 1.0f : 0.0f), 0);
    else if ((e->k->flat >> a) & 1) E1(EOP_MOV, d, eo_s(e->setup + a * 2, comp * 4 + 3), 0);
    else { e->needBary = 1; E2(EOP_PLN, d, eo_s(e->setup + a * 2, comp * 4), eo_g(e->bary), 0); }
}
static EO e_in(EU* e, int reg, int comp)        // a register that is read
{
    if (reg >= R_IN && reg < R_OUT && e->lazy) { EO d = eo_g(e_temp(e, 1)); e_input(e, d, reg, comp); return d; }
    if (reg >= R_IN && reg < R_OUT) e->read[reg] |= (u8)(1 << comp);
    return e_r(e, reg, comp);
}
static EO e_k(EU* e, int id, int comp)          // a constant
{
    if (!e->kslot[id])
    {
        if (e->nk >= 60) { e->err = "constants"; return eo_f(0); }
        e->klist[e->nk++] = (u8)id; e->kslot[id] = (u8)e->nk;
    }
    return eo_s(e->start, (e->kslot[id] - 1) * 4 + comp);
}

// ---- operands of Direct3D shaders
static int es_reg(EU* e, u32 t, int* isConst)
{
    int ty = ((t >> 28) & 7) | ((t >> 8) & 0x18), n = t & 0x7FF;
    *isConst = 0;
    if (ty == 0 && n < 32) return R_TEMP + n;
    if (ty == 1 && n < 2) return R_IN + n;
    if (ty == 2 && n < 32) { *isConst = 1; return n; }
    if (ty == 3 && n < 8) return R_TEX + n;
    e->err = "source register";
    return 0;
}
static EO es_load(EU* e, u32 t, int comp)
{
    int k, sw = (t >> (16 + comp * 2)) & 3, mod = (t >> 24) & 15, r = es_reg(e, t, &k);
    EO a = k ? e_k(e, r, sw) : e_in(e, r, sw), d;
    switch (mod)
    {
        case 0: case 9: case 10: return a;
        case 1: return eo_neg(a);
        case 11: return eo_abs(a);
        case 12: return eo_neg(eo_abs(a));
    }
    d = eo_g(e_temp(e, 1));
    switch (mod)
    {
        case 2: E2(EOP_ADD, d, a, eo_f(-0.5f), 0); break;
        case 3: E2(EOP_ADD, d, eo_neg(a), eo_f(0.5f), 0); break;
        case 4: E2(EOP_ADD, d, a, a, 0); E2(EOP_ADD, d, d, eo_f(-1), 0); break;
        case 5: E2(EOP_ADD, d, a, a, 0); E2(EOP_ADD, d, eo_neg(d), eo_f(1), 0); break;
        case 6: E2(EOP_ADD, d, eo_neg(a), eo_f(1), 0); break;
        case 7: E2(EOP_ADD, d, a, a, 0); break;
        case 8: E2(EOP_ADD, d, a, a, 0); return eo_neg(d);
        default: e->err = "source modifier";
    }
    return d;
}
typedef struct { int reg, mask, shift; u32 sat; EO o[4]; } EDST;
// rows: -1: component i is made from component i of the sources; more than 0: the second source has so many rows
static EDST ed_begin(EU* e, u32 t, const u32* src, int nsrc, int rows)
{
    EDST d; int ty = ((t >> 28) & 7) | ((t >> 8) & 0x18), n = t & 0x7FF, i, k, clash = 0;
    d.mask = (t >> 16) & 15; d.shift = (t >> 24) & 15; d.sat = ((t >> 20) & 1) ? E_SAT : 0; d.reg = 0;
    if (ty == 0 && n < 32) d.reg = R_TEMP + n;
    else if (ty == 3 && n < 8) d.reg = R_TEX + n;
    else if (ty == 8 && n < 4) d.reg = R_OUT + n;
    else e->err = ty == 9 ? "depth" : "destination register";
    // the result may be needed as a source again: then it is moved at the end
    for (i = 0; i < nsrc; i++)
    {
        int s = es_reg(e, src[i], &k), c, j;
        if (k) continue;
        if (rows > 0 && i == 1 && d.reg >= s && d.reg < s + rows) clash = 1;
        if (s != d.reg) continue;
        if (rows >= 0) clash = 1;
        else for (c = 0; c < 4; c++) for (j = c + 1; j < 4; j++) if (((d.mask >> c) & (d.mask >> j) & 1) && ((src[i] >> (16 + j * 2)) & 3) == (u32)c) clash = 1;
    }
    for (i = 0; i < 4; i++) if ((d.mask >> i) & 1) d.o[i] = clash ? eo_g(e_temp(e, 1)) : e_r(e, d.reg, i);
    return d;
}
#define DS(d) ((d).shift ? 0 : (d).sat)         // saturated by the instruction itself
static void ed_end(EU* e, EDST* d)
{
    static const float mul[16] = { 1, 2, 4, 8, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0.125f, 0.25f, 0.5f };
    int i;
    for (i = 0; i < 4; i++) if ((d->mask >> i) & 1)
    {
        EO r = e_r(e, d->reg, i);
        if (d->shift) E2(EOP_MUL, r, d->o[i], eo_f(mul[d->shift]), d->sat); else e_mov(e, r, d->o[i]);
    }
}
static void ed_all(EU* e, EDST* d, EO v)        // the same value for all components
{
    int i;
    for (i = 0; i < 4; i++) if ((d->mask >> i) & 1) d->o[i] = v;
    if (d->sat && !d->shift) { for (i = 0; i < 4; i++) if ((d->mask >> i) & 1) { E1(EOP_MOV, e_r(e, d->reg, i), v, E_SAT); } }
    else ed_end(e, d);
}
static EO e_dot(EU* e, const EO* a, const EO* b, int n)
{
    int i; EO s = eo_g(e_temp(e, 1));
    E2(EOP_MUL, s, a[0], b[0], 0);
    for (i = 1; i < n; i++) e_mad(e, s, s, a[i], b[i], 0);
    return s;
}
static EO e_rsq(EU* e, EO a) { EO d = eo_g(e_temp(e, 1)); e_math(e, EM_RSQ, d, eo_abs(a), eo_null(), 0); E2(EOP_SEL, d, d, eo_f(3.4028234e38f), E_COND(EC_L)); return d; }
static EO e_rcp(EU* e, EO a) { EO d = eo_g(e_temp(e, 1)); e_math(e, EM_INV, d, a, eo_null(), 0); return d; }
static EO e_pow(EU* e, EO a, EO b)
{
    // 0 to any power: 0, or 1 for exponents that are not positive
    EO d = eo_g(e_temp(e, 1)), z = eo_g(e_temp(e, 1)), x = eo_abs(e_reg(e, a));
    b = e_reg(e, b);
    e_math(e, EM_POW, d, x, b, 0);
    E2(EOP_CMP, eo_null(), b, eo_f(0), E_COND(EC_LE));
    E2(EOP_SEL, z, e_reg(e, eo_f(1)), eo_f(0), E_PRED);
    E2(EOP_CMP, eo_null(), x, eo_f(0), E_COND(EC_Z));
    E2(EOP_SEL, d, z, d, E_PRED);
    return d;
}
static EO e_log(EU* e, EO a) { EO d = eo_g(e_temp(e, 1)); e_math(e, EM_LOG, d, eo_abs(a), eo_null(), 0); E2(EOP_SEL, d, d, eo_f(-127), E_COND(EC_GE)); return d; }

// A sample: coordinates c[0..3]; the result goes to four components in a row. flags as in hp_tex: 1 divided by w,
// 4 divided by z, 2 c[3] is a bias, 8 divided if the stage says so
static void e_sample(EU* e, const EO* c, int s, int flags, int out)
{
    int n, i, m, dims, bias = (flags & 2) != 0;
    if (!((e->k->have >> s) & 1)) { for (i = 0; i < 4; i++) E1(EOP_MOV, eo_g(out + i * e->w), eo_f(i == 3 ? 1.0f : 0.0f), 0); return; }
    dims = ((e->k->cube | e->k->volume) >> s) & 1 ? 3 : 2;
    n = dims + bias; m = e_temp(e, n);
    if (bias) E1(EOP_MOV, eo_g(m), c[3], 0);
    EO q; int div = 0;
    if (flags & 4) { q = e_rcp(e, c[2]); div = 1; }
    else if ((flags & 1) || ((flags & 8) && ((e->k->proj >> s) & 1))) { q = e_rcp(e, c[3]); div = 1; }
    for (i = 0; i < dims; i++)
    {
        EO d = eo_g(m + (i + bias) * e->w);
        if (div && !(i == 2 && (flags & 4))) E2(EOP_MUL, d, c[i], q, 0); else E1(EOP_MOV, d, c[i], 0);
    }
    if (e->gcn) { gc_sample(e, m, n, s, bias, out); return; }
    if ((e->k->cube >> s) & 1)              // the greatest component has to be 1
    {
        EO x = eo_g(m + bias * e->w), y = eo_g(m + (bias + 1) * e->w), z = eo_g(m + (bias + 2) * e->w), t = eo_g(e_temp(e, 1));
        E2(EOP_SEL, t, eo_abs(x), eo_abs(y), E_COND(EC_GE)); E2(EOP_SEL, t, t, eo_abs(z), E_COND(EC_GE));
        t = e_rcp(e, t);
        E2(EOP_MUL, x, x, t, 0); E2(EOP_MUL, y, y, t, 0); E2(EOP_MUL, z, z, t, 0);
    }
    {
        // send: destination as words, source as unsigned integers
        u32 desc = (u32)(n * e->w) << 25 | (u32)(4 * e->w) << 20 | (e->w == 2 ? 2u : 1u) << 17 | (u32)bias << 12 | (u32)s << 8 | (u32)(s + 4);
        e_words(e, EOP_SEND | (e->w == 2 ? 4u : 3u) << 21 | 2u << 24, 1u << 3 | 2u << 5 | 1u << 9 | (u32)out << 21 | 1u << 29, (u32)m << 5 | 3u << 25, desc);
    }
}
static void e_bem(EU* e, EO* uv, EO du, EO dv, int stage)      // adds the bump vector
{
    int i;
    for (i = 0; i < 2; i++)
    {
        EO d = eo_g(e_temp(e, 1));
        e_mad(e, d, uv[i], du, e_k(e, EK_BEM + stage * 2, i), 0);
        e_mad(e, d, d, dv, e_k(e, EK_BEM + stage * 2, i + 2), 0);
        uv[i] = d;
    }
}

static void eu_shader(EU* e, const u32* p)
{
    int i, major = (p[0] >> 8) & 255, minor = p[0] & 255, first = -1, row, k;
    EO rows[4]; int keep = 0, keepHigh = e->high;
    for (k = 0; k < 4; k++) rows[k] = eo_f(0);
    for (p++; *p != 0xFFFF && !e->err; )
    {
        u32 t = *p, op = t & 0xFFFF; const u32* a = p + 1; EDST d; EO s[3][4], v; int n, m;
        if (op == 0xFFFE) { p += 1 + ((t >> 16) & 0x7FFF); continue; }
        n = major >= 2 ? (int)((t >> 24) & 15) : sh_operands((int)op, 1, minor);
        p += 1 + n;
        if (op == 0 || op == 0xFFFD || op == 31 || op == 81) continue;
        if (t & 0x10000000u) { e->err = "predicate"; return; }
        if (!keep) e->high = keepHigh;
        m = (int)(a[0] >> 16) & 15;
#define LD(j, comp) (s[j][comp] = es_load(e, a[1 + (j)], comp))
#define EACH(x) for (i = 0; i < 4; i++) if ((m >> i) & 1) { x; }
        switch (op)
        {
        case 1: d = ed_begin(e, a[0], a + 1, 1, -1); EACH(E1(EOP_MOV, d.o[i], LD(0, i), DS(d))) ed_end(e, &d); break;
        case 2: d = ed_begin(e, a[0], a + 1, 2, -1); EACH(LD(0, i); LD(1, i); E2(EOP_ADD, d.o[i], s[0][i], s[1][i], DS(d))) ed_end(e, &d); break;
        case 3: d = ed_begin(e, a[0], a + 1, 2, -1); EACH(LD(0, i); LD(1, i); E2(EOP_ADD, d.o[i], s[0][i], eo_neg(s[1][i]), DS(d))) ed_end(e, &d); break;
        case 4: d = ed_begin(e, a[0], a + 1, 3, -1); EACH(LD(0, i); LD(1, i); LD(2, i); e_mad(e, d.o[i], s[2][i], s[0][i], s[1][i], DS(d))) ed_end(e, &d); break;
        case 5: d = ed_begin(e, a[0], a + 1, 2, -1); EACH(LD(0, i); LD(1, i); E2(EOP_MUL, d.o[i], s[0][i], s[1][i], DS(d))) ed_end(e, &d); break;
        case 10: d = ed_begin(e, a[0], a + 1, 2, -1); EACH(LD(0, i); LD(1, i); E2(EOP_SEL, d.o[i], s[0][i], s[1][i], E_COND(EC_L) | DS(d))) ed_end(e, &d); break;
        case 11: d = ed_begin(e, a[0], a + 1, 2, -1); EACH(LD(0, i); LD(1, i); E2(EOP_SEL, d.o[i], s[0][i], s[1][i], E_COND(EC_GE) | DS(d))) ed_end(e, &d); break;
        case 6:
            d = ed_begin(e, a[0], a + 1, 0, 0); v = e_rcp(e, LD(0, 3)); E2(EOP_SEL, v, v, eo_f(3.4028234e38f), E_COND(EC_L)); ed_all(e, &d, v); break;
        case 7: d = ed_begin(e, a[0], a + 1, 0, 0); ed_all(e, &d, e_rsq(e, LD(0, 3))); break;
        case 8: case 9: case 90:
            n = op == 90 ? 2 : op == 8 ? 3 : 4;
            d = ed_begin(e, a[0], a + 1, 0, 0);
            for (i = 0; i < n; i++) { LD(0, i); LD(1, i); }
            v = e_dot(e, s[0], s[1], n);
            if (op == 90) E2(EOP_ADD, v, v, LD(2, 0), 0);
            ed_all(e, &d, v);
            break;
        case 12: case 13:
            d = ed_begin(e, a[0], a + 1, 2, -1); v = e_reg(e, eo_f(1));
            EACH(LD(0, i); LD(1, i); E2(EOP_CMP, eo_null(), s[0][i], s[1][i], E_COND(op == 12 ? EC_L : EC_GE)); E2(EOP_SEL, d.o[i], v, eo_f(0), E_PRED | DS(d)))
            ed_end(e, &d);
            break;
        case 14: d = ed_begin(e, a[0], a + 1, 0, 0); v = eo_g(e_temp(e, 1)); e_math(e, EM_EXP, v, LD(0, 3), eo_null(), 0); ed_all(e, &d, v); break;
        case 15: d = ed_begin(e, a[0], a + 1, 0, 0); ed_all(e, &d, e_log(e, LD(0, 3))); break;
        case 32: d = ed_begin(e, a[0], a + 1, 0, 0); LD(0, 3); LD(1, 3); ed_all(e, &d, e_pow(e, s[0][3], s[1][3])); break;
        case 37:
            d = ed_begin(e, a[0] & ~0xC0000u, a + 1, 1, 0); LD(0, 3);
            if (m & 1) e_math(e, EM_COS, d.o[0], s[0][3], eo_null(), DS(d));
            if (m & 2) e_math(e, EM_SIN, d.o[1], s[0][3], eo_null(), DS(d));
            ed_end(e, &d);
            break;
        case 18: d = ed_begin(e, a[0], a + 1, 3, -1); EACH(LD(0, i); LD(1, i); LD(2, i); e_op3(e, EOP_LRP, d.o[i], s[0][i], s[1][i], s[2][i], DS(d))) ed_end(e, &d); break;
        case 19: d = ed_begin(e, a[0], a + 1, 1, -1); EACH(E1(EOP_FRC, d.o[i], LD(0, i), DS(d))) ed_end(e, &d); break;
        case 20: case 21: case 22: case 23: case 24:
        {
            static const u8 dim[5][2] = { { 4, 4 }, { 4, 3 }, { 3, 4 }, { 3, 3 }, { 3, 2 } };
            d = ed_begin(e, a[0], a + 1, 2, dim[op - 20][1]);
            for (k = 0; k < dim[op - 20][0]; k++) LD(0, k);
            for (i = 0; i < dim[op - 20][1]; i++) if ((m >> i) & 1)
            {
                for (k = 0; k < dim[op - 20][0]; k++) s[1][k] = es_load(e, a[2] + (u32)i, k);
                e_mov(e, d.o[i], v = e_dot(e, s[0], s[1], dim[op - 20][0]));
                if (DS(d)) E1(EOP_MOV, d.o[i], v, E_SAT);
            }
            ed_end(e, &d);
            break;
        }
        case 33:
            d = ed_begin(e, a[0], a + 1, 2, 0);
            for (i = 0; i < 3; i++) { LD(0, i); LD(1, i); }
            for (i = 0; i < 3; i++) if ((m >> i) & 1)
            {
                int y = (i + 1) % 3, z = (i + 2) % 3;
                v = eo_g(e_temp(e, 1));
                E2(EOP_MUL, v, s[0][z], s[1][y], 0);
                e_mad(e, d.o[i], eo_neg(v), s[0][y], s[1][z], DS(d));
            }
            ed_end(e, &d);
            break;
        case 35: d = ed_begin(e, a[0], a + 1, 1, -1); EACH(E1(EOP_MOV, d.o[i], eo_abs(e_reg(e, LD(0, i))), DS(d))) ed_end(e, &d); break;
        case 36:
            d = ed_begin(e, a[0], a + 1, 1, 0);
            for (i = 0; i < 4; i++) if (i < 3 || (m & 8)) LD(0, i);
            v = e_rsq(e, e_dot(e, s[0], s[0], 3));
            EACH(E2(EOP_MUL, d.o[i], s[0][i], v, DS(d)))
            ed_end(e, &d);
            break;
        case 80: case 88:
            d = ed_begin(e, a[0], a + 1, 3, (op == 80 && minor < 4 && major == 1) ? 0 : -1);
            for (i = 0; i < 4; i++) if ((m >> i) & 1)
            {
                s[0][i] = es_load(e, a[1], (op == 80 && minor < 4 && major == 1) ? 3 : i); LD(1, i); LD(2, i);
                if (op == 80) E2(EOP_CMP, eo_null(), s[0][i], eo_f(0.5f), E_COND(EC_G)); else E2(EOP_CMP, eo_null(), s[0][i], eo_f(0), E_COND(EC_GE));
                E2(EOP_SEL, d.o[i], s[1][i], s[2][i], E_PRED | DS(d));
            }
            ed_end(e, &d);
            break;
        case 65:
        {
            int r = es_reg(e, a[0], &k), mm = major >= 2 ? m : 7;
            e->kill = 1;
            for (i = 0; i < 4; i++) if ((mm >> i) & 1) e_op(e, EOP_CMP, eo_null(), e_in(e, r, i), eo_f(0), E_COND(EC_GE) | E_PRED, E_F1);
            break;
        }
        case 64:
            if (minor == 4)
            {
                int mod = (int)(a[1] >> 24) & 15;
                d = ed_begin(e, a[0] & ~0x80000u, a + 1, 1, 0);
                if (mod == 9 || mod == 10) v = e_rcp(e, LD(0, mod == 9 ? 2 : 3));
                for (i = 0; i < 3; i++) if ((m >> i) & 1) { LD(0, i); if ((mod == 9 || mod == 10) && i < 2) E2(EOP_MUL, d.o[i], s[0][i], v, DS(d)); else E1(EOP_MOV, d.o[i], s[0][i], DS(d)); }
                ed_end(e, &d);
            }
            else
            {
                k = R_TEX + (int)(a[0] & 7);
                EACH(E1(EOP_MOV, e_r(e, k, i), i == 3 ? eo_f(1) : e_in(e, k, i), E_SAT))
            }
            break;
        case 66:
        {
            int smp, fl, dst = (((a[0] >> 28) & 7) == 3 ? R_TEX : R_TEMP) + (int)(a[0] & 31), out; u32 src;
            if (major >= 2) { src = a[1]; smp = (int)(a[2] & 15); fl = (int)((t >> 16) & 3); }
            else if (minor == 4) { src = a[1]; smp = (int)(a[0] & 15); fl = 0; }
            else { smp = (int)(a[0] & 15); src = 0xB0E40000u | (u32)smp; fl = 8; }
            if (((src >> 24) & 15) == 9) fl |= 4;
            if (((src >> 24) & 15) == 10) fl |= 1;
            for (i = 0; i < 4; i++)
                if (i < 2 || (i == 2 && ((((e->k->cube | e->k->volume) >> smp) & 1) || (fl & 4))) || (i == 3 && ((fl & 3) || ((fl & 8) && ((e->k->proj >> smp) & 1))))) s[0][i] = es_load(e, src, i);
            if (m == 15 && (((a[0] >> 28) & 7) == 0 || ((a[0] >> 28) & 7) == 3)) { e->whole[dst] = 1; e_r(e, dst, 0); }
            if (m == 15 && e->r[dst][1] == e->r[dst][0] + e->w && e->r[dst][2] == e->r[dst][1] + e->w && e->r[dst][3] == e->r[dst][2] + e->w) e_sample(e, s[0], smp, fl, e->r[dst][0]);
            else { out = e_temp(e, 4); e_sample(e, s[0], smp, fl, out); EACH(e_mov(e, e_r(e, dst, i), eo_g(out + i * e->w))) }
            break;
        }
        case 67: case 68:
        {
            int out = e_temp(e, 4), src = R_TEX + (int)(a[1] & 7);
            k = (int)(a[0] & 7);
            for (i = 0; i < 4; i++) if (i < 2 || (((e->k->cube | e->k->volume) >> k) & 1)) s[0][i] = e_in(e, R_TEX + k, i);
            e_bem(e, s[0], e_in(e, src, 0), e_in(e, src, 1), k);
            e_sample(e, s[0], k, 0, out);
            if (op == 68)
            {
                v = eo_g(e_temp(e, 1));
                e_mad(e, v, e_k(e, EK_BEM + k * 2 + 1, 1), e_in(e, src, 2), e_k(e, EK_BEM + k * 2 + 1, 0), E_SAT);
                for (i = 0; i < 3; i++) E2(EOP_MUL, eo_g(out + i * e->w), eo_g(out + i * e->w), v, 0);
            }
            for (i = 0; i < 4; i++) e_mov(e, e_r(e, R_TEX + k, i), eo_g(out + i * e->w));
            break;
        }
        case 89:
            d = ed_begin(e, a[0] & ~0xC0000u, a + 1, 2, 0);
            for (i = 0; i < 2; i++) { LD(0, i); LD(1, i); }
            e_bem(e, s[0], s[1][0], s[1][1], (int)(a[0] & 7));
            for (i = 0; i < 2; i++) if ((d.mask >> i) & 1) E1(EOP_MOV, d.o[i], s[0][i], DS(d));
            ed_end(e, &d);
            break;
        case 71: case 72: case 73: case 74: case 76: case 77: case 85: case 86:
        {
            int last = op == 72 || op == 74 || op == 76 || op == 77 || op == 86, out;
            k = (int)(a[0] & 7);
            if ((op == 71 || op == 73) && first < 0) { first = k; }
            if (op == 85) first = k;
            row = first < 0 ? 0 : k - first;
            if (row > 2) { e->err = "texm3x3"; return; }
            for (i = 0; i < 3; i++) { s[0][i] = e_in(e, R_TEX + k, i); s[1][i] = es_load(e, a[1], i); }
            rows[row] = e_dot(e, s[0], s[1], 3);
            if (op == 85) { for (i = 0; i < 4; i++) e_mov(e, e_r(e, R_TEX + k, i), rows[row]); first = -1; keep = 0; continue; }
            keep = 1;                               // the rows stay in their temporary registers
            if (!last) continue;
            if (op == 72) rows[2] = eo_f(0);
            rows[3] = eo_f(1);
            if (op == 76 || op == 77)
            {
                EO ev[3], a1, b1;
                for (i = 0; i < 3; i++) ev[i] = op == 77 ? e_in(e, R_TEX + k - 2 + i, 3) : es_load(e, a[2], i);
                a1 = e_dot(e, rows, ev, 3); b1 = e_dot(e, rows, rows, 3);
                v = eo_g(e_temp(e, 1));
                E2(EOP_MUL, v, a1, e_rcp(e, b1), 0); E2(EOP_ADD, v, v, v, 0); E2(EOP_SEL, v, v, eo_f(3.4028234e38f), E_COND(EC_L));
                for (i = 0; i < 3; i++) { EO r = eo_g(e_temp(e, 1)); e_mad(e, r, eo_neg(ev[i]), rows[i], v, 0); rows[i] = r; }
            }
            if (op != 86) { out = e_temp(e, 4); e_sample(e, rows, k, 0, out); for (i = 0; i < 4; i++) e_mov(e, e_r(e, R_TEX + k, i), eo_g(out + i * e->w)); }
            else for (i = 0; i < 4; i++) e_mov(e, e_r(e, R_TEX + k, i), rows[i]);
            first = -1; keep = 0;
            break;
        }
        default: e->err = "instruction"; return;
        }
    }
    e->high = keepHigh;
}

// ---- texture stages, as in ff_shade
typedef struct { EO *cur, *tmp, *tex; } ESTAGE;
static EO et_arg(EU* e, const ESTAGE* x, int arg, int stage, int k)
{
    EO v, d;
    if (arg & 0x20) k = 3;
    switch (arg & 15)
    {
        case 0: v = e_in(e, R_IN, k); break;
        case 1: v = x->cur[k]; break;
        case 2: v = x->tex[k]; break;
        case 4: v = e_in(e, R_IN + 1, k); break;
        case 5: v = x->tmp[k]; break;
        case 6: v = e_k(e, EK_STAGE + stage, k); break;
        default: v = e_k(e, EK_TFACT, k); break;
    }
    if (!(arg & 0x10)) return v;
    d = eo_g(e_temp(e, 1));
    E2(EOP_ADD, d, eo_neg(v), eo_f(1), 0);
    return d;
}
static void eu_stages(EU* e, EO* out)
{
    const EKEY* c = e->k;
    EO cur[4], tmp[4], tex[4], old[4], n[4]; ESTAGE x = { cur, tmp, tex };
    int i, k, bump = 0, high = e->high, turn[2] = { 0, 0 };
    for (k = 0; k < 4; k++) { cur[k] = e_in(e, R_IN, k); tmp[k] = eo_f(0); tex[k] = eo_f(1); }
    for (i = 0; i < c->nstage && !e->err; i++)
    {
        e->high = high;
        for (k = 0; k < 4; k++) old[k] = tex[k];
        if ((c->have >> i) & 1)
        {
            EO u[4]; int o = e_r(e, R_TEMP + 8 + (i & 1), 0).nr, q;     // two sets of registers in turn: the last stage may be needed for bump mapping
            for (k = 0; k < 4; k++)
                if (k < 2 || (k == 2 && (((c->cube | c->volume) >> i) & 1)) || (k == 3 && ((c->proj >> i) & 1))) u[k] = e_in(e, R_TEX + i, k);
            if (bump) e_bem(e, u, old[0], old[1], i - 1);
            e_sample(e, u, i, 8, o);
            for (k = 0; k < 4; k++) tex[k] = eo_g(o + k * e->w);
            if (bump == 2)
            {
                EO l = eo_g(e_temp(e, 1));
                q = EK_BEM + (i - 1) * 2 + 1;
                e_mad(e, l, e_k(e, q, 1), e_reg(e, old[2]), e_k(e, q, 0), 0);
                for (k = 0; k < 3; k++) E2(EOP_MUL, tex[k], tex[k], l, 0);
            }
        }
        else for (k = 0; k < 4; k++) tex[k] = eo_f(1);
        bump = c->st[i].op[0] == 22 ? 1 : c->st[i].op[0] == 23 ? 2 : 0;
        // current and temp have two sets of registers each: the old values are needed until all four are ready
        int isT = c->st[i].result == 5, into = R_TEMP + isT * 2 + (turn[isT] ^= 1), hi2 = e->high;
        for (k = 0; k < 4; k++)
        {
            int al = k == 3, op = c->st[i].op[al], j; const u8* g3 = c->st[i].arg[al]; EO a, b, d, v, w;
            e->high = hi2;
            n[k] = v = e_r(e, into, k);
            if (op <= 1 || op == 22 || op == 23) { e_mov(e, v, cur[k]); continue; }
            if (al && c->st[i].op[0] == 24) { e_mov(e, v, n[0]); continue; }
            d = eo_g(e_temp(e, 1));
            if (op != 24) { a = et_arg(e, &x, g3[1], i, k); b = et_arg(e, &x, g3[2], i, k); }
            switch (op)
            {
                case 2: E1(EOP_MOV, v, a, E_SAT); break;
                case 3: E1(EOP_MOV, v, b, E_SAT); break;
                case 5: case 6: E2(EOP_MUL, d, a, b, 0); E2(EOP_MUL, v, d, eo_f(op == 5 ? 2.0f : 4.0f), E_SAT); break;
                case 7: E2(EOP_ADD, v, a, b, E_SAT); break;
                case 8: E2(EOP_ADD, d, a, b, 0); E2(EOP_ADD, v, d, eo_f(-0.5f), E_SAT); break;
                case 9: E2(EOP_ADD, d, a, b, 0); E2(EOP_ADD, d, d, eo_f(-0.5f), 0); E2(EOP_ADD, v, d, d, E_SAT); break;
                case 10: E2(EOP_ADD, v, a, eo_neg(b), E_SAT); break;
                case 11: E2(EOP_ADD, d, a, b, 0); e_mad(e, v, d, eo_neg(e_reg(e, a)), b, E_SAT); break;
                case 12: case 13: case 14: case 16:
                    w = op == 12 ? e_in(e, R_IN, 3) : op == 13 ? tex[3] : op == 14 ? e_k(e, EK_TFACT, 3) : cur[3];
                    e_op3(e, EOP_LRP, v, w, a, b, E_SAT); break;
                case 15: E2(EOP_ADD, d, eo_neg(tex[3]), eo_f(1), 0); e_mad(e, v, a, b, d, E_SAT); break;
                case 18: e_mad(e, v, a, b, et_arg(e, &x, g3[1] | 0x20, i, k), E_SAT); break;
                case 19: e_mad(e, v, et_arg(e, &x, g3[1] | 0x20, i, k), a, b, E_SAT); break;
                case 20: w = et_arg(e, &x, g3[1] | 0x20, i, k); E2(EOP_ADD, d, eo_neg(w), eo_f(1), 0); e_mad(e, v, a, b, d, E_SAT); break;
                case 21: w = et_arg(e, &x, g3[1] | 0x20, i, k); E2(EOP_ADD, d, eo_neg(a), eo_f(1), 0); e_mad(e, v, w, d, b, E_SAT); break;
                case 24:
                    for (j = 0; j < 3; j++)
                    {
                        int h = e->high; EO q = eo_g(e_temp(e, 1)), r = eo_g(e_temp(e, 1));
                        E2(EOP_ADD, q, et_arg(e, &x, g3[1], i, j), eo_f(-0.5f), 0); E2(EOP_ADD, r, et_arg(e, &x, g3[2], i, j), eo_f(-0.5f), 0);
                        if (j) e_mad(e, d, d, q, r, 0); else E2(EOP_MUL, d, q, r, 0);
                        e->high = h;
                    }
                    E2(EOP_MUL, v, d, eo_f(4), E_SAT);
                    break;
                case 25: e_mad(e, v, et_arg(e, &x, g3[0], i, k), a, b, E_SAT); break;
                case 26: e_op3(e, EOP_LRP, v, et_arg(e, &x, g3[0], i, k), a, b, E_SAT); break;
                default: E2(EOP_MUL, v, a, b, E_SAT); break;
            }
        }
        for (k = 0; k < 4; k++) if (c->st[i].result == 5) tmp[k] = n[k]; else cur[k] = n[k];
    }
    e->high = high;
    for (k = 0; k < 4; k++)
    {
        out[k] = cur[k];
        if (c->specular && k < 3) { out[k] = e_r(e, R_OUT, k); E2(EOP_ADD, out[k], cur[k], e_in(e, R_IN + 1, k), 0); E2(EOP_SEL, out[k], out[k], eo_f(1), E_COND(EC_L)); }
    }
}

static void eu_body(EU* e)
{
    const EKEY* k = e->k;
    EO out[4][4]; int i, n, c, left = k->rts ? k->rts : 1;
    if (k->clear) for (c = 0; c < 4; c++) out[0][c] = e_k(e, EK_TFACT, c);
    else if (k->tokens)
    {
        eu_shader(e, k->tokens);
        for (i = 0; i < 4; i++) for (c = 0; c < 4; c++) if ((left >> i) & 1) out[i][c] = e_r(e, ((k->tokens[0] >> 8) & 255) == 1 && !i ? R_TEMP : R_OUT + i, c);
    }
    else eu_stages(e, out[0]);
    if (k->clear || !k->tokens) for (i = 1; i < 4; i++) for (c = 0; c < 4; c++) out[i][c] = out[0][c];
    if (k->fog)
    {
        EO f = eo_g(e_temp(e, 1)); int m = (k->fog - 1) & 3;
        if (k->fog == 1) { for (n = 0; n < k->nattr && k->areg[n] != 255; n++) {} e->needBary = 1; E2(EOP_PLN, f, eo_s(e->setup + n * 2, 0), eo_g(e->bary), E_SAT); }
        else
        {
            EO q;
            if (k->fog > 4) { e->needW = 1; q = eo_g(e->wreg); if (!e->gcn) q = e_rcp(e, q); } else { e->needZ = 1; q = eo_g(e->zreg); }
            if (m == 3) { E2(EOP_ADD, f, eo_neg(q), e_k(e, EK_FOG + 1, 1), 0); E2(EOP_MUL, f, f, e_k(e, EK_FOG + 1, 0), E_SAT); }
            else { E2(EOP_MUL, f, q, e_k(e, EK_FOG + 1, 2), 0); if (m == 2) E2(EOP_MUL, f, f, f, 0); E2(EOP_MUL, f, f, eo_f(-1.44269504f), 0); e_math(e, EM_EXP, f, f, eo_null(), E_SAT); }
        }
        for (c = 0; c < 3; c++) { EO r = eo_g(e_temp(e, 1)); e_op3(e, EOP_LRP, r, f, out[0][c], e_k(e, EK_FOG, c), 0); out[0][c] = r; }
    }
    if (e->gcn) { gc_end(e, out, left); return; }
    for (i = 0; i < 4; i++)
    {
        if (!((left >> i) & 1)) continue;
        left &= ~(1 << i);
        // the colors into a row. The results of the fog lie above, the last of them may be where alpha goes: it is moved before
        int msg = EU_MSG;
        for (c = 0; c < 4; c++) E1(EOP_MOV, eo_g(msg + c * e->w), out[i][c], 0);
        u32 desc = (u32)(4 * e->w) << 25 | 0x30000u | (e->w == 2 ? 0u : 0x400u) | (left ? 0 : 0x80001000u) | (u32)i;
        e_words(e, EOP_SENDC | (e->w == 2 ? 4u : 3u) << 21 | 5u << 24 | (e->kill ? E_PRED : 0), (e->kill ? E_F1 : 0) | 2u << 5 | 1u << 9 | 1u << 29, (u32)msg << 5 | 3u << 25, desc);
    }
}

typedef struct { int size, start, kill, needZ, needW, needBary, nk, regs; u8 klist[64]; } ECODE;
// Translates for 8 (w = 1) or 16 pixels (w = 2) at a time. Returns NULL or the reason why it is not possible
static const char* eu_try(const EKEY* k, int w, int lazy, u32* buf, u32 words, ECODE* o)
{
    static EU x, last; EU* e = &x; int pass, i, c, n = 0, most = k->gcn ? 192 : 128, top = most;
    memset(&last, 0, sizeof(last));
    // the numbers of constants and inputs decide where registers begin: the first passes only collect them
    for (pass = 0; pass < 6; pass++)
    {
        memset(e, 0, sizeof(*e));
        e->p = buf; e->end = buf + words; e->w = w; e->k = k; e->lazy = lazy;
        e->kill = last.kill; e->needZ = last.needZ; e->needW = last.needW; e->needBary = last.needBary; e->nk = last.nk;
        memcpy(e->kslot, last.kslot, sizeof(e->kslot)); memcpy(e->klist, last.klist, sizeof(e->klist)); memcpy(e->whole, last.whole, sizeof(e->whole));
        for (i = 0; i < R_COUNT; i++) e->attr[i] = -1;
        for (i = 0; i < k->nattr; i++) if (k->areg[i] < R_COUNT) e->attr[k->areg[i]] = i;
        n = 2;
        e->bary = n; if (e->needBary) n += 2 * w;
        e->zreg = n; if (e->needZ) n += w;
        e->wreg = n; if (e->needW) n += w;
        e->start = n; n += (e->nk + 1) / 2;
        e->setup = n; n += k->nattr * 2;
        if (k->gcn) { e->gcn = 1; e->start = GC_KREG; e->setup = GC_SETUP; e->needBary = 1; e->zreg = 2; e->wreg = 2 + e->needZ; n = e->wreg + e->needW; }
        e->low = n; e->high = e->least = top;
        if (!k->tokens) e->whole[R_TEMP + 8] = e->whole[R_TEMP + 9] = 1;
        if (e->gcn) gc_begin(e);
        else if (e->kill)       // f1.0: pixels that are drawn
            e_words(e, EOP_MOV, 2u << 5 | 1u << 9 | 2u << 11 | 0x31u << 21 | 1u << 29 | E_ALL, 1u << 5 | 28u, 0);
        for (i = R_IN; i < R_OUT; i++)
            for (c = 0; c < 4; c++) if ((last.read[i] >> c) & 1) e_input(e, e_r(e, i, c), i, c);
        eu_body(e);
        if (e->err && e->err != eg_regs) return e->err;
        if (pass && e->err) return e->err;
        if (pass && !memcmp(e->read, last.read, sizeof(e->read)) && !memcmp(e->whole, last.whole, sizeof(e->whole)) && e->nk == last.nk && e->kill == last.kill && e->needZ == last.needZ && e->needW == last.needW && e->needBary == last.needBary)
        {
            if (e->gcn && top == most && e->low < e->least) { top = e->low + most - e->least; last = *e; continue; }      // once more without a gap between the registers
            o->regs = top;
            o->size = (int)(e->p - buf) * 4; o->start = e->start; o->kill = e->kill; o->needZ = e->needZ; o->needW = e->needW; o->needBary = e->needBary; o->nk = e->nk;
            memcpy(o->klist, e->klist, sizeof(o->klist));
            return NULL;
        }
        last = *e;
    }
    return "passes";
}
static const char* eu_compile(const EKEY* k, int w, u32* buf, u32 words, ECODE* o)
{
    const char* r = eu_try(k, w, 0, buf, words, o);
    if (r == eg_regs && k->tokens && ((k->tokens[0] >> 8) & 255) >= 2) r = eu_try(k, w, 1, buf, words, o);
    return r;
}
