/*
 * ai_json.h - a growing buffer, and reading and writing JSON without building a tree: a value is a piece of the text.
 * Include after jgapp.h and jgfield.h (utf8_valid, utf8_put, utf8_from_euckr).
 */
#ifndef AI_JSON_H
#define AI_JSON_H
DLLIMP int strcmp(const char* a, const char* b);

/* ------------------------------------------------------------------ buffer */
typedef struct { char* p; int n, cap, bad; } BUF;       /* always ends with a 0 that n does not count */

static void buf_free(BUF* b) { if (b->p) free(b->p); b->p = 0; b->n = b->cap = b->bad = 0; }
static void buf_clear(BUF* b) { b->n = b->bad = 0; if (b->p) b->p[0] = 0; }

static int buf_room(BUF* b, int more)
{
    if (b->bad || more < 0 || more > 0x30000000 - b->n) { b->bad = 1; return 0; }
    if (b->n + more + 1 <= b->cap) return 1;
    int cap = b->n + more + 1;
    cap = cap < 256 ? 256 : cap < 0x20000000 ? cap + cap / 2 : cap;
    char* p = (char*)malloc((QWORD)cap);
    if (!p) { b->bad = 1; return 0; }
    if (b->n) memcpy(p, b->p, (QWORD)b->n);
    if (b->p) free(b->p);
    p[b->n] = 0;
    b->p = p; b->cap = cap;
    return 1;
}

static void buf_add(BUF* b, const void* s, int n)
{
    if (!buf_room(b, n)) return;
    if (n) memcpy(b->p + b->n, s, (QWORD)n);
    b->n += n;
    b->p[b->n] = 0;
}

static void buf_str(BUF* b, const char* s) { buf_add(b, s, (int)strlen(s)); }
static void buf_ch(BUF* b, char c) { buf_add(b, &c, 1); }

/* ----------------------------------------------------------------- writing */
/* "..." of any bytes: what is not UTF-8 is taken for Korean in two bytes, so that the result is always valid */
static void buf_json(BUF* b, const char* s, int n)
{
    static const char hex[] = "0123456789abcdef";
    char* u = 0;
    if (!utf8_valid(s, n))
    {
        if (!(u = (char*)malloc((QWORD)n * 3 + 8))) { b->bad = 1; return; }
        n = utf8_from_euckr(s, n, u, n * 3 + 8);
        s = u;
        if (!utf8_valid(s, n)) for (int i = 0; i < n; ++i) if ((BYTE)u[i] >= 0x80) u[i] = '?';
    }
    buf_ch(b, '"');
    for (int i = 0, from = 0; i <= n; ++i)
    {
        BYTE c = i < n ? (BYTE)s[i] : 0;
        if (i < n && c >= 32 && c != '"' && c != '\\' && c != 127) continue;
        buf_add(b, s + from, i - from);
        from = i + 1;
        if (i == n) break;
        if (c == '\n') buf_str(b, "\\n");
        else if (c == '\t') buf_str(b, "\\t");
        else if (c == '\r') buf_str(b, "\\r");
        else if (c == '"' || c == '\\') { buf_ch(b, '\\'); buf_ch(b, (char)c); }
        else { buf_str(b, "\\u00"); buf_ch(b, hex[c >> 4]); buf_ch(b, hex[c & 15]); }
    }
    buf_ch(b, '"');
    if (u) free(u);
}

static void buf_jsons(BUF* b, const char* s) { buf_json(b, s, (int)strlen(s)); }

/* ----------------------------------------------------------------- reading */
typedef struct { const char* p; int n; } JV;            /* n 0: there is no such value */

static const char* js_ws(const char* p, const char* e) { while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p; return p; }

static const char* js_skip_str(const char* p, const char* e)
{
    if (p >= e || *p != '"') return 0;
    for (++p; p < e; ++p)
    {
        if ((BYTE)*p < 32) return 0;
        if (*p == '"') return p + 1;
        if (*p != '\\') continue;
        if (++p >= e) return 0;
        if (*p == 'u')
        {
            for (int k = 0; k < 4; ++k) { if (++p >= e) return 0; char c = low(*p); if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0; }
        }
        else if (*p != '"' && *p != '\\' && *p != '/' && *p != 'b' && *p != 'f' && *p != 'n' && *p != 'r' && *p != 't') return 0;
    }
    return 0;
}

/* The end of the value at p, or 0 when it is not valid JSON */
static const char* js_skip(const char* p, const char* e, int depth)
{
    p = js_ws(p, e);
    if (p >= e || depth > 60) return 0;
    if (*p == '"') return js_skip_str(p, e);
    if (*p == '{' || *p == '[')
    {
        char close = *p == '{' ? '}' : ']';
        p = js_ws(p + 1, e);
        if (p < e && *p == close) return p + 1;
        while (1)
        {
            if (close == '}')
            {
                if (!(p = js_skip_str(js_ws(p, e), e))) return 0;
                p = js_ws(p, e);
                if (p >= e || *p != ':') return 0;
                ++p;
            }
            if (!(p = js_skip(p, e, depth + 1))) return 0;
            p = js_ws(p, e);
            if (p >= e) return 0;
            if (*p == close) return p + 1;
            if (*p != ',') return 0;
            ++p;
        }
    }
    const char* w = *p == 't' ? "true" : *p == 'f' ? "false" : *p == 'n' ? "null" : 0;
    if (w) { for (; *w; ++w, ++p) if (p >= e || *p != *w) return 0; return p; }
    const char* s = p;
    if (*p == '-') ++p;
    int digits = 0;
    while (p < e && ((*p >= '0' && *p <= '9') || *p == '.' || *p == 'e' || *p == 'E' || ((*p == '+' || *p == '-') && p > s))) { if (*p >= '0' && *p <= '9') ++digits; ++p; }
    return digits ? p : 0;
}

/* The whole text as one value; n is 0 when it is not valid */
static JV js_parse(const char* s, int n)
{
    JV v = {0, 0};
    const char *e = s + n, *p = js_ws(s, e), *q = n > 0 ? js_skip(p, e, 0) : 0;
    if (q && js_ws(q, e) == e) { v.p = p; v.n = (int)(q - p); }
    return v;
}

/* Value number i of a list, or the value of member i of an object (then *key is its name with the quotes) */
static JV js_at(JV o, int i, JV* key)
{
    JV v = {0, 0};
    if (o.n < 2 || (*o.p != '{' && *o.p != '[')) return v;
    const char *e = o.p + o.n, *p = js_ws(o.p + 1, e);
    int obj = *o.p == '{';
    while (p < e && *p != '}' && *p != ']')
    {
        const char* k = p;
        if (obj) { p = js_skip_str(p, e); if (key) { key->p = k; key->n = (int)(p - k); } p = js_ws(js_ws(p, e) + 1, e); }
        const char* q = js_skip(p, e, 0);
        if (!q) return v;
        if (!i--) { v.p = p; v.n = (int)(q - p); return v; }
        p = js_ws(q, e);
        if (p < e && *p == ',') p = js_ws(p + 1, e);
    }
    return v;
}

static JV js_get(JV o, const char* name)
{
    JV v = {0, 0}, k;
    int n = (int)strlen(name);
    if (!o.n || *o.p != '{') return v;
    for (int i = 0; ; ++i)
    {
        JV x = js_at(o, i, &k);
        if (!x.n) return v;
        if (k.n == n + 2 && !memcmp(k.p + 1, name, (QWORD)n)) return x;
    }
}

static int js_is_str(JV v) { return v.n >= 2 && *v.p == '"'; }

/* The text of a string, added to out */
static void js_text(JV v, BUF* out)
{
    if (!js_is_str(v)) return;
    const char *p = v.p + 1, *e = v.p + v.n - 1;
    while (p < e)
    {
        const char* s = p;
        while (p < e && *p != '\\') ++p;
        buf_add(out, s, (int)(p - s));
        if (p >= e) break;
        char c = p[1];
        p += 2;
        if (c == 'n') buf_ch(out, '\n');
        else if (c == 't') buf_ch(out, '\t');
        else if (c == 'r') buf_ch(out, '\r');
        else if (c == 'b' || c == 'f') buf_ch(out, ' ');
        else if (c != 'u') buf_ch(out, c);
        else
        {
            DWORD u[2] = {0, 0};
            char t[8];
            for (int h = 0; h < 2; ++h)
            {
                for (int k = 0; k < 4; ++k) { char d = low(*p++); u[h] = u[h] << 4 | (DWORD)(d <= '9' ? d - '0' : d - 'a' + 10); }
                if (h || u[0] < 0xD800 || u[0] > 0xDBFF || e - p < 6 || p[0] != '\\' || p[1] != 'u') break;
                p += 2;
            }
            if (u[0] >= 0xD800 && u[0] <= 0xDFFF) u[0] = u[0] <= 0xDBFF && u[1] >= 0xDC00 && u[1] <= 0xDFFF ? 0x10000 + ((u[0] - 0xD800) << 10) + (u[1] - 0xDC00) : 0xFFFD;
            if (!u[0]) u[0] = 0xFFFD;                   /* no 0 inside of a text */
            buf_add(out, t, utf8_put(t, u[0]));
        }
    }
}

/* The text of a member; 0 when it is missing or too long. out is always closed */
static int js_copy(JV o, const char* name, char* out, int cap)
{
    BUF b = {0, 0, 0, 0};
    JV v = js_get(o, name);
    int ok;
    out[0] = 0;
    if (!js_is_str(v)) return 0;
    js_text(v, &b);
    ok = !b.bad && b.n < cap;
    if (ok && b.n) memcpy(out, b.p, (QWORD)b.n + 1);
    buf_free(&b);
    return ok;
}

static int js_is(JV o, const char* name, const char* text)
{
    JV v = js_get(o, name);
    int n = (int)strlen(text);
    return v.n == n + 2 && *v.p == '"' && !memcmp(v.p + 1, text, (QWORD)n);
}

static long long js_num(JV o, const char* name, long long other)
{
    JV v = js_get(o, name);
    long long r = 0;
    int i = 0, neg = 0;
    if (!v.n || (*v.p != '-' && (*v.p < '0' || *v.p > '9'))) return other;
    if (*v.p == '-') { neg = 1; i = 1; }
    for (; i < v.n && v.p[i] >= '0' && v.p[i] <= '9' && r < 1000000000000000LL; ++i) r = r * 10 + v.p[i] - '0';
    return neg ? -r : r;
}
#endif
