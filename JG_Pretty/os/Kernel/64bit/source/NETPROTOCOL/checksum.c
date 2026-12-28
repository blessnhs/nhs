/**
 *  파일 : NETPROTOCOL/checksum.c
 *
 *  전체 기능 : 인터넷 검사 합: 묶음이 오는 길에 깨지지 않았는지 확인하는 16비트 값
 *    16비트씩 모두 더하고, 넘친 부분을 다시 더한 뒤, 비트를 뒤집은 값이다
 *
 *  이 파일을 쓰는 곳 : NETPROTOCOL/tcp.c, NETPROTOCOL/ndp.c, NETPROTOCOL/tcp6.c, NETPROTOCOL/icmp.c, NETPROTOCOL/ip.c, NETPROTOCOL/udp.c, NETPROTOCOL/icmp6.c, NETPROTOCOL/udp6.c
 */
/*
 *  Thread-safe RFC 1071 / RFC 768 / RFC 2460 internet checksum routines
 *  (No shared static buffers - safe for concurrent RX/TX across cores)
 */

#include "ip.h"
#include "checksum.h"
#include "../Utility.h"

/**
 *  자료를 더하기 (한 번에 32바이트씩, 큰 수에 모아 더한다)
 *
 *  기능   : One's complement sums can be added in any word size and folded later, so 32 bytes are
 *           summed per step as eight 32-bit words in a 64-bit accumulator.
 *  입력   : start (unsigned int) - 앞에서 더한 값 (이어서 더할 때)
 *           _buf (const void*) - 자료
 *           len (int) - 바이트 수
 *  반환   : unsigned int - 32비트로 줄인 합
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → ndp_send_rrequest() → checksum16_ipv6() → checksum16_acc()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetRunDhcp() → dhcp_config_if() → ndp_send_rrequest() → checksum16_ipv6() → checksum16_acc()
 *  호출하는 곳 : checksum16(), checksum16_tcp(), checksum16_udp(), checksum16_ipv6()
 */
static unsigned int checksum16_acc (unsigned int start, const void *_buf, int len)
{
	const unsigned char *p = (const unsigned char *) _buf;
	unsigned long sum = start;

	while (len >= 32) {
		const unsigned int *w = (const unsigned int *) p;	/* x86 allows unaligned loads */
		sum += (unsigned long) w[0] + w[1] + w[2] + w[3] + w[4] + w[5] + w[6] + w[7];
		p += 32;
		len -= 32;
	}
	while (len > 1) {
		// [비트] 두 바이트를 16비트 하나로 합친다 (낮은 바이트가 먼저)
		sum += (unsigned long) (p[0] | ((unsigned int) p[1] << 8));
		p += 2;
		len -= 2;
	}
	if (len == 1)
		sum += p[0];

	// [비트] 32비트를 넘은 부분을 아래에 다시 더한다
	while (sum >> 32)
		sum = (sum & 0xffffffffUL) + (sum >> 32);
	return (unsigned int) ((sum & 0xffff) + (sum >> 16));
}

/**
 *  합을 16비트로 줄이고 비트 뒤집기
 *
 *  입력   : sum (unsigned int) - 합
 *  반환   : unsigned short - 검사 합
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → ndp_send_rrequest() → checksum16_ipv6() → checksum16_fold()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetRunDhcp() → dhcp_config_if() → ndp_send_rrequest() → checksum16_ipv6() → checksum16_fold()
 *  호출하는 곳 : checksum16(), checksum16_tcp(), checksum16_udp(), checksum16_ipv6()
 */
static unsigned short checksum16_fold (unsigned int sum)
{
	// [비트] 16비트를 넘은 부분을 아래에 다시 더한다
	while (sum >> 16)
		sum = (sum & 0xffff) + (sum >> 16);

	// [비트] 모든 비트를 뒤집는다
	return (unsigned short) (~sum & 0xffff);
}

/**
 *  자료의 검사 합 (IP 머리, ICMP)
 *
 *  기능   : Standard 16-bit one's complement checksum (returns network byte order value)
 *  입력   : _buf (void*) - 자료
 *           len (int) - 바이트 수
 *  반환   : unsigned short - 검사 합 (네트워크 순서). 맞는 자료를 검사하면 0
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ping() → net_proto_icmp_ping() → net_proto_icmp_send() → checksum16()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_send() → send() → net_proto_udp_send() → net_proto_udp_write() → net_proto_ip_send() → checksum16()
 *  호출하는 곳 : net_proto_icmp_send(), net_proto_ip_send(), frame_send()
 *  호출하는 함수 : checksum16_fold(), checksum16_acc()
 */
unsigned short checksum16 (void *_buf, int len)
{
	if (!_buf || len <= 0)
		return 0;

	return checksum16_fold (checksum16_acc (0, _buf, len));
}

/**
 *  TCP의 검사 합 (IP 주소도 함께 더한다)
 *
 *  기능   : IPv4 TCP checksum with pseudo-header
 *  입력   : ip_source (net_ipv4) - 보내는 쪽 주소
 *           ip_dest (net_ipv4) - 받는 쪽 주소
 *           tcp_buf (void*) - TCP 머리와 자료
 *           len (int) - 바이트 수
 *  반환   : unsigned short - 검사 합
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_proto_tcp_loopback() → HandleIPPacket() → checksum16_tcp()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect() → tcp_send_segment() → tcp_output() → frame_send() → checksum16_tcp()
 *  호출하는 곳 : loop_send(), frame_send(), HandleIPPacket()
 *  호출하는 함수 : memcpy(), checksum16_acc(), checksum16_fold()
 */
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

/**
 *  UDP의 검사 합 (IP 주소도 함께 더한다)
 *
 *  기능   : IPv4 UDP checksum with pseudo-header (RFC 768: 0x0000 -> 0xFFFF)
 *  입력   : ip_source (net_ipv4) - 보내는 쪽 주소
 *           ip_dest (net_ipv4) - 받는 쪽 주소
 *           udp_buf (void*) - UDP 머리와 자료
 *           len (int) - 바이트 수
 *  반환   : unsigned short - 검사 합. 0이면 0xFFFF로 바꾼다 (0은 "검사하지 않음"이라는 뜻이다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_send() → send() → net_proto_udp_send() → net_proto_udp_write() → checksum16_udp()
 *           또는 부트로더 → START → Main() → … → dhcp_config_if() → send() → net_proto_udp_send() → net_proto_udp_write() → checksum16_udp()
 *  호출하는 곳 : net_proto_udp_write()
 *  호출하는 함수 : memcpy(), checksum16_acc(), checksum16_fold()
 */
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

/**
 *  IPv6에서 TCP, UDP, ICMPv6의 검사 합
 *
 *  기능   : IPv6 upper-layer checksum (ICMPv6 / TCPv6 / UDPv6) with 40-byte pseudo-header
 *  입력   : ip_source (net_ipv6) - 보내는 쪽 주소
 *           ip_dest (net_ipv6) - 받는 쪽 주소
 *           buf (void*) - 머리와 자료
 *           len (int) - 바이트 수
 *           proto (unsigned char) - 종류 (6 = TCP, 17 = UDP, 58 = ICMPv6)
 *  반환   : unsigned short - 검사 합
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → ndp_send_rrequest() → checksum16_ipv6()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetRunDhcp() → dhcp_config_if() → ndp_send_rrequest() → checksum16_ipv6()
 *  호출하는 곳 : net_proto_icmp6_send(), ndp_send_rrequest(), ndp_send_nbrequest(), ndp_send_nbreply(), net_proto_tcp6_handler(), net_proto_tcp6_write(), net_proto_udp6_write()
 *  호출하는 함수 : memset(), memcpy(), checksum16_acc(), checksum16_fold()
 */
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
