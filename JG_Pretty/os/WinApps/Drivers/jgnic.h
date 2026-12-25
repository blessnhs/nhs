/*
 * jgnic.h - 네트워크 어댑터 드라이버(.sys)의 공통 부분
 *
 * 드라이버는 Windows의 WDM 방식으로 동작한다:
 *   DriverEntry -> AddDevice -> IRP_MN_START_DEVICE -> ... -> IRP_MN_REMOVE_DEVICE -> DriverUnload
 * 카드마다 다른 부분은 이 파일을 포함한 .c가 Card로 시작하는 함수로 만든다.
 */

#ifndef JGNIC_H
#define JGNIC_H

/* 인터럽트 처리 함수는 XMM 레지스터를 저장하지 않으므로 컴파일러가 쓰지 못하게 한다.
   이 파일을 포함한 .c의 끝에 #pragma clang attribute pop이 있어야 한다 */
#pragma clang attribute push( __attribute__(( target( "no-sse" ) )), apply_to = function )
#include "../../Kernel/64bit/source/DriverKit.h"

typedef struct
{
    DEVICE_OBJECT  *self, *pdo, *lower;
    PVOID           adapter;            /* JgNetRegisterAdapter() */
    PVOID           interrupt;
    KDPC            dpc;
    KEVENT          stop;               /* 스레드에게 끝내라고 알린다 */
    PVOID           thread[ 2 ];
    BOOLEAN         running;
    UCHAR           mac[ 6 ];
    /* 장치의 자원 */
    USHORT          port;
    volatile UCHAR* memory;
    ULONG           irq;                /* 없으면 ~0 */
} NIC;

/* 카드마다 만드는 부분 */
static const ULONG CardExtensionSize;   /* NIC로 시작하는 구조체의 크기 */
static NTSTATUS CardStart( NIC* nic );  /* 카드를 켜고 nic->mac을 채운다 */
static BOOLEAN  CardLinkUp( NIC* nic );
static NTSTATUS CardRun( NIC* nic );    /* 어댑터를 등록한 다음: NicThread()로 스레드를 만든다 */
static void     CardStop( NIC* nic );   /* 카드를 끄고 메모리를 돌려준다. 여러 번 불릴 수 있다 */
static BOOLEAN NTAPI CardSend( PVOID context, const void* frame, ULONG length );
static BOOLEAN NTAPI CardInterrupt( PVOID interrupt, PVOID context );
static void NTAPI    CardDpc( KDPC* dpc, PVOID context, PVOID arg1, PVOID arg2 );

/* 끝낼 때까지 ms 동안 기다린다. 끝내야 하면 TRUE */
static BOOLEAN NicWaitStop( NIC* nic, ULONG ms )
{
    LARGE_INTEGER timeout;
    timeout.QuadPart = -( LONGLONG )ms * 10000;
    return KeWaitForSingleObject( &nic->stop, Executive, KernelMode, FALSE, &timeout ) == STATUS_SUCCESS;
}

static NTSTATUS NicThread( NIC* nic, PKSTART_ROUTINE routine )
{
    HANDLE handle;
    int i = nic->thread[ 0 ] ? 1 : 0;
    NTSTATUS status = PsCreateSystemThread( &handle, 0, NULL, NULL, NULL, routine, nic );
    if( !NT_SUCCESS( status ) ) return status;
    ObReferenceObjectByHandle( handle, 0, NULL, KernelMode, &nic->thread[ i ], NULL );
    ZwClose( handle );
    return STATUS_SUCCESS;
}

static void NicStop( NIC* nic )
{
    int i;
    nic->running = FALSE;
    KeSetEvent( &nic->stop, 0, FALSE );
    for( i = 0 ; i < 2 ; i++ )
    {
        if( !nic->thread[ i ] ) continue;
        KeWaitForSingleObject( nic->thread[ i ], Executive, KernelMode, FALSE, NULL );
        ObDereferenceObject( nic->thread[ i ] );
        nic->thread[ i ] = NULL;
    }
    if( nic->adapter ) JgNetUnregisterAdapter( nic->adapter );      /* 이제 CardSend가 불리지 않는다 */
    nic->adapter = NULL;
    if( nic->interrupt ) IoDisconnectInterrupt( nic->interrupt );
    nic->interrupt = NULL;
    KeFlushQueuedDpcs();
    CardStop( nic );
}

static NTSTATUS NicStart( NIC* nic, const CM_RESOURCE_LIST* list )
{
    ULONG i;
    NTSTATUS status;
    nic->irq = ~0U;
    for( i = 0 ; list && i < list->PartialCount ; i++ )
    {
        const CM_PARTIAL_RESOURCE_DESCRIPTOR* r = &list->Partial[ i ];
        if( r->Type == CmResourceTypePort && !nic->port ) nic->port = ( USHORT )r->u.Port.Start.QuadPart;
        else if( r->Type == CmResourceTypeMemory && !nic->memory )
            nic->memory = ( volatile UCHAR* )MmMapIoSpace( r->u.Memory.Start, r->u.Memory.Length, MmNonCached );
        else if( r->Type == CmResourceTypeInterrupt ) nic->irq = r->u.Interrupt.Vector;
    }
    KeClearEvent( &nic->stop );
    KeInitializeDpc( &nic->dpc, CardDpc, nic );
    status = CardStart( nic );
    if( NT_SUCCESS( status ) )
    {
        nic->running = TRUE;
        nic->adapter = JgNetRegisterAdapter( nic->mac, CardSend, nic, CardLinkUp( nic ) );
        if( !nic->adapter ) status = STATUS_INSUFFICIENT_RESOURCES;
    }
    if( NT_SUCCESS( status ) && nic->irq != ~0U &&
        !NT_SUCCESS( IoConnectInterrupt( &nic->interrupt, CardInterrupt, nic, NULL, nic->irq, ( KIRQL )nic->irq, ( KIRQL )nic->irq,
                                         LevelSensitive, TRUE, 1, FALSE ) ) )
        nic->interrupt = NULL;                      /* 인터럽트 없이도 스레드가 카드를 살핀다 */
    if( NT_SUCCESS( status ) ) status = CardRun( nic );
    if( !NT_SUCCESS( status ) ) NicStop( nic );
    return status;
}

static NTSTATUS NTAPI NicStarted( DEVICE_OBJECT* device, IRP* irp, PVOID event )
{
    ( void )device; ( void )irp;
    KeSetEvent( ( KEVENT* )event, 0, FALSE );
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS NTAPI NicPassDown( DEVICE_OBJECT* device, IRP* irp )
{
    IoSkipCurrentIrpStackLocation( irp );
    return IoCallDriver( ( ( NIC* )device->DeviceExtension )->lower, irp );
}

static NTSTATUS NTAPI NicPnp( DEVICE_OBJECT* device, IRP* irp )
{
    NIC* nic = ( NIC* )device->DeviceExtension;
    IO_STACK_LOCATION* s = IoGetCurrentIrpStackLocation( irp );
    KEVENT event;
    NTSTATUS status;
    switch( s->MinorFunction )
    {
    case IRP_MN_START_DEVICE:                       /* 아래의 버스 드라이버가 먼저 장치를 켠다 */
        KeInitializeEvent( &event, NotificationEvent, FALSE );
        IoCopyCurrentIrpStackLocationToNext( irp );
        IoSetCompletionRoutine( irp, NicStarted, &event, TRUE, TRUE, TRUE );
        status = IoCallDriver( nic->lower, irp );
        if( status == STATUS_PENDING ) KeWaitForSingleObject( &event, Executive, KernelMode, FALSE, NULL );
        status = irp->IoStatus.u.Status;
        if( NT_SUCCESS( status ) ) status = NicStart( nic, s->Parameters.StartDevice.AllocatedResourcesTranslated );
        irp->IoStatus.u.Status = status;
        IoCompleteRequest( irp, 0 );
        return status;
    case IRP_MN_SURPRISE_REMOVAL:
    case IRP_MN_STOP_DEVICE:
        NicStop( nic );
        irp->IoStatus.u.Status = STATUS_SUCCESS;
        return NicPassDown( device, irp );
    case IRP_MN_REMOVE_DEVICE:
        NicStop( nic );
        irp->IoStatus.u.Status = STATUS_SUCCESS;
        status = NicPassDown( device, irp );
        IoDetachDevice( nic->lower );
        IoDeleteDevice( device );
        return status;
    case IRP_MN_QUERY_REMOVE_DEVICE:
    case IRP_MN_QUERY_STOP_DEVICE:
        irp->IoStatus.u.Status = STATUS_SUCCESS;
        return NicPassDown( device, irp );
    }
    return NicPassDown( device, irp );
}

static NTSTATUS NTAPI NicAddDevice( DRIVER_OBJECT* driver, DEVICE_OBJECT* pdo )
{
    DEVICE_OBJECT* device;
    NTSTATUS status = IoCreateDevice( driver, CardExtensionSize, NULL, FILE_DEVICE_NETWORK, 0, FALSE, &device );
    if( !NT_SUCCESS( status ) ) return status;
    NIC* nic = ( NIC* )device->DeviceExtension;     /* 0으로 채워져 있다 */
    nic->self = device;
    nic->pdo = pdo;
    KeInitializeEvent( &nic->stop, NotificationEvent, FALSE );
    nic->lower = IoAttachDeviceToDeviceStack( device, pdo );
    if( !nic->lower )
    {
        IoDeleteDevice( device );
        return STATUS_NO_SUCH_DEVICE;
    }
    device->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static void NTAPI NicUnload( DRIVER_OBJECT* driver ) { ( void )driver; }

NTSTATUS NTAPI DriverEntry( DRIVER_OBJECT* driver, UNICODE_STRING* registryPath )
{
    ( void )registryPath;
    driver->DriverExtension->AddDevice = NicAddDevice;
    driver->DriverUnload = NicUnload;
    driver->MajorFunction[ IRP_MJ_PNP ] = NicPnp;
    driver->MajorFunction[ IRP_MJ_POWER ] = NicPassDown;
    driver->MajorFunction[ IRP_MJ_SYSTEM_CONTROL ] = NicPassDown;
    return STATUS_SUCCESS;
}

#endif /* JGNIC_H */
