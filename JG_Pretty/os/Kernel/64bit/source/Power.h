/**
 *  파일 : Power.h
 *
 *  전체 기능 : 배터리 상태 구조체와 전원 함수 선언
 */
#ifndef __POWER_H__
#define __POWER_H__

#include "Types.h"

typedef struct
{
    BOOL bValid;                // the firmware tells about at least one battery
    BOOL bPresent;              // and it is plugged in
    BOOL bAC;                   // runs from the power supply
    BOOL bCharging;
    int  iPercent;
    int  iMinutes;              // until empty or full, -1 = unknown
    int  iRate;                 // mW or mA, -1 = unknown
    BOOL bMilliAmp;
    int  iHealth;               // full capacity now compared with the design, -1 = unknown
} POWERSTATE;

void Power_Task( void );
void Power_GetState( POWERSTATE* pstState );
QWORD Power_IdleMs( void );             // time without keyboard and mouse
int  Power_GetBrightness( void );           // 5..100, -1 = cannot be changed
void Power_SetBrightness( int iPercent );
const char* Power_GetBrightnessDriver( void );

void Power_RequestSleep( void );            // screen off until a key or the mouse is used
BOOL Power_IsAsleep( void );
BOOL Power_OnInput( BOOL bWakes );          // for the window manager. TRUE = the input only woke the computer up

#endif /* __POWER_H__ */
