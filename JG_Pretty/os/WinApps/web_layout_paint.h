/* web_layout_paint.h - part of web_layout.c: draws the boxes. Colours are 0xAARRGGBB. */

typedef struct { WL_PAGE* p; u32* px; int w, h, stride, sy, l, t, r, b, caret, sx; NODE* free; int noBack; } PAINT;       /* free: top of a group, not clipped by what is around it */
static int layered(const STYLE* s);
static int paint_layer(PAINT* P, const PAINT* full, NODE* n, int depth);
static void backdrop(PAINT* P, const NODE* n, int x, int y, int rad);
static int paint_frame(PAINT* P, NODE* n, int cx, int cy, int cw, int ch);

static u32 mix(u32 d, u32 s, int a)
{
    if (a >= 255) return s | 0xFF000000;
    u32 rb = ((s & 0xFF00FF) * (u32)a + (d & 0xFF00FF) * (u32)(255 - a) + 0x800080) >> 8 & 0xFF00FF;
    u32 g = ((s & 0xFF00) * (u32)a + (d & 0xFF00) * (u32)(255 - a) + 0x8000) >> 8 & 0xFF00;
    return 0xFF000000 | rb | g;
}
/* Corners of their own: every corner has a width and a height. base is the radius that is handed around for the whole box;
 * a call with a smaller one means a box further inside. Without g_cr all corners are the same circle */
typedef struct { float x[4], y[4], base; int same; } CR;
static const CR* g_cr;
static int g_pixel;         /* pictures are not smoothed */
static int rlim(int r, int w, int h) { return g_cr ? r : mini(r, mini(w, h) / 2); }
static int corner_box(const STYLE* s, int w, int h, CR* c)
{
    float f = 1, m = 0;
    memset(c, 0, sizeof(*c)); c->same = 1;
    if (!s->rr[0].set && !s->rr[1].set && !s->rr[2].set && !s->rr[3].set) return 0;
    for (int i = 0; i < 4; ++i)
    {
        c->x[i] = s->rr[i].set ? s->rr[i].v + s->rr[i].p * (float)w / 100 : 0; c->y[i] = s->ry[i].set ? s->ry[i].v + s->ry[i].p * (float)h / 100 : s->rr[i].set ? s->rr[i].v + s->rr[i].p * (float)h / 100 : 0;
        if (!(c->x[i] > 0 && c->y[i] > 0)) c->x[i] = c->y[i] = 0;
    }
    #define FIT(a, b, room) if ((a) + (b) > (float)(room) && (float)(room) / ((a) + (b)) < f) f = (float)(room) / ((a) + (b))
    FIT(c->x[0], c->x[1], w); FIT(c->x[3], c->x[2], w); FIT(c->y[0], c->y[3], h); FIT(c->y[1], c->y[2], h);
    #undef FIT
    for (int i = 0; i < 4; ++i) { c->x[i] *= f; c->y[i] *= f; if (c->x[i] > m) m = c->x[i]; if (c->y[i] > m) m = c->y[i]; }
    for (int i = 0; i < 4; ++i) if (fabs_(c->x[i] - m) > 0.4f || fabs_(c->y[i] - m) > 0.4f) c->same = 0;
    int r = (int)(m + (c->same ? 0.5f : 0.99f));
    c->base = (float)r;
    return r;
}
static int corner_cov(const CR* c, int x, int y, int w, int h, int r)
{
    float d = c->base - (float)r;
    if (x < 0 || y < 0 || x >= w || y >= h) return 0;
    for (int i = 0; i < 4; ++i)
    {
        float rx = c->x[i] - d, ry = c->y[i] - d, X = (float)(i == 0 || i == 3 ? x : w - 1 - x), Y = (float)(i < 2 ? y : h - 1 - y); int k = 0;
        if (c->x[i] <= 0 || c->y[i] <= 0 || rx <= 0 || ry <= 0 || X >= rx || Y >= ry) continue;
        for (int a = 0; a < 4; ++a) for (int b = 0; b < 4; ++b)
        {
            float p = 1 - (X + ((float)a + 0.5f) / 4) / rx, q = 1 - (Y + ((float)b + 0.5f) / 4) / ry;
            k += p <= 0 || q <= 0 || p * p + q * q <= 1;
        }
        return k * 255 / 16;
    }
    return 255;
}
/* Share of a pixel inside a rounded rectangle, 0..255 */
static int round_cov(int x, int y, int w, int h, int r)
{
    if (g_cr) return corner_cov(g_cr, x, y, w, h, r);
    int cx = x < r ? r : x >= w - r ? w - r : -1, cy = y < r ? r : y >= h - r ? h - r : -1, c = 0;
    if (cx < 0 || cy < 0) return 255;
    for (int sy = 0; sy < 3; ++sy) for (int sx = 0; sx < 3; ++sx)
    {
        long long dx = (x - cx) * 6 + sx * 2 + 1, dy = (y - cy) * 6 + sy * 2 + 1;
        c += dx * dx + dy * dy <= 36LL * r * r;
    }
    return c * 255 / 9;
}
static void fill(PAINT* P, int x, int y, int w, int h, u32 col, int rad, float op)
{
    int a = (int)((float)(col >> 24) * op + 0.5f);
    if (a <= 0 || w <= 0 || h <= 0) return;
    rad = rlim(rad, w, h);
    int x1 = maxi(x, P->l), x2 = mini(x + w, P->r), y1 = maxi(y, P->t), y2 = mini(y + h, P->b);
    for (int j = y1; j < y2; ++j)
    {
        u32* d = P->px + j * P->stride; int edge = rad && (j - y < rad || j - y >= h - rad);
        for (int i = x1; i < x2; ++i) d[i] = mix(d[i], col, edge ? a * round_cov(i - x, j - y, w, h, rad) / 255 : a);
    }
}
/* ---- gradients: a GRAD for a box of a certain size */
typedef struct { int kind, repeat, lab, n, exact; float x, y, dx, dy, rx, ry, rot, at[MAXSTOP + 1]; u32 c[MAXSTOP + 1]; u32 tab[1025]; } GR;
static float half_turn(float a) { while (a > 180) a -= 360; while (a < -180) a += 360; return a; }
/* Between two colours: transparent parts do not bring in their colour */
static u32 grad_mix(u32 a, u32 b, float k, int lab)
{
    float x = (float)(a >> 24) * (1 - k), y = (float)(b >> 24) * k, t = x + y; u32 r;
    if (a == b) return a;
    if (t < 0.5f) return 0;
    r = (u32)(t + 0.5f) << 24;
    if (lab)
    {
        float p[3], q[3], o[3];
        rgb_to_lab(a, p); rgb_to_lab(b, q);
        if (lab == 2)
        {
            float c1 = sqrt_(p[1] * p[1] + p[2] * p[2]), c2 = sqrt_(q[1] * q[1] + q[2] * q[2]), h1 = atan2_(p[2], p[1]) * 57.29578f, h2 = atan2_(q[2], q[1]) * 57.29578f;
            if (c1 < 0.01f) h1 = h2; else if (c2 < 0.01f) h2 = h1;
            float h = (h1 + half_turn(h2 - h1) * k) * 0.01745329f, c = c1 + (c2 - c1) * k;
            o[0] = p[0] + (q[0] - p[0]) * k; o[1] = c * cos_(h); o[2] = c * sin_(h);
        }
        else for (int i = 0; i < 3; ++i) o[i] = (p[i] * x + q[i] * y) / t;
        lab_to_rgb(o[0], o[1], o[2], p);
        return r | (rgb_pack(p, 1) & 0xFFFFFF);
    }
    for (int s = 0; s < 24; s += 8) r |= (u32)(((float)(a >> s & 255) * x + (float)(b >> s & 255) * y) / t + 0.5f) << s;
    return r;
}
static u32 grad_exact(const GR* g, float t)
{
    int i = 0;
    while (i < g->n && t >= g->at[i]) ++i;
    if (!i) return g->c[0];
    if (i == g->n) return g->c[g->n - 1];
    return grad_mix(g->c[i - 1], g->c[i], (t - g->at[i - 1]) / (g->at[i] - g->at[i - 1]), g->lab);
}
static void grad_for(GR* r, const GRAD* g, int w, int h)
{
    float len, a = g->angle, W = (float)w, H = (float)h, last = 0;
    r->kind = g->kind; r->repeat = g->repeat; r->lab = g->lab; r->n = g->n; r->exact = 0;
    r->x = W / 2; r->y = H / 2; r->dx = r->dy = r->rx = r->ry = 0;
    if (!g->kind)
    {
        float x, y;
        if (g->corner) { x = g->corner & 2 ? H : -H; y = g->corner & 4 ? W : -W; len = sqrt_(x * x + y * y); x /= len > 0 ? len : 1; y /= len > 0 ? len : 1; }
        else
        {
            a -= 360 * (float)(int)(a / 360); if (a < 0) a += 360;
            x = a == 0 || a == 180 ? 0 : a == 90 ? 1 : a == 270 ? -1 : sin_(a * 0.01745329f); y = a == 90 || a == 270 ? 0 : a == 0 || a == 360 ? -1 : a == 180 ? 1 : -cos_(a * 0.01745329f);
        }
        len = fabs_(x) * W + fabs_(y) * H; if (len < 1) len = 1;
        r->dx = x / len; r->dy = y / len;
    }
    else
    {
        r->x = g->cx.v + g->cx.p * W / 100; r->y = g->cy.v + g->cy.p * H / 100;
        float l = fabs_(r->x), t = fabs_(r->y), R = fabs_(W - r->x), b = fabs_(H - r->y), rx = 1, ry = 1; len = 100;
        if (g->kind == 1)
        {
            int near = g->size == 1 || g->size == 2;
            rx = near ? (l < R ? l : R) : (l > R ? l : R); ry = near ? (t < b ? t : b) : (t > b ? t : b);
            if (g->size == 4) { rx = g->rx.v + g->rx.p * W / 100; ry = g->ry.v + g->ry.p * H / 100; }
            else if (g->circle) { if (g->size & 1) rx = near ? (rx < ry ? rx : ry) : (rx > ry ? rx : ry); else rx = sqrt_(rx * rx + ry * ry); ry = rx; }
            else if (!(g->size & 1)) { rx *= 1.41421356f; ry *= 1.41421356f; }
            if (rx < 0.01f) rx = 0.01f;
            if (ry < 0.01f) ry = 0.01f;
            len = rx;
        }
        r->rx = 1 / rx; r->ry = 1 / ry; r->rot = a / 360;
    }
    for (int i = 0; i < g->n; ++i) { r->c[i] = g->c[i]; r->at[i] = g->at[i].set ? (g->at[i].v + g->at[i].p * len / 100) / len : i ? i + 1 < g->n ? -1e9f : 1 : 0; }
    for (int i = 0; i < g->n; ++i)
    {
        if (r->at[i] < -1e8f)
        {
            int j = i; while (j < g->n && r->at[j] < -1e8f) ++j;
            float e = r->at[j] > last ? r->at[j] : last;
            for (int k = i; k < j; ++k) r->at[k] = last + (e - last) * (float)(k - i + 1) / (float)(j - i + 1);
        }
        if (i && r->at[i] < last) r->at[i] = last;
        if (i && r->at[i] - last < 0.004f) r->exact = 1;
        last = r->at[i];
    }
    for (int i = r->n - 2; i > 0; --i) if (g->hint >> i & 1)        /* the middle of the two colours lies here: a curve, drawn as short lines */
    {
        float a = r->at[i - 1], b = r->at[i + 1], H = b > a ? (r->at[i] - a) / (b - a) : 0.5f, e; int k = mini(8, MAXSTOP - r->n + 1); u32 ca = r->c[i - 1], cb = r->c[i + 1];
        H = H < 0.001f ? 0.001f : H > 0.999f ? 0.999f : H; e = -0.6931472f / ln_(H);
        for (int j = r->n - 1; j > i; --j) { r->c[j + k - 1] = r->c[j]; r->at[j + k - 1] = r->at[j]; }
        for (int j = 0; j < k; ++j) { float t = (float)(j + 1) / (float)(k + 1); if (e < 1) t *= t; else t = 1 - (1 - t) * (1 - t); r->at[i + j] = a + (b - a) * t; r->c[i + j] = grad_mix(ca, cb, pow_(t, e), r->lab); }
        r->n += k - 1;
    }
    if (g->repeat) r->exact = 1;
    if (!r->exact) for (int i = 0; i <= 1024; ++i) r->tab[i] = grad_exact(r, (float)i / 1024);
}
static u32 grad_px(const GR* g, float px, float py)
{
    float t, x = px - g->x, y = py - g->y;
    if (g->kind == 0) t = x * g->dx + y * g->dy + 0.5f;
    else if (g->kind == 1) { x *= g->rx; y *= g->ry; t = sqrt_(x * x + y * y); }
    else { t = atan2_(x, -y) / 6.2831853f - g->rot; t -= (float)((int)t - (t < 0)); }
    if (g->repeat) { float a = g->at[0], s = g->at[g->n - 1] - a; if (s <= 0.00001f) return g->c[g->n - 1]; t = (t - a) / s; t -= (float)((int)t - (t < 0)); return grad_exact(g, a + t * s); }
    if (g->exact) return grad_exact(g, t);
    return g->tab[t <= 0 ? 0 : t >= 1 ? 1024 : (int)(t * 1024 + 0.5f)];
}

typedef struct { float x, y, w, h; } SRC;           /* part of the picture */
typedef struct { int x, y, w, h; } DST;
static void blit_alpha(PAINT* P, const IMG* im, SRC src, DST to, DST clip, int rad, float op);
static void blit(PAINT* P, const IMG* im, SRC src, DST to, DST clip, int rad, float op)
{
    if (to.w <= 0 || to.h <= 0 || src.w <= 0 || src.h <= 0) return;
    if (im->alpha) { blit_alpha(P, im, src, to, clip, rad, op); return; }
    int x1 = maxi(maxi(to.x, P->l), clip.x), x2 = mini(mini(to.x + to.w, P->r), clip.x + clip.w), y1 = maxi(maxi(to.y, P->t), clip.y), y2 = mini(mini(to.y + to.h, P->b), clip.y + clip.h);
    const u32* s = (const u32*)im->px; float kx = src.w / (float)to.w, ky = src.h / (float)to.h; int a = (int)(op * 255 + 0.5f), W = im->w - 1, H = im->h - 1;
    int nx = mini(4, maxi(1, (int)(kx + 0.5f))), ny = mini(4, maxi(1, (int)(ky + 0.5f))), smooth = nx == 1 && ny == 1 && (kx != 1 || ky != 1) && !g_pixel;
    rad = rlim(rad, clip.w, clip.h);
    if (g_pixel) nx = ny = 1;
    for (int j = y1; j < y2; ++j) for (int i = x1; i < x2; ++i)
    {
        u32 c, *d = P->px + j * P->stride + i;
        if (smooth)
        {
            float fx = src.x + ((float)(i - to.x) + 0.5f) * kx - 0.5f, fy = src.y + ((float)(j - to.y) + 0.5f) * ky - 0.5f;
            if (fx < 0) fx = 0;
            if (fy < 0) fy = 0;
            int ix = mini((int)fx, W), iy = mini((int)fy, H), jx = mini(ix + 1, W), jy = mini(iy + 1, H), ax = mini(255, (int)((fx - (float)ix) * 256)), ay = mini(255, (int)((fy - (float)iy) * 256));
            const u32 *r0 = s + iy * im->w, *r1 = s + jy * im->w;
            c = mix(mix(r0[ix], r0[jx], ax), mix(r1[ix], r1[jx], ax), ay);
        }
        else
        {
            u32 r = 0, g = 0, b = 0, n = (u32)(nx * ny);
            for (int v = 0; v < ny; ++v) for (int u = 0; u < nx; ++u)
            {
                int ix = (int)(src.x + ((float)(i - to.x) + ((float)u + 0.5f) / (float)nx) * kx), iy = (int)(src.y + ((float)(j - to.y) + ((float)v + 0.5f) / (float)ny) * ky);
                c = s[maxi(0, mini(iy, H)) * im->w + maxi(0, mini(ix, W))];
                r += c >> 16 & 255; g += c >> 8 & 255; b += c & 255;
            }
            c = r / n << 16 | g / n << 8 | b / n;
        }
        *d = mix(*d, c, rad ? a * round_cov(i - clip.x, j - clip.y, clip.w, clip.h, rad) / 255 : a);
    }
}

static void blit_alpha(PAINT* P, const IMG* im, SRC src, DST to, DST clip, int rad, float op)
{
    int x1 = maxi(maxi(to.x, P->l), clip.x), x2 = mini(mini(to.x + to.w, P->r), clip.x + clip.w), y1 = maxi(maxi(to.y, P->t), clip.y), y2 = mini(mini(to.y + to.h, P->b), clip.y + clip.h);
    const u32* s = (const u32*)im->px; float kx = src.w / (float)to.w, ky = src.h / (float)to.h; int W = im->w, H = im->h, nx = mini(4, maxi(1, (int)(kx + 0.5f))), ny = mini(4, maxi(1, (int)(ky + 0.5f))), same = kx == 1 && ky == 1;
    rad = rlim(rad, clip.w, clip.h);
    if (g_pixel) nx = ny = 1;
    for (int j = y1; j < y2; ++j) for (int i = x1; i < x2; ++i)
    {
        u32 v, *d = P->px + j * P->stride + i;
        if (same) { int ix = (int)src.x + i - to.x, iy = (int)src.y + j - to.y; v = ix >= 0 && iy >= 0 && ix < W && iy < H ? s[iy * W + ix] : 0; }
        else if (nx * ny == 1 && !g_pixel)
        {
            float fx = src.x + ((float)(i - to.x) + 0.5f) * kx + 0.5f, fy = src.y + ((float)(j - to.y) + 0.5f) * ky + 0.5f; int ix = (int)fx - 1, iy = (int)fy - 1; u32 tx = (u32)((fx - (float)(int)fx) * 256), ty = (u32)((fy - (float)(int)fy) * 256);
            int a = maxi(0, mini(ix, W - 1)), b = maxi(0, mini(ix + 1, W - 1)), c = maxi(0, mini(iy, H - 1)) * W, e = maxi(0, mini(iy + 1, H - 1)) * W;
            v = lerp4(lerp4(s[c + a], s[c + b], tx), lerp4(s[e + a], s[e + b], tx), ty);
        }
        else
        {
            u32 q[4] = {0, 0, 0, 0}, n = (u32)(nx * ny);
            for (int y = 0; y < ny; ++y) for (int x = 0; x < nx; ++x)
            {
                int ix = (int)(src.x + ((float)(i - to.x) + ((float)x + 0.5f) / (float)nx) * kx), iy = (int)(src.y + ((float)(j - to.y) + ((float)y + 0.5f) / (float)ny) * ky);
                u32 c = s[maxi(0, mini(iy, H - 1)) * W + maxi(0, mini(ix, W - 1))];
                for (int k = 0; k < 4; ++k) q[k] += c >> (k * 8) & 255;
            }
            v = q[0] / n | q[1] / n << 8 | q[2] / n << 16 | q[3] / n << 24;
        }
        int cov = rad ? round_cov(i - clip.x, j - clip.y, clip.w, clip.h, rad) : 255;
        if (cov < 255 || op < 0.999f) v = lerp4(0, v, (u32)((float)cov * op * 256 / 255));
        u32 a = v >> 24;
        if (a) *d = 0xFF000000 | ((v & 0xFFFFFF) + ((((*d & 0xFF00FF) * (255 - a) + 0x800080 >> 8) & 0xFF00FF) | (((*d & 0xFF00) * (255 - a) + 0x8000 >> 8) & 0xFF00)));
    }
}
/* One piece of a gradient into the box "to", cut off by the rounded box "clip" */
static void fill_grad(PAINT* P, const GR* g, DST to, DST clip, int rad, float op)
{
    int x1 = maxi(maxi(to.x, P->l), clip.x), x2 = mini(mini(to.x + to.w, P->r), clip.x + clip.w), y1 = maxi(maxi(to.y, P->t), clip.y), y2 = mini(mini(to.y + to.h, P->b), clip.y + clip.h), a = 0, flat = !g->kind && g->dx == 0; u32 c = 0;
    rad = rlim(rad, clip.w, clip.h);
    for (int j = y1; j < y2; ++j) for (int i = x1; i < x2; ++i)
    {
        if (!flat || i == x1) { c = grad_px(g, (float)(i - to.x) + 0.5f, (float)(j - to.y) + 0.5f); a = (int)((float)(c >> 24) * op + 0.5f); }
        if (!a) continue;
        u32* d = P->px + j * P->stride + i; *d = mix(*d, c, rad ? a * round_cov(i - clip.x, j - clip.y, clip.w, clip.h, rad) / 255 : a);
    }
}
static u32* grad_pic(const GR* g, int w, int h)        /* as a picture with premultiplied colours */
{
    u32* o = (u32*)malloc((unsigned)w * (unsigned)h * 4U);
    for (int j = 0; o && j < h; ++j) for (int i = 0; i < w; ++i)
    {
        u32 c = grad_px(g, (float)i + 0.5f, (float)j + 0.5f), a = c >> 24;
        o[j * w + i] = a << 24 | (((c & 0xFF00FF) * a + 0x800080) >> 8 & 0xFF00FF) | (((c & 0xFF00) * a + 0x8000) >> 8 & 0xFF00);
        if (a == 255) o[j * w + i] = c;
    }
    return o;
}
static int floor_(float v) { int i = (int)v; return (float)i > v ? i - 1 : i; }
/* The box of a layer: 1 border, 2 padding, 3 content */
static DST box_part(DST b, const NODE* n, int part)
{
    if (part >= 2) { b.x += n->bd[3]; b.y += n->bd[0]; b.w -= n->bd[1] + n->bd[3]; b.h -= n->bd[0] + n->bd[2]; }
    if (part >= 3) { b.x += n->pd[3]; b.y += n->pd[0]; b.w -= n->pd[1] + n->pd[3]; b.h -= n->pd[0] + n->pd[2]; }
    return b;
}
static int part_rad(const NODE* n, int rad, int part) { for (int i = 0, m = 0; i < 4 && part >= 2; ++i) if (n->bd[i] + (part > 2 ? n->pd[i] : 0) > m) { rad -= n->bd[i] + (part > 2 ? n->pd[i] : 0) - m; m = n->bd[i] + (part > 2 ? n->pd[i] : 0); } return maxi(0, rad); }
static void paint_bg(PAINT* P, const BGL* l, const NODE* n, DST box, const DST* area, int rad, float op)
{
    WL_PAGE* p = P->p; const IMG* im = l->img ? &p->img[l->img - 1] : 0; IMG tmp; GR* g = 0;
    DST o = box_part(box, n, l->orig ? l->orig : 2), c = area ? *area : box_part(box, n, l->clip == 4 ? 1 : l->clip);
    float w, h, x, y, sx, sy, W = (float)o.w, H = (float)o.h; int all = 0, ox = 0, oy = 0;
    if (c.w <= 0 || c.h <= 0 || o.w <= 0 || o.h <= 0 || (!l->grad && (!im || im->state != 2)) || (im && (im->w < 1 || im->h < 1))) return;
    rad = rad ? part_rad(n, rad, l->clip) : 0;
    if (l->grad)
    {
        w = l->w.set ? l->w.v + l->w.p * W / 100 : W; h = l->h.set ? l->h.v + l->h.p * H / 100 : H;
    }
    else
    {
        float iw = (float)im->w * p->zoom, ih = (float)im->h * p->zoom, kx = W / iw, ky = H / ih, k = l->fit == 1 ? (kx > ky ? kx : ky) : l->fit == 2 ? (kx < ky ? kx : ky) : 1;
        w = iw * k; h = ih * k;
        if (!l->fit && l->w.set) { w = l->w.v + l->w.p * W / 100; h = w * ih / iw; }
        if (!l->fit && l->h.set) { h = l->h.v + l->h.p * H / 100; if (!l->w.set) w = h * iw / ih; }
    }
    if (l->rx == 2 && w > 0) { float k = (float)maxi(1, (int)(W / w + 0.5f)), q = W / k; if (!l->h.set && l->ry != 2 && im) h = h * q / w; w = q; }
    if (l->ry == 2 && h > 0) { float k = (float)maxi(1, (int)(H / h + 0.5f)), q = H / k; if (!l->w.set && l->rx != 2 && im) w = w * q / h; h = q; }
    if (w < 0.5f || h < 0.5f) return;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (l->rx < 2) w = (float)(int)(w + 0.5f);
    if (l->ry < 2) h = (float)(int)(h + 0.5f);
    x = (float)o.x + l->px.v + l->px.p * (W - w) / 100; y = (float)o.y + l->py.v + l->py.p * (H - h) / 100; sx = w; sy = h;
    ox = l->rx != 1; oy = l->ry != 1;
    if (l->rx == 2) x = (float)o.x;
    if (l->ry == 2) y = (float)o.y;
    if (l->rx == 3) { int k = (int)(W / w + 0.001f); if (k > 1) { sx = w + (W - w * (float)k) / (float)(k - 1); x = (float)o.x; } else ox = 0; }
    if (l->ry == 3) { int k = (int)(H / h + 0.001f); if (k > 1) { sy = h + (H - h * (float)k) / (float)(k - 1); y = (float)o.y; } else oy = 0; }
    int L = maxi(P->l, c.x), T = maxi(P->t, c.y), R = mini(P->r, c.x + c.w), B = mini(P->b, c.y + c.h);
    if (L >= R || T >= B) return;
    int i0 = ox ? floor_(((float)L - x) / sx) : 0, i1 = ox ? floor_(((float)R - x) / sx) : 0, j0 = oy ? floor_(((float)T - y) / sy) : 0, j1 = oy ? floor_(((float)B - y) / sy) : 0;
    if ((long long)(i1 - i0 + 1) * (j1 - j0 + 1) > 300000) return;
    if (l->grad)
    {
        int tw = maxi(1, (int)(w + 0.5f)), th = maxi(1, (int)(h + 0.5f));
        if (!(g = (GR*)malloc(sizeof(GR)))) return;
        grad_for(g, l->grad, tw, th);
        if ((i1 - i0 + 1) * (j1 - j0 + 1) > 6 && tw * th <= 90000) { memset(&tmp, 0, sizeof(tmp)); tmp.px = (u8*)grad_pic(g, tw, th); tmp.w = tw; tmp.h = th; tmp.alpha = 1; im = &tmp; all = tmp.px != 0; if (!all) im = 0; }
    }
    int keep = g_pixel; g_pixel = n->st->pixel;
    for (int j = j0; j <= j1; ++j) for (int i = i0; i <= i1; ++i)
    {
        DST d; float a = x + (float)i * sx, b = y + (float)j * sy;
        d.x = floor_(a + 0.5f); d.y = floor_(b + 0.5f); d.w = maxi(1, floor_(a + w + 0.5f) - d.x); d.h = maxi(1, floor_(b + h + 0.5f) - d.y);
        if (im) { SRC s = {0, 0, (float)im->w, (float)im->h}; blit(P, im, s, d, c, rad, op); }
        else fill_grad(P, g, d, c, rad, op);
    }
    g_pixel = keep;
    if (all) free(tmp.px);
    if (g) free(g);
}
/* Draws layers on their own; the colours of the result are premultiplied. x, y, w, h: part of the screen */
static u32* bg_pixels(PAINT* P, const BGL* l, int one, const NODE* n, DST box, int x, int y, int w, int h, float op, int rad)
{
    u32* k = (u32*)malloc((unsigned)w * (unsigned)h * 8U);
    if (!k) return 0;
    for (int i = 0; i < w * h; ++i) { k[i] = 0xFF000000; k[w * h + i] = 0xFFFFFFFF; }
    box.x -= x; box.y -= y;
    for (int pass = 0; pass < 2; ++pass)
    {
        PAINT Q = *P; const BGL* s[12]; int m = 0; Q.px = k + pass * w * h; Q.w = Q.stride = Q.r = w; Q.h = Q.b = h; Q.l = Q.t = 0;
        for (const BGL* q = l; q && m < 12; q = one ? 0 : q->next) s[m++] = q;
        while (m--) paint_bg(&Q, s[m], n, box, 0, rad, op);
    }
    for (int i = 0; i < w * h; ++i)
    {
        int a = 255 - ((int)(k[w * h + i] >> 8 & 255) - (int)(k[i] >> 8 & 255)), mx = maxi(maxi((int)(k[i] >> 16 & 255), (int)(k[i] >> 8 & 255)), (int)(k[i] & 255));
        k[i] = (k[i] & 0xFFFFFF) | (u32)maxi(mx, maxi(0, mini(255, a))) << 24;
    }
    return k;
}
static u32 blend1(int mode, u32 d, u32 s, u32 a);
static void paint_bgs(PAINT* P, const BGL* l, const NODE* n, DST box, const DST* area, int rad, float op)
{
    if (!l) return;
    paint_bgs(P, l->next, n, box, area, rad, op);
    int L = maxi(P->l, box.x), T = maxi(P->t, box.y), w = mini(P->r, box.x + box.w) - L, h = mini(P->b, box.y + box.h) - T; u32* k;
    if (!l->blend || area || w <= 0 || h <= 0 || !(k = bg_pixels(P, l, 1, n, box, L, T, w, h, op, rad))) { paint_bg(P, l, n, box, area, rad, op); return; }
    for (int j = 0; j < h; ++j) for (int i = 0; i < w; ++i) { u32 v = k[j * w + i], *d = P->px + (T + j) * P->stride + L + i; if (v >> 24) *d = blend1(l->blend, *d, v, v >> 24); }
    free(k);
}
/* border-image: the picture is cut into nine parts. Returns 0 if there is none */
static int border_picture(PAINT* P, const NODE* n, int x, int y)
{
    const STYLE* s = n->st; const BGL* l = s->bil; IMG tmp; const IMG* im; const int* b = n->bd; float c[4] = {100, 100, 100, 100}; int pc[4] = {1, 1, 1, 1}, k = 0, fillin = 0; const char* v = s->bislice;
    if (!l || n->w < 1 || n->h < 1 || n->w > 4000 || n->h > 4000) return 0;
    if (l->grad)
    {
        GR* g = (GR*)malloc(sizeof(GR));
        if (!g) return 0;
        grad_for(g, l->grad, n->w, n->h); memset(&tmp, 0, sizeof(tmp)); tmp.px = (u8*)grad_pic(g, n->w, n->h); tmp.w = n->w; tmp.h = n->h; tmp.alpha = 1; im = &tmp; free(g);
        if (!tmp.px) return 0;
    }
    else { im = l->img ? &P->p->img[l->img - 1] : 0; if (!im || im->state != 2) return 0; }
    while (v && *v)
    {
        if (is_digit(*v) && k < 4) { c[k] = css_num(&v); pc[k] = *v == '%'; if (*v == '%') ++v; ++k; }
        else { if (starts(v, "fill")) { fillin = 1; v += 3; } ++v; }
    }
    if (k == 1) { c[1] = c[0]; pc[1] = pc[0]; }
    if (k && k < 3) { c[2] = c[0]; pc[2] = pc[0]; }
    if (k && k < 4) { c[3] = c[1]; pc[3] = pc[1]; }
    float W = (float)im->w, H = (float)im->h, sx[4], sy[4]; int dx[4] = {x, x + b[3], x + n->w - b[1], x + n->w}, dy[4] = {y, y + b[0], y + n->h - b[2], y + n->h};
    for (int i = 0; i < 4; ++i) { float m = i & 1 ? W : H; if (pc[i]) c[i] = c[i] * m / 100; if (c[i] > m) c[i] = m; }
    sx[0] = 0; sx[1] = c[3]; sx[2] = W - c[1]; sx[3] = W; sy[0] = 0; sy[1] = c[0]; sy[2] = H - c[2]; sy[3] = H;
    int rep = s->birep && (find_i(s->birep, "round") || find_i(s->birep, "repeat"));
    for (int j = 0; j < 3; ++j) for (int i = 0; i < 3; ++i)
    {
        SRC q = {sx[i], sy[j], sx[i + 1] - sx[i], sy[j + 1] - sy[j]}; DST d = {dx[i], dy[j], dx[i + 1] - dx[i], dy[j + 1] - dy[j]}; int m = 1, across = j != 1;
        if ((i == 1 && j == 1 && !fillin) || d.w <= 0 || d.h <= 0) continue;
        if (rep && (i == 1) != (j == 1) && q.w > 0 && q.h > 0) { float z = across ? q.w * (float)d.h / q.h : q.h * (float)d.w / q.w; m = z > 0.5f ? maxi(1, mini(4000, (int)((float)(across ? d.w : d.h) / z + 0.5f))) : 1; }
        for (int t = 0; t < m; ++t)
        {
            DST e = d;
            if (across) { e.x = d.x + d.w * t / m; e.w = d.x + d.w * (t + 1) / m - e.x; } else { e.y = d.y + d.h * t / m; e.h = d.y + d.h * (t + 1) / m - e.y; }
            blit(P, im, q, e, e, 0, s->opac);
        }
    }
    if (l->grad) free(tmp.px);
    return 1;
}

/* ============================================================ text */
static void draw_shape(PAINT* P, int kind, int x, int y, int fs, u32 col, float op)
{
    int s = maxi(4, fs * 3 / 8), cx = x + fs * 3 / 8, cy = y + fs / 2, dot = maxi(2, fs / 7), t = maxi(1, s / 4);
    if (kind == SH_DISC) { fill(P, cx - s / 2, cy - s / 2, s, s, col, s, op); return; }
    if (kind == SH_DOT) { fill(P, x + fs / 7, cy - dot / 2, dot, dot, col, dot, op); return; }
    if (kind == SH_SQUARE) { fill(P, cx - s / 2, cy - s / 2, s, s, col, 0, op); return; }
    if (kind == SH_DOTS) { for (int i = 0; i < 3; ++i) fill(P, x + fs / 8 + i * fs / 4, y + fs * 13 / 16 - maxi(1, fs / 9), maxi(1, fs / 9), maxi(1, fs / 9), col, 0, op); return; }
    for (int dy = -s; dy <= s; ++dy) for (int dx = -s; dx <= s; ++dx)
    {
        int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy, on = 0, e;
        switch (kind)
        {
            case SH_RIGHT: on = dx + s / 2 >= 0 && dx + s / 2 + ay <= s; break;
            case SH_LEFT: on = s / 2 - dx >= 0 && s / 2 - dx + ay <= s; break;
            case SH_DOWN: on = dy + s / 2 >= 0 && dy + s / 2 + ax <= s; break;
            case SH_UP: on = s / 2 - dy >= 0 && s / 2 - dy + ax <= s; break;
            case SH_CHECK: e = dx < -s / 4 ? dy - (dx + s / 4) : dy + (dx + s / 4); on = e >= s / 2 && e <= s / 2 + t && ax <= s; break;
            case SH_STAR: on = ax * 2 + ay <= s || ay * 2 + ax <= s || (dy <= 0 && ay <= s / 3 && ax + ay <= s); break;
            case SH_CROSS: on = ax - ay <= t && ay - ax <= t && ax <= s * 3 / 4; break;
            case SH_RING: e = dx * dx + dy * dy; on = e <= s * s * 4 / 9 && e >= (s * 2 / 3 - 1) * (s * 2 / 3 - 1); break;
        }
        if (on) fill(P, cx + dx, cy + dy, 1, 1, col, 0, op);
    }
}
/* y: top of the text box. Returns how far the next character is */
static float draw_char(PAINT* P, int cp, int prev, float x, int y, const STYLE* s, u32 col, float op)
{
    float adv = char_adv(cp, prev, s); int a = (int)((float)(col >> 24) * op + 0.5f), base = y + base_px(s), fs = (int)s->fs;
    if (cp == ' ' || adv == 0 || s->fs < 1 || y - fs >= P->b || y + 2 * fs + 2 < P->t || a < 1) return adv;
    PICK k = *pick(cp, s);
    if (k.how == 3) return adv;
    if (k.how == 2) { draw_shape(P, shape_of(cp), (int)(x + 0.5f), y, maxi(1, (int)(s->fs + 0.5f)), col, op); return adv; }
    /* the kerning belongs to the left of the letter */
    float at = x + adv - (k.adv * s->fs + s->lspace) + 4096; int px = (int)(at * 4 + 0.5f), sub = px & 3;
    const GLY* g = gly_of(&k, cp, s->fs, sub, col);
    px = (px >> 2) - 4096;
    if (!g)
    {
        if (k.how || plain_char(cp) == ' ') return adv;
        /* Not in the fonts: an outline keeps the shape of the text */
        int w = maxi(3, (int)adv - 2), h = maxi(3, fs * 3 / 4), t = y + fs / 8; u32 c = (col & 0xFFFFFF) | 0x60000000;
        fill(P, px + 1, t, w, 1, c, 0, op); fill(P, px + 1, t + h, w, 1, c, 0, op); fill(P, px + 1, t, 1, h, c, 0, op); fill(P, px + w, t, 1, h, c, 0, op);
        return adv;
    }
    int x0 = px + g->x, y0 = base + g->y, A = (int)(op * 256 + 0.5f);
    for (int j = maxi(0, P->t - y0); j < g->h && y0 + j < P->b; ++j)
    {
        u32* d = P->px + (y0 + j) * P->stride + x0; int i0 = maxi(0, P->l - x0), i1 = mini(g->w, P->r - x0);
        if (g->color)
        {
            const u32* q = (const u32*)g->px + j * g->w;
            for (int i = i0; i < i1; ++i) if (q[i] >> 24)
            {
                u32 v = q[i]; int r = 255 - (int)(v >> 24) * A / 256; u32 o = d[i];
                #define CH(k) ((((v >> k & 255) * (u32)A >> 8) + (o >> k & 255) * (u32)r / 255) << k)
                d[i] = CH(0) | CH(8) | CH(16) | CH(24);
                #undef CH
            }
        }
        else { const u8* q = g->px + j * g->w; for (int i = i0; i < i1; ++i) if (q[i]) d[i] = mix(d[i], col, a * gly_cov(q[i], col) / 255); }
    }
    return adv;
}
/* limit: right edge at which the text ends in dots, 0 = none. more: dots in any case */
static void draw_words(PAINT* P, const char* t, int n, float x, int y, const STYLE* s, u32 col, float op, int limit, int more)
{
    if (s->tscol >> 24 && op > 0)
    {
        STYLE q = *s; int b = s->tsb, k = b > 12 ? 4 : b > 5 ? 3 : b > 0 ? 2 : 0; q.tscol = 0;
        if (!k) draw_words(P, t, n, x + (float)s->tsx, y + s->tsy, &q, s->tscol, op, limit ? limit + s->tsx : 0, more);
        else for (int j = -k; j <= k; j += k) for (int i = -k; i <= k; i += k) draw_words(P, t, n, x + (float)(s->tsx + i * b / 8), y + s->tsy + j * b / 8, &q, s->tscol, op * 0.16f, limit ? limit + s->tsx : 0, more);
    }
    float fx = x, dots = limit ? char_width(0x2026, s) : 0; int prev = ' ', whole = !limit || (!more && text_w(t, n, s) <= (float)limit - x + 0.6f);
    for (int i = 0; i < n; )
    {
        int c; i += text_next(t + i, n - i, s, prev, &c);
        if (!whole && fx + char_adv(c, prev, s) > (float)limit - dots) { draw_char(P, 0x2026, 0, fx, y, s, col, op); return; }
        fx += draw_char(P, c, prev, fx, y, s, col, op); prev = c;
    }
    if (more) draw_char(P, 0x2026, 0, fx, y, s, col, op);
}
static void draw_text(PAINT* P, const char* t, int n, int x, int y, const STYLE* s, u32 col, float op, int limit) { draw_words(P, t, n, (float)x, y, s, col, op, limit, 0); }
static int draw_local(PAINT* P, const char* t, int x, int y, const STYLE* s, int pass)
{
    float fx = (float)x;
    while (*t) { int c; t += local_next(t, &c); fx += draw_char(P, pass ? 0x2022 : c, 0, fx, y, s, s->color, s->opac); }
    return (int)(fx + 0.5f);
}
static int same_text(const char* a, const char* b, int n) { while (n && low((u8)*a) == low((u8)*b)) { ++a; ++b; --n; } return !n; }

/* ============================================================ boxes */
/* Borders of a box with round corners: what lies between the outer and the inner shape */
static void round_borders(PAINT* P, const NODE* n, int x, int y, int rad)
{
    const STYLE* s = n->st; const int* b = n->bd; int w = n->w, h = n->h, r = rlim(rad, w, h), iw = w - b[1] - b[3], ih = h - b[0] - b[2], m = maxi(maxi(b[0], b[1]), maxi(b[2], b[3])); const CR* keep = rad ? g_cr : 0; CR in;
    int even = b[0] == b[1] && b[1] == b[2] && b[2] == b[3], dbl = even && b[0] > 2 && s->bs[0] == 5; float ow = keep ? keep->base - (float)r : 0;
    memset(&in, 0, sizeof(in)); in.base = (float)r;
    for (int i = 0; i < 4; ++i)
    {
        float X = keep ? (keep->x[i] > 0 ? keep->x[i] - ow : 0) : (float)r, Y = keep ? (keep->y[i] > 0 ? keep->y[i] - ow : 0) : (float)r;
        in.x[i] = X - (float)b[i == 0 || i == 3 ? 3 : 1]; in.y[i] = Y - (float)b[i < 2 ? 0 : 2];
        if (in.x[i] <= 0 || in.y[i] <= 0) in.x[i] = in.y[i] = 0;
    }
    m = maxi(m, r) + 1;
    for (int j = maxi(y, P->t); j < mini(y + h, P->b); ++j) for (int i = maxi(x, P->l); i < mini(x + w, P->r); ++i)
    {
        int ix = i - x, iy = j - y, k, e = 0; float best = 1e9f;
        if (iy >= m && iy < h - m && ix >= b[3] && ix < w - b[1]) { i = maxi(i, x + w - b[1] - 1); continue; }
        k = round_cov(ix, iy, w, h, r);
        if (!k) continue;
        if (dbl) { int q = b[0] / 3; if (ix >= q && iy >= q && ix < w - q && iy < h - q) k = maxi(0, k - round_cov(ix - q, iy - q, w - 2 * q, h - 2 * q, r - q)); q = b[0] - q; if (ix >= q && iy >= q && ix < w - q && iy < h - q) k += round_cov(ix - q, iy - q, w - 2 * q, h - 2 * q, maxi(0, r - q)); }
        if (ix >= b[3] && iy >= b[0] && ix < w - b[1] && iy < h - b[2]) { g_cr = &in; k -= round_cov(ix - b[3], iy - b[0], iw, ih, r); g_cr = keep; }
        if (k <= 0) continue;
        int far[4] = {iy, w - 1 - ix, h - 1 - iy, ix};
        for (int z = 0; z < 4; ++z) if (b[z]) { float v = ((float)far[z] + 0.5f) / (float)b[z]; if (v < best) { best = v; e = z; } }
        if (s->bs[e] == 3 || s->bs[e] == 4) { int dash = s->bs[e] == 3 ? maxi(3, b[e] * 2) : b[e], at = e == 0 || e == 2 ? ix : iy; if (at / dash & 1) continue; }
        u32* d = P->px + j * P->stride + i; *d = mix(*d, s->bc[e], (int)((float)(s->bc[e] >> 24) * s->opac) * mini(255, k) / 255);
    }
}
/* Dark colours look raised only if the light sides are really lighter */
static u32 lighter(u32 c) { return (c & 0xFFFFFF) == 0x767676 ? (c & 0xFF000000) | 0xCACACA : (c & 0xFFFFFF) == 0 ? (c & 0xFF000000) | 0xA8A8A8 : c; }
static u32 darker(u32 c)
{
    int m = maxi(maxi((int)(c >> 16 & 255), (int)(c >> 8 & 255)), (int)(c & 255)); float k = m > 84 ? ((float)m - 84.15f) / (float)m : 0;
    if (m < 85) return c + 0x545454;
    return (c & 0xFF000000) | (u32)((float)(c >> 16 & 255) * k + 0.5f) << 16 | (u32)((float)(c >> 8 & 255) * k + 0.5f) << 8 | (u32)((float)(c & 255) * k + 0.5f);
}
static void paint_borders(PAINT* P, NODE* n, int x, int y, int rad)
{
    STYLE* s = n->st; const int* b = n->bd; int w = n->w, h = n->h;
    if (!(b[0] | b[1] | b[2] | b[3])) return;
    if (s->bil && border_picture(P, n, x, y)) return;
    if (s->bs[0] > 5 || s->bs[1] > 5 || s->bs[2] > 5 || s->bs[3] > 5)      /* the ones that look raised or sunk in */
    {
        NODE t = *n; STYLE z = *s; int two = 0; t.st = &z; z.bil = 0;
        for (int i = 0; i < 4; ++i) two |= s->bs[i] == 6 || s->bs[i] == 7;
        for (int k = 0; k <= two; ++k)
        {
            for (int i = 0; i < 4; ++i)
            {
                int v = s->bs[i], sunk = v == 6 ? !k : v == 7 ? k : v == 8;
                t.bd[i] = !two ? n->bd[i] : k ? n->bd[i] - n->bd[i] / 2 : n->bd[i] / 2; z.bw[i] = (float)t.bd[i];
                if (v > 5) { z.bs[i] = 2; z.bc[i] = sunk == (i == 0 || i == 3) ? darker(s->bc[i]) : lighter(s->bc[i]); }
            }
            if (k) { x += n->bd[3] / 2; y += n->bd[0] / 2; t.w -= n->bd[3] / 2 + n->bd[1] / 2; t.h -= n->bd[0] / 2 + n->bd[2] / 2; rad = rad > 0 ? maxi(1, rad - n->bd[0] / 2) : 0; }
            paint_borders(P, &t, x, y, rad);
        }
        return;
    }
    if (rad > 0) { round_borders(P, n, x, y, rad); return; }
    int solid = w == b[1] + b[3] && h == b[0] + b[2] && w > 2 && h > 2;     /* nothing but borders: triangles */
    if (!solid)         /* where two sides meet in different or transparent colours */
    {
        int mix_ = 0, plain = 1; u32 c0 = 0;
        for (int e = 0; e < 4; ++e) if (b[e]) { if (!c0) c0 = s->bc[e] | 1; mix_ |= (s->bc[e] | 1) != c0 || s->bc[e] >> 24 < 255; plain &= s->bs[e] == 2; }
        if (mix_ && plain && (b[0] || b[2]) && (b[1] || b[3])) { round_borders(P, n, x, y, 0); return; }
    }
    const PAINT* Full = P; PAINT In;
    for (int e = 0; e < 4; ++e)
    {
        P = (PAINT*)Full;
        if ((e == 1 || e == 3) && s->bc[e] >> 24 < 255) { In = *P; P = &In; if (s->bs[0] > 1) P->t = maxi(P->t, y + b[0]); if (s->bs[2] > 1) P->b = mini(P->b, y + n->h - b[2]); }    /* corners only once */
        int across = e == 0 || e == 2, bx = e == 1 ? x + w - b[1] : x, by = e == 2 ? y + h - b[2] : y, bw = across ? w : b[e], bh = across ? b[e] : h, len = across ? bw : bh;
        if (!b[e] || !(s->bc[e] >> 24)) continue;
        if (solid)
            for (int j = 0; j < bh; ++j)
            {
                if (across) { int o = e == 0 ? j : bh - 1 - j; fill(P, x + b[3] * o / bh, by + j, w - (b[3] + b[1]) * o / bh, 1, s->bc[e], 0, s->opac); }
                else { int o = j < b[0] ? bw * j / b[0] : b[2] ? bw * (bh - j) / b[2] : bw; fill(P, e == 3 ? bx : bx + bw - o, by + j, o, 1, s->bc[e], 0, s->opac); }
            }
        else if (s->bs[e] == 5 && b[e] > 2)
        {
            int q = (b[e] + 1) / 3;
            fill(P, bx, by, across ? bw : q, across ? q : bh, s->bc[e], 0, s->opac);
            fill(P, across ? bx : bx + bw - q, across ? by + bh - q : by, across ? bw : q, across ? q : bh, s->bc[e], 0, s->opac);
        }
        else if (s->bs[e] == 3 || s->bs[e] == 4)
        {
            /* whole dashes at both ends; the gaps take what is left */
            float dash = (float)(s->bs[e] == 4 ? b[e] : b[e] >= 3 ? b[e] * 2 : b[e] * 3), gap = (float)(s->bs[e] == 4 || b[e] >= 3 ? b[e] : b[e] * 2), L = (float)len, g1, g2; int k = maxi(1, (int)((L + gap) / (dash + gap)));
            g1 = k > 1 ? (L - (float)k * dash) / (float)(k - 1) : 1e9f; g2 = (L - (float)(k + 1) * dash) / (float)k;
            if (g2 > 0 && fabs_(g1 - gap) >= fabs_(g2 - gap)) { gap = g2; ++k; } else gap = k > 1 ? g1 : 0;
            if (L <= dash) { k = 1; dash = L; }
            for (int i = 0; i < k; ++i)
            {
                int z = (int)((float)i * (dash + gap) + 0.5f), d = (int)((float)i * (dash + gap) + dash + 0.5f) - z;
                fill(P, across ? bx + z : bx, across ? by : by + z, across ? d : bw, across ? bh : d, s->bc[e], s->bs[e] == 4 && b[e] > 2 ? b[e] : 0, s->opac);
            }
        }
        else fill(P, bx, by, bw, bh, s->bc[e], 0, s->opac);
    }
}
/* How deep a point is inside a rounded rectangle; negative outside */
static float round_dist(float x, float y, float w, float h, float r)
{
    float dx = x < r ? r - x : x > w - r ? x - (w - r) : 0, dy = y < r ? r - y : y > h - r ? y - (h - r) : 0;
    if (dx > 0 && dy > 0 && r > 0) return r - sqrt_(dx * dx + dy * dy);
    float a = x < w - x ? x : w - x, b = y < h - y ? y : h - y;
    if (a >= 0 && b >= 0) return a < b ? a : b;
    a = a < 0 ? a : 0; b = b < 0 ? b : 0;
    return -sqrt_(a * a + b * b);
}
static void paint_shadow(PAINT* P, const SHADOW* s, int x, int y, int w, int h, int rad, float op)
{
    int in = s->inset, sp = in ? -s->spread : s->spread, bx = x + s->x - sp, by = y + s->y - sp, bw = w + 2 * sp, bh = h + 2 * sp, b = s->blur, e = in ? 0 : b, a = (int)((float)(s->col >> 24) * op), r = rlim(rad, w, h); const float base = (float)(rad + sp);
    float soft = b > 0 ? (float)b : 1, R = (float)maxi(0, mini(rad ? rad + sp : 0, mini(bw, bh) / 2)) + (in ? 0 : (float)b * 0.4f);
    if (bw <= 0 || bh <= 0) { if (!in) return; bw = maxi(bw, 0); bh = maxi(bh, 0); }
    if (R > (float)mini(bw, bh) / 2) R = (float)mini(bw, bh) / 2;
    int x1 = maxi(P->l, in ? x : bx - e), x2 = mini(P->r, in ? x + w : bx + bw + e), y1 = maxi(P->t, in ? y : by - e), y2 = mini(P->b, in ? y + h : by + bh + e);
    for (int j = y1; j < y2; ++j) for (int i = x1; i < x2; ++i)
    {
        int c = i >= x && i < x + w && j >= y && j < y + h ? (r ? round_cov(i - x, j - y, w, h, r) : 255) : 0;
        if (!in) c = 255 - c;
        if (!c) { if (!in && !r) i = x + w - 1; continue; }
        if (g_cr) { int o = (2 * (i - x) >= w ? 1 : 0) ^ (2 * (j - y) >= h ? 3 : 0); R = g_cr->x[o] <= 0 ? 0 : g_cr->x[o] - g_cr->base + base; if (R < 0) R = 0; if (!in) R += (float)b * 0.4f; if (R > (float)mini(bw, bh) / 2) R = (float)mini(bw, bh) / 2; }
        float t = round_dist((float)(i - bx) + 0.5f, (float)(j - by) + 0.5f, (float)bw, (float)bh, R) / soft * (b ? 0.9f : 1) + 0.5f;
        t = t <= 0 ? 0 : t >= 1 ? 1 : t * t * (3 - 2 * t);
        if (in) t = 1 - t;
        if (t > 0.003f) { u32* d = P->px + j * P->stride + i; *d = mix(*d, s->col, (int)((float)(a * c / 255) * t + 0.5f)); }
    }
}
/* The track of a progress bar or slider: the first part of it has a colour */
static void bar_line(PAINT* P, int x, int y, int w, int h, int on, u32 col, float op)
{
    PAINT Q = *P;
    for (int i = 0; i < 2; ++i)
    {
        u32 c = i ? 0xFFEFEFEF : col; Q = *P;
        if (i) Q.l = maxi(P->l, x + on); else Q.r = mini(P->r, x + on);
        fill(&Q, x, y, w, h, mix(c, 0xFF767676, 128) | 0xFF000000, h, op); fill(&Q, x + 1, y + 1, w - 2, h - 2, c, h, op);
    }
}
static void paint_bar(PAINT* P, NODE* n, int x, int y)
{
    const char *v = attr_of(n, "value"), *m = attr_of(n, "max"), *l = attr_of(n, "min"); float a = v ? css_num(&v) : 0, b = m ? css_num(&m) : 1, c = l ? css_num(&l) : 0, k = b > c ? (a - c) / (b - c) : 0;
    int h = maxi(1, n->h / 2), t = y + (n->h - h) / 2, on = attr_of(n, "value") ? (int)((float)n->w * (k < 0 ? 0 : k > 1 ? 1 : k) + 0.5f) : n->w / 3; u32 col = n->st->accent ? n->st->accent : 0xFF0075FF;
    if (tag_is(n, "meter"))         /* green where it is good, else yellow or red */
    {
        const char *lo = attr_of(n, "low"), *hi = attr_of(n, "high"), *op = attr_of(n, "optimum"); float L = lo ? css_num(&lo) : c, H = hi ? css_num(&hi) : b, O = op ? css_num(&op) : (b + c) / 2;
        int za = a < L ? 0 : a > H ? 2 : 1, zo = O < L ? 0 : O > H ? 2 : 1, d = za > zo ? za - zo : zo - za;
        col = d == 0 ? 0xFF107C10 : d == 1 ? 0xFFFFB900 : 0xFFD83B01;
    }
    bar_line(P, x, t, n->w, h, on, col, n->st->opac);
}
/* A line of a style: 2 solid 3 dashed 4 dotted 5 double 6 wavy (across only) */
static void style_line(PAINT* P, int x, int y, int w, int h, int across, int kind, u32 col, float op)
{
    int t = across ? h : w, len = across ? w : h;
    if (kind == 3 || kind == 4)
    {
        int d = kind == 4 ? t : t >= 3 ? t * 2 : t * 3, gap = kind == 4 ? t : t >= 3 ? t : t * 2;
        for (int i = 0; i < len; i += d + gap) fill(P, across ? x + i : x, across ? y : y + i, across ? mini(d, len - i) : t, across ? t : mini(d, len - i), col, kind == 4 && t > 2 ? t : 0, op);
    }
    else if (kind == 5 && !across && t >= 3) { fill(P, x, y, t / 3, len, col, 0, op); fill(P, x + t - t / 3, y, t / 3, len, col, 0, op); }
    else if (kind == 5 && across) { fill(P, x, y, len, t, col, 0, op); fill(P, x, y + t + 1, len, t, col, 0, op); }
    else if (kind == 6)
    {
        float th = (float)t, amp = 0.2887f * (0.5f + (float)(int)(3 * th + 1)), wave = (float)(1 + 2 * (int)(2 * th + 1)), mid = (float)y + th + 0.7f;
        for (int i = maxi(0, P->l - x); i < len && x + i < P->r; ++i)
        {
            float a = ((float)i + 0.5f) * 6.2831853f / wave, v = mid - sin_(a) * amp, k = cos_(a) * amp * 6.2831853f / wave, half = th / 2 * sqrt_(1 + k * k);
            for (int j = (int)(v - half); j <= (int)(v + half) + 1; ++j)
            {
                float lo = v - half > (float)j ? v - half : (float)j, hi = v + half < (float)j + 1 ? v + half : (float)j + 1;
                if (hi > lo) fill(P, x + i, j, 1, 1, col, 0, op * (hi - lo));
            }
        }
    }
    else fill(P, x, y, w, h, col, 0, op);
}
static void paint_mark(PAINT* P, int kind, int x, int y, int k, u32 col, float op);
static void paint_box(PAINT* P, NODE* n, int x, int y)
{
    if ((n->capt | n->capb) || n->coln < 0)     /* captions and the upper half of a legend lie outside of the border */
    {
        NODE t = *n; NODE* g = n->first;
        t.capt = t.capb = 0; t.coln = 0; t.h -= n->capt + n->capb; y += n->capt;
        while (g && !(g->tag && !skip_node(g) && tag_is(g, "legend"))) g = g->next;
        if (n->coln >= 0 || !g) { paint_box(P, &t, x, y); return; }
        PAINT Q = *P; Q.r = mini(P->r, x + g->x); paint_box(&Q, &t, x, y);
        Q = *P; Q.l = maxi(P->l, x + g->x + g->w); paint_box(&Q, &t, x, y);
        Q = *P; Q.l = maxi(P->l, x + g->x); Q.r = mini(P->r, x + g->x + g->w); STYLE z = *n->st; t.st = &z; z.bc[0] = 0; paint_box(&Q, &t, x, y);
        return;
    }
    STYLE* s = n->st; WL_PAGE* p = P->p; CR cr; int w = n->w, h = n->h, rad = corner_box(s, w, h, &cr);
    if (s->hidden || w <= 0 || h <= 0 || y - 80 > P->b || y + h + 80 < P->t) return;
    if (n->synth == 1 && s->mark) { paint_mark(P, s->mark, x, y, w, s->color, s->opac); return; }
    g_cr = rad && !cr.same ? &cr : 0;
    DST box = {x, y, w, h}, all, cut = box_part(box, n, s->bgclip);
    for (int i = s->nsh - 1; i >= 0; --i) if (!s->sh[i].inset) paint_shadow(P, &s->sh[i], x, y, w, h, rad, s->opac);
    if (s->back) backdrop(P, n, x, y, rad);
    if (n != p->root && !(n == p->body && !(p->root->st->bg >> 24))) { if (s->bgclip != 4) fill(P, cut.x, cut.y, cut.w, cut.h, s->bg, rad ? part_rad(n, rad, s->bgclip) : 0, s->opac); }
    if (s->bgclip == 4) { paint_borders(P, n, x, y, rad); g_cr = 0; return; }       /* seen through the letters only */
    if (s->bgl && (n == p->root || (n == p->body && !p->root->st->bgl && !(p->root->st->bg >> 24))))        /* goes over the whole window, starting at the box of the page */
    {
        NODE t; STYLE z = *s; memset(&t, 0, sizeof(t)); t.st = &z; box.x = -P->sx; box.y = -P->sy; box.w = maxi(p->root->w, 1); box.h = maxi(p->root->h, 1); all.x = box.x; all.y = box.y; all.w = maxi(p->width, box.w); all.h = maxi(maxi(p->viewH, p->height), box.h);
        paint_bgs(P, s->bgl, &t, box, &all, 0, s->opac);
    }
    else if (s->bgl) paint_bgs(P, s->bgl, n, box, 0, rad, s->opac);
    for (int i = s->nsh - 1; i >= 0; --i) if (s->sh[i].inset) paint_shadow(P, &s->sh[i], x, y, w, h, rad, s->opac);
    if (in_list(n->tag, "progress meter") && !n->synth) paint_bar(P, n, x, y);
    paint_borders(P, n, x, y, rad);
    if (s->crw > 0 && s->crs > 1) for (int i = 1; i < n->coln; ++i) { int cw = maxi(1, (int)s->crw); style_line(P, x + n->bd[3] + n->pd[3] + i * n->colw - (n->colw - (w - n->bd[1] - n->bd[3] - n->pd[1] - n->pd[3] - (maxi(1, (w - n->bd[1] - n->bd[3] - n->pd[1] - n->pd[3] + n->colw / 2) / n->colw) - 1) * n->colw)) / 2 - cw / 2, y + n->bd[0] + n->pd[0], cw, n->colh, 0, s->crs, s->crc, s->opac); }
    if (s->ow > 0 && s->outs > 1)
    {
        NODE q = *n; STYLE z = *s; int o = (int)(s->ooff + s->ow); q.st = &z; q.w = w + 2 * o; q.h = h + 2 * o; z.bil = 0;
        for (int i = 0; i < 4; ++i) { q.bd[i] = (int)s->ow; z.bc[i] = s->ocol; z.bs[i] = s->outs; }
        paint_borders(P, &q, x - o, y - o, rad ? rad + o : 0);
    }
    g_cr = 0;
}

/* ---- text controls: positions are byte offsets into the value */
static int local_part(const char* t, int n, const STYLE* s, int pass)
{
    float w = 0;
    for (int i = 0; t[i] && i < n; ) { int c; i += local_next(t + i, &c); w += char_width(pass ? 0x2022 : c, s); }
    return (int)(w + 0.99f);
}
/* A long value is moved to the left so that the caret can be seen */
static int line_shift(const CTL* c, const STYLE* s, int cw) { return maxi(0, local_part(c->val, c->caret, s, c->kind == C_PASS) - cw + 4); }
static void area_at(const CTL* c, const STYLE* s, int cw, int pos, int* x, int* y)
{
    float fx = 0; int yy = 0;
    for (int i = 0; c->val[i] && i < pos; )
    {
        int u; i += local_next(c->val + i, &u);
        if (u == '\n' || fx + char_width(u, s) > (float)cw) { fx = 0; yy += (int)line_h(s); }
        if (u >= ' ') fx += char_width(u, s);
    }
    *x = (int)fx; *y = yy;
}

static void paint_control(PAINT* P, NODE* n, int x, int y, int cx, int cy, int cw, int ch)
{
    WL_PAGE* p = P->p; STYLE* s = n->st; CTL* c = &p->ctl[n->ctl - 1]; PAINT Q = *P;
    int fs = (int)(s->fs + 0.5f), ty = cy + (ch - fs) / 2, focus = p->focus == n->ctl - 1, end = cx, w = n->w, h = n->h; const u32 blue = c->disabled ? 0xFFD1D1D1 : s->accent ? s->accent : 0xFF0075FF;
    Q.l = maxi(P->l, cx); Q.r = mini(P->r, cx + cw); Q.t = maxi(P->t, y); Q.b = mini(P->b, y + h);
    if (focus && !s->outs) { fill(P, x - 1, y - 1, w + 2, 2, blue, 0, 1); fill(P, x - 1, y + h - 1, w + 2, 2, blue, 0, 1); fill(P, x - 1, y, 2, h, blue, 0, 1); fill(P, x + w - 1, y, 2, h, blue, 0, 1); }
    switch (c->kind)
    {
        case C_RANGE:
        {
            const char* v = c->val; int lo = num_attr(n, "min", 0), hi = maxi(lo + 1, num_attr(n, "max", 100)), k = maxi(0, mini(w - 16, (int)((css_num(&v) - (float)lo) * (float)(w - 16) / (float)(hi - lo))));
            if (!s->noapp) bar_line(P, x, y + h / 2 - 4, w, 8, k + 8, blue, s->opac);
            fill(P, x + k, y + h / 2 - 8, 16, 16, blue, 8, s->opac);
            return;
        }
        case C_COLOR: { u32 col = 0xFF000000; CX q = {p, s, 0}; color_of(&q, c->val, &col); fill(P, x + 4, y + 4, w - 8, h - 8, col, 0, s->opac); return; }
        case C_CHECK: if (c->on && !s->noapp) { fill(P, x, y, w, h, blue, 3, s->opac); draw_shape(P, SH_CHECK, x + w / 2 - 4, y + h / 2 - 7, 13, 0xFFFFFFFF, s->opac); } return;
        case C_RADIO: if (c->on && !s->noapp) fill(P, x + w / 4, y + h / 4, w - w / 4 * 2, h - h / 4 * 2, blue, w, s->opac); return;
        case C_SUBMIT: case C_BUTTON: case C_RESET:
            if (c->kind == C_BUTTON && attr_of(n, "type") && ieq(attr_of(n, "type"), "file"))
            {
                static const char pick[] = "파일 선택", no[] = "선택된 파일 없음"; int bw = (int)text_w(pick, sizeof(pick) - 1, s) + 16, bh = mini(ch, fs + 9), by = cy + (ch - bh) / 2;
                fill(&Q, cx, by, bw, bh, 0xFF767676, 3, s->opac); fill(&Q, cx + 1, by + 1, bw - 2, bh - 2, 0xFFEFEFEF, 2, s->opac);
                draw_text(&Q, pick, sizeof(pick) - 1, cx + 8, ty, s, 0xFF000000, s->opac, 0); draw_text(&Q, no, sizeof(no) - 1, cx + bw + 4, ty, s, s->color, s->opac, 0);
                return;
            }
            draw_local(&Q, c->val, s->align ? cx + maxi(0, (cw - local_px(c->val, s, 0)) / 2) : cx, ty, s, 0); return;
        case C_SELECT:
        {
            const char* t = option_text(option_at(n, c->sel));
            if (list_rows(n) && !s->noapp)
            {
                NODE *o, *last = 0; int lh = (int)line_h(s) + 2, yy = cy;
                for (int i = 0; yy < cy + ch && (o = option_at(n, i)); ++i, yy += lh)
                {
                    int in = tag_is(o->parent, "optgroup") ? 20 : 0;
                    if (in && o->parent != last) { STYLE z = *s; const char* g = attr_of(o->parent, "label"); last = o->parent; z.wght = 700; z.font = 0; if (g) draw_text(&Q, g, slen(g), cx + 2, yy + 1, &z, s->color, s->opac, 0); yy += lh; }
                    if (option_on(p, o) || i == c->sel) fill(&Q, cx, yy, cw, lh, 0xFFCECECE, 0, s->opac);
                    t = option_text(o); while (is_sp((u8)*t)) ++t;
                    draw_text(&Q, t, slen(t), cx + 2 + in, yy + 1, s, s->color, s->opac, 0);
                }
                return;
            }
            while (is_sp((u8)*t)) ++t;
            if (!s->noapp)
            {
                for (int i = 0; i < 5; ++i) for (int k = -1; k < 2; k += 2) fill(P, cx + cw - 10 + k * (4 - i) + (k < 0 ? -1 : 0), cy + ch / 2 - 2 + i, 2, 1, s->color, 0, s->opac);
                Q.r = mini(Q.r, cx + cw - 17); cx += 4;
            }
            draw_text(&Q, t, slen(t), cx, ty, s, s->color, s->opac, 0);
            return;
        }
        case C_AREA:
        {
            int cy2 = 0, x2 = 0; area_at(c, s, cw, c->caret, &x2, &cy2);
            int lh = (int)line_h(s), up = focus ? maxi(0, cy2 + lh - ch) : 0, i = 0, yy = cy - up, lo = mini(c->caret, c->mark), hi = maxi(c->caret, c->mark); float fx = (float)cx;
            Q.t = maxi(Q.t, cy - 1); Q.b = mini(Q.b, cy + ch + 2);
            while (c->val[i])
            {
                int u, at = i; i += local_next(c->val + i, &u);
                if (u == '\n' || fx + char_width(u, s) > (float)(cx + cw)) { fx = (float)cx; yy += lh; }
                if (u < ' ') continue;
                if (focus && at >= lo && at < hi) fill(&Q, (int)fx, yy - 1, (int)char_width(u, s) + 1, fs + 2, 0xFFB4D5FE, 0, 1);
                fx += draw_char(&Q, u, 0, fx, yy, s, s->color, s->opac);
            }
            end = cx + x2; ty = cy + cy2 - up;
            break;
        }
        default:
        {
            int x0 = cx - (focus ? line_shift(c, s, cw) : 0), lo = mini(c->caret, c->mark), hi = maxi(c->caret, c->mark);
            if (focus && hi > lo) { int a = local_part(c->val, lo, s, c->kind == C_PASS); fill(&Q, x0 + a, ty - 1, local_part(c->val, hi, s, c->kind == C_PASS) - a, fs + 2, 0xFFB4D5FE, 0, 1); }
            draw_local(&Q, c->val, x0, ty, s, c->kind == C_PASS);
            end = x0 + local_part(c->val, c->caret, s, c->kind == C_PASS);
        }
    }
    const char* ph = attr_of(n, "placeholder");
    if (!c->val[0] && !focus && ph) draw_text(&Q, ph, slen(ph), cx, ty, s, n->phc, s->opac, 0);
    if (focus && P->caret && c->kind <= C_AREA) fill(&Q, mini(end, cx + cw - 1), ty - 1, 1, fs + 2, 0xFF111111, 0, 1);
}
static u32 bg_behind(WL_PAGE* p, NODE* n) { for (; n; n = n->parent) if (n->st && n->st->bg >> 24 > 200) return n->st->bg; return p->pageBg; }

static void paint_replaced(PAINT* P, NODE* n, int x, int y)
{
    WL_PAGE* p = P->p; STYLE* s = n->st; int cx = x + n->bd[3] + n->pd[3], cy = y + n->bd[0] + n->pd[0], cw = n->w - edge_w(n), ch = n->h - edge_h(n);
    if (s->hidden || y > P->b || y + n->h < P->t || cw <= 0 || ch <= 0) return;
    if (n->frm && paint_frame(P, n, cx, cy, cw, ch)) return;
    if (tag_is(n, "svg") && n->text && (n->svg || p->nimg < MAXIMG))
    {
        IMG* im;        /* kept in an image slot until its size or colour changes */
        if (!n->svg) { im = &p->img[p->nimg]; memset(im, 0, sizeof(*im)); im->url = ""; n->svg = n->img = ++p->nimg; }
        im = &p->img[n->svg - 1]; n->img = n->svg;
        u32 sig = 5381;
        for (const char* q = n->text; *q; ++q) sig = sig * 33 ^ (u8)*q;
        if (cw <= 2000 && ch <= 2000 && (!im->px || im->w != cw || im->h != ch || im->tint != s->color || im->sig != sig))
        {
            int w = cw, h = ch; u32* px = svg_draw(p, n->text, slen(n->text), &w, &h, s->color);
            if (im->px) free(im->px);
            im->px = (u8*)px; im->state = px ? 2 : 3; im->w = w; im->h = h; im->tint = s->color; im->sig = sig; im->alpha = 1;
        }
    }
    IMG* im = n->img ? &p->img[n->img - 1] : 0;
    if (im && im->state == 2)
    {
        float iw = (float)im->w, ih = (float)im->h, w = (float)cw, h = (float)ch; SRC a = {0, 0, iw, ih}; DST box = {cx, cy, cw, ch}, to = box;
        CR cr; int rad = corner_box(s, cw, ch, &cr), fit = s->fit; LEN ox = {1, 0, 50}, oy = {1, 0, 50}; CX q = {p, s, 0}; float X, Y;
        if (s->opos) bg_place(&q, s->opos, s->opos + slen(s->opos), &ox, &oy);
        if (fit == 4) fit = iw * p->zoom <= w && ih * p->zoom <= h ? 3 : 2;
        g_cr = rad && !cr.same ? &cr : 0; g_pixel = s->pixel;
        if (fit == 3) { to.w = (int)(iw * p->zoom + 0.5f); to.h = (int)(ih * p->zoom + 0.5f); }
        if (fit == 1) { if (iw * h > ih * w) { a.w = ih * w / h; X = ox.p * (iw - a.w) / 100 - ox.v * ih / h; a.x = X < 0 ? 0 : X > iw - a.w ? iw - a.w : X; } else { a.h = iw * h / w; Y = oy.p * (ih - a.h) / 100 - oy.v * iw / w; a.y = Y < 0 ? 0 : Y > ih - a.h ? ih - a.h : Y; } }
        if (fit == 2) { if (iw * h > ih * w) to.h = (int)(ih * w / iw + 0.5f); else to.w = (int)(iw * h / ih + 0.5f); }
        if (fit >= 2) { to.x += (int)(ox.v + ox.p * (float)(cw - to.w) / 100); to.y += (int)(oy.v + oy.p * (float)(ch - to.h) / 100); }
        blit(P, im, a, to, box, rad, s->opac); g_cr = 0; g_pixel = 0;
        if (in_list(n->tag, "video iframe") && embed_link(p, n) && cw > 60 && ch > 60) { fill(P, cx + cw / 2 - 26, cy + ch / 2 - 26, 52, 52, 0xC0202020, 26, 1); draw_shape(P, SH_RIGHT, cx + cw / 2 - 16, cy + ch / 2 - 21, 42, 0xFFFFFFFF, 1); }
        return;
    }
    if (n->ctl) { paint_control(P, n, x, y, cx, cy, cw, ch); return; }
    if (im && im->state < 2) { CR cr; int rad = corner_box(s, n->w, n->h, &cr); g_cr = rad && !cr.same ? &cr : 0; fill(P, x, y, n->w, n->h, 0x18808080, rad, s->opac); g_cr = 0; return; }
    const char* t = tag_is(n, "img") ? attr_of(n, "alt") : tag_is(n, "video") ? "Video (click to play)" : tag_is(n, "iframe") ? embed_link(p, n) ? "Embedded page (click to open)" : 0 : tag_is(n, "audio") ? "Audio" : 0;
    PAINT Q = *P; Q.l = maxi(P->l, cx); Q.r = mini(P->r, cx + cw);
    if (t && cw > 10) draw_text(&Q, t, slen(t), cx + 2, cy + maxi(0, mini((ch - (int)s->fs) / 2, 40)), s, s->color, s->opac, 0);
}

/* Backgrounds of the inline elements around a piece of text */
static void inline_boxes(PAINT* P, FRAG* f, NODE* q, NODE* blk, int x, int y)
{
    if (!q || q == blk || disp_of(q) != D_INLINE) return;
    inline_boxes(P, f, q->parent, blk, x, y);
    STYLE* s = q->st;
    if (!(s->bg >> 24) && !s->bgl && !(q->bd[0] | q->bd[1] | q->bd[2] | q->bd[3])) return;
    NODE *a = f->node, *b = f->node; int ex = maxi(1, (int)(s->fs * 0.1f));
    while (a != q && !a->prev) a = a->parent;
    while (b != q && !b->next) b = b->parent;
    int l = a == q && f->s == f->node->text ? q->pd[3] + q->bd[3] : 0, r = b == q && !f->s[f->n] ? q->pd[1] + q->bd[1] : 0, u = q->pd[0] + q->bd[0] + ex;
    NODE t = *q; STYLE ts = *s;
    ts.disp = D_BLOCK; t.st = &ts; t.w = f->w + l + r; t.h = f->h + u + q->pd[2] + q->bd[2] + ex;
    paint_box(P, &t, x - l, y - u);
}
/* Letters in the colours of the background behind them */
static void draw_grad_text(PAINT* P, const FRAG* f, const NODE* g, int x, int y, const STYLE* s)
{
    const BGL* l = g->st->bgl; float fx = (float)x + f->fx; DST b = {g->ax - P->sx, g->ay - P->sy, g->w, g->h}; GR* q = 0;
    while (l && !l->grad) l = l->next;
    if (disp_of(g) == D_INLINE) { b.x = x; b.y = y; b.w = f->w; b.h = f->h; }
    if (l && (q = (GR*)malloc(sizeof(GR))))
    {
        int w = l->w.set ? maxi(1, len_at(l->w, b.w)) : b.w, h = l->h.set ? maxi(1, len_at(l->h, b.h)) : b.h;
        b.x += (int)(l->px.v + l->px.p * (float)(b.w - w) / 100); b.y += (int)(l->py.v + l->py.p * (float)(b.h - h) / 100); grad_for(q, l->grad, maxi(1, w), maxi(1, h));
    }
    int down = q && !q->kind && fabs_(q->dy) > fabs_(q->dx) * 1.5f;
    for (int i = 0, prev = ' '; i < f->n; )
    {
        int c; i += text_next(f->s + i, f->n - i, s, prev, &c);
        float w = char_width(c, s), adv = 0; int from = down ? y - 2 : (int)fx - 1, to = down ? y + f->h + 2 : (int)(fx + w) + 2, step = 3;
        if (!q) adv = draw_char(P, c, prev, fx, y, s, g->st->bg, s->opac);
        else for (int k = from; k < to; k += step)      /* slice by slice, each in its own colour */
        {
            PAINT Q = *P; float X = down ? fx + w / 2 : (float)k + (float)step / 2, Y = down ? (float)k + (float)step / 2 : (float)y + s->fs / 2;
            if (down) { Q.t = maxi(Q.t, k); Q.b = mini(Q.b, k + step); } else { Q.l = maxi(Q.l, k); Q.r = mini(Q.r, k + step); }
            adv = draw_char(&Q, c, prev, fx, y, s, grad_px(q, X - (float)b.x, Y - (float)b.y), s->opac);
        }
        fx += adv; prev = c;
    }
    if (q) free(q);
}
static void paint_frags(PAINT* P, NODE* n, int bx, int by)
{
    WL_PAGE* p = P->p; int right = n->st->ellipsis && n->st->ovf ? bx + n->w - n->bd[1] - n->pd[1] : 0;
    for (FRAG* f = n->frag; f; f = f->next)
    {
        if (f->node->tag || !f->n) continue;
        const STYLE* s = f->node->parent->st; STYLE js; int x = bx + f->x, y = by + f->y, w = right ? mini(f->w, right - x) : f->w, th = maxi(1, (int)(s->fs / 16));
        if (s->hidden || y > P->b + 10 || y + f->h + 10 < P->t) continue;
        if (f->sp > 0) { js = *s; js.wspace += f->sp; s = &js; }
        inline_boxes(P, f, f->node->parent, n, x, y);
        for (int i = 0; p->hlLen && i + p->hlLen <= f->n; ++i)
            if (same_text(f->s + i, p->hl, p->hlLen)) fill(P, x + text_px(f->s, i, s), y - 1, text_px(f->s + i, p->hlLen, s), f->h + 3, 0xFFFFE066, 0, 1);
        if (f->node->sb > f->node->sa && !f->node->synth)
        {
            int off = (int)(f->s - f->node->text), a = maxi(0, f->node->sa - off), b = mini(f->n, f->node->sb - off);
            if (b > a) fill(P, x + text_px(f->s, a, s), y - 1, text_px(f->s + a, b - a, s) + 1, f->h + 3, 0xFFB4D5FE, 0, 1);
        }
        const NODE* gt = f->node->parent;
        while (gt && gt->st->bgclip != 4 && gt != n->parent) gt = gt->parent;
        if (gt && gt->st->bgclip == 4 && (gt->st->bgl || gt->st->bg >> 24) && s->color >> 24 < 128) draw_grad_text(P, f, gt, x, y, s);
        else if (f->dots) draw_words(P, f->s, f->n, (float)x + f->fx, y, s, s->color, s->opac, bx + n->w - n->bd[1] - n->pd[1], 1);
        else draw_words(P, f->s, f->n, (float)x + f->fx, y, s, s->color, s->opac, right && x + f->w > right + 1 ? right : 0, 0);
        if (f->hyph) draw_words(P, "-", 1, (float)x + f->fx + f->fw, y, s, s->color, s->opac, 0, 0);
        if (s->deco)
        {
            u32 dc = s->dcolset ? s->dcol : s->color; int k = s->dstyle, dt = s->dthick > 0 ? maxi(1, (int)(s->dthick + 0.5f)) : th, lw = f->hyph ? w + (int)char_width('-', s) : w;
            if (s->deco & 1) style_line(P, x, y + base_px(s) + (s->uofs ? (int)(s->uoff + 0.5f) : maxi(1, (int)(s->fs / 9 + 0.5f))), lw, dt, 1, k, dc, s->opac);
            if (s->deco & 4) style_line(P, x, y + base_px(s) - (int)(s->fs * TXT_ASC + 0.5f) - dt / 2, lw, dt, 1, k, dc, s->opac);
            if (s->deco & 2) style_line(P, x, y + base_px(s) - (int)(s->fs * 0.28f + 0.5f) - (dt - th) / 2, lw, dt, 1, k, dc, s->opac);
        }
    }
}
/* A disc, circle, square or the triangle of <details> */
static void paint_mark(PAINT* P, int kind, int x, int y, int k, u32 col, float op)
{
    if (kind == 1) fill(P, x, y, k, k, col, k, op);
    else if (kind == 4) fill(P, x, y, k, k, col, 0, op);
    else if (kind == 3) { NODE t; STYLE z; memset(&t, 0, sizeof(t)); memset(&z, 0, sizeof(z)); t.st = &z; t.w = t.h = k; z.opac = op; for (int i = 0; i < 4; ++i) { t.bd[i] = 1; z.bw[i] = 1; z.bs[i] = 2; z.bc[i] = col; } round_borders(P, &t, x, y, k); }
    else for (int j = 0; j < k; ++j) for (int i = 0; i < k; ++i)
    {
        int c = 0;
        for (int v = 0; v < 16; ++v)
        {
            float a = ((float)i + (float)(v & 3) * 0.25f + 0.125f) / (float)k, d = ((float)j + (float)(v >> 2) * 0.25f + 0.125f) / (float)k, m;
            if (kind == L_SHUT) { m = a; a = d; d = m; }
            c += d > 0.07f && d < 0.93f && fabs_(a - 0.5f) * 2 < 1 - (d - 0.07f) / 0.86f;
        }
        if (c) fill(P, x + i, y + j, 1, 1, col, 0, op * (float)c / 16);
    }
}
static void paint_marker(PAINT* P, NODE* n, int x, int y)
{
    STYLE *s = n->st, *t = s->mk ? s->mk : s; int fs = (int)s->fs, ty = y + (n->base >= 0 ? n->base - base_px(s) : 0), as = (int)(s->fs * 0.93f + 0.5f), k = maxi(2, (as * 2 / 3 + 1) / 2);
    if (!s->lstyle || s->hidden) return;
    if (s->mark >= L_OPEN) { k = (int)(s->fs * 0.66f); paint_mark(P, s->mark, x - fs, ty + (fs - k) / 2, k, t->color, s->opac); return; }
    if (s->mark) { paint_mark(P, s->mark, x - 8 * fs / 16 - k - 1, ty + base_px(s) - as + 3 * (as - as * 2 / 3) / 2, k, t->color, s->opac); return; }
    if (s->lstr) draw_words(P, s->lstr, slen(s->lstr), (float)x - text_w(s->lstr, slen(s->lstr), t), ty, t, t->color, s->opac, 0, 0);
}

/* ============================================================ order of painting */
static int positioned(const NODE* n) { return n->st->pos != P_STATIC || n->st->zset || layered(n->st); }
typedef struct { NODE* n; int z; } ZED;
static void zcollect(NODE* n, ZED* z, int* k, int cap)
{
    for (NODE* q = n->first; q; q = q->next)
    {
        if (!q->tag || skip_node(q)) continue;
        if (!positioned(q)) { zcollect(q, z, k, cap); continue; }
        if (*k >= cap) continue;
        int zi = q->st->zset ? q->st->z : 0, j = (*k)++;
        for (; j && z[j - 1].z > zi; --j) z[j] = z[j - 1];
        z[j].n = q; z[j].z = zi;
    }
}
static void set_clip(PAINT* P, const PAINT* full, const NODE* n)
{
    const NODE* f = P->free;        /* inside a group only its own clips count */
    P->l = f && n->cl == f->cl ? full->l : maxi(full->l, n->cl - P->sx); P->r = f && n->cr == f->cr ? full->r : mini(full->r, n->cr - P->sx);
    P->t = f && n->ct == f->ct ? full->t : maxi(full->t, n->ct - P->sy); P->b = f && n->cb == f->cb ? full->b : mini(full->b, n->cb - P->sy);
}
/* A box with round corners that cuts its content off: the four corners are kept and put back */
typedef struct { u32* px; int x, y, w, h, rx, ry, r, l, t, rr, b; CR cr; } CORNERS;
static int corners_save(PAINT* P, const PAINT* full, const NODE* n, CORNERS* c)
{
    c->px = 0;
    if (!n->first || !clips(P->p, n) || n->st->hidden) return 0;
    int r = corner_box(n->st, n->w, n->h, &c->cr), X = 0, Y = 0;
    if (r < 3) return 0;
    PAINT q = *P; set_clip(&q, full, n);
    c->x = n->ax - P->sx + n->bd[3]; c->y = n->ay - P->sy + n->bd[0]; c->w = n->w - n->bd[1] - n->bd[3]; c->h = n->h - n->bd[0] - n->bd[2];
    c->r = r = r - maxi(n->bd[0], n->bd[3]); c->l = q.l; c->t = q.t; c->rr = q.r; c->b = q.b;
    for (int i = 0; i < 4; ++i) { X = maxi(X, (int)(c->cr.x[i] + 0.99f)); Y = maxi(Y, (int)(c->cr.y[i] + 0.99f)); }
    c->rx = mini(2 * X, c->w); c->ry = mini(2 * Y, c->h);       /* size of the part that is kept */
    if (c->y > q.b || c->y + c->h < q.t || r < 2 || c->rx < 1 || c->ry < 1 || !(c->px = (u32*)malloc((unsigned)(c->rx * c->ry) * 4U))) return 0;
    for (int j = 0; j < c->ry; ++j) for (int i = 0; i < c->rx; ++i)
    {
        X = c->x + (i < c->rx / 2 ? i : c->w - c->rx + i); Y = c->y + (j < c->ry / 2 ? j : c->h - c->ry + j);
        c->px[j * c->rx + i] = X >= c->l && X < c->rr && Y >= c->t && Y < c->b ? P->px[Y * P->stride + X] : 0;
    }
    return 1;
}
static void corners_back(PAINT* P, CORNERS* c)
{
    g_cr = &c->cr;
    for (int j = 0; j < c->ry; ++j) for (int i = 0; i < c->rx; ++i)
    {
        int ox = i < c->rx / 2 ? i : c->w - c->rx + i, oy = j < c->ry / 2 ? j : c->h - c->ry + j, X = c->x + ox, Y = c->y + oy, k = round_cov(ox, oy, c->w, c->h, c->r);
        if (k < 255 && X >= c->l && X < c->rr && Y >= c->t && Y < c->b) { u32* d = P->px + Y * P->stride + X; *d = mix(c->px[j * c->rx + i], *d, k); }
    }
    g_cr = 0; free(c->px);
}
/* phase 0: backgrounds of blocks; phase 1: floats, text and everything inline */
static void paint_tree(PAINT* P, const PAINT* full, NODE* n, int phase, int root)
{
    if (!n->tag || skip_node(n) || (!root && positioned(n))) return;
    int x = n->ax - P->sx, y = n->ay - P->sy, d = disp_of(n), rep = is_replaced(n), box = d != D_INLINE || rep;
    int whole = !root && (d == D_IBLOCK || d == D_IFLEX || n->st->flt || (rep && is_inline(n)));   /* drawn in one go in phase 1 */
    if (whole && !phase) return;
    if (clips(P->p, n) && (y + n->h < full->t || y > full->b)) return;
    set_clip(P, full, n);
    if (box && (!phase || whole)) paint_box(P, n, x, y);
    CORNERS cn; int round = !rep && corners_save(P, full, n, &cn);
    if (whole && !rep) { for (NODE* q = n->first; q; q = q->next) paint_tree(P, full, q, 0, 0); set_clip(P, full, n); }
    if (phase)
    {
        if (rep) { paint_replaced(P, n, x, y); return; }
        if (d == D_LISTITEM && y < full->b && y + n->h > full->t) paint_marker(P, n, x, y);
        if (n->frag)
        {
            PAINT Q = *P;
            if (clips(P->p, n)) { int l = Q.l + P->sx, t = Q.t + P->sy, r = Q.r + P->sx, b = Q.b + P->sy; clip_inside(n, &l, &t, &r, &b); Q.l = l - P->sx; Q.t = t - P->sy; Q.r = r - P->sx; Q.b = b - P->sy; }
            paint_frags(&Q, n, x, y - n->scy);
        }
    }
    if (!rep) for (NODE* q = n->first; q; q = q->next) paint_tree(P, full, q, phase, 0);
    if (round) corners_back(P, &cn);
    if (phase && n->st->ovf == 2 && n->sch > n->h && n->h > 20 && clips(P->p, n))
    {
        int len = maxi(16, (int)((float)n->h * (float)n->h / (float)n->sch));
        set_clip(P, full, n);
        fill(P, x + n->w - n->bd[1] - 8, y + (int)((float)(n->h - len) * (float)n->scy / (float)(n->sch - n->h)), 6, len, 0x80606060, 3, 1);
    }
}
static void paint_inner(PAINT* P, const PAINT* full, NODE* n, int depth);
static void paint_context(PAINT* P, const PAINT* full, NODE* n, int depth)
{
    int keep = P->sy;
    if (n->st->pos == P_FIXED) P->sy = 0; else P->sy -= sticky_dy(n, P->sy);
    if (!layered(n->st) || !paint_layer(P, full, n, depth)) paint_inner(P, full, n, depth);
    P->sy = keep;
}
/* A child of the group n that is drawn later still loses its corners to the round boxes around it */
static void paint_kid(PAINT* P, const PAINT* full, NODE* q, NODE* n, int depth)
{
    CORNERS c; int on = 0; const NODE* a = q->parent;
    if (q->st->pos != P_FIXED) for (; a && !on; a = a->parent) { on = corners_save(P, full, a, &c); if (a == n) break; }
    paint_context(P, full, q, depth);
    if (on) corners_back(P, &c);
}
static void paint_inner(PAINT* P, const PAINT* full, NODE* n, int depth)
{
    int cap = 400, k = 0, i = 0;
    ZED* z = depth < 40 ? (ZED*)malloc((unsigned)cap * sizeof(ZED)) : 0;
    if (!z) return;
    zcollect(n, z, &k, cap);
    if (k && z[0].z < 0)            /* children behind the content, but in front of this background */
    {
        set_clip(P, full, n);
        if (disp_of(n) != D_INLINE) paint_box(P, n, n->ax - P->sx, n->ay - P->sy);
        for (; i < k && z[i].z < 0; ++i) paint_kid(P, full, z[i].n, n, depth + 1);
        for (NODE* q = n->first; q; q = q->next) paint_tree(P, full, q, 0, 0);
    }
    else paint_tree(P, full, n, 0, 1);
    paint_tree(P, full, n, 1, 1);
    for (; i < k; ++i) paint_kid(P, full, z[i].n, n, depth + 1);
    free(z);
}

/* ---- open list of a select control */
#define MENU_ROW 22
typedef struct { int x, y, w, h, rows, top; } MENU;
static void menu_rect(WL_PAGE* p, MENU* m)
{
    CTL* c = &p->ctl[p->openSel]; int k = 0;
    while (option_at(c->node, k)) ++k;
    m->rows = mini(12, k); m->top = maxi(0, mini(c->sel - m->rows / 2, k - m->rows));
    m->x = c->node->ax; m->y = c->node->ay + c->node->h; m->w = maxi(c->node->w, 80); m->h = m->rows * MENU_ROW + 4;
}

void wl_paint(WL_PAGE* p, unsigned* px, int w, int h, int stride, int scrollY, int caretOn)
{
    if (!p || !px) return;
    for (int j = 0; j < h; ++j) for (int i = 0; i < w; ++i) px[j * stride + i] = p->pageBg;
    if (p->dirty || skip_node(p->root)) return;
    PAINT full = {p, px, w, h, stride, scrollY, 0, 0, w, h, caretOn}, P = full;
    paint_context(&P, &full, p->root, 0);
    if (p->openSel < 0) return;
    MENU m; menu_rect(p, &m); P = full;
    CTL* c = &p->ctl[p->openSel]; STYLE s; style_defaults(&s, 0); s.fs = 14;
    if (!is_fixed(c->node)) m.y -= scrollY;
    fill(&P, m.x, m.y, m.w, m.h, 0xFF888888, 0, 1); fill(&P, m.x + 1, m.y + 1, m.w - 2, m.h - 2, 0xFFFFFFFF, 0, 1);
    for (int i = 0; i < m.rows; ++i)
    {
        const char* t = option_text(option_at(c->node, m.top + i));
        while (is_sp((u8)*t)) ++t;
        if (m.top + i == c->sel) fill(&P, m.x + 1, m.y + 2 + i * MENU_ROW, m.w - 2, MENU_ROW, 0xFFDBEAFE, 0, 1);
        draw_text(&P, t, slen(t), m.x + 8, m.y + 6 + i * MENU_ROW, &s, s.color, 1, 0);
    }
}
