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
#define EXFAT_UTC_OFFSET  (0x80 | (VFS_UTC_OFFSET / 900))    // valid bit and quarters of an hour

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

// Case table of the volume (exFAT compares and hashes names with it). All volumes use the same standard table.
static WORD* g_exfatUpcase = NULL;

static WORD exfat_upcase_w(WORD c)
{
    if (c < 0x80) return (c >= 'a' && c <= 'z') ? (WORD)(c - 'a' + 'A') : c;
    return g_exfatUpcase ? g_exfatUpcase[c] : c;
}

// The rest of the kernel uses UTF-8 file names
static void exfat_utf16_to_utf8(const WORD* src, int len, char* dst, int dstMax)
{
    int i, out = 0;
    for (i = 0; i < len; i++)
    {
        WORD ch = src[i];
        if (ch < 0x80)
        {
            if (out + 1 >= dstMax) break;
            dst[out++] = (char)ch;
        }
        else if (ch < 0x800)
        {
            if (out + 2 >= dstMax) break;
            dst[out++] = (char)(0xC0 | (ch >> 6));
            dst[out++] = (char)(0x80 | (ch & 0x3F));
        }
        else
        {
            if (out + 3 >= dstMax) break;
            dst[out++] = (char)(0xE0 | (ch >> 12));
            dst[out++] = (char)(0x80 | ((ch >> 6) & 0x3F));
            dst[out++] = (char)(0x80 | (ch & 0x3F));
        }
    }
    dst[out] = '\0';
}

// Returns the length, or 0 if the name is not allowed on exFAT
static int exfat_utf8_to_utf16(const char* src, WORD* dst, int maxChars)
{
    int i = 0, out = 0;
    while (src[i])
    {
        BYTE c = (BYTE)src[i];
        if (out >= maxChars) return 0;
        if (c < 0x20 || c == '"' || c == '*' || c == ':' || c == '<' || c == '>' || c == '?' || c == '|')
            return 0;
        if (c < 0x80)
        {
            dst[out++] = (WORD)c;
            i++;
        }
        else if ((c & 0xE0) == 0xC0 && src[i + 1])
        {
            dst[out++] = (WORD)(((c & 0x1F) << 6) | ((BYTE)src[i + 1] & 0x3F));
            i += 2;
        }
        else if ((c & 0xF0) == 0xE0 && src[i + 1] && src[i + 2])
        {
            dst[out++] = (WORD)(((c & 0x0F) << 12) | (((BYTE)src[i + 1] & 0x3F) << 6) | ((BYTE)src[i + 2] & 0x3F));
            i += 3;
        }
        else
        {
            dst[out++] = (WORD)'_';
            i++;
        }
    }
    return out;
}

static WORD exfat_name_hash(const WORD* name, int len)
{
    WORD hash = 0;
    int i;
    for (i = 0; i < len; i++)
    {
        WORD uc = exfat_upcase_w(name[i]);
        hash = (WORD)(((hash & 1) ? 0x8000 : 0) + (hash >> 1) + (uc & 0xFF));
        hash = (WORD)(((hash & 1) ? 0x8000 : 0) + (hash >> 1) + (uc >> 8));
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

static BOOL exfat_fat_set(EXFAT_VOLUME* vol, DWORD cluster, DWORD val)
{
    vol->seqFirst = 0;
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
#define EXFAT_BMP_WINDOW 16384U

static BOOL exfat_bmp_set_range(EXFAT_VOLUME* vol, DWORD cluster, DWORD count, BOOL used)
{
    if (vol->bitmapCluster < 2 || cluster < 2 || count == 0 || cluster - 2 + count > vol->clusterCount)
        return FALSE;
    BYTE* win = (BYTE*)AllocateMemory(EXFAT_BMP_WINDOW);
    if (!win) return FALSE;
    DWORD bitsPerSec = vol->bytesPerSector * 8;
    DWORD winSecs = EXFAT_BMP_WINDOW / vol->bytesPerSector;
    DWORD bit = cluster - 2;
    DWORD changed = 0;
    BOOL ok = TRUE;
    while (count > 0 && ok)
    {
        DWORD sec = bit / bitsPerSec;
        DWORD last = (bit + count - 1) / bitsPerSec;
        DWORD secs = last - sec + 1;
        if (secs > winSecs) secs = winSecs;
        QWORD lba = exfat_cluster_lba(vol, vol->bitmapCluster) + sec;
        if (!BlockDev_Read(vol->dev, lba, secs, win)) { ok = FALSE; break; }
        DWORD end = (sec + secs) * bitsPerSec;
        while (count > 0 && bit < end)
        {
            DWORD rel = bit - sec * bitsPerSec;
            if (used == !(win[rel / 8] & (1U << (rel & 7)))) changed++;
            if (used) win[rel / 8] |= (BYTE)(1U << (rel & 7));
            else      win[rel / 8] &= (BYTE)~(1U << (rel & 7));
            bit++;
            count--;
        }
        ok = BlockDev_Write(vol->dev, lba, secs, win);
    }
    if (!ok)       vol->freeKnown = FALSE;
    else if (used) vol->freeClusters -= changed;
    else           vol->freeClusters += changed;
    FreeMemory(win);
    return ok;
}

// ~0 if the bitmap cannot be read
QWORD EXFAT_GetFreeBytes(EXFAT_VOLUME* vol)
{
    if (!vol->freeKnown)
    {
        DWORD bit = 0, count = 0;
        if (vol->bitmapCluster < 2) return ~0ULL;
        BYTE* win = (BYTE*)AllocateMemory(EXFAT_BMP_WINDOW);
        if (!win) return ~0ULL;
        while (bit < vol->clusterCount)
        {
            DWORD bits = EXFAT_BMP_WINDOW * 8;
            if (bits > vol->clusterCount - bit) bits = vol->clusterCount - bit;
            DWORD secs = ((bits + 7) / 8 + vol->bytesPerSector - 1) / vol->bytesPerSector;
            if (!BlockDev_Read(vol->dev, exfat_cluster_lba(vol, vol->bitmapCluster) + bit / 8 / vol->bytesPerSector, secs, win))
            {
                FreeMemory(win);
                return ~0ULL;
            }
            count += VFS_CountClearBits(win, bits);
            bit += bits;
        }
        FreeMemory(win);
        vol->freeClusters = count;
        vol->freeKnown = TRUE;
    }
    return (QWORD)vol->freeClusters * vol->clusterSize;
}

// Find `count` free clusters (one run if possible), mark them in the bitmap and return the list.
static BOOL exfat_alloc_clusters(EXFAT_VOLUME* vol, DWORD count, DWORD* list, BOOL* outContiguous)
{
    if (vol->bitmapCluster < 2 || count == 0 || count > vol->clusterCount)
        return FALSE;
    BYTE* win = (BYTE*)AllocateMemory(EXFAT_BMP_WINDOW);
    if (!win) return FALSE;

    DWORD bitsPerWin = EXFAT_BMP_WINDOW * 8;
    DWORD winSecs = EXFAT_BMP_WINDOW / vol->bytesPerSector;
    DWORD found = 0, runStart = 0, runLen = 0;
    BOOL contiguous = FALSE, ok = TRUE;
    DWORD bit;
    // The list takes the first free clusters. If a long enough run shows up, that one is used instead.
    for (bit = 0; bit < vol->clusterCount && !contiguous; bit++)
    {
        DWORD rel = bit % bitsPerWin;
        if (rel == 0)
        {
            DWORD sec = bit / 8 / vol->bytesPerSector;
            DWORD total = ((vol->clusterCount + 7) / 8 + vol->bytesPerSector - 1) / vol->bytesPerSector;
            DWORD secs = (total - sec < winSecs) ? total - sec : winSecs;
            if (!BlockDev_Read(vol->dev, exfat_cluster_lba(vol, vol->bitmapCluster) + sec, secs, win))
            {
                ok = FALSE;
                break;
            }
        }
        if ((rel & 7) == 0 && win[rel / 8] == 0xFF)
        {
            bit += 7;
            runLen = 0;
            continue;
        }
        if (win[rel / 8] & (1U << (rel & 7)))
        {
            runLen = 0;
            continue;
        }
        if (runLen++ == 0) runStart = bit;
        if (found < count) list[found++] = bit + 2;
        if (runLen >= count) contiguous = TRUE;
    }
    FreeMemory(win);
    if (!ok || (!contiguous && found < count))
        return FALSE;

    DWORD i;
    if (contiguous)
        for (i = 0; i < count; i++)
            list[i] = runStart + 2 + i;
    for (i = 0; i < count; )
    {
        DWORD n = 1;
        while (i + n < count && list[i + n] == list[i] + n) n++;
        if (!exfat_bmp_set_range(vol, list[i], n, TRUE))
        {
            // Give back what was marked so far
            DWORD k;
            for (k = 0; k < i; k++) exfat_bmp_set_range(vol, list[k], 1, FALSE);
            return FALSE;
        }
        i += n;
    }
    *outContiguous = contiguous;
    return TRUE;
}

static DWORD exfat_alloc_cluster(EXFAT_VOLUME* vol)
{
    DWORD cl = 0;
    BOOL contiguous;
    return exfat_alloc_clusters(vol, 1, &cl, &contiguous) ? cl : 0;
}

static void exfat_free_list(EXFAT_VOLUME* vol, const DWORD* list, DWORD count)
{
    vol->freeSeq++;
    DWORD i;
    for (i = 0; i < count; )
    {
        DWORD n = 1;
        while (i + n < count && list[i + n] == list[i] + n) n++;
        exfat_bmp_set_range(vol, list[i], n, FALSE);
        i += n;
    }
}

// Write the FAT entries that link the clusters of the list
static BOOL exfat_link_list(EXFAT_VOLUME* vol, const DWORD* list, DWORD count)
{
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return FALSE;
    DWORD perSec = vol->bytesPerSector / 4;
    DWORD loaded = 0xFFFFFFFFU;
    BOOL ok = TRUE;
    DWORD i;
    vol->seqFirst = 0;
    for (i = 0; i < count && ok; i++)
    {
        DWORD s = list[i] / perSec;
        if (s != loaded)
        {
            if (loaded != 0xFFFFFFFFU)
                ok = BlockDev_Write(vol->dev, vol->partStartLBA + vol->fatOffset + loaded, 1, sec);
            if (ok) ok = BlockDev_Read(vol->dev, vol->partStartLBA + vol->fatOffset + s, 1, sec);
            loaded = s;
            if (!ok) break;
        }
        ((DWORD*)sec)[list[i] % perSec] = (i + 1 < count) ? list[i + 1] : EXFAT_EOC;
    }
    if (ok && loaded != 0xFFFFFFFFU)
        ok = BlockDev_Write(vol->dev, vol->partStartLBA + vol->fatOffset + loaded, 1, sec);
    FreeMemory(sec);
    return ok;
}

static void exfat_free_chain(EXFAT_VOLUME* vol, DWORD firstCluster, QWORD dataLen, BOOL noFatChain)
{
    vol->seqFirst = 0;
    if (firstCluster < 2)
        return;
    DWORD clusters = (dataLen == 0) ? 1 : (DWORD)((dataLen + vol->clusterSize - 1) / vol->clusterSize);
    if (noFatChain)
    {
        exfat_bmp_set_range(vol, firstCluster, clusters, FALSE);
        return;
    }
    DWORD cur = firstCluster;
    DWORD i;
    DWORD runStart = cur, runLen = 0;
    for (i = 0; i < clusters && cur >= 2 && cur < vol->clusterCount + 2; i++)
    {
        if (runLen && cur != runStart + runLen)
        {
            exfat_bmp_set_range(vol, runStart, runLen, FALSE);
            runStart = cur;
            runLen = 0;
        }
        runLen++;
        cur = exfat_fat_get(vol, cur);
    }
    if (runLen) exfat_bmp_set_range(vol, runStart, runLen, FALSE);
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

// The up-case table (entry 0x82 has the same layout as the bitmap entry): WORDs, 0xFFFF n = n unchanged characters
static void exfat_load_upcase(EXFAT_VOLUME* vol, const EXFAT_BITMAP_ENTRY* ue)
{
    DWORD bytes = (DWORD)ue->dataLength;
    if (ue->firstCluster < 2 || bytes < 2 || bytes > 131072 || g_exfatUpcase)
        return;
    DWORD sectors = (bytes + vol->bytesPerSector - 1) / vol->bytesPerSector;
    WORD* packed = (WORD*)AllocateMemory(sectors * vol->bytesPerSector);
    WORD* table = (WORD*)AllocateMemory(65536 * sizeof(WORD));
    if (packed && table && BlockDev_Read(vol->dev, exfat_cluster_lba(vol, ue->firstCluster), sectors, packed))
    {
        DWORD i, c = 0;
        for (i = 0; i < 65536; i++) table[i] = (WORD)i;
        for (i = 0; i < bytes / 2 && c < 65536; i++)
        {
            if (packed[i] == 0xFFFF && i + 1 < bytes / 2) c += packed[++i];
            else table[c++] = packed[i];
        }
        g_exfatUpcase = table;
        table = NULL;
    }
    if (packed) FreeMemory(packed);
    if (table) FreeMemory(table);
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
            else if (et == 0x82)
            {
                exfat_load_upcase(vol, (const EXFAT_BITMAP_ENTRY*)(clBuf + off));
            }
            else if (et == 0x83)
            {
                const EXFAT_LABEL_ENTRY* le = (const EXFAT_LABEL_ENTRY*)(clBuf + off);
                int n = (le->charCount > 11) ? 11 : le->charCount;
                exfat_utf16_to_utf8(le->label, n, vol->label, sizeof(vol->label));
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
    QWORD validLength;    // the rest of the file reads as zeros
    DWORD dirCluster;     // cluster holding the 0x85 entry
    DWORD entryIndex;     // 32-byte slot index of 0x85 within dirCluster
    BOOL  dirNoFatChain;  // how the clusters of that directory are linked
    BYTE  secondaryCount;
    DWORD modifyTimestamp;
} EXFAT_ITEM;

#define EXFAT_MAX_DIR_BYTES (256ULL * 1024 * 1024)

// Number of clusters a directory can have. Without a FAT chain only its length tells where it ends:
// the next cluster on the disk belongs to somebody else.
static DWORD exfat_dir_limit(const EXFAT_VOLUME* vol, BOOL noFatChain, QWORD dataLength)
{
    if (noFatChain)
        return (DWORD)((dataLength + vol->clusterSize - 1) / vol->clusterSize);
    return (DWORD)(EXFAT_MAX_DIR_BYTES / vol->clusterSize);
}

static int exfat_scan_dir(EXFAT_VOLUME* vol, const EXFAT_ITEM* dir,
                          const char* findName, EXFAT_ITEM* foundItem,
                          VFS_DIRENTRY* outEntries, int maxEntries)
{
    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    WORD* wName = (WORD*)AllocateMemory(256 * sizeof(WORD));
    if (!clBuf || !wName)
    {
        if (clBuf) FreeMemory(clBuf);
        if (wName) FreeMemory(wName);
        return -1;
    }

    int count = 0;
    DWORD cur = dir->firstCluster;
    DWORD guard, limit = exfat_dir_limit(vol, dir->noFatChain, dir->dataLength);
    DWORD slotsPerCluster = vol->clusterSize / 32;

    BOOL inSet = FALSE, haveStream = FALSE, done = FALSE;
    EXFAT_ITEM curItem;
    int namePos = 0, nameTargetLen = 0;

    for (guard = 0; !done && guard < limit && cur >= 2 && cur != EXFAT_EOC; guard++)
    {
        if (!exfat_read_cluster(vol, cur, clBuf))
        {
            DebugLog_Write("EXFAT", "DIR_READ_FAIL dirCl=%u curCl=%u noFat=%d guard=%d/%d",
                           dir->firstCluster, cur, dir->noFatChain ? 1 : 0, guard, limit);
            vol->scanError = TRUE;
            if (guard == 0 && !findName) count = -1;
            break;
        }

        DWORD s;
        for (s = 0; s < slotsPerCluster && !done; s++)
        {
            const BYTE* ent = clBuf + s * 32;
            BYTE et = ent[0];

            if (et == 0x00)
            {
                done = TRUE;
            }
            else if (et == 0x85)
            {
                const EXFAT_FILE_ENTRY* fe = (const EXFAT_FILE_ENTRY*)ent;
                MemSet(&curItem, 0, sizeof(curItem));
                curItem.isDir = ((fe->fileAttributes & 0x10) != 0);
                curItem.modifyTimestamp = fe->modifyTimestamp;
                curItem.dirCluster = cur;
                curItem.entryIndex = s;
                curItem.dirNoFatChain = dir->noFatChain;
                curItem.secondaryCount = fe->secondaryCount;
                namePos = 0;
                nameTargetLen = 0;
                inSet = TRUE;
                haveStream = FALSE;
            }
            else if (inSet && et == 0xC0)
            {
                const EXFAT_STREAM_ENTRY* se = (const EXFAT_STREAM_ENTRY*)ent;
                curItem.noFatChain = ((se->flags & EXFAT_FLAG_NOFAT) != 0);
                curItem.firstCluster = se->firstCluster;
                curItem.dataLength = se->dataLength;
                curItem.validLength = se->validDataLength;
                nameTargetLen = se->nameLength;
                haveStream = TRUE;
            }
            else if (inSet && haveStream && et == 0xC1)
            {
                const EXFAT_NAME_ENTRY* ne = (const EXFAT_NAME_ENTRY*)ent;
                int k;
                for (k = 0; k < 15 && namePos < nameTargetLen; k++)
                    wName[namePos++] = ne->fileName[k];
                if (namePos < nameTargetLen)
                    continue;

                inSet = FALSE;
                exfat_utf16_to_utf8(wName, namePos, curItem.name, sizeof(curItem.name));
                if (findName)
                {
                    if (exfat_stricmp(curItem.name, findName) == 0)
                    {
                        if (foundItem) *foundItem = curItem;
                        count = 1;
                        done = TRUE;
                    }
                }
                else if (outEntries && count < maxEntries)
                {
                    MemSet(&outEntries[count], 0, sizeof(VFS_DIRENTRY));
                    MemCpy(outEntries[count].name, curItem.name, strlen(curItem.name) + 1);
                    outEntries[count].isDir = curItem.isDir;
                    outEntries[count].size = curItem.isDir ? 0 : curItem.dataLength;
                    outEntries[count].mtime = VFS_FromDosTime(curItem.modifyTimestamp);
                    count++;
                    if (count >= maxEntries) done = TRUE;
                }
            }
            else
                inSet = FALSE;
        }

        if (!done) cur = exfat_next_cluster(vol, cur, dir->noFatChain);
    }

    FreeMemory(clBuf);
    FreeMemory(wName);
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
        if (exfat_scan_dir(vol, outItem, comp, &next, NULL, 0) != 1)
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
    vol->scanError = FALSE;
    return exfat_scan_dir(vol, &dir, NULL, NULL, entries, maxEntries);
}

BOOL EXFAT_Stat(EXFAT_VOLUME* vol, const char* relPath, VFS_DIRENTRY* out)
{
    EXFAT_ITEM item;
    if (!exfat_resolve_path(vol, relPath, &item))
        return FALSE;
    MemSet(out, 0, sizeof(*out));
    MemCpy(out->name, item.name, sizeof(out->name));
    out->isDir = item.isDir;
    out->size = item.isDir ? 0 : item.dataLength;
    out->mtime = VFS_FromDosTime(item.modifyTimestamp);
    return TRUE;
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

    BYTE* out = (BYTE*)buf;
    QWORD remaining = toRead;

    // Data behind the valid length was never written
    QWORD valid = (offset >= item.validLength) ? 0 : item.validLength - offset;
    if (valid < remaining)
    {
        QWORD z;
        for (z = valid; z < remaining; )
        {
            QWORD n = remaining - z;
            if (n > 0x1000000) n = 0x1000000;
            MemSet(out + z, 0, (int)n);
            z += n;
        }
        remaining = valid;
        if (remaining == 0)
        {
            if (outRead) *outRead = toRead;
            return TRUE;
        }
    }

    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clBuf) return FALSE;

    DWORD cur = item.firstCluster;
    QWORD index = offset / vol->clusterSize;
    QWORD skipClusters = index;
    DWORD offInCl = (DWORD)(offset % vol->clusterSize);
    if (item.noFatChain)
    {
        cur += (DWORD)skipClusters;
    }
    else
    {
        // Reading on where the last call stopped: no need to follow the chain from the start again
        if (vol->seqFirst >= 2 && vol->seqFirst == item.firstCluster && vol->seqIndex <= skipClusters)
        {
            cur = vol->seqCluster;
            skipClusters -= vol->seqIndex;
        }
        while (skipClusters > 0 && cur >= 2 && cur != EXFAT_EOC)
        {
            cur = exfat_next_cluster(vol, cur, FALSE);
            skipClusters--;
        }
    }

    while (remaining > 0 && cur >= 2 && cur != EXFAT_EOC)
    {
        if (!item.noFatChain)
        {
            vol->seqFirst = item.firstCluster;
            vol->seqIndex = index;
            vol->seqCluster = cur;
        }
        // Read only the sectors that are needed: a cluster can be up to 32 MB
        DWORD clAvail = vol->clusterSize - offInCl;
        DWORD chunk = (remaining < clAvail) ? (DWORD)remaining : clAvail;
        DWORD firstSec = offInCl / vol->bytesPerSector;
        DWORD lastSec = (offInCl + chunk - 1) / vol->bytesPerSector;
        if (cur >= vol->clusterCount + 2 ||
            !BlockDev_Read(vol->dev, exfat_cluster_lba(vol, cur) + firstSec, lastSec - firstSec + 1, clBuf))
        {
            FreeMemory(clBuf);
            return FALSE;
        }
        MemCpy(out, clBuf + offInCl % vol->bytesPerSector, chunk);
        out += chunk;
        remaining -= chunk;
        offInCl = 0;
        if (remaining > 0)
        {
            cur = exfat_next_cluster(vol, cur, item.noFatChain);
            index++;
        }
    }

    FreeMemory(clBuf);
    if (remaining) return FALSE;
    if (outRead) *outRead = toRead;
    return TRUE;
}

BOOL EXFAT_ReadFile(EXFAT_VOLUME* vol, const char* relPath, void* buf, QWORD maxLen, QWORD* outRead)
{
    return EXFAT_ReadFileAt(vol, relPath, 0, buf, maxLen, outRead);
}

// =============================================================================
// Entry sets
// =============================================================================
// Read (or write) the whole entry set of an item. set has room for 256 slots.
static BOOL exfat_entry_set_io(EXFAT_VOLUME* vol, const EXFAT_ITEM* item, BYTE* set, BOOL write)
{
    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clBuf) return FALSE;
    DWORD slotsPerCluster = vol->clusterSize / 32;
    DWORD cur = item->dirCluster, idx = item->entryIndex;
    int total = 1 + item->secondaryCount, done = 0;
    BOOL ok = TRUE;
    while (done < total && ok)
    {
        if (cur < 2 || cur == EXFAT_EOC || !exfat_read_cluster(vol, cur, clBuf)) { ok = FALSE; break; }
        int n = (int)(slotsPerCluster - idx);
        if (n > total - done) n = total - done;
        if (write)
        {
            MemCpy(clBuf + idx * 32, set + done * 32, n * 32);
            ok = exfat_write_cluster(vol, cur, clBuf);
        }
        else
            MemCpy(set + done * 32, clBuf + idx * 32, n * 32);
        done += n;
        idx = 0;
        if (done < total) cur = exfat_next_cluster(vol, cur, item->dirNoFatChain);
    }
    FreeMemory(clBuf);
    return ok;
}

static BOOL exfat_remove_entry(EXFAT_VOLUME* vol, const EXFAT_ITEM* item)
{
    BYTE* set = (BYTE*)AllocateMemory(256 * 32);
    if (!set) return FALSE;
    BOOL ok = exfat_entry_set_io(vol, item, set, FALSE) && set[0] == 0x85;
    if (ok)
    {
        int i;
        for (i = 0; i <= item->secondaryCount; i++) set[i * 32] &= 0x7F;   // clear InUse
        ok = exfat_entry_set_io(vol, item, set, TRUE);
    }
    FreeMemory(set);
    return ok;
}

// Change where the data of an existing entry is
static BOOL exfat_update_stream(EXFAT_VOLUME* vol, const EXFAT_ITEM* item, DWORD firstCluster, QWORD len, BOOL noFatChain)
{
    BYTE* set = (BYTE*)AllocateMemory(256 * 32);
    if (!set) return FALSE;
    BOOL ok = exfat_entry_set_io(vol, item, set, FALSE) && set[0] == 0x85 && set[32] == 0xC0;
    if (ok)
    {
        EXFAT_STREAM_ENTRY* se = (EXFAT_STREAM_ENTRY*)(set + 32);
        se->flags = EXFAT_FLAG_ALLOC | (noFatChain ? EXFAT_FLAG_NOFAT : 0);
        se->firstCluster = firstCluster;
        se->dataLength = len;
        se->validDataLength = len;
        EXFAT_FILE_ENTRY* fe = (EXFAT_FILE_ENTRY*)set;
        fe->modifyTimestamp = fe->accessTimestamp = VFS_ToDosTime(VFS_Now());
        fe->modify10ms = 0;
        fe->modifyUtcOff = fe->accessUtcOff = EXFAT_UTC_OFFSET;
        fe->setChecksum = exfat_entry_set_checksum(set, (DWORD)(1 + item->secondaryCount) * 32);
        ok = exfat_entry_set_io(vol, item, set, TRUE);
    }
    FreeMemory(set);
    return ok;
}

// Append a cluster to a directory. lastCluster is its last cluster now.
static BOOL exfat_grow_dir(EXFAT_VOLUME* vol, EXFAT_ITEM* dir, DWORD lastCluster, DWORD newCluster)
{
    if (dir->noFatChain)
    {
        // Link the clusters in the FAT, because the new one is usually not the next one
        DWORD n = (DWORD)((dir->dataLength + vol->clusterSize - 1) / vol->clusterSize);
        DWORD* list = (DWORD*)AllocateMemory((QWORD)(n + 1) * sizeof(DWORD));
        if (!list) return FALSE;
        DWORD i;
        for (i = 0; i < n; i++) list[i] = dir->firstCluster + i;
        list[n] = newCluster;
        BOOL ok = exfat_link_list(vol, list, n + 1);
        FreeMemory(list);
        if (!ok) return FALSE;
    }
    else if (!exfat_fat_set(vol, newCluster, EXFAT_EOC) || !exfat_fat_set(vol, lastCluster, newCluster))
        return FALSE;

    if (dir->dirCluster < 2)
        return TRUE;    // the root directory has no entry, only a FAT chain
    if (!exfat_update_stream(vol, dir, dir->firstCluster, dir->dataLength + vol->clusterSize, FALSE))
        return FALSE;
    dir->dataLength += vol->clusterSize;
    dir->noFatChain = FALSE;
    return TRUE;
}

static BOOL exfat_add_entry(EXFAT_VOLUME* vol, EXFAT_ITEM* parent, const char* leaf, WORD attributes,
                            DWORD firstCluster, QWORD len, BOOL noFatChain)
{
    WORD wName[VFS_MAX_NAME];
    int nameLen = exfat_utf8_to_utf16(leaf, wName, VFS_MAX_NAME);
    if (nameLen <= 0)
        return FALSE;
    int nameEntries = (nameLen + 14) / 15;
    int totalSlots = 2 + nameEntries;
    BYTE setBuf[32 * 12];
    MemSet(setBuf, 0, sizeof(setBuf));

    EXFAT_FILE_ENTRY* fe = (EXFAT_FILE_ENTRY*)(setBuf + 0);
    fe->entryType = 0x85;
    fe->secondaryCount = (BYTE)(1 + nameEntries);
    fe->fileAttributes = attributes;
    DWORD dosTS = VFS_ToDosTime(VFS_Now());
    fe->createTimestamp = dosTS;
    fe->modifyTimestamp = dosTS;
    fe->accessTimestamp = dosTS;
    fe->createUtcOff = fe->modifyUtcOff = fe->accessUtcOff = EXFAT_UTC_OFFSET;

    EXFAT_STREAM_ENTRY* se = (EXFAT_STREAM_ENTRY*)(setBuf + 32);
    se->entryType = 0xC0;
    se->flags = EXFAT_FLAG_ALLOC | (noFatChain ? EXFAT_FLAG_NOFAT : 0);
    se->nameLength = (BYTE)nameLen;
    se->nameHash = exfat_name_hash(wName, nameLen);
    se->validDataLength = len;
    se->firstCluster = firstCluster;
    se->dataLength = len;

    int i;
    for (i = 0; i < nameLen; i++)
        ((EXFAT_NAME_ENTRY*)(setBuf + (2 + i / 15) * 32))->fileName[i % 15] = wName[i];
    for (i = 0; i < nameEntries; i++)
        setBuf[(2 + i) * 32] = 0xC1;
    fe->setChecksum = exfat_entry_set_checksum(setBuf, (DWORD)(totalSlots * 32));

    // Find contiguous free slots (0x00 or not in use) inside a directory cluster
    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clBuf) return FALSE;
    DWORD slotsPerCluster = vol->clusterSize / 32;
    DWORD cur = parent->firstCluster;
    DWORD lastCur = cur;
    DWORD guard, limit = exfat_dir_limit(vol, parent->noFatChain, parent->dataLength);
    BOOL ok = TRUE;

    for (guard = 0; guard < limit && cur >= 2 && cur != EXFAT_EOC; guard++)
    {
        lastCur = cur;
        if (!exfat_read_cluster(vol, cur, clBuf))
        {
            FreeMemory(clBuf);
            return FALSE;
        }

        int runStart = -1, runLen = 0;
        BOOL sawEnd = FALSE;
        DWORD s;
        for (s = 0; s < slotsPerCluster; s++)
        {
            BYTE et = clBuf[s * 32];
            if (et == 0x00) sawEnd = TRUE;
            if (et == 0x00 || (et & 0x80) == 0)
            {
                if (runStart < 0) runStart = (int)s;
                runLen++;
                if (runLen >= totalSlots)
                {
                    MemCpy(clBuf + runStart * 32, setBuf, totalSlots * 32);
                    ok = exfat_write_cluster(vol, cur, clBuf);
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
        // 0x00 ends the directory. The entry goes behind this cluster, so these slots become deleted ones.
        if (sawEnd)
        {
            for (s = 0; s < slotsPerCluster; s++)
                if (clBuf[s * 32] == 0x00) clBuf[s * 32] = 0x05;
            if (!exfat_write_cluster(vol, cur, clBuf))
            {
                FreeMemory(clBuf);
                return FALSE;
            }
        }
        cur = exfat_next_cluster(vol, cur, parent->noFatChain);
    }

    // Grow the directory. Fill the cluster before it becomes part of it.
    DWORD newCl = exfat_alloc_cluster(vol);
    ok = FALSE;
    if (newCl >= 2)
    {
        MemSet(clBuf, 0, vol->clusterSize);
        MemCpy(clBuf, setBuf, totalSlots * 32);
        ok = exfat_write_cluster(vol, newCl, clBuf) && exfat_grow_dir(vol, parent, lastCur, newCl);
        if (!ok) exfat_bmp_set_range(vol, newCl, 1, FALSE);
    }
    FreeMemory(clBuf);
    return ok;
}

// =============================================================================
// Write / Create / Delete
// =============================================================================
BOOL EXFAT_DeleteFile(EXFAT_VOLUME* vol, const char* relPath)
{
    EXFAT_ITEM parent;
    char leaf[VFS_MAX_NAME];
    if (!exfat_split_parent(vol, relPath, &parent, leaf))
        return FALSE;

    EXFAT_ITEM item;
    if (exfat_scan_dir(vol, &parent, leaf, &item, NULL, 0) != 1 || item.isDir)
        return FALSE;

    // The entry goes first: a failure in between only leaves unused clusters behind
    if (!exfat_remove_entry(vol, &item))
        return FALSE;
    exfat_free_chain(vol, item.firstCluster, item.dataLength, item.noFatChain);
    return TRUE;
}

// Reserve clusters, write the data in pieces, then publish the file in its directory.
// An existing file stays untouched until the new data is completely on the disk.
BOOL EXFAT_WriteBegin(EXFAT_VOLUME* vol, QWORD len, VFS_WRITE_JOB* job)
{
    MemSet(job, 0, sizeof(*job));
    job->len = len;
    if (len == 0)
        return TRUE;
    QWORD clusters = (len + vol->clusterSize - 1) / vol->clusterSize;
    if (clusters > vol->clusterCount)
        return FALSE;
    job->map = AllocateMemory(clusters * sizeof(DWORD));
    if (!job->map)
        return FALSE;
    if (exfat_alloc_clusters(vol, (DWORD)clusters, (DWORD*)job->map, &job->contiguous))
    {
        job->count = (DWORD)clusters;
        if (job->contiguous || exfat_link_list(vol, (DWORD*)job->map, job->count))
            return TRUE;
        exfat_free_list(vol, (DWORD*)job->map, job->count);
    }
    FreeMemory(job->map);
    job->map = NULL;
    job->count = 0;
    return FALSE;
}

// Fill the job with the clusters of an existing file, to write into it. Kept from the last call if nothing changed.
BOOL EXFAT_UpdateBegin(EXFAT_VOLUME* vol, const char* relPath, VFS_WRITE_JOB* job)
{
    EXFAT_ITEM item;
    if (!exfat_resolve_path(vol, relPath, &item) || item.isDir || item.dataLength == 0 ||
        item.validLength != item.dataLength)
        return FALSE;
    if (job->map && job->seq == vol->freeSeq && job->len == item.dataLength && ((DWORD*)job->map)[0] == item.firstCluster)
        return TRUE;
    if (job->map) FreeMemory(job->map);
    MemSet(job, 0, sizeof(*job));
    QWORD need = (item.dataLength + vol->clusterSize - 1) / vol->clusterSize;
    if (need > vol->clusterCount) return FALSE;
    DWORD* list = (DWORD*)AllocateMemory(need * sizeof(DWORD));
    if (!list) return FALSE;
    DWORD cur = item.firstCluster, i;
    for (i = 0; i < (DWORD)need; i++)
    {
        if (cur < 2 || cur >= vol->clusterCount + 2) { FreeMemory(list); return FALSE; }
        list[i] = cur;
        if (i + 1 < (DWORD)need) cur = exfat_next_cluster(vol, cur, item.noFatChain);
    }
    job->map = list;
    job->count = (DWORD)need;
    job->len = item.dataLength;
    job->seq = vol->freeSeq;
    return TRUE;
}

BOOL EXFAT_WriteChunk(EXFAT_VOLUME* vol, const VFS_WRITE_JOB* job, QWORD offset, const void* buf, QWORD len)
{
    if (offset % vol->bytesPerSector || offset + len > job->len)
        return FALSE;
    const DWORD* list = (const DWORD*)job->map;
    const BYTE* in = (const BYTE*)buf;
    const DWORD bounce = 65536;
    BYTE* tmp = (BYTE*)AllocateMemory(bounce);
    if (!tmp) return FALSE;

    BOOL ok = TRUE;
    while (len > 0 && ok)
    {
        DWORD idx = (DWORD)(offset / vol->clusterSize);
        DWORD inCl = (DWORD)(offset % vol->clusterSize);
        QWORD avail = vol->clusterSize - inCl;
        DWORD n = 1;
        while (avail < bounce && idx + n < job->count && list[idx + n] == list[idx] + n)
        {
            avail += vol->clusterSize;
            n++;
        }
        DWORD chunk = (avail < bounce) ? (DWORD)avail : bounce;
        if (chunk > len) chunk = (DWORD)len;
        DWORD sectors = (chunk + vol->bytesPerSector - 1) / vol->bytesPerSector;
        MemCpy(tmp, in, chunk);
        MemSet(tmp + chunk, 0, sectors * vol->bytesPerSector - chunk);
        ok = BlockDev_Write(vol->dev, exfat_cluster_lba(vol, list[idx]) + inCl / vol->bytesPerSector, sectors, tmp);
        in += chunk;
        offset += chunk;
        len -= chunk;
    }
    FreeMemory(tmp);
    return ok;
}

void EXFAT_WriteAbort(EXFAT_VOLUME* vol, VFS_WRITE_JOB* job)
{
    if (job->map)
    {
        exfat_free_list(vol, (DWORD*)job->map, job->count);
        FreeMemory(job->map);
    }
    job->map = NULL;
    job->count = 0;
}

BOOL EXFAT_WriteCommit(EXFAT_VOLUME* vol, const char* relPath, VFS_WRITE_JOB* job)
{
    EXFAT_ITEM parent;
    char leaf[VFS_MAX_NAME];
    if (!exfat_split_parent(vol, relPath, &parent, leaf))
        return FALSE;
    DWORD firstCluster = job->map ? ((DWORD*)job->map)[0] : 0;
    BOOL noFat = job->map && job->contiguous;

    EXFAT_ITEM existing;
    if (exfat_scan_dir(vol, &parent, leaf, &existing, NULL, 0) == 1)
    {
        if (existing.isDir || !exfat_update_stream(vol, &existing, firstCluster, job->len, noFat))
            return FALSE;
        exfat_free_chain(vol, existing.firstCluster, existing.dataLength, existing.noFatChain);
    }
    else if (!exfat_add_entry(vol, &parent, leaf, 0x20, firstCluster, job->len, noFat))
        return FALSE;

    if (job->map) FreeMemory(job->map);
    job->map = NULL;
    job->count = 0;
    return TRUE;
}

BOOL EXFAT_WriteFile(EXFAT_VOLUME* vol, const char* relPath, const void* buf, QWORD len)
{
    VFS_WRITE_JOB job;
    if (!EXFAT_WriteBegin(vol, len, &job))
        return FALSE;
    if ((len == 0 || EXFAT_WriteChunk(vol, &job, 0, buf, len)) && EXFAT_WriteCommit(vol, relPath, &job))
        return TRUE;
    EXFAT_WriteAbort(vol, &job);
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

    // One zero-filled cluster
    DWORD newCl = exfat_alloc_cluster(vol);
    if (newCl < 2)
        return FALSE;
    BYTE* clZero = (BYTE*)AllocateMemory(vol->clusterSize);
    BOOL ok = FALSE;
    if (clZero)
    {
        MemSet(clZero, 0, vol->clusterSize);
        ok = exfat_write_cluster(vol, newCl, clZero);
        FreeMemory(clZero);
    }
    if (ok) ok = exfat_add_entry(vol, &parent, leaf, 0x10, newCl, vol->clusterSize, TRUE);
    if (!ok) exfat_bmp_set_range(vol, newCl, 1, FALSE);
    return ok;
}

// Only an empty directory can be deleted. Otherwise its files would stay behind as lost clusters.
BOOL EXFAT_DeleteDir(EXFAT_VOLUME* vol, const char* relPath)
{
    EXFAT_ITEM parent;
    char leaf[VFS_MAX_NAME];
    if (!exfat_split_parent(vol, relPath, &parent, leaf))
        return FALSE;

    EXFAT_ITEM item;
    if (exfat_scan_dir(vol, &parent, leaf, &item, NULL, 0) != 1 || !item.isDir)
        return FALSE;

    if (item.firstCluster >= 2)
    {
        VFS_DIRENTRY one;
        vol->scanError = FALSE;
        if (exfat_scan_dir(vol, &item, NULL, NULL, &one, 1) != 0 || vol->scanError)
            return FALSE;
    }

    if (!exfat_remove_entry(vol, &item))
        return FALSE;
    exfat_free_chain(vol, item.firstCluster, item.dataLength, item.noFatChain);
    return TRUE;
}

// Give a file or directory another name or another parent. The new entry comes first: a failure in between leaves
// two names for the same data, never none.
BOOL EXFAT_Rename(EXFAT_VOLUME* vol, const char* oldPath, const char* newPath)
{
    EXFAT_ITEM oldParent, newParent, item, other;
    char oldLeaf[VFS_MAX_NAME], newLeaf[VFS_MAX_NAME];
    if (!exfat_split_parent(vol, oldPath, &oldParent, oldLeaf) || !exfat_split_parent(vol, newPath, &newParent, newLeaf) ||
        exfat_scan_dir(vol, &oldParent, oldLeaf, &item, NULL, 0) != 1)
        return FALSE;
    BOOL sameName = FALSE;          // only capital and small letters change
    if (exfat_scan_dir(vol, &newParent, newLeaf, &other, NULL, 0) == 1)
    {
        if (other.dirCluster != item.dirCluster || other.entryIndex != item.entryIndex) return FALSE;
        sameName = TRUE;
    }

    BYTE* set = (BYTE*)AllocateMemory(256 * 32);
    if (!set) return FALSE;
    BOOL ok = exfat_entry_set_io(vol, &item, set, FALSE) && set[0] == 0x85 && set[32] == 0xC0;
    EXFAT_FILE_ENTRY old = *(EXFAT_FILE_ENTRY*)set;
    EXFAT_STREAM_ENTRY stream = *(EXFAT_STREAM_ENTRY*)(set + 32);
    if (ok && sameName) ok = exfat_remove_entry(vol, &item);
    if (ok && !exfat_add_entry(vol, &newParent, newLeaf, old.fileAttributes, item.firstCluster, item.dataLength, item.noFatChain))
    {
        if (sameName) exfat_add_entry(vol, &oldParent, oldLeaf, old.fileAttributes, item.firstCluster, item.dataLength, item.noFatChain);
        ok = FALSE;
    }
    // The rest of the old entry: dates and how much of the data is valid
    if (ok && exfat_resolve_path(vol, newPath, &other) && exfat_entry_set_io(vol, &other, set, FALSE) && set[0] == 0x85 && set[32] == 0xC0)
    {
        EXFAT_FILE_ENTRY* fe = (EXFAT_FILE_ENTRY*)set;
        EXFAT_STREAM_ENTRY* se = (EXFAT_STREAM_ENTRY*)(set + 32);
        old.secondaryCount = fe->secondaryCount;
        *fe = old;
        se->flags = stream.flags;
        se->validDataLength = stream.validDataLength;
        fe->setChecksum = exfat_entry_set_checksum(set, (DWORD)(1 + other.secondaryCount) * 32);
        exfat_entry_set_io(vol, &other, set, TRUE);
    }
    else ok = FALSE;
    FreeMemory(set);
    // The old directory may have grown by the new entry, so look for the old name again
    if (ok && !sameName)
        ok = exfat_split_parent(vol, oldPath, &oldParent, oldLeaf) &&
             exfat_scan_dir(vol, &oldParent, oldLeaf, &item, NULL, 0) == 1 && exfat_remove_entry(vol, &item);
    return ok;
}
