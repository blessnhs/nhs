/*
 * edu.c - example: any other device (the teaching card of QEMU, "-device edu", PCI 1234:11E8)
 *
 * Shows: JgDeviceRegister(). A program calls the driver by its name with JG_DriverCall(); edu_app.c does that.
 */
#include <jgdriver.h>

typedef struct { JGDEV dev; PVOID device; } CARD;

static NTSTATUS NTAPI call( PVOID context, ULONG code, const void* in, ULONG in_length, PVOID out, ULONG out_length, ULONG* returned )
{
    CARD* c = ( CARD* )context;
    JGBAR r = c->dev.bar[ 0 ];
    if( code != 1 ) return STATUS_NOT_SUPPORTED;                /* 1: the card works out n! */
    if( in_length < 4 || out_length < 4 ) return STATUS_BUFFER_TOO_SMALL;
    devWrite32( r, 0x08, *( const ULONG* )in );
    for( ULONGLONG t = devTime() ; devRead32( r, 0x20 ) & 1 ; devSleep( 1 ) )
        if( devTime() - t > 1000 ) return STATUS_IO_TIMEOUT;
    *( ULONG* )out = devRead32( r, 0x08 );
    *returned = 4;
    return STATUS_SUCCESS;
}

static NTSTATUS start( JGDEV* d )
{
    CARD* c = ( CARD* )d;
    if( !d->bar[ 0 ].memory ) return STATUS_DEVICE_CONFIGURATION_ERROR;
    LOG( "edu: version %x\n", devRead32( d->bar[ 0 ], 0 ) );
    c->device = JgDeviceRegister( "edu", call, c );
    return c->device ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

static void stop( JGDEV* d )
{
    CARD* c = ( CARD* )d;
    if( c->device ) JgDeviceUnregister( c->device );            /* waits for a call that runs */
    c->device = NULL;
}

JG_DRIVER( sizeof( CARD ), start, stop )
