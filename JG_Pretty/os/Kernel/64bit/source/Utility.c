/**
 *  file    Utility.h
 *  date    2009/01/17
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   OS에서 사용할 유틸리티 함수에 관련된 파일
 */
/**
 *  파일 : Utility.c
 *
 *  전체 기능 : 커널 전체가 쓰는 기본 도구 함수 모음 (C 표준 라이브러리를 대신한다)
 *      - 메모리 : memset, memcpy, memcmp, memchr
 *      - 문자열 : strlen, strcmp, strcat, strstr, strtol, 숫자와 문자열 변환
 *      - 출력용 서식 : sprintf, vsprintf
 *      - 시간 : GetTickCount, Sleep (PIT 인터럽트가 1ms마다 늘리는 g_qwTickCount를 쓴다)
 *      - 그 밖 : 인터럽트 플래그, 메모리 크기 검사, 네트워크 바이트 순서, 페이지 테이블 조회
 *    커널은 -nostdlib로 링크하므로 표준 함수도 여기 있는 것이 쓰인다. 컴파일러가 구조체 복사 등을
 *    memcpy, memset 호출로 바꾸기도 하므로 이름과 인자 순서를 바꾸면 안 된다
 *
 *  이 파일을 쓰는 곳 : WIN32/Win32API.c, WIN32/WoW64Api.c, FileExplorer.c, WIN32/WoW64Gui.c, ConsoleShell.c, FS/ntfs.c, FS/smb.c, WIN32/WoW64.c, BtHost.c, DriverKernel.c 외 123곳
 */

#include "Utility.h"
#include "AssemblyUtility.h"
#include <stdarg.h>
#include "VBE.h"
#include "UEFIBootInfo.h"
#include "Task.h"
#include "MultiProcessor.h"
#include "../../32bit/Source/Page.h"

// PIT 컨트롤러가 발생한 횟수를 저장할 카운터
volatile QWORD g_qwTickCount = 0;

/**
 *  메모리를 특정 값으로 채움
 */


/**
 *  메모리에서 어떤 바이트가 처음 나오는 곳 찾기
 *
 *  입력   : buf (const void*) - 찾을 메모리의 시작
 *           c (int) - 찾을 값
 *           n (int) - 찾을 범위 (바이트 수)
 *  반환   : void* - 찾은 위치의 주소, 없으면 NULL
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
void *memchr(const void *buf, int c, int n)
{
    unsigned char *p = (unsigned char *)buf;
    unsigned char *end = p + n;

    while (p != end)
    {
        if (*p == c)
        {
            return p;
        }

        ++p;
    }

    return 0;
}

/**
 *  메모리를 특정 값으로 채우기
 *
 *  기능   : rep stosq로 8바이트씩 채우고 남은 0~7바이트를 rep stosb로 채운다
 *  입력   : bData (BYTE) - 채울 값 (1바이트)
 *           iSize (int) - 바이트 수. 0 이하이면 아무것도 하지 않는다
 *  출력   : pvDestination (void*) - 채울 메모리의 시작
 *  반환   : void* - pvDestination을 그대로 돌려준다
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → memset()
 *           또는 부트로더 → START → Main() → InitializeConsole() → memset()
 *  호출하는 곳 : InitializeACPI(), AC97_InstallDevice(), HDA_SetVolume(), HDA_SetMute(), hda_start_rings(), hda_activate(), hda_allocate(), hda_zero_ring_span() 외 520곳
 */
void* memset( void* pvDestination, BYTE bData, int iSize )
{
    if( iSize <= 0 )
        return pvDestination;

    QWORD qwData = ( QWORD ) bData;
    // [비트] 1바이트 값을 8칸 밀어 합치면 같은 값이 2바이트에 들어간다 (0xAB → 0xABAB)
    qwData |= qwData << 8;
    // [비트] 16칸 밀어 합치면 4바이트가 된다
    qwData |= qwData << 16;
    // [비트] 32칸 밀어 합치면 8바이트 모두가 같은 값이 된다. stosq 한 번에 8바이트를 채울 수 있다
    qwData |= qwData << 32;

    void* pDst = pvDestination;
    // [비트] 3칸 밀어 8로 나눈다 = 8바이트 단위로 채울 횟수
    QWORD qwQwords = ( QWORD ) iSize >> 3;
    // [비트] 하위 3비트 = 8로 나눈 나머지 = 마지막에 1바이트씩 채울 개수
    QWORD qwRemain = ( QWORD ) iSize & 7ULL;

    __asm__ volatile (
        "cld\n\t"
        "rep stosq\n\t"
        "mov %3, %%rcx\n\t"
        "rep stosb"
        : "+D"( pDst ), "+c"( qwQwords )
        : "a"( qwData ), "r"( qwRemain )
        : "memory"
    );
    return pvDestination;
}

/**
 *  메모리를 16bit 특정 값으로 채움
 *
 *  기능   : iSize는 채울 16bit 데이터의 개수를 의미
 *           WORD 네 개를 8바이트로 묶어 8바이트씩 채우고, 남은 0~3개는 하나씩 채운다
 *  입력   : wData (WORD) - 채울 값 (2바이트)
 *           iWordSize (int) - 채울 WORD의 개수 (바이트 수가 아니다)
 *  출력   : pvDestination (void*) - 채울 메모리의 시작
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
inline void memsetw( void* pvDestination, WORD wData, int iWordSize )
{
    int i;
    QWORD qwData;
    int iRemainWordStartOffset;
    
    // 8 바이트에 WORD 데이터를 채움
    qwData = 0;
    for( i = 0 ; i < 4 ; i++ )
    {
        // [비트] 앞에 넣은 값을 16칸 밀고 새 값을 아래 16비트에 넣는다. 네 번 하면 8바이트가 찬다
        qwData = ( qwData << 16 ) | wData;
    }
    
    // 8 바이트씩 먼저 채움, WORD 데이터를 4개씩 한꺼번에 채울 수 있음
    for( i = 0 ; i < ( iWordSize / 4 ) ; i++ )
    {
        ( ( QWORD* ) pvDestination )[ i ] = qwData;
    }
    
    // 8 바이트씩 채우고 남은 부분을 마무리
    iRemainWordStartOffset = i * 4;
    for( i = 0 ; i < ( iWordSize % 4 ) ; i++ )
    {
        ( ( WORD* ) pvDestination )[ iRemainWordStartOffset++ ] = wData;
    }
}


/*
void memset( void* pvDestination, BYTE bData, int iSize )
{
    int i;
    
    for( i = 0 ; i < iSize ; i++ )
    {
        ( ( char* ) pvDestination )[ i ] = bData;
    }
}
*/

/**
 *  메모리 복사
 *
 *  기능   : rep movsq로 8바이트씩 복사하고 남은 0~7바이트를 rep movsb로 복사한다
 *  입력   : pvSource (const void*) - 원본
 *           iSize (int) - 바이트 수. 0 이하이면 아무것도 하지 않는다
 *  출력   : pvDestination (void*) - 복사한 내용이 들어갈 곳
 *  반환   : int - 복사한 바이트 수 (표준 memcpy와 달리 주소가 아니다)
 *  주의   : 앞에서부터 복사하므로 두 영역이 겹치고 목적지가 뒤에 있으면 내용이 깨진다
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_RCS_Init() → memcpy()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → ScheduleInInterrupt() → memcpy()
 *  호출하는 곳 : vsprintf(), hda_activate(), Copy(), ToBytes(), StoreNode(), TermInner(), AML_PathName(), Bluetooth_Attach() 외 411곳
 */
int memcpy( void* pvDestination, const void* pvSource, int iSize )
{
    if( iSize <= 0 )
        return 0;

    void* pDst = pvDestination;
    const void* pSrc = pvSource;
    // [비트] 3칸 밀어 8로 나눈다 = 8바이트 단위 복사 횟수
    QWORD qwQwords = ( QWORD ) iSize >> 3;
    // [비트] 하위 3비트 = 8로 나눈 나머지 = 1바이트씩 복사할 개수
    QWORD qwRemain = ( QWORD ) iSize & 7ULL;

    __asm__ volatile (
        "cld\n\t"
        "rep movsq\n\t"
        "mov %3, %%rcx\n\t"
        "rep movsb"
        : "+D"( pDst ), "+S"( pSrc ), "+c"( qwQwords )
        : "r"( qwRemain )
        : "memory"
    );
    return iSize;
}

/**
 *  문자열 두 개 비교
 *
 *  입력   : s1 (const char*) - 첫 번째 문자열
 *           s2 (const char*) - 두 번째 문자열
 *  반환   : int32_t - 같으면 0, 처음 다른 글자의 차이 (s1이 뒤면 양수, 앞이면 음수)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_lstrcmpA() → strcmp()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_OpenNamed() → strcmp()
 *  호출하는 곳 : Show(), Ping(), NetTest(), AmdTestCmd(), UsbAudioCmd(), CrashDump_Test(), dk_find_export(), DriverNdis_Find() 외 50곳
 */
int32_t strcmp(const char* s1, const char* s2)
{
    while ((*s1) && (*s1 == *s2))
    {
        ++s1;
        ++s2;
    }
    return (*s1 - *s2);
}

/**
 *  문자열을 정해진 길이까지만 비교
 *
 *  입력   : cs (const char*) - 첫 번째 문자열
 *           ct (const char*) - 두 번째 문자열
 *           count (size_t) - 비교할 최대 글자 수
 *  반환   : int - 같으면 0, 처음 다른 글자의 차이
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_strncmp() → strncmp()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Notify_Task() → CheckCalendar() → strncmp()
 *  호출하는 곳 : fatfs_update_file_length(), fatfs_mark_file_deleted(), vfs_writer_volume(), CheckCalendar(), FindValue(), vnc_connect(), w32_strncmp(), w32_CreateWindowExA()
 */
int strncmp (const char *cs, const char *ct, size_t count)
{
	signed char res = 0;

	while (count) {
		if ((res = *cs - *ct ++) || !*cs ++)
			break;

		count --;
	}

	return res;
}

/*
int memcpy( void* pvDestination, const void* pvSource, int iSize )
{
    int i;
    
    for( i = 0 ; i < iSize ; i++ )
    {
        ( ( char* ) pvDestination )[ i ] = ( ( char* ) pvSource )[ i ];
    }
    
    return iSize;
}
*/

/**
 *  메모리 비교
 *
 *  기능   : 8바이트씩 비교하다가 다른 곳이 나오면 그 안에서 처음 다른 바이트를 찾는다. 나머지는 1바이트씩 비교한다
 *  입력   : pvDestination (const void*) - 첫 번째 메모리
 *           pvSource (const void*) - 두 번째 메모리
 *           iSize (int) - 비교할 바이트 수
 *  반환   : int - 같으면 0, 다르면 처음 다른 바이트의 차이 (부호 없는 값으로 비교)
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → memcmp()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_CanRecoverCrash() → crash_is_crt_wrapper() → memcmp()
 *  호출하는 곳 : FindACPITable(), InitializeACPI(), ACPI_GetTable(), ACPI_Shutdown(), IsOSI(), Extended(), TermInner(), SameID() 외 34곳
 */
int memcmp( const void* pvDestination, const void* pvSource, int iSize )
{
    int i, j;
    int iRemainByteStartOffset;
    QWORD qwValue;
    int iValue;
    
    // 8 바이트씩 먼저 비교
    for( i = 0 ; i < ( iSize / 8 ) ; i++ )
    {
        // [비트] 두 값을 XOR하면 다른 비트만 1이 된다. 결과가 0이면 8바이트가 모두 같다
        qwValue = ( ( QWORD* ) pvDestination )[ i ] ^ ( ( QWORD* ) pvSource )[ i ];

        // 틀린 위치를 정확하게 찾아서 그 바이트의 차이를 반환. 앞쪽이 작으면 음수여야 한다
        // (WPA2 키 계산처럼 크기 순서를 묻는 곳이 있다)
        if( qwValue != 0 )
        {
            for( j = i * 8 ; ; j++ )
            {
                iValue = ( int ) ( ( BYTE* ) pvDestination )[ j ] - 
                    ( int ) ( ( BYTE* ) pvSource )[ j ];
                if( iValue != 0 )
                {
                    return iValue;
                }
            }
        }
    }
    
    // 8 바이트씩 채우고 남은 부분을 마무리
    iRemainByteStartOffset = i * 8;
    for( i = 0 ; i < ( iSize % 8 ) ; i++ )
    {
        iValue = ( int ) ( ( BYTE* ) pvDestination )[ iRemainByteStartOffset ] -
            ( int ) ( ( BYTE* ) pvSource )[ iRemainByteStartOffset ];
        if( iValue != 0 )
        {
            return iValue;
        }
        iRemainByteStartOffset++;
    }    
    return 0;
}
/*
int memcmp( const void* pvDestination, const void* pvSource, int iSize )
{
    int i;
    char cTemp;
    
    for( i = 0 ; i < iSize ; i++ )
    {
        cTemp = ( ( char* ) pvDestination )[ i ] - ( ( char* ) pvSource )[ i ];
        if( cTemp != 0 )
        {
            return ( int ) cTemp;
        }
    }
    return 0;
}
*/

/**
 *  RFLAGS 레지스터의 인터럽트 플래그를 변경하고 이전 인터럽트 플래그의 상태를 반환
 *
 *  기능   : 임계 영역에 들어갈 때 FALSE로 부르고, 나올 때 돌려받은 값으로 다시 부르면 원래 상태가 된다
 *           지금 코어에만 적용된다. 여러 코어 사이의 보호에는 스핀락이 필요하다
 *  입력   : bEnableInterrupt (BOOL) - TRUE면 켜고(sti), FALSE면 끈다(cli)
 *  반환   : BOOL - 바꾸기 전에 인터럽트가 켜져 있었으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → ChangeKeyboardLED() → SetInterruptFlag()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → Schedule() → SetInterruptFlag()
 *  호출하는 곳 : Sleep(), ConfigAccess(), RegionAccess(), ConsoleLockAcquire(), ConsoleLockRelease(), dbg_lock_acquire(), dbg_lock_release(), dk_raise() 외 31곳
 *  호출하는 함수 : ReadRFLAGS, EnableInterrupt, DisableInterrupt
 */
BOOL SetInterruptFlag( BOOL bEnableInterrupt )
{
    QWORD qwRFLAGS;
    
    // 이전의 RFLAGS 레지스터 값을 읽은 뒤에 인터럽트 가능/불가 처리
    qwRFLAGS = ReadRFLAGS();
    if( bEnableInterrupt == TRUE )
    {
        EnableInterrupt();
    }
    else
    {
        DisableInterrupt();
    }
    
    // 이전 RFLAGS 레지스터의 IF 비트(비트 9)를 확인하여 이전의 인터럽트 상태를 반환
    // [비트] 0x0200 = 비트 9(IF). 이 비트만 남겨 인터럽트가 켜져 있었는지 본다
    if( qwRFLAGS & 0x0200 )
    {
        return TRUE;
    }
    return FALSE;
}

// 램의 총 크기(Mbyte 단위)
static QWORD gs_qwTotalRAMMBSize = 0;

/**
 *  64Mbyte 이상의 위치부터 램 크기를 체크
 *
 *  기능   : UEFI 부팅 시 UEFI Memory Map에서 산출한 안전한 연속 가용 RAM 크기를 우선 사용
 *                최초 부팅 과정에서 한번만 호출해야 함
 *           BIOS로 부팅했을 때는 64MB부터 4MB마다 시험 값을 쓰고 다시 읽어, 그대로 읽히는 곳까지를 메모리로 본다
 *  입력   : 없음
 *  출력   : gs_qwTotalRAMMBSize - 메모리 크기 (MB)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → CheckTotalRAMSize()
 *  호출하는 곳 : Main()
 *  호출하는 함수 : GetUEFIBootInfo()
 */
void CheckTotalRAMSize( void )
{
    volatile DWORD* pdwCurrentAddress;
    DWORD dwPreviousValue;
    UEFIBOOTINFO* pstUEFIInfo;

    // UEFI 부팅 환경에서는 UEFI 메모리 맵의 가용 RAM 크기를 사용하여
    // ACPI/Runtime Services/MMIO 영역 침범을 방지
    pstUEFIInfo = GetUEFIBootInfo();
    if( ( pstUEFIInfo != NULL ) &&
        // [비트] 메모리 지도 정보가 들어 있다는 플래그(비트 2)가 켜졌는지 본다
        ( pstUEFIInfo->dwFlags & UEFI_BOOTFLAG_MEMMAP_VALID ) &&
        ( pstUEFIInfo->qwTotalRAMMB >= 64 ) )
    {
        gs_qwTotalRAMMBSize = pstUEFIInfo->qwTotalRAMMB;
        return ;
    }
    
    // 64Mbyte(0x4000000)부터 4Mbyte단위로 검사 시작
    pdwCurrentAddress = ( volatile DWORD* ) 0x4000000;
    while( 1 )
    {
        // 이전에 메모리에 있던 값을 저장
        dwPreviousValue = *pdwCurrentAddress;
        // 0x12345678을 써서 읽었을 때 문제가 없는 곳까지를 유효한 메모리 
        // 영역으로 인정
        *pdwCurrentAddress = 0x12345678;
        if( *pdwCurrentAddress != 0x12345678 )
        {
            break;
        }
        // 이전 메모리 값으로 복원
        *pdwCurrentAddress = dwPreviousValue;
        // 다음 4Mbyte 위치로 이동
        pdwCurrentAddress += ( 0x400000 / 4 );
    }
    // 체크가 성공한 어드레스를 1Mbyte로 나누어 Mbyte 단위로 계산
    gs_qwTotalRAMMBSize = ( QWORD ) pdwCurrentAddress / 0x100000;
}   

/**
 *  쓸 수 있는 메모리 크기 (3GB 아래로 이어진 부분)
 *
 *  입력   : 없음
 *  반환   : QWORD - 메모리 크기 (MB)
 *  콜스택 : 부트로더 → START → Main() → GetTotalRAMSize()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → GetTotalRAMSize()
 *  호출하는 곳 : ShowTotalRAMSize(), DebugLog_Init(), kCalculateDynamicMemorySize(), DrawMemoryInformation(), GetInstalledRAMSize(), Main(), ProcessSystemCall(), wb_load_builtin_sysinfo()
 */
QWORD GetTotalRAMSize( void )
{
    return gs_qwTotalRAMMBSize;
}

/**
 *  진법을 골라 문자열을 숫자로 바꾸기
 *
 *  입력   : pcBuffer (const char*) - 숫자 문자열
 *           iRadix (int) - 16이면 16진수, 그 밖은 10진수
 *  반환   : long - 바뀐 값
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ChangeTaskPriority() → atoi_radix()
 *  호출하는 곳 : ChangeTaskPriority(), KillTask(), ReadSector(), WriteSector(), ChangeTaskAffinity()
 *  호출하는 함수 : HexStringToQword(), DecimalStringToLong()
 */
long atoi_radix( const char* pcBuffer, int iRadix )
{
    long lReturn;
    
    switch( iRadix )
    {
        // 16진수
    case 16:
        lReturn = HexStringToQword( pcBuffer );
        break;
        
        // 10진수 또는 기타
    case 10:
    default:
        lReturn = DecimalStringToLong( pcBuffer );
        break;
    }
    return lReturn;
}

/**
 *  16진수 문자열을 QWORD로 변환
 *
 *  기능   : "0x"는 건너뛰지 않으므로 숫자만 넘겨야 한다. 잘못된 글자를 걸러 내지 않는다
 *  입력   : pcBuffer (const char*) - 16진수 문자열 (대문자, 소문자 모두 가능)
 *  반환   : QWORD - 바뀐 값
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ChangeTaskPriority() → atoi_radix() → HexStringToQword()
 *  호출하는 곳 : atoi_radix()
 */
QWORD HexStringToQword( const char* pcBuffer )
{
    QWORD qwValue = 0;
    int i;
    
    // 문자열을 돌면서 차례로 변환
    for( i = 0 ; pcBuffer[ i ] != '\0' ; i++ )
    {
        qwValue *= 16;
        if( ( 'A' <= pcBuffer[ i ] )  && ( pcBuffer[ i ] <= 'Z' ) )
        {
            qwValue += ( pcBuffer[ i ] - 'A' ) + 10;
        }
        else if( ( 'a' <= pcBuffer[ i ] )  && ( pcBuffer[ i ] <= 'z' ) )
        {
            qwValue += ( pcBuffer[ i ] - 'a' ) + 10;
        }
        else 
        {
            qwValue += pcBuffer[ i ] - '0';
        }
    }
    return qwValue;
}

/**
 *  10진수 문자열을 long으로 변환
 *
 *  입력   : pcBuffer (const char*) - 10진수 문자열. 맨 앞에 -를 붙일 수 있다
 *  반환   : long - 바뀐 값
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ChangeTaskPriority() → atoi_radix() → DecimalStringToLong()
 *  호출하는 곳 : atoi_radix()
 */
long DecimalStringToLong( const char* pcBuffer )
{
    long lValue = 0;
    int i;
    
    // 음수이면 -를 제외하고 나머지를 먼저 long으로 변환
    if( pcBuffer[ 0 ] == '-' )
    {
        i = 1;
    }
    else
    {
        i = 0;
    }
    
    // 문자열을 돌면서 차례로 변환
    for( ; pcBuffer[ i ] != '\0' ; i++ )
    {
        lValue *= 10;
        lValue += pcBuffer[ i ] - '0';
    }
    
    // 음수이면 - 추가
    if( pcBuffer[ 0 ] == '-' )
    {
        lValue = -lValue;
    }
    return lValue;
}

/**
 *  진법을 골라 숫자를 문자열로 바꾸기
 *
 *  입력   : lValue (long) - 바꿀 값
 *           iRadix (int) - 16이면 16진수, 그 밖은 10진수
 *  출력   : pcBuffer (char*) - 결과 문자열. 16진수는 17바이트, 10진수는 21바이트 이상이어야 한다
 *  반환   : int - 문자열의 길이
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : HexToString(), DecimalToString()
 */
int itoa( long lValue, char* pcBuffer, int iRadix )
{
    int iReturn;
    
    switch( iRadix )
    {
        // 16진수
    case 16:
        iReturn = HexToString( lValue, pcBuffer );
        break;
        
        // 10진수 또는 기타
    case 10:
    default:
        iReturn = DecimalToString( lValue, pcBuffer );
        break;
    }
    
    return iReturn;
}

/**
 *  16진수 값을 문자열로 변환
 *
 *  입력   : qwValue (QWORD) - 바꿀 값
 *  출력   : pcBuffer (char*) - 대문자 16진수 문자열 (17바이트 이상)
 *  반환   : int - 문자열의 길이
 *  콜스택 : 부트로더 → START → Main() → printf() → vsprintf() → HexToString()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → sprintf() → vsprintf() → HexToString()
 *  호출하는 곳 : itoa(), vsprintf()
 *  호출하는 함수 : ReverseString()
 */
int HexToString( QWORD qwValue, char* pcBuffer )
{
    QWORD i;
    QWORD qwCurrentValue;

    // 0이 들어오면 바로 처리
    if( qwValue == 0 )
    {
        pcBuffer[ 0 ] = '0';
        pcBuffer[ 1 ] = '\0';
        return 1;
    }
    
    // 버퍼에 1의 자리부터 16, 256, ...의 자리 순서로 숫자 삽입
    for( i = 0 ; qwValue > 0 ; i++ )
    {
        qwCurrentValue = qwValue % 16;
        if( qwCurrentValue >= 10 )
        {
            pcBuffer[ i ] = 'A' + ( qwCurrentValue - 10 );
        }
        else
        {
            pcBuffer[ i ] = '0' + qwCurrentValue;
        }
        
        qwValue = qwValue / 16;
    }
    pcBuffer[ i ] = '\0';
    
    // 버퍼에 들어있는 문자열을 뒤집어서 ... 256, 16, 1의 자리 순서로 변경
    ReverseString( pcBuffer );
    return i;
}

/**
 *  10진수 값을 문자열로 변환
 *
 *  입력   : lValue (long) - 바꿀 값 (음수면 앞에 -를 붙인다)
 *  출력   : pcBuffer (char*) - 10진수 문자열 (21바이트 이상)
 *  반환   : int - 문자열의 길이. 음수일 때는 -까지 센다
 *  콜스택 : 부트로더 → START → Main() → printf() → vsprintf() → DecimalToString()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → sprintf() → vsprintf() → DecimalToString()
 *  호출하는 곳 : itoa(), vsprintf()
 *  호출하는 함수 : ReverseString()
 */
int DecimalToString( long lValue, char* pcBuffer )
{
    long i;

    // 0이 들어오면 바로 처리
    if( lValue == 0 )
    {
        pcBuffer[ 0 ] = '0';
        pcBuffer[ 1 ] = '\0';
        return 1;
    }
    
    // 만약 음수이면 출력 버퍼에 '-'를 추가하고 양수로 변환
    if( lValue < 0 )
    {
        i = 1;
        pcBuffer[ 0 ] = '-';
        lValue = -lValue;
    }
    else
    {
        i = 0;
    }

    // 버퍼에 1의 자리부터 10, 100, 1000 ...의 자리 순서로 숫자 삽입
    for( ; lValue > 0 ; i++ )
    {
        pcBuffer[ i ] = '0' + lValue % 10;        
        lValue = lValue / 10;
    }
    pcBuffer[ i ] = '\0';
    
    // 버퍼에 들어있는 문자열을 뒤집어서 ... 1000, 100, 10, 1의 자리 순서로 변경
    if( pcBuffer[ 0 ] == '-' )
    {
        // 음수인 경우는 부호를 제외하고 문자열을 뒤집음
        ReverseString( &( pcBuffer[ 1 ] ) );
    }
    else
    {
        ReverseString( pcBuffer );
    }
    
    return i;
}

/**
 *  문자열의 순서를 뒤집음
 *
 *  기능   : 숫자를 1의 자리부터 넣은 뒤 순서를 바로잡을 때 쓴다
 *  입력   : pcBuffer (char*) - 뒤집을 문자열. 그 자리에서 바꾼다
 *  출력   : pcBuffer (char*) - 뒤집을 문자열. 그 자리에서 바꾼다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → printf() → vsprintf() → ReverseString()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → sprintf() → vsprintf() → ReverseString()
 *  호출하는 곳 : HexToString(), DecimalToString(), vsprintf()
 *  호출하는 함수 : strlen()
 */
void ReverseString( char* pcBuffer )
{
   int iLength;
   int i;
   char cTemp;
   
   
   // 문자열의 가운데를 중심으로 좌/우를 바꿔서 순서를 뒤집음
   iLength = strlen( pcBuffer );
   for( i = 0 ; i < iLength / 2 ; i++ )
   {
       cTemp = pcBuffer[ i ];
       pcBuffer[ i ] = pcBuffer[ iLength - 1 - i ];
       pcBuffer[ iLength - 1 - i ] = cTemp;
   }
}

/**
 *  서식에 맞춰 문자열 만들기
 *
 *  기능   : 가변 인자를 묶어 vsprintf()에 넘긴다
 *  입력   : pcFormatString (const char*) - 서식 문자열
 *           ... (가변 인자) - 서식에 넣을 값들
 *  출력   : pcBuffer (char*) - 결과 문자열. 크기를 검사하지 않으므로 넉넉해야 한다
 *  반환   : int - 만들어진 문자열의 길이
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → sprintf()
 *           또는 부트로더 → START → Main() → I915_KBL_Init() → DebugLog_Write() → sprintf()
 *  호출하는 곳 : hda_setup_codec(), HDA_GetOutputName(), Show(), FindDrive(), ReadFirmware(), StartRealtek(), OpNote(), StartAdapter() 외 172곳
 *  호출하는 함수 : vsprintf()
 */
int sprintf( char* pcBuffer, const char* pcFormatString, ... )
{
    va_list ap;
    int iReturn;
    
    // 가변 인자를 꺼내서 vsprintf() 함수에 넘겨줌
    va_start( ap, pcFormatString );
    iReturn = vsprintf( pcBuffer, pcFormatString, ap );
    va_end( ap );
    
    return iReturn;
}

/**
 *  서식에 맞춰 문자열 만들기 (가변 인자 목록을 받는 쪽)
 *
 *  기능   : %를 만나면 플래그(-, 0) → 너비 → .정밀도 → 길이(l, h, z) → 종류 순서로 읽는다
 *             %s 문자열, %c 문자, %d %i 부호 있는 정수, %u 부호 없는 정수, %x %X 16진수, %p %q %Q 64비트 16진수,
 *             %f 실수 (항상 소수점 둘째 자리까지, 음수는 지원하지 않는다)
 *           너비와 정밀도에 *는 쓸 수 없고, +와 공백 플래그는 읽기만 하고 무시한다
 *  입력   : pcFormatString (const char*) - 서식 문자열
 *           ap (va_list) - va_start()로 준비한 가변 인자 목록
 *  출력   : pcBuffer (char*) - 결과 문자열. 크기를 검사하지 않는다
 *  반환   : int - 만들어진 문자열의 길이
 *  콜스택 : 부트로더 → START → Main() → printf() → vsprintf()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → sprintf() → vsprintf()
 *  호출하는 곳 : sprintf(), printf(), DebugLog_Write()
 *  호출하는 함수 : strlen(), memcpy(), DecimalToString(), ReverseString(), HexToString()
 */
int vsprintf( char* pcBuffer, const char* pcFormatString, va_list ap )
{
    QWORD i, j, k;
    int iBufferIndex = 0;
    int iFormatLength, iCopyLength;
    char* pcCopyString;
    QWORD qwValue;
    int iValue;
    double dValue;
    char vcNumBuf[ 64 ];

    // 포맷 문자열의 길이를 읽어서 문자열의 길이만큼 데이터를 출력 버퍼에 출력
    iFormatLength = strlen( pcFormatString );
    for( i = 0 ; i < ( QWORD )iFormatLength ; i++ ) 
    {
        // %로 시작하면 데이터 타입 문자로 처리
        if( pcFormatString[ i ] == '%' ) 
        {
            BOOL bLeftAlign = FALSE;
            BOOL bZeroPad   = FALSE;
            int  iWidth     = 0;
            int  iPrecision = -1;
            int  iLongCount = 0;

            i++;
            if( pcFormatString[ i ] == '%' )
            {
                pcBuffer[ iBufferIndex++ ] = '%';
                continue;
            }

            // 1) Flags (-, 0, +, space)
            while( pcFormatString[ i ] == '-' || pcFormatString[ i ] == '0' ||
                   pcFormatString[ i ] == '+' || pcFormatString[ i ] == ' ' )
            {
                if( pcFormatString[ i ] == '-' ) bLeftAlign = TRUE;
                if( pcFormatString[ i ] == '0' ) bZeroPad   = TRUE;
                i++;
            }

            // 2) Field width
            while( pcFormatString[ i ] >= '0' && pcFormatString[ i ] <= '9' )
            {
                iWidth = ( iWidth * 10 ) + ( pcFormatString[ i ] - '0' );
                i++;
            }

            // 3) Precision (.N)
            if( pcFormatString[ i ] == '.' )
            {
                i++;
                iPrecision = 0;
                while( pcFormatString[ i ] >= '0' && pcFormatString[ i ] <= '9' )
                {
                    iPrecision = ( iPrecision * 10 ) + ( pcFormatString[ i ] - '0' );
                    i++;
                }
            }

            // 4) Length modifiers (h, hh, l, ll, z)
            while( pcFormatString[ i ] == 'l' || pcFormatString[ i ] == 'h' || pcFormatString[ i ] == 'z' )
            {
                if( pcFormatString[ i ] == 'l' || pcFormatString[ i ] == 'z' )
                    iLongCount++;
                i++;
            }

            switch( pcFormatString[ i ] ) 
            {
                // 문자열 출력  
            case 's':
                pcCopyString = ( char* ) ( va_arg( ap, char* ) );
                if( pcCopyString == NULL )
                    pcCopyString = "(null)";
                iCopyLength = strlen( pcCopyString );
                if( iPrecision >= 0 && iCopyLength > iPrecision )
                    iCopyLength = iPrecision;
                if( !bLeftAlign && iWidth > iCopyLength )
                {
                    for( j = 0 ; j < ( QWORD )( iWidth - iCopyLength ) ; j++ )
                        pcBuffer[ iBufferIndex++ ] = ' ';
                }
                memcpy( pcBuffer + iBufferIndex, pcCopyString, iCopyLength );
                iBufferIndex += iCopyLength;
                if( bLeftAlign && iWidth > iCopyLength )
                {
                    for( j = 0 ; j < ( QWORD )( iWidth - iCopyLength ) ; j++ )
                        pcBuffer[ iBufferIndex++ ] = ' ';
                }
                break;
                
                // 문자 출력
            case 'c':
                pcBuffer[ iBufferIndex++ ] = ( char ) ( va_arg( ap, int ) );
                break;

                // 부호 있는 10진 정수 출력
            case 'd':
            case 'i':
            {
                long lSigned = ( iLongCount > 0 ) ? va_arg( ap, long ) : ( long )va_arg( ap, int );
                int iNumLen = DecimalToString( lSigned, vcNumBuf );
                int iPad = ( iWidth > iNumLen ) ? ( iWidth - iNumLen ) : 0;
                if( !bLeftAlign && iPad > 0 )
                {
                    char cPad = bZeroPad ? '0' : ' ';
                    int iStart = 0;
                    if( bZeroPad && vcNumBuf[ 0 ] == '-' )
                    {
                        pcBuffer[ iBufferIndex++ ] = '-';
                        iStart = 1;
                        iNumLen--;
                    }
                    for( j = 0 ; j < ( QWORD )iPad ; j++ )
                        pcBuffer[ iBufferIndex++ ] = cPad;
                    memcpy( pcBuffer + iBufferIndex, vcNumBuf + iStart, iNumLen );
                    iBufferIndex += iNumLen;
                }
                else
                {
                    memcpy( pcBuffer + iBufferIndex, vcNumBuf, iNumLen );
                    iBufferIndex += iNumLen;
                    for( j = 0 ; j < ( QWORD )iPad ; j++ )
                        pcBuffer[ iBufferIndex++ ] = ' ';
                }
                break;
            }

                // 부호 없는 10진 정수 출력
            case 'u':
            {
                QWORD qwUnsigned = ( iLongCount > 0 ) ? va_arg( ap, QWORD ) : ( QWORD )va_arg( ap, DWORD );
                int iNumLen = 0;
                if( qwUnsigned == 0 )
                {
                    vcNumBuf[ iNumLen++ ] = '0';
                }
                else
                {
                    while( qwUnsigned > 0 )
                    {
                        vcNumBuf[ iNumLen++ ] = '0' + ( char )( qwUnsigned % 10 );
                        qwUnsigned /= 10;
                    }
                }
                vcNumBuf[ iNumLen ] = '\0';
                ReverseString( vcNumBuf );
                int iPad = ( iWidth > iNumLen ) ? ( iWidth - iNumLen ) : 0;
                if( !bLeftAlign )
                {
                    char cPad = bZeroPad ? '0' : ' ';
                    for( j = 0 ; j < ( QWORD )iPad ; j++ )
                        pcBuffer[ iBufferIndex++ ] = cPad;
                }
                memcpy( pcBuffer + iBufferIndex, vcNumBuf, iNumLen );
                iBufferIndex += iNumLen;
                if( bLeftAlign )
                {
                    for( j = 0 ; j < ( QWORD )iPad ; j++ )
                        pcBuffer[ iBufferIndex++ ] = ' ';
                }
                break;
            }
                
                // 4바이트/8바이트 Hex 출력
            case 'x':
            case 'X':
            case 'q':
            case 'Q':
            case 'p':
            {
                BOOL bLower = ( pcFormatString[ i ] == 'x' || pcFormatString[ i ] == 'p' );
                if( pcFormatString[ i ] == 'q' || pcFormatString[ i ] == 'Q' ||
                    pcFormatString[ i ] == 'p' || iLongCount > 0 )
                {
                    qwValue = va_arg( ap, QWORD );
                }
                else
                {
                    // [비트] l이 붙지 않은 %x는 32비트 값이다. 상위 32비트에 섞인 값을 지운다
                    qwValue = ( QWORD )( va_arg( ap, DWORD ) ) & 0xFFFFFFFFULL;
                }
                int iNumLen = HexToString( qwValue, vcNumBuf );
                if( bLower )
                {
                    for( j = 0 ; j < ( QWORD )iNumLen ; j++ )
                    {
                        if( vcNumBuf[ j ] >= 'A' && vcNumBuf[ j ] <= 'F' )
                            vcNumBuf[ j ] = ( char )( vcNumBuf[ j ] - 'A' + 'a' );
                    }
                }
                int iPad = ( iWidth > iNumLen ) ? ( iWidth - iNumLen ) : 0;
                if( !bLeftAlign )
                {
                    char cPad = bZeroPad ? '0' : ' ';
                    for( j = 0 ; j < ( QWORD )iPad ; j++ )
                        pcBuffer[ iBufferIndex++ ] = cPad;
                }
                memcpy( pcBuffer + iBufferIndex, vcNumBuf, iNumLen );
                iBufferIndex += iNumLen;
                if( bLeftAlign )
                {
                    for( j = 0 ; j < ( QWORD )iPad ; j++ )
                        pcBuffer[ iBufferIndex++ ] = ' ';
                }
                break;
            }
            
                // 소수점 둘째 자리까지 실수를 출력
            case 'f':
                dValue = ( double) ( va_arg( ap, double ) );
                dValue += 0.005;
                pcBuffer[ iBufferIndex ] = '0' + ( QWORD ) ( dValue * 100 ) % 10;
                pcBuffer[ iBufferIndex + 1 ] = '0' + ( QWORD ) ( dValue * 10 ) % 10;
                pcBuffer[ iBufferIndex + 2 ] = '.';
                for( k = 0 ; ; k++ )
                {
                    if( ( ( QWORD ) dValue == 0 ) && ( k != 0 ) )
                    {
                        break;
                    }
                    pcBuffer[ iBufferIndex + 3 + k ] = '0' + ( ( QWORD ) dValue % 10 );
                    dValue = dValue / 10;
                }
                pcBuffer[ iBufferIndex + 3 + k ] = '\0';
                ReverseString( pcBuffer + iBufferIndex );
                iBufferIndex += 3 + k;
                break;

            default:
                if( pcFormatString[ i ] != '\0' )
                    pcBuffer[ iBufferIndex++ ] = pcFormatString[ i ];
                break;
            }
        } 
        // 일반 문자열 처리
        else
        {
            pcBuffer[ iBufferIndex ] = pcFormatString[ i ];
            iBufferIndex++;
        }
    }
    
    pcBuffer[ iBufferIndex ] = '\0';
    return iBufferIndex;
}

/**
 *  부팅 뒤 지난 시간
 *
 *  입력   : 없음
 *  반환   : QWORD - 밀리초. 타이머 인터럽트가 1ms마다 1씩 늘린다
 *  콜스택 : 부트로더 → START → Main() → GetTickCount()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → GetTickCount()
 *  호출하는 곳 : hda_start_rings(), hda_ring_verb(), hda_prepare_stream(), hda_probe(), HDA_WatchdogTick(), Extended(), TermInner(), Begin() 외 185곳
 */
QWORD GetTickCount( void )
{
    return g_qwTickCount;
}

/**
 *  밀리세컨드(milisecond) 동안 대기
 *
 *  기능   : 깨어날 시각을 TCB에 적고 다른 태스크로 넘긴다. 실행할 태스크가 없으면 hlt로 CPU를 쉬게 한다
 *           인터럽트가 꺼진 상태에서 부르면 hlt 대신 pause로 돈다 (깨어나지 못하는 일을 막는다)
 *  입력   : qwMillisecond (QWORD) - 기다릴 시간 (밀리초). 0이어도 다음 틱까지 기다린다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → Sleep()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Sleep()
 *  호출하는 곳 : hda_probe(), ECWait(), Extended(), Ask(), StartRealtek(), StartAdapter(), Bluetooth_Task(), CameraAppTask() 외 139곳
 *  호출하는 함수 : SetInterruptFlag(), GetRunningTask(), GetAPICID(), Schedule(), SetProcessorHltSleepState(), Hlt, Pause
 */
void Sleep( QWORD qwMillisecond )
{
    QWORD qwLastTickCount;
    QWORD qwRFlags;
    
    qwLastTickCount = g_qwTickCount;
    
    while( ( g_qwTickCount - qwLastTickCount ) <= qwMillisecond )
    {
        // 깨어날 시각을 적어 두면 스케줄러가 그때까지 다른 태스크만 실행한다
        BOOL bPrevious = SetInterruptFlag( FALSE );
        TCB* pstTask = GetRunningTask( GetAPICID() );
        // [비트] 유휴 태스크는 재우면 안 되므로 TASK_FLAGS_IDLE 비트가 0일 때만 깨어날 시각을 적는다
        if( pstTask != NULL && ( pstTask->qwFlags & TASK_FLAGS_IDLE ) == 0 )
        {
            pstTask->qwWakeTick = qwLastTickCount + qwMillisecond + 1;
        }
        SetInterruptFlag( bPrevious );
        Schedule();
        if( ( g_qwTickCount - qwLastTickCount ) > qwMillisecond )
        {
            break;
        }
        __asm__ volatile( "pushfq\n\tpop %0" : "=r"( qwRFlags ) );
        // [비트] RFLAGS의 비트 9(IF)가 1이면 인터럽트가 켜져 있다
        if( qwRFlags & 0x200 )
        {
            BYTE bAPIC = GetAPICID();
            SetProcessorHltSleepState( bAPIC, TRUE );
            Hlt();
            SetProcessorHltSleepState( GetAPICID(), FALSE );
        }
        else
        {
            Pause();
        }
    }
}

/**
 *  그래픽 모드인지 여부를 반환
 *
 *  입력   : 없음
 *  반환   : BOOL - 그래픽 모드이면 TRUE, 텍스트 모드이면 FALSE
 *  콜스택 : 부트로더 → START → Main() → InitializeConsole() → IsGraphicMode()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → IsGraphicMode()
 *  호출하는 곳 : CameraAppTask(), InitializeConsole(), SetCursor(), GetCh(), FileExplorerTask(), FileViewerTask(), WindowManagerGUITask(), HelloWorldGUITask() 외 8곳
 */
BOOL IsGraphicMode( void )
{
    // 그래픽 모드 시작 여부가 저장된 어드레스(0x7C0A)
    if( *( BYTE* ) VBE_STARTGRAPHICMODEFLAGADDRESS == 0 )
    {
        return FALSE;
    }
    
    return TRUE;
}


/**
 *  어떤 주소를 맡는 페이지 테이블 항목 찾기
 *
 *  기능   : CR3에서 시작해 level까지 한 단계씩 내려간다. 2MB 페이지는 구분하지 않는다
 *  입력   : address (unsigned long long) - 조사할 가상 주소
 *           level (int) - 어느 단계의 항목을 원하는지 (3이 가장 위)
 *  반환   : unsigned long long* - 항목의 값, 중간에 없는 테이블을 만나면 0
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : ReadCr3
 */
unsigned long long *GetEntryLevel(unsigned long long address, int level)
{
	unsigned long long index = address / 0x1000;
	unsigned long long indices[4] = {
        index % 512,
        // [비트] 페이지 번호를 9칸 밀면 PD 번호 (테이블 하나에 512 = 2의 9제곱 항목)
        (index >> 9) % 512,
        // [비트] 18칸 밀면 PDPT 번호
        (index >> 18) % 512,
        // [비트] 27칸 밀면 PML4 번호
        (index >> 27) % 512
    };
	unsigned long long *latest = (unsigned long long *)ReadCr3();

	int l;
    for(l = 3; l >= level; l --) {
    	// [비트] 하위 12비트(플래그)를 지워 다음 테이블의 주소만 남긴다
    	unsigned long long *followed = (unsigned long long *)(*latest & ~0xfff);
        // if the present bit (P) is clear and we have more to go, then error.
        // [비트] 비트 0(P)이 0이면 그 아래 테이블이 없다
        if(l != level && (*latest & 1) == 0) {
            return 0;
        }
        // TODO: check for size bit here
        latest = followed + indices[l];
    }
    return *latest;
}

/**
 *  가상 주소를 물리 주소로 바꾸기 (2MB 페이지)
 *
 *  기능   : PML4 → PDPT → PD 순서로 항목을 따라가 2MB 페이지의 시작을 찾고 페이지 안의 오프셋을 더한다
 *  입력   : virtualaddr (void*) - 바꿀 가상 주소
 *  반환   : unsigned long long* - 물리 주소
 *  주의   : 지금은 쓰는 곳이 없다. unsigned long long 포인터에 오프셋을 더해서 오프셋이 8배로 계산되고, 상위 주소를
 *           하위 자리에 합치므로 그대로 쓰면 틀린 주소가 나온다. 이 커널은 가상 주소 = 물리 주소라 필요가 없다
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : ReadCr3
 */
unsigned long long *GetPhysAddr(void *virtualaddr)
{
	// [비트] 주소의 비트 47~39 = PML4 번호 (9비트라서 & 0x1ff)
	unsigned long pml4index     = (unsigned long)virtualaddr >> 39 & 0x1ff;
	// [비트] 비트 38~30 = PDPT 번호
	unsigned long pdpindex 		= (unsigned long)virtualaddr >> 30 & 0x1ff;
	// [비트] 비트 29~21 = PD 번호
	unsigned long pdindex  		= (unsigned long)virtualaddr >> 21 & 0x1ff;
//	unsigned long ptindex  		= (unsigned long)virtualaddr >> 12 & 0x1ff;
//	unsigned long offset   		= (unsigned long)virtualaddr & 0xfff;

	//4단계까지만 사용 (pml4,pdp,pd)

//	printf("pml4 %d pdpindex %d pdindex %d \n",	pml4index,pdpindex,pdindex);

	PML4TENTRY *pstPML4TEntry = ( PML4TENTRY* ) ReadCr3();
//	PDPTENTRY  *pstPDPTEntry = ( PDPTENTRY* ) 0x101000;
//	PDENTRY    *pstPDEntry = ( PDENTRY* ) 0x102000;

	// [비트] 하위 12비트(플래그)를 밀어내고 주소 부분만 남긴다
	unsigned long lowAddress = ((pstPML4TEntry[pml4index].dwAttributeAndLowerBaseAddress >> 12));
	// [비트] 상위 DWORD에서 주소의 비트 39~32만 꺼낸다
	unsigned long upperAddress = (pstPML4TEntry[pml4index].dwUpperBaseAddressAndEXB & 0xff);

	unsigned long long pdp4Address = lowAddress;
	// [비트] 다시 12칸 밀어 원래 자리로 되돌린다
	pdp4Address = pdp4Address << 12 | upperAddress;
//	printf("lowAddress %q upperAddress %q pdpe Address %q base %q\n",lowAddress,upperAddress,pdp4Address,pstPML4TEntry->dwAttributeAndLowerBaseAddress);

	PDPTENTRY *pstPDPTEntry = ( PDPTENTRY* ) pdp4Address;

	// [비트] PDPT 항목에서도 같은 방법으로 주소를 꺼낸다
	lowAddress = ((pstPDPTEntry[pdpindex].dwAttributeAndLowerBaseAddress >> 12));
	// [비트] 상위 주소 8비트
	upperAddress = (pstPDPTEntry[pdpindex].dwUpperBaseAddressAndEXB & 0xff);
	unsigned long long pdAddress = lowAddress;
	// [비트] PD의 주소로 합친다
	pdAddress = pdAddress << 12 | upperAddress;

//	printf("lowAddress %q upperAddress %q pde Address %q base %q\n",lowAddress,upperAddress,pdAddress,pstPDPTEntry->dwAttributeAndLowerBaseAddress);
	PDENTRY    *pstPDEntry = ( PDENTRY* ) pdAddress;

	// [비트] PD 항목이 가리키는 2MB 페이지의 주소
	lowAddress = ((pstPDEntry[pdindex].dwAttributeAndLowerBaseAddress >> 12));
	// [비트] 상위 주소 8비트
	upperAddress = (pstPDEntry[pdindex].dwUpperBaseAddressAndEXB & 0xff);
	unsigned long long pAddress = lowAddress;
	// [비트] 2MB 페이지의 주소로 합친다
	pdAddress = pdAddress << 12 | upperAddress;


//	printf("pdentry %q %q\n",virtualaddr,pdAddress);

	// [비트] 하위 21비트 = 2MB 페이지 안에서의 위치
	unsigned long virtualoffset = ((unsigned long )virtualaddr & 0x1FFFFF);

	unsigned long long *ptr = (unsigned long long *)pdAddress + virtualoffset;

	return ptr;//(unsigned long long *)(&pstPDEntry[pdindex] + ((unsigned long long *)virtualaddr & (unsigned long long *)0x1FFFFF));
}

/**
 *  문자열의 길이
 *
 *  입력   : str (const char*) - 문자열
 *  반환   : size_t - 끝의 0을 뺀 글자 수 (바이트)
 *  콜스택 : 부트로더 → START → Main() → printf() → vsprintf() → strlen()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_ReportNested() → DebugLog_DrawCrashLines() → strlen()
 *  호출하는 곳 : ReverseString(), vsprintf(), strcat(), IsOSI(), SameID(), StartAdapter(), CameraAppTask(), PrintfString() 외 201곳
 */
size_t strlen(const char* str)
{
    size_t retval = 0;
    for (; *str != '\0'; ++str)
        ++retval;
    return retval;
}

/**
 *  가장 높은 1비트의 위치
 *
 *  기능   : CPU의 bsr 명령을 쓴다. 2의 몇 제곱인지 구할 때 쓴다
 *  입력   : val (int) - 검사할 값. 0이면 결과가 정해지지 않는다
 *  반환   : int - 비트 번호 (0~31)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → ohci_scheduleTransfer() → ohci_frequencyIndex() → bsr()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer() → ohci_scheduleTransfer() → ohci_frequencyIndex() → bsr()
 *  호출하는 곳 : ohci_frequencyIndex()
 */
int bsr(int val)
{
  int result;
  __asm__("bsr %1, %0" : "=r"(result) : "r"(val));
  return result;
}


/**
 *  값을 배수로 올리기
 *
 *  입력   : val (uint32_t) - 올릴 값
 *           alignment (uint32_t) - 배수. 2의 거듭제곱이어야 한다. 0이면 그대로 돌려준다
 *  반환   : uint32_t - val 이상인 가장 작은 alignment의 배수
 *  콜스택 : 부트로더 → START → Main() → … → usb_hc_install() → xhci_install() → hc_constructRootPorts() → array_resize_() → alignUp()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_start() → ohci_setupHC() → hc_constructRootPorts() → array_resize_() → alignUp()
 *  호출하는 곳 : array_resize_()
 */
uint32_t alignUp(uint32_t val, uint32_t alignment)
{
    if (!alignment)
        return val;
    --alignment;
    // [비트] alignment가 8이면 앞에서 1을 빼 7(0111)이 됐다. 7을 더하고 하위 3비트를 지우면 8의 배수로 올라간다
    return (val+alignment) & ~alignment;
}


/**
 *  값을 배수로 내리기
 *
 *  입력   : val (uint32_t) - 내릴 값
 *           alignment (uint32_t) - 배수. 2의 거듭제곱이어야 한다. 0이면 그대로 돌려준다
 *  반환   : uint32_t - val 이하인 가장 큰 alignment의 배수
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
uint32_t alignDown(uint32_t val, uint32_t alignment)
{
    if (!alignment)
        return val;
    // [비트] alignment - 1에 해당하는 하위 비트를 모두 지운다
    return val & ~(alignment-1);
}

/**
 *  메모리를 4바이트 값으로 채우기
 *
 *  입력   : val (uint32_t) - 채울 값 (4바이트)
 *           dwords (size_t) - 채울 DWORD의 개수
 *  출력   : dest (uint32_t*) - 채울 메모리의 시작
 *  반환   : uint32_t* - dest를 그대로 돌려준다
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
uint32_t* memsetl(uint32_t* dest, uint32_t val, size_t dwords)
{
    uint32_t* retval = dest;
    __asm__ volatile("cld\n"
                     "rep stosl" : "+D"(dest), "+c"(dwords) : "a"(val) : "memory");

    return retval;
}

/**
 *  16비트 값의 바이트 순서 뒤집기 (호스트 → 네트워크)
 *
 *  기능   : x86은 낮은 바이트를 먼저 쓰고 네트워크는 높은 바이트를 먼저 쓴다. xchg로 두 바이트를 바꾼다
 *  입력   : v (uint16_t) - 바꿀 값
 *  반환   : uint16_t - 바이트 순서가 뒤집힌 값. 다시 부르면 원래 값이 된다 (ntohs도 같은 함수)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_htons() → htons()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → htons()
 *  호출하는 곳 : SVR(), NetTest(), smb_open_connection(), connectServer(), connectServer2(), dhcp_config_if(), dns_query_server(), http_get_once() 외 19곳
 */
uint16_t htons(uint16_t v)
{
    __asm__("xchg %h0, %b0" : "+Q"(v));
    return (v);
}

/**
 *  32비트 값의 바이트 순서 뒤집기 (호스트 → 네트워크)
 *
 *  기능   : bswap 명령으로 네 바이트의 순서를 뒤집는다
 *  입력   : v (uint32_t) - 바꿀 값
 *  반환   : uint32_t - 바이트 순서가 뒤집힌 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_htonl() → htonl()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → htonl()
 *  호출하는 곳 : dhcp_config_if(), tcp_output(), tcp_send_reset(), tcp_input(), tcp_incoming(), net_proto_tcp6_connect(), net_proto_tcp6_send(), net_proto_tcp6_accept() 외 8곳
 */
uint32_t htonl(uint32_t v)
{
    __asm__("bswap %0" : "+r"(v));
    return (v);
}

/**
 *  문자열 뒤에 문자열 붙이기
 *
 *  입력   : dest (char*) - 앞 문자열. 뒤에 src가 붙는다. 자리가 넉넉해야 한다
 *           src (const char*) - 붙일 문자열
 *  출력   : dest (char*) - 앞 문자열. 뒤에 src가 붙는다. 자리가 넉넉해야 한다
 *  반환   : char* - dest
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_lstrcatA() → strcat()
 *  호출하는 곳 : w32_lstrcatA(), w32_strcat()
 *  호출하는 함수 : strcpy(), strlen()
 */
char* strcat(char* dest, const char* src)
{
    strcpy(dest + strlen(dest), src);
    return dest;
}

/**
 *  문자열 복사
 *
 *  입력   : src (const char*) - 원본 문자열
 *  출력   : dest (char*) - 복사할 곳. 끝의 0까지 들어갈 자리가 있어야 한다
 *  반환   : char* - dest
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FindFirstFileA() → strcpy()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_SearchPathA() → strcpy()
 *  호출하는 곳 : strcat(), NetTest(), VncCmd(), WgetCmd(), fatfs_list_directory_next(), DrawTaskbarContents(), VNCViewerTask(), pe_map_and_bind() 외 30곳
 */
char* strcpy(char* dest, const char* src)
{
    char* save = dest;
    while ((*dest++ = *src++));
    return save;
}

/**
 *  문자열에서 글자 찾기
 *
 *  입력   : str (const char*) - 문자열
 *           character (int) - 찾을 글자. 0을 넣으면 문자열의 끝을 찾는다
 *  반환   : char* - 처음 나오는 위치, 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_fopen() → strchr()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_SearchPathA() → strchr()
 *  호출하는 곳 : w32_fopen(), w32_strchr(), wow_get_import(), wow_module_name(), wow_module_proc(), wow_load_library(), h32_SearchPathA()
 */
char* strchr(const char* str, int character)
{
    for (;; str++)
    {
        // the order here is important
        if (*str == character)
        {
            return (char*)str;
        }
        if (*str == 0) // end of string
        {
            return (0);
        }
    }
}

/**
 *  빈칸 글자인가
 *
 *  입력   : c (int) - 검사할 글자
 *  반환   : int - 탭, 줄 바꿈(0x09~0x0D), 공백이면 1, 아니면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_strtol() → strtol() → isspace()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetPrivateProfileIntA() → atoi() → strtol() → isspace()
 *  호출하는 곳 : strtol()
 */
int isspace(int c)
{
    return ((c >= 0x09 && c <= 0x0D) || c == ' ');
}


/**
 *  문자열을 정해진 진법의 숫자로 바꾸기
 *
 *  기능   : 앞의 빈칸과 부호를 처리하고, 진법이 0이면 0x로 시작할 때 16진수, 아니면 10진수로 본다
 *           값이 넘쳐서 0 이하가 되면 -1로 바꾸고 나머지 숫자는 건너뛴다
 *  입력   : nptr (const char*) - 숫자 문자열
 *           base (int) - 진법 (0 또는 2~36)
 *  출력   : endptr (char**) - 숫자가 끝난 위치. 필요 없으면 NULL
 *  반환   : long int - 바뀐 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_strtol() → strtol()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetPrivateProfileIntA() → atoi() → strtol()
 *  호출하는 곳 : atoi(), w32_strtol()
 *  호출하는 함수 : isspace()
 */
long int strtol(const char* nptr, char** endptr, int base)
{
    long num = 0;

    if (base && (base < 2 || base > 36))
        return num;

    while (isspace(*nptr))
        ++nptr; // skip spaces

    int sign = *nptr == '-' ? -1 : 1;
    if (*nptr == '-' || *nptr == '+')
        ++nptr;

    if (base == 0)
    {
        base = 10;
        if (*nptr == '0' && (*(++nptr) == 'X' || *nptr == 'x'))
        {
            ++nptr;
            base = 16;
        }
    }
    else if (base == 16)
    {
        if (*nptr == '0' && (*(++nptr) == 'X' || *nptr == 'x'))
            ++nptr;
    }

    while (*nptr == '0')
        ++nptr;

    for (; *nptr != '\0'; ++nptr)
    {
        if (*nptr - '0' < base && *nptr - '0' >= 0)
        {
            num = num * base + *nptr - '0';
            if (num <= 0)
            {
                num = -1;
                break;
            }
        }
        // [비트] 0x20(비트 5)을 켜면 영어 대문자가 소문자가 된다. 대문자, 소문자를 한 번에 비교한다
        else if ((*nptr | 0x20) - 'a' + 10 < base &&
            (*nptr | 0x20) - 'a' + 10 >= 0)
        { // 'x' | 0x20 =~= tolower('X')
            // [비트] 소문자로 바꾼 글자에서 'a'를 빼고 10을 더하면 a = 10, b = 11 ... 이 된다
            num = num * base + (*nptr | 0x20) - 'a' + 10;
            if (num <= 0)
            {
                num = -1;
                break;
            }
        }
        else
        {
            break;
        }
    }

    for (; *nptr != '\0'; ++nptr)
    {
        // skip rest of integer constant
        if (!(*nptr - '0' < base && *nptr - '0' >= 0) &&
                // [비트] 건너뛸 글자가 아직 숫자인지 볼 때도 소문자로 바꾸어 비교한다
                !((*nptr | 0x20) - 'a' + 10 < base) &&
                !((*nptr | 0x20) - 'a' + 10 >= 0))
        {
            break;
        }
    }

    if (endptr)
        *endptr = (char*)nptr;

    return num * sign;
}

/**
 *  10진수 문자열을 int로 바꾸기
 *
 *  입력   : nptr (const char*) - 숫자 문자열
 *  반환   : int - 바뀐 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_atoi() → atoi()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetPrivateProfileIntA() → atoi()
 *  호출하는 곳 : NetTest(), VncCmd(), SMB_LoadSaved(), openCon(), passiveMode(), get(), ns_octets_to_ipv4(), ns_handle_key() 외 7곳
 *  호출하는 함수 : strtol()
 */
int atoi(const char* nptr)
{
    return (int)strtol(nptr, 0, 10);
}


/**
 *  메모리 내용을 콘솔에 출력 (디버그용)
 *
 *  입력   : start (const void*) - 출력할 메모리의 시작
 *           count (size_t) - 바이트 수
 *           alpha (bool) - true면 글자로, false면 10진수로 한 줄에 16개씩 출력한다
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → USB_MSD_Flush() → usb_sendSCSICommand() → memshow()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] FormatHDD() → testMSD() → usb_sendSCSICommand() → memshow()
 *  호출하는 곳 : checkSCSICommand(), usb_sendSCSICommand()
 *  호출하는 함수 : printf()
 */
void memshow(const void* start, size_t count, bool alpha)
{
	size_t i = 0;
    for (i = 0; i < count; i++)
    {
        if (alpha)
        {
            printf("%c",((const char*)start)[i]);
        }
        else
        {
            if (i%16 == 0)
            	 printf("\n");
            printf("%d ", ((const uint8_t*)start)[i]);
        }
    }
}

/**
 *  문자열 안에서 문자열 찾기
 *
 *  기능   : 첫 글자가 같은 곳을 찾은 뒤 나머지를 비교하고, 다르면 다음 위치에서 다시 시작한다
 *  입력   : string (char*) - 찾을 대상 문자열
 *           substring (char*) - 찾는 문자열. 비어 있으면 string을 그대로 돌려준다
 *  반환   : char* - 처음 나오는 위치, 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_strstr() → strstr()
 *  호출하는 곳 : passiveMode(), w32_strstr()
 */
char *strstr(char *string, char *substring)
{
    char *a, *b;
    int idx = 0;
    /* First scan quickly through the two strings looking for a
     * single-character match.  When it's found, then compare the
     * rest of the substring.
     */

    b = substring;
    if (*b == 0)
    {
    	return string;
    }

    for ( ; *string != 0; string += 1)
    {
    	if (*string != *b)
    	{
    		continue;
    	}

    	a = string;

		while (1)
		{
			if (*b == 0)
			{
				return string;
			}
			if (*a++ != *b++)
			{
				break;
			}
		}

		b = substring;
    }
    return (char *) 0;
}

