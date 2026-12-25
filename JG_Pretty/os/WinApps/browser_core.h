/*
 * browser_core.h - Settings, privacy and persistence for webbrowser.c
 *
 *   - Settings file (C:/browser_settings.txt)
 *   - Private tabs, tracker / ad host blocking
 *   - History and session files (C:/browser_history.txt, C:/browser_session.txt)
 *   - Bounded string builder for the built-in pages
 *
 * Included by webbrowser.c after the string helpers (single translation unit).
 */
#ifndef __BROWSER_CORE_H__
#define __BROWSER_CORE_H__

#define BR_FILE_SETTINGS  "C:/browser_settings.txt"
#define BR_FILE_HISTORY   "C:/browser_history.txt"
#define BR_FILE_SESSION   "C:/browser_session.txt"

typedef struct {
    int blockTrackers;   /* block known ad / tracker hosts (sub-resources only) */
    int saveHistory;     /* record visited pages and keep them on disk */
    int restoreSession;  /* reopen the tabs of the last session */
    int gpc;             /* send Sec-GPC / DNT */
    int dark;
    int searchEngine;    /* 0 = Google, 1 = Naver */
} BROWSER_OPTIONS;

static BROWSER_OPTIONS g_opt = { 1, 1, 1, 1, 0, 0 };
static int   g_topNav = 0;        /* > 0 while the address the user asked for is loaded */
static int   g_blockedTotal = 0;
static int   g_persistDirty = 0;
static DWORD g_persistTick = 0;

static void persist_mark(void)
{
    if (!g_persistDirty) { g_persistDirty = 1; g_persistTick = GetTickCount(); }
}

/* ---- Bounded string builder ------------------------------------------------ */
typedef struct { char* p; int len, cap; } SBUF;

static int sb_init(SBUF* b, int cap)
{
    b->p = (char*)malloc((size_t)cap);
    b->len = 0; b->cap = cap;
    if (b->p) b->p[0] = '\0';
    return b->p != 0;
}

static void sb_add(SBUF* b, const char* s)
{
    while (s && *s && b->len < b->cap - 1) b->p[b->len++] = *s++;
    b->p[b->len] = '\0';
}

/* Text that comes from a page or a server must not become markup in a built-in page */
static void sb_esc(SBUF* b, const char* s)
{
    for (; s && *s; s++)
    {
        if (*s == '&')       sb_add(b, "&amp;");
        else if (*s == '<')  sb_add(b, "&lt;");
        else if (*s == '>')  sb_add(b, "&gt;");
        else if (*s == '"')  sb_add(b, "&quot;");
        else if (*s == '\'') sb_add(b, "&#39;");
        else { char c[2]; c[0] = *s; c[1] = '\0'; sb_add(b, c); }
    }
}

static void sb_int(SBUF* b, int v)
{
    char n[16];
    snprintf(n, sizeof(n), "%d", v);
    sb_add(b, n);
}

/* ---- Small text files ------------------------------------------------------ */
static void disk_put(HANDLE h, const char* s)
{
    DWORD wr = 0, n = (DWORD)strlen(s);
    if (n > 0) WriteFile(h, s, n, &wr, 0);
}

/* "title|url" line. The separator and line breaks are removed from the title. */
static void disk_put_pair(HANDLE h, const char* title, const char* url)
{
    char t[MAX_TITLE + 1];
    int i = 0;
    for (; title && title[i] && i < MAX_TITLE; i++)
        t[i] = (title[i] == '|' || title[i] == '\r' || title[i] == '\n') ? ' ' : title[i];
    t[i] = '\0';
    disk_put(h, t[0] ? t : "-"); disk_put(h, "|"); disk_put(h, url); disk_put(h, "\n");
}

static char* disk_read_text(const char* path, DWORD maxSize)
{
    HANDLE h = CreateFileA(path, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD sz = GetFileSize(h, 0), rd = 0;
    char* buf = (sz > 0 && sz <= maxSize) ? (char*)malloc((size_t)sz + 1) : 0;
    if (buf)
    {
        if (!ReadFile(h, buf, sz, &rd, 0)) rd = 0;
        buf[rd] = '\0';
    }
    CloseHandle(h);
    return buf;
}

/* Cuts the next line out of *cursor. Returns 0 at the end of the text. */
static char* text_next_line(char** cursor)
{
    char* p = *cursor;
    while (*p == '\r' || *p == '\n') p++;
    if (!*p) return 0;
    char* line = p;
    while (*p && *p != '\r' && *p != '\n') p++;
    if (*p) *p++ = '\0';
    *cursor = p;
    return line;
}

/* ---- Settings -------------------------------------------------------------- */
static int* opt_find(const char* key)
{
    if (s_ieq(key, "trackers")) return &g_opt.blockTrackers;
    if (s_ieq(key, "history"))  return &g_opt.saveHistory;
    if (s_ieq(key, "session"))  return &g_opt.restoreSession;
    if (s_ieq(key, "gpc"))      return &g_opt.gpc;
    if (s_ieq(key, "dark"))     return &g_opt.dark;
    if (s_ieq(key, "search"))   return &g_opt.searchEngine;
    return 0;
}

static void opt_save(void)
{
    static const char* const kKeys[] = { "trackers", "history", "session", "gpc", "dark", "search" };
    HANDLE h = CreateFileA(BR_FILE_SETTINGS, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    for (int i = 0; i < (int)(sizeof(kKeys) / sizeof(kKeys[0])); i++)
    {
        char line[32];
        snprintf(line, sizeof(line), "%s=%d\n", kKeys[i], *opt_find(kKeys[i]));
        disk_put(h, line);
    }
    CloseHandle(h);
}

static void opt_load(void)
{
    char* txt = disk_read_text(BR_FILE_SETTINGS, 4096);
    if (!txt) return;
    char* cur = txt;
    char* line;
    while ((line = text_next_line(&cur)) != 0)
    {
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        int* v = opt_find(line);
        if (v) *v = atoi(eq + 1) ? 1 : 0;
    }
    free(txt);
}

/* ---- Private tabs ---------------------------------------------------------- */
/* All requests are made on behalf of the active tab */
static int net_is_private(void)
{
    return g_tabCount > 0 && g_activeTab < g_tabCount && g_tabs[g_activeTab] && g_tabs[g_activeTab]->isPrivate;
}

/* ---- Tracker / ad blocking ------------------------------------------------- */
static void url_host(const char* url, char* out, int cap)
{
    int n = 0;
    const char* p = url ? url : "";
    if (s_istarts(p, "https://")) p += 8;
    else if (s_istarts(p, "http://")) p += 7;
    else { out[0] = '\0'; return; }
    while (*p && *p != '/' && *p != ':' && *p != '?' && *p != '#' && n < cap - 1) out[n++] = *p++;
    out[n] = '\0';
}

/* host is domain itself or one of its subdomains */
static int host_in_domain(const char* host, const char* domain)
{
    int hl = (int)strlen(host), dl = (int)strlen(domain);
    if (hl < dl || !s_ieq(host + hl - dl, domain)) return 0;
    return hl == dl || host[hl - dl - 1] == '.';
}

static int net_is_blocked(const char* url)
{
    static const char* const kHosts[] = {
        "doubleclick.net", "googlesyndication.com", "google-analytics.com", "googletagmanager.com",
        "googletagservices.com", "googleadservices.com", "adservice.google.com", "connect.facebook.net",
        "scorecardresearch.com", "criteo.com", "criteo.net", "taboola.com", "outbrain.com", "adnxs.com",
        "amazon-adsystem.com", "hotjar.com", "quantserve.com", "pubmatic.com", "rubiconproject.com",
        "openx.net", "casalemedia.com", "moatads.com", "adsrvr.org", "clarity.ms", "mixpanel.com",
        "segment.io", "chartbeat.com", "ads-twitter.com", "wcs.naver.net", "wcs.naver.com",
        "veta.naver.com", "dable.io", "mobon.net", "realclick.co.kr", "acecounter.com"
    };
    if (!g_opt.blockTrackers || g_topNav > 0) return 0;
    char host[128], page[128];
    url_host(url, host, sizeof(host));
    if (!host[0]) return 0;
    TAB_STATE* t = (g_tabCount > 0 && g_activeTab < g_tabCount) ? g_tabs[g_activeTab] : 0;
    url_host(t ? t->url : "", page, sizeof(page));
    for (int i = 0; i < (int)(sizeof(kHosts) / sizeof(kHosts[0])); i++)
    {
        if (!host_in_domain(host, kHosts[i])) continue;
        if (page[0] && host_in_domain(page, kHosts[i])) return 0; /* the user is on that site */
        g_blockedTotal++;
        if (t) t->blockedCount++;
        return 1;
    }
    return 0;
}

/* ---- What a page may open by itself ---------------------------------------- */
/* Pages from the network must not reach local files or the built-in action links */
static int nav_allowed(const TAB_STATE* t, const char* url)
{
    if (!t || !url) return 0;
    while (*url == ' ' || *url == '\t' || *url == '\r' || *url == '\n') url++;
    if (!s_istarts(t->url, "http://") && !s_istarts(t->url, "https://")) return 1;
    return !(s_istarts(url, "file:") || s_istarts(url, "about:set?") || s_istarts(url, "about:clear?") ||
             s_istarts(url, "about:oauth-") || s_istarts(url, "about:drive") || s_istarts(url, "about:auth-"));
}

/* ---- Search address -------------------------------------------------------- */
static void build_search_url(const char* query, int engine, char* out, int cap)
{
    char eq[512];
    url_encode(query, eq, sizeof(eq));
    if (engine == 1) snprintf(out, (size_t)cap, "https://search.naver.com/search.naver?query=%s", eq);
    else             snprintf(out, (size_t)cap, "https://www.google.com/search?q=%s", eq);
}

/*
 * Address bar text -> address. "yt cats", "nv news", "gg rust" and "wiki seoul" search on the
 * named site. Returns 1 when https:// was only assumed, so that http:// may be tried as well.
 */
static int omni_resolve(const char* text, char* out, int cap)
{
    if (s_istarts(text, "http://") || s_istarts(text, "https://")) { s_copy(out, text, cap); return 0; }
    char eq[512];
    if (s_istarts(text, "yt ") && text[3])
    {
        url_encode(text + 3, eq, sizeof(eq));
        snprintf(out, (size_t)cap, "https://www.youtube.com/results?search_query=%s", eq);
        return 0;
    }
    if (s_istarts(text, "wiki ") && text[5])
    {
        url_encode(text + 5, eq, sizeof(eq));
        snprintf(out, (size_t)cap, "https://ko.wikipedia.org/w/index.php?search=%s", eq);
        return 0;
    }
    if (s_istarts(text, "nv ") && text[3]) { build_search_url(text + 3, 1, out, cap); return 0; }
    if (s_istarts(text, "gg ") && text[3]) { build_search_url(text + 3, 0, out, cap); return 0; }

    int looksLikeUrl = !strchr(text, ' ') && (strchr(text, '.') || strchr(text, ':') || strchr(text, '/'));
    if (!looksLikeUrl) { build_search_url(text, g_opt.searchEngine, out, cap); return 0; }
    snprintf(out, (size_t)cap, "https://%s", text);
    return 1;
}

/* Implemented in browser_modern.h, used by the navigation code */
static void load_about_settings(TAB_STATE* t, const char* url);
static void load_about_downloads(TAB_STATE* t);
static void load_about_clear(TAB_STATE* t, const char* url);

#endif /* __BROWSER_CORE_H__ */
