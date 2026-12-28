/**
 *  파일 : NETPROTOCOL/ndp.c
 *
 *  전체 기능 : NDP: IPv6에서 상대의 하드웨어 주소를 알아내고, 공유기가 알려 주는 정보로 IPv6 주소를 정한다
 *    IPv4의 ARP와 DHCP가 하는 일을 IPv6에서는 이것이 한다 (RFC 4861, RFC 4862)
 *
 *  이 파일을 쓰는 곳 : NETPROTOCOL/icmp6.c, NETPROTOCOL/tcp6.c, NETPROTOCOL/udp6.c, NetworkSettings.c, NETPROTOCOL/dhcp.c, NETPROTOCOL/if.c
 */
/*
 *  IPv6 Neighbor Discovery Protocol (RFC 4861) & SLAAC (RFC 4862)
 */

#include "eth.h"
#include "net.h"
#include "if.h"
#include "packet.h"
#include "ip.h"
#include "icmp.h"
#include "ndp.h"
#include "checksum.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Console.h"

ndp_cache_t ndp_cache_list;
static mac_addr_t ndp_macgw;
static int ndp_macgw_valid = 0;

/**
 *  "공유기 있나요?"(종류 133)를 모두에게 묻기
 *
 *  기능   : Send ICMPv6 Router Solicitation (Type 133) to all-routers multicast ff02::2
 *  입력   : i (netif_t*) - 네트워크 장치
 *  반환   : unsigned - 보냈으면 0이 아닌 값
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → ndp_send_rrequest()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetRunDhcp() → dhcp_config_if() → ndp_send_rrequest()
 *  호출하는 곳 : dhcp_config_if(), ns_apply_and_connect()
 *  호출하는 함수 : memset(), memcpy(), NET_IPV6_TO_ADDR(), checksum16_ipv6(), net_proto_ipv6_send()
 */
unsigned ndp_send_rrequest (netif_t *i)
{
	if (!i || !i->dev)
		return 0;

	packet_t packet;
	memset (&packet, 0, sizeof (packet_t));
	memcpy (&packet.mac_source, i->dev->dev_addr, 6);
	/* All-routers IPv6 multicast Ethernet MAC: 33:33:00:00:00:02 */
	packet.mac_dest[0] = 0x33;
	packet.mac_dest[1] = 0x33;
	packet.mac_dest[2] = 0x00;
	packet.mac_dest[3] = 0x00;
	packet.mac_dest[4] = 0x00;
	packet.mac_dest[5] = 0x02;
	packet.type = NET_PACKET_TYPE_IPV6;

	proto_ipv6_t ip;
	memset (&ip, 0, sizeof (proto_ipv6_t));
	ip.ver = 0x60;
	ip.tclass = 0;
	ip.flabel = 0;
	ip.pl_len = swap16 (sizeof (proto_ndp_rsol_t));
	ip.nhead = NET_PROTO_IP_TYPE_ICMP6;
	ip.hop = 255;
	memcpy (ip.ip_source, i->ipv6_ll, sizeof (net_ipv6));
	NET_IPV6_TO_ADDR (ip.ip_dest, 0xff02, 0, 0, 0, 0, 0, 0, 2);

	proto_ndp_rsol_t rsol;
	memset (&rsol, 0, sizeof (proto_ndp_rsol_t));
	rsol.type = NET_NDP_TYPE_RSOL;
	rsol.code = 0;
	rsol.reserved = 0;
	rsol.ll_type = NET_NDP_OPT_SRC_LLADDR;
	rsol.ll_length = 1;
	memcpy (rsol.ll_mac, i->dev->dev_addr, 6);
	rsol.checksum = 0;
	rsol.checksum = checksum16_ipv6 (ip.ip_source, ip.ip_dest, &rsol,
		sizeof (proto_ndp_rsol_t), NET_PROTO_IP_TYPE_ICMP6);

	return net_proto_ipv6_send (i, &packet, &ip, (char *) &rsol, sizeof (proto_ndp_rsol_t));
}

/**
 *  "이 IPv6 주소를 쓰는 장치의 하드웨어 주소는?"(종류 135) 묻기
 *
 *  기능   : Send ICMPv6 Neighbor Solicitation (Type 135) to solicited-node multicast
 *           바깥의 주소면 공유기의 주소를 대신 묻는다
 *  입력   : i (netif_t*) - 네트워크 장치
 *           dest (net_ipv6) - 알고 싶은 IPv6 주소
 *  반환   : unsigned - 보냈으면 0이 아닌 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp6_connect() → net_proto_tcp6_write() → ndp_send_nbrequest()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ping() → net_proto_icmp6_ping() → net_proto_icmp6_send() → ndp_send_nbrequest()
 *  호출하는 곳 : net_proto_icmp6_send(), net_proto_tcp6_write(), net_proto_udp6_write(), ns_apply_and_connect()
 *  호출하는 함수 : net_proto_ipv6_is_multicast(), net_proto_ipv6_network(), net_proto_ipv6_is_unspecified(), memcpy(), memset(), net_proto_ipv6_select_src(), NET_IPV6_TO_ADDR(), checksum16_ipv6(), net_proto_ipv6_send()
 */
unsigned ndp_send_nbrequest (netif_t *i, net_ipv6 dest)
{
	if (!i || !i->dev)
		return 0;

	/* Multicast destination maps directly to Ethernet 33:33:xx:xx:xx:xx */
	if (net_proto_ipv6_is_multicast (dest))
		return 1;

	/* If destination is off-link, resolve default IPv6 gateway instead */
	net_ipv6 target_ip;
	if (net_proto_ipv6_network (dest) && !net_proto_ipv6_is_unspecified (i->gwv6))
		memcpy (target_ip, i->gwv6, sizeof (net_ipv6));
	else
		memcpy (target_ip, dest, sizeof (net_ipv6));

	unsigned char *tb = (unsigned char *) target_ip;

	/* Solicited-node multicast Ethernet MAC: 33:33:ff:tb[13]:tb[14]:tb[15] */
	packet_t packet;
	memset (&packet, 0, sizeof (packet_t));
	memcpy (&packet.mac_source, i->dev->dev_addr, 6);
	packet.mac_dest[0] = 0x33;
	packet.mac_dest[1] = 0x33;
	packet.mac_dest[2] = 0xff;
	packet.mac_dest[3] = tb[13];
	packet.mac_dest[4] = tb[14];
	packet.mac_dest[5] = tb[15];
	packet.type = NET_PACKET_TYPE_IPV6;

	/* Solicited-node multicast IPv6: ff02::1:ffXX:XXXX */
	proto_ipv6_t ip;
	memset (&ip, 0, sizeof (proto_ipv6_t));
	ip.ver = 0x60;
	ip.tclass = 0;
	ip.flabel = 0;
	ip.pl_len = swap16 (sizeof (proto_ndp_t));
	ip.nhead = NET_PROTO_IP_TYPE_ICMP6;
	ip.hop = 255;

	net_proto_ipv6_select_src (i, target_ip, ip.ip_source);
	NET_IPV6_TO_ADDR (ip.ip_dest, 0xff02, 0, 0, 0, 0, 0x0001,
		// [비트] 묻는 주소의 끝 세 바이트로 "그 주소만 듣는" 여러 명 주소(ff02::1:ffXX:XXXX)를 만든다
		(unsigned short) (0xff00 | tb[13]),
		(unsigned short) (((unsigned short) tb[14] << 8) | tb[15]));

	proto_ndp_t ndp;
	memset (&ndp, 0, sizeof (proto_ndp_t));
	ndp.type = NET_NDP_TYPE_NBSOL;
	ndp.code = 0;
	ndp.flags = 0;
	memcpy (ndp.target, target_ip, sizeof (net_ipv6));
	ndp.ll_type = NET_NDP_OPT_SRC_LLADDR;
	ndp.ll_length = 1;
	memcpy (ndp.ll_mac, i->dev->dev_addr, 6);
	ndp.checksum = 0;
	ndp.checksum = checksum16_ipv6 (ip.ip_source, ip.ip_dest, &ndp,
		sizeof (proto_ndp_t), NET_PROTO_IP_TYPE_ICMP6);

	return net_proto_ipv6_send (i, &packet, &ip, (char *) &ndp, sizeof (proto_ndp_t));
}

/**
 *  "그 주소는 저예요"(종류 136)라고 답하기
 *
 *  기능   : Send ICMPv6 Neighbor Advertisement (Type 136) reply
 *  입력   : i (netif_t*) - 네트워크 장치
 *           source (net_ipv6) - 받을 쪽 IPv6 주소
 *           target (net_ipv6) - 물어본 주소 (우리 주소)
 *           mac_dest (mac_addr_t) - 받을 쪽 하드웨어 주소
 *  반환   : unsigned - 보냈으면 0이 아닌 값
 *  콜스택 : 부트로더 → START → Main() → … → net_packet_handler() → net_proto_ipv6_handler() → net_proto_icmp6_handler() → ndp_nbsol_handler() → ndp_send_nbreply()
 *  호출하는 곳 : ndp_nbsol_handler()
 *  호출하는 함수 : memset(), memcpy(), net_proto_ipv6_is_unspecified(), NET_IPV6_TO_ADDR(), checksum16_ipv6(), net_proto_ipv6_send()
 */
unsigned ndp_send_nbreply (netif_t *i, net_ipv6 source, net_ipv6 target, mac_addr_t mac_dest)
{
	if (!i || !i->dev)
		return 0;

	packet_t packet;
	memset (&packet, 0, sizeof (packet_t));
	memcpy (&packet.mac_source, i->dev->dev_addr, 6);
	memcpy (&packet.mac_dest, mac_dest, 6);
	packet.type = NET_PACKET_TYPE_IPV6;

	proto_ipv6_t ip;
	memset (&ip, 0, sizeof (proto_ipv6_t));
	ip.ver = 0x60;
	ip.tclass = 0;
	ip.flabel = 0;
	ip.pl_len = swap16 (sizeof (proto_ndp_t));
	ip.nhead = NET_PROTO_IP_TYPE_ICMP6;
	ip.hop = 255;

	/* Source IP should match the target address we are advertising */
	memcpy (ip.ip_source, target, sizeof (net_ipv6));

	/* If requester was unspecified :: (DAD), reply to all-nodes ff02::1 */
	if (net_proto_ipv6_is_unspecified (source)) {
		NET_IPV6_TO_ADDR (ip.ip_dest, 0xff02, 0, 0, 0, 0, 0, 0, 1);
		packet.mac_dest[0] = 0x33;
		packet.mac_dest[1] = 0x33;
		packet.mac_dest[2] = 0x00;
		packet.mac_dest[3] = 0x00;
		packet.mac_dest[4] = 0x00;
		packet.mac_dest[5] = 0x01;
	} else {
		memcpy (ip.ip_dest, source, sizeof (net_ipv6));
	}

	proto_ndp_t ndp;
	memset (&ndp, 0, sizeof (proto_ndp_t));
	ndp.type = NET_NDP_TYPE_NBADVERT;
	ndp.code = 0;
	/* Solicited (0x40000000) | Override (0x20000000) */
	ndp.flags = swap32 (net_proto_ipv6_is_unspecified (source) ? 0x20000000 : 0x60000000);
	memcpy (ndp.target, target, sizeof (net_ipv6));
	ndp.ll_type = NET_NDP_OPT_TGT_LLADDR;
	ndp.ll_length = 1;
	memcpy (ndp.ll_mac, i->dev->dev_addr, 6);
	ndp.checksum = 0;
	ndp.checksum = checksum16_ipv6 (ip.ip_source, ip.ip_dest, &ndp,
		sizeof (proto_ndp_t), NET_PROTO_IP_TYPE_ICMP6);

	return net_proto_ipv6_send (i, &packet, &ip, (char *) &ndp, sizeof (proto_ndp_t));
}

/**
 *  누가 하드웨어 주소를 물어보면(종류 135) 우리 주소일 때 답하기
 *
 *  기능   : Handle incoming Neighbor Solicitation (Type 135)
 *  입력   : i (netif_t*) - 네트워크 장치
 *           packet (packet_t*) - 이더넷 머리 (보낸 쪽과 받는 쪽의 하드웨어 주소)
 *           source (net_ipv6) - 보낸 쪽 IPv6 주소
 *           buf (char*) - ICMPv6 묶음
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 1 처리함, 0 잘못된 묶음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_packet_handler() → net_proto_ipv6_handler() → net_proto_icmp6_handler() → ndp_nbsol_handler()
 *  호출하는 곳 : net_proto_icmp6_handler()
 *  호출하는 함수 : memcpy(), net_proto_ipv6_is_unspecified(), ndp_cache_add(), net_proto_ipv6_is_local_addr(), ndp_send_nbreply()
 */
unsigned ndp_nbsol_handler (netif_t *i, packet_t *packet, net_ipv6 source, char *buf, unsigned len)
{
	if (!i || !packet || !buf || len < 24)
		return 0;

	proto_ndp_t *ndp = (proto_ndp_t *) buf;

	/* Learn requester's link-layer address if Source LLAddr option is present */
	mac_addr_t reply_mac;
	memcpy (reply_mac, packet->mac_source, 6);

	unsigned off = 24;
	while (off + 2 <= len) {
		unsigned char opt_type = (unsigned char) buf[off];
		unsigned char opt_len = (unsigned char) buf[off + 1];
		if (opt_len == 0)
			break;
		unsigned opt_bytes = (unsigned) opt_len * 8;
		if (off + opt_bytes > len)
			break;
		if (opt_type == NET_NDP_OPT_SRC_LLADDR && opt_bytes >= 8) {
			memcpy (reply_mac, buf + off + 2, 6);
			if (!net_proto_ipv6_is_unspecified (source))
				ndp_cache_add (reply_mac, source);
		}
		off += opt_bytes;
	}

	/* Reply if target matches either our global IPv6 or link-local IPv6 */
	if (net_proto_ipv6_is_local_addr (i, ndp->target)) {
		return ndp_send_nbreply (i, source, ndp->target, reply_mac);
	}

	return 1;
}

/**
 *  하드웨어 주소의 답(종류 136)을 기억하기
 *
 *  기능   : Handle incoming Neighbor Advertisement (Type 136)
 *  입력   : i (netif_t*) - 네트워크 장치
 *           source (net_ipv6) - 보낸 쪽 IPv6 주소
 *           buf (char*) - ICMPv6 묶음
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 1 처리함, 0 잘못된 묶음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_packet_handler() → net_proto_ipv6_handler() → net_proto_icmp6_handler() → ndp_nbadvert_handler()
 *  호출하는 곳 : net_proto_icmp6_handler()
 *  호출하는 함수 : memcpy(), ndp_cache_add(), net_proto_ipv6_is_unspecified()
 */
unsigned ndp_nbadvert_handler (netif_t *i, net_ipv6 source, char *buf, unsigned len)
{
	if (!i || !buf || len < 24)
		return 0;

	proto_ndp_t *ndp = (proto_ndp_t *) buf;
	unsigned off = 24;

	while (off + 2 <= len) {
		unsigned char opt_type = (unsigned char) buf[off];
		unsigned char opt_len = (unsigned char) buf[off + 1];
		if (opt_len == 0)
			break;
		unsigned opt_bytes = (unsigned) opt_len * 8;
		if (off + opt_bytes > len)
			break;

		if (opt_type == NET_NDP_OPT_TGT_LLADDR && opt_bytes >= 8) {
			mac_addr_t tmac;
			memcpy (tmac, buf + off + 2, 6);
			ndp_cache_add (tmac, ndp->target);
			if (!net_proto_ipv6_is_unspecified (source))
				ndp_cache_add (tmac, source);
			return 1;
		}
		off += opt_bytes;
	}

	return 1;
}

/**
 *  공유기의 알림(종류 134) 처리: 공유기 주소를 기억하고, 앞부분(prefix)으로 우리 IPv6 주소를 만든다
 *
 *  기능   : Handle incoming Router Advertisement (Type 134) for SLAAC IPv6 autoconfiguration
 *  입력   : i (netif_t*) - 네트워크 장치
 *           packet (packet_t*) - 이더넷 머리 (보낸 쪽과 받는 쪽의 하드웨어 주소)
 *           source (net_ipv6) - 보낸 쪽 IPv6 주소
 *           buf (char*) - ICMPv6 묶음
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 1 처리함, 0 잘못된 묶음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_packet_handler() → net_proto_ipv6_handler() → net_proto_icmp6_handler() → ndp_radvert_handler()
 *  호출하는 곳 : net_proto_icmp6_handler()
 *  호출하는 함수 : memcpy(), netif_ipv6_addr(), net_proto_ipv6_is_unspecified(), netif_gwv6_addr(), ndp_cache_add()
 */
unsigned ndp_radvert_handler (netif_t *i, packet_t *packet, net_ipv6 source, char *buf, unsigned len)
{
	if (!i || !i->dev || !buf || len < sizeof (proto_ndp_radv_hdr_t))
		return 0;

	mac_addr_t router_mac;
	int have_router_mac = 0;

	if (packet) {
		memcpy (router_mac, packet->mac_source, 6);
		have_router_mac = 1;
	}

	/* Parse ICMPv6 TLV options cleanly regardless of option ordering */
	unsigned off = sizeof (proto_ndp_radv_hdr_t);
	while (off + 2 <= len) {
		unsigned char opt_type = (unsigned char) buf[off];
		unsigned char opt_len = (unsigned char) buf[off + 1];
		if (opt_len == 0)
			break;

		unsigned opt_bytes = (unsigned) opt_len * 8;
		if (off + opt_bytes > len)
			break;

		if (opt_type == NET_NDP_OPT_SRC_LLADDR && opt_bytes >= 8) {
			memcpy (router_mac, buf + off + 2, 6);
			have_router_mac = 1;
		} else if (opt_type == NET_NDP_OPT_PREFIX_INFO && opt_bytes >= sizeof (proto_ndp_prefix_opt_t)) {
			proto_ndp_prefix_opt_t *popt = (proto_ndp_prefix_opt_t *) (buf + off);
			/* Autonomous address-configuration (A flag = 0x40) with /64 prefix */
			// [비트] 비트 6 = 이 앞부분으로 스스로 주소를 만들어도 된다
			if (popt->prefix_len == 64 && (popt->pflags & 0x40)) {
				net_ipv6 slaac;
				memcpy (slaac, popt->prefix, 8);
				/* Proper IEEE EUI-64 from NIC MAC: flip Universal/Local bit (0x02) */
				unsigned char *mac = i->dev->dev_addr;
				// [비트] 하드웨어 주소 첫 바이트의 비트 1을 뒤집고, 가운데에 FF FE를 넣어 뒤 64비트를 만든다
				slaac[4] = swap16 ((unsigned short) ((((unsigned short) (mac[0] ^ 0x02)) << 8) | mac[1]));
				slaac[5] = swap16 ((unsigned short) ((((unsigned short) mac[2]) << 8) | 0xff));
				slaac[6] = swap16 ((unsigned short) ((0xfe << 8) | mac[3]));
				slaac[7] = swap16 ((unsigned short) ((((unsigned short) mac[4]) << 8) | mac[5]));

				netif_ipv6_addr (i, slaac, IF_CFG_TYPE_RADVERT);
			}
		}

		off += opt_bytes;
	}

	/* Set router's source address as default IPv6 gateway */
	if (!net_proto_ipv6_is_unspecified (source)) {
		netif_gwv6_addr (i, source);
		if (have_router_mac) {
			memcpy (ndp_macgw, router_mac, 6);
			ndp_macgw_valid = 1;
			ndp_cache_add (router_mac, source);
		}
	}

	return 1;
}

/**
 *  IPv6 주소와 하드웨어 주소의 짝 기억하기
 *
 *  기능   : NDP Neighbor Cache
 *  입력   : mac (mac_addr_t) - 하드웨어 주소
 *           ip (net_ipv6) - IPv6 주소
 *  반환   : unsigned - 1 성공, 0 실패
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_packet_handler() → net_proto_ipv6_handler() → net_proto_icmp6_handler() → ndp_cache_add()
 *  호출하는 곳 : ndp_nbsol_handler(), ndp_nbadvert_handler(), ndp_radvert_handler(), net_proto_icmp6_handler(), net_proto_tcp6_handler(), net_proto_udp6_handler()
 *  호출하는 함수 : AllocateMemory(), net_proto_ipv6_is_unspecified(), net_proto_ipv6_cmp(), memcpy()
 */
unsigned ndp_cache_add (mac_addr_t mac, net_ipv6 ip)
{
	if (net_proto_ipv6_is_unspecified (ip))
		return 0;

	ndp_cache_t *cache;
	for (cache = ndp_cache_list.next; cache != &ndp_cache_list; cache = cache->next) {
		if (net_proto_ipv6_cmp (cache->ip, ip)) {
			memcpy (&cache->mac, mac, 6);
			return 1;
		}
	}

	cache = (ndp_cache_t *) NEW (sizeof (ndp_cache_t));
	if (!cache)
		return 0;

	memcpy (&cache->mac, mac, 6);
	memcpy (cache->ip, (void *) ip, sizeof (net_ipv6));

	cache->next = &ndp_cache_list;
	cache->prev = ndp_cache_list.prev;
	cache->prev->next = cache;
	cache->next->prev = cache;

	return 1;
}

/**
 *  IPv6 주소의 하드웨어 주소 찾기
 *
 *  기능   : 여러 명에게 보내는 주소면 33:33으로 시작하는 주소를 만들고, 바깥 주소면 공유기의 주소를 준다
 *  입력   : ip (net_ipv6) - IPv6 주소
 *  출력   : mac (mac_addr_t*) - 하드웨어 주소
 *  반환   : unsigned - 1 찾음, 0 모름 (물어봐야 한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp6_connect() → net_proto_tcp6_write() → ndp_cache_get()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ping() → net_proto_icmp6_ping() → net_proto_icmp6_send() → ndp_cache_get()
 *  호출하는 곳 : net_proto_icmp6_send(), net_proto_tcp6_write(), net_proto_udp6_write()
 *  호출하는 함수 : net_proto_ipv6_is_multicast(), net_proto_ipv6_network(), memcpy(), netif_findbyname(), net_proto_ipv6_is_unspecified(), net_proto_ipv6_cmp()
 */
unsigned ndp_cache_get (net_ipv6 ip, mac_addr_t *mac)
{
	if (!mac)
		return 0;

	/* Multicast IPv6 maps directly to Ethernet 33:33:ip[12..15] */
	if (net_proto_ipv6_is_multicast (ip)) {
		unsigned char *b = (unsigned char *) ip;
		(*mac)[0] = 0x33;
		(*mac)[1] = 0x33;
		(*mac)[2] = b[12];
		(*mac)[3] = b[13];
		(*mac)[4] = b[14];
		(*mac)[5] = b[15];
		return 1;
	}

	ndp_cache_t *cache;

	if (net_proto_ipv6_network (ip)) {
		if (ndp_macgw_valid) {
			memcpy (mac, &ndp_macgw, 6);
			return 1;
		}

		netif_t *eth = netif_findbyname ("eth0");
		if (!eth || net_proto_ipv6_is_unspecified (eth->gwv6))
			return 0;

		for (cache = ndp_cache_list.next; cache != &ndp_cache_list; cache = cache->next) {
			if (net_proto_ipv6_cmp (cache->ip, eth->gwv6)) {
				memcpy (mac, cache->mac, 6);
				return 1;
			}
		}
		return 0;
	}

	for (cache = ndp_cache_list.next; cache != &ndp_cache_list; cache = cache->next) {
		if (net_proto_ipv6_cmp (cache->ip, ip)) {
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
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_netif() → init_proto_ndp()
 *  호출하는 곳 : init_netif()
 *  호출하는 함수 : memset()
 */
unsigned init_proto_ndp ()
{
	ndp_cache_list.next = &ndp_cache_list;
	ndp_cache_list.prev = &ndp_cache_list;
	memset (ndp_macgw, 0, sizeof (ndp_macgw));
	ndp_macgw_valid = 0;

	return 1;
}
