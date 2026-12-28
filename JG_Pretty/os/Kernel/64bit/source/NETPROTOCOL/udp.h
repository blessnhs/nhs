/**
 *  파일 : NETPROTOCOL/udp.h
 *
 *  전체 기능 : UDP 머리와 연결의 모양, udp.c와 udp6.c의 함수
 */
#ifndef _UDP_H
#define _UDP_H

#include "ip.h"
#include "socket.h"

#define PROTO_UDP_CONN_STATE_NEW	0x1

/* UDPv4 connection structure */
typedef struct proto_udp_conn_context {
	struct proto_udp_conn_context *next, *prev;

	net_ipv4 ip_source;
	net_ipv4 ip_dest;

	net_port port_source;
	net_port port_dest;

	net_ipv4 last_peer_ip;
	net_port last_peer_port;

	volatile unsigned short flags;
	unsigned char bind;
	volatile unsigned char state;
	unsigned short fd;

	netif_t *netif;

	volatile unsigned len;
	char *data;
} proto_udp_conn_t;

/* UDPv6 connection structure */
typedef struct proto_udp6_conn_context {
	struct proto_udp6_conn_context *next, *prev;

	net_ipv6 ip_source;
	net_ipv6 ip_dest;

	net_port port_source;
	net_port port_dest;

	net_ipv6 last_peer_ip;
	net_port last_peer_port;

	volatile unsigned short flags;
	unsigned char bind;
	volatile unsigned char state;
	unsigned short fd;

	netif_t *netif;

	volatile unsigned len;
	char *data;
} proto_udp6_conn_t;

/* UDP header (8 bytes) */
typedef struct proto_udp_t {
	net_port port_source;
	net_port port_dest;
	unsigned short len;
	unsigned short checksum;
} __attribute__((packed)) proto_udp_t;

/* externs */
extern int net_proto_udp_anycast (int fd);
extern int net_proto_udp_port (int fd, net_port port);
extern int net_proto_udp_set_netif (int fd, netif_t *netif);
extern int net_proto_udp_info (int fd, int what, sockaddr_in *addr);
extern unsigned init_net_proto_udp ();
extern unsigned init_net_proto_udp6 ();

#endif
