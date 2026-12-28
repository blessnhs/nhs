/*
 * web_gmail.h - Gmail for people who are signed in, included by webbrowser.c
 *
 * The Gmail page is a program of several megabytes that this browser cannot run: the window stayed white.
 * In its place comes a page with the new mails, from the feed that Google offers for this
 * (https://mail.google.com/mail/feed/atom, Atom, unread mails of the inbox). It is only read, nothing is sent.
 * about:gmail-web still opens the page of Google.
 */
#ifndef GMAIL_HOST
#define GMAIL_HOST "mail.google.com"
#define GMAIL_FEED "https://mail.google.com/mail/feed/atom"
#define GMAIL_PAGE "https://mail.google.com/mail/u/0/"
#endif
static int g_gmailWeb;          /* the next page of Gmail is shown as it is */

static int gmail_is_app(const char* url)
{
    char h[256]; const char* p = strstr(url, "://");
    url_host(url, h, sizeof(h));
    if (!p || !s_ieq(h, GMAIL_HOST) || !(p = strchr(p + 3, '/'))) return 0;
    return s_istarts(p, "/mail") && !s_istarts(p, "/mail/feed");
}

/* The text of the first <tag> between s and e. The feed is escaped already; what could still open a tag is dropped. */
static void gmail_text(SBUF* b, const char* s, const char* e, const char* tag)
{
    char open[32], c[2] = {0, 0}; int n = snprintf(open, sizeof(open), "<%s>", tag), k = 0;
    while (s + n <= e && memcmp(s, open, (size_t)n)) s++;
    if (s + n > e) return;
    for (s += n; s < e && *s != '<' && k < 600; s++, k++) if (*s != '>' && *s != '"' && *s != '\'') { c[0] = *s; sb_add(b, c); }
}

/* The page as malloc'd HTML, 0 if there is no memory */
static char* gmail_page(int* len)
{
    SBUF b; int n = 0, got;
    char from[MAX_URL + 700];
    HTTP_RESP* r = (HTTP_RESP*)malloc(sizeof(HTTP_RESP));
    if (!r) return 0;
    if (!sb_init(&b, 8192)) { free(r); return 0; }
    req_from(0, GMAIL_FEED, 't', "GET", 0, from, sizeof(from));
    got = http_fetch_ex(GMAIL_FEED, 0, 0, 0, from, r, 7500);
    if (got && r->body) { BYTE* z = (BYTE*)realloc(r->body, (size_t)r->bodyLen + 1); if (z) { r->body = z; z[r->bodyLen] = 0; } else got = 0; }
    got = got && r->body && r->statusCode == 200 && strstr((const char*)r->body, "<feed");
    sb_add(&b, "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>Gmail - 새 메일</title><style>"
               "body{margin:0;background:#f6f8fc;color:#202124;font:15px sans-serif}header{background:#fff;border-bottom:1px solid #dadce0;padding:14px 24px;font-size:20px}"
               "header b{color:#c5221f}main{max-width:860px;margin:18px auto;padding:0 16px}.m{background:#fff;border:1px solid #e0e3e7;border-radius:10px;padding:12px 16px;margin:0 0 10px}"
               ".w{color:#5f6368;font-size:13px;display:flex;justify-content:space-between}.t{font-weight:700;margin:4px 0}.s{color:#444746;font-size:14px}"
               ".n{color:#444746;font-size:13px;line-height:1.7;margin-top:18px}a{color:#0b57d0}</style></head><body><header><b>Gmail</b> 새 메일</header><main>");
    if (got)
    {
        const char *p = (const char*)r->body, *end = p + strlen(p), *e, *x;
        while (n < 50 && (p = strstr(p, "<entry>")) != 0)
        {
            if (!(e = strstr(p, "</entry>"))) e = end;
            x = strstr(p, "<author>");
            sb_add(&b, "<div class=\"m\"><div class=\"w\"><span>"); if (x && x < e) gmail_text(&b, x, e, "name");
            sb_add(&b, "</span><span>"); gmail_text(&b, p, e, "modified");
            sb_add(&b, "</span></div><div class=\"t\">"); gmail_text(&b, p, e, "title");
            sb_add(&b, "</div><div class=\"s\">"); gmail_text(&b, p, e, "summary");
            sb_add(&b, "</div></div>");
            p = e; n++;
        }
        if (!n) sb_add(&b, "<div class=\"m\">읽지 않은 메일이 없습니다.</div>");
    }
    else sb_add(&b, "<div class=\"m\">새 메일 목록을 받지 못했습니다. 로그인이 풀렸거나 구글이 이 계정에 목록을 주지 않습니다.</div>");
    sb_add(&b, "<p class=\"n\">Gmail 원래 화면은 이 브라우저가 아직 실행하지 못해서, 받은편지함의 <b>읽지 않은 메일</b>만 보여 줍니다(시각은 세계 표준시).<br>"
               "전체 메일 읽기, 답장, 보내기는 시작 메뉴의 <b>메일</b> 앱에서 할 수 있습니다. 구글 앱 비밀번호가 한 번 필요합니다.<br>"
               "<a href=\"" GMAIL_PAGE "\">새로 고침</a> &nbsp; <a href=\"about:gmail-web\">Gmail 원래 화면 열기(하얗게 나올 수 있음)</a></p></main></body></html>");
    if (r->body) free(r->body);
    free(r);
    *len = (int)b.len;
    return b.p;
}
