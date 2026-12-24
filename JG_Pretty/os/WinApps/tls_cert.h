/*
 * tls_cert.h - part of tls_client.c: is the server really the one in the address bar?
 *
 *   RSA (2048-4096 bit, PKCS#1 v1.5 and PSS) and ECDSA (P-256, P-384) signature checks,
 *   SHA-256/384/512, X.509 certificates, chain up to a root in tls_roots.h,
 *   host name, validity period, name constraints.
 *
 * Not checked: whether a certificate was revoked (CRL, OCSP).
 */
#include "tls_roots.h"

/* ============================================================ SHA-384 / SHA-512 */
static const tls_u64 k_sha512[80] = {
    0x428a2f98d728ae22ULL,0x7137449123ef65cdULL,0xb5c0fbcfec4d3b2fULL,0xe9b5dba58189dbbcULL,0x3956c25bf348b538ULL,0x59f111f1b605d019ULL,0x923f82a4af194f9bULL,0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL,0x12835b0145706fbeULL,0x243185be4ee4b28cULL,0x550c7dc3d5ffb4e2ULL,0x72be5d74f27b896fULL,0x80deb1fe3b1696b1ULL,0x9bdc06a725c71235ULL,0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL,0xefbe4786384f25e3ULL,0x0fc19dc68b8cd5b5ULL,0x240ca1cc77ac9c65ULL,0x2de92c6f592b0275ULL,0x4a7484aa6ea6e483ULL,0x5cb0a9dcbd41fbd4ULL,0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL,0xa831c66d2db43210ULL,0xb00327c898fb213fULL,0xbf597fc7beef0ee4ULL,0xc6e00bf33da88fc2ULL,0xd5a79147930aa725ULL,0x06ca6351e003826fULL,0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL,0x2e1b21385c26c926ULL,0x4d2c6dfc5ac42aedULL,0x53380d139d95b3dfULL,0x650a73548baf63deULL,0x766a0abb3c77b2a8ULL,0x81c2c92e47edaee6ULL,0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL,0xa81a664bbc423001ULL,0xc24b8b70d0f89791ULL,0xc76c51a30654be30ULL,0xd192e819d6ef5218ULL,0xd69906245565a910ULL,0xf40e35855771202aULL,0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL,0x1e376c085141ab53ULL,0x2748774cdf8eeb99ULL,0x34b0bcb5e19b48a8ULL,0x391c0cb3c5c95a63ULL,0x4ed8aa4ae3418acbULL,0x5b9cca4f7763e373ULL,0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL,0x78a5636f43172f60ULL,0x84c87814a1f0ab72ULL,0x8cc702081a6439ecULL,0x90befffa23631e28ULL,0xa4506cebde82bde9ULL,0xbef9a3f7b2c67915ULL,0xc67178f2e372532bULL,
    0xca273eceea26619cULL,0xd186b8c721c0c207ULL,0xeada7dd6cde0eb1eULL,0xf57d4f7fee6ed178ULL,0x06f067aa72176fbaULL,0x0a637dc5a2c898a6ULL,0x113f9804bef90daeULL,0x1b710b35131c471bULL,
    0x28db77f523047d84ULL,0x32caab7b40c72493ULL,0x3c9ebe0a15c9bebcULL,0x431d67c49c100d4cULL,0x4cc5d4becb3e42b6ULL,0x597f299cfc657e2aULL,0x5fcb6fab3ad6faecULL,0x6c44198c4a475817ULL
};
static void sha512_block(tls_u64 h[8], const tls_u8* p)
{
#define RR(x, n) ((x) >> (n) | (x) << (64 - (n)))
    tls_u64 w[80], v[8];
    for (int i = 0; i < 16; i++) w[i] = rd_be64(p + 8 * i);
    for (int i = 16; i < 80; i++)
        w[i] = w[i - 16] + w[i - 7] + (RR(w[i - 15], 1) ^ RR(w[i - 15], 8) ^ w[i - 15] >> 7) + (RR(w[i - 2], 19) ^ RR(w[i - 2], 61) ^ w[i - 2] >> 6);
    for (int i = 0; i < 8; i++) v[i] = h[i];
    for (int i = 0; i < 80; i++)
    {
        tls_u64 a = v[0], e = v[4];
        tls_u64 t1 = v[7] + (RR(e, 14) ^ RR(e, 18) ^ RR(e, 41)) + ((e & v[5]) ^ (~e & v[6])) + k_sha512[i] + w[i];
        tls_u64 t2 = (RR(a, 28) ^ RR(a, 34) ^ RR(a, 39)) + ((a & v[1]) ^ (a & v[2]) ^ (v[1] & v[2]));
        for (int k = 7; k > 0; k--) v[k] = v[k - 1];
        v[4] += t1; v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) h[i] += v[i];
#undef RR
}
/* bits: 256, 384 or 512; returns the length in bytes */
static int sha_once(int bits, const tls_u8* d, tls_u32 n, tls_u8 out[64])
{
    static const tls_u64 iv[2][8] = {
        {0xcbbb9d5dc1059ed8ULL,0x629a292a367cd507ULL,0x9159015a3070dd17ULL,0x152fecd8f70e5939ULL,0x67332667ffc00b31ULL,0x8eb44a8768581511ULL,0xdb0c2e0d64f98fa7ULL,0x47b5481dbefa4fa4ULL},
        {0x6a09e667f3bcc908ULL,0xbb67ae8584caa73bULL,0x3c6ef372fe94f82bULL,0xa54ff53a5f1d36f1ULL,0x510e527fade682d1ULL,0x9b05688c2b3e6c1fULL,0x1f83d9abfb41bd6bULL,0x5be0cd19137e2179ULL}
    };
    tls_u64 h[8]; tls_u8 last[256]; tls_u32 i = 0, rest;
    if (bits == 256) { sha256_once(d, n, out); return 32; }
    for (int k = 0; k < 8; k++) h[k] = iv[bits == 512][k];
    for (; i + 128 <= n; i += 128) sha512_block(h, d + i);
    rest = n - i;
    memset(last, 0, sizeof(last));
    if (rest) memcpy(last, d + i, rest);
    last[rest] = 0x80;
    tls_u32 total = rest + 17 <= 128 ? 128 : 256;
    wr_be64(last + total - 8, (tls_u64)n * 8);
    sha512_block(h, last);
    if (total == 256) sha512_block(h, last + 128);
    for (int k = 0; k < bits / 64; k++) wr_be64(out + 8 * k, h[k]);
    return bits / 8;
}

/* ============================================================ numbers modulo an odd m (Montgomery) */
#define BN_MAX 128                      /* 4096 bits */
typedef struct { int n; tls_u32 inv; tls_u32 m[BN_MAX], rr[BN_MAX]; } MOD;

static void bn_from(tls_u32* o, int n, const tls_u8* p, int len)       /* big endian; the caller checked that it fits */
{
    for (int i = 0; i < n; i++) o[i] = 0;
    for (int i = 0; i < len && i / 4 < n; i++) o[i / 4] |= (tls_u32)p[len - 1 - i] << (i % 4 * 8);
}
static int bn_cmp(const tls_u32* a, const tls_u32* b, int n) { while (n--) if (a[n] != b[n]) return a[n] < b[n] ? -1 : 1; return 0; }
static int bn_zero(const tls_u32* a, int n) { tls_u32 x = 0; while (n--) x |= a[n]; return !x; }
static tls_u32 bn_sub(tls_u32* o, const tls_u32* a, const tls_u32* b, int n)
{
    tls_u64 br = 0;
    for (int i = 0; i < n; i++) { tls_u64 d = (tls_u64)a[i] - b[i] - br; o[i] = (tls_u32)d; br = d >> 63; }
    return (tls_u32)br;
}
static tls_u32 bn_add(tls_u32* o, const tls_u32* a, const tls_u32* b, int n)
{
    tls_u64 c = 0;
    for (int i = 0; i < n; i++) { c += (tls_u64)a[i] + b[i]; o[i] = (tls_u32)c; c >>= 32; }
    return (tls_u32)c;
}
static void mod_add(const MOD* M, tls_u32* o, const tls_u32* a, const tls_u32* b) { if (bn_add(o, a, b, M->n) || bn_cmp(o, M->m, M->n) >= 0) bn_sub(o, o, M->m, M->n); }
static void mod_sub(const MOD* M, tls_u32* o, const tls_u32* a, const tls_u32* b) { if (bn_sub(o, a, b, M->n)) bn_add(o, o, M->m, M->n); }
/* o = a * b / 2^(32 n) mod m */
static void mod_mul(const MOD* M, tls_u32* o, const tls_u32* a, const tls_u32* b)
{
    tls_u32 t[BN_MAX + 2]; int n = M->n;
    for (int i = 0; i < n + 2; i++) t[i] = 0;
    for (int i = 0; i < n; i++)
    {
        tls_u64 c = 0; tls_u32 q;
        for (int j = 0; j < n; j++) { c += (tls_u64)a[j] * b[i] + t[j]; t[j] = (tls_u32)c; c >>= 32; }
        c += t[n]; t[n] = (tls_u32)c; t[n + 1] = (tls_u32)(c >> 32);
        q = t[0] * M->inv;
        c = ((tls_u64)q * M->m[0] + t[0]) >> 32;
        for (int j = 1; j < n; j++) { c += (tls_u64)q * M->m[j] + t[j]; t[j - 1] = (tls_u32)c; c >>= 32; }
        c += t[n]; t[n - 1] = (tls_u32)c; t[n] = t[n + 1] + (tls_u32)(c >> 32);
    }
    if (t[n] || bn_cmp(t, M->m, n) >= 0) bn_sub(o, t, M->m, n); else for (int i = 0; i < n; i++) o[i] = t[i];
}
static int mod_init(MOD* M, const tls_u8* p, int len)
{
    while (len && !*p) { p++; len--; }
    if (len < 16 || len > BN_MAX * 4 || !(p[len - 1] & 1)) return 0;
    M->n = (len + 3) / 4;
    bn_from(M->m, M->n, p, len);
    tls_u32 x = 1;
    for (int i = 0; i < 5; i++) x *= 2 - M->m[0] * x;
    M->inv = 0 - x;
    /* 2^(64 n) mod m by doubling, starting below m */
    for (int i = 0; i < M->n; i++) M->rr[i] = 0;
    M->rr[0] = 1;
    for (int i = 0; i < 64 * M->n; i++) mod_add(M, M->rr, M->rr, M->rr);
    return 1;
}
static void mod_in(const MOD* M, tls_u32* o, const tls_u32* a) { mod_mul(M, o, a, M->rr); }
static void mod_out(const MOD* M, tls_u32* o, const tls_u32* a) { tls_u32 one[BN_MAX]; for (int i = 0; i < M->n; i++) one[i] = !i; mod_mul(M, o, a, one); }
/* o = a^e, a and o in Montgomery form */
static void mod_pow(const MOD* M, tls_u32* o, const tls_u32* a, const tls_u32* e, int en)
{
    tls_u32 r[BN_MAX], one[BN_MAX]; int on = 0;
    for (int i = 0; i < M->n; i++) one[i] = !i;
    mod_in(M, r, one);
    for (int i = en * 32 - 1; i >= 0; i--)
    {
        if (on) mod_mul(M, r, r, r);
        if (e[i / 32] >> (i % 32) & 1) { mod_mul(M, r, r, a); on = 1; }
    }
    for (int i = 0; i < M->n; i++) o[i] = r[i];
}

/* ============================================================ keys and signatures */
enum { KEY_NONE, KEY_RSA, KEY_P256, KEY_P384 };
typedef struct { int type; const tls_u8 *n, *e; int nLen, eLen; } PUBKEY;       /* EC: n is the point 04 || x || y */

/* Raw RSA: em = sig^e mod n, em has nLen bytes */
static int rsa_open(const PUBKEY* k, const tls_u8* sig, int sigLen, tls_u8* em)
{
    MOD* M; tls_u32 s[BN_MAX], e[1]; int ok = 0;
    if (sigLen != k->nLen || k->nLen < 256 || k->nLen > 512 || k->eLen < 1 || k->eLen > 4) return 0;
    bn_from(e, 1, k->e, k->eLen);
    if (e[0] < 3 || !(e[0] & 1) || !(M = (MOD*)malloc(sizeof(MOD)))) return 0;
    if (mod_init(M, k->n, k->nLen))
    {
        bn_from(s, M->n, sig, sigLen);
        if (bn_cmp(s, M->m, M->n) < 0)
        {
            mod_in(M, s, s); mod_pow(M, s, s, e, 1); mod_out(M, s, s);
            for (int i = 0; i < k->nLen; i++) em[k->nLen - 1 - i] = (tls_u8)(s[i / 4] >> (i % 4 * 8));
            ok = 1;
        }
    }
    free(M);
    return ok;
}
static int rsa_pkcs1_ok(const PUBKEY* k, int bits, const tls_u8* hash, const tls_u8* sig, int sigLen)
{
    static const tls_u8 di[19] = {0x30, 0, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0, 0x05, 0x00, 0x04, 0};
    tls_u8 em[512], want[512]; int h = bits / 8, n = k->nLen;
    if (!rsa_open(k, sig, sigLen, em)) return 0;
    memset(want, 0xFF, (unsigned)n);
    want[0] = 0; want[1] = 1; want[n - h - 20] = 0;
    memcpy(want + n - h - 19, di, 19);
    want[n - h - 18] = (tls_u8)(17 + h); want[n - h - 5] = bits == 256 ? 1 : bits == 384 ? 2 : 3; want[n - h - 1] = (tls_u8)h;
    memcpy(want + n - h, hash, (unsigned)h);
    return ct_memeq(em, want, n);
}
static int rsa_pss_ok(const PUBKEY* k, int bits, const tls_u8* hash, const tls_u8* sig, int sigLen)
{
    tls_u8 em[512], buf[8 + 64 + 64], out[64]; int h = bits / 8, n = k->nLen, db, top = 0;
    if (!rsa_open(k, sig, sigLen, em)) return 0;
    while (top < 8 && !(k->n[0] >> (7 - top) & 1)) top++;       /* zero bits in front of the modulus */
    if (top) return 0;                                          /* keys of 2048, 3072, 4096 bits have none */
    db = n - h - 1;                                             /* emBits = 8 n - 1: the first bit is unused */
    if (em[n - 1] != 0xBC || em[0] & 0x80) return 0;
    for (int i = 0, c = 0; i < db; c++)
    {
        tls_u8 seed[68];
        memcpy(seed, em + db, (unsigned)h); wr_be32(seed + h, (tls_u32)c);
        sha_once(bits, seed, (tls_u32)h + 4, out);
        for (int j = 0; j < h && i < db; j++, i++) em[i] ^= out[j];
    }
    em[0] &= 0x7F;
    for (int i = 0; i < db - h - 1; i++) if (em[i]) return 0;
    if (em[db - h - 1] != 1) return 0;
    memset(buf, 0, 8);
    memcpy(buf + 8, hash, (unsigned)h); memcpy(buf + 8 + h, em + db - h, (unsigned)h);
    sha_once(bits, buf, (tls_u32)(8 + 2 * h), out);
    return ct_memeq(out, em + db, h);
}

/* ---- elliptic curves y^2 = x^3 - 3x + b, Jacobian coordinates in Montgomery form */
typedef struct { const char *p, *n, *b, *gx, *gy; int len; } CURVE;
static const CURVE g_curve[2] = {
    { "ffffffff00000001000000000000000000000000ffffffffffffffffffffffff", "ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551",
      "5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604b", "6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296",
      "4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5", 32 },
    { "fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffeffffffff0000000000000000ffffffff",
      "ffffffffffffffffffffffffffffffffffffffffffffffffc7634d81f4372ddf581a0db248b0a77aecec196accc52973",
      "b3312fa7e23ee7e4988e056be3f82d19181d9c6efe8141120314088f5013875ac656398d8a2ed19d2a85c8edd3ec2aef",
      "aa87ca22be8b05378eb1c71ef320ad746e1d3b628ba79b9859f741e082542a385502f25dbf55296c3a545e3872760ab7",
      "3617de4a96262c6f5d9e98bf9292dc29f8f41dbd289a147ce9da3113b5f0b8c00a60b1ce1d7e819d7a431d7c90ea0e5f", 48 }
};
#define EC_N 12
typedef struct { tls_u32 x[EC_N], y[EC_N], z[EC_N]; } POINT;

static void hex_in(const char* s, tls_u8* o, int len) { for (int i = 0; i < len * 2; i++) { int c = s[i], v = c <= '9' ? c - '0' : c - 'a' + 10; o[i / 2] = (tls_u8)(i & 1 ? o[i / 2] | v : v << 4); } }
static void ec_dbl(const MOD* P, POINT* r, const POINT* a)
{
    tls_u32 d[BN_MAX], g[BN_MAX], b[BN_MAX], al[BN_MAX], t[BN_MAX], u[BN_MAX];
    if (bn_zero(a->z, P->n)) { *r = *a; return; }
    mod_mul(P, d, a->z, a->z); mod_mul(P, g, a->y, a->y); mod_mul(P, b, a->x, g);
    mod_sub(P, t, a->x, d); mod_add(P, u, a->x, d); mod_mul(P, t, t, u); mod_add(P, al, t, t); mod_add(P, al, al, t);
    mod_add(P, u, a->y, a->z); mod_mul(P, u, u, u); mod_sub(P, u, u, g); mod_sub(P, r->z, u, d);
    mod_add(P, b, b, b); mod_add(P, b, b, b);                   /* 4 b */
    mod_mul(P, t, al, al); mod_sub(P, t, t, b); mod_sub(P, r->x, t, b);
    mod_mul(P, g, g, g); mod_add(P, g, g, g); mod_add(P, g, g, g); mod_add(P, g, g, g);
    mod_sub(P, t, b, r->x); mod_mul(P, t, al, t); mod_sub(P, r->y, t, g);
}
static void ec_add(const MOD* P, POINT* r, const POINT* a, const POINT* b)
{
    tls_u32 z1[BN_MAX], z2[BN_MAX], u1[BN_MAX], u2[BN_MAX], s1[BN_MAX], s2[BN_MAX], h[BN_MAX], rr[BN_MAX], hh[BN_MAX], v[BN_MAX], t[BN_MAX];
    if (bn_zero(a->z, P->n)) { *r = *b; return; }
    if (bn_zero(b->z, P->n)) { *r = *a; return; }
    mod_mul(P, z1, a->z, a->z); mod_mul(P, z2, b->z, b->z);
    mod_mul(P, u1, a->x, z2); mod_mul(P, u2, b->x, z1);
    mod_mul(P, s1, a->y, z2); mod_mul(P, s1, s1, b->z);
    mod_mul(P, s2, b->y, z1); mod_mul(P, s2, s2, a->z);
    mod_sub(P, h, u2, u1); mod_sub(P, rr, s2, s1);
    if (bn_zero(h, P->n))
    {
        if (bn_zero(rr, P->n)) { ec_dbl(P, r, a); return; }
        memset(r, 0, sizeof(*r));
        return;
    }
    mod_mul(P, t, a->z, b->z); mod_mul(P, r->z, t, h);
    mod_mul(P, hh, h, h); mod_mul(P, v, u1, hh); mod_mul(P, hh, hh, h);
    mod_mul(P, t, rr, rr); mod_sub(P, t, t, hh); mod_sub(P, t, t, v); mod_sub(P, t, t, v);
    mod_mul(P, s1, s1, hh); mod_sub(P, v, v, t);
    for (int i = 0; i < P->n; i++) r->x[i] = t[i];
    mod_mul(P, v, v, rr); mod_sub(P, r->y, v, s1);
}

typedef struct { const tls_u8* p; const tls_u8* e; } DER;
/* Next element: its tag, its content in *v, d moves behind it. 0 on malformed data. */
static int der_next(DER* d, DER* v)
{
    int tag, k; tls_u32 len;
    v->p = v->e = d->p;                         /* nothing, if this fails */
    if (d->e - d->p < 2) return 0;
    tag = *d->p++; len = *d->p++;
    if ((tag & 31) == 31) return 0;
    if (len & 0x80)
    {
        k = (int)(len & 0x7F); len = 0;
        if (k < 1 || k > 3 || d->e - d->p < k || !*d->p) return 0;
        while (k--) len = len << 8 | *d->p++;
        if (len < 0x80) return 0;
    }
    if ((tls_u32)(d->e - d->p) < len) return 0;
    v->p = d->p; v->e = d->p + len; d->p += len;
    return tag;
}
static int der_len(const DER* d) { return (int)(d->e - d->p); }
static int der_is(const DER* d, const void* b, int n) { return der_len(d) == n && !memcmp(d->p, b, (unsigned)n); }
static int der_same(const DER* a, const DER* b) { return der_is(a, b->p, der_len(b)); }

static int ecdsa_ok(const PUBKEY* k, const tls_u8* hash, int hLen, const tls_u8* sig, int sigLen)
{
    const CURVE* C = &g_curve[k->type == KEY_P384]; int L = C->len, W = L / 4, ok = 0; tls_u8 b[48];
    DER d = {sig, sig + sigLen}, q, r, s; MOD *P, *N;
    tls_u32 R[BN_MAX], S[BN_MAX], z[BN_MAX], t[BN_MAX], e[BN_MAX], u1[BN_MAX], u2[BN_MAX]; POINT G, Q, GQ, A;
    if (k->nLen != 1 + 2 * L || k->n[0] != 4) return 0;
    if (der_next(&d, &q) != 0x30 || der_len(&d) || der_next(&q, &r) != 2 || der_next(&q, &s) != 2 || der_len(&q)) return 0;
    if (!der_len(&r) || !der_len(&s) || (*r.p | *s.p) & 0x80) return 0;
    while (der_len(&r) && !*r.p) r.p++;
    while (der_len(&s) && !*s.p) s.p++;
    if (!der_len(&r) || !der_len(&s) || der_len(&r) > L || der_len(&s) > L) return 0;
    P = (MOD*)malloc(2 * sizeof(MOD));
    if (!P) return 0;
    N = P + 1;
    hex_in(C->p, b, L); mod_init(P, b, L);
    hex_in(C->n, b, L); mod_init(N, b, L);
    bn_from(R, W, r.p, der_len(&r)); bn_from(S, W, s.p, der_len(&s));
    memset(&G, 0, sizeof(G)); memset(&Q, 0, sizeof(Q)); memset(&A, 0, sizeof(A));
    bn_from(Q.x, W, k->n + 1, L); bn_from(Q.y, W, k->n + 1 + L, L);
    if (bn_cmp(R, N->m, W) < 0 && bn_cmp(S, N->m, W) < 0 && bn_cmp(Q.x, P->m, W) < 0 && bn_cmp(Q.y, P->m, W) < 0)
    {
        /* The key has to be a point of the curve */
        mod_in(P, Q.x, Q.x); mod_in(P, Q.y, Q.y);
        hex_in(C->b, b, L); bn_from(t, W, b, L); mod_in(P, t, t);
        mod_mul(P, u1, Q.x, Q.x); mod_mul(P, u1, u1, Q.x); mod_add(P, u1, u1, t);
        mod_sub(P, u1, u1, Q.x); mod_sub(P, u1, u1, Q.x); mod_sub(P, u1, u1, Q.x);
        mod_mul(P, u2, Q.y, Q.y);
        if (!bn_cmp(u1, u2, W))
        {
            for (int i = 0; i < W; i++) t[i] = !i;
            mod_in(P, G.z, t); mod_in(P, Q.z, t);
            hex_in(C->gx, b, L); bn_from(t, W, b, L); mod_in(P, G.x, t);
            hex_in(C->gy, b, L); bn_from(t, W, b, L); mod_in(P, G.y, t);
            /* u1 = z / s, u2 = r / s modulo the order */
            bn_from(z, W, hash, hLen < L ? hLen : L);
            if (bn_cmp(z, N->m, W) >= 0) bn_sub(z, z, N->m, W);
            for (int i = 0; i < W; i++) e[i] = N->m[i];
            e[0] -= 2;
            mod_in(N, S, S); mod_pow(N, S, S, e, W);
            mod_mul(N, u1, z, S); mod_mul(N, u2, R, S);
            ec_add(P, &GQ, &G, &Q);
            for (int i = L * 8 - 1; i >= 0; i--)
            {
                int bit = (int)(u1[i / 32] >> (i % 32) & 1) | (int)(u2[i / 32] >> (i % 32) & 1) << 1;
                ec_dbl(P, &A, &A);
                if (bit) ec_add(P, &A, &A, bit == 1 ? &G : bit == 2 ? &Q : &GQ);
            }
            if (!bn_zero(A.z, W))
            {
                for (int i = 0; i < W; i++) e[i] = P->m[i];
                bn_sub(e, e, (tls_u32[EC_N]){2}, W);
                mod_mul(P, t, A.z, A.z); mod_pow(P, t, t, e, W); mod_mul(P, t, t, A.x); mod_out(P, t, t);
                while (bn_cmp(t, N->m, W) >= 0) bn_sub(t, t, N->m, W);
                ok = !bn_cmp(t, R, W);
            }
        }
    }
    free(P);
    return ok;
}

/* Key exchange: out = k * point (0: the base point), as 04 || x || y. curve 0: P-256, 1: P-384 */
static int ec_mult(int curve, const tls_u8* k, const tls_u8* point, tls_u8* out)
{
    const CURVE* C = &g_curve[curve]; int L = C->len, W = L / 4, ok = 0; tls_u8 b[48]; POINT B, A;
    tls_u32 e[BN_MAX], t[BN_MAX], u[BN_MAX], v[BN_MAX]; MOD *P = (MOD*)malloc(sizeof(MOD)), *N = (MOD*)malloc(sizeof(MOD));
    if (P && N)
    {
        hex_in(C->p, b, L); mod_init(P, b, L); hex_in(C->n, b, L); mod_init(N, b, L);
        memset(&A, 0, sizeof(A)); memset(&B, 0, sizeof(B));
        if (point) { bn_from(B.x, W, point + 1, L); bn_from(B.y, W, point + 1 + L, L); }
        else { hex_in(C->gx, b, L); bn_from(B.x, W, b, L); hex_in(C->gy, b, L); bn_from(B.y, W, b, L); }
        bn_from(e, W, k, L);
        ok = !bn_zero(e, W) && bn_cmp(e, N->m, W) < 0 && (!point || point[0] == 4) && bn_cmp(B.x, P->m, W) < 0 && bn_cmp(B.y, P->m, W) < 0;
        mod_in(P, B.x, B.x); mod_in(P, B.y, B.y);
        hex_in(C->b, b, L); bn_from(t, W, b, L); mod_in(P, t, t);
        mod_mul(P, u, B.x, B.x); mod_mul(P, u, u, B.x); mod_add(P, u, u, t);
        for (int i = 0; i < 3; i++) mod_sub(P, u, u, B.x);
        mod_mul(P, v, B.y, B.y);
        ok = ok && !bn_cmp(u, v, W);            /* a point of the curve */
        for (int i = 0; i < W; i++) t[i] = !i;
        mod_in(P, B.z, t);
        for (int i = ok ? L * 8 - 1 : -1; i >= 0; i--)
        {
            POINT S;
            ec_dbl(P, &A, &A);
            ec_add(P, &S, &A, &B);              /* always, so that the time does not depend on the bit */
            if (e[i / 32] >> (i % 32) & 1) A = S;
        }
        ok = ok && !bn_zero(A.z, W);
        if (ok)
        {
            for (int i = 0; i < W; i++) t[i] = P->m[i];
            t[0] -= 2;                          /* no borrow: the last word of both primes is ffffffff */
            mod_pow(P, u, A.z, t, W);
            mod_mul(P, t, u, u); mod_mul(P, v, t, u);
            mod_mul(P, t, t, A.x); mod_mul(P, v, v, A.y); mod_out(P, t, t); mod_out(P, v, v);
            out[0] = 4;
            for (int i = 0; i < L; i++) { out[L - i] = (tls_u8)(t[i / 4] >> (i % 4 * 8)); out[2 * L - i] = (tls_u8)(v[i / 4] >> (i % 4 * 8)); }
        }
    }
    if (P) free(P);
    if (N) free(N);
    return ok;
}

/* TLS signature numbers. 0x0401 0501 0601: PKCS#1, 0804 0805 0806: PSS, 0403 0503 0603: ECDSA */
static int sig_ok(const PUBKEY* k, int scheme, const tls_u8* msg, tls_u32 len, const tls_u8* sig, int sigLen)
{
    tls_u8 h[64]; int hi = scheme >> 8, lo = scheme & 0xFF, bits;
    if (hi == 8) bits = lo == 4 ? 256 : lo == 5 ? 384 : lo == 6 ? 512 : 0;
    else bits = hi == 4 ? 256 : hi == 5 ? 384 : hi == 6 ? 512 : 0;
    if (!bits) return 0;
    sha_once(bits, msg, len, h);
    if (hi == 8) return k->type == KEY_RSA && rsa_pss_ok(k, bits, h, sig, sigLen);
    if (lo == 1) return k->type == KEY_RSA && rsa_pkcs1_ok(k, bits, h, sig, sigLen);
    if (lo == 3) return (k->type == KEY_P256 || k->type == KEY_P384) && ecdsa_ok(k, h, bits / 8, sig, sigLen);
    return 0;
}

/* ============================================================ X.509 */
typedef struct {
    DER all, tbs, issuer, subject, sig, san, nc;
    PUBKEY key;
    tls_u64 from, to;
    int sigScheme, ca, pathLen, ku, eku, unknown;       /* ku, eku: -1 absent; eku 1: may be used for servers */
} CERT;

static tls_u64 der_time(const DER* d, int tag)
{
    int v[6], n = der_len(d), k = tag == 0x17 ? 2 : 4; const tls_u8* p = d->p;
    if ((tag != 0x17 && tag != 0x18) || n != k + 11 || p[n - 1] != 'Z') return 0;
    for (int i = 0; i < n - 1; i++) if (p[i] < '0' || p[i] > '9') return 0;
    v[0] = 0;
    for (int i = 0; i < k; i++) v[0] = v[0] * 10 + p[i] - '0';
    if (k == 2) v[0] += v[0] < 50 ? 2000 : 1900;
    for (int i = 0; i < 5; i++) v[i + 1] = (p[k + 2 * i] - '0') * 10 + p[k + 2 * i + 1] - '0';
    if (v[1] < 1 || v[1] > 12 || v[2] < 1 || v[2] > 31 || v[0] < 1970) return v[0] < 1970 ? 1 : 0;
    long long y = v[0] - (v[1] <= 2), era = y / 400, yoe = y - era * 400, doy = (153 * (v[1] + (v[1] > 2 ? -3 : 9)) + 2) / 5 + v[2] - 1;
    return (tls_u64)((era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468) * 86400 + v[3] * 3600 + v[4] * 60 + v[5]) + 1;
}
static int key_from(DER d, PUBKEY* k)       /* content of SubjectPublicKeyInfo */
{
    static const tls_u8 rsa[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 1, 1, 1}, ec[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 2, 1};
    static const tls_u8 p256[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 3, 1, 7}, p384[] = {0x2b, 0x81, 4, 0, 0x22};
    DER alg, oid, cur, bits, seq, n, e;
    memset(k, 0, sizeof(*k));
    if (der_next(&d, &alg) != 0x30 || der_next(&alg, &oid) != 6 || der_next(&d, &bits) != 3 || der_len(&bits) < 2 || *bits.p++ != 0) return 0;
    if (der_is(&oid, rsa, sizeof(rsa)))
    {
        if (der_next(&bits, &seq) != 0x30 || der_next(&seq, &n) != 2 || der_next(&seq, &e) != 2 || !der_len(&n) || !der_len(&e) || (*n.p | *e.p) & 0x80) return 0;
        while (der_len(&n) > 1 && !*n.p) n.p++;
        while (der_len(&e) > 1 && !*e.p) e.p++;
        k->type = KEY_RSA; k->n = n.p; k->nLen = der_len(&n); k->e = e.p; k->eLen = der_len(&e);
        return 1;
    }
    if (!der_is(&oid, ec, sizeof(ec)) || der_next(&alg, &cur) != 6) return 1;      /* a kind that is not known: type 0 */
    k->type = der_is(&cur, p256, sizeof(p256)) ? KEY_P256 : der_is(&cur, p384, sizeof(p384)) ? KEY_P384 : KEY_NONE;
    k->n = bits.p; k->nLen = der_len(&bits);
    return 1;
}
static int scheme_from(DER alg)
{
    static const tls_u8 rsa[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 1, 1}, ec[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 4, 3};
    DER o;
    if (der_next(&alg, &o) != 6) return 0;
    if (der_len(&o) == 9 && !memcmp(o.p, rsa, 8)) return o.p[8] == 11 ? 0x0401 : o.p[8] == 12 ? 0x0501 : o.p[8] == 13 ? 0x0601 : 0;
    if (der_len(&o) == 8 && !memcmp(o.p, ec, 7)) return o.p[7] == 2 ? 0x0403 : o.p[7] == 3 ? 0x0503 : o.p[7] == 4 ? 0x0603 : 0;
    return 0;                                   /* MD5 and SHA-1 are not accepted */
}
static int cert_read(CERT* c, const tls_u8* p, int len)
{
    DER d = {p, p + len}, cert, t, v, a1, a2, x, exts; int tag;
    memset(c, 0, sizeof(*c));
    c->all = d; c->pathLen = c->ku = c->eku = -1;
    if (der_next(&d, &cert) != 0x30 || der_len(&d)) return 0;
    c->tbs.p = cert.p;
    if (der_next(&cert, &t) != 0x30) return 0;
    c->tbs.e = t.e;
    if (der_next(&cert, &a2) != 0x30 || der_next(&cert, &c->sig) != 3 || der_len(&cert) || der_len(&c->sig) < 2 || *c->sig.p++ != 0) return 0;
    if (t.p < t.e && *t.p == 0xA0 && !der_next(&t, &v)) return 0;                               /* version */
    if (der_next(&t, &v) != 2 || der_next(&t, &a1) != 0x30 || !der_same(&a1, &a2)) return 0;
    c->sigScheme = scheme_from(a1);
    if (der_next(&t, &c->issuer) != 0x30 || der_next(&t, &v) != 0x30) return 0;
    tag = der_next(&v, &x); c->from = der_time(&x, tag);
    if (!tag) return 0;
    tag = der_next(&v, &x);
    if (!tag) return 0;
    c->to = der_time(&x, tag);
    if (!c->from || !c->to || der_next(&t, &c->subject) != 0x30 || der_next(&t, &v) != 0x30 || !key_from(v, &c->key)) return 0;
    while (t.p < t.e)
    {
        tag = der_next(&t, &v);
        if (!tag) return 0;
        if (tag != 0xA3) continue;
        if (der_next(&v, &exts) != 0x30) return 0;
        while (exts.p < exts.e)
        {
            DER e, id, val, s, q; int crit = 0, n;
            if (der_next(&exts, &e) != 0x30 || der_next(&e, &id) != 6) return 0;
            tag = der_next(&e, &val);
            if (tag == 1) { crit = der_len(&val) == 1 && *val.p; tag = der_next(&e, &val); }
            if (tag != 4) return 0;
            n = der_len(&id) == 3 && id.p[0] == 0x55 && id.p[1] == 0x1d ? id.p[2] : 0;
            if (n == 19)
            {
                if (der_next(&val, &s) != 0x30) return 0;
                if (s.p < s.e && *s.p == 1) { der_next(&s, &q); c->ca = der_len(&q) == 1 && *q.p; }
                if (s.p < s.e && der_next(&s, &q) == 2) c->pathLen = der_len(&q) == 1 && *q.p < 0x80 ? *q.p : 127;
            }
            else if (n == 15) { if (der_next(&val, &s) != 3 || der_len(&s) < 1) return 0; c->ku = der_len(&s) > 1 ? s.p[1] : 0; }
            else if (n == 37)
            {
                static const tls_u8 srv[] = {0x2b, 6, 1, 5, 5, 7, 3, 1}, any[] = {0x55, 0x1d, 0x25, 0};
                if (der_next(&val, &s) != 0x30) return 0;
                c->eku = 0;
                while (s.p < s.e) { if (der_next(&s, &q) != 6) return 0; if (der_is(&q, srv, 8) || der_is(&q, any, 4)) c->eku = 1; }
            }
            else if (n == 17) { if (der_next(&val, &c->san) != 0x30) return 0; }
            else if (n == 30) { if (der_next(&val, &c->nc) != 0x30) return 0; }
            else if (crit && n != 32 && n != 36 && n != 54) c->unknown = 1;         /* policies are not evaluated */
        }
    }
    return 1;
}

/* ---- names */
static int low_c(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int same_ci(const tls_u8* a, const char* b, int n) { while (n && low_c(*a) == low_c((tls_u8)*b)) { a++; b++; n--; } return !n; }
static int parse_ip4(const char* s, tls_u8 ip[4])
{
    for (int i = 0; i < 4; i++)
    {
        int v = 0, d = 0;
        while (*s >= '0' && *s <= '9' && d < 4) { v = v * 10 + *s++ - '0'; d++; }
        if (!d || v > 255 || *s != (i < 3 ? '.' : 0)) return 0;
        ip[i] = (tls_u8)v; s++;
    }
    return 1;
}
static int name_ok(const DER* pat, const char* host)       /* "*" stands for exactly one label at the front */
{
    int n = der_len(pat), h = (int)strlen(host);
    if (n > 2 && pat->p[0] == '*' && pat->p[1] == '.')
    {
        const char* dot = strchr(host, '.');
        int two = 0;
        for (int i = 2; i < n; i++) if (pat->p[i] == '.') two = 1;
        return dot && dot != host && two && n - 1 == (int)strlen(dot) && same_ci(pat->p + 1, dot, n - 1);
    }
    return n == h && same_ci(pat->p, host, n);
}
static int cert_for_host(const CERT* c, const char* host)
{
    DER s = c->san, v; tls_u8 ip[4]; int tag, isIp = parse_ip4(host, ip);
    while (s.p && s.p < s.e && (tag = der_next(&s, &v)))
        if (isIp ? tag == 0x87 && der_is(&v, ip, 4) : tag == 0x82 && name_ok(&v, host)) return 1;
    return 0;
}
/* Limits that a certificate authority puts on the names below it */
static int names_allowed(const CERT* ca, const char* host)
{
    DER nc = ca->nc, list, tree, name; int tag, permitted = 0, hit = 0, h = (int)strlen(host); tls_u8 ip[4];
    if (!nc.p) return 1;
    if (parse_ip4(host, ip)) return 0;
    while (nc.p < nc.e)
    {
        if (!(tag = der_next(&nc, &list))) return 0;
        while (list.p < list.e)
        {
            if (der_next(&list, &tree) != 0x30) return 0;
            if (der_next(&tree, &name) != 0x82) continue;       /* only host names matter here */
            int n = der_len(&name);
            if (n && *name.p == '.') { name.p++; n--; }
            int in = !n || (h >= n && same_ci(name.p, host + h - n, n) && (h == n || host[h - n - 1] == '.'));
            if (tag == 0xA1 && in) return 0;
            if (tag == 0xA0) { permitted = 1; hit |= in; }
        }
    }
    return !permitted || hit;
}

/* ============================================================ chain */
#define CHAIN_MAX 10
typedef struct { CERT c[CHAIN_MAX]; int n, checks, sawExpired; const char* host; tls_u64 now; const char* rootName; int rootNameLen; } CHAIN;
#define CLOCK_SLACK 86400               /* the clock of the system may run in local time */

static int in_time(const CHAIN* C, tls_u64 from, tls_u64 to) { return !C->now || (C->now + CLOCK_SLACK >= from && C->now <= to + CLOCK_SLACK); }

static int chain_up(CHAIN* C, int cur, unsigned used, int below)
{
    CERT* c = &C->c[cur];
    if (!c->sigScheme) return 0;
    for (int i = 0; i < TLS_ROOT_COUNT; i++)
    {
        const TLS_ROOT* r = &g_tlsRoot[i]; PUBKEY k; DER sub = {r->der, r->der + r->subjectLen}, spki = {r->der + r->subjectLen, r->der + r->subjectLen + r->spkiLen};
        if (!der_same(&sub, &c->issuer) || !in_time(C, 0, r->notAfter) || !key_from(spki, &k)) continue;
        if (++C->checks > 24) return 0;
        if (sig_ok(&k, c->sigScheme, c->tbs.p, (tls_u32)der_len(&c->tbs), c->sig.p, der_len(&c->sig))) { C->rootName = r->name; return 1; }
    }
    for (int i = 1; i < C->n; i++)
    {
        CERT* a = &C->c[i];
        if (used >> i & 1 || !der_same(&a->subject, &c->issuer) || !a->ca || a->unknown || (a->ku >= 0 && !(a->ku & 4)) || a->eku == 0) continue;
        if (a->pathLen >= 0 && a->pathLen < below) continue;
        if (!in_time(C, a->from, a->to)) { C->sawExpired = 1; continue; }
        if (!names_allowed(a, C->host) || ++C->checks > 24) continue;
        if (!sig_ok(&a->key, c->sigScheme, c->tbs.p, (tls_u32)der_len(&c->tbs), c->sig.p, der_len(&c->sig))) continue;
        if (chain_up(C, i, used | 1u << i, below + (der_same(&a->subject, &a->issuer) ? 0 : 1))) return 1;
    }
    return 0;
}

static void date_text(tls_u64 t, char* out, int cap)
{
    long long z = (long long)(t / 86400) + 719468, era = z / 146097, doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    snprintf(out, (size_t)cap, "%d-%02d-%02d", (int)(yoe + era * 400 + (m <= 2)), (int)m, (int)d);
}

/*
 * list: certificate_list of the Certificate message (tls13: entries carry extensions).
 * Returns 0 if everything is right, else why gets a sentence. The key of the server is
 * returned in both cases if it could be read (type 0: it could not). It points into list.
 */
static int certs_check(const tls_u8* list, tls_u32 len, int tls13, const char* host, tls_u64 now, PUBKEY* key, char* info, int infoCap, char* why, int whyCap)
{
    CHAIN* C = (CHAIN*)calloc(1, sizeof(CHAIN)); tls_u32 off = 0; int bad = 1, i = 0; char d1[16]; char name[256];
    memset(key, 0, sizeof(*key));
    info[0] = 0;
    if (!C) { snprintf(why, (size_t)whyCap, "out of memory"); return 1; }
    while (off + 3 <= len && C->n < CHAIN_MAX)
    {
        tls_u32 n = (tls_u32)list[off] << 16 | (tls_u32)list[off + 1] << 8 | list[off + 2];
        off += 3;
        if (n > len - off) break;
        if (cert_read(&C->c[C->n], list + off, (int)n)) C->n++;
        else if (!C->n) break;                  /* the first one is the server itself */
        off += n;
        if (tls13) { if (off + 2 > len) break; off += 2u + rd_be16(list + off); }
    }
    while (host[i] && i < 255) { name[i] = (char)low_c((tls_u8)host[i]); i++; }
    if (i && name[i - 1] == '.') i--;
    name[i] = 0;
    C->host = name; C->now = now;
    if (!C->n) snprintf(why, (size_t)whyCap, "the certificate cannot be read");
    else
    {
        CERT* c = &C->c[0];
        *key = c->key;
        date_text(c->to, d1, sizeof(d1));
        if (!cert_for_host(c, name)) snprintf(why, (size_t)whyCap, "it was not issued for %s", name);
        else if (now && now > c->to + CLOCK_SLACK) snprintf(why, (size_t)whyCap, "it expired on %s", d1);
        else if (now && now + CLOCK_SLACK < c->from) { date_text(c->from, d1, sizeof(d1)); snprintf(why, (size_t)whyCap, "it is not valid before %s", d1); }
        else if (c->unknown || c->eku == 0 || (c->ku >= 0 && !(c->ku & 0x80) && c->key.type != KEY_RSA)) snprintf(why, (size_t)whyCap, "it is not meant for a web server");
        else if (!c->key.type) snprintf(why, (size_t)whyCap, "it uses a kind of key that is not supported");
        else if (!c->sigScheme) snprintf(why, (size_t)whyCap, "it is signed in an outdated way");
        else if (!chain_up(C, 0, 1, 0)) snprintf(why, (size_t)whyCap, C->sawExpired ? "a certificate of its issuer has expired" : "its issuer is not trusted or the chain is incomplete");
        else { bad = 0; snprintf(info, (size_t)infoCap, "Verified by %s, valid until %s", C->rootName, d1); }
    }
    free(C);
    return bad;
}
