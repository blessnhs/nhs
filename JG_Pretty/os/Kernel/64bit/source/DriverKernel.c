/**
 *  file    DriverKernel.c
 *  brief   드라이버 파일(.sys)을 적재하고, 드라이버가 부르는 커널 함수를 제공한다
 *
 *  함수의 이름과 동작은 Windows(WDM)를 따른다. IRQL은 두 단계만 있다:
 *  인터럽트가 켜져 있으면 PASSIVE_LEVEL, 꺼져 있으면 DISPATCH_LEVEL이다.
 */

#include "DriverManager.h"
#include "DriverInf.h"
#include "AssemblyUtility.h"
#include "DebugLog.h"
#include "DynamicMemory.h"
#include "Synchronization.h"
#include "Task.h"
#include "Utility.h"
#include "FS/vfs.h"
#include "NETPROTOCOL/dhcp.h"
#include "NETPROTOCOL/eth.h"
#include "NETPROTOCOL/if.h"
#include "USB/irq.h"
#include "USB/usb_hc.h"
#include "WIN32/PELoader.h"
#include "WIN32/Win32API.h"

#define DK_MAX_IMAGES       16
#define DK_MAX_THREADS      32
#define DK_MAX_INTERRUPTS   16
#define DK_MAX_ADAPTERS     4
#define DK_MAX_WLANS        2
#define DK_WLAN_RING        ( 1024 * 1024 )     // 앱이 아직 읽지 않은 무선 프레임
#define DK_MAX_IMAGESIZE    ( 16 * 1024 * 1024 )
#define DK_IRP_TIMEOUT_MS   10000
#define DK_TYPE_THREAD      6

static DRIVER_IMAGE gs_images[ DK_MAX_IMAGES ];
static SPINLOCK     gs_threadLock, gs_interruptLock, gs_dpcLock, gs_netLock;
static QWORD        gs_tscPerUs = 1000;

static BOOL dk_interrupts_enabled( void )
{
    QWORD flags;
    __asm__ volatile( "pushfq\n\tpop %0" : "=r"( flags ) );
    return ( flags & 0x200 ) ? TRUE : FALSE;
}

static DRIVER_IMAGE* dk_image_from_address( QWORD address )
{
    for( int i = 0 ; i < DK_MAX_IMAGES ; i++ )
        if( gs_images[ i ].used && gs_images[ i ].base && address >= ( QWORD )gs_images[ i ].base &&
            address < ( QWORD )gs_images[ i ].base + gs_images[ i ].size )
            return &gs_images[ i ];
    return NULL;
}

BOOL DriverKernel_ResolveAddress( QWORD address, char* out, int capacity )
{
    DRIVER_IMAGE* image = dk_image_from_address( address );
    if( !image ) return FALSE;
    char text[ 128 ];
    SPrintf( text, "%s+0x%X", image->name, ( DWORD )( address - ( QWORD )image->base ) );
    Inf_CopyText( out, text, capacity );
    return TRUE;
}

/* ---------------------------------------------------------------------------
 * 메모리
 * ------------------------------------------------------------------------- */
static PVOID NTAPI dk_ExAllocatePoolWithTag( ULONG type, SIZE_T size, ULONG tag )
{
    ( void )type; ( void )tag;
    return AllocateMemory( size ? size : 1 );
}

static void NTAPI dk_ExFreePoolWithTag( PVOID p, ULONG tag )
{
    ( void )tag;
    if( p ) FreeMemory( p );
}

static PVOID NTAPI dk_MmMapIoSpace( PHYSICAL_ADDRESS address, SIZE_T size, ULONG cacheType )
{
    ( void )cacheType;
    if( !address.QuadPart || !size ) return NULL;
    pci_mapMMIO( ( uintptr_t )address.QuadPart, size );
    return ( PVOID )( QWORD )address.QuadPart;
}

static void NTAPI dk_MmUnmapIoSpace( PVOID address, SIZE_T size ) { ( void )address; ( void )size; }

/* 페이지 단위로 정렬한다. 원래 주소는 바로 앞에 적어 둔다 */
static PVOID NTAPI dk_MmAllocateContiguousMemory( SIZE_T size, PHYSICAL_ADDRESS highest )
{
    BYTE* raw = ( BYTE* )AllocateMemory( size + 4096 + sizeof( void* ) );
    if( !raw ) return NULL;
    BYTE* p = ( BYTE* )( ( ( QWORD )raw + sizeof( void* ) + 4095 ) & ~4095ULL );
    if( ( QWORD )p + size - 1 > ( QWORD )highest.QuadPart )
    {
        FreeMemory( raw );
        return NULL;
    }
    ( ( void** )p )[ -1 ] = raw;
    return p;
}

static void NTAPI dk_MmFreeContiguousMemory( PVOID p )
{
    if( p ) FreeMemory( ( ( void** )p )[ -1 ] );
}

static PHYSICAL_ADDRESS NTAPI dk_MmGetPhysicalAddress( PVOID p )
{
    PHYSICAL_ADDRESS address;
    address.QuadPart = ( LONGLONG )( QWORD )p;          // 커널 메모리는 가상 주소와 물리 주소가 같다
    return address;
}

static void* NTAPI dk_memcpy( void* d, const void* s, SIZE_T n )
{
    BYTE* to = ( BYTE* )d;
    const BYTE* from = ( const BYTE* )s;
    if( to > from && to < from + n )
        while( n-- ) to[ n ] = from[ n ];
    else
        __asm__ volatile( "rep movsb" : "+D"( to ), "+S"( from ), "+c"( n ) : : "memory" );
    return d;
}

static void* NTAPI dk_memset( void* d, int v, SIZE_T n )
{
    void* to = d;
    __asm__ volatile( "rep stosb" : "+D"( to ), "+c"( n ) : "a"( v ) : "memory" );
    return d;
}

static ULONG NTAPI dk_DbgPrint( const char* format, ... )
{
    char text[ 256 ];
    DRIVER_IMAGE* image = dk_image_from_address( ( QWORD )__builtin_return_address( 0 ) );
    __builtin_ms_va_list ap;
    __builtin_ms_va_start( ap, format );
    int n = Win32_VFormat( text, sizeof( text ), format, ap );
    __builtin_ms_va_end( ap );
    while( n > 0 && ( text[ n - 1 ] == '\n' || text[ n - 1 ] == '\r' ) ) text[ --n ] = '\0';
    DebugLog_Write( "DRIVER", "%s: %s", image ? image->name : "?", text );
    return 0;
}

static void NTAPI dk_RtlInitUnicodeString( UNICODE_STRING* s, const WCHAR* text )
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
static KDPC*        gs_dpcHead;
static KDPC*        gs_dpcTail;
static volatile int gs_dpcRunning;

static void dk_run_dpcs( void )
{
    if( !gs_dpcHead ) return;
    BOOL previous = SetInterruptFlag( FALSE );
    while( TRUE )
    {
        LockForSpinLock( &gs_dpcLock );
        KDPC* dpc = gs_dpcHead;
        if( !dpc )
        {
            UnlockForSpinLock( &gs_dpcLock );
            break;
        }
        gs_dpcHead = dpc->Next;
        if( !gs_dpcHead ) gs_dpcTail = NULL;
        KDPC call = *dpc;
        dpc->DpcData = NULL;                            // 지금부터 다시 넣을 수 있다
        __sync_fetch_and_add( &gs_dpcRunning, 1 );
        UnlockForSpinLock( &gs_dpcLock );
        call.DeferredRoutine( dpc, call.DeferredContext, call.SystemArgument1, call.SystemArgument2 );
        __sync_fetch_and_sub( &gs_dpcRunning, 1 );
    }
    SetInterruptFlag( previous );
}

static void NTAPI dk_KeInitializeDpc( KDPC* dpc, PKDEFERRED_ROUTINE routine, PVOID context )
{
    MemSet( dpc, 0, sizeof( *dpc ) );
    dpc->Type = 0x13;
    dpc->DeferredRoutine = routine;
    dpc->DeferredContext = context;
}

static BOOLEAN NTAPI dk_KeInsertQueueDpc( KDPC* dpc, PVOID arg1, PVOID arg2 )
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
    if( dk_interrupts_enabled() ) dk_run_dpcs();        // 아니면 인터럽트나 스핀락이 끝날 때 실행한다
    return TRUE;
}

static void NTAPI dk_KeFlushQueuedDpcs( void )
{
    dk_run_dpcs();
    while( gs_dpcHead || gs_dpcRunning > 0 ) Sleep( 1 );
}

static KIRQL NTAPI dk_KeAcquireSpinLockRaiseToDpc( KSPIN_LOCK* lock )
{
    BOOL previous = SetInterruptFlag( FALSE );
    while( __sync_lock_test_and_set( lock, 1 ) )
        while( *( volatile KSPIN_LOCK* )lock ) Pause();
    return previous ? PASSIVE_LEVEL : DISPATCH_LEVEL;
}

static void NTAPI dk_KeReleaseSpinLock( KSPIN_LOCK* lock, KIRQL irql )
{
    __sync_lock_release( lock );
    if( irql == PASSIVE_LEVEL )
    {
        SetInterruptFlag( TRUE );
        dk_run_dpcs();
    }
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

static void dk_run_interrupt( pciDev_t* irq )
{
    LockForSpinLock( &gs_interruptLock );
    for( int i = 0 ; i < DK_MAX_INTERRUPTS ; i++ )
        if( gs_interrupts[ i ].used && gs_interrupts[ i ].irq == ( ULONG )( QWORD )irq )
            gs_interrupts[ i ].routine( &gs_interrupts[ i ], gs_interrupts[ i ].context );
    UnlockForSpinLock( &gs_interruptLock );
    dk_run_dpcs();
}

/* irq.c는 처리 함수에 장치 포인터를 그대로 넘긴다. 여기서는 IRQ 번호를 담는다.
   인터럽트 진입 코드는 XMM을 저장하지 않고, TS가 켜진 채 XMM을 쓰면 예외 7이 같은 IST 스택을 덮어쓴다.
   드라이버와 NTAPI 함수는 XMM을 쓰므로 여기서 저장하고 되돌린다 */
static void dk_interrupt( pciDev_t* irq )
{
    BYTE fpu[ 512 ] __attribute__(( aligned( 16 ) ));
    QWORD cr0;
    __asm__ volatile( "mov %%cr0, %0" : "=r"( cr0 ) );
    ClearTS();
    SaveFPUContext( fpu );
    dk_run_interrupt( irq );
    LoadFPUContext( fpu );
    if( cr0 & 8 ) SetTS();
}

static NTSTATUS NTAPI dk_IoConnectInterrupt( PVOID* interrupt, PKSERVICE_ROUTINE routine, PVOID context, KSPIN_LOCK* lock,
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

static void NTAPI dk_IoDisconnectInterrupt( PVOID interrupt )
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
} DK_THREAD;

static DK_THREAD gs_threads[ DK_MAX_THREADS ];

static void NTAPI dk_KeInitializeEvent( KEVENT* event, EVENT_TYPE type, BOOLEAN state )
{
    MemSet( event, 0, sizeof( *event ) );
    event->Header.Type = ( UCHAR )type;
    event->Header.Size = sizeof( *event ) / 4;
    event->Header.SignalState = state ? 1 : 0;
}

static LONG NTAPI dk_KeSetEvent( KEVENT* event, LONG increment, BOOLEAN wait )
{
    ( void )increment; ( void )wait;
    return __atomic_exchange_n( &event->Header.SignalState, 1, __ATOMIC_ACQ_REL );
}

static void NTAPI dk_KeClearEvent( KEVENT* event ) { __atomic_store_n( &event->Header.SignalState, 0, __ATOMIC_RELEASE ); }

static NTSTATUS NTAPI dk_KeWaitForSingleObject( PVOID object, ULONG reason, CHAR mode, BOOLEAN alertable, LARGE_INTEGER* timeout )
{
    DISPATCHER_HEADER* h = ( DISPATCHER_HEADER* )object;
    QWORD start = GetTickCount();
    QWORD limit = !timeout ? ~0ULL : timeout->QuadPart < 0 ? ( QWORD )( -timeout->QuadPart + 9999 ) / 10000 : 0;
    ( void )reason; ( void )mode; ( void )alertable;
    while( TRUE )
    {
        if( h->Type == SynchronizationEvent ? __sync_bool_compare_and_swap( &h->SignalState, 1, 0 ) :
                                              __atomic_load_n( &h->SignalState, __ATOMIC_ACQUIRE ) > 0 )
            return STATUS_SUCCESS;
        if( GetTickCount() - start >= limit || !dk_interrupts_enabled() ) return STATUS_TIMEOUT;
        Sleep( 1 );
    }
}

static NTSTATUS NTAPI dk_KeDelayExecutionThread( CHAR mode, BOOLEAN alertable, LARGE_INTEGER* interval )
{
    ( void )mode; ( void )alertable;
    if( interval->QuadPart < 0 ) Sleep( ( QWORD )( -interval->QuadPart + 9999 ) / 10000 );
    return STATUS_SUCCESS;
}

static void NTAPI dk_KeStallExecutionProcessor( ULONG microseconds )
{
    QWORD start = ReadTSC();
    while( ReadTSC() - start < ( QWORD )microseconds * gs_tscPerUs ) Pause();
}

/* 부팅한 뒤의 시간, 10MHz */
static LARGE_INTEGER NTAPI dk_KeQueryPerformanceCounter( LARGE_INTEGER* frequency )
{
    LARGE_INTEGER now;
    QWORD tsc = ReadTSC();
    now.QuadPart = ( LONGLONG )( tsc / gs_tscPerUs * 10 + tsc % gs_tscPerUs * 10 / gs_tscPerUs );
    if( frequency ) frequency->QuadPart = 10000000;
    return now;
}

static void dk_thread_release( DK_THREAD* t ) { __sync_fetch_and_sub( &t->refs, 1 ); }

static DK_THREAD* dk_current_thread( void )
{
    BOOL previous = SetInterruptFlag( FALSE );
    TCB* task = GetRunningTask( GetAPICID() );
    QWORD id = task ? task->stLink.qwID : 0;
    SetInterruptFlag( previous );
    for( int i = 0 ; i < DK_MAX_THREADS ; i++ )
        if( gs_threads[ i ].refs > 0 && gs_threads[ i ].taskId == id && id ) return &gs_threads[ i ];
    return NULL;
}

static NTSTATUS NTAPI dk_PsTerminateSystemThread( NTSTATUS status )
{
    ( void )status;
    DK_THREAD* t = dk_current_thread();
    if( !t ) return STATUS_INVALID_PARAMETER;
    t->taskId = 0;
    __sync_fetch_and_sub( &t->image->threads, 1 );
    __atomic_store_n( &t->header.SignalState, 1, __ATOMIC_RELEASE );
    dk_thread_release( t );
    ExitTask();
    return STATUS_SUCCESS;
}

static void dk_thread_entry( void )
{
    DK_THREAD* t;
    while( ( t = dk_current_thread() ) == NULL ) Sleep( 1 );    // 만든 쪽이 태스크 ID를 적을 때까지
    t->routine( t->context );
    dk_PsTerminateSystemThread( STATUS_SUCCESS );
}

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
            MemSet( t, 0, sizeof( *t ) );
            t->refs = 2;
        }
    UnlockForSpinLock( &gs_threadLock );
    if( !t ) return STATUS_INSUFFICIENT_RESOURCES;
    t->header.Type = DK_TYPE_THREAD;
    t->routine = routine;
    t->context = context;
    t->image = image;
    __sync_fetch_and_add( &image->threads, 1 );
    TCB* task = CreateTask( TASK_FLAGS_MEDIUM | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM, 0, 0,
                            ( QWORD )dk_thread_entry, TASK_LOADBALANCINGID );
    if( !task )
    {
        __sync_fetch_and_sub( &image->threads, 1 );
        t->refs = 0;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    t->taskId = task->stLink.qwID;
    *handle = t;
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI dk_ObReferenceObjectByHandle( HANDLE handle, ULONG access, PVOID type, CHAR mode, PVOID* object, PVOID info )
{
    ( void )access; ( void )type; ( void )mode; ( void )info;
    __sync_fetch_and_add( &( ( DK_THREAD* )handle )->refs, 1 );
    *object = handle;
    return STATUS_SUCCESS;
}

static LONGLONG NTAPI dk_ObfDereferenceObject( PVOID object ) { dk_thread_release( ( DK_THREAD* )object ); return 0; }
static NTSTATUS NTAPI dk_ZwClose( HANDLE handle ) { dk_thread_release( ( DK_THREAD* )handle ); return STATUS_SUCCESS; }

/* ---------------------------------------------------------------------------
 * 장치 객체와 IRP
 * ------------------------------------------------------------------------- */
static NTSTATUS NTAPI dk_IoCreateDevice( DRIVER_OBJECT* driver, ULONG extensionSize, UNICODE_STRING* name, ULONG type,
                                         ULONG characteristics, BOOLEAN exclusive, DEVICE_OBJECT** device )
{
    ( void )name; ( void )exclusive;
    DWORD size = sizeof( DEVICE_OBJECT ) + ( ( extensionSize + 15 ) & ~15U );
    DEVICE_OBJECT* d = ( DEVICE_OBJECT* )AllocateMemory( size + 128 );
    *device = NULL;
    if( !d ) return STATUS_INSUFFICIENT_RESOURCES;
    MemSet( d, 0, size + 128 );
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

static void NTAPI dk_IoDeleteDevice( DEVICE_OBJECT* device )
{
    if( !device ) return;
    for( DEVICE_OBJECT** p = &device->DriverObject->DeviceObject ; *p ; p = &( *p )->NextDevice )
        if( *p == device ) { *p = device->NextDevice; break; }
    FreeMemory( device );
}

static DEVICE_OBJECT* NTAPI dk_IoAttachDeviceToDeviceStack( DEVICE_OBJECT* source, DEVICE_OBJECT* target )
{
    while( target->AttachedDevice ) target = target->AttachedDevice;
    target->AttachedDevice = source;
    source->StackSize = ( CHAR )( target->StackSize + 1 );
    return target;
}

static void NTAPI dk_IoDetachDevice( DEVICE_OBJECT* target ) { target->AttachedDevice = NULL; }

static NTSTATUS NTAPI dk_IofCallDriver( DEVICE_OBJECT* device, IRP* irp )
{
    irp->CurrentLocation--;
    irp->CurrentStackLocation--;
    IO_STACK_LOCATION* s = irp->CurrentStackLocation;
    s->DeviceObject = device;
    return device->DriverObject->MajorFunction[ s->MajorFunction & 0x1F ]( device, irp );
}

static void NTAPI dk_IofCompleteRequest( IRP* irp, CHAR boost )
{
    ( void )boost;
    while( irp->CurrentLocation <= irp->StackCount )
    {
        IO_STACK_LOCATION* s = irp->CurrentStackLocation;
        irp->CurrentLocation++;
        irp->CurrentStackLocation++;
        BOOL last = ( irp->CurrentLocation > irp->StackCount ) ? TRUE : FALSE;
        irp->PendingReturned = ( s->Control & SL_PENDING_RETURNED ) ? TRUE : FALSE;
        if( s->CompletionRoutine &&
            ( s->Control & ( NT_SUCCESS( irp->IoStatus.u.Status ) ? SL_INVOKE_ON_SUCCESS : SL_INVOKE_ON_ERROR ) ) )
        {
            if( s->CompletionRoutine( last ? NULL : irp->CurrentStackLocation->DeviceObject, irp, s->Context ) ==
                STATUS_MORE_PROCESSING_REQUIRED )
                return;
        }
        else if( irp->PendingReturned && !last )
            irp->CurrentStackLocation->Control |= SL_PENDING_RETURNED;
    }
    if( irp->UserEvent ) dk_KeSetEvent( irp->UserEvent, 0, FALSE );
}

void DriverKernel_CompleteRequest( IRP* irp, NTSTATUS status )
{
    irp->IoStatus.u.Status = status;
    dk_IofCompleteRequest( irp, 0 );
}

/* 드라이버가 채우지 않은 MajorFunction */
static NTSTATUS NTAPI dk_invalid_request( DEVICE_OBJECT* device, IRP* irp )
{
    ( void )device;
    DriverKernel_CompleteRequest( irp, STATUS_INVALID_DEVICE_REQUEST );
    return STATUS_INVALID_DEVICE_REQUEST;
}

/* 장치 스택의 맨 위에 플러그 앤 플레이 IRP를 보내고 끝나기를 기다린다 */
NTSTATUS DriverKernel_CallPnp( DEVICE_OBJECT* pdo, UCHAR minor, CM_RESOURCE_LIST* resources )
{
    DEVICE_OBJECT* top = pdo;
    while( top->AttachedDevice ) top = top->AttachedDevice;
    int stackCount = top->StackSize;
    int irpSize = sizeof( IRP ) + stackCount * sizeof( IO_STACK_LOCATION );
    IRP* irp = ( IRP* )AllocateMemory( irpSize + sizeof( KEVENT ) );
    if( !irp ) return STATUS_INSUFFICIENT_RESOURCES;
    MemSet( irp, 0, irpSize );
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

    dk_IofCallDriver( top, irp );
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
static NTSTATUS NTAPI dk_IoGetDeviceProperty( DEVICE_OBJECT* pdo, ULONG property, ULONG length, PVOID buffer, ULONG* resultLength )
{
    const pciDev_t* pci = DriverManager_GetPci( pdo );
    if( !pci || ( property != DevicePropertyBusNumber && property != DevicePropertyAddress ) ) return STATUS_NOT_SUPPORTED;
    *resultLength = sizeof( ULONG );
    if( length < sizeof( ULONG ) ) return STATUS_BUFFER_TOO_SMALL;
    *( ULONG* )buffer = ( property == DevicePropertyBusNumber ) ? pci->bus : ( ULONG )( pci->device << 16 | pci->func );
    return STATUS_SUCCESS;
}

static ULONG dk_bus_data( ULONG type, ULONG bus, ULONG slot, BYTE* data, ULONG offset, ULONG length, BOOL write )
{
    pciDev_t d;
    if( type != PCIConfiguration || bus > 255 || slot > 255 || offset >= 256 ) return 0;
    MemSet( &d, 0, sizeof( d ) );
    d.bus = ( uint8_t )bus;
    d.device = ( uint8_t )( slot & 31 );
    d.func = ( uint8_t )( slot >> 5 );
    length = MIN( length, 256 - offset );
    // 맞는 곳은 한 번에 읽고 쓴다: 바이트로 나누어 쓰면 값이 달라지는 레지스터가 있다
    for( ULONG done = 0 ; done < length ; )
    {
        ULONG at = offset + done, left = length - done;
        ULONG size = ( !( at & 3 ) && left >= 4 ) ? 4 : ( !( at & 1 ) && left >= 2 ) ? 2 : 1;
        DWORD value = 0;
        if( write )
        {
            MemCpy( &value, data + done, ( int )size );
            if( size == 4 ) pci_configWrite_dword( &d, ( uint8_t )at, value );
            else if( size == 2 ) pci_configWrite_word( &d, ( uint8_t )at, ( uint16_t )value );
            else pci_configWrite_byte( &d, ( uint8_t )at, ( uint8_t )value );
        }
        else
        {
            value = pci_configRead( &d, ( uint8_t )at, ( uint8_t )size );
            MemCpy( data + done, &value, ( int )size );
        }
        done += size;
    }
    return length;
}

static ULONG NTAPI dk_HalGetBusDataByOffset( ULONG type, ULONG bus, ULONG slot, PVOID buffer, ULONG offset, ULONG length )
{
    return dk_bus_data( type, bus, slot, ( BYTE* )buffer, offset, length, FALSE );
}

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

static unsigned dk_net_write( int index, char* buffer, unsigned length )
{
    unsigned sent = 0;
    LockForSpinLock( &gs_netLock );
    if( gs_adapters[ index ].alive )
        sent = gs_adapters[ index ].send( gs_adapters[ index ].context, buffer, length ) ? length : 0;
    UnlockForSpinLock( &gs_netLock );
    return sent;
}

/* netdev의 write에는 어느 장치인지 알려 주는 인자가 없다 */
static unsigned dk_net_write0( char* b, unsigned n ) { return dk_net_write( 0, b, n ); }
static unsigned dk_net_write1( char* b, unsigned n ) { return dk_net_write( 1, b, n ); }
static unsigned dk_net_write2( char* b, unsigned n ) { return dk_net_write( 2, b, n ); }
static unsigned dk_net_write3( char* b, unsigned n ) { return dk_net_write( 3, b, n ); }
static unsigned ( * const gs_netWrite[ DK_MAX_ADAPTERS ] )( char*, unsigned ) =
    { dk_net_write0, dk_net_write1, dk_net_write2, dk_net_write3 };
static unsigned dk_net_read( char* b, unsigned n ) { ( void )b; ( void )n; return 0; }

/* 선이 연결된 어댑터의 주소를 DHCP로 받는다 */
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

BOOL DriverKernel_OwnsNetwork( const void* netif )
{
    for( int i = 0 ; i < DK_MAX_ADAPTERS ; i++ )
        if( netif && gs_adapters[ i ].netif == netif ) return TRUE;
    return FALSE;
}

static void NTAPI dk_JgNetSetLink( PVOID adapter, BOOLEAN up )
{
    DK_ADAPTER* a = ( DK_ADAPTER* )adapter;
    if( !a || a->link == up ) return;
    a->tries = 0;
    a->needDhcp = up;
    a->link = up;
}

static PVOID NTAPI dk_JgNetRegisterAdapter( const UCHAR mac[ 6 ], PJG_NET_SEND send, PVOID context, BOOLEAN linkUp )
{
    DK_ADAPTER* a = NULL;
    BOOL known = FALSE;
    // 뽑았다가 다시 꽂은 장치는 전에 쓰던 이름(eth0 등)을 그대로 쓴다
    for( int i = 0 ; i < DK_MAX_ADAPTERS && !a ; i++ )
        if( gs_adapters[ i ].dev && !gs_adapters[ i ].alive && MemCmp( gs_adapters[ i ].dev->dev_addr, mac, 6 ) == 0 )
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
        MemCpy( address, mac, 6 );
        a->dev = netdev_create( address, dk_net_read, gs_netWrite[ a - gs_adapters ], 0 );
        if( !a->dev ) return NULL;
        a->netif = netif_findbyname( a->dev->name );
    }
    a->alive = TRUE;
    dk_JgNetSetLink( a, linkUp );
    if( !gs_dhcpTaskStarted )
    {
        gs_dhcpTaskStarted = TRUE;
        CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM, 0, 0, ( QWORD )dk_dhcp_task, TASK_LOADBALANCINGID );
    }
    return a;
}

static void NTAPI dk_JgNetUnregisterAdapter( PVOID adapter )
{
    DK_ADAPTER* a = ( DK_ADAPTER* )adapter;
    if( !a ) return;
    LockForSpinLock( &gs_netLock );                     // 보내는 중이면 끝나기를 기다린다
    a->alive = FALSE;
    a->link = FALSE;
    UnlockForSpinLock( &gs_netLock );
    netif_detach( a->netif );
}

static void NTAPI dk_JgNetIndicateReceive( PVOID adapter, const void* frame, ULONG length )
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

static void NTAPI dk_JgWlanUnregisterAdapter( PVOID adapter )
{
    DK_WLAN* w = ( DK_WLAN* )adapter;
    if( !w ) return;
    LockForSpinLock( &gs_wlanLock );
    w->alive = FALSE;
    UnlockForSpinLock( &gs_wlanLock );
    while( w->users > 0 ) Sleep( 1 );
}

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

static void NTAPI dk_JgWlanIndicateReceive( PVOID adapter, const void* frame, ULONG length, LONG rssi )
{
    DK_WLAN* w = ( DK_WLAN* )adapter;
    if( !w || !w->alive || !length || length > 16000 ) return;
    BYTE header[ 4 ] = { ( BYTE )length, ( BYTE )( length >> 8 ), ( BYTE )( rssi < -127 ? -127 : rssi > 0 ? 0 : rssi ), 0 };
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

static void dk_wlan_release( DK_WLAN* w ) { __sync_fetch_and_sub( &w->users, 1 ); }

BOOL DriverKernel_WlanGetInfo( DWORD index, DRIVER_WLAN_INFO* out )
{
    DK_WLAN* w = dk_wlan_acquire( index );
    if( !w ) return FALSE;
    MemSet( out, 0, sizeof( *out ) );
    MemCpy( out->mac, w->adapter.Mac, 6 );
    out->bands = w->adapter.Bands;
    out->streams = w->adapter.Streams;
    Inf_CopyText( out->name, w->name, sizeof( out->name ) );
    dk_wlan_release( w );
    return TRUE;
}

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

BOOL DriverKernel_WlanSend( DWORD index, const void* frame, DWORD length )
{
    DK_WLAN* w = dk_wlan_acquire( index );
    if( !w ) return FALSE;
    BOOL sent = w->adapter.Send( w->adapter.Context, frame, length ) ? TRUE : FALSE;
    dk_wlan_release( w );
    return sent;
}

/* 받은 프레임들을 링에 있던 모양 그대로 담는다. 돌려주는 값은 바이트 수, 어댑터가 없으면 -1 */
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
static NTSTATUS NTAPI dk_JgUsbGetDevice( DEVICE_OBJECT* pdo, JG_USB_DEVICE* info )
{
    usb_device_t* u = DriverManager_AcquireUsb( pdo );
    if( !u ) return STATUS_DEVICE_NOT_CONNECTED;
    MemSet( info, 0, sizeof( *info ) );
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

static NTSTATUS NTAPI dk_JgUsbControl( DEVICE_OBJECT* pdo, UCHAR requestType, UCHAR request, USHORT value, USHORT index,
                                       PVOID buffer, USHORT length )
{
    usb_device_t* u = DriverManager_AcquireUsb( pdo );
    if( !u ) return STATUS_DEVICE_NOT_CONNECTED;
    bool ok;
    if( !length )
        ok = usb_controlSet( u, requestType, request, BYTE2( value ), BYTE1( value ), index );
    else if( requestType & 0x80 )
        ok = usb_controlIn( u, buffer, requestType, request, BYTE2( value ), BYTE1( value ), index, length );
    else
        ok = usb_controlOut( u, buffer, requestType, request, BYTE2( value ), BYTE1( value ), index, length );
    usb_releaseDevice( u );
    return ok ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR;
}

/* UHCI는 한 번에 전송 하나만 한다. 받을 데이터를 오래 기다리면 그동안 보내지 못하므로 짧게 나누어 기다린다.
   나뉜 사이에 도착한 패킷은 이어 붙인다 */
static int dk_uhci_bulk_in( usb_device_t* u, usb_endpoint_t* ep, BYTE* buffer, ULONG length, ULONG timeoutMs )
{
    QWORD start = GetTickCount();
    ULONG at = 0;
    int empty = 0;
    while( at < length && !u->gone )
    {
        usb_transfer_t transfer;
        ULONG chunk = MIN( length - at, 2048 );
        MemSet( &transfer, 0, sizeof( transfer ) );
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
        if( c->type == EP_BULK && ( c->address & 0x0F ) == ( endpoint & 0x0F ) && ( c->dir == EP_IN ) == ( ( endpoint & 0x80 ) != 0 ) )
            ep = c;
    }
    if( ep && length && length <= 65536 )
    {
        int done;
        if( ( endpoint & 0x80 ) && u->port->type == &USB_UHCI )
            done = dk_uhci_bulk_in( u, ep, ( BYTE* )buffer, length, timeoutMs );
        else if( endpoint & 0x80 )
            done = usb_bulkIn( u, ep, buffer, length, timeoutMs );
        else
        {
            usb_transfer_t transfer;
            MemSet( &transfer, 0, sizeof( transfer ) );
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
#define DK_EXPORT( name ) { #name, ( void* )dk_##name }
static const struct { const char* name; void* function; } gs_ntExports[] = {
    DK_EXPORT( ExAllocatePoolWithTag ), DK_EXPORT( ExFreePoolWithTag ), DK_EXPORT( MmMapIoSpace ), DK_EXPORT( MmUnmapIoSpace ),
    DK_EXPORT( MmAllocateContiguousMemory ), DK_EXPORT( MmFreeContiguousMemory ), DK_EXPORT( MmGetPhysicalAddress ),
    DK_EXPORT( memcpy ), { "memmove", ( void* )dk_memcpy }, DK_EXPORT( memset ), DK_EXPORT( DbgPrint ), DK_EXPORT( RtlInitUnicodeString ),
    DK_EXPORT( KeInitializeDpc ), DK_EXPORT( KeInsertQueueDpc ), DK_EXPORT( KeFlushQueuedDpcs ),
    DK_EXPORT( KeAcquireSpinLockRaiseToDpc ), DK_EXPORT( KeReleaseSpinLock ),
    DK_EXPORT( IoConnectInterrupt ), DK_EXPORT( IoDisconnectInterrupt ),
    DK_EXPORT( KeInitializeEvent ), DK_EXPORT( KeSetEvent ), DK_EXPORT( KeClearEvent ), DK_EXPORT( KeWaitForSingleObject ),
    DK_EXPORT( KeDelayExecutionThread ), DK_EXPORT( KeStallExecutionProcessor ), DK_EXPORT( KeQueryPerformanceCounter ),
    DK_EXPORT( IoGetDeviceProperty ), DK_EXPORT( HalGetBusDataByOffset ), DK_EXPORT( HalSetBusDataByOffset ),
    DK_EXPORT( PsCreateSystemThread ), DK_EXPORT( PsTerminateSystemThread ),
    DK_EXPORT( ObReferenceObjectByHandle ), DK_EXPORT( ObfDereferenceObject ), DK_EXPORT( ZwClose ),
    DK_EXPORT( IoCreateDevice ), DK_EXPORT( IoDeleteDevice ), DK_EXPORT( IoAttachDeviceToDeviceStack ), DK_EXPORT( IoDetachDevice ),
    DK_EXPORT( IofCallDriver ), DK_EXPORT( IofCompleteRequest ),
}, gs_jgExports[] = {
    DK_EXPORT( JgNetRegisterAdapter ), DK_EXPORT( JgNetUnregisterAdapter ), DK_EXPORT( JgNetIndicateReceive ), DK_EXPORT( JgNetSetLink ),
    DK_EXPORT( JgWlanRegisterAdapter ), DK_EXPORT( JgWlanUnregisterAdapter ), DK_EXPORT( JgWlanIndicateReceive ),
    DK_EXPORT( JgUsbGetDevice ), DK_EXPORT( JgUsbGetEndpoint ), DK_EXPORT( JgUsbControl ), DK_EXPORT( JgUsbBulk ),
};

static void* dk_find_export( const char* module, const char* name )
{
    if( Inf_CompareText( module, "ntoskrnl.exe" ) == 0 || Inf_CompareText( module, "hal.dll" ) == 0 )
    {
        for( unsigned i = 0 ; i < sizeof( gs_ntExports ) / sizeof( gs_ntExports[ 0 ] ) ; i++ )
            if( strcmp( gs_ntExports[ i ].name, name ) == 0 ) return gs_ntExports[ i ].function;
    }
    else if( Inf_CompareText( module, "jgos.sys" ) == 0 )
        for( unsigned i = 0 ; i < sizeof( gs_jgExports ) / sizeof( gs_jgExports[ 0 ] ) ; i++ )
            if( strcmp( gs_jgExports[ i ].name, name ) == 0 ) return gs_jgExports[ i ].function;
    return NULL;
}

/* ---------------------------------------------------------------------------
 * .sys 적재
 * ------------------------------------------------------------------------- */
/* 오류가 있으면 이유를, 없으면 NULL을 돌려준다 */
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
    BYTE* base = ( BYTE* )( ( ( QWORD )image->raw + 0xFFF ) & ~0xFFFULL );
    image->size = size;
    MemSet( base, 0, ( int )size );
    MemCpy( base, file, ( int )nt->OptionalHeader.SizeOfHeaders );
    const IMAGE_SECTION_HEADER* section = ( const IMAGE_SECTION_HEADER* )( file + table );
    for( int i = 0 ; i < nt->FileHeader.NumberOfSections ; i++, section++ )
    {
        if( !section->SizeOfRawData ) continue;
        if( ( QWORD )section->PointerToRawData + section->SizeOfRawData > fileSize ||
            ( QWORD )section->VirtualAddress + section->SizeOfRawData > size )
            return "damaged file (truncated)";
        MemCpy( base + section->VirtualAddress, file + section->PointerToRawData, ( int )section->SizeOfRawData );
    }

    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[ IMAGE_DIRECTORY_ENTRY_BASERELOC ];
    QWORD delta = ( QWORD )base - nt->OptionalHeader.ImageBase;
    if( dir.Size && ( QWORD )dir.VirtualAddress + dir.Size > size ) return "damaged file (relocations)";
    if( !dir.Size && ( nt->FileHeader.Characteristics & 1 ) ) return "cannot be moved in memory (no relocations)";
    for( DWORD offset = 0 ; offset + sizeof( IMAGE_BASE_RELOCATION ) <= dir.Size ; )
    {
        const IMAGE_BASE_RELOCATION* block = ( const IMAGE_BASE_RELOCATION* )( base + dir.VirtualAddress + offset );
        if( block->SizeOfBlock < sizeof( *block ) || offset + block->SizeOfBlock > dir.Size ) return "damaged file (relocations)";
        const WORD* entry = ( const WORD* )( block + 1 );
        for( DWORD k = 0 ; k < ( block->SizeOfBlock - sizeof( *block ) ) / 2 ; k++ )
        {
            QWORD target = ( QWORD )block->VirtualAddress + ( entry[ k ] & 0xFFF );
            if( ( entry[ k ] >> 12 ) == IMAGE_REL_BASED_ABSOLUTE ) continue;
            if( ( entry[ k ] >> 12 ) != IMAGE_REL_BASED_DIR64 || target + 8 > size ) return "damaged file (relocations)";
            *( QWORD* )( base + target ) += delta;
        }
        offset += block->SizeOfBlock;
    }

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
            const char* symbol = ( import >> 63 ) ? NULL : Win32_PEString( base, size, import + 2 );
            void* function = symbol ? dk_find_export( module, symbol ) : NULL;
            if( !function )
            {
                char part[ 64 ];
                Inf_CopyText( part, module, 24 );
                int n = SPrintf( missing, "needs %s!", part );
                Inf_CopyText( part, symbol ? symbol : "(ordinal)", 60 );
                SPrintf( missing + n, "%s, which JG OS does not have", part );
                return missing;
            }
            *( void** )( base + slots ) = function;
        }
    }
    image->base = base;                                 // 이제부터 주소로 이 드라이버를 찾을 수 있다
    return NULL;
}

static void dk_free_image( DRIVER_IMAGE* image )
{
    void* raw = image->raw;
    image->base = NULL;
    image->raw = NULL;
    image->used = FALSE;
    if( raw ) FreeMemory( raw );
}

static void dk_wide( WCHAR* out, int capacity, const char* prefix, const char* text )
{
    int n = 0;
    while( *prefix && n < capacity - 1 ) out[ n++ ] = ( BYTE )*prefix++;
    while( *text && n < capacity - 1 ) out[ n++ ] = ( BYTE )*text++;
    out[ n ] = 0;
}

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
        MemSet( image, 0, sizeof( *image ) );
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
        SPrintf( text, "%s: %s", name, error );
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
    NTSTATUS result = object->DriverInit( object, &registry );
    if( !NT_SUCCESS( result ) )
    {
        status->problem = DRIVER_PROBLEM_ENTRY;
        status->ntStatus = ( DWORD )result;
        SPrintf( status->detail, "DriverEntry failed (0x%X)", ( DWORD )result );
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

/* 마지막 장치가 없어지면 메모리에서 내린다. 스레드나 장치 객체가 남아 있으면 내리지 않는다 */
void DriverKernel_Release( DRIVER_IMAGE* image )
{
    if( !image || --image->users > 0 ) return;
    dk_KeFlushQueuedDpcs();
    if( image->threads == 0 && !image->object.DeviceObject )
    {
        if( image->object.DriverUnload ) image->object.DriverUnload( &image->object );
        else if( image->extension.AddDevice )
        {
            DebugLog_Write( "DRIVER", "KEEP %s (no DriverUnload)", image->name );
            return;
        }
        DebugLog_Write( "DRIVER", "UNLOAD %s", image->name );
        dk_free_image( image );
    }
    else
        DebugLog_Write( "DRIVER", "KEEP %s threads=%d", image->name, image->threads );
}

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
}
