/* web_font.h - outline fonts for the page engine: TrueType, OpenType (CFF), collections, WOFF and WOFF2,
 * variable weight, coloured layers (emoji). Nothing here depends on the window system. */
#ifndef WEB_FONT_H
#define WEB_FONT_H

typedef struct FONT FONT;

/* Reads the font and keeps its own copy. 0: not a font that can be used */
FONT* font_open(const unsigned char* data, unsigned len);
void  font_close(FONT* f);

int   font_glyph(const FONT* f, int cp);                    /* 0: the font has no such character */
/* Name of a sign in a font for icons ("home", "arrow_back"), or an emoji of several parts (UTF-8): its glyph, 0 if there is none. used: bytes read */
int   font_ligature(const FONT* f, const char* s, int n, int* used);
/* All sizes are parts of the font size. weight is used by variable fonts only */
float font_advance(FONT* f, int glyph, int weight);
float font_kern(const FONT* f, int left, int right);
void  font_metrics(const FONT* f, float* ascent, float* descent, float* gap, float* xheight);
int   font_weights(const FONT* f, int* lo, int* hi);        /* 1: variable; else both are the weight of the font */
int   font_italic(const FONT* f);

typedef struct { int w, h, x, y, color; unsigned char* px; } FONT_BITMAP;   /* x, y: from the pen on the base line, y down. px: malloc'd, one byte
                                                                               a pixel, or four (BGRA, premultiplied) when color is set */
/* bold: outline made wider by this part of the size. slant: 1 leans a font without italics. fg: colour for layers that use the text's */
int   font_draw(FONT* f, int glyph, float size, float subx, int weight, float bold, int slant, unsigned fg, FONT_BITMAP* out);

#endif
