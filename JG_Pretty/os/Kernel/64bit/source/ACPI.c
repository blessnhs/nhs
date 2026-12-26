/**
 *  file    ACPI.c
 *  brief   ACPI RSDP / RSDT / XSDT / MADT (APIC) parser for UEFI SMP & I/O APIC
 */

#include "ACPI.h"
#include "UEFIBootInfo.h"
#include "Utility.h"
#include "Console.h"
#include "DebugLog.h"

static ACPIINFO gs_stACPIInfo = { 0, };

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

static ACPI_SDT_HEADER* FindACPITable( const ACPI_RSDP_V2* pstRSDP, const char* pcSignature )
{
    DWORD i;
    DWORD dwEntryCount;

    // Prefer ACPI 2.0+ XSDT (64-bit physical pointers)
    if( ( pstRSDP->stV1.bRevision >= 2 ) && ( pstRSDP->qwXsdtAddress != 0 ) )
    {
        ACPI_SDT_HEADER* pstXSDT = ( ACPI_SDT_HEADER* ) pstRSDP->qwXsdtAddress;
        if( ( MemCmp( pstXSDT->vcSignature, "XSDT", 4 ) == 0 ) &&
            ( pstXSDT->dwLength >= sizeof( ACPI_SDT_HEADER ) ) &&
            ( ValidateACPISum( pstXSDT, pstXSDT->dwLength ) == TRUE ) )
        {
            QWORD* pqwEntries = ( QWORD* )( ( BYTE* ) pstXSDT + sizeof( ACPI_SDT_HEADER ) );
            dwEntryCount = ( pstXSDT->dwLength - sizeof( ACPI_SDT_HEADER ) ) / sizeof( QWORD );

            for( i = 0 ; i < dwEntryCount ; i++ )
            {
                ACPI_SDT_HEADER* pstTable = ( ACPI_SDT_HEADER* ) pqwEntries[ i ];
                if( ( pstTable != NULL ) &&
                    ( MemCmp( pstTable->vcSignature, pcSignature, 4 ) == 0 ) &&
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
        ACPI_SDT_HEADER* pstRSDT = ( ACPI_SDT_HEADER* )( ( QWORD ) pstRSDP->stV1.dwRsdtAddress & 0xFFFFFFFFULL );
        if( ( MemCmp( pstRSDT->vcSignature, "RSDT", 4 ) == 0 ) &&
            ( pstRSDT->dwLength >= sizeof( ACPI_SDT_HEADER ) ) &&
            ( ValidateACPISum( pstRSDT, pstRSDT->dwLength ) == TRUE ) )
        {
            DWORD* pdwEntries = ( DWORD* )( ( BYTE* ) pstRSDT + sizeof( ACPI_SDT_HEADER ) );
            dwEntryCount = ( pstRSDT->dwLength - sizeof( ACPI_SDT_HEADER ) ) / sizeof( DWORD );

            for( i = 0 ; i < dwEntryCount ; i++ )
            {
                ACPI_SDT_HEADER* pstTable = ( ACPI_SDT_HEADER* )( ( QWORD ) pdwEntries[ i ] & 0xFFFFFFFFULL );
                if( ( pstTable != NULL ) &&
                    ( MemCmp( pstTable->vcSignature, pcSignature, 4 ) == 0 ) &&
                    ( ValidateACPISum( pstTable, pstTable->dwLength ) == TRUE ) )
                {
                    return pstTable;
                }
            }
        }
    }

    return NULL;
}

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

    MemSet( &gs_stACPIInfo, 0, sizeof( ACPIINFO ) );

    pstUEFIInfo = GetUEFIBootInfo();
    if( ( pstUEFIInfo == NULL ) ||
        ( ( pstUEFIInfo->dwFlags & UEFI_BOOTFLAG_ACPI_VALID ) == 0 ) ||
        ( pstUEFIInfo->qwACPIRSDPAddress == 0 ) )
    {
        return FALSE;
    }

    pstRSDP = ( ACPI_RSDP_V2* ) pstUEFIInfo->qwACPIRSDPAddress;
    if( MemCmp( pstRSDP->stV1.vcSignature, "RSD PTR ", 8 ) != 0 )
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
    gs_stACPIInfo.qwLocalAPICAddress = ( QWORD ) pstMADT->dwLocalAPICAddress & 0xFFFFFFFFULL;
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

BOOL IsACPIAvailable( void )
{
    return gs_stACPIInfo.bValid;
}

ACPIINFO* GetACPIInfo( void )
{
    return &gs_stACPIInfo;
}

static inline BYTE acpi_inb( WORD wPort )
{
    BYTE bVal;
    __asm__ volatile ( "inb %1, %0" : "=a"( bVal ) : "Nd"( wPort ) );
    return bVal;
}

static inline void acpi_outb( WORD wPort, BYTE bVal )
{
    __asm__ volatile ( "outb %0, %1" : : "a"( bVal ), "Nd"( wPort ) );
}

static inline WORD acpi_inw( WORD wPort )
{
    WORD wVal;
    __asm__ volatile ( "inw %1, %0" : "=a"( wVal ) : "Nd"( wPort ) );
    return wVal;
}

static inline void acpi_outw( WORD wPort, WORD wVal )
{
    __asm__ volatile ( "outw %0, %1" : : "a"( wVal ), "Nd"( wPort ) );
}

static inline void acpi_outl( WORD wPort, DWORD dwVal )
{
    __asm__ volatile ( "outl %0, %1" : : "a"( dwVal ), "Nd"( wPort ) );
}

static inline void acpi_io_delay( int loops )
{
    for( volatile int i = 0 ; i < loops ; i++ )
    {
        __asm__ volatile ( "outb %%al, $0x80" : : "a"( ( BYTE ) 0 ) );
    }
}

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
        *pwOut = ( WORD ) p[ 0 ] | ( ( WORD ) p[ 1 ] << 8 );
        p += 2;
    }
    else if( op == 0x0C ) /* DWordPrefix */
    {
        if( p + 4 > pbEnd ) return FALSE;
        *pwOut = ( WORD ) p[ 0 ] | ( ( WORD ) p[ 1 ] << 8 );
        p += 4;
    }
    else if( op == 0x0E ) /* QWordPrefix */
    {
        if( p + 8 > pbEnd ) return FALSE;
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

        *pwSlpTypA = wA & 0x07;
        *pwSlpTypB = wB & 0x07;
        return TRUE;
    }
    return FALSE;
}

static const ACPI_RSDP_V2* ACPI_GetRSDP( void )
{
    if( gs_stACPIInfo.qwRSDPAddress != 0 )
        return ( const ACPI_RSDP_V2* ) gs_stACPIInfo.qwRSDPAddress;
    UEFIBOOTINFO* pstUEFIInfo = GetUEFIBootInfo();
    if( pstUEFIInfo != NULL && ( pstUEFIInfo->dwFlags & UEFI_BOOTFLAG_ACPI_VALID ) && pstUEFIInfo->qwACPIRSDPAddress != 0 )
        return ( const ACPI_RSDP_V2* ) pstUEFIInfo->qwACPIRSDPAddress;
    return NULL;
}

const void* ACPI_GetTable( const char* pcSignature, int iIndex )
{
    const ACPI_RSDP_V2* pstRSDP = ACPI_GetRSDP();
    if( pstRSDP == NULL ) return NULL;
    if( MemCmp( pcSignature, "DSDT", 4 ) == 0 )
    {
        const BYTE* fadt = ( const BYTE* ) FindACPITable( pstRSDP, "FACP" );
        if( fadt == NULL || iIndex ) return NULL;
        QWORD qw = *( const DWORD* )( fadt + 40 );
        if( ( ( const ACPI_SDT_HEADER* ) fadt )->dwLength >= 148 && *( const QWORD* )( fadt + 140 ) ) qw = *( const QWORD* )( fadt + 140 );
        const ACPI_SDT_HEADER* p = ( const ACPI_SDT_HEADER* ) qw;
        return p && MemCmp( p->vcSignature, "DSDT", 4 ) == 0 ? p : NULL;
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
        if( p == NULL || MemCmp( p->vcSignature, pcSignature, 4 ) != 0 || ValidateACPISum( p, p->dwLength ) == FALSE ) continue;
        if( iIndex-- == 0 ) return p;
    }
    return NULL;
}

void ACPI_Shutdown( void )
{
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
            if( dwPm1aCnt != 0 && ( acpi_inw( ( WORD ) dwPm1aCnt ) & 0x0001 ) == 0 )
            {
                if( dwSmiCmd != 0 && bAcpiEn != 0 )
                {
                    acpi_outb( ( WORD ) dwSmiCmd, bAcpiEn );
                    for( int spin = 0 ; spin < 100000 ; spin++ )
                    {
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
                if( MemCmp( pstXSDT->vcSignature, "XSDT", 4 ) == 0 )
                {
                    const QWORD* pqw = ( const QWORD* )( ( const BYTE* ) pstXSDT + sizeof( ACPI_SDT_HEADER ) );
                    DWORD cnt = ( pstXSDT->dwLength - sizeof( ACPI_SDT_HEADER ) ) / sizeof( QWORD );
                    for( DWORD i = 0 ; i < cnt && !bFoundS5 ; i++ )
                    {
                        const ACPI_SDT_HEADER* tbl = ( const ACPI_SDT_HEADER* ) pqw[ i ];
                        if( tbl != NULL && MemCmp( tbl->vcSignature, "SSDT", 4 ) == 0 )
                            bFoundS5 = ACPI_SearchS5InTable( tbl, &wSlpA, &wSlpB );
                    }
                }
            }

            if( dwPm1aCnt != 0 )
            {
                WORD wBaseA = acpi_inw( ( WORD ) dwPm1aCnt ) & 0x0203;
                acpi_outw( ( WORD ) dwPm1aCnt, wBaseA | ( WORD )( ( wSlpA << 10 ) | ( 1U << 13 ) ) );
                if( dwPm1bCnt != 0 )
                {
                    WORD wBaseB = acpi_inw( ( WORD ) dwPm1bCnt ) & 0x0203;
                    acpi_outw( ( WORD ) dwPm1bCnt, wBaseB | ( WORD )( ( wSlpB << 10 ) | ( 1U << 13 ) ) );
                }
                acpi_io_delay( 50000 );

                /* Fallback common Intel PCH (7, 5) / AMD FCH (5, 0) S5 types if still running */
                const WORD vwTry[ 3 ] = { 7, 5, 0 };
                for( int t = 0 ; t < 3 ; t++ )
                {
                    acpi_outw( ( WORD ) dwPm1aCnt, wBaseA | ( WORD )( ( vwTry[ t ] << 10 ) | ( 1U << 13 ) ) );
                    if( dwPm1bCnt != 0 )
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

void ACPI_Reboot( void )
{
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
                        DWORD dev  = ( DWORD )( ( qwAddr >> 32 ) & 0x1FU );
                        DWORD func = ( DWORD )( ( qwAddr >> 16 ) & 0x07U );
                        DWORD reg  = ( DWORD )( qwAddr & 0xFFU );
                        DWORD cf8  = 0x80000000U | ( dev << 11 ) | ( func << 8 ) | ( reg & 0xFCU );
                        acpi_outl( 0xCF8, cf8 );
                        acpi_outb( ( WORD )( 0xCFC + ( reg & 3U ) ), bVal );
                        acpi_io_delay( 20000 );
                    }
                }
            }
        }
    }

    /* 2. Intel/AMD PCI Reset Control Register (0xCF9): arm (0x02) -> full reset (0x06 / 0x0E) */
    BYTE bCf9 = acpi_inb( 0xCF9 ) & ( BYTE )( ~0x06 );
    acpi_outb( 0xCF9, bCf9 | 0x02 );
    acpi_io_delay( 4000 );
    acpi_outb( 0xCF9, bCf9 | 0x06 );
    acpi_io_delay( 20000 );
    acpi_outb( 0xCF9, 0x0E );
    acpi_io_delay( 20000 );

    /* 3. Legacy 8042 Keyboard Controller CPU Reset Pulse (0x64 <- 0xFE) */
    for( int i = 0 ; i < 0x4000 ; i++ )
    {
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
