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
#include "../console.h"

ndp_cache_t ndp_cache_list;
static mac_addr_t ndp_macgw;
static int ndp_macgw_valid = 0;

/* Send ICMPv6 Router Solicitation (Type 133) to all-routers multicast ff02::2 */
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

/* Send ICMPv6 Neighbor Solicitation (Type 135) to solicited-node multicast */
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

/* Send ICMPv6 Neighbor Advertisement (Type 136) reply */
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

/* Handle incoming Neighbor Solicitation (Type 135) */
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

/* Handle incoming Neighbor Advertisement (Type 136) */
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

/* Handle incoming Router Advertisement (Type 134) for SLAAC IPv6 autoconfiguration */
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
			if (popt->prefix_len == 64 && (popt->pflags & 0x40)) {
				net_ipv6 slaac;
				memcpy (slaac, popt->prefix, 8);
				/* Proper IEEE EUI-64 from NIC MAC: flip Universal/Local bit (0x02) */
				unsigned char *mac = i->dev->dev_addr;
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

/* NDP Neighbor Cache */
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

unsigned init_proto_ndp ()
{
	ndp_cache_list.next = &ndp_cache_list;
	ndp_cache_list.prev = &ndp_cache_list;
	memset (ndp_macgw, 0, sizeof (ndp_macgw));
	ndp_macgw_valid = 0;

	return 1;
}
