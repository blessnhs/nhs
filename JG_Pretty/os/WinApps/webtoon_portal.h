/*
 * webtoon_portal.h - PC Naver Webtoon (comic.naver.com) Native Graphical UI & Seamless Strip Viewer
 * Implements:
 *   1) /index         : Featured weekday 5-card row, Genre Top 5, New Releases, Right Realtime Top 5 rankings
 *   2) /webtoon       : 7-Column (Mon..Sun x 6 rows = 42 covers) All-Weekday Table & Single-Weekday 5-Col Grid + Search
 *   3) /webtoon/list  : Hero Cover + Synopsis + Tags + [첫화 보기] + 20 Episode Rows (202x120 thumbs, ★score, date, pages 1..10)
 *   4) /webtoon/detail: Pure white seamless end-to-end continuous vertical strip comic viewer (0px gap, 0px border, auto-prefetch)
 */
#ifndef JG_WEBTOON_PORTAL_H
#define JG_WEBTOON_PORTAL_H

enum {
    WT_VIEW_INDEX = 0,
    WT_VIEW_WEEKDAY,
    WT_VIEW_LIST,
    WT_VIEW_DETAIL
};

enum {
    WTH_NONE = 0,
    WTH_URL,
    WTH_SEARCH_INPUT,
    WTH_SEARCH_SUBMIT,
    WTH_IME_TOGGLE,
    WTH_SCROLL_TOP,
    WTH_SCROLL_DOWN
};

#define WT_MAX_CUTS      160
#define WT_CUT_MEM_LIMIT (136U * 1024U * 1024U)

typedef struct {
    RECT rc;
    int  kind;
    char url[MAX_URL];
} WT_HIT;

typedef struct {
    int  titleId;
    char title[72];
    char author[56];
    char thumbUrl[280];
    int  up;
    int  isNew;
    int  imgSlot;
} WT_CARD;

typedef struct {
    int  no;
    char subtitle[72];
    char starStr[16];
    char dateStr[20];
    char thumbUrl[280];
    int  charge;
    int  imgSlot;
} WT_EP_ITEM;

typedef struct {
    char  url[192];
    int   w;
    int   h;
    BYTE  loaded;
    BYTE  failed;
    BYTE  inFlight;
    BYTE* bgra;
} WT_CUT;

typedef struct WEBTOON_PORTAL_TAG {
    int        viewMode;       /* WT_VIEW_* */
    char       activeWeek[16]; /* "", "mon".."sun", "new", "search" */
    char       searchKw[96];

    /* /index & /webtoon data */
    WT_CARD    dayCards[7][7]; /* Mon..Sun top 7 each (for 7-col table & rankings) */
    int        dayCounts[7];
    WT_CARD    gridCards[30];  /* Single weekday / search / featured cards */
    int        gridCount;
    WT_CARD    newCards[6];    /* 이달의 신작 */
    int        newCount;

    /* /webtoon/list data */
    char       listTitleId[24];
    char       heroTitle[80];
    char       heroAuthor[80];
    char       heroPubAge[48];
    char       heroSynopsis[320];
    char       heroTags[5][28];
    int        heroTagCount;
    int        heroFavCount;
    int        heroFirstNo;
    char       heroCoverUrl[280];
    int        heroCoverSlot;
    int        epTotalCount;
    int        epPage;
    int        epTotalPages;
    int        epFirstPage;
    int        epLastPage;
    int        epSortAsc;      /* 0=DESC (최신화부터), 1=ASC (1화부터) */
    int        epCount;
    WT_EP_ITEM eps[20];

    /* /webtoon/detail seamless strip data */
    char       detTitleId[24];
    char       detTitle[80];
    int        detEpNo;
    int        cutCount;
    int        cutLoadedCount;
    DWORD      cutTotalBytes;
    WT_CUT     cuts[WT_MAX_CUTS];

    int        hitCount;
    WT_HIT     hits[220];
} WEBTOON_PORTAL;

static void wt_free_cuts(WEBTOON_PORTAL* wt)
{
    if (!wt) return;
    for (int i = 0; i < WT_MAX_CUTS; i++)
    {
        if (wt->cuts[i].bgra)
        {
            free(wt->cuts[i].bgra);
            wt->cuts[i].bgra = 0;
        }
        wt->cuts[i].loaded = 0;
        wt->cuts[i].failed = 0;
        wt->cuts[i].inFlight = 0;
        wt->cuts[i].w = 0;
        wt->cuts[i].h = 0;
    }
    wt->cutCount = 0;
    wt->cutLoadedCount = 0;
    wt->cutTotalBytes = 0;
}

static void wt_destroy_portal(WEBTOON_PORTAL* wt)
{
    if (!wt) return;
    wt_free_cuts(wt);
    free(wt);
}

static void wt_add_hit(WEBTOON_PORTAL* wt, int l, int t, int r, int b, int kind, const char* url)
{
    if (!wt || wt->hitCount >= 220) return;
    if (b <= g_rcView.top + 1 || t >= g_rcView.bottom - 1) return;
    if (t < g_rcView.top + 1) t = g_rcView.top + 1;
    if (b > g_rcView.bottom - 1) b = g_rcView.bottom - 1;
    if (r <= l || b <= t) return;
    WT_HIT* h = &wt->hits[wt->hitCount++];
    set_rc(&h->rc, l, t, r, b);
    h->kind = kind;
    if (url && url[0]) s_copy(h->url, url, MAX_URL);
    else h->url[0] = '\0';
}

/* Seamless viewport-clipped image drawer: slices top-down BGRA rows cleanly across viewport top/bottom edges! */
static void wt_draw_clipped_bgra(HDC dc, const BYTE* bgra, int srcW, int srcH, int dx, int dy, int dw, int dh)
{
    if (!bgra || srcW <= 0 || srcH <= 0 || dw <= 0 || dh <= 0) return;
    int vTop = g_rcView.top + 1;
    int vBot = g_rcView.bottom - 1;
    int vLeft = g_rcView.left + 1;
    int vRight = g_rcView.right - 1;
    if (dx >= vRight || dx + dw <= vLeft) return;

    int visY1 = (dy < vTop) ? vTop : dy;
    int visY2 = (dy + dh > vBot) ? vBot : (dy + dh);
    if (visY2 <= visY1) return;

    int srcY1 = ((visY1 - dy) * srcH) / dh;
    int srcY2 = ((visY2 - dy) * srcH + dh - 1) / dh;
    if (srcY1 < 0) srcY1 = 0;
    if (srcY2 > srcH) srcY2 = srcH;
    int sliceH = srcY2 - srcY1;
    if (sliceH <= 0) return;

    int drawX = dx, drawW = dw, srcX1 = 0, sliceW = srcW;
    if (drawX < vLeft)
    {
        srcX1 = ((vLeft - drawX) * srcW) / dw;
        drawW -= (vLeft - drawX);
        drawX = vLeft;
    }
    if (drawX + drawW > vRight)
    {
        drawW = vRight - drawX;
    }
    if (drawW <= 0) return;
    sliceW = (drawW * srcW) / dw;
    if (srcX1 + sliceW > srcW) sliceW = srcW - srcX1;
    if (sliceW <= 0) return;

    const BYTE* ptr = bgra + ((size_t)srcY1 * (size_t)srcW) * 4U;
    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = srcW;
    bmi.bmiHeader.biHeight = -sliceH;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    StretchDIBits(dc, drawX, visY1, drawW, visY2 - visY1, srcX1, 0, sliceW, sliceH, ptr, &bmi, 0, SRCCOPY);
}

static void wt_draw_slot_cover(HDC dc, TAB_STATE* t, int slot, int x, int y, int w, int h)
{
    nv_fill(dc, x, y, x + w, y + h, RGB_W32(242, 244, 247));
    if (slot >= 0 && slot < t->imageCount && t->images[slot].bgra && t->images[slot].w > 0 && t->images[slot].h > 0)
    {
        wt_draw_clipped_bgra(dc, t->images[slot].bgra, t->images[slot].w, t->images[slot].h, x, y, w, h);
    }
    nv_border(dc, x, y, x + w, y + h, RGB_W32(228, 230, 234));
}

static int wt_queue_slot_img(TAB_STATE* t, const char* url, const char* alt)
{
    if (!url || !url[0] || t->imageCount >= MAX_IMAGES) return -1;
    int slot = t->imageCount++;
    DOC_IMAGE* im = &t->images[slot];
    memset(im, 0, sizeof(*im));
    s_copy(im->src, url, MAX_URL);
    if (alt) s_copy(im->alt, alt, sizeof(im->alt));
    im->hasBlendBg = 1;
    im->blendBg = RGB_W32(255, 255, 255);
    im->linkIdx = -1;
    return slot;
}

static int wt_json_bool_after(const char* p, const char* limit, const char* needle)
{
    const char* hit = strstr(p, needle);
    if (!hit || hit >= limit) return 0;
    hit += strlen(needle);
    while (hit < limit && (*hit == ' ' || *hit == '\t')) hit++;
    return (hit + 4 <= limit && memcmp(hit, "true", 4) == 0) ? 1 : 0;
}

static void wt_json_float_after(const char* p, const char* limit, const char* needle, char* out, int cap)
{
    out[0] = '\0';
    const char* hit = strstr(p, needle);
    if (!hit || hit >= limit) return;
    hit += strlen(needle);
    while (hit < limit && (*hit == ' ' || *hit == '\t' || *hit == '"')) hit++;
    int o = 0, dotSeen = 0, decDigits = 0;
    while (hit < limit && ((*hit >= '0' && *hit <= '9') || *hit == '.') && o < cap - 1)
    {
        if (*hit == '.') { if (dotSeen) break; dotSeen = 1; out[o++] = *hit++; continue; }
        if (dotSeen) { if (decDigits >= 2) break; decDigits++; }
        out[o++] = *hit++;
    }
    out[o] = '\0';
}

/* Find matching closing ']' for an array starting at '[' */
static const char* wt_find_array_end(const char* arrOpen, const char* limit)
{
    if (!arrOpen || *arrOpen != '[') return limit;
    int depth = 0, inStr = 0;
    for (const char* p = arrOpen; p < limit; p++)
    {
        char c = *p;
        if (inStr)
        {
            if (c == '\\' && p + 1 < limit) { p++; continue; }
            if (c == '"') inStr = 0;
            continue;
        }
        if (c == '"') inStr = 1;
        else if (c == '[') depth++;
        else if (c == ']') { depth--; if (depth == 0) return p; }
    }
    return limit;
}

static int wt_parse_card_array(const char* start, const char* limit, WT_CARD* outCards, int maxCards)
{
    int cnt = 0;
    const char* p = start;
    while (p < limit && cnt < maxCards)
    {
        const char* hit = strstr(p, "\"titleId\":");
        if (!hit || hit >= limit) break;
        /* Advance to end of this title item (next "titleId":) */
        const char* nextHit = strstr(hit + 10, "\"titleId\":");
        const char* objEnd = (nextHit && nextHit < limit) ? nextHit : limit;

        int tid = wt_parse_int_after(hit, objEnd, "\"titleId\":");
        char tName[80], auth[64], thumb[280];
        tName[0] = auth[0] = thumb[0] = '\0';
        if (tid > 0 && yt_extract_quoted_after(hit, objEnd, "\"titleName\":\"", tName, sizeof(tName)))
        {
            yt_extract_quoted_after(hit, objEnd, "\"author\":\"", auth, sizeof(auth));
            if (!auth[0]) yt_extract_quoted_after(hit, objEnd, "\"name\":\"", auth, sizeof(auth));
            naver_extract_raw_str(hit, objEnd, "\"thumbnailUrl\":\"", thumb, sizeof(thumb));

            WT_CARD* c = &outCards[cnt++];
            memset(c, 0, sizeof(*c));
            c->titleId = tid;
            s_copy(c->title, tName, sizeof(c->title));
            s_copy(c->author, auth, sizeof(c->author));
            s_copy(c->thumbUrl, thumb, sizeof(c->thumbUrl));
            c->up = wt_json_bool_after(hit, objEnd, "\"up\":");
            c->isNew = wt_json_bool_after(hit, objEnd, "\"new\":");
            c->imgSlot = -1;
        }
        p = (nextHit && nextHit < limit) ? nextHit : limit;
    }
    return cnt;
}

static void wt_setup_search_form(TAB_STATE* t, const char* initKw)
{
    t->formCount = 2;
    memset(&t->forms[0], 0, sizeof(DOC_FORM));
    t->forms[0].kind = FC_TEXT; t->forms[0].formGroup = 1;
    s_copy(t->forms[0].action, "https://comic.naver.com/search", MAX_URL);
    s_copy(t->forms[0].name, "keyword", 48);
    if (initKw && initKw[0]) s_copy(t->forms[0].value, initKw, sizeof(t->forms[0].value));
    naver_u8("제목/작가로 검색할 수 있습니다.", t->forms[0].placeholder, sizeof(t->forms[0].placeholder));

    memset(&t->forms[1], 0, sizeof(DOC_FORM));
    t->forms[1].kind = FC_SUBMIT; t->forms[1].formGroup = 1;
    s_copy(t->forms[1].action, "https://comic.naver.com/search", MAX_URL);
    naver_u8("검색", t->forms[1].label, sizeof(t->forms[1].label));
}

static WEBTOON_PORTAL* wt_prepare_tab(TAB_STATE* t, const char* url, const char* titleU8)
{
    t->lineCount = 0; t->linkCount = 0; t->formCount = 0; t->detailsCount = 0;
    tab_free_images(t);
    if (t->video) wv_close(t->video);
    if (t->js) js_reset(t->js);
    t->jsConsoleOpen = 0;
    t->scrollY = 0;
    t->isNaverPortal = 0;
    if (url && url[0]) s_copy(t->url, url, MAX_URL);
    naver_u8(titleU8, t->title, MAX_TITLE);

    if (!t->webtoon)
    {
        t->webtoon = (WEBTOON_PORTAL*)calloc(1, sizeof(WEBTOON_PORTAL));
    }
    else
    {
        wt_free_cuts(t->webtoon);
        memset(t->webtoon, 0, sizeof(WEBTOON_PORTAL));
    }
    if (t->webtoon) t->isWebtoonPortal = 1;
    return t->webtoon;
}

#define WT_PAR_DOC_IMG 10
#define WT_PAR_CUT     11

static void wt_par_on_done(TAB_STATE* t, int kind, int idx, int ok, int w, int h,
                           BYTE* bgra, const char* fmt, const char* tlsInfo, int tlsVer)
{
    if (!t) { if (bgra) free(bgra); return; }
    if (tlsVer && !t->tlsVer) t->tlsVer = tlsVer;
    if (tlsInfo && tlsInfo[0] && !t->tlsInfo[0]) s_copy(t->tlsInfo, tlsInfo, sizeof(t->tlsInfo));

    if (kind == WT_PAR_DOC_IMG)
    {
        if (idx < 0 || idx >= t->imageCount) { if (bgra) free(bgra); return; }
        DOC_IMAGE* im = &t->images[idx];
        im->inFlight = 0;
        if (ok && bgra && w > 0 && h > 0)
        {
            if (im->bgra) free(im->bgra);
            im->w = w; im->h = h; im->bgra = bgra; im->failed = 0;
            s_copy(im->fmt, fmt ? fmt : "IMG", sizeof(im->fmt));
        }
        else
        {
            if (bgra) free(bgra);
            im->failed = 1;
        }
    }
    else if (kind == WT_PAR_CUT)
    {
        if (!t->isWebtoonPortal || !t->webtoon || idx < 0 || idx >= t->webtoon->cutCount)
        {
            if (bgra) free(bgra);
            return;
        }
        WEBTOON_PORTAL* wt = t->webtoon;
        WT_CUT* c = &wt->cuts[idx];
        c->inFlight = 0;
        if (ok && bgra && w > 0 && h > 0)
        {
            if (c->bgra)
            {
                DWORD oldSz = (DWORD)c->w * (DWORD)c->h * 4U;
                if (wt->cutTotalBytes >= oldSz) wt->cutTotalBytes -= oldSz;
                else wt->cutTotalBytes = 0;
                if (wt->cutLoadedCount > 0) wt->cutLoadedCount--;
                free(c->bgra);
            }
            c->w = w; c->h = h; c->bgra = bgra;
            c->loaded = 1; c->failed = 0;
            wt->cutLoadedCount++;
            wt->cutTotalBytes += (DWORD)w * (DWORD)h * 4U;
        }
        else
        {
            if (bgra) free(bgra);
            c->failed = 1;
        }
    }
    else if (bgra)
    {
        free(bgra);
    }
}

static int wt_estimate_first_visible_cut(const TAB_STATE* t, const WEBTOON_PORTAL* wt)
{
    int cy = 64;
    int targetY = (t->scrollY > 120) ? (t->scrollY - 120) : 0;
    for (int i = 0; i < wt->cutCount; i++)
    {
        const WT_CUT* c = &wt->cuts[i];
        int dh = 920;
        if (c->loaded && c->w > 0 && c->h > 0) dh = (c->h * 690) / c->w;
        else if (c->failed) dh = 0;
        if (cy + dh >= targetY) return i;
        cy += dh;
    }
    return 0;
}

static int wt_evict_far_cut(const TAB_STATE* t, WEBTOON_PORTAL* wt, int anchorIdx)
{
    int bestIdx = -1, bestDist = 10;
    for (int i = 0; i < wt->cutCount; i++)
    {
        if (!wt->cuts[i].loaded || !wt->cuts[i].bgra) continue;
        int d = (i > anchorIdx) ? (i - anchorIdx) : (anchorIdx - i);
        if (d > bestDist) { bestDist = d; bestIdx = i; }
    }
    (void)t;
    if (bestIdx < 0) return 0;
    WT_CUT* ev = &wt->cuts[bestIdx];
    DWORD sz = (DWORD)ev->w * (DWORD)ev->h * 4U;
    free(ev->bgra);
    ev->bgra = 0;
    ev->loaded = 0;
    if (wt->cutLoadedCount > 0) wt->cutLoadedCount--;
    if (wt->cutTotalBytes >= sz) wt->cutTotalBytes -= sz;
    else wt->cutTotalBytes = 0;
    return 1;
}

static void wt_fill_parallel_slots(TAB_STATE* t)
{
    if (!t) return;
    if (t->isWebtoonPortal && t->webtoon && t->webtoon->viewMode == WT_VIEW_DETAIL)
    {
        WEBTOON_PORTAL* wt = t->webtoon;
        int anchor = wt_estimate_first_visible_cut(t, wt);
        while (wt->cutTotalBytes >= WT_CUT_MEM_LIMIT)
        {
            if (!wt_evict_far_cut(t, wt, anchor)) break;
        }
        if (wt->cutTotalBytes >= WT_CUT_MEM_LIMIT) return;

        while (par_free_slot_idx() >= 0)
        {
            int pick = -1;
            /* Prioritize visible cuts and ahead up to +16 cuts, then fill remaining */
            for (int i = anchor; i < wt->cutCount; i++)
            {
                if (!wt->cuts[i].loaded && !wt->cuts[i].failed && !wt->cuts[i].inFlight) { pick = i; break; }
            }
            if (pick < 0)
            {
                for (int i = anchor - 1; i >= 0; i--)
                {
                    if (!wt->cuts[i].loaded && !wt->cuts[i].failed && !wt->cuts[i].inFlight) { pick = i; break; }
                }
            }
            if (pick < 0) break;

            WT_CUT* c = &wt->cuts[pick];
            c->inFlight = 1;
            int st = par_submit(t, WT_PAR_CUT, pick, c->url,
                                "Referer: https://m.comic.naver.com/\r\n",
                                2048, RGB_W32(255, 255, 255), 9000U, wt_par_on_done);
            if (st < 0) { c->inFlight = 0; break; }
        }
        return;
    }

    while (par_free_slot_idx() >= 0)
    {
        int pick = -1;
        for (int i = 0; i < t->imageCount; i++)
        {
            DOC_IMAGE* im = &t->images[i];
            if (!im->bgra && !im->failed && !im->inFlight && im->src[0]) { pick = i; break; }
        }
        if (pick < 0) break;

        DOC_IMAGE* im = &t->images[pick];
        im->inFlight = 1;
        DWORD bg = im->hasBlendBg ? im->blendBg : RGB_W32(255, 255, 255);
        int isComic = (s_istrstr(im->src, "image-comic.pstatic.net") || s_istrstr(im->src, "comic.naver.net"));
        const char* ref = isComic ? "Referer: https://m.comic.naver.com/\r\n" : "Referer: https://comic.naver.com/index\r\n";
        int st = par_submit(t, WT_PAR_DOC_IMG, pick, im->src, ref,
                            1024, bg, 8000U, wt_par_on_done);
        if (st < 0) { im->inFlight = 0; break; }
    }
}

static void wt_update_progress_status(TAB_STATE* t, const char* label)
{
    if (!t) return;
    if (t->isWebtoonPortal && t->webtoon && t->webtoon->viewMode == WT_VIEW_DETAIL)
    {
        WEBTOON_PORTAL* wt = t->webtoon;
        if (wt->cutLoadedCount < wt->cutCount)
            snprintf(t->status, sizeof(t->status), "%s | %s (%d/%d cuts streaming 6x Keep-Alive...)",
                     t->tlsInfo[0] ? t->tlsInfo : "TLS 1.3", t->title, wt->cutLoadedCount, wt->cutCount);
        else
            snprintf(t->status, sizeof(t->status), "%s | %s (All %d cuts loaded!)",
                     t->tlsInfo[0] ? t->tlsInfo : "TLS 1.3", t->title, wt->cutCount);
        return;
    }
    int done = 0;
    for (int i = 0; i < t->imageCount; i++) if (t->images[i].bgra) done++;
    if (done < t->imageCount && par_has_active(t, WT_PAR_DOC_IMG))
        snprintf(t->status, sizeof(t->status), "%s | %s: %d/%d covers (6x Keep-Alive)...",
                 t->tlsInfo[0] ? t->tlsInfo : "TLS 1.3", label, done, t->imageCount);
    else
        snprintf(t->status, sizeof(t->status), "%s | %s (%d/%d covers)",
                 t->tlsInfo[0] ? t->tlsInfo : "TLS 1.3", label, done, t->imageCount);
}

static void wt_load_queued_images(TAB_STATE* t, const char* label)
{
    if (!t || t->imageCount <= 0) return;

    /* Drain instant LRU cache hits first without even touching the network */
    for (int i = 0; i < t->imageCount; i++)
    {
        DOC_IMAGE* im = &t->images[i];
        if (!im->bgra && im->src[0])
            img_cache_lookup(im->src, &im->w, &im->h, &im->bgra, im->fmt, sizeof(im->fmt));
    }
    if (t == g_tabs[g_activeTab]) paint_all();

    /* Fast parallel burst (up to ~1800ms across 6 Keep-Alive sockets) painting progressively;
     * any remaining offscreen covers finish in WM_TIMER without blocking user input! */
    DWORD start = GetTickCount(), lastPaint = start;
    while (GetTickCount() - start < 1800U)
    {
        wt_fill_parallel_slots(t);
        if (!par_has_active(t, WT_PAR_DOC_IMG)) break;
        int rx = 0;
        int fin = par_step_all(&rx);
        DWORD now = GetTickCount();
        if (fin > 0 && ((now - lastPaint) >= 350U || !par_has_active(t, WT_PAR_DOC_IMG)))
        {
            wt_fill_parallel_slots(t);
            wt_update_progress_status(t, label);
            if (t == g_tabs[g_activeTab]) paint_all();
            lastPaint = now;
        }
        else if (!rx && fin == 0)
        {
            Sleep(1);
        }
    }
    wt_update_progress_status(t, label);
    if (t == g_tabs[g_activeTab]) paint_all();
}

/* ============================================================================
 * Loaders for /index, /webtoon (7-day & single day & search), /list, /detail
 * ============================================================================ */
/* Short 60s cache for titlelist/weekday & titlelist/new JSON so /index <-> /webtoon switches are instant */
static char* g_wtNewJsonCache = 0;
static DWORD g_wtNewJsonLen = 0;
static DWORD g_wtNewJsonTick = 0;
static char* g_wtWeekJsonCache = 0;
static DWORD g_wtWeekJsonLen = 0;
static DWORD g_wtWeekJsonTick = 0;
static char  g_wtWeekTlsInfo[48] = {0};
static int   g_wtWeekTlsVer = 0;

static void wt_fetch_new_releases(WEBTOON_PORTAL* wt)
{
    DWORD now = GetTickCount();
    if (g_wtNewJsonCache && g_wtNewJsonLen > 64 && (now - g_wtNewJsonTick) < 60000U)
    {
        const char* arr = strstr(g_wtNewJsonCache, "\"titleList\":[");
        if (arr) wt->newCount = wt_parse_card_array(arr + 12, g_wtNewJsonCache + g_wtNewJsonLen, wt->newCards, 6);
        return;
    }
    HTTP_RESP* nr = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!nr) return;
    if (http_fetch_ex("https://comic.naver.com/api/webtoon/titlelist/new?order=user",
                      0, 0, 0, "Referer: https://comic.naver.com/index\r\n", nr, 9000)
        && nr->body && nr->bodyLen > 64)
    {
        const char* js = (const char*)nr->body;
        const char* arr = strstr(js, "\"titleList\":[");
        if (arr)
            wt->newCount = wt_parse_card_array(arr + 12, js + nr->bodyLen, wt->newCards, 6);
        char* copy = (char*)malloc(nr->bodyLen + 1);
        if (copy)
        {
            memcpy(copy, nr->body, nr->bodyLen); copy[nr->bodyLen] = '\0';
            if (g_wtNewJsonCache) free(g_wtNewJsonCache);
            g_wtNewJsonCache = copy; g_wtNewJsonLen = nr->bodyLen; g_wtNewJsonTick = GetTickCount();
        }
    }
    if (nr->body) free(nr->body);
    free(nr);
}

static void wt_load_index_or_all_weekdays(TAB_STATE* t, const char* fullUrl, int isIndexView)
{
    WEBTOON_PORTAL* wt = wt_prepare_tab(t, fullUrl, isIndexView ? "네이버 웹툰 홈" : "요일별 전체 웹툰");
    if (!wt) return;
    wt->viewMode = isIndexView ? WT_VIEW_INDEX : WT_VIEW_WEEKDAY;
    s_copy(wt->activeWeek, isIndexView ? "index" : "all", sizeof(wt->activeWeek));
    wt_setup_search_form(t, "");
    t->docHeight = 1480;

    DWORD now = GetTickCount();
    const char* js = 0;
    DWORD jsLen = 0;
    HTTP_RESP* resp = 0;
    if (g_wtWeekJsonCache && g_wtWeekJsonLen > 128 && (now - g_wtWeekJsonTick) < 60000U)
    {
        js = g_wtWeekJsonCache;
        jsLen = g_wtWeekJsonLen;
        t->httpStatus = 200;
        t->tlsVer = g_wtWeekTlsVer;
        s_copy(t->tlsInfo, g_wtWeekTlsInfo[0] ? g_wtWeekTlsInfo : "TLS 1.3", sizeof(t->tlsInfo));
        if (t == g_tabs[g_activeTab]) sync_url_bar_from_active();
    }
    else
    {
        snprintf(t->status, sizeof(t->status), "Connecting to comic.naver.com (TLS 1.3)...");
        if (t == g_tabs[g_activeTab]) { sync_url_bar_from_active(); paint_all(); }

        resp = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
        if (!resp) return;
        if (!http_fetch_ex("https://comic.naver.com/api/webtoon/titlelist/weekday?order=user",
                           0, 0, 0, "Referer: https://comic.naver.com/index\r\n", resp, 12000)
            || !resp->body || resp->bodyLen < 128)
        {
            char err[512];
            snprintf(err, sizeof(err), "<html><body><h1>Unable to load NAVER Webtoon</h1><p>%s</p></body></html>", resp->errorMsg);
            t->isWebtoonPortal = 0;
            load_virtual_html(t, fullUrl, err, resp->errorMsg);
            if (resp->body) free(resp->body);
            free(resp);
            return;
        }

        t->httpStatus = resp->statusCode;
        t->tlsVer = resp->tlsVer;
        s_copy(t->tlsInfo, resp->tlsInfo, sizeof(t->tlsInfo));
        js = (const char*)resp->body;
        jsLen = resp->bodyLen;

        char* copy = (char*)malloc(jsLen + 1);
        if (copy)
        {
            memcpy(copy, js, jsLen); copy[jsLen] = '\0';
            if (g_wtWeekJsonCache) free(g_wtWeekJsonCache);
            g_wtWeekJsonCache = copy; g_wtWeekJsonLen = jsLen; g_wtWeekJsonTick = GetTickCount();
            s_copy(g_wtWeekTlsInfo, resp->tlsInfo, sizeof(g_wtWeekTlsInfo));
            g_wtWeekTlsVer = resp->tlsVer;
        }
    }

    const char* end = js + jsLen;
    static const char* kDayKeys[7] = {
        "\"MONDAY\":[", "\"TUESDAY\":[", "\"WEDNESDAY\":[", "\"THURSDAY\":[",
        "\"FRIDAY\":[", "\"SATURDAY\":[", "\"SUNDAY\":["
    };
    for (int d = 0; d < 7; d++)
    {
        const char* dp = strstr(js, kDayKeys[d]);
        if (dp)
        {
            const char* arrOpen = strchr(dp, '[');
            const char* arrEnd = wt_find_array_end(arrOpen, end);
            wt->dayCounts[d] = wt_parse_card_array(arrOpen, arrEnd, wt->dayCards[d], 7);
        }
    }
    if (resp)
    {
        free(resp->body);
        free(resp);
    }

    wt_fetch_new_releases(wt);
    if (t == g_tabs[g_activeTab]) paint_all();

    /* Queue cover thumbnails according to view */
    if (isIndexView)
    {
        /* Top 5 Monday featured + Top 5 Genre/Wed picks + 3 New releases + Top 5 Realtime sidebar */
        for (int i = 0; i < 5 && i < wt->dayCounts[0]; i++)
            wt->dayCards[0][i].imgSlot = wt_queue_slot_img(t, wt->dayCards[0][i].thumbUrl, wt->dayCards[0][i].title);
        for (int i = 0; i < 5 && i < wt->dayCounts[2]; i++)
            wt->dayCards[2][i].imgSlot = wt_queue_slot_img(t, wt->dayCards[2][i].thumbUrl, wt->dayCards[2][i].title);
        for (int i = 0; i < 5 && i < wt->newCount; i++)
            wt->newCards[i].imgSlot = wt_queue_slot_img(t, wt->newCards[i].thumbUrl, wt->newCards[i].title);
        for (int i = 0; i < 5 && i < wt->dayCounts[4]; i++)
            wt->dayCards[4][i].imgSlot = wt_queue_slot_img(t, wt->dayCards[4][i].thumbUrl, wt->dayCards[4][i].title);
    }
    else
    {
        /* 3 New releases at top + 7 days x 6 rows = 42 real covers! */
        for (int i = 0; i < 3 && i < wt->newCount; i++)
            wt->newCards[i].imgSlot = wt_queue_slot_img(t, wt->newCards[i].thumbUrl, wt->newCards[i].title);
        for (int r = 0; r < 6; r++)
        {
            for (int d = 0; d < 7; d++)
            {
                if (r < wt->dayCounts[d])
                    wt->dayCards[d][r].imgSlot = wt_queue_slot_img(t, wt->dayCards[d][r].thumbUrl, wt->dayCards[d][r].title);
            }
        }
    }

    wt_load_queued_images(t, isIndexView ? "Home /index" : "All 7 Weekdays");
    if (!par_has_active(t, WT_PAR_DOC_IMG))
        snprintf(t->status, sizeof(t->status), "%s | NAVER Webtoon (%s)",
                 t->tlsInfo[0] ? t->tlsInfo : "TLS 1.3", isIndexView ? "Home /index" : "All 7 Weekdays");
    if (t == g_tabs[g_activeTab]) paint_all();
}

static void wt_load_single_weekday_or_search(TAB_STATE* t, const char* fullUrl, const char* weekOrMode, const char* searchKw)
{
    WEBTOON_PORTAL* wt = wt_prepare_tab(t, fullUrl, "네이버 웹툰");
    if (!wt) return;
    wt->viewMode = WT_VIEW_WEEKDAY;
    s_copy(wt->activeWeek, weekOrMode, sizeof(wt->activeWeek));

    char dispKw[96]; dispKw[0] = '\0';
    if (searchKw && searchKw[0])
    {
        jg_utf8_to_euckr_copy(searchKw, (unsigned int)strlen(searchKw), dispKw, sizeof(dispKw));
        s_copy(wt->searchKw, dispKw, sizeof(wt->searchKw));
    }
    wt_setup_search_form(t, dispKw);
    t->docHeight = 1320;
    if (t == g_tabs[g_activeTab]) { sync_url_bar_from_active(); paint_all(); }

    char apiUrl[384];
    if (s_ieq(weekOrMode, "search") && searchKw && searchKw[0])
    {
        char enc[256];
        url_encode(searchKw, enc, sizeof(enc));
        snprintf(apiUrl, sizeof(apiUrl), "https://comic.naver.com/api/search/all?keyword=%s", enc);
    }
    else if (s_ieq(weekOrMode, "new"))
    {
        s_copy(apiUrl, "https://comic.naver.com/api/webtoon/titlelist/new?order=user", sizeof(apiUrl));
    }
    else if (s_ieq(weekOrMode, "finish"))
    {
        s_copy(apiUrl, "https://comic.naver.com/api/webtoon/titlelist/finished?order=user", sizeof(apiUrl));
    }
    else
    {
        snprintf(apiUrl, sizeof(apiUrl), "https://comic.naver.com/api/webtoon/titlelist/weekday?week=%s&order=user", weekOrMode);
    }

    HTTP_RESP* resp = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!resp) return;
    if (http_fetch_ex(apiUrl, 0, 0, 0, "Referer: https://comic.naver.com/webtoon\r\n", resp, 12000)
        && resp->body && resp->bodyLen > 32)
    {
        t->httpStatus = resp->statusCode;
        t->tlsVer = resp->tlsVer;
        s_copy(t->tlsInfo, resp->tlsInfo, sizeof(t->tlsInfo));
        const char* js = (const char*)resp->body;
        const char* end = js + resp->bodyLen;
        const char* start = strstr(js, "\"searchWebtoonResult\":");
        if (!start) start = strstr(js, "\"titleList\":[");
        if (!start) start = js;
        wt->gridCount = wt_parse_card_array(start, end, wt->gridCards, 25);
    }
    if (resp->body) free(resp->body);
    free(resp);

    for (int i = 0; i < wt->gridCount && i < 25; i++)
        wt->gridCards[i].imgSlot = wt_queue_slot_img(t, wt->gridCards[i].thumbUrl, wt->gridCards[i].title);

    wt_load_queued_images(t, weekOrMode);
    if (!par_has_active(t, WT_PAR_DOC_IMG))
        snprintf(t->status, sizeof(t->status), "%s | NAVER Webtoon [%s] (%d titles)",
                 t->tlsInfo[0] ? t->tlsInfo : "TLS 1.3", weekOrMode, wt->gridCount);
    if (t == g_tabs[g_activeTab]) paint_all();
}

static void wt_load_episode_list_modern(TAB_STATE* t, const char* fullUrl, const char* titleId, int page, int sortAsc)
{
    if (page < 1) page = 1;
    WEBTOON_PORTAL* wt = wt_prepare_tab(t, fullUrl, "네이버 웹툰 회차목록");
    if (!wt) return;
    wt->viewMode = WT_VIEW_LIST;
    s_copy(wt->listTitleId, titleId, sizeof(wt->listTitleId));
    wt->epPage = page;
    wt->epSortAsc = sortAsc ? 1 : 0;
    wt->heroCoverSlot = -1;
    wt->heroFirstNo = 1;
    wt_setup_search_form(t, "");
    t->docHeight = 1760;
    snprintf(t->status, sizeof(t->status), "Loading Webtoon info & episodes (titleId=%s)...", titleId);
    if (t == g_tabs[g_activeTab]) { sync_url_bar_from_active(); paint_all(); }

    /* 1. Title Hero Info JSON (/api/article/list/info?titleId=...) */
    {
        char infoUrl[256];
        snprintf(infoUrl, sizeof(infoUrl), "https://comic.naver.com/api/article/list/info?titleId=%s", titleId);
        HTTP_RESP* ir = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
        if (ir)
        {
            if (http_fetch_ex(infoUrl, 0, 0, 0, "Referer: https://comic.naver.com/index\r\n", ir, 9000)
                && ir->body && ir->bodyLen > 64)
            {
                t->httpStatus = ir->statusCode;
                t->tlsVer = ir->tlsVer;
                s_copy(t->tlsInfo, ir->tlsInfo, sizeof(t->tlsInfo));
                const char* js = (const char*)ir->body;
                const char* end = js + ir->bodyLen;

                yt_extract_quoted_after(js, end, "\"titleName\":\"", wt->heroTitle, sizeof(wt->heroTitle));
                if (wt->heroTitle[0]) s_copy(t->title, wt->heroTitle, MAX_TITLE);
                naver_extract_raw_str(js, end, "\"thumbnailUrl\":\"", wt->heroCoverUrl, sizeof(wt->heroCoverUrl));
                yt_extract_quoted_after(js, end, "\"synopsis\":\"", wt->heroSynopsis, sizeof(wt->heroSynopsis));
                /* Replace \n / \r inside synopsis with spaces for clean multi-line wrap */
                for (int k = 0; wt->heroSynopsis[k]; k++)
                    if (wt->heroSynopsis[k] == '\r' || wt->heroSynopsis[k] == '\n') wt->heroSynopsis[k] = ' ';

                wt->heroFavCount = wt_parse_int_after(js, end, "\"favoriteCount\":");
                const char* fa = strstr(js, "\"firstArticle\":{");
                if (fa)
                {
                    int fn = wt_parse_int_after(fa, end, "\"no\":");
                    if (fn > 0) wt->heroFirstNo = fn;
                }

                /* Join communityArtists[].name with " / " */
                const char* ca = strstr(js, "\"communityArtists\":[");
                if (ca)
                {
                    const char* caEnd = wt_find_array_end(strchr(ca, '['), end);
                    const char* p = ca;
                    int alen = 0;
                    while (p < caEnd)
                    {
                        const char* nm = strstr(p, "\"name\":\"");
                        if (!nm || nm >= caEnd) break;
                        char one[32];
                        if (yt_extract_quoted_after(nm, caEnd, "\"name\":\"", one, sizeof(one)) && one[0])
                        {
                            if (alen > 0 && alen + 4 < (int)sizeof(wt->heroAuthor))
                            {
                                memcpy(wt->heroAuthor + alen, " / ", 3); alen += 3; wt->heroAuthor[alen] = '\0';
                            }
                            int ol = (int)strlen(one);
                            if (alen + ol < (int)sizeof(wt->heroAuthor) - 1)
                            {
                                memcpy(wt->heroAuthor + alen, one, (size_t)ol); alen += ol; wt->heroAuthor[alen] = '\0';
                            }
                        }
                        p = nm + 8;
                    }
                }

                char pub[28], ageD[24];
                pub[0] = ageD[0] = '\0';
                yt_extract_quoted_after(js, end, "\"publishDescription\":\"", pub, sizeof(pub));
                const char* ag = strstr(js, "\"age\":{");
                if (ag) yt_extract_quoted_after(ag, end, "\"description\":\"", ageD, sizeof(ageD));
                snprintf(wt->heroPubAge, sizeof(wt->heroPubAge), "%s%s%s",
                         pub, (pub[0] && ageD[0]) ? " | " : "", ageD);

                /* Extract up to 5 #curationTagList tags */
                const char* tg = strstr(js, "\"curationTagList\":[");
                if (tg)
                {
                    const char* tgEnd = wt_find_array_end(strchr(tg, '['), end);
                    const char* p = tg;
                    while (p < tgEnd && wt->heroTagCount < 5)
                    {
                        const char* th = strstr(p, "\"tagName\":\"");
                        if (!th || th >= tgEnd) break;
                        char tn[24];
                        if (yt_extract_quoted_after(th, tgEnd, "\"tagName\":\"", tn, sizeof(tn)) && tn[0])
                        {
                            snprintf(wt->heroTags[wt->heroTagCount++], sizeof(wt->heroTags[0]), "#%s", tn);
                        }
                        p = th + 11;
                    }
                }
            }
            if (ir->body) free(ir->body);
            free(ir);
        }
    }

    /* 2. Episode List JSON (/api/article/list?titleId=...&page=...&sort=DESC|ASC) */
    {
        char listUrl[280];
        snprintf(listUrl, sizeof(listUrl),
                 "https://comic.naver.com/api/article/list?titleId=%s&page=%d&sort=%s",
                 titleId, page, wt->epSortAsc ? "ASC" : "DESC");
        HTTP_RESP* lr = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
        if (lr)
        {
            if (http_fetch_ex(listUrl, 0, 0, 0, "Referer: https://comic.naver.com/index\r\n", lr, 10000)
                && lr->body && lr->bodyLen > 64)
            {
                const char* js = (const char*)lr->body;
                const char* end = js + lr->bodyLen;
                wt->epTotalCount = wt_parse_int_after(js, end, "\"totalCount\":");

                const char* pi = strstr(js, "\"pageInfo\":{");
                if (pi)
                {
                    wt->epTotalPages = wt_parse_int_after(pi, end, "\"totalPages\":");
                    wt->epFirstPage  = wt_parse_int_after(pi, end, "\"firstPage\":");
                    wt->epLastPage   = wt_parse_int_after(pi, end, "\"lastPage\":");
                }
                if (wt->epTotalPages < 1) wt->epTotalPages = 1;
                if (wt->epFirstPage < 1) wt->epFirstPage = 1;
                if (wt->epLastPage < wt->epFirstPage) wt->epLastPage = wt->epTotalPages;

                const char* al = strstr(js, "\"articleList\":[");
                if (al)
                {
                    const char* alEnd = wt_find_array_end(strchr(al, '['), end);
                    const char* p = al;
                    while (p < alEnd && wt->epCount < 20)
                    {
                        const char* hit = strstr(p, "\"no\":");
                        if (!hit || hit >= alEnd) break;
                        const char* nextHit = strstr(hit + 5, "\"no\":");
                        const char* objEnd = (nextHit && nextHit < alEnd) ? nextHit : alEnd;

                        int epNo = wt_parse_int_after(hit, objEnd, "\"no\":");
                        if (epNo > 0)
                        {
                            WT_EP_ITEM* ep = &wt->eps[wt->epCount++];
                            memset(ep, 0, sizeof(*ep));
                            ep->no = epNo;
                            ep->imgSlot = -1;
                            yt_extract_quoted_after(hit, objEnd, "\"subtitle\":\"", ep->subtitle, sizeof(ep->subtitle));
                            if (!ep->subtitle[0]) snprintf(ep->subtitle, sizeof(ep->subtitle), "%d", epNo);
                            wt_json_float_after(hit, objEnd, "\"starScore\":", ep->starStr, sizeof(ep->starStr));
                            yt_extract_quoted_after(hit, objEnd, "\"serviceDateDescription\":\"", ep->dateStr, sizeof(ep->dateStr));
                            naver_extract_raw_str(hit, objEnd, "\"thumbnailUrl\":\"", ep->thumbUrl, sizeof(ep->thumbUrl));
                            ep->charge = wt_json_bool_after(hit, objEnd, "\"charge\":");
                        }
                        p = (nextHit && nextHit < alEnd) ? nextHit : alEnd;
                    }
                }
            }
            if (lr->body) free(lr->body);
            free(lr);
        }
    }

    /* 3. Fetch Top 5 recommended webtoons for Right Sidebar */
    wt_fetch_new_releases(wt);
    if (t == g_tabs[g_activeTab]) paint_all();

    /* Queue hero cover + 20 episode 202x120 thumbnails + 5 sidebar covers */
    wt->heroCoverSlot = wt_queue_slot_img(t, wt->heroCoverUrl, wt->heroTitle);
    for (int i = 0; i < wt->epCount; i++)
        wt->eps[i].imgSlot = wt_queue_slot_img(t, wt->eps[i].thumbUrl, wt->eps[i].subtitle);
    for (int i = 0; i < 5 && i < wt->newCount; i++)
        wt->newCards[i].imgSlot = wt_queue_slot_img(t, wt->newCards[i].thumbUrl, wt->newCards[i].title);

    wt_load_queued_images(t, wt->heroTitle[0] ? wt->heroTitle : "Episodes");
    if (!par_has_active(t, WT_PAR_DOC_IMG))
        snprintf(t->status, sizeof(t->status), "%s | %s (%d episodes, page %d/%d)",
                 t->tlsInfo[0] ? t->tlsInfo : "TLS 1.3", t->title, wt->epTotalCount, wt->epPage, wt->epTotalPages);
    if (t == g_tabs[g_activeTab]) paint_all();
}

/* Called on WM_TIMER (10ms) to stream covers & comic cuts 6-way in parallel over Keep-Alive! */
static int webtoon_tick_prefetch(TAB_STATE* t)
{
    if (!t || !t->isWebtoonPortal || !t->webtoon) return 0;
    WEBTOON_PORTAL* wt = t->webtoon;
    wt_fill_parallel_slots(t);
    int kind = (wt->viewMode == WT_VIEW_DETAIL) ? WT_PAR_CUT : WT_PAR_DOC_IMG;
    if (!par_has_active(t, kind)) return 0;

    int fin = 0;
    DWORD t0 = GetTickCount();
    for (int pass = 0; pass < 12 && (GetTickCount() - t0) < 70U; pass++)
    {
        int rx = 0;
        int d = par_step_all(&rx);
        fin += d;
        wt_fill_parallel_slots(t);
        if (!par_has_active(t, kind)) break;
        if (!rx && d == 0)
        {
            if (pass >= 2) break;
            Sleep(1);
        }
    }
    static int pendingPaint = 0;
    static DWORD lastPaintTick = 0;
    if (fin > 0)
    {
        pendingPaint += fin;
        DWORD now = GetTickCount();
        if (pendingPaint >= 3 || !par_has_active(t, kind) || (now - lastPaintTick) >= 180U)
        {
            wt_update_progress_status(t, "NAVER Webtoon");
            pendingPaint = 0;
            lastPaintTick = now;
            return 1;
        }
    }
    else if (pendingPaint > 0 && !par_has_active(t, kind))
    {
        wt_update_progress_status(t, "NAVER Webtoon");
        pendingPaint = 0;
        lastPaintTick = GetTickCount();
        return 1;
    }
    return 0;
}

static void wt_load_seamless_viewer(TAB_STATE* t, const char* fullUrl, const char* titleId, int epNo)
{
    if (epNo < 1) epNo = 1;
    WEBTOON_PORTAL* wt = wt_prepare_tab(t, fullUrl, "네이버 웹툰 뷰어");
    if (!wt) return;
    wt->viewMode = WT_VIEW_DETAIL;
    s_copy(wt->detTitleId, titleId, sizeof(wt->detTitleId));
    wt->detEpNo = epNo;

    char mobUrl[256];
    snprintf(mobUrl, sizeof(mobUrl), "https://m.comic.naver.com/webtoon/detail?titleId=%s&no=%d", titleId, epNo);
    snprintf(t->url, MAX_URL, "https://comic.naver.com/webtoon/detail?titleId=%s&no=%d", titleId, epNo);
    snprintf(t->status, sizeof(t->status), "Loading episode %d cuts...", epNo);
    if (t == g_tabs[g_activeTab]) { sync_url_bar_from_active(); paint_all(); }

    HTTP_RESP* resp = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!resp) return;
    if (!http_fetch_ex(mobUrl, 0, 0, WT_MOBILE_UA, "Referer: https://m.comic.naver.com/\r\n", resp, 12000)
        || !resp->body || resp->bodyLen < 256)
    {
        char err[512];
        snprintf(err, sizeof(err), "<html><body><h1>Unable to load episode %d</h1><p>%s</p></body></html>", epNo, resp->errorMsg);
        t->isWebtoonPortal = 0;
        load_virtual_html(t, t->url, err, resp->errorMsg);
        if (resp->body) free(resp->body);
        free(resp);
        return;
    }

    t->httpStatus = resp->statusCode;
    t->tlsVer = resp->tlsVer;
    s_copy(t->tlsInfo, resp->tlsInfo, sizeof(t->tlsInfo));

    const char* html = (const char*)resp->body;
    const char* end = html + resp->bodyLen;

    /* Extract <title> (e.g. "화산귀환 - 187화 : 네이버웹툰") */
    const char* ts = strstr(html, "<title>");
    if (ts)
    {
        ts += 7;
        const char* te = strstr(ts, "</title>");
        if (te && te > ts)
        {
            int tl = (int)(te - ts);
            if (tl > 90) tl = 90;
            char rawT[96];
            memcpy(rawT, ts, (size_t)tl); rawT[tl] = '\0';
            jg_utf8_to_euckr_copy(rawT, (unsigned int)tl, wt->detTitle, sizeof(wt->detTitle));
            if (wt->detTitle[0]) s_copy(t->title, wt->detTitle, MAX_TITLE);
        }
    }
    if (!wt->detTitle[0]) snprintf(wt->detTitle, sizeof(wt->detTitle), "Episode %d", epNo);

    /* Extract ALL comic cut JPEGs in exact order (skip static/agerate icons) */
    const char* p = html;
    while (p < end && wt->cutCount < WT_MAX_CUTS)
    {
        const char* hit = strstr(p, "https://image-comic.pstatic.net/mobilewebimg/");
        if (!hit || hit >= end) break;
        const char* q = hit;
        int len = 0;
        while (q < end && *q != '"' && *q != '\'' && *q != ')' && *q != ' ' && *q != '<' && len < 190)
        {
            q++; len++;
        }
        if (len > 48 && len < 190)
        {
            char cand[192];
            memcpy(cand, hit, (size_t)len); cand[len] = '\0';
            if ((strstr(cand, ".jpg") || strstr(cand, ".png") || strstr(cand, ".jpeg")) &&
                !strstr(cand, "static/agerate"))
            {
                int dup = 0;
                for (int i = 0; i < wt->cutCount; i++)
                    if (strcmp(wt->cuts[i].url, cand) == 0) { dup = 1; break; }
                if (!dup)
                    s_copy(wt->cuts[wt->cutCount++].url, cand, sizeof(wt->cuts[0].url));
            }
        }
        p = (q > hit) ? q : (hit + 16);
    }
    free(resp->body);
    free(resp);

    t->docHeight = 120 + wt->cutCount * 960;
    if (t == g_tabs[g_activeTab]) paint_all();

    /* Immediately burst-load top cuts via 6 parallel Keep-Alive streams (~1400ms budget);
     * all remaining cuts stream non-blocking in WM_TIMER via webtoon_tick_prefetch(t)! */
    DWORD start = GetTickCount(), lastPaint = start;
    while (GetTickCount() - start < 1400U && wt->cutLoadedCount < 8 && wt->cutLoadedCount < wt->cutCount)
    {
        wt_fill_parallel_slots(t);
        if (!par_has_active(t, WT_PAR_CUT)) break;
        int rx = 0;
        int fin = par_step_all(&rx);
        DWORD now = GetTickCount();
        if (fin > 0 && ((now - lastPaint) >= 350U || wt->cutLoadedCount >= 8 || !par_has_active(t, WT_PAR_CUT)))
        {
            wt_fill_parallel_slots(t);
            wt_update_progress_status(t, "NAVER Webtoon");
            if (t == g_tabs[g_activeTab]) paint_all();
            lastPaint = now;
        }
        else if (!rx && fin == 0)
        {
            Sleep(1);
        }
    }
    wt_update_progress_status(t, "NAVER Webtoon");
    if (t == g_tabs[g_activeTab]) paint_all();
}

/* ============================================================================
 * Master Graphical Renderer for all 4 PC Naver Webtoon Views
 * ============================================================================ */
static int wt_draw_top_chrome(HDC dc, TAB_STATE* t, WEBTOON_PORTAL* wt, int pageX, int pageW, int baseY)
{
    DWORD cWhite   = RGB_W32(255, 255, 255);
    DWORD cGreen   = RGB_W32(0, 220, 100);
    DWORD cGreenDk = RGB_W32(0, 178, 80);
    DWORD cInk     = RGB_W32(18, 20, 24);
    DWORD cSub     = RGB_W32(96, 101, 110);
    DWORD cMuted   = RGB_W32(150, 155, 164);
    DWORD cBorder  = RGB_W32(228, 230, 234);

    /* Row 1: NAVER 웹툰 | 웹소설 | 시리즈 ... [Search Box] [로그인] */
    int r1Y = baseY + 14;
    nv_str_ek(dc, pageX, r1Y + 4, "NAVER", 6, cInk, 1);
    wt_add_hit(wt, pageX, r1Y, pageX + 46, r1Y + 24, WTH_URL, "https://www.naver.com/");

    nv_str_u8(dc, pageX + 52, r1Y + 4, "웹툰", 6, cInk, 1);
    wt_add_hit(wt, pageX + 50, r1Y, pageX + 92, r1Y + 24, WTH_URL, "https://comic.naver.com/index");

    nv_vline(dc, pageX + 100, r1Y + 5, r1Y + 20, cBorder);
    nv_str_u8(dc, pageX + 112, r1Y + 4, "웹소설  |  시리즈", 20, cMuted, 0);

    /* Top-Right Search Box (Hangul IME) + Login */
    int loginX = pageX + pageW - 64;
    nv_fill(dc, loginX, r1Y, pageX + pageW, r1Y + 28, cWhite);
    nv_border(dc, loginX, r1Y, pageX + pageW, r1Y + 28, cBorder);
    nv_str_center_u8(dc, loginX, pageX + pageW, r1Y + 6, "로그인", cSub, 0);
    wt_add_hit(wt, loginX, r1Y, pageX + pageW, r1Y + 28, WTH_URL, "https://nid.naver.com/nidlogin.login");

    int sbX2 = loginX - 10;
    int sbX1 = sbX2 - 310;
    if (sbX1 < pageX + 260) sbX1 = pageX + 260;
    nv_fill(dc, sbX1, r1Y - 1, sbX2, r1Y + 29, cWhite);
    nv_border(dc, sbX1, r1Y - 1, sbX2, r1Y + 29,
              (g_focus == FOC_FORM && g_activeFormIdx == 0) ? cGreen : cBorder);

    DOC_FORM* sfm = (t->formCount > 0) ? &t->forms[0] : 0;
    int txtMax = (sbX2 - sbX1 - 84) / CHAR_W;
    if (sfm && sfm->value[0])
        nv_str_ek(dc, sbX1 + 10, r1Y + 6, sfm->value, txtMax, cInk, 0);
    else if (sfm)
        nv_str_ek(dc, sbX1 + 10, r1Y + 6, sfm->placeholder, txtMax, cMuted, 0);
    if (g_focus == FOC_FORM && g_activeFormIdx == 0 && g_caretBlink && sfm)
    {
        int cx = sbX1 + 10 + (int)strlen(sfm->value) * CHAR_W;
        if (cx < sbX2 - 78) nv_fill(dc, cx, r1Y + 5, cx + 2, r1Y + 23, cGreenDk);
    }
    wt_add_hit(wt, sbX1, r1Y - 1, sbX2 - 74, r1Y + 29, WTH_SEARCH_INPUT, 0);

    int kr = JG_ImeIsKorean();
    nv_fill(dc, sbX2 - 72, r1Y + 3, sbX2 - 36, r1Y + 25, kr ? RGB_W32(230, 252, 240) : RGB_W32(245, 247, 249));
    nv_str_center_u8(dc, sbX2 - 72, sbX2 - 36, r1Y + 6, kr ? "한글" : "영문", kr ? cGreenDk : cSub, 1);
    wt_add_hit(wt, sbX2 - 72, r1Y + 3, sbX2 - 36, r1Y + 25, WTH_IME_TOGGLE, 0);

    nv_fill(dc, sbX2 - 34, r1Y + 1, sbX2 - 2, r1Y + 27, cGreen);
    nv_str_center_ek(dc, sbX2 - 34, sbX2 - 2, r1Y + 6, "Q", cWhite, 1);
    wt_add_hit(wt, sbX2 - 34, r1Y + 1, sbX2 - 2, r1Y + 27, WTH_SEARCH_SUBMIT, 0);

    nv_hline(dc, g_rcView.left + 1, g_rcView.right - 1, baseY + 50, cBorder);

    /* Row 2: Main Green Tab Bar ([홈] [웹툰] [신작] [완결] ... [CREATOR'S]) */
    int r2Y = baseY + 51;
    int isHomeAct = (wt->viewMode == WT_VIEW_INDEX);
    int isWtAct   = (wt->viewMode != WT_VIEW_INDEX);

    struct { const char* lbl; int w; int act; const char* url; } mainTabs[5] = {
        { "홈",         48, isHomeAct, "https://comic.naver.com/index" },
        { "웹툰",       62, isWtAct,   "https://comic.naver.com/webtoon" },
        { "이달의신작", 96, 0,         "https://comic.naver.com/webtoon?tab=new" },
        { "완결웹툰",   82, 0,         "https://comic.naver.com/webtoon?tab=finish" },
        { "네이버포털", 96, 0,         "https://www.naver.com/" }
    };
    int tx = pageX;
    for (int i = 0; i < 5; i++)
    {
        if (mainTabs[i].act)
            nv_fill(dc, tx, r2Y, tx + mainTabs[i].w, r2Y + 42, cGreen);
        nv_str_center_u8(dc, tx, tx + mainTabs[i].w, r2Y + 13, mainTabs[i].lbl,
                         mainTabs[i].act ? cWhite : cInk, 1);
        wt_add_hit(wt, tx, r2Y, tx + mainTabs[i].w, r2Y + 42, WTH_URL, mainTabs[i].url);
        tx += mainTabs[i].w + 6;
    }

    int crX = pageX + pageW - 108;
    nv_fill(dc, crX, r2Y + 6, pageX + pageW, r2Y + 36, cGreen);
    nv_str_center_ek(dc, crX, pageX + pageW, r2Y + 13, "CREATOR'S", cWhite, 1);
    wt_add_hit(wt, crX, r2Y + 6, pageX + pageW, r2Y + 36, WTH_URL, "https://comic.naver.com/index");

    nv_hline(dc, g_rcView.left + 1, g_rcView.right - 1, r2Y + 42, cBorder);

    /* Row 3: Weekday Sub-Bar (요일전체 | 월 | 화 | 수 | 목 | 금 | 토 | 일 | 신작 | 완결) */
    int r3Y = r2Y + 43;
    struct { const char* lbl; const char* key; const char* url; } subDays[10] = {
        { "요일전체", "all",    "https://comic.naver.com/webtoon" },
        { "월",       "mon",    "https://comic.naver.com/webtoon?week=mon" },
        { "화",       "tue",    "https://comic.naver.com/webtoon?week=tue" },
        { "수",       "wed",    "https://comic.naver.com/webtoon?week=wed" },
        { "목",       "thu",    "https://comic.naver.com/webtoon?week=thu" },
        { "금",       "fri",    "https://comic.naver.com/webtoon?week=fri" },
        { "토",       "sat",    "https://comic.naver.com/webtoon?week=sat" },
        { "일",       "sun",    "https://comic.naver.com/webtoon?week=sun" },
        { "신작",     "new",    "https://comic.naver.com/webtoon?tab=new" },
        { "완결",     "finish", "https://comic.naver.com/webtoon?tab=finish" }
    };
    int dx = pageX;
    for (int i = 0; i < 10; i++)
    {
        int w = (i == 0) ? 74 : ((i >= 8) ? 46 : 34);
        int act = (wt->viewMode == WT_VIEW_WEEKDAY && s_ieq(wt->activeWeek, subDays[i].key));
        nv_str_center_u8(dc, dx, dx + w, r3Y + 11, subDays[i].lbl, act ? cGreenDk : cInk, act);
        if (act) nv_fill(dc, dx + 4, r3Y + 35, dx + w - 4, r3Y + 38, cGreen);
        wt_add_hit(wt, dx, r3Y, dx + w, r3Y + 38, WTH_URL, subDays[i].url);
        dx += w + 6;
    }
    nv_hline(dc, g_rcView.left + 1, g_rcView.right - 1, r3Y + 38, cBorder);
    return r3Y + 54;
}

static void wt_draw_portrait_card(HDC dc, TAB_STATE* t, WEBTOON_PORTAL* wt,
                                  const WT_CARD* c, int x, int y, int w, int imgH, int rankNum)
{
    DWORD cInk   = RGB_W32(18, 20, 24);
    DWORD cSub   = RGB_W32(115, 120, 130);
    DWORD cUpRed = RGB_W32(240, 56, 56);
    DWORD cGreen = RGB_W32(0, 210, 95);

    wt_draw_slot_cover(dc, t, c->imgSlot, x, y, w, imgH);
    if (c->isNew)
    {
        nv_fill(dc, x + 6, y + 6, x + 42, y + 24, cGreen);
        nv_str_center_u8(dc, x + 6, x + 42, y + 7, "신작", RGB_W32(10, 20, 14), 1);
    }
    if (rankNum > 0)
    {
        char rk[8]; snprintf(rk, sizeof(rk), "%d", rankNum);
        nv_fill(dc, x, y + imgH - 26, x + 26, y + imgH, RGB_W32(18, 20, 24));
        nv_str_center_ek(dc, x, x + 26, y + imgH - 21, rk, RGB_W32(255, 255, 255), 1);
    }

    int tx = x;
    int ty = y + imgH + 7;
    if (c->up)
    {
        nv_border(dc, tx, ty + 1, tx + 22, ty + 16, cUpRed);
        nv_str_center_ek(dc, tx, tx + 22, ty + 1, "UP", cUpRed, 1);
        tx += 26;
    }
    int maxTitleC = (x + w - tx) / CHAR_W;
    if (maxTitleC > 0) nv_str_ek(dc, tx, ty, c->title, maxTitleC, cInk, 1);
    if (c->author[0])
        nv_str_ek(dc, x, ty + 20, c->author, w / CHAR_W, cSub, 0);

    char url[160];
    snprintf(url, sizeof(url), "https://comic.naver.com/webtoon/list?titleId=%d", c->titleId);
    wt_add_hit(wt, x, y, x + w, ty + 38, WTH_URL, url);
}

static void paint_webtoon_portal(HDC dc, TAB_STATE* t)
{
    WEBTOON_PORTAL* wt = t ? t->webtoon : 0;
    if (!wt) return;
    wt->hitCount = 0;

    DWORD cWhite   = RGB_W32(255, 255, 255);
    DWORD cGreen   = RGB_W32(0, 220, 100);
    DWORD cGreenDk = RGB_W32(0, 172, 78);
    DWORD cInk     = RGB_W32(18, 20, 24);
    DWORD cSub     = RGB_W32(98, 104, 114);
    DWORD cMuted   = RGB_W32(146, 151, 160);
    DWORD cBorder  = RGB_W32(230, 232, 236);
    DWORD cSoftBg  = RGB_W32(246, 248, 250);
    DWORD cUpRed   = RGB_W32(238, 54, 54);

    /* Pure white background across entire viewport (matches real PC comic.naver.com) */
    nv_fill(dc, g_rcView.left + 1, g_rcView.top + 1, g_rcView.right - 1, g_rcView.bottom - 1, cWhite);

    int viewW = g_rcView.right - g_rcView.left;
    int viewH = g_rcView.bottom - g_rcView.top;
    int pageW = viewW - 36;
    if (pageW > 1200) pageW = 1200;
    if (pageW < 780) pageW = viewW - 16;
    int pageX = g_rcView.left + (viewW - pageW) / 2;
    int baseY = g_rcView.top - t->scrollY;

    /* ========================================================================
     * VIEW 4: SEAMLESS CONTINUOUS VERTICAL STRIP VIEWER (/webtoon/detail)
     * 0px gap, 0px border, pure #FFFFFF canvas, flush pixel-to-pixel cuts!
     * ======================================================================== */
    if (wt->viewMode == WT_VIEW_DETAIL)
    {
        /* Clean Top Reader Bar (scrolls cleanly or stays crisp at top of document) */
        int topH = 48;
        nv_fill(dc, g_rcView.left + 1, baseY, g_rcView.right - 1, baseY + topH, RGB_W32(24, 26, 30));
        char listUrl[160], prevUrl[160], nextUrl[160];
        snprintf(listUrl, sizeof(listUrl), "https://comic.naver.com/webtoon/list?titleId=%s", wt->detTitleId);
        snprintf(prevUrl, sizeof(prevUrl), "https://comic.naver.com/webtoon/detail?titleId=%s&no=%d",
                 wt->detTitleId, (wt->detEpNo > 1) ? (wt->detEpNo - 1) : 1);
        snprintf(nextUrl, sizeof(nextUrl), "https://comic.naver.com/webtoon/detail?titleId=%s&no=%d",
                 wt->detTitleId, wt->detEpNo + 1);

        nv_fill(dc, pageX, baseY + 10, pageX + 94, baseY + 38, RGB_W32(44, 48, 56));
        nv_str_center_u8(dc, pageX, pageX + 94, baseY + 16, "< 회차목록", cWhite, 1);
        wt_add_hit(wt, pageX, baseY + 10, pageX + 94, baseY + 38, WTH_URL, listUrl);

        nv_str_ek(dc, pageX + 110, baseY + 16, wt->detTitle, (pageW - 340) / CHAR_W, cWhite, 1);

        int navR = pageX + pageW;
        if (wt->detEpNo > 1)
        {
            nv_fill(dc, navR - 178, baseY + 10, navR - 94, baseY + 38, RGB_W32(44, 48, 56));
            nv_str_center_u8(dc, navR - 178, navR - 94, baseY + 16, "< 이전화", cWhite, 1);
            wt_add_hit(wt, navR - 178, baseY + 10, navR - 94, baseY + 38, WTH_URL, prevUrl);
        }
        nv_fill(dc, navR - 86, baseY + 10, navR, baseY + 38, cGreenDk);
        nv_str_center_u8(dc, navR - 86, navR, baseY + 16, "다음화 >", cWhite, 1);
        wt_add_hit(wt, navR - 86, baseY + 10, navR, baseY + 38, WTH_URL, nextUrl);

        /* Seamless Centered 690px Comic Strip: every cut abuts exact pixel cy += drawH! */
        int stripW = 690;
        if (stripW > viewW - 32) stripW = viewW - 32;
        int stripX = g_rcView.left + (viewW - stripW) / 2;
        int cy = baseY + topH + 16;

        if (wt->cutCount == 0)
        {
            nv_str_center_u8(dc, stripX, stripX + stripW, cy + 60,
                             "이 회차는 유료 미리보기이거나 이미지를 불러올 수 없습니다.", cSub, 1);
            cy += 180;
        }
        else
        {
            for (int i = 0; i < wt->cutCount; i++)
            {
                WT_CUT* c = &wt->cuts[i];
                int drawH = 920;
                if (c->loaded && c->bgra && c->w > 0 && c->h > 0)
                {
                    drawH = (c->h * stripW) / c->w;
                    if (drawH < 1) drawH = 1;
                    if (cy + drawH > g_rcView.top + 1 && cy < g_rcView.bottom - 1)
                        wt_draw_clipped_bgra(dc, c->bgra, c->w, c->h, stripX, cy, stripW, drawH);
                }
                else if (c->failed)
                {
                    drawH = 0;
                }
                cy += drawH; /* Exact 0-pixel seam! */
            }
        }

        /* Bottom Episode Footer Navigation */
        cy += 24;
        nv_hline(dc, stripX, stripX + stripW, cy, cBorder);
        cy += 18;
        int bMid = stripX + stripW / 2;
        if (wt->detEpNo > 1)
        {
            nv_fill(dc, bMid - 196, cy, bMid - 72, cy + 40, cSoftBg);
            nv_border(dc, bMid - 196, cy, bMid - 72, cy + 40, cBorder);
            nv_str_center_u8(dc, bMid - 196, bMid - 72, cy + 12, "< 이전화 보기", cInk, 1);
            wt_add_hit(wt, bMid - 196, cy, bMid - 72, cy + 40, WTH_URL, prevUrl);
        }
        nv_fill(dc, bMid - 60, cy, bMid + 60, cy + 40, cSoftBg);
        nv_border(dc, bMid - 60, cy, bMid + 60, cy + 40, cBorder);
        nv_str_center_u8(dc, bMid - 60, bMid + 60, cy + 12, "회차 목록", cInk, 1);
        wt_add_hit(wt, bMid - 60, cy, bMid + 60, cy + 40, WTH_URL, listUrl);

        nv_fill(dc, bMid + 72, cy, bMid + 196, cy + 40, cGreen);
        nv_str_center_u8(dc, bMid + 72, bMid + 196, cy + 12, "다음화 보기 >", cWhite, 1);
        wt_add_hit(wt, bMid + 72, cy, bMid + 196, cy + 40, WTH_URL, nextUrl);
        cy += 68;

        int totalH = cy - baseY;
        if (totalH < viewH + 40) totalH = viewH + 40;
        t->docHeight = totalH;

        /* Floating Bottom-Right [^] and [v] Quick Scroll Buttons (Screenshot 4) */
        int fx = g_rcView.right - 52;
        int fyUp = g_rcView.bottom - 92;
        int fyDn = g_rcView.bottom - 48;
        nv_fill(dc, fx, fyUp, fx + 38, fyUp + 38, cWhite);
        nv_border(dc, fx, fyUp, fx + 38, fyUp + 38, cBorder);
        nv_str_center_ek(dc, fx, fx + 38, fyUp + 11, "^", cSub, 1);
        wt_add_hit(wt, fx, fyUp, fx + 38, fyUp + 38, WTH_SCROLL_TOP, 0);

        nv_fill(dc, fx, fyDn, fx + 38, fyDn + 38, cWhite);
        nv_border(dc, fx, fyDn, fx + 38, fyDn + 38, cBorder);
        nv_str_center_ek(dc, fx, fx + 38, fyDn + 11, "v", cSub, 1);
        wt_add_hit(wt, fx, fyDn, fx + 38, fyDn + 38, WTH_SCROLL_DOWN, 0);
        return;
    }

    int curY = wt_draw_top_chrome(dc, t, wt, pageX, pageW, baseY);

    /* ========================================================================
     * VIEW 1: /index (Screenshot 1 - Featured Row, Genre Top 5, New, Rankings)
     * ======================================================================== */
    if (wt->viewMode == WT_VIEW_INDEX)
    {
        /* Section 1: 월요웹툰 인기순 · 업데이트순 · 조회순 · 별점순 (5 Large Portrait Covers) */
        nv_str_u8(dc, pageX, curY, "오늘의 추천 웹툰", 18, cInk, 1);
        nv_str_u8(dc, pageX + 148, curY + 1, "인기순  ·  업데이트순  ·  조회순  ·  별점순", 44, cGreenDk, 0);
        nv_str_u8(dc, pageX + pageW - 140, curY + 1, "요일웹툰 전체보기 >", 20, cSub, 0);
        wt_add_hit(wt, pageX + pageW - 146, curY - 2, pageX + pageW, curY + 20, WTH_URL, "https://comic.naver.com/webtoon");
        curY += 28;

        int gap5 = 14;
        int cw5 = (pageW - gap5 * 4) / 5;
        int ch5 = (cw5 * 13) / 10;
        if (ch5 > 270) ch5 = 270;
        for (int i = 0; i < 5 && i < wt->dayCounts[0]; i++)
        {
            wt_draw_portrait_card(dc, t, wt, &wt->dayCards[0][i],
                                  pageX + i * (cw5 + gap5), curY, cw5, ch5, 0);
        }
        curY += ch5 + 56;

        /* Promo Banner Strip */
        nv_fill(dc, pageX, curY, pageX + pageW, curY + 62, RGB_W32(236, 248, 252));
        nv_border(dc, pageX, curY, pageX + pageW, curY + 62, RGB_W32(206, 234, 244));
        nv_str_center_u8(dc, pageX, pageX + pageW, curY + 23,
                         "내 일상에 날개를 달아주는 NAVER 웹툰  ·  요일별 전체 인기 웹툰 한눈에 보기 >", cInk, 1);
        wt_add_hit(wt, pageX, curY, pageX + pageW, curY + 62, WTH_URL, "https://comic.naver.com/webtoon");
        curY += 84;

        /* 2-Column Body: Left (70%) + Right Realtime Rankings (28%) */
        int sideW = 300;
        int leftW = pageW - sideW - 28;
        int rightX = pageX + leftW + 28;
        int ly = curY, ry = curY;

        /* Left Block A: 가장 핫한 인기 웹툰만 모아봤어요! (Ranked 1..5) */
        nv_str_u8(dc, pageX, ly, "가장 핫한 화제작 웹툰만 모아봤어요!", 36, cInk, 1);
        nv_str_u8(dc, pageX + leftW - 110, ly + 1, "전체웹툰 더보기 >", 18, cSub, 0);
        wt_add_hit(wt, pageX + leftW - 114, ly - 2, pageX + leftW, ly + 20, WTH_URL, "https://comic.naver.com/webtoon");
        ly += 24;
        nv_str_u8(dc, pageX, ly, "로맨스 · 판타지 · 액션 · 일상 · 스릴러 · 개그 · 무협/사극 · 드라마", 68, cMuted, 0);
        ly += 26;

        int lcw5 = (leftW - 12 * 4) / 5;
        int lch5 = (lcw5 * 13) / 10;
        if (lch5 > 210) lch5 = 210;
        for (int i = 0; i < 5 && i < wt->dayCounts[2]; i++)
        {
            wt_draw_portrait_card(dc, t, wt, &wt->dayCards[2][i],
                                  pageX + i * (lcw5 + 12), ly, lcw5, lch5, i + 1);
        }
        ly += lch5 + 58;

        /* Left Block B: 이달의 신작 (3 Wide Cards) */
        nv_str_u8(dc, pageX, ly, "이달의 신작", 14, cInk, 1);
        nv_str_u8(dc, pageX + leftW - 110, ly + 1, "신작웹툰 더보기 >", 18, cSub, 0);
        wt_add_hit(wt, pageX + leftW - 114, ly - 2, pageX + leftW, ly + 20, WTH_URL, "https://comic.naver.com/webtoon?tab=new");
        ly += 28;

        int ncw3 = (leftW - 14 * 2) / 3;
        int nch3 = 156;
        for (int i = 0; i < 3 && i < wt->newCount; i++)
        {
            WT_CARD nc = wt->newCards[i];
            nc.isNew = 1;
            wt_draw_portrait_card(dc, t, wt, &nc, pageX + i * (ncw3 + 14), ly, ncw3, nch3, 0);
        }
        ly += nch3 + 56;

        /* Right Sidebar A: 실시간 인기웹툰 (1..5) */
        nv_str_u8(dc, rightX, ry, "실시간 인기웹툰", 16, cInk, 1);
        nv_str_u8(dc, rightX + sideW - 108, ry + 1, "전체 · 여성 · 남성", 18, cGreenDk, 0);
        ry += 28;
        nv_hline(dc, rightX, rightX + sideW, ry, cBorder);
        ry += 10;

        for (int i = 0; i < 5 && i < wt->dayCounts[4]; i++)
        {
            WT_CARD* rc = &wt->dayCards[4][i];
            wt_draw_slot_cover(dc, t, rc->imgSlot, rightX, ry, 52, 64);
            char rk[8]; snprintf(rk, sizeof(rk), "%d", i + 1);
            nv_str_ek(dc, rightX + 64, ry + 14, rk, 2, cInk, 1);
            nv_str_ek(dc, rightX + 86, ry + 12, rc->title, (sideW - 92) / CHAR_W, cInk, 1);
            nv_str_ek(dc, rightX + 86, ry + 34, rc->author, (sideW - 92) / CHAR_W, cSub, 0);
            char rUrl[160];
            snprintf(rUrl, sizeof(rUrl), "https://comic.naver.com/webtoon/list?titleId=%d", rc->titleId);
            wt_add_hit(wt, rightX, ry, rightX + sideW, ry + 66, WTH_URL, rUrl);
            ry += 74;
        }

        ry += 18;
        nv_str_u8(dc, rightX, ry, "실시간 신작랭킹", 16, cInk, 1);
        nv_str_u8(dc, rightX + sideW - 108, ry + 1, "전체 · 여성 · 남성", 18, cGreenDk, 0);
        ry += 28;
        nv_hline(dc, rightX, rightX + sideW, ry, cBorder);
        ry += 10;

        for (int i = 0; i < 5 && i < wt->newCount; i++)
        {
            WT_CARD* rc = &wt->newCards[i];
            wt_draw_slot_cover(dc, t, rc->imgSlot, rightX, ry, 52, 64);
            char rk[8]; snprintf(rk, sizeof(rk), "%d", i + 1);
            nv_str_ek(dc, rightX + 64, ry + 14, rk, 2, cInk, 1);
            nv_str_ek(dc, rightX + 86, ry + 12, rc->title, (sideW - 92) / CHAR_W, cInk, 1);
            nv_str_ek(dc, rightX + 86, ry + 34, rc->author, (sideW - 92) / CHAR_W, cSub, 0);
            char rUrl[160];
            snprintf(rUrl, sizeof(rUrl), "https://comic.naver.com/webtoon/list?titleId=%d", rc->titleId);
            wt_add_hit(wt, rightX, ry, rightX + sideW, ry + 66, WTH_URL, rUrl);
            ry += 74;
        }

        int endY = (ly > ry) ? ly : ry;
        t->docHeight = (endY - baseY) + 32;
        return;
    }

    /* ========================================================================
     * VIEW 2: /webtoon (Screenshot 2 - All 7-Day Table OR Single-Day 5-Col Grid)
     * ======================================================================== */
    if (wt->viewMode == WT_VIEW_WEEKDAY)
    {
        if (s_ieq(wt->activeWeek, "all"))
        {
            /* Top: 이달의 신규 웹툰 (3 Feature Cards) */
            if (wt->newCount > 0)
            {
                nv_str_u8(dc, pageX, curY, "이달의 신규 웹툰", 18, cInk, 1);
                nv_str_u8(dc, pageX + pageW - 116, curY + 1, "신작웹툰 더보기 >", 18, cSub, 0);
                wt_add_hit(wt, pageX + pageW - 120, curY - 2, pageX + pageW, curY + 20, WTH_URL, "https://comic.naver.com/webtoon?tab=new");
                curY += 28;

                int ncw = (pageW - 16 * 2) / 3;
                int nch = 150;
                for (int i = 0; i < 3 && i < wt->newCount; i++)
                {
                    WT_CARD nc = wt->newCards[i];
                    nc.isNew = 1;
                    wt_draw_portrait_card(dc, t, wt, &nc, pageX + i * (ncw + 16), curY, ncw, nch, 0);
                }
                curY += nch + 56;
            }

            /* Main: 요일별 전체 웹툰 (7-Column Mon..Sun Table x 6 Rows = 42 Covers!) */
            nv_str_u8(dc, pageX, curY, "요일별 전체 웹툰", 18, cInk, 1);
            nv_str_u8(dc, pageX + 150, curY + 1, "인기순  ·  업데이트순  ·  조회순  ·  별점순", 44, cGreenDk, 0);
            curY += 30;

            static const char* kColHdr[7] = { "월요웹툰", "화요웹툰", "수요웹툰", "목요웹툰", "금요웹툰", "토요웹툰", "일요웹툰" };
            static const char* kColUrl[7] = {
                "https://comic.naver.com/webtoon?week=mon", "https://comic.naver.com/webtoon?week=tue",
                "https://comic.naver.com/webtoon?week=wed", "https://comic.naver.com/webtoon?week=thu",
                "https://comic.naver.com/webtoon?week=fri", "https://comic.naver.com/webtoon?week=sat",
                "https://comic.naver.com/webtoon?week=sun"
            };
            int colW = pageW / 7;
            int tblW = colW * 7;
            int hdrH = 38;
            int cellPad = 8;
            int imgW = colW - cellPad * 2;
            int imgH = (imgW * 13) / 10;
            int rowH = imgH + 34;

            for (int d = 0; d < 7; d++)
            {
                int cx = pageX + d * colW;
                nv_fill(dc, cx, curY, cx + colW, curY + hdrH, (d == 0) ? cGreen : cSoftBg);
                nv_str_center_u8(dc, cx, cx + colW, curY + 11, kColHdr[d], (d == 0) ? cWhite : cInk, 1);
                wt_add_hit(wt, cx, curY, cx + colW, curY + hdrH, WTH_URL, kColUrl[d]);

                for (int r = 0; r < 6; r++)
                {
                    int cy = curY + hdrH + 8 + r * rowH;
                    if (r < wt->dayCounts[d])
                    {
                        WT_CARD* c = &wt->dayCards[d][r];
                        wt_draw_slot_cover(dc, t, c->imgSlot, cx + cellPad, cy, imgW, imgH);
                        int tx = cx + cellPad;
                        if (c->up)
                        {
                            nv_border(dc, tx, cy + imgH + 7, tx + 20, cy + imgH + 21, cUpRed);
                            nv_str_center_ek(dc, tx, tx + 20, cy + imgH + 7, "UP", cUpRed, 1);
                            tx += 23;
                        }
                        int mc = (cx + colW - cellPad - tx) / CHAR_W;
                        if (mc > 0) nv_str_ek(dc, tx, cy + imgH + 6, c->title, mc, cInk, 1);

                        char u[160];
                        snprintf(u, sizeof(u), "https://comic.naver.com/webtoon/list?titleId=%d", c->titleId);
                        wt_add_hit(wt, cx + 2, cy, cx + colW - 2, cy + rowH - 4, WTH_URL, u);
                    }
                }
            }
            int tblBot = curY + hdrH + 12 + 6 * rowH;
            nv_border(dc, pageX, curY, pageX + tblW, tblBot, cBorder);
            for (int d = 1; d < 7; d++) nv_vline(dc, pageX + d * colW, curY, tblBot, cBorder);
            nv_hline(dc, pageX, pageX + tblW, curY + hdrH, cBorder);

            t->docHeight = (tblBot - baseY) + 36;
            return;
        }
        else
        {
            /* Single Weekday / New / Finish / Search 5-Column Portrait Grid */
            char hdrTxt[128];
            if (s_ieq(wt->activeWeek, "search"))
                snprintf(hdrTxt, sizeof(hdrTxt), "Search Results: %s (%d)", wt->searchKw, wt->gridCount);
            else
                snprintf(hdrTxt, sizeof(hdrTxt), "NAVER Webtoon [%s] (%d)", wt->activeWeek, wt->gridCount);
            nv_str_ek(dc, pageX, curY, hdrTxt, 64, cInk, 1);
            curY += 32;

            int cols = 5, gap = 14;
            int cw = (pageW - gap * (cols - 1)) / cols;
            int ch = (cw * 13) / 10;
            if (ch > 260) ch = 260;
            int rowStep = ch + 52;
            for (int i = 0; i < wt->gridCount; i++)
            {
                int r = i / cols, c = i % cols;
                wt_draw_portrait_card(dc, t, wt, &wt->gridCards[i],
                                      pageX + c * (cw + gap), curY + r * rowStep, cw, ch, 0);
            }
            int rows = (wt->gridCount + cols - 1) / cols;
            if (rows < 1) rows = 1;
            t->docHeight = (curY + rows * rowStep - baseY) + 36;
            return;
        }
    }

    /* ========================================================================
     * VIEW 3: /webtoon/list (Screenshot 3 - Hero Cover + 20 Episodes + Pages)
     * ======================================================================== */
    if (wt->viewMode == WT_VIEW_LIST)
    {
        int sideW = 280;
        int leftW = pageW - sideW - 28;
        int rightX = pageX + leftW + 28;
        int ly = curY, ry = curY;

        /* Hero Info Block */
        int covW = 168, covH = 218;
        wt_draw_slot_cover(dc, t, wt->heroCoverSlot, pageX, ly, covW, covH);

        int ix = pageX + covW + 22;
        int iw = leftW - covW - 22;
        nv_str_ek(dc, ix, ly + 4, wt->heroTitle[0] ? wt->heroTitle : "NAVER Webtoon", iw / CHAR_W, cInk, 1);
        if (wt->heroAuthor[0])
            nv_str_ek(dc, ix, ly + 28, wt->heroAuthor, iw / CHAR_W, cInk, 0);
        if (wt->heroPubAge[0])
            nv_str_ek(dc, ix, ly + 48, wt->heroPubAge, iw / CHAR_W, cMuted, 0);

        /* Multi-line Wrapped Synopsis (up to 3 lines) */
        int synY = ly + 74;
        int maxLineC = iw / CHAR_W;
        if (maxLineC > 84) maxLineC = 84;
        const char* sp = wt->heroSynopsis;
        for (int line = 0; line < 3 && *sp && maxLineC > 8; line++)
        {
            while (*sp == ' ') sp++;
            int take = jg_euckr_safe_len(sp, maxLineC);
            if (take <= 0) break;
            char lbuf[108];
            if (take >= (int)sizeof(lbuf)) take = (int)sizeof(lbuf) - 1;
            memcpy(lbuf, sp, (size_t)take); lbuf[take] = '\0';
            nv_str_ek(dc, ix, synY + line * 20, lbuf, maxLineC, cSub, 0);
            sp += take;
        }

        /* Hashtag Pills */
        int tagX = ix, tagY = ly + 144;
        for (int k = 0; k < wt->heroTagCount; k++)
        {
            int tw = (int)strlen(wt->heroTags[k]) * CHAR_W + 16;
            if (tagX + tw > ix + iw) break;
            nv_fill(dc, tagX, tagY, tagX + tw, tagY + 24, cSoftBg);
            nv_border(dc, tagX, tagY, tagX + tw, tagY + 24, cBorder);
            nv_str_center_ek(dc, tagX, tagX + tw, tagY + 4, wt->heroTags[k], cSub, 0);
            tagX += tw + 6;
        }

        /* Action Buttons Row: [첫화 보기] [+ 관심 N] [요일전체 목록] */
        int btnY = ly + covH + 14;
        int b3W = (leftW - 20) / 3;
        char ep1Url[160];
        snprintf(ep1Url, sizeof(ep1Url), "https://comic.naver.com/webtoon/detail?titleId=%s&no=%d",
                 wt->listTitleId, wt->heroFirstNo > 0 ? wt->heroFirstNo : 1);

        nv_fill(dc, pageX, btnY, pageX + b3W, btnY + 44, cGreen);
        nv_str_center_u8(dc, pageX, pageX + b3W, btnY + 14, "첫화 보기", cWhite, 1);
        wt_add_hit(wt, pageX, btnY, pageX + b3W, btnY + 44, WTH_URL, ep1Url);

        char favBuf[48], favEk[48];
        snprintf(favBuf, sizeof(favBuf), "+ 관심 %d", wt->heroFavCount);
        naver_u8(favBuf, favEk, sizeof(favEk));
        nv_fill(dc, pageX + b3W + 10, btnY, pageX + b3W * 2 + 10, btnY + 44, cWhite);
        nv_border(dc, pageX + b3W + 10, btnY, pageX + b3W * 2 + 10, btnY + 44, cBorder);
        nv_str_center_ek(dc, pageX + b3W + 10, pageX + b3W * 2 + 10, btnY + 14, favEk, cInk, 1);

        nv_fill(dc, pageX + b3W * 2 + 20, btnY, pageX + leftW, btnY + 44, cWhite);
        nv_border(dc, pageX + b3W * 2 + 20, btnY, pageX + leftW, btnY + 44, cBorder);
        nv_str_center_u8(dc, pageX + b3W * 2 + 20, pageX + leftW, btnY + 14, "요일전체 웹툰", cInk, 0);
        wt_add_hit(wt, pageX + b3W * 2 + 20, btnY, pageX + leftW, btnY + 44, WTH_URL, "https://comic.naver.com/webtoon");

        ly = btnY + 62;

        /* Total Count & Sort Toggle Bar (최신화부터 | 1화부터) */
        char totU8[48];
        snprintf(totU8, sizeof(totU8), "총 %d화", wt->epTotalCount);
        nv_str_u8(dc, pageX, ly, totU8, 16, cSub, 1);

        char descUrl[180], ascUrl[180];
        snprintf(descUrl, sizeof(descUrl), "https://comic.naver.com/webtoon/list?titleId=%s&page=1&sort=DESC", wt->listTitleId);
        snprintf(ascUrl,  sizeof(ascUrl),  "https://comic.naver.com/webtoon/list?titleId=%s&page=1&sort=ASC",  wt->listTitleId);

        nv_str_u8(dc, pageX + leftW - 148, ly, "최신화부터", 12, !wt->epSortAsc ? cGreenDk : cMuted, !wt->epSortAsc);
        wt_add_hit(wt, pageX + leftW - 152, ly - 2, pageX + leftW - 72, ly + 20, WTH_URL, descUrl);
        nv_vline(dc, pageX + leftW - 66, ly + 2, ly + 15, cBorder);
        nv_str_u8(dc, pageX + leftW - 56, ly, "1화부터", 10, wt->epSortAsc ? cGreenDk : cMuted, wt->epSortAsc);
        wt_add_hit(wt, pageX + leftW - 60, ly - 2, pageX + leftW, ly + 20, WTH_URL, ascUrl);

        ly += 26;
        nv_hline(dc, pageX, pageX + leftW, ly, cBorder);

        /* 20 Episode Rows with 202x120 Thumbnail + Subtitle + ★Score + Date */
        int epRowH = 68;
        for (int i = 0; i < wt->epCount; i++)
        {
            WT_EP_ITEM* ep = &wt->eps[i];
            int ry0 = ly + i * epRowH;
            wt_draw_slot_cover(dc, t, ep->imgSlot, pageX + 4, ry0 + 6, 98, 56);
            nv_str_ek(dc, pageX + 118, ry0 + 13, ep->subtitle, (leftW - 130) / CHAR_W, cInk, 1);

            char meta[64];
            snprintf(meta, sizeof(meta), "* %s   %s",
                     ep->starStr[0] ? ep->starStr : "9.9", ep->dateStr);
            nv_str_ek(dc, pageX + 118, ry0 + 37, meta, 36, cMuted, 0);
            nv_hline(dc, pageX, pageX + leftW, ry0 + epRowH - 1, cBorder);

            char dUrl[180];
            snprintf(dUrl, sizeof(dUrl), "https://comic.naver.com/webtoon/detail?titleId=%s&no=%d",
                     wt->listTitleId, ep->no);
            wt_add_hit(wt, pageX, ry0, pageX + leftW, ry0 + epRowH - 1, WTH_URL, dUrl);
        }
        ly += wt->epCount * epRowH + 22;

        /* Bottom Numbered Pagination (< 1 2 3 ... 10 >) */
        int pFirst = wt->epFirstPage, pLast = wt->epLastPage;
        if (pLast > pFirst + 9) pLast = pFirst + 9;
        int pCnt = pLast - pFirst + 1;
        if (pCnt < 1) pCnt = 1;
        int px = pageX + (leftW - (pCnt + 2) * 32) / 2;
        const char* sortStr = wt->epSortAsc ? "ASC" : "DESC";

        if (wt->epPage > 1)
        {
            char pu[180];
            snprintf(pu, sizeof(pu), "https://comic.naver.com/webtoon/list?titleId=%s&page=%d&sort=%s",
                     wt->listTitleId, wt->epPage - 1, sortStr);
            nv_str_center_ek(dc, px, px + 28, ly + 6, "<", cSub, 1);
            wt_add_hit(wt, px, ly, px + 28, ly + 28, WTH_URL, pu);
        }
        px += 32;
        for (int pg = pFirst; pg <= pLast; pg++)
        {
            int act = (pg == wt->epPage);
            if (act) nv_fill(dc, px, ly, px + 28, ly + 28, cGreen);
            char nb[12]; snprintf(nb, sizeof(nb), "%d", pg);
            nv_str_center_ek(dc, px, px + 28, ly + 6, nb, act ? cWhite : cInk, act);
            char pu[180];
            snprintf(pu, sizeof(pu), "https://comic.naver.com/webtoon/list?titleId=%s&page=%d&sort=%s",
                     wt->listTitleId, pg, sortStr);
            wt_add_hit(wt, px, ly, px + 28, ly + 28, WTH_URL, pu);
            px += 32;
        }
        if (wt->epPage < wt->epTotalPages)
        {
            char pu[180];
            snprintf(pu, sizeof(pu), "https://comic.naver.com/webtoon/list?titleId=%s&page=%d&sort=%s",
                     wt->listTitleId, wt->epPage + 1, sortStr);
            nv_str_center_ek(dc, px, px + 28, ly + 6, ">", cSub, 1);
            wt_add_hit(wt, px, ly, px + 28, ly + 28, WTH_URL, pu);
        }
        ly += 44;

        /* Right Sidebar: 이 작품 독자들이 많이 본 추천 신작 */
        nv_str_u8(dc, rightX, ry, "추천 인기 신작 웹툰", 20, cInk, 1);
        ry += 26;
        nv_hline(dc, rightX, rightX + sideW, ry, cBorder);
        ry += 12;
        for (int i = 0; i < 5 && i < wt->newCount; i++)
        {
            WT_CARD* rc = &wt->newCards[i];
            wt_draw_slot_cover(dc, t, rc->imgSlot, rightX, ry, 56, 70);
            nv_str_ek(dc, rightX + 68, ry + 14, rc->title, (sideW - 74) / CHAR_W, cInk, 1);
            nv_str_ek(dc, rightX + 68, ry + 38, rc->author, (sideW - 74) / CHAR_W, cSub, 0);
            char rUrl[160];
            snprintf(rUrl, sizeof(rUrl), "https://comic.naver.com/webtoon/list?titleId=%d", rc->titleId);
            wt_add_hit(wt, rightX, ry, rightX + sideW, ry + 74, WTH_URL, rUrl);
            ry += 82;
        }

        int endY = (ly > ry) ? ly : ry;
        t->docHeight = (endY - baseY) + 32;
    }
}

static int click_webtoon_portal(TAB_STATE* t, int mx, int my, JG_HANGUL_IME* ime)
{
    if (!t || !t->isWebtoonPortal || !t->webtoon) return 0;
    if (!pt_in(&g_rcView, mx, my)) return 0;
    WEBTOON_PORTAL* wt = t->webtoon;

    for (int i = wt->hitCount - 1; i >= 0; i--)
    {
        WT_HIT* h = &wt->hits[i];
        if (!pt_in(&h->rc, mx, my)) continue;

        if (h->kind == WTH_SEARCH_INPUT)
        {
            g_focus = FOC_FORM;
            g_activeFormIdx = 0;
            g_caretBlink = 1;
            paint_all();
            return 1;
        }
        if (h->kind == WTH_SEARCH_SUBMIT)
        {
            if (ime) jg_ime_commit(ime);
            submit_form_group(t, 0);
            return 1;
        }
        if (h->kind == WTH_IME_TOGGLE)
        {
            if (ime) jg_ime_commit(ime);
            JG_ImeToggle();
            g_focus = FOC_FORM;
            g_activeFormIdx = 0;
            paint_all();
            return 1;
        }
        if (h->kind == WTH_SCROLL_TOP)
        {
            t->scrollY = 0;
            paint_all();
            return 1;
        }
        if (h->kind == WTH_SCROLL_DOWN)
        {
            int vh = g_rcView.bottom - g_rcView.top;
            t->scrollY += (vh > 120) ? (vh - 80) : 400;
            paint_all();
            return 1;
        }
        if (h->kind == WTH_URL && h->url[0])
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

static void load_webtoon_modern_dispatch(TAB_STATE* t, const char* fullUrl)
{
    char titleId[32], noStr[16], pageStr[16], sortStr[16], weekStr[16], tabStr[16], kwStr[128];
    titleId[0] = noStr[0] = pageStr[0] = sortStr[0] = weekStr[0] = tabStr[0] = kwStr[0] = '\0';
    extract_query_param(fullUrl, "titleId", titleId, sizeof(titleId));
    extract_query_param(fullUrl, "no", noStr, sizeof(noStr));
    extract_query_param(fullUrl, "page", pageStr, sizeof(pageStr));
    extract_query_param(fullUrl, "sort", sortStr, sizeof(sortStr));
    extract_query_param(fullUrl, "week", weekStr, sizeof(weekStr));
    extract_query_param(fullUrl, "tab", tabStr, sizeof(tabStr));
    extract_query_param(fullUrl, "keyword", kwStr, sizeof(kwStr));

    if (s_istrstr(fullUrl, "/webtoon/detail") && titleId[0] && noStr[0])
    {
        wt_load_seamless_viewer(t, fullUrl, titleId, atoi(noStr));
    }
    else if (s_istrstr(fullUrl, "/webtoon/list") && titleId[0])
    {
        int pg = pageStr[0] ? atoi(pageStr) : 1;
        int asc = s_ieq(sortStr, "ASC") ? 1 : 0;
        wt_load_episode_list_modern(t, fullUrl, titleId, pg, asc);
    }
    else if (s_istrstr(fullUrl, "/search") && kwStr[0])
    {
        wt_load_single_weekday_or_search(t, fullUrl, "search", kwStr);
    }
    else if (weekStr[0] && !s_ieq(weekStr, "all"))
    {
        wt_load_single_weekday_or_search(t, fullUrl, weekStr, "");
    }
    else if (s_ieq(tabStr, "new") || s_ieq(tabStr, "finish"))
    {
        wt_load_single_weekday_or_search(t, fullUrl, tabStr, "");
    }
    else if (s_ieq(tabStr, "mon") || s_ieq(tabStr, "tue") || s_ieq(tabStr, "wed") ||
             s_ieq(tabStr, "thu") || s_ieq(tabStr, "fri") || s_ieq(tabStr, "sat") || s_ieq(tabStr, "sun"))
    {
        wt_load_single_weekday_or_search(t, fullUrl, tabStr, "");
    }
    else if (s_istrstr(fullUrl, "/webtoon"))
    {
        wt_load_index_or_all_weekdays(t, fullUrl, 0); /* 7-Column All-Weekday Table (Screenshot 2) */
    }
    else
    {
        wt_load_index_or_all_weekdays(t, fullUrl, 1); /* /index Home (Screenshot 1) */
    }
}

#endif /* JG_WEBTOON_PORTAL_H */
