// Drawing with AMD graphics of the first GCN generation (Southern Islands: Radeon HD 7850), the counterpart of
// the Intel commands in d3d9_gen9.h. Shaders come from d3d9_eu.h through d3d9_gcn.h.
// Pictures lie in the memory of the card, which the processor cannot reach here: a buffer in the memory of the PC
// and the copy engine of the card carry them. Commands, shaders, constants and corners stay in the memory of the PC.
// Registers and formats: AMD's public documentation, sid.h of Linux; places of the levels checked with addrlib.
#define SI_CARD     0x80000000u         // JG_GpuAlloc: memory of the card, the address is in units of 256 bytes
#define SI_HEAD     8                   // dwords before the commands: sign, number of dwords
#define SI_COUNT    (G9_BATCH - 512)    // counted points: 8 units, 16 bytes each
#define SI_COPY     (G9_BATCH - 16384)  // commands of copies

struct SIFMT { u32 f; u8 conv, data, num, cb, cnum, swap, exf; u16 swz; };      // conv as in G9FMT; cb 0: no target; exf as in EKEY
static const SIFMT si_fmt[] = {
    { F_ARGB, 0, 10, 0, 10, 0, 1, 0, SW(6,5,4,7) }, { F_XRGB, 0, 10, 0, 10, 0, 1, 0, SW(6,5,4,1) }, { F_ABGR, 0, 10, 0, 10, 0, 0, 0, SW(4,5,6,7) }, { F_XBGR, 0, 10, 0, 10, 0, 0, 0, SW(4,5,6,1) },
    { F_565, 0, 16, 0, 16, 0, 2, 0, SW(6,5,4,1) }, { F_1555, 0, 17, 0, 17, 0, 1, 0, SW(6,5,4,7) }, { F_X555, 0, 17, 0, 17, 0, 1, 0, SW(6,5,4,1) }, { F_4444, 0, 19, 0, 19, 0, 1, 0, SW(6,5,4,7) }, { F_X444, 0, 19, 0, 19, 0, 1, 0, SW(6,5,4,1) },
    { F_A8, 0, 1, 0, 1, 0, 3, 0, SW(0,0,0,4) }, { F_L8, 0, 1, 0, 1, 0, 0, 0, SW(4,4,4,1) }, { F_P8, 0, 1, 0, 0, 0, 0, 0, SW(4,4,4,1) }, { F_A8L8, 0, 3, 0, 3, 0, 1, 0, SW(4,4,4,5) }, { F_L16, 0, 2, 0, 2, 0, 0, 1, SW(4,4,4,1) },
    { F_A2BGR10, 0, 9, 0, 9, 0, 0, 0, SW(4,5,6,7) }, { F_A2RGB10, 0, 9, 0, 9, 0, 1, 0, SW(6,5,4,7) }, { F_G16R16, 0, 5, 0, 5, 0, 0, 1, SW(4,5,1,1) }, { F_ABGR16, 0, 12, 0, 12, 0, 0, 1, SW(4,5,6,7) },
    { F_V8U8, 0, 3, 1, 0, 0, 0, 0, SW(4,5,1,1) }, { F_QWVU8, 0, 10, 1, 0, 0, 0, 0, SW(4,5,6,7) }, { F_V16U16, 0, 5, 1, 0, 0, 0, 0, SW(4,5,1,1) }, { F_QWVU16, 0, 12, 1, 0, 0, 0, 0, SW(4,5,6,7) },
    { F_R16F, 0, 2, 7, 2, 7, 0, 0, SW(4,1,1,1) }, { F_G16R16F, 0, 5, 7, 5, 7, 0, 0, SW(4,5,1,1) }, { F_ABGR16F, 0, 12, 7, 12, 7, 0, 0, SW(4,5,6,7) },
    { F_R32F, 0, 4, 7, 4, 7, 0, 2, SW(4,1,1,1) }, { F_G32R32F, 0, 11, 7, 11, 7, 0, 2, SW(4,5,1,1) }, { F_ABGR32F, 0, 14, 7, 14, 7, 0, 2, SW(4,5,6,7) },
    { F_R8G8B8, 1, 10, 0, 0, 0, 0, 0, SW(6,5,4,7) }, { F_332, 1, 10, 0, 0, 0, 0, 0, SW(6,5,4,7) }, { F_A4L4, 1, 10, 0, 0, 0, 0, 0, SW(6,5,4,7) }, { F_L6V5U5, 2, 12, 7, 0, 0, 0, 0, SW(4,5,6,7) }, { F_X8L8V8U8, 2, 12, 7, 0, 0, 0, 0, SW(4,5,6,7) },
};
static const SIFMT* si_format(u32 f)
{
    static const SIFMT dx[3] = { { 0, 0, 35, 0, 0, 0, 0, 0, SW(4,5,6,7) }, { 0, 0, 36, 0, 0, 0, 0, 0, SW(4,5,6,7) }, { 0, 0, 37, 0, 0, 0, 0, 0, SW(4,5,6,7) } }; u32 i;
    if (fmt_dxt(f)) return &dx[f == F_DXT(1) ? 0 : f <= F_DXT(3) ? 1 : 2];
    for (i = 0; i < sizeof(si_fmt) / sizeof(si_fmt[0]); i++) if (si_fmt[i].f == f) return &si_fmt[i];
    return NULL;
}
static int si_pow2(int v) { int n = 1; while (n < v) n *= 2; return n; }
// The levels in rows, one behind the other, as the card expects them. With more than one level every size is a power of
// two; all faces or slices of a level lie together. Compressed pictures (DXT) lie in small tiles of 8 x 8 blocks: the
// texture unit of the card cannot read them in rows (Mesa: "LINEAR_ALIGNED doesn't work with BC formats") and stops
static void si_layout(GPIC* q, int w0, int h0, int levels, int kind, int d0)
{
    int l; u32 at = 0;
    if (q->depth)
    {   // small tiles of 8 x 8 points: the depth as float, behind it the stencil
        q->pitch = AL(w0, 8); q->qpitch = AL(h0, 8); while (q->pitch * q->qpitch & 255) q->pitch += 8;
        q->ssize = (u32)q->pitch * (u32)q->qpitch * 4; q->size = q->ssize / 4 * 5;
        return;
    }
    for (l = 0; l < levels; l++)
    {
        int w = w0, h = h0, d = d0, n = kind == 1 ? 6 : 1, p, al = 64 / q->bpe > 8 ? 64 / q->bpe : 8, unit = 256 / q->bpe > 64 ? 256 / q->bpe : 64;
        if (levels > 1) { w = si_pow2(w) >> l; h = si_pow2(h >> l ? h >> l : 1); d = si_pow2(d >> l ? d >> l : 1); if (n > 1) n = 8; } else w = AL(w, 256 / q->bpe);
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        if (d < 1) d = 1;
        w = (w + q->bw - 1) / q->bw; h = (h + q->bh - 1) / q->bh;
        if (kind == 2) n = d;
        if (q->tile) { p = AL(w, 8); h = AL(h, 8); }
        else for (p = AL(w, al); p * h % unit; p += al) {}
        q->off[l] = at; q->rowp[l] = p * q->bpe; q->slice[l] = (u32)(p * h * q->bpe);
        at += q->slice[l] * (u32)n;
    }
    q->pitch = q->rowp[0]; q->size = at;
}
static GPIC* si_pic(GPIC* q, PICTURE* p)            // q is new; NULL: not possible
{
    const IMG* m = &p->img[0][0]; const SIFMT* f; void* s;
    if (p->fmt == F_D24S8) { q->depth = 1; q->bpe = 4; }
    else
    {
        if (!(f = si_format(p->fmt))) return NULL;
        q->si = f; q->conv = f->conv; q->hwRT = f->cb;
        q->bpe = f->conv == 1 ? 4 : f->conv == 2 ? 8 : fmt_dxt(p->fmt) ? fmt_block(p->fmt) : fmt_bytes(p->fmt);
        q->tile = 0;
        if (fmt_dxt(p->fmt)) { q->bw = q->bh = 4; q->tile = 1; }
    }
    if (m->w > 8192 || m->h > 8192 || m->d > 2048) return NULL;
    si_layout(q, m->w, m->h, p->levels, p->kind, m->d);
    if (q->size > g9.stageSize)
    {
        u32 va, n = (q->size + 0xFFFFF) & ~0xFFFFFu;
        if (!(s = JG_GpuAlloc(n, &va))) return NULL;
        if (g9.stage) JG_GpuFree(g9.stage);
        g9.stage = (u8*)s; g9.stageVa = va; g9.stageSize = n;
    }
    return (q->mem = (u8*)JG_GpuAlloc(q->size | SI_CARD, &q->va)) ? q : NULL;
}

#define SP(op, n) B(0xC0000000 | (u32)((n) - 1) << 16 | (u32)(op) << 8)         // n values follow
static void si_reg(u32 reg, u32 v)                  // only what is not set yet
{
    u32 i = reg >= 0x28000 ? (reg - 0x28000) >> 2 : 1024 + ((reg - 0xB000) >> 2);
    if ((g9.have[i >> 5] >> (i & 31)) & 1 && g9.regs[i] == v) return;
    g9.have[i >> 5] |= 1u << (i & 31); g9.regs[i] = v;
    SP(reg >= 0x28000 ? 0x69 : 0x76, 2); B(i & 1023); B(v);
}
static void si_config(u32 reg, u32 v) { SP(0x68, 2); B((reg - 0x8000) >> 2); B(v); }
static void si_sync(void)                           // everything drawn is in the memory, nothing old is in the caches
{
    SP(0x46, 1); B(0x2E); SP(0x46, 1); B(0x2C); SP(0x46, 1); B(0x10 | 4u << 8);
    SP(0x42, 1); B(0);
    SP(0x43, 4); B(0x2EC07FC0); B(0xFFFFFFFF); B(0); B(10);
}
static u32 si_padded(void)                          // ends the commands that begin at g9.b, returns where they are
{
    while (g9.n & 7) B(0x80000000);
    g9.b[0] = 0x4942474A; g9.b[1] = g9.n - SI_HEAD; _mm_mfence();
    return g9.va + (u32)((u8*)g9.b - g9.mem);
}
static int si_copy(GPIC* q, int back)               // between the buffer and the memory of the card. 0: done
{
    u32 at, n, keep = g9.n, *b = g9.b; int r;
    if (g9.dead) return 1;
    g9.n = SI_HEAD; g9.b = (u32*)(g9.mem + SI_COPY);        // other commands may be half written
    for (at = 0; at < q->size; at += n)
    {
        u32 lo = q->va << 8, hi = q->va >> 24, c = g9.stageVa + at;
        n = q->size - at; if (n > 0x100000) n = 0x100000;
        lo += at; if (lo < at) hi++;
        SP(0x41, 5); B(back ? lo : c); B(1u << 31 | (back ? hi : 0)); B(back ? c : lo); B(back ? 0 : hi); B(n);     // bit 31: wait for the copy
    }
    r = JG_GpuRun(si_padded(), 2000);
    g9.n = keep; g9.b = b; g9.runs++;
    if (r) g9.dead = 1;
    return r;
}
static u32 si_tiled(const GPIC* q, int x, int y) { x &= 0xFFFF; return ((u32)(y >> 3) * (u32)(q->pitch >> 3) + (u32)(x >> 3)) * 64 + ((x & 1) | (y & 1) << 1 | (x & 2) << 1 | (y & 2) << 2 | (x & 4) << 2 | (y & 4) << 3); }
static void si_blocks(const GPIC* q, u8* slice, int l, int y, u8* line, u32 n, int back)     // n bytes of row y of a level in small tiles
{
    u32 size = (u32)q->bpe, x, row = ((y & 1) << 1 | (y & 2) << 2 | (y & 4) << 3) * size;
    slice += (u32)(y >> 3) * (u32)q->rowp[l] * 8;
    for (x = 0; x * size < n; x++)
    {
        u8 *t = slice + (x >> 3) * 64 * size + row + ((x & 1) | (x & 2) << 1 | (x & 4) << 2) * size, *s = line + x * size;
        if (back) memcpy(s, t, size); else memcpy(t, s, size);
    }
}
static void si_depth(GPIC* q, const IMG* m, int back)
{
    float* z = (float*)g9.stage; u8* st = g9.stage + q->ssize; int x, y;
    for (y = 0; y < m->h; y++)
    {
        u32* s = (u32*)(m->bits + (u32)y * m->pitch);
        if (back) for (x = 0; x < m->w; x++) { u32 i = si_tiled(q, x, y); float f = z[i]; f = f > 0 ? f < 1 ? f : 1 : 0; s[x] = (u32)((double)f * 16777215.0 + 0.5) << 8 | st[i]; }
        else for (x = 0; x < m->w; x++) { u32 i = si_tiled(q, x, y); z[i] = (float)((double)(s[x] >> 8) * (1.0 / 16777215.0)); st[i] = (u8)s[x]; }
    }
}

static void si_begin(void)
{
    // state that does not change
    static const u32 set[][2] = {
        { 0x28000, 0x60 }, { 0x28008, 0 }, { 0x2800C, 0 }, { 0x28010, 0 }, { 0x28014, 0 }, { 0x28200, 0 }, { 0x2820C, 0xFFFF }, { 0x28230, 0xAAAAAAAA }, { 0x28234, 0 },
        { 0x282D0, 0 }, { 0x282D4, 0x3F800000 }, { 0x28350, 0x2A00126A }, { 0x28400, 0xFFFFFFFF }, { 0x28404, 0 }, { 0x28408, 0 },
        { 0x286D4, 0x86B }, { 0x286E0, 0 }, { 0x286E8, 0 }, { 0x2870C, 4 }, { 0x28710, 0 }, { 0x28804, 0x130000 }, { 0x28808, 0xCC0010 },
        { 0x28810, 0x1090000 }, { 0x28818, 0x300 },         // no clipping; x, y, z are finished, the fourth value is 1/w
        { 0x2881C, 0 }, { 0x28820, 0 }, { 0x28828, 0x3F800000 },
        { 0x2843C, 0x3F800000 }, { 0x28440, 0 }, { 0x28444, 0x3F800000 }, { 0x28448, 0 }, { 0x2844C, 0x3F800000 }, { 0x28450, 0 },
        { 0x28A00, 0x80008 }, { 0x28A04, 0xFFFF0000 }, { 0x28A08, 8 }, { 0x28A0C, 0x40FF0000 }, { 0x28A18, 0x42800000 }, { 0x28A1C, 0 },
        { 0x28A40, 0 }, { 0x28A48, 2 }, { 0x28A4C, 0x760201BC }, { 0x28A54, 0x80 }, { 0x28A58, 0x40 }, { 0x28A5C, 2 }, { 0x28A6C, 2 },
        { 0x28A84, 0 }, { 0x28A8C, 0 }, { 0x28A94, 0 }, { 0x28AA0, 1 }, { 0x28AA8, 0x7F }, { 0x28AB4, 0 }, { 0x28AB8, 0 }, { 0x28ABC, 0 }, { 0x28AC0, 0 }, { 0x28AC4, 0 }, { 0x28AC8, 0 },
        { 0x28B54, 0 }, { 0x28B70, 0x18700 }, { 0x28B78, 0xE8 }, { 0x28B7C, 0 }, { 0x28B84, 0 }, { 0x28B8C, 0 }, { 0x28B98, 0 },
        { 0x28BD4, 0 }, { 0x28BD8, 0 }, { 0x28BDC, 0 }, { 0x28BE0, 0 }, { 0x28BE4, 0x2D }, { 0x28BE8, 0x3F800000 }, { 0x28BEC, 0x3F800000 }, { 0x28BF0, 0x3F800000 }, { 0x28BF4, 0x3F800000 },
        { 0x28BF8, 0 }, { 0x28C08, 0 }, { 0x28C18, 0 }, { 0x28C28, 0 }, { 0x28C38, 0xFFFFFFFF }, { 0x28C3C, 0xFFFFFFFF }, { 0x28C58, 0xE }, { 0x28C5C, 0x10 },
        { 0x28D24, 0 }, { 0x28D60, 0 }, { 0x28D9C, 0 }, { 0x28DD8, 0 }, { 0x28E14, 0 } };
    u32 i, o; u64* c = (u64*)(g9.mem + SI_COUNT);
    g9.n = SI_HEAD; g9.dyn = 0; g9.nidx = 0; g9.flushRT = 0; g9.nstep = 0; g9.nborder = 0; g9.bound = 0;
    memset(g9.have, 0, sizeof(g9.have));
    memset(c, 0, 256);
    SP(0x28, 2); B(0x80000000); B(0x80000000);
    si_sync();
    for (i = 0; i < sizeof(set) / sizeof(set[0]); i++) si_reg(set[i][0], set[i][1]);
    g9.border = (float*)g9_dyn(4096, 256, &o);
    si_reg(0x28080, (g9.va + G9_BATCH + o) >> 8);           // colours outside of a picture
    si_config(0x8958, 4); SP(0x2F, 1); B(1); SP(0x2A, 1); B(1);     // triangles, once, numbers of corners with 32 bits
    if (g9.count) { SP(0x46, 3); B(0x15 | 1u << 8); B(g9.va + SI_COUNT); B(0); }
}
static void si_hangLine(const char* what, const u32* v, int n)
{
    char b[160]; int i, k = 0;
    while (*what && k < 60) b[k++] = *what++;
    while (n--) { b[k++] = ' '; for (i = 28; i >= 0; i -= 4) b[k++] = "0123456789ABCDEF"[(*v >> i) & 15]; v++; }
    b[k++] = '\n'; b[k] = 0;
    OutputDebugStringA(b);
}
// the last draws that were started: where their shader lies (the kernel writes the addresses at which shaders wait) and
// what they read. Of a texture: place, format, size, kind and levels, pitch
static void si_hangDraws(int step)
{
    int n, i; u32 v[3];
    for (n = step; n > 0 && n > step - 10; n--)
    {
        const EPROG* e = g9.step[n - 1]; const u32* d = (const u32*)(g9.mem + G9_BATCH + g9.stepTex[n - 1]);
        v[0] = (u32)n; v[1] = g9.va + G9_BATCH + G9_DYN + G9_SURF + e->va8; v[2] = (u32)e->c8.size;
        si_hangLine("d3d9:   draw, code, size", v, 3);
        for (i = 0; i < 16; i++) if ((e->k.have >> i) & 1) si_hangLine("d3d9:     texture", d + i * 12, 5);
    }
}
static void si_hang(int step)
{
    char f[] = "C:/WinApps/SysWOW64/d3d9.dll", out[] = "C:/WinApps/gpu_hang.bin"; void* h; u32 head[8] = { 0x5341474A, 1 }, w; EPROG* e = step && step <= g9.nstep ? g9.step[step - 1] : NULL;
    log_hex("d3d9: the graphics card stopped. Draws in the batch", (u32)g9.nstep); log_hex("d3d9:   draws that were started", (u32)step);
    if (e) { log_hex("d3d9:   shader version", e->k.tokens ? e->k.tokens[0] : 0); log_hex("d3d9:   textures", e->k.have); log_hex("d3d9:   size of the code", (u32)e->c8.size); }
    if (step <= g9.nstep) si_hangDraws(step);
    while (f[0] < 'Z' && GetFileAttributesA(f) == 0xFFFFFFFFu) f[0]++;
    if (f[0] == 'Z') return;
    out[0] = f[0];
    if ((h = CreateFileA(out, 0x40000000u, 0, NULL, 2, 0x80, NULL)) == (void*)-1 || !h) return;
    head[2] = g9.va; head[3] = g9.n; head[4] = g9.dyn; head[5] = (u32)step; head[6] = e ? (u32)e->c8.size : 0; head[7] = e ? e->va8 : 0;
    WriteFile(h, head, sizeof(head), &w, NULL); WriteFile(h, g9.b, g9.n * 4, &w, NULL); WriteFile(h, g9.mem + G9_BATCH, g9.dyn, &w, NULL);
    if (e) { WriteFile(h, g9.mem + G9_BATCH + G9_DYN + G9_SURF + e->va8, (u32)e->c8.size, &w, NULL); WriteFile(h, &e->k, sizeof(EKEY), &w, NULL); }
    CloseHandle(h);
    OutputDebugStringA("d3d9:   details are in WinApps/gpu_hang.bin\n");
}
static int si_run(void)                     // 0: finished
{
    int r, i; const u64* c = (const u64*)(g9.mem + SI_COUNT);
    if (g9.count) { SP(0x46, 3); B(0x15 | 1u << 8); B(g9.va + SI_COUNT + 8); B(0); }
    r = JG_GpuRun(si_padded(), 2000);
    g9.runs++;
    if (r) { g9.dead = 1; if ((r & 15) == 2) si_hang(r >> 4); return r; }
    if (g9.count) for (i = 0; i < 8; i++)
    {
        int n = 0;                          // the numbers may come a little after the end; the highest bit says that one is there
        while (!(((volatile const u32*)&c[i * 2 + 1])[1] >> 31) && n++ < 100000) _mm_pause();
        g.visible += (u32)c[i * 2 + 1] - (u32)c[i * 2];
    }
    return 0;
}

static u32 si_wrap(u32 a) { static const u8 t[6] = { 0, 0, 1, 2, 6, 3 }; return a < 6 ? t[a] : 0; }
static void si_texture(u32* d, const SAMPLER* s)
{
    const PICTURE* p = s->pic; const GPIC* q = (const GPIC*)p->gp; const SIFMT* f = q->si; const IMG* m = &p->img[0][0];
    int num = s->srgb && (f->data == 10 || f->data >= 35) && !f->num ? 9 : f->num, last = s->last > s->top ? s->last : s->top, n, k; float bias = s->bias;
    u32 cube = p->kind == 1, aniso = 0, lin = s->mag >= 2 || s->min >= 2, type = 0, ptr = 0, x, y, z;
    d[0] = q->va; d[1] = (u32)f->data << 20 | (u32)num << 26;
    d[2] = (u32)(m->w - 1) | (u32)(m->h - 1) << 14 | 4u << 28;
    d[3] = ((f->swz >> 9) & 7u) | ((f->swz >> 6) & 7u) << 3 | ((f->swz >> 3) & 7u) << 6 | (f->swz & 7u) << 9 | (u32)s->top << 12 | (u32)last << 16 | (q->tile ? 13u : 8u) << 20 | (p->levels > 1 ? 1u << 25 : 0) | (cube ? 11u : p->kind == 2 ? 10u : 9u) << 28;
    d[4] = (p->kind == 2 ? (u32)(m->d - 1) : 0) | (u32)(q->pitch / q->bpe * q->bw - 1) << 13;
    d[5] = cube ? 5u << 13 : 0; d[6] = d[7] = 0;
    // how it is read
    if (s->min >= 3 && s->aniso > 1) for (n = s->aniso; n > 1 && aniso < 4; n >>= 1) aniso++;
    x = si_wrap(s->addr[0]); y = si_wrap(s->addr[1]); z = si_wrap(s->addr[2]);
    if (cube) x = y = z = 2;
    else if (x == 6 || y == 6 || z == 6)
    {
        u32 b = s->border; float v[4];
        if (b == 0xFF000000) type = 1; else if (b == 0xFFFFFFFF) type = 2;
        else if (b)
        {
            for (k = 0; k < 4; k++) v[k] = (float)((b >> (k == 3 ? 24 : 16 - 8 * k)) & 255) / 255.0f;
            for (ptr = 0; ptr < g9.nborder && memcmp(g9.border + ptr * 4, v, 16); ptr++) {}
            if (ptr == g9.nborder && ptr < 256) memcpy(g9.border + 4 * g9.nborder++, v, 16);
            if (ptr < 256) type = 3; else ptr = 0;
        }
    }
    if (bias > 15) bias = 15;
    if (bias < -15) bias = -15;
    d[8] = x | y << 3 | z << 6 | aniso << 9 | (aniso >> 1) << 16 | aniso << 21 | (lin ? 0 : 1u << 27);
    d[9] = 0xF00u << 12 | (aniso ? aniso + 6 : 0) << 24;
    d[10] = ((u32)(int)(bias * 256.0f) & 0x3FFF) | ((s->mag >= 2 ? 1u : 0) | (aniso ? 2u : 0)) << 20 | ((s->min >= 2 ? 1u : 0) | (aniso ? 2u : 0)) << 22 | (u32)(s->mip >= 2 ? 2 : s->mip) << 26 | 1u << 29 | 1u << 30;
    d[11] = ptr | type << 30;
}
static u32 si_factor(int f, int noAlpha, int alpha)
{
    static const u8 t[16] = { 1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 4, 5, 13, 14 };
    if (noAlpha && f == 7) return 1;
    if (noAlpha && f == 8) return 0;
    if (f == 11) return alpha ? 1 : noAlpha ? 0 : 10;
    return t[f & 15];
}
static u32 si_vertex(int nattr)                     // the program for corners with so many attributes
{
    if (!g9.vs[nattr])
    {
        u8* code = g9.mem + G9_BATCH + G9_DYN + G9_SURF; u32 at = (g9.code + 255) & ~255u; int n = gc_vertex((u32*)(code + at), nattr);
        memset(code + at + n * 4, 0, 256); g9.code = at + (u32)n * 4 + 256;
        g9.vs[nattr] = at + 1;
    }
    return g9.vs[nattr] - 1;
}
static void si_draw(CMD* c, EPROG* e, const TRI* tri, int ntri)
{
    static const u8 sop[9] = { 0, 0, 1, 3, 5, 6, 7, 8, 9 }, bop[6] = { 0, 0, 1, 4, 2, 3 };
    int i, k, clear = c->clear != 0, zuse = clear ? (c->clear & 6) && c->z : (c->zfunc || c->stencil), nsamp = 0, nattr = clear ? 0 : c->nattr; u32 o, *d, cva = g9.va + G9_BATCH + G9_DYN + G9_SURF, bind = 0, mask = 0, want = 0, exf = 0;
    GPIC* z = zuse ? (GPIC*)c->zpic->gp : NULL; const ECODE* k0 = &e->c8;
    for (i = 0; i < 16; i++) if ((e->k.have >> i) & 1) { nsamp = i + 1; if (((GPIC*)c->samp[i].pic->gp)->rendered) g9.flushRT = 1; }
    for (i = 0; i < 4; i++) if (c->rt[i].bits && (clear ? !i && (c->clear & 1) : (e->k.rts >> i) & 1)) { const GPIC* q = (const GPIC*)c->rt[i].pic->gp; bind = bind * 31 + q->va + (q->off[c->rt[i].level] >> 8) + (u32)c->rt[i].face * (q->slice[c->rt[i].level] >> 8) + 1; }
    bind = bind * 31 + (z ? z->va : 0);
    if (g9.bound && bind != g9.bound - 1) g9.flushRT = 1;
    g9.bound = bind + 1;
    if (g9.flushRT)
    {
        GPIC* p;
        si_sync();
        for (p = g9.pics; p; p = p->next) p->rendered = 0;
        g9.flushRT = 0;
    }
    si_config(0x8504, (u32)g9.nstep + 1);           // to find the draw that stops the card
    if (g9.nstep < G9_STEPS) g9.step[g9.nstep++] = e;
    // area
    o = (u32)c->x0 | (u32)c->y0 << 16; k = c->x1 | c->y1 << 16;
    si_reg(0x28030, o); si_reg(0x28034, (u32)k); si_reg(0x28204, o | 1u << 31); si_reg(0x28208, (u32)k); si_reg(0x28240, o | 1u << 31); si_reg(0x28244, (u32)k); si_reg(0x28250, o | 1u << 31); si_reg(0x28254, (u32)k);
    // targets and blending
    for (i = 0; i < 4; i++)
    {
        const TARGET* t = &c->rt[i]; int wm = clear ? 15 : c->wmask[i]; u32 r = 0x28C60 + (u32)i * 0x3C, bl = 0;
        if (!t->bits || (clear ? i || !(c->clear & 1) : !((e->k.rts >> i) & 1))) { si_reg(r + 16, 0); if (!i || ((e->k.rts >> i) & 1)) { want |= 15u << (i * 4); exf |= 4u << (i * 4); } continue; }
        {
            GPIC* q = (GPIC*)t->pic->gp; const SIFMT* f = q->si; int un = f->cnum == 0, srgb = !clear && c->srgb && f->cb == 10 && un; u32 l = (u32)t->level, va = q->va + ((q->off[l] + q->slice[l] * (u32)t->face) >> 8), size = q->slice[l] / (u32)q->bpe;
            si_reg(r, va); si_reg(r + 4, (u32)(q->rowp[l] / q->bpe) / 8 - 1); si_reg(r + 8, size / 64 - 1); si_reg(r + 12, 0);
            si_reg(r + 16, (u32)f->cb << 2 | (srgb ? 6u : f->cnum) << 8 | (u32)f->swap << 11 | (un ? 1u << 15 : 1u << 18) | 1u << 17); si_reg(r + 20, 0x108);
            si_reg(r + 28, va); si_reg(r + 32, 0); si_reg(r + 36, va); si_reg(r + 40, size / 64 - 1);
            want |= 15u << (i * 4); exf |= (f->exf == 2 ? 9u : f->exf == 1 ? 5u : 4u) << (i * 4);
            // bits of the mask: red, green, blue, alpha, as in Direct3D
            mask |= (u32)wm << (i * 4);
            if (!clear && c->blend)
            {
                int x8 = t->fmt == F_XRGB || t->fmt == F_XBGR || t->fmt == F_565 || t->fmt == F_X555 || t->fmt == F_X444;
                int op = c->bop >= 1 && c->bop <= 5 ? c->bop : 1, aop = c->abop >= 1 && c->abop <= 5 ? c->abop : 1;
                u32 s = op > 3 ? 1 : si_factor(c->src, x8, 0), n = op > 3 ? 1 : si_factor(c->dst, x8, 0), as = aop > 3 ? 1 : si_factor(c->asrc, x8, 1), an = aop > 3 ? 1 : si_factor(c->adst, x8, 1);
                bl = 1u << 30 | 1u << 29 | s | (u32)bop[op] << 5 | n << 8 | as << 16 | (u32)bop[aop] << 21 | an << 24;
            }
            t->pic->gpuNew = 1; t->pic->cpuNew = 0; q->rendered = 1;
        }
        si_reg(0x28780 + (u32)i * 4, bl);
    }
    si_reg(0x28238, mask); si_reg(0x2823C, want); si_reg(0x28714, exf);
    for (i = 0; i < 4; i++) si_reg(0x28414 + (u32)i * 4, fbits(clear ? 0 : c->factor[i]));
    // depth and stencil
    {
        u32 dc = 0, sc = 0, r0 = 0, r1 = 0;
        if (clear) { if (z) { if (c->clear & 2) dc |= 2 | 4 | 7u << 4; if (c->clear & 4) { dc |= 1 | 7u << 8; sc = 0x333; r0 = (c->clearZS & 255) | 0xFFu << 8 | 0xFFu << 16 | 1u << 24; } } }
        else if (z)
        {
            const STENCIL *a = &c->st[0], *b = &c->st[1];
            if (c->zfunc) dc |= 2u | (c->zwrite ? 4u : 0) | (u32)((c->zfunc - 1) & 7) << 4;
            if (c->stencil)
            {
                if (!c->twoSided) b = a;
                dc |= 1u | (c->twoSided ? 1u << 7 : 0) | (u32)((a->func - 1) & 7) << 8 | (u32)((b->func - 1) & 7) << 20;
                sc = (u32)sop[a->fail <= 8 ? a->fail : 0] | (u32)sop[a->pass <= 8 ? a->pass : 0] << 4 | (u32)sop[a->zfail <= 8 ? a->zfail : 0] << 8 | (u32)sop[b->fail <= 8 ? b->fail : 0] << 12 | (u32)sop[b->pass <= 8 ? b->pass : 0] << 16 | (u32)sop[b->zfail <= 8 ? b->zfail : 0] << 20;
                r0 = r1 = c->sref | (u32)c->smask << 8 | (u32)c->swmask << 16 | 1u << 24;
            }
        }
        si_reg(0x28800, dc); si_reg(0x2842C, sc); si_reg(0x28430, r0); si_reg(0x28434, r1 ? r1 : r0);
        if (z)
        {
            u32 s = z->va + (z->ssize >> 8);
            si_reg(0x2803C, 1); si_reg(0x28040, 0x80400003); si_reg(0x28044, 0x20400001); si_reg(0x28048, z->va); si_reg(0x2804C, s); si_reg(0x28050, z->va); si_reg(0x28054, s);
            si_reg(0x28058, (u32)(z->pitch / 8 - 1) | (u32)(z->qpitch / 8 - 1) << 11); si_reg(0x2805C, z->ssize / 256 - 1);
            if (clear || c->zwrite || c->stencil) { c->zpic->gpuNew = 1; c->zpic->cpuNew = 0; }
        }
        else { si_reg(0x28040, 0); si_reg(0x28044, 0); }
    }
    si_reg(0x28004, clear || c->quiet || !g9.count ? 1 : 2);
    si_reg(0x2880C, 0x10 | (k0->kill ? 1u << 6 : 0));
    // corners: clockwise is the front, the first one has the values that do not change
    i = !clear && c->slope != 0;
    si_reg(0x28814, 0x244 | (i ? 3u << 11 : 0)); si_reg(0x28B80, i ? fbits(c->slope * 16) : 0); si_reg(0x28B88, i ? fbits(c->slope * 16) : 0);
    si_reg(0x286C4, (u32)(nattr ? nattr - 1 : 0) << 1); si_reg(0x286D8, (u32)nattr);
    for (i = 0; i < nattr; i++) si_reg(0x28644 + (u32)i * 4, (u32)i | ((c->flat >> i) & 1 ? 1u << 10 : 0));
    o = 2u | (k0->needZ ? 1u << 10 : 0) | (k0->needW ? 1u << 11 : 0);
    si_reg(0x286CC, o); si_reg(0x286D0, o);
    // programs
    o = cva + si_vertex(nattr); k = 8 + nattr * 4;
    si_reg(0xB120, o >> 8); si_reg(0xB124, 0); si_reg(0xB128, 0x2C0000 | 1u << 6 | (u32)(k - 1) / 4); si_reg(0xB12C, 5u << 1);
    o = cva + e->va8; i = GC_KBASE + (k0->nk < GC_KMAX ? k0->nk : GC_KMAX) * 4 + 2;
    si_reg(0xB020, o >> 8); si_reg(0xB024, 0); si_reg(0xB028, 0x2C0000 | (u32)(i - 1) / 8 << 6 | (u32)(k0->regs - 1) / 4); si_reg(0xB02C, 4u << 1);
    if (nsamp)
    {
        d = g9_dyn((u32)nsamp * 48, 64, &o); memset(d, 0, (u32)nsamp * 48);
        for (i = 0; i < nsamp; i++) if ((e->k.have >> i) & 1) si_texture(d + i * 12, &c->samp[i]);
        si_reg(0xB030, g9.va + G9_BATCH + o); si_reg(0xB034, 0);
        if (g9.nstep) g9.stepTex[g9.nstep - 1] = o;
    }
    if (k0->nk)
    {
        float* f = (float*)g9_dyn((u32)k0->nk * 16, 64, &o);
        g9_constants(f, c, k0);
        si_reg(0xB038, g9.va + G9_BATCH + o); si_reg(0xB03C, 0);
    }
    if (clear)
    {
        static const u8 at[6][2] = { { 0, 1 }, { 2, 1 }, { 2, 3 }, { 0, 1 }, { 2, 3 }, { 0, 3 } };
        float zv = (float)(c->clearZS >> 8) / 16777215.0f, xy[4];
        xy[0] = (float)c->x0 - 0.5f; xy[1] = (float)c->y0 - 0.5f; xy[2] = (float)c->x1 - 0.5f; xy[3] = (float)c->y1 - 0.5f;
        d = g9_dyn(96, 64, &o);
        for (i = 0; i < 6; i++) { d[i * 4] = fbits(xy[at[i][0]]); d[i * 4 + 1] = fbits(xy[at[i][1]]); d[i * 4 + 2] = fbits(zv); d[i * 4 + 3] = fbits(1.0f); }
        si_reg(0xB130, g9.va + G9_BATCH + o); si_reg(0xB134, 0); si_reg(0xB138, 96); si_reg(0xB13C, 0x24FAC); si_reg(0xB140, 0);
        SP(0x2D, 2); B(6); B(2);
        return;
    }
    si_reg(0xB130, g9.vtxVa); si_reg(0xB134, 0); si_reg(0xB138, VTX_BYTES); si_reg(0xB13C, 0x24FAC); si_reg(0xB140, fbits(c->bias));
    o = g9.nidx;
    for (i = 0; i < ntri; i++) for (k = 0; k < 3; k++) g9.idx[g9.nidx++] = (u32)((const u8*)tri[i].v[k] - g.vtx) >> 4;
    SP(0x27, 5); B(MAX_TRIS * 3 - o); B(g9.idxVa + o * 4); B(0); B((u32)ntri * 3); B(0);
}
