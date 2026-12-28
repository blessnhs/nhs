/*
 *  ZeX/OS
 *  Copyright (C) 2008  Tomas 'ZeXx86' Jedrzejek (zexx86@zexos.org)
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */
/**
 *  파일 : NETPROTOCOL/tun6.c
 *
 *  전체 기능 : IPv6 터널: IPv6 묶음을 IPv4 묶음 안에 넣어 보낸다 (6in4)
 *    터널 서버의 주소를 정하지 않으면(0) 쓰지 않는다. ZeX/OS의 코드를 바탕으로 한다
 *
 *  이 파일을 쓰는 곳 : NETPROTOCOL/icmp6.c, NETPROTOCOL/tcp6.c, NETPROTOCOL/udp6.c, NETPROTOCOL/ip.c, NETPROTOCOL/packet.c
 */


#include "eth.h"
#include "net.h"
#include "if.h"
#include "packet.h"
#include "ip.h"
#include "checksum.h"
#include "../DynamicMemory.h"
#include "../Utility.h"

net_ipv4 tun6_ip;

#define DEFAULT_TUN6_ADDRESS	NET_IPV4_TO_ADDR (216,66,80,30)


/**
 *  터널 서버의 IPv4 주소 정하기 (0이면 끄기)
 *
 *  입력   : tun6 (net_ipv4) - 주소
 *  반환   : unsigned - 1
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → init_net_proto_tun6() → tun6_addr()
 *  호출하는 곳 : init_net_proto_tun6()
 */
unsigned tun6_addr (net_ipv4 tun6)
{
	tun6_ip = tun6;

	return 1;
}

/**
 *  터널 서버의 주소
 *
 *  입력   : 없음
 *  반환   : unsigned - 주소, 쓰지 않으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp6_connect() → net_proto_tcp6_write() → tun6_addr_get()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ping() → net_proto_icmp6_ping() → net_proto_icmp6_send() → tun6_addr_get()
 *  호출하는 곳 : net_proto_tun6_send(), net_proto_icmp6_send(), net_proto_tcp6_write(), net_proto_udp6_write()
 */
unsigned tun6_addr_get ()
{
	return tun6_ip;
}

/**
 *  IPv6 묶음을 IPv4에 넣어 보내기
 *
 *  입력   : netif (netif_t*) - 네트워크 장치
 *           packet (packet_t*) - 이더넷 머리 (보낸 쪽과 받는 쪽의 하드웨어 주소)
 *           ip (proto_ipv6_t*) - IPv6 머리
 *           buf (char*) - 자료
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 보냈으면 0이 아닌 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp6_connect() → net_proto_tcp6_write() → net_proto_tun6_send()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ping() → net_proto_icmp6_ping() → net_proto_icmp6_send() → net_proto_tun6_send()
 *  호출하는 곳 : net_proto_icmp6_send(), net_proto_tcp6_write(), net_proto_udp6_write()
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), memcpy(), tun6_addr_get(), net_proto_ip_send()
 */
unsigned net_proto_tun6_send (netif_t *netif, packet_t *packet, proto_ipv6_t *ip, char *buf, unsigned len)
{
	char *buf_ip = (char *) NEW ((len + 1 + sizeof (proto_ipv6_t)));

	if (!buf_ip)
		return 0;

	unsigned l = sizeof (proto_ipv6_t);

	/* put ip header and buf data to one buffer */
	memcpy (buf_ip, (char *) ip, l);
	memcpy (buf_ip+l, buf, len);

	buf_ip[l+len] = '\0';


	packet->type = NET_PACKET_TYPE_IPV4;

	/* ip layer */
	proto_ip_t *ipv4 = (proto_ip_t *) NEW (sizeof (proto_ip_t));

	if (!ipv4)
		return 0;

	/* there are some fixed values - yeah it is horrible */
	ipv4->ver = 4;
	ipv4->head_len = 5;

	ipv4->flags = 0;
	ipv4->frag = 0;
	ipv4->ttl = 64;
	ipv4->checksum = 0;
	ipv4->proto = NET_PROTO_IP_TYPE_TUN6;
	ipv4->ip_source = netif->ip;
	ipv4->ip_dest = tun6_addr_get ();

	/* calculate total length of packet (ipv6/ip) */
	unsigned i = ipv4->head_len * 4;
	ipv4->total_len = swap16 (i+l+len);

	unsigned ret = net_proto_ip_send (netif, packet, ipv4, buf_ip, l+len);

	DEL (ipv4);
	DEL (buf_ip);

	return ret;
}

/**
 *  터널로 온 묶음에서 IPv6 묶음을 꺼내 넘기기
 *
 *  입력   : packet (packet_t*) - 이더넷 머리 (보낸 쪽과 받는 쪽의 하드웨어 주소)
 *           ip (proto_ip_t*) - IPv4 머리
 *           buf (char*) - IPv6 머리와 자료
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 1 처리함, 0 모르는 종류
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_packet_handler() → net_proto_ip_handler() → net_proto_tun6_handler()
 *  호출하는 곳 : net_proto_ip_handler()
 *  호출하는 함수 : net_proto_tcp6_handler(), net_proto_udp6_handler(), net_proto_icmp6_handler()
 */
unsigned net_proto_tun6_handler (packet_t *packet, proto_ip_t *ip, char *buf, unsigned len)
{
	proto_ipv6_t *ipv6 = (proto_ipv6_t *) buf;

	/* ipv6 provide directly length of data - payload length */
	unsigned data_len = swap16 (ipv6->pl_len);

	//printf ("tun6 -> 0x%x\n", ipv6->nhead);

	switch (ipv6->nhead) {
		case NET_PROTO_IP_TYPE_TCP6:
			return net_proto_tcp6_handler (packet, ipv6, buf+sizeof (proto_ipv6_t), data_len);
		case NET_PROTO_IP_TYPE_UDP6:
			return net_proto_udp6_handler (packet, ipv6, buf+sizeof (proto_ipv6_t), data_len);
		case NET_PROTO_IP_TYPE_ICMP6:
			return net_proto_icmp6_handler (packet, ipv6, buf+sizeof (proto_ipv6_t), data_len);
	}

	return 0;
}

/**
 *  터널 준비 (처음에는 꺼져 있다)
 *
 *  입력   : 없음
 *  반환   : unsigned - 1
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → init_net_proto_tun6()
 *  호출하는 곳 : init_packet()
 *  호출하는 함수 : tun6_addr()
 */
unsigned init_net_proto_tun6 ()
{
	tun6_addr (0);

	return 1;
}
