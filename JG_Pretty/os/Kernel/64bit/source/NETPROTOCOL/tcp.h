/**
 *  파일 : NETPROTOCOL/tcp.h
 *
 *  전체 기능 : TCP 머리와 연결의 모양, 시간과 크기의 한도, tcp.c와 tcp6.c의 함수
 */
#ifndef _TCP_H
#define _TCP_H

#include "ip.h"
#include "socket.h"
#include "../Types.h"

#define IP_PROTOCOL_VERSION_4		4
#define IP_DONT_FRAGMENT			0x4000
#define IP_FRAGMENT_OFFSET_MASK		0x1fff

#define IP_MAX_TIME_TO_LIVE			255
#define IP_DEFAULT_TIME_TO_LIVE		64
#define ETH_ALEN			6

#define ETHERTYPE_IP		0x0800
#define ETHERTYPE_ARP		0x0806

#define ETHER_MIN_TRANSFER_UNIT	46
#define ETHER_MAX_TRANSFER_UNIT	1500

#define IPPROTO_TCP					6
#define IPPROTO_UDP					17

#define TRACE printf
#define TRACE_QUEUE printf
#define TRACE_CHECKSUM printf
#define TRACE_PORT printf

#define PROTO_TCP_CONN_STATE_ESTABILISH		0x1
#define PROTO_TCP_CONN_STATE_ESTABILISHED	0x2
#define PROTO_TCP_CONN_STATE_DISCONNECTED	0x4
#define PROTO_TCP_CONN_STATE_WAIT		0x8
#define PROTO_TCP_CONN_STATE_READY		0x10
#define PROTO_TCP_CONN_STATE_CLOSE		0x20
#define PROTO_TCP_CONN_STATE_ESTABILISHERROR	0x40

/* ---- Tuning ---- */
#define TCP_MSS			1460		/* Ethernet MTU 1500 - IP 20 - TCP 20 */
#define TCP_MSS_DEFAULT		536		/* RFC 1122: peer did not send an MSS option */
#define TCP_RCVBUF		(4 * 1024 * 1024)	/* Bytes a peer may have in flight towards us */
#define TCP_RCV_SCALE		7		/* 65535 << 7 covers TCP_RCVBUF */
#define TCP_CWND_MAX		(2 * 1024 * 1024)
#define TCP_RTO_INIT		1000		/* ms */
#define TCP_RTO_MIN		200
#define TCP_RTO_MAX		8000
#define TCP_MAX_RETRIES		8
#define TCP_SYN_BACKLOG		64		/* Half-open + not yet accepted, per listener */

enum TCPSocketState {
	TCP_SOCKET_STATE_INITIAL,
	TCP_SOCKET_STATE_SYN_SENT,
	TCP_SOCKET_STATE_SYN_RECEIVED,
	TCP_SOCKET_STATE_OPEN,
	TCP_SOCKET_STATE_FIN_SENT,
	TCP_SOCKET_STATE_CLOSED
};

/* One segment. Payload lives in the same allocation so a packet costs one buffer. */
typedef struct TCPPacket {
	struct TCPPacket *next;
	uint32_t seq;
	uint16_t size;
	uint8_t flags;
	uint8_t resent;			/* Sent again since the loss was noticed */
	uint8_t sacked;			/* The peer has it, only something before it is missing */
	uint32_t resent_nxt;		/* snd_nxt at that moment */
	uint8_t *data;			/* Points into buf; moves forward when trimmed */
	uint8_t buf[TCP_MSS];
} TCPPacket;

/* TCPv4 connection. Everything below is protected by mutex_tcp in tcp.c. */
typedef struct proto_tcp_conn_context {
	struct proto_tcp_conn_context *next, *prev;

	net_ipv4 ip_source;
	net_ipv4 ip_dest;
	net_port port_source;	/* host byte order */
	net_port port_dest;		/* network byte order */

	volatile enum TCPSocketState state;
	volatile unsigned short flags;	/* O_NONBLOCK */
	unsigned short fd;
	unsigned char bind;		/* Listening socket */
	unsigned char pending;		/* Created by a SYN, not returned by accept() yet */
	unsigned char orphan;		/* close() was called; kept until data and FIN are delivered */
	struct proto_tcp_conn_context *listener;
	netif_t *netif;

	/* Receive side */
	volatile uint32_t rcv_nxt;	/* Next byte expected from the peer */
	uint32_t rcv_read;		/* Next byte the application will read */
	uint32_t rcv_adv;		/* Right edge of the window we last advertised */
	TCPPacket *rcv_first, *rcv_last;	/* In order, ready to read */
	TCPPacket *ooo_first;		/* Out of order, sorted by sequence */
	uint32_t ooo_latest;		/* Most recent out-of-order segment (first SACK block) */
	uint32_t fin_seq;
	unsigned char fin_seen;
	volatile unsigned char remote_closed;	/* FIN received and everything before it too */
	unsigned char ack_pending;	/* In-order segments not acknowledged yet */

	/* Send side */
	uint32_t snd_una;		/* Oldest unacknowledged byte */
	uint32_t snd_nxt;
	uint32_t snd_wnd;		/* Peer window, already scaled */
	TCPPacket *snd_first, *snd_last;	/* Sent, not acknowledged */
	uint32_t cwnd, ssthresh, recover;
	uint32_t sack_high;		/* End of the highest block the peer reported */
	uint32_t snd_gone;		/* Of the bytes in flight: arrived or lost, not on the way */
	uint32_t bw;			/* Estimated rate, bytes per ms */
	uint32_t bw_bytes;		/* Acknowledged since bw_tick */
	unsigned long bw_tick;
	unsigned int rtt_min;
	unsigned short mss;		/* Largest payload the peer accepts */
	unsigned char snd_scale, rcv_scale, sack_ok;
	unsigned char dupacks, recovering, retries, sack_seen;

	/* Timers (GetTickCount, ms) */
	unsigned long rtx_tick;		/* Restarted whenever the peer makes progress */
	unsigned long rtt_tick;
	unsigned long close_tick;
	uint32_t rtt_seq;
	unsigned char rtt_active;
	unsigned int rto, srtt, rttvar;
} proto_tcp_conn_t;

/* TCPv6 connection structure (seq/ack/acked_seq stored in host byte order) */
typedef struct proto_tcp6_conn_context {
	struct proto_tcp6_conn_context *next, *prev;

	net_ipv6 ip_source;
	net_ipv6 ip_dest;

	net_port port_source;	/* network byte order */
	net_port port_dest;		/* network byte order */

	volatile uint32_t seq;
	volatile uint32_t ack;
	volatile uint32_t acked_seq;

	volatile unsigned short flags;
	volatile unsigned char state;
	volatile unsigned char remote_closed;
	unsigned char bind;
	unsigned short fd;
	unsigned char cross;

	netif_t *netif;

	volatile unsigned int offset;
	volatile unsigned int len;
	char *data;
} proto_tcp6_conn_t;

/* TCPv6 server backlog structure */
typedef struct proto_tcp6_backlog_context {
	struct proto_tcp6_backlog_context *next, *prev;

	net_ipv6 ip;
	net_port port;
	unsigned seq;
	proto_tcp6_conn_t *conn;
} proto_tcp6_backlog_t;

/* TCP header (20 bytes) */
typedef struct proto_tcp_t {
	// [비트] 비트 필드: 이름 뒤의 수는 그 값이 차지하는 비트 수다 (아래 비트부터 차례로)
	net_port port_source:16;
	net_port port_dest:16;

	unsigned seq:32;
	unsigned ack:32;

	unsigned char res:4;
	unsigned char data_offset:4;

	unsigned char flags:8;

	unsigned short window:16;

	unsigned short checksum:16;
	unsigned short urgentPointer:16;
} __attribute__((packed)) proto_tcp_t;

// [비트] 비트 하나씩을 쓰는 표시. |로 합쳐 함께 쓰고 &로 하나씩 확인한다
#define TCP_FIN		(1 << 0)
#define TCP_SYN		(1 << 1)
#define TCP_RST		(1 << 2)
#define TCP_PSH		(1 << 3)
#define TCP_ACK		(1 << 4)
#define TCP_URG		(1 << 5)
#define TCP_ECE		(1 << 6)
#define TCP_CWR		(1 << 7)

/* Received TCP segment (called by the IPv4 layer) */
void HandleIPPacket (net_ipv4 sourceIP, net_ipv4 destinationIP, const void* data, size_t size);

/* Called by the network task: after each receive burst, and about once per millisecond */
void net_proto_tcp_flush_acks (void);
void net_proto_tcp_timer (void);

/* Segments a program sends to this computer itself (127.x.x.x or its own address). Returns how many were delivered. */
int net_proto_tcp_loopback (void);

/* Keeps everybody else out while a program is being ended */
void net_proto_tcp_lock (int lock);

/* Like send, but never waits: returns how many bytes were taken, maybe 0 */
int net_proto_tcp_send_some (int fd, char *msg, unsigned size);
int net_proto_tcp_ready (int fd);

/* what: 0 = own address, 1 = the peer's, 2 = state (1 connected, 0 not yet, -1 failed or closed). -2 = no TCP socket */
int net_proto_tcp_info (int fd, int what, sockaddr_in *addr);

unsigned init_net_proto_tcp ();
unsigned init_net_proto_tcp6 ();

unsigned int _rand32 (void);
unsigned short _rand14 (void);

#endif
