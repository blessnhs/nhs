#include "eth.h"
#include "net.h"
#include "if.h"
#include "packet.h"
#include "../task.h"
#include "../Synchronization.h"
#include "../DynamicMemory.h"

extern netif_t netif_list;
extern unsigned long timer_ticks;
extern void net_proto_tcp_flush_acks (void);
extern void net_proto_tcp_timer (void);
extern int net_proto_tcp_loopback (void);

static SPINLOCK g_tx_pkt_lock;
static int g_tx_pkt_lock_init = 0;

static void packet_ensure_lock (void)
{
	if (!g_tx_pkt_lock_init) {
		InitializeSpinLock (&g_tx_pkt_lock);
		g_tx_pkt_lock_init = 1;
	}
}

unsigned net_packet_send (netif_t *netif, packet_t *packet, char *buf, unsigned len)
{
	if (!netif || !packet || !buf || !netif->dev || !netif->dev->write) {
		Printf ("net_packet_send failed\n");
		return 0;
	}

	if (14 + len > sizeof (netif->buf_tx))
		return 0;

	packet_ensure_lock ();
	LockForSpinLock (&g_tx_pkt_lock);

	memcpy (netif->buf_tx, (char *) packet, 14);
	memcpy (netif->buf_tx + 14, buf, len);

	unsigned ret = netif->dev->write ((char *) netif->buf_tx, 14 + len);
	if (ret)
		netif->dev->info_tx += 14 + len;

	UnlockForSpinLock (&g_tx_pkt_lock);
	return ret ? 1 : 0;
}

unsigned net_packet_send2 (netif_t *netif, char *buf, unsigned len)
{
	if (!netif || !buf || !netif->dev || !netif->dev->write) {
		Printf ("net_packet_send2 failed\n");
		return 0;
	}

	if (len == 0 || len > sizeof (netif->buf_tx))
		return 0;

	packet_ensure_lock ();
	LockForSpinLock (&g_tx_pkt_lock);

	memcpy (netif->buf_tx, buf, len);
	unsigned ret = netif->dev->write ((char *) netif->buf_tx, len);
	if (ret)
		netif->dev->info_tx += len;

	UnlockForSpinLock (&g_tx_pkt_lock);
	return ret ? len : 0;
}

/* Dispatch received Ethernet frame */
unsigned net_packet_handler (char *buf, unsigned len)
{
	if (!buf || len < sizeof (packet_t))
		return 0;

	packet_t *packet = (packet_t *) buf;
	unsigned payload_len = len - sizeof (packet_t);
	char *payload = buf + sizeof (packet_t);

	switch (packet->type) {
		case NET_PACKET_TYPE_IPV4:
			return net_proto_ip_handler (packet, payload, payload_len);
		case NET_PACKET_TYPE_ARP:
			return net_proto_arp_handler (packet, payload, payload_len);
		case NET_PACKET_TYPE_IPV6:
			return net_proto_ipv6_handler (packet, payload, payload_len);
	}

	return 1;
}

/* Background task polling received frames from NIC ring (batch-drained for high throughput) */
unsigned task_net_packet ()
{
	netif_t *netif;

	while (1) {
		int processed = 0;
		for (int burst = 0; burst < 32; burst++) {
			BOOL gotAny = FALSE;
			for (netif = netif_list.next; netif != &netif_list; netif = netif->next) {
				if (netif != 0 && netif->dev != 0) {
					int ret = netdev_rx (netif->dev, netif->buf_rx, 2048);
					if (ret > 0) {
						gotAny = TRUE;
						processed++;
						net_packet_handler (netif->buf_rx, (unsigned) ret);
					}
				}
			}
			if (!gotAny)
				break;
		}

		processed += net_proto_tcp_loopback ();
		net_proto_tcp_timer ();

		/* Flush any coalesced TCP ACKs immediately at end of RX burst (0ms delay) */
		if (processed > 0) {
			net_proto_tcp_flush_acks ();
			Schedule ();
		} else {
			Sleep (1);
		}
	}

	return 1;
}

unsigned init_packet ()
{
	packet_ensure_lock ();

	if (!init_net_proto_unix ()) {
		Printf ("init_net_proto_unix Fail\n");
		return 0;
	}

	if (!init_hostname ()) {
		Printf ("init_hostname Fail\n");
		return 0;
	}

	if (!init_net_proto_tcp ()) {
		Printf ("init_net_proto_tcp Fail\n");
		return 0;
	}

	if (!init_net_proto_tcp6 ()) {
		Printf ("init_net_proto_tcp6 Fail\n");
		return 0;
	}

	if (!init_net_proto_udp ()) {
		Printf ("init_net_proto_udp Fail\n");
		return 0;
	}

	if (!init_net_proto_udp6 ()) {
		Printf ("init_net_proto_udp6 Fail\n");
		return 0;
	}

	if (!init_net_proto_dns ()) {
		Printf ("init_net_proto_dns Fail\n");
		return 0;
	}

	if (!init_net_proto_tun6 ()) {
		Printf ("init_net_proto_tun6 Fail\n");
		return 0;
	}

	TCB *task_netcore = CreateTask (TASK_FLAGS_THREAD | TASK_FLAGS_HIGH, 0, 0,
		(QWORD) task_net_packet, TASK_LOADBALANCINGID);

	if (!task_netcore)
		return 0;

	return 1;
}
