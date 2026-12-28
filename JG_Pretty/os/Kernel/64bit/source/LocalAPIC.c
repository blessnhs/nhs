/**
 *  file    LocalAPIC.c
 *  date    2009/06/28
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   로컬 APIC(Local APIC)에 관련된 소스 파일
 */
/**
 *  파일 : LocalAPIC.c
 *
 *  전체 기능 : 코어마다 있는 로컬 APIC 제어 (인터럽트 받기, 끝 신호, 다른 코어에 인터럽트 보내기)
 *    두 가지 방식을 모두 지원한다
 *      - xAPIC  : 메모리 주소(보통 0xFEE00000)의 레지스터를 읽고 쓴다
 *      - x2APIC : MSR로 읽고 쓴다. 코어가 많은 PC나 펌웨어가 미리 켜 둔 경우다. 이때는 메모리 방식이 동작하지 않는다
 *    함수마다 IsX2APICEnabled()로 확인하고 알맞은 쪽을 쓴다
 *
 *  이 파일을 쓰는 곳 : Main.c, MultiProcessor.c, DebugLog.c, SettingsApp.c, IOAPIC.c, InterruptHandler.c
 */
#include "LocalAPIC.h"
#include "MPConfigurationTable.h"
#include "ACPI.h"

/**
 *  MSR 읽기 (64비트로 합쳐서)
 *
 *  입력   : msr (DWORD) - MSR 번호
 *  반환   : QWORD - MSR 값
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → ReadLocalAPICHardwareID() → lapic_rdmsr()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → SendEOI() → SendEOIToLocalAPIC() → IsX2APICEnabled() → lapic_rdmsr()
 *  호출하는 곳 : IsX2APICEnabled(), ReadLocalAPICHardwareID(), EnableSoftwareLocalAPIC(), InitializeLocalVectorTable()
 */
static inline QWORD lapic_rdmsr( DWORD msr )
{
    DWORD lo, hi;
    __asm__ volatile( "rdmsr" : "=a"( lo ), "=d"( hi ) : "c"( msr ) );
    // [비트] 상위 32비트(EDX)를 32칸 밀고 하위 32비트(EAX)를 합친다
    return ( ( QWORD ) hi << 32 ) | ( QWORD ) lo;
}

/**
 *  MSR 쓰기
 *
 *  입력   : msr (DWORD) - MSR 번호
 *           val (QWORD) - 쓸 값 (64비트)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → EnableSoftwareLocalAPIC() → lapic_wrmsr()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → SendEOI() → SendEOIToLocalAPIC() → lapic_wrmsr()
 *  호출하는 곳 : SendLocalAPICICRBroadcast(), EnableSoftwareLocalAPIC(), SendEOIToLocalAPIC(), SetTaskPriority(), InitializeLocalVectorTable()
 */
static inline void lapic_wrmsr( DWORD msr, QWORD val )
{
    // [비트] 아래 32비트만 남긴다 (EAX에 들어갈 값)
    DWORD lo = ( DWORD ) ( val & 0xFFFFFFFFULL );
    // [비트] 위 32비트를 아래로 옮긴다 (EDX에 들어갈 값)
    DWORD hi = ( DWORD ) ( val >> 32 );
    __asm__ volatile( "wrmsr" : : "c"( msr ), "a"( lo ), "d"( hi ) );
}

/**
 *  x2APIC 모드인가
 *
 *  입력   : 없음
 *  반환   : BOOL - x2APIC이 켜져 있으면 TRUE
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → ReadLocalAPICHardwareID() → IsX2APICEnabled()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → SendEOI() → SendEOIToLocalAPIC() → IsX2APICEnabled()
 *  호출하는 곳 : ReadLocalAPICHardwareID(), SendLocalAPICICRBroadcast(), EnableSoftwareLocalAPIC(), SendEOIToLocalAPIC(), SetTaskPriority(), InitializeLocalVectorTable(), DebugLog_Init(), WakeUpApplicationProcessor(), DrawSettingsUI()
 *  호출하는 함수 : lapic_rdmsr()
 */
BOOL IsX2APICEnabled( void )
{
    // [비트] IA32_APIC_BASE MSR의 비트 10(EXTD)만 골라 본다
    return ( ( lapic_rdmsr( IA32_APIC_BASE_MSR ) & IA32_APIC_BASE_EXTD_BIT ) != 0 ) ? TRUE : FALSE;
}

/**
 *  이 코어의 하드웨어 APIC ID 읽기
 *
 *  기능   : 커널이 쓰는 코어 번호(0, 1, 2 ...)와 다르다. 번호가 건너뛰는 CPU가 많다
 *  입력   : 없음
 *  반환   : DWORD - APIC ID (xAPIC은 8비트, x2APIC은 32비트)
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → ReadLocalAPICHardwareID()
 *  호출하는 곳 : MainForApplicationProcessor(), GetHardwareAPICID(), StartUpApplicationProcessor()
 *  호출하는 함수 : IsX2APICEnabled(), lapic_rdmsr(), GetLocalAPICBaseAddress()
 */
DWORD ReadLocalAPICHardwareID( void )
{
    if( IsX2APICEnabled() )
    {
        return ( DWORD ) lapic_rdmsr( X2APIC_MSR_APICID );
    }
    QWORD qwBase = GetLocalAPICBaseAddress();
    if( qwBase == 0 )
    {
        return 0;
    }
    // [비트] xAPIC에서는 ID가 레지스터의 위 8비트(31~24)에 있다
    return ( *( volatile DWORD* ) ( qwBase + APIC_REGISTER_APICID ) ) >> 24;
}

/**
 *  다른 코어에 인터럽트(IPI) 보내기
 *
 *  기능   : ICR 레지스터에 명령을 쓴다. AP를 깨우는 INIT, SIPI가 이 함수로 나간다
 *  입력   : dwLowFlags (DWORD) - ICR의 아래 32비트 (대상, 전달 방식, 벡터)
 *  반환   : BOOL - 보냈으면 TRUE, 로컬 APIC이 없으면 FALSE
 *  콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode() → StartUpApplicationProcessor() → WakeUpApplicationProcessor() → SendLocalAPICICRBroadcast()
 *  호출하는 곳 : WakeUpApplicationProcessor()
 *  호출하는 함수 : IsX2APICEnabled(), lapic_wrmsr(), GetLocalAPICBaseAddress()
 */
BOOL SendLocalAPICICRBroadcast( DWORD dwLowFlags )
{
    if( IsX2APICEnabled() )
    {
        lapic_wrmsr( X2APIC_MSR_ICR, ( QWORD ) dwLowFlags );
        return TRUE;
    }
    QWORD qwBase = GetLocalAPICBaseAddress();
    if( qwBase == 0 )
    {
        return FALSE;
    }
    *( volatile DWORD* ) ( qwBase + APIC_REGISTER_ICR_LOWER ) = dwLowFlags;
    return TRUE;
}

/**
 *  로컬 APIC의 메모리 맵 I/O 어드레스를 반환
 *
 *  기능   : ACPI(MADT)의 값, MP 설정 테이블의 값, 기본값 0xFEE00000 순서로 찾는다
 *  입력   : 없음
 *  반환   : QWORD - 로컬 APIC 레지스터의 물리 주소
 *  콜스택 : 부트로더 → START → Main() → GetLocalAPICBaseAddress()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → SendEOI() → SendEOIToLocalAPIC() → GetLocalAPICBaseAddress()
 *  호출하는 곳 : ReadLocalAPICHardwareID(), SendLocalAPICICRBroadcast(), EnableSoftwareLocalAPIC(), SendEOIToLocalAPIC(), SetTaskPriority(), InitializeLocalVectorTable(), InitializeIORedirectionTable(), Main(), WakeUpApplicationProcessor()
 *  호출하는 함수 : IsACPIAvailable(), GetACPIInfo(), kGetMPConfigurationManager()
 */
QWORD GetLocalAPICBaseAddress( void )
{
    MPCONFIGURATIONTABLEHEADER* pstMPHeader;

    if( IsACPIAvailable() == TRUE )
    {
        return GetACPIInfo()->qwLocalAPICAddress;
    }
    
    // MP 설정 테이블 헤더에 저장된 로컬 APIC의 메모리 맵 I/O 어드레스를 사용
    pstMPHeader = kGetMPConfigurationManager()->pstMPConfigurationTableHeader;
    if( pstMPHeader == NULL )
    {
        return 0xFEE00000ULL;
    }
    return pstMPHeader->dwMemoryMapIOAddressOfLocalAPIC;
}

/**
 *  의사 인터럽트 벡터 레지스터(Spurious Interrupt Vector Register)에 있는
 *
 *  기능   : APIC 소프트웨어 활성/비활성 필드를 1로 설정하여 로컬 APIC를 활성화함
 *           SVR 레지스터의 비트 8을 켠다. xAPIC에서는 LDR, DFR도 설정해 모든 코어로 보내는 방송(0xFF)을 받을 수 있게 한다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → EnableSoftwareLocalAPIC()
 *  호출하는 곳 : MainForApplicationProcessor(), kChangeToMultiCoreMode(), StartUpApplicationProcessor()
 *  호출하는 함수 : IsX2APICEnabled(), lapic_rdmsr(), lapic_wrmsr(), GetLocalAPICBaseAddress()
 */
void EnableSoftwareLocalAPIC( void )
{
    if( IsX2APICEnabled() )
    {
        QWORD svr = lapic_rdmsr( X2APIC_MSR_SVR );
        // [비트] SVR의 비트 8(APIC 소프트웨어 활성화)만 켠다
        lapic_wrmsr( X2APIC_MSR_SVR, svr | 0x100ULL );
        return;
    }

    QWORD qwLocalAPICBaseAddress = GetLocalAPICBaseAddress();
    
    // Flat Logical Destination 모드 설정 (I/O APIC Logical Broadcast 0xFF 수신용)
    *( volatile DWORD* ) ( qwLocalAPICBaseAddress + APIC_REGISTER_DFR ) = 0xFFFFFFFF;
    *( volatile DWORD* ) ( qwLocalAPICBaseAddress + APIC_REGISTER_LDR ) = 0xFF000000;

    // 의사 인터럽트 벡터 레지스터(Spurious Interrupt Vector Register, 0xFEE000F0)의 
    // APIC 소프트웨어 활성/비활성 필드(비트 8)를 1로 설정해서 로컬 APIC를 활성화
    // [비트] SVR의 비트 8만 켜고 나머지(가짜 인터럽트 벡터)는 그대로 둔다
    *( volatile DWORD* ) ( qwLocalAPICBaseAddress + APIC_REGISTER_SVR ) |= 0x100;
}

/**
 *  로컬 APIC에 EOI(End of Interrupt)를 전송
 *
 *  기능   : 인터럽트 처리를 마쳤음을 알린다. 보내지 않으면 같은 우선순위 이하의 인터럽트가 더 오지 않는다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → SendEOI() → SendEOIToLocalAPIC()
 *  호출하는 곳 : SendEOI()
 *  호출하는 함수 : IsX2APICEnabled(), lapic_wrmsr(), GetLocalAPICBaseAddress()
 */
void SendEOIToLocalAPIC( void )
{
    if( IsX2APICEnabled() )
    {
        lapic_wrmsr( X2APIC_MSR_EOI, 0 );
        return;
    }

    QWORD qwLocalAPICBaseAddress = GetLocalAPICBaseAddress();
    *( volatile DWORD* ) ( qwLocalAPICBaseAddress + APIC_REGISTER_EOI ) = 0;
}

/**
 *  태스크 우선 순위 레지스터(Task Priority Register) 설정
 *
 *  입력   : bPriority (BYTE) - 이 값보다 우선순위가 낮은 인터럽트는 막힌다. 0이면 모두 받는다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → SetTaskPriority()
 *  호출하는 곳 : MainForApplicationProcessor(), kChangeToMultiCoreMode()
 *  호출하는 함수 : IsX2APICEnabled(), lapic_wrmsr(), GetLocalAPICBaseAddress()
 */
void SetTaskPriority( BYTE bPriority )
{
    if( IsX2APICEnabled() )
    {
        lapic_wrmsr( X2APIC_MSR_TPR, ( QWORD ) bPriority );
        return;
    }

    QWORD qwLocalAPICBaseAddress = GetLocalAPICBaseAddress();
    *( volatile DWORD* ) ( qwLocalAPICBaseAddress + APIC_REGISTER_TASKPRIORITY ) = bPriority;
}

/**
 *  로컬 벡터 테이블 초기화
 *
 *  기능   : 타이머, LINT0, 오류, 성능 카운터, 온도 인터럽트를 막고 LINT1만 NMI로 받는다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → InitializeLocalVectorTable()
 *  호출하는 곳 : MainForApplicationProcessor(), kChangeToMultiCoreMode()
 *  호출하는 함수 : IsX2APICEnabled(), lapic_wrmsr(), lapic_rdmsr(), GetLocalAPICBaseAddress()
 */
void InitializeLocalVectorTable( void )
{
    if( IsX2APICEnabled() )
    {
        // [비트] 마스크 비트(비트 16)만 켜서 타이머 인터럽트를 막는다
        lapic_wrmsr( X2APIC_MSR_LVT_TIMER,   lapic_rdmsr( X2APIC_MSR_LVT_TIMER ) | APIC_INTERRUPT_MASK );
        // [비트] LINT0(예전 PIC 연결선)을 막는다
        lapic_wrmsr( X2APIC_MSR_LVT_LINT0,   lapic_rdmsr( X2APIC_MSR_LVT_LINT0 ) | APIC_INTERRUPT_MASK );
        // [비트] LINT1은 엣지 트리거, 1일 때 활성, NMI로 받게 한다
        lapic_wrmsr( X2APIC_MSR_LVT_LINT1,   APIC_TRIGGERMODE_EDGE | APIC_POLARITY_ACTIVEHIGH | APIC_DELIVERYMODE_NMI );
        // [비트] 오류 인터럽트를 막는다
        lapic_wrmsr( X2APIC_MSR_LVT_ERROR,   lapic_rdmsr( X2APIC_MSR_LVT_ERROR ) | APIC_INTERRUPT_MASK );
        // [비트] 성능 카운터 인터럽트를 막는다
        lapic_wrmsr( X2APIC_MSR_LVT_PMC,     lapic_rdmsr( X2APIC_MSR_LVT_PMC ) | APIC_INTERRUPT_MASK );
        // [비트] 온도 인터럽트를 막는다
        lapic_wrmsr( X2APIC_MSR_LVT_THERMAL, lapic_rdmsr( X2APIC_MSR_LVT_THERMAL ) | APIC_INTERRUPT_MASK );
        return;
    }

    QWORD qwLocalAPICBaseAddress = GetLocalAPICBaseAddress();

    // [비트] xAPIC : 마스크 비트(비트 16)를 켜서 막는다. 아래 레지스터들도 같다
    *( volatile DWORD* ) ( qwLocalAPICBaseAddress + APIC_REGISTER_TIMER ) |= APIC_INTERRUPT_MASK;
    *( volatile DWORD* ) ( qwLocalAPICBaseAddress + APIC_REGISTER_LINT0 ) |= APIC_INTERRUPT_MASK;
    *( volatile DWORD* ) ( qwLocalAPICBaseAddress + APIC_REGISTER_LINT1 ) = APIC_TRIGGERMODE_EDGE | 
        APIC_POLARITY_ACTIVEHIGH | APIC_DELIVERYMODE_NMI;
    // [비트] APIC_INTERRUPT_MASK 표시를 켠다 (다른 비트는 그대로)
    *( volatile DWORD* ) ( qwLocalAPICBaseAddress + APIC_REGISTER_ERROR ) |= APIC_INTERRUPT_MASK;
    *( volatile DWORD* ) ( qwLocalAPICBaseAddress + 
            APIC_REGISTER_PERFORMANCEMONITORINGCOUNTER ) |= APIC_INTERRUPT_MASK;
    // [비트] 막기 비트(MASK)를 1로 하여 온도 센서 인터럽트를 받지 않는다
    *( volatile DWORD* ) ( qwLocalAPICBaseAddress + APIC_REGISTER_THERMALSENSOR ) |= 
        APIC_INTERRUPT_MASK;
}
