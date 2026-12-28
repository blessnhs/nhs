/**
 *  file    PIT.c
 *  date    2009/02/08
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   PIT 컨트롤러에 관련된 헤더 파일
 */
/**
 *  파일 : PIT.c
 *
 *  전체 기능 : PIT(8253/8254 타이머) 제어. 커널의 1ms 시계와 짧은 대기에 쓴다
 *    카운터 0이 1,193,182Hz로 줄어들다가 0이 되면 IRQ 0을 보낸다. 부팅 뒤에는 1ms 주기로 계속 돌며
 *    g_qwTickCount(Sleep, 스케줄러, 시간 제한)가 여기에 달려 있으므로 실행 중에 주기를 바꾸면 안 된다
 *
 *  이 파일을 쓰는 곳 : ConsoleShell.c, Main.c, MultiProcessor.c, USB/uhci.c, USB/xhci.c, USB/ohci.c, USB/usb.c
 */

#include "PIT.h"
#include "Utility.h"

// Period of the running 1ms tick (0 = counter 0 is not in periodic mode yet).
// g_qwTickCount is driven by this counter, so nobody may reprogram it at runtime.
static volatile WORD gs_wPeriodicCount = 0;
static volatile BYTE gs_bCounterReadLock = 0;

/**
 *  PIT 카운터 0 시작
 *
 *  입력   : wCount (WORD) - 0이 될 때까지의 카운트. MSTOCOUNT(1) = 1ms. 0이면 65536(약 55ms)
 *           bPeriodic (BOOL) - TRUE면 반복(모드 2), FALSE면 한 번만(모드 0)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitializePIT()
 *  호출하는 곳 : WaitUsingDirectPIT(), MeasureProcessorSpeed(), BootDevices(), Main(), WakeUpApplicationProcessor()
 *  호출하는 함수 : OutPortByte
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
    // [비트] 카운터는 8비트씩 두 번에 나누어 쓴다. 먼저 하위 바이트, 다음에 8칸 민 상위 바이트
    OutPortByte( PIT_PORT_COUNTER0, wCount >> 8 );    
}

/**
 *  카운터 0의 현재 값 읽기
 *
 *  기능   : 래치 명령으로 값을 고정한 뒤 하위, 상위 바이트를 차례로 읽는다
 *  입력   : 없음
 *  반환   : WORD - 남은 카운트. 시간이 갈수록 작아진다
 *  콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode() → StartUpApplicationProcessor() → WakeUpApplicationProcessor() → WaitUsingDirectPIT() → ReadCounter0()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → ohci_setupTransfer() → usb_delayMs() → WaitUsingDirectPIT() → ReadCounter0()
 *  호출하는 곳 : WaitUsingRunningPIT(), WaitUsingDirectPIT()
 *  호출하는 함수 : OutPortByte, InPortByte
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
    // [비트] 상위 바이트를 8칸 밀고 하위 바이트를 합쳐 16비트 값을 만든다
    wTemp = ( wTemp << 8 ) | bLowByte;
    return wTemp;
}

/**
 *  돌고 있는 1ms 카운터로 기다리기
 *
 *  기능   : 카운터를 계속 읽어 줄어든 양을 더하다가 wCount만큼 지나면 돌아온다. 0에서 다시 채워진 경우도 계산한다
 *           인터럽트가 꺼져 있어도 쓸 수 있다. 하드웨어가 이상해도 멈추지 않게 읽는 횟수에 한계를 둔다
 *  입력   : wCount (WORD) - 기다릴 카운트
 *           wPeriod (WORD) - 카운터의 주기 (1ms의 카운트)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode() → StartUpApplicationProcessor() → WakeUpApplicationProcessor() → WaitUsingDirectPIT() → WaitUsingRunningPIT()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → ohci_setupTransfer() → usb_delayMs() → WaitUsingDirectPIT() → WaitUsingRunningPIT()
 *  호출하는 곳 : WaitUsingDirectPIT()
 *  호출하는 함수 : SetInterruptFlag(), ReadCounter0()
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
 *  PIT를 직접 읽어 기다리기
 *
 *  기능   : 인터럽트를 쓸 수 없는 곳(부팅 초반, USB 초기화)에서 쓴다. 1ms 주기가 돌고 있으면 카운터를 읽기만 하고,
 *           아직이면 카운터를 새로 시작해 잰다
 *  입력   : wCount (WORD) - 기다릴 카운트. MSTOCOUNT(ms)나 USTOCOUNT(us)로 만든다. 65535(약 54ms)까지
 *  반환   : 없음
 *  주의   : 예전에는 항상 카운터를 다시 설정해서, USB를 꽂을 때마다 시스템 시계가 55배 느려졌다
 *  콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode() → StartUpApplicationProcessor() → WakeUpApplicationProcessor() → WaitUsingDirectPIT()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → ohci_setupTransfer() → usb_delayMs() → WaitUsingDirectPIT()
 *  호출하는 곳 : MeasureProcessorSpeed(), WakeUpApplicationProcessor(), ohci_resetHC(), uhci_resetHC(), uhci_resetPort(), usb_delayMs(), xhci_startHC(), xhci_prepareEventRing()
 *  호출하는 함수 : WaitUsingRunningPIT(), InitializePIT(), ReadCounter0()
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
        // [비트] 16비트 뺄셈이라 카운터가 한 바퀴 돌아도 & 0xFFFF로 지난 양이 맞게 나온다
        if( ( ( wLastCounter0 - wCurrentCounter0 ) & 0xFFFF ) >= wCount )
        {
            break;
        }
        __asm__ volatile( "pause" );
    }
}
