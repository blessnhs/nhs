/*
 * img_decode.c - Freestanding Web Image & Compression Decoder for WinApps/webbrowser.exe
 *
 * Implements (zero external dependencies):
 *   1. RFC 1951 DEFLATE Inflate + RFC 1950 zlib + RFC 1952 gzip decompression
 *   2. PNG decoder (Gray, RGB, Palette+tRNS, Gray+Alpha, RGBA; 1/2/4/8/16-bit; all 5 filters + Adam7)
 *   3. Baseline JPEG decoder (SOF0/SOF1, DQT 8/16-bit, DHT + Annex K fallback, DRI, 4:4:4/4:2:2/4:2:0/Gray)
 *   4. GIF87a/89a decoder (LZW 2..12-bit, Global/Local Color Table, transparency, interlace)
 *   5. BMP decoder (8-bit paletted, 24-bit, 32-bit, top-down/bottom-up)
 *   6. Base64 decoder for data:image/...;base64,... URIs
 *   WebP is read by web_webp.c (libwebp) in the programs that set img_webp_decoder.
 */

#include "img_decode.h"

#ifdef IMG_HOST_TEST
#include <stdlib.h>
#include <string.h>
#else
typedef __SIZE_TYPE__ size_t;
#ifdef IMG_OWN_HEAP                 /* the 32-bit d3dx9_33.dll brings these functions itself */
#define DLLIMP
#else
#define DLLIMP __declspec(dllimport)
#endif
DLLIMP void*  malloc(size_t sz);
DLLIMP void*  calloc(size_t n, size_t sz);
DLLIMP void*  realloc(void* p, size_t sz);
DLLIMP void   free(void* p);
DLLIMP void*  memcpy(void* d, const void* s, size_t n);
DLLIMP void*  memset(void* d, int v, size_t n);
DLLIMP int    memcmp(const void* a, const void* b, size_t n);
#endif

static img_u32 rd_be32(const img_u8* p) { return ((img_u32)p[0] << 24) | ((img_u32)p[1] << 16) | ((img_u32)p[2] << 8) | p[3]; }
static img_u16 rd_le16(const img_u8* p) { return (img_u16)(p[0] | ((img_u16)p[1] << 8)); }
static img_u32 rd_le32(const img_u8* p) { return (img_u32)p[0] | ((img_u32)p[1] << 8) | ((img_u32)p[2] << 16) | ((img_u32)p[3] << 24); }

static img_u8 clamp8(int v) { return (v < 0) ? 0 : ((v > 255) ? 255 : (img_u8)v); }

static void blend_bgra(img_u8* dst, img_u8 r, img_u8 g, img_u8 b, img_u8 a, img_u32 bgColorRef)
{
    if (a == 255)
    {
        dst[0] = b; dst[1] = g; dst[2] = r; dst[3] = 255;
    }
    else if (a == 0)
    {
        dst[0] = (img_u8)((bgColorRef >> 16) & 0xFF);
        dst[1] = (img_u8)((bgColorRef >> 8) & 0xFF);
        dst[2] = (img_u8)(bgColorRef & 0xFF);
        dst[3] = 255;
    }
    else
    {
        int br = (int)(bgColorRef & 0xFF);
        int bg = (int)((bgColorRef >> 8) & 0xFF);
        int bb = (int)((bgColorRef >> 16) & 0xFF);
        int ia = 255 - (int)a;
        dst[0] = (img_u8)((b * a + bb * ia) / 255);
        dst[1] = (img_u8)((g * a + bg * ia) / 255);
        dst[2] = (img_u8)((r * a + br * ia) / 255);
        dst[3] = 255;
    }
}

/* ============================================================================
 * 1. RFC 1951 DEFLATE Inflate + zlib + gzip
 * ============================================================================ */
typedef struct {
    const img_u8* src;
    img_u32 srcLen;
    img_u32 bytePos;
    img_u32 bitBuf;
    int     bitCnt;
} BIT_IN;

static img_u32 bi_bits(BIT_IN* b, int n)
{
    while (b->bitCnt < n)
    {
        img_u8 v = (b->bytePos < b->srcLen) ? b->src[b->bytePos++] : 0;
        b->bitBuf |= ((img_u32)v << b->bitCnt);
        b->bitCnt += 8;
    }
    img_u32 r = b->bitBuf & ((1U << n) - 1U);
    b->bitBuf >>= n;
    b->bitCnt -= n;
    return r;
}

static void bi_align(BIT_IN* b) { b->bitBuf = 0; b->bitCnt = 0; }

typedef struct {
    img_u16 count[16];
    img_u16 sym[288];
} INF_HUFF;

static int huff_build(INF_HUFF* h, const img_u8* lens, int n)
{
    img_u16 offs[16];
    memset(h->count, 0, sizeof(h->count));
    for (int i = 0; i < n; i++)
        if (lens[i] < 16) h->count[lens[i]]++;
    h->count[0] = 0;
    img_u16 sum = 0;
    for (int i = 1; i < 16; i++) { offs[i] = sum; sum = (img_u16)(sum + h->count[i]); }
    for (int i = 0; i < n; i++)
        if (lens[i] > 0 && lens[i] < 16)
            h->sym[offs[lens[i]]++] = (img_u16)i;
    return 1;
}

static int huff_decode(BIT_IN* b, const INF_HUFF* h)
{
    int code = 0, first = 0, idx = 0;
    for (int len = 1; len <= 15; len++)
    {
        code |= (int)bi_bits(b, 1);
        int cnt = h->count[len];
        if (code - cnt < first) return h->sym[idx + (code - first)];
        idx += cnt;
        first = (first + cnt) << 1;
        code <<= 1;
    }
    return -1;
}

static int out_ensure(img_u8** buf, img_u32* cap, img_u32 need, img_u32 maxOut)
{
    if (need > maxOut) return 0;
    if (need <= *cap) return 1;
    img_u32 ncap = (*cap == 0) ? 4096 : (*cap * 2);
    while (ncap < need) ncap *= 2;
    if (ncap > maxOut) ncap = maxOut;
    img_u8* nb = (img_u8*)realloc(*buf, ncap);
    if (!nb) return 0;
    *buf = nb; *cap = ncap;
    return 1;
}

int img_inflate_raw(const img_u8* src, img_u32 srcLen, img_u8** outBuf, img_u32* outLen, img_u32 maxOut)
{
    static const img_u16 kLenBase[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
    };
    static const img_u8 kLenExtra[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static const img_u16 kDistBase[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
        1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static const img_u8 kDistExtra[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    static const img_u8 kClOrder[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };

    BIT_IN bi = { src, srcLen, 0, 0, 0 };
    img_u8* out = 0;
    img_u32 cap = 0, pos = 0;

    INF_HUFF* litH = (INF_HUFF*)malloc(sizeof(INF_HUFF));
    INF_HUFF* dstH = (INF_HUFF*)malloc(sizeof(INF_HUFF));
    if (!litH || !dstH) { if (litH) free(litH); if (dstH) free(dstH); return 0; }

    int bfinal = 0, ok = 1;
    while (!bfinal && ok)
    {
        bfinal = (int)bi_bits(&bi, 1);
        int btype = (int)bi_bits(&bi, 2);
        if (btype == 0)
        {
            bi_align(&bi);
            if (bi.bytePos + 4 > bi.srcLen) { ok = 0; break; }
            img_u16 len = rd_le16(bi.src + bi.bytePos); bi.bytePos += 2;
            img_u16 nlen = rd_le16(bi.src + bi.bytePos); bi.bytePos += 2;
            if ((img_u16)(len ^ nlen) != 0xFFFF || bi.bytePos + len > bi.srcLen) { ok = 0; break; }
            if (!out_ensure(&out, &cap, pos + len, maxOut)) { ok = 0; break; }
            memcpy(out + pos, bi.src + bi.bytePos, len);
            bi.bytePos += len; pos += len;
        }
        else if (btype == 1 || btype == 2)
        {
            img_u8 lens[320];
            if (btype == 1)
            {
                for (int i = 0; i <= 143; i++) lens[i] = 8;
                for (int i = 144; i <= 255; i++) lens[i] = 9;
                for (int i = 256; i <= 279; i++) lens[i] = 7;
                for (int i = 280; i <= 287; i++) lens[i] = 8;
                huff_build(litH, lens, 288);
                for (int i = 0; i < 32; i++) lens[i] = 5;
                huff_build(dstH, lens, 32);
            }
            else
            {
                int hlit  = (int)bi_bits(&bi, 5) + 257;
                int hdist = (int)bi_bits(&bi, 5) + 1;
                int hclen = (int)bi_bits(&bi, 4) + 4;
                if (hlit > 286 || hdist > 30) { ok = 0; break; }
                img_u8 clens[19];
                memset(clens, 0, sizeof(clens));
                for (int i = 0; i < hclen; i++) clens[kClOrder[i]] = (img_u8)bi_bits(&bi, 3);
                INF_HUFF clH;
                huff_build(&clH, clens, 19);
                int idx = 0, total = hlit + hdist;
                while (idx < total)
                {
                    int s = huff_decode(&bi, &clH);
                    if (s < 0) { ok = 0; break; }
                    if (s < 16) lens[idx++] = (img_u8)s;
                    else
                    {
                        int rep = 0; img_u8 val = 0;
                        if (s == 16) { if (idx == 0) { ok = 0; break; } val = lens[idx - 1]; rep = (int)bi_bits(&bi, 2) + 3; }
                        else if (s == 17) { val = 0; rep = (int)bi_bits(&bi, 3) + 3; }
                        else if (s == 18) { val = 0; rep = (int)bi_bits(&bi, 7) + 11; }
                        else { ok = 0; break; }
                        while (rep-- > 0 && idx < total) lens[idx++] = val;
                    }
                }
                if (!ok) break;
                huff_build(litH, lens, hlit);
                huff_build(dstH, lens + hlit, hdist);
            }

            while (1)
            {
                int sym = huff_decode(&bi, litH);
                if (sym < 0) { ok = 0; break; }
                if (sym < 256)
                {
                    if (!out_ensure(&out, &cap, pos + 1, maxOut)) { ok = 0; break; }
                    out[pos++] = (img_u8)sym;
                }
                else if (sym == 256)
                {
                    break;
                }
                else
                {
                    int li = sym - 257;
                    if (li < 0 || li >= 29) { ok = 0; break; }
                    img_u32 length = kLenBase[li] + bi_bits(&bi, kLenExtra[li]);
                    int di = huff_decode(&bi, dstH);
                    if (di < 0 || di >= 30) { ok = 0; break; }
                    img_u32 dist = kDistBase[di] + bi_bits(&bi, kDistExtra[di]);
                    if (dist == 0 || dist > pos) { ok = 0; break; }
                    if (!out_ensure(&out, &cap, pos + length, maxOut)) { ok = 0; break; }
                    for (img_u32 k = 0; k < length; k++)
                    {
                        out[pos] = out[pos - dist];
                        pos++;
                    }
                }
            }
        }
        else { ok = 0; break; }
    }

    free(litH); free(dstH);
    if (!ok) { if (out) free(out); return 0; }
    *outBuf = out; *outLen = pos;
    return 1;
}

int img_zlib_decompress(const img_u8* src, img_u32 srcLen, img_u8** outBuf, img_u32* outLen, img_u32 maxOut)
{
    if (!src || srcLen < 6) return 0;
    img_u8 cmf = src[0], flg = src[1];
    if ((cmf & 0x0F) != 8 || (((img_u32)cmf * 256U + flg) % 31U) != 0) return 0;
    img_u32 off = (flg & 0x20) ? 6 : 2;
    if (off >= srcLen) return 0;
    return img_inflate_raw(src + off, srcLen - off, outBuf, outLen, maxOut);
}

int img_gzip_decompress(const img_u8* src, img_u32 srcLen, img_u8** outBuf, img_u32* outLen, img_u32 maxOut)
{
    if (!src || srcLen < 18 || src[0] != 0x1F || src[1] != 0x8B || src[2] != 8) return 0;
    img_u8 flg = src[3];
    img_u32 off = 10;
    if (flg & 0x04) { if (off + 2 > srcLen) return 0; off += 2 + rd_le16(src + off); }
    if (flg & 0x08) { while (off < srcLen && src[off] != 0) off++; off++; }
    if (flg & 0x10) { while (off < srcLen && src[off] != 0) off++; off++; }
    if (flg & 0x02) off += 2;
    if (off >= srcLen - 8) return 0;
    return img_inflate_raw(src + off, srcLen - off - 8, outBuf, outLen, maxOut);
}

/* ============================================================================
 * 2. Base64 Decoder
 * ============================================================================ */
static int b64_val(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

int img_base64_decode(const char* b64, img_u32 b64Len, img_u8** outBuf, img_u32* outLen)
{
    if (!b64 || b64Len == 0) return 0;
    img_u8* out = (img_u8*)malloc((b64Len * 3) / 4 + 4);
    if (!out) return 0;
    img_u32 pos = 0, acc = 0;
    int bits = 0;
    for (img_u32 i = 0; i < b64Len; i++)
    {
        char c = b64[i];
        if (c == '=') break;
        int v = b64_val(c);
        if (v < 0) continue;
        acc = (acc << 6) | (img_u32)v;
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            out[pos++] = (img_u8)((acc >> bits) & 0xFF);
        }
    }
    *outBuf = out; *outLen = pos;
    return pos > 0;
}

/* ============================================================================
 * 3. PNG Decoder (Gray/RGB/Palette+tRNS/GrayA/RGBA, 1/2/4/8/16-bit, Filters, Adam7)
 * ============================================================================ */
static img_u8 paeth(int a, int b, int c)
{
    int p = a + b - c;
    int pa = p - a; if (pa < 0) pa = -pa;
    int pb = p - b; if (pb < 0) pb = -pb;
    int pc = p - c; if (pc < 0) pc = -pc;
    if (pa <= pb && pa <= pc) return (img_u8)a;
    if (pb <= pc) return (img_u8)b;
    return (img_u8)c;
}

static int png_unfilter_pass(img_u8* raw, int pw, int ph, int bpp, int stride)
{
    for (int y = 0; y < ph; y++)
    {
        img_u8* row = raw + y * (stride + 1);
        img_u8 ftype = row[0];
        img_u8* cur = row + 1;
        img_u8* prev = (y > 0) ? (raw + (y - 1) * (stride + 1) + 1) : 0;
        if (ftype == 0) continue;
        for (int x = 0; x < stride; x++)
        {
            int a = (x >= bpp) ? cur[x - bpp] : 0;
            int b = prev ? prev[x] : 0;
            int c = (prev && x >= bpp) ? prev[x - bpp] : 0;
            if (ftype == 1)      cur[x] = (img_u8)(cur[x] + a);
            else if (ftype == 2) cur[x] = (img_u8)(cur[x] + b);
            else if (ftype == 3) cur[x] = (img_u8)(cur[x] + ((a + b) >> 1));
            else if (ftype == 4) cur[x] = (img_u8)(cur[x] + paeth(a, b, c));
            else return 0;
        }
    }
    return 1;
}

static void png_emit_pixel(img_u8* dst, const img_u8* cur, int x, int ctype, int depth,
                           const img_u8 pal[256][3], const img_u8 trns[256], img_u32 bgColorRef)
{
    img_u8 r = 0, g = 0, b = 0, a = 255;
    if (ctype == 6) /* RGBA */
    {
        int step = (depth == 16) ? 2 : 1;
        const img_u8* p = cur + x * 4 * step;
        r = p[0]; g = p[step]; b = p[step * 2]; a = p[step * 3];
    }
    else if (ctype == 2) /* RGB */
    {
        int step = (depth == 16) ? 2 : 1;
        const img_u8* p = cur + x * 3 * step;
        r = p[0]; g = p[step]; b = p[step * 2];
    }
    else if (ctype == 4) /* Gray+Alpha */
    {
        int step = (depth == 16) ? 2 : 1;
        const img_u8* p = cur + x * 2 * step;
        r = g = b = p[0]; a = p[step];
    }
    else if (ctype == 0) /* Gray */
    {
        int v = 0;
        if (depth == 16) v = cur[x * 2];
        else if (depth == 8) v = cur[x];
        else if (depth == 4) v = ((cur[x >> 1] >> ((1 - (x & 1)) * 4)) & 0xF) * 17;
        else if (depth == 2) v = ((cur[x >> 2] >> ((3 - (x & 3)) * 2)) & 0x3) * 85;
        else if (depth == 1) v = ((cur[x >> 3] >> (7 - (x & 7))) & 1) * 255;
        r = g = b = (img_u8)v;
    }
    else if (ctype == 3) /* Indexed Palette */
    {
        int idx = 0;
        if (depth == 8) idx = cur[x];
        else if (depth == 4) idx = (cur[x >> 1] >> ((1 - (x & 1)) * 4)) & 0xF;
        else if (depth == 2) idx = (cur[x >> 2] >> ((3 - (x & 3)) * 2)) & 0x3;
        else if (depth == 1) idx = (cur[x >> 3] >> (7 - (x & 7))) & 1;
        r = pal[idx][0]; g = pal[idx][1]; b = pal[idx][2]; a = trns[idx];
    }
    blend_bgra(dst, r, g, b, a, bgColorRef);
}

/* More pixels than this are not read at all (memory, and sizes stay within 32 bits) */
#define IMG_MAX_PIXELS 40000000ULL
static int too_big(int w, int h, int maxDim)
{
    return w <= 0 || h <= 0 || w > maxDim || h > maxDim || (unsigned long long)w * (unsigned)h > IMG_MAX_PIXELS;
}

static int decode_png(const img_u8* data, img_u32 len, int maxDim, img_u32 bgColorRef,
                      int* outW, int* outH, img_u8** outBgra)
{
    static const img_u8 sig[8] = { 137,80,78,71,13,10,26,10 };
    if (len < 33 || memcmp(data, sig, 8) != 0) return 0;

    int w = 0, h = 0, depth = 0, ctype = 0, interlace = 0;
    img_u8 pal[256][3];
    img_u8 trns[256];
    memset(pal, 0, sizeof(pal));
    memset(trns, 255, sizeof(trns));

    img_u8* idat = 0;
    img_u32 idatLen = 0, idatCap = 0;

    img_u32 pos = 8;
    while (pos + 12 <= len)
    {
        img_u32 clen = rd_be32(data + pos);
        const img_u8* ctypeStr = data + pos + 4;
        const img_u8* cdata = data + pos + 8;
        if (pos + 12 + clen > len) break;

        if (memcmp(ctypeStr, "IHDR", 4) == 0 && clen >= 13)
        {
            w = (int)rd_be32(cdata + 0);
            h = (int)rd_be32(cdata + 4);
            depth = cdata[8];
            ctype = cdata[9];
            interlace = cdata[12];
            if (too_big(w, h, maxDim)) { if (idat) free(idat); return 0; }
        }
        else if (memcmp(ctypeStr, "PLTE", 4) == 0)
        {
            img_u32 cnt = clen / 3;
            if (cnt > 256) cnt = 256;
            for (img_u32 i = 0; i < cnt; i++)
            {
                pal[i][0] = cdata[i * 3 + 0];
                pal[i][1] = cdata[i * 3 + 1];
                pal[i][2] = cdata[i * 3 + 2];
            }
        }
        else if (memcmp(ctypeStr, "tRNS", 4) == 0 && ctype == 3)
        {
            img_u32 cnt = (clen > 256) ? 256 : clen;
            for (img_u32 i = 0; i < cnt; i++) trns[i] = cdata[i];
        }
        else if (memcmp(ctypeStr, "IDAT", 4) == 0 && clen > 0)
        {
            if (idatLen + clen > idatCap)
            {
                img_u32 ncap = (idatCap == 0) ? (clen + 4096) : (idatCap * 2 + clen);
                img_u8* nb = (img_u8*)realloc(idat, ncap);
                if (!nb) { if (idat) free(idat); return 0; }
                idat = nb; idatCap = ncap;
            }
            memcpy(idat + idatLen, cdata, clen);
            idatLen += clen;
        }
        else if (memcmp(ctypeStr, "IEND", 4) == 0) break;

        pos += 12 + clen;
    }

    if (w <= 0 || h <= 0 || !idat || idatLen == 0) { if (idat) free(idat); return 0; }

    int chans = (ctype == 0) ? 1 : (ctype == 2) ? 3 : (ctype == 3) ? 1 : (ctype == 4) ? 2 : (ctype == 6) ? 4 : 0;
    if (chans == 0 || (depth != 1 && depth != 2 && depth != 4 && depth != 8 && depth != 16))
    {
        free(idat); return 0;
    }
    int bitsPerPx = chans * depth;
    int bpp = (bitsPerPx + 7) / 8;

    img_u8* raw = 0; img_u32 rawLen = 0;
    img_u32 maxRaw = (img_u32)w * (img_u32)h * 8 + (img_u32)h * 4 + 4096;
    if (!img_zlib_decompress(idat, idatLen, &raw, &rawLen, maxRaw))
    {
        free(idat); return 0;
    }
    free(idat);

    img_u8* bgra = (img_u8*)malloc((img_u32)w * (img_u32)h * 4);
    if (!bgra) { free(raw); return 0; }

    if (interlace == 0)
    {
        int stride = (w * bitsPerPx + 7) / 8;
        if (rawLen < (img_u32)h * (img_u32)(stride + 1) || !png_unfilter_pass(raw, w, h, bpp, stride))
        {
            free(raw); free(bgra); return 0;
        }
        for (int y = 0; y < h; y++)
        {
            const img_u8* cur = raw + y * (stride + 1) + 1;
            img_u8* dr = bgra + y * w * 4;
            for (int x = 0; x < w; x++)
                png_emit_pixel(dr + x * 4, cur, x, ctype, depth, pal, trns, bgColorRef);
        }
    }
    else if (interlace == 1)
    {
        /* Adam7 interlaced PNG */
        static const int x0[7] = {0,4,0,2,0,1,0}, dx[7] = {8,8,4,4,2,2,1};
        static const int y0[7] = {0,0,4,0,2,0,1}, dy[7] = {8,8,8,4,4,2,2};
        img_u32 off = 0;
        for (int pass = 0; pass < 7; pass++)
        {
            int pw = (w - x0[pass] + dx[pass] - 1) / dx[pass];
            int ph = (h - y0[pass] + dy[pass] - 1) / dy[pass];
            if (pw <= 0 || ph <= 0) continue;
            int stride = (pw * bitsPerPx + 7) / 8;
            img_u32 need = (img_u32)ph * (img_u32)(stride + 1);
            if (off + need > rawLen || !png_unfilter_pass(raw + off, pw, ph, bpp, stride))
            {
                free(raw); free(bgra); return 0;
            }
            for (int py = 0; py < ph; py++)
            {
                const img_u8* cur = raw + off + py * (stride + 1) + 1;
                int yy = y0[pass] + py * dy[pass];
                for (int px = 0; px < pw; px++)
                {
                    int xx = x0[pass] + px * dx[pass];
                    png_emit_pixel(bgra + (yy * w + xx) * 4, cur, px, ctype, depth, pal, trns, bgColorRef);
                }
            }
            off += need;
        }
    }
    else { free(raw); free(bgra); return 0; }

    free(raw);
    *outW = w; *outH = h; *outBgra = bgra;
    return 1;
}

/* ============================================================================
 * 4. Baseline JPEG Decoder (with Auto Standard Annex K DHT Fallback)
 * ============================================================================ */
static const int kJpgZZ[64] = {
    0,1,8,16,9,2,3,10,17,24,32,25,18,11,4,5,12,19,26,33,40,48,41,34,27,20,13,6,7,14,21,28,
    35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63
};

typedef struct {
    int count[17];
    int maxCode[17];
    int valPtr[17];
    img_u8 val[256];
    int valid;
} JPG_HUFF;

typedef struct {
    const img_u8* data;
    img_u32 len, pos;
    img_u32 bitBuf;
    int bitCnt;
    int w, h, ncomp, maxH, maxV, dri;
    int cid[3], hsamp[3], vsamp[3], qsel[3], dcSel[3], acSel[3], pred[3];
    int qt[4][64];
    JPG_HUFF huff[2][4];
} JPG_DEC;

static int jpg_get_byte(JPG_DEC* j) { return (j->pos < j->len) ? j->data[j->pos++] : 0; }
static int jpg_get_u16(JPG_DEC* j) { int hi = jpg_get_byte(j); return (hi << 8) | jpg_get_byte(j); }

static int jpg_read_bits(JPG_DEC* j, int n)
{
    while (j->bitCnt < n)
    {
        int c = jpg_get_byte(j);
        if (c == 0xFF)
        {
            int nxt = jpg_get_byte(j);
            if (nxt != 0x00)
            {
                /* Rewind marker */
                if (j->pos >= 2) j->pos -= 2;
                c = 0;
            }
        }
        j->bitBuf = (j->bitBuf << 8) | (img_u32)c;
        j->bitCnt += 8;
    }
    j->bitCnt -= n;
    return (int)((j->bitBuf >> j->bitCnt) & ((1U << n) - 1U));
}

static int jpg_huff_decode(JPG_DEC* j, const JPG_HUFF* h)
{
    int code = 0;
    for (int len = 1; len <= 16; len++)
    {
        code = (code << 1) | jpg_read_bits(j, 1);
        if (code <= h->maxCode[len])
            return h->val[h->valPtr[len] + code];
    }
    return 0;
}

static int jpg_extend(int v, int bits)
{
    int vt = 1 << (bits - 1);
    return (v < vt) ? (v + ((-1) << bits) + 1) : v;
}

static void jpg_parse_dht_data(JPG_DEC* j, const img_u8* p, int rem)
{
    while (rem > 17)
    {
        img_u8 info = *p++; rem--;
        int tc = (info >> 4) & 1, th = info & 3;
        JPG_HUFF* h = &j->huff[tc][th];
        int sum = 0;
        for (int i = 1; i <= 16; i++) { h->count[i] = *p++; rem--; sum += h->count[i]; }
        if (sum > 256 || sum > rem) break;
        memcpy(h->val, p, (size_t)sum);
        p += sum; rem -= sum;
        int code = 0, idx = 0;
        for (int i = 1; i <= 16; i++)
        {
            if (h->count[i] > 0)
            {
                h->valPtr[i] = idx - code;
                idx += h->count[i];
                code += h->count[i];
                h->maxCode[i] = code - 1;
            }
            else h->maxCode[i] = -1;
            code <<= 1;
        }
        h->valid = 1;
    }
}

/* Fixed-point AAN 1D IDCT (12-bit scale) */
static void idct_8x8(const int coef[64], img_u8 out[64])
{
    int tmp[64];
    for (int i = 0; i < 8; i++)
    {
        int x0 = coef[i + 0],  x1 = coef[i + 8],  x2 = coef[i + 16], x3 = coef[i + 24];
        int x4 = coef[i + 32], x5 = coef[i + 40], x6 = coef[i + 48], x7 = coef[i + 56];
        if ((x1 | x2 | x3 | x4 | x5 | x6 | x7) == 0)
        {
            int dc = x0 << 2;
            for (int r = 0; r < 8; r++) tmp[i + r * 8] = dc;
            continue;
        }
        int p2 = x2, p3 = x6;
        int p1 = (p2 + p3) * 2217;
        int t2 = p1 + p3 * (-7567);
        int t3 = p1 + p2 * 3135;
        int t0 = (x0 + x4) << 12;
        int t1 = (x0 - x4) << 12;
        int x0a = t0 + t3 + 512, x3a = t0 - t3 + 512;
        int x1a = t1 + t2 + 512, x2a = t1 - t2 + 512;

        t0 = x7; t1 = x5; t2 = x3; t3 = x1;
        p1 = t0 + t3; p2 = t1 + t2; p3 = t0 + t2;
        int p4 = t1 + t3;
        int p5 = (p3 + p4) * 4816;
        t0 *= 1223; t1 *= 8410; t2 *= 12586; t3 *= 6149;
        p1 *= -3685; p2 *= -10497; p3 *= -8034; p4 *= -1597;
        p3 += p5; p4 += p5;
        t0 += p1 + p3; t1 += p2 + p4; t2 += p2 + p3; t3 += p1 + p4;

        tmp[i +  0] = (x0a + t3) >> 10; tmp[i + 56] = (x0a - t3) >> 10;
        tmp[i +  8] = (x1a + t2) >> 10; tmp[i + 48] = (x1a - t2) >> 10;
        tmp[i + 16] = (x2a + t1) >> 10; tmp[i + 40] = (x2a - t1) >> 10;
        tmp[i + 24] = (x3a + t0) >> 10; tmp[i + 32] = (x3a - t0) >> 10;
    }

    for (int i = 0; i < 8; i++)
    {
        const int* row = tmp + i * 8;
        img_u8* dst = out + i * 8;
        int x0 = row[0], x1 = row[1], x2 = row[2], x3 = row[3];
        int x4 = row[4], x5 = row[5], x6 = row[6], x7 = row[7];
        if ((x1 | x2 | x3 | x4 | x5 | x6 | x7) == 0)
        {
            img_u8 dc = clamp8(((x0 + 16) >> 5) + 128);
            for (int c = 0; c < 8; c++) dst[c] = dc;
            continue;
        }
        int p2 = x2, p3 = x6;
        int p1 = (p2 + p3) * 2217;
        int t2 = p1 + p3 * (-7567);
        int t3 = p1 + p2 * 3135;
        int t0 = (x0 + x4) << 12;
        int t1 = (x0 - x4) << 12;
        int x0a = t0 + t3 + 65536 + (128 << 17);
        int x3a = t0 - t3 + 65536 + (128 << 17);
        int x1a = t1 + t2 + 65536 + (128 << 17);
        int x2a = t1 - t2 + 65536 + (128 << 17);

        t0 = x7; t1 = x5; t2 = x3; t3 = x1;
        p1 = t0 + t3; p2 = t1 + t2; p3 = t0 + t2;
        int p4 = t1 + t3;
        int p5 = (p3 + p4) * 4816;
        t0 *= 1223; t1 *= 8410; t2 *= 12586; t3 *= 6149;
        p1 *= -3685; p2 *= -10497; p3 *= -8034; p4 *= -1597;
        p3 += p5; p4 += p5;
        t0 += p1 + p3; t1 += p2 + p4; t2 += p2 + p3; t3 += p1 + p4;

        dst[0] = clamp8((x0a + t3) >> 17); dst[7] = clamp8((x0a - t3) >> 17);
        dst[1] = clamp8((x1a + t2) >> 17); dst[6] = clamp8((x1a - t2) >> 17);
        dst[2] = clamp8((x2a + t1) >> 17); dst[5] = clamp8((x2a - t1) >> 17);
        dst[3] = clamp8((x3a + t0) >> 17); dst[4] = clamp8((x3a - t0) >> 17);
    }
}

static void jpg_decode_block(JPG_DEC* j, int ci, img_u8 block[64])
{
    int coef[64];
    memset(coef, 0, sizeof(coef));
    const int* qt = j->qt[j->qsel[ci]];
    int t = jpg_huff_decode(j, &j->huff[0][j->dcSel[ci]]);
    int diff = (t > 0) ? jpg_extend(jpg_read_bits(j, t), t) : 0;
    j->pred[ci] += diff;
    coef[0] = j->pred[ci] * qt[0];

    int k = 1;
    while (k < 64)
    {
        int rs = jpg_huff_decode(j, &j->huff[1][j->acSel[ci]]);
        int r = (rs >> 4) & 0xF, s = rs & 0xF;
        if (s == 0)
        {
            if (r == 15) k += 16;
            else break;
        }
        else
        {
            k += r;
            if (k >= 64) break;
            coef[kJpgZZ[k]] = jpg_extend(jpg_read_bits(j, s), s) * qt[kJpgZZ[k]];
            k++;
        }
    }
    idct_8x8(coef, block);
}

static const img_u8 kStdDHT[416] = {
    0x00,0x00,0x01,0x05,0x01,0x01,0x01,0x01,0x01,0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B,
    0x01,0x00,0x03,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x00,0x00,0x00,0x00,0x00,
    0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B,
    0x10,0x00,0x02,0x01,0x03,0x03,0x02,0x04,0x03,0x05,0x05,0x04,0x04,0x00,0x00,0x01,0x7D,
    0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,
    0x22,0x71,0x14,0x32,0x81,0x91,0xA1,0x08,0x23,0x42,0xB1,0xC1,0x15,0x52,0xD1,0xF0,
    0x24,0x33,0x62,0x72,0x82,0x09,0x0A,0x16,0x17,0x18,0x19,0x1A,0x25,0x26,0x27,0x28,
    0x29,0x2A,0x34,0x35,0x36,0x37,0x38,0x39,0x3A,0x43,0x44,0x45,0x46,0x47,0x48,0x49,
    0x4A,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5A,0x63,0x64,0x65,0x66,0x67,0x68,0x69,
    0x6A,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7A,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
    0x8A,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9A,0xA2,0xA3,0xA4,0xA5,0xA6,0xA7,
    0xA8,0xA9,0xAA,0xB2,0xB3,0xB4,0xB5,0xB6,0xB7,0xB8,0xB9,0xBA,0xC2,0xC3,0xC4,0xC5,
    0xC6,0xC7,0xC8,0xC9,0xCA,0xD2,0xD3,0xD4,0xD5,0xD6,0xD7,0xD8,0xD9,0xDA,0xE1,0xE2,
    0xE3,0xE4,0xE5,0xE6,0xE7,0xE8,0xE9,0xEA,0xF1,0xF2,0xF3,0xF4,0xF5,0xF6,0xF7,0xF8,
    0xF9,0xFA,
    0x11,0x00,0x02,0x01,0x02,0x04,0x04,0x03,0x04,0x07,0x05,0x04,0x04,0x00,0x01,0x02,0x77,
    0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,
    0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,0xA1,0xB1,0xC1,0x09,0x23,0x33,0x52,0xF0,
    0x15,0x62,0x72,0xD1,0x0A,0x16,0x24,0x34,0xE1,0x25,0xF1,0x17,0x18,0x19,0x1A,0x26,
    0x27,0x28,0x29,0x2A,0x35,0x36,0x37,0x38,0x39,0x3A,0x43,0x44,0x45,0x46,0x47,0x48,
    0x49,0x4A,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5A,0x63,0x64,0x65,0x66,0x67,0x68,
    0x69,0x6A,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7A,0x82,0x83,0x84,0x85,0x86,0x87,
    0x88,0x89,0x8A,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9A,0xA2,0xA3,0xA4,0xA5,
    0xA6,0xA7,0xA8,0xA9,0xAA,0xB2,0xB3,0xB4,0xB5,0xB6,0xB7,0xB8,0xB9,0xBA,0xC2,0xC3,
    0xC4,0xC5,0xC6,0xC7,0xC8,0xC9,0xCA,0xD2,0xD3,0xD4,0xD5,0xD6,0xD7,0xD8,0xD9,0xDA,
    0xE2,0xE3,0xE4,0xE5,0xE6,0xE7,0xE8,0xE9,0xEA,0xF2,0xF3,0xF4,0xF5,0xF6,0xF7,0xF8,
    0xF9,0xFA
};

static int jpg_ycbcr_to_bgra(JPG_DEC* j, int mcusX, int mcusY, int mcuW, int mcuH,
                             img_u8 (*getBlk)[4][64], int (*fn)(void* ctx, int mx, int my, img_u8 out[3][4][64]),
                             void* ctx, img_u8* bgra)
{
    img_u8 compBlk[3][4][64];
    (void)getBlk;
    for (int my = 0; my < mcusY; my++)
    {
        for (int mx = 0; mx < mcusX; mx++)
        {
            if (!fn(ctx, mx, my, compBlk)) return 0;
            for (int py = 0; py < mcuH; py++)
            {
                int yy = my * mcuH + py;
                if (yy >= j->h) break;
                img_u8* dstRow = bgra + yy * j->w * 4;
                for (int px = 0; px < mcuW; px++)
                {
                    int xx = mx * mcuW + px;
                    if (xx >= j->w) break;
                    int yx = (px * j->hsamp[0]) / j->maxH;
                    int yy2 = (py * j->vsamp[0]) / j->maxV;
                    int ybi = (yy2 >> 3) * j->hsamp[0] + (yx >> 3);
                    int Y = compBlk[0][ybi & 3][((yy2 & 7) << 3) | (yx & 7)];
                    img_u8 r, g, b;
                    if (j->ncomp == 3)
                    {
                        int cbx = (px * j->hsamp[1]) / j->maxH, cby = (py * j->vsamp[1]) / j->maxV;
                        int cbi = (cby >> 3) * j->hsamp[1] + (cbx >> 3);
                        int crx = (px * j->hsamp[2]) / j->maxH, cry = (py * j->vsamp[2]) / j->maxV;
                        int cri = (cry >> 3) * j->hsamp[2] + (crx >> 3);
                        int Cb = (int)compBlk[1][cbi & 3][((cby & 7) << 3) | (cbx & 7)] - 128;
                        int Cr = (int)compBlk[2][cri & 3][((cry & 7) << 3) | (crx & 7)] - 128;
                        r = clamp8(Y + ((359 * Cr) >> 8));
                        g = clamp8(Y - ((88 * Cb + 183 * Cr) >> 8));
                        b = clamp8(Y + ((454 * Cb) >> 8));
                    }
                    else r = g = b = (img_u8)Y;
                    img_u8* dp = dstRow + xx * 4;
                    dp[0] = b; dp[1] = g; dp[2] = r; dp[3] = 255;
                }
            }
        }
    }
    return 1;
}

typedef struct {
    JPG_DEC* j;
    int      mcusX;
    short*   compCoefs[3];
    int      compStride[3];
} PROG_CTX;

static int prog_emit_mcu(void* ctx, int mx, int my, img_u8 out[3][4][64])
{
    PROG_CTX* pc = (PROG_CTX*)ctx;
    JPG_DEC* j = pc->j;
    int coef[64];
    for (int c = 0; c < j->ncomp; c++)
    {
        const int* qt = j->qt[j->qsel[c]];
        int bi = 0;
        for (int bv = 0; bv < j->vsamp[c] && bi < 4; bv++)
        {
            for (int bh = 0; bh < j->hsamp[c] && bi < 4; bh++)
            {
                int bx = mx * j->hsamp[c] + bh;
                int by = my * j->vsamp[c] + bv;
                const short* zb = pc->compCoefs[c] + (size_t)(by * pc->compStride[c] + bx) * 64U;
                for (int k = 0; k < 64; k++) coef[kJpgZZ[k]] = (int)zb[k] * qt[kJpgZZ[k]];
                idct_8x8(coef, out[c][bi]);
                bi++;
            }
        }
    }
    return 1;
}

static void prog_decode_scan(JPG_DEC* j, PROG_CTX* pc, int ns, const int scanComps[3],
                             int ss, int se, int ah, int al)
{
    if (!j->huff[0][0].valid) jpg_parse_dht_data(j, kStdDHT, sizeof(kStdDHT));
    j->bitBuf = 0; j->bitCnt = 0;
    j->pred[0] = j->pred[1] = j->pred[2] = 0;
    int eobRun = 0;
    int mcuW = j->maxH * 8, mcuH = j->maxV * 8;
    int mcusX = (j->w + mcuW - 1) / mcuW;
    int mcusY = (j->h + mcuH - 1) / mcuH;

    int totalUnits = 0, stepX = 1, stepY = 1;
    if (ns == 1)
    {
        int c = scanComps[0];
        stepX = (j->w * j->hsamp[c] + mcuW - 1) / mcuW;
        stepY = (j->h * j->vsamp[c] + mcuH - 1) / mcuH;
    }
    else
    {
        stepX = mcusX;
        stepY = mcusY;
    }

    for (int uy = 0; uy < stepY; uy++)
    {
        for (int ux = 0; ux < stepX; ux++)
        {
            if (j->dri > 0 && totalUnits > 0 && (totalUnits % j->dri) == 0)
            {
                j->bitBuf = 0; j->bitCnt = 0;
                j->pred[0] = j->pred[1] = j->pred[2] = 0;
                eobRun = 0;
                while (j->pos + 1 < j->len && j->data[j->pos] != 0xFF) j->pos++;
                if (j->pos + 1 < j->len && j->data[j->pos] == 0xFF &&
                    j->data[j->pos + 1] >= 0xD0 && j->data[j->pos + 1] <= 0xD7)
                    j->pos += 2;
            }
            totalUnits++;

            for (int si = 0; si < ns; si++)
            {
                int c = scanComps[si];
                int hcnt = (ns == 1) ? 1 : j->hsamp[c];
                int vcnt = (ns == 1) ? 1 : j->vsamp[c];
                for (int bv = 0; bv < vcnt; bv++)
                {
                    for (int bh = 0; bh < hcnt; bh++)
                    {
                        int bx = (ns == 1) ? ux : (ux * hcnt + bh);
                        int by = (ns == 1) ? uy : (uy * vcnt + bv);
                        short* b = pc->compCoefs[c] + (size_t)(by * pc->compStride[c] + bx) * 64U;

                        if (ss == 0 && se == 0)
                        {
                            if (ah == 0)
                            {
                                int t = jpg_huff_decode(j, &j->huff[0][j->dcSel[c]]);
                                int diff = (t > 0) ? jpg_extend(jpg_read_bits(j, t), t) : 0;
                                j->pred[c] += diff;
                                b[0] = (short)(j->pred[c] << al);
                            }
                            else
                            {
                                if (jpg_read_bits(j, 1)) b[0] |= (short)(1 << al);
                            }
                        }
                        else if (ss > 0 && ah == 0)
                        {
                            if (eobRun > 0) { eobRun--; continue; }
                            const JPG_HUFF* ahf = &j->huff[1][j->acSel[c]];
                            for (int k = ss; k <= se; )
                            {
                                int rs = jpg_huff_decode(j, ahf);
                                int r = (rs >> 4) & 0xF, s = rs & 0xF;
                                if (s == 0)
                                {
                                    if (r == 15) { k += 16; }
                                    else
                                    {
                                        eobRun = (1 << r) + (r > 0 ? jpg_read_bits(j, r) : 0) - 1;
                                        break;
                                    }
                                }
                                else
                                {
                                    k += r;
                                    if (k <= se)
                                    {
                                        int v = jpg_extend(jpg_read_bits(j, s), s);
                                        b[k] = (short)(v << al);
                                    }
                                    k++;
                                }
                            }
                        }
                        else if (ss > 0 && ah > 0)
                        {
                            const JPG_HUFF* ahf = &j->huff[1][j->acSel[c]];
                            short stepBit = (short)(1 << al);
                            int k = ss;
                            if (eobRun == 0)
                            {
                                while (k <= se)
                                {
                                    int rs = jpg_huff_decode(j, ahf);
                                    int r = (rs >> 4) & 0xF, s = rs & 0xF;
                                    int newVal = 0;
                                    if (s != 0)
                                    {
                                        newVal = jpg_read_bits(j, 1) ? (int)stepBit : -(int)stepBit;
                                    }
                                    else if (r != 15)
                                    {
                                        eobRun = (1 << r) + (r > 0 ? jpg_read_bits(j, r) : 0);
                                        break;
                                    }
                                    while (k <= se)
                                    {
                                        if (b[k] != 0)
                                        {
                                            if (jpg_read_bits(j, 1)) b[k] = (b[k] > 0) ? (short)(b[k] + stepBit) : (short)(b[k] - stepBit);
                                        }
                                        else
                                        {
                                            if (r == 0) break;
                                            r--;
                                        }
                                        k++;
                                    }
                                    if (s != 0 && k <= se) b[k] = (short)newVal;
                                    k++;
                                }
                            }
                            if (eobRun > 0)
                            {
                                while (k <= se)
                                {
                                    if (b[k] != 0 && jpg_read_bits(j, 1))
                                        b[k] = (b[k] > 0) ? (short)(b[k] + stepBit) : (short)(b[k] - stepBit);
                                    k++;
                                }
                                eobRun--;
                            }
                        }
                    }
                }
            }
        }
    }
}

static int decode_jpeg(const img_u8* data, img_u32 len, int maxDim,
                       int* outW, int* outH, img_u8** outBgra)
{
    if (len < 16 || data[0] != 0xFF || data[1] != 0xD8) return 0;
    JPG_DEC* j = (JPG_DEC*)calloc(1, sizeof(JPG_DEC));
    if (!j) return 0;
    j->data = data; j->len = len; j->pos = 2;

    int gotSOF = 0, gotSOS = 0, progressive = 0;
    PROG_CTX pc;
    memset(&pc, 0, sizeof(pc));
    pc.j = j;

    while (j->pos + 2 <= len)
    {
        if (jpg_get_byte(j) != 0xFF) continue;
        int m = jpg_get_byte(j);
        while (m == 0xFF && j->pos < len) m = jpg_get_byte(j);
        if (m == 0xD9) break;
        if (m == 0x00 || (m >= 0xD0 && m <= 0xD8)) continue;
        int slen = jpg_get_u16(j) - 2;
        if (slen < 0 || j->pos + (img_u32)slen > len) break;
        img_u32 nextPos = j->pos + (img_u32)slen;

        if (m == 0xC0 || m == 0xC1 || m == 0xC2)
        {
            progressive = (m == 0xC2) ? 1 : 0;
            (void)jpg_get_byte(j); /* precision */
            j->h = jpg_get_u16(j);
            j->w = jpg_get_u16(j);
            j->ncomp = jpg_get_byte(j);
            if (too_big(j->w, j->h, maxDim) || (j->ncomp != 1 && j->ncomp != 3))
            {
                for (int c = 0; c < 3; c++) if (pc.compCoefs[c]) free(pc.compCoefs[c]);
                free(j); return 0;
            }
            j->maxH = 1; j->maxV = 1;
            for (int i = 0; i < j->ncomp; i++)
            {
                j->cid[i] = jpg_get_byte(j);
                int hv = jpg_get_byte(j);
                j->hsamp[i] = (hv >> 4) & 0xF;
                j->vsamp[i] = hv & 0xF;
                if (j->hsamp[i] < 1) j->hsamp[i] = 1;
                if (j->vsamp[i] < 1) j->vsamp[i] = 1;
                if (j->hsamp[i] > j->maxH) j->maxH = j->hsamp[i];
                if (j->vsamp[i] > j->maxV) j->maxV = j->vsamp[i];
                j->qsel[i] = jpg_get_byte(j) & 3;
            }
            gotSOF = 1;
            if (progressive)
            {
                int mcuW = j->maxH * 8, mcuH = j->maxV * 8;
                int mcusX = (j->w + mcuW - 1) / mcuW;
                int mcusY = (j->h + mcuH - 1) / mcuH;
                pc.mcusX = mcusX;
                for (int c = 0; c < j->ncomp; c++)
                {
                    pc.compStride[c] = mcusX * j->hsamp[c];
                    int rowsBlk = mcusY * j->vsamp[c];
                    pc.compCoefs[c] = (short*)calloc((size_t)pc.compStride[c] * (size_t)rowsBlk * 64U, sizeof(short));
                    if (!pc.compCoefs[c])
                    {
                        for (int k = 0; k < c; k++) free(pc.compCoefs[k]);
                        free(j); return 0;
                    }
                }
            }
        }
        else if (m == 0xDB) /* DQT */
        {
            int rem = slen;
            while (rem >= 65)
            {
                int pq = jpg_get_byte(j); rem--;
                int prec = (pq >> 4) & 1, qid = pq & 3;
                for (int k = 0; k < 64; k++)
                {
                    j->qt[qid][kJpgZZ[k]] = prec ? jpg_get_u16(j) : jpg_get_byte(j);
                    rem -= prec ? 2 : 1;
                }
            }
        }
        else if (m == 0xC4) /* DHT */
        {
            jpg_parse_dht_data(j, data + j->pos, slen);
        }
        else if (m == 0xDD && slen >= 2) /* DRI */
        {
            j->dri = jpg_get_u16(j);
        }
        else if (m == 0xDA) /* SOS */
        {
            int ns = jpg_get_byte(j);
            int scanComps[3] = { 0, 1, 2 };
            for (int i = 0; i < ns && i < 3; i++)
            {
                int id = jpg_get_byte(j);
                int td = jpg_get_byte(j);
                for (int c = 0; c < j->ncomp; c++)
                {
                    if (j->cid[c] == id)
                    {
                        scanComps[i] = c;
                        j->dcSel[c] = (td >> 4) & 3;
                        j->acSel[c] = td & 3;
                    }
                }
            }
            int ss = jpg_get_byte(j);
            int se = jpg_get_byte(j);
            int ahal = jpg_get_byte(j);
            int ah = (ahal >> 4) & 0xF, al = ahal & 0xF;
            gotSOS = 1;
            j->pos = nextPos;
            if (!progressive) break;
            prog_decode_scan(j, &pc, ns, scanComps, ss, se, ah, al);
            continue;
        }
        j->pos = nextPos;
    }

    if (!gotSOF || !gotSOS)
    {
        for (int c = 0; c < 3; c++) if (pc.compCoefs[c]) free(pc.compCoefs[c]);
        free(j); return 0;
    }
    if (!j->huff[0][0].valid) jpg_parse_dht_data(j, kStdDHT, sizeof(kStdDHT));

    img_u8* bgra = (img_u8*)malloc((img_u32)j->w * (img_u32)j->h * 4);
    if (!bgra)
    {
        for (int c = 0; c < 3; c++) if (pc.compCoefs[c]) free(pc.compCoefs[c]);
        free(j); return 0;
    }

    int mcuW = j->maxH * 8, mcuH = j->maxV * 8;
    int mcusX = (j->w + mcuW - 1) / mcuW;
    int mcusY = (j->h + mcuH - 1) / mcuH;

    if (progressive)
    {
        jpg_ycbcr_to_bgra(j, mcusX, mcusY, mcuW, mcuH, 0, prog_emit_mcu, &pc, bgra);
        for (int c = 0; c < 3; c++) if (pc.compCoefs[c]) free(pc.compCoefs[c]);
        *outW = j->w; *outH = j->h; *outBgra = bgra;
        free(j);
        return 1;
    }

    int mcuCount = 0;
    img_u8 compBlk[3][4][64];
    for (int my = 0; my < mcusY; my++)
    {
        for (int mx = 0; mx < mcusX; mx++)
        {
            if (j->dri > 0 && mcuCount > 0 && (mcuCount % j->dri) == 0)
            {
                j->bitBuf = 0; j->bitCnt = 0;
                j->pred[0] = j->pred[1] = j->pred[2] = 0;
                while (j->pos + 1 < j->len && j->data[j->pos] != 0xFF) j->pos++;
                if (j->pos + 1 < j->len && j->data[j->pos] == 0xFF &&
                    j->data[j->pos + 1] >= 0xD0 && j->data[j->pos + 1] <= 0xD7)
                    j->pos += 2;
            }
            mcuCount++;

            for (int c = 0; c < j->ncomp; c++)
            {
                int cn = j->hsamp[c] * j->vsamp[c];
                if (cn > 4) cn = 4;
                for (int b = 0; b < cn; b++) jpg_decode_block(j, c, compBlk[c][b]);
            }

            for (int py = 0; py < mcuH; py++)
            {
                int yy = my * mcuH + py;
                if (yy >= j->h) break;
                img_u8* dstRow = bgra + yy * j->w * 4;
                for (int px = 0; px < mcuW; px++)
                {
                    int xx = mx * mcuW + px;
                    if (xx >= j->w) break;
                    int yx = (px * j->hsamp[0]) / j->maxH;
                    int yy2 = (py * j->vsamp[0]) / j->maxV;
                    int ybi = (yy2 >> 3) * j->hsamp[0] + (yx >> 3);
                    int Y = compBlk[0][ybi & 3][((yy2 & 7) << 3) | (yx & 7)];
                    img_u8 r, g, b;
                    if (j->ncomp == 3)
                    {
                        int cbx = (px * j->hsamp[1]) / j->maxH, cby = (py * j->vsamp[1]) / j->maxV;
                        int cbi = (cby >> 3) * j->hsamp[1] + (cbx >> 3);
                        int crx = (px * j->hsamp[2]) / j->maxH, cry = (py * j->vsamp[2]) / j->maxV;
                        int cri = (cry >> 3) * j->hsamp[2] + (crx >> 3);
                        int Cb = (int)compBlk[1][cbi & 3][((cby & 7) << 3) | (cbx & 7)] - 128;
                        int Cr = (int)compBlk[2][cri & 3][((cry & 7) << 3) | (crx & 7)] - 128;
                        r = clamp8(Y + ((359 * Cr) >> 8));
                        g = clamp8(Y - ((88 * Cb + 183 * Cr) >> 8));
                        b = clamp8(Y + ((454 * Cb) >> 8));
                    }
                    else r = g = b = (img_u8)Y;
                    img_u8* dp = dstRow + xx * 4;
                    dp[0] = b; dp[1] = g; dp[2] = r; dp[3] = 255;
                }
            }
        }
    }

    *outW = j->w; *outH = j->h; *outBgra = bgra;
    free(j);
    return 1;
}

/* ============================================================================
 * 5. GIF87a / GIF89a Decoder (LZW 2..12-bit + Transparency + Interlace)
 * ============================================================================ */
static int decode_gif(const img_u8* data, img_u32 len, int maxDim, img_u32 bgColorRef,
                      int* outW, int* outH, img_u8** outBgra)
{
    if (len < 14 || (memcmp(data, "GIF87a", 6) != 0 && memcmp(data, "GIF89a", 6) != 0)) return 0;
    int sw = rd_le16(data + 6), sh = rd_le16(data + 8);
    if (too_big(sw, sh, maxDim)) return 0;

    img_u8 packed = data[10];
    img_u8 gct[256][3];
    memset(gct, 0, sizeof(gct));
    img_u32 pos = 13;
    if (packed & 0x80)
    {
        int n = 1 << ((packed & 7) + 1);
        if (pos + (img_u32)n * 3 > len) return 0;
        for (int i = 0; i < n; i++)
        {
            gct[i][0] = data[pos++]; gct[i][1] = data[pos++]; gct[i][2] = data[pos++];
        }
    }

    int hasTrans = 0, transIdx = -1;
    while (pos < len)
    {
        img_u8 intro = data[pos++];
        if (intro == 0x3B) break; /* Trailer */
        if (intro == 0x21) /* Extension */
        {
            if (pos >= len) break;
            img_u8 label = data[pos++];
            if (label == 0xF9 && pos + 5 <= len && data[pos] == 4)
            {
                hasTrans = (data[pos + 1] & 1);
                transIdx = data[pos + 4];
            }
            while (pos < len && data[pos] > 0) pos += 1 + data[pos];
            if (pos < len) pos++;
            continue;
        }
        if (intro != 0x2C || pos + 9 > len) break;

        /* Image Descriptor */
        int il = rd_le16(data + pos), it = rd_le16(data + pos + 2);
        int iw = rd_le16(data + pos + 4), ih = rd_le16(data + pos + 6);
        img_u8 ip = data[pos + 8];
        pos += 9;
        if (iw <= 0 || ih <= 0 || il + iw > sw || it + ih > sh) return 0;

        img_u8 pal[256][3];
        memcpy(pal, gct, sizeof(pal));
        if (ip & 0x80)
        {
            int n = 1 << ((ip & 7) + 1);
            if (pos + (img_u32)n * 3 > len) return 0;
            for (int i = 0; i < n; i++)
            {
                pal[i][0] = data[pos++]; pal[i][1] = data[pos++]; pal[i][2] = data[pos++];
            }
        }
        if (pos >= len) return 0;
        int minCode = data[pos++];
        if (minCode < 2 || minCode > 11) return 0;

        /* Concatenate LZW sub-blocks */
        img_u8* lzw = (img_u8*)malloc(len - pos + 4);
        if (!lzw) return 0;
        img_u32 lzwLen = 0;
        while (pos < len && data[pos] > 0)
        {
            img_u8 bl = data[pos++];
            if (pos + bl > len) break;
            memcpy(lzw + lzwLen, data + pos, bl);
            lzwLen += bl; pos += bl;
        }

        img_u16* prefix = (img_u16*)malloc(4096 * sizeof(img_u16));
        img_u8*  suffix = (img_u8*)malloc(4096);
        img_u8*  stk    = (img_u8*)malloc(4096);
        img_u8*  idxOut = (img_u8*)malloc((img_u32)iw * (img_u32)ih);
        if (!prefix || !suffix || !stk || !idxOut)
        {
            free(lzw); if (prefix) free(prefix); if (suffix) free(suffix); if (stk) free(stk); if (idxOut) free(idxOut);
            return 0;
        }

        int clearCode = 1 << minCode, eoiCode = clearCode + 1;
        int codeSize = minCode + 1, nextCode = eoiCode + 1, oldCode = -1;
        img_u8 firstChar = 0;
        img_u32 bitBuf = 0, bytePos = 0, outPos = 0, totalPx = (img_u32)iw * (img_u32)ih;
        int bitCnt = 0;

        while (outPos < totalPx)
        {
            while (bitCnt < codeSize && bytePos < lzwLen)
            {
                bitBuf |= ((img_u32)lzw[bytePos++] << bitCnt);
                bitCnt += 8;
            }
            if (bitCnt < codeSize) break;
            int code = (int)(bitBuf & ((1U << codeSize) - 1U));
            bitBuf >>= codeSize; bitCnt -= codeSize;

            if (code == clearCode)
            {
                codeSize = minCode + 1; nextCode = eoiCode + 1; oldCode = -1;
                continue;
            }
            if (code == eoiCode) break;

            int sp = 0, cur = code;
            if (cur >= nextCode)
            {
                if (oldCode < 0) break;
                stk[sp++] = firstChar;
                cur = oldCode;
            }
            while (cur >= clearCode && sp < 4095)
            {
                stk[sp++] = suffix[cur];
                cur = prefix[cur];
            }
            firstChar = (img_u8)cur;
            stk[sp++] = firstChar;

            while (sp > 0 && outPos < totalPx) idxOut[outPos++] = stk[--sp];

            if (oldCode >= 0 && nextCode < 4096)
            {
                prefix[nextCode] = (img_u16)oldCode;
                suffix[nextCode] = firstChar;
                nextCode++;
                if (nextCode == (1 << codeSize) && codeSize < 12) codeSize++;
            }
            oldCode = code;
        }

        img_u8* bgra = (img_u8*)malloc((img_u32)sw * (img_u32)sh * 4);
        if (!bgra) { free(lzw); free(prefix); free(suffix); free(stk); free(idxOut); return 0; }
        for (int i = 0; i < sw * sh; i++) blend_bgra(bgra + i * 4, 0, 0, 0, 0, bgColorRef);

        int inter = (ip & 0x40) ? 1 : 0;
        static const int yStart[4] = {0,4,2,1}, yStep[4] = {8,8,4,2};
        int pass = 0, iy = 0;
        for (int row = 0; row < ih; row++)
        {
            int dstY = it + (inter ? iy : row);
            if (dstY >= 0 && dstY < sh)
            {
                for (int col = 0; col < iw; col++)
                {
                    img_u8 ci = idxOut[row * iw + col];
                    img_u8 a = (hasTrans && ci == transIdx) ? 0 : 255;
                    blend_bgra(bgra + (dstY * sw + il + col) * 4, pal[ci][0], pal[ci][1], pal[ci][2], a, bgColorRef);
                }
            }
            if (inter)
            {
                iy += yStep[pass];
                while (iy >= ih && pass < 3) { pass++; iy = yStart[pass]; }
            }
        }

        free(lzw); free(prefix); free(suffix); free(stk); free(idxOut);
        *outW = sw; *outH = sh; *outBgra = bgra;
        return 1;
    }
    return 0;
}

/* ============================================================================
 * 6. BMP Decoder (8-bit paletted, 24-bit, 32-bit)
 * ============================================================================ */
static int decode_bmp(const img_u8* data, img_u32 len, int maxDim,
                      int* outW, int* outH, img_u8** outBgra)
{
    if (len < 54 || data[0] != 'B' || data[1] != 'M') return 0;
    img_u32 pixOff = rd_le32(data + 10);
    img_u32 dibSz  = rd_le32(data + 14);
    int w = (int)rd_le32(data + 18);
    int h = (int)rd_le32(data + 22);
    img_u16 bpp = rd_le16(data + 28);
    img_u32 comp = rd_le32(data + 30);
    int topDown = 0;
    if (h < 0) { topDown = 1; h = -h; }
    if (comp != 0 || too_big(w, h, maxDim) || (bpp != 8 && bpp != 24 && bpp != 32))
        return 0;
    img_u32 stride = (img_u32)(((w * bpp + 31) / 32) * 4);
    if (pixOff + stride * (img_u32)h > len) return 0;

    const img_u8* pal = (bpp == 8 && 14 + dibSz + 1024 <= len) ? (data + 14 + dibSz) : 0;
    img_u8* dst = (img_u8*)malloc((img_u32)w * (img_u32)h * 4);
    if (!dst) return 0;

    for (int y = 0; y < h; y++)
    {
        int sy = topDown ? y : (h - 1 - y);
        const img_u8* sr = data + pixOff + (img_u32)sy * stride;
        img_u8* dr = dst + (img_u32)y * (img_u32)w * 4;
        for (int x = 0; x < w; x++)
        {
            if (bpp == 24)
            {
                dr[x * 4 + 0] = sr[x * 3 + 0];
                dr[x * 4 + 1] = sr[x * 3 + 1];
                dr[x * 4 + 2] = sr[x * 3 + 2];
                dr[x * 4 + 3] = 255;
            }
            else if (bpp == 32)
            {
                dr[x * 4 + 0] = sr[x * 4 + 0];
                dr[x * 4 + 1] = sr[x * 4 + 1];
                dr[x * 4 + 2] = sr[x * 4 + 2];
                dr[x * 4 + 3] = 255;
            }
            else if (bpp == 8 && pal)
            {
                const img_u8* pe = pal + sr[x] * 4;
                dr[x * 4 + 0] = pe[0]; dr[x * 4 + 1] = pe[1]; dr[x * 4 + 2] = pe[2]; dr[x * 4 + 3] = 255;
            }
        }
    }
    *outW = w; *outH = h; *outBgra = dst;
    return 1;
}

/* ============================================================================
 * 7. Unified Auto-Detect Entry Point
 * ============================================================================ */
IMG_WEBP img_webp_decoder;
int img_is_webp(const img_u8* data, img_u32 len)
{
    return data && len > 20 && memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, "WEBP", 4) == 0;
}

void img_shrink(img_u8** bgra, int* w, int* h, int maxDim, img_u32 maxPixels)
{
    int W = *w, H = *h, nw = W, nh = H;
    const img_u8* s = *bgra;
    if (!s || W <= 0 || H <= 0 || maxDim <= 0) return;
    if (nw > maxDim) { nh = (int)((long long)nh * maxDim / nw); nw = maxDim; }
    if (nh > maxDim) { nw = (int)((long long)nw * maxDim / nh); nh = maxDim; }
    while ((unsigned long long)nw * (unsigned)nh > maxPixels && nw > 1)
    {
        int step = nw / 64 + 1;
        nw -= step; nh = (int)((long long)H * nw / W);
    }
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    if (nw >= W && nh >= H) return;
    img_u8* out = (img_u8*)malloc((size_t)nw * (size_t)nh * 4);
    if (!out) return;
    for (int y = 0; y < nh; y++)
    {
        int y0 = (int)((long long)y * H / nh), y1 = (int)((long long)(y + 1) * H / nh);
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < nw; x++)
        {
            int x0 = (int)((long long)x * W / nw), x1 = (int)((long long)(x + 1) * W / nw);
            unsigned long long c0 = 0, c1 = 0, c2 = 0, c3 = 0, n;
            if (x1 <= x0) x1 = x0 + 1;
            n = (unsigned long long)(x1 - x0) * (unsigned)(y1 - y0);
            for (int v = y0; v < y1; v++)
            {
                const img_u8* p = s + ((size_t)v * (size_t)W + (size_t)x0) * 4;
                for (int u = x0; u < x1; u++, p += 4) { c0 += p[0]; c1 += p[1]; c2 += p[2]; c3 += p[3]; }
            }
            img_u8* d = out + ((size_t)y * (size_t)nw + (size_t)x) * 4;
            d[0] = (img_u8)(c0 / n); d[1] = (img_u8)(c1 / n); d[2] = (img_u8)(c2 / n); d[3] = (img_u8)(c3 / n);
        }
    }
    free(*bgra);
    *bgra = out; *w = nw; *h = nh;
}

int img_decode_any(const img_u8* data, img_u32 len, int maxDim, img_u32 bgColorRef,
                   int* outW, int* outH, img_u8** outBgra, const char** outFmtName)
{
    if (!data || len < 8 || !outW || !outH || !outBgra) return 0;
    if (maxDim <= 0) maxDim = 1024;
    if (data[0] == 137 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G')
    {
        if (outFmtName) *outFmtName = "PNG";
        return decode_png(data, len, maxDim, bgColorRef, outW, outH, outBgra);
    }
    if (data[0] == 0xFF && data[1] == 0xD8)
    {
        if (outFmtName) *outFmtName = "JPEG";
        return decode_jpeg(data, len, maxDim, outW, outH, outBgra);
    }
    if (data[0] == 'G' && data[1] == 'I' && data[2] == 'F' && data[3] == '8')
    {
        if (outFmtName) *outFmtName = "GIF";
        return decode_gif(data, len, maxDim, bgColorRef, outW, outH, outBgra);
    }
    if (data[0] == 'B' && data[1] == 'M')
    {
        if (outFmtName) *outFmtName = "BMP";
        return decode_bmp(data, len, maxDim, outW, outH, outBgra);
    }
    if (img_webp_decoder && img_is_webp(data, len))
    {
        if (outFmtName) *outFmtName = "WEBP";
        return img_webp_decoder(data, len, maxDim, 0, bgColorRef, outW, outH, outBgra, 0);
    }
    return 0;
}
