/**
 *  파일 : WIN32/WoW64Com.c
 *
 *  전체 기능 : 32비트 프로그램의 DirectDraw, DirectSound, waveOut, 멀티미디어 타이머. 모든 32비트 프로그램의 그림을 창에 옮기고 소리를 섞는 태스크도 여기에 있다
 *    그림은 프로그램이 바라는 형식(한 픽셀 8, 16, 24, 32비트)으로 보통 메모리에 둔다. 도우미 태스크 media_task() 하나가 모든 32비트
 *    프로그램을 돌보며, 바뀐 그림을 창에 옮기고(1초에 100번까지) 소리를 1024표본씩 섞어 사운드 드라이버에 보낸다. 그래서 게임의
 *    스레드는 화면이 그려지기를 기다리지 않는다. 640x480x8 같은 화면 방식을 정한 게임은 창 하나를 자기 화면으로 쓴다(두 배로 늘릴 수 있다).
 *
 *    개체와 프로그램이 보는 주소 :
 *      프로그램은 FACE(함수 표의 32비트 주소, 개체의 32비트 주소)의 주소를 개체로 안다. 한 개체가 얼굴을 둘 가질 수도 있다
 *      (IDirectDraw와 IDirectDraw2). self_of()가 얼굴에서 개체를 찾고 종류가 맞는지 확인한다.
 *      함수 표는 make_table()이 만들며, 표의 칸마다 짧은 코드(thunk) 하나가 들어 있다.
 *
 *    모든 메서드는 a[0] = 이 개체, a[1]부터 = 인자를 받는다. 참조 횟수(refs)가 0이 되면 바로 없앤다.
 *    표의 매크로 : M(처리기, 인자 수). ok = 할 일 없이 성공, notimpl = 만들지 않은 기능.
 *
 *  이 파일을 쓰는 곳 : WIN32/WoW64.c, WIN32/Win32API.c, WIN32/PELoader.c, WIN32/WoW64Gui.c
 */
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

/**
 *  그림과 소리를 돌보는 태스크를 잠시 멈추게 하는 잠금
 *
 *  기능   : 프로그램이 끝나며 메모리를 돌려주는 동안 media_task()가 그 메모리를 읽지 않게 한다.
 *  입력   : lock (BOOL) - TRUE이면 잠그고, FALSE이면 푼다
 *  반환   : 없음
 *  콜스택 : 상위 호출이 없는 함수에서만 쓰인다 (지금은 실행되지 않는다)
 *  호출하는 곳 : Win32_LockShared()
 *  호출하는 함수 : Lock(), Unlock()
 */
void WoW64_LockMedia(BOOL lock)
{
    if (gs_mediaState != 2) return;
    if (lock) Lock(&gs_mediaLock); else Unlock(&gs_mediaLock);
}

/**
 *  지금 도는 프로그램의 그림과 소리 상태 얻기
 *
 *  입력   : 없음
 *  반환   : WOW64_GFX* - 상태
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_QI() → gfx()
 *  호출하는 곳 : dd_new(), h32_dd_QI(), h32_dd_AddRef(), h32_dd_Release(), h32_dd_CreateClipper(), h32_dd_CreatePalette(), h32_dd_CreateSurface(), h32_dd_EnumDisplayModes() 외 67곳
 *  호출하는 함수 : wow_state()
 */
static WOW64_GFX* gfx(void) { return wow_state()->gfx; }

// ============================================================================
// Objects
// ============================================================================
/**
 *  개체 하나 만들어 목록에 넣기(참조 횟수 1)
 *
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *           kind (int) - 개체의 종류(K_…)
 *           size (int) - 개체의 크기
 *  반환   : void* - 개체. 메모리가 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_CreateClipper() → obj_new()
 *  호출하는 곳 : dd_new(), h32_dd_CreateClipper(), h32_dd_CreatePalette(), surf_new(), h32_DirectSoundCreate(), buf_new()
 *  호출하는 함수 : wow_heap_alloc(), Lock(), Unlock()
 */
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
/**
 *  개체를 목록에서 빼고 메모리 돌려주기
 *
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *           o (OBJ*) - 개체
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_ds] h32_ds_Release() → obj_free()
 *  호출하는 곳 : pal_release(), clip_release(), surf_release(), dd_free(), surf_new(), h32_ds_Release(), buf_release()
 *  호출하는 함수 : Lock(), Unlock(), wow_heap_free()
 */
static void obj_free(WOW64_GFX* g, OBJ* o)
{
    Lock(&gs_mediaLock);
    o->prev->next = o->next;
    if (o->next) o->next->prev = o->prev;
    o->kind = 0;
    Unlock(&gs_mediaLock);
    wow_heap_free(g->st, o);
}
/**
 *  프로그램이 준 주소(얼굴)에서 개체 찾기
 *
 *  입력   : face (DWORD) - 얼굴의 32비트 주소
 *           kind (int) - 바라는 종류. 다르면 잘못된 주소로 본다
 *  반환   : void* - 개체. 종류가 다르면 NULL
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_QI() → self_of()
 *  호출하는 곳 : h32_dd_QI(), h32_dd_AddRef(), h32_dd_Release(), h32_dd_CreateClipper(), h32_dd_CreatePalette(), h32_dd_CreateSurface(), h32_dd_EnumDisplayModes(), h32_dd_GetCaps() 외 65곳
 */
static void* self_of(DWORD face, int kind)
{
    if (face < 0x1000) return NULL;
    OBJ* o = (OBJ*)P32(((FACE*)P32(face))->self);
    return (o && o->kind == kind) ? o : NULL;
}

static void surf_release(WOW64_GFX* g, SURF* s);
/**
 *  팔레트를 쓰는 횟수 줄이기. 0이 되면 없앤다
 *
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *           p (PAL*) - 팔레트
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_SetPalette() → pal_release()
 *  호출하는 곳 : surf_release(), h32_sf_SetPalette(), h32_pl_Release()
 *  호출하는 함수 : Lock(), Unlock(), obj_free()
 */
static void pal_release(WOW64_GFX* g, PAL* p)
{
    if (!p || __sync_sub_and_fetch(&p->o.refs, 1) > 0) return;
    Lock(&gs_mediaLock);
    if (g->lastPal == p) g->lastPal = NULL;
    Unlock(&gs_mediaLock);
    obj_free(g, &p->o);
}
/**
 *  clipper를 쓰는 횟수 줄이기. 0이 되면 없앤다
 *
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *           c (CLIP*) - clipper
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_SetClipper() → clip_release()
 *  호출하는 곳 : surf_release(), h32_sf_SetClipper(), h32_cl_Release()
 *  호출하는 함수 : obj_free()
 */
static void clip_release(WOW64_GFX* g, CLIP* c)
{
    if (c && __sync_sub_and_fetch(&c->o.refs, 1) <= 0) obj_free(g, &c->o);
}
/**
 *  표면을 쓰는 횟수 줄이기. 0이 되면 뒷면, 팔레트, clipper, 픽셀까지 돌려준다
 *
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *           s (SURF*) - 표면(그림)
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_CreateSurface() → surf_release()
 *  호출하는 곳 : h32_dd_CreateSurface(), h32_sf_Release(), h32_sf_DelAttached()
 *  호출하는 함수 : Lock(), Unlock(), pal_release(), clip_release(), wow_heap_free(), obj_free()
 */
static void surf_release(WOW64_GFX* g, SURF* s)
{
    if (!s || __sync_sub_and_fetch(&s->o.refs, 1) > 0) return;
    Lock(&gs_mediaLock);
    if (g->primary == s) g->primary = NULL;
    Unlock(&gs_mediaLock);
    SURF* b = s->back;
    s->back = NULL;
    // [비트] 종류 비트 9(DDSCAPS_PRIMARYSURFACE) : 화면에 보이는 표면이면 함께 만든 뒷면들도 없앤다
    if (s->caps & 0x200) surf_release(g, b); else if (b && !(b->caps & 0x200)) surf_release(g, b);
    pal_release(g, s->pal);
    clip_release(g, s->clip);
    if (s->bits) wow_heap_free(g->st, s->bits);
    obj_free(g, &s->o);
}

/**
 *  인터페이스 번호(GUID)의 첫 4바이트가 같은지 확인
 *
 *  입력   : p (DWORD) - GUID의 32비트 주소
 *           first (DWORD) - 바라는 첫 4바이트
 *  반환   : BOOL - 같으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_QI() → is_iid()
 *  호출하는 곳 : h32_dd_QI(), h32_sf_QI(), h32_pl_QI(), h32_ds_QI(), h32_sb_QI()
 */
static BOOL is_iid(DWORD p, DWORD first) { return p && *(DWORD*)P32(p) == first; }

// ============================================================================
// Pixels
// ============================================================================
/**
 *  한 픽셀을 표면의 형식 그대로 읽기
 *
 *  입력   : s (const SURF*) - 표면(그림)
 *           row (const BYTE*) - 그 줄의 첫 픽셀
 *           x (int) - 가로 위치
 *  반환   : DWORD - 픽셀 값(8비트는 팔레트 번호)
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_GetDC() → px_get()
 *  호출하는 곳 : blit(), present(), h32_sf_GetDC(), h32_sf_ReleaseDC()
 */
static DWORD px_get(const SURF* s, const BYTE* row, int x)
{
    if (s->bpp == 8) return row[x];
    if (s->bpp == 16) return ((const WORD*)row)[x];
    // [비트] 24비트 픽셀 : 파랑, 초록, 빨강 3바이트를 한 숫자로 모은다
    if (s->bpp == 24) return row[x * 3] | ((DWORD)row[x * 3 + 1] << 8) | ((DWORD)row[x * 3 + 2] << 16);
    return ((const DWORD*)row)[x];
}
/**
 *  한 픽셀을 표면의 형식 그대로 쓰기
 *
 *  입력   : s (const SURF*) - 표면(그림)
 *           row (BYTE*) - 그 줄의 첫 픽셀
 *           x (int) - 가로 위치
 *           v (DWORD) - 픽셀 값
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_ReleaseDC() → px_put()
 *  호출하는 곳 : fill(), blit(), h32_sf_ReleaseDC()
 */
static void px_put(const SURF* s, BYTE* row, int x, DWORD v)
{
    if (s->bpp == 8) row[x] = (BYTE)v;
    else if (s->bpp == 16) ((WORD*)row)[x] = (WORD)v;
    // [비트] 24비트 픽셀 : 아래 8비트부터 파랑, 초록, 빨강 순서로 나눠 쓴다
    else if (s->bpp == 24) { row[x * 3] = (BYTE)v; row[x * 3 + 1] = (BYTE)(v >> 8); row[x * 3 + 2] = (BYTE)(v >> 16); }
    else ((DWORD*)row)[x] = v;
}
/**
 *  RGB565 색을 0x00RRGGBB로 바꾸기
 *
 *  입력   : v (DWORD) - RGB565 색
 *  반환   : DWORD - 0x00RRGGBB
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_GetDC() → px_rgb() → c565()
 *  호출하는 곳 : px_rgb()
 */
static DWORD c565(DWORD v)
{
    // [비트] RGB565 : 비트 15~11 빨강, 10~5 초록, 4~0 파랑
    DWORD r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
    // [비트] 5비트나 6비트를 8비트로 늘린다. 위쪽에 놓고, 빈 아래쪽에는 자기의 위 비트를 다시 넣어 가장 밝은 값이 255가 되게 한다
    return (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
}
/**
 *  표면에 쓸 팔레트 정하기(자기 것 → 보이는 표면의 것 → 마지막에 쓴 것)
 *
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *           s (const SURF*) - 표면(그림)
 *  반환   : PAL* - 팔레트. 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_GetDC() → pal_for()
 *  호출하는 곳 : blit(), present(), h32_sf_GetDC(), h32_sf_ReleaseDC(), h32_pl_Set()
 */
static PAL* pal_for(WOW64_GFX* g, const SURF* s)
{
    if (s->pal) return s->pal;
    if (g->primary && g->primary->pal) return g->primary->pal;
    return g->lastPal;
}
/**
 *  표면의 픽셀 값을 0x00RRGGBB로 바꾸기
 *
 *  입력   : s (const SURF*) - 표면(그림)
 *           pal (const DWORD*) - 팔레트의 색 256개(NULL 가능)
 *           v (DWORD) - 픽셀 값
 *  반환   : DWORD - 0x00RRGGBB
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_GetDC() → px_rgb()
 *  호출하는 곳 : blit(), present(), h32_sf_GetDC(), h32_sf_ReleaseDC()
 *  호출하는 함수 : c565()
 */
static DWORD px_rgb(const SURF* s, const DWORD* pal, DWORD v)
{
    // [비트] 팔레트가 없으면 회색으로 : 같은 값을 빨강, 초록, 파랑 자리에 똑같이 넣는다(0x010101을 곱한다)
    if (s->bpp == 8) return pal ? pal[v & 255] : (v & 255) * 0x010101U;
    if (s->bpp == 16) return c565(v);
    // [비트] 맨 위 8비트(투명도 자리)는 버린다
    return v & 0xFFFFFF;
}
/**
 *  0x00RRGGBB를 표면의 형식으로 바꾸기. 256색이면 가장 가까운 팔레트 색을 찾는다
 *
 *  입력   : d (const SURF*) - 그릴 표면
 *           pal (const DWORD*) - 팔레트의 색 256개(NULL 가능)
 *           c (DWORD) - 0x00RRGGBB
 *  반환   : DWORD - 픽셀 값
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_ReleaseDC() → px_from()
 *  호출하는 곳 : blit(), h32_sf_ReleaseDC()
 */
static DWORD px_from(const SURF* d, const DWORD* pal, DWORD c)
{
    // [비트] 0x00RRGGBB를 RGB565로 줄인다 : 빨강의 위 5비트, 초록의 위 6비트, 파랑의 위 5비트를 제자리로 옮긴다
    if (d->bpp == 16) return ((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x1F);
    if (d->bpp != 8) return c & 0xFFFFFF;
    if (!pal) return c & 255;
    int i, best = 0, bd = 0x7FFFFFFF;
    for (i = 0; i < 256; i++)
    {
        // [비트] 비트 23~16을 꺼낸다, 비트 15~8을 꺼낸다, 아래 8비트만 쓴다
        int r = (int)((pal[i] >> 16) & 255) - (int)((c >> 16) & 255), g = (int)((pal[i] >> 8) & 255) - (int)((c >> 8) & 255), b = (int)(pal[i] & 255) - (int)(c & 255);
        int dd = r * r + g * g + b * b;
        if (dd < bd) { bd = dd; best = i; if (!dd) break; }
    }
    return (DWORD)best;
}

typedef struct { int l, t, r, b; } RC;

/**
 *  바뀐 것이 화면에 보이는 표면이면 "다시 그려야 함" 표시하기
 *
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *           s (const SURF*) - 표면(그림)
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_ReleaseDC() → touched()
 *  호출하는 곳 : fill(), blit(), h32_sf_ReleaseDC(), h32_sf_SetPalette(), h32_sf_Unlock()
 */
static void touched(WOW64_GFX* g, const SURF* s) { if (s == g->primary) g->dirty = TRUE; }

/**
 *  표면의 한 범위를 한 색으로 채우기(표면 밖은 자른다)
 *
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *           s (SURF*) - 표면(그림)
 *           d (RC) - 범위
 *           v (DWORD) - 픽셀 값
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_Blt() → do_blt() → fill()
 *  호출하는 곳 : do_blt()
 *  호출하는 함수 : memset(), px_put(), touched()
 */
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
        if (s->bpp == 8) memset(row + d.l, (BYTE)v, d.r - d.l);
        else for (x = d.l; x < d.r; x++) px_put(s, row, x, v);
    }
    touched(g, s);
}

/**
 *  표면에서 표면으로 그림 복사하기
 *
 *  기능   : 크기가 다르면 늘리거나 줄이고(가장 가까운 픽셀), 형식이 다르면 색을 바꾸고, 투명색은 건너뛴다. 같은 표면 안에서 겹치게 옮길 때는
 *           덮어쓰지 않도록 아래 줄이나 오른쪽 끝부터 옮긴다.
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *           d (SURF*) - 그릴 표면
 *           dr (RC) - 그릴 범위
 *           s (SURF*) - 가져올 표면
 *           sr (RC) - 가져올 범위
 *           useKey (BOOL) - 투명색을 쓸지
 *           key (DWORD) - 비워 둘 색(투명색)
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_BltFast() → blit()
 *  호출하는 곳 : do_blt(), h32_sf_BltFast()
 *  호출하는 함수 : pal_for(), memcpy(), px_get(), px_from(), px_rgb(), px_put(), touched()
 */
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
            else memcpy(t, f, n);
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
/**
 *  그림이 나올 창 정하기(전체 화면 창 → clipper의 창 → SetCooperativeLevel의 창 → 활성 창)
 *
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *  반환   : DWORD - 창 핸들
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → … → wow_com_init() → media_start() → (태스크) media_task() → present() → media_hwnd()
 *           또는 부트로더 → START → Main() → … → wow_com_init() → media_start() → (태스크) media_task() → present() → media_hwnd()
 *  호출하는 곳 : present(), cursor_mode()
 */
static DWORD media_hwnd(WOW64_GFX* g)
{
    WIN32_PROCESS* p = g->st->proc;
    if (p->fsW) return A32(p->fsHwnd);
    if (g->primary && g->primary->clip && g->primary->clip->hwnd) return g->primary->clip->hwnd;
    return g->hwnd ? g->hwnd : A32(p->activeHwnd);
}

/**
 *  보이는 표면의 그림을 창의 버퍼에 옮기기
 *
 *  기능   : 전체 화면 게임이면 fsScale배로 늘려 그린다. 창 게임이면 보이는 표면이 바탕 화면 전체이므로, 창이 있는 위치의 그림을 가져온다.
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *  반환   : QWORD - 화면에 내보낼 창의 번호. 그릴 수 없으면 WINDOW_INVALIDID
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_com_init() → media_start() → (태스크) media_task() → present()
 *           또는 부트로더 → START → Main() → … → WoW64_LoadPE32() → wow_com_init() → media_start() → (태스크) media_task() → present()
 *  호출하는 곳 : media_task()
 *  호출하는 함수 : Win32_GetWindowByHwnd(), media_hwnd(), pal_for(), GetWindowWithWindowLock(), px_rgb(), px_get(), memcpy(), Unlock()
 */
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
                memcpy(w->pstWindowBuffer + (long)(WINDOW_TITLEBAR_HEIGHT + y * sc + i) * stride + 2, g->line, n * sc * (int)sizeof(COLOR));
        }
    Unlock(&w->stLock);
    return id;
}

/**
 *  게임이 마우스 모양을 숨기거나 직접 그리면, 그 창 위에서 바탕 화면의 마우스 모양 숨기기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_com_init() → media_start() → (태스크) media_task() → cursor_mode()
 *           또는 부트로더 → START → Main() → … → WoW64_LoadPE32() → wow_com_init() → media_start() → (태스크) media_task() → cursor_mode()
 *  호출하는 곳 : media_task()
 *  호출하는 함수 : GetTopWindowID(), Win32_GetWindowByHwnd(), media_hwnd(), GetWindowArea(), SetCursorHiddenArea()
 */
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

/**
 *  소리 표본 하나를 16비트 크기로 읽기
 *
 *  입력   : d (const BYTE*) - 소리 자료
 *           bits (WORD) - 표본의 비트 수(8이나 16)
 *           i (DWORD) - 표본 번호
 *  반환   : int - -32768 ~ 32767
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → … → media_start() → (태스크) media_task() → mix_program() → mix_pcm() → sample()
 *           또는 부트로더 → START → Main() → … → media_start() → (태스크) media_task() → mix_program() → mix_pcm() → sample()
 *  호출하는 곳 : mix_pcm()
 */
static inline int sample(const BYTE* d, WORD bits, DWORD i)
{
    // [비트] 8비트 표본은 128이 소리 없음이다. 128을 빼고 8비트 밀어 16비트 크기로 늘린다
    return bits == 8 ? ((int)d[i] - 128) << 8 : ((const short*)d)[i];
}

/**
 *  소리 자료를 48000Hz로 바꾸며 섞는 버퍼(gs_acc)에 더하기
 *
 *  입력   : d (const BYTE*) - 소리 자료
 *           frames (DWORD) - 전체 표본 수
 *           ch (WORD) - 채널 수
 *           bits (WORD) - 표본의 비트 수(8이나 16)
 *           rate (DWORD) - 자료의 주파수(Hz)
 *           pos (QWORD*) - 읽을 위치(위 32비트 표본 번호, 아래 32비트 그 사이)
 *           from (int) - 섞는 버퍼에서 시작할 위치
 *           loop (BOOL) - 끝에 닿으면 처음부터 되풀이할지
 *           gl (int) - 왼쪽 소리 크기(65536이 1배)
 *           gr (int) - 오른쪽 소리 크기
 *  출력   : pos (QWORD*) - 읽을 위치(위 32비트 표본 번호, 아래 32비트 그 사이)
 *  반환   : int - 채운 표본의 끝 위치. MIX_FRAMES보다 작으면 자료가 끝난 것이다
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → … → wow_com_init() → media_start() → (태스크) media_task() → mix_program() → mix_pcm()
 *           또는 부트로더 → START → Main() → … → wow_com_init() → media_start() → (태스크) media_task() → mix_program() → mix_pcm()
 *  호출하는 곳 : mix_program()
 *  호출하는 함수 : sample()
 */
static int mix_pcm(const BYTE* d, DWORD frames, WORD ch, WORD bits, DWORD rate, QWORD* pos, int from, BOOL loop, int gl, int gr)
{
    // [비트] 위치와 걸음은 32.32 고정 소수점이다(위 32비트 = 표본 번호, 아래 32비트 = 두 표본 사이의 위치)
    QWORD step = ((QWORD)rate << 32) / 48000, at = *pos, end = (QWORD)frames << 32;
    int i;
    for (i = from; i < MIX_FRAMES; i++)
    {
        if (at >= end)
        {
            if (!loop) break;
            at %= end;
        }
        // [비트] 왼쪽이나 오른쪽 가운데 하나라도 소리가 나면 계산한다
        if (gl | gr)
        {
            // [비트] 위 32비트 = 표본 번호
            DWORD f = (DWORD)(at >> 32), n = f + 1;
            // [비트] 두 표본 사이의 위치를 15비트(0~32767)로 꺼낸다
            int fr = (int)((at >> 17) & 0x7FFF), l, r;
            if (n >= frames) n = loop ? 0 : f;
            if (ch == 2)
            {
                // [비트] 두 표본 사이를 직선으로 이어 값을 얻는다. 15비트를 곱했으므로 15비트 되민다
                l = sample(d, bits, f * 2); l += ((sample(d, bits, n * 2) - l) * fr) >> 15;
                r = sample(d, bits, f * 2 + 1); r += ((sample(d, bits, n * 2 + 1) - r) * fr) >> 15;
            }
            else { l = sample(d, bits, f); l += ((sample(d, bits, n) - l) * fr) >> 15; r = l; }
            // [비트] 소리 크기는 65536이 1배다. 곱한 뒤 16비트 되민다
            gs_acc[i * 2] += (int)(((long)l * gl) >> 16);
            gs_acc[i * 2 + 1] += (int)(((long)r * gr) >> 16);
        }
        at += step;
    }
    *pos = at;
    return i;
}

/**
 *  프로그램의 이벤트 켜기
 *
 *  입력   : p (WIN32_PROCESS*) - 프로그램
 *           h (DWORD) - 이벤트 핸들(0x8400 + 번호)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_com_init() → (콜백) h32_timer_thread() → set_event()
 *           또는 부트로더 → START → Main() → … → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_com_init() → (콜백) h32_timer_thread() → set_event()
 *  호출하는 곳 : mix_program(), h32_timer_thread()
 */
static void set_event(WIN32_PROCESS* p, DWORD h)
{
    DWORD i = h - 0x8400U;
    if (i < WIN32_MAX_SYNCOBJS && p->syncObjs[i].used) p->syncObjs[i].signaled = 1;
}

/**
 *  한 프로그램의 소리 버퍼와 waveOut 자료를 모두 섞기
 *
 *  기능   : 알림 위치(IDirectSoundNotify)를 지나면 이벤트를 켜고, 다 쓴 waveOut 자료에는 "다 썼음" 표시를 한다.
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *  반환   : BOOL - 소리가 하나라도 났으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_com_init() → media_start() → (태스크) media_task() → mix_program()
 *           또는 부트로더 → START → Main() → … → WoW64_LoadPE32() → wow_com_init() → media_start() → (태스크) media_task() → mix_program()
 *  호출하는 곳 : media_task()
 *  호출하는 함수 : mix_pcm(), set_event()
 */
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
            // [비트] 위치의 위 32비트(표본 번호)에 표본 하나의 바이트 수를 곱해 바이트 위치로 바꾼다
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
            // [비트] 위치의 위 32비트가 전체 표본 수보다 작으면 아직 끝나지 않은 것이다
            if (n >= MIX_FRAMES && w->pos < ((QWORD)frames << 32)) break;
            at = n;
            w->pos = 0;
            w->played += h[1];
            // [비트] 비트 4(WHDR_INQUEUE)를 끄고 비트 0(WHDR_DONE)을 켠다 : 다 썼으니 버퍼를 다시 써도 된다
            h[4] = (h[4] & ~0x10U) | 1;                     // done
            __atomic_store_n(&w->head, (w->head + 1) % WAVE_QUEUE, __ATOMIC_RELEASE);
            if (w->cbType == 0x50000) set_event(g->st->proc, w->cb);
        }
    }
    return any;
}

/**
 *  섞은 소리를 16비트로 자르고 있는 사운드 드라이버(HDA → AC97 → USB)에 보내기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_com_init() → media_start() → (태스크) media_task() → play_chunk()
 *           또는 부트로더 → START → Main() → … → WoW64_LoadPE32() → wow_com_init() → media_start() → (태스크) media_task() → play_chunk()
 *  호출하는 곳 : media_task()
 *  호출하는 함수 : HDA_IsAvailable(), HDA_PlayPCM(), AC97_IsAvailable(), AC97_PlayPCM(), USB_Audio_IsAvailable(), USB_Audio_PlayPCM()
 */
static void play_chunk(void)
{
    int i;
    for (i = 0; i < MIX_FRAMES * 2; i++)
        gs_pcm[i] = (short)(gs_acc[i] > 32767 ? 32767 : gs_acc[i] < -32768 ? -32768 : gs_acc[i]);
    if (HDA_IsAvailable() && HDA_PlayPCM(gs_pcm, gs_pcm, sizeof(gs_pcm), 48000, 2, 16)) return;
    if (AC97_IsAvailable() && AC97_PlayPCM(gs_pcm, sizeof(gs_pcm), 48000, 2, 16)) return;
    if (USB_Audio_IsAvailable()) USB_Audio_PlayPCM(gs_pcm, sizeof(gs_pcm), 48000, 2, 16);
}

/**
 *  모든 32비트 프로그램의 그림과 소리를 돌보는 커널 태스크(끝나지 않는다)
 *
 *  기능   : 그림은 바뀐 것만, 앞선 그림에서 10밀리초가 지난 뒤에 보낸다. 화면으로 내보내는 동안은 잠금을 풀어 게임이 다음 그림을 그리게 한다.
 *           소리는 지금 시각보다 60밀리초 앞까지 미리 만들어 끊기지 않게 한다. 아무도 쓰지 않으면 50밀리초씩 쉰다.
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 32비트 앱 시작 → WoW64_LoadPE32() → wow_com_init() → media_start() → CreateTask() → media_task()
 *  호출하는 곳 : media_start()(주소를 넘김)
 *  호출하는 함수 : memset(), Lock(), GetTickCount(), present(), Unlock(), UpdateScreenByID(), cursor_mode(), mix_program(), play_chunk(), Sleep()
 */
static void media_task(void)
{
    QWORD start = 0, produced = 0, now, drawn[WIN32_MAX_PROCS];
    BOOL running = FALSE;
    int i;
    memset(drawn, 0, sizeof(drawn));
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
            memset(gs_acc, 0, sizeof(gs_acc));
            // [비트] 소리를 내는 프로그램이 하나라도 있으면 TRUE가 남는다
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

/**
 *  그림과 소리를 돌보는 태스크를 한 번만 시작하기
 *
 *  기능   : 여러 프로그램이 동시에 불러도 하나만 만들고, 나머지는 준비가 끝날 때까지 기다린다.
 *  입력   : 없음
 *  반환   : BOOL - 항상 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_com_init() → media_start()
 *           또는 부트로더 → START → Main() → … → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_com_init() → media_start()
 *  호출하는 곳 : wow_com_init()
 *  호출하는 함수 : InitializeMutex(), CreateTask(), media_task()(주소를 넘김), DebugLog_Write(), Sleep()
 */
static BOOL media_start(void)
{
    if (__sync_bool_compare_and_swap(&gs_mediaState, 0, 1))
    {
        InitializeMutex(&gs_mediaLock);
        __atomic_store_n(&gs_mediaState, 2, __ATOMIC_RELEASE);
        // [비트] TASK_FLAGS_MEDIUM, TASK_FLAGS_PROCESS, TASK_FLAGS_SYSTEM 표시를 함께 쓴다
        if (!CreateTask(TASK_FLAGS_MEDIUM | TASK_FLAGS_PROCESS | TASK_FLAGS_SYSTEM, 0, 0, (QWORD)media_task, TASK_LOADBALANCINGID))
            DebugLog_Write("WOW64", "The picture and sound task could not be started");
    }
    while (gs_mediaState != 2) Sleep(1);
    return TRUE;
}

// ============================================================================
// IDirectDraw
// ============================================================================
/**
 *  정한 화면 크기에 맞춰 게임 창을 전체 화면처럼 만들기
 *
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *  반환   : BOOL - 창이 있어서 바꿨으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_CreateSurface() → has_mode_window()
 *  호출하는 곳 : h32_dd_CreateSurface(), h32_dd_SetMode()
 *  호출하는 함수 : Win32_GetWindowByHwnd(), Win32_SetFullScreen()
 */
static BOOL has_mode_window(WOW64_GFX* g)
{
    WIN32_PROCESS* p = g->st->proc;
    DWORD h = g->hwnd && Win32_GetWindowByHwnd(p, P32(g->hwnd)) ? g->hwnd : A32(p->activeHwnd);
    if (!Win32_GetWindowByHwnd(p, P32(h))) return FALSE;
    Win32_SetFullScreen(p, P32(h), g->mw, g->mh);
    p->fsBpp = g->mbpp;
    return p->fsW ? TRUE : FALSE;
}
/**
 *  전체 화면을 그만두고 창을 보통 상태로 되돌리기
 *
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_Restore() → leave_mode()
 *  호출하는 곳 : dd_free(), h32_dd_Restore(), h32_dd_SetCoop()
 *  호출하는 함수 : Win32_SetFullScreen()
 */
static void leave_mode(WOW64_GFX* g)
{
    if (!g->mw) return;
    g->mw = g->mh = g->mbpp = 0;
    Win32_SetFullScreen(g->st->proc, NULL, 0, 0);
}
/**
 *  DirectDraw 개체를 없애고 화면 방식을 되돌리기
 *
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *           d (DDRAW*) - DirectDraw 개체
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_Release() → dd_free()
 *  호출하는 곳 : h32_dd_Release()
 *  호출하는 함수 : obj_free(), leave_mode()
 */
static void dd_free(WOW64_GFX* g, DDRAW* d)
{
    obj_free(g, &d->o);
    leave_mode(g);
}
/**
 *  DirectDraw 개체 만들기
 *
 *  입력   : out (DWORD) - 개체를 받을 곳의 32비트 주소
 *  반환   : DWORD - 0(DD_OK)이나 0x8007000E(메모리 없음)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_DirectDrawCreate() → dd_new()
 *  호출하는 곳 : h32_DirectDrawCreate()
 *  호출하는 함수 : gfx(), obj_new()
 */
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
/**
 *  DirectDraw 개체 만들기. a[1] = 개체를 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → DirectDrawCreate → WoW64_DispatchAPI() → h32_DirectDrawCreate() → dd_new() (그 뒤로는 개체의 함수 표 gs_dd로 직접 부른다)
 *  등록된 표 : gs_vWoW64ComSigs
 *  호출하는 함수 : dd_new()
 */
H(DirectDrawCreate)   { return a[1] ? dd_new(a[1]) : E_INVALID_; }
/**
 *  DirectDraw 7 만들기. 지원하지 않으므로 게임이 옛 방식으로 돌아가게 한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0x80004002(E_NOINTERFACE)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_DirectDrawCreateEx()
 *  등록된 표 : gs_vWoW64ComSigs
 */
H(DirectDrawCreateEx) { if (a[1]) *(DWORD*)P32(a[1]) = 0; return E_NOINTERFACE_; }
/**
 *  그래픽 카드 목록 얻기. a[0] = 하나마다 부를 함수, a[1] = 넘길 값. 하나만 알린다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_DirectDrawEnumerateA()
 *  등록된 표 : gs_vWoW64ComSigs
 *  호출하는 함수 : WoW64_Call32
 */
H(DirectDrawEnumerateA)
{
    static const char desc[] = "Primary Display Driver", name[] = "display";
    DWORD c[4] = { 0, A32(desc), A32(name), a[1] };
    WoW64_Call32(a[0], 4, c);
    return DD_OK;
}
#define DD    DDRAW* d = (DDRAW*)self_of(a[0], K_DDRAW); WOW64_GFX* g = gfx(); (void)g; if (!d) return E_INVALID_
/**
 *  다른 인터페이스 얻기. a[1] = GUID, a[2] = 받을 자리. IDirectDraw와 IDirectDraw2를 안다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_QI()
 *  등록된 표 : gs_dd
 *  호출하는 함수 : gfx(), self_of(), is_iid()
 */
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
/**
 *  쓰는 횟수 늘리기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 늘린 뒤의 횟수
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_AddRef()
 *  등록된 표 : gs_dd
 *  호출하는 함수 : gfx(), self_of()
 */
H(dd_AddRef)  { DD; return (DWORD)__sync_add_and_fetch(&d->o.refs, 1); }
/**
 *  쓰는 횟수 줄이기. 0이 되면 없애고 화면 방식을 되돌린다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 줄인 뒤의 횟수
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_Release()
 *  등록된 표 : gs_dd
 *  호출하는 함수 : gfx(), self_of(), dd_free()
 */
H(dd_Release) { DD; int r = __sync_sub_and_fetch(&d->o.refs, 1); if (r <= 0) { dd_free(g, d); return 0; } return (DWORD)r; }
/**
 *  clipper 만들기. a[2] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_CreateClipper()
 *  등록된 표 : gs_dd
 *  호출하는 함수 : gfx(), self_of(), obj_new()
 */
H(dd_CreateClipper)
{
    DD;
    CLIP* c = (CLIP*)obj_new(g, K_CLIP, sizeof(CLIP));
    if (!c) return E_OUTOFMEMORY_;
    c->face.vtbl = g->vt[4]; c->face.self = A32(c);
    *(DWORD*)P32(a[2]) = A32(&c->face);
    return DD_OK;
}
/**
 *  팔레트의 색 바꾸기
 *
 *  입력   : p (PAL*) - 팔레트
 *           first (DWORD) - 첫 번호
 *           count (DWORD) - 개수
 *           e (const BYTE*) - 색(빨강, 초록, 파랑, 옵션 4바이트씩)
 *  출력   : p (PAL*) - 팔레트
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_CreatePalette() → pal_set()
 *  호출하는 곳 : h32_dd_CreatePalette(), h32_pl_Set()
 *  호출하는 함수 : memcpy()
 */
static void pal_set(PAL* p, DWORD first, DWORD count, const BYTE* e)
{
    DWORD i;
    for (i = 0; i < count && first + i < 256; i++, e += 4)
    {
        memcpy(p->raw[first + i], e, 4);
        // [비트] 팔레트 항목의 빨강, 초록, 파랑 바이트를 0x00RRGGBB로 모은다
        p->e[first + i] = ((DWORD)e[0] << 16) | ((DWORD)e[1] << 8) | e[2];
    }
}
/**
 *  팔레트 만들기. a[1] = 옵션, a[2] = 처음 색, a[3] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_CreatePalette()
 *  등록된 표 : gs_dd
 *  호출하는 함수 : gfx(), self_of(), obj_new(), pal_set()
 */
H(dd_CreatePalette)
{
    DD;
    PAL* p = (PAL*)obj_new(g, K_PAL, sizeof(PAL));
    if (!p) return E_OUTOFMEMORY_;
    p->face.vtbl = g->vt[3]; p->face.self = A32(p);
    p->caps = a[1];
    // [비트] 비트 0(DDPCAPS_4BIT)이면 16색, 아니면 256색
    if (a[2]) pal_set(p, 0, (a[1] & 1) ? 16 : 256, (BYTE*)P32(a[2]));
    *(DWORD*)P32(a[3]) = A32(&p->face);
    return DD_OK;
}
/**
 *  색 형식(DDPIXELFORMAT) 채우기
 *
 *  입력   : bpp (int) - 픽셀의 비트 수
 *  출력   : f (DWORD*) - 색 형식 구조체
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_EnumDisplayModes() → put_format()
 *  호출하는 곳 : put_desc(), h32_dd_EnumDisplayModes(), h32_dd_GetDisplayMode(), h32_sf_GetFormat()
 *  호출하는 함수 : memset()
 */
static void put_format(DWORD* f, int bpp)
{
    memset(f, 0, 32);
    f[0] = 32; f[1] = bpp == 8 ? 0x60 : 0x40; f[3] = (DWORD)bpp;
    if (bpp == 16) { f[4] = 0xF800; f[5] = 0x07E0; f[6] = 0x1F; }
    else if (bpp > 16) { f[4] = 0xFF0000; f[5] = 0xFF00; f[6] = 0xFF; }
}
/**
 *  표면의 정보(DDSURFACEDESC) 채우기
 *
 *  입력   : o (DWORD*) - 정보. 첫 칸에 적힌 크기에 맞춰 채운다
 *           s (const SURF*) - 표면(그림)
 *           bits (BOOL) - TRUE이면 픽셀의 주소도 넣는다
 *  출력   : o (DWORD*) - 정보. 첫 칸에 적힌 크기에 맞춰 채운다
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_EnumAttached() → put_desc()
 *  호출하는 곳 : h32_sf_EnumAttached(), h32_sf_GetDesc(), h32_sf_Lock()
 *  호출하는 함수 : memset(), put_format()
 */
static void put_desc(DWORD* o, const SURF* s, BOOL bits)
{
    DWORD size = o[0];
    if (size != 124) size = 108;
    memset(o, 0, (int)size);
    o[0] = size;
    // [비트] 채워진 필드 표시 : 1 종류, 2 높이, 4 너비, 8 줄 간격, 0x1000 색 형식, 0x800 픽셀 주소, 0x20 뒷면 수
    o[1] = 1 | 2 | 4 | 8 | 0x1000 | (bits ? 0x800 : 0) | (s->backCount ? 0x20 : 0);
    o[2] = (DWORD)s->h; o[3] = (DWORD)s->w; o[4] = (DWORD)s->pitch; o[5] = (DWORD)s->backCount;
    o[9] = bits ? A32(s->bits) : 0;
    put_format(o + 18, s->bpp);
    o[26] = s->caps;
}
/**
 *  표면 하나 만들기(픽셀은 0으로 채운다)
 *
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *           w (int) - 너비
 *           h (int) - 높이
 *           bpp (int) - 픽셀의 비트 수
 *           caps (DWORD) - 종류 비트(DDSCAPS_…)
 *  반환   : SURF* - 표면. 크기가 이상하거나 메모리가 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_CreateSurface() → surf_new()
 *  호출하는 곳 : h32_dd_CreateSurface()
 *  호출하는 함수 : obj_new(), wow_heap_alloc(), obj_free()
 */
static SURF* surf_new(WOW64_GFX* g, int w, int h, int bpp, DWORD caps)
{
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return NULL;
    SURF* s = (SURF*)obj_new(g, K_SURF, sizeof(SURF));
    if (!s) return NULL;
    s->face.vtbl = g->vt[2]; s->face.self = A32(s);
    s->w = w; s->h = h; s->bpp = bpp; s->caps = caps;
    // [비트] 줄 간격을 8의 배수로 올린다(7을 더하고 아래 3비트를 지운다)
    s->pitch = (w * (bpp / 8) + 7) & ~7;
    s->bits = (BYTE*)wow_heap_alloc(g->st, (QWORD)s->pitch * h, TRUE);
    if (!s->bits) { obj_free(g, &s->o); return NULL; }
    return s;
}
/**
 *  프로그램이 보는 화면의 크기와 색 수 얻기. 정한 방식이 없으면 실제 화면의 32비트다
 *
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *  출력   : w (int*) - 너비
 *           h (int*) - 높이
 *           bpp (int*) - 픽셀의 비트 수
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_CreateSurface() → screen_mode()
 *  호출하는 곳 : h32_dd_CreateSurface(), h32_dd_GetDisplayMode()
 *  호출하는 함수 : GetScreenArea(), GetRectangleWidth(), GetRectangleHeight()
 */
static void screen_mode(WOW64_GFX* g, int* w, int* h, int* bpp)
{
    if (g->mw) { *w = g->mw; *h = g->mh; *bpp = g->mbpp; return; }
    RECT r;
    GetScreenArea(&r);
    *w = GetRectangleWidth(&r); *h = GetRectangleHeight(&r); *bpp = 32;
}
/**
 *  표면 만들기. a[1] = 바라는 크기, 종류, 형식, a[2] = 받을 자리
 *
 *  기능   : 보이는 표면이면 화면 크기로 만들고, 바라는 수(4까지)만큼 뒷면을 이어 붙인다. 깊이 버퍼와 압축 형식은 만들지 않는다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_CreateSurface()
 *  등록된 표 : gs_dd
 *  호출하는 함수 : gfx(), self_of(), screen_mode(), has_mode_window(), surf_new(), surf_release(), Lock(), Unlock()
 */
H(dd_CreateSurface)
{
    DD;
    DWORD* ds = (DWORD*)P32(a[1]);
    int w, h, bpp, i;
    if (!ds || !a[2]) return E_INVALID_;
    *(DWORD*)P32(a[2]) = 0;
    // [비트] 비트 0(DDSD_CAPS)이 켜져 있어야 종류 필드가 채워진 것이다. 없으면 보통 표면(0x40)으로 본다
    DWORD caps = (ds[1] & 1) ? ds[26] : 0x40;
    screen_mode(g, &w, &h, &bpp);
    // [비트] 비트 9(DDSCAPS_PRIMARYSURFACE) : 화면에 보이는 표면
    if (caps & 0x200)
    {
        if (g->mw && !g->st->proc->fsW) has_mode_window(g);
        // [비트] 비트 5(DDSD_BACKBUFFERCOUNT)가 켜져 있으면 뒷면의 수가 채워져 있다
        int backs = (ds[1] & 0x20) ? (int)ds[5] : 0;
        if (backs > 4) return E_OUTOFMEMORY_;
        // [비트] 비트 14(비디오 메모리), 15(보임), 5(FLIP을 할 수 있음)를 더한다
        SURF* s = surf_new(g, w, h, bpp, caps | 0x4000 | 0x8000 | (backs ? 0x20 : 0));
        if (!s) return E_OUTOFMEMORY_;
        SURF* last = s;
        s->backCount = backs;
        for (i = 0; i < backs; i++)
        {
            // [비트] 뒷면의 종류 : 비트 14(비디오 메모리), 0x18(여러 면으로 된 것, FLIP을 할 수 있음), 첫 뒷면은 비트 2(BACKBUFFER)도 켠다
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
    // [비트] 비트 17(DDSCAPS_ZBUFFER) : 깊이 버퍼는 만들지 않는다
    if (caps & 0x20000) return E_INVALID_;                  // Z buffers
    // [비트] 비트 1(높이)과 비트 2(너비)가 둘 다 채워져 있을 때만 바라는 크기를 쓴다
    if ((ds[1] & 6) == 6) { h = (int)ds[2]; w = (int)ds[3]; }
    // [비트] 비트 12(DDSD_PIXELFORMAT) : 바라는 색 형식이 채워져 있다
    if (ds[1] & 0x1000)
    {
        // [비트] 색 형식의 비트 5(DDPF_PALETTEINDEXED8) : 256색
        if (ds[19] & 0x20) bpp = 8;
        // [비트] 색 형식의 비트 2(DDPF_FOURCC) : 압축된 그림이라 지원하지 않는다
        else if (ds[19] & 4) return 0x88760091U;            // DDERR_INVALIDPIXELFORMAT: compressed formats
        else if (ds[21]) bpp = ds[21] == 15 ? 16 : (int)ds[21];
        if (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) return 0x88760091U;
    }
    // [비트] 0x4800(비디오 메모리나 시스템 메모리) 가운데 하나도 없으면 비디오 메모리라고 적는다
    SURF* s = surf_new(g, w, h, bpp, (caps & 0x4800) ? caps : caps | 0x4000);
    if (!s) return E_OUTOFMEMORY_;
    // [비트] 비트 16(DDSD_CKSRCBLT) : 투명색이 함께 왔다
    if (ds[1] & 0x10000) { s->hasKey = TRUE; s->key = ds[16]; }
    *(DWORD*)P32(a[2]) = A32(&s->face);
    return DD_OK;
}
/**
 *  쓸 수 있는 화면 방식 목록 얻기. a[2] = 바라는 조건, a[3] = 넘길 값, a[4] = 하나마다 부를 함수
 *
 *  기능   : 640x480, 800x600, 1024x768, 1280x1024를 8, 16, 32비트로 알린다. 함수가 0을 돌려주면 멈춘다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_EnumDisplayModes()
 *  등록된 표 : gs_dd
 *  호출하는 함수 : gfx(), self_of(), memset(), put_format(), WoW64_Call32
 */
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
            // [비트] 바라는 너비(비트 2), 높이(비트 1), 색 수(비트 12)가 채워져 있으면 맞는 것만 알린다
            if (want && (want[1] & 4) && want[3] != size[i][0]) continue;
            if (want && (want[1] & 2) && want[2] != size[i][1]) continue;
            if (want && (want[1] & 0x1000) && want[21] != depth[k]) continue;
            memset(ds, 0, sizeof(ds));
            // [비트] 채워진 필드 표시 : 높이, 너비, 줄 간격, 색 형식, 주사율(0x40000)
            ds[0] = 108; ds[1] = 2 | 4 | 8 | 0x1000 | 0x40000;
            ds[2] = size[i][1]; ds[3] = size[i][0]; ds[4] = (DWORD)size[i][0] * depth[k] / 8; ds[6] = 60;
            put_format(ds + 18, depth[k]);
            if (!WoW64_Call32(a[4], 2, c)) return DD_OK;
        }
    return DD_OK;
}
/**
 *  그래픽 카드의 능력 얻기. a[1] = 하드웨어, a[2] = 소프트웨어. 둘 다 같은 값을 채운다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_GetCaps()
 *  등록된 표 : gs_dd
 *  호출하는 함수 : gfx(), self_of(), memset()
 */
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
        memset(c, 0, (int)size);
        c[0] = size;
        // [비트] 할 수 있는 일을 비트로 알린다 : 복사, 늘리기, 투명색, 색 채우기 등
        c[1] = 0x40 | 0x200 | 0x400000 | 0x4000000 | 0x100000 | 0x80;       // blit, stretch, colour key, fill, ...
        c[3] = 0x200;                                       // source colour key
        // [비트] 팔레트 능력 : 8비트 팔레트, 보이는 표면의 팔레트, 256색 모두 쓰기
        c[6] = 4 | 0x10 | 0x40;                             // 8-bit palettes
        c[15] = 64 * 1024 * 1024; c[16] = 48 * 1024 * 1024;
        // [비트] 만들 수 있는 표면의 종류 : 보이는 표면, 보통 표면, 시스템 메모리, 비디오 메모리, FLIP, 뒷면
        if (size >= 124) c[30] = 0x200 | 0x40 | 0x800 | 0x4000 | 0x10 | 8 | 4;
    }
    return DD_OK;
}
/**
 *  지금 화면의 크기와 색 수 얻기. a[1] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_GetDisplayMode()
 *  등록된 표 : gs_dd
 *  호출하는 함수 : gfx(), self_of(), screen_mode(), memset(), put_format()
 */
H(dd_GetDisplayMode)
{
    DD;
    DWORD* o = (DWORD*)P32(a[1]);
    int w, h, bpp;
    screen_mode(g, &w, &h, &bpp);
    DWORD size = o[0] == 124 ? 124 : 108;
    memset(o, 0, (int)size);
    // [비트] 채워진 필드 표시 : 높이, 너비, 줄 간격, 색 형식, 주사율(0x40000)
    o[0] = size; o[1] = 2 | 4 | 8 | 0x1000 | 0x40000;
    o[2] = (DWORD)h; o[3] = (DWORD)w; o[4] = (DWORD)(w * bpp / 8); o[6] = 60;
    put_format(o + 18, bpp);
    return DD_OK;
}
/**
 *  쓸 수 있는 영상 형식 얻기. 하나도 없다. a[1] = 개수를 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_GetFourCC()
 *  등록된 표 : gs_dd
 */
H(dd_GetFourCC)  { if (a[1]) *(DWORD*)P32(a[1]) = 0; return DD_OK; }
/**
 *  GDI가 쓰는 표면 얻기. 보이는 표면을 준다. a[1] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_GetGDI()
 *  등록된 표 : gs_dd
 *  호출하는 함수 : gfx(), self_of()
 */
H(dd_GetGDI)
{
    DD;
    if (!g->primary) return DDERR_NOTFOUND_;
    __sync_add_and_fetch(&g->primary->o.refs, 1);
    *(DWORD*)P32(a[1]) = A32(&g->primary->face);
    return DD_OK;
}
/**
 *  화면 주사율 얻기. 항상 60. a[1] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_Monitor()
 *  등록된 표 : gs_dd
 */
H(dd_Monitor)    { *(DWORD*)P32(a[1]) = 60; return DD_OK; }
/**
 *  지금 그리는 화면 줄 얻기. 시계로 흉내 낸다. a[1] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_ScanLine()
 *  등록된 표 : gs_dd
 *  호출하는 함수 : GetTickCount()
 */
H(dd_ScanLine)   { *(DWORD*)P32(a[1]) = (DWORD)((GetTickCount() % 16) * 30); return DD_OK; }
/**
 *  화면 그리기 사이의 쉬는 때인지 묻기. 시계로 흉내 낸다. a[1] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_VBStatus()
 *  등록된 표 : gs_dd
 *  호출하는 함수 : GetTickCount()
 */
H(dd_VBStatus)   { *(DWORD*)P32(a[1]) = (GetTickCount() % 16) < 2 ? 1 : 0; return DD_OK; }
/**
 *  다음 화면이 시작될 때까지 기다리기(16밀리초마다)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_WaitVB()
 *  등록된 표 : gs_dd
 *  호출하는 함수 : GetTickCount(), Sleep()
 */
H(dd_WaitVB)     { (void)a; QWORD t = GetTickCount(); Sleep(16 - t % 16); return DD_OK; }
/**
 *  원래 화면 방식으로 되돌리기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_Restore()
 *  등록된 표 : gs_dd
 *  호출하는 함수 : gfx(), self_of(), leave_mode()
 */
H(dd_Restore)    { DD; leave_mode(g); return DD_OK; }
/**
 *  그림을 보일 창과 전체 화면 여부 정하기. a[1] = 창, a[2] = 옵션
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_SetCoop()
 *  등록된 표 : gs_dd
 *  호출하는 함수 : gfx(), self_of(), leave_mode()
 */
H(dd_SetCoop)
{
    DD;
    g->coop = a[2];
    if (a[1]) g->hwnd = a[1];
    // [비트] 비트 4(DDSCL_EXCLUSIVE)가 없으면 전체 화면을 그만둔 것이다
    if (!(a[2] & 0x10)) leave_mode(g);
    return DD_OK;
}
/**
 *  화면 방식 바꾸기. a[1] = 너비, a[2] = 높이, a[3] = 색 수
 *
 *  기능   : 실제 해상도는 그대로 두고 게임 창을 그 크기의 전체 화면처럼 만든다. 320x200보다 작거나 실제 화면보다 크면 거절한다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_SetMode()
 *  등록된 표 : gs_dd
 *  호출하는 곳 : make_table()(주소를 넘김)
 *  호출하는 함수 : gfx(), self_of(), GetScreenArea(), GetRectangleWidth(), GetRectangleHeight(), has_mode_window(), DebugLog_Write(), wow_activate_window()
 */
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
/**
 *  비디오 메모리의 크기 얻기. a[2] = 전체(64MB), a[3] = 남은 크기(48MB)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_VidMem()
 *  등록된 표 : gs_dd
 */
H(dd_VidMem)     { if (a[2]) *(DWORD*)P32(a[2]) = 64 * 1024 * 1024; if (a[3]) *(DWORD*)P32(a[3]) = 48 * 1024 * 1024; return DD_OK; }
/**
 *  할 일 없이 성공했다고 답하는 메서드
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_dd] h32_ok()
 *  등록된 표 : gs_buf, gs_clip, gs_dd, gs_ds, gs_pal, gs_surf, gs_vWoW64ComSigs
 */
H(ok)            { (void)a; return DD_OK; }
/**
 *  만들지 않은 메서드
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0x80004001(E_NOTIMPL)
 *  콜스택 : 32비트 앱 → [gs_dd] h32_notimpl()
 *  등록된 표 : gs_clip, gs_dd, gs_surf, gs_vWoW64ComSigs
 */
H(notimpl)       { (void)a; return E_NOTIMPL_; }

// ============================================================================
// IDirectDrawSurface
// ============================================================================
#define SF    SURF* s = (SURF*)self_of(a[0], K_SURF); WOW64_GFX* g = gfx(); (void)g; if (!s) return E_INVALID_
/**
 *  표면의 다른 인터페이스 얻기. a[1] = GUID, a[2] = 받을 자리. IDirectDrawSurface 1, 2, 3을 안다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_QI()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of(), is_iid()
 */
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
/**
 *  쓰는 횟수 늘리기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 늘린 뒤의 횟수
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_AddRef()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of()
 */
H(sf_AddRef)  { SF; return (DWORD)__sync_add_and_fetch(&s->o.refs, 1); }
/**
 *  쓰는 횟수 줄이기. 0이 되면 없앤다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 줄인 뒤의 횟수
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_Release()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of(), surf_release()
 */
H(sf_Release) { SF; int r = s->o.refs - 1; surf_release(g, s); return (DWORD)(r < 0 ? 0 : r); }
/**
 *  뒷면으로 쓸 표면 붙이기. a[1] = 붙일 표면
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_AddAttached()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of()
 */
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
/**
 *  프로그램이 준 범위 읽기. 주지 않았으면 표면 전체
 *
 *  입력   : p (DWORD) - 범위의 32비트 주소(0 가능)
 *           s (const SURF*) - 표면(그림)
 *  반환   : RC - 범위
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_BltFast() → rect_or()
 *  호출하는 곳 : do_blt(), h32_sf_BltFast(), h32_sf_Lock()
 *  호출하는 함수 : memcpy()
 */
static RC rect_or(DWORD p, const SURF* s)
{
    RC r = { 0, 0, s->w, s->h };
    if (p) memcpy(&r, P32(p), 16);
    return r;
}
/**
 *  채우기와 복사의 공통 부분
 *
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *           s (SURF*) - 표면(그림)
 *           dst (DWORD) - 그릴 범위의 32비트 주소
 *           srcFace (DWORD) - 가져올 표면
 *           src (DWORD) - 가져올 범위의 32비트 주소
 *           flags (DWORD) - DDBLT_… 비트
 *           fxp (DWORD) - 채울 색, 투명색 등(DDBLTFX)의 32비트 주소
 *  반환   : DWORD - 0(DD_OK). 투명색을 쓰라는데 정해 두지 않았으면 DDERR_NOCOLORKEY
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_Blt() → do_blt()
 *  호출하는 곳 : h32_sf_Blt(), h32_sf_BltBatch()
 *  호출하는 함수 : rect_or(), fill(), self_of(), blit()
 */
static DWORD do_blt(WOW64_GFX* g, SURF* s, DWORD dst, DWORD srcFace, DWORD src, DWORD flags, DWORD fxp)
{
    RC d = rect_or(dst, s);
    DWORD* fx = (DWORD*)P32(fxp);
    // [비트] 비트 10(DDBLT_COLORFILL) : 한 색으로 채우기
    if (flags & 0x400) { if (fx) fill(g, s, d, fx[20]); return DD_OK; }
    SURF* f = (SURF*)self_of(srcFace, K_SURF);
    // [비트] 비트 17(DDBLT_ROP) : 래스터 연산. WHITENESS(0x00FF0062)이면 흰색, 아니면 검은색으로 채운다
    if ((flags & 0x20000) && fx && !f) { fill(g, s, d, fx[2] == 0x00FF0062U ? 0xFFFFFFFFU : 0); return DD_OK; }
    if (!f) return DD_OK;
    // [비트] 비트 15(DDBLT_KEYSRC) : 원본 표면에 정해 둔 투명색은 복사하지 않는다
    if (flags & 0x8000) { if (!f->hasKey) return DDERR_NOCOLORKEY_; blit(g, s, d, f, rect_or(src, f), TRUE, f->key); }
    // [비트] 비트 16(DDBLT_KEYSRCOVERRIDE) : 이번 호출에 함께 온 투명색을 쓴다
    else if ((flags & 0x10000) && fx) blit(g, s, d, f, rect_or(src, f), TRUE, fx[23]);
    else blit(g, s, d, f, rect_or(src, f), FALSE, 0);
    return DD_OK;
}
/**
 *  색을 채우거나 그림을 늘리고 줄여 복사하기. a[1] = 그릴 범위, a[2] = 원본, a[3] = 원본의 범위, a[4] = 옵션, a[5] = 효과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_Blt()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of(), do_blt()
 */
H(sf_Blt)     { SF; return do_blt(g, s, a[1], a[2], a[3], a[4], a[5]); }
/**
 *  여러 번의 복사를 한꺼번에 하기. a[1] = 목록, a[2] = 개수
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_BltBatch()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of(), do_blt()
 */
H(sf_BltBatch)
{
    SF;
    DWORD i, *b = (DWORD*)P32(a[1]);                        // { dest rect, source, source rect, flags, effects }
    for (i = 0; b && i < a[2]; i++, b += 5) do_blt(g, s, b[0], b[1], b[2], b[3], b[4]);
    return DD_OK;
}
/**
 *  크기를 바꾸지 않고 복사하기. a[1] a[2] = 그릴 위치, a[3] = 원본, a[4] = 원본의 범위, a[5] = 옵션
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_BltFast()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of(), rect_or(), blit()
 */
H(sf_BltFast)
{
    SF;
    SURF* f = (SURF*)self_of(a[3], K_SURF);
    if (!f) return E_INVALID_;
    RC sr = rect_or(a[4], f), d = { (int)a[1], (int)a[2], (int)a[1] + sr.r - sr.l, (int)a[2] + sr.b - sr.t };
    // [비트] 비트 0(DDBLTFAST_SRCCOLORKEY) : 투명색을 쓴다
    if ((a[5] & 1) && !f->hasKey) return DDERR_NOCOLORKEY_;
    blit(g, s, d, f, sr, (a[5] & 1) ? TRUE : FALSE, f->key);
    return DD_OK;
}
/**
 *  붙인 뒷면 떼기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_DelAttached()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of(), surf_release()
 */
// [비트] 뒷면이 보이는 표면(비트 9)이면 그대로 둔다
H(sf_DelAttached) { SF; SURF* b = s->back; if (b && !(s->caps & 0x200)) { s->back = NULL; surf_release(g, b); } return DD_OK; }
/**
 *  붙은 표면 목록 얻기. a[1] = 넘길 값, a[2] = 하나마다 부를 함수
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_EnumAttached()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of(), put_desc(), WoW64_Call32
 */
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
/**
 *  뒷면을 앞으로 보내 화면에 보이기
 *
 *  기능   : 픽셀을 복사하지 않고, 이어진 표면들의 픽셀 주소를 한 칸씩 돌린다. Windows처럼 다음 화면까지(16밀리초) 기다려 게임이 너무 빨리
 *           돌지 않게 한다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_Flip()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of(), Lock(), Unlock(), GetTickCount(), Sleep()
 */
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
/**
 *  붙은 뒷면 얻기. a[2] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_GetAttached()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of()
 */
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
/**
 *  표면의 종류 얻기. a[1] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_GetCaps()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of()
 */
H(sf_GetCaps)    { SF; *(DWORD*)P32(a[1]) = s->caps; return DD_OK; }
/**
 *  표면에 붙은 clipper 얻기. a[1] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_GetClipper()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of()
 */
H(sf_GetClipper) { SF; if (!s->clip) return DDERR_NOCLIPPER_; __sync_add_and_fetch(&s->clip->o.refs, 1); *(DWORD*)P32(a[1]) = A32(&s->clip->face); return DD_OK; }
/**
 *  투명색 얻기. a[1] = 원본용인지 대상용인지, a[2] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_GetKey()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of()
 */
H(sf_GetKey)
{
    SF;
    DWORD* k = (DWORD*)P32(a[2]);
    // [비트] 비트 3(DDCKEY_SRCBLT) : 원본의 투명색. 아니면 대상의 투명색
    if (a[1] & 8) { if (!s->hasKey) return DDERR_NOCOLORKEY_; k[0] = k[1] = s->key; }
    else { if (!s->hasKeyDst) return DDERR_NOCOLORKEY_; k[0] = k[1] = s->keyDst; }
    return DD_OK;
}
/**
 *  투명색 정하기. a[1] = 원본용인지 대상용인지, a[2] = 색(0이면 없앤다)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_SetKey()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of()
 */
H(sf_SetKey)
{
    SF;
    DWORD* k = (DWORD*)P32(a[2]);
    // [비트] 비트 3(DDCKEY_SRCBLT) : 원본의 투명색. 아니면 대상의 투명색
    if (a[1] & 8) { s->hasKey = k ? TRUE : FALSE; if (k) s->key = k[0]; }
    else { s->hasKeyDst = k ? TRUE : FALSE; if (k) s->keyDst = k[0]; }
    return DD_OK;
}
/**
 *  표면에 GDI로 그릴 수 있게 DC 만들기. a[1] = 받을 자리
 *
 *  기능   : 표면의 그림을 32비트 비트맵으로 복사해 두고, 그 비트맵을 고른 DC를 준다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_GetDC()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of(), pal_for(), px_rgb(), px_get()
 */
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
            // [비트] 맨 위 8비트(투명도 자리)를 지운다
            for (x = 0; x < s->w; x++) o[x] = (COLOR)(pal->e[row[x]] & 0xFFFFFF);
            continue;
        }
        for (x = 0; x < s->w; x++) b->pixels[(long)y * b->w + x] = px_rgb(s, pal ? pal->e : NULL, px_get(s, row, x));
    }
    s->dc = dc; s->dcBitmap = bm;
    *(DWORD*)P32(a[1]) = dc;
    return DD_OK;
}
/**
 *  GDI로 그린 것을 표면에 되돌려 쓰기
 *
 *  기능   : 바뀐 픽셀만 표면의 형식으로 바꿔 쓴다. 팔레트에는 같은 색이 여러 번 있을 수 있어서, 바뀌지 않은 픽셀을 건드리면 번호가 달라진다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_ReleaseDC()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of(), pal_for(), px_rgb(), px_get(), px_put(), px_from(), touched()
 */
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
            // [비트] 두 색을 XOR 해서 아래 24비트가 모두 0이면 같은 색이다. 바뀌지 않은 픽셀은 건너뛴다
            if (s->bpp == 8 && pe && !((in[x] ^ pe[row[x]]) & 0xFFFFFF)) continue;
            // Only what was drawn: several palette entries can have the same colour
            // [비트] 색은 아래 24비트만 쓴다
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
/**
 *  표면의 팔레트 얻기. a[1] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_GetPalette()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of()
 */
H(sf_GetPalette) { SF; if (!s->pal) return DDERR_NOPALETTE_; __sync_add_and_fetch(&s->pal->o.refs, 1); *(DWORD*)P32(a[1]) = A32(&s->pal->face); return DD_OK; }
/**
 *  표면에 팔레트 붙이기. a[1] = 팔레트(0이면 뗀다)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_SetPalette()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of(), Lock(), touched(), Unlock(), pal_release()
 */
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
/**
 *  표면에 clipper 붙이기. a[1] = clipper(0이면 뗀다)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_SetClipper()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of(), Lock(), Unlock(), clip_release()
 */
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
/**
 *  표면의 색 형식 얻기. a[1] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_GetFormat()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of(), put_format()
 */
H(sf_GetFormat)  { SF; put_format((DWORD*)P32(a[1]), s->bpp); return DD_OK; }
/**
 *  표면의 크기와 형식 얻기. a[1] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_GetDesc()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of(), put_desc()
 */
H(sf_GetDesc)    { SF; put_desc((DWORD*)P32(a[1]), s, FALSE); return DD_OK; }
/**
 *  픽셀에 직접 쓸 주소 얻기. a[1] = 범위(0이면 전체), a[2] = 결과. 범위를 주면 그 왼쪽 위 픽셀의 주소다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_Lock()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of(), put_desc(), rect_or()
 */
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
/**
 *  픽셀에 직접 쓰기 끝내기. 보이는 표면이면 화면에 나오게 표시한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_Unlock()
 *  등록된 표 : gs_surf
 *  호출하는 함수 : gfx(), self_of(), touched()
 */
H(sf_Unlock)     { SF; s->locked = 0; touched(g, s); return DD_OK; }
/**
 *  겹쳐 보이는 표면에만 되는 기능
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0x88760118(DDERR_NOTAOVERLAYSURFACE)
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_NoOverlay()
 *  등록된 표 : gs_surf
 */
H(sf_NoOverlay)  { (void)a; return 0x88760118U; }           // DDERR_NOTAOVERLAYSURFACE
/**
 *  표면을 만든 DirectDraw 얻기. 만들지 않은 기능이다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0x80004001(E_NOTIMPL)
 *  콜스택 : 32비트 앱 → [gs_surf] h32_sf_GetDD()
 *  등록된 표 : gs_surf
 */
H(sf_GetDD)      { (void)a; return E_NOTIMPL_; }

// ============================================================================
// IDirectDrawPalette, IDirectDrawClipper
// ============================================================================
#define PL    PAL* p = (PAL*)self_of(a[0], K_PAL); WOW64_GFX* g = gfx(); (void)g; if (!p) return E_INVALID_
/**
 *  팔레트의 다른 인터페이스 얻기. a[1] = GUID, a[2] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_pal] h32_pl_QI()
 *  등록된 표 : gs_pal
 *  호출하는 함수 : gfx(), self_of(), is_iid()
 */
H(pl_QI)      { PL; if (!is_iid(a[1], 0) && !is_iid(a[1], 0x6C14DB84U)) { *(DWORD*)P32(a[2]) = 0; return E_NOINTERFACE_; } __sync_add_and_fetch(&p->o.refs, 1); *(DWORD*)P32(a[2]) = a[0]; return DD_OK; }
/**
 *  쓰는 횟수 늘리기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 늘린 뒤의 횟수
 *  콜스택 : 32비트 앱 → [gs_pal] h32_pl_AddRef()
 *  등록된 표 : gs_pal
 *  호출하는 함수 : gfx(), self_of()
 */
H(pl_AddRef)  { PL; return (DWORD)__sync_add_and_fetch(&p->o.refs, 1); }
/**
 *  쓰는 횟수 줄이기. 0이 되면 없앤다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 줄인 뒤의 횟수
 *  콜스택 : 32비트 앱 → [gs_pal] h32_pl_Release()
 *  등록된 표 : gs_pal
 *  호출하는 함수 : gfx(), self_of(), pal_release()
 */
H(pl_Release) { PL; int r = p->o.refs - 1; pal_release(g, p); return (DWORD)(r < 0 ? 0 : r); }
/**
 *  팔레트의 종류 얻기. a[1] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_pal] h32_pl_GetCaps()
 *  등록된 표 : gs_pal
 *  호출하는 함수 : gfx(), self_of()
 */
H(pl_GetCaps) { PL; *(DWORD*)P32(a[1]) = p->caps; return DD_OK; }
/**
 *  팔레트의 색 읽기. a[2] = 첫 번호, a[3] = 개수, a[4] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_pal] h32_pl_Get()
 *  등록된 표 : gs_pal
 *  호출하는 함수 : gfx(), self_of(), memcpy()
 */
H(pl_Get)     { PL; if (a[2] > 255 || a[2] + a[3] > 256 || !a[4]) return E_INVALID_; memcpy(P32(a[4]), p->raw[a[2]], (int)a[3] * 4); return DD_OK; }
/**
 *  팔레트의 색 바꾸기. a[2] = 첫 번호, a[3] = 개수, a[4] = 색. 보이는 팔레트이면 화면을 다시 그린다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_pal] h32_pl_Set()
 *  등록된 표 : gs_pal
 *  호출하는 함수 : gfx(), self_of(), Lock(), pal_set(), pal_for(), Unlock()
 */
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
/**
 *  clipper의 다른 인터페이스 얻기. 자기 자신을 준다. a[2] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_clip] h32_cl_QI()
 *  등록된 표 : gs_clip
 *  호출하는 함수 : self_of()
 */
H(cl_QI)      { CL; __sync_add_and_fetch(&c->o.refs, 1); *(DWORD*)P32(a[2]) = a[0]; return DD_OK; }
/**
 *  쓰는 횟수 늘리기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 늘린 뒤의 횟수
 *  콜스택 : 32비트 앱 → [gs_clip] h32_cl_AddRef()
 *  등록된 표 : gs_clip
 *  호출하는 함수 : self_of()
 */
H(cl_AddRef)  { CL; return (DWORD)__sync_add_and_fetch(&c->o.refs, 1); }
/**
 *  쓰는 횟수 줄이기. 0이 되면 없앤다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 줄인 뒤의 횟수
 *  콜스택 : 32비트 앱 → [gs_clip] h32_cl_Release()
 *  등록된 표 : gs_clip
 *  호출하는 함수 : self_of(), clip_release(), gfx()
 */
H(cl_Release) { CL; int r = c->o.refs - 1; clip_release(gfx(), c); return (DWORD)(r < 0 ? 0 : r); }
/**
 *  clipper에 붙은 창 얻기. a[1] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_clip] h32_cl_GetHwnd()
 *  등록된 표 : gs_clip
 *  호출하는 함수 : self_of()
 */
H(cl_GetHwnd) { CL; *(DWORD*)P32(a[1]) = c->hwnd; return DD_OK; }
/**
 *  clipper에 창 붙이기. a[2] = 창
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_clip] h32_cl_SetHwnd()
 *  등록된 표 : gs_clip
 *  호출하는 함수 : self_of()
 */
H(cl_SetHwnd) { CL; c->hwnd = a[2]; return DD_OK; }
/**
 *  창의 보이는 범위가 바뀌었는지 묻기. 항상 0. a[1] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_clip] h32_cl_Changed()
 *  등록된 표 : gs_clip
 */
H(cl_Changed) { *(DWORD*)P32(a[1]) = 0; return DD_OK; }

// ============================================================================
// DirectSound
// ============================================================================
/**
 *  데시벨을 곱할 수로 바꾸기
 *
 *  입력   : hundredths (int) - 1/100 데시벨 단위의 크기(0 이하)
 *  반환   : int - 65536이면 1배, 0이면 소리 없음
 *  콜스택 : 32비트 앱 → [gs_ds] h32_ds_Duplicate() → set_gain() → gain_of()
 *  호출하는 곳 : set_gain()
 */
static int gain_of(int hundredths)                          // 0 = 65536, each -602 halves it
{
    int v = -hundredths;
    if (v <= 0) return 65536;
    if (v >= 9600) return 0;
    // [비트] 602(6.02dB)마다 크기가 절반이 된다. 나머지는 직선으로 어림하고, 몫만큼 오른쪽으로 민다
    return (65536 - 32768 * (v % 602) / 602) >> (v / 602);
}
/**
 *  소리 크기와 좌우 균형으로 왼쪽과 오른쪽에 곱할 수 정하기
 *
 *  입력   : b (SNDBUF*) - 소리 버퍼
 *  출력   : b (SNDBUF*) - 소리 버퍼
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_ds] h32_ds_Duplicate() → set_gain()
 *  호출하는 곳 : h32_ds_Duplicate(), h32_sb_SetVol(), h32_sb_SetPan()
 *  호출하는 함수 : gain_of()
 */
static void set_gain(SNDBUF* b)
{
    int l = b->vol + (b->pan > 0 ? -b->pan : 0), r = b->vol + (b->pan < 0 ? b->pan : 0);
    b->gainL = gain_of(l); b->gainR = gain_of(r);
}
/**
 *  소리 버퍼의 메모리 만들기. 소리 없음(8비트는 0x80, 16비트는 0)으로 채운다
 *
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *           b (SNDBUF*) - 소리 버퍼
 *           size (DWORD) - 바이트 수
 *  출력   : b (SNDBUF*) - 소리 버퍼
 *  반환   : DWORD - 0(DD_OK)이나 0x8007000E(메모리 없음)
 *  콜스택 : 32비트 앱 → [gs_ds] h32_ds_CreateBuffer() → snd_data_new()
 *  호출하는 곳 : h32_ds_CreateBuffer()
 *  호출하는 함수 : wow_heap_alloc(), wow_heap_free(), memset()
 */
static DWORD snd_data_new(WOW64_GFX* g, SNDBUF* b, DWORD size)
{
    b->data = (SNDDATA*)wow_heap_alloc(g->st, sizeof(SNDDATA), TRUE);
    if (!b->data) return E_OUTOFMEMORY_;
    b->data->bytes = (BYTE*)wow_heap_alloc(g->st, (QWORD)size + 16, TRUE);
    if (!b->data->bytes) { wow_heap_free(g->st, b->data); b->data = NULL; return E_OUTOFMEMORY_; }
    if (b->bits == 8) memset(b->data->bytes, 0x80, (int)size);
    b->data->size = size;
    b->data->refs = 1;
    return DD_OK;
}
/**
 *  DirectSound 개체 만들기. a[1] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → DirectSoundCreate → WoW64_DispatchAPI() → h32_DirectSoundCreate() (그 뒤로는 개체의 함수 표 gs_ds로 직접 부른다)
 *  등록된 표 : gs_vWoW64ComSigs
 *  호출하는 함수 : gfx(), obj_new()
 */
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
/**
 *  사운드 카드 목록 얻기. a[0] = 하나마다 부를 함수, a[1] = 넘길 값. 하나만 알린다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_DirectSoundEnumerateA()
 *  등록된 표 : gs_vWoW64ComSigs
 *  호출하는 함수 : WoW64_Call32
 */
H(DirectSoundEnumerateA)
{
    static const char desc[] = "Primary Sound Driver", name[] = "";
    DWORD c[4] = { 0, A32(desc), A32(name), a[1] };
    WoW64_Call32(a[0], 4, c);
    return DD_OK;
}
/**
 *  소리 녹음 개체 만들기. 지원하지 않는다. a[1] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0x88780078(DSERR_NODRIVER)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_ds_fail()
 *  등록된 표 : gs_vWoW64ComSigs
 */
H(ds_fail)    { if (a[1]) *(DWORD*)P32(a[1]) = 0; return 0x88780078U; }     // DSERR_NODRIVER
#define DS    DSOUND* d = (DSOUND*)self_of(a[0], K_DSOUND); WOW64_GFX* g = gfx(); (void)g; if (!d) return E_INVALID_
/**
 *  DirectSound의 다른 인터페이스 얻기. a[1] = GUID, a[2] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_ds] h32_ds_QI()
 *  등록된 표 : gs_ds
 *  호출하는 함수 : gfx(), self_of(), is_iid()
 */
H(ds_QI)      { DS; if (!is_iid(a[1], 0) && !is_iid(a[1], 0x279AFA83U)) { *(DWORD*)P32(a[2]) = 0; return E_NOINTERFACE_; } __sync_add_and_fetch(&d->o.refs, 1); *(DWORD*)P32(a[2]) = a[0]; return DD_OK; }
/**
 *  쓰는 횟수 늘리기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 늘린 뒤의 횟수
 *  콜스택 : 32비트 앱 → [gs_ds] h32_ds_AddRef()
 *  등록된 표 : gs_ds
 *  호출하는 함수 : gfx(), self_of()
 */
H(ds_AddRef)  { DS; return (DWORD)__sync_add_and_fetch(&d->o.refs, 1); }
/**
 *  쓰는 횟수 줄이기. 0이 되면 없앤다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 줄인 뒤의 횟수
 *  콜스택 : 32비트 앱 → [gs_ds] h32_ds_Release()
 *  등록된 표 : gs_ds
 *  호출하는 함수 : gfx(), self_of(), obj_free()
 */
H(ds_Release) { DS; int r = __sync_sub_and_fetch(&d->o.refs, 1); if (r <= 0) { obj_free(g, &d->o); return 0; } return (DWORD)r; }
/**
 *  소리 형식(WAVEFORMATEX)을 읽어 버퍼에 적기
 *
 *  입력   : b (SNDBUF*) - 소리 버퍼
 *           wfx (const BYTE*) - 소리 형식. PCM, 1~2채널, 8이나 16비트, 100~200000Hz만 된다
 *  출력   : b (SNDBUF*) - 소리 버퍼
 *  반환   : BOOL - 되는 형식이면 TRUE
 *  콜스택 : 32비트 앱 → [gs_ds] h32_ds_CreateBuffer() → set_format()
 *  호출하는 곳 : h32_ds_CreateBuffer(), h32_sb_SetFmt(), h32_waveOutOpen()
 */
static BOOL set_format(SNDBUF* b, const BYTE* wfx)
{
    WORD tag = *(const WORD*)wfx, ch = *(const WORD*)(wfx + 2), bits = *(const WORD*)(wfx + 14);
    DWORD rate = *(const DWORD*)(wfx + 4);
    if (tag != 1 || (ch != 1 && ch != 2) || (bits != 8 && bits != 16) || rate < 100 || rate > 200000) return FALSE;
    b->ch = ch; b->bits = bits; b->rate = b->freq = rate;
    return TRUE;
}
/**
 *  소리 버퍼 개체 만들기(처음 형식은 22050Hz 16비트 스테레오)
 *
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *  반환   : SNDBUF* - 소리 버퍼. 메모리가 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_ds] h32_ds_CreateBuffer() → buf_new()
 *  호출하는 곳 : h32_ds_CreateBuffer(), h32_ds_Duplicate()
 *  호출하는 함수 : obj_new()
 */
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
/**
 *  소리 버퍼를 쓰는 횟수 줄이기. 0이 되면 소리를 멈추고 없앤다
 *
 *  기능   : 소리 자료는 복사한 버퍼(DuplicateSoundBuffer)와 함께 쓰므로 횟수를 따로 센다.
 *  입력   : g (WOW64_GFX*) - 32비트 프로그램 하나의 그림과 소리 상태(WOW64_GFX)
 *           b (SNDBUF*) - 소리 버퍼
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_ds] h32_ds_CreateBuffer() → buf_release()
 *  호출하는 곳 : h32_ds_CreateBuffer(), h32_sb_Release()
 *  호출하는 함수 : Lock(), Unlock(), wow_heap_free(), obj_free()
 */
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
/**
 *  소리 버퍼 만들기. a[1] = 바라는 크기와 형식, a[2] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_ds] h32_ds_CreateBuffer()
 *  등록된 표 : gs_ds
 *  호출하는 함수 : gfx(), self_of(), buf_new(), set_format(), snd_data_new(), buf_release()
 */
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
    // [비트] 비트 0(DSBCAPS_PRIMARYBUFFER) : 주 버퍼. 소리 형식을 정하는 데만 쓰인다
    if (ds[1] & 1) size = 32768;                            // primary buffer: only its format is used
    else if (!ds[4] || !set_format(b, (BYTE*)P32(ds[4]))) r = 0x88780064U;  // DSERR_BADFORMAT
    else if (size < 4 || size > 0x10000000U) r = E_INVALID_;
    if (r == DD_OK) r = snd_data_new(g, b, size);
    if (r != DD_OK) { buf_release(g, b); return r; }
    *(DWORD*)P32(a[2]) = A32(&b->face);
    return DD_OK;
}
/**
 *  사운드 카드의 능력 얻기. a[1] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_ds] h32_ds_GetCaps()
 *  등록된 표 : gs_ds
 *  호출하는 함수 : memset()
 */
H(ds_GetCaps)
{
    DWORD* c = (DWORD*)P32(a[1]);
    memset(c + 1, 0, 92);
    // [비트] 할 수 있는 일을 비트로 알린다 : 8/16비트, 1/2채널, 주 버퍼와 보조 버퍼, 아무 주파수나
    c[1] = 0x0F | 0x0F00 | 0x10; c[2] = 100; c[3] = 200000; c[4] = 1;
    return DD_OK;
}
/**
 *  같은 소리 자료를 쓰는 버퍼를 하나 더 만들기. a[1] = 원본, a[2] = 받을 자리. 같은 소리를 겹쳐 낼 때 쓴다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_ds] h32_ds_Duplicate()
 *  등록된 표 : gs_ds
 *  호출하는 함수 : gfx(), self_of(), buf_new(), set_gain()
 */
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
/**
 *  스피커 구성 얻기. 항상 4(스테레오). a[1] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_ds] h32_ds_Speaker()
 *  등록된 표 : gs_ds
 */
H(ds_Speaker)    { *(DWORD*)P32(a[1]) = 4; return DD_OK; }

#define SB    SNDBUF* b = (SNDBUF*)self_of(a[0], K_DSBUF); WOW64_GFX* g = gfx(); (void)g; if (!b || !b->data) return E_INVALID_
#define BPF   ((DWORD)b->ch * (b->bits / 8))
/**
 *  소리 버퍼의 다른 인터페이스 얻기. a[1] = GUID, a[2] = 받을 자리. IDirectSoundNotify도 준다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_buf] h32_sb_QI()
 *  등록된 표 : gs_buf, gs_note
 *  호출하는 함수 : gfx(), self_of(), is_iid()
 */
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
/**
 *  쓰는 횟수 늘리기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 늘린 뒤의 횟수
 *  콜스택 : 32비트 앱 → [gs_buf] h32_sb_AddRef()
 *  등록된 표 : gs_buf, gs_note
 *  호출하는 함수 : gfx(), self_of()
 */
H(sb_AddRef)  { SB; return (DWORD)__sync_add_and_fetch(&b->o.refs, 1); }
/**
 *  쓰는 횟수 줄이기. 0이 되면 없앤다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 줄인 뒤의 횟수
 *  콜스택 : 32비트 앱 → [gs_buf] h32_sb_Release()
 *  등록된 표 : gs_buf, gs_note
 *  호출하는 함수 : gfx(), self_of(), buf_release()
 */
H(sb_Release) { SB; int r = b->o.refs - 1; buf_release(g, b); return (DWORD)(r < 0 ? 0 : r); }
/**
 *  소리 버퍼의 능력과 크기 얻기. a[1] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_buf] h32_sb_GetCaps()
 *  등록된 표 : gs_buf
 *  호출하는 함수 : gfx(), self_of()
 */
// [비트] 비트 3(DSBCAPS_LOCSOFTWARE) : 소프트웨어로 섞는 버퍼라고 알린다
H(sb_GetCaps) { SB; DWORD* c = (DWORD*)P32(a[1]); c[1] = b->flags | 8; c[2] = b->data->size; c[3] = 0; c[4] = 0; return DD_OK; }
/**
 *  지금 소리가 나는 위치 얻기. a[1] = 나고 있는 위치, a[2] = 써도 되는 위치(바이트)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_buf] h32_sb_GetPos()
 *  등록된 표 : gs_buf
 *  호출하는 곳 : h32_sb_Lock()
 *  호출하는 함수 : gfx(), self_of()
 */
H(sb_GetPos)
{
    SB;
    // [비트] 위 32비트 = 표본 번호. 쓸 위치는 1/64초 뒤로 답한다
    DWORD p = (DWORD)(b->pos >> 32) * BPF, sz = b->data->size, lead = (b->rate / 64) * BPF;
    if (p >= sz) p %= sz;
    if (a[1]) *(DWORD*)P32(a[1]) = p;
    if (a[2]) *(DWORD*)P32(a[2]) = b->playing ? (p + lead) % sz : p;
    return DD_OK;
}
/**
 *  소리 형식 얻기. a[1] = 결과, a[2] = 크기, a[3] = 필요한 크기를 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_buf] h32_sb_GetFormat()
 *  등록된 표 : gs_buf
 *  호출하는 함수 : gfx(), self_of(), memset(), memcpy()
 */
H(sb_GetFormat)
{
    SB;
    BYTE w[18];
    memset(w, 0, sizeof(w));
    *(WORD*)w = 1; *(WORD*)(w + 2) = b->ch; *(DWORD*)(w + 4) = b->rate; *(DWORD*)(w + 8) = b->rate * BPF;
    *(WORD*)(w + 12) = (WORD)BPF; *(WORD*)(w + 14) = b->bits;
    if (a[1]) memcpy(P32(a[1]), w, (int)(a[2] < 18 ? a[2] : 18));
    if (a[3]) *(DWORD*)P32(a[3]) = 18;
    return DD_OK;
}
/**
 *  소리 크기 얻기. a[1] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_buf] h32_sb_GetVol()
 *  등록된 표 : gs_buf
 *  호출하는 함수 : gfx(), self_of()
 */
H(sb_GetVol)  { SB; *(int*)P32(a[1]) = b->vol; return DD_OK; }
/**
 *  좌우 균형 얻기. a[1] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_buf] h32_sb_GetPan()
 *  등록된 표 : gs_buf
 *  호출하는 함수 : gfx(), self_of()
 */
H(sb_GetPan)  { SB; *(int*)P32(a[1]) = b->pan; return DD_OK; }
/**
 *  재생 주파수 얻기. a[1] = 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_buf] h32_sb_GetFreq()
 *  등록된 표 : gs_buf
 *  호출하는 함수 : gfx(), self_of()
 */
H(sb_GetFreq) { SB; *(DWORD*)P32(a[1]) = b->freq; return DD_OK; }
/**
 *  소리가 나는 중인지 묻기. a[1] = 받을 자리(1 재생 중, 5 되풀이 재생 중)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_buf] h32_sb_Status()
 *  등록된 표 : gs_buf
 *  호출하는 함수 : gfx(), self_of()
 */
H(sb_Status)  { SB; *(DWORD*)P32(a[1]) = b->playing ? (b->loop ? 5 : 1) : 0; return DD_OK; }
/**
 *  소리 버퍼에 직접 쓸 주소 얻기. a[1] = 시작 위치, a[2] = 바이트 수, a[3] a[4] = 첫 부분의 주소와 길이, a[5] a[6] = 두 번째 부분, a[7] = 옵션
 *
 *  기능   : 버퍼는 고리처럼 이어져 있으므로, 끝을 넘어가면 두 부분으로 나눠 준다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_buf] h32_sb_Lock()
 *  등록된 표 : gs_buf
 *  호출하는 함수 : gfx(), self_of(), h32_sb_GetPos()
 */
H(sb_Lock)                                                  // (this, offset, bytes, ptr1, len1, ptr2, len2, flags)
{
    SB;
    DWORD off = a[1], n = a[2], sz = b->data->size;
    // [비트] 비트 0(DSBLOCK_FROMWRITECURSOR) : 지금 써도 되는 위치부터
    if (a[7] & 1)
    {
        DWORD wc = 0, q[3] = { a[0], 0, A32(&wc) };
        h32_sb_GetPos(q);
        off = wc;
    }
    // [비트] 비트 1(DSBLOCK_ENTIREBUFFER) : 버퍼 전체
    if (a[7] & 2) n = sz;
    if (off >= sz || n > sz || !n || !a[3] || !a[4]) return E_INVALID_;
    DWORD first = (off + n > sz) ? sz - off : n;
    *(DWORD*)P32(a[3]) = A32(b->data->bytes + off);
    *(DWORD*)P32(a[4]) = first;
    if (a[5]) *(DWORD*)P32(a[5]) = n > first ? A32(b->data->bytes) : 0;
    if (a[6]) *(DWORD*)P32(a[6]) = n - first;
    return DD_OK;
}
/**
 *  소리 내기 시작하기. a[3] = 옵션. 실제로 내는 일은 media_task()가 한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → IDirectSoundBuffer::Play → WoW64_DispatchAPI() → h32_sb_Play() (재생 표시) … media_task() → mix_program() → play_chunk()
 *  등록된 표 : gs_buf
 *  호출하는 함수 : gfx(), self_of(), Lock(), Unlock()
 */
// [비트] 버퍼의 비트 0(주 버퍼)이면 할 일이 없다. a[3]의 비트 0(DSBPLAY_LOOPING)이면 되풀이한다
H(sb_Play)    { SB; if (b->flags & 1) return DD_OK; Lock(&gs_mediaLock); b->loop = (a[3] & 1) ? TRUE : FALSE; b->playing = TRUE; Unlock(&gs_mediaLock); return DD_OK; }
/**
 *  소리 멈추기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_buf] h32_sb_Stop()
 *  등록된 표 : gs_buf
 *  호출하는 함수 : gfx(), self_of(), Lock(), Unlock()
 */
H(sb_Stop)    { SB; Lock(&gs_mediaLock); b->playing = FALSE; Unlock(&gs_mediaLock); return DD_OK; }
/**
 *  소리가 나는 위치 옮기기. a[1] = 바이트 위치
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_buf] h32_sb_SetPos()
 *  등록된 표 : gs_buf
 *  호출하는 함수 : gfx(), self_of(), Lock(), Unlock()
 */
// [비트] 표본 번호를 위 32비트에 놓는다
H(sb_SetPos)  { SB; if (a[1] >= b->data->size) return E_INVALID_; Lock(&gs_mediaLock); b->pos = (QWORD)(a[1] / BPF) << 32; Unlock(&gs_mediaLock); return DD_OK; }
/**
 *  주 버퍼의 소리 형식 바꾸기. a[1] = 형식
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_buf] h32_sb_SetFmt()
 *  등록된 표 : gs_buf
 *  호출하는 함수 : gfx(), self_of(), set_format()
 */
// [비트] 버퍼의 비트 0(주 버퍼)일 때만 형식을 바꿀 수 있다
H(sb_SetFmt)  { SB; if (!(b->flags & 1) || !a[1]) return E_INVALID_; return set_format(b, (BYTE*)P32(a[1])) ? DD_OK : 0x88780064U; }
/**
 *  소리 크기 바꾸기. a[1] = 1/100 데시벨(0 이하)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_buf] h32_sb_SetVol()
 *  등록된 표 : gs_buf
 *  호출하는 함수 : gfx(), self_of(), set_gain()
 */
H(sb_SetVol)  { SB; b->vol = (int)a[1] > 0 ? 0 : (int)a[1]; set_gain(b); return DD_OK; }
/**
 *  좌우 균형 바꾸기. a[1] = 1/100 데시벨(음수이면 왼쪽)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 DD_OK
 *  콜스택 : 32비트 앱 → [gs_buf] h32_sb_SetPan()
 *  등록된 표 : gs_buf
 *  호출하는 함수 : gfx(), self_of(), set_gain()
 */
H(sb_SetPan)  { SB; b->pan = (int)a[1]; set_gain(b); return DD_OK; }
/**
 *  재생 주파수 바꾸기. a[1] = Hz(0이면 원래대로)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_buf] h32_sb_SetFreq()
 *  등록된 표 : gs_buf
 *  호출하는 함수 : gfx(), self_of()
 */
H(sb_SetFreq) { SB; if (a[1] && (a[1] < 100 || a[1] > 200000)) return E_INVALID_; b->freq = a[1] ? a[1] : b->rate; return DD_OK; }
/**
 *  소리가 정해진 위치를 지날 때 켤 이벤트 정하기. a[1] = 개수(16까지), a[2] = 위치와 이벤트의 배열
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0(DD_OK, 성공)이나 오류 번호
 *  콜스택 : 32비트 앱 → [gs_note] h32_sb_Notify()
 *  등록된 표 : gs_note
 *  호출하는 함수 : gfx(), self_of(), Lock(), Unlock()
 */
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
/**
 *  핸들에서 소리 출력 찾기
 *
 *  입력   : h (DWORD) - 핸들(0x9100 + 번호)
 *  반환   : WAVEDEV* - 소리 출력. 잘못된 핸들이면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_waveOutWrite() → wave_of()
 *  호출하는 곳 : h32_wave_thread(), h32_waveOutWrite(), h32_waveOutReset(), h32_waveOutClose(), h32_waveOutPause(), h32_waveOutRestart(), h32_waveOutGetVolume(), h32_waveOutSetVolume(), h32_waveOutGetPosition()
 *  호출하는 함수 : gfx()
 */
static WAVEDEV* wave_of(DWORD h) { DWORD i = h - 0x9100U; return (i < 4 && gfx()->wave[i].used) ? &gfx()->wave[i] : NULL; }
/**
 *  소리를 낼 수 있는 장치 수 얻기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_waveOutGetNumDevs()
 *  등록된 표 : gs_vWoW64ComSigs
 */
H(waveOutGetNumDevs) { (void)a; return 1; }
/**
 *  소리 장치의 이름과 능력 얻기. a[1] = 결과, a[2] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_waveOutGetDevCapsA()
 *  등록된 표 : gs_vWoW64ComSigs
 *  호출하는 함수 : memset(), strcpy(), memcpy()
 */
H(waveOutGetDevCapsA)
{
    BYTE c[52];
    memset(c, 0, sizeof(c));
    c[5] = 1;
    strcpy((char*)c + 8, "JG OS sound");
    *(DWORD*)(c + 40) = 0xFFF; *(WORD*)(c + 44) = 2; *(DWORD*)(c + 48) = 0xC;
    memcpy(P32(a[1]), c, (int)(a[2] < 52 ? a[2] : 52));
    return 0;
}
/**
 *  프로그램에 소리 출력의 상태 알리기(창에 메시지를 보내거나 함수를 부른다)
 *
 *  입력   : w (WAVEDEV*) - 소리 출력 하나
 *           msg (DWORD) - 0x3BB 열림, 0x3BC 닫힘, 0x3BD 자료 하나를 다 씀
 *           hdr (DWORD) - 다 쓴 자료의 32비트 주소
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_waveOutOpen() → wave_tell()
 *  호출하는 곳 : h32_wave_thread(), h32_waveOutOpen(), h32_waveOutClose()
 *  호출하는 함수 : WoW64_Call32
 */
static void wave_tell(WAVEDEV* w, DWORD msg, DWORD hdr)
{
    if (w->cbType == 0x10000) W64("PostMessageA", w->cb, msg, w->handle, hdr);
    else if (w->cbType == 0x30000) { DWORD c[5] = { w->handle, msg, w->inst, hdr, 0 }; WoW64_Call32(w->cb, 5, c); }
}
/**
 *  다 쓴 자료를 프로그램에 알리는 스레드. a[0] = 소리 출력 핸들
 *
 *  기능   : media_task()는 커널 태스크라서 프로그램의 함수를 부를 수 없다. 그래서 프로그램 안에 스레드를 하나 만들어 대신 알린다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_com_init() → (콜백) h32_wave_thread()
 *           또는 부트로더 → START → Main() → … → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_com_init() → (콜백) h32_wave_thread()
 *  호출하는 곳 : wow_com_init()(주소를 넘김)
 *  호출하는 함수 : wave_of(), wave_tell(), Sleep()
 */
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
/**
 *  소리 출력 열기(4개까지). a[0] = 핸들을 받을 자리, a[2] = 형식, a[3] = 알릴 곳, a[4] = 함께 넘길 값, a[5] = 옵션
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0 성공, 32 지원하지 않는 형식, 4 자리 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_waveOutOpen()
 *  등록된 표 : gs_vWoW64ComSigs
 *  호출하는 함수 : gfx(), set_format(), memset(), wave_tell()
 */
H(waveOutOpen)                                              // (handle, device, format, callback, instance, flags)
{
    WOW64_GFX* g = gfx();
    SNDBUF f;
    int i;
    if (!a[2] || !set_format(&f, (BYTE*)P32(a[2]))) return 32;              // WAVERR_BADFORMAT
    // [비트] 비트 0(WAVE_FORMAT_QUERY) : 되는지만 묻는 것이다
    if (a[5] & 1) return 0;
    for (i = 0; i < 4 && g->wave[i].used; i++) ;
    if (i == 4 || !a[0]) return 4;
    WAVEDEV* w = &g->wave[i];
    memset(w, 0, sizeof(*w));
    w->handle = 0x9100U + (DWORD)i;
    w->rate = f.rate; w->ch = f.ch; w->bits = f.bits;
    // [비트] 비트 16~18 = 끝난 것을 알릴 방법(0x10000 창, 0x20000 스레드, 0x30000 함수, 0x50000 이벤트)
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
/**
 *  소리 자료를 보낼 준비하기. a[1] = 자료
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_waveOutPrepareHeader()
 *  등록된 표 : gs_vWoW64ComSigs
 */
// [비트] 비트 1(WHDR_PREPARED) : 준비가 끝난 자료
H(waveOutPrepareHeader)   { DWORD* h = (DWORD*)P32(a[1]); h[4] |= 2; return 0; }
/**
 *  소리 자료의 준비 풀기. a[1] = 자료
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0 성공, 33 아직 재생 중
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_waveOutUnprepareHeader()
 *  등록된 표 : gs_vWoW64ComSigs
 */
// [비트] 비트 4(WHDR_INQUEUE)가 켜져 있으면 아직 재생 중이다. 아니면 비트 1(WHDR_PREPARED)을 끈다
H(waveOutUnprepareHeader) { DWORD* h = (DWORD*)P32(a[1]); if (h[4] & 0x10) return 33; h[4] &= ~2U; return 0; }
/**
 *  소리 자료를 재생할 줄(64개까지)에 넣기. a[1] = 자료
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0 성공, 5 잘못된 핸들, 34 준비하지 않은 자료, 7 줄이 가득 참
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_waveOutWrite()
 *  등록된 표 : gs_vWoW64ComSigs
 *  호출하는 함수 : wave_of(), Lock(), Unlock()
 */
H(waveOutWrite)
{
    WAVEDEV* w = wave_of(a[0]);
    DWORD* h = (DWORD*)P32(a[1]);
    if (!w) return 5;
    // [비트] 비트 1(WHDR_PREPARED)이 꺼져 있으면 준비하지 않은 자료다
    if (!h || !(h[4] & 2)) return 34;
    Lock(&gs_mediaLock);
    int next = (w->tail + 1) % WAVE_QUEUE;
    BOOL full = (next == w->head) ? TRUE : FALSE;
    // [비트] 비트 0(다 썼음)을 끄고 비트 4(줄에 들어 있음)를 켠다
    if (!full) { h[4] = (h[4] & ~1U) | 0x10; w->q[w->tail] = a[1]; w->tail = next; }
    Unlock(&gs_mediaLock);
    return full ? 7 : 0;
}
/**
 *  소리를 바로 멈추고 줄에 있는 자료를 모두 "다 썼음"으로 돌려주기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0 성공, 5 잘못된 핸들
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_waveOutReset()
 *  등록된 표 : gs_vWoW64ComSigs
 *  호출하는 함수 : wave_of(), Lock(), Unlock()
 */
H(waveOutReset)
{
    WAVEDEV* w = wave_of(a[0]);
    if (!w) return 5;
    Lock(&gs_mediaLock);
    while (w->head != w->tail)
    {
        DWORD* h = (DWORD*)P32(w->q[w->head]);
        // [비트] 비트 4(줄에 들어 있음)를 끄고 비트 0(다 썼음)을 켠다
        h[4] = (h[4] & ~0x10U) | 1;
        w->head = (w->head + 1) % WAVE_QUEUE;
    }
    w->pos = w->played = 0;
    w->paused = FALSE;
    Unlock(&gs_mediaLock);
    return 0;
}
/**
 *  소리 출력 닫기. 알리는 스레드가 끝날 때까지(0.5초) 기다린다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0 성공, 5 잘못된 핸들, 33 아직 재생 중
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_waveOutClose()
 *  등록된 표 : gs_vWoW64ComSigs
 *  호출하는 함수 : wave_of(), GetTickCount(), Sleep(), wave_tell(), Lock(), Unlock()
 */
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
/**
 *  소리 잠시 멈추기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0 성공, 5 잘못된 핸들
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_waveOutPause()
 *  등록된 표 : gs_vWoW64ComSigs
 *  호출하는 함수 : wave_of()
 */
H(waveOutPause)     { WAVEDEV* w = wave_of(a[0]); if (!w) return 5; w->paused = TRUE; return 0; }
/**
 *  멈춘 소리 다시 내기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0 성공, 5 잘못된 핸들
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_waveOutRestart()
 *  등록된 표 : gs_vWoW64ComSigs
 *  호출하는 함수 : wave_of()
 */
H(waveOutRestart)   { WAVEDEV* w = wave_of(a[0]); if (!w) return 5; w->paused = FALSE; return 0; }
/**
 *  소리 크기 얻기. a[1] = 받을 자리(아래 16비트 왼쪽, 위 16비트 오른쪽)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_waveOutGetVolume()
 *  등록된 표 : gs_vWoW64ComSigs
 *  호출하는 함수 : wave_of()
 */
H(waveOutGetVolume) { WAVEDEV* w = wave_of(a[0]); *(DWORD*)P32(a[1]) = w ? w->volume : 0xFFFFFFFFU; return 0; }
/**
 *  소리 크기 바꾸기. a[1] = 새 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_waveOutSetVolume()
 *  등록된 표 : gs_vWoW64ComSigs
 *  호출하는 함수 : wave_of()
 */
H(waveOutSetVolume)
{
    WAVEDEV* w = wave_of(a[0]);
    if (!w) return 0;
    w->volume = a[1];
    // [비트] 아래 16비트 = 왼쪽, 위 16비트 = 오른쪽 소리 크기
    w->gainL = (int)(a[1] & 0xFFFF); w->gainR = (int)(a[1] >> 16);
    return 0;
}
/**
 *  지금까지 낸 소리의 양 얻기. a[1] = 결과(1 밀리초, 2 표본, 4 바이트 단위)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0 성공, 5 잘못된 핸들
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_waveOutGetPosition()
 *  등록된 표 : gs_vWoW64ComSigs
 *  호출하는 함수 : wave_of()
 */
H(waveOutGetPosition)
{
    WAVEDEV* w = wave_of(a[0]);
    DWORD* t = (DWORD*)P32(a[1]);
    if (!w) return 5;
    // [비트] 위치의 위 32비트(표본 번호)에 표본 하나의 바이트 수를 곱한다
    DWORD bpf = w->ch * (w->bits / 8), bytes = (DWORD)w->played + (DWORD)(w->pos >> 32) * bpf;
    if (t[0] == 1) t[1] = (DWORD)((QWORD)bytes / bpf * 1000 / w->rate);
    else if (t[0] == 2) t[1] = bytes / bpf;
    else { t[0] = 4; t[1] = bytes; }
    return 0;
}

// ============================================================================
// Multimedia timers: one thread of the program for each
// ============================================================================
/**
 *  멀티미디어 타이머 하나를 맡은 스레드. a[0] = 타이머 자리
 *
 *  기능   : 정한 시각마다 함수를 부르거나 이벤트를 켠다. 200밀리초 넘게 밀리면 밀린 것을 건너뛴다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_com_init() → (콜백) h32_timer_thread()
 *           또는 부트로더 → START → Main() → … → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_com_init() → (콜백) h32_timer_thread()
 *  호출하는 곳 : wow_com_init()(주소를 넘김)
 *  호출하는 함수 : gfx(), GetTickCount(), Sleep(), set_event(), wow_proc(), WoW64_Call32
 */
H(timer_thread)
{
    // [비트] 타이머 번호의 아래 4비트가 자리(0~15)다
    MMTIMER* t = &gfx()->timer[a[0] & 15];
    DWORD id = t->id;
    QWORD next = GetTickCount() + t->delay;
    while (t->used && t->id == id)
    {
        QWORD now = GetTickCount();
        if (now < next) { Sleep(next - now > 10 ? 10 : next - now); continue; }
        next += t->delay;
        if (next + 200 < now) next = now + t->delay;
        // [비트] 비트 4(TIME_CALLBACK_EVENT_SET) 이벤트 켜기, 비트 5(TIME_CALLBACK_EVENT_PULSE) 잠깐 켰다 끄기, 아니면 함수 부르기
        if (t->flags & 0x10) set_event(wow_proc(), t->cb);
        else if (t->flags & 0x20) W64("PulseEvent", t->cb);
        else { DWORD c[5] = { id, 0, t->user, 0, 0 }; WoW64_Call32(t->cb, 5, c); }
        // [비트] 비트 0(TIME_PERIODIC)이 없으면 한 번만 부르고 끝난다
        if (!(t->flags & 1)) { if (t->id == id) t->used = FALSE; break; }
    }
    return 0;
}
/**
 *  정해진 시간마다 함수를 부르게 하기(16개까지). a[0] = 간격(밀리초), a[2] = 함수나 이벤트, a[3] = 넘길 값, a[4] = 옵션
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 타이머 번호. 실패하면 0
 *  콜스택 : 32비트 앱 → timeSetEvent → h32_timeSetEvent() → CreateThread → (새 스레드) h32_timer_thread() → WoW64_Call32() → 앱의 함수
 *  등록된 표 : gs_vWoW64ComSigs
 *  호출하는 함수 : gfx()
 */
H(timeSetEvent)                                             // (delay, resolution, callback, user, flags)
{
    WOW64_GFX* g = gfx();
    int i;
    for (i = 0; i < 16; i++)
    {
        MMTIMER* t = &g->timer[i];
        if (t->used || !__sync_bool_compare_and_swap(&t->used, 0, 1)) continue;
        t->delay = a[0] ? a[0] : 1; t->cb = a[2]; t->user = a[3]; t->flags = a[4];
        // [비트] 번호 = 순서 × 16 + 자리. 같은 자리를 다시 써도 번호가 겹치지 않는다
        t->id = ((DWORD)__sync_add_and_fetch(&g->nextTimer, 1) << 4) | (DWORD)i;
        DWORD id = t->id, th = (DWORD)W64("CreateThread", 0, 0, g->timerThunk, i, 0, 0);
        if (!th) { t->used = FALSE; return 0; }
        W64("CloseHandle", th);
        return id;
    }
    return 0;
}
/**
 *  타이머 없애기. a[0] = 타이머 번호
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0 성공, 97 없는 타이머
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_timeKillEvent()
 *  등록된 표 : gs_vWoW64ComSigs
 *  호출하는 함수 : gfx()
 */
H(timeKillEvent)
{
    // [비트] 타이머 번호의 아래 4비트가 자리(0~15)다
    MMTIMER* t = &gfx()->timer[a[0] & 15];
    if (!t->used || t->id != a[0]) return 97;
    t->used = FALSE;
    return 0;
}
/**
 *  켜진 뒤 지난 시간 얻기. a[0] = 결과(MMTIME, 밀리초)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_timeGetSystemTime()
 *  등록된 표 : gs_vWoW64ComSigs
 *  호출하는 함수 : GetTickCount()
 */
H(timeGetSystemTime) { DWORD* t = (DWORD*)P32(a[0]); t[0] = 1; t[1] = (DWORD)GetTickCount(); return 0; }
/**
 *  늘 0을 돌려주는 처리기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_ret0()
 *  등록된 표 : gs_vWoW64ComSigs
 */
H(ret0)              { (void)a; return 0; }
/**
 *  늘 1을 돌려주는 처리기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_ret1()
 *  등록된 표 : gs_vWoW64ComSigs
 */
H(ret1)              { (void)a; return 1; }
/**
 *  미디어 장치(CD, MIDI) 명령. 장치가 없다고 답한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 266
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_mcierr()
 *  등록된 표 : gs_vWoW64ComSigs
 */
H(mcierr)            { (void)a; return 266; }
/**
 *  조이스틱 읽기. 연결되지 않았다고 답한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자(메서드이면 이 개체)다
 *  반환   : QWORD - 167
 *  콜스택 : 32비트 앱 → [gs_vWoW64ComSigs] h32_joyerr()
 *  등록된 표 : gs_vWoW64ComSigs
 */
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

/**
 *  메서드 목록으로 32비트 함수 표(vtable) 만들기. 칸마다 짧은 코드(thunk)를 하나씩 만든다
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           m (const METHOD*) - 메서드 목록
 *           modeArgs (int) - SetDisplayMode의 인자 수(IDirectDraw는 4, IDirectDraw2는 6)
 *  반환   : DWORD - 표의 32비트 주소. 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_com_init() → make_table()
 *           또는 부트로더 → START → Main() → … → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_com_init() → make_table()
 *  호출하는 곳 : wow_com_init()
 *  호출하는 함수 : wow_heap_alloc(), h32_dd_SetMode()(주소를 넘김), wow_alloc_thunk()
 */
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

/**
 *  32비트 프로그램 안에서 돌 스레드 함수의 주소 만들기
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           fn (WOW64_CUSTOM_HANDLER) - 스레드에서 실행할 처리기
 *  반환   : DWORD - 32비트 주소
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_com_init() → wow_thread_thunk()
 *           또는 부트로더 → START → Main() → … → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_com_init() → wow_thread_thunk()
 *  호출하는 곳 : wow_com_init()
 *  호출하는 함수 : wow_alloc_thunk()
 */
DWORD wow_thread_thunk(WOW64_STATE* st, WOW64_CUSTOM_HANDLER fn) { return wow_alloc_thunk(st, NULL, NULL, fn, 1, 0); }

/**
 *  프로그램의 그림과 소리 상태를 만들고 도우미 태스크에 등록하기
 *
 *  기능   : 함수 표 8개(DirectDraw 1·2, 표면, 팔레트, clipper, DirectSound, 소리 버퍼, 알림)와 스레드 함수 두 개의 주소를 만든다.
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_com_init()
 *  호출하는 곳 : WoW64_LoadPE32()
 *  호출하는 함수 : wow_heap_alloc(), media_start(), make_table(), wow_thread_thunk(), h32_timer_thread()(주소를 넘김), h32_wave_thread()(주소를 넘김), Lock(), Unlock()
 */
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

/**
 *  도우미 태스크가 이 프로그램의 그림과 소리를 더 쓰지 않게 하기
 *
 *  기능   : 프로그램의 메모리를 돌려주기 전에 불러야 한다. 숨긴 마우스 모양도 되살린다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Win32_CleanupProcess() → win32_free_process() → WoW64_StopMedia()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_RedirectToCrashExit() → (콜백) Win32_CrashExitThunk() → Win32_CleanupProcess() → win32_free_process() → WoW64_StopMedia()
 *  호출하는 곳 : wow_com_cleanup(), win32_free_process()
 *  호출하는 함수 : Lock(), Unlock(), SetCursorHiddenArea()
 */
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

/**
 *  프로그램이 끝날 때 그림과 소리 끝내기. 메모리는 힙과 함께 나중에 돌아간다
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Win32_CleanupProcess() → win32_free_process() → WoW64_CleanupProcess() → wow_com_cleanup()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_RedirectToCrashExit() → (콜백) Win32_CrashExitThunk() → Win32_CleanupProcess() → win32_free_process() → WoW64_CleanupProcess() → wow_com_cleanup()
 *  호출하는 곳 : WoW64_CleanupProcess()
 *  호출하는 함수 : WoW64_StopMedia()
 */
void wow_com_cleanup(WOW64_STATE* st) { if (st->proc) WoW64_StopMedia(st->proc); st->gfx = NULL; }
/**
 *  창이 가려졌다가 드러났을 때 그림을 다시 내보내게 하기
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_EndPaint() → wow_com_expose()
 *  호출하는 곳 : h32_EndPaint()
 */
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
