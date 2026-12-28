/**
 *  파일 : NETPROTOCOL/ip.c
 *
 *  전체 기능 : IP (IPv4): 주소 다루기와 묶음 보내기, 받기
 *    주소는 32비트 수 하나에 첫 자리가 가장 아래 바이트로 들어 있다 (192.168.0.1 = 0x0100A8C0)
 *
 *  이 파일을 쓰는 곳 : ConsoleShell.c, MODULE/ftp.c, NETPROTOCOL/socket.c, NetworkSettings.c, NETPROTOCOL/ipv6.c, NETPROTOCOL/arp.c, NETPROTOCOL/icmp.c, NETPROTOCOL/udp.c, NETPROTOCOL/dhcp.c, NETPROTOCOL/if.c 외 2곳
 */
#include "eth.h"
#include "net.h"
#include "if.h"
#include "packet.h"
#include "ip.h"
#include "tcp.h"
#include "checksum.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Console.h"

static unsigned short ip_ident = 1;

/**
 *  주소를 콘솔에 찍기
 *
 *  입력   : ip (net_ipv4) - IP 주소
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] SVR() → net_proto_ip_print()
 *  호출하는 곳 : SVR(), connectServer(), connectServer2()
 *  호출하는 함수 : printf()
 */
void net_proto_ip_print (net_ipv4 ip)
{
	// [비트] 아래 바이트부터 한 바이트씩 꺼내면 점으로 나뉜 네 수가 된다
	unsigned char a = (unsigned char) (ip & 0xff);
	unsigned char b = (unsigned char) ((ip >> 8) & 0xff);
	unsigned char c = (unsigned char) ((ip >> 16) & 0xff);
	unsigned char d = (unsigned char) ((ip >> 24) & 0xff);

	printf ("%d.%d.%d.%d", a, b, c, d);
}

/**
 *  글자("192.168.0.1")를 주소로 바꾸기
 *
 *  기능   : Convert dotted-decimal IPv4 string to net_ipv4 without mutating caller buffer
 *  입력   : ip (char*) - 글자
 *  반환   : net_ipv4 - 주소, 잘못되었으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_inet_addr() → inet_pton() → net_proto_ip_convert()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ping() → net_proto_ip_convert()
 *  호출하는 곳 : inet_addr(), Ping(), NetTest(), connectServer2(), net_proto_ipv6_convert(), inet_pton(), gethostbyname()
 */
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

/**
 *  주소를 글자로 바꾸기
 *
 *  기능   : Convert net_ipv4 to dotted-decimal string
 *  입력   : ip (net_ipv4) - IP 주소
 *  출력   : ip_addr (char*) - 글자
 *  반환   : unsigned - 1 성공, 0 실패
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → net_proto_ip_convert2()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetRunDhcp() → dhcp_config_if() → net_proto_ip_convert2()
 *  호출하는 곳 : Ping(), dhcp_config_if(), iflist_display(), net_proto_ipv6_format(), inet_ntop(), ns_load_from_netif(), ns_test_connection(), ns_apply_and_connect()
 *  호출하는 함수 : sprintf()
 */
unsigned net_proto_ip_convert2 (net_ipv4 ip, char *ip_addr)
{
	if (!ip_addr)
		return 0;

	// [비트] 아래 바이트부터 한 바이트씩 꺼내면 점으로 나뉜 네 수가 된다
	unsigned char a = (unsigned char) (ip & 0xff);
	unsigned char b = (unsigned char) ((ip >> 8) & 0xff);
	unsigned char c = (unsigned char) ((ip >> 16) & 0xff);
	unsigned char d = (unsigned char) ((ip >> 24) & 0xff);

	sprintf (ip_addr, "%d.%d.%d.%d", a, b, c, d);
	return 1;
}

/**
 *  공유기를 거쳐야 하는 바깥 주소인가
 *
 *  기능   : Determine whether IPv4 destination is off-link (requires default gateway).
 *           Returns 0 if on-link (direct ARP), 1 if off-link (route via netif->gw).
 *  입력   : ip (net_ipv4) - IP 주소
 *  반환   : unsigned - 1 바깥, 0 같은 네트워크 안
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_packet_handler() → net_proto_ip_handler() → net_proto_icmp_handler() → net_proto_ip_network()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect() → resolve_arp() → arp_cache_get() → net_proto_ip_network()
 *  호출하는 곳 : arp_send_request(), arp_cache_get(), net_proto_icmp_handler(), net_proto_udp_handler()
 *  호출하는 함수 : netif_get_default()
 */
unsigned net_proto_ip_network (net_ipv4 ip)
{
	/* Broadcast / unspecified / loopback are never sent to gateway */
	if (ip == 0 || ip == 0xffffffff)
		return 0;
	// [비트] 첫 자리가 127이면 자기 자신이다
	if ((ip & 0xff) == 127)
		return 0;

	netif_t *eth = netif_get_default ();
	if (!eth || eth->ip == 0 || eth->netmask == 0) {
		// [비트] 아래 8비트만 쓴다
		unsigned char a = (unsigned char) (ip & 0xff);
		if (a == 192 || a == 10 || a == 127 || a == 255)
			return 0;
		return 1;
	}

	// [비트] 서브넷 마스크가 1인 부분이 같으면 같은 네트워크다
	if ((ip & eth->netmask) == (eth->ip & eth->netmask))
		return 0;

	return 1;
}

/**
 *  IPv4 묶음 보내기 (길이, 번호, 검사 합을 채운다)
 *
 *  기능   : Send IPv4 packet over Ethernet
 *  입력   : netif (netif_t*) - 네트워크 장치
 *           packet (packet_t*) - 이더넷 머리 (보낸 쪽과 받는 쪽의 하드웨어 주소)
 *           ip (proto_ip_t*) - IP 머리
 *           buf (char*) - 자료
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 보냈으면 0이 아닌 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_send() → send() → net_proto_udp_send() → net_proto_udp_write() → net_proto_ip_send()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ping() → net_proto_icmp_ping() → net_proto_icmp_send() → net_proto_ip_send()
 *  호출하는 곳 : net_proto_icmp_send(), net_proto_tun6_send(), net_proto_udp_write()
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), checksum16(), memcpy(), net_packet_send()
 */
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

/**
 *  받은 IPv4 묶음을 종류에 따라 넘기기 (ICMP, TCP, UDP, IPv6 터널)
 *
 *  기능   : Handle received IPv4 packet
 *  입력   : packet (packet_t*) - 이더넷 머리 (보낸 쪽과 받는 쪽의 하드웨어 주소)
 *           buf (char*) - IP 머리와 자료
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 1 처리함, 0 잘못된 묶음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_packet_handler() → net_proto_ip_handler()
 *  호출하는 곳 : net_packet_handler()
 *  호출하는 함수 : htons(), net_proto_icmp_handler(), HandleIPPacket(), net_proto_udp_handler(), net_proto_tun6_handler()
 */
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

/**
 *  글자로 된 주소를 네트워크 순서의 수로 바꾸기
 *
 *  기능   : Convert ASCII dotted-decimal IPv4 string to network-order 32-bit integer
 *  입력   : src (const char*) - 글자
 *  반환   : unsigned - 주소
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : net_proto_ip_convert()
 */
unsigned inet_addr (const char *src)
{
	if (!src)
		return 0;

	return net_proto_ip_convert ((char *) src);
}
