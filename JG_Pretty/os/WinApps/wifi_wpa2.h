/*
 * wifi_wpa2.h - Self-Contained IEEE 802.11 MLME & WPA2-PSK (AES-CCMP / EAPOL) Stack
 * Connects user-mode RTL8822BU RF driver <-> Kernel JG_NetTapRx / JG_NetTapTxPop.
 */
#ifndef WIFI_WPA2_H
#define WIFI_WPA2_H

#include "rtw8822b_drv.h"

#define WIFI_SEC_OPEN      0
#define WIFI_SEC_WPA2_PSK  1
#define WIFI_SEC_WPA3_SAE  2
#define WIFI_SEC_8021X     3

#define MAX_SCANNED_APS    32

typedef struct {
    char  ssid[36];
    BYTE  bssid[6];
    BYTE  channel;
    BYTE  secMode;
    int   rssiDbm;
    WORD  capab;
    DWORD lastTick;
    BYTE  valid;
    BYTE  hasRsnie;
} RTW_BSS_INFO;

typedef enum {
    MLME_IDLE = 0,
    MLME_AUTH_SENT,
    MLME_ASSOC_SENT,
    MLME_EAPOL_WAIT_M1,
    MLME_EAPOL_WAIT_M3,
    MLME_CONNECTED
} WIFI_MLME_STATE;

typedef struct {
    RTW_USB_CTX*    hw;
    volatile int    state;        /* WIFI_MLME_STATE */
    volatile int    stopRequested;
    volatile int    connected;
    volatile int    rxFrames;
    volatile int    txFrames;

    BYTE  staMac[6];
    BYTE  bssid[6];
    char  targetSsid[36];
    char  passphrase[68];
    BYTE  targetCh;
    BYTE  targetSec;
    WORD  aid;

    /* WPA2-PSK Keys */
    BYTE  pmk[32];
    BYTE  anonce[32];
    BYTE  snonce[32];
    BYTE  kck[16];
    BYTE  kek[16];
    BYTE  tk[16];
    BYTE  gtk[32];
    int   gtkIdx;
    int   hasTk;
    int   hasGtk;
    QWORD txPn;
    QWORD rxPnUnicast;
    QWORD rxPnGroup;
    QWORD lastReplayCtr;
    WORD  txSeqNum;

    /* Scan cache */
    RTW_BSS_INFO scanList[MAX_SCANNED_APS];
    int          scanCount;

    /* Handshake synchronization */
    volatile int authOk;
    volatile int assocOk;
    volatile int m1Done;
    volatile int m3Done;
    volatile int failReason;

    /* RX diagnostics */
    volatile int dbgRxRaw;
    volatile int dbgRxData;
    volatile int dbgRxBssid;
    volatile int dbgRxDecFail;
    volatile int dbgRxLlcFail;
    BYTE         dbgFailFc0;
    BYTE         dbgFailFc1;
    BYTE         dbgFailKeyId;
    WORD         dbgFailEncLen;

    rtw_log_cb logFn;
    void*      logUser;
} WIFI_SUPP_CTX;

void wifi_supp_init(WIFI_SUPP_CTX* ctx, RTW_USB_CTX* hw, rtw_log_cb logFn, void* logUser);

/* Active/Passive multi-channel scan across 2.4GHz and 5GHz bands */
int wifi_scan_channels(WIFI_SUPP_CTX* ctx, const char* optionalProbeSsid);

/* Full 802.11 Auth + Assoc + WPA2-PSK 4-Way Handshake */
int wifi_connect_ap(WIFI_SUPP_CTX* ctx, const char* ssid, const BYTE* optBssid,
                    BYTE channel, int secMode, const char* passphrase);

/* Disconnect cleanly (send Deauth, clear state) */
void wifi_disconnect(WIFI_SUPP_CTX* ctx);

/* One pump iteration in connected data mode: returns total RX+TX frames processed */
int wifi_data_pump_step(WIFI_SUPP_CTX* ctx, BYTE* rxScratch, DWORD rxScratchCap);

#endif /* WIFI_WPA2_H */
