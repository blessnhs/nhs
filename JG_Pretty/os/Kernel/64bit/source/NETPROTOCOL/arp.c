#include "eth.h"
#include "net.h"
#include "if.h"
#include "packet.h"
#include "ip.h"
#include "arp.h"
#include "../DynamicMemory.h"
#include "../Utility.h"

arp_cache_t arp_cache_list;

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

/* ARP Cache */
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

unsigned arp_cache_get (net_ipv4 ip, mac_addr_t *mac)
{
	if (!mac)
		return 0;

	if (ip == 0xffffffff) {
		memset (mac, 0xff, 6);
		return 1;
	}

	/* Multicast (224.0.0.0/4) has fixed addresses, nobody answers for them */
	if ((ip & 0xf0) == 0xe0) {
		unsigned char *m = (unsigned char *) mac;
		m[0] = 0x01; m[1] = 0x00; m[2] = 0x5e;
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

unsigned init_proto_arp ()
{
	arp_cache_list.next = &arp_cache_list;
	arp_cache_list.prev = &arp_cache_list;
	return 1;
}
