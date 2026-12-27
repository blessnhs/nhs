/*
 * web_youtube.h - YouTube the way Chrome shows it: gets the data, lets web_yt_page.h make the page,
 * draws the player over it and loads more videos and comments while the page scrolls.
 * Included by webbrowser.c behind web_view.h. The older line view of YouTube stays for Ctrl+E.
 */
#ifndef WEB_YOUTUBE_H
#define WEB_YOUTUBE_H

#define YT_MORE_KIND  903           /* requests for the next part of a list */
#define YT_LANG       "Accept-Language: ko-KR,ko;q=0.9,en-US;q=0.8,en;q=0.7\r\n"
#define YT_STRIP      64            /* height of the controls at the lower edge of the video */
#define YT_STRIP_SH   116           /* the same for a Short: with its title */
enum { YT_ADD, YT_SWAP, YT_COM, YT_COM_ADD };

static void sh_go(TAB_STATE* t, int dir);
static void paint_video_only(void);
static void yt_theme(TAB_STATE* t);

static DWORD g_ytMove = 0;          /* last movement of the mouse over the video */
static int   g_ytFull = 0;          /* the video fills the whole view */
static char  g_ytTitle8[400], g_ytCh8[120];      /* UTF-8, for the picture of a Short */
static char  g_ytNext[320];         /* first suggestion next to the video */

static void yt_say(TAB_STATE* t, const char* utf8) { jg_utf8_to_euckr_copy(utf8, (unsigned)strlen(utf8), t->status, (int)sizeof(t->status)); }
static int yt_node(TAB_STATE* t, const char* id) { return t->page ? wl_dom(t->page, 34, 0, 0, id, 0, 0) : 0; }
static int yt_is_page(const TAB_STATE* t) { return t && t->ytPage && page_on(t); }

/* The class of a node gets or loses a word; returns 1 if it has it now. on: -1 the other way round */
static int yt_class(TAB_STATE* t, int node, const char* word, int on)
{
    char* v = 0; char out[200]; int o = 0, had = 0, n = (int)strlen(word);
    if (!node) return 0;
    wl_dom(t->page, 15, node, 0, "class", 0, &v);
    out[0] = '\0';
    for (char* s = v; s && *s; )
    {
        int k = 0;
        while (*s == ' ') s++;
        while (s[k] && s[k] != ' ') k++;
        if (k == n && memcmp(s, word, (size_t)n) == 0) had = 1;
        else if (k && o + k + 2 < (int)sizeof(out)) { if (o) out[o++] = ' '; memcpy(out + o, s, (size_t)k); o += k; out[o] = '\0'; }
        s += k;
    }
    if (v) free(v);
    if (on < 0) on = !had;
    if (on && o + n + 2 < (int)sizeof(out)) snprintf(out + o, sizeof(out) - (size_t)o, "%s%s", o ? " " : "", word);
    if (on != had) wl_dom(t->page, 16, node, 0, "class", out, 0);
    return on;
}

/* ---- Getting pages ---- */
static HTTP_RESP* yt_get(TAB_STATE* t, const char* url, DWORD ms)
{
    HTTP_RESP* r = 0;
    if (net_doc(t, url, YT_LANG, ms, &r) && r && r->body && r->bodyLen > 1000) return r;
    page_doc_free(r);
    r = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!r) return 0;
    if (http_fetch_ex(url, 0, 0, 0, YT_LANG, r, ms) && r->body) return r;
    page_doc_free(r);
    return 0;
}
static int yt_webIn = -1;           /* what YouTube itself says: 1 signed in, 0 not, -1 not asked yet */
static void yt_who(void);
static int yt_parse(JDOC* d, const HTTP_RESP* r)
{
    int n = 0, ok; const char* j = 0;
    memset(d, 0, sizeof(*d));
    if (!r || !r->body) return 0;
    if (r->body[0] == '{') { j = (const char*)r->body; n = (int)r->bodyLen; }
    else j = yt_data((const char*)r->body, (int)r->bodyLen, &n);
    ok = j && jd_parse(d, j, n);
    if (ok && r->body[0] != '{')
    {
        const char* in = strstr((const char*)r->body, "\"LOGGED_IN\":"); int k = jd_at(d, 0, "topbar");
        if (in) yt_webIn = in[12] == 't';
        yt_myPic[0] = '\0';
        if (yt_webIn == 1 && k >= 0 && (k = jd_find(d, k, "avatar")) >= 0 && (k = jd_find(d, k, "url")) >= 0) jd_text(d, k, yt_myPic, sizeof(yt_myPic));
        if (!s_istarts(yt_myPic, "https://")) yt_myPic[0] = '\0';
        yt_who();
    }
    return ok;
}
static void yt_begin(void)
{
    yt_dark = g_darkMode;
    yt_who();
}
static void yt_who(void)
{
    yt_me[0] = '\0';
    /* A session that Google has ended is no session: the page shows its sign-in button again */
    if (g_auth && (g_auth->oauthSignedIn || (g_auth->cookieSignedIn && yt_webIn != 0)))
    {
        const char* n = g_auth->userName[0] ? g_auth->userName : g_auth->userEmail; int k = 1;
        if ((unsigned char)n[0] >= 0x80) while (k < 4 && ((unsigned char)n[k] & 0xC0) == 0x80) k++;
        if (n[0] && (unsigned char)n[0] >= 0x20) { memcpy(yt_me, n, (size_t)k); yt_me[k] = '\0'; } else s_copy(yt_me, "G", sizeof(yt_me));
    }
}

/* Shows the finished page */
static int yt_open(TAB_STATE* t, YTP* p, const char* url, const char* title8, const HTTP_RESP* r)
{
    if (p->b.len < 100) return 0;
    t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
    tab_free_images(t);
    if (t->video) wv_close(t->video);
    if (t->js) js_reset(t->js);
    t->isNaverPortal = t->isWebtoonPortal = t->isModernPage = 0;
    t->jsConsoleOpen = 0; t->scrollY = 0; g_ytFull = 0;
    if (url != t->url) s_copy(t->url, url, MAX_URL);
    jg_utf8_to_euckr_copy(title8, (unsigned)strlen(title8), t->title, MAX_TITLE);
    if (t->rawBody) free(t->rawBody);
    t->rawBody = (BYTE*)p->b.p; t->rawLen = (DWORD)p->b.len; p->b.p = 0;
    s_copy(t->contentType, "text/html (built-in)", sizeof(t->contentType));
    if (r)
    {
        t->httpStatus = r->statusCode; t->tlsVer = r->tlsVer;
        s_copy(t->tlsInfo, r->tlsInfo, sizeof(t->tlsInfo)); s_copy(t->headers, r->headers, sizeof(t->headers));
    }
    page_open(t);
    if (!t->page) return 0;
    t->ytPage = 1; t->ytTick = 0;
    snprintf(t->status, sizeof(t->status), "%s | %s", t->tlsInfo[0] ? t->tlsInfo : "HTTPS", t->title);
    if (t == g_tabs[g_activeTab]) { sync_url_bar_from_active(); paint_all(); }
    return 1;
}
/* The videos of a page follow each other when one of its Shorts is played */
static void yt_shorts_list(const HTTP_RESP* r)
{
    YT_VIDEO_ITEM* sh = (YT_VIDEO_ITEM*)calloc(48, sizeof(YT_VIDEO_ITEM));
    int n = sh && r && r->body ? parse_youtube_shorts((const char*)r->body, r->bodyLen, sh, 0, 48) : 0;
    if (n > 0) sh_set(sh, n);
    if (sh) free(sh);
}

static int yt_search_page(TAB_STATE* t, const char* query, const char* url)
{
    YTP p; HTTP_RESP* r; int ok = 0; char q8[400];
    if (!g_engineOn) return 0;
    r = yt_get(t, url, 12000);
    if (r && ytp_init(&p))
    {
        if (yt_parse(&p.d, r))
        {
            const unsigned char* s = (const unsigned char*)query; int u8 = 1;     /* typed text is two-byte Korean, an address has UTF-8 */
            for (; *s; s++) if (*s >= 0x80) { int k = *s >= 0xF0 ? 3 : *s >= 0xE0 ? 2 : *s >= 0xC2 && *s < 0xE0 ? 1 : 9; while (k > 0 && k < 9 && (s[1] & 0xC0) == 0x80) { s++; k--; } if (k) { u8 = 0; break; } }
            if (u8) s_copy(q8, query, sizeof(q8)); else jg_euckr_to_utf8_copy(query, (unsigned)strlen(query), q8, sizeof(q8));
            yt_begin();
            yt_page_search(&p, q8);
            yt_shorts_list(r);
            ok = yt_open(t, &p, url, q8, r);
        }
        ytp_free(&p);
    }
    page_doc_free(r);
    return ok;
}

static int yt_home_page(TAB_STATE* t)
{
    /* Used when YouTube has nothing for the start page (nobody is signed in): popular, news, music, entertainment */
    static const char* const topic[4] = {
        "%EC%9D%B8%EA%B8%B0+%EA%B8%89%EC%83%81%EC%8A%B9+%EB%8F%99%EC%98%81%EC%83%81", "%EC%98%A4%EB%8A%98+%EB%89%B4%EC%8A%A4", "%EC%B5%9C%EC%8B%A0+%EC%9D%B8%EA%B8%B0+%EC%9D%8C%EC%95%85", "%EC%98%88%EB%8A%A5+%ED%95%98%EC%9D%B4%EB%9D%BC%EC%9D%B4%ED%8A%B8" };
    char u[4][160]; YTP p; HTTP_RESP *r, *s[4] = {0, 0, 0, 0}; JDOC d[4]; int ok = 0, i;
    if (!g_engineOn) return 0;
    memset(d, 0, sizeof(d));
    net_ahead(t, "https://www.youtube.com/", YT_LANG);
    for (i = 0; i < 4; i++)
    {
        snprintf(u[i], sizeof(u[i]), "https://www.youtube.com/results?search_query=%s", topic[i]);
        if (!yt_me[0] || !g_auth || !g_auth->cookieSignedIn) net_ahead(t, u[i], YT_LANG);
    }
    r = yt_get(t, "https://www.youtube.com/", 12000);
    if (ytp_init(&p))
    {
        yt_begin();
        yt_parse(&p.d, r);
        yt_home_head(&p);
        if (p.d.n) yt_list(&p, jd_at(&p.d, jd_find(&p.d, 0, "richGridRenderer"), "contents"));
        if (p.count < 4)
        {
            for (i = 0; i < 4; i++) if ((s[i] = yt_get(t, u[i], 9000))) { yt_parse(&d[i], s[i]); if (i == 0) yt_shorts_list(s[i]); }
            yt_home_fill(&p, d, 4, 48);
            p.more[0] = '\0';
        }
        if (p.count) { yt_home_end(&p); ok = yt_open(t, &p, "https://www.youtube.com/", "YouTube", r ? r : s[0]); }
        for (i = 0; i < 4; i++) { jd_free(&d[i]); page_doc_free(s[i]); }
        ytp_free(&p);
    }
    page_doc_free(r);
    return ok;
}

/* Channels, playlists, feeds */
static int yt_browse_page(TAB_STATE* t, const char* url)
{
    YTP p; HTTP_RESP* r; int ok = 0; char title[300];
    if (!g_engineOn) return 0;
    r = yt_get(t, url, 12000);
    if (r && ytp_init(&p))
    {
        if (yt_parse(&p.d, r) && jd_at(&p.d, 0, "contents") >= 0)
        {
            if (!yt_at(&p, 0, "metadata.channelMetadataRenderer.title", title, sizeof(title)) && !yt_at(&p, 0, "metadata.playlistMetadataRenderer.title", title, sizeof(title))) s_copy(title, "YouTube", sizeof(title));
            yt_begin();
            yt_page_browse(&p, s_istrstr(url, "/feed/subscriptions") ? 2 : -1);
            yt_shorts_list(r);
            ok = yt_open(t, &p, url, title, r);
        }
        ytp_free(&p);
    }
    page_doc_free(r);
    return ok;
}

/* The page around a video. It is on screen before the video itself is asked for. */
static int yt_video_page(TAB_STATE* t, const char* vid, int q, int isShort)
{
    YTP p; HTTP_RESP* r; int ok = 0, k; char url[120], keep[MAX_URL];
    if (!g_engineOn || !ytp_init(&p)) return 0;
    snprintf(url, sizeof(url), "https://www.youtube.com/%s%s", isShort ? "shorts/" : "watch?v=", vid);
    s_copy(keep, t->url, sizeof(keep));
    r = yt_get(t, url, 9000);
    g_ytTitle8[0] = g_ytCh8[0] = g_ytNext[0] = '\0';
    yt_begin();
    yt_parse(&p.d, r);      /* without the data (YouTube refused): the page has only the player */
    {
        if (isShort)
        {
            if (p.d.n)
            {
                yt_at(&p, jd_find(&p.d, 0, "shortsVideoTitleViewModel"), "text", g_ytTitle8, sizeof(g_ytTitle8));
                yt_at(&p, jd_find(&p.d, 0, "reelChannelBarViewModel"), "channelName", g_ytCh8, sizeof(g_ytCh8));
            }
            yt_page_short(&p, vid, q);
        }
        else
        {
            yt_at(&p, jd_find(&p.d, 0, "videoPrimaryInfoRenderer"), "title", g_ytTitle8, sizeof(g_ytTitle8));
            yt_page_watch(&p, vid, q);
        }
        ok = yt_open(t, &p, keep, g_ytTitle8[0] ? g_ytTitle8 : "YouTube", r);
        if (ok && !isShort && (k = wl_dom(t->page, 23, wl_dom(t->page, 1, 0, 0, 0, 0, 0), 0, ".rl a.th", 0, 0)) > 0)
        {
            char* v = 0;
            if (wl_dom(t->page, 15, k, 0, "href", 0, &v) && v) s_copy(g_ytNext, v, sizeof(g_ytNext));
            if (v) free(v);
        }
    }
    ytp_free(&p);
    page_doc_free(r);
    return ok;
}

/* The page of the video came without data: the title from the player service */
static void yt_title_late(TAB_STATE* t, const char* title)
{
    char u[400];
    if (g_ytTitle8[0]) return;
    jg_euckr_to_utf8_copy(title, (unsigned)strlen(title), u, sizeof(u));
    s_copy(g_ytTitle8, u, sizeof(g_ytTitle8));
    if (yt_node(t, "jgtitle")) wl_dom(t->page, 22, yt_node(t, "jgtitle"), 0, u, 0, 0);
    t->pageNews = 1;
}
/* The black box of the player says that the video cannot be shown, and why */
static void yt_no_video(TAB_STATE* t, const char* why)
{
    SBUF b; char u[600]; int k = yt_node(t, "jgplayer"), in = g_auth && g_auth->cookieSignedIn && yt_webIn != 0;
    if (!k || !sb_init(&b, 3000)) return;
    jg_euckr_to_utf8_copy(why, (unsigned)strlen(why), u, sizeof(u));
    sb_add(&b, "<div style=\"position:absolute;left:24px;right:24px;top:40%;color:#fff;text-align:center;font-size:18px;line-height:26px\">");
    if (g_ytBot)
    {
        /* YouTube asks whether this is a person. Only the account of the user answers that, the browser does not go around it */
        sb_add(&b, in ? "YouTube\xEA\xB0\x80 \xEC\x9D\xB4 \xEA\xB3\x84\xEC\xA0\x95\xEC\x9D\x98 \xEC\x9E\xAC\xEC\x83\x9D\xEC\x9D\x84 \xEA\xB1\xB0\xEC\xA0\x88\xED\x96\x88\xEC\x8A\xB5\xEB\x8B\x88\xEB\x8B\xA4" : "YouTube\xEA\xB0\x80 \xEB\xA1\x9C\xEA\xB7\xB8\xEC\x9D\xB8\xEC\x9D\x84 \xEC\x9A\x94\xEA\xB5\xAC\xED\x95\xA9\xEB\x8B\x88\xEB\x8B\xA4");
        sb_add(&b, "<div style=\"font-size:14px;color:#ccc\">");
        sb_add(&b, in ? "\xEB\xB4\x87\xEC\x9D\xB8\xEC\xA7\x80 \xED\x99\x95\xEC\x9D\xB8\xED\x95\x98\xEB\x8A\x94 \xEC\xA4\x91\xEC\x9E\x85\xEB\x8B\x88\xEB\x8B\xA4. \xEC\x9E\xA0\xEC\x8B\x9C \xEB\x92\xA4 \xEB\x8B\xA4\xEC\x8B\x9C \xEC\x8B\x9C\xEB\x8F\x84\xED\x95\x98\xEA\xB1\xB0\xEB\x82\x98 \xEA\xB3\x84\xEC\xA0\x95\xEC\x9D\x84 \xED\x99\x95\xEC\x9D\xB8\xED\x95\x98\xEC\x84\xB8\xEC\x9A\x94." : "\xEC\x9D\xB4 \xEC\x9D\xB8\xED\x84\xB0\xEB\x84\xB7 \xEC\x97\xB0\xEA\xB2\xB0\xEC\x97\x90\xEC\x84\x9C \xEB\xB4\x87\xEC\x9D\xB4 \xEC\x95\x84\xEB\x8B\x8C\xEC\xA7\x80 \xED\x99\x95\xEC\x9D\xB8\xED\x95\x98\xEB\xA0\xA4\xEB\x8A\x94 \xEA\xB2\x83\xEC\x9E\x85\xEB\x8B\x88\xEB\x8B\xA4. \xEB\xA1\x9C\xEA\xB7\xB8\xEC\x9D\xB8\xED\x95\x9C \xEB\x92\xA4 \xEB\x8B\xA4\xEC\x8B\x9C \xEC\x9E\xAC\xEC\x83\x9D\xED\x95\xB4 \xEB\xB3\xB4\xEC\x84\xB8\xEC\x9A\x94.");
        sb_add(&b, "</div><div style=\"margin:14px 0 10px\"><a href=\"jgyt:");
        sb_add(&b, in ? "login" : "signin");
        sb_add(&b, "\" style=\"display:inline-block;padding:5px 18px;border-radius:18px;background:#fff;color:#0f0f0f;font-size:14px;margin:0 6px\">");
        sb_add(&b, in ? "\xEB\x82\xB4 \xEA\xB3\x84\xEC\xA0\x95" : "\xEB\xA1\x9C\xEA\xB7\xB8\xEC\x9D\xB8");
        sb_add(&b, "</a><a href=\"jgyt:again\" style=\"display:inline-block;padding:5px 18px;border-radius:18px;background:#3f3f3f;color:#fff;font-size:14px;margin:0 6px\">\xEB\x8B\xA4\xEC\x8B\x9C \xEC\x8B\x9C\xEB\x8F\x84</a></div><div style=\"font-size:12px;line-height:18px;color:#888\">");
    }
    else sb_add(&b, "\xEB\x8F\x99\xEC\x98\x81\xEC\x83\x81\xEC\x9D\x84 \xEC\x9E\xAC\xEC\x83\x9D\xED\x95\xA0 \xEC\x88\x98 \xEC\x97\x86\xEC\x8A\xB5\xEB\x8B\x88\xEB\x8B\xA4<div style=\"font-size:13px;color:#aaa\">");
    sb_esc(&b, u);
    sb_add(&b, "</div></div>");
    wl_dom(t->page, 20, k, 0, b.p, 0, 0);
    free(b.p);
    t->pageNews = 1;
}

/* ---- More videos and comments ---- */
static void yt_more_cb(NET_REQ* r, int what)
{
    TAB_STATE* t = r->tab; int how = r->idx & 3, list, tmp, k, n = 0; YTP p;
    if (what != NET_END || !t || !t->page || !t->ytPage || (r->idx >> 2) != (t->pageSerial & 0xFFFFFF)) return;
    if ((k = yt_node(t, how >= YT_COM ? "jgcmore" : "jgmore"))) wl_dom(t->page, 7, k, 0, 0, 0, 0);
    t->pageNews = 1;
    if (!r->ok || !r->resp || !ytp_init(&p)) return;
    if (yt_parse(&p.d, r->resp))
    {
        p.wide = t->ytWide / 10; p.noChannel = t->ytWide % 10;
        if (how == YT_COM) yt_comment_page(&p); else yt_continued(&p);
        yt_more_mark(&p, how >= YT_COM ? "next" : t->ytApi, how >= YT_COM ? "jgcmore" : "jgmore");
        list = yt_node(t, how >= YT_COM ? "jgcom" : "jglist");
        if (list && p.b.len)
        {
            if (how == YT_SWAP) { wl_dom(t->page, 20, list, 0, "", 0, 0); t->scrollY = 0; }
            tmp = wl_dom(t->page, 4, 0, 0, "div", 0, 0);
            if (tmp)
            {
                wl_dom(t->page, 20, tmp, 0, p.b.p, 0, 0);
                while ((k = wl_dom(t->page, 9, tmp, 0, 0, 0, 0)) > 0 && n++ < 2000) wl_dom(t->page, 6, list, k, 0, 0, 0);
            }
        }
    }
    ytp_free(&p);
}
static void yt_more(TAB_STATE* t, int how, const char* api, const char* token)
{
    char url[120]; int cap = (int)strlen(token) + 300; char* body = (char*)malloc((size_t)cap);
    if (!body) return;
    snprintf(url, sizeof(url), "https://www.youtube.com/youtubei/v1/%s?prettyPrint=false", api);
    snprintf(body, (size_t)cap, "{\"context\":{\"client\":{\"clientName\":\"WEB\",\"clientVersion\":\"2.20261222.00.00\",\"hl\":\"ko\",\"gl\":\"KR\"}},\"continuation\":\"%s\"}", token);
    net_start(t, YT_MORE_KIND, (t->pageSerial & 0xFFFFFF) << 2 | how, url, "X-YouTube-Client-Name: 1\r\nX-YouTube-Client-Version: 2.20261222.00.00\r\nOrigin: https://www.youtube.com\r\n" YT_LANG,
              "application/json", body, (int)strlen(body), 0, 12000, yt_more_cb);
    free(body);
}
/* Asks with the token that a node carries; the node loses it. The token goes into JSON: it must be plain. */
static int yt_more_from(TAB_STATE* t, int node, int how)
{
    char *tok = 0, *api = 0, *w = 0; int ok = 0;
    if (!node) return 0;
    wl_dom(t->page, 15, node, 0, "data-t", 0, &tok); wl_dom(t->page, 15, node, 0, "data-api", 0, &api); wl_dom(t->page, 15, node, 0, "data-w", 0, &w);
    if (tok && tok[0])
    {
        ok = 1;
        for (char* s = tok; *s; s++) if ((unsigned char)*s <= ' ' || *s == '"' || *s == '\\' || (unsigned char)*s > 126) ok = 0;
        if (w && how < YT_COM) t->ytWide = atoi(w);
        if (api && how < YT_COM) s_copy(t->ytApi, api, sizeof(t->ytApi));
        if (how != YT_SWAP) wl_dom(t->page, 17, node, 0, "data-t", 0, 0);
        if (ok) yt_more(t, how, api ? api : "next", tok);
    }
    if (tok) free(tok);
    if (api) free(api);
    if (w) free(w);
    return ok;
}
/* Place of a node on the page in pixels */
static int yt_box(TAB_STATE* t, int node, int* x, int* y, int* w, int* h)
{
    char* s = 0; int v[4] = {0, 0, 0, 0}, z = t->pageZoom ? t->pageZoom : 100; const char* q;
    if (!node || !wl_dom(t->page, 32, node, 0, 0, 0, &s) || !s) return 0;
    q = s;
    for (int i = 0; i < 4; i++) { while (*q == ' ') q++; v[i] = atoi(q); while (*q && *q != ' ') q++; }
    free(s);
    *x = v[0] * z / 100; *y = v[1] * z / 100; *w = v[2] * z / 100; *h = v[3] * z / 100;
    return v[2] > 0 && v[3] > 0;
}
static void yt_tick(TAB_STATE* t, DWORD now)
{
    int x, y, w, h, k, low;
    if (!yt_is_page(t) || now - t->ytTick < 250 || wl_dirty(t->page)) return;
    t->ytTick = now;
    if (net_active(t, YT_MORE_KIND) > 0) return;
    low = t->scrollY + (g_rcView.bottom - g_rcView.top);
    if ((k = yt_node(t, "jgmore")) && yt_box(t, k, &x, &y, &w, &h) && y < low + 700 && yt_more_from(t, k, YT_ADD)) return;
    if ((k = yt_node(t, "jgcmore")) && yt_box(t, k, &x, &y, &w, &h) && y < low + 500 && yt_more_from(t, k, YT_COM_ADD)) return;
    if ((k = yt_node(t, "jgdesc")) && yt_box(t, k, &x, &y, &w, &h) && y < low + 400) yt_more_from(t, yt_node(t, "jgcom"), YT_COM);
}

/* ---- The buttons of the page ---- */
static void yt_action(TAB_STATE* t, const char* a)
{
    int k;
    if (s_ieq(a, "menu")) yt_class(t, yt_node(t, "jgbody"), "hs", -1);
    else if (s_ieq(a, "login")) { yt_webIn = -1; tab_navigate(t, yt_me[0] ? "about:account" : GOOGLE_SIGNIN_URL, 1); }
    else if (s_ieq(a, "signin") || s_ieq(a, "again"))      /* in the player: back to this video afterwards */
    {
        char u[700];
        snprintf(u, sizeof(u), "%s%s", a[0] == 's' ? GOOGLE_SIGNIN_URL "watch%253Fv%253D" : "https://www.youtube.com/watch?v=", t->ytVidId);
        yt_webIn = -1;
        tab_navigate(t, u, 1);
    }
    else if (s_ieq(a, "subs")) tab_navigate(t, g_auth && g_auth->oauthSignedIn && !g_auth->cookieSignedIn ? "about:yt-subs" : "https://www.youtube.com/feed/subscriptions", 1);
    else if (s_ieq(a, "set")) { apply_theme(!g_darkMode); g_opt.dark = g_darkMode; opt_save(); yt_theme(t); }
    else if (s_ieq(a, "q")) yt_class(t, yt_node(t, "jgq"), "on", -1);
    else if (s_ieq(a, "desc"))
    {
        k = yt_class(t, yt_node(t, "jgdesc"), "on", -1);
        wl_dom(t->page, 22, yt_node(t, "jgmo"), 0, k ? "\xEA\xB0\x84\xEB\x9E\xB5\xED\x9E\x88" : "...\xEB\x8D\x94\xEB\xB3\xB4\xEA\xB8\xB0", 0, 0);
    }
    else if (s_ieq(a, "next") || s_ieq(a, "prev")) sh_go(t, a[0] == 'n' ? 1 : -1);
    else if (s_ieq(a, "share"))
    {
        char u[80]; snprintf(u, sizeof(u), "https://youtu.be/%s", t->ytVidId);
        clip_put(t, u);
        yt_say(t, "\xEB\xA7\x81\xED\x81\xAC\xEB\xA5\xBC \xEB\xB3\xB5\xEC\x82\xAC\xED\x96\x88\xEC\x8A\xB5\xEB\x8B\x88\xEB\x8B\xA4");
    }
    else if (s_istarts(a, "chip"))
    {
        char id[24]; int me;
        snprintf(id, sizeof(id), "jgc%d", atoi(a + 4)); me = yt_node(t, id);
        net_cancel(t, YT_MORE_KIND);
        if (!yt_more_from(t, me, YT_SWAP)) { if (!yt_class(t, me, "on", 1)) return; tab_navigate(t, t->url, 0); return; }
        for (int i = 0; i < 14; i++) { snprintf(id, sizeof(id), "jgc%d", i); yt_class(t, yt_node(t, id), "on", yt_node(t, id) == me); }
    }
    else yt_say(t, "JG OS \xEB\xB8\x8C\xEB\x9D\xBC\xEC\x9A\xB0\xEC\xA0\x80\xEC\x97\x90\xEC\x84\x9C\xEB\x8A\x94 \xEC\x95\x84\xEC\xA7\x81 \xEC\xA7\x80\xEC\x9B\x90\xED\x95\x98\xEC\xA7\x80 \xEC\x95\x8A\xEB\x8A\x94 \xEA\xB8\xB0\xEB\x8A\xA5\xEC\x9E\x85\xEB\x8B\x88\xEB\x8B\xA4");
}
static void yt_theme(TAB_STATE* t) { if (t && t->ytPage && t->page) yt_class(t, yt_node(t, "jgbody"), "dk", g_darkMode); }

/* ---- The player ---- */
static int yt_controls_on(const TAB_STATE* t) { return !wv_is_playing(t->video) || GetTickCount() - g_ytMove < 3000U; }

static void yt_no_rects(void)
{
    set_rc(&g_rcVidBox, 0, 0, 0, 0); set_rc(&g_rcVidCanvas, 0, 0, 0, 0); set_rc(&g_rcVidCanvasFull, 0, 0, 0, 0);
    set_rc(&g_rcVidBar, 0, 0, 0, 0); set_rc(&g_rcVidPlay, 0, 0, 0, 0); set_rc(&g_rcVidBack, 0, 0, 0, 0); set_rc(&g_rcVidFwd, 0, 0, 0, 0);
    set_rc(&g_rcVidStop, 0, 0, 0, 0); set_rc(&g_rcVidMute, 0, 0, 0, 0); set_rc(&g_rcVidSpeed, 0, 0, 0, 0);
}

/* Picture of the controls (premultiplied, w x h), kept until something on it changes */
static const unsigned* yt_strip(TAB_STATE* t, int w, int h, int isShort)
{
    static char key[700], now[700]; static unsigned* px = 0; static SBUF b; int pw = 0, ph = 0;
    unsigned pos = wv_pos_ms(t->video), dur = wv_duration_ms(t->video), ahead = 0, kbps = 0; char n[420], tm[60];
    int play = wv_is_playing(t->video), mute = wv_is_muted(t->video), l = isShort ? 0 : 12, len = w - 2 * l, at, buf, y = isShort ? h - 4 : 6;
    wv_get_net(t->video, &ahead, &kbps);
    at = dur ? (int)((QWORD)len * pos / dur) : 0; if (at > len) at = len;
    buf = dur ? (int)((QWORD)len * (pos + ahead) / dur) : 0; if (buf > len) buf = len;
    pos /= 1000; dur /= 1000;
    if (dur >= 3600) snprintf(tm, sizeof(tm), "%u:%02u:%02u / %u:%02u:%02u", pos / 3600, pos / 60 % 60, pos % 60, dur / 3600, dur / 60 % 60, dur % 60);
    else snprintf(tm, sizeof(tm), "%u:%02u / %u:%02u", pos / 60, pos % 60, dur / 60, dur % 60);
    snprintf(now, sizeof(now), "%d %d %d %d %d %d %d %s %s %s", w, h, play, mute, at, buf / 4, g_ytFull * 2 + isShort, tm, t->ytVidId, isShort ? g_ytTitle8 : "");
    if (px && strcmp(key, now) == 0) return px;
    if (!b.p && !sb_init(&b, 12000)) return 0;
    b.len = 0; b.p[0] = '\0';
    snprintf(n, sizeof(n), "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%d\" height=\"%d\" viewBox=\"0 0 %d %d\"><defs><linearGradient id=\"g\" x1=\"0\" y1=\"0\" x2=\"0\" y2=\"1\"><stop offset=\"0\" stop-color=\"#000\" stop-opacity=\"0\"/><stop offset=\"1\" stop-color=\"#000\" stop-opacity=\".75\"/></linearGradient></defs><rect width=\"%d\" height=\"%d\" fill=\"url(#g)\"/>", w, h, w, h, w, h);
    sb_add(&b, n);
    snprintf(n, sizeof(n), "<rect x=\"%d\" y=\"%d\" width=\"%d\" height=\"4\" fill=\"#fff\" fill-opacity=\".25\"/><rect x=\"%d\" y=\"%d\" width=\"%d\" height=\"4\" fill=\"#fff\" fill-opacity=\".35\"/><rect x=\"%d\" y=\"%d\" width=\"%d\" height=\"4\" fill=\"#f03\"/>", l, y, len, l, y, buf, l, y, at);
    sb_add(&b, n);
    if (isShort)
    {
        char a[420]; int o = 0, cells = 0, max = (w - 32) / 8;
        for (const char* s = g_ytTitle8; *s && o < 400; )       /* one line */
        {
            int k = (unsigned char)*s >= 0xF0 ? 4 : (unsigned char)*s >= 0xE0 ? 3 : (unsigned char)*s >= 0xC0 ? 2 : 1;
            cells += k > 1 ? 2 : 1;
            if (cells > max) { memcpy(a + o, "...", 3); o += 3; break; }
            while (k-- && *s) a[o++] = *s++;
        }
        a[o] = '\0';
        sb_add(&b, "<g font-family=\"Roboto\" fill=\"#fff\" font-size=\"15\">");
        snprintf(n, sizeof(n), "<text x=\"16\" y=\"%d\" font-weight=\"700\">", h - 52); sb_add(&b, n); sb_esc(&b, g_ytCh8);
        snprintf(n, sizeof(n), "</text><text x=\"16\" y=\"%d\">", h - 24); sb_add(&b, n); sb_esc(&b, a); sb_add(&b, "</text></g>");
    }
    else
    {
        snprintf(n, sizeof(n), "<circle cx=\"%d\" cy=\"8\" r=\"6\" fill=\"#f03\"/><g fill=\"#fff\">", l + at); sb_add(&b, n);
        sb_add(&b, play ? "<path d=\"M24 28h5v18h-5zM34 28h5v18h-5z\"/>" : "<path d=\"M24 27v20l16-10z\"/>");
        sb_add(&b, "<path d=\"M66 28v18l12-9zM79 28h3v18h-3z\"/><path d=\"M108 33h5l7-6v20l-7-6h-5z\"/>");
        sb_add(&b, mute ? "<path d=\"M124 32l9 10M133 32l-9 10\" stroke=\"#fff\" stroke-width=\"2\"/>" : "<path d=\"M124 32a6 6 0 0 1 0 10M127 28.500a10.500 10.500 0 0 1 0 17\" fill=\"none\" stroke=\"#fff\" stroke-width=\"2\"/>");
        snprintf(n, sizeof(n), "<text x=\"150\" y=\"42\" font-family=\"Roboto\" font-size=\"14\">%s</text>", tm); sb_add(&b, n);
        snprintf(n, sizeof(n), "<g fill=\"none\" stroke=\"#fff\" stroke-width=\"2\"><path d=\"M%d 31h11M%d 31h4M%d 43h4M%d 43h11\"/><circle cx=\"%d\" cy=\"31\" r=\"2.500\"/><circle cx=\"%d\" cy=\"43\" r=\"2.500\"/>", w - 92, w - 76, w - 92, w - 83, w - 78, w - 86); sb_add(&b, n);
        if (g_ytFull) snprintf(n, sizeof(n), "<path d=\"M%d 28v5h-6M%d 28v5h6M%d 46v-5h-6M%d 46v-5h6\"/></g></g>", w - 38, w - 28, w - 38, w - 28);
        else snprintf(n, sizeof(n), "<path d=\"M%d 34v-6h6M%d 34v-6h-6M%d 40v6h6M%d 40v6h-6\"/></g></g>", w - 42, w - 24, w - 42, w - 24);
        sb_add(&b, n);
    }
    sb_add(&b, "</svg>");
    if (px) free(px);
    px = wl_svg_image(b.p, b.len, &pw, &ph);
    if (px && (pw != w || ph != h)) { free(px); px = 0; }
    if (px) s_copy(key, now, sizeof(key));
    return px;
}

/* Draws the video where the page has its box, with the controls over its lower edge */
static void yt_player_paint(HDC dc, TAB_STATE* t)
{
    static unsigned* row = 0; static int rowCap = 0;
    int x, y, w, h, z = t->pageZoom ? t->pageZoom : 100, fw = 0, fh = 0, top = g_rcView.top + 1, bot = g_rcView.bottom - 1, isShort = yt_is_short(t);
    const unsigned char* bgra;
    yt_no_rects();
    g_vidRectValid = 0;
    if (!t->video || wv_mode(t->video) == WV_MODE_NONE || g_ctxOpen) return;      /* the page's own picture stays visible */
    if (g_ytFull) { x = g_rcView.left + 1; y = top; w = g_rcView.right - g_rcView.left - 2; h = bot - top; }
    else
    {
        if (!yt_box(t, yt_node(t, "jgplayer"), &x, &y, &w, &h)) return;
        x += g_rcView.left + 1; y += top - t->scrollY;
        top += 56 * z / 100;        /* the head of the page lies over it */
    }
    if (w < 60 || h < 60) return;
    int v1 = y < top ? top : y, v2 = y + h > bot ? bot : y + h, vis = x >= g_rcView.left && x + w <= g_rcView.right;
    if (v2 - v1 < 4 || !vis) return;
    set_rc(&g_rcVidBox, x, v1, x + w, v2); set_rc(&g_rcVidCanvas, x, v1, x + w, v2); set_rc(&g_rcVidCanvasFull, x, y, x + w, y + h);
    g_vidRectValid = 1;
    bgra = wv_frame_bgra(t->video, &fw, &fh);
    if (!bgra || fw < 2 || fh < 2) return;
    int dw = w, dh = fh * w / fw, sh = isShort ? YT_STRIP_SH : YT_STRIP, on, sy;
    if (dh > h || (isShort && fh > fw && dh < h)) { dh = h; dw = fw * h / fh; if (dw > w) { dw = w; } }
    if (dh > h - 4 && dh < h + 4) dh = h;
    if (dw > w - 4 && dw < w + 4) dw = w;
    int dx = x + (w - dw) / 2, dy = y + (h - dh) / 2;
    if (sh > h / 2) sh = h / 2;
    on = isShort || yt_controls_on(t);
    sy = on ? y + h - sh : y + h;               /* from here on: with controls */
    int e = sy < v2 ? sy : v2, a = dy > v1 ? dy : v1, c = dy + dh < e ? dy + dh : e;
    if (e > v1)
    {
        if (a > v1) fill_box(dc, x, v1, x + w, a < e ? a : e, RGB_W32(0, 0, 0));
        if (c < e && c > v1) fill_box(dc, x, c, x + w, e, RGB_W32(0, 0, 0));
        if (dx > x) { fill_box(dc, x, v1, dx, e, RGB_W32(0, 0, 0)); fill_box(dc, dx + dw, v1, x + w, e, RGB_W32(0, 0, 0)); }
    }
    BITMAPINFO bi; memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    if (c > a)
    {
        int s1 = (a - dy) * fh / dh, sn = (c - a) * fh / dh;
        if (sn < 1) sn = 1;
        if (s1 + sn > fh) sn = fh - s1;
        bi.bmiHeader.biWidth = fw; bi.bmiHeader.biHeight = -fh;
        StretchDIBits(dc, dx, a, dw, c - a, 0, s1, fw, sn, bgra, &bi, 0, SRCCOPY);
    }
    if (on && v2 > sy)
    {
        const unsigned* o = yt_strip(t, w, sh, isShort); int r1 = sy > v1 ? sy : v1, rows = v2 - r1;
        if (rowCap < w * sh) { if (row) free(row); row = (unsigned*)malloc((size_t)w * (size_t)sh * 4); rowCap = row ? w * sh : 0; }
        if (row && rows > 0)
        {
            for (int j = 0; j < rows; j++)
            {
                int py = r1 + j, fy = py - dy; unsigned* d = row + j * w; const unsigned* q = o ? o + (py - sy) * w : 0;
                const unsigned* f = fy >= 0 && fy < dh ? (const unsigned*)bgra + (fy * fh / dh) * fw : 0;
                for (int i = 0; i < w; i++)
                {
                    int fx = i + x - dx; unsigned u = f && fx >= 0 && fx < dw ? f[fx * fw / dw] : 0, m = q ? q[i] : 0, k = 255 - (m >> 24);
                    if (k == 255) { d[i] = u; continue; }
                    d[i] = m + ((((u & 0xFF00FF) * k + 0x800080) >> 8 & 0xFF00FF) | (((u >> 8 & 0xFF) * k + 0x80) & 0xFF00));
                }
            }
            bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -rows;
            StretchDIBits(dc, x, r1, w, rows, 0, 0, w, rows, row, &bi, 0, SRCCOPY);
        }
        if (!isShort)
        {
            set_rc(&g_rcVidBar, x + 12, sy, x + w - 12, sy + 20);
            set_rc(&g_rcVidPlay, x + 12, sy + 20, x + 52, y + h); set_rc(&g_rcVidFwd, x + 54, sy + 20, x + 94, y + h); set_rc(&g_rcVidMute, x + 98, sy + 20, x + 142, y + h);
            set_rc(&g_rcVidSpeed, x + w - 100, sy + 20, x + w - 56, y + h); set_rc(&g_rcVidStop, x + w - 52, sy + 20, x + w, y + h);
        }
    }
    if (!g_ytFull)      /* round corners in the color of the page */
    {
        static const unsigned char in[12] = { 9, 6, 5, 4, 3, 2, 2, 1, 1, 0, 0, 0 }; DWORD bg = g_darkMode ? RGB_W32(15, 15, 15) : RGB_W32(255, 255, 255);
        for (int j = 0; j < 9; j++)
        {
            if (y + j >= v1 && y + j < v2) { fill_box(dc, x, y + j, x + in[j], y + j + 1, bg); fill_box(dc, x + w - in[j], y + j, x + w, y + j + 1, bg); }
            if (y + h - 1 - j >= v1 && y + h - 1 - j < v2) { fill_box(dc, x, y + h - 1 - j, x + in[j], y + h - j, bg); fill_box(dc, x + w - in[j], y + h - 1 - j, x + w, y + h - j, bg); }
        }
    }
}

static void yt_full(int on) { g_ytFull = on; g_ytMove = GetTickCount(); }

/* A click on the video or its controls; 0: it was somewhere else */
static int yt_player_click(TAB_STATE* t, int mx, int my)
{
    DWORD now = GetTickCount();
    if (!yt_is_page(t) || !g_vidRectValid || !pt_in(&g_rcVidCanvas, mx, my)) return 0;
    g_ytMove = now; g_focus = FOC_NONE;
    wl_focus_clear(t->page);
    if (pt_in(&g_rcVidBar, mx, my))
    {
        int bw = g_rcVidBar.right - g_rcVidBar.left; unsigned dur = wv_duration_ms(t->video);
        if (bw > 0 && dur) wv_seek_ms(t->video, (unsigned)((QWORD)(mx - g_rcVidBar.left) * dur / (QWORD)bw), now);
    }
    else if (pt_in(&g_rcVidFwd, mx, my)) { if (g_ytNext[0]) { char u[MAX_URL]; page_resolve(t, g_ytNext, u, sizeof(u)); tab_navigate(t, u, 1); } }
    else if (pt_in(&g_rcVidMute, mx, my)) wv_toggle_mute(t->video);
    else if (pt_in(&g_rcVidSpeed, mx, my)) { yt_full(0); if (yt_class(t, yt_node(t, "jgq"), "on", -1)) { int x, y, w, h, vh = g_rcView.bottom - g_rcView.top; page_fresh(t); if (yt_box(t, yt_node(t, "jgq"), &x, &y, &w, &h) && y + h > t->scrollY + vh) t->scrollY = y + h - vh + 12; } }
    else if (pt_in(&g_rcVidStop, mx, my)) yt_full(!g_ytFull);
    else wv_toggle_play(t->video, now);
    return 1;
}
/* The mouse moves: 1 if it is over the video */
static int yt_player_move(TAB_STATE* t, int mx, int my)
{
    int was;
    if (!yt_is_page(t) || !g_vidRectValid || g_pageDrag || !pt_in(&g_rcVidCanvas, mx, my)) return 0;
    was = yt_controls_on(t); g_ytMove = GetTickCount();
    if (!was) paint_video_only();
    return 1;
}
static int yt_player_key(TAB_STATE* t, int vk)
{
    DWORD now = GetTickCount();
    if (!yt_is_page(t) || g_focus == FOC_URL || g_focus == FOC_PAGE || g_focus == FOC_FIND || g_focus == FOC_JS) return 0;
    if (yt_is_short(t) && (vk == VK_UP || vk == VK_DOWN)) { if (now - g_shTick > 300U) sh_go(t, vk == VK_UP ? -1 : 1); return 1; }
    if (!t->video || wv_mode(t->video) == WV_MODE_NONE) return 0;
    if (vk == 0x20 || vk == 'K') wv_toggle_play(t->video, now);
    else if (vk == 0x25 || vk == 'J') wv_seek_rel(t->video, vk == 'J' ? -10000 : -5000, now);
    else if (vk == 0x27 || vk == 'L') wv_seek_rel(t->video, vk == 'L' ? 10000 : 5000, now);
    else if (vk == 'M') wv_toggle_mute(t->video);
    else if (vk == 'F' && !yt_is_short(t)) yt_full(!g_ytFull);
    else if (vk == VK_ESCAPE && g_ytFull) yt_full(0);
    else return 0;
    g_ytMove = now;
    return 1;
}
#endif
