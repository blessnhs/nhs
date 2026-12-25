/* web_layout_canvas.h - drawing of <canvas>, with the shapes, lines and colours of web_layout_svg.h.
 * Part of web_layout.c. Pixels are premultiplied. The script side (js_dom2.js) keeps the state and the path; paths arrive in
 * canvas pixels. What the numbers of `s` mean: 0-5 matrix, 6 alpha, 7 how to combine, 8 even-odd, 9 line width, 10 cap, 11 join,
 * 12 miter, 13 dash offset, 14 dashes, 15-22 dash, 23 font size, 24 bold, 25 align, 26 baseline, 27-30 clip box, 31 clip shape,
 * 32 shadow colour, 33 blur, 34-35 offset, 36-43 numbers of the call, 44 smooth or first */
enum { CV_FILL, CV_STROKE, CV_TEXT, CV_STROKETEXT, CV_IMAGE, CV_CLIP, CV_MEASURE, CV_COLOR, CV_FILLRECT, CV_CLEARRECT };
enum { CO_OVER, CO_IN, CO_OUT, CO_ATOP, CO_DOVER, CO_DIN, CO_DOUT, CO_DATOP, CO_LIGHTER, CO_COPY, CO_XOR, CO_MULTIPLY, CO_SCREEN, CO_DARKEN, CO_LIGHTEN, CO_DIFF, CO_OVERLAY };

static u32 cv_mul(u32 c, u32 a) { return a >= 255 ? c : ((((c & 0xFF00FF) * a + 0x800080) >> 8) & 0xFF00FF) | (((c >> 8 & 0xFF00FF) * a + 0x800080) & 0xFF00FF00); }
static u32 cv_combine(u32 d, u32 s, int op)
{
    u32 sa = s >> 24, da = d >> 24, fs = 255, fd = 255 - sa;
    switch (op)
    {
        case CO_IN: fs = da; fd = 0; break;
        case CO_OUT: fs = 255 - da; fd = 0; break;
        case CO_ATOP: fs = da; break;
        case CO_DOVER: fs = 255 - da; fd = 255; break;
        case CO_DIN: fs = 0; fd = sa; break;
        case CO_DOUT: fs = 0; break;
        case CO_DATOP: fs = 255 - da; fd = sa; break;
        case CO_LIGHTER: fd = 255; break;
        case CO_COPY: fd = 0; break;
        case CO_XOR: fs = 255 - da; break;
    }
    u32 r = 0;
    for (int b = 0; b < 32; b += 8)
    {
        u32 S = s >> b & 255, D = d >> b & 255, v;
        if (op < CO_MULTIPLY || b == 24) v = (S * fs + D * fd + 127) / 255;
        else
        {
            u32 mixd = op == CO_MULTIPLY ? S * D / 255 : op == CO_SCREEN ? S * da / 255 + D * sa / 255 - S * D / 255
                     : op == CO_DARKEN ? (S * da < D * sa ? S * da : D * sa) / 255 : op == CO_LIGHTEN ? (S * da > D * sa ? S * da : D * sa) / 255
                     : op == CO_DIFF ? (S * da > D * sa ? S * da - D * sa : D * sa - S * da) / 255
                     : 2 * D <= da ? 2 * S * D / 255 : (sa * da - 2 * (da - D) * (sa - (S < sa ? S : sa))) / 255;
            v = mixd + S * (255 - da) / 255 + D * (255 - sa) / 255;
        }
        r |= (v > 255 ? 255 : v) << b;
    }
    return r;
}
/* paint: 0 colour | 1 x1 y1 x2 y2 n (at colour)... | 2 x y r n (at colour)... */
static int cv_shade(SHADE* s, const double* q, int n, const MAT* m)
{
    memset(s, 0, sizeof(*s));
    if (n < 2) return 0;
    if (q[0] < 1) { s->solid = (u32)q[1]; return s->solid >> 24 != 0; }
    int k = q[0] < 2 ? 5 : 4;
    if (n <= k) return 0;
    s->kind = q[0] < 2 ? 1 : 2; s->x1 = (float)q[1]; s->y1 = (float)q[2];
    if (s->kind == 1) { s->x2 = (float)q[3]; s->y2 = (float)q[4]; } else s->r = (float)q[3];
    s->n = mini(16, mini((int)q[k], (n - k - 1) / 2));
    for (int i = 0; i < s->n; ++i) { s->at[i] = (float)q[k + 1 + i * 2]; s->c[i] = (u32)q[k + 2 + i * 2]; }
    return s->n > 0 && mat_inv(m, &s->inv);
}
static void cv_path(SVG* g, PATH* p, const double* v, int n, const MAT* back)
{
    PT c = {0, 0}, st = {0, 0}; int open = 0;
    memset(p, 0, sizeof(*p));
    #define PP(i) mat_pt(back, (float)v[i], (float)v[(i) + 1])
    for (int i = 0; i < n; )
    {
        int op = (int)v[i++];
        if (op == 0 && i + 1 < n) { c = st = PP(i); i += 2; path_sub(g, p); path_pt(g, p, c.x, c.y); open = 1; }
        else if (op == 1 && i + 1 < n) { if (!open) { path_sub(g, p); path_pt(g, p, st.x, st.y); open = 1; } c = PP(i); i += 2; path_pt(g, p, c.x, c.y); }
        else if (op == 2 && i + 5 < n) { PT a = PP(i), b = PP(i + 2), e = PP(i + 4); i += 6; if (!open) { path_sub(g, p); path_pt(g, p, st.x, st.y); open = 1; } path_cubic(g, p, c, a, b, e, mat_scale(back) > 0 ? 1 / mat_scale(back) : 1); c = e; }
        else if (op == 3) { if (open) { path_pt(g, p, st.x, st.y); c = st; open = 0; } }
        else break;
    }
    #undef PP
}
static void cv_edges(SVG* g, const PATH* p) { for (int i = 0; i < p->nsub; ++i) { int a = p->sub[i], n = (i + 1 < p->nsub ? p->sub[i + 1] : p->n) - a; if (n > 2) poly_add(g, &mat_one, p->v + a, n, 0); } }
static void cv_blur(u32* px, int w, int h, int r)
{
    u32* t = r > 0 ? (u32*)malloc((unsigned)maxi(w, h) * 4U) : 0;
    if (!t) return;
    for (int pass = 0; pass < 4; ++pass)        /* only the alpha counts */
    {
        int across = !(pass & 1), n = across ? w : h, lines = across ? h : w, step = across ? 1 : w; u32 k = (u32)(2 * r + 1);
        for (int l = 0; l < lines; ++l)
        {
            u32* q = px + (across ? l * w : l); u32 sum = 0;
            for (int i = 0; i < n; ++i) t[i] = q[i * step] >> 24;
            for (int i = 0; i <= r && i < n; ++i) sum += t[i];
            for (int i = 0; i < n; ++i) { q[i * step] = sum / k << 24; if (i + r + 1 < n) sum += t[i + r + 1]; if (i - r >= 0) sum -= t[i - r]; }
        }
    }
    free(t);
}
static u32 cv_sample(const u32* s, int w, int h, float x, float y, float kx, float ky, int smooth, int wrap)
{
    #define AT(a, b) (wrap ? s[(((b) % h + h) % h) * w + ((a) % w + w) % w] : (a) < 0 || (b) < 0 || (a) >= w || (b) >= h ? s[maxi(0, mini(h - 1, (b))) * w + maxi(0, mini(w - 1, (a)))] : s[(b) * w + (a)])
    #define FL(v) ((int)(v) - ((v) < 0 && (float)(int)(v) != (v)))
    if (smooth && (kx > 1.5f || ky > 1.5f))      /* made smaller: the mean of what lies under the pixel */
    {
        int nx = maxi(1, mini(5, (int)(kx + 0.5f))), ny = maxi(1, mini(5, (int)(ky + 0.5f))); u32 q[4] = {0, 0, 0, 0}, n = (u32)(nx * ny), r = 0;
        for (int j = 0; j < ny; ++j) for (int i = 0; i < nx; ++i)
        { float a = x + (((float)i + 0.5f) / (float)nx - 0.5f) * kx, b = y + (((float)j + 0.5f) / (float)ny - 0.5f) * ky; u32 c = AT(FL(a), FL(b)); for (int k = 0; k < 4; ++k) q[k] += c >> (k * 8) & 255; }
        for (int k = 0; k < 4; ++k) r |= (q[k] + n / 2) / n << (k * 8);
        return r;
    }
    if (!smooth) return AT(FL(x), FL(y));
    x -= 0.5f; y -= 0.5f;
    int a = FL(x), b = FL(y); u32 fx = (u32)((x - (float)a) * 256), fy = (u32)((y - (float)b) * 256);
    if (!fx && !fy) return AT(a, b);
    return lerp4(lerp4(AT(a, b), AT(a + 1, b), fx), lerp4(AT(a, b + 1), AT(a + 1, b + 1), fx), fy);
    #undef AT
    #undef FL
}
/* Colour argument of a script; 1 when it is one */
static int cv_color(WL_PAGE* p, const char* text, double* out) { STYLE st; CX q; u32 c = 0; memset(&st, 0, sizeof(st)); memset(&q, 0, sizeof(q)); q.p = p; q.s = &st; st.color = 0xFF000000; if (!color_of(&q, text, &c)) return 0; *out = (double)c; return 1; }

int wl_canvas_draw(WL_PAGE* page, unsigned* px, int w, int h, unsigned char** mask, int kind, const double* s, int ns, const double* path, int np, const char* text, const double* paint, int nq, const unsigned* src, int sw, int sh, double* out)
{
    SVG g; SHADE sd; PATH p; SSTY ss; STYLE st; MAT m, inv;
    if (kind == CV_COLOR) return page && text ? cv_color(page, text, out) : 0;
    if (!px || ns < 45 || w <= 0 || h <= 0) return 0;
    memset(&g, 0, sizeof(g)); memset(&ss, 0, sizeof(ss)); memset(&st, 0, sizeof(st)); memset(&p, 0, sizeof(p));
    m.a = (float)s[0]; m.b = (float)s[1]; m.c = (float)s[2]; m.d = (float)s[3]; m.e = (float)s[4]; m.f = (float)s[5];
    float sc = mat_scale(&m), op = (float)s[6]; int comp = (int)s[7], len = text ? slen(text) : 0, tw = 0;
    int cx0 = maxi(0, mini(w, (int)s[27])), cy0 = maxi(0, mini(h, (int)s[28])), cx1 = maxi(cx0, mini(w, (int)s[29])), cy1 = maxi(cy0, mini(h, (int)s[30]));
    if (kind == CV_TEXT || kind == CV_STROKETEXT || kind == CV_MEASURE)
    {
        float x = 0; int o = len;
        st.fs = (float)s[23]; st.wght = (short)(s[24] < 1 ? 400 : (int)s[24] % 10000); st.italic = s[24] >= 10000;
        for (int i = 0; i < len; ++i) if (text[i] == 1) { char fam[256]; int k = mini(i, 255); memcpy(fam, text, (unsigned)k); fam[k] = 0; st.font = fset_of(page, fam, st.wght, st.italic); text += i + 1; len -= i + 1; o = len; break; }
        if (!st.font) st.font = fset_of(page, 0, st.wght, st.italic);
        if (kind != CV_MEASURE) st.fs *= sc > 0 ? sc : 1;
        if (st.fs > 1000) st.fs = 1000;
        if (st.fs < 1) st.fs = 1;
        for (int i = 0, prev = ' '; i < o; ) { int c; i += text_next(text + i, o - i, &st, prev, &c); if (c < 32) c = ' '; x += char_adv(c, prev, &st); prev = c; }
        if (kind == CV_MEASURE) { *out = (double)x; return 1; }
        tw = (int)(x + 0.99f);
    }
    if (kind == CV_CLIP)
    {
        u32* t = (u32*)calloc((unsigned)(w * h), 4);
        if (!t) return 0;
        if (!*mask) *mask = (u8*)malloc((unsigned)(w * h));
        g.px = t; g.w = w; g.h = h; sd.kind = 0; sd.solid = 0xFFFFFFFF; g.budget = 1000000;
        cv_path(&g, &p, path, np, &mat_one); cv_edges(&g, &p); raster(&g, s[8] != 0, &sd, 1);
        if (*mask) for (int i = 0; i < w * h; ++i) { u32 a = t[i] >> 24; (*mask)[i] = (u8)(s[44] ? a : a * (*mask)[i] / 255); }
        free(t); if (g.e) free(g.e); chunk_free(&g.mem);
        return 1;
    }
    if (kind == CV_FILLRECT || kind == CV_CLEARRECT)
    {
        PT a = mat_pt(&m, (float)s[36], (float)s[37]), b = mat_pt(&m, (float)(s[36] + s[38]), (float)(s[37] + s[39])); float q;
        if (a.x > b.x) { q = a.x; a.x = b.x; b.x = q; }
        if (a.y > b.y) { q = a.y; a.y = b.y; b.y = q; }
        #define LIM(v) ((v) < -1e6f ? -1e6f : (v) > 1e6f ? 1e6f : (v))
        int x0 = (int)(LIM(a.x) + 1000000.5f) - 1000000, y0 = (int)(LIM(a.y) + 1000000.5f) - 1000000, x1 = (int)(LIM(b.x) + 1000000.5f) - 1000000, y1 = (int)(LIM(b.y) + 1000000.5f) - 1000000;
        #undef LIM
        int fit = fabs_(a.x - (float)x0) + fabs_(a.y - (float)y0) + fabs_(b.x - (float)x1) + fabs_(b.y - (float)y1) < 0.02f;
        if (m.b == 0 && m.c == 0 && !s[31] && (kind == CV_CLEARRECT || (fit && !comp && !((u32)s[32] >> 24))))
        {
            x0 = maxi(x0, cx0); y0 = maxi(y0, cy0); x1 = mini(x1, cx1); y1 = mini(y1, cy1);
            if (kind == CV_CLEARRECT) { for (int j = y0; j < y1; ++j) if (x1 > x0) memset(px + j * w + x0, 0, (unsigned)(x1 - x0) * 4U); return 1; }
            if (nq > 1 && paint[0] < 3)
            {
                int A = (int)(op * 255 + 0.5f);
                if (!cv_shade(&sd, paint, nq, &m)) return 1;
                for (int j = y0; j < y1; ++j) for (int i = x0; i < x1; ++i) { u32* d = px + j * w + i; *d = over(*d, sd.kind ? shade_at(&sd, (float)i + 0.5f, (float)j + 0.5f) : sd.solid, A); }
                return 1;
            }
        }
        if (kind == CV_CLEARRECT) comp = CO_DOUT;
    }
    /* Straight onto the canvas when nothing else has to be mixed in, else through a layer */
    int whole = !cx0 && !cy0 && cx1 == w && cy1 == h, pattern = nq > 2 && paint[0] >= 3 && kind != CV_IMAGE, layer = !whole || comp || s[31] || ((u32)s[32] >> 24 && kind != CV_CLEARRECT) || pattern;
    g.w = w; g.h = h; g.budget = 3000000;
    if (layer) { g.px = (u32*)calloc((unsigned)(w * h), 4); if (!g.px) return 0; op = pattern ? 1 : op; } else g.px = px;
    if (kind == CV_CLEARRECT || pattern) { memset(&sd, 0, sizeof(sd)); sd.solid = 0xFFFFFFFF; op = 1; }
    else if (kind != CV_IMAGE && !cv_shade(&sd, paint, nq, &m)) { if (layer) free(g.px); return 1; }
    if (kind == CV_FILL) { cv_path(&g, &p, path, np, &mat_one); cv_edges(&g, &p); raster(&g, s[8] != 0, &sd, op); }
    else if (kind == CV_FILLRECT || kind == CV_CLEARRECT)
    {
        float x = (float)s[36], y = (float)s[37], X = x + (float)s[38], Y = y + (float)s[39]; PT v[5] = {{x, y}, {X, y}, {X, Y}, {x, Y}, {x, y}};
        poly_add(&g, &m, v, 5, 0); raster(&g, 0, &sd, op);
    }
    else if (kind == CV_STROKE)
    {
        ss.sw = (float)s[9]; ss.cap = (u8)s[10]; ss.join = (u8)s[11]; ss.miter = (float)s[12]; ss.doff = (float)s[13]; ss.ndash = mini(8, (int)s[14]);
        for (int i = 0; i < ss.ndash; ++i) ss.dash[i] = (float)s[15 + i];
        if (mat_inv(&m, &inv)) { cv_path(&g, &p, path, np, &inv); if (ss.sw * sc < 1 && sc > 0) { op *= ss.sw * sc < 0.3f ? 0.3f : ss.sw * sc; ss.sw = 1 / sc; } stroke_path(&g, &m, &p, &ss); raster(&g, 0, &sd, op); }
    }
    else if (kind == CV_TEXT || kind == CV_STROKETEXT)
    {
        PT q; float x = (float)s[36], y = (float)s[37], dy = s[26] == 1 ? fmet(&st)->asc * 0.92f : s[26] == 2 ? (fmet(&st)->asc - fmet(&st)->desc) / 2 : s[26] == 3 ? -fmet(&st)->desc : 0;
        q = mat_pt(&m, x, y); text_run(&g, &m, q, text, len, &st, s[25] == 1 ? -(float)tw / 2 : s[25] == 2 ? -(float)tw : 0, dy * st.fs, &sd, op);
    }
    else if (kind == CV_IMAGE && src && sw > 0 && sh > 0 && s[38] != 0 && s[39] != 0 && s[42] != 0 && s[43] != 0)
    {
        /* From canvas pixels back into the picture */
        MAT z = {(float)(s[42] / s[38]), 0, 0, (float)(s[43] / s[39]), (float)(s[40] - s[36] * s[42] / s[38]), (float)(s[41] - s[37] * s[43] / s[39])}, k = mat_mul(m, z);
        float sx0 = (float)(s[38] < 0 ? s[36] + s[38] : s[36]), sy0 = (float)(s[39] < 0 ? s[37] + s[39] : s[37]), sx1 = sx0 + (float)(s[38] < 0 ? -s[38] : s[38]), sy1 = sy0 + (float)(s[39] < 0 ? -s[39] : s[39]);
        float bx0 = 1e9f, by0 = 1e9f, bx1 = -1e9f, by1 = -1e9f; PT c[4] = {mat_pt(&k, sx0, sy0), mat_pt(&k, sx1, sy0), mat_pt(&k, sx1, sy1), mat_pt(&k, sx0, sy1)};
        for (int i = 0; i < 4; ++i) { if (c[i].x < bx0) bx0 = c[i].x; if (c[i].x > bx1) bx1 = c[i].x; if (c[i].y < by0) by0 = c[i].y; if (c[i].y > by1) by1 = c[i].y; }
        if (mat_inv(&k, &inv) && bx1 > (float)cx0 && by1 > (float)cy0 && bx0 < (float)cx1 && by0 < (float)cy1)
        {
            float kx = sqrt_(inv.a * inv.a + inv.b * inv.b), ky = sqrt_(inv.c * inv.c + inv.d * inv.d); u32 A = (u32)(op * 255 + 0.5f);
            for (int j = maxi(cy0, (int)by0); j < cy1 && (float)j < by1; ++j) for (int i = maxi(cx0, (int)bx0); i < cx1 && (float)i < bx1; ++i)
            {
                PT a = mat_pt(&inv, (float)i + 0.5f, (float)j + 0.5f);
                if (a.x < sx0 || a.y < sy0 || a.x >= sx1 || a.y >= sy1 || a.x < 0 || a.y < 0 || a.x >= (float)sw || a.y >= (float)sh) continue;
                u32 v = cv_mul(cv_sample(src, sw, sh, a.x, a.y, kx, ky, s[44] != 0, 0), A), *d = g.px + j * w + i;
                *d = layer || v >> 24 == 255 ? v : cv_combine(*d, v, CO_OVER);
            }
        }
    }
    if (pattern && src && sw > 0 && sh > 0 && mat_inv(&m, &inv))
    {
        int rep = (int)paint[1]; u32 A = (u32)(s[6] * 255 + 0.5);
        for (int j = cy0; j < cy1; ++j) for (int i = cx0; i < cx1; ++i)
        {
            u32* d = g.px + j * w + i, c = *d >> 24;
            if (!c) continue;
            PT a = mat_pt(&inv, (float)i + 0.5f, (float)j + 0.5f);
            if ((rep & 1 && (a.x < 0 || a.x >= (float)sw)) || (rep & 2 && (a.y < 0 || a.y >= (float)sh))) { *d = 0; continue; }
            *d = cv_mul(cv_sample(src, sw, sh, a.x, a.y, 1, 1, 1, 1), c * A / 255);
        }
    }
    if (layer)
    {
        u32 shc = kind == CV_CLEARRECT ? 0 : (u32)s[32], *t = 0; const u8* mk = s[31] && mask ? *mask : 0; int ox = (int)s[34], oy = (int)s[35];
        if (shc >> 24 && (t = (u32*)malloc((unsigned)(w * h) * 4U))) { memcpy(t, g.px, (unsigned)(w * h) * 4U); cv_blur(t, w, h, mini(60, (int)(s[33] / 3 + 0.5))); }
        /* These also change the canvas where nothing was drawn */
        int all = comp == CO_IN || comp == CO_OUT || comp == CO_DIN || comp == CO_DATOP || comp == CO_COPY;
        for (int j = cy0; j < cy1; ++j) for (int i = cx0; i < cx1; ++i)
        {
            u32 v = g.px[j * w + i], *d = px + j * w + i, c = mk ? mk[j * w + i] : 255;
            if (!c) continue;
            if (t) { int a = i - ox, b = j - oy; u32 k = a >= 0 && b >= 0 && a < w && b < h ? t[b * w + a] >> 24 : 0; if (k && v >> 24 < 255) { u32 q = over(0, shc | 0xFF000000, (int)(k * (shc >> 24) / 255)); v = cv_combine(q, v, CO_OVER); } }
            if (!v && !all) continue;
            *d = c == 255 ? cv_combine(*d, v, comp) : all ? lerp4(*d, cv_combine(*d, v, comp), c * 257 >> 8) : cv_combine(*d, cv_mul(v, c), comp);
        }
        if (t) free(t);
        free(g.px);
    }
    if (g.e) free(g.e);
    chunk_free(&g.mem);
    return 1;
}
