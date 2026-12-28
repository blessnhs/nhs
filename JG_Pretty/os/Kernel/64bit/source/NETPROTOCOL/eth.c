/**
 *  파일 : NETPROTOCOL/eth.c
 *
 *  전체 기능 : 랜카드(netdev)의 등록과 받은 묶음의 줄
 *    인터럽트가 받은 묶음을 돌려쓰는 줄(3072칸)에 넣으면, 네트워크 태스크가 꺼내 간다
 *
 *  이 파일을 쓰는 곳 : DriverKernel.c, NETWORK/e1000.c, NETWORK/pcnet32.c, NETWORK/rtl8169.c, WIN32/Win32API.c, NETPROTOCOL/packet.c
 */
#include "eth.h"
#include "if.h"
#include "../Synchronization.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Console.h"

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

/**
 *  잠금을 아직 만들지 않았으면 만들기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_NetTapRegister() → netdev_create() → eth_ensure_lock()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgNetRegisterAdapter() → netdev_create() → eth_ensure_lock()
 *  호출하는 곳 : netdev_create(), netdev_rx_add_queue(), netdev_rx()
 *  호출하는 함수 : InitializeSpinLock()
 */
static void eth_ensure_lock (void)
{
	if (!g_rx_lock_init) {
		InitializeSpinLock (&g_rx_spinlock);
		g_rx_lock_init = 1;
	}
}

/**
 *  랜카드를 네트워크에 등록하기 (eth0, eth1 … 이름을 붙인다)
 *
 *  입력   : addr_mac (mac_addr_t) - 하드웨어 주소
 *           read (unsigned (*) (char *, unsigned)) - 읽기 함수
 *           write (unsigned (*) (char *, unsigned)) - 보내기 함수
 *           addr_io (unsigned) - 포트 주소
 *  반환   : netdev_t* - 랜카드, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_NetTapRegister() → netdev_create()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgNetRegisterAdapter() → netdev_create()
 *  호출하는 곳 : dk_JgNetRegisterAdapter(), e1000_installDevice(), pcnet32_start(), rtl8169_installDevice(), w32_JG_NetTapRegister()
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), eth_ensure_lock(), printf(), memset(), memcpy(), sprintf(), netif_create()
 */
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
		printf ("netdev_create new fail \n");
		return 0;
	}

	memset (dev, 0, sizeof (struct netdev_t));
	memcpy (dev->dev_addr, (void *) addr_mac, sizeof (mac_addr_t));

	dev->name = (char *) NEW (sizeof (unsigned char) * 16);
	if (!dev->name) {
		printf ("netdev_create !dev->name fail \n");
		DEL (dev);
		return 0;
	}

	memset (dev->name, 0, 16);
	sprintf (dev->name, "eth%d", netdev_count);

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
		printf ("netdev_create !netif_create fail \n");
		DEL (dev->name);
		DEL (dev);
		return 0;
	}

	netdev_count++;
	return dev;
}

/**
 *  받은 묶음을 줄에 넣기 (인터럽트 안에서 불러도 된다)
 *
 *  기능   : ISR-safe ring enqueue: never sleeps or allocates heap memory
 *  입력   : dev (struct netdev_t*) - 랜카드
 *           buffer (char*) - 묶음
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 1 넣음, 0 줄이 가득 찼거나 잘못됨 (버려진다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_NetTapRx() → netdev_rx_add_queue()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgNetIndicateReceive() → netdev_rx_add_queue()
 *  호출하는 곳 : dk_JgNetIndicateReceive(), e1000_pollRx(), pcnet32_int_rx(), rtl8169_pollRx(), w32_JG_NetTapRx()
 *  호출하는 함수 : eth_ensure_lock(), LockForSpinLock(), UnlockForSpinLock(), memcpy()
 */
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

/**
 *  옛 방식의 줄 (쓰지 않는다)
 *
 *  입력   : dev (struct netdev_t*) - 랜카드
 *  반환   : netdev_buffer_queue_t* - 0
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
netdev_buffer_queue_t *netdev_rx_queue (struct netdev_t *dev)
{
	(void) dev;
	return 0;
}

/**
 *  옛 방식의 줄 비우기 (쓰지 않는다)
 *
 *  입력   : dev (struct netdev_t*) - 랜카드
 *           queue (netdev_buffer_queue_t*) - 쓰지 않는다
 *  반환   : unsigned - 1
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
unsigned netdev_rx_queue_flush (struct netdev_t *dev, netdev_buffer_queue_t *queue)
{
	(void) dev;
	(void) queue;
	return 1;
}

/**
 *  줄에서 묶음 하나 꺼내기
 *
 *  입력   : dev (struct netdev_t*) - 랜카드
 *           len (unsigned) - buf의 크기
 *  출력   : buf (char*) - 묶음
 *  반환   : int - 바이트 수, 없으면 0
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → netdev_rx()
 *  호출하는 곳 : task_net_packet()
 *  호출하는 함수 : eth_ensure_lock(), LockForSpinLock(), UnlockForSpinLock(), memcpy()
 */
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
