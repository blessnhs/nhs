/**
 *  파일 : NETWORK/e1000.c
 *
 *  전체 기능 : Intel 유선 랜카드 드라이버: e1000, e1000e 계열
 *    카드와 드라이버는 메모리의 설명자 줄(받기 1024칸, 보내기 128칸)로 묶음을 주고받는다
 *    머리(카드가 볼 자리)와 꼬리(드라이버가 채운 자리)를 레지스터로 알려 준다
 *    랜카드가 둘이면, 랜선이 꽂힌 쪽으로 옮겨 쓴다
 *
 *  이 파일을 쓰는 곳 : SettingsApp.c, WebBrowser.c
 */
#include "e1000.h"
#include "../PCI.h"
#include "../USB/irq.h"
#include "../DynamicMemory.h"
#include "../Synchronization.h"
#include "../Task.h"
#include "../Utility.h"
#include "../Console.h"
#include "../DebugLog.h"
#include "../NETPROTOCOL/net.h"
#include "../NETPROTOCOL/eth.h"

// Intel e1000 / e1000e MMIO Registers
#define E1000_REG_CTRL      0x0000
#define E1000_REG_STATUS    0x0008
#define E1000_REG_EERD      0x0014
#define E1000_REG_ICR       0x00C0
#define E1000_REG_IMS       0x00D0
#define E1000_REG_IMC       0x00D8
#define E1000_REG_RCTL      0x0100
#define E1000_REG_TCTL      0x0400
#define E1000_REG_TIPG      0x0410
#define E1000_REG_RDBAL     0x2800
#define E1000_REG_RDBAH     0x2804
#define E1000_REG_RDLEN     0x2808
#define E1000_REG_RDH       0x2810
#define E1000_REG_RDT       0x2818
#define E1000_REG_TDBAL     0x3800
#define E1000_REG_TDBAH     0x3804
#define E1000_REG_TDLEN     0x3808
#define E1000_REG_TDH       0x3810
#define E1000_REG_TDT       0x3818
#define E1000_REG_MTA       0x5200
#define E1000_REG_RAL0      0x5400
#define E1000_REG_RAH0      0x5404

// [비트] 비트 하나씩을 쓰는 표시. |로 합쳐 함께 쓰고 &로 하나씩 확인한다
#define E1000_CTRL_SLU      (1U << 6)
#define E1000_CTRL_RST      (1U << 26)

// [비트] 받기 제어 표시: 켜기, 모든 주소, 여러 명 주소, 모두에게 보낸 것, 버퍼 크기 2KB(비트 17~16이 0), 끝의 검사 값 떼기
#define E1000_RCTL_EN       (1U << 1)
#define E1000_RCTL_UPE      (1U << 3)
#define E1000_RCTL_MPE      (1U << 4)
#define E1000_RCTL_BAM      (1U << 15)
// [비트] 비트 17~16이 0이면 버퍼 크기 2KB
#define E1000_RCTL_BSIZE_2K (0U << 16)
#define E1000_RCTL_SECRC    (1U << 26)

#define E1000_TCTL_EN       (1U << 1)
// [비트] 비트 하나씩을 쓰는 표시. |로 합쳐 함께 쓰고 &로 하나씩 확인한다
#define E1000_TCTL_PSP      (1U << 3)

#define E1000_RX_DESC_COUNT 1024    // 12 ms at 1 Gbps
#define E1000_TX_DESC_COUNT 128
#define E1000_BUF_SIZE      2048

#pragma pack(push, 1)
typedef struct {
    QWORD addr;
    WORD  length;
    WORD  checksum;
    BYTE  status;
    BYTE  errors;
    WORD  special;
} E1000_RX_DESC;

typedef struct {
    QWORD addr;
    WORD  length;
    BYTE  cso;
    BYTE  cmd;
    BYTE  status;
    BYTE  css;
    WORD  special;
} E1000_TX_DESC;
#pragma pack(pop)

static volatile BYTE*   gs_e1000Mmio = NULL;
static BOOL             gs_e1000Ready = FALSE;
static volatile BOOL    gs_e1000Switching = FALSE;  // the rings and registers move to another card
static E1000_RX_DESC*   gs_e1000RxRing = NULL;
static E1000_TX_DESC*   gs_e1000TxRing = NULL;
static BYTE*            gs_e1000RxBufs[E1000_RX_DESC_COUNT];
static BYTE*            gs_e1000TxBufs[E1000_TX_DESC_COUNT];
static WORD             gs_e1000RxCur = 0;
static WORD             gs_e1000TxCur = 0;
static struct netdev_t* gs_e1000NetDev = NULL;
static SPINLOCK         gs_e1000TxLock;
static SPINLOCK         gs_e1000RxLock;
static BYTE             gs_e1000Mac[6];
static char             gs_e1000Info[80] = "Not detected";

/**
 *  32비트 레지스터 읽기
 *
 *  입력   : reg (DWORD) - 레지스터 위치 (바이트)
 *  반환   : DWORD - 값
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind_all() → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] e1000_installDevice() → e1000_rd32()
 *  호출하는 곳 : e1000_read_eeprom(), e1000_irq_handler(), e1000_installDevice()
 */
static inline DWORD e1000_rd32(DWORD reg) { return *(volatile DWORD*)(gs_e1000Mmio + reg); }
/**
 *  32비트 레지스터 쓰기
 *
 *  입력   : reg (DWORD) - 레지스터 위치 (바이트)
 *           val (DWORD) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind_all() → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] e1000_installDevice() → e1000_wr32()
 *  호출하는 곳 : e1000_read_eeprom(), e1000_net_write(), e1000_pollRx(), e1000_installDevice()
 */
static inline void  e1000_wr32(DWORD reg, DWORD val) { *(volatile DWORD*)(gs_e1000Mmio + reg) = val; }

/**
 *  카드 안의 저장 칩(EEPROM)에서 16비트 읽기
 *
 *  입력   : addr (BYTE) - 칸 번호
 *  출력   : outVal (WORD*) - 값
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind_all() → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] e1000_installDevice() → e1000_read_eeprom()
 *  호출하는 곳 : e1000_installDevice()
 *  호출하는 함수 : e1000_wr32(), e1000_rd32(), Pause
 */
static BOOL e1000_read_eeprom(BYTE addr, WORD* outVal)
{
    // [비트] 비트 15~8에 칸 번호, 비트 0 = 읽기 시작
    e1000_wr32(E1000_REG_EERD, ((DWORD)addr << 8) | 1U);
    int spin;
    for (spin = 0; spin < 10000; spin++)
    {
        DWORD v = e1000_rd32(E1000_REG_EERD);
        // [비트] 비트 4 = 읽기 끝. 위쪽 16비트가 값이다
        if (v & (1U << 4))
        {
            *outVal = (WORD)(v >> 16);
            return TRUE;
        }
        Pause();
    }
    return FALSE;
}

/**
 *  네트워크 층이 부르는 읽기 함수 (받은 것은 따로 줄에 넣으므로 할 일이 없다)
 *
 *  입력   : buf (char*) - 쓰지 않는다
 *           len (unsigned) - 쓰지 않는다
 *  반환   : unsigned - 1
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind_all() → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] e1000_installDevice() → (콜백) e1000_net_read()
 *  호출하는 곳 : e1000_installDevice()(주소를 넘김)
 */
static unsigned e1000_net_read(char* buf, unsigned len)
{
    (void)buf; (void)len;
    return 1;
}

/**
 *  묶음 하나 보내기 (네트워크 층이 부른다)
 *
 *  입력   : buf (char*) - 이더넷 머리부터 시작하는 묶음
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 1 넘김, 0 실패
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind_all() → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] e1000_installDevice() → (콜백) e1000_net_write()
 *  호출하는 곳 : e1000_installDevice()(주소를 넘김)
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock(), Pause, memcpy(), e1000_wr32()
 */
static unsigned e1000_net_write(char* buf, unsigned len)
{
    if (!gs_e1000Ready || !buf || len == 0 || len > E1000_BUF_SIZE)
        return 0;

    LockForSpinLock(&gs_e1000TxLock);
    if (gs_e1000Switching)
    {
        UnlockForSpinLock(&gs_e1000TxLock);
        return 0;
    }
    WORD idx = gs_e1000TxCur;
    volatile E1000_TX_DESC* txd = &gs_e1000TxRing[idx];

    int spin = 50000;
    // [비트] 비트 0(DD) = 카드가 이 칸을 다 보냈다
    while ((txd->status & 0x01) == 0 && --spin > 0)
        Pause();
    if ((txd->status & 0x01) == 0)
    {
        UnlockForSpinLock(&gs_e1000TxLock);
        return 0;
    }

    memcpy(gs_e1000TxBufs[idx], buf, (int)len);
    txd->addr    = (QWORD)gs_e1000TxBufs[idx];
    txd->length  = (WORD)len;
    txd->cmd     = 0x0B; // EOP (bit 0) | IFCS (bit 1) | RS (bit 3)
    txd->status  = 0;
    txd->cso     = 0;
    txd->css     = 0;
    txd->special = 0;

    gs_e1000TxCur = (WORD)((idx + 1) % E1000_TX_DESC_COUNT);
    __asm__ volatile("mfence" ::: "memory");
    e1000_wr32(E1000_REG_TDT, gs_e1000TxCur);
    UnlockForSpinLock(&gs_e1000TxLock);
    return 1;
}

/**
 *  받은 묶음을 모두 네트워크 층으로 넘기기 (한 번에 256개까지)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] e1000_installDevice() → (태스크) e1000_rx_poll_task() → e1000_pollRx()
 *  호출하는 곳 : e1000_irq_handler(), e1000_rx_poll_task()
 *  호출하는 함수 : LockForSpinLock(), netdev_rx_add_queue(), e1000_wr32(), UnlockForSpinLock()
 */
void e1000_pollRx(void)
{
    if (!gs_e1000Ready || !gs_e1000NetDev)
        return;

    LockForSpinLock(&gs_e1000RxLock);
    int budget = gs_e1000Switching ? 0 : 256;    // Interrupts are off here; the 1 ms poll takes the rest
    while (budget-- > 0)
    {
        WORD idx = gs_e1000RxCur;
        volatile E1000_RX_DESC* rxd = &gs_e1000RxRing[idx];
        // [비트] 비트 0(DD) = 카드가 이 칸에 묶음을 넣었다
        if ((rxd->status & 0x01) == 0)
            break;

        WORD pktLen = rxd->length;
        BYTE errs   = rxd->errors;
        if (errs == 0 && pktLen >= 14 && pktLen <= E1000_BUF_SIZE)
        {
            netdev_rx_add_queue(gs_e1000NetDev, (char*)gs_e1000RxBufs[idx], pktLen);
        }

        rxd->status = 0;
        rxd->errors = 0;
        rxd->length = 0;
        gs_e1000RxCur = (WORD)((idx + 1) % E1000_RX_DESC_COUNT);
        __asm__ volatile("mfence" ::: "memory");
        e1000_wr32(E1000_REG_RDT, idx);
    }
    UnlockForSpinLock(&gs_e1000RxLock);
}

/**
 *  랜카드 인터럽트 처리: 받은 것이 있으면 꺼낸다
 *
 *  입력   : pciDev (pciDev_t*) - PCI 장치 정보
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind_all() → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] e1000_installDevice() → (콜백) e1000_irq_handler()
 *  호출하는 곳 : e1000_installDevice()(주소를 넘김)
 *  호출하는 함수 : e1000_rd32(), e1000_pollRx()
 */
static void e1000_irq_handler(pciDev_t* pciDev)
{
    (void)pciDev;
    if (!gs_e1000Ready || gs_e1000Switching)
        return;
    DWORD icr = e1000_rd32(E1000_REG_ICR);
    // [비트] 비트 7 = 받음, 비트 6 = 받을 칸이 모자라 놓침, 비트 4 = 빈 칸이 적어짐
    if (icr & 0x000000D0U) // RXO | RXT0 | RXDMT0
        e1000_pollRx();
}

/**
 *  1ms마다 받은 것을 확인하는 태스크 (인터럽트를 놓쳐도 되게)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind_all() → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] e1000_installDevice() → (태스크) e1000_rx_poll_task()
 *  호출하는 곳 : e1000_installDevice()(주소를 넘김)
 *  호출하는 함수 : e1000_pollRx(), Sleep(), ExitTask()
 */
static void e1000_rx_poll_task(void)
{
    while (gs_e1000Ready)
    {
        e1000_pollRx();
        Sleep(1);
    }
    ExitTask();
}

/**
 *  랜카드를 켜고 네트워크(eth0)에 등록하기
 *
 *  기능   : 이미 쓰는 Intel 카드에 랜선이 없고 새 카드에 랜선이 있으면, 줄과 버퍼를 그대로 두고 새 카드로 옮긴다
 *  입력   : pciDev (pciDev_t*) - PCI 장치 정보
 *  반환   : BOOL - 성공이면 TRUE, 쓸 수 없거나 옮길 필요가 없으면 FALSE
 *  콜스택 : 부트로더 → START → Main() → … → dm_scan() → dm_bind_all() → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] e1000_installDevice()
 *  등록된 표 : gs_kernelDrivers
 *  호출하는 함수 : e1000_rd32(), pci_configRead(), pci_configWrite_word(), pci_mapMMIO(), DebugLog_Write(), LockForSpinLock(), UnlockForSpinLock(), e1000_wr32(), InitializeSpinLock(), Sleep() 외 13개
 */
BOOL e1000_installDevice(pciDev_t* pciDev)
{
    if (!pciDev || pciDev->vendorID != 0x8086)
        return FALSE;

    BOOL switchingFromUnlinked = FALSE;
    if (gs_e1000Ready)
    {
        DWORD curStatus = e1000_rd32(E1000_REG_STATUS);
        // [비트] 비트 1 = 랜선이 연결됨
        if ((curStatus & 0x02U) != 0U)
            return FALSE; /* Current NIC already has link up */

        WORD candCmd = (WORD)pci_configRead(pciDev, PCI_COMMAND, 2);
        // [비트] 비트 1 = 메모리 주소, 비트 2 = 장치가 메모리를 직접 읽고 쓰기
        candCmd |= 0x0006;
        pci_configWrite_word(pciDev, PCI_COMMAND, candCmd);
        DWORD cbar0 = pci_configRead(pciDev, PCI_BAR0, 4);
        DWORD cbar1 = pci_configRead(pciDev, PCI_BAR1, 4);
        // [비트] 비트 0이 1이면 포트 주소라서 쓰지 않는다. 아래 4비트는 종류, 비트 2~1이 2면 64비트 주소다
        if (cbar0 & 1U) return FALSE;
        QWORD cmmio = (QWORD)(cbar0 & ~0xFULL);
        if (((cbar0 >> 1) & 3U) == 2U) cmmio |= ((QWORD)cbar1 << 32);
        if (cmmio == 0) return FALSE;
        pci_mapMMIO((uintptr_t)cmmio, 0x20000);
        volatile DWORD* pCandSt = (volatile DWORD*)(uintptr_t)(cmmio + E1000_REG_STATUS);
        DWORD candStatus = *pCandSt;
        DebugLog_Write("NET", "E1000_PROBE dev=0x%X status=0x%X link=%d curStatus=0x%X",
                       // [비트] 비트 1 = 랜선이 연결됨
                       (DWORD)pciDev->deviceID, candStatus, (int)((candStatus & 0x02U) != 0U), curStatus);
        if ((candStatus & 0x02U) == 0U)
            return FALSE;

        /* Keep the poll task, the IRQ handler and senders away while the card changes */
        gs_e1000Switching = TRUE;
        LockForSpinLock(&gs_e1000TxLock);
        UnlockForSpinLock(&gs_e1000TxLock);
        LockForSpinLock(&gs_e1000RxLock);
        UnlockForSpinLock(&gs_e1000RxLock);

        /* Quiesce unlinked first NIC before switching to linked second NIC */
        e1000_wr32(E1000_REG_IMC, 0xFFFFFFFFU);
        e1000_wr32(E1000_REG_RCTL, 0U);
        e1000_wr32(E1000_REG_TCTL, 0U);
        switchingFromUnlinked = TRUE;
    }

    WORD cmd = (WORD)pci_configRead(pciDev, PCI_COMMAND, 2);
    // [비트] 비트 1 = 메모리 주소, 비트 2 = 장치가 메모리를 직접 읽고 쓰기
    cmd |= 0x0006; // Memory Space + Bus Master
    pci_configWrite_word(pciDev, PCI_COMMAND, cmd);

    DWORD bar0 = pci_configRead(pciDev, PCI_BAR0, 4);
    DWORD bar1 = pci_configRead(pciDev, PCI_BAR1, 4);
    // [비트] 비트 0이 1이면 포트 주소라서 쓰지 않는다. 아래 4비트는 종류, 비트 2~1이 2면 64비트 주소다
    if (bar0 & 1U)
        return FALSE;
    QWORD mmioBase = (QWORD)(bar0 & ~0xFULL);
    if (((bar0 >> 1) & 3U) == 2U)
        // [비트] 비트 32부터의 자리로 올린다
        mmioBase |= ((QWORD)bar1 << 32);
    if (mmioBase == 0)
        return FALSE;

    pci_mapMMIO((uintptr_t)mmioBase, 0x20000);
    gs_e1000Mmio = (volatile BYTE*)mmioBase;
    if (!switchingFromUnlinked)
    {
        InitializeSpinLock(&gs_e1000TxLock);
        InitializeSpinLock(&gs_e1000RxLock);
    }

    // Mask interrupts and reset device
    e1000_wr32(E1000_REG_IMC, 0xFFFFFFFFU);
    // [비트] E1000_CTRL_RST 표시를 더한다 (다른 비트는 그대로)
    e1000_wr32(E1000_REG_CTRL, e1000_rd32(E1000_REG_CTRL) | E1000_CTRL_RST);
    Sleep(10);
    e1000_wr32(E1000_REG_IMC, 0xFFFFFFFFU);
    // [비트] RST = 카드 초기화
    e1000_wr32(E1000_REG_CTRL, e1000_rd32(E1000_REG_CTRL) | E1000_CTRL_SLU);

    // Read MAC from RAL0/RAH0 first, fallback to EEPROM
    // [비트] SLU = 랜선 연결 켜기
    DWORD ral = e1000_rd32(E1000_REG_RAL0);
    DWORD rah = e1000_rd32(E1000_REG_RAH0);
    if (ral != 0 && ral != 0xFFFFFFFFU)
    {
        // [비트] 아래 8비트만 쓴다
        gs_e1000Mac[0] = (BYTE)(ral & 0xFF);
        // [비트] 비트 15~8을 꺼낸다
        gs_e1000Mac[1] = (BYTE)((ral >> 8) & 0xFF);
        // [비트] 비트 23~16을 꺼낸다
        gs_e1000Mac[2] = (BYTE)((ral >> 16) & 0xFF);
        // [비트] 하드웨어 주소 여섯 바이트를 레지스터 두 개에서 꺼낸다 (아래 바이트가 첫 자리)
        gs_e1000Mac[3] = (BYTE)((ral >> 24) & 0xFF);
        gs_e1000Mac[4] = (BYTE)(rah & 0xFF);
        gs_e1000Mac[5] = (BYTE)((rah >> 8) & 0xFF);
    }
    else
    {
        WORD w0 = 0, w1 = 0, w2 = 0;
        if (e1000_read_eeprom(0, &w0) && e1000_read_eeprom(1, &w1) && e1000_read_eeprom(2, &w2))
        {
            // [비트] 아래 8비트만 쓴다, 8비트 내린다 (256으로 나눈 몫)
            gs_e1000Mac[0] = (BYTE)(w0 & 0xFF); gs_e1000Mac[1] = (BYTE)(w0 >> 8);
            gs_e1000Mac[2] = (BYTE)(w1 & 0xFF); gs_e1000Mac[3] = (BYTE)(w1 >> 8);
            gs_e1000Mac[4] = (BYTE)(w2 & 0xFF); gs_e1000Mac[5] = (BYTE)(w2 >> 8);
        // [비트] 16비트 하나에 두 바이트씩 들어 있다 (아래 바이트가 먼저)
        }
        else
        {
            gs_e1000Mac[0] = 0x52; gs_e1000Mac[1] = 0x54; gs_e1000Mac[2] = 0x00;
            gs_e1000Mac[3] = 0x12; gs_e1000Mac[4] = 0x34; gs_e1000Mac[5] = 0x56;
        }
        // [비트] 8비트 올린다 (256을 곱한 값)
        ral = (DWORD)gs_e1000Mac[0] | ((DWORD)gs_e1000Mac[1] << 8) |
              // [비트] 비트 16부터의 자리로 올린다, 비트 24부터의 자리로 올린다
              ((DWORD)gs_e1000Mac[2] << 16) | ((DWORD)gs_e1000Mac[3] << 24);
        // [비트] 비트를 나누어 하나로 합친다: 비트 31부터 1, 비트 8부터 gs_e1000Mac[5], 비트 0부터 gs_e1000Mac[4]
        rah = (DWORD)gs_e1000Mac[4] | ((DWORD)gs_e1000Mac[5] << 8) | (1U << 31);
        e1000_wr32(E1000_REG_RAL0, ral);
        e1000_wr32(E1000_REG_RAH0, rah);
    // [비트] 여섯 바이트를 레지스터 두 개로 합친다. 비트 31 = 이 주소를 쓴다
    }

    // Clear multicast table
    int i;
    for (i = 0; i < 128; i++)
        e1000_wr32(E1000_REG_MTA + (DWORD)i * 4, 0);

    // Allocate 16-byte aligned RX and TX descriptor rings
    if (!switchingFromUnlinked)     // the other card takes over the rings and buffers
    {
        void* rawRx = AllocateMemory(sizeof(E1000_RX_DESC) * E1000_RX_DESC_COUNT + 128);
        void* rawTx = AllocateMemory(sizeof(E1000_TX_DESC) * E1000_TX_DESC_COUNT + 128);
        if (!rawRx || !rawTx)
            return FALSE;
        // [비트] 128의 배수로 올린다
        gs_e1000RxRing = (E1000_RX_DESC*)(((QWORD)rawRx + 127ULL) & ~127ULL);
        gs_e1000TxRing = (E1000_TX_DESC*)(((QWORD)rawTx + 127ULL) & ~127ULL);
    }
    memset(gs_e1000RxRing, 0, sizeof(E1000_RX_DESC) * E1000_RX_DESC_COUNT);
    memset(gs_e1000TxRing, 0, sizeof(E1000_TX_DESC) * E1000_TX_DESC_COUNT);

    for (i = 0; i < E1000_RX_DESC_COUNT; i++)
    // [비트] 128의 배수로 올린다
    {
        if (!switchingFromUnlinked) gs_e1000RxBufs[i] = (BYTE*)AllocateMemory(E1000_BUF_SIZE);
        if (!gs_e1000RxBufs[i]) return FALSE;
        gs_e1000RxRing[i].addr   = (QWORD)gs_e1000RxBufs[i];
        gs_e1000RxRing[i].status = 0;
    }
    for (i = 0; i < E1000_TX_DESC_COUNT; i++)
    {
        if (!switchingFromUnlinked) gs_e1000TxBufs[i] = (BYTE*)AllocateMemory(E1000_BUF_SIZE);
        if (!gs_e1000TxBufs[i]) return FALSE;
        gs_e1000TxRing[i].addr   = (QWORD)gs_e1000TxBufs[i];
        gs_e1000TxRing[i].status = 0x01; // DD=1 (available)
    }

    // Program RX ring
    // [비트] 아래 32비트만 쓴다
    e1000_wr32(E1000_REG_RDBAL, (DWORD)((QWORD)gs_e1000RxRing & 0xFFFFFFFFULL));
    // [비트] 비트 32 위쪽만 꺼낸다
    e1000_wr32(E1000_REG_RDBAH, (DWORD)((QWORD)gs_e1000RxRing >> 32));
    e1000_wr32(E1000_REG_RDLEN, sizeof(E1000_RX_DESC) * E1000_RX_DESC_COUNT);
    e1000_wr32(E1000_REG_RDH, 0);
    e1000_wr32(E1000_REG_RDT, E1000_RX_DESC_COUNT - 1);
    gs_e1000RxCur = 0;

    // Program TX ring
    e1000_wr32(E1000_REG_TDBAL, (DWORD)((QWORD)gs_e1000TxRing & 0xFFFFFFFFULL));
    // [비트] 줄의 주소를 아래쪽 32비트와 위쪽 32비트로 나누어 쓴다
    e1000_wr32(E1000_REG_TDBAH, (DWORD)((QWORD)gs_e1000TxRing >> 32));
    e1000_wr32(E1000_REG_TDLEN, sizeof(E1000_TX_DESC) * E1000_TX_DESC_COUNT);
    e1000_wr32(E1000_REG_TDH, 0);
    e1000_wr32(E1000_REG_TDT, 0);
    gs_e1000TxCur = 0;

    // Enable Receiver & Transmitter
    // [비트] 두 값의 비트를 합친다
    e1000_wr32(E1000_REG_RCTL, E1000_RCTL_EN | E1000_RCTL_MPE | E1000_RCTL_BAM |
                               // [비트] 줄의 주소를 아래쪽 32비트와 위쪽 32비트로 나누어 쓴다
                               E1000_RCTL_BSIZE_2K | E1000_RCTL_SECRC);
    e1000_wr32(E1000_REG_TCTL, E1000_TCTL_EN | E1000_TCTL_PSP | (0x0FU << 4) | (0x40U << 12));
    e1000_wr32(E1000_REG_TIPG, 0x0060200AU);

    if (!switchingFromUnlinked)
    {
        gs_e1000NetDev = netdev_create(gs_e1000Mac, &e1000_net_read, &e1000_net_write, (unsigned)mmioBase);
        if (!gs_e1000NetDev)
            // [비트] 받기 켜기, 여러 명 주소 모두, 모두에게 보낸 것도, 버퍼 2KB, 끝의 검사 값은 떼기
            return FALSE;
    }
    // [비트] 보내기 켜기, 짧은 묶음 채우기, 부딪혔을 때 다시 보낼 횟수(비트 11~4)와 간격(비트 21~12)
    else if (gs_e1000NetDev)
    {
        memcpy(gs_e1000NetDev->dev_addr, gs_e1000Mac, 6);
        gs_e1000NetDev->base_addr = (unsigned long)mmioBase;
    }

    gs_e1000Ready = TRUE;
    gs_e1000Switching = FALSE;
    if (pciDev->irq < 16)
        irq_installPCIHandler(pciDev->irq, e1000_irq_handler, pciDev);
    e1000_wr32(E1000_REG_IMS, 0x000000D4U); // RXT0 | RXO | RXDMT0 | LSC
    (void)e1000_rd32(E1000_REG_ICR);

    if (!switchingFromUnlinked)
        // [비트] TASK_FLAGS_MEDIUM, TASK_FLAGS_THREAD, TASK_FLAGS_SYSTEM 표시를 함께 쓴다
        CreateTask(TASK_FLAGS_MEDIUM | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM, 0, 0,
                   (QWORD)e1000_rx_poll_task, TASK_LOADBALANCINGID);

    DWORD finalStatus = e1000_rd32(E1000_REG_STATUS);
    sprintf(gs_e1000Info, "Intel e1000 (0x%04X) MAC=%02X:%02X:%02X:%02X:%02X:%02X",
            (DWORD)pciDev->deviceID,
            gs_e1000Mac[0], gs_e1000Mac[1], gs_e1000Mac[2],
            gs_e1000Mac[3], gs_e1000Mac[4], gs_e1000Mac[5]);
    printf("[NET] %s ready (MMIO=0x%Q)\n", gs_e1000Info, mmioBase);
    DebugLog_Write("NET", "E1000_READY %s mmio=0x%Q irq=%u status=0x%X link=%d switched=%d",
                   gs_e1000Info, mmioBase, (DWORD)pciDev->irq,
                   // [비트] 비트 1을 확인한다
                   finalStatus, (int)((finalStatus & 0x02U) != 0U), (int)switchingFromUnlinked);
    return TRUE;
}

/**
 *  이 드라이버가 쓰이고 있는가
 *
 *  입력   : 없음
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → e1000_isAvailable()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → e1000_isAvailable()
 *  호출하는 곳 : DrawSettingsUI(), wb_load_builtin_sysinfo()
 */
BOOL e1000_isAvailable(void) { return gs_e1000Ready; }
/**
 *  카드의 정보 한 줄
 *
 *  입력   : 없음
 *  반환   : const char* - 글자
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → e1000_getInfo()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → e1000_getInfo()
 *  호출하는 곳 : DrawSettingsUI(), wb_load_builtin_sysinfo()
 */
const char* e1000_getInfo(void) { return gs_e1000Info; }
