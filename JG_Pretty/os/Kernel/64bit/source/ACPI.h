/**
 *  file    ACPI.h
 *  brief   ACPI RSDP / RSDT / XSDT / MADT (APIC) parser for UEFI SMP & I/O APIC
 */
/**
 *  파일 : ACPI.h
 *
 *  전체 기능 : ACPI 표의 구조체, MADT 기록의 종류와 플래그
 *    구조체는 표의 모양 그대로 pack(1)로 만든다
 */

#ifndef __ACPI_H__
#define __ACPI_H__

#include "Types.h"
#include "MultiProcessor.h"

#define ACPI_MAX_ISA_IRQ                16

// MADT Interrupt Controller Structure Types
#define ACPI_MADT_TYPE_LOCAL_APIC           0
#define ACPI_MADT_TYPE_IO_APIC              1
#define ACPI_MADT_TYPE_INT_SRC_OVERRIDE     2
#define ACPI_MADT_TYPE_NMI_SOURCE           3
#define ACPI_MADT_TYPE_LOCAL_APIC_NMI       4
#define ACPI_MADT_TYPE_LOCAL_APIC_OVERRIDE  5
#define ACPI_MADT_TYPE_LOCAL_X2APIC         9

// MADT Flags
// [비트] 비트 0 : 8259 PIC이 함께 있다
#define ACPI_MADT_FLAG_PCAT_COMPAT          ( 1U << 0 )

// MADT Local APIC Flags
// [비트] 비트 0 : 켜져 있는 코어
#define ACPI_LAPIC_FLAG_ENABLED             ( 1U << 0 )
// [비트] 비트 1 : 지금은 꺼져 있지만 켤 수 있는 코어
#define ACPI_LAPIC_FLAG_ONLINE_CAPABLE      ( 1U << 1 )

// MADT MPS INTI Flags
#define ACPI_INTI_POLARITY_MASK             0x03
#define ACPI_INTI_POLARITY_CONFORM          0x00
#define ACPI_INTI_POLARITY_ACTIVE_HIGH      0x01
#define ACPI_INTI_POLARITY_ACTIVE_LOW       0x03

#define ACPI_INTI_TRIGGER_MASK              0x0C
#define ACPI_INTI_TRIGGER_CONFORM           0x00
#define ACPI_INTI_TRIGGER_EDGE              0x04
#define ACPI_INTI_TRIGGER_LEVEL             0x0C

#pragma pack( push, 1 )

typedef struct kACPIRSDPv1Struct
{
    char  vcSignature[ 8 ];         // "RSD PTR "
    BYTE  bChecksum;
    char  vcOEMID[ 6 ];
    BYTE  bRevision;                // 0 = ACPI 1.0, >=2 = ACPI 2.0+
    DWORD dwRsdtAddress;
} ACPI_RSDP_V1;

typedef struct kACPIRSDPv2Struct
{
    ACPI_RSDP_V1 stV1;
    DWORD dwLength;
    QWORD qwXsdtAddress;
    BYTE  bExtendedChecksum;
    BYTE  vbReserved[ 3 ];
} ACPI_RSDP_V2;

typedef struct kACPISDTHeaderStruct
{
    char  vcSignature[ 4 ];
    DWORD dwLength;
    BYTE  bRevision;
    BYTE  bChecksum;
    char  vcOEMID[ 6 ];
    char  vcOEMTableID[ 8 ];
    DWORD dwOEMRevision;
    DWORD dwCreatorID;
    DWORD dwCreatorRevision;
} ACPI_SDT_HEADER;

typedef struct kACPIMADTHeaderStruct
{
    ACPI_SDT_HEADER stHeader;
    DWORD dwLocalAPICAddress;
    DWORD dwFlags;
} ACPI_MADT_HEADER;

typedef struct kACPIMADTRecordHeaderStruct
{
    BYTE bType;
    BYTE bLength;
} ACPI_MADT_RECORD_HEADER;

typedef struct kACPIMADTLocalAPICStruct
{
    ACPI_MADT_RECORD_HEADER stHeader;
    BYTE  bACPIProcessorUID;
    BYTE  bAPICID;
    DWORD dwFlags;
} ACPI_MADT_LOCAL_APIC;

typedef struct kACPIMADTIOAPICStruct
{
    ACPI_MADT_RECORD_HEADER stHeader;
    BYTE  bIOAPICID;
    BYTE  bReserved;
    DWORD dwIOAPICAddress;
    DWORD dwGlobalSystemInterruptBase;
} ACPI_MADT_IO_APIC;

typedef struct kACPIMADTIntSrcOverrideStruct
{
    ACPI_MADT_RECORD_HEADER stHeader;
    BYTE  bBus;                     // 0 = ISA
    BYTE  bSource;                  // Bus-relative IRQ
    DWORD dwGlobalSystemInterrupt;  // I/O APIC INTIN (GSI)
    WORD  wFlags;
} ACPI_MADT_INT_SRC_OVERRIDE;

typedef struct kACPIMADTLocalAPICOverrideStruct
{
    ACPI_MADT_RECORD_HEADER stHeader;
    WORD  wReserved;
    QWORD qwLocalAPICAddress;
} ACPI_MADT_LOCAL_APIC_OVERRIDE;

typedef struct kACPIMADTLocalX2APICStruct
{
    ACPI_MADT_RECORD_HEADER stHeader;
    WORD  wReserved;
    DWORD dwX2APICID;
    DWORD dwFlags;
    DWORD dwACPIProcessorUID;
} ACPI_MADT_LOCAL_X2APIC;

#pragma pack( pop )

typedef struct kACPIISAOverrideStruct
{
    BOOL  bOverridden;
    DWORD dwGSI;
    WORD  wFlags;
} ACPI_ISA_OVERRIDE;

typedef struct kACPIInfoStruct
{
    BOOL  bValid;
    BOOL  bHasDual8259PIC;
    QWORD qwRSDPAddress;
    QWORD qwLocalAPICAddress;
    QWORD qwIOAPICAddress;
    BYTE  bIOAPICID;
    DWORD dwIOAPICGSIBase;
    int   iProcessorCount;
    int   iTotalDetectedProcessors;
    DWORD vdwAPICIDs[ MAXPROCESSORCOUNT ];
    ACPI_ISA_OVERRIDE vstISAOverride[ ACPI_MAX_ISA_IRQ ];
} ACPIINFO;

BOOL InitializeACPI( void );
BOOL IsACPIAvailable( void );
ACPIINFO* GetACPIInfo( void );
const void* ACPI_GetTable( const char* pcSignature, int iIndex );    // also "DSDT". NULL = no more
void ACPI_Shutdown( void );
void ACPI_Reboot( void );

#endif /* __ACPI_H__ */
