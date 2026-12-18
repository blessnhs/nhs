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
#include "../NETWORK/pcnet32.h"

extern netif_t netif_list;

proto_tcp_conn_t proto_tcp_conn_list;
proto_tcp_backlog_t proto_tcp_backlog_list;

static unsigned proto_tcp_seq = 1;
static MUTEX mutex_tcp;
static int mutex_tcp_init = 0;
static proto_tcp_conn_t *gs_ackPendingConn = NULL;
static unsigned gs_ackPendingPkts = 0;

void net_proto_tcp_flush_acks (void)
{
	proto_tcp_conn_t *c = gs_ackPendingConn;
	if (c != NULL && gs_ackPendingPkts > 0) {
		gs_ackPendingConn = NULL;
		gs_ackPendingPkts = 0;
		if (c->fState == TCP_SOCKET_STATE_OPEN || c->fState == TCP_SOCKET_STATE_FIN_SENT)
			_Ack (c);
	}
}

static void tcp_ensure_lock (void)
{
	if (!mutex_tcp_init) {
		InitializeMutex (&mutex_tcp);
		mutex_tcp_init = 1;
	}
}

/* Prototypes */
int net_proto_tcp_conn_add (fd_t *fd);
int net_proto_tcp_conn_set (proto_tcp_conn_t *conn, netif_t *eth, net_port port_source, net_ipv4 ip_dest, net_port port_dest);
int net_proto_tcp_write (netif_t *eth, net_ipv4 dest, proto_tcp_t *tcp, char *data, unsigned len);
proto_tcp_conn_t *net_proto_tcp_conn_find (int fd);
int net_proto_tcp_conn_invite (proto_tcp_conn_t *conn, net_ipv4 ip, net_port port, unsigned seq);
int net_proto_tcp_backlog_add (proto_tcp_conn_t *conn, net_ipv4 ip, net_port port, unsigned seq);
int _Ack (struct proto_tcp_conn_context *context);
int _ResendQueue (struct proto_tcp_conn_context *context);
int Close (struct proto_tcp_conn_context *context);
int Read (proto_tcp_conn_t *conn, void *buffer, int bufferSize, int *bytesRead, long timeout);

static void _FreePacket (struct TCPPacket *packet)
{
	if (!packet)
		return;
	if (packet->fData) {
		DEL (packet->fData);
		packet->fData = NULL;
	}
	DEL (packet);
}

int net_proto_tcp_socket (fd_t *fd)
{
	return net_proto_tcp_conn_add (fd);
}

int net_proto_tcp_connect (int fd, sockaddr_in *addr)
{
	if (!addr)
		return -1;

	proto_tcp_conn_t *conn = net_proto_tcp_conn_find (fd);
	if (!conn)
		return -1;

	netif_t *netif = netif_findbyname ("eth0");
	if (!netif)
		return -1;

	conn->netif = netif;
	conn->fFirstPacket = NULL;
	conn->fLastPacket = NULL;
	conn->fFirstSentPacket = NULL;
	conn->fLastSentPacket = NULL;
	conn->fState = TCP_SOCKET_STATE_INITIAL;
	conn->fRemoteState = TCP_SOCKET_STATE_INITIAL;
	conn->close_wait_time = 0;

	conn->ip_source = netif->ip;
	conn->ip_dest = addr->sin_addr;
	conn->port_dest = addr->sin_port;
	conn->port_source = netif_port_get (); /* Ephemeral port in host byte order */

	conn->seq = _rand32 ();
	conn->ack = 0;
	conn->fNextSequence = 0;
	conn->checkedask = conn->seq;

	/* Send SYN */
	struct TCPPacket *packet = (struct TCPPacket *) NEW (sizeof (struct TCPPacket));
	if (!packet)
		return -1;

	int error = SetTo (packet, NULL, 0, conn->ip_source, conn->port_source,
		conn->ip_dest, conn->port_dest, conn->seq, conn->ack, TCP_SYN);
	if (error != 0) {
		_FreePacket (packet);
		return -1;
	}

	conn->fState = TCP_SOCKET_STATE_SYN_SENT;
	error = SSend (conn, packet, true);
	if (error < 0) {
		_FreePacket (packet);
		conn->fState = TCP_SOCKET_STATE_CLOSED;
		return -1;
	}
	conn->seq++;

	/* Non-blocking connect returns immediately */
	if (conn->flags & O_NONBLOCK)
		return 0;

	/* Wait up to 3s for SYN-ACK (with retry at 1s and 2s) */
	for (int attempt = 0; attempt < 3; attempt++) {
		error = _WaitForState (conn, TCP_SOCKET_STATE_OPEN, 1000);
		if (error == 0)
			return 0;
		if (conn->fState == TCP_SOCKET_STATE_CLOSED)
			return -1;
		if (attempt < 2)
			_ResendQueue (conn);
	}

	conn->fState = TCP_SOCKET_STATE_CLOSED;
	return -1;
}

int net_proto_tcp_send (int fd, char *msg, unsigned size)
{
	proto_tcp_conn_t *conn = net_proto_tcp_conn_find (fd);
	if (!conn || !msg || size == 0)
		return -1;

	return Write (conn, msg, (int) size);
}

int net_proto_tcp_recv (int fd, char *msg, unsigned size)
{
	proto_tcp_conn_t *conn = net_proto_tcp_conn_find (fd);
	if (!conn || !msg || size == 0)
		return -1;

	int rsize = 0;
	long timeout = (conn->flags & O_NONBLOCK) ? 0 : 3000;
	int ret = Read (conn, msg, (int) size, &rsize, timeout);
	if (ret < 0)
		return -1;

	return rsize;
}

int net_proto_tcp_close (int fd)
{
	proto_tcp_conn_t *conn = net_proto_tcp_conn_find (fd);
	if (!conn)
		return -1;

	if (gs_ackPendingConn == conn) {
		gs_ackPendingConn = NULL;
		gs_ackPendingPkts = 0;
	}
	return Close (conn);
}

int net_proto_tcp_fcntl (int fd, int cmd, long arg)
{
	proto_tcp_conn_t *conn = net_proto_tcp_conn_find (fd);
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

int net_proto_tcp_bind (int fd, sockaddr_in *addr)
{
	if (!addr)
		return -1;

	proto_tcp_conn_t *conn = net_proto_tcp_conn_find (fd);
	if (!conn)
		return -1;

	netif_t *netif = netif_findbyname ("eth0");
	if (!netif)
		return -1;

	/* Store port_source in host byte order to match Send() */
	net_proto_tcp_conn_set (conn, netif, ntohs (addr->sin_port), 0, 0);
	conn->bind = 1;
	return 0;
}

int net_proto_tcp_listen (int fd, int backlog)
{
	(void) backlog;
	proto_tcp_conn_t *conn = net_proto_tcp_conn_find (fd);
	if (!conn)
		return -1;

	return 0;
}

int _WaitForAck (struct proto_tcp_conn_context *context, long timeout)
{
	unsigned long startTime = GetTickCount ();
	do {
		if (context->checkedask == context->seq)
			return 0;
		if (context->fState == TCP_SOCKET_STATE_CLOSED)
			return -1;
		Sleep (1);
	} while ((long) (GetTickCount () - startTime) < timeout);

	return -1;
}

/* Create new TCP backlog entry */
int net_proto_tcp_backlog_add (proto_tcp_conn_t *conn, net_ipv4 ip, net_port port, unsigned seq)
{
	if (!conn)
		return 0;

	proto_tcp_backlog_t *backlog = (proto_tcp_backlog_t *) NEW (sizeof (proto_tcp_backlog_t));
	if (!backlog)
		return 0;

	backlog->conn = conn;
	backlog->ip = ip;
	backlog->port = port;
	backlog->seq = seq;

	backlog->next = &proto_tcp_backlog_list;
	backlog->prev = proto_tcp_backlog_list.prev;
	backlog->prev->next = backlog;
	backlog->next->prev = backlog;

	return conn->fd;
}

proto_tcp_conn_t *net_proto_tcp_conn_check (net_ipv4 ip_dest, net_port port_dest_net, net_ipv4 ip_src, net_port port_src_net, unsigned char *ret)
{
	*ret = 0;
	proto_tcp_conn_t *conn;
	proto_tcp_conn_t *listen_conn = NULL;
	net_port port_dest_host = ntohs (port_dest_net);

	for (conn = proto_tcp_conn_list.next; conn != &proto_tcp_conn_list; conn = conn->next) {
		if (conn->port_source != port_dest_host)
			continue;
		if (conn->ip_source != 0 && conn->ip_source != ip_dest)
			continue;

		if (!conn->bind && conn->ip_dest == ip_src && conn->port_dest == port_src_net) {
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

int net_proto_tcp_accept (int fd, sockaddr_in *addr, socklen_t *addrlen)
{
	proto_tcp_conn_t *conn = net_proto_tcp_conn_find (fd);
	if (!conn)
		return -1;

	unsigned found = 0;
	proto_tcp_backlog_t *backlog = 0;

	if (!(conn->flags & O_NONBLOCK)) {
		while (!found) {
			for (backlog = proto_tcp_backlog_list.next; backlog != &proto_tcp_backlog_list; backlog = backlog->next) {
				if (backlog->conn == conn) {
					found = 1;
					break;
				}
			}
			if (!found)
				Sleep (1);
		}
	} else {
		for (backlog = proto_tcp_backlog_list.next; backlog != &proto_tcp_backlog_list; backlog = backlog->next) {
			if (backlog->conn == conn) {
				found = 1;
				break;
			}
		}
	}

	if (!found)
		return -1;

	net_ipv4 ip = backlog->ip;
	net_port port = backlog->port;
	unsigned seq = backlog->seq;

	backlog->next->prev = backlog->prev;
	backlog->prev->next = backlog->next;
	DEL (backlog);

	int ret = net_proto_tcp_conn_invite (conn, ip, port, seq);
	if (ret < 1)
		return -1;

	fd_t *fd_new = fd_create (FD_SOCK);
	if (!fd_new)
		return -1;

	if (net_proto_tcp_conn_add (fd_new) != 0) {
		fd_delete (fd_new);
		return -1;
	}

	proto_tcp_conn_t *conn_new = net_proto_tcp_conn_find (fd_new->id);
	if (!conn_new) {
		fd_delete (fd_new);
		return -1;
	}

	net_proto_tcp_conn_set (conn_new, conn->netif, conn->port_source, ip, port);
	conn_new->seq = 2; /* SYN-ACK used seq=1 */
	conn_new->checkedask = 2;
	conn_new->fNextSequence = conn_new->ack = ntohl (seq) + 1;
	conn_new->fState = conn_new->fRemoteState = TCP_SOCKET_STATE_OPEN;
	conn_new->close_wait_time = 0;

	if (addr) {
		addr->sin_addr = ip;
		addr->sin_port = port;
		addr->sin_family = AF_INET;
	}
	if (addrlen)
		*addrlen = sizeof (sockaddr_in);

	return fd_new->id;
}

int net_proto_tcp_select (int readfd, int writefd, int exceptfd)
{
	int fd = readfd ? readfd : (writefd ? writefd : exceptfd);
	proto_tcp_conn_t *conn = net_proto_tcp_conn_find (fd);
	if (!conn)
		return -1;

	if (conn->bind) {
		proto_tcp_backlog_t *backlog;
		for (backlog = proto_tcp_backlog_list.next; backlog != &proto_tcp_backlog_list; backlog = backlog->next) {
			if (backlog->conn == conn)
				return 1;
		}
		return 0;
	}

	if (conn->fState == TCP_SOCKET_STATE_CLOSED || conn->fRemoteState != TCP_SOCKET_STATE_OPEN)
		return 1;
	if (conn->fFirstPacket != NULL)
		return 1;

	return 0;
}

int net_proto_tcp_write (netif_t *eth, net_ipv4 dest, proto_tcp_t *tcp, char *data, unsigned len)
{
	if (!eth || !eth->dev || !tcp)
		return 0;
	if (len && !data)
		return 0;

	mac_addr_t mac_dest;
	unsigned get = arp_cache_get (dest, &mac_dest);
	if (!get) {
		arp_send_request (eth, dest);
		for (unsigned i = 0; i < 40; i++) {
			get = arp_cache_get (dest, &mac_dest);
			if (get)
				break;
			if (i == 20)
				arp_send_request (eth, dest);
			Sleep (10);
		}
		if (!get)
			return 0;
	}

	packet_t packet;
	memset (&packet, 0, sizeof (packet_t));
	memcpy (&packet.mac_source, eth->dev->dev_addr, 6);
	memcpy (&packet.mac_dest, mac_dest, 6);
	packet.type = NET_PACKET_TYPE_IPV4;

	proto_ip_t ip;
	memset (&ip, 0, sizeof (proto_ip_t));
	ip.ver = 4;
	ip.head_len = 5;
	ip.flags = 0x40; /* DF */
	ip.frag = 0;
	ip.ttl = 64;
	ip.checksum = 0;
	ip.proto = NET_PROTO_IP_TYPE_TCP;
	ip.ip_source = eth->ip;
	ip.ip_dest = dest;

	unsigned l = (unsigned) tcp->data_offset * 4;
	if (l < 20)
		l = 20;

	if (l + len > NET_PACKET_MTU)
		return 0;

	/* Fixed: IPv4 total length = 20 (IP header) + l (TCP header) + len (data) */
	ip.total_len = swap16 ((unsigned short) (20 + l + len));

	char *buf_tcp = (char *) NEW (l + len);
	if (!buf_tcp)
		return 0;

	memcpy (buf_tcp, (char *) tcp, l);
	if (len)
		memcpy (buf_tcp + l, data, len);

	proto_tcp_t *tcp_ = (proto_tcp_t *) buf_tcp;
	tcp_->checksum = 0;
	tcp_->checksum = checksum16_tcp (eth->ip, dest, buf_tcp, (int) (l + len));

	unsigned ret = net_proto_ip_send (eth, &packet, &ip, buf_tcp, l + len);
	DEL (buf_tcp);
	return (int) ret;
}

/* Server SYN-ACK reply */
int net_proto_tcp_conn_invite (proto_tcp_conn_t *conn, net_ipv4 ip, net_port port, unsigned seq)
{
	if (!conn)
		return 0;

	proto_tcp_t tcp;
	memset (&tcp, 0, sizeof (proto_tcp_t));

	uint32_t hseq = ntohl (seq);
	tcp.port_source = htons (conn->port_source);
	tcp.port_dest = port;
	tcp.seq = htonl (1);
	tcp.ack = htonl (hseq + 1);
	tcp.res = 0;
	tcp.data_offset = 5;
	tcp.flags = TCP_SYN | TCP_ACK;
	tcp.window = htons (65535);
	tcp.checksum = 0;

	int ret = net_proto_tcp_write (conn->netif, ip, &tcp, 0, 0);
	if (ret > 0) {
		conn->state = PROTO_TCP_CONN_STATE_READY;
		return 1;
	}
	return -1;
}

int net_proto_tcp_conn_add (fd_t *fd)
{
	if (!fd)
		return -1;

	proto_tcp_conn_t *conn = (proto_tcp_conn_t *) NEW (sizeof (proto_tcp_conn_t));
	if (!conn) {
		errno_set (ENOMEM);
		return -1;
	}

	memset (conn, 0, sizeof (proto_tcp_conn_t));
	conn->fd = (unsigned short) fd->id;

	conn->next = &proto_tcp_conn_list;
	conn->prev = proto_tcp_conn_list.prev;
	conn->prev->next = conn;
	conn->next->prev = conn;

	return 0;
}

int net_proto_tcp_conn_set (proto_tcp_conn_t *conn, netif_t *eth, net_port port_source, net_ipv4 ip_dest, net_port port_dest)
{
	if (!conn || !eth)
		return 0;

	conn->ip_source = eth->ip;
	conn->ip_dest = ip_dest;
	conn->port_source = port_source;
	conn->port_dest = port_dest;

	proto_tcp_seq += 64;
	conn->seq = proto_tcp_seq;
	conn->ack = 0;
	conn->state = PROTO_TCP_CONN_STATE_ESTABILISH;
	conn->netif = eth;
	conn->len = 0;

	conn->fFirstPacket = NULL;
	conn->fLastPacket = NULL;
	conn->fFirstSentPacket = NULL;
	conn->fLastSentPacket = NULL;
	conn->fState = TCP_SOCKET_STATE_INITIAL;
	conn->fRemoteState = TCP_SOCKET_STATE_INITIAL;
	conn->close_wait_time = 0;

	return 1;
}

proto_tcp_conn_t *net_proto_tcp_conn_find (int fd)
{
	proto_tcp_conn_t *conn;
	for (conn = proto_tcp_conn_list.next; conn != &proto_tcp_conn_list; conn = conn->next) {
		if (conn->fd == (unsigned short) fd)
			return conn;
	}
	return 0;
}

unsigned init_net_proto_tcp ()
{
	proto_tcp_conn_list.next = &proto_tcp_conn_list;
	proto_tcp_conn_list.prev = &proto_tcp_conn_list;

	proto_tcp_backlog_list.next = &proto_tcp_backlog_list;
	proto_tcp_backlog_list.prev = &proto_tcp_backlog_list;

	proto_tcp_seq = 0x1000;
	tcp_ensure_lock ();
	return 1;
}

/* ChainBuffer utilities */
struct ChainBuffer *DetachNext (struct ChainBuffer *buffer)
{
	if (!buffer->fNext)
		return NULL;

	struct ChainBuffer *next = buffer->fNext;
	buffer->fNext = NULL;
	next->fFlags |= CHAIN_BUFFER_HEAD;
	buffer->fTotalSize = buffer->fSize;
	return next;
}

void Append (struct ChainBuffer *buffer, struct ChainBuffer *next)
{
	if (!next)
		return;

	if (buffer->fNext)
		Append (buffer->fNext, next);
	else
		buffer->fNext = next;

	buffer->fTotalSize = buffer->fSize + buffer->fNext->fTotalSize;
}

void Flatten (struct ChainBuffer *this, void *_buffer)
{
	unsigned char *buffer = (unsigned char *) _buffer;
	if (this->fData && this->fSize > 0) {
		memcpy (buffer, this->fData, this->fSize);
		buffer += this->fSize;
	}
	if (this->fNext)
		Flatten (this->fNext, buffer);
}

void Init (struct ChainBuffer *this, void *data, uint32_t size, struct ChainBuffer *next, uint32_t flags)
{
	this->fFlags = flags | CHAIN_BUFFER_HEAD;
	this->fSize = size;
	this->fTotalSize = this->fSize;
	this->fData = data;
	this->fNext = NULL;
	Append (this, next);
}

void Destroy (struct ChainBuffer *this)
{
	struct ChainBuffer *next = this->fNext;
	this->fNext = NULL;
	if ((this->fFlags & CHAIN_BUFFER_FREE_DATA) && this->fData) {
		DEL (this->fData);
		this->fData = NULL;
	}
	if (!(this->fFlags & CHAIN_BUFFER_EMBEDDED_DATA))
		this->fSize = 0;
	this->fTotalSize = this->fSize;
	if (next) {
		if (next->fFlags & CHAIN_BUFFER_ON_STACK)
			Destroy (next);
		else
			DEL (next);
	}
}

void ChainBuffer (struct ChainBuffer *this, void *data, uint32_t size, struct ChainBuffer *next, bool freeData)
{
	Init (this, data, size, next, CHAIN_BUFFER_ON_STACK | (freeData ? CHAIN_BUFFER_FREE_DATA : 0));
}

/* Non-zero LFSR PRNG for TCP ISN */
unsigned int _rand32 (void)
{
	static unsigned int next = 0;
	if (next == 0) {
		next = (unsigned int) (GetTickCount () ^ 0x5A3C19F7U);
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

int SetTo (struct TCPPacket *packet, const void *data, int size, net_ipv4 sourceAddress,
	uint16_t sourcePort, net_ipv4 destinationAddress, uint16_t destinationPort,
	uint32_t sequenceNumber, uint32_t acknowledgmentNumber, uint8_t flags)
{
	if (size < 0 || (data == NULL && size > 0))
		return -1;

	if (size > 0) {
		packet->fData = NEW (size);
		if (packet->fData == NULL)
			return -1;
		memcpy (packet->fData, data, size);
	} else {
		packet->fData = NULL;
	}

	packet->fSize = size;
	packet->fSourceAddress = sourceAddress;
	packet->fSourcePort = sourcePort;
	packet->fDestinationAddress = destinationAddress;
	packet->fDestinationPort = destinationPort;
	packet->fSequenceNumber = sequenceNumber;
	packet->fAcknowledgmentNumber = acknowledgmentNumber;
	packet->fFlags = flags;
	packet->fNext = NULL;

	return 0;
}

bool ProvidesSequenceNumber (struct TCPPacket *packet, uint32_t sequenceNumber)
{
	return packet->fSequenceNumber <= sequenceNumber
		&& packet->fSequenceNumber + (uint32_t) packet->fSize > sequenceNumber;
}

int WindowSize ()
{
	return 65535;
}

int Send (netif_t *eth, uint16_t sourcePort, net_ipv4 destinationAddress,
	uint16_t destinationPort, uint32_t sequenceNumber,
	uint32_t acknowledgmentNumber, uint8_t flags, uint16_t windowSize,
	struct ChainBuffer *buffer)
{
	if (!eth || !buffer)
		return -1;

	struct proto_tcp_t header;
	struct ChainBuffer headerBuffer;

	ChainBuffer (&headerBuffer, (void *) &header, sizeof (header), buffer, false);

	memset (&header, 0, sizeof (header));
	header.port_source = htons (sourcePort);
	header.port_dest = destinationPort;
	header.seq = htonl (sequenceNumber);
	header.ack = htonl (acknowledgmentNumber);
	header.data_offset = 5;
	header.flags = flags;
	header.window = htons (windowSize);
	header.res = 0;
	header.urgentPointer = 0;
	header.checksum = 0;

	header.checksum = htons (_ChecksumBuffer (&headerBuffer,
		eth->ip, destinationAddress, (unsigned short) headerBuffer.fTotalSize));

	return ___Send (destinationAddress, IPPROTO_TCP, &headerBuffer);
}

void _EnqueueOutgoingPacket (struct TCPPacket *packet, struct proto_tcp_conn_context *this)
{
	if (this->fLastSentPacket != NULL) {
		this->fLastSentPacket->fNext = packet;
		this->fLastSentPacket = packet;
	} else {
		this->fFirstSentPacket = this->fLastSentPacket = packet;
	}
}

int Close (struct proto_tcp_conn_context *context)
{
	if (!context)
		return -1;

	if (!context->bind && context->fState == TCP_SOCKET_STATE_OPEN) {
		struct TCPPacket *packet = (struct TCPPacket *) NEW (sizeof (struct TCPPacket));
		if (packet) {
			int error = SetTo (packet, NULL, 0, context->ip_source, context->port_source,
				context->ip_dest, context->port_dest, context->seq, context->ack,
				TCP_FIN | TCP_ACK);
			if (error == 0) {
				context->fState = TCP_SOCKET_STATE_FIN_SENT;
				if (SSend (context, packet, true) >= 0) {
					context->seq++;
					_WaitForState (context, TCP_SOCKET_STATE_CLOSED, 500);
				} else {
					_FreePacket (packet);
				}
			} else {
				_FreePacket (packet);
			}
		}
	}

	tcp_ensure_lock ();
	Lock (&mutex_tcp);

	/* Unlink from active connection list before freeing */
	context->next->prev = context->prev;
	context->prev->next = context->next;

	/* Free all queued RX packets */
	struct TCPPacket *p = context->fFirstPacket;
	while (p) {
		struct TCPPacket *nxt = p->fNext;
		_FreePacket (p);
		p = nxt;
	}
	context->fFirstPacket = context->fLastPacket = NULL;

	/* Free all queued unacked TX packets */
	p = context->fFirstSentPacket;
	while (p) {
		struct TCPPacket *nxt = p->fNext;
		_FreePacket (p);
		p = nxt;
	}
	context->fFirstSentPacket = context->fLastSentPacket = NULL;

	Unlock (&mutex_tcp);

	DEL (context);
	return 0;
}

int Write (struct proto_tcp_conn_context *context, const void *buffer, int bufferSize)
{
	if (!context || !buffer || bufferSize <= 0)
		return -1;

	if (context->fState != TCP_SOCKET_STATE_OPEN)
		return -1;

	const unsigned char *ptr = (const unsigned char *) buffer;
	int remaining = bufferSize;
	int total_sent = 0;

	while (remaining > 0) {
		int chunk = (remaining > 1400) ? 1400 : remaining;

		struct TCPPacket *packet = (struct TCPPacket *) NEW (sizeof (struct TCPPacket));
		if (!packet)
			return total_sent > 0 ? total_sent : -1;

		int error = SetTo (packet, ptr, chunk, context->ip_source, context->port_source,
			context->ip_dest, context->port_dest, context->seq, context->ack,
			TCP_PSH | TCP_ACK);
		if (error != 0) {
			_FreePacket (packet);
			return total_sent > 0 ? total_sent : -1;
		}

		int sent = SSend (context, packet, true);
		if (sent < 0) {
			_FreePacket (packet);
			return total_sent > 0 ? total_sent : -1;
		}

		/* Wait for peer ACK (retry once after 1000ms) */
		if (_WaitForAck (context, 1000) != 0) {
			if (context->fState == TCP_SOCKET_STATE_CLOSED)
				return total_sent > 0 ? total_sent : -1;
			_ResendQueue (context);
			if (_WaitForAck (context, 1500) != 0)
				return total_sent > 0 ? total_sent : -1;
		}

		ptr += chunk;
		remaining -= chunk;
		total_sent += chunk;
	}

	return total_sent;
}

void Acknowledge (struct proto_tcp_conn_context *context, uint32_t number)
{
	struct TCPPacket *packet;
	for (packet = context->fFirstSentPacket; packet != NULL; packet = context->fFirstSentPacket) {
		uint32_t end_seq = packet->fSequenceNumber + (uint32_t) packet->fSize;
		if (packet->fFlags & (TCP_SYN | TCP_FIN))
			end_seq++;
		if ((int32_t) (number - end_seq) < 0)
			return;

		context->fFirstSentPacket = packet->fNext;
		_FreePacket (packet);
	}
	context->fLastSentPacket = NULL;
}

void ProcessPacket (struct proto_tcp_conn_context *context, struct TCPPacket *packet)
{
	/* Handle TCP RST immediately */
	if (packet->fFlags & TCP_RST) {
		context->fState = TCP_SOCKET_STATE_CLOSED;
		context->fRemoteState = TCP_SOCKET_STATE_CLOSED;
		_FreePacket (packet);
		return;
	}

	/* Handle SYN-ACK during active connect */
	if (context->fState == TCP_SOCKET_STATE_SYN_SENT) {
		if ((packet->fFlags & TCP_SYN) && (packet->fFlags & TCP_ACK)) {
			context->fNextSequence = context->ack = packet->fSequenceNumber + 1;
			context->checkedask = packet->fAcknowledgmentNumber;
			_FreePacket (packet);
			_Ack (context);
			context->fState = context->fRemoteState = TCP_SOCKET_STATE_OPEN;
			return;
		}
		_FreePacket (packet);
		return;
	}

	int has_fin = (packet->fFlags & TCP_FIN) ? 1 : 0;
	uint32_t pkt_seq = packet->fSequenceNumber;
	uint32_t pkt_len = (uint32_t) packet->fSize;

	/* Queue payload data if present */
	if (packet->fSize > 0) {
		if ((int32_t) (packet->fSequenceNumber + (uint32_t) packet->fSize - context->ack) <= 0) {
			/* Duplicate segment already acknowledged: re-ACK and drop */
			_FreePacket (packet);
			_Ack (context);
			return;
		}

		tcp_ensure_lock ();
		Lock (&mutex_tcp);

		if (context->fLastPacket == NULL) {
			packet->fNext = NULL;
			context->fFirstPacket = context->fLastPacket = packet;
		} else if ((int32_t) (packet->fSequenceNumber - context->fLastPacket->fSequenceNumber) > 0) {
			packet->fNext = NULL;
			context->fLastPacket->fNext = packet;
			context->fLastPacket = packet;
		} else if ((int32_t) (packet->fSequenceNumber - context->fFirstPacket->fSequenceNumber) < 0) {
			packet->fNext = context->fFirstPacket;
			context->fFirstPacket = packet;
		} else if (context->fFirstPacket->fSequenceNumber == packet->fSequenceNumber) {
			Unlock (&mutex_tcp);
			_FreePacket (packet);
			_Ack (context);
			return;
		} else {
			struct TCPPacket *q;
			int inserted = 0;
			for (q = context->fFirstPacket; q != NULL && q->fNext != NULL; q = q->fNext) {
				if (q->fSequenceNumber == packet->fSequenceNumber ||
					q->fNext->fSequenceNumber == packet->fSequenceNumber) {
					Unlock (&mutex_tcp);
					_FreePacket (packet);
					_Ack (context);
					return;
				}
				if ((int32_t) (q->fNext->fSequenceNumber - packet->fSequenceNumber) > 0) {
					packet->fNext = q->fNext;
					q->fNext = packet;
					inserted = 1;
					break;
				}
			}
			if (!inserted) {
				Unlock (&mutex_tcp);
				_FreePacket (packet);
				return;
			}
		}

		uint32_t old_ack = context->ack;
		/* Fast O(1) ACK advance for in-order tail appends; full scan only on OOO fill */
		if (pkt_seq == context->ack && packet->fNext == NULL) {
			context->ack = pkt_seq + pkt_len;
		} else {
			struct TCPPacket *scan = context->fFirstPacket;
			while (scan != NULL) {
				if (scan->fSequenceNumber <= context->ack &&
					scan->fSequenceNumber + (uint32_t) scan->fSize > context->ack) {
					context->ack = scan->fSequenceNumber + (uint32_t) scan->fSize;
				}
				scan = scan->fNext;
			}
		}

		Unlock (&mutex_tcp);

		if (has_fin) {
			context->fRemoteState = TCP_SOCKET_STATE_FIN_SENT;
			if (context->ack == pkt_seq + pkt_len)
				context->ack++;
			if (context->fState == TCP_SOCKET_STATE_FIN_SENT)
				context->fState = TCP_SOCKET_STATE_CLOSED;
			if (gs_ackPendingConn == context) { gs_ackPendingConn = NULL; gs_ackPendingPkts = 0; }
			_Ack (context);
			return;
		}

		/* Coalesce ACKs during RX bursts (every 4 segments, or immediately on OOO/burst end) */
		if (pkt_seq != old_ack) {
			if (gs_ackPendingConn == context) { gs_ackPendingConn = NULL; gs_ackPendingPkts = 0; }
			_Ack (context);
		} else {
			if (gs_ackPendingConn != NULL && gs_ackPendingConn != context)
				net_proto_tcp_flush_acks ();
			gs_ackPendingConn = context;
			gs_ackPendingPkts++;
			if (gs_ackPendingPkts >= 4) {
				gs_ackPendingConn = NULL;
				gs_ackPendingPkts = 0;
				_Ack (context);
			}
		}
		return;
	}

	/* Zero-length segment (ACK / FIN) */
	if (has_fin) {
		context->fRemoteState = TCP_SOCKET_STATE_FIN_SENT;
		if (context->ack == pkt_seq)
			context->ack = pkt_seq + 1;
		_Ack (context);
		if (context->fState == TCP_SOCKET_STATE_FIN_SENT)
			context->fState = TCP_SOCKET_STATE_CLOSED;
	} else if (context->fState == TCP_SOCKET_STATE_FIN_SENT && (packet->fFlags & TCP_ACK)) {
		if (context->fRemoteState == TCP_SOCKET_STATE_FIN_SENT) {
			context->fState = TCP_SOCKET_STATE_CLOSED;
		}
	}

	_FreePacket (packet);
}

struct TCPPacket *_PeekPacket (struct proto_tcp_conn_context *context)
{
	struct TCPPacket *packet;
	for (packet = context->fFirstPacket; packet != NULL; packet = packet->fNext) {
		if (ProvidesSequenceNumber (packet, context->fNextSequence))
			return packet;
	}
	return NULL;
}

struct TCPPacket *_DequeuePacket (struct proto_tcp_conn_context *context)
{
	if (context->fFirstPacket == NULL)
		return NULL;

	if (ProvidesSequenceNumber (context->fFirstPacket, context->fNextSequence)) {
		struct TCPPacket *packet = context->fFirstPacket;
		context->fFirstPacket = packet->fNext;
		if (context->fFirstPacket == NULL)
			context->fLastPacket = NULL;
		packet->fNext = NULL;
		return packet;
	}

	struct TCPPacket *packet;
	for (packet = context->fFirstPacket; packet != NULL && packet->fNext != NULL; packet = packet->fNext) {
		if (ProvidesSequenceNumber (packet->fNext, context->fNextSequence)) {
			struct TCPPacket *nextPacket = packet->fNext;
			packet->fNext = nextPacket->fNext;
			if (context->fLastPacket == nextPacket)
				context->fLastPacket = packet;
			nextPacket->fNext = NULL;
			return nextPacket;
		}
	}
	return NULL;
}

int ___Send (net_ipv4 destination, uint8_t protocol, struct ChainBuffer *buffer)
{
	if (!buffer)
		return -1;

	netif_t *netif = netif_findbyname ("eth0");
	if (!netif)
		return -1;

	struct proto_ip_t header;
	memset (&header, 0, sizeof (header));
	struct ChainBuffer headerBuffer;
	ChainBuffer (&headerBuffer, &header, sizeof (header), buffer, false);

	header.head_len = 5;
	header.ver = IP_PROTOCOL_VERSION_4;
	header.res0 = 0;
	header.total_len = htons ((uint16_t) headerBuffer.fTotalSize);
	header.ident = 0;
	header.flags = 0x40; /* DF bit (byte 6) */
	header.frag = 0;     /* Fragment offset low byte (byte 7) - MUST be zeroed! */
	header.ttl = IP_DEFAULT_TIME_TO_LIVE;
	header.proto = protocol;
	header.checksum = 0;
	header.ip_source = netif->ip;
	header.ip_dest = destination;

	header.checksum = htons (_Checksum (&header));

	mac_addr_t mac_dest;
	unsigned get = arp_cache_get (destination, &mac_dest);
	if (!get) {
		arp_send_request (netif, destination);
		for (unsigned i = 0; i < 40; i++) {
			get = arp_cache_get (destination, &mac_dest);
			if (get)
				break;
			if (i == 20)
				arp_send_request (netif, destination);
			Sleep (10);
		}
		if (!get)
			return -1;
	}

	return ESend (mac_dest, ETHERTYPE_IP, &headerBuffer);
}

int ESend (mac_addr_t destination, uint16_t protocol, struct ChainBuffer *buffer)
{
	(void) protocol;
	if (!buffer)
		return -1;

	size_t dataSize = buffer->fTotalSize;
	if (dataSize > ETHER_MAX_TRANSFER_UNIT)
		return -1;

	netif_t *netif = netif_findbyname ("eth0");
	if (!netif || !netif->dev)
		return -1;

	packet_t header;
	struct ChainBuffer headerBuffer;
	ChainBuffer (&headerBuffer, &header, sizeof (header), buffer, false);

	memcpy (header.mac_source, netif->dev->dev_addr, 6);
	memcpy (header.mac_dest, destination, 6);
	header.type = NET_PACKET_TYPE_IPV4;

	int totalSize = (int) headerBuffer.fTotalSize;
	if (totalSize > 2048)
		return -1;

	char fSendBuffer[2048];
	Flatten (&headerBuffer, fSendBuffer);

	if (dataSize < ETHER_MIN_TRANSFER_UNIT) {
		size_t paddingSize = ETHER_MIN_TRANSFER_UNIT - dataSize;
		memset ((uint8_t *) fSendBuffer + totalSize, 0, paddingSize);
		totalSize += (int) paddingSize;
	}

	unsigned bytesSent = net_packet_send2 (netif, fSendBuffer, (unsigned) totalSize);
	if ((int) bytesSent != totalSize)
		return -1;

	return 0;
}

int SSend (struct proto_tcp_conn_context *context, struct TCPPacket *packet, bool enqueue)
{
	netif_t *netif = context->netif ? context->netif : netif_findbyname ("eth0");
	if (!netif)
		return -1;

	struct ChainBuffer buffer;
	ChainBuffer (&buffer, (void *) packet->fData, (uint32_t) packet->fSize, NULL, false);

	int error = Send (netif, context->port_source, context->ip_dest, context->port_dest,
		packet->fSequenceNumber, context->ack, packet->fFlags,
		(uint16_t) WindowSize (), &buffer);
	if (error != 0)
		return -1;

	if (packet->fSequenceNumber == context->seq)
		context->seq += (uint32_t) packet->fSize;

	if (enqueue)
		_EnqueueOutgoingPacket (packet, context);

	return packet->fSize;
}

int _ResendQueue (struct proto_tcp_conn_context *context)
{
	netif_t *netif = context->netif ? context->netif : netif_findbyname ("eth0");
	if (!netif)
		return -1;

	struct TCPPacket *packet;
	for (packet = context->fFirstSentPacket; packet != NULL; packet = packet->fNext) {
		struct ChainBuffer buffer;
		ChainBuffer (&buffer, (void *) packet->fData, (uint32_t) packet->fSize, NULL, false);

		int error = Send (netif, context->port_source, context->ip_dest, context->port_dest,
			packet->fSequenceNumber, context->ack, packet->fFlags,
			(uint16_t) WindowSize (), &buffer);
		if (error != 0)
			return error;
	}
	return 0;
}

int _Ack (struct proto_tcp_conn_context *context)
{
	struct TCPPacket packet;
	memset (&packet, 0, sizeof (packet));

	int error = SetTo (&packet, NULL, 0, context->ip_source, context->port_source,
		context->ip_dest, context->port_dest, context->seq, context->ack, TCP_ACK);
	if (error != 0)
		return error;

	error = SSend (context, &packet, false);
	return (error < 0) ? -1 : 0;
}

int _WaitForState (struct proto_tcp_conn_context *conn, enum TCPSocketState state, long timeout)
{
	unsigned long startTime = GetTickCount ();
	do {
		if (conn->fState == state)
			return 0;
		if (state == TCP_SOCKET_STATE_OPEN && conn->fState == TCP_SOCKET_STATE_CLOSED)
			return -1;
		Sleep (1);
	} while ((long) (GetTickCount () - startTime) < timeout);

	return -1;
}

unsigned short _ChecksumBuffer (struct ChainBuffer *buffer, net_ipv4 source, net_ipv4 destination, unsigned short length)
{
	struct pseudo_header header = {
		source,
		destination,
		0,
		IPPROTO_TCP,
		htons (length)
	};

	struct ChainBuffer headerBuffer;
	ChainBuffer (&headerBuffer, &header, sizeof (header), buffer, false);

	unsigned short checksum = ip_checksum (&headerBuffer);
	DetachNext (&headerBuffer);
	return checksum;
}

unsigned short _ChecksumData (const void *data, unsigned short length, net_ipv4 source, net_ipv4 destination)
{
	struct ChainBuffer buffer;
	ChainBuffer (&buffer, (void *) data, length, NULL, false);
	return _ChecksumBuffer (&buffer, source, destination, length);
}

static proto_tcp_conn_t *_FindSocket (net_ipv4 remote_ip, net_port remote_port_net, net_port local_port_net)
{
	net_port local_port_host = ntohs (local_port_net);
	proto_tcp_conn_t *conn;

	for (conn = proto_tcp_conn_list.next; conn != &proto_tcp_conn_list; conn = conn->next) {
		if (!conn->bind &&
			conn->ip_dest == remote_ip &&
			conn->port_dest == remote_port_net &&
			conn->port_source == local_port_host) {
			return conn;
		}
	}
	return NULL;
}

int Read (proto_tcp_conn_t *conn, void *buffer, int bufferSize, int *bytesRead, long timeout)
{
	if (!conn || !bytesRead || bufferSize <= 0)
		return -1;

	*bytesRead = 0;

	unsigned long startTime = GetTickCount ();
	struct TCPPacket *packet = NULL;

	/* Wait for first contiguous packet or remote EOF */
	while (1) {
		tcp_ensure_lock ();
		Lock (&mutex_tcp);
		packet = _PeekPacket (conn);
		Unlock (&mutex_tcp);

		if (packet != NULL)
			break;

		if (conn->fRemoteState != TCP_SOCKET_STATE_OPEN || conn->fState == TCP_SOCKET_STATE_CLOSED)
			return 0; /* Clean EOF */

		if (timeout <= 0 || (long) (GetTickCount () - startTime) >= timeout)
			return (timeout == 0) ? 0 : -1;

		Sleep (1);
	}

	/* Drain all immediately available contiguous packets up to bufferSize and return */
	uint8_t *out = (uint8_t *) buffer;
	int remaining = bufferSize;

	tcp_ensure_lock ();
	Lock (&mutex_tcp);

	while (remaining > 0) {
		packet = _PeekPacket (conn);
		if (!packet)
			break;

		uint32_t packetOffset = conn->fNextSequence - packet->fSequenceNumber;
		int avail = packet->fSize - (int) packetOffset;
		if (avail <= 0) {
			struct TCPPacket *dq = _DequeuePacket (conn);
			_FreePacket (dq);
			continue;
		}

		int take = (avail > remaining) ? remaining : avail;
		if (out) {
			memcpy (out, (uint8_t *) packet->fData + packetOffset, take);
			out += take;
		}
		*bytesRead += take;
		remaining -= take;

		uint32_t nextSeq = conn->fNextSequence + (uint32_t) take;
		if (!ProvidesSequenceNumber (packet, nextSeq)) {
			struct TCPPacket *dq = _DequeuePacket (conn);
			_FreePacket (dq);
		}
		conn->fNextSequence = nextSeq;
	}

	Unlock (&mutex_tcp);
	return *bytesRead;
}

void HandleIPPacket (net_ipv4 sourceIP, net_ipv4 destinationIP, const void *data, size_t size)
{
	if (data == NULL || size < sizeof (proto_tcp_t))
		return;

	const proto_tcp_t *header = (const proto_tcp_t *) data;
	unsigned hdr_len = (unsigned) header->data_offset * 4;
	if (hdr_len < sizeof (proto_tcp_t) || hdr_len > size)
		return;

	uint16_t chksum = _ChecksumData (data, (unsigned short) size, sourceIP, destinationIP);
	if (chksum != 0)
		return;

	uint16_t source = ntohs (header->port_source);
	uint16_t destination = ntohs (header->port_dest);
	uint32_t sequenceNumber = ntohl (header->seq);
	uint32_t ackedNumber = ntohl (header->ack);

	if (header->data_offset > 5) {
		const uint8_t *option = (const uint8_t *) data + sizeof (proto_tcp_t);
		const uint8_t *opt_end = (const uint8_t *) data + hdr_len;
		while (option < opt_end) {
			uint8_t optionKind = option[0];
			if (optionKind == 0)
				break;
			if (optionKind == 1) {
				option++;
				continue;
			}
			if (option + 1 >= opt_end)
				break;
			uint8_t optionLength = option[1];
			if (optionLength < 2)
				break; /* Prevent infinite loop on malformed option */
			option += optionLength;
		}
	}

	proto_tcp_conn_t *socket = _FindSocket (sourceIP, header->port_source, header->port_dest);
	if (socket == NULL) {
		/* Check listening sockets for incoming SYN */
		if ((header->flags & TCP_SYN) && !(header->flags & TCP_ACK)) {
			unsigned char match = 0;
			proto_tcp_conn_t *listen_conn = net_proto_tcp_conn_check (destinationIP,
				header->port_dest, sourceIP, header->port_source, &match);
			if (listen_conn && match == 1) {
				net_proto_tcp_backlog_add (listen_conn, sourceIP, header->port_source, header->seq);
			}
		}
		return;
	}

	if (header->flags & TCP_ACK) {
		Acknowledge (socket, ackedNumber);
		socket->checkedask = ackedNumber;
	}

	struct TCPPacket *packet = (struct TCPPacket *) NEW (sizeof (struct TCPPacket));
	if (!packet)
		return;

	int error = SetTo (packet, (const uint8_t *) data + hdr_len,
		(int) (size - hdr_len), sourceIP, source, destinationIP,
		destination, sequenceNumber, ackedNumber, header->flags);

	if (error == 0)
		ProcessPacket (socket, packet);
	else
		_FreePacket (packet);
}

void Iterator (struct Iterator *iter, struct ChainBuffer *buffer)
{
	iter->fBuffer = buffer;
	iter->fOffset = -1;
	_Next (iter);
}

bool HasNext (struct Iterator *iter)
{
	return iter->fBuffer != NULL;
}

uint16_t Next (struct Iterator *iter)
{
	uint16_t byte = _NextByte (iter);
	return (uint16_t) ((byte << 8) | _NextByte (iter));
}

void _Next (struct Iterator *iter)
{
	while (iter->fBuffer) {
		iter->fOffset++;
		if (iter->fOffset < (int) iter->fBuffer->fSize)
			break;
		iter->fOffset = -1;
		iter->fBuffer = iter->fBuffer->fNext;
	}
}

uint8_t _NextByte (struct Iterator *iter)
{
	uint8_t byte = (iter->fBuffer ? ((uint8_t *) iter->fBuffer->fData)[iter->fOffset] : 0);
	_Next (iter);
	return byte;
}

uint16_t ip_checksum (struct ChainBuffer *buffer)
{
	struct Iterator it;
	Iterator (&it, buffer);

	uint32_t checksum = 0;
	while (HasNext (&it)) {
		checksum += Next (&it);
		while (checksum >> 16)
			checksum = (checksum & 0xffff) + (checksum >> 16);
	}
	return (uint16_t) (~checksum);
}

uint16_t _Checksum (struct proto_ip_t *header)
{
	struct ChainBuffer buffer;
	ChainBuffer (&buffer, (void *) header, (uint32_t) header->head_len * 4, NULL, false);
	return ip_checksum (&buffer);
}
