/*
 * yt_decipher.c - Standalone YouTube Cipher (QuickJS) & SABR/UMP Parser
 */

#include "yt_decipher.h"

#ifndef YT_NATIVE_TEST
#include "js_engine.h"
#include "QuickJS/compat/stdlib.h"
#include "QuickJS/compat/string.h"
#include "QuickJS/compat/stdio.h"
#else
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#endif

/* ============================================================================
 * 1. Google UMP (Unified Media Protocol) Varint Parser for YouTube SABR
 * ============================================================================ */

int yt_ump_read_varint(const yt_u8* buf, yt_u32 len, yt_u32* pos, yt_u64* outVal)
{
    if (!buf || !pos || !outVal || *pos >= len) return 0;
    yt_u32 p = *pos;
    yt_u8 b0 = buf[p];

    if (b0 < 0x80U)
    {
        *outVal = (yt_u64)b0;
        *pos = p + 1;
        return 1;
    }
    if (b0 < 0xC0U)
    {
        if (p + 2 > len) return 0;
        *outVal = (yt_u64)(b0 & 0x3FU) | ((yt_u64)buf[p + 1] << 6);
        *pos = p + 2;
        return 2;
    }
    if (b0 < 0xE0U)
    {
        if (p + 3 > len) return 0;
        *outVal = (yt_u64)(b0 & 0x1FU) | ((yt_u64)buf[p + 1] << 5) | ((yt_u64)buf[p + 2] << 13);
        *pos = p + 3;
        return 3;
    }
    if (b0 < 0xF0U)
    {
        if (p + 4 > len) return 0;
        *outVal = (yt_u64)(b0 & 0x0FU) | ((yt_u64)buf[p + 1] << 4)
                | ((yt_u64)buf[p + 2] << 12) | ((yt_u64)buf[p + 3] << 20);
        *pos = p + 4;
        return 4;
    }
    if (p + 5 > len) return 0;
    *outVal = (yt_u64)buf[p + 1] | ((yt_u64)buf[p + 2] << 8)
            | ((yt_u64)buf[p + 3] << 16) | ((yt_u64)buf[p + 4] << 24);
    *pos = p + 5;
    return 5;
}

int yt_ump_parse_buffer(const yt_u8* buf, yt_u32 len, YT_UMP_PART_CB cb, void* ctx)
{
    if (!buf || len == 0 || !cb) return 0;
    yt_u32 pos = 0;
    int count = 0;
    while (pos < len)
    {
        yt_u64 ptype = 0, psize = 0;
        if (!yt_ump_read_varint(buf, len, &pos, &ptype)) break;
        if (!yt_ump_read_varint(buf, len, &pos, &psize)) break;
        if (psize > (yt_u64)(len - pos)) break;

        YT_UMP_PART part;
        part.partType = (yt_u32)ptype;
        part.partSize = (yt_u32)psize;
        part.payload  = buf + pos;
        pos += (yt_u32)psize;
        count++;
        if (!cb(ctx, &part)) break;
    }
    return count;
}

typedef struct {
    yt_u8* buf;
    yt_u32 len;
    yt_u32 cap;
    yt_u32 protStatus;
} UMP_ACCUM;

static int ump_media_cb(void* ctx, const YT_UMP_PART* part)
{
    UMP_ACCUM* a = (UMP_ACCUM*)ctx;
    if (part->partType == YT_UMP_MEDIA && part->partSize > 1)
    {
        /* First byte of YT_UMP_MEDIA payload is header_id */
        const yt_u8* data = part->payload + 1;
        yt_u32 sz = part->partSize - 1;
        if (a->len + sz > a->cap)
        {
            yt_u32 ncap = (a->cap == 0) ? 65536U : a->cap * 2U;
            while (ncap < a->len + sz) ncap *= 2U;
            if (ncap > 16U * 1024U * 1024U) return 0;
            yt_u8* nb = (yt_u8*)realloc(a->buf, ncap);
            if (!nb) return 0;
            a->buf = nb;
            a->cap = ncap;
        }
        memcpy(a->buf + a->len, data, sz);
        a->len += sz;
    }
    else if (part->partType == YT_UMP_STREAM_PROTECTION_STATUS && part->partSize >= 2)
    {
        /* Protobuf field 1 (varint status): 0x08 <status> */
        if (part->payload[0] == 0x08U)
            a->protStatus = (yt_u32)part->payload[1];
    }
    return 1;
}

int yt_ump_extract_media(const yt_u8* buf, yt_u32 len,
                         yt_u8** outBuf, yt_u32* outLen,
                         yt_u32* outProtectionStatus)
{
    if (!outBuf || !outLen) return 0;
    *outBuf = 0;
    *outLen = 0;
    if (outProtectionStatus) *outProtectionStatus = 0;

    UMP_ACCUM acc;
    memset(&acc, 0, sizeof(acc));
    yt_ump_parse_buffer(buf, len, ump_media_cb, &acc);
    if (outProtectionStatus) *outProtectionStatus = acc.protStatus;
    if (acc.buf && acc.len > 0)
    {
        *outBuf = acc.buf;
        *outLen = acc.len;
        return 1;
    }
    if (acc.buf) free(acc.buf);
    return 0;
}

/* ============================================================================
 * 2. QuickJS-backed Cipher Transform & URL Param Helper
 * ============================================================================ */

static int qd_hex(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void qd_url_decode(const char* src, char* dst, int cap)
{
    int o = 0;
    for (int i = 0; src && src[i] && o < cap - 1; i++)
    {
        if (src[i] == '+') dst[o++] = ' ';
        else if (src[i] == '%' && src[i + 1] && src[i + 2])
        {
            int h1 = qd_hex(src[i + 1]), h2 = qd_hex(src[i + 2]);
            if (h1 >= 0 && h2 >= 0) { dst[o++] = (char)((h1 << 4) | h2); i += 2; }
            else dst[o++] = src[i];
        }
        else dst[o++] = src[i];
    }
    dst[o] = '\0';
}

int yt_url_set_param(char* url, int cap, const char* key, const char* val)
{
    if (!url || !key || !val || cap <= 0) return 0;
    char needle[48];
    int klen = (int)strlen(key);
    if (klen + 2 >= (int)sizeof(needle)) return 0;
    needle[0] = '&'; memcpy(needle + 1, key, (size_t)klen); needle[klen + 1] = '='; needle[klen + 2] = '\0';

    char* hit = strstr(url, needle);
    if (!hit)
    {
        needle[0] = '?';
        hit = strstr(url, needle);
    }
    if (hit)
    {
        char* vstart = hit + klen + 2;
        char* vend = strchr(vstart, '&');
        char tail[512];
        tail[0] = '\0';
        if (vend)
        {
            int tl = (int)strlen(vend);
            if (tl >= (int)sizeof(tail)) tl = (int)sizeof(tail) - 1;
            memcpy(tail, vend, (size_t)tl);
            tail[tl] = '\0';
        }
        int prefixLen = (int)(vstart - url);
        snprintf(url + prefixLen, (size_t)(cap - prefixLen), "%s%s", val, tail);
        return 1;
    }

    int len = (int)strlen(url);
    int need = klen + (int)strlen(val) + 3;
    if (len + need >= cap) return 0;
    snprintf(url + len, (size_t)(cap - len), "%c%s=%s", strchr(url, '?') ? '&' : '?', key, val);
    return 1;
}

int yt_js_run_transform(const char* jsHelperCode, const char* fnName,
                        const char* input, char* outBuf, int outCap)
{
#ifdef YT_NATIVE_TEST
    (void)jsHelperCode; (void)fnName; (void)input; (void)outBuf; (void)outCap;
    return 0;
#else
    if (!jsHelperCode || !jsHelperCode[0] || !fnName || !fnName[0] || !input || !outBuf || outCap <= 0)
        return 0;
    outBuf[0] = '\0';
    JS_ENGINE* js = js_create(0);
    if (!js) return 0;
    int ok = 0;
    if (js_eval(js, jsHelperCode, -1, 0, 0))
    {
        char call[512];
        snprintf(call, sizeof(call), "%s(\"%s\")", fnName, input);
        ok = js_eval(js, call, -1, outBuf, outCap) && (outBuf[0] != '\0');
    }
    js_destroy(js);
    return ok;
#endif
}

int yt_decode_signature_cipher(const char* cipherStr, const char* jsSigHelper,
                               const char* jsSigFn, char* outUrl, int outCap)
{
    if (!cipherStr || !outUrl || outCap < 32) return 0;
    outUrl[0] = '\0';
    char sRaw[256], spRaw[32], uRaw[2048];
    sRaw[0] = spRaw[0] = uRaw[0] = '\0';

    const char* p = cipherStr;
    while (*p)
    {
        const char* eq = strchr(p, '=');
        if (!eq) break;
        const char* amp = strchr(eq + 1, '&');
        int kl = (int)(eq - p);
        int vl = amp ? (int)(amp - (eq + 1)) : (int)strlen(eq + 1);
        if (kl == 1 && p[0] == 's' && vl < (int)sizeof(sRaw))
        {
            memcpy(sRaw, eq + 1, (size_t)vl); sRaw[vl] = '\0';
        }
        else if (kl == 2 && p[0] == 's' && p[1] == 'p' && vl < (int)sizeof(spRaw))
        {
            memcpy(spRaw, eq + 1, (size_t)vl); spRaw[vl] = '\0';
        }
        else if (kl == 3 && memcmp(p, "url", 3) == 0 && vl < (int)sizeof(uRaw))
        {
            memcpy(uRaw, eq + 1, (size_t)vl); uRaw[vl] = '\0';
        }
        if (!amp) break;
        p = amp + 1;
    }

    if (!uRaw[0]) return 0;
    char sDec[256], spDec[32];
    qd_url_decode(uRaw, outUrl, outCap);
    qd_url_decode(sRaw, sDec, (int)sizeof(sDec));
    if (spRaw[0]) qd_url_decode(spRaw, spDec, (int)sizeof(spDec));
    else { spDec[0] = 's'; spDec[1] = 'i'; spDec[2] = 'g'; spDec[3] = '\0'; }

    if (sDec[0])
    {
        char sigOut[256];
        if (jsSigHelper && jsSigFn && yt_js_run_transform(jsSigHelper, jsSigFn, sDec, sigOut, (int)sizeof(sigOut)))
            yt_url_set_param(outUrl, outCap, spDec, sigOut);
        else
            return 0;
    }
    return (outUrl[0] != '\0');
}

/* ============================================================================
 * 3. YouTube player base.js URL & Signature Decipher Helper Extractor
 * ============================================================================ */

static int qd_is_ident_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '$';
}

int yt_extract_basejs_url(const char* html, int htmlLen, char* outUrl, int outCap)
{
    if (!html || htmlLen <= 0 || !outUrl || outCap < 32) return 0;
    outUrl[0] = '\0';
    const char* p = strstr(html, "\"jsUrl\":\"");
    if (p && p < html + htmlLen) p += 9;
    else
    {
        p = strstr(html, "/s/player/");
        if (!p || p >= html + htmlLen) return 0;
    }
    int o = 0;
    if (p[0] == '/' && p[1] == 's' && p[2] == '/')
    {
        const char* pref = "https://www.youtube.com";
        for (int i = 0; pref[i] && o < outCap - 1; i++) outUrl[o++] = pref[i];
    }
    while (*p && *p != '"' && *p != '\'' && *p != '\\' && o < outCap - 1)
        outUrl[o++] = *p++;
    outUrl[o] = '\0';
    return (strstr(outUrl, "base.js") != 0);
}

static int qd_copy_brace_block(const char* start, const char* end, char* out, int cap)
{
    int depth = 0, i = 0, started = 0;
    const char* p = start;
    while (p < end && i < cap - 1)
    {
        char c = *p++;
        out[i++] = c;
        if (c == '{') { depth++; started = 1; }
        else if (c == '}') { depth--; if (started && depth == 0) { out[i] = '\0'; return i; } }
    }
    return 0;
}

int yt_extract_sig_helper(const char* baseJs, int jsLen,
                          char* outJs, int outCap, char* outFn, int fnCap)
{
    if (!baseJs || jsLen <= 0 || !outJs || outCap < 512 || !outFn || fnCap < 16) return 0;
    outJs[0] = '\0';
    outFn[0] = '\0';
    const char* end = baseJs + jsLen;

    /* Locate classic sig decipher body containing a=a.split("") ... return a.join("") */
    const char* p = baseJs;
    const char* fnBody = 0;
    while (p < end)
    {
        const char* hit = strstr(p, "=function(a){a=a.split(\"\");");
        if (!hit || hit >= end) break;
        const char* join = strstr(hit, "return a.join(\"\")}");
        if (join && join < end && (join - hit) < 1200)
        {
            fnBody = hit;
            break;
        }
        p = hit + 16;
    }
    if (!fnBody) return 0;

    /* Extract function name immediately before =function(a) */
    const char* ns = fnBody;
    while (ns > baseJs && qd_is_ident_char(*(ns - 1))) ns--;
    int flen = (int)(fnBody - ns);
    if (flen <= 0 || flen >= fnCap) return 0;
    memcpy(outFn, ns, (size_t)flen);
    outFn[flen] = '\0';

    char fnSnippet[1536];
    int fnLen = qd_copy_brace_block(fnBody + 1, end, fnSnippet, (int)sizeof(fnSnippet));
    if (fnLen <= 0) return 0;

    /* Extract helper object name referenced right after a=a.split(""); e.g. "Ab.cd(a,3)" */
    const char* callSite = fnBody + 26;
    const char* hs = callSite;
    while (hs < end && *hs == ' ') hs++;
    const char* he = hs;
    while (he < end && qd_is_ident_char(*he)) he++;
    int hlen = (int)(he - hs);
    char helperDef[2048];
    helperDef[0] = '\0';
    if (hlen > 0 && hlen < 32 && he < end && *he == '.')
    {
        char objPat[48];
        snprintf(objPat, sizeof(objPat), "var %.*s={", hlen, hs);
        const char* oh = strstr(baseJs, objPat);
        if (oh && oh < end)
        {
            char blk[1900];
            if (qd_copy_brace_block(oh + 4 + hlen + 1, end, blk, (int)sizeof(blk)) > 0)
                snprintf(helperDef, sizeof(helperDef), "var %.*s=%s;", hlen, hs, blk);
        }
    }

    snprintf(outJs, (size_t)outCap, "%s var %s=%s;", helperDef, outFn, fnSnippet);
    return (outJs[0] != '\0' && outFn[0] != '\0');
}

/* ============================================================================
 * 4. YouTube SABR (VideoPlaybackAbrRequest) Protobuf Wire Encoder
 * ============================================================================ */

static int pb_put_varint(yt_u8* buf, int cap, int pos, yt_u64 v)
{
    do {
        if (pos >= cap) return -1;
        yt_u8 b = (yt_u8)(v & 0x7FU);
        v >>= 7;
        if (v) b |= 0x80U;
        buf[pos++] = b;
    } while (v);
    return pos;
}

static int pb_put_tag(yt_u8* buf, int cap, int pos, yt_u32 field, yt_u32 wireType)
{
    return pb_put_varint(buf, cap, pos, ((yt_u64)field << 3) | (yt_u64)(wireType & 7U));
}

static int pb_put_bytes(yt_u8* buf, int cap, int pos, yt_u32 field, const yt_u8* data, int len)
{
    if (len < 0) return -1;
    pos = pb_put_tag(buf, cap, pos, field, 2U);
    if (pos < 0) return -1;
    pos = pb_put_varint(buf, cap, pos, (yt_u64)len);
    if (pos < 0 || pos + len > cap) return -1;
    if (len > 0) memcpy(buf + pos, data, (size_t)len);
    return pos + len;
}

static int pb_encode_format_id(yt_u8* buf, int cap, int itag)
{
    int p = 0;
    p = pb_put_tag(buf, cap, p, 1U, 0U);
    if (p < 0) return -1;
    p = pb_put_varint(buf, cap, p, (yt_u64)(itag > 0 ? itag : 0));
    return p;
}

int yt_extract_server_abr_url(const char* json, int jsonLen, char* outUrl, int outCap)
{
    if (!json || jsonLen <= 0 || !outUrl || outCap < 32) return 0;
    outUrl[0] = '\0';
    const char* hit = strstr(json, "\"serverAbrStreamingUrl\":\"");
    if (!hit || hit >= json + jsonLen) return 0;
    const char* p = hit + 25;
    const char* end = json + jsonLen;
    int o = 0;
    while (p < end && *p && *p != '"' && o < outCap - 1)
    {
        if (p[0] == '\\' && p + 5 < end && p[1] == 'u' &&
            p[2] == '0' && p[3] == '0' && p[4] == '2' && p[5] == '6')
        {
            outUrl[o++] = '&';
            p += 6;
        }
        else if (p[0] == '\\' && p + 1 < end && p[1] == '/')
        {
            outUrl[o++] = '/';
            p += 2;
        }
        else
        {
            outUrl[o++] = *p++;
        }
    }
    outUrl[o] = '\0';
    return (o > 16 && strstr(outUrl, "http") == outUrl);
}

int yt_sabr_build_request(yt_u8* outBuf, int outCap,
                          int videoItag, int audioItag,
                          yt_u64 playerTimeMs,
                          const yt_u8* videoPlaybackUstreamerConfig, int cfgLen)
{
    if (!outBuf || outCap < 64) return 0;
    int pos = 0;

    /* Field 1: client_abr_state { field 28: player_time_ms } */
    yt_u8 abrState[32];
    int abrPos = pb_put_tag(abrState, (int)sizeof(abrState), 0, 28U, 0U);
    if (abrPos >= 0) abrPos = pb_put_varint(abrState, (int)sizeof(abrState), abrPos, playerTimeMs);
    if (abrPos > 0)
    {
        pos = pb_put_bytes(outBuf, outCap, pos, 1U, abrState, abrPos);
        if (pos < 0) return 0;
    }

    /* Field 4: selected_format_ids (repeated FormatId) */
    if (videoItag > 0)
    {
        yt_u8 fid[16];
        int flen = pb_encode_format_id(fid, (int)sizeof(fid), videoItag);
        if (flen > 0)
        {
            pos = pb_put_bytes(outBuf, outCap, pos, 4U, fid, flen);
            if (pos < 0) return 0;
        }
    }
    if (audioItag > 0)
    {
        yt_u8 fid[16];
        int flen = pb_encode_format_id(fid, (int)sizeof(fid), audioItag);
        if (flen > 0)
        {
            pos = pb_put_bytes(outBuf, outCap, pos, 4U, fid, flen);
            if (pos < 0) return 0;
        }
    }

    /* Field 5: video_playback_ustreamer_config (opaque bytes from player response) */
    if (videoPlaybackUstreamerConfig && cfgLen > 0)
    {
        pos = pb_put_bytes(outBuf, outCap, pos, 5U, videoPlaybackUstreamerConfig, cfgLen);
        if (pos < 0) return 0;
    }

    return pos;
}
