/**
 *  파일 : Page.h
 *
 *  전체 기능 : 옛 BIOS 부팅용 페이지 테이블의 항목 모양과 속성 비트. 이 파일을 쓰는 곳 : Main.c, Page.c
 */


#ifndef __PAGE_H__
#define __PAGE_H__

#include  "Types.h"

////////////////////////////////////////////////////////////////////////////////
//
// 매크로
//
////////////////////////////////////////////////////////////////////////////////
// 하위 32비트 용 속성 필드
// [비트] 비트 0 있음, 1 쓰기 가능, 2 유저도 사용, 3 바로 쓰기, 4 캐시 끔, 5 읽었음, 6 썼음, 7 큰 쪽(2MB), 8 전역, 12 PAT
#define PAGE_FLAGS_P        0x00000001  // Present
#define PAGE_FLAGS_RW       0x00000002  // Read/Write
#define PAGE_FLAGS_US       0x00000004  // User/Supervisor(플래그 설정 시 유저 레벨)
#define PAGE_FLAGS_PWT      0x00000008  // Page Level Write-through
#define PAGE_FLAGS_PCD      0x00000010  // Page Level Cache Disable
#define PAGE_FLAGS_A        0x00000020  // Accessed
#define PAGE_FLAGS_D        0x00000040  // Dirty
#define PAGE_FLAGS_PS       0x00000080  // Page Size
#define PAGE_FLAGS_G        0x00000100  // Global
#define PAGE_FLAGS_PAT      0x00001000  // Page Attribute Table Index
// 상위 32비트 용 속성 필드
// [비트] 항목 전체로는 비트 63 = 이 쪽의 코드를 실행할 수 없다
#define PAGE_FLAGS_EXB      0x80000000  // Execute Disable 비트  
// 아래는 편의를 위해 정의한 플래그
#define PAGE_FLAGS_DEFAULT  ( PAGE_FLAGS_P | PAGE_FLAGS_RW )

// 기타 페이징 관련
#define PAGE_TABLESIZE      0x1000
#define PAGE_MAXENTRYCOUNT  512
#define PAGE_DEFAULTSIZE    0x200000

////////////////////////////////////////////////////////////////////////////////
//
// 구조체
//
////////////////////////////////////////////////////////////////////////////////
#pragma pack( push, 1 )

// 페이지 엔트리에 대한 자료구조
typedef struct PageTableEntryStruct
{
    // PML4T와 PDPTE의 경우
    // 1 비트 P, RW, US, PWT, PCD, A, 3 비트 Reserved, 3 비트 Avail, 
    // 20 비트 Base Address
    // PDE의 경우
    // 1 비트 P, RW, US, PWT, PCD, A, D, 1, G, 3 비트 Avail, 1 비트 PAT, 8 비트 Avail, 
    // 11 비트 Base Address
    DWORD dwAttributeAndLowerBaseAddress;
    // 8 비트 Upper BaseAddress, 12 비트 Reserved, 11 비트 Avail, 1 비트 EXB 
    DWORD dwUpperBaseAddressAndEXB;
} PML4TENTRY, PDPTENTRY, PDENTRY, PTENTRY;

#pragma pack( pop )

////////////////////////////////////////////////////////////////////////////////
//
//  함수
//
////////////////////////////////////////////////////////////////////////////////
// 1MB 위치에 64GB까지의 페이지 테이블을 만든다
void InitializePageTables( void );
// 항목 하나에 주소와 속성을 쓴다. pstEntry 출력, dwUpper/LowerBaseAddress 물리 주소, dwLower/UpperFlags 속성
void SetPageEntryData( PTENTRY* pstEntry, DWORD dwUpperBaseAddress,
        DWORD dwLowerBaseAddress, DWORD dwLowerFlags, DWORD dwUpperFlags );

#endif /*__PAGE_H__*/
