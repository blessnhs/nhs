/**
 *  파일 : Main.c
 *
 *  전체 기능 : 옛 BIOS 부팅용 32비트 커널의 시작. 메모리와 CPU를 확인하고 64비트 커널로 넘긴다
 *  지금 쓰는 UEFI 부팅에서는 쓰지 않는다.
 *
 *  콜스택 : BIOS → BootLoader.asm → Entry.s START → PROTECTEDMODE → Main() → Change64BitKernel() → 64비트 커널
 */

#include  "Types.h"
#include "Page.h"
#include "Change64Mode.h"
#include "Util.h"

// Bootstrap Processor 여부가 저장된 어드레스, 부트 로더 영역의 앞쪽에 위치
#define BOOTSTRAPPROCESSOR_FLAGADDRESS  0x7C09

/**
 *  32비트 커널의 처음 함수
 *
 *  기능   : 부트 CPU가 아니면 바로 64비트 모드로 간다. 부트 CPU이면 메모리가 64MB 넘게 있는지 보고, 1~6MB를 비우고,
 *          페이지 테이블을 만들고, 64비트를 지원하는 CPU인지 보고, 64비트 커널을 2MB 위치에 복사한 뒤 넘어간다.
 *          하나라도 실패하면 화면에 이유를 쓰고 멈춘다.
 *  입력   : 없음([0x7C09] - 부트 CPU이면 1)
 *  반환   : 없음(돌아오지 않는다)
 *  콜스택 : BootLoader.asm → Entry.s START → PROTECTEDMODE → Main()
 *  호출하는 함수 : CheckSystemMemory(), Initialize64KernelMemory(), InitializePageTables(), ReadCPUID(),
 *          CopyKernel64ImageTo2Mbyte(), Change64BitKernel(), WriteLine()
 */
void Main( void )
{
    DWORD i;
    DWORD dwEAX, dwEBX, dwECX, dwEDX;
    char vcVendorString[ 13 ] = { 0, };
    
    // Application Processor이면 아래의 코드를 생략하고 바로 64비트 모드로 전환
    if( *( ( BYTE* ) BOOTSTRAPPROCESSOR_FLAGADDRESS ) == 0 )
    {
    	Change64BitKernel();
        while( 1 ) ;
    }
    
    if( CheckSystemMemory() == FALSE )
    {
    	WriteLine( 45, 4, "Fail" );
    	WriteLine( 0, 5, "Not Enough Memory~!! JG OS Requires Over "
                "64Mbyte Memory~!!" );
        while( 1 ) ;
    }
    else
    {
    	WriteLine( 45, 4, "Pass" );
    }
    
    if( Initialize64KernelMemory() == FALSE )
    {
    	WriteLine( 45, 5, "Fail" );
    	WriteLine( 0, 6, "Kernel Area Initialization Fail~!!" );
        while( 1 ) ;
    }

    InitializePageTables();
    
    // 프로세서 제조사 정보 읽기
    ReadCPUID( 0x00, &dwEAX, &dwEBX, &dwECX, &dwEDX );
    // 제조사 이름 12글자는 EBX, EDX, ECX 차례로 4글자씩 들어 있다
    *( DWORD* ) vcVendorString = dwEBX;
    *( ( DWORD* ) vcVendorString + 1 ) = dwEDX;
    *( ( DWORD* ) vcVendorString + 2 ) = dwECX;
    
    // 64비트 지원 유무 확인
    ReadCPUID( 0x80000001, &dwEAX, &dwEBX, &dwECX, &dwEDX );
    // [비트] CPUID 0x80000001의 EDX 비트 29 = 64비트(긴 모드) 지원
    if( dwEDX & ( 1 << 29 ) )
    {
    	WriteLine( 45, 8, "Pass" );
    }
    else
    {
    	WriteLine( 45, 8, "Fail" );
    	WriteLine( 0, 9, "not support 64bit mode~!!" );
        while( 1 ) ;
    }

    CopyKernel64ImageTo2Mbyte();
    
    // IA-32e 모드로 전환
    WriteLine( 0, 10, "Switch To IA-32e Mode" );
    Change64BitKernel();
}

