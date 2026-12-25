/*
 * jgwlan.h - Built-in Wi-Fi adapters whose driver file (.sys) runs in the kernel
 *
 * The driver only moves raw IEEE 802.11 frames. Scanning, authentication and WPA2 stay in the application
 * (wifi_wpa2.c), as they do for the USB dongle.
 * Must match JG_WLAN_... in Kernel/64bit/source/DriverKit.h and DRIVER_WLAN_INFO in DriverManager.h.
 */
#ifndef JGWLAN_H
#define JGWLAN_H

#define JG_WLAN_START        1   /* power on; already running is not an error */
#define JG_WLAN_STOP         2
#define JG_WLAN_SCAN_BEGIN   3
#define JG_WLAN_SCAN_END     4
#define JG_WLAN_SET_CHANNEL  5   /* channel */
#define JG_WLAN_JOIN         6   /* bssid, beaconInterval: authentication starts */
#define JG_WLAN_ASSOCIATED   7   /* the rest */
#define JG_WLAN_LEAVE        8

typedef struct {
    unsigned int   code;
    unsigned char  channel;
    unsigned char  bssid[6];
    unsigned char  htSupported;
    unsigned short beaconInterval, aid, capability;
    unsigned short htCapability;        /* of the access point */
    unsigned char  htMcs[4];            /* MCS 0..31 it receives */
    unsigned char  dtimPeriod, reserved[3];
} JG_WLAN_REQUEST;

typedef struct {
    unsigned char mac[6];
    unsigned char bands;                /* 1: 2.4 GHz, 2: 5 GHz */
    unsigned char streams;
    char          name[32];
} JG_WLAN_INFO;

__declspec(dllimport) int JG_WlanGetInfo(unsigned int index, JG_WLAN_INFO* out);
/* Returns an NTSTATUS, negative on failure. Starting takes about a second. */
__declspec(dllimport) int JG_WlanControl(unsigned int index, const JG_WLAN_REQUEST* request);
__declspec(dllimport) int JG_WlanSend(unsigned int index, const void* frame, unsigned int length);
/* Fills buffer with [length:2][rssi:1][0][frame, padded to 4] ... and returns the bytes, 0 when nothing came
 * in time, -1 when the adapter is gone */
__declspec(dllimport) int JG_WlanReceive(unsigned int index, void* buffer, unsigned int capacity, unsigned int timeoutMs);

#endif /* JGWLAN_H */
