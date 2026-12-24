#include "rtl8169.h"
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
#include "../NETPROTOCOL/if.h"
#include "../NETPROTOCOL/dhcp.h"

// ============================================================================
// Realtek PCIe GbE Family Controller Driver
// Supports: RTL8168B/C/D/E/F/G/H, RTL8111B/C/D/E/F/G/H, RTL8101E/8106E,
//           RTL8169/8110, RTL8125/8125B (2.5GbE), RTL8126 (5GbE)
// ============================================================================

// Standard RTL8168 / RTL8111 / RTL8169 / RTL8125 MMIO Register Offsets
#define RTL_REG_IDR0        0x00
#define RTL_REG_MAR0        0x08
#define RTL_REG_MAR4        0x0C
#define RTL_REG_TNPDS_LO    0x20
#define RTL_REG_TNPDS_HI    0x24
#define RTL_REG_THPDS_LO    0x28
#define RTL_REG_THPDS_HI    0x2C
#define RTL_REG_CR          0x37
#define RTL_REG_TPPOLL      0x38   // RTL8168/8169: 8-bit TxPoll (0x40 = NPQ)
#define RTL_REG_IMR_8125    0x38   // RTL8125/8126: 32-bit IMR
#define RTL_REG_IMR         0x3C   // RTL8168/8169: 16-bit IMR
#define RTL_REG_ISR_8125    0x3C   // RTL8125/8126: 32-bit ISR
#define RTL_REG_ISR         0x3E   // RTL8168/8169: 16-bit ISR
#define RTL_REG_TCR         0x40
#define RTL_REG_RCR         0x44
#define RTL_REG_9346CR      0x50
#define RTL_REG_CONFIG1     0x52
#define RTL_REG_CONFIG2     0x53
#define RTL_REG_CONFIG3     0x54
#define RTL_REG_CONFIG5     0xD8
#define RTL_REG_PHYAR       0x60
#define RTL_REG_PHYSTATUS   0x6C
#define RTL_REG_TPPOLL_8125 0x90   // RTL8125/8126: 16-bit TxPoll (0x0001 = NPQ)
#define RTL_REG_RMS         0xDA
#define RTL_REG_CPCR        0xE0
#define RTL_REG_RDSAR_LO    0xE4
#define RTL_REG_RDSAR_HI    0xE8
#define RTL_REG_MTPS        0xEC
#define RTL_REG_MISC        0xF0

#define RTL_CR_RST          0x10
#define RTL_CR_RE           0x08
#define RTL_CR_TE           0x04

#define RTL_MISC_RXDV_GATED (1U << 19) // Must be cleared on RTL8168G/H, RTL8111G/H, RTL8125!

#define RTL_DESC_OWN        (1U << 31)
#define RTL_DESC_EOR        (1U << 30)
#define RTL_DESC_FS         (1U << 29)
#define RTL_DESC_LS         (1U << 28)
#define RTL_DESC_RES        (1U << 21) // Receive Error Summary

#define RTL_PHYST_FULLDUP   0x01
#define RTL_PHYST_LINK      0x02
#define RTL_PHYST_10M       0x04
#define RTL_PHYST_100M      0x08
#define RTL_PHYST_1000M     0x10
#define RTL_PHYST_2500M     0x40

#define RTL_RX_COUNT        1024    // 12 ms at 1 Gbps; the chip takes no more than 1024
#define RTL_TX_COUNT        128
#define RTL_BUF_SIZE        2048

#pragma pack(push, 1)
typedef struct {
    DWORD opts1;
    DWORD opts2;
    QWORD addr;
} RTL_DESC;
#pragma pack(pop)

static volatile BYTE*   gs_rtlMmio = NULL;
static BOOL             gs_rtlReady = FALSE;
static BOOL             gs_rtlIs8125 = FALSE;
static WORD             gs_rtlDevId = 0;
static DWORD            gs_rtlXid = 0;
static const char*      gs_rtlChipName = "RTL8168/8111";
static RTL_DESC*        gs_rtlRxRing = NULL;
static RTL_DESC*        gs_rtlTxRing = NULL;
static BYTE*            gs_rtlRxBufs[RTL_RX_COUNT];
static BYTE*            gs_rtlTxBufs[RTL_TX_COUNT];
static WORD             gs_rtlRxCur = 0;
static WORD             gs_rtlTxCur = 0;
static struct netdev_t* gs_rtlNetDev = NULL;
static SPINLOCK         gs_rtlTxLock;
static SPINLOCK         gs_rtlRxLock;
static BYTE             gs_rtlMac[6];
static volatile DWORD   gs_rtlTxPackets = 0;
static volatile DWORD   gs_rtlRxPackets = 0;
static volatile DWORD   gs_rtlRxErrors = 0;
static char             gs_rtlInfo[112] = "Not detected";

static inline BYTE  rtl_rd8(DWORD r)   { return *(volatile BYTE*)(gs_rtlMmio + r); }
static inline WORD  rtl_rd16(DWORD r)  { return *(volatile WORD*)(gs_rtlMmio + r); }
static inline DWORD rtl_rd32(DWORD r)  { return *(volatile DWORD*)(gs_rtlMmio + r); }
static inline void  rtl_wr8(DWORD r, BYTE v)   { *(volatile BYTE*)(gs_rtlMmio + r) = v; }
static inline void  rtl_wr16(DWORD r, WORD v)  { *(volatile WORD*)(gs_rtlMmio + r) = v; }
static inline void  rtl_wr32(DWORD r, DWORD v) { *(volatile DWORD*)(gs_rtlMmio + r) = v; }

static void rtl_fmt_hex2(BYTE v, char* out)
{
    static const char kHex[] = "0123456789ABCDEF";
    out[0] = kHex[(v >> 4) & 0xF];
    out[1] = kHex[v & 0xF];
}

static void rtl_format_mac(const BYTE mac[6], char* out)
{
    int i;
    for (i = 0; i < 6; i++)
    {
        rtl_fmt_hex2(mac[i], out + i * 3);
        if (i < 5) out[i * 3 + 2] = ':';
    }
    out[17] = '\0';
}

static BOOL rtl_is_valid_mac(const BYTE mac[6])
{
    BOOL allZero = TRUE, allFF = TRUE;
    int i;
    for (i = 0; i < 6; i++)
    {
        if (mac[i] != 0x00) allZero = FALSE;
        if (mac[i] != 0xFF) allFF = FALSE;
    }
    if (allZero || allFF) return FALSE;
    if (mac[0] & 0x01) return FALSE; // Multicast bit
    return TRUE;
}

static const char* rtl_identify_chip(WORD devId, DWORD xid)
{
    if (devId == 0x8126) return "RTL8126 5GbE";
    if (devId == 0x8127) return "RTL8127 10GbE";
    if (devId == 0x8125 || devId == 0x3000 || devId == 0x5000) return "RTL8125 2.5GbE";
    if (devId == 0x8136) return "RTL8101E/8106E PCIe";
    if (devId == 0x8169 || devId == 0x8167) return "RTL8169/8110 GbE";

    // Decode RTL8168 / RTL8111 XID (bits 30:20 masked with 0x7CF)
    switch (xid)
    {
        case 0x300: case 0x380: return "RTL8168B/8111B PCIe GbE";
        case 0x3C0: case 0x3C4: case 0x3C8: return "RTL8168C/8111C PCIe GbE";
        case 0x280: case 0x288: return "RTL8168D/8111D PCIe GbE";
        case 0x2C0: case 0x2C8: return "RTL8168E/8111E PCIe GbE";
        case 0x480: case 0x488: return "RTL8168F/8111F PCIe GbE";
        case 0x4C0: case 0x5C0: return "RTL8168G/8111G PCIe GbE";
        case 0x500: case 0x508: case 0x540: case 0x548: return "RTL8168H/8111H PCIe GbE";
        case 0x504: case 0x544: return "RTL8168EP/FP PCIe GbE";
        case 0x608: case 0x640: case 0x648: return "RTL8125A/B 2.5GbE";
        default: return "RTL8168/8111 PCIe GbE";
    }
}

static WORD rtl_mdio_read(BYTE reg)
{
    rtl_wr32(RTL_REG_PHYAR, ((DWORD)(reg & 0x1F) << 16));
    for (int i = 0; i < 4000; i++)
    {
        DWORD v = rtl_rd32(RTL_REG_PHYAR);
        if (v & 0x80000000U)
            return (WORD)(v & 0xFFFFU);
        Pause();
    }
    return 0xFFFF;
}

static void rtl_mdio_write(BYTE reg, WORD val)
{
    rtl_wr32(RTL_REG_PHYAR, 0x80000000U | ((DWORD)(reg & 0x1F) << 16) | (DWORD)val);
    for (int i = 0; i < 4000; i++)
    {
        if ((rtl_rd32(RTL_REG_PHYAR) & 0x80000000U) == 0)
            break;
        Pause();
    }
}

static void rtl_update_info_string(void)
{
    char macStr[20];
    rtl_format_mac(gs_rtlMac, macStr);
    BOOL up = rtl8169_isLinkUp();
    DWORD spd = rtl8169_getSpeedMbps();
    if (up)
        SPrintf(gs_rtlInfo, "%s MAC=%s [%dMbps UP]", gs_rtlChipName, macStr, (int)spd);
    else
        SPrintf(gs_rtlInfo, "%s MAC=%s [LINK DOWN]", gs_rtlChipName, macStr);
}

BOOL rtl8169_isLinkUp(void)
{
    if (!gs_rtlReady || !gs_rtlMmio) return FALSE;
    return (rtl_rd8(RTL_REG_PHYSTATUS) & RTL_PHYST_LINK) ? TRUE : FALSE;
}

DWORD rtl8169_getSpeedMbps(void)
{
    if (!gs_rtlReady || !gs_rtlMmio) return 0;
    BYTE st = rtl_rd8(RTL_REG_PHYSTATUS);
    if (!(st & RTL_PHYST_LINK)) return 0;
    if (gs_rtlIs8125 && (st & RTL_PHYST_2500M)) return 2500;
    if (st & RTL_PHYST_1000M) return 1000;
    if (st & RTL_PHYST_100M)  return 100;
    if (st & RTL_PHYST_10M)   return 10;
    return 1000;
}

void rtl8169_getStats(DWORD* outTx, DWORD* outRx, DWORD* outErr)
{
    if (outTx)  *outTx  = gs_rtlTxPackets;
    if (outRx)  *outRx  = gs_rtlRxPackets;
    if (outErr) *outErr = gs_rtlRxErrors;
}

static unsigned rtl_net_read(char* buf, unsigned len) { (void)buf; (void)len; return 1; }

static unsigned rtl_net_write(char* buf, unsigned len)
{
    if (!gs_rtlReady || !buf || len == 0 || len > RTL_BUF_SIZE)
        return 0;

    LockForSpinLock(&gs_rtlTxLock);
    WORD idx = gs_rtlTxCur;
    volatile RTL_DESC* txd = &gs_rtlTxRing[idx];

    int spin = 100000;
    while ((txd->opts1 & RTL_DESC_OWN) && --spin > 0)
        Pause();
    if (txd->opts1 & RTL_DESC_OWN)
    {
        UnlockForSpinLock(&gs_rtlTxLock);
        return 0;
    }

    unsigned sendLen = len;
    MemCpy(gs_rtlTxBufs[idx], buf, (int)len);
    if (sendLen < 60)
    {
        MemSet(gs_rtlTxBufs[idx] + sendLen, 0, (int)(60 - sendLen));
        sendLen = 60;
    }

    DWORD flags = RTL_DESC_OWN | RTL_DESC_FS | RTL_DESC_LS | (sendLen & 0x3FFFU);
    if (idx == RTL_TX_COUNT - 1)
        flags |= RTL_DESC_EOR;

    txd->addr  = (QWORD)gs_rtlTxBufs[idx];
    txd->opts2 = 0;
    __asm__ volatile("mfence" ::: "memory");
    txd->opts1 = flags;
    __asm__ volatile("mfence" ::: "memory");

    gs_rtlTxCur = (WORD)((idx + 1) % RTL_TX_COUNT);
    if (gs_rtlIs8125)
        rtl_wr16(RTL_REG_TPPOLL_8125, 0x0001); // RTL8125/8126 Normal Priority Queue
    else
        rtl_wr8(RTL_REG_TPPOLL, 0x40);         // RTL8168/8169 Normal Priority Queue

    gs_rtlTxPackets++;
    UnlockForSpinLock(&gs_rtlTxLock);
    return 1;
}

void rtl8169_pollRx(void)
{
    if (!gs_rtlReady || !gs_rtlNetDev)
        return;

    LockForSpinLock(&gs_rtlRxLock);
    int budget = 256;    // Interrupts are off here; the 1 ms poll takes the rest
    while (budget-- > 0)
    {
        WORD idx = gs_rtlRxCur;
        volatile RTL_DESC* rxd = &gs_rtlRxRing[idx];
        __asm__ volatile("lfence" ::: "memory");
        DWORD opts = rxd->opts1;
        if (opts & RTL_DESC_OWN)
            break;

        if (opts & RTL_DESC_RES)
        {
            gs_rtlRxErrors++;
        }
        else
        {
            WORD pktLen = (WORD)(opts & 0x3FFFU);
            if (pktLen >= 18) pktLen -= 4; // Strip Ethernet FCS
            if (pktLen >= 14 && pktLen <= RTL_BUF_SIZE)
            {
                gs_rtlRxPackets++;
                netdev_rx_add_queue(gs_rtlNetDev, (char*)gs_rtlRxBufs[idx], pktLen);
            }
        }

        DWORD resetFlags = RTL_DESC_OWN | (RTL_BUF_SIZE & 0x3FFFU);
        if (idx == RTL_RX_COUNT - 1)
            resetFlags |= RTL_DESC_EOR;
        rxd->opts2 = 0;
        rxd->addr  = (QWORD)gs_rtlRxBufs[idx];
        __asm__ volatile("mfence" ::: "memory");
        rxd->opts1 = resetFlags;

        gs_rtlRxCur = (WORD)((idx + 1) % RTL_RX_COUNT);
    }
    UnlockForSpinLock(&gs_rtlRxLock);
}

static void rtl_irq_handler(pciDev_t* pciDev)
{
    (void)pciDev;
    if (!gs_rtlReady) return;
    if (gs_rtlIs8125)
    {
        DWORD isr = rtl_rd32(RTL_REG_ISR_8125);
        if (isr)
        {
            rtl_wr32(RTL_REG_ISR_8125, isr);
            if (isr & 0x00000011U) // ROK | RDU
                rtl8169_pollRx();
            if (isr & 0x00000020U) // LinkChg
                rtl_update_info_string();
        }
    }
    else
    {
        WORD isr = rtl_rd16(RTL_REG_ISR);
        if (isr)
        {
            rtl_wr16(RTL_REG_ISR, isr);
            if (isr & 0x0011U) // ROK | RDU
                rtl8169_pollRx();
            if (isr & 0x0020U) // LinkChg
                rtl_update_info_string();
        }
    }
}

static volatile BOOL gs_rtlDhcpInFlight = FALSE;

static void rtl_auto_dhcp_task(void)
{
    netif_t* netif = netif_findbyname("eth0");
    if (netif && netif->cfg != IF_CFG_TYPE_DHCP && rtl8169_isLinkUp())
    {
        dhcp_config_if(netif);
    }
    gs_rtlDhcpInFlight = FALSE;
    ExitTask();
}

static void rtl_rx_poll_task(void)
{
    BOOL prevLink = rtl8169_isLinkUp();
    DWORD tickDiv = 0;
    while (gs_rtlReady)
    {
        rtl8169_pollRx();
        if (++tickDiv >= 250) // Every ~500ms check link state change (hot-plug LAN cable)
        {
            tickDiv = 0;
            BOOL curLink = rtl8169_isLinkUp();
            if (curLink != prevLink)
            {
                prevLink = curLink;
                rtl_update_info_string();
                DebugLog_Write("NET", "RTL_LINK_CHG %s", gs_rtlInfo);
                if (curLink && !gs_rtlDhcpInFlight)
                {
                    netif_t* netif = netif_findbyname("eth0");
                    if (netif && netif->cfg != IF_CFG_TYPE_DHCP)
                    {
                        gs_rtlDhcpInFlight = TRUE;
                        CreateTask(TASK_FLAGS_LOW | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM, 0, 0,
                                   (QWORD)rtl_auto_dhcp_task, TASK_LOADBALANCINGID);
                    }
                }
            }
        }
        Sleep(1);
    }
    ExitTask();
}

static void* rtl_alloc_aligned(size_t sz, size_t align)
{
    BYTE* raw = (BYTE*)AllocateMemory(sz + align);
    if (!raw) return NULL;
    void* aligned = (void*)(((QWORD)raw + (QWORD)(align - 1)) & ~(QWORD)(align - 1));
    MemSet(aligned, 0, (int)sz);
    return aligned;
}

BOOL rtl8169_installDevice(pciDev_t* pciDev)
{
    if (!pciDev || gs_rtlReady)
        return FALSE;
    if (pciDev->vendorID != 0x10EC)
        return FALSE;

    // 1. Force PCI Power State D0 (wake from D3hot if UEFI left NIC powered down)
    uint8_t pmCap = 0;
    if (pci_getExtendedCapability(pciDev, 0x01, &pmCap))
    {
        WORD pmcsr = (WORD)pci_configRead(pciDev, (uint8_t)(pmCap + 4), 2);
        if ((pmcsr & 0x0003) != 0)
        {
            pci_configWrite_word(pciDev, (uint8_t)(pmCap + 4), (uint16_t)(pmcsr & ~0x0003));
            Sleep(10);
        }
    }

    // Enable I/O + MMIO + Bus Master and ensure legacy INTx is not masked
    WORD cmd = (WORD)pci_configRead(pciDev, PCI_COMMAND, 2);
    cmd |= 0x0007;
    cmd &= ~0x0400;
    pci_configWrite_word(pciDev, PCI_COMMAND, cmd);

    // 2. Locate MMIO Register BAR:
    //    RTL8168/8111/8136/8125/8126 PCIe GbE -> BAR2 (64-bit MMIO)
    //    RTL8169 PCI -> BAR1 (32-bit MMIO)
    QWORD mmioBase = 0;
    size_t mmioSize = 0x10000;
    static const int kBarIdx[3] = { 2, 1, 0 };
    for (int b = 0; b < 3; b++)
    {
        int bi = kBarIdx[b];
        if (pciDev->bar[bi].memoryType == PCI_MMIO && pciDev->bar[bi].baseAddress != 0)
        {
            mmioBase = (QWORD)pciDev->bar[bi].baseAddress;
            if (pciDev->bar[bi].memorySize > mmioSize)
                mmioSize = pciDev->bar[bi].memorySize;
            break;
        }
    }
    // Fallback direct PCI config read in case BAR table didn't record it
    if (mmioBase == 0)
    {
        static const BYTE kBarReg[3] = { PCI_BAR2, PCI_BAR1, PCI_BAR0 };
        for (int b = 0; b < 3; b++)
        {
            DWORD lo = pci_configRead(pciDev, kBarReg[b], 4);
            if (lo == 0 || (lo & 1U)) continue;
            QWORD base = (QWORD)(lo & ~0xFULL);
            if (((lo >> 1) & 3U) == 2U && kBarReg[b] <= PCI_BAR4)
            {
                DWORD hi = pci_configRead(pciDev, (BYTE)(kBarReg[b] + 4), 4);
                base |= ((QWORD)hi << 32);
            }
            if (base != 0) { mmioBase = base; break; }
        }
    }
    if (mmioBase == 0)
    {
        DebugLog_Write("NET", "RTL_NO_MMIO dev=0x%X", (DWORD)pciDev->deviceID);
        return FALSE;
    }

    pci_mapMMIO((uintptr_t)mmioBase, mmioSize);
    gs_rtlMmio = (volatile BYTE*)mmioBase;
    gs_rtlDevId = pciDev->deviceID;
    InitializeSpinLock(&gs_rtlTxLock);
    InitializeSpinLock(&gs_rtlRxLock);

    // 3. Identify chip family (RTL8168/8111 vs RTL8125/8126) & save MAC before reset
    DWORD tcrPre = rtl_rd32(RTL_REG_TCR);
    gs_rtlXid = (tcrPre >> 20) & 0x7CFU;
    gs_rtlIs8125 = (pciDev->deviceID == 0x8125 || pciDev->deviceID == 0x8126 ||
                    pciDev->deviceID == 0x8127 || pciDev->deviceID == 0x3000 ||
                    pciDev->deviceID == 0x5000 || gs_rtlXid == 0x608 ||
                    gs_rtlXid == 0x640 || gs_rtlXid == 0x648) ? TRUE : FALSE;
    gs_rtlChipName = rtl_identify_chip(pciDev->deviceID, gs_rtlXid);

    BYTE savedMac[6];
    for (int i = 0; i < 6; i++)
        savedMac[i] = rtl_rd8(RTL_REG_IDR0 + (DWORD)i);

    // 4. Mask interrupts & Software Reset
    if (gs_rtlIs8125)
    {
        rtl_wr32(RTL_REG_IMR_8125, 0);
        rtl_wr32(RTL_REG_ISR_8125, 0xFFFFFFFFU);
    }
    else
    {
        rtl_wr16(RTL_REG_IMR, 0);
        rtl_wr16(RTL_REG_ISR, 0xFFFF);
    }

    rtl_wr8(RTL_REG_CR, RTL_CR_RST);
    QWORD t0 = GetTickCount();
    while ((rtl_rd8(RTL_REG_CR) & RTL_CR_RST) != 0)
    {
        if (GetTickCount() - t0 > 500ULL)
        {
            DebugLog_Write("NET", "RTL_RESET_TIMEOUT dev=0x%X xid=0x%X", (DWORD)gs_rtlDevId, gs_rtlXid);
            return FALSE;
        }
        Pause();
    }

    // Read MAC after reset; restore pre-reset MAC if hardware cleared it
    for (int i = 0; i < 6; i++)
        gs_rtlMac[i] = rtl_rd8(RTL_REG_IDR0 + (DWORD)i);
    if (!rtl_is_valid_mac(gs_rtlMac) && rtl_is_valid_mac(savedMac))
    {
        MemCpy(gs_rtlMac, savedMac, 6);
        rtl_wr8(RTL_REG_9346CR, 0xC0);
        for (int i = 0; i < 6; i++)
            rtl_wr8(RTL_REG_IDR0 + (DWORD)i, gs_rtlMac[i]);
        rtl_wr8(RTL_REG_9346CR, 0x00);
    }

    // 5. Allocate 256-byte aligned RX/TX descriptor rings & 16-byte aligned DMA buffers
    gs_rtlRxRing = (RTL_DESC*)rtl_alloc_aligned(sizeof(RTL_DESC) * RTL_RX_COUNT, 256);
    gs_rtlTxRing = (RTL_DESC*)rtl_alloc_aligned(sizeof(RTL_DESC) * RTL_TX_COUNT, 256);
    if (!gs_rtlRxRing || !gs_rtlTxRing) return FALSE;

    for (int i = 0; i < RTL_RX_COUNT; i++)
    {
        gs_rtlRxBufs[i] = (BYTE*)rtl_alloc_aligned(RTL_BUF_SIZE, 16);
        if (!gs_rtlRxBufs[i]) return FALSE;
        gs_rtlRxRing[i].addr  = (QWORD)gs_rtlRxBufs[i];
        gs_rtlRxRing[i].opts2 = 0;
        gs_rtlRxRing[i].opts1 = RTL_DESC_OWN | (RTL_BUF_SIZE & 0x3FFFU) |
                                ((i == RTL_RX_COUNT - 1) ? RTL_DESC_EOR : 0U);
    }
    for (int i = 0; i < RTL_TX_COUNT; i++)
    {
        gs_rtlTxBufs[i] = (BYTE*)rtl_alloc_aligned(RTL_BUF_SIZE, 16);
        if (!gs_rtlTxBufs[i]) return FALSE;
        gs_rtlTxRing[i].addr  = (QWORD)gs_rtlTxBufs[i];
        gs_rtlTxRing[i].opts2 = 0;
        gs_rtlTxRing[i].opts1 = (i == RTL_TX_COUNT - 1) ? RTL_DESC_EOR : 0U;
    }

    // 6. Hardware Config Unlock & Realtek PCIe GbE Critical Init
    rtl_wr8(RTL_REG_9346CR, 0xC0);

    // [CRITICAL for RTL8168G/H, RTL8111G/H, RTL8125]: Clear RXDV_GATED_EN (bit 19 of MISC 0xF0)!
    // Without this, modern Realtek PCIe GbE NICs drop 100% of RX packets!
    DWORD misc = rtl_rd32(RTL_REG_MISC);
    if (misc & RTL_MISC_RXDV_GATED)
    {
        rtl_wr32(RTL_REG_MISC, misc & ~RTL_MISC_RXDV_GATED);
    }

    // Clear C+ Command VLAN/Checksum offload bits so raw Ethernet frames arrive cleanly
    WORD cpcr = rtl_rd16(RTL_REG_CPCR);
    cpcr &= ~(0x0060U); // Clear RxVLAN (bit 6) and RxChkSum (bit 5)
    rtl_wr16(RTL_REG_CPCR, cpcr);

    // Accept all multicast hash entries
    rtl_wr32(RTL_REG_MAR0, 0xFFFFFFFFU);
    rtl_wr32(RTL_REG_MAR4, 0xFFFFFFFFU);

    // Max RX packet size (2048B) & Max TX packet size threshold
    rtl_wr16(RTL_REG_RMS, 0x0800);
    rtl_wr8(RTL_REG_MTPS, gs_rtlIs8125 ? 0x27 : 0x3B);

    // Program 64-bit descriptor ring addresses (HI then LO)
    rtl_wr32(RTL_REG_TNPDS_HI, (DWORD)((QWORD)gs_rtlTxRing >> 32));
    rtl_wr32(RTL_REG_TNPDS_LO, (DWORD)((QWORD)gs_rtlTxRing & 0xFFFFFFFFULL));
    rtl_wr32(RTL_REG_THPDS_HI, 0);
    rtl_wr32(RTL_REG_THPDS_LO, 0);
    rtl_wr32(RTL_REG_RDSAR_HI, (DWORD)((QWORD)gs_rtlRxRing >> 32));
    rtl_wr32(RTL_REG_RDSAR_LO, (DWORD)((QWORD)gs_rtlRxRing & 0xFFFFFFFFULL));

    // Enable Receiver & Transmitter (must precede TCR/RCR on RTL8168C+ / RTL8111G/H)
    rtl_wr8(RTL_REG_CR, RTL_CR_RE | RTL_CR_TE);

    // Configure TX (IFG=3, unlimited DMA burst) & RX (unlimited FIFO/DMA + AB|AM|APM[|AAP])
    rtl_wr32(RTL_REG_TCR, 0x03000700U);
    DWORD rcr = rtl_is_valid_mac(gs_rtlMac) ? 0x0000E70EU : 0x0000E70FU;
    rtl_wr32(RTL_REG_RCR, rcr);

    // Lock config registers
    rtl_wr8(RTL_REG_9346CR, 0x00);

    // 7. Wake PHY from power-down & ensure Gigabit Auto-Negotiation is active
    WORD bmcr = rtl_mdio_read(0);
    if (bmcr != 0xFFFF)
    {
        if (bmcr & 0x0C00U) // Power Down (bit 11) or Isolate (bit 10)
            rtl_mdio_write(0, (WORD)(bmcr & ~0x0C00U));
        if (!(rtl_rd8(RTL_REG_PHYSTATUS) & RTL_PHYST_LINK))
        {
            rtl_mdio_write(4, 0x01E1); // Advertise 10/100 Full+Half
            rtl_mdio_write(9, 0x0300); // Advertise 1000 Full+Half
            rtl_mdio_write(0, 0x1200); // Auto-Neg Enable + Restart Auto-Neg
        }
    }

    // Non-blocking boot: check link briefly (up to 60ms); if cable is unplugged or still negotiating,
    // rtl_rx_poll_task will detect link-up asynchronously in the background and run DHCP automatically!
    QWORD linkWaitStart = GetTickCount();
    while (!(rtl_rd8(RTL_REG_PHYSTATUS) & RTL_PHYST_LINK))
    {
        if (GetTickCount() - linkWaitStart >= 60ULL)
            break;
        Sleep(10);
    }

    // 8. Register with JG OS network stack (eth0)
    gs_rtlNetDev = netdev_create(gs_rtlMac, &rtl_net_read, &rtl_net_write, (unsigned)mmioBase);
    if (!gs_rtlNetDev) return FALSE;

    gs_rtlReady = TRUE;
    if (pciDev->irq < 16)
        irq_installPCIHandler(pciDev->irq, rtl_irq_handler, pciDev);

    if (gs_rtlIs8125)
    {
        rtl_wr32(RTL_REG_ISR_8125, 0xFFFFFFFFU);
        rtl_wr32(RTL_REG_IMR_8125, 0x00000035U); // ROK | TOK | RDU | LinkChg
    }
    else
    {
        rtl_wr16(RTL_REG_ISR, 0xFFFF);
        rtl_wr16(RTL_REG_IMR, 0x0035); // ROK | TOK | RDU | LinkChg
    }

    CreateTask(TASK_FLAGS_MEDIUM | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM, 0, 0,
               (QWORD)rtl_rx_poll_task, TASK_LOADBALANCINGID);

    rtl_update_info_string();
    Printf("[NET] %s ready (dev=0x%X xid=0x%X MMIO=0x%Q)\n",
           gs_rtlInfo, (DWORD)gs_rtlDevId, gs_rtlXid, mmioBase);
    DebugLog_Write("NET", "RTL_READY %s dev=0x%X xid=0x%X mmio=0x%Q irq=%u physt=0x%X",
                   gs_rtlInfo, (DWORD)gs_rtlDevId, gs_rtlXid, mmioBase,
                   (DWORD)pciDev->irq, (DWORD)rtl_rd8(RTL_REG_PHYSTATUS));
    return TRUE;
}

BOOL rtl8169_isAvailable(void) { return gs_rtlReady; }
const char* rtl8169_getInfo(void) { return gs_rtlInfo; }
