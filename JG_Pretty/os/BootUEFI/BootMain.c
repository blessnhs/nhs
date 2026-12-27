/**
 *  file    BootMain.c
 *  brief   Standalone UEFI x86_64 Bootloader (BOOTX64.EFI) for JG_Pretty OS
 *          Loads Kernel64.bin, configures GOP 32bpp graphics, locates ACPI RSDP,
 *          summarizes UEFI memory map, installs 16->64-bit AP trampoline at 0x10000,
 *          builds 64GB identity page tables at 0x100000, and transfers control to 0x200000.
 */

#define __BOOT_UEFI__
#include "efi.h"
#include "../Kernel/64bit/source/UEFIBootTrace.h"
#include "APTrampolineBin.h"

// UEFI Secure Boot SBAT metadata section (required by Microsoft-signed shim 15.8+)
__attribute__((section(".sbat"), used))
static const char g_szSbatMetadata[] =
    "sbat,1,SBAT Version,sbat,1,https://github.com/rhboot/shim/blob/main/SBAT.md\n"
    "jgos,1,JG OS,jgos,1.0,https://jgos.local\n";

// Legacy compatibility addresses read by Kernel64
#define LEGACY_BSP_FLAG_ADDR        0x7C09ULL
#define LEGACY_GRAPHIC_FLAG_ADDR    0x7C0AULL
#define LEGACY_VBE_INFO_ADDR        0x7E00ULL

// Page table flags
#define PT_FLAG_P       (1ULL << 0)
#define PT_FLAG_RW      (1ULL << 1)
#define PT_FLAG_US      (1ULL << 2)
#define PT_FLAG_PWT     (1ULL << 3)
#define PT_FLAG_PCD     (1ULL << 4)
#define PT_FLAG_PS      (1ULL << 7)

// Minimal legacy VBEMODEINFOBLOCK layout (256 bytes at 0x7E00) for compatibility
#pragma pack(push, 1)
typedef struct {
    UINT16 wModeAttribute;
    UINT8  bWinAAttribute;
    UINT8  bWinBAttribute;
    UINT16 wWinGranularity;
    UINT16 wWinSize;
    UINT16 wWinASegment;
    UINT16 wWinBSegment;
    UINT32 dwWinFuncPtr;
    UINT16 wBytesPerScanLine;

    UINT16 wXResolution;
    UINT16 wYResolution;
    UINT8  bXCharSize;
    UINT8  bYCharSize;
    UINT8  bNumberOfPlane;
    UINT8  bBitsPerPixel;
    UINT8  bNumberOfBanks;
    UINT8  bMemoryModel;
    UINT8  bBankSize;
    UINT8  bNumberOfImagePages;
    UINT8  bReserved;

    UINT8  bRedMaskSize;
    UINT8  bRedFieldPosition;
    UINT8  bGreenMaskSize;
    UINT8  bGreenFieldPosition;
    UINT8  bBlueMaskSize;
    UINT8  bBlueFieldPosition;
    UINT8  bReservedMaskSize;
    UINT8  bReservedFieldPosition;
    UINT8  bDirectColorModeInfo;

    UINT32 dwPhysicalBasePointer;
    UINT32 dwReserved1;
    UINT32 dwReserved2;

    UINT16 wLinearBytesPerScanLine;
    UINT8  bBankNumberOfImagePages;
    UINT8  bLinearNumberOfImagePages;
    UINT8  bLinearRedMaskSize;
    UINT8  bLinearRedFieldPosition;
    UINT8  bLinearGreenMaskSize;
    UINT8  bLinearGreenFieldPosition;
    UINT8  bLinearBlueMaskSize;
    UINT8  bLinearBlueFieldPosition;
    UINT8  bLinearReservedMaskSize;
    UINT8  bLinearReservedFieldPosition;
    UINT32 dwMaxPixelClock;

    UINT8  vbReserved[189];
} LEGACY_VBE_MODE_INFO;

typedef struct {
    UINT16 Limit;
    UINT64 Base;
} GDT_PTR;
#pragma pack(pop)

// Static 64-bit GDT with selectors matching Kernel64 EntryPoint.s (0x08=Code64, 0x10=Data64)
static const UINT64 g_BootstrapGDT[3] __attribute__((aligned(16))) = {
    0x0000000000000000ULL,  // 0x00: NULL
    0x00AF9A000000FFFFULL,  // 0x08: 64-bit Kernel Code (L=1, D=0, P=1, DPL=0, G=1)
    0x00AF92000000FFFFULL   // 0x10: 64-bit Kernel Data
};

// =============================================================================
// Freestanding Utility Helpers
// =============================================================================
static void BootMemZero(void *dst, UINTN size)
{
    UINT8 *p = (UINT8 *)dst;
    while (size > 0 && (((UINTN)p) & 7U)) {
        *p++ = 0;
        size--;
    }
    UINT64 *q = (UINT64 *)p;
    UINTN qcnt = size >> 3;
    for (UINTN i = 0; i < qcnt; i++) {
        q[i] = 0ULL;
    }
    p = (UINT8 *)(q + qcnt);
    UINTN rem = size & 7U;
    for (UINTN i = 0; i < rem; i++) {
        p[i] = 0;
    }
}

static void BootMemMove(void *dst, const void *src, UINTN size)
{
    UINT8 *d = (UINT8 *)dst;
    const UINT8 *s = (const UINT8 *)src;
    if (d < s) {
        if ((((UINTN)d ^ (UINTN)s) & 7U) == 0) {
            while (size > 0 && (((UINTN)d) & 7U)) {
                *d++ = *s++;
                size--;
            }
            UINT64 *dq = (UINT64 *)d;
            const UINT64 *sq = (const UINT64 *)s;
            UINTN qcnt = size >> 3;
            for (UINTN i = 0; i < qcnt; i++) {
                dq[i] = sq[i];
            }
            d = (UINT8 *)(dq + qcnt);
            s = (const UINT8 *)(sq + qcnt);
            size &= 7U;
        }
        for (UINTN i = 0; i < size; i++) {
            d[i] = s[i];
        }
    } else if (d > s) {
        for (UINTN i = size; i > 0; i--) {
            d[i - 1] = s[i - 1];
        }
    }
}

static BOOLEAN GuidEqual(const EFI_GUID *a, const EFI_GUID *b)
{
    if (a->Data1 != b->Data1 || a->Data2 != b->Data2 || a->Data3 != b->Data3) {
        return 0;
    }
    for (int i = 0; i < 8; i++) {
        if (a->Data4[i] != b->Data4[i]) {
            return 0;
        }
    }
    return 1;
}

static void PrintStr(EFI_SYSTEM_TABLE *ST, const CHAR16 *s)
{
    if (ST && ST->ConOut && ST->ConOut->OutputString) {
        ST->ConOut->OutputString(ST->ConOut, (CHAR16 *)s);
    }
}

static void PrintHex(EFI_SYSTEM_TABLE *ST, UINT64 value)
{
    CHAR16 buf[20];
    static const CHAR16 hex[] = L"0123456789ABCDEF";
    buf[0] = L'0';
    buf[1] = L'x';
    for (int i = 0; i < 16; i++) {
        buf[2 + i] = hex[(value >> ((15 - i) * 4)) & 0xF];
    }
    buf[18] = 0;
    PrintStr(ST, buf);
}

static void PrintDec(EFI_SYSTEM_TABLE *ST, UINT64 value)
{
    CHAR16 buf[24];
    int pos = 0;
    if (value == 0) {
        PrintStr(ST, L"0");
        return;
    }
    while (value > 0 && pos < 22) {
        buf[pos++] = (CHAR16)(L'0' + (value % 10));
        value /= 10;
    }
    for (int i = 0; i < pos / 2; i++) {
        CHAR16 t = buf[i];
        buf[i] = buf[pos - 1 - i];
        buf[pos - 1 - i] = t;
    }
    buf[pos] = 0;
    PrintStr(ST, buf);
}

static void HaltWithError(EFI_SYSTEM_TABLE *ST, const CHAR16 *msg, EFI_STATUS status)
{
    PrintStr(ST, L"\r\n[UEFI ERROR] ");
    PrintStr(ST, msg);
    PrintStr(ST, L" (Status=");
    PrintHex(ST, status);
    PrintStr(ST, L")\r\nSystem halted.\r\n");
    for (;;) {
        __asm__ volatile("hlt");
    }
}

// =============================================================================
// Step 1: Configure UEFI Graphics Output Protocol (GOP)
// =============================================================================
static EFI_STATUS SetupGraphics(EFI_SYSTEM_TABLE *ST, UEFIBOOTINFO *bootInfo)
{
    EFI_GUID gopGuid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
    EFI_STATUS status = ST->BootServices->LocateProtocol(&gopGuid, NULL, (VOID **)&gop);
    if (EFI_ERROR(status) || gop == NULL || gop->Mode == NULL) {
        return status;
    }

    UINT32 bestMode = gop->Mode->Mode;
    UINT32 bestScore = 0;

    for (UINT32 m = 0; m < gop->Mode->MaxMode; m++) {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = NULL;
        UINTN infoSize = 0;
        status = gop->QueryMode(gop, m, &infoSize, &info);
        if (EFI_ERROR(status) || info == NULL) {
            continue;
        }
        if (info->PixelFormat == PixelBltOnly) {
            continue;
        }
        if (info->PixelFormat != PixelBlueGreenRedReserved8BitPerColor &&
            info->PixelFormat != PixelRedGreenBlueReserved8BitPerColor &&
            info->PixelFormat != PixelBitMask) {
            continue;
        }

        UINT32 score = 1;
        // Prefer Full HD 1920x1080 32-bit TrueColor, with clean high-res fallback ladder
        if (info->HorizontalResolution == 1920 && info->VerticalResolution == 1080) {
            score = 2000;
        } else if (info->HorizontalResolution == 1600 && info->VerticalResolution == 900) {
            score = 1850;
        } else if (info->HorizontalResolution == 1600 && info->VerticalResolution == 1200) {
            score = 1800;
        } else if (info->HorizontalResolution == 1440 && info->VerticalResolution == 900) {
            score = 1750;
        } else if ((info->HorizontalResolution == 1366 || info->HorizontalResolution == 1360) &&
                   info->VerticalResolution == 768) {
            score = 1650;
        } else if (info->HorizontalResolution == 1280 && info->VerticalResolution == 1024) {
            score = 1600;
        } else if (info->HorizontalResolution == 1280 && info->VerticalResolution == 800) {
            score = 1550;
        } else if (info->HorizontalResolution == 1280 && info->VerticalResolution == 720) {
            score = 1500;
        } else if (info->HorizontalResolution == 1024 && info->VerticalResolution == 768) {
            score = 1000;
        } else if (info->HorizontalResolution >= 800 && info->HorizontalResolution <= 2560 &&
                   info->VerticalResolution >= 600 && info->VerticalResolution <= 1440) {
            score = 800 + (info->HorizontalResolution * info->VerticalResolution) / 10000;
        }

        // Strongly prefer standard 32bpp BGRX/RGBX formats
        if (info->PixelFormat == PixelBlueGreenRedReserved8BitPerColor) {
            score += 50;
        } else if (info->PixelFormat == PixelRedGreenBlueReserved8BitPerColor) {
            score += 40;
        }

        if (score > bestScore) {
            bestScore = score;
            bestMode = m;
        }
    }

    if (bestMode != gop->Mode->Mode) {
        status = gop->SetMode(gop, bestMode);
        if (EFI_ERROR(status)) {
            PrintStr(ST, L"[WARN] GOP SetMode failed, keeping current mode.\r\n");
        }
    }

    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *cur = gop->Mode->Info;
    bootInfo->dwFlags               |= UEFI_BOOTFLAG_GOP_VALID;
    bootInfo->qwFramebufferBase      = gop->Mode->FrameBufferBase;
    bootInfo->qwFramebufferSize      = gop->Mode->FrameBufferSize;
    bootInfo->dwHorizontalResolution = cur->HorizontalResolution;
    bootInfo->dwVerticalResolution   = cur->VerticalResolution;
    bootInfo->dwPixelsPerScanLine    = cur->PixelsPerScanLine;
    bootInfo->dwBitsPerPixel         = 32;

    if (cur->PixelFormat == PixelRedGreenBlueReserved8BitPerColor) {
        bootInfo->dwPixelFormat = UEFI_PIXELFORMAT_RGBX8888;
        bootInfo->dwRedMask     = 0x000000FF;
        bootInfo->dwGreenMask   = 0x0000FF00;
        bootInfo->dwBlueMask    = 0x00FF0000;
    } else if (cur->PixelFormat == PixelBlueGreenRedReserved8BitPerColor) {
        bootInfo->dwPixelFormat = UEFI_PIXELFORMAT_BGRX8888;
        bootInfo->dwRedMask     = 0x00FF0000;
        bootInfo->dwGreenMask   = 0x0000FF00;
        bootInfo->dwBlueMask    = 0x000000FF;
    } else {
        bootInfo->dwPixelFormat = UEFI_PIXELFORMAT_BITMASK;
        bootInfo->dwRedMask     = cur->PixelInformation.RedMask;
        bootInfo->dwGreenMask   = cur->PixelInformation.GreenMask;
        bootInfo->dwBlueMask    = cur->PixelInformation.BlueMask;
    }

    return EFI_SUCCESS;
}

// =============================================================================
// Step 2: Locate ACPI RSDP (prefer ACPI 2.0+, fallback to ACPI 1.0)
// =============================================================================
static void FindACPIRSDP(EFI_SYSTEM_TABLE *ST, UEFIBOOTINFO *bootInfo)
{
    EFI_GUID acpi20Guid = EFI_ACPI_20_TABLE_GUID;
    EFI_GUID acpi10Guid = ACPI_TABLE_GUID;
    VOID *rsdp10 = NULL;

    for (UINTN i = 0; i < ST->NumberOfTableEntries; i++) {
        EFI_CONFIGURATION_TABLE *entry = &ST->ConfigurationTable[i];
        if (GuidEqual(&entry->VendorGuid, &acpi20Guid)) {
            bootInfo->qwACPIRSDPAddress = (UINT64)(UINTN)entry->VendorTable;
            bootInfo->dwACPIRevision    = 2;
            bootInfo->dwFlags          |= UEFI_BOOTFLAG_ACPI_VALID;
            return;
        }
        if (GuidEqual(&entry->VendorGuid, &acpi10Guid)) {
            rsdp10 = entry->VendorTable;
        }
    }

    if (rsdp10 != NULL) {
        bootInfo->qwACPIRSDPAddress = (UINT64)(UINTN)rsdp10;
        bootInfo->dwACPIRevision    = 1;
        bootInfo->dwFlags          |= UEFI_BOOTFLAG_ACPI_VALID;
    }
}

// =============================================================================
// Step 3: Load Kernel64.bin from ESP FAT32 Volume
// =============================================================================
static EFI_STATUS LoadKernelFile(
    EFI_HANDLE ImageHandle,
    EFI_SYSTEM_TABLE *ST,
    VOID **outBuffer,
    UINTN *outSize)
{
    EFI_BOOT_SERVICES *BS = ST->BootServices;
    EFI_GUID loadedImageGuid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
    EFI_GUID simpleFsGuid    = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
    EFI_GUID fileInfoGuid    = EFI_FILE_INFO_ID;

    EFI_LOADED_IMAGE_PROTOCOL *loadedImage = NULL;
    EFI_STATUS status = BS->HandleProtocol(ImageHandle, &loadedImageGuid, (VOID **)&loadedImage);
    if (EFI_ERROR(status)) {
        return status;
    }

    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *simpleFs = NULL;
    status = BS->HandleProtocol(loadedImage->DeviceHandle, &simpleFsGuid, (VOID **)&simpleFs);
    if (EFI_ERROR(status)) {
        return status;
    }

    EFI_FILE_PROTOCOL *root = NULL;
    status = simpleFs->OpenVolume(simpleFs, &root);
    if (EFI_ERROR(status)) {
        return status;
    }

    EFI_FILE_PROTOCOL *kernelFile = NULL;
    status = root->Open(root, &kernelFile, (CHAR16 *)L"\\EFI\\JGOS\\Kernel64.bin", EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR(status)) {
        status = root->Open(root, &kernelFile, (CHAR16 *)L"\\Kernel64.bin", EFI_FILE_MODE_READ, 0);
        if (EFI_ERROR(status)) {
            root->Close(root);
            return status;
        }
    }

    UINT8 fileInfoBuf[256];
    UINTN fileInfoSize = sizeof(fileInfoBuf);
    status = kernelFile->GetInfo(kernelFile, &fileInfoGuid, &fileInfoSize, fileInfoBuf);
    if (EFI_ERROR(status)) {
        kernelFile->Close(kernelFile);
        root->Close(root);
        return status;
    }

    EFI_FILE_INFO *fileInfo = (EFI_FILE_INFO *)fileInfoBuf;
    UINTN kernelSize = (UINTN)fileInfo->FileSize;
    UINTN pages = (kernelSize + 0xFFFULL) / 0x1000ULL;

    EFI_PHYSICAL_ADDRESS tempAddr = 0;
    status = BS->AllocatePages(AllocateAnyPages, EfiLoaderData, pages, &tempAddr);
    if (EFI_ERROR(status)) {
        kernelFile->Close(kernelFile);
        root->Close(root);
        return status;
    }

    UINTN totalRead = 0;
    UINT8 *dest = (UINT8 *)(UINTN)tempAddr;
    while (totalRead < kernelSize) {
        UINTN chunk = kernelSize - totalRead;
        status = kernelFile->Read(kernelFile, &chunk, dest + totalRead);
        if (EFI_ERROR(status) || chunk == 0) {
            kernelFile->Close(kernelFile);
            root->Close(root);
            return EFI_ERROR(status) ? status : EFI_INVALID_PARAMETER;
        }
        totalRead += chunk;
    }

    kernelFile->Close(kernelFile);
    root->Close(root);

    *outBuffer = (VOID *)(UINTN)tempAddr;
    *outSize   = kernelSize;
    return EFI_SUCCESS;
}

// =============================================================================
// Step 4: Summarize Usable Contiguous RAM below 3GB from UEFI Memory Map
// =============================================================================
static BOOLEAN IsUsableAfterExit(UINT32 type)
{
    return (type == EfiConventionalMemory ||
            type == EfiBootServicesCode   ||
            type == EfiBootServicesData   ||
            type == EfiLoaderCode         ||
            type == EfiLoaderData);
}

static void AnalyzeMemoryMap(
    EFI_MEMORY_DESCRIPTOR *map,
    UINTN mapSize,
    UINTN descSize,
    UEFIBOOTINFO *bootInfo)
{
    UINTN count = (descSize > 0) ? (mapSize / descSize) : 0;
    bootInfo->qwMemoryMapEntryCount = count;

    // Walk contiguous usable RAM starting at 16MB (above OVMF's 8MB NVS region and
    // right above Kernel64's ~10MB DynamicMemory start) up to 3GB.
    // Stops before ACPI Reclaim / ACPI NVS / Runtime Services / PCI MMIO at top of RAM.
    UINT64 limit3GB = 3ULL * 1024ULL * 1024ULL * 1024ULL;
    UINT64 contiguousEnd = 0x01000000ULL; // 16MB
    BOOLEAN advanced = 1;

    while (advanced && contiguousEnd < limit3GB) {
        advanced = 0;
        for (UINTN i = 0; i < count; i++) {
            EFI_MEMORY_DESCRIPTOR *d = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)map + i * descSize);
            if (!IsUsableAfterExit(d->Type)) {
                continue;
            }
            UINT64 start = d->PhysicalStart;
            UINT64 end   = start + d->NumberOfPages * 4096ULL;
            if (end > limit3GB) {
                end = limit3GB;
            }
            if (start <= contiguousEnd && end > contiguousEnd) {
                contiguousEnd = end;
                advanced = 1;
            }
        }
    }

    // Align down to 2MB boundary for safety
    contiguousEnd &= ~0x1FFFFFULL;

    // Fallback: if 16MB itself wasn't covered, take the highest usable end below 3GB
    if (contiguousEnd < 64ULL * 1024ULL * 1024ULL) {
        UINT64 bestEnd = 0;
        for (UINTN i = 0; i < count; i++) {
            EFI_MEMORY_DESCRIPTOR *d = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)map + i * descSize);
            if (!IsUsableAfterExit(d->Type)) {
                continue;
            }
            UINT64 end = d->PhysicalStart + d->NumberOfPages * 4096ULL;
            if (end <= limit3GB && end > bestEnd) {
                bestEnd = end;
            }
        }
        if (bestEnd > contiguousEnd) {
            contiguousEnd = bestEnd & ~0x1FFFFFULL;
        }
    }

    // All RAM, and the largest usable range between 4GB and 64GB
    UINT64 total = 0, limit64GB = 64ULL << 30, bestBase = 0, bestSize = 0;
    for (UINTN i = 0; i < count; i++) {
        EFI_MEMORY_DESCRIPTOR *d = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)map + i * descSize);
        if (IsUsableAfterExit(d->Type) || d->Type == EfiRuntimeServicesCode || d->Type == EfiRuntimeServicesData ||
            d->Type == EfiACPIReclaimMemory || d->Type == EfiACPIMemoryNVS) {
            total += d->NumberOfPages * 4096ULL;
        }
        if (!IsUsableAfterExit(d->Type) || d->PhysicalStart < (4ULL << 30) || d->PhysicalStart >= limit64GB) {
            continue;
        }
        UINT64 start = d->PhysicalStart;
        UINT64 end   = start + d->NumberOfPages * 4096ULL;
        BOOLEAN grown = 1;
        while (grown) {     // the descriptors that follow without a gap, in any order
            grown = 0;
            for (UINTN j = 0; j < count; j++) {
                EFI_MEMORY_DESCRIPTOR *e = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)map + j * descSize);
                if (IsUsableAfterExit(e->Type) && e->PhysicalStart == end && e->NumberOfPages) {
                    end += e->NumberOfPages * 4096ULL;
                    grown = 1;
                }
            }
        }
        if (end > limit64GB) end = limit64GB;
        start = (start + 0x1FFFFFULL) & ~0x1FFFFFULL;
        end &= ~0x1FFFFFULL;
        if (end > start && end - start > bestSize) {
            bestBase = start;
            bestSize = end - start;
        }
    }
    bootInfo->qwInstalledRAMMB       = total / (1024ULL * 1024ULL);
    bootInfo->qwHighRAMBase          = bestBase;
    bootInfo->qwHighRAMSize          = bestSize;

    bootInfo->qwHighestUsableAddress = contiguousEnd;
    bootInfo->qwTotalRAMMB           = contiguousEnd / (1024ULL * 1024ULL);
    bootInfo->dwFlags               |= UEFI_BOOTFLAG_MEMMAP_VALID;
}

// =============================================================================
// Step 5: Build Clean 64GB Identity-Mapped Page Tables at 0x100000
//         0..3GB  = Write-Back Cacheable RAM
//         3..64GB = Uncacheable (PCD|PWT) for PCI MMIO, GOP FB, IOAPIC, LAPIC
//                   except the RAM above 4GB (ramBase, ramSize): Write-Back
// =============================================================================
static void BuildPageTables(UINT64 framebufferBase, UINT64 framebufferSize, UINT64 ramBase, UINT64 ramSize)
{
    UINT64 *pml4 = (UINT64 *)0x100000ULL;
    UINT64 *pdpt = (UINT64 *)0x101000ULL;
    UINT64 *pd   = (UINT64 *)0x102000ULL;

    BootMemZero((void *)0x100000ULL, 0x42000ULL); // 264KB (PML4 + PDPT + 64 PDs)

    // PML4[0] -> PDPT (512GB)
    pml4[0] = 0x101000ULL | PT_FLAG_P | PT_FLAG_RW | PT_FLAG_US;

    // PDPT[0..63] -> 64 PDs (64GB total)
    for (UINT64 i = 0; i < 64; i++) {
        pdpt[i] = (0x102000ULL + i * 0x1000ULL) | PT_FLAG_P | PT_FLAG_RW | PT_FLAG_US;
    }

    UINT64 fbStart = framebufferBase & ~0x1FFFFFULL;
    UINT64 fbEnd   = (framebufferBase + framebufferSize + 0x1FFFFFULL) & ~0x1FFFFFULL;

    // 64 * 512 = 32768 entries of 2MB pages
    for (UINT64 i = 0; i < 64ULL * 512ULL; i++) {
        UINT64 physAddr = i * 0x200000ULL;
        UINT64 flags    = PT_FLAG_P | PT_FLAG_RW | PT_FLAG_US | PT_FLAG_PS;

        // Map GOP framebuffer with PWT=1, PCD=0 (PAT1 -> Write-Combining in Kernel64)
        // even when framebufferBase >= 0xC0000000; mark other >= 3GB MMIO/APIC UC.
        if (framebufferSize > 0 && physAddr >= fbStart && physAddr < fbEnd) {
            flags |= PT_FLAG_PWT;
        } else if (physAddr >= 0xC0000000ULL && !(physAddr >= ramBase && physAddr < ramBase + ramSize)) {
            flags |= PT_FLAG_PCD | PT_FLAG_PWT;
        }

        pd[i] = physAddr | flags;
    }
}

// =============================================================================
// Step 6: Populate Legacy Compatibility Block (0x7C09, 0x7C0A, 0x7E00)
// =============================================================================
static void PopulateLegacyCompatBlock(const UEFIBOOTINFO *bootInfo)
{
    // BSP = 1, GraphicMode = 1
    *(volatile UINT8 *)LEGACY_BSP_FLAG_ADDR     = 0x01;
    *(volatile UINT8 *)LEGACY_GRAPHIC_FLAG_ADDR = 0x01;

    LEGACY_VBE_MODE_INFO *vbe = (LEGACY_VBE_MODE_INFO *)LEGACY_VBE_INFO_ADDR;
    BootMemZero(vbe, sizeof(LEGACY_VBE_MODE_INFO));

    UINT16 pitch = (UINT16)(bootInfo->dwPixelsPerScanLine * (bootInfo->dwBitsPerPixel / 8));
    vbe->wModeAttribute         = 0x009B;
    vbe->wBytesPerScanLine      = pitch;
    vbe->wLinearBytesPerScanLine= pitch;
    vbe->wXResolution           = (UINT16)bootInfo->dwHorizontalResolution;
    vbe->wYResolution           = (UINT16)bootInfo->dwVerticalResolution;
    vbe->bNumberOfPlane         = 1;
    vbe->bBitsPerPixel          = (UINT8)bootInfo->dwBitsPerPixel;
    vbe->bMemoryModel           = 6; // Direct Color
    vbe->dwPhysicalBasePointer  = (UINT32)(bootInfo->qwFramebufferBase & 0xFFFFFFFFULL);

    if (bootInfo->dwBitsPerPixel == 32) {
        vbe->bRedMaskSize = 8;
        vbe->bGreenMaskSize = 8;
        vbe->bBlueMaskSize = 8;
        vbe->bReservedMaskSize = 8;
        if (bootInfo->dwPixelFormat == UEFI_PIXELFORMAT_RGBX8888) {
            vbe->bRedFieldPosition = 0;
            vbe->bGreenFieldPosition = 8;
            vbe->bBlueFieldPosition = 16;
            vbe->bReservedFieldPosition = 24;
        } else {
            vbe->bBlueFieldPosition = 0;
            vbe->bGreenFieldPosition = 8;
            vbe->bRedFieldPosition = 16;
            vbe->bReservedFieldPosition = 24;
        }
        vbe->bLinearRedMaskSize         = vbe->bRedMaskSize;
        vbe->bLinearRedFieldPosition    = vbe->bRedFieldPosition;
        vbe->bLinearGreenMaskSize       = vbe->bGreenMaskSize;
        vbe->bLinearGreenFieldPosition  = vbe->bGreenFieldPosition;
        vbe->bLinearBlueMaskSize        = vbe->bBlueMaskSize;
        vbe->bLinearBlueFieldPosition   = vbe->bBlueFieldPosition;
        vbe->bLinearReservedMaskSize    = vbe->bReservedMaskSize;
        vbe->bLinearReservedFieldPosition = vbe->bReservedFieldPosition;
    }
}

// =============================================================================
// Step 7: Switch CR3/GDT/Stack and Jump to 64-bit Kernel EntryPoint (0x200000)
// =============================================================================
static __attribute__((noreturn)) void JumpToKernel64(void)
{
    GDT_PTR gdtr;
    gdtr.Limit = (UINT16)(sizeof(g_BootstrapGDT) - 1);
    gdtr.Base  = (UINT64)(UINTN)g_BootstrapGDT;

    __asm__ volatile(
        "cli\n\t"
        // Ensure CR4 has PAE (bit 5), OSFXSR (bit 9), OSXMMEXCPT (bit 10)
        "mov %%cr4, %%rax\n\t"
        "or $0x620, %%rax\n\t"
        "mov %%rax, %%cr4\n\t"

        // Ensure IA32_EFER has LME (bit 8) and SCE (bit 0) for SYSCALL/SYSRET
        "mov $0xC0000080, %%ecx\n\t"
        "rdmsr\n\t"
        "or $0x0101, %%eax\n\t"
        "wrmsr\n\t"

        // Load our 64GB identity page table at 0x100000
        "mov $0x100000, %%rax\n\t"
        "mov %%rax, %%cr3\n\t"

        // Load bootstrap GDT (0x08=Code64, 0x10=Data64)
        "lgdt (%0)\n\t"

        // Reload data segments and set BSP stack to 0x6FFFF8
        "mov $0x10, %%ax\n\t"
        "mov %%ax, %%ds\n\t"
        "mov %%ax, %%es\n\t"
        "mov %%ax, %%fs\n\t"
        "mov %%ax, %%gs\n\t"
        "mov %%ax, %%ss\n\t"
        "mov $0x6FFFF8, %%rsp\n\t"
        "mov %%rsp, %%rbp\n\t"

        // Far return to CS=0x08, RIP=0x200000 (Kernel64 EntryPoint.s)
        "pushq $0x08\n\t"
        "pushq $0x200000\n\t"
        "lretq\n\t"
        :
        : "r"(&gdtr)
        : "rax", "rcx", "rdx", "memory"
    );

    __builtin_unreachable();
}

// =============================================================================
// UEFI Entry Point
// =============================================================================
EFI_STATUS EFIAPI efi_main(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable)
{
    EFI_BOOT_SERVICES *BS = SystemTable->BootServices;

    // Disable 5-minute UEFI watchdog timer
    BS->SetWatchdogTimer(0, 0, 0, NULL);

    if (SystemTable->ConOut && SystemTable->ConOut->ClearScreen) {
        SystemTable->ConOut->ClearScreen(SystemTable->ConOut);
    }

    PrintStr(SystemTable, L"========================================\r\n");
    PrintStr(SystemTable, L"   JG_Pretty OS UEFI Boot Loader v1.0   \r\n");
    PrintStr(SystemTable, L"========================================\r\n");

    UEFIBOOTINFO bootInfo;
    BootMemZero(&bootInfo, sizeof(bootInfo));
    bootInfo.qwMagic               = UEFI_BOOTINFO_MAGIC;
    bootInfo.dwVersion             = UEFI_BOOTINFO_VERSION;
    bootInfo.qwAPTrampolineAddress = UEFI_AP_TRAMPOLINE_ADDRESS;

    // 1. Setup GOP Graphics
    PrintStr(SystemTable, L"[1/4] Initializing UEFI GOP Graphics... ");
    EFI_STATUS status = SetupGraphics(SystemTable, &bootInfo);
    if (EFI_ERROR(status)) {
        HaltWithError(SystemTable, L"Failed to initialize UEFI GOP", status);
    }
    PrintDec(SystemTable, bootInfo.dwHorizontalResolution);
    PrintStr(SystemTable, L"x");
    PrintDec(SystemTable, bootInfo.dwVerticalResolution);
    PrintStr(SystemTable, L"x");
    PrintDec(SystemTable, bootInfo.dwBitsPerPixel);
    PrintStr(SystemTable, L" FB=");
    PrintHex(SystemTable, bootInfo.qwFramebufferBase);
    PrintStr(SystemTable, L"\r\n");

    // 2. Locate ACPI RSDP
    PrintStr(SystemTable, L"[2/4] Locating ACPI RSDP... ");
    FindACPIRSDP(SystemTable, &bootInfo);
    if (bootInfo.dwFlags & UEFI_BOOTFLAG_ACPI_VALID) {
        PrintStr(SystemTable, L"ACPI v");
        PrintDec(SystemTable, bootInfo.dwACPIRevision);
        PrintStr(SystemTable, L" @ ");
        PrintHex(SystemTable, bootInfo.qwACPIRSDPAddress);
        PrintStr(SystemTable, L"\r\n");
    } else {
        PrintStr(SystemTable, L"NOT FOUND\r\n");
    }

    // 3. Load Kernel64.bin from ESP
    PrintStr(SystemTable, L"[3/4] Loading \\EFI\\JGOS\\Kernel64.bin... ");
    VOID *kernelBuffer = NULL;
    UINTN kernelSize   = 0;
    status = LoadKernelFile(ImageHandle, SystemTable, &kernelBuffer, &kernelSize);
    if (EFI_ERROR(status)) {
        HaltWithError(SystemTable, L"Failed to load Kernel64.bin from ESP", status);
    }
    PrintDec(SystemTable, kernelSize);
    PrintStr(SystemTable, L" bytes @ ");
    PrintHex(SystemTable, (UINT64)(UINTN)kernelBuffer);
    PrintStr(SystemTable, L"\r\n");

    // 4. Acquire Memory Map & ExitBootServices (strict UEFI retry protocol)
    PrintStr(SystemTable, L"[4/4] Exiting UEFI Boot Services and launching Kernel64...\r\n");

    EFI_MEMORY_DESCRIPTOR *memMap = NULL;
    UINTN memMapSize     = 0;
    UINTN mapKey         = 0;
    UINTN descSize       = 0;
    UINT32 descVersion   = 0;

    UEFIBootTraceMark(&bootInfo, 1);

    // Initial query for required buffer size
    BS->GetMemoryMap(&memMapSize, NULL, &mapKey, &descSize, &descVersion);
    memMapSize += 16 * descSize;
    status = BS->AllocatePool(EfiLoaderData, memMapSize, (VOID **)&memMap);
    if (EFI_ERROR(status)) {
        HaltWithError(SystemTable, L"AllocatePool for MemoryMap failed", status);
    }

    BOOLEAN exitedBootServices = 0;
    EFI_STATUS lastExitStatus = EFI_BUFFER_TOO_SMALL;
    for (int attempt = 0; attempt < 8; attempt++) {
        UINTN currentSize = memMapSize;
        status = BS->GetMemoryMap(&currentSize, memMap, &mapKey, &descSize, &descVersion);
        if (status == EFI_BUFFER_TOO_SMALL) {
            lastExitStatus = status;
            BS->FreePool(memMap);
            memMapSize = currentSize + 16 * descSize;
            status = BS->AllocatePool(EfiLoaderData, memMapSize, (VOID **)&memMap);
            if (EFI_ERROR(status)) {
                HaltWithError(SystemTable, L"Re-AllocatePool for MemoryMap failed", status);
            }
            continue;
        }
        if (EFI_ERROR(status)) {
            HaltWithError(SystemTable, L"GetMemoryMap failed", status);
        }

        // Analyze memory map before ExitBootServices (pure memory read, no allocations)
        AnalyzeMemoryMap(memMap, currentSize, descSize, &bootInfo);

        UEFIBootTraceMark(&bootInfo, 2);
        lastExitStatus = BS->ExitBootServices(ImageHandle, mapKey);
        if (!EFI_ERROR(lastExitStatus)) {
            exitedBootServices = 1;
            break;
        }
    }

    if (!exitedBootServices) {
        UEFIBootTraceError(&bootInfo, lastExitStatus);
        for (;;) {
            __asm__ volatile("cli; hlt");
        }
    }

    // =========================================================================
    // Point of No Return: UEFI Boot Services are terminated. Hardware is ours.
    // =========================================================================
    __asm__ volatile("cli");
    UEFIBootTraceMark(&bootInfo, 3);

    // Copy Kernel64.bin to 0x200000 and zero trailing BSS area up to 0x5FFFFF
    // (skip zeroing if our own loader image somehow overlaps that tail)
    UINT64 kernelDest = UEFI_KERNEL64_ADDRESS;
    BootMemMove((void *)kernelDest, kernelBuffer, kernelSize);

    UINT64 selfAddr = (UINT64)(UINTN)&efi_main;
    UINT64 bssStart = kernelDest + kernelSize;
    UINT64 bssEnd   = 0x600000ULL;
    if (bssStart < bssEnd && (selfAddr < bssStart || selfAddr >= bssEnd)) {
        BootMemZero((void *)bssStart, (UINTN)(bssEnd - bssStart));
    }

    // Install 16-bit -> 64-bit AP Trampoline at 0x10000 (SIPI vector 0x10)
    BootMemMove((void *)UEFI_AP_TRAMPOLINE_ADDRESS, g_vbAPTrampoline, sizeof(g_vbAPTrampoline));
    bootInfo.dwFlags |= UEFI_BOOTFLAG_AP_TRAMPOLINE;

    // Write UEFIBOOTINFO at 0x8000 and Legacy Compatibility Info at 0x7C09/0x7C0A/0x7E00
    BootMemMove((void *)UEFI_BOOTINFO_ADDRESS, &bootInfo, sizeof(bootInfo));
    PopulateLegacyCompatBlock(&bootInfo);

    UEFIBootTraceMark(&bootInfo, 4);

    // Build 64GB identity-mapped Page Tables at 0x100000
    BuildPageTables(bootInfo.qwFramebufferBase, bootInfo.qwFramebufferSize, bootInfo.qwHighRAMBase, bootInfo.qwHighRAMSize);

    // Jump to Kernel64 EntryPoint.s (0x200000) with clean GDT and 0x6FFFF8 stack
    UEFIBootTraceMark(&bootInfo, 5);
    JumpToKernel64();
}
