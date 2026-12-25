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
#include "../errno.h"
#include "fd.h"
#include "file.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../types.h"
#include "arp.h"
#include "../task.h"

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
unsigned int _rand32 (void)
{
	static unsigned int next = 0;
	if (next == 0) {
		/* The tick is about the same after every boot; the cycle counter is not */
		unsigned int low, high;
		__asm__ volatile ("rdtsc" : "=a" (low), "=d" (high));
		next = (unsigned int) GetTickCount () ^ low ^ (high * 0x9E3779B1U) ^ 0x5A3C19F7U;
		if (next == 0)
			next = 0x12345678U;
	}
	next = (next >> 1) ^ (unsigned int) ((0 - (next & 1U)) & 0xd0000001U);
	return next;
}

unsigned short _rand14 (void)
{
	return (unsigned short) (_rand32 () & 0x3fff);
}

/* The kernel heap searches a bitmap on every allocation, so segments are recycled here */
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

static void segment_free_all (TCPPacket *p)
{
	while (p) {
		TCPPacket *next = p->next;
		segment_free (p);
		p = next;
	}
}

/* Sequence space used by a segment: payload plus one for SYN or FIN */
static uint32_t segment_end (const TCPPacket *p)
{
	return p->seq + p->size + ((p->flags & (TCP_SYN | TCP_FIN)) ? 1 : 0);
}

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

/* Reset both directions for a new connection */
static void conn_start (proto_tcp_conn_t *conn, netif_t *netif, net_ipv4 local, net_port local_port,
	net_ipv4 remote, net_port remote_port)
{
	conn->netif = netif;
	conn->ip_source = local;
	conn->port_source = local_port;
	conn->ip_dest = remote;
	conn->port_dest = remote_port;
	conn->snd_una = conn->snd_nxt = conn->recover = _rand32 () ^ ((uint32_t) GetTickCount () << 8);
	conn->mss = TCP_MSS_DEFAULT;
	conn->ssthresh = TCP_CWND_MAX;
	conn->rto = TCP_RTO_INIT;
	conn->rtx_tick = GetTickCount ();
}

static proto_tcp_conn_t *conn_find_fd (int fd)
{
	proto_tcp_conn_t *conn;
	for (conn = proto_tcp_conn_list.next; conn != &proto_tcp_conn_list; conn = conn->next) {
		if (conn->fd == (unsigned short) fd && !conn->pending && !conn->orphan)
			return conn;
	}
	return NULL;
}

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
static uint32_t receive_window (const proto_tcp_conn_t *conn)
{
	uint32_t limit = MIN_U ((uint32_t) TCP_RCVBUF, 65535U << conn->rcv_scale);
	uint32_t queued = conn->rcv_nxt - conn->rcv_read - (conn->remote_closed ? 1 : 0);
	return queued < limit ? limit - queued : 0;
}

static void put16 (uint8_t *p, unsigned v) { p[0] = (uint8_t) (v >> 8); p[1] = (uint8_t) v; }
static void put32 (uint8_t *p, uint32_t v) { put16 (p, v >> 16); put16 (p + 2, v & 0xffff); }
static uint32_t get16 (const uint8_t *p) { return ((uint32_t) p[0] << 8) | p[1]; }

/* SACK option: which out-of-order ranges have arrived, newest first (at most 3 blocks) */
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

static int is_own_address (net_ipv4 ip)
{
	netif_t *netif;
	if ((ip & 0xff) == IN_LOOPBACKNET)
		return 1;
	for (netif = netif_list.next; ip && netif != &netif_list; netif = netif->next) {
		if (netif->dev && netif->ip == ip)
			return 1;
	}
	return 0;
}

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

/* Send one segment. 0 = handed to the driver, -1 = could not send now. */
static int tcp_output (proto_tcp_conn_t *conn, uint32_t seq, const void *data, unsigned size, uint8_t flags)
{
	char frame[34 + 60 + TCP_MSS + 16];
	proto_tcp_t *tcp = (proto_tcp_t *) (frame + 34);
	uint8_t *opt = (uint8_t *) tcp + 20;
	unsigned opt_len = 0;
	uint32_t window = receive_window (conn), field;

	memset (tcp, 0, 20);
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
		field = MIN_U (window >> conn->rcv_scale, 65535U);
		conn->rcv_adv = conn->rcv_nxt + (field << conn->rcv_scale);
	}

	tcp->port_source = htons (conn->port_source);
	tcp->port_dest = conn->port_dest;
	tcp->seq = htonl (seq);
	tcp->ack = (flags & TCP_ACK) ? htonl (conn->rcv_nxt) : 0;
	tcp->data_offset = (unsigned char) (5 + opt_len / 4);
	tcp->flags = flags;
	tcp->window = htons ((unsigned short) field);
	if (size)
		memcpy (opt + opt_len, data, size);

	if (frame_send (conn->netif, conn->ip_source, conn->ip_dest, frame, 20 + opt_len + size) != 0)
		return -1;
	if ((flags & TCP_ACK) && conn->ack_pending) {	/* Every segment carries the latest ACK */
		conn->ack_pending = 0;
		g_ack_pending--;
	}
	return 0;
}

static void tcp_ack_now (proto_tcp_conn_t *conn)
{
	tcp_output (conn, conn->snd_nxt, NULL, 0, TCP_ACK);
}

/* Queue a segment for retransmission and send it. -1 = nothing was queued. */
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

/* Marks what the peer reports to have */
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

/* Sends lost segments again as far as the congestion window allows (RFC 6675) */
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

/* Bytes that fit into the path at the measured rate; the window to continue with after a loss */
static uint32_t window_after_loss (const proto_tcp_conn_t *conn, uint32_t flight)
{
	uint32_t path = MIN_U (conn->bw, (uint32_t) TCP_CWND_MAX) * MIN_U (MAX_U (conn->rtt_min, 1U), 1000U);
	return MAX_U (MAX_U (flight / 2, MIN_U (path, flight)), 2U * conn->mss);
}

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

static void loss_noticed (proto_tcp_conn_t *conn)
{
	TCPPacket *p;
	for (p = conn->snd_first; p; p = p->next)
		p->resent = 0;
	conn->recover = conn->snd_nxt;
	conn->recovering = 1;
}

/* Refuse a segment that belongs to no connection */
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
	if (in->flags & TCP_ACK) {
		tcp->seq = in->ack;
		tcp->flags = TCP_RST;
	} else {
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
static void tcp_abort (proto_tcp_conn_t *conn)
{
	conn->state = TCP_SOCKET_STATE_CLOSED;
	conn->remote_closed = 1;
	conn->close_tick = GetTickCount () - TIME_WAIT;		/* Orphans are freed by the next timer */
	segment_free_all (conn->snd_first);
	conn->snd_first = conn->snd_last = NULL;
}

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

/* Append an in-order segment. The caller guarantees seq <= rcv_nxt < end. */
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

static void tcp_input (proto_tcp_conn_t *conn, const proto_tcp_t *tcp, unsigned hdr_len, unsigned size)
{
	const uint8_t *data = (const uint8_t *) tcp + hdr_len;
	uint32_t seq = ntohl (tcp->seq), ack = ntohl (tcp->ack), window = ntohs (tcp->window);
	uint8_t flags = tcp->flags;

	if (conn->state == TCP_SOCKET_STATE_SYN_SENT) {
		if (!(flags & TCP_ACK))
			return;
		if (ack != conn->snd_nxt) {
			/* The peer still remembers an older connection with these ports. A reset clears
			 * it and the next SYN (sent by the timer) gets through. */
			if (!(flags & TCP_RST)) {
				tcp_send_reset (conn->ip_source, conn->ip_dest, tcp, size);
				conn->rtx_tick = GetTickCount () - conn->rto + 20;
			}
			return;
		}
		if (flags & TCP_RST) {
			tcp_abort (conn);		/* Connection refused */
			return;
		}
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

	if (flags & TCP_RST) {
		/* Accept a reset only inside the window, otherwise anyone could guess one */
		if (!SEQ_LT (seq, conn->rcv_nxt) && SEQ_LE (seq, conn->rcv_nxt + TCP_RCVBUF))
			tcp_abort (conn);
		return;
	}
	if (conn->state == TCP_SOCKET_STATE_CLOSED)
		return;
	if (flags & TCP_SYN) {
		if (conn->state == TCP_SOCKET_STATE_SYN_RECEIVED)
			tcp_resend_first (conn);	/* Our SYN-ACK was lost */
		else
			tcp_ack_now (conn);		/* Our ACK of the SYN-ACK was lost */
		return;
	}
	if (!(flags & TCP_ACK))
		return;
	if (conn->state == TCP_SOCKET_STATE_SYN_RECEIVED) {
		if (ack != conn->snd_nxt)
			return;
		conn->state = TCP_SOCKET_STATE_OPEN;	/* accept() can return it now */
	}

	if (conn->sack_ok && hdr_len > 20)
		read_sack (conn, (const uint8_t *) tcp + 20, data);
	handle_ack (conn, ack, window << conn->snd_scale, size == 0 && !(flags & TCP_FIN));

	while (size) {
		unsigned chunk = MIN_U (size, (unsigned) TCP_MSS);
		if (!conn->remote_closed)
			handle_data (conn, seq, data, chunk);
		seq += chunk;
		data += chunk;
		size -= chunk;
	}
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

/* A SYN for a listening port: answer right away so the client does not wait for accept() */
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
	if (tcp_send_segment (conn, NULL, 0, TCP_SYN | TCP_ACK, 1) != 0)
		conn_free (conn);
	return 1;
}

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

void net_proto_tcp_lock (int lock)
{
	if (lock)
		Lock (&mutex_tcp);
	else
		Unlock (&mutex_tcp);
}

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

/* Learn the next hop's MAC before connecting so the first SYN is not lost (up to 400ms) */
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

/* nowait: queue what fits now and return its size, 0 when there is no room */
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

int net_proto_tcp_send (int fd, char *msg, unsigned size)
{
	return tcp_send_data (fd, msg, size, 0);
}

int net_proto_tcp_send_some (int fd, char *msg, unsigned size)
{
	return tcp_send_data (fd, msg, size, 1);
}

/* What the socket is ready for: 1 data to read, 2 the other side has finished or the connection is gone, 4 sending */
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
			r |= 1;
		if (conn->remote_closed || conn->state == TCP_SOCKET_STATE_CLOSED)
			r |= 2;
		if (conn->state == TCP_SOCKET_STATE_OPEN)
			r |= 4;
	}
	Unlock (&mutex_tcp);
	return r;
}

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
			uint32_t limit = MIN_U ((uint32_t) TCP_RCVBUF, 65535U << conn->rcv_scale);
			if ((int32_t) left < 0)
				left = 0;
			if (now > left && now - left >= limit / 4)
				tcp_ack_now (conn);
		}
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

int net_proto_tcp_listen (int fd, int backlog)
{
	proto_tcp_conn_t *conn;
	(void) backlog;
	Lock (&mutex_tcp);
	conn = conn_find_fd (fd);
	Unlock (&mutex_tcp);
	return conn && conn->bind ? 0 : -1;
}

/* First established connection waiting on this listener */
static proto_tcp_conn_t *next_accepted (proto_tcp_conn_t *listener)
{
	proto_tcp_conn_t *c;
	for (c = proto_tcp_conn_list.next; c != &proto_tcp_conn_list; c = c->next) {
		if (c->pending && c->listener == listener && c->state == TCP_SOCKET_STATE_OPEN)
			return c;
	}
	return NULL;
}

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

/* 1 = ready. For reading: data, end of stream or a new connection. For writing: window space. */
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

unsigned init_net_proto_tcp ()
{
	proto_tcp_conn_list.next = &proto_tcp_conn_list;
	proto_tcp_conn_list.prev = &proto_tcp_conn_list;
	InitializeMutex (&mutex_tcp);
	return 1;
}
