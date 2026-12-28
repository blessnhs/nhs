/**
 *  파일 : NETPROTOCOL/socket.c
 *
 *  전체 기능 : 소켓: 앱이 쓰는 네트워크 함수(socket, connect, send, recv …)의 입구
 *    소켓의 종류(IPv4, IPv6, 같은 컴퓨터 안의 UNIX, 시리얼)와 방식(TCP, UDP)을 보고 맞는 파일의 함수로 넘긴다
 *    IPv6 소켓으로 IPv4 주소(::ffff:a.b.c.d)에 연결하면 안에서 IPv4 연결로 바꾼다(v4mapped)
 *
 *  이 파일을 쓰는 곳 : WIN32/Win32API.c, ConsoleShell.c, MODULE/ftp.c, VNCViewer.c, NETPROTOCOL/http.c, FS/smb.c, NETPROTOCOL/dhcp.c, NETPROTOCOL/dns.c, DriverKernel.c, NETPROTOCOL/fcntl.c, Main.c
 */
/*
 *  Dual-Stack IPv4 / IPv6 Socket Layer (POSIX-compatible AF_INET & AF_INET6)
 *  Supports protocol=0 auto-inference, compressed IPv6, and IPv4-mapped IPv6 (::ffff:a.b.c.d)
 */

#include "socket.h"
#include "../Task.h"
#include "fd.h"
#include "dns.h"
#include "../Errno.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Synchronization.h"

socket_t socket_list;
static MUTEX mutex_socket;	/* Protects the list; a socket itself belongs to the program that opened it */

/**
 *  소켓을 목록에 넣기
 *
 *  입력   : sock (socket_t*) - 소켓
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_socket() → socket() → socket_link()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → socket() → socket_link()
 *  호출하는 곳 : socket(), accept()
 *  호출하는 함수 : Lock(), Unlock()
 */
static void socket_link (socket_t *sock)
{
	Lock (&mutex_socket);
	sock->next = &socket_list;
	sock->prev = socket_list.prev;
	sock->prev->next = sock;
	sock->next->prev = sock;
	Unlock (&mutex_socket);
}

/**
 *  번호로 소켓 찾기
 *
 *  입력   : fd (int) - 소켓 번호
 *  반환   : socket_t* - 소켓, 없으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → socket_getbyfd()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → socket_getbyfd()
 *  호출하는 곳 : connect(), send(), sendto(), sock_ready(), recv(), recvfrom(), bind(), listen() 외 4곳
 *  호출하는 함수 : Lock(), Unlock()
 */
socket_t *socket_getbyfd (int fd)
{
	socket_t *sock, *found = 0;
	Lock (&mutex_socket);
	for (sock = socket_list.next; sock != &socket_list; sock = sock->next) {
		if (sock->fd == fd) {
			found = sock;
			break;
		}
	}
	Unlock (&mutex_socket);
	return found;
}

/**
 *  IPv6 소켓을 IPv4 연결로 바꾸기
 *
 *  기능   : Convert AF_INET6 socket seamlessly into IPv4-mapped dual-stack mode
 *  입력   : sock (socket_t*) - 소켓
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → socket_enable_v4mapped()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → socket_enable_v4mapped()
 *  호출하는 곳 : connect(), sendto(), bind()
 *  호출하는 함수 : fd_get(), net_proto_tcp6_close(), net_proto_tcp_socket(), net_proto_udp6_close(), net_proto_udp_socket()
 */
static int socket_enable_v4mapped (socket_t *sock)
{
	if (!sock || sock->family != AF_INET6)
		return -1;
	if (sock->v4mapped)
		return 0;

	fd_t *pfd = fd_get (sock->fd);
	if (!pfd)
		return -1;

	/* Tear down unused IPv6 transport handle and create IPv4 handle on same fd */
	int ret = -1;
	if (sock->protocol == IPPROTO_TCP) {
		net_proto_tcp6_close (sock->fd);
		ret = net_proto_tcp_socket (pfd);
	} else if (sock->protocol == IPPROTO_UDP) {
		net_proto_udp6_close (sock->fd);
		ret = net_proto_udp_socket (pfd);
	}

	if (ret != 0)
		return -1;

	sock->v4mapped = 1;
	return 0;
}

/**
 *  글자로 된 주소를 수로 바꾸기
 *
 *  입력   : af (int) - 주소의 종류 (AF_INET, AF_INET6)
 *           src (const char*) - "192.168.0.1" 또는 "fe80::1"
 *  출력   : dst (void*) - 주소 (IPv4는 4바이트, IPv6는 16바이트)
 *  반환   : int - 1 성공, 0 잘못된 주소, -1 잘못된 인자
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_inet_addr() → inet_pton()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] NetTest() → inet_pton()
 *  호출하는 곳 : NetTest(), smb_open_connection(), http_get_once(), vnc_connect(), w32_inet_addr()
 *  호출하는 함수 : net_proto_ip_convert(), strcmp(), memcpy(), net_proto_ipv6_convert()
 */
int inet_pton (int af, const char *src, void *dst)
{
	if (!src || !dst)
		return -1;

	if (af == AF_INET) {
		net_ipv4 v4 = net_proto_ip_convert ((char *) src);
		if (v4 == 0 && strcmp (src, "0.0.0.0") != 0)
			return 0;
		memcpy (dst, &v4, sizeof (net_ipv4));
		return 1;
	} else if (af == AF_INET6) {
		net_ipv6 v6;
		if (!net_proto_ipv6_convert (v6, (char *) src))
			return 0;
		memcpy (dst, v6, sizeof (net_ipv6));
		return 1;
	}

	return -1;
}

/**
 *  수로 된 주소를 글자로 바꾸기
 *
 *  입력   : af (int) - 주소의 종류 (AF_INET, AF_INET6)
 *           src (const void*) - 주소
 *           size (socklen_t) - dst의 크기
 *  출력   : dst (char*) - 글자
 *  반환   : const char* - dst, 실패하면 0
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : memcpy(), net_proto_ip_convert2(), net_proto_ipv6_format()
 */
const char *inet_ntop (int af, const void *src, char *dst, socklen_t size)
{
	if (!src || !dst || size < 4)
		return 0;

	if (af == AF_INET) {
		if (size < 16)
			return 0;
		net_ipv4 v4;
		memcpy (&v4, src, sizeof (net_ipv4));
		net_proto_ip_convert2 (v4, dst);
		return dst;
	} else if (af == AF_INET6) {
		net_ipv6 v6;
		memcpy (v6, src, sizeof (net_ipv6));
		if (!net_proto_ipv6_format (v6, dst, (int) size))
			return 0;
		return dst;
	}

	return 0;
}

/**
 *  소켓 만들기
 *
 *  입력   : family (int) - 주소의 종류 (AF_INET = IPv4, AF_INET6 = IPv6, AF_UNIX = 같은 컴퓨터 안)
 *           type (int) - SOCK_STREAM = TCP, SOCK_DGRAM = UDP
 *           protocol (int) - 0이면 type에 맞게 정한다
 *  반환   : int - 소켓 번호, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_socket() → socket()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → socket()
 *  호출하는 곳 : SVR(), NetTest(), smb_open_connection(), connectServer(), connectServer2(), dhcp_config_if(), dns_query_server(), http_get_once() 외 2곳
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), errno_set(), memset(), fd_create(), net_proto_unix_socket(), net_proto_tcp_socket(), net_proto_udp_socket(), net_proto_tcp6_socket(), net_proto_udp6_socket() 외 4개
 */
int socket (int family, int type, int protocol)
{
	if (family == AF_UNSPEC)
		return -1;

	/* Standard POSIX: infer TCP/UDP when protocol == 0 */
	if (protocol == 0) {
		if (type == SOCK_STREAM)
			protocol = IPPROTO_TCP;
		else if (type == SOCK_DGRAM)
			protocol = IPPROTO_UDP;
	}

	socket_t *sock = (socket_t *) NEW (sizeof (socket_t));
	if (!sock) {
		errno_set (ENOMEM);
		return -1;
	}

	memset (sock, 0, sizeof (socket_t));
	sock->family = family;
	sock->type = type;
	sock->protocol = protocol;
	sock->v4mapped = 0;

	fd_t *fd = fd_create (FD_SOCK);
	if (!fd) {
		DEL (sock);
		return -1;
	}

	sock->fd = fd->id;

	int ret = -1;

	switch (sock->family) {
		case AF_UNIX:
			ret = net_proto_unix_socket (fd);
			break;
		case AF_INET:
			switch (sock->protocol) {
				case IPPROTO_TCP:
					ret = net_proto_tcp_socket (fd);
					break;
				case IPPROTO_UDP:
					ret = net_proto_udp_socket (fd);
					break;
			}
			break;
		case AF_INET6:
			switch (sock->protocol) {
				case IPPROTO_TCP:
					ret = net_proto_tcp6_socket (fd);
					break;
				case IPPROTO_UDP:
					ret = net_proto_udp6_socket (fd);
					break;
			}
			break;
		case AF_RS232:
			ret = ips_socket (fd);
			break;
	}

	if (ret != 0) {
		int bad_fd = sock->fd;
		DEL (sock);
		fd_delete (fd);
		printf ("socket () -> %d : ERROR\n", bad_fd);
		return -1;
	}

	socket_link (sock);

	return sock->fd;
}

/**
 *  서버 이름의 IP 주소 알아내기
 *
 *  기능   : 글자로 된 주소면 그대로 바꾸고, 이름이면 기억해 둔 것 → DNS 서버(IPv4, 그다음 IPv6) 차례로 찾는다
 *  입력   : hostname (char*) - 이름 또는 주소
 *  반환   : hostent* - 주소를 담은 구조체, 찾지 못하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_gethostbyname() → gethostbyname()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] HttpCmd() → HTTP_Get() → http_get_once() → gethostbyname()
 *  호출하는 곳 : smb_open_connection(), connectServer(), http_get_once(), vnc_connect(), w32_getaddrinfo(), w32_gethostbyname()
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), strcmp(), net_proto_ipv6_convert(), net_proto_ip_convert(), dns_cache_get(), dns_send_request(), memset(), memcpy()
 */
hostent *gethostbyname (char *hostname)
{
	if (!hostname || hostname[0] == '\0')
		return 0;

	if (strcmp (hostname, "localhost") == 0)
		hostname = "127.0.0.1";

	int has_colon = 0;
	for (unsigned i = 0; hostname[i] != '\0'; i++) {
		if (hostname[i] == ':') {
			has_colon = 1;
			break;
		}
	}

	net_ipv4 target4 = 0;
	net_ipv6 target6;
	int is_ipv6 = 0;

	if (has_colon) {
		/* Supports compressed IPv6 (fec0::2, ::1, fe80::1) and ::ffff:a.b.c.d */
		if (!net_proto_ipv6_convert (target6, hostname))
			return 0;
		is_ipv6 = 1;
	} else {
		/* Try literal IPv4 first */
		target4 = net_proto_ip_convert (hostname);
		if (target4 == 0 && strcmp (hostname, "0.0.0.0") != 0) {
			/* Resolve via DNS: try IPv4 A record, then IPv6 AAAA record */
			if (dns_cache_get (hostname, &target4, 4) != 1 &&
				dns_send_request (hostname, &target4, 4) != 1) {
				if (dns_cache_get (hostname, &target6, 16) != 1 &&
					dns_send_request (hostname, &target6, 16) != 1) {
					return 0;
				}
				is_ipv6 = 1;
			}
		}
	}

	hostent *host = (hostent *) NEW (sizeof (hostent));
	if (!host)
		return 0;

	memset (host, 0, sizeof (hostent));
	host->h_addrtype = is_ipv6 ? AF_INET6 : AF_INET;
	host->h_length = is_ipv6 ? 16 : 4;
	host->h_addr = (char *) NEW (host->h_length);
	if (!host->h_addr) {
		DEL (host);
		return 0;
	}

	if (is_ipv6)
		memcpy (host->h_addr, target6, 16);
	else
		memcpy (host->h_addr, &target4, 4);

	return host;
}

/**
 *  상대에 연결하기 (UDP는 상대 주소만 정한다)
 *
 *  입력   : fd (int) - 소켓 번호
 *           addr (sockaddr*) - 주소와 포트
 *           len (socklen_t) - 주소 구조체의 크기 (쓰지 않는다)
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect()
 *  호출하는 곳 : NetTest(), smb_open_connection(), connectServer(), connectServer2(), dhcp_config_if(), dns_query_server(), http_get_once(), vnc_connect(), w32_connect()
 *  호출하는 함수 : socket_getbyfd(), net_proto_unix_connect(), net_proto_tcp_connect(), net_proto_udp_connect(), net_proto_ipv6_is_v4mapped(), socket_enable_v4mapped(), memset(), net_proto_tcp6_connect(), net_proto_udp6_connect(), ips_connect()
 */
int connect (int fd, sockaddr *addr, socklen_t len)
{
	(void) len;
	socket_t *sock = socket_getbyfd (fd);
	if (!sock || !addr)
		return -1;

	switch (sock->family) {
		case AF_UNIX:
			return net_proto_unix_connect (fd, addr);
		case AF_INET:
			switch (sock->protocol) {
				case IPPROTO_TCP:
					return net_proto_tcp_connect (fd, (sockaddr_in *) addr);
				case IPPROTO_UDP:
					return net_proto_udp_connect (fd, (sockaddr_in *) addr);
			}
			break;
		case AF_INET6: {
			sockaddr_in6 *sa6 = (sockaddr_in6 *) addr;
			net_ipv4 mapped_v4 = 0;

			/* Dual-stack: handle IPv4-mapped IPv6 (::ffff:a.b.c.d) transparently */
			if (net_proto_ipv6_is_v4mapped (sa6->sin6_addr, &mapped_v4)) {
				if (socket_enable_v4mapped (sock) != 0)
					return -1;
				sockaddr_in sa4;
				memset (&sa4, 0, sizeof (sa4));
				sa4.sin_family = AF_INET;
				sa4.sin_port = sa6->sin6_port;
				sa4.sin_addr = mapped_v4;
				if (sock->protocol == IPPROTO_TCP)
					return net_proto_tcp_connect (fd, &sa4);
				if (sock->protocol == IPPROTO_UDP)
					return net_proto_udp_connect (fd, &sa4);
				return -1;
			}

			switch (sock->protocol) {
				case IPPROTO_TCP:
					return net_proto_tcp6_connect (fd, sa6);
				case IPPROTO_UDP:
					return net_proto_udp6_connect (fd, sa6);
			}
			break;
		}
		case AF_RS232:
			return ips_connect (fd, addr);
	}

	return -1;
}

/**
 *  자료 보내기
 *
 *  입력   : fd (int) - 소켓 번호
 *           msg (char*) - 자료를 담은 곳
 *           size (size_t) - 바이트 수
 *           flags (int) - 쓰지 않는다
 *  반환   : int - 보낸 바이트 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_send() → send()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → send()
 *  호출하는 곳 : sendto(), NetTest(), dk_net_write(), smb_call(), sendProtocol(), openCon(), dhcp_config_if(), dns_query_server() 외 5곳
 *  호출하는 함수 : socket_getbyfd(), net_proto_unix_send(), net_proto_tcp_send(), net_proto_udp_send(), net_proto_tcp6_send(), net_proto_udp6_send(), ips_send22()
 */
int send (int fd, char *msg, size_t size, int flags)
{
	(void) flags;
	socket_t *sock = socket_getbyfd (fd);
	if (!sock)
		return -1;

	int eff_family = (sock->family == AF_INET6 && sock->v4mapped) ? AF_INET : sock->family;

	switch (eff_family) {
		case AF_UNIX:
			return net_proto_unix_send (fd, msg, size);
		case AF_INET:
			switch (sock->protocol) {
				case IPPROTO_TCP:
					return net_proto_tcp_send (fd, msg, size);
				case IPPROTO_UDP:
					return net_proto_udp_send (fd, msg, size);
			}
			break;
		case AF_INET6:
			switch (sock->protocol) {
				case IPPROTO_TCP:
					return net_proto_tcp6_send (fd, msg, size);
				case IPPROTO_UDP:
					return net_proto_udp6_send (fd, msg, size);
			}
			break;
		case AF_RS232:
			return ips_send22 (fd, msg, size);
	}

	return -1;
}

/**
 *  상대를 정하여 보내기 (UDP). TCP면 send와 같다
 *
 *  입력   : fd (int) - 소켓 번호
 *           msg (char*) - 자료를 담은 곳
 *           size (size_t) - 바이트 수
 *           flags (int) - 쓰지 않는다
 *           to (sockaddr*) - 상대의 주소
 *           tolen (socklen_t) - 쓰지 않는다
 *  반환   : int - 보낸 바이트 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_sendto() → sendto()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] NetTest() → sendto()
 *  호출하는 곳 : NetTest(), w32_sendto()
 *  호출하는 함수 : socket_getbyfd(), send(), net_proto_udp_sendto(), net_proto_ipv6_is_v4mapped(), socket_enable_v4mapped(), memset(), net_proto_udp6_sendto()
 */
int sendto (int fd, char *msg, size_t size, int flags, sockaddr *to, socklen_t tolen)
{
	(void) flags;
	(void) tolen;
	socket_t *sock = socket_getbyfd (fd);
	if (!sock)
		return -1;

	if (sock->protocol == IPPROTO_TCP)
		return send (fd, msg, size, flags);

	if (sock->protocol == IPPROTO_UDP) {
		if (sock->family == AF_INET)
			return net_proto_udp_sendto (fd, msg, size, (sockaddr_in *) to);

		if (sock->family == AF_INET6) {
			sockaddr_in6 *sa6 = (sockaddr_in6 *) to;
			net_ipv4 mapped_v4 = 0;

			if (sa6 && net_proto_ipv6_is_v4mapped (sa6->sin6_addr, &mapped_v4)) {
				if (socket_enable_v4mapped (sock) != 0)
					return -1;
				sockaddr_in sa4;
				memset (&sa4, 0, sizeof (sa4));
				sa4.sin_family = AF_INET;
				sa4.sin_port = sa6->sin6_port;
				sa4.sin_addr = mapped_v4;
				return net_proto_udp_sendto (fd, msg, size, &sa4);
			}
			if (sock->v4mapped)
				return net_proto_udp_sendto (fd, msg, size, (sockaddr_in *) to);

			return net_proto_udp6_sendto (fd, msg, size, sa6);
		}
	}

	return -1;
}

/**
 *  소켓이 지금 할 수 있는 일
 *
 *  기능   : See net_proto_tcp_ready; -1: not known for this kind of socket
 *  입력   : fd (int) - 소켓 번호
 *  반환   : int - 비트를 합친 값(1 읽기, 2 끝남, 4 쓰기). 알 수 없는 종류의 소켓이면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WSAPoll() → sock_ready()
 *  호출하는 곳 : w32_WSAPoll()
 *  호출하는 함수 : socket_getbyfd(), net_proto_tcp_ready()
 */
int sock_ready (int fd)
{
	socket_t *sock = socket_getbyfd (fd);

	if (!sock)
		return 2;
	if (sock->protocol != IPPROTO_TCP || !(sock->family == AF_INET || (sock->family == AF_INET6 && sock->v4mapped)))
		return -1;
	return net_proto_tcp_ready (fd);
}

/**
 *  자료 받기
 *
 *  입력   : fd (int) - 소켓 번호
 *           size (size_t) - 바이트 수
 *           flags (int) - 쓰지 않는다
 *  출력   : msg (char*) - 받은 자료
 *  반환   : int - 바이트 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_recv() → recv()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → recv()
 *  호출하는 곳 : recvfrom(), SVR(), NetTest(), smb_receive(), recvProtocol(), downloadFile(), dhcp_config_if(), dns_query_server() 외 5곳
 *  호출하는 함수 : socket_getbyfd(), net_proto_unix_recv(), net_proto_tcp_recv(), net_proto_udp_recv(), net_proto_tcp6_recv(), net_proto_udp6_recv(), ips_recv()
 */
int recv (int fd, char *msg, size_t size, int flags)
{
	(void) flags;
	socket_t *sock = socket_getbyfd (fd);
	if (!sock)
		return -1;

	int eff_family = (sock->family == AF_INET6 && sock->v4mapped) ? AF_INET : sock->family;

	switch (eff_family) {
		case AF_UNIX:
			return net_proto_unix_recv (fd, msg, size);
		case AF_INET:
			switch (sock->protocol) {
				case IPPROTO_TCP:
					return net_proto_tcp_recv (fd, msg, size);
				case IPPROTO_UDP:
					return net_proto_udp_recv (fd, msg, size);
			}
			break;
		case AF_INET6:
			switch (sock->protocol) {
				case IPPROTO_TCP:
					return net_proto_tcp6_recv (fd, msg, size);
				case IPPROTO_UDP:
					return net_proto_udp6_recv (fd, msg, size);
			}
			break;
		case AF_RS232:
			return ips_recv (fd, msg, size);
	}

	return -1;
}

/**
 *  자료와 함께 보낸 쪽의 주소 받기 (UDP)
 *
 *  입력   : fd (int) - 소켓 번호
 *           size (size_t) - 바이트 수
 *           flags (int) - 쓰지 않는다
 *           fromlen (socklen_t) - 쓰지 않는다
 *  출력   : msg (char*) - 받은 자료
 *           from (sockaddr*) - 보낸 쪽의 주소
 *  반환   : int - 바이트 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_recvfrom() → recvfrom()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] NetTest() → recvfrom()
 *  호출하는 곳 : NetTest(), w32_recvfrom()
 *  호출하는 함수 : socket_getbyfd(), recv(), net_proto_udp_recvfrom(), memset(), net_proto_ipv6_make_v4mapped(), net_proto_udp6_recvfrom()
 */
int recvfrom (int fd, char *msg, size_t size, int flags, sockaddr *from, socklen_t fromlen)
{
	(void) flags;
	(void) fromlen;
	socket_t *sock = socket_getbyfd (fd);
	if (!sock)
		return -1;

	if (sock->protocol == IPPROTO_TCP)
		return recv (fd, msg, size, flags);

	if (sock->protocol == IPPROTO_UDP) {
		if (sock->family == AF_INET)
			return net_proto_udp_recvfrom (fd, msg, size, (sockaddr_in *) from);

		if (sock->family == AF_INET6) {
			if (sock->v4mapped) {
				sockaddr_in sa4;
				memset (&sa4, 0, sizeof (sa4));
				int r = net_proto_udp_recvfrom (fd, msg, size, &sa4);
				if (r >= 0 && from) {
					sockaddr_in6 *sa6 = (sockaddr_in6 *) from;
					memset (sa6, 0, sizeof (sockaddr_in6));
					sa6->sin6_family = AF_INET6;
					sa6->sin6_port = sa4.sin_port;
					net_proto_ipv6_make_v4mapped (sa4.sin_addr, sa6->sin6_addr);
				}
				return r;
			}
			return net_proto_udp6_recvfrom (fd, msg, size, (sockaddr_in6 *) from);
		}
	}

	return -1;
}

/**
 *  소켓에 우리 쪽 포트 정하기
 *
 *  입력   : fd (int) - 소켓 번호
 *           addr (sockaddr*) - 주소와 포트
 *           len (socklen_t) - 주소 구조체의 크기
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_bind() → bind()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] SVR() → bind()
 *  호출하는 곳 : SVR(), w32_bind()
 *  호출하는 함수 : socket_getbyfd(), net_proto_unix_bind(), net_proto_tcp_bind(), net_proto_udp_bind(), net_proto_ipv6_is_v4mapped(), socket_enable_v4mapped(), memset(), net_proto_tcp6_bind(), net_proto_udp6_bind(), ips_bind()
 */
int bind (int fd, sockaddr *addr, socklen_t len)
{
	socket_t *sock = socket_getbyfd (fd);
	if (!sock || !addr)
		return -1;

	switch (sock->family) {
		case AF_UNIX:
			return net_proto_unix_bind (fd, (sockaddr_in *) addr, len);
		case AF_INET:
			switch (sock->protocol) {
				case IPPROTO_TCP:
					return net_proto_tcp_bind (fd, (sockaddr_in *) addr);
				case IPPROTO_UDP:
					return net_proto_udp_bind (fd, (sockaddr_in *) addr, len);
			}
			break;
		case AF_INET6: {
			sockaddr_in6 *sa6 = (sockaddr_in6 *) addr;
			net_ipv4 mapped_v4 = 0;
			if (net_proto_ipv6_is_v4mapped (sa6->sin6_addr, &mapped_v4)) {
				if (socket_enable_v4mapped (sock) != 0)
					return -1;
				sockaddr_in sa4;
				memset (&sa4, 0, sizeof (sa4));
				sa4.sin_family = AF_INET;
				sa4.sin_port = sa6->sin6_port;
				sa4.sin_addr = mapped_v4;
				if (sock->protocol == IPPROTO_TCP)
					return net_proto_tcp_bind (fd, &sa4);
				if (sock->protocol == IPPROTO_UDP)
					return net_proto_udp_bind (fd, &sa4, sizeof (sa4));
				return -1;
			}
			switch (sock->protocol) {
				case IPPROTO_TCP:
					return net_proto_tcp6_bind (fd, sa6, len);
				case IPPROTO_UDP:
					return net_proto_udp6_bind (fd, sa6, len);
			}
			break;
		}
		case AF_RS232:
			return ips_bind (fd, addr);
	}

	return -1;
}

/**
 *  연결을 기다리기 시작하기
 *
 *  입력   : fd (int) - 소켓 번호
 *           backlog (int) - 기다릴 수 있는 연결의 수 (쓰지 않는다)
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_listen() → listen()
 *  호출하는 곳 : w32_listen()
 *  호출하는 함수 : socket_getbyfd(), net_proto_unix_listen(), net_proto_tcp_listen(), net_proto_tcp6_listen(), ips_listen()
 */
int listen (int fd, int backlog)
{
	socket_t *sock = socket_getbyfd (fd);
	if (!sock)
		return -1;

	int eff_family = (sock->family == AF_INET6 && sock->v4mapped) ? AF_INET : sock->family;

	switch (eff_family) {
		case AF_UNIX:
			return net_proto_unix_listen (fd, backlog);
		case AF_INET:
			return net_proto_tcp_listen (fd, backlog);
		case AF_INET6:
			return net_proto_tcp6_listen (fd, backlog);
		case AF_RS232:
			return ips_listen (fd, backlog);
	}

	return -1;
}

/**
 *  들어온 연결 하나 받기
 *
 *  입력   : fd (int) - 소켓 번호
 *           addrlen (socklen_t*) - 주소 구조체의 크기 (쓰지 않거나 채워 준다)
 *  출력   : addr (sockaddr*) - 상대의 주소
 *  반환   : int - 새 소켓 번호, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_accept() → accept()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] SVR() → accept()
 *  호출하는 곳 : SVR(), w32_accept()
 *  호출하는 함수 : AllocateMemory(), socket_getbyfd(), net_proto_unix_accept(), net_proto_tcp_accept(), net_proto_tcp6_accept(), ips_accept(), memset(), socket_link()
 */
int accept (int fd, sockaddr *addr, socklen_t *addrlen)
{
	socket_t *servsock = socket_getbyfd (fd);
	if (!servsock)
		return -1;

	int client = -1;
	int eff_family = (servsock->family == AF_INET6 && servsock->v4mapped) ? AF_INET : servsock->family;

	switch (eff_family) {
		case AF_UNIX:
			client = net_proto_unix_accept (fd, (sockaddr_in *) addr, addrlen);
			break;
		case AF_INET:
			client = net_proto_tcp_accept (fd, (sockaddr_in *) addr, addrlen);
			break;
		case AF_INET6:
			client = net_proto_tcp6_accept (fd, (sockaddr_in6 *) addr, addrlen);
			break;
		case AF_RS232:
			client = ips_accept (fd, addr, addrlen);
			break;
	}

	if (client <= 0)
		return client;

	socket_t *sock = (socket_t *) NEW (sizeof (socket_t));
	if (!sock)
		return -1;

	memset (sock, 0, sizeof (socket_t));
	sock->fd = client;
	sock->family = servsock->family;
	sock->type = servsock->type;
	sock->protocol = servsock->protocol;
	sock->v4mapped = servsock->v4mapped;

	socket_link (sock);

	return client;
}

/**
 *  소켓 닫기
 *
 *  입력   : fd (int) - 소켓 번호
 *  반환   : int - 0 이상 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_closesocket() → sclose()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → sclose()
 *  호출하는 곳 : NetTest(), smb_drop(), list(), get(), quit(), dhcp_config_if(), dns_query_server(), http_get_once() 외 5곳
 *  호출하는 함수 : FreeMemory(), socket_getbyfd(), Lock(), Unlock(), net_proto_unix_close(), net_proto_tcp_close(), net_proto_udp_close(), net_proto_tcp6_close(), net_proto_udp6_close(), ips_close() 외 2개
 */
int sclose (int fd)
{
	socket_t *sock = socket_getbyfd (fd);
	if (!sock)
		return -1;

	int family = (sock->family == AF_INET6 && sock->v4mapped) ? AF_INET : sock->family;
	int protocol = sock->protocol;

	/* Unlink and free socket_t */
	Lock (&mutex_socket);
	sock->next->prev = sock->prev;
	sock->prev->next = sock->next;
	Unlock (&mutex_socket);
	DEL (sock);

	int ret = -1;
	switch (family) {
		case AF_UNIX:
			ret = net_proto_unix_close (fd);
			break;
		case AF_INET:
			switch (protocol) {
				case IPPROTO_TCP:
					ret = net_proto_tcp_close (fd);
					break;
				case IPPROTO_UDP:
					ret = net_proto_udp_close (fd);
					break;
			}
			break;
		case AF_INET6:
			switch (protocol) {
				case IPPROTO_TCP:
					ret = net_proto_tcp6_close (fd);
					break;
				case IPPROTO_UDP:
					ret = net_proto_udp6_close (fd);
					break;
			}
			break;
		case AF_RS232:
			ret = ips_close (fd);
			break;
	}

	/* Properly release fd_t without leaking or double-freeing */
	fd_t *pfd = fd_get (fd);
	if (pfd)
		fd_delete (pfd);

	return ret;
}

/**
 *  소켓의 표시(기다리지 않기 등) 읽거나 바꾸기
 *
 *  입력   : fd (int) - 소켓 번호
 *           cmd (int) - 명령 (F_GETFL = 표시 읽기, F_SETFL = 표시 바꾸기)
 *           arg (long) - 새 표시 (O_NONBLOCK 등)
 *  반환   : int - 표시 또는 0, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ioctlsocket() → sfcntl()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] HttpCmd() → HTTP_Get() → http_get_once() → sfcntl()
 *  호출하는 곳 : fcntl(), http_get_once(), vnc_connect(), w32_ioctlsocket()
 *  호출하는 함수 : socket_getbyfd(), net_proto_unix_fcntl(), net_proto_tcp_fcntl(), net_proto_udp_fcntl(), net_proto_tcp6_fcntl(), net_proto_udp6_fcntl(), ips_fcntl()
 */
int sfcntl (int fd, int cmd, long arg)
{
	socket_t *sock = socket_getbyfd (fd);
	if (!sock)
		return -1;

	int eff_family = (sock->family == AF_INET6 && sock->v4mapped) ? AF_INET : sock->family;

	switch (eff_family) {
		case AF_UNIX:
			return net_proto_unix_fcntl (fd, cmd, arg);
		case AF_INET:
			switch (sock->protocol) {
				case IPPROTO_TCP:
					return net_proto_tcp_fcntl (fd, cmd, arg);
				case IPPROTO_UDP:
					return net_proto_udp_fcntl (fd, cmd, arg);
			}
			break;
		case AF_INET6:
			switch (sock->protocol) {
				case IPPROTO_TCP:
					return net_proto_tcp6_fcntl (fd, cmd, arg);
				case IPPROTO_UDP:
					return net_proto_udp6_fcntl (fd, cmd, arg);
			}
			break;
		case AF_RS232:
			return ips_fcntl (fd);
	}

	return -1;
}

/**
 *  소켓을 읽거나 쓸 수 있는지 확인
 *
 *  입력   : readfd (int) - 읽을 수 있는지 볼 소켓, 없으면 0
 *           writefd (int) - 쓸 수 있는지 볼 소켓, 없으면 0
 *           exceptfd (int) - 예외를 볼 소켓, 없으면 0
 *  반환   : int - 1 할 수 있음, 0 아직, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JgSockReady() → sselect()
 *  호출하는 곳 : w32_JgSockReady()
 *  호출하는 함수 : socket_getbyfd(), net_proto_tcp_select(), net_proto_udp_select(), net_proto_tcp6_select(), net_proto_udp6_select()
 */
int sselect (int readfd, int writefd, int exceptfd)
{
	int fd = readfd ? readfd : (writefd ? writefd : exceptfd);
	socket_t *sock = socket_getbyfd (fd);
	if (!sock)
		return -1;

	int eff_family = (sock->family == AF_INET6 && sock->v4mapped) ? AF_INET : sock->family;

	switch (eff_family) {
		case AF_INET:
			switch (sock->protocol) {
				case IPPROTO_TCP:
					return net_proto_tcp_select (readfd, writefd, exceptfd);
				case IPPROTO_UDP:
					return net_proto_udp_select (readfd, writefd, exceptfd);
			}
			break;
		case AF_INET6:
			switch (sock->protocol) {
				case IPPROTO_TCP:
					return net_proto_tcp6_select (readfd, writefd, exceptfd);
				case IPPROTO_UDP:
					return net_proto_udp6_select (readfd, writefd, exceptfd);
			}
			break;
	}

	return -1;
}

/**
 *  소켓 목록 준비
 *
 *  입력   : 없음
 *  반환   : unsigned int - 1
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_socket()
 *  호출하는 곳 : InitNetwork()
 *  호출하는 함수 : InitializeMutex()
 */
unsigned int init_socket ()
{
	socket_list.next = &socket_list;
	socket_list.prev = &socket_list;
	InitializeMutex (&mutex_socket);
	return 1;
}
