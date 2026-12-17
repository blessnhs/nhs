#ifndef __NETWORK_RTL8169_H__
#define __NETWORK_RTL8169_H__

#include "../Types.h"
#include "../PCI.h"

BOOL rtl8169_installDevice(pciDev_t* pciDev);
BOOL rtl8169_isAvailable(void);
BOOL rtl8169_isLinkUp(void);
DWORD rtl8169_getSpeedMbps(void);
void rtl8169_getStats(DWORD* outTx, DWORD* outRx, DWORD* outErr);
void rtl8169_pollRx(void);
const char* rtl8169_getInfo(void);

#endif /* __NETWORK_RTL8169_H__ */
