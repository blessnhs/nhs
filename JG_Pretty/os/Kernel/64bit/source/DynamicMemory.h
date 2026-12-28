/**
 *  file    DynmaicMemory.h
 *  date    2009/04/11
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   동적 메모리 할당과 해제에 관련된 헤더 파일
 */
/**
 *  파일 : DynamicMemory.h
 *
 *  전체 기능 : 동적 메모리의 시작 주소, 블록 크기, 구조체와 함수 선언
 *    NEW와 DEL은 AllocateMemory(), FreeMemory()의 다른 이름이다 (다른 곳에서 가져온 코드가 쓴다)
 */

#ifndef __DYNAMICMEMORY_H__
#define __DYNAMICMEMORY_H__

#include "Types.h"
#include "Synchronization.h"

////////////////////////////////////////////////////////////////////////////////
//
// 매크로
//
////////////////////////////////////////////////////////////////////////////////
// 동적 메모리 영역의 시작 어드레스, 2Mbyte 단위로 정렬
// 더 이상 커널 영역에 스택 영역을 할당하지 않으므로 커널 스택 풀이 시작하던 위치부터
// 동적 메모리 영역을 할당
// [비트] 0x1FFFFF를 더하고 아래 21비트를 지워 2MB 경계로 올린다
#define DYNAMICMEMORY_START_ADDRESS     ( ( TASK_STACKPOOLADDRESS + 0x1fffff ) & \
                                          0xffffffffffe00000 )
// 버디 블록의 최소 크기, 1KB
#define DYNAMICMEMORY_MIN_SIZE          ( 1 * 1024 )

// 비트맵의 플래그
#define DYNAMICMEMORY_EXIST             0x01
#define DYNAMICMEMORY_EMPTY             0x00

////////////////////////////////////////////////////////////////////////////////
//
// 구조체
//
////////////////////////////////////////////////////////////////////////////////
// 비트맵을 관리하는 자료구조
typedef struct kBitmapStruct
{
    BYTE* pbBitmap;
    QWORD qwExistBitCount;
} BITMAP;

// 버디 블록을 관리하는 자료구조
typedef struct kDynamicMemoryManagerStruct
{
    // 자료구조 동기화를 위한 스핀락
    SPINLOCK stSpinLock;
    
    // 블록 리스트의 총 개수와 가장 크기가 가장 작은 블록의 개수, 그리고 할당된 메모리 크기
    int iMaxLevelCount;
    int iBlockCountOfSmallestBlock;
    QWORD qwUsedSize;
    
    // 블록 풀의 시작 어드레스와 마지막 어드레스
    QWORD qwStartAddress;
    QWORD qwEndAddress;
    
    // 할당된 메모리가 속한 블록 리스트의 인덱스를 저장하는 영역과 비트맵 자료구조의 
    // 어드레스
    BYTE* pbAllocatedBlockListIndex;
    BITMAP* pstBitmapOfLevel;
} DYNAMICMEMORY;

////////////////////////////////////////////////////////////////////////////////
//
// 함수
//
////////////////////////////////////////////////////////////////////////////////
void InitializeDynamicMemory( void );
void* AllocateMemory( QWORD qwSize );
BOOL FreeMemory( void* pvAddress );
QWORD GetAllocatedBlockSize( void* pvAddress );
void GetDynamicMemoryInformation( QWORD* pqwDynamicMemoryStartAddress, 
        QWORD* pqwDynamicMemoryTotalSize, QWORD* pqwMetaDataSize, 
        QWORD* pqwUsedMemorySize ); 
DYNAMICMEMORY* kGetDynamicMemoryManager( void );

// 4GB 위쪽 메모리 (HighMemory.c)
#define HIGHMEMORY_MIN_SIZE             0x10000ULL
void InitializeHighMemory( void );
void* AllocateMemoryHigh( QWORD qwSize );
BOOL IsHighMemory( const void* pvAddress );
BOOL FreeHighMemory( void* pvAddress );
QWORD GetHighMemoryBlockSize( void* pvAddress );
void GetHighMemoryInformation( QWORD* pqwTotal, QWORD* pqwUsed );
QWORD GetInstalledRAMSize( void );

static QWORD kCalculateDynamicMemorySize( void );
static int CalculateMetaBlockCount( QWORD qwDynamicRAMSize );
static int AllocationBuddyBlock( QWORD qwAlignedSize );
static QWORD GetBuddyBlockSize( QWORD qwSize );
static int GetBlockListIndexOfMatchSize( QWORD qwAlignedSize );
static int FindFreeBlockInBitmap( int iBlockListIndex );
static void SetFlagInBitmap( int iBlockListIndex, int iOffset, BYTE bFlag );
static BOOL FreeBuddyBlock( int iBlockListIndex, int iBlockOffset );
static BYTE GetFlagInBitmap( int iBlockListIndex, int iOffset );
void *krealloc (void *blk, size_t size);

#define NEW AllocateMemory
#define DEL FreeMemory
#endif /*__DYNAMICMEMORY_H__*/
