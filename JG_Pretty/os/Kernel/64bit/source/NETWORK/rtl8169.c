/**
 *  파일 : NETWORK/rtl8169.c
 *
 *  전체 기능 : Realtek 유선 랜카드 드라이버: RTL8168/8111, 8169, 8125(2.5Gb), 8126(5Gb) 계열
 *    카드와 드라이버는 메모리의 "설명자 줄"(ring)로 묶음을 주고받는다. 설명자의 OWN 비트가 1이면 카드의 차례, 0이면 드라이버의 차례다
 *    보내기: rtl_net_write()가 버퍼에 복사하고 OWN을 1로 바꾼 뒤 카드에 알린다
 *    받기: 인터럽트나 rtl_rx_poll_task()가 rtl8169_pollRx()를 불러 네트워크 층의 줄(netdev_rx_add_queue)에 넣는다
 *
 *  이 파일을 쓰는 곳 : SettingsApp.c, Main.c, WIN32/Win32API.c, WebBrowser.c, DriverManager.c
 */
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

// [비트] 비트 하나씩을 쓰는 표시. |로 합쳐 함께 쓰고 &로 하나씩 확인한다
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

/**
 *  8비트 레지스터 읽기
 *
 *  입력   : r (DWORD) - 레지스터 위치 (바이트)
 *  반환   : BYTE - 값
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → rtl8169_isLinkUp() → rtl_rd8()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetGetIfInfo() → jg_fill_netif_info() → rtl8169_isLinkUp() → rtl_rd8()
 *  호출하는 곳 : rtl8169_isLinkUp(), rtl8169_getSpeedMbps(), rtl8169_installDevice()
 */
static inline BYTE  rtl_rd8(DWORD r)   { return *(volatile BYTE*)(gs_rtlMmio + r); }
/**
 *  16비트 레지스터 읽기
 *
 *  입력   : r (DWORD) - 레지스터 위치 (바이트)
 *  반환   : WORD - 값
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_rtl8169() → rtl8169_installDevice() → rtl_rd16()
 *  호출하는 곳 : rtl_irq_handler(), rtl8169_installDevice()
 */
static inline WORD  rtl_rd16(DWORD r)  { return *(volatile WORD*)(gs_rtlMmio + r); }
/**
 *  32비트 레지스터 읽기
 *
 *  입력   : r (DWORD) - 레지스터 위치 (바이트)
 *  반환   : DWORD - 값
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_rtl8169() → rtl8169_installDevice() → rtl_rd32()
 *  호출하는 곳 : rtl_mdio_read(), rtl_mdio_write(), rtl_irq_handler(), rtl8169_installDevice()
 */
static inline DWORD rtl_rd32(DWORD r)  { return *(volatile DWORD*)(gs_rtlMmio + r); }
/**
 *  8비트 레지스터 쓰기
 *
 *  입력   : r (DWORD) - 레지스터 위치 (바이트)
 *           v (BYTE) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_rtl8169() → rtl8169_installDevice() → rtl_wr8()
 *  호출하는 곳 : rtl_net_write(), rtl8169_installDevice()
 */
static inline void  rtl_wr8(DWORD r, BYTE v)   { *(volatile BYTE*)(gs_rtlMmio + r) = v; }
/**
 *  16비트 레지스터 쓰기
 *
 *  입력   : r (DWORD) - 레지스터 위치 (바이트)
 *           v (WORD) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_rtl8169() → rtl8169_installDevice() → rtl_wr16()
 *  호출하는 곳 : rtl_net_write(), rtl_irq_handler(), rtl8169_installDevice()
 */
static inline void  rtl_wr16(DWORD r, WORD v)  { *(volatile WORD*)(gs_rtlMmio + r) = v; }
/**
 *  32비트 레지스터 쓰기
 *
 *  입력   : r (DWORD) - 레지스터 위치 (바이트)
 *           v (DWORD) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_rtl8169() → rtl8169_installDevice() → rtl_wr32()
 *  호출하는 곳 : rtl_mdio_read(), rtl_mdio_write(), rtl_irq_handler(), rtl8169_installDevice()
 */
static inline void  rtl_wr32(DWORD r, DWORD v) { *(volatile DWORD*)(gs_rtlMmio + r) = v; }

/**
 *  한 바이트를 16진수 두 자리로 바꾸기
 *
 *  입력   : v (BYTE) - 값
 *  출력   : out (char*) - 글자 두 개
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → [gs_kernelDrivers] dm_start_rtl8169() → rtl8169_installDevice() → rtl_update_info_string() → rtl_format_mac() → rtl_fmt_hex2()
 *  호출하는 곳 : rtl_format_mac()
 */
static void rtl_fmt_hex2(BYTE v, char* out)
{
    static const char kHex[] = "0123456789ABCDEF";
    // [비트] 비트 7~4를 꺼낸다
    out[0] = kHex[(v >> 4) & 0xF];
    // [비트] 아래 4비트만 쓴다
    out[1] = kHex[v & 0xF];
}

/**
 *  하드웨어 주소를 글자(AA:BB:…)로 바꾸기
 *
 *  입력   : mac (const BYTE[6]) - 하드웨어 주소 (6바이트)
 *  출력   : out (char*) - 글자 (18바이트 이상)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_kernel_driver() → [gs_kernelDrivers] dm_start_rtl8169() → rtl8169_installDevice() → rtl_update_info_string() → rtl_format_mac()
 *  호출하는 곳 : rtl_update_info_string()
 *  호출하는 함수 : rtl_fmt_hex2()
 */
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

/**
 *  쓸 수 있는 하드웨어 주소인가 (모두 0이나 FF가 아니고, 여러 명 주소도 아님)
 *
 *  입력   : mac (const BYTE[6]) - 하드웨어 주소 (6바이트)
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_rtl8169() → rtl8169_installDevice() → rtl_is_valid_mac()
 *  호출하는 곳 : rtl8169_installDevice()
 */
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
    // [비트] 첫 바이트의 비트 0이 1이면 여러 명에게 보내는 주소다
    if (mac[0] & 0x01) return FALSE; // Multicast bit
    return TRUE;
}

/**
 *  장치 번호와 칩 번호로 칩의 이름 알아내기
 *
 *  입력   : devId (WORD) - PCI 장치 번호
 *           xid (DWORD) - 칩 번호 (TCR 레지스터에서 읽은 값)
 *  반환   : const char* - 이름
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_rtl8169() → rtl8169_installDevice() → rtl_identify_chip()
 *  호출하는 곳 : rtl8169_installDevice()
 */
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

/**
 *  랜선 칩(PHY)의 레지스터 읽기
 *
 *  입력   : reg (BYTE) - 랜선 칩(PHY)의 레지스터 번호 (0~31)
 *  반환   : WORD - 값, 답이 없으면 0xFFFF
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_rtl8169() → rtl8169_installDevice() → rtl_mdio_read()
 *  호출하는 곳 : rtl8169_installDevice()
 *  호출하는 함수 : rtl_wr32(), rtl_rd32(), Pause
 */
static WORD rtl_mdio_read(BYTE reg)
{
    // [비트] 비트 20~16에 레지스터 번호를 넣어 읽기를 시작한다
    rtl_wr32(RTL_REG_PHYAR, ((DWORD)(reg & 0x1F) << 16));
    for (int i = 0; i < 4000; i++)
    {
        DWORD v = rtl_rd32(RTL_REG_PHYAR);
        // [비트] 비트 31 = 1이 되면 읽기가 끝난 것이고, 아래 16비트가 값이다
        if (v & 0x80000000U)
            return (WORD)(v & 0xFFFFU);
        Pause();
    }
    return 0xFFFF;
}

/**
 *  랜선 칩(PHY)의 레지스터 쓰기
 *
 *  입력   : reg (BYTE) - 랜선 칩(PHY)의 레지스터 번호 (0~31)
 *           val (WORD) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_rtl8169() → rtl8169_installDevice() → rtl_mdio_write()
 *  호출하는 곳 : rtl8169_installDevice()
 *  호출하는 함수 : rtl_wr32(), rtl_rd32(), Pause
 */
static void rtl_mdio_write(BYTE reg, WORD val)
{
    // [비트] 비트 31 = 1이면 쓰기, 비트 20~16은 레지스터 번호, 아래 16비트는 값
    rtl_wr32(RTL_REG_PHYAR, 0x80000000U | ((DWORD)(reg & 0x1F) << 16) | (DWORD)val);
    for (int i = 0; i < 4000; i++)
    {
        // [비트] 비트 31이 0이 되면 쓰기가 끝난 것이다
        if ((rtl_rd32(RTL_REG_PHYAR) & 0x80000000U) == 0)
            break;
        Pause();
    }
}

/**
 *  칩 이름, 하드웨어 주소, 연결 상태를 한 줄로 만들어 두기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_rtl8169() → rtl8169_installDevice() → rtl_update_info_string()
 *  호출하는 곳 : rtl_irq_handler(), rtl_rx_poll_task(), rtl8169_installDevice()
 *  호출하는 함수 : rtl_format_mac(), rtl8169_isLinkUp(), rtl8169_getSpeedMbps(), sprintf()
 */
static void rtl_update_info_string(void)
{
    char macStr[20];
    rtl_format_mac(gs_rtlMac, macStr);
    BOOL up = rtl8169_isLinkUp();
    DWORD spd = rtl8169_getSpeedMbps();
    if (up)
        sprintf(gs_rtlInfo, "%s MAC=%s [%dMbps UP]", gs_rtlChipName, macStr, (int)spd);
    else
        sprintf(gs_rtlInfo, "%s MAC=%s [LINK DOWN]", gs_rtlChipName, macStr);
}

/**
 *  랜선이 연결되어 있는가
 *
 *  입력   : 없음
 *  반환   : BOOL - 연결되어 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → rtl8169_isLinkUp()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetGetIfInfo() → jg_fill_netif_info() → rtl8169_isLinkUp()
 *  호출하는 곳 : rtl_update_info_string(), rtl_auto_dhcp_task(), rtl_rx_poll_task(), BootNetworkDhcpTask(), DrawSettingsUI(), jg_fill_netif_info()
 *  호출하는 함수 : rtl_rd8()
 */
BOOL rtl8169_isLinkUp(void)
{
    if (!gs_rtlReady || !gs_rtlMmio) return FALSE;
    // [비트] PHYSTATUS의 비트 = 랜선 연결됨
    return (rtl_rd8(RTL_REG_PHYSTATUS) & RTL_PHYST_LINK) ? TRUE : FALSE;
}

/**
 *  연결 속도
 *
 *  입력   : 없음
 *  반환   : DWORD - Mbps (2500, 1000, 100, 10), 연결이 없으면 0
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → rtl8169_getSpeedMbps()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → rtl8169_getSpeedMbps()
 *  호출하는 곳 : rtl_update_info_string(), DrawSettingsUI()
 *  호출하는 함수 : rtl_rd8()
 */
DWORD rtl8169_getSpeedMbps(void)
{
    if (!gs_rtlReady || !gs_rtlMmio) return 0;
    BYTE st = rtl_rd8(RTL_REG_PHYSTATUS);
    // [비트] PHYSTATUS의 비트마다 연결 여부와 속도가 하나씩 들어 있다
    if (!(st & RTL_PHYST_LINK)) return 0;
    if (gs_rtlIs8125 && (st & RTL_PHYST_2500M)) return 2500;
    if (st & RTL_PHYST_1000M) return 1000;
    if (st & RTL_PHYST_100M)  return 100;
    // [비트] RTL_PHYST_10M 표시가 있는지 확인한다
    if (st & RTL_PHYST_10M)   return 10;
    return 1000;
}

/**
 *  보내고 받은 묶음의 수
 *
 *  입력   : 없음
 *  출력   : outTx (DWORD*) - 보낸 수
 *           outRx (DWORD*) - 받은 수
 *           outErr (DWORD*) - 잘못 받은 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → rtl8169_getStats()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → rtl8169_getStats()
 *  호출하는 곳 : DrawSettingsUI()
 */
void rtl8169_getStats(DWORD* outTx, DWORD* outRx, DWORD* outErr)
{
    if (outTx)  *outTx  = gs_rtlTxPackets;
    if (outRx)  *outRx  = gs_rtlRxPackets;
    if (outErr) *outErr = gs_rtlRxErrors;
}

/**
 *  네트워크 층이 부르는 읽기 함수. 받은 것은 따로 줄에 넣으므로 할 일이 없다
 *
 *  입력   : buf (char*) - 쓰지 않는다
 *           len (unsigned) - 쓰지 않는다
 *  반환   : unsigned - 1
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_rtl8169() → rtl8169_installDevice() → (콜백) rtl_net_read()
 *  호출하는 곳 : rtl8169_installDevice()(주소를 넘김)
 */
static unsigned rtl_net_read(char* buf, unsigned len) { (void)buf; (void)len; return 1; }

/**
 *  묶음 하나 보내기 (네트워크 층이 부른다)
 *
 *  입력   : buf (char*) - 이더넷 머리부터 시작하는 묶음
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 1 넘김, 0 실패 (카드가 앞의 것을 아직 보내지 못함)
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_rtl8169() → rtl8169_installDevice() → (콜백) rtl_net_write()
 *  호출하는 곳 : rtl8169_installDevice()(주소를 넘김)
 *  호출하는 함수 : LockForSpinLock(), Pause, UnlockForSpinLock(), memcpy(), memset(), rtl_wr16(), rtl_wr8()
 */
static unsigned rtl_net_write(char* buf, unsigned len)
{
    if (!gs_rtlReady || !buf || len == 0 || len > RTL_BUF_SIZE)
        return 0;

    LockForSpinLock(&gs_rtlTxLock);
    WORD idx = gs_rtlTxCur;
    volatile RTL_DESC* txd = &gs_rtlTxRing[idx];

    int spin = 100000;
    // [비트] OWN 비트가 1인 동안은 카드가 아직 쓰고 있다
    while ((txd->opts1 & RTL_DESC_OWN) && --spin > 0)
        Pause();
    if (txd->opts1 & RTL_DESC_OWN)
    {
        UnlockForSpinLock(&gs_rtlTxLock);
        return 0;
    }

    unsigned sendLen = len;
    memcpy(gs_rtlTxBufs[idx], buf, (int)len);
    if (sendLen < 60)
    {
        memset(gs_rtlTxBufs[idx] + sendLen, 0, (int)(60 - sendLen));
        sendLen = 60;
    }

    // [비트] 이 버퍼는 카드의 것(OWN), 첫 조각이자 마지막 조각(FS, LS), 아래 14비트는 길이
    DWORD flags = RTL_DESC_OWN | RTL_DESC_FS | RTL_DESC_LS | (sendLen & 0x3FFFU);
    if (idx == RTL_TX_COUNT - 1)
        // [비트] 줄의 마지막 칸에는 "처음으로 돌아가라"(EOR) 표시를 붙인다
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

/**
 *  받은 묶음을 모두 네트워크 층으로 넘기기 (한 번에 256개까지)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_kernel_driver() → [gs_kernelDrivers] dm_start_rtl8169() → rtl8169_installDevice() → (태스크) rtl_rx_poll_task() → rtl8169_pollRx()
 *  호출하는 곳 : rtl_irq_handler(), rtl_rx_poll_task()
 *  호출하는 함수 : LockForSpinLock(), netdev_rx_add_queue(), UnlockForSpinLock()
 */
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
        // [비트] OWN 비트가 1이면 아직 받은 것이 없다
        if (opts & RTL_DESC_OWN)
            break;

        // [비트] 오류가 난 묶음은 버린다
        if (opts & RTL_DESC_RES)
        {
            gs_rtlRxErrors++;
        }
        else
        {
            // [비트] 아래 14비트 = 받은 바이트 수 (끝의 검사 값 4바이트 포함)
            WORD pktLen = (WORD)(opts & 0x3FFFU);
            if (pktLen >= 18) pktLen -= 4; // Strip Ethernet FCS
            if (pktLen >= 14 && pktLen <= RTL_BUF_SIZE)
            {
                gs_rtlRxPackets++;
                netdev_rx_add_queue(gs_rtlNetDev, (char*)gs_rtlRxBufs[idx], pktLen);
            }
        }

        // [비트] 칸을 다시 카드에 돌려준다: OWN과 버퍼의 크기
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

/**
 *  랜카드 인터럽트 처리
 *
 *  기능   : 일어난 일을 읽고 같은 값을 써서 지운 뒤, 받은 것이 있으면 꺼내고 연결이 바뀌었으면 정보를 고친다
 *  입력   : pciDev (pciDev_t*) - PCI 장치 정보
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_rtl8169() → rtl8169_installDevice() → (콜백) rtl_irq_handler()
 *  호출하는 곳 : rtl8169_installDevice()(주소를 넘김)
 *  호출하는 함수 : rtl_rd32(), rtl_wr32(), rtl8169_pollRx(), rtl_update_info_string(), rtl_rd16(), rtl_wr16()
 */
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
            // [비트] 비트 0 = 받음, 비트 4 = 받을 칸이 모자람
            if (isr & 0x00000011U) // ROK | RDU
                rtl8169_pollRx();
            // [비트] 비트 5 = 랜선 연결이 바뀜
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
            // [비트] 비트 0 = 받음, 비트 4 = 받을 칸이 모자람
            if (isr & 0x0011U) // ROK | RDU
                rtl8169_pollRx();
            // [비트] 비트 5 = 랜선 연결이 바뀜
            if (isr & 0x0020U) // LinkChg
                rtl_update_info_string();
        }
    }
}

static volatile BOOL gs_rtlDhcpInFlight = FALSE;

/**
 *  랜선이 꽂혔을 때 DHCP로 주소를 받는 태스크 (한 번 하고 끝난다)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_kernel_driver() → [gs_kernelDrivers] dm_start_rtl8169() → rtl8169_installDevice() → (태스크) rtl_rx_poll_task() → (태스크) rtl_auto_dhcp_task()
 *  호출하는 곳 : rtl_rx_poll_task()(주소를 넘김)
 *  호출하는 함수 : netif_findbyname(), rtl8169_isLinkUp(), dhcp_config_if(), ExitTask()
 */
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

/**
 *  받은 것을 확인하는 태스크
 *
 *  기능   : 인터럽트를 놓쳐도 되도록 계속 확인한다. 250번에 한 번은 랜선 연결도 확인하여, 꽂혔으면 DHCP를 시작한다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_rtl8169() → rtl8169_installDevice() → (태스크) rtl_rx_poll_task()
 *  호출하는 곳 : rtl8169_installDevice()(주소를 넘김)
 *  호출하는 함수 : rtl8169_isLinkUp(), rtl8169_pollRx(), rtl_update_info_string(), DebugLog_Write(), netif_findbyname(), CreateTask(), rtl_auto_dhcp_task()(주소를 넘김), Sleep(), ExitTask()
 */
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
                        // [비트] TASK_FLAGS_LOW, TASK_FLAGS_THREAD, TASK_FLAGS_SYSTEM 표시를 함께 쓴다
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

/**
 *  주소가 정한 배수인 메모리 얻기 (0으로 채운다)
 *
 *  입력   : sz (size_t) - 바이트 수
 *           align (size_t) - 배수 (2의 거듭제곱)
 *  반환   : void* - 메모리, 실패하면 NULL
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_rtl8169() → rtl8169_installDevice() → rtl_alloc_aligned()
 *  호출하는 곳 : rtl8169_installDevice()
 *  호출하는 함수 : AllocateMemory(), memset()
 */
static void* rtl_alloc_aligned(size_t sz, size_t align)
{
    BYTE* raw = (BYTE*)AllocateMemory(sz + align);
    if (!raw) return NULL;
    // [비트] align의 배수로 올린다: (align-1)을 더한 뒤 아래 비트를 0으로 만든다
    void* aligned = (void*)(((QWORD)raw + (QWORD)(align - 1)) & ~(QWORD)(align - 1));
    memset(aligned, 0, (int)sz);
    return aligned;
}

/**
 *  랜카드를 찾아 켜고 네트워크(eth0)에 등록하기
 *
 *  기능   : 순서: 전원 켜기 → 레지스터 주소 찾기 → 칩 알아내기 → 초기화 → 하드웨어 주소 읽기 → 줄과 버퍼 만들기 → 보내기와 받기 켜기 → 랜선 연결 확인 → 등록, 인터럽트, 태스크
 *  입력   : pciDev (pciDev_t*) - PCI 장치 정보
 *  반환   : BOOL - 성공이면 TRUE, Realtek이 아니거나 실패하면 FALSE
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind_all() → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_rtl8169() → rtl8169_installDevice()
 *  호출하는 곳 : dm_start_rtl8169()
 *  호출하는 함수 : pci_getExtendedCapability(), pci_configRead(), pci_configWrite_word(), Sleep(), DebugLog_Write(), pci_mapMMIO(), InitializeSpinLock(), rtl_rd32(), rtl_identify_chip(), rtl_rd8() 외 20개
 */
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
        // [비트] 아래 2비트 = 전원 상태. 0(D0)이 완전히 켜진 상태다
        if ((pmcsr & 0x0003) != 0)
        {
            pci_configWrite_word(pciDev, (uint8_t)(pmCap + 4), (uint16_t)(pmcsr & ~0x0003));
            Sleep(10);
        }
    }

    // Enable I/O + MMIO + Bus Master and ensure legacy INTx is not masked
    WORD cmd = (WORD)pci_configRead(pciDev, PCI_COMMAND, 2);
    // [비트] 비트 0 = 포트, 비트 1 = 메모리 주소, 비트 2 = 장치가 메모리를 직접 읽고 쓰기
    cmd |= 0x0007;
    // [비트] 비트 10 = 인터럽트 막기. 0으로 만들어 허용한다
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
            // [비트] 비트 0이 1이면 포트 주소라서 쓰지 않는다
            if (lo == 0 || (lo & 1U)) continue;
            // [비트] 아래 4비트는 주소가 아니라 종류를 나타내므로 지운다
            QWORD base = (QWORD)(lo & ~0xFULL);
            // [비트] 비트 2~1이 2면 64비트 주소다. 다음 레지스터가 위쪽 32비트다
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
    // [비트] 비트 30~20의 값으로 칩의 종류를 구별한다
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
    // [비트] 초기화가 끝나면 카드가 RST 비트를 0으로 만든다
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
        memcpy(gs_rtlMac, savedMac, 6);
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
        // [비트] 아래 14비트만 쓴다
        gs_rtlRxRing[i].opts1 = RTL_DESC_OWN | (RTL_BUF_SIZE & 0x3FFFU) |
                                ((i == RTL_RX_COUNT - 1) ? RTL_DESC_EOR : 0U);
    }
    for (int i = 0; i < RTL_TX_COUNT; i++)
    {
        gs_rtlTxBufs[i] = (BYTE*)rtl_alloc_aligned(RTL_BUF_SIZE, 16);
        if (!gs_rtlTxBufs[i]) return FALSE;
        gs_rtlTxRing[i].addr  = (QWORD)gs_rtlTxBufs[i];
        // [비트] 카드에 줄 칸: OWN, 버퍼의 크기, 마지막 칸이면 EOR
        gs_rtlTxRing[i].opts2 = 0;
        gs_rtlTxRing[i].opts1 = (i == RTL_TX_COUNT - 1) ? RTL_DESC_EOR : 0U;
    }

    // 6. Hardware Config Unlock & Realtek PCIe GbE Critical Init
    rtl_wr8(RTL_REG_9346CR, 0xC0);

    // [CRITICAL for RTL8168G/H, RTL8111G/H, RTL8125]: Clear RXDV_GATED_EN (bit 19 of MISC 0xF0)!
    // Without this, modern Realtek PCIe GbE NICs drop 100% of RX packets!
    DWORD misc = rtl_rd32(RTL_REG_MISC);
    // [비트] RTL_MISC_RXDV_GATED 표시가 있는지 확인한다
    if (misc & RTL_MISC_RXDV_GATED)
    {
        // [비트] RTL_MISC_RXDV_GATED 표시를 끈다
        rtl_wr32(RTL_REG_MISC, misc & ~RTL_MISC_RXDV_GATED);
    }

    // Clear C+ Command VLAN/Checksum offload bits so raw Ethernet frames arrive cleanly
    WORD cpcr = rtl_rd16(RTL_REG_CPCR);
    // [비트] 비트 6~5를 끈다 (다른 비트는 그대로)
    cpcr &= ~(0x0060U); // Clear RxVLAN (bit 6) and RxChkSum (bit 5)
    rtl_wr16(RTL_REG_CPCR, cpcr);

    // Accept all multicast hash entries
    // [비트] 비트 19가 1이면 받은 묶음을 모두 버리므로 0으로 만든다
    rtl_wr32(RTL_REG_MAR0, 0xFFFFFFFFU);
    rtl_wr32(RTL_REG_MAR4, 0xFFFFFFFFU);

    // Max RX packet size (2048B) & Max TX packet size threshold
    rtl_wr16(RTL_REG_RMS, 0x0800);
    rtl_wr8(RTL_REG_MTPS, gs_rtlIs8125 ? 0x27 : 0x3B);

    // [비트] 비트 6(VLAN 꼬리표 떼기)과 비트 5(검사 합 맡기기)를 끈다
    // Program 64-bit descriptor ring addresses (HI then LO)
    rtl_wr32(RTL_REG_TNPDS_HI, (DWORD)((QWORD)gs_rtlTxRing >> 32));
    rtl_wr32(RTL_REG_TNPDS_LO, (DWORD)((QWORD)gs_rtlTxRing & 0xFFFFFFFFULL));
    rtl_wr32(RTL_REG_THPDS_HI, 0);
    rtl_wr32(RTL_REG_THPDS_LO, 0);
    // [비트] 비트 32 위쪽만 꺼낸다
    rtl_wr32(RTL_REG_RDSAR_HI, (DWORD)((QWORD)gs_rtlRxRing >> 32));
    // [비트] 아래 32비트만 쓴다
    rtl_wr32(RTL_REG_RDSAR_LO, (DWORD)((QWORD)gs_rtlRxRing & 0xFFFFFFFFULL));

    // Enable Receiver & Transmitter (must precede TCR/RCR on RTL8168C+ / RTL8111G/H)
    // [비트] RTL_CR_RE, RTL_CR_TE 표시를 함께 쓴다
    rtl_wr8(RTL_REG_CR, RTL_CR_RE | RTL_CR_TE);

    // Configure TX (IFG=3, unlimited DMA burst) & RX (unlimited FIFO/DMA + AB|AM|APM[|AAP])
    // [비트] 줄의 주소를 위쪽 32비트와 아래쪽 32비트로 나누어 쓴다
    rtl_wr32(RTL_REG_TCR, 0x03000700U);
    DWORD rcr = rtl_is_valid_mac(gs_rtlMac) ? 0x0000E70EU : 0x0000E70FU;
    rtl_wr32(RTL_REG_RCR, rcr);

    // Lock config registers
    rtl_wr8(RTL_REG_9346CR, 0x00);

    // 7. Wake PHY from power-down & ensure Gigabit Auto-Negotiation is active
    WORD bmcr = rtl_mdio_read(0);
    if (bmcr != 0xFFFF)
    {
        // [비트] 비트 11~10 가운데 켜진 것이 있는지 확인한다
        if (bmcr & 0x0C00U) // Power Down (bit 11) or Isolate (bit 10)
            // [비트] 비트 11~10을 지운다
            rtl_mdio_write(0, (WORD)(bmcr & ~0x0C00U));
        // [비트] RTL_PHYST_LINK 표시가 없는지 확인한다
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
    // [비트] 비트 11 = 전원 끄기, 비트 10 = 떼어 놓기. 둘 다 0으로 만들어 깨운다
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

    // [비트] TASK_FLAGS_MEDIUM, TASK_FLAGS_THREAD, TASK_FLAGS_SYSTEM 표시를 함께 쓴다
    CreateTask(TASK_FLAGS_MEDIUM | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM, 0, 0,
               (QWORD)rtl_rx_poll_task, TASK_LOADBALANCINGID);

    rtl_update_info_string();
    printf("[NET] %s ready (dev=0x%X xid=0x%X MMIO=0x%Q)\n",
           gs_rtlInfo, (DWORD)gs_rtlDevId, gs_rtlXid, mmioBase);
    DebugLog_Write("NET", "RTL_READY %s dev=0x%X xid=0x%X mmio=0x%Q irq=%u physt=0x%X",
                   gs_rtlInfo, (DWORD)gs_rtlDevId, gs_rtlXid, mmioBase,
                   (DWORD)pciDev->irq, (DWORD)rtl_rd8(RTL_REG_PHYSTATUS));
    return TRUE;
}

/**
 *  이 드라이버가 쓰이고 있는가
 *
 *  입력   : 없음
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → rtl8169_isAvailable()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetGetIfInfo() → jg_fill_netif_info() → rtl8169_isAvailable()
 *  호출하는 곳 : BootNetworkDhcpTask(), DrawSettingsUI(), jg_fill_netif_info(), wb_load_builtin_sysinfo()
 */
BOOL rtl8169_isAvailable(void) { return gs_rtlReady; }
/**
 *  카드의 정보 한 줄
 *
 *  입력   : 없음
 *  반환   : const char* - 글자
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → rtl8169_getInfo()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → rtl8169_getInfo()
 *  호출하는 곳 : DrawSettingsUI(), wb_load_builtin_sysinfo()
 */
const char* rtl8169_getInfo(void) { return gs_rtlInfo; }
