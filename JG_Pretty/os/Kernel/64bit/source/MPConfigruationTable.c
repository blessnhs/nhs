/**
 *  file    MPConfigurationTable.c
 *  date    2009/06/20
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   MP 설정 테이블(MP Configuration Table)에 관련된 소스 파일
 */
/**
 *  파일 : MPConfigruationTable.c
 *
 *  전체 기능 : MP 설정 테이블(ACPI 이전 방식의 멀티프로세서 정보) 읽기
 *    UEFI PC에서는 ACPI의 MADT를 쓰고, 그 내용을 예전 구조체 모양으로 옮겨 담아 나머지 코드가 그대로 쓰게 한다
 *    ACPI가 없을 때만 BIOS 영역에서 "_MP_"로 시작하는 표를 찾는다
 *    (파일 이름의 Configruation은 원래 이름 그대로다)
 *
 *  이 파일을 쓰는 곳 : MultiProcessor.c, IOAPIC.c, Main.c, LocalAPIC.c, ConsoleShell.c, DebugLog.c
 */

#include "MPConfigurationTable.h"
#include "Console.h"
#include "ACPI.h"
#include "UEFIBootInfo.h"


// MP 설정 테이블을 관리하는 자료구조
static MPCONFIGRUATIONMANAGER gs_stMPConfigurationManager = { 0, };
// UEFI/ACPI MADT 부팅 시 기존 MP 코드와의 호환을 위한 합성 테이블 구조체
static MPCONFIGURATIONTABLEHEADER gs_stACPICompatMPHeader = { 0, };
static IOAPICENTRY gs_stACPICompatIOAPICEntry = { 0, };

/**
 *  BIOS의 영역에서 MP Floating Header를 찾아서 그 주소를 반환
 *
 *  기능   : 확장 BIOS 데이터 영역, 기본 메모리의 마지막 1KB, BIOS ROM(0xF0000~0xFFFFF)을 차례로 찾는다
 *  입력   : 없음
 *  출력   : pstAddress (QWORD*) - 찾은 주소
 *  반환   : BOOL - 찾았으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode() → StartUpApplicationProcessor() → AnalysisMPConfigurationTable() → FindMPFloatingPointerAddress()
 *  호출하는 곳 : AnalysisMPConfigurationTable()
 *  호출하는 함수 : memcmp()
 */
BOOL FindMPFloatingPointerAddress( QWORD* pstAddress )
{
    char* pcMPFloatingPointer;
    QWORD qwEBDAAddress;
    QWORD qwSystemBaseMemory;

    // 확장 BIOS 데이터 영역과 시스템 기본 메모리를 출력
    //printf( "Extended BIOS Data Area = [0x%X] \n", 
    //        ( DWORD ) ( *( WORD* ) 0x040E ) * 16 );
    //printf( "System Base Address = [0x%X]\n", 
    //        ( DWORD ) ( *( WORD* ) 0x0413 ) * 1024 );
    
    // 확장 BIOS 데이터 영역을 검색하여 MP 플로팅 포인터를 찾음
    // 확장 BIOS 데이터 영역은 0x040E에서 세그먼트의 시작 어드레스를 찾을 수 있음
    qwEBDAAddress = *( WORD* ) ( 0x040E );
    // 세그먼트의 시작 어드레스이므로 16을 곱하여 실제 물리 어드레스로 변환
    qwEBDAAddress *= 16;
    
    for( pcMPFloatingPointer = ( char* ) qwEBDAAddress ; 
         ( QWORD ) pcMPFloatingPointer <= ( qwEBDAAddress + 1024 ) ; 
         pcMPFloatingPointer++ )
    {
        if( memcmp( pcMPFloatingPointer, "_MP_", 4 ) == 0 )
        {
            //printf( "MP Floating Pointer Is In EBDA, [0x%X] Address\n", 
            //         ( QWORD ) pcMPFloatingPointer );
            *pstAddress = ( QWORD ) pcMPFloatingPointer;
            return 1;
        }
    }

    // 시스템 기본 메모리의 끝부분에서 1Kbyte 미만인 영역을 검색하여 MP 플로팅 포인터를
    // 찾음
    // 시스템 기본 메모리는 0x0413에서 Kbyte 단위로 정렬된 값을 찾을 수 있음
    qwSystemBaseMemory = *( WORD* ) 0x0413;
    // Kbyte 단위로 저장된 값이므로 1024를 곱해 실제 물리 어드레스로 변환
    qwSystemBaseMemory *= 1024;

    for( pcMPFloatingPointer = ( char* ) ( qwSystemBaseMemory - 1024 ) ; 
        ( QWORD ) pcMPFloatingPointer <= qwSystemBaseMemory ; 
        pcMPFloatingPointer++ )
    {
        if( memcmp( pcMPFloatingPointer, "_MP_", 4 ) == 0 )
        {
            //printf( "MP Floating Pointer Is In System Base Memory, [0x%X] Address\n",
            //         ( QWORD ) pcMPFloatingPointer );
            *pstAddress = ( QWORD ) pcMPFloatingPointer;
            return 1;
        }
    }
    
    // BIOS의 ROM 영역을 검색하여 MP 플로팅 포인터를 찾음
    for( pcMPFloatingPointer = ( char* ) 0x0F0000; 
         ( QWORD) pcMPFloatingPointer < 0x0FFFFF; pcMPFloatingPointer++ )
    {
        if( memcmp( pcMPFloatingPointer, "_MP_", 4 ) == 0 )
        {
            //printf( "MP Floating Pointer Is In ROM, [0x%X] Address\n", 
            //         pcMPFloatingPointer );
            *pstAddress = ( QWORD ) pcMPFloatingPointer;
            return TRUE;
        }
    }

    return 0;
}

/**
 *  MP 설정 테이블을 분석해서 필요한 정보를 저장하는 함수
 *
 *  기능   : 코어의 수, 로컬 APIC과 I/O APIC의 주소, ISA 버스 번호를 gs_stMPConfigurationManager에 저장한다
 *  입력   : 없음
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode() → StartUpApplicationProcessor() → AnalysisMPConfigurationTable()
 *  호출하는 곳 : PrintMPConfigurationTable(), StartUpApplicationProcessor()
 *  호출하는 함수 : memset(), IsUEFIBoot(), InitializeACPI(), GetACPIInfo(), memcpy(), FindMPFloatingPointerAddress(), memcmp(), strlen()
 */
BOOL AnalysisMPConfigurationTable( void )
{
    QWORD qwMPFloatingPointerAddress;
    MPFLOATINGPOINTER* pstMPFloatingPointer;
    MPCONFIGURATIONTABLEHEADER* pstMPConfigurationHeader;
    BYTE bEntryType;
    WORD i;
    QWORD qwEntryAddress;
    PROCESSORENTRY* pstProcessorEntry;
    BUSENTRY* pstBusEntry;
    
    // 자료구조 초기화
    memset( &gs_stMPConfigurationManager, 0, sizeof( MPCONFIGRUATIONMANAGER ) );
    gs_stMPConfigurationManager.bISABusID = 0xFF;

    // UEFI 부팅 환경에서는 ACPI MADT(APIC 테이블)를 우선 사용
    if( ( IsUEFIBoot() == TRUE ) && ( InitializeACPI() == TRUE ) )
    {
        ACPIINFO* pstACPI = GetACPIInfo();
        memset( &gs_stACPICompatMPHeader, 0, sizeof( gs_stACPICompatMPHeader ) );
        memcpy( gs_stACPICompatMPHeader.vcSignature, "PCMP", 4 );
        gs_stACPICompatMPHeader.dwMemoryMapIOAddressOfLocalAPIC =
            // [비트] 64비트 주소에서 아래 32비트만 남긴다 (구조체의 칸이 32비트다)
            ( DWORD )( pstACPI->qwLocalAPICAddress & 0xFFFFFFFFULL );
        gs_stACPICompatMPHeader.wEntryCount = 0;

        memset( &gs_stACPICompatIOAPICEntry, 0, sizeof( gs_stACPICompatIOAPICEntry ) );
        gs_stACPICompatIOAPICEntry.bEntryType = MP_ENTRYTYPE_IOAPIC;
        gs_stACPICompatIOAPICEntry.bIOAPICID = pstACPI->bIOAPICID;
        gs_stACPICompatIOAPICEntry.dwMemoryMapAddress =
            // [비트] I/O APIC의 주소도 아래 32비트만 쓴다
            ( DWORD )( pstACPI->qwIOAPICAddress & 0xFFFFFFFFULL );

        gs_stMPConfigurationManager.pstMPConfigurationTableHeader = &gs_stACPICompatMPHeader;
        gs_stMPConfigurationManager.iProcessorCount = pstACPI->iProcessorCount;
        gs_stMPConfigurationManager.bUsePICMode = FALSE;
        gs_stMPConfigurationManager.bISABusID = 0;
        return TRUE;
    }
    
    // MP 플로팅 포인터의 어드레스를 구함
    if( FindMPFloatingPointerAddress( &qwMPFloatingPointerAddress ) == 0 )
    {
        // 레거시 MP 테이블이 없더라도 ACPI가 있으면 폴백
        if( InitializeACPI() == TRUE )
        {
            ACPIINFO* pstACPI = GetACPIInfo();
            memset( &gs_stACPICompatMPHeader, 0, sizeof( gs_stACPICompatMPHeader ) );
            memcpy( gs_stACPICompatMPHeader.vcSignature, "PCMP", 4 );
            gs_stACPICompatMPHeader.dwMemoryMapIOAddressOfLocalAPIC =
                // [비트] 아래 32비트만 남긴다
                ( DWORD )( pstACPI->qwLocalAPICAddress & 0xFFFFFFFFULL );

            memset( &gs_stACPICompatIOAPICEntry, 0, sizeof( gs_stACPICompatIOAPICEntry ) );
            gs_stACPICompatIOAPICEntry.bEntryType = MP_ENTRYTYPE_IOAPIC;
            gs_stACPICompatIOAPICEntry.bIOAPICID = pstACPI->bIOAPICID;
            gs_stACPICompatIOAPICEntry.dwMemoryMapAddress =
                // [비트] 아래 32비트만 남긴다
                ( DWORD )( pstACPI->qwIOAPICAddress & 0xFFFFFFFFULL );

            gs_stMPConfigurationManager.pstMPConfigurationTableHeader = &gs_stACPICompatMPHeader;
            gs_stMPConfigurationManager.iProcessorCount = pstACPI->iProcessorCount;
            gs_stMPConfigurationManager.bUsePICMode = FALSE;
            gs_stMPConfigurationManager.bISABusID = 0;
            return TRUE;
        }
        return 0;
    }
    
    // MP 플로팅 테이블 설정
    pstMPFloatingPointer = ( MPFLOATINGPOINTER* ) qwMPFloatingPointerAddress;
    gs_stMPConfigurationManager.pstMPFloatingPointer = pstMPFloatingPointer;
    pstMPConfigurationHeader = ( MPCONFIGURATIONTABLEHEADER* ) 
        // [비트] 32비트 주소를 부호 확장 없이 64비트로 넓힌다
        ( ( QWORD ) pstMPFloatingPointer->dwMPConfigurationTableAddress & 0xFFFFFFFF );
    
    // PIC 모드 지원 여부 저장
    // [비트] 비트 7 : PIC 모드를 지원한다
    if( pstMPFloatingPointer->vbMPFeatureByte[ 1 ] & 
            MP_FLOATINGPOINTER_FEATUREBYTE2_PICMODE )
    {
        gs_stMPConfigurationManager.bUsePICMode = 1;
    }    
    
    // MP 설정 테이블 헤더와 기본 MP 설정 테이블 엔트리의 시작 어드레스 설정
    gs_stMPConfigurationManager.pstMPConfigurationTableHeader = 
        pstMPConfigurationHeader;
    gs_stMPConfigurationManager.qwBaseEntryStartAddress = 
        pstMPFloatingPointer->dwMPConfigurationTableAddress + 
        sizeof( MPCONFIGURATIONTABLEHEADER );
    
    // 모든 엔트리를 돌면서 프로세서의 코어 수를 계산하고 ISA 버스를 검색하여 ID를 저장
    qwEntryAddress = gs_stMPConfigurationManager.qwBaseEntryStartAddress;
    for( i = 0 ; i < pstMPConfigurationHeader->wEntryCount ; i++ )
    {
        bEntryType = *( BYTE* ) qwEntryAddress;
        switch( bEntryType )
        {
            // 프로세서 엔트리이면 프로세서의 수를 하나 증가시킴
        case MP_ENTRYTYPE_PROCESSOR:
            pstProcessorEntry = ( PROCESSORENTRY* ) qwEntryAddress;
            // [비트] 비트 0 : 쓸 수 있는 코어다
            if( pstProcessorEntry->bCPUFlags & MP_PROCESSOR_CPUFLAGS_ENABLE )
            {
                gs_stMPConfigurationManager.iProcessorCount++;
            }
            qwEntryAddress += sizeof( PROCESSORENTRY );
            break;
            
            // 버스 엔트리이면 ISA 버스인지 확인하여 저장
        case MP_ENTRYTYPE_BUS:
            pstBusEntry = ( BUSENTRY* ) qwEntryAddress;
            if( memcmp( pstBusEntry->vcBusTypeString, MP_BUS_TYPESTRING_ISA,
                    strlen( MP_BUS_TYPESTRING_ISA ) ) == 0 )
            {
                gs_stMPConfigurationManager.bISABusID = pstBusEntry->bBusID;
            }
            qwEntryAddress += sizeof( BUSENTRY );
            break;
            
            // 기타 엔트리는 무시하고 이동
        case MP_ENTRYTYPE_IOAPIC:
        case MP_ENTRYTYPE_IOINTERRUPTASSIGNMENT:
        case MP_ENTRYTYPE_LOCALINTERRUPTASSIGNMENT:
        default:
            qwEntryAddress += 8;
            break;
        }
    }
    return TRUE;
}

/**
 *  MP 설정 테이블을 관리하는 자료구조를 반환
 *
 *  입력   : 없음
 *  반환   : MPCONFIGRUATIONMANAGER* - 관리 자료구조의 주소
 *  콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode() → kGetMPConfigurationManager()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → SendEOI() → SendEOIToLocalAPIC() → GetLocalAPICBaseAddress() → kGetMPConfigurationManager()
 *  호출하는 곳 : PrintMPConfigurationTable(), InitializeIORedirectionTable(), GetLocalAPICBaseAddress(), kChangeToMultiCoreMode(), WakeUpApplicationProcessor()
 */
MPCONFIGRUATIONMANAGER* kGetMPConfigurationManager( void )
{
    return &gs_stMPConfigurationManager;
}

/**
 *  MP 설정 테이블의 정보를 모두 화면에 출력
 *
 *  기능   : 콘솔 명령이 쓴다. ACPI를 쓰고 있으면 ACPI의 내용을 출력한다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowMPConfigurationTable() → PrintMPConfigurationTable()
 *  호출하는 곳 : ShowMPConfigurationTable()
 *  호출하는 함수 : printf(), kGetMPConfigurationManager(), IsACPIAvailable(), GetACPIInfo(), AnalysisMPConfigurationTable(), GetCh(), memcpy()
 */
void PrintMPConfigurationTable( void )
{
    MPCONFIGRUATIONMANAGER* pstMPConfigurationManager;
    QWORD qwMPFloatingPointerAddress;
    MPFLOATINGPOINTER* pstMPFloatingPointer;
    MPCONFIGURATIONTABLEHEADER* pstMPTableHeader;
    PROCESSORENTRY* pstProcessorEntry;
    BUSENTRY* pstBusEntry;
    IOAPICENTRY* pstIOAPICEntry;
    IOINTERRUPTASSIGNMENTENTRY* pstIOAssignmentEntry;
    LOCALINTERRUPTASSIGNMENTENTRY* pstLocalAssignmentEntry;
    QWORD qwBaseEntryAddress;
    char vcStringBuffer[ 20 ];
    WORD i;
    BYTE bEntryType;
    // 화면에 출력할 문자열
    char* vpcInterruptType[ 4 ] = { "INT", "NMI", "SMI", "ExtINT" };
    char* vpcInterruptFlagsPO[ 4 ] = { "Conform", "Active High", 
            "Reserved", "Active Low" };
    char* vpcInterruptFlagsEL[ 4 ] = { "Conform", "Edge-Trigger", "Reserved", 
            "Level-Trigger"};

    //==========================================================================
    // MP 설정 테이블 처리 함수를 먼저 호출하여 시스템 처리에 필요한 정보를 저장
    //==========================================================================
    printf( "================ MP Configuration Table Summary ================\n" );
    pstMPConfigurationManager = kGetMPConfigurationManager();
    if( IsACPIAvailable() == TRUE )
    {
        ACPIINFO* pstACPI = GetACPIInfo();
        printf( "[UEFI ACPI MADT Mode]\n" );
        printf( "RSDP Address : 0x%Q\n", pstACPI->qwRSDPAddress );
        printf( "Local APIC Base : 0x%Q\n", pstACPI->qwLocalAPICAddress );
        printf( "I/O APIC Base : 0x%Q (ID=%d, GSI Base=%d)\n",
                pstACPI->qwIOAPICAddress, pstACPI->bIOAPICID, pstACPI->dwIOAPICGSIBase );
        printf( "Processor Count : %d\n", pstACPI->iProcessorCount );
        for( i = 0 ; i < pstACPI->iProcessorCount ; i++ )
        {
            printf( "  CPU[%d] Local APIC ID = %d\n", i, ( int ) pstACPI->vdwAPICIDs[ i ] );
        }
        return ;
    }
    if( ( pstMPConfigurationManager->qwBaseEntryStartAddress == 0 ) &&
        ( AnalysisMPConfigurationTable() == 0 ) )
    {
        printf( "MP Configuration Table Analysis Fail\n" );
        return ;
    }
    printf( "MP Configuration Table Analysis Success\n" );
    
    printf( "MP Floating Pointer Address : 0x%Q\n", 
            pstMPConfigurationManager->pstMPFloatingPointer );
    printf( "PIC Mode Support : %d\n", pstMPConfigurationManager->bUsePICMode );
    printf( "MP Configuration Table Header Address : 0x%Q\n",
            pstMPConfigurationManager->pstMPConfigurationTableHeader );
    printf( "Base MP Configuration Table Entry Start Address : 0x%Q\n",
            pstMPConfigurationManager->qwBaseEntryStartAddress );
    printf( "Processor Count : %d\n", pstMPConfigurationManager->iProcessorCount );
    printf( "ISA Bus ID : %d\n", pstMPConfigurationManager->bISABusID );

    printf( "Press any key to continue... ('q' is exit) : " );
    if( GetCh() == 'q' )
    {
        printf( "\n" );
        return ;
    }
    printf( "\n" );            
    
    //==========================================================================
    // MP 플로팅 포인터 정보를 출력
    //==========================================================================
    printf( "=================== MP Floating Pointer ===================\n" );
    pstMPFloatingPointer = pstMPConfigurationManager->pstMPFloatingPointer;
    memcpy( vcStringBuffer, pstMPFloatingPointer->vcSignature, 4 );
    vcStringBuffer[ 4 ] = '\0';
    printf( "Signature : %s\n", vcStringBuffer );
    printf( "MP Configuration Table Address : 0x%Q\n", 
            pstMPFloatingPointer->dwMPConfigurationTableAddress );
    printf( "Length : %d * 16 Byte\n", pstMPFloatingPointer->bLength );
    printf( "Version : %d\n", pstMPFloatingPointer->bRevision );
    printf( "CheckSum : 0x%X\n", pstMPFloatingPointer->bCheckSum );
    printf( "Feature Byte 1 : 0x%X ", pstMPFloatingPointer->vbMPFeatureByte[ 0 ] );
    // MP 설정 테이블 사용 여부 출력
    if( pstMPFloatingPointer->vbMPFeatureByte[ 0 ] == 0 )
    {
        printf( "(Use MP Configuration Table)\n" );
    }
    else
    {
        printf( "(Use Default Configuration)\n" );
    }    
    // PIC 모드 지원 여부 출력
    printf( "Feature Byte 2 : 0x%X ", pstMPFloatingPointer->vbMPFeatureByte[ 1 ] );
    // [비트] 비트 7이 켜져 있으면 PIC 모드다
    if( pstMPFloatingPointer->vbMPFeatureByte[ 2 ] & 
            MP_FLOATINGPOINTER_FEATUREBYTE2_PICMODE )
    {
        printf( "(PIC Mode Support)\n" );
    }
    else
    {
        printf( "(Virtual Wire Mode Support)\n" );
    }
    
    //==========================================================================
    // MP 설정 테이블 헤더 정보를 출력
    //==========================================================================
    printf( "\n=============== MP Configuration Table Header ===============\n" );
    pstMPTableHeader = pstMPConfigurationManager->pstMPConfigurationTableHeader;
    memcpy( vcStringBuffer, pstMPTableHeader->vcSignature, 4 );
    vcStringBuffer[ 4 ] = '\0';
    printf( "Signature : %s\n", vcStringBuffer );
    printf( "Length : %d Byte\n", pstMPTableHeader->wBaseTableLength );
    printf( "Version : %d\n", pstMPTableHeader->bRevision );
    printf( "CheckSum : 0x%X\n", pstMPTableHeader->bCheckSum );
    memcpy( vcStringBuffer, pstMPTableHeader->vcOEMIDString, 8 );
    vcStringBuffer[ 8 ] = '\0';
    printf( "OEM ID String : %s\n", vcStringBuffer );
    memcpy( vcStringBuffer, pstMPTableHeader->vcProductIDString, 12 );
    vcStringBuffer[ 12 ] = '\0';
    printf( "Product ID String : %s\n", vcStringBuffer );
    printf( "OEM Table Pointer : 0x%X\n", 
             pstMPTableHeader->dwOEMTablePointerAddress );
    printf( "OEM Table Size : %d Byte\n", pstMPTableHeader->wOEMTableSize );
    printf( "Entry Count : %d\n", pstMPTableHeader->wEntryCount );
    printf( "Memory Mapped I/O Address Of Local APIC : 0x%X\n",
            pstMPTableHeader->dwMemoryMapIOAddressOfLocalAPIC );
    printf( "Extended Table Length : %d Byte\n", 
            pstMPTableHeader->wExtendedTableLength );
    printf( "Extended Table Checksum : 0x%X\n", 
            pstMPTableHeader->bExtendedTableChecksum );
    
    printf( "Press any key to continue... ('q' is exit) : " );
    if( GetCh() == 'q' )
    {
        printf( "\n" );
        return ;
    }
    printf( "\n" );
    
    //==========================================================================
    // 기본 MP 설정 테이블 엔트리 정보를 출력
    //==========================================================================
    printf( "\n============= Base MP Configuration Table Entry =============\n" );
    qwBaseEntryAddress = pstMPFloatingPointer->dwMPConfigurationTableAddress + 
        sizeof( MPCONFIGURATIONTABLEHEADER );
    for( i = 0 ; i < pstMPTableHeader->wEntryCount ; i++ )
    {
        bEntryType = *( BYTE* ) qwBaseEntryAddress;
        switch( bEntryType )
        {
            // 프로세스 엔트리 정보 출력
        case MP_ENTRYTYPE_PROCESSOR:
            pstProcessorEntry = ( PROCESSORENTRY* ) qwBaseEntryAddress;
            printf( "Entry Type : Processor\n" );
            printf( "Local APIC ID : %d\n", pstProcessorEntry->bLocalAPICID );
            printf( "Local APIC Version : 0x%X\n", pstProcessorEntry->bLocalAPICVersion );
            printf( "CPU Flags : 0x%X ", pstProcessorEntry->bCPUFlags );
            // Enable/Disable 출력
            // [비트] 비트 0 : 사용 가능
            if( pstProcessorEntry->bCPUFlags & MP_PROCESSOR_CPUFLAGS_ENABLE )
            {
                printf( "(Enable, " );
            }
            else
            {
                printf( "(Disable, " );
            }
            // BSP/AP 출력
            // [비트] 비트 1 : 부팅한 코어(BSP)
            if( pstProcessorEntry->bCPUFlags & MP_PROCESSOR_CPUFLAGS_BSP )
            {
                printf( "BSP)\n" );
            }
            else
            {
                printf( "AP)\n" );
            }            
            printf( "CPU Signature : 0x%X\n", pstProcessorEntry->vbCPUSignature );
            printf( "Feature Flags : 0x%X\n\n", pstProcessorEntry->dwFeatureFlags );

            // 프로세스 엔트리의 크기만큼 어드레스를 증가시켜 다음 엔트리로 이동
            qwBaseEntryAddress += sizeof( PROCESSORENTRY );
            break;

            // 버스 엔트리 정보 출력
        case MP_ENTRYTYPE_BUS:
            pstBusEntry = ( BUSENTRY* ) qwBaseEntryAddress;
            printf( "Entry Type : Bus\n" );
            printf( "Bus ID : %d\n", pstBusEntry->bBusID );
            memcpy( vcStringBuffer, pstBusEntry->vcBusTypeString, 6 );
            vcStringBuffer[ 6 ] = '\0';
            printf( "Bus Type String : %s\n\n", vcStringBuffer );
            
            // 버스 엔트리의 크기만큼 어드레스를 증가시켜 다음 엔트리로 이동
            qwBaseEntryAddress += sizeof( BUSENTRY );
            break;
            
            // I/O APIC 엔트리
        case MP_ENTRYTYPE_IOAPIC:
            pstIOAPICEntry = ( IOAPICENTRY* ) qwBaseEntryAddress;
            printf( "Entry Type : I/O APIC\n" );
            printf( "I/O APIC ID : %d\n", pstIOAPICEntry->bIOAPICID );
            printf( "I/O APIC Version : 0x%X\n", pstIOAPICEntry->bIOAPICVersion );
            printf( "I/O APIC Flags : 0x%X ", pstIOAPICEntry->bIOAPICFlags );
            // Enable/Disable 출력
            if( pstIOAPICEntry->bIOAPICFlags == 1 )
            {
                printf( "(Enable)\n" );
            }
            else
            {
                printf( "(Disable)\n" );
            }
            printf( "Memory Mapped I/O Address : 0x%X\n\n", 
                    pstIOAPICEntry->dwMemoryMapAddress );

            // I/O APIC 엔트리의 크기만큼 어드레스를 증가시켜 다음 엔트리로 이동
            qwBaseEntryAddress += sizeof( IOAPICENTRY );
            break;
            
            // I/O 인터럽트 지정 엔트리
        case MP_ENTRYTYPE_IOINTERRUPTASSIGNMENT:
            pstIOAssignmentEntry = ( IOINTERRUPTASSIGNMENTENTRY* ) 
                qwBaseEntryAddress;
            printf( "Entry Type : I/O Interrupt Assignment\n" );
            printf( "Interrupt Type : 0x%X ", pstIOAssignmentEntry->bInterruptType );
            // 인터럽트 타입 출력
            printf( "(%s)\n", vpcInterruptType[ pstIOAssignmentEntry->bInterruptType ] );
            printf( "I/O Interrupt Flags : 0x%X ", pstIOAssignmentEntry->wInterruptFlags );
            // 극성과 트리거 모드 출력
            // [비트] 비트 1~0은 신호의 극성이다
            printf( "(%s, %s)\n", vpcInterruptFlagsPO[ pstIOAssignmentEntry->wInterruptFlags & 0x03 ], 
                    // [비트] 비트 3~2는 트리거 방식이다
                    vpcInterruptFlagsEL[ ( pstIOAssignmentEntry->wInterruptFlags >> 2 ) & 0x03 ] );
            printf( "Source BUS ID : %d\n", pstIOAssignmentEntry->bSourceBUSID );
            printf( "Source BUS IRQ : %d\n", pstIOAssignmentEntry->bSourceBUSIRQ );
            printf( "Destination I/O APIC ID : %d\n", 
                     pstIOAssignmentEntry->bDestinationIOAPICID );
            printf( "Destination I/O APIC INTIN : %d\n\n", 
                     pstIOAssignmentEntry->bDestinationIOAPICINTIN );

            // I/O 인터럽트 지정 엔트리의 크기만큼 어드레스를 증가시켜 다음 엔트리로 이동
            qwBaseEntryAddress += sizeof( IOINTERRUPTASSIGNMENTENTRY );
            break;
            
            // 로컬 인터럽트 지정 엔트리
        case MP_ENTRYTYPE_LOCALINTERRUPTASSIGNMENT:
            pstLocalAssignmentEntry = ( LOCALINTERRUPTASSIGNMENTENTRY* )
                qwBaseEntryAddress;
            printf( "Entry Type : Local Interrupt Assignment\n" );
            printf( "Interrupt Type : 0x%X ", pstLocalAssignmentEntry->bInterruptType );
            // 인터럽트 타입 출력
            printf( "(%s)\n", vpcInterruptType[ pstLocalAssignmentEntry->bInterruptType ] );
            printf( "I/O Interrupt Flags : 0x%X ", pstLocalAssignmentEntry->wInterruptFlags );
            // 극성과 트리거 모드 출력
            // [비트] 비트 1~0은 신호의 극성이다
            printf( "(%s, %s)\n", vpcInterruptFlagsPO[ pstLocalAssignmentEntry->wInterruptFlags & 0x03 ], 
                    // [비트] 비트 3~2는 트리거 방식이다
                    vpcInterruptFlagsEL[ ( pstLocalAssignmentEntry->wInterruptFlags >> 2 ) & 0x03 ] );
            printf( "Source BUS ID : %d\n", pstLocalAssignmentEntry->bSourceBUSID );
            printf( "Source BUS IRQ : %d\n", pstLocalAssignmentEntry->bSourceBUSIRQ );
            printf( "Destination Local APIC ID : %d\n", 
                     pstLocalAssignmentEntry->bDestinationLocalAPICID );
            printf( "Destination Local APIC LINTIN : %d\n\n", 
                     pstLocalAssignmentEntry->bDestinationLocalAPICLINTIN );
            
            // 로컬 인터럽트 지정 엔트리의 크기만큼 어드레스를 증가시켜 다음 엔트리로 이동
            qwBaseEntryAddress += sizeof( LOCALINTERRUPTASSIGNMENTENTRY );
            break;
            
        default :
            printf( "Unknown Entry Type. %d\n", bEntryType );
            break;
        }

        // 3개를 출력하고 나면 키 입력을 대기
        if( ( i != 0 ) && ( ( ( i + 1 ) % 3 ) == 0 ) )
        {
            printf( "Press any key to continue... ('q' is exit) : " );
            if( GetCh() == 'q' )
            {
                printf( "\n" );
                return ;
            }
            printf( "\n" );            
        }        
    }
}

/**
 *  ISA 버스가 연결된 I/O APIC 엔트리를 검색
 *
 *  기능   : AnalysisMPConfigurationTable() 함수를 먼저 호출한 뒤에 사용해야 함
 *  입력   : 없음
 *  반환   : IOAPICENTRY* - I/O APIC 엔트리, 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → GetIOAPICBaseAddressOfISA() → FindIOAPICEntryForISA()
 *           또는 CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → ProcessLoadBalancing() → RoutingIRQToAPICID() → ReadIOAPICRedirectionTable() → GetIOAPICBaseAddressOfISA() → FindIOAPICEntryForISA()
 *  호출하는 곳 : GetIOAPICBaseAddressOfISA()
 *  호출하는 함수 : IsACPIAvailable()
 */
IOAPICENTRY* FindIOAPICEntryForISA( void )
{
    MPCONFIGRUATIONMANAGER* pstMPManager;
    MPCONFIGURATIONTABLEHEADER* pstMPHeader;
    IOINTERRUPTASSIGNMENTENTRY* pstIOAssignmentEntry;
    IOAPICENTRY* pstIOAPICEntry;
    QWORD qwEntryAddress;
    BYTE bEntryType;
    BOOL bFind = 0;
    int i;
    
    if( IsACPIAvailable() == TRUE )
    {
        return &gs_stACPICompatIOAPICEntry;
    }

    // MP 설정 테이블 헤더의 시작 어드레스와 엔트리의 시작 어드레스를 저장
    pstMPHeader = gs_stMPConfigurationManager.pstMPConfigurationTableHeader;
    qwEntryAddress = gs_stMPConfigurationManager.qwBaseEntryStartAddress;
    
    //==========================================================================
    // ISA 버스와 관련된 I/O 인터럽트 지정 엔트리를 검색
    //==========================================================================
    // 모든 엔트리를 돌면서 ISA 버스와 관련된 I/O 인터럽트 지정 엔트리만 검색
    for( i = 0 ; ( i < pstMPHeader->wEntryCount ) &&
                 ( bFind == 0 ) ; i++ )
    {
        bEntryType = *( BYTE* ) qwEntryAddress;
        switch( bEntryType )
        {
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
            
            // IO 인터럽트 지정 엔트리이면, ISA 버스에 관련된 엔트리인지 확인
        case MP_ENTRYTYPE_IOINTERRUPTASSIGNMENT:
            pstIOAssignmentEntry = ( IOINTERRUPTASSIGNMENTENTRY* ) qwEntryAddress;
            // MP Configuration Manager 자료구조에 저장된 ISA 버스 ID와 비교
            if( pstIOAssignmentEntry->bSourceBUSID == 
                gs_stMPConfigurationManager.bISABusID )
            {
                bFind = 1;
            }                    
            qwEntryAddress += sizeof( IOINTERRUPTASSIGNMENTENTRY );
            break;
        }
    }

    // 여기까지 왔는데 못 찾았다면 NULL을 반환
    if( bFind == FALSE )
    {
        return 0;
    }
    
    //==========================================================================
    // ISA 버스와 관련된 I/O APIC를 검색하여 I/O APIC의 엔트리를 반환
    //==========================================================================
    // 다시 엔트리를 돌면서 IO 인터럽트 지정 엔트리에 저장된 I/O APIC의 ID와 일치하는
    // 엔트리를 검색
    qwEntryAddress = gs_stMPConfigurationManager.qwBaseEntryStartAddress;
    for( i = 0 ; i < pstMPHeader->wEntryCount ; i++ )
    {
        bEntryType = *( BYTE* ) qwEntryAddress;
        switch( bEntryType )
        {
            // 프로세스 엔트리는 무시
        case MP_ENTRYTYPE_PROCESSOR:
            qwEntryAddress += sizeof( PROCESSORENTRY );
            break;
            
            // 버스 엔트리, IO 인터럽트 지정 엔트리, 로컬 인터럽트 지정 엔트리는 무시
        case MP_ENTRYTYPE_BUS:
        case MP_ENTRYTYPE_IOINTERRUPTASSIGNMENT:
        case MP_ENTRYTYPE_LOCALINTERRUPTASSIGNMENT:
            qwEntryAddress += 8;
            break;
            
            // I/O APIC 엔트리이면 ISA 버스가 연결된 엔트리인지 확인하여 반환
        case MP_ENTRYTYPE_IOAPIC:
            pstIOAPICEntry = ( IOAPICENTRY* ) qwEntryAddress;
            if( pstIOAPICEntry->bIOAPICID == pstIOAssignmentEntry->bDestinationIOAPICID )
            {
                return pstIOAPICEntry;
            }
            qwEntryAddress += sizeof( IOINTERRUPTASSIGNMENTENTRY );
            break;
        }
    }
    
    return 0;
}

/**
 *  프로세서 또는 코어의 개수를 반환
 *
 *  입력   : 없음
 *  반환   : int - 코어 수. 아직 모르면 1
 *  콜스택 : 부트로더 → START → Main() → GetProcessorCount()
 *  호출하는 곳 : DebugLog_Init(), Main(), WakeUpApplicationProcessor()
 */
int GetProcessorCount( void )
{
    // MP 설정 테이블이 없을 수도 있으므로, 0으로 설정된 경우 1을 반환
    if( gs_stMPConfigurationManager.iProcessorCount == 0 )
    {
        return 1;
    }
    return gs_stMPConfigurationManager.iProcessorCount;
}
