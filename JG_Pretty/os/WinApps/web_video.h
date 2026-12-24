#ifndef __WINAPPS_WEB_VIDEO_H__
#define __WINAPPS_WEB_VIDEO_H__

/*
 * web_video.h - In-Browser Video Engine for JG Mini Web Browser Pro v6.0
 *
 * Supports four playback engines rendered directly inside the browser viewport:
 *   1. WV_MODE_MP4        : Real MP4 demux (minimp4.h) + H.264 Baseline/Main/High (edge264)
 *                           + AAC-LC audio (helix + winmm waveOut)
 *   2. WV_MODE_YT_STREAM  : Real-time 30fps YouTube DASH fMP4 H.264 + AAC-LC streaming
 *                           (HTTP byte-range segment streaming via sidx + moof/mdat)
 *   3. WV_MODE_STORYBOARD : YouTube storyboard JPEG sprite-sheet fallback player
 *   4. WV_MODE_DEMO       : Built-in animated procedural HTML5 <video> test stream
 */

#define WV_MODE_NONE        0
#define WV_MODE_MP4         1
#define WV_MODE_STORYBOARD  2
#define WV_MODE_DEMO        3
#define WV_MODE_YT_STREAM   4

#define WV_MAX_SB_SHEETS    24

typedef struct WEB_VIDEO WEB_VIDEO;

/* Callback supplied by browser to fetch a byte range [rangeStart..rangeEnd] (inclusive)
 * from a stream URL. Must allocate *outBuf with malloc() (caller frees it).
 * Returns 1 on success, 0 on failure. */
typedef int (*WV_FETCH_RANGE_FN)(void* ctx, const char* url,
                                 unsigned long long rangeStart, unsigned long long rangeEnd,
                                 unsigned char** outBuf, unsigned int* outLen);

/* Optional callback to refresh YouTube stream URLs mid-playback (e.g. on HTTP 403 / expiry).
 * Returns 1 if fresh URL(s) were written to outVideoUrl / outAudioUrl. */
typedef int (*WV_REFRESH_FN)(void* ctx, char* outVideoUrl, int vCap, char* outAudioUrl, int aCap);

/* Optional status notification callback for progress text while buffering segments */
typedef void (*WV_STATUS_FN)(void* ctx, const char* msg);

WEB_VIDEO* wv_create(void);
void       wv_destroy(WEB_VIDEO* v);
void       wv_close(WEB_VIDEO* v);
void       wv_set_refresh_fn(WEB_VIDEO* v, WV_REFRESH_FN fn);

/* Open real MP4 (H.264 Baseline/Main/High + optional AAC-LC) from memory buffer.
 * Copies buffer internally so caller may free or keep rawBody independently. */
int wv_open_mp4(WEB_VIDEO* v, const unsigned char* data, unsigned int size,
                const char* title, unsigned int nowMs);

/* Open real-time YouTube DASH fMP4 stream (30fps H.264 Main/High + optional AAC-LC).
 * Fetches init+sidx (~2KB) and first segment (~150KB) immediately so playback starts fast. */
int wv_open_yt_stream(WEB_VIDEO* v, const char* title,
                      const char* videoUrl, unsigned int vIdxEnd, int vWidth, int vHeight, int vFps,
                      const char* audioUrl, unsigned int aIdxEnd,
                      unsigned int durationMs,
                      WV_FETCH_RANGE_FN fetchFn, WV_STATUS_FN statusFn, void* cbCtx,
                      unsigned int nowMs);

/* Open YouTube Storyboard Cinema Player (fallback multi-sheet JPEG sprite grid). */
int wv_open_storyboard(WEB_VIDEO* v, const char* title,
                       int tileW, int tileH, int cols, int rows,
                       int totalFrames, unsigned int durationMs, unsigned int nowMs);

/* Attach decoded 32-bit BGRA sprite sheet (takes ownership of bgra pointer). */
int wv_storyboard_add_sheet(WEB_VIDEO* v, int sheetIdx, unsigned char* bgra, int w, int h);

/* Open built-in animated HTML5 <video> showcase stream. */
int wv_open_demo(WEB_VIDEO* v, const char* title, unsigned int nowMs);

/* Playback controls */
void wv_play(WEB_VIDEO* v, unsigned int nowMs);
void wv_pause(WEB_VIDEO* v);
void wv_toggle_play(WEB_VIDEO* v, unsigned int nowMs);
void wv_stop(WEB_VIDEO* v, unsigned int nowMs);
void wv_seek_ms(WEB_VIDEO* v, unsigned int targetMs, unsigned int nowMs);
void wv_seek_rel(WEB_VIDEO* v, int deltaMs, unsigned int nowMs);
void wv_toggle_mute(WEB_VIDEO* v);
void wv_cycle_speed(WEB_VIDEO* v);

/* Advance playback; returns 1 if frameBgra changed and needs redraw */
int  wv_tick(WEB_VIDEO* v, unsigned int nowMs);

/* State & Frame Accessors */
int                  wv_mode(const WEB_VIDEO* v);
int                  wv_is_playing(const WEB_VIDEO* v);
int                  wv_is_muted(const WEB_VIDEO* v);
int                  wv_speed(const WEB_VIDEO* v);
const unsigned char* wv_frame_bgra(const WEB_VIDEO* v, int* outW, int* outH);
unsigned int         wv_pos_ms(const WEB_VIDEO* v);
unsigned int         wv_duration_ms(const WEB_VIDEO* v);
int                  wv_sb_frame_index(const WEB_VIDEO* v);
int                  wv_sb_frame_total(const WEB_VIDEO* v);
int                  wv_sb_sheet_count(const WEB_VIDEO* v);
const char*          wv_title(const WEB_VIDEO* v);
const char*          wv_status(const WEB_VIDEO* v);
const char*          wv_codec_info(const WEB_VIDEO* v);
void                 wv_get_net(const WEB_VIDEO* v, unsigned int* outAheadMs, unsigned int* outKbps);
void                 wv_get_perf(const WEB_VIDEO* v, unsigned int* outFps, unsigned int* outDecMs, unsigned int* outYuvMs);

#endif /* __WINAPPS_WEB_VIDEO_H__ */
