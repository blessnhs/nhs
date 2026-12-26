#include "fat32_vfs.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../DebugLog.h"

#pragma pack(push, 1)
typedef struct
{
    BYTE  jmp[3];
    char  oem[8];
    WORD  bytesPerSector;
    BYTE  sectorsPerCluster;
    WORD  reservedSectors;
    BYTE  numFATs;
    WORD  rootEntryCount;
    WORD  totalSectors16;
    BYTE  media;
    WORD  fatSize16;
    WORD  sectorsPerTrack;
    WORD  numHeads;
    DWORD hiddenSectors;
    DWORD totalSectors32;
    // FAT32 extended BPB (+36)
    DWORD fatSize32;
    WORD  extFlags;
    WORD  fsVersion;
    DWORD rootCluster;
    WORD  fsInfo;
    WORD  backupBootSec;
    BYTE  reserved[12];
    BYTE  driveNum;
    BYTE  reserved1;
    BYTE  bootSig;
    DWORD volumeId;
    char  volumeLabel[11];
    char  fsType[8];
} FAT_BPB;

typedef struct
{
    char  name[11];
    BYTE  attr;
    BYTE  ntRes;
    BYTE  crtTimeTenth;
    WORD  crtTime;
    WORD  crtDate;
    WORD  lstAccDate;
    WORD  fstClusHI;
    WORD  wrtTime;
    WORD  wrtDate;
    WORD  fstClusLO;
    DWORD fileSize;
} FAT_DIR_ENT;

typedef struct
{
    BYTE  ord;
    WORD  name1[5];
    BYTE  attr;          // 0x0F
    BYTE  type;
    BYTE  chksum;
    WORD  name2[6];
    WORD  fstClusLO;
    WORD  name3[2];
} FAT_LFN_ENT;
#pragma pack(pop)

#define FAT_ATTR_READ_ONLY  0x01
#define FAT_ATTR_HIDDEN     0x02
#define FAT_ATTR_SYSTEM     0x04
#define FAT_ATTR_VOLUME_ID  0x08
#define FAT_ATTR_DIRECTORY  0x10
#define FAT_ATTR_ARCHIVE    0x20
#define FAT_ATTR_LFN        0x0F

#define FAT_MAX_DIR_SECTORS 4096   // 65536 slots, the FAT limit for a directory
#define FAT_MAX_LFN_SLOTS   20

static char fat_toupper(char c)
{
    if (c >= 'a' && c <= 'z') return (char)(c - 'a' + 'A');
    return c;
}

static int fat_stricmp(const char* a, const char* b)
{
    while (*a && *b)
    {
        char ca = fat_toupper(*a++);
        char cb = fat_toupper(*b++);
        if (ca != cb) return (int)(BYTE)ca - (int)(BYTE)cb;
    }
    return (int)(BYTE)fat_toupper(*a) - (int)(BYTE)fat_toupper(*b);
}

static BYTE fat_lfn_checksum(const char shortName[11])
{
    BYTE sum = 0;
    int i;
    for (i = 0; i < 11; i++)
        sum = (BYTE)(((sum & 1) ? 0x80 : 0) + (sum >> 1) + (BYTE)shortName[i]);
    return sum;
}

static void fat_sfn_to_str(const char sfn[11], char* out)
{
    int p = 0, i;
    int nameEnd = 8;
    while (nameEnd > 0 && sfn[nameEnd - 1] == ' ') nameEnd--;
    for (i = 0; i < nameEnd; i++)
        out[p++] = sfn[i];
    int extEnd = 3;
    while (extEnd > 0 && sfn[8 + extEnd - 1] == ' ') extEnd--;
    if (extEnd > 0)
    {
        out[p++] = '.';
        for (i = 0; i < extEnd; i++)
            out[p++] = sfn[8 + i];
    }
    out[p] = '\0';
}

static int fat_utf8_to_utf16(const char* src, WORD* dst, int maxChars)
{
    int i = 0, out = 0;
    while (src[i] && out < maxChars)
    {
        BYTE c = (BYTE)src[i];
        if (c < 0x80)
        {
            // Sanitize illegal FAT filename chars
            if (c == '?' || c == '*' || c == ':' || c == '<' || c == '>' || c == '|' || c == '"')
                dst[out++] = (WORD)'_';
            else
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

static void fat_utf16_to_utf8(const WORD* src, int len, char* dst, int dstMax)
{
    int i, out = 0;
    for (i = 0; i < len && out < dstMax - 1; i++)
    {
        WORD ch = src[i];
        if (ch == 0x0000 || ch == 0xFFFF) break;
        if (ch < 0x80)
        {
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

static BOOL fat_is_valid_sfn_char(BYTE c)
{
    if (c >= 'A' && c <= 'Z') return TRUE;
    if (c >= '0' && c <= '9') return TRUE;
    if (c == '_' || c == '-' || c == '$' || c == '~' || c == '!' || c == '#' || c == '%' || c == '&' || c == '(' || c == ')')
        return TRUE;
    return FALSE;
}

static void fat_make_sfn(const char* name, char outSfn[11], BOOL* outNeedsLFN)
{
    static const char hex[] = "0123456789ABCDEF";
    MemSet(outSfn, ' ', 11);
    *outNeedsLFN = FALSE;

    int len = (int)strlen(name);
    BYTE hash = 0x5A;
    int dot = -1, i;
    for (i = 0; i < len; i++)
    {
        hash = (BYTE)((hash * 33U) ^ (BYTE)name[i]);
        if (name[i] == '.') dot = i;
    }

    int baseLen = (dot >= 0) ? dot : len;
    int extLen  = (dot >= 0) ? (len - dot - 1) : 0;
    if (baseLen > 8 || extLen > 3)
        *outNeedsLFN = TRUE;

    int bi = 0;
    for (i = 0; i < baseLen && bi < 8; i++)
    {
        BYTE c = (BYTE)name[i];
        if (c >= 'a' && c <= 'z') { *outNeedsLFN = TRUE; c = (BYTE)(c - 'a' + 'A'); }
        if (!fat_is_valid_sfn_char(c)) { *outNeedsLFN = TRUE; continue; }
        outSfn[bi++] = (char)c;
    }

    if (bi == 0)
    {
        outSfn[0] = 'F'; outSfn[1] = 'I'; outSfn[2] = 'L'; outSfn[3] = 'E';
        bi = 4;
        *outNeedsLFN = TRUE;
    }

    if (*outNeedsLFN)
    {
        int p = (bi > 5) ? 5 : bi;
        outSfn[p]     = '~';
        outSfn[p + 1] = hex[(hash >> 4) & 0x0F];
        outSfn[p + 2] = hex[hash & 0x0F];
    }

    int ei = 0;
    if (dot >= 0)
    {
        for (i = dot + 1; i < len && ei < 3; i++)
        {
            BYTE c = (BYTE)name[i];
            if (c >= 'a' && c <= 'z') { *outNeedsLFN = TRUE; c = (BYTE)(c - 'a' + 'A'); }
            if (!fat_is_valid_sfn_char(c)) { *outNeedsLFN = TRUE; continue; }
            outSfn[8 + ei++] = (char)c;
        }
    }
}

// Caches for directory sectors and one FAT sector. The VFS lock protects them.
static BLOCKDEV* g_fatDirDev;
static QWORD g_fatDirLBA;
static DWORD g_fatDirCount;             // 0 = empty
static BYTE  g_fatDirBuf[32768];
static BLOCKDEV* g_fatEntDev;           // NULL = empty
static QWORD g_fatEntLBA;
static BYTE  g_fatEntBuf[512];

static BOOL fat_dev_write(const FAT_VOLUME* vol, QWORD lba, DWORD count, const void* buf)
{
    if (g_fatDirDev == vol->dev && lba < g_fatDirLBA + g_fatDirCount && g_fatDirLBA < lba + count) g_fatDirCount = 0;
    if (g_fatEntDev == vol->dev && lba <= g_fatEntLBA && g_fatEntLBA < lba + count) g_fatEntDev = NULL;
    return BlockDev_Write(vol->dev, lba, count, buf);
}

// Read a directory sector together with the rest of its cluster
static BOOL fat_read_dir_sector(const FAT_VOLUME* vol, QWORD lba, BYTE* sec)
{
    if (g_fatDirDev != vol->dev || lba < g_fatDirLBA || lba >= g_fatDirLBA + g_fatDirCount)
    {
        QWORD data = vol->partStartLBA + vol->dataStartLBA;
        DWORD max = sizeof(g_fatDirBuf) / vol->bytesPerSector;
        DWORD count = (lba >= data) ? vol->sectorsPerCluster - (DWORD)((lba - data) % vol->sectorsPerCluster)
                                    : (DWORD)(data - lba);
        if (count > max) count = max;
        g_fatDirCount = 0;
        if (!BlockDev_Read(vol->dev, lba, count, g_fatDirBuf))
            return BlockDev_Read(vol->dev, lba, 1, sec);
        g_fatDirDev = vol->dev;
        g_fatDirLBA = lba;
        g_fatDirCount = count;
    }
    MemCpy(sec, g_fatDirBuf + (lba - g_fatDirLBA) * vol->bytesPerSector, vol->bytesPerSector);
    return TRUE;
}

static QWORD fat_cluster_lba(const FAT_VOLUME* vol, DWORD cluster)
{
    return vol->partStartLBA + vol->dataStartLBA + (QWORD)(cluster - 2) * vol->sectorsPerCluster;
}

static DWORD fat_get_entry(const FAT_VOLUME* vol, DWORD cluster)
{
    if (cluster < 2 || cluster >= vol->totalClusters + 2)
        return 0x0FFFFFFFU;

    DWORD byteOff = vol->isFAT32 ? (cluster * 4) : (cluster * 2);
    DWORD secOff = byteOff / vol->bytesPerSector;
    if (secOff >= vol->fatSizeSectors)
        return 0x0FFFFFFFU;
    DWORD inSec = byteOff % vol->bytesPerSector;

    QWORD lba = vol->partStartLBA + vol->fatStartLBA + secOff;
    if (g_fatEntDev != vol->dev || g_fatEntLBA != lba)
    {
        g_fatEntDev = NULL;
        if (!BlockDev_Read(vol->dev, lba, 1, g_fatEntBuf))
            return 0x0FFFFFFFU;
        g_fatEntDev = vol->dev;
        g_fatEntLBA = lba;
    }
    return vol->isFAT32 ? ((*(DWORD*)(g_fatEntBuf + inSec)) & 0x0FFFFFFFU) : (DWORD)(*(WORD*)(g_fatEntBuf + inSec));
}

// Windows trusts the free cluster count in FSINFO. Mark it as unknown once, because it is not kept up to date.
static void fat_invalidate_fsinfo(FAT_VOLUME* vol)
{
    if (!vol->isFAT32 || vol->fsInfoSector == 0 || vol->fsInfoSector >= vol->reservedSectors)
        return;
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return;
    QWORD lba = vol->partStartLBA + vol->fsInfoSector;
    if (BlockDev_Read(vol->dev, lba, 1, sec) &&
        *(DWORD*)sec == 0x41615252U && *(DWORD*)(sec + 484) == 0x61417272U)
    {
        *(DWORD*)(sec + 488) = 0xFFFFFFFFU;
        *(DWORD*)(sec + 492) = 0xFFFFFFFFU;
        fat_dev_write(vol, lba, 1, sec);
    }
    FreeMemory(sec);
    vol->fsInfoSector = 0;
}

static BOOL fat_set_entry(FAT_VOLUME* vol, DWORD cluster, DWORD val)
{
    vol->freeKnown = FALSE;
    vol->seqFirst = 0;
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return FALSE;

    DWORD byteOff = vol->isFAT32 ? (cluster * 4) : (cluster * 2);
    DWORD secOff = byteOff / vol->bytesPerSector;
    DWORD inSec = byteOff % vol->bytesPerSector;

    BOOL ok = TRUE;
    DWORD f;
    for (f = 0; f < vol->numFATs; f++)
    {
        QWORD lba = vol->partStartLBA + vol->fatStartLBA + (QWORD)f * vol->fatSizeSectors + secOff;
        if (!BlockDev_Read(vol->dev, lba, 1, sec))
        {
            ok = FALSE;
            break;
        }
        if (vol->isFAT32)
        {
            DWORD old = *(DWORD*)(sec + inSec);
            *(DWORD*)(sec + inSec) = (old & 0xF0000000U) | (val & 0x0FFFFFFFU);
        }
        else
        {
            *(WORD*)(sec + inSec) = (WORD)(val & 0xFFFFU);
        }
        if (!fat_dev_write(vol, lba, 1, sec))
        {
            ok = FALSE;
            break;
        }
    }

    FreeMemory(sec);
    return ok;
}

static BOOL fat_is_eoc(const FAT_VOLUME* vol, DWORD val)
{
    if (vol->isFAT32) return (val >= 0x0FFFFFF8U);
    return (val >= 0xFFF8U);
}

static DWORD fat_eoc_val(const FAT_VOLUME* vol)
{
    return vol->isFAT32 ? 0x0FFFFFFFU : 0xFFFFU;
}

static BOOL fat_flush_window(FAT_VOLUME* vol, DWORD winSec, DWORD winCount, const BYTE* winBuf)
{
    vol->freeKnown = FALSE;
    vol->seqFirst = 0;
    fat_invalidate_fsinfo(vol);
    DWORD f;
    for (f = 0; f < vol->numFATs; f++)
    {
        QWORD lba = vol->partStartLBA + vol->fatStartLBA + (QWORD)f * vol->fatSizeSectors + winSec;
        if (!fat_dev_write(vol, lba, winCount, winBuf))
            return FALSE;
    }
    return TRUE;
}

// ~0 if the FAT cannot be read
QWORD FATVFS_GetFreeBytes(FAT_VOLUME* vol)
{
    if (!vol->freeKnown)
    {
        DWORD perSec = vol->bytesPerSector / (vol->isFAT32 ? 4 : 2);
        DWORD winSecs = 65536 / vol->bytesPerSector, end = vol->totalClusters + 2, cl = 0, count = 0;
        BYTE* buf = (BYTE*)AllocateMemory(65536);
        if (!buf) return ~0ULL;
        while (cl < end)
        {
            DWORD sec = cl / perSec, secs = (end - cl + perSec - 1) / perSec, i;
            if (secs > winSecs) secs = winSecs;
            if (sec + secs > vol->fatSizeSectors ||
                !BlockDev_Read(vol->dev, vol->partStartLBA + vol->fatStartLBA + sec, secs, buf))
            {
                FreeMemory(buf);
                return ~0ULL;
            }
            for (i = 0; i < secs * perSec && cl < end; i++, cl++)
            {
                DWORD val = vol->isFAT32 ? (((const DWORD*)buf)[i] & 0x0FFFFFFFU) : ((const WORD*)buf)[i];
                if (cl >= 2 && val == 0) count++;
            }
        }
        FreeMemory(buf);
        vol->freeClusters = count;
        vol->freeKnown = TRUE;
    }
    return (QWORD)vol->freeClusters * vol->clusterSize;
}

static BOOL fat_alloc_chain(FAT_VOLUME* vol, DWORD count, DWORD* outClusters)
{
    if (!vol || count == 0 || !outClusters)
        return FALSE;

    const DWORD kWinMaxSecs = 32; // 16KB FAT window per USB SCSI I/O
    BYTE* winBuf = (BYTE*)AllocateMemory((size_t)kWinMaxSecs * vol->bytesPerSector);
    if (!winBuf)
        return FALSE;

    DWORD entriesPerSec = vol->isFAT32 ? (vol->bytesPerSector / 4) : (vol->bytesPerSector / 2);
    DWORD hint = (vol->nextAllocCluster >= 2 && vol->nextAllocCluster < vol->totalClusters + 2)
                 ? vol->nextAllocCluster : 2;
    DWORD startSec = hint / entriesPerSec;
    if (startSec >= vol->fatSizeSectors)
        startSec = 0;

    // Phase 1: Linearly scan FAT in 32-sector chunks to find `count` free clusters
    DWORD found = 0;
    int pass;
    for (pass = 0; pass < 2 && found < count; pass++)
    {
        DWORD sBegin = (pass == 0) ? startSec : 0;
        DWORD sEnd   = (pass == 0) ? vol->fatSizeSectors : startSec;
        DWORD s = sBegin;
        while (s < sEnd && found < count)
        {
            DWORD chunkSecs = sEnd - s;
            if (chunkSecs > kWinMaxSecs) chunkSecs = kWinMaxSecs;
            QWORD lba = vol->partStartLBA + vol->fatStartLBA + s;
            if (!BlockDev_Read(vol->dev, lba, chunkSecs, winBuf))
            {
                FreeMemory(winBuf);
                return FALSE;
            }
            DWORD secIdx;
            for (secIdx = 0; secIdx < chunkSecs && found < count; secIdx++)
            {
                const BYTE* secPtr = winBuf + (size_t)secIdx * vol->bytesPerSector;
                DWORD baseCl = (s + secIdx) * entriesPerSec;
                DWORD i;
                for (i = 0; i < entriesPerSec && found < count; i++)
                {
                    DWORD cl = baseCl + i;
                    if (cl < 2) continue;
                    if (pass == 0 && cl < hint) continue;
                    if (cl >= vol->totalClusters + 2) break;
                    DWORD val = vol->isFAT32 ? ((*(const DWORD*)(secPtr + i * 4)) & 0x0FFFFFFFU)
                                             : (*(const WORD*)(secPtr + i * 2));
                    if (val == 0)
                        outClusters[found++] = cl;
                }
            }
            s += chunkSecs;
        }
    }

    if (found < count)
    {
        FreeMemory(winBuf);
        return FALSE;
    }

    // Phase 2: Commit the full cluster chain in batched 32-sector FAT windows
    DWORD eoc = fat_eoc_val(vol);
    DWORD curWinSec = 0xFFFFFFFFU;
    DWORD curWinCount = 0;
    BOOL dirty = FALSE;

    DWORD idx;
    for (idx = 0; idx < count; idx++)
    {
        DWORD cl = outClusters[idx];
        DWORD nextVal = (idx + 1 < count) ? outClusters[idx + 1] : eoc;
        DWORD secOff = cl / entriesPerSec;
        DWORD inSecIdx = cl % entriesPerSec;

        if (curWinSec == 0xFFFFFFFFU || secOff < curWinSec || secOff >= curWinSec + curWinCount)
        {
            if (dirty)
            {
                if (!fat_flush_window(vol, curWinSec, curWinCount, winBuf))
                {
                    FreeMemory(winBuf);
                    return FALSE;
                }
                dirty = FALSE;
            }
            curWinSec = secOff;
            curWinCount = vol->fatSizeSectors - curWinSec;
            if (curWinCount > kWinMaxSecs) curWinCount = kWinMaxSecs;
            QWORD lba = vol->partStartLBA + vol->fatStartLBA + curWinSec;
            if (!BlockDev_Read(vol->dev, lba, curWinCount, winBuf))
            {
                FreeMemory(winBuf);
                return FALSE;
            }
        }

        BYTE* secPtr = winBuf + (size_t)(secOff - curWinSec) * vol->bytesPerSector;
        if (vol->isFAT32)
        {
            DWORD old = *(DWORD*)(secPtr + inSecIdx * 4);
            *(DWORD*)(secPtr + inSecIdx * 4) = (old & 0xF0000000U) | (nextVal & 0x0FFFFFFFU);
        }
        else
        {
            *(WORD*)(secPtr + inSecIdx * 2) = (WORD)(nextVal & 0xFFFFU);
        }
        dirty = TRUE;
    }

    if (dirty)
    {
        if (!fat_flush_window(vol, curWinSec, curWinCount, winBuf))
        {
            FreeMemory(winBuf);
            return FALSE;
        }
    }

    vol->nextAllocCluster = outClusters[count - 1] + 1;
    if (vol->nextAllocCluster >= vol->totalClusters + 2)
        vol->nextAllocCluster = 2;

    FreeMemory(winBuf);
    return TRUE;
}

static DWORD fat_alloc_cluster(FAT_VOLUME* vol)
{
    DWORD cl = 0;
    if (fat_alloc_chain(vol, 1, &cl))
        return cl;
    return 0;
}

static void fat_free_chain(FAT_VOLUME* vol, DWORD firstCluster)
{
    vol->freeSeq++;
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return;

    DWORD entriesPerSec = vol->isFAT32 ? (vol->bytesPerSector / 4) : (vol->bytesPerSector / 2);
    DWORD cachedSec = 0xFFFFFFFFU;
    BOOL dirty = FALSE;
    DWORD cur = firstCluster;
    DWORD guard = 0;

    while (cur >= 2 && cur < vol->totalClusters + 2 && !fat_is_eoc(vol, cur) && guard < vol->totalClusters)
    {
        if (cur < vol->nextAllocCluster)
            vol->nextAllocCluster = cur;

        DWORD secOff = cur / entriesPerSec;
        DWORD inSecIdx = cur % entriesPerSec;
        if (secOff >= vol->fatSizeSectors)
            break;

        if (secOff != cachedSec)
        {
            if (dirty)
            {
                fat_flush_window(vol, cachedSec, 1, sec);
                dirty = FALSE;
            }
            QWORD lba = vol->partStartLBA + vol->fatStartLBA + secOff;
            if (!BlockDev_Read(vol->dev, lba, 1, sec))
                break;
            cachedSec = secOff;
        }

        DWORD nxt;
        if (vol->isFAT32)
        {
            DWORD old = *(DWORD*)(sec + inSecIdx * 4);
            nxt = old & 0x0FFFFFFFU;
            *(DWORD*)(sec + inSecIdx * 4) = (old & 0xF0000000U);
        }
        else
        {
            nxt = (DWORD)(*(WORD*)(sec + inSecIdx * 2));
            *(WORD*)(sec + inSecIdx * 2) = 0;
        }
        dirty = TRUE;
        cur = nxt;
        guard++;
    }

    if (dirty && cachedSec != 0xFFFFFFFFU)
        fat_flush_window(vol, cachedSec, 1, sec);

    FreeMemory(sec);
}

// =============================================================================
// Probe & Mount
// =============================================================================
BOOL FATVFS_Probe(BLOCKDEV* dev, QWORD partStartLBA, BOOL* outIsFAT32)
{
    BYTE* sec = (BYTE*)AllocateMemory(512);
    if (!sec) return FALSE;
    BOOL ok = FALSE;
    if (BlockDev_Read(dev, partStartLBA, 1, sec) && sec[510] == 0x55 && sec[511] == 0xAA)
    {
        if (MemCmp(sec + 3, "NTFS    ", 8) != 0 && MemCmp(sec + 3, "EXFAT   ", 8) != 0)
        {
            const FAT_BPB* bpb = (const FAT_BPB*)sec;
            if (bpb->bytesPerSector == 512 && bpb->sectorsPerCluster != 0 &&
                bpb->reservedSectors != 0 && bpb->numFATs >= 1 && bpb->numFATs <= 2)
            {
                DWORD fatSz = (bpb->fatSize16 != 0) ? bpb->fatSize16 : bpb->fatSize32;
                DWORD totSec = (bpb->totalSectors16 != 0) ? bpb->totalSectors16 : bpb->totalSectors32;
                DWORD rootDirSecs = ((bpb->rootEntryCount * 32) + 511) / 512;
                DWORD dataSecs = (totSec > bpb->reservedSectors + bpb->numFATs * fatSz + rootDirSecs)
                                 ? (totSec - (bpb->reservedSectors + bpb->numFATs * fatSz + rootDirSecs)) : 0;
                DWORD clusters = dataSecs / bpb->sectorsPerCluster;
                if (clusters >= 4085) // FAT16 or FAT32
                {
                    ok = TRUE;
                    if (outIsFAT32)
                        *outIsFAT32 = (clusters >= 65525 || bpb->fatSize16 == 0);
                }
            }
        }
    }
    FreeMemory(sec);
    return ok;
}

BOOL FATVFS_Mount(FAT_VOLUME* vol, BLOCKDEV* dev, QWORD partStartLBA, QWORD sectorCount)
{
    MemSet(vol, 0, sizeof(FAT_VOLUME));
    g_fatDirCount = 0;
    g_fatEntDev = NULL;
    BYTE* sec = (BYTE*)AllocateMemory(512);
    if (!sec) return FALSE;
    if (!BlockDev_Read(dev, partStartLBA, 1, sec))
    {
        FreeMemory(sec);
        return FALSE;
    }

    const FAT_BPB* bpb = (const FAT_BPB*)sec;
    vol->dev = dev;
    vol->partStartLBA = partStartLBA;
    vol->bytesPerSector = bpb->bytesPerSector;
    vol->sectorsPerCluster = bpb->sectorsPerCluster;
    vol->clusterSize = vol->bytesPerSector * vol->sectorsPerCluster;
    vol->reservedSectors = bpb->reservedSectors;
    vol->numFATs = bpb->numFATs;
    vol->rootEntryCount = bpb->rootEntryCount;
    vol->fatSizeSectors = (bpb->fatSize16 != 0) ? bpb->fatSize16 : bpb->fatSize32;
    vol->rootDirSectors = ((vol->rootEntryCount * 32) + (vol->bytesPerSector - 1)) / vol->bytesPerSector;
    vol->fatStartLBA = vol->reservedSectors;
    vol->rootDirStartLBA = vol->fatStartLBA + vol->numFATs * vol->fatSizeSectors;
    vol->dataStartLBA = vol->rootDirStartLBA + vol->rootDirSectors;

    DWORD totSec = (bpb->totalSectors16 != 0) ? bpb->totalSectors16 : bpb->totalSectors32;
    if (totSec == 0) totSec = (DWORD)sectorCount;
    DWORD dataSecs = (totSec > vol->dataStartLBA) ? (totSec - vol->dataStartLBA) : 0;
    vol->totalClusters = dataSecs / vol->sectorsPerCluster;
    vol->isFAT32 = (vol->totalClusters >= 65525 || bpb->fatSize16 == 0);
    vol->rootCluster = vol->isFAT32 ? bpb->rootCluster : 0;
    vol->nextAllocCluster = 2;
    vol->fsInfoSector = vol->isFAT32 ? bpb->fsInfo : 0;

    // Extract volume label
    const char* rawLabel = vol->isFAT32 ? bpb->volumeLabel : (const char*)(sec + 43);
    int k;
    for (k = 0; k < 11; k++)
        vol->label[k] = rawLabel[k];
    vol->label[11] = '\0';
    for (k = 10; k >= 0 && vol->label[k] == ' '; k--)
        vol->label[k] = '\0';
    if (vol->label[0] == '\0')
        SPrintf(vol->label, vol->isFAT32 ? "FAT32" : "FAT16");

    FreeMemory(sec);
    return (vol->totalClusters >= 4085);
}

// =============================================================================
// Directory Scan (supports FAT16 fixed root + FAT32 cluster chains + LFN)
// =============================================================================
typedef struct
{
    char  name[VFS_MAX_NAME];
    BOOL  isDir;
    DWORD firstCluster;
    DWORD fileSize;
    QWORD sfnSectorLBA;
    DWORD sfnSlotIdx;
    int   lfnCount;
    DWORD writeTime;
    QWORD lfnSectorLBA[FAT_MAX_LFN_SLOTS];   // the LFN slots can start in an earlier sector
    DWORD lfnSlotIdx[FAT_MAX_LFN_SLOTS];
} FAT_ITEM;

static void fat_extract_lfn_part(const FAT_LFN_ENT* lfn, WORD* lfnWBuf, int maxW)
{
    int seq = (lfn->ord & 0x3F) - 1;
    if (seq < 0 || seq * 13 >= maxW - 1)
        return;
    int base = seq * 13;
    WORD chars[13];
    int i;
    for (i = 0; i < 5; i++) chars[i] = lfn->name1[i];
    for (i = 0; i < 6; i++) chars[5 + i] = lfn->name2[i];
    for (i = 0; i < 2; i++) chars[11 + i] = lfn->name3[i];

    for (i = 0; i < 13 && base + i < maxW - 1; i++)
    {
        if (chars[i] == 0x0000 || chars[i] == 0xFFFF)
        {
            lfnWBuf[base + i] = 0x0000;
            break;
        }
        lfnWBuf[base + i] = chars[i];
    }
}

static int fat_scan_dir(FAT_VOLUME* vol, DWORD dirCluster,
                        const char* findName, FAT_ITEM* foundItem,
                        VFS_DIRENTRY* outEntries, int maxEntries)
{
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return -1;

    int count = 0;
    WORD lfnWBuf[VFS_MAX_NAME];
    BOOL hasLFN = FALSE;
    int lfnCount = 0;
    QWORD lfnLBA[FAT_MAX_LFN_SLOTS];
    DWORD lfnSlot[FAT_MAX_LFN_SLOTS];
    MemSet(lfnWBuf, 0, sizeof(lfnWBuf));

    BOOL fixedRoot = (!vol->isFAT32 && dirCluster == 0);
    DWORD curCluster = dirCluster;
    DWORD secInClus = 0;
    DWORD rootSecIdx = 0;
    int guard = 0;

    while (guard < FAT_MAX_DIR_SECTORS)
    {
        QWORD lba;
        if (fixedRoot)
        {
            if (rootSecIdx >= vol->rootDirSectors)
                break;
            lba = vol->partStartLBA + vol->rootDirStartLBA + rootSecIdx;
            rootSecIdx++;
        }
        else
        {
            if (curCluster < 2 || curCluster >= vol->totalClusters + 2 || fat_is_eoc(vol, curCluster))
                break;
            lba = fat_cluster_lba(vol, curCluster) + secInClus;
            secInClus++;
            if (secInClus >= vol->sectorsPerCluster)
            {
                secInClus = 0;
                curCluster = fat_get_entry(vol, curCluster);
            }
        }
        guard++;

        if (!fat_read_dir_sector(vol, lba, sec))
        {
            DebugLog_Write("FAT", "DIR_READ_FAIL dirCl=%u curCl=%u lba=%lu guard=%d",
                           dirCluster, curCluster, lba, guard);
            vol->scanError = TRUE;
            if (guard == 1 && !findName)
            {
                FreeMemory(sec);
                return -1;
            }
            break;
        }

        DWORD slots = vol->bytesPerSector / 32;
        DWORD s;
        for (s = 0; s < slots; s++)
        {
            const FAT_DIR_ENT* ent = (const FAT_DIR_ENT*)(sec + s * 32);
            BYTE firstByte = (BYTE)ent->name[0];

            if (firstByte == 0x00)
            {
                FreeMemory(sec);
                return count;
            }
            if (firstByte == 0xE5)
            {
                hasLFN = FALSE;
                lfnCount = 0;
                MemSet(lfnWBuf, 0, sizeof(lfnWBuf));
                continue;
            }
            if (ent->attr == FAT_ATTR_LFN)
            {
                const FAT_LFN_ENT* lfn = (const FAT_LFN_ENT*)ent;
                if (lfn->ord & 0x40)
                {
                    MemSet(lfnWBuf, 0, sizeof(lfnWBuf));
                    lfnCount = 0;
                }
                fat_extract_lfn_part(lfn, lfnWBuf, VFS_MAX_NAME);
                hasLFN = TRUE;
                if (lfnCount < FAT_MAX_LFN_SLOTS)
                {
                    lfnLBA[lfnCount] = lba;
                    lfnSlot[lfnCount] = s;
                    lfnCount++;
                }
                continue;
            }
            if (ent->attr & FAT_ATTR_VOLUME_ID)
            {
                hasLFN = FALSE;
                lfnCount = 0;
                continue;
            }

            char nm[VFS_MAX_NAME];
            if (hasLFN && lfnWBuf[0] != 0)
                fat_utf16_to_utf8(lfnWBuf, VFS_MAX_NAME - 1, nm, sizeof(nm));
            else
            {
                // Windows keeps "report.txt" as a short name, with a mark for small letters in each part
                char sfn[11];
                int k;
                for (k = 0; k < 11; k++)
                    sfn[k] = (ent->name[k] >= 'A' && ent->name[k] <= 'Z' && (ent->ntRes & (k < 8 ? 0x08 : 0x10)))
                             ? (char)(ent->name[k] + 32) : ent->name[k];
                fat_sfn_to_str(sfn, nm);
            }

            int curLfnCount = hasLFN ? lfnCount : 0;
            hasLFN = FALSE;
            lfnCount = 0;
            MemSet(lfnWBuf, 0, sizeof(lfnWBuf));

            if ((nm[0] == '.' && nm[1] == '\0') || (nm[0] == '.' && nm[1] == '.' && nm[2] == '\0'))
                continue;

            DWORD fClus = ((DWORD)ent->fstClusHI << 16) | ent->fstClusLO;
            BOOL isDir = ((ent->attr & FAT_ATTR_DIRECTORY) != 0);

            if (findName)
            {
                if (fat_stricmp(nm, findName) == 0)
                {
                    if (foundItem)
                    {
                        MemSet(foundItem, 0, sizeof(*foundItem));
                        MemCpy(foundItem->name, nm, strlen(nm) + 1);
                        foundItem->isDir = isDir;
                        foundItem->firstCluster = fClus;
                        foundItem->fileSize = ent->fileSize;
                        foundItem->writeTime = (DWORD)ent->wrtDate << 16 | ent->wrtTime;
                        foundItem->sfnSectorLBA = lba;
                        foundItem->sfnSlotIdx = s;
                        foundItem->lfnCount = curLfnCount;
                        MemCpy(foundItem->lfnSectorLBA, lfnLBA, curLfnCount * sizeof(lfnLBA[0]));
                        MemCpy(foundItem->lfnSlotIdx, lfnSlot, curLfnCount * sizeof(lfnSlot[0]));
                    }
                    FreeMemory(sec);
                    return 1;
                }
            }
            else if (outEntries && count < maxEntries)
            {
                MemSet(&outEntries[count], 0, sizeof(VFS_DIRENTRY));
                MemCpy(outEntries[count].name, nm, strlen(nm) + 1);
                outEntries[count].isDir = isDir;
                outEntries[count].size = isDir ? 0 : ent->fileSize;
                outEntries[count].mtime = VFS_FromDosTime((DWORD)ent->wrtDate << 16 | ent->wrtTime);
                count++;
                if (count >= maxEntries)
                {
                    FreeMemory(sec);
                    return count;
                }
            }
        }
    }

    if (guard >= FAT_MAX_DIR_SECTORS)
    {
        DebugLog_Write("FAT", "DIR_GUARD_HIT dirCl=%u curCl=%u cnt=%d", dirCluster, curCluster, count);
    }

    FreeMemory(sec);
    return count;
}

static BOOL fat_resolve_path(FAT_VOLUME* vol, const char* relPath, FAT_ITEM* outItem)
{
    MemSet(outItem, 0, sizeof(*outItem));
    outItem->isDir = TRUE;
    outItem->firstCluster = vol->isFAT32 ? vol->rootCluster : 0;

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

        FAT_ITEM next;
        if (fat_scan_dir(vol, outItem->firstCluster, comp, &next, NULL, 0) != 1)
            return FALSE;
        *outItem = next;
        if (*p && !outItem->isDir)
            return FALSE;
    }
    return TRUE;
}

static BOOL fat_split_parent(FAT_VOLUME* vol, const char* relPath, DWORD* outParentCluster, char* outLeaf)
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
        *outParentCluster = vol->isFAT32 ? vol->rootCluster : 0;
        MemCpy(outLeaf, clean, len + 1);
        return TRUE;
    }

    clean[lastSlash] = '\0';
    MemCpy(outLeaf, clean + lastSlash + 1, len - lastSlash);
    FAT_ITEM parent;
    if (!fat_resolve_path(vol, clean, &parent) || !parent.isDir)
        return FALSE;
    *outParentCluster = parent.firstCluster;
    return TRUE;
}

int FATVFS_ListDir(FAT_VOLUME* vol, const char* relPath, VFS_DIRENTRY* entries, int maxEntries)
{
    FAT_ITEM dir;
    if (!fat_resolve_path(vol, relPath, &dir) || !dir.isDir)
        return -1;
    vol->scanError = FALSE;
    return fat_scan_dir(vol, dir.firstCluster, NULL, NULL, entries, maxEntries);
}

BOOL FATVFS_ReadFileAt(FAT_VOLUME* vol, const char* relPath, QWORD offset, void* buf, QWORD maxLen, QWORD* outRead)
{
    if (outRead) *outRead = 0;
    FAT_ITEM item;
    if (!fat_resolve_path(vol, relPath, &item) || item.isDir)
        return FALSE;

    if (offset >= item.fileSize)
        return TRUE;

    QWORD avail = item.fileSize - offset;
    QWORD toRead = (avail < maxLen) ? avail : maxLen;
    if (toRead == 0)
        return TRUE;

    DWORD maxRunClusters = 32768U / vol->clusterSize;
    if (maxRunClusters < 1) maxRunClusters = 1;
    BYTE* runBuf = (BYTE*)AllocateMemory((size_t)maxRunClusters * vol->clusterSize);
    BYTE* fatSec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!runBuf || !fatSec)
    {
        if (runBuf) FreeMemory(runBuf);
        if (fatSec) FreeMemory(fatSec);
        return FALSE;
    }

    DWORD entriesPerSec = vol->isFAT32 ? (vol->bytesPerSector / 4) : (vol->bytesPerSector / 2);
    DWORD cachedFatSec = 0xFFFFFFFFU;
    BYTE* out = (BYTE*)buf;
    QWORD remaining = toRead;
    DWORD cur = item.firstCluster;

    // Skip clusters prior to offset
    QWORD skipClusters = offset / vol->clusterSize;
    DWORD offInCl = (DWORD)(offset % vol->clusterSize);
    // Reading on where the last call stopped: no need to follow the chain from the start again
    if (vol->seqFirst >= 2 && vol->seqFirst == item.firstCluster && vol->seqIndex <= skipClusters)
    {
        cur = vol->seqCluster;
        skipClusters -= vol->seqIndex;
    }
    while (skipClusters > 0 && cur >= 2 && cur < vol->totalClusters + 2 && !fat_is_eoc(vol, cur))
    {
        DWORD secOff = cur / entriesPerSec;
        DWORD inSecIdx = cur % entriesPerSec;
        if (secOff >= vol->fatSizeSectors) { cur = 0x0FFFFFFFU; break; }
        if (secOff != cachedFatSec)
        {
            if (!BlockDev_Read(vol->dev, vol->partStartLBA + vol->fatStartLBA + secOff, 1, fatSec))
            {
                FreeMemory(fatSec);
                FreeMemory(runBuf);
                return FALSE;
            }
            cachedFatSec = secOff;
        }
        cur = vol->isFAT32 ? ((*(const DWORD*)(fatSec + inSecIdx * 4)) & 0x0FFFFFFFU)
                           : (DWORD)(*(const WORD*)(fatSec + inSecIdx * 2));
        skipClusters--;
    }

    // Handle unaligned partial starting cluster
    if (offInCl > 0 && remaining > 0 && cur >= 2 && cur < vol->totalClusters + 2 && !fat_is_eoc(vol, cur))
    {
        if (!BlockDev_Read(vol->dev, fat_cluster_lba(vol, cur), vol->sectorsPerCluster, runBuf))
        {
            FreeMemory(fatSec);
            FreeMemory(runBuf);
            return FALSE;
        }
        DWORD clAvail = vol->clusterSize - offInCl;
        DWORD chunk = (remaining < clAvail) ? (DWORD)remaining : clAvail;
        MemCpy(out, runBuf + offInCl, chunk);
        out += chunk;
        remaining -= chunk;

        DWORD secOff = cur / entriesPerSec;
        DWORD inSecIdx = cur % entriesPerSec;
        if (secOff >= vol->fatSizeSectors)
        {
            cur = 0x0FFFFFFFU;
        }
        else
        {
            if (secOff != cachedFatSec)
            {
                if (!BlockDev_Read(vol->dev, vol->partStartLBA + vol->fatStartLBA + secOff, 1, fatSec))
                {
                    FreeMemory(fatSec);
                    FreeMemory(runBuf);
                    return FALSE;
                }
                cachedFatSec = secOff;
            }
            cur = vol->isFAT32 ? ((*(const DWORD*)(fatSec + inSecIdx * 4)) & 0x0FFFFFFFU)
                               : (DWORD)(*(const WORD*)(fatSec + inSecIdx * 2));
        }
    }

    while (remaining > 0 && cur >= 2 && cur < vol->totalClusters + 2 && !fat_is_eoc(vol, cur))
    {
        DWORD runStart = cur;
        DWORD runClusters = 0;
        DWORD maxNeeded = (DWORD)((remaining + vol->clusterSize - 1) / vol->clusterSize);
        if (maxNeeded > maxRunClusters) maxNeeded = maxRunClusters;

        while (runClusters < maxNeeded && cur >= 2 && cur < vol->totalClusters + 2 && !fat_is_eoc(vol, cur))
        {
            if (runClusters > 0 && cur != runStart + runClusters)
                break;
            runClusters++;
            DWORD secOff = cur / entriesPerSec;
            DWORD inSecIdx = cur % entriesPerSec;
            if (secOff >= vol->fatSizeSectors)
            {
                cur = 0x0FFFFFFFU;
                break;
            }
            if (secOff != cachedFatSec)
            {
                if (!BlockDev_Read(vol->dev, vol->partStartLBA + vol->fatStartLBA + secOff, 1, fatSec))
                {
                    FreeMemory(fatSec);
                    FreeMemory(runBuf);
                    return FALSE;
                }
                cachedFatSec = secOff;
            }
            cur = vol->isFAT32 ? ((*(const DWORD*)(fatSec + inSecIdx * 4)) & 0x0FFFFFFFU)
                               : (DWORD)(*(const WORD*)(fatSec + inSecIdx * 2));
        }

        if (!BlockDev_Read(vol->dev, fat_cluster_lba(vol, runStart), runClusters * vol->sectorsPerCluster, runBuf))
        {
            FreeMemory(fatSec);
            FreeMemory(runBuf);
            return FALSE;
        }
        QWORD runBytes = (QWORD)runClusters * vol->clusterSize;
        DWORD chunk = (remaining < runBytes) ? (DWORD)remaining : (DWORD)runBytes;
        MemCpy(out, runBuf, chunk);
        out += chunk;
        remaining -= chunk;
    }

    FreeMemory(fatSec);
    FreeMemory(runBuf);
    if (outRead) *outRead = toRead - remaining;
    if (remaining == 0 && (offset + toRead) % vol->clusterSize == 0 && cur >= 2 && !fat_is_eoc(vol, cur))
    {
        vol->seqFirst = item.firstCluster;
        vol->seqIndex = (offset + toRead) / vol->clusterSize;
        vol->seqCluster = cur;
    }
    return (remaining == 0);
}

BOOL FATVFS_ReadFile(FAT_VOLUME* vol, const char* relPath, void* buf, QWORD maxLen, QWORD* outRead)
{
    return FATVFS_ReadFileAt(vol, relPath, 0, buf, maxLen, outRead);
}

// Clear the slots of an entry (SFN and all of its LFN slots, which can lie in earlier sectors)
static BOOL fat_remove_entry(FAT_VOLUME* vol, const FAT_ITEM* item)
{
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return FALSE;
    QWORD loaded = 0;
    BOOL ok = TRUE;
    int k;
    // SFN first: without it the LFN slots are only leftovers
    for (k = -1; k < item->lfnCount && ok; k++)
    {
        QWORD lba  = (k < 0) ? item->sfnSectorLBA : item->lfnSectorLBA[k];
        DWORD slot = (k < 0) ? item->sfnSlotIdx : item->lfnSlotIdx[k];
        if (lba != loaded)
        {
            if (loaded && !fat_dev_write(vol, loaded, 1, sec)) ok = FALSE;
            if (ok && !BlockDev_Read(vol->dev, lba, 1, sec)) ok = FALSE;
            loaded = ok ? lba : 0;
            if (!ok) break;
        }
        sec[slot * 32] = 0xE5;
    }
    if (ok && loaded) ok = fat_dev_write(vol, loaded, 1, sec);
    FreeMemory(sec);
    return ok;
}

BOOL FATVFS_DeleteFile(FAT_VOLUME* vol, const char* relPath)
{
    DWORD parentClus = 0;
    char leaf[VFS_MAX_NAME];
    if (!fat_split_parent(vol, relPath, &parentClus, leaf))
        return FALSE;

    FAT_ITEM item;
    if (fat_scan_dir(vol, parentClus, leaf, &item, NULL, 0) != 1 || item.isDir)
        return FALSE;

    // The entry goes first: a failure in between only leaves unused clusters behind
    if (!fat_remove_entry(vol, &item))
        return FALSE;
    if (item.firstCluster >= 2)
        fat_free_chain(vol, item.firstCluster);
    return TRUE;
}

// A free slot that starts with 0x00 ends the directory. If a new entry does not fit in front of the end of
// this sector and goes to a later one, the rest of this sector has to become deleted slots (0xE5).
// Otherwise the new entry lies behind the end and never shows up.
static BOOL fat_move_dir_end(FAT_VOLUME* vol, QWORD lba, BYTE* sec)
{
    BOOL changed = FALSE;
    for (DWORD s = 0; s < vol->bytesPerSector / 32; s++)
    {
        if (sec[s * 32] != 0x00) continue;
        sec[s * 32] = 0xE5;
        changed = TRUE;
    }
    return changed ? fat_dev_write(vol, lba, 1, sec) : TRUE;
}

typedef struct
{
    BOOL  fixedRoot;
    DWORD cluster;
    DWORD lastCluster;
    DWORD secInClus;
    DWORD rootSecIdx;
    int   guard;
} FAT_DIR_ITER;

static void fat_dir_begin(const FAT_VOLUME* vol, DWORD dirCluster, FAT_DIR_ITER* it)
{
    MemSet(it, 0, sizeof(*it));
    it->fixedRoot = (!vol->isFAT32 && dirCluster == 0);
    it->cluster = it->lastCluster = dirCluster;
}

// LBA of the next directory sector, 0 at the end
static QWORD fat_dir_next(const FAT_VOLUME* vol, FAT_DIR_ITER* it)
{
    if (it->guard >= FAT_MAX_DIR_SECTORS) return 0;
    if (it->fixedRoot)
    {
        if (it->rootSecIdx >= vol->rootDirSectors) return 0;
        it->guard++;
        return vol->partStartLBA + vol->rootDirStartLBA + it->rootSecIdx++;
    }
    if (it->cluster < 2 || it->cluster >= vol->totalClusters + 2 || fat_is_eoc(vol, it->cluster)) return 0;
    it->lastCluster = it->cluster;
    QWORD lba = fat_cluster_lba(vol, it->cluster) + it->secInClus++;
    if (it->secInClus >= vol->sectorsPerCluster)
    {
        it->secInClus = 0;
        it->cluster = fat_get_entry(vol, it->cluster);
    }
    it->guard++;
    return lba;
}

static int fat_hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void fat_put_tail(char sfn[11], int p, DWORD value, int digits)
{
    static const char hex[] = "0123456789ABCDEF";
    int i;
    for (i = p; i < 8; i++) sfn[i] = ' ';
    sfn[p] = '~';
    for (i = 0; i < digits; i++)
        sfn[p + 1 + i] = hex[(value >> ((digits - 1 - i) * 4)) & 0x0F];
}

// Two entries of a directory must not have the same 8.3 name, so pick a tail (~XX, then ~XXXX) that is free.
static BOOL fat_unique_sfn(FAT_VOLUME* vol, DWORD parentClus, char sfn[11], BOOL* needsLFN)
{
    int digits;
    char base[11];
    MemCpy(base, sfn, 11);
    int baseLen = 0;
    if (!*needsLFN)
    {
        while (baseLen < 8 && base[baseLen] != ' ') baseLen++;
    }
    else
    {
        while (baseLen < 8 && base[baseLen] != '~') baseLen++;
    }

    BYTE* used = (BYTE*)AllocateMemory(8192);
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    BOOL result = FALSE;
    if (used && sec)
    {
        for (digits = 2; digits <= 4 && !result; digits += 2)
        {
            int p = (baseLen > 7 - digits) ? 7 - digits : baseLen;
            BOOL exactTaken = FALSE;
            MemSet(used, 0, 8192);

            FAT_DIR_ITER it;
            fat_dir_begin(vol, parentClus, &it);
            QWORD lba;
            BOOL end = FALSE, failed = FALSE;
            while (!end && (lba = fat_dir_next(vol, &it)) != 0)
            {
                if (!fat_read_dir_sector(vol, lba, sec)) { failed = TRUE; break; }
                DWORD s;
                for (s = 0; s < vol->bytesPerSector / 32; s++)
                {
                    const FAT_DIR_ENT* ent = (const FAT_DIR_ENT*)(sec + s * 32);
                    if ((BYTE)ent->name[0] == 0x00) { end = TRUE; break; }
                    if ((BYTE)ent->name[0] == 0xE5 || ent->attr == FAT_ATTR_LFN) continue;
                    if (MemCmp(ent->name, base, 11) == 0) exactTaken = TRUE;
                    if (MemCmp(ent->name, base, p) != 0 || ent->name[p] != '~' ||
                        MemCmp(ent->name + 8, base + 8, 3) != 0)
                        continue;
                    DWORD v = 0;
                    int i;
                    for (i = 0; i < digits; i++)
                    {
                        int h = fat_hex_value(ent->name[p + 1 + i]);
                        if (h < 0) break;
                        v = (v << 4) | (DWORD)h;
                    }
                    if (i < digits || (p + 1 + digits < 8 && ent->name[p + 1 + digits] != ' ')) continue;
                    used[v >> 3] |= (BYTE)(1U << (v & 7));
                }
            }
            if (failed) break;
            if (!exactTaken) { result = TRUE; break; }   // the name from fat_make_sfn is free

            DWORD limit = (digits == 2) ? 0x100 : 0x10000, v;
            for (v = 0; v < limit; v++)
            {
                if (used[v >> 3] & (1U << (v & 7))) continue;
                fat_put_tail(sfn, p, v, digits);
                *needsLFN = TRUE;
                result = TRUE;
                break;
            }
        }
    }
    if (used) FreeMemory(used);
    if (sec) FreeMemory(sec);
    return result;
}

// Add an entry (LFN slots and SFN) for `leaf` to a directory
static BOOL fat_add_entry(FAT_VOLUME* vol, DWORD parentClus, const char* leaf, BYTE attr,
                          DWORD firstClus, DWORD fileSize)
{
    char sfn[11];
    BOOL needsLFN = FALSE;
    fat_make_sfn(leaf, sfn, &needsLFN);
    if (!fat_unique_sfn(vol, parentClus, sfn, &needsLFN))
        return FALSE;

    WORD wLeaf[160];
    int nameLen = fat_utf8_to_utf16(leaf, wLeaf, 156);
    int lfnCount = needsLFN ? ((nameLen + 12) / 13) : 0;
    if (lfnCount > 12) lfnCount = 12;
    int totalSlots = lfnCount + 1;

    BYTE entBuf[32 * 14];
    MemSet(entBuf, 0, sizeof(entBuf));
    BYTE chk = fat_lfn_checksum(sfn);

    int i;
    for (i = 0; i < lfnCount; i++)
    {
        int seq = lfnCount - i; // descending order: N|0x40, N-1, ..., 1
        FAT_LFN_ENT* lfn = (FAT_LFN_ENT*)(entBuf + i * 32);
        lfn->ord = (BYTE)(seq | ((i == 0) ? 0x40 : 0));
        lfn->attr = FAT_ATTR_LFN;
        lfn->type = 0;
        lfn->chksum = chk;
        lfn->fstClusLO = 0;

        int base = (seq - 1) * 13;
        WORD w[13];
        int k;
        for (k = 0; k < 13; k++)
        {
            int idx = base + k;
            if (idx < nameLen) w[k] = wLeaf[idx];
            else if (idx == nameLen) w[k] = 0x0000;
            else w[k] = 0xFFFF;
        }
        for (k = 0; k < 5; k++) lfn->name1[k] = w[k];
        for (k = 0; k < 6; k++) lfn->name2[k] = w[5 + k];
        for (k = 0; k < 2; k++) lfn->name3[k] = w[11 + k];
    }

    FAT_DIR_ENT* de = (FAT_DIR_ENT*)(entBuf + lfnCount * 32);
    MemCpy(de->name, sfn, 11);
    de->attr = attr;
    de->fstClusHI = (WORD)(firstClus >> 16);
    de->fstClusLO = (WORD)(firstClus & 0xFFFF);
    de->fileSize = fileSize;
    DWORD now = VFS_ToDosTime(VFS_Now());
    de->crtDate = de->wrtDate = de->lstAccDate = (WORD)(now >> 16);
    de->crtTime = de->wrtTime = (WORD)now;

    // Find totalSlots consecutive free slots in a single sector of the directory
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return FALSE;

    FAT_DIR_ITER it;
    fat_dir_begin(vol, parentClus, &it);
    QWORD lba;
    while ((lba = fat_dir_next(vol, &it)) != 0)
    {
        if (!fat_read_dir_sector(vol, lba, sec))
        {
            FreeMemory(sec);
            return FALSE;
        }

        int runStart = -1, runLen = 0;
        DWORD s;
        for (s = 0; s < vol->bytesPerSector / 32; s++)
        {
            BYTE fb = sec[s * 32];
            if (fb == 0x00 || fb == 0xE5)
            {
                if (runStart < 0) runStart = (int)s;
                runLen++;
                if (runLen >= totalSlots)
                {
                    MemCpy(sec + runStart * 32, entBuf, totalSlots * 32);
                    BOOL ok = fat_dev_write(vol, lba, 1, sec);
                    FreeMemory(sec);
                    return ok;
                }
            }
            else
            {
                runStart = -1;
                runLen = 0;
            }
        }
        if (!fat_move_dir_end(vol, lba, sec))
        {
            FreeMemory(sec);
            return FALSE;
        }
    }
    FreeMemory(sec);

    // Grow the directory. The FAT16 root has a fixed size, and other directories are limited to 2 MB.
    if (it.fixedRoot || it.guard >= FAT_MAX_DIR_SECTORS || it.lastCluster < 2)
        return FALSE;
    DWORD newCl = fat_alloc_cluster(vol);
    if (newCl < 2)
        return FALSE;
    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    BOOL ok = FALSE;
    if (clBuf)
    {
        MemSet(clBuf, 0, vol->clusterSize);
        MemCpy(clBuf, entBuf, totalSlots * 32);
        // Fill the cluster before it becomes part of the directory
        ok = fat_dev_write(vol, fat_cluster_lba(vol, newCl), vol->sectorsPerCluster, clBuf) &&
             fat_set_entry(vol, it.lastCluster, newCl);
        FreeMemory(clBuf);
    }
    if (!ok)
        fat_free_chain(vol, newCl);
    return ok;
}

// =============================================================================
// Writing: reserve clusters, write the data in pieces, then publish the file in its directory.
// An existing file stays untouched until the new data is completely on the disk.
// =============================================================================
BOOL FATVFS_WriteBegin(FAT_VOLUME* vol, QWORD len, VFS_WRITE_JOB* job)
{
    MemSet(job, 0, sizeof(*job));
    job->len = len;
    if (len > 0xFFFFFFFFULL)
        return FALSE;   // FAT file size limit: 4 GB - 1
    if (len == 0)
        return TRUE;
    DWORD clusters = (DWORD)((len + vol->clusterSize - 1) / vol->clusterSize);
    if (clusters > vol->totalClusters)
        return FALSE;
    job->map = AllocateMemory((QWORD)clusters * sizeof(DWORD));
    if (!job->map)
        return FALSE;
    if (!fat_alloc_chain(vol, clusters, (DWORD*)job->map))
    {
        FreeMemory(job->map);
        job->map = NULL;
        return FALSE;
    }
    job->count = clusters;
    return TRUE;
}

// Fill the job with the clusters of an existing file, to write into it. Kept from the last call if nothing changed.
BOOL FATVFS_UpdateBegin(FAT_VOLUME* vol, const char* relPath, VFS_WRITE_JOB* job)
{
    FAT_ITEM item;
    if (!fat_resolve_path(vol, relPath, &item) || item.isDir || item.fileSize == 0)
        return FALSE;
    if (job->map && job->seq == vol->freeSeq && job->len == item.fileSize && ((DWORD*)job->map)[0] == item.firstCluster)
        return TRUE;
    if (job->map) FreeMemory(job->map);
    MemSet(job, 0, sizeof(*job));
    DWORD need = (DWORD)(((QWORD)item.fileSize + vol->clusterSize - 1) / vol->clusterSize);
    if (need > vol->totalClusters) return FALSE;
    const DWORD entSize = vol->isFAT32 ? 4 : 2;
    const DWORD window = 16384;
    const DWORD perSec = vol->bytesPerSector / entSize, winSecs = window / vol->bytesPerSector;
    DWORD* list = (DWORD*)AllocateMemory((QWORD)need * sizeof(DWORD));
    BYTE* win = (BYTE*)AllocateMemory(window);
    DWORD cur = item.firstCluster, winFirst = 0, winCount = 0, i;
    BOOL ok = list && win;
    for (i = 0; i < need && ok; i++)
    {
        if (cur < 2 || cur >= vol->totalClusters + 2 || fat_is_eoc(vol, cur)) { ok = FALSE; break; }
        list[i] = cur;
        if (i + 1 == need) break;
        DWORD sec = cur / perSec;
        if (sec >= vol->fatSizeSectors) { ok = FALSE; break; }
        if (sec < winFirst || sec >= winFirst + winCount)
        {
            winFirst = sec;
            winCount = (vol->fatSizeSectors - sec < winSecs) ? vol->fatSizeSectors - sec : winSecs;
            if (!BlockDev_Read(vol->dev, vol->partStartLBA + vol->fatStartLBA + sec, winCount, win)) { ok = FALSE; break; }
        }
        const BYTE* at = win + (QWORD)(sec - winFirst) * vol->bytesPerSector + (cur % perSec) * entSize;
        cur = vol->isFAT32 ? (*(const DWORD*)at & 0x0FFFFFFFU) : (DWORD)*(const WORD*)at;
    }
    if (win) FreeMemory(win);
    if (!ok)
    {
        if (list) FreeMemory(list);
        return FALSE;
    }
    job->map = list;
    job->count = need;
    job->len = item.fileSize;
    job->seq = vol->freeSeq;
    return TRUE;
}

BOOL FATVFS_WriteChunk(FAT_VOLUME* vol, const VFS_WRITE_JOB* job, QWORD offset, const void* buf, DWORD len)
{
    if (offset % vol->bytesPerSector || offset + len > job->len)
        return FALSE;
    const DWORD* list = (const DWORD*)job->map;
    const BYTE* in = (const BYTE*)buf;
    DWORD bounce = (vol->clusterSize > 32768U) ? vol->clusterSize : 32768U;
    BYTE* runBuf = (BYTE*)AllocateMemory(bounce);
    if (!runBuf) return FALSE;

    BOOL ok = TRUE;
    while (len > 0 && ok)
    {
        DWORD idx = (DWORD)(offset / vol->clusterSize);
        DWORD inCl = (DWORD)(offset % vol->clusterSize);
        DWORD avail = vol->clusterSize - inCl;
        DWORD n = 1;
        while (idx + n < job->count && avail < len && avail + vol->clusterSize <= bounce &&
               list[idx + n] == list[idx] + n)
        {
            avail += vol->clusterSize;
            n++;
        }
        DWORD chunk = (len < avail) ? len : avail;
        DWORD sectors = (chunk + vol->bytesPerSector - 1) / vol->bytesPerSector;
        MemCpy(runBuf, in, chunk);
        MemSet(runBuf + chunk, 0, sectors * vol->bytesPerSector - chunk);
        ok = fat_dev_write(vol, fat_cluster_lba(vol, list[idx]) + inCl / vol->bytesPerSector, sectors, runBuf);
        in += chunk;
        offset += chunk;
        len -= chunk;
    }
    FreeMemory(runBuf);
    return ok;
}

void FATVFS_WriteAbort(FAT_VOLUME* vol, VFS_WRITE_JOB* job)
{
    if (job->map)
    {
        fat_free_chain(vol, ((DWORD*)job->map)[0]);
        FreeMemory(job->map);
    }
    job->map = NULL;
    job->count = 0;
}

BOOL FATVFS_WriteCommit(FAT_VOLUME* vol, const char* relPath, VFS_WRITE_JOB* job)
{
    DWORD parentClus = 0;
    char leaf[VFS_MAX_NAME];
    if (!fat_split_parent(vol, relPath, &parentClus, leaf))
        return FALSE;
    DWORD firstClus = job->map ? ((DWORD*)job->map)[0] : 0;

    FAT_ITEM existing;
    if (fat_scan_dir(vol, parentClus, leaf, &existing, NULL, 0) == 1)
    {
        if (existing.isDir)
            return FALSE;
        // Point the entry at the new data, then free the old clusters
        BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
        if (!sec) return FALSE;
        BOOL ok = FALSE;
        if (BlockDev_Read(vol->dev, existing.sfnSectorLBA, 1, sec))
        {
            FAT_DIR_ENT* de = (FAT_DIR_ENT*)(sec + existing.sfnSlotIdx * 32);
            de->fstClusHI = (WORD)(firstClus >> 16);
            de->fstClusLO = (WORD)(firstClus & 0xFFFF);
            de->fileSize = (DWORD)job->len;
            DWORD now = VFS_ToDosTime(VFS_Now());
            de->wrtDate = de->lstAccDate = (WORD)(now >> 16);
            de->wrtTime = (WORD)now;
            ok = fat_dev_write(vol, existing.sfnSectorLBA, 1, sec);
        }
        FreeMemory(sec);
        if (!ok) return FALSE;
        if (existing.firstCluster >= 2)
            fat_free_chain(vol, existing.firstCluster);
    }
    else if (!fat_add_entry(vol, parentClus, leaf, FAT_ATTR_ARCHIVE, firstClus, (DWORD)job->len))
        return FALSE;

    if (job->map) FreeMemory(job->map);
    job->map = NULL;
    job->count = 0;
    return TRUE;
}

BOOL FATVFS_WriteFile(FAT_VOLUME* vol, const char* relPath, const void* buf, QWORD len)
{
    VFS_WRITE_JOB job;
    if (!FATVFS_WriteBegin(vol, len, &job))
        return FALSE;
    if ((len == 0 || FATVFS_WriteChunk(vol, &job, 0, buf, (DWORD)len)) &&
        FATVFS_WriteCommit(vol, relPath, &job))
        return TRUE;
    FATVFS_WriteAbort(vol, &job);
    return FALSE;
}

BOOL FATVFS_CreateDir(FAT_VOLUME* vol, const char* relPath)
{
    FAT_ITEM exist;
    if (fat_resolve_path(vol, relPath, &exist))
        return exist.isDir;

    DWORD parentClus = 0;
    char leaf[VFS_MAX_NAME];
    if (!fat_split_parent(vol, relPath, &parentClus, leaf))
        return FALSE;

    // Allocate 1 cluster for the new directory and initialize '.' and '..'
    DWORD newCl = fat_alloc_cluster(vol);
    if (newCl < 2)
        return FALSE;

    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clBuf)
    {
        fat_free_chain(vol, newCl);
        return FALSE;
    }
    MemSet(clBuf, 0, vol->clusterSize);

    DWORD dotDotCl = (vol->isFAT32 && parentClus == vol->rootCluster) ? 0 : parentClus;
    int i;
    for (i = 0; i < 2; i++)
    {
        FAT_DIR_ENT* de = (FAT_DIR_ENT*)(clBuf + i * 32);
        DWORD cl = i ? dotDotCl : newCl;
        MemSet(de->name, ' ', 11);
        de->name[0] = '.';
        if (i) de->name[1] = '.';
        de->attr = FAT_ATTR_DIRECTORY;
        de->fstClusHI = (WORD)(cl >> 16);
        de->fstClusLO = (WORD)(cl & 0xFFFF);
        DWORD now = VFS_ToDosTime(VFS_Now());
        de->crtDate = de->wrtDate = de->lstAccDate = (WORD)(now >> 16);
        de->crtTime = de->wrtTime = (WORD)now;
    }

    BOOL ok = fat_dev_write(vol, fat_cluster_lba(vol, newCl), vol->sectorsPerCluster, clBuf);
    FreeMemory(clBuf);
    if (ok) ok = fat_add_entry(vol, parentClus, leaf, FAT_ATTR_DIRECTORY, newCl, 0);
    if (!ok) fat_free_chain(vol, newCl);
    return ok;
}

// Only an empty directory can be deleted. Otherwise its files would stay behind as lost clusters.
BOOL FATVFS_DeleteDir(FAT_VOLUME* vol, const char* relPath)
{
    DWORD parentClus = 0;
    char leaf[VFS_MAX_NAME];
    if (!fat_split_parent(vol, relPath, &parentClus, leaf))
        return FALSE;

    FAT_ITEM item;
    if (fat_scan_dir(vol, parentClus, leaf, &item, NULL, 0) != 1 || !item.isDir)
        return FALSE;

    if (item.firstCluster >= 2)
    {
        VFS_DIRENTRY one;
        vol->scanError = FALSE;
        if (fat_scan_dir(vol, item.firstCluster, NULL, NULL, &one, 1) != 0 || vol->scanError)
            return FALSE;
    }

    if (!fat_remove_entry(vol, &item))
        return FALSE;
    if (item.firstCluster >= 2)
        fat_free_chain(vol, item.firstCluster);
    return TRUE;
}

BOOL FATVFS_Stat(FAT_VOLUME* vol, const char* relPath, VFS_DIRENTRY* out)
{
    FAT_ITEM item;
    if (!fat_resolve_path(vol, relPath, &item))
        return FALSE;
    MemSet(out, 0, sizeof(*out));
    MemCpy(out->name, item.name, sizeof(out->name));
    out->isDir = item.isDir;
    out->size = item.isDir ? 0 : item.fileSize;
    out->mtime = VFS_FromDosTime(item.writeTime);
    return TRUE;
}

int FATVFS_GetFileSectorMap(FAT_VOLUME* vol, const char* relPath, QWORD* outLBAs, int maxSectors)
{
    if (!vol || !relPath || !outLBAs || maxSectors <= 0)
        return 0;

    FAT_ITEM item;
    if (!fat_resolve_path(vol, relPath, &item) || item.isDir || item.firstCluster < 2)
        return 0;

    int count = 0;
    DWORD cur = item.firstCluster;
    int guard = 0;
    while (cur >= 2 && cur < vol->totalClusters + 2 && !fat_is_eoc(vol, cur) &&
           count < maxSectors && guard < 4096)
    {
        QWORD base = fat_cluster_lba(vol, cur);
        DWORD s;
        for (s = 0; s < vol->sectorsPerCluster && count < maxSectors; s++)
            outLBAs[count++] = base + s;
        cur = fat_get_entry(vol, cur);
        guard++;
    }
    return count;
}

// Give a file or directory another name or another parent. The new entry comes first: a failure in between leaves
// two names for the same data, never none.
BOOL FATVFS_Rename(FAT_VOLUME* vol, const char* oldPath, const char* newPath)
{
    DWORD oldParent = 0, newParent = 0;
    char oldLeaf[VFS_MAX_NAME], newLeaf[VFS_MAX_NAME];
    FAT_ITEM item, other;
    if (!fat_split_parent(vol, oldPath, &oldParent, oldLeaf) || !fat_split_parent(vol, newPath, &newParent, newLeaf) ||
        fat_scan_dir(vol, oldParent, oldLeaf, &item, NULL, 0) != 1)
        return FALSE;
    BOOL sameName = FALSE;          // only capital and small letters change
    if (fat_scan_dir(vol, newParent, newLeaf, &other, NULL, 0) == 1)
    {
        if (other.sfnSectorLBA != item.sfnSectorLBA || other.sfnSlotIdx != item.sfnSlotIdx) return FALSE;
        sameName = TRUE;
    }

    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return FALSE;
    BOOL ok = BlockDev_Read(vol->dev, item.sfnSectorLBA, 1, sec);
    FAT_DIR_ENT old = *(FAT_DIR_ENT*)(sec + item.sfnSlotIdx * 32);
    if (ok && sameName) ok = fat_remove_entry(vol, &item);
    if (ok && !fat_add_entry(vol, newParent, newLeaf, old.attr, item.firstCluster, item.fileSize))
    {
        if (sameName) fat_add_entry(vol, oldParent, oldLeaf, old.attr, item.firstCluster, item.fileSize);
        ok = FALSE;
    }
    // Dates of the old entry
    if (ok && fat_scan_dir(vol, newParent, newLeaf, &other, NULL, 0) == 1 && BlockDev_Read(vol->dev, other.sfnSectorLBA, 1, sec))
    {
        FAT_DIR_ENT* de = (FAT_DIR_ENT*)(sec + other.sfnSlotIdx * 32);
        de->crtDate = old.crtDate; de->crtTime = old.crtTime; de->wrtDate = old.wrtDate; de->wrtTime = old.wrtTime;
        fat_dev_write(vol, other.sfnSectorLBA, 1, sec);
    }
    if (ok && !sameName) ok = fat_remove_entry(vol, &item);
    // ".." of a directory leads to the new parent
    if (ok && item.isDir && oldParent != newParent && item.firstCluster >= 2)
    {
        QWORD lba = fat_cluster_lba(vol, item.firstCluster);
        FAT_DIR_ENT* de = (FAT_DIR_ENT*)(sec + 32);
        if (BlockDev_Read(vol->dev, lba, 1, sec) && de->name[0] == '.' && de->name[1] == '.')
        {
            DWORD cl = (vol->isFAT32 && newParent == vol->rootCluster) ? 0 : newParent;
            de->fstClusHI = (WORD)(cl >> 16);
            de->fstClusLO = (WORD)(cl & 0xFFFF);
            fat_dev_write(vol, lba, 1, sec);
        }
    }
    FreeMemory(sec);
    return ok;
}
