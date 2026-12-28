/**
 *  file    DriverNtos.c
 *  brief   Windows 드라이버가 부르는 ntoskrnl.exe / hal.dll 함수 (DriverKernel.c에 없는 것)
 *
 *  이름과 인자는 Windows Driver Kit의 공개 문서를 따른다. 커널 메모리는 가상 주소와
 *  물리 주소가 같으므로 MDL과 DMA는 주소를 그대로 쓴다. 프로세서는 하나만 있다고 알린다.
 */
/**
 *  파일 : DriverNtos.c
 *
 *  전체 기능 : ntoskrnl.exe와 hal.dll을 대신하는 부분. Windows 드라이버(.sys)가 부르는 커널 함수 가운데 DriverKernel.c에 없는 것을 제공한다
 *    dk_이름 = Windows의 같은 이름의 함수(예 : dk_KeSetTimer = KeSetTimer), nt_이름 = 이 파일 안에서만 쓰는 도우미다. 이름과 함수를 잇는 표는
 *    gs_exports이고 DriverNtos_Find()가 찾는다. 이름과 인자, 구조체의 자리는 Windows Driver Kit의 공개 문서를 따른다.
 *
 *    들어 있는 것 (차례대로) :
 *      시간과 KUSER_SHARED_DATA   드라이버가 정해진 주소에서 직접 읽는 시각과 Windows 판(10.0.14393)
 *      타이머와 작업 항목          1ms마다 때가 된 타이머를 찾고, 오래 걸리는 일은 작업 태스크 3개가 나눠 한다
 *      IRQL, 스핀 락, 뮤텍스       우선순위를 올려 다른 일이 끼어들지 못하게 하는 것과 여러 CPU가 함께 쓰는 자료의 잠금
 *      목록과 룩어사이드           잠금 없이 넣고 빼는 목록(SLIST)과 다 쓴 메모리를 모아 두는 목록
 *      메모리와 MDL, DMA           메모리의 물리 주소 목록과, 카드가 메모리를 직접 읽고 쓰게 하는 조각 목록
 *      문자열, 서식                 strlen부터 sprintf까지
 *      설정과 레지스트리           INF 파일의 AddReg에서 읽는다. 쓴 값은 저장하지 않는다
 *      객체, IRP, 장치              드라이버에 보내는 요청(IRP)과 인터럽트 연결
 *      버전, 프로세서, 비트맵, 그 밖
 *
 *    JG OS는 커널의 가상 주소와 물리 주소가 같아서 MDL과 DMA가 간단하다. 드라이버에는 CPU가 하나만 있다고 알린다.
 *    IRQL은 CPU의 CR8 레지스터로 흉내 낸다 : 0 PASSIVE(보통), 1 APC, 2 DISPATCH(DPC, 스핀 락), 5 장치 인터럽트.
 *
 *  이 파일을 쓰는 곳 : DriverNdis.c, DriverKernel.c, InterruptHandler.c, DriverManager.c
 */

#include "DriverKernel.h"
#include "DriverInf.h"
#include "AssemblyUtility.h"
#include "DebugLog.h"
#include "DynamicMemory.h"
#include "RTC.h"
#include "Utility.h"

#define NT_MAJOR                10
#define NT_MINOR                0
#define NT_BUILD                14393           // Windows 10 1607 (NDIS 6.60)
#define NT_WORKERS              3
#define NT_MAX_KEYS             16
#define NT_SHARED_DATA          0xFFFFF78000000000ULL
#define NT_IRP_BUILT            0x80            // IRP.AllocationFlags: IoBuild...Request()로 만들었다

#define STATUS_OBJECT_NAME_NOT_FOUND    ( ( NTSTATUS )0xC0000034 )
#define STATUS_BUFFER_OVERFLOW          ( ( NTSTATUS )0x80000005 )
#define STATUS_REVISION_MISMATCH        ( ( NTSTATUS )0xC0000059 )

typedef __builtin_ms_va_list NT_ARGS;
typedef struct { USHORT Length, MaximumLength; char* Buffer; } ANSI_STRING;

void* dk_find_export( const char* module, const char* name );

/* ---------------------------------------------------------------------------
 * 시간과 KUSER_SHARED_DATA. 드라이버는 이 주소에서 시간과 버전을 직접 읽는다
 * ------------------------------------------------------------------------- */
static QWORD gs_bootTime;                       // 부팅 시각 (1601년부터 100ns)
static BYTE* volatile gs_shared;

/**
 *  1601년 1월 1일부터 지난 날의 수 세기
 *
 *  입력   : year (int) - 연도
 *           month (int) - 월(1~12)
 *           day (int) - 일
 *  반환   : QWORD - 날의 수
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlTimeToTimeFields() → nt_days()
 *           또는 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → DriverKernel_Initialize() → DriverNtos_Initialize() → nt_days()
 *  호출하는 곳 : dk_RtlTimeToTimeFields(), dk_RtlTimeFieldsToTime(), DriverNtos_Initialize()
 */
static QWORD nt_days( int year, int month, int day )            // 1601-01-01부터
{
    static const short before[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    int y = year - 1601;
    BOOL leap = ( year % 4 == 0 && ( year % 100 != 0 || year % 400 == 0 ) ) ? TRUE : FALSE;
    return ( QWORD )y * 365 + y / 4 - y / 100 + y / 400 + before[ month - 1 ] + ( leap && month > 2 ? 1 : 0 ) + day - 1;
}

/**
 *  지금 시각 얻기(부팅 시각 + 켜진 뒤 지난 시간)
 *
 *  입력   : 없음
 *  반환   : QWORD - 1601년부터 100나노초 단위
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisGetCurrentSystemTime() → dk_system_time()
 *  호출하는 곳 : dk_KeQuerySystemTimePrecise(), dk_set_timer(), nd_NdisGetCurrentSystemTime()
 *  호출하는 함수 : GetTickCount()
 */
QWORD dk_system_time( void ) { return gs_bootTime + GetTickCount() * 10000; }

/**
 *  KSYSTEM_TIME 한 개 쓰기(High2, Low, High1 순서)
 *
 *  입력   : value (QWORD) - 시간
 *  출력   : at (BYTE*) - 쓸 자리(12바이트)
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → DriverNtos_Tick() → nt_update_time() → nt_ksystem_time()
 *           또는 부트로더 → START → Main() → … → DriverKernel_Initialize() → DriverNtos_Initialize() → nt_map_shared_data() → nt_update_time() → nt_ksystem_time()
 *  호출하는 곳 : nt_update_time()
 */
static void nt_ksystem_time( BYTE* at, QWORD value )            // KSYSTEM_TIME: High2, Low, High1 순서로 쓴다
{
    // [비트] 64비트 값의 위 32비트. 읽는 쪽은 앞뒤의 High1과 High2가 같을 때까지 다시 읽으므로, High2 → Low → High1 순서로 써야 중간 값을 읽지 않는다
    *( volatile DWORD* )( at + 8 ) = ( DWORD )( value >> 32 );
    *( volatile DWORD* )at = ( DWORD )value;
    *( volatile DWORD* )( at + 4 ) = ( DWORD )( value >> 32 );
}

/**
 *  드라이버가 직접 읽는 시간들을 새 값으로 바꾸기(켜진 뒤 지난 시간, 지금 시각, 틱)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → DriverNtos_Tick() → nt_update_time()
 *           또는 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → DriverKernel_Initialize() → DriverNtos_Initialize() → nt_map_shared_data() → nt_update_time()
 *  호출하는 곳 : nt_map_shared_data(), DriverNtos_Tick()
 *  호출하는 함수 : GetTickCount(), nt_ksystem_time()
 */
static void nt_update_time( void )
{
    QWORD tick = GetTickCount();
    nt_ksystem_time( gs_shared + 0x08, tick * 10000 );                  // InterruptTime
    nt_ksystem_time( gs_shared + 0x14, gs_bootTime + tick * 10000 );    // SystemTime
    nt_ksystem_time( gs_shared + 0x320, tick );                         // TickCount (1ms)
}

/**
 *  페이지 테이블의 항목이 가리키는 다음 표 얻기. 없으면 새로 만든다
 *
 *  입력   : entry (QWORD*) - 페이지 테이블의 항목
 *  출력   : entry (QWORD*) - 페이지 테이블의 항목
 *  반환   : QWORD* - 다음 표. 메모리가 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → DriverKernel_Initialize() → DriverNtos_Initialize() → nt_map_shared_data() → nt_page_table()
 *  호출하는 곳 : nt_map_shared_data()
 *  호출하는 함수 : dk_MmAllocateContiguousMemory(), memset()
 */
static QWORD* nt_page_table( QWORD* entry )
{
    // [비트] 비트 0(present)이 꺼져 있으면 아직 아래 단계의 표가 없다
    if( !( *entry & 1 ) )
    {
        PHYSICAL_ADDRESS any;
        // [비트] 맨 위 비트만 끈 가장 큰 양수 = 어느 주소나 괜찮다
        any.QuadPart = -1LL & 0x7FFFFFFFFFFFFFFFLL;
        void* page = dk_MmAllocateContiguousMemory( 4096, any );
        if( !page ) return NULL;
        memset( page, 0, 4096 );
        // [비트] 비트 0(present)과 비트 1(쓸 수 있음)을 켠다
        *entry = ( QWORD )page | 3;
    }
    // [비트] 비트 12~51이 다음 표의 물리 주소다. 아래의 표시 비트와 위의 옵션 비트를 지운다
    return ( QWORD* )( *entry & 0x000FFFFFFFFFF000ULL );
}

/**
 *  0xFFFFF78000000000에 KUSER_SHARED_DATA를 만들고 Windows의 판과 시간 채우기
 *
 *  기능   : 드라이버는 함수를 부르지 않고 이 주소를 바로 읽으므로 같은 주소에 실제 메모리가 있어야 한다.
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → DriverKernel_Initialize() → DriverNtos_Initialize() → nt_map_shared_data()
 *  호출하는 곳 : DriverNtos_Initialize()
 *  호출하는 함수 : ReadCr3, nt_page_table(), nt_update_time()
 */
static void nt_map_shared_data( void )
{
    // [비트] CR3의 비트 12~51 = 맨 위 표(PML4)의 물리 주소
    QWORD* table = ( QWORD* )( ReadCr3() & 0x000FFFFFFFFFF000ULL );
    // [비트] 주소를 위에서부터 9비트씩(비트 39, 30, 21) 잘라 단계마다 표의 번호(0~511)로 쓴다. 비트 12의 번호가 마지막 쪽을 가리킨다
    for( int shift = 39 ; table && shift > 12 ; shift -= 9 ) table = nt_page_table( &table[ ( NT_SHARED_DATA >> shift ) & 0x1FF ] );
    BYTE* page = table ? ( BYTE* )nt_page_table( &table[ ( NT_SHARED_DATA >> 12 ) & 0x1FF ] ) : NULL;
    if( !page ) return;
    // [비트] 틱 하나의 길이(비트 24가 1밀리초)
    *( DWORD* )( page + 0x004 ) = 1 << 24;              // TickCountMultiplier: 1틱 = 1ms
    *( DWORD* )( page + 0x260 ) = NT_BUILD;
    *( DWORD* )( page + 0x264 ) = 1;                    // 워크스테이션
    page[ 0x268 ] = 1;
    *( DWORD* )( page + 0x26C ) = NT_MAJOR;
    *( DWORD* )( page + 0x270 ) = NT_MINOR;
    page[ 0x274 + 6 ] = page[ 0x274 + 10 ] = page[ 0x274 + 2 ] = page[ 0x274 + 14 ] = 1;    // SSE, SSE2, CMPXCHG8B, CMPXCHG16B
    *( DWORD* )( page + 0x3C0 ) = 1;                    // ActiveProcessorCount
    page[ 0x3C4 ] = 1;                                  // ActiveGroupCount
    gs_shared = page;
    nt_update_time();
}

/**
 *  틱 하나의 길이 얻기
 *
 *  입력   : 없음
 *  반환   : ULONG - 10000(100나노초 단위로 1밀리초)
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeQueryTimeIncrement()
 *  등록된 표 : gs_exports
 */
static ULONG NTAPI dk_KeQueryTimeIncrement( void ) { return 10000; }
/**
 *  켜진 뒤 지난 시간 얻기
 *
 *  입력   : 없음
 *  반환   : ULONGLONG - 100나노초 단위
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeQueryInterruptTime()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : GetTickCount()
 */
static ULONGLONG NTAPI dk_KeQueryInterruptTime( void ) { return GetTickCount() * 10000; }
/**
 *  켜진 뒤 지난 시간을 자세히 얻기
 *
 *  입력   : 없음
 *  출력   : counter (ULONGLONG*) - 같은 때의 카운터(NULL 가능)
 *  반환   : ULONGLONG - 100나노초 단위
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeQueryInterruptTimePrecise()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : GetTickCount()
 */
static ULONGLONG NTAPI dk_KeQueryInterruptTimePrecise( ULONGLONG* counter ) { if( counter ) *counter = GetTickCount() * 10000; return GetTickCount() * 10000; }
/**
 *  지금 시각 얻기
 *
 *  입력   : 없음
 *  출력   : time (ULONGLONG*) - 시각(1601년부터 100나노초 단위)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeQuerySystemTimePrecise()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_system_time()
 */
static void NTAPI dk_KeQuerySystemTimePrecise( ULONGLONG* time ) { *time = dk_system_time(); }
/**
 *  켜진 뒤의 틱 수 얻기
 *
 *  입력   : 없음
 *  출력   : tick (ULONGLONG*) - 틱 수(1밀리초 단위)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeQueryTickCount()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : GetTickCount()
 */
static void NTAPI dk_KeQueryTickCount( ULONGLONG* tick ) { *tick = GetTickCount(); }
/**
 *  표준 시각을 지역 시각으로 바꾸기. 시간대를 쓰지 않으므로 그대로 준다
 *
 *  입력   : in (const ULONGLONG*) - 표준 시각
 *  출력   : out (ULONGLONG*) - 지역 시각
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExSystemTimeToLocalTime()
 *  등록된 표 : gs_exports
 */
static void NTAPI dk_ExSystemTimeToLocalTime( const ULONGLONG* in, ULONGLONG* out ) { *out = *in; }

typedef struct { CSHORT Year, Month, Day, Hour, Minute, Second, Milliseconds, Weekday; } TIME_FIELDS;

/**
 *  시각을 연, 월, 일, 시, 분, 초로 나누기
 *
 *  입력   : time (const ULONGLONG*) - 시각(1601년부터 100나노초 단위)
 *  출력   : f (TIME_FIELDS*) - 나눈 결과
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlTimeToTimeFields()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_days()
 */
static void NTAPI dk_RtlTimeToTimeFields( const ULONGLONG* time, TIME_FIELDS* f )
{
    QWORD ms = *time / 10000, days = ms / 86400000;
    int year = 1601 + ( int )( days / 366 ), month = 1;
    while( nt_days( year + 1, 1, 1 ) <= days ) year++;
    while( month < 12 && nt_days( year, month + 1, 1 ) <= days ) month++;
    f->Year = ( CSHORT )year;
    f->Month = ( CSHORT )month;
    f->Day = ( CSHORT )( days - nt_days( year, month, 1 ) + 1 );
    f->Hour = ( CSHORT )( ms / 3600000 % 24 );
    f->Minute = ( CSHORT )( ms / 60000 % 60 );
    f->Second = ( CSHORT )( ms / 1000 % 60 );
    f->Milliseconds = ( CSHORT )( ms % 1000 );
    f->Weekday = ( CSHORT )( ( days + 1 ) % 7 );
}

/**
 *  연, 월, 일, 시, 분, 초를 시각으로 모으기
 *
 *  입력   : f (const TIME_FIELDS*) - 연, 월, 일, 시, 분, 초
 *  출력   : time (ULONGLONG*) - 시각(1601년부터 100나노초 단위)
 *  반환   : BOOLEAN - 모을 수 있으면 TRUE, 날짜가 이상하면 FALSE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlTimeFieldsToTime()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_days()
 */
static BOOLEAN NTAPI dk_RtlTimeFieldsToTime( const TIME_FIELDS* f, ULONGLONG* time )
{
    if( f->Year < 1601 || f->Month < 1 || f->Month > 12 || f->Day < 1 ) return FALSE;
    *time = ( ( ( nt_days( f->Year, f->Month, f->Day ) * 24 + f->Hour ) * 60 + f->Minute ) * 60 + f->Second ) * 10000000ULL +
            f->Milliseconds * 10000ULL;
    return TRUE;
}

/* ---------------------------------------------------------------------------
 * 타이머와 작업 항목
 * ------------------------------------------------------------------------- */
static SPINLOCK      gs_timerLock, gs_workLock;
static LIST_ENTRY    gs_timers = { &gs_timers, &gs_timers };
static DK_WORK      *gs_workHead, *gs_workTail;
static volatile int  gs_workRunning;

/**
 *  목록의 항목에서 타이머 찾기
 *
 *  입력   : entry (LIST_ENTRY*) - 타이머 안에 든 목록 항목
 *  반환   : KTIMER* - 타이머
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → DriverNtos_Tick() → (콜백) nt_tick() → nt_run_timers() → nt_timer()
 *           또는 부트로더 → START → Main() → … → dm_update() → dm_stop_file() → DriverKernel_Release() → DriverNtos_ReleaseImage() → nt_timer()
 *  호출하는 곳 : nt_run_timers(), DriverNtos_ReleaseImage()
 */
static KTIMER* nt_timer( LIST_ENTRY* entry ) { return ( KTIMER* )( ( BYTE* )entry - DK_OFFSET( KTIMER, TimerListEntry ) ); }

/**
 *  맞춰진 타이머 목록에서 빼기
 *
 *  입력   : timer (KTIMER*) - 타이머
 *  출력   : timer (KTIMER*) - 타이머
 *  반환   : BOOL - 맞춰져 있었으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeCancelTimer() → nt_unlink_timer()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → DriverNtos_Tick() → (콜백) nt_tick() → nt_run_timers() → nt_unlink_timer()
 *  호출하는 곳 : dk_set_timer(), dk_KeCancelTimer(), nt_run_timers(), DriverNtos_ReleaseImage()
 */
static BOOL nt_unlink_timer( KTIMER* timer )
{
    if( !timer->Header.Inserted ) return FALSE;
    timer->TimerListEntry.Blink->Flink = timer->TimerListEntry.Flink;
    timer->TimerListEntry.Flink->Blink = timer->TimerListEntry.Blink;
    timer->Header.Inserted = 0;
    return TRUE;
}

/**
 *  맞춰진 타이머 목록의 끝에 넣기
 *
 *  입력   : timer (KTIMER*) - 타이머
 *  출력   : timer (KTIMER*) - 타이머
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisSetTimerObject() → dk_set_timer() → nt_link_timer()
 *  호출하는 곳 : dk_set_timer()
 */
static void nt_link_timer( KTIMER* timer )
{
    timer->TimerListEntry.Flink = &gs_timers;
    timer->TimerListEntry.Blink = gs_timers.Blink;
    gs_timers.Blink->Flink = &timer->TimerListEntry;
    gs_timers.Blink = &timer->TimerListEntry;
    timer->Header.Inserted = 1;
}

/**
 *  타이머 준비하기
 *
 *  입력   : type (int) - 0 한 번 켜지면 계속 켜져 있음, 1 기다리던 하나만 깨우고 꺼짐
 *  출력   : timer (KTIMER*) - 타이머
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateTimerObject() → dk_initialize_timer()
 *  호출하는 곳 : dk_KeInitializeTimer(), dk_KeInitializeTimerEx(), nd_NdisAllocateTimerObject()
 *  호출하는 함수 : memset()
 */
void dk_initialize_timer( KTIMER* timer, int type )
{
    memset( timer, 0, sizeof( *timer ) );
    timer->Header.Type = ( UCHAR )( DK_TYPE_TIMER + type );
    timer->Header.Size = sizeof( *timer ) / 4;
}

/**
 *  타이머 맞추기의 공통 부분
 *
 *  기능   : 100나노초 단위를 밀리초로 올림해서 기억한다.
 *  입력   : timer (KTIMER*) - 타이머
 *           due (LONGLONG) - 울릴 때(100나노초 단위). 음수이면 지금부터의 시간, 양수이면 시각
 *           period (LONG) - 되풀이할 간격(밀리초). 0이면 한 번만
 *           dpc (KDPC*) - 함께 실행할 DPC(NULL 가능)
 *  출력   : timer (KTIMER*) - 타이머
 *  반환   : BOOL - 이미 맞춰져 있었으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisSetTimerObject() → dk_set_timer()
 *  호출하는 곳 : dk_KeSetTimer(), dk_KeSetTimerEx(), dk_KeSetCoalescableTimer(), nd_NdisSetTimerObject()
 *  호출하는 함수 : GetTickCount(), dk_system_time(), LockForSpinLock(), nt_unlink_timer(), nt_link_timer(), UnlockForSpinLock()
 */
BOOL dk_set_timer( KTIMER* timer, LONGLONG due, LONG period, KDPC* dpc )
{
    QWORD now = GetTickCount(), system = dk_system_time();
    QWORD wait = due <= 0 ? ( QWORD )( -due + 9999 ) / 10000 : ( QWORD )due > system ? ( ( QWORD )due - system + 9999 ) / 10000 : 0;
    LockForSpinLock( &gs_timerLock );
    BOOL was = nt_unlink_timer( timer );
    timer->Header.SignalState = 0;
    timer->DueTime = now + wait;
    timer->Period = period;
    timer->Dpc = dpc;
    nt_link_timer( timer );
    UnlockForSpinLock( &gs_timerLock );
    return was;
}

/**
 *  타이머 멈추기
 *
 *  입력   : timer (KTIMER*) - 타이머
 *  반환   : BOOLEAN - 맞춰져 있었으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeCancelTimer()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : nd_NdisCancelTimerObject(), nd_NdisFreeTimerObject()
 *  호출하는 함수 : LockForSpinLock(), nt_unlink_timer(), UnlockForSpinLock()
 */
BOOLEAN NTAPI dk_KeCancelTimer( KTIMER* timer )
{
    LockForSpinLock( &gs_timerLock );
    BOOL was = nt_unlink_timer( timer );
    UnlockForSpinLock( &gs_timerLock );
    return was;
}

/**
 *  때가 된 타이머를 켜고 DPC 예약하기. 되풀이하는 타이머는 다음 때를 정한다
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 타이머 인터럽트(1ms) → TimerHandler() → DriverNtos_Tick() → dk_run_in_interrupt() → nt_tick() → nt_run_timers()
 *  호출하는 곳 : nt_tick()
 *  호출하는 함수 : GetTickCount(), LockForSpinLock(), nt_timer(), nt_unlink_timer(), dk_KeInsertQueueDpc(), UnlockForSpinLock()
 */
static void nt_run_timers( void )
{
    QWORD now = GetTickCount();
    LockForSpinLock( &gs_timerLock );
    for( LIST_ENTRY *e = gs_timers.Flink, *next ; e != &gs_timers ; e = next )
    {
        KTIMER* t = nt_timer( e );
        next = e->Flink;
        if( t->DueTime > now ) continue;
        t->Header.SignalState = 1;
        if( t->Period > 0 ) t->DueTime = now + ( QWORD )t->Period;
        else nt_unlink_timer( t );
        if( t->Dpc ) dk_KeInsertQueueDpc( t->Dpc, NULL, NULL );         // 잠금이 있어 여기서는 실행되지 않는다
    }
    UnlockForSpinLock( &gs_timerLock );
}

static volatile BOOL gs_started;                // 드라이버 파일을 하나라도 적재했다

/**
 *  1ms마다 할 일 : 타이머 검사, 네트워크 카드 폴링, 밀린 DPC 실행
 *
 *  입력   : argument (void*) - 쓰지 않는 값
 *  반환   : 없음
 *  콜스택 : 타이머 인터럽트(1ms) → TimerHandler() → DriverNtos_Tick() → dk_run_in_interrupt() → nt_tick()
 *  호출하는 곳 : DriverNtos_Tick()(주소를 넘김)
 *  호출하는 함수 : nt_run_timers(), DriverNdis_Poll(), dk_run_dpcs()
 */
static void nt_tick( void* argument )
{
    ( void )argument;
    nt_run_timers();
    DriverNdis_Poll();
    dk_run_dpcs();                              // 드라이버가 CR8만 내려서 남아 있던 DPC도 실행한다
}

/**
 *  1ms마다 부트 CPU의 타이머 인터럽트가 부르는 함수
 *
 *  기능   : 시간을 새로 적고, 드라이버를 하나라도 올렸으면 나머지 일도 한다. 드라이버의 코드가 XMM 레지스터를 쓸 수 있으므로
 *           dk_run_in_interrupt()로 저장하고 부른다.
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 타이머 인터럽트(1ms) → TimerHandler() → DriverNtos_Tick()
 *  호출하는 곳 : TimerHandler()
 *  호출하는 함수 : nt_update_time(), dk_run_in_interrupt(), nt_tick()(주소를 넘김)
 */
void DriverNtos_Tick( void )
{
    if( gs_shared ) nt_update_time();
    if( gs_started ) dk_run_in_interrupt( nt_tick, NULL );
}

/**
 *  일을 작업 태스크의 줄에 넣기. 이미 줄에 있으면 다시 넣지 않는다
 *
 *  입력   : work (DK_WORK*) - 할 일
 *  출력   : work (DK_WORK*) - 할 일
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMAllocateSharedMemoryAsyncEx() → dk_queue_work()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → DriverNtos_Tick() → (콜백) nt_tick() → DriverNdis_Poll() → dk_queue_work()
 *  호출하는 곳 : dk_IoQueueWorkItem(), dk_IoQueueWorkItemEx(), dk_ExQueueWorkItem(), DriverNdis_Poll(), nd_NdisMAllocateSharedMemoryAsyncEx(), nd_NdisQueueIoWorkItem(), nd_NdisScheduleWorkItem()
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock()
 */
void dk_queue_work( DK_WORK* work )
{
    LockForSpinLock( &gs_workLock );
    if( !work->queued )
    {
        work->queued = 1;
        work->next = NULL;
        if( gs_workTail ) gs_workTail->next = work; else gs_workHead = work;
        gs_workTail = work;
    }
    UnlockForSpinLock( &gs_workLock );
}

/**
 *  줄에 있는 일을 하나씩 꺼내 실행하는 작업 태스크(3개, 끝나지 않는다)
 *
 *  기능   : 태스크마다 CPU 자료(KPCR)를 따로 만들어 드라이버에게 서로 다른 스레드로 보이게 한다. 실행하기 전에 줄에서 빼므로, 일하는
 *           중에 같은 일을 다시 넣거나 메모리를 돌려줄 수 있다.
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 첫 드라이버 올리기 → DriverNtos_Start() → CreateTask() → nt_worker_task() → [work->run]
 *  호출하는 곳 : DriverNtos_Start()(주소를 넘김)
 *  호출하는 함수 : dk_create_pcr(), dk_set_task_pcr(), LockForSpinLock(), UnlockForSpinLock(), Sleep()
 */
static void nt_worker_task( void )
{
    int idle = 0;
    void* pcr = dk_create_pcr( NULL );
    *( void** )( ( BYTE* )pcr + 0x188 ) = pcr;          // 태스크마다 다른 스레드로 보이게 한다
    dk_set_task_pcr( pcr );
    while( TRUE )
    {
        DK_WORK* work = NULL;
        if( gs_workHead )
        {
            LockForSpinLock( &gs_workLock );
            if( ( work = gs_workHead ) != NULL )
            {
                gs_workHead = work->next;
                if( !gs_workHead ) gs_workTail = NULL;
                gs_workRunning++;
                work->queued = 0;                       // 실행 중에 다시 넣거나 해제할 수 있다
            }
            UnlockForSpinLock( &gs_workLock );
        }
        if( !work ) { Sleep( ++idle > 500 ? 5 : 1 ); continue; }
        idle = 0;
        work->run( work );
        __sync_fetch_and_sub( &gs_workRunning, 1 );
    }
}

/**
 *  줄에 있는 일이 모두 끝날 때까지 기다리기(5초까지)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) dm_task() → dm_update() → dm_stop_file() → DriverKernel_Release() → dk_flush_work()
 *  호출하는 곳 : DriverKernel_Release()
 *  호출하는 함수 : Sleep()
 */
void dk_flush_work( void )
{
    for( int i = 0 ; i < 5000 && ( gs_workHead || gs_workRunning ) ; i++ ) Sleep( 1 );
}

/**
 *  내리는 드라이버의 타이머를 모두 멈추기. 사라진 코드를 부르지 않게 한다
 *
 *  입력   : image (const DRIVER_IMAGE*) - 내리는 드라이버
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) dm_task() → dm_update() → dm_stop_file() → DriverKernel_Release() → DriverNtos_ReleaseImage()
 *  호출하는 곳 : DriverKernel_Release()
 *  호출하는 함수 : LockForSpinLock(), nt_timer(), nt_unlink_timer(), UnlockForSpinLock()
 */
void DriverNtos_ReleaseImage( const DRIVER_IMAGE* image )
{
    QWORD start = ( QWORD )image->base, end = start + image->size;
    LockForSpinLock( &gs_timerLock );
    for( LIST_ENTRY *e = gs_timers.Flink, *next ; e != &gs_timers ; e = next )
    {
        KTIMER* t = nt_timer( e );
        next = e->Flink;
        QWORD routine = t->Dpc ? ( QWORD )t->Dpc->DeferredRoutine : 0;
        if( ( ( QWORD )t >= start && ( QWORD )t < end ) || ( routine >= start && routine < end ) ) nt_unlink_timer( t );
    }
    UnlockForSpinLock( &gs_timerLock );
}

/**
 *  타이머 준비하기(한 번 켜지면 계속 켜져 있는 것)
 *
 *  입력   : 없음
 *  출력   : timer (KTIMER*) - 타이머
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeInitializeTimer()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_initialize_timer()
 */
static void NTAPI dk_KeInitializeTimer( KTIMER* timer ) { dk_initialize_timer( timer, 0 ); }
/**
 *  종류를 정해 타이머 준비하기
 *
 *  입력   : type (int) - 0 계속 켜져 있음, 1 하나만 깨우고 꺼짐
 *  출력   : timer (KTIMER*) - 타이머
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeInitializeTimerEx()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_initialize_timer()
 */
static void NTAPI dk_KeInitializeTimerEx( KTIMER* timer, int type ) { dk_initialize_timer( timer, type ); }
/**
 *  타이머 맞추기(한 번)
 *
 *  입력   : timer (KTIMER*) - 타이머
 *           due (LARGE_INTEGER) - 울릴 때(100나노초 단위). 음수이면 지금부터의 시간, 양수이면 시각
 *           dpc (KDPC*) - 함께 실행할 DPC(NULL 가능)
 *  반환   : BOOLEAN - 이미 맞춰져 있었으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeSetTimer()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_set_timer()
 */
static BOOLEAN NTAPI dk_KeSetTimer( KTIMER* timer, LARGE_INTEGER due, KDPC* dpc ) { return dk_set_timer( timer, due.QuadPart, 0, dpc ); }
/**
 *  타이머 맞추기(되풀이 가능)
 *
 *  입력   : timer (KTIMER*) - 타이머
 *           due (LARGE_INTEGER) - 울릴 때(100나노초 단위). 음수이면 지금부터의 시간, 양수이면 시각
 *           period (LONG) - 되풀이할 간격(밀리초). 0이면 한 번만
 *           dpc (KDPC*) - 함께 실행할 DPC(NULL 가능)
 *  반환   : BOOLEAN - 이미 맞춰져 있었으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeSetTimerEx()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_set_timer()
 */
static BOOLEAN NTAPI dk_KeSetTimerEx( KTIMER* timer, LARGE_INTEGER due, LONG period, KDPC* dpc ) { return dk_set_timer( timer, due.QuadPart, period, dpc ); }
/**
 *  조금 늦어도 되는 타이머 맞추기. 보통 타이머와 같게 한다
 *
 *  입력   : timer (KTIMER*) - 타이머
 *           due (LARGE_INTEGER) - 울릴 때(100나노초 단위). 음수이면 지금부터의 시간, 양수이면 시각
 *           period (ULONG) - 되풀이할 간격(밀리초). 0이면 한 번만
 *           tolerance (ULONG) - 늦어도 되는 시간
 *           dpc (KDPC*) - 함께 실행할 DPC(NULL 가능)
 *  반환   : BOOLEAN - 이미 맞춰져 있었으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeSetCoalescableTimer()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_set_timer()
 */
static BOOLEAN NTAPI dk_KeSetCoalescableTimer( KTIMER* timer, LARGE_INTEGER due, ULONG period, ULONG tolerance, KDPC* dpc )
{
    ( void )tolerance;
    return dk_set_timer( timer, due.QuadPart, ( LONG )period, dpc );
}
/**
 *  타이머가 울렸는지 읽기
 *
 *  입력   : timer (KTIMER*) - 타이머
 *  반환   : BOOLEAN - 울렸으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeReadStateTimer()
 *  등록된 표 : gs_exports
 */
static BOOLEAN NTAPI dk_KeReadStateTimer( KTIMER* timer ) { return timer->Header.SignalState > 0; }

typedef struct
{
    DK_WORK work;
    PVOID   device, context;
    PVOID   routine;
    BOOL    extended;
} IO_WORKITEM;

/**
 *  작업 항목(IO_WORKITEM)의 함수 실행하기
 *
 *  입력   : work (DK_WORK*) - 작업 태스크가 실행할 일
 *  반환   : 없음
 *  콜스택 : dk_IoQueueWorkItem() → dk_queue_work() → (작업 태스크) nt_worker_task() → nt_run_io_work() → 드라이버의 함수
 *  호출하는 곳 : dk_IoInitializeWorkItem()(주소를 넘김)
 */
static void nt_run_io_work( DK_WORK* work )
{
    IO_WORKITEM item = *( IO_WORKITEM* )work;           // 처리 함수가 작업 항목을 해제할 수 있다
    if( item.extended ) ( ( void ( NTAPI* )( PVOID, PVOID, PVOID ) )item.routine )( item.device, item.context, work );
    else                ( ( void ( NTAPI* )( PVOID, PVOID ) )item.routine )( item.device, item.context );
}

/**
 *  드라이버가 준 메모리에 작업 항목 준비하기
 *
 *  입력   : object (PVOID) - 장치나 드라이버 개체
 *  출력   : item (IO_WORKITEM*) - 작업 항목
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoInitializeWorkItem()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_IoAllocateWorkItem()
 *  호출하는 함수 : memset(), nt_run_io_work()(주소를 넘김)
 */
static void NTAPI dk_IoInitializeWorkItem( PVOID object, IO_WORKITEM* item )
{
    memset( item, 0, sizeof( *item ) );
    item->work.run = nt_run_io_work;
    item->device = object;
}
/**
 *  작업 항목의 크기 얻기
 *
 *  입력   : 없음
 *  반환   : ULONG - 바이트 수
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoSizeofWorkItem()
 *  등록된 표 : gs_exports
 */
static ULONG NTAPI dk_IoSizeofWorkItem( void ) { return sizeof( IO_WORKITEM ); }
/**
 *  작업 항목 정리하기. 할 일이 없다
 *
 *  입력   : item (IO_WORKITEM*) - 작업 항목
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoUninitializeWorkItem()
 *  등록된 표 : gs_exports
 */
static void NTAPI dk_IoUninitializeWorkItem( IO_WORKITEM* item ) { ( void )item; }
/**
 *  작업 항목 만들기
 *
 *  입력   : object (PVOID) - 장치나 드라이버 개체
 *  반환   : PVOID - 작업 항목. 메모리가 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoAllocateWorkItem()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : AllocateMemory(), dk_IoInitializeWorkItem()
 */
static PVOID NTAPI dk_IoAllocateWorkItem( PVOID object )
{
    IO_WORKITEM* item = ( IO_WORKITEM* )AllocateMemory( sizeof( IO_WORKITEM ) );
    if( item ) dk_IoInitializeWorkItem( object, item );
    return item;
}
/**
 *  작업 항목 없애기
 *
 *  입력   : item (IO_WORKITEM*) - 작업 항목
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoFreeWorkItem()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : FreeMemory()
 */
static void NTAPI dk_IoFreeWorkItem( IO_WORKITEM* item ) { if( item ) FreeMemory( item ); }
/**
 *  일을 작업 태스크에 맡기기. 함수는 장치와 context를 받는다
 *
 *  입력   : item (IO_WORKITEM*) - 작업 항목
 *           routine (PVOID) - 실행할 함수
 *           queue (ULONG) - 작업의 급한 정도
 *           context (PVOID) - 함수에 함께 넘길 값
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoQueueWorkItem()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_queue_work()
 */
static void NTAPI dk_IoQueueWorkItem( IO_WORKITEM* item, PVOID routine, ULONG queue, PVOID context )
{
    ( void )queue;
    item->routine = routine;
    item->context = context;
    item->extended = FALSE;
    dk_queue_work( &item->work );
}
/**
 *  일을 작업 태스크에 맡기기. 함수가 작업 항목도 함께 받는다
 *
 *  입력   : item (IO_WORKITEM*) - 작업 항목
 *           routine (PVOID) - 실행할 함수
 *           queue (ULONG) - 작업의 급한 정도
 *           context (PVOID) - 함수에 함께 넘길 값
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoQueueWorkItemEx()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_queue_work()
 */
static void NTAPI dk_IoQueueWorkItemEx( IO_WORKITEM* item, PVOID routine, ULONG queue, PVOID context )
{
    ( void )queue;
    item->routine = routine;
    item->context = context;
    item->extended = TRUE;
    dk_queue_work( &item->work );
}

typedef struct { LIST_ENTRY List; void ( NTAPI *WorkerRoutine )( PVOID ); PVOID Parameter; } WORK_QUEUE_ITEM;
typedef struct { DK_WORK work; WORK_QUEUE_ITEM* item; } NT_EX_WORK;

/**
 *  옛 방식(ExQueueWorkItem)으로 맡긴 일 실행하기
 *
 *  입력   : work (DK_WORK*) - 작업 태스크가 실행할 일
 *  반환   : 없음
 *  콜스택 : dk_ExQueueWorkItem() → dk_queue_work() → (작업 태스크) nt_worker_task() → nt_run_ex_work() → 드라이버의 함수
 *  호출하는 곳 : dk_ExQueueWorkItem()(주소를 넘김)
 *  호출하는 함수 : FreeMemory()
 */
static void nt_run_ex_work( DK_WORK* work )
{
    WORK_QUEUE_ITEM item = *( ( NT_EX_WORK* )work )->item;
    FreeMemory( work );
    item.WorkerRoutine( item.Parameter );
}

/**
 *  옛 방식으로 일을 작업 태스크에 맡기기
 *
 *  입력   : item (WORK_QUEUE_ITEM*) - 작업 항목
 *           queue (ULONG) - 작업의 급한 정도
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExQueueWorkItem()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : AllocateMemory(), memset(), nt_run_ex_work()(주소를 넘김), dk_queue_work()
 */
static void NTAPI dk_ExQueueWorkItem( WORK_QUEUE_ITEM* item, ULONG queue )
{
    ( void )queue;
    NT_EX_WORK* w = ( NT_EX_WORK* )AllocateMemory( sizeof( NT_EX_WORK ) );
    if( !w ) return;
    memset( w, 0, sizeof( *w ) );
    w->work.run = nt_run_ex_work;
    w->item = item;
    dk_queue_work( &w->work );
}

/* ---------------------------------------------------------------------------
 * IRQL, 스핀락, 뮤텍스, 세마포어
 * ------------------------------------------------------------------------- */
/**
 *  지금 우선순위(IRQL) 얻기
 *
 *  입력   : 없음
 *  반환   : KIRQL - IRQL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeGetCurrentIrql()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_irql()
 */
static KIRQL NTAPI dk_KeGetCurrentIrql( void ) { return dk_irql(); }
/**
 *  우선순위 올리기. APC_LEVEL이면 인터럽트를 끄지 않고 CR8만 바꾼다
 *
 *  입력   : level (KIRQL) - 우선순위(IRQL)
 *  반환   : KIRQL - 앞의 우선순위
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KfRaiseIrql()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_KeRaiseIrql()
 *  호출하는 함수 : dk_irql(), dk_raise()
 */
static KIRQL NTAPI dk_KfRaiseIrql( KIRQL level )
{
    if( level < DISPATCH_LEVEL )                        // APC_LEVEL: 인터럽트를 끄지 않는다
    {
        KIRQL old = dk_irql();
        __asm__ volatile( "mov %0, %%cr8" : : "r"( ( QWORD )level ) : "memory" );
        return old;
    }
    return dk_raise( level );
}
/**
 *  우선순위 내리기. 밀린 DPC가 있으면 실행된다
 *
 *  입력   : level (KIRQL) - 우선순위(IRQL)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeLowerIrql()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_lower()
 */
static void NTAPI dk_KeLowerIrql( KIRQL level ) { dk_lower( level ); }
/**
 *  우선순위를 DISPATCH_LEVEL로 올리기
 *
 *  입력   : 없음
 *  반환   : KIRQL - 앞의 우선순위
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeRaiseIrqlToDpcLevel()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_raise()
 */
static KIRQL NTAPI dk_KeRaiseIrqlToDpcLevel( void ) { return dk_raise( DISPATCH_LEVEL ); }
/**
 *  우선순위를 올리고 앞의 값을 적어 주기
 *
 *  입력   : level (KIRQL) - 우선순위(IRQL)
 *  출력   : old (KIRQL*) - 앞의 우선순위
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeRaiseIrql()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_KfRaiseIrql()
 */
static void NTAPI dk_KeRaiseIrql( KIRQL level, KIRQL* old ) { *old = dk_KfRaiseIrql( level ); }

/**
 *  스핀 락 얻기(놓일 때까지 돌며 기다린다)
 *
 *  입력   : lock (volatile KSPIN_LOCK*) - 스핀 락
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeAcquireSpinLockAtDpcLevel() → nt_spin()
 *  호출하는 곳 : dk_KeAcquireSpinLockAtDpcLevel(), dk_KeAcquireInStackQueuedSpinLock(), dk_KeAcquireInStackQueuedSpinLockAtDpcLevel(), dk_ExInterlockedInsertHeadList(), dk_ExInterlockedInsertTailList(), dk_ExInterlockedRemoveHeadList()
 *  호출하는 함수 : Pause
 */
static void nt_spin( volatile KSPIN_LOCK* lock )
{
    while( __sync_lock_test_and_set( lock, 1 ) ) while( *lock ) Pause();
}

/**
 *  스핀 락 준비하기
 *
 *  입력   : 없음
 *  출력   : lock (KSPIN_LOCK*) - 스핀 락
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeInitializeSpinLock()
 *  등록된 표 : gs_exports
 */
static void NTAPI dk_KeInitializeSpinLock( KSPIN_LOCK* lock ) { *lock = 0; }
/**
 *  이미 DISPATCH_LEVEL인 곳에서 스핀 락 잡기
 *
 *  입력   : lock (KSPIN_LOCK*) - 스핀 락
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeAcquireSpinLockAtDpcLevel()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_spin()
 */
static void NTAPI dk_KeAcquireSpinLockAtDpcLevel( KSPIN_LOCK* lock ) { nt_spin( lock ); }
/**
 *  스핀 락 놓기(우선순위는 그대로)
 *
 *  입력   : lock (KSPIN_LOCK*) - 스핀 락
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeReleaseSpinLockFromDpcLevel()
 *  등록된 표 : gs_exports
 */
static void NTAPI dk_KeReleaseSpinLockFromDpcLevel( KSPIN_LOCK* lock ) { __sync_lock_release( lock ); }
/**
 *  기다리지 않고 스핀 락 잡아 보기
 *
 *  입력   : lock (KSPIN_LOCK*) - 스핀 락
 *  반환   : BOOLEAN - 잡았으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeTryToAcquireSpinLockAtDpcLevel()
 *  등록된 표 : gs_exports
 */
static BOOLEAN NTAPI dk_KeTryToAcquireSpinLockAtDpcLevel( KSPIN_LOCK* lock ) { return __sync_lock_test_and_set( lock, 1 ) ? FALSE : TRUE; }
/**
 *  스핀 락이 비어 있는지 보기
 *
 *  입력   : lock (KSPIN_LOCK*) - 스핀 락
 *  반환   : BOOLEAN - 비어 있으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeTestSpinLock()
 *  등록된 표 : gs_exports
 */
static BOOLEAN NTAPI dk_KeTestSpinLock( KSPIN_LOCK* lock ) { return *( volatile KSPIN_LOCK* )lock ? FALSE : TRUE; }

typedef struct { PVOID Next; KSPIN_LOCK* Lock; KIRQL OldIrql; } KLOCK_QUEUE_HANDLE;
/**
 *  우선순위를 올리고 스핀 락 잡기(되돌릴 값을 handle에 둔다)
 *
 *  입력   : lock (KSPIN_LOCK*) - 스핀 락
 *  출력   : handle (KLOCK_QUEUE_HANDLE*) - 놓을 때 쓸 정보
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeAcquireInStackQueuedSpinLock()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_raise(), nt_spin()
 */
static void NTAPI dk_KeAcquireInStackQueuedSpinLock( KSPIN_LOCK* lock, KLOCK_QUEUE_HANDLE* handle )
{
    handle->Lock = lock;
    handle->OldIrql = dk_raise( DISPATCH_LEVEL );
    nt_spin( lock );
}
/**
 *  스핀 락을 놓고 우선순위 되돌리기
 *
 *  입력   : handle (KLOCK_QUEUE_HANDLE*) - 잡을 때 받은 정보
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeReleaseInStackQueuedSpinLock()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_lower()
 */
static void NTAPI dk_KeReleaseInStackQueuedSpinLock( KLOCK_QUEUE_HANDLE* handle )
{
    __sync_lock_release( handle->Lock );
    dk_lower( handle->OldIrql );
}
/**
 *  이미 DISPATCH_LEVEL인 곳에서 스핀 락 잡기
 *
 *  입력   : lock (KSPIN_LOCK*) - 스핀 락
 *  출력   : handle (KLOCK_QUEUE_HANDLE*) - 놓을 때 쓸 정보
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeAcquireInStackQueuedSpinLockAtDpcLevel()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_spin()
 */
static void NTAPI dk_KeAcquireInStackQueuedSpinLockAtDpcLevel( KSPIN_LOCK* lock, KLOCK_QUEUE_HANDLE* handle )
{
    handle->Lock = lock;
    nt_spin( lock );
}
/**
 *  스핀 락 놓기(우선순위는 그대로)
 *
 *  입력   : handle (KLOCK_QUEUE_HANDLE*) - 잡을 때 받은 정보
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeReleaseInStackQueuedSpinLockFromDpcLevel()
 *  등록된 표 : gs_exports
 */
static void NTAPI dk_KeReleaseInStackQueuedSpinLockFromDpcLevel( KLOCK_QUEUE_HANDLE* handle ) { __sync_lock_release( handle->Lock ); }

/**
 *  읽기로 잠그기. 쓰는 쪽이 없으면 읽는 수를 1 늘린다
 *
 *  입력   : lock (volatile LONG*) - 읽기/쓰기 스핀 락. 음수이면 쓰는 중, 양수이면 읽는 수
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExAcquireSpinLockSharedAtDpcLevel()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_ExAcquireSpinLockShared()
 *  호출하는 함수 : Pause
 */
static void NTAPI dk_ExAcquireSpinLockSharedAtDpcLevel( volatile LONG* lock )
{
    while( TRUE )
    {
        LONG n = *lock;
        if( n >= 0 && __sync_bool_compare_and_swap( lock, n, n + 1 ) ) return;
        Pause();
    }
}
/**
 *  읽기 잠금 놓기
 *
 *  입력   : lock (volatile LONG*) - 읽기/쓰기 스핀 락. 음수이면 쓰는 중, 양수이면 읽는 수
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExReleaseSpinLockSharedFromDpcLevel()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_ExReleaseSpinLockShared()
 */
static void NTAPI dk_ExReleaseSpinLockSharedFromDpcLevel( volatile LONG* lock ) { __sync_fetch_and_sub( lock, 1 ); }
/**
 *  쓰기로 잠그기. 0일 때만 -1로 바꾼다
 *
 *  입력   : lock (volatile LONG*) - 읽기/쓰기 스핀 락. 음수이면 쓰는 중, 양수이면 읽는 수
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExAcquireSpinLockExclusiveAtDpcLevel()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_ExAcquireSpinLockExclusive()
 *  호출하는 함수 : Pause
 */
static void NTAPI dk_ExAcquireSpinLockExclusiveAtDpcLevel( volatile LONG* lock ) { while( !__sync_bool_compare_and_swap( lock, 0, -1 ) ) Pause(); }
/**
 *  쓰기 잠금 놓기
 *
 *  입력   : lock (volatile LONG*) - 읽기/쓰기 스핀 락. 음수이면 쓰는 중, 양수이면 읽는 수
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExReleaseSpinLockExclusiveFromDpcLevel()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_ExReleaseSpinLockExclusive()
 */
static void NTAPI dk_ExReleaseSpinLockExclusiveFromDpcLevel( volatile LONG* lock ) { __atomic_store_n( lock, 0, __ATOMIC_RELEASE ); }
/**
 *  우선순위를 올리고 읽기로 잠그기
 *
 *  입력   : lock (volatile LONG*) - 읽기/쓰기 스핀 락. 음수이면 쓰는 중, 양수이면 읽는 수
 *  반환   : KIRQL - 앞의 우선순위
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExAcquireSpinLockShared()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_raise(), dk_ExAcquireSpinLockSharedAtDpcLevel()
 */
static KIRQL NTAPI dk_ExAcquireSpinLockShared( volatile LONG* lock )
{
    KIRQL old = dk_raise( DISPATCH_LEVEL );
    dk_ExAcquireSpinLockSharedAtDpcLevel( lock );
    return old;
}
/**
 *  우선순위를 올리고 쓰기로 잠그기
 *
 *  입력   : lock (volatile LONG*) - 읽기/쓰기 스핀 락. 음수이면 쓰는 중, 양수이면 읽는 수
 *  반환   : KIRQL - 앞의 우선순위
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExAcquireSpinLockExclusive()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_raise(), dk_ExAcquireSpinLockExclusiveAtDpcLevel()
 */
static KIRQL NTAPI dk_ExAcquireSpinLockExclusive( volatile LONG* lock )
{
    KIRQL old = dk_raise( DISPATCH_LEVEL );
    dk_ExAcquireSpinLockExclusiveAtDpcLevel( lock );
    return old;
}
/**
 *  읽기 잠금을 놓고 우선순위 되돌리기
 *
 *  입력   : lock (volatile LONG*) - 읽기/쓰기 스핀 락. 음수이면 쓰는 중, 양수이면 읽는 수
 *           old (KIRQL) - 되돌릴 우선순위(IRQL)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExReleaseSpinLockShared()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_ExReleaseSpinLockSharedFromDpcLevel(), dk_lower()
 */
static void NTAPI dk_ExReleaseSpinLockShared( volatile LONG* lock, KIRQL old ) { dk_ExReleaseSpinLockSharedFromDpcLevel( lock ); dk_lower( old ); }
/**
 *  쓰기 잠금을 놓고 우선순위 되돌리기
 *
 *  입력   : lock (volatile LONG*) - 읽기/쓰기 스핀 락. 음수이면 쓰는 중, 양수이면 읽는 수
 *           old (KIRQL) - 되돌릴 우선순위(IRQL)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExReleaseSpinLockExclusive()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_ExReleaseSpinLockExclusiveFromDpcLevel(), dk_lower()
 */
static void NTAPI dk_ExReleaseSpinLockExclusive( volatile LONG* lock, KIRQL old ) { dk_ExReleaseSpinLockExclusiveFromDpcLevel( lock ); dk_lower( old ); }

/**
 *  인터럽트 처리 함수와 겹치지 않게 잠그기
 *
 *  입력   : interrupt (PVOID) - 연결된 인터럽트
 *  반환   : KIRQL - 앞의 우선순위
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeAcquireInterruptSpinLock()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_KeSynchronizeExecution()
 *  호출하는 함수 : dk_raise(), dk_lock_interrupts()
 */
static KIRQL NTAPI dk_KeAcquireInterruptSpinLock( PVOID interrupt )
{
    ( void )interrupt;
    KIRQL old = dk_raise( 5 );
    dk_lock_interrupts();
    return old;
}
/**
 *  인터럽트 처리 함수와의 잠금 풀기
 *
 *  입력   : interrupt (PVOID) - 연결된 인터럽트
 *           old (KIRQL) - 되돌릴 우선순위(IRQL)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeReleaseInterruptSpinLock()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_KeSynchronizeExecution()
 *  호출하는 함수 : dk_unlock_interrupts(), dk_lower()
 */
static void NTAPI dk_KeReleaseInterruptSpinLock( PVOID interrupt, KIRQL old )
{
    ( void )interrupt;
    dk_unlock_interrupts();
    dk_lower( old );
}
/**
 *  인터럽트 처리 함수와 겹치지 않게 함수 하나 실행하기
 *
 *  입력   : interrupt (PVOID) - 연결된 인터럽트
 *           routine (BOOLEAN ( NTAPI * )( PVOID )) - 실행할 함수
 *           context (PVOID) - 함수에 함께 넘길 값
 *  반환   : BOOLEAN - 함수가 돌려준 값
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeSynchronizeExecution()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_KeAcquireInterruptSpinLock(), dk_KeReleaseInterruptSpinLock()
 */
static BOOLEAN NTAPI dk_KeSynchronizeExecution( PVOID interrupt, BOOLEAN ( NTAPI *routine )( PVOID ), PVOID context )
{
    KIRQL old = dk_KeAcquireInterruptSpinLock( interrupt );
    BOOLEAN result = routine( context );
    dk_KeReleaseInterruptSpinLock( interrupt, old );
    return result;
}

/**
 *  이벤트가 켜져 있는지 읽기
 *
 *  입력   : event (KEVENT*) - 이벤트
 *  반환   : LONG - 켜져 있으면 0이 아닌 값
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeReadStateEvent()
 *  등록된 표 : gs_exports
 */
static LONG NTAPI dk_KeReadStateEvent( KEVENT* event ) { return event->Header.SignalState; }
/**
 *  이벤트 끄기
 *
 *  입력   : event (KEVENT*) - 이벤트
 *  반환   : LONG - 끄기 전의 상태
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeResetEvent()
 *  등록된 표 : gs_exports
 */
static LONG NTAPI dk_KeResetEvent( KEVENT* event ) { return __atomic_exchange_n( &event->Header.SignalState, 0, __ATOMIC_ACQ_REL ); }
/**
 *  뮤텍스 준비하기(비어 있는 상태)
 *
 *  입력   : level (ULONG) - 쓰지 않는 값
 *  출력   : mutex (KMUTANT*) - 뮤텍스
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeInitializeMutex()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : memset()
 */
static void NTAPI dk_KeInitializeMutex( KMUTANT* mutex, ULONG level )
{
    ( void )level;
    memset( mutex, 0, sizeof( *mutex ) );
    mutex->Header.Type = DK_TYPE_MUTEX;
    mutex->Header.SignalState = 1;
}
/**
 *  세마포어 준비하기
 *
 *  입력   : count (LONG) - 처음 수
 *           limit (LONG) - 최대 수
 *  출력   : semaphore (DISPATCHER_HEADER*) - 세마포어
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeInitializeSemaphore()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : memset()
 */
static void NTAPI dk_KeInitializeSemaphore( DISPATCHER_HEADER* semaphore, LONG count, LONG limit )
{
    memset( semaphore, 0, sizeof( *semaphore ) );
    semaphore->Type = DK_TYPE_SEMAPHORE;
    semaphore->SignalState = count;
    *( LONG* )( semaphore + 1 ) = limit;
}
/**
 *  세마포어의 수 늘리기
 *
 *  입력   : semaphore (DISPATCHER_HEADER*) - 세마포어
 *           increment (LONG) - 깨운 스레드의 우선순위를 올릴 정도
 *           adjustment (LONG) - 늘릴 수
 *           wait (BOOLEAN) - 다른 쪽이 놓을 때까지 기다릴지
 *  출력   : semaphore (DISPATCHER_HEADER*) - 세마포어
 *  반환   : LONG - 늘리기 전의 수
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeReleaseSemaphore()
 *  등록된 표 : gs_exports
 */
static LONG NTAPI dk_KeReleaseSemaphore( DISPATCHER_HEADER* semaphore, LONG increment, LONG adjustment, BOOLEAN wait )
{
    ( void )increment; ( void )wait;
    return __sync_fetch_and_add( &semaphore->SignalState, adjustment );
}

typedef struct { volatile LONG Count; PVOID Owner; ULONG Contention; KEVENT Event; ULONG OldIrql; } FAST_MUTEX;
/**
 *  기다리지 않고 빠른 뮤텍스 잡아 보기
 *
 *  입력   : mutex (FAST_MUTEX*) - 뮤텍스
 *  반환   : BOOLEAN - 잡았으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExTryToAcquireFastMutex()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_ExAcquireFastMutex()
 */
static BOOLEAN NTAPI dk_ExTryToAcquireFastMutex( FAST_MUTEX* mutex ) { return __sync_bool_compare_and_swap( &mutex->Count, 1, 0 ) ? TRUE : FALSE; }
/**
 *  빠른 뮤텍스 잡기. 쉴 수 있는 곳이면 1ms씩 쉬며 기다린다
 *
 *  입력   : mutex (FAST_MUTEX*) - 뮤텍스
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExAcquireFastMutex()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_ExTryToAcquireFastMutex(), dk_can_wait(), Sleep(), Pause
 */
static void NTAPI dk_ExAcquireFastMutex( FAST_MUTEX* mutex )
{
    while( !dk_ExTryToAcquireFastMutex( mutex ) )
        if( dk_can_wait() ) Sleep( 1 ); else Pause();
}
/**
 *  빠른 뮤텍스 놓기
 *
 *  입력   : mutex (FAST_MUTEX*) - 뮤텍스
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExReleaseFastMutex()
 *  등록된 표 : gs_exports
 */
static void NTAPI dk_ExReleaseFastMutex( FAST_MUTEX* mutex ) { __atomic_store_n( &mutex->Count, 1, __ATOMIC_RELEASE ); }
/**
 *  빠른 뮤텍스 준비하기
 *
 *  입력   : 없음
 *  출력   : mutex (FAST_MUTEX*) - 뮤텍스
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeInitializeGuardedMutex()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : memset()
 */
static void NTAPI dk_KeInitializeGuardedMutex( FAST_MUTEX* mutex ) { memset( mutex, 0, sizeof( *mutex ) ); mutex->Count = 1; }

/* ERESOURCE(0x68 바이트)의 자리에 상태를 적는다. state: 0 비어 있음, 양수 읽는 수, -1 쓰는 중 */
typedef struct { volatile int state; int depth; QWORD owner; } NT_RESOURCE;
/**
 *  지금 태스크의 번호 얻기
 *
 *  입력   : 없음
 *  반환   : QWORD - 태스크 ID
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExAcquireResourceExclusiveLite() → nt_self()
 *  호출하는 곳 : dk_ExAcquireResourceExclusiveLite(), dk_ExAcquireResourceSharedLite(), dk_PsGetCurrentThreadId()
 *  호출하는 함수 : SetInterruptFlag(), GetRunningTask(), GetAPICID()
 */
static QWORD nt_self( void )
{
    BOOL previous = SetInterruptFlag( FALSE );
    TCB* task = GetRunningTask( GetAPICID() );
    QWORD id = task ? task->stLink.qwID : 0;
    SetInterruptFlag( previous );
    return id;
}
/**
 *  자원 잠금 준비하기
 *
 *  입력   : 없음
 *  출력   : r (NT_RESOURCE*) - 자원 잠금
 *  반환   : NTSTATUS - 0(STATUS_SUCCESS)이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExInitializeResourceLite()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : memset()
 */
static NTSTATUS NTAPI dk_ExInitializeResourceLite( NT_RESOURCE* r ) { memset( r, 0, 0x68 ); return STATUS_SUCCESS; }
/**
 *  자원 잠금 없애기. 할 일이 없다
 *
 *  입력   : r (NT_RESOURCE*) - 자원 잠금(ERESOURCE의 자리)
 *  반환   : NTSTATUS - 0(STATUS_SUCCESS)이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExDeleteResourceLite()
 *  등록된 표 : gs_exports
 */
static NTSTATUS NTAPI dk_ExDeleteResourceLite( NT_RESOURCE* r ) { ( void )r; return STATUS_SUCCESS; }
/**
 *  자원을 쓰기로 잠그기. 같은 태스크는 여러 번 잠글 수 있다
 *
 *  입력   : r (NT_RESOURCE*) - 자원 잠금(ERESOURCE의 자리)
 *           wait (BOOLEAN) - 다른 쪽이 놓을 때까지 기다릴지
 *  반환   : BOOLEAN - 잠갔으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExAcquireResourceExclusiveLite()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_self(), Sleep()
 */
static BOOLEAN NTAPI dk_ExAcquireResourceExclusiveLite( NT_RESOURCE* r, BOOLEAN wait )
{
    if( r->state == -1 && r->owner == nt_self() ) { r->depth++; return TRUE; }
    while( !__sync_bool_compare_and_swap( &r->state, 0, -1 ) )
    {
        if( !wait ) return FALSE;
        Sleep( 1 );
    }
    r->owner = nt_self();
    r->depth = 1;
    return TRUE;
}
/**
 *  자원을 읽기로 잠그기. 쓰기로 잠근 태스크 자신이면 횟수만 늘린다
 *
 *  입력   : r (NT_RESOURCE*) - 자원 잠금(ERESOURCE의 자리)
 *           wait (BOOLEAN) - 다른 쪽이 놓을 때까지 기다릴지
 *  반환   : BOOLEAN - 잠갔으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExAcquireResourceSharedLite()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_self(), Sleep()
 */
static BOOLEAN NTAPI dk_ExAcquireResourceSharedLite( NT_RESOURCE* r, BOOLEAN wait )
{
    if( r->state == -1 && r->owner == nt_self() ) { r->depth++; return TRUE; }
    while( TRUE )
    {
        int n = r->state;
        if( n >= 0 && __sync_bool_compare_and_swap( &r->state, n, n + 1 ) ) return TRUE;
        if( n >= 0 ) continue;
        if( !wait ) return FALSE;
        Sleep( 1 );
    }
}
/**
 *  자원 잠금 놓기. 읽기이면 읽는 수를 줄이고, 쓰기이면 잠근 횟수만큼 놓았을 때 푼다
 *
 *  입력   : r (NT_RESOURCE*) - 자원 잠금(ERESOURCE의 자리)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExReleaseResourceLite()
 *  등록된 표 : gs_exports
 */
static void NTAPI dk_ExReleaseResourceLite( NT_RESOURCE* r )
{
    if( r->state > 0 ) { __sync_fetch_and_sub( &r->state, 1 ); return; }
    if( --r->depth > 0 ) return;
    r->owner = 0;
    __atomic_store_n( &r->state, 0, __ATOMIC_RELEASE );
}
/**
 *  스레드가 방해받지 않게 하기. 할 일이 없다
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeEnterCriticalRegion()
 *  등록된 표 : gs_exports
 */
static void NTAPI dk_KeEnterCriticalRegion( void ) {}

/* ---------------------------------------------------------------------------
 * 목록과 룩어사이드
 * ------------------------------------------------------------------------- */
/**
 *  스핀 락을 잡고 목록의 맨 앞에 넣기
 *
 *  입력   : head (LIST_ENTRY*) - 목록의 머리
 *           entry (LIST_ENTRY*) - 목록에 넣을 항목
 *           lock (KSPIN_LOCK*) - 스핀 락
 *  반환   : LIST_ENTRY* - 앞서 맨 앞에 있던 항목. 비어 있었으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExInterlockedInsertHeadList()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_raise(), nt_spin(), dk_lower()
 */
static LIST_ENTRY* NTAPI dk_ExInterlockedInsertHeadList( LIST_ENTRY* head, LIST_ENTRY* entry, KSPIN_LOCK* lock )
{
    KIRQL old = dk_raise( DISPATCH_LEVEL );
    nt_spin( lock );
    LIST_ENTRY* first = head->Flink;
    entry->Flink = first;
    entry->Blink = head;
    first->Blink = entry;
    head->Flink = entry;
    __sync_lock_release( lock );
    dk_lower( old );
    return first == head ? NULL : first;
}
/**
 *  스핀 락을 잡고 목록의 맨 뒤에 넣기
 *
 *  입력   : head (LIST_ENTRY*) - 목록의 머리
 *           entry (LIST_ENTRY*) - 목록에 넣을 항목
 *           lock (KSPIN_LOCK*) - 스핀 락
 *  반환   : LIST_ENTRY* - 앞서 맨 뒤에 있던 항목. 비어 있었으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExInterlockedInsertTailList()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_raise(), nt_spin(), dk_lower()
 */
static LIST_ENTRY* NTAPI dk_ExInterlockedInsertTailList( LIST_ENTRY* head, LIST_ENTRY* entry, KSPIN_LOCK* lock )
{
    KIRQL old = dk_raise( DISPATCH_LEVEL );
    nt_spin( lock );
    LIST_ENTRY* last = head->Blink;
    entry->Flink = head;
    entry->Blink = last;
    last->Flink = entry;
    head->Blink = entry;
    __sync_lock_release( lock );
    dk_lower( old );
    return last == head ? NULL : last;
}
/**
 *  스핀 락을 잡고 목록의 맨 앞에서 빼기
 *
 *  입력   : head (LIST_ENTRY*) - 목록의 머리
 *           lock (KSPIN_LOCK*) - 스핀 락
 *  반환   : LIST_ENTRY* - 뺀 항목. 비어 있으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExInterlockedRemoveHeadList()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_raise(), nt_spin(), dk_lower()
 */
static LIST_ENTRY* NTAPI dk_ExInterlockedRemoveHeadList( LIST_ENTRY* head, KSPIN_LOCK* lock )
{
    KIRQL old = dk_raise( DISPATCH_LEVEL );
    nt_spin( lock );
    LIST_ENTRY* first = head->Flink;
    if( first == head ) first = NULL;
    else
    {
        head->Flink = first->Flink;
        first->Flink->Blink = head;
    }
    __sync_lock_release( lock );
    dk_lower( old );
    return first;
}
/**
 *  여러 CPU가 함께 쓰는 값에 더하기
 *
 *  입력   : value (ULONG*) - 값
 *           increment (ULONG) - 더할 값
 *           lock (KSPIN_LOCK*) - 스핀 락
 *  출력   : value (ULONG*) - 값
 *  반환   : ULONG - 더하기 전의 값
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExInterlockedAddUlong()
 *  등록된 표 : gs_exports
 */
static ULONG NTAPI dk_ExInterlockedAddUlong( ULONG* value, ULONG increment, KSPIN_LOCK* lock ) { ( void )lock; return __sync_fetch_and_add( value, increment ); }
/**
 *  여러 CPU가 함께 쓰는 64비트 값에 더하기
 *
 *  입력   : value (LONGLONG*) - 값
 *           increment (LARGE_INTEGER) - 더할 값
 *           lock (KSPIN_LOCK*) - 스핀 락
 *  출력   : value (LONGLONG*) - 값
 *  반환   : LONGLONG - 더하기 전의 값
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExInterlockedAddLargeInteger()
 *  등록된 표 : gs_exports
 */
static LONGLONG NTAPI dk_ExInterlockedAddLargeInteger( LONGLONG* value, LARGE_INTEGER increment, KSPIN_LOCK* lock )
{
    ( void )lock;
    return __sync_fetch_and_add( value, increment.QuadPart );
}

typedef struct { volatile QWORD low, next; } __attribute__(( aligned( 16 ) )) SLIST_HEADER;     // low: 깊이 16비트 + 순번 48비트

/**
 *  16바이트를 한 번에 비교하고 바꾸기(CMPXCHG16B)
 *
 *  기능   : 메모리의 두 값이 low, next와 같을 때만 새 값으로 바꾼다. 그 사이에 다른 CPU가 바꿨으면 실패한다.
 *  입력   : h (SLIST_HEADER*) - 잠금 없는 목록(SLIST)의 머리
 *           low (QWORD) - 읽어 둔 low
 *           next (QWORD) - 읽어 둔 next
 *           newLow (QWORD) - 새 low
 *           newNext (QWORD) - 새 next
 *  반환   : BOOL - 바꿨으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExpInterlockedPushEntrySList() → nt_cas16()
 *  호출하는 곳 : dk_ExpInterlockedPushEntrySList(), dk_ExpInterlockedPopEntrySList(), dk_ExpInterlockedFlushSList()
 */
static BOOL nt_cas16( SLIST_HEADER* h, QWORD low, QWORD next, QWORD newLow, QWORD newNext )
{
    BYTE ok;
    __asm__ volatile( "lock cmpxchg16b %1\n\tsetz %0" : "=q"( ok ), "+m"( *h ), "+a"( low ), "+d"( next )
                      : "b"( newLow ), "c"( newNext ) : "memory", "cc" );
    return ok;
}
/**
 *  잠금 없는 목록 준비하기
 *
 *  입력   : 없음
 *  출력   : h (SLIST_HEADER*) - 목록의 머리
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_InitializeSListHead()
 *  등록된 표 : gs_exports
 */
static void NTAPI dk_InitializeSListHead( SLIST_HEADER* h ) { h->low = h->next = 0; }
/**
 *  잠금 없는 목록의 맨 앞에 넣기
 *
 *  입력   : h (SLIST_HEADER*) - 잠금 없는 목록(SLIST)의 머리
 *           entry (QWORD*) - 넣을 항목(16의 배수 주소)
 *  반환   : PVOID - 앞서 맨 앞에 있던 항목
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExpInterlockedPushEntrySList()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_cas16()
 */
static PVOID NTAPI dk_ExpInterlockedPushEntrySList( SLIST_HEADER* h, QWORD* entry )
{
    QWORD low, next;
    do
    {
        low = h->low;
        next = h->next;
        // [비트] 다음 항목의 주소는 16의 배수라서 아래 4비트를 표시로 쓴다. 주소만 남긴다
        *entry = next & ~15ULL;
    // [비트] low의 아래 16비트 = 항목의 수, 위 48비트 = 바꾼 횟수. 횟수를 늘 1 늘리므로(0x10000을 더한다) 같은 주소가 다시 와도 바뀐 것을 안다
    } while( !nt_cas16( h, low, next, ( ( low & ~0xFFFFULL ) + 0x10000 ) | ( ( low + 1 ) & 0xFFFF ), ( QWORD )entry | ( next & 15 ) ) );
    return ( PVOID )( next & ~15ULL );
}
/**
 *  잠금 없는 목록의 맨 앞에서 빼기
 *
 *  입력   : h (SLIST_HEADER*) - 잠금 없는 목록(SLIST)의 머리
 *  반환   : PVOID - 뺀 항목. 비어 있으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExpInterlockedPopEntrySList()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_ExDeleteNPagedLookasideList()
 *  호출하는 함수 : nt_cas16()
 */
static PVOID NTAPI dk_ExpInterlockedPopEntrySList( SLIST_HEADER* h )
{
    QWORD low, next;
    do
    {
        low = h->low;
        next = h->next;
        // [비트] 주소 부분이 0이면 빈 목록이다
        if( !( next & ~15ULL ) ) return NULL;
    // [비트] 항목의 수를 1 줄이고, 바꾼 횟수를 1 늘린다. next의 아래 4비트(표시)는 그대로 둔다
    } while( !nt_cas16( h, low, next, ( ( low & ~0xFFFFULL ) + 0x10000 ) | ( ( low - 1 ) & 0xFFFF ),
                        *( QWORD* )( next & ~15ULL ) | ( next & 15 ) ) );
    return ( PVOID )( next & ~15ULL );
}
/**
 *  잠금 없는 목록을 통째로 떼어 내기
 *
 *  입력   : h (SLIST_HEADER*) - 잠금 없는 목록(SLIST)의 머리
 *  반환   : PVOID - 떼어 낸 첫 항목. 비어 있으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExpInterlockedFlushSList()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_cas16()
 */
static PVOID NTAPI dk_ExpInterlockedFlushSList( SLIST_HEADER* h )
{
    QWORD low, next;
    do
    {
        low = h->low;
        next = h->next;
        // [비트] 주소 부분이 0이면 빈 목록이다
        if( !( next & ~15ULL ) ) return NULL;
    // [비트] 항목의 수를 0으로 하고 바꾼 횟수를 1 늘린다. 주소는 지우고 표시 4비트만 남긴다
    } while( !nt_cas16( h, low, next, ( low & ~0xFFFFULL ) + 0x10000, next & 15 ) );
    return ( PVOID )( next & ~15ULL );
}
/**
 *  잠금 없는 목록에 든 항목의 수 얻기
 *
 *  입력   : h (SLIST_HEADER*) - 잠금 없는 목록(SLIST)의 머리
 *  반환   : USHORT - 항목의 수
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExQueryDepthSList()
 *  등록된 표 : gs_exports
 */
static USHORT NTAPI dk_ExQueryDepthSList( SLIST_HEADER* h ) { return ( USHORT )h->low; }

typedef struct
{
    SLIST_HEADER ListHead;
    USHORT       Depth, MaximumDepth;
    ULONG        TotalAllocates, AllocateMisses, TotalFrees, FreeMisses;
    ULONG        Type, Tag, Size;
    PVOID        Allocate, Free;
    LIST_ENTRY   ListEntry;
    ULONG        LastTotalAllocates, LastAllocateMisses, Future[ 2 ];
} __attribute__(( aligned( 64 ) )) LOOKASIDE_LIST;
DK_CHECK( lookaside, DK_OFFSET( LOOKASIDE_LIST, Type ) == 0x24 && DK_OFFSET( LOOKASIDE_LIST, Allocate ) == 0x30 && sizeof( LOOKASIDE_LIST ) == 0x80 );

/**
 *  메모리 돌려주기
 *
 *  입력   : p (PVOID) - 메모리의 주소
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExFreePool()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_ExInitializeNPagedLookasideList()(주소를 넘김)
 *  호출하는 함수 : dk_ExFreePoolWithTag()
 */
static void NTAPI dk_ExFreePool( PVOID p ) { dk_ExFreePoolWithTag( p, 0 ); }
/**
 *  같은 크기의 메모리를 모아 두고 다시 쓰는 목록 준비하기
 *
 *  기능   : 항목을 넣고 빼는 코드는 드라이버 안에 있으므로(헤더의 인라인 함수) 구조체의 자리가 Windows와 같아야 한다.
 *  입력   : allocate (PVOID) - 메모리를 얻을 함수(NULL이면 기본)
 *           release (PVOID) - 메모리를 돌려줄 함수(NULL이면 기본)
 *           flags (ULONG) - 옵션
 *           size (SIZE_T) - 바이트 수
 *           tag (ULONG) - 메모리의 주인을 나타내는 4글자
 *           depth (USHORT) - 모아 둘 수. 늘 256으로 한다
 *  출력   : list (LOOKASIDE_LIST*) - 목록
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExInitializeNPagedLookasideList()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : memset(), dk_ExAllocatePoolWithTag()(주소를 넘김), dk_ExFreePool()(주소를 넘김)
 */
static void NTAPI dk_ExInitializeNPagedLookasideList( LOOKASIDE_LIST* list, PVOID allocate, PVOID release, ULONG flags,
                                                      SIZE_T size, ULONG tag, USHORT depth )
{
    ( void )flags; ( void )depth;
    memset( list, 0, sizeof( *list ) );
    list->Depth = list->MaximumDepth = 256;
    list->Type = 512;
    list->Tag = tag;
    list->Size = ( ULONG )MAX( size, 16 );
    list->Allocate = allocate ? allocate : ( PVOID )dk_ExAllocatePoolWithTag;
    list->Free = release ? release : ( PVOID )dk_ExFreePool;
}
/**
 *  모아 둔 메모리를 모두 돌려주기
 *
 *  입력   : list (LOOKASIDE_LIST*) - 메모리를 모아 두는 목록
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExDeleteNPagedLookasideList()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_ExpInterlockedPopEntrySList()
 */
static void NTAPI dk_ExDeleteNPagedLookasideList( LOOKASIDE_LIST* list )
{
    PVOID entry;
    while( ( entry = dk_ExpInterlockedPopEntrySList( &list->ListHead ) ) != NULL ) ( ( void ( NTAPI* )( PVOID ) )list->Free )( entry );
}

/* ---------------------------------------------------------------------------
 * 메모리와 MDL
 * ------------------------------------------------------------------------- */
/**
 *  메모리 얻기
 *
 *  입력   : type (ULONG) - 메모리의 종류
 *           size (SIZE_T) - 바이트 수
 *  반환   : PVOID - 주소. 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExAllocatePool()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_ExAllocatePoolWithTag()
 */
static PVOID NTAPI dk_ExAllocatePool( ULONG type, SIZE_T size ) { return dk_ExAllocatePoolWithTag( type, size, 0 ); }
/**
 *  메모리 얻기
 *
 *  입력   : type (ULONG) - 메모리의 종류
 *           size (SIZE_T) - 바이트 수
 *           tag (ULONG) - 메모리의 주인을 나타내는 4글자
 *           priority (ULONG) - 급한 정도
 *  반환   : PVOID - 주소. 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExAllocatePoolWithTagPriority()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_ExAllocatePoolWithTag()
 */
static PVOID NTAPI dk_ExAllocatePoolWithTagPriority( ULONG type, SIZE_T size, ULONG tag, ULONG priority ) { ( void )priority; return dk_ExAllocatePoolWithTag( type, size, tag ); }
/**
 *  메모리 얻기(보통 0으로 채워 준다)
 *
 *  입력   : flags (ULONGLONG) - 옵션. 비트 1이면 채우지 않는다
 *           size (SIZE_T) - 바이트 수
 *           tag (ULONG) - 메모리의 주인을 나타내는 4글자
 *  반환   : PVOID - 주소. 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExAllocatePool2()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_ExAllocatePool3()
 *  호출하는 함수 : dk_ExAllocatePoolWithTag(), dk_memset()
 */
static PVOID NTAPI dk_ExAllocatePool2( ULONGLONG flags, SIZE_T size, ULONG tag )
{
    PVOID p = dk_ExAllocatePoolWithTag( 0, size, tag );
    // [비트] 비트 1(POOL_FLAG_UNINITIALIZED)이 꺼져 있으면 0으로 채워 준다
    if( p && !( flags & 2 ) ) dk_memset( p, 0, size );  // POOL_FLAG_UNINITIALIZED
    return p;
}
/**
 *  메모리 얻기(조건을 더 줄 수 있는 것)
 *
 *  입력   : flags (ULONGLONG) - 옵션. 비트 1이면 채우지 않는다
 *           size (SIZE_T) - 바이트 수
 *           tag (ULONG) - 메모리의 주인을 나타내는 4글자
 *           parameters (PVOID) - 더 줄 조건
 *           count (ULONG) - 개수
 *  반환   : PVOID - 주소. 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExAllocatePool3()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_ExAllocatePool2()
 */
static PVOID NTAPI dk_ExAllocatePool3( ULONGLONG flags, SIZE_T size, ULONG tag, PVOID parameters, ULONG count )
{
    ( void )parameters; ( void )count;
    return dk_ExAllocatePool2( flags, size, tag );
}
/**
 *  메모리 돌려주기
 *
 *  입력   : p (PVOID) - 메모리의 주소
 *           tag (ULONG) - 메모리의 주인을 나타내는 4글자
 *           parameters (PVOID) - 더 줄 조건
 *           count (ULONG) - 개수
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExFreePool2()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_ExFreePoolWithTag()
 */
static void NTAPI dk_ExFreePool2( PVOID p, ULONG tag, PVOID parameters, ULONG count ) { ( void )parameters; ( void )count; dk_ExFreePoolWithTag( p, tag ); }

/**
 *  카드의 레지스터가 있는 물리 주소를 커널에서 쓸 수 있게 하기
 *
 *  입력   : address (PHYSICAL_ADDRESS) - 물리 주소
 *           size (SIZE_T) - 바이트 수
 *           protect (ULONG) - 읽기, 쓰기, 캐시 방법
 *  반환   : PVOID - 커널 주소. 실패하면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmMapIoSpaceEx()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_MmMapIoSpace()
 */
static PVOID NTAPI dk_MmMapIoSpaceEx( PHYSICAL_ADDRESS address, SIZE_T size, ULONG protect ) { ( void )protect; return dk_MmMapIoSpace( address, size, 0 ); }
/**
 *  물리 주소가 이어진 메모리 얻기. high보다 낮은 곳에서 얻는다
 *
 *  입력   : size (SIZE_T) - 바이트 수
 *           low (PHYSICAL_ADDRESS) - 가장 낮은 물리 주소
 *           high (PHYSICAL_ADDRESS) - 가장 높은 물리 주소
 *           boundary (PHYSICAL_ADDRESS) - 넘으면 안 되는 주소의 경계
 *           cache (ULONG) - CPU 캐시를 쓰는 방법
 *  반환   : PVOID - 주소. 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmAllocateContiguousMemorySpecifyCache()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_MmAllocateContiguousNodeMemory()
 *  호출하는 함수 : dk_MmAllocateContiguousMemory()
 */
static PVOID NTAPI dk_MmAllocateContiguousMemorySpecifyCache( SIZE_T size, PHYSICAL_ADDRESS low, PHYSICAL_ADDRESS high,
                                                              PHYSICAL_ADDRESS boundary, ULONG cache )
{
    ( void )low; ( void )boundary; ( void )cache;
    return dk_MmAllocateContiguousMemory( size, high );
}
/**
 *  물리 주소가 이어진 메모리 얻기(메모리 묶음을 고르는 것)
 *
 *  입력   : size (SIZE_T) - 바이트 수
 *           low (PHYSICAL_ADDRESS) - 가장 낮은 물리 주소
 *           high (PHYSICAL_ADDRESS) - 가장 높은 물리 주소
 *           boundary (PHYSICAL_ADDRESS) - 넘으면 안 되는 주소의 경계
 *           protect (ULONG) - 읽기, 쓰기, 캐시 방법
 *           node (ULONG) - 메모리 묶음의 번호. 쓰지 않는다
 *  반환   : PVOID - 주소. 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmAllocateContiguousNodeMemory()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_MmAllocateContiguousMemorySpecifyCache()
 */
static PVOID NTAPI dk_MmAllocateContiguousNodeMemory( SIZE_T size, PHYSICAL_ADDRESS low, PHYSICAL_ADDRESS high,
                                                      PHYSICAL_ADDRESS boundary, ULONG protect, ULONG node )
{
    ( void )node;
    return dk_MmAllocateContiguousMemorySpecifyCache( size, low, high, boundary, protect );
}
/**
 *  이어진 메모리 돌려주기
 *
 *  입력   : p (PVOID) - 메모리의 주소
 *           size (SIZE_T) - 바이트 수
 *           cache (ULONG) - CPU 캐시를 쓰는 방법
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmFreeContiguousMemorySpecifyCache()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_MmFreeContiguousMemory()
 */
static void NTAPI dk_MmFreeContiguousMemorySpecifyCache( PVOID p, SIZE_T size, ULONG cache ) { ( void )size; ( void )cache; dk_MmFreeContiguousMemory( p ); }
/**
 *  캐시를 쓰지 않는 메모리 얻기. 보통 메모리를 준다
 *
 *  입력   : size (SIZE_T) - 바이트 수
 *  반환   : PVOID - 주소. 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmAllocateNonCachedMemory()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_MmAllocateContiguousMemory()
 */
static PVOID NTAPI dk_MmAllocateNonCachedMemory( SIZE_T size )
{
    PHYSICAL_ADDRESS any;
    any.QuadPart = 0x7FFFFFFFFFFFFFFFLL;
    return dk_MmAllocateContiguousMemory( size, any );
}
/**
 *  캐시를 쓰지 않는 메모리 돌려주기
 *
 *  입력   : p (PVOID) - 메모리의 주소
 *           size (SIZE_T) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmFreeNonCachedMemory()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_MmFreeContiguousMemory()
 */
static void NTAPI dk_MmFreeNonCachedMemory( PVOID p, SIZE_T size ) { ( void )size; dk_MmFreeContiguousMemory( p ); }
/**
 *  주소를 써도 되는지 묻기. 첫 4KB만 아니면 된다고 답한다
 *
 *  입력   : address (PVOID) - 메모리의 주소
 *  반환   : BOOLEAN - 써도 되면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmIsAddressValid()
 *  등록된 표 : gs_exports
 */
static BOOLEAN NTAPI dk_MmIsAddressValid( PVOID address ) { return ( QWORD )address >= 0x1000; }
/**
 *  드라이버의 코드가 디스크로 내려가지 않게 하기. 내려가는 일이 없다
 *
 *  입력   : address (PVOID) - 메모리의 주소
 *  반환   : PVOID - 받은 주소 그대로
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmLockPagableDataSection()
 *  등록된 표 : gs_exports
 */
static PVOID NTAPI dk_MmLockPagableDataSection( PVOID address ) { return address; }

/**
 *  메모리가 걸쳐 있는 4KB 쪽의 수 세기
 *
 *  입력   : address (const void*) - 시작 주소
 *           length (SIZE_T) - 바이트 수
 *  반환   : ULONG - 쪽의 수
 *  콜스택 : 드라이버(.sys) → [gs_dmaOperations] nt_dma_calculate() → nt_mdl_pages()
 *  호출하는 곳 : dk_MmSizeOfMdl(), nt_initialize_mdl(), dk_set_mdl_pages(), dk_IoBuildPartialMdl(), dk_MmMapLockedPagesSpecifyCache(), nt_dma_calculate()
 */
// [비트] 쪽 안에서의 위치(아래 12비트)를 더하고 올림한 뒤 12비트 밀면 걸쳐 있는 4KB 쪽의 수가 된다
static ULONG nt_mdl_pages( const void* address, SIZE_T length ) { return ( ULONG )( ( ( ( QWORD )address & 0xFFF ) + length + 0xFFF ) >> 12 ); }
/**
 *  MDL에 필요한 크기 얻기
 *
 *  입력   : address (PVOID) - 메모리의 주소
 *           length (SIZE_T) - 바이트 수
 *  반환   : SIZE_T - 바이트 수
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmSizeOfMdl()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_IoAllocateMdl()
 *  호출하는 함수 : nt_mdl_pages()
 */
static SIZE_T NTAPI dk_MmSizeOfMdl( PVOID address, SIZE_T length ) { return sizeof( MDL ) + nt_mdl_pages( address, length ) * 8; }

/**
 *  MDL의 머리 채우기(쪽 번호는 채우지 않는다)
 *
 *  입력   : address (PVOID) - 메모리의 주소
 *           length (ULONG) - 바이트 수
 *  출력   : mdl (MDL*) - 메모리 조각
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoAllocateMdl() → nt_initialize_mdl()
 *  호출하는 곳 : dk_IoAllocateMdl(), dk_IoBuildPartialMdl()
 *  호출하는 함수 : memset(), nt_mdl_pages()
 */
static void nt_initialize_mdl( MDL* mdl, PVOID address, ULONG length )
{
    memset( mdl, 0, sizeof( MDL ) );
    mdl->Size = ( CSHORT )( sizeof( MDL ) + MIN( nt_mdl_pages( address, length ), 4000 ) * 8 );
    // [비트] 4KB 쪽의 시작 주소(아래 12비트를 지운다)와 쪽 안에서의 위치(아래 12비트)
    mdl->StartVa = ( PVOID )( ( QWORD )address & ~0xFFFULL );
    mdl->ByteOffset = ( ULONG )( QWORD )address & 0xFFF;
    mdl->ByteCount = length;
}

/**
 *  MDL 바로 뒤에 물리 쪽 번호 목록 채우기
 *
 *  입력   : mdl (MDL*) - 메모리 조각
 *  출력   : mdl (MDL*) - 메모리 조각
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmBuildMdlForNonPagedPool() → dk_set_mdl_pages()
 *  호출하는 곳 : dk_MmBuildMdlForNonPagedPool(), dk_MmProbeAndLockPages(), dk_MmAllocatePagesForMdlEx(), nd_send(), nd_init_buffer()
 *  호출하는 함수 : nt_mdl_pages()
 */
void dk_set_mdl_pages( MDL* mdl )
{
    ULONG count = nt_mdl_pages( ( BYTE* )mdl->StartVa + mdl->ByteOffset, mdl->ByteCount );
    // [비트] 주소를 12비트 밀면 물리 쪽 번호다(가상 주소와 물리 주소가 같다)
    for( ULONG i = 0 ; i < count ; i++ ) DK_MDL_PAGES( mdl )[ i ] = ( ( QWORD )mdl->StartVa >> 12 ) + i;
}

/**
 *  MDL을 만들고 요청(IRP)에 붙이기
 *
 *  입력   : address (PVOID) - 메모리의 주소
 *           length (ULONG) - 바이트 수
 *           secondary (BOOLEAN) - TRUE이면 요청에 이미 있는 MDL의 뒤에 잇는다
 *           quota (BOOLEAN) - 사용량을 셀지
 *           irp (IRP*) - 붙일 요청(NULL 가능)
 *  반환   : MDL* - MDL. 메모리가 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoAllocateMdl()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_allocate_mdl(), dk_MmAllocatePagesForMdlEx()
 *  호출하는 함수 : AllocateMemory(), dk_MmSizeOfMdl(), nt_initialize_mdl()
 */
static MDL* NTAPI dk_IoAllocateMdl( PVOID address, ULONG length, BOOLEAN secondary, BOOLEAN quota, IRP* irp )
{
    ( void )quota;
    MDL* mdl = ( MDL* )AllocateMemory( dk_MmSizeOfMdl( address, length ) );
    if( !mdl ) return NULL;
    nt_initialize_mdl( mdl, address, length );
    if( irp && !secondary ) irp->MdlAddress = mdl;
    else if( irp )
    {
        MDL* last = ( MDL* )irp->MdlAddress;
        while( last && last->Next ) last = last->Next;
        if( last ) last->Next = mdl; else irp->MdlAddress = mdl;
    }
    return mdl;
}
/**
 *  MDL 없애기
 *
 *  입력   : mdl (MDL*) - 메모리 조각(MDL). 어떤 메모리의 주소, 길이와 물리 쪽 번호 목록
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoFreeMdl()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : FreeMemory()
 */
static void NTAPI dk_IoFreeMdl( MDL* mdl ) { if( mdl ) FreeMemory( mdl ); }
/**
 *  커널 메모리로 만든 MDL에 쪽 번호와 커널 주소 채우기
 *
 *  입력   : mdl (MDL*) - 메모리 조각
 *  출력   : mdl (MDL*) - 메모리 조각
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmBuildMdlForNonPagedPool()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_allocate_mdl()
 *  호출하는 함수 : dk_set_mdl_pages()
 */
static void NTAPI dk_MmBuildMdlForNonPagedPool( MDL* mdl )
{
    mdl->MappedSystemVa = ( BYTE* )mdl->StartVa + mdl->ByteOffset;
    // [비트] "커널 메모리로 만든 MDL" 표시를 켠다
    mdl->MdlFlags |= MDL_SOURCE_IS_NONPAGED_POOL;
    dk_set_mdl_pages( mdl );
}
/**
 *  커널 메모리의 MDL을 만들고 바로 쓸 수 있게 채우기
 *
 *  입력   : address (PVOID) - 메모리의 주소
 *           length (ULONG) - 바이트 수
 *  반환   : MDL* - MDL. 메모리가 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisAllocateMdl() → dk_allocate_mdl()
 *  호출하는 곳 : nd_NdisAllocateMdl(), nd_NdisAllocateCloneNetBufferList(), nd_NdisRetreatNetBufferDataStart()
 *  호출하는 함수 : dk_IoAllocateMdl(), dk_MmBuildMdlForNonPagedPool()
 */
MDL* dk_allocate_mdl( PVOID address, ULONG length )
{
    MDL* mdl = dk_IoAllocateMdl( address, length, FALSE, FALSE, NULL );
    if( mdl ) dk_MmBuildMdlForNonPagedPool( mdl );
    return mdl;
}
/**
 *  MDL의 일부만 가리키는 MDL 만들기
 *
 *  입력   : source (MDL*) - 원본
 *           address (PVOID) - 시작 주소
 *           length (ULONG) - 바이트 수. 0이면 끝까지
 *  출력   : target (MDL*) - 결과
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoBuildPartialMdl()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_initialize_mdl(), nt_mdl_pages()
 */
static void NTAPI dk_IoBuildPartialMdl( MDL* source, MDL* target, PVOID address, ULONG length )
{
    QWORD start = ( QWORD )source->StartVa + source->ByteOffset;
    // [비트] 원본의 첫 쪽에서 몇 쪽 떨어져 있는지
    ULONG skip = ( ULONG )( ( ( QWORD )address - ( QWORD )source->StartVa ) >> 12 );
    if( !length ) length = source->ByteCount - ( ULONG )( ( QWORD )address - start );
    nt_initialize_mdl( target, address, length );
    // [비트] 원본의 표시 가운데 커널 주소가 있다는 두 비트만 물려받는다
    target->MdlFlags = MDL_PARTIAL | ( source->MdlFlags & ( MDL_SOURCE_IS_NONPAGED_POOL | MDL_MAPPED_TO_SYSTEM_VA ) );
    if( source->MdlFlags & ( MDL_SOURCE_IS_NONPAGED_POOL | MDL_MAPPED_TO_SYSTEM_VA ) )
        target->MappedSystemVa = ( BYTE* )source->MappedSystemVa + ( ( QWORD )address - start );
    for( ULONG i = 0 ; i < nt_mdl_pages( address, length ) ; i++ ) DK_MDL_PAGES( target )[ i ] = DK_MDL_PAGES( source )[ skip + i ];
}
/**
 *  MDL의 메모리를 옮겨지지 않게 고정하기. 옮겨지는 일이 없어 쪽 번호만 채운다
 *
 *  입력   : mdl (MDL*) - 메모리 조각
 *           mode (CHAR) - 부른 쪽(0 커널, 1 사용자)
 *           operation (ULONG) - 읽기인지 쓰기인지
 *  출력   : mdl (MDL*) - 메모리 조각
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmProbeAndLockPages()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_set_mdl_pages()
 */
static void NTAPI dk_MmProbeAndLockPages( MDL* mdl, CHAR mode, ULONG operation )
{
    ( void )mode; ( void )operation;
    dk_set_mdl_pages( mdl );
    // [비트] "쪽이 고정됨" 표시를 켠다. 아래의 Unlock은 그 표시와 "커널 주소가 있음" 표시를 끈다
    mdl->MdlFlags |= MDL_PAGES_LOCKED;
}
/**
 *  MDL의 메모리를 놓아주기
 *
 *  입력   : mdl (MDL*) - 메모리 조각(MDL). 어떤 메모리의 주소, 길이와 물리 쪽 번호 목록
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmUnlockPages()
 *  등록된 표 : gs_exports
 */
static void NTAPI dk_MmUnlockPages( MDL* mdl ) { mdl->MdlFlags &= ~( MDL_PAGES_LOCKED | MDL_MAPPED_TO_SYSTEM_VA ); }
/**
 *  MDL의 메모리를 커널 주소로 보이게 하기
 *
 *  기능   : 물리 주소와 가상 주소가 같으므로 쪽이 이어져 있으면 이미 보인다. 이어지지 않으면 옮길 자리가 없어 실패한다.
 *  입력   : mdl (MDL*) - 메모리 조각(MDL). 어떤 메모리의 주소, 길이와 물리 쪽 번호 목록
 *           mode (CHAR) - 부른 쪽(0 커널, 1 사용자)
 *           cache (ULONG) - CPU 캐시를 쓰는 방법
 *           address (PVOID) - 바라는 주소
 *           bugCheck (ULONG) - 실패하면 멈출지
 *           priority (ULONG) - 급한 정도
 *  반환   : PVOID - 커널 주소. 이어지지 않았으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmMapLockedPagesSpecifyCache()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_MmMapLockedPages()
 *  호출하는 함수 : nt_mdl_pages()
 */
static PVOID NTAPI dk_MmMapLockedPagesSpecifyCache( MDL* mdl, CHAR mode, ULONG cache, PVOID address, ULONG bugCheck, ULONG priority )
{
    ( void )mode; ( void )cache; ( void )address; ( void )bugCheck; ( void )priority;
    ULONG count = nt_mdl_pages( ( PVOID )( QWORD )mdl->ByteOffset, mdl->ByteCount );
    for( ULONG i = 1 ; i < count ; i++ )
        if( DK_MDL_PAGES( mdl )[ i ] != DK_MDL_PAGES( mdl )[ 0 ] + i ) return NULL;
    // [비트] 첫 쪽의 번호를 12비트 밀고 쪽 안에서의 위치를 더하면 주소가 된다
    mdl->MappedSystemVa = ( PVOID )( ( DK_MDL_PAGES( mdl )[ 0 ] << 12 ) + mdl->ByteOffset );
    mdl->MdlFlags |= MDL_MAPPED_TO_SYSTEM_VA;
    return mdl->MappedSystemVa;
}
/**
 *  MDL의 메모리를 커널 주소로 보이게 하기(옛 함수)
 *
 *  입력   : mdl (MDL*) - 메모리 조각(MDL). 어떤 메모리의 주소, 길이와 물리 쪽 번호 목록
 *           mode (CHAR) - 부른 쪽(0 커널, 1 사용자)
 *  반환   : PVOID - 커널 주소. 실패하면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmMapLockedPages()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_MmMapLockedPagesSpecifyCache()
 */
static PVOID NTAPI dk_MmMapLockedPages( MDL* mdl, CHAR mode ) { return dk_MmMapLockedPagesSpecifyCache( mdl, mode, 0, NULL, 0, 0 ); }
/**
 *  커널 주소로 보이던 것 풀기
 *
 *  입력   : address (PVOID) - 메모리의 주소
 *           mdl (MDL*) - 메모리 조각(MDL). 어떤 메모리의 주소, 길이와 물리 쪽 번호 목록
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmUnmapLockedPages()
 *  등록된 표 : gs_exports
 */
// [비트] "커널 주소가 있음" 표시를 끈다
static void NTAPI dk_MmUnmapLockedPages( PVOID address, MDL* mdl ) { ( void )address; mdl->MdlFlags &= ~MDL_MAPPED_TO_SYSTEM_VA; }
/**
 *  MDL의 메모리를 읽기 전용 등으로 바꾸기. 바꾸지 않고 성공했다고 답한다
 *
 *  입력   : mdl (MDL*) - 메모리 조각(MDL). 어떤 메모리의 주소, 길이와 물리 쪽 번호 목록
 *           protect (ULONG) - 읽기, 쓰기, 캐시 방법
 *  반환   : NTSTATUS - 0(STATUS_SUCCESS)이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmProtectMdlSystemAddress()
 *  등록된 표 : gs_exports
 */
static NTSTATUS NTAPI dk_MmProtectMdlSystemAddress( MDL* mdl, ULONG protect ) { ( void )mdl; ( void )protect; return STATUS_SUCCESS; }

/**
 *  메모리를 얻어 MDL로 받기
 *
 *  입력   : low (PHYSICAL_ADDRESS) - 가장 낮은 물리 주소
 *           high (PHYSICAL_ADDRESS) - 가장 높은 물리 주소
 *           skip (PHYSICAL_ADDRESS) - 주소를 띄울 간격
 *           size (SIZE_T) - 바이트 수
 *           cache (ULONG) - CPU 캐시를 쓰는 방법
 *           flags (ULONG) - 옵션. 비트 0이면 0으로 채우지 않는다
 *  반환   : MDL* - MDL. 메모리가 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmAllocatePagesForMdlEx()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_MmAllocatePagesForMdl()
 *  호출하는 함수 : dk_MmAllocateContiguousMemory(), dk_IoAllocateMdl(), dk_MmFreeContiguousMemory(), dk_memset(), dk_set_mdl_pages()
 */
static MDL* NTAPI dk_MmAllocatePagesForMdlEx( PHYSICAL_ADDRESS low, PHYSICAL_ADDRESS high, PHYSICAL_ADDRESS skip, SIZE_T size, ULONG cache, ULONG flags )
{
    ( void )low; ( void )skip; ( void )cache;
    BYTE* memory = ( BYTE* )dk_MmAllocateContiguousMemory( size, high );
    MDL* mdl = memory ? dk_IoAllocateMdl( memory, ( ULONG )size, FALSE, FALSE, NULL ) : NULL;
    if( !mdl )
    {
        if( memory ) dk_MmFreeContiguousMemory( memory );
        return NULL;
    }
    // [비트] 비트 0(MM_DONT_ZERO_ALLOCATION)이 꺼져 있으면 0으로 채운다
    if( !( flags & 1 ) ) dk_memset( memory, 0, size );  // MM_DONT_ZERO_ALLOCATION
    dk_set_mdl_pages( mdl );
    mdl->StartVa = NULL;
    mdl->MdlFlags = MDL_PAGES_LOCKED;
    return mdl;
}
/**
 *  메모리를 얻어 MDL로 받기(0으로 채운 것)
 *
 *  입력   : low (PHYSICAL_ADDRESS) - 가장 낮은 물리 주소
 *           high (PHYSICAL_ADDRESS) - 가장 높은 물리 주소
 *           skip (PHYSICAL_ADDRESS) - 주소를 띄울 간격
 *           size (SIZE_T) - 바이트 수
 *  반환   : MDL* - MDL. 메모리가 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmAllocatePagesForMdl()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_MmAllocatePagesForMdlEx()
 */
static MDL* NTAPI dk_MmAllocatePagesForMdl( PHYSICAL_ADDRESS low, PHYSICAL_ADDRESS high, PHYSICAL_ADDRESS skip, SIZE_T size )
{
    return dk_MmAllocatePagesForMdlEx( low, high, skip, size, 1, 0 );
}
/**
 *  MDL로 받은 메모리 돌려주기
 *
 *  입력   : mdl (MDL*) - 메모리 조각(MDL). 어떤 메모리의 주소, 길이와 물리 쪽 번호 목록
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmFreePagesFromMdl()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_MmFreeContiguousMemory()
 */
// [비트] 첫 쪽의 번호를 12비트 밀면 할당한 메모리의 주소다
static void NTAPI dk_MmFreePagesFromMdl( MDL* mdl ) { dk_MmFreeContiguousMemory( ( PVOID )( DK_MDL_PAGES( mdl )[ 0 ] << 12 ) ); }

/* ---------------------------------------------------------------------------
 * DMA
 * ------------------------------------------------------------------------- */
/**
 *  MDL 사슬의 한 부분을 물리 주소 조각 목록으로 바꾸기
 *
 *  기능   : 4KB 쪽마다 물리 주소를 구하고, 앞의 조각과 이어져 있으면 합친다. 목록이 작아도 필요한 조각의 수는 끝까지 센다.
 *  입력   : mdl (const MDL*) - 메모리 조각(MDL). 어떤 메모리의 주소, 길이와 물리 쪽 번호 목록
 *           offset (QWORD) - 사슬의 시작에서 건너뛸 바이트 수
 *           length (QWORD) - 바이트 수
 *           capacity (int) - 목록에 담을 수 있는 조각의 수
 *  출력   : list (SCATTER_GATHER_LIST*) - 조각 목록. NULL이면 수만 센다
 *  반환   : int - 필요한 조각의 수
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMAllocateNetBufferSGList() → dk_build_sg()
 *  호출하는 곳 : nt_dma_map(), nt_dma_run(), nt_dma_get_list(), nt_dma_build(), nd_NdisMAllocateNetBufferSGList(), nd_NdisQueryNetBufferPhysicalCount()
 */
int dk_build_sg( const MDL* mdl, QWORD offset, QWORD length, SCATTER_GATHER_LIST* list, int capacity )
{
    int count = 0;
    QWORD end = 0;
    for( ; mdl && length ; mdl = mdl->Next )
    {
        if( offset >= mdl->ByteCount ) { offset -= mdl->ByteCount; continue; }
        QWORD left = MIN( length, mdl->ByteCount - offset ), at = mdl->ByteOffset + offset;
        offset = 0;
        length -= left;
        while( left )
        {
            // [비트] 지금 쪽의 끝까지 남은 바이트 수(쪽 안에서의 위치 = 아래 12비트)
            QWORD part = MIN( left, 0x1000 - ( at & 0xFFF ) );
            // [비트] 쪽의 번호를 12비트 밀고 쪽 안에서의 위치를 더한 물리 주소
            QWORD address = ( DK_MDL_PAGES( mdl )[ at >> 12 ] << 12 ) + ( at & 0xFFF );
            if( count && address == end )
            {
                if( count <= capacity ) list->Elements[ count - 1 ].Length += ( ULONG )part;
            }
            else
            {
                if( count < capacity )
                {
                    list->Elements[ count ].Address.QuadPart = ( LONGLONG )address;
                    list->Elements[ count ].Length = ( ULONG )part;
                    list->Elements[ count ].Reserved = 0;
                }
                count++;
            }
            end = address + part;
            at += part;
            left -= part;
        }
    }
    if( list ) list->NumberOfElements = ( ULONG )MIN( count, capacity );
    return count;
}

typedef struct { USHORT Version, Size; const void* DmaOperations; } DMA_ADAPTER;

/**
 *  MDL의 시작에서 주소까지의 거리 구하기
 *
 *  입력   : mdl (const MDL*) - 메모리 조각(MDL). 어떤 메모리의 주소, 길이와 물리 쪽 번호 목록
 *           address (PVOID) - 메모리의 주소
 *  반환   : QWORD - 바이트 수
 *  콜스택 : 드라이버(.sys) → [gs_dmaOperations] nt_dma_map() → nt_mdl_offset()
 *  호출하는 곳 : nt_dma_map(), nt_dma_run(), nt_dma_get_list(), nt_dma_build()
 */
static QWORD nt_mdl_offset( const MDL* mdl, PVOID address ) { return ( QWORD )address - ( ( QWORD )mdl->StartVa + mdl->ByteOffset ); }
/**
 *  DMA 어댑터 돌려주기. 하나를 함께 쓰므로 할 일이 없다
 *
 *  입력   : a (DMA_ADAPTER*) - DMA 어댑터
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_dmaOperations] nt_dma_put()
 *  등록된 표 : gs_dmaOperations
 */
static void NTAPI nt_dma_put( DMA_ADAPTER* a ) { ( void )a; }
/**
 *  카드와 함께 쓸 이어진 메모리 얻기(4GB 아래)
 *
 *  입력   : a (DMA_ADAPTER*) - DMA 어댑터
 *           length (ULONG) - 바이트 수
 *           cached (BOOLEAN) - CPU 캐시를 쓰는 메모리인지
 *  출력   : address (PHYSICAL_ADDRESS*) - 물리 주소
 *  반환   : PVOID - 커널 주소. 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_dmaOperations] nt_dma_allocate()
 *  등록된 표 : gs_dmaOperations
 *  호출하는 함수 : dk_MmAllocateContiguousMemory()
 */
static PVOID NTAPI nt_dma_allocate( DMA_ADAPTER* a, ULONG length, PHYSICAL_ADDRESS* address, BOOLEAN cached )
{
    PHYSICAL_ADDRESS any;
    ( void )a; ( void )cached;
    any.QuadPart = 0xFFFFFFFFLL;
    PVOID p = dk_MmAllocateContiguousMemory( length, any );
    address->QuadPart = ( LONGLONG )( QWORD )p;
    return p;
}
/**
 *  카드와 함께 쓰던 메모리 돌려주기
 *
 *  입력   : a (DMA_ADAPTER*) - DMA 어댑터
 *           length (ULONG) - 바이트 수
 *           address (PHYSICAL_ADDRESS) - 물리 주소
 *           p (PVOID) - 메모리의 주소
 *           cached (BOOLEAN) - CPU 캐시를 쓰는 메모리인지
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_dmaOperations] nt_dma_free()
 *  등록된 표 : gs_dmaOperations
 *  호출하는 함수 : dk_MmFreeContiguousMemory()
 */
static void NTAPI nt_dma_free( DMA_ADAPTER* a, ULONG length, PHYSICAL_ADDRESS address, PVOID p, BOOLEAN cached )
{
    ( void )a; ( void )length; ( void )address; ( void )cached;
    dk_MmFreeContiguousMemory( p );
}
/**
 *  DMA를 쓸 차례가 되면 함수 부르기. 기다릴 것이 없어 바로 부른다
 *
 *  입력   : a (DMA_ADAPTER*) - DMA 어댑터
 *           device (DEVICE_OBJECT*) - 장치 개체
 *           registers (ULONG) - 바라는 변환 레지스터의 수
 *           routine (ULONG ( NTAPI * )( DEVICE_OBJECT*, PVOID, PVOID, PVOID )) - 부를 함수
 *           context (PVOID) - 함수에 함께 넘길 값
 *  반환   : NTSTATUS - STATUS_SUCCESS
 *  콜스택 : 드라이버(.sys) → [gs_dmaOperations] nt_dma_channel()
 *  등록된 표 : gs_dmaOperations
 */
static NTSTATUS NTAPI nt_dma_channel( DMA_ADAPTER* a, DEVICE_OBJECT* device, ULONG registers,
                                      ULONG ( NTAPI *routine )( DEVICE_OBJECT*, PVOID, PVOID, PVOID ), PVOID context )
{
    ( void )registers;
    routine( device, device ? device->CurrentIrp : NULL, a, context );
    return STATUS_SUCCESS;
}
/**
 *  DMA가 끝난 뒤 버퍼 정리하기. 할 일이 없다
 *
 *  입력   : a (DMA_ADAPTER*) - DMA 어댑터
 *           mdl (MDL*) - 메모리 조각(MDL). 어떤 메모리의 주소, 길이와 물리 쪽 번호 목록
 *           base (PVOID) - 변환 레지스터. 쓰지 않는다
 *           address (PVOID) - 메모리의 주소
 *           length (ULONG) - 바이트 수
 *           write (BOOLEAN) - 메모리에서 장치로 보내면 TRUE
 *  반환   : BOOLEAN - TRUE
 *  콜스택 : 드라이버(.sys) → [gs_dmaOperations] nt_dma_flush()
 *  등록된 표 : gs_dmaOperations
 */
static BOOLEAN NTAPI nt_dma_flush( DMA_ADAPTER* a, MDL* mdl, PVOID base, PVOID address, ULONG length, BOOLEAN write )
{
    ( void )a; ( void )mdl; ( void )base; ( void )address; ( void )length; ( void )write;
    return TRUE;
}
/**
 *  변환 레지스터 돌려주기. 할 일이 없다
 *
 *  입력   : a (DMA_ADAPTER*) - DMA 어댑터
 *           base (PVOID) - 변환 레지스터. 쓰지 않는다
 *           count (ULONG) - 개수
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_dmaOperations] nt_dma_free_registers()
 *  등록된 표 : gs_dmaOperations
 */
static void NTAPI nt_dma_free_registers( DMA_ADAPTER* a, PVOID base, ULONG count ) { ( void )a; ( void )base; ( void )count; }
/**
 *  메모리의 한 부분을 카드가 쓸 물리 주소로 바꾸기
 *
 *  입력   : a (DMA_ADAPTER*) - DMA 어댑터
 *           mdl (MDL*) - 메모리 조각(MDL). 어떤 메모리의 주소, 길이와 물리 쪽 번호 목록
 *           base (PVOID) - 변환 레지스터. 쓰지 않는다
 *           address (PVOID) - 메모리의 주소
 *           length (ULONG*) - 바라는 길이. 이어진 만큼으로 줄여 돌려준다
 *           write (BOOLEAN) - 메모리에서 장치로 보내면 TRUE
 *  출력   : length (ULONG*) - 바라는 길이. 이어진 만큼으로 줄여 돌려준다
 *  반환   : PHYSICAL_ADDRESS - 물리 주소
 *  콜스택 : 드라이버(.sys) → [gs_dmaOperations] nt_dma_map()
 *  등록된 표 : gs_dmaOperations
 *  호출하는 함수 : dk_build_sg(), nt_mdl_offset()
 */
static PHYSICAL_ADDRESS NTAPI nt_dma_map( DMA_ADAPTER* a, MDL* mdl, PVOID base, PVOID address, ULONG* length, BOOLEAN write )
{
    struct { SCATTER_GATHER_LIST list; SCATTER_GATHER_ELEMENT element; } one;
    ( void )a; ( void )base; ( void )write;
    dk_build_sg( mdl, nt_mdl_offset( mdl, address ), *length, &one.list, 1 );
    *length = one.list.Elements[ 0 ].Length;
    return one.list.Elements[ 0 ].Address;
}
/**
 *  DMA 주소를 맞출 단위 얻기
 *
 *  입력   : a (DMA_ADAPTER*) - DMA 어댑터
 *  반환   : ULONG - 1(아무 주소나)
 *  콜스택 : 드라이버(.sys) → [gs_dmaOperations] nt_dma_alignment()
 *  등록된 표 : gs_dmaOperations
 */
static ULONG NTAPI nt_dma_alignment( DMA_ADAPTER* a ) { ( void )a; return 1; }
/**
 *  DMA에 남은 바이트 수 얻기
 *
 *  입력   : a (DMA_ADAPTER*) - DMA 어댑터
 *  반환   : ULONG - 0
 *  콜스택 : 드라이버(.sys) → [gs_dmaOperations] nt_dma_counter()
 *  등록된 표 : gs_dmaOperations
 */
static ULONG NTAPI nt_dma_counter( DMA_ADAPTER* a ) { ( void )a; return 0; }

typedef void ( NTAPI *NT_LIST_CONTROL )( DEVICE_OBJECT*, IRP*, SCATTER_GATHER_LIST*, PVOID );
/**
 *  조각 목록을 만들어 드라이버의 함수에 넘기기
 *
 *  입력   : device (DEVICE_OBJECT*) - 장치 개체
 *           mdl (MDL*) - 메모리 조각(MDL). 어떤 메모리의 주소, 길이와 물리 쪽 번호 목록
 *           address (PVOID) - 메모리의 주소
 *           length (ULONG) - 바이트 수
 *           routine (NT_LIST_CONTROL) - 부를 함수
 *           context (PVOID) - 함수에 함께 넘길 값
 *           capacity (int) - 담을 수 있는 조각의 수
 *  출력   : list (SCATTER_GATHER_LIST*) - 조각 목록
 *  반환   : NTSTATUS - STATUS_SUCCESS
 *  콜스택 : 드라이버(.sys) → [gs_dmaOperations] nt_dma_get_list() → nt_dma_run()
 *  호출하는 곳 : nt_dma_get_list(), nt_dma_build()
 *  호출하는 함수 : dk_build_sg(), nt_mdl_offset(), dk_raise(), dk_lower()
 */
static NTSTATUS nt_dma_run( DEVICE_OBJECT* device, MDL* mdl, PVOID address, ULONG length, NT_LIST_CONTROL routine, PVOID context, SCATTER_GATHER_LIST* list, int capacity )
{
    dk_build_sg( mdl, nt_mdl_offset( mdl, address ), length, list, capacity );
    KIRQL old = dk_raise( DISPATCH_LEVEL );
    routine( device, device ? device->CurrentIrp : NULL, list, context );
    dk_lower( old );
    return STATUS_SUCCESS;
}
/**
 *  조각 목록의 메모리까지 얻어 드라이버의 함수에 넘기기
 *
 *  입력   : a (DMA_ADAPTER*) - DMA 어댑터
 *           device (DEVICE_OBJECT*) - 장치 개체
 *           mdl (MDL*) - 메모리 조각(MDL). 어떤 메모리의 주소, 길이와 물리 쪽 번호 목록
 *           address (PVOID) - 메모리의 주소
 *           length (ULONG) - 바이트 수
 *           routine (NT_LIST_CONTROL) - 부를 함수
 *           context (PVOID) - 함수에 함께 넘길 값
 *           write (BOOLEAN) - 메모리에서 장치로 보내면 TRUE
 *  반환   : NTSTATUS - 0 성공, STATUS_INSUFFICIENT_RESOURCES 메모리 없음
 *  콜스택 : 드라이버(.sys) → [gs_dmaOperations] nt_dma_get_list()
 *  등록된 표 : gs_dmaOperations
 *  호출하는 함수 : dk_build_sg(), nt_mdl_offset(), AllocateMemory(), nt_dma_run()
 */
static NTSTATUS NTAPI nt_dma_get_list( DMA_ADAPTER* a, DEVICE_OBJECT* device, MDL* mdl, PVOID address, ULONG length,
                                       NT_LIST_CONTROL routine, PVOID context, BOOLEAN write )
{
    int count = dk_build_sg( mdl, nt_mdl_offset( mdl, address ), length, NULL, 0 );
    SCATTER_GATHER_LIST* list = ( SCATTER_GATHER_LIST* )AllocateMemory( sizeof( SCATTER_GATHER_LIST ) + count * sizeof( SCATTER_GATHER_ELEMENT ) );
    ( void )a; ( void )write;
    if( !list ) return STATUS_INSUFFICIENT_RESOURCES;
    list->Reserved = 1;                                 // PutScatterGatherList()에서 해제한다
    return nt_dma_run( device, mdl, address, length, routine, context, list, count );
}
/**
 *  조각 목록 돌려주기. 여기서 할당한 것(Reserved = 1)만 메모리를 돌려준다
 *
 *  입력   : a (DMA_ADAPTER*) - DMA 어댑터
 *           list (SCATTER_GATHER_LIST*) - 조각 목록
 *           write (BOOLEAN) - 메모리에서 장치로 보내면 TRUE
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_dmaOperations] nt_dma_put_list()
 *  등록된 표 : gs_dmaOperations
 *  호출하는 함수 : FreeMemory()
 */
static void NTAPI nt_dma_put_list( DMA_ADAPTER* a, SCATTER_GATHER_LIST* list, BOOLEAN write )
{
    ( void )a; ( void )write;
    if( list && list->Reserved == 1 ) FreeMemory( list );
}
/**
 *  조각 목록에 필요한 크기 계산하기
 *
 *  입력   : a (DMA_ADAPTER*) - DMA 어댑터
 *           mdl (MDL*) - 메모리 조각(MDL). 어떤 메모리의 주소, 길이와 물리 쪽 번호 목록
 *           address (PVOID) - 메모리의 주소
 *           length (ULONG) - 바이트 수
 *  출력   : size (ULONG*) - 바이트 수
 *           registers (ULONG*) - 쪽의 수(NULL 가능)
 *  반환   : NTSTATUS - 0(STATUS_SUCCESS)이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_dmaOperations] nt_dma_calculate()
 *  등록된 표 : gs_dmaOperations
 *  호출하는 함수 : nt_mdl_pages()
 */
static NTSTATUS NTAPI nt_dma_calculate( DMA_ADAPTER* a, MDL* mdl, PVOID address, ULONG length, ULONG* size, ULONG* registers )
{
    ( void )a; ( void )mdl;
    ULONG pages = nt_mdl_pages( address, length ) + 1;
    *size = ( ULONG )( sizeof( SCATTER_GATHER_LIST ) + pages * sizeof( SCATTER_GATHER_ELEMENT ) );
    if( registers ) *registers = pages;
    return STATUS_SUCCESS;
}
/**
 *  드라이버가 준 메모리에 조각 목록을 만들어 함수에 넘기기
 *
 *  입력   : a (DMA_ADAPTER*) - DMA 어댑터
 *           device (DEVICE_OBJECT*) - 장치 개체
 *           mdl (MDL*) - 메모리 조각(MDL). 어떤 메모리의 주소, 길이와 물리 쪽 번호 목록
 *           address (PVOID) - 메모리의 주소
 *           length (ULONG) - 바이트 수
 *           routine (NT_LIST_CONTROL) - 부를 함수
 *           context (PVOID) - 함수에 함께 넘길 값
 *           write (BOOLEAN) - 메모리에서 장치로 보내면 TRUE
 *           size (ULONG) - 메모리의 크기
 *  출력   : list (SCATTER_GATHER_LIST*) - 조각 목록을 담을 메모리
 *  반환   : NTSTATUS - 0 성공, STATUS_BUFFER_TOO_SMALL 메모리가 작음
 *  콜스택 : 드라이버(.sys) → [gs_dmaOperations] nt_dma_build()
 *  등록된 표 : gs_dmaOperations
 *  호출하는 함수 : dk_build_sg(), nt_mdl_offset(), nt_dma_run()
 */
static NTSTATUS NTAPI nt_dma_build( DMA_ADAPTER* a, DEVICE_OBJECT* device, MDL* mdl, PVOID address, ULONG length, NT_LIST_CONTROL routine,
                                    PVOID context, BOOLEAN write, SCATTER_GATHER_LIST* list, ULONG size )
{
    ( void )a; ( void )write;
    int capacity = ( int )( ( size - sizeof( SCATTER_GATHER_LIST ) ) / sizeof( SCATTER_GATHER_ELEMENT ) );
    if( size < sizeof( SCATTER_GATHER_LIST ) || dk_build_sg( mdl, nt_mdl_offset( mdl, address ), length, NULL, 0 ) > capacity ) return STATUS_BUFFER_TOO_SMALL;
    list->Reserved = 0;
    return nt_dma_run( device, mdl, address, length, routine, context, list, capacity );
}
/**
 *  조각 목록에서 MDL 만들기. 원래 MDL을 그대로 준다
 *
 *  입력   : a (DMA_ADAPTER*) - DMA 어댑터
 *           list (SCATTER_GATHER_LIST*) - 조각 목록
 *           mdl (MDL*) - 메모리 조각(MDL). 어떤 메모리의 주소, 길이와 물리 쪽 번호 목록
 *  출력   : out (MDL**) - MDL
 *  반환   : NTSTATUS - 0(STATUS_SUCCESS)이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_dmaOperations] nt_dma_build_mdl()
 *  등록된 표 : gs_dmaOperations
 */
static NTSTATUS NTAPI nt_dma_build_mdl( DMA_ADAPTER* a, SCATTER_GATHER_LIST* list, MDL* mdl, MDL** out ) { ( void )a; ( void )list; *out = mdl; return STATUS_SUCCESS; }

static const struct { ULONG Size; const void* f[ 15 ]; } gs_dmaOperations =
{
    sizeof( gs_dmaOperations ),
    { nt_dma_put, nt_dma_allocate, nt_dma_free, nt_dma_channel, nt_dma_flush, nt_dma_put, nt_dma_free_registers, nt_dma_map, nt_dma_alignment,
      nt_dma_counter, nt_dma_get_list, nt_dma_put_list, nt_dma_calculate, nt_dma_build, nt_dma_build_mdl }
};
static DMA_ADAPTER gs_dmaAdapter = { 2, sizeof( DMA_ADAPTER ), &gs_dmaOperations };

/**
 *  카드의 DMA 어댑터 얻기. 모든 카드가 하나를 함께 쓴다
 *
 *  입력   : pdo (DEVICE_OBJECT*) - 버스가 만든 장치 개체
 *           description (const void*) - 카드가 할 수 있는 DMA의 설명
 *  출력   : registers (ULONG*) - 쓸 수 있는 변환 레지스터의 수(1024)
 *  반환   : PVOID - DMA 어댑터. 3판 이상을 바라면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoGetDmaAdapter() → DriverNtos_GetDmaAdapter()
 *           또는 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (콜백) dm_bus_dispatch() → dm_query_interface() → (콜백) dm_interface_dma() → DriverNtos_GetDmaAdapter()
 *  호출하는 곳 : dk_IoGetDmaAdapter(), dm_interface_dma()
 */
PVOID DriverNtos_GetDmaAdapter( DEVICE_OBJECT* pdo, const void* description, ULONG* registers )
{
    ( void )pdo;
    if( description && *( const ULONG* )description > 2 ) return NULL;      // DMA v3는 함수가 더 많다
    if( registers ) *registers = 1024;
    return &gs_dmaAdapter;
}
/**
 *  카드의 DMA 어댑터 얻기
 *
 *  입력   : pdo (DEVICE_OBJECT*) - 버스가 만든 장치 개체
 *           description (const void*) - 카드가 할 수 있는 DMA의 설명
 *  출력   : registers (ULONG*) - 쓸 수 있는 변환 레지스터의 수
 *  반환   : PVOID - DMA 어댑터. 3판 이상을 바라면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoGetDmaAdapter()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : DriverNtos_GetDmaAdapter()
 */
static PVOID NTAPI dk_IoGetDmaAdapter( DEVICE_OBJECT* pdo, const void* description, ULONG* registers ) { return DriverNtos_GetDmaAdapter( pdo, description, registers ); }

/* ---------------------------------------------------------------------------
 * 문자열
 * ------------------------------------------------------------------------- */
#define NT_LOWER( c )       ( ( c ) >= 'A' && ( c ) <= 'Z' ? ( c ) + 32 : ( c ) )
#define NT_UPPER( c )       ( ( c ) >= 'a' && ( c ) <= 'z' ? ( c ) - 32 : ( c ) )

// 문자열 함수 15개를 한꺼번에 만드는 매크로. T = 글자의 형식(char나 WCHAR), U = 비교할 때 쓸 부호 없는 형식, 나머지 = 만들 함수의 이름
// 차례대로 : len 글자 수, nlen 최대 max까지의 글자 수, cpy 복사, ncpy n글자까지 복사(남은 자리는 0으로), cat 뒤에 붙이기,
// ncat n글자까지 붙이기, ncmp n글자까지 비교, cmp 비교, nicmp 대소문자를 구분하지 않고 n글자까지 비교, icmp 대소문자를 구분하지 않고 비교,
// chr 처음 나오는 글자의 위치, rchr 마지막으로 나오는 글자의 위치, str 처음 나오는 문자열의 위치.
// 인자 : d 결과, s 원본, n과 max 글자 수, a와 b 비교할 두 문자열, c와 find 찾을 것
// 반환 : 글자 수, 결과의 주소(d), 비교 결과(같으면 0), 찾은 위치(없으면 NULL). ~0ULL은 모든 비트가 1 = 길이 제한 없음이다
// [비트] ~0ULL은 64비트가 모두 1인 가장 큰 수 = 글자 수를 제한하지 않는다
#define NT_STRING_FUNCTIONS( T, U, len, nlen, cpy, ncpy, cat, ncat, cmp, ncmp, icmp, nicmp, chr, rchr, str ) \
static SIZE_T NTAPI dk_##len( const T* s ) { SIZE_T n = 0; while( s[ n ] ) n++; return n; } \
static SIZE_T NTAPI dk_##nlen( const T* s, SIZE_T max ) { SIZE_T n = 0; while( n < max && s[ n ] ) n++; return n; } \
static T* NTAPI dk_##cpy( T* d, const T* s ) { SIZE_T i = 0; do d[ i ] = s[ i ]; while( s[ i++ ] ); return d; } \
static T* NTAPI dk_##ncpy( T* d, const T* s, SIZE_T n ) { SIZE_T i = 0; for( ; i < n && s[ i ] ; i++ ) d[ i ] = s[ i ]; for( ; i < n ; i++ ) d[ i ] = 0; return d; } \
static T* NTAPI dk_##cat( T* d, const T* s ) { dk_##cpy( d + dk_##len( d ), s ); return d; } \
static T* NTAPI dk_##ncat( T* d, const T* s, SIZE_T n ) { T* p = d + dk_##len( d ); while( n-- && *s ) *p++ = *s++; *p = 0; return d; } \
static int NTAPI dk_##ncmp( const T* a, const T* b, SIZE_T n ) { for( ; n ; a++, b++, n-- ) { if( *a != *b ) return ( int )( U )*a - ( int )( U )*b; if( !*a ) break; } return 0; } \
static int NTAPI dk_##cmp( const T* a, const T* b ) { return dk_##ncmp( a, b, ~0ULL ); } \
static int NTAPI dk_##nicmp( const T* a, const T* b, SIZE_T n ) { for( ; n ; a++, b++, n-- ) { int x = NT_LOWER( ( U )*a ), y = NT_LOWER( ( U )*b ); if( x != y ) return x - y; if( !x ) break; } return 0; } \
static int NTAPI dk_##icmp( const T* a, const T* b ) { return dk_##nicmp( a, b, ~0ULL ); } \
static T* NTAPI dk_##chr( const T* s, int c ) { for( ; ; s++ ) { if( *s == ( T )c ) return ( T* )s; if( !*s ) return NULL; } } \
static T* NTAPI dk_##rchr( const T* s, int c ) { const T* last = NULL; for( ; ; s++ ) { if( *s == ( T )c ) last = s; if( !*s ) return ( T* )last; } } \
static T* NTAPI dk_##str( const T* s, const T* find ) { SIZE_T n = dk_##len( find ); for( ; ; s++ ) { if( dk_##ncmp( s, find, n ) == 0 ) return ( T* )s; if( !*s ) return NULL; } }

// 1바이트 글자(char)용 함수 dk_strlen() … dk_strstr()과, 2바이트 글자(WCHAR)용 함수 dk_wcslen() … dk_wcsstr()를 만든다
NT_STRING_FUNCTIONS( char, BYTE, strlen, strnlen, strcpy, strncpy, strcat, strncat, strcmp, strncmp, _stricmp, _strnicmp, strchr, strrchr, strstr )
NT_STRING_FUNCTIONS( WCHAR, WCHAR, wcslen, wcsnlen, wcscpy, wcsncpy, wcscat, wcsncat, wcscmp, wcsncmp, _wcsicmp, _wcsnicmp, wcschr, wcsrchr, wcsstr )

// 안전한 복사 함수를 만드는 매크로. d 결과, size d의 크기(글자 수), s 원본. 반환 0 성공, 22 잘못된 인자, 34 자리가 모자람(d는 빈 문자열이 된다)
#define NT_SAFE_COPY( name, T, copy, length ) \
static int NTAPI dk_##name( T* d, SIZE_T size, const T* s ) \
{ if( !d || !size ) return 22; if( !s || length( s ) >= size ) { d[ 0 ] = 0; return 34; } copy( d, s ); return 0; }
// 안전한 붙이기 함수를 만드는 매크로. d 뒤에 붙일 문자열, size d의 크기(글자 수), s 붙일 것. 반환 0 성공, 34 자리가 모자람
#define NT_SAFE_CAT( name, T, cat, length ) \
static int NTAPI dk_##name( T* d, SIZE_T size, const T* s ) \
{ if( !d || !size || !s || length( d ) + length( s ) >= size ) return 34; cat( d, s ); return 0; }
// 안전한 n글자 복사 함수를 만드는 매크로. n이 모두 1(_TRUNCATE)이면 들어가는 만큼만 복사한다. 반환 0 성공, 22 잘못된 인자, 34 자리가 모자람
#define NT_SAFE_NCOPY( name, T, ncat, length ) \
static int NTAPI dk_##name( T* d, SIZE_T size, const T* s, SIZE_T n ) \
{ SIZE_T want = length( s ); if( !d || !size ) return 22; d[ 0 ] = 0; if( n == ~0ULL ) n = size - 1; if( MIN( want, n ) >= size ) return 34; ncat( d, s, n ); return 0; }
NT_SAFE_COPY( strcpy_s, char, dk_strcpy, dk_strlen )
NT_SAFE_COPY( wcscpy_s, WCHAR, dk_wcscpy, dk_wcslen )
NT_SAFE_CAT( strcat_s, char, dk_strcat, dk_strlen )
NT_SAFE_CAT( wcscat_s, WCHAR, dk_wcscat, dk_wcslen )
NT_SAFE_NCOPY( strncpy_s, char, dk_strncat, dk_strlen )
NT_SAFE_NCOPY( wcsncpy_s, WCHAR, dk_wcsncat, dk_wcslen )

/**
 *  두 메모리 비교하기
 *
 *  입력   : a (const void*) - 첫 번째 메모리
 *           b (const void*) - 두 번째 메모리
 *           n (SIZE_T) - 바이트 수
 *  반환   : int - 같으면 0, 아니면 처음 다른 바이트의 차이
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_memcmp()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_RtlEqualString()
 */
static int NTAPI dk_memcmp( const void* a, const void* b, SIZE_T n )
{
    const BYTE *x = ( const BYTE* )a, *y = ( const BYTE* )b;
    for( ; n ; n--, x++, y++ ) if( *x != *y ) return *x - *y;
    return 0;
}
/**
 *  메모리에서 바이트 하나 찾기
 *
 *  입력   : s (const void*) - 메모리
 *           c (int) - 찾을 바이트
 *           n (SIZE_T) - 바이트 수
 *  반환   : PVOID - 찾은 위치. 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_memchr()
 *  등록된 표 : gs_exports
 */
static PVOID NTAPI dk_memchr( const void* s, int c, SIZE_T n )
{
    for( const BYTE* p = ( const BYTE* )s ; n ; n--, p++ ) if( *p == ( BYTE )c ) return ( PVOID )p;
    return NULL;
}
/**
 *  크기를 확인하고 메모리 복사하기
 *
 *  입력   : size (SIZE_T) - d의 크기
 *           s (const void*) - 원본
 *           n (SIZE_T) - 바이트 수
 *  출력   : d (void*) - 결과
 *  반환   : int - 0 성공, 34 자리가 모자람
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_memcpy_s()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_memcpy()
 */
static int NTAPI dk_memcpy_s( void* d, SIZE_T size, const void* s, SIZE_T n ) { if( n > size ) return 34; dk_memcpy( d, s, n ); return 0; }
/**
 *  두 메모리가 앞에서부터 몇 바이트 같은지 세기
 *
 *  입력   : a (const void*) - 첫 번째 메모리
 *           b (const void*) - 두 번째 메모리
 *           n (SIZE_T) - 바이트 수
 *  반환   : SIZE_T - 같은 바이트 수
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlCompareMemory()
 *  등록된 표 : gs_exports
 */
static SIZE_T NTAPI dk_RtlCompareMemory( const void* a, const void* b, SIZE_T n )
{
    SIZE_T i = 0;
    while( i < n && ( ( const BYTE* )a )[ i ] == ( ( const BYTE* )b )[ i ] ) i++;
    return i;
}
/**
 *  메모리 복사하기
 *
 *  입력   : s (const void*) - 원본
 *           n (SIZE_T) - 바이트 수
 *  출력   : d (void*) - 결과
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlCopyMemory()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_memcpy()
 */
static void NTAPI dk_RtlCopyMemory( void* d, const void* s, SIZE_T n ) { dk_memcpy( d, s, n ); }
/**
 *  메모리를 0으로 채우기
 *
 *  입력   : n (SIZE_T) - 바이트 수
 *  출력   : d (void*) - 메모리
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlZeroMemory()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_memset()
 */
static void NTAPI dk_RtlZeroMemory( void* d, SIZE_T n ) { dk_memset( d, 0, n ); }
/**
 *  메모리를 한 값으로 채우기
 *
 *  입력   : n (SIZE_T) - 바이트 수
 *           v (int) - 채울 값
 *  출력   : d (void*) - 메모리
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlFillMemory()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_memset()
 */
static void NTAPI dk_RtlFillMemory( void* d, SIZE_T n, int v ) { dk_memset( d, v, n ); }

/**
 *  소문자를 대문자로 바꾸기
 *
 *  입력   : c (int) - 글자
 *  반환   : int - 바꾼 글자
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_toupper()
 *  등록된 표 : gs_exports
 */
static int NTAPI dk_toupper( int c ) { return NT_UPPER( c ); }
/**
 *  대문자를 소문자로 바꾸기
 *
 *  입력   : c (int) - 글자
 *  반환   : int - 바꾼 글자
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_tolower()
 *  등록된 표 : gs_exports
 */
static int NTAPI dk_tolower( int c ) { return NT_LOWER( c ); }
/**
 *  숫자인지 확인
 *
 *  입력   : c (int) - 글자
 *  반환   : int - 맞으면 1
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_isdigit()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_isxdigit(), dk_strtoul()
 */
static int NTAPI dk_isdigit( int c ) { return c >= '0' && c <= '9'; }
/**
 *  공백이나 줄바꿈인지 확인
 *
 *  입력   : c (int) - 글자
 *  반환   : int - 맞으면 1
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_isspace()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_strtoul()
 */
static int NTAPI dk_isspace( int c ) { return c == ' ' || ( c >= 9 && c <= 13 ); }
/**
 *  16진수 글자인지 확인
 *
 *  입력   : c (int) - 글자
 *  반환   : int - 맞으면 1
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_isxdigit()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_isdigit()
 */
static int NTAPI dk_isxdigit( int c ) { return dk_isdigit( c ) || ( NT_LOWER( c ) >= 'a' && NT_LOWER( c ) <= 'f' ); }
/**
 *  화면에 보이는 글자인지 확인
 *
 *  입력   : c (int) - 글자
 *  반환   : int - 맞으면 1
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_isprint()
 *  등록된 표 : gs_exports
 */
static int NTAPI dk_isprint( int c ) { return c >= 32 && c < 127; }
/**
 *  소문자를 대문자로 바꾸기(2바이트 글자)
 *
 *  입력   : c (WCHAR) - 글자
 *  반환   : WCHAR - 바꾼 글자
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_towupper()
 *  등록된 표 : gs_exports
 */
static WCHAR NTAPI dk_towupper( WCHAR c ) { return ( WCHAR )NT_UPPER( c ); }
/**
 *  대문자를 소문자로 바꾸기(2바이트 글자)
 *
 *  입력   : c (WCHAR) - 글자
 *  반환   : WCHAR - 바꾼 글자
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_towlower()
 *  등록된 표 : gs_exports
 */
static WCHAR NTAPI dk_towlower( WCHAR c ) { return ( WCHAR )NT_LOWER( c ); }

/**
 *  글자를 숫자로 바꾸기
 *
 *  입력   : s (const char*) - 글자. 앞의 공백과 부호를 읽는다
 *           base (int) - 진법. 0이면 0x는 16진수, 0은 8진수, 아니면 10진수
 *  출력   : end (char**) - 숫자가 끝난 위치(NULL 가능)
 *  반환   : ULONG - 숫자
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_strtoul()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_atoi(), dk_RtlUnicodeStringToInteger(), dk_ZwQueryValueKey()
 *  호출하는 함수 : dk_isspace(), dk_isdigit()
 */
static ULONG NTAPI dk_strtoul( const char* s, char** end, int base )
{
    ULONG v = 0;
    BOOL negative = FALSE;
    while( dk_isspace( ( BYTE )*s ) ) s++;
    if( *s == '-' || *s == '+' ) negative = ( *s++ == '-' ) ? TRUE : FALSE;
    if( ( base == 0 || base == 16 ) && s[ 0 ] == '0' && NT_LOWER( s[ 1 ] ) == 'x' ) { s += 2; base = 16; }
    if( base == 0 ) base = ( *s == '0' ) ? 8 : 10;
    for( ; ; s++ )
    {
        int c = NT_LOWER( *s ), digit = dk_isdigit( c ) ? c - '0' : c >= 'a' && c <= 'z' ? c - 'a' + 10 : 99;
        if( digit >= base ) break;
        v = v * ( ULONG )base + ( ULONG )digit;
    }
    if( end ) *end = ( char* )s;
    return negative ? 0u - v : v;
}
/**
 *  글자를 10진수로 바꾸기
 *
 *  입력   : s (const char*) - 글자
 *  반환   : int - 숫자
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_atoi()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_strtoul()
 */
static int NTAPI dk_atoi( const char* s ) { return ( int )dk_strtoul( s, NULL, 10 ); }

/* Windows의 서식 (%wZ, %ws, %S, %I64x...). 넓은 문자열과 좁은 문자열이 함께 쓴다. 필요한 길이를 돌려준다 */
typedef struct { void* out; SIZE_T capacity, length; BOOL wide; } NT_OUTPUT;

/**
 *  결과에 글자 하나 더하기. 자리가 없으면 길이만 센다
 *
 *  입력   : o (NT_OUTPUT*) - 글자를 모으는 곳
 *           c (WCHAR) - 글자
 *  출력   : o (NT_OUTPUT*) - 글자를 모으는 곳
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk__vsnprintf() → nt_vprint() → nt_put()
 *  호출하는 곳 : nt_format(), nt_vprint()
 */
static void nt_put( NT_OUTPUT* o, WCHAR c )
{
    if( o->length < o->capacity )
    {
        if( o->wide ) ( ( WCHAR* )o->out )[ o->length ] = c;
        else          ( ( char* )o->out )[ o->length ] = ( char )c;
    }
    o->length++;
}

/**
 *  글자 하나 읽기(1바이트나 2바이트)
 *
 *  입력   : format (const void*) - 글자들
 *           wide (BOOL) - 2바이트 글자이면 TRUE
 *           i (SIZE_T) - 순서
 *  반환   : WCHAR - 글자
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk__vsnprintf() → nt_vprint() → nt_format() → nt_get()
 *  호출하는 곳 : nt_format()
 */
static WCHAR nt_get( const void* format, BOOL wide, SIZE_T i ) { return wide ? ( ( const WCHAR* )format )[ i ] : ( ( const BYTE* )format )[ i ]; }

/**
 *  서식에 값을 넣어 글자로 만들기(sprintf 계열이 모두 쓴다)
 *
 *  기능   : "%[옵션][너비][.정밀도][크기]종류"를 차례로 읽는다. 옵션 - 0 + 공백 #, 크기 h l ll w I64 I32 z, 종류 c s d i u x X o p와 Windows의
 *           %Z(UNICODE_STRING이나 ANSI_STRING), %S(반대쪽 글자)를 안다. 모르는 종류는 그 글자를 그대로 쓴다.
 *  입력   : o (NT_OUTPUT*) - 글자를 모으는 곳
 *           format (const void*) - 서식 글자
 *           ap (NT_ARGS) - 서식에 넣을 값들
 *  출력   : o (NT_OUTPUT*) - 글자를 모으는 곳
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk__vsnprintf() → nt_vprint() → nt_format()
 *  호출하는 곳 : nt_vprint()
 *  호출하는 함수 : nt_get(), nt_put()
 */
static void nt_format( NT_OUTPUT* o, const void* format, NT_ARGS ap )
{
    BOOL wide = o->wide;
    for( SIZE_T i = 0 ; nt_get( format, wide, i ) ; i++ )
    {
        WCHAR c = nt_get( format, wide, i );
        if( c != '%' ) { nt_put( o, c ); continue; }
        BOOL left = FALSE, zero = FALSE, plus = FALSE, space = FALSE, alternate = FALSE, big = FALSE, isWide = FALSE, isNarrow = FALSE;
        int width = 0, precision = -1;
        for( i++ ; ; i++ )
        {
            c = nt_get( format, wide, i );
            if( c == '-' ) left = TRUE; else if( c == '0' ) zero = TRUE; else if( c == '+' ) plus = TRUE;
            else if( c == ' ' ) space = TRUE; else if( c == '#' ) alternate = TRUE; else break;
        }
        if( c == '*' )
        {
            width = __builtin_va_arg( ap, int );
            if( width < 0 ) { left = TRUE; width = -width; }
            c = nt_get( format, wide, ++i );
        }
        else for( ; c >= '0' && c <= '9' ; c = nt_get( format, wide, ++i ) ) width = width * 10 + c - '0';
        if( c == '.' )
        {
            precision = 0;
            c = nt_get( format, wide, ++i );
            if( c == '*' ) { precision = __builtin_va_arg( ap, int ); c = nt_get( format, wide, ++i ); }
            else for( ; c >= '0' && c <= '9' ; c = nt_get( format, wide, ++i ) ) precision = precision * 10 + c - '0';
        }
        for( ; ; c = nt_get( format, wide, ++i ) )
        {
            if( c == 'l' || c == 'w' ) { if( nt_get( format, wide, i + 1 ) == 'l' ) { big = TRUE; i++; } isWide = TRUE; }
            else if( c == 'h' ) isNarrow = TRUE;
            else if( c == 'z' || c == 'j' || c == 't' ) big = TRUE;
            else if( c == 'I' )
            {
                WCHAR a = nt_get( format, wide, i + 1 ), b = nt_get( format, wide, i + 2 );
                if( a == '3' && b == '2' ) i += 2;
                else { big = TRUE; if( a == '6' && b == '4' ) i += 2; }
            }
            else break;
        }
        if( !c ) break;

        char number[ 72 ], sign = 0;
        const void* text = number;
        BOOL textWide = FALSE;
        SIZE_T length = 0;
        switch( c )
        {
        case 'c': case 'C':
            number[ 0 ] = ( char )__builtin_va_arg( ap, int );
            length = 1;
            zero = FALSE;
            break;
        case 's': case 'S':
            textWide = isWide ? TRUE : isNarrow ? FALSE : ( c == 's' ) ? wide : !wide;
            text = __builtin_va_arg( ap, const void* );
            if( !text ) { text = "(null)"; textWide = FALSE; }
            while( ( precision < 0 || length < ( SIZE_T )precision ) && nt_get( text, textWide, length ) ) length++;
            zero = FALSE;
            break;
        case 'Z':
        {
            const UNICODE_STRING* s = __builtin_va_arg( ap, const UNICODE_STRING* );
            textWide = isWide;
            text = ( s && s->Buffer ) ? ( const void* )s->Buffer : "(null)";
            if( !s || !s->Buffer ) { textWide = FALSE; length = 6; }
            else length = isWide ? s->Length / 2 : s->Length;
            zero = FALSE;
            break;
        }
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'p':
        {
            QWORD v;
            int base = ( c == 'x' || c == 'X' || c == 'p' ) ? 16 : c == 'o' ? 8 : 10, n = 0;
            const char* digits = ( c == 'x' ) ? "0123456789abcdef" : "0123456789ABCDEF";
            if( c == 'p' ) { big = TRUE; precision = 16; }
            if( c == 'd' || c == 'i' )
            {
                LONGLONG s = big ? __builtin_va_arg( ap, LONGLONG ) : ( LONGLONG )__builtin_va_arg( ap, int );
                sign = s < 0 ? '-' : plus ? '+' : space ? ' ' : 0;
                v = s < 0 ? 0 - ( QWORD )s : ( QWORD )s;
            }
            else v = big ? __builtin_va_arg( ap, QWORD ) : ( QWORD )__builtin_va_arg( ap, unsigned int );
            BOOL prefix = ( alternate && v && base == 16 ) ? TRUE : FALSE;
            char reversed[ 72 ];
            for( ; v || n == 0 ; v /= ( QWORD )base ) reversed[ n++ ] = digits[ v % ( QWORD )base ];
            while( n < precision && n < 60 ) reversed[ n++ ] = '0';
            if( zero && !left && precision < 0 ) while( n < width - ( sign ? 1 : 0 ) - ( prefix ? 2 : 0 ) && n < 60 ) reversed[ n++ ] = '0';
            if( prefix ) { reversed[ n++ ] = 'x'; reversed[ n++ ] = '0'; }
            if( sign ) reversed[ n++ ] = sign;
            while( n ) number[ length++ ] = reversed[ --n ];
            zero = FALSE;
            break;
        }
        default:
            number[ 0 ] = ( char )c;                    // %%
            length = 1;
        }
        int pad = width - ( int )length;
        if( !left ) while( pad-- > 0 ) nt_put( o, zero ? '0' : ' ' );
        for( SIZE_T k = 0 ; k < length ; k++ ) nt_put( o, nt_get( text, textWide, k ) );
        if( left ) while( pad-- > 0 ) nt_put( o, ' ' );
    }
}

/**
 *  서식 글자를 만들고 _vsnprintf처럼 답하기
 *
 *  입력   : count (SIZE_T) - out의 글자 수
 *           wide (BOOL) - 2바이트 글자이면 TRUE
 *           format (const void*) - 서식 글자
 *           ap (NT_ARGS) - 서식에 넣을 값들
 *  출력   : out (void*) - 결과
 *  반환   : int - 글자 수. 꼭 맞으면 끝의 0이 없고, 잘렸으면 -1
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk__vsnprintf() → nt_vprint()
 *  호출하는 곳 : nt_vprint_s(), dk__vsnprintf(), dk__vsnwprintf(), dk_vsprintf()
 *  호출하는 함수 : nt_format(), nt_put()
 */
static int nt_vprint( void* out, SIZE_T count, BOOL wide, const void* format, NT_ARGS ap )
{
    NT_OUTPUT o = { out, count, 0, wide };
    nt_format( &o, format, ap );
    SIZE_T length = o.length;
    if( length < count ) { nt_put( &o, 0 ); return ( int )length; }
    return length == count ? ( int )length : -1;        // 잘렸다: 끝 표시가 없다
}

/**
 *  서식 글자를 만들고 늘 끝에 0 넣기
 *
 *  입력   : size (SIZE_T) - out의 글자 수
 *           wide (BOOL) - 2바이트 글자이면 TRUE
 *           format (const void*) - 서식 글자
 *           ap (NT_ARGS) - 서식에 넣을 값들
 *  출력   : out (void*) - 결과
 *  반환   : int - 글자 수. 잘렸으면 -1
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_vsprintf_s() → nt_vprint_s()
 *  호출하는 곳 : dk_vsprintf_s(), dk_vswprintf_s(), dk__vsnprintf_s(), dk__vsnwprintf_s(), nt_debug_print()
 *  호출하는 함수 : nt_vprint()
 */
static int nt_vprint_s( void* out, SIZE_T size, BOOL wide, const void* format, NT_ARGS ap )
{
    int n = size ? nt_vprint( out, size, wide, format, ap ) : -1;
    if( size && ( n < 0 || ( SIZE_T )n >= size ) )
    {
        if( wide ) ( ( WCHAR* )out )[ size - 1 ] = 0; else ( ( char* )out )[ size - 1 ] = 0;
        n = -1;
    }
    return n;
}

// 값의 수가 정해지지 않은 서식 함수를 만드는 매크로. 값들을 모아(va_start) call에 적힌 함수에 넘기고 그 결과를 돌려준다
#define NT_PRINT( name, T, wide, params, call ) \
static int NTAPI dk_##name params { NT_ARGS ap; __builtin_ms_va_start( ap, format ); int n = call; __builtin_ms_va_end( ap ); return n; }
/**
 *  서식 글자 만들기(1바이트 글자)
 *
 *  입력   : count (SIZE_T) - out의 글자 수
 *           format (const char*) - 서식 글자
 *           ap (NT_ARGS) - 서식에 넣을 값들
 *  출력   : out (char*) - 결과
 *  반환   : int - 글자 수. 잘렸으면 -1
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk__vsnprintf()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_vprint()
 */
static int NTAPI dk__vsnprintf( char* out, SIZE_T count, const char* format, NT_ARGS ap ) { return nt_vprint( out, count, FALSE, format, ap ); }
/**
 *  서식 글자 만들기(2바이트 글자)
 *
 *  입력   : count (SIZE_T) - out의 글자 수
 *           format (const WCHAR*) - 서식 글자
 *           ap (NT_ARGS) - 서식에 넣을 값들
 *  출력   : out (WCHAR*) - 결과
 *  반환   : int - 글자 수. 잘렸으면 -1
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk__vsnwprintf()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_vprint()
 */
static int NTAPI dk__vsnwprintf( WCHAR* out, SIZE_T count, const WCHAR* format, NT_ARGS ap ) { return nt_vprint( out, count, TRUE, format, ap ); }
/**
 *  서식 글자 만들기(크기를 확인하지 않는 옛 함수)
 *
 *  입력   : format (const char*) - 서식 글자
 *           ap (NT_ARGS) - 서식에 넣을 값들
 *  출력   : out (char*) - 결과
 *  반환   : int - 글자 수
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_vsprintf()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_vprint()
 */
static int NTAPI dk_vsprintf( char* out, const char* format, NT_ARGS ap ) { return nt_vprint( out, 0x7FFFFFFF, FALSE, format, ap ); }
/**
 *  서식 글자 만들기(늘 0으로 끝냄, 1바이트 글자)
 *
 *  입력   : size (SIZE_T) - out의 글자 수
 *           format (const char*) - 서식 글자
 *           ap (NT_ARGS) - 서식에 넣을 값들
 *  출력   : out (char*) - 결과
 *  반환   : int - 글자 수. 잘렸으면 -1
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_vsprintf_s()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_vprint_s()
 */
static int NTAPI dk_vsprintf_s( char* out, SIZE_T size, const char* format, NT_ARGS ap ) { return nt_vprint_s( out, size, FALSE, format, ap ); }
/**
 *  서식 글자 만들기(늘 0으로 끝냄, 2바이트 글자)
 *
 *  입력   : size (SIZE_T) - out의 글자 수
 *           format (const WCHAR*) - 서식 글자
 *           ap (NT_ARGS) - 서식에 넣을 값들
 *  출력   : out (WCHAR*) - 결과
 *  반환   : int - 글자 수. 잘렸으면 -1
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_vswprintf_s()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_vprint_s()
 */
static int NTAPI dk_vswprintf_s( WCHAR* out, SIZE_T size, const WCHAR* format, NT_ARGS ap ) { return nt_vprint_s( out, size, TRUE, format, ap ); }
/**
 *  서식 글자를 count까지 만들기(늘 0으로 끝냄, 1바이트 글자)
 *
 *  입력   : size (SIZE_T) - out의 글자 수
 *           count (SIZE_T) - 쓸 글자 수
 *           format (const char*) - 서식 글자
 *           ap (NT_ARGS) - 서식에 넣을 값들
 *  출력   : out (char*) - 결과
 *  반환   : int - 글자 수. 잘렸으면 -1
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk__vsnprintf_s()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_vprint_s()
 */
static int NTAPI dk__vsnprintf_s( char* out, SIZE_T size, SIZE_T count, const char* format, NT_ARGS ap ) { return nt_vprint_s( out, count < size ? count + 1 : size, FALSE, format, ap ); }
/**
 *  서식 글자를 count까지 만들기(늘 0으로 끝냄, 2바이트 글자)
 *
 *  입력   : size (SIZE_T) - out의 글자 수
 *           count (SIZE_T) - 쓸 글자 수
 *           format (const WCHAR*) - 서식 글자
 *           ap (NT_ARGS) - 서식에 넣을 값들
 *  출력   : out (WCHAR*) - 결과
 *  반환   : int - 글자 수. 잘렸으면 -1
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk__vsnwprintf_s()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_vprint_s()
 */
static int NTAPI dk__vsnwprintf_s( WCHAR* out, SIZE_T size, SIZE_T count, const WCHAR* format, NT_ARGS ap ) { return nt_vprint_s( out, count < size ? count + 1 : size, TRUE, format, ap ); }
// out 결과, count와 size 결과의 크기(글자 수), format 서식, … 넣을 값들. 이름에 _s가 붙은 것은 늘 끝에 0을 넣고, w가 든 것은 2바이트 글자다
NT_PRINT( sprintf, char, FALSE, ( char* out, const char* format, ... ), nt_vprint( out, 0x7FFFFFFF, FALSE, format, ap ) )
NT_PRINT( _snprintf, char, FALSE, ( char* out, SIZE_T count, const char* format, ... ), nt_vprint( out, count, FALSE, format, ap ) )
NT_PRINT( sprintf_s, char, FALSE, ( char* out, SIZE_T size, const char* format, ... ), nt_vprint_s( out, size, FALSE, format, ap ) )
NT_PRINT( _snprintf_s, char, FALSE, ( char* out, SIZE_T size, SIZE_T count, const char* format, ... ), nt_vprint_s( out, count < size ? count + 1 : size, FALSE, format, ap ) )
NT_PRINT( swprintf, WCHAR, TRUE, ( WCHAR* out, const WCHAR* format, ... ), nt_vprint( out, 0x3FFFFFFF, TRUE, format, ap ) )
NT_PRINT( _snwprintf, WCHAR, TRUE, ( WCHAR* out, SIZE_T count, const WCHAR* format, ... ), nt_vprint( out, count, TRUE, format, ap ) )
NT_PRINT( swprintf_s, WCHAR, TRUE, ( WCHAR* out, SIZE_T size, const WCHAR* format, ... ), nt_vprint_s( out, size, TRUE, format, ap ) )

/**
 *  드라이버가 남기는 글을 드라이버의 이름과 함께 로그에 적기
 *
 *  입력   : caller (QWORD) - 부른 코드의 주소(어느 드라이버인지 찾는다)
 *           format (const char*) - 서식 글자
 *           ap (NT_ARGS) - 서식에 넣을 값들
 *  반환   : ULONG - 0
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_DbgPrint() → nt_debug_print()
 *  호출하는 곳 : dk_DbgPrint(), dk_DbgPrintEx(), dk_vDbgPrintEx()
 *  호출하는 함수 : dk_image_from_address(), nt_vprint_s(), strlen(), DebugLog_Write()
 */
static ULONG nt_debug_print( QWORD caller, const char* format, NT_ARGS ap )
{
    char text[ 256 ];
    DRIVER_IMAGE* image = dk_image_from_address( caller );
    nt_vprint_s( text, sizeof( text ), FALSE, format, ap );
    int n = ( int )strlen( text );
    while( n > 0 && ( text[ n - 1 ] == '\n' || text[ n - 1 ] == '\r' ) ) text[ --n ] = '\0';
    DebugLog_Write( "DRIVER", "%s: %s", image ? image->name : "?", text );
    return 0;
}
/**
 *  드라이버의 디버그 글 남기기
 *
 *  입력   : format (const char*) - 서식 글자
 *           ... (가변 인자) - 서식에 넣을 값들
 *  반환   : ULONG - 0
 *  콜스택 : 드라이버 → DbgPrint → dk_DbgPrint() → nt_debug_print() → DebugLog_Write() → JGOSDBG.LOG
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_debug_print()
 */
static ULONG NTAPI dk_DbgPrint( const char* format, ... )
{
    NT_ARGS ap;
    __builtin_ms_va_start( ap, format );
    ULONG result = nt_debug_print( ( QWORD )__builtin_return_address( 0 ), format, ap );
    __builtin_ms_va_end( ap );
    return result;
}
/**
 *  중요도가 있는 디버그 글 남기기. 오류와 경고만 남긴다
 *
 *  입력   : component (ULONG) - 보낸 부분
 *           level (ULONG) - 중요도(0 오류, 1 경고, 2 안내, 3 자세히)
 *           format (const char*) - 서식 글자
 *           ... (가변 인자) - 서식에 넣을 값들
 *  반환   : ULONG - 0
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_DbgPrintEx()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_debug_print()
 */
static ULONG NTAPI dk_DbgPrintEx( ULONG component, ULONG level, const char* format, ... )
{
    NT_ARGS ap;
    ( void )component;
    // [비트] 아래 5비트가 중요도다. 0 오류, 1 경고만 남긴다
    if( ( level & 31 ) > 1 && level < 32 ) return 0;    // 오류와 경고만 남긴다
    __builtin_ms_va_start( ap, format );
    ULONG result = nt_debug_print( ( QWORD )__builtin_return_address( 0 ), format, ap );
    __builtin_ms_va_end( ap );
    return result;
}
/**
 *  중요도가 있는 디버그 글 남기기(값들을 묶어 받는 것)
 *
 *  입력   : component (ULONG) - 보낸 부분
 *           level (ULONG) - 중요도(0 오류, 1 경고, 2 안내, 3 자세히)
 *           format (const char*) - 서식 글자
 *           ap (NT_ARGS) - 서식에 넣을 값들
 *  반환   : ULONG - 0
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_vDbgPrintEx()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_debug_print()
 */
static ULONG NTAPI dk_vDbgPrintEx( ULONG component, ULONG level, const char* format, NT_ARGS ap )
{
    ( void )component;
    // [비트] 아래 5비트가 중요도다. 0 오류, 1 경고만 남긴다
    return ( ( level & 31 ) > 1 && level < 32 ) ? 0 : nt_debug_print( ( QWORD )__builtin_return_address( 0 ), format, ap );
}

/**
 *  길이를 재어 문자열 구조체 채우기(2바이트 글자)
 *
 *  입력   : text (const WCHAR*) - 글자
 *  출력   : s (UNICODE_STRING*) - 문자열 구조체
 *  반환   : NTSTATUS - 0(STATUS_SUCCESS)이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlInitUnicodeStringEx()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_RtlInitUnicodeString()
 */
static NTSTATUS NTAPI dk_RtlInitUnicodeStringEx( UNICODE_STRING* s, const WCHAR* text ) { dk_RtlInitUnicodeString( s, text ); return STATUS_SUCCESS; }
/**
 *  길이를 재어 문자열 구조체 채우기(1바이트 글자)
 *
 *  입력   : text (const char*) - 글자(NULL 가능)
 *  출력   : s (ANSI_STRING*) - 문자열 구조체
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlInitAnsiString()
 *  등록된 표 : gs_exports
 */
static void NTAPI dk_RtlInitAnsiString( ANSI_STRING* s, const char* text )
{
    s->Length = ( USHORT )( text ? dk_strlen( text ) : 0 );
    s->MaximumLength = ( USHORT )( text ? s->Length + 1 : 0 );
    s->Buffer = ( char* )text;
}
/**
 *  문자열 복사하기. 자리만큼만 복사한다
 *
 *  입력   : d (UNICODE_STRING*) - 결과 문자열
 *           s (const UNICODE_STRING*) - 원본(NULL이면 빈 문자열)
 *  출력   : d (UNICODE_STRING*) - 결과 문자열
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlCopyUnicodeString()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_memcpy()
 */
static void NTAPI dk_RtlCopyUnicodeString( UNICODE_STRING* d, const UNICODE_STRING* s )
{
    d->Length = s ? MIN( s->Length, d->MaximumLength ) : 0;
    if( s ) dk_memcpy( d->Buffer, s->Buffer, d->Length );
    if( d->Length + 2 <= d->MaximumLength ) d->Buffer[ d->Length / 2 ] = 0;
}
/**
 *  문자열 뒤에 붙이기의 공통 부분
 *
 *  입력   : d (UNICODE_STRING*) - 결과 문자열
 *           text (const WCHAR*) - 붙일 글자
 *           bytes (SIZE_T) - 바이트 수
 *  출력   : d (UNICODE_STRING*) - 결과 문자열
 *  반환   : NTSTATUS - 0 성공, STATUS_BUFFER_TOO_SMALL 자리가 모자람
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlAppendUnicodeToString() → nt_append()
 *  호출하는 곳 : dk_RtlAppendUnicodeToString(), dk_RtlAppendUnicodeStringToString(), dk_RtlIntegerToUnicodeString()
 *  호출하는 함수 : dk_memcpy()
 */
static NTSTATUS nt_append( UNICODE_STRING* d, const WCHAR* text, SIZE_T bytes )
{
    if( d->Length + bytes > d->MaximumLength ) return STATUS_BUFFER_TOO_SMALL;
    dk_memcpy( ( BYTE* )d->Buffer + d->Length, text, bytes );
    d->Length = ( USHORT )( d->Length + bytes );
    if( d->Length + 2 <= d->MaximumLength ) d->Buffer[ d->Length / 2 ] = 0;
    return STATUS_SUCCESS;
}
/**
 *  문자열 뒤에 글자 붙이기
 *
 *  입력   : d (UNICODE_STRING*) - 결과 문자열
 *           text (const WCHAR*) - 붙일 글자(NULL 가능)
 *  출력   : d (UNICODE_STRING*) - 결과 문자열
 *  반환   : NTSTATUS - 0(STATUS_SUCCESS)이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlAppendUnicodeToString()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_append()
 */
static NTSTATUS NTAPI dk_RtlAppendUnicodeToString( UNICODE_STRING* d, const WCHAR* text ) { return text ? nt_append( d, text, dk_wcslen( text ) * 2 ) : STATUS_SUCCESS; }
/**
 *  문자열 뒤에 문자열 붙이기
 *
 *  입력   : d (UNICODE_STRING*) - 결과 문자열
 *           s (const UNICODE_STRING*) - 붙일 문자열
 *  출력   : d (UNICODE_STRING*) - 결과 문자열
 *  반환   : NTSTATUS - 0(STATUS_SUCCESS)이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlAppendUnicodeStringToString()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_append()
 */
static NTSTATUS NTAPI dk_RtlAppendUnicodeStringToString( UNICODE_STRING* d, const UNICODE_STRING* s ) { return nt_append( d, s->Buffer, s->Length ); }
/**
 *  두 문자열 비교하기
 *
 *  입력   : a (const UNICODE_STRING*) - 첫 번째 문자열
 *           b (const UNICODE_STRING*) - 두 번째 문자열
 *           ignoreCase (BOOLEAN) - 대소문자를 구분하지 않을지
 *  반환   : LONG - 같으면 0, a가 앞이면 음수, 뒤이면 양수
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlCompareUnicodeString()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_RtlEqualUnicodeString()
 */
static LONG NTAPI dk_RtlCompareUnicodeString( const UNICODE_STRING* a, const UNICODE_STRING* b, BOOLEAN ignoreCase )
{
    for( int i = 0 ; i < MIN( a->Length, b->Length ) / 2 ; i++ )
    {
        int x = a->Buffer[ i ], y = b->Buffer[ i ];
        if( ignoreCase ) { x = NT_UPPER( x ); y = NT_UPPER( y ); }
        if( x != y ) return x - y;
    }
    return ( LONG )a->Length - b->Length;
}
/**
 *  두 문자열이 같은지 확인
 *
 *  입력   : a (const UNICODE_STRING*) - 첫 번째 문자열
 *           b (const UNICODE_STRING*) - 두 번째 문자열
 *           ignoreCase (BOOLEAN) - 대소문자를 구분하지 않을지
 *  반환   : BOOLEAN - 같으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlEqualUnicodeString()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_RtlCompareUnicodeString()
 */
static BOOLEAN NTAPI dk_RtlEqualUnicodeString( const UNICODE_STRING* a, const UNICODE_STRING* b, BOOLEAN ignoreCase ) { return dk_RtlCompareUnicodeString( a, b, ignoreCase ) == 0; }
/**
 *  두 문자열이 같은지 확인(1바이트 글자)
 *
 *  입력   : a (const ANSI_STRING*) - 첫 번째 문자열
 *           b (const ANSI_STRING*) - 두 번째 문자열
 *           ignoreCase (BOOLEAN) - 대소문자를 구분하지 않을지
 *  반환   : BOOLEAN - 같으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlEqualString()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_memcmp()
 */
static BOOLEAN NTAPI dk_RtlEqualString( const ANSI_STRING* a, const ANSI_STRING* b, BOOLEAN ignoreCase )
{
    return a->Length == b->Length && ( ignoreCase ? dk__strnicmp( a->Buffer, b->Buffer, a->Length ) : dk_memcmp( a->Buffer, b->Buffer, a->Length ) ) == 0;
}
/**
 *  글자 하나를 대문자로 바꾸기
 *
 *  입력   : c (WCHAR) - 글자
 *  반환   : WCHAR - 바꾼 글자
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlUpcaseUnicodeChar()
 *  등록된 표 : gs_exports
 */
static WCHAR NTAPI dk_RtlUpcaseUnicodeChar( WCHAR c ) { return ( WCHAR )NT_UPPER( c ); }
/**
 *  할당한 문자열 돌려주기
 *
 *  입력   : s (UNICODE_STRING*) - 문자열. 비운다
 *  출력   : s (UNICODE_STRING*) - 문자열. 비운다
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlFreeUnicodeString()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : FreeMemory(), memset()
 */
static void NTAPI dk_RtlFreeUnicodeString( UNICODE_STRING* s ) { if( s->Buffer ) FreeMemory( s->Buffer ); memset( s, 0, sizeof( *s ) ); }
/**
 *  문자열을 대문자로 바꿔 복사하기
 *
 *  입력   : d (UNICODE_STRING*) - 결과 문자열
 *           s (const UNICODE_STRING*) - 문자열
 *           allocate (BOOLEAN) - TRUE이면 결과의 메모리도 할당한다
 *  출력   : d (UNICODE_STRING*) - 결과 문자열
 *  반환   : NTSTATUS - 0 성공, STATUS_BUFFER_OVERFLOW 자리가 모자람, STATUS_INSUFFICIENT_RESOURCES 메모리 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlUpcaseUnicodeString()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : AllocateMemory()
 */
static NTSTATUS NTAPI dk_RtlUpcaseUnicodeString( UNICODE_STRING* d, const UNICODE_STRING* s, BOOLEAN allocate )
{
    if( allocate )
    {
        d->MaximumLength = s->Length;
        d->Buffer = ( WCHAR* )AllocateMemory( s->Length + 2 );
        if( !d->Buffer ) return STATUS_INSUFFICIENT_RESOURCES;
    }
    if( s->Length > d->MaximumLength ) return STATUS_BUFFER_OVERFLOW;
    for( int i = 0 ; i < s->Length / 2 ; i++ ) d->Buffer[ i ] = ( WCHAR )NT_UPPER( s->Buffer[ i ] );
    d->Length = s->Length;
    return STATUS_SUCCESS;
}
/**
 *  2바이트 글자를 1바이트 글자로 바꾸기. 바꿀 수 없는 글자는 "?"
 *
 *  입력   : d (ANSI_STRING*) - 결과 문자열
 *           s (const UNICODE_STRING*) - 문자열
 *           allocate (BOOLEAN) - TRUE이면 결과의 메모리도 할당한다
 *  출력   : d (ANSI_STRING*) - 결과 문자열
 *  반환   : NTSTATUS - 0 성공, STATUS_BUFFER_OVERFLOW 잘림, STATUS_INSUFFICIENT_RESOURCES 메모리 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlUnicodeStringToAnsiString()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : AllocateMemory()
 */
static NTSTATUS NTAPI dk_RtlUnicodeStringToAnsiString( ANSI_STRING* d, const UNICODE_STRING* s, BOOLEAN allocate )
{
    int n = s->Length / 2;
    if( allocate )
    {
        d->MaximumLength = ( USHORT )( n + 1 );
        d->Buffer = ( char* )AllocateMemory( n + 1 );
        if( !d->Buffer ) return STATUS_INSUFFICIENT_RESOURCES;
    }
    NTSTATUS status = STATUS_SUCCESS;
    if( n + 1 > d->MaximumLength ) { n = d->MaximumLength - 1; status = STATUS_BUFFER_OVERFLOW; }
    if( n < 0 ) return STATUS_BUFFER_OVERFLOW;
    for( int i = 0 ; i < n ; i++ ) d->Buffer[ i ] = s->Buffer[ i ] < 256 ? ( char )s->Buffer[ i ] : '?';
    d->Buffer[ n ] = '\0';
    d->Length = ( USHORT )n;
    return status;
}
/**
 *  1바이트 글자를 2바이트 글자로 바꾸기
 *
 *  입력   : d (UNICODE_STRING*) - 결과 문자열
 *           s (const ANSI_STRING*) - 원본
 *           allocate (BOOLEAN) - TRUE이면 결과의 메모리도 할당한다
 *  출력   : d (UNICODE_STRING*) - 결과 문자열
 *  반환   : NTSTATUS - 0 성공, STATUS_BUFFER_OVERFLOW 자리가 모자람, STATUS_INSUFFICIENT_RESOURCES 메모리 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlAnsiStringToUnicodeString()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : AllocateMemory()
 */
static NTSTATUS NTAPI dk_RtlAnsiStringToUnicodeString( UNICODE_STRING* d, const ANSI_STRING* s, BOOLEAN allocate )
{
    if( allocate )
    {
        d->MaximumLength = ( USHORT )( s->Length * 2 + 2 );
        d->Buffer = ( WCHAR* )AllocateMemory( d->MaximumLength );
        if( !d->Buffer ) return STATUS_INSUFFICIENT_RESOURCES;
    }
    if( s->Length * 2 + 2 > d->MaximumLength ) return STATUS_BUFFER_OVERFLOW;
    for( int i = 0 ; i < s->Length ; i++ ) d->Buffer[ i ] = ( BYTE )s->Buffer[ i ];
    d->Buffer[ s->Length ] = 0;
    d->Length = ( USHORT )( s->Length * 2 );
    return STATUS_SUCCESS;
}
/**
 *  1바이트 글자로 바꿀 때 필요한 크기 얻기
 *
 *  입력   : s (const UNICODE_STRING*) - 문자열
 *  반환   : ULONG - 바이트 수(끝의 0 포함)
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlxUnicodeStringToAnsiSize()
 *  등록된 표 : gs_exports
 */
static ULONG NTAPI dk_RtlxUnicodeStringToAnsiSize( const UNICODE_STRING* s ) { return s->Length / 2 + 1; }
/**
 *  2바이트 글자로 바꿀 때 필요한 크기 얻기
 *
 *  입력   : s (const ANSI_STRING*) - 문자열
 *  반환   : ULONG - 바이트 수(끝의 0 포함)
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlxAnsiStringToUnicodeSize()
 *  등록된 표 : gs_exports
 */
static ULONG NTAPI dk_RtlxAnsiStringToUnicodeSize( const ANSI_STRING* s ) { return ( ULONG )s->Length * 2 + 2; }
/**
 *  숫자를 글자로 바꾸기
 *
 *  입력   : value (ULONG) - 숫자
 *           base (ULONG) - 진법(2, 8, 10, 16. 0이면 10)
 *           d (UNICODE_STRING*) - 결과 문자열
 *  출력   : d (UNICODE_STRING*) - 결과 문자열
 *  반환   : NTSTATUS - 0 성공, STATUS_INVALID_PARAMETER 모르는 진법, STATUS_BUFFER_OVERFLOW 자리가 모자람
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlIntegerToUnicodeString()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_append()
 */
static NTSTATUS NTAPI dk_RtlIntegerToUnicodeString( ULONG value, ULONG base, UNICODE_STRING* d )
{
    WCHAR reversed[ 33 ], text[ 33 ];
    int n = 0, k = 0;
    if( base == 0 ) base = 10;
    if( base != 2 && base != 8 && base != 10 && base != 16 ) return STATUS_INVALID_PARAMETER;
    for( ; value || n == 0 ; value /= base ) reversed[ n++ ] = ( WCHAR )"0123456789ABCDEF"[ value % base ];
    while( n ) text[ k++ ] = reversed[ --n ];
    if( k * 2 > d->MaximumLength ) return STATUS_BUFFER_OVERFLOW;
    d->Length = 0;
    return nt_append( d, text, ( SIZE_T )k * 2 );
}
/**
 *  글자를 숫자로 바꾸기
 *
 *  입력   : s (const UNICODE_STRING*) - 문자열
 *           base (ULONG) - 진법. 0이면 글자를 보고 정한다
 *  출력   : value (ULONG*) - 숫자
 *  반환   : NTSTATUS - 0(STATUS_SUCCESS)이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlUnicodeStringToInteger()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_strtoul()
 */
static NTSTATUS NTAPI dk_RtlUnicodeStringToInteger( const UNICODE_STRING* s, ULONG base, ULONG* value )
{
    char text[ 40 ];
    int n = MIN( s->Length / 2, 39 );
    for( int i = 0 ; i < n ; i++ ) text[ i ] = ( char )s->Buffer[ i ];
    text[ n ] = '\0';
    *value = dk_strtoul( text, NULL, ( int )base );
    return STATUS_SUCCESS;
}

/* ---------------------------------------------------------------------------
 * 설정과 레지스트리. 장치의 키는 INF의 AddReg로 만들고, 쓰는 값은 저장하지 않는다
 * ------------------------------------------------------------------------- */
static const char* gs_keys[ NT_MAX_KEYS ];

/**
 *  장치의 설정 목록에서 값 찾기
 *
 *  기능   : 목록은 "이름\0종류\0값\0"이 이어지다가 빈 이름으로 끝난다.
 *  입력   : params (const char*) - 설정 목록(INF의 AddReg에서 만든 것)
 *           name (const char*) - 값의 이름
 *  출력   : type (char*) - 종류('d' 숫자, 's' 글자)
 *  반환   : const char* - 값. 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisReadConfiguration() → dk_find_param()
 *  호출하는 곳 : dk_ZwQueryValueKey(), nd_NdisReadConfiguration()
 *  호출하는 함수 : strlen(), Inf_CompareText()
 */
const char* dk_find_param( const char* params, const char* name, char* type )
{
    for( const char* p = params ; p && *p ; )
    {
        const char* kind = p + strlen( p ) + 1;
        const char* value = kind + strlen( kind ) + 1;
        if( Inf_CompareText( p, name ) == 0 )
        {
            if( type ) *type = *kind;
            return value;
        }
        p = value + strlen( value ) + 1;
    }
    return NULL;
}

/**
 *  핸들이 여기서 연 레지스트리 키인지 확인
 *
 *  입력   : handle (HANDLE) - 핸들
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ZwClose() → nt_is_key()
 *  호출하는 곳 : dk_ZwClose(), dk_ZwQueryValueKey()
 */
static BOOL nt_is_key( HANDLE handle ) { return ( const char** )handle >= gs_keys && ( const char** )handle < gs_keys + NT_MAX_KEYS; }

/**
 *  장치의 레지스트리 키 열기(16개까지). INF의 설정 목록을 가리킨다
 *
 *  입력   : pdo (DEVICE_OBJECT*) - 버스가 만든 장치 개체
 *           type (ULONG) - 장치의 키인지 드라이버의 키인지
 *           access (ULONG) - 바라는 권한
 *  출력   : handle (HANDLE*) - 핸들
 *  반환   : NTSTATUS - 0 성공, STATUS_OBJECT_NAME_NOT_FOUND 설정이 없거나 자리가 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoOpenDeviceRegistryKey()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : DriverManager_GetParams()
 */
static NTSTATUS NTAPI dk_IoOpenDeviceRegistryKey( DEVICE_OBJECT* pdo, ULONG type, ULONG access, HANDLE* handle )
{
    const char* params = DriverManager_GetParams( pdo );
    ( void )type; ( void )access;
    for( int i = 0 ; params && i < NT_MAX_KEYS ; i++ )
        if( __sync_bool_compare_and_swap( &gs_keys[ i ], NULL, params ) ) { *handle = &gs_keys[ i ]; return STATUS_SUCCESS; }
    return STATUS_OBJECT_NAME_NOT_FOUND;
}
/**
 *  레지스트리 키 열기. 없다고 답한다
 *
 *  입력   : access (ULONG) - 바라는 권한
 *           attributes (PVOID) - 이름과 옵션
 *  출력   : handle (HANDLE*) - 핸들
 *  반환   : NTSTATUS - STATUS_OBJECT_NAME_NOT_FOUND
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ZwOpenKey()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_ZwCreateKey(), dk_ZwCreateFile()
 */
static NTSTATUS NTAPI dk_ZwOpenKey( HANDLE* handle, ULONG access, PVOID attributes ) { ( void )access; ( void )attributes; *handle = NULL; return STATUS_OBJECT_NAME_NOT_FOUND; }
/**
 *  레지스트리 키 만들기. 없다고 답한다
 *
 *  입력   : access (ULONG) - 바라는 권한
 *           attributes (PVOID) - 이름과 옵션
 *           index (ULONG) - 순서
 *           cls (PVOID) - 종류 이름
 *           options (ULONG) - 옵션
 *  출력   : handle (HANDLE*) - 핸들
 *           disposition (ULONG*) - 새로 만들었는지. 채우지 않는다
 *  반환   : NTSTATUS - STATUS_OBJECT_NAME_NOT_FOUND
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ZwCreateKey()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_ZwOpenKey()
 */
static NTSTATUS NTAPI dk_ZwCreateKey( HANDLE* handle, ULONG access, PVOID attributes, ULONG index, PVOID cls, ULONG options, ULONG* disposition )
{
    ( void )index; ( void )cls; ( void )options; ( void )disposition;
    return dk_ZwOpenKey( handle, access, attributes );
}
/**
 *  파일 열기. 없다고 답한다
 *
 *  입력   : access (ULONG) - 바라는 권한
 *           attributes (PVOID) - 이름과 옵션
 *           io (IO_STATUS_BLOCK*) - 결과를 받을 곳
 *           size (PVOID) - 처음 크기
 *           flags (ULONG) - 파일의 속성
 *           share (ULONG) - 함께 열 수 있는 방법
 *           disposition (ULONG) - 있을 때와 없을 때 할 일
 *           options (ULONG) - 옵션
 *           ea (PVOID) - 확장 속성
 *           eaLength (ULONG) - 확장 속성의 길이
 *  출력   : handle (HANDLE*) - 핸들
 *  반환   : NTSTATUS - STATUS_OBJECT_NAME_NOT_FOUND
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ZwCreateFile()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_ZwOpenKey()
 */
static NTSTATUS NTAPI dk_ZwCreateFile( HANDLE* handle, ULONG access, PVOID attributes, IO_STATUS_BLOCK* io, PVOID size, ULONG flags, ULONG share,
                                       ULONG disposition, ULONG options, PVOID ea, ULONG eaLength )
{
    ( void )io; ( void )size; ( void )flags; ( void )share; ( void )disposition; ( void )options; ( void )ea; ( void )eaLength;
    return dk_ZwOpenKey( handle, access, attributes );
}
/**
 *  핸들 닫기. 스레드이면 쓰는 횟수를 줄이고, 키이면 자리를 비운다
 *
 *  입력   : handle (HANDLE) - 핸들
 *  반환   : NTSTATUS - 0(STATUS_SUCCESS)이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ZwClose()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_is_thread(), dk_thread_reference(), nt_is_key()
 */
static NTSTATUS NTAPI dk_ZwClose( HANDLE handle )
{
    if( dk_is_thread( handle ) ) dk_thread_reference( handle, -1 );
    else if( nt_is_key( handle ) ) __atomic_store_n( ( const char** )handle, NULL, __ATOMIC_RELEASE );
    return STATUS_SUCCESS;
}

/**
 *  레지스트리 값 읽기
 *
 *  기능   : INF의 글자를 숫자(REG_DWORD)나 문자열(REG_SZ)로 바꿔 준다.
 *  입력   : handle (HANDLE) - 핸들
 *           name (const UNICODE_STRING*) - 이름
 *           cls (ULONG) - 바라는 모양(1 이름까지, 2 값만)
 *           length (ULONG) - 바이트 수
 *  출력   : buffer (PVOID) - 결과
 *           needed (ULONG*) - 필요한 크기(NULL 가능)
 *  반환   : NTSTATUS - 0 성공, STATUS_BUFFER_TOO_SMALL이나 STATUS_BUFFER_OVERFLOW 버퍼가 작음, STATUS_OBJECT_NAME_NOT_FOUND 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ZwQueryValueKey()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_is_key(), dk_find_param(), dk_strtoul(), dk_memcpy()
 */
static NTSTATUS NTAPI dk_ZwQueryValueKey( HANDLE handle, const UNICODE_STRING* name, ULONG cls, PVOID buffer, ULONG length, ULONG* needed )
{
    char text[ 96 ], type = 's';
    BYTE data[ 520 ];
    ULONG size = 0, regType = 1, *out = ( ULONG* )buffer;
    int n = MIN( name->Length / 2, 95 );
    if( !nt_is_key( handle ) || !*( const char** )handle ) return STATUS_INVALID_PARAMETER;
    for( int i = 0 ; i < n ; i++ ) text[ i ] = ( char )name->Buffer[ i ];
    text[ n ] = '\0';
    const char* value = dk_find_param( *( const char** )handle, text, &type );
    if( !value ) return STATUS_OBJECT_NAME_NOT_FOUND;
    if( type == 'd' )
    {
        *( ULONG* )data = dk_strtoul( value, NULL, 0 );
        size = regType = 4;
    }
    else
        do { ( ( WCHAR* )data )[ size / 2 ] = ( BYTE )value[ size / 2 ]; size += 2; } while( value[ size / 2 - 1 ] && size < sizeof( data ) );
    // [비트] 머리의 크기를 8의 배수로 올린다(7을 더하고 아래 3비트를 지운다)
    ULONG header = cls == 1 ? ( 20 + name->Length + 7 ) & ~7U : cls == 2 ? 12 : 0;
    if( !header ) return STATUS_NOT_SUPPORTED;
    if( needed ) *needed = header + size;
    if( length < header ) return STATUS_BUFFER_TOO_SMALL;
    out[ 0 ] = 0;
    out[ 1 ] = regType;
    if( cls == 1 )
    {
        out[ 2 ] = header;
        out[ 3 ] = size;
        out[ 4 ] = name->Length;
        dk_memcpy( out + 5, name->Buffer, name->Length );
    }
    else out[ 2 ] = size;
    dk_memcpy( ( BYTE* )buffer + header, data, MIN( size, length - header ) );
    return length < header + size ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}
/**
 *  레지스트리 값 쓰기. 저장하지 않고 성공했다고 답한다
 *
 *  입력   : handle (HANDLE) - 핸들
 *           name (PVOID) - 이름
 *           index (ULONG) - 순서
 *           type (ULONG) - 값의 종류
 *           data (PVOID) - 값
 *           size (ULONG) - 값의 크기
 *  반환   : NTSTATUS - 0(STATUS_SUCCESS)이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ZwSetValueKey()
 *  등록된 표 : gs_exports
 */
static NTSTATUS NTAPI dk_ZwSetValueKey( HANDLE handle, PVOID name, ULONG index, ULONG type, PVOID data, ULONG size )
{
    ( void )handle; ( void )name; ( void )index; ( void )type; ( void )data; ( void )size;
    return STATUS_SUCCESS;
}
/**
 *  레지스트리 값 여러 개를 함수로 받기. 없다고 답해 드라이버가 기본값을 쓰게 한다
 *
 *  입력   : relative (ULONG) - 경로의 시작 위치
 *           path (const WCHAR*) - 경로
 *           table (PVOID) - 바라는 값의 목록
 *           context (PVOID) - 함수에 함께 넘길 값
 *           environment (PVOID) - 쓰지 않는 값
 *  반환   : NTSTATUS - STATUS_OBJECT_NAME_NOT_FOUND
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlQueryRegistryValues()
 *  등록된 표 : gs_exports
 */
static NTSTATUS NTAPI dk_RtlQueryRegistryValues( ULONG relative, const WCHAR* path, PVOID table, PVOID context, PVOID environment )
{
    ( void )relative; ( void )path; ( void )table; ( void )context; ( void )environment;
    return STATUS_OBJECT_NAME_NOT_FOUND;                // 드라이버는 자기 기본값을 쓴다
}
/**
 *  레지스트리 값 쓰기. 저장하지 않고 성공했다고 답한다
 *
 *  입력   : relative (ULONG) - 경로의 시작 위치
 *           path (const WCHAR*) - 경로
 *           name (const WCHAR*) - 값의 이름
 *           type (ULONG) - 값의 종류
 *           data (PVOID) - 값
 *           size (ULONG) - 값의 크기
 *  반환   : NTSTATUS - 0(STATUS_SUCCESS)이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlWriteRegistryValue()
 *  등록된 표 : gs_exports
 */
static NTSTATUS NTAPI dk_RtlWriteRegistryValue( ULONG relative, const WCHAR* path, const WCHAR* name, ULONG type, PVOID data, ULONG size )
{
    ( void )relative; ( void )path; ( void )name; ( void )type; ( void )data; ( void )size;
    return STATUS_SUCCESS;
}

/* ---------------------------------------------------------------------------
 * 객체, IRP, 장치
 * ------------------------------------------------------------------------- */
/**
 *  핸들에서 개체 얻기. 스레드만 된다
 *
 *  입력   : handle (HANDLE) - 핸들
 *           access (ULONG) - 바라는 권한
 *           type (PVOID) - 바라는 종류
 *           mode (CHAR) - 부른 쪽(0 커널, 1 사용자)
 *           info (PVOID) - 더 받을 정보
 *  출력   : object (PVOID*) - 개체
 *  반환   : NTSTATUS - 0 성공, STATUS_INVALID_PARAMETER 스레드가 아님
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ObReferenceObjectByHandle()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_is_thread(), dk_thread_reference()
 */
static NTSTATUS NTAPI dk_ObReferenceObjectByHandle( HANDLE handle, ULONG access, PVOID type, CHAR mode, PVOID* object, PVOID info )
{
    ( void )access; ( void )type; ( void )mode; ( void )info;
    if( !dk_is_thread( handle ) ) return STATUS_INVALID_PARAMETER;
    dk_thread_reference( handle, 1 );
    *object = handle;
    return STATUS_SUCCESS;
}
/**
 *  개체를 쓰는 횟수 늘리기(스레드만 센다)
 *
 *  입력   : object (PVOID) - 개체
 *  반환   : LONGLONG - 1
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ObfReferenceObject()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_is_thread(), dk_thread_reference()
 */
static LONGLONG NTAPI dk_ObfReferenceObject( PVOID object ) { if( dk_is_thread( object ) ) dk_thread_reference( object, 1 ); return 1; }
/**
 *  개체를 쓰는 횟수 줄이기(스레드만 센다)
 *
 *  입력   : object (PVOID) - 개체
 *  반환   : LONGLONG - 0
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ObfDereferenceObject()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_is_thread(), dk_thread_reference()
 */
static LONGLONG NTAPI dk_ObfDereferenceObject( PVOID object ) { if( dk_is_thread( object ) ) dk_thread_reference( object, -1 ); return 0; }

/**
 *  요청(IRP) 준비하기. 현재 위치를 맨 끝의 다음에 둔다
 *
 *  입력   : size (USHORT) - 요청의 전체 크기
 *           stackCount (CHAR) - 요청을 거쳐 갈 드라이버의 수
 *  출력   : irp (IRP*) - 요청
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoInitializeIrp()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_IoAllocateIrp(), dk_IoReuseIrp()
 *  호출하는 함수 : memset()
 */
static void NTAPI dk_IoInitializeIrp( IRP* irp, USHORT size, CHAR stackCount )
{
    memset( irp, 0, size );
    irp->Type = 6;
    irp->Size = size;
    irp->StackCount = stackCount;
    irp->CurrentLocation = ( CHAR )( stackCount + 1 );
    irp->CurrentStackLocation = DK_FIRST_STACK( irp ) + stackCount;
}
/**
 *  요청(IRP) 만들기
 *
 *  입력   : stackCount (CHAR) - 요청을 거쳐 갈 드라이버의 수
 *           quota (BOOLEAN) - 사용량을 셀지
 *  반환   : IRP* - 요청. 메모리가 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoAllocateIrp()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : nt_build_irp()
 *  호출하는 함수 : AllocateMemory(), dk_IoInitializeIrp()
 */
static IRP* NTAPI dk_IoAllocateIrp( CHAR stackCount, BOOLEAN quota )
{
    USHORT size = ( USHORT )( sizeof( IRP ) + stackCount * sizeof( IO_STACK_LOCATION ) );
    IRP* irp = ( IRP* )AllocateMemory( size );
    ( void )quota;
    if( irp ) dk_IoInitializeIrp( irp, size, stackCount );
    return irp;
}
/**
 *  요청(IRP) 없애기
 *
 *  입력   : irp (IRP*) - 요청(IRP)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoFreeIrp()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : FreeMemory()
 */
static void NTAPI dk_IoFreeIrp( IRP* irp ) { if( irp ) FreeMemory( irp ); }
/**
 *  다 쓴 요청(IRP)을 다시 쓰게 하기
 *
 *  입력   : irp (IRP*) - 요청
 *           status (NTSTATUS) - 처음 결과 번호
 *  출력   : irp (IRP*) - 요청
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoReuseIrp()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_IoInitializeIrp()
 */
static void NTAPI dk_IoReuseIrp( IRP* irp, NTSTATUS status )
{
    dk_IoInitializeIrp( irp, irp->Size, irp->StackCount );
    irp->IoStatus.u.Status = status;
}
/**
 *  요청(IRP) 취소하기. 취소 표시만 한다
 *
 *  입력   : irp (IRP*) - 요청
 *  출력   : irp (IRP*) - 요청
 *  반환   : BOOLEAN - FALSE(취소 함수를 부르지 않았다)
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoCancelIrp()
 *  등록된 표 : gs_exports
 */
static BOOLEAN NTAPI dk_IoCancelIrp( IRP* irp ) { irp->Cancel = TRUE; return FALSE; }

/**
 *  끝나면 스스로 없어지는 요청 만들기의 공통 부분
 *
 *  입력   : device (DEVICE_OBJECT*) - 장치 개체
 *           major (UCHAR) - 요청의 종류(IRP_MJ_…)
 *           event (KEVENT*) - 끝나면 켤 이벤트
 *           io (IO_STATUS_BLOCK*) - 결과를 받을 곳
 *  반환   : IRP* - 요청. 메모리가 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoBuildSynchronousFsdRequest() → nt_build_irp()
 *  호출하는 곳 : dk_IoBuildSynchronousFsdRequest(), dk_IoBuildDeviceIoControlRequest()
 *  호출하는 함수 : dk_IoAllocateIrp()
 */
static IRP* nt_build_irp( DEVICE_OBJECT* device, UCHAR major, KEVENT* event, IO_STATUS_BLOCK* io )
{
    IRP* irp = dk_IoAllocateIrp( device->StackSize, FALSE );
    if( !irp ) return NULL;
    irp->AllocationFlags = NT_IRP_BUILT;
    irp->UserEvent = event;
    irp->UserIosb = io;
    irp->IoStatus.u.Status = STATUS_NOT_SUPPORTED;
    IoGetNextIrpStackLocation( irp )->MajorFunction = major;
    return irp;
}
/**
 *  읽기, 쓰기 같은 요청 만들기
 *
 *  입력   : major (ULONG) - 요청의 종류(IRP_MJ_…)
 *           device (DEVICE_OBJECT*) - 장치 개체
 *           buffer (PVOID) - 자료
 *           length (ULONG) - 바이트 수
 *           offset (LARGE_INTEGER*) - 장치에서의 위치
 *           event (KEVENT*) - 끝나면 켤 이벤트
 *           io (IO_STATUS_BLOCK*) - 결과를 받을 곳
 *  반환   : IRP* - 요청. 메모리가 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoBuildSynchronousFsdRequest()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_build_irp()
 */
static IRP* NTAPI dk_IoBuildSynchronousFsdRequest( ULONG major, DEVICE_OBJECT* device, PVOID buffer, ULONG length, LARGE_INTEGER* offset,
                                                   KEVENT* event, IO_STATUS_BLOCK* io )
{
    ( void )length; ( void )offset;
    IRP* irp = nt_build_irp( device, ( UCHAR )major, event, io );
    if( irp ) irp->UserBuffer = irp->SystemBuffer = buffer;
    return irp;
}
/**
 *  장치 제어(IOCTL) 요청 만들기
 *
 *  입력   : code (ULONG) - 제어 번호
 *           device (DEVICE_OBJECT*) - 장치 개체
 *           input (PVOID) - 보낼 자료
 *           inputLength (ULONG) - 보낼 바이트 수
 *           outputLength (ULONG) - 받을 수 있는 바이트 수
 *           internal (BOOLEAN) - 드라이버끼리의 요청인지
 *           event (KEVENT*) - 끝나면 켤 이벤트
 *           io (IO_STATUS_BLOCK*) - 결과를 받을 곳
 *  출력   : output (PVOID) - 받을 자료
 *  반환   : IRP* - 요청. 메모리가 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoBuildDeviceIoControlRequest()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_build_irp()
 */
static IRP* NTAPI dk_IoBuildDeviceIoControlRequest( ULONG code, DEVICE_OBJECT* device, PVOID input, ULONG inputLength, PVOID output, ULONG outputLength,
                                                    BOOLEAN internal, KEVENT* event, IO_STATUS_BLOCK* io )
{
    IRP* irp = nt_build_irp( device, internal ? IRP_MJ_INTERNAL_DEVICE_CONTROL : IRP_MJ_DEVICE_CONTROL, event, io );
    if( !irp ) return NULL;
    IO_STACK_LOCATION* s = IoGetNextIrpStackLocation( irp );
    s->Parameters.DeviceIoControl.IoControlCode = code;
    s->Parameters.DeviceIoControl.InputBufferLength = inputLength;
    s->Parameters.DeviceIoControl.OutputBufferLength = outputLength;
    s->Parameters.DeviceIoControl.Type3InputBuffer = input;
    irp->SystemBuffer = input;
    irp->UserBuffer = output;
    return irp;
}

/**
 *  장치 위에 붙은 맨 위의 장치 개체 얻기
 *
 *  입력   : device (DEVICE_OBJECT*) - 장치 개체
 *  반환   : DEVICE_OBJECT* - 장치 개체
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoGetAttachedDeviceReference()
 *  등록된 표 : gs_exports
 */
static DEVICE_OBJECT* NTAPI dk_IoGetAttachedDeviceReference( DEVICE_OBJECT* device )
{
    while( device->AttachedDevice ) device = device->AttachedDevice;
    return device;
}
/**
 *  장치 개체를 다른 장치의 위에 붙이기
 *
 *  입력   : source (DEVICE_OBJECT*) - 붙일 장치 개체
 *           target (DEVICE_OBJECT*) - 아래에 둘 장치 개체
 *  출력   : lower (DEVICE_OBJECT**) - 바로 아래의 장치 개체
 *  반환   : NTSTATUS - 0 성공, STATUS_NO_SUCH_DEVICE 실패
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoAttachDeviceToDeviceStackSafe()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_IoAttachDeviceToDeviceStack()
 */
static NTSTATUS NTAPI dk_IoAttachDeviceToDeviceStackSafe( DEVICE_OBJECT* source, DEVICE_OBJECT* target, DEVICE_OBJECT** lower )
{
    *lower = dk_IoAttachDeviceToDeviceStack( source, target );
    return *lower ? STATUS_SUCCESS : STATUS_NO_SUCH_DEVICE;
}
/**
 *  권한을 정해 장치 개체 만들기. 권한은 보지 않는다
 *
 *  입력   : driver (DRIVER_OBJECT*) - 드라이버 개체
 *           extension (ULONG) - 장치에 딸린 메모리의 크기
 *           name (UNICODE_STRING*) - 이름
 *           type (ULONG) - 장치의 종류
 *           characteristics (ULONG) - 장치의 성질
 *           exclusive (BOOLEAN) - 혼자만 열 수 있는지
 *           sddl (PVOID) - 권한을 적은 글자
 *           guid (PVOID) - 종류를 나타내는 번호(GUID)
 *  출력   : device (DEVICE_OBJECT**) - 장치 개체
 *  반환   : NTSTATUS - 0(STATUS_SUCCESS)이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoCreateDeviceSecure()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_IoCreateDevice()
 */
static NTSTATUS NTAPI dk_IoCreateDeviceSecure( DRIVER_OBJECT* driver, ULONG extension, UNICODE_STRING* name, ULONG type, ULONG characteristics,
                                               BOOLEAN exclusive, PVOID sddl, PVOID guid, DEVICE_OBJECT** device )
{
    ( void )sddl; ( void )guid;
    return dk_IoCreateDevice( driver, extension, name, type, characteristics, exclusive, device );
}
/**
 *  성공했다고만 답하는 함수. 할 일이 없는 함수에 쓴다
 *
 *  입력   : 없음
 *  반환   : NTSTATUS - 0(STATUS_SUCCESS)이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] nt_success()
 *  등록된 표 : gs_exports
 */
static NTSTATUS NTAPI nt_success( void ) { return STATUS_SUCCESS; }
/**
 *  지원하지 않는 함수
 *
 *  입력   : 없음
 *  반환   : NTSTATUS - STATUS_NOT_SUPPORTED
 *  콜스택 : 드라이버(.sys) → [gs_exports] nt_not_supported()
 *  등록된 표 : gs_exports
 */
static NTSTATUS NTAPI nt_not_supported( void ) { return STATUS_NOT_SUPPORTED; }
/**
 *  늘 NULL(0)을 돌려주는 함수
 *
 *  입력   : 없음
 *  반환   : PVOID - 항상 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] nt_null()
 *  등록된 표 : gs_exports
 */
static PVOID    NTAPI nt_null( void ) { return NULL; }
/**
 *  늘 1을 돌려주는 함수
 *
 *  입력   : 없음
 *  반환   : ULONG - 항상 1
 *  콜스택 : 드라이버(.sys) → [gs_exports] nt_one()
 *  등록된 표 : gs_exports
 */
static ULONG    NTAPI nt_one( void ) { return 1; }

/**
 *  장치를 찾을 수 있는 이름 등록하기. 정해진 이름 하나를 준다
 *
 *  입력   : pdo (DEVICE_OBJECT*) - 버스가 만든 장치 개체
 *           guid (PVOID) - 종류를 나타내는 번호(GUID)
 *           reference (PVOID) - 덧붙일 이름
 *  출력   : link (UNICODE_STRING*) - 만들어진 이름(드라이버가 돌려준다)
 *  반환   : NTSTATUS - 0 성공, STATUS_INSUFFICIENT_RESOURCES 메모리 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoRegisterDeviceInterface()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : AllocateMemory()
 */
static NTSTATUS NTAPI dk_IoRegisterDeviceInterface( DEVICE_OBJECT* pdo, PVOID guid, PVOID reference, UNICODE_STRING* link )
{
    static const char name[] = "\\??\\JGOS#Device";
    ( void )pdo; ( void )guid; ( void )reference;
    link->Buffer = ( WCHAR* )AllocateMemory( sizeof( name ) * 2 );
    if( !link->Buffer ) return STATUS_INSUFFICIENT_RESOURCES;
    for( unsigned i = 0 ; i < sizeof( name ) ; i++ ) link->Buffer[ i ] = ( BYTE )name[ i ];
    link->Length = ( USHORT )( ( sizeof( name ) - 1 ) * 2 );
    link->MaximumLength = ( USHORT )( sizeof( name ) * 2 );
    return STATUS_SUCCESS;
}

typedef struct
{
    ULONG            Version;
    DEVICE_OBJECT*   Pdo;
    PVOID*           InterruptObject;
    PKSERVICE_ROUTINE ServiceRoutine;                   // 메시지 방식이면 메시지 처리 함수
    PVOID            ServiceContext;
    KSPIN_LOCK*      SpinLock;
    KIRQL            SynchronizeIrql;
    BOOLEAN          FloatingSave, ShareVector;
    union { ULONG Vector; PKSERVICE_ROUTINE FallBackRoutine; } u;
} NT_CONNECT;
DK_CHECK( connect, DK_OFFSET( NT_CONNECT, SynchronizeIrql ) == 48 && DK_OFFSET( NT_CONNECT, u ) == 56 );

/**
 *  인터럽트 처리 함수 연결하기
 *
 *  기능   : 메시지 방식(MSI)은 쓰지 않는다. 메시지 방식을 바라면 드라이버가 함께 준 선 방식 처리 함수를 연결하고, 그렇게 했다고 적어 준다.
 *  입력   : c (NT_CONNECT*) - 연결할 정보. Version 1 자세한 정보, 2 선 방식, 3 메시지 방식
 *  출력   : c (NT_CONNECT*) - 연결할 정보. Version 1 자세한 정보, 2 선 방식, 3 메시지 방식
 *  반환   : NTSTATUS - 0 성공, STATUS_NOT_SUPPORTED 연결할 수 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoConnectInterruptEx()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : DriverManager_GetPci(), dk_IoConnectInterrupt()
 */
static NTSTATUS NTAPI dk_IoConnectInterruptEx( NT_CONNECT* c )
{
    const pciDev_t* pci = DriverManager_GetPci( c->Pdo );
    PKSERVICE_ROUTINE routine = c->ServiceRoutine;
    ULONG vector = ( c->Version == 1 ) ? *( ULONG* )( ( BYTE* )c + 52 ) : pci ? pci->irq : 0xFF;
    if( c->Version == 3 ) routine = c->u.FallBackRoutine;
    else if( c->Version != 1 && c->Version != 2 ) { c->Version = 3; return STATUS_NOT_SUPPORTED; }
    if( !routine ) return STATUS_NOT_SUPPORTED;
    NTSTATUS status = dk_IoConnectInterrupt( c->InterruptObject, routine, c->ServiceContext, NULL, vector, 5, 5, 0, TRUE, 1, FALSE );
    if( NT_SUCCESS( status ) && c->Version == 3 ) c->Version = 2;
    return status;
}
typedef struct { ULONG Version; PVOID Interrupt; } NT_DISCONNECT;
/**
 *  인터럽트 처리 함수 떼기
 *
 *  입력   : c (const NT_DISCONNECT*) - 연결된 인터럽트
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoDisconnectInterruptEx()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_IoDisconnectInterrupt()
 */
static void NTAPI dk_IoDisconnectInterruptEx( const NT_DISCONNECT* c ) { dk_IoDisconnectInterrupt( c->Interrupt ); }

/**
 *  이름으로 장치 찾기. 없다고 답한다
 *
 *  입력   : name (PVOID) - 이름
 *           access (ULONG) - 바라는 권한
 *  출력   : file (PVOID*) - NULL
 *           device (PVOID*) - NULL
 *  반환   : NTSTATUS - STATUS_OBJECT_NAME_NOT_FOUND
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoGetDeviceObjectPointer()
 *  등록된 표 : gs_exports
 */
static NTSTATUS NTAPI dk_IoGetDeviceObjectPointer( PVOID name, ULONG access, PVOID* file, PVOID* device )
{
    ( void )name; ( void )access;
    *file = *device = NULL;
    return STATUS_OBJECT_NAME_NOT_FOUND;
}

/* ---------------------------------------------------------------------------
 * 버전, 프로세서, 그 밖
 * ------------------------------------------------------------------------- */
/**
 *  Windows의 판 얻기(10.0, 빌드 14393)
 *
 *  입력   : info (ULONG*) - 결과. 첫 칸에 적힌 크기만큼 채운다
 *  출력   : info (ULONG*) - 결과. 첫 칸에 적힌 크기만큼 채운다
 *  반환   : NTSTATUS - 0(STATUS_SUCCESS)이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlGetVersion()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : memset()
 */
static NTSTATUS NTAPI dk_RtlGetVersion( ULONG* info )
{
    ULONG size = info[ 0 ];
    info[ 1 ] = NT_MAJOR;
    info[ 2 ] = NT_MINOR;
    info[ 3 ] = NT_BUILD;
    info[ 4 ] = 2;
    if( size >= 276 ) memset( info + 5, 0, ( int )( MIN( size, 284 ) - 20 ) );
    if( size >= 284 ) ( ( BYTE* )info )[ 282 ] = 1;
    return STATUS_SUCCESS;
}
/**
 *  지금 판이 바라는 판 이상인지 확인
 *
 *  입력   : info (const ULONG*) - 바라는 판
 *           mask (ULONG) - 비교할 항목
 *           condition (ULONGLONG) - 비교 방법. 늘 "이상"으로 본다
 *  반환   : NTSTATUS - 0 맞음, STATUS_REVISION_MISMATCH 판이 낮음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlVerifyVersionInfo()
 *  등록된 표 : gs_exports
 */
static NTSTATUS NTAPI dk_RtlVerifyVersionInfo( const ULONG* info, ULONG mask, ULONGLONG condition )
{
    static const ULONG current[] = { NT_MAJOR, NT_MINOR, NT_BUILD };
    static const ULONG bit[] = { 2, 1, 4 };
    ( void )condition;                                  // 드라이버는 "이 버전 이상"만 묻는다
    for( int i = 0 ; i < 3 ; i++ )
        // [비트] mask의 비트 1 = 큰 판, 비트 0 = 작은 판, 비트 2 = 빌드 번호를 비교하라는 뜻이다
        if( ( mask & bit[ i ] ) && info[ 1 + i ] != current[ i ] )
            return info[ 1 + i ] < current[ i ] ? STATUS_SUCCESS : STATUS_REVISION_MISMATCH;
    return STATUS_SUCCESS;
}
/**
 *  비교 방법을 한 숫자로 모으기. 비교 방법은 쓰지 않으므로 표시만 한다
 *
 *  입력   : mask (ULONGLONG) - 지금까지 모은 값
 *           type (ULONG) - 항목
 *           condition (UCHAR) - 비교 방법
 *  반환   : ULONGLONG - 새 값
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_VerSetConditionMask()
 *  등록된 표 : gs_exports
 */
// [비트] 조건이 채워졌다는 표시로 맨 위 비트만 켠다
static ULONGLONG NTAPI dk_VerSetConditionMask( ULONGLONG mask, ULONG type, UCHAR condition ) { ( void )type; ( void )condition; return mask | 1ULL << 63; }
/**
 *  Windows의 판 얻기(옛 함수)
 *
 *  입력   : csd (PVOID) - 서비스 팩의 이름. 채우지 않는다
 *  출력   : major (ULONG*) - 큰 판(10)
 *           minor (ULONG*) - 작은 판(0)
 *           build (ULONG*) - 빌드 번호(14393)
 *  반환   : BOOLEAN - TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_PsGetVersion()
 *  등록된 표 : gs_exports
 */
static BOOLEAN NTAPI dk_PsGetVersion( ULONG* major, ULONG* minor, ULONG* build, PVOID csd )
{
    ( void )csd;
    if( major ) *major = NT_MAJOR;
    if( minor ) *minor = NT_MINOR;
    if( build ) *build = NT_BUILD;
    return TRUE;
}
/**
 *  정해진 판의 함수를 쓸 수 있는지 묻기
 *
 *  입력   : version (ULONG) - 판
 *  반환   : BOOLEAN - NTDDI_WIN10_RS1(0x0A000002)까지 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlIsNtDdiVersionAvailable()
 *  등록된 표 : gs_exports
 */
static BOOLEAN NTAPI dk_RtlIsNtDdiVersionAvailable( ULONG version ) { return version <= 0x0A000002; }
/**
 *  정해진 WDM 판을 쓸 수 있는지 묻기
 *
 *  입력   : major (UCHAR) - 큰 판
 *           minor (UCHAR) - 작은 판
 *  반환   : BOOLEAN - 큰 판이 1이나 6이면 TRUE
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoIsWdmVersionAvailable()
 *  등록된 표 : gs_exports
 */
static BOOLEAN NTAPI dk_IoIsWdmVersionAvailable( UCHAR major, UCHAR minor ) { ( void )minor; return major == 1 || major == 6; }

/**
 *  쓸 수 있는 CPU를 비트로 얻기
 *
 *  입력   : 없음
 *  반환   : ULONGLONG - 1(CPU 0만)
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeQueryActiveProcessors()
 *  등록된 표 : gs_exports
 */
static ULONGLONG NTAPI dk_KeQueryActiveProcessors( void ) { return 1; }
/**
 *  쓸 수 있는 CPU의 수 얻기
 *
 *  입력   : 없음
 *  출력   : active (KAFFINITY*) - CPU를 나타내는 비트(NULL 가능)
 *  반환   : ULONG - 1
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeQueryActiveProcessorCount()
 *  등록된 표 : gs_exports
 */
static ULONG NTAPI dk_KeQueryActiveProcessorCount( KAFFINITY* active ) { if( active ) *active = 1; return 1; }
/**
 *  지금 CPU의 번호 얻기
 *
 *  입력   : 없음
 *  출력   : number (ULONG*) - CPU 번호
 *  반환   : ULONG - 0
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeGetCurrentProcessorNumberEx()
 *  등록된 표 : gs_exports
 */
static ULONG NTAPI dk_KeGetCurrentProcessorNumberEx( ULONG* number ) { if( number ) *number = 0; return 0; }
/**
 *  순서로 CPU의 번호 얻기
 *
 *  입력   : index (ULONG) - 순서
 *  출력   : number (ULONG*) - CPU 번호
 *  반환   : NTSTATUS - 0 성공, STATUS_INVALID_PARAMETER 0번이 아님
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeGetProcessorNumberFromIndex()
 *  등록된 표 : gs_exports
 */
static NTSTATUS NTAPI dk_KeGetProcessorNumberFromIndex( ULONG index, ULONG* number )
{
    *number = 0;
    return index == 0 ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}
/**
 *  메모리 묶음(노드)에 가까운 CPU 얻기
 *
 *  입력   : node (USHORT) - 묶음의 번호
 *  출력   : affinity (ULONGLONG*) - CPU를 나타내는 비트(NULL 가능)
 *           count (USHORT*) - CPU의 수(NULL 가능)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeQueryNodeActiveAffinity()
 *  등록된 표 : gs_exports
 */
static void NTAPI dk_KeQueryNodeActiveAffinity( USHORT node, ULONGLONG* affinity, USHORT* count )
{
    if( affinity ) { affinity[ 0 ] = node == 0; affinity[ 1 ] = 0; }
    if( count ) *count = node == 0;
}
/**
 *  지금 스레드 얻기. GS가 가리키는 CPU 자료의 0x188에 있다
 *
 *  입력   : 없음
 *  반환   : PVOID - 스레드
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeGetCurrentThread()
 *  등록된 표 : gs_exports
 */
static PVOID NTAPI dk_KeGetCurrentThread( void )
{
    PVOID thread;
    __asm__ volatile( "movq %%gs:0x188, %0" : "=r"( thread ) );
    return thread;
}
/**
 *  지금 스레드의 번호 얻기
 *
 *  입력   : 없음
 *  반환   : HANDLE - 태스크 ID
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_PsGetCurrentThreadId()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : nt_self()
 */
static HANDLE NTAPI dk_PsGetCurrentThreadId( void ) { return ( HANDLE )nt_self(); }
/**
 *  지금 프로세스의 번호 얻기
 *
 *  입력   : 없음
 *  반환   : HANDLE - 4(Windows의 System 프로세스)
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_PsGetCurrentProcessId()
 *  등록된 표 : gs_exports
 */
static HANDLE NTAPI dk_PsGetCurrentProcessId( void ) { return ( HANDLE )4; }
/**
 *  DPC를 실행할 CPU 정하기. 고르지 않는다
 *
 *  입력   : dpc (KDPC*) - 함께 실행할 DPC(NULL 가능)
 *           number (PVOID) - CPU 번호
 *  반환   : NTSTATUS - 0(STATUS_SUCCESS)이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeSetTargetProcessorDpcEx()
 *  등록된 표 : gs_exports
 */
static NTSTATUS NTAPI dk_KeSetTargetProcessorDpcEx( KDPC* dpc, PVOID number ) { ( void )dpc; ( void )number; return STATUS_SUCCESS; }

/**
 *  난수 얻기
 *
 *  입력   : seed (ULONG*) - 앞의 값. 새 값으로 바뀐다
 *  출력   : seed (ULONG*) - 앞의 값. 새 값으로 바뀐다
 *  반환   : ULONG - 0~0x7FFFFFFF
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlRandomEx()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_ExUuidCreate()
 *  호출하는 함수 : ReadTSC
 */
// [비트] 맨 위 비트를 지워 0~0x7FFFFFFF로 만든다
static ULONG NTAPI dk_RtlRandomEx( ULONG* seed ) { *seed = *seed * 1664525u + 1013904223u + ( ULONG )ReadTSC(); return *seed & 0x7FFFFFFF; }
/**
 *  겹치지 않는 번호(UUID) 만들기
 *
 *  입력   : 없음
 *  출력   : uuid (ULONG*) - 16바이트
 *  반환   : NTSTATUS - 0(STATUS_SUCCESS)이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_ExUuidCreate()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : ReadTSC, dk_RtlRandomEx()
 */
static NTSTATUS NTAPI dk_ExUuidCreate( ULONG* uuid )
{
    ULONG seed = ( ULONG )ReadTSC();
    // [비트] 난수를 두 개 섞는다(XOR)
    for( int i = 0 ; i < 4 ; i++ ) uuid[ i ] = dk_RtlRandomEx( &seed ) ^ seed << 7;
    // [비트] 셋째 묶음의 위 4비트 = 4(난수로 만든 UUID), 넷째 묶음의 위 2비트 = 10으로 정해져 있다
    uuid[ 1 ] = ( uuid[ 1 ] & 0x0FFFFFFF ) | 0x40000000;
    uuid[ 2 ] = ( uuid[ 2 ] & 0xFFFFFF3F ) | 0x80;
    return STATUS_SUCCESS;
}

/**
 *  드라이버가 "더 할 수 없다"고 알림(블루스크린)
 *
 *  기능   : 어느 드라이버인지와 번호를 로그에 적고, 일부러 예외(UD2)를 일으켜 예외 화면이 나오게 한다.
 *  입력   : code (ULONG) - 오류 번호
 *           a (ULONG_PTR) - 첫 번째 값
 *           b (ULONG_PTR) - 두 번째 값
 *           c (ULONG_PTR) - 세 번째 값
 *           d (ULONG_PTR) - 네 번째 값
 *  반환   : 없음
 *  콜스택 : 드라이버 → KeBugCheckEx → dk_KeBugCheckEx() → UD2 → CommonExceptionHandler()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_KeBugCheck(), dk__purecall()
 *  호출하는 함수 : dk_image_from_address(), DebugLog_Write()
 */
static void NTAPI dk_KeBugCheckEx( ULONG code, ULONG_PTR a, ULONG_PTR b, ULONG_PTR c, ULONG_PTR d )
{
    DRIVER_IMAGE* image = dk_image_from_address( ( QWORD )__builtin_return_address( 0 ) );
    DebugLog_Write( "DRIVER", "BUGCHECK %s code=0x%X 0x%Q 0x%Q 0x%Q 0x%Q", image ? image->name : "?", code, ( QWORD )a, ( QWORD )b, ( QWORD )c, ( QWORD )d );
    __asm__ volatile( "ud2" );
}
/**
 *  드라이버가 "더 할 수 없다"고 알림(번호만)
 *
 *  입력   : code (ULONG) - 오류 번호
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_KeBugCheck()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_KeBugCheckEx()
 */
static void NTAPI dk_KeBugCheck( ULONG code ) { dk_KeBugCheckEx( code, 0, 0, 0, 0 ); }

/**
 *  이름으로 커널 함수의 주소 얻기
 *
 *  입력   : name (const UNICODE_STRING*) - 이름
 *  반환   : PVOID - 주소. 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_MmGetSystemRoutineAddress()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_find_export()
 */
static PVOID NTAPI dk_MmGetSystemRoutineAddress( const UNICODE_STRING* name )
{
    char text[ 80 ];
    int n = name->Length / 2;
    if( n > 79 ) return NULL;
    for( int i = 0 ; i < n ; i++ ) text[ i ] = ( char )name->Buffer[ i ];
    text[ n ] = '\0';
    return dk_find_export( "ntoskrnl.exe", text );
}
/**
 *  코드의 주소가 어느 드라이버의 것인지 찾기
 *
 *  입력   : pc (PVOID) - 코드의 주소
 *  출력   : base (PVOID*) - 드라이버의 시작 주소
 *  반환   : PVOID - 드라이버의 시작 주소. 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlPcToFileHeader()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_image_from_address()
 */
static PVOID NTAPI dk_RtlPcToFileHeader( PVOID pc, PVOID* base )
{
    DRIVER_IMAGE* image = dk_image_from_address( ( QWORD )pc );
    *base = image ? image->base : NULL;
    return *base;
}
/**
 *  추적 기록(ETW) 등록하기. 기록하지 않는다
 *
 *  입력   : guid (PVOID) - 종류를 나타내는 번호(GUID)
 *           callback (PVOID) - 켜고 꺼질 때 부를 함수
 *           context (PVOID) - 함수에 함께 넘길 값
 *  출력   : handle (ULONGLONG*) - 핸들
 *  반환   : NTSTATUS - 0(STATUS_SUCCESS)이면 성공, 음수이면 오류 번호
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_EtwRegister()
 *  등록된 표 : gs_exports
 */
static NTSTATUS NTAPI dk_EtwRegister( PVOID guid, PVOID callback, PVOID context, ULONGLONG* handle )
{
    ( void )guid; ( void )callback; ( void )context;
    *handle = 1;
    return STATUS_SUCCESS;
}
/**
 *  드라이버의 예외 처리(__try). 처리하지 않고 다음으로 넘긴다
 *
 *  입력   : record (PVOID) - 예외의 정보
 *           frame (PVOID) - 스택의 위치
 *           context (PVOID) - 레지스터
 *           dispatcher (PVOID) - 찾은 처리 코드의 정보
 *  반환   : LONG - 1(ExceptionContinueSearch)
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk___C_specific_handler()
 *  등록된 표 : gs_exports
 */
static LONG NTAPI dk___C_specific_handler( PVOID record, PVOID frame, PVOID context, PVOID dispatcher )
{
    ( void )record; ( void )frame; ( void )context; ( void )dispatcher;
    return 1;                                           // ExceptionContinueSearch
}
/**
 *  구현이 없는 가상 함수를 불렀을 때 멈추기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk__purecall()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_KeBugCheckEx()
 */
static void NTAPI dk__purecall( void ) { dk_KeBugCheckEx( 0, 0, 0, 0, 0 ); }

/* RTL_BITMAP { ULONG SizeOfBitMap; ULONG* Buffer; } */
typedef struct { ULONG size; ULONG* buffer; } NT_BITMAP;
/**
 *  비트 하나가 켜져 있는지 확인
 *
 *  입력   : m (const NT_BITMAP*) - 비트맵(비트의 수와 버퍼)
 *           i (ULONG) - 비트 번호
 *  반환   : BOOLEAN - 켜져 있으면 1. 범위를 벗어나면 0
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlTestBit()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_RtlNumberOfSetBits(), dk_RtlFindClearBits()
 */
// [비트] 비트 i는 i / 32번째 숫자의 i % 32번 비트에 있다. 읽고(AND 1), 켜고(OR), 끈다(AND NOT)
static BOOLEAN NTAPI dk_RtlTestBit( const NT_BITMAP* m, ULONG i ) { return i < m->size && ( m->buffer[ i / 32 ] >> ( i % 32 ) & 1 ); }
/**
 *  비트 하나 켜기
 *
 *  입력   : m (NT_BITMAP*) - 비트맵(비트의 수와 버퍼)
 *           i (ULONG) - 비트 번호
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlSetBit()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_RtlSetBits()
 */
static void NTAPI dk_RtlSetBit( NT_BITMAP* m, ULONG i ) { m->buffer[ i / 32 ] |= 1U << ( i % 32 ); }
/**
 *  비트 하나 끄기
 *
 *  입력   : m (NT_BITMAP*) - 비트맵(비트의 수와 버퍼)
 *           i (ULONG) - 비트 번호
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlClearBit()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_RtlClearBits()
 */
static void NTAPI dk_RtlClearBit( NT_BITMAP* m, ULONG i ) { m->buffer[ i / 32 ] &= ~( 1U << ( i % 32 ) ); }
/**
 *  비트맵 준비하기. 버퍼의 내용은 바꾸지 않는다
 *
 *  입력   : buffer (ULONG*) - 비트를 담을 메모리
 *           size (ULONG) - 비트의 수
 *  출력   : m (NT_BITMAP*) - 비트맵
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlInitializeBitMap()
 *  등록된 표 : gs_exports
 */
static void NTAPI dk_RtlInitializeBitMap( NT_BITMAP* m, ULONG* buffer, ULONG size ) { m->size = size; m->buffer = buffer; }
/**
 *  이어진 비트 여러 개 켜기
 *
 *  입력   : m (NT_BITMAP*) - 비트맵(비트의 수와 버퍼)
 *           start (ULONG) - 첫 비트
 *           count (ULONG) - 개수
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlSetBits()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_RtlFindClearBitsAndSet()
 *  호출하는 함수 : dk_RtlSetBit()
 */
static void NTAPI dk_RtlSetBits( NT_BITMAP* m, ULONG start, ULONG count ) { while( count-- ) dk_RtlSetBit( m, start++ ); }
/**
 *  이어진 비트 여러 개 끄기
 *
 *  입력   : m (NT_BITMAP*) - 비트맵(비트의 수와 버퍼)
 *           start (ULONG) - 첫 비트
 *           count (ULONG) - 개수
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlClearBits()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_RtlClearBit()
 */
static void NTAPI dk_RtlClearBits( NT_BITMAP* m, ULONG start, ULONG count ) { while( count-- ) dk_RtlClearBit( m, start++ ); }
/**
 *  모든 비트 켜기
 *
 *  입력   : m (NT_BITMAP*) - 비트맵(비트의 수와 버퍼)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlSetAllBits()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_memset()
 */
static void NTAPI dk_RtlSetAllBits( NT_BITMAP* m ) { dk_memset( m->buffer, 0xFF, ( m->size + 31 ) / 32 * 4 ); }
/**
 *  모든 비트 끄기
 *
 *  입력   : m (NT_BITMAP*) - 비트맵(비트의 수와 버퍼)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlClearAllBits()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_memset()
 */
static void NTAPI dk_RtlClearAllBits( NT_BITMAP* m ) { dk_memset( m->buffer, 0, ( m->size + 31 ) / 32 * 4 ); }
/**
 *  켜진 비트의 수 세기
 *
 *  입력   : m (const NT_BITMAP*) - 비트맵(비트의 수와 버퍼)
 *  반환   : ULONG - 켜진 비트의 수
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlNumberOfSetBits()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_RtlTestBit()
 */
static ULONG NTAPI dk_RtlNumberOfSetBits( const NT_BITMAP* m )
{
    ULONG n = 0;
    for( ULONG i = 0 ; i < m->size ; i++ ) n += dk_RtlTestBit( m, i );
    return n;
}
/**
 *  이어서 꺼져 있는 비트 찾기. hint부터 찾고, 없으면 처음부터 다시 찾는다
 *
 *  입력   : m (const NT_BITMAP*) - 비트맵(비트의 수와 버퍼)
 *           count (ULONG) - 바라는 비트의 수
 *           hint (ULONG) - 찾기 시작할 위치
 *  반환   : ULONG - 첫 비트의 번호. 없으면 0xFFFFFFFF
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlFindClearBits()
 *  등록된 표 : gs_exports
 *  호출하는 곳 : dk_RtlFindClearBitsAndSet()
 *  호출하는 함수 : dk_RtlTestBit()
 */
static ULONG NTAPI dk_RtlFindClearBits( const NT_BITMAP* m, ULONG count, ULONG hint )
{
    for( int pass = 0 ; pass < 2 ; pass++ )
        for( ULONG i = pass ? 0 : hint, run = 0 ; i < m->size ; i++ )
        {
            run = dk_RtlTestBit( m, i ) ? 0 : run + 1;
            if( run >= count ) return i + 1 - count;
        }
    return 0xFFFFFFFF;
}
/**
 *  이어서 꺼져 있는 비트를 찾아 켜기
 *
 *  입력   : m (NT_BITMAP*) - 비트맵(비트의 수와 버퍼)
 *           count (ULONG) - 바라는 비트의 수
 *           hint (ULONG) - 찾기 시작할 위치
 *  반환   : ULONG - 첫 비트의 번호. 없으면 0xFFFFFFFF
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_RtlFindClearBitsAndSet()
 *  등록된 표 : gs_exports
 *  호출하는 함수 : dk_RtlFindClearBits(), dk_RtlSetBits()
 */
static ULONG NTAPI dk_RtlFindClearBitsAndSet( NT_BITMAP* m, ULONG count, ULONG hint )
{
    ULONG at = dk_RtlFindClearBits( m, count, hint );
    if( at != 0xFFFFFFFF ) dk_RtlSetBits( m, at, count );
    return at;
}

// 드라이버의 함수가 큰 스택을 쓰기 전에 부르는 함수(__chkstk). 커널 스택은 이미 모두 준비되어 있으므로 바로 돌아간다
/* 스택 크기를 RAX로 받고 다른 레지스터를 바꾸지 않아야 한다. 커널 스택은 이미 모두 있다 */
__asm__( ".text\ndk___chkstk:\n\tret\n" );
extern void dk___chkstk( void );

/* 드라이버가 주소로 읽는 변수 */
static CHAR    gs_KeNumberProcessors = 1;
static BOOLEAN gs_KdDebuggerEnabled = 0, gs_KdDebuggerNotPresent = 1;
// [비트] 위 4비트가 0xF이면 정식(디버그가 아닌) Windows라는 뜻이다
static ULONG   gs_NtBuildNumber = 0xF0000000 | NT_BUILD;
static ULONG   gs_InitSafeBootMode = 0;
static PVOID   gs_objectType, gs_objectTypePointer = &gs_objectType;
static PVOID   gs_MmHighestUserAddress = ( PVOID )0x00007FFFFFFEFFFFULL;
static PVOID   gs_MmSystemRangeStart = ( PVOID )0xFFFF800000000000ULL;

#define NT_AS( name, function )     { #name, ( void* )function }
static const DK_EXPORT_ENTRY gs_exports[] =
{
    // 시간, 타이머, 작업
    DK_EXPORT( KeQueryTimeIncrement ), DK_EXPORT( KeQueryInterruptTime ), DK_EXPORT( KeQueryInterruptTimePrecise ),
    NT_AS( KeQueryUnbiasedInterruptTime, dk_KeQueryInterruptTime ), DK_EXPORT( KeQuerySystemTimePrecise ), NT_AS( KeQuerySystemTime, dk_KeQuerySystemTimePrecise ),
    DK_EXPORT( KeQueryTickCount ), DK_EXPORT( ExSystemTimeToLocalTime ), NT_AS( ExLocalTimeToSystemTime, dk_ExSystemTimeToLocalTime ),
    DK_EXPORT( RtlTimeToTimeFields ), DK_EXPORT( RtlTimeFieldsToTime ),
    DK_EXPORT( KeInitializeTimer ), DK_EXPORT( KeInitializeTimerEx ), DK_EXPORT( KeSetTimer ), DK_EXPORT( KeSetTimerEx ), DK_EXPORT( KeSetCoalescableTimer ),
    DK_EXPORT( KeCancelTimer ), DK_EXPORT( KeReadStateTimer ),
    DK_EXPORT( IoInitializeWorkItem ), DK_EXPORT( IoSizeofWorkItem ), DK_EXPORT( IoUninitializeWorkItem ), DK_EXPORT( IoAllocateWorkItem ),
    DK_EXPORT( IoFreeWorkItem ), DK_EXPORT( IoQueueWorkItem ), DK_EXPORT( IoQueueWorkItemEx ), DK_EXPORT( ExQueueWorkItem ),
    // IRQL과 동기화
    DK_EXPORT( KeGetCurrentIrql ), DK_EXPORT( KfRaiseIrql ), DK_EXPORT( KeLowerIrql ), NT_AS( KfLowerIrql, dk_KeLowerIrql ), DK_EXPORT( KeRaiseIrqlToDpcLevel ),
    DK_EXPORT( KeRaiseIrql ), DK_EXPORT( KeInitializeSpinLock ), DK_EXPORT( KeAcquireSpinLockAtDpcLevel ), DK_EXPORT( KeReleaseSpinLockFromDpcLevel ),
    NT_AS( KefAcquireSpinLockAtDpcLevel, dk_KeAcquireSpinLockAtDpcLevel ), NT_AS( KefReleaseSpinLockFromDpcLevel, dk_KeReleaseSpinLockFromDpcLevel ),
    DK_EXPORT( KeTryToAcquireSpinLockAtDpcLevel ), DK_EXPORT( KeTestSpinLock ),
    DK_EXPORT( KeAcquireInStackQueuedSpinLock ), DK_EXPORT( KeReleaseInStackQueuedSpinLock ), DK_EXPORT( KeAcquireInStackQueuedSpinLockAtDpcLevel ),
    DK_EXPORT( KeReleaseInStackQueuedSpinLockFromDpcLevel ),
    DK_EXPORT( ExAcquireSpinLockShared ), DK_EXPORT( ExReleaseSpinLockShared ), DK_EXPORT( ExAcquireSpinLockExclusive ), DK_EXPORT( ExReleaseSpinLockExclusive ),
    DK_EXPORT( ExAcquireSpinLockSharedAtDpcLevel ), DK_EXPORT( ExReleaseSpinLockSharedFromDpcLevel ),
    DK_EXPORT( ExAcquireSpinLockExclusiveAtDpcLevel ), DK_EXPORT( ExReleaseSpinLockExclusiveFromDpcLevel ),
    DK_EXPORT( KeAcquireInterruptSpinLock ), DK_EXPORT( KeReleaseInterruptSpinLock ), DK_EXPORT( KeSynchronizeExecution ),
    DK_EXPORT( KeReadStateEvent ), DK_EXPORT( KeResetEvent ), DK_EXPORT( KeInitializeMutex ), DK_EXPORT( KeInitializeSemaphore ), DK_EXPORT( KeReleaseSemaphore ),
    DK_EXPORT( ExAcquireFastMutex ), DK_EXPORT( ExReleaseFastMutex ), DK_EXPORT( ExTryToAcquireFastMutex ),
    NT_AS( ExAcquireFastMutexUnsafe, dk_ExAcquireFastMutex ), NT_AS( ExReleaseFastMutexUnsafe, dk_ExReleaseFastMutex ),
    DK_EXPORT( KeInitializeGuardedMutex ), NT_AS( KeAcquireGuardedMutex, dk_ExAcquireFastMutex ), NT_AS( KeReleaseGuardedMutex, dk_ExReleaseFastMutex ),
    NT_AS( KeTryToAcquireGuardedMutex, dk_ExTryToAcquireFastMutex ),
    DK_EXPORT( ExInitializeResourceLite ), DK_EXPORT( ExDeleteResourceLite ), DK_EXPORT( ExAcquireResourceExclusiveLite ),
    DK_EXPORT( ExAcquireResourceSharedLite ), DK_EXPORT( ExReleaseResourceLite ),
    DK_EXPORT( KeEnterCriticalRegion ), NT_AS( KeLeaveCriticalRegion, dk_KeEnterCriticalRegion ),
    DK_EXPORT( ExInterlockedInsertHeadList ), DK_EXPORT( ExInterlockedInsertTailList ), DK_EXPORT( ExInterlockedRemoveHeadList ),
    DK_EXPORT( ExInterlockedAddUlong ), DK_EXPORT( ExInterlockedAddLargeInteger ),
    DK_EXPORT( InitializeSListHead ), DK_EXPORT( ExpInterlockedPushEntrySList ), DK_EXPORT( ExpInterlockedPopEntrySList ), DK_EXPORT( ExpInterlockedFlushSList ),
    DK_EXPORT( ExQueryDepthSList ), DK_EXPORT( ExInitializeNPagedLookasideList ), DK_EXPORT( ExDeleteNPagedLookasideList ),
    NT_AS( ExInitializePagedLookasideList, dk_ExInitializeNPagedLookasideList ), NT_AS( ExDeletePagedLookasideList, dk_ExDeleteNPagedLookasideList ),
    // 메모리, MDL, DMA
    DK_EXPORT( ExAllocatePool ), DK_EXPORT( ExAllocatePool2 ), DK_EXPORT( ExAllocatePool3 ), DK_EXPORT( ExAllocatePoolWithTagPriority ),
    NT_AS( ExAllocatePoolWithQuotaTag, dk_ExAllocatePoolWithTag ), DK_EXPORT( ExFreePool ), DK_EXPORT( ExFreePool2 ),
    DK_EXPORT( MmMapIoSpaceEx ), DK_EXPORT( MmAllocateContiguousMemorySpecifyCache ), DK_EXPORT( MmFreeContiguousMemorySpecifyCache ),
    NT_AS( MmAllocateContiguousMemorySpecifyCacheNode, dk_MmAllocateContiguousNodeMemory ), DK_EXPORT( MmAllocateContiguousNodeMemory ),
    DK_EXPORT( MmAllocateNonCachedMemory ), DK_EXPORT( MmFreeNonCachedMemory ), DK_EXPORT( MmIsAddressValid ),
    DK_EXPORT( MmLockPagableDataSection ), NT_AS( MmLockPagableSectionByHandle, nt_success ), NT_AS( MmUnlockPagableImageSection, nt_success ),
    DK_EXPORT( MmSizeOfMdl ), DK_EXPORT( IoAllocateMdl ), DK_EXPORT( IoFreeMdl ), DK_EXPORT( MmBuildMdlForNonPagedPool ), DK_EXPORT( IoBuildPartialMdl ),
    DK_EXPORT( MmProbeAndLockPages ), DK_EXPORT( MmUnlockPages ), DK_EXPORT( MmMapLockedPagesSpecifyCache ), DK_EXPORT( MmMapLockedPages ),
    DK_EXPORT( MmUnmapLockedPages ), DK_EXPORT( MmProtectMdlSystemAddress ), DK_EXPORT( MmAllocatePagesForMdl ), DK_EXPORT( MmAllocatePagesForMdlEx ),
    DK_EXPORT( MmFreePagesFromMdl ), DK_EXPORT( IoGetDmaAdapter ),
    // 문자열
    DK_EXPORT( strlen ), DK_EXPORT( strnlen ), DK_EXPORT( strcpy ), DK_EXPORT( strncpy ), DK_EXPORT( strcat ), DK_EXPORT( strncat ), DK_EXPORT( strcmp ),
    DK_EXPORT( strncmp ), DK_EXPORT( _stricmp ), DK_EXPORT( _strnicmp ), DK_EXPORT( strchr ), DK_EXPORT( strrchr ), DK_EXPORT( strstr ),
    DK_EXPORT( wcslen ), DK_EXPORT( wcsnlen ), DK_EXPORT( wcscpy ), DK_EXPORT( wcsncpy ), DK_EXPORT( wcscat ), DK_EXPORT( wcsncat ), DK_EXPORT( wcscmp ),
    DK_EXPORT( wcsncmp ), DK_EXPORT( _wcsicmp ), DK_EXPORT( _wcsnicmp ), DK_EXPORT( wcschr ), DK_EXPORT( wcsrchr ), DK_EXPORT( wcsstr ),
    DK_EXPORT( strcpy_s ), DK_EXPORT( wcscpy_s ), DK_EXPORT( strcat_s ), DK_EXPORT( wcscat_s ), DK_EXPORT( strncpy_s ), DK_EXPORT( wcsncpy_s ),
    DK_EXPORT( memcmp ), DK_EXPORT( memchr ), DK_EXPORT( memcpy_s ), NT_AS( memmove_s, dk_memcpy_s ), DK_EXPORT( RtlCompareMemory ),
    DK_EXPORT( RtlCopyMemory ), NT_AS( RtlMoveMemory, dk_RtlCopyMemory ), NT_AS( RtlCopyMemoryNonTemporal, dk_RtlCopyMemory ), DK_EXPORT( RtlZeroMemory ), DK_EXPORT( RtlFillMemory ),
    DK_EXPORT( toupper ), DK_EXPORT( tolower ), DK_EXPORT( isdigit ), DK_EXPORT( isspace ), DK_EXPORT( isxdigit ), DK_EXPORT( isprint ), DK_EXPORT( towupper ), DK_EXPORT( towlower ),
    DK_EXPORT( strtoul ), NT_AS( strtol, dk_strtoul ), DK_EXPORT( atoi ), NT_AS( atol, dk_atoi ),
    DK_EXPORT( _vsnprintf ), DK_EXPORT( _vsnwprintf ), DK_EXPORT( vsprintf ), DK_EXPORT( vsprintf_s ), DK_EXPORT( vswprintf_s ), DK_EXPORT( _vsnprintf_s ),
    DK_EXPORT( _vsnwprintf_s ), DK_EXPORT( sprintf ), DK_EXPORT( _snprintf ), DK_EXPORT( sprintf_s ), DK_EXPORT( _snprintf_s ), DK_EXPORT( swprintf ), DK_EXPORT( _snwprintf ), DK_EXPORT( swprintf_s ),
    DK_EXPORT( DbgPrint ), DK_EXPORT( DbgPrintEx ), DK_EXPORT( vDbgPrintEx ), NT_AS( DbgBreakPoint, nt_success ), NT_AS( DbgBreakPointWithStatus, nt_success ),
    DK_EXPORT( RtlInitUnicodeStringEx ), DK_EXPORT( RtlInitAnsiString ), NT_AS( RtlInitString, dk_RtlInitAnsiString ), DK_EXPORT( RtlCopyUnicodeString ),
    DK_EXPORT( RtlAppendUnicodeToString ), DK_EXPORT( RtlAppendUnicodeStringToString ), DK_EXPORT( RtlCompareUnicodeString ), DK_EXPORT( RtlEqualUnicodeString ),
    DK_EXPORT( RtlEqualString ), DK_EXPORT( RtlUpcaseUnicodeChar ), DK_EXPORT( RtlUpcaseUnicodeString ), DK_EXPORT( RtlFreeUnicodeString ),
    NT_AS( RtlFreeAnsiString, dk_RtlFreeUnicodeString ), DK_EXPORT( RtlUnicodeStringToAnsiString ), DK_EXPORT( RtlAnsiStringToUnicodeString ),
    DK_EXPORT( RtlxUnicodeStringToAnsiSize ), DK_EXPORT( RtlxAnsiStringToUnicodeSize ), DK_EXPORT( RtlIntegerToUnicodeString ), DK_EXPORT( RtlUnicodeStringToInteger ),
    // 설정, 객체, IRP, 장치
    DK_EXPORT( IoOpenDeviceRegistryKey ), DK_EXPORT( ZwOpenKey ), DK_EXPORT( ZwCreateKey ), DK_EXPORT( ZwCreateFile ), DK_EXPORT( ZwClose ), DK_EXPORT( ZwQueryValueKey ),
    DK_EXPORT( ZwSetValueKey ), NT_AS( ZwFlushKey, nt_success ), NT_AS( ZwDeleteKey, nt_success ), NT_AS( ZwDeleteValueKey, nt_success ),
    NT_AS( ZwEnumerateKey, nt_not_supported ), NT_AS( ZwEnumerateValueKey, nt_not_supported ), NT_AS( ZwQueryKey, nt_not_supported ),
    NT_AS( ZwOpenFile, dk_ZwOpenKey ), NT_AS( ZwReadFile, nt_not_supported ), NT_AS( ZwWriteFile, nt_not_supported ), NT_AS( ZwQueryInformationFile, nt_not_supported ),
    DK_EXPORT( RtlQueryRegistryValues ), DK_EXPORT( RtlWriteRegistryValue ), NT_AS( RtlDeleteRegistryValue, nt_success ), NT_AS( RtlCheckRegistryKey, nt_not_supported ),
    DK_EXPORT( ObReferenceObjectByHandle ), DK_EXPORT( ObfReferenceObject ), DK_EXPORT( ObfDereferenceObject ),
    DK_EXPORT( IoInitializeIrp ), DK_EXPORT( IoAllocateIrp ), DK_EXPORT( IoFreeIrp ), DK_EXPORT( IoReuseIrp ), DK_EXPORT( IoCancelIrp ),
    DK_EXPORT( IoBuildSynchronousFsdRequest ), DK_EXPORT( IoBuildDeviceIoControlRequest ), NT_AS( PoCallDriver, dk_IofCallDriver ),
    DK_EXPORT( IoGetAttachedDeviceReference ), NT_AS( IoGetAttachedDevice, dk_IoGetAttachedDeviceReference ), DK_EXPORT( IoAttachDeviceToDeviceStackSafe ),
    DK_EXPORT( IoCreateDeviceSecure ), NT_AS( WdmlibIoCreateDeviceSecure, dk_IoCreateDeviceSecure ), NT_AS( IoCreateSymbolicLink, nt_success ), NT_AS( IoDeleteSymbolicLink, nt_success ),
    DK_EXPORT( IoRegisterDeviceInterface ), NT_AS( IoSetDeviceInterfaceState, nt_success ), NT_AS( IoInvalidateDeviceState, nt_success ),
    NT_AS( IoInvalidateDeviceRelations, nt_success ), DK_EXPORT( IoConnectInterruptEx ), DK_EXPORT( IoDisconnectInterruptEx ), DK_EXPORT( IoGetDeviceObjectPointer ),
    NT_AS( IoWMIRegistrationControl, nt_success ), NT_AS( IoWMIWriteEvent, nt_not_supported ), NT_AS( IoAllocateErrorLogEntry, nt_null ), NT_AS( IoWriteErrorLogEntry, nt_success ),
    NT_AS( IoRegisterShutdownNotification, nt_success ), NT_AS( IoUnregisterShutdownNotification, nt_success ),
    NT_AS( IoRegisterPlugPlayNotification, nt_not_supported ), NT_AS( IoUnregisterPlugPlayNotification, nt_success ), NT_AS( IoUnregisterPlugPlayNotificationEx, nt_success ),
    NT_AS( IoRegisterDriverReinitialization, nt_success ), NT_AS( IoRegisterBootDriverReinitialization, nt_success ),
    NT_AS( PoStartNextPowerIrp, nt_success ), NT_AS( PoRequestPowerIrp, nt_not_supported ), NT_AS( PoSetPowerState, nt_one ), NT_AS( PoRegisterPowerSettingCallback, nt_not_supported ),
    NT_AS( PoUnregisterPowerSettingCallback, nt_success ), NT_AS( PoSetSystemState, nt_success ), NT_AS( PoRegisterDeviceForIdleDetection, nt_null ),
    NT_AS( ExCreateCallback, nt_not_supported ), NT_AS( ExRegisterCallback, nt_null ), NT_AS( ExUnregisterCallback, nt_success ),
    NT_AS( KeRegisterBugCheckReasonCallback, nt_one ), NT_AS( KeDeregisterBugCheckReasonCallback, nt_one ), NT_AS( KeRegisterBugCheckCallback, nt_one ), NT_AS( KeDeregisterBugCheckCallback, nt_one ),
    NT_AS( KeRegisterProcessorChangeCallback, nt_null ), NT_AS( KeDeregisterProcessorChangeCallback, nt_success ),
    // 버전, 프로세서
    DK_EXPORT( RtlGetVersion ), DK_EXPORT( RtlVerifyVersionInfo ), DK_EXPORT( VerSetConditionMask ), DK_EXPORT( PsGetVersion ), DK_EXPORT( RtlIsNtDdiVersionAvailable ), DK_EXPORT( IoIsWdmVersionAvailable ),
    DK_EXPORT( KeQueryActiveProcessors ), DK_EXPORT( KeQueryActiveProcessorCount ), NT_AS( KeQueryActiveProcessorCountEx, nt_one ), NT_AS( KeQueryMaximumProcessorCount, nt_one ),
    NT_AS( KeQueryMaximumProcessorCountEx, nt_one ), NT_AS( KeQueryActiveGroupCount, nt_one ), NT_AS( KeQueryMaximumGroupCount, nt_one ), NT_AS( KeQueryGroupAffinity, dk_KeQueryActiveProcessors ),
    NT_AS( KeQueryHighestNodeNumber, nt_success ), NT_AS( KeGetCurrentNodeNumber, nt_success ), DK_EXPORT( KeQueryNodeActiveAffinity ),
    DK_EXPORT( KeGetCurrentProcessorNumberEx ), DK_EXPORT( KeGetProcessorNumberFromIndex ), NT_AS( KeGetProcessorIndexFromNumber, nt_success ),
    NT_AS( KeSetSystemAffinityThread, nt_success ), NT_AS( KeSetSystemAffinityThreadEx, nt_one ), NT_AS( KeRevertToUserAffinityThread, nt_success ), NT_AS( KeRevertToUserAffinityThreadEx, nt_success ),
    NT_AS( KeSetSystemGroupAffinityThread, nt_success ), NT_AS( KeRevertToUserGroupAffinityThread, nt_success ), NT_AS( KeSetPriorityThread, nt_success ), NT_AS( KeSetBasePriorityThread, nt_success ),
    DK_EXPORT( KeGetCurrentThread ), NT_AS( PsGetCurrentThread, dk_KeGetCurrentThread ), DK_EXPORT( PsGetCurrentThreadId ), DK_EXPORT( PsGetCurrentProcessId ),
    NT_AS( KeSetTargetProcessorDpc, nt_success ), DK_EXPORT( KeSetTargetProcessorDpcEx ), NT_AS( KeSetImportanceDpc, nt_success ), NT_AS( KeInitializeThreadedDpc, dk_KeInitializeDpc ),
    NT_AS( KeSaveExtendedProcessorState, nt_success ), NT_AS( KeRestoreExtendedProcessorState, nt_success ), NT_AS( KeSaveFloatingPointState, nt_success ), NT_AS( KeRestoreFloatingPointState, nt_success ),
    NT_AS( RtlGetEnabledExtendedFeatures, nt_null ), NT_AS( KeFlushIoBuffers, nt_success ), NT_AS( KeInvalidateAllCaches, nt_one ),
    // 그 밖
    DK_EXPORT( RtlRandomEx ), NT_AS( RtlRandom, dk_RtlRandomEx ), DK_EXPORT( ExUuidCreate ), DK_EXPORT( KeBugCheckEx ), DK_EXPORT( KeBugCheck ), DK_EXPORT( MmGetSystemRoutineAddress ),
    DK_EXPORT( RtlInitializeBitMap ), DK_EXPORT( RtlTestBit ), DK_EXPORT( RtlSetBit ), DK_EXPORT( RtlClearBit ), DK_EXPORT( RtlSetBits ), DK_EXPORT( RtlClearBits ),
    DK_EXPORT( RtlSetAllBits ), DK_EXPORT( RtlClearAllBits ), DK_EXPORT( RtlNumberOfSetBits ), DK_EXPORT( RtlFindClearBits ), DK_EXPORT( RtlFindClearBitsAndSet ), DK_EXPORT( _purecall ),
    DK_EXPORT( EtwRegister ), NT_AS( EtwUnregister, nt_success ), NT_AS( EtwWrite, nt_success ), NT_AS( EtwWriteEx, nt_success ), NT_AS( EtwWriteTransfer, nt_success ), NT_AS( EtwWriteString, nt_success ),
    NT_AS( EtwEventEnabled, nt_null ), NT_AS( EtwProviderEnabled, nt_null ), NT_AS( EtwSetInformation, nt_success ), NT_AS( EtwActivityIdControl, nt_success ),
    NT_AS( WmiTraceMessage, nt_success ), NT_AS( WmiTraceMessageVa, nt_success ), NT_AS( WmiQueryTraceInformation, nt_not_supported ),
    DK_EXPORT( __C_specific_handler ), DK_EXPORT( __chkstk ), DK_EXPORT( RtlPcToFileHeader ), NT_AS( RtlLookupFunctionEntry, nt_null ), NT_AS( RtlVirtualUnwind, nt_null ),
    NT_AS( RtlUnwindEx, nt_null ), NT_AS( RtlUnwind, nt_null ), NT_AS( RtlCaptureContext, nt_null ), NT_AS( RtlCaptureStackBackTrace, nt_null ), NT_AS( ExRaiseStatus, dk_KeBugCheck ),
    NT_AS( ExRaiseDatatypeMisalignment, dk_KeBugCheck ), NT_AS( ExRaiseAccessViolation, dk_KeBugCheck ), NT_AS( PsGetCurrentProcess, nt_null ), NT_AS( IoGetCurrentProcess, nt_null ),
    NT_AS( ExGetPreviousMode, nt_null ), NT_AS( ExIsProcessorFeaturePresent, nt_one ), NT_AS( SeSinglePrivilegeCheck, nt_one ),
    // 변수
    NT_AS( KeNumberProcessors, &gs_KeNumberProcessors ), NT_AS( KdDebuggerEnabled, &gs_KdDebuggerEnabled ), NT_AS( KdDebuggerNotPresent, &gs_KdDebuggerNotPresent ),
    NT_AS( NtBuildNumber, &gs_NtBuildNumber ), NT_AS( InitSafeBootMode, &gs_InitSafeBootMode ), NT_AS( PsThreadType, &gs_objectTypePointer ), NT_AS( ExEventObjectType, &gs_objectTypePointer ),
    NT_AS( IoFileObjectType, &gs_objectTypePointer ), NT_AS( MmHighestUserAddress, &gs_MmHighestUserAddress ), NT_AS( MmSystemRangeStart, &gs_MmSystemRangeStart ),
};

/**
 *  드라이버가 바라는 ntoskrnl.exe, hal.dll 함수나 변수의 주소 찾기
 *
 *  입력   : name (const char*) - 함수의 이름
 *  반환   : void* - 주소. 없으면 NULL
 *  콜스택 : 드라이버(.sys) 올리기 → 임포트 잇기 → dk_find_export() → DriverNtos_Find()
 *  호출하는 곳 : dk_find_export(), nd_NdisEqualUnicodeString(), DriverNdis_Find()
 *  호출하는 함수 : strcmp()
 */
void* DriverNtos_Find( const char* name )
{
    for( unsigned i = 0 ; i < sizeof( gs_exports ) / sizeof( gs_exports[ 0 ] ) ; i++ )
        if( strcmp( gs_exports[ i ].name, name ) == 0 ) return gs_exports[ i ].function;
    return NULL;
}

/**
 *  IoBuild…Request()로 만든 요청이 끝났을 때 마무리하기 : 결과를 적고, 요청을 없애고, 이벤트를 켠다
 *
 *  입력   : irp (IRP*) - 요청(IRP)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_IofCompleteRequest() → DriverNtos_CompleteBuiltIrp()
 *           또는 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (콜백) dm_bus_dispatch() → DriverKernel_CompleteRequest() → dk_IofCompleteRequest() → DriverNtos_CompleteBuiltIrp()
 *  호출하는 곳 : dk_IofCompleteRequest()
 *  호출하는 함수 : FreeMemory(), dk_KeSetEvent()
 */
void DriverNtos_CompleteBuiltIrp( IRP* irp )
{
    if( irp->UserIosb ) *irp->UserIosb = irp->IoStatus;
    KEVENT* event = irp->UserEvent;
    FreeMemory( irp );
    if( event ) dk_KeSetEvent( event, 0, FALSE );
}

/**
 *  부팅할 때 시각을 읽고 KUSER_SHARED_DATA 만들기
 *
 *  기능   : 시계의 날짜가 이상하면 2025년 1월 1일로 본다.
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → DriverKernel_Initialize() → DriverNtos_Initialize()
 *  호출하는 곳 : DriverKernel_Initialize()
 *  호출하는 함수 : InitializeSpinLock(), ReadRTCDate(), ReadRTCTime(), nt_days(), GetTickCount(), nt_map_shared_data()
 */
void DriverNtos_Initialize( void )
{
    WORD year;
    BYTE month, day, week, hour, minute, second;
    InitializeSpinLock( &gs_timerLock );
    InitializeSpinLock( &gs_workLock );
    ReadRTCDate( &year, &month, &day, &week );
    ReadRTCTime( &hour, &minute, &second );
    if( year < 1601 || month < 1 || month > 12 || day < 1 ) { year = 2025; month = day = 1; }
    gs_bootTime = ( ( ( nt_days( year, month, day ) * 24 + hour ) * 60 + minute ) * 60 + second ) * 10000000ULL - GetTickCount() * 10000;
    nt_map_shared_data();
}

/**
 *  첫 드라이버 파일을 올릴 때 타이머와 작업 태스크 3개 시작하기
 *
 *  기능   : 첫 드라이버 파일을 적재할 때 타이머와 작업 태스크를 시작한다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind_all() → dm_bind() → dm_start_file() → DriverKernel_Load() → DriverNtos_Start()
 *  호출하는 곳 : DriverKernel_Load()
 *  호출하는 함수 : CreateTask(), nt_worker_task()(주소를 넘김)
 */
void DriverNtos_Start( void )
{
    if( gs_started ) return;
    gs_started = TRUE;
    for( int i = 0 ; i < NT_WORKERS ; i++ )
        // [비트] TASK_FLAGS_MEDIUM, TASK_FLAGS_THREAD, TASK_FLAGS_SYSTEM 표시를 함께 쓴다
        CreateTask( TASK_FLAGS_MEDIUM | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM, 0, 0, ( QWORD )nt_worker_task, TASK_LOADBALANCINGID );
}
