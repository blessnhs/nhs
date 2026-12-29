/**
 *  파일 : DebugLog.c
 *
 *  전체 기능 : 디버그 로그(JGOSDBG.LOG)와 멈춤 감시
 *    기록 : DebugLog_Write()가 메모리의 64KB 원형 버퍼와 시리얼 포트에 쓴다. 어디서든(인터럽트 안에서도) 부를 수 있다
 *    저장 : DebugLog_FlushTask()가 0.25초마다 바뀐 섹터만 USB의 JGOSDBG.LOG에 쓴다. 파일은 부팅할 때 미리 만들고
 *           섹터 번호를 외워 두어, 커널이 멈춰도 파일 시스템을 거치지 않고 저장할 수 있다
 *    감시 : 타이머 인터럽트가 코어마다 지금 실행하는 주소를 남기고, 창 관리자나 코어가 5초 넘게 멈추면
 *           상태를 기록하고 화면에 표시한다. F12를 누르면 직접 기록할 수 있다
 *    주소를 함수 이름으로 바꾸는 표는 빌드할 때 gen_ksyms.py가 만든다
 *
 *  이 파일을 쓰는 곳 : USB/xhci.c, WIN32/PELoader.c, FileExplorer.c, CrashDump.c, Power.c, STORAGE/usb_msd.c, WIN32/WoW64.c, FS/ntfs.c, DriverNdis.c, FS/vfs.c 외 53곳
 */
#include "DebugLog.h"
#include "Utility.h"
#include "Font.h"
#include "UEFIBootInfo.h"
#include "DynamicMemory.h"
#include "MultiProcessor.h"
#include "MPConfigurationTable.h"
#include "ACPI.h"
#include "LocalAPIC.h"
#include "AssemblyUtility.h"
#include "FS/vfs.h"
#include "FS/blockdev.h"
#include "STORAGE/ahci.h"
#include "STORAGE/nvme.h"
#include "STORAGE/usb_msd.h"
#include "AUDIO/hda.h"
#include "USB/xhci.h"
#include "USB/usb.h"
#include "Task.h"
#include "DriverManager.h"
#include "WIN32/PELoader.h"
#include <stdarg.h>

// Auto-generated .rodata-only kernel symbol table (see gen_ksyms.py)
typedef struct {
    DWORD dwAddr;
    DWORD dwNameOffset;
} KERNEL_SYM_ENTRY;

extern const DWORD            g_dwKernelSymbolCount;
extern const KERNEL_SYM_ENTRY g_vstKernelSymbols[];
extern const char             g_vcKernelSymbolNames[];

typedef struct {
    volatile BOOL  active;
    volatile QWORD lastTick;
    volatile QWORD lastRIP;
    volatile QWORD lastRSP;
    volatile QWORD lastRFLAGS;
    volatile QWORD lastTaskID;
} CORE_WATCH_SNAP;

static CORE_WATCH_SNAP g_coreSnap[MAXPROCESSORCOUNT];
static volatile BOOL   g_wmStarted = FALSE;
static volatile QWORD  g_wmHeartbeatTick = 0;
static volatile QWORD  g_wdLastCheckTick = 0;
static volatile QWORD  g_wdLastDumpTick = 0;
static volatile QWORD  g_f12LastDumpTick = 0;
static volatile BYTE   g_dbgDumpInProgress = 0;
static volatile BYTE   g_dbgUrgentFlush = 0;
static volatile QWORD  g_dbgUrgentFlushTick = 0;
static volatile BYTE   g_dbgIsrFallbackTried = 0;

static char      g_dbgBuf[DEBUGLOG_SIZE];
static BYTE      g_dbgDirty[DEBUGLOG_MAX_SECTORS];
static QWORD     g_dbgSectorLBA[DEBUGLOG_MAX_SECTORS];
static int       g_dbgSectorCount = 0;
static BLOCKDEV* g_dbgDev = NULL;
static char      g_dbgDrive = '?';
static volatile BOOL g_dbgReady = FALSE;

static DWORD     g_dbgWritePos = 0;
static DWORD     g_dbgWrapCount = 0;
static DWORD     g_dbgSeq = 0;
static volatile DWORD g_dbgDirtyCount = 0;

static volatile BYTE g_dbgLock = 0;
static volatile int  g_dbgCrashMode = 0;    // >0 while an exception is being reported
static volatile int  g_dbgCrashBottom = 0;  // bottom of the crash panel on screen (0 = none)
static volatile BYTE g_dbgFlushing = 0;
static volatile int  g_dbgCrashStatusY = 0;         // where the crash panel shows if the log was saved
static QWORD         g_dbgCrashedTask[8];           // tasks that died in the kernel
static volatile int  g_dbgCrashedTasks = 0;

static char      g_dbgLastStage[96] = "BOOT";
static char      g_dbgLastPath[256] = "";
static BYTE      g_dbgFlushTmp[8 * DEBUGLOG_SECTOR_SIZE];
static BYTE      g_dbgCrashTmp[8 * DEBUGLOG_SECTOR_SIZE];   // the interrupted flush may still use the other one
static BOOL      g_dbgBufInitialized = FALSE;

/**
 *  로그 버퍼가 처음이면 비우기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  주의   : 로그 잠금을 쥐고 불러야 한다
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_Init() → DebugLog_Write() → dbg_ensure_buf_locked()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_ReportNested() → DebugLog_Write() → dbg_ensure_buf_locked()
 *  호출하는 곳 : DebugLog_Write(), DebugLog_Init(), DebugLog_CopyTail()
 *  호출하는 함수 : memset()
 */
static void dbg_ensure_buf_locked(void)
{
    if (!g_dbgBufInitialized)
    {
        memset(g_dbgBuf, ' ', sizeof(g_dbgBuf));
        memset(g_dbgDirty, 0, sizeof(g_dbgDirty));
        g_dbgBuf[DEBUGLOG_SIZE - 2] = '\r';
        g_dbgBuf[DEBUGLOG_SIZE - 1] = '\n';
        g_dbgWritePos = 0;
        g_dbgWrapCount = 0;
        g_dbgSeq = 0;
        g_dbgDirtyCount = 0;
        g_dbgBufInitialized = TRUE;
    }
}

/**
 *  로그 버퍼 잠그기
 *
 *  기능   : 커널이 멈추는 중이면 오래 기다리지 않고 넘어간다 (잠근 코어가 이미 죽었을 수 있다)
 *  입력   : 없음
 *  반환   : BOOL - 끄기 전의 인터럽트 상태
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_Init() → DebugLog_Write() → dbg_lock_acquire()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_ReportNested() → DebugLog_Write() → dbg_lock_acquire()
 *  호출하는 곳 : DebugLog_SetStage(), DebugLog_GetStage(), DebugLog_Write(), DebugLog_Init(), DebugLog_DetachUSBDisk(), dbg_flush_internal(), DebugLog_CopyTail()
 *  호출하는 함수 : SetInterruptFlag()
 */
static BOOL dbg_lock_acquire(void)
{
    BOOL bInt = SetInterruptFlag(FALSE);
    DWORD spins = 0;
    while (__atomic_exchange_n(&g_dbgLock, 1, __ATOMIC_ACQUIRE) != 0)
    {
        __asm__ volatile("pause");
        // The crashed code may itself hold this lock; a crash report must never hang on it
        if (g_dbgCrashMode > 0 && ++spins > 50000000U)
            break;
    }
    return bInt;
}

/**
 *  로그 버퍼 잠금 풀기
 *
 *  입력   : bInt (BOOL) - dbg_lock_acquire()가 돌려준 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_Init() → DebugLog_Write() → dbg_lock_release()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_ReportNested() → DebugLog_Write() → dbg_lock_release()
 *  호출하는 곳 : DebugLog_SetStage(), DebugLog_GetStage(), DebugLog_Write(), DebugLog_Init(), DebugLog_DetachUSBDisk(), dbg_flush_internal(), DebugLog_CopyTail()
 *  호출하는 함수 : SetInterruptFlag()
 */
static void dbg_lock_release(BOOL bInt)
{
    __atomic_store_n(&g_dbgLock, 0, __ATOMIC_RELEASE);
    SetInterruptFlag(bInt);
}

/**
 *  지금 코어 번호
 *
 *  입력   : 없음
 *  반환   : WORD - 코어 번호
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_Init() → DebugLog_Write() → dbg_safe_apic_id()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_ReportNested() → DebugLog_Write() → dbg_safe_apic_id()
 *  호출하는 곳 : DebugLog_Write()
 *  호출하는 함수 : GetAPICID()
 */
static WORD dbg_safe_apic_id(void)
{
    return GetAPICID();
}

/**
 *  저장해야 할 섹터 표시
 *
 *  입력   : startOff (DWORD) - 바뀐 부분의 시작
 *           len (DWORD) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → dbg_mark_dirty_range()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → dbg_flush_internal() → dbg_mark_dirty_range()
 *  호출하는 곳 : dbg_append_locked(), DebugLog_Init(), dbg_flush_internal()
 */
static void dbg_mark_dirty_range(DWORD startOff, DWORD len)
{
    if (len == 0 || startOff >= DEBUGLOG_SIZE)
        return;
    DWORD endOff = startOff + len - 1;
    if (endOff >= DEBUGLOG_SIZE)
        endOff = DEBUGLOG_SIZE - 1;
    DWORD s0 = startOff / DEBUGLOG_SECTOR_SIZE;
    DWORD s1 = endOff / DEBUGLOG_SECTOR_SIZE;
    DWORD s;
    for (s = s0; s <= s1 && s < DEBUGLOG_MAX_SECTORS; s++)
    {
        if (g_dbgDirty[s] == 0)
        {
            g_dbgDirty[s] = 1;
            g_dbgDirtyCount++;
        }
    }
}

/**
 *  로그 버퍼에 글 덧붙이기
 *
 *  기능   : 끝에 닿으면 처음부터 다시 쓴다. 마지막 글 뒤에는 항상 END_OF_LOG 표시를 두어 어디까지가 최신인지 알 수 있다
 *  입력   : text (const char*) - 덧붙일 글
 *           len (int) - 바이트 수 (480까지)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_Init() → DebugLog_Write() → dbg_append_locked()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_ReportNested() → DebugLog_Write() → dbg_append_locked()
 *  호출하는 곳 : DebugLog_Write()
 *  호출하는 함수 : memset(), dbg_mark_dirty_range(), memcpy(), sprintf(), GetTickCount()
 */
static void dbg_append_locked(const char* text, int len)
{
    if (len <= 0)
        return;
    if (len > 480)
        len = 480;

    // Reserve 96 bytes for the trailing end-of-log marker
    if (g_dbgWritePos + (DWORD)len + 96 >= DEBUGLOG_SIZE)
    {
        // Pad remaining tail bytes with spaces so old partial lines aren't left behind
        DWORD rem = DEBUGLOG_SIZE - g_dbgWritePos;
        if (rem > 0)
        {
            memset(g_dbgBuf + g_dbgWritePos, ' ', (int)rem);
            if (rem >= 2)
            {
                g_dbgBuf[DEBUGLOG_SIZE - 2] = '\r';
                g_dbgBuf[DEBUGLOG_SIZE - 1] = '\n';
            }
            dbg_mark_dirty_range(g_dbgWritePos, rem);
        }
        g_dbgWritePos = 0;
        g_dbgWrapCount++;
    }

    memcpy(g_dbgBuf + g_dbgWritePos, text, len);
    dbg_mark_dirty_range(g_dbgWritePos, (DWORD)len);
    g_dbgWritePos += (DWORD)len;

    // Write a clear end marker immediately after the latest line so wraparound is unambiguous
    char marker[96];
    int mlen = sprintf(marker, "=== END_OF_LOG seq=%u wrap=%u tick=%lu ===\r\n",
                       g_dbgSeq, g_dbgWrapCount, GetTickCount());
    if (g_dbgWritePos + (DWORD)mlen < DEBUGLOG_SIZE)
    {
        memcpy(g_dbgBuf + g_dbgWritePos, marker, mlen);
        // Clear next 64 bytes to spaces so previous wrap content doesn't glue onto marker
        DWORD clearPos = g_dbgWritePos + (DWORD)mlen;
        DWORD clearLen = (clearPos + 64 <= DEBUGLOG_SIZE) ? 64 : (DEBUGLOG_SIZE - clearPos);
        if (clearLen > 0)
            memset(g_dbgBuf + clearPos, ' ', (int)clearLen);
        dbg_mark_dirty_range(g_dbgWritePos, (DWORD)mlen + clearLen);
    }
}

/**
 *  지금 하는 일과 파일 경로 남기기
 *
 *  기능   : 멈추거나 예외가 났을 때 무엇을 하던 중이었는지 알려 준다
 *  입력   : stage (const char*) - 하는 일. NULL이면 바꾸지 않는다
 *           path (const char*) - 다루는 파일. NULL이면 바꾸지 않는다
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ListDir() → VFS_ListDir() → DebugLog_SetStage()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsListDirCmd() → VFS_ListDirAll() → VFS_ListDir() → DebugLog_SetStage()
 *  호출하는 곳 : VFS_ListDir(), fe_list_directory(), fe_exe_launch_task(), Win32_TaskTrampoline(), Win32_ExecutePEWithError()
 *  호출하는 함수 : dbg_lock_acquire(), strlen(), memcpy(), dbg_lock_release()
 */
void DebugLog_SetStage(const char* stage, const char* path)
{
    BOOL bInt = dbg_lock_acquire();
    if (stage)
    {
        int len = (int)strlen(stage);
        if (len >= (int)sizeof(g_dbgLastStage)) len = (int)sizeof(g_dbgLastStage) - 1;
        memcpy(g_dbgLastStage, stage, len);
        g_dbgLastStage[len] = '\0';
    }
    if (path)
    {
        int len = (int)strlen(path);
        if (len >= (int)sizeof(g_dbgLastPath)) len = (int)sizeof(g_dbgLastPath) - 1;
        memcpy(g_dbgLastPath, path, len);
        g_dbgLastPath[len] = '\0';
    }
    dbg_lock_release(bInt);
}

/**
 *  마지막으로 남긴 일과 파일 경로 읽기
 *
 *  입력   : stageMax (int) - outStage의 크기
 *           pathMax (int) - outPath의 크기
 *  출력   : outStage (char*) - 하는 일
 *           outPath (char*) - 파일 경로
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_Report() → DebugLog_GetStage()
 *           또는 부트로더 → START → Main() → ChangeKeyboardLED() → WaitForACKAndPutOtherScanCode() → ConvertScanCodeAndPutQueue() → DebugLog_TriggerFreezeDump() → DebugLog_GetStage()
 *  호출하는 곳 : dbg_draw_freeze_banner(), DebugLog_TriggerFreezeDump(), CrashDump_Report()
 *  호출하는 함수 : dbg_lock_acquire(), strlen(), memcpy(), dbg_lock_release()
 */
void DebugLog_GetStage(char* outStage, int stageMax, char* outPath, int pathMax)
{
    BOOL bInt = dbg_lock_acquire();
    if (outStage && stageMax > 0)
    {
        int len = (int)strlen(g_dbgLastStage);
        if (len >= stageMax) len = stageMax - 1;
        memcpy(outStage, g_dbgLastStage, len);
        outStage[len] = '\0';
    }
    if (outPath && pathMax > 0)
    {
        int len = (int)strlen(g_dbgLastPath);
        if (len >= pathMax) len = pathMax - 1;
        memcpy(outPath, g_dbgLastPath, len);
        outPath[len] = '\0';
    }
    dbg_lock_release(bInt);
}

/**
 *  로그 한 줄 쓰기
 *
 *  기능   : [#번호 T:시각 C코어] [태그] 내용 모양으로 메모리와 시리얼 포트(COM1)에 쓴다. 메모리 할당을 하지 않는다
 *  입력   : tag (const char*) - 분류 (예: "BOOT", "USB"). NULL이면 LOG
 *           fmt (const char*) - 형식 문자열
 *           ... (가변 인자) - 형식에 맞는 값들
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_Init() → DebugLog_Write()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_ReportNested() → DebugLog_Write()
 *  호출하는 곳 : DebugLog_Init(), DebugLog_TriggerFreezeDump(), DebugLog_ReportDeadlock(), hda_start_rings(), hda_setup_codec(), hda_activate(), hda_probe(), HDA_InstallDevice() 외 169곳
 *  호출하는 함수 : vsprintf(), GetTickCount(), dbg_safe_apic_id(), dbg_lock_acquire(), dbg_ensure_buf_locked(), sprintf(), dbg_append_locked(), InPortByte, OutPortByte, dbg_lock_release()
 */
void DebugLog_Write(const char* tag, const char* fmt, ...)
{
    char body[2 * VFS_MAX_PATH + 384];      // 경로 두 개까지 들어갈 수 있다
    va_list ap;
    va_start(ap, fmt);
    vsprintf(body, fmt, ap);
    va_end(ap);

    char line[sizeof(body) + 96];
    QWORD tick = GetTickCount();
    WORD core = dbg_safe_apic_id();

    BOOL bInt = dbg_lock_acquire();
    dbg_ensure_buf_locked();
    DWORD seq = ++g_dbgSeq;
    int len = sprintf(line, "[#%05u T:%08lu C%u] [%s] %s\r\n",
                      seq, tick, (DWORD)core, tag ? tag : "LOG", body);
    dbg_append_locked(line, len);
    for (int si = 0; si < len; si++)
    {
        // [비트] 라인 상태의 비트 5(보내기 버퍼 빔)를 최대 2000번 확인한 뒤 보낸다
        for (int spin = 0; spin < 2000 && (InPortByte(0x3FD) & 0x20) == 0; spin++) ;
        OutPortByte(0x3F8, (BYTE)line[si]);
    }
    dbg_lock_release(bInt);
}

/**
 *  로그를 저장할 드라이브 고르기
 *
 *  기능   : 커널이 들어 있는 USB → 커널이 있는 FAT 드라이브 → USB의 FAT → 아무 FAT 순서로 고른다
 *  입력   : 없음
 *  반환   : char - 드라이브 글자, 없으면 '?'
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → dbg_find_target_drive()
 *  호출하는 곳 : DebugLog_Init()
 *  호출하는 함수 : VFS_CopyVolumeSnapshot(), VFS_GetFileSize()
 */
static char dbg_find_target_drive(void)
{
    VFS_VOLUME_INFO vols[VFS_MAX_VOLUMES];
    int count = VFS_CopyVolumeSnapshot(vols);
    char usbFat = '?';
    char anyBootFat = '?';
    char anyFat = '?';
    int i;

    for (i = 0; i < count; i++)
    {
        if ((vols[i].fsType != VFS_FS_FAT32 && vols[i].fsType != VFS_FS_FAT16) || vols[i].readOnly)
            continue;
        if (anyFat == '?')
            anyFat = vols[i].letter;
        char kpath[] = "?:/EFI/JGOS/Kernel64.bin";
        kpath[0] = vols[i].letter;
        BOOL hasKernel = (VFS_GetFileSize(kpath) > 0) ? TRUE : FALSE;
        if (vols[i].bus == BLOCKDEV_BUS_USB)
        {
            if (usbFat == '?')
                usbFat = vols[i].letter;
            if (hasKernel)
                return vols[i].letter;
        }
        else if (hasKernel && anyBootFat == '?')
        {
            anyBootFat = vols[i].letter;
        }
    }
    if (anyBootFat != '?')
        return anyBootFat;
    if (usbFat != '?')
        return usbFat;
    return anyFat;
}

/**
 *  지금 CPU가 기본 속도의 몇 %로 도는지 재기
 *
 *  기능   : 펌웨어가 CPU를 느린 상태로 넘겨주었는지 로그로 알기 위한 것이다. 바꾸지는 않는다. 1ms쯤 걸린다
 *  입력   : 없음
 *  반환   : int - %. CPU가 알려 주지 않으면 0 (QEMU 등)
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → dbg_cpu_speed()
 *  호출하는 곳 : DebugLog_Init()
 *  호출하는 함수 : SetInterruptFlag(), ReadTSC()
 */
static int dbg_cpu_speed(void)
{
    DWORD a, b, c, d, lo, hi, v[4][2];
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0), "c"(0));
    if (a < 6) return 0;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(6), "c"(0));
    // [비트] 비트 0 = MPERF(0xE7, 기본 속도로 센다)와 APERF(0xE8, 실제 속도로 센다)가 있다
    if (!(c & 1)) return 0;
    BOOL previous = SetInterruptFlag(FALSE);    // 재는 동안 다른 코어로 옮겨지지 않게 한다
    for (int i = 0; i < 2; i++)
    {
        for (int k = 0; k < 2; k++)
        {
            __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xE7 + k));
            v[i * 2 + k][0] = lo;
            v[i * 2 + k][1] = hi;
        }
        if (i == 0)
            for (QWORD start = ReadTSC(); ReadTSC() - start < 3000000ULL; ) __asm__ volatile("pause");
    }
    SetInterruptFlag(previous);
    // [비트] 위 32비트와 아래 32비트를 합쳐 64비트 값으로 만든다
    QWORD base = (((QWORD)v[2][1] << 32) | v[2][0]) - (((QWORD)v[0][1] << 32) | v[0][0]);
    QWORD real = (((QWORD)v[3][1] << 32) | v[3][0]) - (((QWORD)v[1][1] << 32) | v[1][0]);
    return base ? (int)(real * 100 / base) : 0;
}

/**
 *  로그 파일 준비
 *
 *  기능   : 64KB 파일을 새로 만들고 섹터 번호를 알아 둔다. 저장할 드라이브가 아직 없으면 그냥 돌아오고 나중에 다시 시도한다
 *           준비되면 메모리 크기, USB 상태 등 시작 정보를 남긴다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init()
 *  호출하는 곳 : DebugLog_FlushTask(), FileExplorerTask(), BootDevices()
 *  호출하는 함수 : dbg_lock_acquire(), dbg_ensure_buf_locked(), dbg_lock_release(), dbg_find_target_drive(), sprintf(), AllocateMemory(), memset(), VFS_WriteFile(), FreeMemory(), VFS_GetFileSize() 외 21개
 */
void DebugLog_Init(void)
{
    {
        BOOL bInt = dbg_lock_acquire();
        dbg_ensure_buf_locked();
        dbg_lock_release(bInt);
    }

    if (g_dbgReady)
        return;

    char drive = dbg_find_target_drive();
    if (drive == '?')
        return;

    char logPath[32];
    sprintf(logPath, "%c:/%s", drive, DEBUGLOG_FILENAME);

    // Pre-allocate fixed 64KB text file on FAT32 ONCE so subsequent flushes only
    // overwrite dirty 512-byte sectors directly (fast, zero FAT/dir churn, crash-safe).
    BYTE* initBuf = (BYTE*)AllocateMemory(DEBUGLOG_SIZE);
    if (!initBuf)
        return;
    memset(initBuf, ' ', DEBUGLOG_SIZE);
    initBuf[DEBUGLOG_SIZE - 2] = '\r';
    initBuf[DEBUGLOG_SIZE - 1] = '\n';

    BOOL created = VFS_WriteFile(logPath, initBuf, DEBUGLOG_SIZE);
    FreeMemory(initBuf);
    if (!created)
    {
        if (VFS_GetFileSize(logPath) < DEBUGLOG_SIZE)
        {
            DebugLog_Write("DBGERR", "VFS_WriteFile failed for %s", logPath);
            return;
        }
    }

    BLOCKDEV* dev = NULL;
    QWORD lbas[DEBUGLOG_MAX_SECTORS];
    int secCount = VFS_GetFileSectorMap(logPath, &dev, lbas, DEBUGLOG_MAX_SECTORS);
    if (!dev || secCount <= 0)
    {
        DebugLog_Write("DBGERR", "SectorMap failed for %s (dev=%p sec=%d)", logPath, dev, secCount);
        return;
    }

    BOOL bInt = dbg_lock_acquire();
    g_dbgDev = dev;
    g_dbgDrive = drive;
    g_dbgSectorCount = secCount;
    memcpy(g_dbgSectorLBA, lbas, secCount * (int)sizeof(QWORD));
    g_dbgReady = TRUE;
    // Mark already-buffered boot lines dirty so they flush immediately
    if (g_dbgWritePos > 0)
        dbg_mark_dirty_range(0, g_dbgWrapCount ? DEBUGLOG_SIZE : g_dbgWritePos + 96);
    dbg_lock_release(bInt);

    // Write comprehensive boot & storage inventory header
    QWORD dynStart = 0, dynTotal = 0, dynMeta = 0, dynUsed = 0;
    GetDynamicMemoryInformation(&dynStart, &dynTotal, &dynMeta, &dynUsed);
    DWORD xhciDiag[12];
    xhci_read_diagnostics(xhciDiag);

    DebugLog_Write("BOOT", "=== JG OS Debug Log Started on %c:/%s (sectors=%d, RAM=%luMB, HeapUsed=%lu/%luKB) ===",
                   drive, DEBUGLOG_FILENAME, secCount,
                   GetTotalRAMSize(), dynUsed / 1024, dynTotal / 1024);
    {
        QWORD highTotal, highUsed;
        GetHighMemoryInformation(&highTotal, &highUsed);
        DebugLog_Write("BOOT", "MEMORY installed=%luMB, for programs below 4GB=%luMB, above 4GB=%luMB",
                       // [비트] 바이트를 20칸 밀어 MB로 바꾼다
                       GetInstalledRAMSize(), dynTotal >> 20, highTotal >> 20);
    }
    {
        int speed = dbg_cpu_speed();
        if (speed > 0)
            DebugLog_Write("BOOT", "CPU runs at %d%% of its base speed", speed);
    }
    {
        char apicBuf[96];
        int apPos = 0, apCnt = GetOnlineProcessorCount(), ai;
        apicBuf[0] = '\0';
        for (ai = 0; ai < apCnt && ai < 12 && apPos < 80; ai++)
        {
            WORD cid = GetOnlineAPICIDByIndex(ai);
            DWORD hwid = GetHardwareAPICIDOfCore(cid);
            apPos += sprintf(apicBuf + apPos, "%s%u(hw%u)", ai ? "," : "", (DWORD)cid, hwid);
        }
        if (apCnt > 12 && apPos < 90)
            apPos += sprintf(apicBuf + apPos, ",...");
        DebugLog_Write("BOOT", "CPUs=%d(online=%d max=%u parked=%u x2apic=%d cores=[%s]) NVMe=%d AHCI=%d HDA=%d xHCI(ctrl=%u run=%u ports=%u pwr=%u conn=%u ped=%u err=%u probe=%u slot=%u setup=%u)",
                       GetProcessorCount(), apCnt, GetMaxBootableCores(), GetParkedCoreCount(),
                       IsX2APICEnabled() ? 1 : 0, apicBuf, nvme_getDriveCount(), ahci_getDriveCount(),
                       HDA_IsAvailable() ? 1 : 0,
                       xhciDiag[0], xhciDiag[2], xhciDiag[4], xhciDiag[5],
                       xhciDiag[6], xhciDiag[7], xhciDiag[8], xhciDiag[9],
                       xhciDiag[10], xhciDiag[11]);
    }

    VFS_VOLUME_INFO vols[VFS_MAX_VOLUMES];
    int vcnt = VFS_CopyVolumeSnapshot(vols);
    int i;
    for (i = 0; i < vcnt; i++)
    {
        DebugLog_Write("VOL", "%c: [%s] %s(%s) Label='%s' StartLBA=%lu Sectors=%lu (%luMB)%s",
                       vols[i].letter,
                       vols[i].fsTypeName,
                       vols[i].busName,
                       vols[i].devName,
                       vols[i].label,
                       vols[i].startLBA,
                       vols[i].sectorCount,
                       vols[i].sizeMB,
                       vols[i].isSystemDefault ? " [DEFAULT]" : "");
    }

    DebugLog_Flush();
}

/**
 *  로그가 있는 USB가 빠졌을 때 저장 멈추기
 *
 *  입력   : usbDiskCtx (void*) - 빠진 디스크. 로그 파일이 있는 디스크가 아니면 아무것도 하지 않는다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowUSBInfo() → VFS_EjectUSB() → DebugLog_DetachUSBDisk()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → hc_detachHubChildDevice() → usb_destroyDevice() → usb_destroyMSD() → VFS_DetachUSBDisk() → DebugLog_DetachUSBDisk()
 *  호출하는 곳 : VFS_DetachUSBDisk(), VFS_EjectUSB()
 *  호출하는 함수 : dbg_lock_acquire(), dbg_lock_release()
 */
void DebugLog_DetachUSBDisk(void* usbDiskCtx)
{
    if (!usbDiskCtx)
        return;
    BOOL matched = FALSE;
    BOOL bInt = dbg_lock_acquire();
    if (g_dbgReady && g_dbgDev && g_dbgDev->bus == BLOCKDEV_BUS_USB && g_dbgDev->ctx == usbDiskCtx)
    {
        g_dbgReady = FALSE;
        g_dbgDev = NULL;
        g_dbgSectorCount = 0;
        g_dbgDrive = '?';
        matched = TRUE;
    }
    dbg_lock_release(bInt);

    /* Wait briefly for any in-flight flush to finish before usb_destroyMSD frees the disk struct */
    if (matched)
    {
        for (DWORD i = 0; i < 200000U; i++)
        {
            if (__atomic_load_n(&g_dbgFlushing, __ATOMIC_ACQUIRE) == 0)
                break;
            __asm__ volatile("pause");
        }
    }
}

/**
 *  아직 저장하지 않은 로그가 있는가
 *
 *  입력   : 없음
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) DebugLog_FlushTask() → DebugLog_HasPending()
 *  호출하는 곳 : DebugLog_FlushTask(), FileExplorerTask()
 */
BOOL DebugLog_HasPending(void)
{
    return (g_dbgReady && g_dbgDirtyCount > 0) ? TRUE : FALSE;
}

/**
 *  로그를 저장하는 드라이브
 *
 *  입력   : 없음
 *  반환   : char - 드라이브 글자, 없으면 '?'
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → DebugLog_GetDriveLetter()
 *  호출하는 곳 : FileExplorerTask()
 */
char DebugLog_GetDriveLetter(void)
{
    return g_dbgDrive;
}

/**
 *  The caller owns g_dbgFlushing. emergencyMode: the VFS mutex is not taken.
 *
 *  기능   : 바뀐 섹터를 이어진 것끼리 8개까지 묶어 디스크에 쓴다. 실패하면 커널이 멈춘 상태일 때만 다시 쓰도록 표시한다
 *  입력   : emergencyMode (BOOL) - TRUE면 파일 시스템의 잠금을 거치지 않고 디스크에 바로 쓴다
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → dbg_flush_internal()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → DebugLog_Flush() → dbg_flush_internal()
 *  호출하는 곳 : DebugLog_Flush(), DebugLog_EmergencyFlushFromException()
 *  호출하는 함수 : dbg_lock_acquire(), memcpy(), dbg_lock_release(), BlockDev_Write(), VFS_WriteRawSectors(), DebugLog_IsKernelCrashed(), dbg_mark_dirty_range()
 */
static void dbg_flush_internal(BOOL emergencyMode)
{
    BYTE* tmp = emergencyMode ? g_dbgCrashTmp : g_dbgFlushTmp;
    int s = 0;
    while (s < g_dbgSectorCount)
    {
        if (!g_dbgReady || !g_dbgDev)
            break;

        // Find next dirty sector
        while (s < g_dbgSectorCount && g_dbgDirty[s] == 0)
            s++;
        if (s >= g_dbgSectorCount)
            break;

        // Batch up to 8 contiguous dirty LBAs for fast single-command write
        int batch = 1;
        QWORD baseLba = g_dbgSectorLBA[s];
        while (batch < 8 && (s + batch) < g_dbgSectorCount &&
               g_dbgDirty[s + batch] != 0 &&
               g_dbgSectorLBA[s + batch] == baseLba + (QWORD)batch)
        {
            batch++;
        }

        // Snapshot dirty sectors under short spinlock and clear their dirty flags
        BOOL bInt = dbg_lock_acquire();
        memcpy(tmp, g_dbgBuf + s * DEBUGLOG_SECTOR_SIZE, batch * DEBUGLOG_SECTOR_SIZE);
        int k;
        for (k = 0; k < batch; k++)
        {
            if (g_dbgDirty[s + k] != 0)
            {
                g_dbgDirty[s + k] = 0;
                if (g_dbgDirtyCount > 0)
                    g_dbgDirtyCount--;
            }
        }
        BLOCKDEV* dev = g_dbgDev;
        dbg_lock_release(bInt);

        BOOL ok;
        if (emergencyMode)
            ok = BlockDev_Write(dev, baseLba, (DWORD)batch, tmp);
        else
            ok = VFS_WriteRawSectors(dev, baseLba, (DWORD)batch, tmp);

        if (!ok)
        {
            // Stop flushing on I/O failure to avoid hanging if USB was unplugged.
            // A crash report is kept, so that the log task can try again.
            if (DebugLog_IsKernelCrashed())
            {
                bInt = dbg_lock_acquire();
                dbg_mark_dirty_range((DWORD)s * DEBUGLOG_SECTOR_SIZE, (DWORD)batch * DEBUGLOG_SECTOR_SIZE);
                dbg_lock_release(bInt);
            }
            break;
        }

        s += batch;
    }
}

static void dbg_draw_crash_status(BOOL saved);

/**
 *  바뀐 로그를 파일에 저장
 *
 *  기능   : 파일 시스템이나 다른 저장 작업이 진행 중이면 다음 기회로 미룬다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → DebugLog_Flush()
 *           또는 Win32 앱 → [gs_vDDVtbl] dd_CreateSurface() → dd_alloc_surface() → DebugLog_Flush()
 *  호출하는 곳 : DebugLog_Init(), DebugLog_FlushTask(), ACPI_Shutdown(), ACPI_Reboot(), fe_list_directory(), fe_exe_launch_task(), fe_start_exe(), FileExplorerTask() 외 9곳
 *  호출하는 함수 : VFS_IsLockedByCrash(), VFS_IsLocked(), dbg_flush_internal(), DebugLog_IsKernelCrashed(), dbg_draw_crash_status()
 */
void DebugLog_Flush(void)
{
    if (!g_dbgReady || g_dbgDirtyCount == 0)
        return;
    // Never deadlock if caller accidentally invokes flush while holding VFS mutex
    BOOL dead = VFS_IsLockedByCrash();
    if (VFS_IsLocked() && !dead)
        return;
    if (__atomic_exchange_n(&g_dbgFlushing, 1, __ATOMIC_ACQUIRE) != 0)
        return;
    dbg_flush_internal(dead);
    __atomic_store_n(&g_dbgFlushing, 0, __ATOMIC_RELEASE);
    if (DebugLog_IsKernelCrashed() && g_dbgDirtyCount == 0)
        dbg_draw_crash_status(TRUE);
}

/**
 *  The disk is free when nobody holds the VFS mutex, or when its owner died. Another owner is
 *
 *  기능   : alive and may be in the middle of a disk command, so give it time to finish.
 *           최대 3초 동안 디스크를 쓸 수 있게 되기를 기다린다
 *  입력   : 없음
 *  반환   : BOOL - 저장할 것이 남지 않았으면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException()
 *  호출하는 곳 : DebugLog_OnTimerTick(), CommonExceptionHandler()
 *  호출하는 함수 : DebugLog_IsKernelCrashed(), GetTickCount(), VFS_TryLock(), VFS_IsLockedByCrash(), Schedule(), dbg_flush_internal(), USB_MSD_Flush(), VFS_Release(), dbg_draw_crash_status()
 */
BOOL DebugLog_EmergencyFlushFromException(void)
{
    BOOL crashed = DebugLog_IsKernelCrashed();
    BOOL locked = FALSE, mine = FALSE;
    if (g_dbgReady && g_dbgDirtyCount != 0)
    {
        QWORD start = GetTickCount();
        // The loop limit is for the case that the tick stands still
        for (DWORD i = 0; ; i++)
        {
            if (!locked)
                locked = VFS_TryLock();
            if (locked || VFS_IsLockedByCrash())
                mine = __atomic_exchange_n(&g_dbgFlushing, 1, __ATOMIC_ACQUIRE) == 0;
            if (mine || !crashed || i >= 3000000U || GetTickCount() - start >= 3000ULL)
                break;
            Schedule();
            __asm__ volatile("pause");
        }
        // A flush that waits for the mutex of a dead task never ends
        if (!mine && crashed && !locked && VFS_IsLockedByCrash())
            mine = TRUE;
        if (mine)
        {
            // The USB driver may add lines while it writes
            for (int pass = 0; pass < 3 && g_dbgReady && g_dbgDirtyCount != 0; pass++)
                dbg_flush_internal(TRUE);
            BLOCKDEV* dev = g_dbgDev;
            if (crashed && g_dbgReady && dev && dev->bus == BLOCKDEV_BUS_USB && g_dbgDirtyCount == 0)
                USB_MSD_Flush((disk_t*)dev->ctx);   // the user is about to switch the power off
            __atomic_store_n(&g_dbgFlushing, 0, __ATOMIC_RELEASE);
        }
        if (locked)
            VFS_Release();
    }
    BOOL saved = (g_dbgReady && g_dbgDirtyCount == 0) ? TRUE : FALSE;
    if (crashed)
        dbg_draw_crash_status(saved);
    return saved;
}

// =============================================================================
// Direct UEFI GOP Crash Banner (zero locks, zero heap allocations)
// =============================================================================
/**
 *  화면에 점 하나 바로 찍기 (잠금과 메모리 할당 없음)
 *
 *  입력   : uefi (UEFIBOOTINFO*) - 화면 정보 (프레임 버퍼 주소와 크기)
 *           x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           rgb (DWORD) - 색 (0x00RRGGBB)
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_ReportNested() → DebugLog_DrawCrashLines() → dbg_gop_rect() → dbg_gop_pixel()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → DebugLog_Flush() → dbg_draw_crash_status() → dbg_gop_text() → dbg_gop_pixel()
 *  호출하는 곳 : dbg_gop_rect(), dbg_gop_text()
 */
static void dbg_gop_pixel(UEFIBOOTINFO* uefi, int x, int y, DWORD rgb)
{
    if (!uefi || x < 0 || y < 0 ||
        (DWORD)x >= uefi->dwHorizontalResolution ||
        (DWORD)y >= uefi->dwVerticalResolution)
        return;

    DWORD px = rgb;
    if (uefi->dwPixelFormat == UEFI_PIXELFORMAT_RGBX8888)
        // [비트] RGBX 화면이면 빨강과 파랑의 자리를 바꾼다
        px = ((rgb & 0xFF) << 16) | (rgb & 0xFF00) | ((rgb >> 16) & 0xFF);

    if (uefi->dwBitsPerPixel == 32)
    {
        volatile DWORD* fb = (volatile DWORD*)uefi->qwFramebufferBase;
        fb[(QWORD)y * uefi->dwPixelsPerScanLine + (QWORD)x] = px;
    }
    else if (uefi->dwBitsPerPixel == 16)
    {
        // [비트] 16비트 색 : 빨강의 위 5비트를 비트 15~11에
        WORD c16 = (WORD)((((rgb >> 19) & 0x1F) << 11) |
                          // [비트] 초록의 위 6비트를 비트 10~5에
                          (((rgb >> 10) & 0x3F) << 5) |
                          // [비트] 파랑의 위 5비트를 비트 4~0에
                          ((rgb >> 3) & 0x1F));
        volatile WORD* fb = (volatile WORD*)uefi->qwFramebufferBase;
        fb[(QWORD)y * uefi->dwPixelsPerScanLine + (QWORD)x] = c16;
    }
}

/**
 *  색을 화면의 픽셀 값으로 바꾸기
 *
 *  입력   : uefi (UEFIBOOTINFO*) - 화면 정보 (프레임 버퍼 주소와 크기)
 *           rgb (DWORD) - 색 (0x00RRGGBB)
 *  반환   : DWORD - 픽셀 값
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_ReportNested() → DebugLog_DrawCrashLines() → dbg_gop_rect() → dbg_rgb_to_px()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → DebugLog_Flush() → dbg_draw_crash_status() → dbg_gop_text() → dbg_rgb_to_px()
 *  호출하는 곳 : dbg_gop_rect(), dbg_gop_text()
 */
static DWORD dbg_rgb_to_px(UEFIBOOTINFO* uefi, DWORD rgb)
{
    if (uefi->dwPixelFormat == UEFI_PIXELFORMAT_RGBX8888)
        // [비트] 빨강과 파랑의 자리를 바꾼다
        return ((rgb & 0xFF) << 16) | (rgb & 0xFF00) | ((rgb >> 16) & 0xFF);
    return rgb;
}

/**
 *  화면에 사각형을 바로 칠하기
 *
 *  입력   : uefi (UEFIBOOTINFO*) - 화면 정보 (프레임 버퍼 주소와 크기)
 *           x1 (int) - 왼쪽
 *           y1 (int) - 위
 *           x2 (int) - 오른쪽 (포함)
 *           y2 (int) - 아래 (포함)
 *           rgb (DWORD) - 색 (0x00RRGGBB)
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_ReportNested() → DebugLog_DrawCrashLines() → dbg_gop_rect()
 *           또는 부트로더 → START → MainForApplicationProcessor() → IdleTask() → LockForSpinLock() → DebugLog_ReportDeadlock() → dbg_draw_freeze_banner() → dbg_gop_rect()
 *  호출하는 곳 : DebugLog_DrawCrashLines(), dbg_draw_freeze_banner()
 *  호출하는 함수 : dbg_rgb_to_px(), dbg_gop_pixel()
 */
static void dbg_gop_rect(UEFIBOOTINFO* uefi, int x1, int y1, int x2, int y2, DWORD rgb)
{
    if (!uefi || !uefi->qwFramebufferBase)
        return;
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if ((DWORD)x2 >= uefi->dwHorizontalResolution) x2 = (int)uefi->dwHorizontalResolution - 1;
    if ((DWORD)y2 >= uefi->dwVerticalResolution)   y2 = (int)uefi->dwVerticalResolution - 1;
    if (x1 > x2 || y1 > y2)
        return;

    int x, y;
    if (uefi->dwBitsPerPixel == 32)
    {
        DWORD px = dbg_rgb_to_px(uefi, rgb);
        QWORD stride = uefi->dwPixelsPerScanLine;
        volatile DWORD* fb = (volatile DWORD*)uefi->qwFramebufferBase;
        for (y = y1; y <= y2; y++)
        {
            volatile DWORD* row = fb + (QWORD)y * stride;
            for (x = x1; x <= x2; x++)
                row[x] = px;
        }
        return;
    }

    for (y = y1; y <= y2; y++)
        for (x = x1; x <= x2; x++)
            dbg_gop_pixel(uefi, x, y, rgb);
}

/**
 *  화면에 영문 글자를 바로 쓰기
 *
 *  입력   : uefi (UEFIBOOTINFO*) - 화면 정보 (프레임 버퍼 주소와 크기)
 *           x (int) - 왼쪽 위치
 *           y (int) - 위쪽 위치
 *           fg (DWORD) - 글자 색
 *           bg (DWORD) - 바탕 색
 *           str (const char*) - 문자열
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_ReportNested() → DebugLog_DrawCrashLines() → dbg_gop_text()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → DebugLog_Flush() → dbg_draw_crash_status() → dbg_gop_text()
 *  호출하는 곳 : DebugLog_DrawCrashLines(), dbg_draw_crash_status(), dbg_draw_freeze_banner()
 *  호출하는 함수 : dbg_rgb_to_px(), dbg_gop_pixel()
 */
static void dbg_gop_text(UEFIBOOTINFO* uefi, int x, int y, DWORD fg, DWORD bg, const char* str)
{
    if (!uefi || !uefi->qwFramebufferBase || !str)
        return;
    int i, row, col;
    if (uefi->dwBitsPerPixel == 32)
    {
        DWORD fgPx = dbg_rgb_to_px(uefi, fg);
        DWORD bgPx = dbg_rgb_to_px(uefi, bg);
        QWORD stride = uefi->dwPixelsPerScanLine;
        int maxW = (int)uefi->dwHorizontalResolution;
        int maxH = (int)uefi->dwVerticalResolution;
        volatile DWORD* fb = (volatile DWORD*)uefi->qwFramebufferBase;
        for (i = 0; str[i] != '\0'; i++)
        {
            int gx = x + i * FONT_ENGLISHWIDTH;
            if (gx + FONT_ENGLISHWIDTH > maxW) break;
            if (gx < 0) continue;
            BYTE ch = (BYTE)str[i];
            int glyphOff = (int)ch * FONT_ENGLISHHEIGHT;
            for (row = 0; row < FONT_ENGLISHHEIGHT; row++)
            {
                int py = y + row;
                if (py < 0 || py >= maxH) continue;
                BYTE bits = g_vucEnglishFont[glyphOff + row];
                volatile DWORD* dst = fb + (QWORD)py * stride + (QWORD)gx;
                for (col = 0; col < FONT_ENGLISHWIDTH; col++)
                    // [비트] 글꼴 한 줄은 8비트이고 가장 높은 비트가 맨 왼쪽 점이다
                    dst[col] = (bits & (0x80 >> col)) ? fgPx : bgPx;
            }
        }
        return;
    }

    for (i = 0; str[i] != '\0'; i++)
    {
        BYTE ch = (BYTE)str[i];
        int glyphOff = (int)ch * FONT_ENGLISHHEIGHT;
        for (row = 0; row < FONT_ENGLISHHEIGHT; row++)
        {
            BYTE bits = g_vucEnglishFont[glyphOff + row];
            for (col = 0; col < FONT_ENGLISHWIDTH; col++)
            {
                // [비트] 켜진 비트는 글자 색, 꺼진 비트는 바탕 색
                DWORD color = (bits & (0x80 >> col)) ? fg : bg;
                dbg_gop_pixel(uefi, x + i * FONT_ENGLISHWIDTH + col, y + row, color);
            }
        }
    }
}

/**
 *  예외 내용을 빨간 상자로 화면에 그리기
 *
 *  기능   : 창 관리자가 멈춰도 보이게 화면 메모리에 직접 쓴다. 맨 아래에 저장 상태를 적을 줄을 남긴다
 *  입력   : lines (const char*const*) - 그릴 글들
 *           count (int) - 줄 수
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_ReportNested() → DebugLog_DrawCrashLines()
 *  호출하는 곳 : CrashDump_ReportNested(), CrashDump_Report()
 *  호출하는 함수 : GetUEFIBootInfo(), dbg_gop_rect(), sprintf(), strlen(), dbg_gop_text()
 */
void DebugLog_DrawCrashLines(const char* const* lines, int count)
{
    UEFIBOOTINFO* uefi = GetUEFIBootInfo();
    // [비트] 화면 정보가 올바른지 표시한 비트를 본다
    if (!uefi || !(uefi->dwFlags & UEFI_BOOTFLAG_GOP_VALID) || !uefi->qwFramebufferBase || count <= 0)
        return;

    const DWORD bg = 0x00660000, border = 0x00FF4444, white = 0x00FFFFFF, yellow = 0x00FFE066;
    const int rowH = FONT_ENGLISHHEIGHT + 2;
    int bx1 = 16, by1 = 16, bx2 = 16 + 24 + 104 * FONT_ENGLISHWIDTH, by2 = by1 + 20 + (count + 1) * rowH;
    int maxCols, i;
    if ((DWORD)bx2 >= uefi->dwHorizontalResolution) bx2 = (int)uefi->dwHorizontalResolution - 4;
    if ((DWORD)by2 >= uefi->dwVerticalResolution) by2 = (int)uefi->dwVerticalResolution - 4;

    dbg_gop_rect(uefi, bx1, by1, bx2, by2, border);
    dbg_gop_rect(uefi, bx1 + 2, by1 + 2, bx2 - 2, by2 - 2, bg);
    maxCols = (bx2 - bx1 - 24) / FONT_ENGLISHWIDTH;
    for (i = 0; i <= count; i++)
    {
        char row[128];
        int y = by1 + 10 + i * rowH, len;
        if (y + rowH > by2)
            break;
        if (i < count)
            sprintf(row, "%.112s", lines[i]);
        else
        {
            sprintf(row, "Saving to %c:/%s ...", g_dbgDrive, DEBUGLOG_FILENAME);
            g_dbgCrashStatusY = y;
        }
        len = (int)strlen(row);
        if (len > maxCols)
            row[maxCols > 0 ? maxCols : 0] = '\0';
        dbg_gop_text(uefi, bx1 + 12, y, (i < 2 || i == count) ? yellow : white, bg, row);
    }
    g_dbgCrashBottom = by2;
}

/**
 *  예외 상자의 맨 아래에 저장 결과 쓰기
 *
 *  입력   : saved (BOOL) - TRUE면 저장됨
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → dbg_draw_crash_status()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → DebugLog_Flush() → dbg_draw_crash_status()
 *  호출하는 곳 : DebugLog_Flush(), DebugLog_EmergencyFlushFromException()
 *  호출하는 함수 : GetUEFIBootInfo(), sprintf(), dbg_gop_text()
 */
static void dbg_draw_crash_status(BOOL saved)
{
    UEFIBOOTINFO* uefi = GetUEFIBootInfo();
    char row[112];
    // [비트] 화면 정보가 올바른지 확인한다
    if (!g_dbgCrashStatusY || !uefi || !(uefi->dwFlags & UEFI_BOOTFLAG_GOP_VALID))
        return;
    if (saved)
        sprintf(row, "LOG SAVED. Copy %s on a PC before you start JG OS again.", DEBUGLOG_FILENAME);
    else
        sprintf(row, "LOG NOT SAVED (drive missing or busy). Take a photo of this screen.");
    dbg_gop_text(uefi, 28, g_dbgCrashStatusY, saved ? 0x0080FF80 : 0x00FFE066, 0x00660000, row);
}

/**
 *  예외 기록 중인지 표시
 *
 *  기능   : 기록 중이면 로그 잠금을 오래 기다리지 않는다
 *  입력   : on (BOOL) - TRUE면 시작, FALSE면 끝
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_Enter() → DebugLog_SetCrashMode()
 *  호출하는 곳 : CrashDump_Enter(), CrashDump_Leave()
 */
void DebugLog_SetCrashMode(BOOL on)
{
    __atomic_add_fetch(&g_dbgCrashMode, on ? 1 : -1, __ATOMIC_ACQ_REL);
}

/**
 *  A halted core stops taking timer IRQs; without this the watchdog reports it as a hang
 *
 *  기능   : every 10 seconds and the real crash record scrolls out of the 64KB log.
 *  입력   : core (WORD) - 멈춘 코어 번호
 *           taskId (QWORD) - 태스크 ID
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_Report() → DebugLog_MarkCoreCrashed()
 *  호출하는 곳 : CrashDump_Report()
 */
void DebugLog_MarkCoreCrashed(WORD core, QWORD taskId)
{
    int n = __atomic_load_n(&g_dbgCrashedTasks, __ATOMIC_ACQUIRE);  // CrashDump_Report() lets one core in at a time
    if (n < (int)(sizeof(g_dbgCrashedTask) / sizeof(g_dbgCrashedTask[0])))
    {
        g_dbgCrashedTask[n] = taskId;
        __atomic_store_n(&g_dbgCrashedTasks, n + 1, __ATOMIC_RELEASE);
    }
    if (core < MAXPROCESSORCOUNT)
        g_coreSnap[core].active = FALSE;
}

/**
 *  커널 예외로 멈춘 태스크가 있는가
 *
 *  입력   : 없음
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → DebugLog_IsKernelCrashed()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → DebugLog_Flush() → DebugLog_IsKernelCrashed()
 *  호출하는 곳 : dbg_flush_internal(), DebugLog_Flush(), DebugLog_EmergencyFlushFromException(), usb_transferSectors()
 */
BOOL DebugLog_IsKernelCrashed(void)
{
    return (__atomic_load_n(&g_dbgCrashedTasks, __ATOMIC_ACQUIRE) > 0) ? TRUE : FALSE;
}

/**
 *  이 태스크가 커널 예외로 멈췄는가
 *
 *  입력   : taskId (QWORD) - 태스크 ID
 *  반환   : BOOL - 멈췄으면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → VFS_IsLockedByCrash() → DebugLog_IsCrashedTask()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → DebugLog_Flush() → VFS_IsLockedByCrash() → DebugLog_IsCrashedTask()
 *  호출하는 곳 : VFS_IsLockedByCrash()
 */
BOOL DebugLog_IsCrashedTask(QWORD taskId)
{
    int n = __atomic_load_n(&g_dbgCrashedTasks, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++)
        if (g_dbgCrashedTask[i] == taskId)
            return TRUE;
    return FALSE;
}

// =============================================================================
// Embedded Symbol Table Lookup (Kernel .text + loaded Win32 PE/DLL images)
// =============================================================================
// Index of the kernel symbol containing addr, or -1
/**
 *  주소가 속한 커널 함수를 이름 표에서 찾기
 *
 *  기능   : 이름 표가 주소 순서로 정렬되어 있어 반씩 줄여 가며(이진 검색) 찾는다
 *  입력   : addr (QWORD) - 주소
 *  반환   : int - 표의 번호, 커널 코드가 아니면 -1
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_CanRecoverCrash() → DebugLog_KernelFunctionStart() → dbg_kernel_symbol_index()
 *           또는 부트로더 → START → MainForApplicationProcessor() → IdleTask() → LockForSpinLock() → DebugLog_ReportDeadlock() → DebugLog_ResolveSymbol() → dbg_kernel_symbol_index()
 *  호출하는 곳 : DebugLog_KernelFunctionStart(), DebugLog_ResolveSymbol()
 */
static int dbg_kernel_symbol_index(QWORD addr)
{
    DWORD count = g_dwKernelSymbolCount;
    if (count == 0 || addr < 0x200000ULL || addr >= 0x10000000ULL)
        return -1;
    DWORD target = (DWORD)addr;
    DWORD lo = 0, hi = count;
    while (lo < hi)
    {
        DWORD mid = lo + (hi - lo) / 2;
        if (g_vstKernelSymbols[mid].dwAddr <= target)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo == 0 || target - g_vstKernelSymbols[lo - 1].dwAddr >= 0x20000U)
        return -1;
    // Past the last symbol there is only rodata/data
    if (lo == count && target - g_vstKernelSymbols[lo - 1].dwAddr >= 0x1000U)
        return -1;
    return (int)(lo - 1);
}

/**
 *  주소가 속한 커널 함수의 시작
 *
 *  입력   : addr (QWORD) - 주소
 *  반환   : QWORD - 함수의 시작 주소, 커널 코드가 아니면 0
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_CanRecoverCrash() → DebugLog_KernelFunctionStart()
 *  호출하는 곳 : cd_is_code(), cd_backtrace(), CrashDump_SureCaller(), crash_is_crt_wrapper(), Win32_CanRecoverCrash()
 *  호출하는 함수 : dbg_kernel_symbol_index()
 */
QWORD DebugLog_KernelFunctionStart(QWORD addr)
{
    int idx = dbg_kernel_symbol_index(addr);
    return idx >= 0 ? g_vstKernelSymbols[idx].dwAddr : 0;
}

/**
 *  주소를 "이름+위치"로 바꾸기
 *
 *  기능   : Windows 앱과 DLL → 드라이버 → 커널 순서로 찾고, 모르면 주소를 그대로 적는다
 *  입력   : addr (QWORD) - 주소
 *           outCap (int) - out의 크기 (8 이상)
 *  출력   : out (char*) - 이름
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_CanRecoverCrash() → crash_is_crt_wrapper() → DebugLog_ResolveSymbol()
 *           또는 부트로더 → START → MainForApplicationProcessor() → IdleTask() → LockForSpinLock() → DebugLog_ReportDeadlock() → DebugLog_ResolveSymbol()
 *  호출하는 곳 : dbg_draw_freeze_banner(), DebugLog_TriggerFreezeDump(), DebugLog_ReportDeadlock(), cd_backtrace(), crash_is_crt_wrapper(), Win32_CrashExitThunk()
 *  호출하는 함수 : Win32_ResolveAddress(), DriverKernel_ResolveAddress(), dbg_kernel_symbol_index(), sprintf(), strlen(), memcpy()
 */
void DebugLog_ResolveSymbol(QWORD addr, char* out, int outCap)
{
    if (!out || outCap < 8)
        return;

    // 1. Check loaded Win32 PE/DLL address ranges first
    if (Win32_ResolveAddress(addr, out, outCap))
        return;
    if (DriverKernel_ResolveAddress(addr, out, outCap))
        return;

    // 2. Embedded kernel .text symbol table
    int idx = dbg_kernel_symbol_index(addr);
    if (idx >= 0)
    {
        char tmp[96];
        sprintf(tmp, "%s+0x%X", &g_vcKernelSymbolNames[g_vstKernelSymbols[idx].dwNameOffset],
                (DWORD)addr - g_vstKernelSymbols[idx].dwAddr);
        int len = (int)strlen(tmp);
        if (len >= outCap) len = outCap - 1;
        memcpy(out, tmp, len);
        out[len] = '\0';
        return;
    }

    sprintf(out, "0x%Q", addr);
}

// =============================================================================
// Freeze / Watchdog / Deadlock Overlay Banner (amber/orange, zero locks/malloc)
// =============================================================================
/**
 *  멈춤, 교착 상태를 알리는 주황색 상자를 화면에 그리기
 *
 *  기능   : 잠금과 메모리 할당 없이 그려서 어떤 상황에서도 보인다. 코어마다 마지막으로 실행하던 함수도 보여 준다
 *  입력   : title (const char*) - 제목
 *           detail1 (const char*) - 첫 번째 설명. NULL이면 뺀다
 *           detail2 (const char*) - 두 번째 설명. NULL이면 뺀다
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → DebugLog_OnTimerTick() → DebugLog_TriggerFreezeDump() → dbg_draw_freeze_banner()
 *           또는 부트로더 → START → MainForApplicationProcessor() → IdleTask() → LockForSpinLock() → DebugLog_ReportDeadlock() → dbg_draw_freeze_banner()
 *  호출하는 곳 : DebugLog_TriggerFreezeDump(), DebugLog_ReportDeadlock()
 *  호출하는 함수 : GetUEFIBootInfo(), dbg_gop_rect(), GetTickCount(), sprintf(), dbg_gop_text(), DebugLog_ResolveSymbol(), Win32_FormatActiveApps(), DebugLog_GetStage(), xhci_read_diagnostics(), GetDynamicMemoryInformation()
 */
static void dbg_draw_freeze_banner(const char* title, const char* detail1, const char* detail2)
{
    UEFIBOOTINFO* uefi = GetUEFIBootInfo();
    // [비트] 화면 정보가 올바른지 확인한다
    if (!uefi || !(uefi->dwFlags & UEFI_BOOTFLAG_GOP_VALID) || !uefi->qwFramebufferBase)
        return;

    // Keep the crash panel visible: draw below it if one is on screen
    int bx1 = 16, by1 = 16 + g_dbgCrashBottom, bx2 = 880, by2 = by1 + 242;
    if ((DWORD)bx2 >= uefi->dwHorizontalResolution) bx2 = (int)uefi->dwHorizontalResolution - 4;
    if ((DWORD)by2 >= uefi->dwVerticalResolution) by2 = (int)uefi->dwVerticalResolution - 4;

    DWORD bg     = 0x004A2400; // dark amber
    DWORD border = 0x00FFAA22; // bright orange
    DWORD white  = 0x00FFFFFF;
    DWORD yellow = 0x00FFE478;
    DWORD cyan   = 0x0099EEFF;

    dbg_gop_rect(uefi, bx1, by1, bx2, by2, bg);
    dbg_gop_rect(uefi, bx1, by1, bx2, by1 + 2, border);
    dbg_gop_rect(uefi, bx1, by2 - 2, bx2, by2, border);
    dbg_gop_rect(uefi, bx1, by1, bx1 + 2, by2, border);
    dbg_gop_rect(uefi, bx2 - 2, by1, bx2, by2, border);

    char line[144];
    QWORD now = GetTickCount();
    QWORD wmAge = g_wmStarted ? (now - g_wmHeartbeatTick) : 0;

    sprintf(line, "=== JG OS FREEZE / WATCHDOG SNAPSHOT: %.56s ===", title ? title : "DUMP");
    dbg_gop_text(uefi, bx1 + 12, by1 + 10, yellow, bg, line);

    int y = by1 + 32;
    if (detail1 && detail1[0])
    {
        sprintf(line, "%.102s", detail1);
        dbg_gop_text(uefi, bx1 + 12, y, white, bg, line);
        y += 20;
    }
    if (detail2 && detail2[0])
    {
        sprintf(line, "%.102s", detail2);
        dbg_gop_text(uefi, bx1 + 12, y, cyan, bg, line);
        y += 20;
    }

    // Show up to 4 active CPU cores with their exact latest RIP + resolved function name
    int shown = 0;
    int c;
    for (c = 0; c < MAXPROCESSORCOUNT && shown < 4; c++)
    {
        if (!g_coreSnap[c].active)
            continue;
        char sym[64];
        QWORD rip = g_coreSnap[c].lastRIP;
        QWORD tid = g_coreSnap[c].lastTaskID;
        QWORD age = (now >= g_coreSnap[c].lastTick) ? (now - g_coreSnap[c].lastTick) : 0;
        DebugLog_ResolveSymbol(rip, sym, sizeof(sym));
        sprintf(line, "C%d: RIP=0x%08Q (%.40s) Task=0x%Q age=%lums",
                c, rip, sym, tid, age);
        dbg_gop_text(uefi, bx1 + 12, y, white, bg, line);
        y += 18;
        shown++;
    }

    char apps[96];
    Win32_FormatActiveApps(apps, sizeof(apps));
    sprintf(line, "Win32: %.94s", apps);
    dbg_gop_text(uefi, bx1 + 12, y + 2, cyan, bg, line);
    y += 20;

    char stage[96], path[256];
    DebugLog_GetStage(stage, sizeof(stage), path, sizeof(path));
    sprintf(line, "Stage: %.36s  Path: %.52s", stage, path);
    dbg_gop_text(uefi, bx1 + 12, y + 2, yellow, bg, line);
    y += 20;

    DWORD usb[12];
    xhci_read_diagnostics(usb);
    QWORD dynStart = 0, dynTotal = 0, dynMeta = 0, dynUsed = 0;
    GetDynamicMemoryInformation(&dynStart, &dynTotal, &dynMeta, &dynUsed);
    sprintf(line, "Tick:%lu  WM_Age:%lums  Heap:%lu/%luKB  USB_Err:%u  Log:%c:/%s",
            now, wmAge, dynUsed / 1024, dynTotal / 1024, usb[8], g_dbgDrive, DEBUGLOG_FILENAME);
    dbg_gop_text(uefi, bx1 + 12, y + 4, white, bg, line);
}

/**
 *  창 관리자가 살아 있다고 알리기
 *
 *  기능   : 5초 넘게 부르지 않으면 멈춘 것으로 보고 기록한다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → DebugLog_HeartbeatWM()
 *  호출하는 곳 : StartWindowManager()
 *  호출하는 함수 : GetTickCount()
 */
void DebugLog_HeartbeatWM(void)
{
    g_wmHeartbeatTick = GetTickCount();
    g_wmStarted = TRUE;
}

/**
 *  지금 상태를 기록하기
 *
 *  기능   : 코어마다 실행하던 주소와 태스크, 메모리 사용량, 실행 중인 앱을 남기고 주황색 상자를 화면에 그린다
 *  입력   : reason (const char*) - 기록하는 이유 (예: "F12_USB_DUMP"). F12는 1초에 한 번까지만
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → DebugLog_OnTimerTick() → DebugLog_TriggerFreezeDump()
 *           또는 부트로더 → START → Main() → ChangeKeyboardLED() → WaitForACKAndPutOtherScanCode() → ConvertScanCodeAndPutQueue() → DebugLog_TriggerFreezeDump()
 *  호출하는 곳 : DebugLog_OnTimerTick(), ConvertScanCodeAndPutQueue(), keyboard_keyPressedEvent()
 *  호출하는 함수 : GetTickCount(), DebugLog_GetStage(), Win32_FormatActiveApps(), GetDynamicMemoryInformation(), xhci_read_diagnostics(), DebugLog_Write(), DebugLog_ResolveSymbol(), GetHardwareAPICIDOfCore(), dbg_draw_freeze_banner()
 */
void DebugLog_TriggerFreezeDump(const char* reason)
{
    QWORD now = GetTickCount();
    // Debounce manual F12 dumps (1s) and prevent concurrent re-entry
    if (reason && reason[0] == 'F' && reason[1] == '1' && reason[2] == '2')
    {
        if (g_f12LastDumpTick != 0 && (now - g_f12LastDumpTick) < 1000ULL)
            return;
        g_f12LastDumpTick = now;
    }

    if (__atomic_exchange_n(&g_dbgDumpInProgress, 1, __ATOMIC_ACQUIRE) != 0)
        return;

    QWORD wmAge = g_wmStarted ? (now - g_wmHeartbeatTick) : 0;
    char stage[96], path[256], apps[160];
    DebugLog_GetStage(stage, sizeof(stage), path, sizeof(path));
    Win32_FormatActiveApps(apps, sizeof(apps));

    QWORD dynStart = 0, dynTotal = 0, dynMeta = 0, dynUsed = 0;
    GetDynamicMemoryInformation(&dynStart, &dynTotal, &dynMeta, &dynUsed);
    DWORD usb[12];
    xhci_read_diagnostics(usb);

    DebugLog_Write("FREEZE", "=== %s tick=%lu wmAge=%lums heap=%lu/%luKB usbErr=%u syms=%u ===",
                   reason ? reason : "DUMP", now, wmAge,
                   dynUsed / 1024, dynTotal / 1024, usb[8], g_dwKernelSymbolCount);
    DebugLog_Write("FREEZE", "LastStage='%s' LastPath='%s' Win32='%s'", stage, path, apps);

    int c, logged = 0;
    for (c = 0; c < MAXPROCESSORCOUNT && logged < 16; c++)
    {
        if (!g_coreSnap[c].active)
            continue;
        char sym[80];
        QWORD rip = g_coreSnap[c].lastRIP;
        QWORD rsp = g_coreSnap[c].lastRSP;
        QWORD tid = g_coreSnap[c].lastTaskID;
        QWORD age = (now >= g_coreSnap[c].lastTick) ? (now - g_coreSnap[c].lastTick) : 0;
        DebugLog_ResolveSymbol(rip, sym, sizeof(sym));
        DebugLog_Write("FREEZE", "Core%d(hw%u) RIP=0x%016Q(%s) RSP=0x%016Q Task=0x%Q age=%lums",
                       c, GetHardwareAPICIDOfCore((WORD)c), rip, sym, rsp, tid, age);
        logged++;
    }

    dbg_draw_freeze_banner(reason ? reason : "DUMP", NULL, NULL);

    g_dbgUrgentFlushTick = now;
    __atomic_store_n(&g_dbgIsrFallbackTried, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_dbgUrgentFlush, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&g_dbgDumpInProgress, 0, __ATOMIC_RELEASE);
}

/**
 *  오래 풀리지 않는 잠금 기록하기
 *
 *  입력   : kind (const char*) - 잠금의 종류 ("MUTEX_STALL", "SPINLOCK_DEADLOCK")
 *           lockAddr (QWORD) - 잠금의 주소
 *           waiterRIP (QWORD) - 기다리는 코드의 주소
 *           ownerRIP (QWORD) - 잠근 코드의 주소
 *           waiterCore (WORD) - 기다리는 코어
 *           ownerCore (WORD) - 잠근 코어
 *           waiterTask (QWORD) - 기다리는 태스크
 *           ownerTask (QWORD) - 잠근 태스크
 *           waitMs (QWORD) - 기다린 시간 (ms)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → IdleTask() → LockForSpinLock() → DebugLog_ReportDeadlock()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → GetRunningTask() → LockForSpinLock() → DebugLog_ReportDeadlock()
 *  호출하는 곳 : Lock(), LockForSpinLock()
 *  호출하는 함수 : DebugLog_ResolveSymbol(), sprintf(), DebugLog_Write(), dbg_draw_freeze_banner(), GetTickCount()
 */
void DebugLog_ReportDeadlock(const char* kind, QWORD lockAddr,
                             QWORD waiterRIP, QWORD ownerRIP,
                             WORD waiterCore, WORD ownerCore,
                             QWORD waiterTask, QWORD ownerTask,
                             QWORD waitMs)
{
    char wSym[64], oSym[64];
    DebugLog_ResolveSymbol(waiterRIP, wSym, sizeof(wSym));
    if (ownerRIP)
        DebugLog_ResolveSymbol(ownerRIP, oSym, sizeof(oSym));
    else
        sprintf(oSym, "unknown");

    DebugLog_Write("DEADLOCK", "%s lock=0x%Q wait=%lums waiter=0x%Q(%s) wCore=%u wTask=0x%Q owner=0x%Q(%s) oCore=%u oTask=0x%Q",
                   kind ? kind : "LOCK", lockAddr, waitMs,
                   waiterRIP, wSym, (DWORD)waiterCore, waiterTask,
                   ownerRIP, oSym, (DWORD)ownerCore, ownerTask);

    char d1[128], d2[128];
    sprintf(d1, "Waiter: 0x%Q (%.36s) C%u T=0x%Q (%lums)",
            waiterRIP, wSym, (DWORD)waiterCore, waiterTask, waitMs);
    sprintf(d2, "Owner:  0x%Q (%.36s) C%u T=0x%Q lock=0x%Q",
            ownerRIP, oSym, (DWORD)ownerCore, ownerTask, lockAddr);
    dbg_draw_freeze_banner(kind ? kind : "DEADLOCK", d1, d2);

    g_dbgUrgentFlushTick = GetTickCount();
    __atomic_store_n(&g_dbgIsrFallbackTried, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_dbgUrgentFlush, 1, __ATOMIC_RELEASE);
}

/**
 *  타이머 인터럽트마다 코어의 상태 남기고 멈춤 감시
 *
 *  기능   : 0.25초에 한 번 한 코어만 검사한다. 창 관리자가 5초 동안 신호를 보내지 않거나, 다른 코어의 타이머가 5초 동안
 *           오지 않으면 기록한다 (10초에 한 번까지)
 *  입력   : apicId (WORD) - 코어 번호
 *           rip (QWORD) - 인터럽트가 걸린 주소
 *           rsp (QWORD) - 그때의 스택
 *           rflags (QWORD) - 그때의 플래그
 *           taskId (QWORD) - 태스크 ID
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → DebugLog_OnTimerTick()
 *  호출하는 곳 : TimerHandler()
 *  호출하는 함수 : GetTickCount(), DebugLog_TriggerFreezeDump(), DebugLog_EmergencyFlushFromException()
 */
void DebugLog_OnTimerTick(WORD apicId, QWORD rip, QWORD rsp, QWORD rflags, QWORD taskId)
{
    QWORD now = GetTickCount();
    if (apicId < MAXPROCESSORCOUNT)
    {
        g_coreSnap[apicId].lastTick   = now;
        g_coreSnap[apicId].lastRIP    = rip;
        g_coreSnap[apicId].lastRSP    = rsp;
        g_coreSnap[apicId].lastRFLAGS = rflags;
        g_coreSnap[apicId].lastTaskID = taskId;
        g_coreSnap[apicId].active     = TRUE;
    }

    // Watchdog runs at most once every 250ms across all cores
    QWORD lastChk = g_wdLastCheckTick;
    if (now < lastChk + 250ULL)
        return;
    if (!__sync_bool_compare_and_swap(&g_wdLastCheckTick, lastChk, now))
        return;

    // 1. Check WindowManager stall (>= 5s without heartbeat)
    if (g_wmStarted && (now - g_wmHeartbeatTick) >= 5000ULL)
    {
        if (g_wdLastDumpTick == 0 || (now - g_wdLastDumpTick) >= 10000ULL)
        {
            g_wdLastDumpTick = now;
            DebugLog_TriggerFreezeDump("WATCHDOG_WM_HANG_5S");
        }
    }
    else
    {
        // 2. Cross-core hard-hang check: another active core stopped taking timer IRQs (>= 5s)
        int c;
        for (c = 0; c < MAXPROCESSORCOUNT; c++)
        {
            if (c == (int)apicId || !g_coreSnap[c].active)
                continue;
            if (now > g_coreSnap[c].lastTick && (now - g_coreSnap[c].lastTick) >= 5000ULL)
            {
                if (g_wdLastDumpTick == 0 || (now - g_wdLastDumpTick) >= 10000ULL)
                {
                    g_wdLastDumpTick = now;
                    DebugLog_TriggerFreezeDump("WATCHDOG_CORE_HARD_HANG_5S");
                }
                break;
            }
        }
    }

    // 3. Fallback flush from ISR ONLY if scheduler itself is hung > 1.5s after an urgent dump
    if (__atomic_load_n(&g_dbgUrgentFlush, __ATOMIC_ACQUIRE) &&
        !__atomic_load_n(&g_dbgIsrFallbackTried, __ATOMIC_ACQUIRE) &&
        now >= g_dbgUrgentFlushTick + 1500ULL)
    {
        __atomic_store_n(&g_dbgIsrFallbackTried, 1, __ATOMIC_RELEASE);
        DebugLog_EmergencyFlushFromException();
        __atomic_store_n(&g_dbgUrgentFlush, 0, __ATOMIC_RELEASE);
    }
}

/**
 *  로그를 저장하는 태스크
 *
 *  기능   : 0.25초마다 저장할 것이 있는지 보고, 아직 파일이 없으면 1초마다 다시 만들어 본다. 끝나지 않는다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) DebugLog_FlushTask()
 *  호출하는 곳 : BootDevices()(주소를 넘김)
 *  호출하는 함수 : DebugLog_Init(), DebugLog_HasPending(), DebugLog_Flush(), Sleep()
 */
void DebugLog_FlushTask(void)
{
    DWORD retryTicks = 0;
    while (1)
    {
        if (!g_dbgReady)
        {
            // [비트] 4번에 한 번(1초마다)만 시도한다
            if ((retryTicks & 3U) == 0U)
                DebugLog_Init();
            retryTicks++;
        }
        if (__atomic_load_n(&g_dbgUrgentFlush, __ATOMIC_ACQUIRE) || DebugLog_HasPending())
        {
            __atomic_store_n(&g_dbgUrgentFlush, 0, __ATOMIC_RELEASE);
            DebugLog_Flush();
        }
        Sleep(250);
    }
}

/**
 *  최근 로그를 복사하기
 *
 *  입력   : cap (DWORD) - outBuf의 크기
 *  출력   : outBuf (char*) - 로그의 마지막 부분 (문자열)
 *  반환   : DWORD - 복사한 바이트 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ReadDebugLog() → DebugLog_CopyTail()
 *  호출하는 곳 : w32_JG_ReadDebugLog()
 *  호출하는 함수 : dbg_lock_acquire(), dbg_ensure_buf_locked(), dbg_lock_release(), memcpy()
 */
DWORD DebugLog_CopyTail(char* outBuf, DWORD cap)
{
    if (!outBuf || cap == 0) return 0;
    BOOL bInt = dbg_lock_acquire();
    dbg_ensure_buf_locked();
    DWORD wpos = g_dbgWritePos;
    DWORD wrapped = g_dbgWrapCount;
    DWORD avail = wrapped ? DEBUGLOG_SIZE : wpos;
    DWORD take = (avail < (cap - 1)) ? avail : (cap - 1);
    if (take == 0)
    {
        outBuf[0] = '\0';
        dbg_lock_release(bInt);
        return 0;
    }
    DWORD start = (wpos + DEBUGLOG_SIZE - take) % DEBUGLOG_SIZE;
    DWORD first = DEBUGLOG_SIZE - start;
    if (first >= take)
    {
        memcpy(outBuf, g_dbgBuf + start, (int)take);
    }
    else
    {
        memcpy(outBuf, g_dbgBuf + start, (int)first);
        memcpy(outBuf + first, g_dbgBuf, (int)(take - first));
    }
    outBuf[take] = '\0';
    dbg_lock_release(bInt);
    return take;
}
