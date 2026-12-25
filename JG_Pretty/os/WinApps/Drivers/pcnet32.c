/*
 * pcnet32.c - AMD PCnet (79C970A, 79C973 등) 이더넷 드라이버 pcnet32.sys
 *
 * 장치 ID는 pcnet32.inf에 있다. QEMU(-device pcnet), VMware, VirtualBox의 기본 네트워크 카드이다.
 */

#include "jgnic.h"

#define PORT_RDP            0x10
#define PORT_RAP            0x14
#define PORT_RESET          0x18
#define PORT_BDP            0x1C

#define CSR0_MERR           0x0800
#define CSR0_IDON           0x0100
#define CSR0_INTR           0x0080
#define CSR0_IENA           0x0040
#define CSR0_TDMD           0x0008
#define CSR0_STOP           0x0004
#define CSR0_START          0x0002
#define CSR0_INIT           0x0001
#define CSR0_EVENTS         0x7F00

#define RX_BITS             8           /* 받기 256칸 */
#define TX_BITS             6           /* 보내기 64칸 */
#define RX_COUNT            ( 1U << RX_BITS )
#define TX_COUNT            ( 1U << TX_BITS )
#define BUFFER_SIZE         2048

#define DESC_OWN            0x80000000U /* 카드가 쓰는 중 */
#define DESC_ERR            0x40000000U
#define DESC_STP            0x02000000U
#define DESC_ENP            0x01000000U
#define DESC_ONES           0x0000F000U

/* SWSTYLE 2: 32비트 설명자 */
typedef volatile struct { ULONG address, control, status, reserved; } DESCRIPTOR;

typedef struct __attribute__(( packed ))
{
    USHORT mode;
    UCHAR  rlen, tlen;
    UCHAR  mac[ 6 ];
    USHORT reserved;
    ULONG  filter[ 2 ];
    ULONG  rx, tx;
} INIT_BLOCK;

typedef struct __attribute__(( aligned( 16 ) ))
{
    DESCRIPTOR rx[ RX_COUNT ];
    DESCRIPTOR tx[ TX_COUNT ];
    INIT_BLOCK init __attribute__(( aligned( 16 ) ));
    UCHAR      rxBuffer[ RX_COUNT ][ BUFFER_SIZE ];
    UCHAR      txBuffer[ TX_COUNT ][ BUFFER_SIZE ];
} DMA;

typedef struct
{
    NIC           nic;
    DMA*          dma;
    KSPIN_LOCK    rxLock, txLock;
    ULONG         rxNext, txNext;
    volatile LONG events;               /* 인터럽트 처리 함수가 DPC에 넘기는 CSR0 비트 */
} CARD;

static const ULONG CardExtensionSize = sizeof( CARD );

static ULONG ReadCsr( NIC* nic, ULONG reg )
{
    WRITE_PORT_ULONG( nic->port + PORT_RAP, reg );
    return READ_PORT_ULONG( nic->port + PORT_RDP );
}

static void WriteCsr( NIC* nic, ULONG reg, ULONG value )
{
    WRITE_PORT_ULONG( nic->port + PORT_RAP, reg );
    WRITE_PORT_ULONG( nic->port + PORT_RDP, value & 0xFFFF );
}

static ULONG LowAddress( volatile void* p ) { return MmGetPhysicalAddress( ( PVOID )p ).u.LowPart; }

/* 카드를 초기화하고 켠다. 초기화가 끝나지 않으면 FALSE */
static BOOLEAN ResetCard( CARD* card )
{
    NIC* nic = &card->nic;
    DMA* d = card->dma;
    ULONG i, init = LowAddress( &d->init );

    READ_PORT_ULONG( nic->port + PORT_RESET );
    WRITE_PORT_ULONG( nic->port + PORT_RESET, 0 );
    KeStallExecutionProcessor( 10 );
    WRITE_PORT_ULONG( nic->port + PORT_RDP, 0 );            /* 32비트 접근 방식 */
    WRITE_PORT_ULONG( nic->port + PORT_RAP, 20 );           /* BCR20: SWSTYLE 2 */
    WRITE_PORT_ULONG( nic->port + PORT_BDP, 0x0302 );
    WriteCsr( nic, 4, ReadCsr( nic, 4 ) | 0x0800 );         /* 짧은 프레임을 60바이트로 채운다 */

    memset( ( void* )d, 0, DK_OFFSET( DMA, rxBuffer ) );
    for( i = 0 ; i < RX_COUNT ; i++ )
    {
        d->rx[ i ].address = LowAddress( d->rxBuffer[ i ] );
        d->rx[ i ].control = DESC_OWN | DESC_ONES | ( ( ULONG )-BUFFER_SIZE & 0xFFF );
    }
    for( i = 0 ; i < TX_COUNT ; i++ ) d->tx[ i ].address = LowAddress( d->txBuffer[ i ] );
    d->init.rlen = RX_BITS << 4;
    d->init.tlen = TX_BITS << 4;
    memcpy( d->init.mac, nic->mac, 6 );
    d->init.filter[ 0 ] = d->init.filter[ 1 ] = ~0U;        /* 모든 멀티캐스트 (IPv6 이웃 찾기) */
    d->init.rx = LowAddress( d->rx );
    d->init.tx = LowAddress( d->tx );
    card->rxNext = card->txNext = 0;
    KeMemoryBarrier();

    WriteCsr( nic, 1, init & 0xFFFF );
    WriteCsr( nic, 2, init >> 16 );
    WriteCsr( nic, 0, CSR0_INIT );
    for( i = 0 ; !( ReadCsr( nic, 0 ) & CSR0_IDON ) ; i++ )
    {
        if( i >= 10000 ) return FALSE;
        KeStallExecutionProcessor( 10 );
    }
    WriteCsr( nic, 0, CSR0_IDON | CSR0_START | CSR0_IENA ); /* 이제부터 RAP는 항상 0이다 */
    return TRUE;
}

static NTSTATUS CardStart( NIC* nic )
{
    CARD* card = ( CARD* )nic;
    PHYSICAL_ADDRESS highest;
    int i;
    highest.QuadPart = 0xFFFFFFFFLL;                        /* 카드는 4GB 아래만 볼 수 있다 */
    if( !nic->port ) return STATUS_DEVICE_CONFIGURATION_ERROR;
    for( i = 0 ; i < 6 ; i++ ) nic->mac[ i ] = READ_PORT_UCHAR( nic->port + i );
    card->dma = ( DMA* )MmAllocateContiguousMemory( sizeof( DMA ), highest );
    if( !card->dma ) return STATUS_INSUFFICIENT_RESOURCES;
    if( !ResetCard( card ) ) return STATUS_IO_DEVICE_ERROR;
    DbgPrint( "port 0x%X irq %d mac %02X:%02X:%02X:%02X:%02X:%02X", nic->port, nic->irq,
              nic->mac[ 0 ], nic->mac[ 1 ], nic->mac[ 2 ], nic->mac[ 3 ], nic->mac[ 4 ], nic->mac[ 5 ] );
    return STATUS_SUCCESS;
}

static void CardStop( NIC* nic )
{
    CARD* card = ( CARD* )nic;
    if( !card->dma ) return;
    WriteCsr( nic, 0, CSR0_STOP );
    KeStallExecutionProcessor( 100 );                       /* 하던 전송이 끝나기를 기다린다 */
    MmFreeContiguousMemory( card->dma );
    card->dma = NULL;
}

static BOOLEAN CardLinkUp( NIC* nic ) { ( void )nic; return TRUE; }

static void Receive( CARD* card )
{
    ULONG count;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc( &card->rxLock );
    for( count = 0 ; count < RX_COUNT ; count++ )
    {
        DESCRIPTOR* d = &card->dma->rx[ card->rxNext ];
        ULONG control = d->control;
        if( control & DESC_OWN ) break;
        if( ( control & ( DESC_ERR | DESC_STP | DESC_ENP ) ) == ( DESC_STP | DESC_ENP ) )
        {
            ULONG length = d->status & 0xFFF;
            if( length >= 18 && length <= BUFFER_SIZE )     /* 끝의 4바이트는 CRC */
                JgNetIndicateReceive( card->nic.adapter, card->dma->rxBuffer[ card->rxNext ], length - 4 );
        }
        d->status = 0;
        KeMemoryBarrier();
        d->control = DESC_OWN | DESC_ONES | ( ( ULONG )-BUFFER_SIZE & 0xFFF );
        card->rxNext = ( card->rxNext + 1 ) % RX_COUNT;
    }
    KeReleaseSpinLock( &card->rxLock, irql );
}

static BOOLEAN NTAPI CardSend( PVOID context, const void* frame, ULONG length )
{
    CARD* card = ( CARD* )context;
    BOOLEAN sent = FALSE;
    if( length > 1518 ) return FALSE;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc( &card->txLock );
    DESCRIPTOR* d = &card->dma->tx[ card->txNext ];
    if( !( d->control & DESC_OWN ) )
    {
        UCHAR* buffer = card->dma->txBuffer[ card->txNext ];
        memcpy( buffer, frame, length );
        if( length < 60 )
        {
            memset( buffer + length, 0, 60 - length );
            length = 60;
        }
        d->status = 0;
        KeMemoryBarrier();
        d->control = DESC_OWN | DESC_STP | DESC_ENP | DESC_ONES | ( ( 0U - length ) & 0xFFF );
        card->txNext = ( card->txNext + 1 ) % TX_COUNT;
        WriteCsr( &card->nic, 0, CSR0_TDMD | CSR0_IENA );
        sent = TRUE;
    }
    KeReleaseSpinLock( &card->txLock, irql );
    return sent;
}

static BOOLEAN NTAPI CardInterrupt( PVOID interrupt, PVOID context )
{
    CARD* card = ( CARD* )context;
    ULONG status = ReadCsr( &card->nic, 0 );
    ( void )interrupt;
    if( !( status & CSR0_INTR ) || status == 0xFFFFFFFF ) return FALSE;     /* 같은 IRQ를 쓰는 다른 장치 */
    WriteCsr( &card->nic, 0, ( status & CSR0_EVENTS ) | CSR0_IENA );
    __atomic_fetch_or( &card->events, ( LONG )status, __ATOMIC_ACQ_REL );
    KeInsertQueueDpc( &card->nic.dpc, NULL, NULL );
    return TRUE;
}

static void NTAPI CardDpc( KDPC* dpc, PVOID context, PVOID arg1, PVOID arg2 )
{
    CARD* card = ( CARD* )context;
    LONG events = __atomic_exchange_n( &card->events, 0, __ATOMIC_ACQ_REL );
    ( void )dpc; ( void )arg1; ( void )arg2;
    if( !card->nic.running ) return;
    Receive( card );
    if( events & CSR0_MERR )                                /* 버스 오류가 나면 카드가 멈춘다 */
    {
        KIRQL rx = KeAcquireSpinLockRaiseToDpc( &card->rxLock );
        KIRQL tx = KeAcquireSpinLockRaiseToDpc( &card->txLock );
        ResetCard( card );
        KeReleaseSpinLock( &card->txLock, tx );
        KeReleaseSpinLock( &card->rxLock, rx );
        DbgPrint( "memory error, card was reset" );
    }
}

/* 인터럽트를 놓쳐도 네트워크가 멈추지 않게 한다 */
static void NTAPI PollThread( PVOID context )
{
    CARD* card = ( CARD* )context;
    while( !NicWaitStop( &card->nic, 2 ) ) Receive( card );
}

static NTSTATUS CardRun( NIC* nic ) { return NicThread( nic, PollThread ); }

#pragma clang attribute pop         /* jgnic.h에서 시작한 것 */
