#include "eth.h"
#include "if.h"
#include "../Synchronization.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../console.h"

#define ETH_RX_RING_SLOTS 3072	/* One full TCP window (4MB) of 1500 byte frames */
#define ETH_RX_SLOT_SIZE  2048

typedef struct {
	unsigned short len;
	char buf[ETH_RX_SLOT_SIZE];
} eth_rx_slot_t;

static eth_rx_slot_t *g_rx_ring;	/* 2MB: too big for .bss, which must end below the 6MB boot stack */
static volatile unsigned int g_rx_head = 0;
static volatile unsigned int g_rx_tail = 0;
static SPINLOCK g_rx_spinlock;
static int g_rx_lock_init = 0;

unsigned char netdev_count = 0;

static void eth_ensure_lock (void)
{
	if (!g_rx_lock_init) {
		InitializeSpinLock (&g_rx_spinlock);
		g_rx_lock_init = 1;
	}
}

netdev_t *netdev_create (mac_addr_t addr_mac, unsigned (*read) (char *, unsigned), unsigned (*write) (char *, unsigned), unsigned addr_io)
{
	struct netdev_t *dev;

	eth_ensure_lock ();
	if (!g_rx_ring)
		g_rx_ring = (eth_rx_slot_t *) NEW (sizeof (eth_rx_slot_t) * ETH_RX_RING_SLOTS);
	if (!g_rx_ring)
		return 0;

	dev = (struct netdev_t *) NEW (sizeof (struct netdev_t));
	if (!dev) {
		Printf ("netdev_create new fail \n");
		return 0;
	}

	memset (dev, 0, sizeof (struct netdev_t));
	memcpy (dev->dev_addr, (void *) addr_mac, sizeof (mac_addr_t));

	dev->name = (char *) NEW (sizeof (unsigned char) * 16);
	if (!dev->name) {
		Printf ("netdev_create !dev->name fail \n");
		DEL (dev);
		return 0;
	}

	memset (dev->name, 0, 16);
	SPrintf (dev->name, "eth%d", netdev_count);

	dev->base_addr = addr_io;
	dev->read = read;
	dev->write = write;

	dev->info_rx = 0;
	dev->info_tx = 0;
	dev->queue_rx_cnt = 0;
	dev->queue_tx_cnt = 0;

	dev->queue_rx_list.next = &dev->queue_rx_list;
	dev->queue_rx_list.prev = &dev->queue_rx_list;
	dev->queue_tx_list.next = &dev->queue_tx_list;
	dev->queue_tx_list.prev = &dev->queue_tx_list;

	if (!netif_create (dev)) {
		Printf ("netdev_create !netif_create fail \n");
		DEL (dev->name);
		DEL (dev);
		return 0;
	}

	netdev_count++;
	return dev;
}

/* ISR-safe ring enqueue: never sleeps or allocates heap memory */
unsigned netdev_rx_add_queue (struct netdev_t *dev, char *buffer, unsigned len)
{
	if (!dev || !buffer || !g_rx_ring || len == 0 || len > ETH_RX_SLOT_SIZE)
		return 0;

	eth_ensure_lock ();
	LockForSpinLock (&g_rx_spinlock);

	unsigned int next_head = (g_rx_head + 1) % ETH_RX_RING_SLOTS;
	if (next_head == g_rx_tail) {
		/* Ring full: drop the new frame. Dropping the oldest would punch a hole at the
		 * front of the TCP window and force everything behind it to wait for a resend. */
		UnlockForSpinLock (&g_rx_spinlock);
		return 0;
	}

	g_rx_ring[g_rx_head].len = (unsigned short) len;
	memcpy (g_rx_ring[g_rx_head].buf, buffer, len);
	g_rx_head = next_head;

	dev->info_rx += len;

	UnlockForSpinLock (&g_rx_spinlock);
	return 1;
}

netdev_buffer_queue_t *netdev_rx_queue (struct netdev_t *dev)
{
	(void) dev;
	return 0;
}

unsigned netdev_rx_queue_flush (struct netdev_t *dev, netdev_buffer_queue_t *queue)
{
	(void) dev;
	(void) queue;
	return 1;
}

int netdev_rx (struct netdev_t *dev, char *buf, unsigned len)
{
	if (!dev || !buf || len == 0)
		return 0;

	eth_ensure_lock ();
	LockForSpinLock (&g_rx_spinlock);

	if (g_rx_tail == g_rx_head) {
		UnlockForSpinLock (&g_rx_spinlock);
		return 0;
	}

	unsigned l = g_rx_ring[g_rx_tail].len;
	if (l > len) {
		/* Drop oversized frame instead of wedging queue forever */
		g_rx_tail = (g_rx_tail + 1) % ETH_RX_RING_SLOTS;
		UnlockForSpinLock (&g_rx_spinlock);
		return 0;
	}

	memcpy (buf, g_rx_ring[g_rx_tail].buf, l);
	g_rx_tail = (g_rx_tail + 1) % ETH_RX_RING_SLOTS;

	UnlockForSpinLock (&g_rx_spinlock);
	return (int) l;
}
