/**
 *  file    Synchronization.c
 *  date    2009/03/13
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui 
 *  brief   동기화를 처리하는 함수에 관련된 파일
 */

#include "Synchronization.h"
#include "Utility.h"
#include "Task.h"
#include "AssemblyUtility.h"
#include "MultiProcessor.h"
#include "DebugLog.h"

// 스핀락 도입 이전에 사용하던 함수들
#if 0
/**
 *  시스템 전역에서 사용하는 데이터를 위한 잠금 함수
 */
BOOL LockForSystemData( void )
{
    return SetInterruptFlag( FALSE );
}

/**
 *  시스템 전역에서 사용하는 데이터를 위한 잠금 해제 함수
 */
void UnlockForSystemData( BOOL bInterruptFlag )
{
    SetInterruptFlag( bInterruptFlag );
}
#endif

/**
 *  현재 태스크가 쥐고 있는 뮤텍스의 수를 바꿈. EndTaskSafely()가 이 수를 보고 종료할 때를 정함
 */
void CountHeldLock( int iAdd )
{
    TCB* pstTask = GetRunningTask( GetAPICID() );

    // 스케줄러가 시작되기 전에는 태스크가 없음
    if( ( pstTask != NULL ) && ( ( iAdd > 0 ) || ( pstTask->dwHeldLocks > 0 ) ) )
    {
        pstTask->dwHeldLocks += iAdd;
    }
}

/**
 *  뮤텍스를 초기화 
 */
void InitializeMutex( MUTEX* pstMutex )
{
    // 잠김 플래그와 횟수, 그리고 태스크 ID를 초기화
    pstMutex->bLockFlag = FALSE;
    pstMutex->dwLockCount = 0;
    pstMutex->qwTaskID = TASK_INVALIDID;
    pstMutex->qwOwnerRIP = 0;
    pstMutex->qwAcquireTick = 0;
}


/**
 *  태스크 사이에서 사용하는 데이터를 위한 잠금 함수
 */
void Lock( MUTEX* pstMutex )
{
    WORD bCurrentAPICID;
    BOOL bInterruptFlag;
    QWORD qwCallerRIP = ( QWORD ) __builtin_return_address( 0 );

    // 인터럽트를 비활성화
    bInterruptFlag = SetInterruptFlag( FALSE );

    // 현재 코어의 로컬 APIC ID를 확인
    bCurrentAPICID = GetAPICID();
    
    // 이미 잠겨 있다면 내가 잠갔는지 확인하고 잠근 횟수를 증가시킨 뒤 종료
    if( CMPXCHG(&( pstMutex->bLockFlag ), 0, 1 ) == FALSE )
    {
        // 자신이 잠갔다면 횟수만 증가시킴
        if( pstMutex->qwTaskID == GetRunningTask( bCurrentAPICID )->stLink.qwID ) 
        {
            // 인터럽트를 복원
            SetInterruptFlag( bInterruptFlag );
            pstMutex->dwLockCount++;
            return ;
        }
        
        // 자신이 아닌 경우는 잠긴 것이 해제될 때까지 대기
        {
            QWORD qwWaitStart = GetTickCount();
            QWORD qwNextReportTick = qwWaitStart + 45000;   // a slow USB stick may keep the file system busy for half a minute
            int iReportCount = 0;
            while( CMPXCHG( &( pstMutex->bLockFlag ), 0, 1 ) == FALSE )
            {
                QWORD qwNow = GetTickCount();
                if( iReportCount < 3 && qwNow >= qwNextReportTick )
                {
                    iReportCount++;
                    qwNextReportTick = qwNow + 10000;
                    QWORD qwOwnerRIP = pstMutex->qwOwnerRIP;
                    QWORD qwOwnerTask = pstMutex->qwTaskID;
                    QWORD qwWaiterTask = GetRunningTask( GetAPICID() )->stLink.qwID;
                    DebugLog_ReportDeadlock( "MUTEX_STALL", ( QWORD ) pstMutex,
                                             qwCallerRIP, qwOwnerRIP,
                                             GetAPICID(), INVALID_CORE_INDEX,
                                             qwWaiterTask, qwOwnerTask,
                                             qwNow - qwWaitStart );
                }
                Schedule();
            }
        }
    }
       
    // 잠김 설정, 잠김 플래그는 위의 CMPXCHG() 함수에서 처리함
    // Schedule() 대기 중 코어가 바뀔 수 있으므로 APIC ID를 다시 조회
    pstMutex->dwLockCount = 1;
    pstMutex->qwTaskID = GetRunningTask( GetAPICID() )->stLink.qwID;
    pstMutex->qwOwnerRIP = qwCallerRIP;
    pstMutex->qwAcquireTick = GetTickCount();
    CountHeldLock( 1 );
    // 인터럽트를 복원
    SetInterruptFlag( bInterruptFlag );
}

/**
 *  태스크 사이에서 사용하는 데이터를 위한 잠금 해제 함수
 */
void Unlock( MUTEX* pstMutex )
{
    BOOL bInterruptFlag;

    // 인터럽트를 비활성화
    bInterruptFlag = SetInterruptFlag( FALSE );
    
    // 뮤텍스를 잠근 태스크가 아니면 실패
    if( ( pstMutex->bLockFlag == FALSE ) ||
        ( pstMutex->qwTaskID != GetRunningTask( GetAPICID() )->stLink.qwID ) )
    {
        // 인터럽트를 복원
        SetInterruptFlag( bInterruptFlag );
        return ;
    }
    
    // 뮤텍스를 중복으로 잠갔으면 잠긴 횟수만 감소
    if( pstMutex->dwLockCount > 1 )
    {
        pstMutex->dwLockCount--;
    }
    else
    {
        // 해제된 것으로 설정, 잠김 플래그를 가장 나중에 해제해야 함
        pstMutex->qwOwnerRIP = 0;
        pstMutex->qwAcquireTick = 0;
        pstMutex->qwTaskID = TASK_INVALIDID;
        pstMutex->dwLockCount = 0;
        pstMutex->bLockFlag = FALSE;
        CountHeldLock( -1 );
    }
    // 인터럽트를 복원
    SetInterruptFlag( bInterruptFlag );
}

/**
 *  스핀락을 초기화
 */
void InitializeSpinLock( SPINLOCK* pstSpinLock )
{
    // 잠김 플래그와 횟수, APIC ID, 인터럽트 플래그를 초기화
    pstSpinLock->bLockFlag = FALSE;
    pstSpinLock->dwLockCount = 0;
    pstSpinLock->bAPICID = INVALID_CORE_INDEX;
    pstSpinLock->bInterruptFlag = FALSE;
    pstSpinLock->qwOwnerRIP = 0;
    pstSpinLock->qwAcquireTick = 0;
}

/**
 *  시스템 전역에서 사용하는 데이터를 위한 잠금 함수
 */
void LockForSpinLock( SPINLOCK* pstSpinLock )
{
    BOOL bInterruptFlag;
    QWORD qwCallerRIP = ( QWORD ) __builtin_return_address( 0 );
    
    // 인터럽트를 먼저 비활성화
    bInterruptFlag = SetInterruptFlag( FALSE );

    // 이미 잠겨 있다면 내가 잠갔는지 확인하고 그렇다면 잠근 횟수를 증가시킨 뒤 종료
    if( CMPXCHG(&( pstSpinLock->bLockFlag ), 0, 1 ) == FALSE )
    {
        // 자신이 잠갔다면 횟수만 증가시킴
        if( pstSpinLock->bAPICID == GetAPICID() )
        {
            pstSpinLock->dwLockCount++;
            return ;
        }
        
        // 자신이 아닌 경우는 잠긴 것이 해제될 때까지 대기 (장시간 교착 시 데드락 보고)
        {
            QWORD qwSpins = 0;
            QWORD qwStartTSC = ReadTSC();
            QWORD qwStartTick = GetTickCount();
            BOOL bReported = FALSE;
            while( CMPXCHG( &( pstSpinLock->bLockFlag ), 0, 1 ) == FALSE )
            {
                // CMPXCHG() 함수를 계속 호출하여 메모리 버스가 Lock 되는 것을 방지
                while( pstSpinLock->bLockFlag == TRUE )
                {
                    Pause();
                    qwSpins++;
                    if( !bReported && ( qwSpins & 0xFFFFULL ) == 0 )
                    {
                        QWORD qwDeltaTick = GetTickCount() - qwStartTick;
                        QWORD qwDeltaTSC = ReadTSC() - qwStartTSC;
                        if( qwDeltaTick >= 2000ULL || qwSpins >= 40000000ULL || qwDeltaTSC >= 3500000000ULL )
                        {
                            bReported = TRUE;
                            WORD bWaiterCore = GetAPICID();
                            WORD bOwnerCore = pstSpinLock->bAPICID;
                            QWORD qwOwnerRIP = pstSpinLock->qwOwnerRIP;
                            TCB* pstCur = GetRunningTask( bWaiterCore );
                            QWORD qwWaiterTask = pstCur ? pstCur->stLink.qwID : TASK_INVALIDID;
                            DebugLog_ReportDeadlock( "SPINLOCK_DEADLOCK", ( QWORD ) pstSpinLock,
                                                     qwCallerRIP, qwOwnerRIP,
                                                     bWaiterCore, bOwnerCore,
                                                     qwWaiterTask, TASK_INVALIDID,
                                                     qwDeltaTick ? qwDeltaTick : 2000ULL );
                        }
                    }
                }
            }
        }
    }
    
    // 잠김 설정, 잠김 플래그는 위의 CMPXCHG() 함수에서 처리함
    pstSpinLock->dwLockCount = 1;
    pstSpinLock->bAPICID = GetAPICID();
    pstSpinLock->qwOwnerRIP = qwCallerRIP;
    pstSpinLock->qwAcquireTick = GetTickCount();

    // 인터럽트 플래그를 저장하여 Unlock 수행 시 복원
    pstSpinLock->bInterruptFlag = bInterruptFlag;
}

/**
 *  시스템 전역에서 사용하는 데이터를 위한 잠금 해제 함수
 */
void UnlockForSpinLock( SPINLOCK* pstSpinLock )
{
    BOOL bInterruptFlag;
    
    // 인터럽트를 먼저 비활성화
    bInterruptFlag = SetInterruptFlag( FALSE );

    // 스핀락을 잠근 태스크가 아니면 실패
    if( ( pstSpinLock->bLockFlag == FALSE ) ||
        ( pstSpinLock->bAPICID != GetAPICID() ) )
    {
        SetInterruptFlag( bInterruptFlag );
        return ;
    }
    
    // 스핀락을 중복으로 잠갔으면 잠긴 횟수만 감소
    if( pstSpinLock->dwLockCount > 1 )
    {
        pstSpinLock->dwLockCount--;
        return ;
    }
    
    // 스핀락을 해제된 것으로 설정하고 인터럽트 플래그를 복원
    // 인터럽트 플래그는 미리 저장해두었다가 사용
    bInterruptFlag = pstSpinLock->bInterruptFlag;
    pstSpinLock->qwOwnerRIP = 0;
    pstSpinLock->qwAcquireTick = 0;
    pstSpinLock->bAPICID = INVALID_CORE_INDEX;
    pstSpinLock->dwLockCount = 0;
    pstSpinLock->bInterruptFlag = FALSE;
    pstSpinLock->bLockFlag = FALSE;  
    
    SetInterruptFlag( bInterruptFlag );
}
