// The instruction layer of d3d9_eu.h for the shader units of AMD graphics of the first GCN generation (Southern
// Islands, Radeon HD 7850). A component of a register is one vector register, the numbers are the same as on Intel.
// Numbers of instructions: AMD's public "Southern Islands Series Instruction Set Architecture".
// Scalar registers: 0-1 textures and samplers, 2-3 constants, 4 for the interpolation, 5 a single constant, 6-7 the
// pixels that are drawn, 8-19 the texture and sampler of a sample, from 20 on constants (the first GC_KMAX vectors).
#define GC_KREG   200       // EO.nr of scalar operands: constants begin here
#define GC_SETUP  232       // ... and the values of the corners here, two for each attribute
#define GC_KBASE  20
#define GC_KMAX   20
#define GC_CLAMP  (1u << 11)

static void gc_w(EU* e, u32 v) { if (e->p + 1 > e->end) { e->err = "too long"; return; } *e->p++ = v; }
static void gc_need(EU* e, int reg, int n)      // a result of a sample may still be on its way
{
    for (; n--; reg++) if (reg >= 0 && reg < 256 && (e->pend[reg >> 5] >> (reg & 31)) & 1) { gc_w(e, 0xBF8C0F70); memset(e->pend, 0, sizeof(e->pend)); return; }
}
static u32 gc_src(EU* e, EO o, u32* lit)        // number of an operand; 255: *lit follows the instruction
{
    if (o.file == 3)
    {
        static const u32 f[8] = { 0x3F000000, 0xBF000000, 0x3F800000, 0xBF800000, 0x40000000, 0xC0000000, 0x40800000, 0xC0800000 }; u32 i;
        if (!o.imm) return 128;
        for (i = 0; i < 8; i++) if (o.imm == f[i]) return 240 + i;
        *lit = o.imm;
        return 255;
    }
    if (o.scalar)
    {
        u32 k = (u32)(o.nr - GC_KREG) * 8 + o.sub / 4;
        if (e->kload) { gc_w(e, 0xBF8C007F); e->kload = 0; }
        if (k < GC_KMAX * 4) return GC_KBASE + k;
        gc_w(e, 0xC0000000 | 5u << 15 | 1u << 9 | 1u << 8 | k); gc_w(e, 0xBF8C007F);
        return 5;
    }
    gc_need(e, o.nr, 1);
    return 256 + o.nr;
}
static void gc_mov(EU* e, int d, EO a);
static EO gc_v(EU* e, EO a)                     // in a vector register, without sign changes
{
    EO t;
    if (a.file == 1 && !a.scalar && !a.neg && !a.abs) return a;
    t = eo_g(e_temp(e, 1)); gc_mov(e, t.nr, a);
    return t;
}
// The long form: up to three operands, signs, clamping; no literals and only one scalar register
static void gc_vop3(EU* e, u32 op, int d, EO* s, int n, u32 fl)
{
    u32 q[3] = { 0, 0, 0 }, lit = 0, w0 = 0xD0000000 | op << 17 | fl | (u32)d, w1 = 0; int i, sg = -1;
    for (i = 0; i < n; i++)
    {
        if (s[i].file == 1 && s[i].scalar)
        {
            int k = s[i].nr * 8 + s[i].sub / 4;
            if (sg >= 0 && sg != k) { EO t = s[i], v; t.neg = t.abs = 0; v = gc_v(e, t); v.neg = s[i].neg; v.abs = s[i].abs; s[i] = v; } else sg = k;
        }
        else if (s[i].file == 3 && gc_src(e, s[i], &lit) == 255) s[i] = gc_v(e, s[i]);
    }
    for (i = 0; i < n; i++)
    {
        q[i] = gc_src(e, s[i], &lit);
        if (s[i].abs) w0 |= 1u << (8 + i);
        if (s[i].neg) w1 |= 1u << (29 + i);
    }
    if (d < 256) gc_need(e, d, 1);
    gc_w(e, w0); gc_w(e, w1 | q[0] | q[1] << 9 | q[2] << 18);
}
static void gc_op1(EU* e, u32 op, int d, EO a, int sat)
{
    u32 lit = 0, s;
    if (sat || a.neg || a.abs) { gc_vop3(e, 0x180 + op, d, &a, 1, sat ? GC_CLAMP : 0); return; }
    s = gc_src(e, a, &lit); gc_need(e, d, 1);
    gc_w(e, 0x7E000000 | (u32)d << 17 | op << 9 | s);
    if (s == 255) gc_w(e, lit);
}
static void gc_mov(EU* e, int d, EO a)
{
    EO s[2];
    if (!a.neg && !a.abs) { gc_op1(e, 1, d, a, 0); return; }
    s[0] = a; s[1] = eo_f(1.0f); gc_vop3(e, 0x108, d, s, 2, 0);            // times 1: a move cannot change signs
}
static void gc_op2(EU* e, u32 op, int swap, int d, EO a, EO b, int sat)    // swap: operation with the operands exchanged, -1: none
{
    if (!sat && !a.neg && !a.abs && !b.neg && !b.abs)
    {
        if ((b.file == 3 || b.scalar) && swap >= 0 && a.file == 1 && !a.scalar) { EO t = a; a = b; b = t; op = (u32)swap; }
        if (b.file == 1 && !b.scalar)
        {
            u32 lit = 0, s = gc_src(e, a, &lit);
            gc_need(e, b.nr, 1); gc_need(e, d, 1);
            gc_w(e, op << 25 | (u32)d << 17 | (u32)b.nr << 9 | s);
            if (s == 255) gc_w(e, lit);
            return;
        }
    }
    EO s[2]; s[0] = a; s[1] = b;
    gc_vop3(e, 0x100 + op, d, s, 2, sat ? GC_CLAMP : 0);
}
static void gc_mad(EU* e, int d, EO a, EO b, EO c, int sat) { EO s[3]; s[0] = a; s[1] = b; s[2] = c; gc_vop3(e, 0x141, d, s, 3, sat ? GC_CLAMP : 0); }     // a * b + c
static void gc_cmp(EU* e, u32 op, EO a, EO b)   // the result is a bit for each pixel in VCC
{
    static const u8 turned[16] = { 0, 4, 2, 6, 1, 5, 3, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
    if (!a.neg && !a.abs && !b.neg && !b.abs)
    {
        if ((b.file == 3 || b.scalar) && a.file == 1 && !a.scalar) { EO t = a; a = b; b = t; op = turned[op]; }
        if (b.file == 1 && !b.scalar)
        {
            u32 lit = 0, s = gc_src(e, a, &lit);
            gc_need(e, b.nr, 1);
            gc_w(e, 0x7C000000 | op << 17 | (u32)b.nr << 9 | s);
            if (s == 255) gc_w(e, lit);
            return;
        }
    }
    EO s[2]; s[0] = a; s[1] = b;
    gc_vop3(e, op, 106, s, 2, 0);
}
static void gc_op(EU* e, int op, EO d, EO a, EO b, u32 fl, u32 fl2)
{
    static const u8 cmp[7] = { 0, 2, 13, 4, 6, 1, 3 };          // equal, not equal, greater, greater or equal, less, less or equal
    int sat = (fl & E_SAT) != 0, fn = (int)(fl >> 24) & 15, r = d.nr; EO t;
    switch (op)
    {
        case EOP_MOV:
            if (a.scalar && a.nr >= GC_SETUP)                   // the value of the first corner
            {
                gc_need(e, r, 1); gc_w(e, 0xC8000002 | (u32)r << 18 | 2u << 16 | (u32)((a.nr - GC_SETUP) >> 1) << 10 | (u32)(((a.nr - GC_SETUP) & 1) * 2 + (a.sub >= 16)) << 8);
                return;
            }
            if (sat) { EO s[2]; s[0] = a; s[1] = eo_f(1.0f); gc_vop3(e, 0x108, r, s, 2, GC_CLAMP); } else gc_mov(e, r, a);
            return;
        case EOP_PLN:
        {
            u32 w = 0xC8000000 | (u32)r << 18 | (u32)((a.nr - GC_SETUP) >> 1) << 10 | (u32)(((a.nr - GC_SETUP) & 1) * 2 + (a.sub >= 16)) << 8;
            gc_need(e, r, 1); gc_w(e, w); gc_w(e, w | 1u << 16 | 1);
            if (sat) { EO s[2]; s[0] = d; s[1] = eo_f(1.0f); gc_vop3(e, 0x108, r, s, 2, GC_CLAMP); }
            return;
        }
        case EOP_ADD: gc_op2(e, 3, 3, r, a, b, sat); return;
        case EOP_MUL: gc_op2(e, 8, 8, r, a, b, sat); return;
        case EOP_FRC: gc_op1(e, 0x20, r, a, sat); return;
        case EOP_RNDD: gc_op1(e, 0x24, r, a, sat); return;
        case EOP_SEL:
            if (!(fl & E_PRED)) { gc_op2(e, fn == EC_L ? 15 : 16, fn == EC_L ? 15 : 16, r, a, b, sat); return; }
            t = gc_v(e, a);
            if (b.neg || b.abs) b = gc_v(e, b);
            if (b.scalar && b.file == 1) b = gc_v(e, b);        // VCC is already a scalar register
            {
                u32 lit = 0, s = gc_src(e, b, &lit);
                gc_need(e, t.nr, 1); gc_need(e, r, 1);
                gc_w(e, (u32)r << 17 | (u32)t.nr << 9 | s);
                if (s == 255) gc_w(e, lit);
            }
            if (sat) { EO s[2]; s[0] = d; s[1] = eo_f(1.0f); gc_vop3(e, 0x108, r, s, 2, GC_CLAMP); }
            return;
        case EOP_CMP:
            gc_cmp(e, cmp[fn], a, b);
            if (fl2 & E_F1) gc_w(e, 0x87866A06);                // s_and_b64 s[6:7], s[6:7], vcc
            return;
        case EOP_MATH:
            switch (fn)
            {
                case EM_INV: gc_op1(e, 0x2A, r, a, sat); return;
                case EM_LOG: gc_op1(e, 0x27, r, a, sat); return;
                case EM_EXP: gc_op1(e, 0x25, r, a, sat); return;
                case EM_SQRT: gc_op1(e, 0x33, r, a, sat); return;
                case EM_RSQ: gc_op1(e, 0x2E, r, a, sat); return;
                case EM_SIN: case EM_COS:                       // the angle in turns
                    t = eo_g(e_temp(e, 1));
                    gc_op2(e, 8, 8, t.nr, a, eo_f(0.15915494f), 0); gc_op1(e, 0x20, t.nr, t, 0);
                    gc_op1(e, fn == EM_SIN ? 0x35 : 0x36, r, t, sat);
                    return;
                case EM_POW:
                    t = eo_g(e_temp(e, 1));
                    gc_op1(e, 0x27, t.nr, a, 0); gc_op2(e, 8, 8, t.nr, t, b, 0); gc_op1(e, 0x25, r, t, sat);
                    return;
            }
    }
    e->err = "operation";
}
static void gc_op3(EU* e, int op, EO d, EO a, EO b, EO c, u32 fl)
{
    int sat = (fl & E_SAT) != 0; EO t;
    if (op == EOP_MAD) { gc_mad(e, d.nr, b, c, a, sat); return; }
    t = eo_g(e_temp(e, 1));                                     // a * b + (c - a * c)
    gc_mad(e, t.nr, eo_neg(a), c, c, 0); gc_mad(e, d.nr, a, b, t, sat);
}
// coordinates (and before them the bias) in registers from m on, result in four registers from out on
static void gc_sample(EU* e, int m, int n, int s, int bias, int out)
{
    u32 cube = (e->k->cube >> s) & 1;
    if (cube)
    {
        int x = m + bias, t = e_temp(e, 4), i; EO v[3], h = eo_g(e_temp(e, 1));
        for (i = 0; i < 4; i++) { v[0] = eo_g(x); v[1] = eo_g(x + 1); v[2] = eo_g(x + 2); gc_vop3(e, 0x144 + (u32)i, t + i, v, 3, 0); }     // side, two coordinates, twice the greatest
        gc_op1(e, 0x2A, t + 3, eo_abs(eo_g(t + 3)), 0);
        gc_mov(e, h.nr, eo_f(1.5f));
        gc_mad(e, x, eo_g(t + 1), eo_g(t + 3), h, 0); gc_mad(e, x + 1, eo_g(t + 2), eo_g(t + 3), h, 0); gc_mov(e, x + 2, eo_g(t));
    }
    gc_need(e, m, n); gc_need(e, out, 4);
    gc_w(e, 0xC0C00000 | 8u << 15 | 0u << 9 | 1u << 8 | (u32)s * 12);          // s_load_dwordx8 s[8:15], s[0:1]
    gc_w(e, 0xC0800000 | 16u << 15 | 0u << 9 | 1u << 8 | ((u32)s * 12 + 8));   // s_load_dwordx4 s[16:19], s[0:1]
    gc_w(e, 0xBF8C007F); e->kload = 0;
    gc_w(e, 0xF0000F00 | (bias ? 0x25u : 0x20u) << 18 | cube << 14); gc_w(e, (u32)m | (u32)out << 8 | 2u << 16 | 4u << 21);
    e->pend[out >> 5] |= 15u << (out & 31);
    if ((out & 31) > 28) e->pend[(out >> 5) + 1] |= 15u >> (32 - (out & 31));
}
static void gc_begin(EU* e)
{
    int i = 0, n = e->nk < GC_KMAX ? e->nk : GC_KMAX;
    gc_w(e, 0xBE86047E); gc_w(e, 0xBEFE0A7E); gc_w(e, 0xBEFC0304);              // s[6:7] = exec; whole groups of 2 x 2; m0 = s4
    for (; i + 4 <= n; i += 4) gc_w(e, 0xC1000000 | (u32)(GC_KBASE + i * 4) << 15 | 1u << 9 | 1u << 8 | (u32)i * 4);
    if (i + 2 <= n) { gc_w(e, 0xC0C00000 | (u32)(GC_KBASE + i * 4) << 15 | 1u << 9 | 1u << 8 | (u32)i * 4); i += 2; }
    if (i < n) gc_w(e, 0xC0800000 | (u32)(GC_KBASE + i * 4) << 15 | 1u << 9 | 1u << 8 | (u32)i * 4);
    e->kload = n > 0;
}
// The end: alpha test, then all targets. out: target, component
static void gc_end(EU* e, EO (*out)[4], int left)
{
    static const u8 test[9] = { 0, 0, 1, 2, 3, 4, 13, 6, 15 };
    const EKEY* k = e->k; int i, c, high = e->high;
    for (i = 0; i < 4; i++) if ((left >> i) & 1) for (c = 0; c < 4; c++) gc_need(e, out[i][c].scalar || out[i][c].file == 3 ? -1 : out[i][c].nr, 1);
    if (k->afunc) { e->kill = 1; gc_cmp(e, test[k->afunc & 15], out[0][3], e_k(e, EK_ALPHA, 0)); gc_w(e, 0x87866A06); }
    gc_w(e, 0xBEFE0406);                                                        // exec = s[6:7]
    for (i = 0; i < 4; i++)
    {
        u32 last, a[4]; int t;
        if (!((left >> i) & 1)) continue;
        left &= ~(1 << i); last = left ? 0 : 3u << 11;
        e->high = high;
        if (k->exf[i] == 2)                                                     // four numbers of 32 bits
        {
            for (c = 0; c < 4; c++) a[c] = gc_v(e, out[i][c]).nr;
            gc_w(e, 0xF800000F | last | (u32)i << 4); gc_w(e, a[0] | a[1] << 8 | a[2] << 16 | a[3] << 24);
            continue;
        }
        t = e_temp(e, 2);
        for (c = 0; c < 2; c++) gc_op2(e, k->exf[i] ? 0x2E : 0x2F, -1, t + c, out[i][c * 2], gc_v(e, out[i][c * 2 + 1]), 0);
        gc_w(e, 0xF800040F | last | (u32)i << 4); gc_w(e, (u32)t | (u32)(t + 1) << 8);   // two halves in each register: only the first two places count
    }
    gc_w(e, 0xBF810000);
    e->high = high;
}
// The program for the corners, which are finished already: only reads them. User registers 0-3: where, 4: added to the depth
static int gc_vertex(u32* p, int nattr)
{
    int n = 0, i;
    p[n++] = 0x34000084;                                                        // v0 *= 16: the index counts 16 bytes
    for (i = 0; i <= nattr; i++) { p[n++] = 0xE0381000 | (u32)(i ? 16 + i * 16 : 0); p[n++] = 0x80000000 | (u32)(4 + i * 4) << 8; }
    p[n++] = 0xBF8C0F70;
    p[n++] = 0x060808F0; p[n++] = 0x060A0AF0; p[n++] = 0x060C0C04;              // the middle of a pixel is 0.5 here
    p[n++] = 0xF80008CF; p[n++] = 0x07060504;
    for (i = 0; i < nattr || !i; i++) { u32 r = nattr ? 8 + (u32)i * 4 : 4; p[n++] = 0xF800020F | (u32)i << 4; p[n++] = r | (r + 1) << 8 | (r + 2) << 16 | (r + 3) << 24; }
    p[n++] = 0xBF810000;
    return n;
}
