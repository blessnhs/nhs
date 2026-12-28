/*
 * web_view.h - connects the page engine (web_layout.c) to webbrowser.c: page set-up, scripts,
 * mouse, keyboard, selection, zoom and the menu of the right mouse button.
 *
 * Pages from the web are shown by the engine, and their scripts work on its nodes (js_dom.h).
 * The older line view stays available (Ctrl+E or the menu).
 * Included by webbrowser.c after the drawing helpers (single translation unit).
 */
#ifndef __WEB_VIEW_H__
#define __WEB_VIEW_H__

#define PAGE_IMG_STEP   4096            /* image numbers of a page (MAXIMG) stay below this */
#define PAGE_IMG_KIND   1000            /* + page number: images of a page that is gone are dropped */
#define PAGE_CSS_BUDGET 8000            /* ms for all style sheets of a page */

static int    g_engineOn = 1;
static DWORD* g_pageBuf = 0;
static int    g_pageBufW = 0, g_pageBufH = 0;
static char   g_pageHover[MAX_URL];
static int    g_pageDrag = 0;           /* 1: button is down, 2: text is being selected */
static int    g_pageDownX, g_pageDownY;
static DWORD  g_pageDownTick = 0;
static int    g_pageWord = 0;           /* a double click selected a word */
static int    g_pageOver = 0;           /* node under the mouse, for scripts */
static int    g_pageEat = 0;            /* a script used the key: its character is dropped */
static int    g_pageEdited = 0;         /* node of a text control that was typed into */
static int    g_ctxOpen = 0;

static void js_net_forget(TAB_STATE* t);
#define NET_JS_KIND   901               /* requests of scripts */
#define NET_FONT_KIND 902

static int page_on(const TAB_STATE* t)
{
    return t && t->page && g_engineOn && !t->viewSource && (!g_readerMode || t->ytPage) && !t->isNaverPortal && !t->isWebtoonPortal && !t->isModernPage &&
           (t->ytPage || !(t->video && wv_mode(t->video) != WV_MODE_NONE));
}

static void page_drop(TAB_STATE* t)
{
    if (t->ytPage) { t->ytPage = 0; if (t->video) wv_close(t->video); }
    if (!t->page) return;
    WL_PAGE* p = t->page; int scripts = js_has_page(t->js);
    par_cancel_tab_kind(t, PAGE_IMG_KIND + (t->pageSerial & 0xFFFF));
    net_cancel(t, NET_JS_KIND); net_cancel(t, NET_FONT_KIND); net_cancel(t, 903 /* YT_MORE_KIND */);
    js_net_forget(t);
    t->page = 0;
    if (scripts) js_reset(t->js);               /* they hold the canvases and node numbers of this page */
    for (int i = 0; i < PAGE_CANVASES; i++)
        if (t->pageCv[i].cv) { web_canvas_destroy(t->pageCv[i].cv); t->pageCv[i].cv = 0; t->pageCv[i].node = 0; }
    wl_destroy(p);
    g_pageHover[0] = '\0';
    g_pageDrag = 0; g_pageOver = 0; g_ctxOpen = 0;
    if (g_focus == FOC_PAGE) g_focus = FOC_NONE;
}

static void page_resolve(TAB_STATE* t, const char* href, char* out, int cap)
{
    char base[MAX_URL];
    if (wl_base(t->page)[0]) resolve_rel_url(t->url, wl_base(t->page), base, sizeof(base));
    else s_copy(base, t->url, sizeof(base));
    resolve_rel_url(base, href, out, cap);
}

/* Fetches the style sheets that have not been asked for yet */
static char* page_file(const char* url, int* len);
static void page_nav(TAB_STATE* t, const char* url);
static void clip_put(TAB_STATE* t, const char* text);
static void page_sheets(TAB_STATE* t, DWORD budget);
static WL_PAGE* page_part(TAB_STATE* t, int frame, const char** base, int** sheet);
static void part_resolve(TAB_STATE* t, int frame, const char* href, char* out, int cap);
#define PAGE_FROM (MAX_URL + 700)           /* room for the headers of req_from */
static int  page_script_wanted(const char* type);
static void page_doc_free(HTTP_RESP* r) { if (r) { if (r->body) free(r->body); free(r); } }
static void part_sheets(TAB_STATE* t, int frame, DWORD budget)
{
    char href[MAX_URL], url[MAX_URL]; DWORD start = GetTickCount(); const char* base; int* at; WL_PAGE* p = page_part(t, frame, &base, &at);
    if (!p) return;
    for (; wl_sheet_url(p, *at, href, sizeof(href)); ++*at)
    {
        if (!href[0]) continue;         /* inside the page */
        DWORD used = GetTickCount() - start;
        if (used >= budget) break;
        part_resolve(t, frame, href, url, sizeof(url));
        if (s_istarts(url, "file://") && s_istarts(t->url, "file://")) { int n = 0; char* f = page_file(url, &n); if (f) { wl_sheet_set(p, *at, f, (unsigned)n); free(f); } continue; }
        if (!s_istarts(url, "http") || net_is_blocked(url)) continue;
        HTTP_RESP* r = 0; DWORD left = budget - used;
        char from[PAGE_FROM]; req_from(t->url, url, 's', "GET", 0, from, sizeof(from));
        if (net_doc(t, url, from, left < 4000 ? left : 4000, &r) && r->body && r->statusCode == 200) wl_sheet_set(p, *at, (const char*)r->body, r->bodyLen);
        page_doc_free(r);
        if (!t->page) return;
    }
}

/* Asks for a script or style sheet that will be needed soon */
static void page_ahead(TAB_STATE* t, const char* href, int origin)
{
    char url[MAX_URL], from[PAGE_FROM];
    if (!href || !href[0]) return;
    page_resolve(t, href, url, sizeof(url));
    if (!s_istarts(url, "http")) return;
    req_from(t->url, url, 's', "GET", origin, from, sizeof(from));
    net_ahead(t, url, from);
}
/* Everything the page starts with is on its way at the same time */
static void page_ahead_all(TAB_STATE* t)
{
    char href[MAX_URL]; const char *src, *type, *code; char* list = 0;
    for (int i = 0; i < 60 && wl_sheet_url(t->page, i, href, sizeof(href)); i++) if (href[0]) page_ahead(t, href, 0);
    for (int i = 0, h; i < 60 && (h = wl_script(t->page, i, &src, &type, &code)); i++)
        if (src && page_script_wanted(type)) { s_copy(href, src, sizeof(href)); page_ahead(t, href, s_ieq(type, "module")); }
    if (wl_dom(t->page, 24, wl_dom(t->page, 1, 0, 0, 0, 0, 0), 0, "link[rel=modulepreload],link[rel=preload][as=script],link[rel=preload][as=style]", 0, &list) && list)
        for (char* q = list; *q; )
        {
            int h = atoi(q); char* v = 0;
            if (h > 0 && wl_dom(t->page, 15, h, 0, "href", 0, &v) && v) page_ahead(t, v, 1);
            if (v) free(v);
            while (*q >= '0' && *q <= '9') q++;
            while (*q && !(*q >= '0' && *q <= '9')) q++;
        }
    if (list) free(list);
    net_step();
}

/* Builds the page from t->rawBody and fetches its style sheets */
static void page_open(TAB_STATE* t)
{
    page_drop(t);
    if (!g_engineOn || t->viewSource || !t->rawBody) return;
    t->page = wl_create((const char*)t->rawBody, t->rawLen, g_darkMode);
    if (!t->page) return;
    t->pageSerial++;
    t->logCount = 0;
    t->pageSheet = 0; t->pageRan = 0; t->pageLastY = 0; t->pageLastW = 0;
    t->pageFrag[0] = '\0';
    const char* frag = strchr(t->url, '#');
    if (frag) s_copy(t->pageFrag, frag + 1, sizeof(t->pageFrag));
    page_ahead_all(t);
    page_sheets(t, PAGE_CSS_BUDGET);
}

static void page_layout(TAB_STATE* t, int w, int h)
{
    for (int i = 0; i < PAGE_CANVASES; i++)
        if (t->pageCv[i].cv) wl_canvas(t->page, t->pageCv[i].node, t->pageCv[i].cv->pixels, t->pageCv[i].cv->w, t->pageCv[i].cv->h);
    wl_zoom(t->page, t->pageZoom ? t->pageZoom : 100);
    t->docHeight = wl_layout(t->page, w, h);
    if (t->pageFrag[0])
    {
        int y = wl_anchor_y(t->page, t->pageFrag);
        if (y >= 0) t->scrollY = y;
        t->pageFrag[0] = '\0';
    }
}

static void page_paint(HDC dc, TAB_STATE* t)
{
    int w = g_rcView.right - g_rcView.left - 2, h = g_rcView.bottom - g_rcView.top - 2;
    if (w < 8 || h < 8) return;
    if (w != g_pageBufW || h != g_pageBufH)
    {
        if (g_pageBuf) free(g_pageBuf);
        g_pageBuf = (DWORD*)malloc((size_t)w * (size_t)h * 4);
        g_pageBufW = g_pageBuf ? w : 0; g_pageBufH = g_pageBuf ? h : 0;
        if (!g_pageBuf) return;
    }
    for (int i = 0; i < PAGE_CANVASES; i++)          /* drawn on since the page was laid out */
        if (t->pageCv[i].cv) wl_canvas(t->page, t->pageCv[i].node, t->pageCv[i].cv->pixels, t->pageCv[i].cv->w, t->pageCv[i].cv->h);
    wl_paint(t->page, g_pageBuf, w, h, w, t->scrollY, g_focus == FOC_PAGE && g_caretBlink);
    BITMAPINFO bi; memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    StretchDIBits(dc, g_rcView.left + 1, g_rcView.top + 1, w, h, 0, 0, w, h, g_pageBuf, &bi, 0, SRCCOPY);
}

static void page_img_done(TAB_STATE* t, int kind, int idx, int ok, int w, int h, BYTE* bgra, const char* fmt, const char* tlsInfo, int tlsVer)
{
    (void)tlsInfo; (void)tlsVer;
    if (!t->page || kind != PAGE_IMG_KIND + (t->pageSerial & 0xFFFF)) { if (bgra) free(bgra); return; }
    if (!ok && bgra) { free(bgra); bgra = 0; }
    const char* base; int* sh; WL_PAGE* p = idx >= PAGE_IMG_STEP ? wl_frame(t->page, idx / PAGE_IMG_STEP - 1, &base, &sh) : t->page;
    if (!p) { if (bgra) free(bgra); return; }
    wl_image_set(p, idx % PAGE_IMG_STEP, w, h, ok ? bgra : 0);
    if (ok && bgra && (s_ieq(fmt, "SVG") || s_ieq(fmt, "PNG+A"))) wl_image_alpha(p, idx % PAGE_IMG_STEP);
    t->pageNews = 1;
}

static void page_sheets(TAB_STATE* t, DWORD budget) { part_sheets(t, 0, budget); }

/* Page of a picture or sheet: frame 0 is the page itself, others are iframes in it */
static WL_PAGE* page_part(TAB_STATE* t, int frame, const char** base, int** sheet)
{
    if (!frame) { *base = t->url; *sheet = &t->pageSheet; return t->page; }
    return wl_frame(t->page, frame - 1, base, sheet);
}
static void part_resolve(TAB_STATE* t, int frame, const char* href, char* out, int cap)
{
    const char* base; int* sh; char b[MAX_URL]; WL_PAGE* p = page_part(t, frame, &base, &sh);
    if (!base[0]) base = t->url;
    if (p && wl_base(p)[0]) { resolve_rel_url(base, wl_base(p), b, sizeof(b)); base = b; }
    resolve_rel_url(base, href, out, cap);
}

/* "data:image/...;base64,..." or with %XX */
static void page_img_data(WL_PAGE* p, int idx, const char* src)
{
    const char* comma = strchr(src, ',');
    img_u8* raw = 0; img_u32 rawLen = 0; BYTE* bgra = 0; int w = 0, h = 0, b64 = 0; const char* fmt = "?";
    for (const char* q = src; comma && q < comma; q++) if (s_istarts(q, ";base64")) b64 = 1;
    if (comma && b64) img_base64_decode(comma + 1, (img_u32)strlen(comma + 1), &raw, &rawLen);
    else if (comma && (raw = (img_u8*)malloc(strlen(comma) + 1)))
    {
        const char* q = comma + 1;
        while (*q)
        {
            int v = 0, k = 0;
            if (*q == '%') for (; k < 2; k++) { char c = q[k + 1]; int d = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; if (d < 0) break; v = v * 16 + d; }
            if (k == 2) { raw[rawLen++] = (img_u8)v; q += 3; } else raw[rawLen++] = (img_u8)*q++;
        }
        raw[rawLen] = 0;
    }
    if (raw && rawLen > 8) page_decode(raw, rawLen, IMG_ANY_DIM, &w, &h, &bgra, &fmt);
    if (raw) free(raw);
    wl_image_set(p, idx, w, h, bgra);
    if (bgra && (s_ieq(fmt, "SVG") || s_ieq(fmt, "PNG+A"))) wl_image_alpha(p, idx);
}

static int page_after_js(TAB_STATE* t);
/* Loads one page of an iframe */
static int page_frame_load(TAB_STATE* t)
{
    char src[MAX_URL], url[MAX_URL], val[64]; int i = wl_frame_next(t->page, src, sizeof(src)), ok = 0;
    if (i < 0) return 0;
    page_resolve(t, src, url, sizeof(url));
    if (s_istarts(url, "file://") && s_istarts(t->url, "file://"))
    {
        int n = 0; char* f = page_file(url, &n);
        if (f) { wl_frame_set(t->page, i, f, (unsigned)n, url); free(f); ok = 1; }
    }
    else if (s_istarts(url, "http") && !net_is_blocked(url))
    {
        HTTP_RESP* r = (HTTP_RESP*)calloc(1, sizeof(HTTP_RESP)); char from[PAGE_FROM]; req_from(t->url, url, 's', "GET", 0, from, sizeof(from));
        if (r && http_fetch_ex(url, 0, 0, 0, from, r, 4000) && r->body && r->statusCode == 200 && s_istarts(r->contentType, "text/html"))
        {
            /* Some sites do not want to be shown inside of others */
            char a[300], b[300]; int deny = 0;
            if (header_value(r->headers, "X-Frame-Options", val, sizeof(val))) { url_origin(t->url, a, sizeof(a)); url_origin(r->finalUrl, b, sizeof(b)); deny = s_istarts(val, "DENY") || (s_istarts(val, "SAMEORIGIN") && strcmp(a, b) != 0); }
            if (!deny) { wl_frame_set(t->page, i, (const char*)r->body, r->bodyLen, r->finalUrl); ok = 1; }
        }
        if (r) { if (r->body) free(r->body); free(r); }
    }
    if (!ok) wl_frame_set(t->page, i, 0, 0, url); else part_sheets(t, i + 1, 2500);
    return 1;
}
/* A link inside an iframe opens there, unless it asks for the whole window */
static void page_frame_go(TAB_STATE* t, const WL_HIT* hit, int newTab)
{
    char url[MAX_URL];
    if (hit->type == WL_HIT_LINK && !s_istarts(hit->href, "javascript:") && hit->href[0] != '#') part_resolve(t, hit->frame, hit->href, url, sizeof(url));
    else if (hit->type == WL_HIT_SUBMIT || hit->type == WL_HIT_CONTROL || hit->type == WL_HIT_CHANGED)
    {
        /* Scripts and forms do not run in there: open it as a page of its own */
        const char* base; int* sh; page_part(t, hit->frame, &base, &sh);
        if (!base[0]) return;
        s_copy(url, base, sizeof(url));
    }
    else return;
    if (newTab) { if (nav_allowed(t, url)) open_new_tab_ex(url, t->isPrivate); }
    else page_nav(t, url);
}

/* "data:font/woff2;base64,..." */
static int data_bytes(const char* src, img_u8** raw, img_u32* len)
{
    const char* comma = strchr(src, ','); int b64 = 0;
    *raw = 0; *len = 0;
    for (const char* q = src; comma && q < comma; q++) if (s_istarts(q, ";base64")) b64 = 1;
    return comma && b64 && img_base64_decode(comma + 1, (img_u32)strlen(comma + 1), raw, len);
}
/* A file of the folder WinApps/Fonts */
static unsigned char* font_file(const char* name, unsigned* len)
{
    char path[200]; const char* dir = g_auth ? g_auth->storageDir : ""; const char* up = 0;
    for (const char* c = dir; *c; c++) if (*c == '/' && s_ieq(c, "/webbrowser")) up = c;
    if (up) snprintf(path, sizeof(path), "%.*s/Fonts/%s", (int)(up - dir), dir, name); else snprintf(path, sizeof(path), "%s/Fonts/%s", dir[0] ? dir : "C:/WinApps", name);
    HANDLE h = CreateFileA(path, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0); unsigned char* d = 0; DWORD n, rd = 0;
    if (h == INVALID_HANDLE_VALUE || !h) return 0;
    n = GetFileSize(h, 0);
    if (n > 0 && n < 32U * 1024 * 1024 && (d = (unsigned char*)malloc(n)) && !(ReadFile(h, d, n, &rd, 0) && rd == n)) { free(d); d = 0; }
    CloseHandle(h);
    *len = n;
    return d;
}

/* Fonts of the page (@font-face). They are needed as soon as text uses them. */
static void page_font_cb(NET_REQ* r, int what)
{
    TAB_STATE* t = r->tab; const char* base; int* sh; WL_PAGE* p; int ok;
    if (what != NET_END || !t->page || !(p = page_part(t, r->idx / 1000, &base, &sh))) return;
    ok = r->ok && r->resp->statusCode == 200 && r->resp->bodyLen > 0;
    wl_font_set(p, r->idx % 1000, r->ctype, ok ? r->resp->body : 0, ok ? r->resp->bodyLen : 0);
    t->pageNews = 1;
}
static void page_fonts(TAB_STATE* t)
{
    char url[MAX_URL], from[PAGE_FROM]; int i;
    for (int fr = 0; fr <= wl_frames(t->page); fr++)
    {
        const char *base, *src; int* sh; WL_PAGE* p = page_part(t, fr, &base, &sh);
        while (p && (i = wl_font_next(p)) >= 0)
        {
            t->pageNews = 1;
            if (!(src = wl_font_url(p, i))) { wl_font_set(p, i, "", 0, 0); continue; }
            if (s_istarts(src, "data:")) { img_u8* raw; img_u32 n; char key[96]; int ok = data_bytes(src, &raw, &n); snprintf(key, sizeof(key), "data:%u:%.60s", (unsigned)strlen(src), strlen(src) > 400 ? src + strlen(src) / 2 : src); wl_font_set(p, i, key, ok ? raw : 0, ok ? n : 0); if (raw) free(raw); continue; }
            part_resolve(t, fr, src, url, sizeof(url));
            if (wl_font_have(p, i, url)) continue;
            if (s_istarts(url, "file://") && s_istarts(t->url, "file://")) { int n = 0; char* d = page_file(url, &n); wl_font_set(p, i, url, (unsigned char*)d, (unsigned)n); if (d) free(d); continue; }
            req_from(t->url, url, 's', "GET", 1, from, sizeof(from));
            if (!s_istarts(url, "http") || !net_start(t, NET_FONT_KIND, fr * 1000 + i, url, from, url, 0, 0, 0, 10000, page_font_cb)) wl_font_set(p, i, url, 0, 0);
        }
    }
}

static void js_net_flush(TAB_STATE* t);
/* From the timer: loads images; returns 1 when the page has to be painted */
static int page_tick(TAB_STATE* t, DWORD now)
{
    char src[MAX_URL], url[MAX_URL], ref[PAGE_FROM]; int idx, kind;
    if (!page_on(t)) return 0;
    if (t->pageRan && (t->scrollY != t->pageLastY || t->pageLastW != g_rcView.right - g_rcView.left))
    {
        int resized = t->pageLastW != g_rcView.right - g_rcView.left;
        t->pageLastY = t->scrollY; t->pageLastW = g_rcView.right - g_rcView.left;
        js_page_event(t->js, -2, resized ? "resize" : "scroll", 0, 0, 0, 0, 0);
        if (!t->page) return 1;
    }
    kind = PAGE_IMG_KIND + (t->pageSerial & 0xFFFF);
    for (int fr = 0; fr <= wl_frames(t->page); fr++)
    {
        const char* base; int* sh; WL_PAGE* p = page_part(t, fr, &base, &sh);
        while (p && par_free_slot_idx() >= 0 && (idx = wl_image_next(p, src, sizeof(src))) >= 0)
        {
            if (s_istarts(src, "data:")) { page_img_data(p, idx, wl_image_url(p, idx)); t->pageNews = 1; continue; }
            part_resolve(t, fr, src, url, sizeof(url));
            if (s_istarts(url, "file://") && s_istarts(t->url, "file://"))
            {
                int n = 0, w = 0, h = 0; char* f = page_file(url, &n); BYTE* px = 0; const char* fmt = "";
                if (f) { page_decode((const BYTE*)f, (DWORD)n, IMG_ANY_DIM, &w, &h, &px, &fmt); free(f); }
                wl_image_set(p, idx, w, h, px); if (px && fmt[0] != 'J' && (s_ieq(fmt, "SVG") || s_ieq(fmt, "PNG+A"))) wl_image_alpha(p, idx);
                t->pageNews = 1; continue;
            }
            if (!s_istarts(url, "http") || net_is_blocked(url)) { wl_image_set(p, idx, 0, 0, 0); t->pageNews = 1; continue; }
            req_from(t->url, url, 's', "GET", 0, ref, sizeof(ref));
            if (wl_image_noref(p, idx))
            {
                char* r = strstr(ref, "\r\nReferer: "); char* e = r ? strstr(r + 2, "\r\n") : 0;
                if (e) memmove(r, e, strlen(e) + 1);
            }
            if (par_submit(t, kind, fr * PAGE_IMG_STEP + idx, url, ref, IMG_ANY_DIM, RGB_W32(255, 255, 255), 8000, page_img_done) < 0) { wl_image_retry(p, idx); break; }
        }
    }
    if (t->pageRan && !par_has_active(t, kind) && page_frame_load(t)) t->pageNews = 1;
    {
        /* Animations: up to 25 pictures a second */
        static DWORD last = 0;
        if (now - last >= 40 && !wl_dirty(t->page))
        {
            int r = wl_tick(t->page, now), e;
            last = now;
            while (t->page && (e = wl_ended(t->page))) js_page_event(t->js, e, "animationend", 0, 0, 0, 0, 0);
            if (r) { page_after_js(t); return 1; }
        }
    }
    page_fonts(t);
    net_step();
    js_net_flush(t);
    if (!t->page) return 1;
    /* Several images in a row share one layout */
    if (!t->pageNews || (par_has_active(t, kind) && now - t->pagePaintTick < 200)) return 0;
    t->pageNews = 0; t->pagePaintTick = now;
    return 1;
}

/* Before the scripts start, which may keep the page busy for seconds: up to 1.5 s for the first pictures.
 * The script files are on their way in the same time. */
static void page_first_pictures(TAB_STATE* t)
{
    DWORD t0 = GetTickCount(), now = t0; int kind = PAGE_IMG_KIND + (t->pageSerial & 0xFFFF);
    do
    {
        if (page_tick(t, now)) paint_all();
        if (!t->page || !par_has_active(t, kind)) break;
        Sleep(2);
        now = GetTickCount();
    } while (now - t0 < 1500);
    if (t->page && t->pageNews) { t->pageNews = 0; paint_all(); }
}

static void page_pos(const TAB_STATE* t, int mx, int my, int* x, int* y, int* vy)
{
    *x = mx - g_rcView.left - 1; *vy = my - g_rcView.top - 1; *y = *vy + t->scrollY;
}

/* Hit tests need a finished layout */
static void page_fresh(TAB_STATE* t)
{
    int w = g_rcView.right - g_rcView.left - 2, h = g_rcView.bottom - g_rcView.top - 2;
    if (w < 8 || h < 8) { w = CLIENT_W - 26; h = CLIENT_H - 98; }       /* nothing has been painted yet */
    if (wl_dirty(t->page)) page_layout(t, w, h);
}
static int page_css_px(const TAB_STATE* t, int v) { return t->pageZoom ? v * 100 / t->pageZoom : v; }

/* Changes the address without loading: a new history entry (push) or the current one. Returns its key. */
static int page_entry(TAB_STATE* t, const char* url, int push)
{
    static int key = 0;
    if (t->histPos >= 0) t->histDoc[t->histPos] = t->pageSerial;
    if (push) { if (t->histPos >= 0) t->histScroll[t->histPos] = t->scrollY; tab_push_history(t, url); }
    else if (t->histPos >= 0) s_copy(t->hist[t->histPos], url, MAX_URL);
    s_copy(t->url, url, MAX_URL);
    if (t->histPos >= 0) { t->histDoc[t->histPos] = t->pageSerial; t->histKey[t->histPos] = ++key; }
    if (t == g_tabs[g_activeTab] && g_focus != FOC_URL) sync_url_bar_from_active();
    return key;
}

/* A script or a link leads to url: an address that differs only behind '#' stays on the page */
static void page_nav(TAB_STATE* t, const char* url)
{
    int n = 0; const char* h = strchr(url, '#');
    while (t->url[n] && t->url[n] != '#') n++;
    if (t->page && h && (int)(h - url) == n && memcmp(url, t->url, (size_t)n) == 0)
    {
        int y = h[1] ? wl_anchor_y(t->page, h + 1) : 0;
        int changed = strcmp(url, t->url) != 0;
        int key = changed ? page_entry(t, url, 1) : 0;
        if (y >= 0) t->scrollY = y;
        if (changed) js_page_event(t->js, -2, "popstate", key, 0, 0, 0, 0);
        if (changed) js_page_event(t->js, -2, "hashchange", 0, 0, 0, 0, 0);
        return;
    }
    t->navFrom = 1;
    content_navigate(t, url);
    t->navFrom = 0;
}

static void yt_action(TAB_STATE* t, const char* a);
static void page_follow(TAB_STATE* t, const char* href, int newTab)
{
    char url[MAX_URL];
    if (s_istarts(href, "jgyt:")) { if (t->ytPage) yt_action(t, href + 5); return; }     /* button of our YouTube page */
    if (s_istarts(href, "javascript:"))
    {
        if (t->js) js_eval(t->js, href + 11, (int)strlen(href + 11), 0, 0);
        return;
    }
    if (open_magnet(t, href)) return;
    if (href[0] == '#') { s_copy(url, t->url, sizeof(url)); char* h = strchr(url, '#'); if (h) *h = '\0'; if (strlen(url) + strlen(href) < sizeof(url)) snprintf(url + strlen(url), sizeof(url) - strlen(url), "%s", href); }
    else page_resolve(t, href, url, sizeof(url));
    if (!newTab) page_nav(t, url);
    else if (nav_allowed(t, url)) open_new_tab_ex(url, t->isPrivate);
}

/* Which fields a form sends: names, and whether they are empty. The check value of a sign-in page is shown if it says that the check failed. */
static void page_log_form(TAB_STATE* t, const char* data)
{
    char line[400]; int o = 0; line[0] = 0;
    for (const char* p = data; *p && o < (int)sizeof(line) - 120; )
    {
        const char *e = p, *v, *q; while (*e && *e != '&') e++;
        for (v = p; v < e && *v != '='; v++) {}
        q = v < e ? v + 1 : e;
        if ((int)(v - p) == 6 && memcmp(p, "wtoken", 6) == 0 && (s_istarts(q, "error") || s_istarts(q, "timeout")))
            snprintf(line + o, sizeof(line) - (unsigned)o, "wtoken=%.*s ", (int)(e - q) > 90 ? 90 : (int)(e - q), q);
        else snprintf(line + o, sizeof(line) - (unsigned)o, "%.*s=%s ", (int)(v - p) > 24 ? 24 : (int)(v - p), p, e > q ? "+" : "(empty)");
        o += (int)strlen(line + o);
        p = *e ? e + 1 : e;
    }
    t->logCount = 0;
    web_log(t, "form sent", line);
}

static void page_send_form(TAB_STATE* t, int control)
{
    static char data[131072];
    static char action[8192], url[8192];
    char target[MAX_URL]; int post = 0;
    if (!wl_submit(t->page, control, action, sizeof(action), data, sizeof(data), &post, url_encode))
    {
        s_copy(t->status, "The form was not sent: too much data, or no form", sizeof(t->status));
        return;
    }
    if (action[0]) page_resolve(t, action, url, sizeof(url)); else s_copy(url, t->url, sizeof(url));
    char* hash = strchr(url, '#'); if (hash) *hash = '\0';
    if (!nav_allowed(t, url)) { s_copy(t->status, "Blocked: a web page may not open local files or browser actions", sizeof(t->status)); return; }
    if (post) page_log_form(t, data);
    t->navFrom = 1;
    if (post)
    {
        /* Sign-in pages have long addresses: tab_load takes the whole of it from navLong */
        if (t->navLong) { free(t->navLong); t->navLong = 0; }
        if (strlen(url) + 1 >= MAX_URL && (t->navLong = (char*)malloc(strlen(url) + 1)) != 0) s_copy(t->navLong, url, (int)strlen(url) + 1);
        tab_navigate_ex(t, url, 1, data); return;
    }
    if (action[0] == '\0') { char* q = strchr(url, '?'); if (q) *q = '\0'; }
    if (strlen(url) + strlen(data) + 2 > sizeof(target)) { s_copy(t->status, "The form was not sent: the address would be too long", sizeof(t->status)); return; }
    snprintf(target, sizeof(target), "%s%c%s", url, strchr(url, '?') ? '&' : '?', data);
    tab_navigate_ex(t, target, 1, 0);
}

/* The user sends a form: its scripts may check it first */
static void page_submit(TAB_STATE* t, int control)
{
    int form = wl_form_node(t->page, control);
    if (form && js_page_event(t->js, form, "submit", 0, 0, 0, 0, 0)) return;
    if (t->page) page_send_form(t, control);
}

/* Things that scripts leave behind. Returns 1 if the page has to be painted. */
static int page_after_js(TAB_STATE* t)
{
    int paint = t->jsNeedsRepaint, form, ctl;
    if (t->page && t->pageRan)
    {
        if ((form = wl_dom(t->page, 39, 0, 0, 0, 0, 0)) && (ctl = wl_control_in(t->page, form)) >= 0) { page_send_form(t, wl_control_node(t->page, ctl) == form ? ctl : ctl + WL_BY_SCRIPT); paint = 1; }
        if (t->page && t == g_tabs[g_activeTab] && page_on(t))
        {
            if (wl_focus_control(t->page) >= 0) { if (g_focus == FOC_NONE) g_focus = FOC_PAGE; }
            else if (g_focus == FOC_PAGE) g_focus = FOC_NONE;
        }
        if (t->page) page_sheets(t, 2500);
    }
    if (t->jsHistory) { int d = t->jsHistory; t->jsHistory = 0; tab_go_history(t, d); paint = 1; }
    if (t->jsPendingNav[0])
    {
        char nav[MAX_URL]; s_copy(nav, t->jsPendingNav, sizeof(nav));
        t->jsPendingNav[0] = '\0';
        page_nav(t, nav); paint = 1;
    }
    t->jsNeedsRepaint = 0;
    return paint;
}

static char* page_file(const char* url, int* len)
{
    HANDLE fh = CreateFileA(url + 7, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0); char* text = 0;
    if (fh != INVALID_HANDLE_VALUE)
    {
        DWORD fz = GetFileSize(fh, 0), rd = 0;
        text = fz > 0 && fz <= 4U * 1024 * 1024 ? (char*)malloc(fz + 1) : 0;
        if (text && !(ReadFile(fh, text, fz, &rd, 0) && rd > 0)) { free(text); text = 0; }
        if (text) { text[rd] = '\0'; *len = (int)rd; }
        CloseHandle(fh);
    }
    return text;
}
/* The modules that a module names are fetched side by side: looks for  from "..."  and  import "..."  */
static void module_ahead(TAB_STATE* t, const char* base, const char* s, int len)
{
    char name[MAX_URL], url[MAX_URL], from[PAGE_FROM]; int found = 0;
    for (int i = 0; i + 8 < len && found < 40; i++)
    {
        int k;
        if (s[i] == 'f' && s[i + 1] == 'r' && s[i + 2] == 'o' && s[i + 3] == 'm') k = i + 4;
        else if (s[i] == 'i' && memcmp(s + i, "import", 6) == 0) k = i + 6;
        else continue;
        while (k < len && (s[k] == ' ' || s[k] == '\n')) k++;
        if (k + 3 >= len || (s[k] != '"' && s[k] != '\'') || (s[k + 1] != '.' && s[k + 1] != '/' && s[k + 1] != 'h')) continue;
        int o = 0, e = k + 1;
        while (e < len && s[e] != s[k] && s[e] != '\n' && o < MAX_URL - 1) name[o++] = s[e++];
        if (e >= len || s[e] != s[k]) continue;
        name[o] = '\0'; i = e; found++;
        if (name[0] == 'h' && !s_istarts(name, "http")) continue;
        resolve_rel_url(base, name, url, sizeof(url));
        if (!s_istarts(url, "http")) continue;
        req_from(t->url, url, 's', "GET", 1, from, sizeof(from));
        net_ahead(t, url, from);
    }
}
/* Address and text of a module for the script engine */
static int js_cb_module(void* ctx, const char* base, const char* name, char* outUrl, int cap, char** body, int* len)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    if (!t || !name) return 0;
    if (!base[0] || base[0] == '<') base = t->url;          /* a script inside the page */
    if (t->page && strcmp(base, t->url) == 0) page_resolve(t, name, outUrl, cap); else resolve_rel_url(base, name, outUrl, cap);
    if (!s_istarts(outUrl, "http://") && !s_istarts(outUrl, "https://") && !(s_istarts(outUrl, "file://") && s_istarts(t->url, "file://"))) return 0;
    if (!body) return 1;
    *body = 0;
    if (s_istarts(outUrl, "file://")) return (*body = page_file(outUrl, len)) != 0;
    if (net_is_blocked(outUrl)) return 0;
    HTTP_RESP* r = 0;
    char from[PAGE_FROM]; req_from(t->url, outUrl, 's', "GET", 1, from, sizeof(from));
    if (net_doc(t, outUrl, from, 6000, &r) && r->body && r->statusCode == 200 && r->bodyLen > 0) { *body = (char*)r->body; *len = (int)r->bodyLen; r->body = 0; }
    page_doc_free(r);
    if (*body) module_ahead(t, outUrl, *body, *len);
    return *body != 0;
}

static int page_script_wanted(const char* type)
{
    return !type[0] || s_istrstr(type, "javascript") || s_istrstr(type, "ecmascript") || s_ieq(type, "module");
}
/* Runs the scripts of the page: first those that wait for nothing, then defer and async */
static void page_run_scripts(TAB_STATE* t)
{
    int node[160], late[160], mod[160], n = 0, serial = t->pageSerial; const char *src, *type, *code; DWORD t0 = GetTickCount();
    if (!t->page || t->pageRan || !js_has_page(t->js)) return;
    t->pageRan = 1;
    for (int h; n < 160 && (h = wl_script(t->page, n, &src, &type, &code)); n++)
    {
        char* v = 0;
        node[n] = page_script_wanted(type) ? h : 0;
        late[n] = src && (wl_dom(t->page, 15, h, 0, "defer", 0, &v) || wl_dom(t->page, 15, h, 0, "async", 0, &v));
        if (v) free(v);
        mod[n] = s_ieq(type, "module");
        if (mod[n]) late[n] = 1;
        if (s_ieq(type, "importmap")) js_import_map(t->js, code);
    }
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < n; i++)
        {
            char *s = 0, *text = 0, url[MAX_URL]; HTTP_RESP* r = 0;
            if (!node[i] || late[i] != pass) continue;
            if (t->jsPendingNav[0] || GetTickCount() - t0 > 20000) break;
            t->scriptCount++;
            wl_dom(t->page, 15, node[i], 0, "src", 0, &s);
            js_current_script(t->js, node[i]);
            if (!s) { wl_dom(t->page, 21, node[i], 0, 0, 0, &text); if (text) { if (mod[i]) js_eval_module(t->js, t->url, text, (int)strlen(text)); else js_eval(t->js, text, (int)strlen(text), 0, 0); } }
            else
            {
                page_resolve(t, s, url, sizeof(url));
                if (s_istarts(url, "http") && !net_is_blocked(url))
                {
                    snprintf(t->status, sizeof(t->status), "Loading script %d of %d...", i + 1, n);
                    t->extScriptCount++;
                    char from[PAGE_FROM]; req_from(t->url, url, 's', "GET", mod[i], from, sizeof(from));
                    if (net_doc(t, url, from, 6000, &r) && r->body && r->statusCode == 200 && r->bodyLen > 0 && r->bodyLen <= 12U * 1024 * 1024)
                    {
                        if (mod[i]) module_ahead(t, url, (const char*)r->body, (int)r->bodyLen);
                        if (mod[i]) js_eval_module(t->js, url, (const char*)r->body, (int)r->bodyLen);
                        else js_eval(t->js, (const char*)r->body, (int)r->bodyLen, 0, 0);
                    }
                    else web_log(t, r && r->statusCode ? "script not loaded (refused by the server)" : "script not loaded (no answer)", url);
                    page_doc_free(r);
                }
                else if (s_istarts(url, "file://"))
                {
                    int len = 0;
                    text = page_file(url, &len);
                    if (text) { if (mod[i]) js_eval_module(t->js, url, text, len); else js_eval(t->js, text, len, 0, 0); }
                }
            }
            if (s) free(s);
            if (text) free(text);
            js_current_script(t->js, 0);
            if (t->pageSerial != serial || !t->page) return;
        }
    js_page_event(t->js, -1, "DOMContentLoaded", 0, 0, 0, 0, 0);
    js_page_event(t->js, -2, "load", 0, 0, 0, 0, 0);
    page_sheets(t, 3000);
    t->pageNews = 1;
}

/* ---- fetch, XMLHttpRequest, WebSocket and EventSource. What happens is kept until the timer hands it to the script engine,
 * because a script may be running (and waiting for a file) when an answer arrives. */
enum { JSN_STREAM = 1, JSN_SOCKET = 2, JSN_NOCORS = 4, JSN_MANUAL = 8, JSN_ERROR = 16 };
typedef struct JS_NEWS { struct JS_NEWS* next; TAB_STATE* tab; int id, what, status, len; char *hdrs, *url; BYTE* data; } JS_NEWS;
static JS_NEWS *g_jsNews = 0, **g_jsNewsEnd = &g_jsNews;
typedef struct {            /* user of the request */
    int   flags, cred;
    char  mine[300];        /* origin of the page */
    /* a question to the other site comes first (preflight); then these are for the request itself */
    int   ask, len; char *method, *url, *extra, *names; BYTE* body;
} JS_REQ;
static struct { char key[600]; DWORD until; } g_corsOk[16];

static void js_req_drop(void* u)
{
    JS_REQ* q = (JS_REQ*)u;
    if (q->method) free(q->method);
    if (q->url) free(q->url);
    if (q->extra) free(q->extra);
    if (q->names) free(q->names);
    if (q->body) free(q->body);
    free(q);
}
static void js_news(TAB_STATE* t, int id, int what, int status, const char* hdrs, const char* url, const void* data, int len)
{
    JS_NEWS* e = (JS_NEWS*)calloc(1, sizeof(JS_NEWS));
    if (!e) return;
    e->tab = t; e->id = id; e->what = what; e->status = status;
    e->hdrs = net_copy(hdrs); e->url = net_copy(url);
    if (len > 0 && (e->data = (BYTE*)malloc((size_t)len))) { memcpy(e->data, data, (size_t)len); e->len = len; }
    *g_jsNewsEnd = e; g_jsNewsEnd = &e->next;
}
static void js_news_free(JS_NEWS* e) { if (e->hdrs) free(e->hdrs); if (e->url) free(e->url); if (e->data) free(e->data); free(e); }
static void js_net_forget(TAB_STATE* t)
{
    for (JS_NEWS** p = &g_jsNews; *p; ) if ((*p)->tab == t) { JS_NEWS* e = *p; *p = e->next; js_news_free(e); } else p = &(*p)->next;
    for (g_jsNewsEnd = &g_jsNews; *g_jsNewsEnd; g_jsNewsEnd = &(*g_jsNewsEnd)->next) {}
}
static void js_net_flush(TAB_STATE* t)
{
    int serial = t->pageSerial; DWORD t0 = GetTickCount();
    while (t->page && t->pageSerial == serial && GetTickCount() - t0 < 40)
    {
        JS_NEWS** p = &g_jsNews; JS_NEWS* e;
        while (*p && (*p)->tab != t) p = &(*p)->next;
        if (!(e = *p)) return;
        *p = e->next;
        for (g_jsNewsEnd = &g_jsNews; *g_jsNewsEnd; g_jsNewsEnd = &(*g_jsNewsEnd)->next) {}
        js_net_event(t->js, e->id, e->what, e->status, e->hdrs ? e->hdrs : "", e->url ? e->url : "", e->data, e->len);
        t->jsNeedsRepaint = 1;
        js_news_free(e);
    }
}

/* May the page read this answer? Pages of other sites are only readable if they allow it: without this rule
 * any page could read the mail of somebody who is signed in. */
static int cors_ok(const JS_REQ* q, const HTTP_RESP* p)
{
    char theirs[300], val[300];
    if (!q->mine[0]) return 1;              /* a page on this computer */
    url_origin(p->finalUrl, theirs, sizeof(theirs));
    if (strcmp(theirs, q->mine) == 0 && !q->ask) return 1;
    if (!header_value(p->headers, "Access-Control-Allow-Origin", val, sizeof(val))) return 0;
    if (strcmp(val, q->mine) != 0 && !(strcmp(val, "*") == 0 && q->cred != 2)) return 0;
    return q->cred != 2 || (header_value(p->headers, "Access-Control-Allow-Credentials", val, sizeof(val)) && s_ieq(val, "true"));
}
static char* script_visible(const char* h)          /* cookies are not for scripts */
{
    size_t n = strlen(h), o = 0; char* out = (char*)malloc(n + 1);
    while (out && *h)
    {
        const char* e = h; while (*e && *e != '\n') e++;
        if (*e) e++;
        if (!s_istarts(h, "Set-Cookie")) { memcpy(out + o, h, (size_t)(e - h)); o += (size_t)(e - h); }
        h = e;
    }
    if (out) out[o] = '\0';
    return out;
}
static int in_list(const char* list, const char* name, int n)
{
    for (const char* p = list; *p; )
    {
        const char* e; while (*p == ' ' || *p == ',') p++;
        for (e = p; *e && *e != ',' && *e != ' '; e++) {}
        if (e - p == n) { int k = 0; while (k < n && (p[k] | 32) == (name[k] | 32)) k++; if (k == n) return 1; }
        if (e - p == 1 && *p == '*') return 1;
        p = e;
    }
    return 0;
}
static void js_req_cb(NET_REQ* r, int what);
static int js_req_go(TAB_STATE* t, int id, JS_REQ* q, const char* url, const char* extra, const void* body, int len, DWORD timeoutMs)
{
    int f = (q->flags & JSN_STREAM ? NET_STREAM : 0) | (q->flags & JSN_SOCKET ? NET_SOCKET | NET_FRESH : 0) | (q->flags & (JSN_MANUAL | JSN_ERROR) ? NET_MANUAL : 0);
    NET_REQ* r = net_start(t, NET_JS_KIND, id, url, extra, "text/plain;charset=UTF-8", body, len, f, timeoutMs, js_req_cb);
    if (!r) { js_req_drop(q); return 0; }
    r->user = q; r->drop = js_req_drop;
    return 1;
}
static void js_req_cb(NET_REQ* r, int what)
{
    JS_REQ* q = (JS_REQ*)r->user; HTTP_RESP* p = r->resp; char* h; int st;
    if (what == NET_DATA) { js_news(r->tab, r->idx, 2, 0, 0, 0, r->part, r->partLen); return; }
    st = p ? p->statusCode : 0;
    if (what == NET_END && r->streaming) { js_news(r->tab, r->idx, r->ok ? 3 : 0, st, "", r->url, 0, 0); return; }
    if (q->ask)
    {
        char allow[2048]; int ok = r->ok && st >= 200 && st < 300 && cors_ok(q, p), n; const char* a;
        if (ok && !s_ieq(q->method, "GET") && !s_ieq(q->method, "HEAD") && !s_ieq(q->method, "POST"))
            ok = header_value(p->headers, "Access-Control-Allow-Methods", allow, sizeof(allow)) && in_list(allow, q->method, (int)strlen(q->method));
        if (ok && q->names[0])
        {
            if (!header_value(p->headers, "Access-Control-Allow-Headers", allow, sizeof(allow))) ok = 0;
            for (a = q->names; ok && *a; a += n) { while (*a == ',') a++; for (n = 0; a[n] && a[n] != ','; n++) {} if (n && !in_list(allow, a, n)) ok = 0; }
        }
        if (!ok) { js_news(r->tab, r->idx, 0, 0, "", "The other site does not allow this request (CORS)", 0, 0); return; }
        n = header_value(p->headers, "Access-Control-Max-Age", allow, sizeof(allow)) ? atoi(allow) : 5;
        {
            static int at = 0; char key[600];
            snprintf(key, sizeof(key), "%s %s %d %s %.300s", q->mine, q->method, q->cred, q->names, q->url);
            s_copy(g_corsOk[at].key, key, sizeof(key)); g_corsOk[at].until = GetTickCount() + (DWORD)(n < 0 ? 0 : n > 7200 ? 7200 : n) * 1000U;
            at = (at + 1) % 16;
        }
        r->user = 0; q->ask = 0;
        { char *u = q->url, *x = q->extra; BYTE* b = q->body; q->url = q->extra = 0; q->body = 0;
          if (!js_req_go(r->tab, r->idx, q, u, x, b, q->len, r->timeoutMs)) js_news(r->tab, r->idx, 0, 0, "", "Out of memory", 0, 0);
          free(u); free(x); if (b) free(b); }
        return;
    }
    if (what == NET_END && !r->ok) { js_news(r->tab, r->idx, 0, 0, "", p && p->errorMsg[0] ? p->errorMsg : "Failed to fetch", 0, 0); return; }
    if ((q->flags & JSN_MANUAL) && st >= 300 && st < 400 && p->location[0]) { js_news(r->tab, r->idx, 3, -1, "", r->url, 0, 0); return; }
    if ((q->flags & JSN_ERROR) && st >= 300 && st < 400 && p->location[0]) { js_news(r->tab, r->idx, 0, 0, "", "The answer is a redirect", 0, 0); return; }
    if (!(q->flags & JSN_SOCKET) && !cors_ok(q, p))
    {
        if (q->flags & JSN_NOCORS) js_news(r->tab, r->idx, 3, -2, "", r->url, 0, 0);
        else js_news(r->tab, r->idx, 0, 0, "", "The other site does not let this page read the answer (CORS)", 0, 0);
        r->dead = 1;
        return;
    }
    h = script_visible(p->headers);
    js_news(r->tab, r->idx, what == NET_HEAD ? 1 : 3, st, h, r->url, what == NET_HEAD ? 0 : p->body, what == NET_HEAD ? 0 : (int)p->bodyLen);
    if (h) free(h);
}

static int simple_header(const char* h, int n, const char* v)
{
    static const char* ok[] = { "accept", "accept-language", "content-language", "range", 0 };
    for (int i = 0; ok[i]; i++) if ((int)strlen(ok[i]) == n && s_istarts(h, ok[i])) return 1;
    if (n == 12 && s_istarts(h, "content-type"))
        return s_istarts(v, "text/plain") || s_istarts(v, "application/x-www-form-urlencoded") || s_istarts(v, "multipart/form-data");
    return 0;
}

static int js_cb_net(void* ctx, int op, int id, const char* method, const char* url, const char* hdrs, const void* body, int len, int flags)
{
    TAB_STATE* t = (TAB_STATE*)ctx; char full[MAX_URL], theirs[300], names[1024]; JS_REQ* q; char *own, *extra; int cross, web, cookies, plain, o = 0, r; size_t cap;
    if (!t) return 0;
    if (op == 1 || op == 2)
    {
        for (NET_REQ* x = g_net; x; x = x->next)
            if (!x->dead && x->kind == NET_JS_KIND && x->tab == t && x->idx == id)
            {
                if (op == 1) { net_kill(x); net_sweep(); return 1; }
                if (x->fd < 0 || !x->streaming) return 0;
                return (x->tls ? tls_write(x->tls, (const tls_u8*)body, len) : ws_tls_send((void*)(long long)x->fd, (const tls_u8*)body, len)) == len;
            }
        return 0;
    }
    if (!url || !method) return 0;
    if (flags & JSN_SOCKET) snprintf(full, sizeof(full), "%s%s", s_istarts(url, "wss:") ? "https:" : "http:", strchr(url, ':') ? strchr(url, ':') + 1 : url);
    else if (s_istarts(url, "http://") || s_istarts(url, "https://")) s_copy(full, url, sizeof(full));
    else resolve_rel_url(t->url, url, full, sizeof(full));
    if (s_istarts(full, "about:api/"))
    {
        const char* json = "{\"ok\":true,\"browser\":\"JG Mini Web Browser Pro\",\"engine\":\"QuickJS ES2023\"}";
        js_news(t, id, 3, 200, "Content-Type: application/json\r\n", full, json, (int)strlen(json));
        return 1;
    }
    if (s_istarts(full, "about:drive-api/") && drive_page(t))
    {
        char* a = drive_api(t, url);        /* url: the parameters can be longer than full */
        if (a) { js_news(t, id, 3, 200, "Content-Type: application/json\r\n", "about:drive-api", a, (int)strlen(a)); free(a); }
        else js_news(t, id, 0, 0, "", "Out of memory", 0, 0);
        return 1;
    }
    if (s_istarts(full, "file://") && s_istarts(t->url, "file://"))
    {
        int n = 0; char* f = page_file(full, &n);
        if (f) { js_news(t, id, 3, 200, "", full, f, n); free(f); } else js_news(t, id, 0, 0, "", "File not found", 0, 0);
        return 1;
    }
    if (!s_istarts(full, "http://") && !s_istarts(full, "https://")) return 0;
    if (!(q = (JS_REQ*)calloc(1, sizeof(JS_REQ)))) return 0;
    q->flags = flags;
    plain = s_ieq(method, "GET") || s_ieq(method, "HEAD");
    web = s_istarts(t->url, "http://") || s_istarts(t->url, "https://");
    own = script_headers(hdrs, &q->cred);
    if (own && drive_page(t))
    {
        char* k = drive_bearer(t, full); char* both = k ? (char*)malloc(strlen(own) + strlen(k) + 1) : 0;
        if (both) { snprintf(both, strlen(own) + strlen(k) + 1, "%s%s", k, own); free(own); own = both; q->flags |= JSN_ERROR; }
        if (k) free(k);
    }
    if (web) url_origin(t->url, q->mine, sizeof(q->mine));
    url_origin(full, theirs, sizeof(theirs));
    cross = strcmp(q->mine, theirs) != 0;
    cookies = web && (q->cred == 2 || (q->cred == 1 && !cross) || (flags & JSN_SOCKET));
    cap = PAGE_FROM + (own ? strlen(own) : 0) + 200;
    extra = (char*)malloc(cap);
    if (!own || !extra) { if (own) free(own); if (extra) free(extra); js_req_drop(q); return 0; }
    req_from(t->url, full, cookies ? 's' : 'n', method, cross || (flags & JSN_SOCKET), extra, PAGE_FROM);
    snprintf(extra + strlen(extra), cap - strlen(extra), "%s%s", own, flags & JSN_SOCKET ? "Upgrade: websocket\r\n" : "");
    if (flags & JSN_SOCKET)     /* these two are not for scripts to choose; js_dom3.js gives them in the first line */
    {
        const char* k = strstr(hdrs, "\1ws="); size_t at = strlen(extra);
        if (k) { k += 4; while (*k && *k != '\1' && at + 3 < cap) extra[at++] = *k++; extra[at] = '\0'; }
    }
    /* Names of the headers that need the consent of the other site */
    names[0] = '\0';
    for (const char* h = own; *h; )
    {
        int n = 0, v; while (h[n] && h[n] != ':') n++;
        for (v = n + 1; h[v] == ' '; v++) {}
        if (!simple_header(h, n, h + v) && o + n + 2 < (int)sizeof(names)) { if (o) names[o++] = ','; for (int k = 0; k < n; k++) names[o++] = (char)(h[k] >= 'A' && h[k] <= 'Z' ? h[k] | 32 : h[k]); names[o] = '\0'; }
        while (*h && *h != '\n') h++;
        if (*h) h++;
    }
    free(own);
    if (plain) { body = 0; len = 0; }
    if (web && cross && !(flags & (JSN_SOCKET | JSN_NOCORS)) && (names[0] || !(plain || s_ieq(method, "POST"))))
    {
        char key[600]; int known = 0;
        snprintf(key, sizeof(key), "%s %s %d %s %.300s", q->mine, method, q->cred, names, full);
        for (int i = 0; i < 16; i++) if (g_corsOk[i].key[0] && strcmp(g_corsOk[i].key, key) == 0 && (int)(g_corsOk[i].until - GetTickCount()) > 0) known = 1;
        if (!known)
        {
            char* pre = (char*)malloc(PAGE_FROM + 1400); int f = q->flags;
            q->ask = 1; q->method = net_copy(method); q->url = net_copy(full); q->extra = extra; q->names = net_copy(names); q->len = len;
            if (body && (q->body = (BYTE*)malloc((size_t)len + 1))) memcpy(q->body, body, (size_t)len);
            if (!pre || !q->method || !q->url || !q->names) { if (pre) free(pre); js_req_drop(q); return 0; }
            req_from(t->url, full, 'n', "OPTIONS", 1, pre, PAGE_FROM);
            snprintf(pre + strlen(pre), 1300, "Access-Control-Request-Method: %s\r\n%s%s%s", method, names[0] ? "Access-Control-Request-Headers: " : "", names, names[0] ? "\r\n" : "");
            q->flags = JSN_MANUAL;
            r = js_req_go(t, id, q, full, pre, 0, 0, 30000);
            if (r) q->flags = f;
            free(pre);
            return r;
        }
    }
    r = js_req_go(t, id, q, full, extra, plain ? 0 : body ? body : "", plain ? 0 : len, 60000);
    free(extra);
    return r;
}

/* Host side of js_dom.h */
static int js_cb_dom(void* ctx, int op, int node, int num, const char* a, const char* b, char** out)
{
    TAB_STATE* t = (TAB_STATE*)ctx;
    if (!t || !t->page) return 0;
    if (op == 0) return 1;
    if (op == 54 || op == 53)                   /* navigator.userAgent, document.referrer */
    {
        char h[256]; url_host(t->url, h, sizeof(h));
        const char* s = op == 54 ? sent_ua(h) : t->referrer; int n = s ? (int)strlen(s) : 0;
        if (!out || !(*out = (char*)malloc((size_t)n + 1))) return 0;
        if (n) memcpy(*out, s, (size_t)n);
        (*out)[n] = '\0';
        return 1;
    }
    if (op == 50 || op == 51)                   /* history.pushState, replaceState */
    {
        char url[MAX_URL]; int n = 0; const char* h = strstr(t->url, "://");
        if (a && a[0]) page_resolve(t, a, url, sizeof(url)); else s_copy(url, t->url, sizeof(url));
        if (h) { h += 3; while (*h && *h != '/' && *h != '?' && *h != '#') h++; n = (int)(h - t->url); }
        if (!n || memcmp(url, t->url, (size_t)n) != 0 || (url[n] && url[n] != '/' && url[n] != '?' && url[n] != '#')) return 0;   /* only on the same site */
        return page_entry(t, url, op == 50);
    }
    if (op == 52) { if (a && a[0]) { char* e = (char*)malloc(strlen(a) + 1); if (e) { jg_utf8_to_euckr_copy(a, (unsigned int)strlen(a), e, (int)strlen(a) + 1); clip_put(t, e); free(e); } } return 1; }
    if (op == 32 || op == 33 || op == 38 || op == 43 || op == 46) page_fresh(t);
    int r = wl_dom(t->page, op, node, num, a, b, out);
    if (op == 16 && a && (s_ieq(a, "width") || s_ieq(a, "height")))
        for (int i = 0; i < PAGE_CANVASES; i++)
            if (t->pageCv[i].cv && t->pageCv[i].node == node)
            {
                int v = b ? atoi(b) : 0; WEB_CANVAS* cv = t->pageCv[i].cv;
                if (v > 0 && v <= 4096) web_canvas_resize(cv, s_ieq(a, "width") ? v : cv->w, s_ieq(a, "width") ? cv->h : v);
            }
    if (wl_dirty(t->page)) t->jsNeedsRepaint = 1;
    return r;
}
static WEB_CANVAS* page_canvas(TAB_STATE* t, int node)
{
    int at = -1, w = 300, h = 150; char* v = 0;
    if (!t->page) return 0;
    t->jsNeedsRepaint = 1;
    for (int i = PAGE_CANVASES - 1; i >= 0; i--)
    {
        if (t->pageCv[i].cv && t->pageCv[i].node == node) return t->pageCv[i].cv;
        if (!t->pageCv[i].cv) at = i;
    }
    if (at < 0) return 0;
    if (wl_dom(t->page, 15, node, 0, "width", 0, &v) && v) { if (atoi(v) > 0) w = atoi(v); free(v); }
    v = 0;
    if (wl_dom(t->page, 15, node, 0, "height", 0, &v) && v) { if (atoi(v) > 0) h = atoi(v); free(v); }
    t->pageCv[at].cv = web_canvas_create(w > 4096 ? 4096 : w, h > 4096 ? 4096 : h);
    t->pageCv[at].node = node;
    if (t->pageCv[at].cv) t->pageCv[at].cv->prem = 1;
    return t->pageCv[at].cv;
}
static int js_cb_canvas_draw(void* ctx, int node, int kind, const double* s, int ns, const double* path, int np, const char* text, const double* paint, int nq, int srcNode, double* out)
{
    TAB_STATE* t = (TAB_STATE*)ctx; WEB_CANVAS *cv, *from = 0; const unsigned* src = 0; int sw = 0, sh = 0;
    if (!t || !t->page) return 0;
    if (kind == 7) return wl_canvas_draw(t->page, 0, 0, 0, 0, kind, 0, 0, 0, 0, text, 0, 0, 0, 0, 0, out);
    if (!(cv = page_canvas(t, node))) return 0;
    if (srcNode)
    {
        for (int i = 0; i < PAGE_CANVASES; i++) if (t->pageCv[i].cv && t->pageCv[i].node == srcNode) from = t->pageCv[i].cv;
        if (from) { src = from->pixels; sw = from->w; sh = from->h; } else src = wl_picture(t->page, srcNode, &sw, &sh);
        if (!src) return 0;
    }
    return wl_canvas_draw(t->page, cv->pixels, cv->w, cv->h, &cv->mask, kind, s, ns, path, np, text, paint, nq, src, sw, sh, out);
}

/* ============================================================ mouse */
/* A text control was left after typing: scripts expect "change" */
static void page_edit_done(TAB_STATE* t)
{
    int n = g_pageEdited;
    g_pageEdited = 0;
    if (n && t->page) js_page_event(t->js, n, "change", 0, 0, 0, 0, 0);
}
static void page_focus_moved(TAB_STATE* t, int before)
{
    int now;
    if (!t->page) return;
    now = wl_control_node(t->page, wl_focus_control(t->page));
    if (now == before) return;
    page_edit_done(t);
    if (before && t->page) js_page_event(t->js, before, "blur", 0, 0, 0, 0, 0);
    if (now && t->page) js_page_event(t->js, now, "focus", 0, 0, 0, 0, 0);
}
/* What the engine did with a click or key */
static void page_hit(TAB_STATE* t, const WL_HIT* hit, int before, int newTab)
{
    g_focus = wl_focus_control(t->page) >= 0 ? FOC_PAGE : FOC_NONE;
    g_caretBlink = 1;
    page_focus_moved(t, before);
    if (!t->page) return;
    if (hit->frame) { page_frame_go(t, hit, newTab); return; }
    if (hit->type == WL_HIT_LINK) page_follow(t, hit->href, newTab);
    else if (hit->type == WL_HIT_SUBMIT) page_submit(t, hit->control);
    else if (hit->type == WL_HIT_CHANGED && !(wl_edit_kind(t->page) && wl_edit_kind(t->page) < 3) && !wl_list_open(t->page))
    {
        int n = wl_control_node(t->page, hit->control);
        if (n) { js_page_event(t->js, n, "input", 0, 0, 0, 0, 0); if (t->page) js_page_event(t->js, n, "change", 0, 0, 0, 0, 0); }
    }
}
static int page_blank_target(TAB_STATE* t, int node)
{
    for (; node; node = wl_dom(t->page, 8, node, 0, 0, 0, 0))
    {
        char* v = 0; int r;
        if (!wl_dom(t->page, 15, node, 0, "href", 0, &v)) continue;
        if (v) free(v);
        v = 0;
        r = wl_dom(t->page, 15, node, 0, "target", 0, &v) && v && s_ieq(v, "_blank");
        if (v) free(v);
        return r;
    }
    return 0;
}
static void page_click(TAB_STATE* t, int mx, int my, int ctrl)
{
    WL_HIT hit; int x, y, vy, node, before, blank;
    page_fresh(t);
    page_pos(t, mx, my, &x, &y, &vy);
    before = wl_control_node(t->page, wl_focus_control(t->page));
    if (wl_list_open(t->page))
    {
        wl_click(t->page, x, y, vy, &hit);
        page_hit(t, &hit, before, 0);
        if (t->page) page_after_js(t);
        return;
    }
    node = wl_node_at(t->page, x, y, vy);
    int cx = page_css_px(t, x), cy = page_css_px(t, vy), serial = t->pageSerial;
    js_page_event(t->js, node, "mouseup", cx, cy, 0, ctrl, 0);
    if (!t->page || t->pageSerial != serial) return;
    if (js_page_event(t->js, node, "click", cx, cy, 0, ctrl, 0) || !t->page || t->pageSerial != serial) { if (t->page && t->pageSerial == serial) page_focus_moved(t, before); page_after_js(t); return; }
    page_fresh(t);
    blank = page_blank_target(t, node);
    int chosen = wl_control_node(t->page, wl_focus_control(t->page));     /* what the page's click handler put the focus on */
    wl_act(t->page, node, x, y, &hit);
    if (chosen && chosen != before && wl_focus_control(t->page) < 0) wl_dom(t->page, 35, chosen, 1, 0, 0, 0);
    page_hit(t, &hit, before, ctrl || blank);
    page_after_js(t);
}
static int page_is_editor(TAB_STATE* t, int node)
{
    char *tag = 0, *type = 0; int r;
    if (!node || !wl_dom(t->page, 14, node, 0, 0, 0, &tag) || !tag) return 0;
    wl_dom(t->page, 15, node, 0, "type", 0, &type);
    r = s_ieq(tag, "textarea") || (s_ieq(tag, "input") && !(type && (s_ieq(type, "checkbox") || s_ieq(type, "radio") || s_ieq(type, "submit") || s_ieq(type, "button") || s_ieq(type, "reset") || s_ieq(type, "image") || s_ieq(type, "file"))));
    free(tag);
    if (type) free(type);
    return r;
}
static void page_down(TAB_STATE* t, int mx, int my, int ctrl)
{
    int x, y, vy, node, twice; DWORD now = GetTickCount();
    page_fresh(t);
    page_pos(t, mx, my, &x, &y, &vy);
    twice = now - g_pageDownTick < 400 && mx - g_pageDownX < 4 && g_pageDownX - mx < 4 && my - g_pageDownY < 4 && g_pageDownY - my < 4;
    g_pageDownX = mx; g_pageDownY = my; g_pageDownTick = twice ? 0 : now;
    g_pageDrag = 0; g_pageWord = 0;
    if (wl_list_open(t->page)) { page_click(t, mx, my, 0); return; }
    node = wl_node_at(t->page, x, y, vy);
    if (js_page_event(t->js, node, "mousedown", page_css_px(t, x), page_css_px(t, vy), 0, ctrl, 0)) { if (t->page) g_pageDrag = 3; return; }
    if (!t->page) return;
    page_fresh(t);
    if (page_is_editor(t, node)) { wl_sel_none(t->page); page_click(t, mx, my, ctrl); return; }
    if (wl_dom(t->page, 42, node, 0, 0, 0, 0)) { wl_sel_none(t->page); g_pageDrag = 3; return; }    /* a button is for pressing */
    wl_sel_start(t->page, x, y, vy, twice);
    g_pageWord = twice;
    g_pageDrag = 1;
}
static int page_move(TAB_STATE* t, int mx, int my)
{
    int x, y, vy;
    if (g_pageDrag == 3 || !t->page) return 0;
    if (g_pageDrag == 1 && mx - g_pageDownX < 4 && g_pageDownX - mx < 4 && my - g_pageDownY < 4 && g_pageDownY - my < 4) return 0;
    g_pageDrag = 2;
    if (my < g_rcView.top) t->scrollY = t->scrollY > 24 ? t->scrollY - 24 : 0;
    if (my > g_rcView.bottom) t->scrollY += 24;
    page_fresh(t);
    page_pos(t, mx, my, &x, &y, &vy);
    wl_sel_drag(t->page, x, y, vy);
    return 1;
}
static void page_up(TAB_STATE* t, int mx, int my, int ctrl)
{
    int drag = g_pageDrag;
    g_pageDrag = 0;
    if (!page_on(t)) return;
    if (drag == 1 && !g_pageWord) wl_sel_none(t->page);
    if (drag == 1 || drag == 3) { if (pt_in(&g_rcView, mx, my)) page_click(t, mx, my, ctrl); return; }
    if (drag == 2 && g_focus == FOC_PAGE) { int b = wl_control_node(t->page, wl_focus_control(t->page)); wl_focus_clear(t->page); g_focus = FOC_NONE; page_focus_moved(t, b); }
}
/* The mouse moved without a button; returns 1 if the page has to be painted */
static int page_hover(TAB_STATE* t, int mx, int my)
{
    int x, y, vy, r, node;
    if (wl_dirty(t->page)) return 0;
    page_pos(t, mx, my, &x, &y, &vy);
    if (!pt_in(&g_rcView, mx, my)) { node = 0; r = wl_hover(t->page, -1, -1, 0); }
    else { r = wl_hover(t->page, x, y, vy); node = t->pageRan ? wl_node_at(t->page, x, y, vy) : 0; }
    if (r) page_fresh(t);
    if (node != g_pageOver && t->pageRan)
    {
        g_pageOver = node;
        js_page_event(t->js, node, "hover", page_css_px(t, x), page_css_px(t, vy), 0, 0, 0);
        if (page_after_js(t)) r = 1;
    }
    return r;
}
static int page_wheel(TAB_STATE* t, int mx, int my, int dy)
{
    int x, y, vy;
    if (!pt_in(&g_rcView, mx, my)) return 0;
    page_fresh(t);
    page_pos(t, mx, my, &x, &y, &vy);
    return wl_wheel(t->page, x, y, vy, dy);
}

static int page_link_at(TAB_STATE* t, int mx, int my, char* out, int cap)
{
    int x, y, vy;
    out[0] = '\0';
    if (!pt_in(&g_rcView, mx, my)) return 0;
    page_pos(t, mx, my, &x, &y, &vy);
    return wl_hover_link(t->page, x, y, vy, out, cap);
}

/* ============================================================ keyboard and clipboard */
static void page_typed(TAB_STATE* t)
{
    int n = wl_control_node(t->page, wl_focus_control(t->page));
    g_pageEdited = n; g_caretBlink = 1;
    js_page_event(t->js, n, "input", 0, 0, 0, 0, 0);
    if (t->page) page_after_js(t);
}
static int g_pageKeyDown[256];      /* the page (pageSerial) that was told about the key going down */
/* Before anything else sees a key. Returns 1 if a script used it. */
static int page_key_script(TAB_STATE* t, int vk, int ctrl, int shift)
{
    int n;
    g_pageEat = 0;
    if (!t->pageRan) return 0;
    g_pageKeyDown[vk & 255] = t->pageSerial;
    n = wl_control_node(t->page, wl_focus_control(t->page));
    if (!n) n = wl_dom(t->page, 2, 0, 0, 0, 0, 0);
    g_pageEat = js_page_event(t->js, n, "keydown", 0, 0, vk == JG_KEY_HOME ? 36 : vk == JG_KEY_END ? 35 : vk >= 'A' && vk <= 'Z' && !shift ? vk + 32 : vk, ctrl, shift);
    if (page_after_js(t)) paint_all();
    return g_pageEat || !t->page;
}
/* A key was released. Not told to a page that did not see it go down: Enter in the address bar comes up in the new page */
static int page_key_up(TAB_STATE* t, int vk)
{
    int n;
    if (!t->pageRan || g_pageKeyDown[vk & 255] != t->pageSerial) return 0;
    g_pageKeyDown[vk & 255] = 0;
    n = wl_control_node(t->page, wl_focus_control(t->page));
    if (!n) n = wl_dom(t->page, 2, 0, 0, 0, 0, 0);
    js_page_event(t->js, n, "keyup", 0, 0, vk == JG_KEY_HOME ? 36 : vk == JG_KEY_END ? 35 : vk >= 'A' && vk <= 'Z' ? vk + 32 : vk, 0, 0);
    return page_after_js(t);
}
/* JG OS sends '$' and '#' with the numbers that Windows uses for Home and End, so those two are
 * never treated as keys: a password with them would be typed in the wrong order. */
static void page_edit_op(TAB_STATE* t, int key, int shift) { if (wl_edit_key(t->page, key, shift)) page_typed(t); }

static int page_key(TAB_STATE* t, int vk, int shift, JG_HANGUL_IME* ime)
{
    int kind = wl_edit_kind(t->page), before = wl_control_node(t->page, wl_focus_control(t->page)), cap = 0; WL_HIT hit;
    g_caretBlink = 1;
    if (vk == 0x09)
    {
        int y, vh = g_rcView.bottom - g_rcView.top;
        jg_ime_commit(ime);
        page_fresh(t);
        y = wl_focus_next(t->page, shift ? -1 : 1);
        if (y >= 0 && (y < t->scrollY + 20 || y > t->scrollY + vh - 50)) t->scrollY = y > vh / 3 ? y - vh / 3 : 0;
        g_focus = wl_focus_control(t->page) >= 0 ? FOC_PAGE : FOC_NONE;
        page_focus_moved(t, before);
        return 1;
    }
    if (g_focus != FOC_PAGE || !kind) return 0;
    if (vk == VK_ESCAPE) { jg_ime_commit(ime); wl_focus_clear(t->page); g_focus = FOC_NONE; page_focus_moved(t, before); return 1; }
    if (kind == 3)
    {
        if (vk == VK_UP || vk == VK_DOWN) { wl_list_step(t->page, vk == VK_UP ? -1 : 1); js_page_event(t->js, before, "change", 0, 0, 0, 0, 0); return 1; }
        if (vk != VK_RETURN && vk != 0x20) return 0;
        if (js_page_event(t->js, before, "click", 0, 0, 0, 0, 0) || !t->page) return 1;
        page_fresh(t);
        if (wl_activate(t->page, &hit)) page_hit(t, &hit, before, 0);
        if (t->page) page_after_js(t);
        return 1;
    }
    if (vk == VK_RETURN)
    {
        jg_ime_commit(ime);
        if (kind == 2) { wl_edit_insert(t->page, "\n"); page_typed(t); return 1; }
        page_edit_done(t);
        if (t->page)
        {
            /* Like a click on the first button that sends the form */
            int b = wl_default_button(t->page, wl_focus_control(t->page));
            if (b == -2) return 1;
            if (b >= 0 && js_page_event(t->js, wl_control_node(t->page, b), "click", 0, 0, 0, 0, 0)) { if (t->page) page_after_js(t); return 1; }
            if (t->page) page_submit(t, b >= 0 ? b : wl_focus_control(t->page));
            if (t->page) page_after_js(t);
        }
        return 1;
    }
    if (vk == VK_BACK)
    {
        if (wl_edit_selected(t->page)) { jg_ime_commit(ime); page_edit_op(t, 'B', 0); return 1; }
        char* buf = wl_edit_open(t->page, &cap); int len = buf ? (int)strlen(buf) : 0, had = len;
        if (buf && len > 0) jg_ime_backspace(ime, buf, cap, &len);
        wl_edit_close(t->page);
        if (had) page_typed(t);
        return 1;
    }
    int op = vk == VK_DELETE ? 'X' : vk == 0x25 ? 'L' : vk == 0x27 ? 'R' : vk == JG_KEY_HOME ? 'H' : vk == JG_KEY_END ? 'E' : vk == VK_UP ? 'U' : vk == VK_DOWN ? 'D' : 0;
    if (op) { jg_ime_commit(ime); page_edit_op(t, op, shift); }
    return 1;
}

static void page_char(TAB_STATE* t, int ch, int korean, JG_HANGUL_IME* ime)
{
    int cap = 0, len;
    if (g_pageEat) return;
    if (t->pageRan)
    {
        int no = js_page_event(t->js, wl_control_node(t->page, wl_focus_control(t->page)), "keypress", 0, 0, ch, 0, 0);
        if (page_after_js(t)) paint_all();
        if (no || !t->page) return;
    }
    if (wl_edit_secret(t->page)) korean = 0;        /* passwords are typed in Latin letters */
    if (wl_edit_selected(t->page)) jg_ime_commit(ime);
    char* buf = wl_edit_open(t->page, &cap);
    if (!buf) return;
    len = (int)strlen(buf);
    jg_ime_input_char(ime, buf, cap, &len, ch, korean);
    wl_edit_close(t->page);
    page_typed(t);
}

static void clip_put(TAB_STATE* t, const char* text)
{
    if (!OpenClipboard(g_hwnd)) return;
    EmptyClipboard(); SetClipboardData(CF_TEXT, (HANDLE)text); CloseClipboard();
    s_copy(t->status, "Copied", sizeof(t->status));
}
static char* page_selected(TAB_STATE* t)        /* malloc'd text of the selection, 0 if there is none */
{
    int n; char* s;
    page_fresh(t);
    n = wl_sel_text(t->page, 0, 0);
    if (n <= 0 || n > 2000000 || !(s = (char*)malloc((size_t)n + 1))) return 0;
    wl_sel_text(t->page, s, n + 1);
    return s;
}
static void page_copy(TAB_STATE* t, int cut)
{
    char buf[1100];
    if (wl_edit_selected(t->page)) { if (wl_edit_copy(t->page, buf, sizeof(buf), cut)) { clip_put(t, buf); if (cut) page_typed(t); } return; }
    char* s = page_selected(t);
    if (s) { clip_put(t, s); free(s); }
}
static void page_paste(TAB_STATE* t)
{
    if (!wl_edit_kind(t->page) || wl_edit_kind(t->page) == 3 || !OpenClipboard(g_hwnd)) return;
    const char* c = (const char*)GetClipboardData(CF_TEXT);
    if (c && c[0]) wl_edit_insert(t->page, c);
    CloseClipboard();
    if (c && c[0]) page_typed(t);
}
static void page_zoom(TAB_STATE* t, int dir)    /* 1 larger, -1 smaller, 0 normal */
{
    static const int step[] = { 50, 67, 75, 80, 90, 100, 110, 125, 150, 175, 200, 250, 300 };
    int z = t->pageZoom ? t->pageZoom : 100, n = (int)(sizeof(step) / sizeof(step[0])), to = 100, old = t->docHeight;
    if (dir > 0) { to = 300; for (int i = n - 1; i >= 0; i--) if (step[i] > z) to = step[i]; }
    if (dir < 0) { to = 50; for (int i = 0; i < n; i++) if (step[i] < z) to = step[i]; }
    t->pageZoom = to;
    page_layout(t, g_rcView.right - g_rcView.left - 2, g_rcView.bottom - g_rcView.top - 2);
    if (old > 0) t->scrollY = (int)((long long)t->scrollY * t->docHeight / old);
    snprintf(t->status, sizeof(t->status), "Zoom %d%%  (Ctrl+0: 100%%)", to);
}
/* Ctrl shortcuts that are about the page. Returns 1 if the key was used. */
static int page_ctrl(TAB_STATE* t, int vk, JG_HANGUL_IME* ime)
{
    if (vk == 0xBB || vk == '+' || vk == '=') page_zoom(t, 1);
    else if (vk == 0xBD || vk == '-') page_zoom(t, -1);
    else if (vk == '0') page_zoom(t, 0);
    else if (vk == 'A') { jg_ime_commit(ime); page_fresh(t); if (wl_edit_kind(t->page) && wl_edit_kind(t->page) < 3) wl_edit_key(t->page, 'A', 0); else wl_sel_all(t->page); }
    else if (vk == 'C') { jg_ime_commit(ime); page_copy(t, 0); }
    else if (vk == 'X') { jg_ime_commit(ime); if (wl_edit_selected(t->page)) page_copy(t, 1); }
    else if (vk == 'V') { jg_ime_commit(ime); page_paste(t); }
    else return 0;
    return 1;
}

/* ============================================================ menu of the right mouse button */
enum { CT_NEWTAB = 1, CT_COPYLINK, CT_IMAGE, CT_COPYIMAGE, CT_CUT, CT_COPY, CT_PASTE, CT_SEARCH, CT_BACK, CT_FORWARD, CT_RELOAD, CT_ALL, CT_SAVE, CT_SOURCE };
static RECT g_rcCtx;
static int  g_ctxId[16], g_ctxCount = 0;
static char g_ctxLink[MAX_URL], g_ctxImage[MAX_URL];

static void ctx_open(TAB_STATE* t, int mx, int my)
{
    int x, y, vy, n = 0; char src[MAX_URL]; char* sel;
    if (!pt_in(&g_rcView, mx, my)) return;
    page_fresh(t);
    page_pos(t, mx, my, &x, &y, &vy);
    g_ctxLink[0] = g_ctxImage[0] = '\0';
    if (wl_hover_link(t->page, x, y, vy, src, sizeof(src)) && !s_istarts(src, "javascript:")) { page_resolve(t, src, g_ctxLink, sizeof(g_ctxLink)); g_ctxId[n++] = CT_NEWTAB; g_ctxId[n++] = CT_COPYLINK; }
    if (wl_image_at(t->page, x, y, vy, src, sizeof(src)) && !s_istarts(src, "data:")) { page_resolve(t, src, g_ctxImage, sizeof(g_ctxImage)); g_ctxId[n++] = CT_IMAGE; g_ctxId[n++] = CT_COPYIMAGE; }
    int kind = page_is_editor(t, wl_node_at(t->page, x, y, vy)) ? wl_edit_kind(t->page) : 0;
    if (kind == 1 || kind == 2) { if (wl_edit_selected(t->page)) { g_ctxId[n++] = CT_CUT; g_ctxId[n++] = CT_COPY; } g_ctxId[n++] = CT_PASTE; }
    else if ((sel = page_selected(t))) { g_ctxId[n++] = CT_COPY; g_ctxId[n++] = CT_SEARCH; free(sel); }
    if (n == 0) { g_ctxId[n++] = CT_BACK; g_ctxId[n++] = CT_FORWARD; g_ctxId[n++] = CT_RELOAD; g_ctxId[n++] = CT_SAVE; g_ctxId[n++] = CT_SOURCE; }
    g_ctxId[n++] = CT_ALL;
    g_ctxCount = n; g_ctxOpen = 1;
    int w = 250, h = n * MENU_ROW_H + 6;
    if (mx + w > CLIENT_W) mx = CLIENT_W - w;
    if (my + h > CLIENT_H) my = CLIENT_H - h;
    set_rc(&g_rcCtx, mx, my, mx + w, my + h);
}
static void paint_ctx(HDC dc)
{
    static const char* const text[] = { "", "Open link in new tab", "Copy link address", "Open image in new tab", "Copy image address", "Cut", "Copy", "Paste", "Search Google for this", "Back", "Forward", "Reload", "Select all", "Save page", "View page source" };
    if (!g_ctxOpen) return;
    fill_box(dc, g_rcCtx.left, g_rcCtx.top, g_rcCtx.right, g_rcCtx.bottom, g_th.toolbarBg);
    draw_border(dc, g_rcCtx.left, g_rcCtx.top, g_rcCtx.right, g_rcCtx.bottom, g_th.accent);
    for (int i = 0; i < g_ctxCount; i++) draw_str(dc, g_rcCtx.left + 12, g_rcCtx.top + 7 + i * MENU_ROW_H, text[g_ctxId[i]], 28, g_th.btnText);
}
static void ctx_command(TAB_STATE* t, int id)
{
    char* s;
    if (id == CT_NEWTAB) { if (nav_allowed(t, g_ctxLink)) open_new_tab_ex(g_ctxLink, t->isPrivate); }
    else if (id == CT_COPYLINK) clip_put(t, g_ctxLink);
    else if (id == CT_IMAGE) { if (nav_allowed(t, g_ctxImage)) open_new_tab_ex(g_ctxImage, t->isPrivate); }
    else if (id == CT_COPYIMAGE) clip_put(t, g_ctxImage);
    else if (id == CT_CUT || id == CT_COPY) page_copy(t, id == CT_CUT);
    else if (id == CT_PASTE) page_paste(t);
    else if (id == CT_SEARCH && (s = page_selected(t)))
    {
        char q[100], enc[400], url[MAX_URL]; s_copy(q, s, sizeof(q)); free(s);
        url_encode(q, enc, sizeof(enc));
        snprintf(url, sizeof(url), "https://www.google.com/search?q=%s", enc);
        open_new_tab_ex(url, t->isPrivate);
    }
    else if (id == CT_BACK) tab_go_history(t, -1);
    else if (id == CT_FORWARD) tab_go_history(t, 1);
    else if (id == CT_RELOAD) { char u[MAX_URL]; s_copy(u, t->url, sizeof(u)); tab_navigate(t, u, 0); }
    else if (id == CT_ALL) { page_fresh(t); if (wl_edit_kind(t->page) == 1 || wl_edit_kind(t->page) == 2) wl_edit_key(t->page, 'A', 0); else wl_sel_all(t->page); }
    else if (id == CT_SAVE) do_save_file();
    else if (id == CT_SOURCE) { t->viewSource = 1; if (t->rawBody) parse_html_document(t, (const char*)t->rawBody, t->rawLen, 0, 0); }
}
/* A click while the menu is open */
static void ctx_click(TAB_STATE* t, int mx, int my)
{
    int row = (my - g_rcCtx.top - 3) / MENU_ROW_H;
    g_ctxOpen = 0;
    if (pt_in(&g_rcCtx, mx, my) && my >= g_rcCtx.top + 3 && row < g_ctxCount) ctx_command(t, g_ctxId[row]);
}

static void page_find(TAB_STATE* t, int dir)
{
    char u[256]; int o = 0;
    for (int i = 0; g_findQuery[i] && o < (int)sizeof(u) - 4; i++)
    {
        unsigned c = (unsigned char)g_findQuery[i];
        if (c < 0x80 || !g_findQuery[i + 1]) { u[o++] = (char)c; continue; }
        unsigned v = jg_euckr_to_ucs((unsigned short)(c << 8 | (unsigned char)g_findQuery[++i]));
        if (v < 0x800) { u[o++] = '?'; continue; }
        u[o++] = (char)(0xE0 | v >> 12); u[o++] = (char)(0x80 | (v >> 6 & 63)); u[o++] = (char)(0x80 | (v & 63));
    }
    u[o] = '\0';
    g_findCurLine = dir ? g_findCurLine + dir : 0;
    int y = wl_find(t->page, u, g_findCurLine, &g_findTotal);
    if (y >= 0) { t->scrollY = y > 80 ? y - 80 : 0; g_findCurLine = (g_findCurLine % g_findTotal + g_findTotal) % g_findTotal; }
}

static void page_toggle(TAB_STATE* t)
{
    if (s_istrstr(t->url, "youtube.com/")) { g_engineOn = !g_engineOn; if (g_focus == FOC_PAGE) g_focus = FOC_NONE; tab_navigate(t, t->url, 0); return; }
    int web = t->rawBody && s_istarts(t->contentType, "text/html") && !s_istrstr(t->contentType, "built-in") && !t->isNaverPortal && !t->isWebtoonPortal && !t->isModernPage;
    g_engineOn = !g_engineOn;
    g_findCurLine = -1;
    if (g_focus == FOC_PAGE) g_focus = FOC_NONE;
    /* The scripts belong to one of the views: they start again in the other one */
    if (web && !t->viewSource)
    {
        if (g_engineOn) page_open(t); else page_drop(t);
        parse_html_document(t, (const char*)t->rawBody, t->rawLen, 0, 0);
    }
    else if (!t->isNaverPortal && !t->isWebtoonPortal && !t->isModernPage) doc_compute_layout(t);
    s_copy(t->status, g_engineOn ? "Page view: new layout (Ctrl+E to switch)" : "Page view: line view (Ctrl+E to switch)", sizeof(t->status));
}

#endif /* __WEB_VIEW_H__ */
