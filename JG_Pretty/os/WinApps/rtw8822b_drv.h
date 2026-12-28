/*
 * rtw8822b_drv.h - User-mode RTL8812BU / RTL8822BU USB Wi-Fi Stage-2 Driver Header
 * Target: 0BDA:B812 / 0BDA:8812 (NEXTU 1300Mbps Dual-Antenna USB Wi-Fi)
 * Runs completely in WinApps/wifimgr.exe over generic JG_UsbControlTransfer / JG_UsbBulkTransfer.
 */
#ifndef RTW8822B_DRV_H
#define RTW8822B_DRV_H

#include <stdint.h>
#include "jgwlan.h"

typedef unsigned char      BYTE;
typedef unsigned short     WORD;
typedef unsigned int       DWORD;
typedef unsigned long long QWORD;

#ifndef DLLIMP
#define DLLIMP __declspec(dllimport)
#endif

typedef struct {
    DWORD devIndex;
    BYTE  reqType;
    BYTE  request;
    WORD  value;
    WORD  index;
    WORD  length;
    BYTE  isIn;
    BYTE  pad;
    void* buffer;
} JG_USB_CTRL_REQ;

typedef struct {
    DWORD devIndex;
    BYTE  epAddr;
    BYTE  isIn;
    WORD  timeoutMs;
    DWORD length;
    void* buffer;
} JG_USB_BULK_REQ;

DLLIMP int JG_UsbControlTransfer(const JG_USB_CTRL_REQ* req);
DLLIMP int JG_UsbBulkTransfer(const JG_USB_BULK_REQ* req);

typedef void (*rtw_log_cb)(void* user, const char* msg);

typedef struct {
    int   builtIn;      /* 1: a card inside the computer. Its driver runs in the kernel, the functions below
                         * only pass on to it; usbDevIdx is its number for JG_Wlan... */
    JG_WLAN_REQUEST link;   /* built-in card: what wifi_wpa2.c knows about the access point */
    int   rxStreams;    /* antennas used for 802.11n: 1 or 2 */

    DWORD usbDevIdx;
    int   usbSpeed;     /* 1=FS, 2=LS, 3=HS, 4=SS */
    BYTE  bulkInEp;
    BYTE  bulkOutEp[4];
    int   numBulkOut;
    int   qselToEp[20]; /* Maps TX_DESC_QSEL_* -> index in bulkOutEp */

    BYTE  macAddr[6];
    BYTE  cutVersion;   /* 0=A, 1=B, 2=C, 3=D, ... */
    BYTE  rfeOption;    /* 2, 3, 5, ... */
    BYTE  xtalK;
    BYTE  rfType;       /* 2 = 2T2R */
    BYTE  txPath;       /* 0x3 = A|B */
    BYTE  rxPath;       /* 0x3 = A|B */

    BYTE  fwReady;
    BYTE  hwReady;
    BYTE  curChannel;
    BYTE  curBw;        /* 0=20MHz, 1=40MHz, 2=80MHz */
    WORD  fwVersion;
    WORD  fwSubVer;
    DWORD drvTxSeq;
    DWORD drvTxSn;

    DWORD txAcked;      /* management frames the other side has received, and those without an answer */
    DWORD txLost;

    DWORD ctrlReadOk;
    DWORD ctrlReadFail;
    DWORD ctrlWriteOk;
    DWORD ctrlWriteFail;
    DWORD lastFailAddr;
    BYTE  lastFailIsWrite;

    rtw_log_cb logFn;
    void*      logUser;
} RTW_USB_CTX;

typedef void (*rtw_rx_frame_cb)(void* user, const BYTE* frame80211, DWORD len, int rssiDbm, int swDecrypted);

/* Initialize RTL8822BU power-on, eFuse, FW download, MAC, BB/RF tables, and set initial channel */
int rtw8822b_init_stage2(RTW_USB_CTX* ctx, const BYTE* fwData, DWORD fwSize,
                         rtw_log_cb logFn, void* logUser);

/* Everything again from power-off, with the firmware of the last start. < 0: the adapter does not start */
int rtw8822b_restart(RTW_USB_CTX* ctx);

/* Writes the state of the transmitter to the log */
void rtw8822b_log_state(RTW_USB_CTX* ctx);

/* Switch RF+BB+MAC channel (band 2.4GHz 1..14, 5GHz 36..165, bw: 0=20M) */
void rtw8822b_set_channel(RTW_USB_CTX* ctx, BYTE channel, BYTE bw, BYTE priChanIdx);

/* Configure station MAC & optional BSSID filter (associated=0 opens monitor/scan RX) */
void rtw8822b_set_link_state(RTW_USB_CTX* ctx, const BYTE* bssid, int associated);

/* Tells the adapter that a sweep over the channels begins or ends */
void rtw8822b_set_scanning(RTW_USB_CTX* ctx, int on);

/* 0: the adapter drops frames for other stations itself instead of sending them over USB */
void rtw8822b_set_promisc(RTW_USB_CTX* ctx, int on);

/* Transmit raw IEEE 802.11 MPDU (excluding FCS) with 48-byte USB TX descriptor */
int rtw8822b_tx_80211(RTW_USB_CTX* ctx, const BYTE* frame, DWORD len,
                      BYTE qsel, BYTE rate, int isBmc);

/* Poll Bulk IN endpoint and dispatch all valid RX MPDUs inside possible RX aggregation */
int rtw8822b_rx_poll(RTW_USB_CTX* ctx, BYTE* scratchBuf, DWORD scratchCap,
                     int timeoutMs, rtw_rx_frame_cb cb, void* cbUser);

/* Register access helpers (exposed for diagnostics) */
BYTE  rtw_usb_read8(RTW_USB_CTX* ctx, DWORD addr);
WORD  rtw_usb_read16(RTW_USB_CTX* ctx, DWORD addr);
DWORD rtw_usb_read32(RTW_USB_CTX* ctx, DWORD addr);
void  rtw_usb_write8(RTW_USB_CTX* ctx, DWORD addr, BYTE val);
void  rtw_usb_write16(RTW_USB_CTX* ctx, DWORD addr, WORD val);
void  rtw_usb_write32(RTW_USB_CTX* ctx, DWORD addr, DWORD val);

#endif /* RTW8822B_DRV_H */
