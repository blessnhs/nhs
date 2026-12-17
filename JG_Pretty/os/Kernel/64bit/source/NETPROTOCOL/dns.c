#include "eth.h"
#include "net.h"
#include "if.h"
#include "ip.h"
#include "packet.h"
#include "dns.h"
#include "socket.h"
#include "../DynamicMemory.h"
#include "../Utility.h"

dns_cache_t dns_cache_list;
net_ipv4 dns_ip;
net_ipv4 dns_ip2;
unsigned short dns_trans = 1024;

#define DEFAULT_DNS_ADDRESS   NET_IPV4_TO_ADDR (164, 124, 101, 2)
#define DEFAULT_DNS2_ADDRESS  NET_IPV4_TO_ADDR (203, 248, 252, 2)

int dns_cache_add (char *hostname, unsigned char len, void *ip, unsigned char type);

unsigned dns_addr (net_ipv4 dns)
{
	dns_ip = dns;
	return 1;
}

net_ipv4 dns_addr_get ()
{
	return dns_ip;
}

unsigned dns_addr2 (net_ipv4 dns)
{
	dns_ip2 = dns;
	return 1;
}

net_ipv4 dns_addr2_get ()
{
	return dns_ip2;
}

/* Skip a DNS domain name (supports RFC 1035 label sequences and 0xC0 compression pointers) */
static int dns_skip_name (const unsigned char *pkt, int pkt_len, int off)
{
	int safety = 0;
	while (off < pkt_len && safety++ < 128) {
		unsigned char len = pkt[off];
		if (len == 0)
			return off + 1;
		if ((len & 0xc0) == 0xc0) {
			if (off + 2 > pkt_len)
				return -1;
			return off + 2;
		}
		off += 1 + len;
	}
	return -1;
}

static int dns_query_server (net_ipv4 server_ip, char *hostname, void *ip, unsigned char type)
{
	if (server_ip == 0 || !ip || !hostname || (type != 4 && type != 16))
		return 0;

	unsigned short len = (unsigned short) strlen (hostname);
	if (len == 0 || len > 250)
		return 0;

	int sock = socket (AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (sock < 0)
		return 0;

	sockaddr_in serverSock;
	memset (&serverSock, 0, sizeof (serverSock));
	serverSock.sin_family = AF_INET;
	serverSock.sin_port = htons (DEFAULT_DNS_PORT);
	serverSock.sin_addr = server_ip;

	if (connect (sock, (sockaddr *) &serverSock, sizeof (serverSock)) == -1) {
		sclose (sock);
		return 0;
	}

	unsigned qlen = sizeof (proto_dns_t) + len + 2 + 4;
	proto_dns_t *dns = (proto_dns_t *) NEW (qlen);
	if (!dns) {
		sclose (sock);
		return 0;
	}

	memset (dns, 0, qlen);
	unsigned short txid = swap16 (dns_trans++);
	dns->trans = txid;
	dns->flags = swap16 (0x0100);
	dns->question = swap16 (1);

	unsigned char *q = (unsigned char *) dns + sizeof (proto_dns_t);
	unsigned pos = 0;
	unsigned label_start = 0;
	unsigned i = 0;
	while (i <= len) {
		if (i == len || hostname[i] == '.') {
			unsigned l = i - label_start;
			q[pos++] = (unsigned char) l;
			if (l > 0) {
				memcpy (q + pos, hostname + label_start, l);
				pos += l;
			}
			label_start = i + 1;
		}
		i++;
	}
	q[pos++] = 0;

	unsigned short dtype = (type == 16) ? swap16 (28) : swap16 (1);
	unsigned short dclass = swap16 (1);
	memcpy (q + pos, &dtype, 2);
	pos += 2;
	memcpy (q + pos, &dclass, 2);
	pos += 2;

	int sent = send (sock, (char *) dns, sizeof (proto_dns_t) + pos, 0);
	DEL (dns);

	if (sent <= 0) {
		sclose (sock);
		return 0;
	}

	unsigned char buf[512];
	memset (buf, 0, sizeof (buf));
	int ret = recv (sock, (char *) buf, sizeof (buf), 0);
	sclose (sock);

	if (ret < (int) sizeof (proto_dns_t))
		return 0;

	proto_dns_t *res = (proto_dns_t *) buf;
	unsigned short flags = ntohs (res->flags);
	if (res->trans != txid || (flags & 0x800f) != 0x8000)
		return 0;

	unsigned short qdcount = ntohs (res->question);
	unsigned short ancount = ntohs (res->answer);
	if (ancount == 0)
		return 0;

	int off = (int) sizeof (proto_dns_t);
	for (unsigned short qi = 0; qi < qdcount; qi++) {
		off = dns_skip_name (buf, ret, off);
		if (off < 0 || off + 4 > ret)
			return 0;
		off += 4;
	}

	unsigned short want_type = (type == 16) ? 28 : 1;
	for (unsigned short ai = 0; ai < ancount; ai++) {
		off = dns_skip_name (buf, ret, off);
		if (off < 0 || off + 10 > ret)
			return 0;

		unsigned short rtype = (unsigned short) (((unsigned short) buf[off] << 8) | buf[off + 1]);
		unsigned short rclass = (unsigned short) (((unsigned short) buf[off + 2] << 8) | buf[off + 3]);
		unsigned short rdlen = (unsigned short) (((unsigned short) buf[off + 8] << 8) | buf[off + 9]);
		off += 10;

		if (off + rdlen > ret)
			return 0;

		if (rclass == 1 && rtype == want_type && rdlen == type) {
			memcpy (ip, buf + off, type);
			dns_cache_add (hostname, (unsigned char) len, ip, type);
			return 1;
		}
		off += rdlen;
	}

	return 0;
}

int dns_send_request (char *hostname, void *ip, unsigned char type)
{
	if (dns_query_server (dns_ip, hostname, ip, type) == 1)
		return 1;

	/* Fallback to Alternate (Secondary) DNS server if configured */
	if (dns_ip2 != 0 && dns_ip2 != dns_ip) {
		if (dns_query_server (dns_ip2, hostname, ip, type) == 1)
			return 1;
	}

	return 0;
}

/* DNS Cache (keyed by BOTH hostname and address family type 4/16) */
int dns_cache_add (char *hostname, unsigned char len, void *ip, unsigned char type)
{
	if (!ip || !hostname || !type)
		return 0;

	dns_cache_t *cache;
	for (cache = dns_cache_list.next; cache != &dns_cache_list; cache = cache->next) {
		if (cache->type == type && !strcmp (cache->hostname, hostname)) {
			memcpy (cache->ip, ip, type);
			return 1;
		}
	}

	cache = (dns_cache_t *) NEW (sizeof (dns_cache_t));
	if (!cache)
		return 0;

	cache->type = type;
	cache->ip = NEW (type);
	if (!cache->ip) {
		DEL (cache);
		return 0;
	}
	memcpy (cache->ip, ip, type);

	cache->len = len;
	cache->hostname = (char *) NEW ((unsigned) len + 1);
	if (!cache->hostname) {
		DEL (cache->ip);
		DEL (cache);
		return 0;
	}

	memcpy (cache->hostname, hostname, len);
	cache->hostname[len] = '\0';

	cache->next = &dns_cache_list;
	cache->prev = dns_cache_list.prev;
	cache->prev->next = cache;
	cache->next->prev = cache;
	return 1;
}

int dns_cache_get (char *hostname, void *ip, unsigned char type)
{
	if (!ip || !hostname)
		return -1;

	dns_cache_t *cache;
	for (cache = dns_cache_list.next; cache != &dns_cache_list; cache = cache->next) {
		if (cache->type == type && !strcmp (cache->hostname, hostname)) {
			memcpy (ip, cache->ip, cache->type);
			return 1;
		}
	}

	return 0;
}

unsigned init_net_proto_dns ()
{
	dns_cache_list.next = &dns_cache_list;
	dns_cache_list.prev = &dns_cache_list;

	dns_trans = 1024;
	dns_addr (DEFAULT_DNS_ADDRESS);
	dns_addr2 (DEFAULT_DNS2_ADDRESS);

	return 1;
}
