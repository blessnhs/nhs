/**
 *  파일 : NETPROTOCOL/arp.c
 *
 *  전체 기능 : ARP: 같은 네트워크에 있는 장치의 하드웨어 주소(MAC)를 IP 주소로 알아낸다
 *    "192.168.0.1 쓰는 장치?"라고 모두에게 묻고, 답을 기억해 둔다
 *
 *  이 파일을 쓰는 곳 : NETPROTOCOL/tcp.c, NETPROTOCOL/icmp.c, NETPROTOCOL/udp.c, NETPROTOCOL/icmp6.c, NETPROTOCOL/tcp6.c, NETPROTOCOL/udp6.c, NetworkSettings.c, NETPROTOCOL/packet.c, NETPROTOCOL/if.c
 */
#include "eth.h"
#include "net.h"
#include "if.h"
#include "packet.h"
#include "ip.h"
#include "arp.h"
#include "../DynamicMemory.h"
#include "../Utility.h"

arp_cache_t arp_cache_list;

/**
 *  하드웨어 주소 묻기. 바깥의 주소면 공유기의 주소를 대신 묻는다
 *
 *  입력   : i (netif_t*) - 네트워크 장치
 *           dest (net_ipv4) - 알고 싶은 IP 주소
 *  반환   : unsigned - 보냈으면 0이 아닌 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect() → resolve_arp() → arp_send_request()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ping() → net_proto_icmp_ping() → net_proto_icmp_send() → arp_send_request()
 *  호출하는 곳 : net_proto_icmp_send(), net_proto_icmp6_send(), frame_send(), resolve_arp(), net_proto_tcp6_write(), net_proto_udp_write(), net_proto_udp6_write(), ns_apply_and_connect()
 *  호출하는 함수 : net_proto_ip_network(), memset(), memcpy(), net_packet_send()
 */
unsigned arp_send_request (netif_t *i, net_ipv4 dest)
{
	if (!i || !i->dev)
		return 0;

	if (dest == 0xffffffff)
		return 1;

	/* If destination is off-link, resolve default gateway MAC instead */
	net_ipv4 target_ip = dest;
	if (net_proto_ip_network (dest) && i->gw != 0)
		target_ip = i->gw;

	packet_t packet;
	memset (&packet, 0, sizeof (packet_t));
	memcpy (&packet.mac_source, i->dev->dev_addr, 6);
	memset (&packet.mac_dest, 0xff, 6);
	packet.type = NET_PACKET_TYPE_ARP;

	proto_arp_t arp;
	memset (&arp, 0, sizeof (proto_arp_t));
	arp.hard_type = ARP_HARD_TYPE_ETHERNET;
	arp.prot_type = NET_PACKET_TYPE_IPV4;
	arp.hard_size = 6;
	arp.prot_size = 4;
	arp.op = ARP_OP_REQUEST;

	memcpy (&arp.sender_ethernet, i->dev->dev_addr, 6);
	arp.sender_ipv4 = i->ip;
	memset (&arp.target_ethernet, 0, 6);
	arp.target_ipv4 = target_ip;

	return net_packet_send (i, &packet, (char *) &arp, sizeof (proto_arp_t));
}

/**
 *  "그 주소는 저예요"라고 답하기
 *
 *  입력   : i (netif_t*) - 네트워크 장치
 *           mac_dest (mac_addr_t) - 받을 쪽 하드웨어 주소
 *           ip_dest (net_ipv4) - 받을 쪽 IP 주소
 *  반환   : unsigned - 보냈으면 0이 아닌 값
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_packet_handler() → net_proto_arp_handler() → arp_send_reply()
 *  호출하는 곳 : net_proto_arp_handler()
 *  호출하는 함수 : memset(), memcpy(), net_packet_send()
 */
unsigned arp_send_reply (netif_t *i, mac_addr_t mac_dest, net_ipv4 ip_dest)
{
	if (!i || !i->dev)
		return 0;

	packet_t packet;
	memset (&packet, 0, sizeof (packet_t));
	memcpy (&packet.mac_source, i->dev->dev_addr, 6);
	memcpy (&packet.mac_dest, mac_dest, 6);
	packet.type = NET_PACKET_TYPE_ARP;

	proto_arp_t arp;
	memset (&arp, 0, sizeof (proto_arp_t));
	arp.hard_type = ARP_HARD_TYPE_ETHERNET;
	arp.prot_type = NET_PACKET_TYPE_IPV4;
	arp.hard_size = 6;
	arp.prot_size = 4;
	arp.op = ARP_OP_REPLY;

	memcpy (&arp.sender_ethernet, i->dev->dev_addr, 6);
	arp.sender_ipv4 = i->ip;
	memcpy (&arp.target_ethernet, mac_dest, 6);
	arp.target_ipv4 = ip_dest;

	return net_packet_send (i, &packet, (char *) &arp, sizeof (proto_arp_t));
}

/**
 *  받은 ARP 처리: 보낸 쪽을 기억하고, 우리를 찾는 질문이면 답한다
 *
 *  입력   : packet (packet_t*) - 이더넷 머리 (보낸 쪽과 받는 쪽의 하드웨어 주소)
 *           buf (char*) - ARP 내용
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 1 처리함, 0 잘못된 묶음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_packet_handler() → net_proto_arp_handler()
 *  호출하는 곳 : net_packet_handler()
 *  호출하는 함수 : arp_cache_add(), arp_send_reply()
 */
unsigned net_proto_arp_handler (packet_t *packet, char *buf, unsigned len)
{
	if (!packet || !buf || len < sizeof (proto_arp_t))
		return 0;

	proto_arp_t *arp = (proto_arp_t *) buf;

	if (arp->hard_size != 6 || arp->prot_size != 4)
		return 0;

	/* Passively learn sender MAC -> IP mapping */
	if (arp->sender_ipv4 != 0)
		arp_cache_add (arp->sender_ethernet, arp->sender_ipv4);

	switch (arp->op) {
		case ARP_OP_REQUEST:
			if (arp->target_ipv4 != 0) {
				netif_t *netif;
				for (netif = netif_list.next; netif != &netif_list; netif = netif->next) {
					if (netif->dev && netif->ip == arp->target_ipv4)
						arp_send_reply (netif, arp->sender_ethernet, arp->sender_ipv4);
				}
			}
			break;
		case ARP_OP_REPLY:
			break;
	}

	return 1;
}

/**
 *  IP 주소와 하드웨어 주소의 짝 기억하기
 *
 *  기능   : ARP Cache
 *  입력   : mac (mac_addr_t) - 하드웨어 주소
 *           ip (net_ipv4) - IP 주소
 *  반환   : unsigned - 1 성공, 0 실패
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_packet_handler() → net_proto_arp_handler() → arp_cache_add()
 *  호출하는 곳 : net_proto_arp_handler(), net_proto_icmp_handler(), net_proto_udp_handler()
 *  호출하는 함수 : AllocateMemory(), memcpy()
 */
unsigned arp_cache_add (mac_addr_t mac, net_ipv4 ip)
{
	if (ip == 0)
		return 0;

	arp_cache_t *cache;
	for (cache = arp_cache_list.next; cache != &arp_cache_list; cache = cache->next) {
		if (cache->ip == ip) {
			memcpy (&cache->mac, mac, 6);
			return 1;
		}
	}

	cache = (arp_cache_t *) NEW (sizeof (arp_cache_t));
	if (!cache)
		return 0;

	memcpy (&cache->mac, mac, 6);
	cache->ip = ip;

	cache->next = &arp_cache_list;
	cache->prev = arp_cache_list.prev;
	cache->prev->next = cache;
	cache->next->prev = cache;

	return 1;
}

/**
 *  IP 주소의 하드웨어 주소 찾기
 *
 *  기능   : 모두에게 보내는 주소면 FF:FF:FF:FF:FF:FF, 여러 명 주소면 01:00:5E로 시작하는 주소를 만들고, 바깥 주소면 공유기의 것을 준다
 *  입력   : ip (net_ipv4) - IP 주소
 *  출력   : mac (mac_addr_t*) - 하드웨어 주소
 *  반환   : unsigned - 1 찾음, 0 모름 (물어봐야 한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect() → resolve_arp() → arp_cache_get()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ping() → net_proto_icmp_ping() → net_proto_icmp_send() → arp_cache_get()
 *  호출하는 곳 : net_proto_icmp_send(), net_proto_icmp6_send(), frame_send(), resolve_arp(), net_proto_tcp6_write(), net_proto_udp_write(), net_proto_udp6_write()
 *  호출하는 함수 : memset(), net_proto_ip_network(), netif_get_default(), memcpy()
 */
unsigned arp_cache_get (net_ipv4 ip, mac_addr_t *mac)
{
	if (!mac)
		return 0;

	if (ip == 0xffffffff) {
		memset (mac, 0xff, 6);
		return 1;
	}

	/* Multicast (224.0.0.0/4) has fixed addresses, nobody answers for them */
	// [비트] 첫 자리의 위 4비트가 1110이면 여러 명에게 보내는 주소다
	if ((ip & 0xf0) == 0xe0) {
		unsigned char *m = (unsigned char *) mac;
		m[0] = 0x01; m[1] = 0x00; m[2] = 0x5e;
		// [비트] 여러 명 주소의 아래 23비트를 하드웨어 주소에 옮긴다
		m[3] = (unsigned char) ((ip >> 8) & 0x7f);
		m[4] = (unsigned char) (ip >> 16);
		m[5] = (unsigned char) (ip >> 24);
		return 1;
	}

	net_ipv4 lookup_ip = ip;
	if (net_proto_ip_network (ip)) {
		netif_t *eth = netif_get_default ();
		if (!eth || eth->gw == 0)
			return 0;
		lookup_ip = eth->gw;
	}

	arp_cache_t *cache;
	for (cache = arp_cache_list.next; cache != &arp_cache_list; cache = cache->next) {
		if (cache->ip == lookup_ip) {
			memcpy (mac, cache->mac, 6);
			return 1;
		}
	}

	return 0;
}

/**
 *  기억한 주소의 목록 준비
 *
 *  입력   : 없음
 *  반환   : unsigned - 1
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_netif() → init_proto_arp()
 *  호출하는 곳 : init_netif()
 */
unsigned init_proto_arp ()
{
	arp_cache_list.next = &arp_cache_list;
	arp_cache_list.prev = &arp_cache_list;
	return 1;
}
