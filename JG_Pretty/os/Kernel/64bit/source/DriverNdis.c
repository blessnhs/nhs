/**
 *  file    DriverNdis.c
 *  brief   ndis.sys: Windows 네트워크 카드 드라이버(NDIS 6.x 미니포트)를 실행한다
 *
 *  드라이버의 초기화, 송신, 수신, OID 요청을 JG OS의 네트워크 스택에 잇는다. 구조체의 배치는
 *  Windows Driver Kit 문서의 64비트 배치이다. 선 방식 인터럽트를 쓰고, 인터럽트가 오지 않는
 *  컴퓨터에서도 동작하도록 1ms마다 드라이버의 처리 함수를 한 번 더 부른다.
 */
/**
 *  파일 : DriverNdis.c
 *
 *  전체 기능 : ndis.sys를 대신하는 부분. Windows 네트워크 카드 드라이버(.sys, NDIS 6.x 미니포트)를 고치지 않고 돌린다
 *    드라이버가 부르는 Ndis… 함수를 여기서 제공하고(nd_NdisXxx = Windows의 NdisXxx), 드라이버가 등록한 처리 함수(Initialize, Send, Isr,
 *    Dpc …)를 JG OS가 부른다. 이름과 함수를 잇는 표는 gs_exports이고 DriverNdis_Find()가 찾는다.
 *
 *    시작 : 드라이버의 DriverEntry() → nd_NdisMRegisterMiniportDriver() → 장치마다 nd_add_device() → nd_dispatch(IRP_MN_START_DEVICE)
 *           → nd_start() → 드라이버의 Initialize → nd_restart() → dk_JgNetRegisterAdapter() → JG OS의 네트워크 스택에 카드가 생긴다
 *    송신 : 네트워크 스택 → nd_send() → 드라이버의 Send → 카드 … 다 보내면 nd_NdisMSendNetBufferListsComplete()
 *    수신 : 인터럽트(또는 1ms 폴링) → nd_isr_once() → 드라이버의 Isr → nd_dpc() → 드라이버의 Dpc
 *           → nd_NdisMIndicateReceiveNetBufferLists() → dk_JgNetIndicateReceive() → 네트워크 스택
 *
 *    자료의 모양 :
 *      NET_BUFFER_LIST(묶음) → NET_BUFFER(프레임 하나) → MDL(메모리 조각)의 사슬. 프레임의 실제 바이트는 MDL이 가리키는 곳에 있다.
 *      Windows와 자리가 하나라도 다르면 드라이버가 엉뚱한 곳을 읽으므로 DK_CHECK로 빌드할 때 확인한다.
 *
 *  이 파일을 쓰는 곳 : DriverNtos.c, DriverKernel.c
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

/**
 *  드라이버가 "나중에 끝난다"(PENDING)고 답한 일을 기다리기
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           status (NDIS_STATUS) - 드라이버가 돌려준 값. PENDING이 아니면 기다리지 않는다
 *  반환   : NDIS_STATUS - 마지막 결과. 10초(ND_TIMEOUT_MS) 안에 끝나지 않으면 NDIS_STATUS_FAILURE
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMRegisterMiniportDriver() → (콜백) nd_add_device() → (콜백) nd_check_hang() → nd_wait()
 *  호출하는 곳 : nd_set_oid(), nd_restart(), nd_pause(), nd_check_hang()
 *  호출하는 함수 : dk_KeWaitForSingleObject()
 */
static NDIS_STATUS nd_wait( ND_MINIPORT* mp, NDIS_STATUS status )
{
    if( status != NDIS_STATUS_PENDING ) return status;
    LARGE_INTEGER timeout;
    timeout.QuadPart = -( LONGLONG )ND_TIMEOUT_MS * 10000;
    if( dk_KeWaitForSingleObject( &mp->done, 0, 0, FALSE, &timeout ) != STATUS_SUCCESS ) return NDIS_STATUS_FAILURE;
    return mp->doneStatus;
}

/**
 *  기다리는 쪽에 일이 끝났다고 알리기
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           status (NDIS_STATUS) - 결과 번호
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMOidRequestComplete() → nd_complete()
 *  호출하는 곳 : nd_NdisMOidRequestComplete(), nd_NdisMPauseComplete(), nd_NdisMRestartComplete(), nd_NdisMResetComplete()
 *  호출하는 함수 : dk_KeSetEvent()
 */
static void nd_complete( ND_MINIPORT* mp, NDIS_STATUS status )
{
    mp->doneStatus = status;
    dk_KeSetEvent( &mp->done, 0, FALSE );
}

/**
 *  카드의 설정 하나(OID)를 드라이버에 시키기
 *
 *  기능   : 요청은 한 번에 하나씩 보낸다(requestLock). 시간이 지나도 끝나지 않은 요청의 메모리는 드라이버가 계속 쓸 수 있으므로 돌려주지 않는다.
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           oid (ULONG) - 설정의 번호(OID_…)
 *           data (PVOID) - 새 값
 *           length (ULONG) - 바이트 수
 *  반환   : NDIS_STATUS - 0(NDIS_STATUS_SUCCESS)이면 성공, 아니면 오류 번호
 *  콜스택 : nd_start() → nd_set_filter() → nd_set_oid() → 드라이버의 OidRequest
 *  호출하는 곳 : nd_set_filter()
 *  호출하는 함수 : AllocateMemory(), memset(), dk_memcpy(), Lock(), dk_KeClearEvent(), nd_wait(), Unlock(), DebugLog_Write(), FreeMemory()
 */
static NDIS_STATUS nd_set_oid( ND_MINIPORT* mp, ULONG oid, PVOID data, ULONG length )
{
    if( !mp->driver->c.OidRequest ) return NDIS_STATUS_NOT_SUPPORTED;
    // 늦게 끝나는 드라이버가 계속 쓸 수 있으므로 스택에 두지 않는다
    NDIS_OID_REQUEST* r = ( NDIS_OID_REQUEST* )AllocateMemory( sizeof( NDIS_OID_REQUEST ) + length );
    if( !r ) return NDIS_STATUS_RESOURCES;
    memset( r, 0, sizeof( *r ) );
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

/**
 *  카드가 받을 프레임의 종류 정하기(내 주소, 멀티캐스트, 브로드캐스트)
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMRegisterMiniportDriver() → (콜백) nd_dispatch() → nd_start() → nd_set_filter()
 *  호출하는 곳 : nd_check_hang(), nd_start()
 *  호출하는 함수 : nd_set_oid()
 */
static void nd_set_filter( ND_MINIPORT* mp )
{
    ULONG lookahead = 256, filter = 0x0B;       // 자기 주소, 멀티캐스트, 브로드캐스트
    BYTE multicast[ 6 ] = { 0x01, 0x00, 0x5E, 0x00, 0x00, 0x01 };
    nd_set_oid( mp, OID_GEN_CURRENT_LOOKAHEAD, &lookahead, 4 );
    nd_set_oid( mp, OID_802_3_MULTICAST_LIST, multicast, 6 );
    nd_set_oid( mp, OID_GEN_CURRENT_PACKET_FILTER, &filter, 4 );
}

/**
 *  랜선이 연결됐는지 기억하고 네트워크 스택에 알리기. 바뀐 때에만 알린다
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           up (BOOL) - 연결됐으면 TRUE
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMSetMiniportAttributes() → nd_link()
 *  호출하는 곳 : nd_NdisMIndicateStatusEx(), nd_NdisMSetMiniportAttributes()
 *  호출하는 함수 : DebugLog_Write(), dk_image_from_address(), dk_JgNetSetLink()
 */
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
/**
 *  보낼 때 쓸 버퍼 1024개를 만들어 빈 목록에 넣기
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *  반환   : BOOL - 메모리가 있으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMRegisterMiniportDriver() → (콜백) nd_add_device() → nd_prepare_tx()
 *  호출하는 곳 : nd_add_device()
 *  호출하는 함수 : AllocateMemory(), memset()
 */
static BOOL nd_prepare_tx( ND_MINIPORT* mp )
{
    mp->tx = ( ND_TX* )AllocateMemory( sizeof( ND_TX ) * ND_TX_BUFFERS );
    if( !mp->tx ) return FALSE;
    memset( mp->tx, 0, sizeof( ND_TX ) * ND_TX_BUFFERS );
    for( int i = 0 ; i < ND_TX_BUFFERS ; i++ )
    {
        ND_TX* t = &mp->tx[ i ];
        t->nbl.Next = mp->txFree;
        mp->txFree = &t->nbl;
    }
    return TRUE;
}

/**
 *  프레임 하나를 드라이버로 보내기(네트워크 스택이 부른다)
 *
 *  기능   : 빈 버퍼에 복사한 뒤 바로 돌아온다. 60바이트보다 짧으면 0으로 채운다. 카드가 다 보내면 드라이버가
 *           nd_NdisMSendNetBufferListsComplete()로 버퍼를 돌려준다.
 *  입력   : context (PVOID) - 어댑터(ND_MINIPORT)
 *           frame (const void*) - 이더넷 프레임(14바이트 머리부터)
 *           length (ULONG) - 바이트 수
 *  반환   : BOOLEAN - 드라이버에 넘겼으면 TRUE. 멈춘 카드이거나 길이가 이상하거나 빈 버퍼가 없으면 FALSE
 *  콜스택 : 네트워크 스택 → JgNet 어댑터의 송신 함수 → nd_send() → 드라이버의 Send(MiniportSendNetBufferLists)
 *  호출하는 곳 : nd_start()(주소를 넘김)
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock(), dk_memcpy(), memset(), dk_set_mdl_pages()
 */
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
    if( size > length ) memset( t->data + length, 0, ( int )( size - length ) );
    memset( &t->nbl, 0, sizeof( t->nbl ) + sizeof( t->nb ) + sizeof( t->mdl ) );
    t->mdl.Size = sizeof( MDL ) + 16;
    // [비트] 데이터가 들어 있는 4KB 쪽의 시작 주소(아래 12비트를 지운다)
    t->mdl.StartVa = ( PVOID )( ( QWORD )t->data & ~0xFFFULL );
    // [비트] 쪽 안에서의 위치(아래 12비트)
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

/**
 *  드라이버가 다 보낸 묶음을 돌려주기. 우리 버퍼이면 빈 목록에 다시 넣는다
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           list (NET_BUFFER_LIST*) - 프레임 묶음의 사슬
 *           flags (ULONG) - 비트 0이면 DISPATCH_LEVEL에서 부른 것이다
 *  반환   : 없음
 *  콜스택 : 드라이버의 Dpc → NdisMSendNetBufferListsComplete → nd_NdisMSendNetBufferListsComplete()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock()
 */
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
/**
 *  여러 메모리 조각에 나뉜 프레임을 이어서 복사하기
 *
 *  입력   : nb (const NET_BUFFER*) - 프레임 하나
 *           skip (ULONGLONG) - 프레임의 시작에서 건너뛸 바이트 수
 *           length (ULONG) - 바이트 수
 *  출력   : out (BYTE*) - 받을 버퍼
 *  반환   : ULONG - 복사한 바이트 수
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMIndicateReceiveNetBufferLists() → nd_copy_out()
 *  호출하는 곳 : nd_NdisMIndicateReceiveNetBufferLists(), nd_NdisGetDataBuffer(), nd_NdisCopyFromNetBufferToNetBuffer()
 *  호출하는 함수 : dk_memcpy()
 */
static ULONG nd_copy_out( const NET_BUFFER* nb, ULONGLONG skip, BYTE* out, ULONG length )
{
    ULONG done = 0;
    ULONGLONG offset = nb->CurrentMdlOffset + skip;
    for( const MDL* m = nb->CurrentMdl ; m && done < length ; m = m->Next )
    {
        if( offset >= m->ByteCount ) { offset -= m->ByteCount; continue; }
        ULONG part = ( ULONG )MIN( length - done, m->ByteCount - offset );
        // [비트] MDL의 두 비트 가운데 하나라도 켜져 있으면 커널 주소가 이미 있다. 아니면 첫 쪽의 번호를 12비트 밀어 물리 주소로 쓴다(JG OS는 물리 주소와 커널 주소가 같다)
        const BYTE* from = ( m->MdlFlags & ( MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL ) ) ? ( const BYTE* )m->MappedSystemVa :
                           ( const BYTE* )( DK_MDL_PAGES( m )[ 0 ] << 12 ) + m->ByteOffset;
        dk_memcpy( out + done, from + offset, part );
        done += part;
        offset = 0;
    }
    return done;
}

/**
 *  드라이버가 받은 프레임들을 네트워크 스택에 올리기
 *
 *  기능   : 프레임마다 한 덩어리로 복사해 넘기므로 묶음은 바로 드라이버에 돌려준다. 14바이트보다 짧거나 1600바이트보다 길면 버린다.
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           list (NET_BUFFER_LIST*) - 프레임 묶음의 사슬
 *           port (ULONG) - 포트 번호
 *           count (ULONG) - 묶음의 수
 *           flags (ULONG) - 비트 0 DISPATCH_LEVEL, 비트 1 드라이버가 바로 되가져감
 *  반환   : 없음
 *  콜스택 : 드라이버의 Dpc → NdisMIndicateReceiveNetBufferLists → nd_NdisMIndicateReceiveNetBufferLists() → dk_JgNetIndicateReceive() → 네트워크 스택
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_copy_out(), dk_JgNetIndicateReceive()
 */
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
    // [비트] 비트 1(NDIS_RECEIVE_FLAGS_RESOURCES)이면 드라이버가 바로 되가져가므로 돌려주지 않는다. 비트 0은 "높은 우선순위(DISPATCH_LEVEL)에서 부름"이다
    if( list && !( flags & 2 ) ) mp->driver->c.Return( mp->context, list, ( flags & 1 ) ? 1 : 0 );
}

/* ---------------------------------------------------------------------------
 * 상태
 * ------------------------------------------------------------------------- */
/**
 *  드라이버가 알리는 상태 받기. 랜선의 연결 상태만 쓴다
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           s (const NDIS_STATUS_INDICATION*) - 상태 번호와 내용
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMIndicateStatusEx()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_link()
 */
static void NTAPI nd_NdisMIndicateStatusEx( ND_MINIPORT* mp, const NDIS_STATUS_INDICATION* s )
{
    if( s->StatusCode == NDIS_STATUS_LINK_STATE && s->StatusBuffer && s->StatusBufferSize >= 8 )
        nd_link( mp, ( ( const ULONG* )s->StatusBuffer )[ 1 ] == 1 );   // MediaConnectStateConnected
    else if( s->StatusCode == NDIS_STATUS_MEDIA_CONNECT ) nd_link( mp, TRUE );
    else if( s->StatusCode == NDIS_STATUS_MEDIA_DISCONNECT ) nd_link( mp, FALSE );
}

/**
 *  늦게 끝난 설정 요청의 결과 받기
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           request (NDIS_OID_REQUEST*) - 끝난 요청
 *           status (NDIS_STATUS) - 결과 번호
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMOidRequestComplete()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_complete()
 */
static void NTAPI nd_NdisMOidRequestComplete( ND_MINIPORT* mp, NDIS_OID_REQUEST* request, NDIS_STATUS status ) { ( void )request; nd_complete( mp, status ); }
/**
 *  늦게 끝난 일시 정지의 결과 받기
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMPauseComplete()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_complete()
 */
static void NTAPI nd_NdisMPauseComplete( ND_MINIPORT* mp ) { nd_complete( mp, NDIS_STATUS_SUCCESS ); }
/**
 *  늦게 끝난 다시 시작의 결과 받기
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           status (NDIS_STATUS) - 결과 번호
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMRestartComplete()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_complete()
 */
static void NTAPI nd_NdisMRestartComplete( ND_MINIPORT* mp, NDIS_STATUS status ) { nd_complete( mp, status ); }
/**
 *  늦게 끝난 카드 초기화의 결과 받기
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           status (NDIS_STATUS) - 결과 번호
 *           addressing (BOOLEAN) - 주소 설정을 다시 해야 하는지
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMResetComplete()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_complete()
 */
static void NTAPI nd_NdisMResetComplete( ND_MINIPORT* mp, NDIS_STATUS status, BOOLEAN addressing ) { ( void )addressing; nd_complete( mp, status ); }

/**
 *  카드의 송신과 수신을 시작하게 하기(드라이버의 Restart)
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *  반환   : NDIS_STATUS - 0(NDIS_STATUS_SUCCESS)이면 성공, 아니면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMRegisterMiniportDriver() → (콜백) nd_dispatch() → nd_start() → nd_restart()
 *  호출하는 곳 : nd_start()
 *  호출하는 함수 : memset(), Lock(), dk_KeClearEvent(), nd_wait(), Unlock()
 */
static NDIS_STATUS nd_restart( ND_MINIPORT* mp )
{
    struct { NDIS_HEADER Header; PVOID Attributes; ULONG Flags; } p;
    memset( &p, 0, sizeof( p ) );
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

/**
 *  카드의 송신과 수신을 멈추게 하기(드라이버의 Pause). 끝날 때까지 기다린다
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMRegisterMiniportDriver() → (콜백) nd_add_device() → nd_remove() → nd_halt() → nd_pause()
 *  호출하는 곳 : nd_halt()
 *  호출하는 함수 : memset(), Lock(), dk_KeClearEvent(), nd_wait(), Pause, Unlock()
 */
static void nd_pause( ND_MINIPORT* mp )
{
    struct { NDIS_HEADER Header; ULONG Flags, Reason; } p;
    if( !mp->running ) return;
    memset( &p, 0, sizeof( p ) );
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
/**
 *  드라이버의 인터럽트 처리 함수를 한 번 부르기
 *
 *  기능   : 함수가 바라면 나머지 일(DPC)을 예약한다. 인터럽트가 왔을 때와 1ms마다의 폴링이 함께 쓴다.
 *  입력   : i (ND_INTERRUPT*) - 인터럽트 하나
 *  반환   : BOOL - 이 카드의 인터럽트였으면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → DriverNtos_Tick() → (콜백) nt_tick() → DriverNdis_Poll() → nd_isr_once()
 *           또는 드라이버(.sys) → [gs_exports] nd_NdisMRegisterInterruptEx() → (콜백) nd_isr() → nd_isr_once()
 *  호출하는 곳 : nd_isr(), DriverNdis_Poll()
 *  호출하는 함수 : dk_KeInsertQueueDpc()
 */
static BOOL nd_isr_once( ND_INTERRUPT* i )
{
    BOOLEAN queue = FALSE;
    ULONG targets = 0;
    if( !i->active ) return FALSE;
    BOOL mine = i->c.Isr( i->context, &queue, &targets ) ? TRUE : FALSE;
    if( mine && queue ) dk_KeInsertQueueDpc( &i->dpc, NULL, NULL );
    return mine;
}

/**
 *  인터럽트 컨트롤러가 부르는 처리 함수
 *
 *  입력   : connection (PVOID) - 연결된 인터럽트
 *           context (PVOID) - ND_INTERRUPT
 *  반환   : BOOLEAN - 이 카드의 인터럽트였으면 TRUE
 *  콜스택 : IRQ → 인터럽트 핸들러 → 연결된 인터럽트 목록 → nd_isr() → nd_isr_once() → 드라이버의 Isr
 *  호출하는 곳 : nd_NdisMRegisterInterruptEx()(주소를 넘김)
 *  호출하는 함수 : nd_isr_once()
 */
static BOOLEAN NTAPI nd_isr( PVOID connection, PVOID context ) { ( void )connection; return nd_isr_once( ( ND_INTERRUPT* )context ); }

/**
 *  인터럽트 뒤의 나머지 일을 드라이버에 시키기. 받은 프레임을 꺼내고 보낸 것을 정리한다
 *
 *  입력   : dpc (KDPC*) - 지연 처리(DPC) 개체
 *           context (PVOID) - ND_INTERRUPT
 *           dpcContext (PVOID) - 드라이버가 예약할 때 준 값
 *           arg2 (PVOID) - 쓰지 않는 값
 *  반환   : 없음
 *  콜스택 : nd_isr_once() → dk_KeInsertQueueDpc() → (DPC 처리) nd_dpc() → 드라이버의 Dpc
 *  호출하는 곳 : nd_NdisMRegisterInterruptEx()(주소를 넘김)
 *  호출하는 함수 : memset(), dk_KeInsertQueueDpc()
 */
static void NTAPI nd_dpc( KDPC* dpc, PVOID context, PVOID dpcContext, PVOID arg2 )
{
    ND_INTERRUPT* i = ( ND_INTERRUPT* )context;
    struct { NDIS_HEADER Header; ULONG MaxNbls, More; } throttle;
    ( void )arg2;
    if( !i->active ) return;
    memset( &throttle, 0, sizeof( throttle ) );
    throttle.Header.Type = 0x80;
    throttle.Header.Revision = 1;
    throttle.Header.Size = sizeof( throttle );
    throttle.MaxNbls = 0xFFFFFFFF;
    i->c.Dpc( i->context, dpcContext, &throttle, NULL );
    // [비트] 비트 0 : 처리할 것이 더 남았다. 한 번 더 부르게 예약한다
    if( throttle.More & 1 ) dk_KeInsertQueueDpc( dpc, dpcContext, NULL );
}

/**
 *  드라이버의 인터럽트 처리 함수 등록하기
 *
 *  기능   : 메시지 방식(MSI)은 쓰지 않고 선 방식 IRQ에 연결한다. IRQ를 쓸 수 없는 컴퓨터에서는 1ms 폴링만으로 동작한다.
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           context (PVOID) - 드라이버가 함께 받을 값
 *           c (NDIS_INTERRUPT_CHARACTERISTICS*) - 드라이버가 준 처리 함수들. 쓰기로 한 방식(1 = 선 방식)을 적어 돌려준다
 *  출력   : c (NDIS_INTERRUPT_CHARACTERISTICS*) - 드라이버가 준 처리 함수들. 쓰기로 한 방식(1 = 선 방식)을 적어 돌려준다
 *           handle (NDIS_HANDLE*) - 만들어진 것의 핸들
 *  반환   : NDIS_STATUS - 0(NDIS_STATUS_SUCCESS)이면 성공, 아니면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMRegisterInterruptEx()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : AllocateMemory(), memset(), dk_memcpy(), dk_KeInitializeDpc(), nd_dpc()(주소를 넘김), DriverManager_GetPci(), dk_IoConnectInterrupt(), nd_isr()(주소를 넘김)
 */
static NDIS_STATUS NTAPI nd_NdisMRegisterInterruptEx( ND_MINIPORT* mp, PVOID context, NDIS_INTERRUPT_CHARACTERISTICS* c, NDIS_HANDLE* handle )
{
    *handle = NULL;
    if( !c->Isr || !c->Dpc ) return NDIS_STATUS_FAILURE;
    ND_INTERRUPT* i = ( ND_INTERRUPT* )AllocateMemory( sizeof( ND_INTERRUPT ) );
    if( !i ) return NDIS_STATUS_RESOURCES;
    memset( i, 0, sizeof( *i ) );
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

/**
 *  인터럽트 처리 함수의 등록 지우기
 *
 *  기능   : 처리 함수, DPC, 폴링이 모두 이 개체를 놓을 때까지 기다린 뒤에 메모리를 돌려준다.
 *  입력   : i (ND_INTERRUPT*) - 인터럽트 하나
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMDeregisterInterruptEx()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_lock_interrupts(), dk_unlock_interrupts(), dk_IoDisconnectInterrupt(), dk_KeRemoveQueueDpc(), dk_KeFlushQueuedDpcs(), Sleep(), FreeMemory()
 */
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

/**
 *  인터럽트 처리 함수와 겹치지 않게 함수 하나 실행하기
 *
 *  입력   : i (ND_INTERRUPT*) - 인터럽트 하나
 *           message (ULONG) - 메시지 방식 인터럽트의 번호
 *           routine (BOOLEAN ( NTAPI * )( PVOID )) - 실행할 함수
 *           context (PVOID) - 드라이버가 함께 받을 값
 *  반환   : BOOLEAN - 함수가 돌려준 값
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMSynchronizeWithInterruptEx()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_raise(), dk_lock_interrupts(), dk_unlock_interrupts(), dk_lower()
 */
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

/**
 *  나머지 일(DPC)을 직접 예약하기
 *
 *  입력   : i (ND_INTERRUPT*) - 인터럽트 하나
 *           message (ULONG) - 메시지 방식 인터럽트의 번호
 *           targets (ULONG) - 실행할 CPU. 고르지 않는다
 *           context (PVOID) - 드라이버가 함께 받을 값
 *  반환   : ULONG - 예약한 수(0이나 1)
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMQueueDpc()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_KeInsertQueueDpc()
 */
static ULONG NTAPI nd_NdisMQueueDpc( ND_INTERRUPT* i, ULONG message, ULONG targets, PVOID context )
{
    ( void )message; ( void )targets;
    return dk_KeInsertQueueDpc( &i->dpc, context, NULL ) ? 1 : 0;
}

/**
 *  카드가 응답하지 않으면 초기화해서 다시 쓰게 하기
 *
 *  기능   : 응답하지 않는 카드를 다시 시작한다 (MiniportCheckForHangEx)
 *  입력   : work (DK_WORK*) - 어댑터 안에 들어 있는 작업
 *  반환   : 없음
 *  콜스택 : 타이머 인터럽트(1ms) → DriverNtos_Tick() → nt_tick() → DriverNdis_Poll() → dk_queue_work() → (작업 태스크) nt_worker_task() → nd_check_hang() → 드라이버의 CheckForHang → Reset
 *  호출하는 곳 : nd_add_device()(주소를 넘김)
 *  호출하는 함수 : Lock(), DebugLog_Write(), dk_KeClearEvent(), nd_wait(), Unlock(), nd_set_filter()
 */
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

/**
 *  1ms마다 모든 카드의 인터럽트 처리 함수를 한 번씩 부르고, 때가 되면 응답하는지 검사하게 하기
 *
 *  기능   : 인터럽트가 오지 않는 컴퓨터에서도 네트워크가 되게 한다. 드라이버의 코드를 부르기 전에 CPU 상태를 저장하고(dk_enter) 우선순위(CR8)를
 *           인터럽트 수준으로 올린다.
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 타이머 인터럽트(1ms) → TimerHandler() → DriverNtos_Tick() → dk_run_in_interrupt() → nt_tick() → DriverNdis_Poll() → nd_isr_once()
 *  호출하는 곳 : nt_tick()
 *  호출하는 함수 : dk_lock_interrupts(), dk_enter(), nd_isr_once(), dk_leave(), GetTickCount(), dk_queue_work(), dk_unlock_interrupts()
 */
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
/**
 *  카드를 멈추고 네트워크 스택에서 빼기(드라이버의 Halt)
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMRegisterMiniportDriver() → (콜백) nd_add_device() → nd_remove() → nd_halt()
 *  호출하는 곳 : nd_start(), nd_remove()
 *  호출하는 함수 : nd_pause(), dk_JgNetUnregisterAdapter()
 */
static void nd_halt( ND_MINIPORT* mp )
{
    if( !mp->initialized ) return;
    nd_pause( mp );
    if( mp->adapter ) dk_JgNetUnregisterAdapter( mp->adapter );
    mp->adapter = NULL;
    mp->driver->c.Halt( mp->context, 0 );       // NdisHaltDeviceDisabled
    mp->initialized = FALSE;
}

/**
 *  장치 시작하기 : 드라이버의 Initialize를 부르고 네트워크 스택에 카드를 등록한다
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           resources (const CM_RESOURCE_LIST*) - PnP가 정한 메모리 주소, 포트, IRQ
 *  반환   : NTSTATUS - 0 이상이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버 관리자 → IRP_MN_START_DEVICE → nd_dispatch() → nd_start() → 드라이버의 Initialize → nd_restart() → dk_JgNetRegisterAdapter()
 *  호출하는 곳 : nd_dispatch()
 *  호출하는 함수 : memset(), DebugLog_Write(), nd_restart(), dk_JgNetRegisterAdapter(), nd_send()(주소를 넘김), nd_halt(), nd_set_filter(), dk_JgNetSetLink(), GetTickCount()
 */
static NTSTATUS nd_start( ND_MINIPORT* mp, const CM_RESOURCE_LIST* resources )
{
    NDIS_INIT_PARAMETERS p;
    if( resources ) mp->resources = *resources;
    memset( &p, 0, sizeof( p ) );
    p.Header.Type = 0x81;
    p.Header.Revision = 1;
    p.Header.Size = 0x38;
    p.AllocatedResources = &mp->resources.Version;      // NDIS_RESOURCE_LIST: 버전, 개수, 자원
    p.MiniportAddDeviceContext = mp->addContext;
    p.IfIndex = 1;
    // [비트] 어댑터의 번호(LUID) : 비트 48~63 = 종류(6 이더넷), 비트 24~47 = 순서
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

/**
 *  장치가 갑자기 빠졌다고 드라이버에 알리기
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMRegisterMiniportDriver() → (콜백) nd_dispatch() → nd_surprise_removal()
 *  호출하는 곳 : nd_dispatch()
 *  호출하는 함수 : memset()
 */
static void nd_surprise_removal( ND_MINIPORT* mp )
{
    struct { NDIS_HEADER Header; ULONG Port, Event; PVOID Buffer; ULONG Length; PVOID Reserved[ 2 ]; } e;
    memset( &e, 0, sizeof( e ) );
    e.Header.Type = 0x80;
    e.Header.Revision = 1;
    e.Header.Size = 0x30;
    e.Event = 2;                                        // NdisDevicePnPEventSurpriseRemoved
    if( mp->initialized && mp->driver->c.PnpEvent ) mp->driver->c.PnpEvent( mp->context, &e );
}

/**
 *  장치 개체에서 어댑터 찾기
 *
 *  입력   : fdo (DEVICE_OBJECT*) - 이 드라이버가 만든 장치 개체
 *  반환   : ND_MINIPORT* - 어댑터
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMRegisterMiniportDriver() → (콜백) nd_dispatch() → nd_miniport()
 *  호출하는 곳 : nd_dispatch()
 */
static ND_MINIPORT* nd_miniport( DEVICE_OBJECT* fdo ) { return *( ND_MINIPORT** )fdo->DeviceExtension; }

/**
 *  장치 없애기 : 멈추고, 목록에서 빼고, 메모리를 돌려준다
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMRegisterMiniportDriver() → (콜백) nd_add_device() → nd_remove()
 *  호출하는 곳 : nd_dispatch(), nd_add_device()
 *  호출하는 함수 : Lock(), nd_halt(), dk_lock_interrupts(), dk_unlock_interrupts(), Unlock(), Sleep(), dk_IoDetachDevice(), dk_IoDeleteDevice(), FreeMemory()
 */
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

/**
 *  장치에 온 요청(IRP) 처리하기 : 시작, 제거, 갑작스런 제거, 전원
 *
 *  입력   : device (DEVICE_OBJECT*) - 장치 개체
 *           irp (IRP*) - 요청
 *  반환   : NTSTATUS - 0 이상이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버 관리자 → dk_IofCallDriver() → [MajorFunction] nd_dispatch()
 *  호출하는 곳 : nd_NdisMRegisterMiniportDriver()(주소를 넘김)
 *  호출하는 함수 : nd_miniport(), nd_start(), nd_surprise_removal(), nd_remove(), dk_IofCallDriver(), DriverKernel_CompleteRequest()
 */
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

/**
 *  드라이버 개체에서 등록 정보 찾기
 *
 *  입력   : object (const DRIVER_OBJECT*) - 드라이버 개체
 *  반환   : ND_DRIVER* - 등록 정보. 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMRegisterMiniportDriver() → (콜백) nd_add_device() → nd_find_driver()
 *  호출하는 곳 : nd_add_device(), nd_unload()
 */
static ND_DRIVER* nd_find_driver( const DRIVER_OBJECT* object )
{
    for( int i = 0 ; i < ND_MAX_MINIPORTS ; i++ )
        if( gs_drivers[ i ] && gs_drivers[ i ]->object == object ) return gs_drivers[ i ];
    return NULL;
}

/**
 *  새 장치 하나를 맡을 어댑터 만들기(드라이버의 AddDevice 대신)
 *
 *  입력   : object (DRIVER_OBJECT*) - 드라이버 개체
 *           pdo (DEVICE_OBJECT*) - PCI 장치를 나타내는 장치 개체
 *  반환   : NTSTATUS - 0 이상이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버 관리자 → DriverExtension->AddDevice → nd_add_device()
 *  호출하는 곳 : nd_NdisMRegisterMiniportDriver()(주소를 넘김)
 *  호출하는 함수 : nd_find_driver(), AllocateMemory(), memset(), dk_IoCreateDevice(), FreeMemory(), nd_check_hang()(주소를 넘김), dk_KeInitializeEvent(), InitializeSpinLock(), InitializeMutex(), dk_lock_interrupts() 외 4개
 */
static NTSTATUS NTAPI nd_add_device( DRIVER_OBJECT* object, DEVICE_OBJECT* pdo )
{
    ND_DRIVER* driver = nd_find_driver( object );
    DEVICE_OBJECT* fdo;
    ND_MINIPORT* mp = ( ND_MINIPORT* )AllocateMemory( sizeof( ND_MINIPORT ) );
    if( !mp ) return STATUS_INSUFFICIENT_RESOURCES;
    memset( mp, 0, sizeof( *mp ) );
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
    // [비트] "초기화 중" 비트를 꺼서 이제 요청을 받아도 된다고 알린다
    else fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return status;
}

/* ---------------------------------------------------------------------------
 * 드라이버 등록
 * ------------------------------------------------------------------------- */
/**
 *  드라이버를 내릴 때 드라이버의 Unload 부르기
 *
 *  입력   : object (DRIVER_OBJECT*) - 드라이버 개체
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMRegisterMiniportDriver() → (콜백) nd_unload()
 *  호출하는 곳 : nd_NdisMRegisterMiniportDriver()(주소를 넘김)
 *  호출하는 함수 : nd_find_driver()
 */
static void NTAPI nd_unload( DRIVER_OBJECT* object )
{
    ND_DRIVER* d = nd_find_driver( object );
    if( d && d->c.Unload ) d->c.Unload( object );       // 여기서 NdisMDeregisterMiniportDriver()를 부른다
}

/**
 *  네트워크 드라이버 등록하기. NDIS 6.x만 받는다
 *
 *  기능   : 드라이버의 처리 함수들을 기억하고, 장치 추가와 PnP 요청이 이 파일의 함수로 오게 한다.
 *  입력   : object (DRIVER_OBJECT*) - 드라이버 개체
 *           registry (UNICODE_STRING*) - 드라이버의 레지스트리 경로
 *           context (NDIS_HANDLE) - 드라이버가 함께 받을 값
 *           c (const NDIS_CHARACTERISTICS*) - 처리 함수들(Initialize, Halt, Send, Return …)
 *  출력   : handle (NDIS_HANDLE*) - 만들어진 것의 핸들
 *  반환   : NDIS_STATUS - 0 성공, NDIS_STATUS_BAD_VERSION 지원하지 않는 판, NDIS_STATUS_RESOURCES 자리나 메모리 없음
 *  콜스택 : 드라이버의 DriverEntry() → NdisMRegisterMiniportDriver → nd_NdisMRegisterMiniportDriver()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : DebugLog_Write(), AllocateMemory(), FreeMemory(), memset(), dk_memcpy(), nd_add_device()(주소를 넘김), nd_unload()(주소를 넘김), nd_dispatch()(주소를 넘김)
 */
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
    memset( d, 0, sizeof( *d ) );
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

/**
 *  네트워크 드라이버의 등록 지우기
 *
 *  입력   : d (ND_DRIVER*) - 등록된 드라이버
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMDeregisterMiniportDriver()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : FreeMemory()
 */
static void NTAPI nd_NdisMDeregisterMiniportDriver( ND_DRIVER* d )
{
    for( int i = 0 ; i < ND_MAX_MINIPORTS ; i++ )
        if( d && gs_drivers[ i ] == d ) { gs_drivers[ i ] = NULL; FreeMemory( d ); return; }
}

/**
 *  선택 기능의 처리 함수 받기. 장치 추가와 제거 알림만 쓴다
 *
 *  기능   : 선택 기능은 AddDevice 알림만 쓴다. 나머지(MSI-X 자원 고르기, 오프로드 등)는 부르지 않는다
 *  입력   : d (ND_DRIVER*) - 등록된 드라이버
 *           h (const NDIS_OPTIONAL_HANDLERS*) - 처리 함수들
 *  반환   : NDIS_STATUS - 0(NDIS_STATUS_SUCCESS)이면 성공, 아니면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisSetOptionalHandlers()
 *  등록된 표 : gs_exports
 */
static NDIS_STATUS NTAPI nd_NdisSetOptionalHandlers( ND_DRIVER* d, const NDIS_OPTIONAL_HANDLERS* h )
{
    if( h->Header.Type == 0x92 )                // NDIS_OBJECT_TYPE_MINIPORT_PNP_CHARACTERISTICS
    {
        d->addDevice = h->Handler[ 0 ];
        d->removeDevice = h->Handler[ 1 ];
    }
    return NDIS_STATUS_SUCCESS;
}

/**
 *  드라이버가 알려 주는 카드의 성질 받기
 *
 *  기능   : 등록 성질에서 드라이버의 문맥과 응답 검사 간격을, 일반 성질에서 MAC 주소와 연결 상태를 가져온다.
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           a (const NDIS_HEADER*) - 성질. 머리의 Type으로 종류를 구분한다(0x9E 등록, 0xA4 장치 추가, 0x9F 일반)
 *  반환   : NDIS_STATUS - 0 성공, NDIS_STATUS_NOT_SUPPORTED 이더넷이 아님
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMSetMiniportAttributes()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : DebugLog_Write(), dk_memcpy(), nd_link()
 */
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

/**
 *  카드의 설정(INF의 AddReg) 열기의 공통 부분
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *  출력   : handle (NDIS_HANDLE*) - 만들어진 것의 핸들
 *  반환   : NDIS_STATUS - 0(NDIS_STATUS_SUCCESS)이면 성공, 아니면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisOpenConfigurationEx() → nd_open_config()
 *  호출하는 곳 : nd_NdisOpenConfigurationEx()
 *  호출하는 함수 : AllocateMemory(), DriverManager_GetParams()
 */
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

/**
 *  카드의 설정 열기
 *
 *  입력   : object (const NDIS_CONFIGURATION_OBJECT*) - 어댑터의 핸들이 든 구조체
 *  출력   : handle (NDIS_HANDLE*) - 만들어진 것의 핸들
 *  반환   : NDIS_STATUS - 0(NDIS_STATUS_SUCCESS)이면 성공, 아니면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisOpenConfigurationEx()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_open_config()
 */
static NDIS_STATUS NTAPI nd_NdisOpenConfigurationEx( const NDIS_CONFIGURATION_OBJECT* object, NDIS_HANDLE* handle )
{
    return nd_open_config( ( ND_MINIPORT* )object->NdisHandle, handle );
}

/**
 *  설정을 닫고 읽은 값들의 메모리 돌려주기
 *
 *  입력   : c (ND_CONFIG*) - 열어 둔 설정
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisCloseConfiguration()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : FreeMemory()
 */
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

/**
 *  글자를 숫자로 바꾸기. 0x로 시작하면 16진수로 읽는다
 *
 *  입력   : s (const char*) - 글자
 *           base (ULONG) - 진법(10이나 16)
 *  반환   : ULONG - 숫자
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisReadConfiguration() → nd_number()
 *  호출하는 곳 : nd_NdisReadConfiguration()
 */
static ULONG nd_number( const char* s, ULONG base )
{
    ULONG v = 0;
    // [비트] 글자에 32를 OR 하면 대문자도 소문자가 된다. 0x로 시작하면 16진수다
    if( s[ 0 ] == '0' && ( s[ 1 ] | 32 ) == 'x' ) { s += 2; base = 16; }
    for( ; ; s++ )
    {
        ULONG d = ( *s >= '0' && *s <= '9' ) ? ( ULONG )( *s - '0' ) : ( ( *s | 32 ) >= 'a' && ( *s | 32 ) <= 'f' ) ? ( ULONG )( ( *s | 32 ) - 'a' + 10 ) : 99;
        if( d >= base ) return v;
        v = v * base + d;
    }
}

/**
 *  설정 값 하나 읽기
 *
 *  기능   : INF 파일의 값을 준다. 네트워크 스택이 받을 수 없는 기능(RSS, 묶어 받기 등)은 항상 0으로 답해 드라이버가 쓰지 않게 한다.
 *  입력   : c (ND_CONFIG*) - 열어 둔 설정
 *           keyword (const UNICODE_STRING*) - 값의 이름
 *           type (ULONG) - 바라는 종류(0 정수, 1 16진 정수, 2 글자)
 *  출력   : status (NDIS_STATUS*) - 결과 번호
 *           value (NDIS_PARAMETER**) - 값. 설정을 닫을 때까지 쓸 수 있다
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisReadConfiguration()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : Inf_CompareText(), dk_find_param(), AllocateMemory(), memset(), nd_number()
 */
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
    memset( v, 0, sizeof( *v ) );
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

/**
 *  설정 값 쓰기. 저장하지 않고 성공했다고 답한다
 *
 *  입력   : c (ND_CONFIG*) - 열어 둔 설정
 *           keyword (UNICODE_STRING*) - 값의 이름
 *           value (NDIS_PARAMETER*) - 새 값
 *  출력   : status (NDIS_STATUS*) - 결과 번호
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisWriteConfiguration()
 *  등록된 표 : gs_exports
 */
static void NTAPI nd_NdisWriteConfiguration( NDIS_STATUS* status, ND_CONFIG* c, UNICODE_STRING* keyword, NDIS_PARAMETER* value )
{
    ( void )c; ( void )keyword; ( void )value;
    *status = NDIS_STATUS_SUCCESS;              // 저장하지 않는다
}
/**
 *  사용자가 바꾼 MAC 주소 읽기. 없다고 답해 카드에 적힌 주소를 쓰게 한다
 *
 *  입력   : c (ND_CONFIG*) - 열어 둔 설정
 *  출력   : status (NDIS_STATUS*) - 결과 번호
 *           address (PVOID*) - 주소. 실패하면 NULL
 *           length (ULONG*) - 주소의 길이(0)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisReadNetworkAddress()
 *  등록된 표 : gs_exports
 */
static void NTAPI nd_NdisReadNetworkAddress( NDIS_STATUS* status, PVOID* address, ULONG* length, ND_CONFIG* c )
{
    ( void )c;
    *address = NULL;
    *length = 0;
    *status = NDIS_STATUS_FAILURE;              // 카드에 적힌 주소를 쓴다
}
/**
 *  설정의 하위 항목을 이름으로 열기. 없다고 답한다
 *
 *  입력   : c (ND_CONFIG*) - 열어 둔 설정
 *           name (UNICODE_STRING*) - 항목의 이름
 *  출력   : status (NDIS_STATUS*) - 결과 번호
 *           key (NDIS_HANDLE*) - 핸들(NULL)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisOpenConfigurationKeyByName()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : nd_NdisOpenConfigurationKeyByIndex()
 */
static void NTAPI nd_NdisOpenConfigurationKeyByName( NDIS_STATUS* status, ND_CONFIG* c, UNICODE_STRING* name, NDIS_HANDLE* key )
{
    ( void )c; ( void )name;
    *key = NULL;
    *status = NDIS_STATUS_FAILURE;
}
/**
 *  설정의 하위 항목을 순서로 열기. 없다고 답한다
 *
 *  입력   : c (ND_CONFIG*) - 열어 둔 설정
 *           index (ULONG) - 순서
 *  출력   : status (NDIS_STATUS*) - 결과 번호
 *           name (UNICODE_STRING*) - 항목의 이름
 *           key (NDIS_HANDLE*) - 핸들(NULL)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisOpenConfigurationKeyByIndex()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_NdisOpenConfigurationKeyByName()
 */
static void NTAPI nd_NdisOpenConfigurationKeyByIndex( NDIS_STATUS* status, ND_CONFIG* c, ULONG index, UNICODE_STRING* name, NDIS_HANDLE* key )
{
    ( void )index;
    nd_NdisOpenConfigurationKeyByName( status, c, name, key );
}

/* ---------------------------------------------------------------------------
 * 하드웨어 자원
 * ------------------------------------------------------------------------- */
/**
 *  카드의 PCI 설정 공간 읽기
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           space (ULONG) - 공간의 종류
 *           offset (ULONG) - 시작 위치
 *           length (ULONG) - 바이트 수
 *  출력   : buffer (PVOID) - 읽은 내용
 *  반환   : ULONG - 읽은 바이트 수
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMGetBusData()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : DriverManager_ConfigSpace()
 */
static ULONG NTAPI nd_NdisMGetBusData( ND_MINIPORT* mp, ULONG space, ULONG offset, PVOID buffer, ULONG length )
{
    ( void )space;
    return DriverManager_ConfigSpace( mp->pdo, offset, buffer, length, FALSE );
}
/**
 *  카드의 PCI 설정 공간에 쓰기
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           space (ULONG) - 공간의 종류
 *           offset (ULONG) - 시작 위치
 *           buffer (PVOID) - 쓸 내용
 *           length (ULONG) - 바이트 수
 *  반환   : ULONG - 쓴 바이트 수
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMSetBusData()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : DriverManager_ConfigSpace()
 */
static ULONG NTAPI nd_NdisMSetBusData( ND_MINIPORT* mp, ULONG space, ULONG offset, PVOID buffer, ULONG length )
{
    ( void )space;
    return DriverManager_ConfigSpace( mp->pdo, offset, buffer, length, TRUE );
}
/**
 *  카드의 레지스터가 있는 물리 주소를 커널에서 쓸 수 있게 하기
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           physical (PHYSICAL_ADDRESS) - 물리 주소
 *           length (ULONG) - 바이트 수
 *  출력   : address (PVOID*) - 주소. 실패하면 NULL
 *  반환   : NDIS_STATUS - 0(NDIS_STATUS_SUCCESS)이면 성공, 아니면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMMapIoSpace()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_MmMapIoSpace()
 */
static NDIS_STATUS NTAPI nd_NdisMMapIoSpace( PVOID* address, ND_MINIPORT* mp, PHYSICAL_ADDRESS physical, ULONG length )
{
    ( void )mp;
    *address = dk_MmMapIoSpace( physical, length, 0 );
    return *address ? NDIS_STATUS_SUCCESS : NDIS_STATUS_RESOURCES;
}
/**
 *  레지스터의 주소 돌려주기. 할 일이 없다
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           address (PVOID) - 주소
 *           length (ULONG) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMUnmapIoSpace()
 *  등록된 표 : gs_exports
 */
static void NTAPI nd_NdisMUnmapIoSpace( ND_MINIPORT* mp, PVOID address, ULONG length ) { ( void )mp; ( void )address; ( void )length; }
/**
 *  카드의 I/O 포트 쓰기. 포트 번호를 그대로 준다
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           port (ULONG) - 첫 포트
 *           count (ULONG) - 개수
 *  출력   : offset (PVOID*) - 포트 번호
 *  반환   : NDIS_STATUS - 0(NDIS_STATUS_SUCCESS)이면 성공, 아니면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMRegisterIoPortRange()
 *  등록된 표 : gs_exports
 */
static NDIS_STATUS NTAPI nd_NdisMRegisterIoPortRange( PVOID* offset, ND_MINIPORT* mp, ULONG port, ULONG count )
{
    ( void )mp; ( void )count;
    *offset = ( PVOID )( QWORD )port;
    return NDIS_STATUS_SUCCESS;
}
/**
 *  카드의 장치 개체와 자원 얻기. 필요 없는 것은 NULL로 부른다
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *  출력   : pdo (PVOID*) - PCI 장치를 나타내는 장치 개체
 *           fdo (PVOID*) - 이 드라이버의 장치 개체
 *           next (PVOID*) - 아래쪽 장치 개체
 *           resources (PVOID*) - 자원 목록
 *           translated (PVOID*) - 자원 목록(CPU가 쓰는 주소)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMGetDeviceProperty()
 *  등록된 표 : gs_exports
 */
static void NTAPI nd_NdisMGetDeviceProperty( ND_MINIPORT* mp, PVOID* pdo, PVOID* fdo, PVOID* next, PVOID* resources, PVOID* translated )
{
    if( pdo ) *pdo = mp->pdo;
    if( fdo ) *fdo = mp->fdo;
    if( next ) *next = mp->next;
    if( resources ) *resources = &mp->resources;
    if( translated ) *translated = &mp->resources;
}

/**
 *  카드와 함께 쓸 이어진 메모리 얻기(4GB 아래, 0으로 채움)
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           length (ULONG) - 바이트 수
 *           cached (BOOLEAN) - CPU 캐시를 쓰는 메모리인지
 *  출력   : address (PVOID*) - 주소. 실패하면 NULL
 *           physical (PHYSICAL_ADDRESS*) - 물리 주소
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMAllocateSharedMemory()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : nd_shared_complete()
 *  호출하는 함수 : dk_MmAllocateContiguousMemory(), dk_memset()
 */
static void NTAPI nd_NdisMAllocateSharedMemory( ND_MINIPORT* mp, ULONG length, BOOLEAN cached, PVOID* address, PHYSICAL_ADDRESS* physical )
{
    PHYSICAL_ADDRESS limit;
    ( void )mp; ( void )cached;
    limit.QuadPart = 0xFFFFFFFFLL;
    *address = dk_MmAllocateContiguousMemory( length, limit );
    physical->QuadPart = ( LONGLONG )( QWORD )*address;
    if( *address ) dk_memset( *address, 0, length );
}
/**
 *  카드와 함께 쓰던 메모리 돌려주기
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           length (ULONG) - 바이트 수
 *           cached (BOOLEAN) - CPU 캐시를 쓰는 메모리인지
 *           address (PVOID) - 주소
 *           physical (PHYSICAL_ADDRESS) - 물리 주소
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMFreeSharedMemory()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_MmFreeContiguousMemory()
 */
static void NTAPI nd_NdisMFreeSharedMemory( ND_MINIPORT* mp, ULONG length, BOOLEAN cached, PVOID address, PHYSICAL_ADDRESS physical )
{
    ( void )mp; ( void )length; ( void )cached; ( void )physical;
    dk_MmFreeContiguousMemory( address );
}

typedef struct { ND_MINIPORT* mp; NDIS_SG_DMA_DESCRIPTION d; } ND_DMA;
typedef struct { DK_WORK work; ND_DMA* dma; ULONG length; PVOID context; } ND_SHARED_WORK;

/**
 *  프레임을 조각 목록으로 카드에 넘기는 방법 등록하기
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           d (NDIS_SG_DMA_DESCRIPTION*) - 드라이버의 처리 함수. 조각 목록에 필요한 크기를 적어 돌려준다
 *  출력   : d (NDIS_SG_DMA_DESCRIPTION*) - 드라이버의 처리 함수. 조각 목록에 필요한 크기를 적어 돌려준다
 *           handle (NDIS_HANDLE*) - 만들어진 것의 핸들
 *  반환   : NDIS_STATUS - 0(NDIS_STATUS_SUCCESS)이면 성공, 아니면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMRegisterScatterGatherDma()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : AllocateMemory()
 */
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
/**
 *  조각 목록 방법의 등록 지우기
 *
 *  입력   : dma (ND_DMA*) - 카드가 메모리를 직접 읽고 쓰는 방법(DMA)의 등록 정보
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMDeregisterScatterGatherDma()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : FreeMemory()
 */
static void NTAPI nd_NdisMDeregisterScatterGatherDma( ND_DMA* dma ) { if( dma ) FreeMemory( dma ); }

/**
 *  프레임의 물리 주소 조각 목록을 만들어 드라이버의 처리 함수에 넘기기
 *
 *  입력   : dma (ND_DMA*) - 카드가 메모리를 직접 읽고 쓰는 방법(DMA)의 등록 정보
 *           nb (NET_BUFFER*) - 프레임 하나
 *           context (PVOID) - 드라이버가 함께 받을 값
 *           flags (ULONG) - 옵션
 *           buffer (PVOID) - 목록을 담을 드라이버의 버퍼. 모자라면 새로 할당한다
 *           size (ULONG) - 버퍼의 크기
 *  반환   : NDIS_STATUS - 0(NDIS_STATUS_SUCCESS)이면 성공, 아니면 오류 번호
 *  콜스택 : 드라이버의 Send → NdisMAllocateNetBufferSGList → nd_NdisMAllocateNetBufferSGList() → 드라이버의 ProcessSGList
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_build_sg(), AllocateMemory(), dk_raise(), dk_lower()
 */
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
/**
 *  조각 목록 돌려주기. 여기서 할당한 것만 메모리를 돌려준다
 *
 *  입력   : dma (ND_DMA*) - 카드가 메모리를 직접 읽고 쓰는 방법(DMA)의 등록 정보
 *           list (SCATTER_GATHER_LIST*) - 조각 목록
 *           nb (NET_BUFFER*) - 프레임 하나
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMFreeNetBufferSGList()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : FreeMemory()
 */
static void NTAPI nd_NdisMFreeNetBufferSGList( ND_DMA* dma, SCATTER_GATHER_LIST* list, NET_BUFFER* nb )
{
    ( void )dma; ( void )nb;
    if( list && list->Reserved == 1 ) FreeMemory( list );
}

/**
 *  함께 쓸 메모리를 얻어 드라이버에 알리기(작업 태스크에서)
 *
 *  입력   : work (DK_WORK*) - 커널 태스크가 실행할 일
 *  반환   : 없음
 *  콜스택 : nd_NdisMAllocateSharedMemoryAsyncEx() → dk_queue_work() → (작업 태스크) nt_worker_task() → nd_shared_complete() → 드라이버의 SharedMemoryComplete
 *  호출하는 곳 : nd_NdisMAllocateSharedMemoryAsyncEx()(주소를 넘김)
 *  호출하는 함수 : FreeMemory(), nd_NdisMAllocateSharedMemory()
 */
static void nd_shared_complete( DK_WORK* work )
{
    ND_SHARED_WORK w = *( ND_SHARED_WORK* )work;
    PVOID address;
    PHYSICAL_ADDRESS physical;
    FreeMemory( work );
    nd_NdisMAllocateSharedMemory( w.dma->mp, w.length, TRUE, &address, &physical );
    w.dma->d.SharedMemoryComplete( w.dma->mp->context, address, &physical, w.length, w.context );
}
/**
 *  함께 쓸 메모리를 나중에 받게 부탁하기
 *
 *  입력   : dma (ND_DMA*) - 카드가 메모리를 직접 읽고 쓰는 방법(DMA)의 등록 정보
 *           length (ULONG) - 바이트 수
 *           cached (BOOLEAN) - CPU 캐시를 쓰는 메모리인지
 *           context (PVOID) - 드라이버가 함께 받을 값
 *  반환   : NDIS_STATUS - NDIS_STATUS_PENDING(나중에 알림)이나 NDIS_STATUS_RESOURCES
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMAllocateSharedMemoryAsyncEx()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : AllocateMemory(), memset(), nd_shared_complete()(주소를 넘김), dk_queue_work()
 */
static NDIS_STATUS NTAPI nd_NdisMAllocateSharedMemoryAsyncEx( ND_DMA* dma, ULONG length, BOOLEAN cached, PVOID context )
{
    ND_SHARED_WORK* w = ( ND_SHARED_WORK* )AllocateMemory( sizeof( ND_SHARED_WORK ) );
    ( void )cached;
    if( !w ) return NDIS_STATUS_RESOURCES;
    memset( w, 0, sizeof( *w ) );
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
/**
 *  메모리 얻기(결과 번호로 답함)
 *
 *  입력   : length (ULONG) - 바이트 수
 *           tag (ULONG) - 메모리의 주인을 나타내는 4글자
 *  출력   : address (PVOID*) - 주소. 실패하면 NULL
 *  반환   : NDIS_STATUS - 0(NDIS_STATUS_SUCCESS)이면 성공, 아니면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateMemoryWithTag()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_ExAllocatePoolWithTag()
 */
static NDIS_STATUS NTAPI nd_NdisAllocateMemoryWithTag( PVOID* address, ULONG length, ULONG tag )
{
    *address = dk_ExAllocatePoolWithTag( 0, length, tag );
    return *address ? NDIS_STATUS_SUCCESS : NDIS_STATUS_RESOURCES;
}
/**
 *  메모리 얻기(주소로 답함)
 *
 *  입력   : handle (NDIS_HANDLE) - 어댑터나 드라이버의 핸들
 *           length (ULONG) - 바이트 수
 *           tag (ULONG) - 메모리의 주인을 나타내는 4글자
 *           priority (ULONG) - 급한 정도
 *  반환   : PVOID - 주소. 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateMemoryWithTagPriority()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_ExAllocatePoolWithTag()
 */
static PVOID NTAPI nd_NdisAllocateMemoryWithTagPriority( NDIS_HANDLE handle, ULONG length, ULONG tag, ULONG priority )
{
    ( void )handle; ( void )priority;
    return dk_ExAllocatePoolWithTag( 0, length, tag );
}
/**
 *  메모리 돌려주기
 *
 *  입력   : address (PVOID) - 주소
 *           length (ULONG) - 바이트 수
 *           flags (ULONG) - 옵션
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisFreeMemory()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_ExFreePoolWithTag()
 */
static void NTAPI nd_NdisFreeMemory( PVOID address, ULONG length, ULONG flags ) { ( void )length; ( void )flags; dk_ExFreePoolWithTag( address, 0 ); }
/**
 *  메모리 돌려주기
 *
 *  입력   : handle (NDIS_HANDLE) - 어댑터나 드라이버의 핸들
 *           address (PVOID) - 주소
 *           tag (ULONG) - 메모리의 주인을 나타내는 4글자
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisFreeMemoryWithTagPriority()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_ExFreePoolWithTag()
 */
static void NTAPI nd_NdisFreeMemoryWithTagPriority( NDIS_HANDLE handle, PVOID address, ULONG tag ) { ( void )handle; dk_ExFreePoolWithTag( address, tag ); }

/**
 *  메모리 조각(MDL) 만들기
 *
 *  입력   : handle (NDIS_HANDLE) - 어댑터나 드라이버의 핸들
 *           address (PVOID) - 주소
 *           length (ULONG) - 바이트 수
 *  반환   : MDL* - MDL. 실패하면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateMdl()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_allocate_mdl()
 */
static MDL* NTAPI nd_NdisAllocateMdl( NDIS_HANDLE handle, PVOID address, ULONG length ) { ( void )handle; return dk_allocate_mdl( address, length ); }
/**
 *  메모리 조각(MDL) 없애기
 *
 *  입력   : mdl (MDL*) - 메모리 조각
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisFreeMdl()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : FreeMemory()
 */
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

/**
 *  풀에서 개체 하나 꺼내기. 없으면 새로 할당한다. 데이터를 뺀 앞부분은 0으로 채운다
 *
 *  입력   : p (ND_POOL*) - 다 쓴 개체를 모아 두는 풀
 *  반환   : PVOID - 개체. 메모리가 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateNetBuffer() → nd_pool_take()
 *  호출하는 곳 : nd_allocate_list(), nd_NdisAllocateNetBuffer()
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock(), AllocateMemory(), dk_memset()
 */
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
/**
 *  다 쓴 개체를 풀에 돌려놓기. 개체의 첫 8바이트로 목록을 잇는다
 *
 *  입력   : p (ND_POOL*) - 다 쓴 개체를 모아 두는 풀
 *           item (PVOID) - 개체
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisFreeNetBufferList() → nd_pool_give()
 *  호출하는 곳 : nd_NdisFreeNetBufferList(), nd_NdisFreeNetBuffer()
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock()
 */
static void nd_pool_give( ND_POOL* p, PVOID item )
{
    LockForSpinLock( &p->lock );
    *( PVOID* )item = p->free;
    p->free = item;
    UnlockForSpinLock( &p->lock );
}
/**
 *  풀 만들기의 공통 부분
 *
 *  입력   : kind (ULONG) - 1 NET_BUFFER_LIST, 2 NET_BUFFER
 *           withBuffer (BOOL) - 묶음마다 NET_BUFFER도 하나 넣을지
 *           contextSize (ULONG) - 묶음에 붙일 드라이버용 공간의 크기
 *           dataSize (ULONG) - 프레임의 내용까지 함께 할당할 크기(0이면 따로)
 *  반환   : ND_POOL* - 풀. 메모리가 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateNetBufferListPool() → nd_pool_create()
 *  호출하는 곳 : nd_NdisAllocateNetBufferListPool(), nd_NdisAllocateNetBufferPool(), nd_NdisAllocateCloneNetBufferList()
 *  호출하는 함수 : AllocateMemory(), memset(), InitializeSpinLock()
 */
static ND_POOL* nd_pool_create( ULONG kind, BOOL withBuffer, ULONG contextSize, ULONG dataSize )
{
    ND_POOL* p = ( ND_POOL* )AllocateMemory( sizeof( ND_POOL ) );
    if( !p ) return NULL;
    memset( p, 0, sizeof( *p ) );
    p->kind = kind;
    p->withBuffer = withBuffer;
    // [비트] 16의 배수로 올린다(15를 더하고 아래 4비트를 지운다)
    p->contextSize = contextSize ? ( ( contextSize + 15 ) & ~15U ) + sizeof( NET_BUFFER_LIST_CONTEXT ) : 0;
    p->dataSize = dataSize;
    p->size = ( kind == 1 ? sizeof( NET_BUFFER_LIST ) + p->contextSize : 0 ) + ( kind == 2 || withBuffer ? sizeof( NET_BUFFER ) : 0 );
    if( dataSize ) p->size += sizeof( MDL ) + ( dataSize / 4096 + 2 ) * 8 + dataSize;
    InitializeSpinLock( &p->lock );
    return p;
}
/**
 *  풀과 그 안의 개체를 모두 없애기
 *
 *  입력   : p (ND_POOL*) - 다 쓴 개체를 모아 두는 풀
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisFreeNetBufferListPool()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : FreeMemory()
 */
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
/**
 *  프레임 묶음의 풀 만들기
 *
 *  입력   : handle (NDIS_HANDLE) - 어댑터나 드라이버의 핸들
 *           p (const NDIS_NBL_POOL_PARAMETERS*) - 묶음에 함께 넣을 것들의 크기
 *  반환   : NDIS_HANDLE - 풀. 실패하면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateNetBufferListPool()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_pool_create()
 */
static NDIS_HANDLE NTAPI nd_NdisAllocateNetBufferListPool( NDIS_HANDLE handle, const NDIS_NBL_POOL_PARAMETERS* p )
{
    ( void )handle;
    return nd_pool_create( 1, p->AllocateNetBuffer ? TRUE : FALSE, p->ContextSize, p->AllocateNetBuffer ? p->DataSize : 0 );
}
/**
 *  프레임의 풀 만들기
 *
 *  입력   : handle (NDIS_HANDLE) - 어댑터나 드라이버의 핸들
 *           p (const NDIS_NB_POOL_PARAMETERS*) - 함께 할당할 내용의 크기
 *  반환   : NDIS_HANDLE - 풀. 실패하면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateNetBufferPool()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_pool_create()
 */
static NDIS_HANDLE NTAPI nd_NdisAllocateNetBufferPool( NDIS_HANDLE handle, const NDIS_NB_POOL_PARAMETERS* p )
{
    ( void )handle;
    return nd_pool_create( 2, TRUE, 0, p->DataSize );
}

/**
 *  프레임의 시작 위치가 들어 있는 메모리 조각을 찾아 적어 두기
 *
 *  입력   : nb (NET_BUFFER*) - 프레임
 *  출력   : nb (NET_BUFFER*) - 프레임
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateCloneNetBufferList() → nd_set_current()
 *  호출하는 곳 : nd_init_buffer(), nd_NdisAllocateCloneNetBufferList(), nd_NdisAdvanceNetBufferDataStart(), nd_NdisRetreatNetBufferDataStart(), nd_NdisAdjustNetBufferCurrentMdl()
 */
static void nd_set_current( NET_BUFFER* nb )
{
    ULONG offset = nb->DataOffset;
    MDL* m = nb->MdlChain;
    while( m && m->Next && offset >= m->ByteCount ) { offset -= m->ByteCount; m = m->Next; }
    nb->CurrentMdl = m;
    nb->CurrentMdlOffset = offset;
}

/**
 *  NET_BUFFER 채우기. 조각을 주지 않았고 내용까지 할당하는 풀이면 MDL도 만든다
 *
 *  입력   : p (ND_POOL*) - 다 쓴 개체를 모아 두는 풀
 *           chain (MDL*) - MDL의 사슬(NULL 가능)
 *           offset (ULONG) - 시작 위치
 *           length (SIZE_T) - 바이트 수
 *  출력   : nb (NET_BUFFER*) - 채울 프레임
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateNetBuffer() → nd_init_buffer()
 *  호출하는 곳 : nd_allocate_list(), nd_NdisAllocateNetBuffer()
 *  호출하는 함수 : dk_set_mdl_pages(), nd_set_current()
 */
static void nd_init_buffer( ND_POOL* p, NET_BUFFER* nb, MDL* chain, ULONG offset, SIZE_T length )
{
    if( !chain && p->dataSize )                 // 데이터까지 함께 할당하는 풀
    {
        MDL* mdl = ( MDL* )( nb + 1 );
        BYTE* data = ( BYTE* )( mdl + 1 ) + ( p->dataSize / 4096 + 2 ) * 8;
        mdl->Size = ( CSHORT )( sizeof( MDL ) + ( p->dataSize / 4096 + 2 ) * 8 );
        // [비트] 데이터가 들어 있는 4KB 쪽의 시작 주소(아래 12비트를 지운다)와 쪽 안에서의 위치(아래 12비트)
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

/**
 *  프레임의 묶음 하나 만들기의 공통 부분
 *
 *  입력   : p (ND_POOL*) - 다 쓴 개체를 모아 두는 풀
 *           contextSize (USHORT) - 묶음에 붙일 드라이버용 공간의 크기
 *           backFill (USHORT) - 앞쪽에 비워 둘 크기
 *           buffer (BOOL) - NET_BUFFER도 하나 넣을지
 *           chain (MDL*) - MDL의 사슬(NULL 가능)
 *           offset (ULONG) - 시작 위치
 *           length (SIZE_T) - 바이트 수
 *  반환   : NET_BUFFER_LIST* - 묶음. 공간이 모자라거나 메모리가 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateNetBufferList() → nd_allocate_list()
 *  호출하는 곳 : nd_NdisAllocateNetBufferList(), nd_NdisAllocateNetBufferAndNetBufferList(), nd_NdisAllocateCloneNetBufferList()
 *  호출하는 함수 : nd_pool_take(), nd_init_buffer()
 */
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
        // [비트] 16의 배수로 내린다(아래 4비트를 지운다)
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
/**
 *  빈 묶음 만들기
 *
 *  입력   : p (ND_POOL*) - 다 쓴 개체를 모아 두는 풀
 *           contextSize (USHORT) - 묶음에 붙일 드라이버용 공간의 크기
 *           backFill (USHORT) - 앞쪽에 비워 둘 크기
 *  반환   : NET_BUFFER_LIST* - 묶음. 실패하면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateNetBufferList()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_allocate_list()
 */
static NET_BUFFER_LIST* NTAPI nd_NdisAllocateNetBufferList( ND_POOL* p, USHORT contextSize, USHORT backFill )
{
    return nd_allocate_list( p, contextSize, backFill, FALSE, NULL, 0, 0 );
}
/**
 *  프레임 하나가 든 묶음 만들기
 *
 *  입력   : p (ND_POOL*) - 다 쓴 개체를 모아 두는 풀
 *           contextSize (USHORT) - 묶음에 붙일 드라이버용 공간의 크기
 *           backFill (USHORT) - 앞쪽에 비워 둘 크기
 *           chain (MDL*) - MDL의 사슬(NULL 가능)
 *           offset (ULONG) - 시작 위치
 *           length (SIZE_T) - 바이트 수
 *  반환   : NET_BUFFER_LIST* - 묶음. 실패하면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateNetBufferAndNetBufferList()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_allocate_list()
 */
static NET_BUFFER_LIST* NTAPI nd_NdisAllocateNetBufferAndNetBufferList( ND_POOL* p, USHORT contextSize, USHORT backFill, MDL* chain, ULONG offset, SIZE_T length )
{
    return p->withBuffer ? nd_allocate_list( p, contextSize, backFill, TRUE, chain, offset, length ) : NULL;
}
/**
 *  묶음을 풀에 돌려놓기
 *
 *  입력   : l (NET_BUFFER_LIST*) - 프레임의 묶음
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisFreeNetBufferList()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : nd_NdisFreeCloneNetBufferList()
 *  호출하는 함수 : nd_pool_give()
 */
static void NTAPI nd_NdisFreeNetBufferList( NET_BUFFER_LIST* l ) { if( l ) nd_pool_give( ( ND_POOL* )l->NdisPoolHandle, l ); }
/**
 *  프레임 하나 만들기
 *
 *  입력   : p (ND_POOL*) - 다 쓴 개체를 모아 두는 풀
 *           chain (MDL*) - MDL의 사슬(NULL 가능)
 *           offset (ULONG) - 시작 위치
 *           length (SIZE_T) - 바이트 수
 *  반환   : NET_BUFFER* - 프레임. 실패하면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateNetBuffer()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : nd_NdisAllocateNetBufferMdlAndData(), nd_NdisAllocateCloneNetBufferList()
 *  호출하는 함수 : nd_pool_take(), nd_init_buffer()
 */
static NET_BUFFER* NTAPI nd_NdisAllocateNetBuffer( ND_POOL* p, MDL* chain, ULONG offset, SIZE_T length )
{
    NET_BUFFER* nb = ( NET_BUFFER* )nd_pool_take( p );
    if( nb ) nd_init_buffer( p, nb, chain, offset, length );
    return nb;
}
/**
 *  내용까지 함께 있는 프레임 만들기
 *
 *  입력   : p (ND_POOL*) - 다 쓴 개체를 모아 두는 풀
 *  반환   : NET_BUFFER* - 프레임. 그런 풀이 아니거나 실패하면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateNetBufferMdlAndData()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_NdisAllocateNetBuffer()
 */
static NET_BUFFER* NTAPI nd_NdisAllocateNetBufferMdlAndData( ND_POOL* p ) { return p->dataSize ? nd_NdisAllocateNetBuffer( p, NULL, 0, 0 ) : NULL; }
/**
 *  프레임을 풀에 돌려놓기
 *
 *  입력   : nb (NET_BUFFER*) - 프레임 하나
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisFreeNetBuffer()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : nd_free_clone_buffers()
 *  호출하는 함수 : nd_pool_give()
 */
static void NTAPI nd_NdisFreeNetBuffer( NET_BUFFER* nb ) { if( nb ) nd_pool_give( ( ND_POOL* )nb->NdisPoolHandle, nb ); }

/**
 *  복제한 묶음의 프레임과 새로 만든 메모리 조각 없애기
 *
 *  기능   : 원본의 조각을 그대로 쓰는 프레임은 ProtocolReserved[0]에 표시가 있어 조각을 지우지 않는다.
 *  입력   : l (NET_BUFFER_LIST*) - 프레임의 묶음
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisFreeCloneNetBufferList() → nd_free_clone_buffers()
 *  호출하는 곳 : nd_NdisFreeCloneNetBufferList()
 *  호출하는 함수 : FreeMemory(), nd_NdisFreeNetBuffer()
 */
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
/**
 *  복제한 묶음 없애기
 *
 *  입력   : l (NET_BUFFER_LIST*) - 프레임의 묶음
 *           flags (ULONG) - 옵션
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisFreeCloneNetBufferList()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : nd_NdisAllocateCloneNetBufferList()
 *  호출하는 함수 : nd_free_clone_buffers(), nd_NdisFreeNetBufferList()
 */
static void NTAPI nd_NdisFreeCloneNetBufferList( NET_BUFFER_LIST* l, ULONG flags )
{
    ( void )flags;
    nd_free_clone_buffers( l );
    nd_NdisFreeNetBufferList( l );
}
/**
 *  묶음 복제하기 : 내용은 원본과 함께 쓰고 틀만 새로 만든다
 *
 *  입력   : source (NET_BUFFER_LIST*) - 원본
 *           lists (ND_POOL*) - 묶음의 풀. NULL이면 기본 풀
 *           buffers (ND_POOL*) - 프레임의 풀. NULL이면 기본 풀
 *           flags (ULONG) - 비트 1이면 메모리 조각도 원본의 것을 쓴다
 *  반환   : NET_BUFFER_LIST* - 새 묶음. 실패하면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateCloneNetBufferList()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_pool_create(), nd_allocate_list(), nd_NdisAllocateNetBuffer(), nd_NdisFreeCloneNetBufferList(), dk_allocate_mdl(), nd_set_current()
 */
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
        // [비트] 비트 1 : 메모리 조각(MDL)도 원본의 것을 그대로 쓴다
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

/**
 *  프로토콜로 등록하기. 받아 주지만 이어 줄 카드는 없다
 *
 *  기능   : 드라이버가 프로토콜로도 등록할 수 있게 하지만, 묶어 줄 다른 어댑터는 없다
 *  입력   : context (NDIS_HANDLE) - 드라이버가 함께 받을 값
 *           characteristics (PVOID) - 처리 함수들
 *  출력   : handle (NDIS_HANDLE*) - 만들어진 것의 핸들
 *  반환   : NDIS_STATUS - 0(NDIS_STATUS_SUCCESS)이면 성공, 아니면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisRegisterProtocolDriver()
 *  등록된 표 : gs_exports
 */
static NDIS_STATUS NTAPI nd_NdisRegisterProtocolDriver( NDIS_HANDLE context, PVOID characteristics, NDIS_HANDLE* handle )
{
    static ULONG protocol;
    ( void )context; ( void )characteristics;
    *handle = &protocol;
    return NDIS_STATUS_SUCCESS;
}

/**
 *  묶음에 드라이버용 공간 더하기. 남은 공간이 있으면 그것을 쓴다
 *
 *  입력   : l (NET_BUFFER_LIST*) - 프레임의 묶음
 *           size (USHORT) - 바라는 크기
 *           backFill (USHORT) - 앞쪽에 비워 둘 크기
 *           tag (ULONG) - 메모리의 주인을 나타내는 4글자
 *  반환   : NDIS_STATUS - 0(NDIS_STATUS_SUCCESS)이면 성공, 아니면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateNetBufferListContext()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_ExAllocatePoolWithTag()
 */
static NDIS_STATUS NTAPI nd_NdisAllocateNetBufferListContext( NET_BUFFER_LIST* l, USHORT size, USHORT backFill, ULONG tag )
{
    if( l->Context && l->Context->Offset >= size )
    {
        l->Context->Offset = ( USHORT )( l->Context->Offset - size );
        return NDIS_STATUS_SUCCESS;
    }
    // [비트] 16의 배수로 올린다(15를 더하고 아래 4비트를 지운다)
    ULONG total = ( ( ULONG )size + backFill + 15 ) & ~15U;
    NET_BUFFER_LIST_CONTEXT* c = ( NET_BUFFER_LIST_CONTEXT* )dk_ExAllocatePoolWithTag( 0, sizeof( *c ) + total, tag );
    if( !c ) return NDIS_STATUS_RESOURCES;
    c->Next = l->Context;
    c->Size = ( USHORT )total;
    c->Offset = ( USHORT )( total - size );
    l->Context = c;
    return NDIS_STATUS_SUCCESS;
}
/**
 *  묶음에 더한 드라이버용 공간 돌려주기
 *
 *  입력   : l (NET_BUFFER_LIST*) - 프레임의 묶음
 *           size (USHORT) - 돌려줄 크기
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisFreeNetBufferListContext()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : FreeMemory()
 */
static void NTAPI nd_NdisFreeNetBufferListContext( NET_BUFFER_LIST* l, USHORT size )
{
    NET_BUFFER_LIST_CONTEXT* c = l->Context;
    if( !c ) return;
    c->Offset = ( USHORT )( c->Offset + size );
    if( c->Offset < c->Size || c == ( NET_BUFFER_LIST_CONTEXT* )( l + 1 ) ) return;
    l->Context = c->Next;
    FreeMemory( c );
}

/**
 *  프레임의 앞부분을 이어진 메모리로 얻기
 *
 *  기능   : 한 조각 안에 다 있으면 그 주소를 그대로 주고, 나뉘어 있으면 storage에 복사한다.
 *  입력   : nb (NET_BUFFER*) - 프레임 하나
 *           need (ULONG) - 바라는 바이트 수
 *           align (ULONG) - 주소가 맞춰져야 할 단위
 *           alignOffset (ULONG) - 단위에서 벗어날 수 있는 값
 *  출력   : storage (PVOID) - 복사할 자리(NULL 가능)
 *  반환   : PVOID - 주소. 얻을 수 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisGetDataBuffer()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_copy_out()
 */
static PVOID NTAPI nd_NdisGetDataBuffer( NET_BUFFER* nb, ULONG need, PVOID storage, ULONG align, ULONG alignOffset )
{
    MDL* m = nb->CurrentMdl;
    if( nb->DataLength < need || !m ) return NULL;
    if( m->ByteCount - nb->CurrentMdlOffset >= need && m->MappedSystemVa )
    {
        BYTE* p = ( BYTE* )m->MappedSystemVa + nb->CurrentMdlOffset;
        // [비트] align은 2의 거듭제곱이므로 align - 1과 AND 하면 나머지가 된다
        if( align <= 1 || ( ( QWORD )p & ( align - 1 ) ) == alignOffset ) return p;
    }
    return ( storage && nd_copy_out( nb, 0, ( BYTE* )storage, need ) == need ) ? storage : NULL;
}
/**
 *  프레임의 앞부분을 떼어 내기(시작을 뒤로 옮김)
 *
 *  입력   : nb (NET_BUFFER*) - 프레임
 *           delta (ULONG) - 바이트 수
 *           freeMdl (BOOLEAN) - 다 지나간 메모리 조각을 없앨지
 *           release (void ( NTAPI * )( MDL* )) - 조각을 없앨 함수(NULL이면 메모리 돌려주기)
 *  출력   : nb (NET_BUFFER*) - 프레임
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAdvanceNetBufferDataStart()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : FreeMemory(), nd_set_current()
 */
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
/**
 *  프레임의 앞에 머리를 붙일 자리 만들기(시작을 앞으로 옮김). 자리가 없으면 조각을 하나 더한다
 *
 *  입력   : nb (NET_BUFFER*) - 프레임
 *           delta (ULONG) - 바이트 수
 *           backFill (ULONG) - 앞쪽에 비워 둘 크기
 *           allocate (MDL* ( NTAPI * )( ULONG* )) - 조각을 만들 함수(NULL이면 여기서 만든다)
 *  출력   : nb (NET_BUFFER*) - 프레임
 *  반환   : NDIS_STATUS - 0(NDIS_STATUS_SUCCESS)이면 성공, 아니면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisRetreatNetBufferDataStart()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : AllocateMemory(), dk_allocate_mdl(), FreeMemory(), nd_set_current()
 */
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
/**
 *  프레임의 시작이 든 조각을 다시 찾기
 *
 *  입력   : nb (NET_BUFFER*) - 프레임 하나
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAdjustNetBufferCurrentMdl()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_set_current()
 */
static void NTAPI nd_NdisAdjustNetBufferCurrentMdl( NET_BUFFER* nb ) { nd_set_current( nb ); }
/**
 *  메모리 조각의 길이 바꾸기
 *
 *  입력   : mdl (MDL*) - 메모리 조각
 *           length (ULONG) - 바이트 수
 *  출력   : mdl (MDL*) - 메모리 조각
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAdjustMdlLength()
 *  등록된 표 : gs_exports
 */
static void NTAPI nd_NdisAdjustMdlLength( MDL* mdl, ULONG length ) { mdl->ByteCount = length; }
/**
 *  프레임이 물리 메모리에서 몇 조각인지 얻기
 *
 *  입력   : nb (NET_BUFFER*) - 프레임 하나
 *  반환   : ULONG - 조각의 수
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisQueryNetBufferPhysicalCount()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_build_sg()
 */
static ULONG NTAPI nd_NdisQueryNetBufferPhysicalCount( NET_BUFFER* nb ) { return ( ULONG )dk_build_sg( nb->CurrentMdl, nb->CurrentMdlOffset, nb->DataLength, NULL, 0 ); }
/**
 *  프레임에서 프레임으로 내용 복사하기
 *
 *  입력   : d (NET_BUFFER*) - 받을 프레임
 *           to (ULONG) - 받을 프레임에서의 위치
 *           length (ULONG) - 바이트 수
 *           s (NET_BUFFER*) - 원본 프레임
 *           from (ULONG) - 원본에서의 위치
 *  출력   : copied (ULONG*) - 복사한 바이트 수
 *  반환   : NDIS_STATUS - 0(NDIS_STATUS_SUCCESS)이면 성공, 아니면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisCopyFromNetBufferToNetBuffer()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_copy_out()
 */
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
/**
 *  묶음에 딸린 정보(체크섬, VLAN 등) 복사하기
 *
 *  입력   : s (const NET_BUFFER_LIST*) - 원본 묶음
 *  출력   : d (NET_BUFFER_LIST*) - 받을 묶음
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisCopySendNetBufferListInfo()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_memcpy()
 */
static void NTAPI nd_NdisCopySendNetBufferListInfo( NET_BUFFER_LIST* d, const NET_BUFFER_LIST* s ) { dk_memcpy( d->NetBufferListInfo, s->NetBufferListInfo, sizeof( d->NetBufferListInfo ) ); }

/* ---------------------------------------------------------------------------
 * 잠금, 이벤트, 타이머, 작업
 * ------------------------------------------------------------------------- */
/**
 *  잠금 얻기(다른 CPU가 놓을 때까지 돌며 기다린다)
 *
 *  입력   : lock (volatile KSPIN_LOCK*) - 스핀 락
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAcquireSpinLock() → nd_spin()
 *  호출하는 곳 : nd_NdisAcquireSpinLock(), nd_NdisDprAcquireSpinLock()
 *  호출하는 함수 : Pause
 */
static void nd_spin( volatile KSPIN_LOCK* lock ) { while( __sync_lock_test_and_set( lock, 1 ) ) while( *lock ) Pause(); }
/**
 *  스핀 락 준비하기
 *
 *  입력   : 없음
 *  출력   : l (NDIS_SPIN_LOCK*) - 스핀 락
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateSpinLock()
 *  등록된 표 : gs_exports
 */
static void NTAPI nd_NdisAllocateSpinLock( NDIS_SPIN_LOCK* l ) { l->SpinLock = 0; }
/**
 *  스핀 락 정리하기. 할 일이 없다
 *
 *  입력   : l (NDIS_SPIN_LOCK*) - 스핀 락
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisFreeSpinLock()
 *  등록된 표 : gs_exports
 */
static void NTAPI nd_NdisFreeSpinLock( NDIS_SPIN_LOCK* l ) { ( void )l; }
/**
 *  우선순위를 DISPATCH_LEVEL로 올리고 스핀 락 잡기
 *
 *  입력   : l (NDIS_SPIN_LOCK*) - 스핀 락
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAcquireSpinLock()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_raise(), nd_spin()
 */
static void NTAPI nd_NdisAcquireSpinLock( NDIS_SPIN_LOCK* l )
{
    KIRQL old = dk_raise( DISPATCH_LEVEL );
    nd_spin( &l->SpinLock );
    l->OldIrql = old;
}
/**
 *  스핀 락을 놓고 우선순위 되돌리기
 *
 *  입력   : l (NDIS_SPIN_LOCK*) - 스핀 락
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisReleaseSpinLock()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_lower()
 */
static void NTAPI nd_NdisReleaseSpinLock( NDIS_SPIN_LOCK* l )
{
    KIRQL old = l->OldIrql;
    __sync_lock_release( &l->SpinLock );
    dk_lower( old );
}
/**
 *  이미 DISPATCH_LEVEL인 곳에서 스핀 락 잡기
 *
 *  입력   : l (NDIS_SPIN_LOCK*) - 스핀 락
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisDprAcquireSpinLock()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_spin()
 */
static void NTAPI nd_NdisDprAcquireSpinLock( NDIS_SPIN_LOCK* l ) { nd_spin( &l->SpinLock ); }
/**
 *  이미 DISPATCH_LEVEL인 곳에서 스핀 락 놓기
 *
 *  입력   : l (NDIS_SPIN_LOCK*) - 스핀 락
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisDprReleaseSpinLock()
 *  등록된 표 : gs_exports
 */
static void NTAPI nd_NdisDprReleaseSpinLock( NDIS_SPIN_LOCK* l ) { __sync_lock_release( &l->SpinLock ); }

/**
 *  읽기/쓰기 잠금 만들기
 *
 *  기능   : 첫 번째 ULONG이 상태다. 음수이면 누가 쓰는 중이고, 양수이면 읽고 있는 수다.
 *  입력   : handle (NDIS_HANDLE) - 어댑터나 드라이버의 핸들
 *  반환   : NDIS_HANDLE - 잠금. 메모리가 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateRWLock()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : AllocateMemory()
 */
static NDIS_HANDLE NTAPI nd_NdisAllocateRWLock( NDIS_HANDLE handle )
{
    LONG* lock = ( LONG* )AllocateMemory( 64 );
    ( void )handle;
    if( lock ) *lock = 0;
    return lock;
}
/**
 *  읽기/쓰기 잠금 없애기
 *
 *  입력   : lock (PVOID) - 읽기/쓰기 잠금
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisFreeRWLock()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : FreeMemory()
 */
static void NTAPI nd_NdisFreeRWLock( PVOID lock ) { if( lock ) FreeMemory( lock ); }
/**
 *  읽기/쓰기 잠금 잡기의 공통 부분
 *
 *  기능   : 상태를 한 번에 비교하고 바꾸는 명령(compare and swap)으로 바꾸므로, 여러 CPU가 동시에 해도 하나만 성공한다.
 *  입력   : lock (volatile LONG*) - 읽기/쓰기 잠금. 음수이면 쓰는 중, 양수이면 읽는 수
 *           write (BOOL) - TRUE이면 쓰기, FALSE이면 읽기
 *           dispatch (BOOL) - 이미 DISPATCH_LEVEL인지
 *  출력   : state (NDIS_LOCK_STATE*) - 놓을 때 쓸 정보
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAcquireRWLockRead() → nd_rw_acquire()
 *  호출하는 곳 : nd_NdisAcquireRWLockRead(), nd_NdisAcquireRWLockWrite(), nd_NdisAcquireReadWriteLock()
 *  호출하는 함수 : dk_raise(), Pause
 */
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
/**
 *  읽기로 잠그기. 여럿이 함께 읽을 수 있다
 *
 *  입력   : lock (PVOID) - 읽기/쓰기 잠금
 *           flags (UCHAR) - 비트 0이면 이미 DISPATCH_LEVEL이다
 *  출력   : state (NDIS_LOCK_STATE*) - 놓을 때 쓸 정보
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAcquireRWLockRead()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_rw_acquire()
 */
// [비트] 비트 0(NDIS_RWL_AT_DISPATCH_LEVEL) : 이미 높은 우선순위라서 바꿀 필요가 없다
static void NTAPI nd_NdisAcquireRWLockRead( PVOID lock, NDIS_LOCK_STATE* state, UCHAR flags ) { nd_rw_acquire( lock, state, FALSE, flags & 1 ); }
/**
 *  쓰기로 잠그기. 혼자만 쓴다
 *
 *  입력   : lock (PVOID) - 읽기/쓰기 잠금
 *           flags (UCHAR) - 비트 0이면 이미 DISPATCH_LEVEL이다
 *  출력   : state (NDIS_LOCK_STATE*) - 놓을 때 쓸 정보
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAcquireRWLockWrite()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_rw_acquire()
 */
static void NTAPI nd_NdisAcquireRWLockWrite( PVOID lock, NDIS_LOCK_STATE* state, UCHAR flags ) { nd_rw_acquire( lock, state, TRUE, flags & 1 ); }
/**
 *  읽기/쓰기 잠금 놓기
 *
 *  입력   : lock (volatile LONG*) - 읽기/쓰기 잠금. 음수이면 쓰는 중, 양수이면 읽는 수
 *           state (NDIS_LOCK_STATE*) - 잡을 때 받은 정보
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisReleaseRWLock()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : nd_NdisReleaseReadWriteLock()
 *  호출하는 함수 : dk_lower()
 */
static void NTAPI nd_NdisReleaseRWLock( volatile LONG* lock, NDIS_LOCK_STATE* state )
{
    NDIS_LOCK_STATE s = *state;
    if( s.LockState == 2 ) __atomic_store_n( lock, 0, __ATOMIC_RELEASE );
    else __sync_fetch_and_sub( lock, 1 );
    if( !s.Flags ) dk_lower( s.OldIrql );
}
/* 예전 방식: LOCK_STATE { USHORT LockState; KIRQL OldIrql; } */
typedef struct { USHORT LockState; KIRQL OldIrql; } NDIS_OLD_LOCK_STATE;
/**
 *  옛 방식의 읽기/쓰기 잠금 준비하기
 *
 *  입력   : lock (volatile LONG*) - 읽기/쓰기 잠금. 음수이면 쓰는 중, 양수이면 읽는 수
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisInitializeReadWriteLock()
 *  등록된 표 : gs_exports
 */
static void NTAPI nd_NdisInitializeReadWriteLock( volatile LONG* lock ) { *lock = 0; }
/**
 *  옛 방식의 읽기/쓰기 잠금 잡기
 *
 *  입력   : lock (PVOID) - 읽기/쓰기 잠금
 *           write (BOOLEAN) - 쓰기로 잠글지
 *  출력   : state (NDIS_OLD_LOCK_STATE*) - 놓을 때 쓸 정보
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAcquireReadWriteLock()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_rw_acquire()
 */
static void NTAPI nd_NdisAcquireReadWriteLock( PVOID lock, BOOLEAN write, NDIS_OLD_LOCK_STATE* state )
{
    NDIS_LOCK_STATE s;
    nd_rw_acquire( lock, &s, write ? TRUE : FALSE, FALSE );
    state->LockState = s.LockState;
    state->OldIrql = s.OldIrql;
}
/**
 *  옛 방식의 읽기/쓰기 잠금 놓기
 *
 *  입력   : lock (volatile LONG*) - 읽기/쓰기 잠금. 음수이면 쓰는 중, 양수이면 읽는 수
 *           state (NDIS_OLD_LOCK_STATE*) - 잡을 때 받은 정보
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisReleaseReadWriteLock()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_NdisReleaseRWLock()
 */
static void NTAPI nd_NdisReleaseReadWriteLock( volatile LONG* lock, NDIS_OLD_LOCK_STATE* state )
{
    NDIS_LOCK_STATE s = { state->OldIrql, ( UCHAR )state->LockState, 0 };
    nd_NdisReleaseRWLock( lock, &s );
}

/**
 *  이벤트 준비하기(꺼진 상태, 켜면 계속 켜져 있다)
 *
 *  입력   : event (KEVENT*) - 이벤트
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisInitializeEvent()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_KeInitializeEvent()
 */
static void NTAPI nd_NdisInitializeEvent( KEVENT* event ) { dk_KeInitializeEvent( event, NotificationEvent, FALSE ); }
/**
 *  이벤트 켜기
 *
 *  입력   : event (KEVENT*) - 이벤트
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisSetEvent()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_KeSetEvent()
 */
static void NTAPI nd_NdisSetEvent( KEVENT* event ) { dk_KeSetEvent( event, 0, FALSE ); }
/**
 *  이벤트가 켜질 때까지 기다리기
 *
 *  입력   : event (KEVENT*) - 이벤트
 *           milliseconds (ULONG) - 기다릴 시간. 0이면 끝없이
 *  반환   : BOOLEAN - 켜졌으면 TRUE, 시간이 다 되면 FALSE
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisWaitEvent()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_KeWaitForSingleObject()
 */
static BOOLEAN NTAPI nd_NdisWaitEvent( KEVENT* event, ULONG milliseconds )
{
    LARGE_INTEGER timeout;
    timeout.QuadPart = -( LONGLONG )milliseconds * 10000;
    return dk_KeWaitForSingleObject( event, 0, 0, FALSE, milliseconds ? &timeout : NULL ) == STATUS_SUCCESS;
}
/**
 *  잠시 쉬기. 밀리초 단위로 올림한다
 *
 *  입력   : microseconds (ULONG) - 마이크로초
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMSleep()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : Sleep()
 */
static void NTAPI nd_NdisMSleep( ULONG microseconds ) { Sleep( ( microseconds + 999 ) / 1000 ); }

typedef struct { KTIMER timer; KDPC dpc; NDIS_TIMER_ROUTINE routine; PVOID context, setContext; } ND_TIMER;
/**
 *  타이머가 울렸을 때 드라이버의 함수 부르기
 *
 *  입력   : dpc (KDPC*) - 지연 처리(DPC) 개체
 *           context (PVOID) - 타이머(ND_TIMER)
 *           a (PVOID) - 커널이 준 값
 *           b (PVOID) - 커널이 준 값
 *  반환   : 없음
 *  콜스택 : 타이머 인터럽트(1ms) → DriverNtos_Tick() → nt_tick() → nt_run_timers() → dk_run_dpcs() → nd_timer_dpc() → 드라이버의 타이머 함수
 *  호출하는 곳 : nd_NdisAllocateTimerObject()(주소를 넘김)
 */
static void NTAPI nd_timer_dpc( KDPC* dpc, PVOID context, PVOID a, PVOID b )
{
    ND_TIMER* t = ( ND_TIMER* )context;
    t->routine( dpc, t->setContext ? t->setContext : t->context, a, b );
}
/**
 *  타이머 만들기
 *
 *  입력   : handle (NDIS_HANDLE) - 어댑터나 드라이버의 핸들
 *           c (const NDIS_TIMER_CHARACTERISTICS*) - 부를 함수와 넘길 값
 *  출력   : object (NDIS_HANDLE*) - 만들어진 타이머
 *  반환   : NDIS_STATUS - 0(NDIS_STATUS_SUCCESS)이면 성공, 아니면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateTimerObject()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : AllocateMemory(), memset(), dk_initialize_timer(), dk_KeInitializeDpc(), nd_timer_dpc()(주소를 넘김)
 */
static NDIS_STATUS NTAPI nd_NdisAllocateTimerObject( NDIS_HANDLE handle, const NDIS_TIMER_CHARACTERISTICS* c, NDIS_HANDLE* object )
{
    ND_TIMER* t = ( ND_TIMER* )AllocateMemory( sizeof( ND_TIMER ) );
    ( void )handle;
    *object = t;
    if( !t ) return NDIS_STATUS_RESOURCES;
    memset( t, 0, sizeof( *t ) );
    dk_initialize_timer( &t->timer, 0 );
    dk_KeInitializeDpc( &t->dpc, nd_timer_dpc, t );
    t->routine = c->TimerFunction;
    t->context = c->FunctionContext;
    return NDIS_STATUS_SUCCESS;
}
/**
 *  타이머 맞추기
 *
 *  입력   : t (ND_TIMER*) - 타이머
 *           due (LARGE_INTEGER) - 울릴 때까지의 시간(100나노초 단위, 음수이면 지금부터)
 *           period (LONG) - 되풀이할 간격(밀리초, 0이면 한 번만)
 *           context (PVOID) - 이번에 넘길 값. NULL이면 만들 때의 값
 *  반환   : BOOLEAN - 이미 맞춰져 있었으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisSetTimerObject()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : nd_NdisSetCoalescableTimerObject()
 *  호출하는 함수 : dk_set_timer()
 */
static BOOLEAN NTAPI nd_NdisSetTimerObject( ND_TIMER* t, LARGE_INTEGER due, LONG period, PVOID context )
{
    t->setContext = context;
    return dk_set_timer( &t->timer, due.QuadPart, period, &t->dpc );
}
/**
 *  조금 늦어도 되는 타이머 맞추기. 보통 타이머와 같게 한다
 *
 *  입력   : t (ND_TIMER*) - 타이머
 *           due (LARGE_INTEGER) - 울릴 때까지의 시간(100나노초 단위, 음수이면 지금부터)
 *           period (LONG) - 되풀이할 간격(밀리초, 0이면 한 번만)
 *           context (PVOID) - 드라이버가 함께 받을 값
 *           tolerance (ULONG) - 늦어도 되는 시간
 *  반환   : BOOLEAN - 이미 맞춰져 있었으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisSetCoalescableTimerObject()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nd_NdisSetTimerObject()
 */
static BOOLEAN NTAPI nd_NdisSetCoalescableTimerObject( ND_TIMER* t, LARGE_INTEGER due, LONG period, PVOID context, ULONG tolerance )
{
    ( void )tolerance;
    return nd_NdisSetTimerObject( t, due, period, context );
}
/**
 *  타이머 멈추기
 *
 *  입력   : t (ND_TIMER*) - 타이머
 *  반환   : BOOLEAN - 맞춰져 있었으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisCancelTimerObject()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_KeCancelTimer()
 */
static BOOLEAN NTAPI nd_NdisCancelTimerObject( ND_TIMER* t ) { return dk_KeCancelTimer( &t->timer ); }
/**
 *  타이머 없애기. 실행 중인 함수가 끝날 때까지 기다린다
 *
 *  입력   : t (ND_TIMER*) - 타이머
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisFreeTimerObject()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_KeCancelTimer(), dk_KeRemoveQueueDpc(), dk_KeFlushQueuedDpcs(), FreeMemory()
 */
static void NTAPI nd_NdisFreeTimerObject( ND_TIMER* t )
{
    if( !t ) return;
    dk_KeCancelTimer( &t->timer );
    dk_KeRemoveQueueDpc( &t->dpc );
    dk_KeFlushQueuedDpcs();
    FreeMemory( t );
}

typedef struct { DK_WORK work; void ( NTAPI *routine )( PVOID context, NDIS_HANDLE item ); PVOID context; } ND_IO_WORK;
/**
 *  작업 태스크에서 드라이버의 함수 실행하기
 *
 *  입력   : work (DK_WORK*) - 커널 태스크가 실행할 일
 *  반환   : 없음
 *  콜스택 : nd_NdisQueueIoWorkItem() → dk_queue_work() → (작업 태스크) nt_worker_task() → nd_run_work() → 드라이버의 함수
 *  호출하는 곳 : nd_NdisAllocateIoWorkItem()(주소를 넘김)
 */
static void nd_run_work( DK_WORK* work )
{
    ND_IO_WORK w = *( ND_IO_WORK* )work;
    w.routine( w.context, work );
}
/**
 *  작업 태스크에 맡길 일 만들기
 *
 *  입력   : handle (NDIS_HANDLE) - 어댑터나 드라이버의 핸들
 *  반환   : NDIS_HANDLE - 일. 메모리가 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateIoWorkItem()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : AllocateMemory(), memset(), nd_run_work()(주소를 넘김)
 */
static NDIS_HANDLE NTAPI nd_NdisAllocateIoWorkItem( NDIS_HANDLE handle )
{
    ND_IO_WORK* w = ( ND_IO_WORK* )AllocateMemory( sizeof( ND_IO_WORK ) );
    ( void )handle;
    if( !w ) return NULL;
    memset( w, 0, sizeof( *w ) );
    w->work.run = nd_run_work;
    return w;
}
/**
 *  일을 작업 태스크에 맡기기
 *
 *  입력   : w (ND_IO_WORK*) - 작업 하나
 *           routine (PVOID) - 실행할 함수
 *           context (PVOID) - 드라이버가 함께 받을 값
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisQueueIoWorkItem()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_queue_work()
 */
static void NTAPI nd_NdisQueueIoWorkItem( ND_IO_WORK* w, PVOID routine, PVOID context )
{
    w->routine = routine;
    w->context = context;
    dk_queue_work( &w->work );
}
/**
 *  일 없애기
 *
 *  입력   : w (ND_IO_WORK*) - 작업 하나
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisFreeIoWorkItem()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : FreeMemory()
 */
static void NTAPI nd_NdisFreeIoWorkItem( ND_IO_WORK* w ) { if( w ) FreeMemory( w ); }

typedef struct _NDIS_WORK_ITEM { PVOID Context; void ( NTAPI *Routine )( struct _NDIS_WORK_ITEM*, PVOID ); PVOID Reserved[ 8 ]; } NDIS_WORK_ITEM;
typedef struct { DK_WORK work; NDIS_WORK_ITEM* item; } ND_OLD_WORK;
/**
 *  옛 방식으로 맡긴 일 실행하기
 *
 *  입력   : work (DK_WORK*) - 커널 태스크가 실행할 일
 *  반환   : 없음
 *  콜스택 : nd_NdisScheduleWorkItem() → dk_queue_work() → (작업 태스크) nt_worker_task() → nd_run_old_work() → 드라이버의 함수
 *  호출하는 곳 : nd_NdisScheduleWorkItem()(주소를 넘김)
 *  호출하는 함수 : FreeMemory()
 */
static void nd_run_old_work( DK_WORK* work )
{
    NDIS_WORK_ITEM* item = ( ( ND_OLD_WORK* )work )->item;
    FreeMemory( work );
    item->Routine( item, item->Context );
}
/**
 *  옛 방식으로 일을 작업 태스크에 맡기기
 *
 *  입력   : item (NDIS_WORK_ITEM*) - 함수와 값이 든 구조체
 *  반환   : NDIS_STATUS - 0(NDIS_STATUS_SUCCESS)이면 성공, 아니면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisScheduleWorkItem()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : AllocateMemory(), memset(), nd_run_old_work()(주소를 넘김), dk_queue_work()
 */
static NDIS_STATUS NTAPI nd_NdisScheduleWorkItem( NDIS_WORK_ITEM* item )
{
    ND_OLD_WORK* w = ( ND_OLD_WORK* )AllocateMemory( sizeof( ND_OLD_WORK ) );
    if( !w ) return NDIS_STATUS_RESOURCES;
    memset( w, 0, sizeof( *w ) );
    w->work.run = nd_run_old_work;
    w->item = item;
    dk_queue_work( &w->work );
    return NDIS_STATUS_SUCCESS;
}

/* ---------------------------------------------------------------------------
 * 그 밖
 * ------------------------------------------------------------------------- */
/**
 *  NDIS의 판 얻기
 *
 *  입력   : 없음
 *  반환   : ULONG - 0x0006003C(6.60)
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisGetVersion()
 *  등록된 표 : gs_exports
 */
static ULONG NTAPI nd_NdisGetVersion( void ) { return ND_VERSION; }
/**
 *  늘 1을 돌려주는 함수(CPU의 수 등)
 *
 *  입력   : 없음
 *  반환   : ULONG - 항상 1
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_one()
 *  등록된 표 : gs_exports
 */
static ULONG NTAPI nd_one( void ) { return 1; }
/**
 *  늘 0을 돌려주는 함수. 할 일이 없는 함수에 쓴다
 *
 *  입력   : 없음
 *  반환   : ULONG - 항상 0
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_zero()
 *  등록된 표 : gs_exports
 */
static ULONG NTAPI nd_zero( void ) { return 0; }
/**
 *  지원하지 않는 함수
 *
 *  입력   : 없음
 *  반환   : NDIS_STATUS - NDIS_STATUS_NOT_SUPPORTED
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_not_supported()
 *  등록된 표 : gs_exports
 */
static NDIS_STATUS NTAPI nd_not_supported( void ) { return NDIS_STATUS_NOT_SUPPORTED; }
/**
 *  CPU끼리 나눠 쓰는 자료의 간격 얻기
 *
 *  입력   : 없음
 *  반환   : ULONG - 64(캐시 한 줄)
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisGetSharedDataAlignment()
 *  등록된 표 : gs_exports
 */
static ULONG NTAPI nd_NdisGetSharedDataAlignment( void ) { return 64; }
/**
 *  지금 시각 얻기(1601년부터 100나노초 단위)
 *
 *  입력   : 없음
 *  출력   : time (ULONGLONG*) - 시간
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisGetCurrentSystemTime()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_system_time()
 */
static void NTAPI nd_NdisGetCurrentSystemTime( ULONGLONG* time ) { *time = dk_system_time(); }
/**
 *  켜진 뒤 지난 시간 얻기(밀리초, 64비트)
 *
 *  입력   : 없음
 *  출력   : time (ULONGLONG*) - 시간
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisGetSystemUpTimeEx()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : GetTickCount()
 */
static void NTAPI nd_NdisGetSystemUpTimeEx( ULONGLONG* time ) { *time = GetTickCount(); }
/**
 *  켜진 뒤 지난 시간 얻기(밀리초, 32비트)
 *
 *  입력   : 없음
 *  출력   : time (ULONG*) - 시간
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisGetSystemUpTime()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : GetTickCount()
 */
static void NTAPI nd_NdisGetSystemUpTime( ULONG* time ) { *time = ( ULONG )GetTickCount(); }
/**
 *  쓸 수 있는 CPU를 비트로 얻기. 하나만 있다고 답한다
 *
 *  입력   : group (USHORT) - CPU 묶음의 번호
 *  반환   : ULONGLONG - 묶음 0이면 1, 아니면 0
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisGroupActiveProcessorMask()
 *  등록된 표 : gs_exports
 */
static ULONGLONG NTAPI nd_NdisGroupActiveProcessorMask( USHORT group ) { return group == 0; }
/**
 *  지금 CPU의 번호 얻기
 *
 *  입력   : 없음
 *  반환   : ULONG - 0
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisCurrentGroupAndProcessor()
 *  등록된 표 : gs_exports
 */
static ULONG NTAPI nd_NdisCurrentGroupAndProcessor( void ) { return 0; }
/**
 *  이름으로 NDIS 함수의 주소 얻기
 *
 *  입력   : name (const UNICODE_STRING*) - 함수의 이름
 *  반환   : PVOID - 주소. 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisGetRoutineAddress()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : DriverNdis_Find()
 */
static PVOID NTAPI nd_NdisGetRoutineAddress( const UNICODE_STRING* name )
{
    char text[ 80 ];
    int n = MIN( name->Length / 2, 79 );
    for( int i = 0 ; i < n ; i++ ) text[ i ] = ( char )name->Buffer[ i ];
    text[ n ] = '\0';
    return DriverNdis_Find( text );
}
/**
 *  수신을 나눠 맡을 CPU의 정보 얻기. 하나만 있다고 알린다
 *
 *  입력   : handle (NDIS_HANDLE) - 어댑터나 드라이버의 핸들
 *           size (SIZE_T*) - 버퍼의 크기. 필요한 크기를 적어 돌려준다
 *  출력   : info (ULONG*) - 정보
 *           size (SIZE_T*) - 버퍼의 크기. 필요한 크기를 적어 돌려준다
 *  반환   : NDIS_STATUS - 0 성공, NDIS_STATUS_BUFFER_TOO_SHORT 버퍼가 작음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisGetRssProcessorInformation()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : memset()
 */
static NDIS_STATUS NTAPI nd_NdisGetRssProcessorInformation( NDIS_HANDLE handle, ULONG* info, SIZE_T* size )
{
    ( void )handle;
    const SIZE_T need = 44 + 12;                // NDIS_RSS_PROCESSOR_INFO(2판) + NDIS_RSS_PROCESSOR 하나
    if( !info || *size < need ) { *size = need; return NDIS_STATUS_BUFFER_TOO_SHORT; }
    memset( info, 0, ( int )need );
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
/**
 *  드라이버가 남기는 오류를 로그에 적기
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *           code (ULONG) - 오류 번호
 *           count (ULONG) - 개수
 *           value (ULONG_PTR) - 첫 번째 값
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisWriteErrorLogEntry()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : DebugLog_Write()
 */
static void NTAPI nd_NdisWriteErrorLogEntry( ND_MINIPORT* mp, ULONG code, ULONG count, ULONG_PTR value )
{
    ( void )mp;
    DebugLog_Write( "NDIS", "driver error log: code=0x%X value=0x%Q", code, count ? ( QWORD )value : 0 );
}
/**
 *  드라이버가 카드의 고장을 알림. 송신과 수신을 멈춘다
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMRemoveMiniport()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : DebugLog_Write()
 */
static void NTAPI nd_NdisMRemoveMiniport( ND_MINIPORT* mp ) { DebugLog_Write( "NDIS", "the driver reports a hardware failure" ); mp->running = FALSE; }
/**
 *  드라이버가 카드의 초기화를 바람. 다음 폴링에서 바로 검사하게 한다
 *
 *  입력   : mp (ND_MINIPORT*) - 네트워크 카드 하나(어댑터)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMResetMiniport()
 *  등록된 표 : gs_exports
 */
static void NTAPI nd_NdisMResetMiniport( ND_MINIPORT* mp ) { mp->hangAt = 0; }

typedef struct { NDIS_HEADER Header; UNICODE_STRING *DeviceName, *SymbolicName; PDRIVER_DISPATCH* MajorFunctions; ULONG ExtensionSize; } NDIS_DEVICE_ATTRIBUTES;
/**
 *  드라이버의 제어 장치 만들기. 앱에서 열 방법은 없다
 *
 *  입력   : d (ND_DRIVER*) - 등록된 드라이버
 *           a (const NDIS_DEVICE_ATTRIBUTES*) - 이름과 처리 함수들
 *  출력   : device (DEVICE_OBJECT**) - 만들어진 장치 개체
 *           handle (NDIS_HANDLE*) - 만들어진 것의 핸들
 *  반환   : NDIS_STATUS - 0(NDIS_STATUS_SUCCESS)이면 성공, 아니면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisRegisterDeviceEx()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_IoCreateDevice()
 */
static NDIS_STATUS NTAPI nd_NdisRegisterDeviceEx( ND_DRIVER* d, const NDIS_DEVICE_ATTRIBUTES* a, DEVICE_OBJECT** device, NDIS_HANDLE* handle )
{
    // 앱이 드라이버의 제어 장치를 열 방법은 없다. 드라이버가 만드는 것만 허용한다
    static DRIVER_OBJECT control;
    ( void )d;
    NTSTATUS status = dk_IoCreateDevice( &control, a->ExtensionSize, a->DeviceName, FILE_DEVICE_NETWORK, 0, FALSE, device );
    *handle = *device;
    return status;
}
/**
 *  제어 장치 없애기
 *
 *  입력   : device (DEVICE_OBJECT*) - 장치 개체
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisDeregisterDeviceEx()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_IoDeleteDevice()
 */
static void NTAPI nd_NdisDeregisterDeviceEx( DEVICE_OBJECT* device ) { dk_IoDeleteDevice( device ); }
/**
 *  제어 장치에 딸린 메모리 얻기
 *
 *  입력   : device (DEVICE_OBJECT*) - 장치 개체
 *  반환   : PVOID - 주소
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisGetDeviceReservedExtension()
 *  등록된 표 : gs_exports
 */
static PVOID NTAPI nd_NdisGetDeviceReservedExtension( DEVICE_OBJECT* device ) { return device->DeviceExtension; }

/**
 *  길이를 재어 문자열 구조체 채우기
 *
 *  입력   : text (const char*) - 글자(NULL 가능)
 *  출력   : s (NDIS_ANSI_STRING*) - 문자열 구조체
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisInitAnsiString()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : strlen()
 */
static void NTAPI nd_NdisInitAnsiString( NDIS_ANSI_STRING* s, const char* text )
{
    s->Buffer = text;
    s->Length = ( USHORT )( text ? strlen( text ) : 0 );
    s->MaximumLength = ( USHORT )( text ? s->Length + 1 : 0 );
}
/**
 *  두 문자열이 같은지 확인. ntoskrnl의 함수를 쓴다
 *
 *  입력   : a (const UNICODE_STRING*) - 첫 번째 문자열
 *           b (const UNICODE_STRING*) - 두 번째 문자열
 *           ignoreCase (BOOLEAN) - 대소문자를 구분하지 않을지
 *  반환   : BOOLEAN - 같으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisEqualUnicodeString()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : DriverNtos_Find()
 */
static BOOLEAN NTAPI nd_NdisEqualUnicodeString( const UNICODE_STRING* a, const UNICODE_STRING* b, BOOLEAN ignoreCase )
{
    BOOLEAN ( NTAPI *equal )( const UNICODE_STRING*, const UNICODE_STRING*, BOOLEAN ) = DriverNtos_Find( "RtlEqualUnicodeString" );
    return equal( a, b, ignoreCase );
}
/**
 *  여러 CPU가 함께 쓰는 값에 더하기
 *
 *  입력   : value (ULONG*) - 값
 *           increment (ULONG) - 더할 값
 *           lock (PVOID) - 쓰지 않는 잠금
 *  출력   : value (ULONG*) - 값
 *  반환   : ULONG - 더하기 전의 값
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisInterlockedAddUlong()
 *  등록된 표 : gs_exports
 */
static ULONG NTAPI nd_NdisInterlockedAddUlong( ULONG* value, ULONG increment, PVOID lock ) { ( void )lock; return __sync_fetch_and_add( value, increment ); }
/**
 *  여러 CPU가 함께 쓰는 값을 1 늘리기
 *
 *  입력   : value (LONG*) - 값
 *  출력   : value (LONG*) - 값
 *  반환   : LONG - 늘린 뒤의 값
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisInterlockedIncrement()
 *  등록된 표 : gs_exports
 */
static LONG NTAPI nd_NdisInterlockedIncrement( LONG* value ) { return __sync_add_and_fetch( value, 1 ); }
/**
 *  여러 CPU가 함께 쓰는 값을 1 줄이기
 *
 *  입력   : value (LONG*) - 값
 *  출력   : value (LONG*) - 값
 *  반환   : LONG - 줄인 뒤의 값
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisInterlockedDecrement()
 *  등록된 표 : gs_exports
 */
static LONG NTAPI nd_NdisInterlockedDecrement( LONG* value ) { return __sync_sub_and_fetch( value, 1 ); }

typedef struct { NDIS_HEADER Header; } NDIS_GENERIC_OBJECT;
/**
 *  핸들로만 쓰는 빈 개체 만들기
 *
 *  입력   : driver (DRIVER_OBJECT*) - 드라이버 개체
 *           tag (ULONG) - 메모리의 주인을 나타내는 4글자
 *           size (USHORT) - 더 바라는 크기
 *  반환   : PVOID - 개체. 메모리가 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateGenericObject()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_ExAllocatePoolWithTag(), memset()
 */
static PVOID NTAPI nd_NdisAllocateGenericObject( DRIVER_OBJECT* driver, ULONG tag, USHORT size )
{
    ( void )driver;
    NDIS_GENERIC_OBJECT* o = ( NDIS_GENERIC_OBJECT* )dk_ExAllocatePoolWithTag( 0, size + 128, tag );
    if( !o ) return NULL;
    memset( o, 0, size + 128 );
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

/**
 *  드라이버가 바라는 ndis.sys 함수의 주소 찾기
 *
 *  입력   : name (const char*) - 함수의 이름
 *  반환   : void* - 주소. 없으면 NULL
 *  콜스택 : 드라이버(.sys) 올리기 → 임포트 잇기(DriverKernel.c) → DriverNdis_Find()
 *  호출하는 곳 : nd_NdisGetRoutineAddress(), dk_find_export()
 *  호출하는 함수 : strcmp(), DriverNtos_Find()
 */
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
