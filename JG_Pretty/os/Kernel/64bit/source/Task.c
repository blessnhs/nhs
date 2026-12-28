/**
 *  file    Task.c
 *  date    2009/02/19
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   태스크를 처리하는 함수에 관련된 파일
 */
/**
 *  파일 : Task.c
 *
 *  전체 기능 : 태스크(프로세스, 스레드)와 스케줄러
 *    구조
 *      - TCB(태스크 정보) 4096개가 0xD00000에 있고, 태스크 ID의 아래 32비트가 그 번호다
 *      - 코어마다 스케줄러가 하나씩 있다: 우선순위 5단계의 준비 리스트, 끝난 태스크의 대기 리스트, 스핀락
 *      - 우선순위가 높은 리스트부터 보되, 한 바퀴를 돌 때마다 낮은 우선순위에도 차례를 준다
 *    전환하는 때
 *      - Schedule()            : 태스크가 스스로 양보할 때 (Sleep, Lock 대기, 태스크 종료)
 *      - ScheduleInInterrupt() : 타이머 인터럽트에서 5ms를 다 썼을 때. IST에 저장된 레지스터를 바꿔치기한다
 *      - 새 태스크나 전환된 태스크는 부하 분산이 켜져 있으면 태스크가 가장 적은 코어로 간다
 *    FPU는 쓰는 태스크만 저장하고 되돌린다(TS 비트와 예외 7을 이용)
 *
 *  이 파일을 쓰는 곳 : WIN32/Win32API.c, ConsoleShell.c, InterruptHandler.c, Main.c, SystemCall.c, WIN32/PELoader.c, DriverKernel.c, GUITask.c, Synchronization.c, NETWORK/rtl8169.c 외 27곳
 */

#include "Task.h"
#include "Utility.h"
#include "Descriptor.h"
#include "MultiProcessor.h"
#include "DynamicMemory.h"
#include "AssemblyUtility.h"
#include "DebugLog.h"

// 스케줄러 관련 자료구조
static SCHEDULER gs_vstScheduler[ MAXPROCESSORCOUNT ];
static TCBPOOLMANAGER gs_stTCBPoolManager;

//==============================================================================
//  태스크 풀과 태스크 관련
//==============================================================================
/**
 *  태스크 풀 초기화
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitializeScheduler() → InitializeTCBPool()
 *  호출하는 곳 : InitializeScheduler()
 *  호출하는 함수 : memset(), InitializeSpinLock()
 */
static void InitializeTCBPool( void )
{
    int i;
    
    memset( &( gs_stTCBPoolManager ), 0, sizeof( gs_stTCBPoolManager ) );
    
    // 태스크 풀의 어드레스를 지정하고 초기화
    gs_stTCBPoolManager.pstStartAddress = ( TCB* ) TASK_TCBPOOLADDRESS;
    memset( TASK_TCBPOOLADDRESS, 0, sizeof( TCB ) * TASK_MAXCOUNT );

    // TCB에 ID 할당
    for( i = 0 ; i < TASK_MAXCOUNT ; i++ )
    {
        gs_stTCBPoolManager.pstStartAddress[ i ].stLink.qwID = i;
    }
    
    // TCB의 최대 개수와 할당된 횟수를 초기화
    gs_stTCBPoolManager.iMaxCount = TASK_MAXCOUNT;
    gs_stTCBPoolManager.iAllocatedCount = 1;
    
    // 스핀락 초기화
    InitializeSpinLock( &gs_stTCBPoolManager.stSpinLock );
}

/**
 *  TCB를 할당 받음
 *
 *  입력   : 없음
 *  반환   : TCB* - 빈 TCB, 4096개를 모두 쓰고 있으면 NULL
 *  콜스택 : 부트로더 → START → Main() → InitializeScheduler() → AllocateTCB()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateThread() → CreateTaskWithStack() → AllocateTCB()
 *  호출하는 곳 : CreateTaskWithStack(), InitializeScheduler()
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock()
 */
static TCB* AllocateTCB( void )
{
    TCB* pstEmptyTCB;
    int i;
    
    // 동기화 처리
    LockForSpinLock( &gs_stTCBPoolManager.stSpinLock );
    
    if( gs_stTCBPoolManager.iUseCount == gs_stTCBPoolManager.iMaxCount )
    {
        // 동기화 처리
        UnlockForSpinLock( &gs_stTCBPoolManager.stSpinLock );
        return NULL;
    }

    for( i = 0 ; i < gs_stTCBPoolManager.iMaxCount ; i++ )
    {
        // ID의 상위 32비트가 0이면 할당되지 않은 TCB
        // [비트] ID의 위 32비트가 0이면 비어 있는 TCB다
        if( ( gs_stTCBPoolManager.pstStartAddress[ i ].stLink.qwID >> 32 ) == 0 )
        {
            pstEmptyTCB = &( gs_stTCBPoolManager.pstStartAddress[ i ] );
            break;
        }
    }

    // 상위 32비트를 0이 아닌 값으로 설정해서 할당된 TCB로 설정
    // [비트] 위 32비트에 할당 횟수를, 아래 32비트에 TCB 번호를 넣는다. 같은 TCB를 다시 써도 ID가 달라진다
    pstEmptyTCB->stLink.qwID = ( ( QWORD ) gs_stTCBPoolManager.iAllocatedCount << 32 ) | i;
    gs_stTCBPoolManager.iUseCount++;
    gs_stTCBPoolManager.iAllocatedCount++;
    if( gs_stTCBPoolManager.iAllocatedCount == 0 )
    {
        gs_stTCBPoolManager.iAllocatedCount = 1;
    }

    // 동기화 처리
    UnlockForSpinLock( &gs_stTCBPoolManager.stSpinLock );

    return pstEmptyTCB;
}

/**
 *  TCB를 해제함
 *
 *  입력   : qwID (QWORD) - 해제할 태스크 ID
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → IdleTask() → FreeMemoryTCB()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateThread() → CreateTaskWithStack() → FreeMemoryTCB()
 *  호출하는 곳 : CreateTaskWithStack(), IdleTask()
 *  호출하는 함수 : memset(), LockForSpinLock(), UnlockForSpinLock()
 */
static void FreeMemoryTCB( QWORD qwID )
{
    int i;
    
    // 태스크 ID의 하위 32비트가 인덱스 역할을 함
    i = GETTCBOFFSET( qwID );
    
    // TCB를 초기화하고 ID 설정
    memset( &( gs_stTCBPoolManager.pstStartAddress[ i ].stContext ), 0, sizeof( CONTEXT ) );

    // 동기화 처리
    LockForSpinLock( &gs_stTCBPoolManager.stSpinLock );
    
    gs_stTCBPoolManager.pstStartAddress[ i ].stLink.qwID = i;
    
    gs_stTCBPoolManager.iUseCount--;

    // 동기화 처리
    UnlockForSpinLock( &gs_stTCBPoolManager.stSpinLock );
}

/**
 *  태스크를 생성
 *
 *  기능   : 태스크 ID에 따라서 스택 풀에서 스택 자동 할당
 *                프로세스 및 스레드 모두 생성 가능
 *                bAffinity에 태스크를 수행하고 싶은 코어의 ID를 설정 가능
 *           스택은 128KB다. 만들자마자 준비 리스트에 들어가므로 곧바로 다른 코어에서 실행될 수 있다
 *  입력   : qwFlags (QWORD) - 태스크의 종류와 우선순위 (TASK_FLAGS_... 를 OR로 합친 값)
 *           pvMemoryAddress (void*) - 프로세스의 메모리 시작 주소. 스레드면 무시하고 부모의 값을 쓴다
 *           qwMemorySize (QWORD) - 프로세스 메모리의 크기
 *           qwEntryPointAddress (QWORD) - 처음 실행할 함수의 주소
 *           bAffinity (WORD) - 실행할 코어 번호. TASK_LOADBALANCINGID(0xFFFF)면 아무 코어나
 *  반환   : TCB* - 만든 태스크의 TCB, 실패하면 NULL
 *  콜스택 : 부트로더 → START → Main() → CreateTask()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_LaunchFile() → CreateTask()
 *  호출하는 곳 : Ftp(), MatrixProcess(), ShowMatrix(), TestSystemCall(), dk_PsCreateSystemThread(), dk_JgNetRegisterAdapter(), DriverManager_Boot(), DriverNtos_Start() 외 23곳
 *  호출하는 함수 : CreateTaskWithStack()
 */
TCB* CreateTask( QWORD qwFlags, void* pvMemoryAddress, QWORD qwMemorySize, 
                  QWORD qwEntryPointAddress, WORD bAffinity )
{
    return CreateTaskWithStack( qwFlags, pvMemoryAddress, qwMemorySize,
            qwEntryPointAddress, bAffinity, TASK_STACKSIZE );
}

/**
 *  스택 크기를 정해서 태스크를 생성 (큰 Win32 서버 프로그램용)
 *
 *  기능   : 1. TCB와 스택을 할당한다
 *           2. 스레드면 부모 프로세스의 자식 리스트에 잇고 부모의 메모리 정보를 물려받는다
 *           3. 레지스터의 첫 값을 넣고(SetUpTask) 스케줄러에 넣는다
 *  입력   : qwFlags (QWORD) - 태스크의 종류와 우선순위 (TASK_FLAGS_... 를 OR로 합친 값)
 *           pvMemoryAddress (void*) - 프로세스의 메모리 시작 주소. 스레드면 무시하고 부모의 값을 쓴다
 *           qwMemorySize (QWORD) - 프로세스 메모리의 크기
 *           qwEntryPointAddress (QWORD) - 처음 실행할 함수의 주소
 *           bAffinity (WORD) - 실행할 코어 번호. TASK_LOADBALANCINGID(0xFFFF)면 아무 코어나
 *           qwStackSize (QWORD) - 스택의 바이트 수
 *  반환   : TCB* - 만든 태스크의 TCB, 실패하면 NULL
 *  콜스택 : 부트로더 → START → Main() → CreateTask() → CreateTaskWithStack()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateThread() → CreateTaskWithStack()
 *  호출하는 곳 : CreateTask(), Win32_ExecutePEWithError(), w32_CreateThread()
 *  호출하는 함수 : GetAPICID(), AllocateTCB(), AllocateMemory(), FreeMemoryTCB(), SetInterruptFlag(), GetProcessByThread(), GetRunningTask(), FreeMemory(), FindSchedulerOfTaskAndLock(), AddListToTail() 외 4개
 */
TCB* CreateTaskWithStack( QWORD qwFlags, void* pvMemoryAddress, QWORD qwMemorySize,
                  QWORD qwEntryPointAddress, WORD bAffinity, QWORD qwStackSize )
{
    TCB* pstTask, * pstProcess;
    void* pvStackAddress;
    WORD bCurrentAPICID;
    
    // 현재 코어의 로컬 APIC ID를 확인
    bCurrentAPICID = GetAPICID();
    
    // 태스크 자료구조 할당
    pstTask = AllocateTCB();
    if( pstTask == NULL )
    {
        return NULL;
    }
    
    // 동적 메모리 영역에서 스택 할당
    pvStackAddress = AllocateMemory( qwStackSize );
    if( pvStackAddress == NULL )
    {
        FreeMemoryTCB( pstTask->stLink.qwID );
        return NULL;
    }

    // 현재 실행 중인 태스크가 속한 프로세스 정보를 안전하게 조회
    {
        BOOL bPrevInt = SetInterruptFlag( FALSE );
        bCurrentAPICID = GetAPICID();
        pstProcess = GetProcessByThread( GetRunningTask( bCurrentAPICID ) );
        SetInterruptFlag( bPrevInt );
    }
    // 만약 프로세스가 없다면 아무런 작업도 하지 않음
    if( pstProcess == NULL )
    {
        FreeMemoryTCB( pstTask->stLink.qwID );
        FreeMemory( pvStackAddress );
        return NULL;
    }

    // 스레드의 ID를 태스크 ID와 동일하게 설정
    pstTask->stThreadLink.qwID = pstTask->stLink.qwID;

    // 스레드를 생성하는 경우라면 부모 프로세스가 속한 스케줄러 스핀락(IdleTask와 동일 락)으로
    // stChildThreadList를 보호하며 연결한다 (멀티코어 리스트 손상 방지)
    // [비트] 스레드 플래그가 켜져 있으면 지금 프로세스의 자식 스레드로 만든다
    if( qwFlags & TASK_FLAGS_THREAD )
    {
        WORD bProcessAPICID = 0;
        if( FindSchedulerOfTaskAndLock( pstProcess->stLink.qwID, &bProcessAPICID ) == FALSE )
        {
            FreeMemoryTCB( pstTask->stLink.qwID );
            FreeMemory( pvStackAddress );
            return NULL;
        }
        pstTask->qwParentProcessID = pstProcess->stLink.qwID;
        pstTask->pvMemoryAddress = pstProcess->pvMemoryAddress;
        pstTask->qwMemorySize = pstProcess->qwMemorySize;
        AddListToTail( &( pstProcess->stChildThreadList ), &( pstTask->stThreadLink ) );
        UnlockForSpinLock( &( gs_vstScheduler[ bProcessAPICID ].stSpinLock ) );
    }
    // 프로세스는 파라미터로 넘어온 값을 그대로 설정
    else
    {
        pstTask->qwParentProcessID = pstProcess->stLink.qwID;
        pstTask->pvMemoryAddress = pvMemoryAddress;
        pstTask->qwMemorySize = qwMemorySize;
    }
    
    
    // TCB를 설정한 후 준비 리스트에 삽입하여 스케줄링될 수 있도록 함
    SetUpTask( pstTask, qwFlags, qwEntryPointAddress, pvStackAddress, 
            qwStackSize );

    // 자식 스레드 리스트를 초기화
    InitializeList( &( pstTask->stChildThreadList ) );
    
    // FPU 사용 여부를 사용하지 않은 것으로 초기화
    pstTask->bFPUUsed = FALSE;
    
    // 현재 코어의 로컬 APIC ID를 태스크에 설정
    pstTask->bAPICID = bCurrentAPICID;
    
    // 프로세서 친화도(Affinity)를 설정
    pstTask->bAffinity = bAffinity;

    // 부하 분산을 고려하여 스케줄러에 태스크를 추가 
    AddTaskToSchedulerWithLoadBalancing( pstTask );
    return pstTask;
}

/**
 *  파라미터를 이용해서 TCB를 설정
 *
 *  기능   : 스택 맨 위에 ExitTask()의 주소를 넣어 두어, 태스크의 함수가 그냥 끝나도 태스크가 정리되게 한다
 *  입력   : qwFlags (QWORD) - 태스크의 종류와 우선순위 (TASK_FLAGS_... 를 OR로 합친 값)
 *           qwEntryPointAddress (QWORD) - 처음 실행할 함수의 주소
 *           pvStackAddress (void*) - 스택의 시작 주소
 *           qwStackSize (QWORD) - 스택의 바이트 수
 *  출력   : pstTCB (TCB*) - 값을 채울 TCB
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → CreateTask() → CreateTaskWithStack() → SetUpTask()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateThread() → CreateTaskWithStack() → SetUpTask()
 *  호출하는 곳 : CreateTaskWithStack()
 *  호출하는 함수 : memset(), ExitTask()(주소를 넘김)
 */
static void SetUpTask( TCB* pstTCB, QWORD qwFlags, QWORD qwEntryPointAddress,
                 void* pvStackAddress, QWORD qwStackSize )
{
    // 콘텍스트 초기화
    memset( pstTCB->stContext.vqRegister, 0, sizeof( pstTCB->stContext.vqRegister ) );
    pstTCB->qwGSBase = 0;
    pstTCB->qwFSBase = 0;
    pstTCB->qwWakeTick = 0;
    pstTCB->dwHeldLocks = 0;
    pstTCB->dwEndWanted = 0;
    
    // 스택에 관련된 RSP, RBP 레지스터 설정
    pstTCB->stContext.vqRegister[ TASK_RSPOFFSET ] = ( QWORD ) pvStackAddress + 
            qwStackSize - 8;
    pstTCB->stContext.vqRegister[ TASK_RBPOFFSET ] = ( QWORD ) pvStackAddress + 
            qwStackSize - 8;
    
    // Return Address 영역에 ExitTask() 함수의 어드레스를 삽입하여 태스크의 엔트리
    // 포인트 함수를 빠져나감과 동시에 ExitTask() 함수로 이동하도록 함
    *( QWORD * ) ( ( QWORD ) pvStackAddress + qwStackSize - 8 ) = ( QWORD ) ExitTask;

    // 세그먼트 셀렉터 설정
    // 커널 태스크인 경우는 커널 레벨 세그먼트 디스크립터를 설정
    // [비트] 유저 레벨 플래그가 없으면 커널 권한의 세그먼트를 쓴다
    if( ( qwFlags & TASK_FLAGS_USERLEVEL ) == 0 )
    {
        // [비트] 셀렉터의 아래 2비트가 권한(RPL)이다. 커널은 0
        pstTCB->stContext.vqRegister[ TASK_CSOFFSET ] = GDT_KERNELCODESEGMENT | SELECTOR_RPL_0;
        pstTCB->stContext.vqRegister[ TASK_DSOFFSET ] = GDT_KERNELDATASEGMENT | SELECTOR_RPL_0;
        pstTCB->stContext.vqRegister[ TASK_ESOFFSET ] = GDT_KERNELDATASEGMENT | SELECTOR_RPL_0;
        pstTCB->stContext.vqRegister[ TASK_FSOFFSET ] = GDT_KERNELDATASEGMENT | SELECTOR_RPL_0;
        // [비트] GDT_KERNELDATASEGMENT, SELECTOR_RPL_0 표시를 함께 쓴다
        pstTCB->stContext.vqRegister[ TASK_GSOFFSET ] = GDT_KERNELDATASEGMENT | SELECTOR_RPL_0;
        pstTCB->stContext.vqRegister[ TASK_SSOFFSET ] = GDT_KERNELDATASEGMENT | SELECTOR_RPL_0;
    }
    // 유저 태스크인 경우는 유저 레벨 세그먼트 디스크립터를 설정
    else
    {
        // [비트] 유저 레벨은 RPL 3
        pstTCB->stContext.vqRegister[ TASK_CSOFFSET ] = GDT_USERCODESEGMENT | SELECTOR_RPL_3;
        pstTCB->stContext.vqRegister[ TASK_DSOFFSET ] = GDT_USERDATASEGMENT | SELECTOR_RPL_3;
        pstTCB->stContext.vqRegister[ TASK_ESOFFSET ] = GDT_USERDATASEGMENT | SELECTOR_RPL_3;
        pstTCB->stContext.vqRegister[ TASK_FSOFFSET ] = GDT_USERDATASEGMENT | SELECTOR_RPL_3;
        // [비트] GDT_USERDATASEGMENT, SELECTOR_RPL_3 표시를 함께 쓴다
        pstTCB->stContext.vqRegister[ TASK_GSOFFSET ] = GDT_USERDATASEGMENT | SELECTOR_RPL_3;
        pstTCB->stContext.vqRegister[ TASK_SSOFFSET ] = GDT_USERDATASEGMENT | SELECTOR_RPL_3;
    }
    
    // RIP 레지스터와 인터럽트 플래그 설정
    pstTCB->stContext.vqRegister[ TASK_RIPOFFSET ] = qwEntryPointAddress;

    // RFLAGS 레지스터의 IF 비트(비트 9)를 1로 설정하여 인터럽트 활성화하고
    // IOPL 비트(비트 12~13)를 3으로 설정하여 유저 레벨에서도 I/O 포트에 접근할 수 있도록 함
    // [비트] 0x3200 = 비트 9(IF, 인터럽트 허용) + 비트 12~13(IOPL = 3)
    pstTCB->stContext.vqRegister[ TASK_RFLAGSOFFSET ] |= 0x3200;
    
    // 스택과 플래그 저장
    pstTCB->pvStackAddress = pvStackAddress;
    pstTCB->qwStackSize = qwStackSize;
    pstTCB->qwFlags = qwFlags;
}

//==============================================================================
//  스케줄러 관련
//==============================================================================
/**
 *  스케줄러를 초기화
 *
 *  기능   : 스케줄러를 초기화하는데 필요한 TCB 풀과 init 태스크도 같이 초기화
 *           부팅한 코어는 TCB 풀과 모든 코어의 스케줄러를 초기화하고, AP는 자기 것만 채운다
 *           지금 실행 중인 흐름을 첫 태스크로 삼는다: BSP는 시스템 태스크, AP는 유휴 태스크가 된다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitializeScheduler()
 *  호출하는 곳 : Main(), MainForApplicationProcessor()
 *  호출하는 함수 : GetAPICID(), InitializeTCBPool(), InitializeList(), InitializeSpinLock(), AllocateTCB(), RegisterOnlineAPICID()
 */
void InitializeScheduler( void )
{
    int i;
    int j;
    WORD bCurrentAPICID;
    TCB* pstTask;
    
    // 현재 코어의 로컬 APIC ID 확인
    bCurrentAPICID = GetAPICID();

    // Bootstrap Processor만 태스크 풀과 스케줄러 자료구조를 모두 초기화
    if( bCurrentAPICID == 0 )
    {
        // 태스크 풀 초기화
        InitializeTCBPool();
        
        // 준비 리스트와 우선 순위별 실행 횟수를 초기화하고 대기 리스트와 스핀락을 초기화
        for( j = 0 ; j < MAXPROCESSORCOUNT ; j++ )
        {
            // 준비 리스트 초기화
            for( i = 0 ; i < TASK_MAXREADYLISTCOUNT ; i++ )
            {
                InitializeList( &( gs_vstScheduler[ j ].vstReadyList[ i ] ) );
                gs_vstScheduler[ j ].viExecuteCount[ i ] = 0;
            }    
            // 대기 리스트 초기화
            InitializeList( &( gs_vstScheduler[ j ].stWaitList ) );

            // 스핀락 초기화
            InitializeSpinLock( &( gs_vstScheduler[ j ].stSpinLock ) );
        }
    }    
    
    // TCB를 할당 받아 부팅을 수행한 태스크를 커널 최초의 프로세스로 설정
    pstTask = AllocateTCB();
    gs_vstScheduler[ bCurrentAPICID ].pstRunningTask = pstTask;
    
    // BSP의 콘솔 쉘이나 AP의 유휴 태스크(Idle Task)는 모두 현재 코어에서만 실행하도록
    // 로컬 APIC ID와 프로세서 친화도를 현재 코어의 로컬 APIC ID로 설정
    pstTask->bAPICID = bCurrentAPICID;
    pstTask->bAffinity = bCurrentAPICID;
    
    // Bootstrap Processor는 콘솔 셸을 실행
    if( bCurrentAPICID == 0 )
    {
        // [비트] 가장 높은 우선순위 + 프로세스 + 시스템
        pstTask->qwFlags = TASK_FLAGS_HIGHEST | TASK_FLAGS_PROCESS | TASK_FLAGS_SYSTEM;
    }
    // Application Processor는 특별히 긴급한 태스크가 없으므로 유휴(Idle) 태스크를 실행
    else
    {
        // [비트] 가장 낮은 우선순위 + 프로세스 + 시스템 + 유휴
        pstTask->qwFlags = TASK_FLAGS_LOWEST | TASK_FLAGS_PROCESS | TASK_FLAGS_SYSTEM | TASK_FLAGS_IDLE;
    }
    
    pstTask->qwParentProcessID = pstTask->stLink.qwID;
    pstTask->pvMemoryAddress = ( void* ) 0x100000;
    pstTask->qwMemorySize = 0x500000;
    pstTask->pvStackAddress = ( void* ) 0xB00000;
    pstTask->qwStackSize = 0x100000;
    
    // 프로세서 사용률을 계산하는데 사용하는 자료구조 초기화
    gs_vstScheduler[ bCurrentAPICID ].qwSpendProcessorTimeInIdleTask = 0;
    gs_vstScheduler[ bCurrentAPICID ].qwProcessorLoad = 0;
    gs_vstScheduler[ bCurrentAPICID ].bInHltSleep = 0;
    gs_vstScheduler[ bCurrentAPICID ].qwTotalTickWindow = 0;
    gs_vstScheduler[ bCurrentAPICID ].qwIdleTickWindow = 0;
    
    // FPU를 사용한 태스크 ID를 유효하지 않은 값으로 초기화
    gs_vstScheduler[ bCurrentAPICID ].qwLastFPUUsedTaskID = TASK_INVALIDID;

    // 스케줄러 초기화가 완료된 실제 온라인 코어로 등록 (비연속 APIC ID 안전성)
    RegisterOnlineAPICID( bCurrentAPICID );
}

/**
 *  현재 수행 중인 태스크를 설정
 *
 *  입력   : bAPICID (WORD) - 코어 번호 (0 = 부팅한 코어)
 *           pstTask (TCB*) - 태스크의 TCB
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock()
 */
void SetRunningTask( WORD bAPICID, TCB* pstTask )
{
    // 임계 영역 시작
    LockForSpinLock( &( gs_vstScheduler[ bAPICID ].stSpinLock ) );

    gs_vstScheduler[ bAPICID ].pstRunningTask = pstTask;

    // 임계 영역 끝
    UnlockForSpinLock( &( gs_vstScheduler[ bAPICID ].stSpinLock ) );
}

/**
 *  현재 수행 중인 태스크를 반환
 *
 *  입력   : bAPICID (WORD) - 코어 번호 (0 = 부팅한 코어)
 *  반환   : TCB* - 그 코어에서 실행 중인 태스크의 TCB
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → GetRunningTask()
 *           또는 부트로더 → START → Main() → CreateTask() → CreateTaskWithStack() → GetRunningTask()
 *  호출하는 곳 : CreateTaskWithStack(), WaitForTaskOffCPU(), EndTaskSafely(), dk_set_task_pcr(), dk_enter(), dk_task_id(), nt_self(), VFS_TryLock() 외 20곳
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock()
 */
TCB* GetRunningTask( WORD bAPICID )
{
    TCB* pstRunningTask;
    
    // 임계 영역 시작
    LockForSpinLock( &( gs_vstScheduler[ bAPICID ].stSpinLock ) );
    
    pstRunningTask = gs_vstScheduler[ bAPICID ].pstRunningTask;
    
    // 임계 영역 끝
    UnlockForSpinLock( &( gs_vstScheduler[ bAPICID ].stSpinLock ) );

    return pstRunningTask;
}

/**
 *  태스크 리스트에서 다음으로 실행할 태스크를 얻음
 *
 *  기능   : Sleep() 중이라 아직 깨어날 때가 아닌 태스크는 건너뛴다. 모두 자고 있으면 가장 먼저 깨어날 시각을
 *           qwNextWakeTick에 적어 두고, 그때까지는 리스트를 다시 보지 않는다
 *  입력   : bAPICID (WORD) - 코어 번호 (0 = 부팅한 코어)
 *  반환   : TCB* - 준비 리스트에서 꺼낸 태스크, 없으면 NULL
 *  주의   : 스케줄러의 스핀락을 쥔 상태에서 불러야 한다
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → ScheduleInInterrupt() → GetNextTaskToRun()
 *           또는 부트로더 → START → MainForApplicationProcessor() → IdleTask() → Schedule() → GetNextTaskToRun()
 *  호출하는 곳 : Schedule(), ScheduleInInterrupt()
 *  호출하는 함수 : GetTickCount(), GetListCount(), RemoveListFromHeader(), AddListToTail()
 */
static TCB* GetNextTaskToRun( WORD bAPICID )
{
    TCB* pstTarget = NULL;
    // [비트] 모든 비트가 1인 가장 큰 값에서 시작해 최솟값을 찾는다
    QWORD qwNextWakeTick = ~0ULL;
    int iTaskCount, i, j;

    if( gs_vstScheduler[ bAPICID ].qwNextWakeTick > GetTickCount() )
    {
        return NULL;
    }
    
    // 큐에 태스크가 있으나 모든 큐의 태스크가 1회씩 실행된 경우, 모든 큐가 프로세서를
    // 양보하여 태스크를 선택하지 못할 수 있으니 NULL일 경우 한번 더 수행
    for( j = 0 ; j < 2 ; j++ )
    {
        // 높은 우선 순위에서 낮은 우선 순위까지 리스트를 확인하여 스케줄링할 태스크를 선택
        for( i = 0 ; i < TASK_MAXREADYLISTCOUNT ; i++ )
        {
            iTaskCount = GetListCount( &( gs_vstScheduler[ bAPICID ].
                    vstReadyList[ i ] ) );
            
            // 만약 실행한 횟수보다 리스트의 태스크 수가 더 많으면 현재 우선 순위의
            // 태스크를 실행함. Sleep() 중인 태스크는 뒤로 보내고 다음 태스크를 봄
            while( gs_vstScheduler[ bAPICID ].viExecuteCount[ i ] < iTaskCount )
            {
                pstTarget = ( TCB* ) RemoveListFromHeader( 
                    &( gs_vstScheduler[ bAPICID ].vstReadyList[ i ] ) );
                gs_vstScheduler[ bAPICID ].viExecuteCount[ i ]++;
                if( ( pstTarget == NULL ) || ( pstTarget->qwWakeTick <= GetTickCount() ) )
                {
                    break;
                }
                qwNextWakeTick = MIN( qwNextWakeTick, pstTarget->qwWakeTick );
                AddListToTail( &( gs_vstScheduler[ bAPICID ].vstReadyList[ i ] ), pstTarget );
                pstTarget = NULL;
            }
            if( pstTarget != NULL )
            {
                break;
            }
            // 만약 실행한 횟수가 더 많으면 실행 횟수를 초기화하고 다음 우선 순위로 양보함
            else
            {
                gs_vstScheduler[ bAPICID ].viExecuteCount[ i ] = 0;
            }
        }
        
        // 만약 수행할 태스크를 찾았으면 종료
        if( pstTarget != NULL )
        {
            break;
        }
    }    
    // 두 번 모두 못 찾았으면 준비 리스트의 태스크를 빠짐없이 확인한 것임
    gs_vstScheduler[ bAPICID ].qwNextWakeTick = ( pstTarget == NULL ) ? qwNextWakeTick : 0;
    return pstTarget;
}

/**
 *  태스크를 스케줄러의 준비 리스트에 삽입
 *
 *  기능   : 우선순위에 맞는 준비 리스트의 맨 뒤에 넣는다. 종료 중인 태스크(TASK_FLAGS_WAIT)는 대기 리스트로 간다
 *  입력   : bAPICID (WORD) - 코어 번호 (0 = 부팅한 코어)
 *           pstTask (TCB*) - 태스크의 TCB
 *  반환   : BOOL - 넣었으면 TRUE
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → IdleTask() → Schedule() → AddTaskToReadyList()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → Schedule() → AddTaskToReadyList()
 *  호출하는 곳 : ChangePriority(), Schedule(), AddTaskToSchedulerWithLoadBalancing()
 *  호출하는 함수 : AddListToTail()
 */
static BOOL AddTaskToReadyList( WORD bAPICID, TCB* pstTask )
{
    BYTE bPriority;
    
    bPriority = GETPRIORITY( pstTask->qwFlags );
    if( bPriority == TASK_FLAGS_WAIT )
    {
        AddListToTail( &( gs_vstScheduler[ bAPICID ].stWaitList ), pstTask );
        return TRUE;
    }
    else if( bPriority >= TASK_MAXREADYLISTCOUNT )
    {
        return FALSE;
    }
    
    AddListToTail( &( gs_vstScheduler[ bAPICID ].vstReadyList[ bPriority ] ), 
            pstTask );
    if( pstTask->qwWakeTick < gs_vstScheduler[ bAPICID ].qwNextWakeTick )
    {
        gs_vstScheduler[ bAPICID ].qwNextWakeTick = pstTask->qwWakeTick;
    }
    return TRUE;
}

/**
 *  준비 큐에서 태스크를 제거
 *
 *  입력   : bAPICID (WORD) - 코어 번호 (0 = 부팅한 코어)
 *           qwTaskID (QWORD) - 태스크 ID (위 32비트 = 몇 번째 할당인지, 아래 32비트 = TCB 번호)
 *  반환   : TCB* - 뺀 태스크, 준비 리스트에 없으면 NULL (실행 중이거나 끝난 태스크)
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → EndTask() → RemoveTaskFromReadyList()
 *           또는 부트로더 → START → MainForApplicationProcessor() → IdleTask() → EndTask() → RemoveTaskFromReadyList()
 *  호출하는 곳 : ChangePriority(), EndTask(), EndTaskSafely(), ChangeProcessorAffinity()
 *  호출하는 함수 : RemoveList()
 */
static TCB* RemoveTaskFromReadyList( WORD bAPICID, QWORD qwTaskID )
{
    TCB* pstTarget;
    BYTE bPriority;
    
    // 태스크 ID가 유효하지 않으면 실패
    if( GETTCBOFFSET( qwTaskID ) >= TASK_MAXCOUNT )
    {
        return NULL;
    }
    
    // TCB 풀에서 해당 태스크의 TCB를 찾아 실제로 ID가 일치하는가 확인
    pstTarget = &( gs_stTCBPoolManager.pstStartAddress[ GETTCBOFFSET( qwTaskID ) ] );
    if( pstTarget->stLink.qwID != qwTaskID )
    {
        return NULL;
    }
    
    // 태스크가 존재하는 준비 리스트에서 태스크 제거
    bPriority = GETPRIORITY( pstTarget->qwFlags );
    if( bPriority >= TASK_MAXREADYLISTCOUNT )
    {
        return NULL;
    }    

    pstTarget = RemoveList( &( gs_vstScheduler[ bAPICID ].vstReadyList[ bPriority ]), 
                     qwTaskID );
    return pstTarget;
}

/**
 *  태스크가 포함된 스케줄러의 ID를 반환하고, 해당 스케줄러의 스핀락을 잠금
 *
 *  기능   : 태스크는 언제든 다른 코어로 옮겨질 수 있으므로, 잠근 뒤에 다시 확인하고 바뀌었으면 처음부터 다시 한다
 *  입력   : qwTaskID (QWORD) - 태스크 ID (위 32비트 = 몇 번째 할당인지, 아래 32비트 = TCB 번호)
 *  출력   : pbAPICID (WORD*) - 태스크가 속한 코어 번호
 *  반환   : BOOL - 찾았으면 TRUE(그 코어의 스핀락을 쥔 상태), 없으면 FALSE
 *  주의   : TRUE를 돌려주면 부른 쪽에서 스핀락을 풀어야 한다
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → IdleTask() → FindSchedulerOfTaskAndLock()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → EndTask() → FindSchedulerOfTaskAndLock()
 *  호출하는 곳 : CreateTaskWithStack(), ChangePriority(), EndTask(), EndTaskSafely(), ChangeProcessorAffinity(), IdleTask()
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock()
 */
static BOOL FindSchedulerOfTaskAndLock( QWORD qwTaskID, WORD* pbAPICID )
{
    TCB* pstTarget;
    WORD bAPICID;
    
    while( 1 )
    {
        // 태스크 ID로 태스크 자료구조를 찾아서 어느 스케줄러에서 실행 중인지 확인
        pstTarget = &( gs_stTCBPoolManager.pstStartAddress[ GETTCBOFFSET( qwTaskID ) ] );
        if( ( pstTarget == NULL ) || ( pstTarget->stLink.qwID != qwTaskID ) )
        {
            return FALSE;
        }
    
        // 현재 태스크가 실행되는 코어의 ID를 확인
        bAPICID = pstTarget->bAPICID;
        
        // 임계 영역 시작
        LockForSpinLock( &( gs_vstScheduler[ bAPICID ].stSpinLock ) );

        // 스핀락을 획득한 이후 다시 확인하여 같은 코어에서 실행되는지 확인
        // 태스크가 수행되는 코어를 찾은 후 정확하게 스핀락을 걸기 위해 2중으로 검사
        pstTarget = &( gs_stTCBPoolManager.pstStartAddress[ GETTCBOFFSET( qwTaskID ) ] );
        if( pstTarget->bAPICID == bAPICID )
        {
            break;
        }
        
        // 태스크 자료구조에 저장된 로컬 APIC ID의 값이 스핀락을 획득하기 전과 후가 
        // 다르다면, 스핀락을 획득하는 동안 태스크가 다른 코어로 옮겨간 것임
        // 따라서 다시 스핀락을 해제하고 옮겨진 코어의 스핀락을 획득해야 함
        // 임계 영역 끝
        UnlockForSpinLock( &( gs_vstScheduler[ bAPICID ].stSpinLock ) );
    }  
    
    *pbAPICID = bAPICID;
    return TRUE;
}

/**
 *  태스크의 우선 순위를 변경
 *
 *  입력   : qwTaskID (QWORD) - 태스크 ID (위 32비트 = 몇 번째 할당인지, 아래 32비트 = TCB 번호)
 *           bPriority (BYTE) - 새 우선순위 (0 = 가장 높음 ~ 4 = 가장 낮음)
 *  반환   : BOOL - 바꾸었으면 TRUE
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ChangePriority()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → ChangePriority()
 *  호출하는 곳 : ChangeTaskPriority(), ProcessSystemCall()
 *  호출하는 함수 : FindSchedulerOfTaskAndLock(), RemoveTaskFromReadyList(), GetTCBInTCBPool(), AddTaskToReadyList(), UnlockForSpinLock()
 */
BOOL ChangePriority( QWORD qwTaskID, BYTE bPriority )
{
    TCB* pstTarget;
    WORD bAPICID;
    
    if( bPriority > TASK_MAXREADYLISTCOUNT )
    {
        return FALSE;
    }
    
    // 태스크가 포함된 코어의 로컬 APIC ID를 찾은 후, 스핀락을 잠금
    if( FindSchedulerOfTaskAndLock( qwTaskID, &bAPICID ) == FALSE )
    {
        return FALSE;
    }
    
    // 실행중인 태스크이면 우선 순위만 변경
    // PIT 컨트롤러의 인터럽트(IRQ 0)가 발생하여 태스크 전환이 수행될 때 변경된 
    // 우선 순위의 리스트로 이동
    pstTarget = gs_vstScheduler[ bAPICID ].pstRunningTask;
    if( pstTarget->stLink.qwID == qwTaskID )
    {
        SETPRIORITY( pstTarget->qwFlags, bPriority );
    }
    // 실행중인 태스크가 아니면 준비 리스트에서 찾아서 해당 우선 순위의 리스트로 이동
    else
    {
        // 준비 리스트에서 태스크를 찾지 못하면 직접 태스크를 찾아서 우선 순위를 설정
        pstTarget = RemoveTaskFromReadyList( bAPICID, qwTaskID );
        if( pstTarget == NULL )
        {
            // 태스크 ID로 직접 찾아서 설정
            pstTarget = GetTCBInTCBPool( GETTCBOFFSET( qwTaskID ) );
            if( pstTarget != NULL )
            {
                // 우선 순위를 설정
                SETPRIORITY( pstTarget->qwFlags, bPriority );
            }
        }
        else
        {
            // 우선 순위를 설정하고 준비 리스트에 다시 삽입
            SETPRIORITY( pstTarget->qwFlags, bPriority );
            AddTaskToReadyList( bAPICID, pstTarget );
        }
    }
    // 임계 영역 끝
    UnlockForSpinLock( &( gs_vstScheduler[ bAPICID ].stSpinLock ) );
    
    return TRUE;    
}

/**
 *  EndTaskSafely()가 종료를 요청한 태스크이면, 뮤텍스를 쥐고 있지 않은 때에 종료 표시를 함
 *
 *  기능   : 스케줄러의 스핀락을 잠근 상태에서 호출해야 함
 *  입력   : pstTask (TCB*) - 지금 전환되려는 태스크
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → ScheduleInInterrupt() → EndIfWanted()
 *           또는 부트로더 → START → MainForApplicationProcessor() → IdleTask() → Schedule() → EndIfWanted()
 *  호출하는 곳 : Schedule(), ScheduleInInterrupt()
 */
static void EndIfWanted( TCB* pstTask )
{
    if( ( pstTask->dwEndWanted != 0 ) && ( pstTask->dwHeldLocks == 0 ) )
    {
        // [비트] 최상위 비트(TASK_FLAGS_ENDTASK)를 켜서 끝난 태스크로 표시한다
        pstTask->qwFlags |= TASK_FLAGS_ENDTASK;
        SETPRIORITY( pstTask->qwFlags, TASK_FLAGS_WAIT );
    }
}

/**
 *  다른 태스크를 찾아서 전환
 *
 *  기능   : 인터럽트나 예외가 발생했을 때 호출하면 안됨
 *                단, 인터럽트나 예외에서 태스크를 종료하는 경우는 사용 가능
 *           1. 다음에 실행할 태스크를 고른다. 없으면 그대로 돌아온다
 *           2. FPU, GS/FS 베이스를 다음 태스크의 것으로 바꾼다
 *           3. 지금 태스크를 준비 리스트(끝난 태스크면 대기 리스트)에 넣고 SwitchContext()로 레지스터를 바꾼다
 *              부른 태스크는 나중에 다시 선택되었을 때 이 함수 안에서 이어서 돌아온다
 *  입력   : 없음
 *  반환   : BOOL - 항상 FALSE
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → IdleTask() → Schedule()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → Schedule()
 *  호출하는 곳 : EndTask(), IdleTask(), GetCh(), gets_s(), DebugLog_EmergencyFlushFromException(), task_net_packet(), net_proto_unix_connect(), net_proto_unix_recv() 외 14곳
 *  호출하는 함수 : SetInterruptFlag(), GetAPICID(), GetReadyTaskCount(), LockForSpinLock(), GetNextTaskToRun(), UnlockForSpinLock(), EndIfWanted(), ClearTS, SaveFPUContext, SetTS 외 5개
 */
BOOL Schedule( void )
{
    TCB* pstRunningTask, * pstNextTask;
    BOOL bPreviousInterrupt;
    WORD bCurrentAPICID;
    
    // 전환하는 도중 인터럽트가 발생하여 태스크 전환이 또 일어나면 곤란하므로 전환하는 
    // 동안 인터럽트가 발생하지 못하도록 설정
    bPreviousInterrupt = SetInterruptFlag( FALSE );
    
    // 현재 로컬 APIC ID 확인
    bCurrentAPICID = GetAPICID();
    
    // 전환할 태스크가 있어야 함
    if( GetReadyTaskCount( bCurrentAPICID ) < 1 )
    {
        SetInterruptFlag( bPreviousInterrupt );
        return FALSE;
    }
    
    // 임계 영역 시작
    LockForSpinLock( &( gs_vstScheduler[ bCurrentAPICID ].stSpinLock ) );

    // 실행할 다음 태스크를 얻음
    pstNextTask = GetNextTaskToRun( bCurrentAPICID );
    if( pstNextTask == NULL )
    {
        // 임계 영역 끝
        UnlockForSpinLock( &( gs_vstScheduler[ bCurrentAPICID ].stSpinLock ) );
        SetInterruptFlag( bPreviousInterrupt );
        return FALSE;
    }
    
    // 현재 수행중인 태스크의 정보를 수정한 뒤 콘텍스트 전환
    pstRunningTask = gs_vstScheduler[ bCurrentAPICID ].pstRunningTask; 
    EndIfWanted( pstRunningTask );
    gs_vstScheduler[ bCurrentAPICID ].pstRunningTask = pstNextTask;
    gs_vstScheduler[ bCurrentAPICID ].bInHltSleep = 0;

    // 유휴 태스크에서 전환되었다면 사용한 프로세서 시간을 증가시킴
    // [비트] 유휴 태스크였다면 이번에 쓴 시간을 유휴 시간에 더한다
    if( ( pstRunningTask->qwFlags & TASK_FLAGS_IDLE ) == TASK_FLAGS_IDLE )
    {
        gs_vstScheduler[ bCurrentAPICID ].qwSpendProcessorTimeInIdleTask += 
            TASK_PROCESSORTIME - gs_vstScheduler[ bCurrentAPICID ].iProcessorTime;
    }

    // SMP 코어 마이그레이션 안전성: 현재 코어에서 FPU/SSE를 사용한 태스크가 전환되면
    // 즉시 vqwFPUContext에 저장하고 소유권을 해제해야 다른 코어로 옮겨가도 XMM 상태가 깨지지 않음
    if( gs_vstScheduler[ bCurrentAPICID ].qwLastFPUUsedTaskID == pstRunningTask->stLink.qwID )
    {
        // [비트] 끝나는 태스크가 아닐 때만 FPU 레지스터를 저장한다
        if( ( pstRunningTask->qwFlags & TASK_FLAGS_ENDTASK ) == 0 )
        {
            ClearTS();
            SaveFPUContext( pstRunningTask->vqwFPUContext );
            pstRunningTask->bFPUUsed = TRUE;
        }
        gs_vstScheduler[ bCurrentAPICID ].qwLastFPUUsedTaskID = TASK_INVALIDID;
    }

    // 다음에 수행할 태스크가 FPU를 쓴 태스크가 아니라면 TS 비트를 설정
    if( gs_vstScheduler[ bCurrentAPICID ].qwLastFPUUsedTaskID != 
        pstNextTask->stLink.qwID )
    {
        SetTS();
    }
    else
    {
        ClearTS();
    }

    if( pstNextTask->qwGSBase != 0 || pstRunningTask->qwGSBase != 0 )
    {
        // [비트] GS_BASE MSR(0xC0000101)에 다음 태스크의 TEB를 위, 아래 32비트로 나누어 쓴다
        WriteMSR( 0xC0000101ULL, pstNextTask->qwGSBase >> 32, pstNextTask->qwGSBase & 0xFFFFFFFFULL );
    }
    if( pstNextTask->qwFSBase != 0 )
    {
        LoadCompat32FS( pstNextTask->qwFSBase );
    }

    // 태스크 종료 플래그가 설정된 경우 콘텍스트를 저장할 필요가 없으므로, 대기 리스트에
    // 삽입하고 콘텍스트 전환
    // [비트] 끝나는 태스크면 레지스터를 저장하지 않고 대기 리스트로 보낸다. 유휴 태스크가 나중에 정리한다
    if( pstRunningTask->qwFlags & TASK_FLAGS_ENDTASK )
    {
        AddListToTail( &( gs_vstScheduler[ bCurrentAPICID ].stWaitList ), pstRunningTask );

        // 임계 영역 끝
        UnlockForSpinLock( &( gs_vstScheduler[ bCurrentAPICID ].stSpinLock ) );

        // 태스크 전환
        SwitchContext( NULL, &( pstNextTask->stContext ) );
    }
    else
    {
        AddTaskToReadyList( bCurrentAPICID, pstRunningTask );
        
        // 임계 영역 끝
        UnlockForSpinLock( &( gs_vstScheduler[ bCurrentAPICID ].stSpinLock ) );

        // 태스크 전환
        SwitchContext( &( pstRunningTask->stContext ), &( pstNextTask->stContext ) );
    }

    // 프로세서 사용 시간을 업데이트
    gs_vstScheduler[ bCurrentAPICID ].iProcessorTime = TASK_PROCESSORTIME;
    
    // 인터럽트 플래그 복원
    SetInterruptFlag( bPreviousInterrupt );
    return FALSE;
}

/**
 *  인터럽트가 발생했을 때, 다른 태스크를 찾아 전환
 *
 *  기능   : 반드시 인터럽트나 예외가 발생했을 때 호출해야 함
 *           타이머 인터럽트가 IST 스택에 저장해 둔 레지스터를 지금 태스크의 TCB에 복사하고, 그 자리에 다음 태스크의
 *           레지스터를 덮어쓴다. 인터럽트에서 돌아갈 때(IRETQ) 저절로 다음 태스크가 이어진다
 *  입력   : 없음
 *  반환   : BOOL - 바꾸었으면 TRUE, 바꿀 태스크가 없으면 FALSE
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → ScheduleInInterrupt()
 *  호출하는 곳 : TimerHandler()
 *  호출하는 함수 : GetAPICID(), LockForSpinLock(), GetNextTaskToRun(), UnlockForSpinLock(), GetCoreISTTop(), EndIfWanted(), AddListToTail(), memcpy(), ClearTS, SaveFPUContext 외 4개
 */
BOOL ScheduleInInterrupt( void )
{
    TCB* pstRunningTask, * pstNextTask;
    char* pcContextAddress;
    WORD bCurrentAPICID;
    QWORD qwISTStartAddress;
        
    // 현재 로컬 APIC ID 확인
    bCurrentAPICID = GetAPICID();
    
    // 임계 영역 시작
    LockForSpinLock( &( gs_vstScheduler[ bCurrentAPICID ].stSpinLock ) );
        
    // 전환할 태스크가 없으면 종료
    pstNextTask = GetNextTaskToRun( bCurrentAPICID );
    if( pstNextTask == NULL )
    {
        // 임계 영역 끝
        UnlockForSpinLock( &( gs_vstScheduler[ bCurrentAPICID ].stSpinLock ) );
        return FALSE;
    }
    
    //==========================================================================
    //  태스크 전환 처리   
    //      인터럽트 핸들러에서 저장한 콘텍스트를 다른 콘텍스트로 덮어쓰는 방법으로 처리
    //==========================================================================
    // 각 코어(0..2047)의 TSS에 설정된 전용 IST1 최상단 어드레스를 조회
    qwISTStartAddress = GetCoreISTTop( bCurrentAPICID );
    pcContextAddress = ( char* ) qwISTStartAddress - sizeof( CONTEXT );
    
    pstRunningTask = gs_vstScheduler[ bCurrentAPICID ].pstRunningTask;
    EndIfWanted( pstRunningTask );
    gs_vstScheduler[ bCurrentAPICID ].pstRunningTask = pstNextTask;
    gs_vstScheduler[ bCurrentAPICID ].bInHltSleep = 0;

    // 유휴 태스크에서 전환되었다면 사용한 Tick Count를 증가시킴
    // [비트] 유휴 태스크였다면 사용한 시간을 유휴 시간에 더한다
    if( ( pstRunningTask->qwFlags & TASK_FLAGS_IDLE ) == TASK_FLAGS_IDLE )
    {
        gs_vstScheduler[ bCurrentAPICID ].qwSpendProcessorTimeInIdleTask += TASK_PROCESSORTIME;
    }
    
    // 태스크 종료 플래그가 설정된 경우, 콘텍스트를 저장하지 않고 대기 리스트에만 삽입
    // [비트] 끝나는 태스크는 대기 리스트로만 보낸다
    if( pstRunningTask->qwFlags & TASK_FLAGS_ENDTASK )
    {    
        AddListToTail( &( gs_vstScheduler[ bCurrentAPICID ].stWaitList ), 
                        pstRunningTask );
    }
    // 태스크가 종료되지 않으면 IST에 있는 콘텍스트를 복사하고, 현재 태스크를 준비 리스트로
    // 옮김
    else
    {
        memcpy( &( pstRunningTask->stContext ), pcContextAddress, sizeof( CONTEXT ) );
    }
    
    // SMP 코어 마이그레이션 안전성: LoadBalancing으로 다른 코어로 옮겨가기 전에
    // 현재 코어가 쥐고 있던 FPU/SSE(XMM) 레지스터를 반드시 TCB에 저장한다
    if( gs_vstScheduler[ bCurrentAPICID ].qwLastFPUUsedTaskID == pstRunningTask->stLink.qwID )
    {
        // [비트] 끝나는 태스크가 아닐 때만 FPU 레지스터를 저장한다
        if( ( pstRunningTask->qwFlags & TASK_FLAGS_ENDTASK ) == 0 )
        {
            ClearTS();
            SaveFPUContext( pstRunningTask->vqwFPUContext );
            pstRunningTask->bFPUUsed = TRUE;
        }
        gs_vstScheduler[ bCurrentAPICID ].qwLastFPUUsedTaskID = TASK_INVALIDID;
    }

    // 다음에 수행할 태스크가 FPU를 쓴 태스크가 아니라면 TS bit 설정
    if( gs_vstScheduler[ bCurrentAPICID ].qwLastFPUUsedTaskID != 
        pstNextTask->stLink.qwID )
    {
        SetTS();
    }
    else
    {
        ClearTS();
    }
    
    // 임계 영역 끝
    UnlockForSpinLock( &( gs_vstScheduler[ bCurrentAPICID ].stSpinLock ) );
    
    // 전환해서 실행할 태스크를 Running Task로 설정하고 콘텍스트를 IST에 복사해서
    // 자동으로 태스크 전환이 일어나도록 함
    memcpy( pcContextAddress, &( pstNextTask->stContext ), sizeof( CONTEXT ) );
    
    if( pstNextTask->qwGSBase != 0 || pstRunningTask->qwGSBase != 0 )
    {
        // [비트] GS_BASE MSR에 다음 태스크의 TEB를 쓴다
        WriteMSR( 0xC0000101ULL, pstNextTask->qwGSBase >> 32, pstNextTask->qwGSBase & 0xFFFFFFFFULL );
    }
    if( pstNextTask->qwFSBase != 0 )
    {
        LoadCompat32FS( pstNextTask->qwFSBase );
    }

    // 종료하는 태스크가 아니면 스케줄러에 태스크 추가
    // [비트] 끝나는 태스크가 아니면 다시 준비 리스트에 넣는다. 이때 다른 코어로 옮겨질 수 있다
    if( ( pstRunningTask->qwFlags & TASK_FLAGS_ENDTASK ) != TASK_FLAGS_ENDTASK )
    {
        // 스케줄러에 태스크를 추가, 부하 분산을 고려함
        AddTaskToSchedulerWithLoadBalancing( pstRunningTask );
    }    
    
    // 프로세서 사용 시간을 업데이트
    gs_vstScheduler[ bCurrentAPICID ].iProcessorTime = TASK_PROCESSORTIME;
    
    return TRUE;
}

/**
 *  프로세서를 사용할 수 있는 시간을 하나 줄임
 *
 *  기능   : 타이머 인터럽트가 1ms마다 부른다
 *  입력   : bAPICID (WORD) - 코어 번호 (0 = 부팅한 코어)
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → DecreaseProcessorTime()
 *  호출하는 곳 : TimerHandler()
 *  호출하는 함수 : GetTickCount()
 */
void DecreaseProcessorTime( WORD bAPICID )
{
    TCB* pstTask = gs_vstScheduler[ bAPICID ].pstRunningTask;

    gs_vstScheduler[ bAPICID ].iProcessorTime--;
    // 유휴 태스크는 깨어난 태스크가 있는지 틱마다 확인하여 바로 양보함
    // [비트] 유휴 태스크면 깨어날 태스크가 있을 때 남은 시간을 0으로 만들어 바로 양보하게 한다
    if( ( pstTask != NULL ) && ( pstTask->qwFlags & TASK_FLAGS_IDLE ) )
    {
        gs_vstScheduler[ bAPICID ].iProcessorTime = 
            ( gs_vstScheduler[ bAPICID ].qwNextWakeTick <= GetTickCount() ) ? 0 : TASK_PROCESSORTIME;
    }
}

/**
 *  프로세서를 사용할 수 있는 시간이 다 되었는지 여부를 반환
 *
 *  입력   : bAPICID (WORD) - 코어 번호 (0 = 부팅한 코어)
 *  반환   : BOOL - 다 썼으면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → IsProcessorTimeExpired()
 *  호출하는 곳 : TimerHandler()
 */
BOOL IsProcessorTimeExpired( WORD bAPICID )
{
    if( gs_vstScheduler[ bAPICID ].iProcessorTime <= 0 )
    {
        return TRUE;
    }
    return FALSE;
}

/**
 *  태스크를 종료
 *
 *  기능   : 실행 중인 태스크면 표시만 해 두고 다음 전환 때 끝나며, 자기 자신이면 여기서 돌아오지 않는다
 *           스택과 TCB는 유휴 태스크(IdleTask)가 나중에 해제한다
 *  입력   : qwTaskID (QWORD) - 태스크 ID (위 32비트 = 몇 번째 할당인지, 아래 32비트 = TCB 번호)
 *  반환   : BOOL - 종료 표시를 했으면 TRUE, 그런 태스크가 없으면 FALSE
 *  주의   : 뮤텍스를 쥔 태스크도 그대로 끝난다. 다른 태스크를 끝낼 때는 EndTaskSafely()를 쓴다
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → EndTask()
 *           또는 부트로더 → START → MainForApplicationProcessor() → IdleTask() → EndTask()
 *  호출하는 곳 : EndTaskSafely(), ExitTask(), IdleTask(), CommonExceptionHandler(), ProcessSystemCall()
 *  호출하는 함수 : FindSchedulerOfTaskAndLock(), UnlockForSpinLock(), GetAPICID(), Schedule(), RemoveTaskFromReadyList(), GetTCBInTCBPool(), AddListToTail()
 */
BOOL EndTask( QWORD qwTaskID )
{
    TCB* pstTarget;
    BYTE bPriority;
    WORD bAPICID;
    
    // 태스크가 포함된 코어의 로컬 APIC ID를 찾은 후, 스핀락을 잠금
    if( FindSchedulerOfTaskAndLock( qwTaskID, &bAPICID ) == FALSE )
    {
        return FALSE;
    }
    
    // 현재 실행중인 태스크이면 EndTask 비트를 설정하고 태스크를 전환
    pstTarget = gs_vstScheduler[ bAPICID ].pstRunningTask;
    if( pstTarget->stLink.qwID == qwTaskID )
    {
        // [비트] 종료 비트를 켠다. 다음 전환 때 대기 리스트로 간다
        pstTarget->qwFlags |= TASK_FLAGS_ENDTASK;
        SETPRIORITY( pstTarget->qwFlags, TASK_FLAGS_WAIT );
        
        // 임계 영역 끝
        UnlockForSpinLock( &( gs_vstScheduler[ bAPICID ].stSpinLock ) );
        
        // 현재 스케줄러에서 실행중인 태스크의 경우만 아래를 적용
        if( GetAPICID() == bAPICID )
        {
            Schedule();

            // 태스크가 전환 되었으므로 아래 코드는 절대 실행되지 않음
            while( 1 ) 
            {
                ;
            }
        }
        
        return TRUE;
    }
    
    // 실행 중인 태스크가 아니면 준비 큐에서 직접 찾아서 대기 리스트에 연결
    // 준비 리스트에서 태스크를 찾지 못하면 직접 태스크를 찾아서 태스크 종료 비트를
    // 설정
    pstTarget = RemoveTaskFromReadyList( bAPICID, qwTaskID );
    if( pstTarget == NULL )
    {
        // 태스크 ID로 직접 찾아서 설정
        pstTarget = GetTCBInTCBPool( GETTCBOFFSET( qwTaskID ) );
        if( pstTarget != NULL )
        {
            // [비트] 준비 리스트에 없던 태스크 : 종료 비트만 켜 둔다
            pstTarget->qwFlags |= TASK_FLAGS_ENDTASK;
            SETPRIORITY( pstTarget->qwFlags, TASK_FLAGS_WAIT );
        }
        
        // 임계 영역 끝
        UnlockForSpinLock( &( gs_vstScheduler[ bAPICID ].stSpinLock ) );
        return TRUE;
    }
    
    // [비트] 준비 리스트에서 뺀 태스크 : 종료 비트를 켜고 바로 대기 리스트에 넣는다
    pstTarget->qwFlags |= TASK_FLAGS_ENDTASK;
    SETPRIORITY( pstTarget->qwFlags, TASK_FLAGS_WAIT );
    AddListToTail( &( gs_vstScheduler[ bAPICID ].stWaitList ), pstTarget );
    
    // 임계 영역 끝
    UnlockForSpinLock( &( gs_vstScheduler[ bAPICID ].stSpinLock ) );
    return TRUE;
}

/**
 *  [FIX] 태스크가 어느 코어에서도 실행 중이 아닐 때까지 대기
 *
 *  기능   : EndTask()는 대상이 다른 코어에서 실행 중이면 종료 플래그만 세우고 즉시 반환하므로,
 *                대상은 그 코어의 다음 타이머 틱(스케줄)까지 계속 실행된다. 대상이 쓰던 메모리를
 *                해제하기 전에 이 함수로 실제로 CPU에서 내려왔는지 확인해야 한다.
 *                종료 플래그가 선 태스크는 준비 리스트로 돌아가지 않으므로 한 번 내려오면 다시 실행되지 않는다.
 *           1ms마다 모든 코어의 실행 중인 태스크를 확인한다
 *  입력   : qwTaskID (QWORD) - 태스크 ID (위 32비트 = 몇 번째 할당인지, 아래 32비트 = TCB 번호)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateThread() → WaitForTaskOffCPU()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] KillTask() → EndTaskSafely() → WaitForTaskOffCPU()
 *  호출하는 곳 : EndTaskSafely(), w32_CreateThread()
 *  호출하는 함수 : GetRunningTask(), GetAPICID(), IsOnlineAPICID(), Sleep()
 */
void WaitForTaskOffCPU( QWORD qwTaskID )
{
    int i, iProcessorCount;
    BOOL bRunning;
    QWORD qwSelfID;

    qwSelfID = GetRunningTask( GetAPICID() )->stLink.qwID;
    if( qwTaskID == qwSelfID )
    {
        return;
    }

    while( 1 )
    {
        bRunning = FALSE;
        for( i = 0 ; i < MAXPROCESSORCOUNT ; i++ )
        {
            if( IsOnlineAPICID( ( WORD ) i ) == FALSE )
            {
                continue;
            }
            TCB* pstRun = gs_vstScheduler[ i ].pstRunningTask;
            if( ( pstRun != NULL ) && ( pstRun->stLink.qwID == qwTaskID ) )
            {
                bRunning = TRUE;
                break;
            }
        }
        if( bRunning == FALSE )
        {
            return;
        }
        Sleep( 1 );
    }
}

/**
 *  다른 태스크를 커널의 뮤텍스(창 관리자, 파일, 네트워크 등)를 쥐고 있지 않은 때에 종료하고,
 *
 *  기능   : CPU에서 내려올 때까지 기다림
 *                EndTask()는 아무 때나 멈추므로, 뮤텍스를 쥔 채로 끝나면 그것을 기다리는 모든 태스크가
 *                영원히 멈춘다. 20초가 지나도 놓지 않으면 EndTask()로 종료하고 로그에 남긴다.
 *  입력   : qwTaskID (QWORD) - 태스크 ID (위 32비트 = 몇 번째 할당인지, 아래 32비트 = TCB 번호)
 *  반환   : BOOL - 끝냈으면 TRUE, 그런 태스크가 없으면 FALSE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_TerminateThread() → EndTaskSafely()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] KillTask() → EndTaskSafely()
 *  호출하는 곳 : KillTask(), win32_free_process(), w32_TerminateThread(), w32_JG_KillTask()
 *  호출하는 함수 : GetTickCount(), GetRunningTask(), GetAPICID(), EndTask(), SetInterruptFlag(), FindSchedulerOfTaskAndLock(), GetTCBInTCBPool(), RemoveTaskFromReadyList(), AddListToTail(), UnlockForSpinLock() 외 3개
 */
BOOL EndTaskSafely( QWORD qwTaskID )
{
    QWORD qwStart = GetTickCount();
    DWORD dwHeld = 0;
    TCB* pstTarget;
    WORD bAPICID;
    BOOL bPreviousInterrupt;
    BOOL bDone = FALSE;

    if( GetRunningTask( GetAPICID() )->stLink.qwID == qwTaskID )
    {
        return EndTask( qwTaskID );
    }

    while( GetTickCount() - qwStart < 20000 )
    {
        // 스케줄러의 스핀락을 쥔 동안 다른 태스크로 전환되지 않도록 함
        bPreviousInterrupt = SetInterruptFlag( FALSE );
        if( FindSchedulerOfTaskAndLock( qwTaskID, &bAPICID ) == FALSE )
        {
            SetInterruptFlag( bPreviousInterrupt );
            return bDone;
        }
        pstTarget = GetTCBInTCBPool( GETTCBOFFSET( qwTaskID ) );
        dwHeld = pstTarget->dwHeldLocks;
        // [비트] 이미 종료 표시가 되어 있다
        if( pstTarget->qwFlags & TASK_FLAGS_ENDTASK )
        {
            bDone = TRUE;
        }
        // 실행 중이 아니면 여기서 바로 종료. 실행 중이면 스케줄러가 전환할 때 종료함
        else if( ( gs_vstScheduler[ bAPICID ].pstRunningTask != pstTarget ) && ( dwHeld == 0 ) &&
                 ( RemoveTaskFromReadyList( bAPICID, qwTaskID ) != NULL ) )
        {
            // [비트] 실행 중이 아니고 뮤텍스도 쥐고 있지 않으므로 여기서 종료 비트를 켠다
            pstTarget->qwFlags |= TASK_FLAGS_ENDTASK;
            SETPRIORITY( pstTarget->qwFlags, TASK_FLAGS_WAIT );
            AddListToTail( &( gs_vstScheduler[ bAPICID ].stWaitList ), pstTarget );
            bDone = TRUE;
        }
        else
        {
            pstTarget->dwEndWanted = 1;
        }
        UnlockForSpinLock( &( gs_vstScheduler[ bAPICID ].stSpinLock ) );
        SetInterruptFlag( bPreviousInterrupt );

        if( bDone == TRUE )
        {
            WaitForTaskOffCPU( qwTaskID );
            return TRUE;
        }
        Sleep( 1 );
    }

    DebugLog_Write( "TASK", "END_FORCED task=0x%Q locks=%u", qwTaskID, dwHeld );
    bDone = EndTask( qwTaskID );
    WaitForTaskOffCPU( qwTaskID );
    return bDone;
}

/**
 *  태스크가 자신을 종료함
 *
 *  기능   : 태스크의 함수가 끝나면 저절로 이곳으로 온다 (SetUpTask가 스택에 넣어 둔 주소). 돌아오지 않는다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 태스크의 함수가 return → ExitTask() → EndTask() → Schedule()
 *  호출하는 곳 : SetUpTask()(주소를 넘김), dk_PsTerminateSystemThread(), fe_exe_launch_task(), BootNetworkDhcpTask(), BootDevicesTask(), e1000_rx_poll_task(), pcnet32_rx_poll_task(), rtl_auto_dhcp_task() 외 9곳
 *  호출하는 함수 : EndTask(), GetAPICID()
 */
void ExitTask( void )
{
    EndTask( gs_vstScheduler[ GetAPICID() ].pstRunningTask->stLink.qwID );
}

/**
 *  준비 큐에 있는 모든 태스크의 수를 반환
 *
 *  입력   : bAPICID (WORD) - 코어 번호 (0 = 부팅한 코어)
 *  반환   : int - 준비 리스트에 있는 태스크의 수 (Sleep 중인 태스크도 센다)
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → IdleTask() → Schedule() → GetReadyTaskCount()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → Schedule() → GetReadyTaskCount()
 *  호출하는 곳 : Schedule(), GetTaskCount()
 *  호출하는 함수 : LockForSpinLock(), GetListCount(), UnlockForSpinLock()
 */
int GetReadyTaskCount( WORD bAPICID )
{
    int iTotalCount = 0;
    int i;

    // 임계 영역 시작
    LockForSpinLock( &( gs_vstScheduler[ bAPICID ].stSpinLock ) );

    // 모든 준비 큐를 확인하여 태스크 개수를 구함
    for( i = 0 ; i < TASK_MAXREADYLISTCOUNT ; i++ )
    {
        iTotalCount += GetListCount( &( gs_vstScheduler[ bAPICID ].
                vstReadyList[ i ] ) );
    }
    
    // 임계 영역 끝
    UnlockForSpinLock( &( gs_vstScheduler[ bAPICID ].stSpinLock ) );
    return iTotalCount ;
}

/**
 *  전체 태스크의 수를 반환
 *
 *  입력   : bAPICID (WORD) - 코어 번호 (0 = 부팅한 코어)
 *  반환   : int - 준비 중 + 종료 대기 중 + 실행 중인 태스크의 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetSystemStats() → GetTaskCount()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → GetTaskCount()
 *  호출하는 곳 : ShowTaskList(), SystemMonitorTask(), DrawProcessorInformation(), ProcessSystemCall(), w32_JG_GetSystemStats()
 *  호출하는 함수 : GetReadyTaskCount(), LockForSpinLock(), GetListCount(), UnlockForSpinLock()
 */
int GetTaskCount( WORD bAPICID )
{
    int iTotalCount;
    
    // 준비 큐의 태스크 수를 구한 후, 대기 큐의 태스크 수와 현재 수행 중인 태스크 수를 더함
    iTotalCount = GetReadyTaskCount( bAPICID );
    
    // 임계 영역 시작
    LockForSpinLock( &( gs_vstScheduler[ bAPICID ].stSpinLock ) );
    
    iTotalCount += GetListCount( &( gs_vstScheduler[ bAPICID ].stWaitList ) ) + 1;

    // 임계 영역 끝
    UnlockForSpinLock( &( gs_vstScheduler[ bAPICID ].stSpinLock ) );
    return iTotalCount;
}

/**
 *  TCB 풀에서 해당 오프셋의 TCB를 반환
 *
 *  입력   : iOffset (int) - TCB 번호 (태스크 ID의 아래 32비트)
 *  반환   : TCB* - TCB의 주소, 범위를 벗어나면 NULL
 *  콜스택 : CPU 인터럽트 → ISRDeviceNotAvailable → DeviceNotAvailableHandler() → GetTCBInTCBPool()
 *           또는 부트로더 → START → MainForApplicationProcessor() → IdleTask() → EndTask() → GetTCBInTCBPool()
 *  호출하는 곳 : ChangePriority(), EndTask(), EndTaskSafely(), IsTaskExist(), GetProcessByThread(), ChangeProcessorAffinity(), ShowTaskList(), KillTask() 외 2곳
 */
TCB* GetTCBInTCBPool( int iOffset )
{
    if( ( iOffset < 0 ) || ( iOffset >= TASK_MAXCOUNT ) )
    {
        return NULL;
    }
    
    // [비트] gs_stTCBPoolManager.pstStartAddress에 해당하는 비트를 확인한다
    return &( gs_stTCBPoolManager.pstStartAddress[ iOffset ] );
}

/**
 *  태스크가 존재하는지 여부를 반환
 *
 *  입력   : qwID (QWORD) - 태스크 ID
 *  반환   : BOOL - 아직 있으면 TRUE
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → IsTaskExist()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → IsTaskExist()
 *  호출하는 곳 : GUIConsoleShellTask(), ProcessSystemCall(), usb_lock()
 *  호출하는 함수 : GetTCBInTCBPool()
 */
BOOL IsTaskExist( QWORD qwID )
{
    TCB* pstTCB;
    
    // ID로 TCB를 반환
    pstTCB = GetTCBInTCBPool( GETTCBOFFSET( qwID ) );
    // TCB가 없거나 ID가 일치하지 않으면 존재하지 않는 것임
    if( ( pstTCB == NULL ) || ( pstTCB->stLink.qwID != qwID ) )
    {
        return FALSE;
    }
    return TRUE;
}

/**
 *  프로세서의 사용률을 반환
 *
 *  입력   : bAPICID (WORD) - 코어 번호 (0 = 부팅한 코어)
 *  반환   : QWORD - 최근 250ms 동안의 사용률 (0~100%)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetSystemStats() → GetProcessorLoad()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → GetProcessorLoad()
 *  호출하는 곳 : CPULoad(), SystemMonitorTask(), DrawProcessorInformation(), PxLoadValues(), ProcessSystemCall(), w32_JG_GetSystemStats()
 */
QWORD GetProcessorLoad( WORD bAPICID )
{
    return gs_vstScheduler[ bAPICID ].qwProcessorLoad;
}

/**
 *  스레드가 소속된 프로세스를 반환
 *
 *  입력   : pstThread (TCB*) - 스레드(또는 프로세스)의 TCB
 *  반환   : TCB* - 프로세스의 TCB, 이미 끝났으면 NULL
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → IdleTask() → GetProcessByThread()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateThread() → CreateTaskWithStack() → GetProcessByThread()
 *  호출하는 곳 : CreateTaskWithStack(), IdleTask()
 *  호출하는 함수 : GetTCBInTCBPool()
 */
static TCB* GetProcessByThread( TCB* pstThread )
{
    TCB* pstProcess;
    
    // 만약 내가 프로세스이면 자신을 반환
    // [비트] 프로세스 플래그가 켜져 있으면 자기 자신이 프로세스다
    if( pstThread->qwFlags & TASK_FLAGS_PROCESS )
    {
        return pstThread;
    }
    
    // 내가 프로세스가 아니라면, 부모 프로세스로 설정된 태스크 ID를 통해 
    // TCB 풀에서 태스크 자료구조 추출
    pstProcess = GetTCBInTCBPool( GETTCBOFFSET( pstThread->qwParentProcessID ) );

    // 만약 프로세스가 없거나, 태스크 ID가 일치하지 않는다면 NULL을 반환
    if( ( pstProcess == NULL ) || ( pstProcess->stLink.qwID != pstThread->qwParentProcessID ) )
    {
        return NULL;
    }
    
    return pstProcess;
}

/**
 *  각 스케줄러의 태스크 수를 이용하여 적절한 스케줄러에 태스크 추가
 *
 *  기능   : 부하 분산 기능을 사용하지 않는 경우 현재 코어에 삽입
 *                부하 분산을 사용하지 않는 경우, 태스크가 현재 수행되는 코어에서 계속 수행하므로
 *                pstTask에는 적어도 APIC ID가 설정되어 있어야 함
 *  입력   : pstTask (TCB*) - 태스크의 TCB
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → ScheduleInInterrupt() → AddTaskToSchedulerWithLoadBalancing()
 *           또는 부트로더 → START → Main() → CreateTask() → CreateTaskWithStack() → AddTaskToSchedulerWithLoadBalancing()
 *  호출하는 곳 : CreateTaskWithStack(), ScheduleInInterrupt(), ChangeProcessorAffinity()
 *  호출하는 함수 : FindSchedulerOfMinumumTaskCount(), IsOnlineAPICID(), LockForSpinLock(), ClearTS, SaveFPUContext, SetTS, UnlockForSpinLock(), AddTaskToReadyList()
 */
void AddTaskToSchedulerWithLoadBalancing( TCB* pstTask )
{
    WORD bCurrentAPICID;
    WORD bTargetAPICID;
    
    // 태스크가 동작하던 코어의 APIC를 확인
    bCurrentAPICID = pstTask->bAPICID;
    
    // 부하 분산 기능을 사용하고, 프로세서 친화도(Affinity)가 모든 코어(0xFF)로 
    // 설정되었으면 부하 분산 수행
    if( ( gs_vstScheduler[ bCurrentAPICID ].bUseLoadBalancing == TRUE ) &&
        ( pstTask->bAffinity == TASK_LOADBALANCINGID ) )
    {
        // 태스크를 추가할 스케줄러를 선택
        bTargetAPICID = FindSchedulerOfMinumumTaskCount( pstTask );
    }
    // 태스크 부하 분산 기능과 관계 없이 프로세서 친화도 필드에 다른 코어의 APIC ID가 
    // 들어있으면 해당 온라인 스케줄러로 옮겨줌 (존재하지 않는 APIC ID면 현재 코어 유지)
    else if( ( pstTask->bAffinity != bCurrentAPICID ) &&
             ( pstTask->bAffinity != TASK_LOADBALANCINGID ) )
    {
        if( IsOnlineAPICID( pstTask->bAffinity ) )
        {
            bTargetAPICID = pstTask->bAffinity;
        }
        else
        {
            bTargetAPICID = bCurrentAPICID;
        }
    }
    // 부하 분산 기능을 사용하지 않는 경우는 현재 스케줄러에 다시 삽입
    else
    {
        bTargetAPICID = bCurrentAPICID;
    }
    
    // 임계 영역 시작
    LockForSpinLock( &( gs_vstScheduler[ bCurrentAPICID ].stSpinLock ) );
    // 태스크를 추가할 스케줄러가 현재 스케줄러와 다르다면 태스크를 이동함.
    // FPU는 공유되지 않으므로 현재 태스크가 FPU를 마지막으로 썼다면 FPU 콘텍스트를 
    // 메모리에 저장해야 함
    if( ( bCurrentAPICID != bTargetAPICID ) &&
        ( pstTask->stLink.qwID == 
            gs_vstScheduler[ bCurrentAPICID ].qwLastFPUUsedTaskID ) )
    {
        // FPU를 저장하기 전에 TS bit를 끄지 않으면, 예외 7(Device Not Available)이
        // 발생하므로 주의해야 함
        ClearTS();
        SaveFPUContext( pstTask->vqwFPUContext );
        gs_vstScheduler[ bCurrentAPICID ].qwLastFPUUsedTaskID = TASK_INVALIDID;

        // [FIX] ScheduleInInterrupt()는 이 함수보다 먼저 다음 태스크용 TS 비트를
        // 결정한다. 위에서 ClearTS()를 한 채로 두면 이 코어에서 이어서 실행될
        // 태스크가 #NM 없이 방금 이동한 태스크의 FPU/XMM 레지스터를 그대로 쓰게 된다.
        // 마지막 FPU 사용자가 INVALID가 되었으므로 다음 태스크는 반드시 #NM을 받아
        // 자기 FPU 콘텍스트를 복원해야 한다.
        SetTS();
    }
    // 임계 영역 끝
    UnlockForSpinLock( &( gs_vstScheduler[ bCurrentAPICID ].stSpinLock ) );

    // 임계 영역 시작
    LockForSpinLock( &( gs_vstScheduler[ bTargetAPICID ].stSpinLock ) );    
 
    // 태스크를 수행할 코어의 APIC ID를 설정하고, 해당 스케줄러에 태스크 삽입
    pstTask->bAPICID = bTargetAPICID;
    AddTaskToReadyList( bTargetAPICID, pstTask );
    
    // 임계 영역 끝
    UnlockForSpinLock( &( gs_vstScheduler[ bTargetAPICID ].stSpinLock ) );
}

/**
 *  코어에 있는 태스크 수 (유휴 태스크 빼고)
 *
 *  입력   : bAPICID (WORD) - 코어 번호 (0 = 부팅한 코어)
 *  반환   : int - 준비 리스트의 태스크 + 실행 중인 태스크
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → ScheduleInInterrupt() → AddTaskToSchedulerWithLoadBalancing() → FindSchedulerOfMinumumTaskCount() → CountCoreActiveTasks()
 *           또는 부트로더 → START → Main() → CreateTask() → CreateTaskWithStack() → AddTaskToSchedulerWithLoadBalancing() → FindSchedulerOfMinumumTaskCount() → CountCoreActiveTasks()
 *  호출하는 곳 : FindSchedulerOfMinumumTaskCount()
 *  호출하는 함수 : GetListCount()
 */
static int CountCoreActiveTasks( WORD bAPICID )
{
    int iTotal = 0;
    int p;
    for( p = 0 ; p < TASK_MAXREADYLISTCOUNT ; p++ )
    {
        iTotal += GetListCount( &( gs_vstScheduler[ bAPICID ].vstReadyList[ p ] ) );
    }
    TCB* pstRun = gs_vstScheduler[ bAPICID ].pstRunningTask;
    // [비트] 유휴 태스크가 아닐 때만 센다
    if( pstRun != NULL && ( ( pstRun->qwFlags & TASK_FLAGS_IDLE ) == 0 ) )
    {
        iTotal++;
    }
    return iTotal;
}

/**
 *  태스크가 가장 적은 코어 찾기
 *
 *  기능   : 수가 같으면 지금 코어를 그대로 쓴다
 *  입력   : pstTask (const TCB*) - 태스크의 TCB
 *  반환   : WORD - 코어 번호
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → ScheduleInInterrupt() → AddTaskToSchedulerWithLoadBalancing() → FindSchedulerOfMinumumTaskCount()
 *           또는 부트로더 → START → Main() → CreateTask() → CreateTaskWithStack() → AddTaskToSchedulerWithLoadBalancing() → FindSchedulerOfMinumumTaskCount()
 *  호출하는 곳 : AddTaskToSchedulerWithLoadBalancing()
 *  호출하는 함수 : GetOnlineProcessorCount(), IsOnlineAPICID(), GetOnlineAPICIDByIndex(), CountCoreActiveTasks()
 */
static WORD FindSchedulerOfMinumumTaskCount( const TCB* pstTask )
{
    int i;
    int iCurrentTaskCount;
    int iMinTaskCount;
    WORD bMinCoreIndex;
    int iTempTaskCount;
    int iOnlineCount;
    
    // 실제로 부팅되어 스케줄러가 초기화된 온라인 코어만 대상으로 부하 분산 (최대 2048 코어)
    iOnlineCount = GetOnlineProcessorCount();
    if( iOnlineCount <= 1 )
    {
        return IsOnlineAPICID( pstTask->bAPICID ) ? pstTask->bAPICID : GetOnlineAPICIDByIndex( 0 );
    }
    
    if( IsOnlineAPICID( pstTask->bAPICID ) )
    {
        iCurrentTaskCount = CountCoreActiveTasks( pstTask->bAPICID );
        iMinTaskCount = iCurrentTaskCount;
        bMinCoreIndex = pstTask->bAPICID;
    }
    else
    {
        iMinTaskCount = 0x7FFFFFFF;
        bMinCoreIndex = GetOnlineAPICIDByIndex( 0 );
    }

    for( i = 0 ; i < MAXPROCESSORCOUNT ; i++ )
    {
        if( IsOnlineAPICID( ( WORD ) i ) == FALSE )
        {
            continue;
        }
        if( ( WORD ) i == pstTask->bAPICID )
        {
            continue;
        }
        
        iTempTaskCount = CountCoreActiveTasks( ( WORD ) i );
        if( iTempTaskCount < iMinTaskCount )
        {
            bMinCoreIndex = ( WORD ) i;
            iMinTaskCount = iTempTaskCount;
        }
    }
    
    return bMinCoreIndex;
}

/**
 *  코어가 Hlt로 쉬는 중인지 표시
 *
 *  기능   : CPU 사용률을 셀 때 쉬는 시간으로 넣기 위해 쓴다
 *  입력   : bAPICID (WORD) - 코어 번호 (0 = 부팅한 코어)
 *           bSleeping (BOOL) - TRUE면 쉬는 중
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → Sleep() → SetProcessorHltSleepState()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Sleep() → SetProcessorHltSleepState()
 *  호출하는 곳 : Sleep()
 */
void SetProcessorHltSleepState( WORD bAPICID, BOOL bSleeping )
{
    if( bAPICID < MAXPROCESSORCOUNT )
    {
        gs_vstScheduler[ bAPICID ].bInHltSleep = bSleeping ? 1 : 0;
    }
}

/**
 *  코어의 CPU 사용률 집계 (1ms마다)
 *
 *  기능   : 쉬는 틱과 전체 틱을 세고, 250틱마다 사용률(%)을 계산해 저장한다
 *  입력   : bAPICID (WORD) - 코어 번호 (0 = 부팅한 코어)
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → AccountProcessorLoadTick()
 *  호출하는 곳 : TimerHandler()
 */
void AccountProcessorLoadTick( WORD bAPICID )
{
    if( bAPICID >= MAXPROCESSORCOUNT )
        return;

    SCHEDULER* pstSched = &( gs_vstScheduler[ bAPICID ] );
    pstSched->qwTotalTickWindow++;

    BOOL bIsIdle = FALSE;
    if( pstSched->bInHltSleep != 0 )
    {
        bIsIdle = TRUE;
    }
    else if( pstSched->pstRunningTask != NULL &&
             // [비트] 실행 중인 태스크가 유휴 태스크면 쉬는 시간이다
             ( pstSched->pstRunningTask->qwFlags & TASK_FLAGS_IDLE ) == TASK_FLAGS_IDLE )
    {
        bIsIdle = TRUE;
    }

    if( bIsIdle == TRUE )
    {
        pstSched->qwIdleTickWindow++;
    }

    // 250ms 창마다 정확한 코어별 CPU 사용률 갱신
    if( pstSched->qwTotalTickWindow >= 250 )
    {
        QWORD qwBusy = ( pstSched->qwTotalTickWindow > pstSched->qwIdleTickWindow )
            ? ( pstSched->qwTotalTickWindow - pstSched->qwIdleTickWindow ) : 0;
        QWORD qwLoad = ( qwBusy * 100ULL ) / pstSched->qwTotalTickWindow;
        if( qwLoad > 100 ) qwLoad = 100;
        pstSched->qwProcessorLoad = qwLoad;
        pstSched->qwTotalTickWindow = 0;
        pstSched->qwIdleTickWindow = 0;
    }
}

/**
 *  파라미터로 전달된 코어에 태스크 부하 분산 기능 사용 여부를 설정
 *
 *  입력   : bAPICID (WORD) - 코어 번호 (0 = 부팅한 코어)
 *           bUseLoadBalancing (BOOL) - TRUE면 그 코어의 태스크를 다른 코어로 나눈다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode() → SetTaskLoadBalancing()
 *  호출하는 곳 : kChangeToMultiCoreMode()
 */
void SetTaskLoadBalancing( WORD bAPICID, BOOL bUseLoadBalancing )
{
    if( bAPICID < MAXPROCESSORCOUNT )
    {
        gs_vstScheduler[ bAPICID ].bUseLoadBalancing = bUseLoadBalancing;
    }
}

/**
 *  프로세서 친화도를 변경
 *
 *  입력   : qwTaskID (QWORD) - 태스크 ID (위 32비트 = 몇 번째 할당인지, 아래 32비트 = TCB 번호)
 *           bAffinity (WORD) - 실행할 코어 번호. TASK_LOADBALANCINGID(0xFFFF)면 아무 코어나
 *  반환   : BOOL - 바꾸었으면 TRUE, 그런 태스크가 없으면 FALSE
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ChangeProcessorAffinity()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → ChangeProcessorAffinity()
 *  호출하는 곳 : ChangeTaskAffinity(), ProcessSystemCall()
 *  호출하는 함수 : FindSchedulerOfTaskAndLock(), UnlockForSpinLock(), RemoveTaskFromReadyList(), GetTCBInTCBPool(), AddTaskToSchedulerWithLoadBalancing()
 */
BOOL ChangeProcessorAffinity( QWORD qwTaskID, WORD bAffinity )
{
    TCB* pstTarget;
    WORD bAPICID;
    
    // 태스크가 포함된 코어의 로컬 APIC ID를 찾은 후, 스핀락을 잠금
    if( FindSchedulerOfTaskAndLock( qwTaskID, &bAPICID ) == FALSE )
    {
        return FALSE;
    }
    
    // 현재 실행중인 태스크이면 프로세서 친화도만 변경. 실제 태스크가 옮겨지는 시점은
    // 태스크 전환이 수행될 때임
    pstTarget = gs_vstScheduler[ bAPICID ].pstRunningTask;
    if( pstTarget->stLink.qwID == qwTaskID )
    {
        // 프로세서 친화도 변경
        pstTarget->bAffinity = bAffinity;

        // 임계 영역 끝
        UnlockForSpinLock( &( gs_vstScheduler[ bAPICID ].stSpinLock ) );
    }
    // 실행중인 태스크가 아니면 준비 리스트에서 찾아서 즉시 이동
    else
    {
        // 준비 리스트에서 태스크를 찾지 못하면 직접 태스크를 찾아서 친화도를 설정
        pstTarget = RemoveTaskFromReadyList( bAPICID, qwTaskID );
        if( pstTarget == NULL )
        {
            pstTarget = GetTCBInTCBPool( GETTCBOFFSET( qwTaskID ) );
            if( pstTarget != NULL )
            {
                // 프로세서 친화도 변경
                pstTarget->bAffinity = bAffinity;
            }
        }
        else
        {
            // 프로세서 친화도 변경
            pstTarget->bAffinity = bAffinity;
        }

        // 임계 영역 끝
        UnlockForSpinLock( &( gs_vstScheduler[ bAPICID ].stSpinLock ) );
        
        // 프로세서 부하 분산을 고려해서 스케줄러에 등록
        AddTaskToSchedulerWithLoadBalancing( pstTarget );
    }
    
    return TRUE;
}

//==============================================================================
//  유휴 태스크 관련
//==============================================================================
/**
 *  유휴 태스크
 *
 *  기능   : 대기 큐에 삭제 대기중인 태스크를 정리
 *           코어마다 하나씩 있고 할 일이 없을 때 실행된다
 *           1. 대기 리스트에서 끝난 태스크를 꺼낸다
 *              프로세스면 자식 스레드를 먼저 모두 끝내고, 스레드면 부모의 리스트에서 뺀다
 *           2. 스택과 TCB를 해제한다
 *           3. 실행할 태스크가 없으면 hlt로 다음 인터럽트까지 쉰다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → IdleTask()
 *  호출하는 곳 : Main()(주소를 넘김), MainForApplicationProcessor()
 *  호출하는 함수 : GetAPICID(), GetTickCount(), GetListCount(), LockForSpinLock(), RemoveListFromHeader(), UnlockForSpinLock(), AddListToTail(), EndTask(), FreeMemory(), GetProcessByThread() 외 5개
 */
void IdleTask( void )
{
    TCB* pstTask, * pstChildThread, * pstProcess;
    QWORD qwLastMeasureTickCount, qwLastSpendTickInIdleTask;
    QWORD qwCurrentMeasureTickCount, qwCurrentSpendTickInIdleTask;
    QWORD qwTaskID, qwChildThreadID;
    int i, iCount;
    void* pstThreadLink;
    WORD bCurrentAPICID;
    WORD bProcessAPICID;
    
    // 현재 코어의 로컬 APIC ID를 확인
    bCurrentAPICID = GetAPICID();
    
    // 프로세서 사용량 계산을 위해 기준 정보를 저장
    qwLastSpendTickInIdleTask = 
        gs_vstScheduler[ bCurrentAPICID ].qwSpendProcessorTimeInIdleTask;
    qwLastMeasureTickCount = GetTickCount();
    
    while( 1 )
    {
        // 프로세서 부하는 TimerHandler -> AccountProcessorLoadTick()에서 코어별로 실시간 계산됨
        // 대기 큐에 대기중인 태스크가 있으면 태스크를 종료함
        if( GetListCount( &( gs_vstScheduler[ bCurrentAPICID ].stWaitList ) ) 
                > 0 )
        {
            while( 1 )
            {
                // 임계 영역 시작
                LockForSpinLock( &( gs_vstScheduler[ bCurrentAPICID ].stSpinLock ) );
                pstTask = RemoveListFromHeader( 
                    &( gs_vstScheduler[ bCurrentAPICID ].stWaitList ) );
                // 임계 영역 끝
                UnlockForSpinLock( &( gs_vstScheduler[ bCurrentAPICID ].stSpinLock ) );
                
                if( pstTask == NULL )
                {
                    break;
                }
                
                // [비트] 프로세스 플래그 : 자식 스레드부터 끝내야 한다
                if( pstTask->qwFlags & TASK_FLAGS_PROCESS )
                {
                    // 프로세스를 종료할 때 자식 스레드가 존재하면 스레드를 모두 
                    // 종료하고, 다시 자식 스레드 리스트에 삽입
                    iCount = GetListCount( &( pstTask->stChildThreadList ) );
                    for( i = 0 ; i < iCount ; i++ )
                    {
                        // 임계 영역 시작
                        LockForSpinLock( 
                            &( gs_vstScheduler[ bCurrentAPICID ].stSpinLock ) );
                        // 스레드 링크의 어드레스에서 꺼내 스레드를 종료시킴
                        pstThreadLink = ( TCB* ) RemoveListFromHeader( 
                                &( pstTask->stChildThreadList ) );
                        if( pstThreadLink == NULL )
                        {
                            // 임계 영역 끝
                            UnlockForSpinLock( 
                                &( gs_vstScheduler[ bCurrentAPICID ].stSpinLock ) );
                            break;
                        }
                        
                        // 자식 스레드 리스트에 연결된 정보는 태스크 자료구조에 있는 
                        // stThreadLink의 시작 어드레스이므로, 태스크 자료구조의 시작
                        // 어드레스를 구하려면 별도의 계산이 필요함
                        pstChildThread = GETTCBFROMTHREADLINK( pstThreadLink );                        

                        // 다시 자식 스레드 리스트에 삽입하여 해당 스레드가 종료될 때
                        // 자식 스레드가 프로세스를 찾아 스스로 리스트에서 제거하도록 함
                        AddListToTail( &( pstTask->stChildThreadList ),
                                &( pstChildThread->stThreadLink ) );
                        qwChildThreadID = pstChildThread->stLink.qwID;
                        // 임계 영역 끝
                        UnlockForSpinLock( 
                            &( gs_vstScheduler[ bCurrentAPICID ].stSpinLock ) );
                        
                        // 자식 스레드를 찾아서 종료
                        EndTask( qwChildThreadID );
                    }
                    
                    // 아직 자식 스레드가 남아있다면 자식 스레드가 다 종료될 때까지
                    // 기다려야 하므로 다시 대기 리스트에 삽입
                    if( GetListCount( &( pstTask->stChildThreadList ) ) > 0 )
                    {
                        // 임계 영역 시작
                        LockForSpinLock( 
                            &( gs_vstScheduler[ bCurrentAPICID ].stSpinLock ) );
                        AddListToTail( 
                             &( gs_vstScheduler[ bCurrentAPICID ].stWaitList ), 
                             pstTask );
                        // 임계 영역 끝
                        UnlockForSpinLock( 
                            &( gs_vstScheduler[ bCurrentAPICID ].stSpinLock ) );
                        continue;
                    }
                    // 프로세스를 종료해야 하므로 할당 받은 메모리 영역을 삭제
                    else
                    {
                        // 유저 레벨 프로세스라면 메모리를 할당 받았을 것이므로 할당
                        // 받은 메모리를 삭제
                        // [비트] 유저 레벨 프로세스는 프로그램 메모리를 따로 할당받았으므로 해제한다
                        if( pstTask->qwFlags & TASK_FLAGS_USERLEVEL )
                        {
                            FreeMemory( pstTask->pvMemoryAddress );
                        }
                    }
                }                
                // [비트] 스레드 플래그 : 부모 프로세스의 자식 리스트에서 뺀다
                else if( pstTask->qwFlags & TASK_FLAGS_THREAD )
                {
                    // 스레드라면 프로세스의 자식 스레드 리스트에서 제거
                    pstProcess = GetProcessByThread( pstTask );
                    if( pstProcess != NULL )
                    {
                        // 프로세스 ID로 프로세스가 속한 스케줄러의 ID를 찾고 스핀락 잠금
                        if( FindSchedulerOfTaskAndLock( pstProcess->stLink.qwID, 
                                &bProcessAPICID ) == TRUE )
                        {
                            RemoveList( &( pstProcess->stChildThreadList ), 
                                         pstTask->stLink.qwID );
                            UnlockForSpinLock( &( gs_vstScheduler[ 
                                bProcessAPICID ].stSpinLock ) );
                        }
                    }
                }
                
                // 여기까지 왔다면 태스크가 정상적으로 종료된 것이므로, 
                // 태스크 자료구조(TCB)와 스택을 반환
                qwTaskID = pstTask->stLink.qwID;

                // 스택을 반환
                FreeMemory( pstTask->pvStackAddress );
                 
                // 태스크 자료구조(TCB)를 반환
                FreeMemoryTCB( qwTaskID );                
 //               printf( "IDLE: Task ID[0x%q] is completely ended.\n",
 //                       qwTaskID );
            }
        }
        
        // 깨어 있는 태스크가 없으면 다음 인터럽트까지 쉼
        if( Schedule() == FALSE )
        {
            Hlt();
        }
    }
}

//==============================================================================
//  FPU 관련
//==============================================================================
/**
 *  마지막으로 FPU를 사용한 태스크 ID를 반환
 *
 *  입력   : bAPICID (WORD) - 코어 번호 (0 = 부팅한 코어)
 *  반환   : QWORD - 태스크 ID, 없으면 TASK_INVALIDID
 *  콜스택 : CPU 인터럽트 → ISRDeviceNotAvailable → DeviceNotAvailableHandler() → GetLastFPUUsedTaskID()
 *  호출하는 곳 : DeviceNotAvailableHandler()
 */
QWORD GetLastFPUUsedTaskID( WORD bAPICID )
{
    return gs_vstScheduler[ bAPICID ].qwLastFPUUsedTaskID;
}

/**
 *  마지막으로 FPU를 사용한 태스크 ID를 설정
 *
 *  입력   : bAPICID (WORD) - 코어 번호 (0 = 부팅한 코어)
 *           qwTaskID (QWORD) - 태스크 ID (위 32비트 = 몇 번째 할당인지, 아래 32비트 = TCB 번호)
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDeviceNotAvailable → DeviceNotAvailableHandler() → SetLastFPUUsedTaskID()
 *  호출하는 곳 : DeviceNotAvailableHandler()
 */
void SetLastFPUUsedTaskID( WORD bAPICID, QWORD qwTaskID )
{
    gs_vstScheduler[ bAPICID ].qwLastFPUUsedTaskID = qwTaskID;
}


