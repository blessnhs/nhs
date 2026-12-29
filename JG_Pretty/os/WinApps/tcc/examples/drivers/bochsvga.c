/*
 * bochsvga.c - example: a graphics card (the standard VGA of QEMU, Bochs and VirtualBox, PCI 1234:1111)
 *
 * Shows: a real change of the resolution. BAR 0 is the picture memory, BAR 2 has the registers.
 */
#include <jgdriver.h>

enum { ID, XRES, YRES, BPP, ENABLE, BANK, VIRT_WIDTH, VIRT_HEIGHT, X_OFFSET, Y_OFFSET };
#define REG( n )        ( 0x500 + ( n ) * 2 )
#define ENABLED_LFB     0x41                /* on, linear picture memory */
#define KEEP_MEMORY     0x80

typedef struct
{
    JGDEV           dev;
    USHORT          old[ 10 ];              /* the state that the firmware left */
    JG_DISPLAY_MODE modes[ 12 ];
    PVOID           display;
} CARD;

static void set( CARD* c, ULONG width, ULONG height, ULONG bits, ULONG line )
{
    JGBAR r = c->dev.bar[ 2 ];
    devWrite16( r, REG( ENABLE ), 0 );
    devWrite16( r, REG( XRES ), width );
    devWrite16( r, REG( YRES ), height );
    devWrite16( r, REG( BPP ), bits );
    devWrite16( r, REG( VIRT_WIDTH ), line );
    devWrite16( r, REG( X_OFFSET ), 0 );
    devWrite16( r, REG( Y_OFFSET ), 0 );
    devWrite16( r, REG( ENABLE ), ENABLED_LFB | KEEP_MEMORY );
}

static NTSTATUS NTAPI set_mode( PVOID context, const JG_DISPLAY_MODE* m, JG_DISPLAY_SURFACE* s )
{
    CARD* c = ( CARD* )context;
    JGBAR r = c->dev.bar[ 2 ];
    USHORT before[ 4 ] = { devRead16( r, REG( XRES ) ), devRead16( r, REG( YRES ) ), devRead16( r, REG( BPP ) ), devRead16( r, REG( VIRT_WIDTH ) ) };
    set( c, m->Width, m->Height, 32, m->Width );
    if( devRead16( r, REG( XRES ) ) != m->Width || devRead16( r, REG( YRES ) ) != m->Height )
    {
        set( c, before[ 0 ], before[ 1 ], before[ 2 ], before[ 3 ] );       /* a failure must leave the old picture */
        return STATUS_UNSUCCESSFUL;
    }
    s->Memory = c->dev.bar[ 0 ].physical;
    s->PixelsPerLine = m->Width;
    s->Format = JG_FORMAT_BGRX;
    return STATUS_SUCCESS;
}

static NTSTATUS start( JGDEV* d )
{
    static const JG_DISPLAY_MODE list[] = { { 1920, 1080 }, { 1680, 1050 }, { 1600, 900 }, { 1440, 900 }, { 1366, 768 },
                                            { 1280, 1024 }, { 1280, 800 }, { 1280, 720 }, { 1024, 768 }, { 800, 600 } };
    CARD* c = ( CARD* )d;
    ULONG n = 1;
    if( !d->bar[ 0 ].size || !d->bar[ 2 ].memory ) return STATUS_DEVICE_CONFIGURATION_ERROR;
    if( ( devRead16( d->bar[ 2 ], REG( ID ) ) & 0xFFF0 ) != 0xB0C0 ) return STATUS_NO_SUCH_DEVICE;
    for( int i = 1 ; i < 10 ; i++ ) c->old[ i ] = devRead16( d->bar[ 2 ], REG( i ) );

    /* first the resolution that is on now, then all others that fit into the memory */
    c->modes[ 0 ].Width = c->old[ XRES ];
    c->modes[ 0 ].Height = c->old[ YRES ];
    if( !( c->old[ ENABLE ] & 1 ) || c->old[ XRES ] < 640 ) { c->modes[ 0 ].Width = 1024; c->modes[ 0 ].Height = 768; }
    for( ULONG i = 0 ; i < sizeof( list ) / sizeof( list[ 0 ] ) ; i++ )
        if( list[ i ].Width * list[ i ].Height * 4 <= d->bar[ 0 ].size &&
            ( list[ i ].Width != c->modes[ 0 ].Width || list[ i ].Height != c->modes[ 0 ].Height ) ) c->modes[ n++ ] = list[ i ];

    JG_DISPLAY_ADAPTER a;
    memset( &a, 0, sizeof( a ) );
    a.Size = sizeof( a );
    a.Name = "Bochs VGA";
    a.Context = c;
    a.Pdo = d->pdo;                         /* the kernel sees from the BARs whether this card shows the screen of the firmware */
    a.ModeCount = n;
    a.Modes = c->modes;
    a.SetMode = set_mode;
    c->display = JgDisplayRegisterAdapter( &a );
    if( !c->display ) return STATUS_UNSUCCESSFUL;
    LOG( "bochsvga: %u modes, %u MB\n", n, d->bar[ 0 ].size >> 20 );
    return STATUS_SUCCESS;
}

static void stop( JGDEV* d )
{
    CARD* c = ( CARD* )d;
    if( !c->display ) return;
    JgDisplayUnregisterAdapter( c->display );       /* first: from now on nobody uses the picture memory of this driver */
    c->display = NULL;
    set( c, c->old[ XRES ], c->old[ YRES ], c->old[ BPP ], c->old[ VIRT_WIDTH ] );
}

JG_DRIVER( sizeof( CARD ), start, stop )
