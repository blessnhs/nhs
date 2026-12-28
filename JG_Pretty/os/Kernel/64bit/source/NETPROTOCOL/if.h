/**
 *  파일 : NETPROTOCOL/if.h
 *
 *  전체 기능 : 네트워크 장치(netif_t)의 모양과 if.c의 함수
 */
#ifndef _IF_H
#define _IF_H

#include "eth.h"
#include "net.h"
#include "ip.h"

/* type of the ip address configuration */
#define IF_CFG_TYPE_STATIC	0
#define IF_CFG_TYPE_DHCP	1
#define IF_CFG_TYPE_RADVERT	2	/* ipv6 SLAAC */

/* Network interface structure */
typedef struct netif_context {
	struct netif_context *next, *prev;

	struct netdev_t *dev;
	net_ipv4 ip;
	net_ipv4 netmask;
	net_ipv4 gw;
	net_ipv6 ipv6;		/* Global / site-local IPv6 (e.g. fec0::... or 2001:...) */
	net_ipv6 ipv6_ll;	/* Link-local EUI-64 IPv6 (fe80::...) */
	net_ipv6 gwv6;		/* IPv6 default router */
	char buf_rx[2048 * 2];
	char buf_tx[2048 * 2];
	unsigned char cfg;
	unsigned char cfgv6;
} netif_t;

extern netif_t netif_list;

unsigned netif_ip_addr (netif_t *netif, net_ipv4 ip, unsigned char cfg);
unsigned netif_mask_addr (netif_t *netif, net_ipv4 mask);
unsigned netif_ipv6_addr (netif_t *netif, net_ipv6 ip, unsigned char cfg);
unsigned netif_ipv6_ll_addr (netif_t *netif, net_ipv6 ip);
unsigned netif_gw_addr (netif_t *netif, net_ipv4 gw);
unsigned netif_gwv6_addr (netif_t *netif, net_ipv6 gw);
netif_t *netif_findbyname (char *name);
netif_t *netif_get_default (void);
void netif_set_default (netif_t *netif);
netif_t *netif_create (struct netdev_t *dev);
void netif_attach (netif_t *netif);
void netif_detach (netif_t *netif);
void iflist_display ();
net_port netif_port_get ();
unsigned init_netif ();

#endif
