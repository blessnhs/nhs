/* web_layout_paint.h - part of web_layout.c: draws the boxes. Colours are 0xAARRGGBB. */

typedef struct { WL_PAGE* p; u32* px; int w, h, stride, sy, l, t, r, b, caret; } PAINT;

static u32 mix(u32 d, u32 s, int a)
{
    if (a >= 255) return s | 0xFF000000;
    u32 rb = ((s & 0xFF00FF) * (u32)a + (d & 0xFF00FF) * (u32)(255 - a) + 0x800080) >> 8 & 0xFF00FF;
    u32 g = ((s & 0xFF00) * (u32)a + (d & 0xFF00) * (u32)(255 - a) + 0x8000) >> 8 & 0xFF00;
    return 0xFF000000 | rb | g;
}
/* Share of a pixel inside a rounded rectangle, 0..255 */
static int round_cov(int x, int y, int w, int h, int r)
{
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
    rad = mini(rad, mini(w, h) / 2);
    int x1 = maxi(x, P->l), x2 = mini(x + w, P->r), y1 = maxi(y, P->t), y2 = mini(y + h, P->b);
    for (int j = y1; j < y2; ++j)
    {
        u32* d = P->px + j * P->stride; int edge = rad && (j - y < rad || j - y >= h - rad);
        for (int i = x1; i < x2; ++i) d[i] = mix(d[i], col, edge ? a * round_cov(i - x, j - y, w, h, rad) / 255 : a);
    }
}
static u32 grad_at(const GRAD* g, float t)
{
    int i = 1; u32 r = 0;
    t *= 100;
    if (t <= g->at[0] || g->n < 2) return g->c[0];
    while (i < g->n && t > g->at[i]) ++i;
    if (i == g->n) return g->c[g->n - 1];
    float d = g->at[i] - g->at[i - 1], k = d > 0 ? (t - g->at[i - 1]) / d : 1;
    for (int s = 0; s < 32; s += 8) { float a = (float)(g->c[i - 1] >> s & 255), b = (float)(g->c[i] >> s & 255); r |= (u32)(a + (b - a) * k + 0.5f) << s; }
    return r;
}
static float sin_deg(int d)
{
    d = (d % 360 + 360) % 360;
    float x = (float)(d % 180), v = 4 * x * (180 - x) / (40500 - x * (180 - x));
    return d >= 180 ? -v : v;
}
static void fill_grad(PAINT* P, int x, int y, int w, int h, const GRAD* g, int rad, float op)
{
    if (w <= 0 || h <= 0) return;
    rad = mini(rad, mini(w, h) / 2);
    int x1 = maxi(x, P->l), x2 = mini(x + w, P->r), y1 = maxi(y, P->t), y2 = mini(y + h, P->b);
    float sx = sin_deg(g->angle), sy = -sin_deg(g->angle + 90), len = (sx < 0 ? -sx : sx) * (float)w + (sy < 0 ? -sy : sy) * (float)h; u32 tab[257];
    if (len < 1) len = 1;
    for (int i = 0; i <= 256; ++i) tab[i] = grad_at(g, (float)i / 256);
    for (int j = y1; j < y2; ++j) for (int i = x1; i < x2; ++i)
    {
        float t, dx = (float)(i - x) + 0.5f - (float)w / 2, dy = (float)(j - y) + 0.5f - (float)h / 2;
        if (g->angle < 0) { float q = 2 * (dx * dx / ((float)w * (float)w) + dy * dy / ((float)h * (float)h)); t = q < 1 ? q * (1.6f - 0.6f * q) : 1; }
        else t = (dx * sx + dy * sy) / len + 0.5f;
        u32 c = tab[maxi(0, mini(256, (int)(t * 256)))]; int a = (int)((float)(c >> 24) * op);
        if (rad) a = a * round_cov(i - x, j - y, w, h, rad) / 255;
        u32* d = P->px + j * P->stride + i; *d = mix(*d, c, a);
    }
}

typedef struct { float x, y, w, h; } SRC;           /* part of the picture */
typedef struct { int x, y, w, h; } DST;
static void blit(PAINT* P, const IMG* im, SRC src, DST to, DST clip, int rad, float op)
{
    if (to.w <= 0 || to.h <= 0 || src.w <= 0 || src.h <= 0) return;
    int x1 = maxi(maxi(to.x, P->l), clip.x), x2 = mini(mini(to.x + to.w, P->r), clip.x + clip.w), y1 = maxi(maxi(to.y, P->t), clip.y), y2 = mini(mini(to.y + to.h, P->b), clip.y + clip.h);
    const u32* s = (const u32*)im->px; float kx = src.w / (float)to.w, ky = src.h / (float)to.h; int a = (int)(op * 255 + 0.5f), W = im->w - 1, H = im->h - 1;
    int nx = mini(4, maxi(1, (int)(kx + 0.5f))), ny = mini(4, maxi(1, (int)(ky + 0.5f))), smooth = nx == 1 && ny == 1 && (kx != 1 || ky != 1);
    rad = mini(rad, mini(clip.w, clip.h) / 2);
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
static float draw_char(PAINT* P, int cp, float x, int y, const STYLE* s, u32 col, float op)
{
    float adv = char_width(cp, s); int fs = maxi(1, (int)(s->fs + 0.5f)), k = shape_of(cp), gx = (int)(x + 0.5f), a = (int)((float)(col >> 24) * op);
    if (adv == 0 || y >= P->b || y + fs + 2 < P->t || plain_char(cp) == ' ') return adv;
    if (k) { draw_shape(P, k, gx, y, fs, col, op); return adv; }
    const GLYPH* g = glyph(cp, fs, s->bold, s->mono);
    if (!g)
    {
        /* Not in the fonts: an outline keeps the shape of the text */
        int w = maxi(3, (int)adv - 2), h = maxi(3, fs * 3 / 4), t = y + fs / 8; u32 c = (col & 0xFFFFFF) | 0x60000000;
        fill(P, gx + 1, t, w, 1, c, 0, op); fill(P, gx + 1, t + h, w, 1, c, 0, op); fill(P, gx + 1, t, 1, h, c, 0, op); fill(P, gx + w, t, 1, h, c, 0, op);
        return adv;
    }
    for (int j = maxi(0, P->t - y); j < g->h && y + j < P->b; ++j)
    {
        u32* d = P->px + (y + j) * P->stride; const u8* q = g->px + j * g->w; int sh = gx + (s->italic ? (g->h - j) / 5 : 0);
        for (int i = maxi(0, P->l - sh); i < g->w && sh + i < P->r; ++i) if (q[i]) d[sh + i] = mix(d[sh + i], col, a * q[i] / 255);
    }
    return adv;
}
/* limit: right edge at which the text ends in dots, 0 = none */
static void draw_text(PAINT* P, const char* t, int n, int x, int y, const STYLE* s, u32 col, float op, int limit)
{
    float fx = (float)x; int prev = ' ';
    for (int i = 0; i < n; )
    {
        int c; i += utf8_next(t + i, n - i, &c);
        if (is_sp(c)) c = ' ';
        if (s->transform == 2) c = low(c);
        else if (c >= 'a' && c <= 'z' && (s->transform == 1 || (s->transform == 3 && prev == ' '))) c -= 32;
        prev = c;
        if (limit && i < n && fx + char_width(c, s) > (float)limit - s->fs * 0.8f) { draw_shape(P, SH_DOTS, (int)fx, y, (int)s->fs, col, op); return; }
        fx += draw_char(P, c, fx, y, s, col, op);
    }
}
static int draw_local(PAINT* P, const char* t, int x, int y, const STYLE* s, int pass)
{
    float fx = (float)x;
    while (*t) { int c; t += local_next(t, &c); fx += draw_char(P, pass ? 0x2022 : c, fx, y, s, s->color, s->opac); }
    return (int)(fx + 0.5f);
}
static int same_text(const char* a, const char* b, int n) { while (n && low((u8)*a) == low((u8)*b)) { ++a; ++b; --n; } return !n; }

/* ============================================================ boxes */
static int radius_px(const NODE* n) { return len_at(n->st->rad, mini(n->w, n->h)); }

static void paint_borders(PAINT* P, NODE* n, int x, int y, int rad)
{
    STYLE* s = n->st; const int* b = n->bd; int w = n->w, h = n->h;
    if (!(b[0] | b[1] | b[2] | b[3])) return;
    if (rad > 0 && b[0] == b[1] && b[1] == b[2] && b[2] == b[3] && s->bc[0] == s->bc[1] && s->bc[1] == s->bc[2] && s->bc[2] == s->bc[3])
    {
        int r = mini(rad, mini(w, h) / 2), t = b[0], m = maxi(t, r), a = (int)((float)(s->bc[0] >> 24) * s->opac);
        for (int j = maxi(y, P->t); j < mini(y + h, P->b); ++j) for (int i = maxi(x, P->l); i < mini(x + w, P->r); ++i)
        {
            int ix = i - x, iy = j - y, inside = ix >= t && iy >= t && ix < w - t && iy < h - t;
            if (inside && iy >= m && iy < h - m) { i = x + w - t - 1; continue; }
            int k = round_cov(ix, iy, w, h, r) - (inside ? round_cov(ix - t, iy - t, w - 2 * t, h - 2 * t, maxi(0, r - t)) : 0);
            if (k > 0) { u32* d = P->px + j * P->stride + i; *d = mix(*d, s->bc[0], a * k / 255); }
        }
        return;
    }
    int solid = w == b[1] + b[3] && h == b[0] + b[2] && w > 2 && h > 2;     /* nothing but borders: triangles */
    for (int e = 0; e < 4; ++e)
    {
        int across = e == 0 || e == 2, bx = e == 1 ? x + w - b[1] : x, by = e == 2 ? y + h - b[2] : y, bw = across ? w : b[e], bh = across ? b[e] : h, len = across ? bw : bh;
        if (!b[e] || !(s->bc[e] >> 24)) continue;
        if (solid)
            for (int j = 0; j < bh; ++j)
            {
                if (across) { int o = e == 0 ? j : bh - 1 - j; fill(P, x + b[3] * o / bh, by + j, w - (b[3] + b[1]) * o / bh, 1, s->bc[e], 0, s->opac); }
                else { int o = j < b[0] ? bw * j / b[0] : b[2] ? bw * (bh - j) / b[2] : bw; fill(P, e == 3 ? bx : bx + bw - o, by + j, o, 1, s->bc[e], 0, s->opac); }
            }
        else if (s->bs[e] >= 3)
        {
            int dash = s->bs[e] == 3 ? 6 : b[e];
            for (int k = 0; k < len; k += dash * 2) fill(P, across ? bx + k : bx, across ? by : by + k, across ? mini(dash, len - k) : bw, across ? bh : mini(dash, len - k), s->bc[e], 0, s->opac);
        }
        else fill(P, bx, by, bw, bh, s->bc[e], 0, s->opac);
    }
}
static void paint_box(PAINT* P, NODE* n, int x, int y)
{
    STYLE* s = n->st; WL_PAGE* p = P->p; int rad = radius_px(n), w = n->w, h = n->h;
    if (s->hidden || w <= 0 || h <= 0 || y - 80 > P->b || y + h + 80 < P->t) return;
    if (s->shcol >> 24)
        for (int k = maxi(1, s->shblur / 6), steps = s->shblur / 2 / k + 1, i = (steps - 1) * k; i >= 0; i -= k)
            fill(P, x - i, y - i + s->shy, w + 2 * i, h + 2 * i, (s->shcol & 0xFFFFFF) | ((s->shcol >> 24) / (u32)steps) << 24, rad + i, s->opac);
    if (n != p->root && !(n == p->body && !(p->root->st->bg >> 24))) fill(P, x, y, w, h, s->bg, rad, s->opac);
    if (s->grad) fill_grad(P, x, y, w, h, s->grad, rad, s->opac);
    if (n->bgi && p->img[n->bgi - 1].state == 2)
    {
        const IMG* im = &p->img[n->bgi - 1]; SRC all = {0, 0, (float)im->w, (float)im->h}; DST box = {x, y, w, h}, to = {x, y, zoomed(p, im->w), zoomed(p, im->h)};
        float kx = (float)w / all.w, ky = (float)h / all.h, k = s->bgfit == 1 ? (kx > ky ? kx : ky) : s->bgfit == 2 ? (kx < ky ? kx : ky) : p->zoom;
        if (s->bgfit == 3) to = box;
        else { to.w = maxi(1, (int)(all.w * k + 0.5f)); to.h = maxi(1, (int)(all.h * k + 0.5f)); if (s->bgpos || s->bgfit) { to.x += (w - to.w) / 2; to.y += (h - to.h) / 2; } }
        if (s->bgrep || s->bgfit) blit(P, im, all, to, box, rad, s->opac);
        else
            for (int j = maxi(0, (P->t - y) / to.h) * to.h; j < h && y + j < P->b; j += to.h)
                for (int i = 0; i < w; i += to.w) { DST d = {x + i, y + j, to.w, to.h}; blit(P, im, all, d, box, 0, s->opac); }
    }
    paint_borders(P, n, x, y, rad);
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
    int fs = (int)(s->fs + 0.5f), ty = cy + (ch - fs) / 2, focus = p->focus == n->ctl - 1, end = cx, w = n->w, h = n->h; const u32 blue = 0xFF2563EB;
    Q.l = maxi(P->l, cx); Q.r = mini(P->r, cx + cw); Q.t = maxi(P->t, y); Q.b = mini(P->b, y + h);
    if (focus) { fill(P, x - 1, y - 1, w + 2, 2, blue, 0, 1); fill(P, x - 1, y + h - 1, w + 2, 2, blue, 0, 1); fill(P, x - 1, y, 2, h, blue, 0, 1); fill(P, x + w - 1, y, 2, h, blue, 0, 1); }
    switch (c->kind)
    {
        case C_CHECK: if (c->on) { fill(P, x, y, w, h, blue, 3, s->opac); draw_shape(P, SH_CHECK, x + w / 2 - 4, y + h / 2 - 7, 13, 0xFFFFFFFF, s->opac); } return;
        case C_RADIO: if (c->on) fill(P, x + w / 4, y + h / 4, w - w / 4 * 2, h - h / 4 * 2, blue, w, s->opac); return;
        case C_SUBMIT: case C_BUTTON: case C_RESET: draw_local(&Q, c->val, s->align ? cx + maxi(0, (cw - local_px(c->val, s, 0)) / 2) : cx, ty, s, 0); return;
        case C_SELECT:
        {
            const char* t = option_text(option_at(n, c->sel));
            while (is_sp((u8)*t)) ++t;
            draw_shape(P, SH_DOWN, cx + cw - 11, ty, 13, 0xFF555555, s->opac);
            Q.r = mini(Q.r, cx + cw - 13); draw_text(&Q, t, slen(t), cx, ty, s, s->color, s->opac, 0);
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
                fx += draw_char(&Q, u, fx, yy, s, s->color, s->opac);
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
    if (!c->val[0] && !focus && ph) draw_text(&Q, ph, slen(ph), cx, ty, s, 0xFF8A8F98, s->opac, 0);
    if (focus && P->caret && c->kind <= C_AREA) fill(&Q, mini(end, cx + cw - 1), ty - 1, 1, fs + 2, 0xFF111111, 0, 1);
}
static u32 bg_behind(WL_PAGE* p, NODE* n) { for (; n; n = n->parent) if (n->st && n->st->bg >> 24 > 200) return n->st->bg; return p->pageBg; }

static void paint_replaced(PAINT* P, NODE* n, int x, int y)
{
    WL_PAGE* p = P->p; STYLE* s = n->st; int cx = x + n->bd[3] + n->pd[3], cy = y + n->bd[0] + n->pd[0], cw = n->w - edge_w(n), ch = n->h - edge_h(n);
    if (s->hidden || y > P->b || y + n->h < P->t || cw <= 0 || ch <= 0) return;
    if (tag_is(n, "svg") && !n->svg && n->text && p->nimg < MAXIMG)
    {
        int w = 0, h = 0; u8* px = 0; u32 bg = bg_behind(p, n);         /* drawn once, kept in an image slot */
        IMG* im = &p->img[p->nimg]; memset(im, 0, sizeof(*im)); im->url = "";
        int ok = web_svg_render_to_bgra(n->text, slen(n->text), (bg & 0xFF) << 16 | (bg & 0xFF00) | (bg >> 16 & 0xFF), &w, &h, &px) && px && w > 0 && h > 0;
        im->state = ok ? 2 : 3; im->w = w; im->h = h; im->px = px; n->svg = n->img = ++p->nimg;
    }
    IMG* im = n->img ? &p->img[n->img - 1] : 0;
    if (im && im->state == 2)
    {
        float iw = (float)im->w, ih = (float)im->h, w = (float)cw, h = (float)ch; SRC a = {0, 0, iw, ih}; DST box = {cx, cy, cw, ch}, to = box;
        if (s->fit == 1) { if (iw * h > ih * w) { a.w = ih * w / h; a.x = (iw - a.w) / 2; } else { a.h = iw * h / w; a.y = (ih - a.h) / 2; } }
        if (s->fit == 2) { if (iw * h > ih * w) { to.h = (int)(ih * w / iw); to.y += (ch - to.h) / 2; } else { to.w = (int)(iw * h / ih); to.x += (cw - to.w) / 2; } }
        blit(P, im, a, to, box, radius_px(n), s->opac);
        if (in_list(n->tag, "video iframe") && embed_link(p, n) && cw > 60 && ch > 60) { fill(P, cx + cw / 2 - 26, cy + ch / 2 - 26, 52, 52, 0xC0202020, 26, 1); draw_shape(P, SH_RIGHT, cx + cw / 2 - 16, cy + ch / 2 - 21, 42, 0xFFFFFFFF, 1); }
        return;
    }
    if (n->ctl) { paint_control(P, n, x, y, cx, cy, cw, ch); return; }
    if (im && im->state < 2) { fill(P, x, y, n->w, n->h, 0x18808080, radius_px(n), s->opac); return; }
    const char* t = tag_is(n, "img") ? attr_of(n, "alt") : tag_is(n, "video") ? "Video (click to play)" : tag_is(n, "iframe") ? "Embedded page (click to open)" : tag_is(n, "audio") ? "Audio" : 0;
    PAINT Q = *P; Q.l = maxi(P->l, cx); Q.r = mini(P->r, cx + cw);
    if (t && cw > 10) draw_text(&Q, t, slen(t), cx + 2, cy + maxi(0, mini((ch - (int)s->fs) / 2, 40)), s, s->color, s->opac, 0);
}

/* Backgrounds of the inline elements around a piece of text */
static void inline_boxes(PAINT* P, FRAG* f, NODE* q, NODE* blk, int x, int y)
{
    if (!q || q == blk || disp_of(q) != D_INLINE) return;
    inline_boxes(P, f, q->parent, blk, x, y);
    STYLE* s = q->st;
    if (!(s->bg >> 24) && !s->grad && !(q->bd[0] | q->bd[1] | q->bd[2] | q->bd[3])) return;
    NODE *a = f->node, *b = f->node; int ex = maxi(1, (int)(s->fs * 0.1f));
    while (a != q && !a->prev) a = a->parent;
    while (b != q && !b->next) b = b->parent;
    int l = a == q && f->s == f->node->text ? q->pd[3] + q->bd[3] : 0, r = b == q && !f->s[f->n] ? q->pd[1] + q->bd[1] : 0, u = q->pd[0] + q->bd[0] + ex;
    NODE t = *q; STYLE ts = *s;
    ts.disp = D_BLOCK; t.st = &ts; t.bgi = 0; t.w = f->w + l + r; t.h = f->h + u + q->pd[2] + q->bd[2] + ex;
    paint_box(P, &t, x - l, y - u);
}
static void paint_frags(PAINT* P, NODE* n, int bx, int by)
{
    WL_PAGE* p = P->p; int right = n->st->ellipsis && n->st->ovf ? bx + n->w - n->bd[1] - n->pd[1] : 0;
    for (FRAG* f = n->frag; f; f = f->next)
    {
        if (f->node->tag || !f->n) continue;
        const STYLE* s = f->node->parent->st; int x = bx + f->x, y = by + f->y, w = right ? mini(f->w, right - x) : f->w, th = maxi(1, (int)(s->fs / 16));
        if (s->hidden || y > P->b + 10 || y + f->h + 10 < P->t) continue;
        inline_boxes(P, f, f->node->parent, n, x, y);
        for (int i = 0; p->hlLen && i + p->hlLen <= f->n; ++i)
            if (same_text(f->s + i, p->hl, p->hlLen)) fill(P, x + text_px(f->s, i, s), y - 1, text_px(f->s + i, p->hlLen, s), f->h + 3, 0xFFFFE066, 0, 1);
        if (f->node->sb > f->node->sa && !f->node->synth)
        {
            int off = (int)(f->s - f->node->text), a = maxi(0, f->node->sa - off), b = mini(f->n, f->node->sb - off);
            if (b > a) fill(P, x + text_px(f->s, a, s), y - 1, text_px(f->s + a, b - a, s) + 1, f->h + 3, 0xFFB4D5FE, 0, 1);
        }
        draw_text(P, f->s, f->n, x, y, s, s->color, s->opac, right && x + f->w > right ? right : 0);
        if (s->deco & 1) fill(P, x, y + f->h + (int)(s->fs / 12), w, th, s->color, 0, s->opac);
        if (s->deco & 2) fill(P, x, y + f->h * 5 / 9, w, th, s->color, 0, s->opac);
    }
}
static void paint_marker(PAINT* P, NODE* n, int x, int y)
{
    STYLE* s = n->st; int fs = (int)s->fs, ty = y + (n->base >= 0 ? n->base - (int)(s->fs * 0.8125f) : 0), k = maxi(4, fs / 3); char b[16];
    if (!s->lstyle || s->hidden) return;
    if (s->lstyle == 1) { fill(P, x - fs, ty + fs / 2 - k / 2 + 1, k, k, s->color, k, s->opac); return; }
    int m = snprintf(b, sizeof(b), "%d.", n->index);
    draw_text(P, b, m, x - text_px(b, m, s) - 6, ty, s, s->color, s->opac, 0);
}

/* ============================================================ order of painting */
static int positioned(const NODE* n) { return n->st->pos != P_STATIC || n->st->zset; }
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
    P->l = maxi(full->l, n->cl); P->r = mini(full->r, n->cr);
    P->t = maxi(full->t, n->ct - P->sy); P->b = mini(full->b, n->cb - P->sy);
}
/* phase 0: backgrounds of blocks; phase 1: floats, text and everything inline */
static void paint_tree(PAINT* P, const PAINT* full, NODE* n, int phase, int root)
{
    if (!n->tag || skip_node(n) || (!root && positioned(n))) return;
    int x = n->ax, y = n->ay - P->sy, d = disp_of(n), rep = is_replaced(n), box = d != D_INLINE || rep;
    int whole = !root && (d == D_IBLOCK || d == D_IFLEX || n->st->flt || (rep && is_inline(n)));   /* drawn in one go in phase 1 */
    if (whole && !phase) return;
    if (clips(P->p, n) && (y + n->h < full->t || y > full->b)) return;
    set_clip(P, full, n);
    if (box && (!phase || whole)) paint_box(P, n, x, y);
    if (whole && !rep) { for (NODE* q = n->first; q; q = q->next) paint_tree(P, full, q, 0, 0); set_clip(P, full, n); }
    if (phase)
    {
        if (rep) { paint_replaced(P, n, x, y); return; }
        if (d == D_LISTITEM && y < full->b && y + n->h > full->t) paint_marker(P, n, x, y);
        if (n->frag)
        {
            PAINT Q = *P;
            if (clips(P->p, n)) { int l = Q.l, t = Q.t + P->sy, r = Q.r, b = Q.b + P->sy; clip_inside(n, &l, &t, &r, &b); Q.l = l; Q.t = t - P->sy; Q.r = r; Q.b = b - P->sy; }
            paint_frags(&Q, n, x, y - n->scy);
        }
    }
    if (!rep) for (NODE* q = n->first; q; q = q->next) paint_tree(P, full, q, phase, 0);
    if (phase && n->st->ovf == 2 && n->sch > n->h && n->h > 20 && clips(P->p, n))
    {
        int len = maxi(16, (int)((float)n->h * (float)n->h / (float)n->sch));
        set_clip(P, full, n);
        fill(P, x + n->w - n->bd[1] - 8, y + (int)((float)(n->h - len) * (float)n->scy / (float)(n->sch - n->h)), 6, len, 0x80606060, 3, 1);
    }
}
static void paint_context(PAINT* P, const PAINT* full, NODE* n, int depth)
{
    int cap = 400, k = 0, i = 0, keep = P->sy;
    ZED* z = depth < 40 ? (ZED*)malloc((unsigned)cap * sizeof(ZED)) : 0;
    if (!z) return;
    if (n->st->pos == P_FIXED) P->sy = 0; else P->sy -= sticky_dy(n, P->sy);
    zcollect(n, z, &k, cap);
    if (k && z[0].z < 0)            /* children behind the content, but in front of this background */
    {
        set_clip(P, full, n);
        if (disp_of(n) != D_INLINE) paint_box(P, n, n->ax, n->ay - P->sy);
        for (; i < k && z[i].z < 0; ++i) paint_context(P, full, z[i].n, depth + 1);
        for (NODE* q = n->first; q; q = q->next) paint_tree(P, full, q, 0, 0);
    }
    else paint_tree(P, full, n, 0, 1);
    paint_tree(P, full, n, 1, 1);
    for (; i < k; ++i) paint_context(P, full, z[i].n, depth + 1);
    P->sy = keep;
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
