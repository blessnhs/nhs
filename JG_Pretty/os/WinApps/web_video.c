/*
 * web_video.c - In-Browser MP4 (H.264/AAC) + YouTube Storyboard + Demo Video Engine
 *
 * Compiled with: $(CFLAGS) $(VIDEO_FLAGS)
 * Links against: VideoCodecs/h264bsd, VideoCodecs/helix, msvcrt.lib, winmm.lib
 */

#include "web_video.h"

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define MINIMP4_IMPLEMENTATION
#include "VideoCodecs/minimp4.h"
#include "VideoCodecs/h264bsd/h264bsd_decoder.h"
#include "VideoCodecs/helix/aacdec.h"

/* Runtime support symbols needed by h264bsd, helix, and x86_64 SSE floating point
 * (all memory ops resolve directly to msvcrt.lib for a single unified heap) */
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
#define WV_DLLIMP __declspec(dllimport)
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
WV_DLLIMP int      snprintf(char* buf, size_t cap, const char* fmt, ...);

#define WV_MAX_MP4_BYTES    (16U * 1024U * 1024U)
#define WV_MAX_PACKET       (2U * 1024U * 1024U)
#define WV_MAX_SAMPLES      180000U

typedef struct {
    unsigned char* bgra;
    int            w;
    int            h;
} SB_SHEET;

struct WEB_VIDEO {
    int            mode;
    int            playing;
    int            muted;
    int            speed;      /* 1, 2, or 4 (for storyboard) */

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

    /* MP4 / H.264 / AAC state */
    unsigned char* mp4Data;
    unsigned int   mp4Size;
    MP4D_demux_t   demux;
    int            demuxOpen;
    int            videoTrack;
    int            audioTrack;
    unsigned int   vIndex;
    unsigned int   aIndex;
    storage_t*     h264;
    HAACDecoder    aac;
    WV_HANDLE      waveOut;
    WV_WAVEFORMATEX waveFmt;
    unsigned char* packet;
    unsigned int   packetCap;
    int16_t        pcm[2048];

    /* YouTube Storyboard Cinema state */
    SB_SHEET       sheets[WV_MAX_SB_SHEETS];
    int            sheetCount;
    int            sbTileW;
    int            sbTileH;
    int            sbCols;
    int            sbRows;
    int            sbTotalFrames;
    int            sbCurFrame;
    int            sbBlendStep;    /* 0..3 smooth crossfade sub-frame */
    unsigned int   sbLastStepMs;
    unsigned char* sbTmpTile;      /* raw tile scratch for 2x bilinear upscale */
    unsigned char* sbNextTile;     /* next tile scratch for smooth crossfade */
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

static int ensure_frame_buf(WEB_VIDEO* v, int w, int h)
{
    if (w <= 0 || h <= 0 || w > 1920 || h > 1920) return 0;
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
 * MP4 + H.264 Baseline + AAC-LC Engine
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

static int mp4_load_packet(WEB_VIDEO* v, MP4_SAMPLE s)
{
    if (!s.size || s.size > WV_MAX_PACKET || s.offset + s.size > v->mp4Size) return 0;
    if (s.size + 4U > v->packetCap)
    {
        unsigned char* nb = (unsigned char*)realloc(v->packet, s.size + 4U);
        if (!nb) return 0;
        v->packet = nb;
        v->packetCap = s.size + 4U;
    }
    memcpy(v->packet + 4, v->mp4Data + s.offset, s.size);
    return 1;
}

static int mp4_h264_nal(WEB_VIDEO* v, unsigned char* nal, unsigned int size, unsigned int id, int display)
{
    unsigned int pos = 0, retries = 0;
    while (pos < size)
    {
        u32 consumed = 0;
        u32 res = h264bsdDecode(v->h264, nal + pos, size - pos, id, &consumed);
        if (res >= H264BSD_ERROR || consumed > size - pos) return 0;
        if (res == H264BSD_HDRS_RDY && (h264bsdPicWidth(v->h264) > 120 || h264bsdPicHeight(v->h264) > 120)) return 0;
        if (res == H264BSD_PIC_RDY)
        {
            u32 fid = 0, key = 0, errs = 0;
            u32* pix;
            while ((pix = h264bsdNextOutputPictureBGRA(v->h264, &fid, &key, &errs)) != NULL)
            {
                if (!display) continue;
                u32 crop = 0, left = 0, width = 0, top = 0, height = 0;
                unsigned int stride = h264bsdPicWidth(v->h264) * 16U;
                h264bsdCroppingParams(v->h264, &crop, &left, &width, &top, &height);
                if (!crop) { left = 0; top = 0; width = stride; height = h264bsdPicHeight(v->h264) * 16U; }
                if (ensure_frame_buf(v, (int)width, (int)height))
                {
                    for (unsigned int y = 0; y < height; y++)
                    {
                        memcpy(v->frameBgra + y * width * 4U,
                               pix + (top + y) * stride + left,
                               width * 4U);
                    }
                }
            }
        }
        if (!consumed && ++retries > 3) return 0;
        if (consumed) retries = 0;
        pos += consumed;
    }
    return 1;
}

static int mp4_start_h264(WEB_VIDEO* v)
{
    if (v->h264) { h264bsdShutdown(v->h264); h264bsdFree(v->h264); v->h264 = NULL; }
    v->h264 = h264bsdAlloc();
    if (!v->h264) return 0;
    if (h264bsdInit(v->h264, 1) != H264BSD_RDY)
    {
        h264bsdFree(v->h264);
        v->h264 = NULL;
        return 0;
    }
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
            if (!type && (sz < 2 || ((const unsigned char*)param)[1] != 66))
            {
                wv_scopy(v->status, "H.264 profile requires Baseline (profile 66)", sizeof(v->status));
                return 0;
            }
            unsigned char* nal = (unsigned char*)malloc((size_t)sz + 4U);
            if (!nal) return 0;
            nal[0] = 0; nal[1] = 0; nal[2] = 0; nal[3] = 1;
            memcpy(nal + 4, param, (size_t)sz);
            int ok = mp4_h264_nal(v, nal, (unsigned int)sz + 4U, 0, 0);
            free(nal);
            if (!ok) return 0;
            loaded = 1;
        }
        if (!loaded) return 0;
    }
    return 1;
}

static int mp4_decode_video_sample(WEB_VIDEO* v, MP4_SAMPLE s, int display)
{
    if (!mp4_load_packet(v, s)) return 0;
    unsigned char* data = v->packet + 4;
    unsigned int prefix = v->demux.track[v->videoTrack].CodecDescription.avc1.lengthSizeMinusOne + 1U;
    if (prefix > 4U) return 0;
    unsigned int pos = 0;
    while (pos < s.size)
    {
        if (prefix > s.size - pos) return 0;
        unsigned int amt = 0;
        for (unsigned int i = 0; i < prefix; i++) amt = (amt << 8) | data[pos + i];
        pos += prefix;
        if (!amt || amt > s.size - pos) return 0;
        data[pos - 4] = 0; data[pos - 3] = 0; data[pos - 2] = 0; data[pos - 1] = 1;
        if (!mp4_h264_nal(v, data + pos - 4, amt + 4U, v->vIndex, display)) return 0;
        pos += amt;
    }
    return 1;
}

static int mp4_setup_audio(WEB_VIDEO* v)
{
    static const unsigned int rates[] = { 96000,88200,64000,48000,44100,32000,24000,22050,16000,12000,11025,8000,7350 };
    if (v->audioTrack < 0) return 0;
    MP4D_track_t* tr = &v->demux.track[v->audioTrack];
    if (!tr->dsi || tr->dsi_bytes < 2) return 0;
    unsigned int profile = tr->dsi[0] >> 3;
    unsigned int rateIdx = ((tr->dsi[0] & 7U) << 1) | (tr->dsi[1] >> 7);
    unsigned int chans   = (tr->dsi[1] >> 3) & 15U;
    if (profile != 2 || rateIdx >= 13 || rates[rateIdx] > 48000 || (chans != 1 && chans != 2)) return 0;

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

static void mp4_play_audio_sample(WEB_VIDEO* v, MP4_SAMPLE s)
{
    if (!v->waveOut || !v->aac || v->muted) return;
    if (!mp4_load_packet(v, s)) return;
    unsigned char* data = v->packet + 4;
    int left = (int)s.size;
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
    MP4_SAMPLE vs = mp4_sample_at(v, 0, v->vIndex, NULL);
    mp4_decode_video_sample(v, vs, 1);
    v->posMs = vs.timeMs;
    v->vIndex++;
    if (v->audioTrack >= 0)
        v->aIndex = mp4_lower_bound(v, 1, v->posMs);
}

/* ============================================================================
 * Storyboard Frame Slicer + Fast 2x Bilinear Upscaler + Smooth Crossfade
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

/* Fast integer 2x bilinear upscale (eliminates blocky nearest-neighbor pixels!) */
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

    /* Smooth crossfade between frameIdx and frameIdx+1 when blendStep in 1..3 */
    if (blendStep > 0 && blendStep < 4 && maxAvail > 1)
    {
        int nextIdx = (frameIdx + 1) % maxAvail;
        if (sb_extract_raw_tile(v, nextIdx, v->sbNextTile))
        {
            int w2 = blendStep * 64; /* 64, 128, 192 out of 256 */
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

    /* 2x Bilinear upscale when tile <= 440px wide for crisp smooth HD look */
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

    /* Animated plasma sky + moving grid horizon + bouncing orb */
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
                /* Dynamic aurora waves */
                int wave = ((x + t) ^ (y * 2)) & 63;
                r = 14 + (y * 28) / 116 + (wave >> 2);
                g = 26 + ((x * 48) / W) + (wave >> 1);
                b = 64 + (y * 92) / 116 + ((x + t) & 31);
            }
            else
            {
                /* Moving perspective synth grid */
                int dy = y - 115;
                int gx = ((x - W / 2) * 18) / (dy + 4);
                int gz = (400 / (dy + 2)) + (int)(frame * 2U);
                int grid = ((gx & 15) == 0) || ((gz & 15) == 0);
                r = grid ? 56 : (12 + dy / 3);
                g = grid ? 189 : (18 + dy / 4);
                b = grid ? 248 : (42 + dy / 2);
            }
            /* Glowing bouncing orb */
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
    /* Progress scan bar at bottom of video */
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
    if (v->waveOut) { waveOutReset(v->waveOut); waveOutClose(v->waveOut); v->waveOut = NULL; }
    if (v->aac) { AACFreeDecoder(v->aac); v->aac = NULL; }
    if (v->h264) { h264bsdShutdown(v->h264); h264bsdFree(v->h264); v->h264 = NULL; }
    if (v->demuxOpen) { MP4D_close(&v->demux); v->demuxOpen = 0; }
    if (v->mp4Data) { free(v->mp4Data); v->mp4Data = NULL; v->mp4Size = 0; }
    if (v->packet) { free(v->packet); v->packet = NULL; v->packetCap = 0; }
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
            tr->SampleDescription.video.width <= 1920 && tr->SampleDescription.video.height <= 1920)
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
        char err[160]; wv_scopy(err, v->status[0] ? v->status : "H.264 decoder init failed", sizeof(err));
        wv_close(v);
        wv_scopy(v->status, err, sizeof(v->status));
        return 0;
    }

    MP4D_track_t* vtr = &v->demux.track[v->videoTrack];
    uint64_t units = ((uint64_t)vtr->duration_hi << 32) | vtr->duration_lo;
    v->durationMs = (units <= UINT64_MAX / 1000ULL) ? (unsigned int)(units * 1000ULL / vtr->timescale) : 0;
    if (!v->durationMs && vtr->sample_count > 0)
        v->durationMs = mp4_sample_at(v, 0, vtr->sample_count - 1U, NULL).timeMs + 40U;

    int hasAudio = mp4_setup_audio(v);
    v->mode = WV_MODE_MP4;
    wv_scopy(v->title, (title && title[0]) ? title : "MP4 Video", sizeof(v->title));
    snprintf(v->codecInfo, sizeof(v->codecInfo), "H.264/AVC %ux%u%s",
             (unsigned)vtr->SampleDescription.video.width,
             (unsigned)vtr->SampleDescription.video.height,
             hasAudio ? " + AAC Audio" : " (Video Only)");

    /* Decode first frame immediately */
    mp4_seek_internal(v, 0);
    v->playing = 1;
    v->playOriginTick = nowMs;
    v->playOriginMs = v->posMs;
    wv_scopy(v->status, "Playing H.264 MP4", sizeof(v->status));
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
    snprintf(v->codecInfo, sizeof(v->codecInfo), "YouTube Cinema (%dx%d, %d frames)",
             tileW, tileH, v->sbTotalFrames);
    wv_scopy(v->status, "Playing YouTube Storyboard Stream", sizeof(v->status));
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
    v->durationMs = 15000U; /* 15s looping animation */
    v->posMs = 0;
    v->demoFrame = 0;
    v->playOriginTick = nowMs;
    v->playOriginMs = 0;
    v->lastTickMs = nowMs;
    wv_scopy(v->title, (title && title[0]) ? title : "HTML5 <video> Demo Stream", sizeof(v->title));
    wv_scopy(v->codecInfo, "HTML5 Video 320x180 20fps (Built-in)", sizeof(v->codecInfo));
    wv_scopy(v->status, "Playing HTML5 <video> Demo", sizeof(v->status));
    demo_render_frame(v, 0);
    return 1;
}

void wv_play(WEB_VIDEO* v, unsigned int nowMs)
{
    if (!v || v->mode == WV_MODE_NONE) return;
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
    if (v->durationMs > 0 && targetMs > v->durationMs) targetMs = v->durationMs;

    if (v->mode == WV_MODE_MP4)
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
        v->demoFrame = v->posMs / 50U;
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

    if (v->mode == WV_MODE_MP4)
    {
        unsigned int targetMs = v->playOriginMs + (nowMs - v->playOriginTick);
        int updated = 0;
        unsigned int totalV = mp4_count(v, 0);

        /* Pump up to 3 AAC audio frames ahead of current clock */
        unsigned int totalA = mp4_count(v, 1);
        for (int k = 0; k < 3 && v->aIndex < totalA; k++)
        {
            MP4_SAMPLE as = mp4_sample_at(v, 1, v->aIndex, NULL);
            if (as.timeMs > targetMs + 60U) break;
            mp4_play_audio_sample(v, as);
            v->aIndex++;
        }

        /* Decode up to 2 video frames per tick to stay responsive */
        for (int k = 0; k < 2 && v->vIndex < totalV; k++)
        {
            MP4_SAMPLE vs = mp4_sample_at(v, 0, v->vIndex, NULL);
            if (vs.timeMs > targetMs) break;
            int isLastCatchup = (k == 1 || v->vIndex + 1U >= totalV ||
                                 mp4_sample_at(v, 0, v->vIndex + 1U, NULL).timeMs > targetMs);
            mp4_decode_video_sample(v, vs, isLastCatchup);
            v->posMs = vs.timeMs;
            v->vIndex++;
            if (isLastCatchup) updated = 1;
        }

        if (v->vIndex >= totalV)
        {
            v->playing = 0;
            wv_scopy(v->status, "Finished MP4 (Click Play to replay)", sizeof(v->status));
            return 1;
        }
        return updated;
    }

    if (v->mode == WV_MODE_STORYBOARD)
    {
        /* Smooth 4-step crossfade between storyboard frames (feels fluid & HD!) */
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
