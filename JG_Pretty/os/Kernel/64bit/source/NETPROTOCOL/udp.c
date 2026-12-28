/**
 *  파일 : NETPROTOCOL/udp.c
 *
 *  전체 기능 : UDP (IPv4): 순서도 확인도 없이 묶음 하나씩 주고받기. DNS, DHCP, 토렌트가 쓴다
 *    소켓마다 마지막으로 받은 묶음 하나만 갖고 있다. 읽기 전에 새 묶음이 오면 앞의 것은 사라진다
 *
 *  이 파일을 쓰는 곳 : NETPROTOCOL/socket.c, NETPROTOCOL/dhcp.c, NETPROTOCOL/ip.c, WIN32/Win32API.c, NETPROTOCOL/packet.c
 */
#include "eth.h"
#include "net.h"
#include "if.h"
#include "packet.h"
#include "ip.h"
#include "udp.h"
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

proto_udp_conn_t proto_udp_conn_list;
static MUTEX mutex_udp;
static int mutex_udp_init = 0;

/* Prototypes */
proto_udp_conn_t *net_proto_udp_conn_check (net_ipv4 ip_dest, net_port port_dest, net_ipv4 ip_src, net_port port_src, unsigned char *ret);
int net_proto_udp_conn_add (fd_t *fd);
int net_proto_udp_conn_set (proto_udp_conn_t *conn, netif_t *eth, net_port port_source, net_ipv4 ip_dest, net_port port_dest);
int net_proto_udp_read_cache (proto_udp_conn_t *conn, char *data, unsigned len);
int net_proto_udp_write (proto_udp_conn_t *conn, char *data, unsigned len);
unsigned net_proto_udp_conn_del (proto_udp_conn_t *conn);
proto_udp_conn_t *net_proto_udp_conn_find (int fd);

/**
 *  잠금을 아직 만들지 않았으면 만들기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → init_net_proto_udp() → udp_ensure_lock()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_recvfrom() → recvfrom() → net_proto_udp_recvfrom() → udp_ensure_lock()
 *  호출하는 곳 : net_proto_udp_recvfrom(), net_proto_udp_read_cache(), net_proto_udp_conn_add(), net_proto_udp_conn_del(), init_net_proto_udp()
 *  호출하는 함수 : InitializeMutex()
 */
static void udp_ensure_lock (void)
{
	if (!mutex_udp_init) {
		InitializeMutex (&mutex_udp);
		mutex_udp_init = 1;
	}
}

/**
 *  소켓에 UDP 연결 만들기
 *
 *  입력   : fd (fd_t*) - 소켓의 번호표
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_socket() → socket() → net_proto_udp_socket()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → socket() → net_proto_udp_socket()
 *  호출하는 곳 : socket_enable_v4mapped(), socket()
 *  호출하는 함수 : net_proto_udp_conn_add()
 */
int net_proto_udp_socket (fd_t *fd)
{
	return net_proto_udp_conn_add (fd);
}

/**
 *  상대의 주소 정하기 (실제로 보내는 것은 없다)
 *
 *  입력   : fd (int) - 소켓 번호
 *           addr (sockaddr_in*) - 주소와 포트
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_udp_connect()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_udp_connect()
 *  호출하는 곳 : connect()
 *  호출하는 함수 : net_proto_udp_conn_find(), netif_get_default(), netif_port_get(), net_proto_udp_conn_set()
 */
int net_proto_udp_connect (int fd, sockaddr_in *addr)
{
	if (!addr)
		return -1;

	proto_udp_conn_t *conn = net_proto_udp_conn_find (fd);
	if (!conn)
		return -1;

	netif_t *netif = netif_get_default ();
	if (!netif)
		return -1;

	net_port sport = conn->port_source ? conn->port_source : swap16 (netif_port_get ());
	net_proto_udp_conn_set (conn, netif, sport, addr->sin_addr, addr->sin_port);
	return 0;
}

/**
 *  정해 둔 상대에게 보내기
 *
 *  입력   : fd (int) - 소켓 번호
 *           msg (char*) - 자료를 담은 곳
 *           size (unsigned) - 바이트 수
 *  반환   : int - 보낸 바이트 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_send() → send() → net_proto_udp_send()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → send() → net_proto_udp_send()
 *  호출하는 곳 : send()
 *  호출하는 함수 : net_proto_udp_conn_find(), netif_get_default(), netif_port_get(), net_proto_udp_write()
 */
int net_proto_udp_send (int fd, char *msg, unsigned size)
{
	proto_udp_conn_t *conn = net_proto_udp_conn_find (fd);
	if (!conn || !msg || size == 0)
		return -1;

	if (!conn->netif)
		conn->netif = netif_get_default ();
	if (!conn->netif)
		return -1;

	if (!conn->port_source)
		conn->port_source = swap16 (netif_port_get ());

	int ret = net_proto_udp_write (conn, msg, size);
	return ret > 0 ? (int) size : -1;
}

/**
 *  상대를 정하여 보내기
 *
 *  입력   : fd (int) - 소켓 번호
 *           msg (char*) - 자료를 담은 곳
 *           size (unsigned) - 바이트 수
 *           to (sockaddr_in*) - 상대의 주소, NULL이면 정해 둔 상대
 *  반환   : int - 보낸 바이트 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_sendto() → sendto() → net_proto_udp_sendto()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] NetTest() → sendto() → net_proto_udp_sendto()
 *  호출하는 곳 : sendto()
 *  호출하는 함수 : net_proto_udp_conn_find(), netif_get_default(), netif_port_get(), net_proto_udp_write()
 */
int net_proto_udp_sendto (int fd, char *msg, unsigned size, sockaddr_in *to)
{
	proto_udp_conn_t *conn = net_proto_udp_conn_find (fd);
	if (!conn || !msg || size == 0)
		return -1;

	if (!conn->netif) {
		conn->netif = netif_get_default ();
		if (!conn->netif)
			return -1;
	}

	if (!conn->port_source)
		conn->port_source = swap16 (netif_port_get ());

	if (conn->ip_source == 0 && conn->netif->ip != 0 && (!to || to->sin_addr != INADDR_BROADCAST))
		conn->ip_source = conn->netif->ip;

	if (to) {
		conn->ip_dest = to->sin_addr;
		conn->port_dest = to->sin_port;
	}

	int ret = net_proto_udp_write (conn, msg, size);
	return ret > 0 ? (int) size : -1;
}

/**
 *  묶음 하나 받기
 *
 *  입력   : fd (int) - 소켓 번호
 *           size (unsigned) - 바이트 수
 *  출력   : msg (char*) - 받은 자료
 *  반환   : int - 바이트 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_recv() → recv() → net_proto_udp_recv()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → recv() → net_proto_udp_recv()
 *  호출하는 곳 : recv()
 *  호출하는 함수 : net_proto_udp_recvfrom()
 */
int net_proto_udp_recv (int fd, char *msg, unsigned size)
{
	return net_proto_udp_recvfrom (fd, msg, size, 0);
}

/**
 *  묶음 하나와 보낸 쪽의 주소 받기 (최대 3초 기다린다)
 *
 *  입력   : fd (int) - 소켓 번호
 *           size (unsigned) - 바이트 수
 *  출력   : msg (char*) - 받은 자료
 *           from (sockaddr_in*) - 보낸 쪽의 주소, NULL이면 받지 않는다
 *  반환   : int - 바이트 수. 시간이 지나면 -1, 기다리지 않는 소켓에 온 것이 없으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_recvfrom() → recvfrom() → net_proto_udp_recvfrom()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] NetTest() → recvfrom() → net_proto_udp_recvfrom()
 *  호출하는 곳 : net_proto_udp_recv(), recvfrom()
 *  호출하는 함수 : FreeMemory(), net_proto_udp_conn_find(), GetTickCount(), Sleep(), udp_ensure_lock(), Lock(), memcpy(), Unlock()
 */
int net_proto_udp_recvfrom (int fd, char *msg, unsigned size, sockaddr_in *from)
{
	proto_udp_conn_t *conn = net_proto_udp_conn_find (fd);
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

	udp_ensure_lock ();
	Lock (&mutex_udp);

	unsigned copy_len = conn->len;
	if (copy_len > size)
		copy_len = size;

	if (conn->data && copy_len > 0)
		memcpy (msg, conn->data, copy_len);

	if (from) {
		from->sin_family = AF_INET;
		from->sin_addr = conn->last_peer_ip;
		from->sin_port = conn->last_peer_port;
	}

	if (conn->data) {
		DEL (conn->data);
		conn->data = 0;
	}
	conn->len = 0;

	Unlock (&mutex_udp);
	return (int) copy_len;
}

/**
 *  소켓 닫기
 *
 *  입력   : fd (int) - 소켓 번호
 *  반환   : int - 0 성공, -1 그런 소켓이 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_closesocket() → sclose() → net_proto_udp_close()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → sclose() → net_proto_udp_close()
 *  호출하는 곳 : sclose()
 *  호출하는 함수 : net_proto_udp_conn_find(), net_proto_udp_conn_del()
 */
int net_proto_udp_close (int fd)
{
	proto_udp_conn_t *conn = net_proto_udp_conn_find (fd);
	if (!conn)
		return -1;

	net_proto_udp_conn_del (conn);
	return 0;
}

/**
 *  소켓의 표시 읽거나 바꾸기
 *
 *  입력   : fd (int) - 소켓 번호
 *           cmd (int) - 명령 (F_GETFL = 표시 읽기, F_SETFL = 표시 바꾸기)
 *           arg (long) - 새 표시 (O_NONBLOCK 등)
 *  반환   : int - 표시 또는 0, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ioctlsocket() → sfcntl() → net_proto_udp_fcntl()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] HttpCmd() → HTTP_Get() → http_get_once() → sfcntl() → net_proto_udp_fcntl()
 *  호출하는 곳 : sfcntl()
 *  호출하는 함수 : net_proto_udp_conn_find()
 */
int net_proto_udp_fcntl (int fd, int cmd, long arg)
{
	proto_udp_conn_t *conn = net_proto_udp_conn_find (fd);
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
 *           addr (sockaddr_in*) - 주소와 포트
 *           len (socklen_t) - 주소 구조체의 크기 (쓰지 않는다)
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_bind() → bind() → net_proto_udp_bind()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] SVR() → bind() → net_proto_udp_bind()
 *  호출하는 곳 : bind()
 *  호출하는 함수 : net_proto_udp_conn_find(), netif_get_default(), net_proto_udp_conn_set()
 */
int net_proto_udp_bind (int fd, sockaddr_in *addr, socklen_t len)
{
	(void) len;
	if (!addr)
		return -1;

	proto_udp_conn_t *conn = net_proto_udp_conn_find (fd);
	if (!conn)
		return -1;

	netif_t *netif = netif_get_default ();
	if (!netif)
		return -1;

	net_proto_udp_conn_set (conn, netif, addr->sin_port, 0, 0);
	conn->ip_source = addr->sin_addr ? addr->sin_addr : netif->ip;
	conn->bind = 1;
	return 0;
}

/**
 *  보내는 쪽 주소를 0.0.0.0으로 하기 (아직 주소가 없는 DHCP가 쓴다)
 *
 *  기능   : Used by DHCP client to send from 0.0.0.0
 *  입력   : fd (int) - 소켓 번호
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → net_proto_udp_anycast()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetRunDhcp() → dhcp_config_if() → net_proto_udp_anycast()
 *  호출하는 곳 : dhcp_config_if()
 *  호출하는 함수 : net_proto_udp_conn_find()
 */
int net_proto_udp_anycast (int fd)
{
	proto_udp_conn_t *conn = net_proto_udp_conn_find (fd);
	if (!conn)
		return -1;

	conn->ip_source = 0;
	return 0;
}

/**
 *  우리 쪽 포트 바꾸기
 *
 *  입력   : fd (int) - 소켓 번호
 *           port (net_port) - 포트 (네트워크 순서)
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → net_proto_udp_port()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetRunDhcp() → dhcp_config_if() → net_proto_udp_port()
 *  호출하는 곳 : dhcp_config_if()
 *  호출하는 함수 : net_proto_udp_conn_find()
 */
int net_proto_udp_port (int fd, net_port port)
{
	proto_udp_conn_t *conn = net_proto_udp_conn_find (fd);
	if (!conn)
		return -1;

	conn->port_source = port;
	return 0;
}

/**
 *  어느 랜카드로 보낼지 정하기
 *
 *  입력   : fd (int) - 소켓 번호
 *           netif (netif_t*) - 네트워크 장치
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → net_proto_udp_set_netif()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetRunDhcp() → dhcp_config_if() → net_proto_udp_set_netif()
 *  호출하는 곳 : dhcp_config_if()
 *  호출하는 함수 : net_proto_udp_conn_find()
 */
int net_proto_udp_set_netif (int fd, netif_t *netif)
{
	proto_udp_conn_t *conn = net_proto_udp_conn_find (fd);
	if (!conn || !netif)
		return -1;

	conn->netif = netif;
	return 0;
}

/**
 *  읽을 묶음이 있는지 확인
 *
 *  입력   : readfd (int) - 읽을 수 있는지 볼 소켓, 없으면 0
 *           writefd (int) - 쓸 수 있는지 볼 소켓, 없으면 0
 *           exceptfd (int) - 예외를 볼 소켓, 없으면 0
 *  반환   : int - 1 있음, 0 없음, -1 그런 소켓이 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JgSockReady() → sselect() → net_proto_udp_select()
 *  호출하는 곳 : sselect()
 *  호출하는 함수 : net_proto_udp_conn_find()
 */
int net_proto_udp_select (int readfd, int writefd, int exceptfd)
{
	int fd = readfd ? readfd : (writefd ? writefd : exceptfd);
	proto_udp_conn_t *conn = net_proto_udp_conn_find (fd);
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
 *  기능   : Handler for received UDPv4 datagrams
 *  입력   : packet (packet_t*) - 이더넷 머리 (보낸 쪽과 받는 쪽의 하드웨어 주소)
 *           ip (proto_ip_t*) - IP 머리
 *           buf (char*) - UDP 머리와 자료
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 1 처리함, 0 잘못된 묶음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_packet_handler() → net_proto_ip_handler() → net_proto_udp_handler()
 *  호출하는 곳 : net_proto_ip_handler()
 *  호출하는 함수 : htons(), net_proto_ip_network(), arp_cache_add(), net_proto_udp_conn_check(), net_proto_udp_read_cache()
 */
unsigned net_proto_udp_handler (packet_t *packet, proto_ip_t *ip, char *buf, unsigned len)
{
	if (!packet || !ip || !buf || len < sizeof (proto_udp_t))
		return 0;

	/* Passively learn on-link sender MAC */
	if (ip->ip_source != 0 && !net_proto_ip_network (ip->ip_source))
		arp_cache_add (packet->mac_source, ip->ip_source);

	proto_udp_t *udp = (proto_udp_t *) buf;
	unsigned short ulen = ntohs (udp->len);
	if (ulen < sizeof (proto_udp_t) || ulen > len)
		return 0;

	unsigned char ret = 0;
	proto_udp_conn_t *conn = net_proto_udp_conn_check (ip->ip_dest, udp->port_dest,
		ip->ip_source, udp->port_source, &ret);

	if (!conn || ret == 0)
		return 1;

	conn->last_peer_ip = ip->ip_source;
	conn->last_peer_port = udp->port_source;

	if (ret == 1) {
		conn->ip_dest = ip->ip_source;
		conn->port_dest = udp->port_source;
	}

	unsigned payload_len = ulen - sizeof (proto_udp_t);
	if (payload_len == 0)
		return 1;

	int r = net_proto_udp_read_cache (conn, buf + sizeof (proto_udp_t), payload_len);
	return (r > 0) ? 1 : 0;
}

/**
 *  받은 묶음을 소켓에 넣어 두기 (앞의 것은 버린다)
 *
 *  입력   : conn (proto_udp_conn_t*) - 연결
 *           data (char*) - 자료
 *           len (unsigned) - 바이트 수
 *  반환   : int - 바이트 수, 실패하면 -1
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_packet_handler() → net_proto_ip_handler() → net_proto_udp_handler() → net_proto_udp_read_cache()
 *  호출하는 곳 : net_proto_udp_handler()
 *  호출하는 함수 : FreeMemory(), AllocateMemory(), udp_ensure_lock(), Lock(), Unlock(), memcpy()
 */
int net_proto_udp_read_cache (proto_udp_conn_t *conn, char *data, unsigned len)
{
	if (!data || !conn || !len)
		return 0;

	udp_ensure_lock ();
	Lock (&mutex_udp);

	/* Replace any unconsumed datagram cleanly (datagram semantics) */
	if (conn->data) {
		DEL (conn->data);
		conn->data = 0;
		conn->len = 0;
	}

	conn->data = (char *) NEW (len + 1);
	if (!conn->data) {
		Unlock (&mutex_udp);
		return -1;
	}

	memcpy (conn->data, data, len);
	conn->data[len] = '\0';
	conn->len = len;

	Unlock (&mutex_udp);
	return (int) len;
}

/**
 *  UDP와 IP 머리를 붙여 보내기
 *
 *  기능   : 상대의 하드웨어 주소를 모르면 물어보고 최대 0.4초 기다린다
 *  입력   : conn (proto_udp_conn_t*) - 연결
 *           data (char*) - 자료
 *           len (unsigned) - 바이트 수
 *  반환   : int - 보낸 바이트 수, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_send() → send() → net_proto_udp_send() → net_proto_udp_write()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → send() → net_proto_udp_send() → net_proto_udp_write()
 *  호출하는 곳 : net_proto_udp_send(), net_proto_udp_sendto()
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), netif_get_default(), arp_cache_get(), arp_send_request(), Sleep(), memset(), memcpy(), checksum16_udp(), net_proto_ip_send()
 */
int net_proto_udp_write (proto_udp_conn_t *conn, char *data, unsigned len)
{
	if (!conn || !len || !data)
		return 0;

	if (!conn->netif)
		conn->netif = netif_get_default ();
	if (!conn->netif || !conn->netif->dev)
		return 0;

	if (len + sizeof (proto_udp_t) > NET_PACKET_MTU)
		return 0;

	mac_addr_t mac_dest;
	unsigned get = arp_cache_get (conn->ip_dest, &mac_dest);
	if (!get) {
		arp_send_request (conn->netif, conn->ip_dest);

		for (unsigned i = 0; i < 40; i++) {
			get = arp_cache_get (conn->ip_dest, &mac_dest);
			if (get)
				break;
			if (i == 20)
				arp_send_request (conn->netif, conn->ip_dest);
			Sleep (10);
		}
		if (!get)
			return 0;
	}

	packet_t packet;
	memset (&packet, 0, sizeof (packet_t));
	memcpy (&packet.mac_source, conn->netif->dev->dev_addr, 6);
	memcpy (&packet.mac_dest, mac_dest, 6);
	packet.type = NET_PACKET_TYPE_IPV4;

	proto_ip_t ip;
	memset (&ip, 0, sizeof (proto_ip_t));
	ip.ver = 4;
	ip.head_len = 5;
	ip.flags = 0;
	ip.frag = 0;
	ip.ttl = 64;
	ip.checksum = 0;
	ip.proto = NET_PROTO_IP_TYPE_UDP;
	ip.ip_source = conn->ip_source;
	ip.ip_dest = conn->ip_dest;

	unsigned total_udp = sizeof (proto_udp_t) + len;
	char *buf_udp = (char *) NEW (total_udp);
	if (!buf_udp)
		return 0;

	proto_udp_t *udp = (proto_udp_t *) buf_udp;
	udp->port_source = conn->port_source;
	udp->port_dest = conn->port_dest;
	udp->len = swap16 ((unsigned short) total_udp);
	udp->checksum = 0;

	memcpy (buf_udp + sizeof (proto_udp_t), data, len);

	udp->checksum = checksum16_udp (ip.ip_source, ip.ip_dest, buf_udp, (int) total_udp);

	unsigned ret = net_proto_ip_send (conn->netif, &packet, &ip, buf_udp, total_udp);
	DEL (buf_udp);
	return (int) ret;
}

/**
 *  UDP 연결을 하나 만들어 목록에 넣기
 *
 *  입력   : fd (fd_t*) - 소켓의 번호표
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_socket() → socket() → net_proto_udp_socket() → net_proto_udp_conn_add()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → socket() → net_proto_udp_socket() → net_proto_udp_conn_add()
 *  호출하는 곳 : net_proto_udp_socket()
 *  호출하는 함수 : AllocateMemory(), errno_set(), memset(), udp_ensure_lock(), Lock(), Unlock()
 */
int net_proto_udp_conn_add (fd_t *fd)
{
	if (!fd)
		return -1;

	proto_udp_conn_t *conn = (proto_udp_conn_t *) NEW (sizeof (proto_udp_conn_t));
	if (!conn) {
		errno_set (ENOMEM);
		return -1;
	}

	memset (conn, 0, sizeof (proto_udp_conn_t));
	conn->fd = (unsigned short) fd->id;

	udp_ensure_lock ();
	Lock (&mutex_udp);
	conn->next = &proto_udp_conn_list;
	conn->prev = proto_udp_conn_list.prev;
	conn->prev->next = conn;
	conn->next->prev = conn;
	Unlock (&mutex_udp);

	return 0;
}

/**
 *  연결의 양쪽 주소 정하기
 *
 *  입력   : conn (proto_udp_conn_t*) - 연결
 *           eth (netif_t*) - 네트워크 장치
 *           port_source (net_port) - 보내는 쪽의 포트
 *           ip_dest (net_ipv4) - 받는 쪽의 IP 주소
 *           port_dest (net_port) - 받는 쪽의 포트
 *  반환   : int - 1 성공, 0 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_udp_connect() → net_proto_udp_conn_set()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_udp_connect() → net_proto_udp_conn_set()
 *  호출하는 곳 : net_proto_udp_connect(), net_proto_udp_bind()
 *  호출하는 함수 : FreeMemory()
 */
int net_proto_udp_conn_set (proto_udp_conn_t *conn, netif_t *eth, net_port port_source, net_ipv4 ip_dest, net_port port_dest)
{
	if (!conn || !eth)
		return 0;

	conn->ip_source = eth->ip;
	conn->ip_dest = ip_dest;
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
 *  입력   : conn (proto_udp_conn_t*) - 연결
 *  반환   : unsigned - 1 성공, 0 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_closesocket() → sclose() → net_proto_udp_close() → net_proto_udp_conn_del()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → sclose() → net_proto_udp_close() → net_proto_udp_conn_del()
 *  호출하는 곳 : net_proto_udp_close()
 *  호출하는 함수 : FreeMemory(), udp_ensure_lock(), Lock(), Unlock()
 */
unsigned net_proto_udp_conn_del (proto_udp_conn_t *conn)
{
	if (!conn)
		return 0;

	udp_ensure_lock ();
	Lock (&mutex_udp);

	if (conn->data) {
		DEL (conn->data);
		conn->data = 0;
	}
	conn->len = 0;

	conn->next->prev = conn->prev;
	conn->prev->next = conn->next;

	Unlock (&mutex_udp);

	DEL (conn);
	return 1;
}

/**
 *  받은 묶음의 주인 소켓 찾기
 *
 *  입력   : ip_dest (net_ipv4) - 받는 쪽의 IP 주소
 *           port_dest (net_port) - 받는 쪽의 포트
 *           ip_src (net_ipv4) - 보낸 쪽의 IP 주소
 *           port_src (net_port) - 보낸 쪽의 포트
 *  출력   : ret (unsigned char*) - 1 = 포트만 맞음, 2 = 상대까지 맞음, 0 = 없음
 *  반환   : proto_udp_conn_t* - 연결, 없으면 0
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_packet_handler() → net_proto_ip_handler() → net_proto_udp_handler() → net_proto_udp_conn_check()
 *  호출하는 곳 : net_proto_udp_handler()
 */
proto_udp_conn_t *net_proto_udp_conn_check (net_ipv4 ip_dest, net_port port_dest, net_ipv4 ip_src, net_port port_src, unsigned char *ret)
{
	*ret = 0;
	proto_udp_conn_t *conn;
	proto_udp_conn_t *fallback = 0;

	/* 1. DHCP / broadcast sockets (ip_dest == INADDR_BROADCAST) */
	for (conn = proto_udp_conn_list.next; conn != &proto_udp_conn_list; conn = conn->next) {
		if (conn->ip_dest == INADDR_BROADCAST && conn->port_source == port_dest) {
			*ret = 2;
			return conn;
		}
	}

	/* 2. Exact match (local port + remote ip/port) or bound/unconnected match */
	for (conn = proto_udp_conn_list.next; conn != &proto_udp_conn_list; conn = conn->next) {
		if (conn->port_source != port_dest)
			continue;

		int ip_match = (conn->ip_source == 0 || conn->ip_source == ip_dest || ip_dest == INADDR_BROADCAST);
		if (!ip_match)
			continue;

		if (conn->ip_dest == ip_src && (conn->port_dest == port_src || conn->port_dest == 0)) {
			*ret = 2;
			return conn;
		}

		if (conn->bind || conn->ip_dest == 0) {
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
 *  반환   : proto_udp_conn_t* - 연결, 없으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JgSockName() → net_proto_udp_info() → net_proto_udp_conn_find()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → net_proto_udp_set_netif() → net_proto_udp_conn_find()
 *  호출하는 곳 : net_proto_udp_connect(), net_proto_udp_send(), net_proto_udp_sendto(), net_proto_udp_recvfrom(), net_proto_udp_close(), net_proto_udp_fcntl(), net_proto_udp_bind(), net_proto_udp_anycast() 외 4곳
 */
proto_udp_conn_t *net_proto_udp_conn_find (int fd)
{
	proto_udp_conn_t *conn;
	for (conn = proto_udp_conn_list.next; conn != &proto_udp_conn_list; conn = conn->next) {
		if (conn->fd == (unsigned short) fd)
			return conn;
	}
	return 0;
}

/**
 *  연결의 주소 얻기
 *
 *  기능   : As net_proto_tcp_info
 *  입력   : fd (int) - 소켓 번호
 *           what (int) - 0 = 우리 주소, 1 = 상대 주소, 2 = 상태
 *  출력   : addr (sockaddr_in*) - 주소
 *  반환   : int - 0 이상 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JgSockName() → net_proto_udp_info()
 *  호출하는 곳 : w32_JgSockName()
 *  호출하는 함수 : net_proto_udp_conn_find(), memset()
 */
int net_proto_udp_info (int fd, int what, sockaddr_in *addr)
{
	proto_udp_conn_t *conn = net_proto_udp_conn_find (fd);
	if (!conn)
		return -1;
	if (what == 2)
		return 1;
	if (!addr)
		return -1;
	memset (addr, 0, sizeof (sockaddr_in));
	addr->sin_family = AF_INET;
	addr->sin_addr = what ? conn->ip_dest : conn->ip_source;
	addr->sin_port = what ? conn->port_dest : conn->port_source;
	return what && !conn->port_dest ? -1 : 0;
}

/**
 *  UDP 준비
 *
 *  입력   : 없음
 *  반환   : unsigned - 1
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → init_net_proto_udp()
 *  호출하는 곳 : init_packet()
 *  호출하는 함수 : udp_ensure_lock()
 */
unsigned init_net_proto_udp ()
{
	proto_udp_conn_list.next = &proto_udp_conn_list;
	proto_udp_conn_list.prev = &proto_udp_conn_list;
	udp_ensure_lock ();
	return 1;
}
