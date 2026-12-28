/**
 *  file    Synchronization.c
 *  date    2009/03/13
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui 
 *  brief   동기화를 처리하는 함수에 관련된 파일
 */
/**
 *  파일 : Synchronization.c
 *
 *  전체 기능 : 여러 태스크와 코어가 같은 자료를 동시에 고치지 못하게 막는 잠금 (뮤텍스, 스핀락)
 *      - 뮤텍스(Lock)          : 잠겨 있으면 다른 태스크에 CPU를 넘기며 기다린다. 오래 걸리는 일(파일, 창)에 쓴다
 *                                인터럽트 핸들러에서는 쓰면 안 된다
 *      - 스핀락(LockForSpinLock) : 인터럽트를 끄고 풀릴 때까지 제자리에서 돈다. 아주 짧은 구간과 스케줄러, 인터럽트에서 쓴다
 *    둘 다 잠근 쪽(태스크 또는 코어)이 다시 잠그면 횟수만 늘고, 같은 횟수만큼 풀어야 실제로 풀린다
 *    너무 오래 기다리면 누가 어디서(RIP) 잠갔는지 디버그 로그에 남긴다
 *
 *  이 파일을 쓰는 곳 : Window.c, WIN32/WoW64Com.c, NETPROTOCOL/tcp.c, WIN32/WoW64Api.c, DriverKernel.c, Task.c, DriverNdis.c, WIN32/PELoader.c, USB/usb.c, AUDIO/hda.c 외 44곳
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
 *
 *  입력   : 없음
 *  반환   : BOOL - 끄기 전에 인터럽트가 켜져 있었으면 TRUE (나중에 되돌릴 때 쓴다)
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : SetInterruptFlag()
 */
BOOL LockForSystemData( void )
{
    return SetInterruptFlag( FALSE );
}

/**
 *  시스템 전역에서 사용하는 데이터를 위한 잠금 해제 함수
 *
 *  입력   : bInterruptFlag (BOOL) - LockForSystemData()가 돌려준 값
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : SetInterruptFlag()
 */
void UnlockForSystemData( BOOL bInterruptFlag )
{
    SetInterruptFlag( bInterruptFlag );
}
#endif

/**
 *  현재 태스크가 쥐고 있는 뮤텍스의 수를 바꿈. EndTaskSafely()가 이 수를 보고 종료할 때를 정함
 *
 *  기능   : 태스크가 뮤텍스를 쥔 채로 끝나면 그 뮤텍스는 영원히 잠긴다. 이 수가 0일 때만 태스크를 끝내려고 센다
 *  입력   : iAdd (int) - 늘리면 1, 줄이면 -1
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → VFS_TryLock() → CountHeldLock()
 *           또는 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → Lock() → CountHeldLock()
 *  호출하는 곳 : Lock(), Unlock(), VFS_TryLock()
 *  호출하는 함수 : GetRunningTask(), GetAPICID()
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
 *
 *  입력   : pstMutex (MUTEX*) - 잠글 뮤텍스
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitializeConsole() → InitializeMutex()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ReadFile() → w32_lock_file_io() → InitializeMutex()
 *  호출하는 곳 : AC97_InstallDevice(), hda_allocate(), InitializeConsole(), nd_add_device(), smb_init(), vfs_lock(), VFS_Initialize(), fv_init_mutex() 외 24곳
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
 *
 *  기능   : CMPXCHG로 잠금 플래그를 0에서 1로 바꾸는 데 성공하면 잠근 것이다. 실패하면 Schedule()로 다른 태스크를
 *           실행하며 다시 시도한다. 45초 넘게 기다리면 10초마다(최대 3번) 교착 상태로 의심해 로그에 남긴다
 *  입력   : pstMutex (MUTEX*) - 잠글 뮤텍스
 *  반환   : 없음
 *  주의   : 인터럽트 핸들러나 스핀락을 쥔 상태에서 부르면 안 된다
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → Lock()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_EmptyClipboard() → Lock()
 *  호출하는 곳 : AC97_PlayPCM(), HDA_SetVolume(), HDA_SetMute(), hda_activate(), HDA_InstallDevice(), HDA_Stop(), HDA_WatchdogTick(), HDA_PlayPCM() 외 174곳
 *  호출하는 함수 : SetInterruptFlag(), GetAPICID(), CMPXCHG, GetRunningTask(), GetTickCount(), DebugLog_ReportDeadlock(), Schedule(), CountHeldLock()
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
 *
 *  기능   : 잠근 태스크가 아니면 아무것도 하지 않는다. 플래그를 가장 나중에 내려야 다른 코어가 반쯤 지운 값을 보지 않는다
 *  입력   : pstMutex (MUTEX*) - 잠글 뮤텍스
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → Unlock()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ReadFile() → Unlock()
 *  호출하는 곳 : AC97_PlayPCM(), HDA_SetVolume(), HDA_SetMute(), hda_activate(), HDA_InstallDevice(), HDA_Stop(), HDA_WatchdogTick(), HDA_PlayPCM() 외 211곳
 *  호출하는 함수 : SetInterruptFlag(), GetRunningTask(), GetAPICID(), CountHeldLock()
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
 *
 *  입력   : pstSpinLock (SPINLOCK*) - 잠글 스핀락
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitializeScheduler() → InitializeSpinLock()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetTapRegister() → InitializeSpinLock()
 *  호출하는 곳 : DriverKernel_Initialize(), nd_add_device(), nd_pool_create(), DriverNtos_Initialize(), InitializeDynamicMemory(), BlockDev_ScanAll(), InitializeHighMemory(), InitializeKeyboard() 외 10곳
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
 *
 *  기능   : 잠그는 동안 이 코어의 인터럽트가 꺼진다. 원래 상태는 스핀락에 저장했다가 풀 때 되돌린다
 *           2초쯤 기다려도 풀리지 않으면 교착 상태로 보고 한 번 로그에 남긴 뒤 계속 기다린다
 *  입력   : pstSpinLock (SPINLOCK*) - 잠글 스핀락
 *  반환   : 없음
 *  주의   : 쥔 채로 Sleep()이나 Lock()처럼 태스크를 바꾸는 함수를 부르면 안 된다
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → IdleTask() → LockForSpinLock()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → GetRunningTask() → LockForSpinLock()
 *  호출하는 곳 : dk_run_dpcs(), dk_KeInsertQueueDpc(), dk_KeRemoveQueueDpc(), dk_run_interrupt(), dk_lock_interrupts(), dk_IoConnectInterrupt(), dk_IoDisconnectInterrupt(), dk_PsCreateSystemThread() 외 77곳
 *  호출하는 함수 : SetInterruptFlag(), CMPXCHG, GetAPICID(), ReadTSC, GetTickCount(), Pause, GetRunningTask(), DebugLog_ReportDeadlock()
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
                    // [비트] 하위 16비트가 0일 때, 즉 65,536번에 한 번만 시간을 확인한다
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
 *
 *  기능   : 잠근 코어가 아니면 아무것도 하지 않는다
 *  입력   : pstSpinLock (SPINLOCK*) - 잠글 스핀락
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → IdleTask() → UnlockForSpinLock()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → GetRunningTask() → UnlockForSpinLock()
 *  호출하는 곳 : dk_run_dpcs(), dk_KeInsertQueueDpc(), dk_KeRemoveQueueDpc(), dk_run_interrupt(), dk_unlock_interrupts(), dk_IoConnectInterrupt(), dk_IoDisconnectInterrupt(), dk_PsCreateSystemThread() 외 84곳
 *  호출하는 함수 : SetInterruptFlag(), GetAPICID()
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
