/*
 * modern_pages.h - Modern Graphical UI Views for JG Browser Pro v6
 *   1) MP_VIEW_HOME       : Modern New-Tab Dashboard (Multi-Engine Search, 8 Speed-Dial Tiles, Bookmarks & History Cards)
 *   2) MP_VIEW_GOOGLE_HOME: Modern Google Web & Google Images Home (4-Color Logo, Rounded Pill Omnibox, Quick Chips)
 *   3) MP_VIEW_WEB_SEARCH : Modern Card-Based Web Search for Google (google.com/search) & Naver (search.naver.com)
 */
#ifndef JG_MODERN_PAGES_H
#define JG_MODERN_PAGES_H

enum {
    MP_VIEW_HOME = 0,
    MP_VIEW_GOOGLE_HOME,
    MP_VIEW_WEB_SEARCH
};

enum {
    MPH_NONE = 0,
    MPH_URL,
    MPH_SEARCH_INPUT,
    MPH_SEARCH_SUBMIT,
    MPH_IME_TOGGLE,
    MPH_ENGINE_SEL
};

typedef struct {
    RECT rc;
    int  kind;
    int  arg;
    char url[MAX_URL];
} MP_HIT;

typedef struct {
    char title[112];
    char url[MAX_URL];
    char cite[112];
    char snip[280];
} MP_SEARCH_CARD;

typedef struct MODERN_PAGE_TAG {
    int            viewMode;    /* MP_VIEW_* */
    int            searchBrand; /* 0=Google, 1=NAVER, 2=YouTube, 3=Webtoon, 4=Images */
    int            isImgHome;
    char           queryEk[128];
    char           queryRaw[256];
    int            firstRank;

    int            thumbCount;
    int            thumbSlots[4];
    char           thumbTitles[4][64];
    char           thumbViewUrls[4][MAX_URL];

    int            resCount;
    MP_SEARCH_CARD results[12];

    int            hitCount;
    MP_HIT         hits[160];
} MODERN_PAGE;

static void mp_add_hit(MODERN_PAGE* mp, int l, int t, int r, int b, int kind, int arg, const char* url)
{
    if (!mp || mp->hitCount >= 160) return;
    if (b <= g_rcView.top + 1 || t >= g_rcView.bottom - 1) return;
    if (t < g_rcView.top + 1) t = g_rcView.top + 1;
    if (b > g_rcView.bottom - 1) b = g_rcView.bottom - 1;
    if (r <= l || b <= t) return;
    MP_HIT* h = &mp->hits[mp->hitCount++];
    set_rc(&h->rc, l, t, r, b);
    h->kind = kind;
    h->arg = arg;
    if (url && url[0]) s_copy(h->url, url, MAX_URL);
    else h->url[0] = '\0';
}

/* Rounded pill box clipped strictly inside g_rcView */
static void mp_pill(HDC dc, int l, int t, int r, int b, DWORD bg, DWORD border)
{
    if (r - l < 4 || b - t < 4) { nv_fill(dc, l, t, r, b, bg); return; }
    nv_fill(dc, l + 1, t, r - 1, b, bg);
    nv_fill(dc, l, t + 1, r, b - 1, bg);
    nv_hline(dc, l + 1, r - 1, t, border);
    nv_hline(dc, l + 1, r - 1, b - 1, border);
    nv_vline(dc, l, t + 1, b - 1, border);
    nv_vline(dc, r - 1, t + 1, b - 1, border);
}

static void mp_sync_engine_form(TAB_STATE* t, int engineIdx, const char* initVal)
{
    t->formCount = 0;
    if (engineIdx == 4) /* Google Images */
    {
        DOC_FORM* fh = &t->forms[t->formCount++];
        memset(fh, 0, sizeof(*fh));
        fh->kind = FC_HIDDEN; fh->formGroup = 1;
        s_copy(fh->action, "https://www.google.com/search", MAX_URL);
        s_copy(fh->name, "tbm", 48);
        s_copy(fh->value, "isch", 128);
    }

    int fi = t->formCount++;
    DOC_FORM* ft = &t->forms[fi];
    memset(ft, 0, sizeof(*ft));
    ft->kind = FC_TEXT; ft->formGroup = 1;

    int si = t->formCount++;
    DOC_FORM* fs = &t->forms[si];
    memset(fs, 0, sizeof(*fs));
    fs->kind = FC_SUBMIT; fs->formGroup = 1;

    if (engineIdx == 1) /* NAVER */
    {
        s_copy(ft->action, "https://search.naver.com/search.naver", MAX_URL);
        s_copy(ft->name, "query", 48);
        naver_u8("네이버 통합검색어를 입력하세요...", ft->placeholder, sizeof(ft->placeholder));
    }
    else if (engineIdx == 2) /* YouTube */
    {
        s_copy(ft->action, "https://www.youtube.com/results", MAX_URL);
        s_copy(ft->name, "search_query", 48);
        naver_u8("YouTube 동영상 검색어를 입력하세요...", ft->placeholder, sizeof(ft->placeholder));
    }
    else if (engineIdx == 3) /* Naver Webtoon */
    {
        s_copy(ft->action, "https://comic.naver.com/search", MAX_URL);
        s_copy(ft->name, "keyword", 48);
        naver_u8("네이버 웹툰 제목/작가를 검색하세요...", ft->placeholder, sizeof(ft->placeholder));
    }
    else if (engineIdx == 4) /* Images */
    {
        s_copy(ft->action, "https://www.google.com/search", MAX_URL);
        s_copy(ft->name, "q", 48);
        naver_u8("고화질 이미지 검색어를 입력하세요...", ft->placeholder, sizeof(ft->placeholder));
    }
    else /* Google */
    {
        s_copy(ft->action, "https://www.google.com/search", MAX_URL);
        s_copy(ft->name, "q", 48);
        naver_u8("Google 검색 또는 URL을 입력하세요...", ft->placeholder, sizeof(ft->placeholder));
    }
    s_copy(fs->action, ft->action, MAX_URL);
    naver_u8("검색", fs->label, sizeof(fs->label));
    if (initVal && initVal[0]) s_copy(ft->value, initVal, sizeof(ft->value));
}

static MODERN_PAGE* mp_prepare_tab(TAB_STATE* t, const char* url, const char* titleU8)
{
    t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
    tab_free_images(t);
    if (t->video) wv_close(t->video);
    if (t->js) js_reset(t->js);
    t->jsConsoleOpen = 0;
    t->scrollY = 0;
    t->isNaverPortal = 0;
    t->isWebtoonPortal = 0;
    if (t->webtoon) wt_free_cuts(t->webtoon);
    if (url && url[0]) s_copy(t->url, url, MAX_URL);
    naver_u8(titleU8, t->title, MAX_TITLE);

    if (!t->modern) t->modern = (MODERN_PAGE*)calloc(1, sizeof(MODERN_PAGE));
    else memset(t->modern, 0, sizeof(MODERN_PAGE));
    if (t->modern)
    {
        t->isModernPage = 1;
        for (int i = 0; i < 4; i++) t->modern->thumbSlots[i] = -1;
    }
    return t->modern;
}

static void load_modern_home(TAB_STATE* t)
{
    MODERN_PAGE* mp = mp_prepare_tab(t, "about:home", "새 탭 - JG Browser Pro v6");
    if (!mp) return;
    mp->viewMode = MP_VIEW_HOME;
    mp->searchBrand = 0;
    mp_sync_engine_form(t, 0, "");
    t->httpStatus = 200;
    t->tlsVer = 0;
    t->tlsInfo[0] = '\0';
    t->docHeight = 860;
    s_copy(t->status, "Ready | JG Browser Pro v6 (TLS 1.3 + QuickJS ES2023 + H.264/AAC VisionOS + Hangul IME)", sizeof(t->status));
    if (t == g_tabs[g_activeTab]) { sync_url_bar_from_active(); paint_all(); }
}

static void load_modern_google_home(TAB_STATE* t, int isImgMode)
{
    const char* u = isImgMode ? "https://www.google.com/imghp?hl=en" : "https://www.google.com/?hl=en";
    MODERN_PAGE* mp = mp_prepare_tab(t, u, isImgMode ? "Google 이미지" : "Google");
    if (!mp) return;
    mp->viewMode = MP_VIEW_GOOGLE_HOME;
    mp->isImgHome = isImgMode ? 1 : 0;
    mp->searchBrand = isImgMode ? 4 : 0;
    mp_sync_engine_form(t, mp->searchBrand, "");
    t->httpStatus = 200;
    t->tlsVer = 0x0304;
    s_copy(t->tlsInfo, "TLS 1.3", sizeof(t->tlsInfo));
    t->docHeight = 680;
    s_copy(t->status, isImgMode ? "TLS 1.3 | Google Images Home" : "TLS 1.3 | Google Search Home", sizeof(t->status));
    if (t == g_tabs[g_activeTab]) { sync_url_bar_from_active(); paint_all(); }
}

static int mp_has_non_ascii(const char* s)
{
    for (int i = 0; s && s[i]; i++)
        if (((unsigned char)s[i]) >= 0x80U) return 1;
    return 0;
}

static void load_modern_web_search(TAB_STATE* t, const char* rawQuery, int first, int isNaverBrand)
{
    if (first < 1) first = 1;
    char dispQ[128];
    jg_utf8_to_euckr_copy(rawQuery ? rawQuery : "", rawQuery ? (unsigned int)strlen(rawQuery) : 0U, dispQ, sizeof(dispQ));
    if (!dispQ[0] && rawQuery) s_copy(dispQ, rawQuery, sizeof(dispQ));

    char encQ[256];
    url_encode(rawQuery ? rawQuery : "", encQ, sizeof(encQ));
    char pageUrl[MAX_URL];
    if (isNaverBrand)
    {
        if (first > 1) snprintf(pageUrl, sizeof(pageUrl), "https://search.naver.com/search.naver?query=%s&first=%d", encQ, first);
        else snprintf(pageUrl, sizeof(pageUrl), "https://search.naver.com/search.naver?query=%s", encQ);
    }
    else
    {
        if (first > 1) snprintf(pageUrl, sizeof(pageUrl), "https://www.google.com/search?q=%s&first=%d", encQ, first);
        else snprintf(pageUrl, sizeof(pageUrl), "https://www.google.com/search?q=%s", encQ);
    }

    MODERN_PAGE* mp = mp_prepare_tab(t, pageUrl, isNaverBrand ? "NAVER 통합검색" : "Google 검색");
    if (!mp) return;
    mp->viewMode = MP_VIEW_WEB_SEARCH;
    mp->searchBrand = isNaverBrand ? 1 : 0;
    mp->firstRank = first;
    s_copy(mp->queryEk, dispQ, sizeof(mp->queryEk));
    s_copy(mp->queryRaw, rawQuery ? rawQuery : "", sizeof(mp->queryRaw));
    snprintf(t->title, MAX_TITLE, "%s - %s", dispQ, isNaverBrand ? "NAVER" : "Google");
    mp_sync_engine_form(t, mp->searchBrand, dispQ);
    t->docHeight = 1280;
    snprintf(t->status, sizeof(t->status), "Searching '%s'...", dispQ);
    if (t == g_tabs[g_activeTab]) { sync_url_bar_from_active(); paint_all(); }

    /* Fetch clean SSR web search results (use Korean locale automatically for Korean queries!) */
    int isKr = mp_has_non_ascii(dispQ) || isNaverBrand;
    char fetchUrl[MAX_URL];
    snprintf(fetchUrl, sizeof(fetchUrl), "https://www.bing.com/search?q=%s&first=%d&setlang=%s&cc=%s",
             encQ, first, isKr ? "ko" : "en", isKr ? "KR" : "US");

    HTTP_RESP* resp = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!resp) return;
    if (http_fetch(fetchUrl, 0, resp, 8500) && resp->body && resp->bodyLen > 128)
    {
        if (t->rawBody) free(t->rawBody);
        t->rawBody = resp->body; t->rawLen = resp->bodyLen;
        t->httpStatus = resp->statusCode;
        t->tlsVer = resp->tlsVer;
        s_copy(t->tlsInfo, resp->tlsInfo, sizeof(t->tlsInfo));
        s_copy(t->contentType, resp->contentType, sizeof(t->contentType));
        s_copy(t->headers, resp->headers, sizeof(t->headers));

        const char* html = (const char*)t->rawBody;
        DWORD len = t->rawLen;
        DWORD p = 0;
        while (p + 20 < len && mp->resCount < 12)
        {
            const char* li = s_istrstr(html + p, "class=\"b_algo\"");
            if (!li) break;
            DWORD liOff = (DWORD)(li - html);
            const char* liEnd = s_istrstr(li, "</li>");
            DWORD blockLen = liEnd ? (DWORD)(liEnd - li) : (len - liOff);
            if (blockLen > 14000) blockLen = 14000;
            p = liOff + blockLen;

            const char* h2 = s_istrstr(li, "<h2");
            if (!h2 || (DWORD)(h2 - li) >= blockLen) continue;
            const char* aTag = s_istrstr(h2, "<a ");
            if (!aTag || (DWORD)(aTag - li) >= blockLen) continue;
            const char* aGt = strchr(aTag, '>');
            const char* aEnd = aGt ? s_istrstr(aGt + 1, "</a>") : 0;
            if (!aGt || !aEnd || (DWORD)(aEnd - li) >= blockLen) continue;

            char aOpen[1024];
            DWORD aOpenLen = (DWORD)(aGt - aTag);
            if (aOpenLen >= sizeof(aOpen)) aOpenLen = sizeof(aOpen) - 1;
            memcpy(aOpen, aTag, aOpenLen); aOpen[aOpenLen] = '\0';

            char rawHref[MAX_URL], realHref[MAX_URL], titleTxt[112];
            if (!extract_attr(aOpen, "href", rawHref, sizeof(rawHref)) || !rawHref[0]) continue;
            unwrap_redirect_url(rawHref, realHref, sizeof(realHref));
            strip_html_to_ascii(aGt + 1, (DWORD)(aEnd - (aGt + 1)), titleTxt, sizeof(titleTxt));
            if (!titleTxt[0]) s_copy(titleTxt, realHref, sizeof(titleTxt));

            MP_SEARCH_CARD* sc = &mp->results[mp->resCount++];
            memset(sc, 0, sizeof(*sc));
            s_copy(sc->title, titleTxt, sizeof(sc->title));
            s_copy(sc->url, realHref, sizeof(sc->url));

            const char* ct = s_istrstr(li, "<cite");
            if (ct && (DWORD)(ct - li) < blockLen)
            {
                const char* cGt = strchr(ct, '>');
                const char* cEnd = cGt ? s_istrstr(cGt + 1, "</cite>") : 0;
                if (cGt && cEnd && (DWORD)(cEnd - li) < blockLen)
                    strip_html_to_ascii(cGt + 1, (DWORD)(cEnd - (cGt + 1)), sc->cite, sizeof(sc->cite));
            }
            if (!sc->cite[0]) s_copy(sc->cite, realHref, sizeof(sc->cite));

            const char* pTag = s_istrstr(aEnd, "<p");
            if (pTag && (DWORD)(pTag - li) < blockLen)
            {
                const char* pGt = strchr(pTag, '>');
                const char* pEnd = pGt ? s_istrstr(pGt + 1, "</p>") : 0;
                if (pGt && pEnd && (DWORD)(pEnd - li) < blockLen)
                    strip_html_to_ascii(pGt + 1, (DWORD)(pEnd - (pGt + 1)), sc->snip, sizeof(sc->snip));
            }
        }
    }
    else
    {
        if (resp->body) free(resp->body);
    }
    free(resp);
    if (t == g_tabs[g_activeTab]) paint_all();

    /* Page 1: Also load 4 real thumbnail images for the top Visual Image Strip */
    if (first == 1)
    {
        char imgFetch[MAX_URL];
        snprintf(imgFetch, sizeof(imgFetch),
                 "https://www.bing.com/images/async?q=%s&first=1&count=8&adlt=moderate", encQ);
        HTTP_RESP* ir = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
        if (ir)
        {
            if (http_fetch(imgFetch, 0, ir, 5000) && ir->body && ir->bodyLen > 100)
            {
                IMG_RESULT_ITEM prevItems[4];
                int nPrev = parse_bing_image_results((const char*)ir->body, ir->bodyLen, prevItems, 4);
                for (int c = 0; c < nPrev && c < 4 && t->imageCount < MAX_IMAGES; c++)
                {
                    int slot = t->imageCount++;
                    DOC_IMAGE* im = &t->images[slot];
                    memset(im, 0, sizeof(*im));
                    rewrite_bing_thumb_url(prevItems[c].turl, im->src, MAX_URL, 240, 160);
                    s_copy(im->alt, prevItems[c].title, 64);
                    im->hasBlendBg = 1;
                    im->blendBg = RGB_W32(244, 246, 250);
                    mp->thumbSlots[c] = slot;
                    s_copy(mp->thumbTitles[c], prevItems[c].title, 64);
                    build_imgview_url(&prevItems[c], dispQ, mp->thumbViewUrls[c], MAX_URL);
                    mp->thumbCount++;
                    load_inline_image(t, slot);
                    if (t == g_tabs[g_activeTab] && (c == 1 || c + 1 == nPrev)) paint_all();
                }
            }
            if (ir->body) free(ir->body);
            free(ir);
        }
    }

    snprintf(t->status, sizeof(t->status), "%s | %s Search: '%s' (%d results)",
             t->tlsInfo[0] ? t->tlsInfo : "TLS 1.3", isNaverBrand ? "NAVER" : "Google", dispQ, mp->resCount);
    if (t == g_tabs[g_activeTab]) paint_all();
}

static void mp_draw_google_wordmark(HDC dc, int cx, int y)
{
    /* Iconic 6-letter 4-color Google wordmark */
    static const struct { const char* ch; DWORD col; } gLetters[6] = {
        { "G", RGB_W32(66, 133, 244) },
        { "o", RGB_W32(234, 67, 53)  },
        { "o", RGB_W32(251, 188, 5)  },
        { "g", RGB_W32(66, 133, 244) },
        { "l", RGB_W32(52, 168, 83)  },
        { "e", RGB_W32(234, 67, 53)  }
    };
    int startX = cx - 48;
    for (int i = 0; i < 6; i++)
    {
        int lx = startX + i * 16;
        nv_str_ek(dc, lx, y, gLetters[i].ch, 2, gLetters[i].col, 1);
        nv_str_ek(dc, lx, y + 1, gLetters[i].ch, 2, gLetters[i].col, 1);
    }
}

static void mp_draw_search_omnibox(HDC dc, TAB_STATE* t, MODERN_PAGE* mp,
                                   int bx, int by, int bw, int bh, DWORD accentCol, DWORD cCard, DWORD cInk, DWORD cMuted, DWORD cBorder)
{
    int focused = (g_focus == FOC_FORM);
    mp_pill(dc, bx, by, bx + bw, by + bh, cCard, focused ? accentCol : cBorder);
    if (focused) nv_border(dc, bx + 1, by + 1, bx + bw - 1, by + bh - 1, accentCol);

    /* Left Brand Badge inside pill */
    static const char* kBadges[5] = { "G", "N", "YT", "W", "IM" };
    static const DWORD kCols[5] = {
        RGB_W32(66, 133, 244), RGB_W32(3, 199, 90), RGB_W32(239, 68, 68),
        RGB_W32(0, 210, 96),   RGB_W32(139, 92, 246)
    };
    int bi = (mp->searchBrand >= 0 && mp->searchBrand < 5) ? mp->searchBrand : 0;
    mp_pill(dc, bx + 10, by + 8, bx + 42, by + bh - 8, kCols[bi], kCols[bi]);
    nv_str_center_ek(dc, bx + 10, bx + 42, by + (bh - CHAR_H) / 2, kBadges[bi], RGB_W32(255, 255, 255), 1);

    int textIdx = (mp->searchBrand == 4 && t->formCount >= 2) ? 1 : 0;
    DOC_FORM* fm = (textIdx < t->formCount) ? &t->forms[textIdx] : 0;
    int ix1 = bx + 52, ix2 = bx + bw - 124;
    if (fm && fm->value[0])
        nv_str_ek(dc, ix1, by + (bh - CHAR_H) / 2, fm->value, (ix2 - ix1) / CHAR_W, cInk, 1);
    else if (fm)
        nv_str_ek(dc, ix1, by + (bh - CHAR_H) / 2, fm->placeholder, (ix2 - ix1) / CHAR_W, cMuted, 0);

    if (focused && g_caretBlink && fm)
    {
        int cx = ix1 + (int)strlen(fm->value) * CHAR_W;
        if (cx < ix2 - 3) nv_fill(dc, cx, by + 13, cx + 2, by + bh - 13, accentCol);
    }
    mp_add_hit(mp, ix1 - 6, by + 4, ix2, by + bh - 4, MPH_SEARCH_INPUT, textIdx, 0);

    /* [한글/영문] IME pill + [검색] submit pill */
    int kr = JG_ImeIsKorean();
    mp_pill(dc, ix2 + 4, by + 10, ix2 + 48, by + bh - 10,
            kr ? RGB_W32(230, 250, 238) : (g_darkMode ? RGB_W32(30, 41, 59) : RGB_W32(241, 245, 249)),
            kr ? RGB_W32(3, 199, 90) : cBorder);
    nv_str_center_u8(dc, ix2 + 4, ix2 + 48, by + (bh - CHAR_H) / 2,
                     kr ? "한글" : "영문", kr ? RGB_W32(2, 160, 72) : cMuted, 1);
    mp_add_hit(mp, ix2 + 4, by + 8, ix2 + 48, by + bh - 8, MPH_IME_TOGGLE, textIdx, 0);

    mp_pill(dc, bx + bw - 68, by + 8, bx + bw - 8, by + bh - 8, accentCol, accentCol);
    nv_str_center_u8(dc, bx + bw - 68, bx + bw - 8, by + (bh - CHAR_H) / 2, "검색", RGB_W32(255, 255, 255), 1);
    mp_add_hit(mp, bx + bw - 68, by + 8, bx + bw - 8, by + bh - 8, MPH_SEARCH_SUBMIT, textIdx, 0);
}

static void paint_modern_page(HDC dc, TAB_STATE* t)
{
    MODERN_PAGE* mp = t ? t->modern : 0;
    if (!mp) return;
    mp->hitCount = 0;

    int dark = g_darkMode;
    DWORD cCanvas = dark ? RGB_W32(11, 15, 25)   : RGB_W32(243, 246, 251);
    DWORD cCard   = dark ? RGB_W32(19, 27, 44)   : RGB_W32(255, 255, 255);
    DWORD cSoft   = dark ? RGB_W32(28, 39, 62)   : RGB_W32(248, 250, 253);
    DWORD cBorder = dark ? RGB_W32(46, 63, 96)   : RGB_W32(224, 230, 239);
    DWORD cInk    = dark ? RGB_W32(241, 245, 249): RGB_W32(15, 23, 42);
    DWORD cSub    = dark ? RGB_W32(176, 190, 212): RGB_W32(71, 85, 105);
    DWORD cMuted  = dark ? RGB_W32(124, 142, 170): RGB_W32(132, 144, 162);
    DWORD cBlue   = dark ? RGB_W32(96, 165, 250) : RGB_W32(37, 99, 235);
    DWORD cGreen  = RGB_W32(3, 199, 90);

    nv_fill(dc, g_rcView.left + 1, g_rcView.top + 1, g_rcView.right - 1, g_rcView.bottom - 1, cCanvas);

    int viewW = g_rcView.right - g_rcView.left;
    int pageW = viewW - 36;
    if (pageW > 1140) pageW = 1140;
    if (pageW < 740) pageW = viewW - 16;
    int pageX = g_rcView.left + (viewW - pageW) / 2;
    int baseY = g_rcView.top - t->scrollY;

    /* ========================================================================
     * 1. MODERN NEW-TAB START DASHBOARD (about:home)
     * ======================================================================== */
    if (mp->viewMode == MP_VIEW_HOME)
    {
        int y = baseY + 26;
        nv_str_center_u8(dc, pageX, pageX + pageW, y, "JG Browser Pro v6  ·  차세대 웹 포털 & 미디어 브라우저", cInk, 1);
        y += 26;
        nv_str_center_u8(dc, pageX, pageX + pageW, y,
                         "TLS 1.3 보안 연결  ·  QuickJS ES2023 엔진  ·  YouTube H.264/AAC 풀타임 스트리밍  ·  2벌식 한글 IME", cSub, 0);
        y += 34;

        /* Engine Selector Chips above Search Omnibox */
        static const char* kEngNames[5] = { "Google", "NAVER", "YouTube", "네이버 웹툰", "이미지" };
        static const DWORD kEngCols[5]  = {
            RGB_W32(37, 99, 235), RGB_W32(3, 199, 90), RGB_W32(220, 38, 38),
            RGB_W32(0, 190, 88),  RGB_W32(124, 58, 237)
        };
        int chipTotalW = 5 * 96 + 4 * 8;
        int cx0 = pageX + (pageW - chipTotalW) / 2;
        for (int e = 0; e < 5; e++)
        {
            int act = (mp->searchBrand == e);
            int x1 = cx0 + e * 104, x2 = x1 + 96;
            mp_pill(dc, x1, y, x2, y + 28, act ? kEngCols[e] : cCard, act ? kEngCols[e] : cBorder);
            nv_str_center_u8(dc, x1, x2, y + 6, kEngNames[e], act ? RGB_W32(255, 255, 255) : cSub, act);
            mp_add_hit(mp, x1, y, x2, y + 28, MPH_ENGINE_SEL, e, 0);
        }
        y += 38;

        int sbW = (pageW > 720) ? 700 : (pageW - 24);
        int sbX = pageX + (pageW - sbW) / 2;
        mp_draw_search_omnibox(dc, t, mp, sbX, y, sbW, 50, kEngCols[mp->searchBrand % 5], cCard, cInk, cMuted, cBorder);
        y += 72;

        /* 8 Colorful Speed-Dial App Cards (4x2 Grid) */
        static const struct { const char* badge; const char* title; const char* desc; DWORD col; const char* url; } kApps[8] = {
            { "N",   "NAVER 포털",    "뉴스스탠드 · 쇼핑 · 날씨 · 증시", RGB_W32(3, 199, 90),   "https://www.naver.com/" },
            { "W",   "네이버 웹툰",   "요일별 인기 웹툰 · 무경계 세로뷰어", RGB_W32(0, 184, 86), "https://comic.naver.com/index" },
            { "YT",  "YouTube HD",    "VisionOS 풀타임 720p/1080p 재생", RGB_W32(225, 36, 36),  "https://www.youtube.com/" },
            { "G",   "Google 검색",   "전 세계 웹 문서 & 지식 카드 검색", RGB_W32(37, 99, 235), "https://www.google.com/?hl=en" },
            { "IMG", "Google 이미지", "고화질 4열 이미지 갤러리 & 뷰어", RGB_W32(124, 58, 237), "https://www.google.com/imghp?hl=en" },
            { "WK",  "위키백과",      "한국어 백과사전 · 리더 뷰 지원",  RGB_W32(71, 85, 105),  "https://ko.wikipedia.org/wiki/%EC%9C%84%ED%82%A4%EB%B0%B1%EA%B3%BC:%EB%8C%80%EB%AC%B8" },
            { "JS",  "QuickJS 콘솔",  "ES2023 자바스크립트 & HTML5 비디오", RGB_W32(217, 119, 6),"about:js" },
            { "H5",  "HTML5 쇼케이스","CSS3 · 폼 · 아코디언 · 테이블 데모", RGB_W32(2, 132, 199),"about:demo" }
        };
        int gap = 14;
        int tileW = (pageW - gap * 3) / 4;
        int tileH = 92;
        for (int i = 0; i < 8; i++)
        {
            int r = i / 4, c = i % 4;
            int tx = pageX + c * (tileW + gap);
            int ty = y + r * (tileH + gap);
            mp_pill(dc, tx, ty, tx + tileW, ty + tileH, cCard, cBorder);
            mp_pill(dc, tx + 14, ty + 20, tx + 58, ty + 64, kApps[i].col, kApps[i].col);
            nv_str_center_ek(dc, tx + 14, tx + 58, ty + 34, kApps[i].badge, RGB_W32(255, 255, 255), 1);
            nv_str_u8(dc, tx + 70, ty + 22, kApps[i].title, (tileW - 80) / CHAR_W, cInk, 1);
            nv_str_u8(dc, tx + 70, ty + 48, kApps[i].desc, (tileW - 80) / CHAR_W, cMuted, 0);
            mp_add_hit(mp, tx, ty, tx + tileW, ty + tileH, MPH_URL, 0, kApps[i].url);
        }
        y += 2 * (tileH + gap) + 16;

        /* 2-Column Bottom Cards: Bookmarks (Left) + Recent History (Right) */
        int halfW = (pageW - 16) / 2;
        int cardH = 228;
        mp_pill(dc, pageX, y, pageX + halfW, y + cardH, cCard, cBorder);
        nv_str_u8(dc, pageX + 18, y + 16, "즐겨찾기 북마크", 18, cInk, 1);
        nv_str_u8(dc, pageX + halfW - 86, y + 16, "전체보기 >", 12, cBlue, 0);
        mp_add_hit(mp, pageX + halfW - 90, y + 12, pageX + halfW - 12, y + 34, MPH_URL, 0, "about:bookmarks");
        nv_hline(dc, pageX + 16, pageX + halfW - 16, y + 42, cBorder);

        for (int i = 0; i < g_bookmarkCount && i < 6; i++)
        {
            int byRow = y + 54 + i * 27;
            nv_str_ek(dc, pageX + 20, byRow, g_bookmarks[i].title, 16, cBlue, 1);
            nv_str_ek(dc, pageX + 150, byRow, g_bookmarks[i].url, (halfW - 168) / CHAR_W, cMuted, 0);
            mp_add_hit(mp, pageX + 14, byRow - 3, pageX + halfW - 14, byRow + 19, MPH_URL, 0, g_bookmarks[i].url);
        }

        int rx = pageX + halfW + 16;
        mp_pill(dc, rx, y, rx + halfW, y + cardH, cCard, cBorder);
        nv_str_u8(dc, rx + 18, y + 16, "최근 방문 기록", 18, cInk, 1);
        nv_str_u8(dc, rx + halfW - 86, y + 16, "전체기록 >", 12, cBlue, 0);
        mp_add_hit(mp, rx + halfW - 90, y + 12, rx + halfW - 12, y + 34, MPH_URL, 0, "about:history");
        nv_hline(dc, rx + 16, rx + halfW - 16, y + 42, cBorder);

        if (g_gHistCount == 0)
        {
            nv_str_u8(dc, rx + 20, y + 84, "방문한 페이지 기록이 여기에 자동으로 표시됩니다.", (halfW - 36) / CHAR_W, cMuted, 0);
        }
        for (int i = 0; i < g_gHistCount && i < 6; i++)
        {
            int hyRow = y + 54 + i * 27;
            nv_str_ek(dc, rx + 20, hyRow, g_gHist[i].title, (halfW - 40) / CHAR_W, cInk, 0);
            mp_add_hit(mp, rx + 14, hyRow - 3, rx + halfW - 14, hyRow + 19, MPH_URL, 0, g_gHist[i].url);
        }

        t->docHeight = (y + cardH - baseY) + 32;
        return;
    }

    /* ========================================================================
     * 2. MODERN GOOGLE HOME & GOOGLE IMAGES HOME (www.google.com / imghp)
     * ======================================================================== */
    if (mp->viewMode == MP_VIEW_GOOGLE_HOME)
    {
        int topY = baseY + 14;
        nv_str_u8(dc, pageX + pageW - 220, topY, "Gmail   |   이미지   |   YouTube", 34, cSub, 0);
        mp_add_hit(mp, pageX + pageW - 150, topY - 2, pageX + pageW - 94, topY + 20, MPH_URL, 0, "https://www.google.com/imghp?hl=en");
        mp_add_hit(mp, pageX + pageW - 84,  topY - 2, pageX + pageW - 8,  topY + 20, MPH_URL, 0, "https://www.youtube.com/");

        int heroY = baseY + 104;
        int midX = pageX + pageW / 2;
        mp_pill(dc, midX - 150, heroY, midX + 150, heroY + 72, cCard, cBorder);
        mp_draw_google_wordmark(dc, midX, heroY + 20);
        nv_str_center_u8(dc, midX - 140, midX + 140, heroY + 46,
                         mp->isImgHome ? "Google 이미지 검색" : "Google 통합 웹 검색", cSub, 1);

        int sbW = (pageW > 660) ? 640 : (pageW - 32);
        int sbX = pageX + (pageW - sbW) / 2;
        int sbY = heroY + 96;
        mp_draw_search_omnibox(dc, t, mp, sbX, sbY, sbW, 50,
                               mp->isImgHome ? RGB_W32(124, 58, 237) : RGB_W32(37, 99, 235),
                               cCard, cInk, cMuted, cBorder);

        /* Action Buttons under Search Box */
        int btnY = sbY + 68;
        int textIdx = (mp->searchBrand == 4 && t->formCount >= 2) ? 1 : 0;
        mp_pill(dc, midX - 208, btnY, midX - 76, btnY + 36, cCard, cBorder);
        nv_str_center_u8(dc, midX - 208, midX - 76, btnY + 10,
                         mp->isImgHome ? "이미지 검색" : "Google 검색", cInk, 1);
        mp_add_hit(mp, midX - 208, btnY, midX - 76, btnY + 36, MPH_SEARCH_SUBMIT, textIdx, 0);

        mp_pill(dc, midX - 66, btnY, midX + 66, btnY + 36, cCard, cBorder);
        nv_str_center_u8(dc, midX - 66, midX + 66, btnY + 10,
                         mp->isImgHome ? "통합 웹 검색" : "이미지 모드", cSub, 0);
        mp_add_hit(mp, midX - 66, btnY, midX + 66, btnY + 36, MPH_URL, 0,
                   mp->isImgHome ? "https://www.google.com/?hl=en" : "https://www.google.com/imghp?hl=en");

        mp_pill(dc, midX + 76, btnY, midX + 208, btnY + 36, cCard, cBorder);
        nv_str_center_u8(dc, midX + 76, midX + 208, btnY + 10, "NAVER 포털", cGreen, 1);
        mp_add_hit(mp, midX + 76, btnY, midX + 208, btnY + 36, MPH_URL, 0, "https://www.naver.com/");

        /* Trending Quick-Search Chips */
        int trY = btnY + 64;
        nv_str_center_u8(dc, pageX, pageX + pageW, trY, "인기 추천 검색어 (클릭하여 바로 검색)", cMuted, 0);
        trY += 28;
        static const struct { const char* lbl; const char* q; } kTrends[6] = {
            { "인공지능 최신뉴스", "AI technology news" },
            { "4K 자연 풍경",      "4K nature landscape" },
            { "NASA 우주 탐사",    "NASA James Webb space" },
            { "한국 여행 명소",    "Korea travel landmarks" },
            { "세계 증시 동향",    "global stock market" },
            { "운영체제 커널",     "operating system kernel" }
        };
        int cw = 148, cgap = 10;
        int rowW = 6 * cw + 5 * cgap;
        if (rowW > pageW) { cw = (pageW - 5 * cgap) / 6; rowW = 6 * cw + 5 * cgap; }
        int tx0 = pageX + (pageW - rowW) / 2;
        for (int i = 0; i < 6; i++)
        {
            int x1 = tx0 + i * (cw + cgap), x2 = x1 + cw;
            mp_pill(dc, x1, trY, x2, trY + 32, cCard, cBorder);
            nv_str_center_u8(dc, x1, x2, trY + 8, kTrends[i].lbl, cSub, 0);
            char u[256], eq[128];
            url_encode(kTrends[i].q, eq, sizeof(eq));
            if (mp->isImgHome) snprintf(u, sizeof(u), "https://www.google.com/search?q=%s&tbm=isch", eq);
            else snprintf(u, sizeof(u), "https://www.google.com/search?q=%s", eq);
            mp_add_hit(mp, x1, trY, x2, trY + 32, MPH_URL, 0, u);
        }

        t->docHeight = (trY + 68 - baseY);
        return;
    }

    /* ========================================================================
     * 3. MODERN CARD-BASED WEB SEARCH (Google & NAVER Unified Search)
     * ======================================================================== */
    if (mp->viewMode == MP_VIEW_WEB_SEARCH)
    {
        int isNaver = (mp->searchBrand == 1);
        DWORD brandCol = isNaver ? cGreen : cBlue;

        /* Top Sticky Search Header Card */
        nv_fill(dc, g_rcView.left + 1, baseY, g_rcView.right - 1, baseY + 104, cCard);
        nv_hline(dc, g_rcView.left + 1, g_rcView.right - 1, baseY + 104, cBorder);

        if (isNaver)
        {
            mp_pill(dc, pageX, baseY + 16, pageX + 94, baseY + 54, cGreen, cGreen);
            nv_str_center_ek(dc, pageX, pageX + 94, baseY + 27, "NAVER", RGB_W32(255, 255, 255), 1);
            mp_add_hit(mp, pageX, baseY + 16, pageX + 94, baseY + 54, MPH_URL, 0, "https://www.naver.com/");
        }
        else
        {
            mp_draw_google_wordmark(dc, pageX + 48, baseY + 26);
            mp_add_hit(mp, pageX, baseY + 16, pageX + 96, baseY + 54, MPH_URL, 0, "https://www.google.com/?hl=en");
        }

        int sbX = pageX + 110;
        int sbW = (pageW - 116 > 640) ? 640 : (pageW - 116);
        mp_draw_search_omnibox(dc, t, mp, sbX, baseY + 12, sbW, 46, brandCol, cSoft, cInk, cMuted, cBorder);

        /* Search Vertical Switcher Tabs (통합검색 | 이미지 | YouTube 동영상 | 웹툰 | 뉴스) */
        char encQ[256];
        url_encode(mp->queryRaw[0] ? mp->queryRaw : mp->queryEk, encQ, sizeof(encQ));
        char uAll[MAX_URL], uImg[MAX_URL], uYt[MAX_URL], uWt[MAX_URL];
        snprintf(uAll, sizeof(uAll), isNaver ? "https://search.naver.com/search.naver?query=%s" : "https://www.google.com/search?q=%s", encQ);
        snprintf(uImg, sizeof(uImg), "https://www.google.com/search?q=%s&tbm=isch", encQ);
        snprintf(uYt,  sizeof(uYt),  "https://www.youtube.com/results?search_query=%s", encQ);
        snprintf(uWt,  sizeof(uWt),  "https://comic.naver.com/search?keyword=%s", encQ);

        struct { const char* lbl; int act; const char* url; } vTabs[5] = {
            { "통합검색",       1, uAll },
            { "이미지",         0, uImg },
            { "YouTube 동영상", 0, uYt  },
            { "네이버 웹툰",    0, uWt  },
            { isNaver ? "NAVER 메인" : "Google 홈", 0, isNaver ? "https://www.naver.com/" : "https://www.google.com/?hl=en" }
        };
        int tx = sbX;
        for (int i = 0; i < 5; i++)
        {
            int tw = (int)strlen(vTabs[i].lbl) * 6 + 22;
            nv_str_center_u8(dc, tx, tx + tw, baseY + 72, vTabs[i].lbl, vTabs[i].act ? brandCol : cSub, vTabs[i].act);
            if (vTabs[i].act) nv_fill(dc, tx + 6, baseY + 101, tx + tw - 6, baseY + 104, brandCol);
            mp_add_hit(mp, tx, baseY + 66, tx + tw, baseY + 104, MPH_URL, 0, vTabs[i].url);
            tx += tw + 10;
        }

        int y = baseY + 122;
        int mainW = (pageW > 880) ? 780 : pageW;

        /* Optional 4-Photo Visual Image Strip Card on Page 1 */
        if (mp->thumbCount > 0)
        {
            int stripH = 196;
            mp_pill(dc, pageX, y, pageX + mainW, y + stripH, cCard, cBorder);
            nv_str_u8(dc, pageX + 18, y + 14, "관련 이미지 미리보기", 22, cInk, 1);
            nv_str_u8(dc, pageX + mainW - 134, y + 14, "이미지 전체보기 >", 18, brandCol, 1);
            mp_add_hit(mp, pageX + mainW - 140, y + 10, pageX + mainW - 14, y + 34, MPH_URL, 0, uImg);

            int igap = 10;
            int icw = (mainW - 36 - igap * 3) / 4;
            int ich = 114;
            for (int c = 0; c < mp->thumbCount && c < 4; c++)
            {
                int ix = pageX + 18 + c * (icw + igap);
                int iy = y + 42;
                wt_draw_slot_cover(dc, t, mp->thumbSlots[c], ix, iy, icw, ich);
                nv_str_ek(dc, ix + 2, iy + ich + 6, mp->thumbTitles[c], (icw - 4) / CHAR_W, cSub, 0);
                mp_add_hit(mp, ix, iy, ix + icw, iy + ich + 24, MPH_URL, 0, mp->thumbViewUrls[c]);
            }
            y += stripH + 16;
        }

        /* Elevated Result Cards */
        if (mp->resCount == 0)
        {
            mp_pill(dc, pageX, y, pageX + mainW, y + 96, cCard, cBorder);
            nv_str_u8(dc, pageX + 20, y + 24, "검색 결과를 불러오지 못했습니다. 상단 [이미지] 또는 [YouTube 동영상] 탭도 이용해 보세요.",
                      (mainW - 40) / CHAR_W, cSub, 0);
            y += 112;
        }

        for (int i = 0; i < mp->resCount; i++)
        {
            MP_SEARCH_CARD* sc = &mp->results[i];
            int ch = sc->snip[0] ? 114 : 76;
            mp_pill(dc, pageX, y, pageX + mainW, y + ch, cCard, cBorder);

            /* Site Favicon Circle/Square + Breadcrumb Cite */
            char domCh[2] = { 'W', '\0' };
            const char* dp = strstr(sc->url, "://");
            dp = dp ? (dp + 3) : sc->url;
            if (s_istarts(dp, "www.")) dp += 4;
            if (*dp >= 'a' && *dp <= 'z') domCh[0] = (char)(*dp - 32);
            else if (*dp >= 'A' && *dp <= 'Z') domCh[0] = *dp;

            mp_pill(dc, pageX + 16, y + 12, pageX + 38, y + 34, cSoft, cBorder);
            nv_str_center_ek(dc, pageX + 16, pageX + 38, y + 15, domCh, brandCol, 1);
            nv_str_ek(dc, pageX + 46, y + 15, sc->cite, (mainW - 64) / CHAR_W, cMuted, 0);

            /* Clickable Result Title */
            nv_str_ek(dc, pageX + 16, y + 40, sc->title, (mainW - 32) / CHAR_W, cBlue, 1);

            /* 2-Line Wrapped Snippet */
            if (sc->snip[0])
            {
                int maxC = (mainW - 34) / CHAR_W;
                int l1 = jg_euckr_safe_len(sc->snip, maxC);
                char line1[140];
                if (l1 > 0 && l1 < (int)sizeof(line1))
                {
                    memcpy(line1, sc->snip, (size_t)l1); line1[l1] = '\0';
                    nv_str_ek(dc, pageX + 16, y + 66, line1, maxC, cSub, 0);
                }
                if (sc->snip[l1])
                {
                    const char* rem = sc->snip + l1;
                    while (*rem == ' ') rem++;
                    nv_str_ek(dc, pageX + 16, y + 86, rem, maxC, cSub, 0);
                }
            }
            mp_add_hit(mp, pageX, y, pageX + mainW, y + ch, MPH_URL, 0, sc->url);
            y += ch + 12;
        }

        /* Modern Numbered Pill Pagination */
        y += 8;
        int curPg = (mp->firstRank - 1) / 10 + 1;
        int px = pageX + (mainW - 7 * 44) / 2;
        if (px < pageX) px = pageX;
        if (mp->firstRank > 1)
        {
            int pf = (mp->firstRank > 10) ? (mp->firstRank - 10) : 1;
            char pu[MAX_URL];
            snprintf(pu, sizeof(pu), isNaver ? "https://search.naver.com/search.naver?query=%s&first=%d"
                                             : "https://www.google.com/search?q=%s&first=%d", encQ, pf);
            mp_pill(dc, px, y, px + 64, y + 34, cCard, cBorder);
            nv_str_center_u8(dc, px, px + 64, y + 9, "< 이전", cInk, 1);
            mp_add_hit(mp, px, y, px + 64, y + 34, MPH_URL, 0, pu);
            px += 72;
        }
        for (int pg = 1; pg <= 5; pg++)
        {
            int act = (pg == curPg);
            int rf = (pg - 1) * 10 + 1;
            char pu[MAX_URL], nb[8];
            snprintf(nb, sizeof(nb), "%d", pg);
            snprintf(pu, sizeof(pu), isNaver ? "https://search.naver.com/search.naver?query=%s&first=%d"
                                             : "https://www.google.com/search?q=%s&first=%d", encQ, rf);
            mp_pill(dc, px, y, px + 36, y + 34, act ? brandCol : cCard, act ? brandCol : cBorder);
            nv_str_center_ek(dc, px, px + 36, y + 9, nb, act ? RGB_W32(255, 255, 255) : cInk, act);
            mp_add_hit(mp, px, y, px + 36, y + 34, MPH_URL, 0, pu);
            px += 42;
        }
        {
            char nu[MAX_URL];
            snprintf(nu, sizeof(nu), isNaver ? "https://search.naver.com/search.naver?query=%s&first=%d"
                                             : "https://www.google.com/search?q=%s&first=%d", encQ, mp->firstRank + 10);
            mp_pill(dc, px + 4, y, px + 68, y + 34, cCard, cBorder);
            nv_str_center_u8(dc, px + 4, px + 68, y + 9, "다음 >", brandCol, 1);
            mp_add_hit(mp, px + 4, y, px + 68, y + 34, MPH_URL, 0, nu);
        }
        y += 56;
        t->docHeight = (y - baseY);
    }
}

static int click_modern_page(TAB_STATE* t, int mx, int my, JG_HANGUL_IME* ime)
{
    if (!t || !t->isModernPage || !t->modern) return 0;
    if (!pt_in(&g_rcView, mx, my)) return 0;
    MODERN_PAGE* mp = t->modern;

    for (int i = mp->hitCount - 1; i >= 0; i--)
    {
        MP_HIT* h = &mp->hits[i];
        if (!pt_in(&h->rc, mx, my)) continue;

        if (h->kind == MPH_SEARCH_INPUT)
        {
            g_focus = FOC_FORM;
            g_activeFormIdx = h->arg;
            g_caretBlink = 1;
            paint_all();
            return 1;
        }
        if (h->kind == MPH_SEARCH_SUBMIT)
        {
            if (ime) jg_ime_commit(ime);
            submit_form_group(t, h->arg);
            return 1;
        }
        if (h->kind == MPH_IME_TOGGLE)
        {
            if (ime) jg_ime_commit(ime);
            JG_ImeToggle();
            g_focus = FOC_FORM;
            g_activeFormIdx = h->arg;
            paint_all();
            return 1;
        }
        if (h->kind == MPH_ENGINE_SEL)
        {
            if (ime) jg_ime_commit(ime);
            char prevVal[128]; prevVal[0] = '\0';
            int oldIdx = (mp->searchBrand == 4 && t->formCount >= 2) ? 1 : 0;
            if (oldIdx < t->formCount) s_copy(prevVal, t->forms[oldIdx].value, sizeof(prevVal));
            mp->searchBrand = h->arg;
            mp_sync_engine_form(t, mp->searchBrand, prevVal);
            g_focus = FOC_FORM;
            g_activeFormIdx = (mp->searchBrand == 4 && t->formCount >= 2) ? 1 : 0;
            g_caretBlink = 1;
            paint_all();
            return 1;
        }
        if (h->kind == MPH_URL && h->url[0])
        {
            char dest[MAX_URL];
            s_copy(dest, h->url, sizeof(dest));
            g_focus = FOC_NONE;
            tab_navigate(t, dest, 1);
            paint_all();
            return 1;
        }
    }
    g_focus = FOC_NONE;
    g_activeFormIdx = -1;
    paint_all();
    return 1;
}

#endif /* JG_MODERN_PAGES_H */
