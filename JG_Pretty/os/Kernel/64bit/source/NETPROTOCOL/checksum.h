/**
 *  파일 : NETPROTOCOL/checksum.h
 *
 *  전체 기능 : 검사 합(checksum.c)의 함수
 */
#ifndef _CHECKSUM_H
#define _CHECKSUM_H

#include "ip.h"

extern unsigned short checksum16 (void *_buf, int len);
extern unsigned short checksum16_tcp (net_ipv4 ip_source, net_ipv4 ip_dest, void *tcp_buf, int len);
extern unsigned short checksum16_udp (net_ipv4 ip_source, net_ipv4 ip_dest, void *udp_buf, int len);
extern unsigned short checksum16_ipv6 (net_ipv6 ip_source, net_ipv6 ip_dest, void *buf, int len, unsigned char proto);

#endif
