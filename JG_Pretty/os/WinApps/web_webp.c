/* web_webp.c - WebP pictures for img_decode.c, read with the decoder of libwebp (folder WebP).
 * Of an animated picture the first frame is shown. */
#include <stdlib.h>
#include <string.h>
#include "img_decode.h"
#include "src/webp/decode.h"

static img_u32 le32(const img_u8* p) { return p[0] | (img_u32)p[1] << 8 | (img_u32)p[2] << 16 | (img_u32)p[3] << 24; }
static img_u32 le24(const img_u8* p) { return p[0] | (img_u32)p[1] << 8 | (img_u32)p[2] << 16; }
static void put(img_u8* p, img_u32 v, int n) { while (n--) { *p++ = (img_u8)v; v >>= 8; } }

/* The first frame of an animation as a file of its own. x, y: its place in the picture */
static img_u8* first_frame(const img_u8* d, img_u32 len, size_t* outLen, int* x, int* y)
{
    for (img_u32 pos = 12; pos + 8 <= len; )
    {
        img_u32 n = le32(d + pos + 4);
        if (n > len - pos - 8) return 0;
        if (!memcmp(d + pos, "ANMF", 4) && n > 16)
        {
            const img_u8* f = d + pos + 8; img_u32 body = (n - 16) & ~1U; int alpha = !memcmp(f + 16, "ALPH", 4);
            img_u8* o = (img_u8*)malloc((size_t)body + 32);
            if (!o) return 0;
            memcpy(o, "RIFF", 4); put(o + 4, body + 22, 4); memcpy(o + 8, "WEBPVP8X", 8); put(o + 16, 10, 4);
            put(o + 20, alpha ? 0x10 : 0, 4); memcpy(o + 24, f + 6, 6);         /* width - 1, height - 1 */
            memcpy(o + 30, f + 16, body);
            *x = (int)le24(f) * 2; *y = (int)le24(f + 3) * 2; *outLen = (size_t)body + 30;
            return o;
        }
        pos += 8 + n + (n & 1);
    }
    return 0;
}

int img_webp(const img_u8* data, img_u32 len, int maxDim, int keepAlpha, img_u32 bg, int* outW, int* outH, img_u8** out, int* alpha)
{
    WebPBitstreamFeatures ft; img_u8 *own = 0, *px; const img_u8* src = data; size_t n = len; int w, h, fw, fh, x = 0, y = 0, see = 0;
    if (!img_is_webp(data, len) || WebPGetFeatures(data, len, &ft) != VP8_STATUS_OK) return 0;
    w = ft.width; h = ft.height;
    if (w <= 0 || h <= 0 || w > maxDim || h > maxDim || (unsigned long long)w * (unsigned)h > 40000000ULL) return 0;
    if (ft.has_animation)
    {
        own = first_frame(data, len, &n, &x, &y); src = own;
        if (!own || WebPGetFeatures(own, n, &ft) != VP8_STATUS_OK || x < 0 || y < 0 || ft.width > w - x || ft.height > h - y) { free(own); return 0; }
        see = 1;
    }
    fw = ft.width; fh = ft.height;
    if (!(px = (img_u8*)calloc((size_t)w * (size_t)h, 4))) { free(own); return 0; }
    img_u8* at = px + ((size_t)y * (size_t)w + (size_t)x) * 4; size_t room = ((size_t)w * (size_t)(h - y) - (size_t)x) * 4;
    WebPDecoderConfig cfg;
    int ok = WebPInitDecoderConfig(&cfg);
    if (ok)
    {
        cfg.output.colorspace = ft.has_alpha || see ? MODE_bgrA : MODE_BGRA;
        cfg.output.is_external_memory = 1;
        cfg.output.u.RGBA.rgba = at; cfg.output.u.RGBA.stride = w * 4; cfg.output.u.RGBA.size = room;
        /* premultiplied when there is transparency */
        VP8StatusCode st = WebPDecode(src, n, &cfg);
        ok = st == VP8_STATUS_OK;
        WebPFreeDecBuffer(&cfg.output);
    }
    free(own);
    if (!ok) { free(px); return 0; }
    see = (ft.has_alpha || fw != w || fh != h);
    if (see && !keepAlpha)
    {
        int b = bg >> 16 & 255, g = bg >> 8 & 255, r = bg & 255;
        for (size_t i = 0, e = (size_t)w * (size_t)h; i < e; i++)
        {
            img_u8* p = px + i * 4; int ia = 255 - p[3];
            if (!ia) continue;
            p[0] = (img_u8)(p[0] + b * ia / 255); p[1] = (img_u8)(p[1] + g * ia / 255); p[2] = (img_u8)(p[2] + r * ia / 255); p[3] = 255;
        }
        see = 0;
    }
    if (alpha) *alpha = see;
    *outW = w; *outH = h; *out = px;
    return 1;
}
