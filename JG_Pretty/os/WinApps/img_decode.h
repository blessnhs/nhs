#ifndef __WINAPPS_IMG_DECODE_H__
#define __WINAPPS_IMG_DECODE_H__

typedef unsigned char  img_u8;
typedef unsigned short img_u16;
typedef unsigned int   img_u32;

/* Decode raw RFC 1951 DEFLATE / RFC 1950 zlib / RFC 1952 gzip streams.
 * Caller must free(*outBuf). Returns 1 on success, 0 on failure. */
int img_inflate_raw(const img_u8* src, img_u32 srcLen, img_u8** outBuf, img_u32* outLen, img_u32 maxOut);
int img_zlib_decompress(const img_u8* src, img_u32 srcLen, img_u8** outBuf, img_u32* outLen, img_u32 maxOut);
int img_gzip_decompress(const img_u8* src, img_u32 srcLen, img_u8** outBuf, img_u32* outLen, img_u32 maxOut);

/* Base64 decoder (ignores whitespace). Caller must free(*outBuf). */
int img_base64_decode(const char* b64, img_u32 b64Len, img_u8** outBuf, img_u32* outLen);

/* Auto-detect & decode PNG, JPEG, GIF, BMP (or WebP, see img_webp_decoder) into top-down 32-bit BGRA pixels.
 * bgColorRef is Win32 RGB(r,g,b) used to alpha-blend transparent PNG/GIF pixels cleanly.
 * Caller must free(*outBgra). Returns 1 on success, 0 on failure or when a side is longer than maxDim. */
int img_decode_any(const img_u8* data, img_u32 len, int maxDim, img_u32 bgColorRef,
                   int* outW, int* outH, img_u8** outBgra, const char** outFmtName);

/* WebP comes from web_webp.c; a program that wants it sets this to img_webp. keepAlpha: keeps the transparency
 * (premultiplied pixels) and *alpha says whether there is any. */
typedef int (*IMG_WEBP)(const img_u8* data, img_u32 len, int maxDim, int keepAlpha, img_u32 bgColorRef,
                        int* outW, int* outH, img_u8** outBgra, int* alpha);
extern IMG_WEBP img_webp_decoder;
int img_webp(const img_u8* data, img_u32 len, int maxDim, int keepAlpha, img_u32 bgColorRef,
             int* outW, int* outH, img_u8** outBgra, int* alpha);
int img_is_webp(const img_u8* data, img_u32 len);

/* Makes a picture smaller until its sides are at most maxDim and it has at most maxPixels. Does nothing to a small one. */
#define IMG_ANY_DIM 32767
void img_shrink(img_u8** bgra, int* w, int* h, int maxDim, img_u32 maxPixels);

#endif /* __WINAPPS_IMG_DECODE_H__ */
