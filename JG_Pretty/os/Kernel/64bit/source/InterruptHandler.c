
#include "InterruptHandler.h"
#include "PIC.h"
#include "Keyboard.h"
#include "Console.h"
#include "Utility.h"
#include "Task.h"
#include "Descriptor.h"
#include "AssemblyUtility.h"
#include "HardDisk.h"
#include "Mouse.h"
#include "DebugLog.h"
#include "DriverKernel.h"
#include "CrashDump.h"
#include "WIN32/PELoader.h"
#include "WIN32/WoW64.h"

// 인터럽트 핸들러 자료구조
static INTERRUPTMANAGER gs_stInterruptManager;

/**
 *  인터럽트 자료구조 초기화
 */
void InitializeHandler( void )
{
    MemSet( &gs_stInterruptManager, 0, sizeof( gs_stInterruptManager ) );
}

/**
 *  인터럽트 처리 모드를 설정
 */
void SetSymmetricIOMode( BOOL bSymmetricIOMode )
{
    gs_stInterruptManager.bSymmetricIOMode = bSymmetricIOMode;
}

/**
 *  인터럽트 부하 분산 기능을 사용할지 여부를 설정
 */
void SetInterruptLoadBalancing( BOOL bUseLoadBalancing )
{
    gs_stInterruptManager.bUseLoadBalancing = bUseLoadBalancing;
}

/**
 *  코어 별 인터럽트 처리 횟수를 증가
 */
void IncreaseInterruptCount( int iIRQ )
{
    // 코어의 인터럽트 카운트를 증가
    gs_stInterruptManager.vvqwCoreInterruptCount[ GetAPICID() ][ iIRQ ]++;
}

/**
 *  현재 인터럽트 모드에 맞추어 EOI를 전송
 */
void SendEOI( int iIRQ )
{
    // 대칭 I/O 모드가 아니면 PIC 모드이므로, PIC 컨트롤러로 EOI를 전송해야 함
    if( gs_stInterruptManager.bSymmetricIOMode == FALSE )
    {
        SendEOIToPIC( iIRQ );
    }
    // 대칭 I/O 모드이면 로컬 APIC로 EOI를 전송해야 함
    else
    {
        SendEOIToLocalAPIC();
    }
}

/**
 *  인터럽트 핸들러 자료구조를 반환
 */
INTERRUPTMANAGER* kGetInterruptManager( void )
{
    return &gs_stInterruptManager;
}

/**
 *  인터럽트 부하 분산(Interrupt Load Balancing) 처리
 */
void ProcessLoadBalancing( int iIRQ )
{
    QWORD qwMinCount = 0xFFFFFFFFFFFFFFFF;
    int iMinCountCoreIndex;
    int iCoreCount;
    int i;
    BOOL bResetCount = FALSE;
    WORD bAPICID;
    
    bAPICID = GetAPICID();

    // 부하 분산 기능이 꺼져 있거나, 부하 분산을 처리할 시점이 아니면 할 필요가 없음
    if( ( gs_stInterruptManager.vvqwCoreInterruptCount[ bAPICID ][ iIRQ ] == 0 ) ||
        ( ( gs_stInterruptManager.vvqwCoreInterruptCount[ bAPICID ][ iIRQ ] % 
            INTERRUPT_LOADBALANCINGDIVIDOR ) != 0 ) ||
        ( gs_stInterruptManager.bUseLoadBalancing == FALSE ) )
    {
        return ;
    }
    
    // 실제로 부팅된 온라인 코어 중 레거시 8비트 I/O APIC 물리 목적지(하드웨어 APIC ID < 255)로
    // 전달 가능한 코어만 대상으로 부하 분산 수행 (2048코어/비연속 APIC ID 환경 모두 안전)
    iMinCountCoreIndex = ( int ) bAPICID;
    for( i = 0 ; i < MAXPROCESSORCOUNT ; i++ )
    {
        if( IsOnlineAPICID( ( WORD ) i ) == FALSE )
        {
            continue;
        }
        if( GetHardwareAPICIDOfCore( ( WORD ) i ) >= 255U )
        {
            continue;
        }
        if( ( gs_stInterruptManager.vvqwCoreInterruptCount[ i ][ iIRQ ] <
                qwMinCount ) )
        {
            qwMinCount = gs_stInterruptManager.vvqwCoreInterruptCount[ i ][ iIRQ ];
            iMinCountCoreIndex = i;
        }
        // 전체 카운트가 거의 최대 값에 근접했다면 나중에 카운트를 모두 0으로 설정
        else if( gs_stInterruptManager.vvqwCoreInterruptCount[ i ][ iIRQ ] >=
            0xFFFFFFFFFFFFFFFE )
        {
            bResetCount = TRUE;
        }
    }
    
    // 선택된 논리 코어의 실제 하드웨어 APIC ID로 I/O APIC 리다이렉션 설정
    {
        DWORD dwTargetHwAPIC = GetHardwareAPICIDOfCore( ( WORD ) iMinCountCoreIndex );
        if( dwTargetHwAPIC < 255U )
        {
            RoutingIRQToAPICID( iIRQ, ( BYTE ) dwTargetHwAPIC );
        }
    }
    
    // 처리한 코어의 카운트가 최댓값에 근접했다면 전체 카운트를 다시 0에서 시작하도록
    // 변경
    if( bResetCount == TRUE )
    {
        for( i = 0 ; i < MAXPROCESSORCOUNT ; i++ )
        {
            gs_stInterruptManager.vvqwCoreInterruptCount[ i ][ iIRQ ] = 0;
        }
    }
}

static const char* GetExceptionName( int iVectorNumber )
{
    static const char* const kNames[ 21 ] = {
        "DE:DivideError", "DB:Debug", "NMI", "BP:Breakpoint", "OF:Overflow",
        "BR:BoundRange", "UD:InvalidOpcode", "NM:DeviceNotAvail", "DF:DoubleFault",
        "CSO:CoprocOverrun", "TS:InvalidTSS", "NP:SegNotPresent", "SS:StackFault",
        "GP:GeneralProt", "PF:PageFault", "RES15", "MF:FPUError",
        "AC:AlignCheck", "MC:MachineCheck", "XM:SIMDError", "ETC:Reserved"
    };
    if( iVectorNumber >= 0 && iVectorNumber <= 20 )
        return kNames[ iVectorNumber ];
    return "UNKNOWN";
}

/**
 *  공통으로 사용하는 예외 핸들러
 */
void CommonExceptionHandler( int iVectorNumber, QWORD qwErrorCode, QWORD* pqwFrame )
{
    char vcBuffer[ 128 ];
    CRASH_REGS stRegs;
    WORD bAPICID;
    TCB* pstTask;
    QWORD qwTaskID = TASK_INVALIDID;
    QWORD qwStackLow = 0, qwStackHigh = 0;
    const char* pcName = GetExceptionName( iVectorNumber );
    BOOL bAppCrash;

    MemSet( &stRegs, 0, sizeof( stRegs ) );
    CrashDump_ReadRegs( &stRegs, iVectorNumber, pqwFrame );

    // 32비트 Windows 프로그램이 스스로 처리하는 예외 (SEH)
    if( WoW64_HandleTrap( iVectorNumber, qwErrorCode, &stRegs,
                          pqwFrame + ( ( iVectorNumber == 8 || ( iVectorNumber >= 10 && iVectorNumber <= 14 ) ||
                                         iVectorNumber == 17 ) ? 2 : 1 ) ) == TRUE )
    {
        return;
    }

    // 현재 예외가 발생한 코어를 반환
    bAPICID = GetAPICID();

    // 예외를 기록하는 중에 같은 코어에서 또 예외가 나면 짧게만 남기고 멈춘다
    if( CrashDump_Enter( bAPICID ) == FALSE )
    {
        static volatile BYTE s_bNestedSaved = 0;
        CrashDump_ReportNested( iVectorNumber, qwErrorCode, &stRegs, bAPICID );
        // 저장하다가 또 예외가 나면 다시 저장하지 않는다
        if( __atomic_exchange_n( &s_bNestedSaved, 1, __ATOMIC_ACQ_REL ) == 0 )
        {
            DebugLog_EmergencyFlushFromException();
        }
        while( 1 )
        {
            __asm__ volatile( "hlt" );
        }
    }

    // 현재 코어에서 실행 중인 태스크를 반환
    pstTask = GetRunningTask( bAPICID );
    if( pstTask != NULL )
    {
        qwTaskID = pstTask->stLink.qwID;
        qwStackLow = ( QWORD ) pstTask->pvStackAddress;
        qwStackHigh = qwStackLow + pstTask->qwStackSize;
    }

    // Windows 앱의 코드에서 난 예외이면 앱만 종료하고 OS는 계속 실행한다
    bAppCrash = Win32_CanRecoverCrash( iVectorNumber, &stRegs );
    CrashDump_Report( iVectorNumber, pcName, qwErrorCode, &stRegs, bAPICID, qwTaskID,
                      qwStackLow, qwStackHigh, bAppCrash );
    if( bAppCrash )
    {
        BOOL bHasErrCode = ( iVectorNumber == 8 || ( iVectorNumber >= 10 && iVectorNumber <= 14 ) ||
                             iVectorNumber == 17 );
        // 인터럽트 프레임(RIP, CS, RFLAGS, RSP, SS)을 고쳐 종료 함수로 돌아가게 한다
        Win32_RedirectToCrashExit( iVectorNumber, &stRegs, pqwFrame + ( bHasErrCode ? 2 : 1 ), qwStackHigh );
        CrashDump_Leave( bAPICID );
        return;
    }

    // USB JGOSDBG.LOG에 바로 기록하고 결과를 화면에 표시
    DebugLog_EmergencyFlushFromException();

    // 텍스트 모드용 레거시 출력도 유지
    PrintStringXY( 0, 0, "====================================================" );
    PrintStringXY( 0, 1, "                 Exception Occur~!!!!               " );
    SPrintf( vcBuffer,   "     Vector:%d(%s) Core:0x%X Err:0x%X",
            iVectorNumber, pcName, bAPICID, qwErrorCode );
    PrintStringXY( 0, 2, vcBuffer );
    SPrintf( vcBuffer,   "     Task:0x%Q RIP:0x%Q CR2:0x%Q", qwTaskID, stRegs.rip, stRegs.cr2 );
    PrintStringXY( 0, 3, vcBuffer );
    PrintStringXY( 0, 4, "====================================================" );

    // 유저 레벨 태스크의 경우는 무한 루프를 수행하지 않고 태스크를 종료시키고 다른
    // 태스크로 전환
    if( pstTask != NULL && ( pstTask->qwFlags & TASK_FLAGS_USERLEVEL ) )
    {
        CrashDump_Leave( bAPICID );
        EndTask( pstTask->stLink.qwID );
        while( 1 )
        {
            ;
        }
    }
    else
    {
        while( 1 )
        {
            __asm__ volatile( "hlt" );
        }
    }
}


/**
 *  공통으로 사용하는 인터럽트 핸들러 
 */
void CommonInterruptHandler( int iVectorNumber )
{
    char vcBuffer[] = "[INT:  , ]";
    static int g_iCommonInterruptCount = 0;
    int iIRQ;

    //=========================================================================
    // 인터럽트가 발생했음을 알리려고 메시지를 출력하는 부분
    // 인터럽트 벡터를 화면 오른쪽 위에 2자리 정수로 출력
    vcBuffer[ 5 ] = '0' + iVectorNumber / 10;
    vcBuffer[ 6 ] = '0' + iVectorNumber % 10;
    // 발생한 횟수 출력
    vcBuffer[ 8 ] = '0' + g_iCommonInterruptCount;
    g_iCommonInterruptCount = ( g_iCommonInterruptCount + 1 ) % 10;
    PrintStringXY( 70, 0, vcBuffer );
    //=========================================================================
    
    // 인터럽트 벡터에서 IRQ 번호 추출
    iIRQ = iVectorNumber - PIC_IRQSTARTVECTOR;

    irq_handler(iIRQ);

    // EOI 전송
    SendEOI( iIRQ );
    
    // 인터럽트 발생 횟수를 업데이트
    IncreaseInterruptCount( iIRQ );
    
    // 부하 분산(Load Balancing) 처리
    ProcessLoadBalancing( iIRQ );
}

/**
 *  키보드 인터럽트의 핸들러
 */
void KeyboardHandler( int iVectorNumber )
{
    BYTE bTemp;
    int iIRQ;
    int iDrainCount = 0;

    // 8042 출력 버퍼(포트 0x60)에 쌓인 키보드/마우스 바이트를 한 번의 IRQ에서 모두 배출
    while( IsOutputBufferFull() == TRUE && iDrainCount < 32 )
    {
        iDrainCount++;
        // 마우스 데이터가 아니면 키 큐에 삽입
        if( IsMouseDataInOutputBuffer() == FALSE )
        {
            bTemp = GetKeyboardScanCode();
            ConvertScanCodeAndPutQueue( bTemp );
        }
        // 마우스 데이터이면 마우스 큐에 삽입
        else
        {
            bTemp = GetKeyboardScanCode();
            AccumulateMouseDataAndPutQueue( bTemp );
        }
    }
    
    // 인터럽트 벡터에서 IRQ 번호 추출
    iIRQ = iVectorNumber - PIC_IRQSTARTVECTOR;

    // EOI 전송
    SendEOI( iIRQ );
    
    // 인터럽트 발생 횟수를 업데이트
    IncreaseInterruptCount( iIRQ );
    
    // 부하 분산(Load Balancing) 처리
    ProcessLoadBalancing( iIRQ );
}

/**
 *  타이머 인터럽트의 핸들러
 */
static WORD gs_bTimerBootstrapAPICID;

void SetTimerBootstrapAPICID( WORD wCoreIndex )
{
    gs_bTimerBootstrapAPICID = wCoreIndex;
}

void TimerHandler( int iVectorNumber, QWORD* pqwFrame )
{
    char vcBuffer[] = "[INT:  , ]";
    static int g_iTimerInterruptCount = 0;
    int iIRQ;
    WORD bCurrentAPICID;
    QWORD qwRIP = 0, qwRFLAGS = 0, qwRSP = 0;

    if( pqwFrame != NULL )
    {
        qwRIP    = pqwFrame[ 1 ];
        qwRFLAGS = pqwFrame[ 3 ];
        qwRSP    = pqwFrame[ 4 ];
    }

    //=========================================================================
    // 인터럽트가 발생했음을 알리려고 메시지를 출력하는 부분
    // 인터럽트 벡터를 화면 오른쪽 위에 2자리 정수로 출력
    vcBuffer[ 5 ] = '0' + iVectorNumber / 10;
    vcBuffer[ 6 ] = '0' + iVectorNumber % 10;
    // 발생한 횟수 출력
    vcBuffer[ 8 ] = '0' + g_iTimerInterruptCount;
    g_iTimerInterruptCount = ( g_iTimerInterruptCount + 1 ) % 10;
    PrintStringXY( 70, 0, vcBuffer );
    //=========================================================================
    
    // 인터럽트 벡터에서 IRQ 번호 추출
    iIRQ = iVectorNumber - PIC_IRQSTARTVECTOR;

    // EOI 전송
    SendEOI( iIRQ );
    
    // 인터럽트 발생 횟수를 업데이트
    IncreaseInterruptCount( iIRQ );

    // IRQ 0 인터럽트 처리는 Bootstrap Processor만 처리
    bCurrentAPICID = GetAPICID();
    if( bCurrentAPICID == gs_bTimerBootstrapAPICID )
    {
        // 타이머 발생 횟수를 증가
        g_qwTickCount++;
        DriverNtos_Tick();
    }

    // 코어별 실시간 CPU 부하(Idle/Hlt 포함) 집계
    AccountProcessorLoadTick( bCurrentAPICID );

    // 멀티코어 행(Hang) 워치독 및 코어별 최신 RIP/Task 스냅샷 기록
    {
        TCB* pstCurTask = GetRunningTask( bCurrentAPICID );
        QWORD qwCurTaskID = pstCurTask ? pstCurTask->stLink.qwID : TASK_INVALIDID;
        DebugLog_OnTimerTick( bCurrentAPICID, qwRIP, qwRSP, qwRFLAGS, qwCurTaskID );
    }

    // 태스크가 사용한 프로세서의 시간을 줄임
    DecreaseProcessorTime( bCurrentAPICID );
    // 프로세서가 사용할 수 있는 시간을 다 썼다면 태스크 전환 수행
    if( IsProcessorTimeExpired( bCurrentAPICID ) == TRUE )
    {
        ScheduleInInterrupt();
    }
}

/**
 *  Device Not Available 예외의 핸들러
 */
void DeviceNotAvailableHandler( int iVectorNumber )
{
    TCB* pstFPUTask, * pstCurrentTask;
    QWORD qwLastFPUTaskID;
    WORD bCurrentAPICID;

    //=========================================================================
    // FPU 예외가 발생했음을 알리려고 메시지를 출력하는 부분
    char vcBuffer[] = "[EXC:  , ]";
    static int g_iFPUInterruptCount = 0;

    // 예외 벡터를 화면 오른쪽 위에 2자리 정수로 출력
    vcBuffer[ 5 ] = '0' + iVectorNumber / 10;
    vcBuffer[ 6 ] = '0' + iVectorNumber % 10;
    // 발생한 횟수 출력
    vcBuffer[ 8 ] = '0' + g_iFPUInterruptCount;
    g_iFPUInterruptCount = ( g_iFPUInterruptCount + 1 ) % 10;  PrintStringXY( 0, 0, vcBuffer );
    //=========================================================================
    
    // 현재 코어의 로컬 APIC ID를 확인
    bCurrentAPICID = GetAPICID();
    
    // CR0 컨트롤 레지스터의 TS 비트를 0으로 설정
    ClearTS();

    // 이전에 FPU를 사용한 태스크가 있는지 확인하여, 있다면 FPU의 상태를 태스크에 저장
    qwLastFPUTaskID = GetLastFPUUsedTaskID( bCurrentAPICID );
    pstCurrentTask = GetRunningTask( bCurrentAPICID );
    
    // 이전에 FPU를 사용한 것이 자신이면 아무것도 안 함
    if( qwLastFPUTaskID == pstCurrentTask->stLink.qwID )
    {
        return ;
    }
    // FPU를 사용한 태스크가 있으면 FPU 상태를 저장
    else if( qwLastFPUTaskID != TASK_INVALIDID )
    {
        pstFPUTask = GetTCBInTCBPool( GETTCBOFFSET( qwLastFPUTaskID ) );
        if( ( pstFPUTask != NULL ) && ( pstFPUTask->stLink.qwID == qwLastFPUTaskID ) )
        {
            SaveFPUContext( pstFPUTask->vqwFPUContext );
        }
    }
    
    // 현재 태스크가 FPU를 사용한 적이 있는 지 확인하여 FPU를 사용한 적이 없다면 
    // 초기화하고, 사용한적이 있다면 저장된 FPU 콘텍스트를 복원
    if( pstCurrentTask->bFPUUsed == FALSE )
    {
        InitializeFPU();
        pstCurrentTask->bFPUUsed = TRUE;
    }
    else
    {
        LoadFPUContext( pstCurrentTask->vqwFPUContext );
    }
    
    // FPU를 사용한 태스크 ID를 현재 태스크로 변경
    SetLastFPUUsedTaskID( bCurrentAPICID, pstCurrentTask->stLink.qwID );
}

/**
 *  하드 디스크에서 발생하는 인터럽트의 핸들러
 */
void HDDHandler( int iVectorNumber )
{
    char vcBuffer[] = "[INT:  , ]";
    static int g_iHDDInterruptCount = 0;
    BYTE bTemp;
    int iIRQ;

    //=========================================================================
    // 인터럽트가 발생했음을 알리려고 메시지를 출력하는 부분
    // 인터럽트 벡터를 화면 왼쪽 위에 2자리 정수로 출력
    vcBuffer[ 5 ] = '0' + iVectorNumber / 10;
    vcBuffer[ 6 ] = '0' + iVectorNumber % 10;
    // 발생한 횟수 출력
    vcBuffer[ 8 ] = '0' + g_iHDDInterruptCount;
    g_iHDDInterruptCount = ( g_iHDDInterruptCount + 1 ) % 10;
    // 왼쪽 위에 있는 메시지와 겹치지 않도록 (10, 0)에 출력
    PrintStringXY( 10, 0, vcBuffer );
    //=========================================================================

    // 첫 번째 PATA 포트의 인터럽트 발생 여부를 TRUE로 설정
    SetHDDInterruptFlag( TRUE, TRUE );
    
    // 인터럽트 벡터에서 IRQ 번호 추출
    iIRQ = iVectorNumber - PIC_IRQSTARTVECTOR;

    // EOI 전송
    SendEOI( iIRQ );
    
    // 인터럽트 발생 횟수를 업데이트
    IncreaseInterruptCount( iIRQ );
    
    // 부하 분산(Load Balancing) 처리
    ProcessLoadBalancing( iIRQ );
}

/**
 *  마우스 인터럽트의 핸들러
 */
void MouseHandler( int iVectorNumber )
{
    char vcBuffer[] = "[INT:  , ]";
    static int g_iMouseInterruptCount = 0;
    BYTE bTemp;
    int iIRQ;
    
    //=========================================================================
    // 인터럽트가 발생했음을 알리려고 메시지를 출력하는 부분
    // 인터럽트 벡터를 화면 왼쪽 위에 2자리 정수로 출력
    vcBuffer[ 5 ] = '0' + iVectorNumber / 10;
    vcBuffer[ 6 ] = '0' + iVectorNumber % 10;
    // 발생한 횟수 출력
    vcBuffer[ 8 ] = '0' + g_iMouseInterruptCount;
    g_iMouseInterruptCount = ( g_iMouseInterruptCount + 1 ) % 10;
    PrintStringXY( 0, 0, vcBuffer );
    //=========================================================================

    // 출력 버퍼(포트 0x60)에 수신된 데이터가 있는지 여부를 확인하여 읽은 데이터를 
    // 키 큐 또는 마우스 큐에 삽입
    if( IsOutputBufferFull() == TRUE )
    {
        // 마우스 데이터가 아니면 키 큐에 삽입
        if( IsMouseDataInOutputBuffer() == FALSE )
        {
            // 출력 버퍼(포트 0x60)에서 키 스캔 코드를 읽는 용도의 함수지만 키보드와 마우스
            // 데이터는 출력 버퍼를 공통으로 사용하므로 마우스 데이터를 읽는데도 사용 가능
            bTemp = GetKeyboardScanCode();
            // 키 큐에 삽입
            ConvertScanCodeAndPutQueue( bTemp );
        }
        // 마우스 데이터이면 마우스 큐에 삽입
        else
        {
            // 출력 버퍼(포트 0x60)에서 키 스캔 코드를 읽는 용도의 함수지만 키보드와 마우스
            // 데이터는 출력 버퍼를 공통으로 사용하므로 마우스 데이터를 읽는데도 사용 가능
            bTemp = GetKeyboardScanCode();
            // 마우스 큐에 삽입
            AccumulateMouseDataAndPutQueue( bTemp );
        } 
    }
    
    // 인터럽트 벡터에서 IRQ 번호 추출
    iIRQ = iVectorNumber - PIC_IRQSTARTVECTOR;

    // EOI 전송
    SendEOI( iIRQ );
    
    // 인터럽트 발생 횟수를 업데이트
    IncreaseInterruptCount( iIRQ );
    
    // 부하 분산(Load Balancing) 처리
    ProcessLoadBalancing( iIRQ );
}

