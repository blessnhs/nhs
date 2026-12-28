/**
 *  파일 : HID/i2c_touchpad.h
 *
 *  전체 기능 : 인텔 I2C 컨트롤러의 레지스터 위치와 함수 선언
 */
#ifndef _I2C_TOUCHPAD_H_
#define _I2C_TOUCHPAD_H_

#include "../Types.h"

/* Synopsys DesignWare APB I2C register offsets (used by Intel LPSS Serial IO I2C) */
#define DW_IC_CON           0x00U
#define DW_IC_TAR           0x04U
#define DW_IC_DATA_CMD      0x10U
#define DW_IC_ENABLE        0x6CU
#define DW_IC_STATUS        0x70U
#define DW_IC_COMP_VERSION  0xF8U
#define DW_IC_COMP_TYPE     0xFCU
#define DW_IC_COMP_TYPE_VAL 0x44570140U
#define LPSS_PRIV_RESETS    0x204U

#define I2C_TPAD_MAX_CTRLS  6

typedef struct {
    BOOL  present;
    WORD  vendorId;
    WORD  deviceId;
    BYTE  bus;
    BYTE  device;
    BYTE  func;
    BYTE  irq;
    QWORD bar0Phys;
    QWORD bar0Size;
    DWORD dwCompType;
    DWORD dwCompVer;
    DWORD dwEnable;
    DWORD dwStatus;
    DWORD dwTar;
    DWORD lpssResets;
    BOOL  isDesignWare;
} I2C_TPAD_CTRL;

int  I2C_Touchpad_Init(void);
int  I2C_Touchpad_GetCtrlCount(void);
const I2C_TPAD_CTRL* I2C_Touchpad_GetCtrl(int idx);

#endif /* _I2C_TOUCHPAD_H_ */
