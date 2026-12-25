/**
 *  file    DriverNdis.c
 *  brief   ndis.sys: Windows 네트워크 카드 드라이버(NDIS 6.x 미니포트)를 실행한다
 *
 *  드라이버의 초기화, 송신, 수신, OID 요청을 JG OS의 네트워크 스택에 잇는다. 구조체의 배치는
 *  Windows Driver Kit 문서의 64비트 배치이다. 선 방식 인터럽트를 쓰고, 인터럽트가 오지 않는
 *  컴퓨터에서도 동작하도록 1ms마다 드라이버의 처리 함수를 한 번 더 부른다.
 */

#include "DriverKernel.h"
#include "DriverInf.h"
#include "AssemblyUtility.h"
#include "DebugLog.h"
#include "DynamicMemory.h"
#include "Utility.h"

#define ND_MAX_MINIPORTS        8
#define ND_TX_BUFFERS           1024            // 드라이버는 보낸 것을 모아서 늦게 돌려준다. 가장 큰 송신 링보다 많아야 한다
#define ND_TX_SIZE              1536
#define ND_VERSION              0x0006003C      // NDIS 6.60
#define ND_TIMEOUT_MS           10000

typedef int  NDIS_STATUS;
typedef PVOID NDIS_HANDLE;
#define NDIS_STATUS_SUCCESS             0
#define NDIS_STATUS_PENDING             0x103
#define NDIS_STATUS_FAILURE             ( ( NDIS_STATUS )0xC0000001 )
#define NDIS_STATUS_RESOURCES           ( ( NDIS_STATUS )0xC000009A )
#define NDIS_STATUS_NOT_SUPPORTED       ( ( NDIS_STATUS )0xC00000BB )
#define NDIS_STATUS_BAD_VERSION         ( ( NDIS_STATUS )0xC0010004 )
#define NDIS_STATUS_BUFFER_TOO_SHORT    ( ( NDIS_STATUS )0xC0010016 )
#define NDIS_STATUS_LINK_STATE          0x40010017
#define NDIS_STATUS_MEDIA_CONNECT       0x4001000B
#define NDIS_STATUS_MEDIA_DISCONNECT    0x4001000C

#define OID_GEN_CURRENT_PACKET_FILTER   0x0001010E
#define OID_GEN_CURRENT_LOOKAHEAD       0x0001010F
#define OID_802_3_MULTICAST_LIST        0x01010103
#define OID_802_3_CURRENT_ADDRESS       0x01010102

/* ---------------------------------------------------------------------------
 * 구조체
 * ------------------------------------------------------------------------- */
typedef struct { UCHAR Type, Revision; USHORT Size; } NDIS_HEADER;

typedef struct _NET_BUFFER
{
    struct _NET_BUFFER* Next;
    MDL*                CurrentMdl;
    ULONG               CurrentMdlOffset;
    ULONGLONG           DataLength;             // 문서의 stDataLength. 드라이버는 하위 32비트를 읽는다
    MDL*                MdlChain;
    ULONG               DataOffset;
    USHORT              ChecksumBias __attribute__(( aligned( 16 ) )), Reserved;
    NDIS_HANDLE         NdisPoolHandle;
    PVOID               NdisReserved[ 2 ];
    PVOID               ProtocolReserved[ 6 ];
    PVOID               MiniportReserved[ 4 ];
    PHYSICAL_ADDRESS    DataPhysicalAddress;
    PVOID               ScatterGatherList;
} __attribute__(( aligned( 16 ) )) NET_BUFFER;

typedef struct _NET_BUFFER_LIST_CONTEXT
{
    struct _NET_BUFFER_LIST_CONTEXT* Next;
    USHORT Size, Offset;
    UCHAR  Data[] __attribute__(( aligned( 16 ) ));
} NET_BUFFER_LIST_CONTEXT;

typedef struct _NET_BUFFER_LIST
{
    struct _NET_BUFFER_LIST* Next;
    NET_BUFFER*              FirstNetBuffer;
    NET_BUFFER_LIST_CONTEXT* Context;
    struct _NET_BUFFER_LIST* ParentNetBufferList;
    NDIS_HANDLE              NdisPoolHandle;
    PVOID                    NdisReserved[ 2 ] __attribute__(( aligned( 16 ) ));
    PVOID                    ProtocolReserved[ 4 ];
    PVOID                    MiniportReserved[ 2 ];
    PVOID                    Scratch;
    NDIS_HANDLE              SourceHandle;
    ULONG                    NblFlags;
    LONG                     ChildRefCount;
    ULONG                    Flags;
    NDIS_STATUS              Status;
    PVOID                    NetBufferListInfo[ 40 ];
} __attribute__(( aligned( 16 ) )) NET_BUFFER_LIST;

DK_CHECK( nb,  DK_OFFSET( NET_BUFFER, DataLength ) == 0x18 && DK_OFFSET( NET_BUFFER, DataOffset ) == 0x28 && DK_OFFSET( NET_BUFFER, ChecksumBias ) == 0x30 &&
               DK_OFFSET( NET_BUFFER, ProtocolReserved ) == 0x50 && DK_OFFSET( NET_BUFFER, MiniportReserved ) == 0x80 && DK_OFFSET( NET_BUFFER, ScatterGatherList ) == 0xA8 );
DK_CHECK( nbl, DK_OFFSET( NET_BUFFER_LIST, NdisReserved ) == 0x30 && DK_OFFSET( NET_BUFFER_LIST, Scratch ) == 0x70 &&
               DK_OFFSET( NET_BUFFER_LIST, NblFlags ) == 0x80 && DK_OFFSET( NET_BUFFER_LIST, NetBufferListInfo ) == 0x90 );

typedef struct _NDIS_OID_REQUEST
{
    NDIS_HEADER  Header;
    ULONG        RequestType, PortNumber, Timeout;
    PVOID        RequestId;
    NDIS_HANDLE  RequestHandle;
    ULONG        Oid;
    PVOID        InformationBuffer;
    ULONG        InformationBufferLength, BytesDone, BytesNeeded, Method[ 5 ];
    PVOID        NdisReserved[ 16 ], MiniportReserved[ 2 ], SourceReserved[ 2 ];
    UCHAR        SupportedRevision, Reserved1;
    USHORT       Reserved2;
    ULONGLONG    Tail[ 4 ];
} NDIS_OID_REQUEST;
DK_CHECK( oid, DK_OFFSET( NDIS_OID_REQUEST, RequestId ) == 16 && DK_OFFSET( NDIS_OID_REQUEST, InformationBuffer ) == 40 );

struct _ND_MINIPORT;
typedef struct
{
    NDIS_HEADER Header;
    UCHAR       MajorNdisVersion, MinorNdisVersion, MajorDriverVersion, MinorDriverVersion;
    ULONG       Flags;
    NDIS_STATUS ( NTAPI *SetOptions )( NDIS_HANDLE driver, NDIS_HANDLE context );
    NDIS_STATUS ( NTAPI *Initialize )( NDIS_HANDLE miniport, NDIS_HANDLE driverContext, PVOID parameters );
    void        ( NTAPI *Halt )( NDIS_HANDLE context, ULONG action );
    void        ( NTAPI *Unload )( DRIVER_OBJECT* driver );
    NDIS_STATUS ( NTAPI *Pause )( NDIS_HANDLE context, PVOID parameters );
    NDIS_STATUS ( NTAPI *Restart )( NDIS_HANDLE context, PVOID parameters );
    NDIS_STATUS ( NTAPI *OidRequest )( NDIS_HANDLE context, NDIS_OID_REQUEST* request );
    void        ( NTAPI *Send )( NDIS_HANDLE context, NET_BUFFER_LIST* list, ULONG port, ULONG flags );
    void        ( NTAPI *Return )( NDIS_HANDLE context, NET_BUFFER_LIST* list, ULONG flags );
    void        ( NTAPI *CancelSend )( NDIS_HANDLE context, PVOID id );
    BOOLEAN     ( NTAPI *CheckForHang )( NDIS_HANDLE context );
    NDIS_STATUS ( NTAPI *Reset )( NDIS_HANDLE context, BOOLEAN* addressingReset );
    void        ( NTAPI *PnpEvent )( NDIS_HANDLE context, PVOID event );
    void        ( NTAPI *Shutdown )( NDIS_HANDLE context, ULONG action );
    void        ( NTAPI *CancelOid )( NDIS_HANDLE context, PVOID id );
    PVOID       Direct[ 3 ];
} NDIS_CHARACTERISTICS;
DK_CHECK( chars, DK_OFFSET( NDIS_CHARACTERISTICS, SetOptions ) == 16 && DK_OFFSET( NDIS_CHARACTERISTICS, Send ) == 72 &&
                 DK_OFFSET( NDIS_CHARACTERISTICS, CancelOid ) == 128 );

typedef struct
{
    NDIS_HEADER Header;
    ULONG       Flags;
    PVOID       AllocatedResources, IMDeviceInstanceContext, MiniportAddDeviceContext;
    ULONG       IfIndex;
    ULONGLONG   NetLuid;
    PVOID       DefaultPortAuthStates, PciDeviceCustomProperties;
} NDIS_INIT_PARAMETERS;

typedef struct
{
    NDIS_HEADER Header;
    NDIS_HANDLE MiniportAdapterContext;
    ULONG       AttributeFlags, CheckForHangTimeInSeconds, InterfaceType;
} NDIS_REGISTRATION_ATTRIBUTES;

typedef struct
{
    NDIS_HEADER Header;
    ULONG       Flags, MediaType, PhysicalMediumType, MtuSize;
    ULONGLONG   MaxXmitLinkSpeed, XmitLinkSpeed, MaxRcvLinkSpeed, RcvLinkSpeed;
    ULONG       MediaConnectState, MediaDuplexState, LookaheadSize;
    PVOID       PowerManagementCapabilities;
    ULONG       MacOptions, SupportedPacketFilters, MaxMulticastListSize;
    USHORT      MacAddressLength;
    UCHAR       PermanentMacAddress[ 32 ], CurrentMacAddress[ 32 ];
} NDIS_GENERAL_ATTRIBUTES;
DK_CHECK( general, DK_OFFSET( NDIS_GENERAL_ATTRIBUTES, MediaConnectState ) == 56 && DK_OFFSET( NDIS_GENERAL_ATTRIBUTES, MacAddressLength ) == 92 &&
                   DK_OFFSET( NDIS_GENERAL_ATTRIBUTES, CurrentMacAddress ) == 126 );

typedef struct
{
    NDIS_HEADER Header;
    BOOLEAN ( NTAPI *Isr )( NDIS_HANDLE context, BOOLEAN* queueDpc, ULONG* targets );
    void    ( NTAPI *Dpc )( NDIS_HANDLE context, PVOID dpcContext, PVOID throttle, PVOID reserved );
    PVOID   Disable, Enable;
    BOOLEAN MsiSupported, MsiSyncWithAllMessages;
    PVOID   MessageIsr, MessageDpc, DisableMessage, EnableMessage;
    ULONG   InterruptType;                      // 1: 선 방식
    PVOID   MessageInfoTable;
} NDIS_INTERRUPT_CHARACTERISTICS;
DK_CHECK( interrupt, DK_OFFSET( NDIS_INTERRUPT_CHARACTERISTICS, MessageIsr ) == 48 && DK_OFFSET( NDIS_INTERRUPT_CHARACTERISTICS, InterruptType ) == 80 );

typedef struct
{
    NDIS_HEADER Header;
    ULONG       Flags, MaximumPhysicalMapping;
    void        ( NTAPI *ProcessList )( DEVICE_OBJECT* device, PVOID reserved, SCATTER_GATHER_LIST* list, PVOID context );
    void        ( NTAPI *SharedMemoryComplete )( NDIS_HANDLE context, PVOID address, PHYSICAL_ADDRESS* physical, ULONG length, PVOID allocateContext );
    ULONG       ScatterGatherListSize;
} NDIS_SG_DMA_DESCRIPTION;

typedef struct
{
    NDIS_HEADER Header;
    NDIS_HANDLE SourceHandle;
    ULONG       PortNumber, StatusCode, Flags;
    NDIS_HANDLE DestinationHandle;
    PVOID       RequestId, StatusBuffer;
    ULONG       StatusBufferSize;
} NDIS_STATUS_INDICATION;
DK_CHECK( status, DK_OFFSET( NDIS_STATUS_INDICATION, StatusCode ) == 20 && DK_OFFSET( NDIS_STATUS_INDICATION, StatusBuffer ) == 48 );

typedef struct { NDIS_HEADER Header; UCHAR ProtocolId; BOOLEAN AllocateNetBuffer; USHORT ContextSize; ULONG PoolTag, DataSize, Flags; } NDIS_NBL_POOL_PARAMETERS;
typedef struct { NDIS_HEADER Header; ULONG PoolTag, DataSize; } NDIS_NB_POOL_PARAMETERS;
typedef void ( NTAPI *NDIS_TIMER_ROUTINE )( PVOID, PVOID context, PVOID, PVOID );
typedef struct { NDIS_HEADER Header; ULONG AllocationTag; NDIS_TIMER_ROUTINE TimerFunction; PVOID FunctionContext; } NDIS_TIMER_CHARACTERISTICS;
typedef struct { NDIS_HEADER Header; PVOID Handler[ 4 ]; } NDIS_OPTIONAL_HANDLERS;
typedef struct { NDIS_HEADER Header; NDIS_HANDLE NdisHandle; ULONG Flags; } NDIS_CONFIGURATION_OBJECT;
typedef struct { USHORT Length, MaximumLength; const char* Buffer; } NDIS_ANSI_STRING;
typedef struct { ULONG ParameterType; union { ULONG IntegerData; UNICODE_STRING StringData; } u; } NDIS_PARAMETER;
typedef struct { KSPIN_LOCK SpinLock; KIRQL OldIrql; } NDIS_SPIN_LOCK;
typedef struct { KIRQL OldIrql; UCHAR LockState, Flags; } NDIS_LOCK_STATE;

/* ---------------------------------------------------------------------------
 * 어댑터
 * ------------------------------------------------------------------------- */
typedef struct
{
    DRIVER_OBJECT*       object;
    NDIS_CHARACTERISTICS c;
    NDIS_HANDLE          context;
    NDIS_STATUS          ( NTAPI *addDevice )( NDIS_HANDLE miniport, NDIS_HANDLE driverContext );
    void                 ( NTAPI *removeDevice )( NDIS_HANDLE addContext );
} ND_DRIVER;

typedef struct { NET_BUFFER_LIST nbl; NET_BUFFER nb; MDL mdl; QWORD pages[ 2 ]; BYTE data[ ND_TX_SIZE ]; } ND_TX;

typedef struct
{
    struct _ND_MINIPORT*           mp;
    NDIS_INTERRUPT_CHARACTERISTICS c;
    PVOID                          context;
    PVOID                          connection;  // NULL이면 IRQ가 없어 폴링으로만 동작한다
    KDPC                           dpc;
    volatile BOOL                  active;
} ND_INTERRUPT;

typedef struct _ND_MINIPORT
{
    DEVICE_OBJECT   *pdo, *fdo, *next;
    ND_DRIVER*      driver;
    NDIS_HANDLE     context, addContext;
    CM_RESOURCE_LIST resources;
    ULONG           hangSeconds;
    QWORD           hangAt;
    BOOL            initialized, haveGeneral, hangQueued;
    volatile BOOL   running, link;              // running: 송신과 수신을 주고받는다
    BYTE            mac[ 6 ];
    PVOID           adapter;                    // JgNetRegisterAdapter
    ND_INTERRUPT* volatile interrupt;
    KEVENT          done;                       // 늦게 끝나는 요청
    volatile NDIS_STATUS doneStatus;
    MUTEX           requestLock;
    DK_WORK         hangWork;
    ND_TX*          tx;
    NET_BUFFER_LIST* txFree;
    SPINLOCK        txLock;
} ND_MINIPORT;

static ND_MINIPORT* gs_miniports[ ND_MAX_MINIPORTS ];
static MUTEX_CREATE( gs_miniportLock );         // 폴링과 제거가 겹치지 않게 한다

static NDIS_STATUS nd_wait( ND_MINIPORT* mp, NDIS_STATUS status )
{
    if( status != NDIS_STATUS_PENDING ) return status;
    LARGE_INTEGER timeout;
    timeout.QuadPart = -( LONGLONG )ND_TIMEOUT_MS * 10000;
    if( dk_KeWaitForSingleObject( &mp->done, 0, 0, FALSE, &timeout ) != STATUS_SUCCESS ) return NDIS_STATUS_FAILURE;
    return mp->doneStatus;
}

static void nd_complete( ND_MINIPORT* mp, NDIS_STATUS status )
{
    mp->doneStatus = status;
    dk_KeSetEvent( &mp->done, 0, FALSE );
}

static NDIS_STATUS nd_set_oid( ND_MINIPORT* mp, ULONG oid, PVOID data, ULONG length )
{
    if( !mp->driver->c.OidRequest ) return NDIS_STATUS_NOT_SUPPORTED;
    // 늦게 끝나는 드라이버가 계속 쓸 수 있으므로 스택에 두지 않는다
    NDIS_OID_REQUEST* r = ( NDIS_OID_REQUEST* )AllocateMemory( sizeof( NDIS_OID_REQUEST ) + length );
    if( !r ) return NDIS_STATUS_RESOURCES;
    MemSet( r, 0, sizeof( *r ) );
    r->Header.Type = 0x96;
    r->Header.Revision = 1;
    r->Header.Size = 0xF0;
    r->RequestType = 1;                         // NdisRequestSetInformation
    r->Oid = oid;
    r->InformationBuffer = r + 1;
    r->InformationBufferLength = length;
    dk_memcpy( r + 1, data, length );
    Lock( &mp->requestLock );
    dk_KeClearEvent( &mp->done );
    mp->doneStatus = NDIS_STATUS_PENDING;
    NDIS_STATUS status = nd_wait( mp, mp->driver->c.OidRequest( mp->context, r ) );
    BOOL late = ( status == NDIS_STATUS_FAILURE && mp->doneStatus == NDIS_STATUS_PENDING ) ? TRUE : FALSE;
    Unlock( &mp->requestLock );
    if( status != NDIS_STATUS_SUCCESS ) DebugLog_Write( "NDIS", "OID 0x%X status=0x%X", oid, ( DWORD )status );
    if( !late ) FreeMemory( r );
    return status;
}

static void nd_set_filter( ND_MINIPORT* mp )
{
    ULONG lookahead = 256, filter = 0x0B;       // 자기 주소, 멀티캐스트, 브로드캐스트
    BYTE multicast[ 6 ] = { 0x01, 0x00, 0x5E, 0x00, 0x00, 0x01 };
    nd_set_oid( mp, OID_GEN_CURRENT_LOOKAHEAD, &lookahead, 4 );
    nd_set_oid( mp, OID_802_3_MULTICAST_LIST, multicast, 6 );
    nd_set_oid( mp, OID_GEN_CURRENT_PACKET_FILTER, &filter, 4 );
}

static void nd_link( ND_MINIPORT* mp, BOOL up )
{
    if( mp->link == up ) return;
    mp->link = up;
    DebugLog_Write( "NDIS", "%s link %s", dk_image_from_address( ( QWORD )mp->driver->object->DriverStart )->name, up ? "up" : "down" );
    if( mp->adapter ) dk_JgNetSetLink( mp->adapter, up );
}

/* ---------------------------------------------------------------------------
 * 송신
 * ------------------------------------------------------------------------- */
static BOOL nd_prepare_tx( ND_MINIPORT* mp )
{
    mp->tx = ( ND_TX* )AllocateMemory( sizeof( ND_TX ) * ND_TX_BUFFERS );
    if( !mp->tx ) return FALSE;
    MemSet( mp->tx, 0, sizeof( ND_TX ) * ND_TX_BUFFERS );
    for( int i = 0 ; i < ND_TX_BUFFERS ; i++ )
    {
        ND_TX* t = &mp->tx[ i ];
        t->nbl.Next = mp->txFree;
        mp->txFree = &t->nbl;
    }
    return TRUE;
}

static BOOLEAN NTAPI nd_send( PVOID context, const void* frame, ULONG length )
{
    ND_MINIPORT* mp = ( ND_MINIPORT* )context;
    if( !mp->running || length > ND_TX_SIZE || length < 14 ) return FALSE;
    LockForSpinLock( &mp->txLock );
    NET_BUFFER_LIST* nbl = mp->txFree;
    if( nbl ) mp->txFree = nbl->Next;
    UnlockForSpinLock( &mp->txLock );
    if( !nbl ) return FALSE;

    ND_TX* t = ( ND_TX* )nbl;
    ULONG size = MAX( length, 60 );
    dk_memcpy( t->data, frame, length );
    if( size > length ) MemSet( t->data + length, 0, ( int )( size - length ) );
    MemSet( &t->nbl, 0, sizeof( t->nbl ) + sizeof( t->nb ) + sizeof( t->mdl ) );
    t->mdl.Size = sizeof( MDL ) + 16;
    t->mdl.StartVa = ( PVOID )( ( QWORD )t->data & ~0xFFFULL );
    t->mdl.ByteOffset = ( ULONG )( QWORD )t->data & 0xFFF;
    t->mdl.ByteCount = size;
    t->mdl.MappedSystemVa = t->data;
    t->mdl.MdlFlags = MDL_SOURCE_IS_NONPAGED_POOL;
    dk_set_mdl_pages( &t->mdl );
    t->nb.CurrentMdl = t->nb.MdlChain = &t->mdl;
    t->nb.DataLength = size;
    t->nbl.FirstNetBuffer = &t->nb;
    t->nbl.SourceHandle = mp;
    mp->driver->c.Send( mp->context, nbl, 0, 1 );       // NDIS_SEND_FLAGS_DISPATCH_LEVEL
    return TRUE;
}

static void NTAPI nd_NdisMSendNetBufferListsComplete( ND_MINIPORT* mp, NET_BUFFER_LIST* list, ULONG flags )
{
    ( void )flags;
    while( list )
    {
        NET_BUFFER_LIST* next = list->Next;
        if( ( ND_TX* )list >= mp->tx && ( ND_TX* )list < mp->tx + ND_TX_BUFFERS )
        {
            LockForSpinLock( &mp->txLock );
            list->Next = mp->txFree;
            mp->txFree = list;
            UnlockForSpinLock( &mp->txLock );
        }
        list = next;
    }
}

/* ---------------------------------------------------------------------------
 * 수신
 * ------------------------------------------------------------------------- */
static ULONG nd_copy_out( const NET_BUFFER* nb, ULONGLONG skip, BYTE* out, ULONG length )
{
    ULONG done = 0;
    ULONGLONG offset = nb->CurrentMdlOffset + skip;
    for( const MDL* m = nb->CurrentMdl ; m && done < length ; m = m->Next )
    {
        if( offset >= m->ByteCount ) { offset -= m->ByteCount; continue; }
        ULONG part = ( ULONG )MIN( length - done, m->ByteCount - offset );
        const BYTE* from = ( m->MdlFlags & ( MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL ) ) ? ( const BYTE* )m->MappedSystemVa :
                           ( const BYTE* )( DK_MDL_PAGES( m )[ 0 ] << 12 ) + m->ByteOffset;
        dk_memcpy( out + done, from + offset, part );
        done += part;
        offset = 0;
    }
    return done;
}

static void NTAPI nd_NdisMIndicateReceiveNetBufferLists( ND_MINIPORT* mp, NET_BUFFER_LIST* list, ULONG port, ULONG count, ULONG flags )
{
    BYTE frame[ 1600 ];
    ( void )port; ( void )count;
    for( NET_BUFFER_LIST* l = list ; l && mp->running && mp->adapter ; l = l->Next )
        for( NET_BUFFER* nb = l->FirstNetBuffer ; nb ; nb = nb->Next )
        {
            ULONG length = ( ULONG )nb->DataLength;
            if( length < 14 || length > sizeof( frame ) || nd_copy_out( nb, 0, frame, length ) != length ) continue;
            dk_JgNetIndicateReceive( mp->adapter, frame, length );
        }
    // NDIS_RECEIVE_FLAGS_RESOURCES: 드라이버가 바로 되가져간다
    if( list && !( flags & 2 ) ) mp->driver->c.Return( mp->context, list, ( flags & 1 ) ? 1 : 0 );
}

/* ---------------------------------------------------------------------------
 * 상태
 * ------------------------------------------------------------------------- */
static void NTAPI nd_NdisMIndicateStatusEx( ND_MINIPORT* mp, const NDIS_STATUS_INDICATION* s )
{
    if( s->StatusCode == NDIS_STATUS_LINK_STATE && s->StatusBuffer && s->StatusBufferSize >= 8 )
        nd_link( mp, ( ( const ULONG* )s->StatusBuffer )[ 1 ] == 1 );   // MediaConnectStateConnected
    else if( s->StatusCode == NDIS_STATUS_MEDIA_CONNECT ) nd_link( mp, TRUE );
    else if( s->StatusCode == NDIS_STATUS_MEDIA_DISCONNECT ) nd_link( mp, FALSE );
}

static void NTAPI nd_NdisMOidRequestComplete( ND_MINIPORT* mp, NDIS_OID_REQUEST* request, NDIS_STATUS status ) { ( void )request; nd_complete( mp, status ); }
static void NTAPI nd_NdisMPauseComplete( ND_MINIPORT* mp ) { nd_complete( mp, NDIS_STATUS_SUCCESS ); }
static void NTAPI nd_NdisMRestartComplete( ND_MINIPORT* mp, NDIS_STATUS status ) { nd_complete( mp, status ); }
static void NTAPI nd_NdisMResetComplete( ND_MINIPORT* mp, NDIS_STATUS status, BOOLEAN addressing ) { ( void )addressing; nd_complete( mp, status ); }

static NDIS_STATUS nd_restart( ND_MINIPORT* mp )
{
    struct { NDIS_HEADER Header; PVOID Attributes; ULONG Flags; } p;
    MemSet( &p, 0, sizeof( p ) );
    p.Header.Type = 0x80;
    p.Header.Revision = 1;
    p.Header.Size = 20;
    if( !mp->driver->c.Restart ) { mp->running = TRUE; return NDIS_STATUS_SUCCESS; }
    Lock( &mp->requestLock );
    dk_KeClearEvent( &mp->done );
    NDIS_STATUS status = nd_wait( mp, mp->driver->c.Restart( mp->context, &p ) );
    Unlock( &mp->requestLock );
    if( status == NDIS_STATUS_SUCCESS ) mp->running = TRUE;
    return status;
}

static void nd_pause( ND_MINIPORT* mp )
{
    struct { NDIS_HEADER Header; ULONG Flags, Reason; } p;
    if( !mp->running ) return;
    MemSet( &p, 0, sizeof( p ) );
    p.Header.Type = 0x80;
    p.Header.Revision = 1;
    p.Header.Size = sizeof( p );
    p.Reason = 4;                               // NDIS_PAUSE_DETACH_FILTER와 같은 일반적인 정지
    mp->running = FALSE;
    if( !mp->driver->c.Pause ) return;
    Lock( &mp->requestLock );
    dk_KeClearEvent( &mp->done );
    nd_wait( mp, mp->driver->c.Pause( mp->context, &p ) );
    Unlock( &mp->requestLock );
}

/* ---------------------------------------------------------------------------
 * 인터럽트
 * ------------------------------------------------------------------------- */
static BOOL nd_isr_once( ND_INTERRUPT* i )
{
    BOOLEAN queue = FALSE;
    ULONG targets = 0;
    if( !i->active ) return FALSE;
    BOOL mine = i->c.Isr( i->context, &queue, &targets ) ? TRUE : FALSE;
    if( mine && queue ) dk_KeInsertQueueDpc( &i->dpc, NULL, NULL );
    return mine;
}

static BOOLEAN NTAPI nd_isr( PVOID connection, PVOID context ) { ( void )connection; return nd_isr_once( ( ND_INTERRUPT* )context ); }

static void NTAPI nd_dpc( KDPC* dpc, PVOID context, PVOID dpcContext, PVOID arg2 )
{
    ND_INTERRUPT* i = ( ND_INTERRUPT* )context;
    struct { NDIS_HEADER Header; ULONG MaxNbls, More; } throttle;
    ( void )arg2;
    if( !i->active ) return;
    MemSet( &throttle, 0, sizeof( throttle ) );
    throttle.Header.Type = 0x80;
    throttle.Header.Revision = 1;
    throttle.Header.Size = sizeof( throttle );
    throttle.MaxNbls = 0xFFFFFFFF;
    i->c.Dpc( i->context, dpcContext, &throttle, NULL );
    if( throttle.More & 1 ) dk_KeInsertQueueDpc( dpc, dpcContext, NULL );
}

static NDIS_STATUS NTAPI nd_NdisMRegisterInterruptEx( ND_MINIPORT* mp, PVOID context, NDIS_INTERRUPT_CHARACTERISTICS* c, NDIS_HANDLE* handle )
{
    *handle = NULL;
    if( !c->Isr || !c->Dpc ) return NDIS_STATUS_FAILURE;
    ND_INTERRUPT* i = ( ND_INTERRUPT* )AllocateMemory( sizeof( ND_INTERRUPT ) );
    if( !i ) return NDIS_STATUS_RESOURCES;
    MemSet( i, 0, sizeof( *i ) );
    dk_memcpy( &i->c, c, MIN( c->Header.Size, sizeof( i->c ) ) );
    i->mp = mp;
    i->context = context;
    dk_KeInitializeDpc( &i->dpc, nd_dpc, i );
    c->InterruptType = 1;                       // NDIS_CONNECT_LINE_BASED
    if( c->Header.Size >= 96 ) c->MessageInfoTable = NULL;
    *handle = i;                                // 등록이 끝나기 전에 인터럽트가 올 수 있다
    i->active = TRUE;
    const pciDev_t* pci = DriverManager_GetPci( mp->pdo );
    if( pci && pci->interruptPin && pci->irq < 16 &&
        !NT_SUCCESS( dk_IoConnectInterrupt( &i->connection, nd_isr, i, NULL, pci->irq, 5, 5, 0, TRUE, 1, FALSE ) ) )
        i->connection = NULL;
    mp->interrupt = i;
    return NDIS_STATUS_SUCCESS;
}

static void NTAPI nd_NdisMDeregisterInterruptEx( ND_INTERRUPT* i )
{
    if( !i ) return;
    dk_lock_interrupts();                       // 실행 중인 처리 함수가 끝나기를 기다린다
    i->active = FALSE;
    if( i->mp->interrupt == i ) i->mp->interrupt = NULL;
    dk_unlock_interrupts();
    if( i->connection ) dk_IoDisconnectInterrupt( i->connection );
    dk_KeRemoveQueueDpc( &i->dpc );
    dk_KeFlushQueuedDpcs();
    Sleep( 2 );                                 // 폴링이 이 객체를 놓을 때까지
    FreeMemory( i );
}

static BOOLEAN NTAPI nd_NdisMSynchronizeWithInterruptEx( ND_INTERRUPT* i, ULONG message, BOOLEAN ( NTAPI *routine )( PVOID ), PVOID context )
{
    ( void )i; ( void )message;
    KIRQL old = dk_raise( 5 );
    dk_lock_interrupts();
    BOOLEAN result = routine( context );
    dk_unlock_interrupts();
    dk_lower( old );
    return result;
}

static ULONG NTAPI nd_NdisMQueueDpc( ND_INTERRUPT* i, ULONG message, ULONG targets, PVOID context )
{
    ( void )message; ( void )targets;
    return dk_KeInsertQueueDpc( &i->dpc, context, NULL ) ? 1 : 0;
}

/* 응답하지 않는 카드를 다시 시작한다 (MiniportCheckForHangEx) */
static void nd_check_hang( DK_WORK* work )
{
    ND_MINIPORT* mp = ( ND_MINIPORT* )( ( BYTE* )work - DK_OFFSET( ND_MINIPORT, hangWork ) );
    Lock( &gs_miniportLock );
    if( mp->running && mp->driver->c.CheckForHang && mp->driver->c.CheckForHang( mp->context ) && mp->driver->c.Reset )
    {
        BOOLEAN addressing = FALSE;
        DebugLog_Write( "NDIS", "the adapter hangs: reset" );
        Lock( &mp->requestLock );
        dk_KeClearEvent( &mp->done );
        nd_wait( mp, mp->driver->c.Reset( mp->context, &addressing ) );
        Unlock( &mp->requestLock );
        nd_set_filter( mp );
    }
    mp->hangQueued = FALSE;
    Unlock( &gs_miniportLock );
}

void DriverNdis_Poll( void )
{
    for( int k = 0 ; k < ND_MAX_MINIPORTS ; k++ )
    {
        dk_lock_interrupts();                   // 어댑터를 지우는 쪽도 이 잠금을 쓴다
        ND_MINIPORT* mp = gs_miniports[ k ];
        ND_INTERRUPT* i = mp ? mp->interrupt : NULL;
        if( i && mp->initialized )
        {
            DK_CONTEXT context;
            dk_enter( &context );
            __asm__ volatile( "mov %0, %%cr8" : : "r"( 5ULL ) );
            nd_isr_once( i );
            dk_leave( &context );
        }
        if( mp && mp->running && !mp->hangQueued && GetTickCount() >= mp->hangAt )
        {
            mp->hangAt = GetTickCount() + mp->hangSeconds * 1000;
            mp->hangQueued = TRUE;
            dk_queue_work( &mp->hangWork );
        }
        dk_unlock_interrupts();
    }
}

/* ---------------------------------------------------------------------------
 * 장치의 시작과 제거
 * ------------------------------------------------------------------------- */
static void nd_halt( ND_MINIPORT* mp )
{
    if( !mp->initialized ) return;
    nd_pause( mp );
    if( mp->adapter ) dk_JgNetUnregisterAdapter( mp->adapter );
    mp->adapter = NULL;
    mp->driver->c.Halt( mp->context, 0 );       // NdisHaltDeviceDisabled
    mp->initialized = FALSE;
}

static NTSTATUS nd_start( ND_MINIPORT* mp, const CM_RESOURCE_LIST* resources )
{
    NDIS_INIT_PARAMETERS p;
    if( resources ) mp->resources = *resources;
    MemSet( &p, 0, sizeof( p ) );
    p.Header.Type = 0x81;
    p.Header.Revision = 1;
    p.Header.Size = 0x38;
    p.AllocatedResources = &mp->resources.Version;      // NDIS_RESOURCE_LIST: 버전, 개수, 자원
    p.MiniportAddDeviceContext = mp->addContext;
    p.IfIndex = 1;
    p.NetLuid = 6ULL << 48 | 1ULL << 24;                // 이더넷
    NDIS_STATUS status = mp->driver->c.Initialize( mp, mp->driver->context, &p );
    if( status != NDIS_STATUS_SUCCESS )
    {
        DebugLog_Write( "NDIS", "MiniportInitializeEx failed 0x%X", ( DWORD )status );
        return status < 0 ? status : STATUS_UNSUCCESSFUL;
    }
    mp->initialized = TRUE;
    status = mp->haveGeneral ? nd_restart( mp ) : STATUS_DEVICE_CONFIGURATION_ERROR;
    if( status == NDIS_STATUS_SUCCESS && !( mp->adapter = dk_JgNetRegisterAdapter( mp->mac, nd_send, mp, mp->link ) ) ) status = STATUS_INSUFFICIENT_RESOURCES;
    if( status != NDIS_STATUS_SUCCESS )
    {
        nd_halt( mp );
        return status < 0 ? status : STATUS_UNSUCCESSFUL;
    }
    nd_set_filter( mp );
    dk_JgNetSetLink( mp->adapter, mp->link );           // 등록하는 동안 바뀌었을 수 있다
    mp->hangAt = GetTickCount() + mp->hangSeconds * 1000;
    DebugLog_Write( "NDIS", "started NDIS %u.%u driver, MAC %X:%X:%X:%X:%X:%X, link %s", ( DWORD )mp->driver->c.MajorNdisVersion,
                    ( DWORD )mp->driver->c.MinorNdisVersion, ( DWORD )mp->mac[ 0 ], ( DWORD )mp->mac[ 1 ], ( DWORD )mp->mac[ 2 ],
                    ( DWORD )mp->mac[ 3 ], ( DWORD )mp->mac[ 4 ], ( DWORD )mp->mac[ 5 ], mp->link ? "up" : "down" );
    return STATUS_SUCCESS;
}

static void nd_surprise_removal( ND_MINIPORT* mp )
{
    struct { NDIS_HEADER Header; ULONG Port, Event; PVOID Buffer; ULONG Length; PVOID Reserved[ 2 ]; } e;
    MemSet( &e, 0, sizeof( e ) );
    e.Header.Type = 0x80;
    e.Header.Revision = 1;
    e.Header.Size = 0x30;
    e.Event = 2;                                        // NdisDevicePnPEventSurpriseRemoved
    if( mp->initialized && mp->driver->c.PnpEvent ) mp->driver->c.PnpEvent( mp->context, &e );
}

static ND_MINIPORT* nd_miniport( DEVICE_OBJECT* fdo ) { return *( ND_MINIPORT** )fdo->DeviceExtension; }

static void nd_remove( ND_MINIPORT* mp )
{
    Lock( &gs_miniportLock );
    nd_halt( mp );
    dk_lock_interrupts();
    for( int i = 0 ; i < ND_MAX_MINIPORTS ; i++ )
        if( gs_miniports[ i ] == mp ) gs_miniports[ i ] = NULL;
    dk_unlock_interrupts();
    Unlock( &gs_miniportLock );
    for( int i = 0 ; i < 5000 && mp->hangQueued ; i++ ) Sleep( 1 );
    if( mp->addContext && mp->driver->removeDevice ) mp->driver->removeDevice( mp->addContext );
    dk_IoDetachDevice( mp->next );
    dk_IoDeleteDevice( mp->fdo );
    if( mp->tx ) FreeMemory( mp->tx );
    FreeMemory( mp );
}

static NTSTATUS NTAPI nd_dispatch( DEVICE_OBJECT* device, IRP* irp )
{
    IO_STACK_LOCATION* s = IoGetCurrentIrpStackLocation( irp );
    ND_MINIPORT* mp = nd_miniport( device );
    NTSTATUS status = STATUS_SUCCESS;
    if( s->MajorFunction == IRP_MJ_PNP )
    {
        DEVICE_OBJECT* next = mp->next;
        if( s->MinorFunction == IRP_MN_START_DEVICE ) status = nd_start( mp, s->Parameters.StartDevice.AllocatedResourcesTranslated );
        else
        {
            if( s->MinorFunction == IRP_MN_SURPRISE_REMOVAL ) nd_surprise_removal( mp );
            else if( s->MinorFunction == IRP_MN_REMOVE_DEVICE ) nd_remove( mp );
            IoSkipCurrentIrpStackLocation( irp );
            return dk_IofCallDriver( next, irp );
        }
    }
    else if( s->MajorFunction != IRP_MJ_POWER ) status = STATUS_NOT_SUPPORTED;
    DriverKernel_CompleteRequest( irp, status );
    return status;
}

static ND_DRIVER* gs_drivers[ ND_MAX_MINIPORTS ];

static ND_DRIVER* nd_find_driver( const DRIVER_OBJECT* object )
{
    for( int i = 0 ; i < ND_MAX_MINIPORTS ; i++ )
        if( gs_drivers[ i ] && gs_drivers[ i ]->object == object ) return gs_drivers[ i ];
    return NULL;
}

static NTSTATUS NTAPI nd_add_device( DRIVER_OBJECT* object, DEVICE_OBJECT* pdo )
{
    ND_DRIVER* driver = nd_find_driver( object );
    DEVICE_OBJECT* fdo;
    ND_MINIPORT* mp = ( ND_MINIPORT* )AllocateMemory( sizeof( ND_MINIPORT ) );
    if( !mp ) return STATUS_INSUFFICIENT_RESOURCES;
    MemSet( mp, 0, sizeof( *mp ) );
    NTSTATUS status = driver ? dk_IoCreateDevice( object, sizeof( PVOID ), NULL, FILE_DEVICE_NETWORK, 0, FALSE, &fdo ) : STATUS_UNSUCCESSFUL;
    if( !NT_SUCCESS( status ) ) { FreeMemory( mp ); return status; }
    *( ND_MINIPORT** )fdo->DeviceExtension = mp;
    mp->pdo = pdo;
    mp->fdo = fdo;
    mp->driver = driver;
    mp->hangSeconds = 2;
    mp->hangWork.run = nd_check_hang;
    dk_KeInitializeEvent( &mp->done, SynchronizationEvent, FALSE );
    InitializeSpinLock( &mp->txLock );
    InitializeMutex( &mp->requestLock );
    int slot = -1;
    dk_lock_interrupts();
    for( int i = 0 ; i < ND_MAX_MINIPORTS && slot < 0 ; i++ ) if( !gs_miniports[ i ] ) gs_miniports[ slot = i ] = mp;
    dk_unlock_interrupts();
    mp->next = dk_IoAttachDeviceToDeviceStack( fdo, pdo );
    status = ( slot >= 0 && nd_prepare_tx( mp ) ) ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
    if( NT_SUCCESS( status ) && driver->addDevice ) status = driver->addDevice( mp, driver->context );
    if( !NT_SUCCESS( status ) ) nd_remove( mp );
    else fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return status;
}

/* ---------------------------------------------------------------------------
 * 드라이버 등록
 * ------------------------------------------------------------------------- */
static void NTAPI nd_unload( DRIVER_OBJECT* object )
{
    ND_DRIVER* d = nd_find_driver( object );
    if( d && d->c.Unload ) d->c.Unload( object );       // 여기서 NdisMDeregisterMiniportDriver()를 부른다
}

static NDIS_STATUS NTAPI nd_NdisMRegisterMiniportDriver( DRIVER_OBJECT* object, UNICODE_STRING* registry, NDIS_HANDLE context,
                                                         const NDIS_CHARACTERISTICS* c, NDIS_HANDLE* handle )
{
    ( void )registry;
    *handle = NULL;
    if( c->MajorNdisVersion != 6 || !c->Initialize || !c->Halt || !c->Send || !c->Return )
    {
        DebugLog_Write( "NDIS", "driver wants NDIS %u.%u: not supported", ( DWORD )c->MajorNdisVersion, ( DWORD )c->MinorNdisVersion );
        return NDIS_STATUS_BAD_VERSION;
    }
    ND_DRIVER* d = ( ND_DRIVER* )AllocateMemory( sizeof( ND_DRIVER ) );
    int slot = 0;
    while( slot < ND_MAX_MINIPORTS && gs_drivers[ slot ] ) slot++;
    if( !d || slot == ND_MAX_MINIPORTS )
    {
        if( d ) FreeMemory( d );
        return NDIS_STATUS_RESOURCES;
    }
    MemSet( d, 0, sizeof( *d ) );
    dk_memcpy( &d->c, c, MIN( c->Header.Size, sizeof( d->c ) ) );
    d->object = object;
    d->context = context;
    gs_drivers[ slot ] = d;
    *handle = d;
    object->DriverExtension->AddDevice = nd_add_device;
    object->DriverUnload = nd_unload;
    object->MajorFunction[ IRP_MJ_PNP ] = nd_dispatch;
    object->MajorFunction[ IRP_MJ_POWER ] = nd_dispatch;
    object->MajorFunction[ IRP_MJ_SYSTEM_CONTROL ] = nd_dispatch;
    if( d->c.SetOptions )
    {
        NDIS_STATUS status = d->c.SetOptions( d, context );
        if( status != NDIS_STATUS_SUCCESS )
        {
            gs_drivers[ slot ] = NULL;
            object->DriverExtension->AddDevice = NULL;
            *handle = NULL;
            FreeMemory( d );
            return status;
        }
    }
    return NDIS_STATUS_SUCCESS;
}

static void NTAPI nd_NdisMDeregisterMiniportDriver( ND_DRIVER* d )
{
    for( int i = 0 ; i < ND_MAX_MINIPORTS ; i++ )
        if( d && gs_drivers[ i ] == d ) { gs_drivers[ i ] = NULL; FreeMemory( d ); return; }
}

/* 선택 기능은 AddDevice 알림만 쓴다. 나머지(MSI-X 자원 고르기, 오프로드 등)는 부르지 않는다 */
static NDIS_STATUS NTAPI nd_NdisSetOptionalHandlers( ND_DRIVER* d, const NDIS_OPTIONAL_HANDLERS* h )
{
    if( h->Header.Type == 0x92 )                // NDIS_OBJECT_TYPE_MINIPORT_PNP_CHARACTERISTICS
    {
        d->addDevice = h->Handler[ 0 ];
        d->removeDevice = h->Handler[ 1 ];
    }
    return NDIS_STATUS_SUCCESS;
}

static NDIS_STATUS NTAPI nd_NdisMSetMiniportAttributes( ND_MINIPORT* mp, const NDIS_HEADER* a )
{
    if( a->Type == 0x9E )                       // 등록
    {
        const NDIS_REGISTRATION_ATTRIBUTES* r = ( const NDIS_REGISTRATION_ATTRIBUTES* )a;
        mp->context = r->MiniportAdapterContext;
        if( r->CheckForHangTimeInSeconds ) mp->hangSeconds = r->CheckForHangTimeInSeconds;
    }
    else if( a->Type == 0xA4 ) mp->addContext = ( ( const NDIS_REGISTRATION_ATTRIBUTES* )a )->MiniportAdapterContext;
    else if( a->Type == 0x9F )                  // 일반
    {
        const NDIS_GENERAL_ATTRIBUTES* g = ( const NDIS_GENERAL_ATTRIBUTES* )a;
        if( g->MediaType != 0 || g->MacAddressLength != 6 )
        {
            DebugLog_Write( "NDIS", "not an Ethernet adapter (medium %u)", g->MediaType );
            return NDIS_STATUS_NOT_SUPPORTED;
        }
        dk_memcpy( mp->mac, g->CurrentMacAddress, 6 );
        mp->haveGeneral = TRUE;
        nd_link( mp, g->MediaConnectState == 1 );
    }
    return NDIS_STATUS_SUCCESS;
}

/* ---------------------------------------------------------------------------
 * 설정 (INF의 AddReg)
 * ------------------------------------------------------------------------- */
typedef struct _ND_CONFIG_VALUE { struct _ND_CONFIG_VALUE* next; NDIS_PARAMETER p; WCHAR text[ 256 ]; } ND_CONFIG_VALUE;
typedef struct { const char* params; ND_CONFIG_VALUE* values; } ND_CONFIG;

static const char* const gs_forcedOff[] =       // JG OS의 네트워크 스택이 받을 수 없는 기능
    { "*RSS", "*RscIPv4", "*RscIPv6", "*UdpRsc", "*VMQ", "*SRIOV", "*PacketDirect", "*NdisPoll", "*HeaderDataSplit" };

static NDIS_STATUS nd_open_config( ND_MINIPORT* mp, NDIS_HANDLE* handle )
{
    ND_CONFIG* c = ( ND_CONFIG* )AllocateMemory( sizeof( ND_CONFIG ) );
    *handle = c;
    if( !c ) return NDIS_STATUS_RESOURCES;
    c->values = NULL;
    c->params = NULL;
    for( int i = 0 ; i < ND_MAX_MINIPORTS ; i++ )       // 드라이버 핸들로도 열 수 있다. 그때는 설정이 없다
        if( gs_miniports[ i ] == mp ) c->params = DriverManager_GetParams( mp->pdo );
    return NDIS_STATUS_SUCCESS;
}

static NDIS_STATUS NTAPI nd_NdisOpenConfigurationEx( const NDIS_CONFIGURATION_OBJECT* object, NDIS_HANDLE* handle )
{
    return nd_open_config( ( ND_MINIPORT* )object->NdisHandle, handle );
}

static void NTAPI nd_NdisCloseConfiguration( ND_CONFIG* c )
{
    while( c && c->values )
    {
        ND_CONFIG_VALUE* next = c->values->next;
        FreeMemory( c->values );
        c->values = next;
    }
    if( c ) FreeMemory( c );
}

static ULONG nd_number( const char* s, ULONG base )
{
    ULONG v = 0;
    if( s[ 0 ] == '0' && ( s[ 1 ] | 32 ) == 'x' ) { s += 2; base = 16; }
    for( ; ; s++ )
    {
        ULONG d = ( *s >= '0' && *s <= '9' ) ? ( ULONG )( *s - '0' ) : ( ( *s | 32 ) >= 'a' && ( *s | 32 ) <= 'f' ) ? ( ULONG )( ( *s | 32 ) - 'a' + 10 ) : 99;
        if( d >= base ) return v;
        v = v * base + d;
    }
}

static void NTAPI nd_NdisReadConfiguration( NDIS_STATUS* status, NDIS_PARAMETER** value, ND_CONFIG* c, const UNICODE_STRING* keyword, ULONG type )
{
    char name[ 96 ], kind = 's';
    const char* text = NULL;
    int n = MIN( keyword->Length / 2, 95 );
    for( int i = 0 ; i < n ; i++ ) name[ i ] = ( char )keyword->Buffer[ i ];
    name[ n ] = '\0';
    *value = NULL;
    *status = NDIS_STATUS_FAILURE;
    if( Inf_CompareText( name, "Environment" ) == 0 ) text = "1";
    else if( Inf_CompareText( name, "ProcessorType" ) == 0 ) text = "8";
    else if( Inf_CompareText( name, "NdisVersion" ) == 0 ) { text = "0x6003C"; }
    for( unsigned i = 0 ; i < sizeof( gs_forcedOff ) / sizeof( gs_forcedOff[ 0 ] ) ; i++ )
        if( Inf_CompareText( name, gs_forcedOff[ i ] ) == 0 ) text = "0";
    if( !text ) text = dk_find_param( c->params, name, &kind );
    if( !text ) return;
    ND_CONFIG_VALUE* v = ( ND_CONFIG_VALUE* )AllocateMemory( sizeof( ND_CONFIG_VALUE ) );
    if( !v ) { *status = NDIS_STATUS_RESOURCES; return; }
    MemSet( v, 0, sizeof( *v ) );
    v->next = c->values;
    c->values = v;
    v->p.ParameterType = type;
    if( type < 2 ) v->p.u.IntegerData = nd_number( text, ( type == 1 && kind != 'd' ) ? 16 : 10 );
    else
    {
        int k = 0;
        for( ; text[ k ] && k < 255 ; k++ ) v->text[ k ] = ( BYTE )text[ k ];
        v->p.ParameterType = 2;
        v->p.u.StringData.Buffer = v->text;
        v->p.u.StringData.Length = ( USHORT )( k * 2 );
        v->p.u.StringData.MaximumLength = ( USHORT )( k * 2 + 2 );
    }
    *value = &v->p;
    *status = NDIS_STATUS_SUCCESS;
}

static void NTAPI nd_NdisWriteConfiguration( NDIS_STATUS* status, ND_CONFIG* c, UNICODE_STRING* keyword, NDIS_PARAMETER* value )
{
    ( void )c; ( void )keyword; ( void )value;
    *status = NDIS_STATUS_SUCCESS;              // 저장하지 않는다
}
static void NTAPI nd_NdisReadNetworkAddress( NDIS_STATUS* status, PVOID* address, ULONG* length, ND_CONFIG* c )
{
    ( void )c;
    *address = NULL;
    *length = 0;
    *status = NDIS_STATUS_FAILURE;              // 카드에 적힌 주소를 쓴다
}
static void NTAPI nd_NdisOpenConfigurationKeyByName( NDIS_STATUS* status, ND_CONFIG* c, UNICODE_STRING* name, NDIS_HANDLE* key )
{
    ( void )c; ( void )name;
    *key = NULL;
    *status = NDIS_STATUS_FAILURE;
}
static void NTAPI nd_NdisOpenConfigurationKeyByIndex( NDIS_STATUS* status, ND_CONFIG* c, ULONG index, UNICODE_STRING* name, NDIS_HANDLE* key )
{
    ( void )index;
    nd_NdisOpenConfigurationKeyByName( status, c, name, key );
}

/* ---------------------------------------------------------------------------
 * 하드웨어 자원
 * ------------------------------------------------------------------------- */
static ULONG NTAPI nd_NdisMGetBusData( ND_MINIPORT* mp, ULONG space, ULONG offset, PVOID buffer, ULONG length )
{
    ( void )space;
    return DriverManager_ConfigSpace( mp->pdo, offset, buffer, length, FALSE );
}
static ULONG NTAPI nd_NdisMSetBusData( ND_MINIPORT* mp, ULONG space, ULONG offset, PVOID buffer, ULONG length )
{
    ( void )space;
    return DriverManager_ConfigSpace( mp->pdo, offset, buffer, length, TRUE );
}
static NDIS_STATUS NTAPI nd_NdisMMapIoSpace( PVOID* address, ND_MINIPORT* mp, PHYSICAL_ADDRESS physical, ULONG length )
{
    ( void )mp;
    *address = dk_MmMapIoSpace( physical, length, 0 );
    return *address ? NDIS_STATUS_SUCCESS : NDIS_STATUS_RESOURCES;
}
static void NTAPI nd_NdisMUnmapIoSpace( ND_MINIPORT* mp, PVOID address, ULONG length ) { ( void )mp; ( void )address; ( void )length; }
static NDIS_STATUS NTAPI nd_NdisMRegisterIoPortRange( PVOID* offset, ND_MINIPORT* mp, ULONG port, ULONG count )
{
    ( void )mp; ( void )count;
    *offset = ( PVOID )( QWORD )port;
    return NDIS_STATUS_SUCCESS;
}
static void NTAPI nd_NdisMGetDeviceProperty( ND_MINIPORT* mp, PVOID* pdo, PVOID* fdo, PVOID* next, PVOID* resources, PVOID* translated )
{
    if( pdo ) *pdo = mp->pdo;
    if( fdo ) *fdo = mp->fdo;
    if( next ) *next = mp->next;
    if( resources ) *resources = &mp->resources;
    if( translated ) *translated = &mp->resources;
}

static void NTAPI nd_NdisMAllocateSharedMemory( ND_MINIPORT* mp, ULONG length, BOOLEAN cached, PVOID* address, PHYSICAL_ADDRESS* physical )
{
    PHYSICAL_ADDRESS limit;
    ( void )mp; ( void )cached;
    limit.QuadPart = 0xFFFFFFFFLL;
    *address = dk_MmAllocateContiguousMemory( length, limit );
    physical->QuadPart = ( LONGLONG )( QWORD )*address;
    if( *address ) dk_memset( *address, 0, length );
}
static void NTAPI nd_NdisMFreeSharedMemory( ND_MINIPORT* mp, ULONG length, BOOLEAN cached, PVOID address, PHYSICAL_ADDRESS physical )
{
    ( void )mp; ( void )length; ( void )cached; ( void )physical;
    dk_MmFreeContiguousMemory( address );
}

typedef struct { ND_MINIPORT* mp; NDIS_SG_DMA_DESCRIPTION d; } ND_DMA;
typedef struct { DK_WORK work; ND_DMA* dma; ULONG length; PVOID context; } ND_SHARED_WORK;

static NDIS_STATUS NTAPI nd_NdisMRegisterScatterGatherDma( ND_MINIPORT* mp, NDIS_SG_DMA_DESCRIPTION* d, NDIS_HANDLE* handle )
{
    ND_DMA* dma = ( ND_DMA* )AllocateMemory( sizeof( ND_DMA ) );
    *handle = dma;
    if( !dma ) return NDIS_STATUS_RESOURCES;
    dma->mp = mp;
    dma->d = *d;
    d->ScatterGatherListSize = ( ULONG )( sizeof( SCATTER_GATHER_LIST ) + ( d->MaximumPhysicalMapping / 4096 + 16 ) * sizeof( SCATTER_GATHER_ELEMENT ) );
    return NDIS_STATUS_SUCCESS;
}
static void NTAPI nd_NdisMDeregisterScatterGatherDma( ND_DMA* dma ) { if( dma ) FreeMemory( dma ); }

static NDIS_STATUS NTAPI nd_NdisMAllocateNetBufferSGList( ND_DMA* dma, NET_BUFFER* nb, PVOID context, ULONG flags, PVOID buffer, ULONG size )
{
    SCATTER_GATHER_LIST* list = ( SCATTER_GATHER_LIST* )buffer;
    int count = dk_build_sg( nb->CurrentMdl, nb->CurrentMdlOffset, nb->DataLength, NULL, 0 );
    ULONG need = ( ULONG )( sizeof( SCATTER_GATHER_LIST ) + count * sizeof( SCATTER_GATHER_ELEMENT ) );
    ( void )flags;
    if( !count ) return NDIS_STATUS_FAILURE;
    BOOL own = ( !list || size < need ) ? TRUE : FALSE;
    if( own && ( list = ( SCATTER_GATHER_LIST* )AllocateMemory( need ) ) == NULL ) return NDIS_STATUS_RESOURCES;
    dk_build_sg( nb->CurrentMdl, nb->CurrentMdlOffset, nb->DataLength, list, count );
    list->Reserved = own ? 1 : 0;               // NdisMFreeNetBufferSGList()가 해제할 것
    KIRQL old = dk_raise( DISPATCH_LEVEL );
    dma->d.ProcessList( dma->mp->fdo, NULL, list, context );
    dk_lower( old );
    return NDIS_STATUS_SUCCESS;
}
static void NTAPI nd_NdisMFreeNetBufferSGList( ND_DMA* dma, SCATTER_GATHER_LIST* list, NET_BUFFER* nb )
{
    ( void )dma; ( void )nb;
    if( list && list->Reserved == 1 ) FreeMemory( list );
}

static void nd_shared_complete( DK_WORK* work )
{
    ND_SHARED_WORK w = *( ND_SHARED_WORK* )work;
    PVOID address;
    PHYSICAL_ADDRESS physical;
    FreeMemory( work );
    nd_NdisMAllocateSharedMemory( w.dma->mp, w.length, TRUE, &address, &physical );
    w.dma->d.SharedMemoryComplete( w.dma->mp->context, address, &physical, w.length, w.context );
}
static NDIS_STATUS NTAPI nd_NdisMAllocateSharedMemoryAsyncEx( ND_DMA* dma, ULONG length, BOOLEAN cached, PVOID context )
{
    ND_SHARED_WORK* w = ( ND_SHARED_WORK* )AllocateMemory( sizeof( ND_SHARED_WORK ) );
    ( void )cached;
    if( !w ) return NDIS_STATUS_RESOURCES;
    MemSet( w, 0, sizeof( *w ) );
    w->work.run = nd_shared_complete;
    w->dma = dma;
    w->length = length;
    w->context = context;
    dk_queue_work( &w->work );
    return NDIS_STATUS_PENDING;
}

/* ---------------------------------------------------------------------------
 * 메모리와 NET_BUFFER
 * ------------------------------------------------------------------------- */
static NDIS_STATUS NTAPI nd_NdisAllocateMemoryWithTag( PVOID* address, ULONG length, ULONG tag )
{
    *address = dk_ExAllocatePoolWithTag( 0, length, tag );
    return *address ? NDIS_STATUS_SUCCESS : NDIS_STATUS_RESOURCES;
}
static PVOID NTAPI nd_NdisAllocateMemoryWithTagPriority( NDIS_HANDLE handle, ULONG length, ULONG tag, ULONG priority )
{
    ( void )handle; ( void )priority;
    return dk_ExAllocatePoolWithTag( 0, length, tag );
}
static void NTAPI nd_NdisFreeMemory( PVOID address, ULONG length, ULONG flags ) { ( void )length; ( void )flags; dk_ExFreePoolWithTag( address, 0 ); }
static void NTAPI nd_NdisFreeMemoryWithTagPriority( NDIS_HANDLE handle, PVOID address, ULONG tag ) { ( void )handle; dk_ExFreePoolWithTag( address, tag ); }

static MDL* NTAPI nd_NdisAllocateMdl( NDIS_HANDLE handle, PVOID address, ULONG length ) { ( void )handle; return dk_allocate_mdl( address, length ); }
static void NTAPI nd_NdisFreeMdl( MDL* mdl ) { if( mdl ) FreeMemory( mdl ); }

/* 풀은 다 쓴 객체를 모아 두었다가 다시 준다. 메모리 할당기는 느리고 단위가 크다 */
typedef struct
{
    ULONG    kind;                              // 1: NET_BUFFER_LIST, 2: NET_BUFFER
    BOOL     withBuffer;
    ULONG    contextSize, dataSize, size;
    PVOID    free;
    SPINLOCK lock;
} ND_POOL;

static PVOID nd_pool_take( ND_POOL* p )
{
    LockForSpinLock( &p->lock );
    PVOID item = p->free;
    if( item ) p->free = *( PVOID* )item;
    UnlockForSpinLock( &p->lock );
    if( !item ) item = AllocateMemory( p->size );
    if( item ) dk_memset( item, 0, p->size - p->dataSize );
    return item;
}
static void nd_pool_give( ND_POOL* p, PVOID item )
{
    LockForSpinLock( &p->lock );
    *( PVOID* )item = p->free;
    p->free = item;
    UnlockForSpinLock( &p->lock );
}
static ND_POOL* nd_pool_create( ULONG kind, BOOL withBuffer, ULONG contextSize, ULONG dataSize )
{
    ND_POOL* p = ( ND_POOL* )AllocateMemory( sizeof( ND_POOL ) );
    if( !p ) return NULL;
    MemSet( p, 0, sizeof( *p ) );
    p->kind = kind;
    p->withBuffer = withBuffer;
    p->contextSize = contextSize ? ( ( contextSize + 15 ) & ~15U ) + sizeof( NET_BUFFER_LIST_CONTEXT ) : 0;
    p->dataSize = dataSize;
    p->size = ( kind == 1 ? sizeof( NET_BUFFER_LIST ) + p->contextSize : 0 ) + ( kind == 2 || withBuffer ? sizeof( NET_BUFFER ) : 0 );
    if( dataSize ) p->size += sizeof( MDL ) + ( dataSize / 4096 + 2 ) * 8 + dataSize;
    InitializeSpinLock( &p->lock );
    return p;
}
static void NTAPI nd_NdisFreeNetBufferListPool( ND_POOL* p )
{
    while( p && p->free )
    {
        PVOID next = *( PVOID* )p->free;
        FreeMemory( p->free );
        p->free = next;
    }
    if( p ) FreeMemory( p );
}
static NDIS_HANDLE NTAPI nd_NdisAllocateNetBufferListPool( NDIS_HANDLE handle, const NDIS_NBL_POOL_PARAMETERS* p )
{
    ( void )handle;
    return nd_pool_create( 1, p->AllocateNetBuffer ? TRUE : FALSE, p->ContextSize, p->AllocateNetBuffer ? p->DataSize : 0 );
}
static NDIS_HANDLE NTAPI nd_NdisAllocateNetBufferPool( NDIS_HANDLE handle, const NDIS_NB_POOL_PARAMETERS* p )
{
    ( void )handle;
    return nd_pool_create( 2, TRUE, 0, p->DataSize );
}

static void nd_set_current( NET_BUFFER* nb )
{
    ULONG offset = nb->DataOffset;
    MDL* m = nb->MdlChain;
    while( m && m->Next && offset >= m->ByteCount ) { offset -= m->ByteCount; m = m->Next; }
    nb->CurrentMdl = m;
    nb->CurrentMdlOffset = offset;
}

static void nd_init_buffer( ND_POOL* p, NET_BUFFER* nb, MDL* chain, ULONG offset, SIZE_T length )
{
    if( !chain && p->dataSize )                 // 데이터까지 함께 할당하는 풀
    {
        MDL* mdl = ( MDL* )( nb + 1 );
        BYTE* data = ( BYTE* )( mdl + 1 ) + ( p->dataSize / 4096 + 2 ) * 8;
        mdl->Size = ( CSHORT )( sizeof( MDL ) + ( p->dataSize / 4096 + 2 ) * 8 );
        mdl->StartVa = ( PVOID )( ( QWORD )data & ~0xFFFULL );
        mdl->ByteOffset = ( ULONG )( QWORD )data & 0xFFF;
        mdl->ByteCount = p->dataSize;
        mdl->MappedSystemVa = data;
        mdl->MdlFlags = MDL_SOURCE_IS_NONPAGED_POOL;
        dk_set_mdl_pages( mdl );
        chain = mdl;
    }
    nb->NdisPoolHandle = p;
    nb->MdlChain = chain;
    nb->DataOffset = offset;
    nb->DataLength = length;
    nd_set_current( nb );
}

static NET_BUFFER_LIST* nd_allocate_list( ND_POOL* p, USHORT contextSize, USHORT backFill, BOOL buffer, MDL* chain, ULONG offset, SIZE_T length )
{
    if( contextSize && ( ULONG )contextSize + backFill + sizeof( NET_BUFFER_LIST_CONTEXT ) > p->contextSize ) return NULL;
    NET_BUFFER_LIST* l = ( NET_BUFFER_LIST* )nd_pool_take( p );
    if( !l ) return NULL;
    l->NdisPoolHandle = p;
    if( contextSize )
    {
        NET_BUFFER_LIST_CONTEXT* c = ( NET_BUFFER_LIST_CONTEXT* )( l + 1 );
        c->Size = ( USHORT )( p->contextSize - sizeof( NET_BUFFER_LIST_CONTEXT ) );
        c->Offset = ( USHORT )( c->Size - contextSize ) & ~15;
        l->Context = c;
    }
    if( buffer )
    {
        l->FirstNetBuffer = ( NET_BUFFER* )( ( BYTE* )( l + 1 ) + p->contextSize );
        nd_init_buffer( p, l->FirstNetBuffer, chain, offset, length );
    }
    return l;
}
static NET_BUFFER_LIST* NTAPI nd_NdisAllocateNetBufferList( ND_POOL* p, USHORT contextSize, USHORT backFill )
{
    return nd_allocate_list( p, contextSize, backFill, FALSE, NULL, 0, 0 );
}
static NET_BUFFER_LIST* NTAPI nd_NdisAllocateNetBufferAndNetBufferList( ND_POOL* p, USHORT contextSize, USHORT backFill, MDL* chain, ULONG offset, SIZE_T length )
{
    return p->withBuffer ? nd_allocate_list( p, contextSize, backFill, TRUE, chain, offset, length ) : NULL;
}
static void NTAPI nd_NdisFreeNetBufferList( NET_BUFFER_LIST* l ) { if( l ) nd_pool_give( ( ND_POOL* )l->NdisPoolHandle, l ); }
static NET_BUFFER* NTAPI nd_NdisAllocateNetBuffer( ND_POOL* p, MDL* chain, ULONG offset, SIZE_T length )
{
    NET_BUFFER* nb = ( NET_BUFFER* )nd_pool_take( p );
    if( nb ) nd_init_buffer( p, nb, chain, offset, length );
    return nb;
}
static NET_BUFFER* NTAPI nd_NdisAllocateNetBufferMdlAndData( ND_POOL* p ) { return p->dataSize ? nd_NdisAllocateNetBuffer( p, NULL, 0, 0 ) : NULL; }
static void NTAPI nd_NdisFreeNetBuffer( NET_BUFFER* nb ) { if( nb ) nd_pool_give( ( ND_POOL* )nb->NdisPoolHandle, nb ); }

/* 복제: 데이터는 원본과 함께 쓰고 MDL만 새로 만든다 */
static void nd_free_clone_buffers( NET_BUFFER_LIST* l )
{
    while( l->FirstNetBuffer )
    {
        NET_BUFFER* nb = l->FirstNetBuffer;
        l->FirstNetBuffer = nb->Next;
        while( nb->MdlChain && !( nb->ProtocolReserved[ 0 ] ) )
        {
            MDL* m = nb->MdlChain;
            nb->MdlChain = m->Next;
            FreeMemory( m );
        }
        nd_NdisFreeNetBuffer( nb );
    }
}
static void NTAPI nd_NdisFreeCloneNetBufferList( NET_BUFFER_LIST* l, ULONG flags )
{
    ( void )flags;
    nd_free_clone_buffers( l );
    nd_NdisFreeNetBufferList( l );
}
static NET_BUFFER_LIST* NTAPI nd_NdisAllocateCloneNetBufferList( NET_BUFFER_LIST* source, ND_POOL* lists, ND_POOL* buffers, ULONG flags )
{
    static ND_POOL *defaultLists, *defaultBuffers;
    if( !lists && !( lists = defaultLists ) ) lists = defaultLists = nd_pool_create( 1, FALSE, 0, 0 );
    if( !buffers && !( buffers = defaultBuffers ) ) buffers = defaultBuffers = nd_pool_create( 2, TRUE, 0, 0 );
    NET_BUFFER_LIST* l = ( lists && buffers ) ? nd_allocate_list( lists, 0, 0, FALSE, NULL, 0, 0 ) : NULL;
    if( !l ) return NULL;
    NET_BUFFER** tail = &l->FirstNetBuffer;
    for( NET_BUFFER* s = source->FirstNetBuffer ; s ; s = s->Next )
    {
        BOOL share = ( flags & 2 ) ? TRUE : FALSE;      // NDIS_CLONE_FLAGS_USE_ORIGINAL_MDLS
        NET_BUFFER* nb = nd_NdisAllocateNetBuffer( buffers, s->CurrentMdl, s->CurrentMdlOffset, s->DataLength );
        if( !nb ) { nd_NdisFreeCloneNetBufferList( l, 0 ); return NULL; }
        nb->ProtocolReserved[ 0 ] = share ? nb : NULL;
        *tail = nb;
        tail = &nb->Next;
        if( share ) continue;
        MDL *chain = NULL, **end = &chain;
        nb->MdlChain = NULL;
        for( const MDL* m = s->CurrentMdl ; m ; m = m->Next )
        {
            if( !( *end = dk_allocate_mdl( m->MappedSystemVa ? m->MappedSystemVa : ( PVOID )( ( QWORD )m->StartVa + m->ByteOffset ), m->ByteCount ) ) )
            {
                nb->MdlChain = chain;
                nd_NdisFreeCloneNetBufferList( l, 0 );
                return NULL;
            }
            end = &( *end )->Next;
        }
        nb->MdlChain = chain;
        nd_set_current( nb );
    }
    return l;
}

/* 드라이버가 프로토콜로도 등록할 수 있게 하지만, 묶어 줄 다른 어댑터는 없다 */
static NDIS_STATUS NTAPI nd_NdisRegisterProtocolDriver( NDIS_HANDLE context, PVOID characteristics, NDIS_HANDLE* handle )
{
    static ULONG protocol;
    ( void )context; ( void )characteristics;
    *handle = &protocol;
    return NDIS_STATUS_SUCCESS;
}

static NDIS_STATUS NTAPI nd_NdisAllocateNetBufferListContext( NET_BUFFER_LIST* l, USHORT size, USHORT backFill, ULONG tag )
{
    if( l->Context && l->Context->Offset >= size )
    {
        l->Context->Offset = ( USHORT )( l->Context->Offset - size );
        return NDIS_STATUS_SUCCESS;
    }
    ULONG total = ( ( ULONG )size + backFill + 15 ) & ~15U;
    NET_BUFFER_LIST_CONTEXT* c = ( NET_BUFFER_LIST_CONTEXT* )dk_ExAllocatePoolWithTag( 0, sizeof( *c ) + total, tag );
    if( !c ) return NDIS_STATUS_RESOURCES;
    c->Next = l->Context;
    c->Size = ( USHORT )total;
    c->Offset = ( USHORT )( total - size );
    l->Context = c;
    return NDIS_STATUS_SUCCESS;
}
static void NTAPI nd_NdisFreeNetBufferListContext( NET_BUFFER_LIST* l, USHORT size )
{
    NET_BUFFER_LIST_CONTEXT* c = l->Context;
    if( !c ) return;
    c->Offset = ( USHORT )( c->Offset + size );
    if( c->Offset < c->Size || c == ( NET_BUFFER_LIST_CONTEXT* )( l + 1 ) ) return;
    l->Context = c->Next;
    FreeMemory( c );
}

static PVOID NTAPI nd_NdisGetDataBuffer( NET_BUFFER* nb, ULONG need, PVOID storage, ULONG align, ULONG alignOffset )
{
    MDL* m = nb->CurrentMdl;
    if( nb->DataLength < need || !m ) return NULL;
    if( m->ByteCount - nb->CurrentMdlOffset >= need && m->MappedSystemVa )
    {
        BYTE* p = ( BYTE* )m->MappedSystemVa + nb->CurrentMdlOffset;
        if( align <= 1 || ( ( QWORD )p & ( align - 1 ) ) == alignOffset ) return p;
    }
    return ( storage && nd_copy_out( nb, 0, ( BYTE* )storage, need ) == need ) ? storage : NULL;
}
static void NTAPI nd_NdisAdvanceNetBufferDataStart( NET_BUFFER* nb, ULONG delta, BOOLEAN freeMdl, void ( NTAPI *release )( MDL* ) )
{
    nb->DataOffset += delta;
    nb->DataLength -= delta;
    while( freeMdl && nb->MdlChain && nb->MdlChain->Next && nb->DataOffset >= nb->MdlChain->ByteCount )
    {
        MDL* m = nb->MdlChain;
        nb->DataOffset -= m->ByteCount;
        nb->MdlChain = m->Next;
        if( release ) release( m );
        else
        {
            FreeMemory( m->MappedSystemVa );
            FreeMemory( m );
        }
    }
    nd_set_current( nb );
}
static NDIS_STATUS NTAPI nd_NdisRetreatNetBufferDataStart( NET_BUFFER* nb, ULONG delta, ULONG backFill, MDL* ( NTAPI *allocate )( ULONG* ) )
{
    if( nb->DataOffset < delta )
    {
        ULONG size = delta - nb->DataOffset + backFill;
        MDL* m = NULL;
        if( allocate ) m = allocate( &size );
        else
        {
            PVOID data = AllocateMemory( size );
            if( data && !( m = dk_allocate_mdl( data, size ) ) ) FreeMemory( data );
        }
        if( !m ) return NDIS_STATUS_RESOURCES;
        m->Next = nb->MdlChain;
        nb->MdlChain = m;
        nb->DataOffset += size;
    }
    nb->DataOffset -= delta;
    nb->DataLength += delta;
    nd_set_current( nb );
    return NDIS_STATUS_SUCCESS;
}
static void NTAPI nd_NdisAdjustNetBufferCurrentMdl( NET_BUFFER* nb ) { nd_set_current( nb ); }
static void NTAPI nd_NdisAdjustMdlLength( MDL* mdl, ULONG length ) { mdl->ByteCount = length; }
static ULONG NTAPI nd_NdisQueryNetBufferPhysicalCount( NET_BUFFER* nb ) { return ( ULONG )dk_build_sg( nb->CurrentMdl, nb->CurrentMdlOffset, nb->DataLength, NULL, 0 ); }
static NDIS_STATUS NTAPI nd_NdisCopyFromNetBufferToNetBuffer( NET_BUFFER* d, ULONG to, ULONG length, NET_BUFFER* s, ULONG from, ULONG* copied )
{
    ULONGLONG offset = d->CurrentMdlOffset + ( ULONGLONG )to;
    ULONG done = 0;
    for( MDL* m = d->CurrentMdl ; m && done < length ; m = m->Next )
    {
        if( offset >= m->ByteCount ) { offset -= m->ByteCount; continue; }
        ULONG part = ( ULONG )MIN( length - done, m->ByteCount - offset );
        ULONG got = nd_copy_out( s, ( ULONGLONG )from + done, ( BYTE* )m->MappedSystemVa + offset, part );
        done += got;
        offset = 0;
        if( got < part ) break;
    }
    *copied = done;
    return NDIS_STATUS_SUCCESS;
}
static void NTAPI nd_NdisCopySendNetBufferListInfo( NET_BUFFER_LIST* d, const NET_BUFFER_LIST* s ) { dk_memcpy( d->NetBufferListInfo, s->NetBufferListInfo, sizeof( d->NetBufferListInfo ) ); }

/* ---------------------------------------------------------------------------
 * 잠금, 이벤트, 타이머, 작업
 * ------------------------------------------------------------------------- */
static void nd_spin( volatile KSPIN_LOCK* lock ) { while( __sync_lock_test_and_set( lock, 1 ) ) while( *lock ) Pause(); }
static void NTAPI nd_NdisAllocateSpinLock( NDIS_SPIN_LOCK* l ) { l->SpinLock = 0; }
static void NTAPI nd_NdisFreeSpinLock( NDIS_SPIN_LOCK* l ) { ( void )l; }
static void NTAPI nd_NdisAcquireSpinLock( NDIS_SPIN_LOCK* l )
{
    KIRQL old = dk_raise( DISPATCH_LEVEL );
    nd_spin( &l->SpinLock );
    l->OldIrql = old;
}
static void NTAPI nd_NdisReleaseSpinLock( NDIS_SPIN_LOCK* l )
{
    KIRQL old = l->OldIrql;
    __sync_lock_release( &l->SpinLock );
    dk_lower( old );
}
static void NTAPI nd_NdisDprAcquireSpinLock( NDIS_SPIN_LOCK* l ) { nd_spin( &l->SpinLock ); }
static void NTAPI nd_NdisDprReleaseSpinLock( NDIS_SPIN_LOCK* l ) { __sync_lock_release( &l->SpinLock ); }

/* 읽기/쓰기 잠금: 첫 번째 ULONG이 상태이다 (음수: 쓰는 중, 양수: 읽는 수) */
static NDIS_HANDLE NTAPI nd_NdisAllocateRWLock( NDIS_HANDLE handle )
{
    LONG* lock = ( LONG* )AllocateMemory( 64 );
    ( void )handle;
    if( lock ) *lock = 0;
    return lock;
}
static void NTAPI nd_NdisFreeRWLock( PVOID lock ) { if( lock ) FreeMemory( lock ); }
static void nd_rw_acquire( volatile LONG* lock, NDIS_LOCK_STATE* state, BOOL write, BOOL dispatch )
{
    state->Flags = dispatch ? 1 : 0;
    state->OldIrql = dispatch ? 0 : dk_raise( DISPATCH_LEVEL );
    state->LockState = write ? 2 : 1;
    while( TRUE )
    {
        LONG n = *lock;
        if( write ? ( n == 0 && __sync_bool_compare_and_swap( lock, 0, -1 ) ) : ( n >= 0 && __sync_bool_compare_and_swap( lock, n, n + 1 ) ) ) return;
        Pause();
    }
}
static void NTAPI nd_NdisAcquireRWLockRead( PVOID lock, NDIS_LOCK_STATE* state, UCHAR flags ) { nd_rw_acquire( lock, state, FALSE, flags & 1 ); }
static void NTAPI nd_NdisAcquireRWLockWrite( PVOID lock, NDIS_LOCK_STATE* state, UCHAR flags ) { nd_rw_acquire( lock, state, TRUE, flags & 1 ); }
static void NTAPI nd_NdisReleaseRWLock( volatile LONG* lock, NDIS_LOCK_STATE* state )
{
    NDIS_LOCK_STATE s = *state;
    if( s.LockState == 2 ) __atomic_store_n( lock, 0, __ATOMIC_RELEASE );
    else __sync_fetch_and_sub( lock, 1 );
    if( !s.Flags ) dk_lower( s.OldIrql );
}
/* 예전 방식: LOCK_STATE { USHORT LockState; KIRQL OldIrql; } */
typedef struct { USHORT LockState; KIRQL OldIrql; } NDIS_OLD_LOCK_STATE;
static void NTAPI nd_NdisInitializeReadWriteLock( volatile LONG* lock ) { *lock = 0; }
static void NTAPI nd_NdisAcquireReadWriteLock( PVOID lock, BOOLEAN write, NDIS_OLD_LOCK_STATE* state )
{
    NDIS_LOCK_STATE s;
    nd_rw_acquire( lock, &s, write ? TRUE : FALSE, FALSE );
    state->LockState = s.LockState;
    state->OldIrql = s.OldIrql;
}
static void NTAPI nd_NdisReleaseReadWriteLock( volatile LONG* lock, NDIS_OLD_LOCK_STATE* state )
{
    NDIS_LOCK_STATE s = { state->OldIrql, ( UCHAR )state->LockState, 0 };
    nd_NdisReleaseRWLock( lock, &s );
}

static void NTAPI nd_NdisInitializeEvent( KEVENT* event ) { dk_KeInitializeEvent( event, NotificationEvent, FALSE ); }
static void NTAPI nd_NdisSetEvent( KEVENT* event ) { dk_KeSetEvent( event, 0, FALSE ); }
static BOOLEAN NTAPI nd_NdisWaitEvent( KEVENT* event, ULONG milliseconds )
{
    LARGE_INTEGER timeout;
    timeout.QuadPart = -( LONGLONG )milliseconds * 10000;
    return dk_KeWaitForSingleObject( event, 0, 0, FALSE, milliseconds ? &timeout : NULL ) == STATUS_SUCCESS;
}
static void NTAPI nd_NdisMSleep( ULONG microseconds ) { Sleep( ( microseconds + 999 ) / 1000 ); }

typedef struct { KTIMER timer; KDPC dpc; NDIS_TIMER_ROUTINE routine; PVOID context, setContext; } ND_TIMER;
static void NTAPI nd_timer_dpc( KDPC* dpc, PVOID context, PVOID a, PVOID b )
{
    ND_TIMER* t = ( ND_TIMER* )context;
    t->routine( dpc, t->setContext ? t->setContext : t->context, a, b );
}
static NDIS_STATUS NTAPI nd_NdisAllocateTimerObject( NDIS_HANDLE handle, const NDIS_TIMER_CHARACTERISTICS* c, NDIS_HANDLE* object )
{
    ND_TIMER* t = ( ND_TIMER* )AllocateMemory( sizeof( ND_TIMER ) );
    ( void )handle;
    *object = t;
    if( !t ) return NDIS_STATUS_RESOURCES;
    MemSet( t, 0, sizeof( *t ) );
    dk_initialize_timer( &t->timer, 0 );
    dk_KeInitializeDpc( &t->dpc, nd_timer_dpc, t );
    t->routine = c->TimerFunction;
    t->context = c->FunctionContext;
    return NDIS_STATUS_SUCCESS;
}
static BOOLEAN NTAPI nd_NdisSetTimerObject( ND_TIMER* t, LARGE_INTEGER due, LONG period, PVOID context )
{
    t->setContext = context;
    return dk_set_timer( &t->timer, due.QuadPart, period, &t->dpc );
}
static BOOLEAN NTAPI nd_NdisSetCoalescableTimerObject( ND_TIMER* t, LARGE_INTEGER due, LONG period, PVOID context, ULONG tolerance )
{
    ( void )tolerance;
    return nd_NdisSetTimerObject( t, due, period, context );
}
static BOOLEAN NTAPI nd_NdisCancelTimerObject( ND_TIMER* t ) { return dk_KeCancelTimer( &t->timer ); }
static void NTAPI nd_NdisFreeTimerObject( ND_TIMER* t )
{
    if( !t ) return;
    dk_KeCancelTimer( &t->timer );
    dk_KeRemoveQueueDpc( &t->dpc );
    dk_KeFlushQueuedDpcs();
    FreeMemory( t );
}

typedef struct { DK_WORK work; void ( NTAPI *routine )( PVOID context, NDIS_HANDLE item ); PVOID context; } ND_IO_WORK;
static void nd_run_work( DK_WORK* work )
{
    ND_IO_WORK w = *( ND_IO_WORK* )work;
    w.routine( w.context, work );
}
static NDIS_HANDLE NTAPI nd_NdisAllocateIoWorkItem( NDIS_HANDLE handle )
{
    ND_IO_WORK* w = ( ND_IO_WORK* )AllocateMemory( sizeof( ND_IO_WORK ) );
    ( void )handle;
    if( !w ) return NULL;
    MemSet( w, 0, sizeof( *w ) );
    w->work.run = nd_run_work;
    return w;
}
static void NTAPI nd_NdisQueueIoWorkItem( ND_IO_WORK* w, PVOID routine, PVOID context )
{
    w->routine = routine;
    w->context = context;
    dk_queue_work( &w->work );
}
static void NTAPI nd_NdisFreeIoWorkItem( ND_IO_WORK* w ) { if( w ) FreeMemory( w ); }

typedef struct _NDIS_WORK_ITEM { PVOID Context; void ( NTAPI *Routine )( struct _NDIS_WORK_ITEM*, PVOID ); PVOID Reserved[ 8 ]; } NDIS_WORK_ITEM;
typedef struct { DK_WORK work; NDIS_WORK_ITEM* item; } ND_OLD_WORK;
static void nd_run_old_work( DK_WORK* work )
{
    NDIS_WORK_ITEM* item = ( ( ND_OLD_WORK* )work )->item;
    FreeMemory( work );
    item->Routine( item, item->Context );
}
static NDIS_STATUS NTAPI nd_NdisScheduleWorkItem( NDIS_WORK_ITEM* item )
{
    ND_OLD_WORK* w = ( ND_OLD_WORK* )AllocateMemory( sizeof( ND_OLD_WORK ) );
    if( !w ) return NDIS_STATUS_RESOURCES;
    MemSet( w, 0, sizeof( *w ) );
    w->work.run = nd_run_old_work;
    w->item = item;
    dk_queue_work( &w->work );
    return NDIS_STATUS_SUCCESS;
}

/* ---------------------------------------------------------------------------
 * 그 밖
 * ------------------------------------------------------------------------- */
static ULONG NTAPI nd_NdisGetVersion( void ) { return ND_VERSION; }
static ULONG NTAPI nd_one( void ) { return 1; }
static ULONG NTAPI nd_zero( void ) { return 0; }
static NDIS_STATUS NTAPI nd_not_supported( void ) { return NDIS_STATUS_NOT_SUPPORTED; }
static ULONG NTAPI nd_NdisGetSharedDataAlignment( void ) { return 64; }
static void NTAPI nd_NdisGetCurrentSystemTime( ULONGLONG* time ) { *time = dk_system_time(); }
static void NTAPI nd_NdisGetSystemUpTimeEx( ULONGLONG* time ) { *time = GetTickCount(); }
static void NTAPI nd_NdisGetSystemUpTime( ULONG* time ) { *time = ( ULONG )GetTickCount(); }
static ULONGLONG NTAPI nd_NdisGroupActiveProcessorMask( USHORT group ) { return group == 0; }
static ULONG NTAPI nd_NdisCurrentGroupAndProcessor( void ) { return 0; }
static PVOID NTAPI nd_NdisGetRoutineAddress( const UNICODE_STRING* name )
{
    char text[ 80 ];
    int n = MIN( name->Length / 2, 79 );
    for( int i = 0 ; i < n ; i++ ) text[ i ] = ( char )name->Buffer[ i ];
    text[ n ] = '\0';
    return DriverNdis_Find( text );
}
/* 프로세서는 하나만 있다고 알린다 */
static NDIS_STATUS NTAPI nd_NdisGetRssProcessorInformation( NDIS_HANDLE handle, ULONG* info, SIZE_T* size )
{
    ( void )handle;
    const SIZE_T need = 44 + 12;                // NDIS_RSS_PROCESSOR_INFO(2판) + NDIS_RSS_PROCESSOR 하나
    if( !info || *size < need ) { *size = need; return NDIS_STATUS_BUFFER_TOO_SHORT; }
    MemSet( info, 0, ( int )need );
    ( ( NDIS_HEADER* )info )->Type = 0xB1;
    ( ( NDIS_HEADER* )info )->Revision = 1;
    ( ( NDIS_HEADER* )info )->Size = 32;
    info[ 3 ] = 1;                              // MaxNumRssProcessors
    info[ 5 ] = 44;                             // RssProcessorArrayOffset
    info[ 6 ] = 1;
    info[ 7 ] = 12;
    *size = need;
    return NDIS_STATUS_SUCCESS;
}
static void NTAPI nd_NdisWriteErrorLogEntry( ND_MINIPORT* mp, ULONG code, ULONG count, ULONG_PTR value )
{
    ( void )mp;
    DebugLog_Write( "NDIS", "driver error log: code=0x%X value=0x%Q", code, count ? ( QWORD )value : 0 );
}
static void NTAPI nd_NdisMRemoveMiniport( ND_MINIPORT* mp ) { DebugLog_Write( "NDIS", "the driver reports a hardware failure" ); mp->running = FALSE; }
static void NTAPI nd_NdisMResetMiniport( ND_MINIPORT* mp ) { mp->hangAt = 0; }

typedef struct { NDIS_HEADER Header; UNICODE_STRING *DeviceName, *SymbolicName; PDRIVER_DISPATCH* MajorFunctions; ULONG ExtensionSize; } NDIS_DEVICE_ATTRIBUTES;
static NDIS_STATUS NTAPI nd_NdisRegisterDeviceEx( ND_DRIVER* d, const NDIS_DEVICE_ATTRIBUTES* a, DEVICE_OBJECT** device, NDIS_HANDLE* handle )
{
    // 앱이 드라이버의 제어 장치를 열 방법은 없다. 드라이버가 만드는 것만 허용한다
    static DRIVER_OBJECT control;
    ( void )d;
    NTSTATUS status = dk_IoCreateDevice( &control, a->ExtensionSize, a->DeviceName, FILE_DEVICE_NETWORK, 0, FALSE, device );
    *handle = *device;
    return status;
}
static void NTAPI nd_NdisDeregisterDeviceEx( DEVICE_OBJECT* device ) { dk_IoDeleteDevice( device ); }
static PVOID NTAPI nd_NdisGetDeviceReservedExtension( DEVICE_OBJECT* device ) { return device->DeviceExtension; }

static void NTAPI nd_NdisInitAnsiString( NDIS_ANSI_STRING* s, const char* text )
{
    s->Buffer = text;
    s->Length = ( USHORT )( text ? strlen( text ) : 0 );
    s->MaximumLength = ( USHORT )( text ? s->Length + 1 : 0 );
}
static BOOLEAN NTAPI nd_NdisEqualUnicodeString( const UNICODE_STRING* a, const UNICODE_STRING* b, BOOLEAN ignoreCase )
{
    BOOLEAN ( NTAPI *equal )( const UNICODE_STRING*, const UNICODE_STRING*, BOOLEAN ) = DriverNtos_Find( "RtlEqualUnicodeString" );
    return equal( a, b, ignoreCase );
}
static ULONG NTAPI nd_NdisInterlockedAddUlong( ULONG* value, ULONG increment, PVOID lock ) { ( void )lock; return __sync_fetch_and_add( value, increment ); }
static LONG NTAPI nd_NdisInterlockedIncrement( LONG* value ) { return __sync_add_and_fetch( value, 1 ); }
static LONG NTAPI nd_NdisInterlockedDecrement( LONG* value ) { return __sync_sub_and_fetch( value, 1 ); }

typedef struct { NDIS_HEADER Header; } NDIS_GENERIC_OBJECT;
static PVOID NTAPI nd_NdisAllocateGenericObject( DRIVER_OBJECT* driver, ULONG tag, USHORT size )
{
    ( void )driver;
    NDIS_GENERIC_OBJECT* o = ( NDIS_GENERIC_OBJECT* )dk_ExAllocatePoolWithTag( 0, size + 128, tag );
    if( !o ) return NULL;
    MemSet( o, 0, size + 128 );
    o->Header.Type = 1;
    o->Header.Revision = 1;
    return o;
}

#define ND_EXPORT( name )           { #name, ( void* )nd_##name }
#define ND_AS( name, function )     { #name, ( void* )function }
static const DK_EXPORT_ENTRY gs_exports[] =
{
    ND_EXPORT( NdisMRegisterMiniportDriver ), ND_EXPORT( NdisMDeregisterMiniportDriver ), ND_EXPORT( NdisSetOptionalHandlers ), ND_EXPORT( NdisMSetMiniportAttributes ),
    ND_EXPORT( NdisMSendNetBufferListsComplete ), ND_EXPORT( NdisMIndicateReceiveNetBufferLists ), ND_EXPORT( NdisMIndicateStatusEx ),
    ND_EXPORT( NdisMOidRequestComplete ), ND_EXPORT( NdisMPauseComplete ), ND_EXPORT( NdisMRestartComplete ), ND_EXPORT( NdisMResetComplete ),
    ND_EXPORT( NdisMRegisterInterruptEx ), ND_EXPORT( NdisMDeregisterInterruptEx ), ND_EXPORT( NdisMSynchronizeWithInterruptEx ), ND_EXPORT( NdisMQueueDpc ), ND_AS( NdisMQueueDpcEx, nd_NdisMQueueDpc ),
    ND_EXPORT( NdisOpenConfigurationEx ), ND_EXPORT( NdisCloseConfiguration ), ND_EXPORT( NdisReadConfiguration ), ND_EXPORT( NdisWriteConfiguration ), ND_EXPORT( NdisReadNetworkAddress ),
    ND_EXPORT( NdisOpenConfigurationKeyByName ), ND_EXPORT( NdisOpenConfigurationKeyByIndex ),
    ND_EXPORT( NdisMGetBusData ), ND_EXPORT( NdisMSetBusData ), ND_EXPORT( NdisMMapIoSpace ), ND_EXPORT( NdisMUnmapIoSpace ), ND_EXPORT( NdisMRegisterIoPortRange ), ND_AS( NdisMDeregisterIoPortRange, nd_zero ),
    ND_EXPORT( NdisMGetDeviceProperty ), ND_EXPORT( NdisMAllocateSharedMemory ), ND_EXPORT( NdisMFreeSharedMemory ), ND_EXPORT( NdisMAllocateSharedMemoryAsyncEx ),
    ND_EXPORT( NdisMRegisterScatterGatherDma ), ND_EXPORT( NdisMDeregisterScatterGatherDma ), ND_EXPORT( NdisMAllocateNetBufferSGList ), ND_EXPORT( NdisMFreeNetBufferSGList ), ND_AS( NdisMGetDmaAlignment, nd_one ),
    ND_EXPORT( NdisAllocateMemoryWithTag ), ND_EXPORT( NdisAllocateMemoryWithTagPriority ), ND_EXPORT( NdisFreeMemory ), ND_EXPORT( NdisFreeMemoryWithTagPriority ),
    ND_EXPORT( NdisAllocateMdl ), ND_EXPORT( NdisFreeMdl ), ND_EXPORT( NdisAllocateNetBufferListPool ), ND_EXPORT( NdisFreeNetBufferListPool ), ND_EXPORT( NdisAllocateNetBufferPool ), ND_AS( NdisFreeNetBufferPool, nd_NdisFreeNetBufferListPool ),
    ND_EXPORT( NdisAllocateNetBufferList ), ND_EXPORT( NdisAllocateNetBufferAndNetBufferList ), ND_EXPORT( NdisFreeNetBufferList ), ND_EXPORT( NdisAllocateNetBuffer ), ND_EXPORT( NdisAllocateNetBufferMdlAndData ), ND_EXPORT( NdisFreeNetBuffer ),
    ND_EXPORT( NdisAllocateCloneNetBufferList ), ND_EXPORT( NdisFreeCloneNetBufferList ), ND_EXPORT( NdisRegisterProtocolDriver ), ND_AS( NdisDeregisterProtocolDriver, nd_zero ),
    ND_AS( NdisOpenAdapterEx, nd_not_supported ), ND_AS( NdisCloseAdapterEx, nd_zero ), ND_AS( NdisOidRequest, nd_not_supported ), ND_AS( NdisSendNetBufferLists, nd_zero ), ND_AS( NdisReturnNetBufferLists, nd_zero ),
    ND_EXPORT( NdisAllocateNetBufferListContext ), ND_EXPORT( NdisFreeNetBufferListContext ), ND_EXPORT( NdisGetDataBuffer ), ND_EXPORT( NdisAdvanceNetBufferDataStart ), ND_EXPORT( NdisRetreatNetBufferDataStart ),
    ND_EXPORT( NdisAdjustNetBufferCurrentMdl ), ND_EXPORT( NdisAdjustMdlLength ), ND_EXPORT( NdisQueryNetBufferPhysicalCount ), ND_EXPORT( NdisCopyFromNetBufferToNetBuffer ), ND_EXPORT( NdisCopySendNetBufferListInfo ), ND_AS( NdisCopyReceiveNetBufferListInfo, nd_NdisCopySendNetBufferListInfo ),
    ND_EXPORT( NdisAllocateSpinLock ), ND_EXPORT( NdisFreeSpinLock ), ND_EXPORT( NdisAcquireSpinLock ), ND_EXPORT( NdisReleaseSpinLock ), ND_EXPORT( NdisDprAcquireSpinLock ), ND_EXPORT( NdisDprReleaseSpinLock ),
    ND_EXPORT( NdisAllocateRWLock ), ND_EXPORT( NdisFreeRWLock ), ND_EXPORT( NdisAcquireRWLockRead ), ND_EXPORT( NdisAcquireRWLockWrite ), ND_EXPORT( NdisReleaseRWLock ),
    ND_EXPORT( NdisInitializeReadWriteLock ), ND_EXPORT( NdisAcquireReadWriteLock ), ND_EXPORT( NdisReleaseReadWriteLock ),
    ND_EXPORT( NdisInitializeEvent ), ND_EXPORT( NdisSetEvent ), ND_AS( NdisResetEvent, dk_KeClearEvent ), ND_EXPORT( NdisWaitEvent ), ND_EXPORT( NdisMSleep ),
    ND_EXPORT( NdisAllocateTimerObject ), ND_EXPORT( NdisSetTimerObject ), ND_EXPORT( NdisSetCoalescableTimerObject ), ND_EXPORT( NdisCancelTimerObject ), ND_EXPORT( NdisFreeTimerObject ),
    ND_EXPORT( NdisAllocateIoWorkItem ), ND_EXPORT( NdisQueueIoWorkItem ), ND_EXPORT( NdisFreeIoWorkItem ), ND_EXPORT( NdisScheduleWorkItem ),
    ND_EXPORT( NdisGetVersion ), ND_EXPORT( NdisGetSharedDataAlignment ), ND_EXPORT( NdisGetCurrentSystemTime ), ND_EXPORT( NdisGetSystemUpTimeEx ), ND_EXPORT( NdisGetSystemUpTime ), ND_EXPORT( NdisGetRoutineAddress ), ND_EXPORT( NdisGetRssProcessorInformation ),
    ND_AS( NdisSystemProcessorCount, nd_one ), ND_AS( NdisSystemActiveProcessorCount, nd_one ), ND_AS( NdisGroupActiveProcessorCount, nd_one ), ND_AS( NdisGroupMaxProcessorCount, nd_one ), ND_AS( NdisActiveGroupCount, nd_one ), ND_AS( NdisMaxGroupCount, nd_one ),
    ND_EXPORT( NdisGroupActiveProcessorMask ), ND_EXPORT( NdisCurrentGroupAndProcessor ), ND_AS( NdisCurrentProcessorIndex, nd_zero ), ND_AS( NdisProcessorNumberToIndex, nd_zero ), ND_AS( NdisProcessorIndexToNumber, nd_zero ),
    ND_AS( NdisGetProcessorInformation, nd_not_supported ), ND_AS( NdisGetProcessorInformationEx, nd_not_supported ), ND_AS( NdisGetHypervisorInfo, nd_not_supported ),
    ND_EXPORT( NdisWriteErrorLogEntry ), ND_AS( NdisWriteEventLogEntry, nd_zero ), ND_EXPORT( NdisMRemoveMiniport ), ND_EXPORT( NdisMResetMiniport ),
    ND_EXPORT( NdisRegisterDeviceEx ), ND_EXPORT( NdisDeregisterDeviceEx ), ND_EXPORT( NdisGetDeviceReservedExtension ),
    ND_AS( NdisInitUnicodeString, dk_RtlInitUnicodeString ), ND_EXPORT( NdisInitAnsiString ), ND_AS( NdisInitializeString, nd_NdisInitAnsiString ), ND_EXPORT( NdisEqualUnicodeString ),
    ND_EXPORT( NdisInterlockedAddUlong ), ND_EXPORT( NdisInterlockedIncrement ), ND_EXPORT( NdisInterlockedDecrement ), ND_EXPORT( NdisAllocateGenericObject ), ND_AS( NdisFreeGenericObject, dk_ExFreePoolWithTag ),
    ND_AS( NdisMConfigMSIXTableEntry, nd_not_supported ), ND_AS( NdisMAllocatePort, nd_not_supported ), ND_AS( NdisMFreePort, nd_zero ), ND_AS( NdisMNetPnPEvent, nd_zero ),
    ND_AS( NdisMIdleNotificationComplete, nd_zero ), ND_AS( NdisMIdleNotificationConfirm, nd_zero ), ND_AS( NdisMDirectOidRequestComplete, nd_zero ), ND_AS( NdisReEnumerateProtocolBindings, nd_zero ),
    ND_AS( NdisAllocateSharedMemory, nd_not_supported ), ND_AS( NdisFreeSharedMemory, nd_zero ), ND_AS( NdisMEnableVirtualization, nd_not_supported ), ND_AS( NdisMQueryProbedBars, nd_not_supported ),
    ND_AS( NdisMGetVirtualFunctionBusData, nd_zero ), ND_AS( NdisMSetVirtualFunctionBusData, nd_zero ), ND_AS( NdisMQueryAdapterInstanceName, nd_not_supported ),
};

void* DriverNdis_Find( const char* name )
{
    for( unsigned i = 0 ; i < sizeof( gs_exports ) / sizeof( gs_exports[ 0 ] ) ; i++ )
        if( strcmp( gs_exports[ i ].name, name ) == 0 ) return gs_exports[ i ].function;
    // 이름이 문자열 함수와 같은 것은 ntoskrnl의 구현을 쓴다
    if( strcmp( name, "NdisUnicodeStringToAnsiString" ) == 0 ) return DriverNtos_Find( "RtlUnicodeStringToAnsiString" );
    if( strcmp( name, "NdisAnsiStringToUnicodeString" ) == 0 ) return DriverNtos_Find( "RtlAnsiStringToUnicodeString" );
    if( strcmp( name, "NdisUpcaseUnicodeString" ) == 0 ) return DriverNtos_Find( "RtlUpcaseUnicodeString" );
    return NULL;
}
