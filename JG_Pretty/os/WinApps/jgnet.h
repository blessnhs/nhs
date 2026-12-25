/*
 * jgnet.h - one TCP connection, plain or TLS, for apps that work in a thread of their own (selftest, jgmail).
 * Include after jgapp.h. Everything waits, but never longer than the given time, and stops when *stop is set.
 */
#ifndef JGNET_H
#define JGNET_H
#include "tls_client.h"

typedef struct { short family; WORD port; DWORD ip; char zero[8]; } SOCKADDR_IN;
typedef struct { unsigned long long fd; short events, revents; } POLLFD_T;
typedef struct { char *name, **aliases; short type, len; char** addrs; } HOSTENT;

DLLIMP int      socket(int af, int type, int proto);
DLLIMP int      connect(int s, const void* name, int len);
DLLIMP int      recv(int s, char* buf, int len, int flags);
DLLIMP int      closesocket(int s);
DLLIMP int      ioctlsocket(int s, int cmd, DWORD* arg);
DLLIMP int      WSAPoll(POLLFD_T* fds, UINT n, int timeout);
DLLIMP int      JgSockName(int s, int what, void* name);     /* what 2: 1 open, 0 not yet, -1 failed */
DLLIMP int      JgSockSend(int s, const char* buf, int len); /* never waits: bytes taken, 0 when there is no room */
DLLIMP HOSTENT* gethostbyname(const char* name);
DLLIMP DWORD    inet_addr(const char* s);
DLLIMP void     Sleep(DWORD ms);
DLLIMP HANDLE   CreateThread(void* sec, QWORD stack, DWORD (*fn)(void*), void* arg, DWORD flags, DWORD* id);

typedef struct { int fd; TLS_CONN* tls; volatile int* stop; } NET;

static int net_stopped(const NET* n) { return n->stop && *n->stop; }

static int net_resolve(const char* host, DWORD* ip)
{
    if ((*ip = inet_addr(host)) != 0xFFFFFFFFU) return 1;
    HOSTENT* h = gethostbyname(host);
    if (!h || !h->addrs || !h->addrs[0]) return 0;
    memcpy(ip, h->addrs[0], 4);
    return *ip != 0;
}

static int net_raw_send(void* ctx, const tls_u8* buf, int len)
{
    NET* n = (NET*)ctx;
    int done = 0;
    DWORD start = GetTickCount();
    while (done < len && !net_stopped(n))
    {
        int k = JgSockSend(n->fd, (const char*)buf + done, len - done);
        if (k < 0 || (!k && GetTickCount() - start > 20000)) return -1;
        if (!k) { Sleep(1); continue; }
        done += k;
        start = GetTickCount();
    }
    return done == len ? done : -1;
}

/* bytes, 0 when nothing came in time, -1 closed */
static int net_raw_recv(void* ctx, tls_u8* buf, int len, tls_u32 ms)
{
    NET* n = (NET*)ctx;
    DWORD start = GetTickCount();
    while (!net_stopped(n))
    {
        int k = recv(n->fd, (char*)buf, len, 0);
        if (k) return k;
        POLLFD_T f = { (unsigned long long)n->fd, 0x0110, 0 };
        if (WSAPoll(&f, 1, 0) > 0 && (f.revents & 0x0002) && !(f.revents & 0x0100)) return -1;
        if (GetTickCount() - start >= ms) return 0;
        Sleep(1);
    }
    return -1;
}

/* The TLS layer asks with ms = 0 when it must not wait, and then needs "nothing yet" and "closed" kept apart */
static int net_tls_recv(void* ctx, tls_u8* buf, int len, tls_u32 ms)
{
    int k = net_raw_recv(ctx, buf, len, ms);
    return !k && !ms ? TLS_ERR_WOULDBLOCK : k;
}

static tls_u32 net_tick(void) { return GetTickCount(); }

/* Seconds since 1970 from the clock of this computer (Korean time) */
static tls_u64 net_unix(void)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    if (t.year < 2020) return 0;
    int y = t.year - (t.month <= 2), m = (t.month + 9) % 12;
    long long days = 365LL * y + y / 4 - y / 100 + y / 400 + (m * 306 + 5) / 10 + t.day - 1 - 719468;
    return (tls_u64)(days * 86400 + t.hour * 3600 + t.minute * 60 + t.second - 9 * 3600);
}

static int net_start_tls(NET* n, const char* host, char* err, int cap)
{
    char text[200] = "";
    TLS_IO io = { net_raw_send, net_tls_recv, net_tick, n };
    tls_set_clock(net_unix);
    n->tls = tls_connect(&io, host, 15000, text, sizeof(text));
    if (!n->tls) snprintf(err, (QWORD)cap, "보안 연결 실패: %.120s", text);
    return n->tls != 0;
}

static void net_close(NET* n)
{
    if (n->tls) tls_close(n->tls);
    if (n->fd > 0) closesocket(n->fd);
    n->tls = 0; n->fd = -1;
}

/* The address n is used by the TLS connection, so it must stay where it is until net_close */
static int net_open(NET* n, const char* host, int port, int secure, volatile int* stop, char* err, int cap)
{
    SOCKADDR_IN a;
    DWORD ip, on = 1, start;
    int state = 0;
    n->fd = -1; n->tls = 0; n->stop = stop;
    if (!net_resolve(host, &ip)) { snprintf(err, (QWORD)cap, "주소를 찾을 수 없습니다: %.60s", host); return 0; }
    memset(&a, 0, sizeof(a));
    a.family = 2; a.ip = ip; a.port = (WORD)(port << 8 | (port >> 8 & 255));
    n->fd = socket(2, 1, 0);
    if (n->fd <= 0) { snprintf(err, (QWORD)cap, "소켓을 만들 수 없습니다"); return 0; }
    ioctlsocket(n->fd, (int)0x8004667EU, &on);
    start = GetTickCount();
    /* 0 only means that the connection has been started: JgSockName tells when it is open */
    if (connect(n->fd, &a, sizeof(a)) != 0) state = -1;
    while (!state && !net_stopped(n) && GetTickCount() - start < 10000)
    {
        state = JgSockName(n->fd, 2, 0);
        if (!state) Sleep(5);
    }
    if (state != 1) { net_close(n); snprintf(err, (QWORD)cap, "%.60s:%d 에 연결할 수 없습니다", host, port); return 0; }
    if (secure && !net_start_tls(n, host, err, cap)) { net_close(n); return 0; }
    return 1;
}

static int net_send(NET* n, const void* data, int len)
{
    return (n->tls ? tls_write(n->tls, (const tls_u8*)data, len) : net_raw_send(n, (const tls_u8*)data, len)) == len;
}

/* bytes, 0 when nothing came in time, -1 closed or stopped */
static int net_recv(NET* n, void* buf, int cap, DWORD ms)
{
    if (!n->tls) return net_raw_recv(n, (tls_u8*)buf, cap, ms);
    DWORD start = GetTickCount();
    while (!net_stopped(n))
    {
        int k = tls_read_nb(n->tls, (tls_u8*)buf, cap);
        if (k > 0) return k;
        if (k != TLS_ERR_WOULDBLOCK) return -1;
        if (GetTickCount() - start >= ms) return 0;
        Sleep(1);
    }
    return -1;
}

#endif
