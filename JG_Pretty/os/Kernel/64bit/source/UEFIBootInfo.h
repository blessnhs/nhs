/**
 *  file    UEFIBootInfo.h
 *  brief   Shared boot handoff structure between BootUEFI (BOOTX64.EFI) and 64-bit Kernel
 */

#ifndef __UEFIBOOTINFO_H__
#define __UEFIBOOTINFO_H__

#ifdef __BOOT_UEFI__
typedef unsigned char       UEFI_U8;
typedef unsigned short      UEFI_U16;
typedef unsigned int        UEFI_U32;
typedef unsigned long long  UEFI_U64;
#else
#include "Types.h"
typedef BYTE                UEFI_U8;
typedef WORD                UEFI_U16;
typedef DWORD               UEFI_U32;
typedef QWORD               UEFI_U64;
#endif

// Fixed physical address where BootUEFI places UEFIBOOTINFO after ExitBootServices()
// Legacy BootLoader occupies 0x7C00..0x7DFF and VBE ModeInfoBlock occupies 0x7E00..0x7EFF
#define UEFI_BOOTINFO_ADDRESS           0x8000ULL
#define UEFI_BOOTINFO_MAGIC             0x554546494A474F53ULL   // "UEFIJGOS"
#define UEFI_BOOTINFO_VERSION           2

// Feature flags in dwFlags
#define UEFI_BOOTFLAG_GOP_VALID         ( 1U << 0 )
#define UEFI_BOOTFLAG_ACPI_VALID        ( 1U << 1 )
#define UEFI_BOOTFLAG_MEMMAP_VALID      ( 1U << 2 )
#define UEFI_BOOTFLAG_AP_TRAMPOLINE     ( 1U << 3 )

// Pixel formats reported by UEFI GOP
#define UEFI_PIXELFORMAT_RGBX8888       0   // PixelRedGreenBlueReserved8BitPerColor
#define UEFI_PIXELFORMAT_BGRX8888       1   // PixelBlueGreenRedReserved8BitPerColor
#define UEFI_PIXELFORMAT_BITMASK        2   // PixelBitMask
#define UEFI_PIXELFORMAT_RGB565         3   // Legacy 16-bit RGB565

// Physical addresses shared with Kernel64
#define UEFI_AP_TRAMPOLINE_ADDRESS      0x10000ULL
#define UEFI_PAGETABLE_ADDRESS          0x100000ULL
#define UEFI_KERNEL64_ADDRESS           0x200000ULL
#define UEFI_KERNEL64_STACK_TOP         0x6FFFF8ULL

#pragma pack( push, 1 )

typedef struct kUEFIBootInfoStruct
{
    UEFI_U64 qwMagic;
    UEFI_U32 dwVersion;
    UEFI_U32 dwFlags;

    // GOP linear framebuffer information
    UEFI_U64 qwFramebufferBase;
    UEFI_U64 qwFramebufferSize;
    UEFI_U32 dwHorizontalResolution;
    UEFI_U32 dwVerticalResolution;
    UEFI_U32 dwPixelsPerScanLine;
    UEFI_U32 dwBitsPerPixel;
    UEFI_U32 dwPixelFormat;
    UEFI_U32 dwRedMask;
    UEFI_U32 dwGreenMask;
    UEFI_U32 dwBlueMask;

    // ACPI RSDP pointer from UEFI Configuration Table
    UEFI_U64 qwACPIRSDPAddress;
    UEFI_U32 dwACPIRevision;
    UEFI_U32 dwReserved0;

    // Memory map summary from UEFI GetMemoryMap()
    UEFI_U64 qwTotalRAMMB;
    UEFI_U64 qwHighestUsableAddress;
    UEFI_U64 qwMemoryMapEntryCount;

    // 16-bit -> 64-bit AP startup trampoline physical address (0x10000)
    UEFI_U64 qwAPTrampolineAddress;

    // Version 2: all RAM of the PC, and the largest part between 4GB and 64GB (mapped write-back)
    UEFI_U64 qwInstalledRAMMB;
    UEFI_U64 qwHighRAMBase;
    UEFI_U64 qwHighRAMSize;
} UEFIBOOTINFO;

#pragma pack( pop )

#ifndef __BOOT_UEFI__
static inline UEFIBOOTINFO* GetUEFIBootInfo( void )
{
    UEFIBOOTINFO* pstInfo = ( UEFIBOOTINFO* ) UEFI_BOOTINFO_ADDRESS;
    if( pstInfo->qwMagic == UEFI_BOOTINFO_MAGIC )
    {
        return pstInfo;
    }
    return NULL;
}

static inline BOOL IsUEFIBoot( void )
{
    return ( GetUEFIBootInfo() != NULL ) ? TRUE : FALSE;
}
#endif

#endif /* __UEFIBOOTINFO_H__ */
