/*
 * mail_core.h - reads and writes mail as it is on the wire: base64, quoted-printable, character sets, headers, MIME
 * parts, HTML as text, and a new message. No network and no window. Include after utf8_euckr.h, jgapp.h, jgfield.h.
 */
#ifndef MAIL_CORE_H
#define MAIL_CORE_H

/* ------------------------------------------------------------------ buffer */
typedef struct { char* p; int n, cap, bad; } BUF;       /* always ends with a 0 that n does not count */

static void buf_free(BUF* b) { if (b->p) free(b->p); b->p = 0; b->n = b->cap = b->bad = 0; }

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
    memcpy(b->p + b->n, s, (QWORD)n);
    b->n += n;
    b->p[b->n] = 0;
}

static void buf_str(BUF* b, const char* s) { buf_add(b, s, (int)strlen(s)); }
static void buf_ch(BUF* b, char c) { buf_add(b, &c, 1); }

/* ------------------------------------------------------------------- text */
static int same_n(const char* a, const char* b, int n)  /* large and small letters alike */
{
    for (int i = 0; i < n; ++i) if (low(a[i]) != low(b[i]) || !a[i]) return 0;
    return 1;
}
static int same(const char* a, const char* b) { int n = (int)strlen(a); return n == (int)strlen(b) && same_n(a, b, n); }

static int b64_value(int c)
{
    return c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
         : c == '+' ? 62 : c == '/' ? 63 : -1;
}

static void b64_decode(const char* s, int n, BUF* out)
{
    DWORD v = 0;
    int bits = 0;
    if (!buf_room(out, n / 4 * 3 + 3)) return;
    for (int i = 0; i < n; ++i)
    {
        if (s[i] == '=') { bits = 0; v = 0; continue; }         /* also between two pieces that were joined */
        int d = b64_value((BYTE)s[i]);
        if (d < 0) continue;
        v = v << 6 | (DWORD)d; bits += 6;
        if (bits >= 8) { bits -= 8; out->p[out->n++] = (char)(v >> bits); }
    }
    out->p[out->n] = 0;
}

/* line: bytes of text per line, 0 = one line */
static void b64_encode(const void* data, int n, int line, BUF* out)
{
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const BYTE* s = (const BYTE*)data;
    int col = 0;
    if (!buf_room(out, (n + 2) / 3 * 4 + (line ? (n + 2) / 3 * 4 / line * 2 + 2 : 0))) return;
    char* o = out->p + out->n;
    for (int i = 0; i < n; i += 3)
    {
        DWORD v = (DWORD)s[i] << 16 | (i + 1 < n ? (DWORD)s[i + 1] << 8 : 0) | (i + 2 < n ? s[i + 2] : 0);
        *o++ = t[v >> 18]; *o++ = t[v >> 12 & 63];
        *o++ = i + 1 < n ? t[v >> 6 & 63] : '='; *o++ = i + 2 < n ? t[v & 63] : '=';
        if (line && (col += 4) >= line && i + 3 < n) { *o++ = '\r'; *o++ = '\n'; col = 0; }
    }
    *o = 0;
    out->n = (int)(o - out->p);
}

static int hex_value(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

/* word: the form used in headers, where _ is a space */
static void qp_decode(const char* s, int n, int word, BUF* out)
{
    if (!buf_room(out, n)) return;
    for (int i = 0; i < n; ++i)
    {
        char c = s[i];
        if (c == '=' && i + 2 < n && hex_value(s[i + 1]) >= 0 && hex_value(s[i + 2]) >= 0)
        {
            c = (char)(hex_value(s[i + 1]) << 4 | hex_value(s[i + 2]));
            i += 2;
        }
        else if (c == '=' && !word)                             /* the line goes on */
        {
            int k = i + 1;
            while (k < n && (s[k] == ' ' || s[k] == '\t')) ++k;
            if (k < n && s[k] == '\r') ++k;
            if (k < n && s[k] == '\n') { i = k; continue; }
            if (k >= n) break;
        }
        else if (c == '_' && word) c = ' ';
        out->p[out->n++] = c;
    }
    out->p[out->n] = 0;
}

static int is_korean_set(const char* cs)
{
    return same(cs, "euc-kr") || same_n(cs, "ks_c_5601", 9) || same(cs, "cp949") || same_n(cs, "ksc5601", 7) || same(cs, "uhc") || same(cs, "ms949") || same(cs, "windows-949");
}

/* Only what this system can draw: line ends as \n, no control characters, other letters replaced */
static void text_clean(const char* s, int n, BUF* out)
{
    for (int i = 0; i < n; )
    {
        BYTE c = (BYTE)s[i];
        if (c < 0x80)
        {
            if (c == '\r') { if (i + 1 >= n || s[i + 1] != '\n') buf_ch(out, '\n'); }
            else if (c == '\t') buf_str(out, "    ");
            else if (c == '\n' || (c >= 32 && c < 127)) buf_ch(out, (char)c);
            ++i;
            continue;
        }
        char k[8], u[24];
        int used = 0, m = jg_utf8_step_to_euckr(s + i, (unsigned)(n - i), k, sizeof(k), &used);
        if (used <= 0) used = 1;
        if (m > 0) buf_add(out, u, utf8_from_euckr(k, m, u, sizeof(u)));
        else if (used == 3 && c >= 0xE3 && c <= 0xED) buf_ch(out, '?');        /* a letter without a picture */
        i += used;
    }
}

/* Bytes in the character set cs as clean UTF-8 */
static void text_decode(const char* cs, const char* s, int n, BUF* out)
{
    BUF t = {0, 0, 0, 0};
    if (same(cs, "utf-8") || same(cs, "utf8") || !is_korean_set(cs))
    {
        if (utf8_valid(s, n)) { text_clean(s, n, out); return; }
        if (same_n(cs, "iso-8859-", 9) || same_n(cs, "windows-125", 11))
        {
            for (int i = 0; i < n; ++i) { char u[4]; buf_add(&t, u, utf8_put(u, (BYTE)s[i])); }
            text_clean(t.p, t.n, out);
            buf_free(&t);
            return;
        }
        if (same(cs, "utf-8") || same(cs, "utf8")) { text_clean(s, n, out); return; }       /* cut somewhere */
    }
    if (buf_room(&t, n * 2 + 8)) { t.n = utf8_from_euckr(s, n, t.p, t.cap); text_clean(t.p, t.n, out); }
    else out->bad = 1;
    buf_free(&t);
}

/* A header value with =?charset?B?...?= words */
static void head_decode(const char* s, int n, BUF* out)
{
    BUF raw = {0, 0, 0, 0};                             /* words of one character set in a row: a letter may be cut between them */
    char set[40] = "";
    int i = 0, gap = -1;
    while (i <= n)
    {
        int q1 = 0, q2 = 0, end = 0;
        if (i + 6 < n && s[i] == '=' && s[i + 1] == '?')
        {
            for (q1 = i + 2; q1 < n && s[q1] != '?' && s[q1] > ' '; ++q1) ;
            if (q1 + 2 < n && s[q1] == '?' && s[q1 + 2] == '?')
            {
                for (q2 = q1 + 3; q2 + 1 < n && !(s[q2] == '?' && s[q2 + 1] == '='); ++q2) ;
                if (q2 + 1 < n) end = q2 + 2;
            }
        }
        if (end)
        {
            char cs[40];
            int k = 0;
            for (int j = i + 2; j < q1 && s[j] != '*' && k < 39; ++j) cs[k++] = s[j];
            cs[k] = 0;
            if (raw.n && !same(cs, set)) { text_decode(set, raw.p, raw.n, out); raw.n = 0; }
            str_copy(set, cs, sizeof(set));
            if (low(s[q1 + 1]) == 'b') b64_decode(s + q1 + 3, q2 - q1 - 3, &raw);
            else qp_decode(s + q1 + 3, q2 - q1 - 3, 1, &raw);
            i = gap = end;
            continue;
        }
        if (gap >= 0 && i < n && (s[i] == ' ' || s[i] == '\t')) { ++i; continue; }      /* perhaps only space between two words */
        if (raw.n) { text_decode(set, raw.p, raw.n, out); raw.n = 0; }
        if (gap >= 0 && i > gap && i < n) buf_ch(out, ' ');
        gap = -1;
        if (i >= n) break;
        int from = i++;
        while (i < n && !(s[i] == '=' && i + 1 < n && s[i + 1] == '?')) ++i;
        text_decode("", s + from, i - from, out);
    }
    buf_free(&raw);
    if (out->bad || !out->p) return;
    for (int k = 0; k < out->n; ++k) if (out->p[k] == '\n') out->p[k] = ' ';
}

/* The value of a header, lines joined, still encoded. 0 when it is not there. */
static int head_raw(const char* h, int n, const char* name, char* out, int cap)
{
    int len = (int)strlen(name);
    out[0] = 0;
    for (int i = 0; i < n; )
    {
        int hit = i + len < n && same_n(h + i, name, len) && h[i + len] == ':', k = 0;
        int j = hit ? i + len + 1 : i;
        while (j < n)
        {
            while (hit && j < n && (h[j] == ' ' || h[j] == '\t')) ++j;
            if (hit && k && k < cap - 1) out[k++] = ' ';
            for (; j < n && h[j] != '\n'; ++j) if (hit && h[j] != '\r' && h[j] && k < cap - 1) out[k++] = h[j];
            ++j;
            if (j >= n || (h[j] != ' ' && h[j] != '\t')) break;
        }
        if (hit) { while (k && out[k - 1] == ' ') --k; out[k] = 0; return 1; }
        i = j;
    }
    return 0;
}

static void head_text(const char* h, int n, const char* name, char* out, int cap)
{
    BUF b = {0, 0, 0, 0};
    char* raw = (char*)malloc(8192);
    out[0] = 0;
    if (raw && head_raw(h, n, name, raw, 8192)) head_decode(raw, (int)strlen(raw), &b);
    if (b.p)
    {
        int k = b.n < cap ? b.n : cap - 1;
        while (k < b.n && k && ((BYTE)b.p[k] & 0xC0) == 0x80) --k;
        memcpy(out, b.p, (QWORD)k); out[k] = 0;
    }
    if (raw) free(raw);
    buf_free(&b);
}

/* name="value" behind the first ; of a header, with the forms name*= and name*0= (RFC 2231). UTF-8 in out. */
static int head_param(const char* v, const char* name, char* out, int cap)
{
    BUF raw = {0, 0, 0, 0}, text = {0, 0, 0, 0};
    char set[40] = "";
    int len = (int)strlen(name), found = 0, ext = 0;
    out[0] = 0;
    while (*v && *v != ';') ++v;
    while (*v == ';')
    {
        const char *key, *val;
        int klen, vlen = 0;
        BUF one = {0, 0, 0, 0};
        ++v;
        while (*v == ' ' || *v == '\t') ++v;
        key = v;
        while (*v && *v != '=' && *v != ';') ++v;
        klen = (int)(v - key);
        while (klen && key[klen - 1] == ' ') --klen;
        if (*v != '=') continue;
        ++v;
        while (*v == ' ' || *v == '\t') ++v;
        if (*v == '"')
        {
            for (++v; *v && *v != '"'; ++v) { if (*v == '\\' && v[1]) ++v; buf_ch(&one, *v); }
            while (*v && *v != ';') ++v;
        }
        else
        {
            for (val = v; *v && *v != ';'; ++v) ;
            vlen = (int)(v - val);
            while (vlen && val[vlen - 1] == ' ') --vlen;
            buf_add(&one, val, vlen);
        }
        if (klen >= len && same_n(key, name, len) && (klen == len || key[len] == '*'))
        {
            int pct = klen > len && key[klen - 1] == '*';
            const char* p = one.p ? one.p : "";
            if (klen > len) { if (!ext) raw.n = 0; ext = 1; }       /* the new form counts, not the old one beside it */
            if (klen > len || !ext)
            {
                if (pct && !found)
                {
                    const char* a = p;
                    while (*a && *a != '\'') ++a;
                    if (*a)
                    {
                        int k = (int)(a - p);
                        const char* b = a + 1;
                        while (*b && *b != '\'') ++b;
                        if (*b) { if (k > 39) k = 39; memcpy(set, p, (QWORD)k); set[k] = 0; p = b + 1; }
                    }
                }
                for (; *p; ++p)
                {
                    if (pct && *p == '%' && hex_value(p[1]) >= 0 && hex_value(p[2]) >= 0) { buf_ch(&raw, (char)(hex_value(p[1]) << 4 | hex_value(p[2]))); p += 2; }
                    else buf_ch(&raw, *p);
                }
                found = 1;
            }
        }
        buf_free(&one);
    }
    if (found && raw.n) { if (ext) text_decode(set, raw.p, raw.n, &text); else head_decode(raw.p, raw.n, &text); }
    if (text.p)
    {
        int k = text.n < cap ? text.n : cap - 1;
        while (k < text.n && k && ((BYTE)text.p[k] & 0xC0) == 0x80) --k;
        memcpy(out, text.p, (QWORD)k); out[k] = 0;
    }
    buf_free(&raw); buf_free(&text);
    return found;
}

/* ------------------------------------------------------------ HTML as text */
#define LINK_MAX 100
typedef struct { BUF* out; int space, lines, any; } HTML_OUT;    /* what is to come before the next letter */

static void html_flush(HTML_OUT* h)
{
    if (h->any) { for (int i = 0; i < h->lines && i < 2; ++i) buf_ch(h->out, '\n'); if (!h->lines && h->space) buf_ch(h->out, ' '); }
    h->space = h->lines = 0; h->any = 1;
}

static int tag_is(const char* s, int n, const char* name)
{
    int k = (int)strlen(name);
    return n >= k && same_n(s, name, k) && (n == k || s[k] == ' ' || s[k] == '/' || s[k] == '\n' || s[k] == '\r' || s[k] == '\t');
}

static int entity(const char* s, int n, DWORD* c)      /* behind the &. Bytes used, 0 when it is none. */
{
    static const struct { const char* name; DWORD c; } t[] = {
        {"amp;", '&'}, {"lt;", '<'}, {"gt;", '>'}, {"quot;", '"'}, {"apos;", '\''}, {"nbsp;", ' '}, {"copy;", 0xA9}, {"reg;", 0xAE}, {"middot;", 0xB7},
        {"bull;", 0x2022}, {"hellip;", 0x2026}, {"ndash;", 0x2013}, {"mdash;", 0x2014}, {"lsquo;", 0x2018}, {"rsquo;", 0x2019}, {"ldquo;", 0x201C},
        {"rdquo;", 0x201D}, {"zwnj;", 0}, {"zwj;", 0}, {"shy;", 0}, {"laquo;", 0xAB}, {"raquo;", 0xBB}, {"times;", 0xD7}, {"rarr;", 0x2192}};
    if (n > 1 && s[0] == '#')
    {
        int hex = low(s[1]) == 'x', i = 1 + hex, d, first = i;
        DWORD v = 0;
        for (; i < n && i < first + 8 && (d = hex_value((BYTE)s[i])) >= 0 && (hex || d < 10); ++i) v = v * (hex ? 16 : 10) + (DWORD)d;
        if (i == first) return 0;
        *c = v == 0xA0 ? ' ' : v < 0x110000 ? v : '?';
        return i < n && s[i] == ';' ? i + 1 : i;
    }
    for (int i = 0; i < (int)(sizeof(t) / sizeof(t[0])); ++i)
    {
        int k = (int)strlen(t[i].name);
        if (k <= n && !memcmp(s, t[i].name, (QWORD)k)) { *c = t[i].c; return k; }
    }
    return 0;
}

/* Clean UTF-8 HTML. Links get a number, and their addresses follow below: the reader sees where a link really goes. */
static void html_text(const char* s, int n, BUF* out)
{
    static const char* const block[] = {"p", "div", "tr", "table", "h1", "h2", "h3", "h4", "ul", "ol", "li", "blockquote", "hr", "center", "section", "article", "pre"};
    HTML_OUT h = {out, 0, 0, 0};
    BUF links = {0, 0, 0, 0};
    int count = 0;
    for (int i = 0; i < n; )
    {
        char c = s[i];
        if (c == '<')
        {
            if (i + 3 < n && !memcmp(s + i, "<!--", 4)) { i += 4; while (i < n && !(s[i] == '-' && i + 2 < n && s[i + 1] == '-' && s[i + 2] == '>')) ++i; i += 3; continue; }
            int close = i + 1 < n && s[i + 1] == '/', a = i + 1 + close, e = a;
            char quote = 0;
            if (a >= n || !((low(s[a]) >= 'a' && low(s[a]) <= 'z') || s[a] == '!' || s[a] == '?')) { html_flush(&h); buf_ch(out, c); ++i; continue; }
            for (; e < n && (quote || s[e] != '>'); ++e)
                if (quote) { if (s[e] == quote) quote = 0; } else if ((s[e] == '"' || s[e] == '\'') && s[e - 1] == '=') quote = s[e];
            const char* t = s + a;
            int tn = e - a;
            i = e + 1;
            static const char* const skip[] = {"style", "script", "title", "head"};
            for (int k = 0; !close && k < 3; ++k) if (tag_is(t, tn, skip[k]))
            {
                int l = (int)strlen(skip[k]);
                while (i < n && !(s[i] == '<' && i + 1 + l < n && s[i + 1] == '/' && same_n(s + i + 2, skip[k], l))) ++i;
                while (i < n && s[i] != '>') ++i;
                ++i;
                break;
            }
            if (tag_is(t, tn, "br")) { if (h.any) { ++h.lines; html_flush(&h); h.any = 1; } }
            else if (tag_is(t, tn, "td") || tag_is(t, tn, "th")) h.space = 1;
            else if (!close && tag_is(t, tn, "a") && count < LINK_MAX)
            {
                for (int k = 1; k + 6 < tn; ++k) if ((t[k - 1] == ' ' || t[k - 1] == '\n') && same_n(t + k, "href=", 5))
                {
                    char q = t[k + 5] == '"' || t[k + 5] == '\'' ? t[k + 5] : ' ';
                    int f = k + 5 + (q != ' '), g = f;
                    while (g < tn && t[g] != q) ++g;
                    if (g - f > 8 && g - f < 2000 && (same_n(t + f, "http://", 7) || same_n(t + f, "https://", 8)))
                    {
                        char no[24];
                        snprintf(no, sizeof(no), "[%d]", ++count);
                        html_flush(&h); buf_str(out, no);
                        buf_str(&links, no); buf_ch(&links, ' ');
                        for (int m = f; m < g; ++m)
                        {
                            DWORD u; int used = t[m] == '&' ? entity(t + m + 1, g - m - 1, &u) : 0;
                            if (used && u > 32 && u < 127) { buf_ch(&links, (char)u); m += used; }
                            else if (t[m] > 32) buf_ch(&links, t[m]);
                        }
                        buf_ch(&links, '\n');
                    }
                    break;
                }
            }
            for (int k = 0; k < (int)(sizeof(block) / sizeof(block[0])); ++k) if (tag_is(t, tn, block[k]))
            {
                int want = block[k][0] == 'p' || block[k][0] == 'h' ? 2 : 1;
                if (h.lines < want) h.lines = want;
                if (!close && !memcmp(block[k], "li", 2)) { html_flush(&h); buf_str(out, "- "); }
                break;
            }
            continue;
        }
        if (c == ' ' || c == '\n') { h.space = 1; ++i; continue; }
        if (c == '&')
        {
            DWORD u = 0;
            int used = entity(s + i + 1, n - i - 1, &u);
            if (used)
            {
                i += used + 1;
                if (u == ' ' || u == '\n' || u == '\t') h.space = 1;
                else if (u >= 32 && u != 0x200B && u != 0x200C && u != 0xFEFF && u != 0x34F && u != 0xAD)
                {
                    char x[8]; int xn = utf8_put(x, u);
                    html_flush(&h); text_clean(x, xn, out);
                }
                continue;
            }
        }
        html_flush(&h);
        int k = i;
        while (i < n && s[i] != '<' && s[i] != '&' && s[i] != ' ' && s[i] != '\n') ++i;
        if (i == k) ++i;
        buf_add(out, s + k, i - k);
    }
    if (links.n) { buf_str(out, "\n\n----- 링크 주소 -----\n"); buf_add(out, links.p, links.n); }
    buf_free(&links);
}

/* -------------------------------------------------------------- MIME parts */
#define ATT_MAX 40
enum { ENC_NONE, ENC_B64, ENC_QP };
typedef struct { char name[200], type[80]; const char* data; int n, enc; } ATTACH;     /* data points into the message */
typedef struct { BUF text; ATTACH att[ATT_MAX]; int atts, more, html; } MAIL;

static int head_end(const char* s, int n)               /* where the body starts */
{
    if (n && s[0] == '\n') return 1;
    if (n > 1 && s[0] == '\r' && s[1] == '\n') return 2;
    for (int i = 0; i + 1 < n; ++i)
        if (s[i] == '\n') { if (s[i + 1] == '\n') return i + 2; if (i + 2 < n && s[i + 1] == '\r' && s[i + 2] == '\n') return i + 3; }
    return n;
}

static void part_decode(const char* s, int n, int enc, BUF* out)
{
    if (enc == ENC_B64) b64_decode(s, n, out); else if (enc == ENC_QP) qp_decode(s, n, 0, out); else buf_add(out, s, n);
}

static void safe_name(char* s)                          /* a file name that cannot leave the folder */
{
    for (char* p = s; *p; ++p) if ((BYTE)*p < 32 || *p == '/' || *p == '\\' || *p == ':' || *p == '*' || *p == '?' || *p == '"' || *p == '<' || *p == '>' || *p == '|') *p = '_';
    int k = 0;
    while (s[k] == '.' || s[k] == ' ') ++k;
    if (k) memmove(s, s + k, strlen(s + k) + 1);
}

/* Returns the number of texts found */
static int mime_walk(const char* s, int n, MAIL* m, int depth, int* budget)
{
    char raw[1200], type[80], enc[40], disp[1200], name[200], bound[160];
    int body = head_end(s, n), k = 0, e = ENC_NONE;
    if (depth > 10 || --*budget < 0) return 0;
    if (!head_raw(s, body, "Content-Type", raw, sizeof(raw))) str_copy(raw, "text/plain", sizeof(raw));
    while (raw[k] && raw[k] != ';' && raw[k] != ' ' && k < 79) { type[k] = low(raw[k]); ++k; }
    type[k] = 0;
    head_raw(s, body, "Content-Transfer-Encoding", enc, sizeof(enc));
    if (same_n(enc, "base64", 6)) e = ENC_B64; else if (same_n(enc, "quoted-printable", 16)) e = ENC_QP;
    head_raw(s, body, "Content-Disposition", disp, sizeof(disp));
    if (!head_param(disp, "filename", name, sizeof(name))) head_param(raw, "name", name, sizeof(name));
    if (same_n(type, "multipart/", 10) && head_param(raw, "boundary", bound, sizeof(bound)) && bound[0])
    {
        int bl = (int)strlen(bound), from = -1, i = body, alt = same(type, "multipart/alternative"), texts = 0;
        const char* pick = 0; int pickN = 0, rank = 0;
        while (i < n)
        {
            int le = i;
            while (le < n && s[le] != '\n') ++le;
            if (le - i >= bl + 2 && s[i] == '-' && s[i + 1] == '-' && !memcmp(s + i + 2, bound, (QWORD)bl))
            {
                int end = i;
                if (end > 0 && s[end - 1] == '\n') --end;
                if (end > 0 && s[end - 1] == '\r') --end;
                if (from >= 0 && end >= from)
                {
                    if (!alt) texts += mime_walk(s + from, end - from, m, depth + 1, budget);
                    else
                    {
                        /* plain text first; then parts that hold more (HTML with pictures); then HTML */
                        char t[80];
                        int he = head_end(s + from, end - from), r, blank = 1;
                        if (!head_raw(s + from, he, "Content-Type", t, sizeof(t))) str_copy(t, "text/plain", sizeof(t));
                        r = same_n(t, "text/plain", 10) ? 3 : same_n(t, "text/html", 9) ? 2 : same_n(t, "multipart/", 10) ? 2 : 1;
                        for (int q = from + he; q < end && blank; ++q) blank = (BYTE)s[q] <= 32;
                        if (blank) r = 1;
                        if (r > rank) { rank = r; pick = s + from; pickN = end - from; }
                    }
                }
                from = le + 1 < n ? le + 1 : n;
                if (le - i >= bl + 4 && s[i + 2 + bl] == '-' && s[i + 3 + bl] == '-') { from = -1; break; }
            }
            i = le + 1;
        }
        if (from >= 0 && from < n)                      /* no closing line: the message was cut */
        {
            if (!alt) texts += mime_walk(s + from, n - from, m, depth + 1, budget);
            else if (!pick) { pick = s + from; pickN = n - from; }
        }
        if (pick) texts += mime_walk(pick, pickN, m, depth + 1, budget);
        return texts;
    }
    int isText = same(type, "text/plain") || same(type, "text/html") || !type[0];
    if (isText && !same_n(disp, "attachment", 10) && !(name[0] && !same_n(disp, "inline", 6) && depth))
    {
        BUF d = {0, 0, 0, 0}, u = {0, 0, 0, 0};
        char set[60];
        if (!head_param(raw, "charset", set, sizeof(set))) set[0] = 0;
        part_decode(s + body, n - body, e, &d);
        if (d.p) text_decode(set, d.p, d.n, &u);
        if (m->text.n) buf_str(&m->text, "\n\n");
        if (u.p) { if (same(type, "text/html")) { html_text(u.p, u.n, &m->text); m->html = 1; } else buf_add(&m->text, u.p, u.n); }
        if (d.bad || u.bad) m->text.bad = 1;
        buf_free(&d); buf_free(&u);
        return 1;
    }
    if (m->atts >= ATT_MAX) { ++m->more; return 0; }
    ATTACH* a = &m->att[m->atts++];
    str_copy(a->type, type, sizeof(a->type));
    safe_name(name);
    if (name[0]) str_copy(a->name, name, sizeof(a->name));
    else snprintf(a->name, sizeof(a->name), "첨부%d%s", m->atts, same_n(type, "message/", 8) ? ".eml" : same(type, "image/png") ? ".png" : same(type, "image/jpeg") ? ".jpg" : same(type, "image/gif") ? ".gif" : isText ? ".txt" : ".bin");
    a->data = s + body; a->n = n - body; a->enc = e;
    return 0;
}

static void mail_free(MAIL* m) { buf_free(&m->text); m->atts = m->more = m->html = 0; }

static void mail_parse(const char* s, int n, MAIL* m)
{
    int budget = 500;
    m->text.n = 0; m->atts = m->more = m->html = 0;
    mime_walk(s, n, m, 0, &budget);
}

/* --------------------------------------------------------------- addresses */
#define ADDR_MAX 60
typedef struct { char name[80], addr[120]; } ADDR;

static int addr_ok(const char* a)
{
    int at = -1, n = (int)strlen(a), dot = 0;
    for (int i = 0; i < n; ++i)
    {
        char c = a[i];
        if (c <= ' ' || c > 126 || c == '<' || c == '>' || c == '"' || c == '(' || c == ')' || c == ',' || c == ';' || c == ':' || c == '\\' || c == '[' || c == ']') return 0;
        if (c == '@') { if (at >= 0) return 0; at = i; }
        else if (c == '.' && at >= 0) { if (i == at + 1 || i == n - 1) return 0; dot = 1; }
    }
    return at > 0 && at < n - 1 && dot;
}

/* "name <a@b>, c@d". Number of addresses; -1 and *bad when one is wrong. */
static int addr_list(const char* s, ADDR* out, int max, char* bad, int cap)
{
    int count = 0;
    bad[0] = 0;
    while (*s)
    {
        char one[400];
        int k = 0, quote = 0, angle = 0;
        while (*s == ' ' || *s == ',' || *s == ';' || *s == '\t') ++s;
        for (; *s && (quote || angle || (*s != ',' && *s != ';')); ++s)
        {
            if (*s == '"') quote = !quote;
            else if (*s == '<' && !quote) angle = 1;
            else if (*s == '>') angle = 0;
            if (k < 399) one[k++] = *s;
        }
        while (k && one[k - 1] == ' ') --k;
        one[k] = 0;
        if (!k) continue;
        if (count >= max) { snprintf(bad, (QWORD)cap, "한 번에 %d명까지", max); return -1; }
        ADDR* a = &out[count];
        char* lt = 0;
        for (char* p = one; *p; ++p) if (*p == '<') lt = p;
        a->name[0] = 0;
        if (lt)
        {
            char* gt = lt + 1;
            while (*gt && *gt != '>') ++gt;
            *gt = 0; *lt = 0;
            str_copy(a->addr, lt + 1, sizeof(a->addr));
            char* p = one; int e = 0;
            while (*p == ' ' || *p == '"') ++p;
            for (; *p && e < 79; ++p) if (*p != '"' && *p != '\\') a->name[e++] = *p;
            while (e && a->name[e - 1] == ' ') --e;
            while (e && *p && ((BYTE)*p & 0xC0) == 0x80 && ((BYTE)a->name[e - 1] & 0x80)) { if ((BYTE)a->name[--e] >= 0xC0) break; }
            a->name[e] = 0;
        }
        else str_copy(a->addr, one, sizeof(a->addr));
        if (!addr_ok(a->addr)) { str_copy(bad, a->addr[0] ? a->addr : one, cap); return -1; }
        ++count;
    }
    return count;
}

/* ------------------------------------------------------------- new message */
typedef struct { char path[PATH_CAP]; char* data; int n; } OUTFILE;     /* data: loaded before the message is built */

static int is_ascii(const char* s) { for (; *s; ++s) if ((BYTE)*s < 32 || (BYTE)*s > 126) return 0; return 1; }

/* A header value; other letters as =?UTF-8?B?..?= words of at most 75 bytes, never cut inside a letter */
static void head_encode(const char* s, BUF* out)
{
    int n = (int)strlen(s);
    if (is_ascii(s) && n < 900) { buf_str(out, s); return; }
    for (int i = 0; i < n; )
    {
        int k = 0;
        while (i + k < n && k + fd_bytes(s + i + k) <= 42) k += fd_bytes(s + i + k);
        if (!k) break;
        if (i) buf_str(out, "\r\n ");
        buf_str(out, "=?UTF-8?B?");
        b64_encode(s + i, k, 0, out);
        buf_str(out, "?=");
        i += k;
    }
}

static void addr_encode(const char* head, const ADDR* a, int n, BUF* out)
{
    if (!n) return;
    buf_str(out, head);
    for (int i = 0; i < n; ++i)
    {
        if (i) buf_str(out, ",\r\n ");
        if (a[i].name[0])
        {
            if (is_ascii(a[i].name)) { buf_ch(out, '"'); buf_str(out, a[i].name); buf_ch(out, '"'); } else head_encode(a[i].name, out);
            buf_ch(out, ' ');
        }
        buf_ch(out, '<'); buf_str(out, a[i].addr); buf_ch(out, '>');
    }
    buf_str(out, "\r\n");
}

static const char* mime_type(const char* path)
{
    static const char* const t[][2] = {{".txt", "text/plain"}, {".pdf", "application/pdf"}, {".png", "image/png"}, {".jpg", "image/jpeg"}, {".jpeg", "image/jpeg"},
        {".gif", "image/gif"}, {".bmp", "image/bmp"}, {".zip", "application/zip"}, {".mp4", "video/mp4"},
        {".docx", "application/vnd.openxmlformats-officedocument.wordprocessingml.document"}, {".xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"}};
    for (int i = 0; i < (int)(sizeof(t) / sizeof(t[0])); ++i) if (ends_with(path, t[i][0])) return t[i][1];
    return "application/octet-stream";
}

typedef struct {
    ADDR from, to[ADDR_MAX], cc[ADDR_MAX], bcc[ADDR_MAX];
    int tos, ccs, bccs;
    char subject[FIELD_CAP], reply[400];                /* reply: Message-ID of the mail that is answered, or empty */
    const char* text; int textLen;                      /* UTF-8, lines end with \n */
    const OUTFILE* file; int files;
    SYSTEMTIME now; DWORD rnd[4];
} NEWMAIL;

static void part_text(const NEWMAIL* m, BUF* out)
{
    BUF t = {0, 0, 0, 0};
    for (int i = 0; i < m->textLen; ++i) { if (m->text[i] == '\n') buf_ch(&t, '\r'); buf_ch(&t, m->text[i]); }
    buf_str(out, "Content-Type: text/plain; charset=utf-8\r\nContent-Transfer-Encoding: base64\r\n\r\n");
    b64_encode(t.p ? t.p : "", t.n, 76, out);
    buf_str(out, "\r\n");
    if (t.bad) out->bad = 1;
    buf_free(&t);
}

/* The whole message. Hidden receivers (Bcc) are not in it. */
static void mail_build(const NEWMAIL* m, BUF* out)
{
    static const char day[] = "SunMonTueWedThuFriSat", mon[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char s[400], bound[60];
    const char* host = m->from.addr;
    while (*host && *host != '@') ++host;
    addr_encode("From: ", &m->from, 1, out);
    addr_encode("To: ", m->to, m->tos, out);
    addr_encode("Cc: ", m->cc, m->ccs, out);
    buf_str(out, "Subject: "); head_encode(m->subject, out);
    snprintf(s, sizeof(s), "\r\nDate: %.3s, %u %.3s %u %02u:%02u:%02u +0900\r\nMessage-ID: <%08x%08x%08x%s>\r\nMIME-Version: 1.0\r\n", day + m->now.dayOfWeek % 7 * 3, m->now.day,
             mon + (m->now.month + 11) % 12 * 3, m->now.year, m->now.hour, m->now.minute, m->now.second, m->rnd[0], m->rnd[1], m->rnd[2], *host ? host : "@localhost");
    buf_str(out, s);
    if (m->reply[0]) { buf_str(out, "In-Reply-To: "); buf_str(out, m->reply); buf_str(out, "\r\nReferences: "); buf_str(out, m->reply); buf_str(out, "\r\n"); }
    if (!m->files) { part_text(m, out); return; }
    snprintf(bound, sizeof(bound), "=_jg_%08x%08x", m->rnd[1], m->rnd[3]);
    snprintf(s, sizeof(s), "Content-Type: multipart/mixed; boundary=\"%s\"\r\n\r\n--%s\r\n", bound, bound);
    buf_str(out, s);
    part_text(m, out);
    for (int i = 0; i < m->files; ++i)
    {
        const char* name = base_name(m->file[i].path);
        snprintf(s, sizeof(s), "--%s\r\nContent-Type: %s", bound, mime_type(name));
        buf_str(out, s);
        buf_str(out, "\r\nContent-Transfer-Encoding: base64\r\nContent-Disposition: attachment;\r\n filename");
        if (is_ascii(name)) { buf_str(out, "=\""); buf_str(out, name); buf_ch(out, '"'); }
        else
        {
            buf_str(out, "*=UTF-8''");
            for (const char* p = name; *p; ++p)
            {
                char c = low(*p);
                if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_') buf_ch(out, *p);
                else { snprintf(s, sizeof(s), "%%%02X", (BYTE)*p); buf_str(out, s); }
            }
        }
        buf_str(out, "\r\n\r\n");
        b64_encode(m->file[i].data, m->file[i].n, 76, out);
        buf_str(out, "\r\n");
    }
    snprintf(s, sizeof(s), "--%s--\r\n", bound);
    buf_str(out, s);
}
#endif
