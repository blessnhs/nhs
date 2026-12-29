/**
 *  파일 : FS/blockdev.c
 *
 *  전체 기능 : 디스크 종류(NVMe, SATA, IDE, USB)에 관계없이 섹터를 읽고 쓰는 층
 *    디스크마다 읽기, 쓰기 함수를 표(BLOCKDEV)에 적어 두고 파일 시스템은 BlockDev_Read/Write만 부른다
 *    폴더나 표처럼 작은 읽기는 4KB씩 1024칸(4MB)의 캐시에 둔다. 쓰기는 항상 디스크에 바로 하고 겹치는 캐시만 버린다
 *
 *  이 파일을 쓰는 곳 : FS/exfat.c, FS/fat32_vfs.c, FS/vfs.c, FS/ntfs.c, SettingsApp.c, FS/ext4.c, ConsoleShell.c, FS/smb.c, WebBrowser.c, FAT32/fat_access.c 외 3곳
 */
#include "blockdev.h"
#include "../STORAGE/ahci.h"
#include "../STORAGE/nvme.h"
#include "../HardDisk.h"
#include "../USB/devicemanager.h"
#include "../USB/array.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Synchronization.h"
#include "../DriverClass.h"

extern array(disk_t*) disks;

static BLOCKDEV g_blockDevs[BLOCKDEV_MAX_DEVICES];
static int g_blockDevCount = 0;
static SPINLOCK g_cacheLock;

/**
 *  디스크 연결 방식의 이름
 *
 *  입력   : bus (BLOCKDEV_BUS) - 연결 방식
 *  반환   : const char* - 이름 문자열
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_BusName()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_BusName()
 *  호출하는 곳 : SMB_AddVolumes(), VFS_RescanAll(), DrawSettingsUI()
 */
const char* BlockDev_BusName(BLOCKDEV_BUS bus)
{
    switch (bus)
    {
        case BLOCKDEV_BUS_SATA: return "SATA";
        case BLOCKDEV_BUS_IDE:  return "IDE";
        case BLOCKDEV_BUS_USB:  return "USB";
        case BLOCKDEV_BUS_NVME: return "NVMe";
        case BLOCKDEV_BUS_NET:  return "Network";
        case BLOCKDEV_BUS_DRIVER: return "Driver";
        default:                return "DISK";
    }
}

/**
 *  NVMe 디스크 읽기
 *
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           lba (QWORD) - 시작 섹터 번호
 *           count (DWORD) - 섹터 수
 *  출력   : buf (void*) - 읽은 데이터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) nvme_read()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) nvme_read()
 *  호출하는 곳 : BlockDev_ScanAll()(주소를 넘김)
 *  호출하는 함수 : nvme_readSectors()
 */
static BOOL nvme_read(BLOCKDEV* dev, QWORD lba, DWORD count, void* buf)
{
    return nvme_readSectors(dev->index, lba, count, buf);
}

/**
 *  NVMe 디스크 쓰기
 *
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           lba (QWORD) - 시작 섹터 번호
 *           count (DWORD) - 섹터 수
 *           buf (const void*) - 쓸 데이터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) nvme_write()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) nvme_write()
 *  호출하는 곳 : BlockDev_ScanAll()(주소를 넘김)
 *  호출하는 함수 : nvme_writeSectors()
 */
static BOOL nvme_write(BLOCKDEV* dev, QWORD lba, DWORD count, const void* buf)
{
    return nvme_writeSectors(dev->index, lba, count, buf);
}

/**
 *  SATA 디스크 읽기
 *
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           lba (QWORD) - 시작 섹터 번호
 *           count (DWORD) - 섹터 수
 *  출력   : buf (void*) - 읽은 데이터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) sata_read()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) sata_read()
 *  호출하는 곳 : BlockDev_ScanAll()(주소를 넘김)
 *  호출하는 함수 : ahci_readSectors()
 */
static BOOL sata_read(BLOCKDEV* dev, QWORD lba, DWORD count, void* buf)
{
    return ahci_readSectors(dev->index, lba, count, buf);
}

/**
 *  SATA 디스크 쓰기
 *
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           lba (QWORD) - 시작 섹터 번호
 *           count (DWORD) - 섹터 수
 *           buf (const void*) - 쓸 데이터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) sata_write()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) sata_write()
 *  호출하는 곳 : BlockDev_ScanAll()(주소를 넘김)
 *  호출하는 함수 : ahci_writeSectors()
 */
static BOOL sata_write(BLOCKDEV* dev, QWORD lba, DWORD count, const void* buf)
{
    return ahci_writeSectors(dev->index, lba, count, buf);
}

/**
 *  IDE 디스크 읽기 (64섹터씩 나누어)
 *
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           lba (QWORD) - 시작 섹터 번호
 *           count (DWORD) - 섹터 수
 *  출력   : buf (void*) - 읽은 데이터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) ide_read()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) ide_read()
 *  호출하는 곳 : BlockDev_ScanAll()(주소를 넘김)
 *  호출하는 함수 : ReadHDDSector()
 */
static BOOL ide_read(BLOCKDEV* dev, QWORD lba, DWORD count, void* buf)
{
    BYTE* p = (BYTE*)buf;
    DWORD remain = count;
    QWORD cur = lba;
    while (remain > 0)
    {
        int chunk = (remain > 64) ? 64 : (int)remain;
        int rd = ReadHDDSector(dev->bPrimary, dev->bMaster, (DWORD)cur, chunk, (char*)p);
        if (rd != chunk)
            return FALSE;
        p += (DWORD)chunk * 512;
        cur += (QWORD)chunk;
        remain -= (DWORD)chunk;
    }
    return TRUE;
}

/**
 *  IDE 디스크 쓰기 (64섹터씩 나누어)
 *
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           lba (QWORD) - 시작 섹터 번호
 *           count (DWORD) - 섹터 수
 *           buf (const void*) - 쓸 데이터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) ide_write()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) ide_write()
 *  호출하는 곳 : BlockDev_ScanAll()(주소를 넘김)
 *  호출하는 함수 : WriteHDDSector()
 */
static BOOL ide_write(BLOCKDEV* dev, QWORD lba, DWORD count, const void* buf)
{
    const BYTE* p = (const BYTE*)buf;
    DWORD remain = count;
    QWORD cur = lba;
    while (remain > 0)
    {
        int chunk = (remain > 64) ? 64 : (int)remain;
        int wr = WriteHDDSector(dev->bPrimary, dev->bMaster, (DWORD)cur, chunk, (char*)p);
        if (wr != chunk)
            return FALSE;
        p += (DWORD)chunk * 512;
        cur += (QWORD)chunk;
        remain -= (DWORD)chunk;
    }
    return TRUE;
}

/**
 *  USB 디스크 읽기
 *
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           lba (QWORD) - 시작 섹터 번호
 *           count (DWORD) - 섹터 수
 *  출력   : buf (void*) - 읽은 데이터
 *  반환   : BOOL - 성공하면 TRUE, 뺀 디스크면 FALSE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) usb_read()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) usb_read()
 *  호출하는 곳 : BlockDev_ScanAll()(주소를 넘김)
 */
static BOOL usb_read(BLOCKDEV* dev, QWORD lba, DWORD count, void* buf)
{
    disk_t* disk = (disk_t*)dev->ctx;
    if (!disk || disk->ejected || !disk->type || !disk->type->readSectors)
        return FALSE;
    return (disk->type->readSectors((uint32_t)lba, buf, count, disk) == CE_GOOD) ? TRUE : FALSE;
}

/**
 *  USB 디스크 쓰기
 *
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           lba (QWORD) - 시작 섹터 번호
 *           count (DWORD) - 섹터 수
 *           buf (const void*) - 쓸 데이터
 *  반환   : BOOL - 성공하면 TRUE, 뺀 디스크면 FALSE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) usb_write()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) usb_write()
 *  호출하는 곳 : BlockDev_ScanAll()(주소를 넘김)
 */
static BOOL usb_write(BLOCKDEV* dev, QWORD lba, DWORD count, const void* buf)
{
    disk_t* disk = (disk_t*)dev->ctx;
    if (!disk || disk->ejected || !disk->type || !disk->type->writeSectors)
        return FALSE;
    return (disk->type->writeSectors((uint32_t)lba, buf, count, disk) == CE_GOOD) ? TRUE : FALSE;
}

/**
 *  디스크를 목록에 더하기
 *
 *  입력   : tmpl (const BLOCKDEV*) - 디스크 정보
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → addBlockDev()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → addBlockDev()
 *  호출하는 곳 : BlockDev_ScanAll()
 */
static void addBlockDev(const BLOCKDEV* tmpl)
{
    if (g_blockDevCount >= BLOCKDEV_MAX_DEVICES)
        return;
    g_blockDevs[g_blockDevCount] = *tmpl;
    g_blockDevs[g_blockDevCount].id = g_blockDevCount;
    g_blockDevCount++;
}

/**
 *  연결된 디스크를 모두 찾아 목록 만들기
 *
 *  기능   : NVMe → SATA → IDE → USB 순서로 찾는다. IDE는 상태 포트가 0x00이나 0xFF면 아무것도 없는 것으로 본다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll()
 *  호출하는 곳 : VFS_RescanAll()
 *  호출하는 함수 : InitializeSpinLock(), BlockDev_DropCache(), memset(), nvme_getDriveCount(), nvme_getDriveSectorCount(), sprintf(), nvme_getDriveModel(), memcpy(), nvme_read()(주소를 넘김), nvme_write()(주소를 넘김) 외 13개
 */
void BlockDev_ScanAll(void)
{
    static BOOL lockReady = FALSE;
    if (!lockReady)
    {
        InitializeSpinLock(&g_cacheLock);
        lockReady = TRUE;
    }
    BlockDev_DropCache();
    g_blockDevCount = 0;
    memset(g_blockDevs, 0, sizeof(g_blockDevs));

    // 0. Scan all NVMe SSD drives
    int nvmeCount = nvme_getDriveCount();
    int i;
    for (i = 0; i < nvmeCount; i++)
    {
        QWORD sectors = nvme_getDriveSectorCount(i);
        if (sectors == 0)
            continue;
        BLOCKDEV bd;
        memset(&bd, 0, sizeof(bd));
        bd.bus = BLOCKDEV_BUS_NVME;
        bd.sectorSize = 512;
        bd.totalSectors = sectors;
        bd.index = i;
        sprintf(bd.name, "NVME%d", i);
        const char* m = nvme_getDriveModel(i);
        if (m && m[0])
            memcpy(bd.model, m, 40);
        else
            sprintf(bd.model, "NVMe SSD %d", i);
        bd.readSectors = nvme_read;
        bd.writeSectors = nvme_write;
        addBlockDev(&bd);
    }

    // 1. Scan all AHCI SATA drives
    int sataCount = ahci_getDriveCount();
    for (i = 0; i < sataCount; i++)
    {
        QWORD sectors = ahci_getDriveSectorCount(i);
        if (sectors == 0)
            continue;
        BLOCKDEV bd;
        memset(&bd, 0, sizeof(bd));
        bd.bus = BLOCKDEV_BUS_SATA;
        bd.sectorSize = 512;
        bd.totalSectors = sectors;
        bd.index = i;
        sprintf(bd.name, "SATA%d", i);
        const char* m = ahci_getDriveModel(i);
        if (m && m[0])
            memcpy(bd.model, m, 40);
        else
            sprintf(bd.model, "SATA Disk %d", i);
        bd.readSectors = sata_read;
        bd.writeSectors = sata_write;
        addBlockDev(&bd);
    }

    // 2. Scan IDE / PATA drives (Primary Master/Slave, Secondary Master/Slave)
    InitializeHDD();
    {
        static const BOOL kPrim[4] = { TRUE, TRUE, FALSE, FALSE };
        static const BOOL kMast[4] = { TRUE, FALSE, TRUE, FALSE };
        static const char* kIdeNames[4] = { "IDE0M", "IDE0S", "IDE1M", "IDE1S" };

        for (i = 0; i < 4; i++)
        {
            WORD portBase = kPrim[i] ? HDD_PORT_PRIMARYBASE : HDD_PORT_SECONDARYBASE;
            BYTE status = InPortByte(portBase + HDD_PORT_INDEX_STATUS);
            if (status == 0xFF || status == 0x00)
                continue;

            HDDINFORMATION hddInfo;
            memset(&hddInfo, 0, sizeof(hddInfo));
            if (ReadHDDInformation(kPrim[i], kMast[i], &hddInfo) && hddInfo.dwTotalSectors > 0)
            {
                BLOCKDEV bd;
                memset(&bd, 0, sizeof(bd));
                bd.bus = BLOCKDEV_BUS_IDE;
                bd.sectorSize = 512;
                bd.totalSectors = hddInfo.dwTotalSectors;
                bd.bPrimary = kPrim[i];
                bd.bMaster = kMast[i];
                sprintf(bd.name, "%s", kIdeNames[i]);
                memcpy(bd.model, hddInfo.vwModelNumber, 40);
                bd.model[40] = '\0';
                bd.readSectors = ide_read;
                bd.writeSectors = ide_write;
                addBlockDev(&bd);
            }
        }
    }

    // 3. Scan USB Mass Storage drives registered in devicemanager
    int usbIdx = 0;
    size_t d;
    for (d = 0; d < disks.size; d++)
    {
        disk_t* disk = disks.data[d];
        if (!disk || disk->type != &USB_MSD || disk->ejected || !disk->size)
            continue;
        BLOCKDEV bd;
        memset(&bd, 0, sizeof(bd));
        bd.bus = BLOCKDEV_BUS_USB;
        bd.sectorSize = (disk->sectorSize != 0) ? (DWORD)disk->sectorSize : 512;
        bd.totalSectors = (disk->size != 0) ? (disk->size / bd.sectorSize) : 0;
        bd.ctx = disk;
        bd.index = usbIdx;
        sprintf(bd.name, "USB%d", usbIdx);
        if (disk->port && disk->port->name[0])
            sprintf(bd.model, "USB MSD (%s)", disk->port->name);
        else
            sprintf(bd.model, "USB Mass Storage %d", usbIdx);
        bd.readSectors = usb_read;
        bd.writeSectors = usb_write;
        addBlockDev(&bd);
        usbIdx++;
    }

    // 4. Disks of driver files
    for (i = 0; i < DriverClass_GetMaxDisks(); i++)
    {
        BLOCKDEV bd;
        if (DriverClass_GetDisk(i, &bd)) addBlockDev(&bd);
    }
}

/**
 *  디스크 수
 *
 *  입력   : 없음
 *  반환   : int - 디스크 수
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_GetCount()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_GetCount()
 *  호출하는 곳 : VFS_RescanAll(), DrawSettingsUI(), wb_load_builtin_sysinfo()
 */
int BlockDev_GetCount(void)
{
    return g_blockDevCount;
}

/**
 *  몇 번째 디스크 얻기
 *
 *  입력   : index (int) - 번호 (0부터)
 *  반환   : BLOCKDEV* - 디스크, 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_Get()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_Get()
 *  호출하는 곳 : VFS_RescanAll(), DrawSettingsUI()
 */
BLOCKDEV* BlockDev_Get(int index)
{
    if (index < 0 || index >= g_blockDevCount)
        return NULL;
    return &g_blockDevs[index];
}

// =============================================================================
// Cache for small reads (directories, tables, bitmaps). Writes always go to the disk at once and only
// remove the lines they touch.
// =============================================================================
#define BCACHE_LINES    1024            // * 4 KB
#define BCACHE_SECTORS  8

static BYTE*     g_cacheData;
static BLOCKDEV* g_cacheDev[BCACHE_LINES];      // NULL = empty
static QWORD     g_cacheTag[BCACHE_LINES];
static DWORD     g_cacheGen;                    // Changes with every write: a line read meanwhile is not kept

/**
 *  캐시에서 쓸 칸 정하기
 *
 *  입력   : dev (const BLOCKDEV*) - 디스크
 *           line (QWORD) - 4KB 단위로 센 디스크 위치
 *  반환   : DWORD - 칸 번호 (0~1023)
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → dbg_flush_internal() → BlockDev_Write() → bcache_forget() → bcache_slot()
 *           또는 부트로더 → START → Main() → … → VFS_RescanAll() → BlockDev_ScanPartitions() → BlockDev_Read() → bcache_read() → bcache_slot()
 *  호출하는 곳 : bcache_forget(), bcache_read()
 */
static DWORD bcache_slot(const BLOCKDEV* dev, QWORD line)
{
    // [비트] 위치의 위아래 비트를 XOR로 섞어 여러 칸에 고르게 퍼뜨린다
    return (DWORD)((line ^ (line >> 10) ^ ((QWORD)dev->id * 389)) % BCACHE_LINES);
}

/**
 *  캐시를 모두 버리기
 *
 *  기능   : 이 함수를 거치지 않고 디스크에 쓴 다음에 불러야 한다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → BlockDev_DropCache()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → BlockDev_DropCache()
 *  호출하는 곳 : BlockDev_ScanAll(), UsbWriteSector(), WriteSector(), usb_diskio_write(), WriteUSBSector(), ProcessSystemCall()
 *  호출하는 함수 : LockForSpinLock(), memset(), UnlockForSpinLock()
 */
void BlockDev_DropCache(void)
{
    LockForSpinLock(&g_cacheLock);
    memset(g_cacheDev, 0, sizeof(g_cacheDev));
    g_cacheGen++;
    UnlockForSpinLock(&g_cacheLock);
}

/**
 *  쓴 섹터와 겹치는 캐시 버리기
 *
 *  입력   : dev (const BLOCKDEV*) - 디스크
 *           lba (QWORD) - 시작 섹터 번호
 *           count (DWORD) - 섹터 수
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → dbg_flush_internal() → BlockDev_Write() → bcache_forget()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → DebugLog_Flush() → dbg_flush_internal() → BlockDev_Write() → bcache_forget()
 *  호출하는 곳 : BlockDev_Write()
 *  호출하는 함수 : LockForSpinLock(), bcache_slot(), UnlockForSpinLock()
 */
static void bcache_forget(const BLOCKDEV* dev, QWORD lba, DWORD count)
{
    QWORD line;
    LockForSpinLock(&g_cacheLock);
    g_cacheGen++;
    for (line = lba / BCACHE_SECTORS; line <= (lba + count - 1) / BCACHE_SECTORS; line++)
    {
        DWORD slot = bcache_slot(dev, line);
        if (g_cacheDev[slot] == dev && g_cacheTag[slot] == line) g_cacheDev[slot] = NULL;
    }
    UnlockForSpinLock(&g_cacheLock);
}

/**
 *  캐시를 거쳐 읽기
 *
 *  기능   : 없는 줄은 4KB를 디스크에서 읽어 넣는다. 읽는 동안 누가 썼으면(번호가 바뀌면) 캐시에 넣지 않는다
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           lba (QWORD) - 시작 섹터 번호
 *           count (DWORD) - 섹터 수
 *  출력   : out (BYTE*) - 읽은 데이터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanPartitions() → BlockDev_Read() → bcache_read()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → dbg_flush_internal() → BlockDev_Write() → bounce_io() → BlockDev_Read() → bcache_read()
 *  호출하는 곳 : BlockDev_Read()
 *  호출하는 함수 : bcache_slot(), LockForSpinLock(), memcpy(), UnlockForSpinLock(), AllocateMemory(), FreeMemory()
 */
static BOOL bcache_read(BLOCKDEV* dev, QWORD lba, DWORD count, BYTE* out)
{
    BYTE* tmp = NULL;
    BOOL ok = TRUE;
    while (count > 0 && ok)
    {
        QWORD line = lba / BCACHE_SECTORS;
        DWORD in = (DWORD)(lba % BCACHE_SECTORS);
        DWORD n = (count < BCACHE_SECTORS - in) ? count : BCACHE_SECTORS - in;
        DWORD slot = bcache_slot(dev, line);
        LockForSpinLock(&g_cacheLock);
        BYTE* data = g_cacheData + (QWORD)slot * BCACHE_SECTORS * 512;
        BOOL hit = g_cacheDev[slot] == dev && g_cacheTag[slot] == line;
        if (hit) memcpy(out, data + in * 512, (int)n * 512);
        DWORD gen = g_cacheGen;
        UnlockForSpinLock(&g_cacheLock);
        if (!hit)
        {
            if (!tmp) tmp = (BYTE*)AllocateMemory(BCACHE_SECTORS * 512);
            ok = tmp && dev->readSectors(dev, line * BCACHE_SECTORS, BCACHE_SECTORS, tmp);
            if (ok)
            {
                memcpy(out, tmp + in * 512, (int)n * 512);
                LockForSpinLock(&g_cacheLock);
                if (gen == g_cacheGen)
                {
                    memcpy(data, tmp, BCACHE_SECTORS * 512);
                    g_cacheDev[slot] = dev;
                    g_cacheTag[slot] = line;
                }
                UnlockForSpinLock(&g_cacheLock);
            }
        }
        out += n * 512;
        lba += n;
        count -= n;
    }
    if (tmp) FreeMemory(tmp);
    return ok;
}

// Not every controller reaches a buffer above 4GB: it goes through a small one below
#define BOUNCE_SECTORS 1024
/**
 *  4GB 위쪽 버퍼를 아래쪽 버퍼로 옮겨 읽고 쓰기
 *
 *  기능   : 디스크 컨트롤러 가운데 4GB 위쪽 메모리에 닿지 못하는 것이 있기 때문이다
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           lba (QWORD) - 시작 섹터 번호
 *           count (DWORD) - 섹터 수
 *           buf (BYTE*) - 데이터
 *           write (BOOL) - TRUE면 쓰기
 *  출력   : buf (BYTE*) - 데이터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → dbg_flush_internal() → BlockDev_Write() → bounce_io()
 *           또는 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanPartitions() → BlockDev_Read() → bounce_io()
 *  호출하는 곳 : BlockDev_Read(), BlockDev_Write()
 *  호출하는 함수 : AllocateMemory(), memcpy(), BlockDev_Write(), BlockDev_Read(), FreeMemory()
 */
static BOOL bounce_io(BLOCKDEV* dev, QWORD lba, DWORD count, BYTE* buf, BOOL write)
{
    BYTE* low = (BYTE*)AllocateMemory(BOUNCE_SECTORS * 512);
    BOOL ok = low != NULL;
    while (ok && count > 0)
    {
        DWORD n = count > BOUNCE_SECTORS ? BOUNCE_SECTORS : count;
        if (write) memcpy(low, buf, (int)(n * 512));
        ok = write ? BlockDev_Write(dev, lba, n, low) : BlockDev_Read(dev, lba, n, low);
        if (ok && !write) memcpy(buf, low, (int)(n * 512));
        lba += n;
        buf += (QWORD)n * 512;
        count -= n;
    }
    if (low) FreeMemory(low);
    return ok;
}

/**
 *  디스크에서 섹터 읽기
 *
 *  기능   : 16섹터까지의 작은 읽기는 캐시를 쓴다
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           lba (QWORD) - 시작 섹터 번호
 *           count (DWORD) - 섹터 수
 *  출력   : buf (void*) - 읽은 데이터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanPartitions() → BlockDev_Read()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → dbg_flush_internal() → BlockDev_Write() → bounce_io() → BlockDev_Read()
 *  호출하는 곳 : bounce_io(), BlockDev_ScanPartitions(), exfat_read_cluster(), exfat_fat_get(), exfat_fat_set(), exfat_bmp_set_range(), EXFAT_GetFreeBytes(), exfat_alloc_clusters() 외 26곳
 *  호출하는 함수 : IsHighMemory(), bounce_io(), AllocateMemory(), LockForSpinLock(), UnlockForSpinLock(), FreeMemory(), bcache_read()
 */
BOOL BlockDev_Read(BLOCKDEV* dev, QWORD lba, DWORD count, void* buf)
{
    if (buf && dev && IsHighMemory(buf))
        return bounce_io(dev, lba, count, (BYTE*)buf, FALSE);
    if (!dev || !dev->readSectors || !buf || count == 0)
        return FALSE;
    if (dev->bus == BLOCKDEV_BUS_USB && (!dev->ctx || ((disk_t*)dev->ctx)->ejected))
        return FALSE;
    if (!g_cacheData)
    {
        BYTE* data = (BYTE*)AllocateMemory(BCACHE_LINES * BCACHE_SECTORS * 512);
        LockForSpinLock(&g_cacheLock);
        if (!g_cacheData)
        {
            g_cacheData = data;
            data = NULL;
        }
        UnlockForSpinLock(&g_cacheLock);
        if (data) FreeMemory(data);
    }
    // If the whole line cannot be read (bad sector next to it), read exactly what was asked for
    if (g_cacheData && count <= 2 * BCACHE_SECTORS && dev->sectorSize == 512 &&
        // [비트] 4KB 줄의 끝을 8의 배수로 올려 디스크 끝을 넘지 않는지 확인한다
        ((lba + count + BCACHE_SECTORS - 1) & ~(QWORD)(BCACHE_SECTORS - 1)) <= dev->totalSectors &&
        bcache_read(dev, lba, count, (BYTE*)buf))
        return TRUE;
    return dev->readSectors(dev, lba, count, buf);
}

/**
 *  IDE 디스크가 읽기 전용으로 보호되는가 (BlockDev_Write()를 거치지 않는 쓰기가 묻는다)
 *
 *  입력   : primary (BOOL), master (BOOL) - 디스크의 자리
 *  반환   : BOOL - 쓰면 안 되면 TRUE
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → BlockDev_IdeReadOnly()
 *  호출하는 곳 : ProcessSystemCall(), WriteSector()
 */
BOOL BlockDev_IdeReadOnly(BOOL primary, BOOL master)
{
    for (int i = 0; i < g_blockDevCount; i++)
        if (g_blockDevs[i].bus == BLOCKDEV_BUS_IDE && !g_blockDevs[i].bPrimary == !primary && !g_blockDevs[i].bMaster == !master)
            return g_blockDevs[i].bReadOnly;
    return FALSE;
}

/**
 *  디스크에 섹터 쓰기
 *
 *  기능   : 쓰기 전과 후에 모두 캐시를 버려, 그 사이에 다른 코어가 읽은 예전 내용이 남지 않게 한다. 보호하는 디스크에는 쓰지 않는다
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           lba (QWORD) - 시작 섹터 번호
 *           count (DWORD) - 섹터 수
 *           buf (const void*) - 쓸 데이터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → dbg_flush_internal() → BlockDev_Write()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → DebugLog_Flush() → dbg_flush_internal() → BlockDev_Write()
 *  호출하는 곳 : bounce_io(), dbg_flush_internal(), exfat_write_cluster(), exfat_fat_set(), exfat_bmp_set_range(), exfat_link_list(), EXFAT_WriteChunk(), fat_dev_write() 외 3곳
 *  호출하는 함수 : IsHighMemory(), bounce_io(), bcache_forget()
 */
BOOL BlockDev_Write(BLOCKDEV* dev, QWORD lba, DWORD count, const void* buf)
{
    if (buf && dev && IsHighMemory(buf))
        return bounce_io(dev, lba, count, (BYTE*)buf, TRUE);
    if (!dev || !dev->writeSectors || !buf || count == 0 || dev->bReadOnly)
        return FALSE;
    bcache_forget(dev, lba, count);
    BOOL ok = dev->writeSectors(dev, lba, count, buf);
    bcache_forget(dev, lba, count);
    return ok;
}

/**
 *  파티션 표 없이 바로 파일 시스템이 시작되는 디스크인가
 *
 *  입력   : sec (const BYTE*) - 디스크의 첫 섹터
 *  반환   : BOOL - NTFS, exFAT, FAT의 부트 섹터면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanPartitions() → isDirectFilesystemBootSector()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanPartitions() → isDirectFilesystemBootSector()
 *  호출하는 곳 : BlockDev_ScanPartitions()
 *  호출하는 함수 : memcmp()
 */
static BOOL isDirectFilesystemBootSector(const BYTE* sec)
{
    if (sec[510] != 0x55 || sec[511] != 0xAA)
        return FALSE;
    // NTFS
    if (memcmp(sec + 3, "NTFS    ", 8) == 0)
        return TRUE;
    // exFAT / FAT64
    if (memcmp(sec + 3, "EXFAT   ", 8) == 0)
        return TRUE;
    // FAT32 / FAT16 / FAT12
    if (memcmp(sec + 82, "FAT32", 5) == 0 ||
        memcmp(sec + 54, "FAT16", 5) == 0 ||
        memcmp(sec + 54, "FAT12", 5) == 0 ||
        memcmp(sec + 54, "FAT", 3) == 0)
        return TRUE;
    return FALSE;
}

#pragma pack(push, 1)
typedef struct
{
    BYTE  bootFlag;
    BYTE  startCHS[3];
    BYTE  partType;
    BYTE  endCHS[3];
    DWORD startLBA;
    DWORD sectorCount;
} MBR_PART_ENTRY;

typedef struct
{
    char  signature[8];     // "EFI PART"
    DWORD revision;
    DWORD headerSize;
    DWORD headerCRC32;
    DWORD reserved;
    QWORD currentLBA;
    QWORD backupLBA;
    QWORD firstUsableLBA;
    QWORD lastUsableLBA;
    BYTE  diskGUID[16];
    QWORD partEntriesLBA;
    DWORD numPartEntries;
    DWORD sizeOfPartEntry;
    DWORD partEntriesCRC32;
} GPT_HEADER;

typedef struct
{
    BYTE  typeGUID[16];
    BYTE  uniqueGUID[16];
    QWORD firstLBA;
    QWORD lastLBA;
    QWORD attributes;
    WORD  name[36];
} GPT_PART_ENTRY;
#pragma pack(pop)

/**
 *  GUID가 모두 0인가 (빈 파티션 칸)
 *
 *  입력   : guid (const BYTE[16]) - 16바이트 GUID
 *  반환   : BOOL - 모두 0이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanPartitions() → isGuidZero()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanPartitions() → isGuidZero()
 *  호출하는 곳 : BlockDev_ScanPartitions()
 */
static BOOL isGuidZero(const BYTE guid[16])
{
    int i;
    for (i = 0; i < 16; i++)
    {
        if (guid[i] != 0)
            return FALSE;
    }
    return TRUE;
}

/**
 *  디스크의 파티션 찾기
 *
 *  기능   : 1) 표 없이 파일 시스템이 바로 시작되는 디스크, 2) GPT(LBA 1의 "EFI PART"), 3) MBR의 주 파티션 4개,
 *           4) 확장 파티션 안에 사슬처럼 이어진 논리 파티션을 차례로 확인한다
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           maxParts (int) - outParts의 칸 수
 *  출력   : outParts (PARTITION_INFO*) - 파티션 목록
 *  반환   : int - 파티션 수
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanPartitions()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanPartitions()
 *  호출하는 곳 : VFS_RescanAll()
 *  호출하는 함수 : AllocateMemory(), BlockDev_Read(), FreeMemory(), isDirectFilesystemBootSector(), memcmp(), isGuidZero()
 */
int BlockDev_ScanPartitions(BLOCKDEV* dev, PARTITION_INFO* outParts, int maxParts)
{
    if (!dev || !outParts || maxParts <= 0)
        return 0;

    BYTE* sec0 = (BYTE*)AllocateMemory(512);
    if (!sec0)
        return 0;

    if (!BlockDev_Read(dev, 0, 1, sec0))
    {
        FreeMemory(sec0);
        return 0;
    }

    int count = 0;

    // Linux file systems leave the first sector alone. Their superblock is in sector 2.
    BOOL direct = isDirectFilesystemBootSector(sec0);
    if (!direct)
    {
        BYTE* sb = (BYTE*)AllocateMemory(512);
        const MBR_PART_ENTRY* pe = (const MBR_PART_ENTRY*)(sec0 + 446);
        BOOL hasTable = sec0[510] == 0x55 && sec0[511] == 0xAA &&
                        (pe[0].partType || pe[1].partType || pe[2].partType || pe[3].partType);
        if (sb && !hasTable && BlockDev_Read(dev, 2, 1, sb) && *(WORD*)(sb + 56) == 0xEF53)
            direct = TRUE;
        if (sb) FreeMemory(sb);
    }

    // 1. Direct superfloppy filesystem at LBA 0 (NTFS / exFAT / FAT32 / ext without MBR/GPT)
    if (direct)
    {
        outParts[0].dev = dev;
        outParts[0].startLBA = 0;
        outParts[0].sectorCount = dev->totalSectors;
        outParts[0].mbrType = 0;
        outParts[0].isGPT = FALSE;
        outParts[0].partIndex = 0;
        FreeMemory(sec0);
        return 1;
    }

    if (sec0[510] != 0x55 || sec0[511] != 0xAA)
    {
        FreeMemory(sec0);
        return 0;
    }

    const MBR_PART_ENTRY* mbrParts = (const MBR_PART_ENTRY*)(sec0 + 446);
    BOOL hasGPTProtective = FALSE;
    int i;
    for (i = 0; i < 4; i++)
    {
        if (mbrParts[i].partType == 0xEE)
        {
            hasGPTProtective = TRUE;
            break;
        }
    }

    // 2. GPT Partition Table (LBA 1 = "EFI PART")
    if (hasGPTProtective)
    {
        BYTE* gptSec = (BYTE*)AllocateMemory(512);
        if (gptSec && BlockDev_Read(dev, 1, 1, gptSec))
        {
            const GPT_HEADER* hdr = (const GPT_HEADER*)gptSec;
            if (memcmp(hdr->signature, "EFI PART", 8) == 0 &&
                hdr->sizeOfPartEntry >= sizeof(GPT_PART_ENTRY) &&
                hdr->numPartEntries > 0)
            {
                DWORD entriesPerSec = 512 / hdr->sizeOfPartEntry;
                if (entriesPerSec == 0) entriesPerSec = 4;
                DWORD maxEntries = (hdr->numPartEntries > 128) ? 128 : hdr->numPartEntries;
                DWORD secCount = (maxEntries + entriesPerSec - 1) / entriesPerSec;
                BYTE* entBuf = (BYTE*)AllocateMemory(512);
                if (entBuf)
                {
                    DWORD s;
                    for (s = 0; s < secCount && count < maxParts; s++)
                    {
                        if (!BlockDev_Read(dev, hdr->partEntriesLBA + s, 1, entBuf))
                            break;
                        DWORD e;
                        for (e = 0; e < entriesPerSec && count < maxParts; e++)
                        {
                            const GPT_PART_ENTRY* pe = (const GPT_PART_ENTRY*)(entBuf + e * hdr->sizeOfPartEntry);
                            if (isGuidZero(pe->typeGUID) || pe->firstLBA == 0 || pe->lastLBA < pe->firstLBA)
                                continue;
                            outParts[count].dev = dev;
                            outParts[count].startLBA = pe->firstLBA;
                            outParts[count].sectorCount = pe->lastLBA - pe->firstLBA + 1;
                            outParts[count].mbrType = 0xEE;
                            outParts[count].isGPT = TRUE;
                            outParts[count].partIndex = count;
                            count++;
                        }
                    }
                    FreeMemory(entBuf);
                }
            }
        }
        if (gptSec)
            FreeMemory(gptSec);
        if (count > 0)
        {
            FreeMemory(sec0);
            return count;
        }
    }

    // 3. MBR Partition Table (4 primary partitions)
    for (i = 0; i < 4 && count < maxParts; i++)
    {
        if (mbrParts[i].partType == 0 || mbrParts[i].sectorCount == 0 || mbrParts[i].startLBA == 0)
            continue;
        if (mbrParts[i].partType == 0x05 || mbrParts[i].partType == 0x0F || mbrParts[i].partType == 0x85)
            continue; // logical partitions: below
        outParts[count].dev = dev;
        outParts[count].startLBA = mbrParts[i].startLBA;
        outParts[count].sectorCount = mbrParts[i].sectorCount;
        outParts[count].mbrType = mbrParts[i].partType;
        outParts[count].isGPT = FALSE;
        outParts[count].partIndex = i;
        count++;
    }

    // 4. Logical partitions: a chain of small partition tables inside the extended partition
    DWORD extBase = 0;
    for (i = 0; i < 4 && !extBase; i++)
        if (mbrParts[i].partType == 0x05 || mbrParts[i].partType == 0x0F || mbrParts[i].partType == 0x85)
            extBase = mbrParts[i].startLBA;
    DWORD ebr = extBase;
    int index = 4, guard;
    for (guard = 0; ebr != 0 && guard < 64 && count < maxParts; guard++, index++)
    {
        if (!BlockDev_Read(dev, ebr, 1, sec0) || sec0[510] != 0x55 || sec0[511] != 0xAA)
            break;
        // First entry: the partition, relative to this table. Second: the next table, relative to the first one.
        if (mbrParts[0].partType != 0 && mbrParts[0].sectorCount != 0)
        {
            outParts[count].dev = dev;
            outParts[count].startLBA = (QWORD)ebr + mbrParts[0].startLBA;
            outParts[count].sectorCount = mbrParts[0].sectorCount;
            outParts[count].mbrType = mbrParts[0].partType;
            outParts[count].isGPT = FALSE;
            outParts[count].partIndex = index;
            count++;
        }
        DWORD next = (mbrParts[1].partType == 0x05 || mbrParts[1].partType == 0x0F || mbrParts[1].partType == 0x85)
                     ? extBase + mbrParts[1].startLBA : 0;
        if (next <= ebr) break;
        ebr = next;
    }

    FreeMemory(sec0);
    return count;
}
