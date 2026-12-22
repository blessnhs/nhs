#include "exfat.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../DebugLog.h"

#pragma pack(push, 1)
typedef struct
{
    BYTE  jumpBoot[3];
    char  fsName[8];                 // "EXFAT   "
    BYTE  mustBeZero[53];
    QWORD partitionOffset;           // +64
    QWORD volumeLength;              // +72
    DWORD fatOffset;                 // +80
    DWORD fatLength;                 // +84
    DWORD clusterHeapOffset;         // +88
    DWORD clusterCount;              // +92
    DWORD rootDirFirstCluster;       // +96
    DWORD volumeSerial;              // +100
    WORD  fsRevision;                // +104
    WORD  volumeFlags;               // +106
    BYTE  bytesPerSectorShift;       // +108
    BYTE  sectorsPerClusterShift;    // +109
    BYTE  numberOfFats;              // +110
    BYTE  driveSelect;               // +111
    BYTE  percentInUse;              // +112
    BYTE  reserved[7];
} EXFAT_BOOT_SECTOR;

typedef struct
{
    BYTE  entryType;                 // 0x81
    BYTE  bitmapFlags;
    BYTE  reserved[18];
    DWORD firstCluster;
    QWORD dataLength;
} EXFAT_BITMAP_ENTRY;

typedef struct
{
    BYTE  entryType;                 // 0x83
    BYTE  charCount;
    WORD  label[11];
    BYTE  reserved[8];
} EXFAT_LABEL_ENTRY;

typedef struct
{
    BYTE  entryType;                 // 0x85
    BYTE  secondaryCount;
    WORD  setChecksum;
    WORD  fileAttributes;            // 0x10 = Dir, 0x20 = Archive
    WORD  reserved1;
    DWORD createTimestamp;
    DWORD modifyTimestamp;
    DWORD accessTimestamp;
    BYTE  create10ms;
    BYTE  modify10ms;
    BYTE  createUtcOff;
    BYTE  modifyUtcOff;
    BYTE  accessUtcOff;
    BYTE  reserved2[7];
} EXFAT_FILE_ENTRY;

typedef struct
{
    BYTE  entryType;                 // 0xC0
    BYTE  flags;                     // bit0=AllocPossible(1), bit1=NoFatChain(2)
    BYTE  reserved1;
    BYTE  nameLength;
    WORD  nameHash;
    WORD  reserved2;
    QWORD validDataLength;
    DWORD reserved3;
    DWORD firstCluster;
    QWORD dataLength;
} EXFAT_STREAM_ENTRY;

typedef struct
{
    BYTE  entryType;                 // 0xC1
    BYTE  flags;
    WORD  fileName[15];
} EXFAT_NAME_ENTRY;
#pragma pack(pop)

#define EXFAT_EOC           0xFFFFFFFFU
#define EXFAT_FLAG_ALLOC    0x01
#define EXFAT_FLAG_NOFAT    0x02

static char exfat_toupper(char c)
{
    if (c >= 'a' && c <= 'z') return (char)(c - 'a' + 'A');
    return c;
}

static int exfat_stricmp(const char* a, const char* b)
{
    while (*a && *b)
    {
        char ca = exfat_toupper(*a++);
        char cb = exfat_toupper(*b++);
        if (ca != cb) return (int)(BYTE)ca - (int)(BYTE)cb;
    }
    return (int)(BYTE)exfat_toupper(*a) - (int)(BYTE)exfat_toupper(*b);
}

static WORD exfat_name_hash(const char* asciiName, int len)
{
    WORD hash = 0;
    int i;
    for (i = 0; i < len; i++)
    {
        WORD uc = (WORD)(BYTE)exfat_toupper(asciiName[i]);
        BYTE b0 = (BYTE)(uc & 0xFF);
        BYTE b1 = (BYTE)(uc >> 8);
        hash = (WORD)(((hash & 1) ? 0x8000 : 0) + (hash >> 1) + b0);
        hash = (WORD)(((hash & 1) ? 0x8000 : 0) + (hash >> 1) + b1);
    }
    return hash;
}

static WORD exfat_entry_set_checksum(const BYTE* entries, DWORD totalBytes)
{
    WORD sum = 0;
    DWORD i;
    for (i = 0; i < totalBytes; i++)
    {
        if (i == 2 || i == 3)
            continue;
        sum = (WORD)(((sum & 1) ? 0x8000 : 0) + (sum >> 1) + entries[i]);
    }
    return sum;
}

static QWORD exfat_cluster_lba(const EXFAT_VOLUME* vol, DWORD cluster)
{
    return vol->partStartLBA + vol->clusterHeapOffset + (QWORD)(cluster - 2) * vol->sectorsPerCluster;
}

static BOOL exfat_read_cluster(const EXFAT_VOLUME* vol, DWORD cluster, void* buf)
{
    if (cluster < 2 || cluster >= vol->clusterCount + 2)
        return FALSE;
    return BlockDev_Read(vol->dev, exfat_cluster_lba(vol, cluster), vol->sectorsPerCluster, buf);
}

static BOOL exfat_write_cluster(const EXFAT_VOLUME* vol, DWORD cluster, const void* buf)
{
    if (cluster < 2 || cluster >= vol->clusterCount + 2)
        return FALSE;
    return BlockDev_Write(vol->dev, exfat_cluster_lba(vol, cluster), vol->sectorsPerCluster, buf);
}

static DWORD exfat_fat_get(const EXFAT_VOLUME* vol, DWORD cluster)
{
    if (cluster < 2 || cluster >= vol->clusterCount + 2)
        return EXFAT_EOC;
    DWORD byteOff = cluster * 4;
    DWORD secOff = byteOff / vol->bytesPerSector;
    DWORD inSec = byteOff % vol->bytesPerSector;
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return EXFAT_EOC;
    DWORD val = EXFAT_EOC;
    if (BlockDev_Read(vol->dev, vol->partStartLBA + vol->fatOffset + secOff, 1, sec))
        val = *(DWORD*)(sec + inSec);
    FreeMemory(sec);
    return val;
}

static BOOL exfat_fat_set(const EXFAT_VOLUME* vol, DWORD cluster, DWORD val)
{
    if (cluster < 2 || cluster >= vol->clusterCount + 2)
        return FALSE;
    DWORD byteOff = cluster * 4;
    DWORD secOff = byteOff / vol->bytesPerSector;
    DWORD inSec = byteOff % vol->bytesPerSector;
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return FALSE;
    QWORD lba = vol->partStartLBA + vol->fatOffset + secOff;
    BOOL ok = FALSE;
    if (BlockDev_Read(vol->dev, lba, 1, sec))
    {
        *(DWORD*)(sec + inSec) = val;
        ok = BlockDev_Write(vol->dev, lba, 1, sec);
    }
    FreeMemory(sec);
    return ok;
}

static DWORD exfat_next_cluster(const EXFAT_VOLUME* vol, DWORD cur, BOOL noFatChain)
{
    if (noFatChain)
    {
        if (cur + 1 < vol->clusterCount + 2)
            return cur + 1;
        return EXFAT_EOC;
    }
    DWORD nxt = exfat_fat_get(vol, cur);
    if (nxt < 2 || nxt >= 0xFFFFFFF7U)
        return EXFAT_EOC;
    return nxt;
}

// =============================================================================
// Allocation Bitmap operations
// =============================================================================
static BOOL exfat_bmp_set(EXFAT_VOLUME* vol, DWORD cluster, BOOL used)
{
    if (vol->bitmapCluster < 2 || cluster < 2 || cluster >= vol->clusterCount + 2)
        return FALSE;
    DWORD bitIdx = cluster - 2;
    DWORD byteIdx = bitIdx / 8;
    DWORD secIdx = byteIdx / vol->bytesPerSector;
    DWORD inSec = byteIdx % vol->bytesPerSector;

    QWORD lba = exfat_cluster_lba(vol, vol->bitmapCluster) + secIdx;
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return FALSE;
    BOOL ok = FALSE;
    if (BlockDev_Read(vol->dev, lba, 1, sec))
    {
        BYTE mask = (BYTE)(1U << (bitIdx & 7));
        if (used) sec[inSec] |= mask;
        else      sec[inSec] &= (BYTE)~mask;
        ok = BlockDev_Write(vol->dev, lba, 1, sec);
    }
    FreeMemory(sec);
    return ok;
}

static DWORD exfat_alloc_cluster(EXFAT_VOLUME* vol)
{
    if (vol->bitmapCluster < 2)
        return 0;
    DWORD totalBmpBytes = (vol->clusterCount + 7) / 8;
    DWORD bmpSectors = (totalBmpBytes + vol->bytesPerSector - 1) / vol->bytesPerSector;
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return 0;

    DWORD s;
    for (s = 0; s < bmpSectors; s++)
    {
        QWORD lba = exfat_cluster_lba(vol, vol->bitmapCluster) + s;
        if (!BlockDev_Read(vol->dev, lba, 1, sec))
            break;
        DWORD b;
        for (b = 0; b < vol->bytesPerSector; b++)
        {
            if (sec[b] == 0xFF)
                continue;
            int bit;
            for (bit = 0; bit < 8; bit++)
            {
                if (!(sec[b] & (1U << bit)))
                {
                    DWORD idx = (s * vol->bytesPerSector + b) * 8 + (DWORD)bit;
                    if (idx >= vol->clusterCount)
                    {
                        FreeMemory(sec);
                        return 0;
                    }
                    sec[b] |= (BYTE)(1U << bit);
                    if (BlockDev_Write(vol->dev, lba, 1, sec))
                    {
                        FreeMemory(sec);
                        return idx + 2;
                    }
                    FreeMemory(sec);
                    return 0;
                }
            }
        }
    }
    FreeMemory(sec);
    return 0;
}

static void exfat_free_chain(EXFAT_VOLUME* vol, DWORD firstCluster, QWORD dataLen, BOOL noFatChain)
{
    if (firstCluster < 2)
        return;
    DWORD clusters = (dataLen == 0) ? 1 : (DWORD)((dataLen + vol->clusterSize - 1) / vol->clusterSize);
    DWORD cur = firstCluster;
    DWORD i;
    for (i = 0; i < clusters && cur >= 2 && cur < vol->clusterCount + 2; i++)
    {
        DWORD nxt = noFatChain ? (cur + 1) : exfat_fat_get(vol, cur);
        exfat_bmp_set(vol, cur, FALSE);
        if (!noFatChain)
            exfat_fat_set(vol, cur, 0);
        if (!noFatChain && (nxt < 2 || nxt >= 0xFFFFFFF7U))
            break;
        cur = nxt;
    }
}

// =============================================================================
// Probe & Mount
// =============================================================================
BOOL EXFAT_Probe(BLOCKDEV* dev, QWORD partStartLBA)
{
    BYTE* sec = (BYTE*)AllocateMemory(512);
    if (!sec) return FALSE;
    BOOL ok = FALSE;
    if (BlockDev_Read(dev, partStartLBA, 1, sec))
    {
        if (MemCmp(sec + 3, "EXFAT   ", 8) == 0 && sec[510] == 0x55 && sec[511] == 0xAA)
            ok = TRUE;
    }
    FreeMemory(sec);
    return ok;
}

BOOL EXFAT_Mount(EXFAT_VOLUME* vol, BLOCKDEV* dev, QWORD partStartLBA, QWORD sectorCount)
{
    MemSet(vol, 0, sizeof(EXFAT_VOLUME));
    BYTE* sec = (BYTE*)AllocateMemory(512);
    if (!sec) return FALSE;
    if (!BlockDev_Read(dev, partStartLBA, 1, sec))
    {
        FreeMemory(sec);
        return FALSE;
    }

    const EXFAT_BOOT_SECTOR* bs = (const EXFAT_BOOT_SECTOR*)sec;
    if (MemCmp(bs->fsName, "EXFAT   ", 8) != 0 ||
        bs->bytesPerSectorShift < 9 || bs->bytesPerSectorShift > 12 ||
        bs->sectorsPerClusterShift > 16)
    {
        FreeMemory(sec);
        return FALSE;
    }

    vol->dev = dev;
    vol->partStartLBA = partStartLBA;
    vol->volumeLength = (bs->volumeLength != 0) ? bs->volumeLength : sectorCount;
    vol->bytesPerSector = 1U << bs->bytesPerSectorShift;
    vol->sectorsPerCluster = 1U << bs->sectorsPerClusterShift;
    vol->clusterSize = vol->bytesPerSector * vol->sectorsPerCluster;
    vol->fatOffset = bs->fatOffset;
    vol->fatLength = bs->fatLength;
    vol->clusterHeapOffset = bs->clusterHeapOffset;
    vol->clusterCount = bs->clusterCount;
    vol->rootCluster = bs->rootDirFirstCluster;
    SPrintf(vol->label, "exFAT");

    FreeMemory(sec);

    // Scan root directory first cluster for Allocation Bitmap (0x81) and Volume Label (0x83)
    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clBuf) return FALSE;

    DWORD cur = vol->rootCluster;
    int guard = 0;
    while (cur >= 2 && cur != EXFAT_EOC && guard < 16)
    {
        if (!exfat_read_cluster(vol, cur, clBuf))
            break;
        DWORD off;
        for (off = 0; off < vol->clusterSize; off += 32)
        {
            BYTE et = clBuf[off];
            if (et == 0x00)
                break;
            if (et == 0x81)
            {
                const EXFAT_BITMAP_ENTRY* be = (const EXFAT_BITMAP_ENTRY*)(clBuf + off);
                vol->bitmapCluster = be->firstCluster;
                vol->bitmapLength = be->dataLength;
            }
            else if (et == 0x83)
            {
                const EXFAT_LABEL_ENTRY* le = (const EXFAT_LABEL_ENTRY*)(clBuf + off);
                int n = (le->charCount > 11) ? 11 : le->charCount;
                int k;
                for (k = 0; k < n; k++)
                    vol->label[k] = (le->label[k] < 0x80) ? (char)le->label[k] : '?';
                vol->label[n] = '\0';
                if (vol->label[0] == '\0')
                    SPrintf(vol->label, "exFAT");
            }
        }
        cur = exfat_next_cluster(vol, cur, FALSE);
        guard++;
    }

    FreeMemory(clBuf);
    return (vol->rootCluster >= 2 && vol->clusterCount > 0);
}

// =============================================================================
// Directory Scanning & Entry Lookup
// =============================================================================
typedef struct
{
    char  name[VFS_MAX_NAME];
    BOOL  isDir;
    BOOL  noFatChain;
    DWORD firstCluster;
    QWORD dataLength;
    DWORD dirCluster;     // cluster holding the 0x85 entry
    DWORD entryIndex;     // 32-byte slot index of 0x85 within dirCluster
    BYTE  secondaryCount;
} EXFAT_ITEM;

static int exfat_scan_dir(EXFAT_VOLUME* vol, DWORD dirCluster, BOOL dirNoFatChain,
                          QWORD dirDataLength,
                          const char* findName, EXFAT_ITEM* foundItem,
                          VFS_DIRENTRY* outEntries, int maxEntries)
{
    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clBuf) return -1;

    int count = 0;
    DWORD cur = dirCluster;
    int guard = 0;
    int maxGuard = 256;
    if (dirNoFatChain && dirDataLength > 0 && vol->clusterSize > 0)
    {
        QWORD clLimit = (dirDataLength + vol->clusterSize - 1) / vol->clusterSize;
        if (clLimit < (QWORD)maxGuard)
            maxGuard = (int)clLimit;
    }
    DWORD slotsPerCluster = vol->clusterSize / 32;

    BOOL inSet = FALSE;
    EXFAT_ITEM curItem;
    int secExpected = 0, secSeen = 0, namePos = 0, nameTargetLen = 0;

    while (cur >= 2 && cur != EXFAT_EOC && guard < maxGuard)
    {
        if (!exfat_read_cluster(vol, cur, clBuf))
        {
            DebugLog_Write("EXFAT", "DIR_READ_FAIL dirCl=%u curCl=%u noFat=%d guard=%d/%d",
                           dirCluster, cur, dirNoFatChain ? 1 : 0, guard, maxGuard);
            if (guard == 0 && !findName)
            {
                FreeMemory(clBuf);
                return -1;
            }
            break;
        }

        DWORD s;
        for (s = 0; s < slotsPerCluster; s++)
        {
            const BYTE* ent = clBuf + s * 32;
            BYTE et = ent[0];

            if (et == 0x00)
            {
                FreeMemory(clBuf);
                return count;
            }

            if (et == 0x85)
            {
                const EXFAT_FILE_ENTRY* fe = (const EXFAT_FILE_ENTRY*)ent;
                MemSet(&curItem, 0, sizeof(curItem));
                curItem.isDir = ((fe->fileAttributes & 0x10) != 0);
                curItem.dirCluster = cur;
                curItem.entryIndex = s;
                curItem.secondaryCount = fe->secondaryCount;
                secExpected = fe->secondaryCount;
                secSeen = 0;
                namePos = 0;
                nameTargetLen = 0;
                inSet = TRUE;
                continue;
            }

            if (inSet && et == 0xC0)
            {
                const EXFAT_STREAM_ENTRY* se = (const EXFAT_STREAM_ENTRY*)ent;
                curItem.noFatChain = ((se->flags & EXFAT_FLAG_NOFAT) != 0);
                curItem.firstCluster = se->firstCluster;
                curItem.dataLength = se->dataLength;
                nameTargetLen = se->nameLength;
                secSeen++;
                continue;
            }

            if (inSet && et == 0xC1)
            {
                const EXFAT_NAME_ENTRY* ne = (const EXFAT_NAME_ENTRY*)ent;
                int k;
                for (k = 0; k < 15 && namePos < nameTargetLen && namePos < VFS_MAX_NAME - 1; k++)
                {
                    WORD ch = ne->fileName[k];
                    curItem.name[namePos++] = (ch < 0x80) ? (char)ch : '?';
                }
                curItem.name[namePos] = '\0';
                secSeen++;

                if (secSeen >= secExpected)
                {
                    inSet = FALSE;
                    if (findName)
                    {
                        if (exfat_stricmp(curItem.name, findName) == 0)
                        {
                            if (foundItem) *foundItem = curItem;
                            FreeMemory(clBuf);
                            return 1;
                        }
                    }
                    else if (outEntries && count < maxEntries)
                    {
                        MemSet(&outEntries[count], 0, sizeof(VFS_DIRENTRY));
                        MemCpy(outEntries[count].name, curItem.name, strlen(curItem.name) + 1);
                        outEntries[count].isDir = curItem.isDir;
                        outEntries[count].size = curItem.isDir ? 0 : curItem.dataLength;
                        count++;
                        if (count >= maxEntries)
                        {
                            FreeMemory(clBuf);
                            return count;
                        }
                    }
                }
                continue;
            }

            if (inSet)
            {
                inSet = FALSE;
            }
        }

        cur = exfat_next_cluster(vol, cur, dirNoFatChain);
        guard++;
    }

    if (guard >= maxGuard && cur >= 2 && cur != EXFAT_EOC)
    {
        DebugLog_Write("EXFAT", "DIR_GUARD_HIT dirCl=%u curCl=%u guard=%d cnt=%d",
                       dirCluster, cur, guard, count);
    }

    FreeMemory(clBuf);
    return count;
}

static BOOL exfat_resolve_path(EXFAT_VOLUME* vol, const char* relPath, EXFAT_ITEM* outItem)
{
    MemSet(outItem, 0, sizeof(*outItem));
    outItem->isDir = TRUE;
    outItem->firstCluster = vol->rootCluster;
    outItem->noFatChain = FALSE;

    const char* p = relPath;
    while (*p == '/' || *p == '\\') p++;
    if (*p == '\0')
        return TRUE;

    while (*p)
    {
        char comp[VFS_MAX_NAME];
        int ci = 0;
        while (*p && *p != '/' && *p != '\\' && ci < VFS_MAX_NAME - 1)
            comp[ci++] = *p++;
        comp[ci] = '\0';
        while (*p == '/' || *p == '\\') p++;
        if (comp[0] == '\0' || (comp[0] == '.' && comp[1] == '\0'))
            continue;

        EXFAT_ITEM next;
        int r = exfat_scan_dir(vol, outItem->firstCluster, outItem->noFatChain, outItem->dataLength, comp, &next, NULL, 0);
        if (r != 1)
            return FALSE;
        *outItem = next;
        if (*p && !outItem->isDir)
            return FALSE;
    }
    return TRUE;
}

static BOOL exfat_split_parent(EXFAT_VOLUME* vol, const char* relPath, EXFAT_ITEM* outParent, char* outLeaf)
{
    char clean[VFS_MAX_PATH];
    int len = 0;
    const char* p = relPath;
    while (*p == '/' || *p == '\\') p++;
    while (*p && len < VFS_MAX_PATH - 1)
        clean[len++] = *p++;
    while (len > 0 && (clean[len - 1] == '/' || clean[len - 1] == '\\'))
        len--;
    clean[len] = '\0';
    if (len == 0) return FALSE;

    int lastSlash = -1, i;
    for (i = 0; i < len; i++)
    {
        if (clean[i] == '/' || clean[i] == '\\')
            lastSlash = i;
    }

    if (lastSlash < 0)
    {
        MemCpy(outLeaf, clean, len + 1);
        return exfat_resolve_path(vol, "", outParent);
    }

    clean[lastSlash] = '\0';
    MemCpy(outLeaf, clean + lastSlash + 1, len - lastSlash);
    if (!exfat_resolve_path(vol, clean, outParent) || !outParent->isDir)
        return FALSE;
    return TRUE;
}

int EXFAT_ListDir(EXFAT_VOLUME* vol, const char* relPath, VFS_DIRENTRY* entries, int maxEntries)
{
    EXFAT_ITEM dir;
    if (!exfat_resolve_path(vol, relPath, &dir) || !dir.isDir)
        return -1;
    return exfat_scan_dir(vol, dir.firstCluster, dir.noFatChain, dir.dataLength, NULL, NULL, entries, maxEntries);
}

BOOL EXFAT_ReadFileAt(EXFAT_VOLUME* vol, const char* relPath, QWORD offset, void* buf, QWORD maxLen, QWORD* outRead)
{
    if (outRead) *outRead = 0;
    EXFAT_ITEM item;
    if (!exfat_resolve_path(vol, relPath, &item) || item.isDir)
        return FALSE;

    if (offset >= item.dataLength)
        return TRUE;

    QWORD avail = item.dataLength - offset;
    QWORD toRead = (avail < maxLen) ? avail : maxLen;
    if (toRead == 0)
        return TRUE;

    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clBuf) return FALSE;

    BYTE* out = (BYTE*)buf;
    QWORD remaining = toRead;
    DWORD cur = item.firstCluster;

    QWORD skipClusters = offset / vol->clusterSize;
    DWORD offInCl = (DWORD)(offset % vol->clusterSize);
    if (item.noFatChain)
    {
        cur += (DWORD)skipClusters;
    }
    else
    {
        while (skipClusters > 0 && cur >= 2 && cur != EXFAT_EOC)
        {
            cur = exfat_next_cluster(vol, cur, FALSE);
            skipClusters--;
        }
    }

    while (remaining > 0 && cur >= 2 && cur != EXFAT_EOC)
    {
        if (!exfat_read_cluster(vol, cur, clBuf))
        {
            FreeMemory(clBuf);
            return FALSE;
        }
        DWORD clAvail = vol->clusterSize - offInCl;
        DWORD chunk = (remaining < clAvail) ? (DWORD)remaining : clAvail;
        MemCpy(out, clBuf + offInCl, chunk);
        out += chunk;
        remaining -= chunk;
        offInCl = 0;
        cur = exfat_next_cluster(vol, cur, item.noFatChain);
    }

    FreeMemory(clBuf);
    if (outRead) *outRead = toRead - remaining;
    return (remaining == 0);
}

BOOL EXFAT_ReadFile(EXFAT_VOLUME* vol, const char* relPath, void* buf, QWORD maxLen, QWORD* outRead)
{
    return EXFAT_ReadFileAt(vol, relPath, 0, buf, maxLen, outRead);
}

BOOL EXFAT_DeleteFile(EXFAT_VOLUME* vol, const char* relPath)
{
    EXFAT_ITEM parent;
    char leaf[VFS_MAX_NAME];
    if (!exfat_split_parent(vol, relPath, &parent, leaf))
        return FALSE;

    EXFAT_ITEM item;
    if (exfat_scan_dir(vol, parent.firstCluster, parent.noFatChain, parent.dataLength, leaf, &item, NULL, 0) != 1 || item.isDir)
        return FALSE;

    // Free cluster chain
    exfat_free_chain(vol, item.firstCluster, item.dataLength, item.noFatChain);

    // Clear InUse bit (bit 7) on entry set slots (0x85 + secondaryCount entries)
    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clBuf) return FALSE;
    DWORD slotsPerCluster = vol->clusterSize / 32;
    DWORD cur = item.dirCluster;
    DWORD idx = item.entryIndex;
    int totalSlots = 1 + item.secondaryCount;
    int cleared = 0;

    while (cleared < totalSlots && cur >= 2 && cur != EXFAT_EOC)
    {
        if (!exfat_read_cluster(vol, cur, clBuf))
        {
            FreeMemory(clBuf);
            return FALSE;
        }
        while (idx < slotsPerCluster && cleared < totalSlots)
        {
            clBuf[idx * 32] &= 0x7F;
            idx++;
            cleared++;
        }
        if (!exfat_write_cluster(vol, cur, clBuf))
        {
            FreeMemory(clBuf);
            return FALSE;
        }
        cur = exfat_next_cluster(vol, cur, parent.noFatChain);
        idx = 0;
    }

    FreeMemory(clBuf);
    return TRUE;
}

BOOL EXFAT_WriteFile(EXFAT_VOLUME* vol, const char* relPath, const void* buf, QWORD len)
{
    EXFAT_ITEM parent;
    char leaf[VFS_MAX_NAME];
    if (!exfat_split_parent(vol, relPath, &parent, leaf))
        return FALSE;

    // If file already exists, delete it first to overwrite cleanly
    EXFAT_ITEM existing;
    if (exfat_scan_dir(vol, parent.firstCluster, parent.noFatChain, parent.dataLength, leaf, &existing, NULL, 0) == 1)
    {
        if (existing.isDir)
            return FALSE;
        if (!EXFAT_DeleteFile(vol, relPath))
            return FALSE;
    }

    // 1. Allocate clusters & write data (using standard FAT chain so non-contiguous alloc always works)
    DWORD firstCluster = 0;
    DWORD prevCluster = 0;
    BOOL isContiguous = TRUE;

    if (len > 0)
    {
        BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
        if (!clBuf) return FALSE;

        const BYTE* in = (const BYTE*)buf;
        QWORD remaining = len;
        while (remaining > 0)
        {
            DWORD cl = exfat_alloc_cluster(vol);
            if (cl == 0)
            {
                if (firstCluster >= 2)
                    exfat_free_chain(vol, firstCluster, len, FALSE);
                FreeMemory(clBuf);
                return FALSE;
            }
            if (firstCluster == 0)
                firstCluster = cl;
            else
            {
                if (cl != prevCluster + 1)
                    isContiguous = FALSE;
                exfat_fat_set(vol, prevCluster, cl);
            }
            exfat_fat_set(vol, cl, EXFAT_EOC);
            prevCluster = cl;

            DWORD chunk = (remaining < vol->clusterSize) ? (DWORD)remaining : vol->clusterSize;
            MemSet(clBuf, 0, vol->clusterSize);
            MemCpy(clBuf, in, chunk);
            if (!exfat_write_cluster(vol, cl, clBuf))
            {
                exfat_free_chain(vol, firstCluster, len, FALSE);
                FreeMemory(clBuf);
                return FALSE;
            }
            in += chunk;
            remaining -= chunk;
        }
        FreeMemory(clBuf);
    }

    // 2. Build exFAT directory entry set: 1x 0x85 + 1x 0xC0 + N x 0xC1
    int nameLen = (int)strlen(leaf);
    if (nameLen <= 0 || nameLen > 120)
        return FALSE;
    int nameEntries = (nameLen + 14) / 15;
    int totalSlots = 2 + nameEntries;
    BYTE setBuf[32 * 12];
    MemSet(setBuf, 0, (size_t)totalSlots * 32);

    EXFAT_FILE_ENTRY* fe = (EXFAT_FILE_ENTRY*)(setBuf + 0);
    fe->entryType = 0x85;
    fe->secondaryCount = (BYTE)(1 + nameEntries);
    fe->fileAttributes = 0x20; // Archive
    // DOS timestamp: 2026-01-01 12:00:00
    DWORD dosTS = ((2026U - 1980U) << 25) | (1U << 21) | (1U << 16) | (12U << 11);
    fe->createTimestamp = dosTS;
    fe->modifyTimestamp = dosTS;
    fe->accessTimestamp = dosTS;

    EXFAT_STREAM_ENTRY* se = (EXFAT_STREAM_ENTRY*)(setBuf + 32);
    se->entryType = 0xC0;
    se->flags = EXFAT_FLAG_ALLOC | ((len > 0 && isContiguous) ? EXFAT_FLAG_NOFAT : 0);
    se->nameLength = (BYTE)nameLen;
    se->nameHash = exfat_name_hash(leaf, nameLen);
    se->validDataLength = len;
    se->firstCluster = firstCluster;
    se->dataLength = len;

    int i;
    for (i = 0; i < nameEntries; i++)
    {
        EXFAT_NAME_ENTRY* ne = (EXFAT_NAME_ENTRY*)(setBuf + (2 + i) * 32);
        ne->entryType = 0xC1;
        ne->flags = 0;
        int k;
        for (k = 0; k < 15; k++)
        {
            int pos = i * 15 + k;
            ne->fileName[k] = (pos < nameLen) ? (WORD)(BYTE)leaf[pos] : 0;
        }
    }

    fe->setChecksum = exfat_entry_set_checksum(setBuf, (DWORD)(totalSlots * 32));

    // 3. Find contiguous free slots (0x00 or deleted < 0x80) inside a directory cluster
    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clBuf) return FALSE;
    DWORD slotsPerCluster = vol->clusterSize / 32;
    DWORD cur = parent.firstCluster;
    DWORD lastCur = cur;
    int guard = 0;

    while (cur >= 2 && cur != EXFAT_EOC && guard < 256)
    {
        lastCur = cur;
        if (!exfat_read_cluster(vol, cur, clBuf))
        {
            FreeMemory(clBuf);
            return FALSE;
        }

        int runStart = -1, runLen = 0;
        DWORD s;
        for (s = 0; s < slotsPerCluster; s++)
        {
            BYTE et = clBuf[s * 32];
            if (et == 0x00 || (et & 0x80) == 0)
            {
                if (runStart < 0) runStart = (int)s;
                runLen++;
                if (runLen >= totalSlots)
                {
                    MemCpy(clBuf + runStart * 32, setBuf, (size_t)totalSlots * 32);
                    BOOL ok = exfat_write_cluster(vol, cur, clBuf);
                    FreeMemory(clBuf);
                    return ok;
                }
            }
            else
            {
                runStart = -1;
                runLen = 0;
            }
        }
        cur = exfat_next_cluster(vol, cur, parent.noFatChain);
        guard++;
    }

    // Grow directory by allocating a new cluster
    DWORD newCl = exfat_alloc_cluster(vol);
    if (newCl >= 2)
    {
        exfat_fat_set(vol, lastCur, newCl);
        exfat_fat_set(vol, newCl, EXFAT_EOC);
        MemSet(clBuf, 0, vol->clusterSize);
        MemCpy(clBuf, setBuf, (size_t)totalSlots * 32);
        BOOL ok = exfat_write_cluster(vol, newCl, clBuf);
        FreeMemory(clBuf);
        return ok;
    }

    FreeMemory(clBuf);
    return FALSE;
}

BOOL EXFAT_CreateDir(EXFAT_VOLUME* vol, const char* relPath)
{
    EXFAT_ITEM exist;
    if (exfat_resolve_path(vol, relPath, &exist))
        return exist.isDir;

    EXFAT_ITEM parent;
    char leaf[VFS_MAX_NAME];
    if (!exfat_split_parent(vol, relPath, &parent, leaf))
        return FALSE;

    // 1. Allocate 1 zero-filled cluster for the new directory
    DWORD newCl = exfat_alloc_cluster(vol);
    if (newCl < 2)
        return FALSE;
    exfat_fat_set(vol, newCl, EXFAT_EOC);

    BYTE* clZero = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clZero)
    {
        exfat_free_chain(vol, newCl, vol->clusterSize, FALSE);
        return FALSE;
    }
    MemSet(clZero, 0, vol->clusterSize);
    if (!exfat_write_cluster(vol, newCl, clZero))
    {
        FreeMemory(clZero);
        exfat_free_chain(vol, newCl, vol->clusterSize, FALSE);
        return FALSE;
    }
    FreeMemory(clZero);

    // 2. Build directory entry set (0x85 attr=0x10 + 0xC0 + N x 0xC1)
    int nameLen = (int)strlen(leaf);
    if (nameLen <= 0 || nameLen > 120)
    {
        exfat_free_chain(vol, newCl, vol->clusterSize, FALSE);
        return FALSE;
    }
    int nameEntries = (nameLen + 14) / 15;
    int totalSlots = 2 + nameEntries;
    BYTE setBuf[32 * 12];
    MemSet(setBuf, 0, (size_t)totalSlots * 32);

    EXFAT_FILE_ENTRY* fe = (EXFAT_FILE_ENTRY*)(setBuf + 0);
    fe->entryType = 0x85;
    fe->secondaryCount = (BYTE)(1 + nameEntries);
    fe->fileAttributes = 0x10; // Directory
    DWORD dosTS = ((2026U - 1980U) << 25) | (1U << 21) | (1U << 16) | (12U << 11);
    fe->createTimestamp = dosTS;
    fe->modifyTimestamp = dosTS;
    fe->accessTimestamp = dosTS;

    EXFAT_STREAM_ENTRY* se = (EXFAT_STREAM_ENTRY*)(setBuf + 32);
    se->entryType = 0xC0;
    se->flags = EXFAT_FLAG_ALLOC | EXFAT_FLAG_NOFAT;
    se->nameLength = (BYTE)nameLen;
    se->nameHash = exfat_name_hash(leaf, nameLen);
    se->validDataLength = vol->clusterSize;
    se->firstCluster = newCl;
    se->dataLength = vol->clusterSize;

    int i;
    for (i = 0; i < nameEntries; i++)
    {
        EXFAT_NAME_ENTRY* ne = (EXFAT_NAME_ENTRY*)(setBuf + (2 + i) * 32);
        ne->entryType = 0xC1;
        ne->flags = 0;
        int k;
        for (k = 0; k < 15; k++)
        {
            int pos = i * 15 + k;
            ne->fileName[k] = (pos < nameLen) ? (WORD)(BYTE)leaf[pos] : 0;
        }
    }
    fe->setChecksum = exfat_entry_set_checksum(setBuf, (DWORD)(totalSlots * 32));

    // 3. Insert into parent directory
    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clBuf)
    {
        exfat_free_chain(vol, newCl, vol->clusterSize, FALSE);
        return FALSE;
    }
    DWORD slotsPerCluster = vol->clusterSize / 32;
    DWORD cur = parent.firstCluster;
    DWORD lastCur = cur;
    int guard = 0;

    while (cur >= 2 && cur != EXFAT_EOC && guard < 256)
    {
        lastCur = cur;
        if (!exfat_read_cluster(vol, cur, clBuf))
            break;

        int runStart = -1, runLen = 0;
        DWORD s;
        for (s = 0; s < slotsPerCluster; s++)
        {
            BYTE et = clBuf[s * 32];
            if (et == 0x00 || (et & 0x80) == 0)
            {
                if (runStart < 0) runStart = (int)s;
                runLen++;
                if (runLen >= totalSlots)
                {
                    MemCpy(clBuf + runStart * 32, setBuf, (size_t)totalSlots * 32);
                    BOOL ok = exfat_write_cluster(vol, cur, clBuf);
                    FreeMemory(clBuf);
                    return ok;
                }
            }
            else
            {
                runStart = -1;
                runLen = 0;
            }
        }
        cur = exfat_next_cluster(vol, cur, parent.noFatChain);
        guard++;
    }

    DWORD growCl = exfat_alloc_cluster(vol);
    if (growCl >= 2)
    {
        exfat_fat_set(vol, lastCur, growCl);
        exfat_fat_set(vol, growCl, EXFAT_EOC);
        MemSet(clBuf, 0, vol->clusterSize);
        MemCpy(clBuf, setBuf, (size_t)totalSlots * 32);
        BOOL ok = exfat_write_cluster(vol, growCl, clBuf);
        FreeMemory(clBuf);
        return ok;
    }

    FreeMemory(clBuf);
    exfat_free_chain(vol, newCl, vol->clusterSize, FALSE);
    return FALSE;
}

BOOL EXFAT_DeleteDir(EXFAT_VOLUME* vol, const char* relPath)
{
    EXFAT_ITEM parent;
    char leaf[VFS_MAX_NAME];
    if (!exfat_split_parent(vol, relPath, &parent, leaf))
        return FALSE;

    EXFAT_ITEM item;
    if (exfat_scan_dir(vol, parent.firstCluster, parent.noFatChain, parent.dataLength, leaf, &item, NULL, 0) != 1 || !item.isDir)
        return FALSE;

    exfat_free_chain(vol, item.firstCluster, item.dataLength, item.noFatChain);

    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clBuf) return FALSE;
    DWORD slotsPerCluster = vol->clusterSize / 32;
    DWORD cur = item.dirCluster;
    DWORD idx = item.entryIndex;
    int totalSlots = 1 + item.secondaryCount;
    int cleared = 0;

    while (cleared < totalSlots && cur >= 2 && cur != EXFAT_EOC)
    {
        if (!exfat_read_cluster(vol, cur, clBuf))
        {
            FreeMemory(clBuf);
            return FALSE;
        }
        while (idx < slotsPerCluster && cleared < totalSlots)
        {
            clBuf[idx * 32] &= 0x7F;
            idx++;
            cleared++;
        }
        if (!exfat_write_cluster(vol, cur, clBuf))
        {
            FreeMemory(clBuf);
            return FALSE;
        }
        cur = exfat_next_cluster(vol, cur, parent.noFatChain);
        idx = 0;
    }

    FreeMemory(clBuf);
    return TRUE;
}
