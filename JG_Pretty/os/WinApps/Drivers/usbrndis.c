/*
 * usbrndis.c - USB 네트워크(RNDIS) 드라이버 usbrndis.sys
 *
 * 휴대폰의 USB 테더링과 RNDIS 방식의 USB 네트워크 장치를 다룬다. 커널에는 이 장치의 드라이버가 없다.
 * 장치 ID는 usbrndis.inf에 있다.
 */

#include "jgnic.h"

#define MSG_PACKET          0x00000001U
#define MSG_INITIALIZE      0x00000002U
#define MSG_HALT            0x00000003U
#define MSG_QUERY           0x00000004U
#define MSG_SET             0x00000005U
#define MSG_COMPLETE        0x80000000U

#define OID_PACKET_FILTER   0x0001010EU
#define OID_MAC_ADDRESS     0x01010101U
#define FILTER_ALL          0x0000000FU     /* 자기 주소, 멀티캐스트, 브로드캐스트 */

#define PACKET_HEADER       44
#define RX_SIZE             16384
#define CONTROL_SIZE        1024
#define FRAME_SIZE          1536
#define QUEUE_SLOTS         64
#define POOL_TAG            'sidR'

typedef struct { ULONG length; UCHAR data[ PACKET_HEADER + FRAME_SIZE ]; } FRAME;

typedef struct
{
    NIC        nic;
    UCHAR      controlInterface, bulkIn, bulkOut;
    USHORT     outPacketSize;
    ULONG      requestId;
    ULONG*     control;                     /* 명령과 응답 */
    UCHAR*     rx;
    FRAME*     queue;
    KSPIN_LOCK queueLock;
    KEVENT     queued;
    ULONG      queueHead, queueCount;
} CARD;

static const ULONG CardExtensionSize = sizeof( CARD );

static void SleepMs( ULONG ms )
{
    LARGE_INTEGER interval;
    interval.QuadPart = -( LONGLONG )ms * 10000;
    KeDelayExecutionThread( KernelMode, FALSE, &interval );
}

/* card->control의 명령을 보내고 같은 자리에 응답을 받는다 */
static NTSTATUS Command( CARD* card, ULONG length )
{
    ULONG* m = card->control;
    ULONG type = m[ 0 ], id = ++card->requestId, attempt;
    m[ 1 ] = length;
    m[ 2 ] = id;
    NTSTATUS status = JgUsbControl( card->nic.pdo, 0x21, 0x00, 0, card->controlInterface, m, ( USHORT )length );
    if( !NT_SUCCESS( status ) ) return status;
    for( attempt = 0 ; attempt < 50 ; attempt++ )
    {
        SleepMs( attempt < 5 ? 2 : 20 );
        memset( m, 0, CONTROL_SIZE );
        status = JgUsbControl( card->nic.pdo, 0xA1, 0x01, 0, card->controlInterface, m, CONTROL_SIZE );
        if( status == STATUS_DEVICE_NOT_CONNECTED ) return status;
        if( NT_SUCCESS( status ) && m[ 0 ] == ( type | MSG_COMPLETE ) && m[ 2 ] == id )
            return m[ 3 ] ? STATUS_IO_DEVICE_ERROR : STATUS_SUCCESS;
    }
    return STATUS_IO_TIMEOUT;
}

static NTSTATUS CardStart( NIC* nic )
{
    CARD* card = ( CARD* )nic;
    JG_USB_ENDPOINT ep;
    ULONG i, *m;
    NTSTATUS status;

    for( i = 0 ; NT_SUCCESS( JgUsbGetEndpoint( nic->pdo, i, &ep ) ) ; i++ )
    {
        if( ep.Type == 3 && ep.InterfaceClass != 0x0A ) card->controlInterface = ep.Interface;
        if( ep.Type != 2 ) continue;
        if( ( ep.Address & 0x80 ) && !card->bulkIn ) card->bulkIn = ep.Address;
        if( !( ep.Address & 0x80 ) && !card->bulkOut )
        {
            card->bulkOut = ep.Address;
            card->outPacketSize = ep.MaxPacketSize;
        }
    }
    if( !card->bulkIn || !card->bulkOut || !card->outPacketSize ) return STATUS_DEVICE_CONFIGURATION_ERROR;

    card->control = ( ULONG* )ExAllocatePoolWithTag( NonPagedPoolNx, CONTROL_SIZE, POOL_TAG );
    card->rx = ( UCHAR* )ExAllocatePoolWithTag( NonPagedPoolNx, RX_SIZE, POOL_TAG );
    card->queue = ( FRAME* )ExAllocatePoolWithTag( NonPagedPoolNx, sizeof( FRAME ) * QUEUE_SLOTS, POOL_TAG );
    KeInitializeEvent( &card->queued, SynchronizationEvent, FALSE );
    card->queueHead = card->queueCount = 0;
    if( !card->control || !card->rx || !card->queue ) status = STATUS_INSUFFICIENT_RESOURCES;
    else
    {
        m = card->control;
        memset( m, 0, CONTROL_SIZE );
        m[ 0 ] = MSG_INITIALIZE;
        m[ 3 ] = 1;                             /* RNDIS 1.0 */
        m[ 5 ] = RX_SIZE;
        status = Command( card, 24 );
        if( NT_SUCCESS( status ) )
        {
            memset( m, 0, CONTROL_SIZE );
            m[ 0 ] = MSG_QUERY;
            m[ 3 ] = OID_MAC_ADDRESS;
            m[ 4 ] = 48;
            m[ 5 ] = 20;
            status = Command( card, 28 + 48 );
            if( NT_SUCCESS( status ) && ( m[ 4 ] != 6 || m[ 5 ] > CONTROL_SIZE - 8 - 6 ) ) status = STATUS_IO_DEVICE_ERROR;
            if( NT_SUCCESS( status ) ) memcpy( nic->mac, ( UCHAR* )( m + 2 ) + m[ 5 ], 6 );
        }
        if( NT_SUCCESS( status ) )
        {
            memset( m, 0, CONTROL_SIZE );
            m[ 0 ] = MSG_SET;
            m[ 3 ] = OID_PACKET_FILTER;
            m[ 4 ] = 4;
            m[ 5 ] = 20;
            m[ 7 ] = FILTER_ALL;
            status = Command( card, 32 );
        }
    }
    if( NT_SUCCESS( status ) )
        DbgPrint( "in 0x%02X out 0x%02X mac %02X:%02X:%02X:%02X:%02X:%02X", card->bulkIn, card->bulkOut,
                  nic->mac[ 0 ], nic->mac[ 1 ], nic->mac[ 2 ], nic->mac[ 3 ], nic->mac[ 4 ], nic->mac[ 5 ] );
    else
        CardStop( nic );
    return status;
}

static void CardStop( NIC* nic )
{
    CARD* card = ( CARD* )nic;
    if( card->control )
    {
        card->control[ 0 ] = MSG_HALT;          /* 이미 뽑혔으면 실패해도 된다 */
        card->control[ 1 ] = 12;
        card->control[ 2 ] = ++card->requestId;
        JgUsbControl( nic->pdo, 0x21, 0x00, 0, card->controlInterface, card->control, 12 );
        ExFreePoolWithTag( card->control, POOL_TAG );
    }
    if( card->rx ) ExFreePoolWithTag( card->rx, POOL_TAG );
    if( card->queue ) ExFreePoolWithTag( card->queue, POOL_TAG );
    card->control = NULL;
    card->rx = NULL;
    card->queue = NULL;
}

static BOOLEAN CardLinkUp( NIC* nic ) { ( void )nic; return TRUE; }

/* USB 전송은 기다려야 하므로 여기서는 대기열에 넣기만 한다 */
static BOOLEAN NTAPI CardSend( PVOID context, const void* frame, ULONG length )
{
    CARD* card = ( CARD* )context;
    BOOLEAN queued = FALSE;
    if( length > 1518 ) return FALSE;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc( &card->queueLock );
    if( card->queueCount < QUEUE_SLOTS )
    {
        FRAME* f = &card->queue[ ( card->queueHead + card->queueCount ) % QUEUE_SLOTS ];
        ULONG* m = ( ULONG* )f->data;
        memset( m, 0, PACKET_HEADER );
        m[ 0 ] = MSG_PACKET;
        m[ 1 ] = PACKET_HEADER + length;
        m[ 2 ] = PACKET_HEADER - 8;             /* 데이터의 위치 (이 칸부터 센다) */
        m[ 3 ] = length;
        memcpy( f->data + PACKET_HEADER, frame, length );
        f->length = PACKET_HEADER + length;
        if( f->length % card->outPacketSize == 0 ) f->data[ f->length++ ] = 0;  /* 전송의 끝을 알리는 짧은 패킷이 된다 */
        card->queueCount++;
        queued = TRUE;
    }
    KeReleaseSpinLock( &card->queueLock, irql );
    if( queued ) KeSetEvent( &card->queued, 0, FALSE );
    return queued;
}

static void NTAPI SendThread( PVOID context )
{
    CARD* card = ( CARD* )context;
    LARGE_INTEGER timeout;
    ULONG done;
    timeout.QuadPart = -100 * 10000LL;
    while( !NicWaitStop( &card->nic, 0 ) )
    {
        KeWaitForSingleObject( &card->queued, Executive, KernelMode, FALSE, &timeout );
        while( card->queueCount > 0 && card->nic.running )
        {
            FRAME* f = &card->queue[ card->queueHead ];
            NTSTATUS status = JgUsbBulk( card->nic.pdo, card->bulkOut, f->data, f->length, 1000, &done );
            if( status == STATUS_DEVICE_NOT_CONNECTED ) return;
            KIRQL irql = KeAcquireSpinLockRaiseToDpc( &card->queueLock );
            card->queueHead = ( card->queueHead + 1 ) % QUEUE_SLOTS;
            card->queueCount--;
            KeReleaseSpinLock( &card->queueLock, irql );
        }
    }
}

static void NTAPI ReceiveThread( PVOID context )
{
    CARD* card = ( CARD* )context;
    while( !NicWaitStop( &card->nic, 0 ) )
    {
        ULONG received = 0, at = 0;
        NTSTATUS status = JgUsbBulk( card->nic.pdo, card->bulkIn, card->rx, RX_SIZE, 200, &received );
        if( status == STATUS_DEVICE_NOT_CONNECTED ) return;
        if( !NT_SUCCESS( status ) && NicWaitStop( &card->nic, 5 ) ) return;
        while( at + PACKET_HEADER <= received )             /* 한 번에 여러 프레임이 올 수 있다 */
        {
            const ULONG* m = ( const ULONG* )( card->rx + at );
            ULONG size = m[ 1 ], offset = m[ 2 ], length = m[ 3 ];
            if( m[ 0 ] != MSG_PACKET || size < PACKET_HEADER || size > received - at ||
                offset > size - 8 || length > size - 8 - offset )
                break;
            if( length <= 1518 ) JgNetIndicateReceive( card->nic.adapter, card->rx + at + 8 + offset, length );
            at += size;
        }
    }
}

static NTSTATUS CardRun( NIC* nic )
{
    NTSTATUS status = NicThread( nic, ReceiveThread );
    return NT_SUCCESS( status ) ? NicThread( nic, SendThread ) : status;
}

static BOOLEAN NTAPI CardInterrupt( PVOID interrupt, PVOID context ) { ( void )interrupt; ( void )context; return FALSE; }
static void NTAPI CardDpc( KDPC* dpc, PVOID context, PVOID arg1, PVOID arg2 ) { ( void )dpc; ( void )context; ( void )arg1; ( void )arg2; }

#pragma clang attribute pop         /* jgnic.h에서 시작한 것 */
