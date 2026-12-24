/*
 * web_html5.c - HTML5 Canvas 2D Software Rasterizer & Inline SVG Renderer
 */

#include "web_html5.h"
#include "QuickJS/compat/stdlib.h"
#include "QuickJS/compat/string.h"
#include "QuickJS/compat/math.h"
#include "QuickJS/compat/ctype.h"

static int h5_hex(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int h5_ieq(const char* a, const char* b)
{
    if (!a || !b) return 0;
    while (*a && *b)
    {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return (*a == *b);
}

static int h5_istarts(const char* s, const char* pfx)
{
    if (!s || !pfx) return 0;
    while (*pfx)
    {
        if (tolower((unsigned char)*s) != tolower((unsigned char)*pfx)) return 0;
        s++; pfx++;
    }
    return 1;
}

static float h5_clampf(float v, float lo, float hi)
{
    return (v < lo) ? lo : (v > hi ? hi : v);
}

static unsigned int h5_argb(unsigned char a, unsigned char r, unsigned char g, unsigned char b)
{
    return ((unsigned int)a << 24) | ((unsigned int)r << 16) | ((unsigned int)g << 8) | (unsigned int)b;
}

static float hue_to_rgb(float p, float q, float t)
{
    if (t < 0.0f) t += 1.0f;
    if (t > 1.0f) t -= 1.0f;
    if (t < 1.0f / 6.0f) return p + (q - p) * 6.0f * t;
    if (t < 1.0f / 2.0f) return q;
    if (t < 2.0f / 3.0f) return p + (q - p) * (2.0f / 3.0f - t) * 6.0f;
    return p;
}

int web_parse_color_argb(const char* val, unsigned int* outArgb)
{
    if (!val || !outArgb) return 0;
    while (*val == ' ' || *val == '\t' || *val == '\r' || *val == '\n') val++;
    if (!*val) return 0;
    if (h5_istarts(val, "transparent")) { *outArgb = 0x00000000U; return 1; }
    if (h5_istarts(val, "none")) { *outArgb = 0x00000000U; return 1; }

    if (val[0] == '#')
    {
        int n = 0;
        while (h5_hex(val[1 + n]) >= 0 && n < 8) n++;
        if (n == 3 || n == 4)
        {
            unsigned int r = (unsigned int)h5_hex(val[1]) * 17U;
            unsigned int g = (unsigned int)h5_hex(val[2]) * 17U;
            unsigned int b = (unsigned int)h5_hex(val[3]) * 17U;
            unsigned int a = (n == 4) ? ((unsigned int)h5_hex(val[4]) * 17U) : 255U;
            *outArgb = h5_argb((unsigned char)a, (unsigned char)r, (unsigned char)g, (unsigned char)b);
            return 1;
        }
        if (n >= 6)
        {
            unsigned int r = (unsigned int)((h5_hex(val[1]) << 4) | h5_hex(val[2]));
            unsigned int g = (unsigned int)((h5_hex(val[3]) << 4) | h5_hex(val[4]));
            unsigned int b = (unsigned int)((h5_hex(val[5]) << 4) | h5_hex(val[6]));
            unsigned int a = (n == 8) ? (unsigned int)((h5_hex(val[7]) << 4) | h5_hex(val[8])) : 255U;
            *outArgb = h5_argb((unsigned char)a, (unsigned char)r, (unsigned char)g, (unsigned char)b);
            return 1;
        }
        return 0;
    }

    if (h5_istarts(val, "rgb(") || h5_istarts(val, "rgba("))
    {
        const char* p = strchr(val, '(');
        if (!p) return 0;
        p++;
        double r = strtod(p, (char**)&p); while (*p == ' ' || *p == ',') p++;
        double g = strtod(p, (char**)&p); while (*p == ' ' || *p == ',') p++;
        double b = strtod(p, (char**)&p); while (*p == ' ' || *p == ',' || *p == '/') p++;
        double a = 1.0;
        if (*p && *p != ')') a = strtod(p, (char**)&p);
        if (a > 1.0 && strchr(val, '%') == 0 && a <= 255.0) { /* keep 0..1 convention unless >1 */ }
        int ia = (int)(h5_clampf((float)a, 0.0f, 1.0f) * 255.0f + 0.5f);
        *outArgb = h5_argb((unsigned char)ia,
                           (unsigned char)h5_clampf((float)r, 0.0f, 255.0f),
                           (unsigned char)h5_clampf((float)g, 0.0f, 255.0f),
                           (unsigned char)h5_clampf((float)b, 0.0f, 255.0f));
        return 1;
    }

    if (h5_istarts(val, "hsl(") || h5_istarts(val, "hsla("))
    {
        const char* p = strchr(val, '(');
        if (!p) return 0;
        p++;
        double hDeg = strtod(p, (char**)&p); while (*p && (*p == ' ' || *p == ',' || *p == 'd' || *p == 'e' || *p == 'g')) p++;
        double sPct = strtod(p, (char**)&p); while (*p && (*p == ' ' || *p == ',' || *p == '%')) p++;
        double lPct = strtod(p, (char**)&p); while (*p && (*p == ' ' || *p == ',' || *p == '%' || *p == '/')) p++;
        double a = 1.0;
        if (*p && *p != ')') a = strtod(p, (char**)&p);
        float h = (float)(fmod(fmod(hDeg, 360.0) + 360.0, 360.0) / 360.0);
        float s = h5_clampf((float)(sPct / 100.0), 0.0f, 1.0f);
        float l = h5_clampf((float)(lPct / 100.0), 0.0f, 1.0f);
        float r, g, b;
        if (s == 0.0f) { r = g = b = l; }
        else
        {
            float q = (l < 0.5f) ? (l * (1.0f + s)) : (l + s - l * s);
            float pp = 2.0f * l - q;
            r = hue_to_rgb(pp, q, h + 1.0f / 3.0f);
            g = hue_to_rgb(pp, q, h);
            b = hue_to_rgb(pp, q, h - 1.0f / 3.0f);
        }
        int ia = (int)(h5_clampf((float)a, 0.0f, 1.0f) * 255.0f + 0.5f);
        *outArgb = h5_argb((unsigned char)ia,
                           (unsigned char)(r * 255.0f + 0.5f),
                           (unsigned char)(g * 255.0f + 0.5f),
                           (unsigned char)(b * 255.0f + 0.5f));
        return 1;
    }

    static const struct { const char* name; unsigned char r, g, b; } kNamed[] = {
        { "red", 239,68,68 }, { "crimson", 220,38,38 }, { "darkred", 153,27,27 },
        { "green", 34,197,94 }, { "darkgreen", 21,128,61 }, { "emerald", 16,185,129 },
        { "blue", 59,130,246 }, { "darkblue", 30,64,175 }, { "navy", 30,58,138 },
        { "skyblue", 56,189,248 }, { "lightblue", 147,197,253 }, { "royalblue", 65,105,225 },
        { "orange", 249,115,22 }, { "darkorange", 234,88,12 }, { "tomato", 255,99,71 },
        { "yellow", 250,204,21 }, { "gold", 245,180,40 }, { "amber", 245,158,11 },
        { "cyan", 34,211,238 }, { "aqua", 34,211,238 }, { "teal", 20,184,166 },
        { "purple", 168,85,247 }, { "violet", 139,92,246 }, { "indigo", 99,102,241 },
        { "pink", 236,72,153 }, { "hotpink", 255,105,180 }, { "magenta", 217,70,239 },
        { "white", 255,255,255 }, { "black", 0,0,0 }, { "slate", 51,65,85 },
        { "gray", 148,163,184 }, { "grey", 148,163,184 }, { "darkgray", 71,85,105 },
        { "lightgray", 203,213,225 }, { "silver", 203,213,225 }, { "lime", 132,204,22 },
        { "coral", 251,113,133 }, { "brown", 165,42,42 }, { "maroon", 128,0,0 },
        { "olive", 128,128,0 }
    };
    for (int i = 0; i < (int)(sizeof(kNamed) / sizeof(kNamed[0])); i++)
    {
        if (h5_istarts(val, kNamed[i].name))
        {
            char next = val[strlen(kNamed[i].name)];
            if (!isalnum((unsigned char)next))
            {
                *outArgb = h5_argb(255, kNamed[i].r, kNamed[i].g, kNamed[i].b);
                return 1;
            }
        }
    }
    return 0;
}

static void init_default_state(WEB_CTX_STATE* s)
{
    memset(s, 0, sizeof(*s));
    s->fillArgb = 0xFF000000U;
    s->strokeArgb = 0xFF000000U;
    s->lineWidth = 1.0f;
    s->globalAlpha = 1.0f;
    s->fontPx = 14.0f;
    s->m[0] = 1.0f; s->m[3] = 1.0f;
}

WEB_CANVAS* web_canvas_create(int w, int h)
{
    if (w < 1) w = 1; if (h < 1) h = 1;
    if (w > 4096) w = 4096; if (h > 4096) h = 4096;
    WEB_CANVAS* cv = (WEB_CANVAS*)calloc(1, sizeof(WEB_CANVAS));
    if (!cv) return 0;
    cv->w = w;
    cv->h = h;
    cv->pixels = (unsigned int*)calloc((size_t)w * (size_t)h, sizeof(unsigned int));
    if (!cv->pixels) { free(cv); return 0; }
    init_default_state(&cv->state);
    return cv;
}

void web_canvas_destroy(WEB_CANVAS* cv)
{
    if (!cv) return;
    if (cv->pixels) free(cv->pixels);
    if (cv->mask) free(cv->mask);
    free(cv);
}

int web_canvas_resize(WEB_CANVAS* cv, int w, int h)
{
    if (!cv) return 0;
    if (w < 1) w = 1; if (h < 1) h = 1;
    if (w > 4096) w = 4096; if (h > 4096) h = 4096;
    unsigned int* np = (unsigned int*)calloc((size_t)w * (size_t)h, sizeof(unsigned int));
    if (!np) return 0;
    free(cv->pixels);
    cv->pixels = np;
    cv->w = w;
    cv->h = h;
    init_default_state(&cv->state);
    cv->stackTop = 0;
    cv->ptCount = 0;
    cv->hasCur = 0;
    return 1;
}

void web_canvas_clear(WEB_CANVAS* cv, unsigned int argb)
{
    if (!cv || !cv->pixels) return;
    int n = cv->w * cv->h;
    for (int i = 0; i < n; i++) cv->pixels[i] = argb;
}

static void xform_pt(const WEB_CTX_STATE* st, float x, float y, float* ox, float* oy)
{
    *ox = st->m[0] * x + st->m[2] * y + st->m[4];
    *oy = st->m[1] * x + st->m[3] * y + st->m[5];
}

static void mul_matrix(float dst[6], const float a[6], const float b[6])
{
    float out[6];
    out[0] = a[0] * b[0] + a[2] * b[1];
    out[1] = a[1] * b[0] + a[3] * b[1];
    out[2] = a[0] * b[2] + a[2] * b[3];
    out[3] = a[1] * b[2] + a[3] * b[3];
    out[4] = a[0] * b[4] + a[2] * b[5] + a[4];
    out[5] = a[1] * b[4] + a[3] * b[5] + a[5];
    memcpy(dst, out, sizeof(out));
}

void web_ctx_save(WEB_CANVAS* cv)
{
    if (!cv || cv->stackTop >= WEB_CANVAS_MAX_STACK) return;
    cv->stack[cv->stackTop++] = cv->state;
}

void web_ctx_restore(WEB_CANVAS* cv)
{
    if (!cv || cv->stackTop <= 0) return;
    cv->state = cv->stack[--cv->stackTop];
}

void web_ctx_translate(WEB_CANVAS* cv, float tx, float ty)
{
    if (!cv) return;
    float tr[6] = { 1.0f, 0.0f, 0.0f, 1.0f, tx, ty };
    mul_matrix(cv->state.m, cv->state.m, tr);
}

void web_ctx_scale(WEB_CANVAS* cv, float sx, float sy)
{
    if (!cv) return;
    float sc[6] = { sx, 0.0f, 0.0f, sy, 0.0f, 0.0f };
    mul_matrix(cv->state.m, cv->state.m, sc);
}

void web_ctx_rotate(WEB_CANVAS* cv, float rad)
{
    if (!cv) return;
    float c = (float)cos((double)rad), s = (float)sin((double)rad);
    float rt[6] = { c, s, -s, c, 0.0f, 0.0f };
    mul_matrix(cv->state.m, cv->state.m, rt);
}

void web_ctx_set_transform(WEB_CANVAS* cv, float a, float b, float c, float d, float e, float f)
{
    if (!cv) return;
    cv->state.m[0] = a; cv->state.m[1] = b; cv->state.m[2] = c;
    cv->state.m[3] = d; cv->state.m[4] = e; cv->state.m[5] = f;
}

static unsigned int sample_fill_argb(const WEB_CANVAS* cv, int x, int y)
{
    const WEB_GRADIENT* g = &cv->state.fillGrad;
    if (!g->active || g->stopCount <= 0) return cv->state.fillArgb;
    float dx = g->x1 - g->x0, dy = g->y1 - g->y0;
    float denom = dx * dx + dy * dy;
    float t = (denom > 0.0001f) ? (((float)x - g->x0) * dx + ((float)y - g->y0) * dy) / denom : 0.0f;
    t = h5_clampf(t, 0.0f, 1.0f);
    if (g->stopCount == 1 || t <= g->stops[0].offset) return g->stops[0].argb;
    for (int i = 1; i < g->stopCount; i++)
    {
        if (t <= g->stops[i].offset)
        {
            float span = g->stops[i].offset - g->stops[i - 1].offset;
            float f = (span > 0.0001f) ? (t - g->stops[i - 1].offset) / span : 0.0f;
            unsigned int c0 = g->stops[i - 1].argb, c1 = g->stops[i].argb;
            unsigned int a = (unsigned int)((1.0f - f) * ((c0 >> 24) & 255) + f * ((c1 >> 24) & 255));
            unsigned int r = (unsigned int)((1.0f - f) * ((c0 >> 16) & 255) + f * ((c1 >> 16) & 255));
            unsigned int gg = (unsigned int)((1.0f - f) * ((c0 >> 8) & 255) + f * ((c1 >> 8) & 255));
            unsigned int b = (unsigned int)((1.0f - f) * (c0 & 255) + f * (c1 & 255));
            return (a << 24) | (r << 16) | (gg << 8) | b;
        }
    }
    return g->stops[g->stopCount - 1].argb;
}

static inline void blend_pixel(WEB_CANVAS* cv, int x, int y, unsigned int srcArgb)
{
    if (x < 0 || y < 0 || x >= cv->w || y >= cv->h) return;
    unsigned int sa = (unsigned int)(((srcArgb >> 24) & 255U) * cv->state.globalAlpha + 0.5f);
    if (sa == 0) return;
    if (sa >= 255)
    {
        cv->pixels[y * cv->w + x] = 0xFF000000U | (srcArgb & 0x00FFFFFFU);
        return;
    }
    unsigned int dst = cv->pixels[y * cv->w + x];
    unsigned int dr = (dst >> 16) & 255U, dg = (dst >> 8) & 255U, db = dst & 255U;
    unsigned int da = (dst >> 24) & 255U;
    unsigned int sr = (srcArgb >> 16) & 255U, sg = (srcArgb >> 8) & 255U, sb = srcArgb & 255U;
    unsigned int inv = 255U - sa;
    unsigned int oa = sa + ((da * inv) / 255U);
    unsigned int or_ = (sr * sa + dr * inv) / 255U;
    unsigned int og = (sg * sa + dg * inv) / 255U;
    unsigned int ob = (sb * sa + db * inv) / 255U;
    cv->pixels[y * cv->w + x] = (oa << 24) | (or_ << 16) | (og << 8) | ob;
}

static void draw_thick_line(WEB_CANVAS* cv, float x0, float y0, float x1, float y1, float lw, unsigned int argb)
{
    float dx = x1 - x0, dy = y1 - y0;
    float dist = (float)sqrt((double)(dx * dx + dy * dy));
    int steps = (int)dist + 1;
    if (steps < 1) steps = 1;
    float rad = (lw > 1.0f) ? (lw * 0.5f) : 0.5f;
    int ir = (int)ceil((double)rad);
    for (int s = 0; s <= steps; s++)
    {
        float t = (float)s / (float)steps;
        float px = x0 + dx * t;
        float py = y0 + dy * t;
        if (lw <= 1.25f)
        {
            blend_pixel(cv, (int)(px + 0.5f), (int)(py + 0.5f), argb);
        }
        else
        {
            int ix0 = (int)floor((double)(px - rad)), ix1 = (int)ceil((double)(px + rad));
            int iy0 = (int)floor((double)(py - rad)), iy1 = (int)ceil((double)(py + rad));
            (void)ir;
            float r2 = rad * rad;
            for (int yy = iy0; yy <= iy1; yy++)
                for (int xx = ix0; xx <= ix1; xx++)
                {
                    float ex = (float)xx + 0.5f - px, ey = (float)yy + 0.5f - py;
                    if (ex * ex + ey * ey <= r2) blend_pixel(cv, xx, yy, argb);
                }
        }
    }
}

void web_ctx_clear_rect(WEB_CANVAS* cv, float x, float y, float w, float h)
{
    if (!cv || !cv->pixels) return;
    float x0, y0, x1, y1, x2, y2, x3, y3;
    xform_pt(&cv->state, x, y, &x0, &y0);
    xform_pt(&cv->state, x + w, y, &x1, &y1);
    xform_pt(&cv->state, x + w, y + h, &x2, &y2);
    xform_pt(&cv->state, x, y + h, &x3, &y3);
    int minX = (int)floor((double)fminf(fminf(x0, x1), fminf(x2, x3)));
    int maxX = (int)ceil((double)fmaxf(fmaxf(x0, x1), fmaxf(x2, x3)));
    int minY = (int)floor((double)fminf(fminf(y0, y1), fminf(y2, y3)));
    int maxY = (int)ceil((double)fmaxf(fmaxf(y0, y1), fmaxf(y2, y3)));
    if (minX < 0) minX = 0; if (maxX > cv->w) maxX = cv->w;
    if (minY < 0) minY = 0; if (maxY > cv->h) maxY = cv->h;
    for (int yy = minY; yy < maxY; yy++)
        for (int xx = minX; xx < maxX; xx++)
            cv->pixels[yy * cv->w + xx] = 0x00000000U;
}

void web_ctx_begin_path(WEB_CANVAS* cv)
{
    if (!cv) return;
    cv->ptCount = 0;
    cv->hasCur = 0;
}

static void add_pt(WEB_CANVAS* cv, float x, float y, int move)
{
    if (!cv || cv->ptCount >= WEB_CANVAS_MAX_PTS) return;
    float tx, ty;
    xform_pt(&cv->state, x, y, &tx, &ty);
    cv->pts[cv->ptCount].x = tx;
    cv->pts[cv->ptCount].y = ty;
    cv->pts[cv->ptCount].move = (unsigned char)move;
    cv->ptCount++;
    cv->curX = x; cv->curY = y; cv->hasCur = 1;
    if (move) { cv->subStartX = x; cv->subStartY = y; }
}

void web_ctx_move_to(WEB_CANVAS* cv, float x, float y) { add_pt(cv, x, y, 1); }

void web_ctx_line_to(WEB_CANVAS* cv, float x, float y)
{
    if (!cv) return;
    add_pt(cv, x, y, cv->hasCur ? 0 : 1);
}

void web_ctx_close_path(WEB_CANVAS* cv)
{
    if (!cv || !cv->hasCur) return;
    add_pt(cv, cv->subStartX, cv->subStartY, 0);
}

void web_ctx_rect(WEB_CANVAS* cv, float x, float y, float w, float h)
{
    if (!cv) return;
    web_ctx_move_to(cv, x, y);
    web_ctx_line_to(cv, x + w, y);
    web_ctx_line_to(cv, x + w, y + h);
    web_ctx_line_to(cv, x, y + h);
    web_ctx_close_path(cv);
}

void web_ctx_arc(WEB_CANVAS* cv, float cx, float cy, float r, float startAngle, float endAngle, int ccw)
{
    if (!cv || r < 0.0f) return;
    const float twoPi = 6.28318530718f;
    float sweep = endAngle - startAngle;
    if (ccw)
    {
        if (sweep >= 0.0f) sweep = (float)fmod((double)sweep, (double)twoPi) - twoPi;
        if (sweep == 0.0f && endAngle != startAngle) sweep = -twoPi;
    }
    else
    {
        if (sweep <= 0.0f && endAngle != startAngle) sweep = (float)fmod((double)sweep, (double)twoPi) + twoPi;
        if (sweep > twoPi) sweep = twoPi;
    }
    int segs = (int)(fabs((double)sweep) * (r * 0.5f + 8.0f));
    if (segs < 12) segs = 12;
    if (segs > 96) segs = 96;
    for (int i = 0; i <= segs; i++)
    {
        float ang = startAngle + sweep * ((float)i / (float)segs);
        float px = cx + r * (float)cos((double)ang);
        float py = cy + r * (float)sin((double)ang);
        if (i == 0) add_pt(cv, px, py, cv->hasCur ? 0 : 1);
        else add_pt(cv, px, py, 0);
    }
}

void web_ctx_quad_to(WEB_CANVAS* cv, float cpx, float cpy, float x, float y)
{
    if (!cv || !cv->hasCur) return;
    float x0 = cv->curX, y0 = cv->curY;
    for (int i = 1; i <= 16; i++)
    {
        float t = (float)i / 16.0f, it = 1.0f - t;
        float px = it * it * x0 + 2.0f * it * t * cpx + t * t * x;
        float py = it * it * y0 + 2.0f * it * t * cpy + t * t * y;
        add_pt(cv, px, py, 0);
    }
}

void web_ctx_bezier_to(WEB_CANVAS* cv, float cp1x, float cp1y, float cp2x, float cp2y, float x, float y)
{
    if (!cv || !cv->hasCur) return;
    float x0 = cv->curX, y0 = cv->curY;
    for (int i = 1; i <= 20; i++)
    {
        float t = (float)i / 20.0f, it = 1.0f - t;
        float px = it*it*it*x0 + 3*it*it*t*cp1x + 3*it*t*t*cp2x + t*t*t*x;
        float py = it*it*it*y0 + 3*it*it*t*cp1y + 3*it*t*t*cp2y + t*t*t*y;
        add_pt(cv, px, py, 0);
    }
}

void web_ctx_fill(WEB_CANVAS* cv)
{
    if (!cv || !cv->pixels || cv->ptCount < 3) return;
    float minY = 1e9f, maxY = -1e9f;
    for (int i = 0; i < cv->ptCount; i++)
    {
        if (cv->pts[i].y < minY) minY = cv->pts[i].y;
        if (cv->pts[i].y > maxY) maxY = cv->pts[i].y;
    }
    int y0 = (int)floor((double)minY), y1 = (int)ceil((double)maxY);
    if (y0 < 0) y0 = 0; if (y1 >= cv->h) y1 = cv->h - 1;

    float nodes[256];
    for (int py = y0; py <= y1; py++)
    {
        float fy = (float)py + 0.5f;
        int n = 0;
        int subStart = 0;
        for (int i = 0; i < cv->ptCount; i++)
        {
            if (cv->pts[i].move) { subStart = i; continue; }
            float ax = cv->pts[i - 1].x, ay = cv->pts[i - 1].y;
            float bx = cv->pts[i].x, by = cv->pts[i].y;
            if ((ay <= fy && by > fy) || (by <= fy && ay > fy))
            {
                if (n < 255) nodes[n++] = ax + (fy - ay) * (bx - ax) / (by - ay);
            }
            int isLast = (i + 1 >= cv->ptCount || cv->pts[i + 1].move);
            if (isLast && i > subStart)
            {
                float sx = cv->pts[subStart].x, sy = cv->pts[subStart].y;
                if ((by <= fy && sy > fy) || (sy <= fy && by > fy))
                    if (n < 255) nodes[n++] = bx + (fy - by) * (sx - bx) / (sy - by);
            }
        }
        /* Insertion sort */
        for (int a = 1; a < n; a++)
        {
            float key = nodes[a]; int b = a - 1;
            while (b >= 0 && nodes[b] > key) { nodes[b + 1] = nodes[b]; b--; }
            nodes[b + 1] = key;
        }
        for (int a = 0; a + 1 < n; a += 2)
        {
            int x0 = (int)ceil((double)nodes[a] - 0.5);
            int x1 = (int)floor((double)nodes[a + 1] - 0.5);
            if (x0 < 0) x0 = 0; if (x1 >= cv->w) x1 = cv->w - 1;
            for (int px = x0; px <= x1; px++)
                blend_pixel(cv, px, py, sample_fill_argb(cv, px, py));
        }
    }
}

void web_ctx_stroke(WEB_CANVAS* cv)
{
    if (!cv || !cv->pixels || cv->ptCount < 2) return;
    for (int i = 1; i < cv->ptCount; i++)
    {
        if (cv->pts[i].move) continue;
        draw_thick_line(cv, cv->pts[i - 1].x, cv->pts[i - 1].y,
                        cv->pts[i].x, cv->pts[i].y, cv->state.lineWidth, cv->state.strokeArgb);
    }
}

void web_ctx_fill_rect(WEB_CANVAS* cv, float x, float y, float w, float h)
{
    if (!cv) return;
    web_ctx_begin_path(cv);
    web_ctx_rect(cv, x, y, w, h);
    web_ctx_fill(cv);
}

void web_ctx_stroke_rect(WEB_CANVAS* cv, float x, float y, float w, float h)
{
    if (!cv) return;
    web_ctx_begin_path(cv);
    web_ctx_rect(cv, x, y, w, h);
    web_ctx_stroke(cv);
}

/* Compact 5x7 ASCII pixel font for Canvas fillText/strokeText & SVG <text> */
static const unsigned char* glyph5x7(unsigned char ch)
{
    static const unsigned char tbl[96][5] = {
        {0x00,0x00,0x00,0x00,0x00}, {0x00,0x00,0x5F,0x00,0x00}, {0x00,0x07,0x00,0x07,0x00}, {0x14,0x7F,0x14,0x7F,0x14},
        {0x24,0x2A,0x7F,0x2A,0x12}, {0x23,0x13,0x08,0x64,0x62}, {0x36,0x49,0x55,0x22,0x50}, {0x00,0x05,0x03,0x00,0x00},
        {0x00,0x1C,0x22,0x41,0x00}, {0x00,0x41,0x22,0x1C,0x00}, {0x14,0x08,0x3E,0x08,0x14}, {0x08,0x08,0x3E,0x08,0x08},
        {0x00,0x50,0x30,0x00,0x00}, {0x08,0x08,0x08,0x08,0x08}, {0x00,0x60,0x60,0x00,0x00}, {0x20,0x10,0x08,0x04,0x02},
        {0x3E,0x51,0x49,0x45,0x3E}, {0x00,0x42,0x7F,0x40,0x00}, {0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4B,0x31},
        {0x18,0x14,0x12,0x7F,0x10}, {0x27,0x45,0x45,0x45,0x39}, {0x3C,0x4A,0x49,0x49,0x30}, {0x01,0x71,0x09,0x05,0x03},
        {0x36,0x49,0x49,0x49,0x36}, {0x06,0x49,0x49,0x29,0x1E}, {0x00,0x36,0x36,0x00,0x00}, {0x00,0x56,0x36,0x00,0x00},
        {0x08,0x14,0x22,0x41,0x00}, {0x14,0x14,0x14,0x14,0x14}, {0x00,0x41,0x22,0x14,0x08}, {0x02,0x01,0x51,0x09,0x06},
        {0x32,0x49,0x79,0x41,0x3E}, {0x7E,0x11,0x11,0x11,0x7E}, {0x7F,0x49,0x49,0x49,0x36}, {0x3E,0x41,0x41,0x41,0x22},
        {0x7F,0x41,0x41,0x22,0x1C}, {0x7F,0x49,0x49,0x49,0x41}, {0x7F,0x09,0x09,0x09,0x01}, {0x3E,0x41,0x49,0x49,0x7A},
        {0x7F,0x08,0x08,0x08,0x7F}, {0x00,0x41,0x7F,0x41,0x00}, {0x20,0x40,0x41,0x3F,0x01}, {0x7F,0x08,0x14,0x22,0x41},
        {0x7F,0x40,0x40,0x40,0x40}, {0x7F,0x02,0x0C,0x02,0x7F}, {0x7F,0x04,0x08,0x10,0x7F}, {0x3E,0x41,0x41,0x41,0x3E},
        {0x7F,0x09,0x09,0x09,0x06}, {0x3E,0x41,0x51,0x21,0x5E}, {0x7F,0x09,0x19,0x29,0x46}, {0x46,0x49,0x49,0x49,0x31},
        {0x01,0x01,0x7F,0x01,0x01}, {0x3F,0x40,0x40,0x40,0x3F}, {0x1F,0x20,0x40,0x20,0x1F}, {0x3F,0x40,0x38,0x40,0x3F},
        {0x63,0x14,0x08,0x14,0x63}, {0x07,0x08,0x70,0x08,0x07}, {0x61,0x51,0x49,0x45,0x43}, {0x00,0x7F,0x41,0x41,0x00},
        {0x02,0x04,0x08,0x10,0x20}, {0x00,0x41,0x41,0x7F,0x00}, {0x04,0x02,0x01,0x02,0x04}, {0x40,0x40,0x40,0x40,0x40},
        {0x00,0x01,0x02,0x04,0x00}, {0x20,0x54,0x54,0x54,0x78}, {0x7F,0x48,0x44,0x44,0x38}, {0x38,0x44,0x44,0x44,0x20},
        {0x38,0x44,0x44,0x48,0x7F}, {0x38,0x54,0x54,0x54,0x18}, {0x08,0x7E,0x09,0x01,0x02}, {0x0C,0x52,0x52,0x52,0x3E},
        {0x7F,0x08,0x04,0x04,0x78}, {0x00,0x44,0x7D,0x40,0x00}, {0x20,0x40,0x44,0x3D,0x00}, {0x7F,0x10,0x28,0x44,0x00},
        {0x00,0x41,0x7F,0x40,0x00}, {0x7C,0x04,0x18,0x04,0x78}, {0x7C,0x08,0x04,0x04,0x78}, {0x38,0x44,0x44,0x44,0x38},
        {0x7C,0x14,0x14,0x14,0x08}, {0x08,0x14,0x14,0x18,0x7C}, {0x7C,0x08,0x04,0x04,0x08}, {0x48,0x54,0x54,0x54,0x20},
        {0x04,0x3F,0x44,0x40,0x20}, {0x3C,0x40,0x40,0x20,0x7C}, {0x1C,0x20,0x40,0x20,0x1C}, {0x3C,0x40,0x30,0x40,0x3C},
        {0x44,0x28,0x10,0x28,0x44}, {0x0C,0x50,0x50,0x50,0x3C}, {0x44,0x64,0x54,0x4C,0x44}, {0x00,0x08,0x36,0x41,0x00},
        {0x00,0x00,0x7F,0x00,0x00}, {0x00,0x41,0x36,0x08,0x00}, {0x10,0x08,0x08,0x10,0x08}, {0x7F,0x7F,0x7F,0x7F,0x7F}
    };
    if (ch < 32 || ch > 127) ch = '?';
    return tbl[ch - 32];
}

float web_ctx_measure_text(const WEB_CANVAS* cv, const char* text)
{
    if (!cv || !text) return 0.0f;
    float sc = cv->state.fontPx / 7.0f;
    if (sc < 1.0f) sc = 1.0f;
    return (float)strlen(text) * (6.0f * sc);
}

void web_ctx_fill_text(WEB_CANVAS* cv, const char* text, float x, float y, int isStroke)
{
    if (!cv || !cv->pixels || !text) return;
    float sc = cv->state.fontPx / 7.0f;
    if (sc < 1.0f) sc = 1.0f;
    float tw = web_ctx_measure_text(cv, text);
    float sx = x;
    if (cv->state.textAlign == 1) sx -= tw * 0.5f;
    else if (cv->state.textAlign == 2) sx -= tw;
    float sy = y;
    if (cv->state.textBaseline == 0) sy -= 7.0f * sc;
    else if (cv->state.textBaseline == 2) sy -= 3.5f * sc;

    unsigned int col = isStroke ? cv->state.strokeArgb : cv->state.fillArgb;
    int pxScale = (int)(sc + 0.5f); if (pxScale < 1) pxScale = 1;
    for (int i = 0; text[i]; i++)
    {
        const unsigned char* gl = glyph5x7((unsigned char)text[i]);
        for (int cx = 0; cx < 5; cx++)
        {
            unsigned char bits = gl[cx];
            for (int cy = 0; cy < 7; cy++)
            {
                if (bits & (1 << cy))
                {
                    float gx = sx + (float)(i * 6 + cx) * sc;
                    float gy = sy + (float)cy * sc;
                    float tx, ty;
                    xform_pt(&cv->state, gx, gy, &tx, &ty);
                    for (int dy = 0; dy < pxScale; dy++)
                        for (int dx = 0; dx < pxScale; dx++)
                            blend_pixel(cv, (int)tx + dx, (int)ty + dy, col);
                }
            }
        }
    }
}

/* ============================================================================
 * Inline <svg> Vector Graphics Parser & Software Renderer
 * ============================================================================ */
static int svg_attr(const char* tag, const char* name, char* out, int cap)
{
    int nl = (int)strlen(name);
    const char* p = tag;
    while (*p)
    {
        while (*p && !isspace((unsigned char)*p)) p++;
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        if (h5_istarts(p, name))
        {
            const char* q = p + nl;
            while (*q == ' ' || *q == '\t') q++;
            if (*q == '=')
            {
                q++;
                while (*q == ' ' || *q == '\t') q++;
                char qt = 0;
                if (*q == '"' || *q == '\'') qt = *q++;
                int i = 0;
                while (*q && (qt ? (*q != qt) : (!isspace((unsigned char)*q) && *q != '>' && *q != '/')) && i < cap - 1)
                    out[i++] = *q++;
                out[i] = '\0';
                return 1;
            }
        }
    }
    out[0] = '\0';
    return 0;
}

static void svg_apply_style(WEB_CANVAS* cv, const char* tag, int* doFill, int* doStroke)
{
    char buf[128];
    *doFill = 1; *doStroke = 0;
    cv->state.fillArgb = 0xFF000000U;
    cv->state.strokeArgb = 0xFF000000U;
    cv->state.lineWidth = 1.0f;
    cv->state.globalAlpha = 1.0f;

    if (svg_attr(tag, "fill", buf, sizeof(buf)))
    {
        if (h5_ieq(buf, "none")) *doFill = 0;
        else { unsigned int c = 0; if (web_parse_color_argb(buf, &c)) cv->state.fillArgb = c; }
    }
    if (svg_attr(tag, "stroke", buf, sizeof(buf)))
    {
        if (!h5_ieq(buf, "none"))
        {
            unsigned int c = 0;
            if (web_parse_color_argb(buf, &c)) { cv->state.strokeArgb = c; *doStroke = 1; }
        }
    }
    if (svg_attr(tag, "stroke-width", buf, sizeof(buf)))
    {
        float lw = (float)strtod(buf, 0);
        if (lw > 0.0f) cv->state.lineWidth = lw;
    }
    if (svg_attr(tag, "opacity", buf, sizeof(buf)) || svg_attr(tag, "fill-opacity", buf, sizeof(buf)))
    {
        float a = (float)strtod(buf, 0);
        cv->state.globalAlpha = h5_clampf(a, 0.0f, 1.0f);
    }
    if (svg_attr(tag, "style", buf, sizeof(buf)))
    {
        const char* sp = buf;
        while (*sp)
        {
            while (*sp == ' ' || *sp == ';') sp++;
            if (h5_istarts(sp, "fill:"))
            {
                const char* v = sp + 5; while (*v == ' ') v++;
                if (h5_istarts(v, "none")) *doFill = 0;
                else { unsigned int c = 0; if (web_parse_color_argb(v, &c)) { cv->state.fillArgb = c; *doFill = 1; } }
            }
            else if (h5_istarts(sp, "stroke:"))
            {
                const char* v = sp + 7; while (*v == ' ') v++;
                if (h5_istarts(v, "none")) *doStroke = 0;
                else { unsigned int c = 0; if (web_parse_color_argb(v, &c)) { cv->state.strokeArgb = c; *doStroke = 1; } }
            }
            else if (h5_istarts(sp, "stroke-width:"))
            {
                float lw = (float)strtod(sp + 13, 0);
                if (lw > 0.0f) cv->state.lineWidth = lw;
            }
            while (*sp && *sp != ';') sp++;
        }
    }
}

static void svg_parse_path(WEB_CANVAS* cv, const char* d)
{
    web_ctx_begin_path(cv);
    const char* p = d;
    char cmd = 0;
    float cx = 0, cy = 0;
    while (*p)
    {
        while (*p && (isspace((unsigned char)*p) || *p == ',')) p++;
        if (!*p) break;
        if (isalpha((unsigned char)*p)) { cmd = *p++; continue; }
        if (cmd == 'Z' || cmd == 'z') { web_ctx_close_path(cv); cmd = 0; continue; }

        int rel = (cmd >= 'a' && cmd <= 'z');
        char uc = (char)toupper((unsigned char)cmd);
        if (uc == 'M' || uc == 'L')
        {
            float x = (float)strtod(p, (char**)&p); while (*p && (isspace((unsigned char)*p) || *p == ',')) p++;
            float y = (float)strtod(p, (char**)&p);
            if (rel) { x += cx; y += cy; }
            if (uc == 'M') { web_ctx_move_to(cv, x, y); cmd = rel ? 'l' : 'L'; }
            else web_ctx_line_to(cv, x, y);
            cx = x; cy = y;
        }
        else if (uc == 'H')
        {
            float x = (float)strtod(p, (char**)&p);
            if (rel) x += cx;
            web_ctx_line_to(cv, x, cy); cx = x;
        }
        else if (uc == 'V')
        {
            float y = (float)strtod(p, (char**)&p);
            if (rel) y += cy;
            web_ctx_line_to(cv, cx, y); cy = y;
        }
        else if (uc == 'Q')
        {
            float x1 = (float)strtod(p, (char**)&p); while (*p == ',' || *p == ' ') p++;
            float y1 = (float)strtod(p, (char**)&p); while (*p == ',' || *p == ' ') p++;
            float x  = (float)strtod(p, (char**)&p); while (*p == ',' || *p == ' ') p++;
            float y  = (float)strtod(p, (char**)&p);
            if (rel) { x1 += cx; y1 += cy; x += cx; y += cy; }
            web_ctx_quad_to(cv, x1, y1, x, y);
            cx = x; cy = y;
        }
        else if (uc == 'C')
        {
            float x1 = (float)strtod(p, (char**)&p); while (*p == ',' || *p == ' ') p++;
            float y1 = (float)strtod(p, (char**)&p); while (*p == ',' || *p == ' ') p++;
            float x2 = (float)strtod(p, (char**)&p); while (*p == ',' || *p == ' ') p++;
            float y2 = (float)strtod(p, (char**)&p); while (*p == ',' || *p == ' ') p++;
            float x  = (float)strtod(p, (char**)&p); while (*p == ',' || *p == ' ') p++;
            float y  = (float)strtod(p, (char**)&p);
            if (rel) { x1 += cx; y1 += cy; x2 += cx; y2 += cy; x += cx; y += cy; }
            web_ctx_bezier_to(cv, x1, y1, x2, y2, x, y);
            cx = x; cy = y;
        }
        else p++;
    }
}

int web_svg_render_to_bgra(const char* svgXml, int xmlLen, unsigned int bgColBgr,
                           int* outW, int* outH, unsigned char** outBgra)
{
    if (!svgXml || xmlLen <= 0 || !outW || !outH || !outBgra) return 0;
    *outBgra = 0; *outW = 0; *outH = 0;

    int w = 240, h = 120;
    float vx = 0, vy = 0, vw = 0, vh = 0;

    /* Parse opening <svg ...> tag */
    const char* gt = (const char*)memchr(svgXml, '>', (size_t)xmlLen);
    if (gt)
    {
        char hdr[512];
        int hl = (int)(gt - svgXml); if (hl >= (int)sizeof(hdr)) hl = (int)sizeof(hdr) - 1;
        memcpy(hdr, svgXml, (size_t)hl); hdr[hl] = '\0';
        char ab[64];
        if (svg_attr(hdr, "width", ab, sizeof(ab))) { int v = atoi(ab); if (v >= 8 && v <= 900) w = v; }
        if (svg_attr(hdr, "height", ab, sizeof(ab))) { int v = atoi(ab); if (v >= 8 && v <= 700) h = v; }
        if (svg_attr(hdr, "viewBox", ab, sizeof(ab)))
        {
            const char* p = ab;
            vx = (float)strtod(p, (char**)&p); while (*p == ' ' || *p == ',') p++;
            vy = (float)strtod(p, (char**)&p); while (*p == ' ' || *p == ',') p++;
            vw = (float)strtod(p, (char**)&p); while (*p == ' ' || *p == ',') p++;
            vh = (float)strtod(p, (char**)&p);
        }
    }
    if (vw <= 0.0f) vw = (float)w;
    if (vh <= 0.0f) vh = (float)h;

    WEB_CANVAS* cv = web_canvas_create(w, h);
    if (!cv) return 0;
    /* Convert Win32 COLORREF (0x00BBGGRR) to ARGB (0xFFRRGGBB) for canvas clear */
    unsigned int bgArgb = 0xFF000000U | ((bgColBgr & 0xFFU) << 16) | (bgColBgr & 0xFF00U) | ((bgColBgr >> 16) & 0xFFU);
    web_canvas_clear(cv, bgArgb);
    web_ctx_set_transform(cv, (float)w / vw, 0.0f, 0.0f, (float)h / vh, -vx * ((float)w / vw), -vy * ((float)h / vh));

    int i = 0;
    while (i < xmlLen)
    {
        if (svgXml[i] == '<')
        {
            int ts = i + 1, te = ts;
            while (te < xmlLen && svgXml[te] != '>' && (te - ts) < 1020) te++;
            if (te >= xmlLen) break;
            char tag[1024];
            int tl = te - ts; if (tl >= (int)sizeof(tag)) tl = (int)sizeof(tag) - 1;
            memcpy(tag, svgXml + ts, (size_t)tl); tag[tl] = '\0';
            i = te + 1;

            const char* tp = tag;
            while (*tp == ' ') tp++;
            char tn[24]; int ti = 0;
            while (*tp && !isspace((unsigned char)*tp) && *tp != '/' && ti < 22) tn[ti++] = (char)tolower((unsigned char)*tp++);
            tn[ti] = '\0';

            int doFill = 1, doStroke = 0;
            char a1[64], a2[64], a3[64], a4[64], pbuf[768];
            if (strcmp(tn, "rect") == 0)
            {
                svg_apply_style(cv, tag, &doFill, &doStroke);
                float rx = svg_attr(tag, "x", a1, sizeof(a1)) ? (float)strtod(a1, 0) : 0.0f;
                float ry = svg_attr(tag, "y", a2, sizeof(a2)) ? (float)strtod(a2, 0) : 0.0f;
                float rw = svg_attr(tag, "width", a3, sizeof(a3)) ? (float)strtod(a3, 0) : 0.0f;
                float rh = svg_attr(tag, "height", a4, sizeof(a4)) ? (float)strtod(a4, 0) : 0.0f;
                if (doFill) web_ctx_fill_rect(cv, rx, ry, rw, rh);
                if (doStroke) web_ctx_stroke_rect(cv, rx, ry, rw, rh);
            }
            else if (strcmp(tn, "circle") == 0)
            {
                svg_apply_style(cv, tag, &doFill, &doStroke);
                float cx = svg_attr(tag, "cx", a1, sizeof(a1)) ? (float)strtod(a1, 0) : 0.0f;
                float cy = svg_attr(tag, "cy", a2, sizeof(a2)) ? (float)strtod(a2, 0) : 0.0f;
                float r  = svg_attr(tag, "r", a3, sizeof(a3)) ? (float)strtod(a3, 0) : 0.0f;
                web_ctx_begin_path(cv); web_ctx_arc(cv, cx, cy, r, 0.0f, 6.2831853f, 0);
                if (doFill) web_ctx_fill(cv);
                if (doStroke) web_ctx_stroke(cv);
            }
            else if (strcmp(tn, "ellipse") == 0)
            {
                svg_apply_style(cv, tag, &doFill, &doStroke);
                float cx = svg_attr(tag, "cx", a1, sizeof(a1)) ? (float)strtod(a1, 0) : 0.0f;
                float cy = svg_attr(tag, "cy", a2, sizeof(a2)) ? (float)strtod(a2, 0) : 0.0f;
                float rx = svg_attr(tag, "rx", a3, sizeof(a3)) ? (float)strtod(a3, 0) : 0.0f;
                float ry = svg_attr(tag, "ry", a4, sizeof(a4)) ? (float)strtod(a4, 0) : 0.0f;
                web_ctx_begin_path(cv);
                for (int k = 0; k <= 36; k++)
                {
                    float ang = (float)k * 6.2831853f / 36.0f;
                    float px = cx + rx * (float)cos((double)ang), py = cy + ry * (float)sin((double)ang);
                    if (k == 0) web_ctx_move_to(cv, px, py); else web_ctx_line_to(cv, px, py);
                }
                if (doFill) web_ctx_fill(cv);
                if (doStroke) web_ctx_stroke(cv);
            }
            else if (strcmp(tn, "line") == 0)
            {
                svg_apply_style(cv, tag, &doFill, &doStroke);
                float x1 = svg_attr(tag, "x1", a1, sizeof(a1)) ? (float)strtod(a1, 0) : 0.0f;
                float y1 = svg_attr(tag, "y1", a2, sizeof(a2)) ? (float)strtod(a2, 0) : 0.0f;
                float x2 = svg_attr(tag, "x2", a3, sizeof(a3)) ? (float)strtod(a3, 0) : 0.0f;
                float y2 = svg_attr(tag, "y2", a4, sizeof(a4)) ? (float)strtod(a4, 0) : 0.0f;
                web_ctx_begin_path(cv); web_ctx_move_to(cv, x1, y1); web_ctx_line_to(cv, x2, y2);
                web_ctx_stroke(cv);
            }
            else if (strcmp(tn, "polygon") == 0 || strcmp(tn, "polyline") == 0)
            {
                svg_apply_style(cv, tag, &doFill, &doStroke);
                if (svg_attr(tag, "points", pbuf, sizeof(pbuf)))
                {
                    const char* p = pbuf; int first = 1;
                    web_ctx_begin_path(cv);
                    while (*p)
                    {
                        while (*p && (isspace((unsigned char)*p) || *p == ',')) p++;
                        if (!*p) break;
                        float px = (float)strtod(p, (char**)&p); while (*p && (isspace((unsigned char)*p) || *p == ',')) p++;
                        float py = (float)strtod(p, (char**)&p);
                        if (first) { web_ctx_move_to(cv, px, py); first = 0; }
                        else web_ctx_line_to(cv, px, py);
                    }
                    if (tn[4] == 'g') web_ctx_close_path(cv);
                    if (doFill && tn[4] == 'g') web_ctx_fill(cv);
                    if (doStroke) web_ctx_stroke(cv);
                }
            }
            else if (strcmp(tn, "path") == 0)
            {
                svg_apply_style(cv, tag, &doFill, &doStroke);
                if (svg_attr(tag, "d", pbuf, sizeof(pbuf)))
                {
                    svg_parse_path(cv, pbuf);
                    if (doFill) web_ctx_fill(cv);
                    if (doStroke) web_ctx_stroke(cv);
                }
            }
            else if (strcmp(tn, "text") == 0)
            {
                svg_apply_style(cv, tag, &doFill, &doStroke);
                float tx = svg_attr(tag, "x", a1, sizeof(a1)) ? (float)strtod(a1, 0) : 4.0f;
                float ty = svg_attr(tag, "y", a2, sizeof(a2)) ? (float)strtod(a2, 0) : 16.0f;
                float fs = svg_attr(tag, "font-size", a3, sizeof(a3)) ? (float)strtod(a3, 0) : 14.0f;
                cv->state.fontPx = (fs >= 7.0f) ? fs : 14.0f;
                cv->state.textAlign = (svg_attr(tag, "text-anchor", a4, sizeof(a4)) && h5_ieq(a4, "middle")) ? 1 : 0;
                char ttxt[96]; int tti = 0;
                while (i < xmlLen && svgXml[i] != '<' && tti < 95) ttxt[tti++] = svgXml[i++];
                ttxt[tti] = '\0';
                if (ttxt[0]) web_ctx_fill_text(cv, ttxt, tx, ty, 0);
            }
        }
        else i++;
    }

    *outW = cv->w;
    *outH = cv->h;
    *outBgra = (unsigned char*)cv->pixels;
    cv->pixels = 0; /* transfer ownership */
    web_canvas_destroy(cv);
    return 1;
}
