#include "vfs.h"
#include "blockdev.h"
#include "ntfs.h"
#include "exfat.h"
#include "fat32_vfs.h"
#include "../DynamicMemory.h"
#include "../Synchronization.h"
#include "../Utility.h"
#include "../Console.h"
#include "../DebugLog.h"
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

        PARTITION_INFO parts[8];
        int partCount = BlockDev_ScanPartitions(dev, parts, 8);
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
            }

            if (mounted)
            {
                v->info.fsTypeName = vfs_fstype_name(v->info.fsType);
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

    // Prioritize first NTFS volume as default drive C: (system default filesystem = NTFS)
    int firstNtfs = -1;
    int i;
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

int VFS_ListDir(const char* path, VFS_DIRENTRY* entries, int maxEntries)
{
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

BOOL VFS_WriteFile(const char* path, const void* buf, QWORD len)
{
    vfs_lock();
    const char* rel = NULL;
    VFS_VOLUME* vol = vfs_resolve_volume(path, &rel);
    BOOL ok = FALSE;
    if (vol)
    {
        switch (vol->info.fsType)
        {
            case VFS_FS_NTFS:
                ok = NTFS_WriteFile(&vol->fs.ntfs, rel, buf, len);
                break;
            case VFS_FS_EXFAT:
                ok = EXFAT_WriteFile(&vol->fs.exfat, rel, buf, len);
                break;
            case VFS_FS_FAT32:
            case VFS_FS_FAT16:
                ok = FATVFS_WriteFile(&vol->fs.fat, rel, buf, len);
                break;
            default:
                ok = FALSE;
                break;
        }
    }
    vfs_unlock();
    return ok;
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
    VFS_DIRENTRY* entries = (VFS_DIRENTRY*)AllocateMemory(sizeof(*entries) * VFS_MAX_DIR_ENTRIES);
    if (!entries) return FALSE;

    // Hold the recursive VFS mutex across lookup and write.
    vfs_lock();
    int count = VFS_ListDir(parent, entries, VFS_MAX_DIR_ENTRIES);
    BOOL available = count >= 0 && count < VFS_MAX_DIR_ENTRIES;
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
    FreeMemory(entries);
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

BOOL VFS_CopyFile(const char* srcPath, const char* dstPath, QWORD* outBytesCopied)
{
    if (outBytesCopied) *outBytesCopied = 0;
    if (!srcPath || !dstPath)
        return FALSE;

    // Support files up to 4MB in a single copy buffer
    const QWORD kMaxCopySize = 4ULL * 1024ULL * 1024ULL;
    BYTE* buf = (BYTE*)AllocateMemory((size_t)kMaxCopySize);
    if (!buf)
    {
        // Fallback to 512KB buffer if dynamic memory is tight
        buf = (BYTE*)AllocateMemory(512 * 1024);
        if (!buf) return FALSE;
        QWORD bytesRead = 0;
        if (!VFS_ReadFile(srcPath, buf, 512 * 1024, &bytesRead))
        {
            FreeMemory(buf);
            return FALSE;
        }
        BOOL ok = VFS_WriteFile(dstPath, buf, bytesRead);
        FreeMemory(buf);
        if (ok && outBytesCopied) *outBytesCopied = bytesRead;
        return ok;
    }

    QWORD bytesRead = 0;
    if (!VFS_ReadFile(srcPath, buf, kMaxCopySize, &bytesRead))
    {
        FreeMemory(buf);
        return FALSE;
    }

    BOOL ok = VFS_WriteFile(dstPath, buf, bytesRead);
    FreeMemory(buf);
    if (ok && outBytesCopied) *outBytesCopied = bytesRead;
    return ok;
}

void VFS_PrintVolumes(void)
{
    Printf("================ Storage Volumes (NTFS / exFAT / FAT32) ================\n");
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
    VFS_DIRENTRY dummy;
    return (VFS_ListDir(path, &dummy, 1) >= 0) ? TRUE : FALSE;
}

static void vfs_join_path(const char* dir, const char* name, char* out, int maxLen)
{
    int len = (int)strlen(dir);
    if (len >= maxLen - 2) len = maxLen - 2;
    MemCpy(out, dir, len);
    if (len > 0 && out[len - 1] != '/' && out[len - 1] != '\\')
        out[len++] = '/';
    int nlen = (int)strlen(name);
    if (len + nlen >= maxLen) nlen = maxLen - 1 - len;
    if (nlen > 0)
        MemCpy(out + len, name, nlen);
    out[len + nlen] = '\0';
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
    if (!path) return 0;
    char parent[VFS_MAX_PATH];
    char leaf[VFS_MAX_NAME];
    int len = (int)strlen(path);
    if (len >= VFS_MAX_PATH) len = VFS_MAX_PATH - 1;
    MemCpy(parent, path, len);
    parent[len] = '\0';
    while (len > 3 && (parent[len - 1] == '/' || parent[len - 1] == '\\'))
        parent[--len] = '\0';

    int lastSlash = -1, i;
    for (i = 0; i < len; i++)
    {
        if (parent[i] == '/' || parent[i] == '\\')
            lastSlash = i;
    }
    if (lastSlash < 0)
        return 0;

    int leafLen = len - lastSlash - 1;
    if (leafLen <= 0 || leafLen >= VFS_MAX_NAME)
        return 0;
    MemCpy(leaf, parent + lastSlash + 1, leafLen);
    leaf[leafLen] = '\0';
    parent[lastSlash + 1] = '\0';

    VFS_DIRENTRY* entries = (VFS_DIRENTRY*)AllocateMemory(sizeof(VFS_DIRENTRY) * VFS_MAX_DIR_ENTRIES);
    if (!entries)
        return 0;
    int cnt = VFS_ListDir(parent, entries, VFS_MAX_DIR_ENTRIES);
    QWORD sz = 0;
    for (i = 0; i < cnt; i++)
    {
        if (entries[i].isDir) continue;
        const char* a = entries[i].name;
        const char* b = leaf;
        while (*a && *b && vfs_toupper(*a) == vfs_toupper(*b)) { a++; b++; }
        if (*a == '\0' && *b == '\0')
        {
            sz = entries[i].size;
            break;
        }
    }
    FreeMemory(entries);
    return sz;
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

    VFS_DIRENTRY* entries = (VFS_DIRENTRY*)AllocateMemory(sizeof(VFS_DIRENTRY) * VFS_MAX_DIR_ENTRIES);
    if (!entries)
        return;

    int count = VFS_ListDir(path, entries, VFS_MAX_DIR_ENTRIES);
    int i;
    for (i = 0; i < count; i++)
    {
        if (entries[i].isDir)
        {
            char child[VFS_MAX_PATH];
            vfs_join_path(path, entries[i].name, child, sizeof(child));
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

static BOOL vfs_copy_file_progress(const char* srcPath, const char* dstPath,
                                   QWORD* outBytesCopied, VFS_PROG_CTX* prog)
{
    if (outBytesCopied) *outBytesCopied = 0;
    if (!srcPath || !dstPath)
        return FALSE;

    vfs_emit_progress(prog, srcPath, 0);

    QWORD fileSize = VFS_GetFileSize(srcPath);
    QWORD bufCap = (fileSize > 0) ? fileSize : (4ULL * 1024ULL * 1024ULL);
    if (bufCap > 64ULL * 1024ULL * 1024ULL)
        bufCap = 64ULL * 1024ULL * 1024ULL;
    BYTE* buf = (BYTE*)AllocateMemory((size_t)bufCap);
    if (!buf)
    {
        bufCap = 4ULL * 1024ULL * 1024ULL;
        buf = (BYTE*)AllocateMemory((size_t)bufCap);
        if (!buf)
        {
            bufCap = 512ULL * 1024ULL;
            buf = (BYTE*)AllocateMemory((size_t)bufCap);
            if (!buf)
                return FALSE;
        }
    }

    QWORD bytesRead = 0;
    if (!VFS_ReadFile(srcPath, buf, bufCap, &bytesRead))
    {
        FreeMemory(buf);
        return FALSE;
    }

    // Report mid-copy (read complete, writing to destination)
    vfs_emit_progress(prog, srcPath, bytesRead / 2);

    BOOL ok = VFS_WriteFile(dstPath, buf, bytesRead);
    FreeMemory(buf);
    if (!ok)
        return FALSE;

    if (outBytesCopied) *outBytesCopied = bytesRead;
    if (prog)
    {
        prog->bytesDone += bytesRead;
        prog->itemsDone++;
        vfs_emit_progress(prog, srcPath, 0);
    }
    return TRUE;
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

    VFS_DIRENTRY* entries = (VFS_DIRENTRY*)AllocateMemory(sizeof(VFS_DIRENTRY) * VFS_MAX_DIR_ENTRIES);
    if (!entries)
        return FALSE;

    int count = VFS_ListDir(srcPath, entries, VFS_MAX_DIR_ENTRIES);
    if (count < 0)
    {
        FreeMemory(entries);
        return FALSE;
    }

    BOOL ok = TRUE;
    int i;
    for (i = 0; i < count; i++)
    {
        char childSrc[VFS_MAX_PATH];
        char childDst[VFS_MAX_PATH];
        vfs_join_path(srcPath, entries[i].name, childSrc, sizeof(childSrc));
        vfs_join_path(dstPath, entries[i].name, childDst, sizeof(childDst));

        if (!vfs_copy_recursive_impl(childSrc, childDst, depth + 1, outFiles, outDirs, prog))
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

    VFS_DIRENTRY* entries = (VFS_DIRENTRY*)AllocateMemory(sizeof(VFS_DIRENTRY) * VFS_MAX_DIR_ENTRIES);
    if (!entries)
        return FALSE;

    int count = VFS_ListDir(path, entries, VFS_MAX_DIR_ENTRIES);
    if (count < 0)
    {
        FreeMemory(entries);
        return FALSE;
    }

    int i;
    for (i = 0; i < count; i++)
    {
        char childPath[VFS_MAX_PATH];
        vfs_join_path(path, entries[i].name, childPath, sizeof(childPath));
        if (!vfs_delete_recursive_impl(childPath, depth + 1, outFiles, outDirs))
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
