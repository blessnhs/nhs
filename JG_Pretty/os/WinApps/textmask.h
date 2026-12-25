/*
 * textmask.h - text as a picture, for letters larger than the 16 lines of the system font. Include after jgapp.h.
 */
#ifndef TEXTMASK_H
#define TEXTMASK_H

#define MASK_W 1600
typedef struct { DWORD size; int w, h; WORD planes, bits; DWORD compression, sizeImage; int xp, yp; DWORD used, important; } BMPINFO;
DLLIMP HBITMAP CreateDIBSection(HDC dc, const BMPINFO* info, UINT usage, void** bits, HANDLE section, DWORD offset);
DLLIMP int     StretchDIBits(HDC dc, int xd, int yd, int wd, int hd, int xs, int ys, int ws, int hs, const void* bits, const BMPINFO* info, UINT usage, DWORD rop);

/* 16 rows of MASK_W pixels, not 0 where the text is. *w: its width */
static inline const DWORD* text_mask(const char* s, int n, int* w)
{
    static HDC dc; static HBITMAP bmp; static DWORD* bits;
    *w = 0;
    if (!dc)
    {
        BMPINFO f = {sizeof(BMPINFO), MASK_W, -16, 1, 32, 0, 0, 0, 0, 0, 0};
        dc = CreateCompatibleDC(0);
        bmp = dc ? CreateDIBSection(dc, &f, 0, (void**)&bits, 0, 0) : 0;
        if (bmp) { SelectObject(dc, bmp); SetBkMode(dc, TRANSPARENT); SetTextColor(dc, COL_WHITE); }
    }
    if (!bmp || !bits) return 0;
    memset(bits, 0, MASK_W * 16 * 4);
    while (n > 0 && text_width(s, n) > MASK_W) do --n; while (n > 0 && ((BYTE)s[n] & 0xC0) == 0x80);
    if (n > 0) TextOutA(dc, 0, 0, s, n);
    *w = text_width(s, n);
    return bits;
}

static inline void cv_text_big(int x, int y, int scale, DWORD col, const char* s)
{
    int w;
    const DWORD* m = text_mask(s, (int)strlen(s), &w);
    for (int r = 0; m && r < 16; ++r, m += MASK_W)
        for (int i = 0; i < w; )
        {
            int k = i;
            while (k < w && (m[k] & 0xFFFFFF)) ++k;
            if (k > i) cv_fill(x + i * scale, y + r * scale, (k - i) * scale, scale, col);
            i = k > i ? k : i + 1;
        }
}
#endif
