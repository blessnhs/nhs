/**
 *  파일 : NETPROTOCOL/socket.h
 *
 *  전체 기능 : 소켓의 자료형(sockaddr 등)과 상수, socket.c의 함수
 */
#ifndef _SOCKET_H
#define _SOCKET_H

#include "ip.h"
#include "file.h"
#include "../Types.h"

#define FD_SOCK		0x80
#define AF_LOCAL	AF_UNIX

#define AF_UNSPEC	0	/* unspecified */
#define AF_UNIX		1	/* local to host (pipes, portals) */
#define AF_INET		2	/* internetwork: UDP, TCP, etc. */
#define AF_INET6	10	/* IPv6 (dual-stack with ::ffff:a.b.c.d) */
#define AF_RS232	11	/* serial communication */

#define PF_UNSPEC	AF_UNSPEC
#define PF_UNIX		AF_UNIX
#define PF_INET		AF_INET
#define PF_INET6	AF_INET6

#define SOCK_STREAM	1	/* stream socket (TCP) */
#define SOCK_DGRAM	2	/* datagram socket (UDP) */
#define SOCK_RAW	3	/* raw-protocol interface */
#define SOCK_RDM	4
#define SOCK_SEQPACKET	5
#define SOCK_PACKET	10

#define IPPROTO_IP	0
#define IPPROTO_ICMP	1
#define IPPROTO_TCP	6
#define IPPROTO_UDP	17
#define IPPROTO_IPV6	41
#define IPPROTO_ICMPV6	58

#define	INADDR_ANY		0x00000000
#define	INADDR_BROADCAST	0xffffffff
#define	INADDR_NONE		0xffffffff

#define	IN_LOOPBACKNET		127

/* Shutdown modes */
#define SHUT_RD		0
#define SHUT_WR		1
#define SHUT_RDWR	2

#define SOCK_ADDR_LEN	16

typedef unsigned short sa_family_t;
typedef unsigned int socklen_t;

typedef struct sockaddr {
	sa_family_t sa_family;
	char sa_data[14];
} sockaddr;

typedef struct sockaddr_in {
	sa_family_t sin_family;
	net_port sin_port;
	net_ipv4 sin_addr;
	char sin_zero[8];
} sockaddr_in;

typedef struct sockaddr_in6 {
	sa_family_t sin6_family;
	net_port sin6_port;
	unsigned int sin6_flowinfo;
	net_ipv6 sin6_addr;
	unsigned int sin6_scope_id;
} sockaddr_in6;

#define UNIX_PATH_MAX	108

typedef struct sockaddr_un {
	sa_family_t sun_family;
	char sun_path[UNIX_PATH_MAX];
} sockaddr_un;

typedef struct hostent {
	char *h_name;
	char **h_aliases;
	int h_addrtype;
	int h_length;
	char *h_addr;
} hostent;

/* Socket context */
typedef struct socket_context {
	struct socket_context *next, *prev;

	int fd;
	int family;
	int type;
	int protocol;
	int v4mapped;	/* 1 if AF_INET6 socket is bound/connected to ::ffff:a.b.c.d */
} socket_t;

/* Socket API */
extern int socket (int family, int type, int protocol);
extern hostent *gethostbyname (char *hostname);
extern int connect (int fd, sockaddr *addr, socklen_t len);
extern int send (int fd, char *msg, size_t size, int flags);
extern int sendto (int fd, char *msg, size_t size, int flags, sockaddr *to, socklen_t tolen);
extern int sock_ready (int fd);
extern int recv (int fd, char *msg, size_t size, int flags);
extern int recvfrom (int fd, char *msg, size_t size, int flags, sockaddr *from, socklen_t fromlen);
extern int bind (int fd, sockaddr *addr, socklen_t len);
extern int listen (int fd, int backlog);
extern int accept (int fd, sockaddr *addr, socklen_t *addrlen);
extern int sclose (int fd);
extern int sfcntl (int fd, int cmd, long arg);
extern int sselect (int readfd, int writefd, int exceptfd);
extern int inet_pton (int af, const char *src, void *dst);
extern const char *inet_ntop (int af, const void *src, char *dst, socklen_t size);
extern unsigned int init_socket ();

#endif
