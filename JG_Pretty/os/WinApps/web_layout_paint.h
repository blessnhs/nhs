/* web_layout_paint.h - part of web_layout.c: draws the boxes. Colours are 0xAARRGGBB. */

typedef struct { WL_PAGE* p; u32* px; int w, h, stride, sy, l, t, r, b, caret, sx; NODE* free; int noBack; } PAINT;       /* free: top of a group, not clipped by what is around it */
static int g_square;        /* corners that are not round, see STYLE.radsq */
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
/* Share of a pixel inside a rounded rectangle, 0..255 */
static int round_cov(int x, int y, int w, int h, int r)
{
    int cx = x < r ? r : x >= w - r ? w - r : -1, cy = y < r ? r : y >= h - r ? h - r : -1, c = 0;
    if (cx < 0 || cy < 0) return 255;
    if (g_square && g_square & (y < r ? (x < r ? 1 : 2) : (x < r ? 8 : 4))) return 255;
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
        if (g->kind)
        {
            float cx = (float)w * g->cx / 100, cy = (float)h * g->cy / 100, rx = cx > (float)w / 2 ? cx : (float)w - cx, ry = cy > (float)h / 2 ? cy : (float)h - cy;
            dx = (float)(i - x) + 0.5f - cx; dy = (float)(j - y) + 0.5f - cy;
            if (g->kind == 2) { t = atan2_(dx, -dy) / 6.2831853f - (float)g->angle / 360; t -= (float)((int)t - (t < 0)); }
            else if (g->circle) t = sqrt_((dx * dx + dy * dy) / (rx * rx + ry * ry + 0.01f));
            else t = sqrt_((dx * dx / (rx * rx + 0.01f) + dy * dy / (ry * ry + 0.01f)) / 2);
        }
        else t = (dx * sx + dy * sy) / len + 0.5f;
        if (g->repeat && g->at[g->n - 1] > g->at[0]) { float a0 = g->at[0] / 100, sp = g->at[g->n - 1] / 100 - a0; t = (t - a0) / sp; t -= (float)((int)t - (t < 0)); t = a0 + t * sp; }
        u32 c = tab[maxi(0, mini(256, (int)(t * 256)))]; int a = (int)((float)(c >> 24) * op);
        if (rad) a = a * round_cov(i - x, j - y, w, h, rad) / 255;
        u32* d = P->px + j * P->stride + i; *d = mix(*d, c, a);
    }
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

static void blit_alpha(PAINT* P, const IMG* im, SRC src, DST to, DST clip, int rad, float op)
{
    int x1 = maxi(maxi(to.x, P->l), clip.x), x2 = mini(mini(to.x + to.w, P->r), clip.x + clip.w), y1 = maxi(maxi(to.y, P->t), clip.y), y2 = mini(mini(to.y + to.h, P->b), clip.y + clip.h);
    const u32* s = (const u32*)im->px; float kx = src.w / (float)to.w, ky = src.h / (float)to.h; int W = im->w, H = im->h, nx = mini(4, maxi(1, (int)(kx + 0.5f))), ny = mini(4, maxi(1, (int)(ky + 0.5f))), same = kx == 1 && ky == 1;
    rad = mini(rad, mini(clip.w, clip.h) / 2);
    for (int j = y1; j < y2; ++j) for (int i = x1; i < x2; ++i)
    {
        u32 v, *d = P->px + j * P->stride + i;
        if (same) { int ix = (int)src.x + i - to.x, iy = (int)src.y + j - to.y; v = ix >= 0 && iy >= 0 && ix < W && iy < H ? s[iy * W + ix] : 0; }
        else if (nx * ny == 1)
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
static int radius_px(const NODE* n) { return len_at(n->st->rad, mini(n->w, n->h)); }

static void paint_borders(PAINT* P, NODE* n, int x, int y, int rad)
{
    STYLE* s = n->st; const int* b = n->bd; int w = n->w, h = n->h;
    if (!(b[0] | b[1] | b[2] | b[3])) return;
    int one = -1, same = 1; PAINT Q;
    for (int e = 0; e < 4; ++e) if (b[e]) { if (one < 0) one = e; else if (b[e] != b[one] || s->bc[e] != s->bc[one]) same = 0; }
    if (rad > 0 && same)
    {
        int r = mini(rad, mini(w, h) / 2), t = b[one], m = maxi(t, r), a = (int)((float)(s->bc[one] >> 24) * s->opac), far = m + 1;
        if (!(b[0] && b[1] && b[2] && b[3]))
        {
            /* A side without a border: the outline goes on there, outside of the box */
            Q = *P; Q.l = maxi(P->l, x); Q.t = maxi(P->t, y); Q.r = mini(P->r, x + w); Q.b = mini(P->b, y + h); P = &Q;
            if (!b[0]) { y -= far; h += far; }
            if (!b[1]) w += far;
            if (!b[2]) h += far;
            if (!b[3]) { x -= far; w += far; }
        }
        for (int j = maxi(y, P->t); j < mini(y + h, P->b); ++j) for (int i = maxi(x, P->l); i < mini(x + w, P->r); ++i)
        {
            int ix = i - x, iy = j - y, inside = ix >= t && iy >= t && ix < w - t && iy < h - t;
            if (inside && iy >= m && iy < h - m) { i = x + w - t - 1; continue; }
            int k = s->bs[one] == 5 && t > 2 && ix >= t / 3 && iy >= t / 3 && ix < w - t / 3 && iy < h - t / 3 && !(ix >= t - t / 3 && iy >= t - t / 3 && ix < w - t + t / 3 && iy < h - t + t / 3) ? 0 : round_cov(ix, iy, w, h, r) - (inside ? round_cov(ix - t, iy - t, w - 2 * t, h - 2 * t, maxi(0, r - t)) : 0);
            if (k > 0) { u32* d = P->px + j * P->stride + i; *d = mix(*d, s->bc[one], a * k / 255); }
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
        else if (s->bs[e] == 5 && b[e] > 2)
        {
            int q = (b[e] + 1) / 3;
            fill(P, bx, by, across ? bw : q, across ? q : bh, s->bc[e], 0, s->opac);
            fill(P, across ? bx : bx + bw - q, across ? by + bh - q : by, across ? bw : q, across ? q : bh, s->bc[e], 0, s->opac);
        }
        else if (s->bs[e] == 3 || s->bs[e] == 4)
        {
            int dash = s->bs[e] == 3 ? 6 : b[e];
            for (int k = 0; k < len; k += dash * 2) fill(P, across ? bx + k : bx, across ? by : by + k, across ? mini(dash, len - k) : bw, across ? bh : mini(dash, len - k), s->bc[e], 0, s->opac);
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
    int in = s->inset, sp = in ? -s->spread : s->spread, bx = x + s->x - sp, by = y + s->y - sp, bw = w + 2 * sp, bh = h + 2 * sp, b = s->blur, e = in ? 0 : b, a = (int)((float)(s->col >> 24) * op), r = mini(rad, mini(w, h) / 2);
    float soft = b > 0 ? (float)b : 1, R = (float)maxi(0, mini(rad ? rad + sp : 0, mini(bw, bh) / 2)) + (in ? 0 : (float)b * 0.4f);
    if (bw <= 0 || bh <= 0) { if (!in) return; bw = maxi(bw, 0); bh = maxi(bh, 0); }
    if (R > (float)mini(bw, bh) / 2) R = (float)mini(bw, bh) / 2;
    int x1 = maxi(P->l, in ? x : bx - e), x2 = mini(P->r, in ? x + w : bx + bw + e), y1 = maxi(P->t, in ? y : by - e), y2 = mini(P->b, in ? y + h : by + bh + e);
    for (int j = y1; j < y2; ++j) for (int i = x1; i < x2; ++i)
    {
        int c = i >= x && i < x + w && j >= y && j < y + h ? (r ? round_cov(i - x, j - y, w, h, r) : 255) : 0;
        if (!in) c = 255 - c;
        if (!c) { if (!in && !r) i = x + w - 1; continue; }
        float t = round_dist((float)(i - bx) + 0.5f, (float)(j - by) + 0.5f, (float)bw, (float)bh, R) / soft * (b ? 0.9f : 1) + 0.5f;
        t = t <= 0 ? 0 : t >= 1 ? 1 : t * t * (3 - 2 * t);
        if (in) t = 1 - t;
        if (t > 0.003f) { u32* d = P->px + j * P->stride + i; *d = mix(*d, s->col, (int)((float)(a * c / 255) * t + 0.5f)); }
    }
}
static void paint_grad(PAINT* P, const STYLE* s, int x, int y, int w, int h, int rad)
{
    if (!s->bsw.set && !s->bsh.set) { fill_grad(P, x, y, w, h, s->grad, rad, s->opac); return; }
    int tw = s->bsw.set ? maxi(1, len_at(s->bsw, w)) : w, th = s->bsh.set ? maxi(1, len_at(s->bsh, h)) : s->bsw.set && s->bsw.p == 0 && 0 ? tw : h; PAINT Q = *P;
    int ox = x + (int)(s->bpx.v + s->bpx.p * (float)(w - tw) / 100), oy = y + (int)(s->bpy.v + s->bpy.p * (float)(h - th) / 100);
    Q.l = maxi(Q.l, x); Q.r = mini(Q.r, x + w); Q.t = maxi(Q.t, y); Q.b = mini(Q.b, y + h);
    if (s->bgrep == 1) { fill_grad(&Q, ox, oy, tw, th, s->grad, 0, s->opac); return; }
    if ((long long)w * h / (tw * th) > 40000) return;
    while (ox > x) ox -= tw;
    while (oy > y) oy -= th;
    for (int j = oy; j < y + h && j < Q.b; j += th) if (j + th > Q.t) for (int i = ox; i < x + w; i += tw) fill_grad(&Q, i, j, tw, th, s->grad, 0, s->opac);
}
static void paint_bar(PAINT* P, NODE* n, int x, int y)
{
    const char *v = attr_of(n, "value"), *m = attr_of(n, "max"), *l = attr_of(n, "min"); float a = v ? css_num(&v) : 0, b = m ? css_num(&m) : 1, c = l ? css_num(&l) : 0, k = b > c ? (a - c) / (b - c) : 0;
    int h = mini(n->h, 10), t = y + (n->h - h) / 2;
    k = k < 0 ? 0 : k > 1 ? 1 : k;
    fill(P, x, t, n->w, h, 0xFFE2E2E2, h / 2, n->st->opac);
    fill(P, x, t, attr_of(n, "value") ? (int)((float)n->w * k) : n->w / 3, h, tag_is(n, "meter") ? 0xFF2E9E3F : 0xFF1A73E8, h / 2, n->st->opac);
}
static void paint_box(PAINT* P, NODE* n, int x, int y)
{
    STYLE* s = n->st; WL_PAGE* p = P->p; int rad = radius_px(n), w = n->w, h = n->h;
    if (s->hidden || w <= 0 || h <= 0 || y - 80 > P->b || y + h + 80 < P->t) return;
    g_square = rad ? s->radsq : 0;
    for (int i = s->nsh - 1; i >= 0; --i) if (!s->sh[i].inset) paint_shadow(P, &s->sh[i], x, y, w, h, rad, s->opac);
    if (s->back) backdrop(P, n, x, y, rad);
    if (n != p->root && !(n == p->body && !(p->root->st->bg >> 24))) fill(P, x, y, w, h, s->bg, rad, s->opac);
    if (s->bgclip) { g_square = 0; paint_borders(P, n, x, y, rad); return; }       /* seen through the letters only */
    if (s->grad && !n->bgi) paint_grad(P, s, x, y, w, h, rad);
    if (n->bgi && p->img[n->bgi - 1].state == 2)
    {
        const IMG* im = &p->img[n->bgi - 1]; SRC all = {0, 0, (float)im->w, (float)im->h}; DST box = {x, y, w, h}, to;
        x += n->bd[3]; y += n->bd[0]; w = maxi(1, w - n->bd[1] - n->bd[3]); h = maxi(1, h - n->bd[0] - n->bd[2]);
        to.x = x; to.y = y;
        float kx = (float)w / all.w, ky = (float)h / all.h, k = s->bgfit == 1 ? (kx > ky ? kx : ky) : s->bgfit == 2 ? (kx < ky ? kx : ky) : p->zoom;
        to.w = maxi(1, (int)(all.w * k + 0.5f)); to.h = maxi(1, (int)(all.h * k + 0.5f));
        if (!s->bgfit && (s->bsw.set || s->bsh.set))
        {
            if (s->bsw.set) to.w = maxi(1, len_at(s->bsw, w));
            if (s->bsh.set) to.h = maxi(1, len_at(s->bsh, h)); else to.h = maxi(1, (int)((float)to.w * all.h / all.w + 0.5f));
            if (!s->bsw.set) to.w = maxi(1, (int)((float)to.h * all.w / all.h + 0.5f));
        }
        to.x += (int)(s->bpx.v + s->bpx.p * (float)(w - to.w) / 100); to.y += (int)(s->bpy.v + s->bpy.p * (float)(h - to.h) / 100);
        int rx = s->bgrep == 0 || s->bgrep == 2, ry = s->bgrep == 0 || s->bgrep == 3, sx = to.x, sy = to.y;
        if (rx) { sx -= ((sx - box.x) / to.w + 1) * to.w; while (sx + to.w <= box.x) sx += to.w; }
        if (ry) { sy -= ((sy - box.y) / to.h + 1) * to.h; while (sy + to.h <= maxi(box.y, P->t)) sy += to.h; }
        for (int j = sy; j < box.y + box.h && j < P->b; j += to.h) { for (int i = sx; i < box.x + box.w && i < P->r; i += to.w) { DST d = {i, j, to.w, to.h}; blit(P, im, all, d, box, rad, s->opac); if (!rx) break; } if (!ry) break; }
        x = box.x; y = box.y; w = box.w; h = box.h;
        if (s->grad) paint_grad(P, s, x, y, w, h, rad);
    }
    for (int i = s->nsh - 1; i >= 0; --i) if (s->sh[i].inset) paint_shadow(P, &s->sh[i], x, y, w, h, rad, s->opac);
    if (in_list(n->tag, "progress meter") && !n->synth) paint_bar(P, n, x, y);
    paint_borders(P, n, x, y, rad);
    if (s->ow > 0 && s->outs > 1)
    {
        NODE q = *n; STYLE z = *s; int o = (int)(s->ooff + s->ow); q.st = &z; q.w = w + 2 * o; q.h = h + 2 * o; g_square = 0;
        for (int i = 0; i < 4; ++i) { q.bd[i] = (int)s->ow; z.bc[i] = s->ocol; z.bs[i] = s->outs; }
        paint_borders(P, &q, x - o, y - o, rad ? rad + o : 0);
    }
    g_square = 0;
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
    int fs = (int)(s->fs + 0.5f), ty = cy + (ch - fs) / 2, focus = p->focus == n->ctl - 1, end = cx, w = n->w, h = n->h; const u32 blue = 0xFF0075FF;
    Q.l = maxi(P->l, cx); Q.r = mini(P->r, cx + cw); Q.t = maxi(P->t, y); Q.b = mini(P->b, y + h);
    if (focus && !s->outs) { fill(P, x - 1, y - 1, w + 2, 2, blue, 0, 1); fill(P, x - 1, y + h - 1, w + 2, 2, blue, 0, 1); fill(P, x - 1, y, 2, h, blue, 0, 1); fill(P, x + w - 1, y, 2, h, blue, 0, 1); }
    switch (c->kind)
    {
        case C_RANGE:
        {
            const char* v = c->val; int lo = num_attr(n, "min", 0), hi = maxi(lo + 1, num_attr(n, "max", 100)), k = maxi(0, mini(w - 16, (int)((css_num(&v) - (float)lo) * (float)(w - 16) / (float)(hi - lo))));
            fill(P, x + 2, y + h / 2 - 2, w - 4, 4, 0xFFD0D0D0, 2, s->opac); fill(P, x + 2, y + h / 2 - 2, k + 6, 4, blue, 2, s->opac); fill(P, x + k, y + h / 2 - 8, 16, 16, blue, 8, s->opac);
            return;
        }
        case C_COLOR: { u32 col = 0xFF000000; CX q = {p, s, 0}; color_of(&q, c->val, &col); fill(P, x + 4, y + 4, w - 8, h - 8, col, 0, s->opac); return; }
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
        if (s->fit == 1) { if (iw * h > ih * w) { a.w = ih * w / h; a.x = (iw - a.w) / 2; } else { a.h = iw * h / w; a.y = (ih - a.h) / 2; } }
        if (s->fit == 2) { if (iw * h > ih * w) { to.h = (int)(ih * w / iw); to.y += (ch - to.h) / 2; } else { to.w = (int)(iw * h / ih); to.x += (cw - to.w) / 2; } }
        blit(P, im, a, to, box, radius_px(n), s->opac);
        if (in_list(n->tag, "video iframe") && embed_link(p, n) && cw > 60 && ch > 60) { fill(P, cx + cw / 2 - 26, cy + ch / 2 - 26, 52, 52, 0xC0202020, 26, 1); draw_shape(P, SH_RIGHT, cx + cw / 2 - 16, cy + ch / 2 - 21, 42, 0xFFFFFFFF, 1); }
        return;
    }
    if (n->ctl) { paint_control(P, n, x, y, cx, cy, cw, ch); return; }
    if (im && im->state < 2) { fill(P, x, y, n->w, n->h, 0x18808080, radius_px(n), s->opac); return; }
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
    if (!(s->bg >> 24) && !s->grad && !(q->bd[0] | q->bd[1] | q->bd[2] | q->bd[3])) return;
    NODE *a = f->node, *b = f->node; int ex = maxi(1, (int)(s->fs * 0.1f));
    while (a != q && !a->prev) a = a->parent;
    while (b != q && !b->next) b = b->parent;
    int l = a == q && f->s == f->node->text ? q->pd[3] + q->bd[3] : 0, r = b == q && !f->s[f->n] ? q->pd[1] + q->bd[1] : 0, u = q->pd[0] + q->bd[0] + ex;
    NODE t = *q; STYLE ts = *s;
    ts.disp = D_BLOCK; t.st = &ts; t.bgi = 0; t.w = f->w + l + r; t.h = f->h + u + q->pd[2] + q->bd[2] + ex;
    paint_box(P, &t, x - l, y - u);
}
/* Letters in the colours of the background behind them */
static void draw_grad_text(PAINT* P, const FRAG* f, const NODE* g, int x, int y, const STYLE* s)
{
    const GRAD* q = g->st->grad; float fx = (float)x + f->fx, sx = q ? sin_deg(q->angle) : 0, sy = q ? -sin_deg(q->angle + 90) : 0, w = (float)maxi(1, g->w), h = (float)maxi(1, g->h), len = fabs_(sx) * w + fabs_(sy) * h;
    if (disp_of(g) == D_INLINE) { w = (float)maxi(1, f->w); h = (float)maxi(1, f->h); }
    float gx = disp_of(g) == D_INLINE ? (float)x : (float)(g->ax - P->sx), gy = disp_of(g) == D_INLINE ? (float)y : (float)(g->ay - P->sy);
    if (len < 1) len = 1;
    for (int i = 0, prev = ' '; i < f->n; )
    {
        int c; i += text_next(f->s + i, f->n - i, s, prev, &c);
        float t = ((fx + char_width(c, s) / 2 - gx - w / 2) * sx + ((float)y + s->fs / 2 - gy - h / 2) * sy) / len + 0.5f;
        fx += draw_char(P, c, prev, fx, y, s, q ? grad_at(q, t < 0 ? 0 : t > 1 ? 1 : t) : g->st->bg, s->opac); prev = c;
    }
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
        while (gt && !gt->st->bgclip && gt != n->parent) gt = gt->parent;
        if (gt && gt->st->bgclip && (gt->st->grad || gt->st->bg >> 24) && s->color >> 24 < 128) draw_grad_text(P, f, gt, x, y, s);
        else if (f->dots) draw_words(P, f->s, f->n, (float)x + f->fx, y, s, s->color, s->opac, bx + n->w - n->bd[1] - n->pd[1], 1);
        else draw_words(P, f->s, f->n, (float)x + f->fx, y, s, s->color, s->opac, right && x + f->w > right + 1 ? right : 0, 0);
        if (s->deco & 1) fill(P, x, y + base_px(s) + maxi(1, (int)(s->fs / 9 + 0.5f)), w, th, s->color, 0, s->opac);
        if (s->deco & 2) fill(P, x, y + base_px(s) - (int)(s->fs * 0.28f + 0.5f), w, th, s->color, 0, s->opac);
    }
}
static void paint_marker(PAINT* P, NODE* n, int x, int y)
{
    STYLE* s = n->st; int fs = (int)s->fs, ty = y + (n->base >= 0 ? n->base - base_px(s) : 0), k = maxi(4, fs / 3); char b[16];
    if (!s->lstyle || s->hidden) return;
    if (s->lstyle == 1) { fill(P, x - fs, ty + fs / 2 - k / 2 + 1, k, k, s->color, k, s->opac); return; }
    int m = snprintf(b, sizeof(b), "%d. ", n->index);
    draw_words(P, b, m, (float)x - text_w(b, m, s), ty, s, s->color, s->opac, 0, 0);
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
typedef struct { u32* px; int x, y, w, h, r, l, t, rr, b, sq; } CORNERS;
static int corners_save(PAINT* P, const PAINT* full, const NODE* n, CORNERS* c)
{
    int r = n->st->rad.set ? radius_px(n) : 0;
    c->px = 0;
    if (r < 3 || !n->first || !clips(P->p, n) || n->st->hidden) return 0;
    PAINT q = *P; set_clip(&q, full, n);
    c->x = n->ax - P->sx + n->bd[3]; c->y = n->ay - P->sy + n->bd[0]; c->w = n->w - n->bd[1] - n->bd[3]; c->h = n->h - n->bd[0] - n->bd[2];
    r = mini(r, mini(n->w, n->h) / 2) - maxi(n->bd[0], n->bd[3]); c->r = r = mini(r, mini(c->w, c->h) / 2); c->l = q.l; c->t = q.t; c->rr = q.r; c->b = q.b; c->sq = n->st->radsq;
    if (c->y > q.b || c->y + c->h < q.t || r < 2 || !(c->px = (u32*)malloc((unsigned)(4 * r * r) * 4U))) return 0;
    for (int j = 0; j < 2 * r; ++j) for (int i = 0; i < 2 * r; ++i)
    {
        int X = c->x + (i < r ? i : c->w - 2 * r + i), Y = c->y + (j < r ? j : c->h - 2 * r + j);
        c->px[j * 2 * r + i] = X >= c->l && X < c->rr && Y >= c->t && Y < c->b ? P->px[Y * P->stride + X] : 0;
    }
    return 1;
}
static void corners_back(PAINT* P, CORNERS* c)
{
    int r = c->r; g_square = c->sq;
    for (int j = 0; j < 2 * r; ++j) for (int i = 0; i < 2 * r; ++i)
    {
        int ox = i < r ? i : c->w - 2 * r + i, oy = j < r ? j : c->h - 2 * r + j, X = c->x + ox, Y = c->y + oy, k = round_cov(ox, oy, c->w, c->h, r);
        if (k < 255 && X >= c->l && X < c->rr && Y >= c->t && Y < c->b) { u32* d = P->px + Y * P->stride + X; *d = mix(c->px[j * 2 * r + i], *d, k); }
    }
    g_square = 0; free(c->px);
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
