/**
 *  파일 : NETWORK/e1000.h
 *
 *  전체 기능 : Intel e1000 랜카드 드라이버(e1000.c)의 함수
 */
#ifndef __NETWORK_E1000_H__
#define __NETWORK_E1000_H__

#include "../Types.h"
#include "../PCI.h"

BOOL e1000_installDevice(pciDev_t* pciDev);
BOOL e1000_isAvailable(void);
void e1000_pollRx(void);
const char* e1000_getInfo(void);

#endif /* __NETWORK_E1000_H__ */
