/**
 *  file    ACPI.c
 *  brief   ACPI RSDP / RSDT / XSDT / MADT (APIC) parser for UEFI SMP & I/O APIC
 */

#include "ACPI.h"
#include "UEFIBootInfo.h"
#include "Utility.h"
#include "Console.h"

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
