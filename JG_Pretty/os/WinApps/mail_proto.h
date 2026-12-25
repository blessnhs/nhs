/*
 * mail_proto.h - talks to mail servers: IMAP (RFC 3501, with MOVE and UIDPLUS when offered) and SMTP. Always over TLS with
 * a checked certificate; without it neither a password nor a mail is sent. Runs in the worker thread.
 * Include after mail_core.h and jgnet.h.
 */
#ifndef MAIL_PROTO_H
#define MAIL_PROTO_H

#define MAIL_LIMIT (64 * 1024 * 1024)
#define PAGE_SIZE  50
#ifndef SMTP_TLS_PORT
#define SMTP_TLS_PORT 465                               /* encrypted from the start; on any other port after STARTTLS */
#endif
#define FOLDER_MAX 100

typedef struct { char name[60], mail[120], user[120], pass[200], imap[100], smtp[100]; int imapPort, smtpPort, sentCopy, savePass; } ACCOUNT;
typedef struct { char raw[200], name[120]; char role; } FOLDER; /* role: I inbox, S sent, T trash, J junk, D drafts, 0 */
typedef struct {
    DWORD uid, size;
    BYTE seen, answered, attached, got;
    char from[100], subject[200], date[20];
} ROW;

typedef struct { NET net; BYTE in[16384]; int pos, len; } CONN;
static CONN  g_imap, g_smtp;                            /* the IMAP connection stays open between two jobs */
static volatile int   g_stop;
static volatile DWORD g_moved;                          /* bytes, for the progress line */
static char  g_err[240];
static int   g_tag, g_hasMove, g_hasUidPlus, g_open;
static char  g_selected[200]; static DWORD g_validity;

static void fail(const char* s) { if (!g_err[0]) str_copy(g_err, s, sizeof(g_err)); }

/* The server's own words behind ours */
static void fail_with(const char* s, const char* line)
{
    BUF b = {0, 0, 0, 0};
    if (g_err[0]) return;
    text_clean(line, (int)strlen(line), &b);
    snprintf(g_err, sizeof(g_err), "%s%s%.140s", s, b.n ? " 서버: " : "", b.p ? b.p : "");
    for (char* p = g_err; *p; ++p) if (*p == '\n') *p = ' ';
    buf_free(&b);
}

/* ------------------------------------------------------------- line reading */
static int in_byte(CONN* c)                             /* -1: closed, stopped or nothing for a minute */
{
    if (c->pos >= c->len)
    {
        int k = net_recv(&c->net, c->in, sizeof(c->in), 60000);
        if (k <= 0) { fail(g_stop ? "멈췄습니다." : k ? "서버가 연결을 끊었습니다." : "서버가 대답하지 않습니다."); return -1; }
        c->pos = 0; c->len = k; g_moved += (DWORD)k;
    }
    return c->in[c->pos++];
}

static int in_line(CONN* n, BUF* out, int limit)        /* adds one line without its end */
{
    int c;
    while ((c = in_byte(n)) >= 0 && c != '\n')
    {
        if (c != '\r') buf_ch(out, (char)c);
        if (out->n > limit || out->bad) { fail("서버의 대답이 너무 깁니다."); return 0; }
    }
    return c >= 0;
}

static void imap_close(void) { net_close(&g_imap.net); g_open = 0; g_selected[0] = 0; g_imap.pos = g_imap.len = 0; }

/* One answer of the server. Behind {n} at the end of a line come n bytes of data and then more of the line. */
static int imap_answer(BUF* r)
{
    r->n = 0;
    for (;;)
    {
        int from = r->n, k;
        DWORD len = 0;
        if (!in_line(&g_imap, r, MAIL_LIMIT)) return 0;
        if (r->n == from || r->p[r->n - 1] != '}') return r->p != 0;
        for (k = r->n - 2; k >= from && r->p[k] >= '0' && r->p[k] <= '9'; --k) ;
        if (k < from || r->p[k] != '{' || k == r->n - 2) return 1;
        for (++k; r->p[k] != '}'; ++k) len = len < 0x10000000 ? len * 10 + (DWORD)(r->p[k] - '0') : len;
        if (len > MAIL_LIMIT || !buf_room(r, (int)len + 1)) { fail("메일이 너무 큽니다(64MB까지)."); return 0; }
        buf_ch(r, '\n');
        while (len)
        {
            int c = in_byte(&g_imap), take;
            if (c < 0) return 0;
            --g_imap.pos;
            take = g_imap.len - g_imap.pos < (int)len ? g_imap.len - g_imap.pos : (int)len;
            buf_add(r, g_imap.in + g_imap.pos, take);
            g_imap.pos += take; len -= (DWORD)take;
        }
    }
}

/* Reads the pieces of an answer: ( ) a word, or a string */
typedef struct { const char *p, *end; const char* s; int n; } CUR;

static int cur_next(CUR* c)                             /* '(' ')' 'a' word 's' string 0 end */
{
    while (c->p < c->end && *c->p == ' ') ++c->p;
    if (c->p >= c->end) return 0;
    char ch = *c->p;
    c->s = c->p;
    if (ch == '(' || ch == ')') { ++c->p; c->n = 1; return ch; }
    if (ch == '"')
    {
        for (c->s = ++c->p; c->p < c->end && *c->p != '"'; ++c->p) if (*c->p == '\\') ++c->p;
        c->n = (int)((c->p < c->end ? c->p : c->end) - c->s);
        ++c->p;
        return 's';
    }
    if (ch == '{')
    {
        const char* q = c->p + 1;
        int len = 0;
        while (q < c->end && *q >= '0' && *q <= '9' && len < MAIL_LIMIT) len = len * 10 + *q++ - '0';
        if (q + 1 < c->end && *q == '}' && q[1] == '\n' && c->end - (q + 2) >= len) { c->s = q + 2; c->n = len; c->p = c->s + len; return 's'; }
    }
    int in = 0;
    while (c->p < c->end && (in || (*c->p != ' ' && *c->p != '(' && *c->p != ')'))) { if (*c->p == '[') in = 1; if (*c->p == ']') in = 0; ++c->p; }
    c->n = (int)(c->p - c->s);
    return 'a';
}

static DWORD num(const char* s, int n) { DWORD v = 0; for (int i = 0; i < n && s[i] >= '0' && s[i] <= '9'; ++i) v = v * 10 + (DWORD)(s[i] - '0'); return v; }
static int word_is(const CUR* c, const char* w) { int k = (int)strlen(w); return c->n == k && same_n(c->s, w, k); }

/* --------------------------------------------------------------- commands */
typedef void (*ANSWER)(CUR* c, void* ctx);              /* behind the * of an untagged answer */

/* Text that cannot stand between quotes goes out as {n} with the bytes after the server's + */
typedef struct { const char* s; } ARG;

static int imap_plus(void)
{
    BUF r = {0, 0, 0, 0};
    int ok = 0;
    while (imap_answer(&r) && r.p) { if (r.p[0] == '+') { ok = 1; break; } if (r.p[0] != '*') { fail_with("서버가 받지 않았습니다.", r.p); break; } }
    buf_free(&r);
    return ok;
}

static int imap_text(BUF* line, const char* s)
{
    char len[24];
    if (is_ascii(s))
    {
        buf_ch(line, '"');
        for (; *s; ++s) { if (*s == '"' || *s == '\\') buf_ch(line, '\\'); buf_ch(line, *s); }
        buf_ch(line, '"');
        return 1;
    }
    snprintf(len, sizeof(len), "{%d}\r\n", (int)strlen(s));
    buf_str(line, len);
    if (line->bad || !net_send(&g_imap.net, line->p, line->n)) { fail("보내지 못했습니다."); return 0; }
    line->n = 0;
    if (!imap_plus()) return 0;
    buf_str(line, s);
    return 1;
}

/* cmd: %s is replaced by the next text. Returns 1 OK, 0 the server said no, -1 the connection is lost. */
static int imap_cmd(const char* cmd, const ARG* arg, ANSWER fn, void* ctx)
{
    BUF line = {0, 0, 0, 0}, r = {0, 0, 0, 0};
    char tag[16];
    int result = -1, tl;
    snprintf(tag, sizeof(tag), "j%d ", ++g_tag);
    tl = (int)strlen(tag);
    buf_str(&line, tag);
    for (; *cmd; ++cmd)
    {
        if (cmd[0] == '%' && cmd[1] == 's') { ++cmd; if (!imap_text(&line, (arg++)->s)) goto done; }
        else buf_ch(&line, *cmd);
    }
    buf_str(&line, "\r\n");
    if (line.bad || !net_send(&g_imap.net, line.p, line.n)) { fail("보내지 못했습니다."); goto done; }
    while (imap_answer(&r) && r.p)
    {
        if (r.n > 2 && r.p[0] == '*')
        {
            CUR c = {r.p + 1, r.p + r.n, 0, 0};
            if (same_n(r.p, "* BYE", 5)) { fail_with("서버가 연결을 끊었습니다.", r.p + 5); goto done; }
            if (fn) fn(&c, ctx);
        }
        else if (r.n > tl && !memcmp(r.p, tag, (QWORD)tl))
        {
            result = same_n(r.p + tl, "OK", 2);
            if (!result) { const char* w = r.p + tl; while (*w && *w != ' ') ++w; fail_with("서버가 거절했습니다.", w); }
            break;
        }
    }
done:
    if (line.p) memset(line.p, 0, (QWORD)line.cap);     /* it may have held the password */
    buf_free(&line); buf_free(&r);
    if (result < 0) imap_close();
    return result;
}

static void on_caps(CUR* c, void* ctx)
{
    (void)ctx;
    if (cur_next(c) != 'a' || !word_is(c, "CAPABILITY")) return;
    while (cur_next(c) == 'a') { if (word_is(c, "MOVE")) g_hasMove = 1; if (word_is(c, "UIDPLUS")) g_hasUidPlus = 1; }
}

static int imap_connect(const ACCOUNT* a)
{
    BUF r = {0, 0, 0, 0};
    ARG arg[2] = {{a->user}, {a->pass}};
    int ok;
    if (g_open) return 1;
    imap_close();
    if (!net_open(&g_imap.net, a->imap, a->imapPort, 1, &g_stop, g_err, sizeof(g_err))) return 0;
    ok = imap_answer(&r) && r.p && same_n(r.p, "* OK", 4);
    if (!ok) fail_with("메일 서버(IMAP)가 아닙니다.", r.p ? r.p : "");
    buf_free(&r);
    if (!ok) { imap_close(); return 0; }
    if ((ok = imap_cmd("LOGIN %s %s", arg, 0, 0)) != 1)
    {
        if (!ok)
        {
            char s[240];
            const char* own = g_err;                    /* only the words of the server */
            for (const char* p = g_err; *p; ++p) if (p[0] == ':' && p[1] == ' ') { own = p + 2; break; }
            str_copy(s, own, sizeof(s)); g_err[0] = 0;
            fail_with("로그인하지 못했습니다. 아이디와 비밀번호(앱 비밀번호), 메일 사이트의 IMAP 사용 설정을 확인하세요.", s);
        }
        imap_close();
        return 0;
    }
    g_hasMove = g_hasUidPlus = 0;
    if (imap_cmd("CAPABILITY", 0, on_caps, 0) != 1) { imap_close(); return 0; }
    g_open = 1;
    return 1;
}

/* ---------------------------------------------------------------- folders */
/* Folder names are in a base64 of their own for letters (RFC 3501, 5.1.3) */
static void folder_name(const char* s, char* out, int cap)
{
    BUF u = {0, 0, 0, 0}, w = {0, 0, 0, 0};
    for (; *s; ++s)
    {
        if (*s != '&') { buf_ch(&u, *s); continue; }
        if (s[1] == '-') { buf_ch(&u, '&'); ++s; continue; }
        char part[200];
        int k = 0;
        for (++s; *s && *s != '-' && k < 199; ++s) part[k++] = *s == ',' ? '/' : *s;
        w.n = 0;
        b64_decode(part, k, &w);
        for (int i = 0; i + 1 < w.n; i += 2)
        {
            DWORD c = (DWORD)(BYTE)w.p[i] << 8 | (BYTE)w.p[i + 1];
            char x[4];
            if (c >= 0xD800 && c < 0xDC00 && i + 3 < w.n) { c = 0x10000 + ((c - 0xD800) << 10) + (((DWORD)(BYTE)w.p[i + 2] << 8 | (BYTE)w.p[i + 3]) - 0xDC00); i += 2; }
            buf_add(&u, x, utf8_put(x, c));
        }
        if (!*s) break;
    }
    w.n = 0;
    text_clean(u.p ? u.p : "", u.n, &w);
    str_copy(out, w.p ? w.p : "", cap);
    buf_free(&u); buf_free(&w);
}

typedef struct { FOLDER f[FOLDER_MAX]; int n; } FOLDERS;

static void on_list(CUR* c, void* ctx)
{
    FOLDERS* l = (FOLDERS*)ctx;
    int t, skip = 0; char role = 0;
    if (cur_next(c) != 'a' || !word_is(c, "LIST") || cur_next(c) != '(') return;
    while ((t = cur_next(c)) != 0 && t != ')')
    {
        if (word_is(c, "\\Noselect") || word_is(c, "\\NonExistent")) skip = 1;
        else if (word_is(c, "\\Sent")) role = 'S'; else if (word_is(c, "\\Trash")) role = 'T';
        else if (word_is(c, "\\Junk")) role = 'J'; else if (word_is(c, "\\Drafts")) role = 'D';
    }
    if (!t || !cur_next(c) || !cur_next(c) || skip || l->n >= FOLDER_MAX || c->n >= 199 || !c->n) return;
    FOLDER* f = &l->f[l->n++];
    int k = 0;
    for (int i = 0; i < c->n; ++i) { if (c->s[i] == '\\' && c->s[-1] == '"' && i + 1 < c->n) ++i; f->raw[k++] = c->s[i]; }
    f->raw[k] = 0;
    folder_name(f->raw, f->name, sizeof(f->name));
    f->role = same(f->raw, "INBOX") ? 'I' : role;
}

/* Servers that do not say what a folder is for: known names, only when no folder has the role */
static void folder_roles(FOLDERS* l)
{
    static const struct { char role; const char* name; } t[] = {{'S', "Sent"}, {'S', "Sent Messages"}, {'S', "Sent Items"}, {'S', "보낸메일함"}, {'S', "보낸 메일함"}, {'S', "보낸편지함"}, {'S', "보낸 편지함"},
        {'T', "Trash"}, {'T', "Deleted Messages"}, {'T', "Deleted Items"}, {'T', "휴지통"}, {'T', "지운편지함"}, {'J', "Junk"}, {'J', "Spam"}, {'J', "스팸메일함"}, {'J', "스팸편지함"}, {'D', "Drafts"}, {'D', "임시보관함"}, {'D', "임시편지함"}};
    int have[128] = {0};
    for (int i = 0; i < l->n; ++i) have[(int)l->f[i].role] = 1;
    for (int k = 0; k < (int)(sizeof(t) / sizeof(t[0])); ++k)
        for (int i = 0; i < l->n && !have[(int)t[k].role]; ++i)
            if (!l->f[i].role && same(l->f[i].name, t[k].name)) { l->f[i].role = t[k].role; have[(int)t[k].role] = 1; }
    /* the inbox first, then the ones with a role, then the rest as the server sent them */
    FOLDER* o = (FOLDER*)malloc(sizeof(l->f));
    static const char order[] = "ISDJT";
    int n = 0;
    if (!o) return;
    for (int k = 0; order[k]; ++k) for (int i = 0; i < l->n; ++i) if (l->f[i].role == order[k]) o[n++] = l->f[i];
    for (int i = 0; i < l->n; ++i) if (!l->f[i].role) o[n++] = l->f[i];
    memcpy(l->f, o, sizeof(FOLDER) * (QWORD)n);
    free(o);
}

static const FOLDER* folder_role(const FOLDERS* l, char role) { for (int i = 0; i < l->n; ++i) if (l->f[i].role == role) return &l->f[i]; return 0; }

static void on_select(CUR* c, void* ctx)
{
    (void)ctx;
    if (cur_next(c) != 'a' || !word_is(c, "OK") || cur_next(c) != 'a') return;
    if (c->n > 13 && same_n(c->s, "[UIDVALIDITY ", 13)) g_validity = num(c->s + 13, c->n - 13);
}

/* 1, 0 or -1 like imap_cmd */
static int imap_select(const char* folder, int fresh)
{
    ARG a = {folder};
    int r;
    if (!fresh && g_selected[0] && strlen(folder) == strlen(g_selected) && !memcmp(g_selected, folder, strlen(folder))) return 1;
    g_selected[0] = 0; g_validity = 0;
    if ((r = imap_cmd("SELECT %s", &a, on_select, 0)) == 1) str_copy(g_selected, folder, sizeof(g_selected));
    return r;
}

/* ------------------------------------------------------------------- list */
typedef struct { DWORD* v; int n, cap; } UIDS;

static void on_search(CUR* c, void* ctx)
{
    UIDS* u = (UIDS*)ctx;
    if (cur_next(c) != 'a' || !word_is(c, "SEARCH")) return;
    while (cur_next(c) == 'a')
    {
        if (u->n >= u->cap)
        {
            int cap = u->cap ? u->cap * 2 : 1024;
            DWORD* v = (DWORD*)malloc((QWORD)cap * 4);
            if (!v) return;
            if (u->n) memcpy(v, u->v, (QWORD)u->n * 4);
            if (u->v) free(u->v);
            u->v = v; u->cap = cap;
        }
        u->v[u->n++] = num(c->s, c->n);
    }
}

typedef struct { ROW* row; int n; } PAGE;
static int g_showTo;                                    /* the list shows who a mail went to: the folder of sent mails */

/* "25-Dec-2026 14:03:00 +0100" as Korean time "2026-12-25 22:03" */
static void date_text(const char* s, int n, char* out)
{
    static const char mon[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    out[0] = 0;
    if (n < 26) return;
    int d = (int)num(s + (s[0] == ' '), 2), y = (int)num(s + 7, 4), h = (int)num(s + 12, 2), mi = (int)num(s + 15, 2), z = (int)num(s + 22, 4), m = 0;
    while (m < 12 && !same_n(mon + m * 3, s + 3, 3)) ++m;
    if (m > 11 || y < 1900 || y > 9999 || !d) return;
    int yy = y - (m < 2), mp = (m + 10) % 12;           /* days since 1 March of the year 0 */
    long long t = ((365LL * yy + yy / 4 - yy / 100 + yy / 400 + (mp * 306 + 5) / 10 + d - 1) * 1440) + h * 60 + mi;
    z = z / 100 * 60 + z % 100;
    t += 540 - (s[21] == '-' ? -z : z);
    int days = (int)(t / 1440), r = (int)(t % 1440), era = days / 146097, doe = days % 146097;
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), p = (5 * doy + 2) / 153;
    m = p < 10 ? p + 3 : p - 9;
    snprintf(out, 20, "%04d-%02d-%02d %02d:%02d", yoe + era * 400 + (m <= 2), m, doy - (153 * p + 2) / 5 + 1, r / 60, r % 60);
}

static void on_rows(CUR* c, void* ctx)
{
    PAGE* pg = (PAGE*)ctx;
    ROW w;
    const char* h = 0; int hn = 0, t;
    memset(&w, 0, sizeof(w));
    if (cur_next(c) != 'a' || cur_next(c) != 'a' || !word_is(c, "FETCH") || cur_next(c) != '(') return;
    while ((t = cur_next(c)) == 'a')
    {
        if (word_is(c, "UID")) { cur_next(c); w.uid = num(c->s, c->n); }
        else if (word_is(c, "RFC822.SIZE")) { cur_next(c); w.size = num(c->s, c->n); }
        else if (word_is(c, "INTERNALDATE")) { cur_next(c); date_text(c->s, c->n, w.date); }
        else if (word_is(c, "FLAGS")) { if (cur_next(c) == '(') while ((t = cur_next(c)) != 0 && t != ')') { if (word_is(c, "\\Seen")) w.seen = 1; if (word_is(c, "\\Answered")) w.answered = 1; } }
        else if (c->n > 4 && same_n(c->s, "BODY", 4)) { if (cur_next(c) == 's') { h = c->s; hn = c->n; } }
        else if (cur_next(c) == '(') { int deep = 1; while (deep && (t = cur_next(c)) != 0) deep += t == '(' ? 1 : t == ')' ? -1 : 0; }
    }
    for (int i = 0; h && i < pg->n; ++i) if (pg->row[i].uid == w.uid)
    {
        char s[200], bad[8];
        ADDR a;
        head_text(h, hn, "Subject", w.subject, sizeof(w.subject));
        if (!w.subject[0]) str_copy(w.subject, "(제목 없음)", sizeof(w.subject));
        head_raw(h, hn, "Content-Type", s, sizeof(s));
        w.attached = (BYTE)same_n(s, "multipart/mixed", 15);
        head_text(h, hn, g_showTo ? "To" : "From", s, sizeof(s));
        /* the address counts when the name looks like another address */
        if (addr_list(s, &a, 1, bad, sizeof(bad)) == 1 && a.name[0]) { int at = 0; for (char* p = a.name; *p; ++p) at |= *p == '@'; str_copy(w.from, at ? a.addr : a.name, sizeof(w.from)); }
        else str_copy(w.from, s, sizeof(w.from));
        w.got = 1;
        pg->row[i] = w;
    }
}

static int imap_rows(ROW* row, int n)                   /* fills the rows whose uid is set */
{
    BUF cmd = {0, 0, 0, 0};
    PAGE pg = {row, n};
    char s[16];
    int r, k = 0;
    if (!n) return 1;
    buf_str(&cmd, "UID FETCH ");
    for (int i = 0; i < n; ++i) { snprintf(s, sizeof(s), i ? ",%u" : "%u", row[i].uid); buf_str(&cmd, s); }
    buf_str(&cmd, " (UID FLAGS RFC822.SIZE INTERNALDATE BODY.PEEK[HEADER.FIELDS (FROM TO SUBJECT CONTENT-TYPE)])");
    r = cmd.bad ? 0 : imap_cmd(cmd.p, 0, on_rows, &pg);
    buf_free(&cmd);
    for (int i = 0; i < n; ++i) if (row[i].got) row[k++] = row[i];      /* deleted in the meantime: left out */
    for (; k < n; ++k) memset(&row[k], 0, sizeof(ROW));
    return r;
}

static int imap_search(const char* what, UIDS* u)
{
    ARG a[2] = {{what}, {what}};
    u->n = 0;
    if (!what[0]) return imap_cmd("UID SEARCH ALL", 0, on_search, u);
    return imap_cmd(is_ascii(what) ? "UID SEARCH OR SUBJECT %s FROM %s" : "UID SEARCH CHARSET UTF-8 OR SUBJECT %s FROM %s", a, on_search, u);
}

/* ------------------------------------------------------- one mail */
static void on_body(CUR* c, void* ctx)
{
    BUF* out = (BUF*)ctx;
    int t;
    if (cur_next(c) != 'a' || cur_next(c) != 'a' || !word_is(c, "FETCH") || cur_next(c) != '(') return;
    while ((t = cur_next(c)) == 'a')
    {
        int body = word_is(c, "BODY[]");
        t = cur_next(c);
        if (t == '(') while ((t = cur_next(c)) != 0 && t != ')') ;
        else if (body && t == 's') { out->n = 0; buf_add(out, c->s, c->n); }
    }
}

static int imap_read(DWORD uid, BUF* out)
{
    char s[80];
    int r;
    out->n = 0;                                         /* never the mail that was read before */
    snprintf(s, sizeof(s), "UID FETCH %u (BODY.PEEK[])", uid);
    r = imap_cmd(s, 0, on_body, out);
    if (r == 1 && !out->n) { fail("이 메일은 서버에 더 이상 없습니다."); return 0; }
    return r;
}

static int imap_flag(DWORD uid, const char* flag, int on)
{
    char s[80];
    snprintf(s, sizeof(s), "UID STORE %u %cFLAGS.SILENT (%s)", uid, on ? '+' : '-', flag);
    return imap_cmd(s, 0, 0, 0);
}

/* To the trash, or away for good when trash is 0. Only this mail: others that wait for deletion are not touched. */
static int imap_delete(DWORD uid, const char* trash)
{
    char s[80];
    ARG a = {trash};
    int r;
    if (trash)
    {
        snprintf(s, sizeof(s), g_hasMove ? "UID MOVE %u %%s" : "UID COPY %u %%s", uid);
        if ((r = imap_cmd(s, &a, 0, 0)) != 1 || g_hasMove) return r;
    }
    if ((r = imap_flag(uid, "\\Deleted", 1)) != 1 || !g_hasUidPlus) return r;
    snprintf(s, sizeof(s), "UID EXPUNGE %u", uid);
    return imap_cmd(s, 0, 0, 0);
}

static int send_all(NET* n, const char* p, int len)     /* in pieces, so that it can be stopped and shows progress */
{
    while (len > 0)
    {
        int k = len > 8192 ? 8192 : len;
        if (g_stop || !net_send(n, p, k)) return 0;
        p += k; len -= k; g_moved += (DWORD)k;
    }
    return 1;
}

static int imap_append(const char* folder, const BUF* mail)
{
    BUF line = {0, 0, 0, 0}, r = {0, 0, 0, 0};
    char s[60];
    int ok = 0, tl;
    snprintf(s, sizeof(s), "j%d ", ++g_tag);
    tl = (int)strlen(s);
    buf_str(&line, s); buf_str(&line, "APPEND ");
    if (imap_text(&line, folder))
    {
        char n[40];
        snprintf(n, sizeof(n), " (\\Seen) {%d}\r\n", mail->n);
        buf_str(&line, n);
        if (net_send(&g_imap.net, line.p, line.n) && imap_plus() && send_all(&g_imap.net, mail->p, mail->n) && net_send(&g_imap.net, "\r\n", 2))
            while (imap_answer(&r) && r.p) if (r.n > tl && !memcmp(r.p, s, (QWORD)tl)) { ok = same_n(r.p + tl, "OK", 2); break; }
    }
    if (!ok) imap_close();                              /* the server may still wait for data */
    buf_free(&line); buf_free(&r);
    return ok;
}

/* ------------------------------------------------------------------- SMTP */
static int smtp_answer(BUF* r)                          /* all lines of one answer; its number, 0 when the connection is lost */
{
    r->n = 0;
    for (;;)
    {
        int from = r->n;
        if (!in_line(&g_smtp, r, 20000) || !r->p || r->n - from < 3) return 0;
        if (r->n - from == 3 || r->p[from + 3] != '-') return (int)num(r->p + from, 3);
        buf_ch(r, '\n');
    }
}

/* Sends a, b and an end of line. 1 when the answer starts with the digit want. */
static int smtp_say(BUF* r, const char* a, const char* b, int want)
{
    BUF s = {0, 0, 0, 0};
    int ok;
    buf_str(&s, a); buf_str(&s, b); buf_str(&s, "\r\n");
    ok = !s.bad && net_send(&g_smtp.net, s.p, s.n);
    if (s.p) memset(s.p, 0, (QWORD)s.cap);              /* it may have held the password */
    buf_free(&s);
    r->n = 0;
    if (!ok) { fail("보내지 못했습니다."); return 0; }
    return smtp_answer(r) / 100 == want;
}

static int has_word(const char* s, const char* word)
{
    int k = (int)strlen(word);
    for (; *s; ++s) if (same_n(s, word, k)) return 1;
    return 0;
}

static int smtp_login(const ACCOUNT* a, BUF* r)
{
    BUF u = {0, 0, 0, 0}, b = {0, 0, 0, 0};
    const char* auth = r->p ? r->p : "";
    int ok = 0, plain = 0;
    while (*auth && !same_n(auth, "AUTH", 4)) ++auth;
    { const char* e = auth; char line[200]; int k = 0; while (*e && *e != '\n' && k < 199) line[k++] = *e++; line[k] = 0; plain = has_word(line, "PLAIN"); }
    if (plain)
    {
        buf_ch(&u, 0); buf_str(&u, a->user); buf_ch(&u, 0); buf_str(&u, a->pass);
        b64_encode(u.p, u.n, 0, &b);
        ok = !b.bad && b.p && smtp_say(r, "AUTH PLAIN ", b.p, 2);
    }
    else if (smtp_say(r, "AUTH LOGIN", "", 3))
    {
        b64_encode(a->user, (int)strlen(a->user), 0, &b);
        if (b.p && smtp_say(r, b.p, "", 3)) { b.n = 0; b64_encode(a->pass, (int)strlen(a->pass), 0, &b); ok = smtp_say(r, b.p, "", 2); }
    }
    if (u.p) memset(u.p, 0, (QWORD)u.cap);
    if (b.p) memset(b.p, 0, (QWORD)b.cap);
    buf_free(&u); buf_free(&b);
    if (!ok) fail_with("보내는 서버에 로그인하지 못했습니다. 아이디와 비밀번호(앱 비밀번호)를 확인하세요.", r->p ? r->p : "");
    return ok;
}

/* 1 sent, 0 not sent, -1 nobody knows: the connection broke after the whole mail had gone out */
static int smtp_send(const ACCOUNT* a, const NEWMAIL* m, const BUF* mail)
{
    BUF r = {0, 0, 0, 0}, body = {0, 0, 0, 0};
    const ADDR* list[3] = {m->to, m->cc, m->bcc};
    int count[3] = {m->tos, m->ccs, m->bccs}, result = 0, direct = a->smtpPort == SMTP_TLS_PORT;
    char s[200];
    g_smtp.pos = g_smtp.len = 0;
    if (!net_open(&g_smtp.net, a->smtp, a->smtpPort, direct, &g_stop, g_err, sizeof(g_err))) return 0;
    if (smtp_answer(&r) / 100 != 2) { fail_with("메일 서버(SMTP)가 아닙니다.", r.p ? r.p : ""); goto done; }
    if (!smtp_say(&r, "EHLO [127.0.0.1]", "", 2)) { fail_with("서버가 거절했습니다.", r.p ? r.p : ""); goto done; }
    if (!direct)
    {
        if (!has_word(r.p, "STARTTLS") || !smtp_say(&r, "STARTTLS", "", 2)) { fail("서버가 보안 연결을 지원하지 않아 보내지 않았습니다."); goto done; }
        if (g_smtp.pos < g_smtp.len) { fail("서버의 대답이 이상해 보내지 않았습니다."); goto done; }       /* text slipped in before the encryption */
        if (!net_start_tls(&g_smtp.net, a->smtp, g_err, sizeof(g_err))) goto done;
        if (!smtp_say(&r, "EHLO [127.0.0.1]", "", 2)) { fail_with("서버가 거절했습니다.", r.p ? r.p : ""); goto done; }
    }
    if (!smtp_login(a, &r)) goto done;
    snprintf(s, sizeof(s), "%s>", m->from.addr);
    if (!smtp_say(&r, "MAIL FROM:<", s, 2)) { fail_with("보내는 주소를 서버가 거절했습니다.", r.p ? r.p : ""); goto done; }
    for (int k = 0; k < 3; ++k) for (int i = 0; i < count[k]; ++i)
    {
        snprintf(s, sizeof(s), "%s>", list[k][i].addr);
        if (!smtp_say(&r, "RCPT TO:<", s, 2))
        {
            snprintf(s, sizeof(s), "받는 사람을 서버가 거절했습니다: %.100s. 아무에게도 보내지 않았습니다.", list[k][i].addr);
            fail_with(s, r.p ? r.p : "");
            goto done;
        }
    }
    if (!smtp_say(&r, "DATA", "", 3)) { fail_with("서버가 메일을 받지 않습니다.", r.p ? r.p : ""); goto done; }
    for (int i = 0; i < mail->n; ++i)                   /* a . at the start of a line is doubled */
    {
        int from = i;
        if (mail->p[i] == '.') buf_ch(&body, '.');
        while (i < mail->n && mail->p[i] != '\n') ++i;
        buf_add(&body, mail->p + from, i < mail->n ? i - from + 1 : i - from);
    }
    if (body.bad) { fail("메모리가 부족합니다."); goto done; }      /* the server drops a mail without its end */
    if (!send_all(&g_smtp.net, body.p, body.n)) { fail(g_stop ? "멈췄습니다. 보내지 않았습니다." : "보내다가 연결이 끊겼습니다. 보내지지 않았습니다."); goto done; }
    if (!net_send(&g_smtp.net, ".\r\n", 3)) { result = -1; goto done; }
    {
        int code = smtp_answer(&r);
        result = code / 100 == 2 ? 1 : code ? 0 : -1;
        if (code && !result) fail_with("서버가 메일을 거절했습니다.", r.p ? r.p : "");
    }
    if (result == 1) smtp_say(&r, "QUIT", "", 2);
done:
    net_close(&g_smtp.net);
    buf_free(&r); buf_free(&body);
    return result;
}
#endif
