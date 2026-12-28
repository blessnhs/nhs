/**
 *  file    Descriptor.c
 *  date    2009/01/16
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   GDT 및 IDT에 관련된 각종 디스크립터에 대한 파일
 */
/**
 *  파일 : Descriptor.c
 *
 *  전체 기능 : CPU가 쓰는 세 가지 표(GDT, TSS, IDT)를 메모리에 만드는 파일
 *      - GDT : 세그먼트의 종류와 권한. 64비트에서는 주소 범위보다 권한과 모드(64비트/32비트)를 정하는 데 쓴다
 *      - TSS : 인터럽트가 났을 때 쓸 스택(IST)의 주소. 코어마다 하나씩 있다
 *      - IDT : 벡터 번호마다 실행할 ISR의 주소
 *
 *    메모리 배치 : 0x142000부터 GDTR, GDT, TSS(코어 수만큼), IDTR, IDT가 이어진다 (Descriptor.h)
 *
 *    GDT 셀렉터
 *      0x08 커널 코드   0x10 커널 데이터   0x18 유저 데이터   0x20 유저 코드
 *      0x28 32비트 코드 0x30 32비트 데이터 0x38 32비트 FS(TEB) 0x40부터 코어별 TSS (16바이트씩)
 *
 *  이 파일을 쓰는 곳 : Task.c, Main.c, WIN32/WoW64.c, MultiProcessor.c
 */

#include "Descriptor.h"
#include "Utility.h"
#include "ISR.h"
#include "MultiProcessor.h"
#include "AssemblyUtility.h"

//==============================================================================
//  GDT 및 TSS
//==============================================================================

/**
 *  GDT 테이블을 초기화
 *
 *  기능   : GDTR 구조체와 GDT 항목을 채우고 코어 수만큼 TSS 디스크립터와 TSS를 만든다. CPU에 등록하는 일은
 *           LoadGDTR(), LoadTR()이 따로 한다. BSP가 한 번만 만들고 AP는 같은 표를 등록만 한다
 *  입력   : 없음
 *  출력   : 0x142000부터 - GDTR, GDT, TSS
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitializeGDTTableAndTSS()
 *  호출하는 곳 : Main()
 *  호출하는 함수 : SetGDTEntry8(), SetGDTEntry16(), InitializeTSSSegment()
 */
void InitializeGDTTableAndTSS( void )
{
    GDTR* pstGDTR;
    GDTENTRY8* pstEntry;
    TSSSEGMENT* pstTSS;
    int i;
    
    // GDTR 설정
    pstGDTR = ( GDTR* ) GDTR_STARTADDRESS;
    pstEntry = ( GDTENTRY8* ) ( GDTR_STARTADDRESS + sizeof( GDTR ) );
    pstGDTR->wLimit = GDT_TABLESIZE - 1;
    pstGDTR->qwBaseAddress = ( QWORD ) pstEntry;
    
    // TSS 세그먼트 영역 설정, GDT 테이블의 뒤쪽에 위치
    pstTSS = ( TSSSEGMENT* ) ( ( QWORD ) pstEntry + GDT_TABLESIZE );

   // NULL, 커널 코드/데이터, 유저 코드/데이터, TSS를 위해 총 5 + 16개의 세그먼트를 생성
    SetGDTEntry8( &( pstEntry[ 0 ] ), 0, 0, 0, 0, 0 );
    // 커널 레벨 코드/데이터 디스크립터 생성
    SetGDTEntry8( &( pstEntry[ 1 ] ), 0, 0xFFFFF, GDT_FLAGS_UPPER_CODE, 
            GDT_FLAGS_LOWER_KERNELCODE, GDT_TYPE_CODE );
    SetGDTEntry8( &( pstEntry[ 2 ] ), 0, 0xFFFFF, GDT_FLAGS_UPPER_DATA,
            GDT_FLAGS_LOWER_KERNELDATA, GDT_TYPE_DATA );
    // 유저 레벨 코드/데이터 디스크립터 생성
    SetGDTEntry8( &( pstEntry[ 3 ] ), 0, 0xFFFFF, GDT_FLAGS_UPPER_DATA,
            GDT_FLAGS_LOWER_USERDATA, GDT_TYPE_DATA );
    SetGDTEntry8( &( pstEntry[ 4 ] ), 0, 0xFFFFF, GDT_FLAGS_UPPER_CODE, 
            GDT_FLAGS_LOWER_USERCODE, GDT_TYPE_CODE );
    
    // 32-bit x86 Compatibility Mode (WoW64) descriptors at fixed indices 5, 6, 7 (0x28, 0x30, 0x38)
    SetGDTEntry8( &( pstEntry[ 5 ] ), 0, 0xFFFFF,
            // [비트] G(크기를 4KB 단위로)와 DB(32비트 코드)를 함께 켠다
            GDT_FLAGS_UPPER_G | GDT_FLAGS_UPPER_DB,
            GDT_FLAGS_LOWER_KERNELCODE, GDT_TYPE_CODE );
    SetGDTEntry8( &( pstEntry[ 6 ] ), 0, 0xFFFFF,
            // [비트] 데이터 세그먼트도 같은 플래그를 쓴다
            GDT_FLAGS_UPPER_G | GDT_FLAGS_UPPER_DB,
            GDT_FLAGS_LOWER_KERNELDATA, GDT_TYPE_DATA );
    SetGDTEntry8( &( pstEntry[ 7 ] ), 0, 0x00FFF,
            GDT_FLAGS_UPPER_DB,
            GDT_FLAGS_LOWER_KERNELDATA, GDT_TYPE_DATA );

    // 최대 2048개 코어 지원을 위해 인덱스 8(0x40)부터 MAXPROCESSORCOUNT개의 TSS 디스크립터 생성
    int tssBaseIdx = GDT_MAXENTRY8COUNT + GDT_COMPAT32_ENTRYCOUNT;
    for( i = 0 ; i < MAXPROCESSORCOUNT ; i++ )
    {
        // TSS는 16바이트이므로, SetGDTEntry16() 함수 사용
        // pstEntry는 8바이트이므로 2개를 합쳐서 하나로 사용
        // [비트] i번째 TSS는 항목 두 칸(16바이트)을 차지하므로 번호에 2를 곱한다
        SetGDTEntry16( ( GDTENTRY16* ) &( pstEntry[ tssBaseIdx +
                ( i * 2 ) ] ), ( QWORD ) pstTSS + ( ( QWORD ) i * sizeof( TSSSEGMENT ) ),
                sizeof( TSSSEGMENT ) - 1, GDT_FLAGS_UPPER_TSS,
                GDT_FLAGS_LOWER_TSS, GDT_TYPE_TSS );
    }
    
    // TSS 초기화, GDT 이하 영역을 사용함
    InitializeTSSSegment( pstTSS );    
}

/**
 *  이 코어의 FS를 32비트 프로그램 스레드의 TEB로 설정
 *
 *  기능   : 베이스는 GDT가 아니라 MSR에 쓰므로 코어와 스레드마다 다를 수 있다. 인터럽트를 끄고 호출해야 함
 *  입력   : qwBaseAddress (QWORD) - 이 스레드의 TEB 주소
 *  반환   : 없음
 *  주의   : 인터럽트를 끄고 불러야 한다. FS 셀렉터를 넣는 순간 베이스가 0으로 바뀌었다가 WRMSR로 다시 채워진다
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → ScheduleInInterrupt() → LoadCompat32FS()
 *           또는 부트로더 → START → MainForApplicationProcessor() → IdleTask() → Schedule() → LoadCompat32FS()
 *  호출하는 곳 : Schedule(), ScheduleInInterrupt(), wow_set_task_fs()
 *  호출하는 함수 : WriteMSR
 */
void LoadCompat32FS( QWORD qwBaseAddress )
{
    __asm__ volatile( "mov %w0, %%fs" : : "r"( 0x38 ) );
    // [비트] 64비트 주소를 위 32비트(>> 32)와 아래 32비트(& 0xFFFFFFFF)로 나누어 FS_BASE MSR(0xC0000100)에 쓴다
    WriteMSR( 0xC0000100ULL, qwBaseAddress >> 32, qwBaseAddress & 0xFFFFFFFFULL );
}

/**
 *  코어가 인터럽트에서 쓸 스택 정하기
 *
 *  기능   : AP를 깨우기 직전에 그 코어용으로 할당한 스택을 TSS의 IST1 칸에 넣는다
 *  입력   : wCoreIndex (WORD) - 코어 번호. 범위를 벗어나면 아무것도 하지 않는다
 *           qwISTTop (QWORD) - 스택의 맨 위 주소
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode() → StartUpApplicationProcessor() → WakeUpApplicationProcessor() → PrepareApplicationProcessorStacks() → SetCoreISTAddress()
 *  호출하는 곳 : PrepareApplicationProcessorStacks()
 */
void SetCoreISTAddress( WORD wCoreIndex, QWORD qwISTTop )
{
    if( wCoreIndex >= MAXPROCESSORCOUNT )
    {
        return;
    }
    TSSSEGMENT* pstTSS = ( TSSSEGMENT* ) ( GDTR_STARTADDRESS + sizeof( GDTR ) + GDT_TABLESIZE );
    // [비트] 하위 4비트를 지워 16바이트 경계로 내린다. 인터럽트 스택은 16바이트로 정렬되어야 한다
    pstTSS[ wCoreIndex ].qwIST[ 0 ] = qwISTTop & ~0xFULL;
}

/**
 *  코어의 인터럽트 스택 맨 위 주소 얻기
 *
 *  기능   : 스택 넘침을 검사하거나 예외 정보를 출력할 때 쓴다
 *  입력   : wCoreIndex (WORD) - 코어 번호. 범위를 벗어나면 0번 코어로 본다
 *  반환   : QWORD - IST1 스택의 맨 위 주소
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → ScheduleInInterrupt() → GetCoreISTTop()
 *  호출하는 곳 : ScheduleInInterrupt()
 */
QWORD GetCoreISTTop( WORD wCoreIndex )
{
    if( wCoreIndex >= MAXPROCESSORCOUNT )
    {
        wCoreIndex = 0;
    }
    TSSSEGMENT* pstTSS = ( TSSSEGMENT* ) ( GDTR_STARTADDRESS + sizeof( GDTR ) + GDT_TABLESIZE );
    return pstTSS[ wCoreIndex ].qwIST[ 0 ];
}

/**
 *  8바이트 크기의 GDT 엔트리에 값을 설정
 *
 *  기능   : 코드와 데이터 세그먼트 디스크립터를 설정하는데 사용
 *           주소와 크기가 여러 칸으로 나뉘어 있어서(80286 시절의 모양을 지키느라) 비트를 잘라 나누어 넣는다
 *  입력   : pstEntry (GDTENTRY8*) - 값을 넣을 디스크립터의 주소
 *           dwBaseAddress (DWORD) - 세그먼트의 시작 주소. 64비트 코드/데이터에서는 무시된다
 *           dwLimit (DWORD) - 세그먼트 크기 - 1 (G 플래그가 있으면 4KB 단위)
 *           bUpperFlags (BYTE) - 위쪽 플래그 (G = 4KB 단위, L = 64비트 코드, DB = 32비트)
 *           bLowerFlags (BYTE) - 아래쪽 플래그 (P = 있음, DPL = 권한, S = 코드/데이터)
 *           bType (BYTE) - 세그먼트 종류 (코드 0x0A, 데이터 0x02, TSS 0x09)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitializeGDTTableAndTSS() → SetGDTEntry8()
 *  호출하는 곳 : InitializeGDTTableAndTSS()
 */
void SetGDTEntry8( GDTENTRY8* pstEntry, DWORD dwBaseAddress, DWORD dwLimit,
        BYTE bUpperFlags, BYTE bLowerFlags, BYTE bType )
{
    // [비트] 크기의 비트 15~0
    pstEntry->wLowerLimit = dwLimit & 0xFFFF;
    // [비트] 주소의 비트 15~0
    pstEntry->wLowerBaseAddress = dwBaseAddress & 0xFFFF;
    // [비트] 주소의 비트 23~16
    pstEntry->bUpperBaseAddress1 = ( dwBaseAddress >> 16 ) & 0xFF;
    // [비트] 종류(하위 4비트)와 P, DPL, S 플래그(상위 4비트)를 한 바이트로 합친다
    pstEntry->bTypeAndLowerFlag = bLowerFlags | bType;
    // [비트] 크기의 비트 19~16을 하위 4비트에, G, DB, L 플래그를 상위 4비트에 넣는다
    pstEntry->bUpperLimitAndUpperFlag = ( ( dwLimit >> 16 ) & 0xFF ) | 
        bUpperFlags;
    // [비트] 주소의 비트 31~24
    pstEntry->bUpperBaseAddress2 = ( dwBaseAddress >> 24 ) & 0xFF;
}

/**
 *  16바이트 크기의 GDT 엔트리에 값을 설정
 *
 *  기능   : TSS 세그먼트 디스크립터를 설정하는데 사용
 *           64비트 주소를 넣어야 해서 디스크립터 두 칸(16바이트)을 쓴다
 *  입력   : pstEntry (GDTENTRY16*) - 값을 넣을 디스크립터의 주소
 *           qwBaseAddress (QWORD) - TSS의 주소
 *           dwLimit (DWORD) - 세그먼트 크기 - 1 (G 플래그가 있으면 4KB 단위)
 *           bUpperFlags (BYTE) - 위쪽 플래그 (G = 4KB 단위, L = 64비트 코드, DB = 32비트)
 *           bLowerFlags (BYTE) - 아래쪽 플래그 (P = 있음, DPL = 권한, S = 코드/데이터)
 *           bType (BYTE) - 세그먼트 종류 (코드 0x0A, 데이터 0x02, TSS 0x09)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitializeGDTTableAndTSS() → SetGDTEntry16()
 *  호출하는 곳 : InitializeGDTTableAndTSS()
 */
void SetGDTEntry16( GDTENTRY16* pstEntry, QWORD qwBaseAddress, DWORD dwLimit,
        BYTE bUpperFlags, BYTE bLowerFlags, BYTE bType )
{
    // [비트] 크기의 비트 15~0
    pstEntry->wLowerLimit = dwLimit & 0xFFFF;
    // [비트] 주소의 비트 15~0
    pstEntry->wLowerBaseAddress = qwBaseAddress & 0xFFFF;
    // [비트] 주소의 비트 23~16
    pstEntry->bMiddleBaseAddress1 = ( qwBaseAddress >> 16 ) & 0xFF;
    // [비트] 종류와 플래그를 합친다
    pstEntry->bTypeAndLowerFlag = bLowerFlags | bType;
    // [비트] 크기의 비트 19~16과 위쪽 플래그
    pstEntry->bUpperLimitAndUpperFlag = ( ( dwLimit >> 16 ) & 0xFF ) | 
        bUpperFlags;
    // [비트] 주소의 비트 31~24
    pstEntry->bMiddleBaseAddress2 = ( qwBaseAddress >> 24 ) & 0xFF;
    // [비트] 주소의 비트 63~32
    pstEntry->dwUpperBaseAddress = qwBaseAddress >> 32;
    pstEntry->dwReserved = 0;
}

/**
 *  TSS 세그먼트의 정보를 초기화
 *
 *  기능   : 모든 코어의 TSS를 0으로 채우고 IST1을 BSP의 스택으로 넣어 둔다. AP의 스택은 부팅 때 SetCoreISTAddress()가 바꾼다
 *           IO 맵 위치를 0xFFFF로 두면 유저 레벨에서 I/O 포트를 전혀 쓸 수 없다
 *  입력   : 없음
 *  출력   : pstTSS (TSSSEGMENT*) - 코어 수만큼 이어진 TSS의 시작
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitializeGDTTableAndTSS() → InitializeTSSSegment()
 *  호출하는 곳 : InitializeGDTTableAndTSS()
 *  호출하는 함수 : memset()
 */
void InitializeTSSSegment( TSSSEGMENT* pstTSS )
{
    int i;
    
    // 최대 프로세서 또는 코어의 수만큼 루프를 돌면서 생성
    // BSP(코어 0)는 정적 IST(0xC00000..0xD00000) 최상단을 사용하며,
    // AP(코어 1..N-1)는 부팅 직전 동적 할당된 전용 16KB IST1 스택이 SetCoreISTAddress()로 설정됨
    for( i = 0 ; i < MAXPROCESSORCOUNT ; i++ )
    {
        memset( pstTSS, 0, sizeof( TSSSEGMENT ) );
        pstTSS->qwIST[ 0 ] = IST_STARTADDRESS + IST_SIZE;
        pstTSS->wIOMapBaseAddress = 0xFFFF;
        pstTSS++;
    }
}


//==============================================================================
//  IDT
//==============================================================================
/**
 *  IDT 테이블을 초기화
 *
 *  기능   : 0~31번은 예외 ISR, 32~47번은 장치별 ISR, 48~99번은 공통 ISR을 넣는다
 *           모두 커널 코드 세그먼트(0x08)에서 IST1 스택으로, 인터럽트가 꺼진 상태(인터럽트 게이트)로 실행된다
 *  입력   : 없음
 *  출력   : IDTR_STARTADDRESS부터 - IDTR과 IDT 100칸
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitializeIDTTables()
 *  호출하는 곳 : Main()
 *  호출하는 함수 : SetIDTEntry(), ISRDivideError(주소를 넘김), ISRDebug(주소를 넘김), ISRNMI(주소를 넘김), ISRBreakPoint(주소를 넘김), ISROverflow(주소를 넘김), ISRBoundRangeExceeded(주소를 넘김), ISRInvalidOpcode(주소를 넘김), ISRDeviceNotAvailable(주소를 넘김), ISRDoubleFault(주소를 넘김) 외 29개
 */
void InitializeIDTTables( void )
{
    IDTR* pstIDTR;
    IDTENTRY* pstEntry;
    int i;
        
    // IDTR의 시작 어드레스
    pstIDTR = ( IDTR* ) IDTR_STARTADDRESS;
    // IDT 테이블의 정보 생성
    pstEntry = ( IDTENTRY* ) ( IDTR_STARTADDRESS + sizeof( IDTR ) );
    pstIDTR->qwBaseAddress = ( QWORD ) pstEntry;
    pstIDTR->wLimit = IDT_TABLESIZE - 1;
    
    //==========================================================================
    // 예외 ISR 등록
    //==========================================================================
    SetIDTEntry( &( pstEntry[ 0 ] ), ISRDivideError, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 1 ] ), ISRDebug, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 2 ] ), ISRNMI, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 3 ] ), ISRBreakPoint, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 4 ] ), ISROverflow, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 5 ] ), ISRBoundRangeExceeded, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 6 ] ), ISRInvalidOpcode, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 7 ] ), ISRDeviceNotAvailable, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 8 ] ), ISRDoubleFault, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 9 ] ), ISRCoprocessorSegmentOverrun, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 10 ] ), ISRInvalidTSS, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 11 ] ), ISRSegmentNotPresent, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 12 ] ), ISRStackSegmentFault, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 13 ] ), ISRGeneralProtection, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 14 ] ), ISRPageFault, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 15 ] ), ISR15, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 16 ] ), ISRFPUError, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 17 ] ), ISRAlignmentCheck, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 18 ] ), ISRMachineCheck, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 19 ] ), ISRSIMDError, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 20 ] ), ISRETCException, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    
    for( i = 21 ; i < 32 ; i++ )
    {
        SetIDTEntry( &( pstEntry[ i ] ), ISRETCException, 0x08, IDT_FLAGS_IST1,
            IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    }
    //==========================================================================
    // 인터럽트 ISR 등록
    //==========================================================================
    SetIDTEntry( &( pstEntry[ 32 ] ), ISRTimer, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 33 ] ), ISRKeyboard, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 34 ] ), ISRSlavePIC, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 35 ] ), ISRSerial2, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 36 ] ), ISRSerial1, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 37 ] ), ISRParallel2, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 38 ] ), ISRFloppy, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 39 ] ), ISRParallel1, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 40 ] ), ISRRTC, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 41 ] ), ISRReserved, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 42 ] ), ISRNotUsed1, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 43 ] ), ISRNotUsed2, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 44 ] ), ISRMouse, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 45 ] ), ISRCoprocessor, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 46 ] ), ISRHDD1, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    SetIDTEntry( &( pstEntry[ 47 ] ), ISRHDD2, 0x08, IDT_FLAGS_IST1,
        IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );

    for( i = 48 ; i < IDT_MAXENTRYCOUNT ; i++ )
    {
        SetIDTEntry( &( pstEntry[ i ] ), ISRETCInterrupt, 0x08, IDT_FLAGS_IST1,
            IDT_FLAGS_KERNEL, IDT_TYPE_INTERRUPT );
    }
}

/**
 *  IDT 게이트 디스크립터에 값을 설정
 *
 *  입력   : pvHandler (void*) - ISR의 주소
 *           wSelector (WORD) - ISR이 실행될 코드 세그먼트 (0x08)
 *           bIST (BYTE) - 쓸 스택 번호. 0이면 지금 스택, 1이면 TSS의 IST1
 *           bFlags (BYTE) - P(있음)와 DPL(부를 수 있는 권한)
 *           bType (BYTE) - 인터럽트 게이트(0x0E, IF가 꺼진다) 또는 트랩 게이트(0x0F)
 *  출력   : pstEntry (IDTENTRY*) - 채울 IDT 항목
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitializeIDTTables() → SetIDTEntry()
 *  호출하는 곳 : InitializeIDTTables()
 */
void SetIDTEntry( IDTENTRY* pstEntry, void* pvHandler, WORD wSelector, 
        BYTE bIST, BYTE bFlags, BYTE bType )
{
    // [비트] ISR 주소의 비트 15~0
    pstEntry->wLowerBaseAddress = ( QWORD ) pvHandler & 0xFFFF;
    pstEntry->wSegmentSelector = wSelector;
    // [비트] IST 번호의 하위 2비트만 쓴다 (0~3)
    pstEntry->bIST = bIST & 0x3;
    // [비트] 게이트 종류와 플래그를 한 바이트로 합친다
    pstEntry->bTypeAndFlags = bType | bFlags;
    // [비트] ISR 주소의 비트 31~16
    pstEntry->wMiddleBaseAddress = ( ( QWORD ) pvHandler >> 16 ) & 0xFFFF;
    // [비트] ISR 주소의 비트 63~32
    pstEntry->dwUpperBaseAddress = ( QWORD ) pvHandler >> 32;
    pstEntry->dwReserved = 0;
}
