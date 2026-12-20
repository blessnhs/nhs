#ifndef __WINAPPS_YT_DECIPHER_H__
#define __WINAPPS_YT_DECIPHER_H__

/*
 * yt_decipher.h - Standalone YouTube Cipher (QuickJS) & SABR/UMP Parser
 *
 * Provides two modular building blocks for standalone YouTube playback on JG OS:
 *   1. QuickJS-backed `sig` / `n`-parameter deciphering from player base.js
 *   2. UMP (Unified Media Protocol) varint-framed parser used by YouTube SABR
 */

typedef unsigned char  yt_u8;
typedef unsigned int   yt_u32;
typedef unsigned long long yt_u64;

/* UMP Part Types (YouTube SABR) */
#define YT_UMP_MEDIA_HEADER             20
#define YT_UMP_MEDIA                    21
#define YT_UMP_MEDIA_END                22
#define YT_UMP_NEXT_REQUEST_POLICY      35
#define YT_UMP_STREAM_PROTECTION_STATUS 58

typedef struct {
    yt_u32 partType;
    yt_u32 partSize;
    const yt_u8* payload;
} YT_UMP_PART;

/* Decode a Google UMP variable-length integer at buf[pos..len].
 * Returns bytes consumed (>0) on success, 0 if truncated. */
int yt_ump_read_varint(const yt_u8* buf, yt_u32 len, yt_u32* pos, yt_u64* outVal);

/* Iterate over UMP parts in a SABR response buffer.
 * Calls cb(ctx, part) for each complete part; returns number of parts parsed. */
typedef int (*YT_UMP_PART_CB)(void* ctx, const YT_UMP_PART* part);
int yt_ump_parse_buffer(const yt_u8* buf, yt_u32 len, YT_UMP_PART_CB cb, void* ctx);

/* Concatenate all YT_UMP_MEDIA (type 21) payloads (stripping 1-byte header_id)
 * into a malloc'd buffer (*outBuf). Returns 1 if non-empty media extracted. */
int yt_ump_extract_media(const yt_u8* buf, yt_u32 len,
                         yt_u8** outBuf, yt_u32* outLen,
                         yt_u32* outProtectionStatus);

/* Run a JS expression `fnSrc` against `input` using an isolated QuickJS VM.
 * Example: yt_js_run_transform(jsExpr, "abc123", out, sizeof(out)).
 * Returns 1 on success, 0 on failure. */
int yt_js_run_transform(const char* jsHelperCode, const char* fnName,
                        const char* input, char* outBuf, int outCap);

/* Replace or append a query parameter (e.g. "n" or "sig") on a URL string. */
int yt_url_set_param(char* url, int cap, const char* key, const char* val);

/* Extract and decipher a signatureCipher string (e.g. "s=...&sp=sig&url=...")
 * using QuickJS helper code if provided. Returns 1 if a usable URL was written. */
int yt_decode_signature_cipher(const char* cipherStr, const char* jsSigHelper,
                               const char* jsSigFn, char* outUrl, int outCap);

/* Extract player base.js URL path from YouTube watch page HTML. */
int yt_extract_basejs_url(const char* html, int htmlLen, char* outUrl, int outCap);

/* Extract classic signature decipher JS function + helper object from base.js
 * into a standalone runnable snippet for QuickJS. */
int yt_extract_sig_helper(const char* baseJs, int jsLen,
                          char* outJs, int outCap, char* outFn, int fnCap);

/* Extract "serverAbrStreamingUrl" from YouTube player JSON response. */
int yt_extract_server_abr_url(const char* json, int jsonLen, char* outUrl, int outCap);

/* Build a minimal protobuf-encoded VideoPlaybackAbrRequest for YouTube SABR.
 * Returns encoded byte length (>0) on success, 0 on buffer overflow. */
int yt_sabr_build_request(yt_u8* outBuf, int outCap,
                          int videoItag, int audioItag,
                          yt_u64 playerTimeMs,
                          const yt_u8* videoPlaybackUstreamerConfig, int cfgLen);

#endif /* __WINAPPS_YT_DECIPHER_H__ */
