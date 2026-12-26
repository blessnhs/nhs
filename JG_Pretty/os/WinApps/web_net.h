/*
 * web_net.h - requests that run side by side: pictures, scripts, style sheets, fonts and what scripts ask for.
 *
 * A request waits for its turn (NET_ALL at once, NET_HOST to one server), gets a connection - an idle one or a new one
 * that a thread opens, so that the window never waits for a server - and is then read by net_step(), which the timer
 * calls. net_doc() gives a file of a page; net_ahead() starts to fetch it early. Both share a cache in memory.
 * Included by webbrowser.c after the HTTP functions (single translation unit).
 */
#ifndef __WEB_NET_H__
#define __WEB_NET_H__

#define NET_ALL       32
#define NET_HOST      6
#define NET_IDLE      20000         /* ms without data in the middle of an answer */
#define NET_CACHE     (48 * 1024 * 1024)
#define NET_DOC_KIND  900           /* files fetched ahead */

enum { NET_HEAD = 1, NET_DATA, NET_END };
enum { NET_WAIT = 0, NET_CONNECT, NET_READ };
enum { NET_STREAM = 1, NET_SOCKET = 2, NET_MANUAL = 4, NET_FRESH = 8 };     /* flags of a request */

/* A connection that a thread opens. Who comes second (thread or window) frees it. */
typedef struct {
    int       state;                /* 0 being opened, 1 open, -1 failed, 2 nobody wants it any more */
    char      host[256];
    WORD      port;
    int       isHttps, fd;
    TLS_CONN* tls;
    DWORD     timeoutMs;
    char      err[180];
} NET_CONN;

typedef struct NET_REQ NET_REQ;
typedef void (*NET_CB)(NET_REQ* r, int what);
struct NET_REQ {
    NET_REQ*   next;
    TAB_STATE* tab;
    int        kind, idx, flags, low, dead;
    char      *url, *extra, *ctype;
    BYTE*      body;                /* what is sent; 0: nothing */
    int        bodyLen;
    DWORD      timeoutMs;
    NET_CB     cb;
    void*      user;
    void     (*drop)(void* user);
    /* state */
    int        stage, hops, reused, retried, headOnly, streaming;
    char       host[256];
    WORD       port;
    int        isHttps, fd;
    TLS_CONN*  tls;
    NET_CONN*  conn;
    BYTE*      raw;
    DWORD      cap, total, headerEnd, got, tick, last;
    int        contentLen, isChunked, serverClose, badUnits;
    CHUNK_TRACK ct;
    /* for the callback */
    int        ok;
    HTTP_RESP* resp;
    const BYTE* part;
    int        partLen;
};
static NET_REQ* g_net = 0;
static int      g_netDepth = 0;

/* ---- connections */
static int net_connect(const char* host, WORD port, int isHttps, DWORD timeoutMs, int* fdOut, TLS_CONN** tlsOut, char* err, int errCap)
{
    DWORD ip = 0, nb = 1; SOCKADDR_IN sa; int fd;
    *fdOut = -1; *tlsOut = 0;
    if (!web_dns_resolve(host, &ip)) { snprintf(err, (size_t)errCap, "DNS lookup failed for '%s'", host); return 0; }
    if ((fd = socket(AF_INET, SOCK_STREAM, 0)) < 0) { s_copy(err, "TCP socket() failed", errCap); return 0; }
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET; sa.sin_port = htons(port); sa.sin_addr = ip;
    if (connect(fd, &sa, (int)sizeof(sa)) != 0) { closesocket(fd); snprintf(err, (size_t)errCap, "TCP connect failed: %s:%d", host, (int)port); return 0; }
    ioctlsocket(fd, (int)FIONBIO, &nb);
    if (isHttps)
    {
        TLS_IO io = { ws_tls_send, ws_tls_recv, ws_tls_tick, (void*)(long long)fd };
        if (!(*tlsOut = tls_connect(&io, host, timeoutMs, err, errCap))) { closesocket(fd); return 0; }
    }
    *fdOut = fd;
    return 1;
}

static DWORD net_conn_main(void* arg)
{
    NET_CONN* c = (NET_CONN*)arg;
    int ok = net_connect(c->host, c->port, c->isHttps, c->timeoutMs, &c->fd, &c->tls, c->err, sizeof(c->err));
    if (__atomic_exchange_n(&c->state, ok ? 1 : -1, __ATOMIC_ACQ_REL) == 2) { if (ok) ka_close_conn(c->fd, c->tls); free(c); }
    return 0;
}

static NET_CONN* net_conn_open(const char* host, WORD port, int isHttps, DWORD timeoutMs)
{
    NET_CONN* c = (NET_CONN*)calloc(1, sizeof(NET_CONN)); HANDLE h;
    if (!c) return 0;
    s_copy(c->host, host, sizeof(c->host));
    c->port = port; c->isHttps = isHttps; c->fd = -1; c->timeoutMs = timeoutMs > 15000 ? 15000 : timeoutMs;
    h = CreateThread(0, 0, net_conn_main, c, 0, 0);
    if (h) CloseHandle(h); else net_conn_main(c);
    return c;
}

/* ---- requests */
static char* net_copy(const char* s) { size_t n = s ? strlen(s) + 1 : 0; char* d = n ? (char*)malloc(n) : 0; if (d) memcpy(d, s, n); return d; }

static void net_io_drop(NET_REQ* r)
{
    if (r->conn)
    {
        NET_CONN* c = r->conn; int was = __atomic_exchange_n(&c->state, 2, __ATOMIC_ACQ_REL);
        if (was) { if (was == 1) ka_close_conn(c->fd, c->tls); free(c); }
        r->conn = 0;
    }
    if (r->fd >= 0) ka_close_conn(r->fd, r->tls);
    r->fd = -1; r->tls = 0;
    if (r->raw) { free(r->raw); r->raw = 0; }
}

/* It is taken out of the list when nobody is working on the list */
static void net_kill(NET_REQ* r) { if (!r->dead) { r->dead = 1; net_io_drop(r); } }

static void net_sweep(void)
{
    if (g_netDepth) return;
    for (NET_REQ** p = &g_net; *p; )
    {
        NET_REQ* r = *p;
        if (!r->dead) { p = &r->next; continue; }
        *p = r->next;
        if (r->drop && r->user) r->drop(r->user);
        if (r->resp) { if (r->resp->body) free(r->resp->body); free(r->resp); }
        if (r->url) free(r->url);
        if (r->extra) free(r->extra);
        if (r->ctype) free(r->ctype);
        if (r->body) free(r->body);
        free(r);
    }
}

/* extra: headers, starting with the line of req_from. body is copied. */
static NET_REQ* net_start(TAB_STATE* t, int kind, int idx, const char* url, const char* extra, const char* ctype,
                          const void* body, int bodyLen, int flags, DWORD timeoutMs, NET_CB cb)
{
    NET_REQ *r = (NET_REQ*)calloc(1, sizeof(NET_REQ)), **p = &g_net;
    if (!r) return 0;
    r->tab = t; r->kind = kind; r->idx = idx; r->flags = flags; r->timeoutMs = timeoutMs; r->cb = cb; r->fd = -1;
    r->url = net_copy(url); r->extra = net_copy(extra); r->ctype = net_copy(ctype);
    if (body && (r->body = (BYTE*)malloc((size_t)bodyLen + 1))) { if (bodyLen) memcpy(r->body, body, (size_t)bodyLen); r->body[bodyLen] = 0; r->bodyLen = bodyLen; }
    if (!r->url || (body && !r->body)) { r->dead = 1; }
    r->tick = GetTickCount();
    while (*p) p = &(*p)->next;
    *p = r;
    if (r->dead) { net_sweep(); return 0; }
    return r;
}

static void net_end(NET_REQ* r, int ok, const char* err)
{
    net_io_drop(r);
    if (!r->resp) r->resp = (HTTP_RESP*)calloc(1, sizeof(HTTP_RESP));
    if (r->resp)
    {
        if (err && !r->resp->errorMsg[0]) s_copy(r->resp->errorMsg, err, sizeof(r->resp->errorMsg));
        s_copy(r->resp->finalUrl, r->url, sizeof(r->resp->finalUrl));
    }
    r->ok = ok && r->resp;
    if (r->cb && r->resp) r->cb(r, NET_END);
    r->dead = 1;
}

/* What the method is: the second field of the first line of the headers */
static int net_method(const NET_REQ* r, const char* m)
{
    const char* e = r->extra; int n = (int)strlen(m);
    return e && e[0] == '\1' && e[1] && e[2] == ';' && s_istarts(e + 3, m) && (e[3 + n] == ';' || e[3 + n] == '\r');
}

static int net_send(NET_REQ* r)
{
    int len = 0, sent, isHttps; WORD port; char* path = (char*)malloc(strlen(r->url) + 16); char* req; char host[256];
    if (!path) return 0;
    if (!parse_url(r->url, &isHttps, host, sizeof(host), &port, path, (int)strlen(r->url) + 16)) { free(path); return 0; }
    req = http_build_request(host, port, isHttps, path, (const char*)r->body, r->body ? r->bodyLen : 0, r->ctype, 0, r->extra, &len);
    free(path);
    if (!req) return 0;
    sent = r->tls ? tls_write(r->tls, (const tls_u8*)req, len) : ws_tls_send((void*)(long long)r->fd, (const tls_u8*)req, len);
    free(req);
    if (sent != len) return 0;
    if (!r->raw) { r->cap = 65536; r->raw = (BYTE*)malloc(r->cap + 1); }
    if (!r->raw) return 0;
    r->total = r->headerEnd = r->got = 0; r->contentLen = -1; r->isChunked = r->serverClose = r->streaming = 0;
    memset(&r->ct, 0, sizeof(r->ct));
    r->headOnly = net_method(r, "HEAD");
    r->tick = r->last = GetTickCount();
    r->stage = NET_READ;
    return 1;
}

static void net_open(NET_REQ* r)
{
    int fd = -1; TLS_CONN* tls = 0;
    if (!(r->flags & NET_FRESH) && ka_acquire(r->isHttps, r->host, r->port, &fd, &tls))
    {
        r->fd = fd; r->tls = tls; r->reused = 1;
        if (net_send(r)) return;
        net_io_drop(r);
    }
    r->reused = 0;
    r->conn = net_conn_open(r->host, r->port, r->isHttps, r->timeoutMs);
    r->stage = NET_CONNECT;
    if (!r->conn) net_end(r, 0, "Out of memory");
}

/* The body of a stream in pieces, without the chunk lengths */
static void net_feed(NET_REQ* r)
{
    DWORD at = r->headerEnd;
    while (at < r->total && !r->dead && !r->ct.done)
    {
        DWORD n;
        if (r->isChunked && r->ct.state != CS_DATA)
        {
            DWORD end = at + 1;                     /* one byte of the frame */
            r->ct.pos = at;
            chunk_track_advance(&r->ct, r->raw, r->headerEnd, end);
            at = r->ct.pos > at ? r->ct.pos : end;
            continue;
        }
        n = r->total - at;
        if (r->isChunked && n > r->ct.chunkRem) n = r->ct.chunkRem;
        r->part = r->raw + at; r->partLen = (int)n; r->got += n;
        if (n) r->cb(r, NET_DATA);
        if (r->dead) return;
        at += n;
        if (r->isChunked && !(r->ct.chunkRem -= n)) r->ct.state = CS_DATA_CR;
    }
    r->total = r->headerEnd;
}

/* The head of the answer is here. Returns 1 if the request goes on, 0 if it has ended. */
static int net_head(NET_REQ* r)
{
    int code = 0; const char* p = (const char*)r->raw; char enc[32];
    while (*p && *p != ' ' && *p != '\r') p++;
    code = atoi(*p ? p + 1 : p);
    if (code >= 100 && code < 200 && code != 101)       /* only a notice: the answer follows */
    {
        memmove(r->raw, r->raw + r->headerEnd, r->total - r->headerEnd);
        r->total -= r->headerEnd; r->raw[r->total] = 0;
        r->headerEnd = 0; r->contentLen = -1; r->isChunked = r->serverClose = 0;
        return 1;
    }
    if (code == 204 || code == 304 || r->headOnly) { r->contentLen = 0; r->isChunked = 0; }
    if ((r->flags & NET_SOCKET) ? code == 101 : (r->flags & NET_STREAM) && (code < 300 || code >= 400))
    {
        BYTE* copy; char keep = (char)r->raw[r->headerEnd];
        r->raw[r->headerEnd] = 0;
        int packed = header_value((const char*)r->raw, "Content-Encoding", enc, sizeof(enc)) && !s_ieq(enc, "identity");
        r->raw[r->headerEnd] = (BYTE)keep;
        if (packed || !(copy = (BYTE*)malloc(r->headerEnd + 1))) return 1;
        memcpy(copy, r->raw, r->headerEnd);
        if (!(r->resp = (HTTP_RESP*)calloc(1, sizeof(HTTP_RESP)))) { free(copy); return 1; }
        r->resp->noCookies = r->extra && r->extra[0] == '\1' && r->extra[1] == 'n';
        http_finalize_response(copy, r->headerEnd, r->headerEnd, r->host, r->isHttps, r->resp);
        s_copy(r->resp->finalUrl, r->url, sizeof(r->resp->finalUrl));
        r->streaming = 1;
        if (r->flags & NET_SOCKET) { r->contentLen = -1; r->isChunked = 0; }
        r->ok = 1;
        r->cb(r, NET_HEAD);
        return !r->dead;
    }
    return 1;
}

/* Everything has been read */
static void net_finish(NET_REQ* r, int eof)
{
    BYTE* raw = r->raw; HTTP_RESP* p; int code, reuse;
    reuse = !eof && !r->serverClose && r->headerEnd > 0 && !(r->flags & NET_SOCKET) &&
            ((r->contentLen >= 0 && (r->streaming || r->total == r->headerEnd + (DWORD)r->contentLen)) || (r->isChunked && r->ct.done));
    if (r->streaming)
    {
        if (reuse) { ka_checkin(r->isHttps, r->host, r->port, r->fd, r->tls); r->fd = -1; r->tls = 0; }
        net_end(r, !eof || (r->contentLen < 0 && !r->isChunked), "The connection was closed");
        return;
    }
    if (!(p = (HTTP_RESP*)calloc(1, sizeof(HTTP_RESP)))) { net_end(r, 0, "Out of memory"); return; }
    if (r->tls)
    {
        p->tlsVer = tls_get_version(r->tls);
        s_copy(p->tlsInfo, tls_get_info(r->tls), sizeof(p->tlsInfo));
        s_copy(p->cert, tls_get_cert(r->tls), sizeof(p->cert));
    }
    p->incomplete = (r->contentLen >= 0 && !r->isChunked && r->total < r->headerEnd + (DWORD)r->contentLen) || (r->isChunked && !r->ct.done);
    p->noCookies = r->extra && r->extra[0] == '\1' && r->extra[1] == 'n';
    if (reuse) ka_checkin(r->isHttps, r->host, r->port, r->fd, r->tls); else ka_close_conn(r->fd, r->tls);
    r->fd = -1; r->tls = 0; r->raw = 0; r->resp = p;
    if (!r->headerEnd || !http_finalize_response(raw, r->total, r->headerEnd, r->host, r->isHttps, p)) { if (!r->headerEnd) free(raw); net_end(r, 0, "The answer of the server is not complete"); return; }
    code = p->statusCode;
    if ((code == 301 || code == 302 || code == 303 || code == 307 || code == 308) && p->location[0] && !(r->flags & NET_MANUAL))
    {
        char *next = (char*)malloc(MAX_URL + 8), h2[256]; int s2 = 0; WORD p2 = 0;
        if (next) resolve_rel_url(r->url, p->location, next, MAX_URL + 8);
        if (!next || ++r->hops > 10 || !(s_istarts(next, "http://") || s_istarts(next, "https://"))) { if (next) free(next); net_end(r, 0, "Too many redirects"); return; }
        free(p->body); free(p); r->resp = 0;
        if (r->extra && (code == 303 || (code != 307 && code != 308 && net_method(r, "POST"))) && !net_method(r, "GET") && !net_method(r, "HEAD"))
        {
            /* The body stays behind */
            const char* rest = strchr(r->extra + 3, ';'); size_t n = rest ? strlen(rest) : 0; char* e = rest ? (char*)malloc(n + 8) : 0;
            if (e) { e[0] = '\1'; e[1] = r->extra[1]; e[2] = ';'; memcpy(e + 3, "GET", 3); memcpy(e + 6, rest, n + 1); free(r->extra); r->extra = e; }
            if (r->body) { free(r->body); r->body = 0; r->bodyLen = 0; }
        }
        {
            char* tmp = (char*)malloc(strlen(next) + 16);
            if (tmp && r->extra && (!parse_url(next, &s2, h2, sizeof(h2), &p2, tmp, (int)strlen(next) + 16) || !s_ieq(h2, r->host) || s2 < r->isHttps))
                for (char* h = r->extra; *h; h++)       /* a sign-in token must not follow to another host */
                    if (s_istarts(h, "Authorization:") && (h == r->extra || h[-1] == '\n')) { h[0] = 'X'; for (h += 14; *h && *h != '\r'; h++) *h = ' '; if (!*h) break; }
            if (tmp) free(tmp);
        }
        free(r->url); r->url = net_copy(next); free(next);
        r->stage = NET_WAIT; r->retried = 0; r->tick = GetTickCount();
        if (!r->url) r->dead = 1;
        return;
    }
    net_end(r, 1, 0);
}

static int net_retry(NET_REQ* r)        /* an idle connection that the server had already given up */
{
    if (!r->reused || r->retried || r->streaming || (r->body && r->total)) return 0;
    r->retried = 1;
    ka_close_conn(r->fd, r->tls);
    r->fd = -1; r->tls = 0;
    r->conn = net_conn_open(r->host, r->port, r->isHttps, r->timeoutMs);
    r->reused = 0;
    r->stage = NET_CONNECT;
    return r->conn != 0;
}

static int net_read(NET_REQ* r)
{
    DWORD now = GetTickCount(), maxCap = HTTP_MAX_BODY + 8192; int done = 0, eof = 0, any = 0, n;
    for (int burst = 0; burst < 48 && !done; burst++)
    {
        if (r->cap - r->total < 16384)
        {
            DWORD cap = r->cap * 2; BYTE* b;
            if (r->cap >= maxCap) { if (r->total >= maxCap) { done = eof = 1; break; } }
            else
            {
                if (cap > maxCap) cap = maxCap;
                if (!(b = (BYTE*)realloc(r->raw, cap + 1))) { done = eof = 1; break; }
                r->raw = b; r->cap = cap;
            }
        }
        if (r->tls) { n = tls_read_nb(r->tls, r->raw + r->total, (int)(r->cap - r->total)); if (n == TLS_ERR_WOULDBLOCK) break; if (n <= 0) { done = eof = 1; break; } }
        else { n = net_recv(r->fd, r->raw + r->total, (int)(r->cap - r->total)); if (n < 0) { done = eof = 1; break; } if (!n) break; }
        any = 1; r->total += (DWORD)n; r->last = now; r->raw[r->total] = 0;
        while (!r->headerEnd)
        {
            http_scan_headers_info(&r->raw, &r->cap, r->total, maxCap, &r->headerEnd, &r->contentLen, &r->isChunked, &r->serverClose);
            if (!r->headerEnd) break;
            if (!net_head(r)) return 1;
        }
        if (!r->headerEnd) continue;
        if (r->streaming)
        {
            net_feed(r);
            if (r->dead) return 1;
            done = r->isChunked ? r->ct.done : r->contentLen >= 0 && r->got >= (DWORD)r->contentLen;
            continue;
        }
        if (r->isChunked) { chunk_track_advance(&r->ct, r->raw, r->headerEnd, r->total); done = r->ct.done; }
        else if (r->contentLen >= 0 && r->total >= r->headerEnd + (DWORD)r->contentLen) { r->total = r->headerEnd + (DWORD)r->contentLen; done = 1; }
    }
    if (!done && !r->streaming)
    {
        DWORD quiet = now - r->last;
        if (!r->total ? now - r->tick >= r->timeoutMs : quiet >= NET_IDLE || (quiet >= 1100 && !r->tls && r->headerEnd && r->contentLen < 0 && !r->isChunked && net_closed(r->fd) < 0)) done = eof = 1;
    }
    if (!done) return any;
    if (!r->total && !r->streaming)
    {
        if (!net_retry(r)) net_end(r, 0, "No response from server");
        return 1;
    }
    net_finish(r, eof);
    return 1;
}

static int net_blocked_url(const char* url) { char u[MAX_URL]; s_copy(u, url, sizeof(u)); return net_is_blocked(u); }

/* Works on all requests without waiting. Returns 1 if something happened. */
static int net_step(void)
{
    int any = 0, running = 0;
    if (!g_net) return 0;
    g_netDepth++;
    for (NET_REQ* r = g_net; r; r = r->next) if (!r->dead && r->stage != NET_WAIT) running++;
    for (NET_REQ* r = g_net; r; r = r->next)
    {
        if (r->dead) continue;
        if (r->stage == NET_CONNECT)
        {
            NET_CONN* c = r->conn; int st = __atomic_load_n(&c->state, __ATOMIC_ACQUIRE);
            if (!st) continue;
            any = 1; r->conn = 0;
            if (st == 1)
            {
                r->fd = c->fd; r->tls = c->tls; r->reused = 0;
                if (!net_send(r)) net_end(r, 0, "Failed sending the request");
            }
            else
            {
                if ((r->resp = (HTTP_RESP*)calloc(1, sizeof(HTTP_RESP))) && s_istarts(c->err, CERT_ERROR)) s_copy(r->resp->badHost, c->host, sizeof(r->resp->badHost));
                net_end(r, 0, c->err);
            }
            free(c);
        }
        else if (r->stage == NET_READ) any |= net_read(r);
    }
    for (int low = -1; low < 2; low++)
        for (NET_REQ* r = g_net; r && running < NET_ALL; r = r->next)
        {
            int same = 0; char* path;
            if (r->dead || r->stage != NET_WAIT || r->low != low) continue;
            path = (char*)malloc(strlen(r->url) + 16);
            if (!path || !parse_url(r->url, &r->isHttps, r->host, sizeof(r->host), &r->port, path, (int)strlen(r->url) + 16)) { if (path) free(path); net_end(r, 0, "Invalid address"); continue; }
            free(path);
            if (net_blocked_url(r->url)) { net_end(r, 0, "Blocked by tracker protection"); continue; }
            for (NET_REQ* o = g_net; o; o = o->next) if (!o->dead && o->stage != NET_WAIT && !o->streaming && o->port == r->port && s_ieq(o->host, r->host)) same++;
            if (same >= NET_HOST) continue;
            running++; any = 1;
            net_open(r);
        }
    g_netDepth--;
    net_sweep();
    return any;
}

static int net_active(TAB_STATE* t, int kind)       /* kind < 0: any; t 0: any page */
{
    int n = 0;
    for (NET_REQ* r = g_net; r; r = r->next) if (!r->dead && (!t || r->tab == t) && (kind < 0 || r->kind == kind)) n++;
    return n;
}
static void net_cancel(TAB_STATE* t, int kind)
{
    for (NET_REQ* r = g_net; r; r = r->next) if (r->tab == t && (kind < 0 || r->kind == kind)) net_kill(r);
    net_sweep();
}

/* ---- files of pages: a cache in memory */
typedef struct NET_FILE { struct NET_FILE* next; char* url; HTTP_RESP* resp; DWORD tick, life, used, size; } NET_FILE;
static NET_FILE* g_netFiles = 0;
static DWORD     g_netFileBytes = 0;

static void net_file_free(NET_FILE** p)
{
    NET_FILE* f = *p;
    *p = f->next; g_netFileBytes -= f->size;
    if (f->resp->body) free(f->resp->body);
    free(f->resp); free(f->url); free(f);
}
/* How long an answer may be used again, in ms */
static DWORD net_life(const HTTP_RESP* r)
{
    char v[256]; const char* m;
    if (r->statusCode != 200 || r->incomplete || !header_value(r->headers, "Cache-Control", v, sizeof(v))) return 0;
    if (s_istrstr(v, "no-store") || s_istrstr(v, "no-cache") || s_istrstr(v, "private")) return 0;
    m = s_istrstr(v, "max-age=");
    if (!m) return 0;
    int s = atoi(m + 8);
    return s <= 0 ? 0 : s > 86400 ? 86400000U : (DWORD)s * 1000U;
}
static void net_file_put(const char* url, HTTP_RESP* resp, DWORD life)      /* takes resp */
{
    NET_FILE* f = (NET_FILE*)calloc(1, sizeof(NET_FILE)); char* u = net_copy(url);
    for (NET_FILE** p = &g_netFiles; *p; ) if (strcmp((*p)->url, url) == 0) net_file_free(p); else p = &(*p)->next;
    if (!f || !u || net_is_private()) { if (f) free(f); if (u) free(u); if (resp->body) free(resp->body); free(resp); return; }
    f->url = u; f->resp = resp; f->tick = f->used = GetTickCount(); f->life = life; f->size = resp->bodyLen + (DWORD)sizeof(HTTP_RESP);
    f->next = g_netFiles; g_netFiles = f; g_netFileBytes += f->size;
    while (g_netFileBytes > NET_CACHE && g_netFiles->next)
    {
        NET_FILE** old = &g_netFiles->next;
        for (NET_FILE** p = &g_netFiles->next; *p; p = &(*p)->next) if (GetTickCount() - (*p)->used > GetTickCount() - (*old)->used) old = p;
        net_file_free(old);
    }
}
static HTTP_RESP* net_file_get(const char* url)
{
    for (NET_FILE** p = &g_netFiles; *p; p = &(*p)->next)
        if (strcmp((*p)->url, url) == 0)
        {
            NET_FILE* f = *p; HTTP_RESP* r;
            if (GetTickCount() - f->tick > f->life) { net_file_free(p); return 0; }
            f->used = GetTickCount();
            if (!(r = (HTTP_RESP*)malloc(sizeof(HTTP_RESP)))) return 0;
            *r = *f->resp;
            if (!(r->body = (BYTE*)malloc(r->bodyLen + 1))) { free(r); return 0; }
            if (r->bodyLen) memcpy(r->body, f->resp->body, r->bodyLen);
            r->body[r->bodyLen] = 0;
            return r;
        }
    return 0;
}

typedef struct { int waited; HTTP_RESP** out; } NET_WAITER;
static void net_doc_cb(NET_REQ* r, int what)
{
    NET_WAITER* w = (NET_WAITER*)r->user;
    if (what != NET_END) return;
    HTTP_RESP* p = r->resp; DWORD life = r->ok ? net_life(p) : 0;
    r->resp = 0;
    if (w)
    {
        r->user = 0;
        if (life && !r->hops) { net_file_put(r->url, p, life); p = net_file_get(r->url); }
        *w->out = p; w->waited = 1 + (r->ok && p);
        return;
    }
    if (!r->ok || p->statusCode != 200) { if (p->body) free(p->body); free(p); return; }
    net_file_put(r->ctype ? r->ctype : r->url, p, life > 60000 ? life : 60000);        /* somebody is about to ask for it */
}

/* ctype keeps the first address: the answer is found under it after a redirect */
static void net_ahead(TAB_STATE* t, const char* url, const char* from)
{
    if (net_is_private() || net_blocked_url(url)) return;
    for (NET_REQ* r = g_net; r; r = r->next) if (!r->dead && r->cb == net_doc_cb && r->ctype && strcmp(r->ctype, url) == 0) return;
    for (NET_FILE* f = g_netFiles; f; f = f->next) if (strcmp(f->url, url) == 0 && GetTickCount() - f->tick < f->life) return;
    net_start(t, NET_DOC_KIND, 0, url, from, url, 0, 0, 0, 8000, net_doc_cb);
}

/* A file of a page, waiting for it. The caller frees the answer and its body. */
static int net_doc(TAB_STATE* t, const char* url, const char* from, DWORD timeoutMs, HTTP_RESP** out)
{
    NET_REQ* r; NET_WAITER w = { 0, out }; DWORD t0 = GetTickCount();
    if ((*out = net_file_get(url))) return 1;
    for (r = g_net; r; r = r->next) if (!r->dead && r->cb == net_doc_cb && !r->user && r->ctype && strcmp(r->ctype, url) == 0) break;
    if (!r) r = net_start(t, NET_DOC_KIND, 0, url, from, url, 0, 0, 0, timeoutMs, net_doc_cb);
    if (!r) return 0;
    r->user = &w; r->low = -1;
    while (!w.waited)
    {
        if (!net_step()) Sleep(1);
        if (!w.waited && GetTickCount() - t0 > timeoutMs + 4000) { r->user = 0; net_kill(r); net_sweep(); return 0; }
    }
    return w.waited == 2;
}

/* ---- pictures: decoded for the caller */
#define PAR_SLOTS_MAX 12
typedef void (*PAR_DONE_CB)(TAB_STATE* t, int kind, int idx, int ok, int w, int h, BYTE* bgra, const char* fmt, const char* tlsInfo, int tlsVer);
typedef struct { PAR_DONE_CB cb; int maxDim; DWORD blendBg; char key[MAX_URL + 8]; } PAR_PIC;

static int page_kind(int kind) { return kind >= 1000; }     /* PAGE_IMG_KIND */
static void par_pic_drop(void* p) { free(p); }
static void par_pic_cb(NET_REQ* r, int what)
{
    PAR_PIC* c = (PAR_PIC*)r->user; HTTP_RESP* p = r->resp; int ok = 0, w = 0, h = 0; BYTE* bgra = 0; const char* fmt = "?";
    if (what != NET_END) return;
    if (r->ok && p->body && p->bodyLen > 8 && p->statusCode >= 200 && p->statusCode < 400 &&
        (page_kind(r->kind) ? page_decode(p->body, p->bodyLen, c->maxDim, &w, &h, &bgra, &fmt)
                            : img_decode_any(p->body, p->bodyLen, c->maxDim, c->blendBg, &w, &h, &bgra, &fmt)) && bgra && w > 0 && h > 0)
    {
        ok = 1;
        if ((c->maxDim <= 1024 || page_kind(r->kind)) && net_may_keep(p)) img_cache_store(c->key, w, h, bgra, fmt);
    }
    if (!ok && page_kind(r->kind)) web_log(r->tab, r->ok ? "picture not shown" : "picture not loaded", r->url);
    r->dead = 1;
    c->cb(r->tab, r->kind, r->idx, ok, w, h, bgra, fmt, p->tlsInfo, p->tlsVer);
}

static int par_free_slot_idx(void)
{
    int n = 0;
    for (NET_REQ* r = g_net; r; r = r->next) if (!r->dead && r->cb == par_pic_cb) n++;
    return n < PAR_SLOTS_MAX ? n : -1;
}

/* -1 no room, 0 on its way, 1 done */
static int par_submit(TAB_STATE* t, int kind, int idx, const char* url, const char* referer,
                      int maxDim, DWORD blendBg, DWORD timeoutMs, PAR_DONE_CB cb)
{
    int cw = 0, ch = 0; BYTE* px = 0; char fmt[8] = ""; PAR_PIC* c; NET_REQ* r;
    if (!t || !url || !url[0] || !cb) return -1;
    if (!(c = (PAR_PIC*)calloc(1, sizeof(PAR_PIC)))) return -1;
    c->cb = cb; c->maxDim = maxDim; c->blendBg = blendBg;
    snprintf(c->key, sizeof(c->key), "%s%s", page_kind(kind) ? "alpha:" : "", url);
    if ((maxDim <= 1024 || page_kind(kind)) && img_cache_lookup(c->key, &cw, &ch, &px, fmt, sizeof(fmt))) { free(c); cb(t, kind, idx, 1, cw, ch, px, fmt, 0, 0); return 1; }
    if (par_free_slot_idx() < 0) { free(c); return -1; }
    r = net_start(t, kind, idx, url, referer, 0, 0, 0, 0, timeoutMs ? timeoutMs : 8000U, par_pic_cb);
    if (!r) { free(c); return -1; }
    r->user = c; r->drop = par_pic_drop; r->low = 1;
    return 0;
}

static int par_step_all(int* moved)     /* pictures that have ended */
{
    int before = 0, after = 0, any;
    for (NET_REQ* r = g_net; r; r = r->next) if (!r->dead && r->cb == par_pic_cb) before++;
    any = net_step();
    for (NET_REQ* r = g_net; r; r = r->next) if (!r->dead && r->cb == par_pic_cb) after++;
    if (moved) *moved = any;
    return before > after ? before - after : 0;
}
static int  par_has_active(TAB_STATE* t, int kind) { return net_active(t, kind) > 0; }
static void par_cancel_tab(TAB_STATE* t) { net_cancel(t, -1); }
static void par_cancel_tab_kind(TAB_STATE* t, int kind) { net_cancel(t, kind); }
static void par_cleanup_all(void)
{
    for (NET_REQ* r = g_net; r; r = r->next) net_kill(r);
    net_sweep();
}

#endif
