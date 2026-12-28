/**
 *  file    UEFIBootInfo.h
 *  brief   Shared boot handoff structure between BootUEFI (BOOTX64.EFI) and 64-bit Kernel
 */
/**
 *  파일 : UEFIBootInfo.h
 *
 *  전체 기능 : 부트로더(BOOTX64.EFI)가 커널에 넘겨주는 부팅 정보 구조체
 *    부트로더는 ExitBootServices() 뒤에 이 구조체를 물리 주소 0x8000에 놓고, 커널은 GetUEFIBootInfo()로 읽는다
 *    화면(GOP), ACPI 시작 표, 메모리 크기, AP 시작 코드의 위치가 들어 있다
 *    두 프로그램이 같은 파일을 쓰므로 칸의 순서를 바꾸면 부트로더도 다시 빌드해 서명해야 한다
 *    예전 부트로더와 맞지 않는 칸을 읽지 않도록 dwVersion을 확인한다
 *
 *  이 파일을 쓰는 곳 : DebugLog.c, ACPI.c, HighMemory.c, Main.c, Window.c, PCI.c, Utility.c, WindowManagerTask.c, MPConfigruationTable.c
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
#define UEFI_BOOTINFO_VERSION           3

// Feature flags in dwFlags
// [비트] 화면 정보(GOP)가 들어 있다
#define UEFI_BOOTFLAG_GOP_VALID         ( 1U << 0 )
// [비트] ACPI RSDP 주소가 들어 있다
#define UEFI_BOOTFLAG_ACPI_VALID        ( 1U << 1 )
// [비트] 메모리 지도 요약이 들어 있다
#define UEFI_BOOTFLAG_MEMMAP_VALID      ( 1U << 2 )
// [비트] AP 시작 코드를 0x10000에 놓았다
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

    // Version 3: a second monitor that has its own framebuffer (qwSecondBase is 0 when there is none)
    UEFI_U64 qwSecondBase;
    UEFI_U64 qwSecondSize;
    UEFI_U32 dwSecondWidth;
    UEFI_U32 dwSecondHeight;
    UEFI_U32 dwSecondPixelsPerScanLine;
    UEFI_U32 dwSecondPixelFormat;
    UEFI_U32 dwGopCount;        // monitors that the firmware reported (for the log)
    UEFI_U32 dwReserved1;
} UEFIBOOTINFO;

#pragma pack( pop )

#ifndef __BOOT_UEFI__
/**
 *  부팅 정보 구조체 얻기
 *
 *  기능   : 0x8000에 "UEFIJGOS" 표시가 있을 때만 주소를 돌려준다. BIOS로 부팅했다면 표시가 없다
 *  입력   : 없음
 *  반환   : UEFIBOOTINFO* - 부팅 정보의 주소, UEFI 부팅이 아니면 NULL
 *  콜스택 : 부트로더 → START → Main() → GetUEFIBootInfo()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_ReportNested() → DebugLog_DrawCrashLines() → GetUEFIBootInfo()
 *  호출하는 곳 : IsUEFIBoot(), InitializeACPI(), ACPI_GetRSDP(), DebugLog_DrawCrashLines(), dbg_draw_crash_status(), dbg_draw_freeze_banner(), InitializeHighMemory(), GetInstalledRAMSize() 외 6곳
 */
static inline UEFIBOOTINFO* GetUEFIBootInfo( void )
{
    UEFIBOOTINFO* pstInfo = ( UEFIBOOTINFO* ) UEFI_BOOTINFO_ADDRESS;
    if( pstInfo->qwMagic == UEFI_BOOTINFO_MAGIC )
    {
        return pstInfo;
    }
    return NULL;
}

/**
 *  UEFI로 부팅했는가
 *
 *  입력   : 없음
 *  반환   : BOOL - UEFI 부팅이면 TRUE, 아니면 FALSE
 *  콜스택 : 부트로더 → START → Main() → IsUEFIBoot()
 *  호출하는 곳 : AnalysisMPConfigurationTable(), Main()
 *  호출하는 함수 : GetUEFIBootInfo()
 */
static inline BOOL IsUEFIBoot( void )
{
    return ( GetUEFIBootInfo() != NULL ) ? TRUE : FALSE;
}
#endif

#endif /* __UEFIBOOTINFO_H__ */
