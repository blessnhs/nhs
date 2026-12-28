/**
 *  파일 : NETPROTOCOL/ip.h
 *
 *  전체 기능 : IPv4와 IPv6 머리의 모양, 종류 번호, 함수
 */
#ifndef _IP_H
#define _IP_H

typedef unsigned int net_ipv4;
typedef unsigned short net_ipv6[8];

// [비트] 비트를 나누어 하나로 합친다: 비트 24부터 (net_ipv4)(d), 비트 16부터 (net_ipv4)(c), 비트 8부터 (net_ipv4)(b), 비트 0부터 (net_ipv4)(a)
#define NET_IPV4_TO_ADDR(a, b, c, d) \
	(((net_ipv4)(d) << 24) | (((net_ipv4)(c) & 0xff) << 16) | (((net_ipv4)(b) & 0xff) << 8) | ((net_ipv4)(a) & 0xff))

#define NET_PROTO_IP_TYPE_ICMP	0x1
#define NET_PROTO_IP_TYPE_ICMP6	0x3a
#define NET_PROTO_IP_TYPE_TCP	0x6
#define NET_PROTO_IP_TYPE_TCP6	0x6
#define NET_PROTO_IP_TYPE_UDP	0x11
#define NET_PROTO_IP_TYPE_UDP6	0x11
#define NET_PROTO_IP_TYPE_TUN6	0x29

#define NET_PROTO_IP_FLAG_TUNNEL 0x80

typedef struct proto_ip_t {
	// [비트] 비트 필드(이름과 비트 번호, 비트 0이 가장 아래): head_len 0~3, ver 4~7
	unsigned char head_len:4;
	unsigned char ver:4;

	unsigned char res0;

	unsigned short total_len;

	unsigned short ident;

	unsigned char flags;

	unsigned char frag;

	unsigned char ttl;

	unsigned char proto;

	unsigned short checksum;

	net_ipv4 ip_source;
	net_ipv4 ip_dest;
} __attribute__((packed)) proto_ip_t;

typedef struct proto_ipv6_t {
	unsigned char ver;
	unsigned char tclass;
	unsigned short flabel;

	unsigned short pl_len;

	unsigned char nhead;

	unsigned char hop;

	net_ipv6 ip_source;
	net_ipv6 ip_dest;
} __attribute__((packed)) proto_ipv6_t;

#include "if.h"

/* IPv4 helpers */
extern void net_proto_ip_print (net_ipv4 ip);
extern net_ipv4 net_proto_ip_convert (char *ip);
extern unsigned net_proto_ip_network (net_ipv4 ip);
extern unsigned net_proto_ip_convert2 (net_ipv4 ip, char *ip_addr);
extern unsigned inet_addr (const char *src);

/* IPv6 helpers + IPv4/IPv6 dual-stack utilities */
extern void NET_IPV6_TO_ADDR (net_ipv6 ip, unsigned short a, unsigned short b, unsigned short c, unsigned short d,
	unsigned short e, unsigned short f, unsigned short g, unsigned short h);
extern unsigned net_proto_ipv6_cmp (net_ipv6 ip, net_ipv6 ip2);
extern void net_proto_ipv6_print (net_ipv6 ip);
extern unsigned net_proto_ipv6_format (const net_ipv6 ip, char *out, int outlen);
extern unsigned net_proto_ipv6_convert (net_ipv6 dest, char *ip);
extern unsigned net_proto_ipv6_network (net_ipv6 ip);
extern unsigned net_proto_ipv6_is_v4mapped (const net_ipv6 ip, net_ipv4 *out_v4);
extern void net_proto_ipv6_make_v4mapped (net_ipv4 v4, net_ipv6 out_v6);
extern unsigned net_proto_ipv6_is_linklocal (const net_ipv6 ip);
extern unsigned net_proto_ipv6_is_unspecified (const net_ipv6 ip);
extern unsigned net_proto_ipv6_is_multicast (const net_ipv6 ip);
struct netif_context;
extern unsigned net_proto_ipv6_is_local_addr (struct netif_context *netif, const net_ipv6 ip);
extern void net_proto_ipv6_select_src (struct netif_context *netif, const net_ipv6 dest, net_ipv6 src_out);

extern unsigned init_net_packet ();

#endif
