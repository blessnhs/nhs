/*
 * torrent_mse.h - message stream encryption between BitTorrent clients: a Diffie-Hellman exchange with a 768-bit
 * prime, then RC4. It hides what the connection is from devices on the way; it is not made to keep secrets.
 */
#ifndef TORRENT_MSE_H
#define TORRENT_MSE_H

#define DH_WORDS 24
#define DH_BYTES 96

typedef struct { BYTE s[256], i, j; } RC4;

static void rc4(RC4* k, BYTE* d, DWORD n)
{
    BYTE i = k->i, j = k->j;
    for (; n; --n, ++d)
    {
        BYTE a = k->s[++i], b;
        j = (BYTE)(j + a);
        b = k->s[j];
        k->s[i] = b; k->s[j] = a;
        *d ^= k->s[(BYTE)(a + b)];
    }
    k->i = i; k->j = j;
}

/* The key is SHA1(name, secret, hash of the torrent); the first 1024 bytes are not used */
static void rc4_key(RC4* k, const char* name, const BYTE secret[DH_BYTES], const BYTE hash[20])
{
    BYTE key[20], skip[1024], j = 0;
    SHA1 h;
    sha1_init(&h); sha1_add(&h, name, 4); sha1_add(&h, secret, DH_BYTES); sha1_add(&h, hash, 20); sha1_end(&h, key);
    for (int i = 0; i < 256; ++i) k->s[i] = (BYTE)i;
    for (int i = 0; i < 256; ++i) { BYTE a = k->s[i]; j = (BYTE)(j + a + key[i % 20]); k->s[i] = k->s[j]; k->s[j] = a; }
    k->i = k->j = 0;
    memset(skip, 0, sizeof(skip));
    rc4(k, skip, sizeof(skip));
}

static const DWORD g_dhPrime[DH_WORDS] = {              /* the lowest word first */
    0x00090563U, 0x00000000U, 0xA63A3621U, 0xF44C42E9U, 0x625E7EC6U, 0xE485B576U, 0x6D51C245U, 0x4FE1356DU,
    0xF25F1437U, 0x302B0A6DU, 0xCD3A431BU, 0xEF9519B3U, 0x8E3404DDU, 0x514A0879U, 0x3B139B22U, 0x020BBEA6U,
    0x8A67CC74U, 0x29024E08U, 0x80DC1CD1U, 0xC4C6628BU, 0x2168C234U, 0xC90FDAA2U, 0xFFFFFFFFU, 0xFFFFFFFFU };

static int dh_less(const DWORD* a, const DWORD* b)
{
    for (int i = DH_WORDS - 1; i >= 0; --i) if (a[i] != b[i]) return a[i] < b[i];
    return 0;
}

static DWORD dh_sub(DWORD* a, const DWORD* b)
{
    QWORD c = 0;
    for (int i = 0; i < DH_WORDS; ++i) { c = (QWORD)a[i] - b[i] - (c >> 63); a[i] = (DWORD)c; }
    return (DWORD)(c >> 63);
}

static void dh_double(DWORD* a)
{
    DWORD top = 0;
    for (int i = 0; i < DH_WORDS; ++i) { DWORD v = a[i]; a[i] = v << 1 | top; top = v >> 31; }
    if (top || !dh_less(a, g_dhPrime)) dh_sub(a, g_dhPrime);
}

/* r = a * b / 2^768 mod prime (Montgomery) */
static void dh_mul(DWORD* r, const DWORD* a, const DWORD* b)
{
    static DWORD inv;                                   /* -1 / prime mod 2^32 */
    DWORD t[DH_WORDS + 2];
    if (!inv) { DWORD x = 1; for (int i = 0; i < 5; ++i) x *= 2 - g_dhPrime[0] * x; inv = 0U - x; }
    memset(t, 0, sizeof(t));
    for (int i = 0; i < DH_WORDS; ++i)
    {
        QWORD c = 0;
        for (int j = 0; j < DH_WORDS; ++j) { c += (QWORD)a[j] * b[i] + t[j]; t[j] = (DWORD)c; c >>= 32; }
        c += t[DH_WORDS]; t[DH_WORDS] = (DWORD)c; t[DH_WORDS + 1] = (DWORD)(c >> 32);
        DWORD m = t[0] * inv;
        c = ((QWORD)m * g_dhPrime[0] + t[0]) >> 32;
        for (int j = 1; j < DH_WORDS; ++j) { c += (QWORD)m * g_dhPrime[j] + t[j]; t[j - 1] = (DWORD)c; c >>= 32; }
        c += t[DH_WORDS]; t[DH_WORDS - 1] = (DWORD)c;
        t[DH_WORDS] = t[DH_WORDS + 1] + (DWORD)(c >> 32);
    }
    if (t[DH_WORDS] || !dh_less(t, g_dhPrime)) dh_sub(t, g_dhPrime);
    memcpy(r, t, DH_BYTES);
}

/* out = base ^ key mod prime; numbers start with the highest byte, base 0 stands for 2. 0: not a usable number. */
static int dh_power(const BYTE* base, const BYTE key[20], BYTE out[DH_BYTES])
{
    DWORD b[DH_WORDS], r[DH_WORDS], one[DH_WORDS];
    memset(b, 0, sizeof(b)); memset(one, 0, sizeof(one)); memset(r, 0, sizeof(r));
    one[0] = 1; r[0] = 1; b[0] = 2;
    for (int i = 0; base && i < DH_WORDS; ++i)
    {
        const BYTE* p = base + DH_BYTES - 4 - i * 4;
        b[i] = (DWORD)p[0] << 24 | (DWORD)p[1] << 16 | (DWORD)p[2] << 8 | p[3];
    }
    DWORD rest = 0;
    for (int i = 1; i < DH_WORDS; ++i) rest |= b[i];
    if ((!rest && b[0] < 2) || !dh_less(b, g_dhPrime)) return 0;
    for (int i = 0; i < 768; ++i) { dh_double(b); dh_double(r); }        /* times 2^768 */
    for (int i = 0; i < 160; ++i)
    {
        dh_mul(r, r, r);
        if (key[i / 8] & (0x80 >> (i & 7))) dh_mul(r, r, b);
    }
    dh_mul(r, r, one);
    for (int i = 0; i < DH_WORDS; ++i)
    {
        BYTE* p = out + DH_BYTES - 4 - i * 4;
        p[0] = (BYTE)(r[i] >> 24); p[1] = (BYTE)(r[i] >> 16); p[2] = (BYTE)(r[i] >> 8); p[3] = (BYTE)r[i];
    }
    return 1;
}
#endif
