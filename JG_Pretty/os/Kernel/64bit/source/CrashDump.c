/*
 * CrashDump.c - 예외가 났을 때 원인을 찾는 데 필요한 정보를 모아 남긴다.
 *
 * 규칙: 메모리 할당을 하지 않고, 읽기 전에 페이지가 있는지 확인한다. 기록하다가 또 예외가 나면
 *       CrashDump_Enter()가 알아채고 짧은 기록만 남긴다.
 */
#include "CrashDump.h"
#include "DebugLog.h"
#include "DriverManager.h"
#include "MultiProcessor.h"
#include "Utility.h"
#include "WIN32/PELoader.h"

#define CD_LINES      30
#define CD_LINE_LEN   112
#define CD_FRAMES     16
#define CD_SCAN_WORDS 1024

static volatile BYTE g_cdDepth[ MAXPROCESSORCOUNT ];
static volatile BYTE g_cdLock;
static volatile DWORD g_cdCount;
static char g_cdLine[ CD_LINES ][ CD_LINE_LEN ];
static const char* g_cdLinePtr[ CD_LINES ];
static int  g_cdLines;

/* ---------------------------------------------------------------------------
 * 안전한 메모리 읽기
 * ------------------------------------------------------------------------- */
static BOOL cd_canonical( QWORD addr )
{
    QWORD top = addr >> 47;
    return ( top == 0 || top == 0x1FFFF ) ? TRUE : FALSE;
}

/* 페이지 테이블을 직접 따라가 읽을 수 있는 주소인지 본다. 커널은 물리 주소를 그대로 매핑한다. */
static BOOL cd_page_present( QWORD addr )
{
#ifdef CRASHDUMP_HOST
    return CrashDumpHost_Readable( addr );
#else
    QWORD cr3, cr4, table, entry;
    int level;

    if( !cd_canonical( addr ) )
        return FALSE;
    __asm__ volatile( "mov %%cr3, %0" : "=r"( cr3 ) );
    __asm__ volatile( "mov %%cr4, %0" : "=r"( cr4 ) );
    table = cr3 & 0x000FFFFFFFFFF000ULL;
    for( level = ( cr4 & ( 1ULL << 12 ) ) ? 4 : 3 ; level >= 0 ; level-- )
    {
        entry = ( ( volatile QWORD* )table )[ ( addr >> ( 12 + 9 * level ) ) & 511 ];
        if( ( entry & 1 ) == 0 )
            return FALSE;
        if( ( level == 1 || level == 2 ) && ( entry & 0x80 ) )      /* 2MB, 1GB 페이지 */
            return TRUE;
        table = entry & 0x000FFFFFFFFFF000ULL;
    }
    return TRUE;
#endif
}

static BOOL cd_readable( QWORD addr, DWORD len )
{
    if( addr + len < addr || !cd_page_present( addr ) )
        return FALSE;
    return ( ( addr >> 12 ) == ( ( addr + len - 1 ) >> 12 ) ) ? TRUE : cd_page_present( addr + len - 1 );
}

static BOOL cd_is_code( QWORD addr )
{
    char name[ 16 ];
    return ( DebugLog_KernelFunctionStart( addr ) != 0 || Win32_ResolveAddress( addr, name, sizeof( name ) ) ||
             DriverKernel_ResolveAddress( addr, name, sizeof( name ) ) ) ? TRUE : FALSE;
}

/* ---------------------------------------------------------------------------
 * 기록
 * ------------------------------------------------------------------------- */
static void cd_line( const char* text )
{
    int len = ( int )strlen( text );
    DebugLog_Write( "CRASH", "%s", text );
    if( g_cdLines >= CD_LINES )
        return;
    if( len >= CD_LINE_LEN ) len = CD_LINE_LEN - 1;
    MemCpy( g_cdLine[ g_cdLines ], text, len );
    g_cdLine[ g_cdLines ][ len ] = '\0';
    g_cdLinePtr[ g_cdLines ] = g_cdLine[ g_cdLines ];
    g_cdLines++;
}

/* 예외 번호와 레지스터로 무엇이 잘못됐는지 풀어 쓴다. */
static void cd_explain( char* out, int vector, QWORD err, const CRASH_REGS* r, QWORD low, QWORD high )
{
    static const char* const regName[ 16 ] = { "RAX", "RBX", "RCX", "RDX", "RDI", "RSI", "RBP", "RSP",
                                               "R8", "R9", "R10", "R11", "R12", "R13", "R14", "R15" };
    const QWORD* reg = &r->rax;
    int i, pos;

    if( high > low && ( vector == 8 || vector == 12 || vector == 14 ) &&
        ( r->rsp < low || ( vector == 14 && r->cr2 < low && r->cr2 + 0x10000 >= low ) ) && r->rsp + 0x10000 >= low )
    {
        SPrintf( out, "Cause: STACK OVERFLOW. RSP=0x%Q is below stack 0x%Q-0x%Q", r->rsp, low, high );
        return;
    }
    switch( vector )
    {
    case 0:
        SPrintf( out, "Cause: integer divide by zero, or the quotient does not fit" );
        break;
    case 3:
        SPrintf( out, "Cause: int3 breakpoint (debug build assertion or __debugbreak)" );
        break;
    case 6:
        SPrintf( out, "Cause: invalid instruction. %s",
                 cd_is_code( r->rip ) ? "ud2/unsupported CPU feature or overwritten code" : "RIP is not in any known code (bad function pointer or return address)" );
        break;
    case 8:
        SPrintf( out, "Cause: double fault. A handler faulted; check the stack first" );
        break;
    case 13:
        if( err != 0 )
        {
            SPrintf( out, "Cause: bad segment selector 0x%Q", err );
            break;
        }
        pos = SPrintf( out, "Cause: general protection." );
        for( i = 0 ; i < 16 && pos < 80 ; i++ )
            if( !cd_canonical( reg[ i ] ) )
                pos += SPrintf( out + pos, " %s=0x%Q", regName[ i ], reg[ i ] );
        SPrintf( out + pos, "%s", pos > 27 ? " is not a valid address" : " Misaligned SSE access or privileged instruction" );
        break;
    case 14:
        SPrintf( out, "Cause: %s %s address 0x%Q%s%s",
                 ( err & 16 ) ? "EXECUTE from" : ( err & 2 ) ? "WRITE to" : "READ from",
                 ( err & 8 ) ? "corrupted page table for" : ( err & 1 ) ? "protected" : "unmapped", r->cr2,
                 r->cr2 < 0x10000 ? " (NULL pointer + offset)" : "",
                 ( err & 16 ) ? " (bad function pointer or return address)" : "" );
        break;
    case 16: case 19:
        SPrintf( out, "Cause: floating point exception was not masked (MXCSR/FCW)" );
        break;
    case 18:
        SPrintf( out, "Cause: machine check. Hardware error (RAM, CPU, PCIe)" );
        break;
    default:
        SPrintf( out, "Cause: exception %d, error 0x%Q", vector, err );
        break;
    }
}

/* addr 바로 앞이 call 명령인가. E8이면 target에 호출한 함수의 주소를 준다. */
static BOOL cd_after_call( QWORD addr, QWORD* target )
{
    const BYTE* p = ( const BYTE* )addr;
    *target = 0;
    if( addr < 8 || !cd_readable( addr - 7, 7 ) )
        return FALSE;
    if( p[ -5 ] == 0xE8 )
    {
        int rel;
        MemCpy( &rel, p - 4, 4 );
        *target = addr + ( long )rel;
        if( cd_is_code( *target ) )
            return TRUE;
    }
    if( p[ -2 ] == 0xFF && ( p[ -1 ] & 0xF8 ) == 0xD0 ) return TRUE;                             /* call reg */
    if( p[ -2 ] == 0xFF && ( p[ -1 ] & 0xF8 ) == 0x10 && ( p[ -1 ] & 7 ) != 4 && ( p[ -1 ] & 7 ) != 5 ) return TRUE;
    if( p[ -3 ] == 0xFF && ( p[ -2 ] & 0xF8 ) == 0x50 && ( p[ -2 ] & 7 ) != 4 ) return TRUE;      /* [reg+8비트] */
    if( p[ -3 ] == 0xFF && p[ -2 ] == 0x14 ) return TRUE;                                        /* [base+index] */
    if( p[ -4 ] == 0xFF && p[ -3 ] == 0x54 ) return TRUE;
    if( p[ -6 ] == 0xFF && ( p[ -5 ] == 0x15 || ( ( p[ -5 ] & 0xF8 ) == 0x90 && ( p[ -5 ] & 7 ) != 4 ) ) ) return TRUE;
    if( p[ -7 ] == 0xFF && ( p[ -6 ] == 0x94 || p[ -6 ] == 0x14 ) ) return TRUE;
    return FALSE;
}

/* 커널과 앱은 프레임 포인터 없이 빌드되므로 스택에서 "call 바로 뒤를 가리키는 값"을 찾는다.
 * 호출한 함수까지 맞으면 '='(확실), 아니면 '?'(지나간 흔적일 수 있음)로 표시한다. */
static void cd_backtrace( const CRASH_REGS* r, QWORD high )
{
    char sym[ 72 ], line[ 128 ];
    int size = ( r->cs == 0x08 || r->cs == 0x18 ) ? 8 : 4;          /* 32비트 앱은 스택이 4바이트 단위 */
    QWORD callee = DebugLog_KernelFunctionStart( r->rip );
    QWORD at = r->rsp & ~( QWORD )( size - 1 );
    int frame = 0, i;

    DebugLog_ResolveSymbol( r->rip, sym, sizeof( sym ) );
    SPrintf( line, " #0  = 0x%016Q %.64s", r->rip, sym );
    cd_line( line );
    for( i = 0 ; i < CD_SCAN_WORDS && frame + 1 < CD_FRAMES ; i++, at += size )
    {
        QWORD value = 0, target;
        BOOL sure;
        if( ( high && at + size > high ) || !cd_readable( at, size ) )
            break;
        MemCpy( &value, ( const void* )at, size );
        if( !cd_is_code( value ) || !cd_after_call( value, &target ) )
            continue;
        sure = ( target != 0 && callee != 0 && target == callee ) ? TRUE : FALSE;
        callee = DebugLog_KernelFunctionStart( value );
        DebugLog_ResolveSymbol( value, sym, sizeof( sym ) );
        frame++;
        SPrintf( line, " #%-2d %c 0x%016Q %.64s", frame, sure ? '=' : '?', value, sym );
        cd_line( line );
    }
}

QWORD CrashDump_TopOfStack( const CRASH_REGS* r )
{
    return cd_readable( r->rsp, 8 ) ? *( const QWORD* )r->rsp : 0;
}

QWORD CrashDump_SureCaller( const CRASH_REGS* r )
{
    QWORD callee = DebugLog_KernelFunctionStart( r->rip ), at = r->rsp & ~7ULL, target;
    int i;
    for( i = 0 ; callee != 0 && i < 16 && cd_readable( at, 8 ) ; i++, at += 8 )
    {
        QWORD value = *( const QWORD* )at;
        if( cd_is_code( value ) && cd_after_call( value, &target ) )
            return target == callee ? value : 0;        /* 첫 후보가 확실하지 않으면 추측하지 않는다 */
    }
    return 0;
}

static void cd_bytes( QWORD rip )
{
    char line[ 128 ];
    int pos, i;
    if( !cd_is_code( rip ) || !cd_readable( rip - 8, 24 ) )
    {
        cd_line( "Code: RIP does not point to readable code" );
        return;
    }
    pos = SPrintf( line, "Code:" );
    for( i = -8 ; i < 16 ; i++ )
        pos += SPrintf( line + pos, i == 0 ? " [%02X]" : " %02X", ( DWORD )( ( const BYTE* )rip )[ i ] );
    cd_line( line );
}

static void cd_stack( const CRASH_REGS* r )
{
    char line[ 128 ];
    int row, i, pos;
    for( row = 0 ; row < 2 ; row++ )
    {
        QWORD at = ( r->rsp & ~7ULL ) + ( QWORD )row * 32;
        if( !cd_readable( at, 32 ) )
        {
            cd_line( "Stack: RSP does not point to readable memory" );
            return;
        }
        pos = SPrintf( line, "Stk+%02X:", row * 32 );
        for( i = 0 ; i < 4 ; i++ )
            pos += SPrintf( line + pos, " %016Q", ( ( const QWORD* )at )[ i ] );
        cd_line( line );
    }
}

void CrashDump_ReadRegs( CRASH_REGS* r, int vector, const QWORD* f )
{
    /* 오류 코드를 쌓는 예외는 그만큼 뒤로 밀린다 */
    int i = ( vector == 8 || ( vector >= 10 && vector <= 14 ) || vector == 17 ) ? 2 : 1;
    r->rbp = f[ 0 ];
    r->rax = f[ -1 ];  r->rbx = f[ -2 ];  r->rcx = f[ -3 ];  r->rdx = f[ -4 ];
    r->rdi = f[ -5 ];  r->rsi = f[ -6 ];  r->r8  = f[ -7 ];  r->r9  = f[ -8 ];
    r->r10 = f[ -9 ];  r->r11 = f[ -10 ]; r->r12 = f[ -11 ]; r->r13 = f[ -12 ];
    r->r14 = f[ -13 ]; r->r15 = f[ -14 ];
    r->rip = f[ i ]; r->cs = f[ i + 1 ] & 0xFFFF; r->rflags = f[ i + 2 ]; r->rsp = f[ i + 3 ]; r->ss = f[ i + 4 ] & 0xFFFF;
#ifndef CRASHDUMP_HOST
    __asm__ volatile( "mov %%cr2, %0" : "=r"( r->cr2 ) );
    __asm__ volatile( "mov %%cr3, %0" : "=r"( r->cr3 ) );
#endif
}

BOOL CrashDump_Enter( WORD core )
{
    DebugLog_SetCrashMode( TRUE );
    if( core >= MAXPROCESSORCOUNT )
        return TRUE;
    return ( __atomic_add_fetch( &g_cdDepth[ core ], 1, __ATOMIC_ACQ_REL ) == 1 ) ? TRUE : FALSE;
}

void CrashDump_Leave( WORD core )
{
    if( core < MAXPROCESSORCOUNT )
        __atomic_store_n( &g_cdDepth[ core ], 0, __ATOMIC_RELEASE );
    DebugLog_SetCrashMode( FALSE );
}

void CrashDump_ReportNested( int vector, QWORD err, const CRASH_REGS* r, WORD core )
{
    char a[ 112 ], b[ 112 ];
    const char* lines[ 2 ];
    lines[ 0 ] = a; lines[ 1 ] = b;
    SPrintf( a, "NESTED EXCEPTION #%d err=0x%Q core=%u while reporting the first one", vector, err, ( DWORD )core );
    SPrintf( b, "RIP=0x%Q RSP=0x%Q CR2=0x%Q", r->rip, r->rsp, r->cr2 );
    DebugLog_DrawCrashLines( lines, 2 );
    DebugLog_Write( "CRASH", "%s", a );
    DebugLog_Write( "CRASH", "%s", b );
}

void CrashDump_Report( int vector, const char* name, QWORD err, const CRASH_REGS* r,
                       WORD core, QWORD taskId, QWORD low, QWORD high, BOOL recovered )
{
    char line[ 384 ], stage[ 96 ], path[ 256 ], apps[ 160 ];
    int spin = 0;
    DWORD number = __atomic_add_fetch( &g_cdCount, 1, __ATOMIC_ACQ_REL );

    /* 여러 코어가 함께 죽어도 기록이 섞이지 않게 한다. 앞 코어가 멈췄다면 기다리다 그냥 쓴다. */
    while( __atomic_exchange_n( &g_cdLock, 1, __ATOMIC_ACQUIRE ) != 0 && ++spin < 200000000 )
        __asm__ volatile( "pause" );
    g_cdLines = 0;

    SPrintf( line, "=== %s #%d (%s) err=0x%Q core=%u task=0x%Q crash=%u tick=%lu ===",
             recovered ? "APP CRASH" : "JG OS KERNEL EXCEPTION", vector, name, err, ( DWORD )core, taskId, number, GetTickCount() );
    cd_line( line );
    cd_explain( line, vector, err, r, low, high );
    cd_line( line );
    SPrintf( line, "RIP=%016Q RSP=%016Q RBP=%016Q CR2=%016Q", r->rip, r->rsp, r->rbp, r->cr2 );
    cd_line( line );
    SPrintf( line, "RAX=%016Q RBX=%016Q RCX=%016Q RDX=%016Q", r->rax, r->rbx, r->rcx, r->rdx );
    cd_line( line );
    SPrintf( line, "RSI=%016Q RDI=%016Q R8 =%016Q R9 =%016Q", r->rsi, r->rdi, r->r8, r->r9 );
    cd_line( line );
    SPrintf( line, "R10=%016Q R11=%016Q R12=%016Q R13=%016Q", r->r10, r->r11, r->r12, r->r13 );
    cd_line( line );
    SPrintf( line, "R14=%016Q R15=%016Q FLAGS=%Q CS=%Q SS=%Q CR3=%Q", r->r14, r->r15, r->rflags, r->cs, r->ss, r->cr3 );
    cd_line( line );
    cd_bytes( r->rip );
    cd_stack( r );
    if( high > low && r->rsp >= low && r->rsp <= high )
        SPrintf( line, "Backtrace (= sure, ? maybe stale)  stack used %lu of %lu KB", ( high - r->rsp ) / 1024, ( high - low ) / 1024 );
    else
        SPrintf( line, "Backtrace (= sure, ? maybe stale)  RSP is outside the task stack" );
    cd_line( line );
    cd_backtrace( r, ( high > low && r->rsp >= low && r->rsp < high ) ? high : 0 );

    Win32_FormatActiveApps( apps, sizeof( apps ) );
    DebugLog_GetStage( stage, sizeof( stage ), path, sizeof( path ) );
    SPrintf( line, "Stage='%.60s' Path='%.90s'", stage, path );
    cd_line( line );
    SPrintf( line, "Apps: %.100s", apps );
    cd_line( line );

    if( !recovered )
    {
        DebugLog_DrawCrashLines( g_cdLinePtr, g_cdLines );
        DebugLog_MarkCoreCrashed( core, taskId );
    }
    __atomic_store_n( &g_cdLock, 0, __ATOMIC_RELEASE );
}

/* ---------------------------------------------------------------------------
 * 시험용 예외
 * ------------------------------------------------------------------------- */
BOOL CrashDump_Test( const char* kind )
{
#ifndef CRASHDUMP_HOST
    volatile int zero = 0;
    if( strcmp( kind, "de" ) == 0 )
        zero = 10 / zero;
    else if( strcmp( kind, "ud" ) == 0 )
        __asm__ volatile( "ud2" );
    else if( strcmp( kind, "gp" ) == 0 )
        *( volatile DWORD* )0x1234000000000000ULL = 1;
    else if( strcmp( kind, "pf" ) == 0 )
        *( volatile DWORD* )0x00007FFF00000000ULL = 1;
    else
        return FALSE;
#endif
    return TRUE;
}
