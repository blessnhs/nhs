/*
 * web_auth.c - Cookie Jar + Netscape cookies.txt + SHA-1 SAPISIDHASH
 *              + Google OAuth 2.0 Device Flow + Persistent Session Engine
 */

#include "web_auth.h"

#include <stddef.h>
#include <stdint.h>

#ifdef WA_NATIVE_TEST
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#else
#define WA_DLLIMP __declspec(dllimport)
WA_DLLIMP void*  calloc(size_t n, size_t sz);
WA_DLLIMP void   free(void* p);
WA_DLLIMP void*  memcpy(void* d, const void* s, size_t n);
WA_DLLIMP void*  memset(void* d, int c, size_t n);
WA_DLLIMP size_t strlen(const char* s);
WA_DLLIMP int    strcmp(const char* a, const char* b);
WA_DLLIMP int    strncmp(const char* a, const char* b, size_t n);
WA_DLLIMP char*  strchr(const char* s, int c);
WA_DLLIMP char*  strstr(const char* h, const char* n);
WA_DLLIMP int    atoi(const char* s);
WA_DLLIMP int    snprintf(char* buf, size_t cap, const char* fmt, ...);
#endif

static char wa_low(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static void wa_scopy(char* dst, const char* src, int cap)
{
    if (!dst || cap <= 0) return;
    if (!src) { dst[0] = '\0'; return; }
    int i = 0;
    while (i < cap - 1 && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static void wa_scopy_low(char* dst, const char* src, int cap)
{
    if (!dst || cap <= 0) return;
    if (!src) { dst[0] = '\0'; return; }
    int i = 0;
    while (i < cap - 1 && src[i]) { dst[i] = wa_low(src[i]); i++; }
    dst[i] = '\0';
}

static int wa_istarts(const char* s, const char* pfx)
{
    if (!s || !pfx) return 0;
    while (*pfx)
    {
        if (wa_low(*s) != wa_low(*pfx)) return 0;
        s++; pfx++;
    }
    return 1;
}

static uint64_t wa_atou64(const char* s)
{
    if (!s) return 0;
    while (*s == ' ' || *s == '\t') s++;
    uint64_t v = 0;
    while (*s >= '0' && *s <= '9')
    {
        v = v * 10ULL + (uint64_t)(*s - '0');
        s++;
    }
    return v;
}

/* Howard Hinnant's branchless days_from_civil -> exact Unix epoch seconds */
uint64_t wa_civil_to_unix(int y, int m, int d, int hh, int mm, int ss)
{
    if (y < 1970) return 1765900000ULL; /* safe fallback if RTC unset */
    y -= (m <= 2);
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153U * (unsigned)(m + (m > 2 ? -3 : 9)) + 2U) / 5U + (unsigned)d - 1U;
    unsigned doe = yoe * 365U + yoe / 4U - yoe / 100U + doy;
    int64_t days = (int64_t)era * 146097LL + (int64_t)doe - 719468LL;
    if (days < 0) return 0;
    return (uint64_t)days * 86400ULL + (uint64_t)hh * 3600ULL + (uint64_t)mm * 60ULL + (uint64_t)ss;
}

/* ============================================================================
 * Compact RFC 3174 SHA-1 (used for YouTube SAPISIDHASH authentication header)
 * ============================================================================ */
static uint32_t sha1_rol(uint32_t v, int bits) { return (v << bits) | (v >> (32 - bits)); }

static void sha1_block(uint32_t h[5], const unsigned char blk[64])
{
    uint32_t w[80];
    for (int i = 0; i < 16; i++)
    {
        w[i] = ((uint32_t)blk[i * 4] << 24) | ((uint32_t)blk[i * 4 + 1] << 16) |
               ((uint32_t)blk[i * 4 + 2] << 8) | (uint32_t)blk[i * 4 + 3];
    }
    for (int i = 16; i < 80; i++)
        w[i] = sha1_rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++)
    {
        uint32_t f, k;
        if (i < 20)      { f = (b & c) | ((~b) & d);           k = 0x5A827999U; }
        else if (i < 40) { f = b ^ c ^ d;                      k = 0x6ED9EBA1U; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d);    k = 0x8F1BBCDCU; }
        else             { f = b ^ c ^ d;                      k = 0xCA62C1D6U; }
        uint32_t tmp = sha1_rol(a, 5) + f + e + k + w[i];
        e = d; d = c; c = sha1_rol(b, 30); b = a; a = tmp;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}

void wa_sha1_hex(const unsigned char* data, unsigned int len, char outHex[41])
{
    uint32_t h[5] = { 0x67452301U, 0xEFCDAB89U, 0x98BADCFEU, 0x10325476U, 0xC3D2E1F0U };
    unsigned int pos = 0;
    while (pos + 64U <= len)
    {
        sha1_block(h, data + pos);
        pos += 64U;
    }
    unsigned char tail[128];
    memset(tail, 0, sizeof(tail));
    unsigned int rem = len - pos;
    if (rem > 0) memcpy(tail, data + pos, rem);
    tail[rem] = 0x80;
    unsigned int padLen = (rem < 56U) ? 64U : 128U;
    uint64_t bitLen = (uint64_t)len * 8ULL;
    for (int i = 0; i < 8; i++)
        tail[padLen - 1U - (unsigned int)i] = (unsigned char)((bitLen >> (i * 8)) & 0xFFU);
    sha1_block(h, tail);
    if (padLen == 128U) sha1_block(h, tail + 64);

    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < 5; i++)
    {
        for (int j = 0; j < 8; j++)
            outHex[i * 8 + j] = hx[(h[i] >> ((7 - j) * 4)) & 0xFU];
    }
    outHex[40] = '\0';
}

/* ============================================================================
 * Lifecycle
 * ============================================================================ */
WEB_AUTH* wa_create(void)
{
    WEB_AUTH* wa = (WEB_AUTH*)calloc(1, sizeof(WEB_AUTH));
    if (!wa) return NULL;
    wa->pollIntervalSec = 5;
    wa_scopy(wa->storageDir, "C:", sizeof(wa->storageDir));
    return wa;
}

void wa_destroy(WEB_AUTH* wa)
{
    if (wa) free(wa);
}

/* ============================================================================
 * Domain & Path Matching + Cookie Jar Operations
 * ============================================================================ */
static int domain_matches(const char* host, const char* cdom, int hostOnly)
{
    if (!host || !cdom || !cdom[0]) return 0;
    char h[WA_MAX_DOMAIN], d[WA_MAX_DOMAIN];
    wa_scopy_low(h, host, sizeof(h));
    const char* dp = cdom;
    while (*dp == '.') dp++;
    wa_scopy_low(d, dp, sizeof(d));
    if (strcmp(h, d) == 0) return 1;
    if (hostOnly) return 0;
    size_t hl = strlen(h), dl = strlen(d);
    if (hl > dl && h[hl - dl - 1] == '.' && strcmp(h + (hl - dl), d) == 0) return 1;
    return 0;
}

static int path_matches(const char* reqPath, const char* cpath)
{
    if (!cpath || !cpath[0] || (cpath[0] == '/' && cpath[1] == '\0')) return 1;
    if (!reqPath || !reqPath[0]) return 0;
    size_t cl = strlen(cpath);
    if (strncmp(reqPath, cpath, cl) != 0) return 0;
    if (reqPath[cl] == '\0' || reqPath[cl] == '/' || reqPath[cl] == '?' || cpath[cl - 1] == '/')
        return 1;
    return 0;
}

static int wa_upsert_cookie(WEB_AUTH* wa, const char* domain, const char* path,
                            const char* name, const char* value,
                            uint64_t expires, int secure, int hostOnly, int deleteIt, int httpOnly, int sameSite)
{
    if (!wa || !domain || !domain[0] || !name || !name[0]) return 0;
    char normDom[WA_MAX_DOMAIN];
    wa_scopy_low(normDom, domain, sizeof(normDom));
    const char* normPath = (path && path[0]) ? path : "/";

    int freeSlot = -1, oldest = 0;
    for (int i = 0; i < WA_MAX_COOKIES; i++)
    {
        if (!wa->cookies[i].used)
        {
            if (freeSlot < 0) freeSlot = i;
            continue;
        }
        if (wa->cookies[i].stamp < wa->cookies[oldest].stamp) oldest = i;
        if (strcmp(wa->cookies[i].domain, normDom) == 0 &&
            strcmp(wa->cookies[i].path, normPath) == 0 &&
            strcmp(wa->cookies[i].name, name) == 0)
        {
            if (deleteIt)
            {
                wa->cookies[i].used = 0; wa->dirty = 1;
                if (wa->cookieCount > 0) wa->cookieCount--;
                return 1;
            }
            if (strcmp(wa->cookies[i].value, value) != 0) wa->dirty = 1;
            wa_scopy(wa->cookies[i].value, value, WA_MAX_VALUE);
            wa->cookies[i].expires  = expires;
            wa->cookies[i].httpOnly = (uint8_t)(httpOnly ? 1 : 0);
            wa->cookies[i].sameSite = (uint8_t)sameSite;
            wa->cookies[i].stamp    = ++wa->stamp;
            wa->cookies[i].secure   = (uint8_t)(secure ? 1 : 0);
            wa->cookies[i].hostOnly = (uint8_t)(hostOnly ? 1 : 0);
            return 1;
        }
    }
    if (deleteIt) return 0;
    wa->dirty = 1;
    if (freeSlot < 0) freeSlot = oldest;
    else wa->cookieCount++;

    WA_COOKIE* c = &wa->cookies[freeSlot];
    memset(c, 0, sizeof(*c));
    wa_scopy(c->domain, normDom, WA_MAX_DOMAIN);
    wa_scopy(c->path, normPath, WA_MAX_PATH);
    wa_scopy(c->name, name, WA_MAX_NAME);
    wa_scopy(c->value, value, WA_MAX_VALUE);
    c->expires  = expires;
    c->secure   = (uint8_t)(secure ? 1 : 0);
    c->hostOnly = (uint8_t)(hostOnly ? 1 : 0);
    c->httpOnly = (uint8_t)(httpOnly ? 1 : 0);
    c->sameSite = (uint8_t)sameSite;
    c->stamp    = ++wa->stamp;
    c->used     = 1;
    return 1;
}

uint64_t wa_parse_date(const char* s, int len)
{
    static const char mon[] = "janfebmaraprmayjunjulaugsepoctnovdec";
    int day = 0, m = 0, y = -1, h = -1, mi = 0, sec = 0, i = 0;
    while (i < len)
    {
        if (s[i] >= '0' && s[i] <= '9')
        {
            int v = 0, n = 0;
            while (i < len && s[i] >= '0' && s[i] <= '9' && n < 5) { v = v * 10 + (s[i] - '0'); i++; n++; }
            if (i < len && s[i] == ':' && h < 0)
            {
                h = v; i++;
                while (i < len && s[i] >= '0' && s[i] <= '9' && mi < 100) mi = mi * 10 + (s[i++] - '0');
                if (i < len && s[i] == ':') { i++; while (i < len && s[i] >= '0' && s[i] <= '9' && sec < 100) sec = sec * 10 + (s[i++] - '0'); }
            }
            else if (!day && n <= 2) day = v;
            else if (y < 0) y = n <= 2 ? (v < 70 ? 2000 + v : 1900 + v) : v;
        }
        else if (!m && i + 3 <= len && ((s[i] | 32) >= 'a' && (s[i] | 32) <= 'z'))
        {
            int n = 0; char w[3];
            for (int k = 0; k < 3; k++) w[k] = wa_low(s[i + k]);
            for (int k = 0; k < 12; k++) if (w[0] == mon[k * 3] && w[1] == mon[k * 3 + 1] && w[2] == mon[k * 3 + 2]) m = k + 1;
            while (i < len && (s[i] | 32) >= 'a' && (s[i] | 32) <= 'z') { i++; n++; }
            (void)n;
        }
        else i++;
    }
    if (!day || day > 31 || !m || y < 1970 || y > 9999 || h > 23 || mi > 59 || sec > 60) return 0;
    uint64_t t = wa_civil_to_unix(y, m, day, h < 0 ? 0 : h, mi, sec);
    return t ? t : 1;
}

/* a.shop.co.kr and b.shop.co.kr belong together, x.co.kr and y.co.kr do not */
static const char* site_of(const char* h)
{
    static const char second[] = " co or go ac ne re pe com net org gov edu ";
    const char *p[3] = { h, h, h }; int n = 0;
    for (const char* q = h; *q; q++) if (*q == '.') { p[0] = p[1]; p[1] = p[2]; p[2] = q + 1; n++; }
    if (n < 2 || (h[strlen(h) - 1] >= '0' && h[strlen(h) - 1] <= '9')) return h;        /* an address is its own site */
    int l2 = (int)(p[2] - p[1]) - 1;
    if (strlen(p[2]) == 2 && l2 <= 3)
        for (const char* q = second; *q; q++)
            if (*q == ' ' && strncmp(q + 1, p[1], (size_t)l2) == 0 && q[1 + l2] == ' ') return p[0];
    return p[1];
}

int wa_same_site(const char* a, const char* b)
{
    char x[256], y[256];
    wa_scopy_low(x, a, sizeof(x)); wa_scopy_low(y, b, sizeof(y));
    return strcmp(site_of(x), site_of(y)) == 0;
}

int wa_parse_set_cookie(WEB_AUTH* wa, const char* reqHost, const char* headerValue, uint64_t nowUnix)
{
    return wa_set_cookie(wa, reqHost, headerValue, nowUnix, 0, 0);
}

int wa_set_cookie(WEB_AUTH* wa, const char* reqHost, const char* headerValue, uint64_t nowUnix, uint64_t serverNow, int fromScript)
{
    if (!wa || !reqHost || !headerValue) return 0;
    const char* p = headerValue;
    while (*p == ' ' || *p == '\t') p++;

    /* Extract name=value before first ';' */
    const char* eq = strchr(p, '=');
    const char* semi = strchr(p, ';');
    if (!eq || (semi && eq > semi)) return 0;

    char name[WA_MAX_NAME], val[WA_MAX_VALUE];
    int nlen = (int)(eq - p);
    while (nlen > 0 && (p[nlen - 1] == ' ' || p[nlen - 1] == '\t')) nlen--;
    if (nlen <= 0) return 0;
    if (nlen >= WA_MAX_NAME) return 0;          /* half a cookie is worse than none */
    memcpy(name, p, (size_t)nlen); name[nlen] = '\0';

    const char* vs = eq + 1;
    const char* ve = semi ? semi : (p + strlen(p));
    while (ve > vs && (ve[-1] == ' ' || ve[-1] == '\t' || ve[-1] == '\r' || ve[-1] == '\n')) ve--;
    int vlen = (int)(ve - vs);
    if (vlen >= WA_MAX_VALUE) return 0;
    if (vlen > 0) memcpy(val, vs, (size_t)vlen);
    val[vlen] = '\0';

    char dom[WA_MAX_DOMAIN], path[WA_MAX_PATH];
    wa_scopy_low(dom, reqHost, sizeof(dom));
    wa_scopy(path, "/", sizeof(path));
    int secure = 0, hostOnly = 1, deleteIt = 0, httpOnly = 0, sameSite = 0, maxAge = 0;
    uint64_t expires = 0;

    while (semi && *semi)
    {
        const char* a = semi + 1;
        while (*a == ' ' || *a == '\t') a++;
        const char* next = strchr(a, ';');
        int alen = next ? (int)(next - a) : (int)strlen(a);
        while (alen > 0 && (a[alen - 1] == ' ' || a[alen - 1] == '\t' || a[alen - 1] == '\r' || a[alen - 1] == '\n'))
            alen--;

        if (alen > 7 && wa_istarts(a, "domain="))
        {
            const char* dv = a + 7; int dl = alen - 7;
            if (dl > 0 && *dv == '.') { dv++; dl--; }
            if (dl > 0 && dl < WA_MAX_DOMAIN - 1)
            {
                char cand[WA_MAX_DOMAIN];
                for (int i = 0; i < dl; i++) cand[i] = wa_low(dv[i]);
                cand[dl] = '\0';
                /* Security: only accept domain if reqHost matches it, and nothing like "com" or "co.kr" */
                if (domain_matches(reqHost, cand, 0) && strlen(cand) >= strlen(site_of(reqHost)))
                {
                    snprintf(dom, sizeof(dom), ".%s", cand);
                    hostOnly = 0;
                }
            }
        }
        else if (alen > 5 && wa_istarts(a, "path="))
        {
            const char* pv = a + 5; int pl = alen - 5;
            if (pl > 0 && pv[0] == '/')
            {
                if (pl >= WA_MAX_PATH) pl = WA_MAX_PATH - 1;
                memcpy(path, pv, (size_t)pl); path[pl] = '\0';
            }
        }
        else if (alen == 6 && wa_istarts(a, "secure"))
        {
            secure = 1;
        }
        else if (alen > 8 && wa_istarts(a, "max-age="))
        {
            int ma = atoi(a + 8);
            maxAge = 1; deleteIt = 0; expires = 0;
            if (ma <= 0) deleteIt = 1;
            else if (nowUnix > 0) expires = nowUnix + (uint64_t)ma;
        }
        else if (alen > 8 && wa_istarts(a, "expires=") && !maxAge)
        {
            /* The clock here may show local time: count from the time of the server */
            uint64_t e = wa_parse_date(a + 8, alen - 8), now = serverNow ? serverNow : nowUnix;
            if (e && now && e <= now) deleteIt = 1;
            else if (e && now) expires = nowUnix + (e - now);
            else if (e == 1 || (e && e < 1000000000ULL)) deleteIt = 1;
        }
        else if (alen == 8 && wa_istarts(a, "httponly")) httpOnly = 1;
        else if (alen > 9 && wa_istarts(a, "samesite="))
            sameSite = wa_istarts(a + 9, "none") ? 3 : wa_istarts(a + 9, "strict") ? 2 : 1;
        semi = next;
    }

    if (fromScript)
    {
        if (httpOnly) return 0;
        for (int i = 0; i < WA_MAX_COOKIES; i++)
            if (wa->cookies[i].used && wa->cookies[i].httpOnly && strcmp(wa->cookies[i].name, name) == 0 &&
                strcmp(wa->cookies[i].domain, dom) == 0 && strcmp(wa->cookies[i].path, path) == 0) return 0;
    }
    int ok = wa_upsert_cookie(wa, dom, path, name, val, expires, secure, hostOnly, deleteIt, httpOnly, sameSite);
    wa_refresh_cookie_login_state(wa);
    return ok;
}

int wa_script_cookies(const WEB_AUTH* wa, const char* host, const char* path,
                      int isHttps, uint64_t nowUnix, char* outBuf, int cap)
{
    int o = 0;
    if (!wa || !host || !outBuf || cap < 1) return 0;
    outBuf[0] = '\0';
    for (int i = 0; i < WA_MAX_COOKIES; i++)
    {
        const WA_COOKIE* c = &wa->cookies[i];
        if (!c->used || c->httpOnly || (c->secure && !isHttps) || (c->expires > 0 && nowUnix > 0 && c->expires < nowUnix)) continue;
        if (!domain_matches(host, c->domain, c->hostOnly) || !path_matches(path, c->path)) continue;
        if (o + (int)strlen(c->name) + (int)strlen(c->value) + 4 >= cap) continue;
        o += snprintf(outBuf + o, (size_t)(cap - o), "%s%s=%s", o ? "; " : "", c->name, c->value);
    }
    return o;
}

int wa_build_cookie_header(const WEB_AUTH* wa, const char* host, const char* path,
                           int isHttps, uint64_t nowUnix, char* outBuf, int cap)
{
    return wa_build_cookie_site(wa, host, path, isHttps, nowUnix, 0, outBuf, cap);
}

int wa_build_cookie_site(const WEB_AUTH* wa, const char* host, const char* path,
                         int isHttps, uint64_t nowUnix, int site, char* outBuf, int cap)
{
    if (!wa || !host || !outBuf || cap < 16) return 0;
    outBuf[0] = '\0';
    int o = 0, added = 0;

    for (int i = 0; i < WA_MAX_COOKIES; i++)
    {
        const WA_COOKIE* c = &wa->cookies[i];
        if (!c->used) continue;
        if (c->secure && !isHttps) continue;
        if (site == 2 ? c->sameSite != 3 : site == 1 && c->sameSite == 2) continue;
        if (c->expires > 0 && nowUnix > 0 && c->expires < nowUnix) continue;
        if (!domain_matches(host, c->domain, c->hostOnly)) continue;
        if (!path_matches(path, c->path)) continue;

        int need = (int)strlen(c->name) + (int)strlen(c->value) + (added ? 3 : 10);
        if (o + need + 4 >= cap) continue;
        if (!added) o += snprintf(outBuf + o, (size_t)(cap - o), "Cookie: %s=%s", c->name, c->value);
        else        o += snprintf(outBuf + o, (size_t)(cap - o), "; %s=%s", c->name, c->value);
        added++;
    }
    if (added > 0 && o + 2 < cap)
    {
        outBuf[o++] = '\r'; outBuf[o++] = '\n'; outBuf[o] = '\0';
    }
    return o;
}

int wa_import_cookies_txt(WEB_AUTH* wa, const char* data, unsigned int len)
{
    if (!wa || !data || len == 0) return 0;
    int imported = 0;
    unsigned int pos = 0;
    while (pos < len)
    {
        unsigned int le = pos;
        while (le < len && data[le] != '\n' && data[le] != '\r') le++;
        unsigned int lsz = le - pos;

        if (lsz > 8)
        {
            const char* line = data + pos;
            /* Handle #HttpOnly_.domain.com prefix used by Chrome/Firefox cookies.txt exporters */
            int httpOnly = 0;
            if (lsz > 10 && wa_istarts(line, "#HttpOnly_"))
            {
                httpOnly = 1;
                line += 10;
                lsz -= 10;
            }
            if (lsz > 5 && line[0] != '#')
            {
                /* 7 tab-separated fields: domain \t includeSub \t path \t secure \t expires \t name \t value */
                const char* f[7]; int fl[7]; int nf = 0;
                const char* cur = line;
                const char* end = line + lsz;
                while (nf < 7 && cur <= end)
                {
                    f[nf] = cur;
                    if (nf == 6) { fl[nf] = (int)(end - cur); nf++; break; }
                    const char* tb = cur;
                    while (tb < end && *tb != '\t') tb++;
                    fl[nf] = (int)(tb - cur);
                    nf++;
                    if (tb >= end) break;
                    cur = tb + 1;
                }
                if (nf == 7 && fl[0] > 0 && fl[5] > 0)
                {
                    char dom[WA_MAX_DOMAIN], path[WA_MAX_PATH], name[WA_MAX_NAME], val[WA_MAX_VALUE];
                    int dl = fl[0] < WA_MAX_DOMAIN - 1 ? fl[0] : WA_MAX_DOMAIN - 1;
                    int pl = fl[2] < WA_MAX_PATH - 1   ? fl[2] : WA_MAX_PATH - 1;
                    int nl = fl[5] < WA_MAX_NAME - 1   ? fl[5] : WA_MAX_NAME - 1;
                    int vl = fl[6] < WA_MAX_VALUE - 1  ? fl[6] : WA_MAX_VALUE - 1;
                    memcpy(dom, f[0], (size_t)dl); dom[dl] = '\0';
                    memcpy(path, f[2], (size_t)pl); path[pl] = '\0';
                    memcpy(name, f[5], (size_t)nl); name[nl] = '\0';
                    memcpy(val, f[6], (size_t)vl); val[vl] = '\0';

                    int hostOnly = (fl[1] > 0 && (f[1][0] == 'F' || f[1][0] == 'f')) ? 1 : 0;
                    int secure   = (fl[3] > 0 && (f[3][0] == 'T' || f[3][0] == 't')) ? 1 : 0;
                    int site = fl[3] > 4 && f[3][4] >= '1' && f[3][4] <= '3' ? f[3][4] - '0' : 0;
                    char expStr[32]; int el = fl[4] < 31 ? fl[4] : 31;
                    memcpy(expStr, f[4], (size_t)el); expStr[el] = '\0';
                    uint64_t exp = wa_atou64(expStr);

                    if (wa_upsert_cookie(wa, dom, path[0] ? path : "/", name, val, exp, secure, hostOnly, 0, httpOnly, site))
                        imported++;
                }
                else if (nf < 7)
                {
                    /* Fallback: raw HTTP Cookie header line ("Cookie: SID=...; SAPISID=..." or "SID=...; ...") */
                    const char* p = line;
                    const char* e = line + lsz;
                    while (p < e && (*p == ' ' || *p == '\t')) p++;
                    if ((int)(e - p) > 7 && wa_istarts(p, "Cookie:"))
                    {
                        p += 7;
                        while (p < e && (*p == ' ' || *p == '\t')) p++;
                    }
                    while (p < e)
                    {
                        while (p < e && (*p == ' ' || *p == '\t' || *p == ';')) p++;
                        if (p >= e) break;
                        const char* segEnd = p;
                        while (segEnd < e && *segEnd != ';') segEnd++;
                        const char* eq = p;
                        while (eq < segEnd && *eq != '=') eq++;
                        if (eq > p && eq < segEnd)
                        {
                            const char* nEnd = eq;
                            while (nEnd > p && (nEnd[-1] == ' ' || nEnd[-1] == '\t')) nEnd--;
                            const char* vSt = eq + 1;
                            while (vSt < segEnd && (*vSt == ' ' || *vSt == '\t')) vSt++;
                            const char* vEnd = segEnd;
                            while (vEnd > vSt && (vEnd[-1] == ' ' || vEnd[-1] == '\t')) vEnd--;
                            int nl = (int)(nEnd - p);
                            int vl = (int)(vEnd - vSt);
                            if (nl > 0 && nl < WA_MAX_NAME && vl > 0 && vl < WA_MAX_VALUE)
                            {
                                char name[WA_MAX_NAME], val[WA_MAX_VALUE];
                                memcpy(name, p, (size_t)nl); name[nl] = '\0';
                                memcpy(val, vSt, (size_t)vl); val[vl] = '\0';
                                if (wa_upsert_cookie(wa, ".google.com", "/", name, val, 0, 1, 0, 0, 0, 0))
                                    imported++;
                                wa_upsert_cookie(wa, ".youtube.com", "/", name, val, 0, 1, 0, 0, 0, 0);
                            }
                        }
                        p = segEnd;
                    }
                }
            }
        }
        pos = le;
        while (pos < len && (data[pos] == '\r' || data[pos] == '\n')) pos++;
    }
    wa_refresh_cookie_login_state(wa);
    return imported;
}

const char* wa_find_cookie(const WEB_AUTH* wa, const char* host, const char* name)
{
    if (!wa || !host || !name) return NULL;
    for (int i = 0; i < WA_MAX_COOKIES; i++)
    {
        const WA_COOKIE* c = &wa->cookies[i];
        if (!c->used) continue;
        if (strcmp(c->name, name) == 0 && domain_matches(host, c->domain, c->hostOnly))
            return c->value;
    }
    return NULL;
}

void wa_refresh_cookie_login_state(WEB_AUTH* wa)
{
    if (!wa) return;
    int hasYt = (wa_find_cookie(wa, "www.youtube.com", "SAPISID") != NULL) ||
                (wa_find_cookie(wa, "www.youtube.com", "__Secure-3PAPISID") != NULL) ||
                (wa_find_cookie(wa, "www.youtube.com", "SID") != NULL);
    int hasG  = (wa_find_cookie(wa, "www.google.com", "SAPISID") != NULL) ||
                (wa_find_cookie(wa, "www.google.com", "__Secure-3PAPISID") != NULL) ||
                (wa_find_cookie(wa, "www.google.com", "SID") != NULL);
    wa->cookieSignedIn = (hasYt || hasG) ? 1 : 0;
}

int wa_has_google_session(const WEB_AUTH* wa)
{
    if (!wa) return 0;
    return (wa->oauthSignedIn || wa->cookieSignedIn) ? 1 : 0;
}

void wa_clear_cookies(WEB_AUTH* wa)
{
    if (!wa) return;
    memset(wa->cookies, 0, sizeof(wa->cookies));
    wa->cookieCount = 0;
    wa->dirty = 1;
    wa->cookieSignedIn = 0;
}

int wa_build_yt_sapisidhash(const WEB_AUTH* wa, uint64_t nowUnix, char* outBuf, int cap)
{
    if (!wa || !outBuf || cap < 128) return 0;
    outBuf[0] = '\0';
    const char* sapisid = wa_find_cookie(wa, "www.youtube.com", "SAPISID");
    if (!sapisid) sapisid = wa_find_cookie(wa, "www.youtube.com", "__Secure-3PAPISID");
    if (!sapisid) sapisid = wa_find_cookie(wa, "www.google.com", "SAPISID");
    if (!sapisid || !sapisid[0]) return 0;

    if (nowUnix < 1700000000ULL) nowUnix = 1765900000ULL;
    char input[700];
    int ilen = snprintf(input, sizeof(input), "%llu %s https://www.youtube.com",
                        (unsigned long long)nowUnix, sapisid);
    if (ilen <= 0 || ilen >= (int)sizeof(input)) return 0;

    char hex[41];
    wa_sha1_hex((const unsigned char*)input, (unsigned int)ilen, hex);
    return snprintf(outBuf, (size_t)cap,
        "Authorization: SAPISIDHASH %llu_%s\r\n"
        "Origin: https://www.youtube.com\r\n"
        "X-Origin: https://www.youtube.com\r\n",
        (unsigned long long)nowUnix, hex);
}

/* ============================================================================
 * OAuth Config & JSON Field Helpers
 * ============================================================================ */
int wa_parse_oauth_cfg(WEB_AUTH* wa, const char* text, unsigned int len)
{
    if (!wa || !text || len == 0) return 0;
    int got = 0;
    unsigned int pos = 0;
    while (pos < len)
    {
        unsigned int le = pos;
        while (le < len && text[le] != '\n' && text[le] != '\r') le++;
        unsigned int lsz = le - pos;
        const char* ln = text + pos;
        while (lsz > 0 && (*ln == ' ' || *ln == '\t')) { ln++; lsz--; }
        while (lsz > 0 && (ln[lsz - 1] == ' ' || ln[lsz - 1] == '\t')) lsz--;
        if (lsz > 4 && ln[0] != '#')
        {
            if (lsz > 10 && wa_istarts(ln, "client_id="))
            {
                unsigned int vl = lsz - 10;
                if (vl >= sizeof(wa->clientId)) vl = sizeof(wa->clientId) - 1;
                memcpy(wa->clientId, ln + 10, vl); wa->clientId[vl] = '\0';
                got++;
            }
            else if (lsz > 14 && wa_istarts(ln, "client_secret="))
            {
                unsigned int vl = lsz - 14;
                if (vl >= sizeof(wa->clientSecret)) vl = sizeof(wa->clientSecret) - 1;
                memcpy(wa->clientSecret, ln + 14, vl); wa->clientSecret[vl] = '\0';
                got++;
            }
        }
        pos = le;
        while (pos < len && (text[pos] == '\r' || text[pos] == '\n')) pos++;
    }
    return got;
}

int wa_json_extract_str(const char* json, const char* key, char* out, int cap)
{
    if (!json || !key || !out || cap <= 1) return 0;
    out[0] = '\0';
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = strstr(json, pat);
    if (!p) return 0;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return 0;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '"') return 0;
    p++;

    int o = 0;
    while (*p && *p != '"' && o < cap - 1)
    {
        if (*p == '\\' && p[1])
        {
            p++;
            if (*p == 'n') out[o++] = ' ';
            else if (*p == 't') out[o++] = ' ';
            else if (*p == 'u' && p[1] && p[2] && p[3] && p[4])
            {
                if (strncmp(p + 1, "0026", 4) == 0) out[o++] = '&';
                else if (strncmp(p + 1, "003d", 4) == 0 || strncmp(p + 1, "003D", 4) == 0) out[o++] = '=';
                else out[o++] = '?';
                p += 4;
            }
            else out[o++] = *p;
            p++;
        }
        else out[o++] = *p++;
    }
    out[o] = '\0';
    return (o > 0);
}

int wa_json_extract_int(const char* json, const char* key, int defVal)
{
    if (!json || !key) return defVal;
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = strstr(json, pat);
    if (!p) return defVal;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return defVal;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == '"') p++;
    if ((*p >= '0' && *p <= '9') || *p == '-') return atoi(p);
    return defVal;
}

void wa_sign_out(WEB_AUTH* wa)
{
    if (!wa) return;
    wa->devicePending = 0;
    wa->deviceCode[0] = wa->userCode[0] = wa->verifyUrl[0] = '\0';
    wa->oauthSignedIn = 0;
    wa->accessToken[0] = wa->refreshToken[0] = '\0';
    wa->tokenExpireUnix = 0;
    wa->userName[0] = wa->userEmail[0] = wa->channelTitle[0] = wa->channelSubs[0] = '\0';
    wa_clear_cookies(wa);
    wa_scopy(wa->lastMsg, "Signed out (OAuth tokens & cookies cleared)", sizeof(wa->lastMsg));
}

/* ============================================================================
 * Portable Session Serialization (saved as jgos_session.dat)
 * ============================================================================ */
int wa_serialize_session(const WEB_AUTH* wa, char* outBuf, int cap)
{
    if (!wa || !outBuf || cap < 256) return 0;
    int o = 0;
    o += snprintf(outBuf + o, (size_t)(cap - o), "# JG OS Web Browser Session v1\n");
    if (wa->clientId[0])     o += snprintf(outBuf + o, (size_t)(cap - o), "OAUTH_CID=%s\n", wa->clientId);
    if (wa->clientSecret[0]) o += snprintf(outBuf + o, (size_t)(cap - o), "OAUTH_SEC=%s\n", wa->clientSecret);
    if (wa->accessToken[0])  o += snprintf(outBuf + o, (size_t)(cap - o), "OAUTH_AT=%s\n", wa->accessToken);
    if (wa->refreshToken[0]) o += snprintf(outBuf + o, (size_t)(cap - o), "OAUTH_RT=%s\n", wa->refreshToken);
    if (wa->tokenExpireUnix) o += snprintf(outBuf + o, (size_t)(cap - o), "OAUTH_EXP=%llu\n", (unsigned long long)wa->tokenExpireUnix);
    if (wa->userName[0])     o += snprintf(outBuf + o, (size_t)(cap - o), "USER_NAME=%s\n", wa->userName);
    if (wa->userEmail[0])    o += snprintf(outBuf + o, (size_t)(cap - o), "USER_EMAIL=%s\n", wa->userEmail);
    if (wa->channelTitle[0]) o += snprintf(outBuf + o, (size_t)(cap - o), "YT_CHAN=%s\n", wa->channelTitle);
    if (wa->channelSubs[0])  o += snprintf(outBuf + o, (size_t)(cap - o), "YT_SUBS=%s\n", wa->channelSubs);

    for (int i = 0; i < WA_MAX_COOKIES && o + WA_MAX_VALUE + 400 < cap; i++)
    {
        const WA_COOKIE* c = &wa->cookies[i];
        if (!c->used) continue;
        o += snprintf(outBuf + o, (size_t)(cap - o), "COOKIE=%s%s\t%s\t%s\t%s%s\t%llu\t%s\t%s\n",
                      c->httpOnly ? "#HttpOnly_" : "", c->domain, c->hostOnly ? "FALSE" : "TRUE", c->path,
                      c->secure ? "TRUE" : "FALS", c->sameSite == 1 ? "1" : c->sameSite == 2 ? "2" : c->sameSite == 3 ? "3" : "", (unsigned long long)c->expires,
                      c->name, c->value);
    }
    return o;
}

int wa_deserialize_session(WEB_AUTH* wa, const char* data, unsigned int len)
{
    if (!wa || !data || len == 0) return 0;
    unsigned int pos = 0;
    int items = 0;
    while (pos < len)
    {
        unsigned int le = pos;
        while (le < len && data[le] != '\n' && data[le] != '\r') le++;
        unsigned int lsz = le - pos;
        const char* ln = data + pos;

        if (lsz > 4 && ln[0] != '#')
        {
            if (lsz > 10 && strncmp(ln, "OAUTH_CID=", 10) == 0)
            {
                unsigned int vl = lsz - 10; if (vl >= sizeof(wa->clientId)) vl = sizeof(wa->clientId) - 1;
                memcpy(wa->clientId, ln + 10, vl); wa->clientId[vl] = '\0'; items++;
            }
            else if (lsz > 10 && strncmp(ln, "OAUTH_SEC=", 10) == 0)
            {
                unsigned int vl = lsz - 10; if (vl >= sizeof(wa->clientSecret)) vl = sizeof(wa->clientSecret) - 1;
                memcpy(wa->clientSecret, ln + 10, vl); wa->clientSecret[vl] = '\0'; items++;
            }
            else if (lsz > 9 && strncmp(ln, "OAUTH_AT=", 9) == 0)
            {
                unsigned int vl = lsz - 9; if (vl >= sizeof(wa->accessToken)) vl = sizeof(wa->accessToken) - 1;
                memcpy(wa->accessToken, ln + 9, vl); wa->accessToken[vl] = '\0';
                if (vl > 10) wa->oauthSignedIn = 1;
                items++;
            }
            else if (lsz > 9 && strncmp(ln, "OAUTH_RT=", 9) == 0)
            {
                unsigned int vl = lsz - 9; if (vl >= sizeof(wa->refreshToken)) vl = sizeof(wa->refreshToken) - 1;
                memcpy(wa->refreshToken, ln + 9, vl); wa->refreshToken[vl] = '\0';
                if (vl > 10) wa->oauthSignedIn = 1;
                items++;
            }
            else if (lsz > 10 && strncmp(ln, "OAUTH_EXP=", 10) == 0)
            {
                char tmp[32]; unsigned int vl = lsz - 10; if (vl > 31) vl = 31;
                memcpy(tmp, ln + 10, vl); tmp[vl] = '\0';
                wa->tokenExpireUnix = wa_atou64(tmp);
            }
            else if (lsz > 10 && strncmp(ln, "USER_NAME=", 10) == 0)
            {
                unsigned int vl = lsz - 10; if (vl >= sizeof(wa->userName)) vl = sizeof(wa->userName) - 1;
                memcpy(wa->userName, ln + 10, vl); wa->userName[vl] = '\0';
            }
            else if (lsz > 11 && strncmp(ln, "USER_EMAIL=", 11) == 0)
            {
                unsigned int vl = lsz - 11; if (vl >= sizeof(wa->userEmail)) vl = sizeof(wa->userEmail) - 1;
                memcpy(wa->userEmail, ln + 11, vl); wa->userEmail[vl] = '\0';
            }
            else if (lsz > 8 && strncmp(ln, "YT_CHAN=", 8) == 0)
            {
                unsigned int vl = lsz - 8; if (vl >= sizeof(wa->channelTitle)) vl = sizeof(wa->channelTitle) - 1;
                memcpy(wa->channelTitle, ln + 8, vl); wa->channelTitle[vl] = '\0';
            }
            else if (lsz > 8 && strncmp(ln, "YT_SUBS=", 8) == 0)
            {
                unsigned int vl = lsz - 8; if (vl >= sizeof(wa->channelSubs)) vl = sizeof(wa->channelSubs) - 1;
                memcpy(wa->channelSubs, ln + 8, vl); wa->channelSubs[vl] = '\0';
            }
            else if (lsz > 7 && strncmp(ln, "COOKIE=", 7) == 0)
            {
                if (wa_import_cookies_txt(wa, ln + 7, lsz - 7) > 0) items++;
            }
        }
        pos = le;
        while (pos < len && (data[pos] == '\r' || data[pos] == '\n')) pos++;
    }
    wa_refresh_cookie_login_state(wa);
    return items;
}
