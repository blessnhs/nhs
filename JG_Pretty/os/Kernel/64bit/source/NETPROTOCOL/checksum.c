/*
 *  Thread-safe RFC 1071 / RFC 768 / RFC 2460 internet checksum routines
 *  (No shared static buffers - safe for concurrent RX/TX across cores)
 */

#include "ip.h"
#include "checksum.h"
#include "../Utility.h"

static unsigned int checksum16_acc (unsigned int sum, const void *_buf, int len)
{
	const unsigned char *p = (const unsigned char *) _buf;

	while (len > 1) {
		unsigned short word = (unsigned short) p[0] | ((unsigned short) p[1] << 8);
		sum += word;
		p += 2;
		len -= 2;
	}

	if (len == 1) {
		sum += (unsigned short) p[0];
	}

	return sum;
}

static unsigned short checksum16_fold (unsigned int sum)
{
	while (sum >> 16)
		sum = (sum & 0xffff) + (sum >> 16);

	return (unsigned short) (~sum & 0xffff);
}

/* Standard 16-bit one's complement checksum (returns network byte order value) */
unsigned short checksum16 (void *_buf, int len)
{
	if (!_buf || len <= 0)
		return 0;

	return checksum16_fold (checksum16_acc (0, _buf, len));
}

/* IPv4 TCP checksum with pseudo-header */
unsigned short checksum16_tcp (net_ipv4 ip_source, net_ipv4 ip_dest, void *tcp_buf, int len)
{
	if (!tcp_buf || len <= 0)
		return 0;

	unsigned char pseudo[12];
	unsigned short nlen = swap16 ((unsigned short) len);

	memcpy (pseudo + 0, &ip_source, 4);
	memcpy (pseudo + 4, &ip_dest, 4);
	pseudo[8] = 0;
	pseudo[9] = NET_PROTO_IP_TYPE_TCP;
	memcpy (pseudo + 10, &nlen, 2);

	unsigned int sum = checksum16_acc (0, pseudo, 12);
	sum = checksum16_acc (sum, tcp_buf, len);
	return checksum16_fold (sum);
}

/* IPv4 UDP checksum with pseudo-header (RFC 768: 0x0000 -> 0xFFFF) */
unsigned short checksum16_udp (net_ipv4 ip_source, net_ipv4 ip_dest, void *udp_buf, int len)
{
	if (!udp_buf || len <= 0)
		return 0;

	unsigned char pseudo[12];
	unsigned short nlen = swap16 ((unsigned short) len);

	memcpy (pseudo + 0, &ip_source, 4);
	memcpy (pseudo + 4, &ip_dest, 4);
	pseudo[8] = 0;
	pseudo[9] = NET_PROTO_IP_TYPE_UDP;
	memcpy (pseudo + 10, &nlen, 2);

	unsigned int sum = checksum16_acc (0, pseudo, 12);
	sum = checksum16_acc (sum, udp_buf, len);
	unsigned short csum = checksum16_fold (sum);
	return (csum == 0) ? 0xffff : csum;
}

/* IPv6 upper-layer checksum (ICMPv6 / TCPv6 / UDPv6) with 40-byte pseudo-header */
unsigned short checksum16_ipv6 (net_ipv6 ip_source, net_ipv6 ip_dest, void *buf, int len, unsigned char proto)
{
	if (!buf || len <= 0)
		return 0;

	unsigned char pseudo[40];
	unsigned int nlen = swap32 ((unsigned int) len);

	memset (pseudo, 0, sizeof (pseudo));
	memcpy (pseudo + 0, ip_source, 16);
	memcpy (pseudo + 16, ip_dest, 16);
	memcpy (pseudo + 32, &nlen, 4);
	pseudo[39] = proto;

	unsigned int sum = checksum16_acc (0, pseudo, 40);
	sum = checksum16_acc (sum, buf, len);
	unsigned short csum = checksum16_fold (sum);

	/* RFC 2460 Section 8.1: IPv6 UDP checksum of 0 MUST be transmitted as 0xFFFF */
	if (proto == NET_PROTO_IP_TYPE_UDP6 && csum == 0)
		csum = 0xffff;

	return csum;
}
