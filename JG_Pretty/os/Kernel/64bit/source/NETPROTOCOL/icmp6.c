/**
 *  파일 : NETPROTOCOL/icmp6.c
 *
 *  전체 기능 : ICMPv6: IPv6의 ping과, 하드웨어 주소를 묻고 답하는 묶음(NDP)의 입구
 *
 *  이 파일을 쓰는 곳 : ConsoleShell.c, NETPROTOCOL/ipv6.c, NETPROTOCOL/tun6.c, NetworkSettings.c
 */
#include "eth.h"
#include "net.h"
#include "if.h"
#include "packet.h"
#include "ip.h"
#include "icmp.h"
#include "ndp.h"
#include "tun.h"
#include "arp.h"
#include "checksum.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Task.h"

static volatile unsigned char net_icmp6_ping = 0;
static unsigned short net_icmp6_seq = 1;

/**
 *  ICMPv6 묶음 보내기 (상대의 하드웨어 주소를 모르면 물어보고 최대 0.4초 기다린다)
 *
 *  입력   : netif (netif_t*) - 네트워크 장치
 *           dest (net_ipv6) - 받는 쪽 IPv6 주소
 *           icmp (proto_icmp_t*) - ICMPv6 머리
 *           data (char*) - 자료
 *           data_len (unsigned) - 자료의 바이트 수
 *  반환   : unsigned - 보냈으면 0이 아닌 값
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ping() → net_proto_icmp6_ping() → net_proto_icmp6_send()
 *  호출하는 곳 : net_proto_icmp6_handler(), net_proto_icmp6_ping()
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), tun6_addr_get(), ndp_cache_get(), ndp_send_nbrequest(), Sleep(), arp_cache_get(), arp_send_request(), memset(), memcpy() 외 4개
 */
static unsigned net_proto_icmp6_send (netif_t *netif, net_ipv6 dest, proto_icmp_t *icmp, char *data, unsigned data_len)
{
	if (!netif || !netif->dev || !icmp)
		return 0;

	mac_addr_t mac_dest;

	if (!tun6_addr_get ()) {
		unsigned get = ndp_cache_get (dest, &mac_dest);
		if (!get) {
			ndp_send_nbrequest (netif, dest);

			for (unsigned i = 0; i < 40; i++) {
				get = ndp_cache_get (dest, &mac_dest);
				if (get)
					break;
				if (i == 20)
					ndp_send_nbrequest (netif, dest);
				Sleep (10);
			}
			if (!get)
				return 0;
		}
	} else {
		net_ipv4 tunnel = tun6_addr_get ();
		unsigned get = arp_cache_get (tunnel, &mac_dest);
		if (!get) {
			arp_send_request (netif, tunnel);
			for (unsigned i = 0; i < 40; i++) {
				get = arp_cache_get (tunnel, &mac_dest);
				if (get)
					break;
				Sleep (10);
			}
			if (!get)
				return 0;
		}
	}

	packet_t packet;
	memset (&packet, 0, sizeof (packet_t));
	memcpy (&packet.mac_source, netif->dev->dev_addr, 6);
	memcpy (&packet.mac_dest, mac_dest, 6);
	packet.type = NET_PACKET_TYPE_IPV6;

	unsigned total_icmp = sizeof (proto_icmp_t) + data_len;

	proto_ipv6_t ip;
	memset (&ip, 0, sizeof (proto_ipv6_t));
	ip.ver = 0x60;
	ip.tclass = 0;
	ip.flabel = 0;
	ip.pl_len = swap16 ((unsigned short) total_icmp);
	ip.nhead = NET_PROTO_IP_TYPE_ICMP6;
	ip.hop = 64;
	net_proto_ipv6_select_src (netif, dest, ip.ip_source);
	memcpy (ip.ip_dest, (void *) dest, sizeof (net_ipv6));

	char *buf = (char *) NEW (total_icmp);
	if (!buf)
		return 0;

	memcpy (buf, icmp, sizeof (proto_icmp_t));
	if (data_len > 0 && data)
		memcpy (buf + sizeof (proto_icmp_t), data, data_len);

	proto_icmp_t *icmp_out = (proto_icmp_t *) buf;
	icmp_out->checksum = 0;
	icmp_out->checksum = checksum16_ipv6 (ip.ip_source, ip.ip_dest, buf,
		(int) total_icmp, NET_PROTO_IP_TYPE_ICMP6);

	unsigned ret;
	if (!tun6_addr_get ())
		ret = net_proto_ipv6_send (netif, &packet, &ip, buf, total_icmp);
	else
		ret = net_proto_tun6_send (netif, &packet, &ip, buf, total_icmp);

	DEL (buf);
	return ret;
}

/**
 *  받은 ICMPv6 묶음 처리: NDP는 ndp.c로 넘기고, ping에는 답한다
 *
 *  입력   : packet (packet_t*) - 이더넷 머리 (보낸 쪽과 받는 쪽의 하드웨어 주소)
 *           ip (proto_ipv6_t*) - IPv6 머리
 *           buf (char*) - ICMPv6 머리와 자료
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 1 처리함, 0 우리 것이 아니거나 잘못됨
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_packet_handler() → net_proto_ipv6_handler() → net_proto_icmp6_handler()
 *  호출하는 곳 : net_proto_ipv6_handler(), net_proto_tun6_handler()
 *  호출하는 함수 : netif_findbyname(), ndp_nbsol_handler(), ndp_nbadvert_handler(), ndp_radvert_handler(), net_proto_ipv6_network(), net_proto_ipv6_is_unspecified(), ndp_cache_add(), net_proto_ipv6_is_local_addr(), net_proto_ipv6_is_multicast(), net_proto_icmp6_send()
 */
unsigned net_proto_icmp6_handler (packet_t *packet, proto_ipv6_t *ip, char *buf, unsigned len)
{
	if (!packet || !ip || !buf || len < 4)
		return 0;

	netif_t *netif = netif_findbyname ("eth0");
	if (!netif)
		return 0;

	proto_icmp_t *icmp = (proto_icmp_t *) buf;

	/* Neighbor Discovery Protocol (RFC 4861) */
	if (icmp->type == NET_NDP_TYPE_NBSOL)
		return ndp_nbsol_handler (netif, packet, ip->ip_source, buf, len);
	if (icmp->type == NET_NDP_TYPE_NBADVERT)
		return ndp_nbadvert_handler (netif, ip->ip_source, buf, len);
	if (icmp->type == NET_NDP_TYPE_RADVERT)
		return ndp_radvert_handler (netif, packet, ip->ip_source, buf, len);

	if (len < sizeof (proto_icmp_t))
		return 0;

	/* Passively learn on-link sender MAC */
	if (!net_proto_ipv6_network (ip->ip_source) && !net_proto_ipv6_is_unspecified (ip->ip_source))
		ndp_cache_add (packet->mac_source, ip->ip_source);

	/* Echo Request (Type 128) */
	if (icmp->type == NET_ICMP6_TYPE_PING_REQUEST) {
		if (!net_proto_ipv6_is_local_addr (netif, ip->ip_dest) &&
			!net_proto_ipv6_is_multicast (ip->ip_dest))
			return 0;

		proto_icmp_t reply;
		reply.type = NET_ICMP6_TYPE_PING_REPLY;
		reply.code = 0;
		reply.checksum = 0;
		reply.ident = icmp->ident;
		reply.seq = icmp->seq;

		unsigned data_len = len - sizeof (proto_icmp_t);
		return net_proto_icmp6_send (netif, ip->ip_source, &reply,
			buf + sizeof (proto_icmp_t), data_len);
	}

	/* Echo Reply (Type 129) */
	if (icmp->type == NET_ICMP6_TYPE_PING_REPLY) {
		if (net_proto_ipv6_is_local_addr (netif, ip->ip_dest)) {
			net_icmp6_ping = 1;
			return 1;
		}
	}

	return 0;
}

/**
 *  IPv6 ping 한 번 보내고 최대 2초 기다리기
 *
 *  입력   : netif (netif_t*) - 네트워크 장치
 *           dest (net_ipv6) - 받는 쪽 IPv6 주소
 *  반환   : unsigned - 1 답이 왔음, 0 답이 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ping() → net_proto_icmp6_ping()
 *  호출하는 곳 : Ping(), NetTest(), ns_test_connection()
 *  호출하는 함수 : net_proto_icmp6_send(), GetTickCount(), Sleep()
 */
unsigned net_proto_icmp6_ping (netif_t *netif, net_ipv6 dest)
{
	if (!netif)
		return 0;

	proto_icmp_t icmp;
	icmp.type = NET_ICMP6_TYPE_PING_REQUEST;
	icmp.code = 0;
	icmp.checksum = 0;
	icmp.ident = swap16 (0x4A47); /* "JG" */
	icmp.seq = swap16 (net_icmp6_seq++);

	static char payload[32] = "JGOS-ICMPv6-PING-TEST-DATA-0123";

	net_icmp6_ping = 0;

	unsigned ret = net_proto_icmp6_send (netif, dest, &icmp, payload, sizeof (payload));
	if (!ret)
		return 0;

	unsigned long stime = GetTickCount ();
	while (!net_icmp6_ping) {
		if ((GetTickCount () - stime) > 2000)
			return 0;
		Sleep (1);
	}

	return 1;
}
