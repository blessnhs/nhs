#ifndef ARCH_i386
#undef CONFIG_DRV_PCNET32
#endif

#include "pcnet32.h"
#include "../PCI.h"
#include "../task.h"
#include "../Synchronization.h"
#include "../NETPROTOCOL/eth.h"
#include "../NETPROTOCOL/net.h"
#include "../AssemblyUtility.h"
#include "../DynamicMemory.h"
#include "../fat32/fat_filelib.h"
#include "../types.h"
#include "../consoleshell.h"

/* AMD Vendor ID */
#define AMD_VENDORID				0x1022

/* PCNet/Home Device IDs */
#define PCNET_DEVICEID				0x2000

/* I/O 32bit resources */
#define PCNET32_IO_APR				0x00
#define PCNET32_IO_RDP				0x10
#define PCNET32_IO_ADDR				0x12
#define	PCNET32_IO_RAP				0x14
#define	PCNET32_IO_BUSIF			0x16
#define PCNET32_IO_RESET			0x18
#define PCNET32_IO_BDP				0x1C

/* Ring sizes: 256 RX + 16 TX descriptors (2^8, 2^4). Without memory for the large RX ring: 16 */
#define PCNET32_BUF_ENC_TX 4
#define PCNET32_BUF_ENC_RX 8
#define PCNET32_BUF_ENC_RX_SMALL 4

#define PCNET32_RING_TX_SIZE			(1 << (PCNET32_BUF_ENC_TX))
#define PCNET32_RING_RX_SIZE			(1 << (PCNET32_BUF_ENC_RX))

#define PCNET32_RING_TX_BUF_LEN			2048
#define PCNET32_RING_RX_BUF_LEN			2048

/* CSR port definition */
#define PCNET32_CSR_STATUS			0x0

/* BCR port definition */
#define PCNET32_BCR_BUSCTL			0x12
#define PCNET32_BCR_SWMODE			0x14

/* PCnet32 CSR status */
#define PCNET32_STATUS_ERR			0x8000
#define PCNET32_STATUS_BABL			0x4000
#define PCNET32_STATUS_CERR			0x2000
#define PCNET32_STATUS_MISS			0x1000
#define PCNET32_STATUS_MERR			0x800
#define PCNET32_STATUS_RINT			0x400
#define PCNET32_STATUS_TINT			0x200
#define PCNET32_STATUS_IDON			0x100
#define PCNET32_STATUS_INTR			0x80
#define PCNET32_STATUS_IENA			0x40
#define PCNET32_STATUS_RXON			0x20
#define PCNET32_STATUS_TXON			0x10
#define PCNET32_STATUS_TDMD			0x8
#define PCNET32_STATUS_STOP			0x0004
#define PCNET32_STATUS_START			0x2
#define PCNET32_STATUS_INIT			0x1

/* Interrupt status definition */
#define PCNET32_INT_RST  			0x0000
#define PCNET32_INT_WINT 			0x0200
#define PCNET32_INT_RINT 			0x0400
#define PCNET32_INT_RERR 			0x1000
#define PCNET32_INT_WERR 			0x4000
#define PCNET32_INT_ERR  			0x8000

#define	LANCE_MUST_PAD		0x00000001
#define	LANCE_ENABLE_AUTOSELECT	0x00000002
#define	LANCE_SELECT_PHONELINE	0x00000004
#define	LANCE_MUST_UNRESET	0x00000008

#define	__PACKED__ __attribute__ ((__packed__))

/* init block structure */
struct pcnet32_init_t {
	unsigned short mode;
	unsigned short res1:4;
	unsigned short rlen:4;
	unsigned short res2:4;
	unsigned short tlen:4;
	unsigned char padr[6];
	unsigned short res3;
	unsigned ladrf1;
	unsigned ladrf2;
	unsigned rdra;
	unsigned tdra;
} __PACKED__;

/** Transmit Message Descriptor (SWSTYLE 2, 32-bit) */
struct pcnet32_ringtx_t {
	struct {
		unsigned tbadr;
	} tmd0;
	struct {
		unsigned bcnt:12;
		unsigned ones:4;
		unsigned res:7;
		unsigned bpe:1;
		unsigned enp:1;
		unsigned stp:1;
		unsigned def:1;
		unsigned one:1;
		unsigned ltint:1;
		unsigned nofcs:1;
		unsigned err:1;
		unsigned own:1;
	} tmd1;
	struct {
		unsigned trc:4;
		unsigned res:12;
		unsigned tdr:10;
		unsigned rtry:1;
		unsigned lcar:1;
		unsigned lcol:1;
		unsigned exdef:1;
		unsigned uflo:1;
		unsigned buff:1;
	} tmd2;
	struct {
		unsigned res;
	} tmd3;
} __PACKED__;

/** Receive Message Descriptor (SWSTYLE 2, 32-bit) */
struct pcnet32_ringrx_t {
	struct {
		unsigned rbadr;
	} rmd0;
	struct {
		unsigned bcnt:12;
		unsigned ones:4;
		unsigned res:4;
		unsigned bam:1;
		unsigned lafm:1;
		unsigned pam:1;
		unsigned bpe:1;
		unsigned enp:1;
		unsigned stp:1;
		unsigned buff:1;
		unsigned crc:1;
		unsigned oflo:1;
		unsigned fram:1;
		unsigned err:1;
		unsigned own:1;
	} rmd1;
	struct {
		unsigned mcnt:12;
		unsigned zeros:4;
		unsigned rpc:8;
		unsigned rcc:8;
	} rmd2;
	struct {
		unsigned res;
	} rmd3;
} __PACKED__;

struct pcnet32_dev_t {
	unsigned char irq;
	pciDev_t *pcidev;
	unsigned short addr_io;
	mac_addr_t addr_mac;
	int lance_ver;
	int chip_ver;
};

static const struct lance_chip_type {
	int id_number;
	const char *name;
	int flags;
} chip_table[] = {
	{0x0000, "LANCE 7990", LANCE_MUST_PAD + LANCE_MUST_UNRESET},
	{0x0003, "PCnet/ISA 79C960", LANCE_ENABLE_AUTOSELECT},
	{0x2260, "PCnet/ISA+ 79C961", LANCE_ENABLE_AUTOSELECT},
	{0x2420, "PCnet/PCI 79C970", LANCE_ENABLE_AUTOSELECT},
	{0x2430, "PCnet32", LANCE_ENABLE_AUTOSELECT},
	{0x2621, "PCnet/PCI-II 79C970A", LANCE_ENABLE_AUTOSELECT},
	{0x2625, "PCnet-FAST III 79C973", LANCE_ENABLE_AUTOSELECT},
	{0x2626, "PCnet/HomePNA 79C978", LANCE_ENABLE_AUTOSELECT | LANCE_SELECT_PHONELINE},
	{0x0, "PCnet (unknown)", LANCE_ENABLE_AUTOSELECT},
};

/* 16-byte aligned static DMA rings & buffers in low 32-bit kernel address space */
static struct pcnet32_init_t g_pcnet_iblock __attribute__((aligned(16)));
static volatile struct pcnet32_ringtx_t g_pcnet_txring[PCNET32_RING_TX_SIZE] __attribute__((aligned(16)));
static volatile struct pcnet32_ringrx_t g_pcnet_rxring[PCNET32_RING_RX_SIZE] __attribute__((aligned(16)));
static unsigned char g_pcnet_txbuf[PCNET32_RING_TX_SIZE][PCNET32_RING_TX_BUF_LEN] __attribute__((aligned(16)));
static unsigned char g_pcnet_rxsmall[1 << PCNET32_BUF_ENC_RX_SMALL][PCNET32_RING_RX_BUF_LEN] __attribute__((aligned(16)));
static unsigned char *g_pcnet_rxbuf = 0;
static unsigned g_pcnet_rx_enc = PCNET32_BUF_ENC_RX_SMALL;
#define PCNET32_RX_COUNT	(1U << g_pcnet_rx_enc)
#define PCNET32_RX_BUF(i)	(g_pcnet_rxbuf + (unsigned) (i) * PCNET32_RING_RX_BUF_LEN)

static unsigned short g_pcnet_rx_idx = 0;
static unsigned short g_pcnet_tx_idx = 0;
static SPINLOCK g_pcnet_tx_lock;
static SPINLOCK g_pcnet_rx_lock;

struct pcnet32_ringtx_t *PCNET32_TXRING = 0;
struct pcnet32_ringrx_t *PCNET32_RXRING = 0;
struct pcnet32_init_t *iblock = 0;
struct pcnet32_dev_t *pcnet32_dev = 0;
static netdev_t *ifdev = 0;
QWORD init_block = 0;

/* I/O operations */
unsigned char pcnet32_read8 (struct pcnet32_dev_t *dev, unsigned short port)
{
	return InPortByte (dev->addr_io + port);
}

unsigned short pcnet32_read16 (struct pcnet32_dev_t *dev, unsigned short port)
{
	return InPortWord (dev->addr_io + port);
}

void pcnet32_write16 (struct pcnet32_dev_t *dev, unsigned short port, unsigned short val)
{
	OutPortWord (dev->addr_io + port, val);
}

unsigned pcnet32_read32 (struct pcnet32_dev_t *dev, unsigned short port)
{
	return InPortDWord (dev->addr_io + port);
}

void pcnet32_write32 (struct pcnet32_dev_t *dev, unsigned short port, unsigned val)
{
	OutPortDWord (dev->addr_io + port, val);
}

/* Register access */
unsigned pcnet32_read_csr (struct pcnet32_dev_t *dev, unsigned short reg)
{
	pcnet32_write32 (dev, PCNET32_IO_RAP, reg);
	return pcnet32_read32 (dev, PCNET32_IO_RDP);
}

void pcnet32_write_csr (struct pcnet32_dev_t *dev, unsigned short reg, unsigned short val)
{
	pcnet32_write32 (dev, PCNET32_IO_RAP, reg);
	pcnet32_write32 (dev, PCNET32_IO_RDP, val);
}

void pcnet32_write_bcr (struct pcnet32_dev_t *dev, unsigned short reg, unsigned short val)
{
	pcnet32_write32 (dev, PCNET32_IO_RAP, reg);
	pcnet32_write32 (dev, PCNET32_IO_BDP, val);
}

/* Prototypes */
unsigned pcnet32_ring_create (struct pcnet32_dev_t *dev, struct pcnet32_init_t *iblock_p);
unsigned pcnet32_start (struct pcnet32_dev_t *dev);
void pcnet32_int (pciDev_t *device);
unsigned pcnet32_int_rx (struct pcnet32_dev_t *dev);
unsigned pcnet32_tx (char *buf, unsigned len);
static void pcnet32_rx_poll_task (void);

unsigned pcnet32_read (char *buf, unsigned len)
{
	return pcnet32_acthandler (DEV_ACT_READ, buf, len);
}

unsigned pcnet32_write (char *buf, unsigned len)
{
	return pcnet32_acthandler (DEV_ACT_WRITE, buf, len);
}

pciDev_t *pcnet32_detect ()
{
	pciDev_t *pcidev = pcidev_find (AMD_VENDORID, PCNET_DEVICEID);
	return pcidev ? pcidev : 0;
}

unsigned pcnet32_ring_create (struct pcnet32_dev_t *dev, struct pcnet32_init_t *iblock_p)
{
	unsigned short index;

	if (!g_pcnet_rxbuf) {
		/* Not in .bss: Kernel64.bin contains it. The card can address the first 4GB only. */
		QWORD big = (QWORD) NEW (PCNET32_RING_RX_SIZE * PCNET32_RING_RX_BUF_LEN);
		if (big && big + PCNET32_RING_RX_SIZE * PCNET32_RING_RX_BUF_LEN <= 0x100000000ULL) {
			g_pcnet_rxbuf = (unsigned char *) big;
			g_pcnet_rx_enc = PCNET32_BUF_ENC_RX;
		} else {
			if (big)
				DEL ((void *) big);
			g_pcnet_rxbuf = &g_pcnet_rxsmall[0][0];
			g_pcnet_rx_enc = PCNET32_BUF_ENC_RX_SMALL;
		}
	}

	memset ((void *) g_pcnet_txring, 0, sizeof (g_pcnet_txring));
	memset ((void *) g_pcnet_rxring, 0, sizeof (g_pcnet_rxring));

	for (index = 0; index < PCNET32_RING_TX_SIZE; index++) {
		g_pcnet_txring[index].tmd0.tbadr = (unsigned) (QWORD) &g_pcnet_txbuf[index][0];
		g_pcnet_txring[index].tmd1.own = 0;
		g_pcnet_txring[index].tmd1.ones = 0xf;
		g_pcnet_txring[index].tmd3.res = 0;
	}

	for (index = 0; index < PCNET32_RX_COUNT; index++) {
		g_pcnet_rxring[index].rmd0.rbadr = (unsigned) (QWORD) PCNET32_RX_BUF (index);
		g_pcnet_rxring[index].rmd1.bcnt = (unsigned) (-PCNET32_RING_RX_BUF_LEN) & 0x0fff;
		g_pcnet_rxring[index].rmd1.ones = 0xf;
		g_pcnet_rxring[index].rmd2.zeros = 0x0;
		g_pcnet_rxring[index].rmd3.res = 0;
		g_pcnet_rxring[index].rmd1.own = 1;
	}

	g_pcnet_rx_idx = 0;
	g_pcnet_tx_idx = 0;

	iblock_p->tdra = (unsigned) (QWORD) g_pcnet_txring;
	iblock_p->rdra = (unsigned) (QWORD) g_pcnet_rxring;
	return 1;
}

unsigned pcnet32_reset (struct pcnet32_dev_t *dev)
{
	if (!iblock) {
		Printf ("pcnet32_reset block is 0\n");
		return 0;
	}

	pcnet32_ring_create (dev, iblock);

	pcnet32_read32 (dev, PCNET32_IO_RESET);
	pcnet32_write32 (dev, PCNET32_IO_RESET, 0);

	/* Switch to 32-bit DWIO mode & SWSTYLE 2 */
	pcnet32_write32 (dev, PCNET32_IO_RDP, 0);
	pcnet32_write_bcr (dev, PCNET32_BCR_SWMODE, 0x0102 | 0x0300);

	iblock->mode = 0x0;
	iblock->rlen = g_pcnet_rx_enc;
	iblock->tlen = PCNET32_BUF_ENC_TX;
	memcpy (iblock->padr, dev->addr_mac, 6);
	/* Accept all multicast addresses (required for IPv6 NDP 33:33:xx:xx:xx:xx) */
	iblock->ladrf1 = (unsigned) ~0;
	iblock->ladrf2 = (unsigned) ~0;

	init_block = (QWORD) iblock;

	pcnet32_write_csr (dev, PCNET32_CSR_STATUS, PCNET32_STATUS_STOP);
	pcnet32_write_csr (dev, 1, (unsigned short) (init_block & 0xffff));
	pcnet32_write_csr (dev, 2, (unsigned short) ((init_block >> 16) & 0xffff));
	pcnet32_write_csr (dev, PCNET32_CSR_STATUS, PCNET32_STATUS_INIT);

	int timeout = 100000;
	while (!(pcnet32_read_csr (dev, PCNET32_CSR_STATUS) & PCNET32_STATUS_IDON) && --timeout > 0);

	pcnet32_write_csr (dev, PCNET32_CSR_STATUS,
		PCNET32_STATUS_IDON | PCNET32_STATUS_START | PCNET32_STATUS_IENA);

	return 1;
}

unsigned init_pcnet32 ()
{
	unsigned i = 0;

	pciDev_t *pcidev = pcnet32_detect ();
	if (!pcidev)
		return 0;

	struct pcnet32_dev_t *dev = (struct pcnet32_dev_t *) NEW (sizeof (struct pcnet32_dev_t));
	if (!dev)
		return 0;

	memset (dev, 0, sizeof (struct pcnet32_dev_t));
	InitializeSpinLock (&g_pcnet_tx_lock);
	InitializeSpinLock (&g_pcnet_rx_lock);

	PCNET32_TXRING = (struct pcnet32_ringtx_t *) g_pcnet_txring;
	PCNET32_RXRING = (struct pcnet32_ringrx_t *) g_pcnet_rxring;
	iblock = &g_pcnet_iblock;

	uint16_t pciCommandRegister = pci_configRead (pcidev, PCI_COMMAND, 2);
	pci_configWrite_word (pcidev, PCI_COMMAND, pciCommandRegister | PCI_CMD_IO | PCI_CMD_BUSMASTER);

	dev->irq = pcidev->irq;
	dev->pcidev = pcidev;

	uint8_t j;
	for (j = 0; j < 6; ++j) {
		if (pcidev->bar[j].memoryType == PCI_IO) {
			dev->addr_io = pcidev->bar[j].baseAddress;
			Printf ("\nCheck PCNet check io bar %d\n", j);
			break;
		}
	}

	/* Read MAC address from APROM */
	for (i = 0; i < 6; i++)
		dev->addr_mac[i] = pcnet32_read8 (dev, i);

	pcnet32_dev = dev;
	irq_installPCIHandler (dev->irq, pcnet32_int, pcidev);

	return pcnet32_start (dev);
}

unsigned pcnet32_start (struct pcnet32_dev_t *dev)
{
	iblock = &g_pcnet_iblock;
	memset (iblock, 0, sizeof (struct pcnet32_init_t));

	pcnet32_ring_create (dev, iblock);

	/* Pre-reset */
	pcnet32_read32 (dev, PCNET32_IO_RESET);
	pcnet32_write32 (dev, PCNET32_IO_RESET, 0);

	/* Switch to 32-bit DWIO mode & SWSTYLE 2 */
	pcnet32_write32 (dev, PCNET32_IO_RDP, 0);
	pcnet32_write_bcr (dev, PCNET32_BCR_SWMODE, 0x0102 | 0x0300);

	/* Auto-pad short TX frames (CSR4 APAD_XMT = bit 11) */
	unsigned csr4 = pcnet32_read_csr (dev, 4);
	pcnet32_write_csr (dev, 4, (unsigned short) (csr4 | 0x0800));

	iblock->mode = 0x0;
	iblock->rlen = g_pcnet_rx_enc;
	iblock->tlen = PCNET32_BUF_ENC_TX;
	memcpy (iblock->padr, dev->addr_mac, 6);
	/* Accept all multicast packets (IPv6 NDP solicited-node + all-nodes multicast) */
	iblock->ladrf1 = (unsigned) ~0;
	iblock->ladrf2 = (unsigned) ~0;

	init_block = (QWORD) iblock;

	pcnet32_write_csr (dev, PCNET32_CSR_STATUS, PCNET32_STATUS_STOP);
	pcnet32_write_csr (dev, 1, (unsigned short) (init_block & 0xffff));
	pcnet32_write_csr (dev, 2, (unsigned short) ((init_block >> 16) & 0xffff));
	pcnet32_write_csr (dev, PCNET32_CSR_STATUS, PCNET32_STATUS_INIT);

	int timeout = 100000;
	while (!(pcnet32_read_csr (dev, PCNET32_CSR_STATUS) & PCNET32_STATUS_IDON) && --timeout > 0);

	pcnet32_write_csr (dev, PCNET32_CSR_STATUS,
		PCNET32_STATUS_IDON | PCNET32_STATUS_START | PCNET32_STATUS_IENA);

	ifdev = netdev_create (dev->addr_mac, &pcnet32_read, &pcnet32_write, dev->addr_io);
	if (!ifdev)
		return 0;

	CreateTask (TASK_FLAGS_LOW | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM, 0, 0,
		(QWORD) pcnet32_rx_poll_task, TASK_LOADBALANCINGID);
	return 1;
}

/* Safety net: a missed interrupt costs a few ms instead of the whole network */
static void pcnet32_rx_poll_task (void)
{
	while (pcnet32_dev) {
		pcnet32_int_rx (pcnet32_dev);
		Sleep (2);
	}
	ExitTask ();
}

void pcnet32_int (pciDev_t *device)
{
	struct pcnet32_dev_t *dev = pcnet32_dev;
	if (!dev)
		return;

	unsigned status = pcnet32_read_csr (dev, PCNET32_CSR_STATUS);

	if (status & (PCNET32_STATUS_MERR | PCNET32_STATUS_BABL)) {
		LockForSpinLock (&g_pcnet_rx_lock);
		pcnet32_write_csr (dev, PCNET32_CSR_STATUS, PCNET32_STATUS_STOP);
		pcnet32_reset (dev);
		UnlockForSpinLock (&g_pcnet_rx_lock);
		return;
	}

	/* Clear interrupt status bits (BABL|CERR|MISS|MERR|RINT|TINT|IDON) and re-enable IENA */
	pcnet32_write_csr (dev, PCNET32_CSR_STATUS,
		(unsigned short) ((status & 0x7f00) | PCNET32_STATUS_IENA));

	/* Empty the ring only after the bits are cleared: a frame that arrives meanwhile then raises
	 * a new interrupt. MISS counts too: with a full ring the card reports nothing else, and
	 * ignoring it stopped reception for good. */
	if (status & (PCNET32_INT_RINT | PCNET32_STATUS_MISS))
		pcnet32_int_rx (dev);
}

unsigned pcnet32_int_rx (struct pcnet32_dev_t *dev)
{
	unsigned count = 0;

	LockForSpinLock (&g_pcnet_rx_lock);
	while (count < PCNET32_RX_COUNT) {
		volatile struct pcnet32_ringrx_t *rxd = &g_pcnet_rxring[g_pcnet_rx_idx];

		if (rxd->rmd1.own)
			break;

		if (!rxd->rmd1.err && rxd->rmd1.stp && rxd->rmd1.enp) {
			unsigned pkt_len = rxd->rmd2.mcnt;
			/* Strip 4-byte Ethernet FCS when present */
			if (pkt_len >= 18)
				pkt_len -= 4;
			if (pkt_len >= 14 && pkt_len <= PCNET32_RING_RX_BUF_LEN && ifdev) {
				netdev_rx_add_queue (ifdev, (char *) PCNET32_RX_BUF (g_pcnet_rx_idx), pkt_len);
			}
		}

		/* Return descriptor to controller AFTER copying packet data */
		rxd->rmd2.mcnt = 0;
		rxd->rmd2.zeros = 0;
		rxd->rmd1.bcnt = (unsigned) (-PCNET32_RING_RX_BUF_LEN) & 0x0fff;
		rxd->rmd1.ones = 0xf;
		rxd->rmd1.err = 0;
		rxd->rmd1.fram = 0;
		rxd->rmd1.oflo = 0;
		rxd->rmd1.crc = 0;
		rxd->rmd1.buff = 0;
		__asm__ volatile ("" ::: "memory");
		rxd->rmd1.own = 1;

		g_pcnet_rx_idx = (unsigned short) ((g_pcnet_rx_idx + 1) & (PCNET32_RX_COUNT - 1));
		count++;
	}
	UnlockForSpinLock (&g_pcnet_rx_lock);

	return 1;
}

unsigned pcnet32_tx (char *buf, unsigned len)
{
	if (!pcnet32_dev || !buf || len == 0 || len > PCNET32_RING_TX_BUF_LEN)
		return 0;

	LockForSpinLock (&g_pcnet_tx_lock);

	unsigned short idx = g_pcnet_tx_idx;
	volatile struct pcnet32_ringtx_t *txd = &g_pcnet_txring[idx];

	int spin = 50000;
	while (txd->tmd1.own && --spin > 0) {
		__asm__ volatile ("pause");
	}
	if (txd->tmd1.own) {
		UnlockForSpinLock (&g_pcnet_tx_lock);
		return 0;
	}

	unsigned send_len = len;
	memcpy ((void *) &g_pcnet_txbuf[idx][0], buf, len);
	if (send_len < 60) {
		memset ((void *) (&g_pcnet_txbuf[idx][0] + send_len), 0, 60 - send_len);
		send_len = 60;
	}

	txd->tmd0.tbadr = (unsigned) (QWORD) &g_pcnet_txbuf[idx][0];
	txd->tmd2.trc = 0;
	txd->tmd2.rtry = 0;
	txd->tmd2.lcar = 0;
	txd->tmd2.lcol = 0;
	txd->tmd2.exdef = 0;
	txd->tmd2.uflo = 0;
	txd->tmd2.buff = 0;
	txd->tmd3.res = 0;

	txd->tmd1.bcnt = (unsigned) (-(int) send_len) & 0x0fff;
	txd->tmd1.ones = 0xf;
	txd->tmd1.err = 0;
	txd->tmd1.stp = 1;
	txd->tmd1.enp = 1;
	txd->tmd1.nofcs = 0;
	txd->tmd1.ltint = 0;
	__asm__ volatile ("" ::: "memory");
	/* Hand descriptor to controller LAST */
	txd->tmd1.own = 1;

	g_pcnet_tx_idx = (unsigned short) ((idx + 1) & (PCNET32_RING_TX_SIZE - 1));

	/* Kick immediate transmit demand */
	pcnet32_write_csr (pcnet32_dev, PCNET32_CSR_STATUS,
		PCNET32_STATUS_TDMD | PCNET32_STATUS_IENA);

	UnlockForSpinLock (&g_pcnet_tx_lock);
	return 1;
}

char pcnet32_acthandler (unsigned act, char *block, unsigned block_len)
{
	switch (act) {
		case DEV_ACT_INIT:
			return (char) init_pcnet32 ();
		case DEV_ACT_READ:
			return 1;
		case DEV_ACT_WRITE:
			return (char) pcnet32_tx (block, block_len);
	}
	return 0;
}
