/*
 * web_yt_page.h - turns the data of a YouTube page (ytInitialData, JSON) into a page for the page engine
 * that looks like the one Chrome shows. No network and no window code in here; web_youtube.h does the rest.
 * All text is UTF-8. Links starting with "jgyt:" are buttons, handled by yt_action().
 */
#ifndef WEB_YT_PAGE_H
#define WEB_YT_PAGE_H

/* ---- JSON: a flat list of tokens; next is the token behind the whole value ---- */
typedef struct { int s, e, next; char t; } JTOK;        /* t: o a object/array, s string, v other value, k key (its value follows) */
typedef struct { const char* s; int len, pos; JTOK* t; int n, cap; } JDOC;

static int jd_add(JDOC* d, char t, int s)
{
    if (d->n >= d->cap)
    {
        int cap = d->cap ? d->cap * 2 : 16384;
        JTOK* p = (JTOK*)realloc(d->t, (size_t)cap * sizeof(JTOK));
        if (!p) return -1;
        d->t = p; d->cap = cap;
    }
    d->t[d->n].t = t; d->t[d->n].s = s; d->t[d->n].e = s; d->t[d->n].next = d->n + 1;
    return d->n++;
}
static void jd_ws(JDOC* d) { while (d->pos < d->len && (unsigned char)d->s[d->pos] <= ' ') d->pos++; }
static int jd_str(JDOC* d, char t)
{
    int i = jd_add(d, t, ++d->pos);
    if (i < 0) return 0;
    while (d->pos < d->len && d->s[d->pos] != '"') d->pos += d->s[d->pos] == '\\' ? 2 : 1;
    if (d->pos >= d->len) return 0;
    d->t[i].e = d->pos++;
    return 1;
}
static int jd_value(JDOC* d, int depth)
{
    jd_ws(d);
    if (d->pos >= d->len || depth > 200) return 0;
    char c = d->s[d->pos];
    if (c == '"') return jd_str(d, 's');
    if (c != '{' && c != '[')
    {
        int i = jd_add(d, 'v', d->pos), st = d->pos;
        if (i < 0) return 0;
        while (d->pos < d->len && !strchr(",]} \r\n\t", d->s[d->pos])) d->pos++;
        d->t[i].e = d->pos;
        return d->pos > st;
    }
    int me = jd_add(d, c == '{' ? 'o' : 'a', d->pos++);
    char end = c == '{' ? '}' : ']';
    if (me < 0) return 0;
    for (;;)
    {
        jd_ws(d);
        if (d->pos >= d->len) return 0;
        if (d->s[d->pos] == end) { d->pos++; break; }
        if (d->s[d->pos] == ',') { d->pos++; continue; }
        if (c == '{')
        {
            if (d->s[d->pos] != '"' || !jd_str(d, 'k')) return 0;
            jd_ws(d);
            if (d->pos >= d->len || d->s[d->pos++] != ':') return 0;
        }
        if (!jd_value(d, depth + 1)) return 0;
    }
    d->t[me].e = d->pos; d->t[me].next = d->n;
    return 1;
}
static void jd_free(JDOC* d) { if (d->t) free(d->t); d->t = 0; d->n = d->cap = 0; }
static int jd_parse(JDOC* d, const char* s, int len)
{
    memset(d, 0, sizeof(*d));
    d->s = s; d->len = len;
    if (jd_value(d, 0)) return 1;
    jd_free(d);
    return 0;
}
static int jd_is(const JDOC* d, int i, const char* w)
{
    int n = (int)strlen(w);
    return d->t[i].e - d->t[i].s == n && memcmp(d->s + d->t[i].s, w, (size_t)n) == 0;
}
/* Steps through an array or object: first child, next child. Object: the keys, a value is key + 1. */
static int jd_first(const JDOC* d, int i) { return i >= 0 && i < d->n && (d->t[i].t == 'o' || d->t[i].t == 'a') && d->t[i].next > i + 1 ? i + 1 : -1; }
static int jd_next(const JDOC* d, int parent, int c)
{
    int n = d->t[c].t == 'k' ? d->t[c + 1].next : d->t[c].next;
    return n < d->t[parent].next ? n : -1;
}
/* "a.b.0.c" below i, -1 if it is not there */
static int jd_at(const JDOC* d, int i, const char* path)
{
    char w[64];
    if (i >= d->n) return -1;
    while (i >= 0 && *path)
    {
        int n = 0, c;
        while (*path && *path != '.') { if (n < 63) w[n++] = *path; path++; }
        w[n] = '\0';
        if (*path) path++;
        c = jd_first(d, i);
        if (d->t[i].t == 'a') { for (n = atoi(w); n > 0 && c >= 0; n--) c = jd_next(d, i, c); i = c; }
        else if (d->t[i].t == 'o') { while (c >= 0 && !jd_is(d, c, w)) c = jd_next(d, i, c); i = c >= 0 ? c + 1 : -1; }
        else i = -1;
    }
    return i;
}
/* Value of the first key of this name anywhere below i; from: go on behind an earlier result */
static int jd_find_from(const JDOC* d, int i, int from, const char* key)
{
    if (i < 0 || i >= d->n) return -1;
    for (int k = from + 1; k < d->t[i].next; k++) if (d->t[k].t == 'k' && jd_is(d, k, key)) return k + 1;
    return -1;
}
static int jd_find(const JDOC* d, int i, const char* key) { return jd_find_from(d, i, i, key); }

static int jd_hex4(const char* p)
{
    int v = 0;
    for (int i = 0; i < 4; i++)
    {
        int c = p[i];
        v = v * 16 + (c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 0);
    }
    return v;
}
static int jd_put(const JDOC* d, int i, char* out, int cap, int o)
{
    const char *p = d->s + d->t[i].s, *e = d->s + d->t[i].e;
    while (p < e && o < cap - 5)
    {
        unsigned c = (unsigned char)*p++;
        if (c == '\\' && p < e)
        {
            c = (unsigned char)*p++;
            if (c == 'n') c = '\n';
            else if (c == 't' || c == 'r' || c == 'b' || c == 'f') c = ' ';
            else if (c == 'u' && p + 4 <= e)
            {
                c = (unsigned)jd_hex4(p); p += 4;
                if (c >= 0xD800 && c < 0xDC00 && p + 6 <= e && p[0] == '\\' && p[1] == 'u') { c = 0x10000 + ((c - 0xD800) << 10) + ((unsigned)jd_hex4(p + 2) - 0xDC00); p += 6; }
                if (c == 0) continue;
                if (c < 0x80) out[o++] = (char)c;
                else if (c < 0x800) { out[o++] = (char)(0xC0 | c >> 6); out[o++] = (char)(0x80 | (c & 63)); }
                else if (c < 0x10000) { out[o++] = (char)(0xE0 | c >> 12); out[o++] = (char)(0x80 | (c >> 6 & 63)); out[o++] = (char)(0x80 | (c & 63)); }
                else { out[o++] = (char)(0xF0 | (c >> 18 & 7)); out[o++] = (char)(0x80 | (c >> 12 & 63)); out[o++] = (char)(0x80 | (c >> 6 & 63)); out[o++] = (char)(0x80 | (c & 63)); }
                continue;
            }
        }
        out[o++] = (char)c;
    }
    while (p < e && o > 0 && ((unsigned char)out[o - 1] & 0xC0) == 0x80) o--;     /* cut inside of a character */
    if (p < e && o > 0 && (unsigned char)out[o - 1] >= 0xC0) o--;
    out[o] = '\0';
    return o;
}
/* The text of a value in any of the forms YouTube uses. Returns its length. */
static int jd_text(const JDOC* d, int i, char* out, int cap)
{
    int o = 0, c, k;
    out[0] = '\0';
    if (i < 0) return 0;
    if (d->t[i].t == 's' || d->t[i].t == 'v') return jd_put(d, i, out, cap, 0);
    if ((k = jd_at(d, i, "simpleText")) >= 0 || (k = jd_at(d, i, "content")) >= 0 || (k = jd_at(d, i, "text")) >= 0) return jd_text(d, k, out, cap);
    if ((k = jd_at(d, i, "runs")) >= 0)
        for (c = jd_first(d, k); c >= 0; c = jd_next(d, k, c)) { int x = jd_at(d, c, "text"); if (x >= 0) o = jd_put(d, x, out, cap, o); }
    return o;
}

/* Where the data of a page starts; the length comes back in len */
static const char* yt_data(const char* html, int hlen, int* len)
{
    /* in a script or in an element of its own: YouTube uses both */
    static const char* const key[2] = { "ytInitialData = ", "yt-initial-data\"" };
    const char *p = html, *e = html + hlen, *q;
    for (; p + 40 < e; p++)
        for (int k = 0; k < 2 && *p == 'y'; k++)
        {
            int n = (int)strlen(key[k]);
            if (memcmp(p, key[k], (size_t)n) != 0) continue;
            q = p + n;
            if (k) { while (q < e && *q != '>') q++; q++; }
            while (q < e && (*q == ' ' || *q == '\n' || *q == '\r')) q++;
            if (q >= e || *q != '{') continue;
            *len = (int)(e - q);            /* the parser stops at the closing bracket */
            return q;
        }
    return 0;
}

/* ---- Icons: 24 x 24, drawn for this browser ---- */
#define YT_SVG(cls, body) "<svg class=\"" cls "\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.6\" stroke-linecap=\"round\" stroke-linejoin=\"round\">" body "</svg>"
#define YI_MENU   YT_SVG("i", "<path d=\"M3 6h18M3 12h18M3 18h18\"/>")
#define YI_FIND   YT_SVG("i", "<circle cx=\"11\" cy=\"11\" r=\"7\"/><path d=\"M16.2 16.2L21 21\"/>")
#define YI_MIC    YT_SVG("i", "<rect x=\"9\" y=\"3\" width=\"6\" height=\"11\" rx=\"3\"/><path d=\"M5.5 11a6.5 6.5 0 0 0 13 0M12 17.5V21\"/>")
#define YI_DOTS   YT_SVG("i", "<g fill=\"currentColor\" stroke=\"none\"><circle cx=\"12\" cy=\"5.5\" r=\"1.6\"/><circle cx=\"12\" cy=\"12\" r=\"1.6\"/><circle cx=\"12\" cy=\"18.5\" r=\"1.6\"/></g>")
#define YI_MORE   YT_SVG("i", "<g fill=\"currentColor\" stroke=\"none\"><circle cx=\"5.5\" cy=\"12\" r=\"1.6\"/><circle cx=\"12\" cy=\"12\" r=\"1.6\"/><circle cx=\"18.5\" cy=\"12\" r=\"1.6\"/></g>")
#define YI_USER   YT_SVG("i", "<circle cx=\"12\" cy=\"12\" r=\"9.3\"/><circle cx=\"12\" cy=\"9.6\" r=\"3\"/><path d=\"M6.3 18.4a6.4 6.4 0 0 1 11.4 0\"/>")
#define YI_HOME   YT_SVG("i", "<path d=\"M4 10.5L12 4l8 6.5V20h-5.5v-6h-5v6H4z\"/>")
#define YI_HOMEF  YT_SVG("i", "<path fill=\"currentColor\" d=\"M4 10.5L12 4l8 6.5V20h-5.5v-6h-5v6H4z\"/>")
#define YI_SHORT  YT_SVG("i", "<path d=\"M8.2 9.6l7-4.4a3.2 3.2 0 0 1 3.4 5.4l-2.2 1.4a3.2 3.2 0 0 1-.6 4.7l-7 4.1a3.2 3.2 0 0 1-3.4-5.4l2.2-1.4a3.2 3.2 0 0 1 .6-4.4z\"/><path fill=\"currentColor\" stroke=\"none\" d=\"M10.2 9.4v5.2l4.4-2.6z\"/>")
#define YI_SUBS   YT_SVG("i", "<rect x=\"3\" y=\"9\" width=\"18\" height=\"12\" rx=\"2\"/><path d=\"M5 6h14M7.5 3h9\"/><path fill=\"currentColor\" stroke=\"none\" d=\"M10.3 12v6l5-3z\"/>")
#define YI_DOWN   YT_SVG("i", "<path d=\"M6 9.5l6 6 6-6\"/>")
#define YI_UP     YT_SVG("i", "<path d=\"M12 20V4.5M5.5 11L12 4.5l6.5 6.5\"/>")
#define YI_DNARR  YT_SVG("i", "<path d=\"M12 4v15.5M5.5 13l6.5 6.5 6.5-6.5\"/>")
#define YI_LIKE   YT_SVG("i", "<path d=\"M7 11v9H4v-9zM7 11l4-7.6c1.7 0 2.6 1.3 2.2 2.9L12.300 10h5.900a1.900 1.900 0 0 1 1.900 2.400l-1.700 6.100A2 2 0 0 1 16.500 20H7\"/>")
#define YI_NOLIKE YT_SVG("i", "<path d=\"M17 13V4h3v9zM17 13l-4 7.600c-1.700 0-2.600-1.300-2.200-2.900l.9-3.700H5.800a1.900 1.900 0 0 1-1.900-2.400l1.700-6.100A2 2 0 0 1 7.500 4H17\"/>")
#define YI_SHARE  YT_SVG("i", "<path d=\"M14 5l7 6.500-7 6.500v-4c-5 0-8.500 1.500-11 5 .8-5.500 4.500-9.500 11-10z\"/>")
#define YI_GEAR   YT_SVG("i", "<path d=\"M4 7h9M17 7h3M4 17h3M11 17h9\"/><circle cx=\"15\" cy=\"7\" r=\"2.2\"/><circle cx=\"9\" cy=\"17\" r=\"2.2\"/>")
#define YI_TALK   YT_SVG("i", "<path d=\"M4 4h16v12.500h-6.500L9.500 20v-3.500H4z\"/>")
#define YI_SORT   YT_SVG("i", "<path d=\"M4 6h16M4 12h10M4 18h5\"/>")
#define YI_OK     "<svg class=\"ok\" viewBox=\"0 0 24 24\"><path fill=\"currentColor\" fill-rule=\"evenodd\" d=\"M12 2a10 10 0 1 0 0 20a10 10 0 1 0 0-20zM10.400 17.200L6 12.800l1.500-1.500 2.900 2.900 6.100-6.100 1.500 1.500z\"/></svg>"
#define YI_LOGO   "<svg class=\"lg\" viewBox=\"0 0 29 20\"><rect width=\"29\" height=\"20\" rx=\"5.500\" fill=\"#f03\"/><path d=\"M11.600 5.700v8.600l7.500-4.300z\" fill=\"#fff\"/></svg>"

static const char yt_css[] =
"*{box-sizing:border-box}"
"body{margin:0;font-family:Roboto,Arial,sans-serif;font-size:14px;line-height:20px;background:var(--bg);color:var(--t);--bg:#fff;--t:#0f0f0f;--s:#606060;--c:#f2f2f2;--h:#e5e5e5;--l:#065fd4;--inv:#0f0f0f;--invt:#fff;--ln:#e5e5e5;--bx:#ccc;--fb:#f8f8f8}"
"body.dk{--bg:#0f0f0f;--t:#f1f1f1;--s:#aaa;--c:#272727;--h:#3f3f3f;--l:#3ea6ff;--inv:#f1f1f1;--invt:#0f0f0f;--ln:#303030;--bx:#303030;--fb:#222}"
"a{color:inherit;text-decoration:none}h1,h2,h3,p{margin:0}img{display:block}.i{width:24px;height:24px;display:block;flex:none}"
".ok{width:14px;height:14px;margin-left:4px;color:var(--s);vertical-align:-2px;display:inline-block}"
".hd{position:fixed;left:0;right:0;top:0;height:56px;background:var(--bg);display:flex;align-items:center;justify-content:space-between;padding:0 16px;z-index:9}"
".hd .l,.hd .r{display:flex;align-items:center;flex:none}.ib{width:40px;height:40px;border-radius:20px;display:flex;align-items:center;justify-content:center;flex:none}.ib:hover{background:var(--h)}"
".logo{display:flex;align-items:center;margin-left:16px;font-size:20px;font-weight:700;letter-spacing:-1px;position:relative;padding-right:18px}.lg{width:29px;height:20px;margin-right:3px}.logo sup{position:absolute;right:0;top:-6px;font-size:10px;font-weight:400;color:var(--s);letter-spacing:0;line-height:14px}"
".sf{display:flex;flex:0 1 732px;min-width:0;margin:0 0 0 40px;align-items:center}.sf form{display:flex;flex:1;min-width:0;margin:0}"
".sf input{flex:1;min-width:0;height:40px;border:1px solid var(--bx);border-right:0;border-radius:20px 0 0 20px;padding:0 4px 0 16px;font-size:16px;background:var(--bg);color:var(--t);outline:0}.sf input:focus{border-color:#1c62b9}"
".sf button{width:64px;height:40px;border:1px solid var(--bx);border-radius:0 20px 20px 0;background:var(--fb);color:var(--t);padding:0 0 0 18px;flex:none}.sf .ib{margin:0 0 0 12px;background:var(--c)}"
".in1{display:flex;align-items:center;height:40px;padding:0 15px 0 11px;border:1px solid var(--ln);border-radius:20px;color:var(--l);font-weight:500;margin-left:8px;white-space:nowrap}.in1 .i{margin-right:6px}.me0{width:32px;height:32px;border-radius:16px;background:#7b1fa2;color:#fff;text-align:center;line-height:32px;font-size:16px;margin:0 8px;overflow:hidden}"
".sd{position:fixed;left:0;top:56px;bottom:0;width:240px;padding:12px;background:var(--bg);z-index:8}.sd a.n{display:flex;align-items:center;height:40px;padding:0 12px;border-radius:10px}.sd a.n:hover{background:var(--c)}.sd a.on{background:var(--c);font-weight:500}.sd .i{margin-right:24px}.sd hr{border:0;border-top:1px solid var(--ln);margin:12px -12px 12px 0}.sd .ft{position:absolute;left:24px;bottom:16px;font-size:12px;line-height:18px;color:var(--s)}.sd .ft a{margin-right:8px}"
".mn{display:none;position:fixed;left:0;top:56px;width:72px;padding:4px;background:var(--bg);z-index:8}.mn a{display:block;height:74px;padding:16px 0 0;border-radius:10px;text-align:center;font-size:10px;line-height:18px}.mn a:hover{background:var(--c)}.mn .i{margin:0 auto 4px}"
"main{display:block;margin-left:240px;padding-top:56px}body.w main{margin-left:0}body.w .sd,body.w .mn{display:none}"
".chips{display:flex;flex-wrap:nowrap;overflow:hidden;gap:12px;padding:12px 0;height:56px}.chips a{height:32px;line-height:32px;padding:0 12px;border-radius:8px;background:var(--c);font-weight:500;white-space:nowrap;flex:none}.chips a:hover{background:var(--h)}.chips a.on{background:var(--inv);color:var(--invt)}"
".hm{padding:0 24px 40px}.g{display:grid;grid-template-columns:repeat(4,minmax(0,1fr));gap:40px 16px}.hm .chips{margin-bottom:12px}.full{grid-column:1/-1;min-width:0}"
".cd{min-width:0}.th{display:block;position:relative;aspect-ratio:16/9;border-radius:12px;overflow:hidden;background:var(--c)}.th img{width:100%;height:100%;object-fit:cover}.du{position:absolute;right:8px;bottom:8px;background:rgba(0,0,0,.6);color:#fff;font-size:12px;line-height:18px;font-weight:500;padding:0 4px;border-radius:4px}.du.lv{background:#c00}.pr{position:absolute;left:0;bottom:0;height:4px;background:#f03}"
".cb{display:flex;margin-top:12px}.av{width:36px;height:36px;border-radius:50%;overflow:hidden;flex:none;margin-right:12px;background:var(--c)}.av img{width:100%;height:100%;object-fit:cover}.tx{flex:1;min-width:0}"
".ti{display:-webkit-box;-webkit-line-clamp:2;-webkit-box-orient:vertical;overflow:hidden;font-size:16px;line-height:22px;font-weight:500;margin-bottom:4px}.ln{color:var(--s);overflow:hidden;white-space:nowrap;text-overflow:ellipsis}.ln a:hover{color:var(--t)}.bd{display:inline-block;font-size:12px;line-height:18px;padding:0 4px;border-radius:2px;background:var(--c);color:var(--s);margin:4px 4px 0 0}.bd.lv{color:#fff;background:#c00}.dt{flex:none;width:24px;margin:0 -6px 0 4px}"
".sr{max-width:1282px;margin:0 auto;padding:0 16px 40px}.rs{display:flex;margin-bottom:16px}.rs>.th{flex:0 1 500px;width:500px;height:281px;aspect-ratio:auto;margin-right:16px;min-width:240px}.rs .tx{flex:1 1 300px;padding-top:2px}.rs .ti{font-size:18px;line-height:26px;font-weight:400;margin:0}.rs .ln{font-size:12px;line-height:18px}.rs .w{display:flex;align-items:center;font-size:12px;line-height:18px;color:var(--s);margin:12px 0}.rs .av{width:24px;height:24px;margin-right:8px}.rs .ds{font-size:12px;line-height:18px;color:var(--s);display:-webkit-box;-webkit-line-clamp:1;-webkit-box-orient:vertical;overflow:hidden}"
".rs .ca{flex:0 1 500px;margin-right:16px}.rs .ca .av{width:136px;height:136px;margin:0 auto}.sb{display:inline-block;height:36px;line-height:36px;padding:0 16px;border-radius:18px;background:var(--inv);color:var(--invt);font-weight:500;white-space:nowrap}"
".sh2{font-size:20px;line-height:28px;font-weight:700;display:flex;align-items:center;margin:8px 0 14px}.sh2 .i{margin-right:8px;color:#f03}.sg{display:grid;grid-template-columns:repeat(5,minmax(0,1fr));gap:24px 16px;margin-bottom:32px}.sg .th{aspect-ratio:2/3}.sg .ti{font-size:16px;line-height:22px;margin:10px 20px 2px 0}.sg .nw{position:absolute;left:6px;top:6px;font-size:12px;line-height:18px;padding:0 5px;border-radius:4px;background:rgba(0,0,0,.6);color:#fff}"
".ns{max-width:700px;margin:24px auto 0;padding:24px;text-align:center;border-radius:12px;box-shadow:0 4px 16px rgba(0,0,0,.18)}.ns b{display:block;font-size:24px;line-height:32px;margin-bottom:8px}.ns p{color:var(--s)}"
".cn{max-width:1330px;margin:0 auto;padding:0 20px 40px}.bn{aspect-ratio:6.2;border-radius:12px;overflow:hidden;margin-top:8px;background:var(--c)}.bn img{width:100%;height:100%;object-fit:cover}.ch{display:flex;padding:20px 0 8px}.ch .av{width:160px;height:160px;margin-right:24px}.ch h1{font-size:36px;line-height:50px;font-weight:700}.ch p{color:var(--s);margin:4px 0;max-width:760px}.ch .sb{margin-top:8px}.ch .ok{width:20px;height:20px}"
".tb{display:flex;border-bottom:1px solid var(--ln);overflow:hidden;margin-bottom:8px}.tb a{height:48px;line-height:48px;margin-right:24px;font-size:16px;font-weight:500;color:var(--s);white-space:nowrap}.tb a.on{color:var(--t);border-bottom:2px solid var(--t);height:48px}.cn .g{grid-template-columns:repeat(3,minmax(0,1fr));gap:32px 16px}.cn .g .av{display:none}.cn .g.r1{grid-template-columns:repeat(4,minmax(0,1fr));margin-bottom:8px}.sv{border-bottom:1px solid var(--ln);padding:16px 0 20px;margin-bottom:8px}.sv h2{font-size:20px;line-height:28px;margin-bottom:12px}"
".wt{display:flex;justify-content:center;padding:24px 24px 40px}.pm{flex:1 1 640px;min-width:0;max-width:max(640px,calc((100vh - 220px)*1.7778));margin-right:24px}.sc{width:402px;flex:none}#jgplayer{position:relative;aspect-ratio:16/9;background:#000;border-radius:12px;overflow:hidden}#jgplayer img{width:100%;height:100%;object-fit:cover}"
".pm h1{font-size:20px;line-height:28px;font-weight:700;margin:12px 0}.ow{display:flex;flex-wrap:wrap;align-items:center;justify-content:space-between}.ow>div{display:flex;align-items:center;margin-bottom:12px;min-width:0}.ow .av{width:40px;height:40px}.ow b{display:block;font-size:16px;line-height:22px;font-weight:500;white-space:nowrap}.ow i{display:block;font-style:normal;font-size:12px;line-height:18px;color:var(--s);white-space:nowrap}.ow .sb{margin-left:24px}"
".pl{display:flex;align-items:center;height:36px;padding:0 16px 0 12px;border-radius:18px;background:var(--c);font-weight:500;margin-left:8px;white-space:nowrap}.pl:hover{background:var(--h)}.pl .i{margin-right:6px}.pl.a{border-radius:18px 0 0 18px;margin-left:0}.pl.b{border-radius:0 18px 18px 0;margin-left:1px;padding:0 12px}.pl.b .i{margin:0}"
".qm{display:none;flex-wrap:wrap;gap:8px;margin-bottom:12px}.qm.on{display:flex}.qm.fx{position:fixed;right:24px;bottom:24px;margin:0;z-index:7}.qm a{height:32px;line-height:32px;padding:0 12px;border-radius:8px;background:var(--c);font-weight:500}.qm a.on{background:var(--inv);color:var(--invt)}"
".db{background:var(--c);border-radius:12px;padding:12px;margin-bottom:24px;white-space:pre-wrap;overflow-wrap:anywhere}.db b{font-weight:500}.db .tt{display:-webkit-box;-webkit-line-clamp:3;-webkit-box-orient:vertical;overflow:hidden}.db.on .tt{display:block}.db .mo{display:block;font-weight:500;margin-top:4px}.db.on .mo{margin-top:20px}.db .tt a{color:var(--l)}"
".rl{display:flex;margin-bottom:8px}.rl .th{width:168px;height:94px;flex:none;aspect-ratio:auto;border-radius:8px;margin-right:8px}.rl .du{right:4px;bottom:4px}.rl .ti{font-size:14px;line-height:20px}.rl .ln{font-size:12px;line-height:18px}"
".cm{display:flex;margin-bottom:20px}.cm .av{width:40px;height:40px;margin-right:16px}.cm .nm{font-size:13px;line-height:18px;font-weight:500;margin-bottom:4px}.cm .nm span{color:var(--s);font-weight:400;font-size:12px;margin-left:4px}.cm p{white-space:pre-wrap;overflow-wrap:anywhere}.cm .lk{display:flex;align-items:center;font-size:12px;color:var(--s);margin-top:6px}.cm .lk .i{width:18px;height:18px;margin-right:6px;color:var(--t)}.cm .lk .i+.i{margin-left:14px}.cm .rp{display:inline-block;color:var(--l);font-weight:500;margin-top:8px}"
".chd{display:flex;align-items:center;font-size:20px;line-height:28px;font-weight:700;margin-bottom:24px}.chd .i{margin:0 8px 0 32px}.chd span{font-size:14px;font-weight:500}.ld{text-align:center;color:var(--s);padding:24px 0;height:68px;clear:both}"
".so{display:flex;justify-content:center;align-items:flex-end;padding:16px 80px 16px 0}.so #jgplayer{height:calc(100vh - 88px);width:calc((100vh - 88px)*0.5625);aspect-ratio:auto;flex:none}.so .bt{width:72px;margin-left:12px;padding-bottom:8px}.bt a{display:block;text-align:center;font-size:14px;line-height:20px;margin-top:16px}.bt span{display:flex;width:48px;height:48px;border-radius:24px;background:var(--c);align-items:center;justify-content:center;margin:0 auto 4px}.bt a:hover span{background:var(--h)}.bt .av{width:48px;height:48px;margin:20px auto 0}.ud{position:fixed;right:24px;top:50%;width:56px}.ud a{display:flex;width:56px;height:56px;border-radius:28px;background:var(--c);align-items:center;justify-content:center;margin-bottom:16px}.ud a:hover{background:var(--h)}"
"body.hs .sd{display:none}body.hs main{margin-left:0}"
"@media(max-width:1312px){.sd{display:none}.mn{display:block}main{margin-left:72px}body.hs .mn{display:none}.sf{flex-basis:560px}}"
"@media(max-width:1500px){.g,.cn .g.r1{grid-template-columns:repeat(3,minmax(0,1fr))}.r1>:nth-child(n+4){display:none}}"
"@media(max-width:1014px){.wt{display:block}.pm{max-width:none;margin:0}.sc{width:auto}.sr .sg{grid-template-columns:repeat(4,minmax(0,1fr))}.sr .sg>:nth-child(5){display:none}.rs>.th,.rs .ca{flex-basis:360px;height:202px}.hm .g,.cn .g{gap:28px 16px}.wt #jgplayer{max-height:calc(100vh - 150px);width:100%;aspect-ratio:auto;height:52vw}}"
"@media(max-width:791px){.mn{display:none}main{margin-left:0}.g,.cn .g,.cn .g.r1{grid-template-columns:repeat(2,minmax(0,1fr))}.r1>:nth-child(n+3){display:none}.sg,.sr .sg{grid-template-columns:repeat(3,minmax(0,1fr))}.sg>:nth-child(n+4){display:none}.in1 span,.sf .ib{display:none}.sf{margin-left:16px}.so{padding-right:0}}";

/* ---- One page ---- */
typedef struct {
    JDOC d;
    SBUF b;
    int  count;             /* videos written */
    int  wide;              /* cards of a grid (0), rows of a search (1), narrow rows next to a video (2) */
    int  noChannel;         /* page of a channel: the cards do not name it */
    char more[8192];        /* token for the next part of the list */
} YTP;

typedef struct {
    char id[64], url[300], thumb[600], title[400], ch[160], churl[300], av[400], meta[200], dur[40], badge[60], desc[500];
    int  live, ok, seen;
} YTV;

static int ytp_init(YTP* p) { memset(p, 0, sizeof(*p)); return sb_init(&p->b, 1536 * 1024); }
static void ytp_free(YTP* p) { jd_free(&p->d); if (p->b.p) free(p->b.p); p->b.p = 0; }
static int yt_at(YTP* p, int i, const char* path, char* out, int cap) { return jd_text(&p->d, jd_at(&p->d, i, path), out, cap); }
static int yt_below(YTP* p, int i, const char* key, char* out, int cap) { return jd_text(&p->d, jd_find(&p->d, i, key), out, cap); }
static void yt_attr(YTP* p, const char* name, const char* v) { sb_add(&p->b, " "); sb_add(&p->b, name); sb_add(&p->b, "=\""); sb_esc(&p->b, v); sb_add(&p->b, "\""); }

/* Address of the picture that is at least as wide as wanted, else the largest */
static void yt_pic(YTP* p, int list, int want, char* out, int cap)
{
    char u[600], n[16]; int best = -1, bw = 0;
    out[0] = '\0';
    for (int c = jd_first(&p->d, list); c >= 0; c = jd_next(&p->d, list, c))
    {
        yt_at(p, c, "width", n, sizeof(n));
        int w = atoi(n);
        if (best < 0 || (bw < want && w > bw) || (w >= want && w < bw)) { best = c; bw = w; }
    }
    if (best < 0) return;
    yt_at(p, best, "url", u, sizeof(u));
    snprintf(out, (size_t)cap, "%s%s", u[0] == '/' && u[1] == '/' ? "https:" : "", u);
}
static void yt_join(char* s, int cap, const char* a)
{
    int n = (int)strlen(s);
    if (a[0]) snprintf(s + n, (size_t)(cap - n), "%s%s", n ? " \xE2\x80\xA2 " : "", a);
}

static void yt_from_renderer(YTP* p, int r, YTV* v)     /* videoRenderer and its relatives */
{
    char a[200]; int k;
    memset(v, 0, sizeof(*v));
    yt_at(p, r, "videoId", v->id, sizeof(v->id));
    if (yt_at(p, r, "title", v->title, sizeof(v->title)) == 0) yt_at(p, r, "headline", v->title, sizeof(v->title));
    yt_at(p, r, "navigationEndpoint.commandMetadata.webCommandMetadata.url", v->url, sizeof(v->url));
    if (memcmp(v->url, "/shorts/", 8)) snprintf(v->url, sizeof(v->url), "/watch?v=%s", v->id);
    yt_pic(p, jd_at(&p->d, r, "thumbnail.thumbnails"), 360, v->thumb, sizeof(v->thumb));
    if ((k = jd_at(&p->d, r, "ownerText")) < 0 && (k = jd_at(&p->d, r, "longBylineText")) < 0) k = jd_at(&p->d, r, "shortBylineText");
    jd_text(&p->d, k, v->ch, sizeof(v->ch));
    yt_below(p, k, "url", v->churl, sizeof(v->churl));
    yt_pic(p, jd_find(&p->d, jd_at(&p->d, r, "channelThumbnailSupportedRenderers"), "thumbnails"), 48, v->av, sizeof(v->av));
    if (yt_at(p, r, "shortViewCountText.accessibility.accessibilityData.label", a, sizeof(a)) || yt_at(p, r, "shortViewCountText", a, sizeof(a)) || yt_at(p, r, "viewCountText", a, sizeof(a))) yt_join(v->meta, sizeof(v->meta), a);
    if (yt_at(p, r, "publishedTimeText", a, sizeof(a))) yt_join(v->meta, sizeof(v->meta), a);
    if (yt_at(p, r, "videoInfo", a, sizeof(a)) && !v->meta[0]) yt_join(v->meta, sizeof(v->meta), a);
    yt_at(p, r, "lengthText", v->dur, sizeof(v->dur));
    if (!v->dur[0]) { yt_below(p, jd_at(&p->d, r, "thumbnailOverlays"), "simpleText", v->dur, sizeof(v->dur)); }
    if (jd_at(&p->d, r, "ownerBadges") >= 0) v->ok = 1;
    for (k = jd_at(&p->d, r, "badges"), k = jd_find(&p->d, k, "label"); k >= 0 && !v->badge[0]; k = -1) jd_text(&p->d, k, v->badge, sizeof(v->badge));
    if ((k = jd_find(&p->d, jd_at(&p->d, r, "badges"), "style")) >= 0 && jd_is(&p->d, k, "BADGE_STYLE_TYPE_LIVE_NOW")) v->live = 1;
    k = jd_at(&p->d, r, "detailedMetadataSnippets.0.snippetText");
    jd_text(&p->d, k >= 0 ? k : jd_at(&p->d, r, "descriptionSnippet"), v->desc, sizeof(v->desc));
    yt_below(p, jd_at(&p->d, r, "thumbnailOverlays"), "percentDurationWatched", a, sizeof(a));
    v->seen = atoi(a);
}

static void yt_from_lockup(YTP* p, int r, YTV* v)
{
    char a[200], lab[200]; int k, m, rows, n = 0, row;
    memset(v, 0, sizeof(*v));
    yt_at(p, r, "contentId", v->id, sizeof(v->id));
    yt_below(p, jd_at(&p->d, r, "rendererContext.commandContext.onTap"), "url", v->url, sizeof(v->url));
    if (!v->url[0]) snprintf(v->url, sizeof(v->url), "%s%s", strlen(v->id) == 11 ? "/watch?v=" : "/playlist?list=", v->id);
    yt_pic(p, jd_find(&p->d, jd_at(&p->d, r, "contentImage"), "sources"), 336, v->thumb, sizeof(v->thumb));
    k = jd_find(&p->d, jd_at(&p->d, r, "contentImage"), "thumbnailBadgeViewModel");
    if (k >= 0)
    {
        yt_at(p, k, "text", v->dur, sizeof(v->dur));
        if ((k = jd_at(&p->d, k, "badgeStyle")) >= 0 && jd_is(&p->d, k, "THUMBNAIL_OVERLAY_BADGE_STYLE_LIVE")) v->live = 1;
    }
    yt_below(p, jd_at(&p->d, r, "contentImage"), "startPercent", a, sizeof(a));
    v->seen = atoi(a);
    m = jd_at(&p->d, r, "metadata.lockupMetadataViewModel");
    yt_at(p, m, "title", v->title, sizeof(v->title));
    k = jd_at(&p->d, m, "image");
    yt_pic(p, jd_find(&p->d, k, "sources"), 48, v->av, sizeof(v->av));
    yt_below(p, k, "url", v->churl, sizeof(v->churl));
    if (memcmp(v->churl, "/@", 2) && memcmp(v->churl, "/channel/", 9)) v->churl[0] = '\0';
    rows = jd_at(&p->d, m, "metadata.contentMetadataViewModel.metadataRows");
    for (row = jd_first(&p->d, rows); row >= 0; row = jd_next(&p->d, rows, row)) if (jd_at(&p->d, row, "metadataParts") >= 0) n++;
    int at = 0;
    for (row = jd_first(&p->d, rows); row >= 0; row = jd_next(&p->d, rows, row))
    {
        int parts = jd_at(&p->d, row, "metadataParts");
        for (k = jd_first(&p->d, parts); k >= 0; k = jd_next(&p->d, parts, k))
        {
            jd_text(&p->d, jd_at(&p->d, k, "text"), a, sizeof(a));
            if (at == 0 && n > 1 && !v->ch[0] && !p->noChannel) { snprintf(v->ch, sizeof(v->ch), "%s", a); if (jd_find(&p->d, k, "attachmentRuns") >= 0) v->ok = 1; if (!v->churl[0]) yt_below(p, k, "url", v->churl, sizeof(v->churl)); continue; }
            if (jd_at(&p->d, k, "leadingIcon") >= 0 && yt_at(p, k, "accessibilityLabel", lab, sizeof(lab))) snprintf(a, sizeof(a), "%s", lab);   /* the icon stands for "views" */
            if (at < 2) yt_join(v->meta, sizeof(v->meta), a);
        }
        if (parts >= 0) at++;
    }
}

static void yt_thumb(YTP* p, const YTV* v)
{
    char w[60];
    sb_add(&p->b, "<a class=\"th\""); yt_attr(p, "href", v->url); sb_add(&p->b, "><img alt=\"\"");
    yt_attr(p, "src", v->thumb); sb_add(&p->b, ">");
    if (v->dur[0]) { sb_add(&p->b, v->live ? "<span class=\"du lv\">" : "<span class=\"du\">"); sb_esc(&p->b, v->dur); sb_add(&p->b, "</span>"); }
    if (v->seen > 0) { snprintf(w, sizeof(w), "<span class=\"pr\" style=\"width:%d%%\"></span>", v->seen > 100 ? 100 : v->seen); sb_add(&p->b, w); }
    sb_add(&p->b, "</a>");
}
static void yt_avatar(YTP* p, const char* url, const char* pic)
{
    sb_add(&p->b, "<a class=\"av\""); if (url[0]) yt_attr(p, "href", url); sb_add(&p->b, ">");
    if (pic[0]) { sb_add(&p->b, "<img alt=\"\""); yt_attr(p, "src", pic); sb_add(&p->b, ">"); }
    sb_add(&p->b, "</a>");
}
static void yt_name(YTP* p, const YTV* v)
{
    sb_add(&p->b, "<a"); if (v->churl[0]) yt_attr(p, "href", v->churl); sb_add(&p->b, ">"); sb_esc(&p->b, v->ch); if (v->ok) sb_add(&p->b, YI_OK); sb_add(&p->b, "</a>");
}
static void yt_div(YTP* p, const char* cls, const char* text)
{
    if (!text[0]) return;
    sb_add(&p->b, "<div class=\""); sb_add(&p->b, cls); sb_add(&p->b, "\">"); sb_esc(&p->b, text); sb_add(&p->b, "</div>");
}
static void yt_badge(YTP* p, const YTV* v)
{
    if (v->badge[0]) { sb_add(&p->b, v->live ? "<span class=\"bd lv\">" : "<span class=\"bd\">"); sb_esc(&p->b, v->badge); sb_add(&p->b, "</span>"); }
}
static void yt_card(YTP* p, const YTV* v)
{
    if (!v->id[0] || !v->title[0]) return;
    p->count++;
    sb_add(&p->b, p->wide == 1 ? "<div class=\"rs\">" : p->wide == 2 ? "<div class=\"rl\">" : "<div class=\"cd\">");
    yt_thumb(p, v);
    if (p->wide == 0) { sb_add(&p->b, "<div class=\"cb\">"); if (!p->noChannel) yt_avatar(p, v->churl, v->av); }
    sb_add(&p->b, "<div class=\"tx\"><a class=\"ti\""); yt_attr(p, "href", v->url); sb_add(&p->b, ">"); sb_esc(&p->b, v->title); sb_add(&p->b, "</a>");
    if (p->wide == 1)
    {
        yt_div(p, "ln", v->meta);
        if (v->ch[0]) { sb_add(&p->b, "<div class=\"w\">"); yt_avatar(p, v->churl, v->av); yt_name(p, v); sb_add(&p->b, "</div>"); }
        yt_div(p, "ds", v->desc);
    }
    else
    {
        if (v->ch[0]) { sb_add(&p->b, "<div class=\"ln\">"); yt_name(p, v); sb_add(&p->b, "</div>"); }
        yt_div(p, "ln", v->meta);
    }
    yt_badge(p, v);
    sb_add(&p->b, "</div><span class=\"dt\">" YI_DOTS "</span></div>");
    if (p->wide == 0) sb_add(&p->b, "</div>");
}

static void yt_short_card(YTP* p, int r)
{
    char id[40], pic[600], a[300]; int k;
    if (!yt_below(p, jd_at(&p->d, r, "onTap"), "videoId", id, sizeof(id)) && !yt_below(p, r, "videoId", id, sizeof(id))) return;
    k = jd_at(&p->d, r, "thumbnail.sources");
    if (k < 0) k = jd_find(&p->d, jd_at(&p->d, r, "thumbnailViewModel"), "sources");
    if (k < 0) k = jd_find(&p->d, r, "thumbnails");
    yt_pic(p, k, 300, pic, sizeof(pic));
    p->count++;
    sb_add(&p->b, "<div class=\"cd\"><a class=\"th\" href=\"/shorts/"); sb_esc(&p->b, id); sb_add(&p->b, "\"><img alt=\"\""); yt_attr(p, "src", pic); sb_add(&p->b, ">");
    if (yt_below(p, r, "badgeText", a, sizeof(a))) { sb_add(&p->b, "<span class=\"nw\">"); sb_esc(&p->b, a); sb_add(&p->b, "</span>"); }
    sb_add(&p->b, "</a><a class=\"ti\" href=\"/shorts/"); sb_esc(&p->b, id); sb_add(&p->b, "\">");
    if (!yt_at(p, r, "overlayMetadata.primaryText", a, sizeof(a))) yt_at(p, r, "headline", a, sizeof(a));
    sb_esc(&p->b, a); sb_add(&p->b, "</a>");
    if (!yt_at(p, r, "overlayMetadata.secondaryText", a, sizeof(a)) && !yt_below(p, jd_at(&p->d, r, "overlayMetadata.secondRow"), "content", a, sizeof(a))) yt_at(p, r, "viewCountText", a, sizeof(a));
    yt_div(p, "ln", a); sb_add(&p->b, "</div>");
}

/* A row of Shorts; max 0: all of them */
static void yt_short_shelf(YTP* p, int shelf, int max)
{
    int n = 0;
    sb_add(&p->b, "<div class=\"full\"><div class=\"sh2\">" YI_SHORT "Shorts</div><div class=\"sg\">");
    for (int k = shelf; (k = jd_find_from(&p->d, shelf, k, "shortsLockupViewModel")) >= 0 && (!max || n < max); n++) yt_short_card(p, k);
    if (!n) for (int k = shelf; (k = jd_find_from(&p->d, shelf, k, "reelItemRenderer")) >= 0 && (!max || n < max); n++) yt_short_card(p, k);
    sb_add(&p->b, "</div></div>");
}

static void yt_channel_row(YTP* p, int r)
{
    YTV v; char a[200], id[64];
    memset(&v, 0, sizeof(v));
    yt_at(p, r, "title", v.ch, sizeof(v.ch)); yt_at(p, r, "channelId", id, sizeof(id));
    snprintf(v.churl, sizeof(v.churl), "/channel/%s", id);
    yt_pic(p, jd_at(&p->d, r, "thumbnail.thumbnails"), 136, v.av, sizeof(v.av));
    if (yt_at(p, r, "subscriberCountText", a, sizeof(a))) yt_join(v.meta, sizeof(v.meta), a);
    if (yt_at(p, r, "videoCountText", a, sizeof(a))) yt_join(v.meta, sizeof(v.meta), a);
    yt_at(p, r, "descriptionSnippet", v.desc, sizeof(v.desc));
    v.ok = jd_at(&p->d, r, "ownerBadges") >= 0;
    sb_add(&p->b, "<div class=\"rs\" style=\"align-items:center\"><div class=\"ca\">"); yt_avatar(p, v.churl, v.av);
    sb_add(&p->b, "</div><div class=\"tx\"><div class=\"ti\">"); yt_name(p, &v); sb_add(&p->b, "</div>");
    yt_div(p, "ln", v.meta); yt_div(p, "ds", v.desc);
    sb_add(&p->b, "</div><a class=\"sb\" href=\"jgyt:sub\">\xEA\xB5\xAC\xEB\x8F\x85</a></div>");
}

static void yt_comments(YTP* p, int list);
static void yt_list(YTP* p, int list);
static void yt_shelf(YTP* p, int r)      /* title and one row of cards */
{
    char t[200], u[300]; int k = jd_at(&p->d, r, "content"), items = jd_find(&p->d, k, "items"), n = 0, wide = p->wide;
    if (items < 0) items = jd_at(&p->d, r, "contents");
    if (items < 0) return;
    if (jd_find(&p->d, items, "shortsLockupViewModel") >= 0) { yt_short_shelf(p, r, 5); return; }
    if (wide == 1) { yt_list(p, items); return; }       /* in search results the videos of a shelf are just rows */
    yt_at(p, r, "title", t, sizeof(t)); yt_at(p, r, "endpoint.commandMetadata.webCommandMetadata.url", u, sizeof(u));
    sb_add(&p->b, "<div class=\"sv full\"><h2><a"); if (u[0]) yt_attr(p, "href", u); sb_add(&p->b, ">"); sb_esc(&p->b, t); sb_add(&p->b, "</a></h2><div class=\"g r1\">");
    p->wide = 0;
    for (k = jd_first(&p->d, items); k >= 0 && n < 4; k = jd_next(&p->d, items, k)) { int before = p->count; int one = jd_first(&p->d, k); YTV v; if (one < 0) continue;
        if (jd_is(&p->d, one, "lockupViewModel")) { yt_from_lockup(p, one + 1, &v); yt_card(p, &v); }
        else if (jd_is(&p->d, one, "gridVideoRenderer") || jd_is(&p->d, one, "videoRenderer")) { yt_from_renderer(p, one + 1, &v); yt_card(p, &v); }
        n += p->count > before; }
    p->wide = wide;
    sb_add(&p->b, "</div></div>");
}

/* Everything of a list that can be shown, in its order */
static void yt_list(YTP* p, int list)
{
    YTV v; int k;
    for (int c = jd_first(&p->d, list); c >= 0; c = jd_next(&p->d, list, c))
    {
        int key = jd_first(&p->d, c), r;
        if (p->d.t[c].t != 'o') continue;
        for (; key >= 0; key = jd_next(&p->d, c, key))
        {
            r = key + 1;
            if (p->d.t[r].t != 'o') continue;
            if (jd_is(&p->d, key, "videoRenderer") || jd_is(&p->d, key, "compactVideoRenderer") || jd_is(&p->d, key, "gridVideoRenderer") || jd_is(&p->d, key, "playlistVideoRenderer")) { yt_from_renderer(p, r, &v); yt_card(p, &v); }
            else if (jd_is(&p->d, key, "lockupViewModel")) { yt_from_lockup(p, r, &v); yt_card(p, &v); }
            else if (jd_is(&p->d, key, "shortsLockupViewModel") || jd_is(&p->d, key, "reelItemRenderer")) yt_short_card(p, r);
            else if (jd_is(&p->d, key, "gridShelfViewModel") || jd_is(&p->d, key, "reelShelfRenderer")) { if (p->wide < 2) yt_short_shelf(p, r, 5); }
            else if (jd_is(&p->d, key, "richShelfRenderer") || jd_is(&p->d, key, "shelfRenderer")) yt_shelf(p, r);
            else if (jd_is(&p->d, key, "channelRenderer")) { if (p->wide == 1) yt_channel_row(p, r); }
            else if (jd_is(&p->d, key, "commentThreadRenderer")) { yt_comments(p, list); return; }
            else if (jd_is(&p->d, key, "continuationItemRenderer")) { k = jd_find(&p->d, r, "token"); if (k >= 0) jd_text(&p->d, k, p->more, sizeof(p->more)); }
            else if (jd_is(&p->d, key, "richItemRenderer") || jd_is(&p->d, key, "richSectionRenderer"))
            {
                /* one item in a wrapper: look at it as a list with one entry */
                int ct = jd_at(&p->d, r, "content"), one = jd_first(&p->d, ct);
                if (one >= 0) { JTOK keep = p->d.t[ct - 1]; p->d.t[ct - 1].t = 'a'; p->d.t[ct - 1].next = p->d.t[ct].next; yt_list(p, ct - 1); p->d.t[ct - 1] = keep; }
            }
            else if ((k = jd_at(&p->d, r, "contents")) >= 0 || (k = jd_at(&p->d, r, "items")) >= 0) yt_list(p, k);
        }
    }
}

/* What an answer to a request for more brings */
static void yt_continued(YTP* p)
{
    for (int k = 0; (k = jd_find_from(&p->d, 0, k, "continuationItems")) >= 0; ) yt_list(p, k);
}
/* Mark at the end of a list: when it comes into view the next part is loaded */
static void yt_more_mark(YTP* p, const char* api, const char* id)
{
    char w[80];
    if (!p->more[0]) return;
    snprintf(w, sizeof(w), "<div class=\"ld full\" id=\"%s\" data-w=\"%d%d\"", id, p->wide, p->noChannel);
    sb_add(&p->b, w); yt_attr(p, "data-api", api); yt_attr(p, "data-t", p->more);
    sb_add(&p->b, ">\xEB\xB6\x88\xEB\x9F\xAC\xEC\x98\xA4\xEB\x8A\x94 \xEC\xA4\x91...</div>");
    p->more[0] = '\0';
}

static void yt_comments(YTP* p, int list)
{
    char a[8000], u[400]; int th = -1;
    (void)list;
    for (int k = 0; (k = jd_find_from(&p->d, 0, k, "commentEntityPayload")) >= 0; )
    {
        yt_at(p, k, "author.channelCommand.innertubeCommand.browseEndpoint.canonicalBaseUrl", u, sizeof(u));
        yt_at(p, k, "author.avatarThumbnailUrl", a, sizeof(a));
        sb_add(&p->b, "<div class=\"cm\">"); yt_avatar(p, u, a);
        yt_at(p, k, "author.displayName", a, sizeof(a));
        sb_add(&p->b, "<div class=\"tx\"><div class=\"nm\">"); sb_esc(&p->b, a[0] ? a : u[0] == '/' ? u + 1 : u); sb_add(&p->b, "<span>");
        yt_at(p, k, "properties.publishedTime", a, sizeof(a)); sb_esc(&p->b, a); sb_add(&p->b, "</span></div><p>");
        yt_at(p, k, "properties.content", a, sizeof(a)); sb_esc(&p->b, a); sb_add(&p->b, "</p><div class=\"lk\">" YI_LIKE);
        yt_at(p, k, "toolbar.likeCountNotliked", a, sizeof(a)); sb_esc(&p->b, a); sb_add(&p->b, YI_NOLIKE "</div>");
        yt_at(p, k, "toolbar.replyCountA11y", a, sizeof(a));
        yt_at(p, k, "toolbar.replyCount", u, sizeof(u));
        if (u[0] && atoi(u) > 0) { sb_add(&p->b, "<span class=\"rp\">"); sb_esc(&p->b, a); sb_add(&p->b, "</span>"); }
        sb_add(&p->b, "</div></div>");
        p->count++;
    }
    for (int c = jd_first(&p->d, list); c >= 0; c = jd_next(&p->d, list, c)) if ((th = jd_at(&p->d, c, "continuationItemRenderer")) >= 0) yt_below(p, th, "token", p->more, sizeof(p->more));
}
/* Answer to the first request of a comment section */
static void yt_comment_page(YTP* p)
{
    char a[200]; int k = jd_find(&p->d, 0, "commentsHeaderRenderer");
    if (jd_text(&p->d, jd_at(&p->d, k, "countText"), a, sizeof(a))) { sb_add(&p->b, "<div class=\"chd\">"); sb_esc(&p->b, a); sb_add(&p->b, YI_SORT "<span>\xEC\xA0\x95\xEB\xA0\xAC \xEA\xB8\xB0\xEC\xA4\x80</span></div>"); }
    yt_continued(p);
}

/* ---- The parts around the content ---- */
static int yt_dark;                     /* set before a page is made */
static char yt_me[8];                   /* first letter of the signed-in name, empty: nobody */
static char yt_myPic[300];                /* the picture of the account */
static void yt_top(YTP* p, const char* title, const char* query, const char* bodyClass, int nav)
{
    static const struct { const char *href, *name, *icon; } n[3] = {
        {"/", "\xED\x99\x88", 0}, {"/shorts", "Shorts", YI_SHORT}, {"jgyt:subs", "\xEA\xB5\xAC\xEB\x8F\x85", YI_SUBS} };
    SBUF* b = &p->b;
    sb_add(b, "<!DOCTYPE html><html lang=\"ko\"><head><meta charset=\"utf-8\"><title>"); sb_esc(b, title); sb_add(b, "</title><style>"); sb_add(b, yt_css);
    sb_add(b, "</style></head><body id=\"jgbody\" class=\""); sb_add(b, bodyClass); if (yt_dark) sb_add(b, " dk");
    sb_add(b, "\"><div class=\"hd\"><div class=\"l\"><a class=\"ib\" href=\"jgyt:menu\">" YI_MENU "</a><a class=\"logo\" href=\"/\">" YI_LOGO "YouTube<sup>KR</sup></a></div>"
              "<div class=\"sf\"><form action=\"/results\" method=\"get\"><input type=\"text\" name=\"search_query\" autocomplete=\"off\" placeholder=\"\xEA\xB2\x80\xEC\x83\x89\"");
    yt_attr(p, "value", query);
    sb_add(b, "><button type=\"submit\">" YI_FIND "</button></form><a class=\"ib\" href=\"jgyt:mic\">" YI_MIC "</a></div><div class=\"r\"><a class=\"ib\" href=\"jgyt:set\">" YI_DOTS "</a>");
    if (yt_me[0]) { sb_add(b, "<a class=\"me0\" href=\"jgyt:login\">"); if (yt_myPic[0]) { sb_add(b, "<img width=\"32\" height=\"32\" style=\"border-radius:16px;display:block\" alt=\"\""); yt_attr(p, "src", yt_myPic); sb_add(b, ">"); } else sb_esc(b, yt_me); sb_add(b, "</a>"); }
    else sb_add(b, "<a class=\"in1\" href=\"jgyt:login\">" YI_USER "<span>\xEB\xA1\x9C\xEA\xB7\xB8\xEC\x9D\xB8</span></a>");
    sb_add(b, "</div></div><div class=\"sd\">");
    for (int i = 0; i < 3; i++)
    {
        sb_add(b, i == nav ? "<a class=\"n on\" href=\"" : "<a class=\"n\" href=\""); sb_add(b, n[i].href); sb_add(b, "\">");
        sb_add(b, n[i].icon ? n[i].icon : nav == 0 ? YI_HOMEF : YI_HOME); sb_add(b, n[i].name); sb_add(b, "</a>");
    }
    sb_add(b, "<a class=\"n\" href=\"jgyt:login\">" YI_USER "\xEB\x82\xB4 \xED\x8E\x98\xEC\x9D\xB4\xEC\xA7\x80</a><div class=\"ft\"><a href=\"/t/terms\">\xEC\x95\xBD\xEA\xB4\x80</a></div></div><div class=\"mn\">");
    for (int i = 0; i < 3; i++) { sb_add(b, "<a href=\""); sb_add(b, n[i].href); sb_add(b, "\">"); sb_add(b, n[i].icon ? n[i].icon : nav == 0 ? YI_HOMEF : YI_HOME); sb_add(b, n[i].name); sb_add(b, "</a>"); }
    sb_add(b, "<a href=\"jgyt:login\">" YI_USER "\xEB\x82\xB4 \xED\x8E\x98\xEC\x9D\xB4\xEC\xA7\x80</a></div><main>");
}
static void yt_end(YTP* p) { sb_add(&p->b, "</main></body></html>"); }

/* Buttons that ask for another version of the list (number i of the page keeps its token) */
static int yt_chip(YTP* p, int r, int i, const char* api)
{
    char a[120], w[40]; int k, on;
    if (!yt_at(p, r, "text", a, sizeof(a))) return 0;
    k = jd_at(&p->d, r, "isSelected"); if (k < 0) k = jd_at(&p->d, r, "selected");
    on = k >= 0 && jd_is(&p->d, k, "true");
    snprintf(w, sizeof(w), "<a id=\"jgc%d\" href=\"jgyt:chip%d\"", i, i);
    sb_add(&p->b, w); if (on) sb_add(&p->b, " class=\"on\"");
    if ((k = jd_find(&p->d, r, "token")) >= 0) { char* t = p->more; jd_text(&p->d, k, t, sizeof(p->more)); yt_attr(p, "data-t", t); yt_attr(p, "data-api", api); t[0] = '\0'; }
    snprintf(w, sizeof(w), " data-w=\"%d%d\">", p->wide, p->noChannel); sb_add(&p->b, w);
    sb_esc(&p->b, a); sb_add(&p->b, "</a>");
    return 1;
}
static void yt_chips(YTP* p, int below, const char* key, const char* api)
{
    int n = 0;
    if (jd_find(&p->d, below, key) < 0) return;
    sb_add(&p->b, "<div class=\"chips\">");
    for (int k = below; (k = jd_find_from(&p->d, below, k, key)) >= 0 && n < 14; ) n += yt_chip(p, k, n, api);
    sb_add(&p->b, "</div>");
}

/* ---- Pages ---- */
static void yt_nothing(YTP* p, const char* head, const char* text)
{
    sb_add(&p->b, "<div class=\"ns\"><b>"); sb_add(&p->b, head); sb_add(&p->b, "</b><p>"); sb_add(&p->b, text); sb_add(&p->b, "</p></div>");
}
static void yt_page_search(YTP* p, const char* query)
{
    int sec = jd_find(&p->d, 0, "primaryContents");
    p->wide = 1;
    yt_top(p, query, query, "", -1);
    sb_add(&p->b, "<div class=\"sr\">");
    yt_chips(p, jd_at(&p->d, 0, "header"), "chipCloudChipRenderer", "search");
    sb_add(&p->b, "<div id=\"jglist\">");
    yt_list(p, jd_at(&p->d, sec, "sectionListRenderer.contents"));
    if (!p->count) yt_nothing(p, "\xEA\xB2\x80\xEC\x83\x89 \xEA\xB2\xB0\xEA\xB3\xBC \xEC\x97\x86\xEC\x9D\x8C", "\xEB\x8B\xA4\xEB\xA5\xB8 \xEA\xB2\x80\xEC\x83\x89\xEC\x96\xB4\xEB\xA5\xBC \xEC\x8B\x9C\xEB\x8F\x84\xED\x95\xB4 \xEB\xB3\xB4\xEC\x84\xB8\xEC\x9A\x94");
    yt_more_mark(p, "search", "jgmore");
    sb_add(&p->b, "</div></div>"); yt_end(p);
}

/* First page: head, then yt_list for what YouTube recommends; without an account that is empty and
 * the caller adds popular videos from searches with yt_home_fill */
static void yt_home_head(YTP* p)
{
    static const char* const chip[] = {
        "\xEC\x9D\x8C\xEC\x95\x85", "\xEB\x89\xB4\xEC\x8A\xA4", "\xEC\x8B\xA4\xEC\x8B\x9C\xEA\xB0\x84 \xEB\x9D\xBC\xEC\x9D\xB4\xEB\xB8\x8C", "\xEA\xB2\x8C\xEC\x9E\x84", "\xEC\x98\x88\xEB\x8A\xA5",
        "\xEB\x93\x9C\xEB\x9D\xBC\xEB\xA7\x88", "\xEC\x98\x81\xED\x99\x94", "\xEC\x9A\x94\xEB\xA6\xAC", "\xEC\x97\xAC\xED\x96\x89", "\xEC\x9E\x90\xEC\x97\xB0", "\xEC\x8A\xA4\xED\x8F\xAC\xEC\xB8\xA0", "\xEA\xB3\xBC\xED\x95\x99", "\xEC\xBD\x94\xEB\x94\xA9" };
    yt_top(p, "YouTube", "", "", 0);
    sb_add(&p->b, "<div class=\"hm\"><div class=\"chips\"><a class=\"on\" href=\"/\">\xEC\xA0\x84\xEC\xB2\xB4</a>");
    for (int i = 0; i < 13; i++) { sb_add(&p->b, "<a"); char u[120]; snprintf(u, sizeof(u), "/results?search_query=%s", chip[i]); for (char* q = u; *q; q++) if (*q == ' ') *q = '+'; yt_attr(p, "href", u); sb_add(&p->b, ">"); sb_add(&p->b, chip[i]); sb_add(&p->b, "</a>"); }
    sb_add(&p->b, "</div><div class=\"g\" id=\"jglist\">");
}
static void yt_home_end(YTP* p) { yt_more_mark(p, "browse", "jgmore"); sb_add(&p->b, "</div></div>"); yt_end(p); }
/* Videos from n searches (JSON each), taken in turn; a row of Shorts behind the first two rows */
static void yt_home_fill(YTP* p, const JDOC* s, int n, int max)
{
    int at[8], done = 0, shelf = 0, i; JDOC keep = p->d;
    for (i = 0; i < n && i < 8; i++) at[i] = 0;
    while (done < max)
    {
        int any = 0;
        for (i = 0; i < n && i < 8 && done < max; i++)
        {
            YTV v;
            if (!s[i].t || at[i] < 0 || (at[i] = jd_find_from(&s[i], 0, at[i], "videoRenderer")) < 0) continue;
            p->d = s[i]; yt_from_renderer(p, at[i], &v); any = 1;
            if (!v.dur[0] && !v.live) continue;
            { int before = p->count; yt_card(p, &v); done += p->count > before; }
            if (done == 8 && !shelf)
                for (int k = 0; k < n && !shelf; k++)
                {
                    int g = s[k].t ? jd_find(&s[k], 0, "gridShelfViewModel") : -1;
                    if (g >= 0) { p->d = s[k]; yt_short_shelf(p, g, 5); shelf = 1; }
                }
        }
        if (!any) break;
    }
    p->d = keep;
}

/* Channel, playlist, feed: whatever the page has */
static void yt_page_browse(YTP* p, int nav)
{
    char a[600], u[600], name[200]; int h = jd_find(&p->d, 0, "pageHeaderViewModel"), tabs = jd_find(&p->d, 0, "tabs"), sel = -1, c, k, shorts = 0;
    if (!yt_at(p, 0, "metadata.channelMetadataRenderer.title", name, sizeof(name))) yt_at(p, h, "title", name, sizeof(name));
    if (!name[0]) yt_below(p, h, "content", name, sizeof(name));
    yt_top(p, name[0] ? name : "YouTube", "", "", nav);
    sb_add(&p->b, "<div class=\"cn\">");
    if (h >= 0)
    {
        yt_pic(p, jd_find(&p->d, jd_at(&p->d, h, "banner"), "sources"), 1280, u, sizeof(u));
        if (u[0]) { sb_add(&p->b, "<div class=\"bn\"><img alt=\"\""); yt_attr(p, "src", u); sb_add(&p->b, "></div>"); }
        yt_pic(p, jd_find(&p->d, jd_at(&p->d, h, "image"), "sources"), 160, u, sizeof(u));
        if (jd_at(&p->d, 0, "metadata.channelMetadataRenderer") >= 0) p->noChannel = 1;
        sb_add(&p->b, "<div class=\"ch\">"); if (p->noChannel) yt_avatar(p, "", u);
        sb_add(&p->b, "<div class=\"tx\"><h1>"); sb_esc(&p->b, name);
        if ((k = jd_find(&p->d, jd_at(&p->d, h, "title"), "imageName")) >= 0 && p->d.s[p->d.t[k].s] == 'C') sb_add(&p->b, YI_OK);
        sb_add(&p->b, "</h1><p>");
        int rows = jd_at(&p->d, h, "metadata.contentMetadataViewModel.metadataRows"), n = 0;
        for (c = jd_first(&p->d, rows); c >= 0; c = jd_next(&p->d, rows, c))
        {
            int parts = jd_at(&p->d, c, "metadataParts");
            for (k = jd_first(&p->d, parts); k >= 0; k = jd_next(&p->d, parts, k))
            {
                if (!yt_at(p, k, "accessibilityLabel", a, sizeof(a))) yt_at(p, k, "text", a, sizeof(a));
                if (!a[0]) continue;
                if (n++) sb_add(&p->b, " \xE2\x80\xA2 ");
                if (a[0] == '@') { sb_add(&p->b, "<b style=\"color:var(--t);font-weight:500\">"); sb_esc(&p->b, a); sb_add(&p->b, "</b>"); } else sb_esc(&p->b, a);
            }
        }
        sb_add(&p->b, "</p>");
        yt_below(p, jd_at(&p->d, h, "description"), "description", a, sizeof(a));
        if (a[0]) { sb_add(&p->b, "<p class=\"ln\">"); sb_esc(&p->b, a); sb_add(&p->b, "</p>"); }
        if (p->noChannel) sb_add(&p->b, "<a class=\"sb\" href=\"jgyt:sub\">\xEA\xB5\xAC\xEB\x8F\x85</a>");
        sb_add(&p->b, "</div></div>");
    }
    if (p->noChannel) sb_add(&p->b, "<div class=\"tb\">");
    for (c = jd_first(&p->d, tabs); c >= 0; c = jd_next(&p->d, tabs, c))
    {
        int t = jd_at(&p->d, c, "tabRenderer"), on;
        if (t < 0) continue;
        on = (k = jd_at(&p->d, t, "selected")) >= 0 && jd_is(&p->d, k, "true");
        if (on) sel = t;
        if (!p->noChannel || !yt_at(p, t, "title", a, sizeof(a))) continue;
        yt_at(p, t, "endpoint.commandMetadata.webCommandMetadata.url", u, sizeof(u));
        sb_add(&p->b, "<a"); if (on) sb_add(&p->b, " class=\"on\""); yt_attr(p, "href", u); sb_add(&p->b, ">"); sb_esc(&p->b, a); sb_add(&p->b, "</a>");
    }
    if (p->noChannel) sb_add(&p->b, "</div>");
    if (sel < 0) sel = jd_at(&p->d, 0, "contents");
    k = jd_find(&p->d, sel, "richGridRenderer");
    if (k >= 0) yt_chips(p, jd_at(&p->d, k, "header"), "chipViewModel", "browse");
    c = jd_at(&p->d, k, "contents");
    if (c < 0) c = jd_find(&p->d, sel, "contents");
    shorts = k >= 0 && jd_find(&p->d, c, "shortsLockupViewModel") >= 0 && jd_find(&p->d, c, "lockupViewModel") < 0;
    if (c >= 0 && k < 0 && jd_find(&p->d, sel, "playlistVideoRenderer") >= 0) p->wide = 1;
    sb_add(&p->b, shorts ? "<div class=\"sg\" id=\"jglist\">" : p->wide ? "<div class=\"sr\" id=\"jglist\">" : "<div class=\"g\" id=\"jglist\">");
    yt_list(p, c);
    if (!p->count) { sb_add(&p->b, "<div class=\"full\">"); yt_nothing(p, "\xED\x91\x9C\xEC\x8B\x9C\xED\x95\xA0 \xEB\x8F\x99\xEC\x98\x81\xEC\x83\x81\xEC\x9D\xB4 \xEC\x97\x86\xEC\x8A\xB5\xEB\x8B\x88\xEB\x8B\xA4", nav == 2 ? "\xEB\xA1\x9C\xEA\xB7\xB8\xEC\x9D\xB8\xED\x95\x98\xEB\xA9\xB4 \xEA\xB5\xAC\xEB\x8F\x85\xED\x95\x9C \xEC\xB1\x84\xEB\x84\x90\xEC\x9D\x98 \xEB\x8F\x99\xEC\x98\x81\xEC\x83\x81\xEC\x9D\xB4 \xEB\x82\x98\xEC\x98\xB5\xEB\x8B\x88\xEB\x8B\xA4" : ""); sb_add(&p->b, "</div>"); }
    yt_more_mark(p, "browse", "jgmore");
    sb_add(&p->b, "</div></div>"); yt_end(p);
}

static void yt_quality(YTP* p, const char* vid, const char* path, int q, const char* cls)
{
    static const int h[6] = { 2160, 1440, 1080, 720, 480, 360 }; char w[200];
    sb_add(&p->b, "<div class=\"qm"); sb_add(&p->b, cls); sb_add(&p->b, "\" id=\"jgq\">");
    for (int i = 0; i < 6; i++) { snprintf(w, sizeof(w), "<a%s href=\"%s%s%cq=%d\">%dp%s</a>", h[i] == q ? " class=\"on\"" : "", path, vid, strchr(path, '?') ? '&' : '?', h[i], h[i], h[i] == 2160 ? " 4K" : h[i] >= 720 ? " HD" : ""); sb_add(&p->b, w); }
    sb_add(&p->b, "</div>");
}
static void yt_page_watch(YTP* p, const char* vid, int q)
{
    static char big[20000]; char a[600], u[600]; YTV v; int one = jd_find(&p->d, 0, "videoPrimaryInfoRenderer"), two = jd_find(&p->d, 0, "videoSecondaryInfoRenderer"), k, res;
    char title[400];
    yt_at(p, one, "title", title, sizeof(title));
    yt_top(p, title[0] ? title : "YouTube", "", "w", -1);
    sb_add(&p->b, "<div class=\"wt\"><div class=\"pm\"><div id=\"jgplayer\"><img alt=\"\" src=\"https://i.ytimg.com/vi/"); sb_esc(&p->b, vid); sb_add(&p->b, "/hqdefault.jpg\"></div><h1 id=\"jgtitle\">"); sb_esc(&p->b, title); sb_add(&p->b, "</h1><div class=\"ow\"><div>");
    memset(&v, 0, sizeof(v));
    k = jd_at(&p->d, two, "owner.videoOwnerRenderer");
    yt_at(p, k, "title", v.ch, sizeof(v.ch)); yt_below(p, jd_at(&p->d, k, "navigationEndpoint"), "url", v.churl, sizeof(v.churl));
    yt_pic(p, jd_at(&p->d, k, "thumbnail.thumbnails"), 80, v.av, sizeof(v.av)); v.ok = jd_at(&p->d, k, "badges") >= 0;
    if (!v.ch[0] && (k = jd_find(&p->d, two, "avatarStackViewModel")) >= 0) { yt_below(p, k, "content", v.ch, sizeof(v.ch)); yt_pic(p, jd_find(&p->d, k, "sources"), 80, v.av, sizeof(v.av)); yt_below(p, k, "canonicalBaseUrl", v.churl, sizeof(v.churl)); }
    yt_avatar(p, v.churl, v.av);
    sb_add(&p->b, "<div style=\"min-width:0\"><b>"); yt_name(p, &v); sb_add(&p->b, "</b><i>");
    yt_at(p, jd_at(&p->d, two, "owner.videoOwnerRenderer"), "subscriberCountText", a, sizeof(a)); sb_esc(&p->b, a);
    sb_add(&p->b, "</i></div><a class=\"sb\" href=\"jgyt:sub\">\xEA\xB5\xAC\xEB\x8F\x85</a></div><div><a class=\"pl a\" href=\"jgyt:like\">" YI_LIKE);
    k = jd_find(&p->d, jd_find(&p->d, one, "likeButtonViewModel"), "defaultButtonViewModel");
    yt_below(p, k, "title", a, sizeof(a)); sb_esc(&p->b, a[0] ? a : "\xEC\xA2\x8B\xEC\x95\x84\xEC\x9A\x94");
    snprintf(a, sizeof(a), "%dp", q);
    sb_add(&p->b, "</a><a class=\"pl b\" href=\"jgyt:like\">" YI_NOLIKE "</a><a class=\"pl\" href=\"jgyt:share\">" YI_SHARE "\xEA\xB3\xB5\xEC\x9C\xA0</a><a class=\"pl\" href=\"jgyt:q\">" YI_GEAR "\xED\x99\x94\xEC\xA7\x88 "); sb_add(&p->b, a); sb_add(&p->b, "</a></div></div>");
    yt_quality(p, vid, "/watch?v=", q, "");
    sb_add(&p->b, "<div class=\"db\" id=\"jgdesc\"><b>");
    k = jd_at(&p->d, one, "viewCount.videoViewCountRenderer");
    if (!yt_at(p, k, "shortViewCount", a, sizeof(a))) yt_at(p, k, "viewCount", a, sizeof(a));
    sb_esc(&p->b, a); sb_add(&p->b, "  ");
    if (!yt_at(p, one, "relativeDateText", a, sizeof(a))) yt_at(p, one, "dateText", a, sizeof(a));
    sb_esc(&p->b, a); sb_add(&p->b, "</b>");
    yt_at(p, two, "attributedDescription", big, sizeof(big));
    if (!big[0]) yt_at(p, two, "description", big, sizeof(big));
    sb_add(&p->b, "<div class=\"tt\">");
    for (char* s = big; *s; )           /* addresses become links */
    {
        int n = 0; char c;
        if ((!memcmp(s, "https://", 8) || !memcmp(s, "http://", 7)) && (s == big || (unsigned char)s[-1] <= ' ' || s[-1] == '(')) while ((unsigned char)s[n] > ' ' && s[n] != ')' && n < 700) n++;
        if (n) { c = s[n]; s[n] = '\0'; sb_add(&p->b, "<a target=\"_blank\""); yt_attr(p, "href", s); sb_add(&p->b, ">"); sb_esc(&p->b, s); sb_add(&p->b, "</a>"); s[n] = c; s += n; continue; }
        while (s[n] && (n == 0 || s[n] != 'h' || (memcmp(s + n, "https://", 8) && memcmp(s + n, "http://", 7)))) n++;
        c = s[n]; s[n] = '\0'; sb_esc(&p->b, s); s[n] = c; s += n;
    }
    sb_add(&p->b, "</div><a class=\"mo\" href=\"jgyt:desc\" id=\"jgmo\">...\xEB\x8D\x94\xEB\xB3\xB4\xEA\xB8\xB0</a></div>");
    /* the comments come later, below the video (wide window) */
    res = jd_find(&p->d, 0, "results");
    u[0] = '\0';
    for (k = res; (k = jd_find_from(&p->d, res, k, "itemSectionRenderer")) >= 0; )
    {
        int id = jd_at(&p->d, k, "sectionIdentifier");
        if (id >= 0 && jd_is(&p->d, id, "comment-item-section")) { yt_below(p, k, "token", u, sizeof(u)); break; }
    }
    sb_add(&p->b, "<div id=\"jgcom\""); if (u[0]) yt_attr(p, "data-t", u); sb_add(&p->b, "></div></div><div class=\"sc\"><div id=\"jglist\">");
    p->wide = 2;
    k = jd_at(&p->d, 0, "contents.twoColumnWatchNextResults.secondaryResults.secondaryResults.results");
    yt_list(p, k);
    yt_more_mark(p, "next", "jgmore");
    sb_add(&p->b, "</div></div></div>"); yt_end(p);
}

/* A Short: the picture as high as the window, buttons at its right side. The data may be missing (d empty). */
static void yt_page_short(YTP* p, const char* vid, int q)
{
    char a[300], pic[600]; int o = p->d.n ? 0 : -1, k;
    yt_top(p, "Shorts", "", "", 1);
    sb_add(&p->b, "<div class=\"so\"><div id=\"jgplayer\"><img alt=\"\" src=\"https://i.ytimg.com/vi/"); sb_esc(&p->b, vid); sb_add(&p->b, "/hqdefault.jpg\"></div><div class=\"bt\"><a href=\"jgyt:like\"><span>" YI_LIKE "</span>");
    k = jd_find(&p->d, jd_find(&p->d, o, "likeButtonViewModel"), "defaultButtonViewModel");
    yt_below(p, k, "title", a, sizeof(a)); sb_esc(&p->b, a[0] ? a : "\xEC\xA2\x8B\xEC\x95\x84\xEC\x9A\x94");
    sb_add(&p->b, "</a><a href=\"jgyt:like\"><span>" YI_NOLIKE "</span>\xEC\x8B\xAB\xEC\x96\xB4\xEC\x9A\x94</a><a href=\"/watch?v="); sb_esc(&p->b, vid);
    sb_add(&p->b, "\"><span>" YI_TALK "</span>\xEB\x8C\x93\xEA\xB8\x80</a><a href=\"jgyt:share\"><span>" YI_SHARE "</span>\xEA\xB3\xB5\xEC\x9C\xA0</a><a href=\"jgyt:q\"><span>" YI_GEAR "</span>\xED\x99\x94\xEC\xA7\x88</a>");
    k = jd_find(&p->d, o, "reelPlayerOverlayRenderer"); pic[0] = a[0] = '\0';
    if (k >= 0) { yt_pic(p, jd_find(&p->d, jd_find(&p->d, k, "decoratedAvatarViewModel"), "sources"), 88, pic, sizeof(pic)); yt_below(p, jd_find(&p->d, k, "reelChannelBarViewModel"), "url", a, sizeof(a)); }
    if (pic[0]) yt_avatar(p, a, pic);
    sb_add(&p->b, "</div></div><div class=\"ud\"><a href=\"jgyt:prev\">" YI_UP "</a><a href=\"jgyt:next\">" YI_DNARR "</a></div>");
    yt_quality(p, vid, "/shorts/", q, " fx");
    yt_end(p);
}

#endif
