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

    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return 0x0FFFFFFFU;

    QWORD lba = vol->partStartLBA + vol->fatStartLBA + secOff;
    DWORD val = 0x0FFFFFFFU;
    if (BlockDev_Read(vol->dev, lba, 1, sec))
    {
        if (vol->isFAT32)
            val = (*(DWORD*)(sec + inSec)) & 0x0FFFFFFFU;
        else
            val = (DWORD)(*(WORD*)(sec + inSec));
    }
    FreeMemory(sec);
    return val;
}

static BOOL fat_set_entry(const FAT_VOLUME* vol, DWORD cluster, DWORD val)
{
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return FALSE;

    DWORD byteOff = vol->isFAT32 ? (cluster * 4) : (cluster * 2);
    DWORD secOff = byteOff / vol->bytesPerSector;
    DWORD inSec = byteOff % vol->bytesPerSector;

    BOOL ok = TRUE;
    DWORD f;
    for (f = 0; f < vol->numFATs; f++)
    {
        QWORD lba = vol->partStartLBA + vol->fatStartLBA + f * vol->fatSizeSectors + secOff;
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
        if (!BlockDev_Write(vol->dev, lba, 1, sec))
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

static BOOL fat_flush_window(const FAT_VOLUME* vol, DWORD winSec, DWORD winCount, const BYTE* winBuf)
{
    DWORD f;
    for (f = 0; f < vol->numFATs; f++)
    {
        QWORD lba = vol->partStartLBA + vol->fatStartLBA + (QWORD)f * vol->fatSizeSectors + winSec;
        if (!BlockDev_Write(vol->dev, lba, winCount, winBuf))
            return FALSE;
    }
    return TRUE;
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
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return;

    DWORD entriesPerSec = vol->isFAT32 ? (vol->bytesPerSector / 4) : (vol->bytesPerSector / 2);
    DWORD cachedSec = 0xFFFFFFFFU;
    BOOL dirty = FALSE;
    DWORD cur = firstCluster;
    int guard = 0;

    while (cur >= 2 && cur < vol->totalClusters + 2 && !fat_is_eoc(vol, cur) && guard < 262144)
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
    MemSet(lfnWBuf, 0, sizeof(lfnWBuf));

    BOOL fixedRoot = (!vol->isFAT32 && dirCluster == 0);
    DWORD curCluster = dirCluster;
    DWORD secInClus = 0;
    DWORD rootSecIdx = 0;
    int guard = 0;

    while (guard < 4096)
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

        if (!BlockDev_Read(vol->dev, lba, 1, sec))
        {
            DebugLog_Write("FAT", "DIR_READ_FAIL dirCl=%u curCl=%u lba=%lu guard=%d",
                           dirCluster, curCluster, lba, guard);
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
                lfnCount++;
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
                fat_sfn_to_str(ent->name, nm);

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
                        foundItem->sfnSectorLBA = lba;
                        foundItem->sfnSlotIdx = s;
                        foundItem->lfnCount = curLfnCount;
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
                count++;
                if (count >= maxEntries)
                {
                    FreeMemory(sec);
                    return count;
                }
            }
        }
    }

    if (guard >= 4096)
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
    return (remaining == 0);
}

BOOL FATVFS_ReadFile(FAT_VOLUME* vol, const char* relPath, void* buf, QWORD maxLen, QWORD* outRead)
{
    return FATVFS_ReadFileAt(vol, relPath, 0, buf, maxLen, outRead);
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

    if (item.firstCluster >= 2)
        fat_free_chain(vol, item.firstCluster);

    // Mark SFN (and preceding LFN slots in same sector if any) as 0xE5
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return FALSE;
    BOOL ok = FALSE;
    if (BlockDev_Read(vol->dev, item.sfnSectorLBA, 1, sec))
    {
        sec[item.sfnSlotIdx * 32] = 0xE5;
        int k;
        for (k = 1; k <= item.lfnCount && (int)item.sfnSlotIdx - k >= 0; k++)
        {
            if (sec[(item.sfnSlotIdx - k) * 32 + 11] == FAT_ATTR_LFN)
                sec[(item.sfnSlotIdx - k) * 32] = 0xE5;
        }
        ok = BlockDev_Write(vol->dev, item.sfnSectorLBA, 1, sec);
    }
    FreeMemory(sec);
    return ok;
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
    return changed ? BlockDev_Write(vol->dev, lba, 1, sec) : TRUE;
}

BOOL FATVFS_WriteFile(FAT_VOLUME* vol, const char* relPath, const void* buf, QWORD len)
{
    DWORD parentClus = 0;
    char leaf[VFS_MAX_NAME];
    if (!fat_split_parent(vol, relPath, &parentClus, leaf))
        return FALSE;

    // Delete existing file if present
    FAT_ITEM existing;
    if (fat_scan_dir(vol, parentClus, leaf, &existing, NULL, 0) == 1)
    {
        if (existing.isDir)
            return FALSE;
        FATVFS_DeleteFile(vol, relPath);
    }

    // 1. Batch-allocate entire cluster chain in one FAT pass and write contiguous runs up to 32KB
    DWORD firstClus = 0;
    if (len > 0)
    {
        DWORD numClusters = (DWORD)((len + vol->clusterSize - 1) / vol->clusterSize);
        DWORD* clList = (DWORD*)AllocateMemory((size_t)numClusters * sizeof(DWORD));
        if (!clList) return FALSE;

        if (!fat_alloc_chain(vol, numClusters, clList))
        {
            FreeMemory(clList);
            return FALSE;
        }
        firstClus = clList[0];

        DWORD maxRunClusters = 32768U / vol->clusterSize;
        if (maxRunClusters < 1) maxRunClusters = 1;
        BYTE* runBuf = (BYTE*)AllocateMemory((size_t)maxRunClusters * vol->clusterSize);
        if (!runBuf)
        {
            fat_free_chain(vol, firstClus);
            FreeMemory(clList);
            return FALSE;
        }

        const BYTE* in = (const BYTE*)buf;
        QWORD remaining = len;
        DWORD idx = 0;

        while (idx < numClusters)
        {
            DWORD runStart = clList[idx];
            DWORD runLen = 1;
            while (idx + runLen < numClusters && runLen < maxRunClusters &&
                   clList[idx + runLen] == runStart + runLen)
            {
                runLen++;
            }

            DWORD runBytes = runLen * vol->clusterSize;
            DWORD copyBytes = (remaining < (QWORD)runBytes) ? (DWORD)remaining : runBytes;
            if (copyBytes < runBytes)
                MemSet(runBuf + copyBytes, 0, runBytes - copyBytes);
            MemCpy(runBuf, in, copyBytes);

            if (!BlockDev_Write(vol->dev, fat_cluster_lba(vol, runStart), runLen * vol->sectorsPerCluster, runBuf))
            {
                fat_free_chain(vol, firstClus);
                FreeMemory(runBuf);
                FreeMemory(clList);
                return FALSE;
            }

            in += copyBytes;
            remaining -= copyBytes;
            idx += runLen;
        }

        FreeMemory(runBuf);
        FreeMemory(clList);
    }

    // 2. Build directory entries (UTF-16LE LFN entries + 1 SFN entry)
    char sfn[11];
    BOOL needsLFN = FALSE;
    fat_make_sfn(leaf, sfn, &needsLFN);

    WORD wLeaf[160];
    int nameLen = fat_utf8_to_utf16(leaf, wLeaf, 156);
    int lfnCount = needsLFN ? ((nameLen + 12) / 13) : 0;
    if (lfnCount > 12) lfnCount = 12;
    int totalSlots = lfnCount + 1;

    BYTE entBuf[32 * 14];
    MemSet(entBuf, 0, (size_t)totalSlots * 32);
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
    de->attr = FAT_ATTR_ARCHIVE;
    de->fstClusHI = (WORD)(firstClus >> 16);
    de->fstClusLO = (WORD)(firstClus & 0xFFFF);
    de->fileSize = (DWORD)len;
    de->crtDate = de->wrtDate = de->lstAccDate = ((2026U - 1980U) << 9) | (1U << 5) | 1U;
    de->crtTime = de->wrtTime = (12U << 11);

    // 3. Find totalSlots consecutive free slots in a single sector of parent directory
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return FALSE;
    DWORD slotsPerSec = vol->bytesPerSector / 32;

    BOOL fixedRoot = (!vol->isFAT32 && parentClus == 0);
    DWORD curCluster = parentClus;
    DWORD lastCluster = curCluster;
    DWORD secInClus = 0;
    DWORD rootSecIdx = 0;
    int guard = 0;

    while (guard < 2048)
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
            if (curCluster < 2 || fat_is_eoc(vol, curCluster))
                break;
            lastCluster = curCluster;
            lba = fat_cluster_lba(vol, curCluster) + secInClus;
            secInClus++;
            if (secInClus >= vol->sectorsPerCluster)
            {
                secInClus = 0;
                curCluster = fat_get_entry(vol, curCluster);
            }
        }
        guard++;

        if (!BlockDev_Read(vol->dev, lba, 1, sec))
            break;

        int runStart = -1, runLen = 0;
        DWORD s;
        for (s = 0; s < slotsPerSec; s++)
        {
            BYTE fb = sec[s * 32];
            if (fb == 0x00 || fb == 0xE5)
            {
                if (runStart < 0) runStart = (int)s;
                runLen++;
                if (runLen >= totalSlots)
                {
                    MemCpy(sec + runStart * 32, entBuf, (size_t)totalSlots * 32);
                    BOOL ok = BlockDev_Write(vol->dev, lba, 1, sec);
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
            break;
    }

    // Grow directory cluster chain if FAT32 / subdirectory
    if (!fixedRoot && lastCluster >= 2)
    {
        DWORD newCl = fat_alloc_cluster(vol);
        if (newCl >= 2)
        {
            fat_set_entry(vol, lastCluster, newCl);
            BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
            if (clBuf)
            {
                MemSet(clBuf, 0, vol->clusterSize);
                MemCpy(clBuf, entBuf, (size_t)totalSlots * 32);
                BOOL ok = BlockDev_Write(vol->dev, fat_cluster_lba(vol, newCl), vol->sectorsPerCluster, clBuf);
                FreeMemory(clBuf);
                FreeMemory(sec);
                return ok;
            }
        }
    }

    FreeMemory(sec);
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

    // 1. Allocate 1 cluster for new directory and initialize '.' and '..'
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

    WORD dosDate = ((2026U - 1980U) << 9) | (1U << 5) | 1U;
    WORD dosTime = (12U << 11);

    FAT_DIR_ENT* dot = (FAT_DIR_ENT*)(clBuf + 0);
    MemSet(dot->name, ' ', 11);
    dot->name[0] = '.';
    dot->attr = FAT_ATTR_DIRECTORY;
    dot->fstClusHI = (WORD)(newCl >> 16);
    dot->fstClusLO = (WORD)(newCl & 0xFFFF);
    dot->crtDate = dot->wrtDate = dot->lstAccDate = dosDate;
    dot->crtTime = dot->wrtTime = dosTime;

    DWORD dotDotCl = (vol->isFAT32 && parentClus == vol->rootCluster) ? 0 : parentClus;
    FAT_DIR_ENT* dotdot = (FAT_DIR_ENT*)(clBuf + 32);
    MemSet(dotdot->name, ' ', 11);
    dotdot->name[0] = '.';
    dotdot->name[1] = '.';
    dotdot->attr = FAT_ATTR_DIRECTORY;
    dotdot->fstClusHI = (WORD)(dotDotCl >> 16);
    dotdot->fstClusLO = (WORD)(dotDotCl & 0xFFFF);
    dotdot->crtDate = dotdot->wrtDate = dotdot->lstAccDate = dosDate;
    dotdot->crtTime = dotdot->wrtTime = dosTime;

    if (!BlockDev_Write(vol->dev, fat_cluster_lba(vol, newCl), vol->sectorsPerCluster, clBuf))
    {
        FreeMemory(clBuf);
        fat_free_chain(vol, newCl);
        return FALSE;
    }
    FreeMemory(clBuf);

    // 2. Build UTF-16LE LFN + SFN directory entry for parent
    char sfn[11];
    BOOL needsLFN = FALSE;
    fat_make_sfn(leaf, sfn, &needsLFN);

    WORD wLeaf[160];
    int nameLen = fat_utf8_to_utf16(leaf, wLeaf, 156);
    int lfnCount = needsLFN ? ((nameLen + 12) / 13) : 0;
    if (lfnCount > 12) lfnCount = 12;
    int totalSlots = lfnCount + 1;

    BYTE entBuf[32 * 14];
    MemSet(entBuf, 0, (size_t)totalSlots * 32);
    BYTE chk = fat_lfn_checksum(sfn);

    int i;
    for (i = 0; i < lfnCount; i++)
    {
        int seq = lfnCount - i;
        FAT_LFN_ENT* lfn = (FAT_LFN_ENT*)(entBuf + i * 32);
        lfn->ord = (BYTE)(seq | ((i == 0) ? 0x40 : 0));
        lfn->attr = FAT_ATTR_LFN;
        lfn->chksum = chk;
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
    de->attr = FAT_ATTR_DIRECTORY;
    de->fstClusHI = (WORD)(newCl >> 16);
    de->fstClusLO = (WORD)(newCl & 0xFFFF);
    de->fileSize = 0;
    de->crtDate = de->wrtDate = de->lstAccDate = dosDate;
    de->crtTime = de->wrtTime = dosTime;

    // 3. Insert into parent directory
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec)
    {
        fat_free_chain(vol, newCl);
        return FALSE;
    }
    DWORD slotsPerSec = vol->bytesPerSector / 32;
    BOOL fixedRoot = (!vol->isFAT32 && parentClus == 0);
    DWORD curCluster = parentClus;
    DWORD lastCluster = curCluster;
    DWORD secInClus = 0;
    DWORD rootSecIdx = 0;
    int guard = 0;

    while (guard < 2048)
    {
        QWORD lba;
        if (fixedRoot)
        {
            if (rootSecIdx >= vol->rootDirSectors) break;
            lba = vol->partStartLBA + vol->rootDirStartLBA + rootSecIdx++;
        }
        else
        {
            if (curCluster < 2 || fat_is_eoc(vol, curCluster)) break;
            lastCluster = curCluster;
            lba = fat_cluster_lba(vol, curCluster) + secInClus++;
            if (secInClus >= vol->sectorsPerCluster)
            {
                secInClus = 0;
                curCluster = fat_get_entry(vol, curCluster);
            }
        }
        guard++;

        if (!BlockDev_Read(vol->dev, lba, 1, sec)) break;

        int runStart = -1, runLen = 0;
        DWORD s;
        for (s = 0; s < slotsPerSec; s++)
        {
            BYTE fb = sec[s * 32];
            if (fb == 0x00 || fb == 0xE5)
            {
                if (runStart < 0) runStart = (int)s;
                runLen++;
                if (runLen >= totalSlots)
                {
                    MemCpy(sec + runStart * 32, entBuf, (size_t)totalSlots * 32);
                    BOOL ok = BlockDev_Write(vol->dev, lba, 1, sec);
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
            break;
    }

    if (!fixedRoot && lastCluster >= 2)
    {
        DWORD growCl = fat_alloc_cluster(vol);
        if (growCl >= 2)
        {
            fat_set_entry(vol, lastCluster, growCl);
            BYTE* gBuf = (BYTE*)AllocateMemory(vol->clusterSize);
            if (gBuf)
            {
                MemSet(gBuf, 0, vol->clusterSize);
                MemCpy(gBuf, entBuf, (size_t)totalSlots * 32);
                BOOL ok = BlockDev_Write(vol->dev, fat_cluster_lba(vol, growCl), vol->sectorsPerCluster, gBuf);
                FreeMemory(gBuf);
                FreeMemory(sec);
                return ok;
            }
        }
    }

    FreeMemory(sec);
    fat_free_chain(vol, newCl);
    return FALSE;
}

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
        fat_free_chain(vol, item.firstCluster);

    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return FALSE;
    BOOL ok = FALSE;
    if (BlockDev_Read(vol->dev, item.sfnSectorLBA, 1, sec))
    {
        sec[item.sfnSlotIdx * 32] = 0xE5;
        int k;
        for (k = 1; k <= item.lfnCount && (int)item.sfnSlotIdx - k >= 0; k++)
        {
            if (sec[(item.sfnSlotIdx - k) * 32 + 11] == FAT_ATTR_LFN)
                sec[(item.sfnSlotIdx - k) * 32] = 0xE5;
        }
        ok = BlockDev_Write(vol->dev, item.sfnSectorLBA, 1, sec);
    }
    FreeMemory(sec);
    return ok;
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
