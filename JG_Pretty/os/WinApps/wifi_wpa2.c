/*
 * wifi_wpa2.c - Self-Contained IEEE 802.11 MLME & WPA2-PSK (AES-CCMP / EAPOL) Stack
 * Bridges user-mode RTL8822BU RF driver (rtw8822b_drv) <-> Kernel TAP (JG_NetTapRx / JG_NetTapTxPop).
 */

#include "wifi_wpa2.h"

#ifndef NULL
#define NULL ((void*)0)
#endif

DLLIMP int   JG_NetTapRx(const void* frame, DWORD len);
DLLIMP int   JG_NetTapTxPop(void* outBuf, DWORD maxLen);
DLLIMP DWORD GetTickCount(void);
DLLIMP void  Sleep(DWORD dwMilliseconds);
DLLIMP int   snprintf(char* buf, size_t cap, const char* fmt, ...);
DLLIMP void* memcpy(void* d, const void* s, size_t n);
DLLIMP void* memset(void* d, int v, size_t n);
DLLIMP int   memcmp(const void* a, const void* b, size_t n);
DLLIMP size_t strlen(const char* s);
DLLIMP void* malloc(size_t sz);
DLLIMP void  free(void* p);

/* Rates for rtw TX descriptor */
#define DESC_RATE1M   0x00
#define DESC_RATE11M  0x03
#define DESC_RATE6M   0x04
#define DESC_RATE12M  0x06
#define DESC_RATE24M  0x08

#define QSEL_TID0     0
#define QSEL_MGMT     18

static void supp_log(WIFI_SUPP_CTX* ctx, const char* msg)
{
    if (ctx && ctx->logFn && msg) ctx->logFn(ctx->logUser, msg);
}

static WORD rd16_be(const BYTE* p) { return (WORD)(((WORD)p[0] << 8) | p[1]); }
static void wr16_be(BYTE* p, WORD v) { p[0] = (BYTE)(v >> 8); p[1] = (BYTE)(v & 0xFF); }
static WORD rd16_le(const BYTE* p) { return (WORD)p[0] | ((WORD)p[1] << 8); }
static void wr16_le(BYTE* p, WORD v) { p[0] = (BYTE)(v & 0xFF); p[1] = (BYTE)(v >> 8); }
static QWORD rd64_be(const BYTE* p)
{
    QWORD v = 0;
    for (int i = 0; i < 8; i++) v = (v << 8) | p[i];
    return v;
}
static void wr64_be(BYTE* p, QWORD v)
{
    for (int i = 7; i >= 0; i--) { p[i] = (BYTE)(v & 0xFF); v >>= 8; }
}

/* ============================================================================
 * SHA-1, HMAC-SHA1, PBKDF2-HMAC-SHA1, PRF-384
 * ============================================================================ */
typedef struct {
    DWORD state[5];
    QWORD count;
    BYTE  buf[64];
} SHA1_CTX;

static DWORD rol32(DWORD v, int n) { return (v << n) | (v >> (32 - n)); }

static void sha1_transform(DWORD state[5], const BYTE blk[64])
{
    DWORD w[80];
    for (int i = 0; i < 16; i++) {
        w[i] = ((DWORD)blk[i*4] << 24) | ((DWORD)blk[i*4+1] << 16) |
               ((DWORD)blk[i*4+2] << 8) | (DWORD)blk[i*4+3];
    }
    for (int i = 16; i < 80; i++)
        w[i] = rol32(w[i-3] ^ w[i-8] ^ w[i-14] ^ w[i-16], 1);

    DWORD a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
    for (int i = 0; i < 80; i++) {
        DWORD f, k;
        if (i < 20)      { f = (b & c) | ((~b) & d); k = 0x5A827999U; }
        else if (i < 40) { f = b ^ c ^ d;            k = 0x6ED9EBA1U; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCU; }
        else             { f = b ^ c ^ d;            k = 0xCA62C1D6U; }
        DWORD t = rol32(a, 5) + f + e + k + w[i];
        e = d; d = c; c = rol32(b, 30); b = a; a = t;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d; state[4] += e;
}

static void sha1_init(SHA1_CTX* c)
{
    c->state[0] = 0x67452301U; c->state[1] = 0xEFCDAB89U;
    c->state[2] = 0x98BADCFEU; c->state[3] = 0x10325476U; c->state[4] = 0xC3D2E1F0U;
    c->count = 0;
}

static void sha1_update(SHA1_CTX* c, const BYTE* data, DWORD len)
{
    DWORD idx = (DWORD)(c->count & 63U);
    c->count += len;
    DWORD i = 0;
    if (idx) {
        DWORD take = 64 - idx;
        if (take > len) take = len;
        memcpy(c->buf + idx, data, take);
        idx += take; i += take;
        if (idx == 64) { sha1_transform(c->state, c->buf); idx = 0; }
    }
    while (i + 64 <= len) {
        sha1_transform(c->state, data + i);
        i += 64;
    }
    if (i < len) memcpy(c->buf + idx, data + i, len - i);
}

static void sha1_final(SHA1_CTX* c, BYTE out[20])
{
    QWORD bits = c->count * 8ULL;
    BYTE pad = 0x80;
    sha1_update(c, &pad, 1);
    pad = 0x00;
    while ((c->count & 63U) != 56U) sha1_update(c, &pad, 1);
    BYTE lenBe[8];
    wr64_be(lenBe, bits);
    sha1_update(c, lenBe, 8);
    for (int i = 0; i < 5; i++) {
        out[i*4+0] = (BYTE)(c->state[i] >> 24);
        out[i*4+1] = (BYTE)(c->state[i] >> 16);
        out[i*4+2] = (BYTE)(c->state[i] >> 8);
        out[i*4+3] = (BYTE)(c->state[i]);
    }
}

static void hmac_sha1(const BYTE* key, DWORD keyLen, const BYTE* msg, DWORD msgLen, BYTE out[20])
{
    BYTE k[64];
    memset(k, 0, 64);
    if (keyLen > 64) {
        SHA1_CTX tc; sha1_init(&tc); sha1_update(&tc, key, keyLen); sha1_final(&tc, k);
    } else {
        memcpy(k, key, keyLen);
    }
    BYTE ipad[64], opad[64];
    for (int i = 0; i < 64; i++) { ipad[i] = k[i] ^ 0x36; opad[i] = k[i] ^ 0x5C; }
    BYTE inner[20];
    SHA1_CTX c;
    sha1_init(&c); sha1_update(&c, ipad, 64); sha1_update(&c, msg, msgLen); sha1_final(&c, inner);
    sha1_init(&c); sha1_update(&c, opad, 64); sha1_update(&c, inner, 20); sha1_final(&c, out);
}

static void pbkdf2_sha1(const char* pass, const char* ssid, BYTE outPmk[32])
{
    DWORD passLen = (DWORD)strlen(pass);
    DWORD ssidLen = (DWORD)strlen(ssid);
    BYTE buf[64];
    if (ssidLen > 56) ssidLen = 56;

    for (DWORD blk = 1; blk <= 2; blk++) {
        memcpy(buf, ssid, ssidLen);
        buf[ssidLen+0] = 0; buf[ssidLen+1] = 0; buf[ssidLen+2] = 0; buf[ssidLen+3] = (BYTE)blk;
        BYTE u[20], t[20];
        hmac_sha1((const BYTE*)pass, passLen, buf, ssidLen + 4, u);
        memcpy(t, u, 20);
        for (int iter = 1; iter < 4096; iter++) {
            hmac_sha1((const BYTE*)pass, passLen, u, 20, u);
            for (int j = 0; j < 20; j++) t[j] ^= u[j];
        }
        int take = (blk == 1) ? 20 : 12;
        memcpy(outPmk + (blk - 1) * 20, t, (size_t)take);
    }
}

static void prf_384(const BYTE pmk[32], const char* label, const BYTE data[76], BYTE out[48])
{
    BYTE msg[128];
    DWORD labLen = (DWORD)strlen(label);
    memcpy(msg, label, labLen);
    msg[labLen] = 0;
    memcpy(msg + labLen + 1, data, 76);
    DWORD baseLen = labLen + 1 + 76;

    BYTE digest[20];
    for (int i = 0; i < 3; i++) {
        msg[baseLen] = (BYTE)i;
        hmac_sha1(pmk, 32, msg, baseLen + 1, digest);
        int take = (i < 2) ? 20 : 8;
        memcpy(out + i * 20, digest, (size_t)take);
    }
}

/* ============================================================================
 * AES-128 Block Cipher + RFC 3394 Key Unwrap + IEEE 802.11i CCMP
 * ============================================================================ */
static const BYTE k_aes_sbox[256] = {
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

static const BYTE k_aes_rcon[11] = { 0x00,0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36 };

static BYTE xtime(BYTE x) { return (BYTE)((x << 1) ^ (((x >> 7) & 1) * 0x1b)); }
static BYTE gmul(BYTE a, BYTE b)
{
    BYTE p = 0;
    for (int i = 0; i < 8; i++) {
        if (b & 1) p ^= a;
        BYTE hi = a & 0x80;
        a <<= 1;
        if (hi) a ^= 0x1b;
        b >>= 1;
    }
    return p;
}

static void aes128_expand_key(const BYTE key[16], BYTE rk[176])
{
    memcpy(rk, key, 16);
    int i = 4;
    while (i < 44) {
        BYTE t[4];
        memcpy(t, &rk[(i - 1) * 4], 4);
        if ((i % 4) == 0) {
            BYTE u = t[0]; t[0] = t[1]; t[1] = t[2]; t[2] = t[3]; t[3] = u;
            for (int j = 0; j < 4; j++) t[j] = k_aes_sbox[t[j]];
            t[0] ^= k_aes_rcon[i / 4];
        }
        for (int j = 0; j < 4; j++) rk[i * 4 + j] = rk[(i - 4) * 4 + j] ^ t[j];
        i++;
    }
}

/* The processor's AES instructions: many times faster than the table version below */
typedef long long AES_V __attribute__((vector_size(16), aligned(1)));
typedef long long AES_R __attribute__((vector_size(16)));

static int aes_in_cpu(void)
{
    static int known = -1;
    if (known < 0) {
        unsigned a = 1, b, c = 0, d;
        __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
        known = (c >> 25) & 1;
    }
    return known;
}

static __attribute__((target("aes,sse2"))) void aesni_encrypt_blk(const BYTE rk[176], const BYTE in[16], BYTE out[16])
{
    const AES_V* k = (const AES_V*)rk;
    AES_R s = *(const AES_V*)in ^ k[0];
    for (int r = 1; r < 10; r++) s = __builtin_ia32_aesenc128(s, k[r]);
    *(AES_V*)out = __builtin_ia32_aesenclast128(s, k[10]);
}

static void aes128_encrypt_blk(const BYTE rk[176], const BYTE in[16], BYTE out[16])
{
    if (aes_in_cpu()) { aesni_encrypt_blk(rk, in, out); return; }
    BYTE s[16];
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ rk[i];
    for (int r = 1; r <= 10; r++) {
        BYTE t[16];
        for (int i = 0; i < 16; i++) s[i] = k_aes_sbox[s[i]];
        /* ShiftRows */
        t[0]=s[0]; t[1]=s[5]; t[2]=s[10]; t[3]=s[15];
        t[4]=s[4]; t[5]=s[9]; t[6]=s[14]; t[7]=s[3];
        t[8]=s[8]; t[9]=s[13];t[10]=s[2]; t[11]=s[7];
        t[12]=s[12];t[13]=s[1];t[14]=s[6]; t[15]=s[11];
        if (r < 10) {
            for (int c = 0; c < 4; c++) {
                int k = c * 4;
                BYTE a = t[k], b = t[k+1], d = t[k+2], e = t[k+3];
                s[k+0] = (BYTE)(xtime(a) ^ (xtime(b) ^ b) ^ d ^ e);
                s[k+1] = (BYTE)(a ^ xtime(b) ^ (xtime(d) ^ d) ^ e);
                s[k+2] = (BYTE)(a ^ b ^ xtime(d) ^ (xtime(e) ^ e));
                s[k+3] = (BYTE)((xtime(a) ^ a) ^ b ^ d ^ xtime(e));
            }
        } else {
            memcpy(s, t, 16);
        }
        for (int i = 0; i < 16; i++) s[i] ^= rk[r * 16 + i];
    }
    memcpy(out, s, 16);
}

static void aes128_decrypt_blk(const BYTE rk[176], const BYTE in[16], BYTE out[16])
{
    static BYTE invSbox[256];
    static int invInit = 0;
    if (!invInit) {
        for (int i = 0; i < 256; i++) invSbox[k_aes_sbox[i]] = (BYTE)i;
        invInit = 1;
    }
    BYTE s[16], t[16];
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ rk[10 * 16 + i];
    for (int r = 9; r >= 0; r--) {
        t[0]=s[0]; t[1]=s[13]; t[2]=s[10]; t[3]=s[7];
        t[4]=s[4]; t[5]=s[1];  t[6]=s[14]; t[7]=s[11];
        t[8]=s[8]; t[9]=s[5];  t[10]=s[2]; t[11]=s[15];
        t[12]=s[12];t[13]=s[9];t[14]=s[6]; t[15]=s[3];
        for (int i = 0; i < 16; i++) s[i] = invSbox[t[i]] ^ rk[r * 16 + i];
        if (r > 0) {
            for (int c = 0; c < 4; c++) {
                int k = c * 4;
                BYTE a=s[k], b=s[k+1], d=s[k+2], e=s[k+3];
                s[k+0] = gmul(a,14) ^ gmul(b,11) ^ gmul(d,13) ^ gmul(e,9);
                s[k+1] = gmul(a,9)  ^ gmul(b,14) ^ gmul(d,11) ^ gmul(e,13);
                s[k+2] = gmul(a,13) ^ gmul(b,9)  ^ gmul(d,14) ^ gmul(e,11);
                s[k+3] = gmul(a,11) ^ gmul(b,13) ^ gmul(d,9)  ^ gmul(e,14);
            }
        }
    }
    memcpy(out, s, 16);
}

static int aes_key_unwrap(const BYTE kek[16], const BYTE* cipher, int nBlocks, BYTE* plainOut)
{
    if (nBlocks < 2 || nBlocks > 16) return -1;
    BYTE rk[176];
    aes128_expand_key(kek, rk);
    BYTE a[8], b[16];
    memcpy(a, cipher, 8);
    memcpy(plainOut, cipher + 8, (size_t)(nBlocks * 8));

    for (int j = 5; j >= 0; j--) {
        for (int i = nBlocks; i >= 1; i--) {
            DWORD t = (DWORD)(nBlocks * j + i);
            BYTE ax[8];
            memcpy(ax, a, 8);
            ax[7] ^= (BYTE)(t & 0xFF);
            ax[6] ^= (BYTE)((t >> 8) & 0xFF);
            memcpy(b, ax, 8);
            memcpy(b + 8, plainOut + (i - 1) * 8, 8);
            aes128_decrypt_blk(rk, b, b);
            memcpy(a, b, 8);
            memcpy(plainOut + (i - 1) * 8, b + 8, 8);
        }
    }
    for (int i = 0; i < 8; i++) if (a[i] != 0xA6) return -1;
    return 0;
}

static void build_ccmp_b0_aad(const BYTE* macHdr, int hdrLen, const BYTE* pn6, DWORD plainLen,
                              BYTE qosAadMask, BYTE b0[16], BYTE aadBlk[32], int* outAadBlocks)
{
    int isQos = (hdrLen >= 26) && ((macHdr[0] & 0x8C) == 0x88);
    BYTE priority = isQos ? (BYTE)(macHdr[24] & 0x0F) : 0;

    /* Nonce (13 bytes): Priority(1) | A2(6) | PN[5..0](6) */
    b0[0] = 0x59; /* Flags: Adata=1, M'=(8-2)/2=3 -> 0x18, L'=1 -> 0x40|0x18|0x01 = 0x59 */
    b0[1] = priority;
    memcpy(b0 + 2, macHdr + 10, 6); /* A2 */
    b0[8]  = pn6[5]; b0[9]  = pn6[4]; b0[10] = pn6[3];
    b0[11] = pn6[2]; b0[12] = pn6[1]; b0[13] = pn6[0];
    b0[14] = (BYTE)((plainLen >> 8) & 0xFF);
    b0[15] = (BYTE)(plainLen & 0xFF);

    /* AAD */
    memset(aadBlk, 0, 32);
    WORD aadLen = isQos ? 24 : 22;
    aadBlk[0] = (BYTE)(aadLen >> 8);
    aadBlk[1] = (BYTE)(aadLen & 0xFF);
    aadBlk[2] = (BYTE)(macHdr[0] & 0x8F);
    aadBlk[3] = (BYTE)((macHdr[1] & 0xC7) | 0x40);
    memcpy(aadBlk + 4,  macHdr + 4,  6); /* A1 */
    memcpy(aadBlk + 10, macHdr + 10, 6); /* A2 */
    memcpy(aadBlk + 16, macHdr + 16, 6); /* A3 */
    aadBlk[22] = (BYTE)(macHdr[22] & 0x0F);
    aadBlk[23] = 0x00;
    if (isQos) {
        aadBlk[24] = (BYTE)(macHdr[24] & qosAadMask); /* TID (+ optional SPP A-MSDU bit) */
        aadBlk[25] = 0x00;
    }
    *outAadBlocks = 2; /* 2 + 22/24 = 24/26 bytes -> always 2 AES blocks */
}

static int ccmp_encrypt(const BYTE tk[16], const BYTE* macHdr, int hdrLen, QWORD pn,
                        const BYTE* plain, DWORD plainLen, BYTE* outBuf)
{
    BYTE pn6[6];
    pn6[0] = (BYTE)(pn & 0xFF); pn6[1] = (BYTE)((pn >> 8) & 0xFF);
    pn6[2] = (BYTE)((pn >> 16) & 0xFF); pn6[3] = (BYTE)((pn >> 24) & 0xFF);
    pn6[4] = (BYTE)((pn >> 32) & 0xFF); pn6[5] = (BYTE)((pn >> 40) & 0xFF);

    /* Write 8-byte CCMP header */
    outBuf[0] = pn6[0]; outBuf[1] = pn6[1]; outBuf[2] = 0x00; outBuf[3] = 0x20;
    outBuf[4] = pn6[2]; outBuf[5] = pn6[3]; outBuf[6] = pn6[4]; outBuf[7] = pn6[5];

    BYTE b0[16], aad[32], rk[176], cbc[16], s0[16];
    int aadBlks = 2;
    build_ccmp_b0_aad(macHdr, hdrLen, pn6, plainLen, 0x8FU, b0, aad, &aadBlks);
    aes128_expand_key(tk, rk);

    /* CBC-MAC for 8-byte MIC */
    aes128_encrypt_blk(rk, b0, cbc);
    for (int b = 0; b < aadBlks; b++) {
        for (int i = 0; i < 16; i++) cbc[i] ^= aad[b * 16 + i];
        aes128_encrypt_blk(rk, cbc, cbc);
    }
    for (DWORD off = 0; off < plainLen; off += 16) {
        DWORD chunk = plainLen - off;
        if (chunk > 16) chunk = 16;
        for (DWORD i = 0; i < chunk; i++) cbc[i] ^= plain[off + i];
        aes128_encrypt_blk(rk, cbc, cbc);
    }

    /* CTR mode */
    BYTE ctr[16];
    ctr[0] = 0x01;
    memcpy(ctr + 1, b0 + 1, 13);
    ctr[14] = 0; ctr[15] = 0;
    aes128_encrypt_blk(rk, ctr, s0);

    BYTE* cipherOut = outBuf + 8;
    DWORD blkIdx = 1;
    for (DWORD off = 0; off < plainLen; off += 16, blkIdx++) {
        BYTE ks[16];
        ctr[14] = (BYTE)(blkIdx >> 8);
        ctr[15] = (BYTE)(blkIdx & 0xFF);
        aes128_encrypt_blk(rk, ctr, ks);
        DWORD chunk = plainLen - off;
        if (chunk > 16) chunk = 16;
        for (DWORD i = 0; i < chunk; i++) cipherOut[off + i] = plain[off + i] ^ ks[i];
    }

    /* Encrypted MIC */
    for (int i = 0; i < 8; i++) cipherOut[plainLen + i] = cbc[i] ^ s0[i];
    return (int)(8 + plainLen + 8);
}

static int ccmp_decrypt_ex(const BYTE tk[16], const BYTE* macHdr, int hdrLen,
                           const BYTE* encPayload, DWORD encLen, BYTE qosAadMask, BYTE* plainOut)
{
    if (encLen < 16) return -1;
    BYTE pn6[6];
    pn6[0] = encPayload[0]; pn6[1] = encPayload[1];
    pn6[2] = encPayload[4]; pn6[3] = encPayload[5];
    pn6[4] = encPayload[6]; pn6[5] = encPayload[7];

    DWORD plainLen = encLen - 16;
    const BYTE* cipher = encPayload + 8;
    const BYTE* rxMic  = encPayload + 8 + plainLen;

    BYTE b0[16], aad[32], rk[176], s0[16], ctr[16], cbc[16];
    int aadBlks = 2;
    build_ccmp_b0_aad(macHdr, hdrLen, pn6, plainLen, qosAadMask, b0, aad, &aadBlks);
    aes128_expand_key(tk, rk);

    ctr[0] = 0x01;
    memcpy(ctr + 1, b0 + 1, 13);
    ctr[14] = 0; ctr[15] = 0;
    aes128_encrypt_blk(rk, ctr, s0);

    DWORD blkIdx = 1;
    for (DWORD off = 0; off < plainLen; off += 16, blkIdx++) {
        BYTE ks[16];
        ctr[14] = (BYTE)(blkIdx >> 8);
        ctr[15] = (BYTE)(blkIdx & 0xFF);
        aes128_encrypt_blk(rk, ctr, ks);
        DWORD chunk = plainLen - off;
        if (chunk > 16) chunk = 16;
        for (DWORD i = 0; i < chunk; i++) plainOut[off + i] = cipher[off + i] ^ ks[i];
    }

    aes128_encrypt_blk(rk, b0, cbc);
    for (int b = 0; b < aadBlks; b++) {
        for (int i = 0; i < 16; i++) cbc[i] ^= aad[b * 16 + i];
        aes128_encrypt_blk(rk, cbc, cbc);
    }
    for (DWORD off = 0; off < plainLen; off += 16) {
        DWORD chunk = plainLen - off;
        if (chunk > 16) chunk = 16;
        for (DWORD i = 0; i < chunk; i++) cbc[i] ^= plainOut[off + i];
        aes128_encrypt_blk(rk, cbc, cbc);
    }
    BYTE calcMic[8];
    for (int i = 0; i < 8; i++) calcMic[i] = cbc[i] ^ s0[i];
    if (memcmp(calcMic, rxMic, 8) != 0) return -1;
    return (int)plainLen;
}

static int ccmp_decrypt(const BYTE tk[16], const BYTE* macHdr, int hdrLen,
                        const BYTE* encPayload, DWORD encLen, BYTE* plainOut)
{
    int dec = ccmp_decrypt_ex(tk, macHdr, hdrLen, encPayload, encLen, 0x8FU, plainOut);
    if (dec < 0 && hdrLen >= 26 && ((macHdr[0] & 0x8C) == 0x88) && (macHdr[24] & 0x80U)) {
        /* Non-SPP WPA2 APs mask QoS A-MSDU bit 7 in CCMP AAD (802.11-2016 12.5.3.3.3) */
        dec = ccmp_decrypt_ex(tk, macHdr, hdrLen, encPayload, encLen, 0x0FU, plainOut);
    }
    return dec;
}

/* ============================================================================
 * 802.11 Management Builders & Parsers
 * ============================================================================ */
static void fill_80211_hdr(BYTE* hdr, BYTE fc0, BYTE fc1, WORD dur,
                           const BYTE a1[6], const BYTE a2[6], const BYTE a3[6], WORD seq)
{
    hdr[0] = fc0; hdr[1] = fc1;
    wr16_le(hdr + 2, dur);
    memcpy(hdr + 4, a1, 6);
    memcpy(hdr + 10, a2, 6);
    memcpy(hdr + 16, a3, 6);
    wr16_le(hdr + 22, (WORD)(seq << 4));
}

static RTW_BSS_INFO* upsert_bss(WIFI_SUPP_CTX* ctx, const char* ssid, const BYTE bssid[6],
                                BYTE ch, int rssi, int secMode, WORD capab, int hasRsn, int ht)
{
    if (!ssid || !ssid[0]) return NULL;
    int match = -1;
    for (int i = 0; i < ctx->scanCount; i++) {
        if (memcmp(ctx->scanList[i].bssid, bssid, 6) == 0) { match = i; break; }
    }
    if (match < 0) {
        if (ctx->scanCount < MAX_SCANNED_APS) {
            match = ctx->scanCount++;
        } else {
            int worst = 0;
            for (int i = 1; i < ctx->scanCount; i++)
                if (ctx->scanList[i].rssiDbm < ctx->scanList[worst].rssiDbm) worst = i;
            if (rssi <= ctx->scanList[worst].rssiDbm) return NULL;
            match = worst;
        }
        ctx->scanList[match].dtim = 0;
    }
    RTW_BSS_INFO* b = &ctx->scanList[match];
    memcpy(b->ssid, ssid, 33); b->ssid[32] = '\0';
    memcpy(b->bssid, bssid, 6);
    b->channel = ch ? ch : ctx->hw->curChannel;
    b->rssiDbm = rssi;
    b->secMode = secMode;
    b->capab   = capab;
    b->hasRsnie = (BYTE)hasRsn;
    b->ht      = (BYTE)ht;
    b->valid   = 1;
    b->lastTick = GetTickCount();
    return b;
}

static void parse_beacon_or_probe(WIFI_SUPP_CTX* ctx, const BYTE* frame, DWORD len, int rssi)
{
    if (len < 36) return;
    const BYTE* bssid = frame + 16;
    WORD capab = rd16_le(frame + 34);
    BYTE dsCh = ctx->hw->curChannel;
    char ssid[34] = {0};
    int hasRsn = 0, hasWpa1 = 0, ht = 0;
    BYTE group = 0, ccmp = 0, psk = 0, mfp = 0;
    WORD htCap = 0;
    BYTE htMcs[4] = {0}, dtim = 0;
    int sec = (capab & 0x0010U) ? WIFI_SEC_WPA2_PSK : WIFI_SEC_OPEN;

    DWORD off = 36;
    while (off + 2 <= len) {
        BYTE eid = frame[off];
        BYTE elen = frame[off + 1];
        if (off + 2 + elen > len) break;
        const BYTE* val = frame + off + 2;
        if (eid == 0 && elen > 0 && elen <= 32) {
            memcpy(ssid, val, elen);
            ssid[elen] = '\0';
        } else if (eid == 3 && elen >= 1) {
            dsCh = val[0];
        } else if (eid == 61 && elen >= 1) {
            dsCh = val[0];
            ht |= 1;
        } else if (eid == 45 && elen >= 26) {
            ht |= 2;
            htCap = rd16_le(val);
            memcpy(htMcs, val + 3, 4);
        } else if (eid == 5 && elen >= 4) {
            dtim = val[1];
        } else if (eid == 48 && elen >= 8) {
            hasRsn = 1;
            sec = WIFI_SEC_WPA2_PSK;
            group = val[5];
            for (DWORD at = 6, list = 0; list < 2 && at + 2 <= elen; list++) {  /* ciphers, then kinds of login */
                DWORD n = rd16_le(val + at);
                at += 2;
                for (; n && at + 4 <= elen; n--, at += 4) {
                    if (val[at] != 0x00 || val[at + 1] != 0x0F || val[at + 2] != 0xAC) continue;
                    if (!list && val[at + 3] == 4) ccmp = 1;
                    if (list && val[at + 3] == 2)  psk = 1;
                }
                if (list && at + 2 <= elen) mfp = (BYTE)((rd16_le(val + at) >> 6) & 1);
            }
            /* Check AKM suites if long enough */
            if (elen >= 14) {
                WORD pwCnt = rd16_le(val + 6);
                DWORD akmOff = 8 + (DWORD)pwCnt * 4;
                if (akmOff + 6 <= elen) {
                    WORD akmCnt = rd16_le(val + akmOff);
                    if (akmCnt >= 1 && akmOff + 6 <= elen) {
                        const BYTE* akm = val + akmOff + 2;
                        if (akm[0] == 0x00 && akm[1] == 0x0F && akm[2] == 0xAC) {
                            if (akm[3] == 8 || akm[3] == 9) sec = WIFI_SEC_WPA3_SAE;
                            else if (akm[3] == 1 || akm[3] == 3) sec = WIFI_SEC_8021X;
                            else sec = WIFI_SEC_WPA2_PSK;
                        }
                    }
                }
            }
        } else if (eid == 221 && elen >= 4 && val[0] == 0x00 && val[1] == 0x50 && val[2] == 0xF2 && val[3] == 0x01) {
            hasWpa1 = 1;
            if (!hasRsn) sec = WIFI_SEC_WPA2_PSK;
        }
        off += 2 + elen;
    }
    RTW_BSS_INFO* b = upsert_bss(ctx, ssid, bssid, dsCh, rssi, sec, capab, hasRsn, ht == 3);
    if (!b) return;
    b->htCap = htCap;
    memcpy(b->htMcs, htMcs, 4);
    b->beaconInt = rd16_le(frame + 32);
    b->rsnGroup = group; b->rsnCcmp = ccmp; b->rsnPsk = psk; b->rsnMfp = mfp; b->wpa1 = (BYTE)hasWpa1;
    if (dtim) b->dtim = dtim;       /* only beacons carry it */
}

static int ch_is_radar(BYTE ch) { return ch >= 52 && ch <= 144; }

/* Supported rates. The 5 GHz band has no 1-11 Mbps rates; an access point may refuse a
 * station that calls them required there. */
static DWORD put_rates(BYTE* p, BYTE ch)
{
    static const BYTE g[16] = {1, 8, 0x82,0x84,0x8B,0x96,0x0C,0x12,0x18,0x24, 50, 4, 0x30,0x48,0x60,0x6C};
    static const BYTE a[10] = {1, 8, 0x8C,0x12,0x98,0x24,0xB0,0x48,0x60,0x6C};
    DWORD n = (ch > 14) ? sizeof(a) : sizeof(g);
    memcpy(p, (ch > 14) ? a : g, n);
    return n;
}

static void send_probe_req(WIFI_SUPP_CTX* ctx, const char* ssidOpt, BYTE ch)
{
    static const BYTE bcast[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};

    BYTE pkt[256];
    fill_80211_hdr(pkt, 0x40, 0x00, 0, bcast, ctx->staMac, bcast, ctx->txSeqNum++);
    DWORD p = 24;
    DWORD sLen = (ssidOpt && ssidOpt[0]) ? (DWORD)strlen(ssidOpt) : 0;
    if (sLen > 32) sLen = 32;
    pkt[p++] = 0; pkt[p++] = (BYTE)sLen;
    if (sLen) { memcpy(pkt + p, ssidOpt, sLen); p += sLen; }
    p += put_rates(pkt + p, ch);
    if (ch <= 14) {
        pkt[p++] = 3; pkt[p++] = 1; pkt[p++] = ch;
    }
    BYTE rate = (ch <= 14) ? DESC_RATE1M : DESC_RATE6M;
    rtw8822b_tx_80211(ctx->hw, pkt, p, QSEL_MGMT, rate, 1);
}

/* ============================================================================
 * EAPOL M1 / M2 / M3 / M4 & Data Bridge
 * ============================================================================ */
static void send_eapol_m2(WIFI_SUPP_CTX* ctx)
{
    static const BYTE snap[8] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00, 0x88, 0x8E};
    static const BYTE rsnie[22] = {
        0x30, 20, 0x01, 0x00,
        0x00, 0x0F, 0xAC, 0x04,
        0x01, 0x00, 0x00, 0x0F, 0xAC, 0x04,
        0x01, 0x00, 0x00, 0x0F, 0xAC, 0x02,
        0x00, 0x00
    };

    /* Compute PTK = PRF-384(PMK, "Pairwise key expansion", min/max MAC + min/max Nonce) */
    BYTE ptkInput[76];
    if (memcmp(ctx->bssid, ctx->staMac, 6) < 0) {
        memcpy(ptkInput + 0, ctx->bssid, 6); memcpy(ptkInput + 6, ctx->staMac, 6);
    } else {
        memcpy(ptkInput + 0, ctx->staMac, 6); memcpy(ptkInput + 6, ctx->bssid, 6);
    }
    if (memcmp(ctx->anonce, ctx->snonce, 32) < 0) {
        memcpy(ptkInput + 12, ctx->anonce, 32); memcpy(ptkInput + 44, ctx->snonce, 32);
    } else {
        memcpy(ptkInput + 12, ctx->snonce, 32); memcpy(ptkInput + 44, ctx->anonce, 32);
    }
    BYTE ptk[48];
    prf_384(ctx->pmk, "Pairwise key expansion", ptkInput, ptk);
    memcpy(ctx->kck, ptk + 0, 16);
    memcpy(ctx->kek, ptk + 16, 16);
    memcpy(ctx->tk,  ptk + 32, 16);

    BYTE pkt[256];
    memset(pkt, 0, sizeof(pkt));
    /* Data ToDS=1, FromDS=0 -> FC0=0x08, FC1=0x01 */
    fill_80211_hdr(pkt, 0x08, 0x01, 44, ctx->bssid, ctx->staMac, ctx->bssid, ctx->txSeqNum++);
    memcpy(pkt + 24, snap, 8);

    BYTE* eapol = pkt + 32;
    DWORD bodyLen = 95 + 22;
    eapol[0] = 0x01; /* 802.1X-2001 */
    eapol[1] = 0x03; /* EAPOL-Key */
    wr16_be(eapol + 2, (WORD)bodyLen);
    eapol[4] = 0x02; /* RSN Key Descriptor */
    wr16_be(eapol + 5, 0x010A); /* Info: v2 HMAC-SHA1-128 + Pairwise + MIC */
    wr16_be(eapol + 7, 16);     /* Key Length = 16 (CCMP-128) */
    wr64_be(eapol + 9, ctx->lastReplayCtr);
    memcpy(eapol + 17, ctx->snonce, 32);
    /* IV, RSC, ID = 0 */
    wr16_be(eapol + 97, 22); /* Key Data Len */
    memcpy(eapol + 99, rsnie, 22);
    eapol[99 + 7] = ctx->groupCipher;   /* the same as in the association request */

    BYTE mic[20];
    hmac_sha1(ctx->kck, 16, eapol, 4 + bodyLen, mic);
    memcpy(eapol + 81, mic, 16);

    BYTE txRate = (ctx->targetCh <= 14) ? DESC_RATE1M : DESC_RATE6M;
    rtw8822b_tx_80211(ctx->hw, pkt, 32 + 4 + bodyLen, QSEL_TID0, txRate, 0);
}

static void send_eapol_m4(WIFI_SUPP_CTX* ctx)
{
    static const BYTE snap[8] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00, 0x88, 0x8E};
    BYTE pkt[160];
    memset(pkt, 0, sizeof(pkt));
    fill_80211_hdr(pkt, 0x08, 0x01, 44, ctx->bssid, ctx->staMac, ctx->bssid, ctx->txSeqNum++);
    memcpy(pkt + 24, snap, 8);

    BYTE* eapol = pkt + 32;
    DWORD bodyLen = 95;
    eapol[0] = 0x01; eapol[1] = 0x03;
    wr16_be(eapol + 2, (WORD)bodyLen);
    eapol[4] = 0x02;
    wr16_be(eapol + 5, 0x030A); /* Info: v2 + Pairwise + MIC + Secure */
    wr16_be(eapol + 7, 16);
    wr64_be(eapol + 9, ctx->lastReplayCtr);

    BYTE mic[20];
    hmac_sha1(ctx->kck, 16, eapol, 4 + bodyLen, mic);
    memcpy(eapol + 81, mic, 16);

    BYTE txRate = (ctx->targetCh <= 14) ? DESC_RATE1M : DESC_RATE6M;
    rtw8822b_tx_80211(ctx->hw, pkt, 32 + 4 + bodyLen, QSEL_TID0, txRate, 0);
}

/* Answer to a Group Key message 1 (AP renews the GTK while we are connected) */
static void send_eapol_group_m2(WIFI_SUPP_CTX* ctx)
{
    static const BYTE snap[8] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00, 0x88, 0x8E};
    BYTE plain[8 + 4 + 95];
    memset(plain, 0, sizeof(plain));
    memcpy(plain, snap, 8);

    BYTE* eapol = plain + 8;
    DWORD bodyLen = 95;
    eapol[0] = 0x01; eapol[1] = 0x03;
    wr16_be(eapol + 2, (WORD)bodyLen);
    eapol[4] = 0x02;
    wr16_be(eapol + 5, 0x0302); /* Info: v2 + Group + MIC + Secure */
    wr64_be(eapol + 9, ctx->lastReplayCtr);

    BYTE mic[20];
    hmac_sha1(ctx->kck, 16, eapol, 4 + bodyLen, mic);
    memcpy(eapol + 81, mic, 16);

    /* The PTK is installed, so this data frame has to be encrypted */
    BYTE pkt[200];
    fill_80211_hdr(pkt, 0x08, 0x41, 44, ctx->bssid, ctx->staMac, ctx->bssid, ctx->txSeqNum++);
    int encLen = ccmp_encrypt(ctx->tk, pkt, 24, ctx->txPn++, plain, sizeof(plain), pkt + 24);
    BYTE txRate = (ctx->targetCh <= 14) ? DESC_RATE1M : DESC_RATE6M;
    rtw8822b_tx_80211(ctx->hw, pkt, 24U + (DWORD)encLen, QSEL_TID0, txRate, 0);
}

static void handle_eapol(WIFI_SUPP_CTX* ctx, const BYTE* eapol, DWORD len)
{
    if (len < 99) return;
    /* Use the length of the EAPOL header: the frame may carry padding behind it, and the
     * MIC does not cover that padding. */
    DWORD eapolLen = 4U + rd16_be(eapol + 2);
    if (eapolLen < 99 || eapolLen > len) return;
    len = eapolLen;
    if (eapol[0] < 1 || eapol[1] != 0x03 || eapol[4] != 0x02) return;
    WORD keyInfo = rd16_be(eapol + 5);
    QWORD replay = rd64_be(eapol + 9);
    WORD kdLen   = rd16_be(eapol + 97);

    int hasMic = (keyInfo & 0x0100U) != 0;
    int hasAck = (keyInfo & 0x0080U) != 0;
    int hasEnc = (keyInfo & 0x1000U) != 0;

    /* M1 often arrives in the same USB transfer as the association response, i.e. before
     * wifi_connect_ap() has left MLME_ASSOC_SENT. Dropping it cost a handshake timeout. */
    if (!hasMic && hasAck &&
        (ctx->state == MLME_EAPOL_WAIT_M1 || ctx->state == MLME_EAPOL_WAIT_M3 ||
         (ctx->state == MLME_ASSOC_SENT && ctx->assocOk && ctx->targetSec == WIFI_SEC_WPA2_PSK))) {
        /* EAPOL M1 (initial or AP retry) */
        int firstOrNewAnonce = (!ctx->m1Done || memcmp(ctx->anonce, eapol + 17, 32) != 0);
        ctx->lastReplayCtr = replay;
        if (firstOrNewAnonce) {
            memcpy(ctx->anonce, eapol + 17, 32);
            DWORD seed = GetTickCount() ^ 0xA55A1337U;
            for (int i = 0; i < 32; i++) {
                seed = seed * 1664525U + 1013904223U;
                ctx->snonce[i] = (BYTE)((seed >> 16) ^ ctx->staMac[i % 6] ^ (BYTE)(i * 19));
            }
        }
        ctx->m1Done = 1;
        ctx->state = MLME_EAPOL_WAIT_M3;
        send_eapol_m2(ctx);
        supp_log(ctx, firstOrNewAnonce
                 ? "[EAPOL] M1 received -> PTK derived -> sent M2!"
                 : "[EAPOL] M1 retry received -> re-sent M2!");
    } else if (hasMic && hasAck && (ctx->state == MLME_EAPOL_WAIT_M3 || ctx->state == MLME_CONNECTED)) {
        /* Verify M3 MIC */
        if (len < 99U + kdLen) return;
        BYTE copy[512];
        if (len > sizeof(copy)) return;
        memcpy(copy, eapol, len);
        BYTE rxMic[16], calcMic[20];
        memcpy(rxMic, copy + 81, 16);
        memset(copy + 81, 0, 16);
        hmac_sha1(ctx->kck, 16, copy, len, calcMic);
        if (memcmp(rxMic, calcMic, 16) != 0) {
            /* The AP sends M3 again; the handshake timeout decides about giving up */
            supp_log(ctx, "[EAPOL] MIC mismatch in key message, ignored.");
            return;
        }
        ctx->lastReplayCtr = replay;
        BYTE unwrapped[256];
        if (hasEnc && kdLen >= 24 && (kdLen % 8) == 0 && kdLen <= sizeof(unwrapped) + 8) {
            int nBlk = (kdLen / 8) - 1;
            if (aes_key_unwrap(ctx->kek, eapol + 99, nBlk, unwrapped) == 0) {
                int uLen = nBlk * 8;
                int p = 0;
                while (p + 2 <= uLen) {
                    BYTE tag = unwrapped[p], tl = unwrapped[p + 1];
                    if (tag == 0xDD && tl >= 8 && p + 2 + tl <= uLen &&
                        unwrapped[p+2] == 0x00 && unwrapped[p+3] == 0x0F && unwrapped[p+4] == 0xAC && unwrapped[p+5] == 0x01) {
                        int gLen = tl - 6;
                        if (gLen > 32) gLen = 32;
                        ctx->gtkIdx = unwrapped[p+6] & 0x03;
                        memcpy(ctx->gtk, unwrapped + p + 8, (size_t)gLen);
                        ctx->hasGtk = 1;
                    }
                    p += 2 + tl;
                }
            }
        }
        if (!(keyInfo & 0x0008U)) { /* Group key handshake: PTK stays as it is */
            if (ctx->hasTk) {
                send_eapol_group_m2(ctx);
                supp_log(ctx, "[EAPOL] Group key renewed.");
            }
            return;
        }
        send_eapol_m4(ctx);
        ctx->hasTk = 1;
        ctx->m3Done = 1;
        supp_log(ctx, "[EAPOL] M3 verified & GTK installed -> sent M4 (WPA2 LINK UP)!");
    }
}

static void rx_data(WIFI_SUPP_CTX* ctx, const BYTE* frame, DWORD len);

/* ---- Block Ack: the adapter confirms the frames by itself, putting them in order is our job */
static void ba_release(WIFI_SUPP_CTX* ctx, WIFI_BA* b)
{
    int s = b->win % WIFI_BA_WIN;
    if (b->len[s]) {
        WORD n = b->len[s];
        b->len[s] = 0; b->count--;
        rx_data(ctx, b->buf + s * WIFI_BA_SLOT, n);
    }
    b->win = (WORD)((b->win + 1) & 0x0FFF);
}

static void ba_run(WIFI_SUPP_CTX* ctx, WIFI_BA* b)
{
    while (b->count && b->len[b->win % WIFI_BA_WIN]) ba_release(ctx, b);
    b->since = GetTickCount();
}

/* Everything before seq is over, missing or not */
static void ba_move(WIFI_SUPP_CTX* ctx, WIFI_BA* b, WORD seq)
{
    int n = (seq - b->win) & 0x0FFF;
    if (n >= 2048) return;
    while (n-- > 0) {
        if (!b->count) { b->win = seq; break; }
        ba_release(ctx, b);
    }
    ba_run(ctx, b);
}

static void ba_stop(WIFI_SUPP_CTX* ctx, WIFI_BA* b)
{
    if (!b->active) return;
    for (int i = 0; i < WIFI_BA_WIN && b->count; i++) ba_release(ctx, b);
    b->active = 0;
}

static void ba_reset(WIFI_SUPP_CTX* ctx)
{
    for (int i = 0; i < 8; i++) {
        WIFI_BA* b = &ctx->ba[i];
        b->active = 0; b->count = 0;
        memset(b->len, 0, sizeof(b->len));
        if (b->buf) { free(b->buf); b->buf = NULL; }
    }
    memset(ctx->haveSeq, 0, sizeof(ctx->haveSeq));
    ctx->baFrames = ctx->baDup = ctx->dupFrames = ctx->baSkipped = 0;
}

static void ba_input(WIFI_SUPP_CTX* ctx, WIFI_BA* b, const BYTE* frame, DWORD len)
{
    WORD seq = (WORD)(rd16_le(frame + 22) >> 4);
    int  d = (seq - b->win) & 0x0FFF, s = seq % WIFI_BA_WIN;

    ctx->baFrames++;
    if (d >= 2048) { ctx->baDup++; return; }
    if (d >= WIFI_BA_WIN) {
        ba_move(ctx, b, (WORD)((seq - (WIFI_BA_WIN - 1)) & 0x0FFF));
        d = (seq - b->win) & 0x0FFF;
    }
    if (d == 0) {
        b->win = (WORD)((b->win + 1) & 0x0FFF);
        rx_data(ctx, frame, len);
        ba_run(ctx, b);
        return;
    }
    if (b->len[s]) { ctx->baDup++; return; }
    if (len > WIFI_BA_SLOT) return;
    memcpy(b->buf + s * WIFI_BA_SLOT, frame, len);
    b->len[s] = (WORD)len;
    if (b->count++ == 0) b->since = GetTickCount();
}

void wifi_rx_flush(WIFI_SUPP_CTX* ctx)
{
    for (int i = 0; i < 8; i++) {
        WIFI_BA* b = &ctx->ba[i];
        if (!b->active || !b->count || GetTickCount() - b->since < 60U) continue;
        while (!b->len[b->win % WIFI_BA_WIN]) { b->win = (WORD)((b->win + 1) & 0x0FFF); ctx->baSkipped++; }
        ba_run(ctx, b);
    }
}

static void send_block_ack_action(WIFI_SUPP_CTX* ctx, const BYTE* body, DWORD n)
{
    BYTE pkt[48];
    fill_80211_hdr(pkt, 0xD0, 0x00, 60, ctx->bssid, ctx->staMac, ctx->bssid, ctx->txSeqNum++);
    memcpy(pkt + 24, body, n);
    rtw8822b_tx_80211(ctx->hw, pkt, 24 + n, QSEL_MGMT, (ctx->targetCh <= 14) ? DESC_RATE1M : DESC_RATE6M, 0);
}

static void handle_block_ack_action(WIFI_SUPP_CTX* ctx, const BYTE* a, DWORD n)
{
    if (n >= 9 && a[1] == 0) {                          /* ADDBA request */
        WORD par = rd16_le(a + 3);
        int  tid = (par >> 2) & 15, size = par >> 6, ok;
        if (tid > 7) return;
        WIFI_BA* b = &ctx->ba[tid];
        ba_stop(ctx, b);
        if (!b->buf) b->buf = (BYTE*)malloc(WIFI_BA_WIN * WIFI_BA_SLOT);
        ok = b->buf && ctx->useHt && !ctx->baOff && (par & 2);
        if (size == 0 || size > WIFI_BA_WIN) size = WIFI_BA_WIN;
        if (ok) {
            memset(b->len, 0, sizeof(b->len));
            b->win = (WORD)(rd16_le(a + 7) >> 4);
            b->count = 0;
            b->active = 1;
        }
        BYTE r[9] = {3, 1, a[2], 0, 0, 0, 0, 0, 0};
        wr16_le(r + 3, ok ? 0 : 37);                    /* 37: declined */
        wr16_le(r + 5, (WORD)(2 | (tid << 2) | (size << 6)));
        send_block_ack_action(ctx, r, 9);
    } else if (n >= 6 && a[1] == 2) {                   /* DELBA */
        WORD par = rd16_le(a + 2);
        if ((par & 0x0800) && (par >> 12) < 8) ba_stop(ctx, &ctx->ba[par >> 12]);
    }
}

/* The access point sends the same frames again and again: our confirmations do not arrive.
 * Go on without Block Ack. */
static void ba_check(WIFI_SUPP_CTX* ctx)
{
    if (ctx->baOff || ctx->baFrames < 600) return;
    if (ctx->baDup * 5 > ctx->baFrames * 2) {
        ctx->baOff = 1;
        supp_log(ctx, "[80211n] Too many repeated frames: Block Ack turned off.");
        for (int i = 0; i < 8; i++) {
            if (!ctx->ba[i].active) continue;
            BYTE r[6] = {3, 2, 0, 0, 1, 0};
            wr16_le(r + 2, (WORD)(i << 12));
            ba_stop(ctx, &ctx->ba[i]);
            send_block_ack_action(ctx, r, 6);
        }
    }
    ctx->baFrames = ctx->baDup = 0;
}

static void on_rx_80211_cb(void* user, const BYTE* frame, DWORD len, int rssi, int swDecrypted)
{
    (void)swDecrypted;
    WIFI_SUPP_CTX* ctx = (WIFI_SUPP_CTX*)user;
    if (ctx && len >= 20 && (frame[0] & 0xFC) == 0x84 && memcmp(frame + 10, ctx->bssid, 6) == 0 &&
        memcmp(frame + 4, ctx->staMac, 6) == 0) {       /* Block Ack request: gives up older frames */
        int tid = frame[17] >> 4;
        if (tid < 8 && ctx->ba[tid].active) ba_move(ctx, &ctx->ba[tid], (WORD)(rd16_le(frame + 18) >> 4));
        return;
    }
    if (!ctx || len < 24) return;
    ctx->seenAir++;
    if (memcmp(frame + 10, ctx->bssid, 6) == 0) {
        ctx->seenAp++;
        if (memcmp(frame + 4, ctx->staMac, 6) == 0) ctx->seenMe++;
    }

    BYTE fc0 = frame[0];
    BYTE fc1 = frame[1];
    BYTE ftype = (fc0 >> 2) & 0x03;
    BYTE subtype = (fc0 >> 4) & 0x0F;

    if (ftype == 0) { /* Management */
        if (subtype == 8 || subtype == 5) {
            parse_beacon_or_probe(ctx, frame, len, rssi);
        } else if (subtype == 11 && memcmp(frame + 16, ctx->bssid, 6) == 0 && len >= 30) {
            WORD seq = rd16_le(frame + 26);
            WORD st  = rd16_le(frame + 28);
            if (seq == 2 && st == 0) ctx->authOk = 1;
            else if (st != 0) ctx->failReason = (int)st + 100;
        } else if (subtype == 1 && memcmp(frame + 16, ctx->bssid, 6) == 0 && len >= 30) {
            WORD st  = rd16_le(frame + 26);
            WORD aid = (WORD)(rd16_le(frame + 28) & 0x3FFFU);
            if (st == 0) { ctx->aid = aid; ctx->assocOk = 1; }
            else ctx->failReason = (int)st + 200;
        } else if ((subtype == 12 || subtype == 10) && memcmp(frame + 16, ctx->bssid, 6) == 0) {
            if (ctx->connected) {
                ctx->connected = 0;
                ctx->state = MLME_IDLE;
                char why[96];
                snprintf(why, sizeof(why), "[MLME] Disconnected by AP (%s, reason %u, silent for %u s).",
                         subtype == 12 ? "Deauth" : "Disassoc", len >= 26 ? (unsigned)rd16_le(frame + 24) : 0U,
                         (unsigned)((GetTickCount() - ctx->aliveTick) / 1000U));
                supp_log(ctx, why);
            } else if (ctx->assocOk && !ctx->m3Done && len >= 26) {
                /* Rejected during the handshake: do not wait for the timeout */
                ctx->failReason = (int)rd16_le(frame + 24) + 300;
            }
        } else if (subtype == 13 && len >= 30 && frame[24] == 3 && !(fc1 & 0x40) && ctx->assocOk &&
                   memcmp(frame + 10, ctx->bssid, 6) == 0 && memcmp(frame + 4, ctx->staMac, 6) == 0) {
            handle_block_ack_action(ctx, frame + 24, len - 24);
        }
        return;
    }

    if (ctx->connected) ctx->dbgRxRaw++;

    if (ftype == 2) { /* Data / QoS Data */
        if (ctx->connected) ctx->dbgRxData++;
        if (subtype != 0 && subtype != 8) return; /* Ignore Null-Data (4/12) */
        if ((fc1 & 0x03) != 0x02 || memcmp(frame + 10, ctx->bssid, 6) != 0) return;
        if (!(frame[4] & 1)) {
            /* Frames for other stations cost a useless decryption */
            if (memcmp(frame + 4, ctx->staMac, 6) != 0) return;
            ctx->rxUnicast++;
            int tid = (subtype == 8 && len > 26) ? (frame[24] & 15) : 8;
            if (tid < 8 && ctx->ba[tid].active) { ba_input(ctx, &ctx->ba[tid], frame, len); return; }
            if (tid > 8) tid = 8;
            /* Sent again because our confirmation was lost. TCP would take it for a loss. */
            WORD sc = rd16_le(frame + 22);
            if ((fc1 & 0x08) && ctx->haveSeq[tid] && ctx->lastSeq[tid] == sc) { ctx->dupFrames++; return; }
            ctx->lastSeq[tid] = sc; ctx->haveSeq[tid] = 1;
        }
        rx_data(ctx, frame, len);
    }
}

static void rx_data(WIFI_SUPP_CTX* ctx, const BYTE* frame, DWORD len)
{
    BYTE fc0 = frame[0];
    BYTE fc1 = frame[1];
    BYTE subtype = (fc0 >> 4) & 0x0F;
    {
        int hdrLen = (subtype == 8) ? 26 : 24;
        if (fc1 & 0x80) hdrLen += 4; /* Order / HT Control field */
        if (len <= (DWORD)hdrLen + 8) return;

        /* FromDS=1, ToDS=0 -> A1=DA, A2=BSSID, A3=SA */
        if ((fc1 & 0x03) != 0x02) return;
        if (memcmp(frame + 10, ctx->bssid, 6) != 0) return;
        if (ctx->connected) ctx->dbgRxBssid++;

        int isProtected = (fc1 & 0x40) != 0;
        BYTE plain[4200];
        const BYTE* llc = frame + hdrLen;
        DWORD llcLen = len - (DWORD)hdrLen;

        if (isProtected) {
            int isMcast = (frame[4] & 0x01) != 0;
            const BYTE* key = isMcast ? (ctx->hasGtk ? ctx->gtk : NULL) : (ctx->hasTk ? ctx->tk : NULL);
            if (!key || llcLen > sizeof(plain) + 16) {
                ctx->dbgRxDecFail++;
                ctx->dbgFailFc0    = fc0;
                ctx->dbgFailFc1    = fc1;
                ctx->dbgFailKeyId  = !key ? 0xFE : 0xEE;
                ctx->dbgFailEncLen = (WORD)llcLen;
                return;
            }
            int dec = ccmp_decrypt(key, frame, hdrLen, llc, llcLen, plain);
            if (dec <= 8 && isMcast && ctx->hasTk) {
                /* Some APs encrypt multicast/unicast DHCP using PTK or GTK; fallback try PTK */
                dec = ccmp_decrypt(ctx->tk, frame, hdrLen, llc, llcLen, plain);
            }
            if (dec <= 8) {
                ctx->dbgRxDecFail++;
                ctx->dbgFailFc0    = fc0;
                ctx->dbgFailFc1    = fc1;
                ctx->dbgFailKeyId  = llc[3];
                ctx->dbgFailEncLen = (WORD)llcLen;
                return;
            }
            llc = plain;
            llcLen = (DWORD)dec;
        }

        /* Handle 802.11n QoS A-MSDU subframe(s) if QoS Control bit 7 (0x80) is set */
        if (subtype == 8 && (frame[24] & 0x80) && llcLen > 22 &&
            !(llc[0] == 0xAA && llc[1] == 0xAA && llc[2] == 0x03)) {
            DWORD off = 0;
            while (off + 14 <= llcLen) {
                WORD subLen = (WORD)(((WORD)llc[off + 12] << 8) | llc[off + 13]);
                if (subLen < 8 || off + 14 + subLen > llcLen) break;
                const BYTE* sLlc = llc + off + 14;
                if (sLlc[0] == 0xAA && sLlc[1] == 0xAA && sLlc[2] == 0x03 &&
                    sLlc[3] == 0x00 && sLlc[4] == 0x00 && sLlc[5] == 0x00 &&
                    ctx->connected && subLen - 8 <= 1514) {
                    DWORD pLen = subLen - 8;
                    BYTE eth[1600];
                    memcpy(eth + 0, llc + off + 0, 6);
                    memcpy(eth + 6, llc + off + 6, 6);
                    eth[12] = sLlc[6]; eth[13] = sLlc[7];
                    memcpy(eth + 14, sLlc + 8, pLen);
                    JG_NetTapRx(eth, 14 + pLen);
                    ctx->rxFrames++;
                }
                DWORD adv = 14U + subLen;
                adv = (adv + 3U) & (~3U);
                off += adv;
            }
            return;
        }

        if (llcLen < 8 || llc[0] != 0xAA || llc[1] != 0xAA || llc[2] != 0x03 ||
            llc[3] != 0x00 || llc[4] != 0x00 || llc[5] != 0x00) {
            if (ctx->connected) {
                ctx->dbgRxLlcFail++;
                ctx->dbgFailFc0    = fc0;
                ctx->dbgFailFc1    = fc1;
                ctx->dbgFailKeyId  = llc[0];
                ctx->dbgFailEncLen = (WORD)llcLen;
            }
            return;
        }

        WORD ethType = rd16_be(llc + 6);
        if (ethType == 0x888E) {
            handle_eapol(ctx, llc + 8, llcLen - 8);
            return;
        }
        if (!ctx->connected) return;

        DWORD payLen = llcLen - 8;
        if (payLen > 1514) return;
        BYTE eth[1600];
        memcpy(eth + 0, frame + 4,  6); /* DA = A1 */
        memcpy(eth + 6, frame + 16, 6); /* SA = A3 */
        eth[12] = llc[6]; eth[13] = llc[7];
        memcpy(eth + 14, llc + 8, payLen);
        JG_NetTapRx(eth, 14 + payLen);
        ctx->rxFrames++;
    }
}

/* ============================================================================
 * Public MLME / Connect / Pump API
 * ============================================================================ */
void wifi_supp_init(WIFI_SUPP_CTX* ctx, RTW_USB_CTX* hw, rtw_log_cb logFn, void* logUser)
{
    if (!ctx) return;
    memset(ctx, 0, sizeof(*ctx));
    ctx->hw      = hw;
    ctx->logFn   = logFn;
    ctx->logUser = logUser;
    if (hw) memcpy(ctx->staMac, hw->macAddr, 6);
}

/* RX poll that never turns into a busy loop when the adapter was unplugged */
static void poll_air(WIFI_SUPP_CTX* ctx, BYTE* rxScratch, DWORD cap, int timeoutMs)
{
    DWORD start = GetTickCount();
    if (rtw8822b_rx_poll(ctx->hw, rxScratch, cap, timeoutMs, on_rx_80211_cb, ctx) <= 0 &&
        GetTickCount() == start)
        Sleep(1);
}

/* Strongest AP of the last scan that carries this SSID */
static const RTW_BSS_INFO* find_bss_by_ssid(const WIFI_SUPP_CTX* ctx, const char* ssid)
{
    const RTW_BSS_INFO* best = NULL;
    for (int i = 0; i < ctx->scanCount; i++) {
        const RTW_BSS_INFO* b = &ctx->scanList[i];
        if (memcmp(b->ssid, ssid, strlen(ssid) + 1) == 0 && (!best || b->rssiDbm > best->rssiDbm))
            best = b;
    }
    return best;
}

int wifi_scan_channels(WIFI_SUPP_CTX* ctx, const char* optionalProbeSsid)
{
    if (!ctx || !ctx->hw || !ctx->hw->hwReady) return -1;
    static const BYTE scanChs[] = {
        1, 6, 11, 36, 40, 44, 48, 149, 153, 157, 161, 165,
        2, 3, 4, 5, 7, 8, 9, 10, 12, 13,
        52, 56, 60, 64, 100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144
    };
    static BYTE rxScratch[32768];
    ctx->scanCount = 0;
    rtw8822b_set_link_state(ctx->hw, NULL, 0);
    supp_log(ctx, "[SCAN] Sweeping 2.4GHz + 5GHz channels via RF Probe/Beacon...");
    rtw8822b_set_scanning(ctx->hw, 1);

    for (size_t i = 0; i < sizeof(scanChs); i++) {
        BYTE ch = scanChs[i];
        rtw8822b_set_channel(ctx->hw, ch, 0, 1);
        /* Channels shared with radar: only listen. A beacon comes every 102 ms. */
        DWORD waitMs = (i < 12) ? 80 : 65;
        if (ch_is_radar(ch)) waitMs = 125;
        else {
            /* Ask everybody, and by name for a hidden network */
            send_probe_req(ctx, NULL, ch);
            if (optionalProbeSsid && optionalProbeSsid[0]) send_probe_req(ctx, optionalProbeSsid, ch);
        }
        DWORD endTick = GetTickCount() + waitMs;
        while ((int)(endTick - GetTickCount()) > 0) {
            poll_air(ctx, rxScratch, sizeof(rxScratch), 12);
        }
    }
    rtw8822b_set_scanning(ctx->hw, 0);

    char msg[128];
    snprintf(msg, sizeof(msg), "[SCAN] Sweep complete: %d live AP beacon/probe entries captured.", ctx->scanCount);
    supp_log(ctx, msg);
    return ctx->scanCount;
}

static void send_auth_req(WIFI_SUPP_CTX* ctx)
{
    BYTE pkt[64];
    fill_80211_hdr(pkt, 0xB0, 0x00, 314, ctx->bssid, ctx->staMac, ctx->bssid, ctx->txSeqNum++);
    wr16_le(pkt + 24, 0x0000); /* Open System */
    wr16_le(pkt + 26, 0x0001); /* Seq 1 */
    wr16_le(pkt + 28, 0x0000); /* Status 0 */
    BYTE rate = (ctx->targetCh <= 14) ? DESC_RATE1M : DESC_RATE6M;
    if (rtw8822b_tx_80211(ctx->hw, pkt, 30, QSEL_MGMT, rate, 0) < 0) ctx->sendFail++;
}

static void send_assoc_req(WIFI_SUPP_CTX* ctx)
{
    static const BYTE rsnie[22] = {
        0x30, 20, 0x01, 0x00,
        0x00, 0x0F, 0xAC, 0x04,
        0x01, 0x00, 0x00, 0x0F, 0xAC, 0x04,
        0x01, 0x00, 0x00, 0x0F, 0xAC, 0x02,
        0x00, 0x00
    };

    BYTE pkt[256];
    fill_80211_hdr(pkt, 0x00, 0x00, 314, ctx->bssid, ctx->staMac, ctx->bssid, ctx->txSeqNum++);
    DWORD p = 24;
    int is5g = (ctx->targetCh > 14);
    /* Short preamble and short slot exist on 2.4 GHz only. Channels shared with radar need
     * spectrum management, some access points refuse a station without it there. */
    WORD capab = 0x0001U | (is5g ? 0U : 0x0420U) | (ctx->targetSec != WIFI_SEC_OPEN ? 0x0010U : 0U);
    if (ch_is_radar(ctx->targetCh)) capab |= 0x0100U;
    wr16_le(pkt + p, capab); p += 2;
    wr16_le(pkt + p, 10);    p += 2; /* Listen interval */

    DWORD sLen = (DWORD)strlen(ctx->targetSsid);
    if (sLen > 32) sLen = 32;
    pkt[p++] = 0; pkt[p++] = (BYTE)sLen;
    memcpy(pkt + p, ctx->targetSsid, sLen); p += sLen;

    p += put_rates(pkt + p, ctx->targetCh);
    if (ch_is_radar(ctx->targetCh)) {
        static const BYTE power[4] = {33, 2, 0, 17};                              /* dBm */
        static const BYTE chans[10] = {36, 8, 36, 4, 52, 4, 100, 12, 149, 5};     /* first, count */
        memcpy(pkt + p, power, 4);  p += 4;
        memcpy(pkt + p, chans, 10); p += 10;
    }
    if (ctx->targetSec == WIFI_SEC_WPA2_PSK) {
        memcpy(pkt + p, rsnie, 22);
        pkt[p + 7] = ctx->groupCipher;
        p += 22;
    }
    if (ctx->useHt) {
        /* 802.11n, 20 MHz, one or two streams, short guard interval, up to 32KB per burst; needs WMM */
        static const BYTE ht[28] = {45, 26, 0x2C, 0x00, 0x1E, 0xFF, 0xFF};
        static const BYTE wmm[9] = {221, 7, 0x00, 0x50, 0xF2, 0x02, 0x00, 0x01, 0x00};
        memcpy(pkt + p, ht, 28);
        if (ctx->hw->rxStreams < 2) pkt[p + 6] = 0;
        p += 28;
        memcpy(pkt + p, wmm, 9); p += 9;
    }

    BYTE rate = (ctx->targetCh <= 14) ? DESC_RATE1M : DESC_RATE6M;
    if (rtw8822b_tx_80211(ctx->hw, pkt, p, QSEL_MGMT, rate, 0) < 0) ctx->sendFail++;
}

static int wifi_connect_attempt(WIFI_SUPP_CTX* ctx);

/* Says which side stayed silent: nothing on the air, only the access point's own beacons, or answers to us */
static void log_attempt(WIFI_SUPP_CTX* ctx, const char* step)
{
    const RTW_BSS_INFO* ap = NULL;
    char msg[140];
    for (int i = 0; i < ctx->scanCount; i++)
        if (memcmp(ctx->scanList[i].bssid, ctx->bssid, 6) == 0) ap = &ctx->scanList[i];
    snprintf(msg, sizeof(msg), "[DIAG] %s ch=%u rssi=%d 11n=%d group=%u air=%u ap=%u me=%u sendFail=%u", step,
             (unsigned)ctx->targetCh, ap ? ap->rssiDbm : 0, ctx->useHt, (unsigned)ctx->groupCipher,
             (unsigned)ctx->seenAir, (unsigned)ctx->seenAp, (unsigned)ctx->seenMe, (unsigned)ctx->sendFail);
    supp_log(ctx, msg);
    rtw8822b_log_state(ctx->hw);
}

/* What this program cannot do ends in silence or a refusal: say it instead. NULL: nothing known against it */
static const char* why_not(const RTW_BSS_INFO* b, int sec)
{
    if (sec != WIFI_SEC_WPA2_PSK) return NULL;
    if (!b->hasRsnie)
        return b->wpa1 ? "[ERR] This access point has only the old WPA. Set it to WPA2 (AES)." : NULL;
    if (!b->rsnPsk)  return "[ERR] This access point takes only WPA3 or company logins. Set it to WPA2 or WPA2/WPA3.";
    if (!b->rsnCcmp) return "[ERR] This access point offers only TKIP. Set its encryption to AES.";
    if (b->rsnMfp)   return "[ERR] This access point requires protected management frames (PMF). Set PMF to optional.";
    return NULL;
}

int wifi_connect_ap(WIFI_SUPP_CTX* ctx, const char* ssid, const BYTE* optBssid,
                    BYTE channel, int secMode, const char* passphrase)
{
    if (!ctx || !ctx->hw || !ctx->hw->hwReady || !ssid || !ssid[0]) return -1;

    ctx->connected  = 0;
    ctx->stopRequested = 0;

    memcpy(ctx->staMac, ctx->hw->macAddr, 6);
    snprintf(ctx->targetSsid, sizeof(ctx->targetSsid), "%s", ssid);
    snprintf(ctx->passphrase, sizeof(ctx->passphrase), "%s", passphrase ? passphrase : "");
    ctx->targetSec = (BYTE)secMode;
    ctx->targetCh  = channel;

    if (secMode == WIFI_SEC_WPA3_SAE || secMode == WIFI_SEC_8021X) {
        supp_log(ctx, "[MLME] Note: Stage-2 implements Open & WPA2-PSK (AES-CCMP); trying WPA2-PSK compatibility.");
        ctx->targetSec = WIFI_SEC_WPA2_PSK;
    }

    /* Resolve AP BSSID + Channel if missing or hidden/manual */
    int haveBssid = 0;
    if (optBssid) {
        for (int i = 0; i < 6; i++) if (optBssid[i]) haveBssid = 1;
    }
    if (haveBssid && channel != 0) {
        memcpy(ctx->bssid, optBssid, 6);
    } else {
        const RTW_BSS_INFO* b = find_bss_by_ssid(ctx, ssid);
        for (int pass = 0; !b && pass < 2; pass++) {
            wifi_scan_channels(ctx, ssid);
            b = find_bss_by_ssid(ctx, ssid);
        }
        haveBssid = (b != NULL);
        if (b) {
            memcpy(ctx->bssid, b->bssid, 6);
            ctx->targetCh = b->channel;
        }
    }

    if (!haveBssid) {
        supp_log(ctx, "[MLME] AP BSSID not found in RF scan for selected SSID.");
        return -1;
    }

    char msg[140];
    snprintf(msg, sizeof(msg), "[MLME] Connecting to '%s' (BSSID %02X:%02X:%02X:%02X:%02X:%02X Ch %d)...",
             ctx->targetSsid, ctx->bssid[0], ctx->bssid[1], ctx->bssid[2],
             ctx->bssid[3], ctx->bssid[4], ctx->bssid[5], (int)ctx->targetCh);
    supp_log(ctx, msg);

    if (ctx->targetSec == WIFI_SEC_WPA2_PSK) {
        supp_log(ctx, "[CRYPTO] Deriving 256-bit PMK via PBKDF2-HMAC-SHA1 (4096 iters)...");
        pbkdf2_sha1(ctx->passphrase, ctx->targetSsid, ctx->pmk);
    }

    /* A single lost frame must not fail the whole connection */
    for (int attempt = 1; attempt <= 3; attempt++) {
        const RTW_BSS_INFO* ap = NULL;
        for (int i = 0; i < ctx->scanCount; i++)
            if (memcmp(ctx->scanList[i].bssid, ctx->bssid, 6) == 0) ap = &ctx->scanList[i];
        if (ctx->htOff == 1) { memcpy(ctx->htOffAp, ctx->bssid, 6); ctx->htOff = 2; }
        ctx->groupCipher = (ap && ap->rsnGroup == 2) ? 2 : 4;
        if (ap && why_not(ap, ctx->targetSec)) {
            supp_log(ctx, why_not(ap, ctx->targetSec));
            break;
        }
        ctx->useHt  = ap && ap->ht && !(ctx->htOff && memcmp(ctx->htOffAp, ctx->bssid, 6) == 0);
        ctx->txFast = ap && ap->rssiDbm >= -62;
        memset(&ctx->hw->link, 0, sizeof(ctx->hw->link));
        if (ap) {
            JG_WLAN_REQUEST* l = &ctx->hw->link;
            l->beaconInterval = ap->beaconInt;
            l->dtimPeriod     = ap->dtim;
            l->capability     = ap->capab;
            l->htSupported    = (BYTE)ctx->useHt;
            l->htCapability   = ap->htCap;
            memcpy(l->htMcs, ap->htMcs, 4);
        }
        if (wifi_connect_attempt(ctx) == 0) {
            supp_log(ctx, ctx->useHt ? (ctx->hw->rxStreams < 2 ? "[80211n] Connected with 802.11n (up to 72 Mbps)." :
                                        "[80211n] Connected with 802.11n (up to 144 Mbps receive).") :
                                       "[MLME] Connected with 802.11a/g (up to 54 Mbps).");
            return 0;
        }
        if (ctx->useHt && ctx->authOk && !ctx->m1Done) {
            ctx->htOff = 1;     /* the next try goes without it */
            supp_log(ctx, "[80211n] Not accepted, going on with 802.11a/g.");
            if (attempt == 2) attempt = 1;
        }
        if (attempt == 3 || ctx->stopRequested) break;
        /* AP kept answering M2 with a new M1: nearly always a wrong password */
        if (attempt == 2 && ctx->m1Done) break;

        snprintf(msg, sizeof(msg), "[MLME] Retrying connection (%d/3)...", attempt + 1);
        supp_log(ctx, msg);
        if (!ctx->authOk && ctx->failReason == 0) {
            /* No answer at all: the transmitter may have started badly, or the AP may have changed
             * its channel since the scan */
            if (rtw8822b_restart(ctx->hw) < 0) break;
            wifi_scan_channels(ctx, ctx->targetSsid);
            const RTW_BSS_INFO* b = find_bss_by_ssid(ctx, ctx->targetSsid);
            if (b) {
                memcpy(ctx->bssid, b->bssid, 6);
                ctx->targetCh = b->channel;
            }
        } else {
            Sleep(300);
        }
    }
    rtw8822b_set_link_state(ctx->hw, NULL, 0);
    return -1;
}

/* One authentication + association + 4-way handshake with ctx->bssid on ctx->targetCh */
static int wifi_connect_attempt(WIFI_SUPP_CTX* ctx)
{
    static BYTE rxScratch[32768];   /* more than the adapter can hand over at once */
    char msg[140];

    ba_reset(ctx);
    ctx->baOff      = 0;
    ctx->filterState = 0;
    ctx->state      = MLME_IDLE;
    ctx->hasTk      = 0;
    ctx->hasGtk     = 0;
    ctx->txPn       = 1;
    ctx->authOk     = 0;
    ctx->assocOk    = 0;
    ctx->m1Done     = 0;
    ctx->m3Done     = 0;
    ctx->failReason = 0;
    ctx->hw->txAcked = ctx->hw->txLost = 0;
    ctx->seenAir = ctx->seenAp = ctx->seenMe = ctx->sendFail = 0;

    rtw8822b_set_channel(ctx->hw, ctx->targetCh, 0, 1);
    rtw8822b_set_link_state(ctx->hw, ctx->bssid, 0);

    /* Proactively clear any stale STA session on the AP from a prior boot */
    {
        BYTE deauth[32];
        fill_80211_hdr(deauth, 0xC0, 0x00, 314, ctx->bssid, ctx->staMac, ctx->bssid, ctx->txSeqNum++);
        wr16_le(deauth + 24, 3);
        rtw8822b_tx_80211(ctx->hw, deauth, 26, QSEL_MGMT,
                          (ctx->targetCh <= 14) ? DESC_RATE1M : DESC_RATE6M, 0);
        Sleep(25);
    }

    /* 1. 802.11 Authentication */
    ctx->state = MLME_AUTH_SENT;
    for (int retry = 0; retry < 6 && !ctx->authOk && !ctx->failReason; retry++) {
        send_auth_req(ctx);
        DWORD endTick = GetTickCount() + 450;
        while ((int)(endTick - GetTickCount()) > 0 && !ctx->authOk && !ctx->failReason) {
            poll_air(ctx, rxScratch, sizeof(rxScratch), 15);
        }
    }
    if (!ctx->authOk) {
        snprintf(msg, sizeof(msg), "[MLME] Authentication timed out/rejected (reason=%d ch=%u).",
                 ctx->failReason, (unsigned)ctx->targetCh);
        supp_log(ctx, msg);
        log_attempt(ctx, "auth");
        ctx->state = MLME_IDLE;
        return -1;
    }
    supp_log(ctx, "[MLME] 802.11 Open Authentication accepted.");

    /* 2. 802.11 Association */
    ctx->state = MLME_ASSOC_SENT;
    for (int retry = 0; retry < 6 && !ctx->assocOk && !ctx->failReason; retry++) {
        send_assoc_req(ctx);
        DWORD endTick = GetTickCount() + 450;
        while ((int)(endTick - GetTickCount()) > 0 && !ctx->assocOk && !ctx->failReason) {
            poll_air(ctx, rxScratch, sizeof(rxScratch), 15);
        }
    }
    if (!ctx->assocOk) {
        snprintf(msg, sizeof(msg), "[MLME] Association timed out/rejected (reason=%d ch=%u).",
                 ctx->failReason, (unsigned)ctx->targetCh);
        supp_log(ctx, msg);
        log_attempt(ctx, "assoc");
        ctx->state = MLME_IDLE;
        return -1;
    }
    snprintf(msg, sizeof(msg), "[MLME] Associated (AID=%u)!", (unsigned)ctx->aid);
    supp_log(ctx, msg);
    ctx->hw->link.aid = ctx->aid;
    if (ctx->hw->builtIn) rtw8822b_set_link_state(ctx->hw, ctx->bssid, 1);  /* it wants to know before data flows */

    /* 3. WPA2-PSK 4-Way Handshake */
    if (ctx->targetSec == WIFI_SEC_WPA2_PSK) {
        if (!ctx->m1Done) ctx->state = MLME_EAPOL_WAIT_M1; /* M1 may already be answered */
        DWORD hsEnd = GetTickCount() + 6000;
        while ((int)(hsEnd - GetTickCount()) > 0 && !ctx->m3Done && !ctx->failReason && !ctx->stopRequested) {
            poll_air(ctx, rxScratch, sizeof(rxScratch), 20);
        }
        if (!ctx->m3Done) {
            snprintf(msg, sizeof(msg),
                     "[EAPOL] 4-Way Handshake timed out (m1=%d m3=%d fail=%d ch=%u; verify passphrase).",
                     ctx->m1Done, ctx->m3Done, ctx->failReason, (unsigned)ctx->targetCh);
            supp_log(ctx, msg);
            log_attempt(ctx, "keys");
            ctx->state = MLME_IDLE;
            return -1;
        }
    }

    ctx->state = MLME_CONNECTED;
    ctx->connected = 1;
    rtw8822b_set_link_state(ctx->hw, ctx->bssid, 1);
    return 0;
}

void wifi_disconnect(WIFI_SUPP_CTX* ctx)
{
    if (!ctx) return;
    ctx->stopRequested = 1;
    if (ctx->hw && ctx->hw->hwReady && ctx->connected) {
        BYTE pkt[32];
        fill_80211_hdr(pkt, 0xC0, 0x00, 314, ctx->bssid, ctx->staMac, ctx->bssid, ctx->txSeqNum++);
        wr16_le(pkt + 24, 3); /* Reason: Leaving BSS */
        rtw8822b_tx_80211(ctx->hw, pkt, 26, QSEL_MGMT, DESC_RATE6M, 0);
        rtw8822b_set_link_state(ctx->hw, NULL, 0);
    }
    ctx->connected = 0;
    ctx->hasTk     = 0;
    ctx->hasGtk    = 0;
    ctx->state     = MLME_IDLE;
}

static int drain_tx_tap_frames(WIFI_SUPP_CTX* ctx, int maxFrames)
{
    static const BYTE snapHdr[6] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00};
    BYTE ethBuf[1600];
    BYTE wlanBuf[2200];
    int sent = 0;

    for (int q = 0; q < maxFrames; q++) {
        int ethLen = JG_NetTapTxPop(ethBuf, sizeof(ethBuf));
        if (ethLen < 14 || ethLen > 1520) break;

        const BYTE* da = ethBuf;
        const BYTE* sa = ethBuf + 6;
        const BYTE* et = ethBuf + 12;
        const BYTE* ipPay = ethBuf + 14;
        DWORD ipLen = (DWORD)(ethLen - 14);

        BYTE llcPlain[1600];
        memcpy(llcPlain + 0, snapHdr, 6);
        llcPlain[6] = et[0]; llcPlain[7] = et[1];
        memcpy(llcPlain + 8, ipPay, ipLen);
        DWORD plainLen = 8 + ipLen;

        int useEnc = (ctx->targetSec == WIFI_SEC_WPA2_PSK && ctx->hasTk);
        fill_80211_hdr(wlanBuf, 0x08, (BYTE)(0x01 | (useEnc ? 0x40 : 0x00)),
                       44, ctx->bssid, sa, da, ctx->txSeqNum++);

        DWORD totalLen;
        if (useEnc) {
            int encLen = ccmp_encrypt(ctx->tk, wlanBuf, 24, ctx->txPn++,
                                      llcPlain, plainLen, wlanBuf + 24);
            totalLen = 24U + (DWORD)encLen;
        } else {
            memcpy(wlanBuf + 24, llcPlain, plainLen);
            totalLen = 24U + plainLen;
        }

        /* Infrastructure STA ToDS=1: start at 11M(2.4G, weak signal)/24M with DISDATAFB=0 HW rate fallback */
        BYTE rate = (ctx->targetCh <= 14 && !ctx->txFast) ? DESC_RATE11M : DESC_RATE24M;
        rtw8822b_tx_80211(ctx->hw, wlanBuf, totalLen, QSEL_TID0, rate, 0);
        ctx->txFrames++;
        sent++;
    }
    return sent;
}

/* While connected the adapter hands over every frame on the channel, also those of the neighbours.
 * Turn that off once data flows, and on again if our own frames stop with it. */
static void filter_step(WIFI_SUPP_CTX* ctx)
{
    DWORD now = GetTickCount();
    if (ctx->filterState == 0) {
        if (!ctx->filterTick || ctx->rxUnicast < 40) { ctx->filterTick = now ? now : 1; return; }
        if (now - ctx->filterTick < 3000U) return;
        rtw8822b_set_promisc(ctx->hw, 0);
        ctx->filterState = 1; ctx->filterTick = now;
        ctx->filterRx = ctx->rxUnicast; ctx->filterTx = ctx->txFrames;
    } else if (ctx->filterState == 1) {
        if (ctx->rxUnicast - ctx->filterRx >= 20) { ctx->filterState = 2; return; }
        if (now - ctx->filterTick < 1500U || ctx->txFrames - ctx->filterTx < 5) return;
        if (ctx->rxUnicast == ctx->filterRx) {
            rtw8822b_set_promisc(ctx->hw, 1);
            ctx->filterState = 3;
            supp_log(ctx, "[WIFI] Hardware filter does not work here, turned off.");
        } else {
            ctx->filterTick = now; ctx->filterTx = ctx->txFrames;
        }
    }
}

/* A program that only listens sends nothing for minutes, and access points drop such a station.
 * An empty data frame twice a minute shows that we are still there. */
static void keep_alive(WIFI_SUPP_CTX* ctx)
{
    DWORD now = GetTickCount();
    if (!ctx->aliveTick || ctx->txFrames != ctx->aliveTx) {
        ctx->aliveTick = now;
        ctx->aliveTx = ctx->txFrames;
        return;
    }
    if (now - ctx->aliveTick < 30000U) return;
    BYTE pkt[24];
    BYTE rate = (ctx->targetCh <= 14 && !ctx->txFast) ? DESC_RATE11M : DESC_RATE24M;
    fill_80211_hdr(pkt, 0x48 /* Null data */, 0x01 /* ToDS */, 44, ctx->bssid, ctx->staMac, ctx->bssid, ctx->txSeqNum++);
    rtw8822b_tx_80211(ctx->hw, pkt, sizeof(pkt), QSEL_TID0, rate, 0);
    ctx->aliveTick = now;
}

int wifi_data_pump_step(WIFI_SUPP_CTX* ctx, BYTE* rxScratch, DWORD rxScratchCap)
{
    if (!ctx || !ctx->hw || !ctx->hw->hwReady || !ctx->connected) return 0;

    static DWORD lastTraffic;
    int work = 0, rx = 0;
    /* A frame queued during the first RX wait below leaves only after it ends, so that wait is
     * short while data is flowing and long only when idle */
    int firstWait = (GetTickCount() - lastTraffic < 200U) ? 2 : 10;

    /* Flush any queued TX packets before blocking on RX */
    work += drain_tx_tap_frames(ctx, 16);

    /* 1. Drain RX Bulk IN packets from RTL8822BU (fast burst drain, low idle timeout) */
    for (int i = 0; i < 24; i++) {
        int n = rtw8822b_rx_poll(ctx->hw, rxScratch, rxScratchCap, (i == 0) ? firstWait : 1, on_rx_80211_cb, ctx);
        if (n <= 0) break;
        rx += n;
        /* Answers must not wait until the burst is over: the sender speeds up with every one */
        work += drain_tx_tap_frames(ctx, 4);
    }
    wifi_rx_flush(ctx);
    ba_check(ctx);
    filter_step(ctx);
    if (ctx->connected) keep_alive(ctx);

    /* 2. Flush TCP ACKs / replies generated by incoming RX immediately */
    int tx = drain_tx_tap_frames(ctx, 24);
    if (rx && !tx)
    {
        /* The network task wakes once per millisecond: give it that long to answer */
        Sleep(1);
        tx = drain_tx_tap_frames(ctx, 24);
    }
    work += rx + tx;
    if (work) lastTraffic = GetTickCount();
    return work;
}
