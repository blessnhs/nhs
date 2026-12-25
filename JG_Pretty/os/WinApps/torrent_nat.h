/*
 * torrent_nat.h - asks the router at home to send connections for our port to this computer: UPnP (SSDP and SOAP)
 * first, NAT-PMP when nothing answers. Only devices in our own network are spoken to.
 */
#ifndef TORRENT_NAT_H
#define TORRENT_NAT_H

typedef struct { char ifName[16]; BYTE mac[6], cfgType, linkUp; DWORD ip, netmask, gateway, dns1, dns2, rx, tx; } NETIF;
DLLIMP int JG_NetGetIfInfo(const char* name, NETIF* out);

enum { NAT_OFF = 0, NAT_TRY, NAT_OPEN, NAT_FAIL };
static struct { volatile int state, end, gone; char msg[96]; } g_nat;
static struct { int upnp, port; DWORD ip, gateway; char control[400], service[80]; } g_natMap;     /* what the router has now */

static void nat_say(int state, const char* msg) { lock(); g_nat.state = state; str_copy(g_nat.msg, msg, sizeof(g_nat.msg)); unlock(); }

static int nat_local(const char* host, const NETIF* n)
{
    DWORD ip = inet_addr(host);
    return ip != 0xFFFFFFFFU && ip && !((ip ^ n->ip) & n->netmask);
}

/* The text of the first <name> in s up to end */
static int xml_text(const char* s, const char* end, const char* name, char* out, int cap)
{
    int n = (int)strlen(name), k = 0;
    out[0] = 0;
    for (; s + n + 2 < end; ++s)
    {
        if (*s != '<' || memcmp(s + 1, name, (QWORD)n) || s[n + 1] != '>') continue;
        for (s += n + 2; s < end && *s != '<' && k < cap - 1; ++s) if ((BYTE)*s > 32) out[k++] = *s;
        out[k] = 0;
        return k;
    }
    return 0;
}

static const char* text_find(const char* s, const char* end, const char* what)
{
    int n = (int)strlen(what);
    for (; s + n <= end; ++s) if (!memcmp(s, what, (QWORD)n)) return s;
    return 0;
}

/* One call of the router. 0: done, else the number of its error or -1 */
static int soap(const char* control, const char* service, const char* name, const char* args, char* value, int cap)
{
    OUTBUF body, out;
    char head[200], msg[96], code[12];
    int r = -1;
    memset(&body, 0, sizeof(body)); memset(&out, 0, sizeof(out));
    ob_text(&body, "<?xml version=\"1.0\"?>\r\n<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                   "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:");
    ob_text(&body, name); ob_text(&body, " xmlns:u=\""); ob_text(&body, service); ob_text(&body, "\">");
    ob_text(&body, args); ob_text(&body, "</u:"); ob_text(&body, name); ob_text(&body, "></s:Body></s:Envelope>\r\n");
    snprintf(head, sizeof(head), "SOAPAction: \"%s#%s\"\r\n", service, name);
    if (!body.bad)
    {
        int ok = http_ask(control, head, &body, &out, msg, sizeof(msg));
        const char *s = (const char*)out.p, *end = s + out.len;
        if (ok) { r = 0; if (value) xml_text(s, end, "NewExternalIPAddress", value, cap); }
        else if (out.len && xml_text(s, end, "errorCode", code, sizeof(code))) { r = 0; for (const char* p = code; *p >= '0' && *p <= '9' && r < 100000; ++p) r = r * 10 + *p - '0'; }
        if (!ok && !r) r = -1;
    }
    ob_free(&body); ob_free(&out);
    return r;
}

static int nat_add(const char* control, const char* service, const char* proto, int port, DWORD ip, int seconds)
{
    char a[600];
    const BYTE* b = (const BYTE*)&ip;
    snprintf(a, sizeof(a), "<NewRemoteHost></NewRemoteHost><NewExternalPort>%d</NewExternalPort><NewProtocol>%s</NewProtocol>"
             "<NewInternalPort>%d</NewInternalPort><NewInternalClient>%d.%d.%d.%d</NewInternalClient><NewEnabled>1</NewEnabled>"
             "<NewPortMappingDescription>JG Torrent</NewPortMappingDescription><NewLeaseDuration>%d</NewLeaseDuration>",
             port, proto, port, b[0], b[1], b[2], b[3], seconds);
    return soap(control, service, "AddPortMapping", a, 0, 0);
}

static void nat_delete(const char* control, const char* service, const char* proto, int port)
{
    char a[200];
    snprintf(a, sizeof(a), "<NewRemoteHost></NewRemoteHost><NewExternalPort>%d</NewExternalPort><NewProtocol>%s</NewProtocol>", port, proto);
    soap(control, service, "DeletePortMapping", a, 0, 0);
}

/* 1 open, 0 no such service here, -1 the router said no */
static int upnp_try(const char* location, const NETIF* n, int port, char* msg, int cap)
{
    URL u;
    OUTBUF d;
    int result = 0;
    if (!url_split(location, &u) || !same_text(u.scheme, "http") || !nat_local(u.host, n)) return 0;
    memset(&d, 0, sizeof(d));
    if (http_ask(location, "", 0, &d, msg, cap))
    {
        const char *s = (const char*)d.p, *end = s + d.len, *e;
        for (; result != 1 && s && (s = text_find(s, end, "<service>")) != 0; s = e)
        {
            char type[80], path[300], control[400];
            URL c;
            if (!(e = text_find(s, end, "</service>"))) break;
            xml_text(s, e, "serviceType", type, sizeof(type));
            xml_text(s, e, "controlURL", path, sizeof(path));
            const char* te = type + strlen(type);
            if (!path[0] || (!text_find(type, te, ":WANIPConnection:") && !text_find(type, te, ":WANPPPConnection:")) || text_find(type, te, "\"")) continue;
            if (!memcmp(path, "http://", 7)) str_copy(control, path, sizeof(control));
            else snprintf(control, sizeof(control), "http://%s:%d%s%s", u.host, u.port, path[0] == '/' ? "" : "/", path);
            if (!url_split(control, &c) || !same_text(c.scheme, "http") || !nat_local(c.host, n)) continue;
            int seconds = 7200, r = nat_add(control, type, "TCP", port, n->ip, seconds);
            if (r == 725 || r == 402) r = nat_add(control, type, "TCP", port, n->ip, seconds = 0);     /* only without an end */
            if (r)
            {
                if (r == 718) str_copy(msg, "그 포트는 공유기에서 다른 기기가 쓰고 있습니다", cap);
                else if (r == 606) str_copy(msg, "공유기 설정에서 UPnP 포트 열기를 막아 두었습니다", cap);
                else snprintf(msg, (QWORD)cap, "공유기가 거절했습니다 (오류 %d)", r);
                result = -1;
                continue;
            }
            nat_add(control, type, "UDP", port, n->ip, seconds);
            char out[20] = "";
            DWORD ip;
            soap(control, type, "GetExternalIPAddress", "", out, sizeof(out));
            ip = inet_addr(out);
            const BYTE* b = (const BYTE*)&ip;
            int inner = ip != 0xFFFFFFFFU && (b[0] == 10 || (b[0] == 172 && b[1] >> 4 == 1) || (b[0] == 192 && b[1] == 168) || (b[0] == 100 && b[1] >> 6 == 1));
            str_copy(msg, inner ? "열었지만 그 위에 다른 공유기가 있어 밖에서 닿지 않을 수 있습니다" : "공유기에서 열림 (UPnP)", cap);
            lock();
            g_natMap.upnp = 1; g_natMap.port = port; g_natMap.ip = n->ip; g_natMap.gateway = n->gateway;
            str_copy(g_natMap.control, control, sizeof(g_natMap.control));
            str_copy(g_natMap.service, type, sizeof(g_natMap.service));
            unlock();
            result = 1;
        }
    }
    ob_free(&d);
    return result;
}

static int nat_socket(void)
{
    for (int k = 0; k < 5; ++k)
    {
        SOCKADDR_IN a;
        int fd = sock_open(SOCK_DGRAM);
        if (fd < 0) return -1;
        address_in(&a, 0, swap16((WORD)(49152 + rnd() % 16000)));
        if (!bind(fd, &a, sizeof(a))) return fd;
        closesocket(fd);
    }
    return -1;
}

static int upnp_open(const NETIF* n, int port, char* msg, int cap)
{
    static const char* const want[2] = { "urn:schemas-upnp-org:device:InternetGatewayDevice:1", "urn:schemas-upnp-org:service:WANIPConnection:1" };
    char seen[6][400], buf[1500], q[300];
    int fd = nat_socket(), count = 0, tried = 0, result = 0;
    DWORD start = GetTickCount();
    if (fd < 0) return 0;
    for (int sent = 0; GetTickCount() - start < 4000 && !g_nat.end && result != 1; )
    {
        SOCKADDR_IN a;
        int fl = sizeof(a), k;
        if (sent < 4 && GetTickCount() - start >= (DWORD)sent * 500)     /* to everyone, and to the router alone */
        {
            snprintf(q, sizeof(q), "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\nST: %s\r\n\r\n", want[sent / 2]);
            address_in(&a, sent & 1 ? n->gateway : inet_addr("239.255.255.250"), swap16(1900));
            sendto(fd, q, (int)strlen(q), 0, &a, sizeof(a));
            ++sent;
        }
        while ((k = recvfrom(fd, buf, sizeof(buf) - 1, 0, &a, &fl)) > 0)
        {
            char at[400];
            int len = 0, old = 0;
            buf[k] = 0;
            const char* v = header_value(buf, "location");
            if (!v || memcmp(buf, "HTTP/1.", 7) || ((a.ip ^ n->ip) & n->netmask)) continue;
            while ((BYTE)*v > 32 && len < 399) at[len++] = *v++;
            at[len] = 0;
            for (int i = 0; i < count; ++i) old |= same_text(seen[i], at);
            if (!old && count < 6) str_copy(seen[count++], at, 400);
        }
        if (tried < count) { int r = upnp_try(seen[tried++], n, port, msg, cap); if (r) result = r; }
        else Sleep(2);
    }
    closesocket(fd);
    return result;
}

/* NAT-PMP (RFC 6886). seconds 0 takes the port back. */
static int pmp(const NETIF* n, DWORD gateway, int port, DWORD seconds)
{
    int fd = nat_socket(), ok = 0;
    (void)n;
    if (fd < 0) return 0;
    for (int proto = 2; proto >= 1; --proto)
    {
        BYTE q[12], r[64];
        SOCKADDR_IN a;
        int got = 0;
        memset(q, 0, sizeof(q));
        q[1] = (BYTE)proto;
        q[4] = (BYTE)(port >> 8); q[5] = (BYTE)port;
        if (seconds) { q[6] = q[4]; q[7] = q[5]; }
        put32(q + 8, seconds);
        address_in(&a, gateway, swap16(5351));
        for (int k = 0; k < 3 && !got; ++k)
        {
            DWORD start = GetTickCount();
            sendto(fd, (const char*)q, 12, 0, &a, sizeof(a));
            while (!got && GetTickCount() - start < 250U << k)
            {
                SOCKADDR_IN from;
                int fl = sizeof(from), len = recvfrom(fd, (char*)r, sizeof(r), 0, &from, &fl);
                if (len >= 16 && from.ip == gateway && !r[0] && r[1] == 128 + proto && r[8] == q[4] && r[9] == q[5]) got = 1;
                else if (len <= 0) Sleep(2);
            }
        }
        if (!got) break;
        if (proto == 2) ok = !r[2] && !r[3] && (!seconds || (r[10] == q[4] && r[11] == q[5]));
        if (proto == 2 && !ok) { if (seconds && !r[2] && !r[3]) { q[6] = q[7] = 0; put32(q + 8, 0); sendto(fd, (const char*)q, 12, 0, &a, sizeof(a)); } break; }
    }
    closesocket(fd);
    return ok;
}

static void nat_close(void)
{
    if (!g_natMap.port) return;
    if (g_natMap.upnp)
    {
        nat_delete(g_natMap.control, g_natMap.service, "TCP", g_natMap.port);
        nat_delete(g_natMap.control, g_natMap.service, "UDP", g_natMap.port);
    }
    else pmp(0, g_natMap.gateway, g_natMap.port, 0);
    g_natMap.port = 0;
}

static DWORD nat_main(void* arg)
{
    DWORD next = GetTickCount();
    NETIF n;
    (void)arg;
    while (!g_nat.end)
    {
        int port = g_set.nat ? g_set.port : 0;
        memset(&n, 0, sizeof(n));
        JG_NetGetIfInfo(0, &n);
        if (!port) { nat_close(); nat_say(NAT_OFF, "사용 안 함"); next = GetTickCount(); }
        else if (!n.ip || !n.gateway) { nat_say(NAT_TRY, "네트워크 연결을 기다리는 중"); next = GetTickCount(); }
        else if (g_natMap.port && (g_natMap.port != port || g_natMap.ip != n.ip)) { nat_close(); next = GetTickCount(); }
        else if (due(GetTickCount(), next))
        {
            char msg[96] = "";
            int r;
            if (!g_natMap.port) nat_say(NAT_TRY, "공유기를 찾는 중");
            r = upnp_open(&n, port, msg, sizeof(msg));
            if (r != 1 && !g_nat.end && pmp(&n, n.gateway, port, 7200))
            {
                g_natMap.upnp = 0; g_natMap.port = port; g_natMap.ip = n.ip; g_natMap.gateway = n.gateway;
                str_copy(msg, "공유기에서 열림 (NAT-PMP)", sizeof(msg));
                r = 1;
            }
            if (r != 1) g_natMap.port = 0;
            nat_say(r == 1 ? NAT_OPEN : NAT_FAIL, r ? msg : "공유기가 응답하지 않습니다 (공유기 설정에서 UPnP를 켜야 함)");
            next = GetTickCount() + (r == 1 ? 1800U : 600U) * 1000U;
        }
        for (int i = 0; i < 20 && !g_nat.end; ++i) Sleep(50);
    }
    nat_close();
    g_nat.gone = 1;
    return 0;
}
#endif
