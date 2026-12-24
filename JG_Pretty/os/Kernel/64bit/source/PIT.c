/**
 *  file    PIT.c
 *  date    2009/02/08
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   PIT 컨트롤러에 관련된 헤더 파일
 */

#include "PIT.h"
#include "Utility.h"

// Period of the running 1ms tick (0 = counter 0 is not in periodic mode yet).
// g_qwTickCount is driven by this counter, so nobody may reprogram it at runtime.
static volatile WORD gs_wPeriodicCount = 0;
static volatile BYTE gs_bCounterReadLock = 0;

/*
 *  PIT를 초기화
 */
void InitializePIT( WORD wCount, BOOL bPeriodic )
{
    gs_wPeriodicCount = ( bPeriodic == TRUE ) ? wCount : 0;

   // PIT 컨트롤 레지스터(포트 0x43)에 값을 초기화하여 카운트를 멈춘 뒤에
    // 모드 0에 바이너리 카운터로 설정
    OutPortByte( PIT_PORT_CONTROL, PIT_COUNTER0_ONCE );
    
    // 만약 일정한 주기로 반복하는 타이머라면 모드 2로 설정
    if( bPeriodic == TRUE )
    {
        // PIT 컨트롤 레지스터(포트 0x43)에 모드 2에 바이너리 카운터로 설정
        OutPortByte( PIT_PORT_CONTROL, PIT_COUNTER0_PERIODIC );
    }    
    
    // 카운터 0(포트 0x40)에 LSB -> MSB 순으로 카운터 초기 값을 설정
    OutPortByte( PIT_PORT_COUNTER0, wCount );
    OutPortByte( PIT_PORT_COUNTER0, wCount >> 8 );    
}

/**
 *  카운터 0의 현재 값을 반환
 */
WORD ReadCounter0( void )
{
	BYTE bHighByte, bLowByte;
    WORD wTemp = 0;
    
    // PIT 컨트롤 레지스터(포트 0x43)에 래치 커맨드를 전송하여 카운터 0에 있는
    // 현재 값을 읽음
    OutPortByte( PIT_PORT_CONTROL, PIT_COUNTER0_LATCH );
    
    // 카운터 0(포트 0x40)에서 LSB -> MSB 순으로 카운터 값을 읽음
    bLowByte = InPortByte( PIT_PORT_COUNTER0 );
    bHighByte = InPortByte( PIT_PORT_COUNTER0 );

    // 읽은 값을 16비트로 합하여 반환
    wTemp = bHighByte;
    wTemp = ( wTemp << 8 ) | bLowByte;
    return wTemp;
}

/*
 *  Waits while counter 0 keeps running as the periodic system tick.
 *      Never writes the counter, so the tick rate does not change.
 */
static void WaitUsingRunningPIT( WORD wCount, WORD wPeriod )
{
    WORD wLast = 0;
    WORD wCurrent;
    DWORD dwElapsed = 0;
    DWORD dwSpin;
    DWORD dwMaxSpins = ( DWORD ) wCount * 200U + 20000U;
    BOOL bInterruptFlag;
    BOOL bFirst = TRUE;

    for( dwSpin = 0 ; ( dwElapsed < wCount ) && ( dwSpin < dwMaxSpins ) ; dwSpin++ )
    {
        // Latch + two byte reads must not interleave with another core
        bInterruptFlag = SetInterruptFlag( FALSE );
        while( __atomic_exchange_n( &gs_bCounterReadLock, 1, __ATOMIC_ACQUIRE ) != 0 )
            __asm__ volatile( "pause" );
        wCurrent = ReadCounter0();
        __atomic_store_n( &gs_bCounterReadLock, 0, __ATOMIC_RELEASE );
        SetInterruptFlag( bInterruptFlag );

        if( bFirst == TRUE )
            bFirst = FALSE;
        else if( wLast >= wCurrent )
            dwElapsed += ( DWORD ) ( wLast - wCurrent );
        else
            dwElapsed += ( DWORD ) wLast + wPeriod - wCurrent;  // reloaded
        wLast = wCurrent;
        __asm__ volatile( "pause" );
    }
}

/**
 *  카운터 0를 직접 설정하여 일정 시간 이상 대기
 *      함수를 호출하면 PIT 컨트롤러의 설정이 바뀌므로, 이후에 PIT 컨트롤러를 재설정
 *      해야 함
 *      정확하게 측정하려면 함수 사용 전에 인터럽트를 비활성화 하는 것이 좋음
 *      약 50ms까지 측정 가능
 */
void WaitUsingDirectPIT( WORD wCount )
{
    WORD wPeriod = gs_wPeriodicCount;

    // [FIX] The old code always reprogrammed counter 0 to a 65536 count (~55ms) period.
    // After boot nothing restored the 1ms period, so one USB hotplug made the system
    // tick (Sleep, timeouts, scheduler) about 55 times slower: the system looked frozen.
    // While the tick is running, only read the counter and add up the elapsed counts.
    if( wPeriod != 0 )
    {
        WaitUsingRunningPIT( wCount, wPeriod );
        return;
    }

    WORD wLastCounter0;
    WORD wCurrentCounter0;
    DWORD dwSafety;
    DWORD dwMaxSpins = ( DWORD ) wCount * 200U + 20000U;

    if( wCount == 0 )
        return;

    InitializePIT( 0, TRUE );
    wLastCounter0 = ReadCounter0();
    for( dwSafety = 0 ; dwSafety < dwMaxSpins ; dwSafety++ )
    {
        wCurrentCounter0 = ReadCounter0();
        if( ( ( wLastCounter0 - wCurrentCounter0 ) & 0xFFFF ) >= wCount )
        {
            break;
        }
        __asm__ volatile( "pause" );
    }
    /* Restore 1ms periodic OS scheduler timer so post-boot USB hotplug does not slow PIT to 55ms/tick */
    InitializePIT( MSTOCOUNT( 1 ), TRUE );
}
