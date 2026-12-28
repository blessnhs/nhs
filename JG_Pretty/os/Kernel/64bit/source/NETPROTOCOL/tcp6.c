/**
 *  파일 : NETPROTOCOL/tcp6.c
 *
 *  전체 기능 : TCP (IPv6): IPv6 주소로 하는 연결
 *    IPv4용 tcp.c보다 간단하다. 창은 16KB로 정해져 있고, 보낸 조각마다 확인을 기다린다
 *    연결 상태: ESTABILISH(SYN을 보냄) → ESTABILISHED(연결됨), 받는 쪽은 WAIT(SYN+ACK를 보냄) → READY → CLOSE → DISCONNECTED
 *
 *  이 파일을 쓰는 곳 : NETPROTOCOL/socket.c, NETPROTOCOL/ipv6.c, NETPROTOCOL/tun6.c, NETPROTOCOL/packet.c
 */
/*
 *  IPv6 TCP (TCPv6) Protocol Implementation
 *  Host-order sequence/ack tracking, RFC 2460 checksums, full 3-way handshake & FIN/RST handling
 */

#include "eth.h"
#include "net.h"
#include "if.h"
#include "packet.h"
#include "ip.h"
#include "ndp.h"
#include "tcp.h"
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

static MUTEX mutex_tcp6_accept;
static MUTEX mutex_tcp6_read_cache;
static int mutex_tcp6_init = 0;

proto_tcp6_conn_t proto_tcp6_conn_list;
proto_tcp6_backlog_t proto_tcp6_backlog_list;

extern netif_t netif_list;

static uint32_t proto_tcp6_seq = 0x10000;

/**
 *  잠금을 아직 만들지 않았으면 만들기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → init_net_proto_tcp6() → tcp6_ensure_lock()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_recv() → recv() → net_proto_tcp6_recv() → tcp6_ensure_lock()
 *  호출하는 곳 : net_proto_tcp6_recv(), net_proto_tcp6_handler(), net_proto_tcp6_conn_del(), init_net_proto_tcp6()
 *  호출하는 함수 : InitializeMutex()
 */
static void tcp6_ensure_lock (void)
{
	if (!mutex_tcp6_init) {
		InitializeMutex (&mutex_tcp6_accept);
		InitializeMutex (&mutex_tcp6_read_cache);
		mutex_tcp6_init = 1;
	}
}

/* Prototypes */
proto_tcp6_conn_t *net_proto_tcp6_conn_check (net_ipv6 ip_dest, net_port port_dest, net_ipv6 ip_src, net_port port_src, unsigned char *ret);
int net_proto_tcp6_conn_add (fd_t *fd);
int net_proto_tcp6_conn_set (proto_tcp6_conn_t *conn, netif_t *eth, net_port port_source, net_ipv6 ip_dest, net_port port_dest);
int net_proto_tcp6_conn_estabilish (proto_tcp6_conn_t *conn, netif_t *eth, net_ipv6 ip_dest, net_port port_dest);
int net_proto_tcp6_read_cache (proto_tcp6_conn_t *conn, char *data, unsigned len);
int net_proto_tcp6_send_ctrl (proto_tcp6_conn_t *conn, unsigned char flags);
int net_proto_tcp6_write (netif_t *eth, net_ipv6 dest, proto_tcp_t *tcp, char *data, unsigned len);
int net_proto_tcp6_conn_close (proto_tcp6_conn_t *conn);
unsigned net_proto_tcp6_conn_del (proto_tcp6_conn_t *conn);
proto_tcp6_conn_t *net_proto_tcp6_conn_find (int fd);
int net_proto_tcp6_backlog_add (proto_tcp6_conn_t *conn, net_ipv6 ip, net_port port, unsigned seq);
int net_proto_tcp6_conn_invite (proto_tcp6_conn_t *conn, net_ipv6 ip, net_port port, unsigned seq);

/**
 *  소켓에 TCP(IPv6) 연결 만들기
 *
 *  입력   : fd (fd_t*) - 소켓의 번호표
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_socket() → socket() → net_proto_tcp6_socket()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → socket() → net_proto_tcp6_socket()
 *  호출하는 곳 : socket()
 *  호출하는 함수 : net_proto_tcp6_conn_add()
 */
int net_proto_tcp6_socket (fd_t *fd)
{
	return net_proto_tcp6_conn_add (fd);
}

/**
 *  서버에 연결하기
 *
 *  입력   : fd (int) - 소켓 번호
 *           addr (sockaddr_in6*) - 주소와 포트
 *  반환   : int - 0 연결됨 (기다리지 않는 소켓이면 시작만 하고 0), -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp6_connect()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_tcp6_connect()
 *  호출하는 곳 : connect()
 *  호출하는 함수 : net_proto_tcp6_conn_find(), netif_findbyname(), net_proto_tcp6_conn_estabilish(), GetTickCount(), memset(), htonl(), htons(), net_proto_tcp6_write(), Sleep()
 */
int net_proto_tcp6_connect (int fd, sockaddr_in6 *addr)
{
	if (!addr)
		return -1;

	proto_tcp6_conn_t *conn = net_proto_tcp6_conn_find (fd);
	if (!conn)
		return -1;

	netif_t *netif = netif_findbyname ("eth0");
	if (!netif)
		return -1;

	int ret = net_proto_tcp6_conn_estabilish (conn, netif, addr->sin6_addr, addr->sin6_port);
	if (!ret)
		return -1;

	// [비트] 기다리지 않는 소켓이면 시작만 한다
	if (conn->flags & O_NONBLOCK)
		return 0;

	/* Wait up to 3s for SYN-ACK with retry at 1s and 2s */
	unsigned long stime = GetTickCount ();
	unsigned long last_retry = stime;

	while (1) {
		if (conn->state == PROTO_TCP_CONN_STATE_ESTABILISHED ||
			conn->state == PROTO_TCP_CONN_STATE_READY)
			return 0;

		if (conn->state == PROTO_TCP_CONN_STATE_CLOSE ||
			conn->state == PROTO_TCP_CONN_STATE_DISCONNECTED)
			return -1;

		unsigned long now = GetTickCount ();
		if ((now - stime) > 3000)
			return -1;

		if ((now - last_retry) >= 1000) {
			/* Retransmit SYN */
			proto_tcp_t tcp;
			memset (&tcp, 0, sizeof (tcp));
			tcp.port_source = conn->port_source;
			tcp.port_dest = conn->port_dest;
			tcp.seq = htonl (conn->seq - 1);
			tcp.ack = 0;
			tcp.data_offset = 5;
			tcp.flags = TCP_SYN;
			tcp.window = htons (16384);
			net_proto_tcp6_write (conn->netif, conn->ip_dest, &tcp, 0, 0);
			last_retry = now;
		}

		Sleep (1);
	}
}

/**
 *  자료 보내기 (1360바이트씩 나누고, 조각마다 확인을 기다린다)
 *
 *  입력   : fd (int) - 소켓 번호
 *           msg (char*) - 자료를 담은 곳
 *           size (unsigned) - 바이트 수
 *  반환   : int - 보낸 바이트 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_send() → send() → net_proto_tcp6_send()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → send() → net_proto_tcp6_send()
 *  호출하는 곳 : send()
 *  호출하는 함수 : net_proto_tcp6_conn_find(), memset(), htonl(), htons(), net_proto_tcp6_write(), GetTickCount(), Sleep()
 */
int net_proto_tcp6_send (int fd, char *msg, unsigned size)
{
	proto_tcp6_conn_t *conn = net_proto_tcp6_conn_find (fd);
	if (!conn || !msg || size == 0)
		return -1;

	if (conn->state == PROTO_TCP_CONN_STATE_CLOSE ||
		conn->state == PROTO_TCP_CONN_STATE_DISCONNECTED)
		return -1;

	unsigned mtu_tcp = 1360;
	unsigned remaining = size;
	unsigned total_sent = 0;
	char *ptr = msg;

	while (remaining > 0) {
		unsigned chunk = (remaining > mtu_tcp) ? mtu_tcp : remaining;

		uint32_t seg_seq = conn->seq;
		proto_tcp_t tcp;
		memset (&tcp, 0, sizeof (tcp));
		tcp.port_source = conn->port_source;
		tcp.port_dest = conn->port_dest;
		tcp.seq = htonl (seg_seq);
		tcp.ack = htonl (conn->ack);
		tcp.data_offset = 5;
		// [비트] TCP_PSH, TCP_ACK 표시를 함께 쓴다
		tcp.flags = TCP_PSH | TCP_ACK;
		tcp.window = htons (16384);

		conn->seq = seg_seq + chunk;
		conn->state = PROTO_TCP_CONN_STATE_WAIT;

		int ret = net_proto_tcp6_write (conn->netif, conn->ip_dest, &tcp, ptr, chunk);
		if (!ret) {
			conn->seq = seg_seq;
			return total_sent > 0 ? (int) total_sent : -1;
		}

		/* Wait for peer ACK covering conn->seq (with 1 retry after 1s) */
		unsigned long stime = GetTickCount ();
		int retried = 0;
		while ((int32_t) (conn->acked_seq - conn->seq) < 0) {
			if (conn->state == PROTO_TCP_CONN_STATE_CLOSE ||
				conn->state == PROTO_TCP_CONN_STATE_DISCONNECTED)
				return total_sent > 0 ? (int) total_sent : -1;

			unsigned long elapsed = GetTickCount () - stime;
			if (elapsed >= 1000 && !retried) {
				tcp.ack = htonl (conn->ack);
				net_proto_tcp6_write (conn->netif, conn->ip_dest, &tcp, ptr, chunk);
				retried = 1;
			}
			if (elapsed > 2500)
				return total_sent > 0 ? (int) total_sent : -1;

			Sleep (1);
		}

		conn->state = PROTO_TCP_CONN_STATE_READY;
		ptr += chunk;
		remaining -= chunk;
		total_sent += chunk;
	}

	return (int) total_sent;
}

/**
 *  자료 받기 (최대 3초 기다린다)
 *
 *  입력   : fd (int) - 소켓 번호
 *           size (unsigned) - 바이트 수
 *  출력   : msg (char*) - 받은 자료
 *  반환   : int - 바이트 수, 상대가 끝냈으면 0, 시간이 지나면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_recv() → recv() → net_proto_tcp6_recv()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → recv() → net_proto_tcp6_recv()
 *  호출하는 곳 : recv()
 *  호출하는 함수 : FreeMemory(), net_proto_tcp6_conn_find(), GetTickCount(), Sleep(), tcp6_ensure_lock(), Lock(), memcpy(), Unlock()
 */
int net_proto_tcp6_recv (int fd, char *msg, unsigned size)
{
	proto_tcp6_conn_t *conn = net_proto_tcp6_conn_find (fd);
	if (!conn || !msg || size == 0)
		return -1;

	// [비트] 기다리는 소켓이면 자료가 올 때까지 쉰다
	if (!(conn->flags & O_NONBLOCK)) {
		unsigned long stime = GetTickCount ();
		while (conn->len <= conn->offset) {
			if (conn->remote_closed || conn->state == PROTO_TCP_CONN_STATE_CLOSE)
				return 0; /* Clean EOF */
			if ((GetTickCount () - stime) > 3000)
				return -1;
			Sleep (1);
		}
	} else {
		if (conn->len <= conn->offset) {
			if (conn->remote_closed || conn->state == PROTO_TCP_CONN_STATE_CLOSE)
				return 0;
			return 0;
		}
	}

	tcp6_ensure_lock ();
	Lock (&mutex_tcp6_read_cache);

	unsigned avail = conn->len - conn->offset;
	int ret = 0;

	if (avail > size) {
		memcpy (msg, conn->data + conn->offset, size);
		conn->offset += size;
		ret = (int) size;
	} else {
		memcpy (msg, conn->data + conn->offset, avail);
		ret = (int) avail;
		if (conn->data) {
			DEL (conn->data);
			conn->data = 0;
		}
		conn->len = 0;
		conn->offset = 0;
	}

	Unlock (&mutex_tcp6_read_cache);
	return ret;
}

/**
 *  연결 닫기
 *
 *  입력   : fd (int) - 소켓 번호
 *  반환   : int - 0 성공, -1 그런 소켓이 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_closesocket() → sclose() → net_proto_tcp6_close()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → sclose() → net_proto_tcp6_close()
 *  호출하는 곳 : socket_enable_v4mapped(), sclose()
 *  호출하는 함수 : net_proto_tcp6_conn_find(), net_proto_tcp6_conn_close()
 */
int net_proto_tcp6_close (int fd)
{
	proto_tcp6_conn_t *conn = net_proto_tcp6_conn_find (fd);
	if (!conn)
		return -1;

	return net_proto_tcp6_conn_close (conn);
}

/**
 *  소켓의 표시 읽거나 바꾸기
 *
 *  입력   : fd (int) - 소켓 번호
 *           cmd (int) - 명령 (F_GETFL = 표시 읽기, F_SETFL = 표시 바꾸기)
 *           arg (long) - 새 표시 (O_NONBLOCK 등)
 *  반환   : int - 표시 또는 0, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ioctlsocket() → sfcntl() → net_proto_tcp6_fcntl()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] HttpCmd() → HTTP_Get() → http_get_once() → sfcntl() → net_proto_tcp6_fcntl()
 *  호출하는 곳 : sfcntl()
 *  호출하는 함수 : net_proto_tcp6_conn_find()
 */
int net_proto_tcp6_fcntl (int fd, int cmd, long arg)
{
	proto_tcp6_conn_t *conn = net_proto_tcp6_conn_find (fd);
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
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_bind() → bind() → net_proto_tcp6_bind()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] SVR() → bind() → net_proto_tcp6_bind()
 *  호출하는 곳 : bind()
 *  호출하는 함수 : net_proto_tcp6_conn_find(), netif_findbyname(), memset(), net_proto_tcp6_conn_set(), net_proto_ipv6_is_unspecified(), memcpy()
 */
int net_proto_tcp6_bind (int fd, sockaddr_in6 *addr, socklen_t len)
{
	(void) len;
	if (!addr)
		return -1;

	proto_tcp6_conn_t *conn = net_proto_tcp6_conn_find (fd);
	if (!conn)
		return -1;

	netif_t *netif = netif_findbyname ("eth0");
	if (!netif)
		return -1;

	net_ipv6 zero_ip;
	memset (zero_ip, 0, sizeof (net_ipv6));
	net_proto_tcp6_conn_set (conn, netif, addr->sin6_port, zero_ip, 0);
	if (!net_proto_ipv6_is_unspecified (addr->sin6_addr))
		memcpy (conn->ip_source, addr->sin6_addr, sizeof (net_ipv6));
	else
		memset (conn->ip_source, 0, sizeof (net_ipv6));
	conn->bind = 1;
	return 0;
}

/**
 *  연결을 기다리는 소켓인지 확인
 *
 *  입력   : fd (int) - 소켓 번호
 *           backlog (int) - 기다릴 수 있는 연결의 수 (쓰지 않는다)
 *  반환   : int - 0 성공, -1 그런 소켓이 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_listen() → listen() → net_proto_tcp6_listen()
 *  호출하는 곳 : listen()
 *  호출하는 함수 : net_proto_tcp6_conn_find()
 */
int net_proto_tcp6_listen (int fd, int backlog)
{
	(void) backlog;
	proto_tcp6_conn_t *conn = net_proto_tcp6_conn_find (fd);
	if (!conn)
		return -1;
	return 0;
}

/**
 *  들어온 연결 하나 받기
 *
 *  기능   : 줄에서 요청을 꺼내 새 소켓을 만들고, SYN+ACK를 보낸 뒤 확인을 기다린다
 *  입력   : fd (int) - 소켓 번호
 *           addrlen (socklen_t*) - 주소 구조체의 크기 (쓰지 않거나 채워 준다)
 *  출력   : addr (sockaddr_in6*) - 상대의 주소
 *  반환   : int - 새 소켓 번호, 없으면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_accept() → accept() → net_proto_tcp6_accept()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] SVR() → accept() → net_proto_tcp6_accept()
 *  호출하는 곳 : accept()
 *  호출하는 함수 : FreeMemory(), htonl(), net_proto_tcp6_conn_find(), Sleep(), memcpy(), net_proto_tcp6_conn_invite(), fd_create(), net_proto_tcp6_conn_add(), fd_delete(), net_proto_tcp6_conn_set(), memset()
 */
int net_proto_tcp6_accept (int fd, sockaddr_in6 *addr, socklen_t *addrlen)
{
	proto_tcp6_conn_t *conn = net_proto_tcp6_conn_find (fd);
	if (!conn)
		return -1;

	unsigned found = 0;
	proto_tcp6_backlog_t *backlog = 0;

	// [비트] 기다리는 소켓이면 요청이 올 때까지 쉰다
	if (!(conn->flags & O_NONBLOCK)) {
		while (!found) {
			for (backlog = proto_tcp6_backlog_list.next; backlog != &proto_tcp6_backlog_list; backlog = backlog->next) {
				if (backlog->conn == conn) {
					found = 1;
					break;
				}
			}
			if (!found)
				Sleep (1);
		}
	} else {
		for (backlog = proto_tcp6_backlog_list.next; backlog != &proto_tcp6_backlog_list; backlog = backlog->next) {
			if (backlog->conn == conn) {
				found = 1;
				break;
			}
		}
	}

	if (!found)
		return -1;

	net_ipv6 ip;
	memcpy (ip, backlog->ip, sizeof (net_ipv6));
	net_port port = backlog->port;
	unsigned seq = backlog->seq;

	backlog->next->prev = backlog->prev;
	backlog->prev->next = backlog->next;
	DEL (backlog);

	int ret = net_proto_tcp6_conn_invite (conn, ip, port, seq);
	if (ret < 1)
		return -1;

	fd_t *fd_new = fd_create (FD_SOCK);
	if (!fd_new)
		return -1;

	if (net_proto_tcp6_conn_add (fd_new) != 0) {
		fd_delete (fd_new);
		return -1;
	}

	proto_tcp6_conn_t *conn_new = net_proto_tcp6_conn_find (fd_new->id);
	if (!conn_new) {
		fd_delete (fd_new);
		return -1;
	}

	net_proto_tcp6_conn_set (conn_new, conn->netif, conn->port_source, ip, port);
	conn_new->seq = proto_tcp6_seq;
	conn_new->acked_seq = conn_new->seq;
	conn_new->ack = ntohl (seq) + 1;
	conn_new->state = PROTO_TCP_CONN_STATE_READY;

	if (addr) {
		memset (addr, 0, sizeof (sockaddr_in6));
		memcpy (addr->sin6_addr, ip, sizeof (net_ipv6));
		addr->sin6_port = port;
		addr->sin6_family = AF_INET6;
	}
	if (addrlen)
		*addrlen = sizeof (sockaddr_in6);

	return fd_new->id;
}

/**
 *  읽을 것이 있는지 확인
 *
 *  입력   : readfd (int) - 읽을 수 있는지 볼 소켓, 없으면 0
 *           writefd (int) - 쓸 수 있는지 볼 소켓, 없으면 0
 *           exceptfd (int) - 예외를 볼 소켓, 없으면 0
 *  반환   : int - 1 있음, 0 없음, -1 그런 소켓이 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JgSockReady() → sselect() → net_proto_tcp6_select()
 *  호출하는 곳 : sselect()
 *  호출하는 함수 : net_proto_tcp6_conn_find()
 */
int net_proto_tcp6_select (int readfd, int writefd, int exceptfd)
{
	int fd = readfd ? readfd : (writefd ? writefd : exceptfd);
	proto_tcp6_conn_t *conn = net_proto_tcp6_conn_find (fd);
	if (!conn)
		return -1;

	if (conn->bind) {
		proto_tcp6_backlog_t *backlog;
		for (backlog = proto_tcp6_backlog_list.next; backlog != &proto_tcp6_backlog_list; backlog = backlog->next) {
			if (backlog->conn == conn)
				return 1;
		}
		return 0;
	}

	if (conn->remote_closed || conn->state == PROTO_TCP_CONN_STATE_CLOSE)
		return 1;
	if (conn->len > conn->offset)
		return 1;

	return 0;
}

/**
 *  자료 없는 조각(확인, 끝, 끊기) 보내기
 *
 *  기능   : Send pure control segment (ACK, FIN|ACK, RST)
 *  입력   : conn (proto_tcp6_conn_t*) - 연결
 *           flags (unsigned char) - TCP 표시
 *  반환   : int - 보낸 바이트 수, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_closesocket() → sclose() → net_proto_tcp6_close() → net_proto_tcp6_conn_close() → net_proto_tcp6_send_ctrl()
 *           또는 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_packet_handler() → net_proto_ipv6_handler() → net_proto_tcp6_handler() → net_proto_tcp6_send_ctrl()
 *  호출하는 곳 : net_proto_tcp6_handler(), net_proto_tcp6_conn_close()
 *  호출하는 함수 : memset(), htonl(), htons(), net_proto_tcp6_write()
 */
int net_proto_tcp6_send_ctrl (proto_tcp6_conn_t *conn, unsigned char flags)
{
	if (!conn || !conn->netif)
		return 0;

	proto_tcp_t tcp;
	memset (&tcp, 0, sizeof (tcp));
	tcp.port_source = conn->port_source;
	tcp.port_dest = conn->port_dest;
	tcp.seq = htonl (conn->seq);
	tcp.ack = htonl (conn->ack);
	tcp.data_offset = 5;
	tcp.flags = flags;
	tcp.window = htons (16384);

	return net_proto_tcp6_write (conn->netif, conn->ip_dest, &tcp, 0, 0);
}

/**
 *  받은 TCP 조각 처리
 *
 *  기능   : Incoming TCPv6 segment handler
 *           검사 합을 확인하고, 주인 연결을 찾아 상태에 따라 처리한다. 순서가 맞는 자료만 받는다
 *  입력   : packet (packet_t*) - 이더넷 머리 (보낸 쪽과 받는 쪽의 하드웨어 주소)
 *           ip (proto_ipv6_t*) - IPv6 머리
 *           buf (char*) - TCP 머리와 자료
 *           len (unsigned) - 바이트 수
 *           flags (unsigned) - 쓰지 않는다
 *  반환   : unsigned - 1 처리함, 0 잘못된 조각
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_packet_handler() → net_proto_ipv6_handler() → net_proto_tcp6_handler()
 *  호출하는 곳 : net_proto_ipv6_handler(), net_proto_tun6_handler()
 *  호출하는 함수 : htonl(), net_proto_ipv6_network(), net_proto_ipv6_is_unspecified(), ndp_cache_add(), checksum16_ipv6(), net_proto_tcp6_conn_check(), tcp6_ensure_lock(), Lock(), net_proto_tcp6_backlog_add(), Unlock() 외 2개
 */
unsigned net_proto_tcp6_handler (packet_t *packet, proto_ipv6_t *ip, char *buf, unsigned len, unsigned flags)
{
	(void) flags;
	if (!packet || !ip || !buf || len < sizeof (proto_tcp_t))
		return 0;

	/* Passively learn on-link sender MAC */
	if (!net_proto_ipv6_network (ip->ip_source) && !net_proto_ipv6_is_unspecified (ip->ip_source))
		ndp_cache_add (packet->mac_source, ip->ip_source);

	proto_tcp_t *tcp = (proto_tcp_t *) buf;
	unsigned offset = (unsigned) tcp->data_offset * 4;
	if (offset < sizeof (proto_tcp_t) || offset > len)
		return 0;

	/* Verify TCPv6 checksum */
	if (checksum16_ipv6 (ip->ip_source, ip->ip_dest, buf, (int) len, NET_PROTO_IP_TYPE_TCP6) != 0)
		return 0;

	unsigned char ret = 0;
	proto_tcp6_conn_t *conn = net_proto_tcp6_conn_check (ip->ip_dest, tcp->port_dest,
		ip->ip_source, tcp->port_source, &ret);

	if (!conn || ret == 0)
		return 1;

	/* Incoming SYN to listening server socket */
	if (ret == 1) {
		// [비트] 확인이 없는 SYN = 새 연결 요청
		if ((tcp->flags & TCP_SYN) && !(tcp->flags & TCP_ACK)) {
			tcp6_ensure_lock ();
			Lock (&mutex_tcp6_accept);
			net_proto_tcp6_backlog_add (conn, ip->ip_source, tcp->port_source, tcp->seq);
			Unlock (&mutex_tcp6_accept);
		}
		return 1;
	}

	uint32_t seg_seq = ntohl (tcp->seq);
	uint32_t seg_ack = ntohl (tcp->ack);
	unsigned data_len = len - offset;

	/* 1. Handle RST immediately */
	// [비트] 상대가 연결을 끊었다
	if (tcp->flags & TCP_RST) {
		conn->remote_closed = 1;
		conn->state = PROTO_TCP_CONN_STATE_CLOSE;
		return 1;
	}

	/* 2. Handle SYN-ACK BEFORE generic ACK! */
	// [비트] SYN과 ACK = 우리의 연결 요청을 받아들였다
	if ((tcp->flags & TCP_SYN) && (tcp->flags & TCP_ACK)) {
		if (conn->state == PROTO_TCP_CONN_STATE_ESTABILISH) {
			conn->acked_seq = seg_ack;
			conn->seq = seg_ack;
			conn->ack = seg_seq + 1;
			net_proto_tcp6_send_ctrl (conn, TCP_ACK);
			conn->state = PROTO_TCP_CONN_STATE_ESTABILISHED;
		}
		return 1;
	}

	/* 3. Update ACK progress (applies to pure ACK AND piggybacked PSH+ACK!) */
	// [비트] 우리가 보낸 것을 어디까지 받았는지 알려 준다
	if (tcp->flags & TCP_ACK) {
		if ((int32_t) (seg_ack - conn->acked_seq) > 0)
			conn->acked_seq = seg_ack;
		if (conn->state == PROTO_TCP_CONN_STATE_WAIT &&
			(int32_t) (conn->acked_seq - conn->seq) >= 0) {
			conn->state = PROTO_TCP_CONN_STATE_READY;
		}
	}

	/* 4. Handle incoming payload data */
	int need_ack = 0;
	if (data_len > 0) {
		if (seg_seq == conn->ack) {
			tcp6_ensure_lock ();
			Lock (&mutex_tcp6_read_cache);
			net_proto_tcp6_read_cache (conn, buf + offset, data_len);
			Unlock (&mutex_tcp6_read_cache);
			conn->ack = seg_seq + data_len;
			need_ack = 1;
		} else if ((int32_t) (seg_seq - conn->ack) < 0) {
			/* Duplicate retransmission: re-ACK without duplicating data */
			need_ack = 1;
		}
	}

	/* 5. Handle FIN */
	// [비트] 상대가 보내기를 끝냈다
	if (tcp->flags & TCP_FIN) {
		if (seg_seq + data_len == conn->ack)
			conn->ack++;
		conn->remote_closed = 1;
		need_ack = 1;
	}

	if (need_ack)
		net_proto_tcp6_send_ctrl (conn, TCP_ACK);

	return 1;
}

/**
 *  받은 자료를 앱이 읽을 때까지 모아 두기
 *
 *  입력   : conn (proto_tcp6_conn_t*) - 연결
 *           data (char*) - 자료
 *           len (unsigned) - 바이트 수
 *  반환   : int - 모아 둔 바이트 수, 실패하면 -1
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_packet_handler() → net_proto_ipv6_handler() → net_proto_tcp6_handler() → net_proto_tcp6_read_cache()
 *  호출하는 곳 : net_proto_tcp6_handler()
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), memcpy()
 */
int net_proto_tcp6_read_cache (proto_tcp6_conn_t *conn, char *data, unsigned len)
{
	if (!data || !conn || !len)
		return 0;

	if (!conn->data || conn->len == 0) {
		conn->data = (char *) NEW (len + 1);
		if (!conn->data)
			return -1;
		memcpy (conn->data, data, len);
		conn->offset = 0;
		conn->len = len;
	} else {
		unsigned unread = conn->len - conn->offset;
		char *newdata = (char *) NEW (unread + len + 1);
		if (!newdata)
			return -1;
		if (unread > 0)
			memcpy (newdata, conn->data + conn->offset, unread);
		memcpy (newdata + unread, data, len);
		DEL (conn->data);
		conn->data = newdata;
		conn->offset = 0;
		conn->len = unread + len;
	}

	conn->data[conn->len] = '\0';
	return (int) conn->len;
}

/**
 *  IPv6와 TCP 머리를 붙여 보내기
 *
 *  기능   : 상대의 하드웨어 주소를 모르면 물어보고 최대 0.4초 기다린다
 *  입력   : eth (netif_t*) - 네트워크 장치
 *           dest (net_ipv6) - 받는 쪽 IPv6 주소
 *           tcp (proto_tcp_t*) - TCP 머리
 *           data (char*) - 자료
 *           len (unsigned) - 바이트 수
 *  반환   : int - 보낸 바이트 수, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp6_connect() → net_proto_tcp6_write()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_tcp6_connect() → net_proto_tcp6_write()
 *  호출하는 곳 : net_proto_tcp6_connect(), net_proto_tcp6_send(), net_proto_tcp6_send_ctrl(), net_proto_tcp6_conn_estabilish(), net_proto_tcp6_conn_invite()
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), tun6_addr_get(), ndp_cache_get(), ndp_send_nbrequest(), Sleep(), arp_cache_get(), arp_send_request(), memset(), memcpy() 외 4개
 */
int net_proto_tcp6_write (netif_t *eth, net_ipv6 dest, proto_tcp_t *tcp, char *data, unsigned len)
{
	if (!eth || !eth->dev || !tcp)
		return 0;
	if (len && !data)
		return 0;

	mac_addr_t mac_dest;
	if (!tun6_addr_get ()) {
		unsigned get = ndp_cache_get (dest, &mac_dest);
		if (!get) {
			ndp_send_nbrequest (eth, dest);
			for (unsigned i = 0; i < 40; i++) {
				get = ndp_cache_get (dest, &mac_dest);
				if (get)
					break;
				if (i == 20)
					ndp_send_nbrequest (eth, dest);
				Sleep (10);
			}
			if (!get)
				return 0;
		}
	} else {
		net_ipv4 tunnel = tun6_addr_get ();
		unsigned get = arp_cache_get (tunnel, &mac_dest);
		if (!get) {
			arp_send_request (eth, tunnel);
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

	unsigned l = (unsigned) tcp->data_offset * 4;
	if (l < 20)
		l = 20;
	if (l + len > NET_PACKET_MTU - sizeof (proto_ipv6_t))
		return 0;

	packet_t packet;
	memset (&packet, 0, sizeof (packet_t));
	memcpy (&packet.mac_source, eth->dev->dev_addr, 6);
	memcpy (&packet.mac_dest, mac_dest, 6);
	packet.type = NET_PACKET_TYPE_IPV6;

	proto_ipv6_t ip;
	memset (&ip, 0, sizeof (proto_ipv6_t));
	ip.ver = 0x60;
	ip.tclass = 0;
	ip.flabel = 0;
	ip.pl_len = swap16 ((unsigned short) (l + len));
	ip.nhead = NET_PROTO_IP_TYPE_TCP6;
	ip.hop = 64;

	net_proto_ipv6_select_src (eth, dest, ip.ip_source);
	memcpy (ip.ip_dest, dest, sizeof (net_ipv6));

	char *buf_tcp = (char *) NEW (l + len);
	if (!buf_tcp)
		return 0;

	memcpy (buf_tcp, (char *) tcp, l);
	if (len)
		memcpy (buf_tcp + l, data, len);

	proto_tcp_t *tcp_ = (proto_tcp_t *) buf_tcp;
	tcp_->checksum = 0;
	tcp_->checksum = checksum16_ipv6 (ip.ip_source, ip.ip_dest, buf_tcp,
		(int) (l + len), NET_PROTO_IP_TYPE_TCP6);

	unsigned ret;
	if (!tun6_addr_get ())
		ret = net_proto_ipv6_send (eth, &packet, &ip, buf_tcp, l + len);
	else
		ret = net_proto_tun6_send (eth, &packet, &ip, buf_tcp, l + len);

	DEL (buf_tcp);
	return (int) ret;
}

/**
 *  연결 요청(SYN) 보내기
 *
 *  입력   : conn (proto_tcp6_conn_t*) - 연결
 *           eth (netif_t*) - 네트워크 장치
 *           ip_dest (net_ipv6) - 받는 쪽의 IP 주소
 *           port_dest (net_port) - 받는 쪽의 포트
 *  반환   : int - 1 보냄, 0 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp6_connect() → net_proto_tcp6_conn_estabilish()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_tcp6_connect() → net_proto_tcp6_conn_estabilish()
 *  호출하는 곳 : net_proto_tcp6_connect()
 *  호출하는 함수 : htons(), netif_port_get(), net_proto_tcp6_conn_set(), memset(), htonl(), net_proto_tcp6_write()
 */
int net_proto_tcp6_conn_estabilish (proto_tcp6_conn_t *conn, netif_t *eth, net_ipv6 ip_dest, net_port port_dest)
{
	if (!conn || !eth)
		return 0;

	net_port sport = htons (netif_port_get ());
	net_proto_tcp6_conn_set (conn, eth, sport, ip_dest, port_dest);

	proto_tcp_t tcp;
	memset (&tcp, 0, sizeof (tcp));
	tcp.port_source = conn->port_source;
	tcp.port_dest = conn->port_dest;
	tcp.seq = htonl (conn->seq);
	tcp.ack = 0;
	tcp.data_offset = 5;
	tcp.flags = TCP_SYN;
	tcp.window = htons (16384);

	conn->seq++;
	conn->state = PROTO_TCP_CONN_STATE_ESTABILISH;

	int ret = net_proto_tcp6_write (eth, ip_dest, &tcp, 0, 0);
	return ret ? 1 : 0;
}

/**
 *  "보내기 끝"을 보내고 상대의 답을 잠깐 기다린 뒤 연결 지우기
 *
 *  입력   : conn (proto_tcp6_conn_t*) - 연결
 *  반환   : int - 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_closesocket() → sclose() → net_proto_tcp6_close() → net_proto_tcp6_conn_close()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → sclose() → net_proto_tcp6_close() → net_proto_tcp6_conn_close()
 *  호출하는 곳 : net_proto_tcp6_close()
 *  호출하는 함수 : net_proto_tcp6_send_ctrl(), GetTickCount(), Sleep(), net_proto_tcp6_conn_del()
 */
int net_proto_tcp6_conn_close (proto_tcp6_conn_t *conn)
{
	if (!conn)
		return 0;

	if (!conn->bind &&
		(conn->state == PROTO_TCP_CONN_STATE_ESTABILISHED ||
		 conn->state == PROTO_TCP_CONN_STATE_READY ||
		 conn->state == PROTO_TCP_CONN_STATE_WAIT)) {
		// [비트] TCP_FIN, TCP_ACK 표시를 함께 쓴다
		net_proto_tcp6_send_ctrl (conn, TCP_FIN | TCP_ACK);
		conn->seq++;
		conn->state = PROTO_TCP_CONN_STATE_CLOSE;

		unsigned long stime = GetTickCount ();
		while (!conn->remote_closed && (GetTickCount () - stime) < 250)
			Sleep (1);
	}

	net_proto_tcp6_conn_del (conn);
	return 0;
}

/**
 *  들어온 연결 요청에 SYN+ACK로 답하기
 *
 *  기능   : Server SYN-ACK reply
 *  입력   : conn (proto_tcp6_conn_t*) - 연결
 *           ip (net_ipv6) - 상대의 IPv6 주소
 *           port (net_port) - 상대의 포트
 *           seq (unsigned) - 상대의 순서 번호
 *  반환   : int - 보낸 바이트 수, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_accept() → accept() → net_proto_tcp6_accept() → net_proto_tcp6_conn_invite()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] SVR() → accept() → net_proto_tcp6_accept() → net_proto_tcp6_conn_invite()
 *  호출하는 곳 : net_proto_tcp6_accept()
 *  호출하는 함수 : htonl(), memset(), htons(), net_proto_tcp6_write()
 */
int net_proto_tcp6_conn_invite (proto_tcp6_conn_t *conn, net_ipv6 ip, net_port port, unsigned seq)
{
	if (!conn)
		return 0;

	proto_tcp6_seq += 64;

	proto_tcp_t tcp;
	memset (&tcp, 0, sizeof (tcp));
	tcp.port_source = conn->port_source;
	tcp.port_dest = port;
	tcp.seq = htonl (proto_tcp6_seq);
	tcp.ack = htonl (ntohl (seq) + 1);
	tcp.data_offset = 5;
	// [비트] TCP_SYN, TCP_ACK 표시를 함께 쓴다
	tcp.flags = TCP_SYN | TCP_ACK;
	tcp.window = htons (16384);

	proto_tcp6_seq++;

	int ret = net_proto_tcp6_write (conn->netif, ip, &tcp, 0, 0);
	return ret > 0 ? 1 : -1;
}

/**
 *  연결을 하나 만들어 목록에 넣기
 *
 *  기능   : Create new TCPv6 connection (MUST return 0 on success for socket()!)
 *  입력   : fd (fd_t*) - 소켓의 번호표
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_socket() → socket() → net_proto_tcp6_socket() → net_proto_tcp6_conn_add()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → socket() → net_proto_tcp6_socket() → net_proto_tcp6_conn_add()
 *  호출하는 곳 : net_proto_tcp6_socket(), net_proto_tcp6_accept()
 *  호출하는 함수 : AllocateMemory(), errno_set(), memset()
 */
int net_proto_tcp6_conn_add (fd_t *fd)
{
	if (!fd)
		return -1;

	proto_tcp6_conn_t *conn = (proto_tcp6_conn_t *) NEW (sizeof (proto_tcp6_conn_t));
	if (!conn) {
		errno_set (ENOMEM);
		return -1;
	}

	memset (conn, 0, sizeof (proto_tcp6_conn_t));
	conn->fd = (unsigned short) fd->id;

	conn->next = &proto_tcp6_conn_list;
	conn->prev = proto_tcp6_conn_list.prev;
	conn->prev->next = conn;
	conn->next->prev = conn;

	return 0;
}

/**
 *  연결의 양쪽 주소와 처음 순서 번호 정하기
 *
 *  입력   : conn (proto_tcp6_conn_t*) - 연결
 *           eth (netif_t*) - 네트워크 장치
 *           port_source (net_port) - 보내는 쪽의 포트
 *           ip_dest (net_ipv6) - 받는 쪽의 IP 주소
 *           port_dest (net_port) - 받는 쪽의 포트
 *  반환   : int - 1 성공, 0 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_bind() → bind() → net_proto_tcp6_bind() → net_proto_tcp6_conn_set()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] SVR() → bind() → net_proto_tcp6_bind() → net_proto_tcp6_conn_set()
 *  호출하는 곳 : net_proto_tcp6_bind(), net_proto_tcp6_accept(), net_proto_tcp6_conn_estabilish()
 *  호출하는 함수 : FreeMemory(), memcpy(), memset(), net_proto_ipv6_select_src(), _rand32()
 */
int net_proto_tcp6_conn_set (proto_tcp6_conn_t *conn, netif_t *eth, net_port port_source, net_ipv6 ip_dest, net_port port_dest)
{
	if (!conn || !eth)
		return 0;

	if (ip_dest)
		memcpy (conn->ip_dest, ip_dest, sizeof (net_ipv6));
	else
		memset (conn->ip_dest, 0, sizeof (net_ipv6));

	net_proto_ipv6_select_src (eth, conn->ip_dest, conn->ip_source);

	conn->port_source = port_source;
	conn->port_dest = port_dest;

	conn->seq = _rand32 ();
	conn->acked_seq = conn->seq;
	conn->ack = 0;
	conn->state = PROTO_TCP_CONN_STATE_ESTABILISH;
	conn->remote_closed = 0;
	conn->netif = eth;

	if (conn->data) {
		DEL (conn->data);
		conn->data = 0;
	}
	conn->offset = 0;
	conn->len = 0;

	return 1;
}

/**
 *  연결을 목록에서 빼고 지우기
 *
 *  입력   : conn (proto_tcp6_conn_t*) - 연결
 *  반환   : unsigned - 1 성공, 0 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_closesocket() → sclose() → net_proto_tcp6_close() → net_proto_tcp6_conn_close() → net_proto_tcp6_conn_del()
 *           또는 부트로더 → START → Main() → … → dhcp_config_if() → sclose() → net_proto_tcp6_close() → net_proto_tcp6_conn_close() → net_proto_tcp6_conn_del()
 *  호출하는 곳 : net_proto_tcp6_conn_close()
 *  호출하는 함수 : FreeMemory(), tcp6_ensure_lock(), Lock(), Unlock()
 */
unsigned net_proto_tcp6_conn_del (proto_tcp6_conn_t *conn)
{
	if (!conn)
		return 0;

	tcp6_ensure_lock ();
	Lock (&mutex_tcp6_read_cache);

	conn->state = PROTO_TCP_CONN_STATE_DISCONNECTED;
	if (conn->data) {
		DEL (conn->data);
		conn->data = 0;
	}
	conn->len = 0;
	conn->offset = 0;

	conn->next->prev = conn->prev;
	conn->prev->next = conn->next;

	Unlock (&mutex_tcp6_read_cache);

	DEL (conn);
	return 1;
}

/**
 *  받은 조각의 주인 연결 찾기
 *
 *  입력   : ip_dest (net_ipv6) - 받는 쪽의 IP 주소
 *           port_dest (net_port) - 받는 쪽의 포트
 *           ip_src (net_ipv6) - 보낸 쪽의 IP 주소
 *           port_src (net_port) - 보낸 쪽의 포트
 *  출력   : ret (unsigned char*) - 1 = 기다리는 소켓, 2 = 연결된 소켓, 0 = 없음
 *  반환   : proto_tcp6_conn_t* - 연결, 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_packet_handler() → net_proto_ipv6_handler() → net_proto_tcp6_handler() → net_proto_tcp6_conn_check()
 *  호출하는 곳 : net_proto_tcp6_handler()
 *  호출하는 함수 : net_proto_ipv6_is_unspecified(), net_proto_ipv6_cmp(), net_proto_ipv6_is_local_addr()
 */
proto_tcp6_conn_t *net_proto_tcp6_conn_check (net_ipv6 ip_dest, net_port port_dest, net_ipv6 ip_src, net_port port_src, unsigned char *ret)
{
	*ret = 0;
	proto_tcp6_conn_t *conn;
	proto_tcp6_conn_t *listen_conn = NULL;

	for (conn = proto_tcp6_conn_list.next; conn != &proto_tcp6_conn_list; conn = conn->next) {
		if (conn->port_source != port_dest)
			continue;

		int local_match = net_proto_ipv6_is_unspecified (conn->ip_source) ||
			net_proto_ipv6_cmp (conn->ip_source, ip_dest) ||
			(conn->netif && net_proto_ipv6_is_local_addr (conn->netif, ip_dest));
		if (!local_match)
			continue;

		if (!conn->bind && net_proto_ipv6_cmp (conn->ip_dest, ip_src) && conn->port_dest == port_src) {
			*ret = 2;
			return conn;
		}
		if (conn->bind) {
			listen_conn = conn;
		}
	}

	if (listen_conn) {
		*ret = 1;
		return listen_conn;
	}

	return NULL;
}

/**
 *  소켓 번호로 연결 찾기
 *
 *  입력   : fd (int) - 소켓 번호
 *  반환   : proto_tcp6_conn_t* - 연결, 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp6_connect() → net_proto_tcp6_conn_find()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_tcp6_connect() → net_proto_tcp6_conn_find()
 *  호출하는 곳 : net_proto_tcp6_connect(), net_proto_tcp6_send(), net_proto_tcp6_recv(), net_proto_tcp6_close(), net_proto_tcp6_fcntl(), net_proto_tcp6_bind(), net_proto_tcp6_listen(), net_proto_tcp6_accept(), net_proto_tcp6_select()
 */
proto_tcp6_conn_t *net_proto_tcp6_conn_find (int fd)
{
	proto_tcp6_conn_t *conn;
	for (conn = proto_tcp6_conn_list.next; conn != &proto_tcp6_conn_list; conn = conn->next) {
		if (conn->fd == (unsigned short) fd)
			return conn;
	}
	return 0;
}

/**
 *  들어온 연결 요청을 줄에 넣기
 *
 *  입력   : conn (proto_tcp6_conn_t*) - 연결
 *           ip (net_ipv6) - 상대의 IPv6 주소
 *           port (net_port) - 상대의 포트
 *           seq (unsigned) - 상대의 순서 번호
 *  반환   : int - 기다리는 소켓의 번호, 실패하면 0
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_packet_handler() → net_proto_ipv6_handler() → net_proto_tcp6_handler() → net_proto_tcp6_backlog_add()
 *  호출하는 곳 : net_proto_tcp6_handler()
 *  호출하는 함수 : AllocateMemory(), memcpy()
 */
int net_proto_tcp6_backlog_add (proto_tcp6_conn_t *conn, net_ipv6 ip, net_port port, unsigned seq)
{
	if (!conn)
		return 0;

	proto_tcp6_backlog_t *backlog = (proto_tcp6_backlog_t *) NEW (sizeof (proto_tcp6_backlog_t));
	if (!backlog)
		return 0;

	backlog->conn = conn;
	memcpy (backlog->ip, ip, sizeof (net_ipv6));
	backlog->port = port;
	backlog->seq = seq;

	backlog->next = &proto_tcp6_backlog_list;
	backlog->prev = proto_tcp6_backlog_list.prev;
	backlog->prev->next = backlog;
	backlog->next->prev = backlog;

	return conn->fd;
}

/**
 *  TCP(IPv6) 준비
 *
 *  입력   : 없음
 *  반환   : unsigned - 1
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → init_net_proto_tcp6()
 *  호출하는 곳 : init_packet()
 *  호출하는 함수 : tcp6_ensure_lock()
 */
unsigned init_net_proto_tcp6 ()
{
	proto_tcp6_conn_list.next = &proto_tcp6_conn_list;
	proto_tcp6_conn_list.prev = &proto_tcp6_conn_list;

	proto_tcp6_backlog_list.next = &proto_tcp6_backlog_list;
	proto_tcp6_backlog_list.prev = &proto_tcp6_backlog_list;

	proto_tcp6_seq = 0x10000;
	tcp6_ensure_lock ();
	return 1;
}
