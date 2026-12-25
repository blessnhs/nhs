/*
 * browser_modern.h - Tab, download, menu and address bar features for webbrowser.c
 *
 *   - Reopen closed tab, private tab, duplicate tab, tabs that load when first shown
 *   - Session restore and history on disk
 *   - Downloads to C:/Downloads with a list (about:downloads)
 *   - Main menu, address bar suggestions, about:settings
 *
 * Included by webbrowser.c after the drawing helpers (single translation unit).
 */
#ifndef __BROWSER_MODERN_H__
#define __BROWSER_MODERN_H__

DLLIMP int CreateDirectoryA(const char* path, void* sec);

/* ============================================================================
 * Tabs
 * ============================================================================ */
#define MAX_CLOSED_TABS 10

static struct { char title[MAX_TITLE]; char url[MAX_URL]; } g_closed[MAX_CLOSED_TABS];
static int g_closedCount = 0;
static int g_deferTab = -1;       /* tab to load as soon as the window is on screen */

static int  g_menuOpen = 0;
static RECT g_rcMenuBtn, g_rcMenu;
static int  g_urlTyped = 0;       /* the address was edited: suggestions are wanted */
static int  g_urlSelAll = 0;      /* the whole address is selected */
static int  g_sugCount = 0, g_sugSel = -1;
static RECT g_rcSug;

static void url_focus_begin(void)
{
    g_focus = FOC_URL; g_caretBlink = 1;
    g_urlSelAll = (g_urlEditLen > 0);
    g_urlTyped = 0; g_sugCount = 0; g_sugSel = -1; g_menuOpen = 0;
}

static void url_focus_end(void)
{
    g_urlSelAll = 0; g_urlTyped = 0; g_sugCount = 0; g_sugSel = -1;
}

static void tab_activate(int idx)
{
    if (idx < 0 || idx >= g_tabCount) return;
    g_activeTab = idx;
    g_focus = FOC_NONE; g_hoverLinkIdx = -1; g_activeFormIdx = -1;
    g_findCurLine = -1; g_findTotal = 0;
    url_focus_end();
    sync_url_bar_from_active();
    TAB_STATE* t = g_tabs[idx];
    if (t->sleeping)
    {
        char u[MAX_URL]; s_copy(u, t->url, sizeof(u));
        t->sleeping = 0;
        tab_navigate(t, u, 1);
    }
    persist_mark();
}

static int open_new_tab_ex(const char* url, int isPrivate)
{
    if (g_tabCount >= MAX_TABS)
    {
        snprintf(g_tabs[g_activeTab]->status, sizeof(g_tabs[g_activeTab]->status),
                 "Tab limit reached (%d). Close a tab first.", MAX_TABS);
        return -1;
    }
    TAB_STATE* t = tab_create();
    if (!t) return -1;
    t->isPrivate = isPrivate ? 1 : 0;
    int idx = g_tabCount++;
    g_tabs[idx] = t; g_activeTab = idx;
    g_focus = FOC_NONE;
    url_focus_end();
    tab_navigate(t, (url && url[0]) ? url : "about:home", 1);
    if (t->isPrivate) s_copy(t->status, "Private tab: no history, no stored cookies are sent or saved", sizeof(t->status));
    return idx;
}

static int open_new_tab(const char* url) { return open_new_tab_ex(url, 0); }

/* A tab that only knows its address. It is loaded by tab_activate(). */
static void open_sleeping_tab(const char* title, const char* url)
{
    if (g_tabCount >= MAX_TABS - 1) return; /* keep one free for a new tab */
    TAB_STATE* t = tab_create();
    if (!t) return;
    s_copy(t->url, url, MAX_URL);
    s_copy(t->title, title, MAX_TITLE);
    t->sleeping = 1;
    g_tabs[g_tabCount++] = t;
}

static void close_tab(int idx)
{
    if (idx < 0 || idx >= g_tabCount) return;
    TAB_STATE* t = g_tabs[idx];
    if (!t->isPrivate && t->url[0] && !s_ieq(t->url, "about:home"))
    {
        if (g_closedCount == MAX_CLOSED_TABS)
        {
            memmove(&g_closed[0], &g_closed[1], sizeof(g_closed[0]) * (MAX_CLOSED_TABS - 1));
            g_closedCount--;
        }
        s_copy(g_closed[g_closedCount].title, t->title, MAX_TITLE);
        s_copy(g_closed[g_closedCount].url, t->url, MAX_URL);
        g_closedCount++;
    }
    if (g_tabCount == 1)
    {
        t->isPrivate = 0;
        tab_navigate(t, "about:home", 1);
        return;
    }
    tab_destroy(t);
    for (int i = idx; i < g_tabCount - 1; i++) g_tabs[i] = g_tabs[i + 1];
    g_tabs[--g_tabCount] = 0;
    int next = g_activeTab;
    if (idx < next || next >= g_tabCount) next--; /* stay on the same tab, or take the left neighbour */
    tab_activate(next < 0 ? 0 : next);
}

static void reopen_closed_tab(void)
{
    if (g_closedCount == 0)
    {
        s_copy(g_tabs[g_activeTab]->status, "No closed tab to reopen", sizeof(g_tabs[g_activeTab]->status));
        return;
    }
    char u[MAX_URL];
    s_copy(u, g_closed[g_closedCount - 1].url, sizeof(u));
    if (open_new_tab(u) >= 0) g_closedCount--;
}

/* Back / forward: returns to the place where the page was left */
static void tab_go_history(TAB_STATE* t, int delta)
{
    int np = t->histPos + delta;
    if (np < 0 || np >= t->histCount) return;
    if (t->histPos >= 0) t->histScroll[t->histPos] = t->scrollY;
    int y = t->histScroll[np];
    t->histPos = np;
    char u[MAX_URL]; s_copy(u, t->hist[np], sizeof(u));
    if (t->page && t->histDoc[np] == t->pageSerial)
    {
        /* Made by history.pushState or a "#" link: the page stays and is told about it */
        const char *h1 = strchr(t->url, '#'), *h2 = strchr(u, '#');
        int hash = strcmp(h1 ? h1 : "", h2 ? h2 : "") != 0;
        s_copy(t->url, u, MAX_URL);
        if (t == g_tabs[g_activeTab]) sync_url_bar_from_active();
        t->scrollY = y;
        js_page_event(t->js, -2, "popstate", t->histKey[np], 0, 0, 0, 0);
        if (hash && t->js) js_page_event(t->js, -2, "hashchange", 0, 0, 0, 0, 0);
        return;
    }
    tab_navigate(t, u, 0);
    t->scrollY = y; /* limited to the page height by compose_frame() */
}

/* A magnet link the user clicked goes to the torrent app, which asks before it starts anything. Returns 1 when it was one. */
static int open_magnet(TAB_STATE* t, const char* url)
{
    char path[160];
    DWORD done = 0;
    int ok = 0, n = (int)strlen(url);
    if (!s_istarts(url, "magnet:?")) return 0;
    snprintf(path, sizeof(path), "%s/link.magnet", g_auth && g_auth->storageDir[0] ? g_auth->storageDir : "C:");
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    if (h != INVALID_HANDLE_VALUE)
    {
        ok = WriteFile(h, url, (DWORD)n, &done, 0) && done == (DWORD)n;
        if (!CloseHandle(h)) ok = 0;
    }
    if (ok) ok = JG_LaunchFile(path, 0, 0);
    s_copy(t->status, ok ? "The magnet link was handed to JG Torrent" : "JG Torrent could not be started", sizeof(t->status));
    return 1;
}

/* Navigation that a page asked for (link, form, script) */
static void content_navigate(TAB_STATE* t, const char* url)
{
    if (!nav_allowed(t, url))
    {
        s_copy(t->status, "Blocked: a web page may not open local files or browser actions", sizeof(t->status));
        return;
    }
    tab_navigate(t, url, 1);
}

/* ============================================================================
 * Session & History on Disk
 * ============================================================================ */
static void history_save(void)
{
    HANDLE h = CreateFileA(BR_FILE_HISTORY, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    for (int i = 0; g_opt.saveHistory && i < g_gHistCount; i++)
        disk_put_pair(h, g_gHist[i].title, g_gHist[i].url);
    CloseHandle(h);
}

static void history_load(void)
{
    char* txt = g_opt.saveHistory ? disk_read_text(BR_FILE_HISTORY, 512 * 1024) : 0;
    if (!txt) return;
    char* cur = txt;
    char* line;
    while (g_gHistCount < MAX_GLOBAL_HIST && (line = text_next_line(&cur)) != 0)
    {
        char* bar = strchr(line, '|');
        if (!bar || !bar[1]) continue;
        *bar = '\0';
        s_copy(g_gHist[g_gHistCount].title, line, sizeof(g_gHist[0].title));
        s_copy(g_gHist[g_gHistCount].url, bar + 1, MAX_URL);
        g_gHistCount++;
    }
    free(txt);
}

static void session_save(void)
{
    HANDLE h = CreateFileA(BR_FILE_SESSION, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    for (int i = 0; g_opt.restoreSession && i < g_tabCount; i++)
    {
        TAB_STATE* t = g_tabs[i];
        if (t->isPrivate || !t->url[0]) continue;
        if (i == g_activeTab) disk_put(h, "*"); /* marks the tab in front */
        disk_put_pair(h, t->title, t->url);
    }
    CloseHandle(h);
}

/* Returns the tab that was in front, or -1 when there is nothing to restore */
static int session_load(void)
{
    char* txt = g_opt.restoreSession ? disk_read_text(BR_FILE_SESSION, 64 * 1024) : 0;
    if (!txt) return -1;
    /* Empty the file first: a page that brings the system down must not do so on every start.
       It is written again a few seconds after the page was shown. */
    HANDLE h = CreateFileA(BR_FILE_SESSION, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);

    int front = 0;
    char* cur = txt;
    char* line;
    while ((line = text_next_line(&cur)) != 0)
    {
        int isFront = (line[0] == '*');
        if (isFront) line++;
        char* bar = strchr(line, '|');
        if (!bar || !bar[1]) continue;
        *bar = '\0';
        int before = g_tabCount;
        open_sleeping_tab(line, bar + 1);
        if (isFront && g_tabCount > before) front = before;
    }
    free(txt);
    return g_tabCount > 0 ? front : -1;
}

static void persist_now(void)
{
    g_persistDirty = 0;
    session_save();
    history_save();
}

/* ============================================================================
 * Downloads
 * ============================================================================ */
#define MAX_DOWNLOADS 16
#define DOWNLOAD_DIR  "C:/Downloads"

typedef struct { char path[112]; char url[MAX_URL]; DWORD size; BYTE ok; BYTE cut; } DOWNLOAD_ITEM;
static DOWNLOAD_ITEM g_dl[MAX_DOWNLOADS]; /* newest first */
static int g_dlCount = 0;

static const char* header_line(const char* headers, const char* name)
{
    int nl = (int)strlen(name);
    for (const char* p = headers; p && *p; )
    {
        if (s_istarts(p, name)) return p + nl;
        p = strchr(p, '\n');
        if (p) p++;
    }
    return 0;
}

/* Files that cannot be shown as a page */
static int download_wanted(const HTTP_RESP* r)
{
    static const char* const kTypes[] = {
        "application/octet-stream", "application/zip", "application/x-zip", "application/pdf",
        "application/x-rar", "application/vnd.", "application/x-7z", "application/gzip",
        "application/x-gzip", "application/x-tar", "application/x-msdownload", "application/x-msdos",
        "application/msword", "application/java-archive", "application/x-iso", "audio/", "font/"
    };
    if (r->statusCode != 200 || !r->body || r->bodyLen == 0) return 0;
    const char* cd = header_line(r->headers, "Content-Disposition:");
    if (cd)
    {
        while (*cd == ' ') cd++;
        if (s_istarts(cd, "attachment")) return 1;
    }
    for (int i = 0; i < (int)(sizeof(kTypes) / sizeof(kTypes[0])); i++)
        if (s_istarts(r->contentType, kTypes[i])) return 1;
    return 0;
}

/* The name comes from the server: only plain characters are kept, so it cannot leave the folder */
static void download_name(const HTTP_RESP* r, char* out, int cap)
{
    char raw[MAX_URL]; raw[0] = '\0';
    const char* cd = header_line(r->headers, "Content-Disposition:");
    if (cd)
    {
        char line[256]; int n = 0;
        while (cd[n] && cd[n] != '\r' && cd[n] != '\n' && n < (int)sizeof(line) - 1) { line[n] = cd[n]; n++; }
        line[n] = '\0';
        const char* fn = s_istrstr(line, "filename=");
        if (fn)
        {
            fn += 9;
            char stop = ';';
            if (*fn == '"') { fn++; stop = '"'; }
            n = 0;
            while (fn[n] && fn[n] != stop && n < (int)sizeof(raw) - 1) { raw[n] = fn[n]; n++; }
            raw[n] = '\0';
        }
    }
    if (!raw[0])
    {
        const char* p = r->finalUrl;
        const char* s = strstr(p, "://");
        const char* last = 0;
        for (p = s ? s + 3 : p; *p && *p != '?' && *p != '#'; p++) if (*p == '/') last = p + 1;
        if (last)
        {
            char seg[MAX_URL]; int n = 0;
            while (last[n] && last[n] != '?' && last[n] != '#' && n < (int)sizeof(seg) - 1) { seg[n] = last[n]; n++; }
            seg[n] = '\0';
            url_decode(seg, raw, sizeof(raw));
        }
    }
    int o = 0;
    for (const char* p = raw; *p && o < cap - 1 && o < 60; p++)
    {
        char c = *p;
        int good = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                   c == '-' || c == '_' || (c == '.' && o > 0);
        out[o++] = good ? c : '_';
    }
    while (o > 0 && out[o - 1] == '.') o--;
    out[o] = '\0';
    if (o == 0) s_copy(out, "download", cap);
    if (!strchr(out, '.') && o < cap - 5)
    {
        const char* ext = s_istarts(r->contentType, "application/pdf") ? ".pdf"
                        : s_istarts(r->contentType, "application/zip") ? ".zip"
                        : s_istarts(r->contentType, "audio/mpeg") ? ".mp3" : ".bin";
        o = (int)strlen(out);
        s_copy(out + o, ext, cap - o);
    }
}

static int file_exists(const char* path)
{
    HANDLE h = CreateFileA(path, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return 0;
    CloseHandle(h);
    return 1;
}

static void download_save(const HTTP_RESP* r)
{
    char name[72];
    download_name(r, name, sizeof(name));
    CreateDirectoryA(DOWNLOAD_DIR, 0); /* fails harmlessly when it exists */

    int move = (g_dlCount < MAX_DOWNLOADS) ? g_dlCount : (MAX_DOWNLOADS - 1);
    if (move > 0) memmove(&g_dl[1], &g_dl[0], (size_t)move * sizeof(g_dl[0]));
    if (g_dlCount < MAX_DOWNLOADS) g_dlCount++;
    DOWNLOAD_ITEM* d = &g_dl[0];
    memset(d, 0, sizeof(*d));
    s_copy(d->url, r->finalUrl, MAX_URL);
    d->size = r->bodyLen;
    d->cut = (r->incomplete || r->bodyLen >= HTTP_MAX_BODY);

    /* Never write over a file that is already there */
    snprintf(d->path, sizeof(d->path), "%s/%s", DOWNLOAD_DIR, name);
    int n = 1;
    for (; n < 100 && file_exists(d->path); n++)
        snprintf(d->path, sizeof(d->path), "%s/%d_%s", DOWNLOAD_DIR, n, name);
    if (n >= 100) return;

    HANDLE h = CreateFileA(d->path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD wr = 0;
    int ok = WriteFile(h, r->body, r->bodyLen, &wr, 0);
    CloseHandle(h);
    d->ok = (ok && wr == r->bodyLen);
}

static void load_about_downloads(TAB_STATE* t)
{
    SBUF b;
    if (!sb_init(&b, 32768)) return;
    sb_add(&b, "<html><head><title>Downloads</title></head><body><h1>Downloads (");
    sb_int(&b, g_dlCount);
    sb_add(&b, ")</h1><nav><a href=\"about:home\">&larr; Start Page</a> | <a href=\"about:clear?what=downloads\">Clear list</a></nav><hr>"
               "<p>Files are saved in <code>" DOWNLOAD_DIR "</code>. Clearing the list keeps the files.</p><ul>");
    for (int i = 0; i < g_dlCount; i++)
    {
        sb_add(&b, "<li><b>");
        sb_esc(&b, g_dl[i].path);
        sb_add(&b, "</b> - ");
        if (!g_dl[i].ok) sb_add(&b, "FAILED (could not be written)");
        else
        {
            sb_int(&b, (int)((g_dl[i].size + 1023) / 1024));
            sb_add(&b, g_dl[i].cut ? " KB - INCOMPLETE (connection ended early or over 24 MB)" : " KB");
            sb_add(&b, " - <a href=\"file://");
            sb_esc(&b, g_dl[i].path);
            sb_add(&b, "\">Show in browser</a>");
        }
        sb_add(&b, "<br><code>");
        sb_esc(&b, g_dl[i].url);
        sb_add(&b, "</code></li>");
    }
    sb_add(&b, "</ul></body></html>");
    load_virtual_html(t, "about:downloads", b.p, "Downloads");
    free(b.p);
}

/* ============================================================================
 * about:settings / about:clear
 * ============================================================================ */
static void settings_row(SBUF* b, const char* key, const char* name, const char* note)
{
    int on = *opt_find(key);
    sb_add(b, "<tr><td><b>"); sb_add(b, name); sb_add(b, "</b></td><td>");
    sb_add(b, on ? "ON" : "OFF");
    sb_add(b, "</td><td><a href=\"about:set?key="); sb_add(b, key);
    sb_add(b, on ? "&amp;v=0\">[Turn off]</a>" : "&amp;v=1\">[Turn on]</a>");
    sb_add(b, "</td></tr><tr><td>"); sb_add(b, note); sb_add(b, "</td><td></td><td></td></tr>");
}

static void load_about_settings(TAB_STATE* t, const char* url)
{
    char key[16], val[8];
    if (s_istarts(url, "about:set?") && extract_query_param(url, "key", key, sizeof(key)) &&
        extract_query_param(url, "v", val, sizeof(val)))
    {
        int* v = opt_find(key);
        if (v)
        {
            *v = atoi(val) ? 1 : 0;
            if (v == &g_opt.dark) apply_theme(g_opt.dark);
            opt_save();
            persist_mark();
        }
    }
    SBUF b;
    if (!sb_init(&b, 12288)) return;
    sb_add(&b, "<html><head><title>Settings</title></head><body><h1>Settings</h1>"
               "<nav><a href=\"about:home\">&larr; Start Page</a> | <a href=\"about:history\">History</a> | "
               "<a href=\"about:downloads\">Downloads</a> | <a href=\"about:bookmarks\">Bookmarks</a> | "
               "<a href=\"about:account\">Account &amp; Cookies</a></nav><hr><h2>Privacy</h2><table>");
    settings_row(&b, "trackers", "Block trackers and ads", "Known ad and tracking servers are not contacted.");
    settings_row(&b, "gpc", "Ask sites not to track", "Sends Sec-GPC and DNT with page requests.");
    settings_row(&b, "history", "Keep history", "Visited pages are saved for the next start.");
    sb_add(&b, "</table><p>Blocked since start: <b>");
    sb_int(&b, g_blockedTotal);
    sb_add(&b, "</b></p><p><a href=\"about:clear?what=history\">[Clear history]</a> | "
               "<a href=\"about:clear?what=cookies\">[Clear cookies]</a> | "
               "<a href=\"about:clear?what=downloads\">[Clear download list]</a></p>"
               "<h2>General</h2><table>");
    settings_row(&b, "session", "Restore tabs at start", "Tabs load when you first open them.");
    settings_row(&b, "dark", "Dark theme", "Also on the button at the top right.");
    sb_add(&b, "</table><p>Search engine: <b>");
    sb_add(&b, g_opt.searchEngine ? "Naver" : "Google");
    sb_add(&b, g_opt.searchEngine ? "</b> <a href=\"about:set?key=search&amp;v=0\">[Use Google]</a></p>"
                                  : "</b> <a href=\"about:set?key=search&amp;v=1\">[Use Naver]</a></p>");
    sb_add(&b, "<h2>Address Bar</h2><ul><li><code>yt cats</code> YouTube</li><li><code>nv news</code> Naver</li>"
               "<li><code>gg linux</code> Google</li><li><code>wiki seoul</code> Wikipedia</li></ul>"
               "<h2>Shortcuts</h2><ul>"
               "<li><kbd>Ctrl+T</kbd> new tab, <kbd>Ctrl+Shift+T</kbd> reopen closed tab, <kbd>Ctrl+W</kbd> close</li>"
               "<li><kbd>Ctrl+Shift+N</kbd> private tab, <kbd>Ctrl+K</kbd> duplicate tab</li>"
               "<li><kbd>Ctrl+Tab</kbd> next tab, <kbd>Ctrl+1</kbd> to <kbd>Ctrl+8</kbd> choose, <kbd>Ctrl+9</kbd> last</li>"
               "<li><kbd>Ctrl+L</kbd> address, <kbd>Ctrl+D</kbd> bookmark, <kbd>Ctrl+R</kbd> reload, <kbd>Ctrl+S</kbd> save page</li>"
               "<li><kbd>Ctrl+H</kbd> history, <kbd>Ctrl+Y</kbd> downloads, <kbd>Ctrl+B</kbd> bookmarks</li>"
               "<li><kbd>Ctrl+F</kbd> find, <kbd>F3</kbd> next match, <kbd>Ctrl+J</kbd> console, <kbd>Ctrl+U</kbd> source</li>"
               "</ul></body></html>");
    load_virtual_html(t, "about:settings", b.p, "Settings are saved in " BR_FILE_SETTINGS);
    free(b.p);
}

static void load_about_clear(TAB_STATE* t, const char* url)
{
    char what[16];
    extract_query_param(url, "what", what, sizeof(what));
    if (s_ieq(what, "downloads")) { g_dlCount = 0; load_about_downloads(t); return; }
    if (s_ieq(what, "history"))
    {
        g_gHistCount = 0;
        g_closedCount = 0;
        history_save();
        load_about_settings(t, "about:settings");
        s_copy(t->status, "History cleared", sizeof(t->status));
        return;
    }
    if (s_ieq(what, "cookies") && g_auth)
    {
        wa_clear_cookies(g_auth);
        auth_save_disk();
        load_about_settings(t, "about:settings");
        s_copy(t->status, "Cookies cleared", sizeof(t->status));
        return;
    }
    load_about_settings(t, "about:settings");
}

/* ============================================================================
 * Address Bar Suggestions
 * ============================================================================ */
#define MAX_SUG   7
#define SUG_ROW_H 22

typedef struct { char title[48]; char url[MAX_URL]; char tag; } SUG_ITEM; /* tag: B, H or S */
static SUG_ITEM g_sug[MAX_SUG];

static void sug_add(const char* title, const char* url, char tag)
{
    if (g_sugCount >= MAX_SUG) return;
    for (int i = 0; i < g_sugCount; i++) if (strcmp(g_sug[i].url, url) == 0) return;
    s_copy(g_sug[g_sugCount].title, title, sizeof(g_sug[0].title));
    s_copy(g_sug[g_sugCount].url, url, MAX_URL);
    g_sug[g_sugCount++].tag = tag;
}

static void sug_update(void)
{
    g_sugCount = 0; g_sugSel = -1;
    if (g_focus != FOC_URL || !g_urlTyped || g_urlEditLen == 0) return;
    for (int i = 0; i < g_bookmarkCount && g_sugCount < 3; i++)
        if (s_istrstr(g_bookmarks[i].title, g_urlEdit) || s_istrstr(g_bookmarks[i].url, g_urlEdit))
            sug_add(g_bookmarks[i].title, g_bookmarks[i].url, 'B');
    for (int i = 0; i < g_gHistCount && g_sugCount < MAX_SUG - 1; i++)
        if (s_istrstr(g_gHist[i].title, g_urlEdit) || s_istrstr(g_gHist[i].url, g_urlEdit))
            sug_add(g_gHist[i].title, g_gHist[i].url, 'H');
    char u[MAX_URL], label[48];
    build_search_url(g_urlEdit, g_opt.searchEngine, u, sizeof(u));
    snprintf(label, sizeof(label), "Search with %s", g_opt.searchEngine ? "Naver" : "Google");
    sug_add(label, u, 'S');
}

/* Enter in the address bar or a click on a suggestion */
static void url_go(TAB_STATE* t, int sel)
{
    char u[MAX_URL];
    s_copy(u, (sel >= 0 && sel < g_sugCount) ? g_sug[sel].url : g_urlEdit, sizeof(u));
    g_focus = FOC_NONE;
    url_focus_end();
    tab_navigate(t, u, 1);
}

static void paint_suggestions(HDC dc)
{
    set_rc(&g_rcSug, 0, 0, 0, 0);
    if (g_focus != FOC_URL || g_sugCount == 0) return;
    int x1 = 208, x2 = CLIENT_W - 60;
    if (x2 < x1 + 300) x1 = 60;
    set_rc(&g_rcSug, x1, 58, x2, 58 + g_sugCount * SUG_ROW_H + 4);
    fill_box(dc, x1, g_rcSug.top, x2, g_rcSug.bottom, g_th.inputBg);
    draw_border(dc, x1, g_rcSug.top, x2, g_rcSug.bottom, g_th.accent);
    int titleChars = 24, urlX = x1 + 28 + titleChars * CHAR_W + 12;
    for (int i = 0; i < g_sugCount; i++)
    {
        int y = g_rcSug.top + 2 + i * SUG_ROW_H;
        if (i == g_sugSel) fill_box(dc, x1 + 1, y, x2 - 1, y + SUG_ROW_H, g_th.btnBg);
        char tag[2]; tag[0] = g_sug[i].tag; tag[1] = '\0';
        draw_str(dc, x1 + 8, y + 3, tag, 1, g_th.accent);
        draw_str(dc, x1 + 28, y + 3, g_sug[i].title, titleChars, g_th.inputText);
        draw_str(dc, urlX, y + 3, g_sug[i].tag == 'S' ? g_urlEdit : g_sug[i].url, (x2 - urlX - 8) / CHAR_W, g_th.textMuted);
    }
}

/* ============================================================================
 * Main Menu
 * ============================================================================ */
enum { MI_NEW = 0, MI_PRIVATE, MI_REOPEN, MI_DUP, MI_BOOKMARKS, MI_HISTORY, MI_DOWNLOADS, MI_COPYURL, MI_ZOOMIN, MI_ZOOMOUT, MI_ENGINE, MI_SETTINGS, MI_COUNT };
#define MENU_ROW_H 24
#define MENU_W     270

static void paint_menu(HDC dc)
{
    static const char* const kText[MI_COUNT][2] = {
        { "New tab", "Ctrl+T" }, { "New private tab", "Ctrl+Shift+N" }, { "Reopen closed tab", "Ctrl+Shift+T" },
        { "Duplicate tab", "Ctrl+K" }, { "Bookmarks", "Ctrl+B" }, { "History", "Ctrl+H" },
        { "Downloads", "Ctrl+Y" }, { "Copy page address", "" }, { "Zoom in", "Ctrl++" }, { "Zoom out", "Ctrl+-" }, { "Switch page view", "Ctrl+E" }, { "Settings", "" }
    };
    set_rc(&g_rcMenu, 0, 0, 0, 0);
    if (!g_menuOpen) return;
    int x2 = CLIENT_W - 6, x1 = x2 - MENU_W, y1 = 60, y2 = y1 + MI_COUNT * MENU_ROW_H + 6;
    set_rc(&g_rcMenu, x1, y1, x2, y2);
    fill_box(dc, x1, y1, x2, y2, g_th.toolbarBg);
    draw_border(dc, x1, y1, x2, y2, g_th.accent);
    for (int i = 0; i < MI_COUNT; i++)
    {
        int y = y1 + 3 + i * MENU_ROW_H;
        int off = (i == MI_REOPEN && g_closedCount == 0);
        draw_str(dc, x1 + 12, y + 4, kText[i][0], 20, off ? g_th.textMuted : g_th.btnText);
        draw_str(dc, x2 - 12 - (int)strlen(kText[i][1]) * CHAR_W, y + 4, kText[i][1], 14, g_th.textMuted);
        if (i == MI_DUP || i == MI_COPYURL || i == MI_ZOOMOUT) draw_hline(dc, x1 + 8, x2 - 8, y + MENU_ROW_H - 1, g_th.hrColor);
    }
}

static int  page_on(const TAB_STATE* t);
static void page_zoom(TAB_STATE* t, int dir);

static void menu_command(int id)
{
    TAB_STATE* t = g_tabs[g_activeTab];
    g_menuOpen = 0;
    if (id == MI_NEW)            open_new_tab("about:home");
    else if (id == MI_PRIVATE)   open_new_tab_ex("about:home", 1);
    else if (id == MI_REOPEN)    reopen_closed_tab();
    else if (id == MI_DUP)       { char u[MAX_URL]; s_copy(u, t->url, sizeof(u)); open_new_tab_ex(u, t->isPrivate); }
    else if (id == MI_BOOKMARKS) tab_navigate(t, "about:bookmarks", 1);
    else if (id == MI_HISTORY)   tab_navigate(t, "about:history", 1);
    else if (id == MI_DOWNLOADS) tab_navigate(t, "about:downloads", 1);
    else if (id == MI_ENGINE)    page_toggle(t);
    else if (id == MI_ZOOMIN || id == MI_ZOOMOUT) { if (page_on(t)) page_zoom(t, id == MI_ZOOMIN ? 1 : -1); }
    else if (id == MI_SETTINGS)  tab_navigate(t, "about:settings", 1);
    else if (id == MI_COPYURL && OpenClipboard(g_hwnd))
    {
        EmptyClipboard(); SetClipboardData(CF_TEXT, (HANDLE)t->url); CloseClipboard();
        s_copy(t->status, "Copied page address", sizeof(t->status));
    }
}

static void bookmark_toggle(TAB_STATE* t)
{
    int idx = bm_find(t->url);
    if (idx >= 0)
    {
        for (int k = idx; k < g_bookmarkCount - 1; k++) g_bookmarks[k] = g_bookmarks[k + 1];
        g_bookmarkCount--;
        s_copy(t->status, "Removed bookmark", sizeof(t->status));
    }
    else if (g_bookmarkCount >= MAX_BOOKMARKS) s_copy(t->status, "Bookmark list is full", sizeof(t->status));
    else { bm_add_entry(t->title, t->url); s_copy(t->status, "Saved bookmark (C:/bookmarks.txt)", sizeof(t->status)); }
    bm_save_disk();
}

/* Ctrl shortcuts of this file. Returns 1 when the key was used. */
static int modern_ctrl_key(TAB_STATE* t, int vk, int shift)
{
    if (vk == 'T' && shift)      reopen_closed_tab();
    else if (vk == 'N' && shift) open_new_tab_ex("about:home", 1);
    else if (vk == 'K')          menu_command(MI_DUP);
    else if (vk == 'B')          menu_command(MI_BOOKMARKS);
    else if (vk == 'H')          menu_command(MI_HISTORY);
    else if (vk == 'Y')          menu_command(MI_DOWNLOADS);
    else if (vk == 'D')          bookmark_toggle(t);
    else if (vk == 'E')          page_toggle(t);
    else if (vk == 'R')          { char u[MAX_URL]; s_copy(u, t->url, sizeof(u)); tab_navigate(t, u, 0); }
    else if (vk == 0x09)         tab_activate((g_activeTab + (shift ? g_tabCount - 1 : 1)) % g_tabCount);
    else if (vk >= '1' && vk <= '8') tab_activate(vk - '1');
    else if (vk == '9')          tab_activate(g_tabCount - 1);
    else return 0;
    return 1;
}

#endif /* __BROWSER_MODERN_H__ */
