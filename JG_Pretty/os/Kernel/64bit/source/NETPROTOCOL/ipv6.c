#include "eth.h"
#include "net.h"
#include "if.h"
#include "packet.h"
#include "ip.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../console.h"

void NET_IPV6_TO_ADDR (net_ipv6 ip, unsigned short a, unsigned short b, unsigned short c, unsigned short d,
	unsigned short e, unsigned short f, unsigned short g, unsigned short h)
{
	ip[0] = swap16 (a);
	ip[1] = swap16 (b);
	ip[2] = swap16 (c);
	ip[3] = swap16 (d);
	ip[4] = swap16 (e);
	ip[5] = swap16 (f);
	ip[6] = swap16 (g);
	ip[7] = swap16 (h);
}

unsigned net_proto_ipv6_cmp (net_ipv6 ip, net_ipv6 ip2)
{
	for (unsigned i = 0; i < 8; i++) {
		if (ip[i] != ip2[i])
			return 0;
	}
	return 1;
}

unsigned net_proto_ipv6_is_unspecified (const net_ipv6 ip)
{
	for (unsigned i = 0; i < 8; i++) {
		if (ip[i] != 0)
			return 0;
	}
	return 1;
}

unsigned net_proto_ipv6_is_linklocal (const net_ipv6 ip)
{
	unsigned short w0 = swap16 (ip[0]);
	return ((w0 & 0xffc0) == 0xfe80) ? 1 : 0;
}

unsigned net_proto_ipv6_is_multicast (const net_ipv6 ip)
{
	unsigned short w0 = swap16 (ip[0]);
	return ((w0 & 0xff00) == 0xff00) ? 1 : 0;
}

/* Check if IPv6 address is IPv4-mapped (::ffff:a.b.c.d) */
unsigned net_proto_ipv6_is_v4mapped (const net_ipv6 ip, net_ipv4 *out_v4)
{
	if (ip[0] == 0 && ip[1] == 0 && ip[2] == 0 && ip[3] == 0 &&
		ip[4] == 0 && ip[5] == 0xffff) {
		if (out_v4) {
			unsigned char *b = (unsigned char *) &ip[6];
			*out_v4 = NET_IPV4_TO_ADDR (b[0], b[1], b[2], b[3]);
		}
		return 1;
	}
	return 0;
}

/* Construct IPv4-mapped IPv6 address ::ffff:a.b.c.d */
void net_proto_ipv6_make_v4mapped (net_ipv4 v4, net_ipv6 out_v6)
{
	memset (out_v6, 0, sizeof (net_ipv6));
	out_v6[5] = 0xffff;
	memcpy (&out_v6[6], &v4, 4);
}

/* Check whether an IPv6 address matches any local address on netif (global or link-local) */
unsigned net_proto_ipv6_is_local_addr (netif_t *netif, const net_ipv6 ip)
{
	if (!netif)
		return 0;
	if (net_proto_ipv6_cmp (netif->ipv6, (unsigned short *) ip))
		return 1;
	if (net_proto_ipv6_cmp (netif->ipv6_ll, (unsigned short *) ip))
		return 1;
	return 0;
}

/* Choose appropriate source IPv6 address for a given destination (RFC 6724 scope matching) */
void net_proto_ipv6_select_src (netif_t *netif, const net_ipv6 dest, net_ipv6 src_out)
{
	if (!netif) {
		memset (src_out, 0, sizeof (net_ipv6));
		return;
	}

	if (net_proto_ipv6_is_linklocal (dest) ||
		(net_proto_ipv6_is_multicast (dest) && (swap16 (dest[0]) & 0x000f) <= 2) ||
		net_proto_ipv6_is_unspecified (netif->ipv6)) {
		memcpy (src_out, netif->ipv6_ll, sizeof (net_ipv6));
	} else {
		memcpy (src_out, netif->ipv6, sizeof (net_ipv6));
	}
}

/* Format IPv6 address in RFC 5952 compressed form (supports ::ffff:a.b.c.d) */
unsigned net_proto_ipv6_format (const net_ipv6 ip, char *out, int outlen)
{
	if (!out || outlen < 4)
		return 0;

	net_ipv4 v4 = 0;
	if (net_proto_ipv6_is_v4mapped (ip, &v4)) {
		char v4str[20];
		net_proto_ip_convert2 (v4, v4str);
		SPrintf (out, "::ffff:%s", v4str);
		return 1;
	}

	unsigned short words[8];
	for (int i = 0; i < 8; i++)
		words[i] = swap16 (ip[i]);

	/* Find longest run of zeros (length >= 2) */
	int best_start = -1, best_len = 0;
	int cur_start = -1, cur_len = 0;
	for (int i = 0; i < 8; i++) {
		if (words[i] == 0) {
			if (cur_start == -1) {
				cur_start = i;
				cur_len = 1;
			} else {
				cur_len++;
			}
			if (cur_len > best_len) {
				best_start = cur_start;
				best_len = cur_len;
			}
		} else {
			cur_start = -1;
			cur_len = 0;
		}
	}
	if (best_len < 2) {
		best_start = -1;
		best_len = 0;
	}

	static const char hex[] = "0123456789abcdef";
	int pos = 0;

	for (int i = 0; i < 8; ) {
		if (i == best_start) {
			if (pos + 2 >= outlen)
				break;
			out[pos++] = ':';
			out[pos++] = ':';
			i += best_len;
			continue;
		}
		if (i > 0 && !(best_start != -1 && i == best_start + best_len)) {
			if (pos + 1 >= outlen)
				break;
			out[pos++] = ':';
		}

		unsigned short w = words[i];
		char tmp[5];
		int tlen = 0;
		if (w == 0) {
			tmp[tlen++] = '0';
		} else {
			int started = 0;
			for (int shift = 12; shift >= 0; shift -= 4) {
				unsigned nibble = (w >> shift) & 0xf;
				if (nibble || started || shift == 0) {
					tmp[tlen++] = hex[nibble];
					started = 1;
				}
			}
		}
		for (int k = 0; k < tlen && pos + 1 < outlen; k++)
			out[pos++] = tmp[k];
		i++;
	}

	out[pos] = '\0';
	return 1;
}

void net_proto_ipv6_print (net_ipv6 ip)
{
	char buf[48];
	net_proto_ipv6_format (ip, buf, sizeof (buf));
	Printf ("%s", buf);
}

static int hex_val (char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

/*
 * Parse RFC 4291 / RFC 5952 IPv6 string without mutating caller string.
 * Supports full form, compressed "::" form (::1, fec0::2, fe80::1),
 * bracketed "[fec0::2]", and IPv4-mapped form (::ffff:10.0.2.2).
 */
unsigned net_proto_ipv6_convert (net_ipv6 dest, char *ip)
{
	if (!dest || !ip)
		return 0;

	const char *p = ip;
	while (*p == ' ' || *p == '\t')
		p++;

	int bracketed = 0;
	if (*p == '[') {
		bracketed = 1;
		p++;
	}

	unsigned short head[8];
	unsigned short tail[8];
	int head_cnt = 0;
	int tail_cnt = 0;
	int seen_double_colon = 0;

	if (p[0] == ':' && p[1] == ':') {
		seen_double_colon = 1;
		p += 2;
	}

	while (*p && *p != ']' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != '%') {
		/* Check if remaining token is a trailing dotted IPv4 address (e.g. ::ffff:10.0.2.2) */
		const char *scan = p;
		int has_dot = 0;
		while (*scan && *scan != ':' && *scan != ']' && *scan != ' ' && *scan != '%') {
			if (*scan == '.')
				has_dot = 1;
			scan++;
		}

		if (has_dot) {
			char v4buf[20];
			int vlen = (int) (scan - p);
			if (vlen <= 0 || vlen >= (int) sizeof (v4buf))
				return 0;
			memcpy (v4buf, p, vlen);
			v4buf[vlen] = '\0';

			net_ipv4 v4 = net_proto_ip_convert (v4buf);
			if (v4 == 0 && strcmp (v4buf, "0.0.0.0") != 0)
				return 0;

			unsigned char *b = (unsigned char *) &v4;
			unsigned short w0 = (unsigned short) (((unsigned short) b[0] << 8) | b[1]);
			unsigned short w1 = (unsigned short) (((unsigned short) b[2] << 8) | b[3]);

			if (seen_double_colon) {
				if (tail_cnt + 2 > 8)
					return 0;
				tail[tail_cnt++] = w0;
				tail[tail_cnt++] = w1;
			} else {
				if (head_cnt + 2 > 8)
					return 0;
				head[head_cnt++] = w0;
				head[head_cnt++] = w1;
			}
			p = scan;
			break;
		}

		/* Parse 1..4 hex digits */
		unsigned int val = 0;
		int digits = 0;
		while (*p) {
			int hv = hex_val (*p);
			if (hv < 0)
				break;
			val = (val << 4) | (unsigned int) hv;
			digits++;
			if (digits > 4)
				return 0;
			p++;
		}
		if (digits == 0)
			return 0;

		if (seen_double_colon) {
			if (tail_cnt >= 8)
				return 0;
			tail[tail_cnt++] = (unsigned short) val;
		} else {
			if (head_cnt >= 8)
				return 0;
			head[head_cnt++] = (unsigned short) val;
		}

		if (*p == ':') {
			p++;
			if (*p == ':') {
				if (seen_double_colon)
					return 0; /* Only one "::" allowed */
				seen_double_colon = 1;
				p++;
			} else if (*p == '\0' || *p == ']' || *p == ' ' || *p == '%') {
				return 0; /* Trailing single ':' is invalid */
			}
		} else if (*p != '\0' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != '%') {
			return 0;
		}
	}

	if (bracketed && *p != ']')
		return 0;

	if (!seen_double_colon) {
		if (head_cnt != 8)
			return 0;
		for (int i = 0; i < 8; i++)
			dest[i] = swap16 (head[i]);
	} else {
		if (head_cnt + tail_cnt > 7)
			return 0;
		int zero_cnt = 8 - head_cnt - tail_cnt;
		int idx = 0;
		for (int i = 0; i < head_cnt; i++)
			dest[idx++] = swap16 (head[i]);
		for (int i = 0; i < zero_cnt; i++)
			dest[idx++] = 0;
		for (int i = 0; i < tail_cnt; i++)
			dest[idx++] = swap16 (tail[i]);
	}

	return 1;
}

/*
 * Determine whether IPv6 destination is off-link (requires default IPv6 router).
 * Returns 0 if on-link (direct NDP), 1 if off-link (route via netif->gwv6).
 */
unsigned net_proto_ipv6_network (net_ipv6 ip)
{
	/* Link-local fe80::/10 and multicast ff00::/8 are always on-link */
	if (net_proto_ipv6_is_linklocal (ip) || net_proto_ipv6_is_multicast (ip))
		return 0;

	/* Loopback ::1 and unspecified :: are on-link */
	if (ip[0] == 0 && ip[1] == 0 && ip[2] == 0 && ip[3] == 0 &&
		ip[4] == 0 && ip[5] == 0 && ip[6] == 0)
		return 0;

	/* Check same /64 prefix as eth0 global IPv6 */
	netif_t *eth = netif_findbyname ("eth0");
	if (eth && !net_proto_ipv6_is_unspecified (eth->ipv6)) {
		if (ip[0] == eth->ipv6[0] && ip[1] == eth->ipv6[1] &&
			ip[2] == eth->ipv6[2] && ip[3] == eth->ipv6[3])
			return 0;
	}

	/* Site-local fec0::/64 (QEMU SLIRP default) or ULA fc00::/7 on local link */
	unsigned short w0 = swap16 (ip[0]);
	if (w0 == 0xfec0 && ip[1] == 0 && ip[2] == 0 && ip[3] == 0)
		return 0;

	return 1;
}

/* Send IPv6 packet over Ethernet */
unsigned net_proto_ipv6_send (netif_t *netif, packet_t *packet, proto_ipv6_t *ip, char *buf, unsigned len)
{
	if (!netif || !packet || !ip)
		return 0;

	if (sizeof (proto_ipv6_t) + len > NET_PACKET_MTU + 64)
		return 0;

	ip->ver = 0x60;
	ip->pl_len = swap16 ((unsigned short) len);

	char *buf_ip = (char *) NEW (sizeof (proto_ipv6_t) + len);
	if (!buf_ip)
		return 0;

	memcpy (buf_ip, (char *) ip, sizeof (proto_ipv6_t));
	if (len > 0 && buf)
		memcpy (buf_ip + sizeof (proto_ipv6_t), buf, len);

	unsigned ret = net_packet_send (netif, packet, buf_ip, sizeof (proto_ipv6_t) + len);
	DEL (buf_ip);

	return ret;
}

/* Handle received IPv6 packet */
unsigned net_proto_ipv6_handler (packet_t *packet, char *buf, unsigned len)
{
	if (!packet || !buf || len < sizeof (proto_ipv6_t))
		return 0;

	proto_ipv6_t *ip = (proto_ipv6_t *) buf;

	/* Verify IPv6 version nibble == 6 */
	if ((ip->ver >> 4) != 6)
		return 0;

	unsigned data_len = (unsigned) swap16 (ip->pl_len);
	unsigned avail = len - sizeof (proto_ipv6_t);
	if (data_len > avail)
		return 0;

	char *payload = buf + sizeof (proto_ipv6_t);

	switch (ip->nhead) {
		case NET_PROTO_IP_TYPE_ICMP6:
			return net_proto_icmp6_handler (packet, ip, payload, data_len);
		case NET_PROTO_IP_TYPE_TCP6:
			return net_proto_tcp6_handler (packet, ip, payload, data_len, 0);
		case NET_PROTO_IP_TYPE_UDP6:
			return net_proto_udp6_handler (packet, ip, payload, data_len);
	}

	return 1;
}
