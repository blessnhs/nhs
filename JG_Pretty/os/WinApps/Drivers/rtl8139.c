/*
 * rtl8139.c - Realtek RTL8139 이더넷 드라이버 rtl8139.sys
 *
 * 커널에는 이 카드의 드라이버가 없다. 이 파일과 rtl8139.inf만으로 장치가 동작한다.
 */

#include "jgnic.h"

#define REG_MAC         0x00
#define REG_MULTICAST   0x08
#define REG_TX_STATUS   0x10            /* 4개 */
#define REG_TX_ADDRESS  0x20            /* 4개 */
#define REG_RX_BUFFER   0x30
#define REG_COMMAND     0x37
#define REG_RX_READ     0x38
#define REG_INT_MASK    0x3C
#define REG_INT_STATUS  0x3E
#define REG_TX_CONFIG   0x40
#define REG_RX_CONFIG   0x44
#define REG_CONFIG1     0x52
#define REG_MEDIA       0x58

#define CMD_RX_EMPTY    0x01
#define CMD_TX_ON       0x04
#define CMD_RX_ON       0x08
#define CMD_RESET       0x10

#define INT_RX_OK       0x0001
#define INT_RX_ERROR    0x0002
#define INT_TX_OK       0x0004
#define INT_TX_ERROR    0x0008
#define INT_RX_FULL     0x0010
#define INT_LINK        0x0020
#define INT_FIFO_FULL   0x0040
#define INT_ALL         ( INT_RX_OK | INT_RX_ERROR | INT_TX_OK | INT_TX_ERROR | INT_RX_FULL | INT_LINK | INT_FIFO_FULL )

#define TX_DONE         0x00002000U     /* 카드가 버퍼를 다 읽었다 */
#define TX_NO_THRESHOLD 0x003F0000U     /* 프레임 전체를 읽은 다음에 보낸다 */

#define RX_SIZE         32768
#define TX_SLOTS        4
#define QUEUE_SLOTS     64              /* 카드의 칸이 4개뿐이라 나머지는 여기서 차례를 기다린다 */
#define FRAME_SIZE      1536

/* 받기: 브로드캐스트, 멀티캐스트, 자기 주소. 버퍼 32KB, 끝을 넘으면 이어서 쓴다, DMA 제한 없음 */
#define RX_CONFIG       ( 0x0000E000U | 0x00001000U | 0x00000700U | 0x00000080U | 0x0000000EU )
#define TX_CONFIG       ( 0x03000000U | 0x00000600U )

typedef struct
{
    UCHAR rx[ RX_SIZE + 16 + 2048 ];
    UCHAR tx[ TX_SLOTS ][ FRAME_SIZE ] __attribute__(( aligned( 32 ) ));
} DMA;

typedef struct { ULONG length; UCHAR data[ FRAME_SIZE ]; } FRAME;

typedef struct
{
    NIC        nic;
    DMA*       dma;
    FRAME*     queue;
    KSPIN_LOCK rxLock, txLock;
    ULONG      rxOffset;
    ULONG      queueHead, queueCount;
    ULONG      txNext, txBusy;          /* 다음에 쓸 칸, 보내는 중인 칸 수 */
} CARD;

static const ULONG CardExtensionSize = sizeof( CARD );

static ULONG LowAddress( volatile void* p ) { return MmGetPhysicalAddress( ( PVOID )p ).u.LowPart; }

/* rxLock을 쥐고 부른다 (CardStart 제외) */
static BOOLEAN StartCard( CARD* card )
{
    USHORT port = card->nic.port;
    int i;
    WRITE_PORT_UCHAR( port + REG_COMMAND, CMD_RESET );
    for( i = 0 ; READ_PORT_UCHAR( port + REG_COMMAND ) & CMD_RESET ; i++ )
    {
        if( i >= 1000 ) return FALSE;
        KeStallExecutionProcessor( 10 );
    }
    card->rxOffset = 0;
    card->txNext = card->txBusy = 0;
    WRITE_PORT_ULONG( port + REG_RX_BUFFER, LowAddress( card->dma->rx ) );
    WRITE_PORT_UCHAR( port + REG_COMMAND, CMD_RX_ON | CMD_TX_ON );      /* 설정 레지스터보다 먼저 켜야 한다 */
    WRITE_PORT_ULONG( port + REG_RX_CONFIG, RX_CONFIG );
    WRITE_PORT_ULONG( port + REG_TX_CONFIG, TX_CONFIG );
    WRITE_PORT_ULONG( port + REG_MULTICAST, ~0U );
    WRITE_PORT_ULONG( port + REG_MULTICAST + 4, ~0U );
    for( i = 0 ; i < TX_SLOTS ; i++ ) WRITE_PORT_ULONG( port + REG_TX_ADDRESS + i * 4, LowAddress( card->dma->tx[ i ] ) );
    WRITE_PORT_USHORT( port + REG_INT_STATUS, 0xFFFF );
    WRITE_PORT_USHORT( port + REG_INT_MASK, INT_ALL );
    return TRUE;
}

static NTSTATUS CardStart( NIC* nic )
{
    CARD* card = ( CARD* )nic;
    PHYSICAL_ADDRESS highest;
    int i;
    highest.QuadPart = 0xFFFFFFFFLL;
    if( !nic->port ) return STATUS_DEVICE_CONFIGURATION_ERROR;
    card->dma = ( DMA* )MmAllocateContiguousMemory( sizeof( DMA ), highest );
    card->queue = ( FRAME* )ExAllocatePoolWithTag( NonPagedPoolNx, sizeof( FRAME ) * QUEUE_SLOTS, '9318' );
    if( !card->dma || !card->queue )
    {
        CardStop( nic );
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    WRITE_PORT_UCHAR( nic->port + REG_CONFIG1, 0 );         /* 절전에서 깨운다 */
    if( !StartCard( card ) )
    {
        CardStop( nic );
        return STATUS_IO_DEVICE_ERROR;
    }
    for( i = 0 ; i < 6 ; i++ ) nic->mac[ i ] = READ_PORT_UCHAR( nic->port + REG_MAC + i );
    DbgPrint( "port 0x%X irq %d mac %02X:%02X:%02X:%02X:%02X:%02X", nic->port, nic->irq,
              nic->mac[ 0 ], nic->mac[ 1 ], nic->mac[ 2 ], nic->mac[ 3 ], nic->mac[ 4 ], nic->mac[ 5 ] );
    return STATUS_SUCCESS;
}

static void CardStop( NIC* nic )
{
    CARD* card = ( CARD* )nic;
    if( card->dma )
    {
        WRITE_PORT_USHORT( nic->port + REG_INT_MASK, 0 );
        WRITE_PORT_UCHAR( nic->port + REG_COMMAND, 0 );
        KeStallExecutionProcessor( 100 );
        MmFreeContiguousMemory( card->dma );
    }
    if( card->queue ) ExFreePoolWithTag( card->queue, '9318' );
    card->dma = NULL;
    card->queue = NULL;
}

static BOOLEAN CardLinkUp( NIC* nic ) { return ( READ_PORT_UCHAR( nic->port + REG_MEDIA ) & 0x04 ) ? FALSE : TRUE; }

/* 카드의 빈 칸에 기다리는 프레임을 넣는다. txLock을 쥐고 부른다 */
static void FillTransmitter( CARD* card )
{
    USHORT port = card->nic.port;
    while( card->txBusy > 0 )
    {
        ULONG oldest = ( card->txNext + TX_SLOTS - card->txBusy ) % TX_SLOTS;
        if( !( READ_PORT_ULONG( port + REG_TX_STATUS + oldest * 4 ) & TX_DONE ) ) break;
        card->txBusy--;
    }
    while( card->txBusy < TX_SLOTS && card->queueCount > 0 )
    {
        FRAME* f = &card->queue[ card->queueHead ];
        memcpy( card->dma->tx[ card->txNext ], f->data, f->length );
        KeMemoryBarrier();
        WRITE_PORT_ULONG( port + REG_TX_STATUS + card->txNext * 4, TX_NO_THRESHOLD | f->length );
        card->txNext = ( card->txNext + 1 ) % TX_SLOTS;
        card->txBusy++;
        card->queueHead = ( card->queueHead + 1 ) % QUEUE_SLOTS;
        card->queueCount--;
    }
}

static BOOLEAN NTAPI CardSend( PVOID context, const void* frame, ULONG length )
{
    CARD* card = ( CARD* )context;
    BOOLEAN queued = FALSE;
    if( length > 1518 ) return FALSE;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc( &card->txLock );
    if( card->queueCount < QUEUE_SLOTS )
    {
        FRAME* f = &card->queue[ ( card->queueHead + card->queueCount ) % QUEUE_SLOTS ];
        memcpy( f->data, frame, length );
        if( length < 60 ) memset( f->data + length, 0, 60 - length );
        f->length = length < 60 ? 60 : length;
        card->queueCount++;
        queued = TRUE;
    }
    FillTransmitter( card );
    KeReleaseSpinLock( &card->txLock, irql );
    return queued;
}

static void Service( CARD* card )
{
    USHORT port = card->nic.port;
    int count;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc( &card->rxLock );
    for( count = 0 ; count < 256 && !( READ_PORT_UCHAR( port + REG_COMMAND ) & CMD_RX_EMPTY ) ; count++ )
    {
        const UCHAR* p = card->dma->rx + card->rxOffset;
        ULONG header = *( const volatile ULONG* )p;
        ULONG length = header >> 16;                        /* CRC 4바이트 포함 */
        if( length == 0xFFF0 ) break;                       /* 카드가 아직 쓰는 중 */
        if( !( header & 1 ) || length < 18 || length > 2048 )
        {
            DbgPrint( "bad receive header 0x%X, card was reset", header );
            KIRQL tx = KeAcquireSpinLockRaiseToDpc( &card->txLock );
            StartCard( card );
            KeReleaseSpinLock( &card->txLock, tx );
            break;
        }
        JgNetIndicateReceive( card->nic.adapter, p + 4, length - 4 );
        card->rxOffset = ( ( card->rxOffset + length + 4 + 3 ) & ~3U ) % RX_SIZE;
        WRITE_PORT_USHORT( port + REG_RX_READ, ( USHORT )( card->rxOffset - 16 ) );
    }
    KeReleaseSpinLock( &card->rxLock, irql );
    irql = KeAcquireSpinLockRaiseToDpc( &card->txLock );
    FillTransmitter( card );
    KeReleaseSpinLock( &card->txLock, irql );
}

static BOOLEAN NTAPI CardInterrupt( PVOID interrupt, PVOID context )
{
    CARD* card = ( CARD* )context;
    USHORT status = READ_PORT_USHORT( card->nic.port + REG_INT_STATUS );
    ( void )interrupt;
    if( !( status & INT_ALL ) || status == 0xFFFF ) return FALSE;
    WRITE_PORT_USHORT( card->nic.port + REG_INT_STATUS, status );
    KeInsertQueueDpc( &card->nic.dpc, NULL, NULL );
    return TRUE;
}

static void NTAPI CardDpc( KDPC* dpc, PVOID context, PVOID arg1, PVOID arg2 )
{
    ( void )dpc; ( void )arg1; ( void )arg2;
    if( ( ( NIC* )context )->running ) Service( ( CARD* )context );
}

/* 놓친 인터럽트를 보충하고 랜선이 꽂혔는지 살핀다 */
static void NTAPI PollThread( PVOID context )
{
    CARD* card = ( CARD* )context;
    ULONG pass = 0;
    while( !NicWaitStop( &card->nic, 2 ) )
    {
        Service( card );
        if( pass++ % 128 == 0 ) JgNetSetLink( card->nic.adapter, CardLinkUp( &card->nic ) );
    }
}

static NTSTATUS CardRun( NIC* nic ) { return NicThread( nic, PollThread ); }

#pragma clang attribute pop         /* jgnic.h에서 시작한 것 */
