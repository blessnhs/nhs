/*
 * virtio.h - what all virtio devices of QEMU, KVM and cloud servers have in common (version 1.0, PCI)
 * The registers lie where the PCI capabilities with the number 9 say. A queue is a ring of descriptors in memory.
 */
#include <jgdriver.h>

#define VQ_SIZE     64
typedef struct { ULONGLONG address; ULONG length; USHORT flags, next; } VDESC;      /* flags: 1 = goes on in next, 2 = the device writes */
typedef struct
{
    VDESC            desc[ VQ_SIZE ];
    struct { volatile USHORT flags, index, ring[ VQ_SIZE ], event; } avail;
    UCHAR            pad[ 4096 - VQ_SIZE * 16 - 6 - VQ_SIZE * 2 ];
    struct { volatile USHORT flags, index; volatile struct { ULONG id, length; } ring[ VQ_SIZE ]; } used;
} VRING;
typedef struct { VRING* ring; ULONGLONG physical; volatile USHORT* bell; USHORT index, seen; } VQUEUE;
typedef struct { volatile UCHAR *common, *notify, *isr, *config; ULONG step; } VIRTIO;

static BOOLEAN virtio_find( JGDEV* d, VIRTIO* v )
{
    memset( v, 0, sizeof( *v ) );
    if( !( devConfig( d, 6, 2 ) & 0x10 ) ) return FALSE;
    for( ULONG p = devConfig( d, 0x34, 1 ) & 0xFC, n = 0 ; p && n < 32 ; p = devConfig( d, p + 1, 1 ) & 0xFC, n++ )
    {
        ULONG kind = devConfig( d, p + 3, 1 ), bar = devConfig( d, p + 4, 1 ), offset = devConfig( d, p + 8, 4 );
        if( devConfig( d, p, 1 ) != 9 || bar > 5 || !d->bar[ bar ].memory || offset >= d->bar[ bar ].size ) continue;
        volatile UCHAR* at = d->bar[ bar ].memory + offset;
        if( kind == 1 && !v->common ) v->common = at;
        if( kind == 2 && !v->notify ) { v->notify = at; v->step = devConfig( d, p + 16, 4 ); }
        if( kind == 3 && !v->isr ) v->isr = at;
        if( kind == 4 && !v->config ) v->config = at;
    }
    return v->common && v->notify && v->isr;
}

#define V8( o )     ( *( volatile UCHAR*  )( v->common + ( o ) ) )
#define V16( o )    ( *( volatile USHORT* )( v->common + ( o ) ) )
#define V32( o )    ( *( volatile ULONG*  )( v->common + ( o ) ) )

static void virtio_reset( VIRTIO* v )
{
    if( !v->common ) return;
    V8( 20 ) = 0;
    for( int i = 0 ; i < 100 && V8( 20 ) ; i++ ) devSleep( 1 );
}

/* wanted: the features of the kind of device (the first 32). Returns those that are there; ~0: the device refuses */
static ULONG virtio_begin( VIRTIO* v, ULONG wanted )
{
    virtio_reset( v );
    V8( 20 ) = 1;                                   /* found */
    V8( 20 ) = 3;                                   /* there is a driver */
    V32( 0 ) = 0;
    wanted &= V32( 4 );
    V32( 0 ) = 1;
    if( !( V32( 4 ) & 1 ) ) return ~0U;             /* bit 32: version 1.0 */
    V32( 8 ) = 0; V32( 12 ) = wanted;
    V32( 8 ) = 1; V32( 12 ) = 1;
    V8( 20 ) = 11;                                  /* features chosen */
    return ( V8( 20 ) & 8 ) ? wanted : ~0U;
}

static BOOLEAN virtio_queue( VIRTIO* v, USHORT number, VQUEUE* q )
{
    V16( 22 ) = number;
    if( V16( 24 ) < VQ_SIZE ) return FALSE;
    q->ring = ( VRING* )devAllocDma( sizeof( VRING ), &q->physical );
    if( !q->ring ) return FALSE;
    q->index = q->seen = 0;
    V16( 24 ) = VQ_SIZE;
    ULONGLONG a = q->physical, b = a + DK_OFFSET( VRING, avail ), c = a + DK_OFFSET( VRING, used );
    V32( 32 ) = ( ULONG )a; V32( 36 ) = ( ULONG )( a >> 32 );
    V32( 40 ) = ( ULONG )b; V32( 44 ) = ( ULONG )( b >> 32 );
    V32( 48 ) = ( ULONG )c; V32( 52 ) = ( ULONG )( c >> 32 );
    q->bell = ( volatile USHORT* )( v->notify + V16( 30 ) * v->step );
    V16( 28 ) = 1;
    return TRUE;
}
static void virtio_go( VIRTIO* v ) { V8( 20 ) = 15; }

static void virtio_give( VQUEUE* q, USHORT first )          /* descriptor first is ready for the device */
{
    q->ring->avail.ring[ q->index % VQ_SIZE ] = first;
    devBarrier();
    q->ring->avail.index = ++q->index;
    devBarrier();
}
static int virtio_take( VQUEUE* q, ULONG* length )          /* what the device has finished; -1: nothing */
{
    if( q->ring->used.index == q->seen ) return -1;
    devBarrier();
    int id = ( int )q->ring->used.ring[ q->seen % VQ_SIZE ].id;
    if( length ) *length = q->ring->used.ring[ q->seen % VQ_SIZE ].length;
    q->seen++;
    return id;
}
