#ifndef __WINAPPS_WEB_HTML5_H__
#define __WINAPPS_WEB_HTML5_H__

/*
 * web_html5.h - HTML5 Canvas 2D Rasterizer & Inline SVG Vector Renderer
 *
 * Pure freestanding WinApps module (no CRT/OS dependencies beyond qjs_compat).
 * Outputs top-down 32bpp BGRA buffers (0xAARRGGBB in memory little-endian: B,G,R,A)
 * compatible with GDI StretchDIBits(..., BI_RGB).
 */

#define WEB_CANVAS_MAX_PTS   2048
#define WEB_CANVAS_MAX_STACK 16
#define WEB_CANVAS_MAX_STOPS 8

typedef struct {
    float offset;
    unsigned int argb; /* 0xAARRGGBB */
} WEB_GRAD_STOP;

typedef struct {
    int   active;
    float x0, y0, x1, y1;
    WEB_GRAD_STOP stops[WEB_CANVAS_MAX_STOPS];
    int   stopCount;
} WEB_GRADIENT;

typedef struct {
    unsigned int fillArgb;
    unsigned int strokeArgb;
    float lineWidth;
    float globalAlpha;
    float fontPx;
    int   textAlign;    /* 0=left, 1=center, 2=right */
    int   textBaseline; /* 0=alphabetic/bottom, 1=top, 2=middle */
    float m[6];         /* affine 2D matrix: [a,b,c,d,e,f] -> x' = a*x + c*y + e, y' = b*x + d*y + f */
    WEB_GRADIENT fillGrad;
} WEB_CTX_STATE;

typedef struct {
    float x, y;
    unsigned char move; /* 1 = moveTo, 0 = lineTo */
} WEB_PATH_PT;

typedef struct WEB_CANVAS {
    int w;
    int h;
    unsigned int* pixels; /* w * h, 0xAARRGGBB */
    WEB_CTX_STATE state;
    WEB_CTX_STATE stack[WEB_CANVAS_MAX_STACK];
    int stackTop;
    WEB_PATH_PT pts[WEB_CANVAS_MAX_PTS];
    int ptCount;
    float subStartX, subStartY;
    float curX, curY;
    int hasCur;
    unsigned char* mask;    /* clip shape of web_layout_canvas.h; such a canvas has premultiplied pixels */
    int prem;
} WEB_CANVAS;

/* Shared CSS color parser: supports #rgb, #rrggbb, #rrggbbaa, rgb(), rgba(), hsl(), hsla(), named colors.
 * Returns 1 on success and sets *outArgb (0xAARRGGBB). */
int web_parse_color_argb(const char* val, unsigned int* outArgb);

/* Canvas 2D API */
WEB_CANVAS* web_canvas_create(int w, int h);
void        web_canvas_destroy(WEB_CANVAS* cv);
int         web_canvas_resize(WEB_CANVAS* cv, int w, int h);
void        web_canvas_clear(WEB_CANVAS* cv, unsigned int argb);

void web_ctx_save(WEB_CANVAS* cv);
void web_ctx_restore(WEB_CANVAS* cv);
void web_ctx_translate(WEB_CANVAS* cv, float tx, float ty);
void web_ctx_scale(WEB_CANVAS* cv, float sx, float sy);
void web_ctx_rotate(WEB_CANVAS* cv, float rad);
void web_ctx_set_transform(WEB_CANVAS* cv, float a, float b, float c, float d, float e, float f);

void web_ctx_clear_rect(WEB_CANVAS* cv, float x, float y, float w, float h);
void web_ctx_fill_rect(WEB_CANVAS* cv, float x, float y, float w, float h);
void web_ctx_stroke_rect(WEB_CANVAS* cv, float x, float y, float w, float h);

void web_ctx_begin_path(WEB_CANVAS* cv);
void web_ctx_close_path(WEB_CANVAS* cv);
void web_ctx_move_to(WEB_CANVAS* cv, float x, float y);
void web_ctx_line_to(WEB_CANVAS* cv, float x, float y);
void web_ctx_rect(WEB_CANVAS* cv, float x, float y, float w, float h);
void web_ctx_arc(WEB_CANVAS* cv, float cx, float cy, float r, float startAngle, float endAngle, int ccw);
void web_ctx_quad_to(WEB_CANVAS* cv, float cpx, float cpy, float x, float y);
void web_ctx_bezier_to(WEB_CANVAS* cv, float cp1x, float cp1y, float cp2x, float cp2y, float x, float y);
void web_ctx_fill(WEB_CANVAS* cv);
void web_ctx_stroke(WEB_CANVAS* cv);

void web_ctx_fill_text(WEB_CANVAS* cv, const char* text, float x, float y, int isStroke);
float web_ctx_measure_text(const WEB_CANVAS* cv, const char* text);

/* Inline SVG Renderer: parses <svg>...</svg> markup into a 32bpp BGRA buffer (malloc'd).
 * Caller frees *outBgra with free(). Returns 1 on success. */
int web_svg_render_to_bgra(const char* svgXml, int xmlLen, unsigned int bgColBgr,
                           int* outW, int* outH, unsigned char** outBgra);

#endif /* __WINAPPS_WEB_HTML5_H__ */
