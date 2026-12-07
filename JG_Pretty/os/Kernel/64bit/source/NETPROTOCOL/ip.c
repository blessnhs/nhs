#include "eth.h"
#include "net.h"
#include "if.h"
#include "packet.h"
#include "ip.h"
#include "tcp.h"
#include "checksum.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../console.h"

static unsigned short ip_ident = 1;

void net_proto_ip_print (net_ipv4 ip)
{
	unsigned char a = (unsigned char) (ip & 0xff);
	unsigned char b = (unsigned char) ((ip >> 8) & 0xff);
	unsigned char c = (unsigned char) ((ip >> 16) & 0xff);
	unsigned char d = (unsigned char) ((ip >> 24) & 0xff);

	Printf ("%d.%d.%d.%d", a, b, c, d);
}

/* Convert dotted-decimal IPv4 string to net_ipv4 without mutating caller buffer */
net_ipv4 net_proto_ip_convert (char *ip)
{
	if (!ip)
		return 0;

	unsigned int parts[4];
	int part = 0;
	const char *p = ip;

	while (*p == ' ' || *p == '\t')
		p++;

	while (part < 4) {
		if (*p < '0' || *p > '9')
			return 0;

		unsigned int val = 0;
		int digits = 0;
		while (*p >= '0' && *p <= '9') {
			val = val * 10 + (unsigned int) (*p - '0');
			if (val > 255)
				return 0;
			p++;
			digits++;
		}
		if (digits == 0)
			return 0;

		parts[part++] = val;

		if (part < 4) {
			if (*p != '.')
				return 0;
			p++;
		}
	}

	if (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n')
		return 0;

	return NET_IPV4_TO_ADDR (parts[0], parts[1], parts[2], parts[3]);
}

/* Convert net_ipv4 to dotted-decimal string */
unsigned net_proto_ip_convert2 (net_ipv4 ip, char *ip_addr)
{
	if (!ip_addr)
		return 0;

	unsigned char a = (unsigned char) (ip & 0xff);
	unsigned char b = (unsigned char) ((ip >> 8) & 0xff);
	unsigned char c = (unsigned char) ((ip >> 16) & 0xff);
	unsigned char d = (unsigned char) ((ip >> 24) & 0xff);

	SPrintf (ip_addr, "%d.%d.%d.%d", a, b, c, d);
	return 1;
}

/*
 * Determine whether IPv4 destination is off-link (requires default gateway).
 * Returns 0 if on-link (direct ARP), 1 if off-link (route via netif->gw).
 */
unsigned net_proto_ip_network (net_ipv4 ip)
{
	/* Broadcast / unspecified / loopback are never sent to gateway */
	if (ip == 0 || ip == 0xffffffff)
		return 0;
	if ((ip & 0xff) == 127)
		return 0;

	netif_t *eth = netif_findbyname ("eth0");
	if (!eth || eth->ip == 0 || eth->netmask == 0) {
		unsigned char a = (unsigned char) (ip & 0xff);
		if (a == 192 || a == 10 || a == 127 || a == 255)
			return 0;
		return 1;
	}

	if ((ip & eth->netmask) == (eth->ip & eth->netmask))
		return 0;

	return 1;
}

/* Send IPv4 packet over Ethernet */
unsigned net_proto_ip_send (netif_t *netif, packet_t *packet, proto_ip_t *ip, char *buf, unsigned len)
{
	if (!netif || !packet || !ip)
		return 0;

	unsigned head_len = (unsigned) ip->head_len * 4;
	if (head_len < 20) {
		ip->head_len = 5;
		head_len = 20;
	}

	ip->ver = 4;
	ip->res0 = 0;
	ip->ident = swap16 (ip_ident++);
	ip->total_len = swap16 ((unsigned short) (head_len + len));
	ip->checksum = 0;
	ip->checksum = checksum16 (ip, (int) head_len);

	if (head_len + len > NET_PACKET_MTU + 64)
		return 0;

	char *buf_ip = (char *) NEW (head_len + len);
	if (!buf_ip)
		return 0;

	memcpy (buf_ip, (char *) ip, head_len);
	if (len > 0 && buf)
		memcpy (buf_ip + head_len, buf, len);

	unsigned ret = net_packet_send (netif, packet, buf_ip, head_len + len);
	DEL (buf_ip);

	return ret;
}

/* Handle received IPv4 packet */
unsigned net_proto_ip_handler (packet_t *packet, char *buf, unsigned len)
{
	if (!packet || !buf || len < sizeof (proto_ip_t))
		return 0;

	proto_ip_t *ip = (proto_ip_t *) buf;

	if (ip->ver != 4)
		return 0;

	unsigned head_len = (unsigned) ip->head_len * 4;
	unsigned total_len = (unsigned) ntohs (ip->total_len);

	if (head_len < 20 || total_len < head_len || total_len > len)
		return 0;

	unsigned payload_len = total_len - head_len;
	char *payload = buf + head_len;

	switch (ip->proto) {
		case NET_PROTO_IP_TYPE_ICMP:
			return net_proto_icmp_handler (packet, ip, payload, payload_len);
		case NET_PROTO_IP_TYPE_TCP:
			HandleIPPacket (ip->ip_source, ip->ip_dest, payload, payload_len);
			return 1;
		case NET_PROTO_IP_TYPE_UDP:
			return net_proto_udp_handler (packet, ip, payload, payload_len);
		case NET_PROTO_IP_TYPE_TUN6:
			return net_proto_tun6_handler (packet, ip, payload, payload_len);
	}

	return 1;
}

/* Convert ASCII dotted-decimal IPv4 string to network-order 32-bit integer */
unsigned inet_addr (const char *src)
{
	if (!src)
		return 0;

	return net_proto_ip_convert ((char *) src);
}
