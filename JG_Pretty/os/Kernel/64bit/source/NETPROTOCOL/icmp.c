/**
 *  파일 : NETPROTOCOL/icmp.c
 *
 *  전체 기능 : ICMP: ping을 보내고, 다른 장치의 ping에 답한다
 *
 *  이 파일을 쓰는 곳 : ConsoleShell.c, NETPROTOCOL/ip.c, NetworkSettings.c
 */
#include "eth.h"
#include "net.h"
#include "if.h"
#include "packet.h"
#include "ip.h"
#include "icmp.h"
#include "arp.h"
#include "checksum.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Task.h"

static volatile unsigned char net_icmp_ping = 0;
static volatile unsigned short net_icmp_expected_seq = 0;
static unsigned short net_icmp_seq = 1;

/**
 *  ICMP 묶음 보내기 (상대의 하드웨어 주소를 모르면 물어보고 최대 0.4초 기다린다)
 *
 *  입력   : netif (netif_t*) - 네트워크 장치
 *           dest (net_ipv4) - 받는 쪽 IP 주소
 *           icmp (proto_icmp_t*) - ICMP 머리
 *           data (char*) - 자료
 *           data_len (unsigned) - 자료의 바이트 수
 *  반환   : unsigned - 보냈으면 0이 아닌 값
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ping() → net_proto_icmp_ping() → net_proto_icmp_send()
 *  호출하는 곳 : net_proto_icmp_handler(), net_proto_icmp_ping()
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), arp_cache_get(), arp_send_request(), Sleep(), memset(), memcpy(), checksum16(), net_proto_ip_send()
 */
static unsigned net_proto_icmp_send (netif_t *netif, net_ipv4 dest, proto_icmp_t *icmp, char *data, unsigned data_len)
{
	if (!netif || !netif->dev || !icmp)
		return 0;

	mac_addr_t mac_dest;
	unsigned get = arp_cache_get (dest, &mac_dest);
	if (!get) {
		arp_send_request (netif, dest);

		for (unsigned i = 0; i < 40; i++) {
			get = arp_cache_get (dest, &mac_dest);
			if (get)
				break;
			if (i == 20)
				arp_send_request (netif, dest);
			Sleep (10);
		}
		if (!get)
			return 0;
	}

	packet_t packet;
	memset (&packet, 0, sizeof (packet_t));
	memcpy (&packet.mac_source, netif->dev->dev_addr, 6);
	memcpy (&packet.mac_dest, mac_dest, 6);
	packet.type = NET_PACKET_TYPE_IPV4;

	proto_ip_t ip;
	memset (&ip, 0, sizeof (proto_ip_t));
	ip.ver = 4;
	ip.head_len = 5;
	ip.flags = 0;
	ip.frag = 0;
	ip.ttl = 64;
	ip.checksum = 0;
	ip.proto = NET_PROTO_IP_TYPE_ICMP;
	ip.ip_source = netif->ip;
	ip.ip_dest = dest;

	unsigned total_icmp = sizeof (proto_icmp_t) + data_len;
	char *buf = (char *) NEW (total_icmp);
	if (!buf)
		return 0;

	memcpy (buf, icmp, sizeof (proto_icmp_t));
	if (data_len > 0 && data)
		memcpy (buf + sizeof (proto_icmp_t), data, data_len);

	proto_icmp_t *icmp_out = (proto_icmp_t *) buf;
	icmp_out->checksum = 0;
	icmp_out->checksum = checksum16 (buf, (int) total_icmp);

	unsigned ret = net_proto_ip_send (netif, &packet, &ip, buf, total_icmp);
	DEL (buf);
	return ret;
}

/**
 *  받은 ICMP 처리: ping에는 답하고, 우리 ping의 답이면 표시한다
 *
 *  입력   : packet (packet_t*) - 이더넷 머리 (보낸 쪽과 받는 쪽의 하드웨어 주소)
 *           ip (proto_ip_t*) - IP 머리
 *           buf (char*) - ICMP 머리와 자료
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 1 처리함, 0 우리 것이 아니거나 잘못됨
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_packet_handler() → net_proto_ip_handler() → net_proto_icmp_handler()
 *  호출하는 곳 : net_proto_ip_handler()
 *  호출하는 함수 : netif_get_default(), net_proto_ip_network(), arp_cache_add(), net_proto_icmp_send()
 */
unsigned net_proto_icmp_handler (packet_t *packet, proto_ip_t *ip, char *buf, unsigned len)
{
	if (!packet || !ip || !buf || len < sizeof (proto_icmp_t))
		return 0;

	netif_t *netif = netif_get_default ();
	if (!netif)
		return 0;

	/* Passively learn peer MAC on on-link ICMP traffic */
	if (!net_proto_ip_network (ip->ip_source))
		arp_cache_add (packet->mac_source, ip->ip_source);

	proto_icmp_t *icmp = (proto_icmp_t *) buf;

	if (icmp->type == NET_ICMP_TYPE_PING_REQUEST) {
		if (ip->ip_dest != netif->ip)
			return 0;

		proto_icmp_t reply;
		reply.type = NET_ICMP_TYPE_PING_REPLY;
		reply.code = 0;
		reply.checksum = 0;
		reply.ident = icmp->ident;
		reply.seq = icmp->seq;

		unsigned data_len = len - sizeof (proto_icmp_t);
		return net_proto_icmp_send (netif, ip->ip_source, &reply,
			buf + sizeof (proto_icmp_t), data_len);
	} else if (icmp->type == NET_ICMP_TYPE_PING_REPLY) {
		if (ip->ip_dest == netif->ip) {
			net_icmp_ping = 1;
			return 1;
		}
	}

	return 0;
}

/**
 *  ping 한 번 보내고 답 기다리기 (콘솔 명령 "ping")
 *
 *  입력   : netif (netif_t*) - 네트워크 장치
 *           dest (net_ipv4) - 받는 쪽 IP 주소
 *  반환   : unsigned - 1 답이 왔음, 0 답이 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ping() → net_proto_icmp_ping()
 *  호출하는 곳 : Ping(), NetTest(), ns_test_connection()
 *  호출하는 함수 : net_proto_icmp_send(), GetTickCount(), Sleep()
 */
unsigned net_proto_icmp_ping (netif_t *netif, net_ipv4 dest)
{
	if (!netif)
		return 0;

	proto_icmp_t icmp;
	icmp.type = NET_ICMP_TYPE_PING_REQUEST;
	icmp.code = 0;
	icmp.checksum = 0;
	icmp.ident = swap16 (0x4A47); /* "JG" */
	net_icmp_expected_seq = net_icmp_seq++;
	icmp.seq = swap16 (net_icmp_expected_seq);

	static char payload[32] = "JGOS-ICMPv4-PING-TEST-DATA-0123";

	net_icmp_ping = 0;

	unsigned ret = net_proto_icmp_send (netif, dest, &icmp, payload, sizeof (payload));
	if (!ret)
		return 0;

	unsigned long stime = GetTickCount ();
	while (!net_icmp_ping) {
		if ((GetTickCount () - stime) > 2000)
			return 0;
		Sleep (1);
	}

	return 1;
}
