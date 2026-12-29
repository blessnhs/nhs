/**
 *  파일 : CrashDump.c
 *
 *  전체 기능 : 예외가 났을 때 원인을 찾는 데 필요한 정보를 모아 로그와 화면에 남긴다
 *
 *  이 파일을 쓰는 곳 : InterruptHandler.c, WIN32/PELoader.c, ConsoleShell.c
 */
/*
 * CrashDump.c - 예외가 났을 때 원인을 찾는 데 필요한 정보를 모아 남긴다.
 *
 * 규칙: 메모리 할당을 하지 않고, 읽기 전에 페이지가 있는지 확인한다. 기록하다가 또 예외가 나면
 *       CrashDump_Enter()가 알아채고 짧은 기록만 남긴다.
 */
#include "CrashDump.h"
#include "DriverGuard.h"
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
/**
 *  쓸 수 있는 모양의 64비트 주소인가
 *
 *  입력   : addr (QWORD) - 주소
 *  반환   : BOOL - 올바른 모양이면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_Report() → cd_explain() → cd_canonical()
 *  호출하는 곳 : cd_page_present(), cd_explain()
 */
static BOOL cd_canonical( QWORD addr )
{
    // [비트] 비트 63~47이 모두 0이거나 모두 1이어야 한다
    QWORD top = addr >> 47;
    return ( top == 0 || top == 0x1FFFF ) ? TRUE : FALSE;
}

/**
 *  페이지 테이블을 직접 따라가 읽을 수 있는 주소인지 본다. 커널은 물리 주소를 그대로 매핑한다.
 *
 *  입력   : addr (QWORD) - 확인할 주소
 *  반환   : BOOL - 그 주소의 페이지가 있으면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_CanRecoverCrash() → CrashDump_TopOfStack() → cd_readable() → cd_page_present()
 *  호출하는 곳 : cd_readable()
 *  호출하는 함수 : cd_canonical()
 */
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
    // [비트] CR3의 비트 51~12가 페이지 테이블의 주소다
    table = cr3 & 0x000FFFFFFFFFF000ULL;
    // [비트] CR4의 비트 12(LA57)가 켜져 있으면 5단계, 아니면 4단계부터 내려간다
    for( level = ( cr4 & ( 1ULL << 12 ) ) ? 4 : 3 ; level >= 0 ; level-- )
    {
        // [비트] 단계마다 주소의 9비트(512칸)가 표의 번호다
        entry = ( ( volatile QWORD* )table )[ ( addr >> ( 12 + 9 * level ) ) & 511 ];
        // [비트] 비트 0(P)이 0이면 없는 페이지다
        if( ( entry & 1 ) == 0 )
            return FALSE;
        // [비트] 비트 7(PS)이 켜져 있으면 여기가 2MB 또는 1GB 페이지의 끝이다
        if( ( level == 1 || level == 2 ) && ( entry & 0x80 ) )      /* 2MB, 1GB 페이지 */
            return TRUE;
        // [비트] 다음 단계 표의 주소
        table = entry & 0x000FFFFFFFFFF000ULL;
    }
    return TRUE;
#endif
}

/**
 *  주소부터 len 바이트를 읽어도 되는가
 *
 *  입력   : addr (QWORD) - 주소
 *           len (DWORD) - 바이트 수
 *  반환   : BOOL - 안전하면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_CanRecoverCrash() → CrashDump_TopOfStack() → cd_readable()
 *  호출하는 곳 : cd_after_call(), cd_backtrace(), CrashDump_TopOfStack(), CrashDump_SureCaller(), cd_bytes(), cd_stack()
 *  호출하는 함수 : cd_page_present()
 */
static BOOL cd_readable( QWORD addr, DWORD len )
{
    if( addr + len < addr || !cd_page_present( addr ) )
        return FALSE;
    // [비트] 시작과 끝이 같은 4KB 페이지면 한 번만 확인하면 된다
    return ( ( addr >> 12 ) == ( ( addr + len - 1 ) >> 12 ) ) ? TRUE : cd_page_present( addr + len - 1 );
}

/**
 *  코드의 주소인가
 *
 *  입력   : addr (QWORD) - 주소
 *  반환   : BOOL - 커널, Windows 앱이나 드라이버의 코드면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_CanRecoverCrash() → CrashDump_SureCaller() → cd_is_code()
 *  호출하는 곳 : cd_explain(), cd_after_call(), cd_backtrace(), CrashDump_SureCaller(), cd_bytes()
 *  호출하는 함수 : DebugLog_KernelFunctionStart(), Win32_ResolveAddress(), DriverKernel_ResolveAddress()
 */
static BOOL cd_is_code( QWORD addr )
{
    char name[ 16 ];
    return ( DebugLog_KernelFunctionStart( addr ) != 0 || Win32_ResolveAddress( addr, name, sizeof( name ) ) ||
             DriverKernel_ResolveAddress( addr, name, sizeof( name ) ) ) ? TRUE : FALSE;
}

/* ---------------------------------------------------------------------------
 * 기록
 * ------------------------------------------------------------------------- */
/**
 *  한 줄 기록하기
 *
 *  기능   : 로그에 쓰고, 나중에 화면에 그릴 줄로도 저장한다 (메모리 할당 없이 고정 버퍼 사용)
 *  입력   : text (const char*) - 기록할 글
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_Report() → cd_line()
 *  호출하는 곳 : cd_backtrace(), cd_bytes(), cd_stack(), CrashDump_Report()
 *  호출하는 함수 : strlen(), DebugLog_Write(), memcpy()
 */
static void cd_line( const char* text )
{
    int len = ( int )strlen( text );
    DebugLog_Write( "CRASH", "%s", text );
    if( g_cdLines >= CD_LINES )
        return;
    if( len >= CD_LINE_LEN ) len = CD_LINE_LEN - 1;
    memcpy( g_cdLine[ g_cdLines ], text, len );
    g_cdLine[ g_cdLines ][ len ] = '\0';
    g_cdLinePtr[ g_cdLines ] = g_cdLine[ g_cdLines ];
    g_cdLines++;
}

/**
 *  예외 번호와 레지스터로 무엇이 잘못됐는지 풀어 쓴다.
 *
 *  기능   : 예) 스택 넘침, 0으로 나누기, NULL 포인터, 없는 함수로 점프
 *  입력   : vector (int) - 예외 번호
 *           err (QWORD) - 에러 코드
 *           r (const CRASH_REGS*) - 예외가 난 순간의 레지스터
 *           low (QWORD) - 태스크 스택의 시작 (모르면 0)
 *           high (QWORD) - 태스크 스택의 끝 (모르면 0)
 *  출력   : out (char*) - 원인을 적은 글
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_Report() → cd_explain()
 *  호출하는 곳 : CrashDump_Report()
 *  호출하는 함수 : sprintf(), cd_is_code(), cd_canonical()
 */
static void cd_explain( char* out, int vector, QWORD err, const CRASH_REGS* r, QWORD low, QWORD high )
{
    static const char* const regName[ 16 ] = { "RAX", "RBX", "RCX", "RDX", "RDI", "RSI", "RBP", "RSP",
                                               "R8", "R9", "R10", "R11", "R12", "R13", "R14", "R15" };
    const QWORD* reg = &r->rax;
    int i, pos;

    if( high > low && ( vector == 8 || vector == 12 || vector == 14 ) &&
        ( r->rsp < low || ( vector == 14 && r->cr2 < low && r->cr2 + 0x10000 >= low ) ) && r->rsp + 0x10000 >= low )
    {
        sprintf( out, "Cause: STACK OVERFLOW. RSP=0x%Q is below stack 0x%Q-0x%Q", r->rsp, low, high );
        return;
    }
    switch( vector )
    {
    case 0:
        sprintf( out, "Cause: integer divide by zero, or the quotient does not fit" );
        break;
    case 3:
        sprintf( out, "Cause: int3 breakpoint (debug build assertion or __debugbreak)" );
        break;
    case 6:
        sprintf( out, "Cause: invalid instruction. %s",
                 cd_is_code( r->rip ) ? "ud2/unsupported CPU feature or overwritten code" : "RIP is not in any known code (bad function pointer or return address)" );
        break;
    case 8:
        sprintf( out, "Cause: double fault. A handler faulted; check the stack first" );
        break;
    case 13:
        if( err != 0 )
        {
            sprintf( out, "Cause: bad segment selector 0x%Q", err );
            break;
        }
        pos = sprintf( out, "Cause: general protection." );
        for( i = 0 ; i < 16 && pos < 80 ; i++ )
            if( !cd_canonical( reg[ i ] ) )
                pos += sprintf( out + pos, " %s=0x%Q", regName[ i ], reg[ i ] );
        sprintf( out + pos, "%s", pos > 27 ? " is not a valid address" : " Misaligned SSE access or privileged instruction" );
        break;
    case 14:
        sprintf( out, "Cause: %s %s address 0x%Q%s%s",
                 // [비트] 페이지 폴트 에러 코드 : 비트 4 = 명령을 읽다가, 비트 1 = 쓰다가
                 ( err & 16 ) ? "EXECUTE from" : ( err & 2 ) ? "WRITE to" : "READ from",
                 // [비트] 비트 3 = 페이지 테이블이 깨짐, 비트 0 = 있는 페이지지만 권한이 없음
                 ( err & 8 ) ? "corrupted page table for" : ( err & 1 ) ? "protected" : "unmapped", r->cr2,
                 r->cr2 < 0x10000 ? " (NULL pointer + offset)" : "",
                 // [비트] 비트 4 : 실행하려다 났으면 잘못된 함수 포인터나 돌아갈 주소다
                 ( err & 16 ) ? " (bad function pointer or return address)" : "" );
        break;
    case 16: case 19:
        sprintf( out, "Cause: floating point exception was not masked (MXCSR/FCW)" );
        break;
    case 18:
        sprintf( out, "Cause: machine check. Hardware error (RAM, CPU, PCIe)" );
        break;
    default:
        sprintf( out, "Cause: exception %d, error 0x%Q", vector, err );
        break;
    }
}

/**
 *  addr 바로 앞이 call 명령인가. E8이면 target에 호출한 함수의 주소를 준다.
 *
 *  입력   : addr (QWORD) - 확인할 주소
 *  출력   : target (QWORD*) - E8(직접 호출)이면 부른 함수의 주소, 아니면 0
 *  반환   : BOOL - 바로 앞이 call 명령이면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_CanRecoverCrash() → CrashDump_SureCaller() → cd_after_call()
 *  호출하는 곳 : cd_backtrace(), CrashDump_SureCaller()
 *  호출하는 함수 : cd_readable(), memcpy(), cd_is_code()
 */
static BOOL cd_after_call( QWORD addr, QWORD* target )
{
    const BYTE* p = ( const BYTE* )addr;
    *target = 0;
    if( addr < 8 || !cd_readable( addr - 7, 7 ) )
        return FALSE;
    if( p[ -5 ] == 0xE8 )
    {
        int rel;
        memcpy( &rel, p - 4, 4 );
        *target = addr + ( long )rel;
        if( cd_is_code( *target ) )
            return TRUE;
    }
    // [비트] FF D0~D7 : call 레지스터
    if( p[ -2 ] == 0xFF && ( p[ -1 ] & 0xF8 ) == 0xD0 ) return TRUE;                             /* call reg */
    // [비트] FF 10~17 : call [레지스터]. 4(SIB)와 5(RIP 기준)는 길이가 달라 뺀다
    if( p[ -2 ] == 0xFF && ( p[ -1 ] & 0xF8 ) == 0x10 && ( p[ -1 ] & 7 ) != 4 && ( p[ -1 ] & 7 ) != 5 ) return TRUE;
    // [비트] FF 50~57 : call [레지스터 + 8비트]
    if( p[ -3 ] == 0xFF && ( p[ -2 ] & 0xF8 ) == 0x50 && ( p[ -2 ] & 7 ) != 4 ) return TRUE;      /* [reg+8비트] */
    if( p[ -3 ] == 0xFF && p[ -2 ] == 0x14 ) return TRUE;                                        /* [base+index] */
    if( p[ -4 ] == 0xFF && p[ -3 ] == 0x54 ) return TRUE;
    // [비트] FF 15 : call [RIP + 32비트], FF 90~97 : call [레지스터 + 32비트]
    if( p[ -6 ] == 0xFF && ( p[ -5 ] == 0x15 || ( ( p[ -5 ] & 0xF8 ) == 0x90 && ( p[ -5 ] & 7 ) != 4 ) ) ) return TRUE;
    if( p[ -7 ] == 0xFF && ( p[ -6 ] == 0x94 || p[ -6 ] == 0x14 ) ) return TRUE;
    return FALSE;
}

/**
 *  커널과 앱은 프레임 포인터 없이 빌드되므로 스택에서 "call 바로 뒤를 가리키는 값"을 찾는다.
 *
 *  기능   : 호출한 함수까지 맞으면 '='(확실), 아니면 '?'(지나간 흔적일 수 있음)로 표시한다.
 *  입력   : r (const CRASH_REGS*) - 예외가 난 순간의 레지스터
 *           high (QWORD) - 스택의 끝. 0이면 1024칸까지만 본다
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_Report() → cd_backtrace()
 *  호출하는 곳 : CrashDump_Report()
 *  호출하는 함수 : DebugLog_KernelFunctionStart(), DebugLog_ResolveSymbol(), sprintf(), cd_line(), cd_readable(), memcpy(), cd_is_code(), cd_after_call()
 */
static void cd_backtrace( const CRASH_REGS* r, QWORD high )
{
    char sym[ 72 ], line[ 128 ];
    int size = ( r->cs == 0x08 || r->cs == 0x18 ) ? 8 : 4;          /* 32비트 앱은 스택이 4바이트 단위 */
    QWORD callee = DebugLog_KernelFunctionStart( r->rip );
    // [비트] 64비트면 8, 32비트면 4의 배수로 스택 위치를 맞춘다
    QWORD at = r->rsp & ~( QWORD )( size - 1 );
    int frame = 0, i;

    DebugLog_ResolveSymbol( r->rip, sym, sizeof( sym ) );
    sprintf( line, " #0  = 0x%016Q %.64s", r->rip, sym );
    cd_line( line );
    for( i = 0 ; i < CD_SCAN_WORDS && frame + 1 < CD_FRAMES ; i++, at += size )
    {
        QWORD value = 0, target;
        BOOL sure;
        if( ( high && at + size > high ) || !cd_readable( at, size ) )
            break;
        memcpy( &value, ( const void* )at, size );
        if( !cd_is_code( value ) || !cd_after_call( value, &target ) )
            continue;
        sure = ( target != 0 && callee != 0 && target == callee ) ? TRUE : FALSE;
        callee = DebugLog_KernelFunctionStart( value );
        DebugLog_ResolveSymbol( value, sym, sizeof( sym ) );
        frame++;
        sprintf( line, " #%-2d %c 0x%016Q %.64s", frame, sure ? '=' : '?', value, sym );
        cd_line( line );
    }
}

/**
 *  스택 맨 위의 값
 *
 *  기능   : 함수로 막 들어온 순간에 났다면 돌아갈 주소다
 *  입력   : r (const CRASH_REGS*) - 예외가 난 순간의 레지스터
 *  반환   : QWORD - 값, 읽을 수 없으면 0
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_CanRecoverCrash() → CrashDump_TopOfStack()
 *  호출하는 곳 : Win32_CanRecoverCrash()
 *  호출하는 함수 : cd_readable()
 */
QWORD CrashDump_TopOfStack( const CRASH_REGS* r )
{
    return cd_readable( r->rsp, 8 ) ? *( const QWORD* )r->rsp : 0;
}

/**
 *  예외가 난 함수를 부른 곳
 *
 *  기능   : 부른 대상까지 맞을 때만 돌려준다
 *  입력   : r (const CRASH_REGS*) - 예외가 난 순간의 레지스터
 *  반환   : QWORD - 부른 곳의 주소, 확실하지 않으면 0
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_CanRecoverCrash() → CrashDump_SureCaller()
 *  호출하는 곳 : Win32_CanRecoverCrash()
 *  호출하는 함수 : DebugLog_KernelFunctionStart(), cd_readable(), cd_is_code(), cd_after_call()
 */
QWORD CrashDump_SureCaller( const CRASH_REGS* r )
{
    // [비트] 8의 배수로 스택 위치를 맞춘다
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

/**
 *  RIP 앞뒤의 명령 바이트 기록
 *
 *  입력   : rip (QWORD) - 예외가 난 주소
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_Report() → cd_bytes()
 *  호출하는 곳 : CrashDump_Report()
 *  호출하는 함수 : cd_is_code(), cd_readable(), cd_line(), sprintf()
 */
static void cd_bytes( QWORD rip )
{
    char line[ 128 ];
    int pos, i;
    if( !cd_is_code( rip ) || !cd_readable( rip - 8, 24 ) )
    {
        cd_line( "Code: RIP does not point to readable code" );
        return;
    }
    pos = sprintf( line, "Code:" );
    for( i = -8 ; i < 16 ; i++ )
        pos += sprintf( line + pos, i == 0 ? " [%02X]" : " %02X", ( DWORD )( ( const BYTE* )rip )[ i ] );
    cd_line( line );
}

/**
 *  스택 맨 위 64바이트 기록
 *
 *  입력   : r (const CRASH_REGS*) - 예외가 난 순간의 레지스터
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_Report() → cd_stack()
 *  호출하는 곳 : CrashDump_Report()
 *  호출하는 함수 : cd_readable(), cd_line(), sprintf()
 */
static void cd_stack( const CRASH_REGS* r )
{
    char line[ 128 ];
    int row, i, pos;
    for( row = 0 ; row < 2 ; row++ )
    {
        // [비트] 8의 배수로 맞춘 스택 위치
        QWORD at = ( r->rsp & ~7ULL ) + ( QWORD )row * 32;
        if( !cd_readable( at, 32 ) )
        {
            cd_line( "Stack: RSP does not point to readable memory" );
            return;
        }
        pos = sprintf( line, "Stk+%02X:", row * 32 );
        for( i = 0 ; i < 4 ; i++ )
            pos += sprintf( line + pos, " %016Q", ( ( const QWORD* )at )[ i ] );
        cd_line( line );
    }
}

/**
 *  ISR이 저장한 레지스터 읽기
 *
 *  입력   : vector (int) - 예외 번호
 *           f (const QWORD*) - ISR이 저장한 RBP의 위치
 *  출력   : r (CRASH_REGS*) - 레지스터 (CR2, CR3 포함)
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_ReadRegs()
 *  호출하는 곳 : CommonExceptionHandler()
 */
void CrashDump_ReadRegs( CRASH_REGS* r, int vector, const QWORD* f )
{
    /* 오류 코드를 쌓는 예외는 그만큼 뒤로 밀린다 */
    int i = ( vector == 8 || ( vector >= 10 && vector <= 14 ) || vector == 17 ) ? 2 : 1;
    r->rbp = f[ 0 ];
    r->rax = f[ -1 ];  r->rbx = f[ -2 ];  r->rcx = f[ -3 ];  r->rdx = f[ -4 ];
    r->rdi = f[ -5 ];  r->rsi = f[ -6 ];  r->r8  = f[ -7 ];  r->r9  = f[ -8 ];
    r->r10 = f[ -9 ];  r->r11 = f[ -10 ]; r->r12 = f[ -11 ]; r->r13 = f[ -12 ];
    r->r14 = f[ -13 ]; r->r15 = f[ -14 ];
    // [비트] 세그먼트 셀렉터는 아래 16비트만 의미가 있다
    r->rip = f[ i ]; r->cs = f[ i + 1 ] & 0xFFFF; r->rflags = f[ i + 2 ]; r->rsp = f[ i + 3 ]; r->ss = f[ i + 4 ] & 0xFFFF;
#ifndef CRASHDUMP_HOST
    __asm__ volatile( "mov %%cr2, %0" : "=r"( r->cr2 ) );
    __asm__ volatile( "mov %%cr3, %0" : "=r"( r->cr3 ) );
#endif
}

/**
 *  예외 기록 시작 표시
 *
 *  입력   : core (WORD) - 코어 번호
 *  반환   : BOOL - 처음이면 TRUE, 이 코어가 이미 기록하던 중이면(중첩 예외) FALSE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_Enter()
 *  호출하는 곳 : CommonExceptionHandler()
 *  호출하는 함수 : DebugLog_SetCrashMode()
 */
BOOL CrashDump_Enter( WORD core )
{
    DebugLog_SetCrashMode( TRUE );
    if( core >= MAXPROCESSORCOUNT )
        return TRUE;
    return ( __atomic_add_fetch( &g_cdDepth[ core ], 1, __ATOMIC_ACQ_REL ) == 1 ) ? TRUE : FALSE;
}

/**
 *  예외 기록 끝 표시
 *
 *  입력   : core (WORD) - 코어 번호
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_Leave()
 *  호출하는 곳 : CommonExceptionHandler()
 *  호출하는 함수 : DebugLog_SetCrashMode()
 */
void CrashDump_Leave( WORD core )
{
    if( core < MAXPROCESSORCOUNT )
        __atomic_store_n( &g_cdDepth[ core ], 0, __ATOMIC_RELEASE );
    DebugLog_SetCrashMode( FALSE );
}

/**
 *  중첩 예외를 두 줄로 짧게 기록
 *
 *  입력   : vector (int) - 예외 번호
 *           err (QWORD) - 에러 코드
 *           r (const CRASH_REGS*) - 예외가 난 순간의 레지스터
 *           core (WORD) - 코어 번호
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_ReportNested()
 *  호출하는 곳 : CommonExceptionHandler()
 *  호출하는 함수 : sprintf(), DebugLog_DrawCrashLines(), DebugLog_Write()
 */
void CrashDump_ReportNested( int vector, QWORD err, const CRASH_REGS* r, WORD core )
{
    char a[ 112 ], b[ 112 ];
    const char* lines[ 2 ];
    lines[ 0 ] = a; lines[ 1 ] = b;
    sprintf( a, "NESTED EXCEPTION #%d err=0x%Q core=%u while reporting the first one", vector, err, ( DWORD )core );
    sprintf( b, "RIP=0x%Q RSP=0x%Q CR2=0x%Q", r->rip, r->rsp, r->cr2 );
    DebugLog_DrawCrashLines( lines, 2 );
    DebugLog_Write( "CRASH", "%s", a );
    DebugLog_Write( "CRASH", "%s", b );
}

/**
 *  예외 하나를 자세히 기록
 *
 *  기능   : 여러 코어에서 함께 나도 섞이지 않게 잠그고(최대 2억 번 돌고 포기) 원인, 레지스터, 명령 바이트, 스택,
 *           호출 경로, 실행 중이던 앱을 남긴다. 커널 예외면 화면에도 그린다
 *  입력   : vector (int) - 예외 번호
 *           name (const char*) - 예외의 짧은 이름
 *           err (QWORD) - 에러 코드
 *           r (const CRASH_REGS*) - 예외가 난 순간의 레지스터
 *           core (WORD) - 코어 번호
 *           taskId (QWORD) - 예외를 낸 태스크
 *           low (QWORD) - 스택의 시작 (모르면 0)
 *           high (QWORD) - 스택의 끝 (모르면 0)
 *           recovered (BOOL) - TRUE면 앱만 끝내고 계속 실행한다
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_Report()
 *  호출하는 곳 : CommonExceptionHandler()
 *  호출하는 함수 : sprintf(), GetTickCount(), cd_line(), cd_explain(), cd_bytes(), cd_stack(), cd_backtrace(), Win32_FormatActiveApps(), DebugLog_GetStage(), DebugLog_DrawCrashLines(), DebugLog_MarkCoreCrashed()
 */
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

    sprintf( line, "=== %s #%d (%s) err=0x%Q core=%u task=0x%Q crash=%u tick=%lu ===",
             recovered ? "APP CRASH" : "JG OS KERNEL EXCEPTION", vector, name, err, ( DWORD )core, taskId, number, GetTickCount() );
    cd_line( line );
    cd_explain( line, vector, err, r, low, high );
    cd_line( line );
    sprintf( line, "RIP=%016Q RSP=%016Q RBP=%016Q CR2=%016Q", r->rip, r->rsp, r->rbp, r->cr2 );
    cd_line( line );
    sprintf( line, "RAX=%016Q RBX=%016Q RCX=%016Q RDX=%016Q", r->rax, r->rbx, r->rcx, r->rdx );
    cd_line( line );
    sprintf( line, "RSI=%016Q RDI=%016Q R8 =%016Q R9 =%016Q", r->rsi, r->rdi, r->r8, r->r9 );
    cd_line( line );
    sprintf( line, "R10=%016Q R11=%016Q R12=%016Q R13=%016Q", r->r10, r->r11, r->r12, r->r13 );
    cd_line( line );
    sprintf( line, "R14=%016Q R15=%016Q FLAGS=%Q CS=%Q SS=%Q CR3=%Q", r->r14, r->r15, r->rflags, r->cs, r->ss, r->cr3 );
    cd_line( line );
    cd_bytes( r->rip );
    cd_stack( r );
    if( high > low && r->rsp >= low && r->rsp <= high )
        sprintf( line, "Backtrace (= sure, ? maybe stale)  stack used %lu of %lu KB", ( high - r->rsp ) / 1024, ( high - low ) / 1024 );
    else
        sprintf( line, "Backtrace (= sure, ? maybe stale)  RSP is outside the task stack" );
    cd_line( line );
    cd_backtrace( r, ( high > low && r->rsp >= low && r->rsp < high ) ? high : 0 );
    DriverGuard_NoteCrash( r->rip, CrashDump_SureCaller( r ) );

    Win32_FormatActiveApps( apps, sizeof( apps ) );
    DebugLog_GetStage( stage, sizeof( stage ), path, sizeof( path ) );
    sprintf( line, "Stage='%.60s' Path='%.90s'", stage, path );
    cd_line( line );
    sprintf( line, "Apps: %.100s", apps );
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
/**
 *  시험용 예외 일부러 내기
 *
 *  기능   : 콘솔 명령 crashtest가 부른다
 *  입력   : kind (const char*) - de(0으로 나누기), ud(잘못된 명령), gp(잘못된 주소 모양), pf(없는 페이지)
 *  반환   : BOOL - 모르는 종류면 FALSE. 예외가 나면 돌아오지 않는다
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] CrashTestCmd() → CrashDump_Test()
 *  호출하는 곳 : CrashTestCmd()
 *  호출하는 함수 : strcmp()
 */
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
