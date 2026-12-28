/**
 *  file    BootMain.c
 *  brief   Standalone UEFI x86_64 Bootloader (BOOTX64.EFI) for JG_Pretty OS
 *          Loads Kernel64.bin, configures GOP 32bpp graphics, locates ACPI RSDP,
 *          summarizes UEFI memory map, installs 16->64-bit AP trampoline at 0x10000,
 *          builds 64GB identity page tables at 0x100000, and transfers control to 0x200000.
 */
/**
 *  파일 : BootMain.c
 *
 *  전체 기능 : UEFI 부트로더 (BOOTX64.EFI, 보안 부팅에서는 shim 다음의 grubx64.efi)
 *    펌웨어가 USB나 디스크의 EFI\BOOT 폴더에서 이 프로그램을 실행한다. 하는 일은 다음 순서다
 *      1. GOP로 화면 해상도를 정한다 (1920x1080 32비트를 가장 좋아한다)
 *      2. ACPI의 시작 표(RSDP) 위치를 찾는다
 *      3. \EFI\JGOS\Kernel64.bin을 메모리로 읽는다
 *      4. 메모리 지도를 얻고 ExitBootServices()로 펌웨어에서 벗어난다
 *      5. 커널을 0x200000에, AP 시작 코드를 0x10000에, 부팅 정보를 0x8000에 놓는다
 *      6. 64GB까지의 페이지 테이블을 0x100000에 만들고 커널의 EntryPoint.s로 뛴다
 *
 *    메모리 배치 (커널과 약속한 물리 주소)
 *      0x007C09  BSP 플래그          0x007E00  예전 VBE 정보 (호환용)
 *      0x008000  UEFIBOOTINFO        0x010000  AP 트램펄린 (512바이트)
 *      0x100000  페이지 테이블        0x200000  Kernel64.bin
 *
 *    ExitBootServices() 뒤에는 화면 출력 함수도 쓸 수 없으므로, 화면 왼쪽 위에 숫자를 직접 그려
 *    (UEFIBootTraceMark) 어디까지 왔는지 보여 준다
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
// 페이지 테이블 항목의 플래그 비트 (1ULL << n = n번 비트만 1인 값)
#define PT_FLAG_P       (1ULL << 0)
#define PT_FLAG_RW      (1ULL << 1)
#define PT_FLAG_US      (1ULL << 2)
#define PT_FLAG_PWT     (1ULL << 3)
// [비트] 비트 3 = 바로 쓰기(PWT), 비트 4 = 캐시 안 함(PCD). 장치 레지스터 영역에 쓴다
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
/**
 *  메모리를 0으로 채우기
 *
 *  기능   : 주소가 8의 배수가 될 때까지 1바이트씩, 그다음은 8바이트씩, 나머지는 다시 1바이트씩 채운다
 *           C 라이브러리가 없어서 직접 만들었다
 *  입력   : size (UINTN) - 바이트 수
 *  출력   : dst (void*) - 0으로 채울 메모리의 시작
 *  반환   : 없음
 *  콜스택 : UEFI 펌웨어 → efi_main() → BootMemZero()
 *  호출하는 곳 : BuildPageTables(), PopulateLegacyCompatBlock(), efi_main()
 */
static void BootMemZero(void *dst, UINTN size)
{
    UINT8 *p = (UINT8 *)dst;
    // [비트] 주소의 하위 3비트(& 7)가 0이 아니면 아직 8의 배수가 아니다
    while (size > 0 && (((UINTN)p) & 7U)) {
        *p++ = 0;
        size--;
    }
    UINT64 *q = (UINT64 *)p;
    // [비트] 3칸 밀어 8로 나눈다. 8바이트 단위로 몇 번 쓸지 구한다
    UINTN qcnt = size >> 3;
    for (UINTN i = 0; i < qcnt; i++) {
        q[i] = 0ULL;
    }
    p = (UINT8 *)(q + qcnt);
    // [비트] 하위 3비트 = 8로 나눈 나머지. 끝에 남은 바이트 수다
    UINTN rem = size & 7U;
    for (UINTN i = 0; i < rem; i++) {
        p[i] = 0;
    }
}

/**
 *  겹칠 수 있는 메모리 복사
 *
 *  기능   : 목적지가 앞이면 앞에서부터, 뒤이면 뒤에서부터 복사해 원본이 덮이지 않게 한다
 *           두 주소의 8바이트 정렬이 같으면 8바이트씩 빠르게 복사한다
 *  입력   : src (const void*) - 원본
 *           size (UINTN) - 바이트 수
 *  출력   : dst (void*) - 복사할 곳
 *  반환   : 없음
 *  콜스택 : UEFI 펌웨어 → efi_main() → BootMemMove()
 *  호출하는 곳 : efi_main()
 */
static void BootMemMove(void *dst, const void *src, UINTN size)
{
    UINT8 *d = (UINT8 *)dst;
    const UINT8 *s = (const UINT8 *)src;
    if (d < s) {
        // [비트] 두 주소를 XOR해 하위 3비트가 0이면 8로 나눈 나머지가 서로 같다. 함께 정렬할 수 있다는 뜻이다
        if ((((UINTN)d ^ (UINTN)s) & 7U) == 0) {
            // [비트] 하위 3비트가 0이 될 때까지 (8의 배수) 1바이트씩 복사한다
            while (size > 0 && (((UINTN)d) & 7U)) {
                *d++ = *s++;
                size--;
            }
            UINT64 *dq = (UINT64 *)d;
            const UINT64 *sq = (const UINT64 *)s;
            // [비트] 8로 나누어 8바이트 단위 복사 횟수를 구한다
            UINTN qcnt = size >> 3;
            for (UINTN i = 0; i < qcnt; i++) {
                dq[i] = sq[i];
            }
            d = (UINT8 *)(dq + qcnt);
            s = (const UINT8 *)(sq + qcnt);
            // [비트] 8로 나눈 나머지만 남긴다. 아래 반복문이 1바이트씩 복사한다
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

/**
 *  GUID 두 개가 같은지 비교
 *
 *  입력   : a (const EFI_GUID*) - 첫 번째 GUID
 *           b (const EFI_GUID*) - 두 번째 GUID
 *  반환   : BOOLEAN - 같으면 1, 다르면 0
 *  콜스택 : UEFI 펌웨어 → efi_main() → FindACPIRSDP() → GuidEqual()
 *  호출하는 곳 : FindACPIRSDP()
 */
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

/**
 *  펌웨어 콘솔에 글자 출력
 *
 *  기능   : 콘솔이 없는 PC도 있어서 포인터를 모두 확인하고 부른다
 *  입력   : ST (EFI_SYSTEM_TABLE*) - 펌웨어의 시스템 테이블 (콘솔, 부트 서비스, 설정 표)
 *           s (const CHAR16*) - 출력할 UTF-16 문자열
 *  반환   : 없음
 *  콜스택 : UEFI 펌웨어 → efi_main() → PrintStr()
 *  호출하는 곳 : PrintHex(), PrintDec(), HaltWithError(), SetupGraphics(), efi_main()
 */
static void PrintStr(EFI_SYSTEM_TABLE *ST, const CHAR16 *s)
{
    if (ST && ST->ConOut && ST->ConOut->OutputString) {
        ST->ConOut->OutputString(ST->ConOut, (CHAR16 *)s);
    }
}

/**
 *  64비트 값을 0x로 시작하는 16자리 16진수로 출력
 *
 *  입력   : ST (EFI_SYSTEM_TABLE*) - 펌웨어의 시스템 테이블 (콘솔, 부트 서비스, 설정 표)
 *           value (UINT64) - 출력할 값
 *  반환   : 없음
 *  콜스택 : UEFI 펌웨어 → efi_main() → PrintHex()
 *  호출하는 곳 : HaltWithError(), efi_main()
 *  호출하는 함수 : PrintStr()
 */
static void PrintHex(EFI_SYSTEM_TABLE *ST, UINT64 value)
{
    CHAR16 buf[20];
    static const CHAR16 hex[] = L"0123456789ABCDEF";
    buf[0] = L'0';
    buf[1] = L'x';
    for (int i = 0; i < 16; i++) {
        // [비트] 가장 높은 4비트부터 차례로 오른쪽 끝으로 밀고(i가 0이면 60칸) 0xF로 한 자리만 남긴다
        buf[2 + i] = hex[(value >> ((15 - i) * 4)) & 0xF];
    }
    buf[18] = 0;
    PrintStr(ST, buf);
}

/**
 *  64비트 값을 10진수로 출력
 *
 *  기능   : 낮은 자리부터 버퍼에 넣은 뒤 순서를 뒤집어 출력한다
 *  입력   : ST (EFI_SYSTEM_TABLE*) - 펌웨어의 시스템 테이블 (콘솔, 부트 서비스, 설정 표)
 *           value (UINT64) - 출력할 값
 *  반환   : 없음
 *  콜스택 : UEFI 펌웨어 → efi_main() → PrintDec()
 *  호출하는 곳 : efi_main()
 *  호출하는 함수 : PrintStr()
 */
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

/**
 *  오류를 보여 주고 멈추기
 *
 *  기능   : 부팅을 이어 갈 수 없는 오류에서 부른다. 이유와 상태 코드를 화면에 남기고 hlt를 반복한다
 *  입력   : ST (EFI_SYSTEM_TABLE*) - 펌웨어의 시스템 테이블 (콘솔, 부트 서비스, 설정 표)
 *           msg (const CHAR16*) - 무엇이 실패했는지 알리는 문장
 *           status (EFI_STATUS) - UEFI 상태 코드
 *  반환   : 돌아오지 않는다
 *  콜스택 : UEFI 펌웨어 → efi_main() → HaltWithError()
 *  호출하는 곳 : efi_main()
 *  호출하는 함수 : PrintStr(), PrintHex()
 */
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
/**
 *  모니터 하나의 화면 모드 정하기
 *
 *  기능   : GOP가 알려 주는 모드를 모두 살펴 점수를 매기고 가장 높은 모드로 바꾼다
 *             - 1920x1080이 2000점으로 가장 높고, 1600x900, 1600x1200, 1440x900 ... 순서다
 *             - 표에 없는 해상도는 800x600~2560x1440 안에서 화소 수에 비례해 점수를 준다
 *             - 32비트 BGRX 형식이면 50점, RGBX이면 40점을 더한다
 *             - 화면을 메모리로 직접 쓸 수 없는 형식(BltOnly)은 뺀다
 *  입력   : ST (EFI_SYSTEM_TABLE*) - 펌웨어의 시스템 테이블
 *           gop (EFI_GRAPHICS_OUTPUT_PROTOCOL*) - 모니터의 GOP
 *  반환   : 없음. 바꾸지 못하면 지금 모드를 그대로 쓴다
 *  콜스택 : UEFI 펌웨어 → efi_main() → SetupGraphics() → SelectBestMode()
 *  호출하는 곳 : SetupGraphics()
 *  호출하는 함수 : PrintStr()
 */
static void SelectBestMode(EFI_SYSTEM_TABLE *ST, EFI_GRAPHICS_OUTPUT_PROTOCOL *gop)
{
    UINT32 bestMode = gop->Mode->Mode;
    UINT32 bestScore = 0;

    for (UINT32 m = 0; m < gop->Mode->MaxMode; m++) {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = NULL;
        UINTN infoSize = 0;
        EFI_STATUS status = gop->QueryMode(gop, m, &infoSize, &info);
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
        EFI_STATUS status = gop->SetMode(gop, bestMode);
        if (EFI_ERROR(status)) {
            PrintStr(ST, L"[WARN] GOP SetMode failed, keeping current mode.\r\n");
        }
    }
}

/**
 *  모니터마다 하나씩 있는 GOP 모으기
 *
 *  기능   : 펌웨어는 모니터가 여러 대면 GOP를 여러 개 내놓을 수 있다. 콘솔용 가상 GOP는 장치 경로가 없으므로 뺀다
 *           (모니터가 둘이면 가상 GOP에는 프레임버퍼 주소가 없어서 그것으로는 화면을 그릴 수 없다)
 *  입력   : ST (EFI_SYSTEM_TABLE*) - 펌웨어의 시스템 테이블
 *           max (UINTN) - 받을 수 있는 수
 *  출력   : list (EFI_GRAPHICS_OUTPUT_PROTOCOL**) - 찾은 GOP
 *  반환   : UINTN - 찾은 수
 *  콜스택 : UEFI 펌웨어 → efi_main() → SetupGraphics() → CollectMonitors()
 *  호출하는 곳 : SetupGraphics()
 */
static UINTN CollectMonitors(EFI_SYSTEM_TABLE *ST, EFI_GRAPHICS_OUTPUT_PROTOCOL **list, UINTN max)
{
    typedef EFI_STATUS (EFIAPI *LOCATE_HANDLE_BUFFER)(UINT32, EFI_GUID *, VOID *, UINTN *, EFI_HANDLE **);
    EFI_GUID gopGuid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
    EFI_GUID pathGuid = { 0x09576e91, 0x6d3f, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } };
    EFI_HANDLE *handles = NULL;
    UINTN count = 0, found = 0;

    // 2 = ByProtocol
    EFI_STATUS status = ((LOCATE_HANDLE_BUFFER)ST->BootServices->LocateHandleBuffer)(2, &gopGuid, NULL, &count, &handles);
    if (EFI_ERROR(status) || handles == NULL) {
        return 0;
    }
    for (UINTN i = 0; i < count && found < max; i++) {
        EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
        VOID *path = NULL;
        if (EFI_ERROR(ST->BootServices->HandleProtocol(handles[i], &pathGuid, &path)) || path == NULL) {
            continue;
        }
        if (EFI_ERROR(ST->BootServices->HandleProtocol(handles[i], &gopGuid, (VOID **)&gop)) || gop == NULL || gop->Mode == NULL) {
            continue;
        }
        list[found++] = gop;
    }
    ST->BootServices->FreePool(handles);
    return found;
}

/**
 *  화면 준비 (1단계)
 *
 *  기능   : 모니터마다 모드를 정한 뒤 첫 모니터의 프레임버퍼 주소, 크기, 해상도, 한 줄의 화소 수, 색 마스크를 bootInfo에 적는다
 *           프레임버퍼가 따로 있는 모니터가 하나 더 있으면 qwSecondBase와 그 뒤에 적는다
 *  입력   : ST (EFI_SYSTEM_TABLE*) - 펌웨어의 시스템 테이블 (콘솔, 부트 서비스, 설정 표)
 *  출력   : bootInfo (UEFIBOOTINFO*) - GOP 정보와 UEFI_BOOTFLAG_GOP_VALID 플래그
 *  반환   : EFI_STATUS - EFI_SUCCESS, GOP가 없으면 펌웨어의 오류 코드
 *  콜스택 : UEFI 펌웨어 → efi_main() → SetupGraphics()
 *  호출하는 곳 : efi_main()
 *  호출하는 함수 : CollectMonitors(), SelectBestMode()
 */
static EFI_STATUS SetupGraphics(EFI_SYSTEM_TABLE *ST, UEFIBOOTINFO *bootInfo)
{
    EFI_GUID gopGuid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
    EFI_STATUS status = ST->BootServices->LocateProtocol(&gopGuid, NULL, (VOID **)&gop);
    if (EFI_ERROR(status) || gop == NULL || gop->Mode == NULL) {
        return status;
    }
    SelectBestMode(ST, gop);

    // 펌웨어가 고른 GOP에 화면 주소가 없으면(모니터가 여러 대) 진짜 모니터의 것으로 바꾼다
    EFI_GRAPHICS_OUTPUT_PROTOCOL *monitor[8];
    UINTN monitors = CollectMonitors(ST, monitor, 8);
    if (monitors > 1) {
        for (UINTN i = 0; i < monitors; i++) {
            SelectBestMode(ST, monitor[i]);
        }
    }
    UINT64 base = gop->Mode->Info->PixelFormat == PixelBltOnly ? 0 : gop->Mode->FrameBufferBase;
    for (UINTN i = 0; i < monitors && base == 0; i++) {
        if (monitor[i]->Mode->FrameBufferBase != 0 && monitor[i]->Mode->Info->PixelFormat != PixelBltOnly) {
            gop = monitor[i];
            base = gop->Mode->FrameBufferBase;
        }
    }

    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *cur = gop->Mode->Info;
    // [비트] GOP 정보가 들어 있다는 플래그(비트 0)를 켠다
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

    // 프레임버퍼가 겹치지 않는 모니터를 하나 더 찾는다. 주소가 같으면 펌웨어가 화면을 복사하고 있는 것이다
    bootInfo->dwGopCount = (UINT32)monitors;
    for (UINTN i = 0; i < monitors; i++) {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = monitor[i]->Mode->Info;
        UINT64 start = monitor[i]->Mode->FrameBufferBase;
        UINT64 size  = (UINT64)info->PixelsPerScanLine * info->VerticalResolution * 4;
        if (start == 0 || start + size > 64ULL * 1024 * 1024 * 1024 ||
            (info->PixelFormat != PixelRedGreenBlueReserved8BitPerColor && info->PixelFormat != PixelBlueGreenRedReserved8BitPerColor) ||
            (start < base + (UINT64)cur->PixelsPerScanLine * cur->VerticalResolution * 4 && base < start + size)) {
            continue;
        }
        bootInfo->qwSecondBase              = start;
        bootInfo->qwSecondSize              = size;
        bootInfo->dwSecondWidth             = info->HorizontalResolution;
        bootInfo->dwSecondHeight            = info->VerticalResolution;
        bootInfo->dwSecondPixelsPerScanLine = info->PixelsPerScanLine;
        bootInfo->dwSecondPixelFormat       = info->PixelFormat == PixelRedGreenBlueReserved8BitPerColor ?
                                              UEFI_PIXELFORMAT_RGBX8888 : UEFI_PIXELFORMAT_BGRX8888;
        break;
    }

    return EFI_SUCCESS;
}

// =============================================================================
// Step 2: Locate ACPI RSDP (prefer ACPI 2.0+, fallback to ACPI 1.0)
// =============================================================================
/**
 *  ACPI 시작 표(RSDP) 찾기 (2단계)
 *
 *  기능   : 시스템 테이블의 설정 표 목록에서 ACPI 2.0 GUID를 찾고, 없으면 ACPI 1.0 것을 쓴다
 *           커널은 여기서 코어 목록(MADT), 배터리, 전원 끄기 정보를 얻는다
 *  입력   : ST (EFI_SYSTEM_TABLE*) - 펌웨어의 시스템 테이블 (콘솔, 부트 서비스, 설정 표)
 *  출력   : bootInfo (UEFIBOOTINFO*) - qwACPIRSDPAddress, dwACPIRevision과 UEFI_BOOTFLAG_ACPI_VALID 플래그. 못 찾으면 그대로 둔다
 *  반환   : 없음
 *  콜스택 : UEFI 펌웨어 → efi_main() → FindACPIRSDP()
 *  호출하는 곳 : efi_main()
 *  호출하는 함수 : GuidEqual()
 */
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
            // [비트] ACPI 정보가 있다는 플래그(비트 1)를 켠다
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
        // [비트] ACPI 1.0 표라도 찾았으면 같은 플래그를 켠다
        bootInfo->dwFlags          |= UEFI_BOOTFLAG_ACPI_VALID;
    }
}

// =============================================================================
// Step 3: Load Kernel64.bin from ESP FAT32 Volume
// =============================================================================
/**
 *  Kernel64.bin 읽기 (3단계)
 *
 *  기능   : 이 부트로더를 읽어 온 디스크(FAT32)를 열고 \EFI\JGOS\Kernel64.bin을 읽는다. 없으면 \Kernel64.bin을 찾는다
 *           파일 크기만큼 4KB 페이지를 할당하고, 한 번에 다 읽히지 않으면 끝까지 이어 읽는다
 *  입력   : ImageHandle (EFI_HANDLE) - 지금 실행 중인 부트로더의 핸들. 어느 디스크에서 왔는지 알 수 있다
 *           ST (EFI_SYSTEM_TABLE*) - 펌웨어의 시스템 테이블 (콘솔, 부트 서비스, 설정 표)
 *  출력   : outBuffer (VOID**) - 커널 파일이 든 메모리 주소
 *           outSize (UINTN*) - 커널 파일의 크기 (바이트)
 *  반환   : EFI_STATUS - EFI_SUCCESS, 실패하면 그 단계의 오류 코드
 *  콜스택 : UEFI 펌웨어 → efi_main() → LoadKernelFile()
 *  호출하는 곳 : efi_main()
 */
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
/**
 *  ExitBootServices() 뒤에 마음대로 써도 되는 메모리인가
 *
 *  기능   : 펌웨어가 부팅 동안만 쓰던 영역(부트 서비스, 로더)도 이때부터는 빈 메모리다
 *  입력   : type (UINT32) - 메모리 지도의 종류 번호
 *  반환   : BOOLEAN - 써도 되면 1, 아니면 0
 *  콜스택 : UEFI 펌웨어 → efi_main() → AnalyzeMemoryMap() → IsUsableAfterExit()
 *  호출하는 곳 : AnalyzeMemoryMap()
 */
static BOOLEAN IsUsableAfterExit(UINT32 type)
{
    return (type == EfiConventionalMemory ||
            type == EfiBootServicesCode   ||
            type == EfiBootServicesData   ||
            type == EfiLoaderCode         ||
            type == EfiLoaderData);
}

/**
 *  쓸 수 있는 메모리 크기 계산 (4단계)
 *
 *  기능   : - 16MB에서 시작해 빈틈없이 이어지는 메모리의 끝을 3GB 아래에서 찾는다. 커널 힙이 여기까지 쓴다
 *               지도의 순서가 뒤섞여 있어도 되게, 더 늘어나지 않을 때까지 목록을 반복해서 본다
 *             - 16MB 자리가 비어 있지 않은 PC에서는 3GB 아래의 가장 높은 끝을 대신 쓴다
 *             - 4GB와 64GB 사이에서 이어진 가장 큰 영역 하나를 찾는다 (32비트 주소로 못 쓰는 위쪽 메모리)
 *             - PC에 달린 전체 메모리 양을 더한다 (화면 표시용)
 *  입력   : map (EFI_MEMORY_DESCRIPTOR*) - 펌웨어가 준 메모리 지도
 *           mapSize (UINTN) - 지도의 전체 바이트 수
 *           descSize (UINTN) - 항목 하나의 크기. 펌웨어마다 구조체보다 클 수 있어 이 값으로 건너뛰어야 한다
 *  출력   : bootInfo (UEFIBOOTINFO*) - qwHighestUsableAddress, qwTotalRAMMB, qwInstalledRAMMB, qwHighRAMBase, qwHighRAMSize와
 *             UEFI_BOOTFLAG_MEMMAP_VALID 플래그
 *  반환   : 없음
 *  콜스택 : UEFI 펌웨어 → efi_main() → AnalyzeMemoryMap()
 *  호출하는 곳 : efi_main()
 *  호출하는 함수 : IsUsableAfterExit()
 */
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
    // [비트] 하위 21비트를 0으로 만들어 2MB(0x200000) 경계로 내린다. 페이지 하나가 2MB이기 때문이다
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
            // [비트] 대신 찾은 끝도 2MB 경계로 내린다
            contiguousEnd = bestEnd & ~0x1FFFFFULL;
        }
    }

    // All RAM, and the largest usable range between 4GB and 64GB
    // [비트] 64를 30칸 밀면 64 * 1GB = 64GB다
    UINT64 total = 0, limit64GB = 64ULL << 30, bestBase = 0, bestSize = 0;
    for (UINTN i = 0; i < count; i++) {
        EFI_MEMORY_DESCRIPTOR *d = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)map + i * descSize);
        if (IsUsableAfterExit(d->Type) || d->Type == EfiRuntimeServicesCode || d->Type == EfiRuntimeServicesData ||
            d->Type == EfiACPIReclaimMemory || d->Type == EfiACPIMemoryNVS) {
            total += d->NumberOfPages * 4096ULL;
        }
        // [비트] 4를 30칸 밀면 4GB다. 4GB 아래나 64GB 위에서 시작하는 영역은 뺀다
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
        // [비트] 0x1FFFFF를 더하고 하위 21비트를 지우면 시작 주소가 2MB 경계로 올라간다
        start = (start + 0x1FFFFFULL) & ~0x1FFFFFULL;
        // [비트] 끝 주소는 2MB 경계로 내린다. 영역 밖의 메모리가 섞이지 않는다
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
    // [비트] 메모리 지도를 정리했다는 플래그(비트 2)를 켠다
    bootInfo->dwFlags               |= UEFI_BOOTFLAG_MEMMAP_VALID;
}

// =============================================================================
// Step 5: Build Clean 64GB Identity-Mapped Page Tables at 0x100000
//         0..3GB  = Write-Back Cacheable RAM
//         3..64GB = Uncacheable (PCD|PWT) for PCI MMIO, GOP FB, IOAPIC, LAPIC
//                   except the RAM above 4GB (ramBase, ramSize): Write-Back
// =============================================================================
/**
 *  64GB까지의 페이지 테이블 만들기 (5단계)
 *
 *  기능   : 가상 주소 = 물리 주소인 1:1 매핑을 2MB 페이지로 만든다. PML4 1개, PDPT 1개, PD 64개 (264KB)
 *           메모리마다 캐시 방식을 다르게 정한다
 *             - 0~3GB와 4GB 위의 메모리(ramBase부터 ramSize) : Write-Back (보통 메모리)
 *             - 프레임버퍼 : PWT만 1. 커널이 PAT를 바꾸어 Write-Combining(화면에 빠르게 쓰기)이 된다
 *             - 나머지 3GB 위 : 캐시 끔 (PCI 장치, APIC의 레지스터)
 *  입력   : framebufferBase (UINT64) - 프레임버퍼 주소
 *           framebufferSize (UINT64) - 프레임버퍼 크기
 *           secondBase (UINT64) - 둘째 모니터의 프레임버퍼 주소, 없으면 0
 *           secondSize (UINT64) - 그 크기
 *           ramBase (UINT64) - 4GB 위쪽 메모리의 시작
 *           ramSize (UINT64) - 4GB 위쪽 메모리의 크기
 *  출력   : 0x100000~0x141FFF - 완성된 페이지 테이블
 *  반환   : 없음
 *  콜스택 : UEFI 펌웨어 → efi_main() → BuildPageTables()
 *  호출하는 곳 : efi_main()
 *  호출하는 함수 : BootMemZero()
 */
static void BuildPageTables(UINT64 framebufferBase, UINT64 framebufferSize, UINT64 secondBase, UINT64 secondSize,
                            UINT64 ramBase, UINT64 ramSize)
{
    UINT64 *pml4 = (UINT64 *)0x100000ULL;
    UINT64 *pdpt = (UINT64 *)0x101000ULL;
    UINT64 *pd   = (UINT64 *)0x102000ULL;

    BootMemZero((void *)0x100000ULL, 0x42000ULL); // 264KB (PML4 + PDPT + 64 PDs)

    // PML4[0] -> PDPT (512GB)
    // [비트] PDPT 주소에 P(있음), RW(쓰기 가능), US(유저 접근 가능) 비트를 붙인다. 주소의 하위 12비트가 비어 있어 가능하다
    pml4[0] = 0x101000ULL | PT_FLAG_P | PT_FLAG_RW | PT_FLAG_US;

    // PDPT[0..63] -> 64 PDs (64GB total)
    for (UINT64 i = 0; i < 64; i++) {
        // [비트] i번째 PD의 주소에 같은 플래그를 붙인다. 항목 하나가 1GB를 맡는다
        pdpt[i] = (0x102000ULL + i * 0x1000ULL) | PT_FLAG_P | PT_FLAG_RW | PT_FLAG_US;
    }

    // [비트] 프레임버퍼 시작을 2MB 경계로 내린다
    UINT64 fbStart = framebufferBase & ~0x1FFFFFULL;
    // [비트] 프레임버퍼 끝을 2MB 경계로 올린다
    UINT64 fbEnd   = (framebufferBase + framebufferSize + 0x1FFFFFULL) & ~0x1FFFFFULL;

    // 64 * 512 = 32768 entries of 2MB pages
    for (UINT64 i = 0; i < 64ULL * 512ULL; i++) {
        UINT64 physAddr = i * 0x200000ULL;
        // [비트] PS 비트(비트 7)를 켜면 PD 항목이 4KB 테이블 대신 2MB 페이지를 바로 가리킨다
        UINT64 flags    = PT_FLAG_P | PT_FLAG_RW | PT_FLAG_US | PT_FLAG_PS;

        // Map GOP framebuffer with PWT=1, PCD=0 (PAT1 -> Write-Combining in Kernel64)
        // even when framebufferBase >= 0xC0000000; mark other >= 3GB MMIO/APIC UC.
        if ((framebufferSize > 0 && physAddr >= fbStart && physAddr < fbEnd) ||
            (secondBase != 0 && physAddr + 0x200000ULL > secondBase && physAddr < secondBase + secondSize)) {
            // [비트] PWT만 켠다. 커널의 PAT 1번 칸이 Write-Combining이 된다
            flags |= PT_FLAG_PWT;
        } else if (physAddr >= 0xC0000000ULL && !(physAddr >= ramBase && physAddr < ramBase + ramSize)) {
            // [비트] PCD와 PWT를 모두 켜면 캐시를 쓰지 않는다. 장치 레지스터는 읽고 쓰는 순서와 횟수가 그대로 지켜져야 한다
            flags |= PT_FLAG_PCD | PT_FLAG_PWT;
        }

        // [비트] 물리 주소와 플래그를 합쳐 항목 하나를 완성한다
        pd[i] = physAddr | flags;
    }
}

// =============================================================================
// Step 6: Populate Legacy Compatibility Block (0x7C09, 0x7C0A, 0x7E00)
// =============================================================================
/**
 *  예전 부트로더가 남기던 정보 채우기 (6단계)
 *
 *  기능   : BIOS 시절의 커널 코드가 읽는 위치에 같은 모양으로 값을 넣어, 커널이 부팅 방식과 상관없이 같은 곳을 읽게 한다
 *  입력   : bootInfo (const UEFIBOOTINFO*) - SetupGraphics()가 채운 화면 정보
 *  출력   : 0x7C09 - BSP 플래그 1
 *           0x7C0A - 그래픽 모드 플래그 1
 *           0x7E00 - VBE 모드 정보 256바이트 (해상도, 한 줄의 바이트 수, 색 위치, 프레임버퍼 주소의 하위 32비트)
 *  반환   : 없음
 *  콜스택 : UEFI 펌웨어 → efi_main() → PopulateLegacyCompatBlock()
 *  호출하는 곳 : efi_main()
 *  호출하는 함수 : BootMemZero()
 */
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
    // [비트] 32비트 칸에 넣을 수 있게 주소의 하위 32비트만 남긴다. 전체 주소는 UEFIBOOTINFO에 있다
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
/**
 *  커널로 넘어가기 (7단계)
 *
 *  기능   : 인터럽트를 끄고 CR4, EFER를 켠 뒤 우리 페이지 테이블(CR3)과 GDT를 올리고, 스택을 0x6FFFF8로 바꾼 다음
 *           lretq로 CS = 0x08, RIP = 0x200000으로 뛴다
 *             - CR4 | 0x620  : 비트 5 PAE, 비트 9 OSFXSR, 비트 10 OSXMMEXCPT (SSE 사용)
 *             - EFER | 0x101 : 비트 8 LME(64비트 모드), 비트 0 SCE(syscall 사용)
 *  입력   : 없음
 *  반환   : 돌아오지 않는다
 *  콜스택 : UEFI 펌웨어 → efi_main() → JumpToKernel64()
 *  호출하는 곳 : efi_main()
 */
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
/**
 *  부트로더의 시작 함수
 *
 *  기능   : 펌웨어가 부른다. 위의 1~7단계를 차례로 실행한다
 *             - 5분 뒤 PC를 다시 켜는 펌웨어 워치독을 먼저 끈다
 *             - ExitBootServices()는 메모리 지도가 그사이 바뀌면 실패하므로 지도를 다시 얻어 최대 8번 시도한다
 *             - 성공한 뒤에는 화면에 단계 번호(1~5)만 그린다. 실패하면 상태 코드를 그리고 멈춘다
 *  입력   : ImageHandle (EFI_HANDLE) - 이 프로그램의 핸들
 *           SystemTable (EFI_SYSTEM_TABLE*) - 펌웨어의 시스템 테이블
 *  반환   : EFI_STATUS EFIAPI - 성공하면 돌아오지 않는다 (커널로 넘어간다)
 *  콜스택 : UEFI 펌웨어 → efi_main()
 *  호출하는 함수 : PrintStr(), BootMemZero(), SetupGraphics(), HaltWithError(), PrintDec(), PrintHex(), FindACPIRSDP(), LoadKernelFile(), AnalyzeMemoryMap(), BootMemMove() 외 3개
 */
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
    // [비트] ACPI 플래그가 켜져 있는지 비트 1만 골라 검사한다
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
    // [비트] AP 시작 코드를 놓았다는 플래그(비트 3)를 켠다
    bootInfo.dwFlags |= UEFI_BOOTFLAG_AP_TRAMPOLINE;

    // Write UEFIBOOTINFO at 0x8000 and Legacy Compatibility Info at 0x7C09/0x7C0A/0x7E00
    BootMemMove((void *)UEFI_BOOTINFO_ADDRESS, &bootInfo, sizeof(bootInfo));
    PopulateLegacyCompatBlock(&bootInfo);

    UEFIBootTraceMark(&bootInfo, 4);

    // Build 64GB identity-mapped Page Tables at 0x100000
    BuildPageTables(bootInfo.qwFramebufferBase, bootInfo.qwFramebufferSize, bootInfo.qwSecondBase, bootInfo.qwSecondSize,
                    bootInfo.qwHighRAMBase, bootInfo.qwHighRAMSize);

    // Jump to Kernel64 EntryPoint.s (0x200000) with clean GDT and 0x6FFFF8 stack
    UEFIBootTraceMark(&bootInfo, 5);
    JumpToKernel64();
}
