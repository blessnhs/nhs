/**
 *  파일 : DriverGuard.c
 *
 *  전체 기능 : 컴퓨터를 멈추게 한 드라이버 파일(.sys)을 다음부터 시작하지 않게 하기
 *    드라이버는 커널과 같은 권한으로 돌아서 잘못되면 부팅할 때마다 멈출 수 있다. 그래서 처음 보는 드라이버는
 *    시작하기 전에 "시작하는 중"이라고 디스크에 적고, 시작했으면 "시험 중", 15초 동안 문제가 없으면 "좋음"으로 바꾼다
 *    시작하는 중에 컴퓨터가 꺼졌거나 시험 중에 드라이버 안에서 오류가 났으면 벌점 3, 시험 중에 꺼졌으면 2,
 *    좋음이 된 뒤의 오류는 1이다
 *    벌점이 3이 되면 막는다. 정상으로 끄거나 다시 시작하면 벌점이 없다
 *    기록은 드라이버가 있는 디스크의 WinApps/driver_state.txt에 한 줄에 하나씩 있다:
 *      상태(S 시작하는 중, T 시험 중, G 좋음, B 막음, D 사용자가 끔) 벌점 파일의 검사값 경로(드라이브 글자 없이)
 *    파일의 내용이 바뀌면 새 드라이버로 본다. 사용자가 끈 것(D)은 바뀌어도 꺼져 있다
 */
#include "DriverGuard.h"
#include "DriverKernel.h"
#include "DriverInf.h"
#include "DebugLog.h"
#include "DynamicMemory.h"
#include "FS/vfs.h"
#include "Utility.h"

#define DG_MAX_ENTRIES      64
#define DG_MAX_TRIALS       DK_MAX_IMAGES
#define DG_TRIAL_MS         15000
#define DG_START_MS         30000       // 시작하는 데 이보다 오래 걸리면 멈춘 것으로 본다
#define DG_LIMIT            3
#define DG_HASH_BYTES       ( 256 * 1024 )

typedef struct { char state; int strikes; DWORD hash; char path[ 124 ]; } DG_ENTRY;     // path는 "/WinApps/..."
typedef struct { DG_ENTRY entry[ DG_MAX_ENTRIES ]; int count; } DG_TABLE;
typedef struct { char path[ 128 ]; QWORD since; } DG_TRIAL;

static MUTEX_CREATE( gs_guardLock );
static DG_TRIAL      gs_trials[ DG_MAX_TRIALS ];        // 이번에 켠 뒤로 시험 중인 드라이버
static char          gs_starting[ 128 ];                // 지금 시작하고 있는 드라이버
static volatile QWORD gs_startingAt;
static char          gs_crashed[ 128 ];
static volatile int  gs_crashState;                     // 0 없음, 1 적는 중, 2 저장해야 한다

static void dg_state_path( char drive, char* out ) { sprintf( out, "%c:/WinApps/driver_state.txt", drive ); }

/**
 *  디스크의 기록 읽기
 *
 *  입력   : drive (char) - 드라이브 글자
 *  출력   : t (DG_TABLE*) - 기록. 파일이 없으면 빈 표
 *  호출하는 함수 : VFS_ReadFile()
 */
static void dg_load( char drive, DG_TABLE* t )
{
    char path[ 64 ];
    QWORD read = 0;
    const int capacity = DG_MAX_ENTRIES * 160;
    t->count = 0;
    dg_state_path( drive, path );
    char* text = ( char* )AllocateMemory( capacity + 1 );
    if( !text ) return;
    if( VFS_GetFileSize( path ) == 0 || !VFS_ReadFile( path, text, capacity, &read ) ) read = 0;
    text[ read ] = '\0';
    for( char* p = text ; *p && t->count < DG_MAX_ENTRIES ; )
    {
        DG_ENTRY* e = &t->entry[ t->count ];
        char* end = p;
        while( *end && *end != '\n' ) end++;
        char* next = *end ? end + 1 : end;
        while( end > p && ( end[ -1 ] == '\r' || end[ -1 ] == ' ' ) ) end--;
        *end = '\0';
        // "T 0 1234ABCD /WinApps/Drivers/x.sys"
        if( end - p > 14 && p[ 1 ] == ' ' && p[ 3 ] == ' ' && p[ 12 ] == ' ' && p[ 13 ] == '/' && ( p[ 0 ] == 'S' || p[ 0 ] == 'T' || p[ 0 ] == 'G' || p[ 0 ] == 'B' || p[ 0 ] == 'D' ) )
        {
            e->state = p[ 0 ];
            e->strikes = p[ 2 ] - '0';
            e->hash = 0;
            for( int i = 4 ; i < 12 ; i++ )
                // [비트] 16진수 한 글자가 4비트다
                e->hash = ( e->hash << 4 ) | ( DWORD )( p[ i ] <= '9' ? p[ i ] - '0' : ( p[ i ] & 0x5F ) - 'A' + 10 );
            Inf_CopyText( e->path, p + 13, sizeof( e->path ) );
            t->count++;
        }
        p = next;
    }
    FreeMemory( text );
}

static BOOL dg_save( char drive, const DG_TABLE* t )
{
    char path[ 64 ];
    int n = 0;
    char* text = ( char* )AllocateMemory( DG_MAX_ENTRIES * 160 );
    if( !text ) return FALSE;
    for( int i = 0 ; i < t->count ; i++ )
        n += sprintf( text + n, "%c %d %08X %s\r\n", t->entry[ i ].state, t->entry[ i ].strikes, t->entry[ i ].hash, t->entry[ i ].path );
    dg_state_path( drive, path );
    BOOL ok = n ? VFS_WriteFile( path, text, n ) : ( VFS_GetFileSize( path ) == 0 || VFS_DeleteFile( path ) );
    FreeMemory( text );
    if( !ok ) DebugLog_Write( "DRIVER", "Cannot write %s: a driver that stops the computer cannot be blocked", path );
    return ok;
}

static DG_ENTRY* dg_find( DG_TABLE* t, const char* path )
{
    for( int i = 0 ; i < t->count ; i++ )
        if( Inf_CompareText( t->entry[ i ].path, path + 2 ) == 0 ) return &t->entry[ i ];
    return NULL;
}

static DWORD dg_hash( const char* path )
{
    QWORD size = VFS_GetFileSize( path ), read = 0;
    DWORD hash = 0x811C9DC5U ^ ( DWORD )size;
    BYTE* data = ( BYTE* )AllocateMemory( DG_HASH_BYTES );
    if( data && VFS_ReadFile( path, data, MIN( size, DG_HASH_BYTES ), &read ) )
        // [비트] FNV-1a: 바이트마다 XOR 하고 소수를 곱한다
        for( QWORD i = 0 ; i < read ; i++ ) hash = ( hash ^ data[ i ] ) * 0x01000193U;
    if( data ) FreeMemory( data );
    return hash;
}

static DG_TRIAL* dg_trial( const char* path )
{
    for( int i = 0 ; i < DG_MAX_TRIALS ; i++ )
        if( Inf_CompareText( gs_trials[ i ].path, path ) == 0 ) return &gs_trials[ i ];
    return NULL;
}

/**
 *  한 드라이버의 기록 바꾸기
 *
 *  입력   : path (const char*) - .sys의 경로
 *           state (char) - 새 상태, 0 = 기록을 지운다
 *           strikes (int) - 벌점
 *           hash (DWORD) - 파일의 검사값
 *  반환   : BOOL - 저장했으면 TRUE
 */
static BOOL dg_put( const char* path, char state, int strikes, DWORD hash )
{
    BOOL ok = FALSE;
    DG_TABLE* t = ( DG_TABLE* )AllocateMemory( sizeof( DG_TABLE ) );
    if( !t ) return FALSE;
    dg_load( path[ 0 ], t );
    DG_ENTRY* e = dg_find( t, path );
    if( !state )
    {
        if( e ) *e = t->entry[ --t->count ];
        ok = e ? dg_save( path[ 0 ], t ) : TRUE;
    }
    else
    {
        if( !e )
        {
            if( t->count == DG_MAX_ENTRIES )            // 없어진 파일의 기록부터 지운다
                for( int i = 0 ; i < t->count && !e ; i++ )
                {
                    char old[ 128 ];
                    sprintf( old, "%c:%s", path[ 0 ], t->entry[ i ].path );
                    if( VFS_GetFileSize( old ) == 0 ) e = &t->entry[ i ];
                }
            else e = &t->entry[ t->count++ ];
        }
        if( e )
        {
            e->state = state;
            e->strikes = MIN( strikes, 9 );
            e->hash = hash;
            Inf_CopyText( e->path, path + 2, sizeof( e->path ) );
            ok = dg_save( path[ 0 ], t );
        }
    }
    FreeMemory( t );
    return ok;
}

static BOOL dg_get( const char* path, DG_ENTRY* out )
{
    BOOL found = FALSE;
    DG_TABLE* t = ( DG_TABLE* )AllocateMemory( sizeof( DG_TABLE ) );
    if( !t ) return FALSE;
    dg_load( path[ 0 ], t );
    DG_ENTRY* e = dg_find( t, path );
    if( e ) { *out = *e; found = TRUE; }
    FreeMemory( t );
    return found;
}

/**
 *  드라이버를 시작해도 되는지 보고, 처음이면 시험 중이라고 적기
 *
 *  입력   : path (const char*) - .sys의 경로 ("X:/...")
 *           capacity (int) - detail의 크기
 *  출력   : detail (char*) - 시작하면 안 되는 이유
 *  반환   : BOOL - 시작해도 되면 TRUE
 *  콜스택 : … → dm_bind() → dm_start_file() → DriverGuard_Begin()
 */
BOOL DriverGuard_Begin( const char* path, char* detail, int capacity )
{
    DG_ENTRY e;
    if( !path[ 0 ] || path[ 1 ] != ':' || VFS_GetFileSize( path ) == 0 ) return TRUE;    // 없는 파일은 적재할 때 알린다
    Lock( &gs_guardLock );
    DWORD hash = dg_hash( path );
    BOOL known = dg_get( path, &e ), run = TRUE;
    if( known && e.state != 'D' && e.hash != hash ) known = FALSE;      // 새 파일이다
    if( known && e.state == 'D' )
    {
        Inf_CopyText( detail, "The user turned this driver off", capacity );
        run = FALSE;
    }
    else if( known && ( e.state == 'S' || e.state == 'T' ) && !dg_trial( path ) )
    {
        // 시작하는 중에 꺼졌으면 드라이버가 멈춘 것이다. 시험 중에 꺼졌으면 사용자가 껐을 수도 있으므로 한 번 더 해 본다
        e.strikes = ( e.state == 'S' ) ? DG_LIMIT : e.strikes + 2;
        DebugLog_Write( "DRIVER", "GUARD %s: the computer stopped while this driver was new (%d)", path, e.strikes );
        e.state = e.strikes >= DG_LIMIT ? 'B' : 'T';
        if( e.state == 'B' ) dg_put( path, 'B', e.strikes, hash );
    }
    if( run && known && e.state == 'B' )
    {
        Inf_CopyText( detail, "Blocked: this driver stopped the computer. Turn it on again or install a fixed file", capacity );
        run = FALSE;
    }
    if( run )
    {
        if( !known || e.state == 'S' || e.state == 'T' )
        {
            dg_put( path, 'S', known ? e.strikes : 0, hash );
            DG_TRIAL* t = dg_trial( path );
            if( !t ) t = dg_trial( "" );                // 빈 칸
            if( t )
            {
                t->since = GetTickCount();
                Inf_CopyText( t->path, path, sizeof( t->path ) );
            }
        }
        Inf_CopyText( gs_starting, path, sizeof( gs_starting ) );
        gs_startingAt = GetTickCount() | 1;
    }
    Unlock( &gs_guardLock );
    return run;
}

void DriverGuard_End( const char* path, BOOL started )
{
    Lock( &gs_guardLock );
    gs_startingAt = 0;
    DG_TRIAL* t = path[ 0 ] ? dg_trial( path ) : NULL;
    if( t && !started )                                 // 오류 번호를 돌려주고 끝났다. 멈추게 한 것이 아니다
    {
        t->path[ 0 ] = '\0';
        dg_put( path, 0, 0, 0 );
    }
    else if( t )
    {
        DG_ENTRY e;
        t->since = GetTickCount();
        if( dg_get( path, &e ) && e.state == 'S' ) dg_put( path, 'T', e.strikes, e.hash );
    }
    Unlock( &gs_guardLock );
}

void DriverGuard_Stopped( const char* path )
{
    Lock( &gs_guardLock );
    DG_TRIAL* t = path[ 0 ] ? dg_trial( path ) : NULL;
    if( t )
    {
        t->path[ 0 ] = '\0';
        dg_put( path, 0, 0, 0 );
    }
    Unlock( &gs_guardLock );
}

BOOL DriverGuard_Set( const char* path, BOOL enabled )
{
    Lock( &gs_guardLock );
    DG_TRIAL* t = dg_trial( path );
    if( t ) t->path[ 0 ] = '\0';
    BOOL ok = dg_put( path, enabled ? 0 : 'D', 0, enabled ? 0 : dg_hash( path ) );
    Unlock( &gs_guardLock );
    return ok;
}

/**
 *  드라이버 안에서 커널 오류가 났으면 기억하기. 디스크에는 dg_task()가 적는다
 *
 *  입력   : rip (QWORD) - 오류가 난 곳
 *           caller (QWORD) - 그곳을 부른 것이 확실한 곳, 0 = 모른다 (드라이버가 커널 함수에 잘못된 값을 준 경우)
 *  콜스택 : CPU 예외 → CommonExceptionHandler() → CrashDump_Report() → DriverGuard_NoteCrash()
 *  호출하는 함수 : dk_image_from_address()
 */
void DriverGuard_NoteCrash( QWORD rip, QWORD caller )
{
    const DRIVER_IMAGE* image = dk_image_from_address( rip );
    if( !image && caller ) image = dk_image_from_address( caller );
    if( !image || !__sync_bool_compare_and_swap( &gs_crashState, 0, 1 ) ) return;
    Inf_CopyText( gs_crashed, image->path, sizeof( gs_crashed ) );
    __atomic_store_n( &gs_crashState, 2, __ATOMIC_RELEASE );
}

static void dg_strike( const char* path, int trial, const char* why )
{
    DG_ENTRY e;
    if( !dg_get( path, &e ) || e.state == 'B' || e.state == 'D' ) return;
    e.strikes += ( e.state == 'G' ) ? 1 : trial;
    BOOL block = e.strikes >= DG_LIMIT;
    dg_put( path, block ? 'B' : e.state, e.strikes, e.hash );
    DebugLog_Write( "DRIVER", "GUARD %s %s (%d)%s", path, why, e.strikes, block ? " - blocked from the next start" : "" );
}

/**
 *  시험 기간이 끝난 드라이버와 오류를 낸 드라이버를 디스크에 적는 태스크
 *
 *  기능   : 드라이버를 시작하는 태스크가 드라이버 안에서 멈출 수 있으므로 따로 돈다. 커널 오류가 난 코어는
 *           멈추고 그 코어의 태스크도 함께 멈추므로, 서로 다른 코어에서 두 개가 돈다
 *  콜스택 : DriverManager_Boot() → DriverGuard_Start() → (태스크) dg_task()
 */
static void dg_task( void )
{
    while( TRUE )
    {
        if( __sync_bool_compare_and_swap( &gs_crashState, 2, 3 ) )
        {
            // 시작하던 태스크가 죽었으면 잠금은 아무도 잡고 있지 않다 (드라이버를 부르는 동안에는 잡지 않는다)
            Lock( &gs_guardLock );
            dg_strike( gs_crashed, DG_LIMIT, "crashed" );
            DG_TRIAL* t = dg_trial( gs_crashed );
            if( t ) t->path[ 0 ] = '\0';
            gs_startingAt = 0;
            Unlock( &gs_guardLock );
            gs_crashState = 0;
        }
        QWORD now = GetTickCount(), at = gs_startingAt;
        if( at && now > at && now - at >= DG_START_MS )
        {
            Lock( &gs_guardLock );
            if( gs_startingAt == at )
            {
                gs_startingAt = 0;
                dg_strike( gs_starting, DG_LIMIT, "does not finish starting" );
                DG_TRIAL* t = dg_trial( gs_starting );
                if( t ) t->path[ 0 ] = '\0';
            }
            Unlock( &gs_guardLock );
        }
        for( int i = 0 ; i < DG_MAX_TRIALS ; i++ )
        {
            DG_TRIAL* t = &gs_trials[ i ];
            if( !t->path[ 0 ] || now < t->since || now - t->since < DG_TRIAL_MS || gs_startingAt ) continue;
            DG_ENTRY e;
            Lock( &gs_guardLock );
            if( t->path[ 0 ] && dg_get( t->path, &e ) && e.state == 'T' ) dg_put( t->path, 'G', 0, e.hash );
            t->path[ 0 ] = '\0';
            Unlock( &gs_guardLock );
        }
        Sleep( 250 );
    }
}

void DriverGuard_Start( void )
{
    int count = 0;
    for( int i = 0 ; i < 256 && count < 2 ; i++ )
    {
        if( !IsOnlineAPICID( ( WORD )i ) ) continue;
        // [비트] TASK_FLAGS_LOW, TASK_FLAGS_THREAD, TASK_FLAGS_SYSTEM 표시를 함께 쓴다
        CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM, 0, 0, ( QWORD )dg_task, ( WORD )i );
        count++;
    }
    if( !count ) CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM, 0, 0, ( QWORD )dg_task, TASK_LOADBALANCINGID );
}

/**
 *  정상으로 끄는 중이므로 시험 중인 드라이버를 좋음으로 바꾸기
 *
 *  콜스택 : … → ACPI_Shutdown(), ACPI_Reboot() → DriverGuard_Shutdown()
 */
void DriverGuard_Shutdown( void )
{
    DG_ENTRY e;
    // 멈춘 드라이버가 있으면 그대로 둔다: 다음에 벌점이 된다
    if( gs_startingAt || gs_crashState ) return;
    for( int i = 0 ; i < DG_MAX_TRIALS ; i++ )
    {
        if( !gs_trials[ i ].path[ 0 ] ) continue;
        Lock( &gs_guardLock );
        if( gs_trials[ i ].path[ 0 ] && dg_get( gs_trials[ i ].path, &e ) && e.state == 'T' ) dg_put( gs_trials[ i ].path, 'G', 0, e.hash );
        gs_trials[ i ].path[ 0 ] = '\0';
        Unlock( &gs_guardLock );
    }
}
