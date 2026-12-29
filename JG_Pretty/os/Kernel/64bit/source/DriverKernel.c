/**
 *  file    DriverKernel.c
 *  brief   드라이버 파일(.sys)을 적재하고, 드라이버가 부르는 커널 함수를 제공한다
 *
 *  함수의 이름과 동작은 Windows(WDM)를 따른다. DISPATCH_LEVEL부터는 인터럽트를 끈다.
 *  Windows 드라이버는 CR8을 IRQL로 직접 읽고 쓰므로 CR8도 함께 바꾼다.
 *  드라이버에게는 프로세서가 하나인 것처럼 보이고, DPC는 한 번에 하나만 실행한다.
 */
/**
 *  파일 : DriverKernel.c
 *
 *  전체 기능 : 드라이버 파일(.sys)을 적재하고, 드라이버가 부르는 Windows 커널 함수(ntoskrnl.exe, hal.dll의 기본 부분)를 제공한다
 *    중요한 개념
 *    IRQL: 지금 하는 일의 급한 정도. 0(PASSIVE) = 보통, 2(DISPATCH) = 태스크 전환 금지, 그 위 = 인터럽트 처리. CPU의 CR8에 들어 있다
 *    DPC: 인터럽트 안에서 오래 걸리는 일을 "조금 뒤에" 하도록 미뤄 둔 함수
 *    IRP: 드라이버에게 보내는 요청 하나. 장치 스택의 위에서 아래로 내려가며 처리된다
 *    KPCR: 드라이버가 GS 레지스터로 찾는 CPU별 자료. 드라이버의 코드로 들어갈 때마다 dk_enter()로 GS를 바꾸고 dk_leave()로 되돌린다
 *    이름이 dk_로 시작하는 함수는 드라이버의 임포트 표에 연결된다(gs_ntExports, gs_jgExports). 그래서 커널 안에는 호출하는 곳이 없는 것이 많다
 *
 *  이 파일을 쓰는 곳 : DriverNtos.c, DriverNdis.c, DriverManager.c, WIN32/Win32API.c, CrashDump.c, DebugLog.c, Main.c
 */

#include "DriverKernel.h"
#include "DriverClass.h"
#include "DriverInf.h"
#include "AssemblyUtility.h"
#include "DebugLog.h"
#include "DynamicMemory.h"
#include "Utility.h"
#include "FS/vfs.h"
#include "NETPROTOCOL/dhcp.h"
#include "NETPROTOCOL/eth.h"
#include "NETPROTOCOL/if.h"
#include "USB/irq.h"
#include "USB/usb_hc.h"
#include "WIN32/PELoader.h"
#include "WIN32/Win32API.h"

#define DK_MAX_THREADS      32
#define DK_MAX_INTERRUPTS   16
#define DK_MAX_ADAPTERS     4
#define DK_MAX_WLANS        2
#define DK_WLAN_RING        ( 1024 * 1024 )     // 앱이 아직 읽지 않은 무선 프레임
#define DK_MAX_IMAGESIZE    ( 16 * 1024 * 1024 )
#define DK_IRP_TIMEOUT_MS   10000
#define DK_DIRECTORY_LOADCONFIG 10

static DRIVER_IMAGE gs_images[ DK_MAX_IMAGES ];
static SPINLOCK     gs_threadLock, gs_interruptLock, gs_dpcLock, gs_netLock;
static QWORD        gs_tscPerUs = 1000;

/* ---------------------------------------------------------------------------
 * IRQL과 드라이버의 실행 환경
 * ------------------------------------------------------------------------- */
#define DK_MSR_GS       0xC0000101ULL
#define DK_PCR_SIZE     0x400
#define DK_IRQL_IF      0x40            // dk_raise(): 드라이버가 CR8만 올려서 인터럽트가 켜져 있었다
#define DK_DEVICE_IRQL  5

static BYTE         gs_pcrs[ DK_MAX_THREADS + 8 ][ DK_PCR_SIZE ] __attribute__(( aligned( 64 ) ));
static volatile int gs_pcrUsed[ DK_MAX_THREADS + 8 ];
static BYTE         gs_kernelThread[ 0x800 ];           // 드라이버가 만들지 않은 태스크의 KTHREAD

/**
 *  인터럽트가 켜져 있는가
 *
 *  입력   : 없음
 *  반환   : BOOL - 켜져 있으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeInsertQueueDpc() → dk_can_wait() → dk_interrupts_enabled()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → DriverNtos_Tick() → (콜백) nt_tick() → nt_run_timers() → dk_KeInsertQueueDpc() → dk_can_wait() → dk_interrupts_enabled()
 *  호출하는 곳 : dk_can_wait()
 */
static BOOL dk_interrupts_enabled( void )
{
    QWORD flags;
    __asm__ volatile( "pushfq\n\tpop %0" : "=r"( flags ) );
    // [비트] 플래그 레지스터의 비트 9 = 인터럽트 허용
    return ( flags & 0x200 ) ? TRUE : FALSE;
}

/**
 *  지금의 IRQL
 *
 *  입력   : 없음
 *  반환   : KIRQL - CR8의 값 (0~15)
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeGetCurrentIrql() → dk_irql()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → DriverNtos_Tick() → (콜백) nt_tick() → DriverNdis_Poll() → dk_enter() → dk_irql()
 *  호출하는 곳 : dk_can_wait(), dk_raise(), dk_lower(), dk_enter(), dk_KeGetCurrentIrql(), dk_KfRaiseIrql()
 */
KIRQL dk_irql( void )
{
    QWORD level;
    __asm__ volatile( "mov %%cr8, %0" : "=r"( level ) );
    return ( KIRQL )level;
}

/**
 *  IRQL 바꾸기 (CR8에 쓴다)
 *
 *  입력   : level (QWORD) - 새 IRQL
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeInsertQueueDpc() → dk_run_dpcs() → dk_set_irql()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → DriverNtos_Tick() → (콜백) nt_tick() → dk_run_dpcs() → dk_set_irql()
 *  호출하는 곳 : dk_raise(), dk_lower(), dk_enter(), dk_leave(), dk_run_dpcs(), dk_run_interrupt(), dk_run_isr()
 */
static void dk_set_irql( QWORD level ) { __asm__ volatile( "mov %0, %%cr8" : : "r"( level ) : "memory" ); }
/**
 *  지금 기다려도 되는가
 *
 *  입력   : 없음
 *  반환   : BOOL - 인터럽트가 켜져 있고 IRQL이 DISPATCH보다 낮으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeInsertQueueDpc() → dk_can_wait()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → DriverNtos_Tick() → (콜백) nt_tick() → nt_run_timers() → dk_KeInsertQueueDpc() → dk_can_wait()
 *  호출하는 곳 : dk_KeInsertQueueDpc(), dk_KeFlushQueuedDpcs(), dk_KeWaitForMultipleObjects(), dk_KeWaitForSingleObject(), dk_ExAcquireFastMutex()
 *  호출하는 함수 : dk_interrupts_enabled(), dk_irql()
 */
BOOL dk_can_wait( void ) { return ( dk_interrupts_enabled() && dk_irql() < DISPATCH_LEVEL ) ? TRUE : FALSE; }

/**
 *  IRQL 올리기. 인터럽트를 끈다
 *
 *  입력   : level (KIRQL) - 새 IRQL
 *  반환   : KIRQL - dk_lower()에 돌려줄 값 (전의 IRQL과 인터럽트 상태)
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeAcquireSpinLockRaiseToDpc() → dk_raise()
 *  호출하는 곳 : dk_KeAcquireSpinLockRaiseToDpc(), nd_NdisMSynchronizeWithInterruptEx(), nd_NdisMAllocateNetBufferSGList(), nd_NdisAcquireSpinLock(), nd_rw_acquire(), dk_KfRaiseIrql(), dk_KeRaiseIrqlToDpcLevel(), dk_KeAcquireInStackQueuedSpinLock() 외 7곳
 *  호출하는 함수 : SetInterruptFlag(), dk_irql(), dk_set_irql()
 */
KIRQL dk_raise( KIRQL level )
{
    BOOL previous = SetInterruptFlag( FALSE );
    KIRQL old = dk_irql();
    if( !previous && old < DISPATCH_LEVEL ) return DISPATCH_LEVEL;      // 커널이 이미 인터럽트를 껐다
    if( level > old ) dk_set_irql( level );
    // [비트] 전에 인터럽트가 켜져 있었다는 것을 비트 6에 함께 담는다
    return ( previous && old >= DISPATCH_LEVEL ) ? old | DK_IRQL_IF : old;
}

/**
 *  IRQL을 전의 상태로 되돌리기
 *
 *  기능   : DISPATCH보다 낮아지면 인터럽트를 켜고 밀린 DPC를 실행한다
 *  입력   : token (KIRQL) - dk_raise()가 돌려준 값
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeReleaseSpinLock() → dk_lower()
 *  호출하는 곳 : dk_KeReleaseSpinLock(), nd_NdisMSynchronizeWithInterruptEx(), nd_NdisMAllocateNetBufferSGList(), nd_NdisReleaseSpinLock(), nd_NdisReleaseRWLock(), dk_KeLowerIrql(), dk_KeReleaseInStackQueuedSpinLock(), dk_ExReleaseSpinLockShared() 외 6곳
 *  호출하는 함수 : dk_irql(), dk_set_irql(), SetInterruptFlag(), dk_run_dpcs()
 */
void dk_lower( KIRQL token )
{
    // [비트] 아래 4비트 = 전의 IRQL
    KIRQL level = token & 0xF;
    if( level < DISPATCH_LEVEL || dk_irql() > level ) dk_set_irql( level );
    // [비트] 비트 6 = 전에 인터럽트가 켜져 있었다
    if( token & DK_IRQL_IF ) SetInterruptFlag( TRUE );
    else if( level < DISPATCH_LEVEL )
    {
        SetInterruptFlag( TRUE );
        dk_run_dpcs();
    }
}

/**
 *  GS 레지스터의 기준 주소 읽기
 *
 *  입력   : 없음
 *  반환   : QWORD - 주소
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeInsertQueueDpc() → dk_run_dpcs() → dk_enter() → dk_read_gs()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → DriverNtos_Tick() → (콜백) nt_tick() → DriverNdis_Poll() → dk_enter() → dk_read_gs()
 *  호출하는 곳 : dk_enter()
 *  호출하는 함수 : ReadMSR
 */
static QWORD dk_read_gs( void )
{
    QWORD high, low;
    ReadMSR( DK_MSR_GS, &high, &low );
    // [비트] 위 32비트와 아래 32비트를 합친다
    return high << 32 | ( low & 0xFFFFFFFFULL );
}

/**
 *  GS 레지스터의 기준 주소 바꾸기
 *
 *  입력   : base (QWORD) - 주소
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_PsTerminateSystemThread() → dk_set_task_pcr() → dk_write_gs()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → DriverNtos_Tick() → (콜백) nt_tick() → DriverNdis_Poll() → dk_enter() → dk_write_gs()
 *  호출하는 곳 : dk_set_task_pcr(), dk_enter(), dk_leave()
 *  호출하는 함수 : WriteMSR
 */
// [비트] MSR은 위 32비트와 아래 32비트를 나누어 쓴다
static void dk_write_gs( QWORD base ) { WriteMSR( DK_MSR_GS, base >> 32, base & 0xFFFFFFFFULL ); }

/**
 *  드라이버가 볼 CPU별 자료 만들기
 *
 *  기능   : 0x18 = 자기 주소, 0x20 = KPRCB의 주소, 0x188 = 지금의 스레드
 *  입력   : pcr (BYTE*) - 드라이버용 CPU 자료(KPCR)
 *           thread (PVOID) - 스레드 객체
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → DriverKernel_Initialize() → dk_initialize_pcr()
 *           또는 드라이버(.sys) → [gs_ntExports] dk_PsCreateSystemThread() → dk_create_pcr() → dk_initialize_pcr()
 *  호출하는 곳 : dk_create_pcr(), DriverKernel_Initialize()
 *  호출하는 함수 : memset()
 */
static void dk_initialize_pcr( BYTE* pcr, PVOID thread )
{
    memset( pcr, 0, DK_PCR_SIZE );
    *( QWORD* )( pcr + 0x18 ) = ( QWORD )pcr;           // Self
    *( QWORD* )( pcr + 0x20 ) = ( QWORD )pcr + 0x180;   // CurrentPrcb. 프로세서 번호(gs:[0x184])는 0이다
    *( QWORD* )( pcr + 0x188 ) = ( QWORD )thread;       // CurrentThread
}

/**
 *  드라이버 스레드 하나를 위한 CPU별 자료 얻기
 *
 *  입력   : thread (PVOID) - 스레드 객체
 *  반환   : void* - 자료. 자리가 없으면 모두 함께 쓰는 0번
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_PsCreateSystemThread() → dk_create_pcr()
 *  호출하는 곳 : dk_PsCreateSystemThread(), nt_worker_task()
 *  호출하는 함수 : dk_initialize_pcr()
 */
void* dk_create_pcr( PVOID thread )
{
    for( int i = 1 ; i < ( int )( sizeof( gs_pcrUsed ) / sizeof( gs_pcrUsed[ 0 ] ) ) ; i++ )
        if( __sync_bool_compare_and_swap( &gs_pcrUsed[ i ], 0, 1 ) )
        {
            dk_initialize_pcr( gs_pcrs[ i ], thread );
            return gs_pcrs[ i ];
        }
    return gs_pcrs[ 0 ];
}

/**
 *  CPU별 자료 돌려주기
 *
 *  입력   : pcr (void*) - 드라이버용 CPU 자료(KPCR)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_PsCreateSystemThread() → dk_free_pcr()
 *  호출하는 곳 : dk_PsTerminateSystemThread(), dk_PsCreateSystemThread()
 */
static void dk_free_pcr( void* pcr )
{
    int index = ( int )( ( ( BYTE* )pcr - gs_pcrs[ 0 ] ) / DK_PCR_SIZE );
    if( index > 0 ) __atomic_store_n( &gs_pcrUsed[ index ], 0, __ATOMIC_RELEASE );
}

/**
 *  지금 태스크의 GS를 드라이버용으로 바꾸기
 *
 *  기능   : 드라이버의 코드만 실행하는 태스크가 쓴다. 태스크가 바뀌어도 GS가 유지된다
 *  입력   : pcr (void*) - CPU별 자료, NULL이면 0번
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_PsTerminateSystemThread() → dk_set_task_pcr()
 *  호출하는 곳 : dk_PsTerminateSystemThread(), dk_thread_entry(), nt_worker_task()
 *  호출하는 함수 : SetInterruptFlag(), GetRunningTask(), GetAPICID(), dk_write_gs()
 */
void dk_set_task_pcr( void* pcr )
{
    BOOL previous = SetInterruptFlag( FALSE );
    GetRunningTask( GetAPICID() )->qwGSBase = ( QWORD )( pcr ? pcr : gs_pcrs[ 0 ] );
    dk_write_gs( ( QWORD )( pcr ? pcr : gs_pcrs[ 0 ] ) );
    SetInterruptFlag( previous );
}

/**
 *  드라이버의 코드로 들어가기 전에 상태를 저장하고 GS와 IRQL을 맞추기
 *
 *  입력   : 없음
 *  출력   : c (DK_CONTEXT*) - 되돌릴 상태
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeInsertQueueDpc() → dk_run_dpcs() → dk_enter()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → DriverNtos_Tick() → (콜백) nt_tick() → DriverNdis_Poll() → dk_enter()
 *  호출하는 곳 : dk_run_dpcs(), dk_run_interrupt(), dk_run_isr(), DriverKernel_CallPnp(), dk_net_write(), DriverKernel_Load(), DriverKernel_AddDevice(), DriverKernel_Release(), DriverNdis_Poll()
 *  호출하는 함수 : SetInterruptFlag(), dk_irql(), dk_read_gs(), dk_set_irql(), GetRunningTask(), GetAPICID(), dk_write_gs()
 */
void dk_enter( DK_CONTEXT* c )
{
    BOOL previous = SetInterruptFlag( FALSE );
    c->task = NULL;
    c->irql = dk_irql();
    c->gs = dk_read_gs();
    if( !previous && c->irql < DISPATCH_LEVEL ) dk_set_irql( DISPATCH_LEVEL );
    c->changed = ( c->gs < ( QWORD )gs_pcrs || c->gs >= ( QWORD )gs_pcrs + sizeof( gs_pcrs ) ) ? TRUE : FALSE;
    if( c->changed )                                    // 앱의 태스크이면 TEB가 있다
    {
        if( previous && ( c->task = GetRunningTask( GetAPICID() ) ) != NULL )
        {
            c->taskGs = c->task->qwGSBase;
            c->task->qwGSBase = ( QWORD )gs_pcrs[ 0 ];                  // 기다리는 동안 다른 태스크로 바뀔 수 있다
        }
        dk_write_gs( ( QWORD )gs_pcrs[ 0 ] );
    }
    SetInterruptFlag( previous );
}

/**
 *  드라이버의 코드에서 나온 뒤 상태 되돌리기
 *
 *  입력   : c (const DK_CONTEXT*) - dk_enter()가 저장한 상태
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeInsertQueueDpc() → dk_run_dpcs() → dk_leave()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → DriverNtos_Tick() → (콜백) nt_tick() → DriverNdis_Poll() → dk_leave()
 *  호출하는 곳 : dk_run_dpcs(), dk_run_interrupt(), dk_run_isr(), DriverKernel_CallPnp(), dk_net_write(), DriverKernel_Load(), DriverKernel_AddDevice(), DriverKernel_Release(), DriverNdis_Poll()
 *  호출하는 함수 : SetInterruptFlag(), dk_write_gs(), dk_set_irql()
 */
void dk_leave( const DK_CONTEXT* c )
{
    BOOL previous = SetInterruptFlag( FALSE );
    if( c->task ) c->task->qwGSBase = c->taskGs;
    if( c->changed ) dk_write_gs( c->gs );
    dk_set_irql( c->irql );
    SetInterruptFlag( previous );
}

/* ---------------------------------------------------------------------------
 * 적재한 드라이버
 * ------------------------------------------------------------------------- */
/**
 *  주소가 들어 있는 드라이버 찾기
 *
 *  입력   : address (QWORD) - 주소
 *  반환   : DRIVER_IMAGE* - 드라이버, 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_PsCreateSystemThread() → dk_image_from_address()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_CanRecoverCrash() → crash_is_crt_wrapper() → DebugLog_ResolveSymbol() → DriverKernel_ResolveAddress() → dk_image_from_address()
 *  호출하는 곳 : DriverKernel_ResolveAddress(), dk_PsCreateSystemThread(), nd_link(), nt_debug_print(), dk_KeBugCheckEx(), dk_RtlPcToFileHeader()
 */
DRIVER_IMAGE* dk_image_from_address( QWORD address )
{
    for( int i = 0 ; i < DK_MAX_IMAGES ; i++ )
        if( gs_images[ i ].used && gs_images[ i ].base && address >= ( QWORD )gs_images[ i ].base &&
            address < ( QWORD )gs_images[ i ].base + gs_images[ i ].size )
            return &gs_images[ i ];
    return NULL;
}

/**
 *  주소를 "드라이버이름+위치"로 바꾸기 (예외 화면과 로그)
 *
 *  입력   : address (QWORD) - 주소
 *           capacity (int) - out의 크기
 *  출력   : out (char*) - 문자열
 *  반환   : BOOL - 드라이버 안의 주소면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_CanRecoverCrash() → crash_is_crt_wrapper() → DebugLog_ResolveSymbol() → DriverKernel_ResolveAddress()
 *           또는 부트로더 → START → MainForApplicationProcessor() → IdleTask() → LockForSpinLock() → DebugLog_ReportDeadlock() → DebugLog_ResolveSymbol() → DriverKernel_ResolveAddress()
 *  호출하는 곳 : cd_is_code(), DebugLog_ResolveSymbol()
 *  호출하는 함수 : dk_image_from_address(), sprintf(), Inf_CopyText()
 */
BOOL DriverKernel_ResolveAddress( QWORD address, char* out, int capacity )
{
    DRIVER_IMAGE* image = dk_image_from_address( address );
    if( !image ) return FALSE;
    char text[ 128 ];
    sprintf( text, "%s+0x%X", image->name, ( DWORD )( address - ( QWORD )image->base ) );
    Inf_CopyText( out, text, capacity );
    return TRUE;
}

/* ---------------------------------------------------------------------------
 * 메모리
 * ------------------------------------------------------------------------- */
/**
 *  메모리 할당
 *
 *  입력   : type (ULONG) - 종류
 *           size (SIZE_T) - 바이트 수
 *           tag (ULONG) - 쓰지 않는다
 *  반환   : PVOID - 메모리, 부족하면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_ExAllocatePoolWithTag()
 *  등록된 표 : gs_exports, gs_ntExports
 *  호출하는 곳 : nd_NdisAllocateMemoryWithTag(), nd_NdisAllocateMemoryWithTagPriority(), nd_NdisAllocateNetBufferListContext(), nd_NdisAllocateGenericObject(), dk_ExInitializeNPagedLookasideList()(주소를 넘김), dk_ExAllocatePool(), dk_ExAllocatePoolWithTagPriority(), dk_ExAllocatePool2()
 *  호출하는 함수 : AllocateMemory()
 */
PVOID NTAPI dk_ExAllocatePoolWithTag( ULONG type, SIZE_T size, ULONG tag )
{
    ( void )type; ( void )tag;
    return AllocateMemory( size ? size : 1 );
}

/**
 *  메모리 해제
 *
 *  입력   : p (PVOID) - 메모리
 *           tag (ULONG) - 쓰지 않는다
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_ExFreePoolWithTag()
 *  등록된 표 : gs_exports, gs_ntExports
 *  호출하는 곳 : nd_NdisFreeMemory(), nd_NdisFreeMemoryWithTagPriority(), dk_ExFreePool(), dk_ExFreePool2()
 *  호출하는 함수 : FreeMemory()
 */
void NTAPI dk_ExFreePoolWithTag( PVOID p, ULONG tag )
{
    ( void )tag;
    if( p ) FreeMemory( p );
}

/**
 *  장치의 메모리를 쓸 수 있게 연결
 *
 *  입력   : address (PHYSICAL_ADDRESS) - 실제 메모리 주소
 *           size (SIZE_T) - 바이트 수
 *           cacheType (ULONG) - 쓰지 않는다 (항상 캐시하지 않는다)
 *  반환   : PVOID - 주소 (실제 주소와 같다)
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_MmMapIoSpace()
 *  등록된 표 : gs_ntExports
 *  호출하는 곳 : nd_NdisMMapIoSpace(), dk_MmMapIoSpaceEx()
 *  호출하는 함수 : pci_mapMMIO()
 */
PVOID NTAPI dk_MmMapIoSpace( PHYSICAL_ADDRESS address, SIZE_T size, ULONG cacheType )
{
    ( void )cacheType;
    if( !address.QuadPart || !size ) return NULL;
    pci_mapMMIO( ( uintptr_t )address.QuadPart, size );
    return ( PVOID )( QWORD )address.QuadPart;
}

/**
 *  장치 메모리의 연결 풀기 (할 일이 없다)
 *
 *  입력   : address (PVOID) - 주소
 *           size (SIZE_T) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_MmUnmapIoSpace()
 *  등록된 표 : gs_ntExports
 */
static void NTAPI dk_MmUnmapIoSpace( PVOID address, SIZE_T size ) { ( void )address; ( void )size; }

/**
 *  DMA에 쓸 이어진 메모리 할당 (4096의 배수 주소)
 *
 *  기능   : 페이지 단위로 정렬한다. 원래 주소는 바로 앞에 적어 둔다
 *  입력   : size (SIZE_T) - 바이트 수
 *           highest (PHYSICAL_ADDRESS) - 넘으면 안 되는 주소
 *  반환   : PVOID - 메모리, 실패하면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_MmAllocateContiguousMemory()
 *  등록된 표 : gs_ntExports
 *  호출하는 곳 : nd_NdisMAllocateSharedMemory(), nt_page_table(), dk_MmAllocateContiguousMemorySpecifyCache(), dk_MmAllocateNonCachedMemory(), dk_MmAllocatePagesForMdlEx(), nt_dma_allocate()
 *  호출하는 함수 : AllocateMemory(), FreeMemory()
 */
PVOID NTAPI dk_MmAllocateContiguousMemory( SIZE_T size, PHYSICAL_ADDRESS highest )
{
    BYTE* raw = ( BYTE* )AllocateMemory( size + 4096 + sizeof( void* ) );
    if( !raw ) return NULL;
    // [비트] 4096의 배수로 올린다. 바로 앞 8바이트에는 원래 주소를 적어 둔다
    BYTE* p = ( BYTE* )( ( ( QWORD )raw + sizeof( void* ) + 4095 ) & ~4095ULL );
    if( ( QWORD )p + size - 1 > ( QWORD )highest.QuadPart )
    {
        FreeMemory( raw );
        return NULL;
    }
    ( ( void** )p )[ -1 ] = raw;
    return p;
}

/**
 *  이어진 메모리 해제
 *
 *  입력   : p (PVOID) - 메모리
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_MmFreeContiguousMemory()
 *  등록된 표 : gs_ntExports
 *  호출하는 곳 : nd_NdisMFreeSharedMemory(), dk_MmFreeContiguousMemorySpecifyCache(), dk_MmFreeNonCachedMemory(), dk_MmAllocatePagesForMdlEx(), dk_MmFreePagesFromMdl(), nt_dma_free()
 *  호출하는 함수 : FreeMemory()
 */
void NTAPI dk_MmFreeContiguousMemory( PVOID p )
{
    if( p ) FreeMemory( ( ( void** )p )[ -1 ] );
}

/**
 *  메모리의 실제 주소 (JG OS는 주소가 같다)
 *
 *  입력   : p (PVOID) - 주소
 *  반환   : PHYSICAL_ADDRESS - 실제 주소
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_MmGetPhysicalAddress()
 *  등록된 표 : gs_ntExports
 */
static PHYSICAL_ADDRESS NTAPI dk_MmGetPhysicalAddress( PVOID p )
{
    PHYSICAL_ADDRESS address;
    address.QuadPart = ( LONGLONG )( QWORD )p;          // 커널 메모리는 가상 주소와 물리 주소가 같다
    return address;
}

/**
 *  메모리 복사 (겹쳐도 된다)
 *
 *  입력   : s (const void*) - 원본
 *           n (SIZE_T) - 바이트 수
 *  출력   : d (void*) - 받을 곳
 *  반환   : void* - d
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_memcpy()
 *  등록된 표 : gs_ntExports
 *  호출하는 곳 : dk_ring_copy(), nd_set_oid(), nd_send(), nd_copy_out(), nd_NdisMRegisterInterruptEx(), nd_NdisMRegisterMiniportDriver(), nd_NdisMSetMiniportAttributes(), nd_NdisCopySendNetBufferListInfo() 외 5곳
 */
void* NTAPI dk_memcpy( void* d, const void* s, SIZE_T n )
{
    BYTE* to = ( BYTE* )d;
    const BYTE* from = ( const BYTE* )s;
    if( to > from && to < from + n )
        while( n-- ) to[ n ] = from[ n ];
    else
        __asm__ volatile( "rep movsb" : "+D"( to ), "+S"( from ), "+c"( n ) : : "memory" );
    return d;
}

/**
 *  메모리를 한 값으로 채우기
 *
 *  입력   : v (int) - 값
 *           n (SIZE_T) - 바이트 수
 *  출력   : d (void*) - 메모리
 *  반환   : void* - d
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_memset()
 *  등록된 표 : gs_ntExports
 *  호출하는 곳 : nd_NdisMAllocateSharedMemory(), nd_pool_take(), dk_ExAllocatePool2(), dk_MmAllocatePagesForMdlEx(), dk_RtlZeroMemory(), dk_RtlFillMemory(), dk_RtlSetAllBits(), dk_RtlClearAllBits()
 */
void* NTAPI dk_memset( void* d, int v, SIZE_T n )
{
    void* to = d;
    __asm__ volatile( "rep stosb" : "+D"( to ), "+c"( n ) : "a"( v ) : "memory" );
    return d;
}

/**
 *  16비트 문자열로 UNICODE_STRING 만들기
 *
 *  입력   : text (const WCHAR*) - 문자열, NULL이면 빈 문자열
 *  출력   : s (UNICODE_STRING*) - 길이와 주소를 채울 구조체
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_RtlInitUnicodeString()
 *  등록된 표 : gs_exports, gs_ntExports
 *  호출하는 곳 : DriverKernel_Load(), dk_RtlInitUnicodeStringEx()
 */
void NTAPI dk_RtlInitUnicodeString( UNICODE_STRING* s, const WCHAR* text )
{
    int n = 0;
    while( text && text[ n ] && n < 0x7FFE ) n++;
    s->Length = ( USHORT )( n * 2 );
    s->MaximumLength = ( USHORT )( text ? n * 2 + 2 : 0 );
    s->Buffer = ( WCHAR* )text;
}

/* ---------------------------------------------------------------------------
 * 지연 프로시저 호출(DPC)과 스핀락
 * ------------------------------------------------------------------------- */
static KDPC*         gs_dpcHead;
static KDPC*         gs_dpcTail;
static volatile BOOL gs_dpcRunning;

/**
 *  밀린 DPC를 모두 실행하기
 *
 *  기능   : 대기열의 DPC를 모두 실행한다. 다른 코어가 실행 중이면 그 코어가 마저 실행한다
 *           한 번에 한 코어만 실행한다. 다른 코어가 실행 중이면 그 코어가 마저 한다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeInsertQueueDpc() → dk_run_dpcs()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → DriverNtos_Tick() → (콜백) nt_tick() → dk_run_dpcs()
 *  호출하는 곳 : dk_lower(), dk_KeInsertQueueDpc(), dk_KeFlushQueuedDpcs(), dk_run_interrupt(), nt_tick()
 *  호출하는 함수 : SetInterruptFlag(), LockForSpinLock(), UnlockForSpinLock(), dk_enter(), dk_set_irql(), dk_leave()
 */
void dk_run_dpcs( void )
{
    DK_CONTEXT context;
    if( !gs_dpcHead || gs_dpcRunning ) return;
    BOOL previous = SetInterruptFlag( FALSE );
    LockForSpinLock( &gs_dpcLock );
    BOOL mine = gs_dpcRunning ? FALSE : TRUE;
    if( mine ) gs_dpcRunning = TRUE;
    UnlockForSpinLock( &gs_dpcLock );
    if( !mine ) { SetInterruptFlag( previous ); return; }
    dk_enter( &context );
    dk_set_irql( DISPATCH_LEVEL );
    while( TRUE )
    {
        LockForSpinLock( &gs_dpcLock );
        KDPC* dpc = gs_dpcHead;
        if( !dpc )
        {
            gs_dpcRunning = FALSE;
            UnlockForSpinLock( &gs_dpcLock );
            break;
        }
        gs_dpcHead = dpc->Next;
        if( !gs_dpcHead ) gs_dpcTail = NULL;
        KDPC call = *dpc;
        dpc->DpcData = NULL;                            // 지금부터 다시 넣을 수 있다
        UnlockForSpinLock( &gs_dpcLock );
        call.DeferredRoutine( dpc, call.DeferredContext, call.SystemArgument1, call.SystemArgument2 );
    }
    dk_leave( &context );
    SetInterruptFlag( previous );
}

/**
 *  DPC 준비
 *
 *  입력   : routine (PKDEFERRED_ROUTINE) - 나중에 부를 함수
 *           context (PVOID) - 드라이버가 맡긴 값
 *  출력   : dpc (KDPC*) - 채울 구조체
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeInitializeDpc()
 *  등록된 표 : gs_exports, gs_ntExports
 *  호출하는 곳 : nd_NdisMRegisterInterruptEx(), nd_NdisAllocateTimerObject()
 *  호출하는 함수 : memset()
 */
void NTAPI dk_KeInitializeDpc( KDPC* dpc, PKDEFERRED_ROUTINE routine, PVOID context )
{
    memset( dpc, 0, sizeof( *dpc ) );
    dpc->Type = 0x13;
    dpc->DeferredRoutine = routine;
    dpc->DeferredContext = context;
}

/**
 *  DPC를 줄에 넣기. 기다려도 되는 때면 바로 실행한다
 *
 *  입력   : dpc (KDPC*) - 미뤄 둔 함수
 *           arg1 (PVOID) - 함수에 넘길 값
 *           arg2 (PVOID) - 함수에 넘길 값
 *  반환   : BOOLEAN - 이미 줄에 있으면 FALSE
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeInsertQueueDpc()
 *  등록된 표 : gs_ntExports
 *  호출하는 곳 : nd_isr_once(), nd_dpc(), nd_NdisMQueueDpc(), nt_run_timers()
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock(), dk_can_wait(), dk_run_dpcs()
 */
BOOLEAN NTAPI dk_KeInsertQueueDpc( KDPC* dpc, PVOID arg1, PVOID arg2 )
{
    LockForSpinLock( &gs_dpcLock );
    if( dpc->DpcData )
    {
        UnlockForSpinLock( &gs_dpcLock );
        return FALSE;
    }
    dpc->SystemArgument1 = arg1;
    dpc->SystemArgument2 = arg2;
    dpc->DpcData = dpc;
    dpc->Next = NULL;
    if( gs_dpcTail ) gs_dpcTail->Next = dpc; else gs_dpcHead = dpc;
    gs_dpcTail = dpc;
    UnlockForSpinLock( &gs_dpcLock );
    if( dk_can_wait() ) dk_run_dpcs();                  // 아니면 인터럽트나 스핀락이 끝날 때 실행한다
    return TRUE;
}

/**
 *  아직 실행하지 않은 DPC 빼기
 *
 *  입력   : dpc (KDPC*) - 미뤄 둔 함수
 *  반환   : BOOLEAN - 뺐으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeRemoveQueueDpc()
 *  등록된 표 : gs_ntExports
 *  호출하는 곳 : nd_NdisMDeregisterInterruptEx(), nd_NdisFreeTimerObject()
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock()
 */
BOOLEAN NTAPI dk_KeRemoveQueueDpc( KDPC* dpc )
{
    BOOLEAN removed = FALSE;
    LockForSpinLock( &gs_dpcLock );
    for( KDPC *p = gs_dpcHead, *before = NULL ; p ; before = p, p = p->Next )
        if( p == dpc )
        {
            if( before ) before->Next = p->Next; else gs_dpcHead = p->Next;
            if( gs_dpcTail == p ) gs_dpcTail = before;
            dpc->DpcData = NULL;
            removed = TRUE;
            break;
        }
    UnlockForSpinLock( &gs_dpcLock );
    return removed;
}

/**
 *  밀린 DPC가 모두 끝날 때까지 기다리기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeFlushQueuedDpcs()
 *  등록된 표 : gs_ntExports
 *  호출하는 곳 : DriverKernel_Release(), nd_NdisMDeregisterInterruptEx(), nd_NdisFreeTimerObject()
 *  호출하는 함수 : dk_can_wait(), dk_run_dpcs(), Sleep()
 */
void NTAPI dk_KeFlushQueuedDpcs( void )
{
    if( !dk_can_wait() ) return;
    dk_run_dpcs();
    while( gs_dpcHead || gs_dpcRunning ) { Sleep( 1 ); dk_run_dpcs(); }
}

/**
 *  IRQL을 DISPATCH로 올리고 스핀락 얻기
 *
 *  입력   : lock (KSPIN_LOCK*) - 스핀락
 *  반환   : KIRQL - 풀 때 돌려줄 값
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeAcquireSpinLockRaiseToDpc()
 *  등록된 표 : gs_ntExports
 *  호출하는 함수 : dk_raise(), Pause
 */
static KIRQL NTAPI dk_KeAcquireSpinLockRaiseToDpc( KSPIN_LOCK* lock )
{
    KIRQL token = dk_raise( DISPATCH_LEVEL );
    while( __sync_lock_test_and_set( lock, 1 ) )
        while( *( volatile KSPIN_LOCK* )lock ) Pause();
    return token;
}

/**
 *  스핀락을 풀고 IRQL 되돌리기
 *
 *  입력   : lock (KSPIN_LOCK*) - 스핀락
 *           irql (KIRQL) - 얻을 때 받은 값
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeReleaseSpinLock()
 *  등록된 표 : gs_ntExports
 *  호출하는 함수 : dk_lower()
 */
static void NTAPI dk_KeReleaseSpinLock( KSPIN_LOCK* lock, KIRQL irql )
{
    __sync_lock_release( lock );
    dk_lower( irql );
}

/* ---------------------------------------------------------------------------
 * 인터럽트
 * ------------------------------------------------------------------------- */
typedef struct
{
    BOOL              used;
    ULONG             irq;
    PKSERVICE_ROUTINE routine;
    PVOID             context;
} DK_INTERRUPT;

static DK_INTERRUPT gs_interrupts[ DK_MAX_INTERRUPTS ];
static BOOL         gs_irqInstalled[ 16 ];

/**
 *  이 IRQ를 쓰는 드라이버들의 인터럽트 함수 부르기
 *
 *  입력   : irq (pciDev_t*) - IRQ 번호 (포인터 자리에 수를 담았다)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_IoConnectInterrupt() → (콜백) dk_interrupt() → (콜백) dk_run_interrupt()
 *  호출하는 곳 : dk_interrupt()(주소를 넘김)
 *  호출하는 함수 : dk_enter(), dk_set_irql(), LockForSpinLock(), UnlockForSpinLock(), dk_leave(), dk_run_dpcs()
 */
static void dk_run_interrupt( pciDev_t* irq )
{
    DK_CONTEXT context;
    dk_enter( &context );
    dk_set_irql( DK_DEVICE_IRQL );
    LockForSpinLock( &gs_interruptLock );
    for( int i = 0 ; i < DK_MAX_INTERRUPTS ; i++ )
        if( gs_interrupts[ i ].used && gs_interrupts[ i ].irq == ( ULONG )( QWORD )irq )
            gs_interrupts[ i ].routine( &gs_interrupts[ i ], gs_interrupts[ i ].context );
    UnlockForSpinLock( &gs_interruptLock );
    dk_leave( &context );
    if( context.irql < DISPATCH_LEVEL ) dk_run_dpcs();
}

/**
 *  인터럽트 함수의 목록 잠그기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMDeregisterInterruptEx() → dk_lock_interrupts()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → DriverNtos_Tick() → (콜백) nt_tick() → DriverNdis_Poll() → dk_lock_interrupts()
 *  호출하는 곳 : dk_run_isr(), nd_NdisMDeregisterInterruptEx(), nd_NdisMSynchronizeWithInterruptEx(), DriverNdis_Poll(), nd_remove(), nd_add_device(), dk_KeAcquireInterruptSpinLock()
 *  호출하는 함수 : LockForSpinLock()
 */
void dk_lock_interrupts( void )   { LockForSpinLock( &gs_interruptLock ); }
/**
 *  인터럽트 함수의 목록 풀기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMDeregisterInterruptEx() → dk_unlock_interrupts()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → DriverNtos_Tick() → (콜백) nt_tick() → DriverNdis_Poll() → dk_unlock_interrupts()
 *  호출하는 곳 : dk_run_isr(), nd_NdisMDeregisterInterruptEx(), nd_NdisMSynchronizeWithInterruptEx(), DriverNdis_Poll(), nd_remove(), nd_add_device(), dk_KeReleaseInterruptSpinLock()
 *  호출하는 함수 : UnlockForSpinLock()
 */
void dk_unlock_interrupts( void ) { UnlockForSpinLock( &gs_interruptLock ); }

/**
 *  등록된 인터럽트 함수 하나를 직접 부르기 (NDIS가 쓴다)
 *
 *  입력   : interrupt (PVOID) - 등록 정보
 *  반환   : BOOL - 이 장치의 인터럽트였으면 TRUE
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : dk_lock_interrupts(), dk_enter(), dk_set_irql(), dk_leave(), dk_unlock_interrupts()
 */
BOOL dk_run_isr( PVOID interrupt )
{
    DK_INTERRUPT* p = ( DK_INTERRUPT* )interrupt;
    DK_CONTEXT context;
    BOOL handled = FALSE;
    dk_lock_interrupts();
    dk_enter( &context );
    dk_set_irql( DK_DEVICE_IRQL );
    if( p->used ) handled = p->routine( p, p->context ) ? TRUE : FALSE;
    dk_leave( &context );
    dk_unlock_interrupts();
    return handled;
}

/**
 *  XMM 레지스터를 저장하고 함수를 부른 뒤 되돌리기
 *
 *  기능   : irq.c는 처리 함수에 장치 포인터를 그대로 넘긴다. 여기서는 IRQ 번호를 담는다.
 *           인터럽트 진입 코드는 XMM을 저장하지 않고, TS가 켜진 채 XMM을 쓰면 예외 7이 같은 IST 스택을 덮어쓴다.
 *           드라이버와 NTAPI 함수는 XMM을 쓰므로 여기서 저장하고 되돌린다
 *           커널의 인터럽트 입구는 XMM을 저장하지 않지만 드라이버는 XMM을 쓰기 때문이다
 *  입력   : run (void ( * )( void* )) - 부를 함수
 *           argument (void*) - 함수에 넘길 값
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → DriverNtos_Tick() → dk_run_in_interrupt()
 *           또는 드라이버(.sys) → [gs_ntExports] dk_IoConnectInterrupt() → (콜백) dk_interrupt() → dk_run_in_interrupt()
 *  호출하는 곳 : dk_interrupt(), DriverNtos_Tick()
 *  호출하는 함수 : ClearTS, SaveFPUContext, LoadFPUContext, SetTS
 */
void dk_run_in_interrupt( void ( *run )( void* ), void* argument )
{
    BYTE fpu[ 512 ] __attribute__(( aligned( 16 ) ));
    QWORD cr0;
    __asm__ volatile( "mov %%cr0, %0" : "=r"( cr0 ) );
    ClearTS();
    SaveFPUContext( fpu );
    run( argument );
    LoadFPUContext( fpu );
    // [비트] CR0의 비트 3(TS) = 실수 레지스터를 아직 쓰지 않는 상태. 켜져 있었으면 다시 켠다
    if( cr0 & 8 ) SetTS();
}

/**
 *  IRQ가 왔을 때 커널이 부르는 함수
 *
 *  입력   : irq (pciDev_t*) - IRQ 번호
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_IoConnectInterrupt() → (콜백) dk_interrupt()
 *  호출하는 곳 : dk_IoConnectInterrupt()(주소를 넘김)
 *  호출하는 함수 : dk_run_in_interrupt(), dk_run_interrupt()(주소를 넘김)
 */
static void dk_interrupt( pciDev_t* irq ) { dk_run_in_interrupt( ( void ( * )( void* ) )dk_run_interrupt, irq ); }

/**
 *  드라이버의 인터럽트 함수 등록
 *
 *  입력   : routine (PKSERVICE_ROUTINE) - 인터럽트 함수
 *           context (PVOID) - 드라이버가 맡긴 값
 *           lock (KSPIN_LOCK*) - 스핀락
 *           vector (ULONG) - IRQ 번호 (0~15)
 *           irql (KIRQL) - 쓰지 않는다
 *           syncIrql (KIRQL) - 쓰지 않는다
 *           mode (ULONG) - 쓰지 않는다
 *           share (BOOLEAN) - 쓰지 않는다 (항상 나누어 쓴다)
 *           affinity (KAFFINITY) - 쓰지 않는다
 *           saveFloat (BOOLEAN) - 쓰지 않는다 (항상 저장한다)
 *  출력   : interrupt (PVOID*) - 등록 정보
 *  반환   : NTSTATUS - 성공이면 STATUS_SUCCESS
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_IoConnectInterrupt()
 *  등록된 표 : gs_ntExports
 *  호출하는 곳 : nd_NdisMRegisterInterruptEx(), dk_IoConnectInterruptEx()
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock(), irq_installPCIHandler(), dk_interrupt()(주소를 넘김)
 */
NTSTATUS NTAPI dk_IoConnectInterrupt( PVOID* interrupt, PKSERVICE_ROUTINE routine, PVOID context, KSPIN_LOCK* lock,
                                             ULONG vector, KIRQL irql, KIRQL syncIrql, ULONG mode, BOOLEAN share,
                                             KAFFINITY affinity, BOOLEAN saveFloat )
{
    ( void )lock; ( void )irql; ( void )syncIrql; ( void )mode; ( void )share; ( void )affinity; ( void )saveFloat;
    *interrupt = NULL;
    if( vector >= 16 || !routine ) return STATUS_INVALID_PARAMETER;
    LockForSpinLock( &gs_interruptLock );
    for( int i = 0 ; i < DK_MAX_INTERRUPTS ; i++ )
        if( !gs_interrupts[ i ].used )
        {
            gs_interrupts[ i ].irq = vector;
            gs_interrupts[ i ].routine = routine;
            gs_interrupts[ i ].context = context;
            gs_interrupts[ i ].used = TRUE;
            *interrupt = &gs_interrupts[ i ];
            break;
        }
    BOOL install = ( *interrupt && !gs_irqInstalled[ vector ] ) ? TRUE : FALSE;
    if( install ) gs_irqInstalled[ vector ] = TRUE;
    UnlockForSpinLock( &gs_interruptLock );
    if( install ) irq_installPCIHandler( vector, ( void* )dk_interrupt, ( pciDev_t* )( QWORD )vector );
    return *interrupt ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

/**
 *  인터럽트 함수 등록 풀기
 *
 *  입력   : interrupt (PVOID) - 등록 정보
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_IoDisconnectInterrupt()
 *  등록된 표 : gs_ntExports
 *  호출하는 곳 : nd_NdisMDeregisterInterruptEx(), dk_IoDisconnectInterruptEx()
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock()
 */
void NTAPI dk_IoDisconnectInterrupt( PVOID interrupt )
{
    DK_INTERRUPT* p = ( DK_INTERRUPT* )interrupt;
    if( !p ) return;
    LockForSpinLock( &gs_interruptLock );               // 실행 중인 처리 함수가 끝나기를 기다린다
    p->used = FALSE;
    UnlockForSpinLock( &gs_interruptLock );
}

/* ---------------------------------------------------------------------------
 * 이벤트, 시간, 스레드
 * ------------------------------------------------------------------------- */
typedef struct
{
    DISPATCHER_HEADER header;                           // 맨 앞: 드라이버가 받는 스레드 객체
    volatile int      refs;                             // 실행 중 1 + 핸들 1 + 참조
    QWORD             taskId;
    PKSTART_ROUTINE   routine;
    PVOID             context;
    DRIVER_IMAGE*     image;
    void*             pcr;
} DK_THREAD;

static DK_THREAD gs_threads[ DK_MAX_THREADS ];

/**
 *  이벤트 준비
 *
 *  입력   : type (EVENT_TYPE) - 알림 이벤트(켜진 채로 남음) 또는 동기화 이벤트(하나만 깨우고 꺼짐)
 *           state (BOOLEAN) - 처음 상태
 *  출력   : event (KEVENT*) - 이벤트
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeInitializeEvent()
 *  등록된 표 : gs_ntExports
 *  호출하는 곳 : DriverKernel_CallPnp(), nd_add_device(), nd_NdisInitializeEvent()
 *  호출하는 함수 : memset()
 */
void NTAPI dk_KeInitializeEvent( KEVENT* event, EVENT_TYPE type, BOOLEAN state )
{
    memset( event, 0, sizeof( *event ) );
    event->Header.Type = ( UCHAR )type;
    event->Header.Size = sizeof( *event ) / 4;
    event->Header.SignalState = state ? 1 : 0;
}

/**
 *  이벤트 켜기 (기다리던 스레드가 깨어난다)
 *
 *  입력   : event (KEVENT*) - 이벤트
 *           increment (LONG) - 쓰지 않는다
 *           wait (BOOLEAN) - 쓰지 않는다
 *  반환   : LONG - 전의 상태
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeSetEvent()
 *  등록된 표 : gs_ntExports
 *  호출하는 곳 : dk_IofCompleteRequest(), nd_complete(), nd_NdisSetEvent(), DriverNtos_CompleteBuiltIrp()
 */
LONG NTAPI dk_KeSetEvent( KEVENT* event, LONG increment, BOOLEAN wait )
{
    ( void )increment; ( void )wait;
    return __atomic_exchange_n( &event->Header.SignalState, 1, __ATOMIC_ACQ_REL );
}

/**
 *  이벤트 끄기
 *
 *  입력   : event (KEVENT*) - 이벤트
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeClearEvent()
 *  등록된 표 : gs_exports, gs_ntExports
 *  호출하는 곳 : nd_set_oid(), nd_restart(), nd_pause(), nd_check_hang()
 */
void NTAPI dk_KeClearEvent( KEVENT* event ) { __atomic_store_n( &event->Header.SignalState, 0, __ATOMIC_RELEASE ); }

/**
 *  지금 태스크의 번호
 *
 *  입력   : 없음
 *  반환   : QWORD - 번호
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeReleaseMutex() → dk_task_id()
 *  호출하는 곳 : dk_try_acquire(), dk_KeReleaseMutex(), dk_current_thread()
 *  호출하는 함수 : SetInterruptFlag(), GetRunningTask(), GetAPICID()
 */
static QWORD dk_task_id( void )
{
    BOOL previous = SetInterruptFlag( FALSE );
    TCB* task = GetRunningTask( GetAPICID() );
    QWORD id = task ? task->stLink.qwID : 0;
    SetInterruptFlag( previous );
    return id;
}

/**
 *  기다리던 객체를 얻을 수 있으면 얻기
 *
 *  기능   : 기다리던 객체가 신호 상태이면 가져온다
 *           이벤트, 세마포어, 뮤텍스, 스레드, 타이머마다 방법이 다르다
 *  입력   : h (DISPATCHER_HEADER*) - 객체의 머리
 *  반환   : BOOL - 얻었으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeWaitForSingleObject() → dk_try_acquire()
 *  호출하는 곳 : dk_KeWaitForMultipleObjects(), dk_KeWaitForSingleObject()
 *  호출하는 함수 : dk_task_id()
 */
static BOOL dk_try_acquire( DISPATCHER_HEADER* h )
{
    LONG state = __atomic_load_n( &h->SignalState, __ATOMIC_ACQUIRE );
    switch( h->Type )
    {
    case SynchronizationEvent:
    case DK_TYPE_SYNCTIMER:
        return __sync_bool_compare_and_swap( &h->SignalState, 1, 0 ) ? TRUE : FALSE;
    case DK_TYPE_SEMAPHORE:
        while( state > 0 )
        {
            if( __sync_bool_compare_and_swap( &h->SignalState, state, state - 1 ) ) return TRUE;
            state = __atomic_load_n( &h->SignalState, __ATOMIC_ACQUIRE );
        }
        return FALSE;
    case DK_TYPE_MUTEX:                                 // 가진 태스크는 다시 가져갈 수 있다 (상태가 음수가 된다)
        if( state <= 0 && ( ( KMUTANT* )h )->OwnerThread == dk_task_id() )
        {
            __sync_fetch_and_sub( &h->SignalState, 1 );
            return TRUE;
        }
        if( !__sync_bool_compare_and_swap( &h->SignalState, 1, 0 ) ) return FALSE;
        ( ( KMUTANT* )h )->OwnerThread = dk_task_id();
        return TRUE;
    }
    return ( state > 0 ) ? TRUE : FALSE;
}

/**
 *  뮤텍스 놓기
 *
 *  입력   : mutex (KMUTANT*) - 뮤텍스
 *           wait (BOOLEAN) - 쓰지 않는다
 *  반환   : LONG - 전의 상태
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeReleaseMutex()
 *  등록된 표 : gs_ntExports
 *  호출하는 함수 : dk_task_id()
 */
LONG NTAPI dk_KeReleaseMutex( KMUTANT* mutex, BOOLEAN wait )
{
    ( void )wait;
    LONG state = mutex->Header.SignalState;
    if( mutex->OwnerThread != dk_task_id() ) return state;
    if( state == 0 ) mutex->OwnerThread = 0;
    __sync_fetch_and_add( &mutex->Header.SignalState, 1 );
    return state;
}

/**
 *  여러 객체 가운데 하나(또는 모두)를 기다리기
 *
 *  입력   : count (ULONG) - 객체의 수
 *           objects (PVOID[]) - 객체들
 *           type (ULONG) - 0 = 모두, 1 = 하나
 *           reason (ULONG) - 쓰지 않는다
 *           mode (CHAR) - 쓰지 않는다
 *           alertable (BOOLEAN) - 쓰지 않는다
 *           timeout (LARGE_INTEGER*) - 최대 시간 (음수 = 지금부터 100ns 단위), NULL이면 끝까지 기다린다
 *           blocks (PVOID) - 쓰지 않는다
 *  반환   : NTSTATUS - 얻은 객체의 번호, 시간이 지나면 STATUS_TIMEOUT
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeWaitForMultipleObjects()
 *  등록된 표 : gs_ntExports
 *  호출하는 함수 : GetTickCount(), dk_try_acquire(), dk_can_wait(), Sleep()
 */
NTSTATUS NTAPI dk_KeWaitForMultipleObjects( ULONG count, PVOID objects[], ULONG type, ULONG reason, CHAR mode,
                                            BOOLEAN alertable, LARGE_INTEGER* timeout, PVOID blocks )
{
    QWORD start = GetTickCount();
    // [비트] 시간을 정하지 않으면 가장 큰 수(모든 비트가 1)로 두어 끝까지 기다린다
    QWORD limit = !timeout ? ~0ULL : timeout->QuadPart < 0 ? ( QWORD )( -timeout->QuadPart + 9999 ) / 10000 : 0;
    ( void )reason; ( void )mode; ( void )alertable; ( void )blocks;
    while( TRUE )
    {
        ULONG ready = 0;
        for( ULONG i = 0 ; i < count ; i++ )
        {
            DISPATCHER_HEADER* h = ( DISPATCHER_HEADER* )objects[ i ];
            if( type == 1 ) { if( dk_try_acquire( h ) ) return ( NTSTATUS )i; }     // WaitAny
            else if( h->SignalState > 0 ) ready++;
        }
        if( type == 0 && ready == count )
        {
            for( ULONG i = 0 ; i < count ; i++ ) dk_try_acquire( ( DISPATCHER_HEADER* )objects[ i ] );
            return STATUS_SUCCESS;
        }
        if( GetTickCount() - start >= limit || !dk_can_wait() ) return STATUS_TIMEOUT;
        Sleep( 1 );
    }
}

/**
 *  객체 하나를 기다리기
 *
 *  입력   : object (PVOID) - 객체
 *           reason (ULONG) - 쓰지 않는다
 *           mode (CHAR) - 쓰지 않는다
 *           alertable (BOOLEAN) - 쓰지 않는다
 *           timeout (LARGE_INTEGER*) - 최대 시간 (음수 = 지금부터 100ns 단위), NULL이면 끝까지 기다린다
 *  반환   : NTSTATUS - 성공이면 STATUS_SUCCESS, 시간이 지나면 STATUS_TIMEOUT
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeWaitForSingleObject()
 *  등록된 표 : gs_ntExports
 *  호출하는 곳 : DriverKernel_CallPnp(), nd_wait(), nd_NdisWaitEvent()
 *  호출하는 함수 : GetTickCount(), dk_try_acquire(), dk_can_wait(), Sleep()
 */
NTSTATUS NTAPI dk_KeWaitForSingleObject( PVOID object, ULONG reason, CHAR mode, BOOLEAN alertable, LARGE_INTEGER* timeout )
{
    DISPATCHER_HEADER* h = ( DISPATCHER_HEADER* )object;
    QWORD start = GetTickCount();
    // [비트] 시간을 정하지 않으면 가장 큰 수(모든 비트가 1)로 두어 끝까지 기다린다
    QWORD limit = !timeout ? ~0ULL : timeout->QuadPart < 0 ? ( QWORD )( -timeout->QuadPart + 9999 ) / 10000 : 0;
    ( void )reason; ( void )mode; ( void )alertable;
    while( TRUE )
    {
        if( dk_try_acquire( h ) ) return STATUS_SUCCESS;
        if( GetTickCount() - start >= limit || !dk_can_wait() ) return STATUS_TIMEOUT;
        Sleep( 1 );
    }
}

/**
 *  정한 시간 동안 쉬기
 *
 *  입력   : mode (CHAR) - 쓰지 않는다
 *           alertable (BOOLEAN) - 쓰지 않는다
 *           interval (LARGE_INTEGER*) - 시간 (음수, 100ns 단위)
 *  반환   : NTSTATUS - STATUS_SUCCESS
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeDelayExecutionThread()
 *  등록된 표 : gs_ntExports
 *  호출하는 함수 : Sleep()
 */
static NTSTATUS NTAPI dk_KeDelayExecutionThread( CHAR mode, BOOLEAN alertable, LARGE_INTEGER* interval )
{
    ( void )mode; ( void )alertable;
    if( interval->QuadPart < 0 ) Sleep( ( QWORD )( -interval->QuadPart + 9999 ) / 10000 );
    return STATUS_SUCCESS;
}

/**
 *  CPU를 놓지 않고 짧게 기다리기
 *
 *  입력   : microseconds (ULONG) - 시간 (백만분의 1초)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeStallExecutionProcessor()
 *  등록된 표 : gs_ntExports
 *  호출하는 함수 : ReadTSC, Pause
 */
static void NTAPI dk_KeStallExecutionProcessor( ULONG microseconds )
{
    QWORD start = ReadTSC();
    while( ReadTSC() - start < ( QWORD )microseconds * gs_tscPerUs ) Pause();
}

/**
 *  부팅한 뒤의 시간 (1초에 천만 번)
 *
 *  기능   : 부팅한 뒤의 시간, 10MHz
 *  입력   : 없음
 *  출력   : frequency (LARGE_INTEGER*) - 1초에 몇 번인지, NULL이면 받지 않는다
 *  반환   : LARGE_INTEGER - 시간
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeQueryPerformanceCounter()
 *  등록된 표 : gs_ntExports
 *  호출하는 함수 : ReadTSC
 */
static LARGE_INTEGER NTAPI dk_KeQueryPerformanceCounter( LARGE_INTEGER* frequency )
{
    LARGE_INTEGER now;
    QWORD tsc = ReadTSC();
    now.QuadPart = ( LONGLONG )( tsc / gs_tscPerUs * 10 + tsc % gs_tscPerUs * 10 / gs_tscPerUs );
    if( frequency ) frequency->QuadPart = 10000000;
    return now;
}

/**
 *  드라이버 스레드의 참조 하나 줄이기
 *
 *  입력   : t (DK_THREAD*) - 드라이버 스레드
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_PsTerminateSystemThread() → dk_thread_release()
 *  호출하는 곳 : dk_PsTerminateSystemThread()
 */
static void dk_thread_release( DK_THREAD* t ) { __sync_fetch_and_sub( &t->refs, 1 ); }

/**
 *  지금 태스크가 드라이버의 스레드면 그 정보
 *
 *  입력   : 없음
 *  반환   : DK_THREAD* - 스레드, 아니면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_PsTerminateSystemThread() → dk_current_thread()
 *  호출하는 곳 : dk_PsTerminateSystemThread(), dk_thread_entry()
 *  호출하는 함수 : dk_task_id()
 */
static DK_THREAD* dk_current_thread( void )
{
    QWORD id = dk_task_id();
    for( int i = 0 ; i < DK_MAX_THREADS ; i++ )
        if( gs_threads[ i ].refs > 0 && gs_threads[ i ].taskId == id && id ) return &gs_threads[ i ];
    return NULL;
}

/**
 *  드라이버 스레드 끝내기 (돌아오지 않는다)
 *
 *  입력   : status (NTSTATUS) - 쓰지 않는다
 *  반환   : NTSTATUS - 드라이버의 스레드가 아니면 STATUS_INVALID_PARAMETER
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_PsTerminateSystemThread()
 *  등록된 표 : gs_ntExports
 *  호출하는 곳 : dk_thread_entry()
 *  호출하는 함수 : dk_current_thread(), dk_set_task_pcr(), dk_free_pcr(), dk_thread_release(), ExitTask()
 */
static NTSTATUS NTAPI dk_PsTerminateSystemThread( NTSTATUS status )
{
    ( void )status;
    DK_THREAD* t = dk_current_thread();
    if( !t ) return STATUS_INVALID_PARAMETER;
    t->taskId = 0;
    dk_set_task_pcr( NULL );
    dk_free_pcr( t->pcr );
    __sync_fetch_and_sub( &t->image->threads, 1 );
    __atomic_store_n( &t->header.SignalState, 1, __ATOMIC_RELEASE );
    dk_thread_release( t );
    ExitTask();
    return STATUS_SUCCESS;
}

/**
 *  드라이버 스레드의 시작: GS를 맞추고 드라이버의 함수를 부른다
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_PsCreateSystemThread() → (태스크) dk_thread_entry()
 *  호출하는 곳 : dk_PsCreateSystemThread()(주소를 넘김)
 *  호출하는 함수 : dk_current_thread(), Sleep(), dk_set_task_pcr(), dk_PsTerminateSystemThread()
 */
static void dk_thread_entry( void )
{
    DK_THREAD* t;
    while( ( t = dk_current_thread() ) == NULL ) Sleep( 1 );    // 만든 쪽이 태스크 ID를 적을 때까지
    dk_set_task_pcr( t->pcr );
    t->routine( t->context );
    dk_PsTerminateSystemThread( STATUS_SUCCESS );
}

/**
 *  드라이버의 스레드 만들기
 *
 *  입력   : access (ULONG) - 쓰지 않는다
 *           attributes (PVOID) - 쓰지 않는다
 *           process (HANDLE) - 쓰지 않는다
 *           clientId (PVOID) - 쓰지 않는다
 *           routine (PKSTART_ROUTINE) - 스레드가 실행할 함수
 *           context (PVOID) - 드라이버가 맡긴 값
 *  출력   : handle (HANDLE*) - 스레드의 핸들
 *  반환   : NTSTATUS - 성공이면 STATUS_SUCCESS
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_PsCreateSystemThread()
 *  등록된 표 : gs_ntExports
 *  호출하는 함수 : dk_image_from_address(), LockForSpinLock(), memset(), UnlockForSpinLock(), dk_create_pcr(), CreateTask(), dk_thread_entry()(주소를 넘김), dk_free_pcr()
 */
static NTSTATUS NTAPI dk_PsCreateSystemThread( HANDLE* handle, ULONG access, PVOID attributes, HANDLE process, PVOID clientId,
                                               PKSTART_ROUTINE routine, PVOID context )
{
    DRIVER_IMAGE* image = dk_image_from_address( ( QWORD )routine );
    DK_THREAD* t = NULL;
    ( void )access; ( void )attributes; ( void )process; ( void )clientId;
    if( !image ) return STATUS_INVALID_PARAMETER;
    LockForSpinLock( &gs_threadLock );
    for( int i = 0 ; i < DK_MAX_THREADS && !t ; i++ )
        if( gs_threads[ i ].refs == 0 )
        {
            t = &gs_threads[ i ];
            memset( t, 0, sizeof( *t ) );
            t->refs = 2;
        }
    UnlockForSpinLock( &gs_threadLock );
    if( !t ) return STATUS_INSUFFICIENT_RESOURCES;
    t->header.Type = DK_TYPE_THREAD;
    t->routine = routine;
    t->context = context;
    t->image = image;
    t->pcr = dk_create_pcr( t );
    __sync_fetch_and_add( &image->threads, 1 );
    // [비트] TASK_FLAGS_MEDIUM, TASK_FLAGS_THREAD, TASK_FLAGS_SYSTEM 표시를 함께 쓴다
    TCB* task = CreateTask( TASK_FLAGS_MEDIUM | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM, 0, 0,
                            ( QWORD )dk_thread_entry, TASK_LOADBALANCINGID );
    if( !task )
    {
        __sync_fetch_and_sub( &image->threads, 1 );
        dk_free_pcr( t->pcr );
        t->refs = 0;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    t->taskId = task->stLink.qwID;
    *handle = t;
    return STATUS_SUCCESS;
}

/**
 *  주소가 드라이버 스레드의 객체인가
 *
 *  입력   : object (const void*) - 주소
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ZwClose() → dk_is_thread()
 *  호출하는 곳 : dk_ZwClose(), dk_ObReferenceObjectByHandle(), dk_ObfReferenceObject(), dk_ObfDereferenceObject()
 */
BOOL dk_is_thread( const void* object )
{
    return ( ( const BYTE* )object >= ( const BYTE* )gs_threads &&
             ( const BYTE* )object < ( const BYTE* )( gs_threads + DK_MAX_THREADS ) ) ? TRUE : FALSE;
}

/**
 *  스레드 객체의 참조 수 바꾸기
 *
 *  입력   : thread (PVOID) - 스레드
 *           count (int) - 더할 수
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ZwClose() → dk_thread_reference()
 *  호출하는 곳 : dk_ZwClose(), dk_ObReferenceObjectByHandle(), dk_ObfReferenceObject(), dk_ObfDereferenceObject()
 */
void dk_thread_reference( PVOID thread, int count ) { __sync_fetch_and_add( &( ( DK_THREAD* )thread )->refs, count ); }

/* ---------------------------------------------------------------------------
 * 장치 객체와 IRP
 * ------------------------------------------------------------------------- */
/**
 *  장치 객체 만들기
 *
 *  입력   : driver (DRIVER_OBJECT*) - 드라이버
 *           extensionSize (ULONG) - 드라이버가 쓸 자리의 바이트 수
 *           name (UNICODE_STRING*) - 쓰지 않는다
 *           type (ULONG) - 장치의 종류
 *           characteristics (ULONG) - 특징
 *           exclusive (BOOLEAN) - 쓰지 않는다
 *  출력   : device (DEVICE_OBJECT**) - 만든 객체
 *  반환   : NTSTATUS - 성공이면 STATUS_SUCCESS
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_IoCreateDevice()
 *  등록된 표 : gs_ntExports
 *  호출하는 곳 : nd_add_device(), nd_NdisRegisterDeviceEx(), dk_IoCreateDeviceSecure()
 *  호출하는 함수 : AllocateMemory(), memset()
 */
NTSTATUS NTAPI dk_IoCreateDevice( DRIVER_OBJECT* driver, ULONG extensionSize, UNICODE_STRING* name, ULONG type,
                                         ULONG characteristics, BOOLEAN exclusive, DEVICE_OBJECT** device )
{
    ( void )name; ( void )exclusive;
    // [비트] 16의 배수로 올린다
    DWORD size = sizeof( DEVICE_OBJECT ) + ( ( extensionSize + 15 ) & ~15U );
    DEVICE_OBJECT* d = ( DEVICE_OBJECT* )AllocateMemory( size + 128 );
    *device = NULL;
    if( !d ) return STATUS_INSUFFICIENT_RESOURCES;
    memset( d, 0, size + 128 );
    d->Type = 3;
    d->Size = ( USHORT )( sizeof( DEVICE_OBJECT ) + extensionSize );
    d->DriverObject = driver;
    d->Flags = DO_DEVICE_INITIALIZING;
    d->Characteristics = characteristics;
    d->DeviceType = type;
    d->StackSize = 1;
    d->DeviceExtension = extensionSize ? ( PVOID )( d + 1 ) : NULL;
    d->DeviceObjectExtension = ( BYTE* )d + size;
    d->NextDevice = driver->DeviceObject;
    driver->DeviceObject = d;
    *device = d;
    return STATUS_SUCCESS;
}

/**
 *  장치 객체 없애기
 *
 *  입력   : device (DEVICE_OBJECT*) - 장치 객체
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_IoDeleteDevice()
 *  등록된 표 : gs_ntExports
 *  호출하는 곳 : nd_remove(), nd_NdisDeregisterDeviceEx()
 *  호출하는 함수 : FreeMemory()
 */
void NTAPI dk_IoDeleteDevice( DEVICE_OBJECT* device )
{
    if( !device ) return;
    for( DEVICE_OBJECT** p = &device->DriverObject->DeviceObject ; *p ; p = &( *p )->NextDevice )
        if( *p == device ) { *p = device->NextDevice; break; }
    FreeMemory( device );
}

/**
 *  장치 스택의 맨 위에 객체 올리기
 *
 *  입력   : source (DEVICE_OBJECT*) - 올릴 객체
 *           target (DEVICE_OBJECT*) - 스택 안의 객체
 *  반환   : DEVICE_OBJECT* - 바로 아래에 있는 객체
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_IoAttachDeviceToDeviceStack()
 *  등록된 표 : gs_ntExports
 *  호출하는 곳 : nd_add_device(), dk_IoAttachDeviceToDeviceStackSafe()
 */
DEVICE_OBJECT* NTAPI dk_IoAttachDeviceToDeviceStack( DEVICE_OBJECT* source, DEVICE_OBJECT* target )
{
    while( target->AttachedDevice ) target = target->AttachedDevice;
    target->AttachedDevice = source;
    source->StackSize = ( CHAR )( target->StackSize + 1 );
    return target;
}

/**
 *  장치 스택에서 위의 객체 떼기
 *
 *  입력   : target (DEVICE_OBJECT*) - 아래에 있는 객체
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_IoDetachDevice()
 *  등록된 표 : gs_ntExports
 *  호출하는 곳 : nd_remove()
 */
void NTAPI dk_IoDetachDevice( DEVICE_OBJECT* target ) { target->AttachedDevice = NULL; }

/**
 *  요청을 장치의 드라이버에게 보내기
 *
 *  기능   : 요청 안의 매개변수 칸을 하나 내리고, 요청의 종류에 맞는 드라이버의 함수를 부른다
 *  입력   : device (DEVICE_OBJECT*) - 장치 객체
 *           irp (IRP*) - 요청
 *  반환   : NTSTATUS - 드라이버가 돌려준 결과
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_IofCallDriver()
 *  등록된 표 : gs_exports, gs_ntExports
 *  호출하는 곳 : DriverKernel_CallPnp(), nd_dispatch()
 */
NTSTATUS NTAPI dk_IofCallDriver( DEVICE_OBJECT* device, IRP* irp )
{
    irp->CurrentLocation--;
    irp->CurrentStackLocation--;
    IO_STACK_LOCATION* s = irp->CurrentStackLocation;
    s->DeviceObject = device;
    // [비트] 요청의 종류는 28가지이므로 아래 5비트만 쓴다
    return device->DriverObject->MajorFunction[ s->MajorFunction & 0x1F ]( device, irp );
}

/**
 *  요청 끝내기: 아래에서 위로 올라가며 완료 함수를 부른다
 *
 *  기능   : 완료 함수가 STATUS_MORE_PROCESSING_REQUIRED를 돌려주면 거기서 멈춘다
 *  입력   : irp (IRP*) - 요청
 *           boost (CHAR) - 쓰지 않는다
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_IofCompleteRequest()
 *  등록된 표 : gs_ntExports
 *  호출하는 곳 : DriverKernel_CompleteRequest()
 *  호출하는 함수 : DriverNtos_CompleteBuiltIrp(), dk_KeSetEvent()
 */
static void NTAPI dk_IofCompleteRequest( IRP* irp, CHAR boost )
{
    ( void )boost;
    while( irp->CurrentLocation <= irp->StackCount )
    {
        IO_STACK_LOCATION* s = irp->CurrentStackLocation;
        irp->CurrentLocation++;
        irp->CurrentStackLocation++;
        BOOL last = ( irp->CurrentLocation > irp->StackCount ) ? TRUE : FALSE;
        // [비트] "나중에 끝낸다"고 표시했는지 확인한다
        irp->PendingReturned = ( s->Control & SL_PENDING_RETURNED ) ? TRUE : FALSE;
        if( s->CompletionRoutine &&
            // [비트] 성공했을 때와 실패했을 때 가운데 부르기로 한 때인지 확인한다
            ( s->Control & ( NT_SUCCESS( irp->IoStatus.u.Status ) ? SL_INVOKE_ON_SUCCESS : SL_INVOKE_ON_ERROR ) ) )
        {
            if( s->CompletionRoutine( last ? NULL : irp->CurrentStackLocation->DeviceObject, irp, s->Context ) ==
                STATUS_MORE_PROCESSING_REQUIRED )
                return;
        }
        else if( irp->PendingReturned && !last )
            // [비트] 위 칸에도 "나중에 끝냈다"는 표시를 남긴다
            irp->CurrentStackLocation->Control |= SL_PENDING_RETURNED;
    }
    if( irp->AllocationFlags ) DriverNtos_CompleteBuiltIrp( irp );
    else if( irp->UserEvent ) dk_KeSetEvent( irp->UserEvent, 0, FALSE );
}

/**
 *  결과를 적고 요청 끝내기
 *
 *  입력   : irp (IRP*) - 요청
 *           status (NTSTATUS) - 결과
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (콜백) dm_bus_dispatch() → DriverKernel_CompleteRequest()
 *           또는 드라이버(.sys) → [gs_exports] nd_NdisMRegisterMiniportDriver() → (콜백) nd_dispatch() → DriverKernel_CompleteRequest()
 *  호출하는 곳 : dk_invalid_request(), dm_bus_dispatch(), nd_dispatch()
 *  호출하는 함수 : dk_IofCompleteRequest()
 */
void DriverKernel_CompleteRequest( IRP* irp, NTSTATUS status )
{
    irp->IoStatus.u.Status = status;
    dk_IofCompleteRequest( irp, 0 );
}

/**
 *  드라이버가 처리하지 않는 요청의 기본 처리
 *
 *  기능   : 드라이버가 채우지 않은 MajorFunction
 *  입력   : device (DEVICE_OBJECT*) - 장치 객체
 *           irp (IRP*) - 요청
 *  반환   : NTSTATUS - STATUS_INVALID_DEVICE_REQUEST
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind_all() → dm_bind() → dm_start_file() → DriverKernel_Load() → (콜백) dk_invalid_request()
 *  호출하는 곳 : DriverKernel_Load()(주소를 넘김)
 *  호출하는 함수 : DriverKernel_CompleteRequest()
 */
static NTSTATUS NTAPI dk_invalid_request( DEVICE_OBJECT* device, IRP* irp )
{
    ( void )device;
    DriverKernel_CompleteRequest( irp, STATUS_INVALID_DEVICE_REQUEST );
    return STATUS_INVALID_DEVICE_REQUEST;
}

/**
 *  장치 스택에 플러그 앤 플레이 요청을 보내고 끝나기를 기다리기 (최대 10초)
 *
 *  기능   : 장치 스택의 맨 위에 플러그 앤 플레이 IRP를 보내고 끝나기를 기다린다
 *  입력   : pdo (DEVICE_OBJECT*) - 스택의 맨 아래 객체
 *           minor (UCHAR) - 요청의 종류 (IRP_MN_START_DEVICE 등)
 *           resources (CM_RESOURCE_LIST*) - 장치가 쓰는 주소와 인터럽트, 없으면 NULL
 *  반환   : NTSTATUS - 드라이버의 결과, 시간이 지나면 STATUS_IO_TIMEOUT
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (태스크) dm_task() → dm_update() → dm_stop_file() → DriverKernel_CallPnp()
 *  호출하는 곳 : dm_stop_file(), dm_start_file()
 *  호출하는 함수 : AllocateMemory(), memset(), dk_KeInitializeEvent(), dk_enter(), dk_IofCallDriver(), dk_leave(), dk_KeWaitForSingleObject(), FreeMemory()
 */
NTSTATUS DriverKernel_CallPnp( DEVICE_OBJECT* pdo, UCHAR minor, CM_RESOURCE_LIST* resources )
{
    DEVICE_OBJECT* top = pdo;
    while( top->AttachedDevice ) top = top->AttachedDevice;
    int stackCount = top->StackSize;
    int irpSize = sizeof( IRP ) + stackCount * sizeof( IO_STACK_LOCATION );
    IRP* irp = ( IRP* )AllocateMemory( irpSize + sizeof( KEVENT ) );
    if( !irp ) return STATUS_INSUFFICIENT_RESOURCES;
    memset( irp, 0, irpSize );
    KEVENT* event = ( KEVENT* )( ( BYTE* )irp + irpSize );
    dk_KeInitializeEvent( event, NotificationEvent, FALSE );
    irp->Type = 6;
    irp->Size = ( USHORT )irpSize;
    irp->StackCount = ( CHAR )stackCount;
    irp->CurrentLocation = ( CHAR )( stackCount + 1 );
    irp->CurrentStackLocation = DK_FIRST_STACK( irp ) + stackCount;
    irp->IoStatus.u.Status = STATUS_NOT_SUPPORTED;
    irp->UserEvent = event;
    IO_STACK_LOCATION* s = IoGetNextIrpStackLocation( irp );
    s->MajorFunction = IRP_MJ_PNP;
    s->MinorFunction = minor;
    s->Parameters.StartDevice.AllocatedResources = resources;
    s->Parameters.StartDevice.AllocatedResourcesTranslated = resources;

    DK_CONTEXT context;
    dk_enter( &context );
    dk_IofCallDriver( top, irp );
    dk_leave( &context );
    LARGE_INTEGER timeout;
    timeout.QuadPart = -( LONGLONG )DK_IRP_TIMEOUT_MS * 10000;
    if( dk_KeWaitForSingleObject( event, 0, 0, FALSE, &timeout ) != STATUS_SUCCESS )
        return STATUS_IO_TIMEOUT;                               // 드라이버가 아직 쓰고 있을 수 있어 해제하지 않는다
    NTSTATUS status = irp->IoStatus.u.Status;
    FreeMemory( irp );
    return status;
}

/* ---------------------------------------------------------------------------
 * PCI 장치의 위치와 설정 공간
 * ------------------------------------------------------------------------- */
/**
 *  PCI 장치의 위치 얻기
 *
 *  입력   : pdo (DEVICE_OBJECT*) - 장치 객체
 *           property (ULONG) - 버스 번호 또는 장치 주소
 *           length (ULONG) - 받을 곳의 크기
 *  출력   : buffer (PVOID) - 값
 *           resultLength (ULONG*) - 필요한 크기
 *  반환   : NTSTATUS - 성공이면 STATUS_SUCCESS
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_IoGetDeviceProperty()
 *  등록된 표 : gs_ntExports
 *  호출하는 함수 : DriverManager_GetPci()
 */
static NTSTATUS NTAPI dk_IoGetDeviceProperty( DEVICE_OBJECT* pdo, ULONG property, ULONG length, PVOID buffer, ULONG* resultLength )
{
    const pciDev_t* pci = DriverManager_GetPci( pdo );
    if( !pci || ( property != DevicePropertyBusNumber && property != DevicePropertyAddress ) ) return STATUS_NOT_SUPPORTED;
    *resultLength = sizeof( ULONG );
    if( length < sizeof( ULONG ) ) return STATUS_BUFFER_TOO_SMALL;
    // [비트] 비트 31~16 = 장치 번호, 비트 15~0 = 기능 번호
    *( ULONG* )buffer = ( property == DevicePropertyBusNumber ) ? pci->bus : ( ULONG )( pci->device << 16 | pci->func );
    return STATUS_SUCCESS;
}

/**
 *  PCI 설정 공간 읽기와 쓰기
 *
 *  입력   : type (ULONG) - 종류
 *           bus (ULONG) - 버스 번호
 *           slot (ULONG) - 비트 4~0 = 장치 번호, 비트 7~5 = 기능 번호
 *           data (BYTE*) - 자료
 *           offset (ULONG) - 설정 공간의 위치
 *           length (ULONG) - 바이트 수
 *           write (BOOL) - TRUE면 쓰기
 *  출력   : data (BYTE*) - 자료
 *  반환   : ULONG - 다룬 바이트 수
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_HalGetBusDataByOffset() → dk_bus_data()
 *  호출하는 곳 : dk_HalGetBusDataByOffset(), dk_HalSetBusDataByOffset()
 *  호출하는 함수 : memset(), memcpy(), pci_configWrite_dword(), pci_configWrite_word(), pci_configWrite_byte(), pci_configRead()
 */
static ULONG dk_bus_data( ULONG type, ULONG bus, ULONG slot, BYTE* data, ULONG offset, ULONG length, BOOL write )
{
    pciDev_t d;
    if( type != PCIConfiguration || bus > 255 || slot > 255 || offset >= 256 ) return 0;
    memset( &d, 0, sizeof( d ) );
    d.bus = ( uint8_t )bus;
    // [비트] 비트 4~0 = 장치 번호
    d.device = ( uint8_t )( slot & 31 );
    // [비트] 비트 7~5 = 기능 번호
    d.func = ( uint8_t )( slot >> 5 );
    length = MIN( length, 256 - offset );
    // 맞는 곳은 한 번에 읽고 쓴다: 바이트로 나누어 쓰면 값이 달라지는 레지스터가 있다
    for( ULONG done = 0 ; done < length ; )
    {
        ULONG at = offset + done, left = length - done;
        // [비트] 주소가 4의 배수면 4바이트, 2의 배수면 2바이트, 아니면 1바이트씩
        ULONG size = ( !( at & 3 ) && left >= 4 ) ? 4 : ( !( at & 1 ) && left >= 2 ) ? 2 : 1;
        DWORD value = 0;
        if( write )
        {
            memcpy( &value, data + done, ( int )size );
            if( size == 4 ) pci_configWrite_dword( &d, ( uint8_t )at, value );
            else if( size == 2 ) pci_configWrite_word( &d, ( uint8_t )at, ( uint16_t )value );
            else pci_configWrite_byte( &d, ( uint8_t )at, ( uint8_t )value );
        }
        else
        {
            value = pci_configRead( &d, ( uint8_t )at, ( uint8_t )size );
            memcpy( data + done, &value, ( int )size );
        }
        done += size;
    }
    return length;
}

/**
 *  PCI 설정 공간 읽기
 *
 *  입력   : type (ULONG) - 종류
 *           bus (ULONG) - 버스 번호
 *           slot (ULONG) - 비트 4~0 = 장치 번호, 비트 7~5 = 기능 번호
 *           offset (ULONG) - 설정 공간의 위치
 *           length (ULONG) - 바이트 수
 *  출력   : buffer (PVOID) - 읽은 값
 *  반환   : ULONG - 읽은 바이트 수
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_HalGetBusDataByOffset()
 *  등록된 표 : gs_ntExports
 *  호출하는 함수 : dk_bus_data()
 */
static ULONG NTAPI dk_HalGetBusDataByOffset( ULONG type, ULONG bus, ULONG slot, PVOID buffer, ULONG offset, ULONG length )
{
    return dk_bus_data( type, bus, slot, ( BYTE* )buffer, offset, length, FALSE );
}

/**
 *  PCI 설정 공간 쓰기
 *
 *  입력   : type (ULONG) - 종류
 *           bus (ULONG) - 버스 번호
 *           slot (ULONG) - 비트 4~0 = 장치 번호, 비트 7~5 = 기능 번호
 *           buffer (PVOID) - 자료
 *           offset (ULONG) - 설정 공간의 위치
 *           length (ULONG) - 바이트 수
 *  반환   : ULONG - 쓴 바이트 수
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_HalSetBusDataByOffset()
 *  등록된 표 : gs_ntExports
 *  호출하는 함수 : dk_bus_data()
 */
static ULONG NTAPI dk_HalSetBusDataByOffset( ULONG type, ULONG bus, ULONG slot, PVOID buffer, ULONG offset, ULONG length )
{
    return dk_bus_data( type, bus, slot, ( BYTE* )buffer, offset, length, TRUE );
}

/* ---------------------------------------------------------------------------
 * 네트워크 (jgos.sys)
 * ------------------------------------------------------------------------- */
typedef struct
{
    netdev_t*     dev;
    netif_t*      netif;
    volatile BOOL alive, link, needDhcp;
    int           tries;
    QWORD         retryAt;
    PJG_NET_SEND  send;
    PVOID         context;
} DK_ADAPTER;

static DK_ADAPTER gs_adapters[ DK_MAX_ADAPTERS ];
static BOOL       gs_dhcpTaskStarted;

/**
 *  네트워크에서 온 프레임을 드라이버로 보내기
 *
 *  입력   : index (int) - 랜카드의 번호
 *           buffer (char*) - 자료
 *           length (unsigned) - 바이트 수
 *  반환   : unsigned - 보낸 바이트 수, 못 보냈으면 0
 *  콜스택 : 상위 호출이 없는 함수에서만 쓰인다 (지금은 실행되지 않는다)
 *  호출하는 곳 : dk_net_write0(), dk_net_write1(), dk_net_write2(), dk_net_write3()
 *  호출하는 함수 : LockForSpinLock(), dk_enter(), send(), dk_leave(), UnlockForSpinLock()
 */
static unsigned dk_net_write( int index, char* buffer, unsigned length )
{
    unsigned sent = 0;
    LockForSpinLock( &gs_netLock );
    if( gs_adapters[ index ].alive )
    {
        DK_CONTEXT context;
        dk_enter( &context );
        sent = gs_adapters[ index ].send( gs_adapters[ index ].context, buffer, length ) ? length : 0;
        dk_leave( &context );
    }
    UnlockForSpinLock( &gs_netLock );
    return sent;
}

/**
 *  0번 랜카드로 보내기
 *
 *  기능   : netdev의 write에는 어느 장치인지 알려 주는 인자가 없다
 *  입력   : b (char*) - 자료
 *           n (unsigned) - 바이트 수
 *  반환   : unsigned - 보낸 바이트 수
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : dk_net_write()
 */
static unsigned dk_net_write0( char* b, unsigned n ) { return dk_net_write( 0, b, n ); }
/**
 *  1번 랜카드로 보내기
 *
 *  입력   : b (char*) - 자료
 *           n (unsigned) - 바이트 수
 *  반환   : unsigned - 보낸 바이트 수
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : dk_net_write()
 */
static unsigned dk_net_write1( char* b, unsigned n ) { return dk_net_write( 1, b, n ); }
/**
 *  2번 랜카드로 보내기
 *
 *  입력   : b (char*) - 자료
 *           n (unsigned) - 바이트 수
 *  반환   : unsigned - 보낸 바이트 수
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : dk_net_write()
 */
static unsigned dk_net_write2( char* b, unsigned n ) { return dk_net_write( 2, b, n ); }
/**
 *  3번 랜카드로 보내기
 *
 *  입력   : b (char*) - 자료
 *           n (unsigned) - 바이트 수
 *  반환   : unsigned - 보낸 바이트 수
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : dk_net_write()
 */
static unsigned dk_net_write3( char* b, unsigned n ) { return dk_net_write( 3, b, n ); }
static unsigned ( * const gs_netWrite[ DK_MAX_ADAPTERS ] )( char*, unsigned ) =
    { dk_net_write0, dk_net_write1, dk_net_write2, dk_net_write3 };
/**
 *  받기 함수 (받은 프레임은 드라이버가 직접 넘기므로 쓰지 않는다)
 *
 *  입력   : b (char*) - 자료
 *           n (unsigned) - 바이트 수
 *  반환   : unsigned - 0
 *  콜스택 : 드라이버(.sys) → [gs_jgExports] dk_JgNetRegisterAdapter() → (콜백) dk_net_read()
 *  호출하는 곳 : dk_JgNetRegisterAdapter()(주소를 넘김)
 */
static unsigned dk_net_read( char* b, unsigned n ) { ( void )b; ( void )n; return 0; }

/**
 *  선이 연결된 랜카드의 IP 주소를 DHCP로 받는 태스크
 *
 *  기능   : 선이 연결된 어댑터의 주소를 DHCP로 받는다
 *           실패하면 10초 뒤에 다시 하고, 여섯 번까지 한다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_jgExports] dk_JgNetRegisterAdapter() → (태스크) dk_dhcp_task()
 *  호출하는 곳 : dk_JgNetRegisterAdapter()(주소를 넘김)
 *  호출하는 함수 : GetTickCount(), dhcp_config_if(), DebugLog_Write(), Sleep()
 */
static void dk_dhcp_task( void )
{
    while( TRUE )
    {
        for( int i = 0 ; i < DK_MAX_ADAPTERS ; i++ )
        {
            DK_ADAPTER* a = &gs_adapters[ i ];
            if( !a->alive || !a->link || !a->needDhcp || ( a->tries && GetTickCount() < a->retryAt ) ) continue;
            int result = dhcp_config_if( a->netif );
            if( result == 0 || ++a->tries >= 6 ) a->needDhcp = FALSE;
            a->retryAt = GetTickCount() + 10000;
            DebugLog_Write( "DRIVER", "%s DHCP %s (%d)", a->dev->name, result == 0 ? "ok" : "failed", result );
        }
        Sleep( 200 );
    }
}

/**
 *  이 네트워크 장치가 드라이버 파일의 것인가
 *
 *  입력   : netif (const void*) - 네트워크 장치
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → DriverKernel_OwnsNetwork()
 *  호출하는 곳 : BootNetworkDhcpTask()
 */
BOOL DriverKernel_OwnsNetwork( const void* netif )
{
    for( int i = 0 ; i < DK_MAX_ADAPTERS ; i++ )
        if( netif && gs_adapters[ i ].netif == netif ) return TRUE;
    return FALSE;
}

/**
 *  선이 연결됐는지 알리기 (연결되면 주소를 새로 받는다)
 *
 *  입력   : adapter (PVOID) - 랜카드 또는 무선랜의 등록 정보
 *           up (BOOLEAN) - TRUE면 연결됨
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_jgExports] dk_JgNetSetLink()
 *  등록된 표 : gs_jgExports
 *  호출하는 곳 : dk_JgNetRegisterAdapter(), nd_link(), nd_start()
 */
void NTAPI dk_JgNetSetLink( PVOID adapter, BOOLEAN up )
{
    DK_ADAPTER* a = ( DK_ADAPTER* )adapter;
    if( !a || a->link == up ) return;
    a->tries = 0;
    a->needDhcp = up;
    a->link = up;
}

/**
 *  드라이버의 랜카드를 네트워크에 등록하기
 *
 *  기능   : 같은 하드웨어 주소가 다시 나타나면 전의 장치를 이어 쓴다
 *  입력   : mac (const UCHAR[ 6 ]) - 하드웨어 주소
 *           send (PJG_NET_SEND) - 프레임을 보내는 드라이버의 함수
 *           context (PVOID) - 드라이버가 맡긴 값
 *           linkUp (BOOLEAN) - 선이 연결돼 있으면 TRUE
 *  반환   : PVOID - 등록 정보, 자리가 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_jgExports] dk_JgNetRegisterAdapter()
 *  등록된 표 : gs_jgExports
 *  호출하는 곳 : nd_start()
 *  호출하는 함수 : memcmp(), netif_attach(), memcpy(), netdev_create(), dk_net_read()(주소를 넘김), netif_findbyname(), dk_JgNetSetLink(), CreateTask(), dk_dhcp_task()(주소를 넘김)
 */
PVOID NTAPI dk_JgNetRegisterAdapter( const UCHAR mac[ 6 ], PJG_NET_SEND send, PVOID context, BOOLEAN linkUp )
{
    DK_ADAPTER* a = NULL;
    BOOL known = FALSE;
    // 뽑았다가 다시 꽂은 장치는 전에 쓰던 이름(eth0 등)을 그대로 쓴다
    for( int i = 0 ; i < DK_MAX_ADAPTERS && !a ; i++ )
        if( gs_adapters[ i ].dev && !gs_adapters[ i ].alive && memcmp( gs_adapters[ i ].dev->dev_addr, mac, 6 ) == 0 )
        {
            a = &gs_adapters[ i ];
            known = TRUE;
        }
    for( int i = 0 ; i < DK_MAX_ADAPTERS && !a ; i++ )
        if( !gs_adapters[ i ].dev ) a = &gs_adapters[ i ];
    if( !a ) return NULL;
    a->send = send;
    a->context = context;
    a->link = FALSE;
    a->needDhcp = FALSE;
    if( known )
        netif_attach( a->netif );
    else
    {
        mac_addr_t address;
        memcpy( address, mac, 6 );
        a->dev = netdev_create( address, dk_net_read, gs_netWrite[ a - gs_adapters ], 0 );
        if( !a->dev ) return NULL;
        a->netif = netif_findbyname( a->dev->name );
    }
    a->alive = TRUE;
    dk_JgNetSetLink( a, linkUp );
    if( !gs_dhcpTaskStarted )
    {
        gs_dhcpTaskStarted = TRUE;
        // [비트] TASK_FLAGS_LOW, TASK_FLAGS_THREAD, TASK_FLAGS_SYSTEM 표시를 함께 쓴다
        CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM, 0, 0, ( QWORD )dk_dhcp_task, TASK_LOADBALANCINGID );
    }
    return a;
}

/**
 *  랜카드 등록 풀기
 *
 *  입력   : adapter (PVOID) - 랜카드 또는 무선랜의 등록 정보
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_jgExports] dk_JgNetUnregisterAdapter()
 *  등록된 표 : gs_jgExports
 *  호출하는 곳 : nd_halt()
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock(), netif_detach()
 */
void NTAPI dk_JgNetUnregisterAdapter( PVOID adapter )
{
    DK_ADAPTER* a = ( DK_ADAPTER* )adapter;
    if( !a ) return;
    LockForSpinLock( &gs_netLock );                     // 보내는 중이면 끝나기를 기다린다
    a->alive = FALSE;
    a->link = FALSE;
    UnlockForSpinLock( &gs_netLock );
    netif_detach( a->netif );
}

/**
 *  받은 프레임을 네트워크로 넘기기
 *
 *  입력   : adapter (PVOID) - 랜카드 또는 무선랜의 등록 정보
 *           frame (const void*) - 보내거나 받은 프레임
 *           length (ULONG) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_jgExports] dk_JgNetIndicateReceive()
 *  등록된 표 : gs_jgExports
 *  호출하는 곳 : nd_NdisMIndicateReceiveNetBufferLists()
 *  호출하는 함수 : netdev_rx_add_queue()
 */
void NTAPI dk_JgNetIndicateReceive( PVOID adapter, const void* frame, ULONG length )
{
    DK_ADAPTER* a = ( DK_ADAPTER* )adapter;
    if( a && a->alive && length >= 14 ) netdev_rx_add_queue( a->dev, ( char* )frame, length );
}

/* ---------------------------------------------------------------------------
 * 무선랜 (jgos.sys). 드라이버와 WinApps/wifimgr.exe 사이를 잇는다
 * ------------------------------------------------------------------------- */
typedef struct
{
    volatile BOOL    alive;
    volatile int     users;                             // 드라이버의 함수를 부르고 있는 앱
    JG_WLAN_ADAPTER  adapter;
    char             name[ 32 ];
    BYTE*            ring;                              // [길이 2][rssi 1][0][프레임, 4바이트 정렬] ...
    DWORD            head, tail;                        // 쓸 곳, 읽을 곳 (계속 커지는 값)
    DWORD            dropped;
} DK_WLAN;

static DK_WLAN  gs_wlans[ DK_MAX_WLANS ];
static SPINLOCK gs_wlanLock;

/**
 *  드라이버의 무선랜을 등록하기
 *
 *  입력   : adapter (const JG_WLAN_ADAPTER*) - 하드웨어 주소, 이름, 제어와 보내기 함수
 *  반환   : PVOID - 등록 정보, 실패하면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_jgExports] dk_JgWlanRegisterAdapter()
 *  등록된 표 : gs_jgExports
 *  호출하는 함수 : AllocateMemory(), Inf_CopyText()
 */
static PVOID NTAPI dk_JgWlanRegisterAdapter( const JG_WLAN_ADAPTER* adapter )
{
    DK_WLAN* w = NULL;
    if( adapter->Size != sizeof( *adapter ) ) return NULL;
    for( int i = 0 ; i < DK_MAX_WLANS && !w ; i++ )
        if( !gs_wlans[ i ].alive && gs_wlans[ i ].users == 0 ) w = &gs_wlans[ i ];
    if( !w ) return NULL;
    if( !w->ring ) w->ring = ( BYTE* )AllocateMemory( DK_WLAN_RING );
    if( !w->ring ) return NULL;
    w->adapter = *adapter;
    Inf_CopyText( w->name, adapter->Name, sizeof( w->name ) );
    w->head = w->tail = w->dropped = 0;
    w->alive = TRUE;
    return w;
}

/**
 *  무선랜 등록 풀기 (앱이 쓰는 것이 끝날 때까지 기다린다)
 *
 *  입력   : adapter (PVOID) - 랜카드 또는 무선랜의 등록 정보
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_jgExports] dk_JgWlanUnregisterAdapter()
 *  등록된 표 : gs_jgExports
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock(), Sleep()
 */
static void NTAPI dk_JgWlanUnregisterAdapter( PVOID adapter )
{
    DK_WLAN* w = ( DK_WLAN* )adapter;
    if( !w ) return;
    LockForSpinLock( &gs_wlanLock );
    w->alive = FALSE;
    UnlockForSpinLock( &gs_wlanLock );
    while( w->users > 0 ) Sleep( 1 );
}

/**
 *  돌려쓰는 버퍼에 쓰거나 읽기 (끝을 넘으면 처음부터 이어 간다)
 *
 *  입력   : w (DK_WLAN*) - 무선랜
 *           at (DWORD) - 위치 (계속 커지는 값)
 *           data (BYTE*) - 자료
 *           length (DWORD) - 바이트 수
 *           write (BOOL) - TRUE면 쓰기
 *  출력   : data (BYTE*) - 자료
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_jgExports] dk_JgWlanIndicateReceive() → dk_ring_copy()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_WlanReceive() → DriverKernel_WlanReceive() → dk_ring_copy()
 *  호출하는 곳 : dk_JgWlanIndicateReceive(), DriverKernel_WlanReceive()
 *  호출하는 함수 : dk_memcpy()
 */
static void dk_ring_copy( DK_WLAN* w, DWORD at, BYTE* data, DWORD length, BOOL write )
{
    at %= DK_WLAN_RING;
    DWORD first = MIN( length, DK_WLAN_RING - at );
    if( write )
    {
        dk_memcpy( w->ring + at, data, first );
        dk_memcpy( w->ring, data + first, length - first );
    }
    else
    {
        dk_memcpy( data, w->ring + at, first );
        dk_memcpy( data + first, w->ring, length - first );
    }
}

/**
 *  받은 무선 프레임을 버퍼에 쌓기. 자리가 없으면 버린다
 *
 *  입력   : adapter (PVOID) - 랜카드 또는 무선랜의 등록 정보
 *           frame (const void*) - 보내거나 받은 프레임
 *           length (ULONG) - 바이트 수
 *           rssi (LONG) - 신호의 세기 (dBm)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_jgExports] dk_JgWlanIndicateReceive()
 *  등록된 표 : gs_jgExports
 *  호출하는 함수 : LockForSpinLock(), dk_ring_copy(), UnlockForSpinLock()
 */
static void NTAPI dk_JgWlanIndicateReceive( PVOID adapter, const void* frame, ULONG length, LONG rssi )
{
    DK_WLAN* w = ( DK_WLAN* )adapter;
    if( !w || !w->alive || !length || length > 16000 ) return;
    // [비트] 길이를 두 바이트로 나누어 넣는다 (낮은 바이트가 먼저)
    BYTE header[ 4 ] = { ( BYTE )length, ( BYTE )( length >> 8 ), ( BYTE )( rssi < -127 ? -127 : rssi > 0 ? 0 : rssi ), 0 };
    // [비트] 4의 배수로 올린다
    DWORD size = 4 + ( ( length + 3 ) & ~3U );
    LockForSpinLock( &gs_wlanLock );
    if( w->head - w->tail + size <= DK_WLAN_RING )
    {
        dk_ring_copy( w, w->head, header, 4, TRUE );
        dk_ring_copy( w, w->head + 4, ( BYTE* )frame, length, TRUE );
        w->head += size;
    }
    else w->dropped++;
    UnlockForSpinLock( &gs_wlanLock );
}

/**
 *  무선랜을 쓰는 동안 사라지지 않게 잡기
 *
 *  입력   : index (DWORD) - 번호 (0부터)
 *  반환   : DK_WLAN* - 무선랜, 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_WlanGetInfo() → DriverKernel_WlanGetInfo() → dk_wlan_acquire()
 *  호출하는 곳 : DriverKernel_WlanGetInfo(), DriverKernel_WlanControl(), DriverKernel_WlanSend(), DriverKernel_WlanReceive()
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock()
 */
static DK_WLAN* dk_wlan_acquire( DWORD index )
{
    DK_WLAN* w = NULL;
    if( index >= DK_MAX_WLANS ) return NULL;
    LockForSpinLock( &gs_wlanLock );
    if( gs_wlans[ index ].alive )
    {
        w = &gs_wlans[ index ];
        w->users++;
    }
    UnlockForSpinLock( &gs_wlanLock );
    return w;
}

/**
 *  잡은 무선랜 놓기
 *
 *  입력   : w (DK_WLAN*) - 무선랜
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_WlanGetInfo() → DriverKernel_WlanGetInfo() → dk_wlan_release()
 *  호출하는 곳 : DriverKernel_WlanGetInfo(), DriverKernel_WlanControl(), DriverKernel_WlanSend(), DriverKernel_WlanReceive()
 */
static void dk_wlan_release( DK_WLAN* w ) { __sync_fetch_and_sub( &w->users, 1 ); }

/**
 *  무선랜의 이름, 주소, 쓸 수 있는 대역 (Wi-Fi 앱)
 *
 *  입력   : index (DWORD) - 번호 (0부터)
 *  출력   : out (DRIVER_WLAN_INFO*) - 정보
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_WlanGetInfo() → DriverKernel_WlanGetInfo()
 *  호출하는 곳 : w32_JG_WlanGetInfo()
 *  호출하는 함수 : dk_wlan_acquire(), memset(), memcpy(), Inf_CopyText(), dk_wlan_release()
 */
BOOL DriverKernel_WlanGetInfo( DWORD index, DRIVER_WLAN_INFO* out )
{
    DK_WLAN* w = dk_wlan_acquire( index );
    if( !w ) return FALSE;
    memset( out, 0, sizeof( *out ) );
    memcpy( out->mac, w->adapter.Mac, 6 );
    out->bands = w->adapter.Bands;
    out->streams = w->adapter.Streams;
    Inf_CopyText( out->name, w->name, sizeof( out->name ) );
    dk_wlan_release( w );
    return TRUE;
}

/**
 *  무선랜에 명령하기 (시작, 채널 바꾸기, 키 넣기 등)
 *
 *  입력   : index (DWORD) - 번호 (0부터)
 *           request (const JG_WLAN_REQUEST*) - 명령과 값
 *  반환   : NTSTATUS - 드라이버의 결과
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_WlanControl() → DriverKernel_WlanControl()
 *  호출하는 곳 : w32_JG_WlanControl()
 *  호출하는 함수 : dk_wlan_acquire(), LockForSpinLock(), UnlockForSpinLock(), dk_wlan_release()
 */
NTSTATUS DriverKernel_WlanControl( DWORD index, const JG_WLAN_REQUEST* request )
{
    DK_WLAN* w = dk_wlan_acquire( index );
    if( !w ) return STATUS_DEVICE_NOT_CONNECTED;
    JG_WLAN_REQUEST copy = *request;
    NTSTATUS status = w->adapter.Control( w->adapter.Context, &copy );
    if( copy.Code == JG_WLAN_START )                    // 전에 쌓인 프레임은 버린다
    {
        LockForSpinLock( &gs_wlanLock );
        w->tail = w->head;
        UnlockForSpinLock( &gs_wlanLock );
    }
    dk_wlan_release( w );
    return status;
}

/**
 *  무선 프레임 보내기
 *
 *  입력   : index (DWORD) - 번호 (0부터)
 *           frame (const void*) - 보내거나 받은 프레임
 *           length (DWORD) - 바이트 수
 *  반환   : BOOL - 보냈으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_WlanSend() → DriverKernel_WlanSend()
 *  호출하는 곳 : w32_JG_WlanSend()
 *  호출하는 함수 : dk_wlan_acquire(), dk_wlan_release()
 */
BOOL DriverKernel_WlanSend( DWORD index, const void* frame, DWORD length )
{
    DK_WLAN* w = dk_wlan_acquire( index );
    if( !w ) return FALSE;
    BOOL sent = w->adapter.Send( w->adapter.Context, frame, length ) ? TRUE : FALSE;
    dk_wlan_release( w );
    return sent;
}

/**
 *  받은 무선 프레임 꺼내기
 *
 *  기능   : 받은 프레임들을 링에 있던 모양 그대로 담는다. 돌려주는 값은 바이트 수, 어댑터가 없으면 -1
 *           버퍼에는 [길이 2바이트][세기 1바이트][0][프레임]이 4의 배수로 맞춰 이어진다
 *  입력   : index (DWORD) - 번호 (0부터)
 *           capacity (DWORD) - buffer의 크기
 *           timeoutMs (DWORD) - 받은 것이 없을 때 기다릴 시간 (ms)
 *  출력   : buffer (BYTE*) - 프레임들
 *  반환   : int - 바이트 수, 무선랜이 없으면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_WlanReceive() → DriverKernel_WlanReceive()
 *  호출하는 곳 : w32_JG_WlanReceive()
 *  호출하는 함수 : dk_wlan_acquire(), GetTickCount(), Sleep(), LockForSpinLock(), dk_ring_copy(), UnlockForSpinLock(), dk_wlan_release()
 */
int DriverKernel_WlanReceive( DWORD index, BYTE* buffer, DWORD capacity, DWORD timeoutMs )
{
    DK_WLAN* w = dk_wlan_acquire( index );
    QWORD start = GetTickCount();
    DWORD done = 0;
    if( !w ) return -1;
    while( w->alive && w->head == w->tail && GetTickCount() - start < timeoutMs ) Sleep( 1 );
    while( w->alive )
    {
        BYTE header[ 4 ];
        LockForSpinLock( &gs_wlanLock );
        DWORD used = w->head - w->tail, size = 0;
        if( used ) dk_ring_copy( w, w->tail, header, 4, FALSE );
        // [비트] 프레임의 길이를 4의 배수로 올린다
        if( used ) size = 4 + ( ( header[ 0 ] + header[ 1 ] * 256U + 3 ) & ~3U );
        if( used && size > capacity ) w->tail += size;  // 앱의 버퍼보다 큰 프레임은 버린다
        else if( used && size <= capacity - done )
        {
            dk_ring_copy( w, w->tail, buffer + done, size, FALSE );
            w->tail += size;
            done += size;
        }
        else used = 0;
        UnlockForSpinLock( &gs_wlanLock );
        if( !used ) break;
    }
    if( !w->alive && !done ) done = ( DWORD )-1;
    dk_wlan_release( w );
    return ( int )done;
}

/* ---------------------------------------------------------------------------
 * USB (jgos.sys)
 * ------------------------------------------------------------------------- */
/**
 *  USB 장치의 정보 얻기
 *
 *  입력   : pdo (DEVICE_OBJECT*) - 장치 객체
 *  출력   : info (JG_USB_DEVICE*) - 번호, 속도, 종류, 인터페이스와 엔드포인트의 수
 *  반환   : NTSTATUS - 성공이면 STATUS_SUCCESS, 뽑혔으면 STATUS_DEVICE_NOT_CONNECTED
 *  콜스택 : 드라이버(.sys) → [gs_jgExports] dk_JgUsbGetDevice()
 *  등록된 표 : gs_jgExports
 *  호출하는 함수 : DriverManager_AcquireUsb(), memset(), list_getCount(), usb_releaseDevice()
 */
static NTSTATUS NTAPI dk_JgUsbGetDevice( DEVICE_OBJECT* pdo, JG_USB_DEVICE* info )
{
    usb_device_t* u = DriverManager_AcquireUsb( pdo );
    if( !u ) return STATUS_DEVICE_NOT_CONNECTED;
    memset( info, 0, sizeof( *info ) );
    info->VendorId = u->vendor;
    info->ProductId = u->product;
    info->DeviceRelease = u->releaseNumber;
    info->Speed = ( UCHAR )u->speed;
    info->DeviceClass = u->usbClass;
    info->DeviceSubClass = u->usbSubclass;
    info->DeviceProtocol = u->usbProtocol;
    info->InterfaceCount = ( UCHAR )list_getCount( &u->interfaces );
    for( element* e = u->endpoints.head ; e ; e = e->next )
        if( ( ( usb_endpoint_t* )e->data )->interface ) info->EndpointCount++;
    usb_releaseDevice( u );
    return STATUS_SUCCESS;
}

/**
 *  USB 장치의 통로(엔드포인트) 정보 얻기
 *
 *  입력   : pdo (DEVICE_OBJECT*) - 장치 객체
 *           index (ULONG) - 몇 번째 (0부터)
 *  출력   : out (JG_USB_ENDPOINT*) - 주소, 종류, 최대 크기
 *  반환   : NTSTATUS - 성공이면 STATUS_SUCCESS
 *  콜스택 : 드라이버(.sys) → [gs_jgExports] dk_JgUsbGetEndpoint()
 *  등록된 표 : gs_jgExports
 *  호출하는 함수 : DriverManager_AcquireUsb(), usb_releaseDevice()
 */
static NTSTATUS NTAPI dk_JgUsbGetEndpoint( DEVICE_OBJECT* pdo, ULONG index, JG_USB_ENDPOINT* out )
{
    usb_device_t* u = DriverManager_AcquireUsb( pdo );
    NTSTATUS status = STATUS_INVALID_PARAMETER;
    if( !u ) return STATUS_DEVICE_NOT_CONNECTED;
    for( element* e = u->endpoints.head ; e ; e = e->next )
    {
        usb_endpoint_t* ep = ( usb_endpoint_t* )e->data;
        if( !ep->interface || index-- > 0 ) continue;
        const struct usb_interfaceDescriptor* d = &ep->interface->descriptor;
        // [비트] 비트 3~0 = 번호, 비트 7 = 받는 방향
        out->Address = ( UCHAR )( ( ep->address & 0x0F ) | ( ep->dir == EP_IN ? 0x80 : 0 ) );
        out->Type = ( UCHAR )ep->type;
        out->MaxPacketSize = ep->mps;
        out->Interface = d->interfaceNumber;
        out->AlternateSetting = d->alternateSetting;
        out->InterfaceClass = d->interfaceClass;
        out->InterfaceSubClass = d->interfaceSubclass;
        out->InterfaceProtocol = d->interfaceProtocol;
        status = STATUS_SUCCESS;
        break;
    }
    usb_releaseDevice( u );
    return status;
}

/**
 *  USB 제어 전송
 *
 *  입력   : pdo (DEVICE_OBJECT*) - 장치 객체
 *           requestType (UCHAR) - 요청의 종류 (비트 7 = 받기)
 *           request (UCHAR) - 요청 번호
 *           value (USHORT) - 값
 *           index (USHORT) - 번호
 *           buffer (PVOID) - 보내거나 받을 자료
 *           length (USHORT) - 바이트 수
 *  출력   : buffer (PVOID) - 보내거나 받을 자료
 *  반환   : NTSTATUS - 성공이면 STATUS_SUCCESS
 *  콜스택 : 드라이버(.sys) → [gs_jgExports] dk_JgUsbControl()
 *  등록된 표 : gs_jgExports
 *  호출하는 함수 : DriverManager_AcquireUsb(), usb_controlSet(), usb_controlIn(), usb_controlOut(), usb_releaseDevice()
 */
static NTSTATUS NTAPI dk_JgUsbControl( DEVICE_OBJECT* pdo, UCHAR requestType, UCHAR request, USHORT value, USHORT index,
                                       PVOID buffer, USHORT length )
{
    usb_device_t* u = DriverManager_AcquireUsb( pdo );
    if( !u ) return STATUS_DEVICE_NOT_CONNECTED;
    bool ok;
    if( !length )
        ok = usb_controlSet( u, requestType, request, BYTE2( value ), BYTE1( value ), index );
    // [비트] 비트 7 = 장치에서 받는 요청
    else if( requestType & 0x80 )
        ok = usb_controlIn( u, buffer, requestType, request, BYTE2( value ), BYTE1( value ), index, length );
    else
        ok = usb_controlOut( u, buffer, requestType, request, BYTE2( value ), BYTE1( value ), index, length );
    usb_releaseDevice( u );
    return ok ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR;
}

/**
 *  USB 1.1(UHCI)에서 많은 자료 받기
 *
 *  기능   : UHCI는 한 번에 전송 하나만 한다. 받을 데이터를 오래 기다리면 그동안 보내지 못하므로 짧게 나누어 기다린다.
 *           나뉜 사이에 도착한 패킷은 이어 붙인다
 *           짧게 나누어 기다려서, 그 사이에 보내기가 막히지 않게 한다
 *  입력   : u (usb_device_t*) - USB 장치
 *           ep (usb_endpoint_t*) - 통로
 *           length (ULONG) - 바이트 수
 *           timeoutMs (ULONG) - 기다릴 시간 (ms)
 *  출력   : buffer (BYTE*) - 받은 자료
 *  반환   : int - 받은 바이트 수, 실패하면 -1
 *  콜스택 : 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → dk_uhci_bulk_in()
 *  호출하는 곳 : dk_JgUsbBulk()
 *  호출하는 함수 : GetTickCount(), memset(), usb_constructTransfer(), usb_inTransaction(), usb_scheduleTransfer(), usb_waitForTransfer(), usb_destructTransfer(), Sleep()
 */
static int dk_uhci_bulk_in( usb_device_t* u, usb_endpoint_t* ep, BYTE* buffer, ULONG length, ULONG timeoutMs )
{
    QWORD start = GetTickCount();
    ULONG at = 0;
    int empty = 0;
    while( at < length && !u->gone )
    {
        usb_transfer_t transfer;
        ULONG chunk = MIN( length - at, 2048 );
        memset( &transfer, 0, sizeof( transfer ) );
        usb_constructTransfer( u, &transfer, USB_BULK, ep );
        transfer.timeoutMs = 4;
        usb_inTransaction( &transfer, false, buffer + at, chunk );
        usb_scheduleTransfer( &transfer );
        usb_waitForTransfer( &transfer );
        ULONG done = transfer.actualLength;
        BOOL success = transfer.success ? TRUE : FALSE;
        usb_destructTransfer( &transfer );
        at += done;
        if( done % ep->mps || ( success && done < chunk ) ) return ( int )at;       // 짧은 패킷: 전송의 끝
        if( success ) continue;
        empty = done ? 0 : empty + 1;
        if( at && empty >= 3 ) break;                           // 길이가 딱 맞아 짧은 패킷이 없었다
        if( !at && GetTickCount() - start >= timeoutMs ) break;
        Sleep( 1 );                                             // 보내는 쪽이 컨트롤러를 쓸 차례
    }
    return at ? ( int )at : -1;
}

/**
 *  USB로 많은 자료 보내거나 받기
 *
 *  입력   : pdo (DEVICE_OBJECT*) - 장치 객체
 *           endpoint (UCHAR) - 통로의 번호 (비트 7 = 받기)
 *           buffer (PVOID) - 자료
 *           length (ULONG) - 바이트 수
 *           timeoutMs (ULONG) - 최대 시간 (ms)
 *  출력   : buffer (PVOID) - 자료
 *           transferred (ULONG*) - 실제로 옮긴 바이트 수
 *  반환   : NTSTATUS - 성공이면 STATUS_SUCCESS
 *  콜스택 : 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk()
 *  등록된 표 : gs_jgExports
 *  호출하는 함수 : DriverManager_AcquireUsb(), dk_uhci_bulk_in(), usb_bulkIn(), memset(), usb_constructTransfer(), usb_outTransaction(), usb_scheduleTransfer(), usb_waitForTransfer(), usb_destructTransfer(), usb_releaseDevice()
 */
static NTSTATUS NTAPI dk_JgUsbBulk( DEVICE_OBJECT* pdo, UCHAR endpoint, PVOID buffer, ULONG length, ULONG timeoutMs, ULONG* transferred )
{
    usb_endpoint_t* ep = NULL;
    NTSTATUS status = STATUS_INVALID_PARAMETER;
    *transferred = 0;
    usb_device_t* u = DriverManager_AcquireUsb( pdo );
    if( !u ) return STATUS_DEVICE_NOT_CONNECTED;
    for( element* e = u->endpoints.head ; e && !ep ; e = e->next )
    {
        usb_endpoint_t* c = ( usb_endpoint_t* )e->data;
        // [비트] 아래 4비트 = 통로 번호, 비트 7 = 방향이 맞는지 확인한다
        if( c->type == EP_BULK && ( c->address & 0x0F ) == ( endpoint & 0x0F ) && ( c->dir == EP_IN ) == ( ( endpoint & 0x80 ) != 0 ) )
            ep = c;
    }
    if( ep && length && length <= 65536 )
    {
        int done;
        // [비트] 비트 7 = 받기이고 UHCI 포트인지 확인한다
        if( ( endpoint & 0x80 ) && u->port->type == &USB_UHCI )
            done = dk_uhci_bulk_in( u, ep, ( BYTE* )buffer, length, timeoutMs );
        else if( endpoint & 0x80 )
            done = usb_bulkIn( u, ep, buffer, length, timeoutMs );
        else
        {
            usb_transfer_t transfer;
            memset( &transfer, 0, sizeof( transfer ) );
            usb_constructTransfer( u, &transfer, USB_BULK, ep );
            transfer.timeoutMs = ( uint16_t )timeoutMs;
            usb_outTransaction( &transfer, false, buffer, length );
            usb_scheduleTransfer( &transfer );
            usb_waitForTransfer( &transfer );
            done = transfer.success ? ( int )transfer.actualLength : -1;
            usb_destructTransfer( &transfer );
        }
        status = done > 0 ? STATUS_SUCCESS : done == 0 ? STATUS_TIMEOUT : STATUS_IO_DEVICE_ERROR;
        if( done > 0 ) *transferred = ( ULONG )done;
        if( done < 0 && u->gone ) status = STATUS_DEVICE_NOT_CONNECTED;
    }
    usb_releaseDevice( u );
    return status;
}

/* ---------------------------------------------------------------------------
 * 드라이버가 가져갈 수 있는 함수
 * ------------------------------------------------------------------------- */
static const DK_EXPORT_ENTRY gs_ntExports[] = {
    DK_EXPORT( ExAllocatePoolWithTag ), DK_EXPORT( ExFreePoolWithTag ), DK_EXPORT( MmMapIoSpace ), DK_EXPORT( MmUnmapIoSpace ),
    DK_EXPORT( MmAllocateContiguousMemory ), DK_EXPORT( MmFreeContiguousMemory ), DK_EXPORT( MmGetPhysicalAddress ),
    DK_EXPORT( memcpy ), { "memmove", ( void* )dk_memcpy }, DK_EXPORT( memset ), DK_EXPORT( RtlInitUnicodeString ),
    DK_EXPORT( KeInitializeDpc ), DK_EXPORT( KeInsertQueueDpc ), DK_EXPORT( KeFlushQueuedDpcs ), DK_EXPORT( KeRemoveQueueDpc ),
    DK_EXPORT( KeAcquireSpinLockRaiseToDpc ), DK_EXPORT( KeReleaseSpinLock ),
    DK_EXPORT( IoConnectInterrupt ), DK_EXPORT( IoDisconnectInterrupt ),
    DK_EXPORT( KeInitializeEvent ), DK_EXPORT( KeSetEvent ), DK_EXPORT( KeClearEvent ), DK_EXPORT( KeWaitForSingleObject ),
    DK_EXPORT( KeWaitForMultipleObjects ), DK_EXPORT( KeReleaseMutex ),
    DK_EXPORT( KeDelayExecutionThread ), DK_EXPORT( KeStallExecutionProcessor ), DK_EXPORT( KeQueryPerformanceCounter ),
    DK_EXPORT( IoGetDeviceProperty ), DK_EXPORT( HalGetBusDataByOffset ), DK_EXPORT( HalSetBusDataByOffset ),
    DK_EXPORT( PsCreateSystemThread ), DK_EXPORT( PsTerminateSystemThread ),
    DK_EXPORT( IoCreateDevice ), DK_EXPORT( IoDeleteDevice ), DK_EXPORT( IoAttachDeviceToDeviceStack ), DK_EXPORT( IoDetachDevice ),
    DK_EXPORT( IofCallDriver ), DK_EXPORT( IofCompleteRequest ),
}, gs_jgExports[] = {
    DK_EXPORT( JgNetRegisterAdapter ), DK_EXPORT( JgNetUnregisterAdapter ), DK_EXPORT( JgNetIndicateReceive ), DK_EXPORT( JgNetSetLink ),
    DK_EXPORT( JgWlanRegisterAdapter ), DK_EXPORT( JgWlanUnregisterAdapter ), DK_EXPORT( JgWlanIndicateReceive ),
    DK_EXPORT( JgUsbGetDevice ), DK_EXPORT( JgUsbGetEndpoint ), DK_EXPORT( JgUsbControl ), DK_EXPORT( JgUsbBulk ),
};

/**
 *  드라이버가 찾는 함수의 주소
 *
 *  입력   : module (const char*) - 모듈의 이름 (ntoskrnl.exe, hal.dll, ndis.sys, jgos.sys)
 *           name (const char*) - 함수의 이름
 *  반환   : void* - 주소, 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmGetSystemRoutineAddress() → dk_find_export()
 *  호출하는 곳 : dk_map_image(), dk_MmGetSystemRoutineAddress()
 *  호출하는 함수 : Inf_CompareText(), strcmp(), DriverNtos_Find(), DriverNdis_Find()
 */
void* dk_find_export( const char* module, const char* name )
{
    if( Inf_CompareText( module, "ntoskrnl.exe" ) == 0 || Inf_CompareText( module, "hal.dll" ) == 0 )
    {
        for( unsigned i = 0 ; i < sizeof( gs_ntExports ) / sizeof( gs_ntExports[ 0 ] ) ; i++ )
            if( strcmp( gs_ntExports[ i ].name, name ) == 0 ) return gs_ntExports[ i ].function;
        return DriverNtos_Find( name );
    }
    else if( Inf_CompareText( module, "ndis.sys" ) == 0 )
        return DriverNdis_Find( name );
    else if( Inf_CompareText( module, "jgos.sys" ) == 0 )
        for( unsigned i = 0 ; i < sizeof( gs_jgExports ) / sizeof( gs_jgExports[ 0 ] ) ; i++ )
            if( strcmp( gs_jgExports[ i ].name, name ) == 0 ) return gs_jgExports[ i ].function;
    if( Inf_CompareText( module, "jgos.sys" ) == 0 ) return DriverClass_Find( name );
    return NULL;
}

/* ---------------------------------------------------------------------------
 * .sys 적재
 * ------------------------------------------------------------------------- */
/**
 *  드라이버 파일을 메모리에 펼치기
 *
 *  기능   : 오류가 있으면 이유를, 없으면 NULL을 돌려준다
 *           순서: 머리 확인 → 메모리 할당 → 섹션 복사 → 주소 고치기(재배치) → 스택 보호 값 넣기 → 임포트 연결
 *  입력   : image (DRIVER_IMAGE*) - 적재할 드라이버. base와 size를 채운다
 *           file (const BYTE*) - 파일의 내용
 *           fileSize (QWORD) - 파일의 크기
 *  출력   : image (DRIVER_IMAGE*) - 적재할 드라이버. base와 size를 채운다
 *           missing (char*) - 커널에 없는 함수의 이름 (이유를 적은 글)
 *  반환   : const char* - 성공이면 NULL, 실패하면 이유
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind_all() → dm_bind() → dm_start_file() → DriverKernel_Load() → dk_map_image()
 *  호출하는 곳 : DriverKernel_Load()
 *  호출하는 함수 : AllocateMemory(), memset(), memcpy(), ReadTSC, Win32_PEString(), dk_find_export(), DebugLog_Write(), Inf_CopyText(), sprintf(), strlen()
 */
static const char* dk_map_image( DRIVER_IMAGE* image, const BYTE* file, QWORD fileSize, char* missing )
{
    const IMAGE_DOS_HEADER* dos = ( const IMAGE_DOS_HEADER* )file;
    if( fileSize < sizeof( *dos ) || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 ||
        ( QWORD )dos->e_lfanew + sizeof( IMAGE_NT_HEADERS64 ) > fileSize )
        return "not a Windows driver file";
    const IMAGE_NT_HEADERS64* nt = ( const IMAGE_NT_HEADERS64* )( file + dos->e_lfanew );
    if( nt->Signature != IMAGE_NT_SIGNATURE ) return "not a Windows driver file";
    if( nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC )
        return "not a 64-bit (x64) driver";
    if( nt->OptionalHeader.Subsystem != 1 ) return "not a kernel driver (subsystem is not native)";
    DWORD size = nt->OptionalHeader.SizeOfImage;
    QWORD table = dos->e_lfanew + 4 + sizeof( nt->FileHeader ) + nt->FileHeader.SizeOfOptionalHeader;
    if( size < 0x1000 || size > DK_MAX_IMAGESIZE || nt->OptionalHeader.AddressOfEntryPoint >= size ||
        nt->OptionalHeader.AddressOfEntryPoint == 0 || nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_BASERELOC ||
        table + nt->FileHeader.NumberOfSections * sizeof( IMAGE_SECTION_HEADER ) > fileSize ||
        nt->OptionalHeader.SizeOfHeaders > fileSize || nt->OptionalHeader.SizeOfHeaders > size )
        return "damaged file (header)";

    image->raw = AllocateMemory( ( QWORD )size + 0x1000 );
    if( !image->raw ) return "not enough memory";
    // [비트] 4096의 배수로 올린다
    BYTE* base = ( BYTE* )( ( ( QWORD )image->raw + 0xFFF ) & ~0xFFFULL );
    image->size = size;
    memset( base, 0, ( int )size );
    memcpy( base, file, ( int )nt->OptionalHeader.SizeOfHeaders );
    const IMAGE_SECTION_HEADER* section = ( const IMAGE_SECTION_HEADER* )( file + table );
    for( int i = 0 ; i < nt->FileHeader.NumberOfSections ; i++, section++ )
    {
        if( !section->SizeOfRawData ) continue;
        if( ( QWORD )section->PointerToRawData + section->SizeOfRawData > fileSize ||
            ( QWORD )section->VirtualAddress + section->SizeOfRawData > size )
            return "damaged file (truncated)";
        memcpy( base + section->VirtualAddress, file + section->PointerToRawData, ( int )section->SizeOfRawData );
    }

    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[ IMAGE_DIRECTORY_ENTRY_BASERELOC ];
    QWORD delta = ( QWORD )base - nt->OptionalHeader.ImageBase;
    if( dir.Size && ( QWORD )dir.VirtualAddress + dir.Size > size ) return "damaged file (relocations)";
    // [비트] 비트 0 = 다른 주소에 적재할 수 없다는 표시
    if( !dir.Size && ( nt->FileHeader.Characteristics & 1 ) ) return "cannot be moved in memory (no relocations)";
    for( DWORD offset = 0 ; offset + sizeof( IMAGE_BASE_RELOCATION ) <= dir.Size ; )
    {
        const IMAGE_BASE_RELOCATION* block = ( const IMAGE_BASE_RELOCATION* )( base + dir.VirtualAddress + offset );
        if( block->SizeOfBlock < sizeof( *block ) || offset + block->SizeOfBlock > dir.Size ) return "damaged file (relocations)";
        const WORD* entry = ( const WORD* )( block + 1 );
        for( DWORD k = 0 ; k < ( block->SizeOfBlock - sizeof( *block ) ) / 2 ; k++ )
        {
            // [비트] 아래 12비트 = 4096바이트 안의 위치, 위 4비트 = 고치는 방법
            QWORD target = ( QWORD )block->VirtualAddress + ( entry[ k ] & 0xFFF );
            if( ( entry[ k ] >> 12 ) == IMAGE_REL_BASED_ABSOLUTE ) continue;
            if( ( entry[ k ] >> 12 ) != IMAGE_REL_BASED_DIR64 || target + 8 > size ) return "damaged file (relocations)";
            *( QWORD* )( base + target ) += delta;
        }
        offset += block->SizeOfBlock;
    }

    // Windows의 로더처럼 스택 검사(/GS)에 쓰는 값을 정해 준다. 그대로 두면 드라이버가 시작하자마자 멈춘다
    dir = nt->OptionalHeader.NumberOfRvaAndSizes > DK_DIRECTORY_LOADCONFIG ? nt->OptionalHeader.DataDirectory[ DK_DIRECTORY_LOADCONFIG ] : dir;
    if( nt->OptionalHeader.NumberOfRvaAndSizes > DK_DIRECTORY_LOADCONFIG && dir.VirtualAddress &&
        ( QWORD )dir.VirtualAddress + 0x60 <= size && *( DWORD* )( base + dir.VirtualAddress ) >= 0x60 )
    {
        QWORD cookie = *( QWORD* )( base + dir.VirtualAddress + 0x58 );         // SecurityCookie
        if( cookie >= ( QWORD )base && cookie + 8 <= ( QWORD )base + size )
        {
            // [비트] 시간과 주소를 섞어 예측하기 어려운 48비트 값을 만든다
            QWORD value = ( ReadTSC() ^ cookie ) & 0x0000FFFFFFFFFFFFULL;
            if( value == 0 || value == 0x00002B992DDFA232ULL ) value = 0x00004A474F530001ULL;
            *( QWORD* )cookie = value;
        }
    }

    int missingCount = 0;
    dir = nt->OptionalHeader.DataDirectory[ IMAGE_DIRECTORY_ENTRY_IMPORT ];
    for( QWORD at = dir.VirtualAddress ; dir.VirtualAddress ; at += sizeof( IMAGE_IMPORT_DESCRIPTOR ) )
    {
        if( at + sizeof( IMAGE_IMPORT_DESCRIPTOR ) > size ) return "damaged file (imports)";
        const IMAGE_IMPORT_DESCRIPTOR* desc = ( const IMAGE_IMPORT_DESCRIPTOR* )( base + at );
        if( !desc->Name ) break;
        const char* module = Win32_PEString( base, size, desc->Name );
        QWORD names = desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk;
        QWORD slots = desc->FirstThunk;
        if( !module || !names || !slots ) return "damaged file (imports)";
        for( ; ; names += 8, slots += 8 )
        {
            if( names + 8 > size || slots + 8 > size ) return "damaged file (imports)";
            QWORD import = *( QWORD* )( base + names );
            if( !import ) break;
            // [비트] 비트 63 = 이름이 아니라 번호로 찾는 함수 (지원하지 않는다)
            const char* symbol = ( import >> 63 ) ? NULL : Win32_PEString( base, size, import + 2 );
            void* function = symbol ? dk_find_export( module, symbol ) : NULL;
            if( !function )
            {
                DebugLog_Write( "DRIVER", "MISSING %s!%s", module, symbol ? symbol : "(ordinal)" );
                if( missingCount++ == 0 )
                {
                    char part[ 64 ];
                    Inf_CopyText( part, module, 24 );
                    int n = sprintf( missing, "needs %s!", part );
                    Inf_CopyText( part, symbol ? symbol : "(ordinal)", 60 );
                    sprintf( missing + n, "%s", part );
                }
                continue;
            }
            *( void** )( base + slots ) = function;
        }
    }
    if( missingCount )
    {
        char more[ 32 ];
        more[ 0 ] = '\0';
        if( missingCount > 1 ) sprintf( more, " and %d more", missingCount - 1 );
        sprintf( missing + strlen( missing ), "%s, which JG OS does not have", more );
        return missing;
    }
    image->base = base;                                 // 이제부터 주소로 이 드라이버를 찾을 수 있다
    return NULL;
}

/**
 *  적재한 드라이버의 메모리 해제
 *
 *  입력   : image (DRIVER_IMAGE*) - 적재한 드라이버
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) dm_task() → dm_update() → dm_stop_file() → DriverKernel_Release() → dk_free_image()
 *  호출하는 곳 : DriverKernel_Load(), DriverKernel_Release()
 *  호출하는 함수 : FreeMemory()
 */
static void dk_free_image( DRIVER_IMAGE* image )
{
    void* raw = image->raw;
    image->base = NULL;
    image->raw = NULL;
    image->used = FALSE;
    if( raw ) FreeMemory( raw );
}

/**
 *  8비트 문자열 두 개를 이어 16비트 문자열로 만들기
 *
 *  입력   : capacity (int) - out의 글자 수
 *           prefix (const char*) - 앞부분
 *           text (const char*) - 뒷부분
 *  출력   : out (WCHAR*) - 결과
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind_all() → dm_bind() → dm_start_file() → DriverKernel_Load() → dk_wide()
 *  호출하는 곳 : DriverKernel_Load()
 */
static void dk_wide( WCHAR* out, int capacity, const char* prefix, const char* text )
{
    int n = 0;
    while( *prefix && n < capacity - 1 ) out[ n++ ] = ( BYTE )*prefix++;
    while( *text && n < capacity - 1 ) out[ n++ ] = ( BYTE )*text++;
    out[ n ] = 0;
}

/**
 *  드라이버 파일을 적재하고 DriverEntry 부르기
 *
 *  기능   : 이미 적재한 파일이면 사용 수만 늘린다
 *  입력   : path (const char*) - .sys 파일의 경로
 *           service (const char*) - 드라이버의 이름 (INF의 AddService)
 *  출력   : status (DRIVER_STATUS*) - 실패했을 때의 문제 번호와 설명
 *  반환   : DRIVER_IMAGE* - 드라이버, 실패하면 NULL
 *  콜스택 : 부트로더 → START → Main() → … → dm_scan() → dm_bind_all() → dm_bind() → dm_start_file() → DriverKernel_Load()
 *  호출하는 곳 : dm_start_file()
 *  호출하는 함수 : Inf_CompareText(), DriverNtos_Start(), VFS_GetFileSize(), AllocateMemory(), VFS_ReadFile(), memset(), Inf_CopyText(), dk_map_image(), dk_free_image(), FreeMemory() 외 7개
 */
DRIVER_IMAGE* DriverKernel_Load( const char* path, const char* service, DRIVER_STATUS* status )
{
    DRIVER_IMAGE* image = NULL;
    for( int i = 0 ; i < DK_MAX_IMAGES ; i++ )
        if( gs_images[ i ].used && Inf_CompareText( gs_images[ i ].path, path ) == 0 )
        {
            gs_images[ i ].users++;                     // 이미 적재한 드라이버
            return &gs_images[ i ];
        }
    for( int i = 0 ; i < DK_MAX_IMAGES && !image ; i++ )
        if( !gs_images[ i ].used ) image = &gs_images[ i ];

    DriverNtos_Start();
    char missing[ 160 ];
    const char* error = NULL;
    QWORD size = VFS_GetFileSize( path ), read = 0;
    BYTE* file = NULL;
    status->problem = DRIVER_PROBLEM_LOAD;
    status->ntStatus = ( DWORD )STATUS_INVALID_IMAGE_FORMAT;
    if( !image ) error = "too many drivers are loaded";
    else if( !size ) error = "driver file is missing";
    else if( size > DK_MAX_IMAGESIZE ) error = "driver file is too large";
    else if( ( file = ( BYTE* )AllocateMemory( size ) ) == NULL ) error = "not enough memory";
    else if( !VFS_ReadFile( path, file, size, &read ) || read != size ) error = "driver file cannot be read";
    if( !error )
    {
        memset( image, 0, sizeof( *image ) );
        image->used = TRUE;
        Inf_CopyText( image->path, path, sizeof( image->path ) );
        image->name = image->path;
        for( const char* p = image->path ; *p ; p++ )
            if( *p == '/' || *p == '\\' ) image->name = p + 1;
        error = dk_map_image( image, file, size, missing );
        if( error == missing ) status->ntStatus = ( DWORD )STATUS_ENTRYPOINT_NOT_FOUND;
        if( error ) dk_free_image( image );
    }
    if( file ) FreeMemory( file );
    if( error )
    {
        char text[ 300 ];
        const char* name = path;
        for( const char* p = path ; *p ; p++ )
            if( *p == '/' || *p == '\\' ) name = p + 1;
        sprintf( text, "%s: %s", name, error );
        Inf_CopyText( status->detail, text, sizeof( status->detail ) );
        DebugLog_Write( "DRIVER", "LOAD_FAIL %s: %s", path, error );
        return NULL;
    }

    const IMAGE_NT_HEADERS64* nt = ( const IMAGE_NT_HEADERS64* )( image->base + ( ( IMAGE_DOS_HEADER* )image->base )->e_lfanew );
    DRIVER_OBJECT* object = &image->object;
    UNICODE_STRING registry;
    dk_wide( image->objectName, 80, "\\Driver\\", service );
    dk_wide( image->registryPath, 128, "\\Registry\\Machine\\System\\CurrentControlSet\\Services\\", service );
    dk_RtlInitUnicodeString( &registry, image->registryPath );
    dk_RtlInitUnicodeString( &object->DriverName, image->objectName );
    dk_RtlInitUnicodeString( &image->extension.ServiceKeyName, image->objectName + 8 );
    image->extension.DriverObject = object;
    object->Type = 4;
    object->Size = sizeof( DRIVER_OBJECT );
    object->DriverStart = image->base;
    object->DriverSize = image->size;
    object->DriverExtension = &image->extension;
    object->DriverInit = ( PDRIVER_INITIALIZE )( image->base + nt->OptionalHeader.AddressOfEntryPoint );
    for( int i = 0 ; i <= IRP_MJ_MAXIMUM_FUNCTION ; i++ ) object->MajorFunction[ i ] = dk_invalid_request;

    DebugLog_Write( "DRIVER", "LOAD %s base=0x%Q size=0x%X entry=0x%X", image->path, ( QWORD )image->base, image->size,
                    nt->OptionalHeader.AddressOfEntryPoint );
    DK_CONTEXT context;
    dk_enter( &context );
    NTSTATUS result = object->DriverInit( object, &registry );
    dk_leave( &context );
    if( !NT_SUCCESS( result ) )
    {
        status->problem = DRIVER_PROBLEM_ENTRY;
        status->ntStatus = ( DWORD )result;
        sprintf( status->detail, "DriverEntry failed (0x%X)", ( DWORD )result );
        DebugLog_Write( "DRIVER", "ENTRY_FAIL %s status=0x%X", image->path, ( DWORD )result );
        if( image->threads == 0 ) dk_free_image( image );
        else image->path[ 0 ] = '\0';                     // 다시 쓰지 않는다
        return NULL;
    }
    image->users = 1;
    status->problem = DRIVER_PROBLEM_NONE;
    status->ntStatus = 0;
    return image;
}

/**
 *  드라이버의 AddDevice를 불러 장치 맡기기
 *
 *  입력   : image (DRIVER_IMAGE*) - 적재한 드라이버
 *           pdo (DEVICE_OBJECT*) - 장치 객체
 *  반환   : NTSTATUS - 드라이버의 결과
 *  콜스택 : 부트로더 → START → Main() → … → dm_scan() → dm_bind_all() → dm_bind() → dm_start_file() → DriverKernel_AddDevice()
 *  호출하는 곳 : dm_start_file()
 *  호출하는 함수 : dk_enter(), dk_leave()
 */
NTSTATUS DriverKernel_AddDevice( DRIVER_IMAGE* image, DEVICE_OBJECT* pdo )
{
    DK_CONTEXT context;
    dk_enter( &context );
    NTSTATUS result = image->extension.AddDevice( &image->object, pdo );
    dk_leave( &context );
    return result;
}

/**
 *  드라이버의 사용 수를 줄이고, 마지막이면 메모리에서 내리기
 *
 *  기능   : 마지막 장치가 없어지면 메모리에서 내린다. 스레드나 장치 객체가 남아 있으면 내리지 않는다
 *           드라이버의 스레드나 장치 객체가 남아 있으면 내리지 않는다
 *  입력   : image (DRIVER_IMAGE*) - 적재한 드라이버
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (태스크) dm_task() → dm_update() → dm_stop_file() → DriverKernel_Release()
 *  호출하는 곳 : dm_stop_file(), dm_start_file()
 *  호출하는 함수 : dk_flush_work(), dk_KeFlushQueuedDpcs(), dk_enter(), dk_leave(), DebugLog_Write(), DriverNtos_ReleaseImage(), dk_free_image()
 */
void DriverKernel_Release( DRIVER_IMAGE* image )
{
    if( !image || --image->users > 0 ) return;
    dk_flush_work();
    dk_KeFlushQueuedDpcs();
    if( image->threads == 0 && !image->object.DeviceObject )
    {
        if( image->object.DriverUnload )
        {
            DK_CONTEXT context;
            dk_enter( &context );
            image->object.DriverUnload( &image->object );
            dk_leave( &context );
        }
        else if( image->extension.AddDevice )
        {
            DebugLog_Write( "DRIVER", "KEEP %s (no DriverUnload)", image->name );
            return;
        }
        DriverClass_ReleaseImage( ( QWORD )image->base, ( QWORD )image->base + image->size );
        DriverNtos_ReleaseImage( image );
        DebugLog_Write( "DRIVER", "UNLOAD %s", image->name );
        dk_free_image( image );
    }
    else
        DebugLog_Write( "DRIVER", "KEEP %s threads=%d", image->name, image->threads );
}

/**
 *  드라이버 환경 준비: 잠금, 시간 재기, 기본 KPCR
 *
 *  기능   : 타이머가 열 번 울리는 동안 TSC가 얼마나 늘어나는지 재서 백만분의 1초를 구한다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → DriverKernel_Initialize()
 *  호출하는 곳 : DriverManager_Boot()
 *  호출하는 함수 : InitializeSpinLock(), GetTickCount(), Pause, ReadTSC, dk_initialize_pcr(), DriverNtos_Initialize()
 */
void DriverKernel_Initialize( void )
{
    InitializeSpinLock( &gs_threadLock );
    InitializeSpinLock( &gs_interruptLock );
    InitializeSpinLock( &gs_dpcLock );
    InitializeSpinLock( &gs_netLock );
    InitializeSpinLock( &gs_wlanLock );
    // KeStallExecutionProcessor()가 쓸 TSC 속도를 잰다
    QWORD tick = GetTickCount();
    while( GetTickCount() == tick ) Pause();
    tick = GetTickCount();
    QWORD start = ReadTSC();
    while( GetTickCount() - tick < 10 ) Pause();
    gs_tscPerUs = ( ReadTSC() - start ) / 10000;
    if( gs_tscPerUs == 0 ) gs_tscPerUs = 1;
    dk_initialize_pcr( gs_pcrs[ 0 ], gs_kernelThread );
    DriverNtos_Initialize();
}
