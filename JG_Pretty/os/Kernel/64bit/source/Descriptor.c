/**
 *  file    Descriptor.c
 *  date    2009/01/16
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   GDT 및 IDT에 관련된 각종 디스크립터에 대한 파일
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
            GDT_FLAGS_UPPER_G | GDT_FLAGS_UPPER_DB,
            GDT_FLAGS_LOWER_KERNELCODE, GDT_TYPE_CODE );
    SetGDTEntry8( &( pstEntry[ 6 ] ), 0, 0xFFFFF,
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
 *      베이스는 GDT가 아니라 MSR에 쓰므로 코어와 스레드마다 다를 수 있다. 인터럽트를 끄고 호출해야 함
 */
void LoadCompat32FS( QWORD qwBaseAddress )
{
    __asm__ volatile( "mov %w0, %%fs" : : "r"( 0x38 ) );
    WriteMSR( 0xC0000100ULL, qwBaseAddress >> 32, qwBaseAddress & 0xFFFFFFFFULL );
}

void SetCoreISTAddress( WORD wCoreIndex, QWORD qwISTTop )
{
    if( wCoreIndex >= MAXPROCESSORCOUNT )
    {
        return;
    }
    TSSSEGMENT* pstTSS = ( TSSSEGMENT* ) ( GDTR_STARTADDRESS + sizeof( GDTR ) + GDT_TABLESIZE );
    pstTSS[ wCoreIndex ].qwIST[ 0 ] = qwISTTop & ~0xFULL;
}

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
 *      코드와 데이터 세그먼트 디스크립터를 설정하는데 사용
 */
void SetGDTEntry8( GDTENTRY8* pstEntry, DWORD dwBaseAddress, DWORD dwLimit,
        BYTE bUpperFlags, BYTE bLowerFlags, BYTE bType )
{
    pstEntry->wLowerLimit = dwLimit & 0xFFFF;
    pstEntry->wLowerBaseAddress = dwBaseAddress & 0xFFFF;
    pstEntry->bUpperBaseAddress1 = ( dwBaseAddress >> 16 ) & 0xFF;
    pstEntry->bTypeAndLowerFlag = bLowerFlags | bType;
    pstEntry->bUpperLimitAndUpperFlag = ( ( dwLimit >> 16 ) & 0xFF ) | 
        bUpperFlags;
    pstEntry->bUpperBaseAddress2 = ( dwBaseAddress >> 24 ) & 0xFF;
}

/**
 *  16바이트 크기의 GDT 엔트리에 값을 설정
 *      TSS 세그먼트 디스크립터를 설정하는데 사용
 */
void SetGDTEntry16( GDTENTRY16* pstEntry, QWORD qwBaseAddress, DWORD dwLimit,
        BYTE bUpperFlags, BYTE bLowerFlags, BYTE bType )
{
    pstEntry->wLowerLimit = dwLimit & 0xFFFF;
    pstEntry->wLowerBaseAddress = qwBaseAddress & 0xFFFF;
    pstEntry->bMiddleBaseAddress1 = ( qwBaseAddress >> 16 ) & 0xFF;
    pstEntry->bTypeAndLowerFlag = bLowerFlags | bType;
    pstEntry->bUpperLimitAndUpperFlag = ( ( dwLimit >> 16 ) & 0xFF ) | 
        bUpperFlags;
    pstEntry->bMiddleBaseAddress2 = ( qwBaseAddress >> 24 ) & 0xFF;
    pstEntry->dwUpperBaseAddress = qwBaseAddress >> 32;
    pstEntry->dwReserved = 0;
}

/**
 *  TSS 세그먼트의 정보를 초기화
 */
void InitializeTSSSegment( TSSSEGMENT* pstTSS )
{
    int i;
    
    // 최대 프로세서 또는 코어의 수만큼 루프를 돌면서 생성
    // BSP(코어 0)는 정적 IST(0xC00000..0xD00000) 최상단을 사용하며,
    // AP(코어 1..N-1)는 부팅 직전 동적 할당된 전용 16KB IST1 스택이 SetCoreISTAddress()로 설정됨
    for( i = 0 ; i < MAXPROCESSORCOUNT ; i++ )
    {
        MemSet( pstTSS, 0, sizeof( TSSSEGMENT ) );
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
 */
void SetIDTEntry( IDTENTRY* pstEntry, void* pvHandler, WORD wSelector, 
        BYTE bIST, BYTE bFlags, BYTE bType )
{
    pstEntry->wLowerBaseAddress = ( QWORD ) pvHandler & 0xFFFF;
    pstEntry->wSegmentSelector = wSelector;
    pstEntry->bIST = bIST & 0x3;
    pstEntry->bTypeAndFlags = bType | bFlags;
    pstEntry->wMiddleBaseAddress = ( ( QWORD ) pvHandler >> 16 ) & 0xFFFF;
    pstEntry->dwUpperBaseAddress = ( QWORD ) pvHandler >> 32;
    pstEntry->dwReserved = 0;
}
