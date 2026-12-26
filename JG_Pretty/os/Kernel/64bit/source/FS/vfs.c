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

typedef struct
{
    VFS_VOLUME_INFO info;
    disk_t* usbDisk;
    union
    {
        NTFS_VOLUME  ntfs;
        EXFAT_VOLUME exfat;
        FAT_VOLUME   fat;
        EXT_VOLUME   ext;
    } fs;
} VFS_VOLUME;

static VFS_VOLUME g_volumes[VFS_MAX_VOLUMES];
static int        g_volumeCount = 0;
static char       g_defaultDrive = 'C';
static MUTEX      g_vfsMutex;
static BOOL       g_vfsMutexInit = FALSE;
static BOOL       g_vfsInitialized = FALSE;
static volatile DWORD g_vfsGeneration = 0;
static SPINLOCK g_volumeSnapshotLock;
static VFS_VOLUME_INFO g_volumeSnapshot[VFS_MAX_VOLUMES];
static int g_volumeSnapshotCount;

static void vfs_publish_volume_snapshot(void)
{
    LockForSpinLock(&g_volumeSnapshotLock);
    for (int i = 0; i < g_volumeCount; ++i)
        g_volumeSnapshot[i] = g_volumes[i].info;
    g_volumeSnapshotCount = g_volumeCount;
    UnlockForSpinLock(&g_volumeSnapshotLock);
    g_vfsGeneration++;
}

int VFS_CopyVolumeSnapshot(VFS_VOLUME_INFO* volumes)
{
    LockForSpinLock(&g_volumeSnapshotLock);
    int count = g_volumeSnapshotCount;
    MemCpy(volumes, g_volumeSnapshot, count * sizeof(*volumes));
    UnlockForSpinLock(&g_volumeSnapshotLock);
    return count;
}

// With the shared folders of other computers. Only for lists that the user sees: a search on all drives must not
// wait for a server.
int VFS_CopyAllVolumes(VFS_VOLUME_INFO* volumes)
{
    return SMB_AddVolumes(volumes, VFS_CopyVolumeSnapshot(volumes));
}

void VFS_VolumesChanged(void) { g_vfsGeneration++; }

static void vfs_lock(void)
{
    if (!g_vfsMutexInit)
    {
        InitializeMutex(&g_vfsMutex);
        g_vfsMutexInit = TRUE;
    }
    Lock(&g_vfsMutex);
}

static void vfs_unlock(void)
{
    Unlock(&g_vfsMutex);
}

static char vfs_toupper(char c)
{
    if (c >= 'a' && c <= 'z') return (char)(c - 'a' + 'A');
    return c;
}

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

BOOL VFS_IsInitialized(void)
{
    return g_vfsInitialized;
}

DWORD VFS_GetGeneration(void)
{
    return g_vfsGeneration;
}

void VFS_RescanAll(void)
{
    vfs_lock();

    g_volumeCount = 0;
    MemSet(g_volumes, 0, sizeof(g_volumes));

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
            MemSet(v, 0, sizeof(*v));

            BOOL mounted = FALSE;
            if (NTFS_Probe(dev, parts[p].startLBA))
            {
                if (NTFS_Mount(&v->fs.ntfs, dev, parts[p].startLBA, parts[p].sectorCount))
                {
                    v->info.fsType = VFS_FS_NTFS;
                    MemCpy(v->info.label, v->fs.ntfs.label, sizeof(v->info.label));
                    mounted = TRUE;
                }
            }
            else if (EXFAT_Probe(dev, parts[p].startLBA))
            {
                if (EXFAT_Mount(&v->fs.exfat, dev, parts[p].startLBA, parts[p].sectorCount))
                {
                    v->info.fsType = VFS_FS_EXFAT;
                    MemCpy(v->info.label, v->fs.exfat.label, sizeof(v->info.label));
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
                        MemCpy(v->info.label, v->fs.fat.label, sizeof(v->info.label));
                        mounted = TRUE;
                    }
                }
                else if (EXT_Probe(dev, parts[p].startLBA) &&
                         EXT_Mount(&v->fs.ext, dev, parts[p].startLBA, parts[p].sectorCount))
                {
                    v->info.fsType = VFS_FS_EXT;
                    MemCpy(v->info.label, v->fs.ext.label, sizeof(v->info.label));
                    mounted = TRUE;
                }
            }

            if (mounted)
            {
                v->info.fsTypeName = (v->info.fsType != VFS_FS_EXT) ? vfs_fstype_name(v->info.fsType)
                                     : (v->fs.ext.version == 4) ? "ext4" : (v->fs.ext.version == 3) ? "ext3" : "ext2";
                v->info.bus = dev->bus;
                v->usbDisk = (dev->bus == BLOCKDEV_BUS_USB) ? dev->ctx : NULL;
                v->info.busName = BlockDev_BusName(dev->bus);
                MemCpy(v->info.devName, dev->name, sizeof(v->info.devName));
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

    // Prioritize first NTFS volume as default drive C: (system default filesystem = NTFS)
    int firstNtfs = -1;
    for (i = 0; i < g_volumeCount; i++)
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
    vfs_publish_volume_snapshot();

    vfs_unlock();
}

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
    MemSet(&g_volumes[writeIndex], 0, (g_volumeCount - writeIndex) * sizeof(VFS_VOLUME));
    g_volumeCount = writeIndex;
    g_defaultDrive = writeIndex ? g_volumes[0].info.letter : 'C';
    if (writeIndex) g_volumes[0].info.isSystemDefault = TRUE;
    vfs_publish_volume_snapshot();
}

void VFS_AttachUSBDisk(disk_t* disk)
{
    vfs_lock();
    deviceManager_attachDisk(disk);
    if (g_vfsInitialized) VFS_RescanAll();
    vfs_unlock();
}

void VFS_DetachUSBDisk(disk_t* disk)
{
    DebugLog_DetachUSBDisk(disk);
    vfs_lock();
    deviceManager_destructDisk(disk);
    vfs_remove_usb_volumes(disk);
    vfs_unlock();
    DebugLog_Write("VFS", "USB disk detached ptr=0x%Q vols=%d", (QWORD)disk, g_volumeCount);
}

BOOL VFS_EjectUSB(char drive)
{
    BOOL ok = FALSE;
    vfs_lock();
    for (int i = 0; i < g_volumeCount; i++)
    {
        disk_t* disk = g_volumes[i].usbDisk;
        if (g_volumes[i].info.letter != vfs_toupper(drive) || !disk) continue;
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

int VFS_GetVolumeCount(void)
{
    return g_volumeCount;
}

BOOL VFS_GetVolumeInfo(int index, VFS_VOLUME_INFO* outInfo)
{
    if (!outInfo) return FALSE;
    vfs_lock();
    BOOL found = index >= 0 && index < g_volumeCount;
    if (found) *outInfo = g_volumes[index].info;
    vfs_unlock();
    return found;
}

char VFS_GetDefaultDriveLetter(void)
{
    return g_defaultDrive;
}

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

DWORD VFS_CountClearBits(const BYTE* bits, DWORD count)
{
    static const BYTE clear[16] = {4, 3, 3, 2, 3, 2, 2, 1, 3, 2, 2, 1, 2, 1, 1, 0};
    DWORD i, n = 0;
    for (i = 0; i + 8 <= count; i += 8) n += clear[bits[i / 8] & 15] + clear[bits[i / 8] >> 4];
    for (; i < count; i++) if (!(bits[i / 8] & (1U << (i & 7)))) n++;
    return n;
}

BOOL VFS_GetSpace(const char* path, QWORD* outFree, QWORD* outTotal)
{
    if (SMB_IsPath(path)) return SMB_GetSpace(path, outFree, outTotal);
    const char* rel = NULL;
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
    if (freeBytes == ~0ULL) return FALSE;
    *outFree = freeBytes;
    *outTotal = total;
    return TRUE;
}

static QWORD vfs_seconds(int y, int mo, int d, int h, int mi, int s)
{
    if (mo <= 2) { y--; mo += 12; }
    QWORD days = 365ULL * y + y / 4 - y / 100 + y / 400 + (153 * (mo - 3) + 2) / 5 + d - 1 - 719468;
    return days * 86400 + h * 3600 + mi * 60 + s;
}

// The clock chip is asked once a minute at most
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

QWORD VFS_FromDosTime(DWORD t)
{
    int mo = (t >> 21) & 15, d = (t >> 16) & 31;
    if (mo < 1 || mo > 12 || d < 1) return 0;
    return vfs_seconds(1980 + (int)(t >> 25), mo, d, (t >> 11) & 31, (t >> 5) & 63, (t & 31) * 2);
}

DWORD VFS_ToDosTime(QWORD sec)
{
    QWORD z = sec / 86400 + 719468;
    DWORD era = (DWORD)(z / 146097), doe = (DWORD)(z % 146097);
    DWORD yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    DWORD mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, mo = mp < 10 ? mp + 3 : mp - 9;
    DWORD y = yoe + era * 400 + (mo <= 2 ? 1 : 0), rest = (DWORD)(sec % 86400);
    if (y < 1980 || y > 2107) return (1U << 21) | (1U << 16);
    return ((y - 1980) << 25) | (mo << 21) | (d << 16) | ((rest / 3600) << 11) | ((rest / 60 % 60) << 5) | (rest % 60 / 2);
}

QWORD VFS_FromNtTime(QWORD t)
{
    QWORD sec = t / 10000000ULL + VFS_UTC_OFFSET;
    return sec > VFS_NT_EPOCH ? sec - VFS_NT_EPOCH : 0;
}

QWORD VFS_ToNtTime(QWORD sec) { return (sec + VFS_NT_EPOCH - VFS_UTC_OFFSET) * 10000000ULL; }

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

BOOL VFS_ReadFile(const char* path, void* buf, QWORD maxLen, QWORD* outBytesRead)
{
    return VFS_ReadFileAt(path, 0, buf, maxLen, outBytesRead);
}

// =============================================================================
// Writing a file in pieces. The volume is locked only during each step, and looked up again every time,
// because a disk can be removed in between.
// =============================================================================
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

// A shared folder: the file is written under another name next to its place and gets its own name when it is complete
static void vfs_smb_temp(const VFS_WRITER* w, char* temp)
{
    int i, name = 0;
    for (i = 0; w->rel[i]; i++) if (w->rel[i] == '/' || w->rel[i] == '\\' || w->rel[i] == ':') name = i + 1;
    MemCpy(temp, w->rel, name);
    SPrintf(temp + name, "~jg%x.tmp", w->job.seq);
}

static BOOL vfs_smb_open(VFS_WRITER* w, const char* path, QWORD len)
{
    static volatile DWORD number = 0;
    char temp[VFS_MAX_PATH + 24];
    MemCpy(w->rel, path, strlen(path) + 1);
    w->fsType = VFS_FS_SMB;
    w->job.len = len;
    w->job.seq = (DWORD)GetTickCount() * 16 + (number++ & 15);
    vfs_smb_temp(w, temp);
    w->open = strlen(temp) < VFS_MAX_PATH && SMB_WriteAt(temp, 0, NULL, 0, TRUE);
    return w->open;
}

BOOL VFS_WriterOpen(VFS_WRITER* w, const char* path, QWORD len)
{
    MemSet(w, 0, sizeof(*w));
    if (!path || strlen(path) >= VFS_MAX_PATH) return FALSE;
    if (SMB_IsPath(path)) return vfs_smb_open(w, path, len);
    vfs_lock();
    const char* rel = NULL;
    VFS_VOLUME* vol = vfs_resolve_volume(path, &rel);
    BOOL ok = FALSE;
    if (vol)
    {
        MemCpy(w->rel, rel, strlen(rel) + 1);
        MemCpy(w->devName, vol->info.devName, sizeof(w->devName));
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

// All pieces but the last one must be a multiple of 4096 bytes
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

DWORD VFS_GetDriverFolderChanges(void) { return g_driverFolderChanges; }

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

// Publish the file. FALSE (and nothing left behind) if not all of its bytes were written.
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

// The file can be deleted or replaced at any time, and its clusters given to another file. So it is looked up
// before every write; the file systems keep their map when nothing changed.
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

BOOL VFS_UpdaterOpen(VFS_WRITER* w, const char* path)
{
    MemSet(w, 0, sizeof(*w));
    if (!path || strlen(path) >= VFS_MAX_PATH) return FALSE;
    if (SMB_IsPath(path))
    {
        VFS_DIRENTRY st;
        MemCpy(w->rel, path, strlen(path) + 1);
        w->fsType = VFS_FS_SMB;
        w->open = VFS_Stat(path, &st) && !st.isDir;
        w->job.len = w->open ? st.size : 0;
        return w->open;
    }
    vfs_lock();
    const char* rel = NULL;
    VFS_VOLUME* vol = vfs_resolve_volume(path, &rel);
    if (vol)
    {
        MemCpy(w->rel, rel, strlen(rel) + 1);
        MemCpy(w->devName, vol->info.devName, sizeof(w->devName));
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

void VFS_UpdaterClose(VFS_WRITER* w)
{
    if (w->job.map) FreeMemory(w->job.map);
    w->job.map = NULL;
    w->open = FALSE;
}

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
        MemCpy(edge + in4, in, (int)n);
        ok = vfs_updater_chunk(w, vol, start, edge, have);
        in += n; offset += n; len -= n;
    }
    if (edge) FreeMemory(edge);
    vfs_unlock();
    return ok;
}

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

// Name, type and size of one file or directory. The name is not set on every file system.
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

// All entries of a directory in a buffer for FreeMemory(). NULL if not all of them can be read.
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

    MemCpy(parent, path, split + 1);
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

BOOL VFS_WriteNewFile(const char* path, const void* buf, QWORD len)
{
    return vfs_create_new(path, buf, len, FALSE);
}

BOOL VFS_CreateNewDir(const char* path)
{
    return vfs_create_new(path, NULL, 0, TRUE);
}

BOOL VFS_DeleteFile(const char* path)
{
    if (SMB_IsPath(path)) return SMB_Delete(path, FALSE);
    vfs_lock();
    const char* rel = NULL;
    VFS_VOLUME* vol = vfs_resolve_volume(path, &rel);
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

void VFS_PrintVolumes(void)
{
    Printf("================ Storage Volumes (NTFS / exFAT / FAT / ext) ================\n");
    if (g_volumeCount == 0)
    {
        Printf("  No volumes detected. Try 'rescan'.\n");
        return;
    }
    int i;
    for (i = 0; i < g_volumeCount; i++)
    {
        const VFS_VOLUME_INFO* vi = &g_volumes[i].info;
        Printf("  %c: [%s] %s(%s) Label=%s (%d MB)%s\n",
               vi->letter,
               vi->fsTypeName,
               vi->busName,
               vi->devName,
               vi->label,
               (int)vi->sizeMB,
               vi->isSystemDefault ? " [DEFAULT]" : "");
    }
    Printf("Total Mounted Volumes: %d (Default Drive: %c:)\n", g_volumeCount, g_defaultDrive);
}

BOOL VFS_CreateDir(const char* path)
{
    if (SMB_IsPath(path)) return SMB_CreateDir(path);
    vfs_lock();
    const char* rel = NULL;
    VFS_VOLUME* vol = vfs_resolve_volume(path, &rel);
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

BOOL VFS_DeleteDir(const char* path)
{
    if (SMB_IsPath(path)) return SMB_Delete(path, TRUE);
    vfs_lock();
    const char* rel = NULL;
    VFS_VOLUME* vol = vfs_resolve_volume(path, &rel);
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

BOOL VFS_IsDirectory(const char* path)
{
    VFS_DIRENTRY st;
    return VFS_Stat(path, &st) && st.isDir;
}

// FALSE if the path would be too long. A shortened path could name another file.
static BOOL vfs_join_path(const char* dir, const char* name, char* out, int maxLen)
{
    int len = (int)strlen(dir);
    int nlen = (int)strlen(name);
    if (len + nlen + 2 > maxLen) return FALSE;
    MemCpy(out, dir, len);
    if (len > 0 && out[len - 1] != '/' && out[len - 1] != '\\')
        out[len++] = '/';
    MemCpy(out + len, name, nlen + 1);
    return TRUE;
}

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

static void vfs_emit_progress(VFS_PROG_CTX* prog, const char* item, QWORD extraBytes)
{
    if (!prog || !prog->cb)
        return;
    QWORD bDone = prog->bytesDone + extraBytes;
    if (prog->bytesTotal > 0 && bDone > prog->bytesTotal)
        bDone = prog->bytesTotal;
    prog->cb(item, bDone, prog->bytesTotal, prog->itemsDone, prog->itemsTotal, prog->userData);
}

QWORD VFS_GetFileSize(const char* path)
{
    VFS_DIRENTRY st;
    return (VFS_Stat(path, &st) && !st.isDir) ? st.size : 0;
}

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

static QWORD vfs_copy_buffer(BYTE** outBuf)
{
    QWORD cap;
    for (cap = 4ULL * 1024 * 1024; cap >= 64 * 1024; cap /= 4)
        if ((*outBuf = (BYTE*)AllocateMemory(cap)) != NULL) return cap;
    return 0;
}

// Do both paths name the same file? "/a", "C:/a" and "c:\A" do.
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

// Copy a file of any size in pieces. The destination appears (or is replaced) only when all bytes are written.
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

BOOL VFS_CopyFile(const char* srcPath, const char* dstPath, QWORD* outBytesCopied)
{
    return vfs_copy_file_progress(srcPath, dstPath, outBytesCopied, NULL);
}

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

BOOL VFS_CopyRecursiveWithProgress(const char* srcPath, const char* dstPath,
                                   int* outFilesCopied, int* outDirsCopied,
                                   VFS_PROGRESS_CALLBACK cb, void* userData)
{
    if (outFilesCopied) *outFilesCopied = 0;
    if (outDirsCopied) *outDirsCopied = 0;

    VFS_PROG_CTX prog;
    MemSet(&prog, 0, sizeof(prog));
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

BOOL VFS_CopyRecursive(const char* srcPath, const char* dstPath, int* outFilesCopied, int* outDirsCopied)
{
    return VFS_CopyRecursiveWithProgress(srcPath, dstPath, outFilesCopied, outDirsCopied, NULL, NULL);
}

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

BOOL VFS_DeleteRecursive(const char* path, int* outFilesDeleted, int* outDirsDeleted)
{
    if (outFilesDeleted) *outFilesDeleted = 0;
    if (outDirsDeleted) *outDirsDeleted = 0;
    return vfs_delete_recursive_impl(path, 0, outFilesDeleted, outDirsDeleted);
}

BOOL VFS_Rename(const char* oldPath, const char* newPath)
{
    if (!oldPath || !newPath) return FALSE;
    if (SMB_IsPath(oldPath) || SMB_IsPath(newPath))
        return (!vfs_path_is_prefix(oldPath, newPath) || vfs_paths_equal(oldPath, newPath)) && SMB_Rename(oldPath, newPath, FALSE);
    vfs_lock();
    const char *from = NULL, *to = NULL;
    VFS_VOLUME* vol = vfs_resolve_volume(oldPath, &from);
    BOOL ok = FALSE;
    if (vol && vfs_resolve_volume(newPath, &to) == vol && (!vfs_path_is_prefix(oldPath, newPath) || vfs_paths_equal(oldPath, newPath)))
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

BOOL VFS_MoveRecursive(const char* srcPath, const char* dstPath, int* outFilesMoved, int* outDirsMoved)
{
    return VFS_MoveRecursiveWithProgress(srcPath, dstPath, outFilesMoved, outDirsMoved, NULL, NULL);
}

BOOL VFS_IsLocked(void)
{
    return g_vfsMutexInit ? g_vfsMutex.bLockFlag : FALSE;
}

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

void VFS_Release(void)
{
    vfs_unlock();
}

BOOL VFS_IsLockedByCrash(void)
{
    return (VFS_IsLocked() && DebugLog_IsCrashedTask(g_vfsMutex.qwTaskID)) ? TRUE : FALSE;
}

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

BOOL VFS_WriteRawSectors(BLOCKDEV* dev, QWORD lba, DWORD count, const void* buf)
{
    if (!dev || !buf || count == 0)
        return FALSE;
    vfs_lock();
    BOOL ok = BlockDev_Write(dev, lba, count, buf);
    vfs_unlock();
    return ok;
}
