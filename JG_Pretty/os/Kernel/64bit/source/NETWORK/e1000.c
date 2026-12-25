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

#define E1000_CTRL_SLU      (1U << 6)
#define E1000_CTRL_RST      (1U << 26)

#define E1000_RCTL_EN       (1U << 1)
#define E1000_RCTL_UPE      (1U << 3)
#define E1000_RCTL_MPE      (1U << 4)
#define E1000_RCTL_BAM      (1U << 15)
#define E1000_RCTL_BSIZE_2K (0U << 16)
#define E1000_RCTL_SECRC    (1U << 26)

#define E1000_TCTL_EN       (1U << 1)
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

static inline DWORD e1000_rd32(DWORD reg) { return *(volatile DWORD*)(gs_e1000Mmio + reg); }
static inline void  e1000_wr32(DWORD reg, DWORD val) { *(volatile DWORD*)(gs_e1000Mmio + reg) = val; }

static BOOL e1000_read_eeprom(BYTE addr, WORD* outVal)
{
    e1000_wr32(E1000_REG_EERD, ((DWORD)addr << 8) | 1U);
    int spin;
    for (spin = 0; spin < 10000; spin++)
    {
        DWORD v = e1000_rd32(E1000_REG_EERD);
        if (v & (1U << 4))
        {
            *outVal = (WORD)(v >> 16);
            return TRUE;
        }
        Pause();
    }
    return FALSE;
}

static unsigned e1000_net_read(char* buf, unsigned len)
{
    (void)buf; (void)len;
    return 1;
}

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
    while ((txd->status & 0x01) == 0 && --spin > 0)
        Pause();
    if ((txd->status & 0x01) == 0)
    {
        UnlockForSpinLock(&gs_e1000TxLock);
        return 0;
    }

    MemCpy(gs_e1000TxBufs[idx], buf, (int)len);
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

static void e1000_irq_handler(pciDev_t* pciDev)
{
    (void)pciDev;
    if (!gs_e1000Ready || gs_e1000Switching)
        return;
    DWORD icr = e1000_rd32(E1000_REG_ICR);
    if (icr & 0x000000D0U) // RXO | RXT0 | RXDMT0
        e1000_pollRx();
}

static void e1000_rx_poll_task(void)
{
    while (gs_e1000Ready)
    {
        e1000_pollRx();
        Sleep(1);
    }
    ExitTask();
}

BOOL e1000_installDevice(pciDev_t* pciDev)
{
    if (!pciDev || pciDev->vendorID != 0x8086)
        return FALSE;

    BOOL switchingFromUnlinked = FALSE;
    if (gs_e1000Ready)
    {
        DWORD curStatus = e1000_rd32(E1000_REG_STATUS);
        if ((curStatus & 0x02U) != 0U)
            return FALSE; /* Current NIC already has link up */

        WORD candCmd = (WORD)pci_configRead(pciDev, PCI_COMMAND, 2);
        candCmd |= 0x0006;
        pci_configWrite_word(pciDev, PCI_COMMAND, candCmd);
        DWORD cbar0 = pci_configRead(pciDev, PCI_BAR0, 4);
        DWORD cbar1 = pci_configRead(pciDev, PCI_BAR1, 4);
        if (cbar0 & 1U) return FALSE;
        QWORD cmmio = (QWORD)(cbar0 & ~0xFULL);
        if (((cbar0 >> 1) & 3U) == 2U) cmmio |= ((QWORD)cbar1 << 32);
        if (cmmio == 0) return FALSE;
        pci_mapMMIO((uintptr_t)cmmio, 0x20000);
        volatile DWORD* pCandSt = (volatile DWORD*)(uintptr_t)(cmmio + E1000_REG_STATUS);
        DWORD candStatus = *pCandSt;
        DebugLog_Write("NET", "E1000_PROBE dev=0x%X status=0x%X link=%d curStatus=0x%X",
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
    cmd |= 0x0006; // Memory Space + Bus Master
    pci_configWrite_word(pciDev, PCI_COMMAND, cmd);

    DWORD bar0 = pci_configRead(pciDev, PCI_BAR0, 4);
    DWORD bar1 = pci_configRead(pciDev, PCI_BAR1, 4);
    if (bar0 & 1U)
        return FALSE;
    QWORD mmioBase = (QWORD)(bar0 & ~0xFULL);
    if (((bar0 >> 1) & 3U) == 2U)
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
    e1000_wr32(E1000_REG_CTRL, e1000_rd32(E1000_REG_CTRL) | E1000_CTRL_RST);
    Sleep(10);
    e1000_wr32(E1000_REG_IMC, 0xFFFFFFFFU);
    e1000_wr32(E1000_REG_CTRL, e1000_rd32(E1000_REG_CTRL) | E1000_CTRL_SLU);

    // Read MAC from RAL0/RAH0 first, fallback to EEPROM
    DWORD ral = e1000_rd32(E1000_REG_RAL0);
    DWORD rah = e1000_rd32(E1000_REG_RAH0);
    if (ral != 0 && ral != 0xFFFFFFFFU)
    {
        gs_e1000Mac[0] = (BYTE)(ral & 0xFF);
        gs_e1000Mac[1] = (BYTE)((ral >> 8) & 0xFF);
        gs_e1000Mac[2] = (BYTE)((ral >> 16) & 0xFF);
        gs_e1000Mac[3] = (BYTE)((ral >> 24) & 0xFF);
        gs_e1000Mac[4] = (BYTE)(rah & 0xFF);
        gs_e1000Mac[5] = (BYTE)((rah >> 8) & 0xFF);
    }
    else
    {
        WORD w0 = 0, w1 = 0, w2 = 0;
        if (e1000_read_eeprom(0, &w0) && e1000_read_eeprom(1, &w1) && e1000_read_eeprom(2, &w2))
        {
            gs_e1000Mac[0] = (BYTE)(w0 & 0xFF); gs_e1000Mac[1] = (BYTE)(w0 >> 8);
            gs_e1000Mac[2] = (BYTE)(w1 & 0xFF); gs_e1000Mac[3] = (BYTE)(w1 >> 8);
            gs_e1000Mac[4] = (BYTE)(w2 & 0xFF); gs_e1000Mac[5] = (BYTE)(w2 >> 8);
        }
        else
        {
            gs_e1000Mac[0] = 0x52; gs_e1000Mac[1] = 0x54; gs_e1000Mac[2] = 0x00;
            gs_e1000Mac[3] = 0x12; gs_e1000Mac[4] = 0x34; gs_e1000Mac[5] = 0x56;
        }
        ral = (DWORD)gs_e1000Mac[0] | ((DWORD)gs_e1000Mac[1] << 8) |
              ((DWORD)gs_e1000Mac[2] << 16) | ((DWORD)gs_e1000Mac[3] << 24);
        rah = (DWORD)gs_e1000Mac[4] | ((DWORD)gs_e1000Mac[5] << 8) | (1U << 31);
        e1000_wr32(E1000_REG_RAL0, ral);
        e1000_wr32(E1000_REG_RAH0, rah);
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
        gs_e1000RxRing = (E1000_RX_DESC*)(((QWORD)rawRx + 127ULL) & ~127ULL);
        gs_e1000TxRing = (E1000_TX_DESC*)(((QWORD)rawTx + 127ULL) & ~127ULL);
    }
    MemSet(gs_e1000RxRing, 0, sizeof(E1000_RX_DESC) * E1000_RX_DESC_COUNT);
    MemSet(gs_e1000TxRing, 0, sizeof(E1000_TX_DESC) * E1000_TX_DESC_COUNT);

    for (i = 0; i < E1000_RX_DESC_COUNT; i++)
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
    e1000_wr32(E1000_REG_RDBAL, (DWORD)((QWORD)gs_e1000RxRing & 0xFFFFFFFFULL));
    e1000_wr32(E1000_REG_RDBAH, (DWORD)((QWORD)gs_e1000RxRing >> 32));
    e1000_wr32(E1000_REG_RDLEN, sizeof(E1000_RX_DESC) * E1000_RX_DESC_COUNT);
    e1000_wr32(E1000_REG_RDH, 0);
    e1000_wr32(E1000_REG_RDT, E1000_RX_DESC_COUNT - 1);
    gs_e1000RxCur = 0;

    // Program TX ring
    e1000_wr32(E1000_REG_TDBAL, (DWORD)((QWORD)gs_e1000TxRing & 0xFFFFFFFFULL));
    e1000_wr32(E1000_REG_TDBAH, (DWORD)((QWORD)gs_e1000TxRing >> 32));
    e1000_wr32(E1000_REG_TDLEN, sizeof(E1000_TX_DESC) * E1000_TX_DESC_COUNT);
    e1000_wr32(E1000_REG_TDH, 0);
    e1000_wr32(E1000_REG_TDT, 0);
    gs_e1000TxCur = 0;

    // Enable Receiver & Transmitter
    e1000_wr32(E1000_REG_RCTL, E1000_RCTL_EN | E1000_RCTL_MPE | E1000_RCTL_BAM |
                               E1000_RCTL_BSIZE_2K | E1000_RCTL_SECRC);
    e1000_wr32(E1000_REG_TCTL, E1000_TCTL_EN | E1000_TCTL_PSP | (0x0FU << 4) | (0x40U << 12));
    e1000_wr32(E1000_REG_TIPG, 0x0060200AU);

    if (!switchingFromUnlinked)
    {
        gs_e1000NetDev = netdev_create(gs_e1000Mac, &e1000_net_read, &e1000_net_write, (unsigned)mmioBase);
        if (!gs_e1000NetDev)
            return FALSE;
    }
    else if (gs_e1000NetDev)
    {
        MemCpy(gs_e1000NetDev->dev_addr, gs_e1000Mac, 6);
        gs_e1000NetDev->base_addr = (unsigned long)mmioBase;
    }

    gs_e1000Ready = TRUE;
    gs_e1000Switching = FALSE;
    if (pciDev->irq < 16)
        irq_installPCIHandler(pciDev->irq, e1000_irq_handler, pciDev);
    e1000_wr32(E1000_REG_IMS, 0x000000D4U); // RXT0 | RXO | RXDMT0 | LSC
    (void)e1000_rd32(E1000_REG_ICR);

    if (!switchingFromUnlinked)
        CreateTask(TASK_FLAGS_MEDIUM | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM, 0, 0,
                   (QWORD)e1000_rx_poll_task, TASK_LOADBALANCINGID);

    DWORD finalStatus = e1000_rd32(E1000_REG_STATUS);
    SPrintf(gs_e1000Info, "Intel e1000 (0x%04X) MAC=%02X:%02X:%02X:%02X:%02X:%02X",
            (DWORD)pciDev->deviceID,
            gs_e1000Mac[0], gs_e1000Mac[1], gs_e1000Mac[2],
            gs_e1000Mac[3], gs_e1000Mac[4], gs_e1000Mac[5]);
    Printf("[NET] %s ready (MMIO=0x%Q)\n", gs_e1000Info, mmioBase);
    DebugLog_Write("NET", "E1000_READY %s mmio=0x%Q irq=%u status=0x%X link=%d switched=%d",
                   gs_e1000Info, mmioBase, (DWORD)pciDev->irq,
                   finalStatus, (int)((finalStatus & 0x02U) != 0U), (int)switchingFromUnlinked);
    return TRUE;
}

BOOL e1000_isAvailable(void) { return gs_e1000Ready; }
const char* e1000_getInfo(void) { return gs_e1000Info; }
