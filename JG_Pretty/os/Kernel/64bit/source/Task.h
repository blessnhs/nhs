/**
 *  file    Task.h
 *  date    2009/02/19
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   태스크를 처리하는 함수에 관련된 파일
 */
/**
 *  파일 : Task.h
 *
 *  전체 기능 : 태스크, 스케줄러의 상수와 구조체 (CONTEXT, TCB, SCHEDULER)
 *    CONTEXT의 레지스터 순서는 ISR.asm과 SwitchContext()가 스택에 쌓는 순서와 같아야 한다
 *    TCB의 앞쪽 배치(특히 16바이트로 정렬한 vqwFPUContext)는 어셈블리 코드가 기대하므로 순서를 바꾸면 안 된다
 */

#ifndef __TASK_H__
#define __TASK_H__

#include "Types.h"
#include "List.h"
#include "Synchronization.h"

////////////////////////////////////////////////////////////////////////////////
//
// 매크로
//
////////////////////////////////////////////////////////////////////////////////
// SS, RSP, RFLAGS, CS, RIP + ISR에서 저장하는 19개의 레지스터
#define TASK_REGISTERCOUNT     ( 5 + 19 )
#define TASK_REGISTERSIZE       8

// Context 자료구조의 레지스터 오프셋
#define TASK_GSOFFSET           0
#define TASK_FSOFFSET           1
#define TASK_ESOFFSET           2
#define TASK_DSOFFSET           3
#define TASK_R15OFFSET          4
#define TASK_R14OFFSET          5
#define TASK_R13OFFSET          6
#define TASK_R12OFFSET          7
#define TASK_R11OFFSET          8
#define TASK_R10OFFSET          9
#define TASK_R9OFFSET           10
#define TASK_R8OFFSET           11
#define TASK_RSIOFFSET          12
#define TASK_RDIOFFSET          13
#define TASK_RDXOFFSET          14
#define TASK_RCXOFFSET          15
#define TASK_RBXOFFSET          16
#define TASK_RAXOFFSET          17
#define TASK_RBPOFFSET          18
#define TASK_RIPOFFSET          19
#define TASK_CSOFFSET           20
#define TASK_RFLAGSOFFSET       21
#define TASK_RSPOFFSET          22
#define TASK_SSOFFSET           23

// 태스크 풀의 어드레스 (2048 코어 + 애플리케이션 동시 실행을 위해 4096 TCB 지원)
#define TASK_TCBPOOLADDRESS     0xD00000
#define TASK_MAXCOUNT           4096

// 스택 풀과 스택의 크기
#define TASK_STACKPOOLADDRESS   ( TASK_TCBPOOLADDRESS + sizeof( TCB ) * TASK_MAXCOUNT )
// 스택의 기본 크기를 64Kbyte로 변경
#define TASK_STACKSIZE          ( 128 * 1024 )

// 유효하지 않은 태스크 ID
#define TASK_INVALIDID          0xFFFFFFFFFFFFFFFF

// 태스크가 최대로 쓸 수 있는 프로세서 시간(5 ms)
#define TASK_PROCESSORTIME      5

// 준비 리스트의 수
#define TASK_MAXREADYLISTCOUNT  5

// 태스크의 우선 순위
#define TASK_FLAGS_HIGHEST            0
#define TASK_FLAGS_HIGH               1
#define TASK_FLAGS_MEDIUM             2
#define TASK_FLAGS_LOW                3
#define TASK_FLAGS_LOWEST             4
#define TASK_FLAGS_WAIT               0xFF          

// 태스크의 플래그
#define TASK_FLAGS_ENDTASK            0x8000000000000000
#define TASK_FLAGS_SYSTEM             0x4000000000000000
#define TASK_FLAGS_PROCESS            0x2000000000000000
#define TASK_FLAGS_THREAD             0x1000000000000000
#define TASK_FLAGS_IDLE               0x0800000000000000
#define TASK_FLAGS_USERLEVEL          0x0400000000000000

// 함수 매크로
// [비트] 플래그의 맨 아래 바이트가 우선순위다
#define GETPRIORITY( x )            ( ( x ) & 0xFF )
// [비트] 맨 아래 바이트를 지우고 새 우선순위를 넣는다
#define SETPRIORITY( x, priority )  ( ( x ) = ( ( x ) & 0xFFFFFFFFFFFFFF00 ) | \
        ( priority ) )
// [비트] 태스크 ID의 아래 32비트가 TCB 번호다
#define GETTCBOFFSET( x )           ( ( x ) & 0xFFFFFFFF )

// 자식 스레드 링크에 연결된 stThreadLink 정보에서 태스크 자료구조(TCB) 위치를 
// 계산하여 반환하는 매크로
#define GETTCBFROMTHREADLINK( x )   ( TCB* ) ( ( QWORD ) ( x ) - offsetof( TCB, \
                                      stThreadLink ) )

// 프로세서 친화도 필드에 아래의 값이 설정되면, 해당 태스크는 특별한 요구사항이 없는 
// 것으로 판단하고 태스크 부하 분산 수행 (최대 2048 코어용 16비트 상수)
#define TASK_LOADBALANCINGID    0xFFFF

////////////////////////////////////////////////////////////////////////////////
//
// 구조체
//
////////////////////////////////////////////////////////////////////////////////
// 1바이트로 정렬
#pragma pack( push, 1 )

// 콘텍스트에 관련된 자료구조
typedef struct kContextStruct
{
    QWORD vqRegister[ TASK_REGISTERCOUNT ];
} CONTEXT;

// 태스크(프로세스 및 스레드)의 상태를 관리하는 자료구조
// FPU 콘텍스트가 추가되었기 때문에 자료구조의 크기가 16의 배수로 정렬되어야 함
typedef struct kTaskControlBlockStruct
{
    // 다음 데이터의 위치와 ID
    LISTLINK stLink;
    
    // 플래그
    QWORD qwFlags;
    
    // 프로세스 메모리 영역의 시작과 크기
    void* pvMemoryAddress;
    QWORD qwMemorySize;

    //==========================================================================
    // 이하 스레드 정보
    //==========================================================================
    // 자식 스레드의 위치와 ID
    LISTLINK stThreadLink;
    
    // 부모 프로세스의 ID
    QWORD qwParentProcessID;
    
    // FPU 콘텍스트는 16의 배수로 정렬되어야 하므로, 앞으로 추가할 데이터는 현재 라인
    // 아래에 추가해야 함
    QWORD vqwFPUContext[ 512 / 8 ]; 

    // 자식 스레드의 리스트
    LIST stChildThreadList;

    // 콘텍스트와 스택
    CONTEXT stContext;
    void* pvStackAddress;
    QWORD qwStackSize;
    
    // FPU 사용 여부
    BOOL bFPUUsed;
    
    // 프로세서 친화도(Affinity) — 2048 코어 지원을 위해 WORD 사용
    WORD bAffinity; 
    
    // 현재 태스크를 수행하는 코어의 순차 논리 인덱스 (0..2047)
    WORD bAPICID;

    // Windows x64 TEB / IA32_GS_BASE (0이면 비활성, 16바이트 정렬 유지)
    QWORD qwGSBase;
    // 32비트 프로그램의 TEB(FS:[0]) 주소. 0이면 32비트 프로그램의 스레드가 아니다
    QWORD qwFSBase;
    // Sleep() 중이면 깨어날 틱. 스케줄러는 그 전까지 이 태스크를 고르지 않는다
    QWORD qwWakeTick;

    // 이 태스크가 쥐고 있는 뮤텍스의 수. 0이 아닐 때 종료하면 그 뮤텍스가 영원히 잠긴다
    volatile DWORD dwHeldLocks;
    // 다른 태스크가 종료를 요청했음. 스케줄러가 뮤텍스를 쥐고 있지 않은 때에 종료한다
    volatile DWORD dwEndWanted;
    QWORD qwReserved;

    // TCB 전체를 16바이트 배수로 맞추기 위한 패딩
    char vcPadding[ 15 ];
} TCB;

// TCB 풀의 상태를 관리하는 자료구조
typedef struct kTCBPoolManagerStruct
{
    // 자료구조 동기화를 위한 스핀락
    SPINLOCK stSpinLock;
    
    // 태스크 풀에 대한 정보
    TCB* pstStartAddress;
    int iMaxCount;
    int iUseCount;
    
    // TCB가 할당된 횟수
    int iAllocatedCount;
} TCBPOOLMANAGER;

// 스케줄러의 상태를 관리하는 자료구조
typedef struct kSchedulerStruct
{
    // 자료구조 동기화를 위한 스핀락
    SPINLOCK stSpinLock;
    
    // 현재 수행 중인 태스크
    TCB* pstRunningTask;
    
    // 현재 수행 중인 태스크가 사용할 수 있는 프로세서 시간
    int iProcessorTime;
    
    // 실행할 태스크가 준비중인 리스트, 태스크의 우선 순위에 따라 구분
    LIST vstReadyList[ TASK_MAXREADYLISTCOUNT ];

    // 종료할 태스크가 대기중인 리스트
    LIST stWaitList;
    
    // 각 우선 순위별로 태스크를 실행한 횟수를 저장하는 자료구조
    int viExecuteCount[ TASK_MAXREADYLISTCOUNT ];

    // 준비 리스트의 태스크가 모두 Sleep() 중이면 가장 먼저 깨어날 틱. 그 전에는 고를 태스크가 없음
    volatile QWORD qwNextWakeTick;
    
    // 프로세서 부하를 계산하기 위한 자료구조
    QWORD qwProcessorLoad;
    
    // 유휴 태스크(Idle Task)에서 사용한 프로세서 시간
    QWORD qwSpendProcessorTimeInIdleTask;
    
    // 마지막으로 FPU를 사용한 태스크의 ID
    QWORD qwLastFPUUsedTaskID;
    
    // 부하 분산 기능 사용 여부
    BOOL bUseLoadBalancing;

    // 1ms 타이머 기반 실시간 부하 집계 (Sleep Hlt 포함)
    volatile BYTE bInHltSleep;
    QWORD qwTotalTickWindow;
    QWORD qwIdleTickWindow;
} SCHEDULER;

#pragma pack( pop )

////////////////////////////////////////////////////////////////////////////////
//
// 함수
//
////////////////////////////////////////////////////////////////////////////////
//==============================================================================
//  태스크 풀과 태스크 관련
//==============================================================================
static void InitializeTCBPool( void );
static TCB* AllocateTCB( void );
static void FreeTCB( QWORD qwID );
TCB* CreateTaskWithStack( QWORD qwFlags, void* pvMemoryAddress, QWORD qwMemorySize,
                  QWORD qwEntryPointAddress, WORD bAffinity, QWORD qwStackSize );
TCB* CreateTask( QWORD qwFlags, void* pvMemoryAddress, QWORD qwMemorySize, 
                  QWORD qwEntryPointAddress, WORD bAffinity );
static void SetUpTask( TCB* pstTCB, QWORD qwFlags, QWORD qwEntryPointAddress,
        void* pvStackAddress, QWORD qwStackSize );

//==============================================================================
//  스케줄러 관련
//==============================================================================
void InitializeScheduler( void );
void SetRunningTask( WORD bAPICID, TCB* pstTask );
TCB* GetRunningTask( WORD bAPICID );
static TCB* GetNextTaskToRun( WORD bAPICID );
static BOOL AddTaskToReadyList( WORD bAPICID, TCB* pstTask );
BOOL Schedule( void );
BOOL ScheduleInInterrupt( void );
void DecreaseProcessorTime( WORD bAPICID );
BOOL IsProcessorTimeExpired( WORD bAPICID );
void SetProcessorHltSleepState( WORD bAPICID, BOOL bSleeping );
void AccountProcessorLoadTick( WORD bAPICID );
static TCB* RemoveTaskFromReadyList( WORD bAPICID, QWORD qwTaskID );
static BOOL FindSchedulerOfTaskAndLock( QWORD qwTaskID, WORD* pbAPICID );
BOOL ChangePriority( QWORD qwID, BYTE bPriority );
BOOL EndTask( QWORD qwTaskID );
BOOL EndTaskSafely( QWORD qwTaskID );
void WaitForTaskOffCPU( QWORD qwTaskID );
void ExitTask( void );
int GetReadyTaskCount( WORD bAPICID );
int GetTaskCount( WORD bAPICID );
TCB* GetTCBInTCBPool( int iOffset );
BOOL IsTaskExist( QWORD qwID );
QWORD GetProcessorLoad( WORD bAPICID );
static TCB* GetProcessByThread( TCB* pstThread );
void AddTaskToSchedulerWithLoadBalancing( TCB* pstTask );
static WORD FindSchedulerOfMinumumTaskCount( const TCB* pstTask );
void SetTaskLoadBalancing( WORD bAPICID, BOOL bUseLoadBalancing );
BOOL ChangeProcessorAffinity( QWORD qwTaskID, WORD bAffinity );

//==============================================================================
//  유휴 태스크 관련
//==============================================================================
void IdleTask( void );

//==============================================================================
//  FPU 관련
//==============================================================================
QWORD GetLastFPUUsedTaskID( WORD bAPICID );
void SetLastFPUUsedTaskID( WORD bAPICID, QWORD qwTaskID );

#endif /*__TASK_H__*/
