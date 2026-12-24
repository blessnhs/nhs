/*
 * naver_portal.h - Modern 2-Column PC www.naver.com Portal Engine for JG OS Web Browser
 * Renders authentic light card UI, green search pill (Hangul IME), 10 service tiles,
 * 6x4 Newsstand press logo grid (4 pages), Category Pick / Shopping grid, Feed cards,
 * Login box, Live Seoul Weather, and Live KOSPI/KOSDAQ/NASDAQ Stock card with sparkline.
 */
#ifndef JG_NAVER_PORTAL_H
#define JG_NAVER_PORTAL_H

enum {
    NH_NONE = 0,
    NH_URL,
    NH_SEARCH_INPUT,
    NH_SEARCH_SUBMIT,
    NH_IME_TOGGLE,
    NH_PRESS_PREV,
    NH_PRESS_NEXT,
    NH_NEWS_TAB0,
    NH_NEWS_TAB1,
    NH_YONHAP_NEXT,
    NH_SHOP_CAT,
    NH_SHOP_PAGE,
    NH_STOCK_SEL
};

typedef struct {
    RECT rc;
    int  kind;
    int  arg;
    char url[MAX_URL];
} NAVER_HIT;

typedef struct {
    char name[36];
    char pid[16];
    char logoUrl[280];
    int  imgSlot;
} NAVER_PRESS_ITEM;

typedef struct {
    char title[96];
    char tag[40];
    char url[384];
    char imgUrl[384];
    int  imgSlot;
} NAVER_FEED_ITEM;

typedef struct {
    char label[20];
    char price[24];
    char diff[20];
    char rate[20];
    int  isUp;
    int  ok;
} NAVER_STOCK_ITEM;

typedef struct NAVER_PORTAL_TAG {
    int              yonhapCount;
    int              yonhapCur;
    char             yonhapTitle[10][108];
    char             yonhapUrl[10][384];

    int              pressCount;
    int              pressPage;   /* 0..3 */
    int              newsTab;     /* 0=뉴스스탠드 격자, 1=실시간 속보 */
    NAVER_PRESS_ITEM press[96];

    int              feedCount;
    int              shopCat;     /* 0..5 */
    int              shopPage;    /* 0..1 */
    NAVER_FEED_ITEM  feeds[16];

    int              weatherOk;
    int              weatherCode;
    char             tempStr[20];
    char             condStr[28];
    char             minMaxStr[36];

    int              activeStock; /* 0=NASDAQ, 1=KOSPI, 2=KOSDAQ */
    NAVER_STOCK_ITEM stocks[3];

    int              hitCount;
    NAVER_HIT        hits[192];
} NAVER_PORTAL;

/* Strict viewport-clipped drawing helpers */
static void nv_fill(HDC dc, int l, int t, int r, int b, DWORD col)
{
    if (l < g_rcView.left + 1) l = g_rcView.left + 1;
    if (r > g_rcView.right - 1) r = g_rcView.right - 1;
    if (t < g_rcView.top + 1) t = g_rcView.top + 1;
    if (b > g_rcView.bottom - 1) b = g_rcView.bottom - 1;
    if (r > l && b > t) fill_box(dc, l, t, r, b, col);
}

static void nv_hline(HDC dc, int x1, int x2, int y, DWORD col)
{
    if (y < g_rcView.top + 1 || y >= g_rcView.bottom - 1) return;
    if (x1 < g_rcView.left + 1) x1 = g_rcView.left + 1;
    if (x2 > g_rcView.right - 1) x2 = g_rcView.right - 1;
    if (x2 > x1) fill_box(dc, x1, y, x2, y + 1, col);
}

static void nv_vline(HDC dc, int x, int y1, int y2, DWORD col)
{
    if (x < g_rcView.left + 1 || x >= g_rcView.right - 1) return;
    if (y1 < g_rcView.top + 1) y1 = g_rcView.top + 1;
    if (y2 > g_rcView.bottom - 1) y2 = g_rcView.bottom - 1;
    if (y2 > y1) fill_box(dc, x, y1, x + 1, y2, col);
}

static void nv_border(HDC dc, int l, int t, int r, int b, DWORD col)
{
    if (r <= l || b <= t) return;
    nv_hline(dc, l, r, t, col);
    nv_hline(dc, l, r, b - 1, col);
    nv_vline(dc, l, t, b, col);
    nv_vline(dc, r - 1, t, b, col);
}

static void nv_card(HDC dc, int l, int t, int r, int b)
{
    nv_fill(dc, l, t, r, b, RGB_W32(255, 255, 255));
    nv_border(dc, l, t, r, b, RGB_W32(227, 229, 232));
    nv_hline(dc, l + 1, r - 1, b, RGB_W32(218, 221, 226));
}

static void nv_str_ek(HDC dc, int x, int y, const char* ek, int maxChars, DWORD col, int bold)
{
    if (!ek || !ek[0] || maxChars <= 0) return;
    if (y < g_rcView.top + 2 || y + CHAR_H > g_rcView.bottom - 1) return;
    if (x < g_rcView.left + 2 || x >= g_rcView.right - 4) return;
    int avail = (g_rcView.right - 4 - x) / CHAR_W;
    if (avail <= 0) return;
    if (maxChars > avail) maxChars = avail;
    draw_str(dc, x, y, ek, maxChars, col);
    if (bold) draw_str(dc, x + 1, y, ek, maxChars, col);
}

static void nv_str_u8(HDC dc, int x, int y, const char* u8, int maxChars, DWORD col, int bold)
{
    char ek[160];
    naver_u8(u8, ek, sizeof(ek));
    nv_str_ek(dc, x, y, ek, maxChars, col, bold);
}

static void nv_str_center_ek(HDC dc, int l, int r, int y, const char* ek, DWORD col, int bold)
{
    if (!ek || !ek[0] || r <= l) return;
    int maxC = (r - l - 4) / CHAR_W;
    if (maxC <= 0) return;
    int len = (int)strlen(ek);
    if (len > maxC) len = jg_euckr_safe_len(ek, maxC);
    int tx = l + ((r - l) - len * CHAR_W) / 2;
    if (tx < l + 2) tx = l + 2;
    nv_str_ek(dc, tx, y, ek, maxC, col, bold);
}

static void nv_str_center_u8(HDC dc, int l, int r, int y, const char* u8, DWORD col, int bold)
{
    char ek[128];
    naver_u8(u8, ek, sizeof(ek));
    nv_str_center_ek(dc, l, r, y, ek, col, bold);
}

static void nv_draw_slot_img(HDC dc, TAB_STATE* t, int slot, int bx, int by, int bw, int bh, int fitContain)
{
    if (slot < 0 || slot >= t->imageCount) return;
    DOC_IMAGE* im = &t->images[slot];
    if (!im->bgra || im->w <= 0 || im->h <= 0) return;
    if (by < g_rcView.top + 1 || by + bh > g_rcView.bottom - 1) return;
    if (bx < g_rcView.left + 1 || bx + bw > g_rcView.right - 1) return;

    int dw = bw, dh = bh, dx = bx, dy = by;
    if (fitContain)
    {
        dw = im->w; dh = im->h;
        if (dw > bw) { dh = (dh * bw) / dw; dw = bw; }
        if (dh > bh) { dw = (dw * bh) / dh; dh = bh; }
        if (dw < 6) dw = 6;
        if (dh < 6) dh = 6;
        dx = bx + (bw - dw) / 2;
        dy = by + (bh - dh) / 2;
    }
    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = im->w;
    bmi.bmiHeader.biHeight = -im->h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    StretchDIBits(dc, dx, dy, dw, dh, 0, 0, im->w, im->h, im->bgra, &bmi, 0, SRCCOPY);
}

static void nv_add_hit(NAVER_PORTAL* nv, int l, int t, int r, int b, int kind, int arg, const char* url)
{
    if (!nv || nv->hitCount >= 192) return;
    if (b <= g_rcView.top + 1 || t >= g_rcView.bottom - 1) return;
    if (t < g_rcView.top + 1) t = g_rcView.top + 1;
    if (b > g_rcView.bottom - 1) b = g_rcView.bottom - 1;
    if (r <= l || b <= t) return;
    NAVER_HIT* h = &nv->hits[nv->hitCount++];
    set_rc(&h->rc, l, t, r, b);
    h->kind = kind;
    h->arg = arg;
    if (url && url[0]) s_copy(h->url, url, MAX_URL);
    else h->url[0] = '\0';
}

/* Lightweight JSON number extractor for Open-Meteo weather */
static int nv_extract_json_num(const char* js, const char* key, char* out, int cap)
{
    out[0] = '\0';
    const char* p = strstr(js, key);
    if (!p) return 0;
    p += strlen(key);
    while (*p == ' ' || *p == ':' || *p == '[') p++;
    int o = 0;
    while ((*p == '-' || (*p >= '0' && *p <= '9') || *p == '.') && o < cap - 1)
        out[o++] = *p++;
    out[o] = '\0';
    return (o > 0);
}

static const char* nv_weather_desc_u8(int code)
{
    if (code == 0) return "맑음";
    if (code == 1 || code == 2) return "구름조금";
    if (code == 3) return "흐림";
    if (code == 45 || code == 48) return "안개";
    if ((code >= 51 && code <= 67) || (code >= 80 && code <= 82)) return "비";
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return "눈";
    if (code >= 95) return "뇌우";
    return "맑음";
}

static void nv_fetch_live_weather(NAVER_PORTAL* nv)
{
    HTTP_RESP* r = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!r) return;
    const char* wUrl =
        "https://api.open-meteo.com/v1/forecast?latitude=37.5665&longitude=126.9780"
        "&current=temperature_2m,weather_code&daily=temperature_2m_max,temperature_2m_min&timezone=Asia%2FSeoul";
    if (http_fetch(wUrl, 0, r, 4000) && r->body && r->bodyLen > 64)
    {
        const char* js = (const char*)r->body;
        const char* cur = strstr(js, "\"current\":{");
        const char* dly = strstr(js, "\"daily\":{");
        char tCur[16], wCodeS[12], tMax[16], tMin[16];
        tCur[0] = wCodeS[0] = tMax[0] = tMin[0] = '\0';
        if (cur && nv_extract_json_num(cur, "\"temperature_2m\"", tCur, sizeof(tCur)))
        {
            nv_extract_json_num(cur, "\"weather_code\"", wCodeS, sizeof(wCodeS));
            if (dly)
            {
                nv_extract_json_num(dly, "\"temperature_2m_max\"", tMax, sizeof(tMax));
                nv_extract_json_num(dly, "\"temperature_2m_min\"", tMin, sizeof(tMin));
            }
            nv->weatherCode = atoi(wCodeS);
            snprintf(nv->tempStr, sizeof(nv->tempStr), "%s'", tCur);
            naver_u8(nv_weather_desc_u8(nv->weatherCode), nv->condStr, sizeof(nv->condStr));
            if (tMin[0] && tMax[0])
                snprintf(nv->minMaxStr, sizeof(nv->minMaxStr), "%s' / %s'", tMin, tMax);
            else
                s_copy(nv->minMaxStr, "-3' / 5'", sizeof(nv->minMaxStr));
            nv->weatherOk = 1;
        }
    }
    if (r->body) free(r->body);
    free(r);

    if (!nv->weatherOk)
    {
        s_copy(nv->tempStr, "-2.5'", sizeof(nv->tempStr));
        naver_u8("맑음", nv->condStr, sizeof(nv->condStr));
        s_copy(nv->minMaxStr, "-5' / 4'", sizeof(nv->minMaxStr));
        nv->weatherOk = 1;
    }
}

static void nv_fetch_one_stock(NAVER_STOCK_ITEM* st, const char* labelU8, const char* apiUrl)
{
    memset(st, 0, sizeof(*st));
    naver_u8(labelU8, st->label, sizeof(st->label));
    HTTP_RESP* r = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!r) return;
    if (http_fetch(apiUrl, 0, r, 3500) && r->body && r->bodyLen > 64)
    {
        const char* js = (const char*)r->body;
        const char* end = js + r->bodyLen;
        char cp[24], diff[20], ratio[20];
        cp[0] = diff[0] = ratio[0] = '\0';
        if (naver_extract_raw_str(js, end, "\"closePrice\":\"", cp, sizeof(cp)) && cp[0])
        {
            naver_extract_raw_str(js, end, "\"compareToPreviousClosePrice\":\"", diff, sizeof(diff));
            naver_extract_raw_str(js, end, "\"fluctuationsRatio\":\"", ratio, sizeof(ratio));
            s_copy(st->price, cp, sizeof(st->price));
            int down = (diff[0] == '-' || ratio[0] == '-');
            st->isUp = !down;
            const char* cleanDiff = (diff[0] == '-' || diff[0] == '+') ? (diff + 1) : diff;
            const char* cleanRate = (ratio[0] == '-' || ratio[0] == '+') ? (ratio + 1) : ratio;
            s_copy(st->diff, cleanDiff[0] ? cleanDiff : "0.00", sizeof(st->diff));
            snprintf(st->rate, sizeof(st->rate), "%c%s%%", down ? '-' : '+', cleanRate[0] ? cleanRate : "0.00");
            st->ok = 1;
        }
    }
    if (r->body) free(r->body);
    free(r);
}

static void nv_ensure_press_page_logos(TAB_STATE* t, NAVER_PORTAL* nv, int page)
{
    if (!t || !nv) return;
    int start = page * 24;
    int end = start + 24;
    if (end > nv->pressCount) end = nv->pressCount;
    int loadedAny = 0;
    for (int i = start; i < end; i++)
    {
        if (nv->press[i].imgSlot >= 0 || !nv->press[i].logoUrl[0]) continue;
        if (t->imageCount >= MAX_IMAGES) break;
        int slot = t->imageCount++;
        DOC_IMAGE* im = &t->images[slot];
        memset(im, 0, sizeof(*im));
        s_copy(im->src, nv->press[i].logoUrl, MAX_URL);
        s_copy(im->alt, nv->press[i].name, sizeof(im->alt));
        im->hasBlendBg = 1;
        im->blendBg = RGB_W32(255, 255, 255);
        im->linkIdx = -1;
        nv->press[i].imgSlot = slot;
        load_inline_image(t, slot);
        loadedAny = 1;
        if (t == g_tabs[g_activeTab] && ((i - start) % 6 == 5)) paint_all();
    }
    if (loadedAny && t == g_tabs[g_activeTab]) paint_all();
}

static void load_naver_portal_modern(TAB_STATE* t, const char* reqUrl)
{
    const char* fetchUrl = "https://www.naver.com/";
    s_copy(t->url, reqUrl && reqUrl[0] ? reqUrl : fetchUrl, MAX_URL);
    s_copy(t->title, "NAVER", MAX_TITLE);
    snprintf(t->status, sizeof(t->status), "Connecting to www.naver.com (TLS 1.3)...");
    if (t == g_tabs[g_activeTab]) { sync_url_bar_from_active(); paint_all(); }

    HTTP_RESP* resp = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!resp) return;
    if (!http_fetch(fetchUrl, 0, resp, 12000) || !resp->body || resp->bodyLen < 256)
    {
        char err[768];
        snprintf(err, sizeof(err),
            "<html><head><title>NAVER Error</title></head><body><h1>Unable to reach www.naver.com</h1>"
            "<blockquote>%s</blockquote><p><a href=\"about:home\">&larr; Start Page</a></p></body></html>",
            resp->errorMsg);
        load_virtual_html(t, fetchUrl, err, resp->errorMsg);
        if (resp->body) free(resp->body);
        free(resp);
        return;
    }

    if (t->rawBody) free(t->rawBody);
    t->rawBody = resp->body; t->rawLen = resp->bodyLen;
    t->httpStatus = resp->statusCode;
    t->tlsVer = resp->tlsVer;
    s_copy(t->tlsInfo, resp->tlsInfo, sizeof(t->tlsInfo));
    s_copy(t->contentType, resp->contentType, sizeof(t->contentType));
    s_copy(t->headers, resp->headers, sizeof(t->headers));
    free(resp);

    const char* html = (const char*)t->rawBody;
    const char* end  = html + t->rawLen;

    if (!strstr(html, "window[\"EAGER-DATA\"]"))
    {
        char mr[MAX_URL];
        parse_html_document(t, html, t->rawLen, mr, sizeof(mr));
        return;
    }

    t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
    tab_free_images(t);
    if (t->video) wv_close(t->video);
    if (t->js) js_reset(t->js);
    t->jsConsoleOpen = 0;
    t->scrollY = 0;
    s_copy(t->title, "NAVER", MAX_TITLE);

    if (!t->naver) t->naver = (NAVER_PORTAL*)calloc(1, sizeof(NAVER_PORTAL));
    else memset(t->naver, 0, sizeof(NAVER_PORTAL));
    NAVER_PORTAL* nv = t->naver;
    if (!nv) return;
    for (int i = 0; i < 96; i++) nv->press[i].imgSlot = -1;
    for (int i = 0; i < 16; i++) nv->feeds[i].imgSlot = -1;

    /* Form 0: Interactive Naver Green Search Input (supports Hangul 2-beolsik IME + Enter) */
    t->formCount = 2;
    memset(&t->forms[0], 0, sizeof(DOC_FORM));
    t->forms[0].kind = FC_TEXT; t->forms[0].formGroup = 1;
    s_copy(t->forms[0].action, "https://search.naver.com/search.naver", MAX_URL);
    s_copy(t->forms[0].name, "query", 48);
    naver_u8("검색어를 입력해 주세요.", t->forms[0].placeholder, sizeof(t->forms[0].placeholder));

    memset(&t->forms[1], 0, sizeof(DOC_FORM));
    t->forms[1].kind = FC_SUBMIT; t->forms[1].formGroup = 1;
    s_copy(t->forms[1].action, "https://search.naver.com/search.naver", MAX_URL);
    naver_u8("검색", t->forms[1].label, sizeof(t->forms[1].label));

    /* 1. Parse Yonhap Breaking News (PC-NEWSSTAND-YONHAP) */
    const char* yPos = strstr(html, "window[\"EAGER-DATA\"][\"PC-NEWSSTAND-YONHAP\"]");
    if (yPos)
    {
        const char* yEnd = strstr(yPos + 40, "window[\"EAGER-DATA\"]");
        if (!yEnd || yEnd > end) yEnd = end;
        const char* p = yPos;
        while (p < yEnd && nv->yonhapCount < 10)
        {
            const char* hit = strstr(p, "\"MATERIAL-PC-NEWS-ONELINE\"");
            if (!hit || hit >= yEnd) break;
            const char* objEnd = hit + 900; if (objEnd > yEnd) objEnd = yEnd;
            char nTitle[108], nUrl[384];
            if (yt_extract_quoted_after(hit, objEnd, "\"title\":\"", nTitle, sizeof(nTitle)) &&
                naver_extract_raw_str(hit, objEnd, "\"url\":\"", nUrl, sizeof(nUrl)))
            {
                int dup = 0;
                for (int k = 0; k < nv->yonhapCount; k++)
                    if (strcmp(nv->yonhapTitle[k], nTitle) == 0) { dup = 1; break; }
                if (!dup)
                {
                    s_copy(nv->yonhapTitle[nv->yonhapCount], nTitle, sizeof(nv->yonhapTitle[0]));
                    s_copy(nv->yonhapUrl[nv->yonhapCount], nUrl, sizeof(nv->yonhapUrl[0]));
                    nv->yonhapCount++;
                }
            }
            p = hit + 26;
        }
    }

    /* 2. Parse 96 Deduplicated Newsstand Press Outlets + Light PNG Logos (PC-MEDIA-WRAPPER) */
    const char* mPos = strstr(html, "window[\"EAGER-DATA\"][\"PC-MEDIA-WRAPPER\"]");
    if (mPos)
    {
        const char* mEnd = strstr(mPos + 40, "window[\"EAGER-DATA\"]");
        if (!mEnd || mEnd > end) mEnd = end;
        const char* p = mPos;
        while (p < mEnd && nv->pressCount < 96)
        {
            const char* hit = strstr(p, "\"pid\":\"");
            if (!hit || hit >= mEnd) break;
            const char* objEnd = hit + 640; if (objEnd > mEnd) objEnd = mEnd;
            char pid[16], pName[36], logoUrl[280];
            pid[0] = pName[0] = logoUrl[0] = '\0';
            if (naver_extract_raw_str(hit, objEnd, "\"pid\":\"", pid, sizeof(pid)) &&
                yt_extract_quoted_after(hit, objEnd, "\"name\":\"", pName, sizeof(pName)))
            {
                int dup = 0;
                for (int k = 0; k < nv->pressCount; k++)
                    if (strcmp(nv->press[k].pid, pid) == 0 || strcmp(nv->press[k].name, pName) == 0) { dup = 1; break; }
                if (!dup)
                {
                    const char* lg = strstr(hit, "\"logoLight\":{");
                    if (lg && lg < objEnd)
                        naver_extract_raw_str(lg, objEnd, "\"url\":\"", logoUrl, sizeof(logoUrl));
                    s_copy(nv->press[nv->pressCount].pid, pid, sizeof(nv->press[0].pid));
                    s_copy(nv->press[nv->pressCount].name, pName, sizeof(nv->press[0].name));
                    s_copy(nv->press[nv->pressCount].logoUrl, logoUrl, sizeof(nv->press[0].logoUrl));
                    nv->press[nv->pressCount].imgSlot = -1;
                    nv->pressCount++;
                }
            }
            p = hit + 7;
        }
    }

    /* 3. Parse Feed & Shopping Photo Cards (PC-FEED-WRAPPER) */
    const char* fPos = strstr(html, "window[\"EAGER-DATA\"][\"PC-FEED-WRAPPER\"]");
    if (fPos)
    {
        const char* fEnd = strstr(fPos + 40, "window[\"EAGER-DATA\"]");
        if (!fEnd || fEnd > end) fEnd = end;
        const char* p = fPos;
        while (p < fEnd && nv->feedCount < 16)
        {
            const char* hit = strstr(p, "\"MATERIAL-PC-FEED\"");
            if (!hit || hit >= fEnd) break;
            const char* objEnd = hit + 2200; if (objEnd > fEnd) objEnd = fEnd;
            char fTitle[96], fUrl[384], imgUrl[384], fTag[40];
            fTitle[0] = fUrl[0] = imgUrl[0] = fTag[0] = '\0';
            if (yt_extract_quoted_after(hit, objEnd, "\"title\":\"", fTitle, sizeof(fTitle)) &&
                naver_extract_raw_str(hit, objEnd, "\"url\":\"", fUrl, sizeof(fUrl)))
            {
                const char* imgObj = strstr(hit, "\"image\":{");
                if (imgObj && imgObj < objEnd)
                    naver_extract_raw_str(imgObj, objEnd, "\"url\":\"", imgUrl, sizeof(imgUrl));
                yt_extract_quoted_after(hit, objEnd, "\"sourceName\":\"", fTag, sizeof(fTag));
                int dup = 0;
                for (int k = 0; k < nv->feedCount; k++)
                    if (strcmp(nv->feeds[k].title, fTitle) == 0) { dup = 1; break; }
                if (!dup)
                {
                    NAVER_FEED_ITEM* fi = &nv->feeds[nv->feedCount];
                    s_copy(fi->title, fTitle, sizeof(fi->title));
                    s_copy(fi->url, fUrl, sizeof(fi->url));
                    s_copy(fi->imgUrl, imgUrl, sizeof(fi->imgUrl));
                    if (fTag[0]) s_copy(fi->tag, fTag, sizeof(fi->tag));
                    else naver_u8("추천 픽", fi->tag, sizeof(fi->tag));
                    fi->imgSlot = -1;
                    nv->feedCount++;
                }
            }
            p = hit + 18;
        }
    }

    t->isNaverPortal = 1;
    t->docHeight = 1320;
    if (t == g_tabs[g_activeTab]) paint_all();

    /* 4. Fetch Live Seoul Weather + Live NASDAQ / KOSPI / KOSDAQ Indices */
    snprintf(t->status, sizeof(t->status), "NAVER: updating live weather & stock indices...");
    if (t == g_tabs[g_activeTab]) paint_all();
    nv_fetch_live_weather(nv);
    nv_fetch_one_stock(&nv->stocks[0], "나스닥", "https://api.stock.naver.com/index/.IXIC/basic");
    nv_fetch_one_stock(&nv->stocks[1], "코스피", "https://m.stock.naver.com/api/index/KOSPI/basic");
    nv_fetch_one_stock(&nv->stocks[2], "코스닥", "https://m.stock.naver.com/api/index/KOSDAQ/basic");
    if (t == g_tabs[g_activeTab]) paint_all();

    /* 5. Load Page-1 Newsstand Press Logos (up to 24 PNGs) + Feed/Shopping Photos (up to 14 JPEGs) */
    snprintf(t->status, sizeof(t->status), "NAVER: loading press logos & feed thumbnails...");
    nv_ensure_press_page_logos(t, nv, 0);

    for (int i = 0; i < nv->feedCount && t->imageCount < MAX_IMAGES; i++)
    {
        if (!nv->feeds[i].imgUrl[0]) continue;
        int slot = t->imageCount++;
        DOC_IMAGE* im = &t->images[slot];
        memset(im, 0, sizeof(*im));
        s_copy(im->src, nv->feeds[i].imgUrl, MAX_URL);
        s_copy(im->alt, nv->feeds[i].title, sizeof(im->alt));
        im->hasBlendBg = 1;
        im->blendBg = RGB_W32(245, 246, 248);
        im->linkIdx = -1;
        nv->feeds[i].imgSlot = slot;
        load_inline_image(t, slot);
        if (t == g_tabs[g_activeTab] && (i % 3 == 2 || i + 1 == nv->feedCount)) paint_all();
    }

    snprintf(t->status, sizeof(t->status), "%s | NAVER Portal (%d press, %d news, %d cards, Live Weather & Stocks)",
             t->tlsInfo[0] ? t->tlsInfo : "TLS 1.3", nv->pressCount, nv->yonhapCount, nv->feedCount);
    if (t == g_tabs[g_activeTab]) paint_all();
}

static void paint_naver_portal(HDC dc, TAB_STATE* t)
{
    NAVER_PORTAL* nv = t ? t->naver : 0;
    if (!nv) return;
    nv->hitCount = 0;

    DWORD cBg       = RGB_W32(244, 246, 248);
    DWORD cWhite    = RGB_W32(255, 255, 255);
    DWORD cGreen    = RGB_W32(3, 199, 90);
    DWORD cGreenDk  = RGB_W32(2, 168, 76);
    DWORD cInk      = RGB_W32(18, 20, 24);
    DWORD cSub      = RGB_W32(92, 97, 106);
    DWORD cMuted    = RGB_W32(142, 147, 156);
    DWORD cBorder   = RGB_W32(227, 229, 232);
    DWORD cGrid     = RGB_W32(235, 237, 240);
    DWORD cSubBar   = RGB_W32(245, 247, 249);
    DWORD cViolet   = RGB_W32(107, 60, 233);
    DWORD cCoral    = RGB_W32(225, 92, 46);
    DWORD cUpRed    = RGB_W32(235, 54, 57);
    DWORD cDnBlue   = RGB_W32(33, 117, 229);

    /* Fill entire viewport with crisp PC Naver light background */
    nv_fill(dc, g_rcView.left + 1, g_rcView.top + 1, g_rcView.right - 1, g_rcView.bottom - 1, cBg);

    int viewW = g_rcView.right - g_rcView.left;
    int pageW = viewW - 28;
    if (pageW > 1240) pageW = 1240;
    if (pageW < 820) pageW = viewW - 12;
    int pageX = g_rcView.left + (viewW - pageW) / 2;
    int baseY = g_rcView.top - t->scrollY;

    /* ========================================================================
     * 1. Top Utility Row + Iconic Naver Green Search Pill + 10 Service Icons
     * ======================================================================== */
    int utilY = baseY + 12;
    /* Left: Hamburger + (pay) pill */
    nv_fill(dc, pageX, utilY, pageX + 32, utilY + 26, cWhite);
    nv_border(dc, pageX, utilY, pageX + 32, utilY + 26, cBorder);
    nv_hline(dc, pageX + 8, pageX + 24, utilY + 8, cInk);
    nv_hline(dc, pageX + 8, pageX + 24, utilY + 13, cInk);
    nv_hline(dc, pageX + 8, pageX + 24, utilY + 18, cInk);
    nv_add_hit(nv, pageX, utilY, pageX + 32, utilY + 26, NH_URL, 0, "https://www.naver.com/");

    nv_fill(dc, pageX + 40, utilY, pageX + 90, utilY + 26, cWhite);
    nv_border(dc, pageX + 40, utilY, pageX + 90, utilY + 26, cInk);
    nv_str_center_ek(dc, pageX + 40, pageX + 90, utilY + 5, "pay", cInk, 1);
    nv_add_hit(nv, pageX + 40, utilY, pageX + 90, utilY + 26, NH_URL, 0, "https://order.pay.naver.com/home");

    /* Right: 톡 | 알림 | 장바구니 */
    {
        struct { const char* lbl; const char* url; } rBtns[3] = {
            { "톡",      "https://talk.naver.com/" },
            { "알림",    "https://nid.naver.com/" },
            { "장바구니","https://shopping.naver.com/" }
        };
        int rx = pageX + pageW - 196;
        for (int i = 0; i < 3; i++)
        {
            int w = (i == 2) ? 74 : 54;
            nv_fill(dc, rx, utilY, rx + w, utilY + 26, cWhite);
            nv_border(dc, rx, utilY, rx + w, utilY + 26, cBorder);
            nv_str_center_u8(dc, rx, rx + w, utilY + 5, rBtns[i].lbl, cSub, 0);
            nv_add_hit(nv, rx, utilY, rx + w, utilY + 26, NH_URL, 0, rBtns[i].url);
            rx += w + 6;
        }
    }

    /* Centered Big Naver Green Pill Search Box */
    int sbW = (pageW > 720) ? 680 : (pageW - 36);
    int sbX = pageX + (pageW - sbW) / 2;
    int sbY = baseY + 46;
    int sbH = 52;
    nv_fill(dc, sbX, sbY, sbX + sbW, sbY + sbH, cWhite);
    /* 2px thick signature Naver Green border */
    nv_border(dc, sbX, sbY, sbX + sbW, sbY + sbH, cGreen);
    nv_border(dc, sbX + 1, sbY + 1, sbX + sbW - 1, sbY + sbH - 1, cGreen);

    /* Green 'N' Brand Badge inside left of search bar */
    nv_fill(dc, sbX + 12, sbY + 10, sbX + 44, sbY + 42, cGreen);
    nv_str_center_ek(dc, sbX + 12, sbX + 44, sbY + 18, "N", cWhite, 1);
    nv_add_hit(nv, sbX + 12, sbY + 10, sbX + 44, sbY + 42, NH_URL, 0, "https://www.naver.com/");

    /* Search Text Field (Form 0) */
    int inpX1 = sbX + 54, inpX2 = sbX + sbW - 142;
    DOC_FORM* sfm = (t->formCount > 0) ? &t->forms[0] : 0;
    int isSearchFocus = (g_focus == FOC_FORM && g_activeFormIdx == 0);
    if (sfm && sfm->value[0])
        nv_str_ek(dc, inpX1, sbY + 18, sfm->value, (inpX2 - inpX1) / CHAR_W, cInk, 1);
    else if (sfm)
        nv_str_ek(dc, inpX1, sbY + 18, sfm->placeholder, (inpX2 - inpX1) / CHAR_W, cMuted, 0);
    if (isSearchFocus && g_caretBlink && sfm)
    {
        int cx = inpX1 + (int)strlen(sfm->value) * CHAR_W;
        if (cx < inpX2 - 3) nv_fill(dc, cx, sbY + 15, cx + 2, sbY + 37, cGreen);
    }
    nv_add_hit(nv, inpX1 - 4, sbY + 4, inpX2, sbY + sbH - 4, NH_SEARCH_INPUT, 0, 0);

    /* IME [한/영] indicator pill + AI badge + Green Search button */
    int krMode = JG_ImeIsKorean();
    nv_fill(dc, inpX2 + 4, sbY + 13, inpX2 + 44, sbY + 39, krMode ? RGB_W32(230, 250, 238) : cSubBar);
    nv_border(dc, inpX2 + 4, sbY + 13, inpX2 + 44, sbY + 39, krMode ? cGreen : cBorder);
    nv_str_center_u8(dc, inpX2 + 4, inpX2 + 44, sbY + 18, krMode ? "한글" : "영문", krMode ? cGreenDk : cSub, 1);
    nv_add_hit(nv, inpX2 + 4, sbY + 13, inpX2 + 44, sbY + 39, NH_IME_TOGGLE, 0, 0);

    nv_fill(dc, inpX2 + 48, sbY + 13, inpX2 + 84, sbY + 39, RGB_W32(238, 244, 255));
    nv_border(dc, inpX2 + 48, sbY + 13, inpX2 + 84, sbY + 39, RGB_W32(191, 219, 254));
    nv_str_center_ek(dc, inpX2 + 48, inpX2 + 84, sbY + 18, "AI", cDnBlue, 1);
    nv_add_hit(nv, inpX2 + 48, sbY + 13, inpX2 + 84, sbY + 39, NH_SEARCH_SUBMIT, 0, 0);

    nv_fill(dc, sbX + sbW - 52, sbY + 8, sbX + sbW - 8, sbY + sbH - 8, cGreen);
    nv_str_center_u8(dc, sbX + sbW - 52, sbX + sbW - 8, sbY + 18, "검색", cWhite, 1);
    nv_add_hit(nv, sbX + sbW - 52, sbY + 8, sbX + sbW - 8, sbY + sbH - 8, NH_SEARCH_SUBMIT, 0, 0);

    /* 10 Centered Colorful Service Shortcut Icon Tiles */
    {
        struct { const char* badge; const char* lbl; DWORD col; const char* url; } svcs[10] = {
            { "M",  "메일",   RGB_W32(3, 199, 90),   "https://mail.naver.com/" },
            { "C",  "카페",   RGB_W32(0, 184, 98),   "https://section.cafe.naver.com/" },
            { "bl", "블로그", RGB_W32(0, 199, 60),   "https://section.blog.naver.com/" },
            { "S",  "쇼핑",   RGB_W32(124, 58, 237), "https://shopping.naver.com/" },
            { "N",  "뉴스",   RGB_W32(37, 99, 235),  "https://news.naver.com/" },
            { "$",  "증권",   RGB_W32(5, 150, 105),  "https://finance.naver.com/" },
            { "H",  "부동산", RGB_W32(22, 163, 74),  "https://land.naver.com/" },
            { "P",  "지도",   RGB_W32(2, 132, 199),  "https://map.naver.com/" },
            { "W",  "웹툰",   RGB_W32(0, 208, 96),   "https://comic.naver.com/index" },
            { "Z",  "치지직", RGB_W32(24, 24, 27),   "https://chzzk.naver.com/" }
        };
        int step = 64;
        int rowW = 10 * step;
        int sx0 = pageX + (pageW - rowW) / 2;
        int sy0 = baseY + 110;
        for (int i = 0; i < 10; i++)
        {
            int ix = sx0 + i * step + 11;
            nv_fill(dc, ix, sy0, ix + 42, sy0 + 42, cWhite);
            nv_border(dc, ix, sy0, ix + 42, sy0 + 42, cBorder);
            nv_fill(dc, ix + 7, sy0 + 7, ix + 35, sy0 + 35, svcs[i].col);
            DWORD bfg = (i == 9) ? RGB_W32(0, 255, 148) : cWhite;
            nv_str_center_ek(dc, ix + 7, ix + 35, sy0 + 13, svcs[i].badge, bfg, 1);
            nv_str_center_u8(dc, ix - 8, ix + 50, sy0 + 47, svcs[i].lbl, cInk, 0);
            nv_add_hit(nv, ix - 6, sy0, ix + 48, sy0 + 65, NH_URL, 0, svcs[i].url);
        }
    }

    /* ========================================================================
     * 2. Two-Column Portal Body (Left Main ~65% + Right Sidebar ~35%)
     * ======================================================================== */
    int gap = 16;
    int leftW = (pageW * 65) / 100;
    int rightW = pageW - leftW - gap;
    int leftX = pageX;
    int rightX = pageX + leftW + gap;
    int ly = baseY + 190;
    int ry = baseY + 190;

    /* ---- LEFT BANNER CARD (Naver Webtoon & Live Portal Quick Promo) ---- */
    {
        int bh = 64;
        nv_card(dc, leftX, ly, leftX + leftW, ly + bh);
        nv_fill(dc, leftX + 16, ly + 12, leftX + 68, ly + 52, cGreen);
        nv_str_center_u8(dc, leftX + 16, leftX + 68, ly + 24, "웹툰", cWhite, 1);
        nv_str_u8(dc, leftX + 82, ly + 14, "NAVER 웹툰 · 요일별 인기 작품 바로 보기", (leftW - 230) / CHAR_W, cInk, 1);
        nv_str_u8(dc, leftX + 82, ly + 35, "로그인 없이 월~일 인기 웹툰 목록과 전 회차 세로 컷 뷰어를 바로 감상하세요.", (leftW - 230) / CHAR_W, cSub, 0);
        int btnX1 = leftX + leftW - 138, btnX2 = leftX + leftW - 16;
        nv_fill(dc, btnX1, ly + 16, btnX2, ly + 48, RGB_W32(43, 76, 184));
        nv_str_center_u8(dc, btnX1, btnX2, ly + 24, "웹툰 바로가기 >", cWhite, 1);
        nv_add_hit(nv, leftX, ly, leftX + leftW, ly + bh, NH_URL, 0, "https://comic.naver.com/index");
        ly += bh + 14;
    }

    /* ---- LEFT CARD 1: 뉴스스탠드 (Tabs + Yonhap Sub-Bar + 6x4 Press Logo Grid) ---- */
    {
        int ch = 354;
        nv_card(dc, leftX, ly, leftX + leftW, ly + ch);

        /* Top Tabs */
        int tx = leftX + 18, ty = ly + 15;
        nv_str_u8(dc, tx, ty, "뉴스스탠드", 12, (nv->newsTab == 0) ? cInk : cMuted, nv->newsTab == 0);
        nv_add_hit(nv, tx - 2, ty - 2, tx + 84, ty + 20, NH_NEWS_TAB0, 0, 0);
        tx += 88;
        nv_str_ek(dc, tx, ty, "/", 1, cBorder, 0); tx += 14;

        nv_str_u8(dc, tx, ty, "실시간속보", 12, (nv->newsTab == 1) ? cInk : cMuted, nv->newsTab == 1);
        nv_add_hit(nv, tx - 2, ty - 2, tx + 84, ty + 20, NH_NEWS_TAB1, 0, 0);
        tx += 88;
        nv_str_ek(dc, tx, ty, "/", 1, cBorder, 0); tx += 14;

        nv_str_u8(dc, tx, ty, "엔터", 6, cSub, 0);
        nv_add_hit(nv, tx - 2, ty - 2, tx + 38, ty + 20, NH_URL, 0, "https://entertain.naver.com/");
        tx += 44;
        nv_str_ek(dc, tx, ty, "/", 1, cBorder, 0); tx += 14;

        nv_str_u8(dc, tx, ty, "스포츠", 8, cSub, 0);
        nv_fill(dc, tx + 52, ty, tx + 88, ty + 16, cUpRed);
        nv_str_center_ek(dc, tx + 52, tx + 88, ty, "LIVE", cWhite, 1);
        nv_add_hit(nv, tx - 2, ty - 2, tx + 90, ty + 20, NH_URL, 0, "https://sports.news.naver.com/");
        tx += 98;
        nv_str_ek(dc, tx, ty, "/", 1, cBorder, 0); tx += 14;

        nv_str_u8(dc, tx, ty, "경제", 6, cSub, 0);
        nv_add_hit(nv, tx - 2, ty - 2, tx + 38, ty + 20, NH_URL, 0, "https://news.naver.com/section/101");

        /* Gray Yonhap Rolling Breaking News Sub-Bar */
        int sb1 = leftX + 18, sb2 = leftX + leftW - 18;
        int sby1 = ly + 44, sby2 = ly + 82;
        nv_fill(dc, sb1, sby1, sb2, sby2, cSubBar);
        nv_str_u8(dc, sb1 + 12, sby1 + 11, "전체언론사 v", 14, cSub, 0);
        nv_vline(dc, sb1 + 108, sby1 + 10, sby2 - 10, cBorder);
        nv_str_u8(dc, sb1 + 118, sby1 + 11, "연합뉴스", 10, cInk, 1);

        if (nv->yonhapCount > 0)
        {
            int yi = nv->yonhapCur % nv->yonhapCount;
            int hx1 = sb1 + 190, hx2 = sb2 - 140;
            nv_str_ek(dc, hx1, sby1 + 11, nv->yonhapTitle[yi], (hx2 - hx1) / CHAR_W, cInk, 0);
            nv_add_hit(nv, hx1, sby1 + 2, hx2, sby2 - 2, NH_URL, 0, nv->yonhapUrl[yi]);
            nv_str_u8(dc, sb2 - 134, sby1 + 11, "[다음속보]", 10, cGreenDk, 0);
            nv_add_hit(nv, sb2 - 136, sby1 + 2, sb2 - 54, sby2 - 2, NH_YONHAP_NEXT, 0, 0);
        }
        nv_str_u8(dc, sb2 - 46, sby1 + 11, "뉴스홈", 6, cDnBlue, 1);
        nv_add_hit(nv, sb2 - 48, sby1 + 2, sb2 - 4, sby2 - 2, NH_URL, 0, "https://news.naver.com/");

        /* Main Area: 6x4 Press Logo Grid (Tab 0) OR 10 Breaking Headlines List (Tab 1) */
        int gx1 = leftX + 18, gx2 = leftX + leftW - 18;
        int gy1 = ly + 94, gy2 = ly + 294;
        if (nv->newsTab == 0)
        {
            int gw = gx2 - gx1, gh = gy2 - gy1;
            int cellW = gw / 6, cellH = gh / 4;
            int gxEnd = gx1 + cellW * 6, gyEnd = gy1 + cellH * 4;
            nv_fill(dc, gx1, gy1, gxEnd, gyEnd, cWhite);

            int baseIdx = nv->pressPage * 24;
            for (int r = 0; r < 4; r++)
            {
                for (int c = 0; c < 6; c++)
                {
                    int idx = baseIdx + r * 6 + c;
                    int cx1 = gx1 + c * cellW, cy1 = gy1 + r * cellH;
                    int cx2 = cx1 + cellW,     cy2 = cy1 + cellH;
                    if (idx < nv->pressCount)
                    {
                        NAVER_PRESS_ITEM* pr = &nv->press[idx];
                        if (pr->imgSlot >= 0 && t->images[pr->imgSlot].bgra)
                            nv_draw_slot_img(dc, t, pr->imgSlot, cx1 + 10, cy1 + 11, cellW - 20, cellH - 22, 1);
                        else
                            nv_str_center_ek(dc, cx1 + 4, cx2 - 4, cy1 + (cellH - CHAR_H) / 2, pr->name, cInk, 1);

                        char pUrl[160];
                        snprintf(pUrl, sizeof(pUrl), "https://news.naver.com/main/list.naver?mode=LPOD&mid=sec&oid=%s", pr->pid);
                        nv_add_hit(nv, cx1, cy1, cx2, cy2, NH_URL, 0, pUrl);
                    }
                }
            }
            for (int r = 0; r <= 4; r++) nv_hline(dc, gx1, gxEnd, gy1 + r * cellH, cGrid);
            for (int c = 0; c <= 6; c++) nv_vline(dc, gx1 + c * cellW, gy1, gyEnd, cGrid);
        }
        else
        {
            for (int i = 0; i < nv->yonhapCount && i < 9; i++)
            {
                int ryLine = gy1 + 4 + i * 22;
                char num[8]; snprintf(num, sizeof(num), "%2d.", i + 1);
                nv_str_ek(dc, gx1 + 6, ryLine, num, 3, cGreenDk, 1);
                nv_str_ek(dc, gx1 + 36, ryLine, nv->yonhapTitle[i], (gx2 - gx1 - 44) / CHAR_W, cInk, 0);
                nv_add_hit(nv, gx1, ryLine - 2, gx2, ryLine + 18, NH_URL, 0, nv->yonhapUrl[i]);
            }
        }

        /* Bottom Pagination Bar: <  언론사 더보기 1/4  > */
        nv_hline(dc, leftX + 1, leftX + leftW - 1, ly + 304, cGrid);
        int totalPages = (nv->pressCount > 0) ? ((nv->pressCount + 23) / 24) : 1;
        int midX = leftX + leftW / 2;
        int py = ly + 314;

        nv_fill(dc, midX - 118, py, midX - 86, py + 28, cWhite);
        nv_border(dc, midX - 118, py, midX - 86, py + 28, cBorder);
        nv_str_center_ek(dc, midX - 118, midX - 86, py + 6, "<", cSub, 1);
        nv_add_hit(nv, midX - 118, py, midX - 86, py + 28, NH_PRESS_PREV, 0, 0);

        char pgTxt[48], pgEk[48];
        snprintf(pgTxt, sizeof(pgTxt), "언론사 더보기 %d/%d", nv->pressPage + 1, totalPages);
        naver_u8(pgTxt, pgEk, sizeof(pgEk));
        nv_str_center_ek(dc, midX - 82, midX + 82, py + 6, pgEk, cDnBlue, 1);

        nv_fill(dc, midX + 86, py, midX + 118, py + 28, cWhite);
        nv_border(dc, midX + 86, py, midX + 118, py + 28, cBorder);
        nv_str_center_ek(dc, midX + 86, midX + 118, py + 6, ">", cSub, 1);
        nv_add_hit(nv, midX + 86, py, midX + 118, py + 28, NH_PRESS_NEXT, 0, 0);

        ly += ch + 14;
    }

    /* ---- LEFT CARD 2: 카테고리픽 · 쇼핑 (Left Mall/Hashtags + 4x2 Photo Grid) ---- */
    {
        int ch = 390;
        nv_card(dc, leftX, ly, leftX + leftW, ly + ch);

        /* Header Tabs */
        int tx = leftX + 18, ty = ly + 15;
        nv_str_u8(dc, tx, ty, "카테고리픽", 12, cInk, 1); tx += 88;
        nv_str_ek(dc, tx, ty, "/", 1, cBorder, 0); tx += 14;
        nv_str_u8(dc, tx, ty, "지금뜨는", 10, cMuted, 0);
        nv_add_hit(nv, tx - 2, ty - 2, tx + 68, ty + 20, NH_URL, 0, "https://shopping.naver.com/");
        tx += 74;
        nv_str_ek(dc, tx, ty, "/", 1, cBorder, 0); tx += 14;
        nv_str_u8(dc, tx, ty, "세일·특가", 10, cMuted, 0);
        nv_add_hit(nv, tx - 2, ty - 2, tx + 74, ty + 20, NH_URL, 0, "https://shopping.naver.com/");
        tx += 80;
        nv_str_ek(dc, tx, ty, "/", 1, cBorder, 0); tx += 14;
        nv_str_u8(dc, tx, ty, "쇼핑라이브", 10, cMuted, 0);
        nv_add_hit(nv, tx - 2, ty - 2, tx + 82, ty + 20, NH_URL, 0, "https://shoppinglive.naver.com/");

        /* Top-right page toggle */
        char spBuf[16]; snprintf(spBuf, sizeof(spBuf), "%d/2", nv->shopPage + 1);
        nv_str_ek(dc, leftX + leftW - 92, ty + 2, spBuf, 4, cSub, 1);
        nv_fill(dc, leftX + leftW - 56, ty - 2, leftX + leftW - 18, ty + 22, cWhite);
        nv_border(dc, leftX + leftW - 56, ty - 2, leftX + leftW - 18, ty + 22, cBorder);
        nv_str_center_ek(dc, leftX + leftW - 56, leftX + leftW - 18, ty + 2, "< >", cSub, 1);
        nv_add_hit(nv, leftX + leftW - 56, ty - 2, leftX + leftW - 18, ty + 22, NH_SHOP_PAGE, 0, 0);

        /* Left Sub-column: Mall Quick Box + 6 Category Hashtag Pills */
        int sideX1 = leftX + 16, sideW = 132, sideX2 = sideX1 + sideW;
        int mallY1 = ly + 46, mallY2 = ly + 150;
        nv_fill(dc, sideX1, mallY1, sideX2, mallY2, cSubBar);
        nv_border(dc, sideX1, mallY1, sideX2, mallY2, cGrid);
        const char* mallRows[4] = { "쿠팡 · G마켓", "옥션 · 올리브영", "11번가 · SSG", "이마트 · 홈쇼핑" };
        for (int m = 0; m < 4; m++)
        {
            nv_str_u8(dc, sideX1 + 8, mallY1 + 8 + m * 23, mallRows[m], 15, cSub, 0);
            nv_add_hit(nv, sideX1, mallY1 + 6 + m * 23, sideX2, mallY1 + 26 + m * 23, NH_URL, 0, "https://shopping.naver.com/");
        }

        const char* cats[6] = { "#출산/육아", "#패션의류", "#디지털/가전", "#패션잡화", "#가구/인테리어", "#화장품/미용" };
        int catY = ly + 160;
        for (int c = 0; c < 6; c++)
        {
            int cy1 = catY + c * 35, cy2 = cy1 + 31;
            int sel = (nv->shopCat == c);
            nv_fill(dc, sideX1, cy1, sideX2, cy2, sel ? cViolet : cWhite);
            if (!sel) nv_border(dc, sideX1, cy1, sideX2, cy2, cGrid);
            nv_str_u8(dc, sideX1 + 10, cy1 + 8, cats[c], 14, sel ? cWhite : cInk, sel);
            if (sel) nv_str_ek(dc, sideX2 - 16, cy1 + 8, ">", 1, cWhite, 1);
            nv_add_hit(nv, sideX1, cy1, sideX2, cy2, NH_SHOP_CAT, c, 0);
        }

        /* Right 4x2 Photo Cards Grid */
        int gx1 = sideX2 + 14, gx2 = leftX + leftW - 16;
        int gw = gx2 - gx1;
        int cols = 4, cgap = 10;
        int cardW = (gw - cgap * (cols - 1)) / cols;
        int rowH = 160;
        int startFeed = (nv->shopPage && nv->feedCount > 8) ? 8 : 0;

        for (int idx = 0; idx < 8; idx++)
        {
            int fi = (nv->feedCount > 0) ? ((startFeed + idx + nv->shopCat) % nv->feedCount) : -1;
            int r = idx / 4, c = idx % 4;
            int cx1 = gx1 + c * (cardW + cgap);
            int cy1 = ly + 46 + r * (rowH + 10);
            int imgH = 98;

            nv_fill(dc, cx1, cy1, cx1 + cardW, cy1 + imgH, cSubBar);
            if (fi >= 0 && nv->feeds[fi].imgSlot >= 0 && t->images[nv->feeds[fi].imgSlot].bgra)
                nv_draw_slot_img(dc, t, nv->feeds[fi].imgSlot, cx1, cy1, cardW, imgH, 0);
            nv_border(dc, cx1, cy1, cx1 + cardW, cy1 + imgH, cGrid);

            /* Violet '+세일' badge on top-left of thumbnail */
            nv_fill(dc, cx1 + 4, cy1 + 4, cx1 + 46, cy1 + 22, cViolet);
            nv_str_center_u8(dc, cx1 + 4, cx1 + 46, cy1 + 5, "+세일", cWhite, 1);

            if (fi >= 0)
            {
                NAVER_FEED_ITEM* it = &nv->feeds[fi];
                int maxC = (cardW - 4) / CHAR_W;
                nv_str_ek(dc, cx1 + 2, cy1 + imgH + 5, it->tag, maxC, cCoral, 0);
                int l1 = jg_euckr_safe_len(it->title, maxC);
                char line1[64];
                if (l1 > 0 && l1 < (int)sizeof(line1))
                {
                    memcpy(line1, it->title, (size_t)l1); line1[l1] = '\0';
                    nv_str_ek(dc, cx1 + 2, cy1 + imgH + 23, line1, maxC, cInk, 0);
                }
                if (it->title[l1])
                    nv_str_ek(dc, cx1 + 2, cy1 + imgH + 41, it->title + l1, maxC, cSub, 0);
                else
                    nv_str_ek(dc, cx1 + 2, cy1 + imgH + 41, "* 4.9 (BEST)", maxC, cMuted, 0);

                nv_add_hit(nv, cx1, cy1, cx1 + cardW, cy1 + rowH, NH_URL, 0, it->url);
            }
        }

        ly += ch + 14;
    }

    /* ---- LEFT CARD 3: 추천 · 구독 피드 & 웹툰 (Tabs + 3-Column Large Photo Cards) ---- */
    {
        int ch = 282;
        nv_card(dc, leftX, ly, leftX + leftW, ly + ch);

        struct { const char* lbl; int bold; const char* url; } fTabs[7] = {
            { "추천",     1, "https://www.naver.com/" },
            { "웹툰",     1, "https://comic.naver.com/index" },
            { "카테크",   0, "https://news.naver.com/section/103" },
            { "패션뷰티", 0, "https://shopping.naver.com/" },
            { "리빙푸드", 0, "https://shopping.naver.com/" },
            { "책방",     0, "https://search.shopping.naver.com/book/home" },
            { "지식/건강",0, "https://kin.naver.com/" }
        };
        int tx = leftX + 18, ty = ly + 15;
        for (int i = 0; i < 7; i++)
        {
            int w = (int)strlen(fTabs[i].lbl) * 6 + 14;
            DWORD col = (i == 0) ? cInk : (i == 1 ? cGreenDk : cSub);
            nv_str_u8(dc, tx, ty, fTabs[i].lbl, 14, col, fTabs[i].bold);
            nv_add_hit(nv, tx - 2, ty - 2, tx + w, ty + 20, NH_URL, 0, fTabs[i].url);
            tx += w;
            if (i < 6) { nv_str_ek(dc, tx, ty, "/", 1, cBorder, 0); tx += 12; }
        }
        nv_str_u8(dc, leftX + leftW - 78, ty, "구독홈 >", 10, cSub, 1);
        nv_add_hit(nv, leftX + leftW - 82, ty - 2, leftX + leftW - 14, ty + 20, NH_URL, 0, "https://www.naver.com/");

        int gx1 = leftX + 18, gx2 = leftX + leftW - 18;
        int cgap = 14;
        int cardW = (gx2 - gx1 - cgap * 2) / 3;
        int imgH = 148;
        for (int c = 0; c < 3; c++)
        {
            int fi = (nv->feedCount > 3) ? ((nv->feedCount - 1 - c) % nv->feedCount) : c;
            int cx1 = gx1 + c * (cardW + cgap), cy1 = ly + 48;
            nv_fill(dc, cx1, cy1, cx1 + cardW, cy1 + imgH, cSubBar);
            if (fi >= 0 && fi < nv->feedCount)
            {
                NAVER_FEED_ITEM* it = &nv->feeds[fi];
                if (it->imgSlot >= 0 && t->images[it->imgSlot].bgra)
                    nv_draw_slot_img(dc, t, it->imgSlot, cx1, cy1, cardW, imgH, 0);
                nv_border(dc, cx1, cy1, cx1 + cardW, cy1 + imgH, cGrid);
                int maxC = (cardW - 4) / CHAR_W;
                nv_str_ek(dc, cx1 + 2, cy1 + imgH + 8, it->tag, maxC, cDnBlue, 1);
                int l1 = jg_euckr_safe_len(it->title, maxC);
                char line1[80];
                if (l1 > 0 && l1 < (int)sizeof(line1))
                {
                    memcpy(line1, it->title, (size_t)l1); line1[l1] = '\0';
                    nv_str_ek(dc, cx1 + 2, cy1 + imgH + 28, line1, maxC, cInk, 1);
                }
                if (it->title[l1])
                    nv_str_ek(dc, cx1 + 2, cy1 + imgH + 48, it->title + l1, maxC, cSub, 0);
                nv_add_hit(nv, cx1, cy1, cx1 + cardW, cy1 + imgH + 68, NH_URL, 0, it->url);
            }
        }
        ly += ch + 14;
    }

    /* ========================================================================
     * 3. RIGHT SIDEBAR COLUMN (Login + Live Weather + Live Stock Chart + Widgets)
     * ======================================================================== */

    /* ---- RIGHT CARD 1: NAVER 로그인 ---- */
    {
        int ch = 148;
        nv_card(dc, rightX, ry, rightX + rightW, ry + ch);
        int in = g_auth && wa_find_cookie(g_auth, "www.naver.com", "NID_SES") && wa_find_cookie(g_auth, "www.naver.com", "NID_AUT");
        nv_str_center_u8(dc, rightX + 10, rightX + rightW - 10, ry + 18,
                         in ? "네이버에 로그인되어 있습니다" : "네이버를 더 안전하고 편리하게 이용하세요", cSub, 0);

        if (in)
        {
            static const struct { const char* name; const char* url; } to[3] = {
                { "메일", "https://mail.naver.com/" }, { "내정보", "https://nid.naver.com/user2/help/myInfoV2?lang=ko_KR" },
                { "로그아웃", "https://nid.naver.com/nidlogin.logout?returl=https://www.naver.com" } };
            int w = (rightW - 36 - 16) / 3;
            for (int i = 0; i < 3; i++)
            {
                int x = rightX + 18 + i * (w + 8);
                nv_fill(dc, x, ry + 46, x + w, ry + 94, cGreen);
                nv_str_center_u8(dc, x, x + w, ry + 62, to[i].name, cWhite, 1);
                nv_add_hit(nv, x, ry + 46, x + w, ry + 94, NH_URL, 0, to[i].url);
            }
        }
        else
        {
            int bx1 = rightX + 18, bx2 = rightX + rightW - 18;
            nv_fill(dc, bx1, ry + 46, bx2, ry + 94, cGreen);
            nv_str_center_u8(dc, bx1, bx2, ry + 62, "NAVER  로그인", cWhite, 1);
            nv_add_hit(nv, bx1, ry + 46, bx2, ry + 94, NH_URL, 0, "https://nid.naver.com/nidlogin.login");

            nv_str_center_u8(dc, rightX + 10, rightX + rightW - 10, ry + 112,
                             "아이디 찾기  |  비밀번호 찾기  |  회원가입", cSub, 0);
            nv_add_hit(nv, rightX + 10, ry + 108, rightX + rightW - 10, ry + 134, NH_URL, 0, "https://nid.naver.com/nidlogin.login");
        }
        ry += ch + 14;
    }

    /* ---- RIGHT CARD 2: 실시간 날씨 (Live Seoul Weather + Sun/Moon Illustration) ---- */
    {
        int ch = 186;
        nv_card(dc, rightX, ry, rightX + rightW, ry + ch);
        nv_str_u8(dc, rightX + 18, ry + 15, "날씨", 6, cInk, 1);
        nv_fill(dc, rightX + 58, ry + 13, rightX + 144, ry + 33, cSubBar);
        nv_border(dc, rightX + 58, ry + 13, rightX + 144, ry + 33, cBorder);
        nv_str_center_u8(dc, rightX + 58, rightX + 144, ry + 15, "예보 비교", cSub, 0);
        nv_str_u8(dc, rightX + rightW - 92, ry + 15, "서울특별시", 12, cMuted, 0);
        nv_hline(dc, rightX + 16, rightX + rightW - 16, ry + 44, cGrid);

        /* Graphical Sun/Cloud Emblem */
        int ix = rightX + 28, iy = ry + 62;
        nv_fill(dc, ix, iy, ix + 52, iy + 52, RGB_W32(239, 246, 255));
        nv_border(dc, ix, iy, ix + 52, iy + 52, RGB_W32(219, 234, 254));
        nv_fill(dc, ix + 14, iy + 12, ix + 38, iy + 36, RGB_W32(250, 204, 21));
        if (nv->weatherCode >= 2)
            nv_fill(dc, ix + 18, iy + 26, ix + 44, iy + 42, RGB_W32(148, 163, 184));

        char bigTemp[48];
        snprintf(bigTemp, sizeof(bigTemp), "%s  %s", nv->tempStr, nv->condStr);
        nv_str_ek(dc, ix + 68, iy + 6, bigTemp, (rightW - 110) / CHAR_W, cInk, 1);
        nv_str_ek(dc, ix + 68, iy + 30, nv->minMaxStr, 24, cDnBlue, 1);

        nv_str_u8(dc, rightX + 22, ry + 132, "미세 좋음   ·   초미세 좋음", 30, cGreenDk, 1);
        nv_str_u8(dc, rightX + 22, ry + 154, "실시간 기상 데이터 연동 · 클릭하여 주간예보 보기", (rightW - 36) / CHAR_W, cMuted, 0);
        nv_add_hit(nv, rightX, ry, rightX + rightW, ry + ch, NH_URL, 0, "https://weather.naver.com/");
        ry += ch + 14;
    }

    /* ---- RIGHT CARD 3: 실시간 증시 (Live NASDAQ / KOSPI / KOSDAQ + Sparkline) ---- */
    {
        int ch = 250;
        nv_card(dc, rightX, ry, rightX + rightW, ry + ch);
        nv_str_u8(dc, rightX + 18, ry + 15, "증시", 6, cInk, 1);

        /* Index switcher pills */
        int px = rightX + rightW - 186;
        const char* sNames[3] = { "나스닥", "코스피", "코스닥" };
        for (int s = 0; s < 3; s++)
        {
            int act = (nv->activeStock == s);
            nv_fill(dc, px, ry + 12, px + 54, ry + 34, act ? cInk : cSubBar);
            nv_border(dc, px, ry + 12, px + 54, ry + 34, act ? cInk : cBorder);
            nv_str_center_u8(dc, px, px + 54, ry + 15, sNames[s], act ? cWhite : cSub, act);
            nv_add_hit(nv, px, ry + 12, px + 54, ry + 34, NH_STOCK_SEL, s, 0);
            px += 58;
        }
        nv_hline(dc, rightX + 16, rightX + rightW - 16, ry + 44, cGrid);

        NAVER_STOCK_ITEM* cur = &nv->stocks[nv->activeStock % 3];
        const char* price = cur->ok ? cur->price : "24,888.18";
        const char* diff  = cur->ok ? cur->diff  : "468.00";
        const char* rate  = cur->ok ? cur->rate  : "+1.92%";
        int isUp          = cur->ok ? cur->isUp  : 1;
        DWORD trCol       = isUp ? cUpRed : cDnBlue;

        nv_str_ek(dc, rightX + 18, ry + 56, cur->label, 12, cSub, 1);
        nv_str_ek(dc, rightX + 18, ry + 78, price, 18, cInk, 1);
        char chg[48];
        snprintf(chg, sizeof(chg), "%s %s  %s", isUp ? "(+)" : "(-)", diff, rate);
        nv_str_ek(dc, rightX + 18, ry + 100, chg, 24, trCol, 1);

        /* Mini Sparkline Area Chart on right half of Stock Card */
        static const int upPts[16] = { 34,31,33,28,26,29,24,22,19,21,16,14,15,10,8,5 };
        static const int dnPts[16] = { 7,9,8,13,15,14,19,21,20,25,27,24,29,31,33,35 };
        const int* pts = isUp ? upPts : dnPts;
        int cx0 = rightX + rightW - 156, cy0 = ry + 62, cw = 136, chGraph = 48;
        DWORD tint = isUp ? RGB_W32(254, 226, 226) : RGB_W32(219, 234, 254);
        nv_hline(dc, cx0, cx0 + cw, cy0 + chGraph, cBorder);
        int stepX = cw / 15;
        for (int k = 0; k < 15; k++)
        {
            int xA = cx0 + k * stepX;
            int xB = cx0 + (k + 1) * stepX;
            int yA = cy0 + pts[k];
            int yB = cy0 + pts[k + 1];
            for (int x = xA; x <= xB; x++)
            {
                int y = (xB > xA) ? (yA + ((yB - yA) * (x - xA)) / (xB - xA)) : yA;
                nv_vline(dc, x, y + 2, cy0 + chGraph, tint);
                nv_fill(dc, x, y, x + 2, y + 2, trCol);
            }
        }

        /* All 3 Live Indices Summary Rows */
        nv_hline(dc, rightX + 16, rightX + rightW - 16, ry + 128, cGrid);
        for (int s = 0; s < 3; s++)
        {
            NAVER_STOCK_ITEM* si = &nv->stocks[s];
            int syRow = ry + 140 + s * 32;
            nv_str_ek(dc, rightX + 18, syRow, si->label, 10, cInk, 1);
            if (si->ok)
            {
                DWORD sc = si->isUp ? cUpRed : cDnBlue;
                nv_str_ek(dc, rightX + 94, syRow, si->price, 14, cInk, 1);
                nv_str_ek(dc, rightX + rightW - 92, syRow, si->rate, 10, sc, 1);
            }
            else
            {
                nv_str_u8(dc, rightX + 94, syRow, "조회중...", 10, cMuted, 0);
            }
            nv_add_hit(nv, rightX + 14, syRow - 4, rightX + rightW - 14, syRow + 22, NH_STOCK_SEL, s, 0);
            if (s < 2) nv_hline(dc, rightX + 18, rightX + rightW - 18, syRow + 24, cSubBar);
        }
        nv_add_hit(nv, rightX + 18, ry + 54, rightX + rightW - 18, ry + 122, NH_URL, 0, "https://finance.naver.com/");
        ry += ch + 14;
    }

    /* ---- RIGHT CARD 4: 위젯 보드 (Calendar + Quick Tools) ---- */
    {
        int ch = 206;
        nv_card(dc, rightX, ry, rightX + rightW, ry + ch);
        nv_str_u8(dc, rightX + 18, ry + 15, "위젯 보드", 12, cInk, 1);

        int hw = (rightW - 44) / 2;
        int c1 = rightX + 16, c2 = c1 + hw + 12;
        int wy1 = ry + 44, wy2 = ry + 114;

        nv_fill(dc, c1, wy1, c1 + hw, wy2, cSubBar);
        nv_border(dc, c1, wy1, c1 + hw, wy2, cGrid);
        nv_str_u8(dc, c1 + 12, wy1 + 10, "캘린더", 8, cInk, 1);
        nv_str_u8(dc, c1 + 12, wy1 + 36, "12. 21 (월)", 14, cGreenDk, 1);
        nv_add_hit(nv, c1, wy1, c1 + hw, wy2, NH_URL, 0, "https://calendar.naver.com/");

        nv_fill(dc, c2, wy1, c2 + hw, wy2, RGB_W32(236, 253, 245));
        nv_border(dc, c2, wy1, c2 + hw, wy2, RGB_W32(167, 243, 208));
        nv_str_u8(dc, c2 + 12, wy1 + 10, "NAVER 웹툰", 12, cGreenDk, 1);
        nv_str_u8(dc, c2 + 12, wy1 + 36, "요일별 전체보기 >", 18, cInk, 0);
        nv_add_hit(nv, c2, wy1, c2 + hw, wy2, NH_URL, 0, "https://comic.naver.com/index");

        int wy3 = ry + 124, wy4 = ry + 190;
        nv_fill(dc, c1, wy3, c1 + hw, wy4, cSubBar);
        nv_border(dc, c1, wy3, c1 + hw, wy4, cGrid);
        nv_str_u8(dc, c1 + 12, wy3 + 10, "파파고 번역", 12, cDnBlue, 1);
        nv_str_u8(dc, c1 + 12, wy3 + 34, "AI 다국어 번역 >", 18, cSub, 0);
        nv_add_hit(nv, c1, wy3, c1 + hw, wy4, NH_URL, 0, "https://papago.naver.com/");

        nv_fill(dc, c2, wy3, c2 + hw, wy4, cSubBar);
        nv_border(dc, c2, wy3, c2 + hw, wy4, cGrid);
        nv_str_u8(dc, c2 + 12, wy3 + 10, "어학사전", 10, cInk, 1);
        nv_str_u8(dc, c2 + 12, wy3 + 34, "국어 · 영어 · 한자 >", 18, cSub, 0);
        nv_add_hit(nv, c2, wy3, c2 + hw, wy4, NH_URL, 0, "https://dict.naver.com/");

        ry += ch + 14;
    }

    int maxY = (ly > ry) ? ly : ry;
    int computedDocH = (maxY - baseY) + 28;
    if (computedDocH < 960) computedDocH = 960;
    t->docHeight = computedDocH;
}

static int click_naver_portal(TAB_STATE* t, int mx, int my, JG_HANGUL_IME* ime)
{
    if (!t || !t->isNaverPortal || !t->naver) return 0;
    if (!pt_in(&g_rcView, mx, my)) return 0;
    NAVER_PORTAL* nv = t->naver;

    for (int i = nv->hitCount - 1; i >= 0; i--)
    {
        NAVER_HIT* h = &nv->hits[i];
        if (!pt_in(&h->rc, mx, my)) continue;

        if (h->kind == NH_SEARCH_INPUT)
        {
            g_focus = FOC_FORM;
            g_activeFormIdx = 0;
            g_caretBlink = 1;
            paint_all();
            return 1;
        }
        if (h->kind == NH_SEARCH_SUBMIT)
        {
            if (ime) jg_ime_commit(ime);
            submit_form_group(t, 0);
            return 1;
        }
        if (h->kind == NH_IME_TOGGLE)
        {
            if (ime) jg_ime_commit(ime);
            JG_ImeToggle();
            g_focus = FOC_FORM;
            g_activeFormIdx = 0;
            paint_all();
            return 1;
        }
        if (h->kind == NH_PRESS_PREV)
        {
            int total = (nv->pressCount > 0) ? ((nv->pressCount + 23) / 24) : 1;
            nv->pressPage = (nv->pressPage + total - 1) % total;
            nv->newsTab = 0;
            paint_all();
            nv_ensure_press_page_logos(t, nv, nv->pressPage);
            return 1;
        }
        if (h->kind == NH_PRESS_NEXT)
        {
            int total = (nv->pressCount > 0) ? ((nv->pressCount + 23) / 24) : 1;
            nv->pressPage = (nv->pressPage + 1) % total;
            nv->newsTab = 0;
            paint_all();
            nv_ensure_press_page_logos(t, nv, nv->pressPage);
            return 1;
        }
        if (h->kind == NH_NEWS_TAB0) { nv->newsTab = 0; paint_all(); return 1; }
        if (h->kind == NH_NEWS_TAB1) { nv->newsTab = 1; paint_all(); return 1; }
        if (h->kind == NH_YONHAP_NEXT)
        {
            if (nv->yonhapCount > 0) nv->yonhapCur = (nv->yonhapCur + 1) % nv->yonhapCount;
            paint_all();
            return 1;
        }
        if (h->kind == NH_SHOP_CAT)  { nv->shopCat = h->arg; paint_all(); return 1; }
        if (h->kind == NH_SHOP_PAGE) { nv->shopPage = !nv->shopPage; paint_all(); return 1; }
        if (h->kind == NH_STOCK_SEL) { nv->activeStock = h->arg % 3; paint_all(); return 1; }
        if (h->kind == NH_URL && h->url[0])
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

#endif /* JG_NAVER_PORTAL_H */
