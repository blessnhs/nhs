// Drawing with Intel graphics of the 9th generation (UHD 620 and relatives). The list that d3d9.c collects (g.cmd,
// g.tri, vertices already in screen coordinates) becomes one batch of commands; the kernel only runs it.
// Every picture has a second copy in memory that the graphics unit can reach. cpuNew / gpuNew tell which one is valid.
// Tables and numbers: Intel's public documentation and the files genxml/isl of Mesa.
// Whatever is not possible here is drawn by the processor, so a missing feature never changes the picture.
// With AMD graphics (g9.amd) the list, the pictures and the programs are the same, d3d9_si.h makes the commands.
API u32   STD GetFileAttributesA(const char*);
API void* STD CreateFileA(const char*, u32, u32, void*, u32, u32, void*);
API int   STD WriteFile(void*, const void*, u32, u32*, void*);
API int   STD CloseHandle(void*);
API int   STD JG_GpuOpen(u32 version);                  // 1: usable. version 1: Intel, 2: AMD
API void* STD JG_GpuAlloc(u32 bytes, u32* address);     // memory with its address for the graphics unit
API void  STD JG_GpuFree(void* p);
API int   STD JG_GpuRun(u32 batch, u32 milliseconds);   // 0: finished, 2: it stopped and was reset

typedef struct SIFMT SIFMT;
typedef struct GPIC {
    struct GPIC *next, *prev;
    PICTURE* pic;
    u8   *mem, *smem;               // smem: stencil
    u32  va, sva, size, ssize;
    u16  hw, hwSrgb, hwRT, swz;     // surface formats; components
    u8   conv, tile, depth, rendered;
    int  bpe, bw, bh, pitch, qpitch, spitch;      // bytes and pixels of an element
    int  lx[MAX_LEVELS], ly[MAX_LEVELS];          // position of a level, in elements
    const SIFMT* si;                              // AMD: the format
    u32  off[MAX_LEVELS], slice[MAX_LEVELS]; int rowp[MAX_LEVELS];      // AMD: a level, bytes of a slice and of a row
} GPIC;
typedef struct { EKEY k; u32 hash, va8, va16; ECODE c8, c16; int state; } EPROG;     // state 1: usable, 2: not possible
#define G9_STEPS 4096               // draws of a batch that are followed, to find the one that stops the graphics unit

#define G9_BATCH (2u << 20)
#define G9_DYN   (4u << 20)
#define G9_SURF  (2u << 20)
#define G9_CODE  (4u << 20)
#define G9_MOCS  4u                 // entry 2 of the table: all caches
static struct {
    int  on, ready, dead;
    u8   *mem; u32 va;              // batch, dynamic state, surface state, code
    u32  *b; u32 n, dyn, bt, surf, code;
    u8   *vtx; u32 vtxVa;
    u32  *idx; u32 idxVa, nidx;
    GPIC* pics;
    EPROG* prog; int nprog; short hash[1024];
    u32  serial;
    const GPIC* z; int zset, flushRT;
    int  count;                     // pixels are counted for queries
    u32  runs, cpuParts;
    EPROG* step[G9_STEPS]; int nstep; u32 stepTex[G9_STEPS];      // AMD: where the textures of a draw are described
    // only AMD: buffer for copies, corner programs, registers that are set, colours of borders
    int  amd; u8* stage; u32 stageVa, stageSize, vs[MAX_ATTR + 1], have[64], regs[2048], bound, nborder; float* border;
} g9;

static void gpu_cpu(TRI* t, int n);         // d3d9_draw.h: the processor draws n triangles
static void g9_flushmem(const void* p, u32 n) { const u8 *a = (const u8*)((u32)p & ~63u), *e = (const u8*)p + n; for (; a < e; a += 64) _mm_clflush(a); _mm_mfence(); }

static int si_copy(GPIC* q, int back);
static void si_depth(GPIC* q, const IMG* m, int back);
static void si_blocks(const GPIC* q, u8* slice, int l, int y, u8* line, u32 n, int back);
static GPIC* si_pic(GPIC* q, PICTURE* p);

// ---- pictures
typedef struct { u8 f; u8 conv; u16 hw, srgb, rt, swz; } G9FMT;
#define SW(r, g, b, a) ((r) << 9 | (g) << 6 | (b) << 3 | (a))      // 0, 1, 4 red, 5 green, 6 blue, 7 alpha
static const G9FMT g9_fmt[] = {
    { F_ARGB, 0, 192, 193, 192, SW(4,5,6,7) }, { F_XRGB, 0, 233, 234, 192, SW(4,5,6,1) }, { F_ABGR, 0, 199, 200, 199, SW(4,5,6,7) }, { F_XBGR, 0, 199, 200, 199, SW(4,5,6,1) },
    { F_565, 0, 256, 0, 256, SW(4,5,6,1) }, { F_1555, 0, 258, 0, 258, SW(4,5,6,7) }, { F_X555, 0, 258, 0, 258, SW(4,5,6,1) }, { F_4444, 0, 260, 0, 260, SW(4,5,6,7) }, { F_X444, 0, 260, 0, 260, SW(4,5,6,1) },
    { F_A8, 0, 324, 0, 324, SW(0,0,0,7) }, { F_L8, 0, 320, 0, 320, SW(4,4,4,1) }, { F_P8, 0, 320, 0, 0, SW(4,4,4,1) }, { F_A8L8, 0, 262, 0, 0, SW(4,4,4,5) }, { F_L16, 0, 266, 0, 266, SW(4,4,4,1) },
    { F_A2BGR10, 0, 194, 0, 194, SW(4,5,6,7) }, { F_A2RGB10, 0, 209, 0, 209, SW(4,5,6,7) }, { F_G16R16, 0, 204, 0, 204, SW(4,5,1,1) }, { F_ABGR16, 0, 128, 0, 128, SW(4,5,6,7) },
    { F_V8U8, 0, 263, 0, 0, SW(4,5,1,1) }, { F_QWVU8, 0, 201, 0, 0, SW(4,5,6,7) }, { F_V16U16, 0, 205, 0, 0, SW(4,5,1,1) }, { F_QWVU16, 0, 129, 0, 0, SW(4,5,6,7) },
    { F_R16F, 0, 270, 0, 270, SW(4,1,1,1) }, { F_G16R16F, 0, 208, 0, 208, SW(4,5,1,1) }, { F_ABGR16F, 0, 132, 0, 132, SW(4,5,6,7) },
    { F_R32F, 0, 216, 0, 216, SW(4,1,1,1) }, { F_G32R32F, 0, 133, 0, 133, SW(4,5,1,1) }, { F_ABGR32F, 0, 0, 0, 0, SW(4,5,6,7) },
    { F_R8G8B8, 1, 192, 193, 0, SW(4,5,6,7) }, { F_332, 1, 192, 0, 0, SW(4,5,6,7) }, { F_A4L4, 1, 192, 0, 0, SW(4,5,6,7) }, { F_L6V5U5, 2, 132, 0, 0, SW(4,5,6,7) }, { F_X8L8V8U8, 2, 132, 0, 0, SW(4,5,6,7) },
};
static const G9FMT* g9_format(u32 f)
{
    static G9FMT dx = { 0, 0, 0, 0, 0, SW(4,5,6,7) }; u32 i;
    if (fmt_dxt(f)) { i = f == F_DXT(1) ? 0 : f <= F_DXT(3) ? 1 : 2; dx.hw = (u16)(390 + i); dx.srgb = (u16)(395 + i); return &dx; }
    for (i = 0; i < sizeof(g9_fmt) / sizeof(g9_fmt[0]); i++) if (g9_fmt[i].f == f) return &g9_fmt[i];
    return NULL;
}
#define AL(v, n) (((v) + (n) - 1) & ~((n) - 1))
static void g9_free(PICTURE* p)
{
    GPIC* q = (GPIC*)p->gp;
    if (!q) return;
    if (q->next) q->next->prev = q->prev;
    if (q->prev) q->prev->next = q->next; else g9.pics = q->next;
    if (g9.z == q) g9.zset = 0;
    JG_GpuFree(q->mem); if (q->smem) JG_GpuFree(q->smem);
    mem_del(q);
    p->gp = NULL; p->gpuNew = 0; p->cpuNew = 1;
}
// Places the levels as the hardware expects: 0, below it 1, right of that 2, 3 ... below each other
static int g9_layout(GPIC* q, const PICTURE* p)
{
    int l, w[MAX_LEVELS], h[MAX_LEVELS], y, wide, rows, layers = p->kind == 1 ? 6 : p->kind == 2 ? p->img[0][0].d : 1;
    for (l = 0; l < p->levels; l++) { w[l] = AL((p->img[0][l].w + q->bw - 1) / q->bw, 4); h[l] = AL((p->img[0][l].h + q->bh - 1) / q->bh, 4); }
    q->lx[0] = q->ly[0] = 0; wide = w[0]; rows = h[0];
    if (p->levels > 1) { q->lx[1] = 0; q->ly[1] = h[0]; if (h[0] + h[1] > rows) rows = h[0] + h[1]; }
    for (l = 2, y = h[0]; l < p->levels; l++) { q->lx[l] = w[1]; q->ly[l] = y; y += h[l]; if (w[1] + w[l] > wide) wide = w[1] + w[l]; if (y > rows) rows = y; }
    q->qpitch = AL(rows, 4);
    q->pitch = AL(wide * q->bpe, q->tile ? 128 : 64);
    q->size = (u32)q->pitch * (u32)AL(q->qpitch * layers, 32);
    return q->pitch <= 0x40000 && q->qpitch < 0x7FFF;
}
static GPIC* g9_pic(PICTURE* p)
{
    GPIC* q = (GPIC*)p->gp; const G9FMT* f; const IMG* m = &p->img[0][0];
    if (q || p->gpuBad) return q;
    p->gpuBad = 1;
    if (!(q = (GPIC*)mem_new(sizeof(GPIC)))) return NULL;
    q->pic = p; q->bw = q->bh = 1; q->tile = !p->linear;
    if (g9.amd) { if (!si_pic(q, p)) { mem_del(q); return NULL; } goto ready; }
    if (p->fmt == F_D24S8)
    {
        q->depth = 1; q->bpe = 4; q->tile = 1;
        q->spitch = AL(m->w, 64) * 2;           // a tile of the stencil has 64 x 64 bytes, but counts as 128 x 32
        q->ssize = (u32)(q->spitch / 2) * (u32)AL(m->h, 64);
    }
    else
    {
        if (!(f = g9_format(p->fmt))) { mem_del(q); return NULL; }
        q->hw = f->hw; q->hwSrgb = f->srgb ? f->srgb : f->hw; q->hwRT = f->rt; q->swz = f->swz; q->conv = f->conv;
        q->bpe = f->conv == 1 ? 4 : f->conv == 2 ? 8 : fmt_dxt(p->fmt) ? fmt_block(p->fmt) : fmt_bytes(p->fmt);
        if (fmt_dxt(p->fmt)) q->bw = q->bh = 4;
        if (p->fmt == F_ABGR32F) q->hwRT = 0x8000;      // the number of this format is 0
    }
    if (!g9_layout(q, p) || !(q->mem = (u8*)JG_GpuAlloc(q->size, &q->va)) || (q->ssize && !(q->smem = (u8*)JG_GpuAlloc(q->ssize, &q->sva))))
    { if (q->mem) JG_GpuFree(q->mem); mem_del(q); return NULL; }
ready:
    if ((q->next = g9.pics)) q->next->prev = q;
    g9.pics = q;
    p->gp = q; p->gpuBad = 0; p->cpuNew = 1; p->gpuNew = 0;
    return q;
}
static void g9_block(const GPIC* q, int x, int y, u8* lin, u32 n, int back)       // n bytes at byte x of row y
{
    u8* row; u32 at, k;
    if (!q->tile) { row = q->mem + (u32)y * (u32)q->pitch + x; if (back) memcpy(lin, row, n); else memcpy(row, lin, n); return; }
    row = q->mem + (u32)(y >> 5) * (u32)q->pitch * 32 + (u32)(y & 31) * 16;     // columns of 16 bytes in tiles of 128 x 32
    while (n)
    {
        at = ((u32)x >> 7) * 4096 + (((u32)x >> 4) & 7) * 512 + ((u32)x & 15); k = 16 - ((u32)x & 15);
        if (k > n) k = n;
        if (k == 16) { if (back) _mm_storeu_si128((__m128i*)lin, _mm_load_si128((const __m128i*)(row + at))); else _mm_store_si128((__m128i*)(row + at), _mm_loadu_si128((const __m128i*)lin)); }
        else if (back) memcpy(lin, row + at, k); else memcpy(row + at, lin, k);
        x += (int)k; lin += k; n -= k;
    }
}
static u32 g9_sat(int pitch, int x, int y)          // place of a stencil value
{
    return (u32)(y >> 6) * (u32)(pitch / 2) * 64 + (u32)(x >> 6) * 4096 + 512u * (u32)((x & 63) >> 3) + 64u * (u32)((y & 63) >> 3)
        + 32u * ((y >> 2) & 1) + 16u * ((x >> 2) & 1) + 8u * ((y >> 1) & 1) + 4u * ((x >> 1) & 1) + 2u * (y & 1) + (u32)(x & 1);
}
static void g9_copy(PICTURE* p, int back)           // all levels, to the graphics unit or back
{
    GPIC* q = (GPIC*)p->gp; int f, l, y, x, z, faces = p->kind == 1 ? 6 : 1;
    if (g9.amd) { if (back && si_copy(q, 1)) return; }
    else if (back) { g9_flushmem(q->mem, q->size); if (q->smem) g9_flushmem(q->smem, q->ssize); }
    if (q->depth && g9.amd) si_depth(q, &p->img[0][0], back);
    else if (q->depth)
    {
        const IMG* m = &p->img[0][0]; static u32 line[8192];
        for (y = 0; y < m->h; y++)
        {
            u32* s = (u32*)(m->bits + (u32)y * m->pitch); int w = m->w > 8192 ? 8192 : m->w;
            if (back) { g9_block(q, 0, y, (u8*)line, (u32)w * 4, 1); for (x = 0; x < w; x++) s[x] = line[x] << 8 | q->smem[g9_sat(q->spitch, x, y)]; }
            else { for (x = 0; x < w; x++) { line[x] = s[x] >> 8; q->smem[g9_sat(q->spitch, x, y)] = (u8)s[x]; } g9_block(q, 0, y, (u8*)line, (u32)w * 4, 0); }
        }
    }
    else for (f = 0; f < faces; f++) for (l = 0; l < p->levels; l++)
    {
        const IMG* m = &p->img[f][l]; int rows = (m->h + q->bh - 1) / q->bh, bp = fmt_bytes(p->fmt); u32 n = (u32)((m->w + q->bw - 1) / q->bw) * (u32)q->bpe;
        for (z = 0; z < m->d; z++) for (y = 0; y < rows; y++)
        {
            u8* s = m->bits + (u32)z * m->slice + (u32)y * m->pitch; int gx = q->lx[l] * q->bpe, gy = q->ly[l] + y + (f + z) * q->qpitch;
            if (q->conv)
            {
                static u32 line[4096 * 2];
                if (back) continue;
                for (x = 0; x < m->w && x < 4096; x++)
                {
                    if (q->conv == 1) line[x] = px_get8(p->fmt, s + x * bp);
                    else { float c[4]; u16* h = (u16*)line + x * 4; int k; _mm_storeu_ps(c, px_getf(p->fmt, s + x * bp)); for (k = 0; k < 4; k++) h[k] = half_put(c[k]); }
                }
                s = (u8*)line;
            }
            if (g9.amd) { u8* t = g9.stage + q->off[l] + (u32)(f + z) * q->slice[l] + (u32)y * (u32)q->rowp[l]; if (q->tile) si_blocks(q, g9.stage + q->off[l] + (u32)(f + z) * q->slice[l], l, y, s, n, back); else if (back) memcpy(s, t, n); else memcpy(t, s, n); }
            else g9_block(q, gx, gy, s, n, back);
        }
    }
    if (g9.amd) { if (!back) si_copy(q, 0); }
    else if (!back) { g9_flushmem(q->mem, q->size); if (q->smem) g9_flushmem(q->smem, q->ssize); }
}
static void g9_stop(const char* why);
static void g9_tocpu(PICTURE* p) { if (p && p->gpuNew) { g9_copy(p, 1); p->gpuNew = 0; if (g9.dead) p->cpuNew = 1; g_texGen++; if (g9.dead && g9.on) g9_stop("no copy"); } }
static void g9_togpu(PICTURE* p) { if (p->cpuNew) { g9_copy(p, 0); if (g9.dead && g9.on) { g9_stop("no copy"); return; } p->cpuNew = 0; } }

// ---- commands
#define B(v) (g9.b[g9.n++] = (u32)(v))
static u32 fbits(float f) { union { float f; u32 u; } v = { f }; return v.u; }
static void g9_pc(u32 flags) { B(0x7A000004); B(flags); B(0); B(0); B(0); B(0); }
static void g9_reg(u32 reg, u32 v) { B(0x11000001); B(reg); B(v); }
static void g9_zero(u32 cmd, int n) { B(cmd); while (n--) B(0); }
static u32* g9_dyn(u32 bytes, u32 align, u32* off)
{
    g9.dyn = (g9.dyn + align - 1) & ~(align - 1);
    *off = g9.dyn; g9.dyn += bytes;
    return (u32*)(g9.mem + G9_BATCH + *off);
}
static void g9_begin(void)          // the state that does not change, as the driver of Mesa sets it
{
    static const u32 pattern[8] = { 0xC75A7599, 0xB3DBAD36, 0x2C42816E, 0x10EFF408, 0xF1BF173D, 0x53D97B95, 0xAE2AE662, 0x008844CC };
    int i; u32 dva = g9.va + G9_BATCH, sva = dva + G9_DYN, cva = sva + G9_SURF, o; u32* d;
    g9.n = 0; g9.dyn = 64; g9.bt = 32; g9.surf = 65536; g9.nidx = 0; g9.zset = 0; g9.flushRT = 0; g9.nstep = 0; g9.b[G9_BATCH / 4 - 12] = 0;
    g9_pc(0x00101021); g9_pc(0x00000C0C);
    B(0x69040300);
    g9_reg(0x7034, 0x60000060);                                 // cache: half for vertices, half for the rest
    g9_pc(0x00101021);
    B(0x61010011);
    B(G9_MOCS << 4 | 1); B(0); B(G9_MOCS << 16);
    B(sva | G9_MOCS << 4 | 1); B(0); B(dva | G9_MOCS << 4 | 1); B(0); B(G9_MOCS << 4 | 1); B(0); B(cva | G9_MOCS << 4 | 1); B(0);
    B(0xFFFFF001); B(0xFFFFF001); B(0xFFFFF001); B(0xFFFFF001); B(G9_MOCS << 4); B(0); B(0);
    g9_pc(0x00100C0E);
    g9_reg(0x20D8, 0x00100010);
    g9_reg(0x7004, 0x02120212);
    B(0x79000002); B(0); B(0xFFFFFFFF); B(0);
    B(0x791C0007); for (i = 0; i < 8; i++) B(pattern[i]);
    g9_zero(0x790A0001, 2); g9_zero(0x784C0000, 1); g9_zero(0x78520003, 4); g9_zero(0x79060000, 1);
    B(0x79120000); B(0x00000006); B(0x79130000); B(0x00060006); B(0x79140000); B(0x000C0006); B(0x79150000); B(0x00120006); B(0x79160000); B(0x00180008);
    g9_pc(0x00100002);
    g9_reg(0x7008, 0x03000100);
    g9_pc(0); g9_pc(0x00100012);                                // vertices have changed
    B(0x680B0000);
    g9_zero(0x780C0000, 1); g9_zero(0x784A0000, 1);
    B(0x78300000); B(4u << 25 | 3u << 16 | 1024);               // 1024 vertices of at most 256 bytes
    B(0x78310000); B(4u << 25); B(0x78320000); B(4u << 25); B(0x78330000); B(4u << 25);
    g9_zero(0x78150009 | G9_MOCS << 8, 10); g9_zero(0x78190009 | G9_MOCS << 8, 10); g9_zero(0x781A0009 | G9_MOCS << 8, 10); g9_zero(0x78160009 | G9_MOCS << 8, 10);
    g9_zero(0x780D0000, 1); B(0x78180000); B(1);
    g9_zero(0x78100007, 8); g9_zero(0x781B0007, 8); g9_zero(0x781C0002, 3); g9_zero(0x781D0009, 10); g9_zero(0x781E0003, 4); g9_zero(0x78110008, 9);
    B(0x78120002); B(0); B(1u << 9); B(0);                      // positions are finished: x, y, z, 1/w
    B(0x78130002); B(1u << 1 | 1u << 10); B(0); B(1u << 11 | 8);
    d = g9_dyn(32, 64, &o); d[0] = 0; d[1] = fbits(1.0f); d[2] = 0; d[3] = fbits(1.0f);
    B(0x78230000); B(o);
    B(0x78260000); B(0); B(0x78270000); B(0); B(0x78280000); B(0); B(0x78290000); B(0);
    if (g9.count) { u32 c = g9.va + G9_BATCH - 64; B(0x7A000004); B(1u << 24 | 2u << 14 | 1u << 13); B(c); B(0); B(0); B(0); }
}
// The graphics unit stopped and stays off until the next start of the computer: finds the draw.
// Everything that is needed to look for the reason goes to a file
static void g9_hang(void)
{
    u32* done = g9.b + G9_BATCH / 4 - 12, head[24] = { 0x39474A47, 1 }, w; int i, n, v; EPROG* e;
    char f[] = "C:/WinApps/SysWOW64/d3d9.dll", out[] = "C:/WinApps/gpu_hang.bin"; void* h;
    g9_flushmem(done, 4);
    v = (int)*done; e = v < g9.nstep ? g9.step[v] : NULL;
    log_hex("d3d9: the graphics unit stopped. Draws in the batch", (u32)g9.nstep); log_hex("d3d9:   finished draws", (u32)v);
    if (!e) return;
    log_hex("d3d9:   shader version", e->k.tokens ? e->k.tokens[0] : 0); log_hex("d3d9:   textures", e->k.have); log_hex("d3d9:   inputs, targets, fog", (u32)e->k.nattr << 16 | (u32)e->k.rts << 8 | e->k.fog);
    log_hex("d3d9:   size of the code, 16 pixels", (u32)e->c16.size); log_hex("d3d9:   constants", (u32)e->c8.nk);
    while (f[0] < 'Z' && GetFileAttributesA(f) == 0xFFFFFFFFu) f[0]++;
    if (f[0] == 'Z') return;
    out[0] = f[0];
    if ((h = CreateFileA(out, 0x40000000u, 0, NULL, 2, 0x80, NULL)) == (void*)-1 || !h) return;
    for (n = 0; e->k.tokens && e->k.tokens[n] != 0xFFFF && n < 16384; n++) if ((e->k.tokens[n] & 0xFFFF) == 0xFFFE) n += (int)(e->k.tokens[n] >> 16) & 0x7FFF;
    head[2] = g9.va; head[3] = g9.n; head[4] = g9.dyn; head[5] = g9.bt; head[6] = g9.surf - 65536; head[7] = (u32)v; head[8] = (u32)g9.nstep;
    head[9] = e->va8; head[10] = (u32)e->c8.size; head[11] = e->va16; head[12] = (u32)e->c16.size; head[13] = e->k.tokens ? (u32)n + 1 : 0; head[14] = sizeof(EKEY); head[15] = g9.vtxVa; head[16] = g9.idxVa;
    WriteFile(h, head, sizeof(head), &w, NULL);
    WriteFile(h, g9.b, g9.n * 4, &w, NULL); WriteFile(h, g9.mem + G9_BATCH, g9.dyn, &w, NULL);
    WriteFile(h, g9.mem + G9_BATCH + G9_DYN, g9.bt, &w, NULL); WriteFile(h, g9.mem + G9_BATCH + G9_DYN + 65536, g9.surf - 65536, &w, NULL);
    for (i = 0; i < 2; i++) { ECODE* o = i ? &e->c16 : &e->c8; if (o->size) WriteFile(h, g9.mem + G9_BATCH + G9_DYN + G9_SURF + (i ? e->va16 : e->va8), (u32)o->size, &w, NULL); }
    WriteFile(h, &e->k, sizeof(EKEY), &w, NULL);
    if (head[13]) WriteFile(h, e->k.tokens, head[13] * 4, &w, NULL);
    CloseHandle(h);
    OutputDebugStringA("d3d9:   details are in WinApps/gpu_hang.bin\n");
}
static int g9_run(void)             // 0: finished
{
    int r;
    if (g9.count) { u32 c = g9.va + G9_BATCH - 56; B(0x7A000004); B(1u << 24 | 2u << 14 | 1u << 13); B(c); B(0); B(0); B(0); }
    g9_pc(0x00101021);
    B(0x05000000); if (g9.n & 1) B(0);
    g9_flushmem(g9.b, g9.n * 4); g9_flushmem(g9.b + G9_BATCH / 4 - 16, 64); g9_flushmem(g9.mem + G9_BATCH, g9.dyn);
    g9_flushmem(g9.mem + G9_BATCH + G9_DYN, g9.bt); g9_flushmem(g9.mem + G9_BATCH + G9_DYN + 65536, g9.surf - 65536);
    if (g9.nidx) { g9_flushmem(g9.idx, g9.nidx * 4); g9_flushmem(g9.vtx, g.used); }
    r = JG_GpuRun(g9.va, 2000);
    g9.runs++;
    if (r == 2) g9_hang();
    if (g9.count && !r) { u32* c = g9.b + G9_BATCH / 4 - 16; g9_flushmem(c, 64); g.visible += c[2] - c[0]; }
    return r;
}

static void g9_constants(float* d, const CMD* c, const ECODE* k0)
{
    int i, k;
    for (i = 0; i < k0->nk; i++)
    {
        int id = k0->klist[i]; float* f = d + i * 4;
        f[0] = f[1] = f[2] = f[3] = 0;
        if (c->clear) for (k = 0; k < 4; k++) f[k] = (float)((c->clearColor >> (k == 3 ? 24 : 16 - 8 * k)) & 255) / 255.0f;
        else if (id < 32) memcpy(f, c->c[id], 16);
        else if (id == EK_TFACT) memcpy(f, c->tfactor, 16);
        else if (id < EK_BEM) memcpy(f, c->stage[id - EK_STAGE].constant, 16);
        else if (id < EK_FOG) memcpy(f, &c->bem[(id - EK_BEM) / 2 * 6 + (id & 1) * 4], id & 1 ? 8 : 16);
        else if (id == EK_FOG) memcpy(f, c->fogColor, 12);
        else if (id == EK_ALPHA) f[0] = c->aref;
        else { float r = c->fogEnd - c->fogStart; f[0] = 1.0f / (r != 0 ? r : 1e-6f); f[1] = c->fogEnd; f[2] = c->fogDensity; }
    }
}
#include "d3d9_si.h"

static EPROG* g9_program(const CMD* c, int clear)
{
    EKEY k; int i, j, n = 0; u32 h = 2166136261u; EPROG* e;
    memset(&k, 0, sizeof(k));
    k.rts = 1; k.clear = (u8)clear; k.gcn = (u8)g9.amd;
    if (!clear)
    {
        for (i = 1; i < 4; i++) if (c->rt[i].bits && c->ps) k.rts |= (u8)(1 << i);
        k.flat = c->flat; k.nattr = (u8)c->nattr; memcpy(k.areg, c->areg, (u32)c->nattr);
        k.fog = c->fog ? (u8)(1 + c->fogTable) : 0;
        n = c->ps ? 16 : c->nstage;
        for (i = 0; i < n; i++)
        {
            const SAMPLER* s = &c->samp[i];
            if (!s->pic || (c->ps && !((c->ps->samplers >> i) & 1))) continue;
            k.have |= (u16)(1 << i);
            if (s->proj && (!c->ps || c->ps->major == 1)) k.proj |= (u16)(1 << i);
            if (s->pic->kind == 1) k.cube |= (u16)(1 << i);
            if (s->pic->kind == 2) k.volume |= (u16)(1 << i);
        }
        if (c->ps)
        {
            SHADER* s = c->ps;
            if (!s->serial) s->serial = ++g9.serial;
            k.tokens = s->tokens; k.serial = s->serial;
        }
        else
        {
            k.nstage = (u8)c->nstage; k.specular = c->specular;
            for (i = 0; i < c->nstage; i++) { memcpy(k.st[i].op, c->stage[i].op, 2); memcpy(k.st[i].arg, c->stage[i].arg, 6); k.st[i].result = c->stage[i].result; }
        }
    }
    if (g9.amd && c)            // here the shader depends on these, too
    {
        if (!clear) k.afunc = c->afunc;
        for (i = 0; i < 4; i++) if (((k.rts >> i) & 1) && c->rt[i].bits && (!clear || (c->clear & 1))) k.exf[i] = ((const GPIC*)c->rt[i].pic->gp)->si->exf;
    }
    for (i = 0; i < (int)sizeof(k); i++) h = (h ^ ((const u8*)&k)[i]) * 16777619u;
    for (j = (int)(h & 1023); g9.hash[j]; j = (j + 1) & 1023)
    {
        e = &g9.prog[g9.hash[j] - 1];
        if (e->hash == h && !memcmp(&e->k, &k, sizeof(k))) return e;
    }
    if (g9.nprog >= 900) return NULL;
    e = &g9.prog[g9.nprog++]; g9.hash[j] = (short)g9.nprog;
    e->k = k; e->hash = h; e->state = 2;
    {
        static u32 buf[8192]; const char* r; u8* code = g9.mem + G9_BATCH + G9_DYN + G9_SURF;
        if (c && !clear && c->ps && c->ps->usesDepth) return e;
        for (i = 1; i <= (g9.amd ? 1 : 2); i++)
        {
            ECODE* o = i == 1 ? &e->c8 : &e->c16;
            r = eu_compile(&k, i, buf, 8192, o);
            if (r && i == 1) { log_hex(r, k.serial); return e; }
            if (r || (i == 2 && (o->nk != e->c8.nk || memcmp(o->klist, e->c8.klist, (u32)o->nk)))) break;
            u32 at = g9.amd ? (g9.code + 255) & ~255u : (g9.code + 63) & ~63u;
            if (at + (u32)o->size + 16384 > G9_CODE) return e;
            memcpy(code + at, buf, (u32)o->size); memset(code + at + o->size, 0, 256);        // the hardware reads ahead
            g9_flushmem(code + at, (u32)o->size + 128);
            if (i == 1) e->va8 = at; else e->va16 = at;
            g9.code = at + (u32)o->size + (g9.amd ? 256 : 128);
            e->state = 1;
        }
    }
    return e;
}
// Can this part be drawn here? Creates what is needed for it
static EPROG* g9_ready(CMD* c)
{
    int i; EPROG* e; GPIC* q;
    if (c->clear)
    {
        if ((c->clear & 1) && c->rt[0].bits && (!(q = g9_pic(c->rt[0].pic)) || !q->hwRT)) return NULL;
        if ((c->clear & 6) && c->z && !g9_pic(c->zpic)) return NULL;
        return g9_program(g9.amd ? c : NULL, 1);
    }
    for (i = 0; i < 4; i++) if (c->rt[i].bits && (!(q = g9_pic(c->rt[i].pic)) || !q->hwRT)) return NULL;
    if ((c->zfunc || c->stencil) && !g9_pic(c->zpic)) return NULL;
    e = g9_program(c, 0);
    if (!e || e->state != 1) return NULL;
    for (i = 0; i < 16; i++) if (((e->k.have >> i) & 1) && !g9_pic((PICTURE*)c->samp[i].pic)) return NULL;
    return e;
}

static u32 g9_surface(const TARGET* t, const SAMPLER* s, int srgb)          // offset of a new surface state
{
    PICTURE* p = t ? t->pic : (PICTURE*)s->pic; const GPIC* q = (const GPIC*)p->gp; const IMG* m = &p->img[0][0];
    u32 o = g9.surf, *d = (u32*)(g9.mem + G9_BATCH + G9_DYN + o), f = t ? (srgb && q->hwRT == 192 ? 193u : q->hwRT & 0x7FFFu) : srgb ? q->hwSrgb : q->hw;
    int kind = p->kind, layers = kind == 1 ? 6 : kind == 2 ? m->d : 1;
    g9.surf += 64;
    memset(d, 0, 64);
    d[0] = (t && kind == 1 ? 1u : kind == 1 ? 3u : kind == 2 ? 2u : 1u) << 29 | (kind == 2 ? 0 : 1u << 28) | f << 18 | 1u << 16 | 1u << 14 | (q->tile ? 3u : 0) << 12 | (kind == 1 && !t ? 63u : 0);
    d[1] = G9_MOCS << 24 | (u32)(q->qpitch * q->bh) >> 2;
    d[2] = (u32)(m->w - 1) | (u32)(m->h - 1) << 16;
    d[3] = (u32)(q->pitch - 1) | (u32)(kind == 1 && !t ? 0 : layers - 1) << 21;
    if (t) { d[4] = (u32)t->face << 18; d[5] = (u32)t->level; }
    else { d[4] = (u32)((kind == 1 ? 1 : layers) - 1) << 7; d[5] = (u32)(s->last > s->top ? s->last - s->top : 0) | (u32)s->top << 4; }
    d[5] |= 15u << 8;           // no levels that share a tile
    d[7] = t ? 0x09770000u : (u32)q->swz << 16;
    d[8] = q->va;
    return o;
}
static int g9_wrap(u32 a) { static const u8 t[6] = { 0, 0, 1, 2, 4, 5 }; return a < 6 ? t[a] : 0; }
static void g9_sampler(u32* d, const SAMPLER* s)
{
    float bias = s->bias; int b, lin = s->mag >= 2 || s->min >= 2; u32 o, *q; int k;
    if (!s->pic) { d[0] = 1u << 31; d[1] = d[2] = d[3] = 0; return; }
    if (bias > 15) bias = 15;
    if (bias < -15) bias = -15;
    b = (int)(bias * 256.0f);
    int mn = s->min >= 3 && s->aniso > 1 ? 2 : s->min >= 2, mg = s->mag >= 2;
    if (mn == 2 && mg) mg = 2;
    q = g9_dyn(64, 64, &o);
    for (k = 0; k < 4; k++) q[k] = fbits((float)((s->border >> (k == 3 ? 24 : 16 - 8 * k)) & 255) / 255.0f);
    d[0] = 2u << 27 | (u32)(s->mip >= 2 ? 3 : s->mip) << 20 | (u32)mg << 17 | (u32)mn << 14 | ((u32)b & 0x1FFF) << 1;
    d[1] = 14u << 16;                           // the number of levels is in the surface
    d[2] = o;
    if (s->pic->kind == 1) d[3] = 3u << 6 | 3u << 3 | 3u | (lin ? 63u << 13 : 0); else d[3] = (u32)g9_wrap(s->addr[0]) << 6 | (u32)g9_wrap(s->addr[1]) << 3 | (u32)g9_wrap(s->addr[2]) | (lin ? 63u << 13 : 0);
    if (mn == 2) { int n = s->aniso > 16 ? 16 : s->aniso; d[3] |= (u32)(n / 2 - 1) << 19; }
}
static u32 g9_factor(int f, int noAlpha, int alpha)
{
    static const u8 t[16] = { 1, 17, 1, 2, 18, 3, 19, 4, 20, 5, 21, 6, 3, 19, 7, 23 };
    if (noAlpha && f == 7) return 1;
    if (noAlpha && f == 8) return 17;
    if (f == 11) return alpha ? 1 : noAlpha ? 17 : 6;
    if (alpha && (f == 9 || f == 10)) f -= 2;
    if (alpha && noAlpha && (f == 7 || f == 8)) return f == 7 ? 1 : 17;
    return t[f & 15];
}
static void g9_target(const TARGET* t) { PICTURE* p = t->pic; p->gpuNew = 1; p->cpuNew = 0; ((GPIC*)p->gp)->rendered = 1; }

// a number is written when everything up to here is finished
static void g9_mark(EPROG* e)
{
    if (g9.nstep >= G9_STEPS) return;
    g9.step[g9.nstep++] = e;
    B(0x7A000004); B(1u << 24 | 1u << 14); B(g9.va + G9_BATCH - 48); B(0); B((u32)g9.nstep); B(0);
}
static void g9_draw(CMD* c, EPROG* e, const TRI* tri, int ntri)
{
    static const u8 sop[9] = { 0, 0, 1, 2, 3, 4, 7, 5, 6 };
    int i, k, n, any = 0, zuse = c->clear ? (c->clear & 6) && c->z : (c->zfunc || c->stencil), nsamp = 0; u32 o, o2, *d, bt[20], *q;
    GPIC* z = zuse ? (GPIC*)c->zpic->gp : NULL;
    float xy[4];
    // pictures that were drawn in this batch and are read now
    for (i = 0; i < 16; i++) if ((e->k.have >> i) & 1)
    {
        GPIC* p = (GPIC*)c->samp[i].pic->gp;
        nsamp = i + 1;
        if (p->rendered) g9.flushRT = 1;
    }
    if (g9.flushRT)
    {
        GPIC* p;
        g9_pc(0x00101001); g9_pc(0x00000400);
        for (p = g9.pics; p; p = p->next) p->rendered = 0;
        g9.flushRT = 0;
    }
    // view: positions are pixels, the middle of a pixel is a whole number in Direct3D 9 and 0.5 in the hardware
    d = g9_dyn(64, 64, &o); memset(d, 0, 64);
    d[0] = d[1] = d[2] = fbits(1.0f); d[3] = d[4] = fbits(0.5f); d[5] = fbits(c->clear ? 0 : c->bias);
    d[8] = d[10] = fbits(-32768.0f); d[9] = d[11] = fbits(32767.0f);
    d[12] = fbits((float)c->x0); d[13] = fbits((float)(c->x1 - 1)); d[14] = fbits((float)c->y0); d[15] = fbits((float)(c->y1 - 1));
    d = g9_dyn(8, 32, &o2); d[0] = (u32)c->x0 | (u32)c->y0 << 16; d[1] = (u32)(c->x1 - 1) | (u32)(c->y1 - 1) << 16;
    B(0x78210000); B(o); B(0x780F0000); B(o2);
    // blending
    d = g9_dyn(4 + 8 * 8, 64, &o); memset(d, 0, 68);
    if (!c->clear && c->afunc) d[0] = 1u << 27 | (u32)(c->afunc & 7) << 24;
    u32 pb = d[0] ? 1u << 8 : 0;
    for (i = 0; i < 4; i++)
    {
        int wm = c->clear ? (i || !(c->clear & 1) || !c->rt[0].bits ? 0 : 15) : c->rt[i].bits ? c->wmask[i] : 0;
        u32* w = d + 1 + i * 2;
        w[0] = (wm & 4 ? 0 : 1u) | (wm & 2 ? 0 : 2u) | (wm & 1 ? 0 : 4u) | (wm & 8 ? 0 : 8u); w[1] = 0xB;
        if (wm) any = 1;
        if (!c->clear && c->blend && c->rt[i].bits)
        {
            int x8 = c->rt[i].fmt == F_XRGB || c->rt[i].fmt == F_XBGR || c->rt[i].fmt == F_565 || c->rt[i].fmt == F_X555 || c->rt[i].fmt == F_X444;
            int op = c->bop >= 1 && c->bop <= 5 ? c->bop - 1 : 0, aop = c->abop >= 1 && c->abop <= 5 ? c->abop - 1 : 0;
            u32 s = op > 2 ? 1 : g9_factor(c->src, x8, 0), t = op > 2 ? 1 : g9_factor(c->dst, x8, 0), as = aop > 2 ? 1 : g9_factor(c->asrc, x8, 1), at = aop > 2 ? 1 : g9_factor(c->adst, x8, 1);
            w[0] |= 1u << 31 | s << 26 | t << 21 | (u32)op << 18 | as << 13 | at << 8 | (u32)aop << 5;
            if (s != as || t != at || op != aop) { d[0] |= 1u << 30; pb |= 1u << 7; }
            if (!i) pb |= 1u << 29 | as << 24 | at << 19 | s << 14 | t << 9;
        }
    }
    B(0x78240000); B(o | 1);
    B(0x784D0000); B(pb | (any ? 1u << 30 : 0));
    d = g9_dyn(24, 64, &o); d[0] = 1; d[1] = fbits(c->clear ? 0 : c->aref); for (i = 0; i < 4; i++) d[2 + i] = fbits(c->clear ? 0 : c->factor[i]);
    B(0x780E0000); B(o | 1);
    // depth and stencil
    u32 w1 = 0, w2 = 0, w3 = 0;
    if (c->clear) { if (z) { if (c->clear & 2) w1 |= 3; if (c->clear & 4) { w1 |= 12 | 2u << 23 | 2u << 26 | 2u << 29; w2 = 0xFFFFFFFFu; w3 = (c->clearZS & 255) << 8; } } }
    else if (z)
    {
        const STENCIL *a = &c->st[0], *b = &c->st[1];
        if (c->zfunc) w1 |= 2u | (c->zwrite ? 1u : 0) | (u32)(c->zfunc & 7) << 5;
        if (c->stencil)
        {
            w1 |= 8u | (c->swmask ? 4u : 0) | (u32)(a->func & 7) << 8 | (u32)sop[a->pass <= 8 ? a->pass : 0] << 23 | (u32)sop[a->zfail <= 8 ? a->zfail : 0] << 26 | (u32)sop[a->fail <= 8 ? a->fail : 0] << 29;
            if (c->twoSided) w1 |= 16u | (u32)(b->func & 7) << 20 | (u32)sop[b->pass <= 8 ? b->pass : 0] << 11 | (u32)sop[b->zfail <= 8 ? b->zfail : 0] << 14 | (u32)sop[b->fail <= 8 ? b->fail : 0] << 17;
            w2 = (u32)c->smask << 24 | (u32)c->swmask << 16 | (u32)c->smask << 8 | c->swmask; w3 = (u32)c->sref << 8 | c->sref;
        }
    }
    B(0x784E0002); B(w1); B(w2); B(w3);
    // constants of the program
    const ECODE* k0 = &e->c8;
    if (k0->nk)
    {
        d = g9_dyn((u32)AL(k0->nk, 2) * 16, 32, &o); memset(d, 0, (u32)AL(k0->nk, 2) * 16);
        g9_constants((float*)d, c, k0);
        B(0x78170009 | G9_MOCS << 8); B(0); B((u32)AL(k0->nk, 2) / 2 << 16); B(0); B(0); B(0); B(0); B(0); B(0); B(g9.va + G9_BATCH + o); B(0);
    }
    else g9_zero(0x78170009 | G9_MOCS << 8, 10);
    // textures and targets
    n = 4 + nsamp;
    for (i = 0; i < n; i++) bt[i] = 0;
    for (i = 0; i < 4; i++)
    {
        if (c->rt[i].bits && (c->clear ? !i && (c->clear & 1) : (e->k.rts >> i) & 1)) { bt[i] = g9_surface(&c->rt[i], NULL, !c->clear && c->srgb); g9_target(&c->rt[i]); }
        else if (!i || ((e->k.rts >> i) & 1))
        {   // nothing to write to
            bt[i] = g9.surf; q = (u32*)(g9.mem + G9_BATCH + G9_DYN + g9.surf); g9.surf += 64; memset(q, 0, 64);
            q[0] = 7u << 29 | 192u << 18 | 1u << 16 | 1u << 14 | 3u << 12; q[2] = (u32)(c->x1 - 1) | (u32)(c->y1 - 1) << 16;
        }
    }
    if (nsamp)
    {
        d = g9_dyn((u32)nsamp * 16, 32, &o);
        for (i = 0; i < nsamp; i++)
        {
            SAMPLER none; const SAMPLER* s = &c->samp[i];
            if (!((e->k.have >> i) & 1)) { memset(&none, 0, sizeof(none)); s = &none; bt[4 + i] = bt[0]; }
            else bt[4 + i] = g9_surface(NULL, s, s->srgb);
            g9_sampler(d + i * 4, s);
        }
        B(0x782F0000); B(o);
    }
    // rasterizer
    B(0x78500003); B(1u << 16 | 2u | (!c->clear && c->slope != 0 ? 1u << 9 : 0)); B(0); B(fbits(c->clear ? 0 : c->slope)); B(0);
    k = c->clear ? 0 : c->nattr;
    B(0x781F0004); B(3u << 28 | (u32)k << 22 | (u32)(k ? (k + 1) / 2 : 1) << 11 | 1u << 5); B(0); B(c->clear ? 0 : c->flat); B(0xFFFFFFFF); B(0xFFFFFFFF);
    B(0x78140000); B((c->clear || c->quiet ? 0 : 1u << 31) | (k0->needBary ? 1u << 11 : 0));
    {
        int s16 = e->va16 != 0 && e->c16.size;
        B(0x7820000A); B(e->va8); B(0); B((u32)((nsamp + 3) / 4) << 27 | (u32)n << 18 | 1u << 30); B(0); B(0);
        B(63u << 23 | (k0->nk ? 1u << 11 : 0) | (s16 ? 2u : 0) | 1u); B((u32)k0->start << 16 | (s16 ? (u32)e->c16.start : 0)); B(0); B(0); B(s16 ? e->va16 : 0); B(0);
    }
    B(0x784F0000); B(1u << 31 | (k ? 1u << 8 : 0) | (k0->kill || (!c->clear && c->afunc) ? 1u << 28 : 0) | (k0->needW ? 1u << 23 : 0) | (k0->needZ ? 1u << 24 : 0));
    q = (u32*)(g9.mem + G9_BATCH + G9_DYN + g9.bt);
    for (i = 0; i < n; i++) q[i] = bt[i] ? bt[i] : bt[0];
    B(0x782A0000); B(g9.bt);
    g9.bt = (g9.bt + (u32)n * 4 + 31) & ~31u;
    // depth buffer
    if (!g9.zset || g9.z != z)
    {
        if (g9.zset) { g9_pc(1u << 13); g9_pc(1u); g9_pc(1u << 13); }
        if (z)
        {
            const IMG* m = &c->zpic->img[0][0];
            B(0x78050006); B(1u << 29 | 3u << 27 | 3u << 18 | (u32)(z->pitch - 1)); B(z->va); B(0); B((u32)(m->w - 1) << 4 | (u32)(m->h - 1) << 18); B(G9_MOCS); B(0); B((u32)z->qpitch >> 2);
            B(0x78060003); B(1u << 31 | G9_MOCS << 22 | (u32)(z->spitch - 1)); B(z->sva); B(0); B((u32)AL(m->h, 8) >> 2);
        }
        else
        {
            B(0x78050006); B(7u << 29 | 1u << 18); B(0); B(0); B(0); B(G9_MOCS); B(0); B(0);
            B(0x78060003); B(G9_MOCS << 22); B(0); B(0); B(0);
        }
        B(0x78070003); B(G9_MOCS << 25); B(0); B(0); B(0);
        g9_zero(0x78040001, 2);
        g9.z = z; g9.zset = 1;
    }
    if (z && (c->clear || c->zwrite || c->stencil)) { c->zpic->gpuNew = 1; c->zpic->cpuNew = 0; }
    // vertices: 16 bytes of zero, position, attributes
    B(0x78090000 | (u32)((k + 2) * 2 - 1)); B(1u << 25); B(0x22220000);
    B(1u << 25); B(0x11110000);
    for (i = 0; i < k; i++) { B(1u << 25 | (u32)(32 + i * 16)); B(0x11110000); }
    for (i = 0; i < k + 2; i++) { B(0x78490001); B(i); B(0); }
    B(0x784B0000); B(4);
    if (c->clear)
    {
        static const u8 at[6][2] = { { 0, 1 }, { 2, 1 }, { 2, 3 }, { 0, 1 }, { 2, 3 }, { 0, 3 } };
        float zv = (float)(c->clearZS >> 8) / 16777215.0f;
        xy[0] = (float)c->x0 - 0.5f; xy[1] = (float)c->y0 - 0.5f; xy[2] = (float)c->x1 - 0.5f; xy[3] = (float)c->y1 - 0.5f;
        d = g9_dyn(96, 64, &o);
        for (i = 0; i < 6; i++) { d[i * 4] = fbits(xy[at[i][0]]); d[i * 4 + 1] = fbits(xy[at[i][1]]); d[i * 4 + 2] = fbits(zv); d[i * 4 + 3] = fbits(1.0f); }
        B(0x78080003); B(G9_MOCS << 16 | 1u << 14 | 16); B(g9.va + G9_BATCH + o); B(0); B(96);
        B(0x7B000005); B(4); B(6); B(0); B(1); B(0); B(0);
        g9_mark(e);
        return;
    }
    B(0x780A0003); B(2u << 8 | G9_MOCS); B(g9.idxVa); B(0); B(MAX_TRIS * 12);
    {
        u32 size = c->vsize, first = g9.nidx, base = 0xFFFFFFFFu;
        for (i = 0; i <= ntri; i++)
        {
            u32 off[3], rem = 0xFFFFFFFFu;
            if (i < ntri)
            {
                for (k = 0; k < 3; k++) off[k] = (u32)((const u8*)tri[i].v[k] - g.vtx);
                rem = off[0] % size;
                if (off[1] % size != rem || off[2] % size != rem)
                {   // corners from different places: copied behind the others
                    u8* v = (u8*)gpu_vtx(size * 4);
                    if (!v) continue;
                    v += size - (u32)(v - g.vtx) % size;
                    for (k = 0; k < 3; k++) { memcpy(v + (u32)k * size, tri[i].v[k], size); off[k] = (u32)(v - g.vtx) + (u32)k * size; }
                    rem = 0;
                }
            }
            if (rem != base)
            {
                if (g9.nidx > first)
                {
                    B(0x78080003); B(G9_MOCS << 16 | 1u << 14 | size); B(g9.vtxVa + base); B(0); B(VTX_BYTES - base);
                    B(0x7B000005); B(4u | 1u << 8); B(g9.nidx - first); B(first); B(1); B(0); B(0);
                }
                first = g9.nidx; base = rem;
                if (i == ntri) break;
            }
            for (k = 0; k < 3; k++) g9.idx[g9.nidx++] = (off[k] - rem) / size;
        }
    }
    g9_mark(e);
}

static void g9_stop(const char* why)
{
    GPIC* p;
    OutputDebugStringA("d3d9: the graphics unit stopped, the processor draws from now on: "); OutputDebugStringA(why); OutputDebugStringA("\n");
    g9.on = g9.ready = 0; g9.dead = 1;
    for (p = g9.pics; p; p = p->next) g9_tocpu(p->pic);
}
static int g9_wide(const CMD* c, const TRI* t, int n)       // coordinates outside of what the hardware can draw
{
    int i, k;
    if (c->clear) return 0;
    for (i = 0; i < n; i++) for (k = 0; k < 3; k++) { const VTX* v = t[i].v[k]; if (!(v->x > -16000 && v->x < 16000 && v->y > -16000 && v->y < 16000 && v->rw > 0)) return 1; }
    return 0;
}
// Sends the batch. 0: it did not work, its part of the list has to be drawn again
static int g9_send(void)
{
    int r = g9.amd ? si_run() : g9_run();
    if (r) g9_stop("no answer");
    return !r;
}
// Draws the whole list. 0: nothing was done, the processor has to do it
static int g9_flush(void)
{
    int i, j, k, open = 0, first = 0;       // first: where the batch begins that is open
    for (i = 0; i < g.ntri || open; i = j)
    {
        if (i >= g.ntri) { open = 0; j = g9_send() ? i : first; continue; }      // the part that did not work is drawn again
        CMD* c = &g.cmd[g.tri[i].cmd]; EPROG* e;
        for (j = i + 1; j < g.ntri && g.tri[j].cmd == g.tri[i].cmd && j - i < 16384; j++) ;
        e = g9.on ? g9_ready(c) : NULL;
#ifdef G9_TEST
        if (G9_TEST) e = NULL;
#endif
        if (e && g9_wide(c, g.tri + i, j - i)) e = NULL;
        if (e)
        {
            if (open && (g9.n + 1200 + (u32)(j - i) * 12 > G9_BATCH / 4 - 4096 || g9.bt + 128 > 65536 || g9.dyn + 8192 > G9_DYN || g9.surf + 2048 > G9_SURF || g9.nidx + (u32)(j - i) * 3 > MAX_TRIS * 3))
            { open = 0; if (!g9_send()) { j = first; continue; } }
        }
        if (e)
        {
            for (k = 0; k < 16; k++) if ((e->k.have >> k) & 1)
            {   // a picture that the processor has changed: what is already in the batch still needs the old one, but then it was sent before
                g9_togpu((PICTURE*)c->samp[k].pic);
            }
            for (k = 0; k < 4; k++) if (c->rt[k].bits) g9_togpu(c->rt[k].pic);
            if (c->z && c->zpic->gp) g9_togpu(c->zpic); 
            if (!g9.on) { j = open ? first : i; open = 0; continue; }       // a picture could not be brought to the card
            if (!open) { if (g9.amd) si_begin(); else g9_begin(); open = 1; first = i; }
            if (g9.amd) si_draw(c, e, g.tri + i, j - i); else g9_draw(c, e, g.tri + i, j - i);
            continue;
        }
        if (open) { open = 0; if (!g9_send()) { j = first; continue; } }
        for (k = 0; k < 4; k++) g9_tocpu(c->rt[k].bits ? c->rt[k].pic : NULL);
        g9_tocpu(c->z ? c->zpic : NULL);
        if (!c->clear) for (k = 0; k < 16; k++) if (k < c->nstage || c->ps) g9_tocpu((PICTURE*)c->samp[k].pic);
        gpu_cpu(g.tri + i, j - i);
        g9.cpuParts++;
        for (k = 0; k < 4; k++) if (c->rt[k].bits) c->rt[k].pic->cpuNew = 1;
        if (c->z) c->zpic->cpuNew = 1;
    }
    return 1;
}
static int g9_init(void)                    // 1: started now
{
    static int tried; u8* m;
    if (tried) return 0;
    tried = 1;
    char off[] = "C:/WinApps/d3d9cpu.txt";
    while (off[0] < 'Z' && GetFileAttributesA(off) == 0xFFFFFFFFu) off[0]++;
    if (off[0] < 'Z') { OutputDebugStringA("d3d9: drawn by the processor (WinApps/d3d9cpu.txt)\n"); return 0; }
    if (JG_GpuOpen(1) != 1)
    {
        if (JG_GpuOpen(2) != 1) { OutputDebugStringA("d3d9: drawn by the processor (no supported graphics unit)\n"); return 0; }
        g9.amd = 1;
    }
    if (!(g9.mem = (u8*)JG_GpuAlloc(G9_BATCH + G9_DYN + G9_SURF + G9_CODE, &g9.va)) || !(m = (u8*)JG_GpuAlloc(VTX_BYTES + 65536, &g9.vtxVa)) || !(g9.idx = (u32*)JG_GpuAlloc(MAX_TRIS * 12 + 4096, &g9.idxVa)) || !(g9.prog = (EPROG*)mem_new(1024 * sizeof(EPROG))))
    { OutputDebugStringA("d3d9: no memory for the graphics unit\n"); return 0; }
    g9.b = (u32*)g9.mem; g9.vtx = m; g9.on = g9.ready = 1;
    mem_del(g.vtx); g.vtx = m;                  // vertices are prepared directly where the graphics unit reads them
    OutputDebugStringA(g9.amd ? "d3d9: drawn by the AMD graphics card\n" : "d3d9: drawn by the Intel graphics\n");
    return 1;
}
