/* z_deflate.h - packing for ZIP, gzip and PNG. Needs calloc, free, size_t and uint8_t. `out` has room for n * 9 / 8 + 16 bytes. */
#ifndef Z_DEFLATE_H
#define Z_DEFLATE_H

/* Deflate with fixed codes and a table of the last place of each 3 bytes */
typedef struct { uint8_t* p; size_t n; unsigned long long bits; int have; } ZOUT;
static void z_bits(ZOUT* z, unsigned v, int n) { z->bits |= (unsigned long long)v << z->have; z->have += n; while (z->have >= 8) { z->p[z->n++] = (uint8_t)z->bits; z->bits >>= 8; z->have -= 8; } }
static unsigned z_rev(unsigned v, int n) { unsigned r = 0; while (n--) { r = r << 1 | (v & 1); v >>= 1; } return r; }
static void z_sym(ZOUT* z, int s)
{
    if (s < 144) z_bits(z, z_rev(0x30 + (unsigned)s, 8), 8); else if (s < 256) z_bits(z, z_rev(0x190 + (unsigned)s - 144, 9), 9);
    else if (s < 280) z_bits(z, z_rev((unsigned)s - 256, 7), 7); else z_bits(z, z_rev(0xC0 + (unsigned)s - 280, 8), 8);
}
static size_t z_deflate(const uint8_t* s, size_t n, uint8_t* out)
{
    static const unsigned short lb[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
    static const uint8_t le[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
    static const unsigned short db[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
    static const uint8_t de[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
    ZOUT z = { out, 0, 0, 0 }; unsigned* last = (unsigned*)calloc(32768, sizeof(unsigned));
    z_bits(&z, 1, 1); z_bits(&z, 1, 2);
    for (size_t i = 0; i < n; )
    {
        size_t len = 0, dist = 0;
        if (last && i + 3 <= n)
        {
            unsigned h = ((unsigned)s[i] * 2654435761U ^ (unsigned)s[i + 1] * 40503U * 97 ^ (unsigned)s[i + 2] * 69069U) >> 5 & 32767, at = last[h];
            last[h] = (unsigned)i + 1;
            if (at && i + 1 - at <= 32768) { size_t a = at - 1; while (len < 258 && i + len < n && s[a + len] == s[i + len]) len++; dist = i - a; }
        }
        if (len < 4) { z_sym(&z, s[i++]); continue; }
        int k = 28, d = 29;
        while (lb[k] > len) k--;
        while (db[d] > dist) d--;
        z_sym(&z, 257 + k); z_bits(&z, (unsigned)(len - lb[k]), le[k]);
        z_bits(&z, z_rev((unsigned)d, 5), 5); z_bits(&z, (unsigned)(dist - db[d]), de[d]);
        i += len;
    }
    z_sym(&z, 256);
    if (z.have) z_bits(&z, 0, 8 - z.have);
    if (last) free(last);
    return z.n;
}
#endif
