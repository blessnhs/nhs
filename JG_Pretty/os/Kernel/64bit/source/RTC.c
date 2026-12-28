/**
 *  file    RTC.c
 *  date    2009/02/14
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   RTC 컨트롤러에 관련된 소스 파일
 */
/**
 *  파일 : RTC.c
 *
 *  전체 기능 : 메인보드의 시계(RTC, CMOS)에서 날짜와 시간 읽기
 *    포트 0x70에 레지스터 번호를 쓰고 0x71에서 값을 읽는다. 두 단계라서 한 번에 한 코어만 써야 한다
 *    값은 BCD(10진수 한 자리를 4비트로)이며 2진수로 바꾸어 돌려준다
 *
 *  이 파일을 쓰는 곳 : WIN32/Win32API.c, ConsoleShell.c, Notify.c, DriverNtos.c, FS/vfs.c, SystemCall.c, Panel.c
 */

#include "RTC.h"
#include "Synchronization.h"

// The register number and its value go through two ports, so only one core may use them at a time
static SPINLOCK gs_stRTCLock = { .bAPICID = 0xFFFF };

/**
 *  시계를 읽을 차례 얻기
 *
 *  기능   : 스핀락을 잡고, 시계가 값을 바꾸는 중(1초에 한 번, 최대 2ms)이면 놓고 다시 시도한다
 *           돌아오면 잠금을 쥐고 있으므로 다 읽은 뒤 UnlockForSpinLock()을 불러야 한다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetLocalTime() → ReadRTCDate() → LockRTC()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ReadRTCTime() → LockRTC()
 *  호출하는 곳 : ReadRTCTime(), ReadRTCDate()
 *  호출하는 함수 : LockForSpinLock(), OutPortByte, InPortByte, UnlockForSpinLock()
 */
static void LockRTC( void )
{
    int i;
    for( i = 0 ; ; i++ )
    {
        LockForSpinLock( &gs_stRTCLock );
        OutPortByte( RTC_CMOSADDRESS, RTC_ADDRESS_STATUSA );
        // [비트] 상태 레지스터 A의 비트 7(UIP)이 1이면 시계가 갱신 중이다
        if( !( InPortByte( RTC_CMOSDATA ) & 0x80 ) || i >= 5000 )
        {
            return ;
        }
        UnlockForSpinLock( &gs_stRTCLock );
    }
}

/**
 *  CMOS 메모리에서 RTC 컨트롤러가 저장한 현재 시간을 읽음
 *
 *  입력   : 없음
 *  출력   : pbHour (BYTE*) - 시 (0~23)
 *           pbMinute (BYTE*) - 분
 *           pbSecond (BYTE*) - 초
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetLocalTime() → ReadRTCTime()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ReadRTCTime()
 *  호출하는 곳 : ShowDateAndTime(), DriverNtos_Initialize(), VFS_Now(), Post(), Notify_Task(), DrawDigitalClock(), ProcessSystemCall(), w32_GetLocalTime(), w32_GetSystemTimeAsFileTime()
 *  호출하는 함수 : LockRTC(), OutPortByte, InPortByte, UnlockForSpinLock()
 */
void ReadRTCTime( BYTE* pbHour, BYTE* pbMinute, BYTE* pbSecond )
{
    BYTE bData;

    LockRTC();
    
    // CMOS 메모리 어드레스 레지스터(포트 0x70)에 시간을 저장하는 레지스터 지정
    OutPortByte( RTC_CMOSADDRESS, RTC_ADDRESS_HOUR );
    // CMOS 데이터 레지스터(포트 0x71)에서 시간을 읽음
    bData = InPortByte( RTC_CMOSDATA );
    *pbHour = RTC_BCDTOBINARY( bData );
    
    // CMOS 메모리 어드레스 레지스터(포트 0x70)에 분을 저장하는 레지스터 지정
    OutPortByte( RTC_CMOSADDRESS, RTC_ADDRESS_MINUTE );
    // CMOS 데이터 레지스터(포트 0x71)에서 분을 읽음
    bData = InPortByte( RTC_CMOSDATA );
    *pbMinute = RTC_BCDTOBINARY( bData );
    
    // CMOS 메모리 어드레스 레지스터(포트 0x70)에 초를 저장하는 레지스터 지정
    OutPortByte( RTC_CMOSADDRESS, RTC_ADDRESS_SECOND );
    // CMOS 데이터 레지스터(포트 0x71)에서 초를 읽음
    bData = InPortByte( RTC_CMOSDATA );
    *pbSecond = RTC_BCDTOBINARY( bData );
    UnlockForSpinLock( &gs_stRTCLock );
}

/**
 *  CMOS 메모리에서 RTC 컨트롤러가 저장한 현재 일자를 읽음
 *
 *  입력   : 없음
 *  출력   : pwYear (WORD*) - 연도 (2000 + 두 자리)
 *           pbMonth (BYTE*) - 월 (1~12)
 *           pbDayOfMonth (BYTE*) - 일 (1~31)
 *           pbDayOfWeek (BYTE*) - 요일 (1 = 일요일 ... 7 = 토요일)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetLocalTime() → ReadRTCDate()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ReadRTCDate()
 *  호출하는 곳 : ShowDateAndTime(), DriverNtos_Initialize(), VFS_Now(), Notify_Task(), ProcessSystemCall(), w32_GetLocalTime(), w32_GetSystemTimeAsFileTime()
 *  호출하는 함수 : LockRTC(), OutPortByte, InPortByte, UnlockForSpinLock()
 */
void ReadRTCDate( WORD* pwYear, BYTE* pbMonth, BYTE* pbDayOfMonth, 
                   BYTE* pbDayOfWeek )
{
    BYTE bData;

    LockRTC();
    
    // CMOS 메모리 어드레스 레지스터(포트 0x70)에 연도를 저장하는 레지스터 지정
    OutPortByte( RTC_CMOSADDRESS, RTC_ADDRESS_YEAR );
    // CMOS 데이터 레지스터(포트 0x71)에서 연도를 읽음
    bData = InPortByte( RTC_CMOSDATA );
    *pwYear = RTC_BCDTOBINARY( bData ) + 2000;
    
    // CMOS 메모리 어드레스 레지스터(포트 0x70)에 월을 저장하는 레지스터 지정
    OutPortByte( RTC_CMOSADDRESS, RTC_ADDRESS_MONTH );
    // CMOS 데이터 레지스터(포트 0x71)에서 월을 읽음
    bData = InPortByte( RTC_CMOSDATA );
    *pbMonth = RTC_BCDTOBINARY( bData );
    
    // CMOS 메모리 어드레스 레지스터(포트 0x70)에 일을 저장하는 레지스터 지정
    OutPortByte( RTC_CMOSADDRESS, RTC_ADDRESS_DAYOFMONTH );
    // CMOS 데이터 레지스터(포트 0x71)에서 일을 읽음
    bData = InPortByte( RTC_CMOSDATA );
    *pbDayOfMonth = RTC_BCDTOBINARY( bData );
    
    // CMOS 메모리 어드레스 레지스터(포트 0x70)에 요일을 저장하는 레지스터 지정
    OutPortByte( RTC_CMOSADDRESS, RTC_ADDRESS_DAYOFWEEK );
    // CMOS 데이터 레지스터(포트 0x71)에서 요일을 읽음
    bData = InPortByte( RTC_CMOSDATA );
    *pbDayOfWeek = RTC_BCDTOBINARY( bData );
    UnlockForSpinLock( &gs_stRTCLock );
}

/**
 *  요일 값을 이용해서 해당 요일의 문자열을 반환
 *
 *  입력   : bDayOfWeek (BYTE) - 요일 (1~7)
 *  반환   : char* - 영어 요일 이름. 범위를 벗어나면 "Error"
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowDateAndTime() → ConvertDayOfWeekToString()
 *  호출하는 곳 : ShowDateAndTime()
 */
char* ConvertDayOfWeekToString( BYTE bDayOfWeek )
{
    static char* vpcDayOfWeekString[ 8 ] = { "Error", "Sunday", "Monday", 
            "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
    
    // 요일 범위가 넘어가면 에러를 반환
    if( bDayOfWeek >= 8 )
    {
        return vpcDayOfWeekString[ 0 ];
    }
    
    // 요일을 반환
    return vpcDayOfWeekString[ bDayOfWeek ];
}
