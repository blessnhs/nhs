// Direct3D 9 for 32-bit programs of JG OS. Everything is calculated by the processor: vertex and pixel shaders
// are translated to SSE2 code (d3d9_shader.h), pixels are drawn by all cores (d3d9_draw.h).
#define RT32_IMPL
#include "rt32.h"
#include "d3d9_shader.h"
#include "d3d9_tex.h"
#include "d3d9_draw.h"
#include "d3d9_vertex.h"

API void* STD VirtualAlloc(void*, u32, u32, u32);
API u32   STD GetActiveProcessorCount(u32);
API u32   STD GetTickCount(void);
API void  STD Sleep(u32);
API void* STD GetDC(void*);
API int   STD ReleaseDC(void*, void*);
API BOOL  STD GetClientRect(void*, RECT*);
API int   STD GetSystemMetrics(int);
API int   STD StretchDIBits(void*, int, int, int, int, int, int, int, int, const void*, const void*, u32, u32);
API void* STD CreateCompatibleDC(void*);
API void* STD CreateDIBSection(void*, const void*, u32, void**, void*, u32);
API void* STD SelectObject(void*, void*);
API BOOL  STD DeleteDC(void*);
API BOOL  STD DeleteObject(void*);
API int   STD DirectDrawCreate(void*, void**, void*);

#define OK_      0
#define E_CALL   ((int)0x8876086C)          // D3DERR_INVALIDCALL
#define E_NOTAV  ((int)0x8876086A)
#define E_FOUND  ((int)0x88760866)
#define E_MEM    ((int)0x8007000E)
#define E_NOIF   ((int)0x80004002)

enum { K_D3D, K_DEVICE, K_SWAP, K_TEXTURE, K_VOLTEX, K_CUBE, K_VB, K_IB, K_SURF, K_VOLUME, K_DECL, K_VSH, K_PSH, K_BLOCK, K_QUERY, K_COUNT };

typedef struct OBJ OBJ;
typedef struct { u32 id[4]; u32 size; void* data; } PRIV;
struct OBJ {
    const void* const* vt;
    int   ref, iref;                // held by the program, held by the device
    int   kind;
    OBJ*  parent;                   // texture of a surface
    int   face, level;
    u32   fmt, usage, pool, fvf, prio, lod, autoFilter, ms;
    int   w, h, d, levels;
    PICTURE pic;                    // textures; plain surfaces use img[0][0]
    OBJ**  sub;                     // surfaces of the levels
    u8*   mem; u32 size;
    u32   used;                     // g.flushes + 1 of the pictures that wait for this object
    u8    dirtyMips, lockRO;
    void* dc; void* dib; void* dibBits; void* dibOld;
    ELEM  el[24]; int nel; u32 rhw; u8 raw[8 * 26]; int nraw;
    SHADER sh; u32* code; u32 ncode;
    struct BLK* blk;
    u32   qtype, qstart, qvalue;
    PRIV  priv;
};

typedef struct { OBJ* vb; u32 off, stride, freq; } STREAM;
typedef struct {                    // everything a state block can hold, all of it in 32-bit words
    u32    rs[212], ts[8][33], ss[20][14];
    OBJ*   tex[20];
    STREAM st[16];
    OBJ    *ib, *decl, *vs, *ps;
    u32    fvf;
    float  view[16], proj[16], texm[8][16], world[4][16];
    u32    vp[6]; RECT scissor;
    MATERIAL mat;
    LIGHT  light[8]; u32 lightOn[8];
    float  clip[6][4];
    float  vc[256][4], pc[224][4];
    int    vi[16][4], pi[16][4]; u32 vb[16], pb[16];
} STATE;
#define WORDS (sizeof(STATE) / 4)
typedef struct BLK { STATE s; u32 mask[(WORDS + 31) / 32]; } BLK;

typedef struct { u32 w, h, fmt, count, ms, msq, effect; void* hwnd; u32 windowed, autoZ, zfmt, flags, hz, interval; } PP;

static struct {
    OBJ   d3d, dev, swap;
    STATE s;
    BLK*  rec;
    OBJ   *back, *front, *zAuto, *rt[4], *z;
    PP    pp;
    void* hwnd; u32 cflags;
    int   dirty;                    // the next drawing needs a new CMD
    int   vsDirty;
    SHCTX* vctx;
    u8*   code; u32 codeUsed, codeSize;
    u32   *remap, *list, *clip; u32 remapSize, listSize;
    void  *dd, *prim; int modeW, modeH, modeFail;
    u32   frames, frameTick, frameTris;
    u32   gamma[384];
} D;

static const void* const* gs_vt[K_COUNT];

static void words_mark(const void* p, u32 bytes)
{
    u32 i = (u32)((const u32*)p - (const u32*)&D.rec->s), n = bytes / 4;
    for (; n; n--, i++) D.rec->mask[i >> 5] |= 1u << (i & 31);
}
// The state that a Set... function changes: the device or the block that is being recorded
#define SET(field) (*(__typeof__(&D.s.field))state_at(&D.s.field, sizeof(D.s.field)))
static void* state_at(void* p, u32 bytes)
{
    D.dirty = 1;
    if (!D.rec) return p;
    p = (u8*)&D.rec->s + ((u8*)p - (u8*)&D.s);
    words_mark(p, bytes);
    return p;
}

// ---------------------------------------------------------------------------------------------------------------
// Objects
// ---------------------------------------------------------------------------------------------------------------
static OBJ* obj_new(int kind) { OBJ* o = (OBJ*)mem_new(sizeof(OBJ)); if (o) { o->kind = kind; o->vt = gs_vt[kind]; o->ref = 1; } return o; }
static OBJ* top(OBJ* o) { return o && o->parent ? o->parent : o; }
// Before the program touches a picture: everything is drawn and the picture is in the memory of the program
static void obj_read(OBJ* o) { o = top(o); if (o && o->used == g.flushes + 1 && g.ntri) gpu_flush(); if (o && o->used) D.dirty = 1; if (o) g9_tocpu(&o->pic); }
static void obj_wait(OBJ* o) { obj_read(o); if (o) top(o)->pic.cpuNew = 1; }       // it will be changed
static void obj_use(OBJ* o) { o = top(o); if (o) o->used = g.flushes + 1; }
static void blk_refs(BLK* b, int by);
static void obj_kill(OBJ* o)
{
    int i;
    if (o->ref > 0 || o->iref > 0 || o == &D.d3d || o == &D.dev || o == &D.swap) return;
    if (o->kind == K_PSH && g.ntri) gpu_flush();
    if (o->used == g.flushes + 1 && g.ntri) gpu_flush();
    g9_free(&o->pic);
    D.dirty = 1;
    if (o->sub) { for (i = 0; i < 6 * MAX_LEVELS; i++) mem_del(o->sub[i]); mem_del(o->sub); }
    if (o->blk) { blk_refs(o->blk, -1); mem_del(o->blk); }
    if (o->dc) { DeleteDC(o->dc); DeleteObject(o->dib); }
    mem_del(o->mem); mem_del(o->code); mem_del(o->priv.data);
    o->vt = NULL;
    mem_del(o);
}
static void hold(OBJ* o) { o = top(o); if (o) o->iref++; }
static void drop(OBJ* o) { o = top(o); if (o) { o->iref--; obj_kill(o); } }
static void bind(OBJ** slot, OBJ* o) { OBJ* old = *slot; hold(o); *slot = o; drop(old); }

static int STD o_AddRef(OBJ* o) { o = top(o); return ++o->ref; }
static int STD o_Release(OBJ* o)
{
    o = top(o);
    int r = o->ref > 0 ? --o->ref : 0;
    if (!r) obj_kill(o);
    return r;
}
static const u32 gs_iid[K_COUNT] = { 0x81BDCBCA, 0xD0223B96, 0x794950F2, 0x85C31227, 0x2518526C, 0xFFF32F81, 0xB64BB1B5, 0x7C9DD65E, 0x0CFBAF3A, 0x24F416E6, 0xDD13C59C, 0xEFC5557E, 0x6D3BDBDC, 0xB07C4FE5, 0xD9771460 };
static int STD o_QI(OBJ* o, const u32* iid, void** out)
{
    if (!out || !iid) return E_CALL;
    *out = NULL;
    int tex = o->kind == K_TEXTURE || o->kind == K_VOLTEX || o->kind == K_CUBE;
    if (!(iid[0] == 0 && iid[3] == 0x46000000) && iid[0] != gs_iid[o->kind] && !(tex && (iid[0] == 0x580CA87E || iid[0] == 0x05EEC05D)) &&
        !((o->kind == K_VB || o->kind == K_IB || o->kind == K_SURF) && iid[0] == 0x05EEC05D)) return E_NOIF;
    o_AddRef(o); *out = o;
    return OK_;
}
static int STD o_GetDevice(OBJ* o, void** out) { (void)o; if (!out) return E_CALL; D.dev.ref++; *out = &D.dev; return OK_; }
static int STD o_SetPriv(OBJ* o, const u32* id, const void* p, u32 n, u32 fl)
{
    (void)fl;
    mem_del(o->priv.data); o->priv.data = NULL;
    if (!p || !(o->priv.data = mem_new(n))) return E_CALL;
    memcpy(o->priv.data, p, n); memcpy(o->priv.id, id, 16); o->priv.size = n;
    return OK_;
}
static int STD o_GetPriv(OBJ* o, const u32* id, void* p, u32* n)
{
    if (!n) return E_CALL;
    if (!o->priv.data || memcmp(o->priv.id, id, 16)) return E_FOUND;
    u32 have = *n; *n = o->priv.size;
    if (!p) return OK_;
    if (have < o->priv.size) return (int)0x887608FF;
    memcpy(p, o->priv.data, o->priv.size);
    return OK_;
}
static int STD o_FreePriv(OBJ* o, const u32* id) { (void)id; mem_del(o->priv.data); o->priv.data = NULL; return OK_; }
static u32 STD o_SetPrio(OBJ* o, u32 p) { u32 q = o->prio; o->prio = p; return q; }
static u32 STD o_GetPrio(OBJ* o) { return o->prio; }
static void STD o_PreLoad(OBJ* o) { (void)o; }
static u32 STD o_GetType(OBJ* o) { static const u8 t[K_COUNT] = { [K_SURF] = 1, [K_VOLUME] = 2, [K_TEXTURE] = 3, [K_VOLTEX] = 4, [K_CUBE] = 5, [K_VB] = 6, [K_IB] = 7 }; return t[o->kind]; }

// ---------------------------------------------------------------------------------------------------------------
// Pictures
// ---------------------------------------------------------------------------------------------------------------
static IMG* img_of(OBJ* s, int face, int level) { return s->parent ? &s->parent->pic.img[s->face][s->level] : &s->pic.img[face][level]; }

static int pic_alloc(OBJ* o, int kind)
{
    int f, l, faces = kind == 1 ? 6 : 1, rt = (o->usage & 3) != 0 || o->kind == K_SURF;
    u32 total = 0; int pass;
    o->pic.fmt = o->fmt; o->pic.kind = kind; o->pic.levels = o->levels;
    for (pass = 0; pass < 2; pass++)
    {
        for (total = 0, f = 0; f < faces; f++)
            for (l = 0; l < o->levels; l++)
            {
                IMG* m = &o->pic.img[f][l];
                m->w = o->w >> l ? o->w >> l : 1; m->h = o->h >> l ? o->h >> l : 1; m->d = kind == 2 ? (o->d >> l ? o->d >> l : 1) : 1;
                m->pitch = fmt_pitch(o->fmt, rt && !fmt_dxt(o->fmt) ? (m->w + 3) & ~3 : m->w);
                m->slice = m->pitch * fmt_rows(o->fmt, m->h);
                if (pass) m->bits = o->mem + total;
                total += (m->slice * (u32)m->d + (rt ? m->pitch : 0) + 31) & ~15u;
            }
        if (!pass && !(o->mem = (u8*)mem_new(total))) return 0;
    }
    o->size = total;
    g_texGen++;
    return 1;
}
static void mips_make(OBJ* o)           // every level from the one before, each pixel from four
{
    int f, l, x, y, k;
    o->dirtyMips = 0;
    if (fmt_dxt(o->fmt) || o->pic.kind == 2) return;
    u32 n = (u32)fmt_bytes(o->fmt);
    for (f = 0; f < (o->pic.kind == 1 ? 6 : 1); f++)
        for (l = 1; l < o->levels; l++)
        {
            const IMG* s = &o->pic.img[f][l - 1]; IMG* d = &o->pic.img[f][l];
            int sx = s->w > 1, sy = s->h > 1;
            for (y = 0; y < d->h; y++)
            {
                const u8* r0 = s->bits + (u32)(y << sy) * s->pitch, *r1 = r0 + (sy ? s->pitch : 0); u8* w = d->bits + (u32)y * d->pitch;
                if (o->fmt == F_ARGB || o->fmt == F_XRGB || o->fmt == F_ABGR || o->fmt == F_XBGR)
                    for (x = 0; x < d->w; x++, w += 4)
                    {
                        const u8 *a = r0 + (x << sx) * 4, *b = r1 + (x << sx) * 4; int q = sx * 4;
                        for (k = 0; k < 4; k++) w[k] = (u8)((a[k] + a[k + q] + b[k] + b[k + q] + 2) >> 2);
                    }
                else
                    for (x = 0; x < d->w; x++, w += n)
                    {
                        const u8 *a = r0 + (u32)(x << sx) * n, *b = r1 + (u32)(x << sx) * n; u32 q = sx ? n : 0; float c[4];
                        _mm_storeu_ps(c, _mm_mul_ps(_mm_add_ps(_mm_add_ps(px_getf(o->fmt, a), px_getf(o->fmt, a + q)), _mm_add_ps(px_getf(o->fmt, b), px_getf(o->fmt, b + q))), _mm_set1_ps(0.25f)));
                        px_put(o->fmt, w, c);
                    }
            }
        }
    g_texGen++;
}
static int max_levels(int w, int h, int d) { int n = 1, m = w > h ? w : h; if (d > m) m = d; while (m > 1 && n < MAX_LEVELS) { m >>= 1; n++; } return n; }

static int make_texture(int kind, int pk, int w, int h, int d, u32 levels, u32 usage, u32 fmt, u32 pool, OBJ** out)
{
    OBJ* o;
    int m = max_levels(w, h, pk == 2 ? d : 1);
    if (!out) return E_CALL;
    *out = NULL;
    if (w < 1 || h < 1 || d < 1 || w > 4096 || h > 4096 || (!fmt_bytes(fmt) && !fmt_dxt(fmt))) { log_hex("d3d9: texture format ", fmt); return E_CALL; }
    if (!(o = obj_new(kind))) return E_MEM;
    if ((usage & 0x400) && fmt_dxt(fmt)) { usage &= ~0x400u; levels = 1; }
    o->w = w; o->h = h; o->d = d; o->fmt = fmt; o->usage = usage; o->pool = pool; o->autoFilter = 2;
    o->levels = (!levels || (int)levels > m || (usage & 0x400)) ? m : (int)levels;
    o->sub = (OBJ**)mem_new(6 * MAX_LEVELS * sizeof(OBJ*));
    if (!o->sub || !pic_alloc(o, pk)) { o->ref = 0; obj_kill(o); return E_MEM; }
    *out = o;
    return OK_;
}
static OBJ* sub_of(OBJ* o, int face, int level)
{
    int i = face * MAX_LEVELS + level;
    if (face < 0 || face > 5 || level < 0 || level >= o->levels) return NULL;
    if (!o->sub[i])
    {
        OBJ* s = (OBJ*)mem_new(sizeof(OBJ));
        const IMG* m = &o->pic.img[face][level];
        if (!s) return NULL;
        s->kind = o->kind == K_VOLTEX ? K_VOLUME : K_SURF; s->vt = gs_vt[s->kind];
        s->parent = o; s->face = face; s->level = level; s->w = m->w; s->h = m->h; s->d = m->d; s->fmt = o->fmt; s->usage = o->usage & 3; s->pool = o->pool;
        o->sub[i] = s;
    }
    return o->sub[i];
}
static OBJ* make_surface(int w, int h, u32 fmt, u32 usage, u32 pool)
{
    OBJ* o;
    if (w < 1 || h < 1 || w > 4096 || h > 4096 || (!fmt_bytes(fmt) && !fmt_dxt(fmt))) return NULL;
    if (!(o = obj_new(K_SURF))) return NULL;
    o->w = w; o->h = h; o->d = 1; o->levels = 1; o->fmt = fmt; o->usage = usage; o->pool = pool;
    if (!pic_alloc(o, 0)) { o->ref = 0; obj_kill(o); return NULL; }
    return o;
}

// Depth is always kept as 24 bits and 8 bits stencil, whatever the program asked for
static OBJ* make_depth(int w, int h, u32 f) { OBJ* s = fmt_depth(f) ? make_surface(w, h, F_D24S8, 2, 0) : NULL; if (s) s->fmt = f; return s; }

typedef struct { int pitch; void* bits; } LOCKED;
static int img_lock(OBJ* o, IMG* m, LOCKED* l, const RECT* r, u32 fl)
{
    if (!l) return E_CALL;
    top(o)->lockRO = (fl & 0x10) != 0;
    if (fl & 0x10) obj_read(o); else obj_wait(o);
    if (!(fl & 0x10)) { g_texGen++; if (top(o)->usage & 0x400) top(o)->dirtyMips = 1; }
    l->pitch = (int)m->pitch; l->bits = m->bits;
    if (r)
    {
        if (r->l < 0 || r->t < 0 || r->r > ((m->w + 3) & ~3) || r->b > ((m->h + 3) & ~3)) return E_CALL;
        l->bits = m->bits + (fmt_dxt(o->fmt) ? (u32)(r->t / 4) * m->pitch + (u32)(r->l / 4 * fmt_block(o->fmt)) : (u32)r->t * m->pitch + (u32)(r->l * fmt_bytes(o->fmt)));
    }
    return OK_;
}
static void surf_desc(const OBJ* o, const IMG* m, u32* p)
{
    p[0] = o->fmt; p[1] = 1; p[2] = o->usage; p[3] = o->pool; p[4] = 0; p[5] = 0; p[6] = (u32)m->w; p[7] = (u32)m->h;
}

static u32 STD t_SetLOD(OBJ* o, u32 n) { u32 q = o->lod; obj_wait(o); o->lod = (int)n < o->levels ? n : (u32)o->levels - 1; D.dirty = 1; return q; }
static u32 STD t_GetLOD(OBJ* o) { return o->lod; }
static u32 STD t_Levels(OBJ* o) { return (o->usage & 0x400) ? 1 : (u32)o->levels; }
static int STD t_SetAuto(OBJ* o, u32 f) { o->autoFilter = f; return OK_; }
static u32 STD t_GetAuto(OBJ* o) { return o->autoFilter; }
static void STD t_GenMips(OBJ* o) { obj_wait(o); mips_make(o); }
static int STD t_Desc(OBJ* o, u32 l, u32* p) { if ((int)l >= o->levels || !p) return E_CALL; surf_desc(o, &o->pic.img[0][l], p); return OK_; }
static int STD t_Surface(OBJ* o, u32 l, OBJ** out) { if (!out) return E_CALL; *out = sub_of(o, 0, (int)l); if (!*out) return E_CALL; o->ref++; return OK_; }
static int STD t_Lock(OBJ* o, u32 l, LOCKED* p, const RECT* r, u32 fl) { return (int)l < o->levels ? img_lock(o, &o->pic.img[0][l], p, r, fl) : E_CALL; }
static int img_unlock(OBJ* o) { o = top(o); if (!o->lockRO && !o->pic.gpuNew) o->pic.cpuNew = 1; g_texGen++; return OK_; }
static int STD t_Unlock(OBJ* o, u32 l) { (void)l; return img_unlock(o); }
static int STD t_Dirty(OBJ* o, const RECT* r) { (void)o; (void)r; return OK_; }
static int STD c_Surface(OBJ* o, u32 f, u32 l, OBJ** out) { if (!out) return E_CALL; *out = sub_of(o, (int)f, (int)l); if (!*out) return E_CALL; o->ref++; return OK_; }
static int STD c_Lock(OBJ* o, u32 f, u32 l, LOCKED* p, const RECT* r, u32 fl) { return ((int)l < o->levels && f < 6) ? img_lock(o, &o->pic.img[f][l], p, r, fl) : E_CALL; }
static int STD c_Unlock(OBJ* o, u32 f, u32 l) { (void)f; return t_Unlock(o, l); }
static int STD c_Dirty(OBJ* o, u32 f, const RECT* r) { (void)o; (void)f; (void)r; return OK_; }
static int vol_desc(OBJ* o, int l, u32* p) { const IMG* m = &o->pic.img[0][l]; p[0] = o->fmt; p[1] = 2; p[2] = o->usage; p[3] = o->pool; p[4] = (u32)m->w; p[5] = (u32)m->h; p[6] = (u32)m->d; return OK_; }
static int vol_lock(OBJ* o, int l, u32* p, const u32* b, u32 fl)
{
    LOCKED k; IMG* m = &o->pic.img[0][l];
    if (!p || img_lock(o, m, &k, NULL, fl)) return E_CALL;
    p[0] = m->pitch; p[1] = m->slice; p[2] = (u32)k.bits;
    if (b) p[2] += b[4] * m->slice + (fmt_dxt(o->fmt) ? b[1] / 4 * m->pitch + b[0] / 4 * (u32)fmt_block(o->fmt) : b[1] * m->pitch + b[0] * (u32)fmt_bytes(o->fmt));
    return OK_;
}
static int STD v_Desc(OBJ* o, u32 l, u32* p) { return (int)l < o->levels && p ? vol_desc(o, (int)l, p) : E_CALL; }
static int STD v_Lock(OBJ* o, u32 l, u32* p, const u32* b, u32 fl) { return (int)l < o->levels ? vol_lock(o, (int)l, p, b, fl) : E_CALL; }
static int STD vv_Desc(OBJ* o, u32* p) { return p ? vol_desc(o->parent, o->level, p) : E_CALL; }
static int STD vv_Lock(OBJ* o, u32* p, const u32* b, u32 fl) { return vol_lock(o->parent, o->level, p, b, fl); }
static int STD vv_Unlock(OBJ* o) { return img_unlock(o); }

static int STD s_Container(OBJ* o, const u32* iid, void** out) { if (!out) return E_CALL; *out = NULL; if (!o->parent) return o_GetDevice(o, out); return o_QI(o->parent, iid, out); }
static int STD s_Desc(OBJ* o, u32* p) { if (!p) return E_CALL; surf_desc(o, img_of(o, 0, 0), p); p[4] = o->ms; return OK_; }
static int STD s_Lock(OBJ* o, LOCKED* p, const RECT* r, u32 fl) { return img_lock(o, img_of(o, 0, 0), p, r, fl); }
static int STD s_Unlock(OBJ* o) { return img_unlock(o); }
static int s_dib(OBJ* o, int put)
{
    IMG* m = img_of(o, 0, 0); int y, bp = fmt_bytes(o->fmt);
    u32 row = ((u32)(m->w * bp) + 3) & ~3u;
    for (y = 0; y < m->h; y++)
        if (put) memcpy(m->bits + (u32)y * m->pitch, (u8*)o->dibBits + (u32)y * row, (u32)(m->w * bp)); else memcpy((u8*)o->dibBits + (u32)y * row, m->bits + (u32)y * m->pitch, (u32)(m->w * bp));
    return OK_;
}
static int STD s_GetDC(OBJ* o, void** dc)
{
    IMG* m = img_of(o, 0, 0);
    u32 bi[13] = { 40, (u32)m->w, (u32)-m->h, 1u | (u32)fmt_bytes(o->fmt) << 19, 0 };
    if (!dc || (o->fmt != F_ARGB && o->fmt != F_XRGB && o->fmt != F_565 && o->fmt != F_X555 && o->fmt != F_R8G8B8)) return E_CALL;
    obj_wait(o);
    if (o->fmt == F_565) { bi[4] = 3; bi[10] = 0xF800; bi[11] = 0x7E0; bi[12] = 0x1F; }
    if (!o->dc)
    {
        o->dc = CreateCompatibleDC(NULL);
        o->dib = CreateDIBSection(o->dc, bi, 0, &o->dibBits, NULL, 0);
        if (!o->dc || !o->dib || !o->dibBits) return E_CALL;
        SelectObject(o->dc, o->dib);
    }
    s_dib(o, 0);
    *dc = o->dc;
    return OK_;
}
static int STD s_ReleaseDC(OBJ* o, void* dc) { (void)dc; if (o->dc) { obj_wait(o); s_dib(o, 1); } g_texGen++; return OK_; }

// Copies a rectangle; other sizes are scaled, other formats converted
static int img_copy(OBJ* s, const IMG* a, RECT sr, OBJ* d, const IMG* b, RECT dr, int linear)
{
    int w = dr.r - dr.l, h = dr.b - dr.t, sw = sr.r - sr.l, sh = sr.b - sr.t, x, y;
    if (w <= 0 || h <= 0 || sw <= 0 || sh <= 0) return OK_;
    if (dr.l < 0 || dr.t < 0 || dr.r > ((b->w + 3) & ~3) || dr.b > ((b->h + 3) & ~3) || sr.l < 0 || sr.t < 0 || sr.r > ((a->w + 3) & ~3) || sr.b > ((a->h + 3) & ~3)) return E_CALL;
    obj_read(s); obj_wait(d);
    int same = s->fmt == d->fmt || (fmt_depth(s->fmt) && fmt_depth(d->fmt)) || ((s->fmt == F_ARGB || s->fmt == F_XRGB) && (d->fmt == F_ARGB || d->fmt == F_XRGB));
    if (same && w == sw && h == sh)
    {
        int bl = fmt_dxt(s->fmt); u32 n = fmt_depth(s->fmt) ? (u32)w * 4 : bl ? (u32)((w + 3) / 4 * fmt_block(s->fmt)) : (u32)(w * fmt_bytes(s->fmt));
        const u8* p = a->bits + (bl ? (u32)(sr.t / 4) * a->pitch + (u32)(sr.l / 4 * fmt_block(s->fmt)) : (u32)sr.t * a->pitch + (u32)(sr.l * fmt_bytes(s->fmt)));
        u8* q = b->bits + (bl ? (u32)(dr.t / 4) * b->pitch + (u32)(dr.l / 4 * fmt_block(s->fmt)) : (u32)dr.t * b->pitch + (u32)(dr.l * fmt_bytes(s->fmt)));
        for (y = bl ? (h + 3) / 4 : h; y; y--, p += a->pitch, q += b->pitch) memcpy(q, p, n);
    }
    else
    {
        if (fmt_dxt(d->fmt) || fmt_depth(d->fmt) || fmt_depth(s->fmt)) return E_CALL;
        PICTURE pc; SAMPLER sm; TEXTHREAD th = { &sm, g.w[0]->cache };
        memset(&pc, 0, sizeof(pc)); memset(&sm, 0, sizeof(sm));
        pc.fmt = s->fmt; pc.levels = 1; pc.img[0][0] = *a; pc.img[0][0].d = 1;
        sm.pic = &pc; sm.addr[0] = sm.addr[1] = sm.addr[2] = 3; sm.wide = fmt_wide(s->fmt); sm.block = fmt_dxt(s->fmt) ? fmt_block(s->fmt) : 0;
        int bp = fmt_bytes(d->fmt);
        if (w == sw && h == sh) linear = 0;
        g_texGen++;
        for (y = 0; y < h; y++)
        {
            float v = ((float)sr.t + ((float)y + 0.5f) * (float)sh / (float)h) / (float)a->h; u8* q = b->bits + (u32)(dr.t + y) * b->pitch + (u32)(dr.l * bp);
            for (x = 0; x < w; x++, q += bp)
            {
                float c[4];
                _mm_storeu_ps(c, tex_level(&th, &sm, &pc.img[0][0], ((float)sr.l + ((float)x + 0.5f) * (float)sw / (float)w) / (float)a->w, v, 0, linear));
                px_put(d->fmt, q, c);
            }
        }
    }
    g_texGen++;
    if (top(d)->usage & 0x400) top(d)->dirtyMips = 1;
    return OK_;
}
static RECT rect_of(const RECT* r, const IMG* m) { RECT q = { 0, 0, m->w, m->h }; return r ? *r : q; }

// ---------------------------------------------------------------------------------------------------------------
// Buffers, declarations, shaders, state blocks, queries
// ---------------------------------------------------------------------------------------------------------------
static int STD b_Lock(OBJ* o, u32 off, u32 n, void** out, u32 fl) { (void)n; (void)fl; if (!out || off > o->size) return E_CALL; *out = o->mem + off; return OK_; }
static int STD b_Unlock(OBJ* o) { (void)o; return OK_; }
static int STD vb_Desc(OBJ* o, u32* p) { p[0] = 100; p[1] = 6; p[2] = o->usage; p[3] = o->pool; p[4] = o->size; p[5] = o->fvf; return OK_; }
static int STD ib_Desc(OBJ* o, u32* p) { p[0] = o->fmt; p[1] = 7; p[2] = o->usage; p[3] = o->pool; p[4] = o->size; return OK_; }

static int STD de_Get(OBJ* o, void* p, u32* n) { if (!n) return E_CALL; *n = (u32)o->nraw; if (p) memcpy(p, o->raw, (u32)o->nraw * 8); return OK_; }
static int STD sh_Get(OBJ* o, void* p, u32* n) { if (!n) return E_CALL; if (p) memcpy(p, o->code, o->ncode * 4); *n = o->ncode * 4; return OK_; }

#define OBJ_FIELDS 40
static OBJ** blk_field(STATE* s, int i)
{
    if (i < 20) return &s->tex[i];
    if (i < 36) return &s->st[i - 20].vb;
    return i == 36 ? &s->ib : i == 37 ? &s->decl : i == 38 ? &s->vs : &s->ps;
}
static int blk_has(BLK* b, const void* p) { u32 i = (u32)((const u32*)p - (const u32*)&b->s); return (b->mask[i >> 5] >> (i & 31)) & 1; }
static void blk_refs(BLK* b, int by)
{
    int i;
    for (i = 0; i < OBJ_FIELDS; i++) { OBJ** f = blk_field(&b->s, i); if (*f && blk_has(b, f)) { if (by > 0) hold(*f); else { OBJ* o = *f; *f = NULL; drop(o); } } }
}
static int STD bl_Capture(OBJ* o)
{
    u32 i; BLK* b = o->blk; const u32* s = (const u32*)&D.s; u32* d = (u32*)&b->s;
    blk_refs(b, -1);
    for (i = 0; i < WORDS; i++) if ((b->mask[i >> 5] >> (i & 31)) & 1) d[i] = s[i];
    blk_refs(b, 1);
    return OK_;
}
static int STD bl_Apply(OBJ* o)
{
    u32 i; BLK* b = o->blk; const u32* s = (const u32*)&b->s; u32* d = (u32*)&D.s;
    for (i = 0; i < OBJ_FIELDS; i++) { OBJ** f = blk_field(&b->s, (int)i); if (blk_has(b, f)) bind(blk_field(&D.s, (int)i), *f); }
    for (i = 0; i < WORDS; i++) if ((b->mask[i >> 5] >> (i & 31)) & 1) d[i] = s[i];
    D.dirty = D.vsDirty = 1;
    return OK_;
}

static u32 STD q_Type(OBJ* o) { return o->qtype; }
static u32 STD q_Size(OBJ* o) { return o->qtype == 11 ? 16 : 4; }
static int STD q_Issue(OBJ* o, u32 fl)
{
    if (o->qtype == 9) { gpu_flush(); D.dirty = 1; if (fl & 2) o->qstart = g.visible; if (fl & 1) o->qvalue = g.visible - o->qstart; }
    else if (fl & 1) o->qvalue = GetTickCount();
    return OK_;
}
static int STD q_Data(OBJ* o, u32* p, u32 n, u32 fl)
{
    (void)fl;
    u32 v[4] = { 0, 0, 0, 0 };
    if (o->qtype == 9) v[0] = o->qvalue;
    else if (o->qtype == 8) v[0] = 1;                                   // event: done
    else if (o->qtype == 10) { v[0] = o->qvalue; n = n > 8 ? 8 : n; }    // time stamp in milliseconds
    else if (o->qtype == 12) v[0] = 1000;
    if (p && n) memcpy(p, v, n < 16 ? n : 16);
    return OK_;
}

// ---------------------------------------------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------------------------------------------
static float as_f(u32 v) { union { u32 u; float f; } x = { v }; return x.f; }

static void target_of(OBJ* o, TARGET* t)
{
    memset(t, 0, sizeof(*t));
    if (!o) return;
    const IMG* m = img_of(o, 0, 0);
    t->bits = m->bits; t->pitch = m->pitch; t->fmt = o->fmt; t->w = m->w; t->h = m->h;
    t->pic = &top(o)->pic; t->face = o->parent ? o->face : 0; t->level = o->parent ? o->level : 0;
    obj_use(o);
    if (top(o)->usage & 0x400) top(o)->dirtyMips = 1;
}
static CMD* cmd_new(void)
{
    CMD* c;
    int i;
    if (g.ncmd >= MAX_CMDS || g.ntri > MAX_TRIS - 4) gpu_flush();
    c = &g.cmd[g.ncmd++];
    c->clear = 0; c->quiet = 0;
    for (i = 0; i < 4; i++) target_of(D.rt[i], &c->rt[i]);
    c->z = NULL; c->zpitch = 0; c->zpic = NULL;
    if (D.z) { const IMG* m = img_of(D.z, 0, 0); if (m->w >= c->rt[0].w && m->h >= c->rt[0].h) { c->z = m->bits; c->zpitch = m->pitch; c->zpic = &top(D.z)->pic; } obj_use(D.z); }
    c->x0 = (int)D.s.vp[0]; c->y0 = (int)D.s.vp[1]; c->x1 = c->x0 + (int)D.s.vp[2]; c->y1 = c->y0 + (int)D.s.vp[3];
    if (D.s.rs[174])
    {
        const RECT* r = &D.s.scissor;
        if (r->l > c->x0) c->x0 = r->l;
        if (r->t > c->y0) c->y0 = r->t;
        if (r->r < c->x1) c->x1 = r->r;
        if (r->b < c->y1) c->y1 = r->b;
    }
    if (c->x0 < 0) c->x0 = 0;
    if (c->y0 < 0) c->y0 = 0;
    if (c->x1 > c->rt[0].w) c->x1 = c->rt[0].w;
    if (c->y1 > c->rt[0].h) c->y1 = c->rt[0].h;
    return c;
}
static int sampler_set(SAMPLER* s, int i)
{
    OBJ* t = D.s.tex[i]; const u32* v = D.s.ss[i];
    memset(s, 0, sizeof(*s));
    if (!t) return 0;
    if (t->dirtyMips) { obj_wait(t); mips_make(t); }
    obj_use(t);
    s->pic = &t->pic;
    s->addr[0] = v[1]; s->addr[1] = v[2]; s->addr[2] = v[3]; s->border = v[4];
    s->mag = (int)v[5]; s->min = (int)v[6]; s->mip = (int)v[7]; s->bias = as_f(v[8]); s->aniso = (int)v[10];
    s->last = t->levels - 1;
    s->top = (int)(v[9] > t->lod ? v[9] : t->lod);
    if (s->top > s->last) s->top = s->last;
    s->wide = fmt_wide(t->fmt); s->block = fmt_dxt(t->fmt) ? fmt_block(t->fmt) : 0; s->srgb = v[11] != 0;
    s->proj = (D.s.ts[i & 7][24] & 256) != 0;
    return 1;
}

static VERTS gs_v;

// Prepares CMD and VERTS for the current state. Returns 0 if nothing can be drawn
static int draw_begin(const ELEM* el, int nel, int rhw)
{
    const STATE* s = &D.s; const u32* rs = s->rs;
    VERTS* v = &gs_v;
    int i, k, n = 0;
    SHADER* vs = (!rhw && s->vs) ? &s->vs->sh : NULL; SHADER* ps = s->ps ? &s->ps->sh : NULL;
    if (!D.rt[0]) return 0;
    if (g.ncmd == 0) D.dirty = 1;
    if (v->el != el || v->nel != nel || v->vs != vs || v->rhw != rhw) D.dirty = 1;
    if (!D.dirty) return g.cmd[g.ncmd - 1].x0 < g.cmd[g.ncmd - 1].x1;
    CMD* c = cmd_new();
    D.dirty = 0;
    c->ps = ps;
    c->flat = 0;
    u32 used = 0;                                       // texture coordinates
    int col0 = 1, col1 = 0;
    if (ps)
    {
        col0 = ps->inputs & 1; col1 = (ps->inputs >> 1) & 1; used = (ps->inputs >> 8) & 255;
        for (i = 0; i < 16; i++) if ((ps->samplers >> i) & 1) sampler_set(&c->samp[i], i); else c->samp[i].pic = NULL;
        memcpy(c->c, s->pc, sizeof(c->c));
        for (i = 0; i < ps->defCount; i++) if (ps->def[i].reg < 32) memcpy(c->c[ps->def[i].reg], ps->def[i].v, 16);
        c->nstage = 0;
    }
    else
    {
        for (i = 0; i < 8; i++)
        {
            const u32* t = s->ts[i]; STAGE* g3 = &c->stage[i];
            if (t[1] <= 1) break;
            g3->op[0] = (u8)t[1]; g3->op[1] = (u8)t[4];
            g3->arg[0][0] = (u8)t[26]; g3->arg[0][1] = (u8)t[2]; g3->arg[0][2] = (u8)t[3];
            g3->arg[1][0] = (u8)t[27]; g3->arg[1][1] = (u8)t[5]; g3->arg[1][2] = (u8)t[6];
            g3->result = (u8)t[28];
            for (k = 0; k < 4; k++) g3->constant[k] = (float)((t[32] >> (k == 3 ? 24 : 16 - 8 * k)) & 255) / 255.0f;
            if (sampler_set(&c->samp[i], i)) used |= 1u << i;
            for (k = 0; k < 3; k++) { if ((t[2 + k] & 15) == 4 && k < 2) col1 = 1; if (((k < 2 ? t[5 + k] : t[26]) & 15) == 4) col1 = 1; }
        }
        c->nstage = i;
        if (rs[29]) col1 = 1;
    }
    for (i = 0; i < 8; i++)
    {
        float* m = (float*)&c->bem[i * 6];
        for (k = 0; k < 4; k++) m[k] = as_f(s->ts[i][7 + k]);
        m[4] = as_f(s->ts[i][22]); m[5] = as_f(s->ts[i][23]);
    }
    for (k = 0; k < 4; k++)
    {
        int sh = k == 3 ? 24 : 16 - 8 * k;
        c->tfactor[k] = (float)((rs[60] >> sh) & 255) / 255.0f; c->factor[k] = (float)((rs[193] >> sh) & 255) / 255.0f;
        if (k < 3) c->fogColor[k] = (float)((rs[34] >> sh) & 255) / 255.0f;
    }
    // attributes that have to reach the pixels
    u32 have = vs ? vs->outputs : 0xFFFFFFFFu;
#define ATTR(target, source) { if (rs[9] == 1 && (target) < R_IN + 2) c->flat |= 1u << n; c->areg[n] = (u8)(target); v->asrc[n++] = (u8)(source); }
    if (col0 && (have & 1)) ATTR(R_IN, R_OUT + 4)
    if (col1 && (have & 2)) ATTR(R_IN + 1, R_OUT + 5)
    for (i = 0; i < 8 && n < MAX_ATTR - 1; i++) if (((used >> i) & 1) && ((have >> (8 + i)) & 1)) ATTR(R_TEX + i, R_OUT + 8 + i)
    c->fog = rs[28] != 0; c->fogTable = 0;
    if (c->fog)
    {
        int persp = vs || rhw || s->proj[3] != 0 || s->proj[7] != 0 || s->proj[11] != 0 || s->proj[15] != 1;
        if (rs[35]) c->fogTable = (u8)(rs[35] + (persp ? 4 : 0));
        else { c->areg[n] = 255; v->asrc[n++] = 255; }
        c->fogStart = as_f(rs[36]); c->fogEnd = as_f(rs[37]); c->fogDensity = as_f(rs[38]);
    }
    c->nattr = n;
    c->specular = !ps && rs[29];
    c->zfunc = (rs[7] && c->z) ? (u8)rs[23] : 0; c->zwrite = c->zfunc && rs[14];
    if (c->zfunc == 8 && !c->zwrite) c->zfunc = 0;
    c->bias = as_f(rs[195]); c->slope = as_f(rs[175]);
    c->afunc = (rs[15] && rs[25] != 8) ? (u8)rs[25] : 0; c->aref = (float)(rs[24] & 255) / 255.0f;
    c->stencil = rs[52] && c->z; c->twoSided = rs[185] != 0; c->sref = (u8)rs[57]; c->smask = (u8)rs[58]; c->swmask = (u8)rs[59];
    c->st[0].fail = (u8)rs[53]; c->st[0].zfail = (u8)rs[54]; c->st[0].pass = (u8)rs[55]; c->st[0].func = (u8)rs[56];
    c->st[1].fail = (u8)rs[186]; c->st[1].zfail = (u8)rs[187]; c->st[1].pass = (u8)rs[188]; c->st[1].func = (u8)rs[189];
    c->blend = rs[27] != 0; c->src = (u8)rs[19]; c->dst = (u8)rs[20]; c->bop = (u8)rs[171];
    if (c->src == 12) { c->src = 5; c->dst = 6; }
    if (c->src == 13) { c->src = 6; c->dst = 5; }
    if (rs[206]) { c->asrc = (u8)rs[207]; c->adst = (u8)rs[208]; c->abop = (u8)rs[209]; } else { c->asrc = c->src; c->adst = c->dst; c->abop = c->bop; }
    if (c->blend && c->src == 2 && c->dst == 1 && c->bop == 1 && c->asrc == 2 && c->adst == 1) c->blend = 0;
    c->srgb = rs[194] != 0;
    c->wmask[0] = rs[168] & 15; c->wmask[1] = rs[190] & 15; c->wmask[2] = rs[191] & 15; c->wmask[3] = rs[192] & 15;

    // vertices
    v->el = el; v->nel = nel; v->vs = vs; v->rhw = rhw; v->ctx = D.vctx; v->nattr = n;
    v->rs = rs; v->ts = s->ts; v->light = s->light;
    static u8 on[8];
    for (i = 0; i < 8; i++) on[i] = s->lightOn[i] != 0;
    v->lightOn = on; v->mat = s->mat;
    v->size = (int)(32 + (n + 1) * 16); c->vsize = (u32)v->size;
    v->needPS = !vs || ((vs->outputs >> 17) & 1); v->psize = as_f(rs[154]);
    v->vx = (float)s->vp[0]; v->vy = (float)s->vp[1]; v->vw = (float)s->vp[2]; v->vh = (float)s->vp[3]; v->z0 = as_f(s->vp[4]); v->z1 = as_f(s->vp[5]);
    if (vs)
    {
        memcpy(D.vctx->c, s->vc, sizeof(s->vc));
        for (i = 0; i < vs->defCount; i++) if (vs->def[i].reg < 256) memcpy(D.vctx->c[vs->def[i].reg], vs->def[i].v, 16);
    }
    else { memcpy(v->world, s->world, sizeof(v->world)); memcpy(v->view, s->view, 64); memcpy(v->proj, s->proj, 64); memcpy(v->tex, s->texm, sizeof(v->tex)); }
    v->nplane = 0;
    if (rs[152] && !rhw)
    {
        float vp[16], inv[16];
        m_mul(vp, s->view, s->proj);
        if (vs || m_inv(inv, vp) != 0)
            for (i = 0; i < 6; i++) if ((rs[152] >> i) & 1)
            {
                float* o = v->plane[v->nplane++]; const float* q = s->clip[i];
                if (vs) memcpy(o, q, 16);
                else for (k = 0; k < 4; k++) o[k] = inv[k * 4] * q[0] + inv[k * 4 + 1] * q[1] + inv[k * 4 + 2] * q[2] + inv[k * 4 + 3] * q[3];
            }
    }
    return c->x0 < c->x1 && c->y0 < c->y1;
}

static u32 prim_verts(int t, u32 n) { return t == 1 ? n : t == 2 ? n * 2 : t == 3 ? n + 1 : t == 4 ? n * 3 : n + 2; }

// idx: numbers of the vertices or NULL; first: added to all of them
static int draw(int type, u32 count, const void* idx, int idx32, int first, const ELEM* el, int nel, int rhw, const SRCBUF* buf)
{
    u32 n = prim_verts(type, count), i, lo = 0xFFFFFFFFu, hi = 0, used = 0;
    if (!count || type < 1 || type > 6) return E_CALL;
    if (type == 4 && count > 16384)         // big meshes in parts
    {
        u32 at;
        for (at = 0; at < count; at += 16384)
            draw(4, count - at > 16384 ? 16384 : count - at, idx ? (const u8*)idx + at * (idx32 ? 12 : 6) : NULL, idx32, first + (idx ? 0 : (int)(at * 3)), el, nel, rhw, buf);
        return OK_;
    }
    if (g.used + n * 240 > VTX_BYTES || g.ntri + (int)count * 2 > MAX_TRIS) { gpu_flush(); D.dirty = 1; }
    if (!draw_begin(el, nel, rhw)) return OK_;
    memcpy(gs_v.buf, buf, sizeof(gs_v.buf));
    if (n > D.listSize) { mem_del(D.list); mem_del(D.clip); D.listSize = n + 4096; D.list = (u32*)mem_new(D.listSize * 8); D.clip = (u32*)mem_new(D.listSize * 4); if (!D.list || !D.clip) { D.listSize = 0; return E_MEM; } }
    u32 *id = D.list, *in = D.list + D.listSize;
    if (idx)
    {
        for (i = 0; i < n; i++) { u32 k = idx32 ? ((const u32*)idx)[i] : ((const u16*)idx)[i]; in[i] = k; if (k < lo) lo = k; if (k > hi) hi = k; }
        if (hi - lo >= D.remapSize) { mem_del(D.remap); D.remapSize = hi - lo + 4096; D.remap = (u32*)mem_new(D.remapSize * 4); if (!D.remap) { D.remapSize = 0; return E_MEM; } }
        for (i = 0; i < n; i++) D.remap[in[i] - lo] = 0;
        for (i = 0; i < n; i++)
        {
            u32* r = &D.remap[in[i] - lo];
            if (!*r) { id[used++] = in[i] + (u32)first; *r = used; }
            in[i] = *r - 1;
        }
    }
    else { for (i = 0; i < n; i++) { id[i] = (u32)first + i; in[i] = i; } used = n; }
    VTX* b = run_vertices(&gs_v, id, (int)used, D.clip);
    const u32* cl = D.clip; const VERTS* v = &gs_v;
    int cull = (int)D.s.rs[22];
    if (!b) return OK_;
    switch (type)
    {
        case 1:
        {
            u32 tm = 0; const CMD* c = &g.cmd[g.ncmd - 1];
            if (D.s.rs[156]) for (i = 0; i < (u32)c->nattr; i++) if (c->areg[i] >= R_TEX && c->areg[i] < R_TEX + 8) tm |= 1u << i;
            float mn = as_f(D.s.rs[155]);
            for (i = 0; i < n; i++)
            {
                const VTX* q = (const VTX*)((const u8*)b + in[i] * (u32)v->size);
                float z = v->needPS ? q->a[v->nattr][0] : v->psize;
                if (z < mn) z = mn;
                if (z < 1) z = 1;
                if (!(cl[in[i]] & 0x80000007u)) emit_quad(v, q, q, z * 0.5f, 1, tm);
            }
            break;
        }
        case 2: case 3:
            for (i = 0; i < count; i++)
            {
                u32 p = in[type == 2 ? i * 2 : i], q = in[(type == 2 ? i * 2 : i) + 1];
                if (!((cl[p] | cl[q]) & 0x80000003u)) emit_quad(v, (const VTX*)((const u8*)b + p * (u32)v->size), (const VTX*)((const u8*)b + q * (u32)v->size), 0.5f, 0, 0);
            }
            break;
        case 4: for (i = 0; i < count; i++) emit_tri(v, b, cl, in[i * 3], in[i * 3 + 1], in[i * 3 + 2], cull); break;
        case 5: for (i = 0; i < count; i++) emit_tri(v, b, cl, in[i], in[i + 1 + (i & 1)], in[i + 2 - (i & 1)], cull); break;
        case 6: for (i = 0; i < count; i++) emit_tri(v, b, cl, in[i + 1], in[i + 2], in[0], cull); break;
    }
    return OK_;
}

static int fvf_elems(u32 fvf, ELEM* e, u32* stride)
{
    int n = 0, i, pos = (fvf >> 1) & 7, nt = (fvf >> 8) & 15; u32 at = 0;
#define EL(u, ix, ty) { e[n].stream = 0; e[n].usage = (u); e[n].index = (u8)(ix); e[n].type = (ty); e[n].offset = (u16)at; at += (u32)elem_size(ty); n++; }
    if ((fvf & 0x400E) == 0x4002) EL(0, 0, 3)
    else if (pos == 2) EL(9, 0, 3)
    else if (pos)
    {
        int b = pos >= 3 ? pos - 2 : 0;
        EL(0, 0, 2)
        if (fvf & 0x9000) b--;
        if (b > 0) EL(1, 0, (u8)(b - 1))
        if (fvf & 0x1000) EL(2, 0, 5) else if (fvf & 0x8000) EL(2, 0, 4)
    }
    if (fvf & 0x10) EL(3, 0, 2)
    if (fvf & 0x20) EL(4, 0, 0)
    if (fvf & 0x40) EL(10, 0, 4)
    if (fvf & 0x80) EL(10, 1, 4)
    for (i = 0; i < nt && i < 8; i++) { static const u8 ty[4] = { 1, 2, 3, 0 }; EL(5, i, ty[(fvf >> (16 + i * 2)) & 3]) }
    if (stride) *stride = at;
    return n;
}
static ELEM gs_fe[24]; static int gs_nfe; static u32 gs_feOf = 0xFFFFFFFFu;
static int elems_now(const ELEM** e, int* n, int* rhw)
{
    int i;
    if (D.s.decl) { *e = D.s.decl->el; *n = D.s.decl->nel; }
    else
    {
        if (!D.s.fvf) return 0;
        if (gs_feOf != D.s.fvf) { gs_nfe = fvf_elems(D.s.fvf, gs_fe, NULL); gs_feOf = D.s.fvf; D.dirty = 1; }
        *e = gs_fe; *n = gs_nfe;
    }
    for (*rhw = 0, i = 0; i < *n; i++) if ((*e)[i].usage == 9) *rhw = 1;
    return *n;
}
static int draw_streams(int type, u32 count, const void* idx, int idx32, int first)
{
    const ELEM* e; int n, rhw, i; SRCBUF b[16];
    if (!elems_now(&e, &n, &rhw)) return E_CALL;
    for (i = 0; i < 16; i++) { const STREAM* s = &D.s.st[i]; b[i].p = s->vb ? s->vb->mem + s->off : NULL; b[i].stride = s->stride; }
    // vertices behind the end of a buffer are not read
    if (b[0].p && b[0].stride && !idx)
    {
        u32 have = (D.s.st[0].vb->size - D.s.st[0].off) / b[0].stride;
        if ((u32)first + prim_verts(type, count) > have) return E_CALL;
    }
    return draw(type, count, idx, idx32, first, e, n, rhw, b);
}
static int STD d_Draw(OBJ* o, int type, u32 start, u32 count) { (void)o; return draw_streams(type, count, NULL, 0, (int)start); }
static int STD d_DrawIndexed(OBJ* o, int type, int base, u32 min, u32 nv, u32 start, u32 count)
{
    OBJ* ib = D.s.ib; (void)o; (void)min; (void)nv;
    if (!ib) return E_CALL;
    int b32 = ib->fmt == 102; u32 z = b32 ? 4 : 2;
    if ((start + prim_verts(type, count)) * z > ib->size) return E_CALL;
    return draw_streams(type, count, ib->mem + start * z, b32, base);
}
static int draw_up(int type, u32 count, const void* idx, int idx32, const void* p, u32 stride)
{
    const ELEM* e; int n, rhw; SRCBUF b[16];
    if (!elems_now(&e, &n, &rhw) || !p) return E_CALL;
    memset(b, 0, sizeof(b));
    b[0].p = (const u8*)p; b[0].stride = stride;
    int r = draw(type, count, idx, idx32, 0, e, n, rhw, b);
    bind(&D.s.st[0].vb, NULL); D.s.st[0].off = D.s.st[0].stride = 0;
    if (idx) bind(&D.s.ib, NULL);
    return r;
}
static int STD d_DrawUP(OBJ* o, int type, u32 count, const void* p, u32 stride) { (void)o; return draw_up(type, count, NULL, 0, p, stride); }
static int STD d_DrawIndexedUP(OBJ* o, int type, u32 min, u32 nv, u32 count, const void* idx, u32 fmt, const void* p, u32 stride) { (void)o; (void)min; (void)nv; return idx ? draw_up(type, count, idx, fmt == 102, p, stride) : E_CALL; }

static int STD d_Clear(OBJ* o, u32 n, const RECT* r, u32 fl, u32 color, float z, u32 st)
{
    u32 i; (void)o;
    if (!D.rt[0]) return E_CALL;
    for (i = 0; i < (n && r ? n : 1); i++)
    {
        CMD* c = cmd_new();
        if (n && r)
        {
            if (r[i].l > c->x0) c->x0 = r[i].l;
            if (r[i].t > c->y0) c->y0 = r[i].t;
            if (r[i].r < c->x1) c->x1 = r[i].r;
            if (r[i].b < c->y1) c->y1 = r[i].b;
        }
        c->clear = fl & 7; c->clearColor = color;
        c->clearZS = ((u32)((z < 0 ? 0 : z > 1 ? 1 : z) * 16777215.0f) << 8) | (st & 255);
        if (c->x0 < c->x1 && c->y0 < c->y1) gpu_push(NULL, NULL, NULL, c->y0, c->y1, 0); else g.ncmd--;
    }
    D.dirty = 1;
    return OK_;
}

// ---------------------------------------------------------------------------------------------------------------
// Showing the picture
// ---------------------------------------------------------------------------------------------------------------
#define DDM(o, i, ret, args) ((ret (STD*) args)((*(void***)(o))[i]))
static void mode_leave(void)
{
    if (D.prim) { DDM(D.prim, 2, u32, (void*))(D.prim); D.prim = NULL; }
    if (D.dd && D.modeW) DDM(D.dd, 19, int, (void*))(D.dd);
    D.modeW = 0;
}
static void mode_enter(int w, int h, void* hwnd)
{
    if (D.modeW == w && D.modeH == h && D.prim) return;
    mode_leave();
    if (D.modeFail) return;
    if (!D.dd && DirectDrawCreate(NULL, &D.dd, NULL)) { D.dd = NULL; D.modeFail = 1; return; }
    DDM(D.dd, 20, int, (void*, void*, u32))(D.dd, hwnd, 0x11);
    u32 d[27]; memset(d, 0, sizeof(d)); d[0] = 108; d[1] = 1; d[26] = 0x200;
    if (DDM(D.dd, 21, int, (void*, u32, u32, u32))(D.dd, (u32)w, (u32)h, 32)) { D.modeFail = 1; return; }
    D.modeW = w; D.modeH = h;
    if (DDM(D.dd, 6, int, (void*, void*, void**, void*))(D.dd, d, &D.prim, NULL)) { D.prim = NULL; D.modeFail = 1; }
}
static int show(void* hwnd)
{
    const IMG* m = &D.back->pic.img[0][0]; int y;
    gpu_flush();
    g9_tocpu(&D.back->pic);
    D.dirty = 1;
    if (!hwnd) hwnd = D.pp.hwnd ? D.pp.hwnd : D.hwnd;
    if (!D.pp.windowed) mode_enter(m->w, m->h, D.pp.hwnd ? D.pp.hwnd : D.hwnd);
    if (D.prim)
    {
        u32 d[27]; memset(d, 0, sizeof(d)); d[0] = 108;
        if (!DDM(D.prim, 25, int, (void*, void*, void*, u32, void*))(D.prim, NULL, d, 1, NULL))
        {
            for (y = 0; y < m->h; y++) memcpy((u8*)d[9] + (u32)y * d[4], m->bits + (u32)y * m->pitch, (u32)m->w * 4);
            DDM(D.prim, 32, int, (void*, void*))(D.prim, NULL);
        }
    }
    else
    {
        u32 bi[10] = { 40, m->pitch / 4, (u32)-m->h, 1u | 32u << 16, 0 }; RECT r = { 0, 0, m->w, m->h };
        void* dc = GetDC(hwnd);
        GetClientRect(hwnd, &r);
        if (dc) { StretchDIBits(dc, 0, 0, r.r, r.b, 0, 0, m->w, m->h, m->bits, bi, 0, 0x00CC0020); ReleaseDC(hwnd, dc); }
    }
    // a line in the log: every two seconds at first, then every ten; "lit" is how many of 1000 points are not black
    D.frames++;
    u32 t = GetTickCount();
    static int lines;
    if (!D.frameTick) OutputDebugStringA("d3d9: first picture\n");
    if (!D.frameTick || t - D.frameTick >= (lines < 10 ? 2000u : 10000u))
    {
        u32 lit = 0;
        for (y = 0; y < 1000; y++) if (*(const u32*)(m->bits + (u32)((y * 37 % 1000) * m->h / 1000) * m->pitch + (u32)(y * m->w / 1000) * 4) & 0xFFFFFF) lit++;
        lines++;
        char s[200]; int i = 0; u32 q[6] = { D.frames * 10000 / (t - D.frameTick), (g.tris - D.frameTris) / D.frames, (u32)g.threads, lit, g9.runs, g9.cpuParts };
        static const char* const name[6] = { "d3d9: frames/s x10 ", ", triangles ", ", cores ", ", lit ", ", graphics batches ", ", parts by the processor " };
        for (int k = 0; k < (g9.on ? 6 : 4); k++) { const char* p = name[k]; while (*p) s[i++] = *p++; char b[12]; int j = 12; u32 v = q[k]; do { b[--j] = (char)('0' + v % 10); v /= 10; } while (v); while (j < 12) s[i++] = b[j++]; }
        s[i++] = '\n'; s[i] = 0;
        if (D.frameTick) OutputDebugStringA(s);
        D.frames = 0; g9.runs = g9.cpuParts = 0; D.frameTick = t; D.frameTris = g.tris;
    }
    return OK_;
}
static int STD d_Present(OBJ* o, const RECT* s, const RECT* d, void* hwnd, const void* rgn) { (void)o; (void)s; (void)d; (void)rgn; return show(hwnd); }
static int STD sw_Present(OBJ* o, const RECT* s, const RECT* d, void* hwnd, const void* rgn, u32 fl) { (void)fl; return d_Present(o, s, d, hwnd, rgn); }

static void state_defaults(void)
{
    STATE* s = &D.s; int i, k; u32* r = s->rs;
    static const float id[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    for (i = 0; i < OBJ_FIELDS; i++) bind(blk_field(s, i), NULL);
    memset(s, 0, sizeof(*s));
    u32 one = 0x3F800000;
    r[7] = D.pp.autoZ ? 1 : 0; r[8] = 3; r[9] = 2; r[14] = 1; r[16] = 1; r[19] = 2; r[20] = 1; r[22] = 3; r[23] = 4; r[25] = 8; r[37] = one; r[38] = one;
    r[53] = r[54] = r[55] = 1; r[56] = 8; r[58] = r[59] = 0xFFFFFFFF; r[60] = 0xFFFFFFFF; r[136] = 1; r[137] = 1; r[141] = 1; r[142] = 1; r[145] = 1; r[146] = 2;
    r[154] = one; r[155] = one; r[158] = one; r[161] = 1; r[162] = 0xFFFFFFFF; r[166] = 0x42800000; r[168] = 15; r[171] = 1; r[172] = 3; r[173] = 1;
    r[178] = one; r[179] = one; r[186] = r[187] = r[188] = 1; r[189] = 8; r[190] = r[191] = r[192] = 15; r[193] = 0xFFFFFFFF; r[207] = 2; r[208] = 1; r[209] = 1;
    for (i = 0; i < 8; i++)
    {
        u32* t = s->ts[i];
        t[1] = i ? 1 : 4; t[2] = 2; t[3] = 1; t[4] = i ? 1 : 2; t[5] = 2; t[6] = 1; t[11] = (u32)i; t[26] = t[27] = 1; t[28] = 1;
        memcpy(s->texm[i], id, 64);
    }
    for (i = 0; i < 20; i++) { u32* t = s->ss[i]; t[1] = t[2] = t[3] = 1; t[5] = t[6] = 1; t[10] = 1; }
    memcpy(s->view, id, 64); memcpy(s->proj, id, 64);
    for (k = 0; k < 4; k++) memcpy(s->world[k], id, 64);
    for (i = 0; i < 16; i++) s->st[i].freq = 1;
    for (i = 0; i < 8; i++) { s->light[i].type = 3; for (k = 0; k < 3; k++) s->light[i].diffuse[k] = 1; s->light[i].dir[2] = 1; }
    for (k = 0; k < 4; k++) s->mat.diffuse[k] = k < 4 ? 1.0f : 0;
}
static void view_reset(OBJ* rt)
{
    const IMG* m = img_of(rt, 0, 0); u32* v = SET(vp); RECT r = { 0, 0, m->w, m->h };
    v[0] = v[1] = 0; v[2] = (u32)m->w; v[3] = (u32)m->h; v[4] = 0; v[5] = 0x3F800000;
    SET(scissor) = r;
}
static int buffers_make(PP* p)
{
    int i;
    if (p->hwnd == NULL && D.hwnd == NULL) return E_CALL;
    if (p->windowed && (!p->w || !p->h)) { RECT r = { 0, 0, 0, 0 }; GetClientRect(p->hwnd ? p->hwnd : D.hwnd, &r); if (!p->w) p->w = r.r > 0 ? (u32)r.r : 8; if (!p->h) p->h = r.b > 0 ? (u32)r.b : 8; }
    if (!p->fmt) p->fmt = F_XRGB;
    if (!p->count) p->count = 1;
    gpu_flush();
    for (i = 0; i < 4; i++) bind(&D.rt[i], NULL);
    bind(&D.z, NULL);
    if (D.back) { D.back->ref = 0; drop(D.back); D.back = NULL; }
    if (D.zAuto) { D.zAuto->ref = 0; drop(D.zAuto); D.zAuto = NULL; }
    if (!(D.back = make_surface((int)p->w, (int)p->h, p->fmt == F_ARGB ? F_ARGB : F_XRGB, 1, 0))) return E_MEM;
    D.back->pic.linear = 1;
    D.back->iref = 1; D.back->ref = 0;
    bind(&D.rt[0], D.back);
    if (p->autoZ)
    {
        if (!(D.zAuto = make_depth((int)p->w, (int)p->h, p->zfmt))) return E_MEM;
        D.zAuto->iref = 1; D.zAuto->ref = 0;
        bind(&D.z, D.zAuto);
    }
    D.pp = *p;
    D.modeFail = 0;
    state_defaults();
    view_reset(D.back);
    if (p->windowed) mode_leave(); else mode_enter((int)p->w, (int)p->h, p->hwnd ? p->hwnd : D.hwnd);
    return OK_;
}

// ---------------------------------------------------------------------------------------------------------------
// Device
// ---------------------------------------------------------------------------------------------------------------
static int STD d_Release(OBJ* o) { if (o->ref > 0) o->ref--; if (!o->ref) { gpu_flush(); mode_leave(); } return o->ref; }
static int STD d_Coop(OBJ* o) { (void)o; return OK_; }
static u32 STD d_TexMem(OBJ* o) { (void)o; return 512u << 20; }
static int STD d_GetD3D(OBJ* o, OBJ** out) { (void)o; D.d3d.ref++; *out = &D.d3d; return OK_; }

static void fill_caps(u32* c)
{
    memset(c, 0, 304);
    c[0] = 1; c[2] = 0x20000; c[3] = 0x20000000 | 0x40000000 | 0x20000; c[4] = 0x20 | 0x100 | 0x200; c[5] = 0x80000000 | 1; c[6] = 1;
    c[7] = 0x1F6F50; c[8] = 0x2 | 0x10 | 0x20 | 0x40 | 0x80 | 0x100 | 0x200 | 0x400 | 0x800 | 0x2000 | 0x4000 | 0x20000 | 0x80000;
    c[9] = 0x01 | 0x10 | 0x80 | 0x100 | 0x2000 | 0x10000 | 0x100000 | 0x200000 | 0x1000000 | 0x2000000 | 0x4000000;
    c[10] = 0xFF; c[11] = 0x3FFF; c[12] = 0x3FFF; c[13] = 0xFF; c[14] = 0x84208;
    c[15] = 0x1 | 0x4 | 0x40 | 0x400 | 0x800 | 0x2000 | 0x4000 | 0x8000 | 0x10000;
    c[16] = c[17] = c[18] = 0x03030300; c[19] = c[20] = 0x3F; c[21] = 0x1F;
    c[22] = c[23] = 4096; c[24] = 512; c[25] = 8192; c[26] = 4096; c[27] = 1;
    ((float*)c)[28] = 1e10f; ((float*)c)[29] = -8192; ((float*)c)[30] = -8192; ((float*)c)[31] = 8192; ((float*)c)[32] = 8192;
    c[34] = 0x1FF; c[35] = 8 | 0x100000; c[36] = 0x3FFFFFF; c[37] = 8; c[38] = 8; c[39] = 0x17B; c[40] = 8; c[41] = 6; c[42] = 4; c[43] = 0;
    ((float*)c)[44] = 256; c[45] = 0xFFFFF; c[46] = 0xFFFFFF; c[47] = 16; c[48] = 508;
    c[49] = 0xFFFE0200; c[50] = 256; c[51] = 0xFFFF0200; ((float*)c)[52] = 65504; c[53] = 1; c[58] = 1; c[59] = 0x3FF; c[60] = 4; c[61] = 0x03000300;
    c[63] = 0; c[64] = 12; c[65] = 0; c[67] = 0; c[68] = 12; c[70] = 96; c[72] = c[73] = 0;
}
static int STD d_Caps(OBJ* o, u32* c) { (void)o; if (!c) return E_CALL; fill_caps(c); return OK_; }
static void mode_now(u32* p) { p[0] = (u32)GetSystemMetrics(0); p[1] = (u32)GetSystemMetrics(1); p[2] = 60; p[3] = F_XRGB; }
static int STD d_Mode(OBJ* o, u32 sc, u32* p) { (void)o; (void)sc; if (!p) return E_CALL; mode_now(p); if (!D.pp.windowed) { p[0] = D.pp.w; p[1] = D.pp.h; } return OK_; }
static int STD d_Creation(OBJ* o, u32* p) { (void)o; p[0] = 0; p[1] = 1; p[2] = (u32)D.hwnd; p[3] = D.cflags; return OK_; }
static int STD d_Ok4(OBJ* o, u32 a, u32 b, void* c) { (void)o; (void)a; (void)b; (void)c; return OK_; }
static int STD d_Ok2(OBJ* o, u32 a) { (void)o; (void)a; return OK_; }
static int STD d_Ok3(OBJ* o, u32 a, void* b) { (void)o; (void)a; (void)b; return OK_; }
static int STD d_Ok1(OBJ* o) { (void)o; return OK_; }
static void STD d_CursorPos(OBJ* o, int x, int y, u32 f) { (void)o; (void)x; (void)y; (void)f; }
static BOOL STD d_ShowCursor(OBJ* o, BOOL b) { static BOOL s; BOOL q = s; (void)o; s = b; return q; }
static int STD d_AddSwap(OBJ* o, void* p, void** out) { (void)o; (void)p; if (out) *out = NULL; return E_NOTAV; }
static int STD d_GetSwap(OBJ* o, u32 i, OBJ** out) { (void)o; if (i || !out) return E_CALL; D.swap.ref++; *out = &D.swap; return OK_; }
static u32 STD d_SwapCount(OBJ* o) { (void)o; return 1; }
static int STD d_Reset(OBJ* o, PP* p) { (void)o; if (!p) return E_CALL; return buffers_make(p); }
static int STD d_BackBuffer(OBJ* o, u32 sc, u32 i, u32 t, OBJ** out) { (void)o; (void)sc; (void)i; (void)t; if (!out) return E_CALL; D.back->ref++; *out = D.back; return OK_; }
static int STD sw_BackBuffer(OBJ* o, u32 i, u32 t, OBJ** out) { return d_BackBuffer(o, 0, i, t, out); }
static int STD d_Raster(OBJ* o, u32 sc, u32* p) { (void)o; (void)sc; p[0] = 0; p[1] = (GetTickCount() % 16) * 40; return OK_; }
static int STD sw_Raster(OBJ* o, u32* p) { return d_Raster(o, 0, p); }
static int STD sw_Mode(OBJ* o, u32* p) { return d_Mode(o, 0, p); }
static int STD sw_PP(OBJ* o, PP* p) { (void)o; if (!p) return E_CALL; *p = D.pp; return OK_; }
static void STD d_SetGamma(OBJ* o, u32 s, u32 f, const void* p) { (void)o; (void)s; (void)f; if (p) memcpy(D.gamma, p, 1536); }
static void STD d_GetGamma(OBJ* o, u32 s, void* p) { (void)o; (void)s; if (p) memcpy(p, D.gamma, 1536); }

static int STD d_CreateTexture(OBJ* o, int w, int h, u32 l, u32 u, u32 f, u32 p, OBJ** out, void* sh) { (void)o; (void)sh; return make_texture(K_TEXTURE, 0, w, h, 1, l, u, f, p, out); }
static int STD d_CreateVolume(OBJ* o, int w, int h, int d, u32 l, u32 u, u32 f, u32 p, OBJ** out, void* sh) { (void)o; (void)sh; return make_texture(K_VOLTEX, 2, w, h, d, l, u, f, p, out); }
static int STD d_CreateCube(OBJ* o, int e, u32 l, u32 u, u32 f, u32 p, OBJ** out, void* sh) { (void)o; (void)sh; return make_texture(K_CUBE, 1, e, e, 1, l, u, f, p, out); }
static int make_buffer(int kind, u32 n, u32 u, u32 f, u32 pool, OBJ** out)
{
    OBJ* b;
    if (!out || !n) return E_CALL;
    *out = NULL;
    if (!(b = obj_new(kind))) return E_MEM;
    if (!(b->mem = (u8*)mem_new(n + 16))) { b->ref = 0; obj_kill(b); return E_MEM; }
    b->size = n; b->usage = u; b->pool = pool; b->fvf = b->fmt = f;
    *out = b;
    return OK_;
}
static int STD d_CreateVB(OBJ* o, u32 n, u32 u, u32 fvf, u32 p, OBJ** out, void* sh) { (void)o; (void)sh; return make_buffer(K_VB, n, u, fvf, p, out); }
static int STD d_CreateIB(OBJ* o, u32 n, u32 u, u32 f, u32 p, OBJ** out, void* sh) { (void)o; (void)sh; return make_buffer(K_IB, n, u, f, p, out); }
static int STD d_CreateRT(OBJ* o, int w, int h, u32 f, u32 ms, u32 q, BOOL lock, OBJ** out, void* sh)
{ (void)o; (void)q; (void)lock; (void)sh; if (!out) return E_CALL; *out = make_surface(w, h, f, 1, 0); if (*out) (*out)->ms = ms; return *out ? OK_ : E_CALL; }
static int STD d_CreateDS(OBJ* o, int w, int h, u32 f, u32 ms, u32 q, BOOL dis, OBJ** out, void* sh)
{ (void)o; (void)q; (void)dis; (void)sh; if (!out) return E_CALL; *out = make_depth(w, h, f); if (*out) (*out)->ms = ms; return *out ? OK_ : E_CALL; }
static int STD d_CreatePlain(OBJ* o, int w, int h, u32 f, u32 p, OBJ** out, void* sh) { (void)o; (void)sh; if (!out) return E_CALL; *out = make_surface(w, h, f, 0, p); return *out ? OK_ : E_CALL; }

static int STD d_UpdateSurface(OBJ* o, OBJ* s, const RECT* r, OBJ* d, const int* pt)
{
    (void)o;
    if (!s || !d || s->fmt != d->fmt) return E_CALL;
    const IMG *a = img_of(s, 0, 0), *b = img_of(d, 0, 0); RECT q = rect_of(r, a), t;
    t.l = pt ? pt[0] : 0; t.t = pt ? pt[1] : 0; t.r = t.l + q.r - q.l; t.b = t.t + q.b - q.t;
    return img_copy(s, a, q, d, b, t, 0);
}
static int STD d_UpdateTexture(OBJ* o, OBJ* s, OBJ* d)
{
    int f, l, skip = 0; u32 z; (void)o;
    if (!s || !d || s->kind != d->kind || s->fmt != d->fmt) return E_CALL;
    while (skip < s->levels - 1 && s->pic.img[0][skip].w > d->w) skip++;
    obj_read(s); obj_wait(d);
    for (f = 0; f < (s->kind == K_CUBE ? 6 : 1); f++)
        for (l = 0; l < d->levels && l + skip < s->levels; l++)
        {
            const IMG *a = &s->pic.img[f][l + skip], *b = &d->pic.img[f][l]; u32 y, n = a->pitch < b->pitch ? a->pitch : b->pitch;
            if (a->w != b->w || a->h != b->h) return E_CALL;
            for (z = 0; z < (u32)a->d; z++) for (y = 0; y < fmt_rows(s->fmt, a->h); y++) memcpy(b->bits + z * b->slice + y * b->pitch, a->bits + z * a->slice + y * a->pitch, n);
        }
    g_texGen++;
    if (d->usage & 0x400) d->dirtyMips = 1;
    return OK_;
}
static int STD d_GetRTData(OBJ* o, OBJ* s, OBJ* d) { return d_UpdateSurface(o, s, NULL, d, NULL); }
static int STD d_FrontData(OBJ* o, u32 sc, OBJ* d) { (void)o; (void)sc; if (!d) return E_CALL; const IMG *a = img_of(D.back, 0, 0), *b = img_of(d, 0, 0); RECT r = { 0, 0, a->w < b->w ? a->w : b->w, a->h < b->h ? a->h : b->h }; return img_copy(D.back, a, r, d, b, r, 0); }
static int STD sw_FrontData(OBJ* o, OBJ* d) { return d_FrontData(o, 0, d); }
// The same as a drawing, so that the picture can stay in the memory of the graphics unit
static int stretch(OBJ* s, RECT sr, OBJ* d, RECT dr, int linear)
{
    const IMG* m = img_of(s, 0, 0); CMD* c; VTX* v; SAMPLER* p; GPIC* q; int i;
    if (top(s) == top(d) || top(s)->kind == K_CUBE || top(s)->kind == K_VOLTEX || fmt_depth(s->fmt) || fmt_depth(d->fmt) || !g9_pic(&top(s)->pic) || !(q = g9_pic(&top(d)->pic)) || !q->hwRT) return 0;
    if (dr.l >= dr.r || dr.t >= dr.b || sr.l >= sr.r || sr.t >= sr.b || dr.l < 0 || dr.t < 0 || sr.l < 0 || sr.t < 0) return 0;
    if (dr.r - dr.l == sr.r - sr.l && dr.b - dr.t == sr.b - sr.t) linear = 0;
    if (g.used + 1024 > VTX_BYTES) gpu_flush();
    c = cmd_new();
    memset(c, 0, sizeof(*c));
    target_of(d, &c->rt[0]); obj_use(s); c->quiet = 1;
    c->x0 = dr.l; c->y0 = dr.t; c->x1 = dr.r < c->rt[0].w ? dr.r : c->rt[0].w; c->y1 = dr.b < c->rt[0].h ? dr.b : c->rt[0].h;
    c->nattr = 1; c->areg[0] = R_TEX; c->vsize = 64; c->wmask[0] = 15;
    c->nstage = 1; c->stage[0].op[0] = c->stage[0].op[1] = 2; c->stage[0].arg[0][1] = c->stage[0].arg[1][1] = 2; c->stage[0].result = 1;
    p = &c->samp[0];
    p->pic = &top(s)->pic; p->addr[0] = p->addr[1] = p->addr[2] = 3; p->mag = p->min = linear ? 2 : 1;
    p->top = p->last = s->parent ? s->level : 0; p->wide = fmt_wide(s->fmt); p->block = fmt_dxt(s->fmt) ? fmt_block(s->fmt) : 0;
    if ((v = (VTX*)gpu_vtx(4 * 64)) != NULL && c->x0 < c->x1 && c->y0 < c->y1)
    {
        for (i = 0; i < 4; i++)
        {
            VTX* w = (VTX*)((u8*)v + i * 64); int r = i == 1 || i == 2, b = i >= 2;
            memset(w, 0, 64);
            w->x = (float)(r ? dr.r : dr.l) - 0.5f; w->y = (float)(b ? dr.b : dr.t) - 0.5f; w->rw = 1;
            w->a[0][0] = (float)(r ? sr.r : sr.l) / (float)m->w; w->a[0][1] = (float)(b ? sr.b : sr.t) / (float)m->h; w->a[0][3] = 1;
        }
        gpu_tri(v, (VTX*)((u8*)v + 64), (VTX*)((u8*)v + 128), 1); gpu_tri(v, (VTX*)((u8*)v + 128), (VTX*)((u8*)v + 192), 1);
    }
    D.dirty = 1;
    return 1;
}
static int STD d_StretchRect(OBJ* o, OBJ* s, const RECT* sr, OBJ* d, const RECT* dr, u32 filter)
{
    (void)o;
    if (!s || !d) return E_CALL;
    if (g9.on && stretch(s, rect_of(sr, img_of(s, 0, 0)), d, rect_of(dr, img_of(d, 0, 0)), filter >= 2)) return OK_;
    return img_copy(s, img_of(s, 0, 0), rect_of(sr, img_of(s, 0, 0)), d, img_of(d, 0, 0), rect_of(dr, img_of(d, 0, 0)), filter >= 2);
}
static int STD d_ColorFill(OBJ* o, OBJ* s, const RECT* r, u32 color)
{
    (void)o;
    if (!s || fmt_dxt(s->fmt)) return E_CALL;
    CMD c; memset(&c, 0, sizeof(c));
    obj_wait(s);
    target_of(s, &c.rt[0]);
    RECT q = rect_of(r, img_of(s, 0, 0));
    c.x0 = q.l < 0 ? 0 : q.l; c.y0 = q.t < 0 ? 0 : q.t; c.x1 = q.r > c.rt[0].w ? c.rt[0].w : q.r; c.y1 = q.b > c.rt[0].h ? c.rt[0].h : q.b;
    c.clear = 1; c.clearColor = color;
    draw_clear(&c, 0, 8192);
    g_texGen++;
    return OK_;
}
static int STD d_SetRT(OBJ* o, u32 i, OBJ* s)
{
    (void)o;
    if (i > 3 || (!i && !s)) return E_CALL;
    if (s == D.rt[i]) { if (!i) view_reset(s); return OK_; }
    // the picture that was drawn may be used as a texture from now on
    if (g.ntri && !g9.on) gpu_flush();
    g_texGen++;
    bind(&D.rt[i], s);
    if (!i) view_reset(s);
    D.dirty = 1;
    return OK_;
}
static int STD d_GetRT(OBJ* o, u32 i, OBJ** out) { (void)o; if (i > 3 || !out) return E_CALL; *out = D.rt[i]; if (!*out) return E_FOUND; o_AddRef(*out); return OK_; }
static int STD d_SetDS(OBJ* o, OBJ* s) { (void)o; bind(&D.z, s); D.dirty = 1; return OK_; }
static int STD d_GetDS(OBJ* o, OBJ** out) { (void)o; if (!out) return E_CALL; *out = D.z; if (!*out) return E_FOUND; o_AddRef(*out); return OK_; }

static float* tr_at(u32 t) { return t == 2 ? D.s.view : t == 3 ? D.s.proj : (t >= 16 && t < 24) ? D.s.texm[t - 16] : (t >= 256 && t < 260) ? D.s.world[t - 256] : NULL; }
static int STD d_SetTr(OBJ* o, u32 t, const float* m) { (void)o; float* p = tr_at(t); if (!m) return E_CALL; if (p) memcpy(state_at(p, 64), m, 64); return OK_; }
static int STD d_GetTr(OBJ* o, u32 t, float* m) { (void)o; const float* p = tr_at(t); if (!m || !p) return E_CALL; memcpy(m, p, 64); return OK_; }
static int STD d_MulTr(OBJ* o, u32 t, const float* m) { (void)o; float* p = tr_at(t); if (!m || !p) return E_CALL; float r[16]; m_mul(r, m, p); memcpy(state_at(p, 64), r, 64); return OK_; }
static int STD d_SetVP(OBJ* o, const u32* p) { (void)o; if (!p) return E_CALL; memcpy(SET(vp), p, 24); return OK_; }
static int STD d_GetVP(OBJ* o, u32* p) { (void)o; memcpy(p, D.s.vp, 24); return OK_; }
static int STD d_SetMat(OBJ* o, const MATERIAL* m) { (void)o; if (!m) return E_CALL; SET(mat) = *m; return OK_; }
static int STD d_GetMat(OBJ* o, MATERIAL* m) { (void)o; *m = D.s.mat; return OK_; }
static int STD d_SetLight(OBJ* o, u32 i, const LIGHT* l) { (void)o; if (!l) return E_CALL; if (i < 8) SET(light[i]) = *l; return OK_; }
static int STD d_GetLight(OBJ* o, u32 i, LIGHT* l) { (void)o; if (i > 7) return E_CALL; *l = D.s.light[i]; return OK_; }
static int STD d_LightOn(OBJ* o, u32 i, BOOL b) { (void)o; if (i < 8) SET(lightOn[i]) = b != 0; return OK_; }
static int STD d_GetLightOn(OBJ* o, u32 i, BOOL* b) { (void)o; if (i > 7) return E_CALL; *b = (BOOL)D.s.lightOn[i]; return OK_; }
static int STD d_SetClip(OBJ* o, u32 i, const float* p) { (void)o; if (i > 5 || !p) return E_CALL; memcpy(SET(clip[i]), p, 16); return OK_; }
static int STD d_GetClip(OBJ* o, u32 i, float* p) { (void)o; if (i > 5) return E_CALL; memcpy(p, D.s.clip[i], 16); return OK_; }
static int STD d_SetRS(OBJ* o, u32 r, u32 v) { (void)o; if (r >= 212) return OK_; if (!D.rec && D.s.rs[r] == v) return OK_; SET(rs[r]) = v; return OK_; }
static int STD d_GetRS(OBJ* o, u32 r, u32* v) { (void)o; if (r >= 212 || !v) return E_CALL; *v = D.s.rs[r]; return OK_; }
static int block_new(OBJ** out, BLK* b) { OBJ* n = obj_new(K_BLOCK); if (!n) return E_MEM; n->blk = b; *out = n; return OK_; }
static int STD d_CreateBlock(OBJ* o, u32 type, OBJ** out)
{
    (void)o;
    BLK* b = (BLK*)mem_new(sizeof(BLK)), *old = D.rec; STATE* s;
    if (!b || !out) return E_MEM;
    s = &b->s;
    D.rec = b;
#define MK(f) words_mark(&s->f, sizeof(s->f))
    if (type != 3) { MK(ps); MK(pc); MK(pi); MK(pb); }
    if (type != 2) { MK(vs); MK(vc); MK(vi); MK(vb); MK(decl); MK(fvf); MK(light); MK(lightOn); }
    MK(rs); MK(ss); MK(ts);
    if (type == 1) { MK(tex); MK(st); MK(ib); MK(view); MK(proj); MK(texm); MK(world); MK(vp); MK(scissor); MK(mat); MK(clip); }
    D.rec = old;
    int r = block_new(out, b);
    if (!r) bl_Capture(*out);
    return r;
}
static int STD d_BeginBlock(OBJ* o) { (void)o; if (D.rec) return E_CALL; D.rec = (BLK*)mem_new(sizeof(BLK)); return D.rec ? OK_ : E_MEM; }
static int STD d_EndBlock(OBJ* o, OBJ** out) { (void)o; BLK* b = D.rec; if (!b || !out) return E_CALL; D.rec = NULL; blk_refs(b, 1); return block_new(out, b); }
static int STD d_GetClipStatus(OBJ* o, u32* p) { (void)o; p[0] = p[1] = 0; return OK_; }

static int samp_no(u32 i) { return i < 16 ? (int)i : (i >= 256 && i <= 260) ? (i == 256 ? 16 : (int)i - 257 + 16) : -1; }
static void set_obj(OBJ** slot, OBJ* v) { if (D.rec) *(OBJ**)state_at(slot, 4) = v; else if (*slot != v) { bind(slot, v); D.dirty = 1; } }
static int get_obj(OBJ* v, OBJ** out) { if (!out) return E_CALL; *out = v; if (v) o_AddRef(v); return OK_; }
static int STD d_GetTex(OBJ* o, u32 i, OBJ** out) { (void)o; int k = samp_no(i); return k < 0 ? E_CALL : get_obj(D.s.tex[k], out); }
static int STD d_SetTex(OBJ* o, u32 i, OBJ* t) { (void)o; int k = samp_no(i); if (k < 0) return E_CALL; set_obj(&D.s.tex[k], t); return OK_; }
static int STD d_GetTS(OBJ* o, u32 s, u32 t, u32* v) { (void)o; if (s > 7 || t > 32) return E_CALL; *v = D.s.ts[s][t]; return OK_; }
static int STD d_SetTS(OBJ* o, u32 s, u32 t, u32 v) { (void)o; if (s > 7 || t > 32) return OK_; if (!D.rec && D.s.ts[s][t] == v) return OK_; SET(ts[s][t]) = v; return OK_; }
static int STD d_GetSS(OBJ* o, u32 s, u32 t, u32* v) { (void)o; int k = samp_no(s); if (k < 0 || t > 13) return E_CALL; *v = D.s.ss[k][t]; return OK_; }
static int STD d_SetSS(OBJ* o, u32 s, u32 t, u32 v) { (void)o; int k = samp_no(s); if (k < 0 || t > 13) return OK_; if (!D.rec && D.s.ss[k][t] == v) return OK_; SET(ss[k][t]) = v; return OK_; }
static int STD d_Validate(OBJ* o, u32* p) { (void)o; if (p) *p = 1; return OK_; }
static int STD d_GetPal(OBJ* o, u32* p) { (void)o; if (p) *p = 0; return OK_; }
static int STD d_SetScissor(OBJ* o, const RECT* r) { (void)o; if (!r) return E_CALL; SET(scissor) = *r; return OK_; }
static int STD d_GetScissor(OBJ* o, RECT* r) { (void)o; *r = D.s.scissor; return OK_; }
static int STD d_NPatch(OBJ* o, float f) { (void)o; (void)f; return OK_; }
static float STD d_GetNPatch(OBJ* o) { (void)o; return 0; }
static int STD d_Process(OBJ* o, u32 a, u32 b, u32 c, void* d, void* e, u32 f) { (void)o; (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return E_CALL; }

static int STD d_CreateDecl(OBJ* o, const u8* p, OBJ** out)
{
    OBJ* d; int i; (void)o;
    if (!p || !out || !(d = obj_new(K_DECL))) return E_CALL;
    for (i = 0; i < 25 && *(const u16*)(p + i * 8) != 0xFF; i++)
    {
        const u8* q = p + i * 8;
        if (i >= 24 || q[0] > 15) { d->ref = 0; obj_kill(d); return E_CALL; }
        d->el[i].stream = q[0]; d->el[i].offset = *(const u16*)(q + 2); d->el[i].type = q[4]; d->el[i].usage = q[6]; d->el[i].index = q[7];
    }
    d->nel = i; d->nraw = i + 1; memcpy(d->raw, p, (u32)(i + 1) * 8);
    *out = d;
    return OK_;
}
static int STD d_SetDecl(OBJ* o, OBJ* d) { (void)o; set_obj(&D.s.decl, d); if (d) SET(fvf) = 0; return OK_; }
static int STD d_GetDecl(OBJ* o, OBJ** out) { (void)o; return get_obj(D.s.decl, out); }
static int STD d_SetFVF(OBJ* o, u32 f) { (void)o; if (!f) return OK_; if (!D.rec && !D.s.decl && D.s.fvf == f) return OK_; set_obj(&D.s.decl, NULL); SET(fvf) = f; return OK_; }
static int STD d_GetFVF(OBJ* o, u32* f) { (void)o; *f = D.s.fvf; return OK_; }

static int shader_new(const u32* p, OBJ** out, int kind)
{
    OBJ* s; u32 used = 0;
    if (!p || !out) return E_CALL;
    *out = NULL;
    if (((p[0] >> 16) == 0xFFFF) != (kind == K_PSH) || !(s = obj_new(kind))) return E_CALL;
    if (D.codeSize - D.codeUsed < 65536)
    {
        D.code = (u8*)VirtualAlloc(NULL, 1 << 20, 0x3000, 0x40); D.codeSize = D.code ? 1 << 20 : 0; D.codeUsed = 0;
        if (!D.code) return E_MEM;
    }
    const char* e = sh_compile(&s->sh, p, D.code + D.codeUsed, D.codeSize - D.codeUsed, &used);
    if (e) { OutputDebugStringA("d3d9: shader not supported: "); OutputDebugStringA(e); log_hex(" ", p[0]); s->ref = 0; obj_kill(s); return E_CALL; }
    D.codeUsed += (used + 15) & ~15u;
    s->ncode = sh_length(p);
    if ((s->code = (u32*)mem_new(s->ncode * 4))) memcpy(s->code, p, s->ncode * 4);
    s->sh.tokens = s->code;
    *out = s;
    return OK_;
}
static int STD d_CreateVS(OBJ* o, const u32* p, OBJ** out) { (void)o; return shader_new(p, out, K_VSH); }
static int STD d_SetVS(OBJ* o, OBJ* s) { (void)o; set_obj(&D.s.vs, s); return OK_; }
static int STD d_GetVS(OBJ* o, OBJ** out) { (void)o; return get_obj(D.s.vs, out); }
static int STD d_CreatePS(OBJ* o, const u32* p, OBJ** out) { (void)o; return shader_new(p, out, K_PSH); }
static int STD d_SetPS(OBJ* o, OBJ* s) { (void)o; set_obj(&D.s.ps, s); return OK_; }
static int STD d_GetPS(OBJ* o, OBJ** out) { (void)o; return get_obj(D.s.ps, out); }
#define CONSTS(name, field, max, type, words) \
static int STD d_Set##name(OBJ* o, u32 r, const type* p, u32 n) { (void)o; if (r + n > (max) || !p) return E_CALL; if (n) memcpy(state_at(&D.s.field[r], n * (words) * 4), p, n * (words) * 4); return OK_; } \
static int STD d_Get##name(OBJ* o, u32 r, type* p, u32 n) { (void)o; if (r + n > (max) || !p) return E_CALL; memcpy(p, &D.s.field[r], n * (words) * 4); return OK_; }
CONSTS(VCF, vc, 256, float, 4)
CONSTS(VCI, vi, 16, int, 4)
CONSTS(VCB, vb, 16, u32, 1)
CONSTS(PCF, pc, 224, float, 4)
CONSTS(PCI, pi, 16, int, 4)
CONSTS(PCB, pb, 16, u32, 1)
static int STD d_SetStream(OBJ* o, u32 i, OBJ* vb, u32 off, u32 stride)
{
    (void)o;
    if (i > 15) return E_CALL;
    if (D.rec) { STREAM* s = &SET(st[i]); s->vb = vb; s->off = off; s->stride = stride; s->freq = 1; }
    else { STREAM* s = &D.s.st[i]; if (s->vb != vb) bind(&s->vb, vb); s->off = off; if (vb) s->stride = stride; }
    return OK_;
}
static int STD d_GetStream(OBJ* o, u32 i, OBJ** out, u32* off, u32* stride) { (void)o; if (i > 15) return E_CALL; if (off) *off = D.s.st[i].off; if (stride) *stride = D.s.st[i].stride; return get_obj(D.s.st[i].vb, out); }
static int STD d_SetFreq(OBJ* o, u32 i, u32 f) { (void)o; if (i > 15) return E_CALL; SET(st[i].freq) = f; return OK_; }
static int STD d_GetFreq(OBJ* o, u32 i, u32* f) { (void)o; if (i > 15) return E_CALL; *f = D.s.st[i].freq; return OK_; }
static int STD d_SetIB(OBJ* o, OBJ* b) { (void)o; if (D.rec) set_obj(&D.s.ib, b); else if (D.s.ib != b) bind(&D.s.ib, b); return OK_; }
static int STD d_GetIB(OBJ* o, OBJ** out) { (void)o; return get_obj(D.s.ib, out); }
static int STD d_Patch(OBJ* o, u32 h, void* a, void* b) { (void)o; (void)h; (void)a; (void)b; return E_CALL; }
static int STD d_CreateQuery(OBJ* o, u32 t, OBJ** out) { (void)o; if (t != 8 && t != 9 && t != 10 && t != 11 && t != 12) return E_NOTAV; if (!out) return OK_; if (!(*out = obj_new(K_QUERY))) return E_MEM; (*out)->qtype = t; if (t == 9) g9.count = 1; return OK_; }

// ---------------------------------------------------------------------------------------------------------------
// IDirect3D9
// ---------------------------------------------------------------------------------------------------------------
static u32 STD i_Count(OBJ* o) { (void)o; return 1; }
static int STD i_Ident(OBJ* o, u32 a, u32 fl, u8* p)
{
    static const char* const s[3] = { "jgos_d3d9.dll", "JG OS Software Direct3D 9", "\\\\.\\DISPLAY1" }; static const u16 at[3] = { 0, 512, 1024 }; int i, k;
    (void)o; (void)fl;
    if (a || !p) return E_CALL;
    memset(p, 0, 1100);
    for (i = 0; i < 3; i++) for (k = 0; s[i][k]; k++) p[at[i] + k] = (u8)s[i][k];
    u32* q = (u32*)(p + 1056);              // driver version, vendor, device
    q[0] = 0x000E0001; q[1] = 0x00060009; q[2] = 0x10DE; q[3] = 0x0140; q[8] = 1;
    return OK_;
}
static const u16 gs_modes[][2] = { { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1152, 864 }, { 1280, 720 }, { 1280, 800 }, { 1280, 960 }, { 1280, 1024 }, { 1366, 768 }, { 1440, 900 }, { 1600, 900 }, { 1600, 1200 }, { 1680, 1050 }, { 1920, 1080 }, { 1920, 1200 } };
static int mode_at(int n, u32* p)           // returns the number of modes that fit on the screen
{
    int i, k = 0, w = GetSystemMetrics(0), h = GetSystemMetrics(1);
    if (!D.pp.windowed && D.modeW) { w = 4096; h = 4096; }
    for (i = 0; i < 15; i++) if (gs_modes[i][0] <= w && gs_modes[i][1] <= h) { if (k == n && p) { p[0] = gs_modes[i][0]; p[1] = gs_modes[i][1]; p[2] = 60; } k++; }
    return k;
}
static u32 STD i_ModeCount(OBJ* o, u32 a, u32 f) { (void)o; return (a || (f != F_XRGB && f != F_565)) ? 0 : (u32)mode_at(-1, NULL); }
static int STD i_EnumMode(OBJ* o, u32 a, u32 f, u32 n, u32* p) { (void)o; if (a || !p || (int)n >= mode_at((int)n, p)) return E_CALL; p[3] = f; return OK_; }
static int STD i_Mode(OBJ* o, u32 a, u32* p) { (void)o; if (a || !p) return E_CALL; mode_now(p); return OK_; }
static int STD i_CheckType(OBJ* o, u32 a, u32 t, u32 df, u32 bf, BOOL win) { (void)o; (void)a; (void)win; return (t == 1 && (df == F_XRGB) && (bf == F_XRGB || bf == F_ARGB || (!bf && win))) ? OK_ : E_NOTAV; }
static int STD i_CheckFormat(OBJ* o, u32 a, u32 t, u32 af, u32 usage, u32 rt, u32 f)
{
    (void)o; (void)a; (void)t; (void)af;
    if (rt == 6 || rt == 7) return OK_;
    if (usage & 2) return (rt == 1 && fmt_depth(f)) ? OK_ : E_NOTAV;
    if (fmt_depth(f) || f == F_P8) return E_NOTAV;
    if (usage & 1) return (fmt_bytes(f) && f != F_R8G8B8 && f != F_L6V5U5 && f != F_X8L8V8U8 && f != F_332 && f != F_A332 && f != F_A4L4) ? OK_ : E_NOTAV;
    if (usage & 0x40000 && !fmt_bytes(f)) return E_NOTAV;
    if ((usage & 0x400) && fmt_dxt(f)) return 0x0876086F;
    return (fmt_bytes(f) || fmt_dxt(f)) ? OK_ : E_NOTAV;
}
static int STD i_CheckMS(OBJ* o, u32 a, u32 t, u32 f, BOOL w, u32 ms, u32* q) { (void)o; (void)a; (void)t; (void)f; (void)w; if (q) *q = 1; return ms ? E_NOTAV : OK_; }
static int STD i_CheckDS(OBJ* o, u32 a, u32 t, u32 af, u32 rt, u32 ds) { (void)o; (void)a; (void)t; (void)af; (void)rt; return fmt_depth(ds) ? OK_ : E_NOTAV; }
static int STD i_CheckConv(OBJ* o, u32 a, u32 t, u32 s, u32 d) { (void)o; (void)a; (void)t; (void)s; (void)d; return OK_; }
static int STD i_Caps(OBJ* o, u32 a, u32 t, u32* c) { (void)a; (void)t; return d_Caps(o, c); }
static u32 STD i_Monitor(OBJ* o, u32 a) { (void)o; (void)a; return 0x10001; }
// Before anything is shown: a small picture whose result is known. If the graphics unit draws it wrong, the processor draws
static void g9_check(void)
{
    static u32 px[3][32 * 32], got[2][2][3], num[2][2]; static PICTURE p[3]; int i, k, x, y, bad = 0;
    for (i = 0; i < 3; i++)
    {
        IMG* m = &p[i].img[0][0];
        memset(&p[i], 0, sizeof(p[i])); p[i].fmt = F_ARGB; p[i].levels = 1; p[i].linear = i == 2;
        m->bits = (u8*)px[i]; m->w = m->h = 32; m->d = 1; m->pitch = 128; m->slice = 4096;
        for (k = 0; k < 1024; k++) px[i][k] = i ? 0x11111111u : (u32)k * 0x01030507u ^ 0xFF00FF00u;
    }
    for (i = 1; i < 3 && g9.on; i++)            // a target in tiles and one in rows, like the picture for the screen
    {
        CMD* c; VTX* v; SAMPLER* s;
        for (k = 0; k < 2; k++)
        {
            c = &g.cmd[g.ncmd++]; memset(c, 0, sizeof(*c));
            c->rt[0].pic = &p[i]; c->rt[0].bits = (u8*)px[i]; c->rt[0].pitch = 128; c->rt[0].fmt = F_ARGB; c->rt[0].w = c->rt[0].h = 32;
            c->x1 = c->y1 = 32; c->quiet = 1; c->wmask[0] = 15;
            if (!k) { c->clear = 1; c->clearColor = 0x40FF8020; gpu_push(NULL, NULL, NULL, 0, 32, 0); }
        }
        c->nattr = 1; c->areg[0] = R_TEX; c->vsize = 64;
        c->nstage = 1; c->stage[0].op[0] = c->stage[0].op[1] = 2; c->stage[0].arg[0][1] = c->stage[0].arg[1][1] = 2; c->stage[0].result = 1;
        s = &c->samp[0]; s->pic = &p[0]; s->addr[0] = s->addr[1] = s->addr[2] = 3; s->mag = s->min = 1;
        if (!(v = (VTX*)gpu_vtx(4 * 64))) break;
        for (k = 0; k < 4; k++)
        {
            VTX* w = (VTX*)((u8*)v + k * 64); int r = k == 1 || k == 2, b = k >= 2;
            memset(w, 0, 64); w->x = (r ? 32 : 8) - 0.5f; w->y = (b ? 32 : 4) - 0.5f; w->rw = 1; w->a[0][0] = r ? 1 : 0.25f; w->a[0][1] = b ? 1 : 0.125f; w->a[0][3] = 1;
        }
        gpu_tri(v, (VTX*)((u8*)v + 64), (VTX*)((u8*)v + 128), 1); gpu_tri(v, (VTX*)((u8*)v + 128), (VTX*)((u8*)v + 192), 1);
        k = (int)g9.cpuParts;
        gpu_flush();
        if ((int)g9.cpuParts != k) bad = 5000;
        g9_tocpu(&p[i]);
        for (y = 0; y < 32; y++) for (x = 0; x < 32; x++)
        {
            int in = x >= 8 && y >= 4; u32 want = in ? px[0][y * 32 + x] : 0x40FF8020, is = px[i][y * 32 + x], *t = got[i - 1][in];
            if (is == want) continue;
            if (!num[i - 1][in]++) { t[0] = (u32)(y << 8 | x); t[1] = is; t[2] = want; }
            bad++;
        }
    }
    if (g9.on && bad)
    {
        log_hex("d3d9: first check of the graphics unit, wrong points ", (u32)bad); 
        for (i = 0; i < 4; i++) if (num[i >> 1][i & 1])                         // which target, cleared or drawn part, first wrong point
        {
            u32* t = got[i >> 1][i & 1];
            log_hex(i & 2 ? (i & 1 ? "  rows, picture: " : "  rows, cleared: ") : i & 1 ? "  tiles, picture: " : "  tiles, cleared: ", num[i >> 1][i & 1]);
            log_hex("    first at (row, column) ", t[0]); log_hex("    is ", t[1]); log_hex("    should be ", t[2]);
        }
        g9_stop("wrong picture");
    }
    for (i = 0; i < 3; i++) g9_free(&p[i]);
}
static int STD i_CreateDevice(OBJ* o, u32 a, u32 t, void* hwnd, u32 fl, PP* pp, OBJ** out)
{
    (void)o;
    if (a || !pp || !out) return E_CALL;
    *out = NULL;
    if (t != 1) return E_NOTAV;
    if (!gpu_init((int)GetActiveProcessorCount(0))) return E_MEM;
    if (g9_init()) g9_check();
    if (!D.vctx) { if (!(D.vctx = (SHCTX*)mem_new(sizeof(SHCTX)))) return E_MEM; sh_context(D.vctx); }
    D.hwnd = hwnd; D.cflags = fl;
    D.dev.kind = K_DEVICE; D.dev.vt = gs_vt[K_DEVICE]; D.swap.kind = K_SWAP; D.swap.vt = gs_vt[K_SWAP];
    int r = buffers_make(pp);
    if (r) return r;
    D.dev.ref++;
    *out = &D.dev;
    return OK_;
}

// ---------------------------------------------------------------------------------------------------------------
// Tables of methods
// ---------------------------------------------------------------------------------------------------------------
#define V (const void*)
#define UNK V o_QI, V o_AddRef, V o_Release
#define RES UNK, V o_GetDevice, V o_SetPriv, V o_GetPriv, V o_FreePriv, V o_SetPrio, V o_GetPrio, V o_PreLoad, V o_GetType
#define TEX RES, V t_SetLOD, V t_GetLOD, V t_Levels, V t_SetAuto, V t_GetAuto, V t_GenMips
static const void* const vt_d3d[] = { UNK, V d_Ok2, V i_Count, V i_Ident, V i_ModeCount, V i_EnumMode, V i_Mode, V i_CheckType, V i_CheckFormat, V i_CheckMS, V i_CheckDS, V i_CheckConv, V i_Caps, V i_Monitor, V i_CreateDevice };
static const void* const vt_dev[] = {
    V o_QI, V o_AddRef, V d_Release, V d_Coop, V d_TexMem, V d_Ok1, V d_GetD3D, V d_Caps, V d_Mode, V d_Creation, V d_Ok4, V d_CursorPos, V d_ShowCursor, V d_AddSwap, V d_GetSwap, V d_SwapCount,
    V d_Reset, V d_Present, V d_BackBuffer, V d_Raster, V d_Ok2, V d_SetGamma, V d_GetGamma, V d_CreateTexture, V d_CreateVolume, V d_CreateCube, V d_CreateVB, V d_CreateIB, V d_CreateRT, V d_CreateDS,
    V d_UpdateSurface, V d_UpdateTexture, V d_GetRTData, V d_FrontData, V d_StretchRect, V d_ColorFill, V d_CreatePlain, V d_SetRT, V d_GetRT, V d_SetDS, V d_GetDS, V d_Ok1, V d_Ok1, V d_Clear,
    V d_SetTr, V d_GetTr, V d_MulTr, V d_SetVP, V d_GetVP, V d_SetMat, V d_GetMat, V d_SetLight, V d_GetLight, V d_LightOn, V d_GetLightOn, V d_SetClip, V d_GetClip, V d_SetRS, V d_GetRS,
    V d_CreateBlock, V d_BeginBlock, V d_EndBlock, V d_Ok2, V d_GetClipStatus, V d_GetTex, V d_SetTex, V d_GetTS, V d_SetTS, V d_GetSS, V d_SetSS, V d_Validate, V d_Ok3, V d_Ok3, V d_Ok2, V d_GetPal,
    V d_SetScissor, V d_GetScissor, V d_Ok2, V d_Ok1, V d_NPatch, V d_GetNPatch, V d_Draw, V d_DrawIndexed, V d_DrawUP, V d_DrawIndexedUP, V d_Process, V d_CreateDecl, V d_SetDecl, V d_GetDecl,
    V d_SetFVF, V d_GetFVF, V d_CreateVS, V d_SetVS, V d_GetVS, V d_SetVCF, V d_GetVCF, V d_SetVCI, V d_GetVCI, V d_SetVCB, V d_GetVCB, V d_SetStream, V d_GetStream, V d_SetFreq, V d_GetFreq, V d_SetIB, V d_GetIB,
    V d_CreatePS, V d_SetPS, V d_GetPS, V d_SetPCF, V d_GetPCF, V d_SetPCI, V d_GetPCI, V d_SetPCB, V d_GetPCB, V d_Patch, V d_Patch, V d_Ok2, V d_CreateQuery };
static const void* const vt_swap[] = { UNK, V sw_Present, V sw_FrontData, V sw_BackBuffer, V sw_Raster, V sw_Mode, V o_GetDevice, V sw_PP };
static const void* const vt_tex[] = { TEX, V t_Desc, V t_Surface, V t_Lock, V t_Unlock, V t_Dirty };
static const void* const vt_vol[] = { TEX, V v_Desc, V t_Surface, V v_Lock, V t_Unlock, V t_Dirty };
static const void* const vt_cube[] = { TEX, V t_Desc, V c_Surface, V c_Lock, V c_Unlock, V c_Dirty };
static const void* const vt_vb[] = { RES, V b_Lock, V b_Unlock, V vb_Desc };
static const void* const vt_ib[] = { RES, V b_Lock, V b_Unlock, V ib_Desc };
static const void* const vt_surf[] = { RES, V s_Container, V s_Desc, V s_Lock, V s_Unlock, V s_GetDC, V s_ReleaseDC };
static const void* const vt_volume[] = { UNK, V o_GetDevice, V o_SetPriv, V o_GetPriv, V o_FreePriv, V s_Container, V vv_Desc, V vv_Lock, V vv_Unlock };
static const void* const vt_decl[] = { UNK, V o_GetDevice, V de_Get };
static const void* const vt_sh[] = { UNK, V o_GetDevice, V sh_Get };
static const void* const vt_block[] = { UNK, V o_GetDevice, V bl_Capture, V bl_Apply };
static const void* const vt_query[] = { UNK, V o_GetDevice, V q_Type, V q_Size, V q_Issue, V q_Data };
static const void* const* gs_vt[K_COUNT] = { vt_d3d, vt_dev, vt_swap, vt_tex, vt_vol, vt_cube, vt_vb, vt_ib, vt_surf, vt_volume, vt_decl, vt_sh, vt_sh, vt_block, vt_query };
_Static_assert(sizeof(vt_dev) == 119 * 4 && sizeof(vt_d3d) == 17 * 4 && sizeof(vt_tex) == 22 * 4 && sizeof(vt_surf) == 17 * 4, "tables");
_Static_assert(sizeof(LIGHT) == 104 && sizeof(MATERIAL) == 68 && sizeof(PP) == 56, "structures");

// For tests: 1 draws with the graphics unit, 0 with the processor. Returns which one it is now
int STD JG_D3D9Backend(int gpu)
{
    GPIC* p;
    if (g.ntri) gpu_flush();
    for (p = g9.pics; p; p = p->next) g9_tocpu(p->pic);
    if (!gpu) for (p = g9.pics; p; p = p->next) p->pic->cpuNew = 1;
    g9.on = gpu && g9.ready;
    D.dirty = 1;
    return g9.on;
}
OBJ* STD Direct3DCreate9(u32 version)
{
    (void)version;
    D.d3d.kind = K_D3D; D.d3d.vt = gs_vt[K_D3D]; D.d3d.ref++;
    D.pp.windowed = 1;
    return &D.d3d;
}
int STD D3DPERF_BeginEvent(u32 c, const void* n) { (void)c; (void)n; return 0; }
int STD D3DPERF_EndEvent(void) { return 0; }
void STD D3DPERF_SetMarker(u32 c, const void* n) { (void)c; (void)n; }
void STD D3DPERF_SetRegion(u32 c, const void* n) { (void)c; (void)n; }
BOOL STD D3DPERF_QueryRepeatFrame(void) { return 0; }
void STD D3DPERF_SetOptions(u32 o) { (void)o; }
u32 STD D3DPERF_GetStatus(void) { return 0; }
#ifndef __linux__
BOOL STD DllMain(void* h, u32 reason, void* r) { (void)h; (void)reason; (void)r; return 1; }
#endif
