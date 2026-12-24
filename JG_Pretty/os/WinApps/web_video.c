/*
 * web_video.c - In-Browser Real-Time Video Engine (H.264 Main/High/Baseline + AAC-LC)
 *
 * Uses:
 *   - edge264 (BSD-3-Clause, SSE2 SIMD) for H.264 Baseline/Main/High + CABAC + B-frames
 *   - helix AAC-LC decoder + winmm.dll waveOut for stereo audio
 *   - minimp4.h for classic MP4 files + native DASH fMP4 (moov/sidx/moof/mdat) for YouTube
 *   - Storyboard Cinema fallback + built-in HTML5 <video> demo
 */

#include "web_video.h"

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define MINIMP4_IMPLEMENTATION
#include "VideoCodecs/minimp4.h"
#include "VideoCodecs/edge264/edge264.h"
#include "VideoCodecs/helix/aacdec.h"

/* Runtime support symbols needed by edge264, helix, and x86_64 SSE floating point */
int _fltused = 0;

void* helix_malloc(int size)
{
    return (size >= 0) ? malloc((size_t)size) : NULL;
}

void helix_free(void* ptr)
{
    free(ptr);
}

void* memchr(const void* ptr, int value, size_t size)
{
    const unsigned char* bytes = (const unsigned char*)ptr;
    for (size_t i = 0; i < size; i++)
        if (bytes[i] == (unsigned char)value) return (void*)(bytes + i);
    return NULL;
}

char* strdup(const char* str)
{
    if (!str) return NULL;
    size_t n = strlen(str) + 1;
    char* out = (char*)malloc(n);
    return out ? (char*)memcpy(out, str, n) : NULL;
}

/* Win32 winmm.dll imports for AAC PCM playback */
#ifdef WV_NATIVE_TEST
typedef void* WV_HANDLE;
typedef struct {
    uint16_t tag, channels;
    uint32_t rate, avgBytes;
    uint16_t align, bits, extra;
} WV_WAVEFORMATEX;
typedef struct {
    char* data; uint32_t length, recorded; uintptr_t user;
    uint32_t flags, loops; void* next; uintptr_t reserved;
} WV_WAVEHDR;
static unsigned waveOutOpen(WV_HANDLE* o, unsigned d, const WV_WAVEFORMATEX* f, uintptr_t c, uintptr_t i, unsigned fl) { (void)d;(void)f;(void)c;(void)i;(void)fl; if(o)*o=(WV_HANDLE)1; return 0; }
static unsigned waveOutPrepareHeader(WV_HANDLE o, WV_WAVEHDR* h, unsigned s) { (void)o;(void)h;(void)s; return 0; }
static unsigned waveOutWrite(WV_HANDLE o, WV_WAVEHDR* h, unsigned s) { (void)o;(void)h;(void)s; return 0; }
static unsigned waveOutUnprepareHeader(WV_HANDLE o, WV_WAVEHDR* h, unsigned s) { (void)o;(void)h;(void)s; return 0; }
static unsigned waveOutReset(WV_HANDLE o) { (void)o; return 0; }
static unsigned waveOutClose(WV_HANDLE o) { (void)o; return 0; }
static void wv_sleep_ms(unsigned ms) { (void)ms; }
static uint32_t wv_now_ms(void) { return 0; }
#include <stdio.h>
#else
#define WV_DLLIMP __declspec(dllimport)
WV_DLLIMP uint32_t GetTickCount(void);
static uint32_t wv_now_ms(void) { return GetTickCount(); }
typedef void* WV_HANDLE;

typedef struct {
    uint16_t tag, channels;
    uint32_t rate, avgBytes;
    uint16_t align, bits, extra;
} WV_WAVEFORMATEX;

typedef struct {
    char*    data;
    uint32_t length, recorded;
    uintptr_t user;
    uint32_t flags, loops;
    void*    next;
    uintptr_t reserved;
} WV_WAVEHDR;

WV_DLLIMP unsigned waveOutOpen(WV_HANDLE* out, unsigned device, const WV_WAVEFORMATEX* fmt,
                               uintptr_t cb, uintptr_t inst, unsigned flags);
WV_DLLIMP unsigned waveOutPrepareHeader(WV_HANDLE out, WV_WAVEHDR* hdr, unsigned size);
WV_DLLIMP unsigned waveOutWrite(WV_HANDLE out, WV_WAVEHDR* hdr, unsigned size);
WV_DLLIMP unsigned waveOutUnprepareHeader(WV_HANDLE out, WV_WAVEHDR* hdr, unsigned size);
WV_DLLIMP unsigned waveOutReset(WV_HANDLE out);
WV_DLLIMP unsigned waveOutClose(WV_HANDLE out);
WV_DLLIMP WV_HANDLE CreateThread(void* sec, size_t stackSz, uint32_t (*fn)(void*), void* param, uint32_t flags, uint32_t* tid);
WV_DLLIMP int      CloseHandle(WV_HANDLE h);
WV_DLLIMP void     Sleep(uint32_t ms);
typedef struct {
    uint16_t arch, rsv;
    uint32_t pageSize;
    void* minApp, *maxApp;
    uintptr_t activeMask;
    uint32_t numProcessors, procType, allocGran;
    uint16_t procLevel, procRev;
} WV_SYSTEM_INFO;
WV_DLLIMP void     GetSystemInfo(WV_SYSTEM_INFO* si);
WV_DLLIMP int      snprintf(char* buf, size_t cap, const char* fmt, ...);
static void wv_sleep_ms(unsigned ms) { Sleep(ms); }
#endif

#define WV_MAX_MP4_BYTES    (64U * 1024U * 1024U)
#define WV_MAX_PACKET       (8U * 1024U * 1024U)
#define WV_MAX_SAMPLES      180000U
#define WV_YT_MAX_URL       2048
#define WV_YT_MAX_SEGS      4096
#define WV_YT_MAX_SPS_PPS   16
#define WV_YT_SEGS_PER_GET  1   /* Fetch 1 DASH segment (~5s) per request for fast, reliable completion */

typedef struct {
    unsigned char* bgra;
    int            w;
    int            h;
} SB_SHEET;

typedef struct {
    uint64_t     offset;
    unsigned int size;
    unsigned int startMs;
    unsigned int durMs;
} FMP4_SEG;

typedef struct {
    unsigned int offset;
    unsigned int size;
    unsigned int timeMs;
} FMP4_SAMPLE;

/* Downloaded part of a stream, ready to be played */
typedef struct {
    unsigned char* buf;
    unsigned int   len;
    FMP4_SAMPLE*   samples;
    unsigned int   count, cap;
    int            nextSeg;     /* first segment behind it */
} YT_PART;

#define WV_YT_RING        16
#define WV_YT_AHEAD_MS    45000U                /* read ahead */
#define WV_YT_AHEAD_BYTES (32U * 1024U * 1024U)
typedef struct {
    YT_PART       part[WV_YT_RING];
    volatile unsigned int head, tail;           /* written by the worker, by the player */
    volatile int  nextSeg;                      /* next to download, -1: behind the one that is played */
} YT_RING;

typedef struct {
    unsigned char data[256];
    unsigned int  len;
} NAL_PARAM;

struct WEB_VIDEO {
    int            mode;
    int            playing;
    int            muted;
    int            speed;      /* 1, 2, or 4 */
    int            e264Threads;

    char           title[96];
    char           status[160];
    char           codecInfo[96];

    unsigned char* frameBgra;
    int            frameW;
    int            frameH;
    unsigned int   frameCap;

    unsigned int   posMs;
    unsigned int   durationMs;
    unsigned int   playOriginTick;
    unsigned int   playOriginMs;
    unsigned int   lastTickMs;

    /* Live FPS / decode performance telemetry */
    unsigned int   perfWinStartMs;
    unsigned int   perfFrameCnt;
    unsigned int   perfFps;
    unsigned int   perfDecMs;
    unsigned int   perfYuvMs;

    /* Shared H.264 (edge264) & AAC (helix) decoders */
    Edge264Decoder* e264;
    HAACDecoder     aac;
    WV_HANDLE       waveOut;
    WV_WAVEFORMATEX waveFmt;
    int16_t         pcm[2048];

    /* Classic MP4 state */
    unsigned char* mp4Data;
    unsigned int   mp4Size;
    MP4D_demux_t   demux;
    int            demuxOpen;
    int            videoTrack;
    int            audioTrack;
    unsigned int   vIndex;
    unsigned int   aIndex;
    unsigned char* packet;
    unsigned int   packetCap;

    /* YouTube DASH fMP4 Streaming state */
    char              ytVideoUrl[WV_YT_MAX_URL];
    char              ytAudioUrl[WV_YT_MAX_URL];
    WV_FETCH_RANGE_FN ytFetchFn;
    WV_REFRESH_FN     ytRefreshFn;
    WV_STATUS_FN      ytStatusFn;
    void*             ytCbCtx;
    int               ytWidth;
    int               ytHeight;
    int               ytFps;
    int               ytHasAudio;
    int               ytJustBuffered;
    int               ytBuffering;
    int               ytDecodeErrs;
    int               ytRefreshTried;

    /* Video fMP4 track metadata + sidx + current buffered window */
    unsigned int   ytVTimescale;
    unsigned int   ytVDefDur;
    unsigned int   ytVDefSize;
    unsigned int   ytVNalLenSize;
    NAL_PARAM      ytVParams[WV_YT_MAX_SPS_PPS];
    int            ytVParamCount;
    FMP4_SEG       ytVSegs[WV_YT_MAX_SEGS];
    int            ytVSegCount;
    int            ytVNextSegIdx;
    unsigned char* ytVBuf;
    unsigned int   ytVBufLen;
    FMP4_SAMPLE*   ytVSamples;
    unsigned int   ytVSampleCount;
    unsigned int   ytVSampleCap;
    unsigned int   ytVSampleIdx;

    /* Audio fMP4 track metadata + sidx + current buffered window */
    unsigned int   ytATimescale;
    unsigned int   ytADefDur;
    unsigned int   ytADefSize;
    unsigned char  ytAAacDsi[16];
    unsigned int   ytAAacDsiLen;
    FMP4_SEG       ytASegs[WV_YT_MAX_SEGS];
    int            ytASegCount;
    int            ytANextSegIdx;
    unsigned char* ytABuf;
    unsigned int   ytABufLen;
    FMP4_SAMPLE*   ytASamples;
    unsigned int   ytASampleCount;
    unsigned int   ytASampleCap;
    unsigned int   ytASampleIdx;

    /* Background double-buffered DASH prefetch worker (eliminates playback stalls) */
    volatile int   pfRunning;
    volatile int   pfCancel;
    volatile int   pfAFailed;
    YT_RING        vRing;
    YT_RING        aRing;
    volatile unsigned int netKbps;  /* measured while downloading */
    unsigned int   pfCooldownUntilMs;
    volatile int   pfLastFailed;
    volatile int   pfFailCount;
    volatile int   pfRefreshDone;
    volatile int   pfPermanentErr;
    volatile int   pfHasStatus;
    char           pfStatusMsg[160];

    /* YouTube Storyboard Cinema fallback state */
    SB_SHEET       sheets[WV_MAX_SB_SHEETS];
    int            sheetCount;
    int            sbTileW;
    int            sbTileH;
    int            sbCols;
    int            sbRows;
    int            sbTotalFrames;
    int            sbCurFrame;
    int            sbBlendStep;
    unsigned int   sbLastStepMs;
    unsigned char* sbTmpTile;
    unsigned char* sbNextTile;
    unsigned int   sbTmpCap;

    /* Demo procedural video state */
    unsigned int   demoFrame;
};

static void wv_scopy(char* dst, const char* src, int cap)
{
    if (!dst || cap <= 0) return;
    if (!src) { dst[0] = '\0'; return; }
    int i = 0;
    while (i < cap - 1 && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static void wv_notify(WEB_VIDEO* v, const char* msg)
{
    if (!v || !msg) return;
    wv_scopy(v->status, msg, sizeof(v->status));
    if (v->ytStatusFn) v->ytStatusFn(v->ytCbCtx, msg);
}

static int ensure_frame_buf(WEB_VIDEO* v, int w, int h)
{
    if (w <= 0 || h <= 0 || w > 4096 || h > 2304) return 0;
    unsigned int need = (unsigned int)w * (unsigned int)h * 4U;
    if (need > v->frameCap)
    {
        unsigned char* nb = (unsigned char*)realloc(v->frameBgra, need);
        if (!nb) return 0;
        v->frameBgra = nb;
        v->frameCap = need;
    }
    v->frameW = w;
    v->frameH = h;
    return 1;
}

/* ============================================================================
 * Fast Integer YUV420p (Edge264Frame) -> 32-bit BGRA Converter
 * ============================================================================ */
static unsigned char g_clampLut[1024];
static int g_clampInit = 0;

static void init_clamp_lut(void)
{
    if (g_clampInit) return;
    for (int i = 0; i < 1024; i++)
    {
        int val = i - 384;
        if (val < 0) val = 0;
        else if (val > 255) val = 255;
        g_clampLut[i] = (unsigned char)val;
    }
    g_clampInit = 1;
}

typedef int v4i32 __attribute__((vector_size(16)));
typedef int v4i32_u __attribute__((vector_size(16), aligned(1)));

static inline v4i32 clamp255_v4(v4i32 x)
{
    const v4i32 lo = { 0, 0, 0, 0 };
    const v4i32 hi = { 255, 255, 255, 255 };
    x = x & (x > lo);
    v4i32 m1 = (x < hi);
    return (x & m1) | (hi & ~m1);
}

/* High-precision integer YUV420p -> 32-bit BGRA with SSE2 4-pixel SIMD interior path.
 * Compile-time matrix constants let Clang -O2 constant-fold all coefficients (BT.709 for HD, BT.601 for SD). */
static inline void yuv420_to_bgra_kernel(
    const uint8_t* yPlane, const uint8_t* uPlane, const uint8_t* vPlane,
    int sY, int sC, int w, int h, int wC, int hC,
    uint8_t* frameBgra, const unsigned char* cl,
    int crR, int cbG, int crG, int cbB)
{
    const v4i32 v16    = { 16, 16, 16, 16 };
    const v4i32 v298   = { 298, 298, 298, 298 };
    const v4i32 v128   = { 128, 128, 128, 128 };
    const v4i32 vCrR   = { crR, crR, crR, crR };
    const v4i32 vCbG   = { cbG, cbG, cbG, cbG };
    const v4i32 vCrG   = { crG, crG, crG, crG };
    const v4i32 vCbB   = { cbB, cbB, cbB, cbB };
    const v4i32 vAlpha = { (int)0xFF000000U, (int)0xFF000000U, (int)0xFF000000U, (int)0xFF000000U };

    int simdMaxX = (w - 2) & ~3;
    if (simdMaxX > ((wC - 1) << 1)) simdMaxX = ((wC - 1) << 1) & ~3;
    if (simdMaxX < 0) simdMaxX = 0;

    int y = 0;
    for (; y + 1 < h; y += 2)
    {
        int cy0 = y >> 1;
        if (cy0 >= hC) cy0 = hC - 1;
        int cy1 = (cy0 + 1 < hC) ? (cy0 + 1) : cy0;
        const uint8_t* yRow0 = yPlane + (size_t)y * (size_t)sY;
        const uint8_t* yRow1 = yRow0 + (size_t)sY;
        const uint8_t* uRow0 = uPlane + (size_t)cy0 * (size_t)sC;
        const uint8_t* vRow0 = vPlane + (size_t)cy0 * (size_t)sC;
        const uint8_t* uRow1 = uPlane + (size_t)cy1 * (size_t)sC;
        const uint8_t* vRow1 = vPlane + (size_t)cy1 * (size_t)sC;
        uint32_t* dst0 = (uint32_t*)(frameBgra + (size_t)y * (size_t)w * 4U);
        uint32_t* dst1 = dst0 + w;

        int x = 0;
        for (; x < simdMaxX; x += 4)
        {
            int cx = x >> 1;
            int u0 = (int)uRow0[cx], u1 = (int)uRow0[cx + 1], u2 = (int)uRow0[cx + 2];
            int v0 = (int)vRow0[cx], v1 = (int)vRow0[cx + 1], v2 = (int)vRow0[cx + 2];
            int ub0 = (int)uRow1[cx], ub1 = (int)uRow1[cx + 1], ub2 = (int)uRow1[cx + 2];
            int vb0 = (int)vRow1[cx], vb1 = (int)vRow1[cx + 1], vb2 = (int)vRow1[cx + 2];

            /* Top row: horizontal chroma interpolation across 4 pixels */
            v4i32 cbT = { u0 - 128, ((u0 + u1 + 1) >> 1) - 128, u1 - 128, ((u1 + u2 + 1) >> 1) - 128 };
            v4i32 crT = { v0 - 128, ((v0 + v1 + 1) >> 1) - 128, v1 - 128, ((v1 + v2 + 1) >> 1) - 128 };
            v4i32 yT  = { (int)yRow0[x], (int)yRow0[x + 1], (int)yRow0[x + 2], (int)yRow0[x + 3] };
            v4i32 yyT = ((yT - v16) * v298 + v128) >> 8;
            v4i32 rT  = clamp255_v4(yyT + ((crT * vCrR + v128) >> 8));
            v4i32 gT  = clamp255_v4(yyT + ((cbT * vCbG + crT * vCrG + v128) >> 8));
            v4i32 bT  = clamp255_v4(yyT + ((cbT * vCbB + v128) >> 8));
            *(v4i32_u*)(dst0 + x) = vAlpha | (rT << 16) | (gT << 8) | bT;

            /* Bottom row: vertical + 2D bilinear chroma interpolation across 4 pixels */
            int u0m = (u0 + ub0 + 1) >> 1, u1m = (u1 + ub1 + 1) >> 1;
            int v0m = (v0 + vb0 + 1) >> 1, v1m = (v1 + vb1 + 1) >> 1;
            v4i32 cbB = { u0m - 128, ((u0 + u1 + ub0 + ub1 + 2) >> 2) - 128,
                          u1m - 128, ((u1 + u2 + ub1 + ub2 + 2) >> 2) - 128 };
            v4i32 crB = { v0m - 128, ((v0 + v1 + vb0 + vb1 + 2) >> 2) - 128,
                          v1m - 128, ((v1 + v2 + vb1 + vb2 + 2) >> 2) - 128 };
            v4i32 yB  = { (int)yRow1[x], (int)yRow1[x + 1], (int)yRow1[x + 2], (int)yRow1[x + 3] };
            v4i32 yyB = ((yB - v16) * v298 + v128) >> 8;
            v4i32 rB  = clamp255_v4(yyB + ((crB * vCrR + v128) >> 8));
            v4i32 gB  = clamp255_v4(yyB + ((cbB * vCbG + crB * vCrG + v128) >> 8));
            v4i32 bB  = clamp255_v4(yyB + ((cbB * vCbB + v128) >> 8));
            *(v4i32_u*)(dst1 + x) = vAlpha | (rB << 16) | (gB << 8) | bB;
        }

        for (; x + 1 < w; x += 2)
        {
            int cx0 = x >> 1;
            if (cx0 >= wC) cx0 = wC - 1;
            int cx1 = (cx0 + 1 < wC) ? (cx0 + 1) : cx0;

            int u00 = (int)uRow0[cx0], u10 = (int)uRow0[cx1];
            int u01 = (int)uRow1[cx0], u11 = (int)uRow1[cx1];
            int v00 = (int)vRow0[cx0], v10 = (int)vRow0[cx1];
            int v01 = (int)vRow1[cx0], v11 = (int)vRow1[cx1];

            /* Top-left (x, y) */
            {
                int cb = u00 - 128, cr = v00 - 128;
                int yy = (298 * ((int)yRow0[x] - 16) + 128) >> 8;
                dst0[x] = 0xFF000000U |
                          ((uint32_t)cl[yy + ((crR * cr + 128) >> 8)] << 16) |
                          ((uint32_t)cl[yy + ((cbG * cb + crG * cr + 128) >> 8)] << 8) |
                          cl[yy + ((cbB * cb + 128) >> 8)];
            }
            /* Top-right (x+1, y): horizontally interpolated chroma */
            {
                int cb = ((u00 + u10 + 1) >> 1) - 128, cr = ((v00 + v10 + 1) >> 1) - 128;
                int yy = (298 * ((int)yRow0[x + 1] - 16) + 128) >> 8;
                dst0[x + 1] = 0xFF000000U |
                              ((uint32_t)cl[yy + ((crR * cr + 128) >> 8)] << 16) |
                              ((uint32_t)cl[yy + ((cbG * cb + crG * cr + 128) >> 8)] << 8) |
                              cl[yy + ((cbB * cb + 128) >> 8)];
            }
            /* Bottom-left (x, y+1): vertically interpolated chroma */
            {
                int cb = ((u00 + u01 + 1) >> 1) - 128, cr = ((v00 + v01 + 1) >> 1) - 128;
                int yy = (298 * ((int)yRow1[x] - 16) + 128) >> 8;
                dst1[x] = 0xFF000000U |
                          ((uint32_t)cl[yy + ((crR * cr + 128) >> 8)] << 16) |
                          ((uint32_t)cl[yy + ((cbG * cb + crG * cr + 128) >> 8)] << 8) |
                          cl[yy + ((cbB * cb + 128) >> 8)];
            }
            /* Bottom-right (x+1, y+1): 2D bilinear interpolated chroma */
            {
                int cb = ((u00 + u10 + u01 + u11 + 2) >> 2) - 128;
                int cr = ((v00 + v10 + v01 + v11 + 2) >> 2) - 128;
                int yy = (298 * ((int)yRow1[x + 1] - 16) + 128) >> 8;
                dst1[x + 1] = 0xFF000000U |
                              ((uint32_t)cl[yy + ((crR * cr + 128) >> 8)] << 16) |
                              ((uint32_t)cl[yy + ((cbG * cb + crG * cr + 128) >> 8)] << 8) |
                              cl[yy + ((cbB * cb + 128) >> 8)];
            }
        }
        if (x < w)
        {
            int cx = x >> 1;
            if (cx >= wC) cx = wC - 1;
            int cb0 = (int)uRow0[cx] - 128, cr0 = (int)vRow0[cx] - 128;
            int cb1 = (((int)uRow0[cx] + (int)uRow1[cx] + 1) >> 1) - 128;
            int cr1 = (((int)vRow0[cx] + (int)vRow1[cx] + 1) >> 1) - 128;
            int yy0 = (298 * ((int)yRow0[x] - 16) + 128) >> 8;
            dst0[x] = 0xFF000000U |
                      ((uint32_t)cl[yy0 + ((crR * cr0 + 128) >> 8)] << 16) |
                      ((uint32_t)cl[yy0 + ((cbG * cb0 + crG * cr0 + 128) >> 8)] << 8) |
                      cl[yy0 + ((cbB * cb0 + 128) >> 8)];
            int yy1 = (298 * ((int)yRow1[x] - 16) + 128) >> 8;
            dst1[x] = 0xFF000000U |
                      ((uint32_t)cl[yy1 + ((crR * cr1 + 128) >> 8)] << 16) |
                      ((uint32_t)cl[yy1 + ((cbG * cb1 + crG * cr1 + 128) >> 8)] << 8) |
                      cl[yy1 + ((cbB * cb1 + 128) >> 8)];
        }
    }
    if (y < h)
    {
        int cy = y >> 1;
        if (cy >= hC) cy = hC - 1;
        const uint8_t* yRow0 = yPlane + (size_t)y * (size_t)sY;
        const uint8_t* uRow  = uPlane + (size_t)cy * (size_t)sC;
        const uint8_t* vRow  = vPlane + (size_t)cy * (size_t)sC;
        uint32_t* dst0 = (uint32_t*)(frameBgra + (size_t)y * (size_t)w * 4U);
        for (int x = 0; x < w; x++)
        {
            int cx = x >> 1;
            if (cx >= wC) cx = wC - 1;
            int cb = (int)uRow[cx] - 128;
            int cr = (int)vRow[cx] - 128;
            int yy = (298 * ((int)yRow0[x] - 16) + 128) >> 8;
            dst0[x] = 0xFF000000U |
                      ((uint32_t)cl[yy + ((crR * cr + 128) >> 8)] << 16) |
                      ((uint32_t)cl[yy + ((cbG * cb + crG * cr + 128) >> 8)] << 8) |
                      cl[yy + ((cbB * cb + 128) >> 8)];
        }
    }
}

static void edge264_frame_to_bgra(WEB_VIDEO* v, const Edge264Frame* f)
{
    if (!v || !f || !f->samples[0] || !f->samples[1] || !f->samples[2]) return;
    int w = f->width_Y;
    int h = f->height_Y;
    if (w <= 0 || h <= 0 || w > 4096 || h > 2304) return;
    if (!ensure_frame_buf(v, w, h)) return;

    init_clamp_lut();
    const unsigned char* cl = g_clampLut + 384;

    const uint8_t* yPlane = f->samples[0];
    const uint8_t* uPlane = f->samples[1];
    const uint8_t* vPlane = f->samples[2];
    int sY = f->stride_Y;
    int sC = f->stride_C;
    int wC = f->width_C > 0 ? f->width_C : (w >> 1);
    int hC = f->height_C > 0 ? f->height_C : (h >> 1);

    /* Use ITU-R BT.709 for HD (>= 720p) and BT.601 for SD (< 720p) */
    if (w >= 1024 || h >= 720)
        yuv420_to_bgra_kernel(yPlane, uPlane, vPlane, sY, sC, w, h, wC, hC, v->frameBgra, cl, 459, -55, -136, 541);
    else
        yuv420_to_bgra_kernel(yPlane, uPlane, vPlane, sY, sC, w, h, wC, hC, v->frameBgra, cl, 409, -100, -208, 516);
}

static int e264_reset_decoder(WEB_VIDEO* v)
{
    if (v->e264) { edge264_close(&v->e264); v->e264 = NULL; }
    Edge264Settings s;
    memset(&s, 0, sizeof(s));
    /* Default to single-thread low-latency decoding on JG OS to avoid
     * SMP condvar Sleep(1) stalls and reorder-depth frame-0 loss causing
     * fallback to the 320x180 storyboard preview. */
    int nThreads = 1;
    s.n_threads = (uint8_t)nThreads;
    s.min_reorder_depth = 0;
    s.max_level = 52; /* up to 4K UHD 2160p60 */
    s.flags = 0;
    if (edge264_open(&v->e264, &s) != 0 || !v->e264)
    {
        v->e264 = NULL;
        v->e264Threads = 0;
        return 0;
    }
    v->e264Threads = nThreads;
    return 1;
}

/* Feed one raw NAL unit (without start code) to edge264 and drain ready frames.
 * Returns number of display frames popped (>= 0), or -1 on fatal error. */
static int e264_feed_nal(WEB_VIDEO* v, const unsigned char* nal, unsigned int len, int convertDisplay)
{
    if (!v || !v->e264 || !nal || len == 0) return 0;
    int popped = 0;
    Edge264Frame fr;

    for (int attempt = 0; attempt < 4; attempt++)
    {
        int res = edge264_decode_NAL(v->e264, nal, nal + len, NULL, NULL);
        if (res == ENOBUFS)
        {
            /* Drain DPB before retrying */
            int got = 0;
            while (edge264_get_frame(v->e264, &fr, 1) == 0)
            {
                if (convertDisplay) edge264_frame_to_bgra(v, &fr);
                edge264_return_frame(v->e264, fr.return_arg);
                popped++;
                got = 1;
            }
            if (!got) break;
            continue;
        }
        /* Non-fatal NAL skip codes (SEI/AUD/unsupported optional NALs) are tolerated */
        break;
    }

    while (edge264_get_frame(v->e264, &fr, 1) == 0)
    {
        if (convertDisplay) edge264_frame_to_bgra(v, &fr);
        edge264_return_frame(v->e264, fr.return_arg);
        popped++;
    }
    return popped;
}

/* Decode an AVCC length-prefixed access unit keeping only the latest popped Edge264Frame
 * (prevents B-frame DPB reorder stalls from skipping display updates and avoids wasted YUV->BGRA work). */
static void e264_decode_avcc_sample_hold(WEB_VIDEO* v, const unsigned char* data, unsigned int size,
                                         unsigned int nalLenSize, Edge264Frame* bestFr, int* hasBestFr)
{
    if (!v || !v->e264 || !data || !size || nalLenSize < 1 || nalLenSize > 4) return;
    unsigned int pos = 0;
    Edge264Frame fr;
    while (pos + nalLenSize <= size)
    {
        unsigned int amt = 0;
        for (unsigned int i = 0; i < nalLenSize; i++) amt = (amt << 8) | data[pos + i];
        pos += nalLenSize;
        if (!amt || amt > size - pos) break;

        for (int attempt = 0; attempt < 4; attempt++)
        {
            int res = edge264_decode_NAL(v->e264, data + pos, data + pos + amt, NULL, NULL);
            if (res == ENOBUFS)
            {
                int got = 0;
                while (edge264_get_frame(v->e264, &fr, 1) == 0)
                {
                    if (*hasBestFr) edge264_return_frame(v->e264, bestFr->return_arg);
                    *bestFr = fr;
                    *hasBestFr = 1;
                    got = 1;
                }
                if (!got) break;
                continue;
            }
            break;
        }
        while (edge264_get_frame(v->e264, &fr, 1) == 0)
        {
            if (*hasBestFr) edge264_return_frame(v->e264, bestFr->return_arg);
            *bestFr = fr;
            *hasBestFr = 1;
        }
        pos += amt;
    }
}

/* Decode an AVCC length-prefixed access unit (one MP4/fMP4 video sample) */
static int e264_decode_avcc_sample(WEB_VIDEO* v, const unsigned char* data, unsigned int size,
                                   unsigned int nalLenSize, int convertDisplay)
{
    if (!v || !v->e264 || !data || !size || nalLenSize < 1 || nalLenSize > 4) return 0;
    unsigned int pos = 0;
    int popped = 0;
    while (pos + nalLenSize <= size)
    {
        unsigned int amt = 0;
        for (unsigned int i = 0; i < nalLenSize; i++) amt = (amt << 8) | data[pos + i];
        pos += nalLenSize;
        if (!amt || amt > size - pos) break;
        int n = e264_feed_nal(v, data + pos, amt, convertDisplay);
        if (n > 0) popped += n;
        pos += amt;
    }
    return popped;
}

/* ============================================================================
 * Shared AAC-LC Audio Setup & Sample Playback (Helix + winmm waveOut)
 * ============================================================================ */
static int aac_setup_from_dsi(WEB_VIDEO* v, const unsigned char* dsi, unsigned int dsiLen)
{
    static const unsigned int rates[] = { 96000,88200,64000,48000,44100,32000,24000,22050,16000,12000,11025,8000,7350 };
    if (!dsi || dsiLen < 2) return 0;
    unsigned int profile = dsi[0] >> 3;
    unsigned int rateIdx = ((dsi[0] & 7U) << 1) | (dsi[1] >> 7);
    unsigned int chans   = (dsi[1] >> 3) & 15U;
    if (profile != 2 || rateIdx >= 13 || rates[rateIdx] > 48000 || (chans != 1 && chans != 2)) return 0;

    if (v->waveOut) { waveOutReset(v->waveOut); waveOutClose(v->waveOut); v->waveOut = NULL; }
    if (v->aac) { AACFreeDecoder(v->aac); v->aac = NULL; }

    v->aac = AACInitDecoder();
    if (!v->aac) return 0;
    AACFrameInfo info;
    memset(&info, 0, sizeof(info));
    info.nChans = (int)chans;
    info.sampRateCore = (int)rates[rateIdx];
    info.profile = 1;
    if (AACSetRawBlockParams(v->aac, 0, &info)) { AACFreeDecoder(v->aac); v->aac = NULL; return 0; }

    v->waveFmt.tag      = 1;
    v->waveFmt.channels = (uint16_t)chans;
    v->waveFmt.rate     = rates[rateIdx];
    v->waveFmt.avgBytes = rates[rateIdx] * chans * 2U;
    v->waveFmt.align    = (uint16_t)(chans * 2U);
    v->waveFmt.bits     = 16;
    v->waveFmt.extra    = 0;

    if (waveOutOpen(&v->waveOut, 0xFFFFFFFFU, &v->waveFmt, 0, 0, 0) != 0)
    {
        v->waveOut = NULL;
        return 0;
    }
    return 1;
}

static void aac_play_raw_frame(WEB_VIDEO* v, const unsigned char* raw, unsigned int size)
{
    if (!v->waveOut || !v->aac || v->muted || !raw || !size || size > WV_MAX_PACKET) return;
    if (size > v->packetCap)
    {
        unsigned char* nb = (unsigned char*)realloc(v->packet, size);
        if (!nb) return;
        v->packet = nb;
        v->packetCap = size;
    }
    memcpy(v->packet, raw, size);
    unsigned char* data = v->packet;
    int left = (int)size;
    if (AACDecode(v->aac, &data, &left, v->pcm) != 0) return;
    AACFrameInfo info;
    AACGetLastFrameInfo(v->aac, &info);
    if (info.outputSamps <= 0 || info.outputSamps > 2048) return;
    unsigned int bytes = (unsigned int)info.outputSamps * 2U;
    if (!v->waveFmt.align || (bytes % v->waveFmt.align) != 0) return;

    WV_WAVEHDR hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.data = (char*)v->pcm;
    hdr.length = bytes;
    if (waveOutPrepareHeader(v->waveOut, &hdr, sizeof(hdr)) == 0)
    {
        waveOutWrite(v->waveOut, &hdr, sizeof(hdr));
        waveOutUnprepareHeader(v->waveOut, &hdr, sizeof(hdr));
    }
}

/* ============================================================================
 * Classic MP4 Engine (minimp4.h + edge264 + helix)
 * ============================================================================ */
static int mp4_mem_read(int64_t offset, void* buffer, size_t size, void* token)
{
    WEB_VIDEO* v = (WEB_VIDEO*)token;
    if (!v || !v->mp4Data || offset < 0 || (uint64_t)offset > (uint64_t)v->mp4Size) return 1;
    if (size > (size_t)(v->mp4Size - (unsigned int)offset)) return 1;
    if (size > 0) memcpy(buffer, v->mp4Data + (unsigned int)offset, size);
    return 0;
}

typedef struct {
    unsigned int offset;
    unsigned int size;
    unsigned int timeMs;
} MP4_SAMPLE;

static unsigned int mp4_count(const WEB_VIDEO* v, int audio)
{
    int tr = audio ? v->audioTrack : v->videoTrack;
    return (v->demuxOpen && tr >= 0) ? v->demux.track[tr].sample_count : 0;
}

static MP4_SAMPLE mp4_sample_at(WEB_VIDEO* v, int audio, unsigned int idx, int* sync)
{
    MP4_SAMPLE s = { 0, 0, 0 };
    int tr = audio ? v->audioTrack : v->videoTrack;
    if (!v->demuxOpen || tr < 0 || idx >= v->demux.track[tr].sample_count) return s;
    unsigned int sz = 0, dts = 0, pts = 0, dur = 0;
    uint64_t off = MP4D_frame_offset(&v->demux, (unsigned int)tr, idx, &sz, &dts, &pts, &dur, sync);
    if (off > v->mp4Size || sz > v->mp4Size - off) return s;
    s.offset = (unsigned int)off;
    s.size = sz;
    s.timeMs = (unsigned int)((uint64_t)dts * 1000ULL / v->demux.track[tr].timescale);
    return s;
}

static int mp4_start_h264(WEB_VIDEO* v)
{
    if (!e264_reset_decoder(v)) return 0;
    for (int type = 0; type < 2; type++)
    {
        int loaded = 0;
        for (int i = 0; ; i++)
        {
            int sz = 0;
            const void* param = type
                ? MP4D_read_pps(&v->demux, (unsigned int)v->videoTrack, i, &sz)
                : MP4D_read_sps(&v->demux, (unsigned int)v->videoTrack, i, &sz);
            if (!param) break;
            if (sz <= 0 || sz > 4092) return 0;
            e264_feed_nal(v, (const unsigned char*)param, (unsigned int)sz, 0);
            loaded = 1;
        }
        if (!loaded) return 0;
    }
    return 1;
}

static unsigned int mp4_lower_bound(WEB_VIDEO* v, int audio, unsigned int ms)
{
    unsigned int lo = 0, hi = mp4_count(v, audio);
    while (lo < hi)
    {
        unsigned int mid = lo + (hi - lo) / 2U;
        if (mp4_sample_at(v, audio, mid, NULL).timeMs < ms) lo = mid + 1U;
        else hi = mid;
    }
    return lo;
}

static void mp4_seek_internal(WEB_VIDEO* v, unsigned int targetMs)
{
    unsigned int totalV = mp4_count(v, 0);
    if (!totalV) return;
    v->vIndex = mp4_lower_bound(v, 0, targetMs);
    if (v->vIndex >= totalV) v->vIndex = totalV - 1U;
    int key = 0;
    while (v->vIndex > 0 && !key)
    {
        mp4_sample_at(v, 0, v->vIndex, &key);
        if (!key) v->vIndex--;
    }
    mp4_start_h264(v);
    unsigned int prefix = v->demux.track[v->videoTrack].CodecDescription.avc1.lengthSizeMinusOne + 1U;
    /* Decode up to 8 samples to prime B-frame reorder buffer until first picture outputs */
    int gotFrame = 0;
    for (int k = 0; k < 8 && v->vIndex < totalV; k++)
    {
        MP4_SAMPLE vs = mp4_sample_at(v, 0, v->vIndex, NULL);
        int popped = e264_decode_avcc_sample(v, v->mp4Data + vs.offset, vs.size, prefix, 1);
        v->posMs = vs.timeMs;
        v->vIndex++;
        if (popped > 0) { gotFrame = 1; break; }
    }
    if (!gotFrame && v->e264)
    {
        edge264_flush(v->e264);
        Edge264Frame fr;
        if (edge264_get_frame(v->e264, &fr, 1) == 0)
        {
            edge264_frame_to_bgra(v, &fr);
            edge264_return_frame(v->e264, fr.return_arg);
        }
    }
    if (v->audioTrack >= 0)
        v->aIndex = mp4_lower_bound(v, 1, v->posMs);
}

/* ============================================================================
 * YouTube DASH fMP4 Parser (moov + sidx + moof/mdat) & Streaming Engine
 * ============================================================================ */
static uint16_t rd_be16(const unsigned char* p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}
static uint32_t rd_be32(const unsigned char* p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static uint64_t rd_be64(const unsigned char* p)
{
    return ((uint64_t)rd_be32(p) << 32) | (uint64_t)rd_be32(p + 4);
}
static int is_box(const unsigned char* p, const char* id)
{
    return p[0] == (unsigned char)id[0] && p[1] == (unsigned char)id[1] &&
           p[2] == (unsigned char)id[2] && p[3] == (unsigned char)id[3];
}

/* Parse esds box payload to find DecoderSpecificInfo (tag 0x05) */
static void fmp4_parse_esds(const unsigned char* buf, unsigned int len,
                            unsigned char* outDsi, unsigned int* outLen)
{
    if (len < 10) return;
    /* Skip 4-byte fullbox header (version+flags) */
    unsigned int pos = 4;
    while (pos + 2 < len)
    {
        unsigned char tag = buf[pos++];
        unsigned int sz = 0;
        for (int i = 0; i < 4 && pos < len; i++)
        {
            unsigned char b = buf[pos++];
            sz = (sz << 7) | (b & 0x7FU);
            if (!(b & 0x80U)) break;
        }
        if (tag == 0x03) /* ES_DescrTag */
        {
            if (pos + 3 > len) break;
            unsigned char flags = buf[pos + 2];
            pos += 3;
            if (flags & 0x80) pos += 2;
            if (flags & 0x40) { if (pos < len) pos += 1 + buf[pos]; }
            if (flags & 0x20) pos += 2;
        }
        else if (tag == 0x04) /* DecoderConfigDescrTag */
        {
            pos += 13; /* objectType(1) + streamType(1) + bufferSize(3) + maxBitrate(4) + avgBitrate(4) */
        }
        else if (tag == 0x05) /* DecSpecificInfoTag */
        {
            unsigned int n = (sz < 16U) ? sz : 16U;
            if (pos + n <= len)
            {
                memcpy(outDsi, buf + pos, n);
                *outLen = n;
            }
            return;
        }
        else
        {
            pos += sz;
        }
    }
}

/* Parse avcC box payload to extract nalLenSize + SPS/PPS NAL units */
static void fmp4_parse_avcc(const unsigned char* buf, unsigned int len,
                            unsigned int* outNalLen, NAL_PARAM* params, int* outCount)
{
    *outCount = 0;
    if (len < 7) return;
    *outNalLen = (buf[4] & 3U) + 1U;
    unsigned int pos = 5;
    int numSps = buf[pos++] & 0x1F;
    for (int i = 0; i < numSps && pos + 2 <= len; i++)
    {
        unsigned int slen = rd_be16(buf + pos);
        pos += 2;
        if (pos + slen > len) return;
        if (*outCount < WV_YT_MAX_SPS_PPS && slen > 0 && slen <= sizeof(params[0].data))
        {
            memcpy(params[*outCount].data, buf + pos, slen);
            params[*outCount].len = slen;
            (*outCount)++;
        }
        pos += slen;
    }
    if (pos >= len) return;
    int numPps = buf[pos++];
    for (int i = 0; i < numPps && pos + 2 <= len; i++)
    {
        unsigned int plen = rd_be16(buf + pos);
        pos += 2;
        if (pos + plen > len) return;
        if (*outCount < WV_YT_MAX_SPS_PPS && plen > 0 && plen <= sizeof(params[0].data))
        {
            memcpy(params[*outCount].data, buf + pos, plen);
            params[*outCount].len = plen;
            (*outCount)++;
        }
        pos += plen;
    }
}

/* Recursive box walker for init+sidx buffer */
static void fmp4_walk_init(const unsigned char* buf, unsigned int start, unsigned int end,
                           int isAudio,
                           unsigned int* outTimescale, unsigned int* outDefDur, unsigned int* outDefSize,
                           unsigned int* outNalLen, NAL_PARAM* outParams, int* outParamCnt,
                           unsigned char* outAacDsi, unsigned int* outAacDsiLen,
                           FMP4_SEG* outSegs, int* outSegCnt)
{
    unsigned int pos = start;
    while (pos + 8 <= end)
    {
        uint32_t sz = rd_be32(buf + pos);
        const unsigned char* bt = buf + pos + 4;
        if (sz < 8 || pos + sz > end) break;
        const unsigned char* body = buf + pos + 8;
        unsigned int bsz = sz - 8;

        if (is_box(bt, "moov") || is_box(bt, "trak") || is_box(bt, "mdia") ||
            is_box(bt, "minf") || is_box(bt, "stbl") || is_box(bt, "mvex"))
        {
            fmp4_walk_init(buf, pos + 8, pos + sz, isAudio,
                           outTimescale, outDefDur, outDefSize,
                           outNalLen, outParams, outParamCnt,
                           outAacDsi, outAacDsiLen, outSegs, outSegCnt);
        }
        else if (is_box(bt, "stsd") && bsz > 8)
        {
            fmp4_walk_init(buf, pos + 16, pos + sz, isAudio,
                           outTimescale, outDefDur, outDefSize,
                           outNalLen, outParams, outParamCnt,
                           outAacDsi, outAacDsiLen, outSegs, outSegCnt);
        }
        else if ((is_box(bt, "avc1") || is_box(bt, "avc3")) && bsz > 78)
        {
            fmp4_walk_init(buf, pos + 86, pos + sz, isAudio,
                           outTimescale, outDefDur, outDefSize,
                           outNalLen, outParams, outParamCnt,
                           outAacDsi, outAacDsiLen, outSegs, outSegCnt);
        }
        else if (is_box(bt, "mp4a") && bsz > 28)
        {
            fmp4_walk_init(buf, pos + 36, pos + sz, isAudio,
                           outTimescale, outDefDur, outDefSize,
                           outNalLen, outParams, outParamCnt,
                           outAacDsi, outAacDsiLen, outSegs, outSegCnt);
        }
        else if (is_box(bt, "mdhd") && bsz >= 24)
        {
            unsigned char ver = body[0];
            if (ver == 0 && bsz >= 20) *outTimescale = rd_be32(body + 12);
            else if (ver == 1 && bsz >= 28) *outTimescale = rd_be32(body + 20);
        }
        else if (is_box(bt, "trex") && bsz >= 24)
        {
            *outDefDur  = rd_be32(body + 12);
            *outDefSize = rd_be32(body + 16);
        }
        else if (!isAudio && is_box(bt, "avcC") && outParams && outParamCnt && outNalLen)
        {
            fmp4_parse_avcc(body, bsz, outNalLen, outParams, outParamCnt);
        }
        else if (isAudio && is_box(bt, "esds") && outAacDsi && outAacDsiLen)
        {
            fmp4_parse_esds(body, bsz, outAacDsi, outAacDsiLen);
        }
        else if (is_box(bt, "sidx") && bsz >= 24 && outSegs && outSegCnt)
        {
            unsigned char ver = body[0];
            uint32_t sidxTs = rd_be32(body + 8);
            if (!sidxTs) sidxTs = (*outTimescale ? *outTimescale : 1000U);
            uint64_t earliestPts = 0, firstOff = 0;
            unsigned int off = 12;
            if (ver == 0)
            {
                earliestPts = rd_be32(body + off); off += 4;
                firstOff    = rd_be32(body + off); off += 4;
            }
            else
            {
                if (bsz < 32) { pos += sz; continue; }
                earliestPts = rd_be64(body + off); off += 8;
                firstOff    = rd_be64(body + off); off += 8;
            }
            if (off + 4 <= bsz)
            {
                uint16_t refCount = rd_be16(body + off + 2);
                off += 4;
                uint64_t curByte = (uint64_t)(pos + sz) + firstOff;
                uint64_t curTime = earliestPts;
                int n = 0;
                for (uint16_t i = 0; i < refCount && off + 12 <= bsz && n < WV_YT_MAX_SEGS; i++)
                {
                    uint32_t w0 = rd_be32(body + off);
                    uint32_t dur = rd_be32(body + off + 4);
                    off += 12;
                    uint32_t segSize = w0 & 0x7FFFFFFFU;
                    if (segSize == 0) continue;
                    outSegs[n].offset  = curByte;
                    outSegs[n].size    = segSize;
                    outSegs[n].startMs = (unsigned int)(curTime * 1000ULL / sidxTs);
                    outSegs[n].durMs   = (unsigned int)((uint64_t)dur * 1000ULL / sidxTs);
                    curByte += segSize;
                    curTime += dur;
                    n++;
                }
                *outSegCnt = n;
            }
        }
        pos += sz;
    }
}

/* Parse one or more back-to-back moof+mdat fragments in a fetched buffer into flat sample array */
static int fmp4_parse_fragments(const unsigned char* buf, unsigned int len,
                                unsigned int timescale, unsigned int defDur, unsigned int defSize,
                                FMP4_SAMPLE** outArr, unsigned int* outCount, unsigned int* outCap)
{
    *outCount = 0;
    if (!buf || len < 16 || !timescale) return 0;

    unsigned int pos = 0;
    while (pos + 8 <= len)
    {
        uint32_t sz = rd_be32(buf + pos);
        const unsigned char* bt = buf + pos + 4;
        if (sz < 8 || pos + sz > len) break;

        if (is_box(bt, "moof"))
        {
            unsigned int moofPos = pos;
            unsigned int moofEnd = pos + sz;
            unsigned int tp = pos + 8;

            while (tp + 8 <= moofEnd)
            {
                uint32_t tsz = rd_be32(buf + tp);
                if (tsz < 8 || tp + tsz > moofEnd) break;
                if (is_box(buf + tp + 4, "traf"))
                {
                    unsigned int trafEnd = tp + tsz;
                    unsigned int cp = tp + 8;
                    unsigned int tfDefDur = defDur;
                    unsigned int tfDefSize = defSize;
                    uint64_t baseDecodeTime = 0;

                    /* Pass 1: read tfhd and tfdt */
                    while (cp + 8 <= trafEnd)
                    {
                        uint32_t csz = rd_be32(buf + cp);
                        if (csz < 8 || cp + csz > trafEnd) break;
                        const unsigned char* cb = buf + cp + 8;
                        unsigned int cbsz = csz - 8;
                        if (is_box(buf + cp + 4, "tfhd") && cbsz >= 8)
                        {
                            uint32_t flags = rd_be32(cb) & 0x00FFFFFFU;
                            unsigned int o = 8;
                            if (flags & 0x000001U) o += 8; /* base_data_offset */
                            if (flags & 0x000002U) o += 4; /* sample_desc_index */
                            if ((flags & 0x000008U) && o + 4 <= cbsz) { tfDefDur = rd_be32(cb + o); o += 4; }
                            if ((flags & 0x000010U) && o + 4 <= cbsz) { tfDefSize = rd_be32(cb + o); o += 4; }
                        }
                        else if (is_box(buf + cp + 4, "tfdt") && cbsz >= 8)
                        {
                            unsigned char ver = cb[0];
                            if (ver == 0 && cbsz >= 8) baseDecodeTime = rd_be32(cb + 4);
                            else if (ver == 1 && cbsz >= 12) baseDecodeTime = rd_be64(cb + 4);
                        }
                        cp += csz;
                    }

                    /* Pass 2: read all trun boxes */
                    cp = tp + 8;
                    uint64_t curTime = baseDecodeTime;
                    while (cp + 8 <= trafEnd)
                    {
                        uint32_t csz = rd_be32(buf + cp);
                        if (csz < 8 || cp + csz > trafEnd) break;
                        if (is_box(buf + cp + 4, "trun") && csz >= 16)
                        {
                            const unsigned char* cb = buf + cp + 8;
                            unsigned int cbsz = csz - 8;
                            uint32_t flags = rd_be32(cb) & 0x00FFFFFFU;
                            uint32_t scount = rd_be32(cb + 4);
                            unsigned int o = 8;
                            int32_t dataOff = 0;
                            if ((flags & 0x000001U) && o + 4 <= cbsz) { dataOff = (int32_t)rd_be32(cb + o); o += 4; }
                            if ((flags & 0x000004U) && o + 4 <= cbsz) { o += 4; } /* first_sample_flags */

                            if (*outCount + scount > *outCap)
                            {
                                unsigned int ncap = (*outCap == 0) ? 512U : (*outCap * 2U);
                                while (ncap < *outCount + scount) ncap *= 2U;
                                FMP4_SAMPLE* na = (FMP4_SAMPLE*)realloc(*outArr, (size_t)ncap * sizeof(FMP4_SAMPLE));
                                if (!na) return (*outCount > 0);
                                *outArr = na;
                                *outCap = ncap;
                            }

                            int64_t sampleDataPos = (int64_t)moofPos + (int64_t)dataOff;
                            for (uint32_t i = 0; i < scount; i++)
                            {
                                unsigned int sdur = tfDefDur;
                                unsigned int ssz  = tfDefSize;
                                if ((flags & 0x000100U) && o + 4 <= cbsz) { sdur = rd_be32(cb + o); o += 4; }
                                if ((flags & 0x000200U) && o + 4 <= cbsz) { ssz  = rd_be32(cb + o); o += 4; }
                                if ((flags & 0x000400U) && o + 4 <= cbsz) { o += 4; } /* sample_flags */
                                if ((flags & 0x000800U) && o + 4 <= cbsz) { o += 4; } /* cto */

                                if (sampleDataPos >= 0 && (uint64_t)sampleDataPos + ssz <= (uint64_t)len && ssz > 0)
                                {
                                    FMP4_SAMPLE* dst = &(*outArr)[*outCount];
                                    dst->offset = (unsigned int)sampleDataPos;
                                    dst->size   = ssz;
                                    dst->timeMs = (unsigned int)(curTime * 1000ULL / timescale);
                                    (*outCount)++;
                                }
                                sampleDataPos += (int64_t)ssz;
                                curTime += sdur;
                            }
                        }
                        cp += csz;
                    }
                }
                tp += tsz;
            }
        }
        pos += sz;
    }
    return (*outCount > 0);
}

static int yt_init_h264_decoder(WEB_VIDEO* v)
{
    if (!e264_reset_decoder(v)) return 0;
    for (int i = 0; i < v->ytVParamCount; i++)
    {
        e264_feed_nal(v, v->ytVParams[i].data, v->ytVParams[i].len, 0);
    }
    return 1;
}

static int yt_try_refresh_urls(WEB_VIDEO* v, int fromBg)
{
    if (!v || !v->ytRefreshFn) return 0;
    if (fromBg)
    {
        wv_scopy(v->pfStatusMsg, "YouTube: refreshing stream URL...", sizeof(v->pfStatusMsg));
        __sync_synchronize();
        v->pfHasStatus = 1;
    }
    else
    {
        wv_notify(v, "YouTube: refreshing stream URL...");
    }
    char* newV = (char*)calloc(1, WV_YT_MAX_URL);
    char* newA = (char*)calloc(1, WV_YT_MAX_URL);
    int ok = 0;
    if (newV && newA && v->ytRefreshFn(v->ytCbCtx, newV, WV_YT_MAX_URL, newA, WV_YT_MAX_URL))
    {
        if (newV[0])
        {
            wv_scopy(v->ytVideoUrl, newV, sizeof(v->ytVideoUrl));
            ok = 1;
        }
        if (newA[0])
            wv_scopy(v->ytAudioUrl, newA, sizeof(v->ytAudioUrl));
    }
    if (newV) free(newV);
    if (newA) free(newA);
    return ok;
}

static int yt_fetch_video_window(WEB_VIDEO* v, int startSeg, int resetDecoder)
{
    if (!v || !v->ytFetchFn || startSeg < 0 || startSeg >= v->ytVSegCount) return 0;
    /* Fetch 1 segment on initial start/seek for fast first frame, then batch up to 3 segments */
    int wantSegs = resetDecoder ? 1 : WV_YT_SEGS_PER_GET;
    int endSeg = startSeg + wantSegs - 1;
    if (endSeg >= v->ytVSegCount) endSeg = v->ytVSegCount - 1;

    unsigned int maxRangeBytes = (v->ytHeight >= 1080) ? (3800U * 1024U)
                               : ((v->ytHeight >= 720) ? (2200U * 1024U) : (1500U * 1024U));
    uint64_t rStart = v->ytVSegs[startSeg].offset;
    uint64_t rEnd = rStart + (uint64_t)v->ytVSegs[startSeg].size - 1ULL;
    int actualEnd = startSeg;
    for (int s = startSeg + 1; s <= endSeg; s++)
    {
        uint64_t candEnd = v->ytVSegs[s].offset + (uint64_t)v->ytVSegs[s].size - 1ULL;
        if (candEnd - rStart + 1ULL > (uint64_t)maxRangeBytes) break;
        rEnd = candEnd;
        actualEnd = s;
    }

    char msg[128];
    snprintf(msg, sizeof(msg), "YouTube: buffering %dp stream (%d/%d)...",
             v->ytHeight, startSeg + 1, v->ytVSegCount);
    wv_notify(v, msg);

    unsigned char* buf = NULL;
    unsigned int len = 0;
    int got = (v->ytFetchFn(v->ytCbCtx, v->ytVideoUrl, rStart, rEnd, &buf, &len) && buf && len >= 32);

    /* Fallback 1: if 2-segment batch failed, retry single segment only */
    if (!got && actualEnd > startSeg)
    {
        if (buf) { free(buf); buf = NULL; }
        len = 0;
        actualEnd = startSeg;
        rEnd = rStart + (uint64_t)v->ytVSegs[startSeg].size - 1ULL;
        got = (v->ytFetchFn(v->ytCbCtx, v->ytVideoUrl, rStart, rEnd, &buf, &len) && buf && len >= 32);
    }

    /* Fallback 2: on HTTP 403 / expired stream URL, refresh stream URLs once and retry */
    if (!got && v->ytRefreshFn && !v->ytRefreshTried)
    {
        if (buf) { free(buf); buf = NULL; }
        len = 0;
        v->ytRefreshTried = 1;
        if (yt_try_refresh_urls(v, 0))
        {
            actualEnd = startSeg;
            rEnd = rStart + (uint64_t)v->ytVSegs[startSeg].size - 1ULL;
            got = (v->ytFetchFn(v->ytCbCtx, v->ytVideoUrl, rStart, rEnd, &buf, &len) && buf && len >= 32);
        }
    }

    if (!got)
    {
        if (buf) free(buf);
        return 0;
    }

    v->ytRefreshTried = 0;
    if (v->ytVBuf) free(v->ytVBuf);
    v->ytVBuf = buf;
    v->ytVBufLen = len;
    v->ytVSampleIdx = 0;
    v->ytVNextSegIdx = actualEnd + 1;

    if (!fmp4_parse_fragments(v->ytVBuf, v->ytVBufLen, v->ytVTimescale, v->ytVDefDur, v->ytVDefSize,
                              &v->ytVSamples, &v->ytVSampleCount, &v->ytVSampleCap))
        return 0;

    if (resetDecoder)
        yt_init_h264_decoder(v);

    v->ytJustBuffered = 1;
    return 1;
}

static int yt_fetch_audio_window(WEB_VIDEO* v, int startSeg)
{
    if (!v || !v->ytFetchFn || !v->ytHasAudio || !v->ytAudioUrl[0]) return 0;
    if (startSeg < 0 || startSeg >= v->ytASegCount) return 0;

    /* Each YouTube AAC segment is already ~10 seconds (~160KB), fetch 1 segment at a time */
    uint64_t rStart = v->ytASegs[startSeg].offset;
    uint64_t rEnd = rStart + (uint64_t)v->ytASegs[startSeg].size - 1ULL;

    unsigned char* buf = NULL;
    unsigned int len = 0;
    if (!v->ytFetchFn(v->ytCbCtx, v->ytAudioUrl, rStart, rEnd, &buf, &len) || !buf || len < 32)
    {
        if (buf) free(buf);
        return 0;
    }

    if (v->ytABuf) free(v->ytABuf);
    v->ytABuf = buf;
    v->ytABufLen = len;
    v->ytASampleIdx = 0;
    v->ytANextSegIdx = startSeg + 1;

    return fmp4_parse_fragments(v->ytABuf, v->ytABufLen, v->ytATimescale, v->ytADefDur, v->ytADefSize,
                                &v->ytASamples, &v->ytASampleCount, &v->ytASampleCap);
}

static int yt_find_seg_for_ms(const FMP4_SEG* segs, int count, unsigned int targetMs)
{
    if (count <= 0) return 0;
    int best = 0;
    for (int i = 0; i < count; i++)
    {
        if (segs[i].startMs <= targetMs) best = i;
        else break;
    }
    return best;
}

/* Set while a running download is no longer wanted */
volatile int g_wvFetchCancel = 0;

static int  yt_ring_count(const YT_RING* r);
static void yt_ring_clear(YT_RING* r);

static void yt_stop_prefetch(WEB_VIDEO* v)
{
    if (!v) return;
    v->pfCancel = 1;
    g_wvFetchCancel = v->pfRunning;
    __sync_synchronize();
    int guard = 0;
    while (v->pfRunning && guard < 2000)
    {
        wv_sleep_ms(5);
        guard++;
    }
    g_wvFetchCancel = 0;
    yt_ring_clear(&v->vRing);
    yt_ring_clear(&v->aRing);
    v->pfAFailed = 0;
    v->pfCancel = 0;
    v->pfCooldownUntilMs = 0;
    v->pfLastFailed = 0;
    v->pfFailCount = 0;
    v->pfRefreshDone = 0;
    v->pfPermanentErr = 0;
    v->pfHasStatus = 0;
    v->ytBuffering = 0;
}

/* ---- read ahead. One worker thread fills both rings, the player empties them. */
static void yt_part_free(YT_PART* p)
{
    if (p->buf) free(p->buf);
    if (p->samples) free(p->samples);
    memset(p, 0, sizeof(*p));
}

static int yt_ring_count(const YT_RING* r) { return (int)(r->head - r->tail); }

static void yt_ring_clear(YT_RING* r)
{
    for (int i = 0; i < WV_YT_RING; i++) yt_part_free(&r->part[i]);
    r->head = r->tail = 0;
    r->nextSeg = -1;
}

/* The next part becomes the one that is played */
static void yt_ring_take(WEB_VIDEO* v, YT_RING* r, unsigned char** buf, unsigned int* len,
                         FMP4_SAMPLE** samples, unsigned int* count, unsigned int* cap, unsigned int* idx, int* nextSeg)
{
    YT_PART* p = &r->part[r->tail % WV_YT_RING];
    (void)v;
    if (*buf) free(*buf);
    if (*samples) free(*samples);
    *buf = p->buf; *len = p->len;
    *samples = p->samples; *count = p->count; *cap = p->cap;
    *idx = 0;
    *nextSeg = p->nextSeg;
    memset(p, 0, sizeof(*p));
    __sync_synchronize();
    r->tail++;
}

/* Milliseconds of a stream that are here from the current position on */
static unsigned int yt_ahead_ms(const WEB_VIDEO* v, const YT_RING* r, const FMP4_SEG* segs, int count, int playNext)
{
    int next = r->nextSeg >= 0 ? r->nextSeg : playNext;
    unsigned int end;
    if (count <= 0 || next <= 0) return 0;
    if (next < count) end = segs[next].startMs; else end = segs[count - 1].startMs + segs[count - 1].durMs;
    return end > v->posMs ? end - v->posMs : 0;
}

static unsigned int yt_ring_bytes(const YT_RING* r)
{
    unsigned int n = 0;
    for (int i = 0; i < WV_YT_RING; i++) n += r->part[i].len;
    return n;
}

/* 0: enough is here, 1: video, 2: audio */
static int yt_choose(WEB_VIDEO* v)
{
    int vNext = v->vRing.nextSeg >= 0 ? v->vRing.nextSeg : v->ytVNextSegIdx;
    int aNext = v->aRing.nextSeg >= 0 ? v->aRing.nextSeg : v->ytANextSegIdx;
    unsigned int va = yt_ahead_ms(v, &v->vRing, v->ytVSegs, v->ytVSegCount, v->ytVNextSegIdx);
    unsigned int aa = yt_ahead_ms(v, &v->aRing, v->ytASegs, v->ytASegCount, v->ytANextSegIdx);
    int nv = yt_ring_count(&v->vRing), na = yt_ring_count(&v->aRing);
    int full = yt_ring_bytes(&v->vRing) + yt_ring_bytes(&v->aRing) >= WV_YT_AHEAD_BYTES;
    int needV = vNext < v->ytVSegCount && nv < WV_YT_RING && (nv == 0 || (!full && va < WV_YT_AHEAD_MS));
    int needA = v->ytHasAudio && v->ytAudioUrl[0] && aNext < v->ytASegCount && na < WV_YT_RING &&
                (na == 0 || (!full && aa < WV_YT_AHEAD_MS));

    if (needA && v->pfAFailed && needV) needA = 0;      /* broken audio must not stop the picture */
    if (needV && needA) return va <= aa ? 1 : 2;
    return needV ? 1 : needA ? 2 : 0;
}

static int yt_ring_put(YT_RING* r, unsigned char* buf, unsigned int len, FMP4_SAMPLE* samples, unsigned int count, unsigned int cap, int nextSeg)
{
    YT_PART* p = &r->part[r->head % WV_YT_RING];
    p->buf = buf; p->len = len; p->samples = samples; p->count = count; p->cap = cap; p->nextSeg = nextSeg;
    r->nextSeg = nextSeg;
    __sync_synchronize();
    r->head++;
    return 1;
}

static int yt_ahead_fetch(WEB_VIDEO* v, const char* url, uint64_t from, uint64_t to, unsigned char** buf, unsigned int* len)
{
    unsigned int t0 = wv_now_ms(), ms;
    *buf = NULL; *len = 0;
    if (v->pfCancel) return 0;
    if (!v->ytFetchFn(v->ytCbCtx, url, from, to, buf, len) || !*buf || *len < 32)
    {
        if (*buf) free(*buf);
        *buf = NULL;
        return 0;
    }
    ms = wv_now_ms() - t0;
    if (*len >= 64U * 1024U)
    {
        unsigned int kbps = (unsigned int)((uint64_t)*len * 8U / (ms ? ms : 1));
        v->netKbps = v->netKbps ? (v->netKbps * 3U + kbps) / 4U : kbps;
    }
    return 1;
}

/* Returns 1 if the part is in the ring */
static int yt_ahead_video(WEB_VIDEO* v)
{
    int startSeg = v->vRing.nextSeg >= 0 ? v->vRing.nextSeg : v->ytVNextSegIdx, end = startSeg, got;
    uint64_t rStart = v->ytVSegs[startSeg].offset, rEnd = rStart + (uint64_t)v->ytVSegs[startSeg].size - 1ULL, one = rEnd;
    unsigned char* buf = NULL;
    unsigned int len = 0, count = 0, cap = 0;
    FMP4_SAMPLE* samples = NULL;

    /* Small segments: two at once */
    if (v->pfFailCount == 0 && startSeg + 1 < v->ytVSegCount)
    {
        uint64_t e = v->ytVSegs[startSeg + 1].offset + (uint64_t)v->ytVSegs[startSeg + 1].size - 1ULL;
        if (e - rStart + 1ULL <= 768U * 1024U) { rEnd = e; end = startSeg + 1; }
    }
    got = yt_ahead_fetch(v, v->ytVideoUrl, rStart, rEnd, &buf, &len);
    if (!got && end > startSeg)
    {
        end = startSeg; rEnd = one;
        got = yt_ahead_fetch(v, v->ytVideoUrl, rStart, rEnd, &buf, &len);
    }
    if (!got && !v->pfCancel && v->ytRefreshFn && (!v->pfRefreshDone || v->pfFailCount == 2 || v->pfFailCount == 4))
    {
        v->pfRefreshDone = 1;
        if (yt_try_refresh_urls(v, 1) && !v->pfCancel)
        {
            end = startSeg; rEnd = one;
            got = yt_ahead_fetch(v, v->ytVideoUrl, rStart, rEnd, &buf, &len);
        }
    }
    if (got && !v->pfCancel &&
        fmp4_parse_fragments(buf, len, v->ytVTimescale, v->ytVDefDur, v->ytVDefSize, &samples, &count, &cap))
    {
        v->pfFailCount = 0;
        v->pfPermanentErr = 0;
        v->pfRefreshDone = 0;
        return yt_ring_put(&v->vRing, buf, len, samples, count, cap, end + 1);
    }
    if (buf) free(buf);
    if (samples) free(samples);
    if (!v->pfCancel)
    {
        extern int yt_get_last_http_status(void);
        int httpSt = yt_get_last_http_status();
        v->pfFailCount++;
        snprintf(v->pfStatusMsg, sizeof(v->pfStatusMsg),
                 "Stream err HTTP=%d seg=%d/%d fail=%d (r=%llu-%llu)",
                 httpSt, startSeg + 1, v->ytVSegCount, v->pfFailCount,
                 (unsigned long long)rStart, (unsigned long long)rEnd);
        v->pfHasStatus = 1;
        /* The server refuses: give up soon. No answer: the network may come back. */
        if (v->pfFailCount >= (httpSt >= 400 ? 8 : 60)) v->pfPermanentErr = 1;
    }
    return 0;
}

static int yt_ahead_audio(WEB_VIDEO* v)
{
    int seg = v->aRing.nextSeg >= 0 ? v->aRing.nextSeg : v->ytANextSegIdx;
    uint64_t rStart = v->ytASegs[seg].offset, rEnd = rStart + (uint64_t)v->ytASegs[seg].size - 1ULL;
    unsigned char* buf = NULL;
    unsigned int len = 0, count = 0, cap = 0;
    FMP4_SAMPLE* samples = NULL;
    if (yt_ahead_fetch(v, v->ytAudioUrl, rStart, rEnd, &buf, &len) && !v->pfCancel &&
        fmp4_parse_fragments(buf, len, v->ytATimescale, v->ytADefDur, v->ytADefSize, &samples, &count, &cap))
        return yt_ring_put(&v->aRing, buf, len, samples, count, cap, seg + 1);
    if (buf) free(buf);
    if (samples) free(samples);
    return 0;
}

static uint32_t yt_prefetch_worker(void* arg)
{
    WEB_VIDEO* v = (WEB_VIDEO*)arg;
    int kind;
    if (!v) return 0;
    while (!v->pfCancel && !v->pfPermanentErr && (kind = yt_choose(v)) != 0)
    {
        if (kind == 1)
        {
            int ok = yt_ahead_video(v);
            v->pfAFailed = 0;           /* after a picture, audio gets its next try */
            if (!ok) { v->pfLastFailed = 1; break; }
        }
        else if (!yt_ahead_audio(v)) { v->pfAFailed = 1; v->pfLastFailed = 1; break; }
    }
    __sync_synchronize();
    v->pfRunning = 0;
    return 0;
}

static void yt_maybe_start_prefetch(WEB_VIDEO* v, unsigned int nowMs)
{
    if (!v || v->pfRunning || v->pfCancel || v->pfPermanentErr || !v->ytFetchFn) return;
    if (v->pfLastFailed)
    {
        v->pfLastFailed = 0;
        v->pfCooldownUntilMs = nowMs + 1000U;
    }
    if (v->pfCooldownUntilMs != 0 && (int)(nowMs - v->pfCooldownUntilMs) < 0) return;
    if (!yt_choose(v)) return;

    v->pfRunning = 1;
    __sync_synchronize();
#ifdef WV_NATIVE_TEST
    yt_prefetch_worker(v);
#else
    WV_HANDLE h = CreateThread(NULL, 0, yt_prefetch_worker, v, 0, NULL);
    if (h) CloseHandle(h);
    else   { v->pfRunning = 0; v->pfCooldownUntilMs = nowMs + 3000U; }
#endif
}

static void yt_seek_internal(WEB_VIDEO* v, unsigned int targetMs, unsigned int nowMs)
{
    if (!v || v->mode != WV_MODE_YT_STREAM || v->ytVSegCount <= 0) return;
    yt_stop_prefetch(v);
    v->pfFailCount = 0;
    v->pfPermanentErr = 0;
    v->pfRefreshDone = 0;
    v->ytBuffering = 0;

    int vSeg = yt_find_seg_for_ms(v->ytVSegs, v->ytVSegCount, targetMs);
    if (!yt_fetch_video_window(v, vSeg, 1)) return;

    /* Prime decoder until first output frame appears */
    int got = 0;
    for (int k = 0; k < 12 && v->ytVSampleIdx < v->ytVSampleCount; k++)
    {
        FMP4_SAMPLE s = v->ytVSamples[v->ytVSampleIdx++];
        v->posMs = s.timeMs;
        if (e264_decode_avcc_sample(v, v->ytVBuf + s.offset, s.size, v->ytVNalLenSize, 1) > 0)
        {
            got = 1;
            break;
        }
    }
    if (!got && v->e264)
    {
        edge264_flush(v->e264);
        Edge264Frame fr;
        if (edge264_get_frame(v->e264, &fr, 1) == 0)
        {
            edge264_frame_to_bgra(v, &fr);
            edge264_return_frame(v->e264, fr.return_arg);
        }
        yt_init_h264_decoder(v);
        v->ytVSampleIdx = 0;
    }

    if (v->ytHasAudio && v->ytASegCount > 0)
    {
        int aSeg = yt_find_seg_for_ms(v->ytASegs, v->ytASegCount, v->posMs);
        if (yt_fetch_audio_window(v, aSeg))
        {
            while (v->ytASampleIdx < v->ytASampleCount && v->ytASamples[v->ytASampleIdx].timeMs < v->posMs)
                v->ytASampleIdx++;
        }
    }

    v->playOriginTick = nowMs;
    v->playOriginMs = v->posMs;
    v->ytJustBuffered = 1;
}

/* ============================================================================
 * Storyboard Fallback Slicer + 2x Bilinear Upscaler + Smooth Crossfade
 * ============================================================================ */
static int sb_extract_raw_tile(WEB_VIDEO* v, int frameIdx, unsigned char* dst)
{
    int perSheet = v->sbCols * v->sbRows;
    if (perSheet <= 0) return 0;
    int sIdx = frameIdx / perSheet;
    if (sIdx < 0 || sIdx >= WV_MAX_SB_SHEETS || !v->sheets[sIdx].bgra) return 0;
    SB_SHEET* sh = &v->sheets[sIdx];
    int local = frameIdx % perSheet;
    int row = local / v->sbCols;
    int col = local % v->sbCols;
    int sx = col * v->sbTileW;
    int sy = row * v->sbTileH;
    if (sx >= sh->w || sy >= sh->h) return 0;

    memset(dst, 0, (size_t)v->sbTileW * (size_t)v->sbTileH * 4U);
    int copyW = v->sbTileW;
    if (sx + copyW > sh->w) copyW = sh->w - sx;
    int copyH = v->sbTileH;
    if (sy + copyH > sh->h) copyH = sh->h - sy;

    for (int y = 0; y < copyH; y++)
    {
        memcpy(dst + (size_t)y * (size_t)v->sbTileW * 4U,
               sh->bgra + ((size_t)(sy + y) * (size_t)sh->w + (size_t)sx) * 4U,
               (size_t)copyW * 4U);
    }
    return 1;
}

static void upscale_2x_bilinear(const unsigned char* src, int sw, int sh, unsigned char* dst)
{
    int dw = sw * 2;
    for (int y = 0; y < sh; y++)
    {
        int y1 = (y + 1 < sh) ? (y + 1) : y;
        const unsigned char* r0 = src + (size_t)y * (size_t)sw * 4U;
        const unsigned char* r1 = src + (size_t)y1 * (size_t)sw * 4U;
        unsigned char* d0 = dst + (size_t)(y * 2) * (size_t)dw * 4U;
        unsigned char* d1 = dst + (size_t)(y * 2 + 1) * (size_t)dw * 4U;

        for (int x = 0; x < sw; x++)
        {
            int x1 = (x + 1 < sw) ? (x + 1) : x;
            const unsigned char* p00 = r0 + x * 4;
            const unsigned char* p10 = r0 + x1 * 4;
            const unsigned char* p01 = r1 + x * 4;
            const unsigned char* p11 = r1 + x1 * 4;

            unsigned char* o00 = d0 + (x * 2) * 4;
            unsigned char* o10 = o00 + 4;
            unsigned char* o01 = d1 + (x * 2) * 4;
            unsigned char* o11 = o01 + 4;

            for (int c = 0; c < 3; c++)
            {
                int a = p00[c], b = p10[c], cc = p01[c], dd = p11[c];
                o00[c] = (unsigned char)a;
                o10[c] = (unsigned char)((a + b + 1) >> 1);
                o01[c] = (unsigned char)((a + cc + 1) >> 1);
                o11[c] = (unsigned char)((a + b + cc + dd + 2) >> 2);
            }
            o00[3] = o10[3] = o01[3] = o11[3] = 255;
        }
    }
}

static int sb_render_frame_blend(WEB_VIDEO* v, int frameIdx, int blendStep)
{
    if (v->mode != WV_MODE_STORYBOARD || v->sbCols <= 0 || v->sbRows <= 0 ||
        v->sbTileW <= 0 || v->sbTileH <= 0) return 0;

    int perSheet = v->sbCols * v->sbRows;
    if (perSheet <= 0) return 0;

    int maxAvail = v->sheetCount * perSheet;
    if (v->sbTotalFrames > 0 && v->sbTotalFrames < maxAvail) maxAvail = v->sbTotalFrames;
    if (maxAvail <= 0) return 0;

    if (frameIdx < 0) frameIdx = 0;
    if (frameIdx >= maxAvail) frameIdx = maxAvail - 1;

    unsigned int tileBytes = (unsigned int)v->sbTileW * (unsigned int)v->sbTileH * 4U;
    if (tileBytes > v->sbTmpCap)
    {
        unsigned char* t1 = (unsigned char*)realloc(v->sbTmpTile, tileBytes);
        unsigned char* t2 = (unsigned char*)realloc(v->sbNextTile, tileBytes);
        if (!t1 || !t2) return 0;
        v->sbTmpTile = t1;
        v->sbNextTile = t2;
        v->sbTmpCap = tileBytes;
    }

    if (!sb_extract_raw_tile(v, frameIdx, v->sbTmpTile)) return 0;

    if (blendStep > 0 && blendStep < 4 && maxAvail > 1)
    {
        int nextIdx = (frameIdx + 1) % maxAvail;
        if (sb_extract_raw_tile(v, nextIdx, v->sbNextTile))
        {
            int w2 = blendStep * 64;
            int w1 = 256 - w2;
            unsigned int n = (unsigned int)v->sbTileW * (unsigned int)v->sbTileH;
            unsigned char* a = v->sbTmpTile;
            const unsigned char* b = v->sbNextTile;
            for (unsigned int i = 0; i < n; i++)
            {
                a[0] = (unsigned char)((a[0] * w1 + b[0] * w2) >> 8);
                a[1] = (unsigned char)((a[1] * w1 + b[1] * w2) >> 8);
                a[2] = (unsigned char)((a[2] * w1 + b[2] * w2) >> 8);
                a += 4; b += 4;
            }
        }
    }

    if (v->sbTileW <= 440 && v->sbTileH <= 260)
    {
        if (!ensure_frame_buf(v, v->sbTileW * 2, v->sbTileH * 2)) return 0;
        upscale_2x_bilinear(v->sbTmpTile, v->sbTileW, v->sbTileH, v->frameBgra);
    }
    else
    {
        if (!ensure_frame_buf(v, v->sbTileW, v->sbTileH)) return 0;
        memcpy(v->frameBgra, v->sbTmpTile, tileBytes);
    }

    v->sbCurFrame = frameIdx;
    v->sbBlendStep = blendStep;
    if (v->sbTotalFrames > 1 && v->durationMs > 0)
        v->posMs = (unsigned int)((uint64_t)frameIdx * (uint64_t)v->durationMs / (uint64_t)(v->sbTotalFrames - 1));
    else
        v->posMs = (unsigned int)frameIdx * 1000U;
    return 1;
}

static int sb_render_frame(WEB_VIDEO* v, int frameIdx)
{
    return sb_render_frame_blend(v, frameIdx, 0);
}

/* ============================================================================
 * Built-In Animated Demo Video Renderer (320x180 Smooth 32-bit BGRA)
 * ============================================================================ */
static void demo_render_frame(WEB_VIDEO* v, unsigned int frame)
{
    const int W = 320, H = 180;
    if (!ensure_frame_buf(v, W, H)) return;
    unsigned char* dst = v->frameBgra;
    int t = (int)(frame * 3U);

    int bx = 40 + (int)((frame * 5U) % 240U);
    if (((frame * 5U) / 240U) & 1U) bx = 280 - (bx - 40);
    int by = 45 + (int)((frame * 3U) % 90U);
    if (((frame * 3U) / 90U) & 1U) by = 135 - (by - 45);

    for (int y = 0; y < H; y++)
    {
        unsigned char* row = dst + (size_t)y * (size_t)W * 4U;
        for (int x = 0; x < W; x++)
        {
            int r, g, b;
            if (y < 116)
            {
                int wave = ((x + t) ^ (y * 2)) & 63;
                r = 14 + (y * 28) / 116 + (wave >> 2);
                g = 26 + ((x * 48) / W) + (wave >> 1);
                b = 64 + (y * 92) / 116 + ((x + t) & 31);
            }
            else
            {
                int dy = y - 115;
                int gx = ((x - W / 2) * 18) / (dy + 4);
                int gz = (400 / (dy + 2)) + (int)(frame * 2U);
                int grid = ((gx & 15) == 0) || ((gz & 15) == 0);
                r = grid ? 56 : (12 + dy / 3);
                g = grid ? 189 : (18 + dy / 4);
                b = grid ? 248 : (42 + dy / 2);
            }
            int dx = x - bx, ddy = y - by;
            int d2 = dx * dx + ddy * ddy;
            if (d2 < 324)
            {
                int glow = (324 - d2) * 200 / 324;
                r += glow; g += (glow * 3) / 4; b += glow / 2;
            }
            if (r > 255) r = 255;
            if (g > 255) g = 255;
            if (b > 255) b = 255;
            row[x * 4 + 0] = (unsigned char)b;
            row[x * 4 + 1] = (unsigned char)g;
            row[x * 4 + 2] = (unsigned char)r;
            row[x * 4 + 3] = 255;
        }
    }
    int barW = (int)((uint64_t)(frame % 300U) * (uint64_t)W / 300U);
    for (int y = H - 4; y < H; y++)
    {
        unsigned char* row = dst + (size_t)y * (size_t)W * 4U;
        for (int x = 0; x < barW; x++)
        {
            row[x * 4 + 0] = 68; row[x * 4 + 1] = 68; row[x * 4 + 2] = 239; row[x * 4 + 3] = 255;
        }
    }
}

/* ============================================================================
 * Public API Implementation
 * ============================================================================ */
WEB_VIDEO* wv_create(void)
{
    WEB_VIDEO* v = (WEB_VIDEO*)calloc(1, sizeof(WEB_VIDEO));
    if (!v) return NULL;
    v->videoTrack = -1;
    v->audioTrack = -1;
    v->speed = 1;
    return v;
}

void wv_close(WEB_VIDEO* v)
{
    if (!v) return;
    yt_stop_prefetch(v);
    if (v->waveOut) { waveOutReset(v->waveOut); waveOutClose(v->waveOut); v->waveOut = NULL; }
    if (v->aac) { AACFreeDecoder(v->aac); v->aac = NULL; }
    if (v->e264) { edge264_close(&v->e264); v->e264 = NULL; }
    if (v->demuxOpen) { MP4D_close(&v->demux); v->demuxOpen = 0; }
    if (v->mp4Data) { free(v->mp4Data); v->mp4Data = NULL; v->mp4Size = 0; }
    if (v->packet) { free(v->packet); v->packet = NULL; v->packetCap = 0; }

    if (v->ytVBuf) { free(v->ytVBuf); v->ytVBuf = NULL; v->ytVBufLen = 0; }
    if (v->ytABuf) { free(v->ytABuf); v->ytABuf = NULL; v->ytABufLen = 0; }
    v->ytVSampleCount = 0; v->ytVSampleIdx = 0; v->ytVSegCount = 0; v->ytVNextSegIdx = 0;
    v->ytASampleCount = 0; v->ytASampleIdx = 0; v->ytASegCount = 0; v->ytANextSegIdx = 0;
    v->ytVideoUrl[0] = '\0'; v->ytAudioUrl[0] = '\0';
    v->ytHasAudio = 0; v->ytVParamCount = 0; v->ytAAacDsiLen = 0;
    v->ytFetchFn = NULL; v->ytStatusFn = NULL; v->ytCbCtx = NULL;

    for (int i = 0; i < WV_MAX_SB_SHEETS; i++)
    {
        if (v->sheets[i].bgra) { free(v->sheets[i].bgra); v->sheets[i].bgra = NULL; }
        v->sheets[i].w = 0; v->sheets[i].h = 0;
    }
    v->sheetCount = 0;
    v->mode = WV_MODE_NONE;
    v->playing = 0;
    v->videoTrack = -1;
    v->audioTrack = -1;
    v->vIndex = 0;
    v->aIndex = 0;
    v->posMs = 0;
    v->durationMs = 0;
    v->frameW = 0;
    v->frameH = 0;
    v->sbCurFrame = 0;
    v->sbTotalFrames = 0;
    v->status[0] = '\0';
    v->codecInfo[0] = '\0';
}

void wv_destroy(WEB_VIDEO* v)
{
    if (!v) return;
    wv_close(v);
    if (v->ytVSamples) free(v->ytVSamples);
    if (v->ytASamples) free(v->ytASamples);
    if (v->sbTmpTile) free(v->sbTmpTile);
    if (v->sbNextTile) free(v->sbNextTile);
    if (v->frameBgra) free(v->frameBgra);
    free(v);
}

int wv_open_mp4(WEB_VIDEO* v, const unsigned char* data, unsigned int size,
                const char* title, unsigned int nowMs)
{
    if (!v || !data || size < 32 || size > WV_MAX_MP4_BYTES) return 0;
    wv_close(v);

    v->mp4Data = (unsigned char*)malloc(size);
    if (!v->mp4Data) { wv_scopy(v->status, "Out of memory for MP4", sizeof(v->status)); return 0; }
    memcpy(v->mp4Data, data, size);
    v->mp4Size = size;

    if (!MP4D_open(&v->demux, mp4_mem_read, v, size))
    {
        wv_close(v);
        wv_scopy(v->status, "Invalid or unsupported MP4 container", sizeof(v->status));
        return 0;
    }
    v->demuxOpen = 1;

    for (unsigned int i = 0; i < v->demux.track_count; i++)
    {
        MP4D_track_t* tr = &v->demux.track[i];
        if (!tr->timescale || !tr->sample_count || tr->sample_count > WV_MAX_SAMPLES) continue;
        if (tr->handler_type == MP4D_HANDLER_TYPE_VIDE &&
            tr->object_type_indication == MP4_OBJECT_TYPE_AVC && v->videoTrack < 0 &&
            tr->SampleDescription.video.width <= 4096 && tr->SampleDescription.video.height <= 2304)
        {
            v->videoTrack = (int)i;
        }
        if (tr->handler_type == MP4D_HANDLER_TYPE_SOUN &&
            tr->object_type_indication == 0x40 && v->audioTrack < 0)
        {
            v->audioTrack = (int)i;
        }
    }

    if (v->videoTrack < 0)
    {
        wv_close(v);
        wv_scopy(v->status, "No H.264/AVC video track found in MP4", sizeof(v->status));
        return 0;
    }

    if (!mp4_start_h264(v))
    {
        wv_close(v);
        wv_scopy(v->status, "H.264 decoder init failed", sizeof(v->status));
        return 0;
    }

    MP4D_track_t* vtr = &v->demux.track[v->videoTrack];
    uint64_t units = ((uint64_t)vtr->duration_hi << 32) | vtr->duration_lo;
    v->durationMs = (units <= UINT64_MAX / 1000ULL) ? (unsigned int)(units * 1000ULL / vtr->timescale) : 0;
    if (!v->durationMs && vtr->sample_count > 0)
        v->durationMs = mp4_sample_at(v, 0, vtr->sample_count - 1U, NULL).timeMs + 40U;

    int hasAudio = 0;
    if (v->audioTrack >= 0)
    {
        MP4D_track_t* atr = &v->demux.track[v->audioTrack];
        if (atr->dsi && atr->dsi_bytes >= 2)
            hasAudio = aac_setup_from_dsi(v, atr->dsi, atr->dsi_bytes);
    }

    v->mode = WV_MODE_MP4;
    wv_scopy(v->title, (title && title[0]) ? title : "MP4 Video", sizeof(v->title));
    snprintf(v->codecInfo, sizeof(v->codecInfo), "H.264/AVC %ux%u%s",
             (unsigned)vtr->SampleDescription.video.width,
             (unsigned)vtr->SampleDescription.video.height,
             hasAudio ? " + AAC" : "");

    mp4_seek_internal(v, 0);
    v->playing = 1;
    v->speed = 1;
    v->playOriginTick = nowMs;
    v->playOriginMs = v->posMs;
    wv_scopy(v->status, "Playing H.264 MP4", sizeof(v->status));
    return 1;
}

int wv_open_yt_stream(WEB_VIDEO* v, const char* title,
                      const char* videoUrl, unsigned int vIdxEnd, int vWidth, int vHeight, int vFps,
                      const char* audioUrl, unsigned int aIdxEnd,
                      unsigned int durationMs,
                      WV_FETCH_RANGE_FN fetchFn, WV_STATUS_FN statusFn, void* cbCtx,
                      unsigned int nowMs)
{
    if (!v || !videoUrl || !videoUrl[0] || !fetchFn || vIdxEnd < 64) return 0;
    wv_close(v);

    wv_scopy(v->ytVideoUrl, videoUrl, sizeof(v->ytVideoUrl));
    if (audioUrl && audioUrl[0]) wv_scopy(v->ytAudioUrl, audioUrl, sizeof(v->ytAudioUrl));
    v->ytFetchFn = fetchFn;
    v->ytStatusFn = statusFn;
    v->ytCbCtx = cbCtx;
    v->ytWidth = vWidth > 0 ? vWidth : 640;
    v->ytHeight = vHeight > 0 ? vHeight : 360;
    v->ytFps = vFps > 0 ? vFps : 30;
    v->ytVNalLenSize = 4;

    /* Step 1: Fetch video init + sidx (~2.2 KB) */
    wv_notify(v, "YouTube: connecting H.264 video stream...");
    unsigned char* vInit = NULL;
    unsigned int vInitLen = 0;
    if (!fetchFn(cbCtx, v->ytVideoUrl, 0, vIdxEnd, &vInit, &vInitLen) || !vInit || vInitLen < 64)
    {
        if (vInit) free(vInit);
        wv_notify(v, "YouTube H.264 failed: init fetch");
        wv_close(v);
        return 0;
    }

    fmp4_walk_init(vInit, 0, vInitLen, 0,
                   &v->ytVTimescale, &v->ytVDefDur, &v->ytVDefSize,
                   &v->ytVNalLenSize, v->ytVParams, &v->ytVParamCount,
                   NULL, NULL, v->ytVSegs, &v->ytVSegCount);
    free(vInit);

    if (v->ytVParamCount <= 0 || v->ytVSegCount <= 0 || !v->ytVTimescale)
    {
        wv_notify(v, "YouTube H.264 failed: init/sidx parse");
        wv_close(v);
        return 0;
    }

    /* Step 2: Optional AAC-LC audio init + sidx (~1.5 KB) */
    if (v->ytAudioUrl[0] && aIdxEnd >= 64)
    {
        unsigned char* aInit = NULL;
        unsigned int aInitLen = 0;
        if (fetchFn(cbCtx, v->ytAudioUrl, 0, aIdxEnd, &aInit, &aInitLen) && aInit && aInitLen >= 64)
        {
            fmp4_walk_init(aInit, 0, aInitLen, 1,
                           &v->ytATimescale, &v->ytADefDur, &v->ytADefSize,
                           NULL, NULL, NULL,
                           v->ytAAacDsi, &v->ytAAacDsiLen,
                           v->ytASegs, &v->ytASegCount);
            if (v->ytAAacDsiLen >= 2 && v->ytASegCount > 0 && v->ytATimescale > 0)
            {
                if (aac_setup_from_dsi(v, v->ytAAacDsi, v->ytAAacDsiLen))
                    v->ytHasAudio = 1;
            }
        }
        if (aInit) free(aInit);
    }

    if (durationMs == 0 && v->ytVSegCount > 0)
    {
        FMP4_SEG* last = &v->ytVSegs[v->ytVSegCount - 1];
        durationMs = last->startMs + last->durMs;
    }
    v->durationMs = durationMs;
    v->mode = WV_MODE_YT_STREAM;
    v->speed = 1;
    wv_scopy(v->title, (title && title[0]) ? title : "YouTube Video", sizeof(v->title));
    snprintf(v->codecInfo, sizeof(v->codecInfo), "YouTube %dx%d %dfps H.264(%dT)%s",
             v->ytWidth, v->ytHeight, v->ytFps, v->e264Threads ? v->e264Threads : 1,
             v->ytHasAudio ? "+AAC" : "");

    /* Step 3: Fetch first video (+ audio) segment and decode opening frame immediately */
    yt_seek_internal(v, 0, nowMs);
    if (!v->frameBgra || v->frameW <= 0)
    {
        wv_notify(v, "YouTube H.264 failed: first segment decode");
        wv_close(v);
        return 0;
    }

    v->playing = 1;
    wv_scopy(v->status, "Playing YouTube Live H.264 Stream", sizeof(v->status));
    return 1;
}

int wv_open_storyboard(WEB_VIDEO* v, const char* title,
                       int tileW, int tileH, int cols, int rows,
                       int totalFrames, unsigned int durationMs, unsigned int nowMs)
{
    if (!v || tileW <= 0 || tileH <= 0 || cols <= 0 || rows <= 0) return 0;
    wv_close(v);
    v->mode = WV_MODE_STORYBOARD;
    v->sbTileW = tileW;
    v->sbTileH = tileH;
    v->sbCols = cols;
    v->sbRows = rows;
    v->sbTotalFrames = totalFrames > 0 ? totalFrames : (cols * rows);
    v->durationMs = durationMs > 0 ? durationMs : (unsigned int)v->sbTotalFrames * 2000U;
    v->sbCurFrame = 0;
    v->sbLastStepMs = nowMs;
    v->speed = 1;
    v->playing = 1;
    wv_scopy(v->title, (title && title[0]) ? title : "YouTube Video", sizeof(v->title));
    snprintf(v->codecInfo, sizeof(v->codecInfo), "YouTube Preview (%dx%d, %d frames)",
             tileW, tileH, v->sbTotalFrames);
    wv_scopy(v->status, "Playing YouTube Preview Stream", sizeof(v->status));
    return 1;
}

int wv_storyboard_add_sheet(WEB_VIDEO* v, int sheetIdx, unsigned char* bgra, int w, int h)
{
    if (!v || v->mode != WV_MODE_STORYBOARD || sheetIdx < 0 || sheetIdx >= WV_MAX_SB_SHEETS || !bgra)
        return 0;
    if (v->sheets[sheetIdx].bgra) free(v->sheets[sheetIdx].bgra);
    v->sheets[sheetIdx].bgra = bgra;
    v->sheets[sheetIdx].w = w;
    v->sheets[sheetIdx].h = h;
    if (sheetIdx + 1 > v->sheetCount) v->sheetCount = sheetIdx + 1;
    if (sheetIdx == 0) sb_render_frame(v, 0);
    return 1;
}

int wv_open_demo(WEB_VIDEO* v, const char* title, unsigned int nowMs)
{
    if (!v) return 0;
    wv_close(v);
    v->mode = WV_MODE_DEMO;
    v->playing = 1;
    v->durationMs = 15000U;
    v->posMs = 0;
    v->demoFrame = 0;
    v->playOriginTick = nowMs;
    v->playOriginMs = 0;
    v->lastTickMs = nowMs;
    wv_scopy(v->title, (title && title[0]) ? title : "HTML5 <video> Demo Stream", sizeof(v->title));
    wv_scopy(v->codecInfo, "HTML5 Video 320x180 30fps (Built-in)", sizeof(v->codecInfo));
    wv_scopy(v->status, "Playing HTML5 <video> Demo", sizeof(v->status));
    demo_render_frame(v, 0);
    return 1;
}

void wv_set_refresh_fn(WEB_VIDEO* v, WV_REFRESH_FN fn)
{
    if (!v) return;
    v->ytRefreshFn = fn;
    v->ytRefreshTried = 0;
}

void wv_play(WEB_VIDEO* v, unsigned int nowMs)
{
    if (!v || v->mode == WV_MODE_NONE) return;
    v->pfCooldownUntilMs = 0;
    v->pfLastFailed = 0;
    v->pfFailCount = 0;
    v->pfPermanentErr = 0;
    v->pfRefreshDone = 0;
    v->ytRefreshTried = 0;
    if (v->mode == WV_MODE_YT_STREAM)
    {
        if (v->ytVSampleIdx >= v->ytVSampleCount && v->ytVNextSegIdx >= v->ytVSegCount)
            yt_seek_internal(v, 0, nowMs);
        else if (v->ytVSampleIdx >= v->ytVSampleCount && v->ytVNextSegIdx < v->ytVSegCount && yt_ring_count(&v->vRing) == 0)
        {
            v->ytBuffering = 1;
            yt_maybe_start_prefetch(v, nowMs);
        }
    }
    else if (v->mode == WV_MODE_MP4 && v->vIndex >= mp4_count(v, 0))
        mp4_seek_internal(v, 0);
    v->playing = 1;
    v->playOriginTick = nowMs;
    v->playOriginMs = v->posMs;
    v->sbLastStepMs = nowMs;
    v->lastTickMs = nowMs;
}

void wv_pause(WEB_VIDEO* v)
{
    if (!v || v->mode == WV_MODE_NONE) return;
    v->playing = 0;
    if (v->waveOut) waveOutReset(v->waveOut);
    wv_scopy(v->status, "Paused", sizeof(v->status));
}

void wv_toggle_play(WEB_VIDEO* v, unsigned int nowMs)
{
    if (!v || v->mode == WV_MODE_NONE) return;
    if (v->playing) wv_pause(v);
    else { wv_play(v, nowMs); wv_scopy(v->status, "Playing", sizeof(v->status)); }
}

void wv_stop(WEB_VIDEO* v, unsigned int nowMs)
{
    if (!v || v->mode == WV_MODE_NONE) return;
    v->playing = 0;
    wv_seek_ms(v, 0, nowMs);
    wv_scopy(v->status, "Stopped", sizeof(v->status));
}

void wv_seek_ms(WEB_VIDEO* v, unsigned int targetMs, unsigned int nowMs)
{
    if (!v || v->mode == WV_MODE_NONE) return;
    if (v->waveOut) waveOutReset(v->waveOut);
    if (v->durationMs > 0 && targetMs > v->durationMs) targetMs = v->durationMs;

    if (v->mode == WV_MODE_YT_STREAM)
    {
        yt_seek_internal(v, targetMs, nowMs);
    }
    else if (v->mode == WV_MODE_MP4)
    {
        mp4_seek_internal(v, targetMs);
        v->playOriginTick = nowMs;
        v->playOriginMs = v->posMs;
    }
    else if (v->mode == WV_MODE_STORYBOARD)
    {
        int perSheet = v->sbCols * v->sbRows;
        int maxAvail = v->sheetCount * perSheet;
        if (v->sbTotalFrames > 0 && v->sbTotalFrames < maxAvail) maxAvail = v->sbTotalFrames;
        if (maxAvail > 0)
        {
            int fi = (v->durationMs > 0)
                ? (int)((uint64_t)targetMs * (uint64_t)(maxAvail - 1) / (uint64_t)v->durationMs)
                : 0;
            sb_render_frame(v, fi);
        }
        v->sbLastStepMs = nowMs;
    }
    else if (v->mode == WV_MODE_DEMO)
    {
        v->posMs = targetMs % 15000U;
        v->demoFrame = v->posMs / 33U;
        demo_render_frame(v, v->demoFrame);
        v->playOriginTick = nowMs;
        v->playOriginMs = v->posMs;
    }
}

void wv_seek_rel(WEB_VIDEO* v, int deltaMs, unsigned int nowMs)
{
    if (!v || v->mode == WV_MODE_NONE) return;
    if (v->mode == WV_MODE_STORYBOARD)
    {
        int step = (deltaMs > 0) ? 1 : -1;
        if (deltaMs >= 10000 || deltaMs <= -10000) step *= 5;
        int perSheet = v->sbCols * v->sbRows;
        int maxAvail = v->sheetCount * perSheet;
        if (v->sbTotalFrames > 0 && v->sbTotalFrames < maxAvail) maxAvail = v->sbTotalFrames;
        if (maxAvail > 0)
        {
            int nf = v->sbCurFrame + step;
            if (nf < 0) nf = 0;
            if (nf >= maxAvail) nf = maxAvail - 1;
            sb_render_frame(v, nf);
        }
        v->sbLastStepMs = nowMs;
        return;
    }
    int tgt = (int)v->posMs + deltaMs;
    if (tgt < 0) tgt = 0;
    wv_seek_ms(v, (unsigned int)tgt, nowMs);
}

void wv_toggle_mute(WEB_VIDEO* v)
{
    if (!v) return;
    v->muted = !v->muted;
}

void wv_cycle_speed(WEB_VIDEO* v)
{
    if (!v) return;
    if (v->speed == 1) v->speed = 2;
    else if (v->speed == 2) v->speed = 4;
    else v->speed = 1;
}

int wv_tick(WEB_VIDEO* v, unsigned int nowMs)
{
    if (!v || !v->playing || v->mode == WV_MODE_NONE) return 0;

    if (v->mode == WV_MODE_YT_STREAM)
    {
        /* Surface any background worker status safely on UI thread */
        if (v->pfHasStatus)
        {
            v->pfHasStatus = 0;
            if (yt_ring_count(&v->vRing) == 0) wv_notify(v, v->pfStatusMsg);
        }
        /* Play what is here before stopping */
        if (v->pfPermanentErr && yt_ring_count(&v->vRing) == 0 && v->ytVSampleIdx >= v->ytVSampleCount)
        {
            extern int yt_get_last_http_status(void);
            char stopMsg[160];
            snprintf(stopMsg, sizeof(stopMsg),
                     "Stopped at %u:%02u (HTTP=%d, seg=%d/%d)",
                     (v->posMs / 1000U) / 60U, (v->posMs / 1000U) % 60U,
                     yt_get_last_http_status(), v->ytVNextSegIdx, v->ytVSegCount);
            v->playing = 0;
            v->ytBuffering = 0;
            if (v->waveOut) waveOutReset(v->waveOut);
            wv_notify(v, stopMsg);
            return 1;
        }

        /* Reset clock origin right after any segment buffer stall so zero frames are skipped */
        if (v->ytJustBuffered)
        {
            v->playOriginTick = nowMs;
            v->playOriginMs = v->posMs;
            v->ytJustBuffered = 0;
        }

        unsigned int elapsed = (nowMs - v->playOriginTick) * (unsigned int)(v->speed > 0 ? v->speed : 1);
        unsigned int targetMs = v->playOriginMs + elapsed;
        unsigned int frameStep = (v->ytFps > 0 && v->ytFps <= 60) ? (1000U / (unsigned int)v->ytFps + 8U) : 45U;
        if (targetMs > v->posMs + 280U)
        {
            v->playOriginTick = nowMs;
            v->playOriginMs = v->posMs;
            targetMs = v->posMs + frameStep;
        }
        int updated = 0;

        /* Kick off background prefetch of next video/audio segment while current one plays */
        yt_maybe_start_prefetch(v, nowMs);

        /* Pump AAC audio frames ahead (up to 500ms) so HDA DMA ring never underruns between H.264 frames */
        if (!v->ytBuffering && v->ytHasAudio && !v->muted && v->speed == 1)
        {
            unsigned int audioTargetMs = v->posMs + 500U;
            for (int k = 0; k < 20; k++)
            {
                if (v->ytASampleIdx >= v->ytASampleCount)
                {
                    if (yt_ring_count(&v->aRing) > 0)
                    {
                        yt_ring_take(v, &v->aRing, &v->ytABuf, &v->ytABufLen, &v->ytASamples, &v->ytASampleCount,
                                     &v->ytASampleCap, &v->ytASampleIdx, &v->ytANextSegIdx);
                    }
                    else
                    {
                        /* Wait asynchronously for background audio fetch without blocking UI */
                        break;
                    }
                }
                FMP4_SAMPLE as = v->ytASamples[v->ytASampleIdx];
                if (as.timeMs > audioTargetMs) break;
                aac_play_raw_frame(v, v->ytABuf + as.offset, as.size);
                v->ytASampleIdx++;
            }
        }

        /* Decode up to 5 video samples per tick; hold only latest popped Edge264Frame so B-frames never drop UI updates! */
        Edge264Frame bestFr;
        int hasBestFr = 0;
        for (int k = 0; k < 5; k++)
        {
            if (v->ytVSampleIdx >= v->ytVSampleCount)
            {
                if (yt_ring_count(&v->vRing) > 0)
                {
                    yt_ring_take(v, &v->vRing, &v->ytVBuf, &v->ytVBufLen, &v->ytVSamples, &v->ytVSampleCount,
                                 &v->ytVSampleCap, &v->ytVSampleIdx, &v->ytVNextSegIdx);

                    if (v->ytBuffering)
                    {
                        v->ytBuffering = 0;
                        v->playOriginTick = nowMs;
                        v->playOriginMs = v->posMs;
                        targetMs = v->posMs + frameStep;
                        wv_notify(v, "Playing YouTube Live H.264 Stream");
                    }
                    yt_maybe_start_prefetch(v, nowMs);
                }
                else if (v->ytVNextSegIdx >= v->ytVSegCount)
                {
                    /* End of video */
                    if (hasBestFr)
                    {
                        edge264_frame_to_bgra(v, &bestFr);
                        edge264_return_frame(v->e264, bestFr.return_arg);
                        hasBestFr = 0;
                    }
                    v->playing = 0;
                    v->ytBuffering = 0;
                    if (v->waveOut) waveOutReset(v->waveOut);
                    wv_scopy(v->status, "Finished YouTube Video (Click Play to replay)", sizeof(v->status));
                    return 1;
                }
                else
                {
                    /* Wait cleanly on background prefetch without EVER stalling UI thread or looping audio! */
                    if (!v->ytBuffering)
                    {
                        v->ytBuffering = 1;
                        if (v->waveOut) waveOutReset(v->waveOut);
                        char bmsg[128];
                        snprintf(bmsg, sizeof(bmsg), "YouTube: buffering %dp stream (%d/%d)...",
                                 v->ytHeight, v->ytVNextSegIdx + 1, v->ytVSegCount);
                        wv_notify(v, bmsg);
                    }
                    v->ytJustBuffered = 1;
                    yt_maybe_start_prefetch(v, nowMs);
                    break;
                }
            }

            FMP4_SAMPLE vs = v->ytVSamples[v->ytVSampleIdx];
            if (vs.timeMs > targetMs) break;

            unsigned int tDec0 = wv_now_ms();
            e264_decode_avcc_sample_hold(v, v->ytVBuf + vs.offset, vs.size,
                                         v->ytVNalLenSize, &bestFr, &hasBestFr);
            v->perfDecMs = wv_now_ms() - tDec0;
            v->posMs = vs.timeMs;
            v->ytVSampleIdx++;
        }

        if (hasBestFr)
        {
            unsigned int tYuv0 = wv_now_ms();
            edge264_frame_to_bgra(v, &bestFr);
            v->perfYuvMs = wv_now_ms() - tYuv0;
            edge264_return_frame(v->e264, bestFr.return_arg);
            v->perfFrameCnt++;
            if (v->perfWinStartMs == 0) v->perfWinStartMs = nowMs;
            else if (nowMs - v->perfWinStartMs >= 1000U)
            {
                v->perfFps = (v->perfFrameCnt * 1000U) / (nowMs - v->perfWinStartMs);
                v->perfFrameCnt = 0;
                v->perfWinStartMs = nowMs;
            }
            updated = 1;
        }

        return updated;
    }

    if (v->mode == WV_MODE_MP4)
    {
        unsigned int elapsed = (nowMs - v->playOriginTick) * (unsigned int)(v->speed > 0 ? v->speed : 1);
        unsigned int targetMs = v->playOriginMs + elapsed;
        if (targetMs > v->posMs + 280U)
        {
            v->playOriginTick = nowMs;
            v->playOriginMs = v->posMs;
            targetMs = v->posMs + 45U;
        }
        int updated = 0;
        unsigned int totalV = mp4_count(v, 0);
        unsigned int prefix = v->demux.track[v->videoTrack].CodecDescription.avc1.lengthSizeMinusOne + 1U;

        unsigned int totalA = mp4_count(v, 1);
        if (v->speed == 1)
        {
            unsigned int audioTargetMs = v->posMs + 500U;
            for (int k = 0; k < 20 && v->aIndex < totalA; k++)
            {
                MP4_SAMPLE as = mp4_sample_at(v, 1, v->aIndex, NULL);
                if (as.timeMs > audioTargetMs) break;
                aac_play_raw_frame(v, v->mp4Data + as.offset, as.size);
                v->aIndex++;
            }
        }

        Edge264Frame bestFr;
        int hasBestFr = 0;
        for (int k = 0; k < 4 && v->vIndex < totalV; k++)
        {
            MP4_SAMPLE vs = mp4_sample_at(v, 0, v->vIndex, NULL);
            if (vs.timeMs > targetMs) break;
            e264_decode_avcc_sample_hold(v, v->mp4Data + vs.offset, vs.size, prefix, &bestFr, &hasBestFr);
            v->posMs = vs.timeMs;
            v->vIndex++;
        }
        if (hasBestFr)
        {
            edge264_frame_to_bgra(v, &bestFr);
            edge264_return_frame(v->e264, bestFr.return_arg);
            updated = 1;
        }

        if (v->vIndex >= totalV)
        {
            v->playing = 0;
            if (v->waveOut) waveOutReset(v->waveOut);
            wv_scopy(v->status, "Finished MP4 (Click Play to replay)", sizeof(v->status));
            return 1;
        }
        return updated;
    }

    if (v->mode == WV_MODE_STORYBOARD)
    {
        unsigned int subInterval = (v->speed == 4) ? 55U : (v->speed == 2 ? 95U : 150U);
        if (nowMs - v->sbLastStepMs < subInterval) return 0;
        v->sbLastStepMs = nowMs;

        int perSheet = v->sbCols * v->sbRows;
        int maxAvail = v->sheetCount * perSheet;
        if (v->sbTotalFrames > 0 && v->sbTotalFrames < maxAvail) maxAvail = v->sbTotalFrames;
        if (maxAvail <= 0) return 0;

        int nextBlend = v->sbBlendStep + 1;
        int nextF = v->sbCurFrame;
        if (nextBlend >= 4)
        {
            nextBlend = 0;
            nextF = (v->sbCurFrame + 1) % maxAvail;
        }
        return sb_render_frame_blend(v, nextF, nextBlend);
    }

    if (v->mode == WV_MODE_DEMO)
    {
        if (nowMs - v->lastTickMs < 33U) return 0;
        v->lastTickMs = nowMs;
        v->demoFrame = (v->demoFrame + 1U) % 450U;
        v->posMs = v->demoFrame * 33U;
        demo_render_frame(v, v->demoFrame);
        return 1;
    }

    return 0;
}

int                  wv_mode(const WEB_VIDEO* v)       { return v ? v->mode : WV_MODE_NONE; }
int                  wv_is_playing(const WEB_VIDEO* v) { return v ? v->playing : 0; }
int                  wv_is_muted(const WEB_VIDEO* v)   { return v ? v->muted : 0; }
int                  wv_speed(const WEB_VIDEO* v)      { return v ? v->speed : 1; }
unsigned int         wv_pos_ms(const WEB_VIDEO* v)     { return v ? v->posMs : 0; }
unsigned int         wv_duration_ms(const WEB_VIDEO* v){ return v ? v->durationMs : 0; }
int                  wv_sb_frame_index(const WEB_VIDEO* v) { return v ? v->sbCurFrame : 0; }
int                  wv_sb_frame_total(const WEB_VIDEO* v) { return v ? v->sbTotalFrames : 0; }
int                  wv_sb_sheet_count(const WEB_VIDEO* v) { return v ? v->sheetCount : 0; }
const char*          wv_title(const WEB_VIDEO* v)      { return v ? v->title : ""; }
const char*          wv_status(const WEB_VIDEO* v)     { return v ? v->status : ""; }
const char*          wv_codec_info(const WEB_VIDEO* v) { return v ? v->codecInfo : ""; }
void                 wv_get_perf(const WEB_VIDEO* v, unsigned int* outFps, unsigned int* outDecMs, unsigned int* outYuvMs)
{
    if (outFps)   *outFps   = v ? v->perfFps : 0;
    if (outDecMs) *outDecMs = v ? v->perfDecMs : 0;
    if (outYuvMs) *outYuvMs = v ? v->perfYuvMs : 0;
}

/* Read ahead and measured download speed of a YouTube stream */
void                 wv_get_net(const WEB_VIDEO* v, unsigned int* outAheadMs, unsigned int* outKbps)
{
    int yt = v && v->mode == WV_MODE_YT_STREAM;
    if (outAheadMs) *outAheadMs = yt ? yt_ahead_ms(v, &v->vRing, v->ytVSegs, v->ytVSegCount, v->ytVNextSegIdx) : 0;
    if (outKbps)    *outKbps    = yt ? v->netKbps : 0;
}

const unsigned char* wv_frame_bgra(const WEB_VIDEO* v, int* outW, int* outH)
{
    if (!v || !v->frameBgra || v->frameW <= 0 || v->frameH <= 0)
    {
        if (outW) *outW = 0;
        if (outH) *outH = 0;
        return NULL;
    }
    if (outW) *outW = v->frameW;
    if (outH) *outH = v->frameH;
    return v->frameBgra;
}
