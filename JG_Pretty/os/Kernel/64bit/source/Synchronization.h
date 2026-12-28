/**
 *  file    Synchronization.h
 *  date    2009/03/13
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui 
 *  brief   동기화를 처리하는 함수에 관련된 파일
 */
/**
 *  파일 : Synchronization.h
 *
 *  전체 기능 : 뮤텍스와 스핀락의 구조체와 함수 선언
 *    qwOwnerRIP, qwAcquireTick은 누가 언제 잠갔는지 남겨 교착 상태를 찾을 때 쓴다
 */

#ifndef __SYNCHRONIZATION_H__
#define __SYNCHRONIZATION_H__

#include "Types.h"

////////////////////////////////////////////////////////////////////////////////
//
// 구조체
//
////////////////////////////////////////////////////////////////////////////////
// 1바이트로 정렬
#pragma pack( push, 1 )

// 뮤텍스 자료구조
typedef struct kMutexStruct
{
    // 태스크 ID와 잠금을 수행한 횟수
    volatile QWORD qwTaskID;
    volatile DWORD dwLockCount;

    // 잠금 플래그
    volatile BOOL bLockFlag;
    
    // 자료구조의 크기를 8바이트 단위로 맞추려고 추가한 필드
    BYTE vbPadding[ 3 ];

    // 데드락 추적용 소유자 호출 주소(RIP) 및 획득 틱
    volatile QWORD qwOwnerRIP;
    volatile QWORD qwAcquireTick;
} MUTEX;

// 스핀락 자료구조 (최대 2048 코어 지원을 위해 WORD wAPICID 사용)
typedef struct kSpinLockStruct
{
    // 잠금을 수행한 횟수와 논리 코어 ID (0xFFFF = 미잠금)
    volatile DWORD dwLockCount;
    volatile WORD bAPICID;

    // 잠금 플래그
    volatile BOOL bLockFlag;
    
    // 인터럽트 플래그
    volatile BOOL bInterruptFlag;

    // 데드락 추적용 소유자 호출 주소(RIP) 및 획득 틱
    volatile QWORD qwOwnerRIP;
    volatile QWORD qwAcquireTick;
} SPINLOCK;

#pragma pack( pop )

////////////////////////////////////////////////////////////////////////////////
//
// 함수
//
////////////////////////////////////////////////////////////////////////////////
#if 0
BOOL LockForSystemData( void );
void UnlockForSystemData( BOOL bInterruptFlag );
#endif

void InitializeSpinLock( SPINLOCK* pstSpinLock );
void LockForSpinLock( SPINLOCK* pstSpinLock );
void UnlockForSpinLock( SPINLOCK* pstSpinLock );

void InitializeMutex( MUTEX* pstMutex );
void CountHeldLock( int iAdd );
void Lock( MUTEX* pstMutex );
void Unlock( MUTEX* pstMutex );

#define MUTEX_CREATE(name) MUTEX name = { .bLockFlag = 0, .dwLockCount = 0, .qwTaskID = 0xFFFFFFFFFFFFFFFFULL, .qwOwnerRIP = 0, .qwAcquireTick = 0 }

#endif /*__SYNCHRONIZATION_H__*/
