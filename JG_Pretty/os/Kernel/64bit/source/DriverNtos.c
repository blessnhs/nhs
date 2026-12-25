/**
 *  file    DriverNtos.c
 *  brief   Windows 드라이버가 부르는 ntoskrnl.exe / hal.dll 함수 (DriverKernel.c에 없는 것)
 *
 *  이름과 인자는 Windows Driver Kit의 공개 문서를 따른다. 커널 메모리는 가상 주소와
 *  물리 주소가 같으므로 MDL과 DMA는 주소를 그대로 쓴다. 프로세서는 하나만 있다고 알린다.
 */

#include "DriverKernel.h"
#include "DriverInf.h"
#include "AssemblyUtility.h"
#include "DebugLog.h"
#include "DynamicMemory.h"
#include "RTC.h"
#include "Utility.h"

#define NT_MAJOR                10
#define NT_MINOR                0
#define NT_BUILD                14393           // Windows 10 1607 (NDIS 6.60)
#define NT_WORKERS              3
#define NT_MAX_KEYS             16
#define NT_SHARED_DATA          0xFFFFF78000000000ULL
#define NT_IRP_BUILT            0x80            // IRP.AllocationFlags: IoBuild...Request()로 만들었다

#define STATUS_OBJECT_NAME_NOT_FOUND    ( ( NTSTATUS )0xC0000034 )
#define STATUS_BUFFER_OVERFLOW          ( ( NTSTATUS )0x80000005 )
#define STATUS_REVISION_MISMATCH        ( ( NTSTATUS )0xC0000059 )

typedef __builtin_ms_va_list NT_ARGS;
typedef struct { USHORT Length, MaximumLength; char* Buffer; } ANSI_STRING;

void* dk_find_export( const char* module, const char* name );

/* ---------------------------------------------------------------------------
 * 시간과 KUSER_SHARED_DATA. 드라이버는 이 주소에서 시간과 버전을 직접 읽는다
 * ------------------------------------------------------------------------- */
static QWORD gs_bootTime;                       // 부팅 시각 (1601년부터 100ns)
static BYTE* volatile gs_shared;

static QWORD nt_days( int year, int month, int day )            // 1601-01-01부터
{
    static const short before[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    int y = year - 1601;
    BOOL leap = ( year % 4 == 0 && ( year % 100 != 0 || year % 400 == 0 ) ) ? TRUE : FALSE;
    return ( QWORD )y * 365 + y / 4 - y / 100 + y / 400 + before[ month - 1 ] + ( leap && month > 2 ? 1 : 0 ) + day - 1;
}

QWORD dk_system_time( void ) { return gs_bootTime + GetTickCount() * 10000; }

static void nt_ksystem_time( BYTE* at, QWORD value )            // KSYSTEM_TIME: High2, Low, High1 순서로 쓴다
{
    *( volatile DWORD* )( at + 8 ) = ( DWORD )( value >> 32 );
    *( volatile DWORD* )at = ( DWORD )value;
    *( volatile DWORD* )( at + 4 ) = ( DWORD )( value >> 32 );
}

static void nt_update_time( void )
{
    QWORD tick = GetTickCount();
    nt_ksystem_time( gs_shared + 0x08, tick * 10000 );                  // InterruptTime
    nt_ksystem_time( gs_shared + 0x14, gs_bootTime + tick * 10000 );    // SystemTime
    nt_ksystem_time( gs_shared + 0x320, tick );                         // TickCount (1ms)
}

static QWORD* nt_page_table( QWORD* entry )
{
    if( !( *entry & 1 ) )
    {
        PHYSICAL_ADDRESS any;
        any.QuadPart = -1LL & 0x7FFFFFFFFFFFFFFFLL;
        void* page = dk_MmAllocateContiguousMemory( 4096, any );
        if( !page ) return NULL;
        MemSet( page, 0, 4096 );
        *entry = ( QWORD )page | 3;
    }
    return ( QWORD* )( *entry & 0x000FFFFFFFFFF000ULL );
}

static void nt_map_shared_data( void )
{
    QWORD* table = ( QWORD* )( ReadCr3() & 0x000FFFFFFFFFF000ULL );
    for( int shift = 39 ; table && shift > 12 ; shift -= 9 ) table = nt_page_table( &table[ ( NT_SHARED_DATA >> shift ) & 0x1FF ] );
    BYTE* page = table ? ( BYTE* )nt_page_table( &table[ ( NT_SHARED_DATA >> 12 ) & 0x1FF ] ) : NULL;
    if( !page ) return;
    *( DWORD* )( page + 0x004 ) = 1 << 24;              // TickCountMultiplier: 1틱 = 1ms
    *( DWORD* )( page + 0x260 ) = NT_BUILD;
    *( DWORD* )( page + 0x264 ) = 1;                    // 워크스테이션
    page[ 0x268 ] = 1;
    *( DWORD* )( page + 0x26C ) = NT_MAJOR;
    *( DWORD* )( page + 0x270 ) = NT_MINOR;
    page[ 0x274 + 6 ] = page[ 0x274 + 10 ] = page[ 0x274 + 2 ] = page[ 0x274 + 14 ] = 1;    // SSE, SSE2, CMPXCHG8B, CMPXCHG16B
    *( DWORD* )( page + 0x3C0 ) = 1;                    // ActiveProcessorCount
    page[ 0x3C4 ] = 1;                                  // ActiveGroupCount
    gs_shared = page;
    nt_update_time();
}

static ULONG NTAPI dk_KeQueryTimeIncrement( void ) { return 10000; }
static ULONGLONG NTAPI dk_KeQueryInterruptTime( void ) { return GetTickCount() * 10000; }
static ULONGLONG NTAPI dk_KeQueryInterruptTimePrecise( ULONGLONG* counter ) { if( counter ) *counter = GetTickCount() * 10000; return GetTickCount() * 10000; }
static void NTAPI dk_KeQuerySystemTimePrecise( ULONGLONG* time ) { *time = dk_system_time(); }
static void NTAPI dk_KeQueryTickCount( ULONGLONG* tick ) { *tick = GetTickCount(); }
static void NTAPI dk_ExSystemTimeToLocalTime( const ULONGLONG* in, ULONGLONG* out ) { *out = *in; }

typedef struct { CSHORT Year, Month, Day, Hour, Minute, Second, Milliseconds, Weekday; } TIME_FIELDS;

static void NTAPI dk_RtlTimeToTimeFields( const ULONGLONG* time, TIME_FIELDS* f )
{
    QWORD ms = *time / 10000, days = ms / 86400000;
    int year = 1601 + ( int )( days / 366 ), month = 1;
    while( nt_days( year + 1, 1, 1 ) <= days ) year++;
    while( month < 12 && nt_days( year, month + 1, 1 ) <= days ) month++;
    f->Year = ( CSHORT )year;
    f->Month = ( CSHORT )month;
    f->Day = ( CSHORT )( days - nt_days( year, month, 1 ) + 1 );
    f->Hour = ( CSHORT )( ms / 3600000 % 24 );
    f->Minute = ( CSHORT )( ms / 60000 % 60 );
    f->Second = ( CSHORT )( ms / 1000 % 60 );
    f->Milliseconds = ( CSHORT )( ms % 1000 );
    f->Weekday = ( CSHORT )( ( days + 1 ) % 7 );
}

static BOOLEAN NTAPI dk_RtlTimeFieldsToTime( const TIME_FIELDS* f, ULONGLONG* time )
{
    if( f->Year < 1601 || f->Month < 1 || f->Month > 12 || f->Day < 1 ) return FALSE;
    *time = ( ( ( nt_days( f->Year, f->Month, f->Day ) * 24 + f->Hour ) * 60 + f->Minute ) * 60 + f->Second ) * 10000000ULL +
            f->Milliseconds * 10000ULL;
    return TRUE;
}

/* ---------------------------------------------------------------------------
 * 타이머와 작업 항목
 * ------------------------------------------------------------------------- */
static SPINLOCK      gs_timerLock, gs_workLock;
static LIST_ENTRY    gs_timers = { &gs_timers, &gs_timers };
static DK_WORK      *gs_workHead, *gs_workTail;
static volatile int  gs_workRunning;

static KTIMER* nt_timer( LIST_ENTRY* entry ) { return ( KTIMER* )( ( BYTE* )entry - DK_OFFSET( KTIMER, TimerListEntry ) ); }

static BOOL nt_unlink_timer( KTIMER* timer )
{
    if( !timer->Header.Inserted ) return FALSE;
    timer->TimerListEntry.Blink->Flink = timer->TimerListEntry.Flink;
    timer->TimerListEntry.Flink->Blink = timer->TimerListEntry.Blink;
    timer->Header.Inserted = 0;
    return TRUE;
}

static void nt_link_timer( KTIMER* timer )
{
    timer->TimerListEntry.Flink = &gs_timers;
    timer->TimerListEntry.Blink = gs_timers.Blink;
    gs_timers.Blink->Flink = &timer->TimerListEntry;
    gs_timers.Blink = &timer->TimerListEntry;
    timer->Header.Inserted = 1;
}

void dk_initialize_timer( KTIMER* timer, int type )
{
    MemSet( timer, 0, sizeof( *timer ) );
    timer->Header.Type = ( UCHAR )( DK_TYPE_TIMER + type );
    timer->Header.Size = sizeof( *timer ) / 4;
}

/* due: 음수이면 지금부터, 양수이면 그 시각에 (100ns). 전에 걸려 있었으면 TRUE */
BOOL dk_set_timer( KTIMER* timer, LONGLONG due, LONG period, KDPC* dpc )
{
    QWORD now = GetTickCount(), system = dk_system_time();
    QWORD wait = due <= 0 ? ( QWORD )( -due + 9999 ) / 10000 : ( QWORD )due > system ? ( ( QWORD )due - system + 9999 ) / 10000 : 0;
    LockForSpinLock( &gs_timerLock );
    BOOL was = nt_unlink_timer( timer );
    timer->Header.SignalState = 0;
    timer->DueTime = now + wait;
    timer->Period = period;
    timer->Dpc = dpc;
    nt_link_timer( timer );
    UnlockForSpinLock( &gs_timerLock );
    return was;
}

BOOLEAN NTAPI dk_KeCancelTimer( KTIMER* timer )
{
    LockForSpinLock( &gs_timerLock );
    BOOL was = nt_unlink_timer( timer );
    UnlockForSpinLock( &gs_timerLock );
    return was;
}

static void nt_run_timers( void )
{
    QWORD now = GetTickCount();
    LockForSpinLock( &gs_timerLock );
    for( LIST_ENTRY *e = gs_timers.Flink, *next ; e != &gs_timers ; e = next )
    {
        KTIMER* t = nt_timer( e );
        next = e->Flink;
        if( t->DueTime > now ) continue;
        t->Header.SignalState = 1;
        if( t->Period > 0 ) t->DueTime = now + ( QWORD )t->Period;
        else nt_unlink_timer( t );
        if( t->Dpc ) dk_KeInsertQueueDpc( t->Dpc, NULL, NULL );         // 잠금이 있어 여기서는 실행되지 않는다
    }
    UnlockForSpinLock( &gs_timerLock );
}

static volatile BOOL gs_started;                // 드라이버 파일을 하나라도 적재했다

static void nt_tick( void* argument )
{
    ( void )argument;
    nt_run_timers();
    DriverNdis_Poll();
    dk_run_dpcs();                              // 드라이버가 CR8만 내려서 남아 있던 DPC도 실행한다
}

/* 부트 프로세서의 타이머 인터럽트가 1ms마다 부른다 */
void DriverNtos_Tick( void )
{
    if( gs_shared ) nt_update_time();
    if( gs_started ) dk_run_in_interrupt( nt_tick, NULL );
}

void dk_queue_work( DK_WORK* work )
{
    LockForSpinLock( &gs_workLock );
    if( !work->queued )
    {
        work->queued = 1;
        work->next = NULL;
        if( gs_workTail ) gs_workTail->next = work; else gs_workHead = work;
        gs_workTail = work;
    }
    UnlockForSpinLock( &gs_workLock );
}

static void nt_worker_task( void )
{
    int idle = 0;
    void* pcr = dk_create_pcr( NULL );
    *( void** )( ( BYTE* )pcr + 0x188 ) = pcr;          // 태스크마다 다른 스레드로 보이게 한다
    dk_set_task_pcr( pcr );
    while( TRUE )
    {
        DK_WORK* work = NULL;
        if( gs_workHead )
        {
            LockForSpinLock( &gs_workLock );
            if( ( work = gs_workHead ) != NULL )
            {
                gs_workHead = work->next;
                if( !gs_workHead ) gs_workTail = NULL;
                gs_workRunning++;
                work->queued = 0;                       // 실행 중에 다시 넣거나 해제할 수 있다
            }
            UnlockForSpinLock( &gs_workLock );
        }
        if( !work ) { Sleep( ++idle > 500 ? 5 : 1 ); continue; }
        idle = 0;
        work->run( work );
        __sync_fetch_and_sub( &gs_workRunning, 1 );
    }
}

void dk_flush_work( void )
{
    for( int i = 0 ; i < 5000 && ( gs_workHead || gs_workRunning ) ; i++ ) Sleep( 1 );
}

void DriverNtos_ReleaseImage( const DRIVER_IMAGE* image )
{
    QWORD start = ( QWORD )image->base, end = start + image->size;
    LockForSpinLock( &gs_timerLock );
    for( LIST_ENTRY *e = gs_timers.Flink, *next ; e != &gs_timers ; e = next )
    {
        KTIMER* t = nt_timer( e );
        next = e->Flink;
        QWORD routine = t->Dpc ? ( QWORD )t->Dpc->DeferredRoutine : 0;
        if( ( ( QWORD )t >= start && ( QWORD )t < end ) || ( routine >= start && routine < end ) ) nt_unlink_timer( t );
    }
    UnlockForSpinLock( &gs_timerLock );
}

static void NTAPI dk_KeInitializeTimer( KTIMER* timer ) { dk_initialize_timer( timer, 0 ); }
static void NTAPI dk_KeInitializeTimerEx( KTIMER* timer, int type ) { dk_initialize_timer( timer, type ); }
static BOOLEAN NTAPI dk_KeSetTimer( KTIMER* timer, LARGE_INTEGER due, KDPC* dpc ) { return dk_set_timer( timer, due.QuadPart, 0, dpc ); }
static BOOLEAN NTAPI dk_KeSetTimerEx( KTIMER* timer, LARGE_INTEGER due, LONG period, KDPC* dpc ) { return dk_set_timer( timer, due.QuadPart, period, dpc ); }
static BOOLEAN NTAPI dk_KeSetCoalescableTimer( KTIMER* timer, LARGE_INTEGER due, ULONG period, ULONG tolerance, KDPC* dpc )
{
    ( void )tolerance;
    return dk_set_timer( timer, due.QuadPart, ( LONG )period, dpc );
}
static BOOLEAN NTAPI dk_KeReadStateTimer( KTIMER* timer ) { return timer->Header.SignalState > 0; }

typedef struct
{
    DK_WORK work;
    PVOID   device, context;
    PVOID   routine;
    BOOL    extended;
} IO_WORKITEM;

static void nt_run_io_work( DK_WORK* work )
{
    IO_WORKITEM item = *( IO_WORKITEM* )work;           // 처리 함수가 작업 항목을 해제할 수 있다
    if( item.extended ) ( ( void ( NTAPI* )( PVOID, PVOID, PVOID ) )item.routine )( item.device, item.context, work );
    else                ( ( void ( NTAPI* )( PVOID, PVOID ) )item.routine )( item.device, item.context );
}

static void NTAPI dk_IoInitializeWorkItem( PVOID object, IO_WORKITEM* item )
{
    MemSet( item, 0, sizeof( *item ) );
    item->work.run = nt_run_io_work;
    item->device = object;
}
static ULONG NTAPI dk_IoSizeofWorkItem( void ) { return sizeof( IO_WORKITEM ); }
static void NTAPI dk_IoUninitializeWorkItem( IO_WORKITEM* item ) { ( void )item; }
static PVOID NTAPI dk_IoAllocateWorkItem( PVOID object )
{
    IO_WORKITEM* item = ( IO_WORKITEM* )AllocateMemory( sizeof( IO_WORKITEM ) );
    if( item ) dk_IoInitializeWorkItem( object, item );
    return item;
}
static void NTAPI dk_IoFreeWorkItem( IO_WORKITEM* item ) { if( item ) FreeMemory( item ); }
static void NTAPI dk_IoQueueWorkItem( IO_WORKITEM* item, PVOID routine, ULONG queue, PVOID context )
{
    ( void )queue;
    item->routine = routine;
    item->context = context;
    item->extended = FALSE;
    dk_queue_work( &item->work );
}
static void NTAPI dk_IoQueueWorkItemEx( IO_WORKITEM* item, PVOID routine, ULONG queue, PVOID context )
{
    ( void )queue;
    item->routine = routine;
    item->context = context;
    item->extended = TRUE;
    dk_queue_work( &item->work );
}

typedef struct { LIST_ENTRY List; void ( NTAPI *WorkerRoutine )( PVOID ); PVOID Parameter; } WORK_QUEUE_ITEM;
typedef struct { DK_WORK work; WORK_QUEUE_ITEM* item; } NT_EX_WORK;

static void nt_run_ex_work( DK_WORK* work )
{
    WORK_QUEUE_ITEM item = *( ( NT_EX_WORK* )work )->item;
    FreeMemory( work );
    item.WorkerRoutine( item.Parameter );
}

static void NTAPI dk_ExQueueWorkItem( WORK_QUEUE_ITEM* item, ULONG queue )
{
    ( void )queue;
    NT_EX_WORK* w = ( NT_EX_WORK* )AllocateMemory( sizeof( NT_EX_WORK ) );
    if( !w ) return;
    MemSet( w, 0, sizeof( *w ) );
    w->work.run = nt_run_ex_work;
    w->item = item;
    dk_queue_work( &w->work );
}

/* ---------------------------------------------------------------------------
 * IRQL, 스핀락, 뮤텍스, 세마포어
 * ------------------------------------------------------------------------- */
static KIRQL NTAPI dk_KeGetCurrentIrql( void ) { return dk_irql(); }
static KIRQL NTAPI dk_KfRaiseIrql( KIRQL level )
{
    if( level < DISPATCH_LEVEL )                        // APC_LEVEL: 인터럽트를 끄지 않는다
    {
        KIRQL old = dk_irql();
        __asm__ volatile( "mov %0, %%cr8" : : "r"( ( QWORD )level ) : "memory" );
        return old;
    }
    return dk_raise( level );
}
static void NTAPI dk_KeLowerIrql( KIRQL level ) { dk_lower( level ); }
static KIRQL NTAPI dk_KeRaiseIrqlToDpcLevel( void ) { return dk_raise( DISPATCH_LEVEL ); }
static void NTAPI dk_KeRaiseIrql( KIRQL level, KIRQL* old ) { *old = dk_KfRaiseIrql( level ); }

static void nt_spin( volatile KSPIN_LOCK* lock )
{
    while( __sync_lock_test_and_set( lock, 1 ) ) while( *lock ) Pause();
}

static void NTAPI dk_KeInitializeSpinLock( KSPIN_LOCK* lock ) { *lock = 0; }
static void NTAPI dk_KeAcquireSpinLockAtDpcLevel( KSPIN_LOCK* lock ) { nt_spin( lock ); }
static void NTAPI dk_KeReleaseSpinLockFromDpcLevel( KSPIN_LOCK* lock ) { __sync_lock_release( lock ); }
static BOOLEAN NTAPI dk_KeTryToAcquireSpinLockAtDpcLevel( KSPIN_LOCK* lock ) { return __sync_lock_test_and_set( lock, 1 ) ? FALSE : TRUE; }
static BOOLEAN NTAPI dk_KeTestSpinLock( KSPIN_LOCK* lock ) { return *( volatile KSPIN_LOCK* )lock ? FALSE : TRUE; }

typedef struct { PVOID Next; KSPIN_LOCK* Lock; KIRQL OldIrql; } KLOCK_QUEUE_HANDLE;
static void NTAPI dk_KeAcquireInStackQueuedSpinLock( KSPIN_LOCK* lock, KLOCK_QUEUE_HANDLE* handle )
{
    handle->Lock = lock;
    handle->OldIrql = dk_raise( DISPATCH_LEVEL );
    nt_spin( lock );
}
static void NTAPI dk_KeReleaseInStackQueuedSpinLock( KLOCK_QUEUE_HANDLE* handle )
{
    __sync_lock_release( handle->Lock );
    dk_lower( handle->OldIrql );
}
static void NTAPI dk_KeAcquireInStackQueuedSpinLockAtDpcLevel( KSPIN_LOCK* lock, KLOCK_QUEUE_HANDLE* handle )
{
    handle->Lock = lock;
    nt_spin( lock );
}
static void NTAPI dk_KeReleaseInStackQueuedSpinLockFromDpcLevel( KLOCK_QUEUE_HANDLE* handle ) { __sync_lock_release( handle->Lock ); }

/* EX_SPIN_LOCK: 음수이면 쓰는 쪽이 가졌고, 양수이면 읽는 쪽의 수이다 */
static void NTAPI dk_ExAcquireSpinLockSharedAtDpcLevel( volatile LONG* lock )
{
    while( TRUE )
    {
        LONG n = *lock;
        if( n >= 0 && __sync_bool_compare_and_swap( lock, n, n + 1 ) ) return;
        Pause();
    }
}
static void NTAPI dk_ExReleaseSpinLockSharedFromDpcLevel( volatile LONG* lock ) { __sync_fetch_and_sub( lock, 1 ); }
static void NTAPI dk_ExAcquireSpinLockExclusiveAtDpcLevel( volatile LONG* lock ) { while( !__sync_bool_compare_and_swap( lock, 0, -1 ) ) Pause(); }
static void NTAPI dk_ExReleaseSpinLockExclusiveFromDpcLevel( volatile LONG* lock ) { __atomic_store_n( lock, 0, __ATOMIC_RELEASE ); }
static KIRQL NTAPI dk_ExAcquireSpinLockShared( volatile LONG* lock )
{
    KIRQL old = dk_raise( DISPATCH_LEVEL );
    dk_ExAcquireSpinLockSharedAtDpcLevel( lock );
    return old;
}
static KIRQL NTAPI dk_ExAcquireSpinLockExclusive( volatile LONG* lock )
{
    KIRQL old = dk_raise( DISPATCH_LEVEL );
    dk_ExAcquireSpinLockExclusiveAtDpcLevel( lock );
    return old;
}
static void NTAPI dk_ExReleaseSpinLockShared( volatile LONG* lock, KIRQL old ) { dk_ExReleaseSpinLockSharedFromDpcLevel( lock ); dk_lower( old ); }
static void NTAPI dk_ExReleaseSpinLockExclusive( volatile LONG* lock, KIRQL old ) { dk_ExReleaseSpinLockExclusiveFromDpcLevel( lock ); dk_lower( old ); }

static KIRQL NTAPI dk_KeAcquireInterruptSpinLock( PVOID interrupt )
{
    ( void )interrupt;
    KIRQL old = dk_raise( 5 );
    dk_lock_interrupts();
    return old;
}
static void NTAPI dk_KeReleaseInterruptSpinLock( PVOID interrupt, KIRQL old )
{
    ( void )interrupt;
    dk_unlock_interrupts();
    dk_lower( old );
}
static BOOLEAN NTAPI dk_KeSynchronizeExecution( PVOID interrupt, BOOLEAN ( NTAPI *routine )( PVOID ), PVOID context )
{
    KIRQL old = dk_KeAcquireInterruptSpinLock( interrupt );
    BOOLEAN result = routine( context );
    dk_KeReleaseInterruptSpinLock( interrupt, old );
    return result;
}

static LONG NTAPI dk_KeReadStateEvent( KEVENT* event ) { return event->Header.SignalState; }
static LONG NTAPI dk_KeResetEvent( KEVENT* event ) { return __atomic_exchange_n( &event->Header.SignalState, 0, __ATOMIC_ACQ_REL ); }
static void NTAPI dk_KeInitializeMutex( KMUTANT* mutex, ULONG level )
{
    ( void )level;
    MemSet( mutex, 0, sizeof( *mutex ) );
    mutex->Header.Type = DK_TYPE_MUTEX;
    mutex->Header.SignalState = 1;
}
static void NTAPI dk_KeInitializeSemaphore( DISPATCHER_HEADER* semaphore, LONG count, LONG limit )
{
    MemSet( semaphore, 0, sizeof( *semaphore ) );
    semaphore->Type = DK_TYPE_SEMAPHORE;
    semaphore->SignalState = count;
    *( LONG* )( semaphore + 1 ) = limit;
}
static LONG NTAPI dk_KeReleaseSemaphore( DISPATCHER_HEADER* semaphore, LONG increment, LONG adjustment, BOOLEAN wait )
{
    ( void )increment; ( void )wait;
    return __sync_fetch_and_add( &semaphore->SignalState, adjustment );
}

typedef struct { volatile LONG Count; PVOID Owner; ULONG Contention; KEVENT Event; ULONG OldIrql; } FAST_MUTEX;
static BOOLEAN NTAPI dk_ExTryToAcquireFastMutex( FAST_MUTEX* mutex ) { return __sync_bool_compare_and_swap( &mutex->Count, 1, 0 ) ? TRUE : FALSE; }
static void NTAPI dk_ExAcquireFastMutex( FAST_MUTEX* mutex )
{
    while( !dk_ExTryToAcquireFastMutex( mutex ) )
        if( dk_can_wait() ) Sleep( 1 ); else Pause();
}
static void NTAPI dk_ExReleaseFastMutex( FAST_MUTEX* mutex ) { __atomic_store_n( &mutex->Count, 1, __ATOMIC_RELEASE ); }
static void NTAPI dk_KeInitializeGuardedMutex( FAST_MUTEX* mutex ) { MemSet( mutex, 0, sizeof( *mutex ) ); mutex->Count = 1; }

/* ERESOURCE(0x68 바이트)의 자리에 상태를 적는다. state: 0 비어 있음, 양수 읽는 수, -1 쓰는 중 */
typedef struct { volatile int state; int depth; QWORD owner; } NT_RESOURCE;
static QWORD nt_self( void )
{
    BOOL previous = SetInterruptFlag( FALSE );
    TCB* task = GetRunningTask( GetAPICID() );
    QWORD id = task ? task->stLink.qwID : 0;
    SetInterruptFlag( previous );
    return id;
}
static NTSTATUS NTAPI dk_ExInitializeResourceLite( NT_RESOURCE* r ) { MemSet( r, 0, 0x68 ); return STATUS_SUCCESS; }
static NTSTATUS NTAPI dk_ExDeleteResourceLite( NT_RESOURCE* r ) { ( void )r; return STATUS_SUCCESS; }
static BOOLEAN NTAPI dk_ExAcquireResourceExclusiveLite( NT_RESOURCE* r, BOOLEAN wait )
{
    if( r->state == -1 && r->owner == nt_self() ) { r->depth++; return TRUE; }
    while( !__sync_bool_compare_and_swap( &r->state, 0, -1 ) )
    {
        if( !wait ) return FALSE;
        Sleep( 1 );
    }
    r->owner = nt_self();
    r->depth = 1;
    return TRUE;
}
static BOOLEAN NTAPI dk_ExAcquireResourceSharedLite( NT_RESOURCE* r, BOOLEAN wait )
{
    if( r->state == -1 && r->owner == nt_self() ) { r->depth++; return TRUE; }
    while( TRUE )
    {
        int n = r->state;
        if( n >= 0 && __sync_bool_compare_and_swap( &r->state, n, n + 1 ) ) return TRUE;
        if( n >= 0 ) continue;
        if( !wait ) return FALSE;
        Sleep( 1 );
    }
}
static void NTAPI dk_ExReleaseResourceLite( NT_RESOURCE* r )
{
    if( r->state > 0 ) { __sync_fetch_and_sub( &r->state, 1 ); return; }
    if( --r->depth > 0 ) return;
    r->owner = 0;
    __atomic_store_n( &r->state, 0, __ATOMIC_RELEASE );
}
static void NTAPI dk_KeEnterCriticalRegion( void ) {}

/* ---------------------------------------------------------------------------
 * 목록과 룩어사이드
 * ------------------------------------------------------------------------- */
static LIST_ENTRY* NTAPI dk_ExInterlockedInsertHeadList( LIST_ENTRY* head, LIST_ENTRY* entry, KSPIN_LOCK* lock )
{
    KIRQL old = dk_raise( DISPATCH_LEVEL );
    nt_spin( lock );
    LIST_ENTRY* first = head->Flink;
    entry->Flink = first;
    entry->Blink = head;
    first->Blink = entry;
    head->Flink = entry;
    __sync_lock_release( lock );
    dk_lower( old );
    return first == head ? NULL : first;
}
static LIST_ENTRY* NTAPI dk_ExInterlockedInsertTailList( LIST_ENTRY* head, LIST_ENTRY* entry, KSPIN_LOCK* lock )
{
    KIRQL old = dk_raise( DISPATCH_LEVEL );
    nt_spin( lock );
    LIST_ENTRY* last = head->Blink;
    entry->Flink = head;
    entry->Blink = last;
    last->Flink = entry;
    head->Blink = entry;
    __sync_lock_release( lock );
    dk_lower( old );
    return last == head ? NULL : last;
}
static LIST_ENTRY* NTAPI dk_ExInterlockedRemoveHeadList( LIST_ENTRY* head, KSPIN_LOCK* lock )
{
    KIRQL old = dk_raise( DISPATCH_LEVEL );
    nt_spin( lock );
    LIST_ENTRY* first = head->Flink;
    if( first == head ) first = NULL;
    else
    {
        head->Flink = first->Flink;
        first->Flink->Blink = head;
    }
    __sync_lock_release( lock );
    dk_lower( old );
    return first;
}
static ULONG NTAPI dk_ExInterlockedAddUlong( ULONG* value, ULONG increment, KSPIN_LOCK* lock ) { ( void )lock; return __sync_fetch_and_add( value, increment ); }
static LONGLONG NTAPI dk_ExInterlockedAddLargeInteger( LONGLONG* value, LARGE_INTEGER increment, KSPIN_LOCK* lock )
{
    ( void )lock;
    return __sync_fetch_and_add( value, increment.QuadPart );
}

typedef struct { volatile QWORD low, next; } __attribute__(( aligned( 16 ) )) SLIST_HEADER;     // low: 깊이 16비트 + 순번 48비트

static BOOL nt_cas16( SLIST_HEADER* h, QWORD low, QWORD next, QWORD newLow, QWORD newNext )
{
    BYTE ok;
    __asm__ volatile( "lock cmpxchg16b %1\n\tsetz %0" : "=q"( ok ), "+m"( *h ), "+a"( low ), "+d"( next )
                      : "b"( newLow ), "c"( newNext ) : "memory", "cc" );
    return ok;
}
static void NTAPI dk_InitializeSListHead( SLIST_HEADER* h ) { h->low = h->next = 0; }
static PVOID NTAPI dk_ExpInterlockedPushEntrySList( SLIST_HEADER* h, QWORD* entry )
{
    QWORD low, next;
    do
    {
        low = h->low;
        next = h->next;
        *entry = next & ~15ULL;
    } while( !nt_cas16( h, low, next, ( ( low & ~0xFFFFULL ) + 0x10000 ) | ( ( low + 1 ) & 0xFFFF ), ( QWORD )entry | ( next & 15 ) ) );
    return ( PVOID )( next & ~15ULL );
}
static PVOID NTAPI dk_ExpInterlockedPopEntrySList( SLIST_HEADER* h )
{
    QWORD low, next;
    do
    {
        low = h->low;
        next = h->next;
        if( !( next & ~15ULL ) ) return NULL;
    } while( !nt_cas16( h, low, next, ( ( low & ~0xFFFFULL ) + 0x10000 ) | ( ( low - 1 ) & 0xFFFF ),
                        *( QWORD* )( next & ~15ULL ) | ( next & 15 ) ) );
    return ( PVOID )( next & ~15ULL );
}
static PVOID NTAPI dk_ExpInterlockedFlushSList( SLIST_HEADER* h )
{
    QWORD low, next;
    do
    {
        low = h->low;
        next = h->next;
        if( !( next & ~15ULL ) ) return NULL;
    } while( !nt_cas16( h, low, next, ( low & ~0xFFFFULL ) + 0x10000, next & 15 ) );
    return ( PVOID )( next & ~15ULL );
}
static USHORT NTAPI dk_ExQueryDepthSList( SLIST_HEADER* h ) { return ( USHORT )h->low; }

typedef struct
{
    SLIST_HEADER ListHead;
    USHORT       Depth, MaximumDepth;
    ULONG        TotalAllocates, AllocateMisses, TotalFrees, FreeMisses;
    ULONG        Type, Tag, Size;
    PVOID        Allocate, Free;
    LIST_ENTRY   ListEntry;
    ULONG        LastTotalAllocates, LastAllocateMisses, Future[ 2 ];
} __attribute__(( aligned( 64 ) )) LOOKASIDE_LIST;
DK_CHECK( lookaside, DK_OFFSET( LOOKASIDE_LIST, Type ) == 0x24 && DK_OFFSET( LOOKASIDE_LIST, Allocate ) == 0x30 && sizeof( LOOKASIDE_LIST ) == 0x80 );

static void NTAPI dk_ExFreePool( PVOID p ) { dk_ExFreePoolWithTag( p, 0 ); }
static void NTAPI dk_ExInitializeNPagedLookasideList( LOOKASIDE_LIST* list, PVOID allocate, PVOID release, ULONG flags,
                                                      SIZE_T size, ULONG tag, USHORT depth )
{
    ( void )flags; ( void )depth;
    MemSet( list, 0, sizeof( *list ) );
    list->Depth = list->MaximumDepth = 256;
    list->Type = 512;
    list->Tag = tag;
    list->Size = ( ULONG )MAX( size, 16 );
    list->Allocate = allocate ? allocate : ( PVOID )dk_ExAllocatePoolWithTag;
    list->Free = release ? release : ( PVOID )dk_ExFreePool;
}
static void NTAPI dk_ExDeleteNPagedLookasideList( LOOKASIDE_LIST* list )
{
    PVOID entry;
    while( ( entry = dk_ExpInterlockedPopEntrySList( &list->ListHead ) ) != NULL ) ( ( void ( NTAPI* )( PVOID ) )list->Free )( entry );
}

/* ---------------------------------------------------------------------------
 * 메모리와 MDL
 * ------------------------------------------------------------------------- */
static PVOID NTAPI dk_ExAllocatePool( ULONG type, SIZE_T size ) { return dk_ExAllocatePoolWithTag( type, size, 0 ); }
static PVOID NTAPI dk_ExAllocatePoolWithTagPriority( ULONG type, SIZE_T size, ULONG tag, ULONG priority ) { ( void )priority; return dk_ExAllocatePoolWithTag( type, size, tag ); }
static PVOID NTAPI dk_ExAllocatePool2( ULONGLONG flags, SIZE_T size, ULONG tag )
{
    PVOID p = dk_ExAllocatePoolWithTag( 0, size, tag );
    if( p && !( flags & 2 ) ) dk_memset( p, 0, size );  // POOL_FLAG_UNINITIALIZED
    return p;
}
static PVOID NTAPI dk_ExAllocatePool3( ULONGLONG flags, SIZE_T size, ULONG tag, PVOID parameters, ULONG count )
{
    ( void )parameters; ( void )count;
    return dk_ExAllocatePool2( flags, size, tag );
}
static void NTAPI dk_ExFreePool2( PVOID p, ULONG tag, PVOID parameters, ULONG count ) { ( void )parameters; ( void )count; dk_ExFreePoolWithTag( p, tag ); }

static PVOID NTAPI dk_MmMapIoSpaceEx( PHYSICAL_ADDRESS address, SIZE_T size, ULONG protect ) { ( void )protect; return dk_MmMapIoSpace( address, size, 0 ); }
static PVOID NTAPI dk_MmAllocateContiguousMemorySpecifyCache( SIZE_T size, PHYSICAL_ADDRESS low, PHYSICAL_ADDRESS high,
                                                              PHYSICAL_ADDRESS boundary, ULONG cache )
{
    ( void )low; ( void )boundary; ( void )cache;
    return dk_MmAllocateContiguousMemory( size, high );
}
static PVOID NTAPI dk_MmAllocateContiguousNodeMemory( SIZE_T size, PHYSICAL_ADDRESS low, PHYSICAL_ADDRESS high,
                                                      PHYSICAL_ADDRESS boundary, ULONG protect, ULONG node )
{
    ( void )node;
    return dk_MmAllocateContiguousMemorySpecifyCache( size, low, high, boundary, protect );
}
static void NTAPI dk_MmFreeContiguousMemorySpecifyCache( PVOID p, SIZE_T size, ULONG cache ) { ( void )size; ( void )cache; dk_MmFreeContiguousMemory( p ); }
static PVOID NTAPI dk_MmAllocateNonCachedMemory( SIZE_T size )
{
    PHYSICAL_ADDRESS any;
    any.QuadPart = 0x7FFFFFFFFFFFFFFFLL;
    return dk_MmAllocateContiguousMemory( size, any );
}
static void NTAPI dk_MmFreeNonCachedMemory( PVOID p, SIZE_T size ) { ( void )size; dk_MmFreeContiguousMemory( p ); }
static BOOLEAN NTAPI dk_MmIsAddressValid( PVOID address ) { return ( QWORD )address >= 0x1000; }
static PVOID NTAPI dk_MmLockPagableDataSection( PVOID address ) { return address; }

static ULONG nt_mdl_pages( const void* address, SIZE_T length ) { return ( ULONG )( ( ( ( QWORD )address & 0xFFF ) + length + 0xFFF ) >> 12 ); }
static SIZE_T NTAPI dk_MmSizeOfMdl( PVOID address, SIZE_T length ) { return sizeof( MDL ) + nt_mdl_pages( address, length ) * 8; }

static void nt_initialize_mdl( MDL* mdl, PVOID address, ULONG length )
{
    MemSet( mdl, 0, sizeof( MDL ) );
    mdl->Size = ( CSHORT )( sizeof( MDL ) + MIN( nt_mdl_pages( address, length ), 4000 ) * 8 );
    mdl->StartVa = ( PVOID )( ( QWORD )address & ~0xFFFULL );
    mdl->ByteOffset = ( ULONG )( QWORD )address & 0xFFF;
    mdl->ByteCount = length;
}

void dk_set_mdl_pages( MDL* mdl )
{
    ULONG count = nt_mdl_pages( ( BYTE* )mdl->StartVa + mdl->ByteOffset, mdl->ByteCount );
    for( ULONG i = 0 ; i < count ; i++ ) DK_MDL_PAGES( mdl )[ i ] = ( ( QWORD )mdl->StartVa >> 12 ) + i;
}

static MDL* NTAPI dk_IoAllocateMdl( PVOID address, ULONG length, BOOLEAN secondary, BOOLEAN quota, IRP* irp )
{
    ( void )quota;
    MDL* mdl = ( MDL* )AllocateMemory( dk_MmSizeOfMdl( address, length ) );
    if( !mdl ) return NULL;
    nt_initialize_mdl( mdl, address, length );
    if( irp && !secondary ) irp->MdlAddress = mdl;
    else if( irp )
    {
        MDL* last = ( MDL* )irp->MdlAddress;
        while( last && last->Next ) last = last->Next;
        if( last ) last->Next = mdl; else irp->MdlAddress = mdl;
    }
    return mdl;
}
static void NTAPI dk_IoFreeMdl( MDL* mdl ) { if( mdl ) FreeMemory( mdl ); }
static void NTAPI dk_MmBuildMdlForNonPagedPool( MDL* mdl )
{
    mdl->MappedSystemVa = ( BYTE* )mdl->StartVa + mdl->ByteOffset;
    mdl->MdlFlags |= MDL_SOURCE_IS_NONPAGED_POOL;
    dk_set_mdl_pages( mdl );
}
MDL* dk_allocate_mdl( PVOID address, ULONG length )
{
    MDL* mdl = dk_IoAllocateMdl( address, length, FALSE, FALSE, NULL );
    if( mdl ) dk_MmBuildMdlForNonPagedPool( mdl );
    return mdl;
}
static void NTAPI dk_IoBuildPartialMdl( MDL* source, MDL* target, PVOID address, ULONG length )
{
    QWORD start = ( QWORD )source->StartVa + source->ByteOffset;
    ULONG skip = ( ULONG )( ( ( QWORD )address - ( QWORD )source->StartVa ) >> 12 );
    if( !length ) length = source->ByteCount - ( ULONG )( ( QWORD )address - start );
    nt_initialize_mdl( target, address, length );
    target->MdlFlags = MDL_PARTIAL | ( source->MdlFlags & ( MDL_SOURCE_IS_NONPAGED_POOL | MDL_MAPPED_TO_SYSTEM_VA ) );
    if( source->MdlFlags & ( MDL_SOURCE_IS_NONPAGED_POOL | MDL_MAPPED_TO_SYSTEM_VA ) )
        target->MappedSystemVa = ( BYTE* )source->MappedSystemVa + ( ( QWORD )address - start );
    for( ULONG i = 0 ; i < nt_mdl_pages( address, length ) ; i++ ) DK_MDL_PAGES( target )[ i ] = DK_MDL_PAGES( source )[ skip + i ];
}
static void NTAPI dk_MmProbeAndLockPages( MDL* mdl, CHAR mode, ULONG operation )
{
    ( void )mode; ( void )operation;
    dk_set_mdl_pages( mdl );
    mdl->MdlFlags |= MDL_PAGES_LOCKED;
}
static void NTAPI dk_MmUnlockPages( MDL* mdl ) { mdl->MdlFlags &= ~( MDL_PAGES_LOCKED | MDL_MAPPED_TO_SYSTEM_VA ); }
/* 물리 주소와 가상 주소가 같으므로 이어진 페이지는 이미 보인다. 이어지지 않으면 옮길 자리가 없다 */
static PVOID NTAPI dk_MmMapLockedPagesSpecifyCache( MDL* mdl, CHAR mode, ULONG cache, PVOID address, ULONG bugCheck, ULONG priority )
{
    ( void )mode; ( void )cache; ( void )address; ( void )bugCheck; ( void )priority;
    ULONG count = nt_mdl_pages( ( PVOID )( QWORD )mdl->ByteOffset, mdl->ByteCount );
    for( ULONG i = 1 ; i < count ; i++ )
        if( DK_MDL_PAGES( mdl )[ i ] != DK_MDL_PAGES( mdl )[ 0 ] + i ) return NULL;
    mdl->MappedSystemVa = ( PVOID )( ( DK_MDL_PAGES( mdl )[ 0 ] << 12 ) + mdl->ByteOffset );
    mdl->MdlFlags |= MDL_MAPPED_TO_SYSTEM_VA;
    return mdl->MappedSystemVa;
}
static PVOID NTAPI dk_MmMapLockedPages( MDL* mdl, CHAR mode ) { return dk_MmMapLockedPagesSpecifyCache( mdl, mode, 0, NULL, 0, 0 ); }
static void NTAPI dk_MmUnmapLockedPages( PVOID address, MDL* mdl ) { ( void )address; mdl->MdlFlags &= ~MDL_MAPPED_TO_SYSTEM_VA; }
static NTSTATUS NTAPI dk_MmProtectMdlSystemAddress( MDL* mdl, ULONG protect ) { ( void )mdl; ( void )protect; return STATUS_SUCCESS; }

static MDL* NTAPI dk_MmAllocatePagesForMdlEx( PHYSICAL_ADDRESS low, PHYSICAL_ADDRESS high, PHYSICAL_ADDRESS skip, SIZE_T size, ULONG cache, ULONG flags )
{
    ( void )low; ( void )skip; ( void )cache;
    BYTE* memory = ( BYTE* )dk_MmAllocateContiguousMemory( size, high );
    MDL* mdl = memory ? dk_IoAllocateMdl( memory, ( ULONG )size, FALSE, FALSE, NULL ) : NULL;
    if( !mdl )
    {
        if( memory ) dk_MmFreeContiguousMemory( memory );
        return NULL;
    }
    if( !( flags & 1 ) ) dk_memset( memory, 0, size );  // MM_DONT_ZERO_ALLOCATION
    dk_set_mdl_pages( mdl );
    mdl->StartVa = NULL;
    mdl->MdlFlags = MDL_PAGES_LOCKED;
    return mdl;
}
static MDL* NTAPI dk_MmAllocatePagesForMdl( PHYSICAL_ADDRESS low, PHYSICAL_ADDRESS high, PHYSICAL_ADDRESS skip, SIZE_T size )
{
    return dk_MmAllocatePagesForMdlEx( low, high, skip, size, 1, 0 );
}
static void NTAPI dk_MmFreePagesFromMdl( MDL* mdl ) { dk_MmFreeContiguousMemory( ( PVOID )( DK_MDL_PAGES( mdl )[ 0 ] << 12 ) ); }

/* ---------------------------------------------------------------------------
 * DMA
 * ------------------------------------------------------------------------- */
int dk_build_sg( const MDL* mdl, QWORD offset, QWORD length, SCATTER_GATHER_LIST* list, int capacity )
{
    int count = 0;
    QWORD end = 0;
    for( ; mdl && length ; mdl = mdl->Next )
    {
        if( offset >= mdl->ByteCount ) { offset -= mdl->ByteCount; continue; }
        QWORD left = MIN( length, mdl->ByteCount - offset ), at = mdl->ByteOffset + offset;
        offset = 0;
        length -= left;
        while( left )
        {
            QWORD part = MIN( left, 0x1000 - ( at & 0xFFF ) );
            QWORD address = ( DK_MDL_PAGES( mdl )[ at >> 12 ] << 12 ) + ( at & 0xFFF );
            if( count && address == end )
            {
                if( count <= capacity ) list->Elements[ count - 1 ].Length += ( ULONG )part;
            }
            else
            {
                if( count < capacity )
                {
                    list->Elements[ count ].Address.QuadPart = ( LONGLONG )address;
                    list->Elements[ count ].Length = ( ULONG )part;
                    list->Elements[ count ].Reserved = 0;
                }
                count++;
            }
            end = address + part;
            at += part;
            left -= part;
        }
    }
    if( list ) list->NumberOfElements = ( ULONG )MIN( count, capacity );
    return count;
}

typedef struct { USHORT Version, Size; const void* DmaOperations; } DMA_ADAPTER;

static QWORD nt_mdl_offset( const MDL* mdl, PVOID address ) { return ( QWORD )address - ( ( QWORD )mdl->StartVa + mdl->ByteOffset ); }
static void NTAPI nt_dma_put( DMA_ADAPTER* a ) { ( void )a; }
static PVOID NTAPI nt_dma_allocate( DMA_ADAPTER* a, ULONG length, PHYSICAL_ADDRESS* address, BOOLEAN cached )
{
    PHYSICAL_ADDRESS any;
    ( void )a; ( void )cached;
    any.QuadPart = 0xFFFFFFFFLL;
    PVOID p = dk_MmAllocateContiguousMemory( length, any );
    address->QuadPart = ( LONGLONG )( QWORD )p;
    return p;
}
static void NTAPI nt_dma_free( DMA_ADAPTER* a, ULONG length, PHYSICAL_ADDRESS address, PVOID p, BOOLEAN cached )
{
    ( void )a; ( void )length; ( void )address; ( void )cached;
    dk_MmFreeContiguousMemory( p );
}
static NTSTATUS NTAPI nt_dma_channel( DMA_ADAPTER* a, DEVICE_OBJECT* device, ULONG registers,
                                      ULONG ( NTAPI *routine )( DEVICE_OBJECT*, PVOID, PVOID, PVOID ), PVOID context )
{
    ( void )registers;
    routine( device, device ? device->CurrentIrp : NULL, a, context );
    return STATUS_SUCCESS;
}
static BOOLEAN NTAPI nt_dma_flush( DMA_ADAPTER* a, MDL* mdl, PVOID base, PVOID address, ULONG length, BOOLEAN write )
{
    ( void )a; ( void )mdl; ( void )base; ( void )address; ( void )length; ( void )write;
    return TRUE;
}
static void NTAPI nt_dma_free_registers( DMA_ADAPTER* a, PVOID base, ULONG count ) { ( void )a; ( void )base; ( void )count; }
static PHYSICAL_ADDRESS NTAPI nt_dma_map( DMA_ADAPTER* a, MDL* mdl, PVOID base, PVOID address, ULONG* length, BOOLEAN write )
{
    struct { SCATTER_GATHER_LIST list; SCATTER_GATHER_ELEMENT element; } one;
    ( void )a; ( void )base; ( void )write;
    dk_build_sg( mdl, nt_mdl_offset( mdl, address ), *length, &one.list, 1 );
    *length = one.list.Elements[ 0 ].Length;
    return one.list.Elements[ 0 ].Address;
}
static ULONG NTAPI nt_dma_alignment( DMA_ADAPTER* a ) { ( void )a; return 1; }
static ULONG NTAPI nt_dma_counter( DMA_ADAPTER* a ) { ( void )a; return 0; }

typedef void ( NTAPI *NT_LIST_CONTROL )( DEVICE_OBJECT*, IRP*, SCATTER_GATHER_LIST*, PVOID );
static NTSTATUS nt_dma_run( DEVICE_OBJECT* device, MDL* mdl, PVOID address, ULONG length, NT_LIST_CONTROL routine, PVOID context, SCATTER_GATHER_LIST* list, int capacity )
{
    dk_build_sg( mdl, nt_mdl_offset( mdl, address ), length, list, capacity );
    KIRQL old = dk_raise( DISPATCH_LEVEL );
    routine( device, device ? device->CurrentIrp : NULL, list, context );
    dk_lower( old );
    return STATUS_SUCCESS;
}
static NTSTATUS NTAPI nt_dma_get_list( DMA_ADAPTER* a, DEVICE_OBJECT* device, MDL* mdl, PVOID address, ULONG length,
                                       NT_LIST_CONTROL routine, PVOID context, BOOLEAN write )
{
    int count = dk_build_sg( mdl, nt_mdl_offset( mdl, address ), length, NULL, 0 );
    SCATTER_GATHER_LIST* list = ( SCATTER_GATHER_LIST* )AllocateMemory( sizeof( SCATTER_GATHER_LIST ) + count * sizeof( SCATTER_GATHER_ELEMENT ) );
    ( void )a; ( void )write;
    if( !list ) return STATUS_INSUFFICIENT_RESOURCES;
    list->Reserved = 1;                                 // PutScatterGatherList()에서 해제한다
    return nt_dma_run( device, mdl, address, length, routine, context, list, count );
}
static void NTAPI nt_dma_put_list( DMA_ADAPTER* a, SCATTER_GATHER_LIST* list, BOOLEAN write )
{
    ( void )a; ( void )write;
    if( list && list->Reserved == 1 ) FreeMemory( list );
}
static NTSTATUS NTAPI nt_dma_calculate( DMA_ADAPTER* a, MDL* mdl, PVOID address, ULONG length, ULONG* size, ULONG* registers )
{
    ( void )a; ( void )mdl;
    ULONG pages = nt_mdl_pages( address, length ) + 1;
    *size = ( ULONG )( sizeof( SCATTER_GATHER_LIST ) + pages * sizeof( SCATTER_GATHER_ELEMENT ) );
    if( registers ) *registers = pages;
    return STATUS_SUCCESS;
}
static NTSTATUS NTAPI nt_dma_build( DMA_ADAPTER* a, DEVICE_OBJECT* device, MDL* mdl, PVOID address, ULONG length, NT_LIST_CONTROL routine,
                                    PVOID context, BOOLEAN write, SCATTER_GATHER_LIST* list, ULONG size )
{
    ( void )a; ( void )write;
    int capacity = ( int )( ( size - sizeof( SCATTER_GATHER_LIST ) ) / sizeof( SCATTER_GATHER_ELEMENT ) );
    if( size < sizeof( SCATTER_GATHER_LIST ) || dk_build_sg( mdl, nt_mdl_offset( mdl, address ), length, NULL, 0 ) > capacity ) return STATUS_BUFFER_TOO_SMALL;
    list->Reserved = 0;
    return nt_dma_run( device, mdl, address, length, routine, context, list, capacity );
}
static NTSTATUS NTAPI nt_dma_build_mdl( DMA_ADAPTER* a, SCATTER_GATHER_LIST* list, MDL* mdl, MDL** out ) { ( void )a; ( void )list; *out = mdl; return STATUS_SUCCESS; }

static const struct { ULONG Size; const void* f[ 15 ]; } gs_dmaOperations =
{
    sizeof( gs_dmaOperations ),
    { nt_dma_put, nt_dma_allocate, nt_dma_free, nt_dma_channel, nt_dma_flush, nt_dma_put, nt_dma_free_registers, nt_dma_map, nt_dma_alignment,
      nt_dma_counter, nt_dma_get_list, nt_dma_put_list, nt_dma_calculate, nt_dma_build, nt_dma_build_mdl }
};
static DMA_ADAPTER gs_dmaAdapter = { 2, sizeof( DMA_ADAPTER ), &gs_dmaOperations };

PVOID DriverNtos_GetDmaAdapter( DEVICE_OBJECT* pdo, const void* description, ULONG* registers )
{
    ( void )pdo;
    if( description && *( const ULONG* )description > 2 ) return NULL;      // DMA v3는 함수가 더 많다
    if( registers ) *registers = 1024;
    return &gs_dmaAdapter;
}
static PVOID NTAPI dk_IoGetDmaAdapter( DEVICE_OBJECT* pdo, const void* description, ULONG* registers ) { return DriverNtos_GetDmaAdapter( pdo, description, registers ); }

/* ---------------------------------------------------------------------------
 * 문자열
 * ------------------------------------------------------------------------- */
#define NT_LOWER( c )       ( ( c ) >= 'A' && ( c ) <= 'Z' ? ( c ) + 32 : ( c ) )
#define NT_UPPER( c )       ( ( c ) >= 'a' && ( c ) <= 'z' ? ( c ) - 32 : ( c ) )

#define NT_STRING_FUNCTIONS( T, U, len, nlen, cpy, ncpy, cat, ncat, cmp, ncmp, icmp, nicmp, chr, rchr, str ) \
static SIZE_T NTAPI dk_##len( const T* s ) { SIZE_T n = 0; while( s[ n ] ) n++; return n; } \
static SIZE_T NTAPI dk_##nlen( const T* s, SIZE_T max ) { SIZE_T n = 0; while( n < max && s[ n ] ) n++; return n; } \
static T* NTAPI dk_##cpy( T* d, const T* s ) { SIZE_T i = 0; do d[ i ] = s[ i ]; while( s[ i++ ] ); return d; } \
static T* NTAPI dk_##ncpy( T* d, const T* s, SIZE_T n ) { SIZE_T i = 0; for( ; i < n && s[ i ] ; i++ ) d[ i ] = s[ i ]; for( ; i < n ; i++ ) d[ i ] = 0; return d; } \
static T* NTAPI dk_##cat( T* d, const T* s ) { dk_##cpy( d + dk_##len( d ), s ); return d; } \
static T* NTAPI dk_##ncat( T* d, const T* s, SIZE_T n ) { T* p = d + dk_##len( d ); while( n-- && *s ) *p++ = *s++; *p = 0; return d; } \
static int NTAPI dk_##ncmp( const T* a, const T* b, SIZE_T n ) { for( ; n ; a++, b++, n-- ) { if( *a != *b ) return ( int )( U )*a - ( int )( U )*b; if( !*a ) break; } return 0; } \
static int NTAPI dk_##cmp( const T* a, const T* b ) { return dk_##ncmp( a, b, ~0ULL ); } \
static int NTAPI dk_##nicmp( const T* a, const T* b, SIZE_T n ) { for( ; n ; a++, b++, n-- ) { int x = NT_LOWER( ( U )*a ), y = NT_LOWER( ( U )*b ); if( x != y ) return x - y; if( !x ) break; } return 0; } \
static int NTAPI dk_##icmp( const T* a, const T* b ) { return dk_##nicmp( a, b, ~0ULL ); } \
static T* NTAPI dk_##chr( const T* s, int c ) { for( ; ; s++ ) { if( *s == ( T )c ) return ( T* )s; if( !*s ) return NULL; } } \
static T* NTAPI dk_##rchr( const T* s, int c ) { const T* last = NULL; for( ; ; s++ ) { if( *s == ( T )c ) last = s; if( !*s ) return ( T* )last; } } \
static T* NTAPI dk_##str( const T* s, const T* find ) { SIZE_T n = dk_##len( find ); for( ; ; s++ ) { if( dk_##ncmp( s, find, n ) == 0 ) return ( T* )s; if( !*s ) return NULL; } }

NT_STRING_FUNCTIONS( char, BYTE, strlen, strnlen, strcpy, strncpy, strcat, strncat, strcmp, strncmp, _stricmp, _strnicmp, strchr, strrchr, strstr )
NT_STRING_FUNCTIONS( WCHAR, WCHAR, wcslen, wcsnlen, wcscpy, wcsncpy, wcscat, wcsncat, wcscmp, wcsncmp, _wcsicmp, _wcsnicmp, wcschr, wcsrchr, wcsstr )

#define NT_SAFE_COPY( name, T, copy, length ) \
static int NTAPI dk_##name( T* d, SIZE_T size, const T* s ) \
{ if( !d || !size ) return 22; if( !s || length( s ) >= size ) { d[ 0 ] = 0; return 34; } copy( d, s ); return 0; }
#define NT_SAFE_CAT( name, T, cat, length ) \
static int NTAPI dk_##name( T* d, SIZE_T size, const T* s ) \
{ if( !d || !size || !s || length( d ) + length( s ) >= size ) return 34; cat( d, s ); return 0; }
#define NT_SAFE_NCOPY( name, T, ncat, length ) \
static int NTAPI dk_##name( T* d, SIZE_T size, const T* s, SIZE_T n ) \
{ SIZE_T want = length( s ); if( !d || !size ) return 22; d[ 0 ] = 0; if( n == ~0ULL ) n = size - 1; if( MIN( want, n ) >= size ) return 34; ncat( d, s, n ); return 0; }
NT_SAFE_COPY( strcpy_s, char, dk_strcpy, dk_strlen )
NT_SAFE_COPY( wcscpy_s, WCHAR, dk_wcscpy, dk_wcslen )
NT_SAFE_CAT( strcat_s, char, dk_strcat, dk_strlen )
NT_SAFE_CAT( wcscat_s, WCHAR, dk_wcscat, dk_wcslen )
NT_SAFE_NCOPY( strncpy_s, char, dk_strncat, dk_strlen )
NT_SAFE_NCOPY( wcsncpy_s, WCHAR, dk_wcsncat, dk_wcslen )

static int NTAPI dk_memcmp( const void* a, const void* b, SIZE_T n )
{
    const BYTE *x = ( const BYTE* )a, *y = ( const BYTE* )b;
    for( ; n ; n--, x++, y++ ) if( *x != *y ) return *x - *y;
    return 0;
}
static PVOID NTAPI dk_memchr( const void* s, int c, SIZE_T n )
{
    for( const BYTE* p = ( const BYTE* )s ; n ; n--, p++ ) if( *p == ( BYTE )c ) return ( PVOID )p;
    return NULL;
}
static int NTAPI dk_memcpy_s( void* d, SIZE_T size, const void* s, SIZE_T n ) { if( n > size ) return 34; dk_memcpy( d, s, n ); return 0; }
static SIZE_T NTAPI dk_RtlCompareMemory( const void* a, const void* b, SIZE_T n )
{
    SIZE_T i = 0;
    while( i < n && ( ( const BYTE* )a )[ i ] == ( ( const BYTE* )b )[ i ] ) i++;
    return i;
}
static void NTAPI dk_RtlCopyMemory( void* d, const void* s, SIZE_T n ) { dk_memcpy( d, s, n ); }
static void NTAPI dk_RtlZeroMemory( void* d, SIZE_T n ) { dk_memset( d, 0, n ); }
static void NTAPI dk_RtlFillMemory( void* d, SIZE_T n, int v ) { dk_memset( d, v, n ); }

static int NTAPI dk_toupper( int c ) { return NT_UPPER( c ); }
static int NTAPI dk_tolower( int c ) { return NT_LOWER( c ); }
static int NTAPI dk_isdigit( int c ) { return c >= '0' && c <= '9'; }
static int NTAPI dk_isspace( int c ) { return c == ' ' || ( c >= 9 && c <= 13 ); }
static int NTAPI dk_isxdigit( int c ) { return dk_isdigit( c ) || ( NT_LOWER( c ) >= 'a' && NT_LOWER( c ) <= 'f' ); }
static int NTAPI dk_isprint( int c ) { return c >= 32 && c < 127; }
static WCHAR NTAPI dk_towupper( WCHAR c ) { return ( WCHAR )NT_UPPER( c ); }
static WCHAR NTAPI dk_towlower( WCHAR c ) { return ( WCHAR )NT_LOWER( c ); }

static ULONG NTAPI dk_strtoul( const char* s, char** end, int base )
{
    ULONG v = 0;
    BOOL negative = FALSE;
    while( dk_isspace( ( BYTE )*s ) ) s++;
    if( *s == '-' || *s == '+' ) negative = ( *s++ == '-' ) ? TRUE : FALSE;
    if( ( base == 0 || base == 16 ) && s[ 0 ] == '0' && NT_LOWER( s[ 1 ] ) == 'x' ) { s += 2; base = 16; }
    if( base == 0 ) base = ( *s == '0' ) ? 8 : 10;
    for( ; ; s++ )
    {
        int c = NT_LOWER( *s ), digit = dk_isdigit( c ) ? c - '0' : c >= 'a' && c <= 'z' ? c - 'a' + 10 : 99;
        if( digit >= base ) break;
        v = v * ( ULONG )base + ( ULONG )digit;
    }
    if( end ) *end = ( char* )s;
    return negative ? 0u - v : v;
}
static int NTAPI dk_atoi( const char* s ) { return ( int )dk_strtoul( s, NULL, 10 ); }

/* Windows의 서식 (%wZ, %ws, %S, %I64x...). 넓은 문자열과 좁은 문자열이 함께 쓴다. 필요한 길이를 돌려준다 */
typedef struct { void* out; SIZE_T capacity, length; BOOL wide; } NT_OUTPUT;

static void nt_put( NT_OUTPUT* o, WCHAR c )
{
    if( o->length < o->capacity )
    {
        if( o->wide ) ( ( WCHAR* )o->out )[ o->length ] = c;
        else          ( ( char* )o->out )[ o->length ] = ( char )c;
    }
    o->length++;
}

static WCHAR nt_get( const void* format, BOOL wide, SIZE_T i ) { return wide ? ( ( const WCHAR* )format )[ i ] : ( ( const BYTE* )format )[ i ]; }

static void nt_format( NT_OUTPUT* o, const void* format, NT_ARGS ap )
{
    BOOL wide = o->wide;
    for( SIZE_T i = 0 ; nt_get( format, wide, i ) ; i++ )
    {
        WCHAR c = nt_get( format, wide, i );
        if( c != '%' ) { nt_put( o, c ); continue; }
        BOOL left = FALSE, zero = FALSE, plus = FALSE, space = FALSE, alternate = FALSE, big = FALSE, isWide = FALSE, isNarrow = FALSE;
        int width = 0, precision = -1;
        for( i++ ; ; i++ )
        {
            c = nt_get( format, wide, i );
            if( c == '-' ) left = TRUE; else if( c == '0' ) zero = TRUE; else if( c == '+' ) plus = TRUE;
            else if( c == ' ' ) space = TRUE; else if( c == '#' ) alternate = TRUE; else break;
        }
        if( c == '*' )
        {
            width = __builtin_va_arg( ap, int );
            if( width < 0 ) { left = TRUE; width = -width; }
            c = nt_get( format, wide, ++i );
        }
        else for( ; c >= '0' && c <= '9' ; c = nt_get( format, wide, ++i ) ) width = width * 10 + c - '0';
        if( c == '.' )
        {
            precision = 0;
            c = nt_get( format, wide, ++i );
            if( c == '*' ) { precision = __builtin_va_arg( ap, int ); c = nt_get( format, wide, ++i ); }
            else for( ; c >= '0' && c <= '9' ; c = nt_get( format, wide, ++i ) ) precision = precision * 10 + c - '0';
        }
        for( ; ; c = nt_get( format, wide, ++i ) )
        {
            if( c == 'l' || c == 'w' ) { if( nt_get( format, wide, i + 1 ) == 'l' ) { big = TRUE; i++; } isWide = TRUE; }
            else if( c == 'h' ) isNarrow = TRUE;
            else if( c == 'z' || c == 'j' || c == 't' ) big = TRUE;
            else if( c == 'I' )
            {
                WCHAR a = nt_get( format, wide, i + 1 ), b = nt_get( format, wide, i + 2 );
                if( a == '3' && b == '2' ) i += 2;
                else { big = TRUE; if( a == '6' && b == '4' ) i += 2; }
            }
            else break;
        }
        if( !c ) break;

        char number[ 72 ], sign = 0;
        const void* text = number;
        BOOL textWide = FALSE;
        SIZE_T length = 0;
        switch( c )
        {
        case 'c': case 'C':
            number[ 0 ] = ( char )__builtin_va_arg( ap, int );
            length = 1;
            zero = FALSE;
            break;
        case 's': case 'S':
            textWide = isWide ? TRUE : isNarrow ? FALSE : ( c == 's' ) ? wide : !wide;
            text = __builtin_va_arg( ap, const void* );
            if( !text ) { text = "(null)"; textWide = FALSE; }
            while( ( precision < 0 || length < ( SIZE_T )precision ) && nt_get( text, textWide, length ) ) length++;
            zero = FALSE;
            break;
        case 'Z':
        {
            const UNICODE_STRING* s = __builtin_va_arg( ap, const UNICODE_STRING* );
            textWide = isWide;
            text = ( s && s->Buffer ) ? ( const void* )s->Buffer : "(null)";
            if( !s || !s->Buffer ) { textWide = FALSE; length = 6; }
            else length = isWide ? s->Length / 2 : s->Length;
            zero = FALSE;
            break;
        }
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'p':
        {
            QWORD v;
            int base = ( c == 'x' || c == 'X' || c == 'p' ) ? 16 : c == 'o' ? 8 : 10, n = 0;
            const char* digits = ( c == 'x' ) ? "0123456789abcdef" : "0123456789ABCDEF";
            if( c == 'p' ) { big = TRUE; precision = 16; }
            if( c == 'd' || c == 'i' )
            {
                LONGLONG s = big ? __builtin_va_arg( ap, LONGLONG ) : ( LONGLONG )__builtin_va_arg( ap, int );
                sign = s < 0 ? '-' : plus ? '+' : space ? ' ' : 0;
                v = s < 0 ? 0 - ( QWORD )s : ( QWORD )s;
            }
            else v = big ? __builtin_va_arg( ap, QWORD ) : ( QWORD )__builtin_va_arg( ap, unsigned int );
            BOOL prefix = ( alternate && v && base == 16 ) ? TRUE : FALSE;
            char reversed[ 72 ];
            for( ; v || n == 0 ; v /= ( QWORD )base ) reversed[ n++ ] = digits[ v % ( QWORD )base ];
            while( n < precision && n < 60 ) reversed[ n++ ] = '0';
            if( zero && !left && precision < 0 ) while( n < width - ( sign ? 1 : 0 ) - ( prefix ? 2 : 0 ) && n < 60 ) reversed[ n++ ] = '0';
            if( prefix ) { reversed[ n++ ] = 'x'; reversed[ n++ ] = '0'; }
            if( sign ) reversed[ n++ ] = sign;
            while( n ) number[ length++ ] = reversed[ --n ];
            zero = FALSE;
            break;
        }
        default:
            number[ 0 ] = ( char )c;                    // %%
            length = 1;
        }
        int pad = width - ( int )length;
        if( !left ) while( pad-- > 0 ) nt_put( o, zero ? '0' : ' ' );
        for( SIZE_T k = 0 ; k < length ; k++ ) nt_put( o, nt_get( text, textWide, k ) );
        if( left ) while( pad-- > 0 ) nt_put( o, ' ' );
    }
}

static int nt_vprint( void* out, SIZE_T count, BOOL wide, const void* format, NT_ARGS ap )
{
    NT_OUTPUT o = { out, count, 0, wide };
    nt_format( &o, format, ap );
    SIZE_T length = o.length;
    if( length < count ) { nt_put( &o, 0 ); return ( int )length; }
    return length == count ? ( int )length : -1;        // 잘렸다: 끝 표시가 없다
}

static int nt_vprint_s( void* out, SIZE_T size, BOOL wide, const void* format, NT_ARGS ap )
{
    int n = size ? nt_vprint( out, size, wide, format, ap ) : -1;
    if( size && ( n < 0 || ( SIZE_T )n >= size ) )
    {
        if( wide ) ( ( WCHAR* )out )[ size - 1 ] = 0; else ( ( char* )out )[ size - 1 ] = 0;
        n = -1;
    }
    return n;
}

#define NT_PRINT( name, T, wide, params, call ) \
static int NTAPI dk_##name params { NT_ARGS ap; __builtin_ms_va_start( ap, format ); int n = call; __builtin_ms_va_end( ap ); return n; }
static int NTAPI dk__vsnprintf( char* out, SIZE_T count, const char* format, NT_ARGS ap ) { return nt_vprint( out, count, FALSE, format, ap ); }
static int NTAPI dk__vsnwprintf( WCHAR* out, SIZE_T count, const WCHAR* format, NT_ARGS ap ) { return nt_vprint( out, count, TRUE, format, ap ); }
static int NTAPI dk_vsprintf( char* out, const char* format, NT_ARGS ap ) { return nt_vprint( out, 0x7FFFFFFF, FALSE, format, ap ); }
static int NTAPI dk_vsprintf_s( char* out, SIZE_T size, const char* format, NT_ARGS ap ) { return nt_vprint_s( out, size, FALSE, format, ap ); }
static int NTAPI dk_vswprintf_s( WCHAR* out, SIZE_T size, const WCHAR* format, NT_ARGS ap ) { return nt_vprint_s( out, size, TRUE, format, ap ); }
static int NTAPI dk__vsnprintf_s( char* out, SIZE_T size, SIZE_T count, const char* format, NT_ARGS ap ) { return nt_vprint_s( out, count < size ? count + 1 : size, FALSE, format, ap ); }
static int NTAPI dk__vsnwprintf_s( WCHAR* out, SIZE_T size, SIZE_T count, const WCHAR* format, NT_ARGS ap ) { return nt_vprint_s( out, count < size ? count + 1 : size, TRUE, format, ap ); }
NT_PRINT( sprintf, char, FALSE, ( char* out, const char* format, ... ), nt_vprint( out, 0x7FFFFFFF, FALSE, format, ap ) )
NT_PRINT( _snprintf, char, FALSE, ( char* out, SIZE_T count, const char* format, ... ), nt_vprint( out, count, FALSE, format, ap ) )
NT_PRINT( sprintf_s, char, FALSE, ( char* out, SIZE_T size, const char* format, ... ), nt_vprint_s( out, size, FALSE, format, ap ) )
NT_PRINT( _snprintf_s, char, FALSE, ( char* out, SIZE_T size, SIZE_T count, const char* format, ... ), nt_vprint_s( out, count < size ? count + 1 : size, FALSE, format, ap ) )
NT_PRINT( swprintf, WCHAR, TRUE, ( WCHAR* out, const WCHAR* format, ... ), nt_vprint( out, 0x3FFFFFFF, TRUE, format, ap ) )
NT_PRINT( _snwprintf, WCHAR, TRUE, ( WCHAR* out, SIZE_T count, const WCHAR* format, ... ), nt_vprint( out, count, TRUE, format, ap ) )
NT_PRINT( swprintf_s, WCHAR, TRUE, ( WCHAR* out, SIZE_T size, const WCHAR* format, ... ), nt_vprint_s( out, size, TRUE, format, ap ) )

static ULONG nt_debug_print( QWORD caller, const char* format, NT_ARGS ap )
{
    char text[ 256 ];
    DRIVER_IMAGE* image = dk_image_from_address( caller );
    nt_vprint_s( text, sizeof( text ), FALSE, format, ap );
    int n = ( int )strlen( text );
    while( n > 0 && ( text[ n - 1 ] == '\n' || text[ n - 1 ] == '\r' ) ) text[ --n ] = '\0';
    DebugLog_Write( "DRIVER", "%s: %s", image ? image->name : "?", text );
    return 0;
}
static ULONG NTAPI dk_DbgPrint( const char* format, ... )
{
    NT_ARGS ap;
    __builtin_ms_va_start( ap, format );
    ULONG result = nt_debug_print( ( QWORD )__builtin_return_address( 0 ), format, ap );
    __builtin_ms_va_end( ap );
    return result;
}
static ULONG NTAPI dk_DbgPrintEx( ULONG component, ULONG level, const char* format, ... )
{
    NT_ARGS ap;
    ( void )component;
    if( ( level & 31 ) > 1 && level < 32 ) return 0;    // 오류와 경고만 남긴다
    __builtin_ms_va_start( ap, format );
    ULONG result = nt_debug_print( ( QWORD )__builtin_return_address( 0 ), format, ap );
    __builtin_ms_va_end( ap );
    return result;
}
static ULONG NTAPI dk_vDbgPrintEx( ULONG component, ULONG level, const char* format, NT_ARGS ap )
{
    ( void )component;
    return ( ( level & 31 ) > 1 && level < 32 ) ? 0 : nt_debug_print( ( QWORD )__builtin_return_address( 0 ), format, ap );
}

static NTSTATUS NTAPI dk_RtlInitUnicodeStringEx( UNICODE_STRING* s, const WCHAR* text ) { dk_RtlInitUnicodeString( s, text ); return STATUS_SUCCESS; }
static void NTAPI dk_RtlInitAnsiString( ANSI_STRING* s, const char* text )
{
    s->Length = ( USHORT )( text ? dk_strlen( text ) : 0 );
    s->MaximumLength = ( USHORT )( text ? s->Length + 1 : 0 );
    s->Buffer = ( char* )text;
}
static void NTAPI dk_RtlCopyUnicodeString( UNICODE_STRING* d, const UNICODE_STRING* s )
{
    d->Length = s ? MIN( s->Length, d->MaximumLength ) : 0;
    if( s ) dk_memcpy( d->Buffer, s->Buffer, d->Length );
    if( d->Length + 2 <= d->MaximumLength ) d->Buffer[ d->Length / 2 ] = 0;
}
static NTSTATUS nt_append( UNICODE_STRING* d, const WCHAR* text, SIZE_T bytes )
{
    if( d->Length + bytes > d->MaximumLength ) return STATUS_BUFFER_TOO_SMALL;
    dk_memcpy( ( BYTE* )d->Buffer + d->Length, text, bytes );
    d->Length = ( USHORT )( d->Length + bytes );
    if( d->Length + 2 <= d->MaximumLength ) d->Buffer[ d->Length / 2 ] = 0;
    return STATUS_SUCCESS;
}
static NTSTATUS NTAPI dk_RtlAppendUnicodeToString( UNICODE_STRING* d, const WCHAR* text ) { return text ? nt_append( d, text, dk_wcslen( text ) * 2 ) : STATUS_SUCCESS; }
static NTSTATUS NTAPI dk_RtlAppendUnicodeStringToString( UNICODE_STRING* d, const UNICODE_STRING* s ) { return nt_append( d, s->Buffer, s->Length ); }
static LONG NTAPI dk_RtlCompareUnicodeString( const UNICODE_STRING* a, const UNICODE_STRING* b, BOOLEAN ignoreCase )
{
    for( int i = 0 ; i < MIN( a->Length, b->Length ) / 2 ; i++ )
    {
        int x = a->Buffer[ i ], y = b->Buffer[ i ];
        if( ignoreCase ) { x = NT_UPPER( x ); y = NT_UPPER( y ); }
        if( x != y ) return x - y;
    }
    return ( LONG )a->Length - b->Length;
}
static BOOLEAN NTAPI dk_RtlEqualUnicodeString( const UNICODE_STRING* a, const UNICODE_STRING* b, BOOLEAN ignoreCase ) { return dk_RtlCompareUnicodeString( a, b, ignoreCase ) == 0; }
static BOOLEAN NTAPI dk_RtlEqualString( const ANSI_STRING* a, const ANSI_STRING* b, BOOLEAN ignoreCase )
{
    return a->Length == b->Length && ( ignoreCase ? dk__strnicmp( a->Buffer, b->Buffer, a->Length ) : dk_memcmp( a->Buffer, b->Buffer, a->Length ) ) == 0;
}
static WCHAR NTAPI dk_RtlUpcaseUnicodeChar( WCHAR c ) { return ( WCHAR )NT_UPPER( c ); }
static void NTAPI dk_RtlFreeUnicodeString( UNICODE_STRING* s ) { if( s->Buffer ) FreeMemory( s->Buffer ); MemSet( s, 0, sizeof( *s ) ); }
static NTSTATUS NTAPI dk_RtlUpcaseUnicodeString( UNICODE_STRING* d, const UNICODE_STRING* s, BOOLEAN allocate )
{
    if( allocate )
    {
        d->MaximumLength = s->Length;
        d->Buffer = ( WCHAR* )AllocateMemory( s->Length + 2 );
        if( !d->Buffer ) return STATUS_INSUFFICIENT_RESOURCES;
    }
    if( s->Length > d->MaximumLength ) return STATUS_BUFFER_OVERFLOW;
    for( int i = 0 ; i < s->Length / 2 ; i++ ) d->Buffer[ i ] = ( WCHAR )NT_UPPER( s->Buffer[ i ] );
    d->Length = s->Length;
    return STATUS_SUCCESS;
}
static NTSTATUS NTAPI dk_RtlUnicodeStringToAnsiString( ANSI_STRING* d, const UNICODE_STRING* s, BOOLEAN allocate )
{
    int n = s->Length / 2;
    if( allocate )
    {
        d->MaximumLength = ( USHORT )( n + 1 );
        d->Buffer = ( char* )AllocateMemory( n + 1 );
        if( !d->Buffer ) return STATUS_INSUFFICIENT_RESOURCES;
    }
    NTSTATUS status = STATUS_SUCCESS;
    if( n + 1 > d->MaximumLength ) { n = d->MaximumLength - 1; status = STATUS_BUFFER_OVERFLOW; }
    if( n < 0 ) return STATUS_BUFFER_OVERFLOW;
    for( int i = 0 ; i < n ; i++ ) d->Buffer[ i ] = s->Buffer[ i ] < 256 ? ( char )s->Buffer[ i ] : '?';
    d->Buffer[ n ] = '\0';
    d->Length = ( USHORT )n;
    return status;
}
static NTSTATUS NTAPI dk_RtlAnsiStringToUnicodeString( UNICODE_STRING* d, const ANSI_STRING* s, BOOLEAN allocate )
{
    if( allocate )
    {
        d->MaximumLength = ( USHORT )( s->Length * 2 + 2 );
        d->Buffer = ( WCHAR* )AllocateMemory( d->MaximumLength );
        if( !d->Buffer ) return STATUS_INSUFFICIENT_RESOURCES;
    }
    if( s->Length * 2 + 2 > d->MaximumLength ) return STATUS_BUFFER_OVERFLOW;
    for( int i = 0 ; i < s->Length ; i++ ) d->Buffer[ i ] = ( BYTE )s->Buffer[ i ];
    d->Buffer[ s->Length ] = 0;
    d->Length = ( USHORT )( s->Length * 2 );
    return STATUS_SUCCESS;
}
static ULONG NTAPI dk_RtlxUnicodeStringToAnsiSize( const UNICODE_STRING* s ) { return s->Length / 2 + 1; }
static ULONG NTAPI dk_RtlxAnsiStringToUnicodeSize( const ANSI_STRING* s ) { return ( ULONG )s->Length * 2 + 2; }
static NTSTATUS NTAPI dk_RtlIntegerToUnicodeString( ULONG value, ULONG base, UNICODE_STRING* d )
{
    WCHAR reversed[ 33 ], text[ 33 ];
    int n = 0, k = 0;
    if( base == 0 ) base = 10;
    if( base != 2 && base != 8 && base != 10 && base != 16 ) return STATUS_INVALID_PARAMETER;
    for( ; value || n == 0 ; value /= base ) reversed[ n++ ] = ( WCHAR )"0123456789ABCDEF"[ value % base ];
    while( n ) text[ k++ ] = reversed[ --n ];
    if( k * 2 > d->MaximumLength ) return STATUS_BUFFER_OVERFLOW;
    d->Length = 0;
    return nt_append( d, text, ( SIZE_T )k * 2 );
}
static NTSTATUS NTAPI dk_RtlUnicodeStringToInteger( const UNICODE_STRING* s, ULONG base, ULONG* value )
{
    char text[ 40 ];
    int n = MIN( s->Length / 2, 39 );
    for( int i = 0 ; i < n ; i++ ) text[ i ] = ( char )s->Buffer[ i ];
    text[ n ] = '\0';
    *value = dk_strtoul( text, NULL, ( int )base );
    return STATUS_SUCCESS;
}

/* ---------------------------------------------------------------------------
 * 설정과 레지스트리. 장치의 키는 INF의 AddReg로 만들고, 쓰는 값은 저장하지 않는다
 * ------------------------------------------------------------------------- */
static const char* gs_keys[ NT_MAX_KEYS ];

const char* dk_find_param( const char* params, const char* name, char* type )
{
    for( const char* p = params ; p && *p ; )
    {
        const char* kind = p + strlen( p ) + 1;
        const char* value = kind + strlen( kind ) + 1;
        if( Inf_CompareText( p, name ) == 0 )
        {
            if( type ) *type = *kind;
            return value;
        }
        p = value + strlen( value ) + 1;
    }
    return NULL;
}

static BOOL nt_is_key( HANDLE handle ) { return ( const char** )handle >= gs_keys && ( const char** )handle < gs_keys + NT_MAX_KEYS; }

static NTSTATUS NTAPI dk_IoOpenDeviceRegistryKey( DEVICE_OBJECT* pdo, ULONG type, ULONG access, HANDLE* handle )
{
    const char* params = DriverManager_GetParams( pdo );
    ( void )type; ( void )access;
    for( int i = 0 ; params && i < NT_MAX_KEYS ; i++ )
        if( __sync_bool_compare_and_swap( &gs_keys[ i ], NULL, params ) ) { *handle = &gs_keys[ i ]; return STATUS_SUCCESS; }
    return STATUS_OBJECT_NAME_NOT_FOUND;
}
static NTSTATUS NTAPI dk_ZwOpenKey( HANDLE* handle, ULONG access, PVOID attributes ) { ( void )access; ( void )attributes; *handle = NULL; return STATUS_OBJECT_NAME_NOT_FOUND; }
static NTSTATUS NTAPI dk_ZwCreateKey( HANDLE* handle, ULONG access, PVOID attributes, ULONG index, PVOID cls, ULONG options, ULONG* disposition )
{
    ( void )index; ( void )cls; ( void )options; ( void )disposition;
    return dk_ZwOpenKey( handle, access, attributes );
}
static NTSTATUS NTAPI dk_ZwCreateFile( HANDLE* handle, ULONG access, PVOID attributes, IO_STATUS_BLOCK* io, PVOID size, ULONG flags, ULONG share,
                                       ULONG disposition, ULONG options, PVOID ea, ULONG eaLength )
{
    ( void )io; ( void )size; ( void )flags; ( void )share; ( void )disposition; ( void )options; ( void )ea; ( void )eaLength;
    return dk_ZwOpenKey( handle, access, attributes );
}
static NTSTATUS NTAPI dk_ZwClose( HANDLE handle )
{
    if( dk_is_thread( handle ) ) dk_thread_reference( handle, -1 );
    else if( nt_is_key( handle ) ) __atomic_store_n( ( const char** )handle, NULL, __ATOMIC_RELEASE );
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI dk_ZwQueryValueKey( HANDLE handle, const UNICODE_STRING* name, ULONG cls, PVOID buffer, ULONG length, ULONG* needed )
{
    char text[ 96 ], type = 's';
    BYTE data[ 520 ];
    ULONG size = 0, regType = 1, *out = ( ULONG* )buffer;
    int n = MIN( name->Length / 2, 95 );
    if( !nt_is_key( handle ) || !*( const char** )handle ) return STATUS_INVALID_PARAMETER;
    for( int i = 0 ; i < n ; i++ ) text[ i ] = ( char )name->Buffer[ i ];
    text[ n ] = '\0';
    const char* value = dk_find_param( *( const char** )handle, text, &type );
    if( !value ) return STATUS_OBJECT_NAME_NOT_FOUND;
    if( type == 'd' )
    {
        *( ULONG* )data = dk_strtoul( value, NULL, 0 );
        size = regType = 4;
    }
    else
        do { ( ( WCHAR* )data )[ size / 2 ] = ( BYTE )value[ size / 2 ]; size += 2; } while( value[ size / 2 - 1 ] && size < sizeof( data ) );
    ULONG header = cls == 1 ? ( 20 + name->Length + 7 ) & ~7U : cls == 2 ? 12 : 0;
    if( !header ) return STATUS_NOT_SUPPORTED;
    if( needed ) *needed = header + size;
    if( length < header ) return STATUS_BUFFER_TOO_SMALL;
    out[ 0 ] = 0;
    out[ 1 ] = regType;
    if( cls == 1 )
    {
        out[ 2 ] = header;
        out[ 3 ] = size;
        out[ 4 ] = name->Length;
        dk_memcpy( out + 5, name->Buffer, name->Length );
    }
    else out[ 2 ] = size;
    dk_memcpy( ( BYTE* )buffer + header, data, MIN( size, length - header ) );
    return length < header + size ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}
static NTSTATUS NTAPI dk_ZwSetValueKey( HANDLE handle, PVOID name, ULONG index, ULONG type, PVOID data, ULONG size )
{
    ( void )handle; ( void )name; ( void )index; ( void )type; ( void )data; ( void )size;
    return STATUS_SUCCESS;
}
static NTSTATUS NTAPI dk_RtlQueryRegistryValues( ULONG relative, const WCHAR* path, PVOID table, PVOID context, PVOID environment )
{
    ( void )relative; ( void )path; ( void )table; ( void )context; ( void )environment;
    return STATUS_OBJECT_NAME_NOT_FOUND;                // 드라이버는 자기 기본값을 쓴다
}
static NTSTATUS NTAPI dk_RtlWriteRegistryValue( ULONG relative, const WCHAR* path, const WCHAR* name, ULONG type, PVOID data, ULONG size )
{
    ( void )relative; ( void )path; ( void )name; ( void )type; ( void )data; ( void )size;
    return STATUS_SUCCESS;
}

/* ---------------------------------------------------------------------------
 * 객체, IRP, 장치
 * ------------------------------------------------------------------------- */
static NTSTATUS NTAPI dk_ObReferenceObjectByHandle( HANDLE handle, ULONG access, PVOID type, CHAR mode, PVOID* object, PVOID info )
{
    ( void )access; ( void )type; ( void )mode; ( void )info;
    if( !dk_is_thread( handle ) ) return STATUS_INVALID_PARAMETER;
    dk_thread_reference( handle, 1 );
    *object = handle;
    return STATUS_SUCCESS;
}
static LONGLONG NTAPI dk_ObfReferenceObject( PVOID object ) { if( dk_is_thread( object ) ) dk_thread_reference( object, 1 ); return 1; }
static LONGLONG NTAPI dk_ObfDereferenceObject( PVOID object ) { if( dk_is_thread( object ) ) dk_thread_reference( object, -1 ); return 0; }

static void NTAPI dk_IoInitializeIrp( IRP* irp, USHORT size, CHAR stackCount )
{
    MemSet( irp, 0, size );
    irp->Type = 6;
    irp->Size = size;
    irp->StackCount = stackCount;
    irp->CurrentLocation = ( CHAR )( stackCount + 1 );
    irp->CurrentStackLocation = DK_FIRST_STACK( irp ) + stackCount;
}
static IRP* NTAPI dk_IoAllocateIrp( CHAR stackCount, BOOLEAN quota )
{
    USHORT size = ( USHORT )( sizeof( IRP ) + stackCount * sizeof( IO_STACK_LOCATION ) );
    IRP* irp = ( IRP* )AllocateMemory( size );
    ( void )quota;
    if( irp ) dk_IoInitializeIrp( irp, size, stackCount );
    return irp;
}
static void NTAPI dk_IoFreeIrp( IRP* irp ) { if( irp ) FreeMemory( irp ); }
static void NTAPI dk_IoReuseIrp( IRP* irp, NTSTATUS status )
{
    dk_IoInitializeIrp( irp, irp->Size, irp->StackCount );
    irp->IoStatus.u.Status = status;
}
static BOOLEAN NTAPI dk_IoCancelIrp( IRP* irp ) { irp->Cancel = TRUE; return FALSE; }

static IRP* nt_build_irp( DEVICE_OBJECT* device, UCHAR major, KEVENT* event, IO_STATUS_BLOCK* io )
{
    IRP* irp = dk_IoAllocateIrp( device->StackSize, FALSE );
    if( !irp ) return NULL;
    irp->AllocationFlags = NT_IRP_BUILT;
    irp->UserEvent = event;
    irp->UserIosb = io;
    irp->IoStatus.u.Status = STATUS_NOT_SUPPORTED;
    IoGetNextIrpStackLocation( irp )->MajorFunction = major;
    return irp;
}
static IRP* NTAPI dk_IoBuildSynchronousFsdRequest( ULONG major, DEVICE_OBJECT* device, PVOID buffer, ULONG length, LARGE_INTEGER* offset,
                                                   KEVENT* event, IO_STATUS_BLOCK* io )
{
    ( void )length; ( void )offset;
    IRP* irp = nt_build_irp( device, ( UCHAR )major, event, io );
    if( irp ) irp->UserBuffer = irp->SystemBuffer = buffer;
    return irp;
}
static IRP* NTAPI dk_IoBuildDeviceIoControlRequest( ULONG code, DEVICE_OBJECT* device, PVOID input, ULONG inputLength, PVOID output, ULONG outputLength,
                                                    BOOLEAN internal, KEVENT* event, IO_STATUS_BLOCK* io )
{
    IRP* irp = nt_build_irp( device, internal ? IRP_MJ_INTERNAL_DEVICE_CONTROL : IRP_MJ_DEVICE_CONTROL, event, io );
    if( !irp ) return NULL;
    IO_STACK_LOCATION* s = IoGetNextIrpStackLocation( irp );
    s->Parameters.DeviceIoControl.IoControlCode = code;
    s->Parameters.DeviceIoControl.InputBufferLength = inputLength;
    s->Parameters.DeviceIoControl.OutputBufferLength = outputLength;
    s->Parameters.DeviceIoControl.Type3InputBuffer = input;
    irp->SystemBuffer = input;
    irp->UserBuffer = output;
    return irp;
}

static DEVICE_OBJECT* NTAPI dk_IoGetAttachedDeviceReference( DEVICE_OBJECT* device )
{
    while( device->AttachedDevice ) device = device->AttachedDevice;
    return device;
}
static NTSTATUS NTAPI dk_IoAttachDeviceToDeviceStackSafe( DEVICE_OBJECT* source, DEVICE_OBJECT* target, DEVICE_OBJECT** lower )
{
    *lower = dk_IoAttachDeviceToDeviceStack( source, target );
    return *lower ? STATUS_SUCCESS : STATUS_NO_SUCH_DEVICE;
}
static NTSTATUS NTAPI dk_IoCreateDeviceSecure( DRIVER_OBJECT* driver, ULONG extension, UNICODE_STRING* name, ULONG type, ULONG characteristics,
                                               BOOLEAN exclusive, PVOID sddl, PVOID guid, DEVICE_OBJECT** device )
{
    ( void )sddl; ( void )guid;
    return dk_IoCreateDevice( driver, extension, name, type, characteristics, exclusive, device );
}
static NTSTATUS NTAPI nt_success( void ) { return STATUS_SUCCESS; }
static NTSTATUS NTAPI nt_not_supported( void ) { return STATUS_NOT_SUPPORTED; }
static PVOID    NTAPI nt_null( void ) { return NULL; }
static ULONG    NTAPI nt_one( void ) { return 1; }

static NTSTATUS NTAPI dk_IoRegisterDeviceInterface( DEVICE_OBJECT* pdo, PVOID guid, PVOID reference, UNICODE_STRING* link )
{
    static const char name[] = "\\??\\JGOS#Device";
    ( void )pdo; ( void )guid; ( void )reference;
    link->Buffer = ( WCHAR* )AllocateMemory( sizeof( name ) * 2 );
    if( !link->Buffer ) return STATUS_INSUFFICIENT_RESOURCES;
    for( unsigned i = 0 ; i < sizeof( name ) ; i++ ) link->Buffer[ i ] = ( BYTE )name[ i ];
    link->Length = ( USHORT )( ( sizeof( name ) - 1 ) * 2 );
    link->MaximumLength = ( USHORT )( sizeof( name ) * 2 );
    return STATUS_SUCCESS;
}

typedef struct
{
    ULONG            Version;
    DEVICE_OBJECT*   Pdo;
    PVOID*           InterruptObject;
    PKSERVICE_ROUTINE ServiceRoutine;                   // 메시지 방식이면 메시지 처리 함수
    PVOID            ServiceContext;
    KSPIN_LOCK*      SpinLock;
    KIRQL            SynchronizeIrql;
    BOOLEAN          FloatingSave, ShareVector;
    union { ULONG Vector; PKSERVICE_ROUTINE FallBackRoutine; } u;
} NT_CONNECT;
DK_CHECK( connect, DK_OFFSET( NT_CONNECT, SynchronizeIrql ) == 48 && DK_OFFSET( NT_CONNECT, u ) == 56 );

/* 메시지 방식(MSI)은 쓰지 않고, 드라이버가 준비한 선 방식 처리 함수로 돌린다 */
static NTSTATUS NTAPI dk_IoConnectInterruptEx( NT_CONNECT* c )
{
    const pciDev_t* pci = DriverManager_GetPci( c->Pdo );
    PKSERVICE_ROUTINE routine = c->ServiceRoutine;
    ULONG vector = ( c->Version == 1 ) ? *( ULONG* )( ( BYTE* )c + 52 ) : pci ? pci->irq : 0xFF;
    if( c->Version == 3 ) routine = c->u.FallBackRoutine;
    else if( c->Version != 1 && c->Version != 2 ) { c->Version = 3; return STATUS_NOT_SUPPORTED; }
    if( !routine ) return STATUS_NOT_SUPPORTED;
    NTSTATUS status = dk_IoConnectInterrupt( c->InterruptObject, routine, c->ServiceContext, NULL, vector, 5, 5, 0, TRUE, 1, FALSE );
    if( NT_SUCCESS( status ) && c->Version == 3 ) c->Version = 2;
    return status;
}
typedef struct { ULONG Version; PVOID Interrupt; } NT_DISCONNECT;
static void NTAPI dk_IoDisconnectInterruptEx( const NT_DISCONNECT* c ) { dk_IoDisconnectInterrupt( c->Interrupt ); }

static NTSTATUS NTAPI dk_IoGetDeviceObjectPointer( PVOID name, ULONG access, PVOID* file, PVOID* device )
{
    ( void )name; ( void )access;
    *file = *device = NULL;
    return STATUS_OBJECT_NAME_NOT_FOUND;
}

/* ---------------------------------------------------------------------------
 * 버전, 프로세서, 그 밖
 * ------------------------------------------------------------------------- */
static NTSTATUS NTAPI dk_RtlGetVersion( ULONG* info )
{
    ULONG size = info[ 0 ];
    info[ 1 ] = NT_MAJOR;
    info[ 2 ] = NT_MINOR;
    info[ 3 ] = NT_BUILD;
    info[ 4 ] = 2;
    if( size >= 276 ) MemSet( info + 5, 0, ( int )( MIN( size, 284 ) - 20 ) );
    if( size >= 284 ) ( ( BYTE* )info )[ 282 ] = 1;
    return STATUS_SUCCESS;
}
static NTSTATUS NTAPI dk_RtlVerifyVersionInfo( const ULONG* info, ULONG mask, ULONGLONG condition )
{
    static const ULONG current[] = { NT_MAJOR, NT_MINOR, NT_BUILD };
    static const ULONG bit[] = { 2, 1, 4 };
    ( void )condition;                                  // 드라이버는 "이 버전 이상"만 묻는다
    for( int i = 0 ; i < 3 ; i++ )
        if( ( mask & bit[ i ] ) && info[ 1 + i ] != current[ i ] )
            return info[ 1 + i ] < current[ i ] ? STATUS_SUCCESS : STATUS_REVISION_MISMATCH;
    return STATUS_SUCCESS;
}
static ULONGLONG NTAPI dk_VerSetConditionMask( ULONGLONG mask, ULONG type, UCHAR condition ) { ( void )type; ( void )condition; return mask | 1ULL << 63; }
static BOOLEAN NTAPI dk_PsGetVersion( ULONG* major, ULONG* minor, ULONG* build, PVOID csd )
{
    ( void )csd;
    if( major ) *major = NT_MAJOR;
    if( minor ) *minor = NT_MINOR;
    if( build ) *build = NT_BUILD;
    return TRUE;
}
static BOOLEAN NTAPI dk_RtlIsNtDdiVersionAvailable( ULONG version ) { return version <= 0x0A000002; }
static BOOLEAN NTAPI dk_IoIsWdmVersionAvailable( UCHAR major, UCHAR minor ) { ( void )minor; return major == 1 || major == 6; }

static ULONGLONG NTAPI dk_KeQueryActiveProcessors( void ) { return 1; }
static ULONG NTAPI dk_KeQueryActiveProcessorCount( KAFFINITY* active ) { if( active ) *active = 1; return 1; }
static ULONG NTAPI dk_KeGetCurrentProcessorNumberEx( ULONG* number ) { if( number ) *number = 0; return 0; }
static NTSTATUS NTAPI dk_KeGetProcessorNumberFromIndex( ULONG index, ULONG* number )
{
    *number = 0;
    return index == 0 ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}
static void NTAPI dk_KeQueryNodeActiveAffinity( USHORT node, ULONGLONG* affinity, USHORT* count )
{
    if( affinity ) { affinity[ 0 ] = node == 0; affinity[ 1 ] = 0; }
    if( count ) *count = node == 0;
}
static PVOID NTAPI dk_KeGetCurrentThread( void )
{
    PVOID thread;
    __asm__ volatile( "movq %%gs:0x188, %0" : "=r"( thread ) );
    return thread;
}
static HANDLE NTAPI dk_PsGetCurrentThreadId( void ) { return ( HANDLE )nt_self(); }
static HANDLE NTAPI dk_PsGetCurrentProcessId( void ) { return ( HANDLE )4; }
static NTSTATUS NTAPI dk_KeSetTargetProcessorDpcEx( KDPC* dpc, PVOID number ) { ( void )dpc; ( void )number; return STATUS_SUCCESS; }

static ULONG NTAPI dk_RtlRandomEx( ULONG* seed ) { *seed = *seed * 1664525u + 1013904223u + ( ULONG )ReadTSC(); return *seed & 0x7FFFFFFF; }
static NTSTATUS NTAPI dk_ExUuidCreate( ULONG* uuid )
{
    ULONG seed = ( ULONG )ReadTSC();
    for( int i = 0 ; i < 4 ; i++ ) uuid[ i ] = dk_RtlRandomEx( &seed ) ^ seed << 7;
    uuid[ 1 ] = ( uuid[ 1 ] & 0x0FFFFFFF ) | 0x40000000;
    uuid[ 2 ] = ( uuid[ 2 ] & 0xFFFFFF3F ) | 0x80;
    return STATUS_SUCCESS;
}

static void NTAPI dk_KeBugCheckEx( ULONG code, ULONG_PTR a, ULONG_PTR b, ULONG_PTR c, ULONG_PTR d )
{
    DRIVER_IMAGE* image = dk_image_from_address( ( QWORD )__builtin_return_address( 0 ) );
    DebugLog_Write( "DRIVER", "BUGCHECK %s code=0x%X 0x%Q 0x%Q 0x%Q 0x%Q", image ? image->name : "?", code, ( QWORD )a, ( QWORD )b, ( QWORD )c, ( QWORD )d );
    __asm__ volatile( "ud2" );
}
static void NTAPI dk_KeBugCheck( ULONG code ) { dk_KeBugCheckEx( code, 0, 0, 0, 0 ); }

static PVOID NTAPI dk_MmGetSystemRoutineAddress( const UNICODE_STRING* name )
{
    char text[ 80 ];
    int n = name->Length / 2;
    if( n > 79 ) return NULL;
    for( int i = 0 ; i < n ; i++ ) text[ i ] = ( char )name->Buffer[ i ];
    text[ n ] = '\0';
    return dk_find_export( "ntoskrnl.exe", text );
}
static PVOID NTAPI dk_RtlPcToFileHeader( PVOID pc, PVOID* base )
{
    DRIVER_IMAGE* image = dk_image_from_address( ( QWORD )pc );
    *base = image ? image->base : NULL;
    return *base;
}
static NTSTATUS NTAPI dk_EtwRegister( PVOID guid, PVOID callback, PVOID context, ULONGLONG* handle )
{
    ( void )guid; ( void )callback; ( void )context;
    *handle = 1;
    return STATUS_SUCCESS;
}
static LONG NTAPI dk___C_specific_handler( PVOID record, PVOID frame, PVOID context, PVOID dispatcher )
{
    ( void )record; ( void )frame; ( void )context; ( void )dispatcher;
    return 1;                                           // ExceptionContinueSearch
}
static void NTAPI dk__purecall( void ) { dk_KeBugCheckEx( 0, 0, 0, 0, 0 ); }

/* RTL_BITMAP { ULONG SizeOfBitMap; ULONG* Buffer; } */
typedef struct { ULONG size; ULONG* buffer; } NT_BITMAP;
static BOOLEAN NTAPI dk_RtlTestBit( const NT_BITMAP* m, ULONG i ) { return i < m->size && ( m->buffer[ i / 32 ] >> ( i % 32 ) & 1 ); }
static void NTAPI dk_RtlSetBit( NT_BITMAP* m, ULONG i ) { m->buffer[ i / 32 ] |= 1U << ( i % 32 ); }
static void NTAPI dk_RtlClearBit( NT_BITMAP* m, ULONG i ) { m->buffer[ i / 32 ] &= ~( 1U << ( i % 32 ) ); }
static void NTAPI dk_RtlInitializeBitMap( NT_BITMAP* m, ULONG* buffer, ULONG size ) { m->size = size; m->buffer = buffer; }
static void NTAPI dk_RtlSetBits( NT_BITMAP* m, ULONG start, ULONG count ) { while( count-- ) dk_RtlSetBit( m, start++ ); }
static void NTAPI dk_RtlClearBits( NT_BITMAP* m, ULONG start, ULONG count ) { while( count-- ) dk_RtlClearBit( m, start++ ); }
static void NTAPI dk_RtlSetAllBits( NT_BITMAP* m ) { dk_memset( m->buffer, 0xFF, ( m->size + 31 ) / 32 * 4 ); }
static void NTAPI dk_RtlClearAllBits( NT_BITMAP* m ) { dk_memset( m->buffer, 0, ( m->size + 31 ) / 32 * 4 ); }
static ULONG NTAPI dk_RtlNumberOfSetBits( const NT_BITMAP* m )
{
    ULONG n = 0;
    for( ULONG i = 0 ; i < m->size ; i++ ) n += dk_RtlTestBit( m, i );
    return n;
}
static ULONG NTAPI dk_RtlFindClearBits( const NT_BITMAP* m, ULONG count, ULONG hint )
{
    for( int pass = 0 ; pass < 2 ; pass++ )
        for( ULONG i = pass ? 0 : hint, run = 0 ; i < m->size ; i++ )
        {
            run = dk_RtlTestBit( m, i ) ? 0 : run + 1;
            if( run >= count ) return i + 1 - count;
        }
    return 0xFFFFFFFF;
}
static ULONG NTAPI dk_RtlFindClearBitsAndSet( NT_BITMAP* m, ULONG count, ULONG hint )
{
    ULONG at = dk_RtlFindClearBits( m, count, hint );
    if( at != 0xFFFFFFFF ) dk_RtlSetBits( m, at, count );
    return at;
}

/* 스택 크기를 RAX로 받고 다른 레지스터를 바꾸지 않아야 한다. 커널 스택은 이미 모두 있다 */
__asm__( ".text\ndk___chkstk:\n\tret\n" );
extern void dk___chkstk( void );

/* 드라이버가 주소로 읽는 변수 */
static CHAR    gs_KeNumberProcessors = 1;
static BOOLEAN gs_KdDebuggerEnabled = 0, gs_KdDebuggerNotPresent = 1;
static ULONG   gs_NtBuildNumber = 0xF0000000 | NT_BUILD;
static ULONG   gs_InitSafeBootMode = 0;
static PVOID   gs_objectType, gs_objectTypePointer = &gs_objectType;
static PVOID   gs_MmHighestUserAddress = ( PVOID )0x00007FFFFFFEFFFFULL;
static PVOID   gs_MmSystemRangeStart = ( PVOID )0xFFFF800000000000ULL;

#define NT_AS( name, function )     { #name, ( void* )function }
static const DK_EXPORT_ENTRY gs_exports[] =
{
    // 시간, 타이머, 작업
    DK_EXPORT( KeQueryTimeIncrement ), DK_EXPORT( KeQueryInterruptTime ), DK_EXPORT( KeQueryInterruptTimePrecise ),
    NT_AS( KeQueryUnbiasedInterruptTime, dk_KeQueryInterruptTime ), DK_EXPORT( KeQuerySystemTimePrecise ), NT_AS( KeQuerySystemTime, dk_KeQuerySystemTimePrecise ),
    DK_EXPORT( KeQueryTickCount ), DK_EXPORT( ExSystemTimeToLocalTime ), NT_AS( ExLocalTimeToSystemTime, dk_ExSystemTimeToLocalTime ),
    DK_EXPORT( RtlTimeToTimeFields ), DK_EXPORT( RtlTimeFieldsToTime ),
    DK_EXPORT( KeInitializeTimer ), DK_EXPORT( KeInitializeTimerEx ), DK_EXPORT( KeSetTimer ), DK_EXPORT( KeSetTimerEx ), DK_EXPORT( KeSetCoalescableTimer ),
    DK_EXPORT( KeCancelTimer ), DK_EXPORT( KeReadStateTimer ),
    DK_EXPORT( IoInitializeWorkItem ), DK_EXPORT( IoSizeofWorkItem ), DK_EXPORT( IoUninitializeWorkItem ), DK_EXPORT( IoAllocateWorkItem ),
    DK_EXPORT( IoFreeWorkItem ), DK_EXPORT( IoQueueWorkItem ), DK_EXPORT( IoQueueWorkItemEx ), DK_EXPORT( ExQueueWorkItem ),
    // IRQL과 동기화
    DK_EXPORT( KeGetCurrentIrql ), DK_EXPORT( KfRaiseIrql ), DK_EXPORT( KeLowerIrql ), NT_AS( KfLowerIrql, dk_KeLowerIrql ), DK_EXPORT( KeRaiseIrqlToDpcLevel ),
    DK_EXPORT( KeRaiseIrql ), DK_EXPORT( KeInitializeSpinLock ), DK_EXPORT( KeAcquireSpinLockAtDpcLevel ), DK_EXPORT( KeReleaseSpinLockFromDpcLevel ),
    NT_AS( KefAcquireSpinLockAtDpcLevel, dk_KeAcquireSpinLockAtDpcLevel ), NT_AS( KefReleaseSpinLockFromDpcLevel, dk_KeReleaseSpinLockFromDpcLevel ),
    DK_EXPORT( KeTryToAcquireSpinLockAtDpcLevel ), DK_EXPORT( KeTestSpinLock ),
    DK_EXPORT( KeAcquireInStackQueuedSpinLock ), DK_EXPORT( KeReleaseInStackQueuedSpinLock ), DK_EXPORT( KeAcquireInStackQueuedSpinLockAtDpcLevel ),
    DK_EXPORT( KeReleaseInStackQueuedSpinLockFromDpcLevel ),
    DK_EXPORT( ExAcquireSpinLockShared ), DK_EXPORT( ExReleaseSpinLockShared ), DK_EXPORT( ExAcquireSpinLockExclusive ), DK_EXPORT( ExReleaseSpinLockExclusive ),
    DK_EXPORT( ExAcquireSpinLockSharedAtDpcLevel ), DK_EXPORT( ExReleaseSpinLockSharedFromDpcLevel ),
    DK_EXPORT( ExAcquireSpinLockExclusiveAtDpcLevel ), DK_EXPORT( ExReleaseSpinLockExclusiveFromDpcLevel ),
    DK_EXPORT( KeAcquireInterruptSpinLock ), DK_EXPORT( KeReleaseInterruptSpinLock ), DK_EXPORT( KeSynchronizeExecution ),
    DK_EXPORT( KeReadStateEvent ), DK_EXPORT( KeResetEvent ), DK_EXPORT( KeInitializeMutex ), DK_EXPORT( KeInitializeSemaphore ), DK_EXPORT( KeReleaseSemaphore ),
    DK_EXPORT( ExAcquireFastMutex ), DK_EXPORT( ExReleaseFastMutex ), DK_EXPORT( ExTryToAcquireFastMutex ),
    NT_AS( ExAcquireFastMutexUnsafe, dk_ExAcquireFastMutex ), NT_AS( ExReleaseFastMutexUnsafe, dk_ExReleaseFastMutex ),
    DK_EXPORT( KeInitializeGuardedMutex ), NT_AS( KeAcquireGuardedMutex, dk_ExAcquireFastMutex ), NT_AS( KeReleaseGuardedMutex, dk_ExReleaseFastMutex ),
    NT_AS( KeTryToAcquireGuardedMutex, dk_ExTryToAcquireFastMutex ),
    DK_EXPORT( ExInitializeResourceLite ), DK_EXPORT( ExDeleteResourceLite ), DK_EXPORT( ExAcquireResourceExclusiveLite ),
    DK_EXPORT( ExAcquireResourceSharedLite ), DK_EXPORT( ExReleaseResourceLite ),
    DK_EXPORT( KeEnterCriticalRegion ), NT_AS( KeLeaveCriticalRegion, dk_KeEnterCriticalRegion ),
    DK_EXPORT( ExInterlockedInsertHeadList ), DK_EXPORT( ExInterlockedInsertTailList ), DK_EXPORT( ExInterlockedRemoveHeadList ),
    DK_EXPORT( ExInterlockedAddUlong ), DK_EXPORT( ExInterlockedAddLargeInteger ),
    DK_EXPORT( InitializeSListHead ), DK_EXPORT( ExpInterlockedPushEntrySList ), DK_EXPORT( ExpInterlockedPopEntrySList ), DK_EXPORT( ExpInterlockedFlushSList ),
    DK_EXPORT( ExQueryDepthSList ), DK_EXPORT( ExInitializeNPagedLookasideList ), DK_EXPORT( ExDeleteNPagedLookasideList ),
    NT_AS( ExInitializePagedLookasideList, dk_ExInitializeNPagedLookasideList ), NT_AS( ExDeletePagedLookasideList, dk_ExDeleteNPagedLookasideList ),
    // 메모리, MDL, DMA
    DK_EXPORT( ExAllocatePool ), DK_EXPORT( ExAllocatePool2 ), DK_EXPORT( ExAllocatePool3 ), DK_EXPORT( ExAllocatePoolWithTagPriority ),
    NT_AS( ExAllocatePoolWithQuotaTag, dk_ExAllocatePoolWithTag ), DK_EXPORT( ExFreePool ), DK_EXPORT( ExFreePool2 ),
    DK_EXPORT( MmMapIoSpaceEx ), DK_EXPORT( MmAllocateContiguousMemorySpecifyCache ), DK_EXPORT( MmFreeContiguousMemorySpecifyCache ),
    NT_AS( MmAllocateContiguousMemorySpecifyCacheNode, dk_MmAllocateContiguousNodeMemory ), DK_EXPORT( MmAllocateContiguousNodeMemory ),
    DK_EXPORT( MmAllocateNonCachedMemory ), DK_EXPORT( MmFreeNonCachedMemory ), DK_EXPORT( MmIsAddressValid ),
    DK_EXPORT( MmLockPagableDataSection ), NT_AS( MmLockPagableSectionByHandle, nt_success ), NT_AS( MmUnlockPagableImageSection, nt_success ),
    DK_EXPORT( MmSizeOfMdl ), DK_EXPORT( IoAllocateMdl ), DK_EXPORT( IoFreeMdl ), DK_EXPORT( MmBuildMdlForNonPagedPool ), DK_EXPORT( IoBuildPartialMdl ),
    DK_EXPORT( MmProbeAndLockPages ), DK_EXPORT( MmUnlockPages ), DK_EXPORT( MmMapLockedPagesSpecifyCache ), DK_EXPORT( MmMapLockedPages ),
    DK_EXPORT( MmUnmapLockedPages ), DK_EXPORT( MmProtectMdlSystemAddress ), DK_EXPORT( MmAllocatePagesForMdl ), DK_EXPORT( MmAllocatePagesForMdlEx ),
    DK_EXPORT( MmFreePagesFromMdl ), DK_EXPORT( IoGetDmaAdapter ),
    // 문자열
    DK_EXPORT( strlen ), DK_EXPORT( strnlen ), DK_EXPORT( strcpy ), DK_EXPORT( strncpy ), DK_EXPORT( strcat ), DK_EXPORT( strncat ), DK_EXPORT( strcmp ),
    DK_EXPORT( strncmp ), DK_EXPORT( _stricmp ), DK_EXPORT( _strnicmp ), DK_EXPORT( strchr ), DK_EXPORT( strrchr ), DK_EXPORT( strstr ),
    DK_EXPORT( wcslen ), DK_EXPORT( wcsnlen ), DK_EXPORT( wcscpy ), DK_EXPORT( wcsncpy ), DK_EXPORT( wcscat ), DK_EXPORT( wcsncat ), DK_EXPORT( wcscmp ),
    DK_EXPORT( wcsncmp ), DK_EXPORT( _wcsicmp ), DK_EXPORT( _wcsnicmp ), DK_EXPORT( wcschr ), DK_EXPORT( wcsrchr ), DK_EXPORT( wcsstr ),
    DK_EXPORT( strcpy_s ), DK_EXPORT( wcscpy_s ), DK_EXPORT( strcat_s ), DK_EXPORT( wcscat_s ), DK_EXPORT( strncpy_s ), DK_EXPORT( wcsncpy_s ),
    DK_EXPORT( memcmp ), DK_EXPORT( memchr ), DK_EXPORT( memcpy_s ), NT_AS( memmove_s, dk_memcpy_s ), DK_EXPORT( RtlCompareMemory ),
    DK_EXPORT( RtlCopyMemory ), NT_AS( RtlMoveMemory, dk_RtlCopyMemory ), NT_AS( RtlCopyMemoryNonTemporal, dk_RtlCopyMemory ), DK_EXPORT( RtlZeroMemory ), DK_EXPORT( RtlFillMemory ),
    DK_EXPORT( toupper ), DK_EXPORT( tolower ), DK_EXPORT( isdigit ), DK_EXPORT( isspace ), DK_EXPORT( isxdigit ), DK_EXPORT( isprint ), DK_EXPORT( towupper ), DK_EXPORT( towlower ),
    DK_EXPORT( strtoul ), NT_AS( strtol, dk_strtoul ), DK_EXPORT( atoi ), NT_AS( atol, dk_atoi ),
    DK_EXPORT( _vsnprintf ), DK_EXPORT( _vsnwprintf ), DK_EXPORT( vsprintf ), DK_EXPORT( vsprintf_s ), DK_EXPORT( vswprintf_s ), DK_EXPORT( _vsnprintf_s ),
    DK_EXPORT( _vsnwprintf_s ), DK_EXPORT( sprintf ), DK_EXPORT( _snprintf ), DK_EXPORT( sprintf_s ), DK_EXPORT( _snprintf_s ), DK_EXPORT( swprintf ), DK_EXPORT( _snwprintf ), DK_EXPORT( swprintf_s ),
    DK_EXPORT( DbgPrint ), DK_EXPORT( DbgPrintEx ), DK_EXPORT( vDbgPrintEx ), NT_AS( DbgBreakPoint, nt_success ), NT_AS( DbgBreakPointWithStatus, nt_success ),
    DK_EXPORT( RtlInitUnicodeStringEx ), DK_EXPORT( RtlInitAnsiString ), NT_AS( RtlInitString, dk_RtlInitAnsiString ), DK_EXPORT( RtlCopyUnicodeString ),
    DK_EXPORT( RtlAppendUnicodeToString ), DK_EXPORT( RtlAppendUnicodeStringToString ), DK_EXPORT( RtlCompareUnicodeString ), DK_EXPORT( RtlEqualUnicodeString ),
    DK_EXPORT( RtlEqualString ), DK_EXPORT( RtlUpcaseUnicodeChar ), DK_EXPORT( RtlUpcaseUnicodeString ), DK_EXPORT( RtlFreeUnicodeString ),
    NT_AS( RtlFreeAnsiString, dk_RtlFreeUnicodeString ), DK_EXPORT( RtlUnicodeStringToAnsiString ), DK_EXPORT( RtlAnsiStringToUnicodeString ),
    DK_EXPORT( RtlxUnicodeStringToAnsiSize ), DK_EXPORT( RtlxAnsiStringToUnicodeSize ), DK_EXPORT( RtlIntegerToUnicodeString ), DK_EXPORT( RtlUnicodeStringToInteger ),
    // 설정, 객체, IRP, 장치
    DK_EXPORT( IoOpenDeviceRegistryKey ), DK_EXPORT( ZwOpenKey ), DK_EXPORT( ZwCreateKey ), DK_EXPORT( ZwCreateFile ), DK_EXPORT( ZwClose ), DK_EXPORT( ZwQueryValueKey ),
    DK_EXPORT( ZwSetValueKey ), NT_AS( ZwFlushKey, nt_success ), NT_AS( ZwDeleteKey, nt_success ), NT_AS( ZwDeleteValueKey, nt_success ),
    NT_AS( ZwEnumerateKey, nt_not_supported ), NT_AS( ZwEnumerateValueKey, nt_not_supported ), NT_AS( ZwQueryKey, nt_not_supported ),
    NT_AS( ZwOpenFile, dk_ZwOpenKey ), NT_AS( ZwReadFile, nt_not_supported ), NT_AS( ZwWriteFile, nt_not_supported ), NT_AS( ZwQueryInformationFile, nt_not_supported ),
    DK_EXPORT( RtlQueryRegistryValues ), DK_EXPORT( RtlWriteRegistryValue ), NT_AS( RtlDeleteRegistryValue, nt_success ), NT_AS( RtlCheckRegistryKey, nt_not_supported ),
    DK_EXPORT( ObReferenceObjectByHandle ), DK_EXPORT( ObfReferenceObject ), DK_EXPORT( ObfDereferenceObject ),
    DK_EXPORT( IoInitializeIrp ), DK_EXPORT( IoAllocateIrp ), DK_EXPORT( IoFreeIrp ), DK_EXPORT( IoReuseIrp ), DK_EXPORT( IoCancelIrp ),
    DK_EXPORT( IoBuildSynchronousFsdRequest ), DK_EXPORT( IoBuildDeviceIoControlRequest ), NT_AS( PoCallDriver, dk_IofCallDriver ),
    DK_EXPORT( IoGetAttachedDeviceReference ), NT_AS( IoGetAttachedDevice, dk_IoGetAttachedDeviceReference ), DK_EXPORT( IoAttachDeviceToDeviceStackSafe ),
    DK_EXPORT( IoCreateDeviceSecure ), NT_AS( WdmlibIoCreateDeviceSecure, dk_IoCreateDeviceSecure ), NT_AS( IoCreateSymbolicLink, nt_success ), NT_AS( IoDeleteSymbolicLink, nt_success ),
    DK_EXPORT( IoRegisterDeviceInterface ), NT_AS( IoSetDeviceInterfaceState, nt_success ), NT_AS( IoInvalidateDeviceState, nt_success ),
    NT_AS( IoInvalidateDeviceRelations, nt_success ), DK_EXPORT( IoConnectInterruptEx ), DK_EXPORT( IoDisconnectInterruptEx ), DK_EXPORT( IoGetDeviceObjectPointer ),
    NT_AS( IoWMIRegistrationControl, nt_success ), NT_AS( IoWMIWriteEvent, nt_not_supported ), NT_AS( IoAllocateErrorLogEntry, nt_null ), NT_AS( IoWriteErrorLogEntry, nt_success ),
    NT_AS( IoRegisterShutdownNotification, nt_success ), NT_AS( IoUnregisterShutdownNotification, nt_success ),
    NT_AS( IoRegisterPlugPlayNotification, nt_not_supported ), NT_AS( IoUnregisterPlugPlayNotification, nt_success ), NT_AS( IoUnregisterPlugPlayNotificationEx, nt_success ),
    NT_AS( IoRegisterDriverReinitialization, nt_success ), NT_AS( IoRegisterBootDriverReinitialization, nt_success ),
    NT_AS( PoStartNextPowerIrp, nt_success ), NT_AS( PoRequestPowerIrp, nt_not_supported ), NT_AS( PoSetPowerState, nt_one ), NT_AS( PoRegisterPowerSettingCallback, nt_not_supported ),
    NT_AS( PoUnregisterPowerSettingCallback, nt_success ), NT_AS( PoSetSystemState, nt_success ), NT_AS( PoRegisterDeviceForIdleDetection, nt_null ),
    NT_AS( ExCreateCallback, nt_not_supported ), NT_AS( ExRegisterCallback, nt_null ), NT_AS( ExUnregisterCallback, nt_success ),
    NT_AS( KeRegisterBugCheckReasonCallback, nt_one ), NT_AS( KeDeregisterBugCheckReasonCallback, nt_one ), NT_AS( KeRegisterBugCheckCallback, nt_one ), NT_AS( KeDeregisterBugCheckCallback, nt_one ),
    NT_AS( KeRegisterProcessorChangeCallback, nt_null ), NT_AS( KeDeregisterProcessorChangeCallback, nt_success ),
    // 버전, 프로세서
    DK_EXPORT( RtlGetVersion ), DK_EXPORT( RtlVerifyVersionInfo ), DK_EXPORT( VerSetConditionMask ), DK_EXPORT( PsGetVersion ), DK_EXPORT( RtlIsNtDdiVersionAvailable ), DK_EXPORT( IoIsWdmVersionAvailable ),
    DK_EXPORT( KeQueryActiveProcessors ), DK_EXPORT( KeQueryActiveProcessorCount ), NT_AS( KeQueryActiveProcessorCountEx, nt_one ), NT_AS( KeQueryMaximumProcessorCount, nt_one ),
    NT_AS( KeQueryMaximumProcessorCountEx, nt_one ), NT_AS( KeQueryActiveGroupCount, nt_one ), NT_AS( KeQueryMaximumGroupCount, nt_one ), NT_AS( KeQueryGroupAffinity, dk_KeQueryActiveProcessors ),
    NT_AS( KeQueryHighestNodeNumber, nt_success ), NT_AS( KeGetCurrentNodeNumber, nt_success ), DK_EXPORT( KeQueryNodeActiveAffinity ),
    DK_EXPORT( KeGetCurrentProcessorNumberEx ), DK_EXPORT( KeGetProcessorNumberFromIndex ), NT_AS( KeGetProcessorIndexFromNumber, nt_success ),
    NT_AS( KeSetSystemAffinityThread, nt_success ), NT_AS( KeSetSystemAffinityThreadEx, nt_one ), NT_AS( KeRevertToUserAffinityThread, nt_success ), NT_AS( KeRevertToUserAffinityThreadEx, nt_success ),
    NT_AS( KeSetSystemGroupAffinityThread, nt_success ), NT_AS( KeRevertToUserGroupAffinityThread, nt_success ), NT_AS( KeSetPriorityThread, nt_success ), NT_AS( KeSetBasePriorityThread, nt_success ),
    DK_EXPORT( KeGetCurrentThread ), NT_AS( PsGetCurrentThread, dk_KeGetCurrentThread ), DK_EXPORT( PsGetCurrentThreadId ), DK_EXPORT( PsGetCurrentProcessId ),
    NT_AS( KeSetTargetProcessorDpc, nt_success ), DK_EXPORT( KeSetTargetProcessorDpcEx ), NT_AS( KeSetImportanceDpc, nt_success ), NT_AS( KeInitializeThreadedDpc, dk_KeInitializeDpc ),
    NT_AS( KeSaveExtendedProcessorState, nt_success ), NT_AS( KeRestoreExtendedProcessorState, nt_success ), NT_AS( KeSaveFloatingPointState, nt_success ), NT_AS( KeRestoreFloatingPointState, nt_success ),
    NT_AS( RtlGetEnabledExtendedFeatures, nt_null ), NT_AS( KeFlushIoBuffers, nt_success ), NT_AS( KeInvalidateAllCaches, nt_one ),
    // 그 밖
    DK_EXPORT( RtlRandomEx ), NT_AS( RtlRandom, dk_RtlRandomEx ), DK_EXPORT( ExUuidCreate ), DK_EXPORT( KeBugCheckEx ), DK_EXPORT( KeBugCheck ), DK_EXPORT( MmGetSystemRoutineAddress ),
    DK_EXPORT( RtlInitializeBitMap ), DK_EXPORT( RtlTestBit ), DK_EXPORT( RtlSetBit ), DK_EXPORT( RtlClearBit ), DK_EXPORT( RtlSetBits ), DK_EXPORT( RtlClearBits ),
    DK_EXPORT( RtlSetAllBits ), DK_EXPORT( RtlClearAllBits ), DK_EXPORT( RtlNumberOfSetBits ), DK_EXPORT( RtlFindClearBits ), DK_EXPORT( RtlFindClearBitsAndSet ), DK_EXPORT( _purecall ),
    DK_EXPORT( EtwRegister ), NT_AS( EtwUnregister, nt_success ), NT_AS( EtwWrite, nt_success ), NT_AS( EtwWriteEx, nt_success ), NT_AS( EtwWriteTransfer, nt_success ), NT_AS( EtwWriteString, nt_success ),
    NT_AS( EtwEventEnabled, nt_null ), NT_AS( EtwProviderEnabled, nt_null ), NT_AS( EtwSetInformation, nt_success ), NT_AS( EtwActivityIdControl, nt_success ),
    NT_AS( WmiTraceMessage, nt_success ), NT_AS( WmiTraceMessageVa, nt_success ), NT_AS( WmiQueryTraceInformation, nt_not_supported ),
    DK_EXPORT( __C_specific_handler ), DK_EXPORT( __chkstk ), DK_EXPORT( RtlPcToFileHeader ), NT_AS( RtlLookupFunctionEntry, nt_null ), NT_AS( RtlVirtualUnwind, nt_null ),
    NT_AS( RtlUnwindEx, nt_null ), NT_AS( RtlUnwind, nt_null ), NT_AS( RtlCaptureContext, nt_null ), NT_AS( RtlCaptureStackBackTrace, nt_null ), NT_AS( ExRaiseStatus, dk_KeBugCheck ),
    NT_AS( ExRaiseDatatypeMisalignment, dk_KeBugCheck ), NT_AS( ExRaiseAccessViolation, dk_KeBugCheck ), NT_AS( PsGetCurrentProcess, nt_null ), NT_AS( IoGetCurrentProcess, nt_null ),
    NT_AS( ExGetPreviousMode, nt_null ), NT_AS( ExIsProcessorFeaturePresent, nt_one ), NT_AS( SeSinglePrivilegeCheck, nt_one ),
    // 변수
    NT_AS( KeNumberProcessors, &gs_KeNumberProcessors ), NT_AS( KdDebuggerEnabled, &gs_KdDebuggerEnabled ), NT_AS( KdDebuggerNotPresent, &gs_KdDebuggerNotPresent ),
    NT_AS( NtBuildNumber, &gs_NtBuildNumber ), NT_AS( InitSafeBootMode, &gs_InitSafeBootMode ), NT_AS( PsThreadType, &gs_objectTypePointer ), NT_AS( ExEventObjectType, &gs_objectTypePointer ),
    NT_AS( IoFileObjectType, &gs_objectTypePointer ), NT_AS( MmHighestUserAddress, &gs_MmHighestUserAddress ), NT_AS( MmSystemRangeStart, &gs_MmSystemRangeStart ),
};

void* DriverNtos_Find( const char* name )
{
    for( unsigned i = 0 ; i < sizeof( gs_exports ) / sizeof( gs_exports[ 0 ] ) ; i++ )
        if( strcmp( gs_exports[ i ].name, name ) == 0 ) return gs_exports[ i ].function;
    return NULL;
}

void DriverNtos_CompleteBuiltIrp( IRP* irp )
{
    if( irp->UserIosb ) *irp->UserIosb = irp->IoStatus;
    KEVENT* event = irp->UserEvent;
    FreeMemory( irp );
    if( event ) dk_KeSetEvent( event, 0, FALSE );
}

void DriverNtos_Initialize( void )
{
    WORD year;
    BYTE month, day, week, hour, minute, second;
    InitializeSpinLock( &gs_timerLock );
    InitializeSpinLock( &gs_workLock );
    ReadRTCDate( &year, &month, &day, &week );
    ReadRTCTime( &hour, &minute, &second );
    if( year < 1601 || month < 1 || month > 12 || day < 1 ) { year = 2025; month = day = 1; }
    gs_bootTime = ( ( ( nt_days( year, month, day ) * 24 + hour ) * 60 + minute ) * 60 + second ) * 10000000ULL - GetTickCount() * 10000;
    nt_map_shared_data();
}

/* 첫 드라이버 파일을 적재할 때 타이머와 작업 태스크를 시작한다 */
void DriverNtos_Start( void )
{
    if( gs_started ) return;
    gs_started = TRUE;
    for( int i = 0 ; i < NT_WORKERS ; i++ )
        CreateTask( TASK_FLAGS_MEDIUM | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM, 0, 0, ( QWORD )nt_worker_task, TASK_LOADBALANCINGID );
}
