/**
 *  file    IOAPIC.c
 *  date    2009/07/19
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   I/O APIC에 관련된 소스 파일
 */
/**
 *  파일 : IOAPIC.c
 *
 *  전체 기능 : I/O APIC 제어. 장치의 IRQ를 어느 코어의 몇 번 벡터로 보낼지 정한다
 *    PIC을 대신하며, IRQ마다 리다이렉션 테이블(8바이트) 한 칸이 있다
 *      - 레지스터는 두 개의 창으로 읽고 쓴다: 번호를 IOREGSEL(0x00)에 쓰고 값을 IOWIN(0x10)에서 읽거나 쓴다
 *        두 단계가 끊기면 안 되므로 스핀락(gs_stIOAPICRegisterLock)으로 보호한다
 *      - 어느 IRQ가 몇 번 핀(INTIN)에 이어졌는지는 ACPI의 MADT나 MP 설정 테이블에서 읽는다
 *    IRQ 0(타이머)은 모든 코어로, 나머지는 부팅한 코어로 보낸다. 나머지는 나중에 부하 분산으로 옮겨진다
 *
 *  이 파일을 쓰는 곳 : Main.c, ConsoleShell.c, InterruptHandler.c
 */

#include "LocalAPIC.h"
#include "IOAPIC.h"
#include "MPConfigurationTable.h"
#include "PIC.h"
#include "ACPI.h"
#include "Synchronization.h"

// I/O APIC를 관리하는 자료구조
static IOAPICMANAGER gs_stIOAPICManager;
static SPINLOCK gs_stIOAPICRegisterLock;

/**
 *  ISA IRQ가 연결된 I/O APIC의 주소
 *
 *  기능   : 처음 부를 때 찾아 저장해 두고 다음부터는 저장한 값을 돌려준다
 *  입력   : 없음
 *  반환   : QWORD - 레지스터의 물리 주소, 찾지 못하면 0
 *  콜스택 : 부트로더 → START → Main() → GetIOAPICBaseAddressOfISA()
 *           또는 CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → ProcessLoadBalancing() → RoutingIRQToAPICID() → ReadIOAPICRedirectionTable() → GetIOAPICBaseAddressOfISA()
 *  호출하는 곳 : ReadIOAPICRedirectionTable(), WriteIOAPICRedirectionTable(), InitializeIORedirectionTable(), Main()
 *  호출하는 함수 : IsACPIAvailable(), GetACPIInfo(), FindIOAPICEntryForISA()
 */
QWORD GetIOAPICBaseAddressOfISA( void )
{
    MPCONFIGRUATIONMANAGER* pstMPManager;
    IOAPICENTRY* pstIOAPICEntry;
    
    // I/O APIC의 어드레스가 저장되어 있지 않으면 엔트리를 찾아서 저장
    if( gs_stIOAPICManager.qwIOAPICBaseAddressOfISA == NULL )
    {
        if( IsACPIAvailable() == TRUE )
        {
            gs_stIOAPICManager.qwIOAPICBaseAddressOfISA = GetACPIInfo()->qwIOAPICAddress;
        }
        else
        {
            pstIOAPICEntry = FindIOAPICEntryForISA();
            if( pstIOAPICEntry != NULL )
            {
                gs_stIOAPICManager.qwIOAPICBaseAddressOfISA = 
                    // [비트] 32비트 주소가 부호 확장되어 상위 비트가 채워지는 일을 막는다
                    pstIOAPICEntry->dwMemoryMapAddress & 0xFFFFFFFF;
            }
        }
    }

    // I/O APIC의 기준 어드레스를 찾아서 저장한 다음 반환
    return gs_stIOAPICManager.qwIOAPICBaseAddressOfISA;
}

/**
 *  리다이렉션 테이블 한 칸의 값 만들기
 *
 *  기능   : 메모리의 구조체만 채운다. 하드웨어에는 WriteIOAPICRedirectionTable()이 쓴다
 *  입력   : bAPICID (BYTE) - 인터럽트를 받을 코어의 APIC ID. 0xFF면 모두
 *           bInterruptMask (BYTE) - 1이면 막는다
 *           bFlagsAndDeliveryMode (BYTE) - 트리거 방식, 극성, 목적지 모드, 전달 모드
 *           bVector (BYTE) - 코어에 전달할 벡터 번호
 *  출력   : pstEntry (IOREDIRECTIONTABLE*) - 채울 구조체
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode() → InitializeIORedirectionTable() → SetIOAPICRedirectionEntry()
 *  호출하는 곳 : InitializeIORedirectionTable()
 *  호출하는 함수 : memset()
 */
void SetIOAPICRedirectionEntry( IOREDIRECTIONTABLE* pstEntry, BYTE bAPICID,
        BYTE bInterruptMask, BYTE bFlagsAndDeliveryMode, BYTE bVector )
{
    memset( pstEntry, 0, sizeof( IOREDIRECTIONTABLE ) );
    
    pstEntry->bDestination = bAPICID;
    pstEntry->bFlagsAndDeliveryMode = bFlagsAndDeliveryMode;
    pstEntry->bInterruptMask = bInterruptMask;
    pstEntry->bVector = bVector;
}

/**
 *  리다이렉션 테이블 한 칸 읽기
 *
 *  입력   : iINTIN (int) - 핀 번호 (0~23)
 *  출력   : pstEntry (IOREDIRECTIONTABLE*) - 읽은 값 (8바이트)
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → ProcessLoadBalancing() → RoutingIRQToAPICID() → ReadIOAPICRedirectionTable()
 *           또는 부트로더 → START → Main() → kChangeToMultiCoreMode() → InitializeIORedirectionTable() → MaskAllInterruptInIOAPIC() → ReadIOAPICRedirectionTable()
 *  호출하는 곳 : MaskAllInterruptInIOAPIC(), RoutingIRQToAPICID()
 *  호출하는 함수 : LockForSpinLock(), GetIOAPICBaseAddressOfISA(), UnlockForSpinLock()
 */
void ReadIOAPICRedirectionTable( int iINTIN, IOREDIRECTIONTABLE* pstEntry )
{
    QWORD* pqwData;
    QWORD qwIOAPICBaseAddress;
    
    // ISA 버스가 연결된 I/O APIC의 메모리 맵 I/O 어드레스
    LockForSpinLock( &gs_stIOAPICRegisterLock );
    qwIOAPICBaseAddress = GetIOAPICBaseAddressOfISA();
    
    // I/O 리다이렉션 테이블은 8바이트이므로, 8바이트 정수로 변환해서 처리
    pqwData = ( QWORD* ) pstEntry;
    
    //--------------------------------------------------------------------------
    // I/O 리다이렉션 테이블의 상위 4바이트를 읽음
    // I/O 리다이렉션 테이블은 상위 레지스터와 하위 레지스터가 한 쌍이므로, INTIN에
    // 2를 곱하여 해당 I/O 리다이렉션 테이블 레지스터의 인덱스를 계산
    //--------------------------------------------------------------------------
    // I/O 레지스터 선택 레지스터(0xFEC00000)에 상위 I/O 리다이렉션 테이블 레지스터의
    // 인덱스를 전송
    *( volatile DWORD* ) ( qwIOAPICBaseAddress + IOAPIC_REGISTER_IOREGISTERSELECTOR ) = 
        IOAPIC_REGISTERINDEX_HIGHIOREDIRECTIONTABLE + iINTIN * 2;
    // I/O 윈도우 레지스터(0xFEC00010)에서 상위 I/O 리다이렉션 테이블 레지스터의
    // 값을 읽음
    *pqwData = *( volatile DWORD* ) ( qwIOAPICBaseAddress + IOAPIC_REGISTER_IOWINDOW );
    // [비트] 먼저 읽은 상위 4바이트를 32칸 밀어 제자리로 옮긴다
    *pqwData = *pqwData << 32;
    
    //--------------------------------------------------------------------------
    // I/O 리다이렉션 테이블의 하위 4바이트를 읽음
    // I/O 리다이렉션 테이블은 상위 레지스터와 하위 레지스터가 한 쌍이므로, INTIN에
    // 2를 곱하여 해당 I/O 리다이렉션 테이블 레지스터의 인덱스를 계산
    //--------------------------------------------------------------------------
    // I/O 레지스터 선택 레지스터(0xFEC00000)에 하위 I/O 리다이렉션 테이블 레지스터의
    // 인덱스를 전송
    *( volatile DWORD* ) ( qwIOAPICBaseAddress + IOAPIC_REGISTER_IOREGISTERSELECTOR ) =
        IOAPIC_REGISTERINDEX_LOWIOREDIRECTIONTABLE + iINTIN * 2 ;
    // I/O 윈도우 레지스터(0xFEC00010)에서 하위 I/O 리다이렉션 테이블 레지스터의
    // 값을 읽음
    // [비트] 나중에 읽은 하위 4바이트를 합친다
    *pqwData |= *( volatile DWORD* ) ( qwIOAPICBaseAddress + IOAPIC_REGISTER_IOWINDOW );
    UnlockForSpinLock( &gs_stIOAPICRegisterLock );
}

/**
 *  리다이렉션 테이블 한 칸 쓰기
 *
 *  입력   : iINTIN (int) - 핀 번호 (0~23)
 *           pstEntry (IOREDIRECTIONTABLE*) - 쓸 값 (8바이트)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode() → InitializeIORedirectionTable() → WriteIOAPICRedirectionTable()
 *           또는 CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → ProcessLoadBalancing() → RoutingIRQToAPICID() → WriteIOAPICRedirectionTable()
 *  호출하는 곳 : MaskAllInterruptInIOAPIC(), InitializeIORedirectionTable(), RoutingIRQToAPICID()
 *  호출하는 함수 : LockForSpinLock(), GetIOAPICBaseAddressOfISA(), UnlockForSpinLock()
 */
void WriteIOAPICRedirectionTable( int iINTIN, IOREDIRECTIONTABLE* pstEntry )
{
    QWORD* pqwData;
    QWORD qwIOAPICBaseAddress;
    
    // ISA 버스가 연결된 I/O APIC의 메모리 맵 I/O 어드레스
    LockForSpinLock( &gs_stIOAPICRegisterLock );
    qwIOAPICBaseAddress = GetIOAPICBaseAddressOfISA();

    // I/O 리다이렉션 테이블은 8바이트이므로, 8바이트 정수로 변환해서 처리
    pqwData = ( QWORD* ) pstEntry;
    
    //--------------------------------------------------------------------------
    // I/O 리다이렉션 테이블에 상위 4바이트를 씀
    // I/O 리다이렉션 테이블은 상위 레지스터와 하위 레지스터가 한 쌍이므로, INTIN에
    // 2를 곱하여 해당 I/O 리다이렉션 테이블 레지스터의 인덱스를 계산
    //--------------------------------------------------------------------------
    // I/O 레지스터 선택 레지스터(0xFEC00000)에 상위 I/O 리다이렉션 테이블 레지스터의
    // 인덱스를 전송
    *( volatile DWORD* ) ( qwIOAPICBaseAddress + IOAPIC_REGISTER_IOREGISTERSELECTOR ) = 
        IOAPIC_REGISTERINDEX_HIGHIOREDIRECTIONTABLE + iINTIN * 2;
    // I/O 윈도우 레지스터(0xFEC00010)에 상위 I/O 리다이렉션 테이블 레지스터의
    // 값을 씀
    // [비트] 위 4바이트를 아래로 밀어 먼저 쓴다. 다음에 아래 4바이트를 쓴다
    *( volatile DWORD* ) ( qwIOAPICBaseAddress + IOAPIC_REGISTER_IOWINDOW ) = *pqwData >> 32;
    
    //--------------------------------------------------------------------------
    // I/O 리다이렉션 테이블에 하위 4바이트를 씀
    // I/O 리다이렉션 테이블은 상위 레지스터와 하위 레지스터가 한 쌍이므로, INTIN에
    // 2를 곱하여 해당 I/O 리다이렉션 테이블 레지스터의 인덱스를 계산
    //--------------------------------------------------------------------------
    // I/O 레지스터 선택 레지스터(0xFEC00000)에 하위 I/O 리다이렉션 테이블 레지스터의
    // 인덱스를 전송
    *( volatile DWORD* ) ( qwIOAPICBaseAddress + IOAPIC_REGISTER_IOREGISTERSELECTOR ) =
        IOAPIC_REGISTERINDEX_LOWIOREDIRECTIONTABLE + iINTIN * 2 ;
    // I/O 윈도우 레지스터(0xFEC00010)에 하위 I/O 리다이렉션 테이블 레지스터의
    // 값을 씀
    *( volatile DWORD* ) ( qwIOAPICBaseAddress + IOAPIC_REGISTER_IOWINDOW ) = *pqwData;
    UnlockForSpinLock( &gs_stIOAPICRegisterLock );
}

/**
 *  모든 핀의 인터럽트 막기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode() → InitializeIORedirectionTable() → MaskAllInterruptInIOAPIC()
 *  호출하는 곳 : InitializeIORedirectionTable()
 *  호출하는 함수 : ReadIOAPICRedirectionTable(), WriteIOAPICRedirectionTable()
 */
void MaskAllInterruptInIOAPIC( void )
{
    IOREDIRECTIONTABLE stEntry;
    int i;
    
    // 모든 인터럽트를 비활성화
    for( i = 0 ; i < IOAPIC_MAXIOREDIRECTIONTABLECOUNT ; i++ )
    {
        // I/O 리다이렉션 테이블을 읽어서 인터럽트 마스크 필드(비트 0)를 1로 
        // 설정하여 다시 저장
        ReadIOAPICRedirectionTable( i, &stEntry );
        stEntry.bInterruptMask = IOAPIC_INTERRUPT_MASK;
        WriteIOAPICRedirectionTable( i, &stEntry );
    }
}

/**
 *  IRQ 0~15의 리다이렉션 테이블 설정
 *
 *  기능   : 1. 모든 핀을 막고 IRQ → 핀 표를 비운다 (0xFF = 연결 안 됨)
 *           2. ACPI가 있으면 MADT의 "인터럽트 소스 재정의"를 따라 핀 번호, 극성, 트리거 방식을 정한다
 *              예) 대부분의 PC에서 IRQ 0은 핀 2에 이어져 있다
 *           3. ACPI가 없으면 MP 설정 테이블의 ISA 인터럽트 항목을 쓴다
 *           벡터는 PIC과 같게 0x20 + IRQ 번호로 둔다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode() → InitializeIORedirectionTable()
 *  호출하는 곳 : kChangeToMultiCoreMode()
 *  호출하는 함수 : memset(), GetIOAPICBaseAddressOfISA(), MaskAllInterruptInIOAPIC(), IsACPIAvailable(), GetACPIInfo(), GetLocalAPICBaseAddress(), SetIOAPICRedirectionEntry(), WriteIOAPICRedirectionTable(), kGetMPConfigurationManager()
 */
void InitializeIORedirectionTable( void )
{
    MPCONFIGRUATIONMANAGER* pstMPManager;
    MPCONFIGURATIONTABLEHEADER* pstMPHeader;
    IOINTERRUPTASSIGNMENTENTRY* pstIOAssignmentEntry;
    IOREDIRECTIONTABLE stIORedirectionEntry;
    QWORD qwEntryAddress;
    BYTE bEntryType;
    BYTE bDestination;
    int i;

    //==========================================================================
    // I/O APIC를 관리하는 자료구조를 초기화
    //==========================================================================
    memset( &gs_stIOAPICManager, 0, sizeof( gs_stIOAPICManager ) );
    
    // I/O APIC의 메모리 맵 I/O 어드레스 저장, 아래 함수에서 내부적으로 처리함
    GetIOAPICBaseAddressOfISA();
    
    // IRQ를 I/O APIC의 INTIN 핀과 연결한 테이블(IRQ->INTIN 매핑 테이블)을 초기화
    for( i = 0 ; i < IOAPIC_MAXIRQTOINTINMAPCOUNT ; i++ )
    {
        gs_stIOAPICManager.vbIRQToINTINMap[ i ] = 0xFF;
    }
    
    //==========================================================================
    // I/O APIC를 마스크하여 인터럽트가 발생하지 않도록 하고 I/O 리다이렉션 테이블 초기화
    //==========================================================================
    // 먼저 I/O APIC의 인터럽트를 마스크하여 인터럽트가 발생하지 않도록 함
    MaskAllInterruptInIOAPIC();

    // UEFI/ACPI MADT 기반 I/O APIC 리다이렉션 초기화 (ISA IRQ 0..15 + Interrupt Source Override)
    if( IsACPIAvailable() == TRUE )
    {
        ACPIINFO* pstACPI = GetACPIInfo();
        for( i = 0 ; i < IOAPIC_MAXIRQTOINTINMAPCOUNT ; i++ )
        {
            DWORD dwGSI = pstACPI->vstISAOverride[ i ].dwGSI;
            WORD wFlags = pstACPI->vstISAOverride[ i ].wFlags;
            // [비트] 목적지는 APIC ID로(물리 모드), 전달은 정해진 벡터 그대로(고정)
            BYTE bFlagsAndDelivery = IOAPIC_DESTINATIONMODE_PHYSICALMODE | IOAPIC_DELIVERYMODE_FIXED;

            // 오버라이드되지 않은 ISA IRQ(예: 8259 Cascade IRQ 2)의 기본 GSI가
            // 다른 IRQ의 Interrupt Source Override(예: IRQ 0 -> GSI 2)에 의해 점유된 경우 건너뜀
            if( pstACPI->vstISAOverride[ i ].bOverridden == FALSE )
            {
                BOOL bClaimedByOverride = FALSE;
                int j;
                for( j = 0 ; j < IOAPIC_MAXIRQTOINTINMAPCOUNT ; j++ )
                {
                    if( ( pstACPI->vstISAOverride[ j ].bOverridden == TRUE ) &&
                        ( pstACPI->vstISAOverride[ j ].dwGSI == ( DWORD ) i ) )
                    {
                        bClaimedByOverride = TRUE;
                        break;
                    }
                }
                if( bClaimedByOverride == TRUE )
                {
                    continue;
                }
            }

            if( dwGSI < pstACPI->dwIOAPICGSIBase )
            {
                continue;
            }
            int iINTIN = ( int )( dwGSI - pstACPI->dwIOAPICGSIBase );
            if( iINTIN >= IOAPIC_MAXIOREDIRECTIONTABLECOUNT )
            {
                continue;
            }

            // 극성 (Polarity)
            // [비트] MADT 플래그의 비트 1~0이 극성이다. 3이면 0일 때 활성(Active Low)
            if( ( wFlags & ACPI_INTI_POLARITY_MASK ) == ACPI_INTI_POLARITY_ACTIVE_LOW )
            {
                // [비트] 극성 비트(비트 5)를 켠다
                bFlagsAndDelivery |= IOAPIC_POLARITY_ACTIVELOW;
            }
            else
            {
                // [비트] Active High는 비트 값이 0이라 실제로는 바뀌지 않는다
                bFlagsAndDelivery |= IOAPIC_POLARITY_ACTIVEHIGH;
            }

            // 트리거 모드 (Trigger)
            // [비트] MADT 플래그의 비트 3~2가 트리거 방식이다. 레벨 트리거인지 본다
            if( ( wFlags & ACPI_INTI_TRIGGER_MASK ) == ACPI_INTI_TRIGGER_LEVEL )
            {
                // [비트] 트리거 비트(비트 7)를 켠다
                bFlagsAndDelivery |= IOAPIC_TRIGGERMODE_LEVEL;
            }
            else
            {
                // [비트] 엣지 트리거는 비트 값이 0이다
                bFlagsAndDelivery |= IOAPIC_TRIGGERMODE_EDGE;
            }

            // IRQ 0(타이머)은 Logical Broadcast(0xFF)로 모든 코어에 전달,
            // 나머지는 Physical Mode로 BSP(0x00)에 전달
            if( i == 0 )
            {
                bDestination = 0xFF;
                // [비트] 물리 모드 비트를 지우고 논리 모드(비트 3)를 켠다. 논리 주소 0xFF는 모든 코어다
                bFlagsAndDelivery = ( bFlagsAndDelivery & ~IOAPIC_DESTINATIONMODE_LOGICALMODE ) |
                    IOAPIC_DESTINATIONMODE_LOGICALMODE;
            }
            else
            {
                bDestination = ( BYTE ) ( *( volatile DWORD* )
                    // [비트] 레지스터의 위 8비트가 이 코어의 APIC ID다
                    ( GetLocalAPICBaseAddress() + APIC_REGISTER_APICID ) >> 24 );
            }

            SetIOAPICRedirectionEntry( &stIORedirectionEntry, bDestination,
                0x00, bFlagsAndDelivery, ( BYTE )( PIC_IRQSTARTVECTOR + i ) );
            WriteIOAPICRedirectionTable( iINTIN, &stIORedirectionEntry );

            gs_stIOAPICManager.vbIRQToINTINMap[ i ] = ( BYTE ) iINTIN;
        }
        return ;
    }
    
    // IO 인터럽트 지정 엔트리 중에서 ISA 버스와 관련된 인터럽트만 추려서 I/O 리다이렉션
    // 테이블에 설정
    // MP 설정 테이블 헤더의 시작 어드레스와 엔트리의 시작 어드레스를 저장
    pstMPManager = kGetMPConfigurationManager();
    pstMPHeader = pstMPManager->pstMPConfigurationTableHeader;
    qwEntryAddress = pstMPManager->qwBaseEntryStartAddress;
    
    // 모든 엔트리를 확인하여 ISA 버스와 관련된 I/O 인터럽트 지정 엔트리를 검색
    for( i = 0 ; i < pstMPHeader->wEntryCount ; i++ )
    {
        bEntryType = *( BYTE* ) qwEntryAddress;
        switch( bEntryType )
        {
            // IO 인터럽트 지정 엔트리이면, ISA 버스인지 확인하여 I/O 리다이렉션
            // 테이블에 설정하고 IRQ->INITIN 매핑 테이블을 구성
        case MP_ENTRYTYPE_IOINTERRUPTASSIGNMENT:
            pstIOAssignmentEntry = ( IOINTERRUPTASSIGNMENTENTRY* ) qwEntryAddress;

            // 인터럽트 타입이 인터럽트(INT)인 것만 처리
            if( ( pstIOAssignmentEntry->bSourceBUSID == pstMPManager->bISABusID ) &&
                ( pstIOAssignmentEntry->bInterruptType == MP_INTERRUPTTYPE_INT ) )                        
            {
                // 목적지 필드는 IRQ 0를 제외하고 0x00으로 설정하여 Bootstrap Processor만 전달
                // IRQ 0는 스케줄러에 사용해야 하므로 0xFF로 설정하여 모든 코어로 전달
                if( pstIOAssignmentEntry->bSourceBUSIRQ == 0 )
                {
                    bDestination = 0xFF;
                }
                else
                {
                    bDestination = 0x00;
                }
                
                // ISA 버스는 엣지 트리거(Edge Trigger)와 1일 때 활성화(Active High)를
                // 사용
                // 목적지 모드는 물리 모드, 전달 모드는 고정(Fixed)으로 할당
                // 인터럽트 벡터는 PIC 컨트롤러의 벡터와 같이 0x20 + IRQ로 설정
                SetIOAPICRedirectionEntry( &stIORedirectionEntry, bDestination, 
                    // [비트] ISA 방식(엣지, Active High) + 물리 모드 + 고정 전달
                    0x00, IOAPIC_TRIGGERMODE_EDGE | IOAPIC_POLARITY_ACTIVEHIGH |
                    IOAPIC_DESTINATIONMODE_PHYSICALMODE | IOAPIC_DELIVERYMODE_FIXED, 
                    PIC_IRQSTARTVECTOR + pstIOAssignmentEntry->bSourceBUSIRQ );
                
                // ISA 버스에서 전달된 IRQ는 I/O APIC의 INTIN 핀에 있으므로, INTIN 값을
                // 이용하여 처리
                WriteIOAPICRedirectionTable( pstIOAssignmentEntry->bDestinationIOAPICINTIN, 
                        &stIORedirectionEntry );
                
                // IRQ와 인터럽트 입력 핀(INTIN)의 관계를 저장(IRQ->INTIN 매핑 테이블 구성)
                gs_stIOAPICManager.vbIRQToINTINMap[ pstIOAssignmentEntry->bSourceBUSIRQ ] =
                    pstIOAssignmentEntry->bDestinationIOAPICINTIN;                
            }                    
            qwEntryAddress += sizeof( IOINTERRUPTASSIGNMENTENTRY );
            break;
        
            // 프로세스 엔트리는 무시
        case MP_ENTRYTYPE_PROCESSOR:
            qwEntryAddress += sizeof( PROCESSORENTRY );
            break;
            
            // 버스 엔트리, I/O APIC 엔트리, 로컬 인터럽트 지정 엔트리는 무시
        case MP_ENTRYTYPE_BUS:
        case MP_ENTRYTYPE_IOAPIC:
        case MP_ENTRYTYPE_LOCALINTERRUPTASSIGNMENT:
            qwEntryAddress += 8;
            break;
        }
    }  
}

/**
 *  IRQ와 핀의 연결 표를 콘솔에 출력
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowIRQINTINMappingTable() → PrintIRQToINTINMap()
 *  호출하는 곳 : ShowIRQINTINMappingTable()
 *  호출하는 함수 : printf()
 */
void PrintIRQToINTINMap( void )
{
    int i;
    
    printf( "=========== IRQ To I/O APIC INT IN Mapping Table ===========\n" );
    
    for( i = 0 ; i < IOAPIC_MAXIRQTOINTINMAPCOUNT ; i++ )
    {
        printf( "IRQ[%d] -> INTIN [%d]\n", i, gs_stIOAPICManager.vbIRQToINTINMap[ i ] );
    }
}

/**
 *  IRQ를 받을 코어 바꾸기
 *
 *  기능   : 테이블 한 칸을 읽어 목적지만 바꾸어 다시 쓴다. 인터럽트 부하 분산이 쓴다
 *  입력   : iIRQ (int) - IRQ 번호. 연결되지 않은 IRQ면 아무것도 하지 않는다
 *           bAPICID (BYTE) - 새로 받을 코어의 APIC ID
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → ProcessLoadBalancing() → RoutingIRQToAPICID()
 *  호출하는 곳 : ProcessLoadBalancing()
 *  호출하는 함수 : LockForSpinLock(), ReadIOAPICRedirectionTable(), WriteIOAPICRedirectionTable(), UnlockForSpinLock()
 */
void RoutingIRQToAPICID( int iIRQ, BYTE bAPICID )
{
    int i;
    IOREDIRECTIONTABLE stEntry;

    // 범위 검사 및 미매핑 IRQ 방어
    if( ( iIRQ < 0 ) || ( iIRQ >= IOAPIC_MAXIRQTOINTINMAPCOUNT ) ||
        ( gs_stIOAPICManager.vbIRQToINTINMap[ iIRQ ] == 0xFF ) )
    {
        return ;
    }
    
    // 설정된 I/O 리다이렉션 테이블을 읽어서 목적지(Destination) 필드만 수정
    // Keep the shared selector and window registers owned across the update.
    LockForSpinLock( &gs_stIOAPICRegisterLock );
    ReadIOAPICRedirectionTable( gs_stIOAPICManager.vbIRQToINTINMap[ iIRQ ],
            &stEntry );
    stEntry.bDestination = bAPICID;
    WriteIOAPICRedirectionTable( gs_stIOAPICManager.vbIRQToINTINMap[ iIRQ ],
            &stEntry );
    UnlockForSpinLock( &gs_stIOAPICRegisterLock );
}

