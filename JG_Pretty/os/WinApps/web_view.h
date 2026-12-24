/*
 * web_view.h - connects the page engine (web_layout.c) to webbrowser.c.
 *
 * Pages from the web are shown by the engine. The older line view stays available
 * (Ctrl+E or the menu): it runs scripts and plays video, which the engine cannot do yet.
 * Included by webbrowser.c after the drawing helpers (single translation unit).
 */
#ifndef __WEB_VIEW_H__
#define __WEB_VIEW_H__

#define PAGE_IMG_KIND   1000            /* + page number: images of a page that is gone are dropped */
#define PAGE_CSS_BUDGET 8000            /* ms for all style sheets of a page */

static int    g_engineOn = 1;
static DWORD* g_pageBuf = 0;
static int    g_pageBufW = 0, g_pageBufH = 0;
static char   g_pageHover[MAX_URL];

static int page_on(const TAB_STATE* t)
{
    return t && t->page && g_engineOn && !t->viewSource && !g_readerMode && !t->isNaverPortal && !t->isWebtoonPortal && !t->isModernPage &&
           !(t->video && wv_mode(t->video) != WV_MODE_NONE);
}

static void page_drop(TAB_STATE* t)
{
    if (!t->page) return;
    par_cancel_tab_kind(t, PAGE_IMG_KIND + (t->pageSerial & 0xFFFF));
    wl_destroy(t->page);
    t->page = 0;
    g_pageHover[0] = '\0';
    if (g_focus == FOC_PAGE) g_focus = FOC_NONE;
}

static void page_resolve(TAB_STATE* t, const char* href, char* out, int cap)
{
    char base[MAX_URL];
    if (wl_base(t->page)[0]) resolve_rel_url(t->url, wl_base(t->page), base, sizeof(base));
    else s_copy(base, t->url, sizeof(base));
    resolve_rel_url(base, href, out, cap);
}

/* Builds the page from t->rawBody and fetches its style sheets */
static void page_open(TAB_STATE* t)
{
    char href[MAX_URL], url[MAX_URL];
    page_drop(t);
    if (!g_engineOn || t->viewSource || !t->rawBody) return;
    t->page = wl_create((const char*)t->rawBody, t->rawLen, g_darkMode);
    if (!t->page) return;
    t->pageSerial++;
    t->pageFrag[0] = '\0';
    const char* frag = strchr(t->url, '#');
    if (frag) s_copy(t->pageFrag, frag + 1, sizeof(t->pageFrag));
    DWORD start = GetTickCount();
    for (int i = 0; wl_sheet_url(t->page, i, href, sizeof(href)); i++)
    {
        if (!href[0]) continue;         /* inside the page */
        DWORD used = GetTickCount() - start;
        if (used >= PAGE_CSS_BUDGET) break;
        page_resolve(t, href, url, sizeof(url));
        if (!s_istarts(url, "http") || net_is_blocked(url)) continue;
        HTTP_RESP* r = (HTTP_RESP*)calloc(1, sizeof(HTTP_RESP));
        if (!r) break;
        DWORD left = PAGE_CSS_BUDGET - used;
        if (http_fetch(url, 0, r, left < 4000 ? left : 4000) && r->body && r->statusCode == 200)
            wl_sheet_set(t->page, i, (const char*)r->body, r->bodyLen);
        if (r->body) free(r->body);
        free(r);
    }
}

static void page_layout(TAB_STATE* t, int w, int h)
{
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
    wl_paint(t->page, g_pageBuf, w, h, w, t->scrollY, g_focus == FOC_PAGE && g_caretBlink);
    BITMAPINFO bi; memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    StretchDIBits(dc, g_rcView.left + 1, g_rcView.top + 1, w, h, 0, 0, w, h, g_pageBuf, &bi, 0, SRCCOPY);
}

static void page_img_done(TAB_STATE* t, int kind, int idx, int ok, int w, int h, BYTE* bgra, const char* fmt, const char* tlsInfo, int tlsVer)
{
    (void)fmt; (void)tlsInfo; (void)tlsVer;
    if (!t->page || kind != PAGE_IMG_KIND + (t->pageSerial & 0xFFFF)) { if (bgra) free(bgra); return; }
    if (!ok && bgra) { free(bgra); bgra = 0; }
    wl_image_set(t->page, idx, w, h, ok ? bgra : 0);
    t->pageNews = 1;
}

/* "data:image/...;base64,..." */
static void page_img_data(TAB_STATE* t, int idx, const char* src)
{
    const char* comma = strchr(src, ',');
    img_u8* raw = 0; img_u32 rawLen = 0; int w = 0, h = 0; img_u8* bgra = 0; const char* fmt = "?";
    if (comma && s_istrstr(src, ";base64") && img_base64_decode(comma + 1, (img_u32)strlen(comma + 1), &raw, &rawLen) && raw)
        img_decode_any(raw, rawLen, 1024, RGB_W32(255, 255, 255), &w, &h, &bgra, &fmt);
    if (raw) free(raw);
    wl_image_set(t->page, idx, w, h, bgra);
}

/* From the timer: loads images; returns 1 when the page has to be painted */
static int page_tick(TAB_STATE* t, DWORD now)
{
    char src[MAX_URL], url[MAX_URL], ref[MAX_URL + 16]; int idx, rx = 0, kind;
    if (!page_on(t)) return 0;
    kind = PAGE_IMG_KIND + (t->pageSerial & 0xFFFF);
    while (par_free_slot_idx() >= 0 && (idx = wl_image_next(t->page, src, sizeof(src))) >= 0)
    {
        if (s_istarts(src, "data:")) { page_img_data(t, idx, src); t->pageNews = 1; continue; }
        page_resolve(t, src, url, sizeof(url));
        if (!s_istarts(url, "http") || net_is_blocked(url)) { wl_image_set(t->page, idx, 0, 0, 0); t->pageNews = 1; continue; }
        ref[0] = '\0';
        if (strlen(t->url) < 170) snprintf(ref, sizeof(ref), "Referer: %s\r\n", t->url);
        if (par_submit(t, kind, idx, url, ref, 1024, RGB_W32(255, 255, 255), 8000, page_img_done) < 0) { wl_image_retry(t->page, idx); break; }
    }
    if (par_has_active(t, kind)) par_step_all(&rx);
    /* Several images in a row share one layout */
    if (!t->pageNews || (par_has_active(t, kind) && now - t->pagePaintTick < 200)) return 0;
    t->pageNews = 0; t->pagePaintTick = now;
    return 1;
}

static void page_pos(const TAB_STATE* t, int mx, int my, int* x, int* y, int* vy)
{
    *x = mx - g_rcView.left - 1; *vy = my - g_rcView.top - 1; *y = *vy + t->scrollY;
}

static void page_follow(TAB_STATE* t, const char* href, int newTab)
{
    char url[MAX_URL];
    if (href[0] == '#')
    {
        int y = href[1] ? wl_anchor_y(t->page, href + 1) : 0;
        if (y >= 0) t->scrollY = y;
        return;
    }
    if (s_istarts(href, "javascript:"))
    {
        if (t->js) js_eval(t->js, href + 11, (int)strlen(href + 11), 0, 0);
        return;
    }
    page_resolve(t, href, url, sizeof(url));
    if (!newTab) content_navigate(t, url);
    else if (nav_allowed(t, url)) open_new_tab_ex(url, t->isPrivate);
}

static void page_send_form(TAB_STATE* t, int control)
{
    char action[MAX_URL], url[MAX_URL], target[MAX_URL], data[4096]; int post = 0;
    if (!wl_submit(t->page, control, action, sizeof(action), data, sizeof(data), &post, url_encode))
    {
        s_copy(t->status, "The form was not sent: too much data, or no form", sizeof(t->status));
        return;
    }
    if (action[0]) page_resolve(t, action, url, sizeof(url)); else s_copy(url, t->url, sizeof(url));
    char* hash = strchr(url, '#'); if (hash) *hash = '\0';
    if (!nav_allowed(t, url)) { s_copy(t->status, "Blocked: a web page may not open local files or browser actions", sizeof(t->status)); return; }
    if (post) { tab_navigate_ex(t, url, 1, data); return; }
    if (action[0] == '\0') { char* q = strchr(url, '?'); if (q) *q = '\0'; }
    if (strlen(url) + strlen(data) + 2 > sizeof(target)) { s_copy(t->status, "The form was not sent: the address would be too long", sizeof(t->status)); return; }
    snprintf(target, sizeof(target), "%s%c%s", url, strchr(url, '?') ? '&' : '?', data);
    tab_navigate_ex(t, target, 1, 0);
}

static void page_click(TAB_STATE* t, int mx, int my)
{
    WL_HIT hit; int x, y, vy;
    page_pos(t, mx, my, &x, &y, &vy);
    wl_click(t->page, x, y, vy, &hit);
    g_focus = wl_focus_control(t->page) >= 0 ? FOC_PAGE : FOC_NONE;
    g_caretBlink = 1;
    if (hit.type == WL_HIT_LINK) page_follow(t, hit.href, 0);
    else if (hit.type == WL_HIT_SUBMIT) page_send_form(t, hit.control);
}

static int page_link_at(TAB_STATE* t, int mx, int my, char* out, int cap)
{
    int x, y, vy;
    out[0] = '\0';
    if (!pt_in(&g_rcView, mx, my)) return 0;
    page_pos(t, mx, my, &x, &y, &vy);
    return wl_hover_link(t->page, x, y, vy, out, cap);
}

static void page_key(TAB_STATE* t, int vk, JG_HANGUL_IME* ime)
{
    int cap = 0, ctl = wl_focus_control(t->page); char* buf = wl_focus_buffer(t->page, &cap);
    if (!buf) { g_focus = FOC_NONE; return; }
    int len = (int)strlen(buf);
    if (vk == VK_RETURN) { jg_ime_commit(ime); page_send_form(t, ctl); }
    else if (vk == VK_ESCAPE) { jg_ime_commit(ime); wl_focus_clear(t->page); g_focus = FOC_NONE; }
    else if (vk == VK_BACK && len > 0) jg_ime_backspace(ime, buf, cap, &len);
}

static void page_char(TAB_STATE* t, int ch, int korean, JG_HANGUL_IME* ime)
{
    int cap = 0; char* buf = wl_focus_buffer(t->page, &cap);
    int len = buf ? (int)strlen(buf) : 0;
    if (buf) jg_ime_input_char(ime, buf, cap, &len, ch, korean);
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
    g_engineOn = !g_engineOn;
    g_findCurLine = -1;
    if (g_focus == FOC_PAGE) g_focus = FOC_NONE;
    if (g_engineOn && !t->page && t->rawBody && s_istarts(t->contentType, "text/html") && !s_istrstr(t->contentType, "built-in")) page_open(t);
    if (!page_on(t) && !t->isNaverPortal && !t->isWebtoonPortal && !t->isModernPage) doc_compute_layout(t);
    s_copy(t->status, g_engineOn ? "Page view: new layout (Ctrl+E to switch)" : "Page view: line view with scripts (Ctrl+E to switch)", sizeof(t->status));
}

#endif /* __WEB_VIEW_H__ */
