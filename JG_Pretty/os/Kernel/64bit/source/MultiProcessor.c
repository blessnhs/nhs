/**
 *  file    MultiProcessor.c
 *  date    2009/06/29
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   멀티 프로세서 또는 멀티코어 프로세서에 관련된 소스 파일
 */
/**
 *  파일 : MultiProcessor.c
 *
 *  전체 기능 : 여러 코어를 깨우고 코어 번호를 관리하는 파일
 *    AP를 깨우는 순서 (WakeUpApplicationProcessor)
 *      코어별 스택 준비 → INIT IPI → 10ms 대기 → SIPI(벡터 0x10) 두 번 → 깨어난 코어 수 기다리기
 *      AP는 0x10000의 트램펄린 → EntryPoint.s → MainForApplicationProcessor() 순서로 들어온다
 *
 *    코어 번호는 깨어난 순서대로 0, 1, 2 ...이고(0이 BSP), 하드웨어 APIC ID와는 다르다. 둘의 관계는
 *    gs_vdwCoreToHwAPIC에 있다. 지금 코어의 번호는 TR 레지스터(코어마다 다른 TSS)에서 바로 구한다
 *
 *  이 파일을 쓰는 곳 : Task.c, DebugLog.c, InterruptHandler.c, ConsoleShell.c, Main.c, WIN32/Win32API.c, Synchronization.c, WIN32/PELoader.c, SettingsApp.c, DriverKernel.c 외 13곳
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

/**
 *  TR 레지스터 읽기
 *
 *  입력   : 없음
 *  반환   : WORD - 지금 코어의 TSS 셀렉터
 *  콜스택 : 부트로더 → START → Main() → GetAPICID() → mp_read_tr()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → GetAPICID() → mp_read_tr()
 *  호출하는 곳 : GetAPICID()
 */
static inline WORD mp_read_tr( void )
{
    WORD wTR = 0;
    __asm__ volatile( "str %0" : "=r"( wTR ) );
    return wTR;
}

/**
 *  코어 번호를 읽을 수 있다고 표시
 *
 *  기능   : TR을 넣기 전에 GetAPICID()를 부르면 틀린 값이 나오므로, LoadTR() 뒤에 TRUE로 만든다
 *  입력   : bReady (BOOL) - TRUE면 GetAPICID()가 TR을 읽기 시작한다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → SetCoreIndexReady()
 *  호출하는 곳 : Main()
 */
void SetCoreIndexReady( BOOL bReady )
{
    __atomic_store_n( &gs_bCoreIndexReady, bReady ? TRUE : FALSE, __ATOMIC_RELEASE );
}

/**
 *  코어 번호와 하드웨어 APIC ID 짝짓기
 *
 *  입력   : wCoreIndex (WORD) - 코어 번호 (0 = BSP)
 *           dwHwAPICID (DWORD) - 그 코어의 하드웨어 APIC ID
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → RegisterCoreAPICMapping()
 *  호출하는 곳 : StartUpApplicationProcessor(), MainForApplicationProcessor()
 */
void RegisterCoreAPICMapping( WORD wCoreIndex, DWORD dwHwAPICID )
{
    if( wCoreIndex < MAXPROCESSORCOUNT )
    {
        __atomic_store_n( &gs_vdwCoreToHwAPIC[ wCoreIndex ], dwHwAPICID, __ATOMIC_RELEASE );
    }
}

/**
 *  코어의 하드웨어 APIC ID
 *
 *  기능   : I/O APIC에 목적지를 쓸 때처럼 하드웨어 번호가 필요한 곳에서 쓴다
 *  입력   : wCoreIndex (WORD) - 코어 번호 (0 = BSP)
 *  반환   : DWORD - APIC ID, 범위를 벗어나면 0
 *  콜스택 : CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → ProcessLoadBalancing() → GetHardwareAPICIDOfCore()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → GetHardwareAPICIDOfCore()
 *  호출하는 곳 : DebugLog_Init(), DebugLog_TriggerFreezeDump(), ProcessLoadBalancing()
 */
DWORD GetHardwareAPICIDOfCore( WORD wCoreIndex )
{
    if( wCoreIndex >= MAXPROCESSORCOUNT )
    {
        return 0;
    }
    return __atomic_load_n( &gs_vdwCoreToHwAPIC[ wCoreIndex ], __ATOMIC_ACQUIRE );
}

/**
 *  지금 코어의 하드웨어 APIC ID
 *
 *  입력   : 없음
 *  반환   : DWORD - APIC ID
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → GetHardwareAPICID()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → GetHardwareAPICID()
 *  호출하는 곳 : DrawSettingsUI()
 *  호출하는 함수 : ReadLocalAPICHardwareID()
 */
DWORD GetHardwareAPICID( void )
{
    return ReadLocalAPICHardwareID();
}

/**
 *  코어가 동작 중이라고 등록
 *
 *  기능   : 스케줄러가 준비된 코어만 태스크를 받게 한다
 *  입력   : wCoreIndex (WORD) - 코어 번호 (0 = BSP)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitializeScheduler() → RegisterOnlineAPICID()
 *  호출하는 곳 : InitializeScheduler()
 */
void RegisterOnlineAPICID( WORD wCoreIndex )
{
    if( wCoreIndex < MAXPROCESSORCOUNT )
    {
        __atomic_store_n( &gs_vbOnlineCoreMask[ wCoreIndex ], 1, __ATOMIC_RELEASE );
    }
}

/**
 *  코어가 동작 중인가
 *
 *  입력   : wCoreIndex (WORD) - 코어 번호 (0 = BSP)
 *  반환   : BOOL - 동작 중이면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → ProcessLoadBalancing() → IsOnlineAPICID()
 *           또는 부트로더 → START → Main() → CreateTask() → CreateTaskWithStack() → AddTaskToSchedulerWithLoadBalancing() → IsOnlineAPICID()
 *  호출하는 곳 : ProcessLoadBalancing(), WaitForTaskOffCPU(), AddTaskToSchedulerWithLoadBalancing(), FindSchedulerOfMinumumTaskCount()
 */
BOOL IsOnlineAPICID( WORD wCoreIndex )
{
    if( wCoreIndex >= MAXPROCESSORCOUNT )
    {
        return FALSE;
    }
    return __atomic_load_n( &gs_vbOnlineCoreMask[ wCoreIndex ], __ATOMIC_ACQUIRE ) ? TRUE : FALSE;
}

/**
 *  동작 중인 코어 수
 *
 *  입력   : 없음
 *  반환   : int - 코어 수 (적어도 1)
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → GetOnlineProcessorCount()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_GetSystemInfo() → GetOnlineProcessorCount()
 *  호출하는 곳 : ShowTaskList(), CPULoad(), ShowInterruptProcessingCount(), DebugLog_Init(), SystemMonitorTask(), DrawTaskbarContents(), PxLoadValues(), DrawSettingsUI() 외 6곳
 */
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

/**
 *  동작 중인 코어 가운데 몇 번째 코어의 번호
 *
 *  입력   : iIndex (int) - 0부터 세는 순서
 *  반환   : WORD - 코어 번호. 없으면 0
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → GetOnlineAPICIDByIndex()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → ScheduleInInterrupt() → AddTaskToSchedulerWithLoadBalancing() → FindSchedulerOfMinumumTaskCount() → GetOnlineAPICIDByIndex()
 *  호출하는 곳 : ShowTaskList(), CPULoad(), ShowInterruptProcessingCount(), DebugLog_Init(), SystemMonitorTask(), FindSchedulerOfMinumumTaskCount()
 */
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

/**
 *  쓰지 않고 멈춰 둔 코어 수
 *
 *  기능   : 스택을 줄 수 없었거나 2048개를 넘은 코어다
 *  입력   : 없음
 *  반환   : DWORD - 코어 수
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → GetParkedCoreCount()
 *  호출하는 곳 : DebugLog_Init(), DrawSettingsUI()
 */
DWORD GetParkedCoreCount( void )
{
    return __atomic_load_n( &g_dwParkedCoreCount, __ATOMIC_ACQUIRE );
}

/**
 *  쓸 수 있는 코어 수의 한계
 *
 *  입력   : 없음
 *  반환   : DWORD - 스택을 준비한 코어 수 (BSP 포함)
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → GetMaxBootableCores()
 *  호출하는 곳 : DebugLog_Init()
 */
DWORD GetMaxBootableCores( void )
{
    return __atomic_load_n( &g_dwMaxBootableCores, __ATOMIC_ACQUIRE );
}

/**
 *  AP 코어용 커널 스택(코어당 32KB)과 IST1 인터럽트 스택(코어당 16KB)을 동적 할당한다.
 *
 *  기능   : RAM이 부족할 경우 할당 가능한 코어 수로 안전하게 낮추고, 초과 코어는 EntryPoint.s에서 HLT 파킹된다.
 *           메모리가 모자라면 코어 수를 절반씩 줄이며 다시 시도한다
 *  입력   : iDetectedCount (int) - ACPI나 MP 테이블에서 찾은 코어 수
 *  출력   : g_qwAPStackBase - 스택 풀의 시작 (코어마다 32KB). EntryPoint.s가 읽는다
 *           g_dwMaxBootableCores - 스택을 준비한 코어 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode() → StartUpApplicationProcessor() → WakeUpApplicationProcessor() → PrepareApplicationProcessorStacks()
 *  호출하는 곳 : WakeUpApplicationProcessor()
 *  호출하는 함수 : AllocateMemory(), SetCoreISTAddress(), FreeMemory()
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
 *
 *  기능   : 코어 정보를 읽고(ACPI, MP 테이블) 로컬 APIC을 켠 뒤 다른 코어를 깨운다
 *  입력   : 없음
 *  반환   : BOOL - 성공하면 TRUE. 코어가 하나뿐이어도 TRUE다
 *  콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode() → StartUpApplicationProcessor()
 *  호출하는 곳 : kChangeToMultiCoreMode()
 *  호출하는 함수 : AnalysisMPConfigurationTable(), RegisterCoreAPICMapping(), ReadLocalAPICHardwareID(), EnableGlobalLocalAPIC, EnableSoftwareLocalAPIC(), WakeUpApplicationProcessor()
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
 *  AP에 INIT, SIPI를 보내 깨우고 기다리기
 *
 *  기능   : 최대 2초까지 5ms마다 확인하고, 0.2초 동안 새로 깨어난 코어가 없으면 더 기다리지 않는다
 *  입력   : 없음
 *  반환   : BOOL - 성공하면 TRUE, IPI가 전달되지 않으면 FALSE
 *  콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode() → StartUpApplicationProcessor() → WakeUpApplicationProcessor()
 *  호출하는 곳 : StartUpApplicationProcessor()
 *  호출하는 함수 : SetInterruptFlag(), kGetMPConfigurationManager(), GetLocalAPICBaseAddress(), GetProcessorCount(), PrepareApplicationProcessorStacks(), SendLocalAPICICRBroadcast(), WaitUsingDirectPIT(), IsX2APICEnabled(), InitializePIT(), Sleep()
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
        // [비트] 나를 뺀 모든 코어 + 엣지 + 레벨 1 + 물리 모드 + INIT. ICR의 칸마다 비트가 달라 OR로 합친다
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
            // [비트] 나를 뺀 모든 코어 + 엣지 + 레벨 1
            APIC_DESTINATIONSHORTHAND_ALLEXCLUDINGSELF | APIC_TRIGGERMODE_EDGE |
            APIC_LEVEL_ASSERT | APIC_DESTINATIONMODE_PHYSICAL |
            // [비트] SIPI + 벡터 0x10. 벡터에 0x1000을 곱한 0x10000에서 실행을 시작하라는 뜻이다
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
 *
 *  기능   : (LoadTR 이후 TR = GDT_TSSSEGMENT + coreIndex * 16 이므로 str 명령 1회로 정확히 복원)
 *           이름은 예전 그대로지만 하드웨어 APIC ID가 아니라 커널의 코어 번호를 돌려준다
 *           스케줄러와 잠금이 매우 자주 부르므로 str 명령 하나로 구한다
 *  입력   : 없음
 *  반환   : WORD - 코어 번호. 아직 준비되지 않았으면 0
 *  콜스택 : 부트로더 → START → Main() → GetAPICID()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → GetAPICID()
 *  호출하는 곳 : Ftp(), dbg_safe_apic_id(), dk_set_task_pcr(), dk_enter(), dk_task_id(), nt_self(), VFS_TryLock(), IncreaseInterruptCount() 외 36곳
 *  호출하는 함수 : mp_read_tr()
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
    // [비트] TSS 디스크립터 하나가 16바이트이므로 4칸 밀어 16으로 나누면 코어 번호가 된다
    WORD wCoreIndex = ( WORD ) ( ( wTR - GDT_TSSSEGMENT ) >> 4 );
    if( wCoreIndex >= MAXPROCESSORCOUNT )
    {
        return 0;
    }
    return wCoreIndex;
}
