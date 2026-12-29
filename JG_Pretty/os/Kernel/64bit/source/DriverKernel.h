/**
 *  file    DriverKernel.h
 *  brief   드라이버가 부르는 커널 함수의 구현끼리 함께 쓰는 정의
 *
 *  DriverKernel.c : .sys 적재, 메모리, DPC, 스핀락, 인터럽트, 스레드, 장치 객체, IRP, jgos.sys
 *  DriverNtos.c   : 그 밖의 ntoskrnl.exe / hal.dll 함수 (MDL, 타이머, 작업 항목, 문자열, 레지스트리...)
 *  DriverNdis.c   : ndis.sys (NDIS 6 미니포트)
 */
/**
 *  파일 : DriverKernel.h
 *
 *  전체 기능 : 드라이버가 부르는 커널 함수의 구현 파일 세 개(DriverKernel.c, DriverNtos.c, DriverNdis.c)가 함께 쓰는 정의
 */

#ifndef __DRIVERKERNEL_H__
#define __DRIVERKERNEL_H__

#include "DriverManager.h"
#include "Synchronization.h"
#include "Task.h"

#define DK_MAX_IMAGES       16          // 함께 적재할 수 있는 드라이버 파일의 수
#define DK_TYPE_MUTEX       2           // DISPATCHER_HEADER.Type
#define DK_TYPE_SEMAPHORE   5
#define DK_TYPE_THREAD      6
#define DK_TYPE_TIMER       8
#define DK_TYPE_SYNCTIMER   9
typedef struct { DISPATCHER_HEADER Header; LIST_ENTRY MutantListEntry; ULONGLONG OwnerThread; UCHAR Abandoned, ApcDisable; } KMUTANT;

typedef struct { const char* name; void* function; } DK_EXPORT_ENTRY;
#define DK_EXPORT( name )       { #name, ( void* )dk_##name }

/* 드라이버 코드로 들어가기 전의 상태. 드라이버는 GS에 KPCR이 있다고 보고 gs:[0x188]을 읽고, CR8을 IRQL로 읽는다 */
typedef struct
{
    TCB*  task;                         // 태스크 문맥에서 들어왔으면 그 태스크
    BOOL  changed;                      // 이미 드라이버의 GS이면 FALSE
    QWORD gs, taskGs, irql;
} DK_CONTEXT;

void     dk_enter( DK_CONTEXT* c );
void     dk_leave( const DK_CONTEXT* c );
void*    dk_create_pcr( PVOID thread );                 // 드라이버 전용 태스크의 KPCR (0x1000 바이트)
void     dk_set_task_pcr( void* pcr );                  // 지금 태스크는 드라이버 코드만 부른다

/* 돌려준 값은 dk_lower()에만 넘긴다. 하위 4비트가 전의 IRQL이다 */
KIRQL    dk_raise( KIRQL level );
void     dk_lower( KIRQL token );
KIRQL    dk_irql( void );
BOOL     dk_can_wait( void );                           // 기다려도 되는 문맥(PASSIVE_LEVEL)인가

void     dk_run_dpcs( void );
void     dk_run_in_interrupt( void ( *run )( void* ), void* argument );    // XMM을 저장하고 부른다
QWORD    dk_system_time( void );                        // 1601년부터 100ns 단위 (지역 시간대는 무시한다)
DRIVER_IMAGE* dk_image_from_address( QWORD address );
BOOL     dk_run_isr( PVOID interrupt );                 // 인터럽트가 온 것처럼 처리 함수를 부른다
void     dk_lock_interrupts( void );                    // 모든 드라이버의 인터럽트 처리 함수를 막는다
void     dk_unlock_interrupts( void );
void     dk_thread_reference( PVOID thread, int count );
BOOL     dk_is_thread( const void* object );

PVOID    NTAPI dk_ExAllocatePoolWithTag( ULONG type, SIZE_T size, ULONG tag );
void     NTAPI dk_ExFreePoolWithTag( PVOID p, ULONG tag );
PVOID    NTAPI dk_MmMapIoSpace( PHYSICAL_ADDRESS address, SIZE_T size, ULONG cacheType );
PVOID    NTAPI dk_MmAllocateContiguousMemory( SIZE_T size, PHYSICAL_ADDRESS highest );
void     NTAPI dk_MmFreeContiguousMemory( PVOID p );
void*    NTAPI dk_memcpy( void* d, const void* s, SIZE_T n );
void*    NTAPI dk_memset( void* d, int v, SIZE_T n );
void     NTAPI dk_KeInitializeDpc( KDPC* dpc, PKDEFERRED_ROUTINE routine, PVOID context );
BOOLEAN  NTAPI dk_KeInsertQueueDpc( KDPC* dpc, PVOID arg1, PVOID arg2 );
BOOLEAN  NTAPI dk_KeRemoveQueueDpc( KDPC* dpc );
void     NTAPI dk_KeFlushQueuedDpcs( void );
void     NTAPI dk_KeInitializeEvent( KEVENT* event, EVENT_TYPE type, BOOLEAN state );
LONG     NTAPI dk_KeSetEvent( KEVENT* event, LONG increment, BOOLEAN wait );
void     NTAPI dk_KeClearEvent( KEVENT* event );
NTSTATUS NTAPI dk_KeWaitForSingleObject( PVOID object, ULONG reason, CHAR mode, BOOLEAN alertable, LARGE_INTEGER* timeout );
NTSTATUS NTAPI dk_IoConnectInterrupt( PVOID* interrupt, PKSERVICE_ROUTINE routine, PVOID context, KSPIN_LOCK* lock,
                                      ULONG vector, KIRQL irql, KIRQL syncIrql, ULONG mode, BOOLEAN share,
                                      KAFFINITY affinity, BOOLEAN saveFloat );
void     NTAPI dk_IoDisconnectInterrupt( PVOID interrupt );
NTSTATUS NTAPI dk_IoCreateDevice( DRIVER_OBJECT* driver, ULONG extensionSize, UNICODE_STRING* name, ULONG type,
                                  ULONG characteristics, BOOLEAN exclusive, DEVICE_OBJECT** device );
void     NTAPI dk_IoDeleteDevice( DEVICE_OBJECT* device );
DEVICE_OBJECT* NTAPI dk_IoAttachDeviceToDeviceStack( DEVICE_OBJECT* source, DEVICE_OBJECT* target );
void     NTAPI dk_IoDetachDevice( DEVICE_OBJECT* target );
NTSTATUS NTAPI dk_IofCallDriver( DEVICE_OBJECT* device, IRP* irp );
PVOID    NTAPI dk_JgNetRegisterAdapter( const UCHAR mac[ 6 ], PJG_NET_SEND send, PVOID context, BOOLEAN linkUp );
void     NTAPI dk_JgNetUnregisterAdapter( PVOID adapter );
void     NTAPI dk_JgNetIndicateReceive( PVOID adapter, const void* frame, ULONG length );
void     NTAPI dk_JgNetSetLink( PVOID adapter, BOOLEAN up );
void     NTAPI dk_RtlInitUnicodeString( UNICODE_STRING* s, const WCHAR* text );

/* ---------------------------------------------------------------------------
 * DriverNtos.c
 * ------------------------------------------------------------------------- */
typedef struct _MDL
{
    struct _MDL* Next;
    CSHORT       Size, MdlFlags;
    PVOID        Process;
    PVOID        MappedSystemVa;
    PVOID        StartVa;
    ULONG        ByteCount, ByteOffset;
} MDL;                                                  // 바로 뒤에 물리 페이지 번호(QWORD)가 이어진다
#define MDL_MAPPED_TO_SYSTEM_VA         0x0001
#define MDL_PAGES_LOCKED                0x0002
#define MDL_SOURCE_IS_NONPAGED_POOL     0x0004
#define MDL_PARTIAL                     0x0010
#define DK_MDL_PAGES( mdl )             ( ( QWORD* )( ( mdl ) + 1 ) )

typedef struct { PHYSICAL_ADDRESS Address; ULONG Length; ULONG_PTR Reserved; } SCATTER_GATHER_ELEMENT;
typedef struct { ULONG NumberOfElements; ULONG_PTR Reserved; SCATTER_GATHER_ELEMENT Elements[]; } SCATTER_GATHER_LIST;

typedef struct _KTIMER
{
    DISPATCHER_HEADER Header;
    ULONGLONG         DueTime;                          // 여기서는 부팅 뒤의 밀리초
    LIST_ENTRY        TimerListEntry;
    KDPC*             Dpc;
    ULONG             Processor;
    LONG              Period;
} KTIMER;

/* 지연된 작업. 전용 태스크가 PASSIVE_LEVEL에서 부른다 */
typedef struct _DK_WORK
{
    struct _DK_WORK* next;
    void             ( *run )( struct _DK_WORK* work );
    volatile int     queued;
} DK_WORK;

DK_CHECK( mdl,    sizeof( MDL ) == 0x30 && DK_OFFSET( MDL, MappedSystemVa ) == 0x18 && DK_OFFSET( MDL, ByteCount ) == 0x28 );
DK_CHECK( sglist, sizeof( SCATTER_GATHER_ELEMENT ) == 24 && DK_OFFSET( SCATTER_GATHER_LIST, Elements ) == 16 );
DK_CHECK( ktimer, sizeof( KTIMER ) == 0x40 && DK_OFFSET( KTIMER, Dpc ) == 0x30 && DK_OFFSET( KTIMER, Period ) == 0x3C );

void     DriverNtos_Initialize( void );
void     DriverNtos_Start( void );
void     DriverNtos_CompleteBuiltIrp( IRP* irp );
void*    DriverNtos_Find( const char* name );
void     DriverNtos_Tick( void );                       // 부트 코어의 타이머 인터럽트
void     DriverNtos_ReleaseImage( const DRIVER_IMAGE* image );      // 내리는 드라이버의 타이머와 작업을 없앤다
PVOID    DriverNtos_GetDmaAdapter( DEVICE_OBJECT* pdo, const void* description, ULONG* registers );
void     dk_queue_work( DK_WORK* work );
void     dk_flush_work( void );
MDL*     dk_allocate_mdl( PVOID address, ULONG length );
void     dk_set_mdl_pages( MDL* mdl );
/* MDL 사슬의 offset부터 length 바이트를 물리 주소가 이어지는 조각으로 나눈다. 필요한 조각 수를 돌려준다 */
int      dk_build_sg( const MDL* mdl, QWORD offset, QWORD length, SCATTER_GATHER_LIST* list, int capacity );
BOOL     dk_set_timer( KTIMER* timer, LONGLONG due, LONG period, KDPC* dpc );
BOOLEAN  NTAPI dk_KeCancelTimer( KTIMER* timer );
void     dk_initialize_timer( KTIMER* timer, int type );
/* INF의 AddReg에서 읽은 설정 (이름\0종류\0값\0 이 이어지고 빈 이름으로 끝난다) */
const char* dk_find_param( const char* params, const char* name, char* type );

/* ---------------------------------------------------------------------------
 * DriverNdis.c
 * ------------------------------------------------------------------------- */
void*    DriverNdis_Find( const char* name );
void     DriverNdis_Poll( void );                       // 1ms마다 타이머 인터럽트에서 부른다

#endif /*__DRIVERKERNEL_H__*/
