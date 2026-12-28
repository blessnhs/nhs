/**
 *  파일 : NETPROTOCOL/tcp.c
 *
 *  전체 기능 : TCP (IPv4): 순서와 빠짐이 없는 연결. 웹, 메일, 파일 전송이 모두 이것을 쓴다
 *    호출하는 쪽은 둘이다: 앱의 태스크(connect, send, recv, close)와 네트워크 태스크(받은 조각, 타이머, 밀린 확인 응답)
 *    연결의 상태는 모두 mutex_tcp로 지키며, 잠근 채로 자지 않는다
 *    받기: 4MB 창, 순서가 어긋난 조각은 따로 모아 두었다가 이어 붙이고, 무엇이 왔는지 SACK으로 알려 준다
 *    보내기: 상대가 받을 수 있는 양(창)과 길이 견디는 양(혼잡 창) 안에서 보내고, 잃어버린 조각만 골라 다시 보낸다
 *    연결 상태: INITIAL → (connect) SYN_SENT 또는 (listen) SYN_RECEIVED → OPEN → FIN… → CLOSED
 *
 *  이 파일을 쓰는 곳 : NETPROTOCOL/socket.c, NETPROTOCOL/packet.c, WIN32/Win32API.c, NETPROTOCOL/tcp6.c, NETPROTOCOL/if.c, NETPROTOCOL/ip.c
 */
/*
 *  TCP over IPv4
 *
 *  Contexts: application tasks (connect/send/recv/accept/close) and the network task
 *  (HandleIPPacket, timer, ACK flush). All connection state is protected by mutex_tcp, which is
 *  recursive. Nothing sleeps while holding it.
 *
 *  Receive: 4MB window (window scaling), out-of-order queue, SACK blocks.
 *  Send:    sliding window, slow start / congestion avoidance, fast retransmit by SACK, RTT based timeout.
 *           After a loss the rate goes back to what really arrived (Westwood), not blindly to half.
 */
#include "eth.h"
#include "net.h"
#include "if.h"
#include "packet.h"
#include "ip.h"
#include "tcp.h"
#include "checksum.h"
#include "socket.h"
#include "../Synchronization.h"
#include "../Errno.h"
#include "fd.h"
#include "file.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Types.h"
#include "arp.h"
#include "../Task.h"

#define SEQ_LT(a, b)	((int32_t) ((a) - (b)) < 0)
#define SEQ_LE(a, b)	((int32_t) ((a) - (b)) <= 0)
#define MIN_U(a, b)	((a) < (b) ? (a) : (b))
#define MAX_U(a, b)	((a) > (b) ? (a) : (b))

#define POOL_MAX		1024	/* Free segment buffers kept for reuse (2KB each) */
#define CONNECT_TIMEOUT		3000
#define RECV_TIMEOUT		3000
#define SEND_STALL_TIMEOUT	10000	/* Give up when the peer accepts nothing for this long */
#define LINGER_TIMEOUT		15000	/* Delivering data after close() */
#define TIME_WAIT		1000

static proto_tcp_conn_t proto_tcp_conn_list;
static MUTEX mutex_tcp;
static TCPPacket *g_pool;
static int g_pool_count;
static unsigned g_ack_pending;		/* Connections with a delayed ACK */

/* Traffic to this computer itself never reaches a network card: the network task hands it back */
#define LOOP_MAX		2048
typedef struct loop_frame {
	struct loop_frame *next;
	net_ipv4 source, dest;
	unsigned size;
	uint8_t data[];
} loop_frame_t;
static netif_t g_loop;			/* Not in netif_list, has no device */
static loop_frame_t *g_loop_first, *g_loop_last;
static volatile int g_loop_count;

/* ==========================================================================
 *  Helpers
 * ========================================================================== */
/**
 *  예측하기 어려운 32비트 수
 *
 *  기능   : 처음 한 번은 CPU 시계로 시작 값을 정하고, 그 뒤로는 비트를 밀고 섞어서 만든다
 *  입력   : 없음
 *  반환   : unsigned int - 수
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_netif() → _rand14() → _rand32()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect() → conn_start() → _rand32()
 *  호출하는 곳 : _rand14(), conn_start(), net_proto_tcp6_conn_set()
 *  호출하는 함수 : GetTickCount()
 */
unsigned int _rand32 (void)
{
	static unsigned int next = 0;
	if (next == 0) {
		/* The tick is about the same after every boot; the cycle counter is not */
		unsigned int low, high;
		__asm__ volatile ("rdtsc" : "=a" (low), "=d" (high));
		// [비트] CPU 시계의 위아래와 부팅한 뒤의 시간을 XOR로 섞는다
		next = (unsigned int) GetTickCount () ^ low ^ (high * 0x9E3779B1U) ^ 0x5A3C19F7U;
		if (next == 0)
			next = 0x12345678U;
	}
	// [비트] 오른쪽으로 한 비트 밀고, 밀려난 비트가 1이면 정한 무늬와 XOR한다
	next = (next >> 1) ^ (unsigned int) ((0 - (next & 1U)) & 0xd0000001U);
	return next;
}

/**
 *  0부터 16383까지의 수
 *
 *  입력   : 없음
 *  반환   : unsigned short - 수
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_netif() → _rand14()
 *  호출하는 곳 : init_netif()
 *  호출하는 함수 : _rand32()
 */
unsigned short _rand14 (void)
{
	// [비트] 아래 14비트만 쓴다
	return (unsigned short) (_rand32 () & 0x3fff);
}

/**
 *  조각 하나 만들기
 *
 *  기능   : The kernel heap searches a bitmap on every allocation, so segments are recycled here
 *           다 쓴 조각을 모아 두었다가 다시 쓴다(힙을 매번 뒤지지 않으려고)
 *  입력   : seq (uint32_t) - 자료의 첫 바이트가 갖는 순서 번호
 *           data (const void*) - 자료
 *           size (unsigned) - 자료의 바이트 수
 *           flags (uint8_t) - TCP 표시 (SYN = 연결 시작, ACK = 확인, FIN = 끝, RST = 끊기, PSH = 바로 넘기기)
 *  반환   : TCPPacket* - 조각, 메모리가 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect() → tcp_send_segment() → segment_new()
 *           또는 부트로더 → START → Main() → … → dhcp_config_if() → connect() → net_proto_tcp_connect() → tcp_send_segment() → segment_new()
 *  호출하는 곳 : tcp_send_segment(), handle_data()
 *  호출하는 함수 : AllocateMemory(), memcpy()
 */
static TCPPacket *segment_new (uint32_t seq, const void *data, unsigned size, uint8_t flags)
{
	TCPPacket *p = g_pool;
	if (p) {
		g_pool = p->next;
		g_pool_count--;
	} else {
		p = (TCPPacket *) NEW (sizeof (TCPPacket));
		if (!p)
			return NULL;
	}
	p->next = NULL;
	p->seq = seq;
	p->size = (uint16_t) size;
	p->flags = flags;
	p->resent = 0;
	p->sacked = 0;
	p->data = p->buf;
	if (size)
		memcpy (p->buf, data, size);
	return p;
}

/**
 *  조각 하나 돌려주기 (1024개까지는 모아 둔다)
 *
 *  입력   : p (TCPPacket*) - 조각(세그먼트) 또는 쓸 곳
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_recv() → recv() → net_proto_tcp_recv() → segment_free()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → recv() → net_proto_tcp_recv() → segment_free()
 *  호출하는 곳 : segment_free_all(), tcp_send_segment(), handle_ack(), deliver(), handle_data(), net_proto_tcp_recv()
 *  호출하는 함수 : FreeMemory()
 */
static void segment_free (TCPPacket *p)
{
	if (g_pool_count < POOL_MAX) {
		p->next = g_pool;
		g_pool = p;
		g_pool_count++;
	} else {
		DEL (p);
	}
}

/**
 *  이어진 조각 모두 돌려주기
 *
 *  입력   : p (TCPPacket*) - 조각(세그먼트) 또는 쓸 곳
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_closesocket() → sclose() → net_proto_tcp_close() → segment_free_all()
 *           또는 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_proto_tcp_timer() → tcp_abort() → segment_free_all()
 *  호출하는 곳 : conn_free(), tcp_abort(), net_proto_tcp_close()
 *  호출하는 함수 : segment_free()
 */
static void segment_free_all (TCPPacket *p)
{
	while (p) {
		TCPPacket *next = p->next;
		segment_free (p);
		p = next;
	}
}

/**
 *  조각의 다음 순서 번호
 *
 *  기능   : Sequence space used by a segment: payload plus one for SYN or FIN
 *  입력   : p (const TCPPacket*) - 조각(세그먼트) 또는 쓸 곳
 *  반환   : uint32_t - 자료의 길이를 더한 값. SYN과 FIN은 한 바이트로 센다
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect() → tcp_send_segment() → segment_end()
 *           또는 부트로더 → START → Main() → … → dhcp_config_if() → connect() → net_proto_tcp_connect() → tcp_send_segment() → segment_end()
 *  호출하는 곳 : tcp_send_segment(), read_sack(), recover_by_sack(), handle_ack()
 */
static uint32_t segment_end (const TCPPacket *p)
{
	// [비트] SYN이나 FIN이면 1을 더한다
	return p->seq + p->size + ((p->flags & (TCP_SYN | TCP_FIN)) ? 1 : 0);
}

/**
 *  연결을 하나 만들어 목록에 넣기
 *
 *  입력   : 없음
 *  반환   : proto_tcp_conn_t* - 연결, 메모리가 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_socket() → socket() → net_proto_tcp_socket() → conn_new()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → socket() → net_proto_tcp_socket() → conn_new()
 *  호출하는 곳 : tcp_incoming(), net_proto_tcp_socket()
 *  호출하는 함수 : AllocateMemory(), memset()
 */
static proto_tcp_conn_t *conn_new (void)
{
	proto_tcp_conn_t *conn = (proto_tcp_conn_t *) NEW (sizeof (proto_tcp_conn_t));
	if (!conn)
		return NULL;
	memset (conn, 0, sizeof (proto_tcp_conn_t));
	conn->next = &proto_tcp_conn_list;
	conn->prev = proto_tcp_conn_list.prev;
	conn->prev->next = conn;
	conn->next->prev = conn;
	return conn;
}

/**
 *  연결을 목록에서 빼고 메모리 돌려주기
 *
 *  입력   : conn (proto_tcp_conn_t*) - 연결
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_proto_tcp_timer() → conn_free()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_closesocket() → sclose() → net_proto_tcp_close() → conn_free()
 *  호출하는 곳 : tcp_incoming(), net_proto_tcp_timer(), net_proto_tcp_close()
 *  호출하는 함수 : FreeMemory(), segment_free_all()
 */
static void conn_free (proto_tcp_conn_t *conn)
{
	conn->next->prev = conn->prev;
	conn->prev->next = conn->next;
	if (conn->ack_pending)
		g_ack_pending--;
	segment_free_all (conn->rcv_first);
	segment_free_all (conn->ooo_first);
	segment_free_all (conn->snd_first);
	DEL (conn);
}

/**
 *  새 연결의 양쪽 주소와 처음 값 정하기
 *
 *  기능   : Reset both directions for a new connection
 *  입력   : conn (proto_tcp_conn_t*) - 연결
 *           netif (netif_t*) - 네트워크 장치
 *           local (net_ipv4) - 우리 쪽 IP 주소
 *           local_port (net_port) - 우리 쪽 포트
 *           remote (net_ipv4) - 상대의 IP 주소
 *           remote_port (net_port) - 상대의 포트
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect() → conn_start()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_tcp_connect() → conn_start()
 *  호출하는 곳 : tcp_incoming(), net_proto_tcp_connect()
 *  호출하는 함수 : _rand32(), GetTickCount()
 */
static void conn_start (proto_tcp_conn_t *conn, netif_t *netif, net_ipv4 local, net_port local_port,
	net_ipv4 remote, net_port remote_port)
{
	conn->netif = netif;
	conn->ip_source = local;
	conn->port_source = local_port;
	conn->ip_dest = remote;
	conn->port_dest = remote_port;
	// [비트] 처음 순서 번호를 예측할 수 없게 섞는다
	conn->snd_una = conn->snd_nxt = conn->recover = _rand32 () ^ ((uint32_t) GetTickCount () << 8);
	conn->mss = TCP_MSS_DEFAULT;
	conn->ssthresh = TCP_CWND_MAX;
	conn->rto = TCP_RTO_INIT;
	conn->rtx_tick = GetTickCount ();
}

/**
 *  소켓 번호로 연결 찾기
 *
 *  입력   : fd (int) - 소켓 번호
 *  반환   : proto_tcp_conn_t* - 연결, 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JgSockName() → net_proto_tcp_info() → conn_find_fd()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_tcp_connect() → conn_find_fd()
 *  호출하는 곳 : net_proto_tcp_connect(), tcp_send_data(), net_proto_tcp_ready(), net_proto_tcp_recv(), net_proto_tcp_close(), net_proto_tcp_fcntl(), net_proto_tcp_bind(), net_proto_tcp_listen() 외 3곳
 */
static proto_tcp_conn_t *conn_find_fd (int fd)
{
	proto_tcp_conn_t *conn;
	for (conn = proto_tcp_conn_list.next; conn != &proto_tcp_conn_list; conn = conn->next) {
		if (conn->fd == (unsigned short) fd && !conn->pending && !conn->orphan)
			return conn;
	}
	return NULL;
}

/**
 *  상대의 주소와 포트로 연결 찾기 (받은 조각의 주인)
 *
 *  입력   : remote (net_ipv4) - 상대의 IP 주소
 *           remote_port (net_port) - 상대의 포트
 *           local_port_host (net_port) - 우리 쪽 포트
 *  반환   : proto_tcp_conn_t* - 연결, 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_proto_tcp_loopback() → HandleIPPacket() → conn_find_peer()
 *  호출하는 곳 : HandleIPPacket()
 */
static proto_tcp_conn_t *conn_find_peer (net_ipv4 remote, net_port remote_port, net_port local_port_host)
{
	proto_tcp_conn_t *conn;
	for (conn = proto_tcp_conn_list.next; conn != &proto_tcp_conn_list; conn = conn->next) {
		if (!conn->bind && conn->port_source == local_port_host && conn->port_dest == remote_port &&
			conn->ip_dest == remote && conn->state != TCP_SOCKET_STATE_INITIAL)
			return conn;
	}
	return NULL;
}

/* ==========================================================================
 *  Output
 * ========================================================================== */
/**
 *  지금 더 받을 수 있는 바이트 수
 *
 *  입력   : conn (const proto_tcp_conn_t*) - 연결
 *  반환   : uint32_t - 바이트 수. 앱이 아직 읽지 않은 만큼 줄어든다
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_recv() → recv() → net_proto_tcp_recv() → receive_window()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → recv() → net_proto_tcp_recv() → receive_window()
 *  호출하는 곳 : tcp_output(), handle_data(), net_proto_tcp_recv()
 */
static uint32_t receive_window (const proto_tcp_conn_t *conn)
{
	// [비트] conn->rcv_scale비트만큼 올린다
	uint32_t limit = MIN_U ((uint32_t) TCP_RCVBUF, 65535U << conn->rcv_scale);
	uint32_t queued = conn->rcv_nxt - conn->rcv_read - (conn->remote_closed ? 1 : 0);
	return queued < limit ? limit - queued : 0;
}

/**
 *  16비트 수를 네트워크 순서로 쓰기
 *
 *  입력   : v (unsigned) - 수
 *  출력   : p (uint8_t*) - 쓸 곳
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_proto_tcp_timer() → tcp_resend_first() → tcp_output() → put16()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect() → tcp_send_segment() → tcp_output() → put16()
 *  호출하는 곳 : put32(), tcp_output()
 */
// [비트] 높은 바이트를 먼저 쓴다
static void put16 (uint8_t *p, unsigned v) { p[0] = (uint8_t) (v >> 8); p[1] = (uint8_t) v; }
/**
 *  32비트 수를 네트워크 순서로 쓰기
 *
 *  입력   : v (uint32_t) - 수
 *  출력   : p (uint8_t*) - 쓸 곳
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → net_proto_tcp_timer() → tcp_resend_first() → tcp_output() → put_sack() → put32()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect() → tcp_send_segment() → tcp_output() → put_sack() → put32()
 *  호출하는 곳 : put_sack()
 *  호출하는 함수 : put16()
 */
// [비트] 높은 16비트를 먼저 쓴다
static void put32 (uint8_t *p, uint32_t v) { put16 (p, v >> 16); put16 (p + 2, v & 0xffff); }
/**
 *  네트워크 순서의 16비트 수 읽기
 *
 *  입력   : p (const uint8_t*) - 읽을 곳
 *  반환   : uint32_t - 수
 *  콜스택 : 부트로더 → START → Main() → … → net_proto_tcp_loopback() → HandleIPPacket() → tcp_input() → parse_syn_options() → get16()
 *  호출하는 곳 : read_sack(), parse_syn_options()
 */
static uint32_t get16 (const uint8_t *p) { return ((uint32_t) p[0] << 8) | p[1]; }

/**
 *  "이런 조각들은 이미 왔다"는 SACK 옵션 만들기
 *
 *  기능   : SACK option: which out-of-order ranges have arrived, newest first (at most 3 blocks)
 *           가장 최근에 온 묶음부터 세 묶음까지 적는다
 *  입력   : conn (const proto_tcp_conn_t*) - 연결
 *  출력   : opt (uint8_t*) - 옵션을 쓸 곳
 *  반환   : unsigned - 옵션의 바이트 수, 알릴 것이 없으면 0
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_proto_tcp_timer() → tcp_resend_first() → tcp_output() → put_sack()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect() → tcp_send_segment() → tcp_output() → put_sack()
 *  호출하는 곳 : tcp_output()
 *  호출하는 함수 : put32()
 */
static unsigned put_sack (const proto_tcp_conn_t *conn, uint8_t *opt)
{
	unsigned blocks = 0;
	int pass;
	for (pass = 0; pass < 2; pass++) {
		const TCPPacket *p = conn->ooo_first;
		while (p && blocks < 3) {
			uint32_t start = p->seq, end = p->seq + p->size;
			while (p->next && SEQ_LE (p->next->seq, end)) {
				p = p->next;
				if (SEQ_LT (end, p->seq + p->size))
					end = p->seq + p->size;
			}
			int newest = SEQ_LE (start, conn->ooo_latest) && SEQ_LT (conn->ooo_latest, end);
			if (newest == (pass == 0)) {
				put32 (opt + 4 + blocks * 8, start);
				put32 (opt + 8 + blocks * 8, end);
				blocks++;
			}
			p = p->next;
		}
	}
	if (!blocks)
		return 0;
	opt[0] = opt[1] = 1;		/* NOP, NOP */
	opt[2] = 5;
	opt[3] = (uint8_t) (2 + blocks * 8);
	return 4 + blocks * 8;
}

/**
 *  이 컴퓨터 자신의 주소인가
 *
 *  입력   : ip (net_ipv4) - IP 주소
 *  반환   : int - 맞으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect() → is_own_address()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_tcp_connect() → is_own_address()
 *  호출하는 곳 : tcp_send_reset(), tcp_incoming(), net_proto_tcp_connect()
 */
static int is_own_address (net_ipv4 ip)
{
	netif_t *netif;
	// [비트] 첫 자리가 127이면 자기 자신이다
	if ((ip & 0xff) == IN_LOOPBACKNET)
		return 1;
	for (netif = netif_list.next; ip && netif != &netif_list; netif = netif->next) {
		if (netif->dev && netif->ip == ip)
			return 1;
	}
	return 0;
}

/**
 *  자기 자신에게 보내는 조각을 줄에 넣기
 *
 *  기능   : 랜카드로 나가지 않고, 네트워크 태스크가 곧바로 받은 것으로 처리한다
 *  입력   : source (net_ipv4) - 보내는 쪽 IP 주소
 *           dest (net_ipv4) - 받는 쪽 IP 주소
 *           tcp (proto_tcp_t*) - TCP 머리
 *           tcp_len (unsigned) - TCP 머리와 자료의 바이트 수
 *  반환   : int - 0 성공, -1 줄이 가득 참
 *  콜스택 : 부트로더 → START → Main() → … → net_proto_tcp_loopback() → HandleIPPacket() → tcp_send_reset() → frame_send() → loop_send()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect() → tcp_send_segment() → tcp_output() → frame_send() → loop_send()
 *  호출하는 곳 : frame_send()
 *  호출하는 함수 : AllocateMemory(), checksum16_tcp(), memcpy()
 */
static int loop_send (net_ipv4 source, net_ipv4 dest, proto_tcp_t *tcp, unsigned tcp_len)
{
	loop_frame_t *f;
	if (g_loop_count >= LOOP_MAX)
		return -1;
	f = (loop_frame_t *) NEW (sizeof (loop_frame_t) + tcp_len);
	if (!f)
		return -1;
	tcp->checksum = 0;
	tcp->checksum = checksum16_tcp (source, dest, tcp, (int) tcp_len);
	f->next = NULL;
	f->source = source;
	f->dest = dest;
	f->size = tcp_len;
	memcpy (f->data, tcp, tcp_len);
	if (g_loop_last)
		g_loop_last->next = f;
	else
		g_loop_first = f;
	g_loop_last = f;
	g_loop_count++;
	return 0;
}

/**
 *  이더넷과 IP 머리를 붙여 조각 보내기
 *
 *  기능   : 상대의 하드웨어 주소를 모르면 물어보고(ARP) 이번에는 보내지 않는다. 나중에 다시 보낸다
 *  입력   : netif (netif_t*) - 네트워크 장치
 *           source (net_ipv4) - 보내는 쪽 IP 주소
 *           dest (net_ipv4) - 받는 쪽 IP 주소
 *           frame (char*) - 앞의 34바이트를 비워 둔 버퍼. TCP 머리부터 들어 있다
 *           tcp_len (unsigned) - TCP 머리와 자료의 바이트 수
 *  반환   : int - 0 성공, -1 지금은 보내지 못함
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_proto_tcp_loopback() → HandleIPPacket() → tcp_send_reset() → frame_send()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect() → tcp_send_segment() → tcp_output() → frame_send()
 *  호출하는 곳 : tcp_output(), tcp_send_reset()
 *  호출하는 함수 : loop_send(), arp_cache_get(), arp_send_request(), memcpy(), memset(), htons(), checksum16(), checksum16_tcp(), net_packet_send2()
 */
static int frame_send (netif_t *netif, net_ipv4 source, net_ipv4 dest, char *frame, unsigned tcp_len)
{
	mac_addr_t mac;
	packet_t *eth = (packet_t *) frame;
	proto_ip_t *ip = (proto_ip_t *) (frame + 14);
	proto_tcp_t *tcp = (proto_tcp_t *) (frame + 34);
	unsigned total = 34 + tcp_len;

	if (netif == &g_loop)
		return loop_send (source, dest, tcp, tcp_len);
	if (!netif || !netif->dev)
		return -1;
	/* Never wait for ARP here: the network task that receives the answer may be the caller */
	if (!arp_cache_get (dest, &mac)) {
		arp_send_request (netif, dest);
		return -1;
	}

	memcpy (eth->mac_source, netif->dev->dev_addr, 6);
	memcpy (eth->mac_dest, mac, 6);
	eth->type = NET_PACKET_TYPE_IPV4;

	memset (ip, 0, sizeof (proto_ip_t));
	ip->ver = IP_PROTOCOL_VERSION_4;
	ip->head_len = 5;
	ip->total_len = htons ((unsigned short) (20 + tcp_len));
	ip->flags = 0x40;		/* Do not fragment */
	ip->ttl = IP_DEFAULT_TIME_TO_LIVE;
	ip->proto = IPPROTO_TCP;
	ip->ip_source = source;
	ip->ip_dest = dest;
	ip->checksum = checksum16 (ip, 20);

	tcp->checksum = 0;
	tcp->checksum = checksum16_tcp (source, dest, tcp, (int) tcp_len);

	if (total < 60) {		/* Ethernet minimum without FCS */
		memset (frame + total, 0, 60 - total);
		total = 60;
	}
	return net_packet_send2 (netif, frame, total) == total ? 0 : -1;
}

/**
 *  조각 하나를 만들어 보내기 (확인 번호, 창, 옵션을 채운다)
 *
 *  기능   : Send one segment. 0 = handed to the driver, -1 = could not send now.
 *  입력   : conn (proto_tcp_conn_t*) - 연결
 *           seq (uint32_t) - 자료의 첫 바이트가 갖는 순서 번호
 *           data (const void*) - 자료
 *           size (unsigned) - 바이트 수
 *           flags (uint8_t) - TCP 표시 (SYN = 연결 시작, ACK = 확인, FIN = 끝, RST = 끊기, PSH = 바로 넘기기)
 *  반환   : int - 0 드라이버에 넘김, -1 지금은 보내지 못함
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_proto_tcp_timer() → tcp_resend_first() → tcp_output()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect() → tcp_send_segment() → tcp_output()
 *  호출하는 곳 : tcp_ack_now(), tcp_send_segment(), tcp_resend_first(), recover_by_sack()
 *  호출하는 함수 : receive_window(), memset(), put16(), put_sack(), htons(), htonl(), memcpy(), frame_send()
 */
static int tcp_output (proto_tcp_conn_t *conn, uint32_t seq, const void *data, unsigned size, uint8_t flags)
{
	char frame[34 + 60 + TCP_MSS + 16];
	proto_tcp_t *tcp = (proto_tcp_t *) (frame + 34);
	uint8_t *opt = (uint8_t *) tcp + 20;
	unsigned opt_len = 0;
	uint32_t window = receive_window (conn), field;

	memset (tcp, 0, 20);
	// [비트] 연결을 시작하는 조각에만 최대 크기, SACK, 창 배율 옵션을 넣는다
	if (flags & TCP_SYN) {
		int reply = (flags & TCP_ACK) != 0;
		opt[0] = 2; opt[1] = 4; put16 (opt + 2, TCP_MSS);
		opt_len = 4;
		if (!reply || conn->sack_ok) {
			opt[opt_len] = opt[opt_len + 1] = 1; opt[opt_len + 2] = 4; opt[opt_len + 3] = 2;
			opt_len += 4;
		}
		if (!reply || conn->rcv_scale) {
			opt[opt_len] = 1; opt[opt_len + 1] = 3; opt[opt_len + 2] = 3; opt[opt_len + 3] = TCP_RCV_SCALE;
			opt_len += 4;
		}
		field = MIN_U (window, 65535U);		/* Never scaled in a SYN */
		conn->rcv_adv = conn->rcv_nxt + field;
	} else {
		if (conn->sack_ok && conn->ooo_first && size == 0)
			opt_len = put_sack (conn, opt);
		// [비트] 창의 크기는 16비트뿐이므로 약속한 배율만큼 줄여 보낸다
		field = MIN_U (window >> conn->rcv_scale, 65535U);
		conn->rcv_adv = conn->rcv_nxt + (field << conn->rcv_scale);
	}

	tcp->port_source = htons (conn->port_source);
	tcp->port_dest = conn->port_dest;
	tcp->seq = htonl (seq);
	// [비트] 확인하는 조각이면 다음에 받을 순서 번호를 넣는다
	tcp->ack = (flags & TCP_ACK) ? htonl (conn->rcv_nxt) : 0;
	tcp->data_offset = (unsigned char) (5 + opt_len / 4);
	tcp->flags = flags;
	tcp->window = htons ((unsigned short) field);
	if (size)
		memcpy (opt + opt_len, data, size);

	if (frame_send (conn->netif, conn->ip_source, conn->ip_dest, frame, 20 + opt_len + size) != 0)
		return -1;
	// [비트] TCP_ACK 표시가 있는지 확인한다
	if ((flags & TCP_ACK) && conn->ack_pending) {	/* Every segment carries the latest ACK */
		conn->ack_pending = 0;
		g_ack_pending--;
	}
	return 0;
}

/**
 *  확인 응답을 바로 보내기
 *
 *  입력   : conn (proto_tcp_conn_t*) - 연결
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_proto_tcp_flush_acks() → tcp_ack_now()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_recv() → recv() → net_proto_tcp_recv() → tcp_ack_now()
 *  호출하는 곳 : handle_data(), tcp_input(), net_proto_tcp_flush_acks(), net_proto_tcp_recv()
 *  호출하는 함수 : tcp_output()
 */
static void tcp_ack_now (proto_tcp_conn_t *conn)
{
	tcp_output (conn, conn->snd_nxt, NULL, 0, TCP_ACK);
}

/**
 *  조각을 보내고, 확인받을 때까지 "다시 보낼 목록"에 두기
 *
 *  기능   : Queue a segment for retransmission and send it. -1 = nothing was queued.
 *  입력   : conn (proto_tcp_conn_t*) - 연결
 *           data (const void*) - 자료
 *           size (unsigned) - 바이트 수
 *           flags (uint8_t) - TCP 표시 (SYN = 연결 시작, ACK = 확인, FIN = 끝, RST = 끊기, PSH = 바로 넘기기)
 *           must_queue (int) - 0이 아니면 지금 보내지 못해도 목록에 넣는다
 *  반환   : int - 0 넣음, -1 넣지 못함
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect() → tcp_send_segment()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_tcp_connect() → tcp_send_segment()
 *  호출하는 곳 : tcp_incoming(), net_proto_tcp_connect(), tcp_send_data(), net_proto_tcp_close()
 *  호출하는 함수 : segment_new(), tcp_output(), segment_free(), GetTickCount(), segment_end()
 */
static int tcp_send_segment (proto_tcp_conn_t *conn, const void *data, unsigned size, uint8_t flags, int must_queue)
{
	TCPPacket *p = segment_new (conn->snd_nxt, data, size, flags);
	if (!p)
		return -1;
	if (tcp_output (conn, p->seq, p->data, size, flags) != 0 && !must_queue) {
		segment_free (p);	/* Driver queue full: try again later instead of faking a loss */
		return -1;
	}
	if (!conn->snd_first)
		conn->rtx_tick = GetTickCount ();
	if (conn->snd_last)
		conn->snd_last->next = p;
	else
		conn->snd_first = p;
	conn->snd_last = p;
	conn->snd_nxt = segment_end (p);
	if (!conn->rtt_active) {
		conn->rtt_active = 1;
		conn->rtt_seq = conn->snd_nxt;
		conn->rtt_tick = GetTickCount ();
	}
	return 0;
}

/**
 *  아직 확인받지 못한 첫 조각을 다시 보내기
 *
 *  입력   : conn (proto_tcp_conn_t*) - 연결
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_proto_tcp_timer() → tcp_resend_first()
 *  호출하는 곳 : handle_ack(), tcp_input(), net_proto_tcp_timer()
 *  호출하는 함수 : GetTickCount(), tcp_output()
 */
static void tcp_resend_first (proto_tcp_conn_t *conn)
{
	TCPPacket *p = conn->snd_first;
	if (!p)
		return;
	p->resent = 1;
	p->resent_nxt = conn->snd_nxt;
	conn->rtt_active = 0;		/* Karn: never time a retransmitted segment */
	conn->rtx_tick = GetTickCount ();
	tcp_output (conn, p->seq, p->data, p->size, p->flags);
}

/**
 *  상대의 SACK 옵션을 읽어 이미 도착한 조각에 표시하기
 *
 *  기능   : Marks what the peer reports to have
 *  입력   : conn (proto_tcp_conn_t*) - 연결
 *           opt (const uint8_t*) - TCP 옵션의 시작
 *           end (const uint8_t*) - 옵션의 끝
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_proto_tcp_loopback() → HandleIPPacket() → tcp_input() → read_sack()
 *  호출하는 곳 : tcp_input()
 *  호출하는 함수 : get16(), segment_end()
 */
static void read_sack (proto_tcp_conn_t *conn, const uint8_t *opt, const uint8_t *end)
{
	while (opt < end && *opt != 0) {
		if (*opt == 1) {
			opt++;
			continue;
		}
		if (opt + 1 >= end || opt[1] < 2 || opt + opt[1] > end)
			return;
		if (opt[0] == 5) {
			const uint8_t *b;
			for (b = opt + 2; b + 8 <= opt + opt[1]; b += 8) {
				// [비트] 네 바이트를 합쳐 순서 번호 두 개(시작과 끝)를 얻는다
				uint32_t from = (uint32_t) get16 (b) << 16 | get16 (b + 2), to = (uint32_t) get16 (b + 4) << 16 | get16 (b + 6);
				TCPPacket *p;
				/* Also skips the report of a duplicate below the acknowledged part */
				if (!SEQ_LT (from, to) || SEQ_LT (from, conn->snd_una) || SEQ_LT (conn->snd_nxt, to))
					continue;
				for (p = conn->snd_first; p && SEQ_LT (p->seq, to); p = p->next) {
					if (!SEQ_LT (p->seq, from) && SEQ_LE (segment_end (p), to))
						p->sacked = 1;
				}
				if (!conn->sack_seen || SEQ_LT (conn->sack_high, to))
					conn->sack_high = to;
				conn->sack_seen = 1;
			}
		}
		opt += opt[1];
	}
}

/**
 *  잃어버린 조각을 혼잡 창이 허락하는 만큼 다시 보내기 (RFC 6675)
 *
 *  기능   : Sends lost segments again as far as the congestion window allows (RFC 6675)
 *  입력   : conn (proto_tcp_conn_t*) - 연결
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → net_proto_tcp_loopback() → HandleIPPacket() → tcp_input() → handle_ack() → recover_by_sack()
 *  호출하는 곳 : handle_ack()
 *  호출하는 함수 : segment_end(), tcp_output(), GetTickCount()
 */
static void recover_by_sack (proto_tcp_conn_t *conn)
{
	uint32_t mss = conn->mss, gone = 0, flight = conn->snd_nxt - conn->snd_una;
	TCPPacket *p;

	for (p = conn->snd_first; p; p = p->next) {
		uint32_t len = segment_end (p) - p->seq;
		/* Later data than this one's second copy has arrived: that one is lost as well */
		if (p->resent && !p->sacked && SEQ_LT (p->resent_nxt + 3 * mss, conn->sack_high))
			p->resent = 0;
		if (p->sacked || (!p->resent && SEQ_LT (p->seq, conn->sack_high)))
			gone += len;
	}
	for (p = conn->snd_first; p && SEQ_LT (p->seq, conn->sack_high); p = p->next) {
		uint32_t len = segment_end (p) - p->seq;
		if (p->sacked || p->resent)
			continue;
		if (flight - gone >= conn->cwnd && flight != gone)
			break;
		if (tcp_output (conn, p->seq, p->data, p->size, p->flags) != 0)
			break;
		p->resent = 1;
		p->resent_nxt = conn->snd_nxt;
		conn->rtt_active = 0;
		conn->rtx_tick = GetTickCount ();
		gone -= len;
	}
	conn->snd_gone = gone;
}

/**
 *  잃어버린 뒤에 계속할 창의 크기
 *
 *  기능   : Bytes that fit into the path at the measured rate; the window to continue with after a loss
 *  입력   : conn (const proto_tcp_conn_t*) - 연결
 *           flight (uint32_t) - 보냈지만 아직 확인받지 못한 바이트 수
 *  반환   : uint32_t - 바이트 수. 실제로 재 온 속도와 왕복 시간으로 정한다 (무조건 절반으로 줄이지 않는다)
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_proto_tcp_timer() → window_after_loss()
 *  호출하는 곳 : handle_ack(), net_proto_tcp_timer()
 */
static uint32_t window_after_loss (const proto_tcp_conn_t *conn, uint32_t flight)
{
	uint32_t path = MIN_U (conn->bw, (uint32_t) TCP_CWND_MAX) * MIN_U (MAX_U (conn->rtt_min, 1U), 1000U);
	return MAX_U (MAX_U (flight / 2, MIN_U (path, flight)), 2U * conn->mss);
}

/**
 *  확인받은 양으로 길의 속도 재기
 *
 *  입력   : conn (proto_tcp_conn_t*) - 연결
 *           acked (uint32_t) - 새로 확인받은 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → net_proto_tcp_loopback() → HandleIPPacket() → tcp_input() → handle_ack() → bandwidth_sample()
 *  호출하는 곳 : handle_ack()
 *  호출하는 함수 : GetTickCount()
 */
static void bandwidth_sample (proto_tcp_conn_t *conn, uint32_t acked)
{
	unsigned long now = GetTickCount (), span = now - conn->bw_tick;
	conn->bw_bytes += acked;
	if (span < MAX_U (conn->srtt, 50U))
		return;
	if (span < 2000) {
		uint32_t rate = (uint32_t) (conn->bw_bytes / span);
		conn->bw = conn->bw ? (3 * conn->bw + rate) / 4 : rate;
	}
	conn->bw_bytes = 0;
	conn->bw_tick = now;
}

/**
 *  조각을 잃어버린 것을 알았을 때: 되찾기를 시작한다
 *
 *  입력   : conn (proto_tcp_conn_t*) - 연결
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_proto_tcp_timer() → loss_noticed()
 *  호출하는 곳 : handle_ack(), net_proto_tcp_timer()
 */
static void loss_noticed (proto_tcp_conn_t *conn)
{
	TCPPacket *p;
	for (p = conn->snd_first; p; p = p->next)
		p->resent = 0;
	conn->recover = conn->snd_nxt;
	conn->recovering = 1;
}

/**
 *  주인이 없는 조각에 "그런 연결은 없다"(RST)고 답하기
 *
 *  기능   : Refuse a segment that belongs to no connection
 *  입력   : local (net_ipv4) - 우리 쪽 IP 주소
 *           remote (net_ipv4) - 상대의 IP 주소
 *           in (const proto_tcp_t*) - 받은 조각의 머리
 *           payload (unsigned) - 받은 자료의 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_proto_tcp_loopback() → HandleIPPacket() → tcp_send_reset()
 *  호출하는 곳 : tcp_input(), HandleIPPacket()
 *  호출하는 함수 : htonl(), is_own_address(), memset(), frame_send()
 */
static void tcp_send_reset (net_ipv4 local, net_ipv4 remote, const proto_tcp_t *in, unsigned payload)
{
	char frame[64];
	proto_tcp_t *tcp = (proto_tcp_t *) (frame + 34);
	netif_t *netif;
	for (netif = netif_list.next; netif != &netif_list; netif = netif->next) {
		if (netif->dev && netif->ip == local)
			break;
	}
	if (is_own_address (remote))
		netif = &g_loop;
	if (netif == &netif_list)
		return;
	memset (tcp, 0, 20);
	tcp->port_source = in->port_dest;
	tcp->port_dest = in->port_source;
	tcp->data_offset = 5;
	// [비트] 확인 번호가 있으면 그 번호로 답하고, 없으면 받은 만큼을 확인해 준다
	if (in->flags & TCP_ACK) {
		tcp->seq = in->ack;
		tcp->flags = TCP_RST;
	} else {
		// [비트] SYN이나 FIN도 한 바이트로 센다
		if (in->flags & (TCP_SYN | TCP_FIN))
			payload++;
		tcp->ack = htonl (ntohl (in->seq) + payload);
		tcp->flags = TCP_RST | TCP_ACK;
	}
	frame_send (netif, local, remote, frame, 20);
}

/* ==========================================================================
 *  Input
 * ========================================================================== */
/**
 *  연결을 끊긴 것으로 처리하기
 *
 *  입력   : conn (proto_tcp_conn_t*) - 연결
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_proto_tcp_timer() → tcp_abort()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect() → tcp_abort()
 *  호출하는 곳 : tcp_input(), net_proto_tcp_timer(), net_proto_tcp_connect()
 *  호출하는 함수 : GetTickCount(), segment_free_all()
 */
static void tcp_abort (proto_tcp_conn_t *conn)
{
	conn->state = TCP_SOCKET_STATE_CLOSED;
	conn->remote_closed = 1;
	conn->close_tick = GetTickCount () - TIME_WAIT;		/* Orphans are freed by the next timer */
	segment_free_all (conn->snd_first);
	conn->snd_first = conn->snd_last = NULL;
}

/**
 *  연결을 시작하는 조각의 옵션 읽기: 최대 크기, 창 배율, SACK
 *
 *  입력   : conn (proto_tcp_conn_t*) - 연결
 *           opt (const uint8_t*) - TCP 옵션의 시작
 *           end (const uint8_t*) - 옵션의 끝
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_proto_tcp_loopback() → HandleIPPacket() → tcp_input() → parse_syn_options()
 *  호출하는 곳 : tcp_input(), tcp_incoming()
 *  호출하는 함수 : get16()
 */
static void parse_syn_options (proto_tcp_conn_t *conn, const uint8_t *opt, const uint8_t *end)
{
	int scale = -1;
	conn->sack_ok = 0;
	while (opt < end && *opt != 0) {
		if (*opt == 1) {
			opt++;
			continue;
		}
		if (opt + 1 >= end || opt[1] < 2 || opt + opt[1] > end)
			break;
		if (opt[0] == 2 && opt[1] == 4) {
			unsigned mss = get16 (opt + 2);
			conn->mss = (unsigned short) (mss < 64 ? 64 : MIN_U (mss, (unsigned) TCP_MSS));
		} else if (opt[0] == 3 && opt[1] == 3) {
			scale = opt[2] > 14 ? 14 : opt[2];
		} else if (opt[0] == 4) {
			conn->sack_ok = 1;
		}
		opt += opt[1];
	}
	/* Scaling is used only when both sides ask for it */
	conn->snd_scale = scale >= 0 ? (unsigned char) scale : 0;
	conn->rcv_scale = scale >= 0 ? TCP_RCV_SCALE : 0;
	conn->cwnd = 10U * conn->mss;
}

/**
 *  왕복 시간을 재어 다시 보낼 때까지의 시간 정하기
 *
 *  입력   : conn (proto_tcp_conn_t*) - 연결
 *           rtt (unsigned) - 잰 시간 (ms)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → net_proto_tcp_loopback() → HandleIPPacket() → tcp_input() → handle_ack() → rtt_sample()
 *  호출하는 곳 : handle_ack()
 */
static void rtt_sample (proto_tcp_conn_t *conn, unsigned rtt)
{
	if (conn->rtt_min == 0 || rtt < conn->rtt_min)
		conn->rtt_min = rtt ? rtt : 1;
	if (conn->srtt == 0) {
		conn->srtt = rtt ? rtt : 1;
		conn->rttvar = rtt / 2;
	} else {
		unsigned diff = rtt > conn->srtt ? rtt - conn->srtt : conn->srtt - rtt;
		conn->rttvar = (3 * conn->rttvar + diff) / 4;
		conn->srtt = (7 * conn->srtt + rtt) / 8;
		if (conn->srtt == 0)
			conn->srtt = 1;
	}
	conn->rto = conn->srtt + 4 * conn->rttvar;
	if (conn->rto < TCP_RTO_MIN) conn->rto = TCP_RTO_MIN;
	if (conn->rto > TCP_RTO_MAX) conn->rto = TCP_RTO_MAX;
}

/**
 *  확인 응답 처리: 확인된 조각을 지우고, 창을 키우고, 잃어버린 조각을 찾는다
 *
 *  입력   : conn (proto_tcp_conn_t*) - 연결
 *           ack (uint32_t) - 상대가 확인한 순서 번호
 *           window (uint32_t) - 상대가 더 받을 수 있는 바이트 수
 *           pure (int) - 자료 없이 확인만 온 것이면 1
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_proto_tcp_loopback() → HandleIPPacket() → tcp_input() → handle_ack()
 *  호출하는 곳 : tcp_input()
 *  호출하는 함수 : GetTickCount(), rtt_sample(), bandwidth_sample(), segment_end(), segment_free(), recover_by_sack(), tcp_resend_first(), window_after_loss(), loss_noticed()
 */
static void handle_ack (proto_tcp_conn_t *conn, uint32_t ack, uint32_t window, int pure)
{
	uint32_t mss = conn->mss, flight = conn->snd_nxt - conn->snd_una;

	if (SEQ_LT (conn->snd_nxt, ack) || SEQ_LT (ack, conn->snd_una))
		return;			/* For data never sent, or an old duplicate */

	if (ack != conn->snd_una) {
		uint32_t acked = ack - conn->snd_una;
		TCPPacket *p;

		conn->snd_una = ack;
		conn->retries = 0;
		conn->dupacks = 0;
		conn->rtx_tick = GetTickCount ();
		if (conn->rtt_active && SEQ_LE (conn->rtt_seq, ack)) {
			conn->rtt_active = 0;
			rtt_sample (conn, (unsigned) (GetTickCount () - conn->rtt_tick));
		}
		bandwidth_sample (conn, acked);
		while ((p = conn->snd_first) != NULL && SEQ_LE (segment_end (p), ack)) {
			conn->snd_first = p->next;
			segment_free (p);
		}
		if (!p) {
			conn->snd_last = NULL;
		} else if (SEQ_LT (p->seq, ack)) {	/* Partly acknowledged */
			uint32_t cut = ack - p->seq;
			p->data += cut;
			p->size = (uint16_t) (p->size - cut);
			p->seq = ack;
		}

		if (conn->sack_seen && !SEQ_LT (ack, conn->sack_high))
			conn->sack_seen = 0;

		if (conn->recovering) {
			if (SEQ_LT (ack, conn->recover) && conn->sack_seen) {
				/* After a timeout the window starts at one segment and has to grow again */
				if (conn->cwnd < conn->ssthresh)
					conn->cwnd += MIN_U (acked, 8 * mss);
				recover_by_sack (conn);
			} else if (SEQ_LT (ack, conn->recover)) {
				conn->snd_gone = 0;
				tcp_resend_first (conn);	/* NewReno: the next hole is lost too */
				conn->cwnd = MAX_U (conn->cwnd > acked ? conn->cwnd - acked + mss : mss, 2 * mss);
			} else {
				conn->recovering = 0;
				conn->snd_gone = 0;
				conn->cwnd = conn->ssthresh;
			}
		} else if (conn->cwnd < conn->ssthresh) {
			conn->cwnd += MIN_U (acked, 8 * mss);
		} else {
			conn->cwnd += MAX_U (mss * MIN_U (acked, 8 * mss) / conn->cwnd, 1U);
		}
		if (conn->cwnd > TCP_CWND_MAX)
			conn->cwnd = TCP_CWND_MAX;
	} else if (pure && flight && window == conn->snd_wnd) {
		if (conn->recovering && conn->sack_seen) {
			recover_by_sack (conn);
		} else if (conn->recovering) {
			conn->cwnd = MIN_U (conn->cwnd + mss, (uint32_t) TCP_CWND_MAX);
		} else if (++conn->dupacks == 3) {
			conn->ssthresh = window_after_loss (conn, flight);
			loss_noticed (conn);
			if (conn->sack_seen) {
				conn->cwnd = conn->ssthresh;
				recover_by_sack (conn);
			} else {
				conn->cwnd = conn->ssthresh + 3 * mss;
				tcp_resend_first (conn);
			}
		}
	}
	conn->snd_wnd = window;
}

/**
 *  순서가 맞는 조각을 앱이 읽을 목록에 붙이기
 *
 *  기능   : Append an in-order segment. The caller guarantees seq <= rcv_nxt < end.
 *  입력   : conn (proto_tcp_conn_t*) - 연결
 *           p (TCPPacket*) - 조각(세그먼트) 또는 쓸 곳
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → net_proto_tcp_loopback() → HandleIPPacket() → tcp_input() → handle_data() → deliver()
 *  호출하는 곳 : handle_data()
 *  호출하는 함수 : segment_free()
 */
static void deliver (proto_tcp_conn_t *conn, TCPPacket *p)
{
	uint32_t skip = conn->rcv_nxt - p->seq;
	p->data += skip;
	p->size = (uint16_t) (p->size - skip);
	p->seq = conn->rcv_nxt;
	p->next = NULL;
	conn->rcv_nxt += p->size;
	if (conn->orphan) {		/* Nobody will read it */
		conn->rcv_read = conn->rcv_nxt;
		segment_free (p);
		return;
	}
	if (conn->rcv_last)
		conn->rcv_last->next = p;
	else
		conn->rcv_first = p;
	conn->rcv_last = p;
}

/**
 *  받은 자료 처리
 *
 *  기능   : 순서가 맞으면 바로 넘기고, 아니면 따로 모아 두고 확인 응답을 바로 보내 빠진 것을 알린다
 *  입력   : conn (proto_tcp_conn_t*) - 연결
 *           seq (uint32_t) - 자료의 첫 바이트가 갖는 순서 번호
 *           data (const uint8_t*) - 자료
 *           size (unsigned) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_proto_tcp_loopback() → HandleIPPacket() → tcp_input() → handle_data()
 *  호출하는 곳 : tcp_input()
 *  호출하는 함수 : receive_window(), tcp_ack_now(), segment_new(), deliver(), segment_free()
 */
static void handle_data (proto_tcp_conn_t *conn, uint32_t seq, const uint8_t *data, unsigned size)
{
	uint32_t end = seq + size;
	int urgent = 0;
	TCPPacket *p;

	if (SEQ_LE (end, conn->rcv_nxt) || !SEQ_LT (seq, conn->rcv_nxt + receive_window (conn) + 1)) {
		tcp_ack_now (conn);	/* Duplicate or outside the window: tell the peer where we are */
		return;
	}
	p = segment_new (seq, data, size, 0);
	if (!p)
		return;			/* The peer will send it again */

	if (SEQ_LE (seq, conn->rcv_nxt)) {
		deliver (conn, p);
		while ((p = conn->ooo_first) != NULL && SEQ_LE (p->seq, conn->rcv_nxt)) {
			conn->ooo_first = p->next;
			if (SEQ_LT (conn->rcv_nxt, p->seq + p->size))
				deliver (conn, p);
			else
				segment_free (p);
			urgent = 1;	/* A hole was filled: let the sender leave recovery */
		}
	} else {
		TCPPacket **at = &conn->ooo_first;
		while (*at && SEQ_LT ((*at)->seq, seq))
			at = &(*at)->next;
		if (*at && (*at)->seq == seq && (*at)->size >= size) {
			segment_free (p);
		} else {
			p->next = *at;
			*at = p;
		}
		conn->ooo_latest = seq;
		urgent = 1;		/* Duplicate ACK with SACK: triggers fast retransmit */
	}

	if (!conn->ack_pending)
		g_ack_pending++;
	if (++conn->ack_pending >= 4 || urgent || conn->ooo_first)
		tcp_ack_now (conn);
}

/**
 *  연결의 상태에 따라 받은 조각 처리하기
 *
 *  입력   : conn (proto_tcp_conn_t*) - 연결
 *           tcp (const proto_tcp_t*) - TCP 머리
 *           hdr_len (unsigned) - TCP 머리의 바이트 수
 *           size (unsigned) - 자료의 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_proto_tcp_loopback() → HandleIPPacket() → tcp_input()
 *  호출하는 곳 : HandleIPPacket()
 *  호출하는 함수 : htonl(), htons(), tcp_send_reset(), GetTickCount(), tcp_abort(), parse_syn_options(), handle_ack(), tcp_ack_now(), tcp_resend_first(), read_sack(), handle_data()
 */
static void tcp_input (proto_tcp_conn_t *conn, const proto_tcp_t *tcp, unsigned hdr_len, unsigned size)
{
	const uint8_t *data = (const uint8_t *) tcp + hdr_len;
	uint32_t seq = ntohl (tcp->seq), ack = ntohl (tcp->ack), window = ntohs (tcp->window);
	uint8_t flags = tcp->flags;

	if (conn->state == TCP_SOCKET_STATE_SYN_SENT) {
		// [비트] 연결을 시작하는 중에는 확인이 없는 조각을 무시한다
		if (!(flags & TCP_ACK))
			return;
		if (ack != conn->snd_nxt) {
			/* The peer still remembers an older connection with these ports. A reset clears
			 * it and the next SYN (sent by the timer) gets through. */
			// [비트] TCP_RST 표시가 없는지 확인한다
			if (!(flags & TCP_RST)) {
				tcp_send_reset (conn->ip_source, conn->ip_dest, tcp, size);
				conn->rtx_tick = GetTickCount () - conn->rto + 20;
			}
			return;
		}
		// [비트] 상대가 거절했다
		if (flags & TCP_RST) {
			tcp_abort (conn);		/* Connection refused */
			return;
		}
		// [비트] 연결을 받아들이는 표시(SYN)가 있어야 한다
		if (!(flags & TCP_SYN))
			return;
		conn->rcv_nxt = conn->rcv_read = seq + 1;
		parse_syn_options (conn, (const uint8_t *) tcp + 20, data);
		handle_ack (conn, ack, window, 0);
		conn->cwnd = 10U * conn->mss;
		conn->state = TCP_SOCKET_STATE_OPEN;
		tcp_ack_now (conn);
		return;
	}

	// [비트] 순서 번호가 창 안에 있을 때만 끊는다
	if (flags & TCP_RST) {
		/* Accept a reset only inside the window, otherwise anyone could guess one */
		if (!SEQ_LT (seq, conn->rcv_nxt) && SEQ_LE (seq, conn->rcv_nxt + TCP_RCVBUF))
			tcp_abort (conn);
		return;
	}
	if (conn->state == TCP_SOCKET_STATE_CLOSED)
		return;
	// [비트] 연결된 뒤에 온 SYN은 무시하거나 다시 답한다
	if (flags & TCP_SYN) {
		if (conn->state == TCP_SOCKET_STATE_SYN_RECEIVED)
			tcp_resend_first (conn);	/* Our SYN-ACK was lost */
		else
			tcp_ack_now (conn);		/* Our ACK of the SYN-ACK was lost */
		return;
	}
	// [비트] TCP_ACK 표시가 없는지 확인한다
	if (!(flags & TCP_ACK))
		return;
	if (conn->state == TCP_SOCKET_STATE_SYN_RECEIVED) {
		if (ack != conn->snd_nxt)
			return;
		conn->state = TCP_SOCKET_STATE_OPEN;	/* accept() can return it now */
	}

	if (conn->sack_ok && hdr_len > 20)
		read_sack (conn, (const uint8_t *) tcp + 20, data);
	// [비트] 상대의 창은 약속한 배율만큼 늘려서 본다
	handle_ack (conn, ack, window << conn->snd_scale, size == 0 && !(flags & TCP_FIN));

	while (size) {
		unsigned chunk = MIN_U (size, (unsigned) TCP_MSS);
		if (!conn->remote_closed)
			handle_data (conn, seq, data, chunk);
		seq += chunk;
		data += chunk;
		size -= chunk;
	}
	// [비트] 상대가 보내기를 끝냈다
	if (flags & TCP_FIN) {
		if (conn->remote_closed)
			tcp_ack_now (conn);
		conn->fin_seen = 1;
		conn->fin_seq = seq;
	}
	if (conn->fin_seen && !conn->remote_closed && conn->rcv_nxt == conn->fin_seq) {
		conn->rcv_nxt++;
		conn->remote_closed = 1;
		tcp_ack_now (conn);
	}
	if (conn->state == TCP_SOCKET_STATE_FIN_SENT && conn->remote_closed && conn->snd_una == conn->snd_nxt) {
		conn->state = TCP_SOCKET_STATE_CLOSED;
		conn->close_tick = GetTickCount ();
	}
}

/**
 *  기다리는 포트로 온 연결 요청에 바로 답하기 (accept를 기다리지 않는다)
 *
 *  기능   : A SYN for a listening port: answer right away so the client does not wait for accept()
 *  입력   : local (net_ipv4) - 우리 쪽 IP 주소
 *           remote (net_ipv4) - 상대의 IP 주소
 *           tcp (const proto_tcp_t*) - TCP 머리
 *           hdr_len (unsigned) - TCP 머리의 바이트 수
 *  반환   : int - 1 처리함, 0 그 포트에서 기다리는 소켓이 없음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_proto_tcp_loopback() → HandleIPPacket() → tcp_incoming()
 *  호출하는 곳 : HandleIPPacket()
 *  호출하는 함수 : htons(), htonl(), is_own_address(), conn_new(), conn_start(), parse_syn_options(), tcp_send_segment(), conn_free()
 */
static int tcp_incoming (net_ipv4 local, net_ipv4 remote, const proto_tcp_t *tcp, unsigned hdr_len)
{
	net_port port = ntohs (tcp->port_dest);
	proto_tcp_conn_t *conn, *listener = NULL;
	netif_t *netif, *found = NULL;
	unsigned waiting = 0;

	for (conn = proto_tcp_conn_list.next; conn != &proto_tcp_conn_list; conn = conn->next) {
		if (conn->bind && conn->port_source == port)
			listener = conn;
	}
	if (!listener)
		return 0;
	for (conn = proto_tcp_conn_list.next; conn != &proto_tcp_conn_list; conn = conn->next) {
		if (conn->pending && conn->listener == listener)
			waiting++;
	}
	for (netif = netif_list.next; netif != &netif_list; netif = netif->next) {
		if (netif->dev && netif->ip == local)
			found = netif;
	}
	if (is_own_address (remote))
		found = &g_loop;
	if (!found || waiting >= TCP_SYN_BACKLOG)
		return 1;			/* Drop: the client tries again */

	conn = conn_new ();
	if (!conn)
		return 1;
	conn_start (conn, found, local, port, remote, tcp->port_source);
	conn->pending = 1;
	conn->listener = listener;
	conn->state = TCP_SOCKET_STATE_SYN_RECEIVED;
	conn->rcv_nxt = conn->rcv_read = ntohl (tcp->seq) + 1;
	conn->snd_wnd = ntohs (tcp->window);
	parse_syn_options (conn, (const uint8_t *) tcp + 20, (const uint8_t *) tcp + hdr_len);
	// [비트] TCP_SYN, TCP_ACK 표시를 함께 쓴다
	if (tcp_send_segment (conn, NULL, 0, TCP_SYN | TCP_ACK, 1) != 0)
		conn_free (conn);
	return 1;
}

/**
 *  받은 TCP 조각의 입구: 검사하고 주인 연결에 넘긴다
 *
 *  입력   : sourceIP (net_ipv4) - 보낸 쪽 IP 주소
 *           destinationIP (net_ipv4) - 받는 쪽 IP 주소
 *           data (const void*) - TCP 머리와 자료
 *           size (size_t) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_proto_tcp_loopback() → HandleIPPacket()
 *  호출하는 곳 : net_proto_tcp_loopback(), net_proto_ip_handler()
 *  호출하는 함수 : htons(), checksum16_tcp(), Lock(), conn_find_peer(), tcp_input(), tcp_incoming(), tcp_send_reset(), Unlock()
 */
void HandleIPPacket (net_ipv4 sourceIP, net_ipv4 destinationIP, const void *data, size_t size)
{
	const proto_tcp_t *tcp = (const proto_tcp_t *) data;
	proto_tcp_conn_t *conn;
	unsigned hdr_len;

	if (!data || size < sizeof (proto_tcp_t))
		return;
	hdr_len = (unsigned) tcp->data_offset * 4;
	if (hdr_len < sizeof (proto_tcp_t) || hdr_len > size)
		return;
	/* A correct segment, summed together with its checksum, gives 0 */
	if (checksum16_tcp (sourceIP, destinationIP, (void *) data, (int) size) != 0)
		return;

	Lock (&mutex_tcp);
	conn = conn_find_peer (sourceIP, tcp->port_source, ntohs (tcp->port_dest));
	if (conn)
		tcp_input (conn, tcp, hdr_len, (unsigned) size - hdr_len);
	// [비트] 주인이 없는 조각. 끊는 조각이면 답하지 않는다
	else if (!(tcp->flags & TCP_RST)) {
		int syn = (tcp->flags & (TCP_SYN | TCP_ACK)) == TCP_SYN;
		if (!syn || !tcp_incoming (destinationIP, sourceIP, tcp, hdr_len))
			tcp_send_reset (destinationIP, sourceIP, tcp, (unsigned) size - hdr_len);
	}
	Unlock (&mutex_tcp);
}

/* ==========================================================================
 *  Network task hooks
 * ========================================================================== */
/**
 *  자기 자신에게 보낸 조각을 받은 것으로 처리하기
 *
 *  입력   : 없음
 *  반환   : int - 처리한 수
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_proto_tcp_loopback()
 *  호출하는 곳 : task_net_packet()
 *  호출하는 함수 : FreeMemory(), Lock(), Unlock(), HandleIPPacket()
 */
int net_proto_tcp_loopback (void)
{
	int done = 0, limit = g_loop_count;	/* What the answers add waits for the next round */
	while (done < limit) {
		loop_frame_t *f;
		Lock (&mutex_tcp);
		f = g_loop_first;
		if (f) {
			g_loop_first = f->next;
			if (!g_loop_first)
				g_loop_last = NULL;
			g_loop_count--;
		}
		Unlock (&mutex_tcp);
		if (!f)
			break;
		HandleIPPacket (f->source, f->dest, f->data, f->size);
		DEL (f);
		done++;
	}
	return done;
}

/**
 *  TCP 전체를 잠그거나 풀기 (여러 연결을 한꺼번에 볼 때)
 *
 *  입력   : lock (int) - 0이 아니면 잠근다
 *  반환   : 없음
 *  콜스택 : 상위 호출이 없는 함수에서만 쓰인다 (지금은 실행되지 않는다)
 *  호출하는 곳 : Win32_LockShared()
 *  호출하는 함수 : Lock(), Unlock()
 */
void net_proto_tcp_lock (int lock)
{
	if (lock)
		Lock (&mutex_tcp);
	else
		Unlock (&mutex_tcp);
}

/**
 *  미뤄 둔 확인 응답 모두 보내기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_proto_tcp_flush_acks()
 *  호출하는 곳 : task_net_packet()
 *  호출하는 함수 : Lock(), tcp_ack_now(), Unlock()
 */
void net_proto_tcp_flush_acks (void)
{
	proto_tcp_conn_t *conn;
	if (!g_ack_pending)
		return;
	Lock (&mutex_tcp);
	for (conn = proto_tcp_conn_list.next; conn != &proto_tcp_conn_list && g_ack_pending; conn = conn->next) {
		if (conn->ack_pending)
			tcp_ack_now (conn);
	}
	Unlock (&mutex_tcp);
}

/**
 *  시간이 지난 연결 처리: 다시 보내기, 끝난 연결 지우기 (10ms마다)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_proto_tcp_timer()
 *  호출하는 곳 : task_net_packet()
 *  호출하는 함수 : GetTickCount(), Lock(), tcp_abort(), window_after_loss(), loss_noticed(), tcp_resend_first(), conn_free(), Unlock()
 */
void net_proto_tcp_timer (void)
{
	static unsigned long last;
	unsigned long now = GetTickCount ();
	proto_tcp_conn_t *conn, *next;

	if (now - last < 10)
		return;
	last = now;

	Lock (&mutex_tcp);
	for (conn = proto_tcp_conn_list.next; conn != &proto_tcp_conn_list; conn = next) {
		next = conn->next;
		if (conn->snd_first && now - conn->rtx_tick >= conn->rto) {
			if (++conn->retries > TCP_MAX_RETRIES) {
				tcp_abort (conn);
			} else {
				if (conn->state == TCP_SOCKET_STATE_OPEN || conn->state == TCP_SOCKET_STATE_FIN_SENT) {
					uint32_t flight = conn->snd_nxt - conn->snd_una;
					if (conn->retries == 1)
						conn->ssthresh = window_after_loss (conn, flight);
					conn->cwnd = conn->mss;
					conn->dupacks = 0;
					/* Everything in flight is suspect: resend hole by hole as ACKs arrive */
					loss_noticed (conn);
					conn->snd_gone = 0;
					if (conn->sack_seen)
						conn->sack_high = conn->snd_nxt;
					conn->rto = MIN_U (conn->rto * 2, (unsigned) TCP_RTO_MAX);
				}
				tcp_resend_first (conn);
			}
		}
		if (conn->pending && conn->state == TCP_SOCKET_STATE_CLOSED)
			conn_free (conn);
		else if (conn->orphan && ((conn->state == TCP_SOCKET_STATE_CLOSED && now - conn->close_tick >= TIME_WAIT) ||
			(conn->state != TCP_SOCKET_STATE_CLOSED && now - conn->close_tick >= LINGER_TIMEOUT)))
			conn_free (conn);
	}
	Unlock (&mutex_tcp);
}

/* ==========================================================================
 *  Socket operations
 * ========================================================================== */
/**
 *  소켓에 TCP 연결 만들기
 *
 *  입력   : fd (fd_t*) - 소켓의 번호표
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_socket() → socket() → net_proto_tcp_socket()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → socket() → net_proto_tcp_socket()
 *  호출하는 곳 : socket_enable_v4mapped(), socket()
 *  호출하는 함수 : Lock(), conn_new(), Unlock(), errno_set()
 */
int net_proto_tcp_socket (fd_t *fd)
{
	proto_tcp_conn_t *conn;
	if (!fd)
		return -1;
	Lock (&mutex_tcp);
	conn = conn_new ();
	if (conn)
		conn->fd = (unsigned short) fd->id;
	Unlock (&mutex_tcp);
	if (!conn) {
		errno_set (ENOMEM);
		return -1;
	}
	return 0;
}

/**
 *  연결하기 전에 다음 장치의 하드웨어 주소 알아 두기 (최대 0.4초)
 *
 *  기능   : Learn the next hop's MAC before connecting so the first SYN is not lost (up to 400ms)
 *  입력   : netif (netif_t*) - 네트워크 장치
 *           dest (net_ipv4) - 받는 쪽 IP 주소
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect() → resolve_arp()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_tcp_connect() → resolve_arp()
 *  호출하는 곳 : net_proto_tcp_connect()
 *  호출하는 함수 : arp_cache_get(), arp_send_request(), Sleep()
 */
static void resolve_arp (netif_t *netif, net_ipv4 dest)
{
	mac_addr_t mac;
	unsigned i;
	for (i = 0; i < 40 && !arp_cache_get (dest, &mac); i++) {
		if (i % 20 == 0)
			arp_send_request (netif, dest);
		Sleep (10);
	}
}

/**
 *  서버에 연결하기 (최대 3초)
 *
 *  입력   : fd (int) - 소켓 번호
 *           addr (sockaddr_in*) - 주소와 포트
 *  반환   : int - 0 연결됨 (O_NONBLOCK이면 시작만 하고 0), -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_tcp_connect()
 *  호출하는 곳 : connect()
 *  호출하는 함수 : netif_get_default(), is_own_address(), resolve_arp(), Lock(), conn_find_fd(), Unlock(), conn_start(), netif_port_get(), tcp_send_segment(), GetTickCount() 외 2개
 */
int net_proto_tcp_connect (int fd, sockaddr_in *addr)
{
	netif_t *netif = netif_get_default ();
	proto_tcp_conn_t *conn;
	unsigned long start;
	int result = -1, wait;

	if (!addr)
		return -1;
	if (is_own_address (addr->sin_addr))
		netif = &g_loop;
	if (!netif)
		return -1;
	if (netif != &g_loop)
		resolve_arp (netif, addr->sin_addr);

	Lock (&mutex_tcp);
	conn = conn_find_fd (fd);
	if (!conn || conn->bind || conn->state != TCP_SOCKET_STATE_INITIAL) {
		Unlock (&mutex_tcp);
		return -1;
	}
	conn_start (conn, netif, netif == &g_loop ? addr->sin_addr : netif->ip, netif_port_get (), addr->sin_addr, addr->sin_port);
	conn->state = TCP_SOCKET_STATE_SYN_SENT;
	// [비트] 기다리지 않는 소켓이면 시작만 한다
	wait = !(conn->flags & O_NONBLOCK);
	if (tcp_send_segment (conn, NULL, 0, TCP_SYN, 1) != 0) {
		conn->state = TCP_SOCKET_STATE_CLOSED;
		wait = 0;
	} else if (!wait) {
		result = 0;
	}
	Unlock (&mutex_tcp);

	/* The timer resends the SYN every second */
	start = GetTickCount ();
	while (wait) {
		Lock (&mutex_tcp);
		conn = conn_find_fd (fd);	/* Another thread may have closed the socket */
		if (!conn || conn->state != TCP_SOCKET_STATE_SYN_SENT) {
			result = (conn && conn->state == TCP_SOCKET_STATE_OPEN) ? 0 : -1;
			wait = 0;
		} else if (GetTickCount () - start >= CONNECT_TIMEOUT) {
			tcp_abort (conn);
			wait = 0;
		}
		Unlock (&mutex_tcp);
		if (wait)
			Sleep (1);
	}
	return result;
}

/**
 *  자료 보내기
 *
 *  기능   : nowait: queue what fits now and return its size, 0 when there is no room
 *  입력   : fd (int) - 소켓 번호
 *           msg (char*) - 자료를 담은 곳
 *           size (unsigned) - 바이트 수
 *           nowait (int) - 1이면 지금 들어가는 만큼만 넣고 돌아온다
 *  반환   : int - 넣은 바이트 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JgSockSend() → net_proto_tcp_send_some() → tcp_send_data()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → send() → net_proto_tcp_send() → tcp_send_data()
 *  호출하는 곳 : net_proto_tcp_send(), net_proto_tcp_send_some()
 *  호출하는 함수 : GetTickCount(), Lock(), conn_find_fd(), Unlock(), tcp_send_segment(), Sleep()
 */
static int tcp_send_data (int fd, char *msg, unsigned size, int nowait)
{
	unsigned sent = 0;
	unsigned long progress = GetTickCount ();

	if (!msg || size == 0)
		return -1;

	while (1) {
		proto_tcp_conn_t *conn;
		unsigned before = sent;

		Lock (&mutex_tcp);
		conn = conn_find_fd (fd);
		if (!conn || conn->state != TCP_SOCKET_STATE_OPEN) {
			Unlock (&mutex_tcp);
			return sent ? (int) sent : -1;
		}
		if (nowait)
			progress = conn->rtx_tick;
		while (sent < size) {
			uint32_t flight = conn->snd_nxt - conn->snd_una;
			/* Arrived or lost bytes leave room in the network, but not in the peer's window */
			uint32_t limit = MIN_U (conn->cwnd + MIN_U (conn->snd_gone, flight), conn->snd_wnd);
			unsigned chunk = MIN_U (size - sent, (unsigned) conn->mss);
			if (flight + chunk > limit) {
				unsigned room = limit > flight ? limit - flight : 0;
				if (flight)
					break;		/* An ACK will open the window: keep segments full */
				if (room == 0) {
					/* Peer window is closed: probe it now and then with one byte */
					if (GetTickCount () - progress < 500)
						break;
					room = 1;
				}
				chunk = MIN_U (chunk, room);
			}
			if (tcp_send_segment (conn, msg + sent, chunk,
				// [비트] 마지막 조각에는 "바로 넘겨라"(PSH) 표시를 붙인다
				(uint8_t) (TCP_ACK | (sent + chunk == size ? TCP_PSH : 0)), 0) != 0)
				break;
			sent += chunk;
		}
		Unlock (&mutex_tcp);

		if (sent == size || nowait)
			return (int) sent;	/* Delivery continues in the background */
		if (sent != before)
			progress = GetTickCount ();
		else if (GetTickCount () - progress >= SEND_STALL_TIMEOUT)
			return sent ? (int) sent : -1;
		Sleep (1);
	}
}

/**
 *  자료를 모두 보내기 (자리가 날 때까지 기다린다)
 *
 *  입력   : fd (int) - 소켓 번호
 *           msg (char*) - 자료를 담은 곳
 *           size (unsigned) - 바이트 수
 *  반환   : int - 보낸 바이트 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_send() → send() → net_proto_tcp_send()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → send() → net_proto_tcp_send()
 *  호출하는 곳 : send()
 *  호출하는 함수 : tcp_send_data()
 */
int net_proto_tcp_send (int fd, char *msg, unsigned size)
{
	return tcp_send_data (fd, msg, size, 0);
}

/**
 *  지금 들어가는 만큼만 보내기
 *
 *  입력   : fd (int) - 소켓 번호
 *           msg (char*) - 자료를 담은 곳
 *           size (unsigned) - 바이트 수
 *  반환   : int - 보낸 바이트 수, 자리가 없으면 0, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JgSockSend() → net_proto_tcp_send_some()
 *  호출하는 곳 : w32_JgSockSend()
 *  호출하는 함수 : tcp_send_data()
 */
int net_proto_tcp_send_some (int fd, char *msg, unsigned size)
{
	return tcp_send_data (fd, msg, size, 1);
}

/**
 *  소켓이 지금 할 수 있는 일
 *
 *  기능   : What the socket is ready for: 1 data to read, 2 the other side has finished or the connection is gone, 4 sending
 *  입력   : fd (int) - 소켓 번호
 *  반환   : int - 비트를 합친 값: 1 읽을 자료가 있다, 2 상대가 끝냈거나 연결이 없다, 4 보낼 수 있다
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WSAPoll() → sock_ready() → net_proto_tcp_ready()
 *  호출하는 곳 : sock_ready()
 *  호출하는 함수 : Lock(), conn_find_fd(), Unlock()
 */
int net_proto_tcp_ready (int fd)
{
	proto_tcp_conn_t *conn;
	int r = 0;

	Lock (&mutex_tcp);
	conn = conn_find_fd (fd);
	if (!conn)
		r = 2;
	else {
		if (conn->rcv_first)
			// [비트] 비트 0 = 읽을 자료가 있다
			r |= 1;
		if (conn->remote_closed || conn->state == TCP_SOCKET_STATE_CLOSED)
			// [비트] 비트 1 = 상대가 끝냈거나 연결이 닫혔다
			r |= 2;
		if (conn->state == TCP_SOCKET_STATE_OPEN)
			// [비트] 비트 2 = 보낼 수 있다
			r |= 4;
	}
	Unlock (&mutex_tcp);
	return r;
}

/**
 *  자료 받기 (없으면 최대 3초 기다린다)
 *
 *  입력   : fd (int) - 소켓 번호
 *           size (unsigned) - 바이트 수
 *  출력   : msg (char*) - 받은 자료
 *  반환   : int - 바이트 수, 상대가 끝냈으면 0. 시간이 지나거나 연결이 없으면 -1 (O_NONBLOCK이면 자료가 없을 때 0)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_recv() → recv() → net_proto_tcp_recv()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → recv() → net_proto_tcp_recv()
 *  호출하는 곳 : recv()
 *  호출하는 함수 : GetTickCount(), Lock(), conn_find_fd(), Unlock(), memcpy(), segment_free(), receive_window(), tcp_ack_now(), Sleep()
 */
int net_proto_tcp_recv (int fd, char *msg, unsigned size)
{
	unsigned long start = GetTickCount ();

	if (!msg || size == 0)
		return -1;

	while (1) {
		proto_tcp_conn_t *conn;
		TCPPacket *p;
		unsigned got = 0;
		int nonblock, closed;

		Lock (&mutex_tcp);
		conn = conn_find_fd (fd);
		if (!conn) {
			Unlock (&mutex_tcp);
			return -1;
		}
		while (got < size && (p = conn->rcv_first) != NULL) {
			unsigned take = MIN_U (size - got, (unsigned) p->size);
			memcpy (msg + got, p->data, take);
			got += take;
			p->data += take;
			p->size = (uint16_t) (p->size - take);
			conn->rcv_read += take;
			if (p->size == 0) {
				conn->rcv_first = p->next;
				if (!conn->rcv_first)
					conn->rcv_last = NULL;
				segment_free (p);
			}
		}
		if (got && conn->state == TCP_SOCKET_STATE_OPEN && !conn->remote_closed) {
			/* Reopen a window the application let fill up */
			uint32_t left = conn->rcv_adv - conn->rcv_nxt, now = receive_window (conn);
			// [비트] conn->rcv_scale비트만큼 올린다
			uint32_t limit = MIN_U ((uint32_t) TCP_RCVBUF, 65535U << conn->rcv_scale);
			if ((int32_t) left < 0)
				left = 0;
			if (now > left && now - left >= limit / 4)
				tcp_ack_now (conn);
		}
		// [비트] O_NONBLOCK 표시를 확인한다
		nonblock = (conn->flags & O_NONBLOCK) != 0;
		closed = conn->remote_closed || conn->state == TCP_SOCKET_STATE_CLOSED ||
			conn->state == TCP_SOCKET_STATE_INITIAL;
		Unlock (&mutex_tcp);

		if (got || closed || nonblock)
			return (int) got;	/* 0 = end of stream, or nothing yet on a non-blocking socket */
		if (GetTickCount () - start >= RECV_TIMEOUT)
			return -1;
		Sleep (1);
	}
}

/**
 *  연결 닫기
 *
 *  기능   : 남은 자료는 뒤에서 마저 보낸다. 기다리던 소켓이면 아직 받지 않은 연결도 지운다
 *  입력   : fd (int) - 소켓 번호
 *  반환   : int - 0 성공, -1 그런 소켓이 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_closesocket() → sclose() → net_proto_tcp_close()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → sclose() → net_proto_tcp_close()
 *  호출하는 곳 : sclose()
 *  호출하는 함수 : Lock(), conn_find_fd(), Unlock(), conn_free(), tcp_send_segment(), segment_free_all(), GetTickCount()
 */
int net_proto_tcp_close (int fd)
{
	proto_tcp_conn_t *conn, *c, *next;

	Lock (&mutex_tcp);
	conn = conn_find_fd (fd);
	if (!conn) {
		Unlock (&mutex_tcp);
		return -1;
	}
	if (conn->bind) {
		for (c = proto_tcp_conn_list.next; c != &proto_tcp_conn_list; c = next) {
			next = c->next;
			if (c->pending && c->listener == conn)
				conn_free (c);
		}
	}
	// [비트] "보내기 끝"(FIN)을 보낸다
	if (conn->state == TCP_SOCKET_STATE_OPEN && tcp_send_segment (conn, NULL, 0, TCP_FIN | TCP_ACK, 1) == 0) {
		/* Return at once; the timer frees it when the peer has everything */
		segment_free_all (conn->rcv_first);
		conn->rcv_first = conn->rcv_last = NULL;
		conn->rcv_read = conn->rcv_nxt - (conn->remote_closed ? 1 : 0);
		conn->orphan = 1;
		conn->state = TCP_SOCKET_STATE_FIN_SENT;
		conn->close_tick = GetTickCount ();
	} else {
		conn_free (conn);
	}
	Unlock (&mutex_tcp);
	return 0;
}

/**
 *  소켓의 표시 읽거나 바꾸기
 *
 *  입력   : fd (int) - 소켓 번호
 *           cmd (int) - 명령 (F_GETFL = 표시 읽기, F_SETFL = 표시 바꾸기)
 *           arg (long) - 새 표시 (O_NONBLOCK 등)
 *  반환   : int - 표시 또는 0, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ioctlsocket() → sfcntl() → net_proto_tcp_fcntl()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] HttpCmd() → HTTP_Get() → http_get_once() → sfcntl() → net_proto_tcp_fcntl()
 *  호출하는 곳 : sfcntl()
 *  호출하는 함수 : Lock(), conn_find_fd(), Unlock()
 */
int net_proto_tcp_fcntl (int fd, int cmd, long arg)
{
	proto_tcp_conn_t *conn;
	int result = -1;
	Lock (&mutex_tcp);
	conn = conn_find_fd (fd);
	if (conn && cmd == F_GETFL)
		result = conn->flags;
	if (conn && cmd == F_SETFL) {
		conn->flags = (unsigned short) arg;
		result = 0;
	}
	Unlock (&mutex_tcp);
	return result;
}

/**
 *  소켓에 우리 쪽 포트 정하기
 *
 *  입력   : fd (int) - 소켓 번호
 *           addr (sockaddr_in*) - 주소와 포트
 *  반환   : int - 0 성공, -1 이미 쓰는 포트이거나 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_bind() → bind() → net_proto_tcp_bind()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] SVR() → bind() → net_proto_tcp_bind()
 *  호출하는 곳 : bind()
 *  호출하는 함수 : htons(), Lock(), conn_find_fd(), Unlock()
 */
int net_proto_tcp_bind (int fd, sockaddr_in *addr)
{
	proto_tcp_conn_t *conn, *c;
	int result = -1;
	if (!addr)
		return -1;
	Lock (&mutex_tcp);
	conn = conn_find_fd (fd);
	if (conn && conn->state == TCP_SOCKET_STATE_INITIAL) {
		net_port port = ntohs (addr->sin_port);
		result = 0;
		for (c = proto_tcp_conn_list.next; c != &proto_tcp_conn_list; c = c->next) {
			if (c != conn && c->bind && c->port_source == port)
				result = -1;	/* Port already in use */
		}
		if (result == 0) {
			conn->port_source = port;
			conn->bind = 1;
		}
	}
	Unlock (&mutex_tcp);
	return result;
}

/**
 *  연결을 기다리는 소켓인지 확인 (포트를 정했으면 이미 기다리고 있다)
 *
 *  입력   : fd (int) - 소켓 번호
 *           backlog (int) - 기다릴 수 있는 연결의 수 (쓰지 않는다)
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_listen() → listen() → net_proto_tcp_listen()
 *  호출하는 곳 : listen()
 *  호출하는 함수 : Lock(), conn_find_fd(), Unlock()
 */
int net_proto_tcp_listen (int fd, int backlog)
{
	proto_tcp_conn_t *conn;
	(void) backlog;
	Lock (&mutex_tcp);
	conn = conn_find_fd (fd);
	Unlock (&mutex_tcp);
	return conn && conn->bind ? 0 : -1;
}

/**
 *  연결이 끝난 것 가운데 아직 앱이 받지 않은 첫 연결
 *
 *  기능   : First established connection waiting on this listener
 *  입력   : listener (proto_tcp_conn_t*) - 기다리는 소켓
 *  반환   : proto_tcp_conn_t* - 연결, 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_accept() → accept() → net_proto_tcp_accept() → next_accepted()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] SVR() → accept() → net_proto_tcp_accept() → next_accepted()
 *  호출하는 곳 : net_proto_tcp_accept(), net_proto_tcp_select()
 */
static proto_tcp_conn_t *next_accepted (proto_tcp_conn_t *listener)
{
	proto_tcp_conn_t *c;
	for (c = proto_tcp_conn_list.next; c != &proto_tcp_conn_list; c = c->next) {
		if (c->pending && c->listener == listener && c->state == TCP_SOCKET_STATE_OPEN)
			return c;
	}
	return NULL;
}

/**
 *  들어온 연결 하나 받기
 *
 *  입력   : fd (int) - 소켓 번호
 *           addrlen (socklen_t*) - 주소 구조체의 크기 (쓰지 않거나 채워 준다)
 *  출력   : addr (sockaddr_in*) - 상대의 주소, NULL이면 받지 않는다
 *  반환   : int - 새 소켓 번호, 없으면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_accept() → accept() → net_proto_tcp_accept()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] SVR() → accept() → net_proto_tcp_accept()
 *  호출하는 곳 : accept()
 *  호출하는 함수 : Lock(), conn_find_fd(), Unlock(), next_accepted(), fd_create(), memset(), Sleep()
 */
int net_proto_tcp_accept (int fd, sockaddr_in *addr, socklen_t *addrlen)
{
	while (1) {
		proto_tcp_conn_t *listener, *conn;
		int nonblock;

		Lock (&mutex_tcp);
		listener = conn_find_fd (fd);
		if (!listener || !listener->bind) {
			Unlock (&mutex_tcp);
			return -1;
		}
		// [비트] 기다리지 않는 소켓이면 바로 돌아온다
		nonblock = (listener->flags & O_NONBLOCK) != 0;
		conn = next_accepted (listener);
		if (conn) {
			fd_t *fd_new = fd_create (FD_SOCK);
			int id = -1;
			if (fd_new) {
				id = fd_new->id;
				conn->fd = (unsigned short) id;
				conn->pending = 0;
				conn->listener = NULL;
				if (addr) {
					memset (addr, 0, sizeof (sockaddr_in));
					addr->sin_family = AF_INET;
					addr->sin_addr = conn->ip_dest;
					addr->sin_port = conn->port_dest;
				}
				if (addrlen)
					*addrlen = sizeof (sockaddr_in);
			}
			Unlock (&mutex_tcp);
			return id;
		}
		Unlock (&mutex_tcp);
		if (nonblock)
			return -1;
		Sleep (1);
	}
}

/**
 *  읽거나 쓸 수 있는지 확인
 *
 *  기능   : 1 = ready. For reading: data, end of stream or a new connection. For writing: window space.
 *  입력   : readfd (int) - 읽을 수 있는지 볼 소켓, 없으면 0
 *           writefd (int) - 쓸 수 있는지 볼 소켓, 없으면 0
 *           exceptfd (int) - 예외를 볼 소켓, 없으면 0
 *  반환   : int - 1 할 수 있음, 0 아직, -1 그런 소켓이 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JgSockReady() → sselect() → net_proto_tcp_select()
 *  호출하는 곳 : sselect()
 *  호출하는 함수 : Lock(), conn_find_fd(), next_accepted(), Unlock()
 */
int net_proto_tcp_select (int readfd, int writefd, int exceptfd)
{
	int fd = readfd ? readfd : (writefd ? writefd : exceptfd);
	int ready = -1;
	proto_tcp_conn_t *conn;

	Lock (&mutex_tcp);
	conn = conn_find_fd (fd);
	if (conn) {
		int closed = conn->remote_closed || conn->state == TCP_SOCKET_STATE_CLOSED;
		if (conn->bind)
			ready = next_accepted (conn) != NULL;
		else if (readfd)
			ready = conn->rcv_first != NULL || closed;
		else if (writefd)
			ready = conn->state == TCP_SOCKET_STATE_CLOSED || (conn->state == TCP_SOCKET_STATE_OPEN &&
				conn->snd_nxt - conn->snd_una < MIN_U (conn->cwnd + conn->snd_gone, conn->snd_wnd));
		else
			ready = 0;
	}
	Unlock (&mutex_tcp);
	return ready;
}

/**
 *  연결의 주소와 상태 얻기
 *
 *  입력   : fd (int) - 소켓 번호
 *           what (int) - 0 = 우리 주소, 1 = 상대 주소, 2 = 연결 상태
 *  출력   : addr (sockaddr_in*) - 주소
 *  반환   : int - 0 성공. what이 2면 1 연결됨, 0 연결 중, -1 닫힘. 그런 소켓이 없으면 -2
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JgSockName() → net_proto_tcp_info()
 *  호출하는 곳 : w32_JgSockName(), w32_JgSockSend()
 *  호출하는 함수 : Lock(), conn_find_fd(), memset(), htons(), Unlock()
 */
int net_proto_tcp_info (int fd, int what, sockaddr_in *addr)
{
	proto_tcp_conn_t *conn;
	int result = -2;
	Lock (&mutex_tcp);
	conn = conn_find_fd (fd);
	if (conn && what == 2) {
		result = conn->state == TCP_SOCKET_STATE_OPEN ? 1 : conn->state == TCP_SOCKET_STATE_CLOSED ? -1 : 0;
	} else if (conn && addr) {
		memset (addr, 0, sizeof (sockaddr_in));
		addr->sin_family = AF_INET;
		addr->sin_addr = what ? conn->ip_dest : conn->ip_source;
		addr->sin_port = what ? conn->port_dest : htons (conn->port_source);
		result = what && !conn->port_dest ? -1 : 0;
	}
	Unlock (&mutex_tcp);
	return result;
}

/**
 *  TCP 준비 (부팅할 때 한 번)
 *
 *  입력   : 없음
 *  반환   : unsigned - 1
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → init_net_proto_tcp()
 *  호출하는 곳 : init_packet()
 *  호출하는 함수 : InitializeMutex()
 */
unsigned init_net_proto_tcp ()
{
	proto_tcp_conn_list.next = &proto_tcp_conn_list;
	proto_tcp_conn_list.prev = &proto_tcp_conn_list;
	InitializeMutex (&mutex_tcp);
	return 1;
}
