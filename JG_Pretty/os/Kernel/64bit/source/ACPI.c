/**
 *  file    ACPI.c
 *  brief   ACPI RSDP / RSDT / XSDT / MADT (APIC) parser for UEFI SMP & I/O APIC
 */
/**
 *  파일 : ACPI.c
 *
 *  전체 기능 : 펌웨어의 ACPI 표를 읽어 코어, 인터럽트 정보를 얻고 PC를 끄거나 다시 시작한다
 *    찾는 순서 : 부트로더가 넘긴 RSDP → XSDT(64비트 주소) 또는 RSDT(32비트 주소) → 이름(서명)이 맞는 표
 *      - APIC(MADT) : 코어의 APIC ID, 로컬/IO APIC 주소, IRQ가 연결된 핀 (멀티코어 부팅에 필요)
 *      - FACP(FADT) : 전원 끄기, 다시 시작에 쓰는 레지스터의 위치
 *      - DSDT, SSDT : 펌웨어의 AML 코드. 전원 끄기 값(_S5_)과 배터리, 절전에 쓴다 (AcpiAml.c가 실행한다)
 *
 *  이 파일을 쓰는 곳 : MPConfigruationTable.c, IOAPIC.c, Power.c, LocalAPIC.c, Panel.c, Main.c, Keyboard.c
 */

#include "ACPI.h"
#include "UEFIBootInfo.h"
#include "Utility.h"
#include "Console.h"
#include "DriverGuard.h"
#include "DebugLog.h"

static ACPIINFO gs_stACPIInfo = { 0, };

/**
 *  표의 체크섬 확인
 *
 *  기능   : 모든 바이트를 더한 값의 하위 8비트가 0이어야 올바른 표다
 *  입력   : pvData (const void*) - 표의 시작
 *           dwLength (DWORD) - 표의 바이트 수
 *  반환   : BOOL - 올바르면 TRUE
 *  콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode() → StartUpApplicationProcessor() → AnalysisMPConfigurationTable() → InitializeACPI() → ValidateACPISum()
 *  호출하는 곳 : FindACPITable(), InitializeACPI(), ACPI_GetTable()
 */
static BOOL ValidateACPISum( const void* pvData, DWORD dwLength )
{
    const BYTE* pbBytes = ( const BYTE* ) pvData;
    BYTE bSum = 0;
    DWORD i;

    for( i = 0 ; i < dwLength ; i++ )
    {
        bSum += pbBytes[ i ];
    }
    return ( bSum == 0 ) ? TRUE : FALSE;
}

/**
 *  이름으로 ACPI 표 찾기
 *
 *  입력   : pstRSDP (const ACPI_RSDP_V2*) - RSDP의 주소
 *           pcSignature (const char*) - 표의 이름 4글자 (예: "APIC", "FACP")
 *  반환   : ACPI_SDT_HEADER* - 체크섬까지 맞는 첫 번째 표, 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode() → StartUpApplicationProcessor() → AnalysisMPConfigurationTable() → InitializeACPI() → FindACPITable()
 *  호출하는 곳 : InitializeACPI(), ACPI_GetTable(), ACPI_Shutdown(), ACPI_Reboot()
 *  호출하는 함수 : memcmp(), ValidateACPISum()
 */
static ACPI_SDT_HEADER* FindACPITable( const ACPI_RSDP_V2* pstRSDP, const char* pcSignature )
{
    DWORD i;
    DWORD dwEntryCount;

    // Prefer ACPI 2.0+ XSDT (64-bit physical pointers)
    if( ( pstRSDP->stV1.bRevision >= 2 ) && ( pstRSDP->qwXsdtAddress != 0 ) )
    {
        ACPI_SDT_HEADER* pstXSDT = ( ACPI_SDT_HEADER* ) pstRSDP->qwXsdtAddress;
        if( ( memcmp( pstXSDT->vcSignature, "XSDT", 4 ) == 0 ) &&
            ( pstXSDT->dwLength >= sizeof( ACPI_SDT_HEADER ) ) &&
            ( ValidateACPISum( pstXSDT, pstXSDT->dwLength ) == TRUE ) )
        {
            QWORD* pqwEntries = ( QWORD* )( ( BYTE* ) pstXSDT + sizeof( ACPI_SDT_HEADER ) );
            dwEntryCount = ( pstXSDT->dwLength - sizeof( ACPI_SDT_HEADER ) ) / sizeof( QWORD );

            for( i = 0 ; i < dwEntryCount ; i++ )
            {
                ACPI_SDT_HEADER* pstTable = ( ACPI_SDT_HEADER* ) pqwEntries[ i ];
                if( ( pstTable != NULL ) &&
                    ( memcmp( pstTable->vcSignature, pcSignature, 4 ) == 0 ) &&
                    ( ValidateACPISum( pstTable, pstTable->dwLength ) == TRUE ) )
                {
                    return pstTable;
                }
            }
        }
    }

    // Fallback to ACPI 1.0 RSDT (32-bit physical pointers)
    if( pstRSDP->stV1.dwRsdtAddress != 0 )
    {
        // [비트] 32비트 주소가 부호 확장되지 않게 아래 32비트만 남긴다
        ACPI_SDT_HEADER* pstRSDT = ( ACPI_SDT_HEADER* )( ( QWORD ) pstRSDP->stV1.dwRsdtAddress & 0xFFFFFFFFULL );
        if( ( memcmp( pstRSDT->vcSignature, "RSDT", 4 ) == 0 ) &&
            ( pstRSDT->dwLength >= sizeof( ACPI_SDT_HEADER ) ) &&
            ( ValidateACPISum( pstRSDT, pstRSDT->dwLength ) == TRUE ) )
        {
            DWORD* pdwEntries = ( DWORD* )( ( BYTE* ) pstRSDT + sizeof( ACPI_SDT_HEADER ) );
            dwEntryCount = ( pstRSDT->dwLength - sizeof( ACPI_SDT_HEADER ) ) / sizeof( DWORD );

            for( i = 0 ; i < dwEntryCount ; i++ )
            {
                // [비트] 표의 주소도 아래 32비트만 쓴다
                ACPI_SDT_HEADER* pstTable = ( ACPI_SDT_HEADER* )( ( QWORD ) pdwEntries[ i ] & 0xFFFFFFFFULL );
                if( ( pstTable != NULL ) &&
                    ( memcmp( pstTable->vcSignature, pcSignature, 4 ) == 0 ) &&
                    ( ValidateACPISum( pstTable, pstTable->dwLength ) == TRUE ) )
                {
                    return pstTable;
                }
            }
        }
    }

    return NULL;
}

/**
 *  ACPI 표를 읽어 코어와 APIC 정보 모으기
 *
 *  기능   : MADT 안의 기록을 차례로 읽는다: 코어(xAPIC, x2APIC), I/O APIC, IRQ 재정의, 로컬 APIC 주소 변경
 *           한 번 성공하면 다시 부르더라도 바로 TRUE를 돌려준다
 *  입력   : 없음
 *  반환   : BOOL - 성공하면 TRUE, RSDP나 MADT가 없으면 FALSE
 *  콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode() → StartUpApplicationProcessor() → AnalysisMPConfigurationTable() → InitializeACPI()
 *  호출하는 곳 : AnalysisMPConfigurationTable()
 *  호출하는 함수 : memset(), GetUEFIBootInfo(), memcmp(), ValidateACPISum(), FindACPITable()
 */
BOOL InitializeACPI( void )
{
    UEFIBOOTINFO* pstUEFIInfo;
    ACPI_RSDP_V2* pstRSDP;
    ACPI_MADT_HEADER* pstMADT;
    BYTE* pbCurrent;
    BYTE* pbEnd;
    int i;

    if( gs_stACPIInfo.bValid == TRUE )
    {
        return TRUE;
    }

    memset( &gs_stACPIInfo, 0, sizeof( ACPIINFO ) );

    pstUEFIInfo = GetUEFIBootInfo();
    if( ( pstUEFIInfo == NULL ) ||
        // [비트] 부트로더가 ACPI 주소를 찾았는지 표시한 비트를 본다
        ( ( pstUEFIInfo->dwFlags & UEFI_BOOTFLAG_ACPI_VALID ) == 0 ) ||
        ( pstUEFIInfo->qwACPIRSDPAddress == 0 ) )
    {
        return FALSE;
    }

    pstRSDP = ( ACPI_RSDP_V2* ) pstUEFIInfo->qwACPIRSDPAddress;
    if( memcmp( pstRSDP->stV1.vcSignature, "RSD PTR ", 8 ) != 0 )
    {
        return FALSE;
    }
    if( ValidateACPISum( &pstRSDP->stV1, sizeof( ACPI_RSDP_V1 ) ) == FALSE )
    {
        return FALSE;
    }
    if( ( pstRSDP->stV1.bRevision >= 2 ) &&
        ( ValidateACPISum( pstRSDP, pstRSDP->dwLength ) == FALSE ) )
    {
        return FALSE;
    }

    pstMADT = ( ACPI_MADT_HEADER* ) FindACPITable( pstRSDP, "APIC" );
    if( pstMADT == NULL )
    {
        return FALSE;
    }

    gs_stACPIInfo.qwRSDPAddress      = pstUEFIInfo->qwACPIRSDPAddress;
    // [비트] 32비트 물리 주소이므로 위쪽을 0으로 만든다
    gs_stACPIInfo.qwLocalAPICAddress = ( QWORD ) pstMADT->dwLocalAPICAddress & 0xFFFFFFFFULL;
    // [비트] 비트 0 : 예전 8259 PIC도 달려 있다
    gs_stACPIInfo.bHasDual8259PIC    = ( pstMADT->dwFlags & ACPI_MADT_FLAG_PCAT_COMPAT ) ? TRUE : FALSE;

    // Initialize default identity ISA IRQ mapping (overridden by Type 2 records below)
    for( i = 0 ; i < ACPI_MAX_ISA_IRQ ; i++ )
    {
        gs_stACPIInfo.vstISAOverride[ i ].bOverridden = FALSE;
        gs_stACPIInfo.vstISAOverride[ i ].dwGSI = ( DWORD ) i;
        gs_stACPIInfo.vstISAOverride[ i ].wFlags = 0;
    }

    pbCurrent = ( BYTE* ) pstMADT + sizeof( ACPI_MADT_HEADER );
    pbEnd     = ( BYTE* ) pstMADT + pstMADT->stHeader.dwLength;

    while( pbCurrent + sizeof( ACPI_MADT_RECORD_HEADER ) <= pbEnd )
    {
        ACPI_MADT_RECORD_HEADER* pstRec = ( ACPI_MADT_RECORD_HEADER* ) pbCurrent;
        if( pstRec->bLength < sizeof( ACPI_MADT_RECORD_HEADER ) )
        {
            break;
        }
        if( pbCurrent + pstRec->bLength > pbEnd )
        {
            break;
        }

        switch( pstRec->bType )
        {
        case ACPI_MADT_TYPE_LOCAL_APIC:
            {
                ACPI_MADT_LOCAL_APIC* pstLAPIC = ( ACPI_MADT_LOCAL_APIC* ) pbCurrent;
                // [비트] 켜져 있거나(비트 0) 나중에 켤 수 있는(비트 1) 코어만 센다
                if( ( pstLAPIC->dwFlags & ( ACPI_LAPIC_FLAG_ENABLED | ACPI_LAPIC_FLAG_ONLINE_CAPABLE ) ) != 0 )
                {
                    gs_stACPIInfo.iTotalDetectedProcessors++;
                    if( gs_stACPIInfo.iProcessorCount < MAXPROCESSORCOUNT )
                    {
                        gs_stACPIInfo.vdwAPICIDs[ gs_stACPIInfo.iProcessorCount ] = ( DWORD ) pstLAPIC->bAPICID;
                        gs_stACPIInfo.iProcessorCount++;
                    }
                }
            }
            break;

        case ACPI_MADT_TYPE_LOCAL_X2APIC:
            {
                ACPI_MADT_LOCAL_X2APIC* pstX2 = ( ACPI_MADT_LOCAL_X2APIC* ) pbCurrent;
                if( pstRec->bLength >= sizeof( ACPI_MADT_LOCAL_X2APIC ) &&
                    // [비트] x2APIC 기록도 같은 방법으로 확인한다
                    ( pstX2->dwFlags & ( ACPI_LAPIC_FLAG_ENABLED | ACPI_LAPIC_FLAG_ONLINE_CAPABLE ) ) != 0 )
                {
                    gs_stACPIInfo.iTotalDetectedProcessors++;
                    if( gs_stACPIInfo.iProcessorCount < MAXPROCESSORCOUNT )
                    {
                        gs_stACPIInfo.vdwAPICIDs[ gs_stACPIInfo.iProcessorCount ] = pstX2->dwX2APICID;
                        gs_stACPIInfo.iProcessorCount++;
                    }
                }
            }
            break;

        case ACPI_MADT_TYPE_IO_APIC:
            {
                ACPI_MADT_IO_APIC* pstIOAPIC = ( ACPI_MADT_IO_APIC* ) pbCurrent;
                // Prefer the I/O APIC handling GSI 0 (ISA IRQs)
                if( ( gs_stACPIInfo.qwIOAPICAddress == 0 ) ||
                    ( pstIOAPIC->dwGlobalSystemInterruptBase == 0 ) )
                {
                    gs_stACPIInfo.bIOAPICID       = pstIOAPIC->bIOAPICID;
                    // [비트] I/O APIC의 주소도 32비트다
                    gs_stACPIInfo.qwIOAPICAddress = ( QWORD ) pstIOAPIC->dwIOAPICAddress & 0xFFFFFFFFULL;
                    gs_stACPIInfo.dwIOAPICGSIBase = pstIOAPIC->dwGlobalSystemInterruptBase;
                }
            }
            break;

        case ACPI_MADT_TYPE_INT_SRC_OVERRIDE:
            {
                ACPI_MADT_INT_SRC_OVERRIDE* pstISO = ( ACPI_MADT_INT_SRC_OVERRIDE* ) pbCurrent;
                if( ( pstISO->bBus == 0 ) && ( pstISO->bSource < ACPI_MAX_ISA_IRQ ) )
                {
                    gs_stACPIInfo.vstISAOverride[ pstISO->bSource ].bOverridden = TRUE;
                    gs_stACPIInfo.vstISAOverride[ pstISO->bSource ].dwGSI       = pstISO->dwGlobalSystemInterrupt;
                    gs_stACPIInfo.vstISAOverride[ pstISO->bSource ].wFlags      = pstISO->wFlags;
                }
            }
            break;

        case ACPI_MADT_TYPE_LOCAL_APIC_OVERRIDE:
            {
                ACPI_MADT_LOCAL_APIC_OVERRIDE* pstLAPICOver = ( ACPI_MADT_LOCAL_APIC_OVERRIDE* ) pbCurrent;
                gs_stACPIInfo.qwLocalAPICAddress = pstLAPICOver->qwLocalAPICAddress;
            }
            break;

        default:
            break;
        }

        pbCurrent += pstRec->bLength;
    }

    if( ( gs_stACPIInfo.qwLocalAPICAddress == 0 ) || ( gs_stACPIInfo.qwIOAPICAddress == 0 ) )
    {
        return FALSE;
    }

    if( gs_stACPIInfo.iProcessorCount == 0 )
    {
        gs_stACPIInfo.iProcessorCount = 1;
    }

    gs_stACPIInfo.bValid = TRUE;
    return TRUE;
}

/**
 *  ACPI 정보를 읽었는가
 *
 *  입력   : 없음
 *  반환   : BOOL - InitializeACPI()가 성공했으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → IsACPIAvailable()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → SendEOI() → SendEOIToLocalAPIC() → GetLocalAPICBaseAddress() → IsACPIAvailable()
 *  호출하는 곳 : GetIOAPICBaseAddressOfISA(), InitializeIORedirectionTable(), GetLocalAPICBaseAddress(), PrintMPConfigurationTable(), FindIOAPICEntryForISA(), Main()
 */
BOOL IsACPIAvailable( void )
{
    return gs_stACPIInfo.bValid;
}

/**
 *  모아 둔 ACPI 정보 얻기
 *
 *  입력   : 없음
 *  반환   : ACPIINFO* - 코어 수, APIC 주소 등이 든 구조체
 *  콜스택 : 부트로더 → START → Main() → GetLocalAPICBaseAddress() → GetACPIInfo()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → SendEOI() → SendEOIToLocalAPIC() → GetLocalAPICBaseAddress() → GetACPIInfo()
 *  호출하는 곳 : GetIOAPICBaseAddressOfISA(), InitializeIORedirectionTable(), GetLocalAPICBaseAddress(), AnalysisMPConfigurationTable(), PrintMPConfigurationTable()
 */
ACPIINFO* GetACPIInfo( void )
{
    return &gs_stACPIInfo;
}

/**
 *  I/O 포트에서 1바이트 읽기
 *
 *  입력   : wPort (WORD) - I/O 포트 번호
 *  반환   : BYTE - 읽은 값
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessStartMenuEvent() → RunStartMenuItem() → ACPI_Reboot() → acpi_inb()
 *  호출하는 곳 : ACPI_Reboot()
 */
static inline BYTE acpi_inb( WORD wPort )
{
    BYTE bVal;
    __asm__ volatile ( "inb %1, %0" : "=a"( bVal ) : "Nd"( wPort ) );
    return bVal;
}

/**
 *  I/O 포트에 1바이트 쓰기
 *
 *  입력   : wPort (WORD) - I/O 포트 번호
 *           bVal (BYTE) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → ACPI_Shutdown() → acpi_outb()
 *  호출하는 곳 : ACPI_Shutdown(), ACPI_Reboot()
 */
static inline void acpi_outb( WORD wPort, BYTE bVal )
{
    __asm__ volatile ( "outb %0, %1" : : "a"( bVal ), "Nd"( wPort ) );
}

/**
 *  I/O 포트에서 2바이트 읽기
 *
 *  입력   : wPort (WORD) - I/O 포트 번호
 *  반환   : WORD - 읽은 값
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → ACPI_Shutdown() → acpi_inw()
 *  호출하는 곳 : ACPI_Shutdown()
 */
static inline WORD acpi_inw( WORD wPort )
{
    WORD wVal;
    __asm__ volatile ( "inw %1, %0" : "=a"( wVal ) : "Nd"( wPort ) );
    return wVal;
}

/**
 *  I/O 포트에 2바이트 쓰기
 *
 *  입력   : wPort (WORD) - I/O 포트 번호
 *           wVal (WORD) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → ACPI_Shutdown() → acpi_outw()
 *  호출하는 곳 : ACPI_Shutdown()
 */
static inline void acpi_outw( WORD wPort, WORD wVal )
{
    __asm__ volatile ( "outw %0, %1" : : "a"( wVal ), "Nd"( wPort ) );
}

/**
 *  I/O 포트에 4바이트 쓰기
 *
 *  입력   : wPort (WORD) - I/O 포트 번호
 *           dwVal (DWORD) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessStartMenuEvent() → RunStartMenuItem() → ACPI_Reboot() → acpi_outl()
 *  호출하는 곳 : ACPI_Reboot()
 */
static inline void acpi_outl( WORD wPort, DWORD dwVal )
{
    __asm__ volatile ( "outl %0, %1" : : "a"( dwVal ), "Nd"( wPort ) );
}

/**
 *  짧은 지연
 *
 *  기능   : 쓰지 않는 포트 0x80에 값을 보낸다. 한 번에 약 1us 걸린다
 *  입력   : loops (int) - 반복 횟수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → ACPI_Shutdown() → acpi_io_delay()
 *  호출하는 곳 : ACPI_Shutdown(), ACPI_Reboot()
 */
static inline void acpi_io_delay( int loops )
{
    for( volatile int i = 0 ; i < loops ; i++ )
    {
        __asm__ volatile ( "outb %%al, $0x80" : : "a"( ( BYTE ) 0 ) );
    }
}

/**
 *  AML 코드에서 정수 하나 읽기
 *
 *  입력   : ppbCur (const BYTE**) - 읽을 위치. 읽은 만큼 앞으로 옮겨진다
 *           pbEnd (const BYTE*) - 표의 끝
 *  출력   : ppbCur (const BYTE**) - 읽을 위치. 읽은 만큼 앞으로 옮겨진다
 *           pwOut (WORD*) - 읽은 값의 아래 16비트
 *  반환   : BOOL - 정수였으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → ACPI_Shutdown() → ACPI_SearchS5InTable() → ACPI_ParseAMLInt()
 *  호출하는 곳 : ACPI_SearchS5InTable()
 */
static BOOL ACPI_ParseAMLInt( const BYTE** ppbCur, const BYTE* pbEnd, WORD* pwOut )
{
    const BYTE* p = *ppbCur;
    if( p >= pbEnd ) return FALSE;
    BYTE op = *p++;
    if( op == 0x0A ) /* BytePrefix */
    {
        if( p >= pbEnd ) return FALSE;
        *pwOut = ( WORD )( *p++ );
    }
    else if( op == 0x0B ) /* WordPrefix */
    {
        if( p + 2 > pbEnd ) return FALSE;
        // [비트] 바이트 두 개를 합쳐 16비트 값을 만든다 (낮은 바이트가 먼저 온다)
        *pwOut = ( WORD ) p[ 0 ] | ( ( WORD ) p[ 1 ] << 8 );
        p += 2;
    }
    else if( op == 0x0C ) /* DWordPrefix */
    {
        if( p + 4 > pbEnd ) return FALSE;
        // [비트] 4바이트 정수에서도 아래 2바이트만 쓴다
        *pwOut = ( WORD ) p[ 0 ] | ( ( WORD ) p[ 1 ] << 8 );
        p += 4;
    }
    else if( op == 0x0E ) /* QWordPrefix */
    {
        if( p + 8 > pbEnd ) return FALSE;
        // [비트] 8바이트 정수에서도 아래 2바이트만 쓴다
        *pwOut = ( WORD ) p[ 0 ] | ( ( WORD ) p[ 1 ] << 8 );
        p += 8;
    }
    else if( op <= 0x0F ) /* ZeroOp (0x00), OneOp (0x01), or raw nibble */
    {
        *pwOut = ( WORD ) op;
    }
    else if( op == 0xFF ) /* OnesOp */
    {
        *pwOut = 0xFFFF;
    }
    else
    {
        return FALSE;
    }
    *ppbCur = p;
    return TRUE;
}

/**
 *  표에서 전원 끄기 값(_S5_) 찾기
 *
 *  기능   : AML 코드에서 "_S5_"라는 이름을 찾고, 그 뒤의 패키지에서 숫자 두 개를 읽는다
 *  입력   : pstTable (const ACPI_SDT_HEADER*) - DSDT나 SSDT
 *  출력   : pwSlpTypA (WORD*) - PM1a 레지스터에 쓸 값 (0~7)
 *           pwSlpTypB (WORD*) - PM1b 레지스터에 쓸 값 (0~7)
 *  반환   : BOOL - 찾았으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → ACPI_Shutdown() → ACPI_SearchS5InTable()
 *  호출하는 곳 : ACPI_Shutdown()
 *  호출하는 함수 : ACPI_ParseAMLInt()
 */
static BOOL ACPI_SearchS5InTable( const ACPI_SDT_HEADER* pstTable, WORD* pwSlpTypA, WORD* pwSlpTypB )
{
    if( pstTable == NULL || pstTable->dwLength <= sizeof( ACPI_SDT_HEADER ) + 8 )
        return FALSE;

    const BYTE* pbStart = ( const BYTE* ) pstTable + sizeof( ACPI_SDT_HEADER );
    const BYTE* pbEnd   = ( const BYTE* ) pstTable + pstTable->dwLength;

    for( const BYTE* p = pbStart ; p + 8 < pbEnd ; p++ )
    {
        if( p[ 0 ] != '_' || p[ 1 ] != 'S' || p[ 2 ] != '5' || p[ 3 ] != '_' )
            continue;

        /* Valid AML NameOp before _S5_: either (0x08 "_S5_") or (0x08 '\' "_S5_") */
        BOOL bValidName = FALSE;
        if( p > pbStart && p[ -1 ] == 0x08 )
            bValidName = TRUE;
        else if( p > pbStart + 1 && p[ -1 ] == '\\' && p[ -2 ] == 0x08 )
            bValidName = TRUE;
        if( !bValidName )
            continue;

        const BYTE* q = p + 4;
        if( q < pbEnd && *q != 0x12 && ( q + 1 < pbEnd ) && q[ 1 ] == 0x12 )
            q++;
        if( q >= pbEnd || *q != 0x12 ) /* PackageOp */
            continue;
        q++;
        if( q >= pbEnd )
            continue;

        /* Skip AML PkgLength (top 2 bits encode number of extra length bytes 0..3) */
        // [비트] 길이 필드의 위 2비트는 뒤에 길이 바이트가 몇 개 더 있는지를 뜻한다
        int extra = ( int )( ( *q >> 6 ) & 0x03 );
        q += 1 + extra;
        if( q >= pbEnd )
            continue;

        BYTE bElemCount = *q++;
        if( bElemCount < 1 || q >= pbEnd )
            continue;

        WORD wA = 0, wB = 0;
        if( !ACPI_ParseAMLInt( &q, pbEnd, &wA ) )
            continue;
        if( bElemCount >= 2 )
        {
            if( !ACPI_ParseAMLInt( &q, pbEnd, &wB ) )
                wB = wA;
        }
        else
        {
            wB = wA;
        }

        // [비트] SLP_TYP은 3비트다
        *pwSlpTypA = wA & 0x07;
        // [비트] SLP_TYP은 3비트다
        *pwSlpTypB = wB & 0x07;
        return TRUE;
    }
    return FALSE;
}

/**
 *  RSDP의 주소 얻기
 *
 *  입력   : 없음
 *  반환   : const ACPI_RSDP_V2* - RSDP, 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → ACPI_Shutdown() → ACPI_GetRSDP()
 *  호출하는 곳 : ACPI_GetTable(), ACPI_Shutdown(), ACPI_Reboot()
 *  호출하는 함수 : GetUEFIBootInfo()
 */
static const ACPI_RSDP_V2* ACPI_GetRSDP( void )
{
    if( gs_stACPIInfo.qwRSDPAddress != 0 )
        return ( const ACPI_RSDP_V2* ) gs_stACPIInfo.qwRSDPAddress;
    UEFIBOOTINFO* pstUEFIInfo = GetUEFIBootInfo();
    // [비트] 부트로더가 주소를 넘겼는지 표시한 비트를 본다
    if( pstUEFIInfo != NULL && ( pstUEFIInfo->dwFlags & UEFI_BOOTFLAG_ACPI_VALID ) && pstUEFIInfo->qwACPIRSDPAddress != 0 )
        return ( const ACPI_RSDP_V2* ) pstUEFIInfo->qwACPIRSDPAddress;
    return NULL;
}

/**
 *  이름과 순서로 ACPI 표 찾기
 *
 *  기능   : 같은 이름의 표(예: SSDT)가 여러 개일 때 순서대로 얻을 수 있다. "DSDT"는 FADT가 가리키는 표를 준다
 *  입력   : pcSignature (const char*) - 표의 이름 4글자 (예: "APIC", "FACP")
 *           iIndex (int) - 같은 이름의 표 가운데 몇 번째인지 (0부터)
 *  반환   : const void* - 표의 주소, 더 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → StartFirmware() → ACPI_GetTable()
 *  호출하는 곳 : FindECPorts(), StartFirmware()
 *  호출하는 함수 : ACPI_GetRSDP(), memcmp(), FindACPITable(), ValidateACPISum()
 */
const void* ACPI_GetTable( const char* pcSignature, int iIndex )
{
    const ACPI_RSDP_V2* pstRSDP = ACPI_GetRSDP();
    if( pstRSDP == NULL ) return NULL;
    if( memcmp( pcSignature, "DSDT", 4 ) == 0 )
    {
        const BYTE* fadt = ( const BYTE* ) FindACPITable( pstRSDP, "FACP" );
        if( fadt == NULL || iIndex ) return NULL;
        QWORD qw = *( const DWORD* )( fadt + 40 );
        if( ( ( const ACPI_SDT_HEADER* ) fadt )->dwLength >= 148 && *( const QWORD* )( fadt + 140 ) ) qw = *( const QWORD* )( fadt + 140 );
        const ACPI_SDT_HEADER* p = ( const ACPI_SDT_HEADER* ) qw;
        return p && memcmp( p->vcSignature, "DSDT", 4 ) == 0 ? p : NULL;
    }
    BOOL bXsdt = pstRSDP->stV1.bRevision >= 2 && pstRSDP->qwXsdtAddress;
    const ACPI_SDT_HEADER* pstRoot = ( const ACPI_SDT_HEADER* )( bXsdt ? pstRSDP->qwXsdtAddress : ( QWORD ) pstRSDP->stV1.dwRsdtAddress );
    if( pstRoot == NULL || pstRoot->dwLength < sizeof( ACPI_SDT_HEADER ) ) return NULL;
    const BYTE* pbEntry = ( const BYTE* )( pstRoot + 1 );
    int iSize = bXsdt ? 8 : 4;
    for( int i = 0 ; i < ( int )( ( pstRoot->dwLength - sizeof( ACPI_SDT_HEADER ) ) / iSize ) ; i++ )
    {
        QWORD qw = bXsdt ? *( const QWORD* )( pbEntry + i * 8 ) : *( const DWORD* )( pbEntry + i * 4 );
        const ACPI_SDT_HEADER* p = ( const ACPI_SDT_HEADER* ) qw;
        if( p == NULL || memcmp( p->vcSignature, pcSignature, 4 ) != 0 || ValidateACPISum( p, p->dwLength ) == FALSE ) continue;
        if( iIndex-- == 0 ) return p;
    }
    return NULL;
}

/**
 *  PC 전원 끄기
 *
 *  기능   : 1. 로그를 저장하고 인터럽트를 끈다
 *           2. FADT에서 PM1 제어 레지스터를 찾고, ACPI 모드가 아니면 켠다
 *           3. DSDT/SSDT에서 _S5_ 값을 찾아 레지스터에 쓴다. 안 꺼지면 흔한 값(7, 5, 0)도 차례로 시도한다
 *           4. 가상 머신(QEMU, Bochs, VirtualBox)의 전원 끄기 포트에도 써 본다
 *           돌아오지 않는다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → ACPI_Shutdown()
 *  호출하는 곳 : RunStartMenuItem(), Power_Task()
 *  호출하는 함수 : DebugLog_Flush(), ACPI_GetRSDP(), FindACPITable(), acpi_inw(), acpi_outb(), acpi_io_delay(), ACPI_SearchS5InTable(), memcmp(), acpi_outw()
 */
void ACPI_Shutdown( void )
{
    DriverGuard_Shutdown();
    DebugLog_Flush();
    __asm__ volatile ( "cli" );

    const ACPI_RSDP_V2* pstRSDP = ACPI_GetRSDP();
    if( pstRSDP != NULL )
    {
        const ACPI_SDT_HEADER* pstFADT = FindACPITable( pstRSDP, "FACP" );
        if( pstFADT != NULL && pstFADT->dwLength >= 72 )
        {
            const BYTE* fadt = ( const BYTE* ) pstFADT;
            DWORD dwDsdt32   = *( const DWORD* )( fadt + 40 );
            DWORD dwSmiCmd   = *( const DWORD* )( fadt + 48 );
            BYTE  bAcpiEn    = fadt[ 52 ];
            DWORD dwPm1aCnt  = *( const DWORD* )( fadt + 64 );
            DWORD dwPm1bCnt  = *( const DWORD* )( fadt + 68 );
            QWORD qwDsdt     = ( QWORD ) dwDsdt32;

            if( pstFADT->dwLength >= 148 )
            {
                QWORD qwXDsdt = *( const QWORD* )( fadt + 140 );
                if( qwXDsdt != 0 ) qwDsdt = qwXDsdt;
            }
            if( dwPm1aCnt == 0 && pstFADT->dwLength >= 184 && fadt[ 172 ] == 0x01 )
            {
                dwPm1aCnt = ( DWORD )( *( const QWORD* )( fadt + 176 ) );
            }
            if( dwPm1bCnt == 0 && pstFADT->dwLength >= 196 && fadt[ 184 ] == 0x01 )
            {
                dwPm1bCnt = ( DWORD )( *( const QWORD* )( fadt + 188 ) );
            }

            /* Ensure hardware is in ACPI mode (SCI_EN = bit 0 of PM1a_CNT) */
            // [비트] 비트 0(SCI_EN)이 0이면 아직 ACPI 모드가 아니다
            if( dwPm1aCnt != 0 && ( acpi_inw( ( WORD ) dwPm1aCnt ) & 0x0001 ) == 0 )
            {
                if( dwSmiCmd != 0 && bAcpiEn != 0 )
                {
                    acpi_outb( ( WORD ) dwSmiCmd, bAcpiEn );
                    for( int spin = 0 ; spin < 100000 ; spin++ )
                    {
                        // [비트] SCI_EN이 켜질 때까지 기다린다
                        if( acpi_inw( ( WORD ) dwPm1aCnt ) & 0x0001 ) break;
                        acpi_io_delay( 4 );
                    }
                }
            }

            WORD wSlpA = 5, wSlpB = 5;
            BOOL bFoundS5 = FALSE;
            if( qwDsdt != 0 )
            {
                bFoundS5 = ACPI_SearchS5InTable( ( const ACPI_SDT_HEADER* ) qwDsdt, &wSlpA, &wSlpB );
            }

            /* Also scan SSDT tables in XSDT/RSDT if _S5_ was not in DSDT */
            if( !bFoundS5 && pstRSDP->stV1.bRevision >= 2 && pstRSDP->qwXsdtAddress != 0 )
            {
                const ACPI_SDT_HEADER* pstXSDT = ( const ACPI_SDT_HEADER* ) pstRSDP->qwXsdtAddress;
                if( memcmp( pstXSDT->vcSignature, "XSDT", 4 ) == 0 )
                {
                    const QWORD* pqw = ( const QWORD* )( ( const BYTE* ) pstXSDT + sizeof( ACPI_SDT_HEADER ) );
                    DWORD cnt = ( pstXSDT->dwLength - sizeof( ACPI_SDT_HEADER ) ) / sizeof( QWORD );
                    for( DWORD i = 0 ; i < cnt && !bFoundS5 ; i++ )
                    {
                        const ACPI_SDT_HEADER* tbl = ( const ACPI_SDT_HEADER* ) pqw[ i ];
                        if( tbl != NULL && memcmp( tbl->vcSignature, "SSDT", 4 ) == 0 )
                            bFoundS5 = ACPI_SearchS5InTable( tbl, &wSlpA, &wSlpB );
                    }
                }
            }

            if( dwPm1aCnt != 0 )
            {
                // [비트] 비트 9와 1~0만 남기고 나머지는 지운다 (SLP_TYP, SLP_EN 자리를 비운다)
                WORD wBaseA = acpi_inw( ( WORD ) dwPm1aCnt ) & 0x0203;
                // [비트] SLP_TYP(비트 12~10)에 _S5_ 값을 넣고 SLP_EN(비트 13)을 켜면 전원이 꺼진다
                acpi_outw( ( WORD ) dwPm1aCnt, wBaseA | ( WORD )( ( wSlpA << 10 ) | ( 1U << 13 ) ) );
                if( dwPm1bCnt != 0 )
                {
                    // [비트] 두 번째 레지스터(PM1b)가 있으면 같은 방법으로 쓴다
                    WORD wBaseB = acpi_inw( ( WORD ) dwPm1bCnt ) & 0x0203;
                    // [비트] PM1b의 SLP_TYP과 SLP_EN
                    acpi_outw( ( WORD ) dwPm1bCnt, wBaseB | ( WORD )( ( wSlpB << 10 ) | ( 1U << 13 ) ) );
                }
                acpi_io_delay( 50000 );

                /* Fallback common Intel PCH (7, 5) / AMD FCH (5, 0) S5 types if still running */
                const WORD vwTry[ 3 ] = { 7, 5, 0 };
                for( int t = 0 ; t < 3 ; t++ )
                {
                    // [비트] 흔한 SLP_TYP 값을 차례로 써 본다
                    acpi_outw( ( WORD ) dwPm1aCnt, wBaseA | ( WORD )( ( vwTry[ t ] << 10 ) | ( 1U << 13 ) ) );
                    if( dwPm1bCnt != 0 )
                        // [비트] PM1b에도 같은 값을 쓴다
                        acpi_outw( ( WORD ) dwPm1bCnt, ( WORD )( ( vwTry[ t ] << 10 ) | ( 1U << 13 ) ) );
                    acpi_io_delay( 25000 );
                }
            }
        }
    }

    /* Virtual machine ACPI power-off ports (QEMU / Bochs / VirtualBox) */
    acpi_outw( 0x604,  0x2000 );
    acpi_outw( 0xB004, 0x2000 );
    acpi_outw( 0x4004, 0x3400 );

    while( 1 )
    {
        __asm__ volatile ( "cli; hlt" );
    }
}

/**
 *  PC 다시 시작
 *
 *  기능   : 될 때까지 네 가지 방법을 차례로 쓴다: ACPI 리셋 레지스터 → 포트 0xCF9 → 키보드 컨트롤러 리셋 → IDT를 비우고
 *           예외를 일으켜 CPU를 강제로 리셋(트리플 폴트). 돌아오지 않는다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessStartMenuEvent() → RunStartMenuItem() → ACPI_Reboot()
 *  호출하는 곳 : Reboot(), RunStartMenuItem()
 *  호출하는 함수 : DebugLog_Flush(), ACPI_GetRSDP(), FindACPITable(), acpi_outb(), acpi_io_delay(), acpi_outl(), acpi_inb()
 */
void ACPI_Reboot( void )
{
    DriverGuard_Shutdown();
    DebugLog_Flush();
    __asm__ volatile ( "cli" );

    /* 1. ACPI 2.0+ FADT RESET_REG (offset 116 GAS + offset 128 ResetValue) */
    const ACPI_RSDP_V2* pstRSDP = ACPI_GetRSDP();
    if( pstRSDP != NULL )
    {
        const ACPI_SDT_HEADER* pstFADT = FindACPITable( pstRSDP, "FACP" );
        if( pstFADT != NULL && pstFADT->dwLength >= 129 )
        {
            const BYTE* fadt = ( const BYTE* ) pstFADT;
            DWORD dwFlags = *( const DWORD* )( fadt + 112 );
            // [비트] 비트 10 : 리셋 레지스터를 지원한다
            if( dwFlags & ( 1U << 10 ) ) /* RESET_REG_SUP */
            {
                BYTE  bSpaceId = fadt[ 116 ];
                QWORD qwAddr   = *( const QWORD* )( fadt + 120 );
                BYTE  bVal     = fadt[ 128 ];
                if( qwAddr != 0 )
                {
                    if( bSpaceId == 0x01 ) /* System I/O */
                    {
                        acpi_outb( ( WORD ) qwAddr, bVal );
                        acpi_io_delay( 20000 );
                    }
                    else if( bSpaceId == 0x00 ) /* System Memory */
                    {
                        *( volatile BYTE* ) qwAddr = bVal;
                        acpi_io_delay( 20000 );
                    }
                    else if( bSpaceId == 0x02 ) /* PCI Config Space (Bus 0) */
                    {
                        // [비트] PCI 장치 번호는 주소의 비트 36~32에 있다
                        DWORD dev  = ( DWORD )( ( qwAddr >> 32 ) & 0x1FU );
                        // [비트] PCI 기능 번호는 비트 18~16에 있다
                        DWORD func = ( DWORD )( ( qwAddr >> 16 ) & 0x07U );
                        // [비트] 레지스터 번호는 아래 8비트다
                        DWORD reg  = ( DWORD )( qwAddr & 0xFFU );
                        // [비트] PCI 설정 주소 : 사용(비트 31) + 장치 << 11 + 기능 << 8 + 4바이트 단위 레지스터
                        DWORD cf8  = 0x80000000U | ( dev << 11 ) | ( func << 8 ) | ( reg & 0xFCU );
                        acpi_outl( 0xCF8, cf8 );
                        // [비트] 4바이트 안에서 몇 번째 바이트인지 아래 2비트로 고른다
                        acpi_outb( ( WORD )( 0xCFC + ( reg & 3U ) ), bVal );
                        acpi_io_delay( 20000 );
                    }
                }
            }
        }
    }

    /* 2. Intel/AMD PCI Reset Control Register (0xCF9): arm (0x02) -> full reset (0x06 / 0x0E) */
    // [비트] 리셋 비트(1, 2)를 지운다
    BYTE bCf9 = acpi_inb( 0xCF9 ) & ( BYTE )( ~0x06 );
    // [비트] 비트 1 : 전체 리셋을 준비한다
    acpi_outb( 0xCF9, bCf9 | 0x02 );
    acpi_io_delay( 4000 );
    // [비트] 비트 1과 2를 켜면 리셋된다
    acpi_outb( 0xCF9, bCf9 | 0x06 );
    acpi_io_delay( 20000 );
    acpi_outb( 0xCF9, 0x0E );
    acpi_io_delay( 20000 );

    /* 3. Legacy 8042 Keyboard Controller CPU Reset Pulse (0x64 <- 0xFE) */
    for( int i = 0 ; i < 0x4000 ; i++ )
    {
        // [비트] 비트 1(입력 버퍼 참)이 꺼질 때까지 기다린다
        if( ( acpi_inb( 0x64 ) & 0x02 ) == 0 ) break;
    }
    acpi_outb( 0x64, 0xFE );
    acpi_io_delay( 20000 );

    /* 4. Guaranteed CPU Triple-Fault Reset via Null IDTR */
    struct { WORD wLimit; QWORD qwBase; } __attribute__((packed)) stNullIdtr = { 0, 0 };
    __asm__ volatile ( "lidt %0\n\tint3" : : "m"( stNullIdtr ) );

    while( 1 )
    {
        __asm__ volatile ( "cli; hlt" );
    }
}
