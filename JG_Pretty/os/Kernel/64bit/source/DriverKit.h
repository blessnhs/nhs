/**
 *  file    DriverKit.h
 *  brief   드라이버 파일(.sys)과 커널이 함께 쓰는 정의
 *
 *  구조체의 배치는 64비트 Windows의 WDM과 같다. 드라이버(clang, Windows 대상)와
 *  커널(gcc)이 이 파일 하나를 함께 포함하므로 양쪽의 배치가 어긋나지 않는다.
 *  드라이버가 가져오는 함수는 ntoskrnl.exe / hal.dll (Windows와 같은 이름)과
 *  jgos.sys (JG OS 네트워크 스택과 USB 스택)에 있다.
 */
/**
 *  파일 : DriverKit.h
 *
 *  전체 기능 : 드라이버(.sys)를 만들 때 쓰는 헤더: Windows의 드라이버 자료형과 함수 선언 가운데 JG OS가 제공하는 것
 *    커널(DriverKernel.c 등)과 WinApps/Drivers의 드라이버 소스가 같은 파일을 쓰므로 구조체의 모양이 어긋나지 않는다
 *    JgNet…은 유선 랜, JgWlan…은 무선랜, JgUsb…는 USB 장치를 위한 JG OS만의 함수다
 */

#ifndef __DRIVERKIT_H__
#define __DRIVERKIT_H__

#ifdef _WIN32
#define NTAPI
#define DK_IMPORT       __declspec(dllimport)
#ifndef NULL
#define NULL            ((void*)0)
#endif
#ifndef TRUE
#define TRUE            1
#define FALSE           0
#endif
#else
#define NTAPI           __attribute__((ms_abi))
#endif

typedef void*               PVOID;
typedef char                CHAR;
typedef unsigned char       UCHAR, BOOLEAN, KIRQL;
typedef short               CSHORT;
typedef unsigned short      USHORT, WCHAR;
typedef int                 LONG, NTSTATUS;
typedef unsigned int        ULONG;
typedef long long           LONGLONG;
typedef unsigned long long  ULONGLONG, ULONG_PTR, SIZE_T, KAFFINITY, KSPIN_LOCK;
typedef PVOID               HANDLE;

typedef union { struct { ULONG LowPart; LONG HighPart; } u; LONGLONG QuadPart; } LARGE_INTEGER, PHYSICAL_ADDRESS;
typedef struct { USHORT Length, MaximumLength; WCHAR* Buffer; } UNICODE_STRING;
typedef struct _LIST_ENTRY { struct _LIST_ENTRY *Flink, *Blink; } LIST_ENTRY;

#define NT_SUCCESS(s)                       ((NTSTATUS)(s) >= 0)
#define STATUS_SUCCESS                      ((NTSTATUS)0x00000000)
#define STATUS_TIMEOUT                      ((NTSTATUS)0x00000102)
#define STATUS_PENDING                      ((NTSTATUS)0x00000103)
#define STATUS_UNSUCCESSFUL                 ((NTSTATUS)0xC0000001)
#define STATUS_INVALID_PARAMETER            ((NTSTATUS)0xC000000D)
#define STATUS_NO_SUCH_DEVICE               ((NTSTATUS)0xC000000E)
#define STATUS_INVALID_DEVICE_REQUEST       ((NTSTATUS)0xC0000010)
#define STATUS_MORE_PROCESSING_REQUIRED     ((NTSTATUS)0xC0000016)
#define STATUS_BUFFER_TOO_SMALL             ((NTSTATUS)0xC0000023)
#define STATUS_INVALID_IMAGE_FORMAT         ((NTSTATUS)0xC000007B)
#define STATUS_INSUFFICIENT_RESOURCES       ((NTSTATUS)0xC000009A)
#define STATUS_DEVICE_NOT_CONNECTED         ((NTSTATUS)0xC000009D)
#define STATUS_IO_TIMEOUT                   ((NTSTATUS)0xC00000B5)
#define STATUS_NOT_SUPPORTED                ((NTSTATUS)0xC00000BB)
#define STATUS_IO_DEVICE_ERROR              ((NTSTATUS)0xC0000185)
#define STATUS_DEVICE_CONFIGURATION_ERROR   ((NTSTATUS)0xC0000182)
#define STATUS_ENTRYPOINT_NOT_FOUND         ((NTSTATUS)0xC0000139)

#define DevicePropertyBusNumber             14
#define DevicePropertyAddress               16  /* PCI: 장치 번호 << 16 | 기능 번호 */
#define PCIConfiguration                    4   /* slot: 장치 번호 | 기능 번호 << 5 */

#define PASSIVE_LEVEL                       0
#define DISPATCH_LEVEL                      2

/* ---------------------------------------------------------------------------
 * 동기화
 * ------------------------------------------------------------------------- */
typedef struct
{
    UCHAR       Type, Absolute, Size, Inserted;
    LONG        SignalState;
    LIST_ENTRY  WaitListHead;
} DISPATCHER_HEADER;

typedef struct { DISPATCHER_HEADER Header; } KEVENT;
typedef enum { NotificationEvent, SynchronizationEvent } EVENT_TYPE;

struct _KDPC;
typedef void (NTAPI *PKDEFERRED_ROUTINE)(struct _KDPC* dpc, PVOID context, PVOID arg1, PVOID arg2);
typedef struct _KDPC
{
    UCHAR               Type, Importance;
    USHORT              Number;
    struct _KDPC*       Next;
    KAFFINITY           ProcessorHistory;
    PKDEFERRED_ROUTINE  DeferredRoutine;
    PVOID               DeferredContext;
    PVOID               SystemArgument1, SystemArgument2;
    PVOID               DpcData;                /* 대기열에 있으면 NULL이 아니다 */
} KDPC;

typedef void (NTAPI *PKSTART_ROUTINE)(PVOID context);
typedef BOOLEAN (NTAPI *PKSERVICE_ROUTINE)(PVOID interrupt, PVOID context);

/* ---------------------------------------------------------------------------
 * 장치, 드라이버, IRP
 * ------------------------------------------------------------------------- */
#define IRP_MJ_CREATE                       0x00
#define IRP_MJ_CLOSE                        0x02
#define IRP_MJ_DEVICE_CONTROL               0x0E
#define IRP_MJ_INTERNAL_DEVICE_CONTROL      0x0F
#define IRP_MJ_POWER                        0x16
#define IRP_MJ_SYSTEM_CONTROL               0x17
#define IRP_MJ_PNP                          0x1B
#define IRP_MJ_MAXIMUM_FUNCTION             0x1B

#define IRP_MN_START_DEVICE                 0x00
#define IRP_MN_QUERY_REMOVE_DEVICE          0x01
#define IRP_MN_REMOVE_DEVICE                0x02
#define IRP_MN_CANCEL_REMOVE_DEVICE         0x03
#define IRP_MN_STOP_DEVICE                  0x04
#define IRP_MN_QUERY_STOP_DEVICE            0x05
#define IRP_MN_CANCEL_STOP_DEVICE           0x06
#define IRP_MN_QUERY_INTERFACE              0x08
#define IRP_MN_QUERY_CAPABILITIES           0x09
#define IRP_MN_READ_CONFIG                  0x0F
#define IRP_MN_WRITE_CONFIG                 0x10
#define IRP_MN_SURPRISE_REMOVAL             0x17

#define SL_PENDING_RETURNED                 0x01
#define SL_INVOKE_ON_CANCEL                 0x20
#define SL_INVOKE_ON_SUCCESS                0x40
#define SL_INVOKE_ON_ERROR                  0x80

#define FILE_DEVICE_UNKNOWN                 0x22
#define FILE_DEVICE_NETWORK                 0x12
#define DO_BUFFERED_IO                      0x04
#define DO_DIRECT_IO                        0x10
#define DO_DEVICE_INITIALIZING              0x80

struct _DEVICE_OBJECT;
struct _DRIVER_OBJECT;
struct _IRP;

typedef NTSTATUS (NTAPI *PDRIVER_INITIALIZE)(struct _DRIVER_OBJECT*, UNICODE_STRING* registryPath);
typedef NTSTATUS (NTAPI *PDRIVER_ADD_DEVICE)(struct _DRIVER_OBJECT*, struct _DEVICE_OBJECT* pdo);
typedef NTSTATUS (NTAPI *PDRIVER_DISPATCH)(struct _DEVICE_OBJECT*, struct _IRP*);
typedef void     (NTAPI *PDRIVER_UNLOAD)(struct _DRIVER_OBJECT*);
typedef NTSTATUS (NTAPI *PIO_COMPLETION_ROUTINE)(struct _DEVICE_OBJECT*, struct _IRP*, PVOID context);

typedef struct
{
    struct _DRIVER_OBJECT*  DriverObject;
    PDRIVER_ADD_DEVICE      AddDevice;
    ULONG                   Count;
    UNICODE_STRING          ServiceKeyName;
} DRIVER_EXTENSION;

typedef struct _DRIVER_OBJECT
{
    CSHORT                  Type, Size;
    struct _DEVICE_OBJECT*  DeviceObject;
    ULONG                   Flags;
    PVOID                   DriverStart;
    ULONG                   DriverSize;
    PVOID                   DriverSection;
    DRIVER_EXTENSION*       DriverExtension;
    UNICODE_STRING          DriverName;
    UNICODE_STRING*         HardwareDatabase;
    PVOID                   FastIoDispatch;
    PDRIVER_INITIALIZE      DriverInit;
    PVOID                   DriverStartIo;
    PDRIVER_UNLOAD          DriverUnload;
    PDRIVER_DISPATCH        MajorFunction[ IRP_MJ_MAXIMUM_FUNCTION + 1 ];
} DRIVER_OBJECT;

typedef struct _DEVICE_OBJECT
{
    CSHORT                  Type;
    USHORT                  Size;
    LONG                    ReferenceCount;
    DRIVER_OBJECT*          DriverObject;
    struct _DEVICE_OBJECT*  NextDevice;
    struct _DEVICE_OBJECT*  AttachedDevice;
    struct _IRP*            CurrentIrp;
    PVOID                   Timer;
    ULONG                   Flags;
    ULONG                   Characteristics;
    PVOID                   Vpb;
    PVOID                   DeviceExtension;
    ULONG                   DeviceType;
    CHAR                    StackSize;
    ULONGLONG               Queue[ 9 ];
    ULONG                   AlignmentRequirement;
    ULONGLONG               DeviceQueue[ 5 ];
    KDPC                    Dpc;
    ULONG                   ActiveThreadCount;
    PVOID                   SecurityDescriptor;
    KEVENT                  DeviceLock;
    USHORT                  SectorSize, Spare1;
    PVOID                   DeviceObjectExtension;
    PVOID                   Reserved;
} __attribute__(( aligned( 16 ) )) DEVICE_OBJECT;

/* PCI 장치의 자원. IRP_MN_START_DEVICE와 함께 전달한다 */
#define CmResourceTypePort                  1
#define CmResourceTypeInterrupt             2
#define CmResourceTypeMemory                3
#define CM_RESOURCE_PORT_IO                 1

#pragma pack( push, 4 )
typedef struct
{
    UCHAR   Type, ShareDisposition;
    USHORT  Flags;
    union
    {
        struct { PHYSICAL_ADDRESS Start; ULONG Length; } Port, Memory;
        struct { ULONG Level, Vector; KAFFINITY Affinity; } Interrupt;
    } u;
} CM_PARTIAL_RESOURCE_DESCRIPTOR;

typedef struct
{
    ULONG   Count;                              /* 항상 1 */
    ULONG   InterfaceType, BusNumber;
    USHORT  Version, Revision;
    ULONG   PartialCount;
    CM_PARTIAL_RESOURCE_DESCRIPTOR Partial[ 8 ];
} CM_RESOURCE_LIST;
#pragma pack( pop )

typedef struct
{
    UCHAR   MajorFunction, MinorFunction, Flags, Control;
    union
    {
        struct { CM_RESOURCE_LIST *AllocatedResources, *AllocatedResourcesTranslated; } StartDevice;
        struct { ULONG WhichSpace; PVOID Buffer; ULONGLONG Offset; ULONGLONG Length; } ReadWriteConfig;
        struct { ULONGLONG OutputBufferLength, InputBufferLength, IoControlCode; PVOID Type3InputBuffer; } DeviceIoControl;
        struct { PVOID Argument1, Argument2, Argument3, Argument4; } Others;
    } Parameters;
    DEVICE_OBJECT*          DeviceObject;
    PVOID                   FileObject;
    PIO_COMPLETION_ROUTINE  CompletionRoutine;
    PVOID                   Context;
} IO_STACK_LOCATION;

typedef struct { union { NTSTATUS Status; PVOID Pointer; } u; ULONG_PTR Information; } IO_STATUS_BLOCK;

typedef struct _IRP
{
    CSHORT              Type;
    USHORT              Size;
    PVOID               MdlAddress;
    ULONG               Flags;
    PVOID               SystemBuffer;
    LIST_ENTRY          ThreadListEntry;
    IO_STATUS_BLOCK     IoStatus;
    CHAR                RequestorMode;
    BOOLEAN             PendingReturned;
    CHAR                StackCount;
    CHAR                CurrentLocation;
    BOOLEAN             Cancel;
    KIRQL               CancelIrql;
    CHAR                ApcEnvironment;
    UCHAR               AllocationFlags;
    IO_STATUS_BLOCK*    UserIosb;
    KEVENT*             UserEvent;
    ULONGLONG           Overlay[ 2 ];
    PVOID               CancelRoutine;
    PVOID               UserBuffer;
    PVOID               DriverContext[ 4 ];
    PVOID               Thread;
    PVOID               AuxiliaryBuffer;
    LIST_ENTRY          ListEntry;
    IO_STACK_LOCATION*  CurrentStackLocation;
    PVOID               OriginalFileObject;
    PVOID               TailReserved;
} IRP;

#define DK_CHECK( name, cond )              typedef char dk_check_##name[ ( cond ) ? 1 : -1 ]
#define DK_OFFSET( type, field )            __builtin_offsetof( type, field )
DK_CHECK( kdpc,      sizeof( KDPC ) == 0x40 );
DK_CHECK( driver,    sizeof( DRIVER_OBJECT ) == 0x150 && DK_OFFSET( DRIVER_OBJECT, MajorFunction ) == 0x70 );
DK_CHECK( device,    sizeof( DEVICE_OBJECT ) == 0x150 && DK_OFFSET( DEVICE_OBJECT, DeviceExtension ) == 0x40 );
DK_CHECK( device2,   DK_OFFSET( DEVICE_OBJECT, StackSize ) == 0x4C && DK_OFFSET( DEVICE_OBJECT, DeviceLock ) == 0x118 );
DK_CHECK( irp,       sizeof( IRP ) == 0xD0 && DK_OFFSET( IRP, IoStatus ) == 0x30 && DK_OFFSET( IRP, CurrentLocation ) == 0x43 );
DK_CHECK( irp2,      DK_OFFSET( IRP, UserEvent ) == 0x50 && DK_OFFSET( IRP, CurrentStackLocation ) == 0xB8 );
DK_CHECK( stack,     sizeof( IO_STACK_LOCATION ) == 0x48 && DK_OFFSET( IO_STACK_LOCATION, DeviceObject ) == 0x28 );
DK_CHECK( resource,  sizeof( CM_PARTIAL_RESOURCE_DESCRIPTOR ) == 20 && DK_OFFSET( CM_RESOURCE_LIST, Partial ) == 20 );

#define DK_FIRST_STACK( irp )               ( ( IO_STACK_LOCATION* )( ( irp ) + 1 ) )
#define IoGetCurrentIrpStackLocation( irp ) ( ( irp )->CurrentStackLocation )
#define IoGetNextIrpStackLocation( irp )    ( ( irp )->CurrentStackLocation - 1 )
#define IoSkipCurrentIrpStackLocation( irp ) do { ( irp )->CurrentLocation++; ( irp )->CurrentStackLocation++; } while( 0 )
// [비트] "나중에 끝낸다"는 표시를 켠다
#define IoMarkIrpPending( irp )             ( IoGetCurrentIrpStackLocation( irp )->Control |= SL_PENDING_RETURNED )
#define IoCopyCurrentIrpStackLocationToNext( irp ) \
    do { \
        IO_STACK_LOCATION* next_ = IoGetNextIrpStackLocation( irp ); \
        *next_ = *IoGetCurrentIrpStackLocation( irp ); \
        next_->Control = 0; \
        next_->CompletionRoutine = NULL; \
    } while( 0 )
// [비트] 성공했을 때와 실패했을 때 부를지를 비트로 고른다
#define IoSetCompletionRoutine( irp, routine, context, success, error, cancel ) \
    do { \
        IO_STACK_LOCATION* next_ = IoGetNextIrpStackLocation( irp ); \
        next_->CompletionRoutine = ( routine ); \
        next_->Context = ( context ); \
        next_->Control = ( UCHAR )( ( ( success ) ? SL_INVOKE_ON_SUCCESS : 0 ) | ( ( error ) ? SL_INVOKE_ON_ERROR : 0 ) | \
                                    ( ( cancel ) ? SL_INVOKE_ON_CANCEL : 0 ) ); \
    } while( 0 )

/* ---------------------------------------------------------------------------
 * jgos.sys: JG OS 네트워크 스택과 USB 스택
 * ------------------------------------------------------------------------- */
/* 이더넷 프레임 하나를 보낸다. 인터럽트가 꺼진 상태로 부르므로 기다리면 안 된다.
 * 받아들였으면 TRUE, 버퍼가 없으면 FALSE (TCP가 나중에 다시 보낸다) */
typedef BOOLEAN (NTAPI *PJG_NET_SEND)(PVOID context, const void* frame, ULONG length);

typedef struct
{
    USHORT  VendorId, ProductId, DeviceRelease;
    UCHAR   Speed;                              /* 1=Full, 2=Low, 3=High, 4=Super */
    UCHAR   DeviceClass, DeviceSubClass, DeviceProtocol;
    UCHAR   InterfaceCount, EndpointCount;
} JG_USB_DEVICE;

typedef struct
{
    UCHAR   Address;                            /* 비트 7: IN */
    UCHAR   Type;                               /* 0=Control, 1=Isochronous, 2=Bulk, 3=Interrupt */
    USHORT  MaxPacketSize;
    UCHAR   Interface, AlternateSetting;
    UCHAR   InterfaceClass, InterfaceSubClass, InterfaceProtocol;
} JG_USB_ENDPOINT;

/* 무선랜 어댑터. 드라이버는 802.11 프레임을 그대로 주고받고, 공유기 접속(인증, 연결, WPA2)은 wifimgr.exe가 한다.
 * 값은 WinApps/jgwlan.h와 같아야 한다 */
#define JG_WLAN_START                       1   /* 전원을 켜고 받을 준비를 한다. 이미 켜져 있으면 성공이다 */
#define JG_WLAN_STOP                        2
#define JG_WLAN_SCAN_BEGIN                  3
#define JG_WLAN_SCAN_END                    4
#define JG_WLAN_SET_CHANNEL                 5   /* Channel */
#define JG_WLAN_JOIN                        6   /* Bssid, BeaconInterval: 이 공유기와 인증을 시작한다 */
#define JG_WLAN_ASSOCIATED                  7   /* Aid, Capability, HtSupported...: 연결되었다 */
#define JG_WLAN_LEAVE                       8

typedef struct
{
    ULONG   Code;
    UCHAR   Channel;
    UCHAR   Bssid[ 6 ];
    UCHAR   HtSupported;                        /* 802.11n으로 연결했다 */
    USHORT  BeaconInterval, Aid, Capability;
    USHORT  HtCapability;                       /* 공유기의 HT 능력 */
    UCHAR   HtMcs[ 4 ];                         /* 공유기가 받는 MCS 0~31 */
    UCHAR   DtimPeriod, Reserved[ 3 ];
} JG_WLAN_REQUEST;

typedef struct
{
    ULONG       Size;                           /* sizeof( JG_WLAN_ADAPTER ) */
    UCHAR       Mac[ 6 ];
    UCHAR       Bands;                          /* 1: 2.4GHz, 2: 5GHz */
    UCHAR       Streams;
    const char* Name;                           /* 칩 이름 */
    PVOID       Context;
    /* 스레드에서 부른다. 끝날 때까지 기다려도 된다 */
    NTSTATUS    ( NTAPI *Control )( PVOID context, const JG_WLAN_REQUEST* request );
    /* 802.11 프레임(FCS 제외) 하나를 보낸다. 버퍼가 없으면 FALSE */
    BOOLEAN     ( NTAPI *Send )( PVOID context, const void* frame, ULONG length );
} JG_WLAN_ADAPTER;

#ifdef _WIN32
/* ntoskrnl.exe / hal.dll */
DK_IMPORT PVOID     ExAllocatePoolWithTag(ULONG type, SIZE_T size, ULONG tag);
DK_IMPORT void      ExFreePoolWithTag(PVOID p, ULONG tag);
DK_IMPORT PVOID     MmMapIoSpace(PHYSICAL_ADDRESS address, SIZE_T size, ULONG cacheType);
DK_IMPORT void      MmUnmapIoSpace(PVOID address, SIZE_T size);
DK_IMPORT PVOID     MmAllocateContiguousMemory(SIZE_T size, PHYSICAL_ADDRESS highest);
DK_IMPORT void      MmFreeContiguousMemory(PVOID address);
DK_IMPORT PHYSICAL_ADDRESS MmGetPhysicalAddress(PVOID address);
DK_IMPORT ULONG     DbgPrint(const char* format, ...);
DK_IMPORT NTSTATUS  IoCreateDevice(DRIVER_OBJECT* driver, ULONG extensionSize, UNICODE_STRING* name, ULONG type,
                                   ULONG characteristics, BOOLEAN exclusive, DEVICE_OBJECT** device);
DK_IMPORT void      IoDeleteDevice(DEVICE_OBJECT* device);
DK_IMPORT DEVICE_OBJECT* IoAttachDeviceToDeviceStack(DEVICE_OBJECT* source, DEVICE_OBJECT* target);
DK_IMPORT void      IoDetachDevice(DEVICE_OBJECT* target);
DK_IMPORT NTSTATUS  IofCallDriver(DEVICE_OBJECT* device, IRP* irp);
DK_IMPORT void      IofCompleteRequest(IRP* irp, CHAR boost);
DK_IMPORT NTSTATUS  IoConnectInterrupt(PVOID* interrupt, PKSERVICE_ROUTINE routine, PVOID context, KSPIN_LOCK* lock,
                                       ULONG vector, KIRQL irql, KIRQL syncIrql, ULONG mode, BOOLEAN share,
                                       KAFFINITY affinity, BOOLEAN saveFloat);
DK_IMPORT void      IoDisconnectInterrupt(PVOID interrupt);
DK_IMPORT void      KeInitializeDpc(KDPC* dpc, PKDEFERRED_ROUTINE routine, PVOID context);
DK_IMPORT BOOLEAN   KeInsertQueueDpc(KDPC* dpc, PVOID arg1, PVOID arg2);
DK_IMPORT void      KeFlushQueuedDpcs(void);
DK_IMPORT KIRQL     KeAcquireSpinLockRaiseToDpc(KSPIN_LOCK* lock);
DK_IMPORT void      KeReleaseSpinLock(KSPIN_LOCK* lock, KIRQL irql);
DK_IMPORT void      KeInitializeEvent(KEVENT* event, EVENT_TYPE type, BOOLEAN state);
DK_IMPORT LONG      KeSetEvent(KEVENT* event, LONG increment, BOOLEAN wait);
DK_IMPORT void      KeClearEvent(KEVENT* event);
DK_IMPORT NTSTATUS  KeWaitForSingleObject(PVOID object, ULONG reason, CHAR mode, BOOLEAN alertable, LARGE_INTEGER* timeout);
DK_IMPORT NTSTATUS  KeDelayExecutionThread(CHAR mode, BOOLEAN alertable, LARGE_INTEGER* interval);
DK_IMPORT void      KeStallExecutionProcessor(ULONG microseconds);
DK_IMPORT LARGE_INTEGER KeQueryPerformanceCounter(LARGE_INTEGER* frequency);
DK_IMPORT NTSTATUS  IoGetDeviceProperty(DEVICE_OBJECT* pdo, ULONG property, ULONG length, PVOID buffer, ULONG* resultLength);
DK_IMPORT ULONG     HalGetBusDataByOffset(ULONG type, ULONG bus, ULONG slot, PVOID buffer, ULONG offset, ULONG length);
DK_IMPORT ULONG     HalSetBusDataByOffset(ULONG type, ULONG bus, ULONG slot, PVOID buffer, ULONG offset, ULONG length);
DK_IMPORT NTSTATUS  PsCreateSystemThread(HANDLE* thread, ULONG access, PVOID attributes, HANDLE process, PVOID clientId,
                                         PKSTART_ROUTINE routine, PVOID context);
DK_IMPORT NTSTATUS  PsTerminateSystemThread(NTSTATUS status);
DK_IMPORT NTSTATUS  ObReferenceObjectByHandle(HANDLE handle, ULONG access, PVOID type, CHAR mode, PVOID* object, PVOID info);
DK_IMPORT LONGLONG  ObfDereferenceObject(PVOID object);
DK_IMPORT NTSTATUS  ZwClose(HANDLE handle);
DK_IMPORT void*     memcpy(void* d, const void* s, SIZE_T n);
DK_IMPORT void*     memset(void* d, int v, SIZE_T n);

#define NonPagedPool                        0
#define NonPagedPoolNx                      512
#define MmNonCached                         0
#define LevelSensitive                      0
#define KernelMode                          0
#define Executive                           0
#define IoCallDriver                        IofCallDriver
#define IoCompleteRequest                   IofCompleteRequest
#define ObDereferenceObject                 ObfDereferenceObject

/**
 *  포트에서 1바이트 읽기
 *
 *  입력   : p (USHORT) - 포트 번호
 *  반환   : UCHAR - 값
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
static __inline__ UCHAR  READ_PORT_UCHAR( USHORT p )             { UCHAR v;  __asm__ volatile( "inb %1, %0" : "=a"( v ) : "Nd"( p ) ); return v; }
/**
 *  포트에서 2바이트 읽기
 *
 *  입력   : p (USHORT) - 포트 번호
 *  반환   : USHORT - 값
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
static __inline__ USHORT READ_PORT_USHORT( USHORT p )            { USHORT v; __asm__ volatile( "inw %1, %0" : "=a"( v ) : "Nd"( p ) ); return v; }
/**
 *  포트에서 4바이트 읽기
 *
 *  입력   : p (USHORT) - 포트 번호
 *  반환   : ULONG - 값
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
static __inline__ ULONG  READ_PORT_ULONG( USHORT p )             { ULONG v;  __asm__ volatile( "inl %1, %0" : "=a"( v ) : "Nd"( p ) ); return v; }
/**
 *  포트에 1바이트 쓰기
 *
 *  입력   : p (USHORT) - 포트 번호
 *           v (UCHAR) - 값
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
static __inline__ void   WRITE_PORT_UCHAR( USHORT p, UCHAR v )   { __asm__ volatile( "outb %0, %1" : : "a"( v ), "Nd"( p ) ); }
/**
 *  포트에 2바이트 쓰기
 *
 *  입력   : p (USHORT) - 포트 번호
 *           v (USHORT) - 값
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
static __inline__ void   WRITE_PORT_USHORT( USHORT p, USHORT v ) { __asm__ volatile( "outw %0, %1" : : "a"( v ), "Nd"( p ) ); }
/**
 *  포트에 4바이트 쓰기
 *
 *  입력   : p (USHORT) - 포트 번호
 *           v (ULONG) - 값
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
static __inline__ void   WRITE_PORT_ULONG( USHORT p, ULONG v )   { __asm__ volatile( "outl %0, %1" : : "a"( v ), "Nd"( p ) ); }
#define KeMemoryBarrier()                   __asm__ volatile( "mfence" : : : "memory" )

/* jgos.sys */
DK_IMPORT PVOID     JgNetRegisterAdapter(const UCHAR mac[ 6 ], PJG_NET_SEND send, PVOID context, BOOLEAN linkUp);
DK_IMPORT void      JgNetUnregisterAdapter(PVOID adapter);
DK_IMPORT void      JgNetIndicateReceive(PVOID adapter, const void* frame, ULONG length);
DK_IMPORT void      JgNetSetLink(PVOID adapter, BOOLEAN up);
DK_IMPORT PVOID     JgWlanRegisterAdapter(const JG_WLAN_ADAPTER* adapter);
DK_IMPORT void      JgWlanUnregisterAdapter(PVOID adapter);
/* FCS를 뺀 802.11 프레임을 받았다. rssi는 dBm이다. DPC에서 불러도 된다 */
DK_IMPORT void      JgWlanIndicateReceive(PVOID adapter, const void* frame, ULONG length, LONG rssi);
DK_IMPORT NTSTATUS  JgUsbGetDevice(DEVICE_OBJECT* pdo, JG_USB_DEVICE* info);
DK_IMPORT NTSTATUS  JgUsbGetEndpoint(DEVICE_OBJECT* pdo, ULONG index, JG_USB_ENDPOINT* endpoint);
DK_IMPORT NTSTATUS  JgUsbControl(DEVICE_OBJECT* pdo, UCHAR requestType, UCHAR request, USHORT value, USHORT index,
                                 PVOID buffer, USHORT length);
DK_IMPORT NTSTATUS  JgUsbBulk(DEVICE_OBJECT* pdo, UCHAR endpoint, PVOID buffer, ULONG length, ULONG timeoutMs, ULONG* transferred);
#endif /* _WIN32 */

#endif /*__DRIVERKIT_H__*/
