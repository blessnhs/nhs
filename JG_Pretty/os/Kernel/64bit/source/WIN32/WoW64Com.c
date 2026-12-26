#include "WoW64Int.h"
#include "../Window.h"
#include "../AUDIO/hda.h"
#include "../AUDIO/ac97.h"
#include "../USB/usb_audio.h"

// ============================================================================
// DirectDraw, DirectSound, waveOut and multimedia timers for 32-bit programs.
//
// Pictures live in ordinary memory in the format the program asked for (8, 16 or 32 bits per pixel).
// One helper task of the kernel copies the visible picture into the window and mixes the sounds of all
// 32-bit programs. A program that sets a display mode (640x480x8) gets a window that acts as its screen.
// ============================================================================
#define H(name)      static QWORD h32_##name(DWORD* a)

#define DD_OK             0
#define E_NOINTERFACE_    0x80004002U
#define E_FAIL_           0x80004005U
#define E_NOTIMPL_        0x80004001U
#define E_OUTOFMEMORY_    0x8007000EU
#define E_INVALID_        0x80070057U
#define DDERR_NOTFOUND_   0x887600FFU
#define DDERR_NOPALETTE_  0x8876023CU
#define DDERR_NOCOLORKEY_ 0x887600D7U
#define DDERR_NOCLIPPER_  0x887600CDU

enum { K_DDRAW = 1, K_SURF, K_PAL, K_CLIP, K_DSOUND, K_DSBUF };

// What the program sees: the address of a face. Its first DWORD is the 32-bit method table.
typedef struct { DWORD vtbl, self; } FACE;

typedef struct OBJ {
    int  kind;
    volatile int refs;
    struct OBJ *prev, *next;
} OBJ;

typedef struct {
    OBJ    o;
    FACE   face;
    DWORD  e[256];              // 0x00RRGGBB
    BYTE   raw[256][4];         // as given: red, green, blue, flags
    DWORD  caps;
} PAL;

typedef struct { OBJ o; FACE face; DWORD hwnd; } CLIP;

typedef struct SURF {
    OBJ    o;
    FACE   face;
    int    w, h, bpp, pitch;
    BYTE*  bits;
    DWORD  caps, key, keyDst;
    BOOL   hasKey, hasKeyDst;
    PAL*   pal;
    CLIP*  clip;
    struct SURF* back;          // chain of the surfaces for Flip
    int    backCount;
    volatile int locked;
    DWORD  dc, dcBitmap;        // while GetDC is active
} SURF;

typedef struct { OBJ o; FACE face, face2; } DDRAW;
typedef struct { OBJ o; FACE face; } DSOUND;

typedef struct { volatile int refs; DWORD size; BYTE* bytes; } SNDDATA;
typedef struct {
    OBJ      o;
    FACE     face, notifyFace;
    SNDDATA* data;
    DWORD    flags, rate, freq;
    WORD     ch, bits;
    volatile BOOL playing, loop;
    volatile QWORD pos;         // frame << 32
    int      vol, pan;          // hundredths of a decibel, 0 or below for vol
    int      gainL, gainR;      // 65536 = unchanged
    int      notifyCount;
    struct { DWORD off, event; } notify[16];
} SNDBUF;

#define WAVE_QUEUE 64
typedef struct {
    BOOL     used, paused;
    DWORD    handle, cbType, cb, inst;
    DWORD    rate;
    WORD     ch, bits;
    DWORD    q[WAVE_QUEUE];     // WAVEHDR32 addresses
    volatile int head, tail;    // head: next to play, tail: next free
    volatile int told;          // callbacks sent up to here
    QWORD    pos, played;
    int      gainL, gainR;
    DWORD    volume, thread;
} WAVEDEV;

typedef struct { volatile BOOL used; DWORD id, delay, cb, user, flags; } MMTIMER;

typedef struct WOW64_GFX {
    WOW64_STATE* st;
    OBJ     objs;               // list of all objects
    DWORD   vt[8];              // method tables
    DWORD   hwnd, coop;
    int     mw, mh, mbpp;       // 0: normal mode
    SURF*   primary;
    PAL*    lastPal;
    volatile BOOL dirty;
    COLOR   line[2048];
    int     mix[2];
    WAVEDEV wave[4];
    MMTIMER timer[16];
    DWORD   timerThunk, waveThunk, nextTimer;
    BOOL    cursorHidden;
} WOW64_GFX;

static MUTEX         gs_mediaLock;
static volatile int  gs_mediaState;         // 0 nothing yet, 1 being set up, 2 ready
static WOW64_GFX*    gs_media[WIN32_MAX_PROCS];

#define MIX_FRAMES   1024
#define MIX_LEAD     2880                   // 60 ms

void WoW64_LockMedia(BOOL lock)
{
    if (gs_mediaState != 2) return;
    if (lock) Lock(&gs_mediaLock); else Unlock(&gs_mediaLock);
}

static WOW64_GFX* gfx(void) { return wow_state()->gfx; }

// ============================================================================
// Objects
// ============================================================================
static void* obj_new(WOW64_GFX* g, int kind, int size)
{
    OBJ* o = (OBJ*)wow_heap_alloc(g->st, (QWORD)size, TRUE);
    if (!o) return NULL;
    o->kind = kind;
    o->refs = 1;
    Lock(&gs_mediaLock);
    o->next = g->objs.next;
    o->prev = &g->objs;
    if (o->next) o->next->prev = o;
    g->objs.next = o;
    Unlock(&gs_mediaLock);
    return o;
}
static void obj_free(WOW64_GFX* g, OBJ* o)
{
    Lock(&gs_mediaLock);
    o->prev->next = o->next;
    if (o->next) o->next->prev = o->prev;
    o->kind = 0;
    Unlock(&gs_mediaLock);
    wow_heap_free(g->st, o);
}
static void* self_of(DWORD face, int kind)
{
    if (face < 0x1000) return NULL;
    OBJ* o = (OBJ*)P32(((FACE*)P32(face))->self);
    return (o && o->kind == kind) ? o : NULL;
}

static void surf_release(WOW64_GFX* g, SURF* s);
static void pal_release(WOW64_GFX* g, PAL* p)
{
    if (!p || __sync_sub_and_fetch(&p->o.refs, 1) > 0) return;
    Lock(&gs_mediaLock);
    if (g->lastPal == p) g->lastPal = NULL;
    Unlock(&gs_mediaLock);
    obj_free(g, &p->o);
}
static void clip_release(WOW64_GFX* g, CLIP* c)
{
    if (c && __sync_sub_and_fetch(&c->o.refs, 1) <= 0) obj_free(g, &c->o);
}
static void surf_release(WOW64_GFX* g, SURF* s)
{
    if (!s || __sync_sub_and_fetch(&s->o.refs, 1) > 0) return;
    Lock(&gs_mediaLock);
    if (g->primary == s) g->primary = NULL;
    Unlock(&gs_mediaLock);
    SURF* b = s->back;
    s->back = NULL;
    if (s->caps & 0x200) surf_release(g, b); else if (b && !(b->caps & 0x200)) surf_release(g, b);
    pal_release(g, s->pal);
    clip_release(g, s->clip);
    if (s->bits) wow_heap_free(g->st, s->bits);
    obj_free(g, &s->o);
}

static BOOL is_iid(DWORD p, DWORD first) { return p && *(DWORD*)P32(p) == first; }

// ============================================================================
// Pixels
// ============================================================================
static DWORD px_get(const SURF* s, const BYTE* row, int x)
{
    if (s->bpp == 8) return row[x];
    if (s->bpp == 16) return ((const WORD*)row)[x];
    if (s->bpp == 24) return row[x * 3] | ((DWORD)row[x * 3 + 1] << 8) | ((DWORD)row[x * 3 + 2] << 16);
    return ((const DWORD*)row)[x];
}
static void px_put(const SURF* s, BYTE* row, int x, DWORD v)
{
    if (s->bpp == 8) row[x] = (BYTE)v;
    else if (s->bpp == 16) ((WORD*)row)[x] = (WORD)v;
    else if (s->bpp == 24) { row[x * 3] = (BYTE)v; row[x * 3 + 1] = (BYTE)(v >> 8); row[x * 3 + 2] = (BYTE)(v >> 16); }
    else ((DWORD*)row)[x] = v;
}
static DWORD c565(DWORD v)
{
    DWORD r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
    return (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
}
static PAL* pal_for(WOW64_GFX* g, const SURF* s)
{
    if (s->pal) return s->pal;
    if (g->primary && g->primary->pal) return g->primary->pal;
    return g->lastPal;
}
static DWORD px_rgb(const SURF* s, const DWORD* pal, DWORD v)
{
    if (s->bpp == 8) return pal ? pal[v & 255] : (v & 255) * 0x010101U;
    if (s->bpp == 16) return c565(v);
    return v & 0xFFFFFF;
}
static DWORD px_from(const SURF* d, const DWORD* pal, DWORD c)
{
    if (d->bpp == 16) return ((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x1F);
    if (d->bpp != 8) return c & 0xFFFFFF;
    if (!pal) return c & 255;
    int i, best = 0, bd = 0x7FFFFFFF;
    for (i = 0; i < 256; i++)
    {
        int r = (int)((pal[i] >> 16) & 255) - (int)((c >> 16) & 255), g = (int)((pal[i] >> 8) & 255) - (int)((c >> 8) & 255), b = (int)(pal[i] & 255) - (int)(c & 255);
        int dd = r * r + g * g + b * b;
        if (dd < bd) { bd = dd; best = i; if (!dd) break; }
    }
    return (DWORD)best;
}

typedef struct { int l, t, r, b; } RC;

static void touched(WOW64_GFX* g, const SURF* s) { if (s == g->primary) g->dirty = TRUE; }

static void fill(WOW64_GFX* g, SURF* s, RC d, DWORD v)
{
    int x, y;
    if (d.l < 0) d.l = 0;
    if (d.t < 0) d.t = 0;
    if (d.r > s->w) d.r = s->w;
    if (d.b > s->h) d.b = s->h;
    if (d.l >= d.r) return;
    for (y = d.t; y < d.b; y++)
    {
        BYTE* row = s->bits + (long)y * s->pitch;
        if (s->bpp == 8) MemSet(row + d.l, (BYTE)v, d.r - d.l);
        else for (x = d.l; x < d.r; x++) px_put(s, row, x, v);
    }
    touched(g, s);
}

static void blit(WOW64_GFX* g, SURF* d, RC dr, SURF* s, RC sr, BOOL useKey, DWORD key)
{
    int dw = dr.r - dr.l, dh = dr.b - dr.t, sw = sr.r - sr.l, sh = sr.b - sr.t, x, y;
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
    BOOL scale = (dw != sw || dh != sh) ? TRUE : FALSE;
    int x0 = dr.l < 0 ? -dr.l : 0, y0 = dr.t < 0 ? -dr.t : 0;
    int x1 = dr.r > d->w ? d->w - dr.l : dw, y1 = dr.b > d->h ? d->h - dr.t : dh;
    BOOL same = (s->bpp == d->bpp) ? TRUE : FALSE;
    PAL *sp = pal_for(g, s), *dp = pal_for(g, d);
    int bytes = d->bpp / 8;
    if (!scale)
    {
        if (sr.l + x0 < 0) x0 = -sr.l;
        if (sr.t + y0 < 0) y0 = -sr.t;
        if (sr.l + x1 > s->w) x1 = s->w - sr.l;
        if (sr.t + y1 > s->h) y1 = s->h - sr.t;
    }
    if (x0 >= x1 || y0 >= y1) return;
    BOOL up = (s->bits == d->bits && dr.t > sr.t) ? TRUE : FALSE;
    for (y = y0; y < y1; y++)
    {
        int yy = up ? y1 - 1 - (y - y0) : y;
        int sy = sr.t + (scale ? (int)((long)yy * sh / dh) : yy);
        if (sy < 0 || sy >= s->h) continue;
        const BYTE* sl = s->bits + (long)sy * s->pitch;
        BYTE* dl = d->bits + (long)(dr.t + yy) * d->pitch;
        if (same && !scale && !useKey)
        {
            int n = (x1 - x0) * bytes, i;
            const BYTE* f = sl + (sr.l + x0) * bytes;
            BYTE* t = dl + (dr.l + x0) * bytes;
            if (t > f && t < f + n) for (i = n - 1; i >= 0; i--) t[i] = f[i];
            else if (t < f && t + n > f) for (i = 0; i < n; i++) t[i] = f[i];
            else MemCpy(t, f, n);
            continue;
        }
        for (x = x0; x < x1; x++)
        {
            int sx = sr.l + (scale ? (int)((long)x * sw / dw) : x);
            if (sx < 0 || sx >= s->w) continue;
            DWORD v = px_get(s, sl, sx);
            if (useKey && v == key) continue;
            if (!same) v = px_from(d, dp ? dp->e : NULL, px_rgb(s, sp ? sp->e : NULL, v));
            px_put(d, dl, dr.l + x, v);
        }
    }
    touched(g, d);
}

// ============================================================================
// Helper task: pictures
// ============================================================================
static DWORD media_hwnd(WOW64_GFX* g)
{
    WIN32_PROCESS* p = g->st->proc;
    if (p->fsW) return A32(p->fsHwnd);
    if (g->primary && g->primary->clip && g->primary->clip->hwnd) return g->primary->clip->hwnd;
    return g->hwnd ? g->hwnd : A32(p->activeHwnd);
}

// Returns the window whose picture has to be sent to the screen
static QWORD present(WOW64_GFX* g)
{
    WIN32_PROCESS* p = g->st->proc;
    SURF* s = g->primary;
    WIN32_WINDOW* pw = Win32_GetWindowByHwnd(p, P32(media_hwnd(g)));
    int x, y, i, k;
    if (!s || !s->bits || !pw || pw->isChild || pw->jgWinId == WINDOW_INVALIDID || !pw->visible) return WINDOW_INVALIDID;
    PAL* pal = pal_for(g, s);
    const DWORD* pe = pal ? pal->e : NULL;
    WINDOW* w = GetWindowWithWindowLock(pw->jgWinId);
    if (!w) return WINDOW_INVALIDID;
    QWORD id = pw->jgWinId;
    int stride = w->stArea.iX2 - w->stArea.iX1 + 1, height = w->stArea.iY2 - w->stArea.iY1 + 1;
    int cw = stride - 4, ch = height - WINDOW_TITLEBAR_HEIGHT - 2, sx = 0, sy = 0, sc = 1;
    if (p->fsW) sc = p->fsScale > 0 ? p->fsScale : 1;
    else { sx = w->stArea.iX1 + 2; sy = w->stArea.iY1 + WINDOW_TITLEBAR_HEIGHT; }
    int n = s->w - sx, rows = s->h - sy;
    if (n > cw / sc) n = cw / sc;
    if (rows > ch / sc) rows = ch / sc;
    if (n > 2048 / sc) n = 2048 / sc;
    if (w->pstWindowBuffer && n > 0)
        for (y = 0; y < rows; y++)
        {
            if (sy + y < 0) continue;
            const BYTE* row = s->bits + (long)(sy + y) * s->pitch;
            COLOR* o = g->line;
            int from = sx < 0 ? -sx : 0;
            for (x = 0; x < from && x < n; x++) for (k = 0; k < sc; k++) *o++ = 0;
            if (s->bpp == 8 && pe && sc == 2)
                for (; x < n; x++) { COLOR c = (COLOR)pe[row[sx + x]]; o[0] = c; o[1] = c; o += 2; }
            else
                for (; x < n; x++) { COLOR c = (COLOR)px_rgb(s, pe, px_get(s, row, sx + x)); for (k = 0; k < sc; k++) *o++ = c; }
            for (i = 0; i < sc; i++)
                MemCpy(w->pstWindowBuffer + (long)(WINDOW_TITLEBAR_HEIGHT + y * sc + i) * stride + 2, g->line, n * sc * (int)sizeof(COLOR));
        }
    Unlock(&w->stLock);
    return id;
}

// The mouse pointer of the desktop is not drawn over a program that hides it or draws its own
static void cursor_mode(void)
{
    static BOOL s_on;
    QWORD top = GetTopWindowID();
    int i;
    for (i = 0; i < WIN32_MAX_PROCS; i++)
    {
        WOW64_GFX* g = gs_media[i];
        if (!g || !(g->st->proc->cursorNone || g->st->proc->cursorShowCount < 0)) continue;
        WIN32_WINDOW* w = Win32_GetWindowByHwnd(g->st->proc, P32(media_hwnd(g)));
        RECT r;
        if (!w || w->isChild || w->jgWinId != top || !GetWindowArea(top, &r)) continue;
        r.iX1 += 2; r.iX2 -= 2; r.iY1 += WINDOW_TITLEBAR_HEIGHT; r.iY2 -= 2;
        SetCursorHiddenArea(&r);
        s_on = TRUE;
        return;
    }
    if (s_on) { SetCursorHiddenArea(NULL); s_on = FALSE; }
}

// ============================================================================
// Helper task: sound
// ============================================================================
static int gs_acc[MIX_FRAMES * 2];
static short gs_pcm[MIX_FRAMES * 2];

static inline int sample(const BYTE* d, WORD bits, DWORD i)
{
    return bits == 8 ? ((int)d[i] - 128) << 8 : ((const short*)d)[i];
}

// Adds sound to gs_acc from *pos on. Returns the number of output frames until the end of the data
static int mix_pcm(const BYTE* d, DWORD frames, WORD ch, WORD bits, DWORD rate, QWORD* pos, int from, BOOL loop, int gl, int gr)
{
    QWORD step = ((QWORD)rate << 32) / 48000, at = *pos, end = (QWORD)frames << 32;
    int i;
    for (i = from; i < MIX_FRAMES; i++)
    {
        if (at >= end)
        {
            if (!loop) break;
            at %= end;
        }
        if (gl | gr)
        {
            DWORD f = (DWORD)(at >> 32), n = f + 1;
            int fr = (int)((at >> 17) & 0x7FFF), l, r;
            if (n >= frames) n = loop ? 0 : f;
            if (ch == 2)
            {
                l = sample(d, bits, f * 2); l += ((sample(d, bits, n * 2) - l) * fr) >> 15;
                r = sample(d, bits, f * 2 + 1); r += ((sample(d, bits, n * 2 + 1) - r) * fr) >> 15;
            }
            else { l = sample(d, bits, f); l += ((sample(d, bits, n) - l) * fr) >> 15; r = l; }
            gs_acc[i * 2] += (int)(((long)l * gl) >> 16);
            gs_acc[i * 2 + 1] += (int)(((long)r * gr) >> 16);
        }
        at += step;
    }
    *pos = at;
    return i;
}

static void set_event(WIN32_PROCESS* p, DWORD h)
{
    DWORD i = h - 0x8400U;
    if (i < WIN32_MAX_SYNCOBJS && p->syncObjs[i].used) p->syncObjs[i].signaled = 1;
}

static BOOL mix_program(WOW64_GFX* g)
{
    OBJ* o;
    BOOL any = FALSE;
    int i;
    for (o = g->objs.next; o; o = o->next)
    {
        SNDBUF* b = (SNDBUF*)o;
        if (o->kind != K_DSBUF || !b->playing || !b->data) continue;
        DWORD bpf = b->ch * (b->bits / 8), frames = b->data->size / bpf;
        if (!frames) { b->playing = FALSE; continue; }
        QWORD before = b->pos, at = before;
        int n = mix_pcm(b->data->bytes, frames, b->ch, b->bits, b->freq, &at, 0, b->loop, b->gainL, b->gainR);
        if (n < MIX_FRAMES) { b->playing = FALSE; at = 0; }
        b->pos = at;
        for (i = 0; i < b->notifyCount; i++)
        {
            DWORD off = b->notify[i].off, f0 = (DWORD)(before >> 32) * bpf, f1 = (DWORD)(at >> 32) * bpf;
            if (off == 0xFFFFFFFFU ? !b->playing : (f1 >= f0 && b->playing) ? (off >= f0 && off < f1) : (off >= f0 || (b->playing && off < f1)))
                set_event(g->st->proc, b->notify[i].event);
        }
        any = TRUE;
    }
    for (i = 0; i < 4; i++)
    {
        WAVEDEV* w = &g->wave[i];
        int at = 0;
        if (!w->used || w->paused) continue;
        while (at < MIX_FRAMES && w->head != w->tail)
        {
            DWORD* h = (DWORD*)P32(w->q[w->head]);          // { data, bytes, recorded, user, flags, loops, ... }
            DWORD bpf = w->ch * (w->bits / 8), frames = h[1] / bpf;
            int n = frames ? mix_pcm(P32(h[0]), frames, w->ch, w->bits, w->rate, &w->pos, at, FALSE, w->gainL, w->gainR) : at;
            any = TRUE;
            if (n >= MIX_FRAMES && w->pos < ((QWORD)frames << 32)) break;
            at = n;
            w->pos = 0;
            w->played += h[1];
            h[4] = (h[4] & ~0x10U) | 1;                     // done
            __atomic_store_n(&w->head, (w->head + 1) % WAVE_QUEUE, __ATOMIC_RELEASE);
            if (w->cbType == 0x50000) set_event(g->st->proc, w->cb);
        }
    }
    return any;
}

static void play_chunk(void)
{
    int i;
    for (i = 0; i < MIX_FRAMES * 2; i++)
        gs_pcm[i] = (short)(gs_acc[i] > 32767 ? 32767 : gs_acc[i] < -32768 ? -32768 : gs_acc[i]);
    if (HDA_IsAvailable() && HDA_PlayPCM(gs_pcm, sizeof(gs_pcm), 48000, 2, 16)) return;
    if (AC97_IsAvailable() && AC97_PlayPCM(gs_pcm, sizeof(gs_pcm), 48000, 2, 16)) return;
    if (USB_Audio_IsAvailable()) USB_Audio_PlayPCM(gs_pcm, sizeof(gs_pcm), 48000, 2, 16);
}

static void media_task(void)
{
    QWORD start = 0, produced = 0, now, drawn[WIN32_MAX_PROCS];
    BOOL running = FALSE;
    int i;
    MemSet(drawn, 0, sizeof(drawn));
    while (1)
    {
        BOOL busy = FALSE;
        Lock(&gs_mediaLock);
        now = GetTickCount();
        for (i = 0; i < WIN32_MAX_PROCS; i++)
        {
            WOW64_GFX* g = gs_media[i];
            if (!g) continue;
            busy = TRUE;
            // Pictures: when something was drawn, at most about 100 per second
            if (g->primary && (g->dirty || (g->primary->locked && now - drawn[i] >= 33)) && now - drawn[i] >= 10)
            {
                g->dirty = FALSE;
                drawn[i] = now;
                QWORD id = present(g);
                if (id != WINDOW_INVALIDID)
                {
                    // Takes long. The program must be able to draw the next picture meanwhile.
                    Unlock(&gs_mediaLock);
                    UpdateScreenByID(id);
                    Lock(&gs_mediaLock);
                }
            }
        }
        if (busy) cursor_mode();
        if (running && (now - start) * 48 > produced + 24000) running = FALSE;      // we were stopped for a long time
        for (i = 0; i < 8; i++)
        {
            int k;
            BOOL any = FALSE;
            if (running && (now - start) * 48 + MIX_LEAD < produced + MIX_FRAMES) break;
            MemSet(gs_acc, 0, sizeof(gs_acc));
            for (k = 0; k < WIN32_MAX_PROCS; k++) if (gs_media[k]) any |= mix_program(gs_media[k]);
            if (!any) { running = FALSE; break; }
            if (!running) { running = TRUE; start = now; produced = 0; }
            play_chunk();
            produced += MIX_FRAMES;
        }
        Unlock(&gs_mediaLock);
        Sleep(busy ? 3 : 50);
    }
}

static BOOL media_start(void)
{
    if (__sync_bool_compare_and_swap(&gs_mediaState, 0, 1))
    {
        InitializeMutex(&gs_mediaLock);
        __atomic_store_n(&gs_mediaState, 2, __ATOMIC_RELEASE);
        if (!CreateTask(TASK_FLAGS_MEDIUM | TASK_FLAGS_PROCESS | TASK_FLAGS_SYSTEM, 0, 0, (QWORD)media_task, TASK_LOADBALANCINGID))
            DebugLog_Write("WOW64", "The picture and sound task could not be started");
    }
    while (gs_mediaState != 2) Sleep(1);
    return TRUE;
}

// ============================================================================
// IDirectDraw
// ============================================================================
static BOOL has_mode_window(WOW64_GFX* g)
{
    WIN32_PROCESS* p = g->st->proc;
    DWORD h = g->hwnd && Win32_GetWindowByHwnd(p, P32(g->hwnd)) ? g->hwnd : A32(p->activeHwnd);
    if (!Win32_GetWindowByHwnd(p, P32(h))) return FALSE;
    Win32_SetFullScreen(p, P32(h), g->mw, g->mh);
    p->fsBpp = g->mbpp;
    return p->fsW ? TRUE : FALSE;
}
static void leave_mode(WOW64_GFX* g)
{
    if (!g->mw) return;
    g->mw = g->mh = g->mbpp = 0;
    Win32_SetFullScreen(g->st->proc, NULL, 0, 0);
}
static void dd_free(WOW64_GFX* g, DDRAW* d)
{
    obj_free(g, &d->o);
    leave_mode(g);
}
static DWORD dd_new(DWORD out)
{
    WOW64_GFX* g = gfx();
    DDRAW* d = (DDRAW*)obj_new(g, K_DDRAW, sizeof(DDRAW));
    if (!d) return E_OUTOFMEMORY_;
    d->face.vtbl = g->vt[0]; d->face2.vtbl = g->vt[1];
    d->face.self = d->face2.self = A32(d);
    *(DWORD*)P32(out) = A32(&d->face);
    return DD_OK;
}
H(DirectDrawCreate)   { return a[1] ? dd_new(a[1]) : E_INVALID_; }
H(DirectDrawCreateEx) { if (a[1]) *(DWORD*)P32(a[1]) = 0; return E_NOINTERFACE_; }
H(DirectDrawEnumerateA)
{
    static const char desc[] = "Primary Display Driver", name[] = "display";
    DWORD c[4] = { 0, A32(desc), A32(name), a[1] };
    WoW64_Call32(a[0], 4, c);
    return DD_OK;
}
#define DD    DDRAW* d = (DDRAW*)self_of(a[0], K_DDRAW); WOW64_GFX* g = gfx(); (void)g; if (!d) return E_INVALID_
H(dd_QI)
{
    DD;
    if (!a[2]) return E_INVALID_;
    *(DWORD*)P32(a[2]) = 0;
    if (is_iid(a[1], 0xB3A6F3E0U)) *(DWORD*)P32(a[2]) = A32(&d->face2);
    else if (is_iid(a[1], 0) || is_iid(a[1], 0x6C14DB80U)) *(DWORD*)P32(a[2]) = A32(&d->face);
    else return E_NOINTERFACE_;
    __sync_add_and_fetch(&d->o.refs, 1);
    return DD_OK;
}
H(dd_AddRef)  { DD; return (DWORD)__sync_add_and_fetch(&d->o.refs, 1); }
H(dd_Release) { DD; int r = __sync_sub_and_fetch(&d->o.refs, 1); if (r <= 0) { dd_free(g, d); return 0; } return (DWORD)r; }
H(dd_CreateClipper)
{
    DD;
    CLIP* c = (CLIP*)obj_new(g, K_CLIP, sizeof(CLIP));
    if (!c) return E_OUTOFMEMORY_;
    c->face.vtbl = g->vt[4]; c->face.self = A32(c);
    *(DWORD*)P32(a[2]) = A32(&c->face);
    return DD_OK;
}
static void pal_set(PAL* p, DWORD first, DWORD count, const BYTE* e)
{
    DWORD i;
    for (i = 0; i < count && first + i < 256; i++, e += 4)
    {
        MemCpy(p->raw[first + i], e, 4);
        p->e[first + i] = ((DWORD)e[0] << 16) | ((DWORD)e[1] << 8) | e[2];
    }
}
H(dd_CreatePalette)
{
    DD;
    PAL* p = (PAL*)obj_new(g, K_PAL, sizeof(PAL));
    if (!p) return E_OUTOFMEMORY_;
    p->face.vtbl = g->vt[3]; p->face.self = A32(p);
    p->caps = a[1];
    if (a[2]) pal_set(p, 0, (a[1] & 1) ? 16 : 256, (BYTE*)P32(a[2]));
    *(DWORD*)P32(a[3]) = A32(&p->face);
    return DD_OK;
}
static void put_format(DWORD* f, int bpp)
{
    MemSet(f, 0, 32);
    f[0] = 32; f[1] = bpp == 8 ? 0x60 : 0x40; f[3] = (DWORD)bpp;
    if (bpp == 16) { f[4] = 0xF800; f[5] = 0x07E0; f[6] = 0x1F; }
    else if (bpp > 16) { f[4] = 0xFF0000; f[5] = 0xFF00; f[6] = 0xFF; }
}
static void put_desc(DWORD* o, const SURF* s, BOOL bits)
{
    DWORD size = o[0];
    if (size != 124) size = 108;
    MemSet(o, 0, (int)size);
    o[0] = size;
    o[1] = 1 | 2 | 4 | 8 | 0x1000 | (bits ? 0x800 : 0) | (s->backCount ? 0x20 : 0);
    o[2] = (DWORD)s->h; o[3] = (DWORD)s->w; o[4] = (DWORD)s->pitch; o[5] = (DWORD)s->backCount;
    o[9] = bits ? A32(s->bits) : 0;
    put_format(o + 18, s->bpp);
    o[26] = s->caps;
}
static SURF* surf_new(WOW64_GFX* g, int w, int h, int bpp, DWORD caps)
{
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return NULL;
    SURF* s = (SURF*)obj_new(g, K_SURF, sizeof(SURF));
    if (!s) return NULL;
    s->face.vtbl = g->vt[2]; s->face.self = A32(s);
    s->w = w; s->h = h; s->bpp = bpp; s->caps = caps;
    s->pitch = (w * (bpp / 8) + 7) & ~7;
    s->bits = (BYTE*)wow_heap_alloc(g->st, (QWORD)s->pitch * h, TRUE);
    if (!s->bits) { obj_free(g, &s->o); return NULL; }
    return s;
}
static void screen_mode(WOW64_GFX* g, int* w, int* h, int* bpp)
{
    if (g->mw) { *w = g->mw; *h = g->mh; *bpp = g->mbpp; return; }
    RECT r;
    GetScreenArea(&r);
    *w = GetRectangleWidth(&r); *h = GetRectangleHeight(&r); *bpp = 32;
}
H(dd_CreateSurface)
{
    DD;
    DWORD* ds = (DWORD*)P32(a[1]);
    int w, h, bpp, i;
    if (!ds || !a[2]) return E_INVALID_;
    *(DWORD*)P32(a[2]) = 0;
    DWORD caps = (ds[1] & 1) ? ds[26] : 0x40;
    screen_mode(g, &w, &h, &bpp);
    if (caps & 0x200)
    {
        if (g->mw && !g->st->proc->fsW) has_mode_window(g);
        int backs = (ds[1] & 0x20) ? (int)ds[5] : 0;
        if (backs > 4) return E_OUTOFMEMORY_;
        SURF* s = surf_new(g, w, h, bpp, caps | 0x4000 | 0x8000 | (backs ? 0x20 : 0));
        if (!s) return E_OUTOFMEMORY_;
        SURF* last = s;
        s->backCount = backs;
        for (i = 0; i < backs; i++)
        {
            SURF* b = surf_new(g, w, h, bpp, 0x4000 | 0x18 | (i ? 0 : 4));
            if (!b) { surf_release(g, s); return E_OUTOFMEMORY_; }
            last->back = b;
            last = b;
        }
        Lock(&gs_mediaLock);
        g->primary = s;
        g->dirty = TRUE;
        Unlock(&gs_mediaLock);
        *(DWORD*)P32(a[2]) = A32(&s->face);
        return DD_OK;
    }
    if (caps & 0x20000) return E_INVALID_;                  // Z buffers
    if ((ds[1] & 6) == 6) { h = (int)ds[2]; w = (int)ds[3]; }
    if (ds[1] & 0x1000)
    {
        if (ds[19] & 0x20) bpp = 8;
        else if (ds[19] & 4) return 0x88760091U;            // DDERR_INVALIDPIXELFORMAT: compressed formats
        else if (ds[21]) bpp = ds[21] == 15 ? 16 : (int)ds[21];
        if (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) return 0x88760091U;
    }
    SURF* s = surf_new(g, w, h, bpp, (caps & 0x4800) ? caps : caps | 0x4000);
    if (!s) return E_OUTOFMEMORY_;
    if (ds[1] & 0x10000) { s->hasKey = TRUE; s->key = ds[16]; }
    *(DWORD*)P32(a[2]) = A32(&s->face);
    return DD_OK;
}
H(dd_EnumDisplayModes)                                      // (this, flags, desc, context, callback)
{
    DD;
    static const WORD size[][2] = { { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1280, 1024 } };
    static const BYTE depth[] = { 8, 16, 32 };
    DWORD* want = (DWORD*)P32(a[2]);
    DWORD ds[27], c[2] = { A32(ds), a[3] };
    int i, k;
    for (k = 0; k < 3; k++)
        for (i = 0; i < 4; i++)
        {
            if (want && (want[1] & 4) && want[3] != size[i][0]) continue;
            if (want && (want[1] & 2) && want[2] != size[i][1]) continue;
            if (want && (want[1] & 0x1000) && want[21] != depth[k]) continue;
            MemSet(ds, 0, sizeof(ds));
            ds[0] = 108; ds[1] = 2 | 4 | 8 | 0x1000 | 0x40000;
            ds[2] = size[i][1]; ds[3] = size[i][0]; ds[4] = (DWORD)size[i][0] * depth[k] / 8; ds[6] = 60;
            put_format(ds + 18, depth[k]);
            if (!WoW64_Call32(a[4], 2, c)) return DD_OK;
        }
    return DD_OK;
}
H(dd_GetCaps)
{
    DD;
    int i;
    for (i = 1; i <= 2; i++)
    {
        DWORD* c = (DWORD*)P32(a[i]);
        if (!c) continue;
        DWORD size = c[0];
        if (size < 128 || size > 1024) size = 316;
        MemSet(c, 0, (int)size);
        c[0] = size;
        c[1] = 0x40 | 0x200 | 0x400000 | 0x4000000 | 0x100000 | 0x80;       // blit, stretch, colour key, fill, ...
        c[3] = 0x200;                                       // source colour key
        c[6] = 4 | 0x10 | 0x40;                             // 8-bit palettes
        c[15] = 64 * 1024 * 1024; c[16] = 48 * 1024 * 1024;
        if (size >= 124) c[30] = 0x200 | 0x40 | 0x800 | 0x4000 | 0x10 | 8 | 4;
    }
    return DD_OK;
}
H(dd_GetDisplayMode)
{
    DD;
    DWORD* o = (DWORD*)P32(a[1]);
    int w, h, bpp;
    screen_mode(g, &w, &h, &bpp);
    DWORD size = o[0] == 124 ? 124 : 108;
    MemSet(o, 0, (int)size);
    o[0] = size; o[1] = 2 | 4 | 8 | 0x1000 | 0x40000;
    o[2] = (DWORD)h; o[3] = (DWORD)w; o[4] = (DWORD)(w * bpp / 8); o[6] = 60;
    put_format(o + 18, bpp);
    return DD_OK;
}
H(dd_GetFourCC)  { if (a[1]) *(DWORD*)P32(a[1]) = 0; return DD_OK; }
H(dd_GetGDI)
{
    DD;
    if (!g->primary) return DDERR_NOTFOUND_;
    __sync_add_and_fetch(&g->primary->o.refs, 1);
    *(DWORD*)P32(a[1]) = A32(&g->primary->face);
    return DD_OK;
}
H(dd_Monitor)    { *(DWORD*)P32(a[1]) = 60; return DD_OK; }
H(dd_ScanLine)   { *(DWORD*)P32(a[1]) = (DWORD)((GetTickCount() % 16) * 30); return DD_OK; }
H(dd_VBStatus)   { *(DWORD*)P32(a[1]) = (GetTickCount() % 16) < 2 ? 1 : 0; return DD_OK; }
H(dd_WaitVB)     { (void)a; QWORD t = GetTickCount(); Sleep(16 - t % 16); return DD_OK; }
H(dd_Restore)    { DD; leave_mode(g); return DD_OK; }
H(dd_SetCoop)
{
    DD;
    g->coop = a[2];
    if (a[1]) g->hwnd = a[1];
    if (!(a[2] & 0x10)) leave_mode(g);
    return DD_OK;
}
H(dd_SetMode)
{
    DD;
    RECT r;
    GetScreenArea(&r);
    int w = (int)a[1], h = (int)a[2], bpp = (int)a[3];
    if (w < 320 || h < 200 || w > GetRectangleWidth(&r) || h > GetRectangleHeight(&r) || (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32))
        return 0x88760078U;                                 // DDERR_INVALIDMODE
    g->mw = w; g->mh = h; g->mbpp = bpp;
    has_mode_window(g);
    DebugLog_Write("WOW64", "Display mode %dx%dx%d, scale %d", w, h, bpp, g->st->proc->fsScale);
    if (g->st->proc->fsW) wow_activate_window(A32(g->st->proc->fsHwnd));
    return DD_OK;
}
H(dd_VidMem)     { if (a[2]) *(DWORD*)P32(a[2]) = 64 * 1024 * 1024; if (a[3]) *(DWORD*)P32(a[3]) = 48 * 1024 * 1024; return DD_OK; }
H(ok)            { (void)a; return DD_OK; }
H(notimpl)       { (void)a; return E_NOTIMPL_; }

// ============================================================================
// IDirectDrawSurface
// ============================================================================
#define SF    SURF* s = (SURF*)self_of(a[0], K_SURF); WOW64_GFX* g = gfx(); (void)g; if (!s) return E_INVALID_
H(sf_QI)
{
    SF;
    if (!a[2]) return E_INVALID_;
    *(DWORD*)P32(a[2]) = 0;
    if (!is_iid(a[1], 0) && !is_iid(a[1], 0x6C14DB81U) && !is_iid(a[1], 0x57805885U) && !is_iid(a[1], 0xDA044E00U)) return E_NOINTERFACE_;
    __sync_add_and_fetch(&s->o.refs, 1);
    *(DWORD*)P32(a[2]) = A32(&s->face);
    return DD_OK;
}
H(sf_AddRef)  { SF; return (DWORD)__sync_add_and_fetch(&s->o.refs, 1); }
H(sf_Release) { SF; int r = s->o.refs - 1; surf_release(g, s); return (DWORD)(r < 0 ? 0 : r); }
H(sf_AddAttached)
{
    SF;
    SURF* b = (SURF*)self_of(a[1], K_SURF);
    if (!b) return E_INVALID_;
    if (s->back) return DD_OK;
    __sync_add_and_fetch(&b->o.refs, 1);
    s->back = b;
    s->backCount = 1;
    return DD_OK;
}
static RC rect_or(DWORD p, const SURF* s)
{
    RC r = { 0, 0, s->w, s->h };
    if (p) MemCpy(&r, P32(p), 16);
    return r;
}
static DWORD do_blt(WOW64_GFX* g, SURF* s, DWORD dst, DWORD srcFace, DWORD src, DWORD flags, DWORD fxp)
{
    RC d = rect_or(dst, s);
    DWORD* fx = (DWORD*)P32(fxp);
    if (flags & 0x400) { if (fx) fill(g, s, d, fx[20]); return DD_OK; }
    SURF* f = (SURF*)self_of(srcFace, K_SURF);
    if ((flags & 0x20000) && fx && !f) { fill(g, s, d, fx[2] == 0x00FF0062U ? 0xFFFFFFFFU : 0); return DD_OK; }
    if (!f) return DD_OK;
    if (flags & 0x8000) { if (!f->hasKey) return DDERR_NOCOLORKEY_; blit(g, s, d, f, rect_or(src, f), TRUE, f->key); }
    else if ((flags & 0x10000) && fx) blit(g, s, d, f, rect_or(src, f), TRUE, fx[23]);
    else blit(g, s, d, f, rect_or(src, f), FALSE, 0);
    return DD_OK;
}
H(sf_Blt)     { SF; return do_blt(g, s, a[1], a[2], a[3], a[4], a[5]); }
H(sf_BltBatch)
{
    SF;
    DWORD i, *b = (DWORD*)P32(a[1]);                        // { dest rect, source, source rect, flags, effects }
    for (i = 0; b && i < a[2]; i++, b += 5) do_blt(g, s, b[0], b[1], b[2], b[3], b[4]);
    return DD_OK;
}
H(sf_BltFast)
{
    SF;
    SURF* f = (SURF*)self_of(a[3], K_SURF);
    if (!f) return E_INVALID_;
    RC sr = rect_or(a[4], f), d = { (int)a[1], (int)a[2], (int)a[1] + sr.r - sr.l, (int)a[2] + sr.b - sr.t };
    if ((a[5] & 1) && !f->hasKey) return DDERR_NOCOLORKEY_;
    blit(g, s, d, f, sr, (a[5] & 1) ? TRUE : FALSE, f->key);
    return DD_OK;
}
H(sf_DelAttached) { SF; SURF* b = s->back; if (b && !(s->caps & 0x200)) { s->back = NULL; surf_release(g, b); } return DD_OK; }
H(sf_EnumAttached)
{
    SF;
    DWORD ds[27];
    SURF* b = s->back;
    if (!b) return DD_OK;
    ds[0] = 108;
    put_desc(ds, b, FALSE);
    __sync_add_and_fetch(&b->o.refs, 1);
    DWORD c[3] = { A32(&b->face), A32(ds), a[1] };
    WoW64_Call32(a[2], 3, c);
    return DD_OK;
}
H(sf_Flip)
{
    SF;
    SURF* b = s->back;
    if (!b) return 0x88760211U;                             // DDERR_NOTFLIPPABLE
    Lock(&gs_mediaLock);
    BYTE* first = s->bits;
    SURF* c = s;
    for (; c->back && c->back != s; c = c->back) c->bits = c->back->bits;
    c->bits = first;
    g->dirty = TRUE;
    Unlock(&gs_mediaLock);
    // Windows waits here for the next picture of the screen
    static volatile QWORD s_last;
    QWORD now = GetTickCount();
    if (now - s_last < 16) Sleep(16 - (now - s_last));
    s_last = GetTickCount();
    return DD_OK;
}
H(sf_GetAttached)
{
    SF;
    if (!a[2]) return E_INVALID_;
    *(DWORD*)P32(a[2]) = 0;
    if (!s->back) return DDERR_NOTFOUND_;
    __sync_add_and_fetch(&s->back->o.refs, 1);
    *(DWORD*)P32(a[2]) = A32(&s->back->face);
    return DD_OK;
}
H(sf_GetCaps)    { SF; *(DWORD*)P32(a[1]) = s->caps; return DD_OK; }
H(sf_GetClipper) { SF; if (!s->clip) return DDERR_NOCLIPPER_; __sync_add_and_fetch(&s->clip->o.refs, 1); *(DWORD*)P32(a[1]) = A32(&s->clip->face); return DD_OK; }
H(sf_GetKey)
{
    SF;
    DWORD* k = (DWORD*)P32(a[2]);
    if (a[1] & 8) { if (!s->hasKey) return DDERR_NOCOLORKEY_; k[0] = k[1] = s->key; }
    else { if (!s->hasKeyDst) return DDERR_NOCOLORKEY_; k[0] = k[1] = s->keyDst; }
    return DD_OK;
}
H(sf_SetKey)
{
    SF;
    DWORD* k = (DWORD*)P32(a[2]);
    if (a[1] & 8) { s->hasKey = k ? TRUE : FALSE; if (k) s->key = k[0]; }
    else { s->hasKeyDst = k ? TRUE : FALSE; if (k) s->keyDst = k[0]; }
    return DD_OK;
}
H(sf_GetDC)
{
    SF;
    WIN32_PROCESS* p = g->st->proc;
    int x, y;
    if (s->dc) return 0x88760245U;                          // DDERR_DCALREADYCREATED
    DWORD bm = (DWORD)W64("CreateCompatibleBitmap", 0, s->w, s->h), dc = bm ? (DWORD)W64("CreateCompatibleDC", 0) : 0;
    if (!dc) { if (bm) W64("DeleteObject", bm); return E_FAIL_; }
    W64("SelectObject", dc, bm);
    WIN32_BITMAP* b = &p->bitmaps[p->gdiObjs[bm - 0x4000].bitmapIdx];
    PAL* pal = pal_for(g, s);
    for (y = 0; y < s->h; y++)
    {
        const BYTE* row = s->bits + (long)y * s->pitch;
        if (s->bpp == 8 && pal)
        {
            COLOR* o = b->pixels + (long)y * b->w;
            for (x = 0; x < s->w; x++) o[x] = (COLOR)(pal->e[row[x]] & 0xFFFFFF);
            continue;
        }
        for (x = 0; x < s->w; x++) b->pixels[(long)y * b->w + x] = px_rgb(s, pal ? pal->e : NULL, px_get(s, row, x));
    }
    s->dc = dc; s->dcBitmap = bm;
    *(DWORD*)P32(a[1]) = dc;
    return DD_OK;
}
H(sf_ReleaseDC)
{
    SF;
    WIN32_PROCESS* p = g->st->proc;
    int x, y;
    if (!s->dc) return E_INVALID_;
    WIN32_BITMAP* b = &p->bitmaps[p->gdiObjs[s->dcBitmap - 0x4000].bitmapIdx];
    PAL* pal = pal_for(g, s);
    const DWORD* pe = pal ? pal->e : NULL;
    for (y = 0; y < s->h; y++)
    {
        BYTE* row = s->bits + (long)y * s->pitch;
        const COLOR* in = b->pixels + (long)y * b->w;
        for (x = 0; x < s->w; x++)
        {
            if (s->bpp == 8 && pe && !((in[x] ^ pe[row[x]]) & 0xFFFFFF)) continue;
            // Only what was drawn: several palette entries can have the same colour
            DWORD c = b->pixels[(long)y * b->w + x] & 0xFFFFFF;
            if (c != px_rgb(s, pe, px_get(s, row, x))) px_put(s, row, x, px_from(s, pe, c));
        }
    }
    W64("DeleteDC", s->dc);
    W64("DeleteObject", s->dcBitmap);
    s->dc = 0;
    touched(g, s);
    return DD_OK;
}
H(sf_GetPalette) { SF; if (!s->pal) return DDERR_NOPALETTE_; __sync_add_and_fetch(&s->pal->o.refs, 1); *(DWORD*)P32(a[1]) = A32(&s->pal->face); return DD_OK; }
H(sf_SetPalette)
{
    SF;
    PAL *p = (PAL*)self_of(a[1], K_PAL), *old;
    if (a[1] && !p) return E_INVALID_;
    if (p) __sync_add_and_fetch(&p->o.refs, 1);
    Lock(&gs_mediaLock);
    old = s->pal;
    s->pal = p;
    if (p) g->lastPal = p;
    touched(g, s);
    Unlock(&gs_mediaLock);
    pal_release(g, old);
    return DD_OK;
}
H(sf_SetClipper)
{
    SF;
    CLIP *c = (CLIP*)self_of(a[1], K_CLIP), *old;
    if (c) __sync_add_and_fetch(&c->o.refs, 1);
    Lock(&gs_mediaLock);
    old = s->clip;
    s->clip = c;
    Unlock(&gs_mediaLock);
    clip_release(g, old);
    return DD_OK;
}
H(sf_GetFormat)  { SF; put_format((DWORD*)P32(a[1]), s->bpp); return DD_OK; }
H(sf_GetDesc)    { SF; put_desc((DWORD*)P32(a[1]), s, FALSE); return DD_OK; }
H(sf_Lock)                                                  // (this, rect, desc, flags, event)
{
    SF;
    DWORD* o = (DWORD*)P32(a[2]);
    if (!o) return E_INVALID_;
    put_desc(o, s, TRUE);
    if (a[1])
    {
        RC r = rect_or(a[1], s);
        if (r.l < 0 || r.t < 0 || r.r > s->w || r.b > s->h || r.l >= r.r || r.t >= r.b) return E_INVALID_;
        o[9] += (DWORD)(r.t * s->pitch + r.l * (s->bpp / 8));
    }
    s->locked = 1;
    return DD_OK;
}
H(sf_Unlock)     { SF; s->locked = 0; touched(g, s); return DD_OK; }
H(sf_NoOverlay)  { (void)a; return 0x88760118U; }           // DDERR_NOTAOVERLAYSURFACE
H(sf_GetDD)      { (void)a; return E_NOTIMPL_; }

// ============================================================================
// IDirectDrawPalette, IDirectDrawClipper
// ============================================================================
#define PL    PAL* p = (PAL*)self_of(a[0], K_PAL); WOW64_GFX* g = gfx(); (void)g; if (!p) return E_INVALID_
H(pl_QI)      { PL; if (!is_iid(a[1], 0) && !is_iid(a[1], 0x6C14DB84U)) { *(DWORD*)P32(a[2]) = 0; return E_NOINTERFACE_; } __sync_add_and_fetch(&p->o.refs, 1); *(DWORD*)P32(a[2]) = a[0]; return DD_OK; }
H(pl_AddRef)  { PL; return (DWORD)__sync_add_and_fetch(&p->o.refs, 1); }
H(pl_Release) { PL; int r = p->o.refs - 1; pal_release(g, p); return (DWORD)(r < 0 ? 0 : r); }
H(pl_GetCaps) { PL; *(DWORD*)P32(a[1]) = p->caps; return DD_OK; }
H(pl_Get)     { PL; if (a[2] > 255 || a[2] + a[3] > 256 || !a[4]) return E_INVALID_; MemCpy(P32(a[4]), p->raw[a[2]], (int)a[3] * 4); return DD_OK; }
H(pl_Set)
{
    PL;
    if (a[2] > 255 || a[2] + a[3] > 256 || !a[4]) return E_INVALID_;
    Lock(&gs_mediaLock);
    pal_set(p, a[2], a[3], (BYTE*)P32(a[4]));
    if (g->primary && pal_for(g, g->primary) == p) g->dirty = TRUE;
    Unlock(&gs_mediaLock);
    return DD_OK;
}
#define CL    CLIP* c = (CLIP*)self_of(a[0], K_CLIP); if (!c) return E_INVALID_
H(cl_QI)      { CL; __sync_add_and_fetch(&c->o.refs, 1); *(DWORD*)P32(a[2]) = a[0]; return DD_OK; }
H(cl_AddRef)  { CL; return (DWORD)__sync_add_and_fetch(&c->o.refs, 1); }
H(cl_Release) { CL; int r = c->o.refs - 1; clip_release(gfx(), c); return (DWORD)(r < 0 ? 0 : r); }
H(cl_GetHwnd) { CL; *(DWORD*)P32(a[1]) = c->hwnd; return DD_OK; }
H(cl_SetHwnd) { CL; c->hwnd = a[2]; return DD_OK; }
H(cl_Changed) { *(DWORD*)P32(a[1]) = 0; return DD_OK; }

// ============================================================================
// DirectSound
// ============================================================================
static int gain_of(int hundredths)                          // 0 = 65536, each -602 halves it
{
    int v = -hundredths;
    if (v <= 0) return 65536;
    if (v >= 9600) return 0;
    return (65536 - 32768 * (v % 602) / 602) >> (v / 602);
}
static void set_gain(SNDBUF* b)
{
    int l = b->vol + (b->pan > 0 ? -b->pan : 0), r = b->vol + (b->pan < 0 ? b->pan : 0);
    b->gainL = gain_of(l); b->gainR = gain_of(r);
}
static DWORD snd_data_new(WOW64_GFX* g, SNDBUF* b, DWORD size)
{
    b->data = (SNDDATA*)wow_heap_alloc(g->st, sizeof(SNDDATA), TRUE);
    if (!b->data) return E_OUTOFMEMORY_;
    b->data->bytes = (BYTE*)wow_heap_alloc(g->st, (QWORD)size + 16, TRUE);
    if (!b->data->bytes) { wow_heap_free(g->st, b->data); b->data = NULL; return E_OUTOFMEMORY_; }
    if (b->bits == 8) MemSet(b->data->bytes, 0x80, (int)size);
    b->data->size = size;
    b->data->refs = 1;
    return DD_OK;
}
H(DirectSoundCreate)
{
    WOW64_GFX* g = gfx();
    DSOUND* d;
    if (!a[1]) return E_INVALID_;
    *(DWORD*)P32(a[1]) = 0;
    d = (DSOUND*)obj_new(g, K_DSOUND, sizeof(DSOUND));
    if (!d) return E_OUTOFMEMORY_;
    d->face.vtbl = g->vt[5]; d->face.self = A32(d);
    *(DWORD*)P32(a[1]) = A32(&d->face);
    return DD_OK;
}
H(DirectSoundEnumerateA)
{
    static const char desc[] = "Primary Sound Driver", name[] = "";
    DWORD c[4] = { 0, A32(desc), A32(name), a[1] };
    WoW64_Call32(a[0], 4, c);
    return DD_OK;
}
H(ds_fail)    { if (a[1]) *(DWORD*)P32(a[1]) = 0; return 0x88780078U; }     // DSERR_NODRIVER
#define DS    DSOUND* d = (DSOUND*)self_of(a[0], K_DSOUND); WOW64_GFX* g = gfx(); (void)g; if (!d) return E_INVALID_
H(ds_QI)      { DS; if (!is_iid(a[1], 0) && !is_iid(a[1], 0x279AFA83U)) { *(DWORD*)P32(a[2]) = 0; return E_NOINTERFACE_; } __sync_add_and_fetch(&d->o.refs, 1); *(DWORD*)P32(a[2]) = a[0]; return DD_OK; }
H(ds_AddRef)  { DS; return (DWORD)__sync_add_and_fetch(&d->o.refs, 1); }
H(ds_Release) { DS; int r = __sync_sub_and_fetch(&d->o.refs, 1); if (r <= 0) { obj_free(g, &d->o); return 0; } return (DWORD)r; }
static BOOL set_format(SNDBUF* b, const BYTE* wfx)
{
    WORD tag = *(const WORD*)wfx, ch = *(const WORD*)(wfx + 2), bits = *(const WORD*)(wfx + 14);
    DWORD rate = *(const DWORD*)(wfx + 4);
    if (tag != 1 || (ch != 1 && ch != 2) || (bits != 8 && bits != 16) || rate < 100 || rate > 200000) return FALSE;
    b->ch = ch; b->bits = bits; b->rate = b->freq = rate;
    return TRUE;
}
static SNDBUF* buf_new(WOW64_GFX* g)
{
    SNDBUF* b = (SNDBUF*)obj_new(g, K_DSBUF, sizeof(SNDBUF));
    if (!b) return NULL;
    b->face.vtbl = g->vt[6]; b->notifyFace.vtbl = g->vt[7];
    b->face.self = b->notifyFace.self = A32(b);
    b->ch = 2; b->bits = 16; b->rate = b->freq = 22050;
    b->gainL = b->gainR = 65536;
    return b;
}
static void buf_release(WOW64_GFX* g, SNDBUF* b)
{
    if (__sync_sub_and_fetch(&b->o.refs, 1) > 0) return;
    Lock(&gs_mediaLock);
    b->playing = FALSE;
    SNDDATA* d = b->data;
    b->data = NULL;
    Unlock(&gs_mediaLock);
    if (d && __sync_sub_and_fetch(&d->refs, 1) <= 0) { wow_heap_free(g->st, d->bytes); wow_heap_free(g->st, d); }
    obj_free(g, &b->o);
}
H(ds_CreateBuffer)
{
    DS;
    DWORD* ds = (DWORD*)P32(a[1]);                          // { size, flags, bytes, reserved, format }
    if (!ds || !a[2]) return E_INVALID_;
    *(DWORD*)P32(a[2]) = 0;
    SNDBUF* b = buf_new(g);
    if (!b) return E_OUTOFMEMORY_;
    b->flags = ds[1];
    DWORD size = ds[2], r = DD_OK;
    if (ds[1] & 1) size = 32768;                            // primary buffer: only its format is used
    else if (!ds[4] || !set_format(b, (BYTE*)P32(ds[4]))) r = 0x88780064U;  // DSERR_BADFORMAT
    else if (size < 4 || size > 0x10000000U) r = E_INVALID_;
    if (r == DD_OK) r = snd_data_new(g, b, size);
    if (r != DD_OK) { buf_release(g, b); return r; }
    *(DWORD*)P32(a[2]) = A32(&b->face);
    return DD_OK;
}
H(ds_GetCaps)
{
    DWORD* c = (DWORD*)P32(a[1]);
    MemSet(c + 1, 0, 92);
    c[1] = 0x0F | 0x0F00 | 0x10; c[2] = 100; c[3] = 200000; c[4] = 1;
    return DD_OK;
}
H(ds_Duplicate)
{
    DS;
    SNDBUF* s = (SNDBUF*)self_of(a[1], K_DSBUF);
    if (!s || !s->data || !a[2]) return E_INVALID_;
    SNDBUF* b = buf_new(g);
    if (!b) return E_OUTOFMEMORY_;
    b->flags = s->flags; b->rate = s->rate; b->freq = s->freq; b->ch = s->ch; b->bits = s->bits;
    b->vol = s->vol; b->pan = s->pan;
    set_gain(b);
    __sync_add_and_fetch(&s->data->refs, 1);
    b->data = s->data;
    *(DWORD*)P32(a[2]) = A32(&b->face);
    return DD_OK;
}
H(ds_Speaker)    { *(DWORD*)P32(a[1]) = 4; return DD_OK; }

#define SB    SNDBUF* b = (SNDBUF*)self_of(a[0], K_DSBUF); WOW64_GFX* g = gfx(); (void)g; if (!b || !b->data) return E_INVALID_
#define BPF   ((DWORD)b->ch * (b->bits / 8))
H(sb_QI)
{
    SB;
    *(DWORD*)P32(a[2]) = 0;
    if (is_iid(a[1], 0xB0210783U)) *(DWORD*)P32(a[2]) = A32(&b->notifyFace);
    else if (is_iid(a[1], 0) || is_iid(a[1], 0x279AFA85U)) *(DWORD*)P32(a[2]) = A32(&b->face);
    else return E_NOINTERFACE_;
    __sync_add_and_fetch(&b->o.refs, 1);
    return DD_OK;
}
H(sb_AddRef)  { SB; return (DWORD)__sync_add_and_fetch(&b->o.refs, 1); }
H(sb_Release) { SB; int r = b->o.refs - 1; buf_release(g, b); return (DWORD)(r < 0 ? 0 : r); }
H(sb_GetCaps) { SB; DWORD* c = (DWORD*)P32(a[1]); c[1] = b->flags | 8; c[2] = b->data->size; c[3] = 0; c[4] = 0; return DD_OK; }
H(sb_GetPos)
{
    SB;
    DWORD p = (DWORD)(b->pos >> 32) * BPF, sz = b->data->size, lead = (b->rate / 64) * BPF;
    if (p >= sz) p %= sz;
    if (a[1]) *(DWORD*)P32(a[1]) = p;
    if (a[2]) *(DWORD*)P32(a[2]) = b->playing ? (p + lead) % sz : p;
    return DD_OK;
}
H(sb_GetFormat)
{
    SB;
    BYTE w[18];
    MemSet(w, 0, sizeof(w));
    *(WORD*)w = 1; *(WORD*)(w + 2) = b->ch; *(DWORD*)(w + 4) = b->rate; *(DWORD*)(w + 8) = b->rate * BPF;
    *(WORD*)(w + 12) = (WORD)BPF; *(WORD*)(w + 14) = b->bits;
    if (a[1]) MemCpy(P32(a[1]), w, (int)(a[2] < 18 ? a[2] : 18));
    if (a[3]) *(DWORD*)P32(a[3]) = 18;
    return DD_OK;
}
H(sb_GetVol)  { SB; *(int*)P32(a[1]) = b->vol; return DD_OK; }
H(sb_GetPan)  { SB; *(int*)P32(a[1]) = b->pan; return DD_OK; }
H(sb_GetFreq) { SB; *(DWORD*)P32(a[1]) = b->freq; return DD_OK; }
H(sb_Status)  { SB; *(DWORD*)P32(a[1]) = b->playing ? (b->loop ? 5 : 1) : 0; return DD_OK; }
H(sb_Lock)                                                  // (this, offset, bytes, ptr1, len1, ptr2, len2, flags)
{
    SB;
    DWORD off = a[1], n = a[2], sz = b->data->size;
    if (a[7] & 1)
    {
        DWORD wc = 0, q[3] = { a[0], 0, A32(&wc) };
        h32_sb_GetPos(q);
        off = wc;
    }
    if (a[7] & 2) n = sz;
    if (off >= sz || n > sz || !n || !a[3] || !a[4]) return E_INVALID_;
    DWORD first = (off + n > sz) ? sz - off : n;
    *(DWORD*)P32(a[3]) = A32(b->data->bytes + off);
    *(DWORD*)P32(a[4]) = first;
    if (a[5]) *(DWORD*)P32(a[5]) = n > first ? A32(b->data->bytes) : 0;
    if (a[6]) *(DWORD*)P32(a[6]) = n - first;
    return DD_OK;
}
H(sb_Play)    { SB; if (b->flags & 1) return DD_OK; Lock(&gs_mediaLock); b->loop = (a[3] & 1) ? TRUE : FALSE; b->playing = TRUE; Unlock(&gs_mediaLock); return DD_OK; }
H(sb_Stop)    { SB; Lock(&gs_mediaLock); b->playing = FALSE; Unlock(&gs_mediaLock); return DD_OK; }
H(sb_SetPos)  { SB; if (a[1] >= b->data->size) return E_INVALID_; Lock(&gs_mediaLock); b->pos = (QWORD)(a[1] / BPF) << 32; Unlock(&gs_mediaLock); return DD_OK; }
H(sb_SetFmt)  { SB; if (!(b->flags & 1) || !a[1]) return E_INVALID_; return set_format(b, (BYTE*)P32(a[1])) ? DD_OK : 0x88780064U; }
H(sb_SetVol)  { SB; b->vol = (int)a[1] > 0 ? 0 : (int)a[1]; set_gain(b); return DD_OK; }
H(sb_SetPan)  { SB; b->pan = (int)a[1]; set_gain(b); return DD_OK; }
H(sb_SetFreq) { SB; if (a[1] && (a[1] < 100 || a[1] > 200000)) return E_INVALID_; b->freq = a[1] ? a[1] : b->rate; return DD_OK; }
H(sb_Notify)
{
    SB;
    DWORD i, *n = (DWORD*)P32(a[2]);
    if (a[1] > 16) return E_INVALID_;
    Lock(&gs_mediaLock);
    for (i = 0; i < a[1]; i++) { b->notify[i].off = n[i * 2]; b->notify[i].event = n[i * 2 + 1]; }
    b->notifyCount = (int)a[1];
    Unlock(&gs_mediaLock);
    return DD_OK;
}

// ============================================================================
// waveOut
// ============================================================================
static WAVEDEV* wave_of(DWORD h) { DWORD i = h - 0x9100U; return (i < 4 && gfx()->wave[i].used) ? &gfx()->wave[i] : NULL; }
H(waveOutGetNumDevs) { (void)a; return 1; }
H(waveOutGetDevCapsA)
{
    BYTE c[52];
    MemSet(c, 0, sizeof(c));
    c[5] = 1;
    strcpy((char*)c + 8, "JG OS sound");
    *(DWORD*)(c + 40) = 0xFFF; *(WORD*)(c + 44) = 2; *(DWORD*)(c + 48) = 0xC;
    MemCpy(P32(a[1]), c, (int)(a[2] < 52 ? a[2] : 52));
    return 0;
}
static void wave_tell(WAVEDEV* w, DWORD msg, DWORD hdr)
{
    if (w->cbType == 0x10000) W64("PostMessageA", w->cb, msg, w->handle, hdr);
    else if (w->cbType == 0x30000) { DWORD c[5] = { w->handle, msg, w->inst, hdr, 0 }; WoW64_Call32(w->cb, 5, c); }
}
H(wave_thread)                                              // sends the messages for finished blocks
{
    WAVEDEV* w = wave_of(a[0]);
    while (w && w->used)
    {
        while (w->told != __atomic_load_n(&w->head, __ATOMIC_ACQUIRE))
        {
            DWORD h = w->q[w->told];
            w->told = (w->told + 1) % WAVE_QUEUE;
            wave_tell(w, 0x3BD, h);
        }
        Sleep(2);
    }
    return 0;
}
H(waveOutOpen)                                              // (handle, device, format, callback, instance, flags)
{
    WOW64_GFX* g = gfx();
    SNDBUF f;
    int i;
    if (!a[2] || !set_format(&f, (BYTE*)P32(a[2]))) return 32;              // WAVERR_BADFORMAT
    if (a[5] & 1) return 0;
    for (i = 0; i < 4 && g->wave[i].used; i++) ;
    if (i == 4 || !a[0]) return 4;
    WAVEDEV* w = &g->wave[i];
    MemSet(w, 0, sizeof(*w));
    w->handle = 0x9100U + (DWORD)i;
    w->rate = f.rate; w->ch = f.ch; w->bits = f.bits;
    w->cbType = a[5] & 0x70000; w->cb = a[3]; w->inst = a[4];
    if (w->cbType == 0x20000) w->cbType = 0;                // messages to threads are not used by games
    w->gainL = w->gainR = 65536; w->volume = 0xFFFFFFFFU;
    w->used = TRUE;
    *(DWORD*)P32(a[0]) = w->handle;
    if (w->cbType == 0x10000 || w->cbType == 0x30000)
    {
        wave_tell(w, 0x3BB, 0);
        w->thread = (DWORD)W64("CreateThread", 0, 0, g->waveThunk, w->handle, 0, 0);
    }
    return 0;
}
H(waveOutPrepareHeader)   { DWORD* h = (DWORD*)P32(a[1]); h[4] |= 2; return 0; }
H(waveOutUnprepareHeader) { DWORD* h = (DWORD*)P32(a[1]); if (h[4] & 0x10) return 33; h[4] &= ~2U; return 0; }
H(waveOutWrite)
{
    WAVEDEV* w = wave_of(a[0]);
    DWORD* h = (DWORD*)P32(a[1]);
    if (!w) return 5;
    if (!h || !(h[4] & 2)) return 34;
    Lock(&gs_mediaLock);
    int next = (w->tail + 1) % WAVE_QUEUE;
    BOOL full = (next == w->head) ? TRUE : FALSE;
    if (!full) { h[4] = (h[4] & ~1U) | 0x10; w->q[w->tail] = a[1]; w->tail = next; }
    Unlock(&gs_mediaLock);
    return full ? 7 : 0;
}
H(waveOutReset)
{
    WAVEDEV* w = wave_of(a[0]);
    if (!w) return 5;
    Lock(&gs_mediaLock);
    while (w->head != w->tail)
    {
        DWORD* h = (DWORD*)P32(w->q[w->head]);
        h[4] = (h[4] & ~0x10U) | 1;
        w->head = (w->head + 1) % WAVE_QUEUE;
    }
    w->pos = w->played = 0;
    w->paused = FALSE;
    Unlock(&gs_mediaLock);
    return 0;
}
H(waveOutClose)
{
    WAVEDEV* w = wave_of(a[0]);
    if (!w) return 5;
    if (w->head != w->tail) return 33;                      // still playing
    if (w->thread)
    {
        QWORD t = GetTickCount();
        while (w->told != w->head && GetTickCount() - t < 500) Sleep(1);
        w->used = FALSE;
        W64("WaitForSingleObject", w->thread, 500);
        W64("CloseHandle", w->thread);
        w->thread = 0;
        wave_tell(w, 0x3BC, 0);
    }
    Lock(&gs_mediaLock);
    w->used = FALSE;
    Unlock(&gs_mediaLock);
    return 0;
}
H(waveOutPause)     { WAVEDEV* w = wave_of(a[0]); if (!w) return 5; w->paused = TRUE; return 0; }
H(waveOutRestart)   { WAVEDEV* w = wave_of(a[0]); if (!w) return 5; w->paused = FALSE; return 0; }
H(waveOutGetVolume) { WAVEDEV* w = wave_of(a[0]); *(DWORD*)P32(a[1]) = w ? w->volume : 0xFFFFFFFFU; return 0; }
H(waveOutSetVolume)
{
    WAVEDEV* w = wave_of(a[0]);
    if (!w) return 0;
    w->volume = a[1];
    w->gainL = (int)(a[1] & 0xFFFF); w->gainR = (int)(a[1] >> 16);
    return 0;
}
H(waveOutGetPosition)
{
    WAVEDEV* w = wave_of(a[0]);
    DWORD* t = (DWORD*)P32(a[1]);
    if (!w) return 5;
    DWORD bpf = w->ch * (w->bits / 8), bytes = (DWORD)w->played + (DWORD)(w->pos >> 32) * bpf;
    if (t[0] == 1) t[1] = (DWORD)((QWORD)bytes / bpf * 1000 / w->rate);
    else if (t[0] == 2) t[1] = bytes / bpf;
    else { t[0] = 4; t[1] = bytes; }
    return 0;
}

// ============================================================================
// Multimedia timers: one thread of the program for each
// ============================================================================
H(timer_thread)
{
    MMTIMER* t = &gfx()->timer[a[0] & 15];
    DWORD id = t->id;
    QWORD next = GetTickCount() + t->delay;
    while (t->used && t->id == id)
    {
        QWORD now = GetTickCount();
        if (now < next) { Sleep(next - now > 10 ? 10 : next - now); continue; }
        next += t->delay;
        if (next + 200 < now) next = now + t->delay;
        if (t->flags & 0x10) set_event(wow_proc(), t->cb);
        else if (t->flags & 0x20) W64("PulseEvent", t->cb);
        else { DWORD c[5] = { id, 0, t->user, 0, 0 }; WoW64_Call32(t->cb, 5, c); }
        if (!(t->flags & 1)) { if (t->id == id) t->used = FALSE; break; }
    }
    return 0;
}
H(timeSetEvent)                                             // (delay, resolution, callback, user, flags)
{
    WOW64_GFX* g = gfx();
    int i;
    for (i = 0; i < 16; i++)
    {
        MMTIMER* t = &g->timer[i];
        if (t->used || !__sync_bool_compare_and_swap(&t->used, 0, 1)) continue;
        t->delay = a[0] ? a[0] : 1; t->cb = a[2]; t->user = a[3]; t->flags = a[4];
        t->id = ((DWORD)__sync_add_and_fetch(&g->nextTimer, 1) << 4) | (DWORD)i;
        DWORD id = t->id, th = (DWORD)W64("CreateThread", 0, 0, g->timerThunk, i, 0, 0);
        if (!th) { t->used = FALSE; return 0; }
        W64("CloseHandle", th);
        return id;
    }
    return 0;
}
H(timeKillEvent)
{
    MMTIMER* t = &gfx()->timer[a[0] & 15];
    if (!t->used || t->id != a[0]) return 97;
    t->used = FALSE;
    return 0;
}
H(timeGetSystemTime) { DWORD* t = (DWORD*)P32(a[0]); t[0] = 1; t[1] = (DWORD)GetTickCount(); return 0; }
H(ret0)              { (void)a; return 0; }
H(ret1)              { (void)a; return 1; }
H(mcierr)            { (void)a; return 266; }
H(joyerr)            { (void)a; return 167; }

// ============================================================================
// Method tables
// ============================================================================
typedef struct { WOW64_CUSTOM_HANDLER fn; BYTE args; } METHOD;
#define M(f, n)  { h32_##f, n }
static const METHOD gs_dd[] = {
    M(dd_QI, 3), M(dd_AddRef, 1), M(dd_Release, 1), M(ok, 1), M(dd_CreateClipper, 4), M(dd_CreatePalette, 5), M(dd_CreateSurface, 4),
    M(notimpl, 3), M(dd_EnumDisplayModes, 5), M(ok, 5), M(ok, 1), M(dd_GetCaps, 3), M(dd_GetDisplayMode, 2), M(dd_GetFourCC, 3),
    M(dd_GetGDI, 2), M(dd_Monitor, 2), M(dd_ScanLine, 2), M(dd_VBStatus, 2), M(ok, 2), M(dd_Restore, 1), M(dd_SetCoop, 3),
    M(dd_SetMode, 4), M(dd_WaitVB, 3), M(dd_VidMem, 4), { NULL, 0 } };
static const METHOD gs_surf[] = {
    M(sf_QI, 3), M(sf_AddRef, 1), M(sf_Release, 1), M(sf_AddAttached, 2), M(ok, 2), M(sf_Blt, 6), M(sf_BltBatch, 4), M(sf_BltFast, 6),
    M(sf_DelAttached, 3), M(sf_EnumAttached, 3), M(ok, 4), M(sf_Flip, 3), M(sf_GetAttached, 3), M(ok, 2), M(sf_GetCaps, 2), M(sf_GetClipper, 2),
    M(sf_GetKey, 3), M(sf_GetDC, 2), M(ok, 2), M(sf_NoOverlay, 3), M(sf_GetPalette, 2), M(sf_GetFormat, 2), M(sf_GetDesc, 2), M(ok, 3),
    M(ok, 1), M(sf_Lock, 5), M(sf_ReleaseDC, 2), M(ok, 1), M(sf_SetClipper, 2), M(sf_SetKey, 3), M(sf_NoOverlay, 3), M(sf_SetPalette, 2),
    M(sf_Unlock, 2), M(sf_NoOverlay, 6), M(sf_NoOverlay, 2), M(sf_NoOverlay, 3), M(sf_GetDD, 2), M(ok, 2), M(ok, 2), M(notimpl, 3), { NULL, 0 } };
static const METHOD gs_pal[] = { M(pl_QI, 3), M(pl_AddRef, 1), M(pl_Release, 1), M(pl_GetCaps, 2), M(pl_Get, 5), M(ok, 4), M(pl_Set, 5), { NULL, 0 } };
static const METHOD gs_clip[] = {
    M(cl_QI, 3), M(cl_AddRef, 1), M(cl_Release, 1), M(notimpl, 4), M(cl_GetHwnd, 2), M(ok, 3), M(cl_Changed, 2), M(ok, 3), M(cl_SetHwnd, 3), { NULL, 0 } };
static const METHOD gs_ds[] = {
    M(ds_QI, 3), M(ds_AddRef, 1), M(ds_Release, 1), M(ds_CreateBuffer, 4), M(ds_GetCaps, 2), M(ds_Duplicate, 3), M(ok, 3), M(ok, 1), M(ds_Speaker, 2),
    M(ok, 2), M(ok, 2), { NULL, 0 } };
static const METHOD gs_buf[] = {
    M(sb_QI, 3), M(sb_AddRef, 1), M(sb_Release, 1), M(sb_GetCaps, 2), M(sb_GetPos, 3), M(sb_GetFormat, 4), M(sb_GetVol, 2), M(sb_GetPan, 2), M(sb_GetFreq, 2),
    M(sb_Status, 2), M(ok, 3), M(sb_Lock, 8), M(sb_Play, 4), M(sb_SetPos, 2), M(sb_SetFmt, 2), M(sb_SetVol, 2), M(sb_SetPan, 2), M(sb_SetFreq, 2),
    M(sb_Stop, 1), M(ok, 5), M(ok, 1), { NULL, 0 } };
static const METHOD gs_note[] = { M(sb_QI, 3), M(sb_AddRef, 1), M(sb_Release, 1), M(sb_Notify, 3), { NULL, 0 } };

static DWORD make_table(WOW64_STATE* st, const METHOD* m, int modeArgs)
{
    int n = 0, i;
    while (m[n].fn) n++;
    DWORD* t = (DWORD*)wow_heap_alloc(st, (QWORD)n * 4, TRUE);
    if (!t) return 0;
    for (i = 0; i < n; i++)
    {
        BYTE args = (m[i].fn == h32_dd_SetMode) ? (BYTE)modeArgs : m[i].args;
        t[i] = wow_alloc_thunk(st, NULL, NULL, m[i].fn, args, 0);
        if (!t[i]) return 0;
    }
    return A32(t);
}

DWORD wow_thread_thunk(WOW64_STATE* st, WOW64_CUSTOM_HANDLER fn) { return wow_alloc_thunk(st, NULL, NULL, fn, 1, 0); }

BOOL wow_com_init(WOW64_STATE* st)
{
    static const METHOD* const t[8] = { gs_dd, gs_dd, gs_surf, gs_pal, gs_clip, gs_ds, gs_buf, gs_note };
    WOW64_GFX* g = (WOW64_GFX*)wow_heap_alloc(st, sizeof(WOW64_GFX), TRUE);
    int i;
    if (!g || !media_start()) return FALSE;
    g->st = st;
    for (i = 0; i < 8; i++) if (!(g->vt[i] = make_table(st, t[i], i == 1 ? 6 : 4))) return FALSE;
    g->timerThunk = wow_thread_thunk(st, h32_timer_thread);
    g->waveThunk = wow_thread_thunk(st, h32_wave_thread);
    st->gfx = g;
    Lock(&gs_mediaLock);
    for (i = 0; i < WIN32_MAX_PROCS && gs_media[i]; i++) ;
    if (i < WIN32_MAX_PROCS) gs_media[i] = g;
    Unlock(&gs_mediaLock);
    return i < WIN32_MAX_PROCS ? TRUE : FALSE;
}

void WoW64_StopMedia(WIN32_PROCESS* pProc)
{
    WOW64_STATE* st = pProc ? (WOW64_STATE*)pProc->wow64State : NULL;
    int i;
    if (!st || !st->gfx) return;
    Lock(&gs_mediaLock);
    for (i = 0; i < WIN32_MAX_PROCS; i++) if (gs_media[i] == st->gfx) gs_media[i] = NULL;
    Unlock(&gs_mediaLock);
    SetCursorHiddenArea(NULL);
}

void wow_com_cleanup(WOW64_STATE* st) { if (st->proc) WoW64_StopMedia(st->proc); st->gfx = NULL; }
void wow_com_expose(WOW64_STATE* st) { if (st->gfx) st->gfx->dirty = TRUE; }

#define D(n, c)       { #n, c, 0, NULL, 0 }
#define C(n, c)       { #n, c, 0, h32_##n, 0 }
#define A_(n, c, f)   { #n, c, 0, h32_##f, 0 }
const WOW64_SIG gs_vWoW64ComSigs[] = {
    C(DirectDrawCreate, 3), C(DirectDrawCreateEx, 4), C(DirectDrawEnumerateA, 2), A_(DirectDrawEnumerateExA, 3, DirectDrawEnumerateA),
    C(DirectSoundCreate, 3), C(DirectSoundEnumerateA, 2), A_(DirectSoundCaptureCreate, 3, ds_fail), A_(DirectSoundCaptureEnumerateA, 2, ok),
    A_(DirectInputCreateA, 4, notimpl), A_(DirectPlayCreate, 3, notimpl), A_(DirectPlayEnumerateA, 2, notimpl), A_(DirectPlayLobbyCreateA, 5, notimpl),
    D(timeGetTime, 0), D(timeBeginPeriod, 1), D(timeEndPeriod, 1), D(timeGetDevCaps, 2), C(timeSetEvent, 5), C(timeKillEvent, 1), C(timeGetSystemTime, 2),
    C(waveOutGetNumDevs, 0), C(waveOutGetDevCapsA, 3), C(waveOutOpen, 6), C(waveOutPrepareHeader, 3), C(waveOutUnprepareHeader, 3), C(waveOutWrite, 3),
    C(waveOutReset, 1), C(waveOutClose, 1), C(waveOutPause, 1), C(waveOutRestart, 1), C(waveOutGetVolume, 2), C(waveOutSetVolume, 2),
    C(waveOutGetPosition, 3), A_(waveOutGetErrorTextA, 3, ret0), A_(waveOutBreakLoop, 1, ret0), A_(waveOutGetID, 2, ret0), A_(waveOutMessage, 4, ret0),
    A_(waveInGetNumDevs, 0, ret0), A_(waveInOpen, 6, ret1), A_(waveInGetDevCapsA, 3, ret1),
    D(PlaySoundA, 3), A_(sndPlaySoundA, 2, ret1), A_(mciSendCommandA, 4, mcierr), A_(mciSendStringA, 4, mcierr), A_(mciGetErrorStringA, 3, ret0),
    A_(mciGetDeviceIDA, 1, ret0), A_(midiOutGetNumDevs, 0, ret0), A_(midiOutGetDevCapsA, 3, ret1), A_(midiOutOpen, 5, ret1), A_(midiOutSetVolume, 2, ret1),
    A_(midiOutGetVolume, 2, ret1), A_(midiOutClose, 1, ret1), A_(midiOutShortMsg, 2, ret1), A_(midiOutReset, 1, ret1), A_(midiOutLongMsg, 3, ret1), A_(midiOutPrepareHeader, 3, ret1), A_(midiOutUnprepareHeader, 3, ret1), A_(auxGetNumDevs, 0, ret0),
    A_(auxGetDevCapsA, 3, ret1), A_(auxSetVolume, 2, ret1), A_(auxGetVolume, 2, ret1), A_(mixerGetNumDevs, 0, ret0), A_(mixerOpen, 5, ret1),
    A_(mixerClose, 1, ret1), A_(mixerGetLineInfoA, 3, ret1), A_(mixerGetLineControlsA, 3, ret1), A_(mixerGetControlDetailsA, 3, ret1),
    A_(mixerSetControlDetails, 3, ret1), A_(mixerGetDevCapsA, 3, ret1), A_(joyGetNumDevs, 0, ret0), A_(joyGetPos, 2, joyerr), A_(joyGetPosEx, 2, joyerr), A_(joyGetDevCapsA, 3, joyerr),
    A_(joySetCapture, 4, joyerr), A_(joyReleaseCapture, 1, joyerr), A_(mmioOpenA, 3, ret0), A_(mmioClose, 2, ret0), A_(mmioRead, 3, ret0),
    A_(mmioSeek, 3, ret0), A_(mmioDescend, 4, ret1), A_(mmioAscend, 3, ret1), A_(acmGetVersion, 0, ret0), A_(acmStreamOpen, 8, ret1),
    A_(acmStreamClose, 2, ret1), A_(acmStreamSize, 4, ret1), A_(acmStreamConvert, 3, ret1), A_(acmStreamPrepareHeader, 3, ret1),
    A_(acmStreamUnprepareHeader, 3, ret1), A_(acmFormatSuggest, 5, ret1),
    { NULL, 0, 0, NULL, 0 }
};
