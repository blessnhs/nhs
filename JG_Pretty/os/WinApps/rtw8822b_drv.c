/*
 * rtw8822b_drv.c - Realtek RTL8812BU / RTL8822BU (0BDA:B812) User-Mode USB Driver
 *
 * Implements the full Stage-2 hardware bringup and packet datapath over JG OS generic USB:
 *   - Vendor control register R/W (0xC0/0x40 bReq=0x05) + on-section 0x4E0 sync
 *   - Card-enable power sequence + system/platform config
 *   - Physical/logical eFuse parser (MAC address, XTAL cap, RFE option)
 *   - 8051/3081 IDDMA Firmware loader (WinApps/Drivers/rtw8822b_fw.bin -> DMEM/IMEM/EMEM)
 *   - TXDMA / Priority Queue / LLT / H2C initialization
 *   - MAC, AGC, BB, RF-A, RF-B table loader with runtime PHY condition evaluation
 *   - 2.4GHz & 5GHz channel tuning (BB + MAC + RF reg 0x18/0xBE + CCA + RFE)
 *   - 48-byte TX descriptor + checksum Builder & Bulk OUT MPDU transmit
 *   - Bulk IN RX parser (with RX aggregation unpacking & 24-byte RX descriptor)
 */

#include "rtw8822b_drv.h"
#include "rtw8822b_tables.h"

#ifndef NULL
#define NULL ((void*)0)
#endif

/* msvcrt + kernel32 imports */
DLLIMP void  Sleep(DWORD dwMilliseconds);
DLLIMP int   snprintf(char* buf, size_t cap, const char* fmt, ...);
DLLIMP void* memcpy(void* d, const void* s, size_t n);
DLLIMP void* memset(void* d, int v, size_t n);
DLLIMP void* malloc(size_t sz);
DLLIMP void  free(void* p);

/* Additional RTL8822B BB/RFE/EFUSE defines (from rtw8822b.h & mac.h) */
#define RTW_TX_DESC_SIZE          48
#define RTW_RX_DESC_SIZE          24
#define RTW_PHY_STATUS_SZ         4
#define RTW_USB_CMD_READ          0xC0
#define RTW_USB_CMD_WRITE         0x40
#define RTW_USB_CMD_REQ           0x05

#define OCPBASE_RXBUF_FW_88XX     0x18680000U
#define OCPBASE_TXBUF_88XX        0x18780000U
#define OCPBASE_IMEM_88XX         0x00030000U
#define OCPBASE_DMEM_88XX         0x00200000U

#define FW_HDR_SIZE               64
#define FW_HDR_CHKSUM_SIZE        8

#define REG_MACID0                0x0610
#define REG_BSSID0                0x0618
#define REG_SECCFG0               0x0680
#define REG_SND_PTCL_CTRL         0x0718
#define BIT_DIS_CHK_VHTSIGB_CRC   BIT(6)

#define REG_HTSTFWT               0x0800
#define REG_RXCCAMSK              0x0814
#define REG_L1WT                  0x083C
#define REG_L1PKWT                0x0840
#define REG_MRC                   0x0850
#define REG_ADC40                 0x08C8
#define REG_CDDTXP                0x093C
#define REG_TXPSEL1               0x0940
#define REG_ACBB0                 0x0948
#define REG_ACBBRXFIR             0x094C
#define REG_ACGG2TBL              0x0958
#define REG_ADCINI                0x0A04
#define REG_TXSF2                 0x0A24
#define REG_TXSF6                 0x0A28
#define REG_RXDESC                0x0A2C
#define REG_ENTXCCK               0x0A80
#define REG_AGCTR_A               0x0C08
#define REG_TXDFIR                0x0C20
#define REG_TRSW                  0x0CA0
#define REG_RFESEL0               0x0CB0
#define REG_RFESEL8               0x0CB4
#define REG_RFECTL                0x0CB8
#define REG_RFEINV                0x0CBC
#define REG_AGCTR_B               0x0E08
#define REG_ANTWT                 0x1904

#define MASKDWORD                 0xFFFFFFFFU
#define MASKLWORD                 0x0000FFFFU
#define MASKBYTE0                 0x000000FFU
#define MASKBYTE1                 0x0000FF00U
#define RFREG_MASK                0x000FFFFFU
#define INV_RF_DATA               0xFFFFFFFFU

#define RF_PATH_A                 0
#define RF_PATH_B                 1
#define BB_PATH_A                 0x01
#define BB_PATH_B                 0x02
#define BB_PATH_AB                0x03

#define INTF_PCIE                 BIT(0)
#define INTF_USB                  BIT(1)
#define INTF_SDIO                 BIT(2)
#define BRANCH_IF                 0
#define BRANCH_ELIF               1
#define BRANCH_ELSE               2
#define BRANCH_ENDIF              3

#define TX_DESC_QSEL_BEACON       16
#define TX_DESC_QSEL_HIGH         17
#define TX_DESC_QSEL_MGMT         18
#define TX_DESC_QSEL_H2C          19

#ifndef BIT_ENSWBCN
#define BIT_ENSWBCN               BIT(8)
#endif
#ifndef BIT_BCN_VALID_V1
#define BIT_BCN_VALID_V1          BIT(15)
#endif
#ifndef BIT_MASK_BCN_HEAD_1_V1
#define BIT_MASK_BCN_HEAD_1_V1    0x0FFFU
#endif

#define RTW_DMA_MAPPING_EXTRA     0
#define RTW_DMA_MAPPING_LOW       1
#define RTW_DMA_MAPPING_NORMAL    2
#define RTW_DMA_MAPPING_HIGH      3

#define WLAN_RCR_SCAN_CFG         (BIT_AAP | BIT_APM | BIT_AM | BIT_AB | BIT_AMF | BIT_APP_PHYSTS | BIT_DISDECMYPKT)
#define WLAN_RCR_ASSOC_CFG        (BIT_APM | BIT_AM | BIT_AB | BIT_AMF | BIT_CBSSID_DATA | BIT_CBSSID_BCN | BIT_APP_PHYSTS | BIT_DISDECMYPKT)

typedef struct {
    BYTE hq_num, lq_num, nq_num, exq_num, gapq_num;
} RTW_PAGE_TABLE;

typedef struct {
    BYTE dma_map_vo, dma_map_vi, dma_map_be, dma_map_bk, dma_map_mg, dma_map_hi;
} RTW_RQPN;

static const RTW_PAGE_TABLE k_page_table_8822b[5] = {
    {64, 64, 64, 64, 1}, /* 0: SDIO */
    {64, 64, 64, 64, 1}, /* 1: PCIE */
    {64, 64,  0,  0, 1}, /* 2: USB 2 bulkout */
    {64, 64, 64,  0, 1}, /* 3: USB 3 bulkout */
    {64, 64, 64, 64, 1}, /* 4: USB 4 bulkout */
};

static const RTW_RQPN k_rqpn_table_8822b[5] = {
    {2, 2, 1, 1, 0, 3},
    {2, 2, 1, 1, 0, 3},
    {2, 2, 2, 3, 3, 3},
    {2, 2, 1, 1, 3, 3},
    {2, 2, 1, 1, 0, 3},
};

static const BYTE k_low_band[15]    = {0x7, 0x6, 0x6, 0x5, 0x0, 0x0, 0x7, 0xff, 0x6, 0x5, 0x0, 0x0, 0x7, 0x6, 0x6};
static const BYTE k_middle_band[23] = {0x6, 0x5, 0x0, 0x0, 0x7, 0x6, 0x6, 0xff, 0x0, 0x0, 0x7, 0x6, 0x6, 0x5, 0x0, 0xff, 0x7, 0x6, 0x6, 0x5, 0x0, 0x0, 0x7};
static const BYTE k_high_band[15]   = {0x5, 0x5, 0x0, 0x7, 0x7, 0x6, 0x5, 0xff, 0x0, 0x7, 0x7, 0x6, 0x5, 0x5, 0x0};

static void drv_log(RTW_USB_CTX* ctx, const char* msg)
{
    if (ctx && ctx->logFn && msg) ctx->logFn(ctx->logUser, msg);
}

static int ctz32(DWORD v)
{
    int c = 0;
    if (!v) return 0;
    while (!(v & 1U)) { v >>= 1; c++; }
    return c;
}

static void udelay_approx(int us)
{
    if (us >= 1000) Sleep((DWORD)(us / 1000));
    else if (us > 150) Sleep(1);
    else {
        volatile int spin = us * 120;
        while (spin-- > 0) {}
    }
}

/* ============================================================================
 * USB Vendor Control Register Access (with 8822B On-Section 0x4E0 Sync)
 * ============================================================================ */
static void rtw_usb_reg_sec(RTW_USB_CTX* ctx, DWORD addr, DWORD valCopy)
{
    if (addr <= 0xFFU || (addr >= 0x1000U && addr <= 0x10FFU)) {
        BYTE tmp[4];
        tmp[0] = (BYTE)(valCopy & 0xFFU);
        tmp[1] = (BYTE)((valCopy >> 8) & 0xFFU);
        tmp[2] = (BYTE)((valCopy >> 16) & 0xFFU);
        tmp[3] = (BYTE)((valCopy >> 24) & 0xFFU);
        JG_USB_CTRL_REQ req;
        memset(&req, 0, sizeof(req));
        req.devIndex = ctx->usbDevIdx;
        req.reqType  = RTW_USB_CMD_WRITE;
        req.request  = RTW_USB_CMD_REQ;
        req.value    = 0x04E0;
        req.index    = 0;
        req.length   = 1;
        req.isIn     = 0;
        req.buffer   = tmp;
        if (JG_UsbControlTransfer(&req)) ctx->ctrlWriteOk++;
        else { ctx->ctrlWriteFail++; ctx->lastFailAddr = 0x04E0; ctx->lastFailIsWrite = 1; }
    }
}

static DWORD rtw_usb_read_n(RTW_USB_CTX* ctx, DWORD addr, WORD len)
{
    BYTE buf[4] = {0, 0, 0, 0};
    JG_USB_CTRL_REQ req;
    memset(&req, 0, sizeof(req));
    req.devIndex = ctx->usbDevIdx;
    req.reqType  = RTW_USB_CMD_READ;
    req.request  = RTW_USB_CMD_REQ;
    req.value    = (WORD)(addr & 0xFFFFU);
    req.index    = 0;
    req.length   = len;
    req.isIn     = 1;
    req.buffer   = buf;
    int ok = 0;
    for (int t = 0; t < 3 && !ok; t++) {
        ok = JG_UsbControlTransfer(&req);
        if (!ok) udelay_approx(150);
    }
    if (ok) ctx->ctrlReadOk++;
    else { ctx->ctrlReadFail++; ctx->lastFailAddr = addr; ctx->lastFailIsWrite = 0; }
    DWORD v = (DWORD)buf[0] | ((DWORD)buf[1] << 8) | ((DWORD)buf[2] << 16) | ((DWORD)buf[3] << 24);
    if (ok) rtw_usb_reg_sec(ctx, addr, v);
    return v;
}

static void rtw_usb_write_n(RTW_USB_CTX* ctx, DWORD addr, DWORD val, WORD len)
{
    BYTE buf[4];
    buf[0] = (BYTE)(val & 0xFFU);
    buf[1] = (BYTE)((val >> 8) & 0xFFU);
    buf[2] = (BYTE)((val >> 16) & 0xFFU);
    buf[3] = (BYTE)((val >> 24) & 0xFFU);
    JG_USB_CTRL_REQ req;
    memset(&req, 0, sizeof(req));
    req.devIndex = ctx->usbDevIdx;
    req.reqType  = RTW_USB_CMD_WRITE;
    req.request  = RTW_USB_CMD_REQ;
    req.value    = (WORD)(addr & 0xFFFFU);
    req.index    = 0;
    req.length   = len;
    req.isIn     = 0;
    req.buffer   = buf;
    int ok = 0;
    for (int t = 0; t < 3 && !ok; t++) {
        ok = JG_UsbControlTransfer(&req);
        if (!ok) udelay_approx(150);
    }
    if (ok) ctx->ctrlWriteOk++;
    else { ctx->ctrlWriteFail++; ctx->lastFailAddr = addr; ctx->lastFailIsWrite = 1; }
    if (ok) rtw_usb_reg_sec(ctx, addr, val);
}

BYTE  rtw_usb_read8(RTW_USB_CTX* ctx, DWORD addr)  { return (BYTE)(rtw_usb_read_n(ctx, addr, 1) & 0xFFU); }
WORD  rtw_usb_read16(RTW_USB_CTX* ctx, DWORD addr) { return (WORD)(rtw_usb_read_n(ctx, addr, 2) & 0xFFFFU); }
DWORD rtw_usb_read32(RTW_USB_CTX* ctx, DWORD addr) { return rtw_usb_read_n(ctx, addr, 4); }
void  rtw_usb_write8(RTW_USB_CTX* ctx, DWORD addr, BYTE val)   { rtw_usb_write_n(ctx, addr, val, 1); }
void  rtw_usb_write16(RTW_USB_CTX* ctx, DWORD addr, WORD val)  { rtw_usb_write_n(ctx, addr, val, 2); }
void  rtw_usb_write32(RTW_USB_CTX* ctx, DWORD addr, DWORD val) { rtw_usb_write_n(ctx, addr, val, 4); }

static void rtw_write8_set(RTW_USB_CTX* ctx, DWORD addr, BYTE bit)
{ rtw_usb_write8(ctx, addr, (BYTE)(rtw_usb_read8(ctx, addr) | bit)); }
static void rtw_write8_clr(RTW_USB_CTX* ctx, DWORD addr, BYTE bit)
{ rtw_usb_write8(ctx, addr, (BYTE)(rtw_usb_read8(ctx, addr) & (BYTE)(~bit))); }
static void rtw_write8_mask(RTW_USB_CTX* ctx, DWORD addr, BYTE mask, BYTE val)
{
    int sh = ctz32(mask);
    BYTE cur = rtw_usb_read8(ctx, addr);
    cur = (BYTE)((cur & (BYTE)(~mask)) | (((val) << sh) & mask));
    rtw_usb_write8(ctx, addr, cur);
}
static void rtw_write16_set(RTW_USB_CTX* ctx, DWORD addr, WORD bit)
{ rtw_usb_write16(ctx, addr, (WORD)(rtw_usb_read16(ctx, addr) | bit)); }
static void rtw_write32_set(RTW_USB_CTX* ctx, DWORD addr, DWORD bit)
{ rtw_usb_write32(ctx, addr, rtw_usb_read32(ctx, addr) | bit); }
static void rtw_write32_clr(RTW_USB_CTX* ctx, DWORD addr, DWORD bit)
{ rtw_usb_write32(ctx, addr, rtw_usb_read32(ctx, addr) & (~bit)); }
static void rtw_write32_mask(RTW_USB_CTX* ctx, DWORD addr, DWORD mask, DWORD val)
{
    if (mask == MASKDWORD) {
        rtw_usb_write32(ctx, addr, val);
        return;
    }
    int sh = ctz32(mask);
    DWORD cur = rtw_usb_read32(ctx, addr);
    cur = (cur & (~mask)) | (((val) << sh) & mask);
    rtw_usb_write32(ctx, addr, cur);
}
static void rtw_write32s_mask(RTW_USB_CTX* ctx, DWORD addr, DWORD mask, DWORD val)
{
    rtw_write32_mask(ctx, addr, mask, val);
    rtw_write32_mask(ctx, addr + 0x200U, mask, val);
}
static DWORD rtw_read32_mask(RTW_USB_CTX* ctx, DWORD addr, DWORD mask)
{
    DWORD v = rtw_usb_read32(ctx, addr);
    if (mask == MASKDWORD) return v;
    return (v & mask) >> ctz32(mask);
}

static DWORD rtw_read_rf(RTW_USB_CTX* ctx, int rfPath, DWORD addr, DWORD mask)
{
    DWORD base = (rfPath == RF_PATH_A) ? 0x2800U : 0x2C00U;
    DWORD direct = base + ((addr & 0xFFU) << 2);
    return rtw_read32_mask(ctx, direct, mask & RFREG_MASK);
}

static void rtw_write_rf_sipi(RTW_USB_CTX* ctx, int rfPath, DWORD addr, DWORD mask, DWORD data)
{
    DWORD sipiAddr = (rfPath == RF_PATH_A) ? 0x0C90U : 0x0E90U;
    DWORD m = mask & RFREG_MASK;
    addr &= 0xFFU;
    if (m != RFREG_MASK) {
        DWORD old = rtw_read_rf(ctx, rfPath, addr, RFREG_MASK);
        if (old == INV_RF_DATA) return;
        int sh = ctz32(m);
        data = (old & (~m)) | (data << sh);
    }
    DWORD combined = ((addr << 20) | (data & 0x000FFFFFU)) & 0x0FFFFFFFU;
    rtw_usb_write32(ctx, sipiAddr, combined);
    udelay_approx(15);
}

static int check_hw_ready8_poll(RTW_USB_CTX* ctx, DWORD addr, BYTE mask, BYTE target, int maxIter, BYTE* outLast)
{
    BYTE last = 0;
    for (int i = 0; i < maxIter; i++) {
        last = rtw_usb_read8(ctx, addr);
        if ((last & mask) == (target & mask)) {
            if (outLast) *outLast = last;
            return 1;
        }
        if (i < 50) udelay_approx(100);
        else Sleep(1);
    }
    if (outLast) *outLast = last;
    return 0;
}

static int check_hw_ready16_poll(RTW_USB_CTX* ctx, DWORD addr, WORD mask, WORD target, int maxIter)
{
    for (int i = 0; i < maxIter; i++) {
        if ((rtw_usb_read16(ctx, addr) & mask) == (target & mask)) return 1;
        Sleep(2);
    }
    return 0;
}

static int check_hw_ready32_poll(RTW_USB_CTX* ctx, DWORD addr, DWORD mask, DWORD target, int maxIter)
{
    for (int i = 0; i < maxIter; i++) {
        if ((rtw_usb_read32(ctx, addr) & mask) == (target & mask)) return 1;
        udelay_approx(100);
    }
    return 0;
}

/* Registers behind a window: who may transmit, Wi-Fi or Bluetooth (0x38 and others). Bit 31 starts the
 * access, bit 30 makes it a write, 19:16 select the four bytes. */
static DWORD ltecoex_read(RTW_USB_CTX* ctx, DWORD reg)
{
    if (!check_hw_ready32_poll(ctx, LTECOEX_ACCESS_CTRL, LTECOEX_READY, LTECOEX_READY, 200)) return 0xFFFFFFFFU;
    rtw_usb_write32(ctx, LTECOEX_ACCESS_CTRL, 0x800F0000U | reg);
    return rtw_usb_read32(ctx, LTECOEX_READ_DATA);
}

static int ltecoex_write(RTW_USB_CTX* ctx, DWORD reg, DWORD val)
{
    if (!check_hw_ready32_poll(ctx, LTECOEX_ACCESS_CTRL, LTECOEX_READY, LTECOEX_READY, 200)) return 0;
    rtw_usb_write32(ctx, LTECOEX_WRITE_DATA, val);
    rtw_usb_write32(ctx, LTECOEX_ACCESS_CTRL, 0xC00F0000U | reg);
    return 1;
}

/* ============================================================================
 * Power Sequence & System Init
 * ============================================================================ */
static int run_pwr_seq(RTW_USB_CTX* ctx, const char* tag, const struct rtw_pwr_seq_cmd* const* seq)
{
    BYTE cutMask = (BYTE)(1U << (ctx->cutVersion + 1U));
    BYTE intfMask = RTW_PWR_INTF_USB_MSK;
    int step = 0;

    for (int s = 0; seq[s] != NULL; s++) {
        const struct rtw_pwr_seq_cmd* c = seq[s];
        for (; c->cmd != RTW_PWR_CMD_END; c++, step++) {
            if (!(c->intf_mask & intfMask) || !(c->cut_mask & cutMask)) continue;
            if (c->cmd == RTW_PWR_CMD_WRITE) {
                BYTE v = rtw_usb_read8(ctx, c->offset);
                v = (BYTE)((v & (BYTE)(~c->mask)) | (c->value & c->mask));
                rtw_usb_write8(ctx, c->offset, v);
            } else if (c->cmd == RTW_PWR_CMD_POLLING) {
                BYTE got = 0;
                if (!check_hw_ready8_poll(ctx, c->offset, c->mask, c->value, 800, &got)) {
                    char msg[140];
                    snprintf(msg, sizeof(msg),
                             "[PWR] Poll timeout (%s#%d reg=0x%04X m=0x%02X want=0x%02X got=0x%02X rdF=%u wrF=%u@0x%X)",
                             tag, step, (unsigned)c->offset, (unsigned)c->mask, (unsigned)c->value,
                             (unsigned)got, (unsigned)ctx->ctrlReadFail, (unsigned)ctx->ctrlWriteFail,
                             (unsigned)ctx->lastFailAddr);
                    drv_log(ctx, msg);
                    return -1;
                }
            } else if (c->cmd == RTW_PWR_CMD_DELAY) {
                if (c->value == RTW_PWR_DELAY_US) udelay_approx(c->offset);
                else Sleep(c->offset ? c->offset : 1);
            }
        }
    }
    return 0;
}

static void mac_pre_system_cfg(RTW_USB_CTX* ctx)
{
    rtw_usb_write8(ctx, REG_RSV_CTRL, 0);

    DWORD v = rtw_usb_read32(ctx, REG_PAD_CTRL1);
    v |= (BIT_PAPE_WLBT_SEL | BIT_LNAON_WLBT_SEL);
    rtw_usb_write32(ctx, REG_PAD_CTRL1, v);

    v = rtw_usb_read32(ctx, REG_LED_CFG);
    v &= ~(BIT_PAPE_SEL_EN | BIT_LNAON_SEL_EN);
    rtw_usb_write32(ctx, REG_LED_CFG, v);

    v = rtw_usb_read32(ctx, REG_GPIO_MUXCFG);
    v |= BIT_WLRFE_4_5_EN;
    rtw_usb_write32(ctx, REG_GPIO_MUXCFG, v);

    rtw_write8_clr(ctx, REG_SYS_FUNC_EN, (BYTE)(BIT_FEN_BB_RSTB | BIT_FEN_BB_GLB_RST));
    rtw_write8_clr(ctx, REG_RF_CTRL, (BYTE)(BIT_RF_SDM_RSTB | BIT_RF_RSTB | BIT_RF_EN));
    rtw_write32_clr(ctx, REG_WLRF1, BIT_WLRF1_BBRF_EN);
}

static int mac_power_on(RTW_USB_CTX* ctx)
{
    mac_pre_system_cfg(ctx);

    BYTE cr  = rtw_usb_read8(ctx, REG_CR);
    BYTE st1 = rtw_usb_read8(ctx, REG_SYS_STATUS1 + 1);
    int curOn = 1;
    if (cr == 0xEA || (st1 & 0x01)) curOn = 0;

    char msg[128];
    snprintf(msg, sizeof(msg), "[HW] Pre-power CR=0x%02X ST1=0x%02X curOn=%d (rd=%u/%u wr=%u/%u)",
             (unsigned)cr, (unsigned)st1, curOn,
             (unsigned)ctx->ctrlReadOk, (unsigned)ctx->ctrlReadFail,
             (unsigned)ctx->ctrlWriteOk, (unsigned)ctx->ctrlWriteFail);
    drv_log(ctx, msg);

    if (curOn) {
        /* Exact Linux rtw_mac_power_on() -EALREADY recovery: power off first, re-cfg, then power on */
        run_pwr_seq(ctx, "dis", card_disable_flow_8822b);
        mac_pre_system_cfg(ctx);
    }

    if (run_pwr_seq(ctx, "en", card_enable_flow_8822b) < 0)
        return -1;
    rtw_write8_clr(ctx, REG_SYS_STATUS1 + 1, 0x01);

    /* __rtw_mac_init_system_cfg */
    DWORD dmem = rtw_usb_read32(ctx, REG_CPU_DMEM_CON);
    dmem |= (BIT_WL_PLATFORM_RST | BIT_DDMA_EN);
    rtw_usb_write32(ctx, REG_CPU_DMEM_CON, dmem);

    rtw_write8_set(ctx, REG_SYS_FUNC_EN + 1, 0xDC);
    BYTE crExt = (BYTE)((rtw_usb_read8(ctx, REG_CR_EXT + 3) & 0xF0) | 0x0C);
    rtw_usb_write8(ctx, REG_CR_EXT + 3, crExt);

    DWORD fwctl = rtw_usb_read32(ctx, REG_MCUFW_CTRL);
    if (fwctl & BIT_BOOT_FSPI_EN) {
        rtw_usb_write32(ctx, REG_MCUFW_CTRL, fwctl & (~BIT_BOOT_FSPI_EN));
        rtw_write32_clr(ctx, REG_GPIO_MUXCFG, BIT_FSPI_EN);
    }
    return 0;
}

/* ============================================================================
 * eFuse Reader (Physical -> Logical -> MAC / XTAL / RFE)
 * ============================================================================ */
static void read_efuse_info(RTW_USB_CTX* ctx)
{
    /* Defaults for NEXTU / RTL8822BU in case eFuse cells are blank */
    ctx->rfeOption = 2;
    ctx->xtalK     = 0x20;
    ctx->macAddr[0] = 0x00; ctx->macAddr[1] = 0xE0; ctx->macAddr[2] = 0x4C;
    ctx->macAddr[3] = 0x88; ctx->macAddr[4] = 0x22; ctx->macAddr[5] = 0xB8;

    /* Switch eFuse bank 0 and disable 2.5V LDO before reading */
    rtw_write32_mask(ctx, REG_LDO_EFUSE_CTRL, BIT_MASK_EFUSE_BANK_SEL, 0);
    rtw_write8_clr(ctx, REG_LDO_EFUSE_CTRL + 3, BIT_LDO25_EN);

    BYTE phyMap[1024];
    BYTE logMap[768];
    memset(phyMap, 0xFF, sizeof(phyMap));
    memset(logMap, 0xFF, sizeof(logMap));

    DWORD ctl = rtw_usb_read32(ctx, REG_EFUSE_CTRL);
    for (DWORD addr = 0; addr < 512; addr++) {
        ctl &= ~(BIT_MASK_EF_DATA | BITS_EF_ADDR);
        ctl |= ((addr & BIT_MASK_EF_ADDR) << BIT_SHIFT_EF_ADDR);
        rtw_usb_write32(ctx, REG_EFUSE_CTRL, ctl & (~BIT_EF_FLAG));

        int ok = 0;
        for (int t = 0; t < 50; t++) {
            ctl = rtw_usb_read32(ctx, REG_EFUSE_CTRL);
            if (ctl & BIT_EF_FLAG) { ok = 1; break; }
            udelay_approx(50);
        }
        if (!ok) {
            drv_log(ctx, "[EFUSE] Read timeout; using safe defaults.");
            return;
        }
        phyMap[addr] = (BYTE)(ctl & BIT_MASK_EF_DATA);
        /* Early exit on unwritten flash block after headers */
        if (addr > 4 && phyMap[addr] == 0xFF && phyMap[addr - 1] == 0xFF &&
            phyMap[addr - 2] == 0xFF && phyMap[addr - 3] == 0xFF)
            break;
    }

    /* Decode logical map */
    DWORD phyIdx = 0;
    while (phyIdx < 510) {
        BYTE h1 = phyMap[phyIdx];
        BYTE h2 = phyMap[phyIdx + 1];
        if (h1 == 0xFF || (((h1 & 0x1F) == 0x0F) && h2 == 0xFF)) break;
        BYTE blkIdx, wordEn;
        if ((h1 & 0x1F) == 0x0F) {
            blkIdx = (BYTE)(((h2 & 0xF0) >> 1) | ((h1 >> 5) & 0x07));
            wordEn = (BYTE)(h2 & 0x0F);
            phyIdx += 2;
        } else {
            blkIdx = (BYTE)((h1 & 0xF0) >> 4);
            wordEn = (BYTE)(h1 & 0x0F);
            phyIdx += 1;
        }
        for (int i = 0; i < 4; i++) {
            if ((wordEn & (1U << i)) != 0) continue;
            DWORD logIdx = (DWORD)((blkIdx << 3) + (i << 1));
            if (phyIdx + 1 >= 512 || logIdx + 1 >= 768) break;
            logMap[logIdx]     = phyMap[phyIdx];
            logMap[logIdx + 1] = phyMap[phyIdx + 1];
            phyIdx += 2;
        }
    }

    /* Verify USB MAC offset 0x107..0x10C from struct rtw8822b_efuse (rtw8822b.h) */
    int nonZero = 0, nonFF = 0;
    for (int i = 0; i < 6; i++) {
        BYTE b = logMap[0x107 + i];
        if (b != 0x00) nonZero = 1;
        if (b != 0xFF) nonFF = 1;
    }
    if (nonZero && nonFF && !(logMap[0x107] & 0x01)) {
        memcpy(ctx->macAddr, &logMap[0x107], 6);
    }
    if (logMap[0xB9] != 0xFF) ctx->xtalK = logMap[0xB9];
    if (logMap[0xCA] != 0xFF && logMap[0xCA] <= 5) ctx->rfeOption = logMap[0xCA];

    char msg[128];
    snprintf(msg, sizeof(msg), "[EFUSE] MAC=%02X:%02X:%02X:%02X:%02X:%02X | XTAL=0x%02X | RFE=%d | Cut=%c",
             ctx->macAddr[0], ctx->macAddr[1], ctx->macAddr[2],
             ctx->macAddr[3], ctx->macAddr[4], ctx->macAddr[5],
             ctx->xtalK, (int)ctx->rfeOption, (char)('A' + ctx->cutVersion));
    drv_log(ctx, msg);
}

/* ============================================================================
 * TX Descriptor & Bulk OUT Submission
 * ============================================================================ */
static void fill_tx_desc_checksum(BYTE* desc)
{
    WORD* w = (WORD*)desc;
    WORD* w7 = (WORD*)(desc + 28);
    w7[0] = 0;
    WORD sum = 0;
    for (int i = 0; i < 16; i++) sum ^= w[i];
    w7[0] = sum;
}

static int bulk_out_write(RTW_USB_CTX* ctx, BYTE qsel, const BYTE* data, DWORD totalLen, int timeoutMs)
{
    int epIdx = (qsel < 20) ? ctx->qselToEp[qsel] : 0;
    if (epIdx < 0 || epIdx >= ctx->numBulkOut) epIdx = 0;
    BYTE ep = ctx->bulkOutEp[epIdx];

    JG_USB_BULK_REQ req;
    req.devIndex  = ctx->usbDevIdx;
    req.epAddr    = ep;
    req.isIn      = 0;
    req.timeoutMs = (WORD)timeoutMs;
    req.length    = totalLen;
    req.buffer    = (void*)data;
    return JG_UsbBulkTransfer(&req);
}

static int send_rsvd_page_pkt(RTW_USB_CTX* ctx, WORD pgAddr, const BYTE* payload, DWORD size)
{
    DWORD sendSize = size;
    /* Linux mac.c send_firmware_pkt(): avoid 512B USB ZLP by +1 before building TX_DESC */
    if (((sendSize + RTW_TX_DESC_SIZE) & 511U) == 0)
        sendSize += 1U;

    BYTE* pkt = (BYTE*)malloc(RTW_TX_DESC_SIZE + sendSize);
    if (!pkt) return -1;
    memset(pkt, 0, RTW_TX_DESC_SIZE + sendSize);
    memcpy(pkt + RTW_TX_DESC_SIZE, payload, size);

    DWORD w0 = (sendSize & 0xFFFFU) | ((DWORD)RTW_TX_DESC_SIZE << 16) | BIT(26) /* LS */;
    DWORD w1 = ((DWORD)TX_DESC_QSEL_BEACON << 8);
    DWORD* d32 = (DWORD*)pkt;
    d32[0] = w0;
    d32[1] = w1;
    fill_tx_desc_checksum(pkt);

    /* Linux fw.c rtw_fw_write_data_rsvd_page(): arm BCN_VALID_V1 + ENSWBCN, send, wait, restore */
    BYTE bckBcn = rtw_usb_read8(ctx, REG_BCN_CTRL);
    rtw_usb_write16(ctx, REG_FIFOPAGE_CTRL_2,
                    (WORD)((pgAddr & BIT_MASK_BCN_HEAD_1_V1) | BIT_BCN_VALID_V1));
    BYTE bckCr1 = rtw_usb_read8(ctx, REG_CR + 1);
    rtw_usb_write8(ctx, REG_CR + 1, (BYTE)(bckCr1 | (BYTE)(BIT_ENSWBCN >> 8)));
    rtw_usb_write8(ctx, REG_BCN_CTRL, (BYTE)((bckBcn & (~BIT_EN_BCN_FUNCTION)) | BIT_DIS_TSF_UDT));

    int r = bulk_out_write(ctx, TX_DESC_QSEL_BEACON, pkt, RTW_TX_DESC_SIZE + sendSize, 3000);
    free(pkt);

    int err = 0;
    if (r <= 0) {
        char msg[96];
        snprintf(msg, sizeof(msg), "[FW] Bulk OUT rsvd_page failed (len=%u rc=%d)",
                 (unsigned)(RTW_TX_DESC_SIZE + sendSize), r);
        drv_log(ctx, msg);
        err = -1;
    } else if (!check_hw_ready16_poll(ctx, REG_FIFOPAGE_CTRL_2,
                                      (WORD)BIT_BCN_VALID_V1, (WORD)BIT_BCN_VALID_V1, 500)) {
        char msg[128];
        snprintf(msg, sizeof(msg), "[FW] Beacon valid timeout (fp2=0x%04X cr=0x%04X tx=0x%X)",
                 (unsigned)rtw_usb_read16(ctx, REG_FIFOPAGE_CTRL_2),
                 (unsigned)rtw_usb_read16(ctx, REG_CR),
                 (unsigned)rtw_usb_read32(ctx, REG_TXDMA_STATUS));
        drv_log(ctx, msg);
        err = -1;
    }

    rtw_usb_write16(ctx, REG_FIFOPAGE_CTRL_2,
                    (WORD)((pgAddr & BIT_MASK_BCN_HEAD_1_V1) | BIT_BCN_VALID_V1));
    rtw_usb_write8(ctx, REG_BCN_CTRL, bckBcn);
    rtw_usb_write8(ctx, REG_CR + 1, bckCr1);
    return err;
}

/* ============================================================================
 * Firmware Download (rtw8822b_fw.bin -> IDDMA -> 3081 MCU ready)
 * ============================================================================ */
static int iddma_transfer(RTW_USB_CTX* ctx, DWORD src, DWORD dst, DWORD len, int first)
{
    if (!check_hw_ready32_poll(ctx, REG_DDMA_CH0CTRL, BIT_DDMACH0_OWN, 0, 1000)) {
        char msg[96];
        snprintf(msg, sizeof(msg), "[FW] IDDMA pre-busy (dst=0x%X ctrl=0x%X)",
                 (unsigned)dst, (unsigned)rtw_usb_read32(ctx, REG_DDMA_CH0CTRL));
        drv_log(ctx, msg);
        return -1;
    }
    DWORD ctrl = BIT_DDMACH0_CHKSUM_EN | BIT_DDMACH0_OWN | (len & 0x3FFFFU);
    if (!first) ctrl |= BIT_DDMACH0_CHKSUM_CONT;
    rtw_usb_write32(ctx, REG_DDMA_CH0SA, src);
    rtw_usb_write32(ctx, REG_DDMA_CH0DA, dst);
    rtw_usb_write32(ctx, REG_DDMA_CH0CTRL, ctrl);
    if (!check_hw_ready32_poll(ctx, REG_DDMA_CH0CTRL, BIT_DDMACH0_OWN, 0, 2000)) {
        char msg[96];
        snprintf(msg, sizeof(msg), "[FW] IDDMA timeout (dst=0x%X len=%u ctrl=0x%X)",
                 (unsigned)dst, (unsigned)len, (unsigned)rtw_usb_read32(ctx, REG_DDMA_CH0CTRL));
        drv_log(ctx, msg);
        return -1;
    }
    return 0;
}

static int download_fw_segment(RTW_USB_CTX* ctx, const char* segName, const BYTE* data, DWORD dst, DWORD size)
{
    DWORD val = rtw_usb_read32(ctx, REG_DDMA_CH0CTRL);
    val |= BIT_DDMACH0_RESET_CHKSUM_STS;
    rtw_usb_write32(ctx, REG_DDMA_CH0CTRL, val);

    DWORD offset = 0;
    int first = 1;
    while (offset < size) {
        DWORD chunk = size - offset;
        if (chunk > 0x1000U) chunk = 0x1000U;
        if (send_rsvd_page_pkt(ctx, 0, data + offset, chunk) < 0) return -1;
        if (iddma_transfer(ctx, OCPBASE_TXBUF_88XX + RTW_TX_DESC_SIZE, dst + offset, chunk, first) < 0)
            return -1;
        first = 0;
        offset += chunk;
    }

    BYTE fwCtrl = rtw_usb_read8(ctx, REG_MCUFW_CTRL);
    DWORD ddmaCtrl = rtw_usb_read32(ctx, REG_DDMA_CH0CTRL);
    if (ddmaCtrl & BIT_DDMACH0_CHKSUM_STS) {
        if (dst < OCPBASE_DMEM_88XX) {
            fwCtrl = (BYTE)((fwCtrl | BIT_IMEM_DW_OK) & (~BIT_IMEM_CHKSUM_OK));
        } else {
            fwCtrl = (BYTE)((fwCtrl | BIT_DMEM_DW_OK) & (~BIT_DMEM_CHKSUM_OK));
        }
        rtw_usb_write8(ctx, REG_MCUFW_CTRL, fwCtrl);
        char msg[128];
        snprintf(msg, sizeof(msg), "[FW] %s IDDMA checksum verification failed! (ddma=0x%08X fw=0x%02X)",
                 segName ? segName : "SEG", (unsigned)ddmaCtrl, (unsigned)fwCtrl);
        drv_log(ctx, msg);
        return -1;
    }
    if (dst < OCPBASE_DMEM_88XX)
        fwCtrl |= (BYTE)(BIT_IMEM_DW_OK | BIT_IMEM_CHKSUM_OK);
    else
        fwCtrl |= (BYTE)(BIT_DMEM_DW_OK | BIT_DMEM_CHKSUM_OK);
    rtw_usb_write8(ctx, REG_MCUFW_CTRL, fwCtrl);
    return 0;
}

static DWORD rd_le32(const BYTE* p)
{
    return (DWORD)p[0] | ((DWORD)p[1] << 8) | ((DWORD)p[2] << 16) | ((DWORD)p[3] << 24);
}
static WORD rd_le16(const BYTE* p)
{
    return (WORD)p[0] | ((WORD)p[1] << 8);
}

static int download_firmware(RTW_USB_CTX* ctx, const BYTE* fwData, DWORD fwSize)
{
    if (!fwData || fwSize < FW_HDR_SIZE + 16) return -1;

    DWORD dmemAddr = rd_le32(fwData + 0x20) & (~BIT(31));
    DWORD dmemSize = rd_le32(fwData + 0x24) + FW_HDR_CHKSUM_SIZE;
    DWORD imemSize = rd_le32(fwData + 0x30) + FW_HDR_CHKSUM_SIZE;
    DWORD ememRaw  = (fwData[0x18] & BIT(4)) ? rd_le32(fwData + 0x34) : 0;
    DWORD ememSize = ememRaw ? (ememRaw + FW_HDR_CHKSUM_SIZE) : 0;
    DWORD ememAddr = rd_le32(fwData + 0x38) & (~BIT(31));
    DWORD imemAddr = rd_le32(fwData + 0x3C) & (~BIT(31));
    ctx->fwVersion = rd_le16(fwData + 0x04);
    ctx->fwSubVer  = fwData[0x06];

    if (FW_HDR_SIZE + dmemSize + imemSize + ememSize != fwSize) {
        char emsg[128];
        snprintf(emsg, sizeof(emsg), "[FW] Size mismatch: hdr+segs=%u (d=%u i=%u e=%u) != file=%u",
                 (unsigned)(FW_HDR_SIZE + dmemSize + imemSize + ememSize),
                 (unsigned)dmemSize, (unsigned)imemSize, (unsigned)ememSize, (unsigned)fwSize);
        drv_log(ctx, emsg);
        return -1;
    }

    char msg[128];
    snprintf(msg, sizeof(msg), "[FW] Downloading rtw8822b_fw v%u.%u (DMEM=%uB, IMEM=%uB, EMEM=%uB)...",
             (unsigned)ctx->fwVersion, (unsigned)ctx->fwSubVer,
             (unsigned)dmemSize, (unsigned)imemSize, (unsigned)ememSize);
    drv_log(ctx, msg);

    /* Backup ltecoex 0x38 if ready */
    DWORD lteBckp = ltecoex_read(ctx, 0x38);

    /* wlan_cpu_enable(false) */
    rtw_write8_clr(ctx, REG_SYS_FUNC_EN + 1, BIT_FEN_CPUEN);
    rtw_write8_clr(ctx, REG_RSV_CTRL + 1, BIT_WLMCU_IOIF);

    /* Backup & setup queue for FW upload */
    BYTE  bckPqMap = rtw_usb_read8(ctx, REG_TXDMA_PQ_MAP + 1);
    BYTE  bckCr    = rtw_usb_read8(ctx, REG_CR);
    WORD  bckFifo1 = rtw_usb_read16(ctx, REG_FIFOPAGE_INFO_1);
    DWORD bckRqpn2 = rtw_usb_read32(ctx, REG_RQPN_CTRL_2);
    BYTE  bckBcn   = rtw_usb_read8(ctx, REG_BCN_CTRL);

    rtw_usb_write8(ctx, REG_TXDMA_PQ_MAP + 1, (BYTE)(RTW_DMA_MAPPING_HIGH << 6));
    rtw_usb_write8(ctx, REG_CR, (BYTE)(BIT_HCI_TXDMA_EN | BIT_TXDMA_EN));
    rtw_usb_write32(ctx, REG_H2CQ_CSR, BIT_H2CQ_FULL);
    rtw_usb_write16(ctx, REG_FIFOPAGE_INFO_1, 0x200);
    rtw_usb_write32(ctx, REG_RQPN_CTRL_2, bckRqpn2 | BIT_LD_RQPN);
    rtw_usb_write8(ctx, REG_BCN_CTRL, (BYTE)((bckBcn & (~BIT_EN_BCN_FUNCTION)) | BIT_DIS_TSF_UDT));

    /* Reset platform */
    rtw_write8_clr(ctx, REG_CPU_DMEM_CON + 2, (BYTE)(BIT_WL_PLATFORM_RST >> 16));
    rtw_write8_clr(ctx, REG_SYS_CLK_CTRL + 1, (BYTE)(BIT_CPU_CLK_EN >> 8));
    rtw_write8_set(ctx, REG_CPU_DMEM_CON + 2, (BYTE)(BIT_WL_PLATFORM_RST >> 16));
    rtw_write8_set(ctx, REG_SYS_CLK_CTRL + 1, (BYTE)(BIT_CPU_CLK_EN >> 8));

    WORD fwCtl = (WORD)((rtw_usb_read16(ctx, REG_MCUFW_CTRL) & 0x3800) | BIT_MCUFWDL_EN);
    rtw_usb_write16(ctx, REG_MCUFW_CTRL, fwCtl);

    int err = 0;
    const BYTE* cur = fwData + FW_HDR_SIZE;
    if (download_fw_segment(ctx, "DMEM", cur, dmemAddr, dmemSize) < 0) err = -1;
    if (!err) {
        cur += dmemSize;
        if (download_fw_segment(ctx, "IMEM", cur, imemAddr, imemSize) < 0) err = -1;
    }
    if (!err && ememSize) {
        cur += imemSize;
        if (download_fw_segment(ctx, "EMEM", cur, ememAddr, ememSize) < 0) err = -1;
    }

    /* Restore regs */
    rtw_usb_write8(ctx, REG_TXDMA_PQ_MAP + 1, bckPqMap);
    rtw_usb_write8(ctx, REG_CR, bckCr);
    rtw_usb_write32(ctx, REG_H2CQ_CSR, BIT_H2CQ_FULL);
    rtw_usb_write16(ctx, REG_FIFOPAGE_INFO_1, bckFifo1);
    rtw_usb_write32(ctx, REG_RQPN_CTRL_2, bckRqpn2 | BIT_LD_RQPN);
    rtw_usb_write8(ctx, REG_BCN_CTRL, bckBcn);

    if (err < 0) {
        rtw_write8_clr(ctx, REG_MCUFW_CTRL, BIT_MCUFWDL_EN);
        rtw_write8_set(ctx, REG_SYS_FUNC_EN + 1, BIT_FEN_CPUEN);
        return -1;
    }

    /* end flow + enable CPU */
    rtw_usb_write32(ctx, REG_TXDMA_STATUS, BTI_PAGE_OVF);
    fwCtl = rtw_usb_read16(ctx, REG_MCUFW_CTRL);
    if ((fwCtl & BIT_CHECK_SUM_OK) == BIT_CHECK_SUM_OK) {
        fwCtl = (WORD)((fwCtl | BIT_FW_DW_RDY) & (~BIT_MCUFWDL_EN));
        rtw_usb_write16(ctx, REG_MCUFW_CTRL, fwCtl);
    }

    rtw_write8_set(ctx, REG_RSV_CTRL + 1, BIT_WLMCU_IOIF);
    rtw_write8_set(ctx, REG_SYS_FUNC_EN + 1, BIT_FEN_CPUEN);

    /* Restore ltecoex */
    if (lteBckp != 0xFFFFFFFFU) ltecoex_write(ctx, 0x38, lteBckp);

    if (!check_hw_ready16_poll(ctx, REG_MCUFW_CTRL, (WORD)FW_READY_MASK, (WORD)FW_READY, 250)) {
        snprintf(msg, sizeof(msg), "[FW] Wait FW_READY timeout (0x%04X)",
                 (unsigned)rtw_usb_read16(ctx, REG_MCUFW_CTRL));
        drv_log(ctx, msg);
        return -1;
    }

    ctx->fwReady = 1;
    drv_log(ctx, "[FW] RTL8822B 3081 MCU firmware booted and validated!");
    return 0;
}

/* ============================================================================
 * MAC & TRX Queue Configuration
 * ============================================================================ */
static int init_mac_trx(RTW_USB_CTX* ctx)
{
    int tblIdx = ctx->numBulkOut;
    if (tblIdx < 2) tblIdx = 2;
    if (tblIdx > 4) tblIdx = 4;

    const RTW_RQPN* rqpn = &k_rqpn_table_8822b[tblIdx];
    const RTW_PAGE_TABLE* pg = &k_page_table_8822b[tblIdx];

    WORD pqMap = (WORD)(
        ((rqpn->dma_map_hi & 3) << 14) |
        ((rqpn->dma_map_mg & 3) << 12) |
        ((rqpn->dma_map_bk & 3) << 10) |
        ((rqpn->dma_map_be & 3) << 8)  |
        ((rqpn->dma_map_vi & 3) << 6)  |
        ((rqpn->dma_map_vo & 3) << 4));
    rtw_usb_write16(ctx, REG_TXDMA_PQ_MAP, pqMap);
    rtw_usb_write8(ctx, REG_CR, 0);
    rtw_usb_write8(ctx, REG_CR, (BYTE)MAC_TRX_ENABLE);
    rtw_usb_write32(ctx, REG_H2CQ_CSR, BIT_H2CQ_FULL);
    rtw_write8_set(ctx, REG_TXDMA_PQ_MAP, BIT_RXDMA_ARBBW_EN);

    /* TX/RX FIFO Info: txff=262144, page=128 -> 2048 pages */
    WORD txffPg = 2048;
    WORD rsvdPg = 8 + 24 + 8 + 8 + 0 + 4; /* 52 */
    WORD acqPg  = txffPg - rsvdPg;        /* 1996 */
    WORD rsvdBoundary = txffPg - rsvdPg;
    WORD pubqNum = (WORD)(acqPg - pg->hq_num - pg->lq_num - pg->nq_num - pg->exq_num - pg->gapq_num);

    WORD curPg = txffPg;
    curPg -= 4;
    curPg -= 8; WORD h2cqAddr = curPg;
    (void)curPg;

    rtw_usb_write16(ctx, REG_FIFOPAGE_INFO_1, pg->hq_num);
    rtw_usb_write16(ctx, REG_FIFOPAGE_INFO_2, pg->lq_num);
    rtw_usb_write16(ctx, REG_FIFOPAGE_INFO_3, pg->nq_num);
    rtw_usb_write16(ctx, REG_FIFOPAGE_INFO_4, pg->exq_num);
    rtw_usb_write16(ctx, REG_FIFOPAGE_INFO_5, pubqNum);
    rtw_write32_set(ctx, REG_RQPN_CTRL_2, BIT_LD_RQPN);

    rtw_usb_write16(ctx, REG_FIFOPAGE_CTRL_2, rsvdBoundary);
    rtw_write8_set(ctx, REG_FWHW_TXQ_CTRL + 2, (BYTE)(BIT_EN_WR_FREE_TAIL >> 16));
    rtw_usb_write16(ctx, REG_BCNQ_BDNY_V1, rsvdBoundary);
    rtw_usb_write16(ctx, REG_FIFOPAGE_CTRL_2 + 2, rsvdBoundary);
    rtw_usb_write16(ctx, REG_BCNQ1_BDNY_V1, rsvdBoundary);
    rtw_usb_write32(ctx, REG_RXFF_BNDY, 24576 - 256 - 1);

    rtw_write8_mask(ctx, REG_AUTO_LLT_V1, BIT_MASK_BLK_DESC_NUM, 3);
    rtw_usb_write8(ctx, REG_AUTO_LLT_V1 + 3, 3);
    rtw_write8_set(ctx, REG_TXDMA_OFFSET_CHK + 1, BIT(1));
    rtw_write8_set(ctx, REG_AUTO_LLT_V1, BIT_AUTO_INIT_LLT_V1);
    if (!check_hw_ready8_poll(ctx, REG_AUTO_LLT_V1, BIT_AUTO_INIT_LLT_V1, 0, 200, NULL))
        return -1;
    rtw_usb_write8(ctx, REG_CR + 3, 0);

    /* init_h2c */
    DWORD h2cqStart = (DWORD)h2cqAddr * 128U;
    DWORD h2cqSize  = 8U * 128U;
    rtw_write32_mask(ctx, REG_H2C_HEAD,      0x0003FFFFU, h2cqStart);
    rtw_write32_mask(ctx, REG_H2C_READ_ADDR, 0x0003FFFFU, h2cqStart);
    rtw_write32_mask(ctx, REG_H2C_TAIL,      0x0003FFFFU, h2cqStart + h2cqSize);
    rtw_write8_mask(ctx, REG_H2C_INFO, 0x03, 0x01);
    rtw_write8_mask(ctx, REG_H2C_INFO, 0x04, 0x01);
    rtw_write8_mask(ctx, REG_TXDMA_OFFSET_CHK + 1, 0x80, 0x01);

    /* rtw8822b_mac_init */
    rtw_write8_clr(ctx, REG_SW_AMPDU_BURST_MODE_CTRL, BIT_PRE_TX_CMD);
    rtw_usb_write8(ctx, REG_AMPDU_MAX_TIME_V1, 0x70);
    rtw_write8_set(ctx, REG_TX_HANG_CTRL, BIT_EN_EOF_V1);
    rtw_usb_write32(ctx, REG_PROT_MODE_CTRL, 0x202008FFU);
    rtw_usb_write16(ctx, REG_BAR_MODE_CTRL + 2, 0x0801);
    rtw_usb_write8(ctx, REG_FAST_EDCA_VOVI_SETTING, 0x06);
    rtw_usb_write8(ctx, REG_FAST_EDCA_VOVI_SETTING + 2, 0x06);
    rtw_usb_write8(ctx, REG_FAST_EDCA_BEBK_SETTING, 0x06);
    rtw_usb_write8(ctx, REG_FAST_EDCA_BEBK_SETTING + 2, 0x06);

    rtw_write8_clr(ctx, REG_TIMER0_SRC_SEL, BIT_TSFT_SEL_TIMER0);
    rtw_usb_write16(ctx, REG_TXPAUSE, 0x0000);
    rtw_usb_write8(ctx, REG_SLOT, 0x09);
    rtw_usb_write8(ctx, REG_PIFS, 0x19);
    rtw_usb_write32(ctx, REG_SIFS, 0x10100E0AU);
    rtw_usb_write16(ctx, REG_EDCA_VO_PARAM + 2, 0x0186);
    rtw_usb_write16(ctx, REG_EDCA_VI_PARAM + 2, 0x03BC);
    rtw_usb_write32(ctx, REG_RD_NAV_NXT, (0x1B << 16) | 0x05);
    rtw_usb_write16(ctx, REG_RXTSF_OFFSET_CCK, (0x30 << 8) | 0x30);

    rtw_write8_set(ctx, REG_BCN_CTRL, BIT_EN_BCN_FUNCTION);
    rtw_usb_write32(ctx, REG_TBTT_PROHIBIT, (0x64 << 8) | 0x04);
    rtw_usb_write8(ctx, REG_DRVERLYINT, 0x04);
    rtw_usb_write8(ctx, REG_BCNDMATIM, 0x02);
    rtw_write8_clr(ctx, REG_TX_PTCL_CTRL + 1, (BYTE)(BIT_SIFS_BK_EN >> 8));

    rtw_usb_write16(ctx, REG_RXFLTMAP0, 0xFFFF);
    rtw_usb_write16(ctx, REG_RXFLTMAP1, 0x0FFF);
    rtw_usb_write16(ctx, REG_RXFLTMAP2, 0xFFFF);
    rtw_usb_write32(ctx, REG_RCR, WLAN_RCR_SCAN_CFG);
    rtw_usb_write8(ctx, REG_RX_PKT_LIMIT, (BYTE)(12288 >> 9));
    rtw_usb_write8(ctx, REG_TCR + 2, 0x30);
    rtw_usb_write8(ctx, REG_TCR + 1, 0x30);
    rtw_usb_write32(ctx, REG_WMAC_OPTION_FUNCTION + 8, 0xB0810041U);
    rtw_usb_write8(ctx, REG_WMAC_OPTION_FUNCTION + 4, 0x98);
    rtw_write8_set(ctx, REG_SND_PTCL_CTRL, BIT_DIS_CHK_VHTSIGB_CRC);

    /* Bypass HW crypto keys in Stage-2 so software AES-CCMP handles M1-M4 & data cleanly */
    rtw_usb_write16(ctx, REG_SECCFG0, 0x0000);

    /* drv_info_cfg */
    rtw_usb_write8(ctx, REG_RX_DRVINFO_SZ, RTW_PHY_STATUS_SZ);
    BYTE trxff = (BYTE)((rtw_usb_read8(ctx, REG_TRXFF_BNDY + 1) & 0xF0) | 0x0F);
    rtw_usb_write8(ctx, REG_TRXFF_BNDY + 1, trxff);
    rtw_write32_set(ctx, REG_RCR, BIT_APP_PHYSTS);
    rtw_write32_clr(ctx, REG_WMAC_OPTION_FUNCTION + 4, BIT(8) | BIT(9));

    /* USB burst & immediate RX (disable multi-frame aggregation delay) */
    BYTE burst = (ctx->usbSpeed == 4) ? BIT_DMA_BURST_SIZE_1024 :
                 (ctx->usbSpeed == 3) ? BIT_DMA_BURST_SIZE_512 : BIT_DMA_BURST_SIZE_64;
    BYTE rxdma = (BYTE)(BIT_DMA_BURST_CNT | BIT_DMA_MODE);
    rxdma = (BYTE)((rxdma & (~BIT_DMA_BURST_SIZE)) | ((burst << ctz32(BIT_DMA_BURST_SIZE)) & BIT_DMA_BURST_SIZE));
    rtw_usb_write8(ctx, REG_RXDMA_MODE, rxdma);
    rtw_write16_set(ctx, REG_TXDMA_OFFSET_CHK, BIT_DROP_DATA_EN);

    /* USB RX aggregation: hand over at 5 pages or after 8 * 32us. The caller's buffer has to hold
     * more than the 24KB receive memory of the adapter. */
    rtw_write8_set(ctx, REG_TXDMA_PQ_MAP, BIT_RXDMA_AGG_EN);
    rtw_write8_clr(ctx, REG_RXDMA_AGG_PG_TH + 3, BIT(7));
    rtw_usb_write16(ctx, REG_RXDMA_AGG_PG_TH, 0x0805);

    return 0;
}

/* ============================================================================
 * PHY Conditional Table Loader & Radio/BB Setup
 * ============================================================================ */
static int check_phy_cond(RTW_USB_CTX* ctx, DWORD cond)
{
    BYTE rfe  = (BYTE)(cond & 0xFFU);
    BYTE intf = (BYTE)((cond >> 8) & 0x0FU);
    BYTE pkg  = (BYTE)((cond >> 12) & 0x0FU);
    BYTE cut  = (BYTE)((cond >> 24) & 0x0FU);

    BYTE drvCut = ctx->cutVersion ? ctx->cutVersion : 15;
    BYTE drvPkg = 15;

    if (cut && cut != drvCut) return 0;
    if (pkg && pkg != drvPkg) return 0;
    if (intf && intf != INTF_USB) return 0;
    if (rfe != ctx->rfeOption) return 0;
    return 1;
}

static void parse_phy_table(RTW_USB_CTX* ctx, const DWORD* tbl, DWORD numU32, int mode, int rfPath)
{
    DWORD numPairs = numU32 / 2;
    DWORD posCond = 0;
    int isMatched = 1, isSkipped = 0;

    for (DWORD i = 0; i < numPairs; i++) {
        DWORD w0 = tbl[i * 2];
        DWORD w1 = tbl[i * 2 + 1];
        DWORD pos    = (w0 >> 31) & 1U;
        DWORD neg    = (w0 >> 30) & 1U;
        DWORD branch = (w0 >> 28) & 3U;

        if (pos) {
            if (branch == BRANCH_ENDIF) {
                isMatched = 1; isSkipped = 0;
            } else if (branch == BRANCH_ELSE) {
                isMatched = isSkipped ? 0 : 1;
            } else {
                posCond = w0;
            }
        } else if (neg) {
            if (!isSkipped) {
                if (check_phy_cond(ctx, posCond)) {
                    isMatched = 1; isSkipped = 1;
                } else {
                    isMatched = 0; isSkipped = 0;
                }
            } else {
                isMatched = 0;
            }
        } else if (isMatched) {
            if (mode == 0) { /* MAC */
                rtw_usb_write8(ctx, w0, (BYTE)(w1 & 0xFFU));
            } else if (mode == 1) { /* AGC */
                rtw_usb_write32(ctx, w0, w1);
            } else if (mode == 2) { /* BB */
                if (w0 == 0xFE) Sleep(50);
                else if (w0 == 0xFD) Sleep(5);
                else if (w0 == 0xFC) Sleep(1);
                else if (w0 == 0xFB || w0 == 0xFA || w0 == 0xF9) udelay_approx(5);
                else rtw_usb_write32(ctx, w0, w1);
            } else { /* RF */
                if (w0 == 0xFFE) Sleep(50);
                else if (w0 == 0xFE) udelay_approx(100);
                else rtw_write_rf_sipi(ctx, rfPath, w0, RFREG_MASK, w1);
            }
        }
    }
}

static void toggle_igi(RTW_USB_CTX* ctx)
{
    DWORD igi = rtw_read32_mask(ctx, REG_RXIGI_A, 0x7FU);
    rtw_write32_mask(ctx, REG_RXIGI_A, 0x7FU, igi - 2);
    rtw_write32_mask(ctx, REG_RXIGI_A, 0x7FU, igi);
    rtw_write32_mask(ctx, REG_RXIGI_B, 0x7FU, igi - 2);
    rtw_write32_mask(ctx, REG_RXIGI_B, 0x7FU, igi);
    rtw_write32_mask(ctx, REG_RXPSEL, MASKBYTE0, 0x0);
    rtw_write32_mask(ctx, REG_RXPSEL, MASKBYTE0, ctx->rxPath | (ctx->rxPath << 4));
}

static void set_channel_rfe(RTW_USB_CTX* ctx, BYTE ch)
{
    int is2g = (ch <= 14);
    int isEfem = (ctx->rfeOption == 2);
    if (isEfem) {
        if (is2g) {
            rtw_write32s_mask(ctx, REG_RFESEL0, 0xFFFFFFU, 0x705770U);
            rtw_write32s_mask(ctx, REG_RFESEL8, MASKBYTE1, 0x57);
            rtw_write32s_mask(ctx, REG_RFECTL, BIT(4), 0);
        } else {
            rtw_write32s_mask(ctx, REG_RFESEL0, 0xFFFFFFU, 0x177517U);
            rtw_write32s_mask(ctx, REG_RFESEL8, MASKBYTE1, 0x75);
            rtw_write32s_mask(ctx, REG_RFECTL, BIT(5), 0);
        }
    } else {
        if (is2g) {
            rtw_write32s_mask(ctx, REG_RFESEL0, 0xFFFFFFU, 0x745774U);
            rtw_write32s_mask(ctx, REG_RFESEL8, MASKBYTE1, 0x57);
        } else {
            rtw_write32s_mask(ctx, REG_RFESEL0, 0xFFFFFFU, 0x477547U);
            rtw_write32s_mask(ctx, REG_RFESEL8, MASKBYTE1, 0x75);
        }
    }
    rtw_write32s_mask(ctx, REG_RFEINV, BIT(11) | BIT(10) | 0x3F, 0x0);
    if (isEfem || is2g)
        rtw_write32s_mask(ctx, REG_TRSW, MASKLWORD, 0xA501);
    else
        rtw_write32s_mask(ctx, REG_TRSW, MASKLWORD, 0xA5A5);
}

static void init_phy_and_rf(RTW_USB_CTX* ctx)
{
    drv_log(ctx, "[PHY] Loading MAC / BB / AGC / RF-A / RF-B calibration tables...");

    rtw_write8_set(ctx, REG_SYS_FUNC_EN, (BYTE)(BIT_FEN_BB_RSTB | BIT_FEN_BB_GLB_RST));
    rtw_write8_set(ctx, REG_RF_CTRL, (BYTE)(BIT_RF_EN | BIT_RF_RSTB | BIT_RF_SDM_RSTB));
    rtw_write32_set(ctx, REG_WLRF1, BIT_WLRF1_BBRF_EN);
    rtw_write32_clr(ctx, REG_RXPSEL, BIT_RX_PSEL_RST);

    parse_phy_table(ctx, rtw8822b_mac,  sizeof(rtw8822b_mac)/4,  0, 0);
    parse_phy_table(ctx, rtw8822b_bb,   sizeof(rtw8822b_bb)/4,   2, 0);
    parse_phy_table(ctx, rtw8822b_agc,  sizeof(rtw8822b_agc)/4,  1, 0);
    parse_phy_table(ctx, rtw8822b_rf_a, sizeof(rtw8822b_rf_a)/4, 3, RF_PATH_A);
    parse_phy_table(ctx, rtw8822b_rf_b, sizeof(rtw8822b_rf_b)/4, 3, RF_PATH_B);

    BYTE xtal = (BYTE)(ctx->xtalK & 0x3F);
    rtw_write32_mask(ctx, 0x24, 0x7E000000U, xtal);
    rtw_write32_mask(ctx, 0x28, 0x7EU, xtal);
    rtw_write32_set(ctx, REG_RXPSEL, BIT_RX_PSEL_RST);

    /* config_trx_mode (2R, Path A TX for high compatibility on management/data) */
    rtw_write32_mask(ctx, REG_AGCTR_A, MASKLWORD, 0x3231);
    rtw_write32_mask(ctx, REG_AGCTR_B, MASKLWORD, 0x3231);
    rtw_write32_mask(ctx, REG_CDDTXP, BIT(19) | BIT(18), 0x3);
    rtw_write32_mask(ctx, REG_TXPSEL, BIT(29) | BIT(28), 0x1);
    rtw_write32_mask(ctx, REG_TXPSEL, BIT(30), 0x1);
    rtw_write32_mask(ctx, REG_CDDTXP, 0xFFF00000U, 0x001);
    rtw_write32_mask(ctx, REG_ADCINI, 0xF0000000U, 0x8);
    rtw_write32_mask(ctx, REG_TXPSEL1, 0xFFF0U, 0x01);
    rtw_write32_mask(ctx, REG_TXPSEL, MASKBYTE0, 0x11);
    rtw_write32_mask(ctx, REG_RXDESC, BIT(22), 0x0);
    rtw_write32_mask(ctx, REG_RXDESC, BIT(18), 0x0);
    rtw_write32_mask(ctx, REG_ADCINI, 0x0F000000U, 0x0);
    rtw_write32_mask(ctx, REG_RXPSEL, MASKBYTE0, 0x33);
    rtw_write32_mask(ctx, REG_ANTWT, BIT(16), 0x1);
    rtw_write32_mask(ctx, REG_HTSTFWT, BIT(28), 0x1);
    rtw_write32_mask(ctx, REG_MRC, BIT(23), 0x1);

    for (int i = 0; i < 60; i++) {
        rtw_write_rf_sipi(ctx, RF_PATH_A, RF_LUTWE, RFREG_MASK, 0x80000U);
        rtw_write_rf_sipi(ctx, RF_PATH_A, RF_LUTWA, RFREG_MASK, 0x00001U);
        udelay_approx(5);
        if (rtw_read_rf(ctx, RF_PATH_A, 0x33, RFREG_MASK) == 0x00001U) break;
    }
    rtw_write_rf_sipi(ctx, RF_PATH_A, RF_LUTWE, RFREG_MASK, 0x80000U);
    rtw_write_rf_sipi(ctx, RF_PATH_A, RF_LUTWA, RFREG_MASK, 0x00001U);
    rtw_write_rf_sipi(ctx, RF_PATH_A, RF_LUTWD1, RFREG_MASK, 0x00034U);
    rtw_write_rf_sipi(ctx, RF_PATH_A, RF_LUTWD0, RFREG_MASK, 0x4080CU);
    rtw_write_rf_sipi(ctx, RF_PATH_A, RF_LUTWE, RFREG_MASK, 0x00000U);

    /* rtw8822b_phy_rfe_init */
    rtw_write32_mask(ctx, 0x64, BIT(29) | BIT(28), 0x3);
    rtw_write32_mask(ctx, 0x4C, BIT(26) | BIT(25), 0x0);
    rtw_write32_mask(ctx, 0x40, BIT(2), 0x1);
    rtw_write32_mask(ctx, 0x1990, 0x3F, 0x30);
    rtw_write32_mask(ctx, 0x1990, BIT(11) | BIT(10), 0x3);
    rtw_write32_mask(ctx, 0x974, 0x3F, 0x3F);
    rtw_write32_mask(ctx, 0x974, BIT(11) | BIT(10), 0x3);

    toggle_igi(ctx);
    rtw8822b_set_channel(ctx, 1, 0, 1);
}

/* The chip shares its antenna and transmitter with a Bluetooth part, even where none is connected. After
 * power-on it is left to chance which side owns them: take both for Wi-Fi. Same values as the "Wi-Fi only"
 * start of the Linux driver (rtw_coex_power_on_setting, rtw_coex_init_hw_config). */
static void take_antenna(RTW_USB_CTX* ctx)
{
    char msg[140];
    DWORD grant = ltecoex_read(ctx, 0x38), led = rtw_usb_read32(ctx, REG_LED_CFG);
    DWORD sdio = rtw_usb_read32(ctx, REG_SYS_SDIO_CTRL);

    /* switch at the antenna: not wired through the Bluetooth side */
    rtw_usb_write8(ctx, 0x0974, 0xFF);
    rtw_write8_mask(ctx, 0x1990 + 1, 0x03, 0);
    rtw_write8_mask(ctx, 0x0CBE, BIT(3), 0);

    /* no mobile phone radio (LTE) next to it */
    grant &= ~BIT(7);
    ltecoex_write(ctx, 0x38, grant);
    ltecoex_write(ctx, 0xA0, (ltecoex_read(ctx, 0xA0) & 0xFFFF0000U) | 0xFFFFU);
    ltecoex_write(ctx, 0xA4, (ltecoex_read(ctx, 0xA4) & 0xFFFF0000U) | 0xFFFFU);

    /* debug outputs off the pins used for the grant */
    rtw_write8_clr(ctx, REG_PAD_CTRL1 + 2, BIT(4));
    rtw_write8_clr(ctx, REG_PAD_CTRL1 + 3, BIT(0));
    rtw_write8_clr(ctx, REG_GPIO_MUXCFG + 2, BIT(3));
    rtw_write8_clr(ctx, REG_PAD_CTRL1 + 1, BIT(7));
    rtw_write8_clr(ctx, REG_SYS_SDIO_CTRL + 3, BIT(3));

    /* arbiter */
    rtw_write8_mask(ctx, REG_BT_TDMA_TIME, 0x3F, 0x05);
    rtw_usb_write8(ctx, REG_BT_STAT_CTRL, 0x01);
    rtw_write32_set(ctx, REG_GPIO_MUXCFG, BIT(5) | BIT(9));
    rtw_write8_set(ctx, REG_QUEUE_CTRL, BIT(4));
    rtw_write8_clr(ctx, REG_QUEUE_CTRL, BIT(5));
    rtw_write16_set(ctx, REG_BT_COEX_V2, BIT(12));
    rtw_write8_set(ctx, REG_BT_COEX_TABLE_H, BIT(3) | BIT(4));
    rtw_write8_set(ctx, REG_BT_COEX_TABLE_H + 3, BIT(3));
    rtw_usb_write32(ctx, REG_BT_COEX_TABLE0, 0x55555555U);
    rtw_usb_write32(ctx, REG_BT_COEX_TABLE1, 0x55555555U);
    rtw_usb_write32(ctx, REG_BT_COEX_BRK_TABLE, 0xF0FFFFFFU);

    /* grant for Bluetooth: fixed to no (1), for Wi-Fi: fixed to yes (3), and Wi-Fi owns these settings */
    grant = (grant & ~0xFF00U) | (1U << 14) | (1U << 10) | (3U << 12) | (3U << 8);
    ltecoex_write(ctx, 0x38, grant);
    rtw_write8_set(ctx, REG_SYS_SDIO_CTRL + 3, BIT(2));

    /* the antenna switch follows the Wi-Fi radio; set_channel picks the band in 0xCBD */
    rtw_write8_clr(ctx, REG_LED_CFG + 2, BIT(7));
    rtw_write8_set(ctx, REG_LED_CFG + 3, BIT(0));
    rtw_usb_write8(ctx, REG_RFESEL8, 0x77);
    rtw_write8_mask(ctx, REG_RFEINV + 1, 0x03, 0x02);
    rtw_usb_write16(ctx, REG_WIFI_BT_INFO, 0x8003);

    /* wait for a free channel only above a real signal level, not above a random one */
    rtw_write32_mask(ctx, 0x08A4, MASKLWORD, (40U << 8) | 48U);
    rtw_write32_clr(ctx, REG_TX_PTCL_CTRL, BIT(15));
    rtw_write32_set(ctx, REG_RD_CTRL, BIT(11));
    rtw_write32_mask(ctx, 0x0944, BIT(29) | BIT(28), 1);
    rtw_write32_mask(ctx, 0x08A0, 0x03, 0);
    rtw_write32_set(ctx, 0x08DC, BIT(5));

    snprintf(msg, sizeof(msg), "[RF] Antenna taken for Wi-Fi: grant 0x%08X, before: led=0x%08X sdio=0x%08X",
             (unsigned)ltecoex_read(ctx, 0x38), (unsigned)led, (unsigned)sdio);
    drv_log(ctx, msg);
}

/* What the adapter did with the frames, for the log after a failed connection */
void rtw8822b_log_state(RTW_USB_CTX* ctx)
{
    char msg[140];
    if (!ctx || ctx->builtIn || !ctx->hwReady) return;
    snprintf(msg, sizeof(msg), "[DIAG] sent: received by the other side=%u, no answer=%u; pages=%08X %08X %08X %08X dma=%08X",
             (unsigned)ctx->txAcked, (unsigned)ctx->txLost,
             (unsigned)rtw_usb_read32(ctx, REG_FIFOPAGE_INFO_1), (unsigned)rtw_usb_read32(ctx, REG_FIFOPAGE_INFO_2),
             (unsigned)rtw_usb_read32(ctx, REG_FIFOPAGE_INFO_3), (unsigned)rtw_usb_read32(ctx, REG_FIFOPAGE_INFO_5),
             (unsigned)rtw_usb_read32(ctx, REG_TXDMA_STATUS));
    drv_log(ctx, msg);
    snprintf(msg, sizeof(msg), "[DIAG] grant=%08X led=%08X sdio=%08X rfe=%08X %08X pause=%08X cr=%08X igi=%02X",
             (unsigned)ltecoex_read(ctx, 0x38), (unsigned)rtw_usb_read32(ctx, REG_LED_CFG),
             (unsigned)rtw_usb_read32(ctx, REG_SYS_SDIO_CTRL), (unsigned)rtw_usb_read32(ctx, REG_RFESEL8),
             (unsigned)rtw_usb_read32(ctx, REG_RFEINV), (unsigned)rtw_usb_read32(ctx, REG_TX_PTCL_CTRL),
             (unsigned)rtw_usb_read32(ctx, REG_CR), (unsigned)rtw_read32_mask(ctx, REG_RXIGI_A, 0x7FU));
    drv_log(ctx, msg);
}

/* ============================================================================
 * Public API
 * ============================================================================ */
static int map_qsel_ep(BYTE dmaMap, int maxEp)
{
    if (maxEp >= 4) {
        if (dmaMap == RTW_DMA_MAPPING_HIGH)   return 0;
        if (dmaMap == RTW_DMA_MAPPING_NORMAL) return 1;
        if (dmaMap == RTW_DMA_MAPPING_LOW)    return 2;
        return 3;
    } else if (maxEp == 3) {
        if (dmaMap == RTW_DMA_MAPPING_HIGH)   return 0;
        if (dmaMap == RTW_DMA_MAPPING_NORMAL) return 1;
        return 2;
    } else if (maxEp == 2) {
        return (dmaMap == RTW_DMA_MAPPING_HIGH) ? 0 : 1;
    }
    return 0;
}

/* Built-in card: see jgwlan.h */
static int wlan_control(RTW_USB_CTX* ctx, DWORD code)
{
    ctx->link.code = code;
    return JG_WlanControl(ctx->usbDevIdx, &ctx->link);
}

static BYTE* s_fw;
static DWORD s_fwSize;

int rtw8822b_init_stage2(RTW_USB_CTX* ctx, const BYTE* fwData, DWORD fwSize,
                         rtw_log_cb logFn, void* logUser)
{
    if (!ctx) return -1;
    ctx->logFn   = logFn;
    ctx->logUser = logUser;
    ctx->rfType  = 2;
    ctx->txPath  = BB_PATH_A;
    ctx->rxPath  = BB_PATH_AB;
    ctx->fwReady = 0;
    ctx->hwReady = 0;

    if (ctx->builtIn) {
        int status = wlan_control(ctx, JG_WLAN_START);
        if (status < 0) {
            char msg[96];
            snprintf(msg, sizeof(msg), "[HW] The built-in Wi-Fi card did not start (0x%08X).", (unsigned)status);
            drv_log(ctx, msg);
            return -1;
        }
        ctx->fwReady = ctx->hwReady = 1;
        drv_log(ctx, "[RF] Built-in Wi-Fi card is on (2.4GHz + 5GHz ready)!");
        return 0;
    }
    ctx->rxStreams = 2;

    if (fwData && fwData != s_fw && fwSize) {       /* kept for rtw8822b_restart */
        if (s_fw) free(s_fw);
        s_fwSize = 0;
        s_fw = (BYTE*)malloc(fwSize);
        if (s_fw) { memcpy(s_fw, fwData, fwSize); s_fwSize = fwSize; }
    }

    if (ctx->numBulkOut < 1 || ctx->numBulkOut > 4 || !ctx->bulkInEp) {
        drv_log(ctx, "[DRV] Missing valid USB Bulk endpoints.");
        return -1;
    }

    int qtblIdx = ctx->numBulkOut;
    if (qtblIdx < 2) qtblIdx = 2;
    if (qtblIdx > 4) qtblIdx = 4;
    const RTW_RQPN* rq = &k_rqpn_table_8822b[qtblIdx];
    ctx->qselToEp[0]  = map_qsel_ep(rq->dma_map_be, ctx->numBulkOut);
    ctx->qselToEp[1]  = map_qsel_ep(rq->dma_map_bk, ctx->numBulkOut);
    ctx->qselToEp[2]  = map_qsel_ep(rq->dma_map_bk, ctx->numBulkOut);
    ctx->qselToEp[3]  = map_qsel_ep(rq->dma_map_be, ctx->numBulkOut);
    ctx->qselToEp[4]  = map_qsel_ep(rq->dma_map_vi, ctx->numBulkOut);
    ctx->qselToEp[5]  = map_qsel_ep(rq->dma_map_vi, ctx->numBulkOut);
    ctx->qselToEp[6]  = map_qsel_ep(rq->dma_map_vo, ctx->numBulkOut);
    ctx->qselToEp[7]  = map_qsel_ep(rq->dma_map_vo, ctx->numBulkOut);
    ctx->qselToEp[TX_DESC_QSEL_BEACON] = map_qsel_ep(rq->dma_map_hi, ctx->numBulkOut);
    ctx->qselToEp[TX_DESC_QSEL_HIGH]   = map_qsel_ep(rq->dma_map_hi, ctx->numBulkOut);
    ctx->qselToEp[TX_DESC_QSEL_MGMT]   = map_qsel_ep(rq->dma_map_mg, ctx->numBulkOut);
    ctx->qselToEp[TX_DESC_QSEL_H2C]    = map_qsel_ep(rq->dma_map_hi, ctx->numBulkOut);

    DWORD sysCfg1 = rtw_usb_read32(ctx, REG_SYS_CFG1);
    ctx->cutVersion = (BYTE)((sysCfg1 >> 12) & 0x0FU);
    if (ctx->cutVersion > 6) ctx->cutVersion = 2; /* Cut C fallback */

    char cfgMsg[144];
    snprintf(cfgMsg, sizeof(cfgMsg), "[HW] SYS_CFG1=0x%08X Cut=%c devIdx=%u bulkIn=0x%02X out=%d [%02X,%02X,%02X]",
             (unsigned)sysCfg1, (char)('A' + ctx->cutVersion), (unsigned)ctx->usbDevIdx,
             (unsigned)ctx->bulkInEp, ctx->numBulkOut,
             (unsigned)ctx->bulkOutEp[0], (unsigned)ctx->bulkOutEp[1], (unsigned)ctx->bulkOutEp[2]);
    drv_log(ctx, cfgMsg);
    if (mac_power_on(ctx) < 0) {
        drv_log(ctx, "[HW] MAC power-on sequence timed out.");
        return -1;
    }

    read_efuse_info(ctx);

    if (download_firmware(ctx, fwData, fwSize) < 0)
        return -1;

    if (init_mac_trx(ctx) < 0) {
        drv_log(ctx, "[MAC] TXDMA/LLT queue init failed.");
        return -1;
    }

    init_phy_and_rf(ctx);
    take_antenna(ctx);
    rtw8822b_set_link_state(ctx, NULL, 0);

    ctx->hwReady = 1;
    drv_log(ctx, "[RF] Stage-2 RTL8822BU driver LIVE (2.4GHz + 5GHz ready)!");
    return 0;
}

/* Power off, power on, everything again. 0: the adapter works again or never stopped */
int rtw8822b_restart(RTW_USB_CTX* ctx)
{
    if (!ctx || ctx->builtIn || !ctx->hwReady || !s_fw || !s_fwSize) return 0;
    drv_log(ctx, "[HW] No answer from the access point: starting the adapter again...");
    return rtw8822b_init_stage2(ctx, s_fw, s_fwSize, ctx->logFn, ctx->logUser);
}

void rtw8822b_set_channel(RTW_USB_CTX* ctx, BYTE ch, BYTE bw, BYTE priIdx)
{
    if (!ctx) return;
    if (ch < 1) ch = 1;
    ctx->curChannel = ch;
    ctx->curBw = bw;
    if (ctx->builtIn) {
        ctx->link.channel = ch;
        wlan_control(ctx, JG_WLAN_SET_CHANNEL);
        return;
    }

    /* 1. set_channel_bb (20MHz primary mode) */
    if (ch <= 14) {
        rtw_write32_mask(ctx, REG_RXPSEL, BIT(28), 1);
        rtw_write32_mask(ctx, REG_CCK_CHECK, BIT(7), 0);
        rtw_write32_mask(ctx, REG_ENTXCCK, BIT(18), 0);
        rtw_write32_mask(ctx, REG_RXCCAMSK, 0x0000FC00U, 15);
        rtw_write32_mask(ctx, REG_ACGG2TBL, 0x1FU, 0);
        rtw_write32_mask(ctx, REG_CLKTRK, 0x1FFE0000U, 0x96A);
        if (ch == 14) {
            rtw_usb_write32(ctx, REG_TXSF2, 0x00006577U);
            rtw_write32_mask(ctx, REG_TXSF6, MASKLWORD, 0x0000);
        } else {
            rtw_usb_write32(ctx, REG_TXSF2, 0x384F6577U);
            rtw_write32_mask(ctx, REG_TXSF6, MASKLWORD, 0x1525);
        }
        rtw_write32_mask(ctx, REG_RFEINV, 0x300U, 0x2);
    } else {
        rtw_write32_mask(ctx, REG_ENTXCCK, BIT(18), 1);
        rtw_write32_mask(ctx, REG_CCK_CHECK, BIT(7), 1);
        rtw_write32_mask(ctx, REG_RXPSEL, BIT(28), 0);
        rtw_write32_mask(ctx, REG_RXCCAMSK, 0x0000FC00U, 34);
        DWORD bandIdx = 3;
        DWORD clkVal = 0x412;
        if (ch >= 36 && ch <= 48)       { bandIdx = 1; clkVal = 0x494; }
        else if (ch >= 52 && ch <= 64)  { bandIdx = 1; clkVal = 0x453; }
        else if (ch >= 100 && ch <= 144){ bandIdx = 2; clkVal = (ch <= 116) ? 0x452 : 0x412; }
        rtw_write32_mask(ctx, REG_ACGG2TBL, 0x1FU, bandIdx);
        rtw_write32_mask(ctx, REG_CLKTRK, 0x1FFE0000U, clkVal);
        rtw_write32_mask(ctx, 0xCBC, 0x300U, 0x1);
    }

    DWORD adc = rtw_usb_read32(ctx, REG_ADCCLK);
    adc &= 0xFFCFFC00U;
    rtw_usb_write32(ctx, REG_ADCCLK, adc);
    rtw_write32_mask(ctx, REG_ADC160, BIT(30), 1);

    /* 2. rtw_set_channel_mac */
    rtw_usb_write8(ctx, REG_DATA_SC, (BYTE)(priIdx & 0x0FU));
    DWORD trxCtl = rtw_usb_read32(ctx, REG_WMAC_TRXPTCL_CTL) & (~BIT_RFMOD);
    rtw_usb_write32(ctx, REG_WMAC_TRXPTCL_CTL, trxCtl);
    rtw_write32_mask(ctx, REG_AFE_CTRL1, BIT_MAC_CLK_SEL, 0);
    rtw_usb_write8(ctx, REG_USTIME_TSF, 80);
    rtw_usb_write8(ctx, REG_USTIME_EDCA, 80);
    BYTE cckChk = rtw_usb_read8(ctx, REG_CCK_CHECK);
    if (ch > 14) cckChk |= BIT_CHECK_CCK_EN;
    else cckChk &= (~BIT_CHECK_CCK_EN);
    rtw_usb_write8(ctx, REG_CCK_CHECK, cckChk);

    /* 3. set_channel_rf */
    DWORD rf18 = rtw_read_rf(ctx, RF_PATH_A, 0x18, RFREG_MASK);
    rf18 &= ~(BIT(18) | BIT(17) | BIT(16) | BIT(11) | BIT(10) | BIT(9) | BIT(8) | 0xFFU);
    if (ch > 14) rf18 |= (BIT(16) | BIT(8));
    rf18 |= ch;
    if (ch > 144) rf18 |= BIT(18);
    else if (ch >= 80) rf18 |= BIT(17);
    rf18 |= (BIT(11) | BIT(10)); /* 20MHz */

    BYTE rfBe = 0;
    if (ch <= 14) rfBe = 0;
    else if (ch >= 36 && ch <= 64) {
        DWORD i = (ch - 36U) >> 1;
        rfBe = (i < 15) ? k_low_band[i] : 0;
    } else if (ch >= 100 && ch <= 144) {
        DWORD i = (ch - 100U) >> 1;
        rfBe = (i < 23) ? k_middle_band[i] : 0;
    } else if (ch >= 149 && ch <= 177) {
        DWORD i = (ch - 149U) >> 1;
        rfBe = (i < 15) ? k_high_band[i] : 0;
    }

    rtw_write_rf_sipi(ctx, RF_PATH_A, RF_MALSEL, (BIT(17) | BIT(16) | BIT(15)), rfBe);
    rtw_write_rf_sipi(ctx, RF_PATH_A, RF_LUTDBG, BIT(18), (ch == 144) ? 1 : 0);
    rtw_write_rf_sipi(ctx, RF_PATH_A, 0x18, RFREG_MASK, rf18);
    rtw_write_rf_sipi(ctx, RF_PATH_B, 0x18, RFREG_MASK, rf18);
    rtw_write_rf_sipi(ctx, RF_PATH_A, RF_XTALX2, BIT(19), 0);
    rtw_write_rf_sipi(ctx, RF_PATH_A, RF_XTALX2, BIT(19), 1);

    /* 4. set_channel_rxdfir + toggle_igi + rfe */
    rtw_write32_mask(ctx, REG_ACBB0, BIT(29) | BIT(28), 0x2);
    rtw_write32_mask(ctx, REG_ACBBRXFIR, BIT(29) | BIT(28), 0x2);
    rtw_write32s_mask(ctx, REG_TXDFIR, BIT(31), 0x1);
    toggle_igi(ctx);

    DWORD cca82c = 0x75B86010U, cca830 = 0x79A0EAA8U, cca838 = 0x87766451U;
    if (ctx->rfeOption != 2) {
        cca82c = 0x75DA8010U;
        cca830 = (ch <= 14) ? 0x97A0EAACU : 0x79A0EAAAU;
        cca838 = (ch <= 14) ? 0x86666341U : 0x86666361U;
    } else {
        cca82c = 0x75B76010U;
        cca830 = (ch <= 14) ? 0x79A0EAACU : 0x79A0EAAAU;
        cca838 = 0x87766431U;
    }
    rtw_usb_write32(ctx, REG_CCASEL, cca82c);
    rtw_usb_write32(ctx, REG_PDMFTH, cca830);
    rtw_usb_write32(ctx, REG_CCA2ND, cca838);
    set_channel_rfe(ctx, ch);

    /* Program TXAGC per-rate power index (Path A: 0x1D00, Path B: 0x1D80) */
    {
        static const DWORD txagcOffs[] = {
            0x00, 0x04, 0x08, 0x0C, 0x10, 0x14, 0x18,
            0x2C, 0x30, 0x34, 0x38, 0x3C
        };
        for (DWORD p = 0; p < 2; p++) {
            DWORD base = (p == 0) ? 0x1D00U : 0x1D80U;
            for (DWORD i = 0; i < sizeof(txagcOffs) / sizeof(txagcOffs[0]); i++) {
                rtw_usb_write32(ctx, base + txagcOffs[i], 0x2C2C2C2CU);
            }
        }
    }
}

void rtw8822b_set_scanning(RTW_USB_CTX* ctx, int on)
{
    if (ctx && ctx->builtIn) wlan_control(ctx, on ? JG_WLAN_SCAN_BEGIN : JG_WLAN_SCAN_END);
}

void rtw8822b_set_link_state(RTW_USB_CTX* ctx, const BYTE* bssid, int associated)
{
    if (!ctx) return;
    if (ctx->builtIn) {
        if (bssid) memcpy(ctx->link.bssid, bssid, 6);
        wlan_control(ctx, !bssid ? JG_WLAN_LEAVE : associated ? JG_WLAN_ASSOCIATED : JG_WLAN_JOIN);
        return;
    }
    /* Program Station MAC ID for automatic HW 802.11 ACK generation */
    for (int i = 0; i < 6; i++)
        rtw_usb_write8(ctx, REG_MACID0 + (DWORD)i, ctx->macAddr[i]);

    if (bssid) {
        for (int i = 0; i < 6; i++)
            rtw_usb_write8(ctx, REG_BSSID0 + (DWORD)i, bssid[i]);
    } else {
        for (int i = 0; i < 6; i++)
            rtw_usb_write8(ctx, REG_BSSID0 + (DWORD)i, 0xFF);
    }

    if (associated && bssid) {
        /* Set Port 0 NET_TYPE = Infrastructure Linked (2) and open multicast filter */
        rtw_write8_mask(ctx, REG_CR + 2, 0x03, 0x02);
        rtw_usb_write32(ctx, 0x0620 /* REG_MAR */, 0xFFFFFFFFU);
        rtw_usb_write32(ctx, 0x0624 /* REG_MAR+4 */, 0xFFFFFFFFU);
        /* Keep AAP + APM + AM + AB so HW never drops FromDS Data/Broadcast before SW BSSID filter */
        rtw_usb_write32(ctx, REG_RCR, WLAN_RCR_SCAN_CFG);
        rtw_write8_set(ctx, REG_BCN_CTRL, BIT_EN_BCN_FUNCTION);
    } else {
        /* Scan / handshake mode: receive all beacons, probes, auth, assoc, EAPOL */
        rtw_write8_mask(ctx, REG_CR + 2, 0x03, 0x00);
        rtw_usb_write32(ctx, REG_RCR, WLAN_RCR_SCAN_CFG);
    }
}

void rtw8822b_set_promisc(RTW_USB_CTX* ctx, int on)
{
    if (ctx && ctx->hwReady && !ctx->builtIn) rtw_usb_write32(ctx, REG_RCR, on ? WLAN_RCR_SCAN_CFG : (WLAN_RCR_SCAN_CFG & ~BIT_AAP));
}

int rtw8822b_tx_80211(RTW_USB_CTX* ctx, const BYTE* frame, DWORD len,
                      BYTE qsel, BYTE rate, int isBmc)
{
    if (!ctx || !ctx->hwReady || !frame || len < 10 || len > 2400) return -1;
    if (ctx->builtIn) return JG_WlanSend(ctx->usbDevIdx, frame, len) ? 0 : -1;  /* it picks the rate itself */

    DWORD wireLen = RTW_TX_DESC_SIZE + len;
    if ((wireLen & 511U) == 0) wireLen += 1U;

    BYTE buf[2600];
    memset(buf, 0, wireLen);
    memcpy(buf + RTW_TX_DESC_SIZE, frame, len);

    WORD seq = (WORD)(ctx->drvTxSeq++ & 0x0FFFU);
    BYTE sn  = (BYTE)(ctx->drvTxSn++ & 0xFFU);

    DWORD* d = (DWORD*)buf;
    d[0] = (len & 0xFFFFU) | ((DWORD)RTW_TX_DESC_SIZE << 16) |
           (isBmc ? BIT(24) : 0U) | BIT(26) /* LS */;
    d[1] = (0U /* mac_id=0 */) | ((DWORD)(qsel & 0x1FU) << 8) |
           (4U << 16) /* rate_id=4 */;
    d[2] = (qsel == TX_DESC_QSEL_MGMT) ? BIT(19) : 0U;     /* report whether it was received */
    d[3] = (qsel == 0) ? BIT(8) /* USE_RATE + allow HW fallback */ :
                         (BIT(8) /* USE_RATE */ | BIT(10) /* DISDATAFB */);
    d[4] = (DWORD)(rate & 0x7FU);
    d[5] = 0U; /* 20MHz */
    d[6] = (DWORD)(sn & 0xFFFU);
    d[8] = BIT(15); /* EN_HWSEQ */
    d[9] = ((DWORD)seq << 12);
    fill_tx_desc_checksum(buf);

    int sent = bulk_out_write(ctx, qsel, buf, wireLen, 1500);
    return (sent > 0) ? 0 : -1;
}

int rtw8822b_rx_poll(RTW_USB_CTX* ctx, BYTE* scratchBuf, DWORD scratchCap,
                     int timeoutMs, rtw_rx_frame_cb cb, void* cbUser)
{
    if (!ctx || !ctx->hwReady || !scratchBuf || scratchCap < 256) return 0;
    if (ctx->builtIn) {
        int got = JG_WlanReceive(ctx->usbDevIdx, scratchBuf, scratchCap, (DWORD)timeoutMs), count = 0;
        if (got < 0) ctx->hwReady = 0;          /* the driver was removed */
        for (int at = 0; at + 4 <= got; count++) {
            DWORD len = rd_le16(scratchBuf + at);
            if (cb) cb(cbUser, scratchBuf + at + 4, len, (signed char)scratchBuf[at + 2], 0);
            at += 4 + (int)((len + 3U) & ~3U);
        }
        return count;
    }

    JG_USB_BULK_REQ req;
    req.devIndex  = ctx->usbDevIdx;
    req.epAddr    = ctx->bulkInEp;
    req.isIn      = 1;
    req.timeoutMs = (WORD)timeoutMs;
    req.length    = scratchCap;
    req.buffer    = scratchBuf;

    int rxLen = JG_UsbBulkTransfer(&req);
    if (rxLen <= RTW_RX_DESC_SIZE) return 0;

    int dispatched = 0;
    DWORD off = 0;
    while (off + RTW_RX_DESC_SIZE <= (DWORD)rxLen) {
        const BYTE* rxd = scratchBuf + off;
        DWORD w0 = rd_le32(rxd);
        DWORD w2 = rd_le32(rxd + 8);

        DWORD pktLen    = w0 & 0x3FFFU;
        DWORD crcErr    = (w0 >> 14) & 1U;
        DWORD drvInfoSz = ((w0 >> 16) & 0x0FU) * 8U;
        DWORD encType   = (w0 >> 20) & 0x07U;
        DWORD shift     = (w0 >> 24) & 0x03U;
        DWORD phySt     = (w0 >> 26) & 1U;
        DWORD swDec     = (w0 >> 27) & 1U;
        DWORD isC2h     = (w2 >> 28) & 1U;

        DWORD pktOffset = RTW_RX_DESC_SIZE + drvInfoSz + shift;
        DWORD totalStep = pktOffset + pktLen;

        if (pktLen == 0 || pktLen > 4096 || off + totalStep > (DWORD)rxLen)
            break;

        if (isC2h && pktLen >= 3 && rxd[pktOffset] == 0x03) {   /* report about a sent frame */
            if (rxd[pktOffset + 2] & 0xC0) ctx->txLost++;
            else ctx->txAcked++;
        }
        if (!isC2h && !crcErr && pktLen > 14) {
            int rssi = -60;
            if (phySt && drvInfoSz >= 8) {
                const BYTE* ps = rxd + RTW_RX_DESC_SIZE + shift;
                BYTE pwdb = ps[1]; /* page0/page1 path A PWDB */
                if (pwdb <= 100) rssi = (int)pwdb - 100;
            }
            const BYTE* frame80211 = rxd + pktOffset;
            DWORD mpduLen = pktLen; /* BIT_APP_FCS is off in RCR, so HW already stripped 4B FCS */
            if (cb) cb(cbUser, frame80211, mpduLen, rssi, (!swDec && encType != 0));
            dispatched++;
        }

        off += (totalStep + 7U) & (~7U);
    }
    return dispatched;
}
