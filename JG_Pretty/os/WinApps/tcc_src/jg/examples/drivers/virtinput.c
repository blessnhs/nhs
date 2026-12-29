/*
 * virtinput.c - example: a keyboard, mouse or tablet (virtio-input of QEMU, PCI 1AF4:1052)
 *
 * Shows: JgInputKey(), JgInputMouse(), JgInputPointer(), and a thread for devices that have no interrupt.
 */
#include "virtio.h"

typedef struct { USHORT type, code; ULONG value; } EVENT;       /* the numbers are those of Linux input.h */

typedef struct
{
    JGDEV     dev;
    VIRTIO    v;
    VQUEUE    q;
    EVENT*    event;
    ULONGLONG physical;
    KSPIN_LOCK lock;
    ULONG     max[ 2 ], at[ 2 ], buttons;
    LONG      move[ 2 ], wheel;
    BOOLEAN   changed, absolute;
} CARD;

/* key number of Linux (1 to 127) -> USB HID usage */
static const UCHAR hid[ 128 ] = {
    0, 0x29, 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x2D, 0x2E, 0x2A, 0x2B,          /* esc 1..0 - = bs tab */
    0x14, 0x1A, 0x08, 0x15, 0x17, 0x1C, 0x18, 0x0C, 0x12, 0x13, 0x2F, 0x30, 0x28, 0xE0, 0x04, 0x16,       /* q..p [ ] enter ctrl a s */
    0x07, 0x09, 0x0A, 0x0B, 0x0D, 0x0E, 0x0F, 0x33, 0x34, 0x35, 0xE1, 0x31, 0x1D, 0x1B, 0x06, 0x19,       /* d..l ; ' ` shift \ z x c v */
    0x05, 0x11, 0x10, 0x36, 0x37, 0x38, 0xE5, 0x55, 0xE2, 0x2C, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E,       /* b n m , . / shift kp* alt space caps f1..f5 */
    0x3F, 0x40, 0x41, 0x42, 0x43, 0x53, 0x47, 0x5F, 0x60, 0x61, 0x56, 0x5C, 0x5D, 0x5E, 0x57, 0x59,       /* f6..f10 num scroll kp7.. */
    0x5A, 0x5B, 0x62, 0x63, 0, 0, 0x64, 0x44, 0x45, 0, 0, 0, 0, 0, 0, 0,                                  /* kp2 kp3 kp0 kp. f11 f12 */
    0x58, 0xE4, 0x54, 0x46, 0xE6, 0, 0x4A, 0x52, 0x4B, 0x50, 0x4F, 0x4D, 0x51, 0x4E, 0x49, 0x4C,          /* kpenter ctrl kp/ print altgr home up.. del */
    0, 0, 0, 0, 0, 0, 0, 0x48, 0, 0, 0, 0, 0, 0xE3, 0xE7, 0x65 };                                         /* pause, windows, menu */

static void handle( CARD* c, const EVENT* e )
{
    if( e->type == 1 && e->code >= 0x110 && e->code <= 0x112 )          /* left, right, middle */
    {
        ULONG bit = 1 << ( e->code - 0x110 );
        c->buttons = e->value ? c->buttons | bit : c->buttons & ~bit;
        c->changed = TRUE;
    }
    else if( e->type == 1 && e->code < 128 && hid[ e->code ] && e->value < 2 ) JgInputKey( hid[ e->code ], ( BOOLEAN )e->value );
    else if( e->type == 2 && e->code < 2 ) { c->move[ e->code ] += ( LONG )e->value; c->changed = TRUE; }
    else if( e->type == 2 && e->code == 8 ) { c->wheel += ( LONG )e->value; c->changed = TRUE; }
    else if( e->type == 3 && e->code < 2 ) { c->at[ e->code ] = e->value; c->absolute = c->changed = TRUE; }
    else if( e->type == 0 && c->changed )                               /* the end of a report */
    {
        if( c->absolute ) JgInputPointer( c->at[ 0 ] * 32767ULL / c->max[ 0 ], c->at[ 1 ] * 32767ULL / c->max[ 1 ], c->buttons, c->wheel );
        else JgInputMouse( c->move[ 0 ], c->move[ 1 ], c->buttons, c->wheel );
        c->move[ 0 ] = c->move[ 1 ] = c->wheel = 0;
        c->changed = FALSE;
    }
}

static void look( CARD* c )
{
    BOOLEAN any = FALSE;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc( &c->lock );
    for( int id ; ( id = virtio_take( &c->q, NULL ) ) >= 0 && id < VQ_SIZE ; any = TRUE )
    {
        EVENT e = c->event[ id ];
        virtio_give( &c->q, ( USHORT )id );
        handle( c, &e );
    }
    KeReleaseSpinLock( &c->lock, irql );
    if( any ) *c->q.bell = 0;
}

static BOOLEAN NTAPI isr( PVOID interrupt, PVOID context )
{
    CARD* c = ( CARD* )context;
    if( !( *c->v.isr & 3 ) ) return FALSE;
    KeInsertQueueDpc( &c->dev.dpc, NULL, NULL );
    return TRUE;
}
static void NTAPI dpc( KDPC* k, PVOID context, PVOID a, PVOID b ) { look( ( CARD* )context ); }
static void NTAPI poll( PVOID context ) { while( !devWaitStop( ( JGDEV* )context, 10 ) ) look( ( CARD* )context ); }

static NTSTATUS start( JGDEV* d )
{
    CARD* c = ( CARD* )d;
    if( !virtio_find( d, &c->v ) || !c->v.config ) return STATUS_NO_SUCH_DEVICE;
    if( virtio_begin( &c->v, 0 ) == ~0U ) return STATUS_NOT_SUPPORTED;
    for( int i = 0 ; i < 2 ; i++ )                              /* how far the axes of a tablet go */
    {
        c->v.config[ 0 ] = 0x12;
        c->v.config[ 1 ] = ( UCHAR )i;
        c->max[ i ] = c->v.config[ 2 ] >= 8 ? *( volatile ULONG* )( c->v.config + 12 ) : 0;
        if( !c->max[ i ] ) c->max[ i ] = 32767;
    }
    c->event = ( EVENT* )devAllocDma( VQ_SIZE * sizeof( EVENT ), &c->physical );
    if( !c->event || !virtio_queue( &c->v, 0, &c->q ) ) return STATUS_INSUFFICIENT_RESOURCES;
    for( USHORT i = 0 ; i < VQ_SIZE ; i++ )
    {
        VDESC* k = &c->q.ring->desc[ i ];
        k->address = c->physical + i * sizeof( EVENT );
        k->length = sizeof( EVENT );
        k->flags = 2;
        virtio_give( &c->q, i );
    }
    if( !devInterrupt( d, isr, dpc ) && !devThread( d, poll ) ) return STATUS_INSUFFICIENT_RESOURCES;
    virtio_go( &c->v );
    *c->q.bell = 0;
    LOG( "virtinput: ready, irq %d\n", ( int )d->irq );
    return STATUS_SUCCESS;
}

static void stop( JGDEV* d )
{
    CARD* c = ( CARD* )d;
    virtio_reset( &c->v );
    devInterruptOff( d );
    devFreeDma( c->q.ring );
    devFreeDma( c->event );
    c->q.ring = NULL;
    c->event = NULL;
}

JG_DRIVER( sizeof( CARD ), start, stop )
