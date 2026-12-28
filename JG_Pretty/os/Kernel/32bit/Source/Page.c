/**
 *  파일 : Page.c
 *
 *  전체 기능 : 옛 BIOS 부팅용 페이지 테이블 만들기. 가상 주소와 물리 주소를 같게 64GB까지 잇는다
 *  지금 쓰는 UEFI 부팅에서는 쓰지 않는다. 이 파일을 쓰는 곳 : Main.c
 *
 *  메모리 : 0x100000 PML4(1쪽), 0x101000 PDPT(1쪽), 0x102000 페이지 디렉터리(64쪽, 항목 하나가 2MB)
 */


#include "Page.h"
#include "../../64bit/Source/Task.h"

// 02.Kernel64/Source/DynamicMemory.h에 있는 동적 메모리 영역의 시작 위치를 옮겨옴
// 동적 메모리의 시작 위치가 수정되면 여기도 같이 수정해야 함
// [비트] 0x1FFFFF를 더하고 아래 21비트를 지우면 2MB의 배수로 올림이 된다
#define DYNAMICMEMORY_START_ADDRESS     ( ( TASK_STACKPOOLADDRESS + 0x1fffff ) & \
                                          0xffe00000 )

/**
 *  IA-32e 모드 커널을 위한 페이지 테이블 생성
 *
 *  기능   : 2MB 쪽으로 64GB를 잇는다. 커널 영역은 커널만, 3GB까지는 유저도 쓰게 하고, 3GB 위는 장치가 있어 캐시를 끈다.
 *  입력   : 없음
 *  출력   : 0x100000부터의 페이지 테이블
 *  반환   : 없음
 *  콜스택 : BootLoader.asm → Entry.s → Main() → InitializePageTables()
 *  호출하는 함수 : SetPageEntryData()
 */
void InitializePageTables( void )
{
    PML4TENTRY* pstPML4TEntry;
    PDPTENTRY* pstPDPTEntry;
    PDENTRY* pstPDEntry;
    DWORD dwMappingAddress;
    DWORD dwPageEntryFlags;
    int i;

    // PML4 테이블 생성
     pstPML4TEntry = ( PML4TENTRY* ) 0x100000;
    // 페이지 엔트리를 유저 레벨로 설정하여 유저 레벨에서 접근 가능하도록 설정
    SetPageEntryData( &( pstPML4TEntry[ 0 ] ), 0x00, 0x101000,
            PAGE_FLAGS_DEFAULT | PAGE_FLAGS_US , 0 );
    for( i = 1 ; i < PAGE_MAXENTRYCOUNT ; i++ )
    {
    	SetPageEntryData( &( pstPML4TEntry[ i ] ), 0, 0, 0, 0 );
    }
    
    // 페이지 디렉터리 포인터 테이블 생성
    // 하나의 PDPT로 512GByte까지 매핑 가능하므로 하나로 충분함
    // 64개의 엔트리를 설정하여 64GByte까지 매핑함
    pstPDPTEntry = ( PDPTENTRY* ) 0x101000;
    for( i = 0 ; i < 64 ; i++ )
    {
        // 페이지 엔트리를 유저 레벨로 설정하여 유저 레벨에서 접근 가능하도록 설정
    	SetPageEntryData( &( pstPDPTEntry[ i ] ), 0, 0x102000 + ( i * PAGE_TABLESIZE ),
                PAGE_FLAGS_DEFAULT | PAGE_FLAGS_US , 0 );
    }
    for( i = 64 ; i < PAGE_MAXENTRYCOUNT ; i++ )
    {
    	SetPageEntryData( &( pstPDPTEntry[ i ] ), 0, 0, 0, 0 );
    }
    
    // 페이지 디렉터리 테이블 생성
    // 하나의 페이지 디렉터리가 1GByte까지 매핑 가능 
    // 여유있게 64개의 페이지 디렉터리를 생성하여 총 64GB까지 지원
    pstPDEntry = ( PDENTRY* ) 0x102000;
    dwMappingAddress = 0;
    for( i = 0 ; i < PAGE_MAXENTRYCOUNT * 64 ; i++ )
    {
        // 영역에 따라 페이지 엔트리의 속성을 설정:
        // - 커널 영역(< DYNAMICMEMORY_START_ADDRESS): Supervisor, Write-Back 캐시 활성
        // - 유저 동적 메모리 영역(< 3GB): User, Write-Back 캐시 활성
        // - 3GB 이상(PCI MMIO, APIC, VBE 프레임버퍼): 캐시 비활성(PCD | PWT)
        if( i < ( ( DWORD ) DYNAMICMEMORY_START_ADDRESS / PAGE_DEFAULTSIZE ) )
        {
            dwPageEntryFlags = PAGE_FLAGS_DEFAULT | PAGE_FLAGS_PS;
        }
        else if( i < ( 0xC0000000U / PAGE_DEFAULTSIZE ) )
        {
            dwPageEntryFlags = PAGE_FLAGS_DEFAULT | PAGE_FLAGS_PS | PAGE_FLAGS_US;
        }
        else
        {
            dwPageEntryFlags = PAGE_FLAGS_DEFAULT | PAGE_FLAGS_PS | PAGE_FLAGS_US | PAGE_FLAGS_PCD | PAGE_FLAGS_PWT;
        }
        
        // 32비트로는 상위 어드레스를 표현할 수 없으므로, Mbyte 단위로 계산한 다음
        // 최종 결과를 다시 4Kbyte로 나누어 32비트 이상의 어드레스를 계산함
        // [비트] 2MB를 20비트 밀면 2(MB). i x 2는 MB 단위 주소이고, 12비트 더 밀면 4GB 단위 = 주소의 비트 32 위쪽이다
        SetPageEntryData( &( pstPDEntry[ i ] ),
                ( i * ( PAGE_DEFAULTSIZE >> 20 ) ) >> 12, dwMappingAddress, 
                dwPageEntryFlags, 0 );

        dwMappingAddress += PAGE_DEFAULTSIZE;

    }   
}

/**
 *  페이지 엔트리에 기준 주소와 속성 플래그를 설정
 *
 *  입력   : dwUpperBaseAddress (DWORD) - 물리 주소의 위쪽(비트 32~39)
 *          dwLowerBaseAddress (DWORD) - 물리 주소의 아래 32비트
 *          dwLowerFlags (DWORD) - 아래 32비트의 속성(PAGE_FLAGS_…)
 *          dwUpperFlags (DWORD) - 위 32비트의 속성(PAGE_FLAGS_EXB)
 *  출력   : pstEntry (PTENTRY*) - 페이지 항목
 *  반환   : 없음
 *  콜스택 : BootLoader.asm → Entry.s → Main() → InitializePageTables() → SetPageEntryData()
 */
void SetPageEntryData( PTENTRY* pstEntry, DWORD dwUpperBaseAddress,
        DWORD dwLowerBaseAddress, DWORD dwLowerFlags, DWORD dwUpperFlags )
{
    // [비트] 주소는 4KB의 배수라 아래 12비트가 비어 있으므로 거기에 속성을 OR로 넣는다
    // 위 32비트에는 주소의 비트 32~39만 남기고(AND 0xFF) 속성을 더한다
    pstEntry->dwAttributeAndLowerBaseAddress = dwLowerBaseAddress | dwLowerFlags;
    pstEntry->dwUpperBaseAddressAndEXB = ( dwUpperBaseAddress & 0xFF ) | 
        dwUpperFlags;
}
