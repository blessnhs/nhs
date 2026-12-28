/**
 *  파일 : NETWORK/pcnet32.c
 *
 *  전체 기능 : AMD PCnet 유선 랜카드 드라이버. QEMU의 기본 랜카드(pcnet)이고, 오래된 PC와 VMware에도 쓰였다
 *    카드와 드라이버는 메모리의 설명자 줄로 묶음을 주고받는다. own 비트가 1이면 카드의 차례다
 *    줄과 버퍼는 4GB 아래에 있어야 한다. 카드가 32비트 주소만 쓴다
 *
 *  이 파일을 쓰는 곳 : DriverManager.c
 */
#ifndef ARCH_i386
#undef CONFIG_DRV_PCNET32
#endif

#include "pcnet32.h"
#include "../PCI.h"
#include "../Task.h"
#include "../Synchronization.h"
#include "../NETPROTOCOL/eth.h"
#include "../NETPROTOCOL/net.h"
#include "../AssemblyUtility.h"
#include "../DynamicMemory.h"
#include "../FAT32/fat_filelib.h"
#include "../Types.h"
#include "../ConsoleShell.h"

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

// [비트] 보내기 16칸(2의 4제곱), 받기 256칸(2의 8제곱)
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
	// [비트] 비트 필드(이름과 비트 번호, 비트 0이 가장 아래): rlen 4~7, tlen 12~15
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
		// [비트] 비트 필드(이름과 비트 번호, 비트 0이 가장 아래): bcnt 0~11, ones 12~15, bpe 23, enp 24, stp 25, def 26, one 27, ltint 28, nofcs 29, err 30, own 31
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
		// [비트] 비트 필드(이름과 비트 번호, 비트 0이 가장 아래): trc 0~3, tdr 16~25, rtry 26, lcar 27, lcol 28, exdef 29, uflo 30, buff 31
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
		// [비트] 비트 필드(이름과 비트 번호, 비트 0이 가장 아래): bcnt 0~11, ones 12~15, bam 20, lafm 21, pam 22, bpe 23, enp 24, stp 25, buff 26, crc 27, oflo 28, fram 29,
		//        err 30, own 31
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
		// [비트] 비트 필드(이름과 비트 번호, 비트 0이 가장 아래): mcnt 0~11, rpc 16~23, rcc 24~31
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
	// [비트] LANCE_ENABLE_AUTOSELECT, LANCE_SELECT_PHONELINE 표시를 함께 쓴다
	{0x2626, "PCnet/HomePNA 79C978", LANCE_ENABLE_AUTOSELECT | LANCE_SELECT_PHONELINE},
	{0x0, "PCnet (unknown)", LANCE_ENABLE_AUTOSELECT},
};

/* 16-byte aligned static DMA rings & buffers in low 32-bit kernel address space */
static struct pcnet32_init_t g_pcnet_iblock __attribute__((aligned(16)));
static volatile struct pcnet32_ringtx_t g_pcnet_txring[PCNET32_RING_TX_SIZE] __attribute__((aligned(16)));
static volatile struct pcnet32_ringrx_t g_pcnet_rxring[PCNET32_RING_RX_SIZE] __attribute__((aligned(16)));
static unsigned char g_pcnet_txbuf[PCNET32_RING_TX_SIZE][PCNET32_RING_TX_BUF_LEN] __attribute__((aligned(16)));
// [비트] PCNET32_BUF_ENC_RX_SMALL번째 비트만 1인 값
static unsigned char g_pcnet_rxsmall[1 << PCNET32_BUF_ENC_RX_SMALL][PCNET32_RING_RX_BUF_LEN] __attribute__((aligned(16)));
static unsigned char *g_pcnet_rxbuf = 0;
static unsigned g_pcnet_rx_enc = PCNET32_BUF_ENC_RX_SMALL;
// [비트] 받기 칸의 수: 2를 여러 번 곱한 값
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

/**
 *  카드의 포트에서 8비트 읽기
 *
 *  기능   : I/O operations
 *  입력   : dev (struct pcnet32_dev_t*) - 랜카드
 *           port (unsigned short) - 레지스터 위치 (바이트)
 *  반환   : unsigned char - 값
 *  콜스택 : 부트로더 → START → Main() → … → dm_kernel_driver() → [gs_kernelDrivers] dm_start_pcnet32() → pcnet32_acthandler() → init_pcnet32() → pcnet32_read8()
 *  호출하는 곳 : init_pcnet32()
 *  호출하는 함수 : InPortByte
 */
unsigned char pcnet32_read8 (struct pcnet32_dev_t *dev, unsigned short port)
{
	return InPortByte (dev->addr_io + port);
}

/**
 *  카드의 포트에서 16비트 읽기
 *
 *  입력   : dev (struct pcnet32_dev_t*) - 랜카드
 *           port (unsigned short) - 레지스터 위치 (바이트)
 *  반환   : unsigned short - 값
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : InPortWord
 */
unsigned short pcnet32_read16 (struct pcnet32_dev_t *dev, unsigned short port)
{
	return InPortWord (dev->addr_io + port);
}

/**
 *  카드의 포트에 16비트 쓰기
 *
 *  입력   : dev (struct pcnet32_dev_t*) - 랜카드
 *           port (unsigned short) - 레지스터 위치 (바이트)
 *           val (unsigned short) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : OutPortWord
 */
void pcnet32_write16 (struct pcnet32_dev_t *dev, unsigned short port, unsigned short val)
{
	OutPortWord (dev->addr_io + port, val);
}

/**
 *  카드의 포트에서 32비트 읽기
 *
 *  입력   : dev (struct pcnet32_dev_t*) - 랜카드
 *           port (unsigned short) - 레지스터 위치 (바이트)
 *  반환   : unsigned - 값
 *  콜스택 : 부트로더 → START → Main() → … → [gs_kernelDrivers] dm_start_pcnet32() → pcnet32_acthandler() → init_pcnet32() → pcnet32_start() → pcnet32_read32()
 *  호출하는 곳 : pcnet32_read_csr(), pcnet32_reset(), pcnet32_start()
 *  호출하는 함수 : InPortDWord
 */
unsigned pcnet32_read32 (struct pcnet32_dev_t *dev, unsigned short port)
{
	return InPortDWord (dev->addr_io + port);
}

/**
 *  카드의 포트에 32비트 쓰기
 *
 *  입력   : dev (struct pcnet32_dev_t*) - 랜카드
 *           port (unsigned short) - 레지스터 위치 (바이트)
 *           val (unsigned) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → [gs_kernelDrivers] dm_start_pcnet32() → pcnet32_acthandler() → init_pcnet32() → pcnet32_start() → pcnet32_write32()
 *  호출하는 곳 : pcnet32_read_csr(), pcnet32_write_csr(), pcnet32_write_bcr(), pcnet32_reset(), pcnet32_start()
 *  호출하는 함수 : OutPortDWord
 */
void pcnet32_write32 (struct pcnet32_dev_t *dev, unsigned short port, unsigned val)
{
	OutPortDWord (dev->addr_io + port, val);
}

/**
 *  상태와 제어 레지스터(CSR) 읽기: 번호를 먼저 쓰고 값을 읽는다
 *
 *  기능   : Register access
 *  입력   : dev (struct pcnet32_dev_t*) - 랜카드
 *           reg (unsigned short) - 레지스터 번호
 *  반환   : unsigned - 값
 *  콜스택 : 부트로더 → START → Main() → … → [gs_kernelDrivers] dm_start_pcnet32() → pcnet32_acthandler() → init_pcnet32() → pcnet32_start() → pcnet32_read_csr()
 *  호출하는 곳 : pcnet32_reset(), pcnet32_start(), pcnet32_int()
 *  호출하는 함수 : pcnet32_write32(), pcnet32_read32()
 */
unsigned pcnet32_read_csr (struct pcnet32_dev_t *dev, unsigned short reg)
{
	pcnet32_write32 (dev, PCNET32_IO_RAP, reg);
	return pcnet32_read32 (dev, PCNET32_IO_RDP);
}

/**
 *  상태와 제어 레지스터(CSR) 쓰기
 *
 *  입력   : dev (struct pcnet32_dev_t*) - 랜카드
 *           reg (unsigned short) - 레지스터 번호
 *           val (unsigned short) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_kernel_driver() → [gs_kernelDrivers] dm_start_pcnet32() → pcnet32_acthandler() → pcnet32_tx() → pcnet32_write_csr()
 *  호출하는 곳 : pcnet32_reset(), pcnet32_start(), pcnet32_int(), pcnet32_tx()
 *  호출하는 함수 : pcnet32_write32()
 */
void pcnet32_write_csr (struct pcnet32_dev_t *dev, unsigned short reg, unsigned short val)
{
	pcnet32_write32 (dev, PCNET32_IO_RAP, reg);
	pcnet32_write32 (dev, PCNET32_IO_RDP, val);
}

/**
 *  버스 설정 레지스터(BCR) 쓰기
 *
 *  입력   : dev (struct pcnet32_dev_t*) - 랜카드
 *           reg (unsigned short) - 레지스터 번호
 *           val (unsigned short) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → [gs_kernelDrivers] dm_start_pcnet32() → pcnet32_acthandler() → init_pcnet32() → pcnet32_start() → pcnet32_write_bcr()
 *  호출하는 곳 : pcnet32_reset(), pcnet32_start()
 *  호출하는 함수 : pcnet32_write32()
 */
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

/**
 *  네트워크 층이 부르는 읽기 함수 (받은 것은 따로 줄에 넣으므로 할 일이 없다)
 *
 *  입력   : buf (char*) - 쓰지 않는다
 *           len (unsigned) - 쓰지 않는다
 *  반환   : unsigned - 1
 *  콜스택 : 부트로더 → START → Main() → … → [gs_kernelDrivers] dm_start_pcnet32() → pcnet32_acthandler() → init_pcnet32() → pcnet32_start() → (콜백) pcnet32_read()
 *  호출하는 곳 : pcnet32_start()(주소를 넘김)
 *  호출하는 함수 : pcnet32_acthandler()
 */
unsigned pcnet32_read (char *buf, unsigned len)
{
	return pcnet32_acthandler (DEV_ACT_READ, buf, len);
}

/**
 *  묶음 하나 보내기 (네트워크 층이 부른다)
 *
 *  입력   : buf (char*) - 이더넷 머리부터 시작하는 묶음
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 1 넘김, 0 실패
 *  콜스택 : 부트로더 → START → Main() → … → [gs_kernelDrivers] dm_start_pcnet32() → pcnet32_acthandler() → init_pcnet32() → pcnet32_start() → (콜백) pcnet32_write()
 *  호출하는 곳 : pcnet32_start()(주소를 넘김)
 *  호출하는 함수 : pcnet32_acthandler()
 */
unsigned pcnet32_write (char *buf, unsigned len)
{
	return pcnet32_acthandler (DEV_ACT_WRITE, buf, len);
}

/**
 *  PCI에서 이 랜카드 찾기
 *
 *  입력   : 없음
 *  반환   : pciDev_t* - 장치, 없으면 0
 *  콜스택 : 부트로더 → START → Main() → … → dm_kernel_driver() → [gs_kernelDrivers] dm_start_pcnet32() → pcnet32_acthandler() → init_pcnet32() → pcnet32_detect()
 *  호출하는 곳 : init_pcnet32()
 *  호출하는 함수 : pcidev_find()
 */
pciDev_t *pcnet32_detect ()
{
	pciDev_t *pcidev = pcidev_find (AMD_VENDORID, PCNET_DEVICEID);
	return pcidev ? pcidev : 0;
}

/**
 *  보내기와 받기의 설명자 줄 준비
 *
 *  기능   : 받는 버퍼는 256칸. 4GB 아래에 큰 메모리를 얻지 못하면 16칸을 쓴다
 *  입력   : dev (struct pcnet32_dev_t*) - 랜카드
 *  출력   : iblock_p (struct pcnet32_init_t*) - 카드에 줄 시작 정보. 줄의 주소를 넣는다
 *  반환   : unsigned - 1
 *  콜스택 : 부트로더 → START → Main() → … → [gs_kernelDrivers] dm_start_pcnet32() → pcnet32_acthandler() → init_pcnet32() → pcnet32_start() → pcnet32_ring_create()
 *  호출하는 곳 : pcnet32_reset(), pcnet32_start()
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), memset()
 */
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
		// [비트] 버퍼의 크기는 음수(2의 보수)의 아래 12비트로 적는다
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

/**
 *  오류가 났을 때 카드를 처음부터 다시 켜기
 *
 *  입력   : dev (struct pcnet32_dev_t*) - 랜카드
 *  반환   : unsigned - 1 성공, 0 시작 정보가 없음
 *  콜스택 : 부트로더 → START → Main() → … → [gs_kernelDrivers] dm_start_pcnet32() → pcnet32_acthandler() → init_pcnet32() → (콜백) pcnet32_int() → pcnet32_reset()
 *  호출하는 곳 : pcnet32_int()
 *  호출하는 함수 : printf(), pcnet32_ring_create(), pcnet32_read32(), pcnet32_write32(), pcnet32_write_bcr(), memcpy(), pcnet32_write_csr(), pcnet32_read_csr()
 */
unsigned pcnet32_reset (struct pcnet32_dev_t *dev)
{
	if (!iblock) {
		printf ("pcnet32_reset block is 0\n");
		return 0;
	}

	pcnet32_ring_create (dev, iblock);

	pcnet32_read32 (dev, PCNET32_IO_RESET);
	pcnet32_write32 (dev, PCNET32_IO_RESET, 0);

	/* Switch to 32-bit DWIO mode & SWSTYLE 2 */
	pcnet32_write32 (dev, PCNET32_IO_RDP, 0);
	// [비트] 비트 7~0 = 2: 32비트 설명자 방식, 비트 8과 9: 32비트 모드
	pcnet32_write_bcr (dev, PCNET32_BCR_SWMODE, 0x0102 | 0x0300);

	iblock->mode = 0x0;
	iblock->rlen = g_pcnet_rx_enc;
	iblock->tlen = PCNET32_BUF_ENC_TX;
	memcpy (iblock->padr, dev->addr_mac, 6);
	/* Accept all multicast addresses (required for IPv6 NDP 33:33:xx:xx:xx:xx) */
	// [비트] 여러 명 주소를 모두 받는다 (모든 비트 1)
	iblock->ladrf1 = (unsigned) ~0;
	iblock->ladrf2 = (unsigned) ~0;

	init_block = (QWORD) iblock;

	pcnet32_write_csr (dev, PCNET32_CSR_STATUS, PCNET32_STATUS_STOP);
	// [비트] 시작 정보의 주소를 아래 16비트와 위 16비트로 나누어 쓴다
	pcnet32_write_csr (dev, 1, (unsigned short) (init_block & 0xffff));
	pcnet32_write_csr (dev, 2, (unsigned short) ((init_block >> 16) & 0xffff));
	pcnet32_write_csr (dev, PCNET32_CSR_STATUS, PCNET32_STATUS_INIT);

	int timeout = 100000;
	// [비트] 카드가 시작 정보를 다 읽으면 IDON 비트가 1이 된다
	while (!(pcnet32_read_csr (dev, PCNET32_CSR_STATUS) & PCNET32_STATUS_IDON) && --timeout > 0);

	pcnet32_write_csr (dev, PCNET32_CSR_STATUS,
		// [비트] IDON을 지우고, 인터럽트를 켜고, 보내기와 받기를 시작한다
		PCNET32_STATUS_IDON | PCNET32_STATUS_START | PCNET32_STATUS_IENA);

	return 1;
}

/**
 *  랜카드를 찾아 준비하고 켜기
 *
 *  입력   : 없음
 *  반환   : unsigned - 1 성공, 0 카드가 없거나 실패
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_pcnet32() → pcnet32_acthandler() → init_pcnet32()
 *  호출하는 곳 : pcnet32_acthandler()
 *  호출하는 함수 : AllocateMemory(), pcnet32_detect(), memset(), InitializeSpinLock(), pci_configRead(), pci_configWrite_word(), printf(), pcnet32_read8(), irq_installPCIHandler(), pcnet32_int()(주소를 넘김), pcnet32_start()
 */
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
	// [비트] 포트 쓰기와, 장치가 메모리를 직접 읽고 쓰기를 허용한다
	pci_configWrite_word (pcidev, PCI_COMMAND, pciCommandRegister | PCI_CMD_IO | PCI_CMD_BUSMASTER);

	dev->irq = pcidev->irq;
	dev->pcidev = pcidev;

	uint8_t j;
	for (j = 0; j < 6; ++j) {
		if (pcidev->bar[j].memoryType == PCI_IO) {
			dev->addr_io = pcidev->bar[j].baseAddress;
			printf ("\nCheck PCNet check io bar %d\n", j);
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

/**
 *  카드를 켜고 네트워크에 등록하기: 줄 만들기 → 초기화 → 인터럽트 등록 → 확인 태스크 만들기
 *
 *  입력   : dev (struct pcnet32_dev_t*) - 랜카드
 *  반환   : unsigned - 1 성공, 0 실패
 *  콜스택 : 부트로더 → START → Main() → … → dm_kernel_driver() → [gs_kernelDrivers] dm_start_pcnet32() → pcnet32_acthandler() → init_pcnet32() → pcnet32_start()
 *  호출하는 곳 : init_pcnet32()
 *  호출하는 함수 : memset(), pcnet32_ring_create(), pcnet32_read32(), pcnet32_write32(), pcnet32_write_bcr(), pcnet32_read_csr(), pcnet32_write_csr(), memcpy(), netdev_create(), pcnet32_read()(주소를 넘김) 외 3개
 */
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
	// [비트] 비트 7~0 = 2: 32비트 설명자 방식, 비트 8과 9: 32비트 모드
	pcnet32_write_bcr (dev, PCNET32_BCR_SWMODE, 0x0102 | 0x0300);

	/* Auto-pad short TX frames (CSR4 APAD_XMT = bit 11) */
	unsigned csr4 = pcnet32_read_csr (dev, 4);
	// [비트] 비트 11 = 짧은 묶음을 60바이트까지 자동으로 채우기
	pcnet32_write_csr (dev, 4, (unsigned short) (csr4 | 0x0800));

	iblock->mode = 0x0;
	iblock->rlen = g_pcnet_rx_enc;
	iblock->tlen = PCNET32_BUF_ENC_TX;
	memcpy (iblock->padr, dev->addr_mac, 6);
	/* Accept all multicast packets (IPv6 NDP solicited-node + all-nodes multicast) */
	// [비트] 여러 명 주소를 모두 받는다 (모든 비트 1)
	iblock->ladrf1 = (unsigned) ~0;
	iblock->ladrf2 = (unsigned) ~0;

	init_block = (QWORD) iblock;

	pcnet32_write_csr (dev, PCNET32_CSR_STATUS, PCNET32_STATUS_STOP);
	// [비트] 시작 정보의 주소를 아래 16비트와 위 16비트로 나누어 쓴다
	pcnet32_write_csr (dev, 1, (unsigned short) (init_block & 0xffff));
	pcnet32_write_csr (dev, 2, (unsigned short) ((init_block >> 16) & 0xffff));
	pcnet32_write_csr (dev, PCNET32_CSR_STATUS, PCNET32_STATUS_INIT);

	int timeout = 100000;
	// [비트] 카드가 시작 정보를 다 읽으면 IDON 비트가 1이 된다
	while (!(pcnet32_read_csr (dev, PCNET32_CSR_STATUS) & PCNET32_STATUS_IDON) && --timeout > 0);

	pcnet32_write_csr (dev, PCNET32_CSR_STATUS,
		// [비트] IDON을 지우고, 인터럽트를 켜고, 보내기와 받기를 시작한다
		PCNET32_STATUS_IDON | PCNET32_STATUS_START | PCNET32_STATUS_IENA);

	ifdev = netdev_create (dev->addr_mac, &pcnet32_read, &pcnet32_write, dev->addr_io);
	if (!ifdev)
		return 0;

	// [비트] TASK_FLAGS_LOW, TASK_FLAGS_THREAD, TASK_FLAGS_SYSTEM 표시를 함께 쓴다
	CreateTask (TASK_FLAGS_LOW | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM, 0, 0,
		(QWORD) pcnet32_rx_poll_task, TASK_LOADBALANCINGID);
	return 1;
}

/**
 *  2ms마다 받은 것을 확인하는 태스크 (인터럽트를 놓쳐도 되게)
 *
 *  기능   : Safety net: a missed interrupt costs a few ms instead of the whole network
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → [gs_kernelDrivers] dm_start_pcnet32() → pcnet32_acthandler() → init_pcnet32() → pcnet32_start() → (태스크) pcnet32_rx_poll_task()
 *  호출하는 곳 : pcnet32_start()(주소를 넘김)
 *  호출하는 함수 : pcnet32_int_rx(), Sleep(), ExitTask()
 */
static void pcnet32_rx_poll_task (void)
{
	while (pcnet32_dev) {
		pcnet32_int_rx (pcnet32_dev);
		Sleep (2);
	}
	ExitTask ();
}

/**
 *  랜카드 인터럽트 처리
 *
 *  기능   : 오류면 카드를 다시 켜고, 아니면 일어난 일을 지운 뒤 받은 묶음을 꺼낸다
 *  입력   : device (pciDev_t*) - PCI 장치 정보
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_kernel_driver() → [gs_kernelDrivers] dm_start_pcnet32() → pcnet32_acthandler() → init_pcnet32() → (콜백) pcnet32_int()
 *  호출하는 곳 : init_pcnet32()(주소를 넘김)
 *  호출하는 함수 : pcnet32_read_csr(), LockForSpinLock(), pcnet32_write_csr(), pcnet32_reset(), UnlockForSpinLock(), pcnet32_int_rx()
 */
void pcnet32_int (pciDev_t *device)
{
	struct pcnet32_dev_t *dev = pcnet32_dev;
	if (!dev)
		return;

	unsigned status = pcnet32_read_csr (dev, PCNET32_CSR_STATUS);

	// [비트] MERR = 메모리 오류, BABL = 너무 긴 묶음을 보냄
	if (status & (PCNET32_STATUS_MERR | PCNET32_STATUS_BABL)) {
		LockForSpinLock (&g_pcnet_rx_lock);
		pcnet32_write_csr (dev, PCNET32_CSR_STATUS, PCNET32_STATUS_STOP);
		pcnet32_reset (dev);
		UnlockForSpinLock (&g_pcnet_rx_lock);
		return;
	}

	/* Clear interrupt status bits (BABL|CERR|MISS|MERR|RINT|TINT|IDON) and re-enable IENA */
	pcnet32_write_csr (dev, PCNET32_CSR_STATUS,
		// [비트] 일어난 일의 비트(14~8)에 1을 써서 지우고, 인터럽트는 켜 둔다
		(unsigned short) ((status & 0x7f00) | PCNET32_STATUS_IENA));

	/* Empty the ring only after the bits are cleared: a frame that arrives meanwhile then raises
	 * a new interrupt. MISS counts too: with a full ring the card reports nothing else, and
	 * ignoring it stopped reception for good. */
	// [비트] RINT = 묶음을 받음, MISS = 받을 칸이 없어 놓침
	if (status & (PCNET32_INT_RINT | PCNET32_STATUS_MISS))
		pcnet32_int_rx (dev);
}

/**
 *  받은 묶음을 모두 네트워크 층으로 넘기기
 *
 *  입력   : dev (struct pcnet32_dev_t*) - 랜카드
 *  반환   : unsigned - 1
 *  콜스택 : 부트로더 → START → Main() → … → [gs_kernelDrivers] dm_start_pcnet32() → pcnet32_acthandler() → init_pcnet32() → (콜백) pcnet32_int() → pcnet32_int_rx()
 *  호출하는 곳 : pcnet32_rx_poll_task(), pcnet32_int()
 *  호출하는 함수 : LockForSpinLock(), netdev_rx_add_queue(), UnlockForSpinLock()
 */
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
		// [비트] 칸을 다시 쓸 수 있게: 버퍼의 크기를 음수의 아래 12비트로 적는다
		rxd->rmd1.bcnt = (unsigned) (-PCNET32_RING_RX_BUF_LEN) & 0x0fff;
		rxd->rmd1.ones = 0xf;
		rxd->rmd1.err = 0;
		rxd->rmd1.fram = 0;
		rxd->rmd1.oflo = 0;
		rxd->rmd1.crc = 0;
		rxd->rmd1.buff = 0;
		__asm__ volatile ("" ::: "memory");
		rxd->rmd1.own = 1;

		// [비트] 다음 칸으로. 칸의 수가 2의 거듭제곱이라 &로 처음으로 돌아간다
		g_pcnet_rx_idx = (unsigned short) ((g_pcnet_rx_idx + 1) & (PCNET32_RX_COUNT - 1));
		count++;
	}
	UnlockForSpinLock (&g_pcnet_rx_lock);

	return 1;
}

/**
 *  묶음 하나 보내기
 *
 *  기능   : 짧은 묶음은 60바이트까지 0으로 채운다
 *  입력   : buf (char*) - 묶음
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 1 넘김, 0 실패
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_pcnet32() → pcnet32_acthandler() → pcnet32_tx()
 *  호출하는 곳 : pcnet32_acthandler()
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock(), memcpy(), memset(), pcnet32_write_csr()
 */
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

	// [비트] 길이는 음수(2의 보수)의 아래 12비트로 적는다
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

	// [비트] 다음 칸으로 (끝이면 처음으로)
	g_pcnet_tx_idx = (unsigned short) ((idx + 1) & (PCNET32_RING_TX_SIZE - 1));

	/* Kick immediate transmit demand */
	pcnet32_write_csr (pcnet32_dev, PCNET32_CSR_STATUS,
		// [비트] TDMD = 기다리지 말고 지금 보내라
		PCNET32_STATUS_TDMD | PCNET32_STATUS_IENA);

	UnlockForSpinLock (&g_pcnet_tx_lock);
	return 1;
}

/**
 *  드라이버의 입구: 켜기, 읽기, 쓰기
 *
 *  입력   : act (unsigned) - 할 일 (DEV_ACT_INIT, DEV_ACT_READ, DEV_ACT_WRITE)
 *           block (char*) - 자료
 *           block_len (unsigned) - 바이트 수
 *  반환   : char - 1 성공, 0 실패
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind_all() → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_pcnet32() → pcnet32_acthandler()
 *  호출하는 곳 : pcnet32_read(), pcnet32_write(), dm_start_pcnet32()
 *  호출하는 함수 : init_pcnet32(), pcnet32_tx()
 */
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
