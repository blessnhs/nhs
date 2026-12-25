/* web_layout_svg.h - part of web_layout.c: draws SVG pictures. Result: premultiplied BGRA. */

typedef struct SN { struct SN *up, *first, *last, *next; const char *name, *tag; int nn, tn; const char* text; int xn; } SN;
typedef struct { float a, b, c, d, e, f; } MAT;            /* x' = a x + c y + e, y' = b x + d y + f */
typedef struct { float x, y; } PT;
typedef struct { PT* v; int n, cap; int* sub; int nsub, capSub; } PATH;     /* sub: start of every part; closed parts end with their first point */
typedef struct { u8 kind; u32 col; const char* id; int idn; } PAINTSRC;     /* 0 none, 1 colour, 2 url(#id) */
typedef struct { PAINTSRC fill, stroke; float sw, op, fop, sop, fs, dash[8], doff, miter; int ndash; u32 color; u8 even, cap, join, anchor, italic, hide, base; short wght; const char* ff; } SSTY;
typedef struct { float x0, y0, x1, y1; int dir; } EDGE;
typedef struct { CHUNK* mem; SN* root; u32* px; int w, h; EDGE* e; int ne, capE; const char* css; int cssn; CX* cx; int budget; } SVG;

static float sqrt_(float v) { float r; if (!(v > 0)) return 0; __asm__("sqrtss %1, %0" : "=x"(r) : "x"(v)); return r; }
static float sin_(float a)
{
    const float pi = 3.14159265f;
    if (a > 1e6f || a < -1e6f) return 0;
    a -= (float)(int)(a / (2 * pi)) * 2 * pi;
    if (a > pi) a -= 2 * pi;
    if (a < -pi) a += 2 * pi;
    if (a > pi / 2) a = pi - a;
    if (a < -pi / 2) a = -pi - a;
    float q = a * a;
    return a * (1 - q / 6 * (1 - q / 20 * (1 - q / 42 * (1 - q / 72))));
}
static float cos_(float a) { return sin_(a + 1.57079633f); }
static float atan2_(float y, float x)
{
    float ax = fabs_(x), ay = fabs_(y), t, r;
    if (ax + ay == 0) return 0;
    t = ax > ay ? ay / ax : ax / ay;
    float q = t * t;
    r = t * (0.99999f - q * (0.33327f - q * (0.19881f - q * (0.13487f - q * (0.08387f - q * (0.03668f - q * 0.00786f))))));
    if (ay > ax) r = 1.57079633f - r;
    if (x < 0) r = 3.14159265f - r;
    return y < 0 ? -r : r;
}
static MAT mat_mul(MAT m, MAT n) { MAT r = {m.a * n.a + m.c * n.b, m.b * n.a + m.d * n.b, m.a * n.c + m.c * n.d, m.b * n.c + m.d * n.d, m.a * n.e + m.c * n.f + m.e, m.b * n.e + m.d * n.f + m.f}; return r; }
static PT mat_pt(const MAT* m, float x, float y) { PT p = {m->a * x + m->c * y + m->e, m->b * x + m->d * y + m->f}; return p; }
static float mat_scale(const MAT* m) { return sqrt_(fabs_(m->a * m->d - m->b * m->c)); }
static int mat_inv(const MAT* m, MAT* o)
{
    float d = m->a * m->d - m->b * m->c;
    if (fabs_(d) < 1e-9f) return 0;
    o->a = m->d / d; o->b = -m->b / d; o->c = -m->c / d; o->d = m->a / d;
    o->e = -(o->a * m->e + o->c * m->f); o->f = -(o->b * m->e + o->d * m->f);
    return 1;
}
static const MAT mat_one = {1, 0, 0, 1, 0, 0};

/* Number with exponent; skips blanks and commas before it. 0 if there is none */
static int numf(const char** s, const char* e, float* out)
{
    const char* q = *s; int neg = 0, any = 0; double v = 0, f = 0.1;
    while (q < e && (is_sp((u8)*q) || *q == ',')) ++q;
    if (q < e && (*q == '-' || *q == '+')) neg = *q++ == '-';
    while (q < e && is_digit(*q)) { v = v * 10 + (*q++ - '0'); any = 1; }
    if (q < e && *q == '.') { ++q; while (q < e && is_digit(*q)) { v += (*q++ - '0') * f; f *= 0.1; any = 1; } }
    if (!any) return 0;
    if (q + 1 < e && (*q == 'e' || *q == 'E') && (is_digit(q[1]) || ((q[1] == '-' || q[1] == '+') && q + 2 < e && is_digit(q[2]))))
    {
        int x = 0, xn = 0; ++q;
        if (*q == '-' || *q == '+') xn = *q++ == '-';
        while (q < e && is_digit(*q)) { if (x < 40) x = x * 10 + *q - '0'; ++q; }
        while (x--) v = xn ? v / 10 : v * 10;
    }
    v = v > 1e7 ? 1e7 : v;
    *out = (float)(neg ? -v : v); *s = q;
    return 1;
}

/* rotate(..) translate(..) ...; also the CSS notation with units. w, h: size for percentages */
static MAT mat_parse(const char* s, const char* e, float w, float h)
{
    MAT m = mat_one;
    while (s < e)
    {
        while (s < e && !is_name((u8)*s)) ++s;
        const char* n = s; float v[16]; int k = 0;
        while (s < e && is_name((u8)*s)) ++s;
        int l = (int)(s - n);
        while (s < e && *s != '(') ++s;
        if (s >= e) break;
        ++s;
        const char* end = s; int deg = 0;
        while (end < e && *end != ')') ++end;
        while (s < end && k < 16 && numf(&s, end, &v[k]))
        {
            if (*s == '%') { v[k] *= (k ? h : w) / 100; if (l > 9 && low(n[9]) == 'y') v[k] *= w ? h / w : 0; ++s; }
            else if (starts(s, "deg")) deg = 1;
            else if (starts(s, "rad")) { v[k] *= 57.29578f; deg = 1; }
            else if (starts(s, "turn")) { v[k] *= 360; deg = 1; }
            else if (starts(s, "grad")) v[k] *= 0.9f;
            else if (starts(s, "em") || starts(s, "rem")) v[k] *= 16;
            while (s < end && is_name((u8)*s)) ++s;
            ++k;
        }
        (void)deg;
        s = end + 1;
        MAT t = mat_one; float r = k ? v[0] * 0.01745329f : 0;
        #define N(x) ieqn(n, l, x)
        if (N("translate") || N("translate3d")) { t.e = k ? v[0] : 0; t.f = k > 1 ? v[1] : 0; }
        else if (N("translatex")) t.e = k ? v[0] : 0;
        else if (N("translatey")) t.f = k ? v[0] : 0;
        else if (N("scale") || N("scale3d")) { t.a = k ? v[0] : 1; t.d = k > 1 ? v[1] : t.a; }
        else if (N("scalex")) t.a = k ? v[0] : 1;
        else if (N("scaley")) t.d = k ? v[0] : 1;
        else if (N("rotate") || N("rotatez"))
        {
            t.a = t.d = cos_(r); t.b = sin_(r); t.c = -t.b;
            if (k > 2) { t.e = v[1] - t.a * v[1] - t.c * v[2]; t.f = v[2] - t.b * v[1] - t.d * v[2]; }
        }
        else if (N("rotatex")) t.d = cos_(r);
        else if (N("rotatey")) t.a = cos_(r);
        else if (N("skewx") || N("skew")) { float c = cos_(r); t.c = fabs_(c) < 1e-3f ? 0 : sin_(r) / c; if (k > 1) { r = v[1] * 0.01745329f; c = cos_(r); t.b = fabs_(c) < 1e-3f ? 0 : sin_(r) / c; } }
        else if (N("skewy")) { float c = cos_(r); t.b = fabs_(c) < 1e-3f ? 0 : sin_(r) / c; }
        else if (N("matrix") && k >= 6) { t.a = v[0]; t.b = v[1]; t.c = v[2]; t.d = v[3]; t.e = v[4]; t.f = v[5]; }
        else if (N("matrix3d") && k >= 16) { t.a = v[0]; t.b = v[1]; t.c = v[4]; t.d = v[5]; t.e = v[12]; t.f = v[13]; }
        #undef N
        m = mat_mul(m, t);
    }
    return m;
}

/* ============================================================ tree */
static const char* sv_attr(const SN* n, const char* name, int* len)
{
    const char *s = n->tag, *e = s + n->tn; int nl = slen(name);
    while (s < e)
    {
        while (s < e && !is_name((u8)*s)) ++s;
        const char* a = s;
        while (s < e && (is_name((u8)*s) || *s == ':' || *s == '.')) ++s;
        int al = (int)(s - a);
        while (s < e && is_sp((u8)*s)) ++s;
        if (s >= e || *s != '=') continue;
        ++s;
        while (s < e && is_sp((u8)*s)) ++s;
        const char* v = s; int vl;
        if (s < e && (*s == '"' || *s == '\'')) { char q = *s++; v = s; while (s < e && *s != q) ++s; vl = (int)(s - v); ++s; }
        else { while (s < e && !is_sp((u8)*s)) ++s; vl = (int)(s - v); }
        if (al > 6 && starts(a, "xlink:")) { a += 6; al -= 6; }
        if (al == nl && ieqn(a, al, name)) { *len = vl; return v; }
    }
    return 0;
}
static SN* sv_parse(SVG* g, const char* s, const char* e)
{
    SN *root = (SN*)chunk_alloc(&g->mem, sizeof(SN)), *cur = root; int count = 0;
    if (!root) return 0;
    root->name = "";
    while (s < e)
    {
        const char* t = s;
        while (s < e && *s != '<') ++s;
        if (s > t && cur != root) { cur->text = cur->text ? cur->text : t; if (!cur->first) cur->xn = (int)(s - cur->text); }
        if (s >= e) break;
        ++s;
        if (starts(s, "!--")) { while (s + 2 < e && !(s[0] == '-' && s[1] == '-' && s[2] == '>')) ++s; s += 3; continue; }
        if (starts(s, "![cdata[")) { const char* a = s + 8; s = a; while (s + 2 < e && !(s[0] == ']' && s[1] == ']' && s[2] == '>')) ++s; cur->text = a; cur->xn = (int)(s - a); s += 3; continue; }
        if (*s == '!' || *s == '?') { while (s < e && *s != '>') ++s; ++s; continue; }
        if (*s == '/')
        {
            const char* a = ++s;
            while (s < e && *s != '>') ++s;
            for (SN* q = cur; q != root; q = q->up) if (ieqn(a, q->nn, q->name) || (s - a >= q->nn && !memcmp(a, q->name, (unsigned)q->nn))) { cur = q->up; break; }
            ++s; continue;
        }
        const char* a = s; char q = 0;
        while (s < e && (q || *s != '>')) { if (q) { if (*s == q) q = 0; } else if (*s == '"' || *s == '\'') q = *s; ++s; }
        SN* n = ++count < 60000 ? (SN*)chunk_alloc(&g->mem, sizeof(SN)) : 0;
        if (!n) break;
        n->name = a; while (n->nn < s - a && (is_name((u8)a[n->nn]) || a[n->nn] == ':')) ++n->nn;
        for (int i = 0; i < n->nn; ++i) if (n->name[i] == ':') { n->name += i + 1; n->nn -= i + 1; break; }
        n->tag = n->name + n->nn; n->tn = (int)(s - n->tag); n->up = cur;
        if (cur->last) cur->last->next = n; else cur->first = n;
        cur->last = n;
        if (!(s > a && s[-1] == '/')) cur = n;
        ++s;
        if (ieqn(n->name, n->nn, "style")) g->css = s, g->cssn = (int)(e - s);
    }
    return root;
}
static SN* sv_find(SN* n, const char* id, int l, int depth)
{
    int k; const char* v = sv_attr(n, "id", &k);
    if (v && k == l && !memcmp(v, id, (unsigned)l)) return n;
    if (depth < 60) for (SN* q = n->first; q; q = q->next) { SN* r = sv_find(q, id, l, depth + 1); if (r) return r; }
    return 0;
}
static float sv_num(const SN* n, const char* a, float def, float pc)
{
    int l; const char* v = sv_attr(n, a, &l); float x;
    if (!v) return def;
    const char* e = v + l;
    if (!numf(&v, e, &x)) return def;
    return v < e && *v == '%' ? x * pc / 100 : v + 1 < e && *v == 'e' && v[1] == 'm' ? x * 16 : x;
}

/* ============================================================ paths */
static void path_pt(SVG* g, PATH* p, float x, float y)
{
    if (p->n >= p->cap)
    {
        int c = p->cap ? p->cap * 2 : 256; PT* v = c < 2000000 ? (PT*)chunk_alloc(&g->mem, (unsigned)c * sizeof(PT)) : 0;
        if (!v) return;
        if (p->n) memcpy(v, p->v, (unsigned)p->n * sizeof(PT));
        p->v = v; p->cap = c;
    }
    p->v[p->n].x = x; p->v[p->n++].y = y;
}
static void path_sub(SVG* g, PATH* p)
{
    if (p->nsub && p->sub[p->nsub - 1] == p->n) return;
    if (p->nsub >= p->capSub)
    {
        int c = p->capSub ? p->capSub * 2 : 64; int* v = c < 400000 ? (int*)chunk_alloc(&g->mem, (unsigned)c * sizeof(int)) : 0;
        if (!v) return;
        if (p->nsub) memcpy(v, p->sub, (unsigned)p->nsub * sizeof(int));
        p->sub = v; p->capSub = c;
    }
    p->sub[p->nsub++] = p->n;
}
static void path_cubic(SVG* g, PATH* p, PT a, PT b, PT c, PT d, float sc)
{
    float len = (fabs_(b.x - a.x) + fabs_(b.y - a.y) + fabs_(c.x - b.x) + fabs_(c.y - b.y) + fabs_(d.x - c.x) + fabs_(d.y - c.y)) * sc;
    int k = maxi(2, mini(64, (int)sqrt_(len) + 2));
    for (int i = 1; i <= k; ++i)
    {
        float t = (float)i / (float)k, u = 1 - t, A = u * u * u, B = 3 * u * u * t, C = 3 * u * t * t, D = t * t * t;
        path_pt(g, p, A * a.x + B * b.x + C * c.x + D * d.x, A * a.y + B * b.y + C * c.y + D * d.y);
    }
}
static void path_arc(SVG* g, PATH* p, PT a, float rx, float ry, float rot, int large, int sweep, PT b, float sc)
{
    float co = cos_(rot * 0.01745329f), si = sin_(rot * 0.01745329f), dx = (a.x - b.x) / 2, dy = (a.y - b.y) / 2, x1 = co * dx + si * dy, y1 = -si * dx + co * dy;
    rx = fabs_(rx); ry = fabs_(ry);
    if (rx < 1e-6f || ry < 1e-6f) { path_pt(g, p, b.x, b.y); return; }
    float l = x1 * x1 / (rx * rx) + y1 * y1 / (ry * ry);
    if (l > 1) { l = sqrt_(l); rx *= l; ry *= l; }
    float q = rx * rx * y1 * y1 + ry * ry * x1 * x1, k = q > 0 ? (rx * rx * ry * ry - q) / q : 0;
    k = sqrt_(k > 0 ? k : 0) * (large == sweep ? -1.0f : 1.0f);
    float cx1 = k * rx * y1 / ry, cy1 = -k * ry * x1 / rx, cx = co * cx1 - si * cy1 + (a.x + b.x) / 2, cy = si * cx1 + co * cy1 + (a.y + b.y) / 2;
    float t0 = atan2_((y1 - cy1) / ry, (x1 - cx1) / rx), t1 = atan2_((-y1 - cy1) / ry, (-x1 - cx1) / rx), d = t1 - t0;
    if (sweep && d < 0) d += 6.2831853f;
    if (!sweep && d > 0) d -= 6.2831853f;
    int n = maxi(2, mini(180, (int)(fabs_(d) * sqrt_(maxi(1, (int)((rx > ry ? rx : ry) * sc))) * 1.5f) + 2));
    for (int i = 1; i < n; ++i) { float t = t0 + d * (float)i / (float)n, x = rx * cos_(t), y = ry * sin_(t); path_pt(g, p, co * x - si * y + cx, si * x + co * y + cy); }
    path_pt(g, p, b.x, b.y);
}
static void path_d(SVG* g, PATH* p, const char* s, const char* e, float sc)
{
    PT c = {0, 0}, st = {0, 0}, ctl = {0, 0}; char cmd = 0, prev = 0; float v[7];
    while (s < e && p->n < 1000000)
    {
        while (s < e && (is_sp((u8)*s) || *s == ',')) ++s;
        if (s >= e) break;
        if ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z')) cmd = *s++;
        else if (!cmd) { ++s; continue; }
        char u = (char)(cmd & ~32); int rel = cmd >= 'a', need = u == 'Z' ? 0 : u == 'H' || u == 'V' ? 1 : u == 'S' || u == 'Q' ? 4 : u == 'C' ? 6 : u == 'A' ? 7 : 2, k = 0;
        for (; k < need; ++k)
        {
            if (u == 'A' && (k == 3 || k == 4))         /* flags may stand without a space */
            {
                while (s < e && (is_sp((u8)*s) || *s == ',')) ++s;
                if (s >= e || (*s != '0' && *s != '1')) break;
                v[k] = (float)(*s++ - '0'); continue;
            }
            if (!numf(&s, e, &v[k])) break;
        }
        if (k < need) { cmd = 0; if (s < e && !((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z'))) ++s; continue; }
        float ox = rel ? c.x : 0, oy = rel ? c.y : 0;
        if (u == 'M') { path_sub(g, p); c.x = ox + v[0]; c.y = oy + v[1]; st = c; path_pt(g, p, c.x, c.y); cmd = rel ? 'l' : 'L'; }
        else if (u == 'Z') { if (p->n) path_pt(g, p, st.x, st.y); c = st; path_sub(g, p); prev = 'Z'; cmd = 0; continue; }
        else
        {
            if (prev == 'Z') { path_sub(g, p); path_pt(g, p, c.x, c.y); st = c; }
            PT a = c, b, d, z;
            if (u == 'L' || u == 'T') { z.x = ox + v[0]; z.y = oy + v[1]; }
            if (u == 'L') { path_pt(g, p, z.x, z.y); c = z; }
            else if (u == 'H') { c.x = ox + v[0]; path_pt(g, p, c.x, c.y); }
            else if (u == 'V') { c.y = oy + v[0]; path_pt(g, p, c.x, c.y); }
            else if (u == 'C' || u == 'S')
            {
                int o = u == 'C' ? 2 : 0;
                if (o) { b.x = ox + v[0]; b.y = oy + v[1]; } else if (prev == 'C' || prev == 'S') { b.x = 2 * c.x - ctl.x; b.y = 2 * c.y - ctl.y; } else b = c;
                d.x = ox + v[o]; d.y = oy + v[o + 1]; z.x = ox + v[o + 2]; z.y = oy + v[o + 3];
                path_cubic(g, p, a, b, d, z, sc); ctl = d; c = z;
            }
            else if (u == 'Q' || u == 'T')
            {
                if (u == 'Q') { b.x = ox + v[0]; b.y = oy + v[1]; z.x = ox + v[2]; z.y = oy + v[3]; }
                else if (prev == 'Q' || prev == 'T') { b.x = 2 * c.x - ctl.x; b.y = 2 * c.y - ctl.y; } else b = c;
                PT q1 = {a.x + (b.x - a.x) * 2 / 3, a.y + (b.y - a.y) * 2 / 3}, q2 = {z.x + (b.x - z.x) * 2 / 3, z.y + (b.y - z.y) * 2 / 3};
                path_cubic(g, p, a, q1, q2, z, sc); ctl = b; c = z;
            }
            else if (u == 'A') { z.x = ox + v[5]; z.y = oy + v[6]; path_arc(g, p, a, v[0], v[1], v[2], v[3] != 0, v[4] != 0, z, sc); c = z; }
        }
        prev = u;
    }
}

/* ============================================================ filling */
static void edge_add(SVG* g, PT a, PT b)
{
    if (a.y == b.y || !(fabs_(a.x) < 1e6f && fabs_(a.y) < 1e6f && fabs_(b.x) < 1e6f && fabs_(b.y) < 1e6f)) return;
    if (g->ne >= g->capE)
    {
        int c = g->capE ? g->capE * 2 : 1024; EDGE* v = c < 4000000 ? (EDGE*)malloc((unsigned)c * sizeof(EDGE)) : 0;
        if (!v) return;
        if (g->ne) memcpy(v, g->e, (unsigned)g->ne * sizeof(EDGE));
        if (g->e) free(g->e);
        g->e = v; g->capE = c;
    }
    EDGE* e = &g->e[g->ne++];
    if (a.y < b.y) { e->x0 = a.x; e->y0 = a.y; e->x1 = b.x; e->y1 = b.y; e->dir = 1; }
    else { e->x0 = b.x; e->y0 = b.y; e->x1 = a.x; e->y1 = a.y; e->dir = -1; }
}
static void poly_add(SVG* g, const MAT* m, const PT* v, int n, int orient)
{
    float area = 0; PT p0 = mat_pt(m, v[0].x, v[0].y), a = p0;
    if (orient) for (int i = 0; i < n; ++i) { PT q = mat_pt(m, v[i].x, v[i].y), r = mat_pt(m, v[(i + 1) % n].x, v[(i + 1) % n].y); area += q.x * r.y - r.x * q.y; }
    for (int i = 1; i <= n; ++i) { PT b = i < n ? mat_pt(m, v[i].x, v[i].y) : p0; if (area < 0) edge_add(g, b, a); else edge_add(g, a, b); a = b; }
}
typedef struct { int kind, n; u32 c[16]; float at[16]; MAT inv; float x1, y1, x2, y2, r; int spread; u32 solid; } SHADE;   /* 0 solid, 1 linear, 2 radial */
static u32 shade_at(const SHADE* s, float x, float y)
{
    if (!s->kind) return s->solid;
    PT p = mat_pt(&s->inv, x, y); float t;
    if (s->kind == 1) { float dx = s->x2 - s->x1, dy = s->y2 - s->y1, l = dx * dx + dy * dy; t = l > 0 ? ((p.x - s->x1) * dx + (p.y - s->y1) * dy) / l : 1; }
    else { float dx = p.x - s->x1, dy = p.y - s->y1; t = s->r > 0 ? sqrt_(dx * dx + dy * dy) / s->r : 1; }
    if (s->spread) { int k = (int)t - (t < 0); t -= (float)k; if (s->spread == 2 && (k & 1)) t = 1 - t; }
    int i = 0;
    if (t <= s->at[0]) return s->c[0];
    while (i < s->n && t > s->at[i]) ++i;
    if (i >= s->n) return s->c[s->n - 1];
    float d = s->at[i] - s->at[i - 1], k = d > 0 ? (t - s->at[i - 1]) / d : 1; u32 r = 0;
    for (int b = 0; b < 32; b += 8) { float a = (float)(s->c[i - 1] >> b & 255), z = (float)(s->c[i] >> b & 255); r |= (u32)(a + (z - a) * k + 0.5f) << b; }
    return r;
}
/* premultiplied "over" */
static u32 over(u32 d, u32 col, int a)
{
    a = (int)(col >> 24) * a / 255;
    u32 k = 255 - (u32)a, rb = (((d & 0xFF00FF) * k + 0x800080) >> 8) & 0xFF00FF, ag = ((d >> 8 & 0xFF00FF) * k + 0x800080) & 0xFF00FF00;
    if (k == 255) return d;
    if (!k) { rb = 0; ag = 0; }
    u32 r = (col >> 16 & 255) * (u32)a / 255, G = (col >> 8 & 255) * (u32)a / 255, b = (col & 255) * (u32)a / 255;
    return (rb | ag) + ((u32)a << 24 | r << 16 | G << 8 | b);
}
static void raster(SVG* g, int even, const SHADE* sh, float op)
{
    float top = 1e9f, bot = -1e9f; int w = g->w; struct XC { float x; int d; } *xs = 0; float* cov = 0;
    for (int i = 0; i < g->ne; ++i) { if (g->e[i].y0 < top) top = g->e[i].y0; if (g->e[i].y1 > bot) bot = g->e[i].y1; }
    int y0 = maxi(0, (int)top), y1 = mini(g->h, (int)bot + 1);
    if (g->ne && y1 > y0) { xs = (struct XC*)malloc((unsigned)g->ne * sizeof(*xs)); cov = (float*)malloc((unsigned)(w + 2) * sizeof(float)); }
    if (xs && cov)
        for (int y = y0; y < y1; ++y)
        {
            int any = 0;
            memset(cov, 0, (unsigned)(w + 2) * sizeof(float));
            for (int q = 0; q < 4; ++q)
            {
                float sy = (float)y + ((float)q + 0.5f) / 4; int n = 0;
                for (int i = 0; i < g->ne; ++i)
                {
                    EDGE* e = &g->e[i];
                    if (sy < e->y0 || sy >= e->y1) continue;
                    float x = e->x0 + (e->x1 - e->x0) * (sy - e->y0) / (e->y1 - e->y0); int j = n++;
                    for (; j && xs[j - 1].x > x; --j) xs[j] = xs[j - 1];
                    xs[j].x = x; xs[j].d = e->dir;
                }
                int wind = 0;
                for (int i = 0; i + 1 < n; ++i)
                {
                    wind += even ? 1 : xs[i].d;
                    if (even ? !(wind & 1) : !wind) continue;
                    float a = xs[i].x, b = xs[i + 1].x;
                    if (a < 0) a = 0;
                    if (b > (float)w) b = (float)w;
                    if (b <= a) continue;
                    int ia = (int)a, ib = (int)b; any = 1;
                    if (ia == ib) cov[ia] += (b - a) / 4;
                    else { cov[ia] += ((float)(ia + 1) - a) / 4; for (int k = ia + 1; k < ib; ++k) cov[k] += 0.25f; cov[ib] += (b - (float)ib) / 4; }
                }
            }
            if (any) for (int x = 0; x < w; ++x) if (cov[x] > 0.002f)
            {
                u32* d = g->px + y * w + x; float c = cov[x] > 1 ? 1 : cov[x];
                *d = over(*d, shade_at(sh, (float)x + 0.5f, (float)y + 0.5f), (int)(c * op * 255 + 0.5f));
            }
        }
    if (xs) free(xs);
    if (cov) free(cov);
    g->ne = 0;
}
static void disc_add(SVG* g, const MAT* m, PT c, float r, float sc)
{
    PT v[24]; int n = r * sc < 2 ? 8 : r * sc < 8 ? 14 : 24;
    for (int i = 0; i < n; ++i) { float t = 6.2831853f * (float)i / (float)n; v[i].x = c.x + r * cos_(t); v[i].y = c.y + r * sin_(t); }
    poly_add(g, m, v, n, 1);
}
static void stroke_part(SVG* g, const MAT* m, const PT* v, int n, const SSTY* s, int closed)
{
    float r = s->sw / 2, sc = mat_scale(m);
    if (n == 1) { if (s->cap == 1) disc_add(g, m, v[0], r, sc); return; }
    PT pn = {0, 0}, fn = {0, 0}; int have = 0;
    for (int i = 0; i + 1 < n + (closed ? 1 : 0); ++i)
    {
        PT a, b, k; float l;
        if (i + 1 < n)
        {
            a = v[i]; b = v[i + 1]; k.x = b.x - a.x; k.y = b.y - a.y; l = sqrt_(k.x * k.x + k.y * k.y);
            if (l < 1e-6f) continue;
            k.x /= l; k.y /= l;
        }
        else { a = v[0]; k = fn; b = a; l = 0; if (!have) break; }
        if (have)
        {
            float cr = pn.x * k.y - pn.y * k.x, dt = pn.x * k.x + pn.y * k.y;
            if (s->join == 1) { if (dt < 0.999f) disc_add(g, m, a, r, sc); }
            else if (fabs_(cr) > 1e-4f || dt < 0)
            {
                float z = cr > 0 ? 1.0f : -1.0f; PT q[4] = {a, {a.x + pn.y * r * z, a.y - pn.x * r * z}, {a.x + k.y * r * z, a.y - k.x * r * z}}, t; float c2 = (1 + dt) / 2;
                if (!s->join && c2 > 1 / (s->miter * s->miter)) { t.x = (pn.y + k.y) * z; t.y = -(pn.x + k.x) * z; float f = r / (1 + dt); q[3] = q[2]; q[2].x = a.x + t.x * f; q[2].y = a.y + t.y * f; poly_add(g, m, q, 4, 1); }
                else poly_add(g, m, q, 3, 1);
            }
        }
        else fn = k;
        have = 1; pn = k;
        if (l == 0) break;
        if (!closed && s->cap == 2) { if (i == 0) { a.x -= k.x * r; a.y -= k.y * r; } if (i + 2 == n) { b.x += k.x * r; b.y += k.y * r; } }
        if (!closed && s->cap == 1) { if (i == 0) disc_add(g, m, a, r, sc); if (i + 2 == n) disc_add(g, m, b, r, sc); }
        PT q[4] = {{a.x + k.y * r, a.y - k.x * r}, {b.x + k.y * r, b.y - k.x * r}, {b.x - k.y * r, b.y + k.x * r}, {a.x - k.y * r, a.y + k.x * r}};
        poly_add(g, m, q, 4, 1);
    }
}
static void stroke_path(SVG* g, const MAT* m, const PATH* p, const SSTY* s)
{
    for (int i = 0; i < p->nsub; ++i)
    {
        const PT* v = p->v + p->sub[i]; int n = (i + 1 < p->nsub ? p->sub[i + 1] : p->n) - p->sub[i];
        if (n < 1) continue;
        int closed = n > 2 && fabs_(v[0].x - v[n - 1].x) < 1e-4f && fabs_(v[0].y - v[n - 1].y) < 1e-4f; float tot = 0;
        for (int k = 0; k < s->ndash; ++k) tot += s->dash[k];
        if (!(tot * mat_scale(m) > 0.5f)) { stroke_part(g, m, v, n, s, closed); continue; }
        PATH d; memset(&d, 0, sizeof(d)); int k = 0, on = 1; float left, o = s->doff;
        while (o < 0) o += tot * 2;
        while (o > tot * 2) o -= tot * 2;
        while (o >= s->dash[k]) { o -= s->dash[k]; k = (k + 1) % s->ndash; on = !on; if (tot <= 0) break; }
        left = s->dash[k] - o;
        path_pt(g, &d, v[0].x, v[0].y);
        for (int j = 0; j + 1 < n; ++j)
        {
            float dx = v[j + 1].x - v[j].x, dy = v[j + 1].y - v[j].y, l = sqrt_(dx * dx + dy * dy), at = 0;
            while (l - at > left && --g->budget > 0)
            {
                at += left; float x = v[j].x + dx * at / l, y = v[j].y + dy * at / l;
                if (on) { path_pt(g, &d, x, y); stroke_part(g, m, d.v, d.n, s, 0); }
                d.n = 0; path_pt(g, &d, x, y); on = !on; k = (k + 1) % s->ndash; left = s->dash[k];
            }
            left -= l - at; path_pt(g, &d, v[j + 1].x, v[j + 1].y);
        }
        if (on && d.n > 1) stroke_part(g, m, d.v, d.n, s, 0);
    }
}

/* ============================================================ style */
static void sv_color(SVG* g, const char* v, int l, const SSTY* s, PAINTSRC* out)
{
    char t[128]; u32 c; STYLE st; CX cx;
    while (l && is_sp((u8)*v)) { ++v; --l; }
    while (l && is_sp((u8)v[l - 1])) --l;
    if (ieqn(v, l, "none") || ieqn(v, l, "transparent")) { out->kind = 0; return; }
    if (starts(v, "url("))
    {
        const char* e = v + l; v += 4;
        while (v < e && (*v == '#' || *v == '"' || *v == '\'')) ++v;
        const char* q = v;
        while (q < e && *q != ')' && *q != '"' && *q != '\'') ++q;
        out->kind = 2; out->id = v; out->idn = (int)(q - v); return;
    }
    if (ieqn(v, l, "currentcolor")) { out->kind = 1; out->col = s->color; return; }
    l = mini(l, 127); memcpy(t, v, (unsigned)l); t[l] = 0;
    memset(&st, 0, sizeof(st)); st.color = s->color; memset(&cx, 0, sizeof(cx)); cx.p = g->cx ? g->cx->p : 0; cx.s = &st;
    if (color_of(&cx, t, &c)) { out->kind = 1; out->col = c; }
}
static void sv_prop(SVG* g, SSTY* s, const char* n, int nl, const char* v, int l)
{
    const char* e = v + l; float x;
    #define P(q) ieqn(n, nl, q)
    while (v < e && is_sp((u8)*v)) { ++v; --l; }
    if (l <= 0 || starts(v, "inherit")) return;
    if (P("fill")) sv_color(g, v, l, s, &s->fill);
    else if (P("stroke")) sv_color(g, v, l, s, &s->stroke);
    else if (P("color")) { PAINTSRC p = {0}; sv_color(g, v, l, s, &p); if (p.kind == 1) s->color = p.col; }
    else if (P("stroke-width")) { if (numf(&v, e, &x)) s->sw = x; }
    else if (P("opacity")) { if (numf(&v, e, &x)) s->op *= x < 0 ? 0 : v < e && *v == '%' ? x / 100 : x > 1 ? 1 : x; }
    else if (P("fill-opacity")) { if (numf(&v, e, &x)) s->fop = x > 1 ? 1 : x < 0 ? 0 : x; }
    else if (P("stroke-opacity")) { if (numf(&v, e, &x)) s->sop = x > 1 ? 1 : x < 0 ? 0 : x; }
    else if (P("fill-rule")) s->even = starts(v, "evenodd");
    else if (P("stroke-linecap")) s->cap = starts(v, "round") ? 1 : starts(v, "square") ? 2 : 0;
    else if (P("stroke-linejoin")) s->join = starts(v, "round") ? 1 : starts(v, "bevel") ? 2 : 0;
    else if (P("stroke-miterlimit")) { if (numf(&v, e, &x) && x >= 1) s->miter = x; }
    else if (P("stroke-dasharray")) { s->ndash = 0; while (s->ndash < 4 && numf(&v, e, &x)) { s->dash[s->ndash++] = fabs_(x); while (v < e && is_name((u8)*v)) ++v; } if (s->ndash & 1) for (int i = 0, k = s->ndash; i < k; ++i) s->dash[s->ndash++] = s->dash[i]; }
    else if (P("stroke-dashoffset")) { if (numf(&v, e, &x)) s->doff = x; }
    else if (P("font-size")) { if (numf(&v, e, &x)) s->fs = v < e && *v == 'e' ? x * s->fs : v < e && *v == '%' ? x * s->fs / 100 : x; }
    else if (P("font-weight")) s->wght = (short)weight_num(v, e);
    else if (P("font-style")) s->italic = !starts(v, "normal");
    else if (P("font-family")) s->ff = pstr(&g->mem, v, l);
    else if (P("dominant-baseline")) s->base = starts(v, "middle") || starts(v, "central") ? 1 : starts(v, "hanging") || starts(v, "text-before") ? 2 : 0;
    else if (P("text-anchor")) s->anchor = starts(v, "middle") ? 1 : starts(v, "end") ? 2 : 0;
    else if (P("display")) s->hide = starts(v, "none");
    else if (P("visibility")) s->hide = starts(v, "hidden");
    #undef P
}
static void sv_decls(SVG* g, SSTY* s, const char* v, const char* e)
{
    while (v < e)
    {
        const char* n = v; int nl = 0;
        while (n < e && is_sp((u8)*n)) ++n;
        while (n + nl < e && is_name((u8)n[nl])) ++nl;
        v = n + nl;
        while (v < e && *v != ':' && *v != ';') ++v;
        if (v < e && *v == ':') { const char* a = ++v; int d = 0; while (v < e && (d || *v != ';')) { if (*v == '(') ++d; if (*v == ')') --d; ++v; } sv_prop(g, s, n, nl, a, (int)(v - a)); }
        ++v;
    }
}
static void sv_style(SVG* g, SSTY* s, const SN* n)
{
    static const char* const at[] = {"color", "fill", "stroke", "stroke-width", "opacity", "fill-opacity", "stroke-opacity", "fill-rule", "stroke-linecap", "stroke-linejoin", "stroke-miterlimit", "stroke-dasharray", "stroke-dashoffset", "font-size", "font-weight", "text-anchor", "display", "visibility"};
    int l, cl = 0, il = 0; const char* v;
    for (unsigned i = 0; i < sizeof(at) / sizeof(at[0]); ++i) if ((v = sv_attr(n, at[i], &l))) sv_prop(g, s, at[i], slen(at[i]), v, l);
    if (g->css)
    {
        const char *q = g->css, *e = q + g->cssn, *c = sv_attr(n, "class", &cl), *id = sv_attr(n, "id", &il);
        while (q < e && *q != '<')
        {
            const char* a = q; int hit = 0;
            while (q < e && *q != '{' && *q != '<') ++q;
            const char *b = q, *z = q;
            if (q >= e || *q != '{') break;
            while (z < e && *z != '}') ++z;
            while (a < b)           /* only single tags, classes and ids */
            {
                while (a < b && (is_sp((u8)*a) || *a == ',')) ++a;
                char k = a < b ? *a : 0; const char* w = k == '.' || k == '#' ? ++a : a; int wl = 0;
                while (a < b && is_name((u8)*a)) { ++a; ++wl; }
                if (!wl) { ++a; continue; }
                if (k == '.') for (int i = 0; c && i + wl <= cl; ++i) hit |= !memcmp(c + i, w, (unsigned)wl) && (!i || is_sp((u8)c[i - 1])) && (i + wl == cl || is_sp((u8)c[i + wl]));
                else if (k == '#') hit |= id && il == wl && !memcmp(id, w, (unsigned)wl);
                else hit |= n->nn == wl && !memcmp(n->name, w, (unsigned)wl);
            }
            if (hit) sv_decls(g, s, b + 1, z);
            q = z + 1;
        }
    }
    if ((v = sv_attr(n, "style", &l))) sv_decls(g, s, v, v + l);
}

static int make_shade(SVG* g, const PAINTSRC* p, SHADE* s, const MAT* m, const float box[4], const SSTY* st)
{
    memset(s, 0, sizeof(*s));
    if (!p->kind) return 0;
    if (p->kind == 1) { s->solid = p->col; return p->col >> 24 != 0; }
    SN *n = sv_find(g->root, p->id, p->idn, 0), *stops = n; int l;
    if (!n) return 0;
    for (int i = 0; i < 5 && !stops->first; ++i)
    {
        const char* v = sv_attr(stops, "href", &l); SN* q = v && l > 1 && *v == '#' ? sv_find(g->root, v + 1, l - 1, 0) : 0;
        if (!q) break;
        stops = q;
    }
    for (SN* q = stops->first; q && s->n < 16; q = q->next)
    {
        if (!ieqn(q->name, q->nn, "stop")) continue;
        SSTY t = *st; const char *v = sv_attr(q, "stop-color", &l), *y; int yl; float o = sv_num(q, "stop-opacity", 1, 1), x = sv_num(q, "offset", 0, 1);
        t.fill.kind = 1; t.fill.col = 0xFF000000;
        if (v) sv_color(g, v, l, st, &t.fill);
        if ((y = sv_attr(q, "style", &yl)))
            for (const char* z = y; z < y + yl; ++z)
            {
                if (starts(z, "stop-color:")) { const char* w = z + 11; while (w < y + yl && *w != ';') ++w; sv_color(g, z + 11, (int)(w - z - 11), st, &t.fill); }
                if (starts(z, "stop-opacity:")) { const char* w = z + 13; numf(&w, y + yl, &o); }
            }
        u32 c = t.fill.kind ? t.fill.col : 0;
        s->c[s->n] = (c & 0xFFFFFF) | (u32)((float)(c >> 24) * (o < 0 ? 0 : o > 1 ? 1 : o)) << 24;
        s->at[s->n] = s->n && x < s->at[s->n - 1] ? s->at[s->n - 1] : x; ++s->n;
    }
    if (!s->n) return 0;
    const char *u = sv_attr(n, "gradientunits", &l), *t; int user = u && starts(u, "user"); MAT k = *m, b = {box[2], 0, 0, box[3], box[0], box[1]};
    float W = user ? (float)g->w : 1, H = user ? (float)g->h : 1;
    if (!user) k = mat_mul(k, b);
    if ((t = sv_attr(n, "gradienttransform", &l))) k = mat_mul(k, mat_parse(t, t + l, W, H));
    if (!mat_inv(&k, &s->inv)) { s->solid = s->c[s->n - 1]; return 1; }
    if ((t = sv_attr(n, "spreadmethod", &l))) s->spread = starts(t, "repeat") ? 1 : starts(t, "reflect") ? 2 : 0;
    if (ieqn(n->name, n->nn, "radialgradient")) { s->kind = 2; s->x1 = sv_num(n, "cx", W / 2, W); s->y1 = sv_num(n, "cy", H / 2, H); s->r = sv_num(n, "r", W / 2, W); }
    else if (ieqn(n->name, n->nn, "lineargradient")) { s->kind = 1; s->x1 = sv_num(n, "x1", 0, W); s->y1 = sv_num(n, "y1", 0, H); s->x2 = sv_num(n, "x2", W, W); s->y2 = sv_num(n, "y2", 0, H); }
    else return 0;
    return 1;
}
static void draw_path(SVG* g, const MAT* m, PATH* p, const SSTY* s)
{
    SHADE sh; float b[4] = {1e9f, 1e9f, -1e9f, -1e9f};
    for (int i = 0; i < p->n; ++i) { if (p->v[i].x < b[0]) b[0] = p->v[i].x; if (p->v[i].y < b[1]) b[1] = p->v[i].y; if (p->v[i].x > b[2]) b[2] = p->v[i].x; if (p->v[i].y > b[3]) b[3] = p->v[i].y; }
    b[2] -= b[0]; b[3] -= b[1];
    if (!p->n || (g->budget -= p->n) < 0) return;
    if (make_shade(g, &s->fill, &sh, m, b, s))
    {
        for (int i = 0; i < p->nsub; ++i) { int a = p->sub[i], n = (i + 1 < p->nsub ? p->sub[i + 1] : p->n) - a; if (n > 2) poly_add(g, m, p->v + a, n, 0); }
        raster(g, s->even, &sh, s->op * s->fop);
    }
    if (s->sw > 0 && make_shade(g, &s->stroke, &sh, m, b, s)) { stroke_path(g, m, p, s); raster(g, 0, &sh, s->op * s->sop); }
}
/* The same for a colour that is premultiplied already */
static u32 over_p(u32 d, u32 v, float op)
{
    u32 a = (u32)(op * 256 + 0.5f), r = 0, k = 255 - ((v >> 24) * a >> 8);
    for (int i = 0; i < 32; i += 8) { u32 c = ((v >> i & 255) * a >> 8) + (d >> i & 255) * k / 255; r |= (c > 255 ? 255 : c) << i; }
    return r;
}
/* Letters that start at q (canvas pixels), dx dy further along the turned line. st->fs is the size in pixels */
static void text_run(SVG* g, const MAT* m, PT q, const char* b, int o, const STYLE* st, float dx, float dy, const SHADE* sh, float op)
{
    float sc = mat_scale(m), ca = sc > 0 ? m->a / sc : 1, sa = sc > 0 ? m->b / sc : 0, cc = sc > 0 ? m->c / sc : 0, cd = sc > 0 ? m->d / sc : 1; int flat = fabs_(sa) < 0.01f && fabs_(cc) < 0.01f && fabs_(ca - 1) < 0.02f && fabs_(cd - 1) < 0.02f;
    float x0 = dx, det = ca * cd - sa * cc; int prev = ' ';
    if (!(fabs_(det) >= 0.001f) || !(fabs_(q.x) < 1e6f) || !(fabs_(q.y) < 1e6f) || !(fabs_(dx) < 1e6f)) return;
    for (int i = 0; i < o; )
    {
        int c; i += text_next(b + i, o - i, st, prev, &c); if (c < 32) c = ' ';
        float adv = char_adv(c, prev, st); PICK k = *pick(c, st); prev = c;
        float at = q.x + x0 + adv - (k.adv * st->fs + st->lspace) + 4096.0f; int px = (int)(at * 4 + 0.5f), sub = flat && at > 0 ? px & 3 : 0;
        const GLY* gl = c == ' ' || k.how > 1 || at < -60000 ? 0 : gly_of(&k, c, st->fs, sub, sh->kind ? 0xFF000000 : sh->solid);
        if (gl && flat)
        {
            int gx = (px >> 2) - 4096 + gl->x, gy = (int)(q.y + dy + 4096.5f) - 4096 + gl->y;
            for (int y = 0; y < gl->h; ++y) for (int x = 0; x < gl->w; ++x)
            {
                if (gx + x < 0 || gx + x >= g->w || gy + y < 0 || gy + y >= g->h) continue;
                u32* d = g->px + (gy + y) * g->w + gx + x;
                if (gl->color) { u32 v = ((const u32*)gl->px)[y * gl->w + x]; if (v >> 24) *d = over_p(*d, v, op); }
                else if (gl->px[y * gl->w + x]) { u32 v = shade_at(sh, (float)(gx + x) + 0.5f, (float)(gy + y) + 0.5f); *d = over(*d, v, (int)((float)gly_cov(gl->px[y * gl->w + x], v) * op)); }
            }
        }
        else if (gl)
        {
            float bx0 = 1e9f, by0 = 1e9f, bx1 = -1e9f, by1 = -1e9f, left = x0 + (float)gl->x, top = dy + (float)gl->y;
            for (int k2 = 0; k2 < 4; ++k2)
            {
                float u = left + (k2 & 1 ? (float)gl->w : 0), v = top + (k2 & 2 ? (float)gl->h : 0), x = q.x + u * ca + v * cc, y = q.y + u * sa + v * cd;
                if (x < bx0) bx0 = x;
                if (x > bx1) bx1 = x;
                if (y < by0) by0 = y;
                if (y > by1) by1 = y;
            }
            for (int y = maxi(0, (int)by0 - 1); y < g->h && (float)y < by1 + 1; ++y) for (int x = maxi(0, (int)bx0 - 1); x < g->w && (float)x < bx1 + 1; ++x)
            {
                float X = (float)x + 0.5f - q.x, Y = (float)y + 0.5f - q.y, u = (X * cd - Y * cc) / det - left - 0.5f, v = (Y * ca - X * sa) / det - top - 0.5f;
                if (u <= -1 || v <= -1 || u >= (float)gl->w || v >= (float)gl->h) continue;
                int iu = (int)(u + 1) - 1, iv = (int)(v + 1) - 1; float fu = u - (float)iu, fv = v - (float)iv, a[4] = {0, 0, 0, 0};
                for (int k2 = 0; k2 < 4; ++k2)
                {
                    int p = iu + (k2 & 1), r = iv + (k2 >> 1); float z = (k2 & 1 ? fu : 1 - fu) * (k2 & 2 ? fv : 1 - fv);
                    if (p < 0 || r < 0 || p >= gl->w || r >= gl->h) continue;
                    if (gl->color) for (int m2 = 0; m2 < 4; ++m2) a[m2] += (float)gl->px[(r * gl->w + p) * 4 + m2] * z; else a[3] += (float)gl->px[r * gl->w + p] * z;
                }
                if (a[3] < 1) continue;
                u32* d = g->px + y * g->w + x;
                *d = gl->color ? over_p(*d, (u32)a[0] | (u32)a[1] << 8 | (u32)a[2] << 16 | (u32)a[3] << 24, op) : over(*d, shade_at(sh, (float)x + 0.5f, (float)y + 0.5f), (int)(a[3] * op));
            }
        }
        x0 += adv;
    }
}
static void draw_svg_text(SVG* g, const MAT* m, const SN* n, const SSTY* s, float* px, float* py)
{
    char b[512]; int o = 0, sp = 1; const char *t = n->text, *e = t ? t + n->xn : 0; STYLE st; memset(&st, 0, sizeof(st)); float sc = mat_scale(m), w = 0; SHADE sh; float box[4] = {0, 0, 1, 1};
    *px = sv_num(n, "x", *px, (float)g->w) + sv_num(n, "dx", 0, 1); *py = sv_num(n, "y", *py, (float)g->h) + sv_num(n, "dy", 0, 1);
    for (; t && t < e && o < 500; ++t) { if (is_sp((u8)*t)) { if (!sp) b[o++] = ' '; sp = 1; } else if (*t == '&') { static const char* const en[] = {"&amp;", "&", "&lt;", "<", "&gt;", ">", "&quot;", "\"", "&#39;", "'"}; int k = 0; for (; k < 10; k += 2) if (starts(t, en[k])) break; b[o++] = k < 10 ? *en[k + 1] : '&'; if (k < 10) t += slen(en[k]) - 1; sp = 0; } else { b[o++] = *t; sp = 0; } }
    b[o] = 0; st.fs = s->fs * sc; st.wght = s->wght ? s->wght : 400; st.italic = s->italic; st.ff = s->ff; st.font = fset_of(g->cx ? g->cx->p : 0, s->ff, st.wght, s->italic);
    if (st.fs > 1000) st.fs = 1000;
    if (st.fs < 1 || !make_shade(g, &s->fill, &sh, m, box, s)) return;
    for (int i = 0, prev = ' '; i < o; ) { int c; i += text_next(b + i, o - i, &st, prev, &c); w += char_adv(c, prev, &st); prev = c; }
    PT q = mat_pt(m, *px, *py);
    if (sc > 0) *px += w / sc;
    text_run(g, m, q, b, o, &st, s->anchor == 1 ? -w / 2 : s->anchor == 2 ? -w : 0, s->base == 1 ? st.fs * fmet(&st)->xh / 2 : s->base ? st.fs * fmet(&st)->asc : 0, &sh, s->op * s->fop);
}
static MAT view_mat(const SN* n, float x, float y, float w, float h)
{
    int l; const char *v = sv_attr(n, "viewbox", &l), *a; float b[4]; MAT m = {1, 0, 0, 1, x, y};
    if (!v) return m;
    const char* e = v + l;
    for (int i = 0; i < 4; ++i) if (!numf(&v, e, &b[i])) return m;
    if (!(b[2] > 0 && b[3] > 0)) return m;
    float kx = w / b[2], ky = h / b[3], ax = 0.5f, ay = 0.5f;
    a = sv_attr(n, "preserveaspectratio", &l);
    if (!a || !starts(a, "none"))
    {
        int slice = a && find_i(a, "slice") && find_i(a, "slice") < a + l;
        if (a) { ax = starts(a, "xmin") ? 0 : starts(a, "xmax") ? 1 : 0.5f; ay = l > 7 && starts(a + 4, "ymin") ? 0 : l > 7 && starts(a + 4, "ymax") ? 1 : 0.5f; }
        kx = ky = slice ? (kx > ky ? kx : ky) : (kx < ky ? kx : ky);
    }
    else ax = ay = 0;
    m.a = kx; m.d = ky; m.e = x + (w - b[2] * kx) * ax - b[0] * kx; m.f = y + (h - b[3] * ky) * ay - b[1] * ky;
    return m;
}
static void sv_draw(SVG* g, SN* n, MAT m, const SSTY* up, int depth, int used)
{
    SSTY s = *up; int l; const char* v; PATH p; memset(&p, 0, sizeof(p));
    if (depth > 40 || --g->budget < 0) return;
    #define T(q) ieqn(n->name, n->nn, q)
    if (T("defs") || T("title") || T("desc") || T("style") || T("script") || T("clippath") || T("mask") || T("pattern") || T("marker") || T("filter") || T("metadata") || T("lineargradient") || T("radialgradient") || (T("symbol") && !used)) return;
    sv_style(g, &s, n);
    if (s.hide) return;
    if ((v = sv_attr(n, "transform", &l))) m = mat_mul(m, mat_parse(v, v + l, 0, 0));
    float W = (float)g->w, H = (float)g->h, sc = mat_scale(&m);
    if (T("g") || T("a") || T("switch") || T("svg") || T("symbol"))
    {
        if ((T("svg") && depth) || T("symbol")) m = mat_mul(m, view_mat(n, sv_num(n, "x", 0, W), sv_num(n, "y", 0, H), sv_num(n, "width", W, W), sv_num(n, "height", H, H)));
        for (SN* q = n->first; q; q = q->next) sv_draw(g, q, m, &s, depth + 1, 0);
    }
    else if (T("use"))
    {
        v = sv_attr(n, "href", &l); SN* q = v && l > 1 && *v == '#' ? sv_find(g->root, v + 1, l - 1, 0) : 0; MAT t = {1, 0, 0, 1, sv_num(n, "x", 0, W), sv_num(n, "y", 0, H)};
        for (SN* a = n; a && q; a = a->up) if (a == q) q = 0;
        if (!q) return;
        m = mat_mul(m, t);
        if (ieqn(q->name, q->nn, "symbol"))
        {
            SSTY z = s; sv_style(g, &z, q); int k = 0; float dw = W, dh = H; SN* top = g->root->first; float b[4];
            while (top && !ieqn(top->name, top->nn, "svg")) top = top->next;
            const char* vb = top ? sv_attr(top, "viewbox", &k) : 0;        /* as large as the picture, in its own units */
            if (vb) { const char* e = vb + k; int i = 0; while (i < 4 && numf(&vb, e, &b[i])) ++i; if (i == 4) { dw = b[2]; dh = b[3]; } }
            m = mat_mul(m, view_mat(q, 0, 0, sv_num(n, "width", dw, W), sv_num(n, "height", dh, H)));
            for (SN* a = q->first; a; a = a->next) sv_draw(g, a, m, &z, depth + 1, 0);
        }
        else sv_draw(g, q, m, &s, depth + 1, 1);
    }
    else if (T("path")) { if ((v = sv_attr(n, "d", &l))) path_d(g, &p, v, v + l, sc); }
    else if (T("rect"))
    {
        float x = sv_num(n, "x", 0, W), y = sv_num(n, "y", 0, H), w = sv_num(n, "width", 0, W), h = sv_num(n, "height", 0, H), rx = sv_num(n, "rx", -1, w), ry = sv_num(n, "ry", -1, h);
        if (!(w > 0 && h > 0)) return;
        if (rx < 0) rx = ry;
        if (ry < 0) ry = rx;
        if (rx > w / 2) rx = w / 2;
        if (ry > h / 2) ry = h / 2;
        path_sub(g, &p);
        if (rx > 0 && ry > 0)
        {
            path_pt(g, &p, x + rx, y); path_pt(g, &p, x + w - rx, y); PT a = {x + w - rx, y}, b = {x + w, y + ry}; path_arc(g, &p, a, rx, ry, 0, 0, 1, b, sc);
            a.x = x + w; a.y = y + h - ry; path_pt(g, &p, a.x, a.y); b.x = x + w - rx; b.y = y + h; path_arc(g, &p, a, rx, ry, 0, 0, 1, b, sc);
            a.x = x + rx; a.y = y + h; path_pt(g, &p, a.x, a.y); b.x = x; b.y = y + h - ry; path_arc(g, &p, a, rx, ry, 0, 0, 1, b, sc);
            a.x = x; a.y = y + ry; path_pt(g, &p, a.x, a.y); b.x = x + rx; b.y = y; path_arc(g, &p, a, rx, ry, 0, 0, 1, b, sc);
        }
        else { path_pt(g, &p, x, y); path_pt(g, &p, x + w, y); path_pt(g, &p, x + w, y + h); path_pt(g, &p, x, y + h); path_pt(g, &p, x, y); }
    }
    else if (T("circle") || T("ellipse"))
    {
        float cx = sv_num(n, "cx", 0, W), cy = sv_num(n, "cy", 0, H), r = sv_num(n, "r", 0, W), rx = T("circle") ? r : sv_num(n, "rx", 0, W), ry = T("circle") ? r : sv_num(n, "ry", 0, H);
        if (!(rx > 0 && ry > 0)) return;
        PT a = {cx + rx, cy}, b = {cx - rx, cy};
        path_sub(g, &p); path_pt(g, &p, a.x, a.y); path_arc(g, &p, a, rx, ry, 0, 0, 1, b, sc); path_arc(g, &p, b, rx, ry, 0, 0, 1, a, sc);
    }
    else if (T("line")) { path_sub(g, &p); path_pt(g, &p, sv_num(n, "x1", 0, W), sv_num(n, "y1", 0, H)); path_pt(g, &p, sv_num(n, "x2", 0, W), sv_num(n, "y2", 0, H)); s.fill.kind = 0; }
    else if (T("polyline") || T("polygon"))
    {
        float x, y; int poly = T("polygon");
        if (!(v = sv_attr(n, "points", &l))) return;
        const char* e = v + l; path_sub(g, &p);
        while (numf(&v, e, &x) && numf(&v, e, &y)) path_pt(g, &p, x, y);
        if (poly && p.n) path_pt(g, &p, p.v[0].x, p.v[0].y);
    }
    else if (T("text")) { float x = 0, y = 0; draw_svg_text(g, &m, n, &s, &x, &y); for (SN* q = n->first; q; q = q->next) if (ieqn(q->name, q->nn, "tspan")) { SSTY z = s; sv_style(g, &z, q); draw_svg_text(g, &m, q, &z, &x, &y); } }
    #undef T
    if (p.n) draw_path(g, &m, &p, &s);
}

/* Draws the picture w x h pixels large; w or h 0: its own size. malloc'd premultiplied BGRA, 0 if it is no SVG */
static u32* svg_draw(WL_PAGE* page, const char* s, int len, int* w, int* h, u32 color)
{
    SVG g; SSTY st; int l; CX cx;
    memset(&g, 0, sizeof(g)); memset(&st, 0, sizeof(st)); memset(&cx, 0, sizeof(cx)); cx.p = page; g.cx = &cx; g.budget = 3000000;
    g.root = sv_parse(&g, s, s + len);
    SN* r = g.root ? g.root->first : 0;
    while (r && !ieqn(r->name, r->nn, "svg")) r = r->next;
    if (r && (*w <= 0 || *h <= 0))
    {
        float vb[4] = {0, 0, 0, 0}, a = sv_num(r, "width", 0, 0), b = sv_num(r, "height", 0, 0); const char* v = sv_attr(r, "viewbox", &l);
        if (v) { const char* e = v + l; for (int i = 0; i < 4; ++i) if (!numf(&v, e, &vb[i])) break; }
        if (!(a > 0) && !(b > 0)) { a = vb[2]; b = vb[3]; }
        else if (!(a > 0)) a = vb[3] > 0 ? b * vb[2] / vb[3] : b;
        else if (!(b > 0)) b = vb[2] > 0 ? a * vb[3] / vb[2] : a;
        *w = a >= 1 ? (int)(a + 0.5f) : 300; *h = b >= 1 ? (int)(b + 0.5f) : 150;
    }
    *w = mini(*w, 2000); *h = mini(*h, 2000);
    if (r && *w > 0 && *h > 0 && (g.px = (u32*)malloc((unsigned)(*w * *h) * 4U)))
    {
        memset(g.px, 0, (unsigned)(*w * *h) * 4U); g.w = *w; g.h = *h;
        st.fill.kind = 1; st.fill.col = 0xFF000000; st.color = color; st.sw = 1; st.op = st.fop = st.sop = 1; st.fs = 16; st.miter = 4;
        float ow = sv_num(r, "width", (float)*w, (float)*w), oh = sv_num(r, "height", (float)*h, (float)*h); MAT m = view_mat(r, 0, 0, (float)*w, (float)*h);
        if (!sv_attr(r, "viewbox", &l) && ow > 0 && oh > 0) { m.a = (float)*w / ow; m.d = (float)*h / oh; }
        sv_draw(&g, r, m, &st, 0, 0);
    }
    if (g.e) free(g.e);
    chunk_free(&g.mem);
    return g.px;
}

static u32 lerp4(u32 a, u32 b, u32 t)       /* t 0..256 */
{
    u32 rb = ((a & 0xFF00FF) * (256 - t) + (b & 0xFF00FF) * t) >> 8 & 0xFF00FF, ag = ((a >> 8 & 0xFF00FF) * (256 - t) + (b >> 8 & 0xFF00FF) * t) & 0xFF00FF00;
    return rb | ag;
}
