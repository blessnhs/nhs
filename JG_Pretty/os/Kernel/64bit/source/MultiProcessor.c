/**
 *  file    MultiProcessor.c
 *  date    2009/06/29
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   멀티 프로세서 또는 멀티코어 프로세서에 관련된 소스 파일
 */

#include "MultiProcessor.h"
#include "MPConfigurationTable.h"
#include "AssemblyUtility.h"
#include "LocalAPIC.h"
#include "Descriptor.h"
#include "DynamicMemory.h"
#include "PIT.h"
#include "Utility.h"

// 활성화된 Application Processor의 개수
volatile int g_iWakeUpApplicationProcessorCount = 0;
// APIC ID 레지스터의 어드레스 (레거시 참조 호환)
volatile QWORD g_qwAPICIDAddress = 0;

// EntryPoint.s에서 AP 코어가 참조하는 순차 슬롯 배정 / 동적 스택 풀 / 초과 코어 파킹 변수
volatile DWORD g_dwNextCoreSlot = 1;
volatile DWORD g_dwMaxBootableCores = 1;
volatile QWORD g_qwAPStackBase = 0;
volatile DWORD g_dwParkedCoreCount = 0;

static volatile BOOL  gs_bCoreIndexReady = FALSE;
static volatile BYTE  gs_vbOnlineCoreMask[ MAXPROCESSORCOUNT ] = { 0 };
static volatile DWORD gs_vdwCoreToHwAPIC[ MAXPROCESSORCOUNT ] = { 0 };
static volatile QWORD gs_qwAPISTBase = 0;

static inline WORD mp_read_tr( void )
{
    WORD wTR = 0;
    __asm__ volatile( "str %0" : "=r"( wTR ) );
    return wTR;
}

void SetCoreIndexReady( BOOL bReady )
{
    __atomic_store_n( &gs_bCoreIndexReady, bReady ? TRUE : FALSE, __ATOMIC_RELEASE );
}

void RegisterCoreAPICMapping( WORD wCoreIndex, DWORD dwHwAPICID )
{
    if( wCoreIndex < MAXPROCESSORCOUNT )
    {
        __atomic_store_n( &gs_vdwCoreToHwAPIC[ wCoreIndex ], dwHwAPICID, __ATOMIC_RELEASE );
    }
}

DWORD GetHardwareAPICIDOfCore( WORD wCoreIndex )
{
    if( wCoreIndex >= MAXPROCESSORCOUNT )
    {
        return 0;
    }
    return __atomic_load_n( &gs_vdwCoreToHwAPIC[ wCoreIndex ], __ATOMIC_ACQUIRE );
}

DWORD GetHardwareAPICID( void )
{
    return ReadLocalAPICHardwareID();
}

void RegisterOnlineAPICID( WORD wCoreIndex )
{
    if( wCoreIndex < MAXPROCESSORCOUNT )
    {
        __atomic_store_n( &gs_vbOnlineCoreMask[ wCoreIndex ], 1, __ATOMIC_RELEASE );
    }
}

BOOL IsOnlineAPICID( WORD wCoreIndex )
{
    if( wCoreIndex >= MAXPROCESSORCOUNT )
    {
        return FALSE;
    }
    return __atomic_load_n( &gs_vbOnlineCoreMask[ wCoreIndex ], __ATOMIC_ACQUIRE ) ? TRUE : FALSE;
}

int GetOnlineProcessorCount( void )
{
    int i, iCount = 0;
    for( i = 0 ; i < MAXPROCESSORCOUNT ; i++ )
    {
        if( __atomic_load_n( &gs_vbOnlineCoreMask[ i ], __ATOMIC_ACQUIRE ) )
        {
            iCount++;
        }
    }
    return ( iCount > 0 ) ? iCount : 1;
}

WORD GetOnlineAPICIDByIndex( int iIndex )
{
    int i, iSeen = 0;
    if( iIndex < 0 )
    {
        return 0;
    }
    for( i = 0 ; i < MAXPROCESSORCOUNT ; i++ )
    {
        if( __atomic_load_n( &gs_vbOnlineCoreMask[ i ], __ATOMIC_ACQUIRE ) )
        {
            if( iSeen == iIndex )
            {
                return ( WORD ) i;
            }
            iSeen++;
        }
    }
    return 0;
}

DWORD GetParkedCoreCount( void )
{
    return __atomic_load_n( &g_dwParkedCoreCount, __ATOMIC_ACQUIRE );
}

DWORD GetMaxBootableCores( void )
{
    return __atomic_load_n( &g_dwMaxBootableCores, __ATOMIC_ACQUIRE );
}

/**
 *  AP 코어용 커널 스택(코어당 32KB)과 IST1 인터럽트 스택(코어당 16KB)을 동적 할당한다.
 *  RAM이 부족할 경우 할당 가능한 코어 수로 안전하게 낮추고, 초과 코어는 EntryPoint.s에서 HLT 파킹된다.
 */
static void PrepareApplicationProcessorStacks( int iDetectedCount )
{
    int iTarget = iDetectedCount;
    if( iTarget < 1 ) iTarget = 1;
    if( iTarget > MAXPROCESSORCOUNT ) iTarget = MAXPROCESSORCOUNT;

    g_dwNextCoreSlot = 1;
    g_dwParkedCoreCount = 0;
    g_qwAPStackBase = 0;
    gs_qwAPISTBase = 0;

    if( iTarget <= 1 )
    {
        g_dwMaxBootableCores = 1;
        return;
    }

    // 동적 메모리의 절반을 넘지 않는 범위에서 AP 스택(32KB) + IST1(16KB) 할당
    while( iTarget > 1 )
    {
        QWORD qwAPCount = ( QWORD ) ( iTarget - 1 );
        QWORD qwStackBytes = qwAPCount * ( QWORD ) AP_CORE_STACK_SIZE;
        QWORD qwISTBytes   = qwAPCount * ( QWORD ) AP_CORE_IST_SIZE;
        BYTE* pbStacks = ( BYTE* ) AllocateMemory( qwStackBytes );
        if( pbStacks != NULL )
        {
            BYTE* pbISTs = ( BYTE* ) AllocateMemory( qwISTBytes );
            if( pbISTs != NULL )
            {
                int c;
                g_qwAPStackBase = ( QWORD ) pbStacks;
                gs_qwAPISTBase  = ( QWORD ) pbISTs;
                for( c = 1 ; c < iTarget ; c++ )
                {
                    QWORD qwISTTop = ( QWORD ) pbISTs + ( ( QWORD ) c * ( QWORD ) AP_CORE_IST_SIZE );
                    SetCoreISTAddress( ( WORD ) c, qwISTTop );
                }
                g_dwMaxBootableCores = ( DWORD ) iTarget;
                return;
            }
            FreeMemory( pbStacks );
        }
        // RAM이 작으면 코어 한도를 단계적으로 낮춰 안전 부팅 보장 (나머지 코어는 자동 파킹)
        iTarget = 1 + ( ( iTarget - 1 ) / 2 );
    }

    g_dwMaxBootableCores = 1;
}

/**
 *  로컬 APIC를 활성화하고 AP(Application Processor)를 활성화
 */
BOOL StartUpApplicationProcessor( void )
{
    // MP/ACPI 설정 테이블 분석
    if( AnalysisMPConfigurationTable() == FALSE )
    {
        return FALSE;
    }

    // BSP(코어 0)의 실제 하드웨어 APIC ID 매핑 등록
    RegisterCoreAPICMapping( 0, ReadLocalAPICHardwareID() );
    
    // 모든 프로세서에서 로컬 APIC를 사용하도록 활성화
    EnableGlobalLocalAPIC();
    
    // BSP(Bootstrap Processor)의 로컬 APIC를 활성화
    EnableSoftwareLocalAPIC();    
    
    // AP를 깨움
    if( WakeUpApplicationProcessor() == FALSE )
    {
        return FALSE;
    }
    
    return TRUE;
}

/**
 *  AP(Application Processor)를 활성화
 */
static BOOL WakeUpApplicationProcessor( void )
{
    MPCONFIGRUATIONMANAGER* pstMPManager;
    QWORD qwLocalAPICBaseAddress;
    BOOL bInterruptFlag;
    int i;
    int iDetectedCount;

    // 인터럽트를 불가로 설정
    bInterruptFlag = SetInterruptFlag( FALSE );

    pstMPManager = kGetMPConfigurationManager();
    qwLocalAPICBaseAddress = GetLocalAPICBaseAddress();
    g_qwAPICIDAddress = qwLocalAPICBaseAddress + APIC_REGISTER_APICID;

    iDetectedCount = GetProcessorCount();
    if( iDetectedCount <= 1 )
    {
        g_dwMaxBootableCores = 1;
        SetInterruptFlag( bInterruptFlag );
        return TRUE;
    }

    // AP 깨우기 전에 코어별 전용 스택(32KB)과 IST1(16KB)을 준비
    PrepareApplicationProcessorStacks( iDetectedCount );
    if( g_dwMaxBootableCores <= 1 )
    {
        SetInterruptFlag( bInterruptFlag );
        return TRUE;
    }
    
    //--------------------------------------------------------------------------
    // 초기화(INIT) IPI 전송 (xAPIC MMIO 및 x2APIC MSR 모두 지원)
    //--------------------------------------------------------------------------
    SendLocalAPICICRBroadcast(
        APIC_DESTINATIONSHORTHAND_ALLEXCLUDINGSELF | APIC_TRIGGERMODE_EDGE |
        APIC_LEVEL_ASSERT | APIC_DESTINATIONMODE_PHYSICAL | APIC_DELIVERYMODE_INIT );
    
    // PIT를 직접 제어하여 10ms 동안 대기
    WaitUsingDirectPIT( MSTOCOUNT( 10 ) );
        
    if( !IsX2APICEnabled() &&
        ( *( volatile DWORD* ) ( qwLocalAPICBaseAddress + APIC_REGISTER_ICR_LOWER ) &
          APIC_DELIVERYSTATUS_PENDING ) )
    {
        InitializePIT( MSTOCOUNT( 1 ), TRUE );
        SetInterruptFlag( bInterruptFlag );
        return FALSE;
    }
    
    //--------------------------------------------------------------------------
    // 시작(Start Up) IPI 전송, 2회 반복 전송함 (벡터 0x10 = 0x10000)
    //--------------------------------------------------------------------------
    for( i = 0 ; i < 2 ; i++ )
    {
        SendLocalAPICICRBroadcast(
            APIC_DESTINATIONSHORTHAND_ALLEXCLUDINGSELF | APIC_TRIGGERMODE_EDGE |
            APIC_LEVEL_ASSERT | APIC_DESTINATIONMODE_PHYSICAL |
            APIC_DELIVERYMODE_STARTUP | 0x10 );
        
        WaitUsingDirectPIT( USTOCOUNT( 200 ) );
            
        if( !IsX2APICEnabled() &&
            ( *( volatile DWORD* ) ( qwLocalAPICBaseAddress + APIC_REGISTER_ICR_LOWER ) &
              APIC_DELIVERYSTATUS_PENDING ) )
        {
            InitializePIT( MSTOCOUNT( 1 ), TRUE );
            SetInterruptFlag( bInterruptFlag );
            return FALSE;
        }
    }
    
    // 타이머 인터럽트가 1초에 1000번 발생하도록 재설정
    InitializePIT( MSTOCOUNT( 1 ), TRUE );
    
    // 인터럽트 플래그를 복원
    SetInterruptFlag( bInterruptFlag );
    
    // 허용된 Application Processor가 모두 깨어날 때까지 대기 (5ms 단위 폴링으로 빠른 부팅)
    {
        int iExpectedAPs = ( int ) g_dwMaxBootableCores - 1, iAwake = 0, iQuiet = 0;
        for( i = 0 ; i < 400 ; i++ )
        {
            if( __atomic_load_n( &g_iWakeUpApplicationProcessorCount, __ATOMIC_ACQUIRE ) >= iExpectedAPs )
            {
                break;
            }
            // 켤 수 없는 코어를 끝까지 기다리지 않는다: 0.2초 동안 더 깨어난 코어가 없으면 계속 진행
            // (더 늦게 깨어난 코어도 그대로 동작한다)
            if( iAwake != __atomic_load_n( &g_iWakeUpApplicationProcessorCount, __ATOMIC_ACQUIRE ) )
            {
                iAwake = __atomic_load_n( &g_iWakeUpApplicationProcessorCount, __ATOMIC_ACQUIRE );
                iQuiet = 0;
            }
            else if( ++iQuiet >= 40 && iAwake > 0 )
            {
                break;
            }
            Sleep( 5 );
        }
    }
    return TRUE;
}

/**
 *  현재 CPU의 순차 논리 코어 인덱스(0 .. MAXPROCESSORCOUNT-1)를 O(1)로 반환
 *  (LoadTR 이후 TR = GDT_TSSSEGMENT + coreIndex * 16 이므로 str 명령 1회로 정확히 복원)
 */
WORD GetAPICID( void )
{
    if( __atomic_load_n( &gs_bCoreIndexReady, __ATOMIC_ACQUIRE ) == FALSE )
    {
        return 0;
    }
    WORD wTR = mp_read_tr();
    if( wTR < GDT_TSSSEGMENT )
    {
        return 0;
    }
    WORD wCoreIndex = ( WORD ) ( ( wTR - GDT_TSSSEGMENT ) >> 4 );
    if( wCoreIndex >= MAXPROCESSORCOUNT )
    {
        return 0;
    }
    return wCoreIndex;
}
