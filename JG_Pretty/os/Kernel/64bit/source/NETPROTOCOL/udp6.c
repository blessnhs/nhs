/**
 *  파일 : NETPROTOCOL/udp6.c
 *
 *  전체 기능 : UDP (IPv6): IPv6 주소로 묶음 하나씩 주고받기. 구조는 udp.c와 같다
 *
 *  이 파일을 쓰는 곳 : NETPROTOCOL/socket.c, NETPROTOCOL/ipv6.c, NETPROTOCOL/tun6.c, NETPROTOCOL/packet.c
 */
#include "eth.h"
#include "net.h"
#include "if.h"
#include "packet.h"
#include "ip.h"
#include "ndp.h"
#include "udp.h"
#include "tun.h"
#include "arp.h"
#include "checksum.h"
#include "socket.h"
#include "../Synchronization.h"
#include "../Errno.h"
#include "fd.h"
#include "file.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Task.h"

extern netif_t netif_list;

proto_udp6_conn_t proto_udp6_conn_list;
static MUTEX mutex_udp6;
static int mutex_udp6_init = 0;

/* Prototypes */
proto_udp6_conn_t *net_proto_udp6_conn_check (net_ipv6 ip_dest, net_port port_dest, net_ipv6 ip_src, net_port port_src, unsigned char *ret);
int net_proto_udp6_conn_add (fd_t *fd);
int net_proto_udp6_conn_set (proto_udp6_conn_t *conn, netif_t *eth, net_port port_source, net_ipv6 ip_dest, net_port port_dest);
int net_proto_udp6_read_cache (proto_udp6_conn_t *conn, char *data, unsigned len);
int net_proto_udp6_write (proto_udp6_conn_t *conn, char *data, unsigned len);
unsigned net_proto_udp6_conn_del (proto_udp6_conn_t *conn);
proto_udp6_conn_t *net_proto_udp6_conn_find (int fd);

/**
 *  잠금을 아직 만들지 않았으면 만들기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → init_net_proto_udp6() → udp6_ensure_lock()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_recvfrom() → recvfrom() → net_proto_udp6_recvfrom() → udp6_ensure_lock()
 *  호출하는 곳 : net_proto_udp6_recvfrom(), net_proto_udp6_read_cache(), net_proto_udp6_conn_del(), init_net_proto_udp6()
 *  호출하는 함수 : InitializeMutex()
 */
static void udp6_ensure_lock (void)
{
	if (!mutex_udp6_init) {
		InitializeMutex (&mutex_udp6);
		mutex_udp6_init = 1;
	}
}

/**
 *  소켓에 UDP(IPv6) 연결 만들기
 *
 *  입력   : fd (fd_t*) - 소켓의 번호표
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_socket() → socket() → net_proto_udp6_socket()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → socket() → net_proto_udp6_socket()
 *  호출하는 곳 : socket()
 *  호출하는 함수 : net_proto_udp6_conn_add()
 */
int net_proto_udp6_socket (fd_t *fd)
{
	return net_proto_udp6_conn_add (fd);
}

/**
 *  상대의 주소 정하기
 *
 *  입력   : fd (int) - 소켓 번호
 *           addr (sockaddr_in6*) - 주소와 포트
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_udp6_connect()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_udp6_connect()
 *  호출하는 곳 : connect()
 *  호출하는 함수 : net_proto_udp6_conn_find(), netif_findbyname(), netif_port_get(), net_proto_udp6_conn_set()
 */
int net_proto_udp6_connect (int fd, sockaddr_in6 *addr)
{
	if (!addr)
		return -1;

	proto_udp6_conn_t *conn = net_proto_udp6_conn_find (fd);
	if (!conn)
		return -1;

	netif_t *netif = netif_findbyname ("eth0");
	if (!netif)
		return -1;

	net_port sport = conn->port_source ? conn->port_source : swap16 (netif_port_get ());
	net_proto_udp6_conn_set (conn, netif, sport, addr->sin6_addr, addr->sin6_port);
	return 0;
}

/**
 *  정해 둔 상대에게 보내기
 *
 *  입력   : fd (int) - 소켓 번호
 *           msg (char*) - 자료를 담은 곳
 *           size (unsigned) - 바이트 수
 *  반환   : int - 보낸 바이트 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_send() → send() → net_proto_udp6_send()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → send() → net_proto_udp6_send()
 *  호출하는 곳 : send()
 *  호출하는 함수 : net_proto_udp6_conn_find(), netif_findbyname(), netif_port_get(), net_proto_udp6_write()
 */
int net_proto_udp6_send (int fd, char *msg, unsigned size)
{
	proto_udp6_conn_t *conn = net_proto_udp6_conn_find (fd);
	if (!conn || !msg || size == 0)
		return -1;

	if (!conn->netif)
		conn->netif = netif_findbyname ("eth0");
	if (!conn->netif)
		return -1;

	if (!conn->port_source)
		conn->port_source = swap16 (netif_port_get ());

	int ret = net_proto_udp6_write (conn, msg, size);
	return ret > 0 ? (int) size : -1;
}

/**
 *  상대를 정하여 보내기
 *
 *  입력   : fd (int) - 소켓 번호
 *           msg (char*) - 자료를 담은 곳
 *           size (unsigned) - 바이트 수
 *           to (sockaddr_in6*) - 상대의 주소, NULL이면 정해 둔 상대
 *  반환   : int - 보낸 바이트 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_sendto() → sendto() → net_proto_udp6_sendto()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] NetTest() → sendto() → net_proto_udp6_sendto()
 *  호출하는 곳 : sendto()
 *  호출하는 함수 : net_proto_udp6_conn_find(), netif_findbyname(), netif_port_get(), memcpy(), net_proto_ipv6_select_src(), net_proto_udp6_write()
 */
int net_proto_udp6_sendto (int fd, char *msg, unsigned size, sockaddr_in6 *to)
{
	proto_udp6_conn_t *conn = net_proto_udp6_conn_find (fd);
	if (!conn || !msg || size == 0)
		return -1;

	if (!conn->netif) {
		conn->netif = netif_findbyname ("eth0");
		if (!conn->netif)
			return -1;
	}

	if (!conn->port_source)
		conn->port_source = swap16 (netif_port_get ());

	if (to) {
		memcpy (conn->ip_dest, to->sin6_addr, sizeof (net_ipv6));
		conn->port_dest = to->sin6_port;
		net_proto_ipv6_select_src (conn->netif, conn->ip_dest, conn->ip_source);
	}

	int ret = net_proto_udp6_write (conn, msg, size);
	return ret > 0 ? (int) size : -1;
}

/**
 *  묶음 하나 받기
 *
 *  입력   : fd (int) - 소켓 번호
 *           size (unsigned) - 바이트 수
 *  출력   : msg (char*) - 받은 자료
 *  반환   : int - 바이트 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_recv() → recv() → net_proto_udp6_recv()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → recv() → net_proto_udp6_recv()
 *  호출하는 곳 : recv()
 *  호출하는 함수 : net_proto_udp6_recvfrom()
 */
int net_proto_udp6_recv (int fd, char *msg, unsigned size)
{
	return net_proto_udp6_recvfrom (fd, msg, size, 0);
}

/**
 *  묶음 하나와 보낸 쪽의 주소 받기 (최대 3초 기다린다)
 *
 *  입력   : fd (int) - 소켓 번호
 *           size (unsigned) - 바이트 수
 *  출력   : msg (char*) - 받은 자료
 *           from (sockaddr_in6*) - 보낸 쪽의 주소, NULL이면 받지 않는다
 *  반환   : int - 바이트 수. 시간이 지나면 -1, 기다리지 않는 소켓에 온 것이 없으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_recvfrom() → recvfrom() → net_proto_udp6_recvfrom()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] NetTest() → recvfrom() → net_proto_udp6_recvfrom()
 *  호출하는 곳 : net_proto_udp6_recv(), recvfrom()
 *  호출하는 함수 : FreeMemory(), net_proto_udp6_conn_find(), GetTickCount(), Sleep(), udp6_ensure_lock(), Lock(), memcpy(), memset(), Unlock()
 */
int net_proto_udp6_recvfrom (int fd, char *msg, unsigned size, sockaddr_in6 *from)
{
	proto_udp6_conn_t *conn = net_proto_udp6_conn_find (fd);
	if (!conn || !msg || size == 0)
		return -1;

	// [비트] 기다리는 소켓이면 자료가 올 때까지 쉰다
	if (!(conn->flags & O_NONBLOCK)) {
		unsigned long stime = GetTickCount ();
		while (!conn->len) {
			if ((GetTickCount () - stime) > 3000)
				return -1;
			Sleep (1);
		}
	} else {
		if (!conn->len)
			return 0;
	}

	udp6_ensure_lock ();
	Lock (&mutex_udp6);

	unsigned copy_len = conn->len;
	if (copy_len > size)
		copy_len = size;

	if (conn->data && copy_len > 0)
		memcpy (msg, conn->data, copy_len);

	if (from) {
		memset (from, 0, sizeof (sockaddr_in6));
		from->sin6_family = AF_INET6;
		memcpy (from->sin6_addr, conn->last_peer_ip, sizeof (net_ipv6));
		from->sin6_port = conn->last_peer_port;
	}

	if (conn->data) {
		DEL (conn->data);
		conn->data = 0;
	}
	conn->len = 0;

	Unlock (&mutex_udp6);
	return (int) copy_len;
}

/**
 *  소켓 닫기
 *
 *  입력   : fd (int) - 소켓 번호
 *  반환   : int - 0 성공, -1 그런 소켓이 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_closesocket() → sclose() → net_proto_udp6_close()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → sclose() → net_proto_udp6_close()
 *  호출하는 곳 : socket_enable_v4mapped(), sclose()
 *  호출하는 함수 : net_proto_udp6_conn_find(), net_proto_udp6_conn_del()
 */
int net_proto_udp6_close (int fd)
{
	proto_udp6_conn_t *conn = net_proto_udp6_conn_find (fd);
	if (!conn)
		return -1;

	net_proto_udp6_conn_del (conn);
	return 0;
}

/**
 *  소켓의 표시 읽거나 바꾸기
 *
 *  입력   : fd (int) - 소켓 번호
 *           cmd (int) - 명령 (F_GETFL = 표시 읽기, F_SETFL = 표시 바꾸기)
 *           arg (long) - 새 표시 (O_NONBLOCK 등)
 *  반환   : int - 표시 또는 0, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ioctlsocket() → sfcntl() → net_proto_udp6_fcntl()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] HttpCmd() → HTTP_Get() → http_get_once() → sfcntl() → net_proto_udp6_fcntl()
 *  호출하는 곳 : sfcntl()
 *  호출하는 함수 : net_proto_udp6_conn_find()
 */
int net_proto_udp6_fcntl (int fd, int cmd, long arg)
{
	proto_udp6_conn_t *conn = net_proto_udp6_conn_find (fd);
	if (!conn)
		return -1;

	switch (cmd) {
		case F_GETFL:
			return conn->flags;
		case F_SETFL:
			conn->flags = (unsigned short) arg;
			return 0;
	}
	return -1;
}

/**
 *  소켓에 우리 쪽 포트 정하기
 *
 *  입력   : fd (int) - 소켓 번호
 *           addr (sockaddr_in6*) - 주소와 포트
 *           len (socklen_t) - 주소 구조체의 크기 (쓰지 않는다)
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_bind() → bind() → net_proto_udp6_bind()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] SVR() → bind() → net_proto_udp6_bind()
 *  호출하는 곳 : bind()
 *  호출하는 함수 : net_proto_udp6_conn_find(), netif_findbyname(), memset(), net_proto_udp6_conn_set(), net_proto_ipv6_is_unspecified(), memcpy()
 */
int net_proto_udp6_bind (int fd, sockaddr_in6 *addr, socklen_t len)
{
	(void) len;
	if (!addr)
		return -1;

	proto_udp6_conn_t *conn = net_proto_udp6_conn_find (fd);
	if (!conn)
		return -1;

	netif_t *netif = netif_findbyname ("eth0");
	if (!netif)
		return -1;

	net_ipv6 zero_ip;
	memset (zero_ip, 0, sizeof (net_ipv6));
	net_proto_udp6_conn_set (conn, netif, addr->sin6_port, zero_ip, 0);
	if (!net_proto_ipv6_is_unspecified (addr->sin6_addr))
		memcpy (conn->ip_source, addr->sin6_addr, sizeof (net_ipv6));
	else
		memset (conn->ip_source, 0, sizeof (net_ipv6));
	conn->bind = 1;
	return 0;
}

/**
 *  읽을 묶음이 있는지 확인
 *
 *  입력   : readfd (int) - 읽을 수 있는지 볼 소켓, 없으면 0
 *           writefd (int) - 쓸 수 있는지 볼 소켓, 없으면 0
 *           exceptfd (int) - 예외를 볼 소켓, 없으면 0
 *  반환   : int - 1 있음, 0 없음, -1 그런 소켓이 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JgSockReady() → sselect() → net_proto_udp6_select()
 *  호출하는 곳 : sselect()
 *  호출하는 함수 : net_proto_udp6_conn_find()
 */
int net_proto_udp6_select (int readfd, int writefd, int exceptfd)
{
	int fd = readfd ? readfd : (writefd ? writefd : exceptfd);
	proto_udp6_conn_t *conn = net_proto_udp6_conn_find (fd);
	if (!conn)
		return -1;

	if (conn->state == PROTO_UDP_CONN_STATE_NEW) {
		conn->state = 0;
		return 1;
	}
	if (conn->len > 0)
		return 1;

	return 0;
}

/**
 *  받은 UDP 묶음을 주인 소켓에 넘기기
 *
 *  기능   : Handler for received UDPv6 datagrams
 *  입력   : packet (packet_t*) - 이더넷 머리 (보낸 쪽과 받는 쪽의 하드웨어 주소)
 *           ip (proto_ipv6_t*) - IPv6 머리
 *           buf (char*) - UDP 머리와 자료
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 1 처리함, 0 잘못된 묶음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_packet_handler() → net_proto_ipv6_handler() → net_proto_udp6_handler()
 *  호출하는 곳 : net_proto_ipv6_handler(), net_proto_tun6_handler()
 *  호출하는 함수 : htons(), net_proto_ipv6_network(), net_proto_ipv6_is_unspecified(), ndp_cache_add(), net_proto_udp6_conn_check(), memcpy(), net_proto_udp6_read_cache()
 */
unsigned net_proto_udp6_handler (packet_t *packet, proto_ipv6_t *ip, char *buf, unsigned len)
{
	if (!packet || !ip || !buf || len < sizeof (proto_udp_t))
		return 0;

	/* Passively learn on-link sender MAC */
	if (!net_proto_ipv6_network (ip->ip_source) && !net_proto_ipv6_is_unspecified (ip->ip_source))
		ndp_cache_add (packet->mac_source, ip->ip_source);

	proto_udp_t *udp = (proto_udp_t *) buf;
	unsigned short ulen = ntohs (udp->len);
	if (ulen < sizeof (proto_udp_t) || ulen > len)
		return 0;

	unsigned char ret = 0;
	proto_udp6_conn_t *conn = net_proto_udp6_conn_check (ip->ip_dest, udp->port_dest,
		ip->ip_source, udp->port_source, &ret);

	if (!conn || ret == 0)
		return 1;

	memcpy (conn->last_peer_ip, ip->ip_source, sizeof (net_ipv6));
	conn->last_peer_port = udp->port_source;

	if (ret == 1) {
		memcpy (conn->ip_dest, ip->ip_source, sizeof (net_ipv6));
		conn->port_dest = udp->port_source;
	}

	unsigned payload_len = ulen - sizeof (proto_udp_t);
	if (payload_len == 0)
		return 1;

	int r = net_proto_udp6_read_cache (conn, buf + sizeof (proto_udp_t), payload_len);
	return (r > 0) ? 1 : 0;
}

/**
 *  받은 묶음을 소켓에 넣어 두기 (앞의 것은 버린다)
 *
 *  입력   : conn (proto_udp6_conn_t*) - 연결
 *           data (char*) - 자료
 *           len (unsigned) - 바이트 수
 *  반환   : int - 바이트 수, 실패하면 -1
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_packet_handler() → net_proto_ipv6_handler() → net_proto_udp6_handler() → net_proto_udp6_read_cache()
 *  호출하는 곳 : net_proto_udp6_handler()
 *  호출하는 함수 : FreeMemory(), AllocateMemory(), udp6_ensure_lock(), Lock(), Unlock(), memcpy()
 */
int net_proto_udp6_read_cache (proto_udp6_conn_t *conn, char *data, unsigned len)
{
	if (!data || !conn || !len)
		return 0;

	udp6_ensure_lock ();
	Lock (&mutex_udp6);

	if (conn->data) {
		DEL (conn->data);
		conn->data = 0;
		conn->len = 0;
	}

	conn->data = (char *) NEW (len + 1);
	if (!conn->data) {
		Unlock (&mutex_udp6);
		return -1;
	}

	memcpy (conn->data, data, len);
	conn->data[len] = '\0';
	conn->len = len;

	Unlock (&mutex_udp6);
	return (int) len;
}

/**
 *  UDP와 IPv6 머리를 붙여 보내기
 *
 *  기능   : 상대의 하드웨어 주소를 모르면 물어보고 최대 0.4초 기다린다
 *  입력   : conn (proto_udp6_conn_t*) - 연결
 *           data (char*) - 자료
 *           len (unsigned) - 바이트 수
 *  반환   : int - 보낸 바이트 수, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_send() → send() → net_proto_udp6_send() → net_proto_udp6_write()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → send() → net_proto_udp6_send() → net_proto_udp6_write()
 *  호출하는 곳 : net_proto_udp6_send(), net_proto_udp6_sendto()
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), netif_findbyname(), tun6_addr_get(), ndp_cache_get(), ndp_send_nbrequest(), Sleep(), arp_cache_get(), arp_send_request(), memset() 외 5개
 */
int net_proto_udp6_write (proto_udp6_conn_t *conn, char *data, unsigned len)
{
	if (!conn || !len || !data)
		return 0;

	if (!conn->netif)
		conn->netif = netif_findbyname ("eth0");
	if (!conn->netif || !conn->netif->dev)
		return 0;

	unsigned total_udp = sizeof (proto_udp_t) + len;
	if (total_udp > NET_PACKET_MTU - sizeof (proto_ipv6_t))
		return 0;

	mac_addr_t mac_dest;
	if (!tun6_addr_get ()) {
		unsigned get = ndp_cache_get (conn->ip_dest, &mac_dest);
		if (!get) {
			ndp_send_nbrequest (conn->netif, conn->ip_dest);

			for (unsigned i = 0; i < 40; i++) {
				get = ndp_cache_get (conn->ip_dest, &mac_dest);
				if (get)
					break;
				if (i == 20)
					ndp_send_nbrequest (conn->netif, conn->ip_dest);
				Sleep (10);
			}
			if (!get)
				return 0;
		}
	} else {
		net_ipv4 tunnel = tun6_addr_get ();
		unsigned get = arp_cache_get (tunnel, &mac_dest);
		if (!get) {
			arp_send_request (conn->netif, tunnel);
			for (unsigned i = 0; i < 40; i++) {
				get = arp_cache_get (tunnel, &mac_dest);
				if (get)
					break;
				Sleep (10);
			}
			if (!get)
				return 0;
		}
	}

	packet_t packet;
	memset (&packet, 0, sizeof (packet_t));
	memcpy (&packet.mac_source, conn->netif->dev->dev_addr, 6);
	memcpy (&packet.mac_dest, mac_dest, 6);
	packet.type = NET_PACKET_TYPE_IPV6;

	proto_ipv6_t ip;
	memset (&ip, 0, sizeof (proto_ipv6_t));
	ip.ver = 0x60;
	ip.tclass = 0;
	ip.flabel = 0;
	/* RFC 2460: IPv6 payload length & UDP length MUST include the 8-byte UDP header! */
	ip.pl_len = swap16 ((unsigned short) total_udp);
	ip.nhead = NET_PROTO_IP_TYPE_UDP6;
	ip.hop = 64;

	net_ipv6 src_ip;
	net_proto_ipv6_select_src (conn->netif, conn->ip_dest, src_ip);
	memcpy (conn->ip_source, src_ip, sizeof (net_ipv6));
	memcpy (ip.ip_source, src_ip, sizeof (net_ipv6));
	memcpy (ip.ip_dest, conn->ip_dest, sizeof (net_ipv6));

	char *buf_udp = (char *) NEW (total_udp);
	if (!buf_udp)
		return 0;

	proto_udp_t *udp = (proto_udp_t *) buf_udp;
	udp->port_source = conn->port_source;
	udp->port_dest = conn->port_dest;
	udp->len = swap16 ((unsigned short) total_udp);
	udp->checksum = 0;

	memcpy (buf_udp + sizeof (proto_udp_t), data, len);

	udp->checksum = checksum16_ipv6 (ip.ip_source, ip.ip_dest, buf_udp,
		(int) total_udp, NET_PROTO_IP_TYPE_UDP6);

	unsigned ret;
	if (!tun6_addr_get ())
		ret = net_proto_ipv6_send (conn->netif, &packet, &ip, buf_udp, total_udp);
	else
		ret = net_proto_tun6_send (conn->netif, &packet, &ip, buf_udp, total_udp);

	DEL (buf_udp);
	return (int) ret;
}

/**
 *  UDP 연결을 하나 만들어 목록에 넣기
 *
 *  입력   : fd (fd_t*) - 소켓의 번호표
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_socket() → socket() → net_proto_udp6_socket() → net_proto_udp6_conn_add()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → socket() → net_proto_udp6_socket() → net_proto_udp6_conn_add()
 *  호출하는 곳 : net_proto_udp6_socket()
 *  호출하는 함수 : AllocateMemory(), errno_set(), memset()
 */
int net_proto_udp6_conn_add (fd_t *fd)
{
	if (!fd)
		return -1;

	proto_udp6_conn_t *conn = (proto_udp6_conn_t *) NEW (sizeof (proto_udp6_conn_t));
	if (!conn) {
		errno_set (ENOMEM);
		return -1;
	}

	memset (conn, 0, sizeof (proto_udp6_conn_t));
	conn->fd = (unsigned short) fd->id;

	conn->next = &proto_udp6_conn_list;
	conn->prev = proto_udp6_conn_list.prev;
	conn->prev->next = conn;
	conn->next->prev = conn;

	return 0;
}

/**
 *  연결의 양쪽 주소 정하기
 *
 *  입력   : conn (proto_udp6_conn_t*) - 연결
 *           eth (netif_t*) - 네트워크 장치
 *           port_source (net_port) - 보내는 쪽의 포트
 *           ip_dest (net_ipv6) - 받는 쪽의 IP 주소
 *           port_dest (net_port) - 받는 쪽의 포트
 *  반환   : int - 1 성공, 0 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_udp6_connect() → net_proto_udp6_conn_set()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_udp6_connect() → net_proto_udp6_conn_set()
 *  호출하는 곳 : net_proto_udp6_connect(), net_proto_udp6_bind()
 *  호출하는 함수 : FreeMemory(), memcpy(), memset(), net_proto_ipv6_select_src()
 */
int net_proto_udp6_conn_set (proto_udp6_conn_t *conn, netif_t *eth, net_port port_source, net_ipv6 ip_dest, net_port port_dest)
{
	if (!conn || !eth)
		return 0;

	if (ip_dest)
		memcpy (conn->ip_dest, (void *) ip_dest, sizeof (net_ipv6));
	else
		memset (conn->ip_dest, 0, sizeof (net_ipv6));

	net_proto_ipv6_select_src (eth, conn->ip_dest, conn->ip_source);

	conn->port_source = port_source;
	conn->port_dest = port_dest;
	conn->netif = eth;
	conn->bind = 0;
	conn->state = 0;

	if (conn->data) {
		DEL (conn->data);
		conn->data = 0;
	}
	conn->len = 0;
	return 1;
}

/**
 *  연결을 목록에서 빼고 지우기
 *
 *  입력   : conn (proto_udp6_conn_t*) - 연결
 *  반환   : unsigned - 1 성공, 0 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_closesocket() → sclose() → net_proto_udp6_close() → net_proto_udp6_conn_del()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → sclose() → net_proto_udp6_close() → net_proto_udp6_conn_del()
 *  호출하는 곳 : net_proto_udp6_close()
 *  호출하는 함수 : FreeMemory(), udp6_ensure_lock(), Lock(), Unlock()
 */
unsigned net_proto_udp6_conn_del (proto_udp6_conn_t *conn)
{
	if (!conn)
		return 0;

	udp6_ensure_lock ();
	Lock (&mutex_udp6);

	if (conn->data) {
		DEL (conn->data);
		conn->data = 0;
	}
	conn->len = 0;

	conn->next->prev = conn->prev;
	conn->prev->next = conn->next;

	Unlock (&mutex_udp6);

	DEL (conn);
	return 1;
}

/**
 *  받은 묶음의 주인 소켓 찾기
 *
 *  입력   : ip_dest (net_ipv6) - 받는 쪽의 IP 주소
 *           port_dest (net_port) - 받는 쪽의 포트
 *           ip_src (net_ipv6) - 보낸 쪽의 IP 주소
 *           port_src (net_port) - 보낸 쪽의 포트
 *  출력   : ret (unsigned char*) - 1 = 포트만 맞음, 2 = 상대까지 맞음, 0 = 없음
 *  반환   : proto_udp6_conn_t* - 연결, 없으면 0
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_packet_handler() → net_proto_ipv6_handler() → net_proto_udp6_handler() → net_proto_udp6_conn_check()
 *  호출하는 곳 : net_proto_udp6_handler()
 *  호출하는 함수 : net_proto_ipv6_is_unspecified(), net_proto_ipv6_cmp(), net_proto_ipv6_is_local_addr()
 */
proto_udp6_conn_t *net_proto_udp6_conn_check (net_ipv6 ip_dest, net_port port_dest, net_ipv6 ip_src, net_port port_src, unsigned char *ret)
{
	*ret = 0;
	proto_udp6_conn_t *conn;
	proto_udp6_conn_t *fallback = 0;

	for (conn = proto_udp6_conn_list.next; conn != &proto_udp6_conn_list; conn = conn->next) {
		if (conn->port_source != port_dest)
			continue;

		int local_match = net_proto_ipv6_is_unspecified (conn->ip_source) ||
			net_proto_ipv6_cmp (conn->ip_source, ip_dest) ||
			(conn->netif && net_proto_ipv6_is_local_addr (conn->netif, ip_dest));
		if (!local_match)
			continue;

		/* Proper value comparison via net_proto_ipv6_cmp (NOT pointer ==!) */
		if (net_proto_ipv6_cmp (conn->ip_dest, ip_src) &&
			(conn->port_dest == port_src || conn->port_dest == 0)) {
			*ret = 2;
			return conn;
		}

		if (conn->bind || net_proto_ipv6_is_unspecified (conn->ip_dest)) {
			fallback = conn;
		}
	}

	if (fallback) {
		*ret = 1;
		fallback->state = PROTO_UDP_CONN_STATE_NEW;
		return fallback;
	}

	return 0;
}

/**
 *  소켓 번호로 연결 찾기
 *
 *  입력   : fd (int) - 소켓 번호
 *  반환   : proto_udp6_conn_t* - 연결, 없으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_udp6_connect() → net_proto_udp6_conn_find()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_udp6_connect() → net_proto_udp6_conn_find()
 *  호출하는 곳 : net_proto_udp6_connect(), net_proto_udp6_send(), net_proto_udp6_sendto(), net_proto_udp6_recvfrom(), net_proto_udp6_close(), net_proto_udp6_fcntl(), net_proto_udp6_bind(), net_proto_udp6_select()
 */
proto_udp6_conn_t *net_proto_udp6_conn_find (int fd)
{
	proto_udp6_conn_t *conn;
	for (conn = proto_udp6_conn_list.next; conn != &proto_udp6_conn_list; conn = conn->next) {
		if (conn->fd == (unsigned short) fd)
			return conn;
	}
	return 0;
}

/**
 *  UDP(IPv6) 준비
 *
 *  입력   : 없음
 *  반환   : unsigned - 1
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → init_net_proto_udp6()
 *  호출하는 곳 : init_packet()
 *  호출하는 함수 : udp6_ensure_lock()
 */
unsigned init_net_proto_udp6 ()
{
	proto_udp6_conn_list.next = &proto_udp6_conn_list;
	proto_udp6_conn_list.prev = &proto_udp6_conn_list;
	udp6_ensure_lock ();
	return 1;
}
