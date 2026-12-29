/**
 *  파일 : FS/vfs.c
 *
 *  전체 기능 : 가상 파일 시스템(VFS). NTFS, exFAT, FAT32/16, ext2/3/4, 공유 폴더(SMB)를 같은 함수로 쓰게 한다
 *    경로는 "C:/폴더/파일" 모양이며, 드라이브 글자가 없으면 기본 드라이브를 쓴다. "//서버/폴더"는 smb.c로 넘긴다
 *    부팅할 때와 USB를 꽂을 때 모든 디스크의 파티션을 살펴 드라이브 글자를 붙인다(VFS_RescanAll)
 *    파일 시스템은 뮤텍스 하나(g_vfsMutex)로 보호하므로 한 번에 한 태스크만 쓴다
 *    새 파일은 "공간 예약 → 조각 쓰기 → 닫을 때 폴더에 등록" 순서로 써서, 도중에 멈춰도 원래 파일이 남는다
 *
 *  이 파일을 쓰는 곳 : WIN32/Win32API.c, FS/smb.c, DebugLog.c, FileExplorer.c, ConsoleShell.c, FS/ntfs.c, DriverManager.c, WIN32/WoW64Api.c, FS/fat32_vfs.c, Bluetooth.c 외 16곳
 */
#include "vfs.h"
#include "blockdev.h"
#include "ntfs.h"
#include "exfat.h"
#include "fat32_vfs.h"
#include "ext4.h"
#include "smb.h"
#include "../DynamicMemory.h"
#include "../Synchronization.h"
#include "../Utility.h"
#include "../Console.h"
#include "../DebugLog.h"
#include "../Task.h"
#include "../MultiProcessor.h"
#include "../AssemblyUtility.h"
#include "../RTC.h"
#include "../STORAGE/usb_msd.h"
#include "../STORAGE/disk_health.h"
#include "../Notify.h"

typedef struct
{
    VFS_VOLUME_INFO info;
    disk_t* usbDisk;
    BOOL    hibernated;     // Windows sleeps on it (hiberfil.sys)
    union
    {
        NTFS_VOLUME  ntfs;
        EXFAT_VOLUME exfat;
        FAT_VOLUME   fat;
        EXT_VOLUME   ext;
    } fs;
} VFS_VOLUME;

static VFS_VOLUME g_volumes[VFS_MAX_VOLUMES];
static VFS_VOLUME* vfs_resolve_volume(const char* path, const char** outRelPath);
static int        g_volumeCount = 0;
static char       g_defaultDrive = 'C';
static MUTEX      g_vfsMutex;
static BOOL       g_vfsMutexInit = FALSE;
static BOOL       g_vfsInitialized = FALSE;
static volatile DWORD g_vfsGeneration = 0;
static int        g_guard = VFS_GUARD_AUTO;
static SPINLOCK g_volumeSnapshotLock;
static VFS_VOLUME_INFO g_volumeSnapshot[VFS_MAX_VOLUMES];
static int g_volumeSnapshotCount;

/**
 *  드라이브 목록의 복사본 새로 만들기
 *
 *  기능   : 복사본은 스핀락으로 보호해서 다른 태스크가 파일 시스템을 기다리지 않고 목록을 볼 수 있다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → vfs_publish_volume_snapshot()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → vfs_publish_volume_snapshot()
 *  호출하는 곳 : VFS_RescanAll(), vfs_remove_usb_volumes()
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock()
 */
static void vfs_publish_volume_snapshot(void)
{
    LockForSpinLock(&g_volumeSnapshotLock);
    for (int i = 0; i < g_volumeCount; ++i)
        g_volumeSnapshot[i] = g_volumes[i].info;
    g_volumeSnapshotCount = g_volumeCount;
    UnlockForSpinLock(&g_volumeSnapshotLock);
    g_vfsGeneration++;
}

/**
 *  드라이브 목록 얻기 (이 PC의 디스크만)
 *
 *  입력   : 없음
 *  출력   : volumes (VFS_VOLUME_INFO*) - 드라이브 목록
 *  반환   : int - 드라이브 수
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_CopyVolumeSnapshot()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_GetLogicalDrives() → VFS_CopyVolumeSnapshot()
 *  호출하는 곳 : VFS_CopyAllVolumes(), FindDrive(), ReadFirmware(), dbg_find_target_drive(), DebugLog_Init(), dm_load_infs(), smb_save(), SMB_LoadSaved() 외 8곳
 *  호출하는 함수 : LockForSpinLock(), memcpy(), UnlockForSpinLock()
 */
int VFS_CopyVolumeSnapshot(VFS_VOLUME_INFO* volumes)
{
    LockForSpinLock(&g_volumeSnapshotLock);
    int count = g_volumeSnapshotCount;
    memcpy(volumes, g_volumeSnapshot, count * sizeof(*volumes));
    UnlockForSpinLock(&g_volumeSnapshotLock);
    return count;
}

/**
 *  공유 폴더까지 포함한 드라이브 목록 얻기
 *
 *  기능   : 사용자에게 보여 줄 목록에만 쓴다. 모든 드라이브를 뒤지는 코드가 서버를 기다리면 안 되기 때문이다
 *  입력   : 없음
 *  출력   : volumes (VFS_VOLUME_INFO*) - 드라이브 목록
 *  반환   : int - 드라이브 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetDriveTypeA() → VFS_CopyAllVolumes()
 *  호출하는 곳 : fe_refresh_volumes(), w32_GetDriveTypeA(), w32_JG_GetVolumes(), w32_run_file_dialog()
 *  호출하는 함수 : SMB_AddVolumes(), VFS_CopyVolumeSnapshot()
 */
int VFS_CopyAllVolumes(VFS_VOLUME_INFO* volumes)
{
    return SMB_AddVolumes(volumes, VFS_CopyVolumeSnapshot(volumes));
}

/**
 *  드라이브 목록이 바뀌었다고 알리기 (공유 폴더용)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → VFS_VolumesChanged()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Notify_Task() → SMB_Tick() → SMB_LoadSaved() → VFS_VolumesChanged()
 *  호출하는 곳 : SMB_LoadSaved(), SMB_Connect(), SMB_Disconnect()
 */
void VFS_VolumesChanged(void) { g_vfsGeneration++; }

/**
 *  파일 시스템 잠그기 (같은 태스크는 여러 번 잠글 수 있다)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → vfs_lock()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → dbg_flush_internal() → VFS_WriteRawSectors() → vfs_lock()
 *  호출하는 곳 : VFS_RescanAll(), VFS_AttachUSBDisk(), VFS_DetachUSBDisk(), VFS_EjectUSB(), VFS_GetVolumeInfo(), VFS_GetSpace(), VFS_ListDir(), VFS_ReadFileAt() 외 17곳
 *  호출하는 함수 : InitializeMutex(), Lock()
 */
static void vfs_lock(void)
{
    if (!g_vfsMutexInit)
    {
        InitializeMutex(&g_vfsMutex);
        g_vfsMutexInit = TRUE;
    }
    Lock(&g_vfsMutex);
}

/**
 *  파일 시스템 잠금 풀기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → VFS_Release() → vfs_unlock()
 *           또는 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → vfs_unlock()
 *  호출하는 곳 : VFS_RescanAll(), VFS_AttachUSBDisk(), VFS_DetachUSBDisk(), VFS_EjectUSB(), VFS_GetVolumeInfo(), VFS_GetSpace(), VFS_ListDir(), VFS_ReadFileAt() 외 18곳
 *  호출하는 함수 : Unlock()
 */
static void vfs_unlock(void)
{
    Unlock(&g_vfsMutex);
}

/**
 *  영문 소문자를 대문자로
 *
 *  입력   : c (char) - 글자
 *  반환   : char - 대문자
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSectorMap() → vfs_resolve_volume() → vfs_toupper()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → vfs_resolve_volume() → vfs_toupper()
 *  호출하는 곳 : VFS_EjectUSB(), vfs_resolve_volume(), vfs_create_new(), vfs_path_is_prefix(), vfs_paths_equal()
 */
static char vfs_toupper(char c)
{
    if (c >= 'a' && c <= 'z') return (char)(c - 'a' + 'A');
    return c;
}

/**
 *  파일 시스템의 이름
 *
 *  입력   : t (VFS_FSTYPE) - 종류
 *  반환   : const char* - 이름 문자열
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → vfs_fstype_name()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → vfs_fstype_name()
 *  호출하는 곳 : VFS_RescanAll()
 */
static const char* vfs_fstype_name(VFS_FSTYPE t)
{
    switch (t)
    {
        case VFS_FS_NTFS:  return "NTFS";
        case VFS_FS_EXFAT: return "exFAT";
        case VFS_FS_FAT32: return "FAT32";
        case VFS_FS_FAT16: return "FAT16";
        default:           return "UNKNOWN";
    }
}

/**
 *  파일 시스템 준비 (부팅할 때 한 번)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize()
 *  호출하는 곳 : BootDevices()
 *  호출하는 함수 : InitializeMutex(), VFS_RescanAll()
 */
void VFS_Initialize(void)
{
    if (!g_vfsMutexInit)
    {
        InitializeMutex(&g_vfsMutex);
        g_vfsMutexInit = TRUE;
    }
    VFS_RescanAll();
    g_vfsInitialized = TRUE;
}

/**
 *  파일 시스템을 쓸 수 있는가
 *
 *  입력   : 없음
 *  반환   : BOOL - 준비되었으면 TRUE
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
BOOL VFS_IsInitialized(void)
{
    return g_vfsInitialized;
}

/**
 *  드라이브 목록이 바뀐 횟수
 *
 *  기능   : 값이 달라졌으면 목록을 다시 읽으면 된다
 *  입력   : 없음
 *  반환   : DWORD - 횟수
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → dm_scan() → VFS_GetGeneration()
 *  호출하는 곳 : dm_scan(), dm_task(), SMB_Tick(), fe_exec_context_item(), FileExplorerTask(), Notify_Task()
 */
DWORD VFS_GetGeneration(void)
{
    return g_vfsGeneration;
}

/**
 *  이 NTFS에서 Windows가 최대 절전이나 "빠른 시작"으로 쉬고 있는가
 *
 *  기능   : 그때 hiberfil.sys가 HIBR(또는 hibr)로 시작한다. 깨어난 뒤에는 다른 글자나 0으로 바뀐다
 *           Windows는 잠들기 전에 본 디스크의 내용을 기억하고 있으므로, 그 사이에 쓰면 깨어난 뒤 파일이 깨진다
 *  입력   : vol (NTFS_VOLUME*) - 막 연 NTFS
 *  반환   : BOOL - 쉬고 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → vfs_windows_sleeps()
 *  호출하는 곳 : VFS_RescanAll()
 *  호출하는 함수 : NTFS_ReadFileAt()
 */
static BOOL vfs_windows_sleeps(NTFS_VOLUME* vol)
{
    char head[4];
    QWORD got = 0;
    if (!NTFS_ReadFileAt(vol, "/hiberfil.sys", 0, head, 4, &got) || got != 4) return FALSE;
    // [비트] 비트 5(0x20)를 꺼서 대문자로 만든다
    for (int i = 0; i < 4; i++) head[i] &= ~0x20;
    return memcmp(head, "HIBR", 4) == 0;
}

/**
 *  드라이브마다 써도 되는지 정하기
 *
 *  기능   : Windows가 내장 디스크 하나에서 쉬고 있으면 내장 디스크 전체를 읽기 전용으로 한다. Windows는 모든 내장 디스크를 기억하기 때문이다
 *           USB 디스크와 JG OS가 부팅한 드라이브는 그대로 쓴다. 모든 드라이브가 읽기 전용인 디스크는 섹터 쓰기도 막는다
 *  입력   : 없음 (g_guard, g_volumes)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → vfs_apply_guard()
 *  호출하는 곳 : VFS_RescanAll(), VFS_SetGuard()
 *  호출하는 함수 : VFS_GetFileSize(), BlockDev_GetCount(), BlockDev_Get(), strncmp()
 */
static void vfs_apply_guard(void)
{
    BOOL sleeps = FALSE;
    for (int i = 0; i < g_volumeCount; i++)
        if (g_volumes[i].hibernated && g_volumes[i].info.bus != BLOCKDEV_BUS_USB) sleeps = TRUE;
    for (int i = 0; i < g_volumeCount; i++)
    {
        VFS_VOLUME_INFO* v = &g_volumes[i].info;
        BOOL usb = v->bus == BLOCKDEV_BUS_USB;
        v->readOnly = 0;
        if (v->fsType == VFS_FS_EXT) { v->readOnly = VFS_RO_FILESYSTEM; continue; }
        if (g_guard == VFS_GUARD_ALL && !usb) v->readOnly = VFS_RO_PROTECTED;
        else if (g_guard != VFS_GUARD_OFF && (usb ? g_volumes[i].hibernated : sleeps)) v->readOnly = VFS_RO_HIBERNATED;
        else continue;
        char kernel[] = "?:/EFI/JGOS/Kernel64.bin";
        kernel[0] = v->letter;
        if ((v->fsType == VFS_FS_FAT32 || v->fsType == VFS_FS_FAT16) && VFS_GetFileSize(kernel) > 0) v->readOnly = 0;
    }
    for (int d = 0; d < BlockDev_GetCount(); d++)
    {
        BLOCKDEV* dev = BlockDev_Get(d);
        BOOL any = FALSE, open = FALSE;
        for (int i = 0; dev && i < g_volumeCount; i++)
        {
            if (strncmp(g_volumes[i].info.devName, dev->name, sizeof(dev->name)) != 0) continue;
            any = TRUE;
            if (!g_volumes[i].info.readOnly) open = TRUE;
        }
        // 열지 못한 파티션(BitLocker 등)만 있는 디스크도 "모두 보호"에서는 막는다
        if (dev) dev->bReadOnly = any ? !open : g_guard == VFS_GUARD_ALL && dev->bus != BLOCKDEV_BUS_USB;
    }
}

/**
 *  내장 디스크를 보호하는 방법 바꾸기
 *
 *  입력   : mode (int) - VFS_GUARD_OFF, VFS_GUARD_AUTO, VFS_GUARD_ALL
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartGUITask → UserSettings_Load() → VFS_SetGuard()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_DiskGuard() → VFS_SetGuard()
 *  호출하는 곳 : UserSettings_Load(), w32_JG_DiskGuard()
 *  호출하는 함수 : vfs_lock(), vfs_apply_guard(), vfs_publish_volume_snapshot(), vfs_unlock(), DebugLog_Write(), Notify_Post()
 */
void VFS_SetGuard(int mode)
{
    int sleeps = 0;
    if (mode < VFS_GUARD_OFF || mode > VFS_GUARD_ALL) return;
    vfs_lock();
    g_guard = mode;
    vfs_apply_guard();
    for (int i = 0; i < g_volumeCount; i++)
        if (g_volumes[i].info.readOnly == VFS_RO_HIBERNATED) sleeps++;
    vfs_publish_volume_snapshot();
    vfs_unlock();
    DebugLog_Write("VFS", "disk guard=%d, volumes below a sleeping Windows=%d", mode, sleeps);
    if (sleeps)
        Notify_Post("Windows 디스크는 읽기 전용",
                    "Windows가 완전히 꺼지지 않았습니다. 파일 꺼내기는 됩니다.", "rescue.exe", 0);
}

/**
 *  이름이 디스크에 그대로 들어가는가 (잘린 이름으로 만들지 않게)
 *
 *  입력   : rel (const char*) - 드라이브 글자를 뺀 경로
 *  반환   : BOOL - 모든 이름이 255글자, VFS_MAX_NAME바이트 안이고 경로 전체도 VFS_MAX_PATH 안이면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CopyFileA() → VFS_CopyFile() → VFS_WriterOpen() → vfs_resolve_writable() → vfs_name_fits()
 *  호출하는 곳 : vfs_resolve_writable(), VFS_Rename()
 */
static BOOL vfs_name_fits(const char* rel)
{
    int bytes = 0, letters = 0, total = 0;
    for (; *rel; rel++, total++)
    {
        BYTE c = (BYTE)*rel;
        if (c == '/' || c == '\\') { bytes = letters = 0; continue; }
        bytes++;
        // [비트] 위 2비트가 10이면 글자의 이어지는 바이트다. 0xF0부터 시작하는 글자는 UTF-16에서 두 칸을 쓴다
        if ((c & 0xC0) != 0x80) letters += c >= 0xF0 ? 2 : 1;
        if (bytes >= VFS_MAX_NAME || letters > 255) return FALSE;
    }
    return total < VFS_MAX_PATH;
}

/**
 *  바꾸려는 드라이브 찾기. 읽기 전용이면 알리고 거절한다
 *
 *  입력   : path (const char*) - 경로
 *  출력   : rel (const char**) - 드라이브 글자를 뺀 경로
 *  반환   : VFS_VOLUME* - 써도 되는 드라이브. 없거나 읽기 전용이면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CopyFileA() → VFS_CopyFile() → VFS_WriterOpen() → vfs_resolve_writable()
 *  호출하는 곳 : VFS_WriterOpen(), VFS_UpdaterOpen(), VFS_DeleteFile(), VFS_CreateDir(), VFS_DeleteDir(), VFS_Rename()
 *  호출하는 함수 : vfs_resolve_volume(), GetTickCount(), DebugLog_Write(), Notify_Post(), sprintf()
 */
static VFS_VOLUME* vfs_resolve_writable(const char* path, const char** rel)
{
    static QWORD s_told = 0;
    VFS_VOLUME* vol = vfs_resolve_volume(path, rel);
    if (vol && !vfs_name_fits(*rel)) return NULL;
    if (!vol || !vol->info.readOnly) return vol;
    QWORD now = GetTickCount();
    if (vol->info.readOnly != VFS_RO_FILESYSTEM && (s_told == 0 || now - s_told > 15000))
    {
        char text[160];
        s_told = now;
        sprintf(text, "%c: 드라이브는 바꾸지 않았습니다. 누르면 이유가 나옵니다.", vol->info.letter);
        Notify_Post("읽기 전용 디스크", text, "rescue.exe", 0);
        DebugLog_Write("VFS", "%c: is read only (%d)", vol->info.letter, vol->info.readOnly);
    }
    return NULL;
}

/**
 *  디스크 하나의 상태와 파티션 얻기
 *
 *  입력   : index (int) - 디스크 번호 (0부터)
 *  출력   : out (VFS_DISK_INFO*) - 디스크의 상태. 열지 못한 파티션도 들어 있다
 *  반환   : BOOL - 그 번호의 디스크가 있으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetDisk() → VFS_GetDisk()
 *  호출하는 곳 : w32_JG_GetDisk()
 *  호출하는 함수 : vfs_lock(), BlockDev_Get(), DiskHealth_Read(), BlockDev_ScanPartitions(), BlockDev_Read(), vfs_unlock()
 */
BOOL VFS_GetDisk(int index, VFS_DISK_INFO* out)
{
    memset(out, 0, sizeof(*out));
    vfs_lock();
    BLOCKDEV* dev = index >= 0 && index < BlockDev_GetCount() ? BlockDev_Get(index) : NULL;
    if (dev)
    {
        PARTITION_INFO* parts = (PARTITION_INFO*)AllocateMemory(sizeof(PARTITION_INFO) * VFS_MAX_VOLUMES + 512);
        BYTE* boot = (BYTE*)(parts + VFS_MAX_VOLUMES);
        memcpy(out->name, dev->name, sizeof(out->name));
        memcpy(out->model, dev->model, sizeof(out->model));
        out->name[sizeof(out->name) - 1] = out->model[sizeof(out->model) - 1] = 0;
        sprintf(out->bus, "%s", BlockDev_BusName(dev->bus));
        out->sizeMB = dev->totalSectors / 2048;
        DiskHealth_Read(dev, &out->health);
        out->partCount = parts ? BlockDev_ScanPartitions(dev, parts, VFS_MAX_VOLUMES) : 0;
        for (int p = 0; p < out->partCount; p++)
        {
            VFS_PART* o = &out->parts[p];
            o->sizeMB = parts[p].sectorCount / 2048;
            for (int i = 0; i < g_volumeCount; i++)
            {
                const VFS_VOLUME_INFO* v = &g_volumes[i].info;
                if (v->startLBA != parts[p].startLBA || strncmp(v->devName, dev->name, sizeof(v->devName)) != 0) continue;
                o->letter = v->letter;
                o->readOnly = v->readOnly;
                sprintf(o->fs, "%s", v->fsTypeName);
            }
            // BitLocker로 잠근 파티션의 첫 섹터에는 파일 시스템 이름 대신 이 글자가 있다
            if (!o->letter && BlockDev_Read(dev, parts[p].startLBA, 1, boot) && memcmp(boot + 3, "-FVE-FS-", 8) == 0)
                sprintf(o->fs, "BitLocker");
        }
        FreeMemory(parts);
    }
    vfs_unlock();
    return dev != NULL;
}

/**
 *  모든 디스크를 다시 살펴 드라이브 만들기
 *
 *  기능   : 디스크마다 파티션을 읽고 NTFS → exFAT → FAT → ext 순서로 확인해 마운트한다.
 *           읽기만 되는 Linux 볼륨은 맨 뒤로 보내고, 첫 NTFS 볼륨을 맨 앞(C:, 기본 드라이브)에 둔 뒤 C:부터 차례로 글자를 붙인다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll()
 *  호출하는 곳 : VFS_Initialize(), VFS_AttachUSBDisk(), RescanDrives(), fe_refresh_volumes(), w32_JG_GetVolumes()
 *  호출하는 함수 : vfs_lock(), memset(), BlockDev_ScanAll(), BlockDev_GetCount(), BlockDev_Get(), BlockDev_ScanPartitions(), NTFS_Probe(), NTFS_Mount(), memcpy(), EXFAT_Probe() 외 9개
 */
void VFS_RescanAll(void)
{
    vfs_lock();

    g_volumeCount = 0;
    memset(g_volumes, 0, sizeof(g_volumes));

    BlockDev_ScanAll();
    int devCount = BlockDev_GetCount();
    int d;

    for (d = 0; d < devCount && g_volumeCount < VFS_MAX_VOLUMES; d++)
    {
        BLOCKDEV* dev = BlockDev_Get(d);
        if (!dev) continue;

        PARTITION_INFO parts[VFS_MAX_VOLUMES];
        int partCount = BlockDev_ScanPartitions(dev, parts, VFS_MAX_VOLUMES);
        int p;
        for (p = 0; p < partCount && g_volumeCount < VFS_MAX_VOLUMES; p++)
        {
            VFS_VOLUME* v = &g_volumes[g_volumeCount];
            memset(v, 0, sizeof(*v));

            BOOL mounted = FALSE;
            if (NTFS_Probe(dev, parts[p].startLBA))
            {
                if (NTFS_Mount(&v->fs.ntfs, dev, parts[p].startLBA, parts[p].sectorCount))
                {
                    v->info.fsType = VFS_FS_NTFS;
                    memcpy(v->info.label, v->fs.ntfs.label, sizeof(v->info.label));
                    v->hibernated = vfs_windows_sleeps(&v->fs.ntfs);
                    mounted = TRUE;
                }
            }
            else if (EXFAT_Probe(dev, parts[p].startLBA))
            {
                if (EXFAT_Mount(&v->fs.exfat, dev, parts[p].startLBA, parts[p].sectorCount))
                {
                    v->info.fsType = VFS_FS_EXFAT;
                    memcpy(v->info.label, v->fs.exfat.label, sizeof(v->info.label));
                    mounted = TRUE;
                }
            }
            else
            {
                BOOL isFAT32 = FALSE;
                if (FATVFS_Probe(dev, parts[p].startLBA, &isFAT32))
                {
                    if (FATVFS_Mount(&v->fs.fat, dev, parts[p].startLBA, parts[p].sectorCount))
                    {
                        v->info.fsType = v->fs.fat.isFAT32 ? VFS_FS_FAT32 : VFS_FS_FAT16;
                        memcpy(v->info.label, v->fs.fat.label, sizeof(v->info.label));
                        mounted = TRUE;
                    }
                }
                else if (EXT_Probe(dev, parts[p].startLBA) &&
                         EXT_Mount(&v->fs.ext, dev, parts[p].startLBA, parts[p].sectorCount))
                {
                    v->info.fsType = VFS_FS_EXT;
                    memcpy(v->info.label, v->fs.ext.label, sizeof(v->info.label));
                    mounted = TRUE;
                }
            }

            if (mounted)
            {
                v->info.fsTypeName = (v->info.fsType != VFS_FS_EXT) ? vfs_fstype_name(v->info.fsType)
                                     : (v->fs.ext.version == 4) ? "ext4" : (v->fs.ext.version == 3) ? "ext3" : "ext2";
                v->info.bus = dev->bus;
                v->usbDisk = (dev->bus == BLOCKDEV_BUS_USB || dev->bus == BLOCKDEV_BUS_DRIVER) ? dev->ctx : NULL;
                v->info.busName = BlockDev_BusName(dev->bus);
                memcpy(v->info.devName, dev->name, sizeof(v->info.devName));
                v->info.startLBA = parts[p].startLBA;
                v->info.sectorCount = parts[p].sectorCount;
                v->info.sizeMB = (parts[p].sectorCount * 512ULL) / (1024ULL * 1024ULL);
                g_volumeCount++;
            }
        }
    }

    // Linux volumes get the last letters: nothing can be saved there, and the other letters stay as they were
    int i, sorted;
    for (sorted = 0, i = 0; i < g_volumeCount; i++)
    {
        int k;
        if (g_volumes[i].info.fsType == VFS_FS_EXT) continue;
        if (i != sorted)
        {
            VFS_VOLUME tmp = g_volumes[i];
            for (k = i; k > sorted; k--) g_volumes[k] = g_volumes[k - 1];
            g_volumes[sorted] = tmp;
        }
        sorted++;
    }

    // Disks of driver files come after those: a new driver does not move the letters of the other disks
    int firstDriver = g_volumeCount;
    for (i = 0; i < firstDriver; )
    {
        int k;
        if (g_volumes[i].info.bus != BLOCKDEV_BUS_DRIVER) { i++; continue; }
        VFS_VOLUME tmp = g_volumes[i];
        for (k = i; k < g_volumeCount - 1; k++) g_volumes[k] = g_volumes[k + 1];
        g_volumes[g_volumeCount - 1] = tmp;
        firstDriver--;
    }

    // Prioritize first NTFS volume as default drive C: (system default filesystem = NTFS)
    int firstNtfs = -1;
    for (i = 0; i < firstDriver; i++)
    {
        if (g_volumes[i].info.fsType == VFS_FS_NTFS)
        {
            firstNtfs = i;
            break;
        }
    }

    if (firstNtfs > 0)
    {
        VFS_VOLUME tmp = g_volumes[firstNtfs];
        for (i = firstNtfs; i > 0; i--)
            g_volumes[i] = g_volumes[i - 1];
        g_volumes[0] = tmp;
    }

    for (i = 0; i < g_volumeCount; i++)
    {
        g_volumes[i].info.letter = (char)('C' + i);
        g_volumes[i].info.isSystemDefault = (i == 0);
    }

    g_defaultDrive = (g_volumeCount > 0) ? g_volumes[0].info.letter : 'C';
    vfs_apply_guard();
    vfs_publish_volume_snapshot();

    vfs_unlock();
}

/**
 *  빠진 USB 디스크의 드라이브를 목록에서 없애기
 *
 *  입력   : disk (disk_t*) - USB 디스크
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowUSBInfo() → VFS_EjectUSB() → vfs_remove_usb_volumes()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → hc_detachHubChildDevice() → usb_destroyDevice() → usb_destroyMSD() → VFS_DetachUSBDisk() → vfs_remove_usb_volumes()
 *  호출하는 곳 : VFS_DetachUSBDisk(), VFS_EjectUSB()
 *  호출하는 함수 : memset(), vfs_publish_volume_snapshot()
 */
static void vfs_remove_usb_volumes(disk_t* disk)
{
    int readIndex, writeIndex = 0;
    for (readIndex = 0; readIndex < g_volumeCount; readIndex++)
    {
        if (g_volumes[readIndex].usbDisk == disk) continue;
        if (readIndex != writeIndex) g_volumes[writeIndex] = g_volumes[readIndex];
        writeIndex++;
    }
    if (writeIndex == g_volumeCount) return;
    memset(&g_volumes[writeIndex], 0, (g_volumeCount - writeIndex) * sizeof(VFS_VOLUME));
    g_volumeCount = writeIndex;
    g_defaultDrive = writeIndex ? g_volumes[0].info.letter : 'C';
    if (writeIndex) g_volumes[0].info.isSystemDefault = TRUE;
    vfs_publish_volume_snapshot();
}

/**
 *  USB 디스크를 꽂았을 때 드라이브 만들기
 *
 *  입력   : disk (disk_t*) - USB 디스크
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupMSD() → VFS_AttachUSBDisk()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupMSD() → VFS_AttachUSBDisk()
 *  호출하는 곳 : usb_setupMSD()
 *  호출하는 함수 : vfs_lock(), deviceManager_attachDisk(), VFS_RescanAll(), vfs_unlock()
 */
void VFS_AttachUSBDisk(disk_t* disk)
{
    vfs_lock();
    deviceManager_attachDisk(disk);
    if (g_vfsInitialized) VFS_RescanAll();
    vfs_unlock();
}

/**
 *  USB 디스크가 빠졌을 때 드라이브 없애기
 *
 *  입력   : disk (disk_t*) - USB 디스크
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_detachHubChildDevice() → usb_destroyDevice() → usb_destroyMSD() → VFS_DetachUSBDisk()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → hc_detachHubChildDevice() → usb_destroyDevice() → usb_destroyMSD() → VFS_DetachUSBDisk()
 *  호출하는 곳 : usb_destroyMSD()
 *  호출하는 함수 : DebugLog_DetachUSBDisk(), vfs_lock(), deviceManager_destructDisk(), vfs_remove_usb_volumes(), vfs_unlock(), DebugLog_Write()
 */
void VFS_DetachUSBDisk(disk_t* disk)
{
    DebugLog_DetachUSBDisk(disk);
    vfs_lock();
    deviceManager_destructDisk(disk);
    vfs_remove_usb_volumes(disk);
    vfs_unlock();
    DebugLog_Write("VFS", "USB disk detached ptr=0x%Q vols=%d", (QWORD)disk, g_volumeCount);
}

/**
 *  드라이버 파일이 등록했던 디스크의 드라이브 없애기
 *
 *  입력   : disk (const void*) - 디스크 (BLOCKDEV.ctx)
 *  콜스택 : 드라이버(.sys) → dk_JgDiskUnregister() → VFS_DetachDriverDisk()
 *  호출하는 함수 : vfs_lock(), vfs_remove_usb_volumes(), BlockDev_DropCache(), vfs_unlock()
 */
void VFS_DetachDriverDisk(const void* disk)
{
    vfs_lock();
    vfs_remove_usb_volumes((disk_t*)disk);
    BlockDev_DropCache();
    vfs_unlock();
}

/**
 *  USB 디스크를 안전하게 빼기
 *
 *  기능   : 디스크 안의 캐시까지 저장하고 드라이브를 없앤다
 *  입력   : drive (char) - 드라이브 글자
 *  반환   : BOOL - 빼도 되면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowUSBInfo() → VFS_EjectUSB()
 *  호출하는 곳 : ShowUSBInfo(), fe_exec_context_item()
 *  호출하는 함수 : vfs_lock(), vfs_toupper(), DebugLog_DetachUSBDisk(), USB_MSD_Flush(), vfs_remove_usb_volumes(), vfs_unlock()
 */
BOOL VFS_EjectUSB(char drive)
{
    BOOL ok = FALSE;
    vfs_lock();
    for (int i = 0; i < g_volumeCount; i++)
    {
        disk_t* disk = g_volumes[i].usbDisk;
        if (g_volumes[i].info.letter != vfs_toupper(drive) || !disk || g_volumes[i].info.bus != BLOCKDEV_BUS_USB) continue;
        DebugLog_DetachUSBDisk(disk);
        if (USB_MSD_Flush(disk))
        {
            disk->ejected = true;
            vfs_remove_usb_volumes(disk);
            ok = TRUE;
        }
        break;
    }
    vfs_unlock();
    return ok;
}

/**
 *  드라이브 수
 *
 *  입력   : 없음
 *  반환   : int - 드라이브 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_SHGetFolderPathA() → VFS_GetVolumeCount()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_LaunchFile() → LaunchFileViewer() → (태스크) FileViewerTask() → VFS_GetVolumeCount()
 *  호출하는 곳 : FileViewerTask(), wow_read_system(), drive_mask(), h32_SHGetFolderPathA()
 */
int VFS_GetVolumeCount(void)
{
    return g_volumeCount;
}

/**
 *  몇 번째 드라이브의 정보 얻기
 *
 *  입력   : index (int) - 번호 (0부터)
 *  출력   : outInfo (VFS_VOLUME_INFO*) - 드라이브 정보
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_SHGetFolderPathA() → VFS_GetVolumeInfo()
 *  호출하는 곳 : wow_read_system(), drive_mask(), h32_SHGetFolderPathA()
 *  호출하는 함수 : vfs_lock(), vfs_unlock()
 */
BOOL VFS_GetVolumeInfo(int index, VFS_VOLUME_INFO* outInfo)
{
    if (!outInfo) return FALSE;
    vfs_lock();
    BOOL found = index >= 0 && index < g_volumeCount;
    if (found) *outInfo = g_volumes[index].info;
    vfs_unlock();
    return found;
}

/**
 *  기본 드라이브 글자
 *
 *  입력   : 없음
 *  반환   : char - 드라이브 글자
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → Win32_NormalizePath() → VFS_GetDefaultDriveLetter()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsListDirCmd() → VFS_GetDefaultDriveLetter()
 *  호출하는 곳 : VfsListDirCmd(), FileViewerTask(), Win32_NormalizePath()
 */
char VFS_GetDefaultDriveLetter(void)
{
    return g_defaultDrive;
}

/**
 *  경로가 있는 드라이브 찾기
 *
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *  출력   : outRelPath (const char**) - 드라이브 글자를 뺀 나머지 경로
 *  반환   : VFS_VOLUME* - 드라이브, 없으면 NULL
 *  주의   : 파일 시스템을 잠그고 불러야 한다
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSectorMap() → vfs_resolve_volume()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → vfs_resolve_volume()
 *  호출하는 곳 : VFS_GetSpace(), VFS_ListDir(), VFS_ReadFileAt(), VFS_WriterOpen(), VFS_UpdaterOpen(), VFS_Stat(), VFS_ListDirAll(), VFS_DeleteFile() 외 5곳
 *  호출하는 함수 : vfs_toupper()
 */
static VFS_VOLUME* vfs_resolve_volume(const char* path, const char** outRelPath)
{
    if (!path || g_volumeCount == 0)
        return NULL;

    char drive = g_defaultDrive;
    const char* rel = path;

    if (path[0] != '\0' && path[1] == ':')
    {
        drive = vfs_toupper(path[0]);
        rel = path + 2;
    }

    int i;
    for (i = 0; i < g_volumeCount; i++)
    {
        if (g_volumes[i].info.letter == drive)
        {
            *outRelPath = rel;
            return &g_volumes[i];
        }
    }
    return NULL;
}

/**
 *  비트맵에서 0인 비트 세기 (빈 클러스터의 수)
 *
 *  입력   : bits (const BYTE*) - 비트맵
 *           count (DWORD) - 비트 수
 *  반환   : DWORD - 0인 비트의 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetDiskFreeSpaceA() → VFS_GetSpace() → NTFS_GetFreeBytes() → VFS_CountClearBits()
 *  호출하는 곳 : EXFAT_GetFreeBytes(), NTFS_GetFreeBytes()
 */
DWORD VFS_CountClearBits(const BYTE* bits, DWORD count)
{
    static const BYTE clear[16] = {4, 3, 3, 2, 3, 2, 2, 1, 3, 2, 2, 1, 2, 1, 1, 0};
    DWORD i, n = 0;
    // [비트] 한 바이트를 4비트씩 나누어 표에서 0의 개수를 찾는다
    for (i = 0; i + 8 <= count; i += 8) n += clear[bits[i / 8] & 15] + clear[bits[i / 8] >> 4];
    // [비트] 남은 비트는 하나씩 확인한다. i & 7이 바이트 안의 자리다
    for (; i < count; i++) if (!(bits[i / 8] & (1U << (i & 7)))) n++;
    return n;
}

/**
 *  드라이브의 남은 공간과 전체 크기
 *
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *  출력   : outFree (QWORD*) - 남은 바이트 수
 *           outTotal (QWORD*) - 전체 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetDiskFreeSpaceA() → VFS_GetSpace()
 *  호출하는 곳 : w32_GetDiskFreeSpaceA(), w32_GetDiskFreeSpaceExA()
 *  호출하는 함수 : SMB_IsPath(), SMB_GetSpace(), vfs_lock(), vfs_resolve_volume(), NTFS_GetFreeBytes(), EXFAT_GetFreeBytes(), FATVFS_GetFreeBytes(), vfs_unlock()
 */
BOOL VFS_GetSpace(const char* path, QWORD* outFree, QWORD* outTotal)
{
    if (SMB_IsPath(path)) return SMB_GetSpace(path, outFree, outTotal);
    const char* rel = NULL;
    // [비트] 모든 비트가 1인 값은 "알 수 없음"을 뜻한다
    QWORD freeBytes = ~0ULL, total = 0;
    vfs_lock();
    VFS_VOLUME* vol = vfs_resolve_volume(path, &rel);
    if (vol)
    {
        switch (vol->info.fsType)
        {
            case VFS_FS_NTFS:
                freeBytes = NTFS_GetFreeBytes(&vol->fs.ntfs);
                total = vol->fs.ntfs.totalClusters * vol->fs.ntfs.clusterSize;
                break;
            case VFS_FS_EXFAT:
                freeBytes = EXFAT_GetFreeBytes(&vol->fs.exfat);
                total = (QWORD)vol->fs.exfat.clusterCount * vol->fs.exfat.clusterSize;
                break;
            case VFS_FS_FAT32:
            case VFS_FS_FAT16:
                freeBytes = FATVFS_GetFreeBytes(&vol->fs.fat);
                total = (QWORD)vol->fs.fat.totalClusters * vol->fs.fat.clusterSize;
                break;
            case VFS_FS_EXT:
                freeBytes = vol->fs.ext.freeBlocks * vol->fs.ext.blockSize;
                total = vol->fs.ext.blocksCount * vol->fs.ext.blockSize;
                break;
            default: break;
        }
    }
    vfs_unlock();
    // [비트] 읽지 못했으면 실패
    if (freeBytes == ~0ULL) return FALSE;
    *outFree = freeBytes;
    *outTotal = total;
    return TRUE;
}

/**
 *  날짜를 1970년부터 센 초로 바꾸기
 *
 *  기능   : 3월을 한 해의 시작으로 보면 윤일이 맨 끝에 와서 계산이 쉬워진다
 *  입력   : y (int) - 연도
 *           mo (int) - 월
 *           d (int) - 일
 *           h (int) - 시
 *           mi (int) - 분
 *           s (int) - 초
 *  반환   : QWORD - 초
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → FATVFS_CreateDir() → VFS_Now() → vfs_seconds()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → VFS_Now() → vfs_seconds()
 *  호출하는 곳 : VFS_Now(), VFS_FromDosTime()
 */
static QWORD vfs_seconds(int y, int mo, int d, int h, int mi, int s)
{
    if (mo <= 2) { y--; mo += 12; }
    QWORD days = 365ULL * y + y / 4 - y / 100 + y / 400 + (153 * (mo - 3) + 2) / 5 + d - 1 - 719468;
    return days * 86400 + h * 3600 + mi * 60 + s;
}

/**
 *  지금 시각 (1970년부터 센 초)
 *
 *  기능   : 시계 칩은 느려서 1분에 한 번만 읽고 그 사이는 틱으로 계산한다
 *  입력   : 없음
 *  반환   : QWORD - 초. 시계가 이상하면 2026-01-01 12:00
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → FATVFS_CreateDir() → VFS_Now()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → VFS_Now()
 *  호출하는 곳 : exfat_update_stream(), exfat_add_entry(), fat_add_entry(), FATVFS_WriteCommit(), FATVFS_CreateDir(), ntfs_dir_insert_entry(), ntfs_dir_update_or_remove(), ntfs_build_record() 외 2곳
 *  호출하는 함수 : GetTickCount(), ReadRTCTime(), ReadRTCDate(), vfs_seconds()
 */
QWORD VFS_Now(void)
{
    static QWORD base = 0, baseTick = 0;
    QWORD tick = GetTickCount();
    if (base == 0 || tick - baseTick >= 60000)
    {
        WORD y = 0; BYTE mo = 0, d = 0, dow, h = 0, mi = 0, s = 0, s2 = 0;
        int i;
        for (i = 0; i < 4; i++)     // again when it changed in between
        {
            ReadRTCTime(&h, &mi, &s);
            ReadRTCDate(&y, &mo, &d, &dow);
            ReadRTCTime(&h, &mi, &s2);
            if (s == s2) break;
        }
        if (y >= 2020 && y < 2100 && mo >= 1 && mo <= 12 && d >= 1 && d <= 31 && h < 24 && mi < 60 && s2 < 60)
        {
            base = vfs_seconds(y, mo, d, h, mi, s2);
            baseTick = tick;
        }
        else if (base == 0)
            return vfs_seconds(2026, 1, 1, 12, 0, 0);
    }
    return base + (tick - baseTick) / 1000;
}

/**
 *  FAT의 날짜를 초로 바꾸기
 *
 *  입력   : t (DWORD) - 위 16비트 = 날짜, 아래 16비트 = 시각
 *  반환   : QWORD - 초, 날짜가 올바르지 않으면 0
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSize() → VFS_Stat() → EXFAT_Stat() → VFS_FromDosTime()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_GetFileSize() → VFS_Stat() → EXFAT_Stat() → VFS_FromDosTime()
 *  호출하는 곳 : exfat_scan_dir(), EXFAT_Stat(), fat_scan_dir(), FATVFS_Stat()
 *  호출하는 함수 : vfs_seconds()
 */
QWORD VFS_FromDosTime(DWORD t)
{
    // [비트] 비트 24~21 = 월, 비트 20~16 = 일
    int mo = (t >> 21) & 15, d = (t >> 16) & 31;
    if (mo < 1 || mo > 12 || d < 1) return 0;
    // [비트] 비트 31~25 = 1980년부터의 연도, 15~11 = 시, 10~5 = 분, 4~0 = 초 / 2
    return vfs_seconds(1980 + (int)(t >> 25), mo, d, (t >> 11) & 31, (t >> 5) & 63, (t & 31) * 2);
}

/**
 *  초를 FAT의 날짜로 바꾸기
 *
 *  입력   : sec (QWORD) - 1970년부터 센 초 (PC 시계의 시각)
 *  반환   : DWORD - FAT의 날짜와 시각
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → FATVFS_CreateDir() → VFS_ToDosTime()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → FATVFS_WriteCommit() → VFS_ToDosTime()
 *  호출하는 곳 : exfat_update_stream(), exfat_add_entry(), fat_add_entry(), FATVFS_WriteCommit(), FATVFS_CreateDir()
 */
DWORD VFS_ToDosTime(QWORD sec)
{
    QWORD z = sec / 86400 + 719468;
    DWORD era = (DWORD)(z / 146097), doe = (DWORD)(z % 146097);
    DWORD yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    DWORD mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, mo = mp < 10 ? mp + 3 : mp - 9;
    DWORD y = yoe + era * 400 + (mo <= 2 ? 1 : 0), rest = (DWORD)(sec % 86400);
    // [비트] FAT가 나타낼 수 없는 해면 1980년 1월 1일로 한다
    if (y < 1980 || y > 2107) return (1U << 21) | (1U << 16);
    // [비트] 연도, 월, 일, 시, 분, 초/2를 제자리로 밀어 합친다
    return ((y - 1980) << 25) | (mo << 21) | (d << 16) | ((rest / 3600) << 11) | ((rest / 60 % 60) << 5) | (rest % 60 / 2);
}

/**
 *  NTFS의 시각을 초로 바꾸기
 *
 *  입력   : t (QWORD) - 1601년부터 100ns 단위로 센 시각 (UTC)
 *  반환   : QWORD - 초 (한국 시각), 1970년보다 앞이면 0
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSize() → VFS_Stat() → NTFS_Stat() → VFS_FromNtTime()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_GetFileSize() → VFS_Stat() → NTFS_Stat() → VFS_FromNtTime()
 *  호출하는 곳 : ntfs_scan_node(), NTFS_Stat(), smb_create(), op_list()
 */
QWORD VFS_FromNtTime(QWORD t)
{
    QWORD sec = t / 10000000ULL + VFS_UTC_OFFSET;
    return sec > VFS_NT_EPOCH ? sec - VFS_NT_EPOCH : 0;
}

/**
 *  초를 NTFS의 시각으로 바꾸기
 *
 *  입력   : sec (QWORD) - 1970년부터 센 초 (PC 시계의 시각)
 *  반환   : QWORD - 1601년부터 100ns 단위로 센 시각 (UTC)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FindFirstFileA() → w32_fill_find_data() → VFS_ToNtTime()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → VFS_ToNtTime()
 *  호출하는 곳 : ntfs_dir_insert_entry(), ntfs_dir_update_or_remove(), ntfs_build_record(), NTFS_WriteCommit(), smb_ntlm_answer(), w32_fill_find_data()
 */
QWORD VFS_ToNtTime(QWORD sec) { return (sec + VFS_NT_EPOCH - VFS_UTC_OFFSET) * 10000000ULL; }

/**
 *  폴더 안의 파일 목록 읽기
 *
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *           maxEntries (int) - entries의 칸 수
 *  출력   : entries (VFS_DIRENTRY*) - 파일 목록
 *  반환   : int - 파일 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ListDir() → VFS_ListDir()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsListDirCmd() → VFS_ListDirAll() → VFS_ListDir()
 *  호출하는 곳 : VFS_ListDirAll(), dm_load_folder(), FileViewerTask(), w32_JG_ListDir()
 *  호출하는 함수 : SMB_IsPath(), SMB_ListDir(), DebugLog_SetStage(), GetTickCount(), vfs_lock(), vfs_resolve_volume(), NTFS_ListDir(), EXFAT_ListDir(), EXT_ListDir(), FATVFS_ListDir() 외 2개
 */
int VFS_ListDir(const char* path, VFS_DIRENTRY* entries, int maxEntries)
{
    if (SMB_IsPath(path)) return SMB_ListDir(path, entries, maxEntries);
    const char* safePath = path ? path : "";
    DebugLog_SetStage("VFS_ListDir:lock", safePath);
    QWORD t0 = GetTickCount();
    vfs_lock();
    const char* rel = NULL;
    VFS_VOLUME* vol = vfs_resolve_volume(safePath, &rel);
    int res = -1;
    if (vol)
    {
        DebugLog_SetStage("VFS_ListDir:fs", safePath);
        switch (vol->info.fsType)
        {
            case VFS_FS_NTFS:
                res = NTFS_ListDir(&vol->fs.ntfs, rel, entries, maxEntries);
                break;
            case VFS_FS_EXFAT:
                res = EXFAT_ListDir(&vol->fs.exfat, rel, entries, maxEntries);
                break;
            case VFS_FS_EXT:
                res = EXT_ListDir(&vol->fs.ext, rel, entries, maxEntries);
                break;
            case VFS_FS_FAT32:
            case VFS_FS_FAT16:
                res = FATVFS_ListDir(&vol->fs.fat, rel, entries, maxEntries);
                break;
            default:
                res = -1;
                break;
        }
    }
    else
    {
        DebugLog_Write("VFS", "ListDir volume not found path='%s' volCount=%d", safePath, g_volumeCount);
    }
    vfs_unlock();
    QWORD elapsed = GetTickCount() - t0;
    if (res < 0 || elapsed >= 150)
    {
        DebugLog_Write("VFS", "ListDir path='%s' fs=%s bus=%s res=%d dt=%lums",
                       safePath,
                       vol ? vol->info.fsTypeName : "NONE",
                       vol ? vol->info.busName : "NONE",
                       res, elapsed);
    }
    DebugLog_SetStage("VFS_ListDir:done", safePath);
    return res;
}

/**
 *  파일의 중간부터 읽기
 *
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *           offset (QWORD) - 읽기 시작할 위치
 *           maxLen (QWORD) - 읽을 바이트 수
 *           outBytesRead (QWORD*) - 실제로 읽은 바이트 수
 *  출력   : buf (void*) - 읽은 데이터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileVersionInfoSizeA() → ver_load() → VFS_ReadFileAt()
 *  호출하는 곳 : VFS_ReadFile(), vfs_copy_file_progress(), w32_CreateFileA(), w32_stream_read(), w32_GetFileAttributesA(), w32_GetFileAttributesExW(), ver_load()
 *  호출하는 함수 : SMB_IsPath(), strlen(), SMB_ReadFileAt(), vfs_lock(), vfs_resolve_volume(), NTFS_ReadFileAt(), EXFAT_ReadFileAt(), EXT_ReadFileAt(), FATVFS_ReadFileAt(), vfs_unlock()
 */
BOOL VFS_ReadFileAt(const char* path, QWORD offset, void* buf, QWORD maxLen, QWORD* outBytesRead)
{
    if (SMB_IsPath(path)) return strlen(path) < VFS_MAX_PATH && SMB_ReadFileAt(path, offset, buf, maxLen, outBytesRead);
    vfs_lock();
    const char* rel = NULL;
    VFS_VOLUME* vol = vfs_resolve_volume(path, &rel);
    BOOL ok = FALSE;
    if (vol)
    {
        switch (vol->info.fsType)
        {
            case VFS_FS_NTFS:
                ok = NTFS_ReadFileAt(&vol->fs.ntfs, rel, offset, buf, maxLen, outBytesRead);
                break;
            case VFS_FS_EXFAT:
                ok = EXFAT_ReadFileAt(&vol->fs.exfat, rel, offset, buf, maxLen, outBytesRead);
                break;
            case VFS_FS_EXT:
                ok = EXT_ReadFileAt(&vol->fs.ext, rel, offset, buf, maxLen, outBytesRead);
                break;
            case VFS_FS_FAT32:
            case VFS_FS_FAT16:
                ok = FATVFS_ReadFileAt(&vol->fs.fat, rel, offset, buf, maxLen, outBytesRead);
                break;
            default:
                ok = FALSE;
                break;
        }
    }
    vfs_unlock();
    return ok;
}

/**
 *  파일을 처음부터 읽기
 *
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *           maxLen (QWORD) - buf의 크기
 *           outBytesRead (QWORD*) - 실제로 읽은 바이트 수
 *  출력   : buf (void*) - 읽은 데이터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFile()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetPrivateProfileStringA() → ini_load() → VFS_ReadFile()
 *  호출하는 곳 : vfs_create_new(), LoadPairs(), ReadFirmware(), VfsReadFileCmd(), DriverKernel_Load(), dm_read_file(), SMB_LoadSaved(), fv_reload() 외 9곳
 *  호출하는 함수 : VFS_ReadFileAt()
 */
BOOL VFS_ReadFile(const char* path, void* buf, QWORD maxLen, QWORD* outBytesRead)
{
    return VFS_ReadFileAt(path, 0, buf, maxLen, outBytesRead);
}

// =============================================================================
// Writing a file in pieces. The volume is locked only during each step, and looked up again every time,
// because a disk can be removed in between.
// =============================================================================
/**
 *  쓰는 중인 파일의 드라이브 다시 찾기
 *
 *  기능   : 단계마다 잠금을 풀기 때문에 그 사이에 디스크가 빠졌을 수 있다
 *  입력   : w (const VFS_WRITER*) - 쓰는 중인 파일의 상태
 *  반환   : VFS_VOLUME* - 드라이브, 없어졌으면 NULL
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterWrite() → vfs_writer_volume()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_WriteFile() → VFS_UpdaterWriteAt() → vfs_updater_begin() → vfs_writer_volume()
 *  호출하는 곳 : VFS_WriterWrite(), VFS_WriterAbort(), VFS_WriterClose(), vfs_updater_begin()
 *  호출하는 함수 : strncmp()
 */
static VFS_VOLUME* vfs_writer_volume(const VFS_WRITER* w)
{
    int i;
    for (i = 0; i < g_volumeCount; i++)
    {
        const VFS_VOLUME_INFO* vi = &g_volumes[i].info;
        if (vi->fsType == w->fsType && vi->startLBA == w->startLBA && vi->sectorCount == w->sectorCount &&
            g_volumes[i].usbDisk == w->disk && strncmp(vi->devName, w->devName, sizeof(vi->devName)) == 0)
            return &g_volumes[i];
    }
    return NULL;
}

/**
 *  공유 폴더에 쓸 임시 파일 이름 만들기
 *
 *  기능   : 다 쓴 다음에 진짜 이름으로 바꾼다
 *  입력   : w (const VFS_WRITER*) - 쓰는 중인 파일의 상태
 *  출력   : temp (char*) - 임시 파일의 경로
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterWrite() → vfs_smb_temp()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterWrite() → vfs_smb_temp()
 *  호출하는 곳 : vfs_smb_open(), VFS_WriterWrite(), VFS_WriterAbort(), VFS_WriterClose()
 *  호출하는 함수 : memcpy(), sprintf()
 */
static void vfs_smb_temp(const VFS_WRITER* w, char* temp)
{
    int i, name = 0;
    for (i = 0; w->rel[i]; i++) if (w->rel[i] == '/' || w->rel[i] == '\\' || w->rel[i] == ':') name = i + 1;
    memcpy(temp, w->rel, name);
    sprintf(temp + name, "~jg%x.tmp", w->job.seq);
}

/**
 *  공유 폴더에 파일 쓰기 시작
 *
 *  입력   : w (VFS_WRITER*) - 쓰는 중인 파일의 상태
 *           path (const char*) - 경로 ("C:/폴더/파일")
 *           len (QWORD) - 파일 크기
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterOpen() → vfs_smb_open()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterOpen() → vfs_smb_open()
 *  호출하는 곳 : VFS_WriterOpen()
 *  호출하는 함수 : memcpy(), strlen(), GetTickCount(), vfs_smb_temp(), SMB_WriteAt()
 */
static BOOL vfs_smb_open(VFS_WRITER* w, const char* path, QWORD len)
{
    static volatile DWORD number = 0;
    char temp[VFS_MAX_PATH + 24];
    memcpy(w->rel, path, strlen(path) + 1);
    w->fsType = VFS_FS_SMB;
    w->job.len = len;
    // [비트] 아래 4비트에 순번을 넣어 같은 시각에 만든 임시 이름이 겹치지 않게 한다
    w->job.seq = (DWORD)GetTickCount() * 16 + (number++ & 15);
    vfs_smb_temp(w, temp);
    w->open = strlen(temp) < VFS_MAX_PATH && SMB_WriteAt(temp, 0, NULL, 0, TRUE);
    return w->open;
}

/**
 *  파일을 나누어 쓰기 시작
 *
 *  기능   : 공간을 먼저 예약한다. 아직 폴더에는 보이지 않는다
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *           len (QWORD) - 파일의 전체 크기
 *  출력   : w (VFS_WRITER*) - 쓰기 상태
 *  반환   : BOOL - 성공하면 TRUE, 공간이 모자라면 FALSE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterOpen()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterOpen()
 *  호출하는 곳 : VFS_ReserveFile(), VFS_WriteFile(), vfs_copy_file_progress()
 *  호출하는 함수 : memset(), strlen(), SMB_IsPath(), vfs_smb_open(), vfs_lock(), vfs_resolve_volume(), memcpy(), NTFS_WriteBegin(), EXFAT_WriteBegin(), FATVFS_WriteBegin(), vfs_unlock()
 */
BOOL VFS_WriterOpen(VFS_WRITER* w, const char* path, QWORD len)
{
    memset(w, 0, sizeof(*w));
    if (!path || strlen(path) >= VFS_MAX_PATH) return FALSE;
    if (SMB_IsPath(path)) return vfs_smb_open(w, path, len);
    vfs_lock();
    const char* rel = NULL;
    VFS_VOLUME* vol = vfs_resolve_writable(path, &rel);
    BOOL ok = FALSE;
    if (vol)
    {
        memcpy(w->rel, rel, strlen(rel) + 1);
        memcpy(w->devName, vol->info.devName, sizeof(w->devName));
        w->fsType = vol->info.fsType;
        w->startLBA = vol->info.startLBA;
        w->sectorCount = vol->info.sectorCount;
        w->disk = vol->usbDisk;
        switch (vol->info.fsType)
        {
            case VFS_FS_NTFS:  ok = NTFS_WriteBegin(&vol->fs.ntfs, len, &w->job); break;
            case VFS_FS_EXFAT: ok = EXFAT_WriteBegin(&vol->fs.exfat, len, &w->job); break;
            case VFS_FS_FAT32:
            case VFS_FS_FAT16: ok = FATVFS_WriteBegin(&vol->fs.fat, len, &w->job); break;
            default: break;
        }
    }
    w->open = ok;
    vfs_unlock();
    return ok;
}

/**
 *  이어서 쓰기
 *
 *  기능   : 마지막 조각이 아니면 4096의 배수여야 한다
 *  입력   : w (VFS_WRITER*) - 쓰는 중인 파일의 상태
 *           buf (const void*) - 쓸 데이터
 *           len (QWORD) - 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterWrite()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterWrite()
 *  호출하는 곳 : VFS_WriteFile(), vfs_copy_file_progress()
 *  호출하는 함수 : vfs_smb_temp(), SMB_WriteAt(), vfs_lock(), vfs_writer_volume(), NTFS_WriteChunk(), EXFAT_WriteChunk(), FATVFS_WriteChunk(), vfs_unlock()
 */
BOOL VFS_WriterWrite(VFS_WRITER* w, const void* buf, QWORD len)
{
    if (w->fsType == VFS_FS_SMB)
    {
        char temp[VFS_MAX_PATH + 24];
        vfs_smb_temp(w, temp);
        if (!w->open || (len && !SMB_WriteAt(temp, w->pos, buf, len, FALSE))) return FALSE;
        w->pos += len;
        return TRUE;
    }
    vfs_lock();
    VFS_VOLUME* vol = w->open ? vfs_writer_volume(w) : NULL;
    BOOL ok = FALSE;
    if (len == 0) ok = TRUE;
    else if (vol)
    {
        switch (vol->info.fsType)
        {
            case VFS_FS_NTFS:  ok = NTFS_WriteChunk(&vol->fs.ntfs, &w->job, w->pos, buf, len); break;
            case VFS_FS_EXFAT: ok = EXFAT_WriteChunk(&vol->fs.exfat, &w->job, w->pos, buf, len); break;
            case VFS_FS_FAT32:
            case VFS_FS_FAT16:
                ok = len <= 0xFFFFFFFFULL && FATVFS_WriteChunk(&vol->fs.fat, &w->job, w->pos, buf, (DWORD)len);
                break;
            default: break;
        }
    }
    if (ok) w->pos += len;
    vfs_unlock();
    return ok;
}

/**
 *  쓰기를 그만두고 예약한 공간 돌려주기
 *
 *  입력   : w (VFS_WRITER*) - 쓰는 중인 파일의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterAbort()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterAbort()
 *  호출하는 곳 : VFS_WriterClose(), VFS_WriteFile(), vfs_copy_file_progress()
 *  호출하는 함수 : vfs_smb_temp(), SMB_Delete(), vfs_lock(), vfs_writer_volume(), NTFS_WriteAbort(), EXFAT_WriteAbort(), FATVFS_WriteAbort(), FreeMemory(), vfs_unlock()
 */
void VFS_WriterAbort(VFS_WRITER* w)
{
    if (w->fsType == VFS_FS_SMB)
    {
        char temp[VFS_MAX_PATH + 24];
        vfs_smb_temp(w, temp);
        if (w->open) SMB_Delete(temp, FALSE);
        w->open = FALSE;
        return;
    }
    vfs_lock();
    VFS_VOLUME* vol = w->open ? vfs_writer_volume(w) : NULL;
    if (vol)
    {
        switch (vol->info.fsType)
        {
            case VFS_FS_NTFS:  NTFS_WriteAbort(&vol->fs.ntfs, &w->job); break;
            case VFS_FS_EXFAT: EXFAT_WriteAbort(&vol->fs.exfat, &w->job); break;
            case VFS_FS_FAT32:
            case VFS_FS_FAT16: FATVFS_WriteAbort(&vol->fs.fat, &w->job); break;
            default: break;
        }
    }
    else if (w->job.map) FreeMemory(w->job.map);
    w->job.map = NULL;
    w->open = FALSE;
    vfs_unlock();
}

// The driver manager looks at new driver files by itself
static volatile DWORD g_driverFolderChanges = 0;

/**
 *  드라이버 폴더(WinApps/Drivers)의 파일이 바뀐 횟수
 *
 *  기능   : 드라이버 관리자가 이 값으로 새 드라이버 파일을 알아챈다
 *  입력   : 없음
 *  반환   : DWORD - 횟수
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (태스크) dm_task() → VFS_GetDriverFolderChanges()
 *  호출하는 곳 : dm_task()
 */
DWORD VFS_GetDriverFolderChanges(void) { return g_driverFolderChanges; }

/**
 *  드라이버 폴더 안의 경로인가
 *
 *  입력   : rel (const char*) - 드라이브 글자를 뺀 경로
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp() → VFS_Rename() → vfs_in_driver_folder()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → vfs_in_driver_folder()
 *  호출하는 곳 : VFS_WriterClose(), VFS_Rename()
 */
static BOOL vfs_in_driver_folder(const char* rel)
{
    static const char folder[] = "winapps/drivers/";
    while (*rel == '/' || *rel == '\\') rel++;
    for (int i = 0; folder[i]; i++)
    {
        char c = (rel[i] == '\\') ? '/' : rel[i];
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (c != folder[i]) return FALSE;
    }
    return TRUE;
}

/**
 *  쓰기를 마치고 파일을 폴더에 등록하기
 *
 *  기능   : 정해진 크기만큼 모두 썼을 때만 등록한다. 같은 이름의 파일이 있으면 바꾼다
 *  입력   : w (VFS_WRITER*) - 쓰는 중인 파일의 상태
 *  반환   : BOOL - 성공하면 TRUE. 실패하면 아무것도 남기지 않는다
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterClose()
 *  호출하는 곳 : VFS_ReserveFile(), VFS_WriteFile(), vfs_copy_file_progress()
 *  호출하는 함수 : vfs_smb_temp(), SMB_Rename(), VFS_WriterAbort(), vfs_lock(), vfs_writer_volume(), NTFS_WriteCommit(), EXFAT_WriteCommit(), FATVFS_WriteCommit(), vfs_in_driver_folder(), vfs_unlock()
 */
BOOL VFS_WriterClose(VFS_WRITER* w)
{
    if (w->fsType == VFS_FS_SMB)
    {
        char temp[VFS_MAX_PATH + 24];
        vfs_smb_temp(w, temp);
        BOOL done = w->open && w->pos == w->job.len && SMB_Rename(temp, w->rel, TRUE);
        if (done) w->open = FALSE;
        else VFS_WriterAbort(w);
        return done;
    }
    vfs_lock();
    VFS_VOLUME* vol = (w->open && w->pos == w->job.len) ? vfs_writer_volume(w) : NULL;
    BOOL ok = FALSE;
    if (vol)
    {
        switch (vol->info.fsType)
        {
            case VFS_FS_NTFS:  ok = NTFS_WriteCommit(&vol->fs.ntfs, w->rel, &w->job); break;
            case VFS_FS_EXFAT: ok = EXFAT_WriteCommit(&vol->fs.exfat, w->rel, &w->job); break;
            case VFS_FS_FAT32:
            case VFS_FS_FAT16: ok = FATVFS_WriteCommit(&vol->fs.fat, w->rel, &w->job); break;
            default: break;
        }
    }
    if (ok)
    {
        w->open = FALSE;
        if (vfs_in_driver_folder(w->rel)) g_driverFolderChanges++;
    }
    else VFS_WriterAbort(w);
    vfs_unlock();
    return ok;
}

// =============================================================================
// Writing into the middle of a file that exists already
// =============================================================================
/**
 *  정해진 크기의 파일 미리 만들기 (내려받기용)
 *
 *  기능   : 내용은 쓰기 전까지 정해지지 않는다
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *           len (QWORD) - 파일 크기
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ReserveFile() → VFS_ReserveFile()
 *  호출하는 곳 : w32_JG_ReserveFile()
 *  호출하는 함수 : SMB_IsPath(), SMB_WriteAt(), SMB_SetSize(), vfs_lock(), VFS_WriterOpen(), VFS_WriterClose(), vfs_unlock()
 */
BOOL VFS_ReserveFile(const char* path, QWORD len)
{
    VFS_WRITER w;
    if (SMB_IsPath(path)) return SMB_WriteAt(path, 0, NULL, 0, TRUE) && SMB_SetSize(path, len);
    vfs_lock();
    BOOL ok = len > 65536 && VFS_WriterOpen(&w, path, len);
    if (ok)
    {
        w.pos = len;    // the space is there, that is all that was asked for
        ok = VFS_WriterClose(&w);
    }
    vfs_unlock();
    return ok;
}

/**
 *  고칠 파일을 다시 찾기
 *
 *  기능   : 쓰는 사이에 파일이 지워지거나 바뀔 수 있어 쓸 때마다 확인한다
 *  입력   : w (VFS_WRITER*) - 쓰는 중인 파일의 상태
 *  반환   : VFS_VOLUME* - 드라이브, 파일이 없어졌으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WriteFile() → VFS_UpdaterWriteAt() → vfs_updater_begin()
 *  호출하는 곳 : VFS_UpdaterOpen(), VFS_UpdaterWriteAt()
 *  호출하는 함수 : vfs_writer_volume(), NTFS_UpdateBegin(), EXFAT_UpdateBegin(), FATVFS_UpdateBegin()
 */
static VFS_VOLUME* vfs_updater_begin(VFS_WRITER* w)
{
    VFS_VOLUME* vol = w->open ? vfs_writer_volume(w) : NULL;
    BOOL ok = FALSE;
    if (vol)
    {
        switch (vol->info.fsType)
        {
            case VFS_FS_NTFS:  ok = NTFS_UpdateBegin(&vol->fs.ntfs, w->rel, &w->job); break;
            case VFS_FS_EXFAT: ok = EXFAT_UpdateBegin(&vol->fs.exfat, w->rel, &w->job); break;
            case VFS_FS_FAT32:
            case VFS_FS_FAT16: ok = FATVFS_UpdateBegin(&vol->fs.fat, w->rel, &w->job); break;
            default: break;
        }
    }
    return ok ? vol : NULL;
}

/**
 *  이미 있는 파일의 중간에 쓰기 시작
 *
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *  출력   : w (VFS_WRITER*) - 쓰기 상태
 *  반환   : BOOL - 파일이 있으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_OpenUpdate() → VFS_UpdaterOpen()
 *  호출하는 곳 : w32_JG_OpenUpdate()
 *  호출하는 함수 : memset(), strlen(), SMB_IsPath(), memcpy(), VFS_Stat(), vfs_lock(), vfs_resolve_volume(), vfs_updater_begin(), VFS_UpdaterClose(), vfs_unlock()
 */
BOOL VFS_UpdaterOpen(VFS_WRITER* w, const char* path)
{
    memset(w, 0, sizeof(*w));
    if (!path || strlen(path) >= VFS_MAX_PATH) return FALSE;
    if (SMB_IsPath(path))
    {
        VFS_DIRENTRY st;
        memcpy(w->rel, path, strlen(path) + 1);
        w->fsType = VFS_FS_SMB;
        w->open = VFS_Stat(path, &st) && !st.isDir;
        w->job.len = w->open ? st.size : 0;
        return w->open;
    }
    vfs_lock();
    const char* rel = NULL;
    VFS_VOLUME* vol = vfs_resolve_writable(path, &rel);
    if (vol)
    {
        memcpy(w->rel, rel, strlen(rel) + 1);
        memcpy(w->devName, vol->info.devName, sizeof(w->devName));
        w->fsType = vol->info.fsType;
        w->startLBA = vol->info.startLBA;
        w->sectorCount = vol->info.sectorCount;
        w->disk = vol->usbDisk;
        w->open = TRUE;
        if (!vfs_updater_begin(w)) VFS_UpdaterClose(w);
    }
    BOOL ok = w->open;
    vfs_unlock();
    return ok;
}

/**
 *  중간에 쓰기 끝
 *
 *  입력   : w (VFS_WRITER*) - 쓰는 중인 파일의 상태
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_UpdaterClose()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_RedirectToCrashExit() → (콜백) Win32_CrashExitThunk() → Win32_CleanupProcess() → win32_free_process() → VFS_UpdaterClose()
 *  호출하는 곳 : VFS_UpdaterOpen(), win32_free_process(), w32_CloseHandle(), w32_JG_OpenUpdate()
 *  호출하는 함수 : FreeMemory()
 */
void VFS_UpdaterClose(VFS_WRITER* w)
{
    if (w->job.map) FreeMemory(w->job.map);
    w->job.map = NULL;
    w->open = FALSE;
}

/**
 *  파일 시스템에 맞는 함수로 한 조각 쓰기
 *
 *  입력   : w (VFS_WRITER*) - 쓰는 중인 파일의 상태
 *           vol (VFS_VOLUME*) - 드라이브
 *           offset (QWORD) - 파일 안의 위치
 *           buf (const void*) - 쓸 데이터
 *           len (DWORD) - 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WriteFile() → VFS_UpdaterWriteAt() → vfs_updater_chunk()
 *  호출하는 곳 : VFS_UpdaterWriteAt()
 *  호출하는 함수 : NTFS_WriteChunk(), EXFAT_WriteChunk(), FATVFS_WriteChunk()
 */
static BOOL vfs_updater_chunk(VFS_WRITER* w, VFS_VOLUME* vol, QWORD offset, const void* buf, DWORD len)
{
    switch (vol->info.fsType)
    {
        case VFS_FS_NTFS:  return NTFS_WriteChunk(&vol->fs.ntfs, &w->job, offset, buf, len);
        case VFS_FS_EXFAT: return EXFAT_WriteChunk(&vol->fs.exfat, &w->job, offset, buf, len);
        case VFS_FS_FAT32:
        case VFS_FS_FAT16: return FATVFS_WriteChunk(&vol->fs.fat, &w->job, offset, buf, len);
        default: return FALSE;
    }
}

/**
 *  파일의 원하는 위치에 쓰기
 *
 *  기능   : 크기는 바뀌지 않는다. 4096의 배수가 아닌 앞뒤 부분은 원래 내용을 읽어 합친 뒤 쓴다
 *  입력   : w (VFS_WRITER*) - 쓰는 중인 파일의 상태
 *           offset (QWORD) - 파일 안의 위치
 *           buf (const void*) - 쓸 데이터
 *           len (QWORD) - 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WriteFile() → VFS_UpdaterWriteAt()
 *  호출하는 곳 : w32_WriteFile()
 *  호출하는 함수 : SMB_WriteAt(), vfs_lock(), vfs_updater_begin(), vfs_updater_chunk(), AllocateMemory(), NTFS_ReadFileAt(), EXFAT_ReadFileAt(), FATVFS_ReadFileAt(), memcpy(), FreeMemory(), vfs_unlock()
 */
BOOL VFS_UpdaterWriteAt(VFS_WRITER* w, QWORD offset, const void* buf, QWORD len)
{
    if (w->fsType == VFS_FS_SMB)
        return w->open && offset <= w->job.len && len <= w->job.len - offset && SMB_WriteAt(w->rel, offset, buf, len, FALSE);
    const DWORD block = 4096;       // no sector is larger
    const BYTE* in = (const BYTE*)buf;
    BYTE* edge = NULL;
    if (len == 0) return TRUE;
    vfs_lock();
    VFS_VOLUME* vol = vfs_updater_begin(w);
    BOOL ok = vol && offset < w->job.len && len <= w->job.len - offset;
    while (ok && len > 0)
    {
        DWORD in4 = (DWORD)(offset % block);
        QWORD start = offset - in4;
        if (in4 == 0 && (len >= block || offset + len == w->job.len))
        {
            // Whole blocks, or up to the end of the file
            DWORD n = (len > 1024U * 1024U) ? 1024U * 1024U : (DWORD)len;
            if (n % block && offset + n != w->job.len) n -= n % block;
            ok = vfs_updater_chunk(w, vol, offset, in, n);
            in += n; offset += n; len -= n;
            continue;
        }
        // Part of a block: the rest of it must stay
        DWORD have = (w->job.len - start < block) ? (DWORD)(w->job.len - start) : block;
        DWORD n = have - in4;
        QWORD got = 0;
        if (n > len) n = (DWORD)len;
        if (!edge) edge = (BYTE*)AllocateMemory(block);
        ok = FALSE;
        if (!edge) break;
        switch (vol->info.fsType)
        {
            case VFS_FS_NTFS:  ok = NTFS_ReadFileAt(&vol->fs.ntfs, w->rel, start, edge, have, &got); break;
            case VFS_FS_EXFAT: ok = EXFAT_ReadFileAt(&vol->fs.exfat, w->rel, start, edge, have, &got); break;
            default:           ok = FATVFS_ReadFileAt(&vol->fs.fat, w->rel, start, edge, have, &got); break;
        }
        ok = ok && got == have;
        if (!ok) break;
        memcpy(edge + in4, in, (int)n);
        ok = vfs_updater_chunk(w, vol, start, edge, have);
        in += n; offset += n; len -= n;
    }
    if (edge) FreeMemory(edge);
    vfs_unlock();
    return ok;
}

/**
 *  파일 전체를 한 번에 쓰기
 *
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *           buf (const void*) - 파일 내용
 *           len (QWORD) - 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile()
 *  호출하는 곳 : vfs_create_new(), SavePairs(), SaveRGB32AsBMP(), VfsWriteFileCmd(), DebugLog_Init(), dm_copy_file(), smb_save(), fe_create_new_file_in() 외 9곳
 *  호출하는 함수 : SMB_IsPath(), vfs_lock(), VFS_WriterOpen(), VFS_WriterWrite(), VFS_WriterAbort(), VFS_WriterClose(), vfs_unlock()
 */
BOOL VFS_WriteFile(const char* path, const void* buf, QWORD len)
{
    VFS_WRITER w;
    BOOL net = SMB_IsPath(path);        // no lock of the disks while a server is asked
    if (!net) vfs_lock();
    BOOL ok = VFS_WriterOpen(&w, path, len);
    if (ok && !VFS_WriterWrite(&w, buf, len))
    {
        VFS_WriterAbort(&w);
        ok = FALSE;
    }
    if (ok) ok = VFS_WriterClose(&w);
    if (!net) vfs_unlock();
    return ok;
}

/**
 *  파일이나 폴더 하나의 정보 얻기
 *
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *  출력   : out (VFS_DIRENTRY*) - 종류, 크기, 바뀐 시각
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSize() → VFS_Stat()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_GetFileSize() → VFS_Stat()
 *  호출하는 곳 : VFS_UpdaterOpen(), VFS_IsDirectory(), VFS_GetFileSize(), vfs_copy_file_progress(), FindDrive(), smb_save(), fe_create_new_dir_in(), w32_run_file_dialog()
 *  호출하는 함수 : strlen(), SMB_IsPath(), SMB_Stat(), vfs_lock(), vfs_resolve_volume(), NTFS_Stat(), EXFAT_Stat(), EXT_Stat(), FATVFS_Stat(), vfs_unlock()
 */
BOOL VFS_Stat(const char* path, VFS_DIRENTRY* out)
{
    if (!path || !out || strlen(path) >= VFS_MAX_PATH) return FALSE;
    if (SMB_IsPath(path)) return SMB_Stat(path, out);
    vfs_lock();
    const char* rel = NULL;
    VFS_VOLUME* vol = vfs_resolve_volume(path, &rel);
    BOOL ok = FALSE;
    if (vol)
    {
        switch (vol->info.fsType)
        {
            case VFS_FS_NTFS:  ok = NTFS_Stat(&vol->fs.ntfs, rel, out); break;
            case VFS_FS_EXFAT: ok = EXFAT_Stat(&vol->fs.exfat, rel, out); break;
            case VFS_FS_EXT:   ok = EXT_Stat(&vol->fs.ext, rel, out); break;
            case VFS_FS_FAT32:
            case VFS_FS_FAT16: ok = FATVFS_Stat(&vol->fs.fat, rel, out); break;
            default: break;
        }
    }
    vfs_unlock();
    return ok;
}

/**
 *  폴더 안의 모든 파일 목록 읽기
 *
 *  기능   : 256칸부터 시작해 모자라면 4배씩 늘린다
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *  출력   : outCount (int*) - 파일 수
 *  반환   : VFS_DIRENTRY* - 목록 (FreeMemory로 풀어야 한다). 모두 읽지 못하면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FindFirstFileA() → VFS_ListDirAll()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsListDirCmd() → VFS_ListDirAll()
 *  호출하는 곳 : vfs_create_new(), vfs_calc_tree_stats_impl(), vfs_copy_recursive_impl(), vfs_delete_recursive_impl(), VfsListDirCmd(), fe_list_directory(), w32_FindFirstFileA(), dlg_open_dir()
 *  호출하는 함수 : AllocateMemory(), SMB_IsPath(), vfs_lock(), VFS_ListDir(), vfs_resolve_volume(), vfs_unlock(), FreeMemory()
 */
VFS_DIRENTRY* VFS_ListDirAll(const char* path, int* outCount)
{
    int cap;
    *outCount = 0;
    for (cap = 256; cap <= 1024 * 1024; cap *= 4)
    {
        VFS_DIRENTRY* entries = (VFS_DIRENTRY*)AllocateMemory((QWORD)cap * sizeof(VFS_DIRENTRY));
        if (!entries) return NULL;
        BOOL net = SMB_IsPath(path);
        if (!net) vfs_lock();
        int count = VFS_ListDir(path, entries, cap);
        const char* rel = NULL;
        VFS_VOLUME* vol = vfs_resolve_volume(path, &rel);
        BOOL error = !vol && !net;
        if (vol)
        {
            switch (vol->info.fsType)
            {
                case VFS_FS_NTFS:  error = vol->fs.ntfs.scanError; break;
                case VFS_FS_EXFAT: error = vol->fs.exfat.scanError; break;
                case VFS_FS_EXT:   error = vol->fs.ext.scanError; break;
                case VFS_FS_FAT32:
                case VFS_FS_FAT16: error = vol->fs.fat.scanError; break;
                default: break;
            }
        }
        if (!net) vfs_unlock();
        if (count >= 0 && count < cap && !error)
        {
            *outCount = count;
            return entries;
        }
        FreeMemory(entries);
        if (count < 0 || error) return NULL;
    }
    return NULL;
}

/**
 *  같은 이름이 없을 때만 파일이나 폴더 만들기
 *
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *           buf (const void*) - 파일 내용
 *           len (QWORD) - 바이트 수
 *           directory (BOOL) - TRUE면 폴더
 *  반환   : BOOL - 만들었으면 TRUE, 이미 있으면 FALSE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_WriteNewFile() → vfs_create_new()
 *  호출하는 곳 : VFS_WriteNewFile(), VFS_CreateNewDir()
 *  호출하는 함수 : strlen(), memcpy(), SMB_IsPath(), SMB_CreateDir(), SMB_Stat(), VFS_WriteFile(), vfs_lock(), VFS_ListDirAll(), vfs_toupper(), VFS_IsDirectory() 외 4개
 */
static BOOL vfs_create_new(const char* path, const void* buf, QWORD len, BOOL directory)
{
    if (!path) return FALSE;
    char parent[VFS_MAX_PATH];
    int split = -1;
    int length = (int)strlen(path);
    if (length >= sizeof(parent)) return FALSE;
    for (int i = 0; i < length; ++i)
        if (path[i] == '/' || path[i] == '\\') split = i;
    if (split < 0 || split == length - 1 || length - split - 1 >= VFS_MAX_NAME)
        return FALSE;

    memcpy(parent, path, split + 1);
    parent[split + 1] = '\0';
    const char* leaf = path + split + 1;

    if (SMB_IsPath(path))
    {
        VFS_DIRENTRY st;
        if (directory) return SMB_CreateDir(path);          // the server refuses a name that exists
        return !SMB_Stat(path, &st) && VFS_WriteFile(path, buf, len);
    }

    // Hold the recursive VFS mutex across lookup and write.
    vfs_lock();
    int count;
    VFS_DIRENTRY* entries = VFS_ListDirAll(parent, &count);
    BOOL available = entries != NULL;
    for (int i = 0; available && i < count; ++i)
    {
        const char* a = entries[i].name;
        const char* b = leaf;
        while (*a && *b && vfs_toupper(*a) == vfs_toupper(*b)) { ++a; ++b; }
        if (!*a && !*b) available = FALSE;
    }
    BYTE probe;
    QWORD bytesRead;
    // Detect aliases that may be absent from the directory listing.
    if (available && (VFS_IsDirectory(path) || VFS_ReadFile(path, &probe, 0, &bytesRead)))
        available = FALSE;
    BOOL ok = available && (directory ? VFS_CreateDir(path) : VFS_WriteFile(path, buf, len));
    vfs_unlock();
    if (entries) FreeMemory(entries);
    return ok;
}

/**
 *  같은 이름이 없을 때만 파일 쓰기
 *
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *           buf (const void*) - 파일 내용
 *           len (QWORD) - 바이트 수
 *  반환   : BOOL - 만들었으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_WriteNewFile()
 *  호출하는 곳 : w32_CreateFileA(), w32_JG_WriteNewFile()
 *  호출하는 함수 : vfs_create_new()
 */
BOOL VFS_WriteNewFile(const char* path, const void* buf, QWORD len)
{
    return vfs_create_new(path, buf, len, FALSE);
}

/**
 *  같은 이름이 없을 때만 폴더 만들기
 *
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *  반환   : BOOL - 만들었으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_CreateNewDirectory() → VFS_CreateNewDir()
 *  호출하는 곳 : w32_JG_CreateNewDirectory()
 *  호출하는 함수 : vfs_create_new()
 */
BOOL VFS_CreateNewDir(const char* path)
{
    return vfs_create_new(path, NULL, 0, TRUE);
}

/**
 *  파일 지우기
 *
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Flag() → VFS_DeleteFile()
 *  호출하는 곳 : vfs_delete_recursive_impl(), smb_save(), AMD_SI_3D_Flag(), w32_DeleteFileA(), w32_JG_FileOp()
 *  호출하는 함수 : SMB_IsPath(), SMB_Delete(), vfs_lock(), vfs_resolve_volume(), NTFS_DeleteFile(), EXFAT_DeleteFile(), FATVFS_DeleteFile(), vfs_unlock()
 */
BOOL VFS_DeleteFile(const char* path)
{
    if (SMB_IsPath(path)) return SMB_Delete(path, FALSE);
    vfs_lock();
    const char* rel = NULL;
    VFS_VOLUME* vol = vfs_resolve_writable(path, &rel);
    BOOL ok = FALSE;
    if (vol)
    {
        switch (vol->info.fsType)
        {
            case VFS_FS_NTFS:
                ok = NTFS_DeleteFile(&vol->fs.ntfs, rel);
                break;
            case VFS_FS_EXFAT:
                ok = EXFAT_DeleteFile(&vol->fs.exfat, rel);
                break;
            case VFS_FS_FAT32:
            case VFS_FS_FAT16:
                ok = FATVFS_DeleteFile(&vol->fs.fat, rel);
                break;
            default:
                ok = FALSE;
                break;
        }
    }
    vfs_unlock();
    return ok;
}

/**
 *  드라이브 목록을 콘솔에 출력
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowUSBInfo() → VFS_PrintVolumes()
 *  호출하는 곳 : ShowUSBInfo(), ShowDrives(), RescanDrives()
 *  호출하는 함수 : printf()
 */
void VFS_PrintVolumes(void)
{
    printf("================ Storage Volumes (NTFS / exFAT / FAT / ext) ================\n");
    if (g_volumeCount == 0)
    {
        printf("  No volumes detected. Try 'rescan'.\n");
        return;
    }
    int i;
    for (i = 0; i < g_volumeCount; i++)
    {
        const VFS_VOLUME_INFO* vi = &g_volumes[i].info;
        printf("  %c: [%s] %s(%s) Label=%s (%d MB)%s\n",
               vi->letter,
               vi->fsTypeName,
               vi->busName,
               vi->devName,
               vi->label,
               (int)vi->sizeMB,
               vi->isSystemDefault ? " [DEFAULT]" : "");
    }
    printf("Total Mounted Volumes: %d (Default Drive: %c:)\n", g_volumeCount, g_defaultDrive);
}

/**
 *  폴더 만들기
 *
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_SHGetFolderPathA() → user_folder() → VFS_CreateDir()
 *  호출하는 곳 : vfs_create_new(), vfs_copy_recursive_impl(), VfsCreateDirCmd(), fe_create_new_dir_in(), w32_CreateDirectoryA(), w32_JG_FileOp(), user_folder()
 *  호출하는 함수 : SMB_IsPath(), SMB_CreateDir(), vfs_lock(), vfs_resolve_volume(), NTFS_CreateDir(), EXFAT_CreateDir(), FATVFS_CreateDir(), vfs_unlock()
 */
BOOL VFS_CreateDir(const char* path)
{
    if (SMB_IsPath(path)) return SMB_CreateDir(path);
    vfs_lock();
    const char* rel = NULL;
    VFS_VOLUME* vol = vfs_resolve_writable(path, &rel);
    BOOL ok = FALSE;
    if (vol)
    {
        switch (vol->info.fsType)
        {
            case VFS_FS_NTFS:
                ok = NTFS_CreateDir(&vol->fs.ntfs, rel);
                break;
            case VFS_FS_EXFAT:
                ok = EXFAT_CreateDir(&vol->fs.exfat, rel);
                break;
            case VFS_FS_FAT32:
            case VFS_FS_FAT16:
                ok = FATVFS_CreateDir(&vol->fs.fat, rel);
                break;
            default:
                ok = FALSE;
                break;
        }
    }
    vfs_unlock();
    return ok;
}

/**
 *  빈 폴더 지우기
 *
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RemoveDirectoryA() → VFS_DeleteDir()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsDeleteFileCmd() → VFS_DeleteRecursive() → vfs_delete_recursive_impl() → VFS_DeleteDir()
 *  호출하는 곳 : vfs_delete_recursive_impl(), w32_RemoveDirectoryA(), w32_JG_FileOp()
 *  호출하는 함수 : SMB_IsPath(), SMB_Delete(), vfs_lock(), vfs_resolve_volume(), NTFS_DeleteDir(), EXFAT_DeleteDir(), FATVFS_DeleteDir(), vfs_unlock()
 */
BOOL VFS_DeleteDir(const char* path)
{
    if (SMB_IsPath(path)) return SMB_Delete(path, TRUE);
    vfs_lock();
    const char* rel = NULL;
    VFS_VOLUME* vol = vfs_resolve_writable(path, &rel);
    BOOL ok = FALSE;
    if (vol)
    {
        switch (vol->info.fsType)
        {
            case VFS_FS_NTFS:
                ok = NTFS_DeleteDir(&vol->fs.ntfs, rel);
                break;
            case VFS_FS_EXFAT:
                ok = EXFAT_DeleteDir(&vol->fs.exfat, rel);
                break;
            case VFS_FS_FAT32:
            case VFS_FS_FAT16:
                ok = FATVFS_DeleteDir(&vol->fs.fat, rel);
                break;
            default:
                ok = FALSE;
                break;
        }
    }
    vfs_unlock();
    return ok;
}

/**
 *  폴더인가
 *
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *  반환   : BOOL - 폴더면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetFileAttributesA() → VFS_IsDirectory()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → UserSettings_Load() → VFS_IsDirectory()
 *  호출하는 곳 : vfs_create_new(), vfs_calc_tree_stats_impl(), vfs_copy_recursive_impl(), vfs_delete_recursive_impl(), VFS_MoveRecursiveWithProgress(), dm_load_infs(), UserSettings_Load(), w32_GetFileAttributesA() 외 4곳
 *  호출하는 함수 : VFS_Stat()
 */
BOOL VFS_IsDirectory(const char* path)
{
    VFS_DIRENTRY st;
    return VFS_Stat(path, &st) && st.isDir;
}

/**
 *  폴더 경로와 이름 이어 붙이기
 *
 *  입력   : dir (const char*) - 폴더
 *           name (const char*) - 이름
 *           maxLen (int) - out의 크기
 *  출력   : out (char*) - 이어 붙인 경로
 *  반환   : BOOL - 성공하면 TRUE. 너무 길면 자르지 않고 FALSE (잘린 경로는 다른 파일을 가리킬 수 있다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp() → VFS_CopyRecursive() → VFS_CopyRecursiveWithProgress() → vfs_calc_tree_stats_impl() → vfs_join_path()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsDeleteFileCmd() → VFS_DeleteRecursive() → vfs_delete_recursive_impl() → vfs_join_path()
 *  호출하는 곳 : vfs_calc_tree_stats_impl(), vfs_copy_recursive_impl(), vfs_delete_recursive_impl()
 *  호출하는 함수 : strlen(), memcpy()
 */
static BOOL vfs_join_path(const char* dir, const char* name, char* out, int maxLen)
{
    int len = (int)strlen(dir);
    int nlen = (int)strlen(name);
    if (len + nlen + 2 > maxLen) return FALSE;
    memcpy(out, dir, len);
    if (len > 0 && out[len - 1] != '/' && out[len - 1] != '\\')
        out[len++] = '/';
    memcpy(out + len, name, nlen + 1);
    return TRUE;
}

/**
 *  한 경로가 다른 폴더의 안쪽인가
 *
 *  기능   : 폴더를 자기 자신 안으로 복사하는 것을 막는다
 *  입력   : parent (const char*) - 바깥 폴더
 *           child (const char*) - 확인할 경로
 *  반환   : BOOL - 안쪽이거나 같으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp() → VFS_Rename() → vfs_path_is_prefix()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] VfsCopyFileCmd() → VFS_CopyRecursive() → VFS_CopyRecursiveWithProgress() → vfs_copy_recursive_impl() → vfs_path_is_prefix()
 *  호출하는 곳 : vfs_copy_recursive_impl(), VFS_Rename(), VFS_MoveRecursiveWithProgress()
 *  호출하는 함수 : strlen(), vfs_toupper()
 */
static BOOL vfs_path_is_prefix(const char* parent, const char* child)
{
    int plen = (int)strlen(parent);
    while (plen > 0 && (parent[plen - 1] == '/' || parent[plen - 1] == '\\'))
        plen--;
    int i;
    for (i = 0; i < plen; i++)
    {
        char a = parent[i];
        char b = child[i];
        if (b == '\0') return FALSE;
        if (a == '\\') a = '/';
        if (b == '\\') b = '/';
        if (vfs_toupper(a) != vfs_toupper(b))
            return FALSE;
    }
    return (child[plen] == '\0' || child[plen] == '/' || child[plen] == '\\');
}

typedef struct
{
    VFS_PROGRESS_CALLBACK cb;
    void*                 userData;
    QWORD                 bytesDone;
    QWORD                 bytesTotal;
    int                   itemsDone;
    int                   itemsTotal;
} VFS_PROG_CTX;

/**
 *  복사 진행 상황 알리기
 *
 *  입력   : prog (VFS_PROG_CTX*) - 진행 상황. NULL이면 알리지 않는다
 *           item (const char*) - 지금 다루는 파일
 *           extraBytes (QWORD) - 지금 파일에서 복사한 바이트 수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CopyFileA() → VFS_CopyFile() → vfs_copy_file_progress() → vfs_emit_progress()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsCopyFileCmd() → VFS_CopyRecursive() → VFS_CopyRecursiveWithProgress() → vfs_emit_progress()
 *  호출하는 곳 : vfs_copy_file_progress(), vfs_copy_recursive_impl(), VFS_CopyRecursiveWithProgress()
 */
static void vfs_emit_progress(VFS_PROG_CTX* prog, const char* item, QWORD extraBytes)
{
    if (!prog || !prog->cb)
        return;
    QWORD bDone = prog->bytesDone + extraBytes;
    if (prog->bytesTotal > 0 && bDone > prog->bytesTotal)
        bDone = prog->bytesTotal;
    prog->cb(item, bDone, prog->bytesTotal, prog->itemsDone, prog->itemsTotal, prog->userData);
}

/**
 *  파일 크기
 *
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *  반환   : QWORD - 바이트 수, 없거나 폴더면 0
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSize()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_GetFileSize()
 *  호출하는 곳 : vfs_calc_tree_stats_impl(), ReadFirmware(), dbg_find_target_drive(), DebugLog_Init(), DriverKernel_Load(), dm_read_file(), dm_install(), SMB_LoadSaved() 외 14곳
 *  호출하는 함수 : VFS_Stat()
 */
QWORD VFS_GetFileSize(const char* path)
{
    VFS_DIRENTRY st;
    return (VFS_Stat(path, &st) && !st.isDir) ? st.size : 0;
}

/**
 *  폴더 안의 파일 수와 전체 크기 세기
 *
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *           depth (int) - 폴더의 깊이 (16까지)
 *           outBytes (QWORD*) - 바이트 수를 더한다
 *           outItems (int*) - 파일과 폴더의 수를 더한다
 *  출력   : outBytes (QWORD*) - 바이트 수를 더한다
 *           outItems (int*) - 파일과 폴더의 수를 더한다
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp() → VFS_CopyRecursive() → VFS_CopyRecursiveWithProgress() → vfs_calc_tree_stats_impl()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsCopyFileCmd() → VFS_CopyRecursive() → VFS_CopyRecursiveWithProgress() → vfs_calc_tree_stats_impl()
 *  호출하는 곳 : VFS_CopyRecursiveWithProgress()
 *  호출하는 함수 : VFS_IsDirectory(), VFS_GetFileSize(), VFS_ListDirAll(), vfs_join_path(), FreeMemory()
 */
static void vfs_calc_tree_stats_impl(const char* path, int depth, QWORD* outBytes, int* outItems)
{
    if (depth > 16 || !path)
        return;

    if (!VFS_IsDirectory(path))
    {
        if (outItems) (*outItems)++;
        if (outBytes) (*outBytes) += VFS_GetFileSize(path);
        return;
    }

    if (outItems) (*outItems)++;

    int count;
    VFS_DIRENTRY* entries = VFS_ListDirAll(path, &count);
    if (!entries)
        return;

    int i;
    for (i = 0; i < count; i++)
    {
        if (entries[i].isDir)
        {
            char child[VFS_MAX_PATH];
            if (vfs_join_path(path, entries[i].name, child, sizeof(child)))
                vfs_calc_tree_stats_impl(child, depth + 1, outBytes, outItems);
        }
        else
        {
            if (outItems) (*outItems)++;
            if (outBytes) (*outBytes) += entries[i].size;
        }
    }
    FreeMemory(entries);
}

/**
 *  두 경로의 글자가 같은가 (대소문자, / 와 \ 구분 없이)
 *
 *  입력   : a (const char*) - 첫 번째 경로
 *           b (const char*) - 두 번째 경로
 *  반환   : BOOL - 같으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp() → VFS_Rename() → vfs_paths_equal()
 *  호출하는 곳 : vfs_same_file(), VFS_Rename(), VFS_MoveRecursiveWithProgress()
 *  호출하는 함수 : strlen(), vfs_toupper()
 */
static BOOL vfs_paths_equal(const char* a, const char* b)
{
    int la = (int)strlen(a);
    int lb = (int)strlen(b);
    while (la > 0 && (a[la - 1] == '/' || a[la - 1] == '\\')) la--;
    while (lb > 0 && (b[lb - 1] == '/' || b[lb - 1] == '\\')) lb--;
    if (la != lb) return FALSE;
    int i;
    for (i = 0; i < la; i++)
    {
        char ca = (a[i] == '\\') ? '/' : vfs_toupper(a[i]);
        char cb = (b[i] == '\\') ? '/' : vfs_toupper(b[i]);
        if (ca != cb) return FALSE;
    }
    return TRUE;
}

/**
 *  복사에 쓸 버퍼 얻기
 *
 *  기능   : 4MB부터 시작해 모자라면 줄인다
 *  입력   : 없음
 *  출력   : outBuf (BYTE**) - 버퍼
 *  반환   : QWORD - 버퍼의 크기, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CopyFileA() → VFS_CopyFile() → vfs_copy_file_progress() → vfs_copy_buffer()
 *           또는 부트로더 → START → Main() → … → VFS_CopyRecursive() → VFS_CopyRecursiveWithProgress() → vfs_copy_recursive_impl() → vfs_copy_file_progress() → vfs_copy_buffer()
 *  호출하는 곳 : vfs_copy_file_progress()
 *  호출하는 함수 : AllocateMemory()
 */
static QWORD vfs_copy_buffer(BYTE** outBuf)
{
    QWORD cap;
    for (cap = 4ULL * 1024 * 1024; cap >= 64 * 1024; cap /= 4)
        if ((*outBuf = (BYTE*)AllocateMemory(cap)) != NULL) return cap;
    return 0;
}

/**
 *  두 경로가 같은 파일을 가리키는가
 *
 *  기능   : "/a", "C:/a", "c:\A"를 모두 같다고 본다
 *  입력   : a (const char*) - 첫 번째 경로
 *           b (const char*) - 두 번째 경로
 *  반환   : BOOL - 같으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CopyFileA() → VFS_CopyFile() → vfs_copy_file_progress() → vfs_same_file()
 *           또는 부트로더 → START → Main() → … → VFS_CopyRecursive() → VFS_CopyRecursiveWithProgress() → vfs_copy_recursive_impl() → vfs_copy_file_progress() → vfs_same_file()
 *  호출하는 곳 : vfs_copy_file_progress()
 *  호출하는 함수 : SMB_IsPath(), vfs_paths_equal(), vfs_resolve_volume()
 */
static BOOL vfs_same_file(const char* a, const char* b)
{
    const char* ra;
    const char* rb;
    if (SMB_IsPath(a) || SMB_IsPath(b)) return vfs_paths_equal(a, b);
    if (vfs_resolve_volume(a, &ra) != vfs_resolve_volume(b, &rb)) return FALSE;
    while (*ra == '/' || *ra == '\\') ra++;
    while (*rb == '/' || *rb == '\\') rb++;
    return vfs_paths_equal(ra, rb);
}

/**
 *  파일 하나를 나누어 복사하기
 *
 *  기능   : 모두 복사한 뒤에야 대상 파일이 나타나거나 바뀐다
 *  입력   : srcPath (const char*) - 원본 경로
 *           dstPath (const char*) - 대상 경로
 *           prog (VFS_PROG_CTX*) - 진행 상황. NULL이면 알리지 않는다
 *  출력   : outBytesCopied (QWORD*) - 복사한 바이트 수. NULL이면 넣지 않는다
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CopyFileA() → VFS_CopyFile() → vfs_copy_file_progress()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] VfsCopyFileCmd() → VFS_CopyRecursive() → VFS_CopyRecursiveWithProgress() → vfs_copy_recursive_impl() → vfs_copy_file_progress()
 *  호출하는 곳 : VFS_CopyFile(), vfs_copy_recursive_impl()
 *  호출하는 함수 : vfs_emit_progress(), VFS_Stat(), vfs_same_file(), vfs_copy_buffer(), VFS_WriterOpen(), FreeMemory(), VFS_ReadFileAt(), VFS_WriterWrite(), VFS_WriterAbort(), VFS_WriterClose(), DebugLog_Write()
 */
static BOOL vfs_copy_file_progress(const char* srcPath, const char* dstPath,
                                   QWORD* outBytesCopied, VFS_PROG_CTX* prog)
{
    if (outBytesCopied) *outBytesCopied = 0;
    if (!srcPath || !dstPath)
        return FALSE;

    vfs_emit_progress(prog, srcPath, 0);

    VFS_DIRENTRY src, dst;
    if (!VFS_Stat(srcPath, &src) || src.isDir || vfs_same_file(srcPath, dstPath))
        return FALSE;
    if (VFS_Stat(dstPath, &dst) && dst.isDir)
        return FALSE;

    BYTE* buf = NULL;
    QWORD cap = vfs_copy_buffer(&buf);
    if (!cap)
        return FALSE;
    VFS_WRITER writer;
    if (!VFS_WriterOpen(&writer, dstPath, src.size))
    {
        FreeMemory(buf);
        return FALSE;
    }

    QWORD done = 0;
    BOOL ok = TRUE;
    while (ok && done < src.size)
    {
        QWORD want = (src.size - done < cap) ? src.size - done : cap;
        QWORD got = 0;
        ok = VFS_ReadFileAt(srcPath, done, buf, want, &got) && got == want && VFS_WriterWrite(&writer, buf, want);
        done += want;
        if (ok) vfs_emit_progress(prog, srcPath, done);
    }
    FreeMemory(buf);
    if (!ok)
    {
        VFS_WriterAbort(&writer);
        return FALSE;
    }
    if (!VFS_WriterClose(&writer))
        return FALSE;
    if (!VFS_Stat(dstPath, &dst) || dst.isDir || dst.size != src.size)
    {
        DebugLog_Write("VFS", "COPY_VERIFY_FAIL dst='%s'", dstPath);
        return FALSE;
    }

    if (outBytesCopied) *outBytesCopied = done;
    if (prog)
    {
        prog->bytesDone += done;
        prog->itemsDone++;
        vfs_emit_progress(prog, srcPath, 0);
    }
    return TRUE;
}

/**
 *  파일 복사
 *
 *  입력   : srcPath (const char*) - 원본 경로
 *           dstPath (const char*) - 대상 경로
 *  출력   : outBytesCopied (QWORD*) - 복사한 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CopyFileA() → VFS_CopyFile()
 *  호출하는 곳 : w32_CopyFileA()
 *  호출하는 함수 : vfs_copy_file_progress()
 */
BOOL VFS_CopyFile(const char* srcPath, const char* dstPath, QWORD* outBytesCopied)
{
    return vfs_copy_file_progress(srcPath, dstPath, outBytesCopied, NULL);
}

/**
 *  파일이나 폴더를 안쪽까지 복사하기
 *
 *  입력   : srcPath (const char*) - 원본 경로
 *           dstPath (const char*) - 대상 경로
 *           depth (int) - 폴더의 깊이 (16까지)
 *           outFiles (int*) - 복사한 파일 수를 더한다
 *           outDirs (int*) - 복사한 폴더 수를 더한다
 *           prog (VFS_PROG_CTX*) - 진행 상황. NULL이면 알리지 않는다
 *  출력   : outFiles (int*) - 복사한 파일 수를 더한다
 *           outDirs (int*) - 복사한 폴더 수를 더한다
 *  반환   : BOOL - 모두 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp() → VFS_CopyRecursive() → VFS_CopyRecursiveWithProgress() → vfs_copy_recursive_impl()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsCopyFileCmd() → VFS_CopyRecursive() → VFS_CopyRecursiveWithProgress() → vfs_copy_recursive_impl()
 *  호출하는 곳 : VFS_CopyRecursiveWithProgress()
 *  호출하는 함수 : VFS_IsDirectory(), vfs_copy_file_progress(), vfs_path_is_prefix(), vfs_emit_progress(), VFS_CreateDir(), VFS_ListDirAll(), vfs_join_path(), FreeMemory()
 */
static BOOL vfs_copy_recursive_impl(const char* srcPath, const char* dstPath,
                                    int depth, int* outFiles, int* outDirs, VFS_PROG_CTX* prog)
{
    if (depth > 16 || !srcPath || !dstPath)
        return FALSE;

    if (!VFS_IsDirectory(srcPath))
    {
        QWORD copied = 0;
        if (!vfs_copy_file_progress(srcPath, dstPath, &copied, prog))
            return FALSE;
        if (outFiles) (*outFiles)++;
        return TRUE;
    }

    // Prevent copying a directory inside itself
    if (vfs_path_is_prefix(srcPath, dstPath))
        return FALSE;

    vfs_emit_progress(prog, srcPath, 0);

    if (!VFS_CreateDir(dstPath))
        return FALSE;
    if (outDirs) (*outDirs)++;
    if (prog)
    {
        prog->itemsDone++;
        vfs_emit_progress(prog, srcPath, 0);
    }

    int count;
    VFS_DIRENTRY* entries = VFS_ListDirAll(srcPath, &count);
    if (!entries)
        return FALSE;

    BOOL ok = TRUE;
    int i;
    for (i = 0; i < count; i++)
    {
        char childSrc[VFS_MAX_PATH];
        char childDst[VFS_MAX_PATH];
        if (!vfs_join_path(srcPath, entries[i].name, childSrc, sizeof(childSrc)) ||
            !vfs_join_path(dstPath, entries[i].name, childDst, sizeof(childDst)) ||
            !vfs_copy_recursive_impl(childSrc, childDst, depth + 1, outFiles, outDirs, prog))
        {
            ok = FALSE;
            break;
        }
    }

    FreeMemory(entries);
    return ok;
}

/**
 *  진행 상황을 알리며 파일이나 폴더 복사
 *
 *  입력   : srcPath (const char*) - 원본 경로
 *           dstPath (const char*) - 대상 경로
 *           outFilesCopied (int*) - 복사한 파일 수. NULL이면 넣지 않는다
 *           outDirsCopied (int*) - 복사한 폴더 수. NULL이면 넣지 않는다
 *           cb (VFS_PROGRESS_CALLBACK) - 진행 상황을 알릴 함수. NULL이면 알리지 않는다
 *           userData (void*) - cb에 그대로 넘길 값
 *  반환   : BOOL - 모두 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp() → VFS_CopyRecursive() → VFS_CopyRecursiveWithProgress()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsCopyFileCmd() → VFS_CopyRecursive() → VFS_CopyRecursiveWithProgress()
 *  호출하는 곳 : VFS_CopyRecursive(), VFS_MoveRecursiveWithProgress(), fe_paste_to_dir()
 *  호출하는 함수 : memset(), vfs_calc_tree_stats_impl(), vfs_emit_progress(), vfs_copy_recursive_impl()
 */
BOOL VFS_CopyRecursiveWithProgress(const char* srcPath, const char* dstPath,
                                   int* outFilesCopied, int* outDirsCopied,
                                   VFS_PROGRESS_CALLBACK cb, void* userData)
{
    if (outFilesCopied) *outFilesCopied = 0;
    if (outDirsCopied) *outDirsCopied = 0;

    VFS_PROG_CTX prog;
    memset(&prog, 0, sizeof(prog));
    prog.cb = cb;
    prog.userData = userData;

    if (cb)
    {
        vfs_calc_tree_stats_impl(srcPath, 0, &prog.bytesTotal, &prog.itemsTotal);
        if (prog.itemsTotal <= 0) prog.itemsTotal = 1;
        vfs_emit_progress(&prog, srcPath, 0);
    }

    return vfs_copy_recursive_impl(srcPath, dstPath, 0, outFilesCopied, outDirsCopied, cb ? &prog : NULL);
}

/**
 *  파일이나 폴더 복사
 *
 *  입력   : srcPath (const char*) - 원본 경로
 *           dstPath (const char*) - 대상 경로
 *           outFilesCopied (int*) - 복사한 파일 수. NULL이면 넣지 않는다
 *           outDirsCopied (int*) - 복사한 폴더 수. NULL이면 넣지 않는다
 *  반환   : BOOL - 모두 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp() → VFS_CopyRecursive()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsCopyFileCmd() → VFS_CopyRecursive()
 *  호출하는 곳 : VfsCopyFileCmd(), w32_JG_FileOp()
 *  호출하는 함수 : VFS_CopyRecursiveWithProgress()
 */
BOOL VFS_CopyRecursive(const char* srcPath, const char* dstPath, int* outFilesCopied, int* outDirsCopied)
{
    return VFS_CopyRecursiveWithProgress(srcPath, dstPath, outFilesCopied, outDirsCopied, NULL, NULL);
}

/**
 *  파일이나 폴더를 안쪽까지 지우기
 *
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *           depth (int) - 폴더의 깊이 (16까지)
 *           outFiles (int*) - 지운 파일 수를 더한다
 *           outDirs (int*) - 지운 폴더 수를 더한다
 *  출력   : outFiles (int*) - 지운 파일 수를 더한다
 *           outDirs (int*) - 지운 폴더 수를 더한다
 *  반환   : BOOL - 모두 지웠으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsDeleteFileCmd() → VFS_DeleteRecursive() → vfs_delete_recursive_impl()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_MoveFileA() → VFS_MoveRecursive() → VFS_MoveRecursiveWithProgress() → VFS_DeleteRecursive() → vfs_delete_recursive_impl()
 *  호출하는 곳 : VFS_DeleteRecursive()
 *  호출하는 함수 : VFS_IsDirectory(), VFS_DeleteFile(), VFS_ListDirAll(), vfs_join_path(), FreeMemory(), VFS_DeleteDir()
 */
static BOOL vfs_delete_recursive_impl(const char* path, int depth, int* outFiles, int* outDirs)
{
    if (depth > 16 || !path)
        return FALSE;

    if (!VFS_IsDirectory(path))
    {
        if (!VFS_DeleteFile(path))
            return FALSE;
        if (outFiles) (*outFiles)++;
        return TRUE;
    }

    int count;
    VFS_DIRENTRY* entries = VFS_ListDirAll(path, &count);
    if (!entries)
        return FALSE;

    int i;
    for (i = 0; i < count; i++)
    {
        char childPath[VFS_MAX_PATH];
        if (!vfs_join_path(path, entries[i].name, childPath, sizeof(childPath)) ||
            !vfs_delete_recursive_impl(childPath, depth + 1, outFiles, outDirs))
        {
            FreeMemory(entries);
            return FALSE;
        }
    }

    FreeMemory(entries);

    if (!VFS_DeleteDir(path))
        return FALSE;
    if (outDirs) (*outDirs)++;
    return TRUE;
}

/**
 *  파일이나 폴더 지우기 (안의 것까지)
 *
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *  출력   : outFilesDeleted (int*) - 지운 파일 수
 *           outDirsDeleted (int*) - 지운 폴더 수
 *  반환   : BOOL - 모두 지웠으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsDeleteFileCmd() → VFS_DeleteRecursive()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_MoveFileA() → VFS_MoveRecursive() → VFS_MoveRecursiveWithProgress() → VFS_DeleteRecursive()
 *  호출하는 곳 : VFS_MoveRecursiveWithProgress(), VfsDeleteFileCmd(), fe_delete_path()
 *  호출하는 함수 : vfs_delete_recursive_impl()
 */
BOOL VFS_DeleteRecursive(const char* path, int* outFilesDeleted, int* outDirsDeleted)
{
    if (outFilesDeleted) *outFilesDeleted = 0;
    if (outDirsDeleted) *outDirsDeleted = 0;
    return vfs_delete_recursive_impl(path, 0, outFilesDeleted, outDirsDeleted);
}

/**
 *  이름을 바꾸거나 같은 드라이브의 다른 폴더로 옮기기
 *
 *  기능   : 데이터는 그대로 두므로 바로 끝난다
 *  입력   : oldPath (const char*) - 지금 경로
 *           newPath (const char*) - 새 경로
 *  반환   : BOOL - 성공하면 TRUE. 다른 드라이브면 FALSE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp() → VFS_Rename()
 *  호출하는 곳 : VFS_MoveRecursiveWithProgress(), w32_JG_FileOp()
 *  호출하는 함수 : SMB_IsPath(), vfs_path_is_prefix(), vfs_paths_equal(), SMB_Rename(), vfs_lock(), vfs_resolve_volume(), NTFS_Rename(), EXFAT_Rename(), FATVFS_Rename(), vfs_in_driver_folder(), vfs_unlock()
 */
BOOL VFS_Rename(const char* oldPath, const char* newPath)
{
    if (!oldPath || !newPath) return FALSE;
    if (SMB_IsPath(oldPath) || SMB_IsPath(newPath))
        return (!vfs_path_is_prefix(oldPath, newPath) || vfs_paths_equal(oldPath, newPath)) && SMB_Rename(oldPath, newPath, FALSE);
    vfs_lock();
    const char *from = NULL, *to = NULL;
    VFS_VOLUME* vol = vfs_resolve_writable(oldPath, &from);
    BOOL ok = FALSE;
    if (vol && vfs_resolve_volume(newPath, &to) == vol && vfs_name_fits(to) && (!vfs_path_is_prefix(oldPath, newPath) || vfs_paths_equal(oldPath, newPath)))
    {
        switch (vol->info.fsType)
        {
            case VFS_FS_NTFS:  ok = NTFS_Rename(&vol->fs.ntfs, from, to); break;
            case VFS_FS_EXFAT: ok = EXFAT_Rename(&vol->fs.exfat, from, to); break;
            case VFS_FS_FAT32:
            case VFS_FS_FAT16: ok = FATVFS_Rename(&vol->fs.fat, from, to); break;
            default: break;
        }
        if (ok && (vfs_in_driver_folder(from) || vfs_in_driver_folder(to))) g_driverFolderChanges++;
    }
    vfs_unlock();
    return ok;
}

/**
 *  파일이나 폴더 옮기기
 *
 *  기능   : 같은 드라이브면 이름만 바꾸고, 다른 드라이브면 복사한 뒤 원본을 지운다
 *  입력   : srcPath (const char*) - 원본 경로
 *           dstPath (const char*) - 대상 경로
 *           cb (VFS_PROGRESS_CALLBACK) - 진행 상황을 알릴 함수. NULL이면 알리지 않는다
 *           userData (void*) - cb에 그대로 넘길 값
 *  출력   : outFilesMoved (int*) - 옮긴 파일 수
 *           outDirsMoved (int*) - 옮긴 폴더 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_MoveFileA() → VFS_MoveRecursive() → VFS_MoveRecursiveWithProgress()
 *  호출하는 곳 : VFS_MoveRecursive(), fe_paste_to_dir()
 *  호출하는 함수 : vfs_paths_equal(), VFS_IsDirectory(), vfs_path_is_prefix(), VFS_Rename(), VFS_CopyRecursiveWithProgress(), VFS_DeleteRecursive()
 */
BOOL VFS_MoveRecursiveWithProgress(const char* srcPath, const char* dstPath,
                                   int* outFilesMoved, int* outDirsMoved,
                                   VFS_PROGRESS_CALLBACK cb, void* userData)
{
    if (outFilesMoved) *outFilesMoved = 0;
    if (outDirsMoved) *outDirsMoved = 0;
    if (!srcPath || !dstPath)
        return FALSE;

    // Same source and destination -> no-op
    if (vfs_paths_equal(srcPath, dstPath))
        return FALSE;

    // Prevent moving a folder into itself or its own descendant
    if (VFS_IsDirectory(srcPath) && vfs_path_is_prefix(srcPath, dstPath))
        return FALSE;

    int filesCopied = 0, dirsCopied = 0;
    if (VFS_Rename(srcPath, dstPath))
    {
        if (outFilesMoved) *outFilesMoved = 1;
        return TRUE;
    }
    if (!VFS_CopyRecursiveWithProgress(srcPath, dstPath, &filesCopied, &dirsCopied, cb, userData))
        return FALSE;

    int filesDel = 0, dirsDel = 0;
    if (!VFS_DeleteRecursive(srcPath, &filesDel, &dirsDel))
        return FALSE;

    if (outFilesMoved) *outFilesMoved = filesCopied;
    if (outDirsMoved) *outDirsMoved = dirsCopied;
    return TRUE;
}

/**
 *  파일이나 폴더 옮기기 (진행 상황 없이)
 *
 *  입력   : srcPath (const char*) - 원본 경로
 *           dstPath (const char*) - 대상 경로
 *  출력   : outFilesMoved (int*) - 옮긴 파일 수
 *           outDirsMoved (int*) - 옮긴 폴더 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_MoveFileA() → VFS_MoveRecursive()
 *  호출하는 곳 : w32_MoveFileA(), w32_JG_FileOp()
 *  호출하는 함수 : VFS_MoveRecursiveWithProgress()
 */
BOOL VFS_MoveRecursive(const char* srcPath, const char* dstPath, int* outFilesMoved, int* outDirsMoved)
{
    return VFS_MoveRecursiveWithProgress(srcPath, dstPath, outFilesMoved, outDirsMoved, NULL, NULL);
}

/**
 *  파일 시스템이 쓰이는 중인가
 *
 *  입력   : 없음
 *  반환   : BOOL - 쓰이는 중이면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → VFS_IsLockedByCrash() → VFS_IsLocked()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → DebugLog_Flush() → VFS_IsLocked()
 *  호출하는 곳 : VFS_IsLockedByCrash(), DebugLog_Flush()
 */
BOOL VFS_IsLocked(void)
{
    return g_vfsMutexInit ? g_vfsMutex.bLockFlag : FALSE;
}

/**
 *  기다리지 않고 파일 시스템 잠가 보기 (예외 처리용)
 *
 *  입력   : 없음
 *  반환   : BOOL - 잠갔으면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → VFS_TryLock()
 *  호출하는 곳 : DebugLog_EmergencyFlushFromException()
 *  호출하는 함수 : CMPXCHG, GetRunningTask(), GetAPICID(), GetTickCount(), CountHeldLock()
 */
BOOL VFS_TryLock(void)
{
    if (!g_vfsMutexInit || !CMPXCHG(&g_vfsMutex.bLockFlag, 0, 1))
        return FALSE;
    g_vfsMutex.dwLockCount = 1;
    g_vfsMutex.qwTaskID = GetRunningTask(GetAPICID())->stLink.qwID;
    g_vfsMutex.qwAcquireTick = GetTickCount();
    CountHeldLock(1);
    return TRUE;
}

/**
 *  VFS_TryLock()으로 잠근 것 풀기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → VFS_Release()
 *  호출하는 곳 : DebugLog_EmergencyFlushFromException()
 *  호출하는 함수 : vfs_unlock()
 */
void VFS_Release(void)
{
    vfs_unlock();
}

/**
 *  예외로 멈춘 태스크가 파일 시스템을 쥐고 있는가
 *
 *  입력   : 없음
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → VFS_IsLockedByCrash()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → DebugLog_Flush() → VFS_IsLockedByCrash()
 *  호출하는 곳 : DebugLog_Flush(), DebugLog_EmergencyFlushFromException()
 *  호출하는 함수 : VFS_IsLocked(), DebugLog_IsCrashedTask()
 */
BOOL VFS_IsLockedByCrash(void)
{
    return (VFS_IsLocked() && DebugLog_IsCrashedTask(g_vfsMutex.qwTaskID)) ? TRUE : FALSE;
}

/**
 *  파일이 놓인 디스크 섹터 번호 얻기 (FAT만)
 *
 *  기능   : 디버그 로그가 파일 시스템 없이 바로 쓰려고 미리 알아 둔다
 *  입력   : path (const char*) - 경로 ("C:/폴더/파일")
 *           maxSectors (int) - outLBAs의 칸 수
 *  출력   : outDev (BLOCKDEV**) - 디스크
 *           outLBAs (QWORD*) - 섹터 번호들
 *  반환   : int - 섹터 수, 실패하면 0
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSectorMap()
 *  호출하는 곳 : DebugLog_Init()
 *  호출하는 함수 : vfs_lock(), vfs_resolve_volume(), FATVFS_GetFileSectorMap(), vfs_unlock()
 */
int VFS_GetFileSectorMap(const char* path, BLOCKDEV** outDev, QWORD* outLBAs, int maxSectors)
{
    if (!path || !outDev || !outLBAs || maxSectors <= 0)
        return 0;
    vfs_lock();
    const char* rel = NULL;
    VFS_VOLUME* vol = vfs_resolve_volume(path, &rel);
    int res = 0;
    if (vol && (vol->info.fsType == VFS_FS_FAT32 || vol->info.fsType == VFS_FS_FAT16))
    {
        *outDev = vol->fs.fat.dev;
        res = FATVFS_GetFileSectorMap(&vol->fs.fat, rel, outLBAs, maxSectors);
    }
    vfs_unlock();
    return res;
}

/**
 *  파일 시스템을 잠그고 디스크 섹터에 바로 쓰기
 *
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           lba (QWORD) - 시작 섹터
 *           count (DWORD) - 섹터 수
 *           buf (const void*) - 쓸 데이터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → dbg_flush_internal() → VFS_WriteRawSectors()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → DebugLog_Flush() → dbg_flush_internal() → VFS_WriteRawSectors()
 *  호출하는 곳 : dbg_flush_internal()
 *  호출하는 함수 : vfs_lock(), BlockDev_Write(), vfs_unlock()
 */
BOOL VFS_WriteRawSectors(BLOCKDEV* dev, QWORD lba, DWORD count, const void* buf)
{
    if (!dev || !buf || count == 0)
        return FALSE;
    vfs_lock();
    BOOL ok = BlockDev_Write(dev, lba, count, buf);
    vfs_unlock();
    return ok;
}
