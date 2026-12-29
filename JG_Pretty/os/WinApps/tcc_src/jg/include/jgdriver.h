/*
 * jgdriver.h - a small frame for a driver file (.sys) of JG OS
 *
 * The frame does the Windows part (DriverEntry, AddDevice, start, remove). A driver only has:
 *
 *     #include <jgdriver.h>
 *     typedef struct { JGDEV dev; ... } CARD;                 // JGDEV must be first; the rest starts as 0
 *     static NTSTATUS start( JGDEV* d ) { CARD* c = ( CARD* )d; ... return STATUS_SUCCESS; }
 *     static void     stop( JGDEV* d )  { ... }               // also called after start() failed: undo only what was done
 *     JG_DRIVER( sizeof( CARD ), start, stop )
 *
 * Build:   tcc -Wl,-subsystem=native card.c -o card.sys
 * Rules:   no float or double (interrupts do not save those registers), no functions of the C library except memcpy and memset,
 *          every wait has an end, start() returns an error instead of waiting for a device that does not answer.
 *          An interrupt routine and a DPC must not wait, must not allocate memory and must not print much.
 * stop() must first silence the device, then unregister (JgDisplayUnregisterAdapter...), then devInterruptOff(), then free memory.
 */
#ifndef JGDRIVER_H
#define JGDRIVER_H

#include "DriverKit.h"

typedef struct
{
    ULONG            size;              /* bytes, 0: this BAR is not there */
    USHORT           port;              /* an I/O BAR: its first port (devIn8...) */
    volatile UCHAR*  memory;            /* a memory BAR: its address, not cached (devRead32...) */
    PHYSICAL_ADDRESS physical;
} JGBAR;

typedef struct
{
    DEVICE_OBJECT  *self, *pdo, *lower;
    USHORT          vendor, device;     /* PCI only */
    UCHAR           revision;
    JGBAR           bar[ 6 ];           /* PCI: the same numbers as in the data sheet */
    ULONG           irq;                /* ~0: none */
    volatile BOOLEAN stopping;
    PVOID           interrupt;
    KDPC            dpc;
    KEVENT          stop;
    PVOID           thread[ 4 ];
    BOOLEAN         started;
} JGDEV;

#define LOG( ... )          DbgPrint( __VA_ARGS__ )     /* a line in the system log: %d %u %x %s %llx, and "\n" at the end */

/* ------------------------------------------------------- registers of the device */
#define devRead8( b, o )        ( *( volatile UCHAR*  )( ( b ).memory + ( o ) ) )
#define devRead16( b, o )       ( *( volatile USHORT* )( ( b ).memory + ( o ) ) )
#define devRead32( b, o )       ( *( volatile ULONG*  )( ( b ).memory + ( o ) ) )
#define devWrite8( b, o, v )    ( *( volatile UCHAR*  )( ( b ).memory + ( o ) ) = ( UCHAR )( v ) )
#define devWrite16( b, o, v )   ( *( volatile USHORT* )( ( b ).memory + ( o ) ) = ( USHORT )( v ) )
#define devWrite32( b, o, v )   ( *( volatile ULONG*  )( ( b ).memory + ( o ) ) = ( ULONG )( v ) )
#define devIn8( b, o )          READ_PORT_UCHAR(  ( USHORT )( ( b ).port + ( o ) ) )
#define devIn16( b, o )         READ_PORT_USHORT( ( USHORT )( ( b ).port + ( o ) ) )
#define devIn32( b, o )         READ_PORT_ULONG(  ( USHORT )( ( b ).port + ( o ) ) )
#define devOut8( b, o, v )      WRITE_PORT_UCHAR(  ( USHORT )( ( b ).port + ( o ) ), ( UCHAR )( v ) )
#define devOut16( b, o, v )     WRITE_PORT_USHORT( ( USHORT )( ( b ).port + ( o ) ), ( USHORT )( v ) )
#define devOut32( b, o, v )     WRITE_PORT_ULONG(  ( USHORT )( ( b ).port + ( o ) ), ( ULONG )( v ) )
#define devBarrier()            __asm__ volatile( "mfence" )    /* everything written before is seen by the device before what comes after */

static ULONG devConfig( JGDEV* d, ULONG offset, ULONG bytes )   /* PCI configuration space: 1, 2 or 4 bytes */
{
    ULONG v = 0;
    JgPciReadConfig( d->pdo, offset, &v, bytes );
    return v;
}

/* --------------------------------------------------------------------- waiting */
static void devSleep( ULONG ms )                                /* only in start(), stop(), threads and callbacks that may wait */
{
    LARGE_INTEGER t;
    t.QuadPart = -( LONGLONG )ms * 10000;
    KeDelayExecutionThread( KernelMode, FALSE, &t );
}

static ULONGLONG devTime( void )                                /* milliseconds, everywhere */
{
    LARGE_INTEGER f, n = KeQueryPerformanceCounter( &f );
    return ( ULONGLONG )n.QuadPart / ( ( ULONGLONG )f.QuadPart / 1000 );
}

static BOOLEAN devWaitStop( JGDEV* d, ULONG ms )                /* for threads: sleeps; TRUE when the thread must end now */
{
    LARGE_INTEGER t;
    t.QuadPart = -( LONGLONG )ms * 10000;
    return KeWaitForSingleObject( &d->stop, Executive, KernelMode, FALSE, &t ) == STATUS_SUCCESS;
}

/* ---------------------------------------------------------------------- memory */
static PVOID devAlloc( SIZE_T bytes )                           /* starts as 0, 16 byte steps; devFree() */
{
    PVOID p = ExAllocatePoolWithTag( NonPagedPool, bytes, 0x4A474456 );
    if( p ) memset( p, 0, bytes );
    return p;
}
static void devFree( PVOID p ) { if( p ) ExFreePoolWithTag( p, 0x4A474456 ); }

/* Memory for the device: in one piece, below 4GB, starts at a page (4096), filled with 0. *physical is what the device gets */
static PVOID devAllocDma( SIZE_T bytes, ULONGLONG* physical )
{
    PHYSICAL_ADDRESS top;
    top.QuadPart = 0xFFFFFFFFLL;
    PVOID p = MmAllocateContiguousMemory( ( bytes + 4095 ) & ~( SIZE_T )4095, top );
    if( !p ) return NULL;
    memset( p, 0, bytes );
    *physical = ( ULONGLONG )MmGetPhysicalAddress( p ).QuadPart;
    return p;
}
static void devFreeDma( PVOID p ) { if( p ) MmFreeContiguousMemory( p ); }

/* ------------------------------------------------------------------- interrupt */
/* isr: returns FALSE when the interrupt is not from this device (the line is shared), else silences it, calls
 *      KeInsertQueueDpc( &d->dpc, NULL, NULL ) and returns TRUE.   static BOOLEAN NTAPI isr( PVOID interrupt, PVOID d )
 * dpc: the work after that, may be NULL.   static void NTAPI dpc( KDPC* dpc, PVOID d, PVOID a, PVOID b )
 * FALSE: the device has no interrupt; use a thread that looks at the device */
static BOOLEAN devInterrupt( JGDEV* d, PKSERVICE_ROUTINE isr, PKDEFERRED_ROUTINE dpc )
{
    if( dpc ) KeInitializeDpc( &d->dpc, dpc, d );
    if( d->irq == ~0U || d->interrupt ) return FALSE;
    if( !NT_SUCCESS( IoConnectInterrupt( &d->interrupt, isr, d, NULL, d->irq, ( KIRQL )d->irq, ( KIRQL )d->irq,
                                         LevelSensitive, TRUE, 1, FALSE ) ) ) d->interrupt = NULL;
    return d->interrupt != NULL;
}
static void devInterruptOff( JGDEV* d )
{
    if( d->interrupt ) IoDisconnectInterrupt( d->interrupt );
    d->interrupt = NULL;
    KeFlushQueuedDpcs();
}

/* --------------------------------------------------------------------- threads */
/* static void NTAPI work( PVOID d ) { while( !devWaitStop( d, 10 ) ) { ... } }   At most 4. They end before stop() is called */
static BOOLEAN devThread( JGDEV* d, PKSTART_ROUTINE routine )
{
    HANDLE h;
    for( int i = 0 ; i < 4 ; i++ )
    {
        if( d->thread[ i ] ) continue;
        if( !NT_SUCCESS( PsCreateSystemThread( &h, 0, NULL, NULL, NULL, routine, d ) ) ) return FALSE;
        ObReferenceObjectByHandle( h, 0, NULL, KernelMode, &d->thread[ i ], NULL );
        ZwClose( h );
        return TRUE;
    }
    return FALSE;
}

/* ------------------------------------------------ the frame; nothing to change here */
static const ULONG jg_size;
static NTSTATUS ( *const jg_start )( JGDEV* d );
static void     ( *const jg_stop )( JGDEV* d );
#define JG_DRIVER( size, start, stop ) \
    static const ULONG jg_size = size; \
    static NTSTATUS ( *const jg_start )( JGDEV* d ) = start; \
    static void     ( *const jg_stop )( JGDEV* d ) = stop;

static void jg_end( JGDEV* d )
{
    if( !d->started ) return;
    d->started = FALSE;
    d->stopping = TRUE;
    KeSetEvent( &d->stop, 0, FALSE );
    for( int i = 0 ; i < 4 ; i++ )
    {
        if( !d->thread[ i ] ) continue;
        KeWaitForSingleObject( d->thread[ i ], Executive, KernelMode, FALSE, NULL );
        ObDereferenceObject( d->thread[ i ] );
        d->thread[ i ] = NULL;
    }
    jg_stop( d );
    devInterruptOff( d );
}

static NTSTATUS jg_begin( JGDEV* d, const CM_RESOURCE_LIST* list )
{
    NTSTATUS status;
    d->irq = ~0U;
    d->stopping = FALSE;
    memset( d->bar, 0, sizeof( d->bar ) );
    KeClearEvent( &d->stop );
    for( ULONG i = 0 ; list && i < list->PartialCount ; i++ )
    {
        const CM_PARTIAL_RESOURCE_DESCRIPTOR* r = &list->Partial[ i ];
        if( r->Type == CmResourceTypeInterrupt ) { d->irq = r->u.Interrupt.Vector; continue; }
        BOOLEAN io = r->Type == CmResourceTypePort;
        for( int b = 0 ; b < 6 ; b++ )
        {
            ULONG low = devConfig( d, 0x10 + b * 4, 4 );
            ULONGLONG at = io ? low & ~3U : low & ~15U;
            if( ( low & 1 ) != io ) continue;
            if( !io && ( low & 6 ) == 4 && b < 5 ) at |= ( ULONGLONG )devConfig( d, 0x14 + b * 4, 4 ) << 32;
            if( at == ( ULONGLONG )r->u.Memory.Start.QuadPart )
            {
                d->bar[ b ].size = r->u.Memory.Length;
                d->bar[ b ].physical = r->u.Memory.Start;
                if( io ) d->bar[ b ].port = ( USHORT )at;
                else d->bar[ b ].memory = ( volatile UCHAR* )MmMapIoSpace( r->u.Memory.Start, r->u.Memory.Length, MmNonCached );
                break;
            }
            if( !io && ( low & 6 ) == 4 ) b++;
        }
    }
    d->vendor = ( USHORT )devConfig( d, 0, 2 );
    d->device = ( USHORT )devConfig( d, 2, 2 );
    d->revision = ( UCHAR )devConfig( d, 8, 1 );
    d->started = TRUE;
    status = jg_start( d );
    if( !NT_SUCCESS( status ) ) jg_end( d );
    return status;
}

static NTSTATUS NTAPI jg_lower_done( DEVICE_OBJECT* device, IRP* irp, PVOID event )
{
    KeSetEvent( ( KEVENT* )event, 0, FALSE );
    return STATUS_MORE_PROCESSING_REQUIRED;
}
static NTSTATUS NTAPI jg_pass( DEVICE_OBJECT* device, IRP* irp )
{
    IoSkipCurrentIrpStackLocation( irp );
    return IoCallDriver( ( ( JGDEV* )device->DeviceExtension )->lower, irp );
}

static NTSTATUS NTAPI jg_pnp( DEVICE_OBJECT* device, IRP* irp )
{
    JGDEV* d = ( JGDEV* )device->DeviceExtension;
    IO_STACK_LOCATION* s = IoGetCurrentIrpStackLocation( irp );
    KEVENT event;
    NTSTATUS status;
    switch( s->MinorFunction )
    {
    case IRP_MN_START_DEVICE:                       /* the bus switches the device on first */
        KeInitializeEvent( &event, NotificationEvent, FALSE );
        IoCopyCurrentIrpStackLocationToNext( irp );
        IoSetCompletionRoutine( irp, jg_lower_done, &event, TRUE, TRUE, TRUE );
        status = IoCallDriver( d->lower, irp );
        if( status == STATUS_PENDING ) KeWaitForSingleObject( &event, Executive, KernelMode, FALSE, NULL );
        status = irp->IoStatus.u.Status;
        if( NT_SUCCESS( status ) ) status = jg_begin( d, s->Parameters.StartDevice.AllocatedResourcesTranslated );
        irp->IoStatus.u.Status = status;
        IoCompleteRequest( irp, 0 );
        return status;
    case IRP_MN_SURPRISE_REMOVAL:
    case IRP_MN_STOP_DEVICE:
        jg_end( d );
        irp->IoStatus.u.Status = STATUS_SUCCESS;
        return jg_pass( device, irp );
    case IRP_MN_REMOVE_DEVICE:
        jg_end( d );
        irp->IoStatus.u.Status = STATUS_SUCCESS;
        status = jg_pass( device, irp );
        IoDetachDevice( d->lower );
        IoDeleteDevice( device );
        return status;
    case IRP_MN_QUERY_REMOVE_DEVICE:
    case IRP_MN_QUERY_STOP_DEVICE:
        irp->IoStatus.u.Status = STATUS_SUCCESS;
        return jg_pass( device, irp );
    }
    return jg_pass( device, irp );
}

static NTSTATUS NTAPI jg_add( DRIVER_OBJECT* driver, DEVICE_OBJECT* pdo )
{
    DEVICE_OBJECT* device;
    NTSTATUS status = IoCreateDevice( driver, jg_size, NULL, FILE_DEVICE_UNKNOWN, 0, FALSE, &device );
    if( !NT_SUCCESS( status ) ) return status;
    JGDEV* d = ( JGDEV* )device->DeviceExtension;
    d->self = device;
    d->pdo = pdo;
    KeInitializeEvent( &d->stop, NotificationEvent, FALSE );
    d->lower = IoAttachDeviceToDeviceStack( device, pdo );
    if( !d->lower )
    {
        IoDeleteDevice( device );
        return STATUS_NO_SUCH_DEVICE;
    }
    device->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static void NTAPI jg_unload( DRIVER_OBJECT* driver ) {}

NTSTATUS NTAPI DriverEntry( DRIVER_OBJECT* driver, UNICODE_STRING* registry )
{
    driver->DriverExtension->AddDevice = jg_add;
    driver->DriverUnload = jg_unload;
    driver->MajorFunction[ IRP_MJ_PNP ] = jg_pnp;
    driver->MajorFunction[ IRP_MJ_POWER ] = jg_pass;
    driver->MajorFunction[ IRP_MJ_SYSTEM_CONTROL ] = jg_pass;
    return STATUS_SUCCESS;
}
#endif
