/*
 * virtblk.c - example: a disk (virtio-blk of QEMU, PCI 1AF4:1042 and 1AF4:1001)
 *
 * Shows: JgDiskRegister(). The kernel calls read and write one at a time, on a thread that may wait.
 */
#include "virtio.h"

#define CHUNK   ( 64 * 1024 )               /* through memory of this driver: the buffer of the caller may lie anywhere */

typedef struct
{
    JGDEV     dev;
    VIRTIO    v;
    VQUEUE    q;
    KEVENT    done;
    UCHAR*    data;                         /* CHUNK bytes, then the request (16) and the answer (1) */
    ULONGLONG physical;
    PVOID     disk;
} CARD;

static BOOLEAN NTAPI isr( PVOID interrupt, PVOID context )
{
    CARD* c = ( CARD* )context;
    if( !( *c->v.isr & 1 ) ) return FALSE;  /* reading it also silences the device */
    KeInsertQueueDpc( &c->dev.dpc, NULL, NULL );
    return TRUE;
}
static void NTAPI dpc( KDPC* k, PVOID context, PVOID a, PVOID b ) { KeSetEvent( &( ( CARD* )context )->done, 0, FALSE ); }

static NTSTATUS transfer( CARD* c, ULONGLONG sector, ULONG bytes, BOOLEAN write )
{
    struct { ULONG kind, zero; ULONGLONG sector; } *request = ( void* )( c->data + CHUNK );
    volatile UCHAR* answer = c->data + CHUNK + 16;
    VDESC* d = c->q.ring->desc;
    LARGE_INTEGER wait;
    request->kind = write;
    request->zero = 0;
    request->sector = sector;
    *answer = 0xFF;
    d[ 0 ].address = c->physical + CHUNK;      d[ 0 ].length = 16;    d[ 0 ].flags = 1;               d[ 0 ].next = 1;
    d[ 1 ].address = c->physical;              d[ 1 ].length = bytes; d[ 1 ].flags = write ? 1 : 3;   d[ 1 ].next = 2;
    d[ 2 ].address = c->physical + CHUNK + 16; d[ 2 ].length = 1;     d[ 2 ].flags = 2;               d[ 2 ].next = 0;
    KeClearEvent( &c->done );
    virtio_give( &c->q, 0 );
    *c->q.bell = 0;
    wait.QuadPart = -100000;                /* 10 ms: works without an interrupt too, only slower */
    for( ULONGLONG start = devTime() ; virtio_take( &c->q, NULL ) < 0 ; )
    {
        if( devTime() - start > 10000 ) return STATUS_IO_TIMEOUT;
        KeWaitForSingleObject( &c->done, Executive, KernelMode, FALSE, &wait );
        KeClearEvent( &c->done );
    }
    return *answer == 0 ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR;
}

static NTSTATUS NTAPI read( PVOID context, ULONGLONG sector, ULONG count, PVOID buffer )
{
    CARD* c = ( CARD* )context;
    for( UCHAR* to = ( UCHAR* )buffer ; count ; )
    {
        ULONG n = count > CHUNK / 512 ? CHUNK / 512 : count;
        NTSTATUS s = transfer( c, sector, n * 512, FALSE );
        if( !NT_SUCCESS( s ) ) return s;
        memcpy( to, c->data, n * 512 );
        to += n * 512; sector += n; count -= n;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI write( PVOID context, ULONGLONG sector, ULONG count, const void* buffer )
{
    CARD* c = ( CARD* )context;
    for( const UCHAR* from = ( const UCHAR* )buffer ; count ; )
    {
        ULONG n = count > CHUNK / 512 ? CHUNK / 512 : count;
        memcpy( c->data, from, n * 512 );
        NTSTATUS s = transfer( c, sector, n * 512, TRUE );
        if( !NT_SUCCESS( s ) ) return s;
        from += n * 512; sector += n; count -= n;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS start( JGDEV* d )
{
    CARD* c = ( CARD* )d;
    if( !virtio_find( d, &c->v ) || !c->v.config ) return STATUS_NO_SUCH_DEVICE;
    ULONG features = virtio_begin( &c->v, 1 << 5 );             /* bit 5: the disk is read only */
    if( features == ~0U ) return STATUS_NOT_SUPPORTED;
    c->data = ( UCHAR* )devAllocDma( CHUNK + 32, &c->physical );
    if( !c->data || !virtio_queue( &c->v, 0, &c->q ) ) return STATUS_INSUFFICIENT_RESOURCES;
    KeInitializeEvent( &c->done, NotificationEvent, FALSE );
    devInterrupt( d, isr, dpc );
    virtio_go( &c->v );

    JG_DISK k;
    memset( &k, 0, sizeof( k ) );
    k.Size = sizeof( k );
    k.SectorSize = 512;
    k.SectorCount = *( volatile ULONG* )c->v.config | ( ULONGLONG )*( volatile ULONG* )( c->v.config + 4 ) << 32;
    k.Name = "virtio disk";
    k.Context = c;
    k.Read = read;
    k.Write = ( features & 1 << 5 ) ? NULL : write;
    c->disk = JgDiskRegister( &k );
    if( !c->disk ) return STATUS_UNSUCCESSFUL;
    LOG( "virtblk: %u MB\n", ( ULONG )( k.SectorCount >> 11 ) );
    return STATUS_SUCCESS;
}

static void stop( JGDEV* d )
{
    CARD* c = ( CARD* )d;
    if( c->disk ) JgDiskUnregister( c->disk );                  /* waits for the read or write that runs */
    c->disk = NULL;
    virtio_reset( &c->v );
    devInterruptOff( d );
    devFreeDma( c->q.ring );
    devFreeDma( c->data );
    c->q.ring = NULL;
    c->data = NULL;
}

JG_DRIVER( sizeof( CARD ), start, stop )
