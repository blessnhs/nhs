/*
 * es1370.c - example: a sound card (Ensoniq AudioPCI, PCI 1274:5000)
 *
 * Shows: DMA memory, an interrupt with a DPC, and sound that runs all the time: the card plays a ring of two halves
 * round and round, and after each half the driver fills it with JgAudioRead().
 */
#include <jgdriver.h>

#define CONTROL         0x00
#define   DAC2_ON       0x20
#define STATUS          0x04
#define   DAC2_DONE     0x02
#define   ANY           0x80000000U
#define PAGE            0x0C
#define SERIAL          0x20
#define   DAC2_FORMAT   ( 0x0C | ( 2 << 19 ) )      /* 16 bit, two channels; the next sample is 2 bytes on */
#define   DAC2_INT      0x200
#define DAC2_COUNT      0x28
#define DAC2_ADDRESS    0x38
#define DAC2_SIZE       0x3C

#define RATE            44100
#define HALF            1024                        /* frames of 4 bytes: 23 ms */

typedef struct
{
    JGDEV     dev;
    short*    ring;
    ULONGLONG physical;
    PVOID     audio;
} CARD;

static BOOLEAN NTAPI isr( PVOID interrupt, PVOID context )
{
    JGDEV* d = ( JGDEV* )context;
    if( !( devIn32( d->bar[ 0 ], STATUS ) & DAC2_DONE ) ) return FALSE;     /* the line is shared */
    devOut32( d->bar[ 0 ], SERIAL, DAC2_FORMAT );                           /* off and on again: that is how this card is told */
    devOut32( d->bar[ 0 ], SERIAL, DAC2_FORMAT | DAC2_INT );
    KeInsertQueueDpc( &d->dpc, NULL, NULL );
    return TRUE;
}

static void NTAPI dpc( KDPC* k, PVOID context, PVOID a, PVOID b )
{
    CARD* c = ( CARD* )context;
    if( !c->audio ) return;
    /* the upper half of this register is where the card is now, in units of 4 bytes: fill the other half */
    devOut32( c->dev.bar[ 0 ], PAGE, 0x0C );
    ULONG at = devIn32( c->dev.bar[ 0 ], DAC2_SIZE ) >> 16;
    JgAudioRead( c->audio, c->ring + ( at < HALF ? HALF * 2 : 0 ), HALF );
}

static NTSTATUS start( JGDEV* d )
{
    CARD* c = ( CARD* )d;
    JGBAR r = d->bar[ 0 ];
    if( !r.port ) return STATUS_DEVICE_CONFIGURATION_ERROR;
    devOut32( r, CONTROL, 0 );
    devOut32( r, SERIAL, 0 );
    c->ring = ( short* )devAllocDma( HALF * 2 * 4, &c->physical );
    if( !c->ring ) return STATUS_INSUFFICIENT_RESOURCES;

    JG_AUDIO_ADAPTER a;
    memset( &a, 0, sizeof( a ) );
    a.Size = sizeof( a );
    a.Name = "Ensoniq AudioPCI";
    a.Rate = RATE;
    c->audio = JgAudioRegisterAdapter( &a );
    if( !c->audio ) return STATUS_UNSUCCESSFUL;             /* another driver file has the sound already */
    if( !devInterrupt( d, isr, dpc ) ) return STATUS_DEVICE_CONFIGURATION_ERROR;

    devOut32( r, PAGE, 0x0C );
    devOut32( r, DAC2_ADDRESS, ( ULONG )c->physical );
    devOut32( r, DAC2_SIZE, HALF * 2 - 1 );
    devOut32( r, DAC2_COUNT, HALF - 1 );                    /* an interrupt after each half */
    devOut32( r, SERIAL, DAC2_FORMAT | DAC2_INT );
    devOut32( r, CONTROL, ( ( 1411200 / RATE - 2 ) << 16 ) | DAC2_ON );
    LOG( "es1370: %u Hz, irq %u\n", RATE, d->irq );
    return STATUS_SUCCESS;
}

static void stop( JGDEV* d )
{
    CARD* c = ( CARD* )d;
    if( d->bar[ 0 ].port ) { devOut32( d->bar[ 0 ], CONTROL, 0 ); devOut32( d->bar[ 0 ], SERIAL, 0 ); }
    devInterruptOff( d );
    if( c->audio ) JgAudioUnregisterAdapter( c->audio );
    c->audio = NULL;
    devFreeDma( c->ring );
    c->ring = NULL;
}

JG_DRIVER( sizeof( CARD ), start, stop )
