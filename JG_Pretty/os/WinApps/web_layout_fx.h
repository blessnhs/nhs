/* web_layout_fx.h - part of web_layout.c: groups that are drawn as a whole (transform, filter,
 * clip-path, blending, opacity of an animation), animations, and pages inside a page. */

/* ============================================================ groups */
static int layered(const STYLE* s) { return s->xform || s->filter || s->clipp || s->mkv.img || s->blend || s->lop < 0.999f; }

static void tree_box(const WL_PAGE* p, const NODE* n, int* b)
{
    if (!n->tag || skip_node(n)) return;
    int pad = n->st->shblur + maxi(n->st->shy, -n->st->shy) + (int)(n->st->ow + n->st->ooff) + 2;
    b[0] = mini(b[0], n->ax - pad); b[1] = mini(b[1], n->ay - pad); b[2] = maxi(b[2], n->ax + n->w + pad); b[3] = maxi(b[3], n->ay + n->h + pad);
    for (const FRAG* f = n->frag; f; f = f->next) { b[0] = mini(b[0], n->ax + f->x); b[2] = maxi(b[2], n->ax + f->x + f->w + 4); b[3] = maxi(b[3], n->ay + f->y + f->h + 6); }
    if (!clips(p, n) && !is_replaced(n)) for (const NODE* q = n->first; q; q = q->next) tree_box(p, q, b);
}

static void blur_line(const u32* s, u32* d, int n, int step, int r)
{
    int a[4] = {0, 0, 0, 0}, w = 2 * r + 1;
    for (int i = -r; i <= r; ++i) { u32 c = i >= 0 && i < n ? s[i * step] : 0; for (int k = 0; k < 4; ++k) a[k] += (int)(c >> (k * 8) & 255); }
    for (int i = 0; i < n; ++i)
    {
        d[i * step] = (u32)(a[0] / w) | (u32)(a[1] / w) << 8 | (u32)(a[2] / w) << 16 | (u32)(a[3] / w) << 24;
        u32 o = i - r >= 0 ? s[(i - r) * step] : 0, q = i + r + 1 < n ? s[(i + r + 1) * step] : 0;
        for (int k = 0; k < 4; ++k) a[k] += (int)(q >> (k * 8) & 255) - (int)(o >> (k * 8) & 255);
    }
}
static void blur_px(u32* px, int w, int h, float sigma)
{
    int r = maxi(1, mini(60, (int)(sigma * 0.94f + 0.5f))); u32* t = (u32*)malloc((unsigned)(w * h) * 4U);
    if (!t || !(sigma > 0)) { if (t) free(t); return; }
    for (int k = 0; k < 3; ++k)
    {
        for (int y = 0; y < h; ++y) blur_line(px + y * w, t + y * w, w, 1, r);
        for (int x = 0; x < w; ++x) blur_line(t + x, px + x, h, w, r);
    }
    free(t);
}
static float filt_len(const char* s) { float v = 0; const char* e = s + slen(s); numf(&s, e, &v); return *s == '%' ? v / 100 : v; }
static void color_mat(u32* px, int n, const float* m, float off)
{
    for (int i = 0; i < n; ++i)
    {
        float a = (float)(px[i] >> 24), r = (float)(px[i] >> 16 & 255), g = (float)(px[i] >> 8 & 255), b = (float)(px[i] & 255), o[3];
        if (a <= 0) continue;
        for (int k = 0; k < 3; ++k) { o[k] = m[k * 3] * r + m[k * 3 + 1] * g + m[k * 3 + 2] * b + off * a; o[k] = o[k] < 0 ? 0 : o[k] > a ? a : o[k]; }
        px[i] = (px[i] & 0xFF000000) | (u32)(o[0] + 0.5f) << 16 | (u32)(o[1] + 0.5f) << 8 | (u32)(o[2] + 0.5f);
    }
}
static void filter_px(WL_PAGE* p, u32* px, int w, int h, const char* f, u32 cur)
{
    int n = w * h;
    while (*f)
    {
        while (*f && !is_name((u8)*f)) ++f;
        const char* a = f;
        while (is_name((u8)*f)) ++f;
        int l = (int)(f - a);
        if (*f != '(') continue;
        const char *arg = ++f, *end = css_until(f, f + slen(f), ")"); float v = *arg == ')' ? 1 : filt_len(arg);
        f = *end ? end + 1 : end;
        #define F(x) ieqn(a, l, x)
        if (F("blur")) blur_px(px, w, h, v * p->zoom);
        else if (F("grayscale") || F("saturate"))
        {
            float k = F("saturate") ? v : 1 - (v > 1 ? 1 : v), m[9] = {0.213f + 0.787f * k, 0.715f * (1 - k), 0.072f * (1 - k), 0.213f * (1 - k), 0.715f + 0.285f * k, 0.072f * (1 - k), 0.213f * (1 - k), 0.715f * (1 - k), 0.072f + 0.928f * k};
            color_mat(px, n, m, 0);
        }
        else if (F("brightness")) { float m[9] = {v, 0, 0, 0, v, 0, 0, 0, v}; color_mat(px, n, m, 0); }
        else if (F("contrast")) { float m[9] = {v, 0, 0, 0, v, 0, 0, 0, v}; color_mat(px, n, m, 0.5f - 0.5f * v); }
        else if (F("invert")) { float k = 1 - 2 * (v > 1 ? 1 : v), m[9] = {k, 0, 0, 0, k, 0, 0, 0, k}; color_mat(px, n, m, v > 1 ? 1 : v); }
        else if (F("sepia")) { float k = 1 - (v > 1 ? 1 : v), m[9] = {0.393f + 0.607f * k, 0.769f * (1 - k), 0.189f * (1 - k), 0.349f * (1 - k), 0.686f + 0.314f * k, 0.168f * (1 - k), 0.272f * (1 - k), 0.534f * (1 - k), 0.131f + 0.869f * k}; color_mat(px, n, m, 0); }
        else if (F("hue-rotate"))
        {
            MAT r = mat_parse(a, f, 0, 0); (void)r; float t = v * (find_i(arg, "turn") && find_i(arg, "turn") < end ? 6.2831853f : 0.01745329f), c = cos_(t), s = sin_(t);
            float m[9] = {0.213f + c * 0.787f - s * 0.213f, 0.715f - c * 0.715f - s * 0.715f, 0.072f - c * 0.072f + s * 0.928f, 0.213f - c * 0.213f + s * 0.143f, 0.715f + c * 0.285f + s * 0.140f, 0.072f - c * 0.072f - s * 0.283f, 0.213f - c * 0.213f - s * 0.787f, 0.715f - c * 0.715f + s * 0.715f, 0.072f + c * 0.928f + s * 0.072f};
            color_mat(px, n, m, 0);
        }
        else if (F("opacity")) { u32 k = (u32)((v > 1 ? 1 : v) * 256); for (int i = 0; i < n; ++i) px[i] = ((px[i] >> 8 & 0xFF00FF) * k & 0xFF00FF00) | ((px[i] & 0xFF00FF) * k >> 8 & 0xFF00FF); }
        else if (F("drop-shadow"))
        {
            float o[3] = {0, 0, 0}, x; int k = 0; char one[96]; char t[200]; const char* q = t; u32 col = 0xFF000000, c; STYLE st; memset(&st, 0, sizeof(st)); st.color = cur; CX cx = {p, &st, 0};
            int tl = mini(199, (int)(end - arg)); memcpy(t, arg, (unsigned)tl); t[tl] = 0;
            while (word(&q, one, sizeof(one))) { const char* z = one; if (k < 3 && numf(&z, one + slen(one), &x)) o[k++] = x * p->zoom; else if (color_of(&cx, one, &c)) col = c; }
            u32* s = (u32*)malloc((unsigned)n * 4U);
            if (!s) continue;
            int dx = (int)o[0], dy = (int)o[1];
            for (int y = 0; y < h; ++y) for (int i = 0; i < w; ++i) { int sx = i - dx, sy = y - dy; u32 al = sx >= 0 && sx < w && sy >= 0 && sy < h ? px[sy * w + sx] >> 24 : 0; s[y * w + i] = over(0, col, (int)al); }
            if (o[2] > 0.3f) blur_px(s, w, h, o[2]);
            for (int i = 0; i < n; ++i) { u32 k2 = 255 - (px[i] >> 24); px[i] += ((s[i] >> 8 & 0xFF00FF) * k2 & 0xFF00FF00) | ((s[i] & 0xFF00FF) * k2 >> 8 & 0xFF00FF); }
            free(s);
        }
        #undef F
    }
}
/* clip-path: everything outside of the shape goes. bx, by, bw, bh: the box inside the picture */
static void clip_px(u32* px, int w, int h, const char* c, float bx, float by, float bw, float bh)
{
    SVG g; PATH p; SHADE sh; const char* e = c + slen(c); PT v[64]; int n = 0; memset(&g, 0, sizeof(g)); memset(&p, 0, sizeof(p)); memset(&sh, 0, sizeof(sh)); sh.solid = 0xFFFFFFFF;
    const char* s = c;
    #define L2(base) (s < e && *s == '%' ? (++s, x * (base) / 100) : ((s < e && is_name((u8)*s) ? (void)(s += *s == 'r' ? 3 : 2) : (void)0), x))
    float x;
    while (s < e && *s != '(') ++s;
    ++s;
    if (starts(c, "polygon")) { if (starts(s, "evenodd,") || starts(s, "nonzero,")) s += 8; while (n < 64 && numf(&s, e, &x)) { v[n].x = bx + L2(bw); if (!numf(&s, e, &x)) break; v[n++].y = by + L2(bh); } }
    else if (starts(c, "circle") || starts(c, "ellipse"))
    {
        float rx = (bw < bh ? bw : bh) / 2, ry = rx, cx = bx + bw / 2, cy = by + bh / 2; const char* at = find_i(s, "at ");
        if (starts(c, "ellipse")) { rx = bw / 2; ry = bh / 2; }
        if (numf(&s, at ? at : e, &x)) { rx = L2(sqrt_((bw * bw + bh * bh) / 2)); ry = rx; if (numf(&s, at ? at : e, &x)) ry = L2(bh); }
        if (at) { s = at + 3; if (numf(&s, e, &x)) cx = bx + L2(bw); if (numf(&s, e, &x)) cy = by + L2(bh); }
        for (; n < 64; ++n) { float t = 6.2831853f * (float)n / 64; v[n].x = cx + rx * cos_(t); v[n].y = cy + ry * sin_(t); }
    }
    else if (starts(c, "inset"))
    {
        float q[4] = {0, 0, 0, 0}; int k = 0; const char* r = find_i(s, "round");
        for (; k < 4 && numf(&s, r ? r : e, &x); ++k) q[k] = L2(k & 1 ? bw : bh);
        if (k < 2) q[1] = q[0];
        if (k < 3) q[2] = q[0];
        if (k < 4) q[3] = q[1];
        v[0].x = v[3].x = bx + q[3]; v[1].x = v[2].x = bx + bw - q[1]; v[0].y = v[1].y = by + q[0]; v[2].y = v[3].y = by + bh - q[2]; n = 4;
    }
    else return;
    #undef L2
    g.w = w; g.h = h; g.px = (u32*)malloc((unsigned)(w * h) * 4U);
    if (g.px)
    {
        memset(g.px, 0, (unsigned)(w * h) * 4U);
        if (n > 2) poly_add(&g, &mat_one, v, n, 0);
        raster(&g, 0, &sh, 1);
        for (int i = 0; i < w * h; ++i) { u32 k = g.px[i] >> 24; if (k < 255) px[i] = ((px[i] >> 8 & 0xFF00FF) * k & 0xFF00FF00) | ((px[i] & 0xFF00FF) * k >> 8 & 0xFF00FF); }
        free(g.px);
    }
    if (g.e) free(g.e);
    chunk_free(&g.mem);
}

static u32 blend1(int mode, u32 d, u32 s, u32 a)     /* s premultiplied, d opaque */
{
    u32 r = 0xFF000000;
    for (int k = 0; k < 24; k += 8)
    {
        int cd = (int)(d >> k & 255), cs = a ? mini(255, (int)((s >> k & 255) * 255 / a)) : 0, m;
        switch (mode)
        {
            case 2: m = 255 - (255 - cd) * (255 - cs) / 255; break;                                                                         /* screen */
            case 3: m = cd < 128 ? 2 * cd * cs / 255 : 255 - 2 * (255 - cd) * (255 - cs) / 255; break;                                     /* overlay */
            case 4: m = mini(cd, cs); break;
            case 5: m = maxi(cd, cs); break;
            case 6: m = cd > cs ? cd - cs : cs - cd; break;                                                                                 /* difference */
            default: m = cd * cs / 255; break;
        }
        r |= (u32)((m * (int)a + cd * (255 - (int)a)) / 255) << k;
    }
    return r;
}

static void paint_inner(PAINT* P, const PAINT* full, NODE* n, int depth);
/* Returns 0 if the group cannot be drawn on its own */
static int paint_layer(PAINT* P, const PAINT* full, NODE* n, int depth)
{
    WL_PAGE* p = P->p; STYLE* s = n->st; int b[4] = {1 << 28, 1 << 28, -(1 << 28), -(1 << 28)}, sy = P->sy, sx = P->sx; const char* e; MAT m = mat_one, inv;
    if (s->lop <= 0.002f) return 1;
    tree_box(p, n, b);
    if (s->filter) { int k = find_i(s->filter, "blur") || find_i(s->filter, "shadow") ? 40 : 0; b[0] -= k; b[1] -= k; b[2] += k; b[3] += k; }
    if (s->xform)
    {
        float ox = (float)n->w / 2, oy = (float)n->h / 2, v;
        if ((e = s->xorg))
        {
            const char* z = e + slen(e);
            if (find_i(e, "left")) ox = 0;
            if (find_i(e, "right")) ox = (float)n->w;
            if (find_i(e, "top")) oy = 0;
            if (find_i(e, "bottom")) oy = (float)n->h;
            if (numf(&e, z, &v)) { ox = *e == '%' ? v * (float)n->w / 100 : v * p->zoom; while (*e && !is_sp((u8)*e)) ++e; if (numf(&e, z, &v)) oy = *e == '%' ? v * (float)n->h / 100 : v * p->zoom; }
        }
        MAT a = {1, 0, 0, 1, (float)(n->ax - sx) + ox, (float)(n->ay - sy) + oy}, c = {1, 0, 0, 1, -a.e, -a.f};
        m = mat_mul(mat_mul(a, mat_parse(s->xform, s->xform + slen(s->xform), (float)n->w, (float)n->h)), c);
        if (!mat_inv(&m, &inv)) return 1;
    }
    else        /* only what can be seen */
    {
        int k = s->filter ? 60 : 0;
        b[0] = maxi(b[0], full->l + sx - k); b[1] = maxi(b[1], full->t + sy - k); b[2] = mini(b[2], full->r + sx + k); b[3] = mini(b[3], full->b + sy + k);
    }
    int w = b[2] - b[0], h = b[3] - b[1], X = b[0] - sx, Y = b[1] - sy, l, t, r, bt;
    if (w <= 0 || h <= 0) return 1;
    if (w > 4000 || h > 4000 || (long long)w * h > 5000000) return 0;
    /* where it ends up */
    if (s->xform)
    {
        PT q[4] = {mat_pt(&m, (float)X, (float)Y), mat_pt(&m, (float)(X + w), (float)Y), mat_pt(&m, (float)X, (float)(Y + h)), mat_pt(&m, (float)(X + w), (float)(Y + h))};
        float a[4] = {1e9f, 1e9f, -1e9f, -1e9f};
        for (int i = 0; i < 4; ++i) { if (q[i].x < a[0]) a[0] = q[i].x; if (q[i].y < a[1]) a[1] = q[i].y; if (q[i].x > a[2]) a[2] = q[i].x; if (q[i].y > a[3]) a[3] = q[i].y; }
        for (int i = 0; i < 4; ++i) a[i] = bound(a[i], 1e6f);
        l = (int)a[0] - 1; t = (int)a[1] - 1; r = (int)a[2] + 2; bt = (int)a[3] + 2;
    }
    else { l = X; t = Y; r = X + w; bt = Y + h; }
    PAINT c = *P; set_clip(&c, full, n);
    l = maxi(l, c.l); t = maxi(t, c.t); r = mini(r, c.r); bt = mini(bt, c.b);
    if (l >= r || t >= bt) return 1;
    u32* k = (u32*)malloc((unsigned)(w * h) * 8U);
    if (!k) return 0;
    u32* wh = k + w * h;
    /* On black and on white: the difference tells how transparent each pixel is */
    for (int i = 0; i < w * h; ++i) { k[i] = 0xFF000000; wh[i] = 0xFFFFFFFF; }
    for (int pass = 0; pass < 2; ++pass)
    {
        PAINT Q = *P; Q.px = pass ? wh : k; Q.w = w; Q.h = h; Q.stride = w; Q.sx = b[0]; Q.sy = b[1]; Q.l = Q.t = 0; Q.r = w; Q.b = h; Q.free = n; Q.noBack = 1;
        PAINT F = Q; paint_inner(&Q, &F, n, depth);
    }
    for (int i = 0; i < w * h; ++i)
    {
        int a = 255 - ((int)(wh[i] >> 8 & 255) - (int)(k[i] >> 8 & 255)), mx = maxi(maxi((int)(k[i] >> 16 & 255), (int)(k[i] >> 8 & 255)), (int)(k[i] & 255));
        k[i] = (k[i] & 0xFFFFFF) | (u32)maxi(mx, maxi(0, mini(255, a))) << 24;
    }
    if (s->filter) filter_px(p, k, w, h, s->filter, s->color);
    if (s->clipp) clip_px(k, w, h, s->clipp, (float)(n->ax - b[0]), (float)(n->ay - b[1]), (float)n->w, (float)n->h);
    if (s->mkv.img)     /* only where the mask is */
    {
        DST box = {n->ax - b[0], n->ay - b[1], n->w, n->h}; u32* q = bg_pixels(P, s->mkl, 0, n, box, 0, 0, w, h, 1, 0);
        for (int i = 0; q && i < w * h; ++i) if (q[i] >> 24 < 255) k[i] = lerp4(0, k[i], (q[i] >> 24) + (q[i] >> 31));
        if (q) free(q);
    }
    u32 op = (u32)(s->lop * 256 + 0.5f);
    for (int y = t; y < bt; ++y) for (int x = l; x < r; ++x)
    {
        u32 v, *d = P->px + y * P->stride + x;
        if (!s->xform) v = k[(y - Y) * w + x - X];
        else
        {
            PT q = mat_pt(&inv, (float)x + 0.5f, (float)y + 0.5f); float fx = q.x - (float)X - 0.5f, fy = q.y - (float)Y - 0.5f;
            if (fx <= -1 || fy <= -1 || fx >= (float)w || fy >= (float)h) continue;
            int ix = (int)(fx + 1) - 1, iy = (int)(fy + 1) - 1; u32 tx = (u32)((fx - (float)ix) * 256), ty = (u32)((fy - (float)iy) * 256);
            #define AT(i, j) ((i) >= 0 && (j) >= 0 && (i) < w && (j) < h ? k[(j) * w + (i)] : 0)
            v = lerp4(lerp4(AT(ix, iy), AT(ix + 1, iy), tx), lerp4(AT(ix, iy + 1), AT(ix + 1, iy + 1), tx), ty);
            #undef AT
        }
        if (op < 256) v = lerp4(0, v, op);
        u32 a = v >> 24;
        if (!a) continue;
        if (s->blend) { *d = blend1(s->blend, *d, v, a); continue; }
        *d = a == 255 ? v : 0xFF000000 | ((v & 0xFFFFFF) + ((((*d & 0xFF00FF) * (255 - a) >> 8) & 0xFF00FF) | (((*d & 0xFF00) * (255 - a) >> 8) & 0xFF00)));
    }
    free(k);
    return 1;
}
static void backdrop(PAINT* P, const NODE* n, int x, int y, int rad)
{
    int l = maxi(x, P->l), t = maxi(y, P->t), r = mini(x + n->w, P->r), b = mini(y + n->h, P->b), g = 24, L = maxi(0, l - g), T = maxi(0, t - g), R = mini(P->w, r + g), B = mini(P->h, b + g), w = R - L, h = B - T;
    if (l >= r || t >= b || P->noBack) return;
    u32* k = (u32*)malloc((unsigned)(w * h) * 4U);
    if (!k) return;
    for (int j = 0; j < h; ++j) memcpy(k + j * w, P->px + (T + j) * P->stride + L, (unsigned)w * 4U);
    filter_px(P->p, k, w, h, n->st->back, 0);
    for (int j = t; j < b; ++j) for (int i = l; i < r; ++i)
    {
        u32 v = k[(j - T) * w + i - L], *d = P->px + j * P->stride + i, a = v >> 24, c = v;
        if (a && a < 255) c = mini(255, (int)((v >> 16 & 255) * 255 / a)) << 16 | mini(255, (int)((v >> 8 & 255) * 255 / a)) << 8 | mini(255, (int)((v & 255) * 255 / a));
        *d = mix(*d, c, rad ? round_cov(i - x, j - y, n->w, n->h, rad) : 255);
    }
    free(k);
}

/* ============================================================ animations */
static float ease_curve(float x1, float y1, float x2, float y2, float x)
{
    float lo = 0, hi = 1, t = x;
    for (int i = 0; i < 18; ++i) { float u = 1 - t, v = 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t; if (v < x) lo = t; else hi = t; t = (lo + hi) / 2; }
    float u = 1 - t;
    return 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t;
}
static float ease_at(const char* e, float t)
{
    float v[4]; int k = 0;
    if (!e || starts(e, "ease-in-out")) { if (e) return ease_curve(0.42f, 0, 0.58f, 1, t); return ease_curve(0.25f, 0.1f, 0.25f, 1, t); }
    if (starts(e, "linear")) return t;
    if (starts(e, "ease-in")) return ease_curve(0.42f, 0, 1, 1, t);
    if (starts(e, "ease-out")) return ease_curve(0, 0, 0.58f, 1, t);
    if (starts(e, "step-start")) return 1;
    if (starts(e, "step-end")) return t >= 1 ? 1.0f : 0;
    if (starts(e, "steps(")) { const char* s = e + 6; if (!numf(&s, e + slen(e), &v[0]) || v[0] < 1) return t; int n = (int)v[0], up = !!find_i(s, "start"); return (float)mini(n, (int)(t * (float)n) + up) / (float)n; }
    if (starts(e, "cubic-bezier(")) { const char* s = e + 13; while (k < 4 && numf(&s, e + slen(e), &v[k])) ++k; if (k == 4) return ease_curve(v[0], v[1], v[2], v[3], t); }
    return ease_curve(0.25f, 0.1f, 0.25f, 1, t);
}
/* The value between a and b: numbers and colours change, everything else has to be the same */
static const char* value_between(CX* c, const char* a, const char* b, float t, int depth)
{
    WL_PAGE* p = c->p; char o[700]; int n = 0; u32 ca, cb; float x, y;
    if (t <= 0) return a;
    if (t >= 1) return b;
    if (color_of(c, a, &ca) && color_of(c, b, &cb))
    {
        int v[4]; for (int k = 0; k < 4; ++k) v[k] = (int)((float)(ca >> (k * 8) & 255) * (1 - t) + (float)(cb >> (k * 8) & 255) * t + 0.5f);
        n = snprintf(o, sizeof(o), "rgba(%d,%d,%d,%d.%03d)", v[2], v[1], v[0], v[3] / 255, v[3] == 255 ? 0 : v[3] * 1000 / 255);
        return pstr(p->am, o, n);
    }
    if (!depth && (ieq(a, "none") != ieq(b, "none")))        /* "none" is the same list with 0, or 1 for scale() */
    {
        const char* s = ieq(a, "none") ? b : a; int one = 0; const char* e = s + slen(s);
        while (s < e && n < 600)
        {
            if (is_name((u8)*s) && !is_digit(*s) && *s != '-') { one = starts(s, "scale") || starts(s, "bright") || starts(s, "contrast") || starts(s, "satur") || starts(s, "opac"); while (s < e && is_name((u8)*s) && n < 600) o[n++] = *s++; continue; }
            if (numf(&s, e, &x)) { o[n++] = ' '; o[n++] = one ? '1' : '0'; continue; }
            o[n++] = *s++;
        }
        const char* z = pstr(p->am, o, n);
        return ieq(a, "none") ? value_between(c, z, b, t, 1) : value_between(c, a, z, t, 1);
    }
    const char *s = a, *q = b, *se = a + slen(a), *qe = b + slen(b);
    while (s < se && q < qe && n < 640)
    {
        while (s < se && is_sp((u8)*s)) ++s;
        while (q < qe && is_sp((u8)*q)) ++q;
        const char *s0 = s, *q0 = q;
        if ((is_digit(*s) || *s == '.' || *s == '-' || *s == '+') && numf(&s, se, &x) && numf(&q, qe, &y))
        {
            const char *u = q, *w = s;
            while (q < qe && (is_name((u8)*q) || *q == '%')) ++q;
            while (s < se && (is_name((u8)*s) || *s == '%')) ++s;
            float v = x + (y - x) * t; int neg = v < 0; if (neg) v = -v;
            if (q == u && y == 0) { u = w; }
            int ul = u == w ? (int)(s - w) : (int)(q - u), wh = (int)v;
            n += snprintf(o + n, 60, "%s%d.%04d%.*s ", neg ? "-" : "", wh, (int)((v - (float)wh) * 10000), mini(ul, 8), u);
            continue;
        }
        s = s0; q = q0;
        if (low(*s) != low(*q)) return t < 0.5f ? a : b;
        o[n++] = *s++; ++q;
    }
    return s >= se && q >= qe ? pstr(p->am, o, n) : t < 0.5f ? a : b;
}
static int paint_only(int prop) { return prop == PR_TRANSFORM || prop == PR_OPAC || prop == PR_FILTER || prop == PR_BGC || prop == PR_SHADOW || prop == PR_BC || prop == PR_BGP || prop == PR_CLIP; }

/* Puts the state of the animation into the style of n. Returns 0 at the end, 1 only drawing, 2 layout. */
static int anim_node(WL_PAGE* p, NODE* n)
{
    STYLE* s = n->st; KEYS* kf = p->keys; int r = 1; const STYLE base = *n->stb; char nam[64]; const char* v = base.aname;
    if (!word(&v, nam, sizeof(nam))) return 0;
    { char* z = nam; while (*z && *z != ',') ++z; *z = 0; }
    while (kf && !ieq(kf->name, nam)) kf = kf->next;
    *s = base;
    if (!kf || !(base.adur > 0)) return 0;
    if (n->anN != nm(p, nam)) { n->anN = nm(p, nam); n->anT = p->now; }
    float t = ((float)(int)(p->now - n->anT) / 1000 - base.adelay) / base.adur, it = base.aiter < 0 ? 1e9f : base.aiter; int loop, back;
    if (base.apause && t > 0) t = base.adelay < 0 ? -base.adelay / base.adur : 0;
    if (t < 0) { if (!(base.afill & 2)) return 1; t = 0; loop = 0; }
    else if (t >= it) { r = 0; if (!(base.afill & 1)) return 0; loop = (int)it; t = it - (float)loop; if (t == 0 && loop) { --loop; t = 1; } }
    else { loop = (int)t; t -= (float)loop; }
    back = base.adir == 1 || (base.adir == 2 && (loop & 1)) || (base.adir == 3 && !(loop & 1));
    if (back) t = 1 - t;
    CX c = {p, s, n->parent ? n->parent->st : 0, 1};
    for (KEYSTEP* k = kf->step; k; k = k->next) for (DECL* d = k->decl; d; d = d->next)
    {
        if (d->prop < 0 || d->prop == PR_AEASE) continue;
        const DECL *a = 0, *b = 0; float ta = -1, tb = 2; const char* ez = base.aease; int first = 1;
        for (KEYSTEP* q = kf->step; q; q = q->next) for (DECL* e = q->decl; e; e = e->next)
            if (e->prop == d->prop)
            {
                if (first && e != d) goto next;     /* every property once */
                first = 0;
                if (q->at <= t && q->at >= ta) { a = e; ta = q->at; for (DECL* z = q->decl; z; z = z->next) if (z->prop == PR_AEASE) ez = z->val; }
                if (q->at > t && q->at < tb) { b = e; tb = q->at; }
            }
        if (!paint_only(d->prop) && r == 1) r = 2;
        char num[40]; const char *va = a ? a->val : 0, *vb = b ? b->val : 0;
        for (int side = 0; side < 2; ++side)        /* without a step at 0% or 100% the normal style counts */
        {
            if (side ? vb != 0 : va != 0) continue;
            const char* z = "none"; u32 col = d->prop == PR_BGC ? base.bg : base.color;
            if (d->prop == PR_OPAC) { snprintf(num, sizeof(num), "%d.%03d", (int)base.lop, (int)(base.lop * 1000) % 1000); z = pstr(p->am, num, slen(num)); }
            else if (d->prop == PR_BGC || d->prop == PR_COLOR) { snprintf(num, sizeof(num), "rgba(%d,%d,%d,%d.%02d)", (int)(col >> 16 & 255), (int)(col >> 8 & 255), (int)(col & 255), (int)(col >> 24) / 255, (int)(col >> 24) % 255 * 100 / 255); z = pstr(p->am, num, slen(num)); }
            else if (d->prop == PR_TRANSFORM) z = base.xform ? base.xform : "none";
            else if (d->prop == PR_FILTER) z = base.filter ? base.filter : "none";
            else z = side ? va : vb;
            if (side) { vb = z; if (tb > 1) tb = 1; } else { va = z; if (ta < 0) ta = 0; }
        }
        if (va && vb)
        {
            float u = tb > ta ? (t - ta) / (tb - ta) : 1;
            const char* x = value_between(&c, var_expand(&c, va, 0) ? var_expand(&c, va, 0) : va, var_expand(&c, vb, 0) ? var_expand(&c, vb, 0) : vb, back ? 1 - ease_at(ez, 1 - u) : ease_at(ez, u), 0);
            apply(&c, d->prop, x);
        }
        next:;
    }
    if (s->bgdirty) { bg_make(&c); bg_slots(p, s); }
    return r;
}
/* Called with the time; 0 nothing changed, 1 has to be painted, 2 the layout changed as well */
/* Where a transition is now: writes it into the style, 0 when it has arrived */
static int trans_now(WL_PAGE* p, NODE* n)
{
    STYLE* s = n->st; TRANS* t = n->tr; float k = s->trd > 0 ? ((float)(int)(p->now - t->t0) / 1000 - s->trw) / s->trd : 1;
    if (k >= 1) { t->on = 0; s->lop = t->op[1]; s->color = t->col[1]; s->bg = t->bg[1]; if (t->xf[0] != t->xf[1]) s->xform = t->xf[1]; return 0; }
    k = k < 0 ? 0 : ease_at(s->trez, k);
    CX c = {p, s, n->parent ? n->parent->st : 0, 1};
    if (t->xf[0] != t->xf[1]) { s->tx.set = s->ty.set = 0; s->tx.v = s->tx.p = s->ty.v = s->ty.p = 0; }
    s->lop = t->op[0] + (t->op[1] - t->op[0]) * k;
    if (s->lop < 0) s->lop = 0;
    if (s->lop > 1) s->lop = 1;
    u32 q = (u32)(k < 0 ? 0 : k > 1 ? 256 : k * 256);
    if (t->col[0] != t->col[1]) s->color = lerp4(t->col[0], t->col[1], q);
    if (t->bg[0] != t->bg[1]) { u32 a = t->bg[0], b = t->bg[1]; if (!(a >> 24)) a = b & 0xFFFFFF; else if (!(b >> 24)) b = a & 0xFFFFFF; s->bg = lerp4(a, b, q); }
    if (t->xf[0] != t->xf[1]) { const char* v = value_between(&c, t->xf[0] ? t->xf[0] : "none", t->xf[1] ? t->xf[1] : "none", k, 0); s->xform = v && !ieq(v, "none") ? v : 0; }
    return 1;
}
/* The new style of a node is known: starts a transition when it differs from what is shown */
static int trans_style(WL_PAGE* p, NODE* n)
{
    STYLE* s = n->st; TRANS* t = n->tr; const char* xf = 0; char o[420]; STYLE to = *s;
    if (s->trm & 2 && (s->xform || s->tx.set || s->ty.set))
    {
        int k = 0; o[0] = 0;
        if (s->tx.set || s->ty.set) k = snprintf(o, sizeof(o), "translate(%dpx,%dpx) translate(%d%%,%d%%) ", (int)s->tx.v, (int)s->ty.v, (int)s->tx.p, (int)s->ty.p);
        snprintf(o + k, sizeof(o) - (unsigned)k, "%.200s", s->xform ? s->xform : "");
        if ((s->tx.set && (s->tx.v != 0 || s->tx.p != 0)) || (s->ty.set && (s->ty.v != 0 || s->ty.p != 0)) || s->xform) xf = nm(p, o);
    }
    if (!t) { t = n->tr = (TRANS*)pmem(p, sizeof(TRANS)); if (!t) return 0; memset(t, 0, sizeof(*t)); }
    int m = s->trd > 0 ? s->trm : 0, diff = !t->have ? 0 : (m & 1 && t->op[1] != s->lop) | (m & 2 && t->xf[1] != xf) | (m & 4 && t->col[1] != s->color) | (m & 8 && t->bg[1] != s->bg);
    if (diff && m)
    {
        if (t->on) { trans_now(p, n); t->op[0] = s->lop; t->col[0] = s->color; t->bg[0] = s->bg; t->xf[0] = s->xform && slen(s->xform) < 400 ? nm(p, s->xform) : 0; *s = to; }
        else { t->op[0] = t->op[1]; t->col[0] = t->col[1]; t->bg[0] = t->bg[1]; t->xf[0] = t->xf[1]; }
        if (!(m & 1)) t->op[0] = s->lop;
        if (!(m & 2)) t->xf[0] = xf;
        if (!(m & 4)) t->col[0] = s->color;
        if (!(m & 8)) t->bg[0] = s->bg;
        t->on = 1; t->t0 = p->now;
    }
    if (!t->on || !m || !diff) { if (!m) t->on = 0; }
    t->op[1] = s->lop; t->col[1] = s->color; t->bg[1] = s->bg; t->xf[1] = xf; t->have = 1;
    if (!t->on) return 0;
    if (trans_now(p, n)) return 1;
    *s = to;
    return 0;
}
int wl_tick(WL_PAGE* p, unsigned ms)
{
    if (!p) return 0;
    p->now = ms;
    int r = 0;
    for (int i = 0; i < p->nframe; ++i) if (p->frame[i].sub && p->frame[i].n->st) r = maxi(r, !!wl_tick(p->frame[i].sub, ms));
    if (p->dirty || !p->nanim) return r;
    if (p->anmTicks++ > 3000) { p->anmTicks = 0; p->dirty = maxi(p->dirty, 1); return 2; }
    int lay2 = 0, k = 0;
    chunk_free(&p->anm); p->am = &p->anm;
    for (int i = 0; i < p->nanim; ++i)
    {
        NODE* n = p->anim[i]; int moving = !n->st->aname && n->tr, a = moving ? trans_now(p, n) : anim_node(p, n);
        if (a == 2) lay2 = 1;
        if (a) p->anim[k++] = n; else if (!moving && !n->anEnd) { n->anEnd = 1; if (p->nended < 32) p->ended[p->nended++] = n; }
        r = maxi(r, 1);
    }
    /* Finished ones keep their last state in the memory that is freed above: settle them with a new layout */
    if (k != p->nanim) lay2 = 1;
    { int gone = k != p->nanim; p->nanim = k; if (gone) { p->dirty = maxi(p->dirty, 1); return 2; } }
    if (lay2 && (0 && k != p->nanim || ms - p->layT >= maxi(120, (int)p->layMs * 4))) { p->dirty = maxi(p->dirty, 1); return 2; }
    return r;
}

/* ============================================================ pages inside the page */
static int handle(WL_PAGE* p, NODE* n);
int wl_ended(WL_PAGE* p) { return p && p->nended ? handle(p, p->ended[--p->nended]) : 0; }
int wl_frame_next(WL_PAGE* p, char* out, int cap)
{
    for (int i = 0; p && i < p->nframe; ++i)
    {
        FRAME* f = &p->frame[i]; const char *d, *s;
        if (f->state || !f->n->st || !f->n->parent || f->n->w < 20 || f->n->h < 20) continue;
        f->state = 1;
        if (f->n->img) { f->state = 3; continue; }       /* a video: opened by a click */
        if ((d = attr_of(f->n, "srcdoc"))) { f->sub = wl_create(d, (unsigned)slen(d), p->dark); if (f->sub) f->sub->inner = 1; f->state = 2; copy_out(f->url, sizeof(f->url), ""); continue; }
        s = attr_of(f->n, "src");
        if (!s || !*s) s = attr_of(f->n, "data-src");
        if (!s || !*s || starts(s, "about:") || starts(s, "javascript:") || starts(s, "data:")) { f->state = 3; continue; }
        copy_out(out, cap, s);
        return i;
    }
    return -1;
}
void wl_frame_set(WL_PAGE* p, int i, const char* html, unsigned len, const char* url)
{
    if (!p || i < 0 || i >= p->nframe) return;
    FRAME* f = &p->frame[i];
    if (f->sub) wl_destroy(f->sub);
    f->sub = html && !p->inner ? wl_create(html, len, p->dark) : 0; f->state = f->sub ? 2 : 3; f->scroll = 0; f->sheet = 0;
    if (f->sub) f->sub->inner = 1;
    copy_out(f->url, sizeof(f->url), url);
}
WL_PAGE* wl_frame(WL_PAGE* p, int i, const char** url, int** sheet)
{
    if (!p || i < 0 || i >= p->nframe) return 0;
    if (url) *url = p->frame[i].url;
    if (sheet) *sheet = &p->frame[i].sheet;
    return p->frame[i].sub;
}
int wl_frames(const WL_PAGE* p) { return p ? p->nframe : 0; }
static FRAME* frame_of(WL_PAGE* p, const NODE* n) { return n->frm && n->frm <= p->nframe && p->frame[n->frm - 1].sub ? &p->frame[n->frm - 1] : 0; }

static int paint_frame(PAINT* P, NODE* n, int cx, int cy, int cw, int ch)
{
    FRAME* f = frame_of(P->p, n);
    if (!f) return 0;
    f->sub->zoom = P->p->zoom; f->sub->now = P->p->now;
    int h = wl_layout(f->sub, cw, ch); u32* k = (u32*)malloc((unsigned)(cw * ch) * 4U);
    f->scroll = maxi(0, mini(f->scroll, h - ch));
    if (!k) return 1;
    wl_paint(f->sub, k, cw, ch, cw, f->scroll, 0);
    for (int j = maxi(cy, P->t); j < mini(cy + ch, P->b); ++j) for (int i = maxi(cx, P->l); i < mini(cx + cw, P->r); ++i) P->px[j * P->stride + i] = mix(P->px[j * P->stride + i], k[(j - cy) * cw + i - cx], (int)(n->st->opac * 255));
    free(k);
    if (h > ch) { int len = maxi(16, ch * ch / h); fill(P, cx + cw - 8, cy + (int)((float)(ch - len) * (float)f->scroll / (float)(h - ch)), 6, len, 0x80606060, 3, 1); }
    return 1;
}
