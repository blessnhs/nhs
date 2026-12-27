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

static void dbg_ensure_buf_locked(void)
{
    if (!g_dbgBufInitialized)
    {
        MemSet(g_dbgBuf, ' ', sizeof(g_dbgBuf));
        MemSet(g_dbgDirty, 0, sizeof(g_dbgDirty));
        g_dbgBuf[DEBUGLOG_SIZE - 2] = '\r';
        g_dbgBuf[DEBUGLOG_SIZE - 1] = '\n';
        g_dbgWritePos = 0;
        g_dbgWrapCount = 0;
        g_dbgSeq = 0;
        g_dbgDirtyCount = 0;
        g_dbgBufInitialized = TRUE;
    }
}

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

static void dbg_lock_release(BOOL bInt)
{
    __atomic_store_n(&g_dbgLock, 0, __ATOMIC_RELEASE);
    SetInterruptFlag(bInt);
}

static WORD dbg_safe_apic_id(void)
{
    return GetAPICID();
}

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
            MemSet(g_dbgBuf + g_dbgWritePos, ' ', (int)rem);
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

    MemCpy(g_dbgBuf + g_dbgWritePos, text, len);
    dbg_mark_dirty_range(g_dbgWritePos, (DWORD)len);
    g_dbgWritePos += (DWORD)len;

    // Write a clear end marker immediately after the latest line so wraparound is unambiguous
    char marker[96];
    int mlen = SPrintf(marker, "=== END_OF_LOG seq=%u wrap=%u tick=%lu ===\r\n",
                       g_dbgSeq, g_dbgWrapCount, GetTickCount());
    if (g_dbgWritePos + (DWORD)mlen < DEBUGLOG_SIZE)
    {
        MemCpy(g_dbgBuf + g_dbgWritePos, marker, mlen);
        // Clear next 64 bytes to spaces so previous wrap content doesn't glue onto marker
        DWORD clearPos = g_dbgWritePos + (DWORD)mlen;
        DWORD clearLen = (clearPos + 64 <= DEBUGLOG_SIZE) ? 64 : (DEBUGLOG_SIZE - clearPos);
        if (clearLen > 0)
            MemSet(g_dbgBuf + clearPos, ' ', (int)clearLen);
        dbg_mark_dirty_range(g_dbgWritePos, (DWORD)mlen + clearLen);
    }
}

void DebugLog_SetStage(const char* stage, const char* path)
{
    BOOL bInt = dbg_lock_acquire();
    if (stage)
    {
        int len = (int)strlen(stage);
        if (len >= (int)sizeof(g_dbgLastStage)) len = (int)sizeof(g_dbgLastStage) - 1;
        MemCpy(g_dbgLastStage, stage, len);
        g_dbgLastStage[len] = '\0';
    }
    if (path)
    {
        int len = (int)strlen(path);
        if (len >= (int)sizeof(g_dbgLastPath)) len = (int)sizeof(g_dbgLastPath) - 1;
        MemCpy(g_dbgLastPath, path, len);
        g_dbgLastPath[len] = '\0';
    }
    dbg_lock_release(bInt);
}

void DebugLog_GetStage(char* outStage, int stageMax, char* outPath, int pathMax)
{
    BOOL bInt = dbg_lock_acquire();
    if (outStage && stageMax > 0)
    {
        int len = (int)strlen(g_dbgLastStage);
        if (len >= stageMax) len = stageMax - 1;
        MemCpy(outStage, g_dbgLastStage, len);
        outStage[len] = '\0';
    }
    if (outPath && pathMax > 0)
    {
        int len = (int)strlen(g_dbgLastPath);
        if (len >= pathMax) len = pathMax - 1;
        MemCpy(outPath, g_dbgLastPath, len);
        outPath[len] = '\0';
    }
    dbg_lock_release(bInt);
}

void DebugLog_Write(const char* tag, const char* fmt, ...)
{
    char body[384];
    va_list ap;
    va_start(ap, fmt);
    VSPrintf(body, fmt, ap);
    va_end(ap);

    char line[480];
    QWORD tick = GetTickCount();
    WORD core = dbg_safe_apic_id();

    BOOL bInt = dbg_lock_acquire();
    dbg_ensure_buf_locked();
    DWORD seq = ++g_dbgSeq;
    int len = SPrintf(line, "[#%05u T:%08lu C%u] [%s] %s\r\n",
                      seq, tick, (DWORD)core, tag ? tag : "LOG", body);
    dbg_append_locked(line, len);
    for (int si = 0; si < len; si++)
    {
        for (int spin = 0; spin < 2000 && (InPortByte(0x3FD) & 0x20) == 0; spin++) ;
        OutPortByte(0x3F8, (BYTE)line[si]);
    }
    dbg_lock_release(bInt);
}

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
        if (vols[i].fsType != VFS_FS_FAT32 && vols[i].fsType != VFS_FS_FAT16)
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
    SPrintf(logPath, "%c:/%s", drive, DEBUGLOG_FILENAME);

    // Pre-allocate fixed 64KB text file on FAT32 ONCE so subsequent flushes only
    // overwrite dirty 512-byte sectors directly (fast, zero FAT/dir churn, crash-safe).
    BYTE* initBuf = (BYTE*)AllocateMemory(DEBUGLOG_SIZE);
    if (!initBuf)
        return;
    MemSet(initBuf, ' ', DEBUGLOG_SIZE);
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
    MemCpy(g_dbgSectorLBA, lbas, secCount * (int)sizeof(QWORD));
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
                       GetInstalledRAMSize(), dynTotal >> 20, highTotal >> 20);
    }
    {
        char apicBuf[96];
        int apPos = 0, apCnt = GetOnlineProcessorCount(), ai;
        apicBuf[0] = '\0';
        for (ai = 0; ai < apCnt && ai < 12 && apPos < 80; ai++)
        {
            WORD cid = GetOnlineAPICIDByIndex(ai);
            DWORD hwid = GetHardwareAPICIDOfCore(cid);
            apPos += SPrintf(apicBuf + apPos, "%s%u(hw%u)", ai ? "," : "", (DWORD)cid, hwid);
        }
        if (apCnt > 12 && apPos < 90)
            apPos += SPrintf(apicBuf + apPos, ",...");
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

BOOL DebugLog_HasPending(void)
{
    return (g_dbgReady && g_dbgDirtyCount > 0) ? TRUE : FALSE;
}

char DebugLog_GetDriveLetter(void)
{
    return g_dbgDrive;
}

// The caller owns g_dbgFlushing. emergencyMode: the VFS mutex is not taken.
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
        MemCpy(tmp, g_dbgBuf + s * DEBUGLOG_SECTOR_SIZE, batch * DEBUGLOG_SECTOR_SIZE);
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

// The disk is free when nobody holds the VFS mutex, or when its owner died. Another owner is
// alive and may be in the middle of a disk command, so give it time to finish.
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
static void dbg_gop_pixel(UEFIBOOTINFO* uefi, int x, int y, DWORD rgb)
{
    if (!uefi || x < 0 || y < 0 ||
        (DWORD)x >= uefi->dwHorizontalResolution ||
        (DWORD)y >= uefi->dwVerticalResolution)
        return;

    DWORD px = rgb;
    if (uefi->dwPixelFormat == UEFI_PIXELFORMAT_RGBX8888)
        px = ((rgb & 0xFF) << 16) | (rgb & 0xFF00) | ((rgb >> 16) & 0xFF);

    if (uefi->dwBitsPerPixel == 32)
    {
        volatile DWORD* fb = (volatile DWORD*)uefi->qwFramebufferBase;
        fb[(QWORD)y * uefi->dwPixelsPerScanLine + (QWORD)x] = px;
    }
    else if (uefi->dwBitsPerPixel == 16)
    {
        WORD c16 = (WORD)((((rgb >> 19) & 0x1F) << 11) |
                          (((rgb >> 10) & 0x3F) << 5) |
                          ((rgb >> 3) & 0x1F));
        volatile WORD* fb = (volatile WORD*)uefi->qwFramebufferBase;
        fb[(QWORD)y * uefi->dwPixelsPerScanLine + (QWORD)x] = c16;
    }
}

static DWORD dbg_rgb_to_px(UEFIBOOTINFO* uefi, DWORD rgb)
{
    if (uefi->dwPixelFormat == UEFI_PIXELFORMAT_RGBX8888)
        return ((rgb & 0xFF) << 16) | (rgb & 0xFF00) | ((rgb >> 16) & 0xFF);
    return rgb;
}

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
                DWORD color = (bits & (0x80 >> col)) ? fg : bg;
                dbg_gop_pixel(uefi, x + i * FONT_ENGLISHWIDTH + col, y + row, color);
            }
        }
    }
}

void DebugLog_DrawCrashLines(const char* const* lines, int count)
{
    UEFIBOOTINFO* uefi = GetUEFIBootInfo();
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
            SPrintf(row, "%.112s", lines[i]);
        else
        {
            SPrintf(row, "Saving to %c:/%s ...", g_dbgDrive, DEBUGLOG_FILENAME);
            g_dbgCrashStatusY = y;
        }
        len = (int)strlen(row);
        if (len > maxCols)
            row[maxCols > 0 ? maxCols : 0] = '\0';
        dbg_gop_text(uefi, bx1 + 12, y, (i < 2 || i == count) ? yellow : white, bg, row);
    }
    g_dbgCrashBottom = by2;
}

static void dbg_draw_crash_status(BOOL saved)
{
    UEFIBOOTINFO* uefi = GetUEFIBootInfo();
    char row[112];
    if (!g_dbgCrashStatusY || !uefi || !(uefi->dwFlags & UEFI_BOOTFLAG_GOP_VALID))
        return;
    if (saved)
        SPrintf(row, "LOG SAVED. Copy %s on a PC before you start JG OS again.", DEBUGLOG_FILENAME);
    else
        SPrintf(row, "LOG NOT SAVED (drive missing or busy). Take a photo of this screen.");
    dbg_gop_text(uefi, 28, g_dbgCrashStatusY, saved ? 0x0080FF80 : 0x00FFE066, 0x00660000, row);
}

void DebugLog_SetCrashMode(BOOL on)
{
    __atomic_add_fetch(&g_dbgCrashMode, on ? 1 : -1, __ATOMIC_ACQ_REL);
}

// A halted core stops taking timer IRQs; without this the watchdog reports it as a hang
// every 10 seconds and the real crash record scrolls out of the 64KB log.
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

BOOL DebugLog_IsKernelCrashed(void)
{
    return (__atomic_load_n(&g_dbgCrashedTasks, __ATOMIC_ACQUIRE) > 0) ? TRUE : FALSE;
}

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

QWORD DebugLog_KernelFunctionStart(QWORD addr)
{
    int idx = dbg_kernel_symbol_index(addr);
    return idx >= 0 ? g_vstKernelSymbols[idx].dwAddr : 0;
}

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
        SPrintf(tmp, "%s+0x%X", &g_vcKernelSymbolNames[g_vstKernelSymbols[idx].dwNameOffset],
                (DWORD)addr - g_vstKernelSymbols[idx].dwAddr);
        int len = (int)strlen(tmp);
        if (len >= outCap) len = outCap - 1;
        MemCpy(out, tmp, len);
        out[len] = '\0';
        return;
    }

    SPrintf(out, "0x%Q", addr);
}

// =============================================================================
// Freeze / Watchdog / Deadlock Overlay Banner (amber/orange, zero locks/malloc)
// =============================================================================
static void dbg_draw_freeze_banner(const char* title, const char* detail1, const char* detail2)
{
    UEFIBOOTINFO* uefi = GetUEFIBootInfo();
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

    SPrintf(line, "=== JG OS FREEZE / WATCHDOG SNAPSHOT: %.56s ===", title ? title : "DUMP");
    dbg_gop_text(uefi, bx1 + 12, by1 + 10, yellow, bg, line);

    int y = by1 + 32;
    if (detail1 && detail1[0])
    {
        SPrintf(line, "%.102s", detail1);
        dbg_gop_text(uefi, bx1 + 12, y, white, bg, line);
        y += 20;
    }
    if (detail2 && detail2[0])
    {
        SPrintf(line, "%.102s", detail2);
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
        SPrintf(line, "C%d: RIP=0x%08Q (%.40s) Task=0x%Q age=%lums",
                c, rip, sym, tid, age);
        dbg_gop_text(uefi, bx1 + 12, y, white, bg, line);
        y += 18;
        shown++;
    }

    char apps[96];
    Win32_FormatActiveApps(apps, sizeof(apps));
    SPrintf(line, "Win32: %.94s", apps);
    dbg_gop_text(uefi, bx1 + 12, y + 2, cyan, bg, line);
    y += 20;

    char stage[96], path[256];
    DebugLog_GetStage(stage, sizeof(stage), path, sizeof(path));
    SPrintf(line, "Stage: %.36s  Path: %.52s", stage, path);
    dbg_gop_text(uefi, bx1 + 12, y + 2, yellow, bg, line);
    y += 20;

    DWORD usb[12];
    xhci_read_diagnostics(usb);
    QWORD dynStart = 0, dynTotal = 0, dynMeta = 0, dynUsed = 0;
    GetDynamicMemoryInformation(&dynStart, &dynTotal, &dynMeta, &dynUsed);
    SPrintf(line, "Tick:%lu  WM_Age:%lums  Heap:%lu/%luKB  USB_Err:%u  Log:%c:/%s",
            now, wmAge, dynUsed / 1024, dynTotal / 1024, usb[8], g_dbgDrive, DEBUGLOG_FILENAME);
    dbg_gop_text(uefi, bx1 + 12, y + 4, white, bg, line);
}

void DebugLog_HeartbeatWM(void)
{
    g_wmHeartbeatTick = GetTickCount();
    g_wmStarted = TRUE;
}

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
        SPrintf(oSym, "unknown");

    DebugLog_Write("DEADLOCK", "%s lock=0x%Q wait=%lums waiter=0x%Q(%s) wCore=%u wTask=0x%Q owner=0x%Q(%s) oCore=%u oTask=0x%Q",
                   kind ? kind : "LOCK", lockAddr, waitMs,
                   waiterRIP, wSym, (DWORD)waiterCore, waiterTask,
                   ownerRIP, oSym, (DWORD)ownerCore, ownerTask);

    char d1[128], d2[128];
    SPrintf(d1, "Waiter: 0x%Q (%.36s) C%u T=0x%Q (%lums)",
            waiterRIP, wSym, (DWORD)waiterCore, waiterTask, waitMs);
    SPrintf(d2, "Owner:  0x%Q (%.36s) C%u T=0x%Q lock=0x%Q",
            ownerRIP, oSym, (DWORD)ownerCore, ownerTask, lockAddr);
    dbg_draw_freeze_banner(kind ? kind : "DEADLOCK", d1, d2);

    g_dbgUrgentFlushTick = GetTickCount();
    __atomic_store_n(&g_dbgIsrFallbackTried, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_dbgUrgentFlush, 1, __ATOMIC_RELEASE);
}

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

void DebugLog_FlushTask(void)
{
    DWORD retryTicks = 0;
    while (1)
    {
        if (!g_dbgReady)
        {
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
        MemCpy(outBuf, g_dbgBuf + start, (int)take);
    }
    else
    {
        MemCpy(outBuf, g_dbgBuf + start, (int)first);
        MemCpy(outBuf + first, g_dbgBuf, (int)(take - first));
    }
    outBuf[take] = '\0';
    dbg_lock_release(bInt);
    return take;
}
