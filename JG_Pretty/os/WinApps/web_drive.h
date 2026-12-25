/*
 * web_drive.h - Google Drive, Docs, Sheets and Slides (about:drive), included by webbrowser.c
 *
 * The page is web_drive_app.js. It talks to the Google APIs with fetch(); this file adds the sign-in token on the
 * way out (drive_bearer), only for this page and only for the hosts of these APIs, and does what a page cannot do:
 * save a file, send a file from the disk, sign in (about:drive-api/...).
 *
 * Two kinds of sign-in:
 *   google_drive.cfg   made on the PC by google-drive-login.ps1, all files of the Drive
 *   device sign-in     the code for the phone; Google only gives access to files made or uploaded here
 */
#include "web_drive_app.h"

static int same_n(const char* a, const char* b, size_t n) { while (n && *a == *b) { if (!*a) return 1; a++; b++; n--; } return n == 0; }

static struct { char id[160], secret[96], refresh[512], access[2048]; uint64_t expires; int loaded; } g_drv;

static int drive_page(const TAB_STATE* t)
{
    return t && t->driveApp && s_istarts(t->url, "about:drive") && (!t->url[11] || t->url[11] == '?' || t->url[11] == '#');
}
static int drive_url(const char* u)
{
    static const char* const ok[] = { "https://www.googleapis.com/drive/v3/", "https://www.googleapis.com/upload/drive/v3/", "https://docs.googleapis.com/v1/",
                                      "https://sheets.googleapis.com/v4/", "https://slides.googleapis.com/v1/", 0 };
    for (int i = 0; ok[i]; i++) if (same_n(u, ok[i], strlen(ok[i]))) return 1;
    return 0;
}

static void drive_cfg_path(char* out, int cap) { snprintf(out, (size_t)cap, "%s/google_drive.cfg", g_auth ? g_auth->storageDir : "C:"); }
static void drive_cfg_load(void)
{
    char path[96], buf[2048]; DWORD n = 0;
    if (!g_auth) auth_init_and_load();
    if (g_drv.loaded) return;
    g_drv.loaded = 1;
    drive_cfg_path(path, sizeof(path));
    HANDLE h = CreateFileA(path, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    if (!ReadFile(h, buf, sizeof(buf) - 1, &n, 0)) n = 0;
    CloseHandle(h);
    buf[n] = '\0';
    for (char* p = buf; *p; )
    {
        char* e = p; int len; while (*e && *e != '\n' && *e != '\r') e++;
        len = (int)(e - p);
        #define DRV_KEY(k, f) if (len > (int)sizeof(k) - 1 && same_n(p, k, sizeof(k) - 1)) { int v = len - ((int)sizeof(k) - 1); if (v < (int)sizeof(g_drv.f)) { memcpy(g_drv.f, p + sizeof(k) - 1, (size_t)v); g_drv.f[v] = '\0'; } }
        DRV_KEY("client_id=", id) DRV_KEY("client_secret=", secret) DRV_KEY("refresh_token=", refresh)
        #undef DRV_KEY
        while (*e == '\n' || *e == '\r') e++;
        p = e;
    }
    memset(buf, 0, sizeof(buf));
}

/* Token for the APIs, 0 if nobody is signed in */
static const char* drive_token(void)
{
    drive_cfg_load();
    if (!g_drv.refresh[0]) return g_auth && g_auth->oauthSignedIn && auth_oauth_refresh_if_needed() ? g_auth->accessToken : 0;
    uint64_t now = browser_unix_now();
    if (g_drv.access[0] && now + 60ULL < g_drv.expires) return g_drv.access;
    char id[480], sec[288], ref[1536], body[2400];
    url_encode(g_drv.id, id, sizeof(id)); url_encode(g_drv.secret, sec, sizeof(sec)); url_encode(g_drv.refresh, ref, sizeof(ref));
    snprintf(body, sizeof(body), "client_id=%s&client_secret=%s&refresh_token=%s&grant_type=refresh_token", id, sec, ref);
    HTTP_RESP* r = (HTTP_RESP*)calloc(1, sizeof(HTTP_RESP));
    if (!r) return 0;
    g_drv.access[0] = '\0';
    if (http_fetch_ex("https://oauth2.googleapis.com/token", body, "application/x-www-form-urlencoded", 0, 0, r, 9000) && r->body &&
        wa_json_extract_str((const char*)r->body, "access_token", g_drv.access, sizeof(g_drv.access)))
        g_drv.expires = now + (uint64_t)wa_json_extract_int((const char*)r->body, "expires_in", 3500);
    if (r->body) free(r->body);
    free(r);
    memset(body, 0, sizeof(body));
    return g_drv.access[0] ? g_drv.access : 0;
}

/* Header with the token for a request of the page; nothing for every other page and address. malloc'd or 0 */
static char* drive_bearer(const TAB_STATE* t, const char* url)
{
    const char* k; char* h;
    if (!drive_page(t) || !drive_url(url) || !(k = drive_token())) return 0;
    if ((h = (char*)malloc(strlen(k) + 40))) snprintf(h, strlen(k) + 40, "Authorization: Bearer %s\r\n", k);
    return h;
}

/* One request with token. body may hold any bytes. The caller frees r->body */
static int drive_send(const char* method, const char* url, const char* type, const void* body, int len, HTTP_RESP* r)
{
    const char* k = drive_url(url) ? drive_token() : 0; int ok; size_t cap; char* h;
    memset(r, 0, sizeof(*r));
    if (!k) { r->statusCode = 401; return 0; }
    cap = strlen(k) + 80;
    if (!(h = (char*)malloc(cap))) return 0;
    snprintf(h, cap, "\1n;%s;\r\nAuthorization: Bearer %s\r\n", method, k);
    g_postLen = body ? len : -1;
    ok = http_fetch_ex(url, (const char*)body, type, 0, h, r, 120000);
    g_postLen = -1;
    free(h);
    return ok;
}

static void jg_euckr_to_utf8_copy(const char* s, unsigned int len, char* out, int cap)
{
    int o = 0;
    for (unsigned int i = 0; i < len && o < cap - 4; i++)
    {
        unsigned c = (unsigned char)s[i];
        if (c >= 0x80 && i + 1 < len) c = jg_euckr_to_ucs((unsigned short)(c << 8 | (unsigned char)s[++i]));
        if (!c) c = '_';
        if (c < 0x80) out[o++] = (char)c;
        else if (c < 0x800) { out[o++] = (char)(0xC0 | c >> 6); out[o++] = (char)(0x80 | (c & 63)); }
        else { out[o++] = (char)(0xE0 | c >> 12); out[o++] = (char)(0x80 | (c >> 6 & 63)); out[o++] = (char)(0x80 | (c & 63)); }
    }
    out[o] = '\0';
}
static void js_esc(SBUF* b, const char* s)
{
    char one[8];
    for (; *s; s++)
    {
        if (*s == '"' || *s == '\\') { one[0] = '\\'; one[1] = *s; one[2] = '\0'; }
        else if ((unsigned char)*s < 32) snprintf(one, sizeof(one), "\\u%04x", (unsigned)(unsigned char)*s);
        else { one[0] = *s; one[1] = '\0'; }
        sb_add(b, one);
    }
}
static void kr_esc(SBUF* b, const char* kr)
{
    int n = (int)strlen(kr) * 3 + 1; char* u = (char*)malloc((size_t)n);
    if (!u) return;
    jg_euckr_to_utf8_copy(kr, (unsigned int)strlen(kr), u, n);
    js_esc(b, u); free(u);
}
static void drive_error(SBUF* b, const HTTP_RESP* r)
{
    if (r->statusCode >= 400)
    {
        sb_add(b, "{\"httpStatus\":"); sb_int(b, r->statusCode); sb_add(b, ",\"answer\":");
        if (r->body && r->bodyLen > 1 && r->bodyLen < 16000 && r->body[0] == '{') sb_add(b, (const char*)r->body); else sb_add(b, "{}");
        sb_add(b, "}");
        return;
    }
    sb_add(b, "{\"error\":\""); js_esc(b, r->errorMsg[0] ? r->errorMsg : "The connection to Google failed"); sb_add(b, "\"}");
}

/* Field of an "a=b&c=d" address in UTF-8, malloc'd, never 0 for an existing page */
static char* drive_arg(const char* url, const char* key)
{
    const char* p = strchr(url, '?'); int n = (int)strlen(key); char* out = (char*)calloc(1, strlen(url) + 1); int o = 0;
    if (!out) return 0;
    while (p)
    {
        p++;
        if (same_n(p, key, (size_t)n) && p[n] == '=')
        {
            for (p += n + 1; *p && *p != '&'; p++)
            {
                if (*p == '%' && hex_val(p[1]) >= 0 && hex_val(p[2]) >= 0) { out[o++] = (char)(hex_val(p[1]) << 4 | hex_val(p[2])); p += 2; }
                else out[o++] = *p == '+' ? ' ' : *p;
            }
            break;
        }
        p = strchr(p, '&');
    }
    return out;
}

static void drive_download(SBUF* b, const char* url, const char* name)
{
    HTTP_RESP* r = (HTTP_RESP*)calloc(1, sizeof(HTTP_RESP)); char kr[200], safe[200], path[300]; int o = 0, n = 1; DWORD wr = 0;
    if (!r) return;
    if (!drive_send("GET", url, 0, 0, 0, r) || r->statusCode != 200) { drive_error(b, r); if (r->body) free(r->body); free(r); return; }
    /* The name comes from the other side: it must not leave the folder */
    jg_utf8_to_euckr_copy(name, (unsigned int)strlen(name), kr, sizeof(kr));
    for (int i = 0; kr[i] && o < 90; i++)
    {
        unsigned char c = (unsigned char)kr[i];
        if (c >= 0x80 && kr[i + 1]) { safe[o++] = kr[i++]; safe[o++] = kr[i]; }
        else { int dot = c == '.' && o == 0; safe[o++] = c < 33 || c >= 0x7F || strchr("\\/:*?\"<>|%", c) || dot ? '_' : (char)c; }
    }
    while (o > 0 && safe[o - 1] == '.') o--;
    safe[o] = '\0';
    CreateDirectoryA(DOWNLOAD_DIR, 0);
    snprintf(path, sizeof(path), "%s/%s", DOWNLOAD_DIR, o ? safe : "download");
    for (; n < 100 && file_exists(path); n++) snprintf(path, sizeof(path), "%s/%d_%s", DOWNLOAD_DIR, n, o ? safe : "download");
    HANDLE h = n < 100 ? CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0) : INVALID_HANDLE_VALUE;
    int ok = h != INVALID_HANDLE_VALUE && WriteFile(h, r->body ? (const void*)r->body : "", r->bodyLen, &wr, 0) && wr == r->bodyLen;
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    if (r->incomplete || r->bodyLen >= HTTP_MAX_BODY) sb_add(b, "{\"error\":\"파일이 24MB를 넘거나 연결이 끊겨 일부만 받았습니다\"}");
    else if (!ok) sb_add(b, "{\"error\":\"디스크에 저장하지 못했습니다\"}");
    else { sb_add(b, "{\"path\":\""); kr_esc(b, path); sb_add(b, "\"}"); }
    if (r->body) free(r->body);
    free(r);
}

static const char* drive_type(const char* path)
{
    static const char* const k[] = { ".docx", "application/vnd.openxmlformats-officedocument.wordprocessingml.document", ".xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
        ".pptx", "application/vnd.openxmlformats-officedocument.presentationml.presentation", ".doc", "application/msword", ".xls", "application/vnd.ms-excel", ".ppt", "application/vnd.ms-powerpoint",
        ".pdf", "application/pdf", ".txt", "text/plain", ".csv", "text/csv", ".png", "image/png", ".jpg", "image/jpeg", ".jpeg", "image/jpeg", ".zip", "application/zip", 0 };
    int n = (int)strlen(path);
    for (int i = 0; k[i]; i += 2) { int l = (int)strlen(k[i]); if (n > l && s_ieq(path + n - l, k[i])) return k[i + 1]; }
    return "application/octet-stream";
}

static void drive_upload(SBUF* b, const char* parent)
{
    OPENFILENAMEA ofn; char path[256] = ""; DWORD size, rd = 0; HTTP_RESP* r; SBUF q; BYTE* all; const char* name = path;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn); ofn.hwndOwner = g_hwnd; ofn.lpstrFile = path; ofn.nMaxFile = sizeof(path); ofn.lpstrTitle = "Upload to Google Drive";
    if (!GetOpenFileNameA(&ofn) || !path[0]) { sb_add(b, "{\"cancel\":true}"); return; }
    for (const char* p = path; *p; p++) { if ((unsigned char)*p >= 0x80 && p[1]) p++; else if (*p == '/' || *p == '\\' || *p == ':') name = p + 1; }
    HANDLE h = CreateFileA(path, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) { sb_add(b, "{\"error\":\"파일을 열지 못했습니다\"}"); return; }
    size = GetFileSize(h, 0);
    if (size > HTTP_MAX_BODY) { CloseHandle(h); sb_add(b, "{\"error\":\"24MB보다 큰 파일은 올릴 수 없습니다\"}"); return; }
    r = (HTTP_RESP*)calloc(1, sizeof(HTTP_RESP));
    if (!r || !sb_init(&q, 4096)) { if (r) free(r); CloseHandle(h); return; }
    #define DRV_CUT "jgos-part-5f0c1e9a7b"
    sb_add(&q, "--" DRV_CUT "\r\nContent-Type: application/json; charset=UTF-8\r\n\r\n{\"name\":\""); kr_esc(&q, name);
    sb_add(&q, "\",\"parents\":[\""); js_esc(&q, parent); sb_add(&q, "\"]}\r\n--" DRV_CUT "\r\nContent-Type: "); sb_add(&q, drive_type(path)); sb_add(&q, "\r\n\r\n");
    all = (BYTE*)malloc((size_t)q.len + size + 64);
    if (all)
    {
        const char* tail = "\r\n--" DRV_CUT "--\r\n"; int ok;
        memcpy(all, q.p, (size_t)q.len);
        ok = (!size || ReadFile(h, all + q.len, size, &rd, 0)) && rd == size;
        memcpy(all + q.len + size, tail, strlen(tail));
        if (!ok) sb_add(b, "{\"error\":\"파일을 읽지 못했습니다\"}");
        else if (drive_send("POST", "https://www.googleapis.com/upload/drive/v3/files?uploadType=multipart&supportsAllDrives=true&fields=id", "multipart/related; boundary=" DRV_CUT, all, q.len + (int)size + (int)strlen(tail), r) &&
                 r->statusCode >= 200 && r->statusCode < 300) sb_add(b, "{\"ok\":true}");
        else drive_error(b, r);
        free(all);
    }
    CloseHandle(h); free(q.p); if (r->body) free(r->body); free(r);
}

static void drive_transfer(SBUF* b, const char* from, const char* to, const char* type)
{
    HTTP_RESP *r = (HTTP_RESP*)calloc(1, sizeof(HTTP_RESP)), *w = (HTTP_RESP*)calloc(1, sizeof(HTTP_RESP));
    if (r && w)
    {
        if (!drive_send("GET", from, 0, 0, 0, r) || r->statusCode != 200) drive_error(b, r);
        /* A cut file must never replace the original: all Office files start with PK and are complete */
        else if (r->incomplete || !r->body || r->bodyLen < 100 || r->bodyLen >= HTTP_MAX_BODY || r->body[0] != 'P' || r->body[1] != 'K') sb_add(b, "{\"error\":\"편집본을 끝까지 받지 못해 원본을 바꾸지 않았습니다\"}");
        else if (drive_send("PATCH", to, type, r->body, (int)r->bodyLen, w) && w->statusCode >= 200 && w->statusCode < 300) sb_add(b, "{\"ok\":true}");
        else drive_error(b, w);
    }
    if (r) { if (r->body) free(r->body); free(r); }
    if (w) { if (w->body) free(w->body); free(w); }
}

/* about:drive-api/OP?...: answer in JSON, malloc'd */
static char* drive_api(TAB_STATE* t, const char* url)
{
    SBUF b; const char* op = url + 16; char *x = 0, *y = 0, *z = 0;
    (void)t;
    if (!sb_init(&b, 40960)) return 0;      /* fixed size: the list of characters has about 10,000 bytes, an error up to 16,000 */
    drive_cfg_load();
    if (s_istarts(op, "status") || s_istarts(op, "poll") || s_istarts(op, "login"))
    {
        if (op[0] == 'l')
        {
            x = drive_arg(url, "id"); y = drive_arg(url, "secret");
            if (x && x[0]) s_copy(g_auth->clientId, x, sizeof(g_auth->clientId));
            if (y && y[0]) s_copy(g_auth->clientSecret, y, sizeof(g_auth->clientSecret));
            g_authDrive = 1;
            if (!g_auth->clientId[0]) sb_add(&b, "{\"error\":\"클라이언트 ID를 넣으세요\"}");
            else if (!auth_oauth_start_device()) { sb_add(&b, "{\"error\":\""); js_esc(&b, g_auth->lastMsg); sb_add(&b, "\"}"); }
            g_authDrive = 0;
            auth_save_disk();
        }
        else if (op[0] == 'p' && g_auth->devicePending) { g_auth->lastPollTickMs = GetTickCount(); auth_oauth_poll_token(); }
        if (!b.len)
        {
            sb_add(&b, g_auth->devicePending ? "{\"pending\":true,\"url\":\"" : "{\"pending\":false,\"url\":\""); js_esc(&b, g_auth->verifyUrl);
            sb_add(&b, "\",\"code\":\""); js_esc(&b, g_auth->userCode); sb_add(&b, "\",\"interval\":"); sb_int(&b, g_auth->pollIntervalSec);
            sb_add(&b, ",\"signed\":"); sb_add(&b, g_drv.refresh[0] || (g_auth->oauthSignedIn && !g_auth->devicePending) ? "true" : "false");
            sb_add(&b, ",\"hasSecret\":"); sb_add(&b, g_auth->clientSecret[0] ? "true" : "false");
            sb_add(&b, ",\"clientId\":\""); js_esc(&b, g_auth->clientId); sb_add(&b, "\"}");
        }
    }
    else if (s_istarts(op, "chars"))        /* what a text box can hold besides ASCII */
    {
        char u[2] = { 0, 0 };
        sb_add(&b, "{\"chars\":\"");
        for (unsigned c = 0xA0; c < 0xFFFF; c++) if ((c < 0xD800 || c >= 0xE000) && wl_can_type((int)c))
        {
            if (c < 0x800) { u[0] = (char)(0xC0 | c >> 6); sb_add(&b, u); } else { u[0] = (char)(0xE0 | c >> 12); sb_add(&b, u); u[0] = (char)(0x80 | (c >> 6 & 63)); sb_add(&b, u); }
            u[0] = (char)(0x80 | (c & 63)); sb_add(&b, u);
        }
        sb_add(&b, "\"}");
    }
    else if (s_istarts(op, "download")) { x = drive_arg(url, "url"); y = drive_arg(url, "name"); if (x && y) drive_download(&b, x, y); }
    else if (s_istarts(op, "upload")) { x = drive_arg(url, "parent"); if (x) drive_upload(&b, x); }
    else if (s_istarts(op, "transfer")) { x = drive_arg(url, "from"); y = drive_arg(url, "to"); z = drive_arg(url, "type"); if (x && y && z) drive_transfer(&b, x, y, z); }
    else if (s_istarts(op, "signout"))
    {
        if (g_drv.refresh[0]) { char p[96]; drive_cfg_path(p, sizeof(p)); DeleteFileA(p); memset(&g_drv, 0, sizeof(g_drv)); g_drv.loaded = 1; }
        else { g_auth->oauthSignedIn = 0; g_auth->accessToken[0] = g_auth->refreshToken[0] = '\0'; auth_save_disk(); }
        sb_add(&b, "{\"ok\":true}");
    }
    if (!b.len) sb_add(&b, "{\"error\":\"Out of memory\"}");
    if (x) free(x);
    if (y) free(y);
    if (z) free(z);
    return b.p;
}

/* docs.google.com and drive.google.com addresses -> about:drive?..., for people who are signed in. Others get a page to read. */
static int drive_route(const char* from, char* out, int cap)
{
    char url[MAX_URL];
    if (!s_istrstr(from, "google.com")) return 0;
    s_copy(url, from, sizeof(url));     /* out may be the same place */
    static const struct { const char *path, *view, *read; } k[] = { { "docs.google.com/document/d/", "doc", "/mobilebasic" },
        { "docs.google.com/spreadsheets/d/", "sheet", "/htmlview" }, { "docs.google.com/presentation/d/", "slide", "/htmlpresent" },
        { "drive.google.com/file/d/", "office", 0 }, { "drive.google.com/drive/folders/", "folder", 0 }, { 0, 0, 0 } };
    const char *p = strstr(url, "://"), *kind, *id; int n = 0, in;
    if (!p || !s_istarts(url, "http")) return 0;
    p += 3;
    drive_cfg_load();
    in = g_drv.refresh[0] || (g_auth && g_auth->oauthSignedIn);
    char flat[MAX_URL]; const char* u = strstr(p, "/u/");     /* .../u/0/... : which of several accounts */
    if (u && u[3] >= '0' && u[3] <= '9' && u[4] == '/') { snprintf(flat, sizeof(flat), "%.*s%s", (int)(u - p), p, u + 4); p = flat; }
    for (int i = 0; k[i].path; i++)
        if (s_istarts(p, k[i].path))
        {
            id = p + strlen(k[i].path); kind = k[i].view;
            while ((id[n] >= 'a' && id[n] <= 'z') || (id[n] >= 'A' && id[n] <= 'Z') || (id[n] >= '0' && id[n] <= '9') || id[n] == '-' || id[n] == '_') n++;
            if (n < 10 || (n == 1 && id[0] == 'e')) return 0;           /* /d/e/...: published pages show as they are */
            if (in) snprintf(out, (size_t)cap, "about:drive?%s=%.*s", kind, n, id);
            else if (k[i].read && (!id[n] || s_istarts(id + n, "/edit") || (id[n] == '/' && !id[n + 1]) || s_istarts(id + n, "/view") || id[n] == '?' || id[n] == '#'))
                snprintf(out, (size_t)cap, "https://%s%.*s%s", k[i].path, n, id, k[i].read);
            else return 0;
            return 1;
        }
    if (s_istarts(p, "drive.google.com") || s_ieq(p, "docs.google.com") || s_ieq(p, "docs.google.com/") || s_istarts(p, "docs.google.com/document/?") || s_ieq(p, "docs.google.com/document/") ||
        s_ieq(p, "docs.google.com/spreadsheets/") || s_ieq(p, "docs.google.com/presentation/") || s_istarts(p, "sheets.google.com") || s_istarts(p, "slides.google.com"))
    {
        if (s_istarts(p, "drive.google.com/uc") || s_istarts(p, "drive.google.com/open") || s_istarts(p, "drive.google.com/file")) return 0;
        s_copy(out, "about:drive", cap); return 1;
    }
    return 0;
}

static void load_about_drive(TAB_STATE* t, const char* url)
{
    int len = (int)sizeof(kDriveApp) - 1;
    s_copy(t->url, url, MAX_URL);
    t->tlsVer = 0; t->tlsInfo[0] = '\0';
    if (t->rawBody) free(t->rawBody);
    t->rawLen = 0;
    if (!(t->rawBody = (BYTE*)malloc((size_t)len + 1))) return;
    memcpy(t->rawBody, kDriveApp, (size_t)len + 1); t->rawLen = (DWORD)len;
    s_copy(t->contentType, "text/html; charset=utf-8", sizeof(t->contentType));
    t->httpStatus = 200;
    t->driveApp = 1;
    page_open(t);
    if (!t->page) { load_virtual_html(t, "about:blank", "<html><body><p>Google Drive needs the page engine. Turn it on in the menu.</p></body></html>", "Google Drive"); t->driveApp = 0; return; }
    parse_html_document(t, (const char*)t->rawBody, t->rawLen, 0, 0);
    s_copy(t->status, "Google Drive", sizeof(t->status));
}
