#include "eth.h"
#include "net.h"
#include "if.h"
#include "ip.h"
#include "arp.h"
#include "ndp.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../console.h"

netif_t netif_list;
static net_port netif_port = 49152;
extern unsigned short _rand14 (void);
static netif_t *g_default_netif = 0;

/* Find interface by device name (e.g. "eth0") */
netif_t *netif_findbyname (char *name)
{
	if (!name)
		return 0;

	netif_t *netif;
	for (netif = netif_list.next; netif != &netif_list; netif = netif->next) {
		if (netif->dev && netif->dev->name && !strcmp (netif->dev->name, name))
			return netif;
	}

	return 0;
}

void netif_set_default (netif_t *netif)
{
	if (netif && netif->dev)
		g_default_netif = netif;
}

netif_t *netif_get_default (void)
{
	netif_t *netif;
	if (g_default_netif && g_default_netif->dev) {
		for (netif = netif_list.next; netif != &netif_list; netif = netif->next) {
			if (netif == g_default_netif)
				return g_default_netif;
		}
	}

	/* Prefer any active DHCP-configured interface (e.g. wlan0) over static fallback */
	for (netif = netif_list.next; netif != &netif_list; netif = netif->next) {
		if (netif->dev && netif->cfg == IF_CFG_TYPE_DHCP && netif->ip != 0)
			return netif;
	}

	netif = netif_findbyname ("eth0");
	if (netif)
		return netif;

	if (netif_list.next != &netif_list)
		return netif_list.next;

	return 0;
}

unsigned netif_ip_addr (netif_t *netif, net_ipv4 ip, unsigned char cfg)
{
	if (!netif)
		return 0;

	netif->ip = ip;
	netif->cfg = cfg;
	return 1;
}

unsigned netif_mask_addr (netif_t *netif, net_ipv4 mask)
{
	if (!netif)
		return 0;

	netif->netmask = mask;
	return 1;
}

unsigned netif_ipv6_addr (netif_t *netif, net_ipv6 ip, unsigned char cfg)
{
	if (!netif)
		return 0;

	memcpy (netif->ipv6, ip, sizeof (net_ipv6));
	netif->cfgv6 = cfg;
	return 1;
}

unsigned netif_ipv6_ll_addr (netif_t *netif, net_ipv6 ip)
{
	if (!netif)
		return 0;

	memcpy (netif->ipv6_ll, ip, sizeof (net_ipv6));
	return 1;
}

unsigned netif_gw_addr (netif_t *netif, net_ipv4 gw)
{
	if (!netif)
		return 0;

	netif->gw = gw;
	return 1;
}

unsigned netif_gwv6_addr (netif_t *netif, net_ipv6 gw)
{
	if (!netif)
		return 0;

	memcpy (netif->gwv6, gw, sizeof (net_ipv6));
	return 1;
}

/* Generate IEEE EUI-64 interface identifier from 6-byte MAC address */
static void netif_make_eui64 (const mac_addr_t mac, unsigned short prefix0,
	unsigned short prefix1, unsigned short prefix2, unsigned short prefix3, net_ipv6 out)
{
	unsigned short id4 = (unsigned short) ((((unsigned short) (mac[0] ^ 0x02)) << 8) | mac[1]);
	unsigned short id5 = (unsigned short) ((((unsigned short) mac[2]) << 8) | 0xff);
	unsigned short id6 = (unsigned short) ((0xfe << 8) | mac[3]);
	unsigned short id7 = (unsigned short) ((((unsigned short) mac[4]) << 8) | mac[5]);

	NET_IPV6_TO_ADDR (out, prefix0, prefix1, prefix2, prefix3, id4, id5, id6, id7);
}

/* Create new network interface */
netif_t *netif_create (struct netdev_t *dev)
{
	if (!dev)
		return 0;

	netif_t *netif = (netif_t *) NEW (sizeof (netif_t));
	if (!netif)
		return 0;

	memset (netif, 0, sizeof (netif_t));
	netif->dev = dev;

	/* Default IPv4 configuration (updated via DHCP if available) */
	netif_ip_addr (netif, NET_IPV4_TO_ADDR (192, 168, 0, 25), IF_CFG_TYPE_STATIC);
	netif_mask_addr (netif, NET_IPV4_TO_ADDR (255, 255, 255, 0));
	netif_gw_addr (netif, NET_IPV4_TO_ADDR (192, 168, 0, 1));

	/* Auto-generate EUI-64 Link-Local IPv6 (fe80::...) from MAC */
	net_ipv6 ll;
	netif_make_eui64 (dev->dev_addr, 0xfe80, 0, 0, 0, ll);
	netif_ipv6_ll_addr (netif, ll);

	/* Default SLAAC-compatible IPv6 fallback (updated automatically by Router Advertisement) */
	net_ipv6 ipv6_def, gwv6_def;
	netif_make_eui64 (dev->dev_addr, 0xfec0, 0, 0, 0, ipv6_def);
	NET_IPV6_TO_ADDR (gwv6_def, 0xfec0, 0, 0, 0, 0, 0, 0, 0x0002);
	netif_ipv6_addr (netif, ipv6_def, IF_CFG_TYPE_STATIC);
	netif_gwv6_addr (netif, gwv6_def);

	netif_attach (netif);
	return netif;
}

/* Add into interface list */
void netif_attach (netif_t *netif)
{
	netif->next = &netif_list;
	netif->prev = netif_list.prev;
	netif->prev->next = netif;
	netif->next->prev = netif;
}

/* Take an unplugged interface out of the list. Connections and running loops may still point to
 * it, so it is not freed and keeps its own next pointer. */
void netif_detach (netif_t *netif)
{
	netif->prev->next = netif->next;
	netif->next->prev = netif->prev;
}

static void print_hex2 (unsigned char v)
{
	static const char hex[] = "0123456789abcdef";
	char buf[3];
	buf[0] = hex[(v >> 4) & 0xf];
	buf[1] = hex[v & 0xf];
	buf[2] = '\0';
	Printf ("%s", buf);
}

void iflist_display ()
{
	netif_t *netif;
	char ipv4_str[20];
	char mask_str[20];
	char gw4_str[20];
	char ipv6_str[48];
	char ipv6ll_str[48];
	char gw6_str[48];

	for (netif = netif_list.next; netif != &netif_list; netif = netif->next) {
		if (!netif->dev)
			continue;

		Printf ("%s\tLink encap: Ethernet  HWaddr ", netif->dev->name);
		for (int m = 0; m < 6; m++) {
			print_hex2 (netif->dev->dev_addr[m]);
			if (m < 5)
				Printf (":");
		}
		Printf ("\n");

		net_proto_ip_convert2 (netif->ip, ipv4_str);
		net_proto_ip_convert2 (netif->netmask, mask_str);
		net_proto_ip_convert2 (netif->gw, gw4_str);
		Printf ("\tinet addr: %s  Mask: %s  GW: %s (%s)\n",
			ipv4_str, mask_str, gw4_str,
			netif->cfg == IF_CFG_TYPE_DHCP ? "DHCP" : "Static");

		net_proto_ipv6_format (netif->ipv6, ipv6_str, sizeof (ipv6_str));
		net_proto_ipv6_format (netif->ipv6_ll, ipv6ll_str, sizeof (ipv6ll_str));
		net_proto_ipv6_format (netif->gwv6, gw6_str, sizeof (gw6_str));
		Printf ("\tinet6 addr: %s/64 (%s)\n",
			ipv6_str, netif->cfgv6 == IF_CFG_TYPE_RADVERT ? "SLAAC" : "Static");
		Printf ("\tinet6 link: %s/64  GW6: %s\n", ipv6ll_str, gw6_str);

		Printf ("\tRX bytes: %d  TX bytes: %d\n\n",
			(int) netif->dev->info_rx, (int) netif->dev->info_tx);
	}
}

/* Ephemeral port allocator (IANA dynamic range 49152..65534) */
net_port netif_port_get ()
{
	netif_port++;
	if (netif_port < 49152 || netif_port >= 65535)
		netif_port = 49152;

	return netif_port;
}

unsigned init_netif ()
{
	netif_list.next = &netif_list;
	netif_list.prev = &netif_list;

	/* Starting at the same port after every boot collides with connections that servers still
	 * remember from before the reboot */
	netif_port = (net_port) (49152 + _rand14 ());

	if (!init_proto_arp ())
		return 0;

	if (!init_proto_ndp ())
		return 0;

	return 1;
}
