/*
 * tls_client.c - Self-contained Freestanding TLS 1.3 & TLS 1.2 Client
 *
 * Implements:
 *   - SHA-256, HMAC-SHA256, HKDF-SHA256 (RFC 8446), TLS 1.2 PRF-SHA256 (RFC 5246)
 *   - X25519 ECDH key exchange (RFC 7748, 16-limb 25519 field arithmetic)
 *   - AES-128-GCM (FIPS 197 + NIST SP 800-38D)
 *   - ChaCha20-Poly1305 (RFC 8439)
 *   - Full TLS 1.3 (RFC 8446) + TLS 1.2 (RFC 5246) handshake & encrypted record layer
 *
 * Compiles cleanly both as Win64 PE32+ freestanding (clang -target x86_64-unknown-windows)
 * and native POSIX C for host unit testing.
 */

#include "tls_client.h"

#ifdef TLS_HOST_TEST
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#else
typedef unsigned long long size_t;
#define DLLIMP __declspec(dllimport)
DLLIMP void*  malloc(size_t sz);
DLLIMP void*  calloc(size_t n, size_t sz);
DLLIMP void   free(void* p);
DLLIMP void*  memcpy(void* d, const void* s, size_t n);
DLLIMP void*  memmove(void* d, const void* s, size_t n);
DLLIMP void*  memset(void* d, int v, size_t n);
DLLIMP int    memcmp(const void* a, const void* b, size_t n);
DLLIMP char*  strchr(const char* s, int c);
DLLIMP size_t strlen(const char* s);
DLLIMP int    snprintf(char* buf, size_t cap, const char* fmt, ...);
#endif

static void tls_err(char* buf, int cap, const char* msg)
{
    if (!buf || cap <= 0) return;
    snprintf(buf, (size_t)cap, "%s", msg ? msg : "TLS error");
}

static tls_u32 rd_be32(const tls_u8* p)
{
    return ((tls_u32)p[0] << 24) | ((tls_u32)p[1] << 16) | ((tls_u32)p[2] << 8) | (tls_u32)p[3];
}
static tls_u64 rd_be64(const tls_u8* p)
{
    return ((tls_u64)rd_be32(p) << 32) | (tls_u64)rd_be32(p + 4);
}
static tls_u16 rd_be16(const tls_u8* p)
{
    return (tls_u16)(((tls_u16)p[0] << 8) | (tls_u16)p[1]);
}
static void wr_be16(tls_u8* p, tls_u16 v)
{
    p[0] = (tls_u8)(v >> 8);
    p[1] = (tls_u8)(v & 0xFF);
}
static void wr_be24(tls_u8* p, tls_u32 v)
{
    p[0] = (tls_u8)((v >> 16) & 0xFF);
    p[1] = (tls_u8)((v >> 8) & 0xFF);
    p[2] = (tls_u8)(v & 0xFF);
}
static void wr_be32(tls_u8* p, tls_u32 v)
{
    p[0] = (tls_u8)(v >> 24);
    p[1] = (tls_u8)((v >> 16) & 0xFF);
    p[2] = (tls_u8)((v >> 8) & 0xFF);
    p[3] = (tls_u8)(v & 0xFF);
}
static void wr_be64(tls_u8* p, tls_u64 v)
{
    wr_be32(p, (tls_u32)(v >> 32));
    wr_be32(p + 4, (tls_u32)(v & 0xFFFFFFFFU));
}
static tls_u32 rd_le32(const tls_u8* p)
{
    return (tls_u32)p[0] | ((tls_u32)p[1] << 8) | ((tls_u32)p[2] << 16) | ((tls_u32)p[3] << 24);
}
static void wr_le32(tls_u8* p, tls_u32 v)
{
    p[0] = (tls_u8)(v & 0xFF);
    p[1] = (tls_u8)((v >> 8) & 0xFF);
    p[2] = (tls_u8)((v >> 16) & 0xFF);
    p[3] = (tls_u8)((v >> 24) & 0xFF);
}
static void wr_le64(tls_u8* p, tls_u64 v)
{
    wr_le32(p, (tls_u32)(v & 0xFFFFFFFFU));
    wr_le32(p + 4, (tls_u32)(v >> 32));
}

/* ============================================================================
 * 1. SHA-256 & HMAC-SHA256
 * ============================================================================ */
typedef struct {
    tls_u32 h[8];
    tls_u64 total;
    tls_u8  buf[64];
    tls_u32 bufLen;
} SHA256_CTX;

static const tls_u32 k_sha256[64] = {
    0x428a2f98U,0x71374491U,0xb5c0fbcfU,0xe9b5dba5U,0x3956c25bU,0x59f111f1U,0x923f82a4U,0xab1c5ed5U,
    0xd807aa98U,0x12835b01U,0x243185beU,0x550c7dc3U,0x72be5d74U,0x80deb1feU,0x9bdc06a7U,0xc19bf174U,
    0xe49b69c1U,0xefbe4786U,0x0fc19dc6U,0x240ca1ccU,0x2de92c6fU,0x4a7484aaU,0x5cb0a9dcU,0x76f988daU,
    0x983e5152U,0xa831c66dU,0xb00327c8U,0xbf597fc7U,0xc6e00bf3U,0xd5a79147U,0x06ca6351U,0x14292967U,
    0x27b70a85U,0x2e1b2138U,0x4d2c6dfcU,0x53380d13U,0x650a7354U,0x766a0abbU,0x81c2c92eU,0x92722c85U,
    0xa2bfe8a1U,0xa81a664bU,0xc24b8b70U,0xc76c51a3U,0xd192e819U,0xd6990624U,0xf40e3585U,0x106aa070U,
    0x19a4c116U,0x1e376c08U,0x2748774cU,0x34b0bcb5U,0x391c0cb3U,0x4ed8aa4aU,0x5b9cca4fU,0x682e6ff3U,
    0x748f82eeU,0x78a5636fU,0x84c87814U,0x8cc70208U,0x90befffaU,0xa4506cebU,0xbef9a3f7U,0xc67178f2U
};

static tls_u32 rotr32(tls_u32 x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha256_init(SHA256_CTX* c)
{
    c->h[0] = 0x6a09e667U; c->h[1] = 0xbb67ae85U; c->h[2] = 0x3c6ef372U; c->h[3] = 0xa54ff53aU;
    c->h[4] = 0x510e527fU; c->h[5] = 0x9b05688cU; c->h[6] = 0x1f83d9abU; c->h[7] = 0x5be0cd19U;
    c->total = 0; c->bufLen = 0;
}

static void sha256_compress(SHA256_CTX* c, const tls_u8 blk[64])
{
    tls_u32 w[64];
    for (int i = 0; i < 16; i++) w[i] = rd_be32(blk + i * 4);
    for (int i = 16; i < 64; i++)
    {
        tls_u32 s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        tls_u32 s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    tls_u32 a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3];
    tls_u32 e = c->h[4], f = c->h[5], g = c->h[6], h = c->h[7];
    for (int i = 0; i < 64; i++)
    {
        tls_u32 S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        tls_u32 ch = (e & f) ^ ((~e) & g);
        tls_u32 t1 = h + S1 + ch + k_sha256[i] + w[i];
        tls_u32 S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        tls_u32 mj = (a & b) ^ (a & cc) ^ (b & cc);
        tls_u32 t2 = S0 + mj;
        h = g; g = f; f = e; e = d + t1;
        d = cc; cc = b; b = a; a = t1 + t2;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
    c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}

static void sha256_update(SHA256_CTX* c, const tls_u8* data, tls_u32 len)
{
    c->total += len;
    while (len > 0)
    {
        if (c->bufLen == 0 && len >= 64)
        {
            sha256_compress(c, data);
            data += 64; len -= 64;
        }
        else
        {
            tls_u32 take = 64 - c->bufLen;
            if (take > len) take = len;
            memcpy(c->buf + c->bufLen, data, take);
            c->bufLen += take; data += take; len -= take;
            if (c->bufLen == 64) { sha256_compress(c, c->buf); c->bufLen = 0; }
        }
    }
}

static void sha256_final(const SHA256_CTX* orig, tls_u8 out[32])
{
    SHA256_CTX c = *orig;
    tls_u64 bits = c.total * 8ULL;
    tls_u8 pad = 0x80;
    sha256_update(&c, &pad, 1);
    tls_u8 z = 0;
    while (c.bufLen != 56) sha256_update(&c, &z, 1);
    tls_u8 lenBe[8];
    wr_be64(lenBe, bits);
    sha256_update(&c, lenBe, 8);
    for (int i = 0; i < 8; i++) wr_be32(out + i * 4, c.h[i]);
}

static void sha256_once(const tls_u8* data, tls_u32 len, tls_u8 out[32])
{
    SHA256_CTX c;
    sha256_init(&c);
    sha256_update(&c, data, len);
    sha256_final(&c, out);
}

static void hmac_sha256(const tls_u8* key, tls_u32 klen, const tls_u8* msg, tls_u32 mlen, tls_u8 out[32])
{
    tls_u8 kpad[64];
    memset(kpad, 0, 64);
    if (klen > 64) sha256_once(key, klen, kpad);
    else memcpy(kpad, key, klen);

    tls_u8 ipad[64], opad[64];
    for (int i = 0; i < 64; i++) { ipad[i] = kpad[i] ^ 0x36; opad[i] = kpad[i] ^ 0x5c; }

    SHA256_CTX c;
    tls_u8 inner[32];
    sha256_init(&c); sha256_update(&c, ipad, 64); sha256_update(&c, msg, mlen); sha256_final(&c, inner);
    sha256_init(&c); sha256_update(&c, opad, 64); sha256_update(&c, inner, 32); sha256_final(&c, out);
}

/* HKDF-SHA256 (RFC 5869 & RFC 8446 Section 7.1) */
static void hkdf_extract(const tls_u8* salt, tls_u32 slen, const tls_u8* ikm, tls_u32 ilen, tls_u8 prk[32])
{
    static const tls_u8 z32[32] = { 0 };
    if (!salt || slen == 0) { salt = z32; slen = 32; }
    if (!ikm || ilen == 0)  { ikm = z32;  ilen = 32; }
    hmac_sha256(salt, slen, ikm, ilen, prk);
}

static void hkdf_expand_label(const tls_u8 secret[32], const char* label,
                              const tls_u8* ctx, tls_u32 ctxLen, tls_u8* out, tls_u32 outLen)
{
    /* HkdfLabel: uint16 length, opaque label<7..255> = "tls13 " + label, opaque context<0..255> */
    tls_u8 info[160];
    tls_u32 llen = (tls_u32)strlen(label);
    tls_u32 fullLlen = 6 + llen;
    tls_u32 pos = 0;
    wr_be16(info + pos, (tls_u16)outLen); pos += 2;
    info[pos++] = (tls_u8)fullLlen;
    memcpy(info + pos, "tls13 ", 6); pos += 6;
    memcpy(info + pos, label, llen); pos += llen;
    info[pos++] = (tls_u8)ctxLen;
    if (ctxLen > 0) { memcpy(info + pos, ctx, ctxLen); pos += ctxLen; }

    tls_u8 t[32], blk[200];
    tls_u32 tlen = 0, copied = 0;
    for (tls_u8 ctr = 1; copied < outLen; ctr++)
    {
        tls_u32 bp = 0;
        if (tlen > 0) { memcpy(blk + bp, t, tlen); bp += tlen; }
        memcpy(blk + bp, info, pos); bp += pos;
        blk[bp++] = ctr;
        hmac_sha256(secret, 32, blk, bp, t);
        tlen = 32;
        tls_u32 take = outLen - copied;
        if (take > 32) take = 32;
        memcpy(out + copied, t, take);
        copied += take;
    }
}

static void tls13_derive_secret(const tls_u8 secret[32], const char* label,
                                const SHA256_CTX* transcript, tls_u8 out[32])
{
    tls_u8 h[32];
    if (transcript) sha256_final(transcript, h);
    else sha256_once((const tls_u8*)"", 0, h);
    hkdf_expand_label(secret, label, h, 32, out, 32);
}

/* TLS 1.2 PRF-SHA256 (RFC 5246) */
static void tls12_prf(const tls_u8* secret, tls_u32 slen, const char* label,
                      const tls_u8* seed, tls_u32 seedLen, tls_u8* out, tls_u32 outLen)
{
    tls_u32 llen = (tls_u32)strlen(label);
    tls_u8 lseed[160];
    memcpy(lseed, label, llen);
    memcpy(lseed + llen, seed, seedLen);
    tls_u32 lsLen = llen + seedLen;

    tls_u8 A[32], buf[200], p[32];
    hmac_sha256(secret, slen, lseed, lsLen, A); /* A(1) */
    tls_u32 copied = 0;
    while (copied < outLen)
    {
        memcpy(buf, A, 32);
        memcpy(buf + 32, lseed, lsLen);
        hmac_sha256(secret, slen, buf, 32 + lsLen, p);
        tls_u32 take = outLen - copied;
        if (take > 32) take = 32;
        memcpy(out + copied, p, take);
        copied += take;
        if (copied < outLen) hmac_sha256(secret, slen, A, 32, A);
    }
}

/* ============================================================================
 * 2. X25519 (RFC 7748 — TweetNaCl 16x64-bit Field Arithmetic)
 * ============================================================================ */
typedef long long gf[16];

static void gf_set(gf o, const tls_u8 n[32])
{
    for (int i = 0; i < 16; i++) o[i] = (long long)n[2 * i] + ((long long)n[2 * i + 1] << 8);
    o[15] &= 0x7FFF;
}

static void gf_carry(gf o)
{
    for (int i = 0; i < 16; i++)
    {
        o[i] += (1LL << 16);
        long long c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c << 16;
    }
}

static void gf_cswap(gf p, gf q, int b)
{
    long long c = ~(long long)(b - 1);
    for (int i = 0; i < 16; i++)
    {
        long long t = c & (p[i] ^ q[i]);
        p[i] ^= t; q[i] ^= t;
    }
}

static void gf_add(gf o, const gf a, const gf b) { for (int i = 0; i < 16; i++) o[i] = a[i] + b[i]; }
static void gf_sub(gf o, const gf a, const gf b) { for (int i = 0; i < 16; i++) o[i] = a[i] - b[i]; }

static void gf_mul(gf o, const gf a, const gf b)
{
    long long t[31];
    for (int i = 0; i < 31; i++) t[i] = 0;
    for (int i = 0; i < 16; i++)
        for (int j = 0; j < 16; j++)
            t[i + j] += a[i] * b[j];
    for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; i++) o[i] = t[i];
    gf_carry(o); gf_carry(o);
}

static void gf_sq(gf o, const gf a) { gf_mul(o, a, a); }

static void gf_inv(gf o, const gf i)
{
    gf c;
    for (int a = 0; a < 16; a++) c[a] = i[a];
    for (int a = 253; a >= 0; a--)
    {
        gf_sq(c, c);
        if (a != 2 && a != 4) gf_mul(c, c, i);
    }
    for (int a = 0; a < 16; a++) o[a] = c[a];
}

static void gf_pack(tls_u8 o[32], const gf n)
{
    gf m, t;
    for (int i = 0; i < 16; i++) t[i] = n[i];
    gf_carry(t); gf_carry(t); gf_carry(t);
    for (int j = 0; j < 2; j++)
    {
        m[0] = t[0] - 0xFFED;
        for (int i = 1; i < 15; i++)
        {
            m[i] = t[i] - 0xFFFF - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xFFFF;
        }
        m[15] = t[15] - 0x7FFF - ((m[14] >> 16) & 1);
        int b = (int)((m[15] >> 16) & 1);
        m[14] &= 0xFFFF;
        gf_cswap(t, m, 1 - b);
    }
    for (int i = 0; i < 16; i++)
    {
        o[2 * i]     = (tls_u8)(t[i] & 0xFF);
        o[2 * i + 1] = (tls_u8)(t[i] >> 8);
    }
}

static void x25519(tls_u8 out[32], const tls_u8 scalar[32], const tls_u8 point[32])
{
    tls_u8 z[32];
    memcpy(z, scalar, 32);
    z[0] &= 248; z[31] = (tls_u8)((z[31] & 127) | 64);

    gf x, a, b, c, d, e, f;
    static const gf k121665 = { 0xDB41, 1, 0,0,0,0,0,0,0,0,0,0,0,0,0,0 };
    gf_set(x, point);
    for (int i = 0; i < 16; i++) { a[i] = 0; b[i] = x[i]; c[i] = 0; d[i] = 0; }
    a[0] = 1; d[0] = 1;

    for (int i = 254; i >= 0; i--)
    {
        int r = (z[i >> 3] >> (i & 7)) & 1;
        gf_cswap(a, b, r); gf_cswap(c, d, r);
        gf_add(e, a, c); gf_sub(a, a, c);
        gf_add(c, b, d); gf_sub(b, b, d);
        gf_sq(d, e);     gf_sq(f, a);
        gf_mul(a, c, a); gf_mul(c, b, e);
        gf_add(e, a, c); gf_sub(a, a, c);
        gf_sq(b, a);     gf_sub(c, d, f);
        gf_mul(a, c, k121665); gf_add(a, a, d);
        gf_mul(c, c, a); gf_mul(a, d, f);
        gf_mul(d, b, x); gf_sq(b, e);
        gf_cswap(a, b, r); gf_cswap(c, d, r);
    }
    gf_inv(c, c);
    gf_mul(a, a, c);
    gf_pack(out, a);
}

static void x25519_pubkey(tls_u8 pub[32], const tls_u8 priv[32])
{
    tls_u8 base[32];
    memset(base, 0, 32);
    base[0] = 9;
    x25519(pub, priv, base);
}

/* ============================================================================
 * 3. AES-128 & AES-128-GCM (FIPS 197 + NIST SP 800-38D)
 * ============================================================================ */
static const tls_u8 k_sbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static const tls_u8 k_rcon[10] = { 0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36 };

static void aes128_expand_key(const tls_u8 key[16], tls_u8 rk[176])
{
    memcpy(rk, key, 16);
    for (int i = 4; i < 44; i++)
    {
        tls_u8 t[4];
        memcpy(t, rk + (i - 1) * 4, 4);
        if ((i & 3) == 0)
        {
            tls_u8 x = t[0];
            t[0] = k_sbox[t[1]] ^ k_rcon[i / 4 - 1];
            t[1] = k_sbox[t[2]];
            t[2] = k_sbox[t[3]];
            t[3] = k_sbox[x];
        }
        for (int j = 0; j < 4; j++) rk[i * 4 + j] = rk[(i - 4) * 4 + j] ^ t[j];
    }
}

static tls_u8 xtime(tls_u8 x) { return (tls_u8)((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }

static void aes128_encrypt_block(const tls_u8 rk[176], const tls_u8 in[16], tls_u8 out[16])
{
    tls_u8 s[16];
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ rk[i];
    for (int r = 1; r <= 10; r++)
    {
        for (int i = 0; i < 16; i++) s[i] = k_sbox[s[i]];
        tls_u8 t;
        t = s[1]; s[1] = s[5]; s[5] = s[9];  s[9]  = s[13]; s[13] = t;
        t = s[2]; s[2] = s[10]; s[10] = t;   t = s[6]; s[6] = s[14]; s[14] = t;
        t = s[15]; s[15] = s[11]; s[11] = s[7]; s[7] = s[3]; s[3] = t;
        if (r < 10)
        {
            for (int c = 0; c < 4; c++)
            {
                int i = c * 4;
                tls_u8 a = s[i], b = s[i + 1], cc = s[i + 2], d = s[i + 3];
                tls_u8 u = a ^ b ^ cc ^ d;
                s[i]     ^= u ^ xtime(a ^ b);
                s[i + 1] ^= u ^ xtime(b ^ cc);
                s[i + 2] ^= u ^ xtime(cc ^ d);
                s[i + 3] ^= u ^ xtime(d ^ a);
            }
        }
        const tls_u8* k = rk + r * 16;
        for (int i = 0; i < 16; i++) s[i] ^= k[i];
    }
    memcpy(out, s, 16);
}

/* Fast 64-bit 4-bit Shoup table GHASH (NIST SP 800-38D) — ~30-40x faster than bit-by-bit */
typedef struct {
    tls_u64 hi[16];
    tls_u64 lo[16];
} GHASH_TBL;

static const tls_u16 g_ghashR4[16] = {
    0x0000, 0x1C20, 0x3840, 0x2460, 0x7080, 0x6CA0, 0x48C0, 0x54E0,
    0xE100, 0xFD20, 0xD940, 0xC560, 0x9180, 0x8DA0, 0xA9C0, 0xB5E0
};

static void ghash_init_table(GHASH_TBL* t, const tls_u8 H[16])
{
    tls_u64 hh = rd_be64(H);
    tls_u64 hl = rd_be64(H + 8);
    t->hi[0] = 0; t->lo[0] = 0;
    t->hi[8] = hh; t->lo[8] = hl;
    for (int p = 4; p >= 1; p >>= 1)
    {
        tls_u64 ph = t->hi[p << 1], pl = t->lo[p << 1];
        tls_u64 lsb = pl & 1ULL;
        t->lo[p] = (pl >> 1) | (ph << 63);
        t->hi[p] = (ph >> 1) ^ (lsb ? 0xE100000000000000ULL : 0ULL);
    }
    for (int i = 2; i < 16; i <<= 1)
    {
        for (int j = 1; j < i; j++)
        {
            t->hi[i + j] = t->hi[i] ^ t->hi[j];
            t->lo[i + j] = t->lo[i] ^ t->lo[j];
        }
    }
}

static void ghash_mul_fast(tls_u8 X[16], const GHASH_TBL* t)
{
    tls_u64 zh = 0, zl = 0;
    for (int i = 15; i >= 0; i--)
    {
        tls_u8 b = X[i];
        tls_u32 loN = b & 0x0FU;
        tls_u32 hiN = (b >> 4) & 0x0FU;

        tls_u32 rem = (tls_u32)(zl & 0x0FULL);
        zl = (zl >> 4) | (zh << 60);
        zh = (zh >> 4) ^ ((tls_u64)g_ghashR4[rem] << 48);
        zh ^= t->hi[loN]; zl ^= t->lo[loN];

        rem = (tls_u32)(zl & 0x0FULL);
        zl = (zl >> 4) | (zh << 60);
        zh = (zh >> 4) ^ ((tls_u64)g_ghashR4[rem] << 48);
        zh ^= t->hi[hiN]; zl ^= t->lo[hiN];
    }
    wr_be64(X, zh);
    wr_be64(X + 8, zl);
}

static void ghash_update(tls_u8 Y[16], const GHASH_TBL* t, const tls_u8* data, tls_u32 len)
{
    while (len > 0)
    {
        tls_u32 take = (len >= 16) ? 16 : len;
        for (tls_u32 i = 0; i < take; i++) Y[i] ^= data[i];
        ghash_mul_fast(Y, t);
        data += take; len -= take;
    }
}

static void aes128_gcm_crypt(const tls_u8 key[16], const tls_u8 nonce[12],
                             const tls_u8* aad, tls_u32 aadLen,
                             const tls_u8* in, tls_u8* out, tls_u32 len,
                             tls_u8 tag[16], int encrypt)
{
    tls_u8 rk[176], H[16], J0[16], ctr[16], ks[16], Y[16];
    GHASH_TBL gtbl;
    aes128_expand_key(key, rk);
    memset(H, 0, 16);
    aes128_encrypt_block(rk, H, H);
    ghash_init_table(&gtbl, H);

    memcpy(J0, nonce, 12);
    J0[12] = 0; J0[13] = 0; J0[14] = 0; J0[15] = 1;
    memcpy(ctr, J0, 16);

    memset(Y, 0, 16);
    ghash_update(Y, &gtbl, aad, aadLen);
    if (!encrypt) ghash_update(Y, &gtbl, in, len);

    tls_u32 off = 0;
    while (off < len)
    {
        tls_u32 cv = rd_be32(ctr + 12) + 1;
        wr_be32(ctr + 12, cv);
        aes128_encrypt_block(rk, ctr, ks);
        tls_u32 take = len - off;
        if (take > 16) take = 16;
        for (tls_u32 i = 0; i < take; i++) out[off + i] = in[off + i] ^ ks[i];
        off += take;
    }

    if (encrypt) ghash_update(Y, &gtbl, out, len);

    tls_u8 lens[16];
    wr_be64(lens, (tls_u64)aadLen * 8ULL);
    wr_be64(lens + 8, (tls_u64)len * 8ULL);
    ghash_update(Y, &gtbl, lens, 16);

    aes128_encrypt_block(rk, J0, ks);
    for (int i = 0; i < 16; i++) tag[i] = Y[i] ^ ks[i];
}

/* ============================================================================
 * 4. ChaCha20-Poly1305 (RFC 8439)
 * ============================================================================ */
static tls_u32 rotl32(tls_u32 x, int n) { return (x << n) | (x >> (32 - n)); }

#define CHACHA_QR(a,b,c,d) do { \
    a += b; d = rotl32(d ^ a, 16); \
    c += d; b = rotl32(b ^ c, 12); \
    a += b; d = rotl32(d ^ a,  8); \
    c += d; b = rotl32(b ^ c,  7); \
} while (0)

static void chacha20_block(const tls_u8 key[32], const tls_u8 nonce[12], tls_u32 counter, tls_u8 out[64])
{
    tls_u32 st[16], x[16];
    st[0] = 0x61707865U; st[1] = 0x3320646eU; st[2] = 0x79622d32U; st[3] = 0x6b206574U;
    for (int i = 0; i < 8; i++) st[4 + i] = rd_le32(key + i * 4);
    st[12] = counter;
    st[13] = rd_le32(nonce + 0);
    st[14] = rd_le32(nonce + 4);
    st[15] = rd_le32(nonce + 8);
    memcpy(x, st, sizeof(st));
    for (int i = 0; i < 10; i++)
    {
        CHACHA_QR(x[0], x[4], x[8],  x[12]);
        CHACHA_QR(x[1], x[5], x[9],  x[13]);
        CHACHA_QR(x[2], x[6], x[10], x[14]);
        CHACHA_QR(x[3], x[7], x[11], x[15]);
        CHACHA_QR(x[0], x[5], x[10], x[15]);
        CHACHA_QR(x[1], x[6], x[11], x[12]);
        CHACHA_QR(x[2], x[7], x[8],  x[13]);
        CHACHA_QR(x[3], x[4], x[9],  x[14]);
    }
    for (int i = 0; i < 16; i++) wr_le32(out + i * 4, x[i] + st[i]);
}

/* Poly1305 (26-bit limb arithmetic — RFC 8439) */
typedef struct {
    tls_u32 r[5], h[5], pad[4];
} POLY1305_CTX;

static void poly1305_init(POLY1305_CTX* st, const tls_u8 key[32])
{
    tls_u32 t0 = rd_le32(key + 0)  & 0x0FFFFFFFU;
    tls_u32 t1 = rd_le32(key + 4)  & 0x0FFFFFFCU;
    tls_u32 t2 = rd_le32(key + 8)  & 0x0FFFFFFCU;
    tls_u32 t3 = rd_le32(key + 12) & 0x0FFFFFFCU;
    st->r[0] = (t0) & 0x3FFFFFFU;
    st->r[1] = ((t0 >> 26) | (t1 << 6))  & 0x3FFFFFFU;
    st->r[2] = ((t1 >> 20) | (t2 << 12)) & 0x3FFFFFFU;
    st->r[3] = ((t2 >> 14) | (t3 << 18)) & 0x3FFFFFFU;
    st->r[4] = (t3 >> 8);
    for (int i = 0; i < 5; i++) st->h[i] = 0;
    for (int i = 0; i < 4; i++) st->pad[i] = rd_le32(key + 16 + i * 4);
}

static void poly1305_block(POLY1305_CTX* st, const tls_u8* m, tls_u32 mlen)
{
    tls_u8 b[17];
    memset(b, 0, sizeof(b));
    memcpy(b, m, mlen);
    b[mlen] = 1;
    tls_u32 t0 = rd_le32(b + 0), t1 = rd_le32(b + 4), t2 = rd_le32(b + 8), t3 = rd_le32(b + 12);
    tls_u32 h0 = st->h[0] + (t0 & 0x3FFFFFFU);
    tls_u32 h1 = st->h[1] + (((t0 >> 26) | (t1 << 6)) & 0x3FFFFFFU);
    tls_u32 h2 = st->h[2] + (((t1 >> 20) | (t2 << 12)) & 0x3FFFFFFU);
    tls_u32 h3 = st->h[3] + (((t2 >> 14) | (t3 << 18)) & 0x3FFFFFFU);
    tls_u32 h4 = st->h[4] + (t3 >> 8) + ((tls_u32)b[16] << 24);

    tls_u32 r0 = st->r[0], r1 = st->r[1], r2 = st->r[2], r3 = st->r[3], r4 = st->r[4];
    tls_u32 s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;

    tls_u64 d0 = (tls_u64)h0*r0 + (tls_u64)h1*s4 + (tls_u64)h2*s3 + (tls_u64)h3*s2 + (tls_u64)h4*s1;
    tls_u64 d1 = (tls_u64)h0*r1 + (tls_u64)h1*r0 + (tls_u64)h2*s4 + (tls_u64)h3*s3 + (tls_u64)h4*s2;
    tls_u64 d2 = (tls_u64)h0*r2 + (tls_u64)h1*r1 + (tls_u64)h2*r0 + (tls_u64)h3*s4 + (tls_u64)h4*s3;
    tls_u64 d3 = (tls_u64)h0*r3 + (tls_u64)h1*r2 + (tls_u64)h2*r1 + (tls_u64)h3*r0 + (tls_u64)h4*s4;
    tls_u64 d4 = (tls_u64)h0*r4 + (tls_u64)h1*r3 + (tls_u64)h2*r2 + (tls_u64)h3*r1 + (tls_u64)h4*r0;

    tls_u32 c;
    c = (tls_u32)(d0 >> 26); h0 = (tls_u32)d0 & 0x3FFFFFFU; d1 += c;
    c = (tls_u32)(d1 >> 26); h1 = (tls_u32)d1 & 0x3FFFFFFU; d2 += c;
    c = (tls_u32)(d2 >> 26); h2 = (tls_u32)d2 & 0x3FFFFFFU; d3 += c;
    c = (tls_u32)(d3 >> 26); h3 = (tls_u32)d3 & 0x3FFFFFFU; d4 += c;
    c = (tls_u32)(d4 >> 26); h4 = (tls_u32)d4 & 0x3FFFFFFU; h0 += c * 5;
    c = h0 >> 26; h0 &= 0x3FFFFFFU; h1 += c;

    st->h[0] = h0; st->h[1] = h1; st->h[2] = h2; st->h[3] = h3; st->h[4] = h4;
}

static void poly1305_update_padded(POLY1305_CTX* st, const tls_u8* data, tls_u32 len)
{
    static const tls_u8 z16[16] = { 0 };
    tls_u32 off = 0;
    while (off < len)
    {
        tls_u32 take = len - off;
        if (take > 16) take = 16;
        poly1305_block(st, data + off, take);
        off += take;
    }
    if (len & 15)
    {
        /* Pad to 16 bytes with zero bytes: actually RFC 8439 pads BEFORE dividing into 16-byte blocks! */
        (void)z16;
    }
}

static void poly1305_update_stream(POLY1305_CTX* st, tls_u8 rem[16], tls_u32* remLen, const tls_u8* data, tls_u32 len)
{
    while (len > 0)
    {
        if (*remLen == 0 && len >= 16)
        {
            poly1305_block(st, data, 16);
            data += 16; len -= 16;
        }
        else
        {
            tls_u32 take = 16 - *remLen;
            if (take > len) take = len;
            memcpy(rem + *remLen, data, take);
            *remLen += take; data += take; len -= take;
            if (*remLen == 16) { poly1305_block(st, rem, 16); *remLen = 0; }
        }
    }
}

static void poly1305_pad16(POLY1305_CTX* st, tls_u8 rem[16], tls_u32* remLen)
{
    if (*remLen > 0)
    {
        memset(rem + *remLen, 0, 16 - *remLen);
        poly1305_block(st, rem, 16);
        *remLen = 0;
    }
}

static void poly1305_finish(POLY1305_CTX* st, tls_u8 mac[16])
{
    tls_u32 h0 = st->h[0], h1 = st->h[1], h2 = st->h[2], h3 = st->h[3], h4 = st->h[4];
    tls_u32 c;
    c = h1 >> 26; h1 &= 0x3FFFFFFU; h2 += c;
    c = h2 >> 26; h2 &= 0x3FFFFFFU; h3 += c;
    c = h3 >> 26; h3 &= 0x3FFFFFFU; h4 += c;
    c = h4 >> 26; h4 &= 0x3FFFFFFU; h0 += c * 5;
    c = h0 >> 26; h0 &= 0x3FFFFFFU; h1 += c;

    tls_u32 g0 = h0 + 5; c = g0 >> 26; g0 &= 0x3FFFFFFU;
    tls_u32 g1 = h1 + c; c = g1 >> 26; g1 &= 0x3FFFFFFU;
    tls_u32 g2 = h2 + c; c = g2 >> 26; g2 &= 0x3FFFFFFU;
    tls_u32 g3 = h3 + c; c = g3 >> 26; g3 &= 0x3FFFFFFU;
    tls_u32 g4 = h4 + c - (1U << 26);

    tls_u32 mask = (g4 >> 31) - 1;
    g0 &= mask; g1 &= mask; g2 &= mask; g3 &= mask; g4 &= mask;
    mask = ~mask;
    h0 = (h0 & mask) | g0; h1 = (h1 & mask) | g1;
    h2 = (h2 & mask) | g2; h3 = (h3 & mask) | g3; h4 = (h4 & mask) | g4;

    tls_u64 f0 = ((tls_u64)(h0 | (h1 << 26))) + st->pad[0];
    tls_u64 f1 = ((tls_u64)((h1 >> 6) | (h2 << 20))) + st->pad[1] + (f0 >> 32);
    tls_u64 f2 = ((tls_u64)((h2 >> 12) | (h3 << 14))) + st->pad[2] + (f1 >> 32);
    tls_u64 f3 = ((tls_u64)((h3 >> 18) | (h4 << 8))) + st->pad[3] + (f2 >> 32);

    wr_le32(mac + 0,  (tls_u32)f0);
    wr_le32(mac + 4,  (tls_u32)f1);
    wr_le32(mac + 8,  (tls_u32)f2);
    wr_le32(mac + 12, (tls_u32)f3);
}

static void chacha20_poly1305_crypt(const tls_u8 key[32], const tls_u8 nonce[12],
                                    const tls_u8* aad, tls_u32 aadLen,
                                    const tls_u8* in, tls_u8* out, tls_u32 len,
                                    tls_u8 tag[16], int encrypt)
{
    (void)poly1305_update_padded;
    tls_u8 polyKey[64], ks[64];
    chacha20_block(key, nonce, 0, polyKey);

    tls_u32 off = 0, ctr = 1;
    while (off < len)
    {
        chacha20_block(key, nonce, ctr++, ks);
        tls_u32 take = len - off;
        if (take > 64) take = 64;
        for (tls_u32 i = 0; i < take; i++) out[off + i] = in[off + i] ^ ks[i];
        off += take;
    }

    POLY1305_CTX pc;
    tls_u8 rem[16]; tls_u32 remLen = 0;
    poly1305_init(&pc, polyKey);
    poly1305_update_stream(&pc, rem, &remLen, aad, aadLen);
    poly1305_pad16(&pc, rem, &remLen);
    poly1305_update_stream(&pc, rem, &remLen, encrypt ? out : in, len);
    poly1305_pad16(&pc, rem, &remLen);
    tls_u8 lens[16];
    wr_le64(lens, aadLen);
    wr_le64(lens + 8, len);
    poly1305_update_stream(&pc, rem, &remLen, lens, 16);
    poly1305_finish(&pc, tag);
}

/* ============================================================================
 * 5. Random Bytes Generator (RDTSC + Tick + SHA-256 Mixer)
 * ============================================================================ */
static tls_u32 gs_rngCounter = 1;
static tls_u8  gs_rngPool[32];

/* Pool that every call stirs: processor random numbers where they exist, and the jitter of the
 * cycle counter. The pool itself never leaves this file. */
static void tls_random(const TLS_IO* io, tls_u8* out, tls_u32 len)
{
    tls_u8 seed[128], digest[32]; tls_u32 off = 0; volatile tls_u32 work = 1; int hw = 0;
#if defined(__x86_64__)
    tls_u32 a = 1, b = 0, c = 0, d = 0;
    __asm__ volatile ("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
    hw = c >> 30 & 1;
#endif
    while (off < len || off == 0)
    {
        memcpy(seed, gs_rngPool, 32);
        for (int i = 0; i < 8; i++)
        {
            tls_u32 lo = 0, hi = 0; tls_u64 r = 0;
#if defined(__x86_64__) || defined(__i386__)
            for (int k = 0; k < 40; k++) { __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi)); work = work * 1103515245u + lo; }
#endif
#if defined(__x86_64__)
            for (int k = 0; hw && k < 10; k++) { unsigned char ok = 0; __asm__ volatile ("rdrand %0; setc %1" : "=r"(r), "=qm"(ok) : : "cc"); if (ok) break; }
#endif
            wr_le64(seed + 32 + 8 * i, r ^ ((tls_u64)hi << 32 | lo) ^ (tls_u64)work << 17);
        }
        wr_le32(seed + 96, io && io->get_tick ? io->get_tick() : 0x12345678U);
        wr_le32(seed + 100, ++gs_rngCounter);
        wr_le32(seed + 104, (tls_u32)(tls_u64)out);
        wr_le32(seed + 108, off);
        memset(seed + 112, 1, 16);
        sha256_once(seed, 128, digest);         /* what is given out */
        memset(seed + 112, 2, 16);
        sha256_once(seed, 128, gs_rngPool);     /* what stays */
        if (!len) return;
        tls_u32 take = len - off < 32 ? len - off : 32;
        memcpy(out + off, digest, take);
        off += take;
    }
}

/* ============================================================================
 * 6. TLS Record Layer & Unified TLS 1.3 / TLS 1.2 Connection Context
 * ============================================================================ */
#define TLS_REC_CCS        20
#define TLS_REC_ALERT      21
#define TLS_REC_HANDSHAKE  22
#define TLS_REC_APPDATA    23

#define TLS_CIPHER_AES128_GCM  1
#define TLS_CIPHER_CHACHA20    2

#define TLS_MAX_REC_BUF    18432

static int ct_memeq(const tls_u8* a, const tls_u8* b, int n);
#include "tls_cert.h"

struct TLS_CONN {
    TLS_IO  io;
    int     version;        /* 0x0304 (TLS 1.3) or 0x0303 (TLS 1.2) */
    int     cipherKind;     /* TLS_CIPHER_AES128_GCM or TLS_CIPHER_CHACHA20 */
    tls_u16 cipherSuite;
    char    info[48];
    char    cert[128];      /* "Verified by ..." or the reason why it was not */
    tls_u8* certMsg;        /* copy of the Certificate message; srvKey points into it */
    PUBKEY  srvKey;
    int     srvProved;      /* the server has shown that it owns srvKey */
    int     untrusted;      /* accepted by the user although the certificate is wrong */

    int     encSend;
    int     encRecv;
    tls_u8  cKey[32], cIv[12];
    tls_u8  sKey[32], sIv[12];
    tls_u64 cSeq, sSeq;

    /* Handshake transcript & keys */
    SHA256_CTX transcript;
    tls_u8  clientRandom[32];
    tls_u8  serverRandom[32];
    tls_u8  cliPriv[32], cliPub[32];
    tls_u8  ecPriv[32], ecPub[65];      /* P-256 */
    tls_u8  hsSecret[32];
    tls_u8  cHsTraffic[32], sHsTraffic[32];
    tls_u8  cAppTraffic[32], sAppTraffic[32];
    tls_u8  masterSecret[48];

    /* Decrypted application data ring buffer */
    tls_u8* appBuf;
    tls_u32 appPos;
    tls_u32 appLen;

    /* Scratch record buffers (heap allocated to keep stack tiny!) */
    tls_u8* recIn;
    tls_u8* recOut;

    /* Non-blocking partial record receive state */
    tls_u8  nbHdr[5];
    tls_u32 nbHdrGot;
    tls_u32 nbRecNeed;
    tls_u32 nbRecGot;
};

static int io_read_exact(TLS_CONN* c, tls_u8* buf, int len, tls_u32 timeoutMs)
{
    int got = 0;
    tls_u32 start = c->io.get_tick ? c->io.get_tick() : 0;
    while (got < len)
    {
        tls_u32 now = c->io.get_tick ? c->io.get_tick() : 0;
        tls_u32 rem = (now - start < timeoutMs) ? (timeoutMs - (now - start)) : 1;
        int r = c->io.io_recv(c->io.io_ctx, buf + got, len - got, rem);
        if (r > 0) got += r;
        else return -1;
    }
    return got;
}

static void build_nonce_xor(const tls_u8 iv[12], tls_u64 seq, tls_u8 out[12])
{
    memcpy(out, iv, 12);
    tls_u8 sb[8];
    wr_be64(sb, seq);
    for (int i = 0; i < 8; i++) out[4 + i] ^= sb[i];
}

static int ct_memeq(const tls_u8* a, const tls_u8* b, int n)
{
    tls_u8 diff = 0;
    for (int i = 0; i < n; i++) diff |= (a[i] ^ b[i]);
    return diff == 0;
}

static int tls_send_record(TLS_CONN* c, tls_u8 recType, const tls_u8* payload, tls_u32 len)
{
    if (!c->encSend)
    {
        c->recOut[0] = recType;
        c->recOut[1] = 0x03;
        c->recOut[2] = (recType == TLS_REC_HANDSHAKE && c->version == 0) ? 0x01 : 0x03;
        wr_be16(c->recOut + 3, (tls_u16)len);
        memcpy(c->recOut + 5, payload, len);
        return c->io.io_send(c->io.io_ctx, c->recOut, (int)(len + 5)) == (int)(len + 5) ? 0 : -1;
    }

    if (c->version == 0x0304)
    {
        /* TLS 1.3 AEAD record: inner = payload || recType */
        tls_u32 innerLen = len + 1;
        tls_u32 ctLen = innerLen + 16;
        c->recOut[0] = TLS_REC_APPDATA;
        c->recOut[1] = 0x03;
        c->recOut[2] = 0x03;
        wr_be16(c->recOut + 3, (tls_u16)ctLen);

        tls_u8* plain = c->recOut + 5 + ctLen + 16; /* temp area? no, encrypt in-place safely */
        (void)plain;
        /* Copy plaintext to recOut+5, append inner content type, encrypt in-place */
        memcpy(c->recOut + 5, payload, len);
        c->recOut[5 + len] = recType;

        tls_u8 nonce[12], tag[16];
        build_nonce_xor(c->cIv, c->cSeq++, nonce);
        if (c->cipherKind == TLS_CIPHER_AES128_GCM)
            aes128_gcm_crypt(c->cKey, nonce, c->recOut, 5, c->recOut + 5, c->recOut + 5, innerLen, tag, 1);
        else
            chacha20_poly1305_crypt(c->cKey, nonce, c->recOut, 5, c->recOut + 5, c->recOut + 5, innerLen, tag, 1);
        memcpy(c->recOut + 5 + innerLen, tag, 16);
        return c->io.io_send(c->io.io_ctx, c->recOut, (int)(5 + ctLen)) == (int)(5 + ctLen) ? 0 : -1;
    }
    else
    {
        /* TLS 1.2 AEAD record */
        tls_u8 aad[13];
        wr_be64(aad, c->cSeq);
        aad[8] = recType; aad[9] = 0x03; aad[10] = 0x03;
        wr_be16(aad + 11, (tls_u16)len);

        tls_u8 nonce[12], tag[16];
        tls_u32 totalPayload;
        if (c->cipherKind == TLS_CIPHER_AES128_GCM)
        {
            /* AES-GCM in TLS 1.2: 4-byte implicit salt + 8-byte explicit nonce sent on wire */
            memcpy(nonce, c->cIv, 4);
            wr_be64(nonce + 4, c->cSeq);
            totalPayload = 8 + len + 16;
            c->recOut[0] = recType; c->recOut[1] = 0x03; c->recOut[2] = 0x03;
            wr_be16(c->recOut + 3, (tls_u16)totalPayload);
            memcpy(c->recOut + 5, nonce + 4, 8);
            aes128_gcm_crypt(c->cKey, nonce, aad, 13, payload, c->recOut + 13, len, tag, 1);
            memcpy(c->recOut + 13 + len, tag, 16);
        }
        else
        {
            /* ChaCha20-Poly1305 in TLS 1.2 (RFC 7905): 12-byte IV XOR seq, no explicit nonce */
            build_nonce_xor(c->cIv, c->cSeq, nonce);
            totalPayload = len + 16;
            c->recOut[0] = recType; c->recOut[1] = 0x03; c->recOut[2] = 0x03;
            wr_be16(c->recOut + 3, (tls_u16)totalPayload);
            chacha20_poly1305_crypt(c->cKey, nonce, aad, 13, payload, c->recOut + 5, len, tag, 1);
            memcpy(c->recOut + 5 + len, tag, 16);
        }
        c->cSeq++;
        return c->io.io_send(c->io.io_ctx, c->recOut, (int)(5 + totalPayload)) == (int)(5 + totalPayload) ? 0 : -1;
    }
}

static int tls_decrypt_record(TLS_CONN* c, const tls_u8 hdr[5], tls_u8 rtype, tls_u16 rlen,
                              tls_u8* outType, tls_u8* outBuf, tls_u32* outLen)
{
    if (!c->encRecv || rtype == TLS_REC_CCS)
    {
        *outType = rtype;
        if (rlen > 0) memcpy(outBuf, c->recIn, rlen);
        *outLen = rlen;
        return 0;
    }

    if (c->version == 0x0304)
    {
        if (rtype == TLS_REC_ALERT) { *outType = TLS_REC_ALERT; *outLen = rlen; memcpy(outBuf, c->recIn, rlen); return 0; }
        if (rtype != TLS_REC_APPDATA || rlen < 17) return -3;
        tls_u32 ctLen = (tls_u32)rlen - 16;
        tls_u8 nonce[12], tag[16];
        build_nonce_xor(c->sIv, c->sSeq++, nonce);
        if (c->cipherKind == TLS_CIPHER_AES128_GCM)
            aes128_gcm_crypt(c->sKey, nonce, hdr, 5, c->recIn, outBuf, ctLen, tag, 0);
        else
            chacha20_poly1305_crypt(c->sKey, nonce, hdr, 5, c->recIn, outBuf, ctLen, tag, 0);
        if (!ct_memeq(tag, c->recIn + ctLen, 16)) return -4;
        /* Strip trailing zero padding to locate TLS 1.3 inner content type */
        while (ctLen > 0 && outBuf[ctLen - 1] == 0) ctLen--;
        if (ctLen == 0) return -5;
        *outType = outBuf[ctLen - 1];
        *outLen = ctLen - 1;
        return 0;
    }
    else
    {
        tls_u8 aad[13], nonce[12], tag[16];
        tls_u32 ptLen;
        if (c->cipherKind == TLS_CIPHER_AES128_GCM)
        {
            if (rlen < 24) return -3;
            ptLen = (tls_u32)rlen - 24;
            memcpy(nonce, c->sIv, 4);
            memcpy(nonce + 4, c->recIn, 8);
            wr_be64(aad, c->sSeq);
            aad[8] = rtype; aad[9] = 0x03; aad[10] = 0x03;
            wr_be16(aad + 11, (tls_u16)ptLen);
            aes128_gcm_crypt(c->sKey, nonce, aad, 13, c->recIn + 8, outBuf, ptLen, tag, 0);
            if (!ct_memeq(tag, c->recIn + 8 + ptLen, 16)) return -4;
        }
        else
        {
            if (rlen < 16) return -3;
            ptLen = (tls_u32)rlen - 16;
            build_nonce_xor(c->sIv, c->sSeq, nonce);
            wr_be64(aad, c->sSeq);
            aad[8] = rtype; aad[9] = 0x03; aad[10] = 0x03;
            wr_be16(aad + 11, (tls_u16)ptLen);
            chacha20_poly1305_crypt(c->sKey, nonce, aad, 13, c->recIn, outBuf, ptLen, tag, 0);
            if (!ct_memeq(tag, c->recIn + ptLen, 16)) return -4;
        }
        c->sSeq++;
        *outType = rtype;
        *outLen = ptLen;
        return 0;
    }
}

static int tls_recv_record(TLS_CONN* c, tls_u8* outType, tls_u8* outBuf, tls_u32* outLen, tls_u32 timeoutMs)
{
    tls_u8 hdr[5];
    if (io_read_exact(c, hdr, 5, timeoutMs) != 5) return -1;
    tls_u8 rtype = hdr[0];
    tls_u16 rlen = rd_be16(hdr + 3);
    if (rlen > TLS_MAX_REC_BUF - 32) return -2;
    if (rlen > 0 && io_read_exact(c, c->recIn, rlen, timeoutMs) != (int)rlen) return -1;
    return tls_decrypt_record(c, hdr, rtype, rlen, outType, outBuf, outLen);
}

static int tls_recv_record_nb(TLS_CONN* c, tls_u8* outType, tls_u8* outBuf, tls_u32* outLen)
{
    while (c->nbHdrGot < 5)
    {
        int r = c->io.io_recv(c->io.io_ctx, c->nbHdr + c->nbHdrGot, (int)(5 - c->nbHdrGot), 0);
        if (r > 0) c->nbHdrGot += (tls_u32)r;
        else return (r == TLS_ERR_WOULDBLOCK) ? TLS_ERR_WOULDBLOCK : -1;
    }
    if (c->nbRecNeed == 0)
    {
        tls_u16 rlen = rd_be16(c->nbHdr + 3);
        if (rlen > TLS_MAX_REC_BUF - 32) return -2;
        c->nbRecNeed = rlen;
        c->nbRecGot = 0;
    }
    while (c->nbRecGot < c->nbRecNeed)
    {
        int r = c->io.io_recv(c->io.io_ctx, c->recIn + c->nbRecGot, (int)(c->nbRecNeed - c->nbRecGot), 0);
        if (r > 0) c->nbRecGot += (tls_u32)r;
        else return (r == TLS_ERR_WOULDBLOCK) ? TLS_ERR_WOULDBLOCK : -1;
    }
    tls_u8 hdr[5];
    memcpy(hdr, c->nbHdr, 5);
    tls_u16 rlen = (tls_u16)c->nbRecNeed;
    c->nbHdrGot = 0;
    c->nbRecNeed = 0;
    c->nbRecGot = 0;
    return tls_decrypt_record(c, hdr, hdr[0], rlen, outType, outBuf, outLen);
}

static void tls13_set_keys(const tls_u8 trafficSecret[32], int cipherKind, tls_u8 key[32], tls_u8 iv[12])
{
    tls_u32 klen = (cipherKind == TLS_CIPHER_CHACHA20) ? 32 : 16;
    hkdf_expand_label(trafficSecret, "key", 0, 0, key, klen);
    hkdf_expand_label(trafficSecret, "iv",  0, 0, iv,  12);
}

/* ============================================================================
 * 7. Handshake Execution (TLS 1.3 Primary + TLS 1.2 Automatic Fallback)
 * ============================================================================ */
static tls_u32 build_client_hello(TLS_CONN* c, const char* sni, tls_u8* out)
{
    tls_u32 p = 0;
    out[p++] = 1; /* HandshakeType: client_hello */
    tls_u32 lenPos = p; p += 3;

    out[p++] = 0x03; out[p++] = 0x03; /* legacy_version = TLS 1.2 */
    memcpy(out + p, c->clientRandom, 32); p += 32;

    /* 32-byte legacy_session_id for TLS 1.3 middlebox compatibility */
    out[p++] = 32;
    tls_random(&c->io, out + p, 32); p += 32;

    /* Cipher Suites: prefer ChaCha20-Poly1305 first (fast pure-C software AEAD on x86-64 without AES-NI),
     * with fast 4-bit table AES-128-GCM as second choice */
    static const tls_u16 suites[] = {
        0x1303, /* TLS_CHACHA20_POLY1305_SHA256 */
        0x1301, /* TLS_AES_128_GCM_SHA256 */
        0xCCA8, /* TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256 */
        0xCCA9, /* TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256 */
        0xC02F, /* TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256 */
        0xC02B  /* TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256 */
    };
    wr_be16(out + p, (tls_u16)(sizeof(suites))); p += 2;
    for (int i = 0; i < (int)(sizeof(suites) / sizeof(suites[0])); i++)
    {
        wr_be16(out + p, suites[i]); p += 2;
    }

    /* Compression methods: null only */
    out[p++] = 1; out[p++] = 0;

    /* Extensions */
    tls_u32 extLenPos = p; p += 2;

    /* 1. SNI (server_name = 0x0000) — only for hostnames, not raw IPv4 literals */
    int isIp = 1;
    if (sni && sni[0])
    {
        for (const char* q = sni; *q; q++)
            if (!((*q >= '0' && *q <= '9') || *q == '.')) { isIp = 0; break; }
    }
    if (sni && sni[0] && !isIp)
    {
        tls_u16 slen = (tls_u16)strlen(sni);
        wr_be16(out + p, 0x0000); p += 2;
        wr_be16(out + p, (tls_u16)(slen + 5)); p += 2;
        wr_be16(out + p, (tls_u16)(slen + 3)); p += 2;
        out[p++] = 0x00; /* host_name */
        wr_be16(out + p, slen); p += 2;
        memcpy(out + p, sni, slen); p += slen;
    }

    /* 2. supported_versions (0x002B): TLS 1.3 (0x0304), TLS 1.2 (0x0303) */
    wr_be16(out + p, 0x002B); p += 2;
    wr_be16(out + p, 5); p += 2;
    out[p++] = 4;
    out[p++] = 0x03; out[p++] = 0x04;
    out[p++] = 0x03; out[p++] = 0x03;

    /* 3. supported_groups (0x000A): x25519 (0x001D) */
    /* P-256 and P-384 too: in TLS 1.2 a server with such a certificate refuses otherwise */
    wr_be16(out + p, 0x000A); p += 2;
    wr_be16(out + p, 8); p += 2;
    wr_be16(out + p, 6); p += 2;
    wr_be16(out + p, 0x001D); p += 2;
    wr_be16(out + p, 0x0017); p += 2;
    wr_be16(out + p, 0x0018); p += 2;

    /* 4. ec_point_formats (0x000B): uncompressed */
    wr_be16(out + p, 0x000B); p += 2;
    wr_be16(out + p, 2); p += 2;
    out[p++] = 1; out[p++] = 0;

    /* 5. signature_algorithms (0x000D) */
    static const tls_u16 sigs[] = {
        0x0403, /* ecdsa_secp256r1_sha256 */
        0x0804, /* rsa_pss_rsae_sha256 */
        0x0401, /* rsa_pkcs1_sha256 */
        0x0503, /* ecdsa_secp384r1_sha384 */
        0x0805, /* rsa_pss_rsae_sha384 */
        0x0501, /* rsa_pkcs1_sha384 */
        0x0806, /* rsa_pss_rsae_sha512 */
        0x0601  /* rsa_pkcs1_sha512 */
    };
    wr_be16(out + p, 0x000D); p += 2;
    wr_be16(out + p, (tls_u16)(2 + sizeof(sigs))); p += 2;
    wr_be16(out + p, (tls_u16)(sizeof(sigs))); p += 2;
    for (int i = 0; i < (int)(sizeof(sigs) / sizeof(sigs[0])); i++)
    {
        wr_be16(out + p, sigs[i]); p += 2;
    }

    /* 6. key_share (0x0033): X25519 and P-256 public keys */
    wr_be16(out + p, 0x0033); p += 2;
    wr_be16(out + p, 38 + 69); p += 2;
    wr_be16(out + p, 36 + 69); p += 2;
    wr_be16(out + p, 0x001D); p += 2;
    wr_be16(out + p, 32); p += 2;
    memcpy(out + p, c->cliPub, 32); p += 32;
    wr_be16(out + p, 0x0017); p += 2;
    wr_be16(out + p, 65); p += 2;
    memcpy(out + p, c->ecPub, 65); p += 65;

    /* 7. ALPN (0x0010): http/1.1 */
    wr_be16(out + p, 0x0010); p += 2;
    wr_be16(out + p, 11); p += 2;
    wr_be16(out + p, 9); p += 2;
    out[p++] = 8;
    memcpy(out + p, "http/1.1", 8); p += 8;

    wr_be16(out + extLenPos, (tls_u16)(p - extLenPos - 2));
    wr_be24(out + lenPos, p - 4);
    return p;
}

typedef struct {
    tls_u8* buf;
    tls_u32 cap;
    tls_u32 len;
} HS_STREAM;

static int hs_next_msg(TLS_CONN* c, HS_STREAM* hs, tls_u8* msgType, tls_u8** msgBody, tls_u32* msgLen, tls_u32 timeoutMs)
{
    while (1)
    {
        if (hs->len >= 4)
        {
            tls_u32 bodyLen = ((tls_u32)hs->buf[1] << 16) | ((tls_u32)hs->buf[2] << 8) | hs->buf[3];
            if (hs->len >= 4 + bodyLen)
            {
                *msgType = hs->buf[0];
                *msgBody = hs->buf + 4;
                *msgLen  = bodyLen;
                return 0;
            }
        }
        tls_u8 rtype = 0;
        tls_u32 rlen = 0;
        tls_u8* tmp = (tls_u8*)malloc(TLS_MAX_REC_BUF);
        if (!tmp) return -1;
        int rr = tls_recv_record(c, &rtype, tmp, &rlen, timeoutMs);
        if (rr != 0) { free(tmp); return rr; }
        if (rtype == TLS_REC_CCS) { free(tmp); continue; }
        if (rtype == TLS_REC_ALERT) { free(tmp); return -10; }
        if (rtype != TLS_REC_HANDSHAKE) { free(tmp); return -11; }
        if (hs->len + rlen > hs->cap) { free(tmp); return -12; }
        memcpy(hs->buf + hs->len, tmp, rlen);
        hs->len += rlen;
        free(tmp);
    }
}

static void hs_consume(HS_STREAM* hs, tls_u32 bodyLen)
{
    tls_u32 total = 4 + bodyLen;
    if (total >= hs->len) { hs->len = 0; return; }
    memmove(hs->buf, hs->buf + total, hs->len - total);
    hs->len -= total;
}

/* ============================================================ who is the server? */
static tls_u64 (*g_tlsClock)(void) = 0;
static char g_tlsAllowed[16][128];
static int  g_tlsAllowedAt = 0;
/* Chains that were checked before: sha256(host, certificates) */
static struct { tls_u8 id[32]; char info[128]; } g_tlsSeen[16];
static int  g_tlsSeenAt = 0;

void tls_set_clock(tls_u64 (*unixNow)(void)) { g_tlsClock = unixNow; }
static int tls_host_allowed(const char* host)
{
    for (int i = 0; i < 16; i++) if (g_tlsAllowed[i][0] && strlen(host) == strlen(g_tlsAllowed[i]) && same_ci((const tls_u8*)host, g_tlsAllowed[i], (int)strlen(host))) return 1;
    return 0;
}
void tls_allow_host(const char* host)
{
    if (!host || !host[0] || strlen(host) >= sizeof(g_tlsAllowed[0]) || tls_host_allowed(host)) return;
    memcpy(g_tlsAllowed[g_tlsAllowedAt], host, strlen(host) + 1);
    g_tlsAllowedAt = (g_tlsAllowedAt + 1) % 16;
}

/* Certificate message. Returns 0 if the connection may go on. */
static int tls_take_certs(TLS_CONN* c, const char* host, const tls_u8* body, tls_u32 len, char* err, int errCap)
{
    tls_u32 off = 0, n; int t13 = c->version == 0x0304, bad; char why[128]; SHA256_CTX h; tls_u8 id[32]; tls_u64 now = g_tlsClock ? g_tlsClock() : 0;
    if (c->certMsg) { tls_err(err, errCap, "Certificate problem: it was sent twice"); return -1; }
    if (t13 && len > 0) off = 1u + body[0];
    if (off + 3 > len || off + 3 + (n = (tls_u32)body[off] << 16 | (tls_u32)body[off + 1] << 8 | body[off + 2]) > len || !n)
    { tls_err(err, errCap, "Certificate problem: the server sent none"); return -1; }
    off += 3;
    if (!(c->certMsg = (tls_u8*)malloc(n))) { tls_err(err, errCap, "TLS OOM"); return -1; }
    memcpy(c->certMsg, body + off, n);
    sha256_init(&h); sha256_update(&h, (const tls_u8*)host, (tls_u32)strlen(host) + 1); sha256_update(&h, c->certMsg, n); sha256_final(&h, id);
    for (int i = 0; i < 16; i++)
        if (g_tlsSeen[i].info[0] && !memcmp(g_tlsSeen[i].id, id, 32))
        {
            CERT* k = (CERT*)malloc(sizeof(CERT)); tls_u32 first = (tls_u32)c->certMsg[0] << 16 | (tls_u32)c->certMsg[1] << 8 | c->certMsg[2];
            int ok = k && cert_read(k, c->certMsg + 3, (int)first) && (!now || now <= k->to + CLOCK_SLACK);
            if (ok) { c->srvKey = k->key; memcpy(c->cert, g_tlsSeen[i].info, sizeof(c->cert)); }
            if (k) free(k);
            if (ok) return 0;
        }
    bad = certs_check(c->certMsg, n, t13, host, now, &c->srvKey, c->cert, sizeof(c->cert), why, sizeof(why));
    if (!bad)
    {
        memcpy(g_tlsSeen[g_tlsSeenAt].id, id, 32); memcpy(g_tlsSeen[g_tlsSeenAt].info, c->cert, sizeof(c->cert));
        g_tlsSeenAt = (g_tlsSeenAt + 1) % 16;
        return 0;
    }
    snprintf(c->cert, sizeof(c->cert), "NOT VERIFIED: %s", why);
    if (c->srvKey.type && tls_host_allowed(host)) { c->untrusted = 1; return 0; }
    snprintf(err, (size_t)errCap, "Certificate problem: %s", why);
    return -1;
}

TLS_CONN* tls_connect(const TLS_IO* io, const char* serverName, tls_u32 timeoutMs,
                      char* errBuf, int errCap)
{
    if (!io || !io->io_send || !io->io_recv)
    {
        tls_err(errBuf, errCap, "TLS invalid I/O callbacks");
        return 0;
    }

    TLS_CONN* c = (TLS_CONN*)calloc(1, sizeof(TLS_CONN));
    if (!c) { tls_err(errBuf, errCap, "TLS OOM"); return 0; }
    c->io = *io;
    c->recIn  = (tls_u8*)malloc(TLS_MAX_REC_BUF);
    c->recOut = (tls_u8*)malloc(TLS_MAX_REC_BUF);
    c->appBuf = (tls_u8*)malloc(TLS_MAX_REC_BUF);
    HS_STREAM hs;
    hs.cap = 32768;
    hs.buf = (tls_u8*)malloc(hs.cap);
    hs.len = 0;

    if (!c->recIn || !c->recOut || !c->appBuf || !hs.buf)
    {
        if (hs.buf) free(hs.buf);
        tls_close(c);
        tls_err(errBuf, errCap, "TLS buffer OOM");
        return 0;
    }

    sha256_init(&c->transcript);
    tls_random(&c->io, c->clientRandom, 32);
    tls_random(&c->io, c->cliPriv, 32);
    x25519_pubkey(c->cliPub, c->cliPriv);
    do tls_random(&c->io, c->ecPriv, 32); while (!ec_mult(0, c->ecPriv, 0, c->ecPub));

    /* 1. Send ClientHello */
    tls_u8 chBuf[768];
    if (serverName && strlen(serverName) > 255) serverName = 0;
    tls_u32 chLen = build_client_hello(c, serverName, chBuf);
    sha256_update(&c->transcript, chBuf, chLen);
    if (tls_send_record(c, TLS_REC_HANDSHAKE, chBuf, chLen) != 0)
    {
        free(hs.buf); tls_close(c);
        tls_err(errBuf, errCap, "TLS failed sending ClientHello");
        return 0;
    }

    /* 2. Receive ServerHello */
    tls_u8 mtype = 0; tls_u8* mbody = 0; tls_u32 mlen = 0;
    int shErr = hs_next_msg(c, &hs, &mtype, &mbody, &mlen, timeoutMs);
    if (shErr != 0 || mtype != 2 || mlen < 38)
    {
        free(hs.buf); tls_close(c);
        snprintf(errBuf, (size_t)errCap, "TLS ServerHello failed (err=%d mt=%u len=%u)",
                 shErr, (unsigned)mtype, (unsigned)mlen);
        return 0;
    }
    sha256_update(&c->transcript, hs.buf, 4 + mlen);

    memcpy(c->serverRandom, mbody + 2, 32);
    tls_u32 off = 34;
    tls_u8 sidLen = mbody[off++];
    if (off + sidLen + 3 > mlen) { free(hs.buf); tls_close(c); tls_err(errBuf, errCap, "TLS malformed ServerHello"); return 0; }
    off += sidLen;
    c->cipherSuite = rd_be16(mbody + off); off += 2;
    off += 1; /* compression */

    int negVersion = 0x0303;
    tls_u8 srvPub[97]; int hasSrvPub = 0;       /* hasSrvPub: the group */
    if (off + 2 <= mlen)
    {
        tls_u16 extTotal = rd_be16(mbody + off); off += 2;
        tls_u32 extEnd = off + extTotal;
        if (extEnd > mlen) extEnd = mlen;
        while (off + 4 <= extEnd)
        {
            tls_u16 etype = rd_be16(mbody + off);
            tls_u16 elen  = rd_be16(mbody + off + 2);
            off += 4;
            if (off + elen > extEnd) break;
            if (etype == 0x002B && elen >= 2)
                negVersion = rd_be16(mbody + off);
            else if (etype == 0x0033 && elen >= 36 && rd_be16(mbody + off) == 0x001D && rd_be16(mbody + off + 2) == 32)
            {
                memcpy(srvPub, mbody + off + 4, 32);
                hasSrvPub = 0x001D;
            }
            else if (etype == 0x0033 && elen == 69 && rd_be16(mbody + off) == 0x0017 && rd_be16(mbody + off + 2) == 65)
            {
                memcpy(srvPub, mbody + off + 4, 65);
                hasSrvPub = 0x0017;
            }
            off += elen;
        }
    }
    hs_consume(&hs, mlen);

    c->version = negVersion;
    /* A server that knows TLS 1.3 marks an older answer: then somebody in between has pushed it down */
    if (negVersion < 0x0303 || (negVersion == 0x0303 && !memcmp(c->serverRandom + 24, "DOWNGRD", 7)))
    {
        free(hs.buf); tls_close(c);
        tls_err(errBuf, errCap, "TLS version was lowered on the way");
        return 0;
    }
    if (c->cipherSuite == 0x1301 || c->cipherSuite == 0xC02F || c->cipherSuite == 0xC02B)
        c->cipherKind = TLS_CIPHER_AES128_GCM;
    else if (c->cipherSuite == 0x1303 || c->cipherSuite == 0xCCA8 || c->cipherSuite == 0xCCA9)
        c->cipherKind = TLS_CIPHER_CHACHA20;
    else
    {
        free(hs.buf); tls_close(c);
        snprintf(errBuf, (size_t)errCap, "TLS unsupported cipher 0x%04X", (unsigned)c->cipherSuite);
        return 0;
    }

    if (c->version == 0x0304)
    {
        /* ======================== TLS 1.3 HANDSHAKE ======================== */
        if (!hasSrvPub)
        {
            free(hs.buf); tls_close(c);
            tls_err(errBuf, errCap, "TLS 1.3 server uses no common key exchange");
            return 0;
        }

        tls_u8 shared[32], early[32], derived[32];
        if (hasSrvPub == 0x0017)
        {
            tls_u8 pt[65];
            if (!ec_mult(0, c->ecPriv, srvPub, pt)) { free(hs.buf); tls_close(c); tls_err(errBuf, errCap, "TLS 1.3 bad key of the server"); return 0; }
            memcpy(shared, pt + 1, 32);
        }
        else x25519(shared, c->cliPriv, srvPub);
        hkdf_extract(0, 0, 0, 0, early);
        tls13_derive_secret(early, "derived", 0, derived);
        hkdf_extract(derived, 32, shared, 32, c->hsSecret);

        tls13_derive_secret(c->hsSecret, "c hs traffic", &c->transcript, c->cHsTraffic);
        tls13_derive_secret(c->hsSecret, "s hs traffic", &c->transcript, c->sHsTraffic);

        tls13_set_keys(c->sHsTraffic, c->cipherKind, c->sKey, c->sIv);
        c->sSeq = 0; c->encRecv = 1;

        /* Receive EncryptedExtensions, Certificate, CertificateVerify, Finished */
        int gotFin = 0;
        while (!gotFin)
        {
            int rr = hs_next_msg(c, &hs, &mtype, &mbody, &mlen, timeoutMs);
            if (rr != 0)
            {
                free(hs.buf); tls_close(c);
                snprintf(errBuf, (size_t)errCap, "TLS 1.3 handshake recv err %d (hs=%u seq=%u)",
                         rr, (unsigned)hs.len, (unsigned)c->sSeq);
                return 0;
            }
            if (mtype == 11 && tls_take_certs(c, serverName ? serverName : "", mbody, mlen, errBuf, errCap) != 0) { free(hs.buf); tls_close(c); return 0; }
            if (mtype == 15) /* CertificateVerify: signature over everything so far */
            {
                tls_u8 m[64 + 34 + 32]; tls_u32 sl = mlen >= 4 ? rd_be16(mbody + 2) : 0; int sch = mlen >= 4 ? rd_be16(mbody) : 0;
                memset(m, 0x20, 64);
                memcpy(m + 64, "TLS 1.3, server CertificateVerify", 34);
                sha256_final(&c->transcript, m + 98);
                if (sl && mlen == 4 + sl && (sch >> 8 == 8 || (sch & 0xFF) == 3) && c->srvKey.type) c->srvProved = sig_ok(&c->srvKey, sch, m, sizeof(m), mbody + 4, (int)sl);
                if (!c->srvProved) { free(hs.buf); tls_close(c); tls_err(errBuf, errCap, "Certificate problem: the server could not prove that it is its own"); return 0; }
            }
            if (mtype == 20 && !c->srvProved) { free(hs.buf); tls_close(c); tls_err(errBuf, errCap, "Certificate problem: the server sent none"); return 0; }
            if (mtype == 20) /* Finished */
            {
                tls_u8 finKey[32], thash[32], expVerify[32];
                hkdf_expand_label(c->sHsTraffic, "finished", 0, 0, finKey, 32);
                sha256_final(&c->transcript, thash);
                hmac_sha256(finKey, 32, thash, 32, expVerify);
                if (mlen != 32 || !ct_memeq(mbody, expVerify, 32))
                {
                    free(hs.buf); tls_close(c);
                    tls_err(errBuf, errCap, "TLS 1.3 server Finished verify failed");
                    return 0;
                }
                sha256_update(&c->transcript, hs.buf, 4 + mlen);
                gotFin = 1;
            }
            else
            {
                sha256_update(&c->transcript, hs.buf, 4 + mlen);
            }
            hs_consume(&hs, mlen);
        }

        /* Derive Application Traffic Secrets */
        tls_u8 d2[32], master[32];
        tls13_derive_secret(c->hsSecret, "derived", 0, d2);
        hkdf_extract(d2, 32, 0, 0, master);
        tls13_derive_secret(master, "c ap traffic", &c->transcript, c->cAppTraffic);
        tls13_derive_secret(master, "s ap traffic", &c->transcript, c->sAppTraffic);

        /* Send compatibility ChangeCipherSpec + Client Finished (using cHsTraffic!) */
        tls_u8 ccs = 1;
        c->encSend = 0;
        tls_send_record(c, TLS_REC_CCS, &ccs, 1);

        tls13_set_keys(c->cHsTraffic, c->cipherKind, c->cKey, c->cIv);
        c->cSeq = 0; c->encSend = 1;

        tls_u8 cFinKey[32], cThash[32], cFinMsg[36];
        hkdf_expand_label(c->cHsTraffic, "finished", 0, 0, cFinKey, 32);
        sha256_final(&c->transcript, cThash);
        cFinMsg[0] = 20; wr_be24(cFinMsg + 1, 32);
        hmac_sha256(cFinKey, 32, cThash, 32, cFinMsg + 4);

        if (tls_send_record(c, TLS_REC_HANDSHAKE, cFinMsg, 36) != 0)
        {
            free(hs.buf); tls_close(c);
            tls_err(errBuf, errCap, "TLS 1.3 failed sending Client Finished");
            return 0;
        }

        /* Switch both directions to Application Traffic Keys */
        tls13_set_keys(c->cAppTraffic, c->cipherKind, c->cKey, c->cIv);
        tls13_set_keys(c->sAppTraffic, c->cipherKind, c->sKey, c->sIv);
        c->cSeq = 0; c->sSeq = 0;
        snprintf(c->info, sizeof(c->info), "TLS 1.3 %s",
                 c->cipherKind == TLS_CIPHER_AES128_GCM ? "AES-128-GCM" : "ChaCha20");
    }
    else
    {
        /* ======================== TLS 1.2 HANDSHAKE ======================== */
        int gotDone = 0;
        hasSrvPub = 0;
        while (!gotDone)
        {
            int rr = hs_next_msg(c, &hs, &mtype, &mbody, &mlen, timeoutMs);
            if (rr != 0)
            {
                free(hs.buf); tls_close(c);
                snprintf(errBuf, (size_t)errCap, "TLS 1.2 handshake recv err %d", rr);
                return 0;
            }
            sha256_update(&c->transcript, hs.buf, 4 + mlen);
            if (mtype == 12 && mlen >= 36) /* ServerKeyExchange */
            {
                tls_u32 grp = rd_be16(mbody + 1), kl = grp == 0x001D ? 32 : grp == 0x0017 ? 65 : grp == 0x0018 ? 97 : 0, z = 4 + kl;
                if (mbody[0] == 3 && kl && mbody[3] == kl && mlen >= z + 4)
                {
                    /* The key exchange is signed with the key of the certificate */
                    tls_u8 m[64 + 4 + 97]; tls_u32 sl = rd_be16(mbody + z + 2); int sch = rd_be16(mbody + z);
                    memcpy(m, c->clientRandom, 32); memcpy(m + 32, c->serverRandom, 32); memcpy(m + 64, mbody, z);
                    if (sl && mlen == z + 4 + sl && c->srvKey.type) c->srvProved = sig_ok(&c->srvKey, sch, m, 64 + z, mbody + z + 4, (int)sl);
                    if (!c->srvProved) { free(hs.buf); tls_close(c); tls_err(errBuf, errCap, "Certificate problem: the server could not prove that it is its own"); return 0; }
                    memcpy(srvPub, mbody + 4, kl);
                    hasSrvPub = (int)grp;
                }
            }
            else if (mtype == 11)
            {
                if (tls_take_certs(c, serverName ? serverName : "", mbody, mlen, errBuf, errCap) != 0) { free(hs.buf); tls_close(c); return 0; }
            }
            else if (mtype == 14) /* ServerHelloDone */
            {
                gotDone = 1;
            }
            hs_consume(&hs, mlen);
        }

        if (!hasSrvPub)
        {
            free(hs.buf); tls_close(c);
            tls_err(errBuf, errCap, "TLS 1.2 server uses no common key exchange");
            return 0;
        }

        /* Compute premaster secret, master_secret, and key_block */
        tls_u8 pms[48], seed[64], keyBlock[96], pub[97]; tls_u32 pmsLen = 32, pubLen = 32;
        if (hasSrvPub == 0x001D) { x25519(pms, c->cliPriv, srvPub); memcpy(pub, c->cliPub, 32); }
        else
        {
            tls_u8 pt[97], priv[48]; int cv = hasSrvPub == 0x0018, good = 1;
            pmsLen = cv ? 48 : 32; pubLen = 1 + 2 * pmsLen;
            if (cv) do tls_random(&c->io, priv, 48); while (!ec_mult(1, priv, 0, pub));
            else { memcpy(priv, c->ecPriv, 32); memcpy(pub, c->ecPub, 65); }
            good = ec_mult(cv, priv, srvPub, pt);
            memset(priv, 0, sizeof(priv));
            if (!good) { free(hs.buf); tls_close(c); tls_err(errBuf, errCap, "TLS 1.2 bad key of the server"); return 0; }
            memcpy(pms, pt + 1, pmsLen);
        }
        memcpy(seed, c->clientRandom, 32);
        memcpy(seed + 32, c->serverRandom, 32);
        tls12_prf(pms, pmsLen, "master secret", seed, 64, c->masterSecret, 48);

        memcpy(seed, c->serverRandom, 32);
        memcpy(seed + 32, c->clientRandom, 32);
        tls_u32 klen  = (c->cipherKind == TLS_CIPHER_CHACHA20) ? 32 : 16;
        tls_u32 ivlen = (c->cipherKind == TLS_CIPHER_CHACHA20) ? 12 : 4;
        tls12_prf(c->masterSecret, 48, "key expansion", seed, 64, keyBlock, 2 * klen + 2 * ivlen);

        memcpy(c->cKey, keyBlock, klen);
        memcpy(c->sKey, keyBlock + klen, klen);
        memcpy(c->cIv,  keyBlock + 2 * klen, ivlen);
        memcpy(c->sIv,  keyBlock + 2 * klen + ivlen, ivlen);

        /* Send ClientKeyExchange (public key) */
        tls_u8 cke[5 + 97];
        cke[0] = 16; wr_be24(cke + 1, pubLen + 1);
        cke[4] = (tls_u8)pubLen; memcpy(cke + 5, pub, pubLen);
        sha256_update(&c->transcript, cke, 5 + pubLen);
        if (tls_send_record(c, TLS_REC_HANDSHAKE, cke, 5 + pubLen) != 0)
        {
            free(hs.buf); tls_close(c);
            tls_err(errBuf, errCap, "TLS 1.2 failed sending ClientKeyExchange");
            return 0;
        }

        /* Send ChangeCipherSpec */
        tls_u8 ccs = 1;
        if (tls_send_record(c, TLS_REC_CCS, &ccs, 1) != 0)
        {
            free(hs.buf); tls_close(c);
            tls_err(errBuf, errCap, "TLS 1.2 failed sending CCS");
            return 0;
        }
        c->cSeq = 0; c->encSend = 1;

        /* Send Encrypted Client Finished */
        tls_u8 thash[32], cfin[16];
        sha256_final(&c->transcript, thash);
        cfin[0] = 20; wr_be24(cfin + 1, 12);
        tls12_prf(c->masterSecret, 48, "client finished", thash, 32, cfin + 4, 12);
        sha256_update(&c->transcript, cfin, 16);
        if (tls_send_record(c, TLS_REC_HANDSHAKE, cfin, 16) != 0)
        {
            free(hs.buf); tls_close(c);
            tls_err(errBuf, errCap, "TLS 1.2 failed sending Finished");
            return 0;
        }

        /* Wait for Server ChangeCipherSpec */
        tls_u8 rtype = 0; tls_u32 rlen = 0;
        while (1)
        {
            int rr = tls_recv_record(c, &rtype, hs.buf, &rlen, timeoutMs);
            if (rr != 0) { free(hs.buf); tls_close(c); tls_err(errBuf, errCap, "TLS 1.2 waiting for server CCS failed"); return 0; }
            if (rtype == TLS_REC_CCS) break;
            if (rtype == TLS_REC_ALERT) { free(hs.buf); tls_close(c); tls_err(errBuf, errCap, "TLS 1.2 server sent Alert"); return 0; }
        }
        c->sSeq = 0; c->encRecv = 1;

        /* Receive & Verify Server Finished */
        hs.len = 0;
        if (hs_next_msg(c, &hs, &mtype, &mbody, &mlen, timeoutMs) != 0 || mtype != 20 || mlen != 12)
        {
            free(hs.buf); tls_close(c);
            tls_err(errBuf, errCap, "TLS 1.2 server Finished failed");
            return 0;
        }
        tls_u8 sExp[12];
        sha256_final(&c->transcript, thash);
        tls12_prf(c->masterSecret, 48, "server finished", thash, 32, sExp, 12);
        if (!ct_memeq(mbody, sExp, 12))
        {
            free(hs.buf); tls_close(c);
            tls_err(errBuf, errCap, "TLS 1.2 server Finished MAC mismatch");
            return 0;
        }
        snprintf(c->info, sizeof(c->info), "TLS 1.2 %s",
                 c->cipherKind == TLS_CIPHER_AES128_GCM ? "AES-128-GCM" : "ChaCha20");
    }

    if (c->untrusted) snprintf(c->info, sizeof(c->info), "TLS NOT VERIFIED");
    free(c->certMsg); c->certMsg = 0;           /* srvKey is not used any more */
    memset(&c->srvKey, 0, sizeof(c->srvKey));
    free(hs.buf);
    return c;
}

int tls_write(TLS_CONN* c, const tls_u8* buf, int len)
{
    if (!c || !buf || len <= 0) return -1;
    int sent = 0;
    while (sent < len)
    {
        int chunk = len - sent;
        if (chunk > 16000) chunk = 16000;
        if (tls_send_record(c, TLS_REC_APPDATA, buf + sent, (tls_u32)chunk) != 0)
            return -1;
        sent += chunk;
    }
    return sent;
}

int tls_read(TLS_CONN* c, tls_u8* buf, int cap, tls_u32 timeoutMs)
{
    if (!c || !buf || cap <= 0) return -1;

    if (c->appPos < c->appLen)
    {
        tls_u32 take = c->appLen - c->appPos;
        if ((int)take > cap) take = (tls_u32)cap;
        memcpy(buf, c->appBuf + c->appPos, take);
        c->appPos += take;
        if (c->appPos >= c->appLen) { c->appPos = 0; c->appLen = 0; }
        return (int)take;
    }

    while (1)
    {
        tls_u8 rtype = 0; tls_u32 rlen = 0;
        int rr = tls_recv_record(c, &rtype, c->appBuf, &rlen, timeoutMs);
        if (rr != 0) return -1;
        if (rtype == TLS_REC_HANDSHAKE || rtype == TLS_REC_CCS)
            continue; /* Skip TLS 1.3 NewSessionTicket or CCS */
        if (rtype == TLS_REC_ALERT)
            return 0; /* close_notify or alert -> EOF */
        if (rtype == TLS_REC_APPDATA)
        {
            if (rlen == 0) continue;
            c->appPos = 0; c->appLen = rlen;
            tls_u32 take = rlen;
            if ((int)take > cap) take = (tls_u32)cap;
            memcpy(buf, c->appBuf, take);
            c->appPos = take;
            if (c->appPos >= c->appLen) { c->appPos = 0; c->appLen = 0; }
            return (int)take;
        }
    }
}

int tls_read_nb(TLS_CONN* c, tls_u8* buf, int cap)
{
    if (!c || !buf || cap <= 0) return -1;

    if (c->appPos < c->appLen)
    {
        tls_u32 take = c->appLen - c->appPos;
        if ((int)take > cap) take = (tls_u32)cap;
        memcpy(buf, c->appBuf + c->appPos, take);
        c->appPos += take;
        if (c->appPos >= c->appLen) { c->appPos = 0; c->appLen = 0; }
        return (int)take;
    }

    while (1)
    {
        tls_u8 rtype = 0; tls_u32 rlen = 0;
        int rr = tls_recv_record_nb(c, &rtype, c->appBuf, &rlen);
        if (rr == TLS_ERR_WOULDBLOCK) return TLS_ERR_WOULDBLOCK;
        if (rr != 0) return -1;
        if (rtype == TLS_REC_HANDSHAKE || rtype == TLS_REC_CCS)
            continue;
        if (rtype == TLS_REC_ALERT)
            return 0;
        if (rtype == TLS_REC_APPDATA)
        {
            if (rlen == 0) continue;
            c->appPos = 0; c->appLen = rlen;
            tls_u32 take = rlen;
            if ((int)take > cap) take = (tls_u32)cap;
            memcpy(buf, c->appBuf, take);
            c->appPos = take;
            if (c->appPos >= c->appLen) { c->appPos = 0; c->appLen = 0; }
            return (int)take;
        }
    }
}

const char* tls_get_info(const TLS_CONN* c)
{
    return c ? c->info : "";
}

const char* tls_get_cert(const TLS_CONN* c) { return c ? c->cert : ""; }
int tls_get_version(const TLS_CONN* c)
{
    return c ? c->version : 0;
}

void tls_close(TLS_CONN* c)
{
    if (!c) return;
    if (c->encSend)
    {
        tls_u8 closeNotify[2] = { 1, 0 }; /* warning, close_notify */
        tls_send_record(c, TLS_REC_ALERT, closeNotify, 2);
    }
    if (c->certMsg) free(c->certMsg);
    if (c->recIn)  free(c->recIn);
    if (c->recOut) free(c->recOut);
    if (c->appBuf) free(c->appBuf);
    free(c);
}
