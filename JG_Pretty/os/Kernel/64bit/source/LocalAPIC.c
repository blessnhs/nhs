/**
 *  file    LocalAPIC.c
 *  date    2009/06/28
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   로컬 APIC(Local APIC)에 관련된 소스 파일
 */
#include "LocalAPIC.h"
#include "MPConfigurationTable.h"
#include "ACPI.h"

static inline QWORD lapic_rdmsr( DWORD msr )
{
    DWORD lo, hi;
    __asm__ volatile( "rdmsr" : "=a"( lo ), "=d"( hi ) : "c"( msr ) );
    return ( ( QWORD ) hi << 32 ) | ( QWORD ) lo;
}

static inline void lapic_wrmsr( DWORD msr, QWORD val )
{
    DWORD lo = ( DWORD ) ( val & 0xFFFFFFFFULL );
    DWORD hi = ( DWORD ) ( val >> 32 );
    __asm__ volatile( "wrmsr" : : "c"( msr ), "a"( lo ), "d"( hi ) );
}

BOOL IsX2APICEnabled( void )
{
    return ( ( lapic_rdmsr( IA32_APIC_BASE_MSR ) & IA32_APIC_BASE_EXTD_BIT ) != 0 ) ? TRUE : FALSE;
}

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
    return ( *( volatile DWORD* ) ( qwBase + APIC_REGISTER_APICID ) ) >> 24;
}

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
 *  APIC 소프트웨어 활성/비활성 필드를 1로 설정하여 로컬 APIC를 활성화함
 */
void EnableSoftwareLocalAPIC( void )
{
    if( IsX2APICEnabled() )
    {
        QWORD svr = lapic_rdmsr( X2APIC_MSR_SVR );
        lapic_wrmsr( X2APIC_MSR_SVR, svr | 0x100ULL );
        return;
    }

    QWORD qwLocalAPICBaseAddress = GetLocalAPICBaseAddress();
    
    // Flat Logical Destination 모드 설정 (I/O APIC Logical Broadcast 0xFF 수신용)
    *( volatile DWORD* ) ( qwLocalAPICBaseAddress + APIC_REGISTER_DFR ) = 0xFFFFFFFF;
    *( volatile DWORD* ) ( qwLocalAPICBaseAddress + APIC_REGISTER_LDR ) = 0xFF000000;

    // 의사 인터럽트 벡터 레지스터(Spurious Interrupt Vector Register, 0xFEE000F0)의 
    // APIC 소프트웨어 활성/비활성 필드(비트 8)를 1로 설정해서 로컬 APIC를 활성화
    *( volatile DWORD* ) ( qwLocalAPICBaseAddress + APIC_REGISTER_SVR ) |= 0x100;
}

/**
 *  로컬 APIC에 EOI(End of Interrupt)를 전송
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

/*
 *  태스크 우선 순위 레지스터(Task Priority Register) 설정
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
 */
void InitializeLocalVectorTable( void )
{
    if( IsX2APICEnabled() )
    {
        lapic_wrmsr( X2APIC_MSR_LVT_TIMER,   lapic_rdmsr( X2APIC_MSR_LVT_TIMER ) | APIC_INTERRUPT_MASK );
        lapic_wrmsr( X2APIC_MSR_LVT_LINT0,   lapic_rdmsr( X2APIC_MSR_LVT_LINT0 ) | APIC_INTERRUPT_MASK );
        lapic_wrmsr( X2APIC_MSR_LVT_LINT1,   APIC_TRIGGERMODE_EDGE | APIC_POLARITY_ACTIVEHIGH | APIC_DELIVERYMODE_NMI );
        lapic_wrmsr( X2APIC_MSR_LVT_ERROR,   lapic_rdmsr( X2APIC_MSR_LVT_ERROR ) | APIC_INTERRUPT_MASK );
        lapic_wrmsr( X2APIC_MSR_LVT_PMC,     lapic_rdmsr( X2APIC_MSR_LVT_PMC ) | APIC_INTERRUPT_MASK );
        lapic_wrmsr( X2APIC_MSR_LVT_THERMAL, lapic_rdmsr( X2APIC_MSR_LVT_THERMAL ) | APIC_INTERRUPT_MASK );
        return;
    }

    QWORD qwLocalAPICBaseAddress = GetLocalAPICBaseAddress();

    *( volatile DWORD* ) ( qwLocalAPICBaseAddress + APIC_REGISTER_TIMER ) |= APIC_INTERRUPT_MASK;
    *( volatile DWORD* ) ( qwLocalAPICBaseAddress + APIC_REGISTER_LINT0 ) |= APIC_INTERRUPT_MASK;
    *( volatile DWORD* ) ( qwLocalAPICBaseAddress + APIC_REGISTER_LINT1 ) = APIC_TRIGGERMODE_EDGE | 
        APIC_POLARITY_ACTIVEHIGH | APIC_DELIVERYMODE_NMI;
    *( volatile DWORD* ) ( qwLocalAPICBaseAddress + APIC_REGISTER_ERROR ) |= APIC_INTERRUPT_MASK;
    *( volatile DWORD* ) ( qwLocalAPICBaseAddress + 
            APIC_REGISTER_PERFORMANCEMONITORINGCOUNTER ) |= APIC_INTERRUPT_MASK;
    *( volatile DWORD* ) ( qwLocalAPICBaseAddress + APIC_REGISTER_THERMALSENSOR ) |= 
        APIC_INTERRUPT_MASK;
}
