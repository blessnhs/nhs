/*
 * torrent_net.h - how jgtorrent finds other clients: HTTP(S) and UDP trackers, and DHT (BEP 5).
 */
#ifndef TORRENT_NET_H
#define TORRENT_NET_H
#include "tls_client.h"

typedef struct { char *name, **aliases; short type, len; char** addrs; } HOSTENT;
DLLIMP HOSTENT* gethostbyname(const char* name);
DLLIMP DWORD    inet_addr(const char* s);

static int resolve(const char* host, DWORD* ip)
{
    static int busy;
    int ok = 1;
    if ((*ip = inet_addr(host)) != 0xFFFFFFFFU) return 1;
    while (__atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE)) Sleep(5);       /* the answer is in a shared buffer */
    HOSTENT* h = gethostbyname(host);
    if (h && h->addrs && h->addrs[0]) memcpy(ip, h->addrs[0], 4); else ok = 0;
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
    return ok && *ip;
}

typedef struct { char scheme[8], host[128], path[1600]; int port; } URL;

static int url_split(const char* s, URL* u)
{
    int n = 0;
    memset(u, 0, sizeof(*u));
    while (*s && *s != ':' && n < 7) u->scheme[n++] = low(*s++);
    if (s[0] != ':' || s[1] != '/' || s[2] != '/') return 0;
    s += 3;
    for (n = 0; *s && *s != ':' && *s != '/' && *s != '?' && *s != '#'; ++s)
    {
        BYTE c = (BYTE)*s;
        if (n >= 127 || c <= 32 || c >= 127 || c == '@') return 0;
        u->host[n++] = (char)c;
    }
    u->port = same_text(u->scheme, "https") ? 443 : 80;
    if (*s == ':') for (u->port = 0, ++s; *s >= '0' && *s <= '9' && u->port < 70000; ++s) u->port = u->port * 10 + *s - '0';
    n = 0;
    if (*s != '/') u->path[n++] = '/';
    while (*s && *s != '#') { if (n >= 1598 || (BYTE)*s <= 32) return 0; u->path[n++] = *s++; }
    return u->host[0] && u->port > 0 && u->port < 65536;
}

/* ---------------------------------------------------------------- HTTP(S) */
static int raw_recv(int fd, BYTE* buf, int len)         /* bytes, 0 nothing yet, -1 closed */
{
    POLLFD_T f = { (unsigned long long)fd, 0x0110, 0 };
    int n = recv(fd, (char*)buf, len, 0);
    if (n) return n;
    return WSAPoll(&f, 1, 0) > 0 && (f.revents & 0x0002) && !(f.revents & 0x0100) ? -1 : 0;
}
static int io_send(void* ctx, const tls_u8* buf, int len)
{
    int done = 0;
    DWORD start = GetTickCount();
    while (done < len && !g_quit)
    {
        int n = JgSockSend((int)(long long)ctx, (const char*)buf + done, len - done);
        if (n < 0 || (!n && GetTickCount() - start > 8000)) return -1;
        if (!n) Sleep(1);
        done += n;
    }
    return done;
}
static int io_recv(void* ctx, tls_u8* buf, int len, tls_u32 ms)
{
    DWORD start = GetTickCount();
    while (1)
    {
        int n = raw_recv((int)(long long)ctx, buf, len);
        if (n) return n;
        if (!ms) return TLS_ERR_WOULDBLOCK;
        if (GetTickCount() - start >= ms) return -1;
        Sleep(1);
    }
}
static tls_u32 io_tick(void) { return GetTickCount(); }

/* Clock for the certificates; one that is obviously wrong counts as none */
static tls_u64 unix_now(void)
{
    static const WORD before[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    SYSTEMTIME t;
    memset(&t, 0, sizeof(t));
    GetLocalTime(&t);
    if (t.year < 2026 || t.year > 2040 || t.month < 1 || t.month > 12) return 0;
    tls_u64 days = (tls_u64)(t.year - 1970) * 365 + (t.year - 1969) / 4 + before[t.month - 1] + t.day - 1 + (t.month > 2 && t.year % 4 == 0);
    return ((days * 24 + t.hour) * 60 + t.minute) * 60 + t.second;
}

static const char* header_value(const char* head, const char* name)
{
    int n = (int)strlen(name);
    for (const char* p = head; *p; ++p)
    {
        int i = 0;
        if (p != head && p[-1] != '\n') continue;
        while (i < n && low(p[i]) == name[i]) ++i;
        if (i == n && p[i] == ':') { p += i + 1; while (*p == ' ') ++p; return p; }
    }
    return 0;
}

/* The body of an answer, at most 1 MB. 0 and a text in msg when it did not work.
 * head2: more lines for the header, for devices at home: no other place is followed then. post: what to send. */
static int http_ask(const char* address, const char* head2, const OUTBUF* post, OUTBUF* out, char* msg, int cap)
{
    char url[1800], err[180];
    str_copy(url, address, sizeof(url));
    for (int hop = 0; hop < 4; ++hop)
    {
        URL u;
        DWORD ip, start = GetTickCount();
        SOCKADDR_IN a;
        DWORD on = 1;
        OUTBUF raw;
        memset(&raw, 0, sizeof(raw));
        if (!url_split(url, &u) || (!same_text(u.scheme, "http") && !same_text(u.scheme, "https"))) { str_copy(msg, "주소가 잘못되었습니다", cap); return 0; }
        if (!resolve(u.host, &ip)) { str_copy(msg, "주소를 찾을 수 없습니다", cap); return 0; }
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        address_in(&a, ip, swap16((WORD)u.port));
        if (fd <= 0 || connect(fd, &a, sizeof(a))) { if (fd > 0) closesocket(fd); str_copy(msg, "연결할 수 없습니다", cap); return 0; }
        ioctlsocket(fd, (int)FIONBIO, &on);
        TLS_CONN* tls = 0;
        if (same_text(u.scheme, "https"))
        {
            TLS_IO io = { io_send, io_recv, io_tick, (void*)(long long)fd };
            if (!(tls = tls_connect(&io, u.host, 10000, err, sizeof(err)))) { closesocket(fd); snprintf(msg, (QWORD)cap, "보안 연결 실패: %.40s", err); return 0; }
        }
        OUTBUF req;
        char port[16];
        memset(&req, 0, sizeof(req));
        snprintf(port, sizeof(port), ":%d", u.port);
        ob_text(&req, post ? "POST " : "GET "); ob_text(&req, u.path); ob_text(&req, " HTTP/1.1\r\nHost: "); ob_text(&req, u.host);
        if (u.port != 80 && u.port != 443) ob_text(&req, port);
        ob_text(&req, "\r\nUser-Agent: JGTorrent/1.0\r\nAccept: */*\r\nConnection: close\r\n");
        if (head2) ob_text(&req, head2);
        if (post) { ob_text(&req, "Content-Type: text/xml; charset=\"utf-8\"\r\nContent-Length: "); ob_num(&req, post->len); ob_text(&req, "\r\n"); }
        ob_text(&req, "\r\n");
        if (post) ob_add(&req, post->p, post->len);
        int ok = !req.bad && (tls ? tls_write(tls, req.p, (int)req.len) : io_send((void*)(long long)fd, req.p, (int)req.len)) == (int)req.len;
        ob_free(&req);

        /* everything until the end, the length or the time is over */
        DWORD head = 0, want = 0xFFFFFFFFU;
        int chunked = 0;
        while (ok && !g_quit && raw.len < 1024 * 1024 + 16384)
        {
            BYTE part[4096];
            int n = tls ? tls_read_nb(tls, part, sizeof(part)) : raw_recv(fd, part, sizeof(part));
            if (!n && !tls) n = TLS_ERR_WOULDBLOCK;
            if (n == TLS_ERR_WOULDBLOCK) { if (GetTickCount() - start > 20000) break; Sleep(1); continue; }
            if (n <= 0) break;
            ob_add(&raw, part, (DWORD)n);
            for (DWORD i = raw.len - (DWORD)n > 3 ? raw.len - (DWORD)n - 3 : 0; !head && i + 3 < raw.len; ++i)
                if (!memcmp(raw.p + i, "\r\n\r\n", 4))
                {
                    head = i + 4;
                    raw.p[i + 2] = 0;                   /* end of the text of the header */
                    const char* v = header_value((const char*)raw.p, "content-length");
                    if (v) for (want = 0; *v >= '0' && *v <= '9' && want < 100000000; ++v) want = want * 10 + (DWORD)(*v - '0');
                    v = header_value((const char*)raw.p, "transfer-encoding");
                    chunked = v && low(*v) == 'c';
                }
            if (head && !chunked && raw.len - head >= want) break;
            if (head && chunked && raw.len >= head + 5 && !memcmp(raw.p + raw.len - 5, "0\r\n\r\n", 5)) break;
        }
        if (tls) tls_close(tls);
        closesocket(fd);
        if (!head || raw.bad) { ob_free(&raw); str_copy(msg, "응답이 없습니다", cap); return 0; }
        int status = 0;
        for (const BYTE* p = raw.p + 9; raw.len > 12 && *p >= '0' && *p <= '9' && status < 1000; ++p) status = status * 10 + *p - '0';
        const char* to = header_value((const char*)raw.p, "location");
        if (status >= 300 && status < 400 && to && !head2)
        {
            char next[1800];
            int n = 0;
            if (*to == '/') n = snprintf(next, sizeof(next), "%s://%s:%d", u.scheme, u.host, u.port);
            while (*to > 32 && n < 1799) next[n++] = *to++;
            next[n] = 0;
            str_copy(url, next, sizeof(url));
            ob_free(&raw);
            continue;
        }
        if (chunked)
        {
            DWORD r = head;
            while (r < raw.len)
            {
                DWORD n = 0;
                for (int d = 0; r < raw.len && hex_val(raw.p[r]) >= 0 && d < 7; ++r, ++d) n = n * 16 + (DWORD)hex_val(raw.p[r]);
                while (r < raw.len && raw.p[r] != '\n') ++r;
                ++r;
                if (!n || r >= raw.len) break;
                if (n > raw.len - r) n = raw.len - r;
                ob_add(out, raw.p + r, n);
                r += n + 2;
            }
        }
        else ob_add(out, raw.p + head, raw.len - head < want ? raw.len - head : want);
        ob_free(&raw);
        if (status != 200 && !(out->len && out->p[0] == 'd')) { snprintf(msg, (QWORD)cap, "서버 응답 %d", status); return 0; }
        return !out->bad;
    }
    str_copy(msg, "이동이 너무 많습니다", cap);
    return 0;
}

static int http_get(const char* address, OUTBUF* out, char* msg, int cap) { return http_ask(address, 0, 0, out, msg, cap); }

/* ---------------------------------------------------------------- trackers */
typedef struct {
    int   tid, index, event;                /* event as in BEP 15: 0 none, 1 completed, 2 started, 3 stopped */
    char  url[URL_CAP];
    BYTE  hash[20];
    QWORD up, down, left;
    int   ok, interval, seeds, leechers;
    char  msg[72];
    BYTE  peers[1200]; DWORD peerLen;       /* 6 bytes each */
} ASK;

typedef struct STOPMSG { struct STOPMSG* next; ASK a; } STOPMSG;
static STOPMSG* g_stops;
static int      g_asking;

static void percent(OUTBUF* o, const BYTE* s, int n)
{
    for (int i = 0; i < n; ++i)
    {
        char t[4] = { '%', "0123456789ABCDEF"[s[i] >> 4], "0123456789ABCDEF"[s[i] & 15], 0 };
        ob_text(o, t);
    }
}

static void ask_http(ASK* a)
{
    static const char* const names[4] = { "", "&event=completed", "&event=started", "&event=stopped" };
    OUTBUF q, body;
    memset(&q, 0, sizeof(q)); memset(&body, 0, sizeof(body));
    ob_text(&q, a->url);
    int mark = 0;
    for (const char* p = a->url; *p; ++p) mark |= *p == '?';
    ob_text(&q, mark ? "&info_hash=" : "?info_hash="); percent(&q, a->hash, 20);
    ob_text(&q, "&peer_id="); percent(&q, g_peerId, 20);
    ob_text(&q, "&port="); ob_num(&q, g_set.port);
    ob_text(&q, "&uploaded="); ob_num(&q, (long long)a->up);
    ob_text(&q, "&downloaded="); ob_num(&q, (long long)a->down);
    ob_text(&q, "&left="); ob_num(&q, (long long)a->left);
    ob_text(&q, "&compact=1&numwant="); ob_num(&q, a->event == 3 ? 0 : 100);
    ob_text(&q, names[a->event]);
    ob_add(&q, "", 1);
    int ok = !q.bad && http_get((const char*)q.p, &body, a->msg, sizeof(a->msg));
    ob_free(&q);
    const BYTE *end = body.p + body.len, *s;
    DWORD n;
    if (ok && (!body.len || body.p[0] != 'd' || !bc_skip(body.p, end, 0))) { str_copy(a->msg, "이해할 수 없는 응답", sizeof(a->msg)); ok = 0; }
    if (ok && (s = bc_str(bc_get(body.p, end, "failure reason"), &n))) { to_text(s, n > 60 ? 60 : n, a->msg, sizeof(a->msg)); ok = 0; }
    if (ok)
    {
        a->ok = 1;
        a->interval = (int)bc_int(bc_get(body.p, end, "interval"), 1800);
        a->seeds = (int)bc_int(bc_get(body.p, end, "complete"), -1);
        a->leechers = (int)bc_int(bc_get(body.p, end, "incomplete"), -1);
        const BYTE* list = bc_get(body.p, end, "peers");
        if ((s = bc_str(list, &n))) { a->peerLen = n > sizeof(a->peers) ? sizeof(a->peers) : n - n % 6; memcpy(a->peers, s, a->peerLen); }
        else for (const BYTE* e = bc_first(list, 'l'); e && a->peerLen + 6 <= sizeof(a->peers); e = bc_next(e, end))
        {
            char host[20];
            long long port = bc_int(bc_get(e, end, "port"), 0);
            s = bc_str(bc_get(e, end, "ip"), &n);
            if (!s || n > 15 || port < 1 || port > 65535) continue;
            memcpy(host, s, n); host[n] = 0;
            DWORD ip = inet_addr(host);
            WORD be = swap16((WORD)port);
            if (ip == 0xFFFFFFFFU) continue;
            memcpy(a->peers + a->peerLen, &ip, 4); memcpy(a->peers + a->peerLen + 4, &be, 2);
            a->peerLen += 6;
        }
    }
    ob_free(&body);
}

/* Sends and waits for the answer with our number in it */
static int udp_talk(int fd, const SOCKADDR_IN* to, const BYTE* q, int qLen, BYTE* r, int cap, int tries)
{
    for (int k = 0; k < tries && !g_quit; ++k)
    {
        DWORD start = GetTickCount();
        sendto(fd, (const char*)q, qLen, 0, to, sizeof(*to));
        while (GetTickCount() - start < 4000U && !g_quit)
        {
            SOCKADDR_IN from;
            int fl = sizeof(from), n = recvfrom(fd, (char*)r, cap, 0, &from, &fl);
            if (n >= 8 && from.ip == to->ip && !memcmp(r + 4, q + 12, 4)) return n;
            if (n <= 0) Sleep(1);
        }
    }
    return 0;
}

static void ask_udp(ASK* a)
{
    URL u;
    DWORD ip;
    SOCKADDR_IN to;
    BYTE q[98], r[1400];
    int tries = a->event == 3 ? 1 : 3, n;
    if (!url_split(a->url, &u) || !resolve(u.host, &ip)) { str_copy(a->msg, "주소를 찾을 수 없습니다", sizeof(a->msg)); return; }
    address_in(&to, ip, swap16((WORD)u.port));
    int fd = sock_open(SOCK_DGRAM);
    if (fd < 0) return;
    str_copy(a->msg, "응답이 없습니다", sizeof(a->msg));
    put32(q, 0x417); put32(q + 4, 0x27101980U); put32(q + 8, 0); put32(q + 12, rnd());
    n = udp_talk(fd, &to, q, 16, r, sizeof(r), tries);
    if (n >= 16 && be32(r) == 0)
    {
        memcpy(q, r + 8, 8);
        put32(q + 8, 1); put32(q + 12, rnd());
        memcpy(q + 16, a->hash, 20); memcpy(q + 36, g_peerId, 20);
        put32(q + 56, (DWORD)(a->down >> 32)); put32(q + 60, (DWORD)a->down);
        put32(q + 64, (DWORD)(a->left >> 32)); put32(q + 68, (DWORD)a->left);
        put32(q + 72, (DWORD)(a->up >> 32));   put32(q + 76, (DWORD)a->up);
        put32(q + 80, (DWORD)a->event);
        put32(q + 84, 0);
        memcpy(q + 88, g_peerId + 12, 4);
        put32(q + 92, a->event == 3 ? 0 : 100);
        q[96] = (BYTE)(g_set.port >> 8); q[97] = (BYTE)g_set.port;
        n = udp_talk(fd, &to, q, 98, r, sizeof(r), tries);
        if (n >= 20 && be32(r) == 1)
        {
            a->ok = 1;
            a->interval = (int)(be32(r + 8) & 0x7FFFFFFF);
            a->leechers = (int)be32(r + 12); a->seeds = (int)be32(r + 16);
            a->peerLen = (DWORD)(n - 20) - (DWORD)(n - 20) % 6;
            if (a->peerLen > sizeof(a->peers)) a->peerLen = sizeof(a->peers);
            memcpy(a->peers, r + 20, a->peerLen);
        }
        else if (n > 8 && be32(r) == 3) to_text(r + 8, (DWORD)(n - 8 > 60 ? 60 : n - 8), a->msg, sizeof(a->msg));
    }
    closesocket(fd);
}

static void ask_fill(ASK* a, const TORRENT* t, int index, int event)
{
    memset(a, 0, sizeof(*a));
    a->tid = t->id; a->index = index; a->event = event;
    str_copy(a->url, t->tr[index].url, URL_CAP);
    memcpy(a->hash, t->hash, 20);
    a->up = t->up; a->down = t->down;
    a->left = t->have ? t->left : 1;                    /* not known yet, but not nothing */
}

/* Called with the lock held: tell the trackers that knew us */
static void t_stopped(TORRENT* t)
{
    for (int i = 0; i < t->trCount; ++i)
    {
        if (!t->tr[i].asked) continue;
        STOPMSG* s = (STOPMSG*)zalloc(sizeof(STOPMSG));
        t->tr[i].asked = 0;
        if (!s) return;
        ask_fill(&s->a, t, i, 3);
        s->next = g_stops; g_stops = s;
    }
}

static DWORD tracker_main(void* arg)
{
    ASK* a = (ASK*)malloc(sizeof(ASK));
    (void)arg;
    while (a)
    {
        int go = 0;
        DWORD now = GetTickCount();
        lock();
        if (g_stops) { STOPMSG* s = g_stops; g_stops = s->next; *a = s->a; free(s); go = 1; }
        for (int k = 0; k < g_tCount && !go && !g_quit; ++k)
        {
            TORRENT* t = g_t[k];
            if (t->state != TS_RUN && t->state != TS_META) continue;
            for (int i = 0; i < t->trCount && !go; ++i)
            {
                TRACKER* r = &t->tr[i];
                if (r->busy || !due(now, r->next)) continue;
                r->busy = go = 1;
                ask_fill(a, t, i, !r->asked ? 2 : r->done ? 1 : 0);
            }
        }
        g_asking += go;
        unlock();
        if (!go) { Sleep(20); continue; }
        if (!memcmp(a->url, "udp:", 4)) ask_udp(a); else ask_http(a);
        lock();
        --g_asking;
        TORRENT* t = a->event == 3 ? 0 : t_find(a->tid);
        if (t && a->index < t->trCount && !memcmp(t->tr[a->index].url, a->url, strlen(a->url)))
        {
            TRACKER* r = &t->tr[a->index];
            int wait;
            r->busy = 0;
            if (a->ok)
            {
                r->asked = 1; r->fails = 0;
                r->seeds = a->seeds; r->leechers = a->leechers;
                snprintf(r->msg, sizeof(r->msg), "작동 중");
                wait = a->interval < 60 ? 60 : a->interval > 7200 ? 7200 : a->interval;
                if (t->state == TS_RUN || t->state == TS_META) cand_list(t, a->peers, a->peerLen);
                if (a->event == 1) r->done = 0;
                if (a->peerLen < 60 && t->left && wait > 300) wait = 300;       /* only a few clients: look again soon */
            }
            else
            {
                if (r->fails < 6) ++r->fails;
                str_copy(r->msg, a->msg[0] ? a->msg : "실패", sizeof(r->msg));
                wait = 30 << r->fails;
            }
            r->interval = wait;
            r->next = GetTickCount() + (DWORD)wait * 1000;
        }
        unlock();
    }
    return 0;
}

/* --------------------------------------------------------------------- DHT
 * We keep some hundred nodes, search with one lookup at a time and answer the questions of others. */
#define NODES   320
#define SHORT   48

typedef struct { BYTE id[20]; DWORD ip, seen; WORD port; BYTE fails; } NODE;
typedef struct { BYTE id[20]; DWORD ip, tick; WORD port; BYTE st, tokLen, tok[40]; } STEP;     /* st: 0 new, 1 asked, 2 answered, 3 silent */

static struct {
    int   fd, tid, count, found;
    BYTE  id[20], target[20], secret[8];
    NODE  node[NODES]; int nodes;
    STEP  step[SHORT];
    WORD  serial;
    DWORD started, lastSend, refresh, saved, bootAt;
    DWORD hintIp[8]; WORD hintPort[8]; int hints;
} g_dht = { .fd = -1 };

static void dht_hint(DWORD ip, WORD port) { if (g_dht.hints < 8) { g_dht.hintIp[g_dht.hints] = ip; g_dht.hintPort[g_dht.hints++] = port; } }

static int closer(const BYTE* a, const BYTE* b, const BYTE* target)
{
    for (int i = 0; i < 20; ++i) { BYTE x = a[i] ^ target[i], y = b[i] ^ target[i]; if (x != y) return x < y; }
    return 0;
}

static void dht_send(DWORD ip, WORD port, OUTBUF* o)
{
    SOCKADDR_IN to;
    address_in(&to, ip, port);
    if (!o->bad && o->len) sendto(g_dht.fd, (const char*)o->p, (int)o->len, 0, &to, sizeof(to));
    g_dht.lastSend = GetTickCount();
    ob_free(o);
}

/* tag: what comes back with the answer. 'p' ping, 'a' announce, 's' step of the lookup */
static void dht_ask(DWORD ip, WORD port, const char* what, char tag, int index, const STEP* token)
{
    OUTBUF o;
    BYTE t[4] = { (BYTE)tag, (BYTE)index, (BYTE)(g_dht.serial >> 8), (BYTE)g_dht.serial };
    memset(&o, 0, sizeof(o));
    ob_text(&o, "d1:ad"); ob_key(&o, "id"); ob_str(&o, g_dht.id, 20);
    if (token) ob_text(&o, "12:implied_porti0e");
    if (what[0] == 'f') { ob_key(&o, "target"); ob_str(&o, g_dht.target, 20); }
    if (what[0] == 'g' || token) { ob_key(&o, "info_hash"); ob_str(&o, g_dht.target, 20); }
    if (token) { ob_int(&o, "port", g_set.port); ob_key(&o, "token"); ob_str(&o, token->tok, token->tokLen); }
    ob_text(&o, "e1:q"); ob_str(&o, what, (DWORD)strlen(what));
    ob_text(&o, "1:t"); ob_str(&o, t, 4); ob_text(&o, "1:y1:qe");
    dht_send(ip, port, &o);
}

static void node_seen(const BYTE* id, DWORD ip, WORD port)
{
    int at = -1;
    if (!port || !memcmp(id, g_dht.id, 20)) return;
    for (int i = 0; i < g_dht.nodes; ++i) if (g_dht.node[i].ip == ip) { at = i; break; }
    if (at < 0 && g_dht.nodes < NODES) at = g_dht.nodes++;
    if (at < 0) for (int i = 0; i < NODES; ++i)         /* full: in place of a silent one, else of the oldest */
        if (at < 0 || g_dht.node[i].fails > g_dht.node[at].fails || (g_dht.node[i].fails == g_dht.node[at].fails && (int)(g_dht.node[i].seen - g_dht.node[at].seen) < 0)) at = i;
    NODE* n = &g_dht.node[at];
    memcpy(n->id, id, 20);
    n->ip = ip; n->port = port; n->fails = 0; n->seen = GetTickCount();
}

static void step_add(const BYTE* id, DWORD ip, WORD port)
{
    const BYTE* b = (const BYTE*)&ip;
    int at = 0;
    if (!ip || !port || b[0] == 0 || b[0] >= 224 || (b[0] == 127 && !LOOPBACK_OK) || !memcmp(id, g_dht.id, 20)) return;
    for (int i = 0; i < g_dht.count; ++i) if (g_dht.step[i].ip == ip && g_dht.step[i].port == port) return;
    while (at < g_dht.count && !closer(id, g_dht.step[at].id, g_dht.target)) ++at;
    if (at >= SHORT) return;
    if (g_dht.count == SHORT) --g_dht.count;
    memmove(&g_dht.step[at + 1], &g_dht.step[at], (QWORD)(g_dht.count - at) * sizeof(STEP));
    ++g_dht.count;
    memset(&g_dht.step[at], 0, sizeof(STEP));
    memcpy(g_dht.step[at].id, id, 20);
    g_dht.step[at].ip = ip; g_dht.step[at].port = port;
}

static void dht_lookup(int tid, const BYTE* target)
{
    g_dht.tid = tid;
    memcpy(g_dht.target, target, 20);
    ++g_dht.serial;
    g_dht.count = g_dht.found = 0;
    g_dht.started = GetTickCount();
    for (int i = 0; i < g_dht.nodes; ++i) if (g_dht.node[i].fails < 3) step_add(g_dht.node[i].id, g_dht.node[i].ip, g_dht.node[i].port);
}

static void token_for(DWORD ip, BYTE out[8])
{
    BYTE b[12], h[20];
    memcpy(b, g_dht.secret, 8); memcpy(b + 8, &ip, 4);
    sha1(b, 12, h);
    memcpy(out, h, 8);
}

static void dht_answer(const BYTE* m, const BYTE* end, const SOCKADDR_IN* from)
{
    DWORD n, tn, qn;
    const BYTE *t = bc_str(bc_get(m, end, "t"), &tn), *q = bc_str(bc_get(m, end, "q"), &qn), *a = bc_get(m, end, "a");
    const BYTE* id = a ? bc_str(bc_get(a, end, "id"), &n) : 0;
    if (!t || tn > 32 || !q || !id || n != 20) return;
    OUTBUF o;
    memset(&o, 0, sizeof(o));
    ob_text(&o, "d1:rd"); ob_key(&o, "id"); ob_str(&o, g_dht.id, 20);
    int get = qn == 9 && !memcmp(q, "get_peers", 9), find = qn == 9 && !memcmp(q, "find_node", 9);
    if (get || find)
    {
        const BYTE* target = bc_str(bc_get(a, end, get ? "info_hash" : "target"), &n);
        BYTE list[8 * 26], tok[8];
        int used[8], c = 0;
        if (!target || n != 20) { ob_free(&o); return; }
        while (c < 8)
        {
            int best = -1;
            for (int i = 0; i < g_dht.nodes; ++i)
            {
                int taken = g_dht.node[i].fails > 1;
                for (int k = 0; k < c; ++k) taken |= used[k] == i;
                if (!taken && (best < 0 || closer(g_dht.node[i].id, g_dht.node[best].id, target))) best = i;
            }
            if (best < 0) break;
            used[c] = best;
            memcpy(list + c * 26, g_dht.node[best].id, 20); memcpy(list + c * 26 + 20, &g_dht.node[best].ip, 4); memcpy(list + c * 26 + 24, &g_dht.node[best].port, 2);
            ++c;
        }
        ob_key(&o, "nodes"); ob_str(&o, list, (DWORD)c * 26);
        if (get)
        {
            token_for(from->ip, tok);
            ob_key(&o, "token"); ob_str(&o, tok, 8);
            lock();
            TORRENT* x = t_by_hash(target);
            int open = 0;
            for (int i = 0; x && !x->m.isPrivate && i < g_pCount && open < 40; ++i)
            {
                BYTE p[6];
                if (g_p[i]->t != x || g_p[i]->st != P_OPEN || !g_p[i]->listenPort) continue;
                if (!open++) { ob_key(&o, "values"); ob_text(&o, "l"); }
                memcpy(p, &g_p[i]->ip, 4); memcpy(p + 4, &g_p[i]->listenPort, 2);
                ob_str(&o, p, 6);
            }
            if (open) ob_text(&o, "e");
            unlock();
        }
    }
    else if (qn == 13 && !memcmp(q, "announce_peer", 13))
    {
        const BYTE* hash = bc_str(bc_get(a, end, "info_hash"), &n);
        BYTE tok[8];
        DWORD kn;
        const BYTE* k = bc_str(bc_get(a, end, "token"), &kn);
        long long port = bc_int(bc_get(a, end, "implied_port"), 0) ? swap16(from->port) : bc_int(bc_get(a, end, "port"), 0);
        token_for(from->ip, tok);
        if (hash && n == 20 && k && kn == 8 && !memcmp(k, tok, 8) && port > 0 && port < 65536)
        {
            lock();
            TORRENT* x = t_by_hash(hash);
            if (x && !x->m.isPrivate) cand_add(x, from->ip, swap16((WORD)port));
            unlock();
        }
    }
    ob_text(&o, "e1:t"); ob_str(&o, t, tn); ob_text(&o, "1:y1:re");
    dht_send(from->ip, from->port, &o);
    if (g_dht.nodes < NODES) node_seen(id, from->ip, from->port);
}

static void dht_reply(const BYTE* m, const BYTE* end, const SOCKADDR_IN* from)
{
    DWORD n, tn;
    const BYTE *t = bc_str(bc_get(m, end, "t"), &tn), *r = bc_get(m, end, "r"), *id = r ? bc_str(bc_get(r, end, "id"), &n) : 0, *s;
    if (!t || tn != 4 || !id || n != 20) return;
    if ((t[0] != 's' && t[0] != 'p' && t[0] != 'a')) return;
    if (t[0] == 's')
    {
        STEP* x = 0;
        if (t[2] != (BYTE)(g_dht.serial >> 8) || t[3] != (BYTE)g_dht.serial) return;    /* an earlier lookup */
        for (int i = 0; i < g_dht.count; ++i) if (g_dht.step[i].ip == from->ip && g_dht.step[i].port == from->port && g_dht.step[i].st) x = &g_dht.step[i];
        if (!x) return;
        x->st = 2;
        if ((s = bc_str(bc_get(r, end, "token"), &n)) && n <= sizeof(x->tok)) { memcpy(x->tok, s, n); x->tokLen = (BYTE)n; }
        lock();
        TORRENT* tor = t_find(g_dht.tid);
        for (const BYTE* v = tor && (tor->state == TS_RUN || tor->state == TS_META) ? bc_first(bc_get(r, end, "values"), 'l') : 0; v; v = bc_next(v, end))
            if ((s = bc_str(v, &n)) && n == 6) { cand_list(tor, s, 6); ++g_dht.found; }
        unlock();
        if ((s = bc_str(bc_get(r, end, "nodes"), &n)))
            for (; n >= 26; s += 26, n -= 26) { DWORD ip; WORD port; memcpy(&ip, s + 20, 4); memcpy(&port, s + 24, 2); step_add(s, ip, port); }
    }
    node_seen(id, from->ip, from->port);
}

/* Goes on with the lookup. 0: finished */
static int dht_step(DWORD now)
{
    int open = 0, next = -1, good = 0;
    for (int i = 0; i < g_dht.count; ++i)
    {
        STEP* s = &g_dht.step[i];
        if (s->st == 1 && (int)(now - s->tick) > 2500)
        {
            s->st = 3;
            for (int k = 0; k < g_dht.nodes; ++k) if (g_dht.node[k].ip == s->ip) ++g_dht.node[k].fails;
        }
        if (s->st == 1) ++open;
        if (s->st == 2) ++good;
        if (!s->st && next < 0 && good < 8) next = i;
    }
    if (next < 0 && !open) return 0;
    if ((int)(now - g_dht.started) > 60000) return 0;
    if (next >= 0 && open < 4 && (int)(now - g_dht.lastSend) >= 15)
    {
        STEP* s = &g_dht.step[next];
        s->st = 1; s->tick = now;
        dht_ask(s->ip, s->port, g_dht.tid ? "get_peers" : "find_node", 's', 0, 0);
    }
    return 1;
}

static void dht_boot(void)
{
    static const char* const known[] = { "router.bittorrent.com:6881", "dht.transmissionbt.com:6881", "router.utorrent.com:6881", "dht.libtorrent.org:25401" };
    for (int i = -1; i < 4 && !g_quit; ++i)
    {
        char host[128];
        const char* s = i < 0 ? g_set.bootstrap : known[i];
        int n = 0, port = 0;
        DWORD ip;
        BYTE far[20];
        if (!*s) continue;
        while (*s && *s != ':' && n < 127) host[n++] = *s++;
        host[n] = 0;
        if (*s == ':') while (*++s >= '0' && *s <= '9' && port < 65536) port = port * 10 + *s - '0';
        if (!resolve(host, &ip)) continue;
        for (int k = 0; k < 20; ++k) far[k] = (BYTE)~g_dht.target[k];
        far[19] ^= (BYTE)(i + 1);
        step_add(far, ip, swap16((WORD)port));
        if (g_set.bootstrap[0]) break;
    }
}

static void dht_file(int save)
{
    char path[PATH_CAP];
    DWORD n;
    snprintf(path, sizeof(path), "%sdata/dht.dat", g_dataDir);
    if (!save)
    {
        BYTE* f = file_load(path, 65536, &n);
        if (f && n >= 24 && !memcmp(f, "JGD1", 4))
        {
            memcpy(g_dht.id, f + 4, 20);
            for (DWORD i = 24; i + 26 <= n; i += 26) { DWORD ip; WORD port; memcpy(&ip, f + i + 20, 4); memcpy(&port, f + i + 24, 2); node_seen(f + i, ip, port); }
        }
        if (f) free(f);
        return;
    }
    OUTBUF o;
    memset(&o, 0, sizeof(o));
    ob_text(&o, "JGD1"); ob_add(&o, g_dht.id, 20);
    for (int i = 0; i < g_dht.nodes; ++i)
        if (!g_dht.node[i].fails) { ob_add(&o, g_dht.node[i].id, 20); ob_add(&o, &g_dht.node[i].ip, 4); ob_add(&o, &g_dht.node[i].port, 2); }
    if (!o.bad) file_save(path, o.p, o.len);
    ob_free(&o);
}

static DWORD dht_main(void* arg)
{
    BYTE* buf = (BYTE*)malloc(2048);
    int active = 0, port = 0;
    (void)arg;
    for (int i = 0; i < 20; ++i) g_dht.id[i] = (BYTE)rnd();
    for (int i = 0; i < 8; ++i) g_dht.secret[i] = (BYTE)rnd();
    dht_file(0);
    g_dht.saved = g_dht.lastSend = GetTickCount();
    while (buf && !g_quit)
    {
        DWORD now = GetTickCount();
        SOCKADDR_IN a;
        int fl = sizeof(a), n;
        if (!g_set.dht || port != g_set.port)
        {
            if (g_dht.fd >= 0) closesocket(g_dht.fd);
            g_dht.fd = -1; port = active = 0;
            if (!g_set.dht) { g_dht.nodes = 0; Sleep(200); continue; }
            g_dht.fd = sock_open(SOCK_DGRAM);
            address_in(&a, 0, swap16((WORD)g_set.port));
            if (g_dht.fd < 0 || bind(g_dht.fd, &a, sizeof(a))) { if (g_dht.fd >= 0) closesocket(g_dht.fd); g_dht.fd = -1; Sleep(2000); continue; }
            port = g_set.port;
            g_dht.refresh = now;
        }
        while ((n = recvfrom(g_dht.fd, (char*)buf, 2048, 0, &a, &fl)) > 0)
        {
            const BYTE *end = buf + n, *y;
            DWORD yn;
            if (buf[0] != 'd' || !bc_skip(buf, end, 0) || !(y = bc_str(bc_get(buf, end, "y"), &yn)) || yn != 1) continue;
            if (*y == 'q') dht_answer(buf, end, &a);
            else if (*y == 'r') dht_reply(buf, end, &a);
        }
        now = GetTickCount();
        if (active)
        {
            if (!dht_step(now))
            {
                int told = 0, wait = g_dht.found ? 600 : g_dht.nodes < 20 ? 20 : 120;
                for (int i = 0; i < g_dht.count && told < 8 && g_dht.tid; ++i)
                    if (g_dht.step[i].st == 2 && g_dht.step[i].tokLen) { dht_ask(g_dht.step[i].ip, g_dht.step[i].port, "announce_peer", 'a', 0, &g_dht.step[i]); ++told; Sleep(5); }
                lock();
                TORRENT* t = t_find(g_dht.tid);
                if (t) t->dhtNext = GetTickCount() + (DWORD)wait * 1000;
                unlock();
                active = 0;
            }
        }
        else
        {
            BYTE target[20];
            int tid = 0, want = 0;
            lock();
            for (int i = 0; i < g_tCount; ++i)
            {
                TORRENT* t = g_t[i];
                if ((t->state != TS_RUN && t->state != TS_META) || t->m.isPrivate) continue;
                want = 1;
                if (!due(now, t->dhtNext) || (tid && (int)(t_find(tid)->dhtNext - t->dhtNext) <= 0)) continue;
                tid = t->id;
                memcpy(target, t->hash, 20);
            }
            unlock();
            if (want && !tid && due(now, g_dht.refresh))    /* look around for our own number to know our neighbours */
            {
                memcpy(target, g_dht.id, 20);
                g_dht.refresh = now + (g_dht.nodes < 50 ? 60000U : 900000U);
                tid = -1;
            }
            if (tid)
            {
                dht_lookup(tid > 0 ? tid : 0, target);
                if (g_dht.count < 8 && (!g_dht.bootAt || (int)(now - g_dht.bootAt) > 15000)) { dht_boot(); g_dht.bootAt = GetTickCount() | 1; g_dht.started = GetTickCount(); }
                active = 1;
            }
            else if (g_dht.hints > 0 && (int)(now - g_dht.lastSend) > 50) { --g_dht.hints; dht_ask(g_dht.hintIp[g_dht.hints], g_dht.hintPort[g_dht.hints], "ping", 'p', 0, 0); }
            else if (g_dht.nodes && (int)(now - g_dht.lastSend) > 20000)   /* is the one we have not heard of the longest still there? */
            {
                int old = 0;
                for (int i = 1; i < g_dht.nodes; ++i) if ((int)(g_dht.node[i].seen - g_dht.node[old].seen) < 0) old = i;
                if (g_dht.node[old].fails > 3) g_dht.node[old] = g_dht.node[--g_dht.nodes];
                else if (want) { ++g_dht.node[old].fails; g_dht.node[old].seen = now; dht_ask(g_dht.node[old].ip, g_dht.node[old].port, "ping", 'p', 0, 0); }
            }
        }
        if (g_dht.nodes > 8 && (int)(now - g_dht.saved) > 600000) { g_dht.saved = now; dht_file(1); }
        Sleep(1);
    }
    if (g_dht.nodes > 8) dht_file(1);
    if (g_dht.fd >= 0) closesocket(g_dht.fd);
    g_dht.fd = -2;                                      /* finished, see engine_end */
    return 0;
}

#include "torrent_nat.h"

/* ------------------------------------------------------------ start and end */
static void engine_begin(void)
{
    char d[PATH_CAP];
    SYSTEMTIME st;
    memset(&st, 0, sizeof(st));
    GetLocalTime(&st);
    g_seed ^= (QWORD)GetTickCount() * 0x9E3779B97F4A7C15ULL ^ ((QWORD)st.second << 40 | (QWORD)st.minute << 48 | (QWORD)st.day << 56) ^ (QWORD)(unsigned long long)&st;
    for (int i = 0; i < 16; ++i) rnd();
    memcpy(g_peerId, "-JG0100-", 8);
    for (int i = 8; i < 20; ++i) g_peerId[i] = (BYTE)"0123456789abcdefghijklmnopqrstuvwxyz"[rnd() % 36];
    snprintf(d, sizeof(d), "%sdata", g_dataDir);
    CreateDirectoryA(d, 0);
    tls_set_clock(unix_now);
    engine_load();
    CreateThread(0, 0, disk_main, 0, 0, 0);
    CreateThread(0, 0, net_main, 0, 0, 0);
    CreateThread(0, 0, dht_main, 0, 0, 0);
    CreateThread(0, 0, nat_main, 0, 0, 0);
    for (int i = 0; i < 5; ++i) CreateThread(0, 0, tracker_main, 0, 0, 0);
}

/* Everything on the disk, trackers told, connections closed */
static void engine_end(void)
{
    DWORD start = GetTickCount();
    lock();
    for (int i = 0; i < g_tCount; ++i) if (g_t[i]->state != TS_GONE) { t_stopped(g_t[i]); g_t[i]->dirty = 1; }
    int wait = g_stops != 0;
    unlock();
    g_nat.end = 1;
    while (!g_nat.gone && GetTickCount() - start < 4000) Sleep(20);
    while (wait && GetTickCount() - start < 4000) { Sleep(20); lock(); wait = g_stops || g_asking; unlock(); }
    g_saveAll = g_quit = 1;
    for (int quiet = 0; quiet < 5 && GetTickCount() - start < 60000; Sleep(5))
    {
        int busy = 0;
        lock();
        for (int i = 0; i < g_tCount; ++i) busy |= g_t[i]->dirty != 0;
        if (g_jobs || !g_diskIdle || busy) quiet = 0; else ++quiet;
        unlock();
    }
    while (g_dht.fd != -2 && GetTickCount() - start < 65000) Sleep(5);
}
#endif
