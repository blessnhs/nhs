/**
 *  파일 : NETPROTOCOL/ndp.h
 *
 *  전체 기능 : NDP 묶음의 모양과 종류 번호, ndp.c의 함수
 */
#ifndef _NDP_H
#define _NDP_H

#include "ip.h"
#include "packet.h"

#define NET_NDP_TYPE_RSOL		0x85	/* 133: Router Solicitation */
#define NET_NDP_TYPE_RADVERT		0x86	/* 134: Router Advertisement */
#define NET_NDP_TYPE_NBSOL		0x87	/* 135: Neighbor Solicitation */
#define NET_NDP_TYPE_NBADVERT		0x88	/* 136: Neighbor Advertisement */

#define NET_NDP_OPT_SRC_LLADDR		1
#define NET_NDP_OPT_TGT_LLADDR		2
#define NET_NDP_OPT_PREFIX_INFO		3

typedef struct ndp_cache_context {
	struct ndp_cache_context *next, *prev;

	net_ipv6 ip;
	mac_addr_t mac;
} ndp_cache_t;

/* Neighbor Solicitation / Advertisement (with optional 8-byte link-layer option) */
typedef struct proto_ndp_t {
	unsigned char type;
	unsigned char code;
	unsigned short checksum;
	unsigned flags;
	net_ipv6 target;

	/* ICMPv6 option (Type 1 = Source LLAddr, Type 2 = Target LLAddr) */
	unsigned char ll_type;
	unsigned char ll_length;
	mac_addr_t ll_mac;
} __attribute__((packed)) proto_ndp_t;

/* Router Solicitation (RFC 4861 Section 4.1) */
typedef struct proto_ndp_rsol_t {
	unsigned char type;
	unsigned char code;
	unsigned short checksum;
	unsigned reserved;

	/* Source Link-Layer Address option */
	unsigned char ll_type;
	unsigned char ll_length;
	mac_addr_t ll_mac;
} __attribute__((packed)) proto_ndp_rsol_t;

/* Router Advertisement base header (16 bytes) */
typedef struct proto_ndp_radv_hdr_t {
	unsigned char type;
	unsigned char code;
	unsigned short checksum;
	unsigned char hop_limit;
	unsigned char flags;
	unsigned short rlifetime;
	unsigned reach_time;
	unsigned retr_time;
} __attribute__((packed)) proto_ndp_radv_hdr_t;

/* Prefix Information option (Type 3, 32 bytes) */
typedef struct proto_ndp_prefix_opt_t {
	unsigned char type;
	unsigned char length;
	unsigned char prefix_len;
	unsigned char pflags;
	unsigned valid_ltime;
	unsigned pref_ltime;
	unsigned reserved2;
	net_ipv6 prefix;
} __attribute__((packed)) proto_ndp_prefix_opt_t;

extern unsigned ndp_send_rrequest (netif_t *i);
extern unsigned ndp_send_nbrequest (netif_t *i, net_ipv6 dest);
extern unsigned ndp_send_nbreply (netif_t *i, net_ipv6 source, net_ipv6 target, mac_addr_t mac_dest);
extern unsigned ndp_nbsol_handler (netif_t *i, packet_t *packet, net_ipv6 source, char *buf, unsigned len);
extern unsigned ndp_nbadvert_handler (netif_t *i, net_ipv6 source, char *buf, unsigned len);
extern unsigned ndp_radvert_handler (netif_t *i, packet_t *packet, net_ipv6 source, char *buf, unsigned len);
extern unsigned ndp_cache_add (mac_addr_t mac, net_ipv6 ip);
extern unsigned ndp_cache_get (net_ipv6 ip, mac_addr_t *mac);
extern unsigned init_proto_ndp ();

#endif
