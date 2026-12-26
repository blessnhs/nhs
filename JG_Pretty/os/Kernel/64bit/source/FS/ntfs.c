#include "ntfs.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../DebugLog.h"

// =============================================================================
// On-disk NTFS structures (packed, little-endian)
// =============================================================================
#pragma pack(push, 1)
typedef struct
{
    BYTE  jump[3];
    char  oem[8];                // "NTFS    "
    WORD  bytesPerSector;        // +0x0B
    BYTE  sectorsPerCluster;     // +0x0D
    WORD  reservedSectors;
    BYTE  zero1[3];
    WORD  unused1;
    BYTE  mediaDescriptor;
    WORD  zero2;
    WORD  sectorsPerTrack;
    WORD  numHeads;
    DWORD hiddenSectors;
    DWORD unused2;
    DWORD unused3;
    QWORD totalSectors;          // +0x28
    QWORD mftCluster;            // +0x30
    QWORD mftMirrCluster;        // +0x38
    signed char clustersPerMftRecord;   // +0x40
    BYTE  unused4[3];
    signed char clustersPerIndexBlock;  // +0x44
    BYTE  unused5[3];
    QWORD volumeSerial;
    DWORD checksum;
} NTFS_BOOT_SECTOR;

typedef struct
{
    char  magic[4];              // "FILE"
    WORD  usaOffset;
    WORD  usaCount;
    QWORD lsn;
    WORD  sequenceNumber;
    WORD  hardLinkCount;
    WORD  firstAttrOffset;
    WORD  flags;                 // 0x01=InUse, 0x02=Directory
    DWORD usedSize;
    DWORD allocSize;
    QWORD baseRecord;
    WORD  nextAttrId;
    WORD  align;
    DWORD mftRecordNumber;
} NTFS_MFT_HEADER;

typedef struct
{
    DWORD type;
    DWORD length;
    BYTE  nonResident;
    BYTE  nameLength;
    WORD  nameOffset;
    WORD  flags;
    WORD  attrId;
    union
    {
        struct
        {
            DWORD valueLength;
            WORD  valueOffset;
            BYTE  indexedFlag;
            BYTE  padding;
        } res;
        struct
        {
            QWORD startVCN;
            QWORD lastVCN;
            WORD  runOffset;
            WORD  compUnit;
            DWORD padding;
            QWORD allocSize;
            QWORD realSize;
            QWORD initSize;
        } nonRes;
    };
} NTFS_ATTR_HEADER;

typedef struct
{
    QWORD createTime;
    QWORD modifyTime;
    QWORD mftChangeTime;
    QWORD accessTime;
    DWORD fileAttrs;
    DWORD maxVersions;
    DWORD versionNum;
    DWORD classId;
    DWORD ownerId;
    DWORD securityId;
    QWORD quotaCharged;
    QWORD usn;
} NTFS_STD_INFO;

typedef struct
{
    QWORD parentRef;             // low 48 bits = MFT #, high 16 bits = seq #
    QWORD createTime;
    QWORD modifyTime;
    QWORD mftChangeTime;
    QWORD accessTime;
    QWORD allocSize;
    QWORD realSize;
    DWORD flags;                 // 0x10000000 = directory
    DWORD reparse;
    BYTE  nameLength;            // in UTF-16 code units
    BYTE  nameNamespace;         // 0=POSIX, 1=Win32, 2=DOS, 3=Win32&DOS
    WORD  name[1];
} NTFS_FILENAME_ATTR;

typedef struct
{
    DWORD attrType;              // 0x30 for $I30
    DWORD collationRule;         // 1 = filename
    DWORD indexBlockSize;
    BYTE  clustersPerIndexBlock;
    BYTE  pad[3];
    // Index Node Header immediately follows
    DWORD entriesOffset;         // relative to start of Node Header (+16)
    DWORD totalSize;             // relative to start of Node Header (+16)
    DWORD allocSize;             // relative to start of Node Header (+16)
    BYTE  flags;                 // 0x01 = has $INDEX_ALLOCATION
    BYTE  pad2[3];
} NTFS_INDEX_ROOT;

typedef struct
{
    char  magic[4];              // "INDX"
    WORD  usaOffset;
    WORD  usaCount;
    QWORD lsn;
    QWORD vcn;
    // Index Node Header immediately follows (+24)
    DWORD entriesOffset;         // relative to +24
    DWORD totalSize;             // relative to +24
    DWORD allocSize;             // relative to +24
    BYTE  flags;
    BYTE  pad[3];
} NTFS_INDX_HEADER;

typedef struct
{
    QWORD mftRef;                // low 48 bits = MFT #, high 16 bits = seq #
    WORD  entryLength;
    WORD  keyLength;
    DWORD flags;                 // 0x01=subnode, 0x02=last entry
    // followed by NTFS_FILENAME_ATTR (keyLength bytes), then optional 8-byte subnode VCN
} NTFS_INDEX_ENTRY;
#pragma pack(pop)

#define NTFS_ATTR_STD_INFO      0x10
#define NTFS_ATTR_LIST          0x20
#define NTFS_ATTR_FILENAME      0x30
#define NTFS_ATTR_VOLUME_NAME   0x60
#define NTFS_ATTR_DATA          0x80
#define NTFS_ATTR_INDEX_ROOT    0x90
#define NTFS_ATTR_INDEX_ALLOC   0xA0
#define NTFS_ATTR_BITMAP        0xB0
#define NTFS_ATTR_REPARSE       0xC0
#define NTFS_ATTR_END           0xFFFFFFFF

#define NTFS_MFT_MFT            0
#define NTFS_MFT_VOLUME         3
#define NTFS_MFT_ROOT           5
#define NTFS_MFT_BITMAP         6
#define NTFS_MFT_UPCASE         10
#define NTFS_MFT_FIRST_USER     24


// =============================================================================
// String helpers (UTF-16LE <-> ASCII, case-insensitive comparison)
// =============================================================================
static char ntfs_toupper(char c)
{
    if (c >= 'a' && c <= 'z') return (char)(c - 'a' + 'A');
    return c;
}

// $UpCase of the first volume: the names in a directory are sorted with it. All volumes have the same table.
static WORD* g_ntfsUpcase = NULL;

static WORD ntfs_upcase_w(WORD w)
{
    if (w < 0x80) return (w >= 'a' && w <= 'z') ? (WORD)(w - 'a' + 'A') : w;
    return g_ntfsUpcase ? g_ntfsUpcase[w] : w;
}

// Can the name also be its own 8.3 name?
static BOOL ntfs_is_dos_name(const char* name)
{
    int base = 0, ext = -1;
    for (; *name; name++)
    {
        char c = *name;
        if (c == '.')
        {
            if (ext >= 0 || base == 0) return FALSE;
            ext = 0;
        }
        else if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return FALSE;
        else if (ext >= 0) ext++;
        else base++;
    }
    return base > 0 && base <= 8 && ext != 0 && ext <= 3;
}

static void ntfs_utf16_to_ascii(const WORD* src, int len, char* dst, int dstMax)
{
    int i, out = 0;
    for (i = 0; i < len && out < dstMax - 1; i++)
    {
        WORD ch = src[i];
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

static int ntfs_ascii_to_utf16(const char* src, WORD* dst, int maxChars)
{
    int i = 0, out = 0;
    while (src[i] && out < maxChars)
    {
        BYTE c = (BYTE)src[i];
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
            dst[out++] = (WORD)'?';
            i++;
        }
    }
    return out;
}

static int ntfs_stricmp(const char* a, const char* b)
{
    while (*a && *b)
    {
        char ca = ntfs_toupper(*a++);
        char cb = ntfs_toupper(*b++);
        if (ca != cb) return (int)(BYTE)ca - (int)(BYTE)cb;
    }
    return (int)(BYTE)ntfs_toupper(*a) - (int)(BYTE)ntfs_toupper(*b);
}

static int ntfs_cmp_utf16_ci(const WORD* a, int lenA, const WORD* b, int lenB)
{
    int minLen = (lenA < lenB) ? lenA : lenB;
    int i;
    for (i = 0; i < minLen; i++)
    {
        WORD wa = ntfs_upcase_w(a[i]);
        WORD wb = ntfs_upcase_w(b[i]);
        if (wa != wb)
            return (wa < wb) ? -1 : 1;
    }
    if (lenA != lenB)
        return (lenA < lenB) ? -1 : 1;
    return 0;
}

// =============================================================================
// USA (Update Sequence Array) Fixup
// =============================================================================
static BOOL ntfs_apply_fixup_read(BYTE* buf, DWORD bufSize, WORD usaOffset, WORD usaCount)
{
    if (usaCount < 2 || (DWORD)usaOffset + (DWORD)usaCount * 2 > bufSize)
        return FALSE;
    WORD* usa = (WORD*)(buf + usaOffset);
    WORD usn = usa[0];
    DWORD sectors = usaCount - 1;
    DWORD s;
    for (s = 0; s < sectors; s++)
    {
        DWORD endOff = (s + 1) * 512 - 2;
        if (endOff + 2 > bufSize)
            break;
        WORD* secEnd = (WORD*)(buf + endOff);
        if (*secEnd != usn)
            return FALSE;
        *secEnd = usa[1 + s];
    }
    return TRUE;
}

static void ntfs_apply_fixup_write(BYTE* buf, DWORD bufSize, WORD usaOffset, WORD usaCount)
{
    if (usaCount < 2 || (DWORD)usaOffset + (DWORD)usaCount * 2 > bufSize)
        return;
    WORD* usa = (WORD*)(buf + usaOffset);
    WORD usn = usa[0] + 1;
    if (usn == 0 || usn == 0xFFFF)
        usn = 1;
    usa[0] = usn;
    DWORD sectors = usaCount - 1;
    DWORD s;
    for (s = 0; s < sectors; s++)
    {
        DWORD endOff = (s + 1) * 512 - 2;
        if (endOff + 2 > bufSize)
            break;
        WORD* secEnd = (WORD*)(buf + endOff);
        usa[1 + s] = *secEnd;
        *secEnd = usn;
    }
}

// =============================================================================
// Data Runs decoding / encoding & cluster I/O
// =============================================================================
static int ntfs_decode_runs(const BYTE* runData, DWORD maxBytes, NTFS_RUN* runs, int maxRuns)
{
    DWORD pos = 0;
    int count = 0;
    long long curLCN = 0;

    while (pos < maxBytes && count < maxRuns)
    {
        BYTE hdr = runData[pos++];
        if (hdr == 0)
            break;
        BYTE lenSize = hdr & 0x0F;
        BYTE offSize = (hdr >> 4) & 0x0F;
        if (lenSize == 0 || lenSize > 8 || offSize > 8 || pos + lenSize + offSize > maxBytes)
            break;

        QWORD runLen = 0;
        int i;
        for (i = 0; i < lenSize; i++)
            runLen |= ((QWORD)runData[pos++]) << (i * 8);

        long long delta = 0;
        if (offSize > 0)
        {
            for (i = 0; i < offSize; i++)
                delta |= ((long long)runData[pos++]) << (i * 8);
            // Sign-extend
            if (offSize < 8 && (delta & (1LL << (offSize * 8 - 1))))
                delta |= (~0ULL << (offSize * 8));
        }

        if (offSize > 0)
        {
            curLCN += delta;
            if (curLCN < 0)
                break;
        }
        runs[count].lcn = (offSize == 0) ? 0 : (QWORD)curLCN;
        runs[count].length = runLen;
        count++;
    }
    return count;
}

static DWORD ntfs_encode_runs(const NTFS_RUN* runs, int runCount, BYTE* outBuf, DWORD maxOut)
{
    DWORD pos = 0;
    long long prevLCN = 0;
    int r;
    for (r = 0; r < runCount; r++)
    {
        QWORD len = runs[r].length;
        long long delta = (long long)runs[r].lcn - prevLCN;
        prevLCN = (long long)runs[r].lcn;

        // Minimal unsigned byte count for len (with MSB bit 7 = 0 so always positive)
        BYTE lenSize = 1;
        QWORD tmp = len;
        while ((tmp > 0x7FULL) && lenSize < 8)
        {
            tmp >>= 8;
            lenSize++;
        }

        // Minimal signed byte count for delta
        BYTE offSize = 1;
        while (offSize < 8)
        {
            long long minV = -(1LL << (offSize * 8 - 1));
            long long maxV = (1LL << (offSize * 8 - 1)) - 1;
            if (delta >= minV && delta <= maxV)
                break;
            offSize++;
        }

        if (pos + 1 + lenSize + offSize + 1 > maxOut)
            return 0;

        outBuf[pos++] = (BYTE)((offSize << 4) | lenSize);
        int i;
        for (i = 0; i < lenSize; i++)
            outBuf[pos++] = (BYTE)((len >> (i * 8)) & 0xFF);
        for (i = 0; i < offSize; i++)
            outBuf[pos++] = (BYTE)(((QWORD)delta >> (i * 8)) & 0xFF);
    }
    if (pos < maxOut)
        outBuf[pos++] = 0x00;
    return pos;
}

static BOOL ntfs_read_clusters(NTFS_VOLUME* vol, QWORD lcn, DWORD count, void* buf)
{
    if (!vol || !vol->dev || count == 0 || vol->sectorsPerCluster == 0)
        return FALSE;
    if (lcn >= vol->totalClusters || (QWORD)count > vol->totalClusters - lcn)
    {
        DebugLog_Write("NTFS", "READ_CL_OOB lcn=%lu cnt=%u total=%lu", lcn, count, vol->totalClusters);
        return FALSE;
    }
    QWORD lba = vol->partStartLBA + lcn * vol->sectorsPerCluster;
    return BlockDev_Read(vol->dev, lba, count * vol->sectorsPerCluster, buf);
}

static BOOL ntfs_write_clusters(NTFS_VOLUME* vol, QWORD lcn, DWORD count, const void* buf)
{
    if (!vol || !vol->dev || count == 0 || vol->sectorsPerCluster == 0)
        return FALSE;
    if (lcn >= vol->totalClusters || (QWORD)count > vol->totalClusters - lcn)
    {
        DebugLog_Write("NTFS", "WRITE_CL_OOB lcn=%lu cnt=%u total=%lu", lcn, count, vol->totalClusters);
        return FALSE;
    }
    QWORD lba = vol->partStartLBA + lcn * vol->sectorsPerCluster;
    return BlockDev_Write(vol->dev, lba, count * vol->sectorsPerCluster, buf);
}

static BOOL ntfs_read_runs(NTFS_VOLUME* vol, const NTFS_RUN* runs, int runCount,
                           QWORD byteOffset, QWORD byteLen, void* dst)
{
    BYTE* out = (BYTE*)dst;
    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clBuf)
        return FALSE;

    QWORD curVcnByte = 0;
    QWORD remaining = byteLen;
    QWORD targetOff = byteOffset;
    int r;

    for (r = 0; r < runCount && remaining > 0; r++)
    {
        QWORD runBytes = runs[r].length * vol->clusterSize;
        if (targetOff >= curVcnByte + runBytes)
        {
            curVcnByte += runBytes;
            continue;
        }

        QWORD offInRun = targetOff - curVcnByte;
        QWORD clIdx = offInRun / vol->clusterSize;
        DWORD offInCl = (DWORD)(offInRun % vol->clusterSize);
        DWORD maxBatchCl = 65536U / vol->clusterSize;
        if (maxBatchCl < 1) maxBatchCl = 1;

        while (clIdx < runs[r].length && remaining > 0)
        {
            // Fast path: batch-read contiguous full clusters directly into dst (up to 64KB = 128 sectors)
            if (offInCl == 0 && remaining >= vol->clusterSize)
            {
                QWORD remRunCl = runs[r].length - clIdx;
                QWORD remFullCl = remaining / vol->clusterSize;
                DWORD batchCl = (DWORD)((remRunCl < remFullCl) ? remRunCl : remFullCl);
                if (batchCl > maxBatchCl) batchCl = maxBatchCl;
                QWORD batchBytes = (QWORD)batchCl * vol->clusterSize;

                if (runs[r].lcn == 0)
                {
                    MemSet(out, 0, (size_t)batchBytes);
                }
                else if (!ntfs_read_clusters(vol, runs[r].lcn + clIdx, batchCl, out))
                {
                    FreeMemory(clBuf);
                    return FALSE;
                }
                out += batchBytes;
                targetOff += batchBytes;
                remaining -= batchBytes;
                clIdx += batchCl;
                continue;
            }

            if (runs[r].lcn == 0)
            {
                MemSet(clBuf, 0, vol->clusterSize);
            }
            else if (!ntfs_read_clusters(vol, runs[r].lcn + clIdx, 1, clBuf))
            {
                FreeMemory(clBuf);
                return FALSE;
            }
            DWORD avail = vol->clusterSize - offInCl;
            DWORD toCopy = (remaining < avail) ? (DWORD)remaining : avail;
            MemCpy(out, clBuf + offInCl, toCopy);
            out += toCopy;
            targetOff += toCopy;
            remaining -= toCopy;
            clIdx++;
            offInCl = 0;
        }
        curVcnByte += runBytes;
    }

    FreeMemory(clBuf);
    return (remaining == 0);
}

static BOOL ntfs_write_runs(NTFS_VOLUME* vol, const NTFS_RUN* runs, int runCount,
                            QWORD byteOffset, QWORD byteLen, const void* src)
{
    const BYTE* in = (const BYTE*)src;
    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clBuf)
        return FALSE;

    QWORD curVcnByte = 0;
    QWORD remaining = byteLen;
    QWORD targetOff = byteOffset;
    int r;

    for (r = 0; r < runCount && remaining > 0; r++)
    {
        QWORD runBytes = runs[r].length * vol->clusterSize;
        if (targetOff >= curVcnByte + runBytes)
        {
            curVcnByte += runBytes;
            continue;
        }

        QWORD offInRun = targetOff - curVcnByte;
        QWORD clIdx = offInRun / vol->clusterSize;
        DWORD offInCl = (DWORD)(offInRun % vol->clusterSize);
        DWORD maxBatchCl = 65536U / vol->clusterSize;
        if (maxBatchCl < 1) maxBatchCl = 1;

        while (clIdx < runs[r].length && remaining > 0)
        {
            // Fast path: batch-write contiguous full clusters (up to 64KB = 128 sectors)
            if (offInCl == 0 && remaining >= vol->clusterSize)
            {
                QWORD remRunCl = runs[r].length - clIdx;
                QWORD remFullCl = remaining / vol->clusterSize;
                DWORD batchCl = (DWORD)((remRunCl < remFullCl) ? remRunCl : remFullCl);
                if (batchCl > maxBatchCl) batchCl = maxBatchCl;
                QWORD batchBytes = (QWORD)batchCl * vol->clusterSize;

                if (!ntfs_write_clusters(vol, runs[r].lcn + clIdx, batchCl, in))
                {
                    FreeMemory(clBuf);
                    return FALSE;
                }
                in += batchBytes;
                targetOff += batchBytes;
                remaining -= batchBytes;
                clIdx += batchCl;
                continue;
            }

            DWORD avail = vol->clusterSize - offInCl;
            DWORD toCopy = (remaining < avail) ? (DWORD)remaining : avail;
            if (offInCl != 0 || toCopy < vol->clusterSize)
            {
                if (!ntfs_read_clusters(vol, runs[r].lcn + clIdx, 1, clBuf))
                {
                    FreeMemory(clBuf);
                    return FALSE;
                }
            }
            MemCpy(clBuf + offInCl, in, toCopy);
            if (!ntfs_write_clusters(vol, runs[r].lcn + clIdx, 1, clBuf))
            {
                FreeMemory(clBuf);
                return FALSE;
            }
            in += toCopy;
            targetOff += toCopy;
            remaining -= toCopy;
            clIdx++;
            offInCl = 0;
        }
        curVcnByte += runBytes;
    }

    FreeMemory(clBuf);
    return (remaining == 0);
}

// =============================================================================
// MFT Record I/O & Attribute Lookup
// =============================================================================
static BOOL ntfs_read_mft_record(NTFS_VOLUME* vol, QWORD mftNum, BYTE* outBuf)
{
    QWORD byteOff = mftNum * vol->mftRecordSize;
    if (vol->mftRunCount > 0)
    {
        if (!ntfs_read_runs(vol, vol->mftRuns, vol->mftRunCount, byteOff, vol->mftRecordSize, outBuf))
        {
            DebugLog_Write("NTFS", "MFT_READ_FAIL mft=%lu runs=%d mftSz=%lu", mftNum, vol->mftRunCount, vol->mftSizeBytes);
            return FALSE;
        }
    }
    else
    {
        QWORD lba = vol->partStartLBA + vol->mftCluster * vol->sectorsPerCluster + (byteOff / vol->bytesPerSector);
        DWORD secs = vol->mftRecordSize / vol->bytesPerSector;
        if (!BlockDev_Read(vol->dev, lba, secs, outBuf))
        {
            DebugLog_Write("NTFS", "MFT_RAW_FAIL mft=%lu lba=%lu", mftNum, lba);
            return FALSE;
        }
    }

    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)outBuf;
    if (MemCmp(hdr->magic, "FILE", 4) != 0)
    {
        DebugLog_Write("NTFS", "MFT_BAD_MAGIC mft=%lu", mftNum);
        return FALSE;
    }
    if (!ntfs_apply_fixup_read(outBuf, vol->mftRecordSize, hdr->usaOffset, hdr->usaCount))
    {
        DebugLog_Write("NTFS", "MFT_FIXUP_FAIL mft=%lu usaOff=%u usaCnt=%u", mftNum, hdr->usaOffset, hdr->usaCount);
        return FALSE;
    }
    return TRUE;
}

static BOOL ntfs_write_mft_record(NTFS_VOLUME* vol, QWORD mftNum, const BYTE* inBuf)
{
    BYTE* tmp = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!tmp)
        return FALSE;
    MemCpy(tmp, inBuf, vol->mftRecordSize);

    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)tmp;
    ntfs_apply_fixup_write(tmp, vol->mftRecordSize, hdr->usaOffset, hdr->usaCount);

    QWORD byteOff = mftNum * vol->mftRecordSize;
    BOOL ok;
    if (vol->mftRunCount > 0)
        ok = ntfs_write_runs(vol, vol->mftRuns, vol->mftRunCount, byteOff, vol->mftRecordSize, tmp);
    else
    {
        QWORD lba = vol->partStartLBA + vol->mftCluster * vol->sectorsPerCluster + (byteOff / vol->bytesPerSector);
        ok = BlockDev_Write(vol->dev, lba, vol->mftRecordSize / vol->bytesPerSector, tmp);
    }

    // Mirror records 0..3 into $MFTMirr so ntfs-3g / Windows chkdsk stay 100% consistent
    if (ok && mftNum < 4 && vol->mftMirrCluster != 0)
    {
        QWORD mirrLba = vol->partStartLBA + vol->mftMirrCluster * vol->sectorsPerCluster +
                        (mftNum * vol->mftRecordSize) / vol->bytesPerSector;
        BlockDev_Write(vol->dev, mirrLba, vol->mftRecordSize / vol->bytesPerSector, tmp);
    }

    FreeMemory(tmp);
    return ok;
}

static NTFS_ATTR_HEADER* ntfs_find_attr(BYTE* rec, DWORD recSize, DWORD attrType, BOOL unnamedOnly)
{
    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)rec;
    DWORD off = hdr->firstAttrOffset;
    while (off + 8 <= recSize)
    {
        NTFS_ATTR_HEADER* attr = (NTFS_ATTR_HEADER*)(rec + off);
        if (attr->type == NTFS_ATTR_END || attr->length == 0)
            break;
        if (off + attr->length > recSize)
            break;
        if (attr->type == attrType)
        {
            if (!unnamedOnly || attr->nameLength == 0)
                return attr;
        }
        off += attr->length;
    }
    return NULL;
}

// =============================================================================
// Attribute streams. A file with many fragments, or a very large directory, keeps its attributes in
// more than one MFT record. $ATTRIBUTE_LIST in the base record tells where they are.
// =============================================================================
typedef struct
{
    BYTE*     data;        // resident value (a copy), or NULL
    NTFS_RUN* runs;        // non-resident: all runs in VCN order
    int       runCount;
    QWORD     allocSize;
    QWORD     realSize;
    QWORD     initSize;    // the rest reads as zeros
    WORD      flags;       // 0x00FF compressed, 0x4000 encrypted, 0x8000 sparse
} NTFS_STREAM;

static void ntfs_close_stream(NTFS_STREAM* st)
{
    if (st->data) FreeMemory(st->data);
    if (st->runs) FreeMemory(st->runs);
    MemSet(st, 0, sizeof(*st));
}

static NTFS_ATTR_HEADER* ntfs_find_attr_vcn(BYTE* rec, DWORD recSize, DWORD attrType, BYTE nameLength, QWORD startVCN)
{
    DWORD off = ((NTFS_MFT_HEADER*)rec)->firstAttrOffset;
    while (off + 24 <= recSize)
    {
        NTFS_ATTR_HEADER* attr = (NTFS_ATTR_HEADER*)(rec + off);
        if (attr->type == NTFS_ATTR_END || attr->length < 24 || off + attr->length > recSize)
            break;
        if (attr->type == attrType && attr->nameLength == nameLength &&
            (attr->nonResident ? attr->nonRes.startVCN : 0) == startVCN)
            return attr;
        off += attr->length;
    }
    return NULL;
}

static BOOL ntfs_stream_add(NTFS_STREAM* st, const NTFS_ATTR_HEADER* attr)
{
    if (!attr->nonResident)
    {
        if ((DWORD)attr->res.valueOffset + attr->res.valueLength > attr->length) return FALSE;
        st->data = (BYTE*)AllocateMemory((QWORD)attr->res.valueLength + 8);
        if (!st->data) return FALSE;
        MemCpy(st->data, (const BYTE*)attr + attr->res.valueOffset, attr->res.valueLength);
        st->realSize = st->initSize = st->allocSize = attr->res.valueLength;
        st->flags = attr->flags;
        return TRUE;
    }
    if (attr->nonRes.runOffset >= attr->length) return FALSE;
    if (attr->nonRes.startVCN == 0)
    {
        st->allocSize = attr->nonRes.allocSize;
        st->realSize = attr->nonRes.realSize;
        st->initSize = attr->nonRes.initSize;
        st->flags = attr->flags;
    }
    DWORD bytes = attr->length - attr->nonRes.runOffset;
    int cap = st->runCount + (int)(bytes / 2) + 1;
    NTFS_RUN* runs = (NTFS_RUN*)AllocateMemory((QWORD)cap * sizeof(NTFS_RUN));
    if (!runs) return FALSE;
    if (st->runs)
    {
        MemCpy(runs, st->runs, st->runCount * (int)sizeof(NTFS_RUN));
        FreeMemory(st->runs);
    }
    st->runs = runs;
    st->runCount += ntfs_decode_runs((const BYTE*)attr + attr->nonRes.runOffset, bytes,
                                     runs + st->runCount, cap - st->runCount);
    return TRUE;
}

static BOOL ntfs_stream_read(NTFS_VOLUME* vol, const NTFS_STREAM* st, QWORD offset, QWORD len, BYTE* out)
{
    if (offset + len > st->realSize) return FALSE;
    if (st->data)
    {
        MemCpy(out, st->data + offset, (int)len);
        return TRUE;
    }
    QWORD valid = (offset >= st->initSize) ? 0 : st->initSize - offset;
    if (valid > len) valid = len;
    QWORD z;
    for (z = valid; z < len; )
    {
        QWORD n = len - z;
        if (n > 0x1000000) n = 0x1000000;
        MemSet(out + z, 0, (int)n);
        z += n;
    }
    return valid == 0 || ntfs_read_runs(vol, st->runs, st->runCount, offset, valid, out);
}

// Entry of $ATTRIBUTE_LIST
#pragma pack(push, 1)
typedef struct
{
    DWORD type;
    WORD  length;
    BYTE  nameLength;
    BYTE  nameOffset;
    QWORD startVCN;
    QWORD mftRef;
    WORD  attrId;
} NTFS_LIST_ENTRY;
#pragma pack(pop)

// Whole attribute list. FALSE = read error. outList is NULL if the file has none.
static BOOL ntfs_load_attr_list(NTFS_VOLUME* vol, BYTE* rec, BYTE** outList, DWORD* outLen)
{
    *outList = NULL;
    *outLen = 0;
    NTFS_ATTR_HEADER* attr = ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_LIST, TRUE);
    if (!attr) return TRUE;
    NTFS_STREAM st;
    MemSet(&st, 0, sizeof(st));
    BOOL ok = ntfs_stream_add(&st, attr) && st.realSize > 0 && st.realSize <= 0x100000;
    if (ok)
    {
        *outList = (BYTE*)AllocateMemory(st.realSize + 8);
        ok = *outList && ntfs_stream_read(vol, &st, 0, st.realSize, *outList);
        if (ok) *outLen = (DWORD)st.realSize;
        else if (*outList) { FreeMemory(*outList); *outList = NULL; }
    }
    ntfs_close_stream(&st);
    return ok;
}

static const NTFS_LIST_ENTRY* ntfs_next_list_entry(const BYTE* list, DWORD len, DWORD* pos)
{
    if (*pos + sizeof(NTFS_LIST_ENTRY) > len) return NULL;
    const NTFS_LIST_ENTRY* e = (const NTFS_LIST_ENTRY*)(list + *pos);
    if (e->length < sizeof(NTFS_LIST_ENTRY)) return NULL;
    *pos += e->length;
    return e;
}

// 1 = opened, 0 = the file has no such attribute, -1 = error
static int ntfs_open_stream(NTFS_VOLUME* vol, QWORD mftNum, BYTE* rec, DWORD attrType, BYTE nameLength, NTFS_STREAM* st)
{
    MemSet(st, 0, sizeof(*st));
    BYTE* list;
    DWORD listLen;
    if (!ntfs_load_attr_list(vol, rec, &list, &listLen))
        return -1;
    if (!list)
    {
        NTFS_ATTR_HEADER* attr = ntfs_find_attr_vcn(rec, vol->mftRecordSize, attrType, nameLength, 0);
        if (!attr) return 0;
        if (ntfs_stream_add(st, attr)) return 1;
        ntfs_close_stream(st);
        return -1;
    }

    int result = 0;
    BYTE* ext = (BYTE*)AllocateMemory(vol->mftRecordSize);
    QWORD extNum = 0;
    DWORD pos = 0;
    const NTFS_LIST_ENTRY* e;
    if (!ext) result = -1;
    while (result >= 0 && (e = ntfs_next_list_entry(list, listLen, &pos)) != NULL)
    {
        if (e->type != attrType || e->nameLength != nameLength) continue;
        QWORD num = e->mftRef & 0x0000FFFFFFFFFFFFULL;
        BYTE* from = rec;
        if (num != mftNum)
        {
            if (num != extNum && !ntfs_read_mft_record(vol, num, ext)) { result = -1; break; }
            extNum = num;
            from = ext;
        }
        NTFS_ATTR_HEADER* attr = ntfs_find_attr_vcn(from, vol->mftRecordSize, attrType, nameLength, e->startVCN);
        result = (attr && ntfs_stream_add(st, attr)) ? 1 : -1;
    }
    if (ext) FreeMemory(ext);
    FreeMemory(list);
    if (result != 1) ntfs_close_stream(st);
    return result;
}

// =============================================================================
// Building attributes and putting them into an MFT record
// =============================================================================
static void ntfs_put_attr_head(BYTE* out, DWORD type, BOOL i30, DWORD nameOffset)
{
    NTFS_ATTR_HEADER* a = (NTFS_ATTR_HEADER*)out;
    a->type = type;
    if (i30)
    {
        WORD* name = (WORD*)(out + nameOffset);
        a->nameLength = 4;
        name[0] = '$'; name[1] = 'I'; name[2] = '3'; name[3] = '0';
    }
    a->nameOffset = (WORD)nameOffset;
}

static DWORD ntfs_make_resident(BYTE* out, DWORD outMax, DWORD type, BOOL i30, const void* value, DWORD valueLen)
{
    DWORD valueOff = i30 ? 32 : 24;
    DWORD len = (valueOff + valueLen + 7) & ~7U;
    if (len > outMax) return 0;
    MemSet(out, 0, len);
    ntfs_put_attr_head(out, type, i30, 24);
    NTFS_ATTR_HEADER* a = (NTFS_ATTR_HEADER*)out;
    a->length = len;
    a->res.valueLength = valueLen;
    a->res.valueOffset = (WORD)valueOff;
    if (valueLen) MemCpy(out + valueOff, value, valueLen);
    return len;
}

static DWORD ntfs_make_nonresident(NTFS_VOLUME* vol, BYTE* out, DWORD outMax, DWORD type, BOOL i30,
                                   const NTFS_RUN* runs, int runCount, QWORD realSize)
{
    DWORD runOff = i30 ? 72 : 64;
    if (outMax < runOff + 8) return 0;
    MemSet(out, 0, outMax);
    DWORD runLen = ntfs_encode_runs(runs, runCount, out + runOff, outMax - runOff);
    DWORD len = (runOff + runLen + 7) & ~7U;
    if (runLen == 0 || len > outMax) return 0;
    ntfs_put_attr_head(out, type, i30, 64);
    NTFS_ATTR_HEADER* a = (NTFS_ATTR_HEADER*)out;
    QWORD clusters = 0;
    int r;
    for (r = 0; r < runCount; r++) clusters += runs[r].length;
    a->length = len;
    a->nonResident = 1;
    a->nonRes.lastVCN = clusters - 1;
    a->nonRes.runOffset = (WORD)runOff;
    a->nonRes.allocSize = clusters * vol->clusterSize;
    a->nonRes.realSize = realSize;
    a->nonRes.initSize = realSize;
    return len;
}

static void ntfs_remove_attr(BYTE* rec, NTFS_ATTR_HEADER* attr)
{
    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)rec;
    DWORD off = (DWORD)((BYTE*)attr - rec), len = attr->length;
    DWORD k;
    for (k = off; k + len < hdr->usedSize; k++) rec[k] = rec[k + len];
    MemSet(rec + hdr->usedSize - len, 0, len);
    hdr->usedSize -= len;
}

// Replace (or add) an attribute. FALSE if the record has no room; the record is changed then, so work on a copy.
static BOOL ntfs_set_attr(NTFS_VOLUME* vol, BYTE* rec, const BYTE* attr, DWORD len)
{
    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)rec;
    const NTFS_ATTR_HEADER* a = (const NTFS_ATTR_HEADER*)attr;
    NTFS_ATTR_HEADER* old = ntfs_find_attr_vcn(rec, vol->mftRecordSize, a->type, a->nameLength, 0);
    WORD id = old ? old->attrId : hdr->nextAttrId++;
    if (old) ntfs_remove_attr(rec, old);
    if (len == 0 || hdr->usedSize + len > vol->mftRecordSize)
        return FALSE;

    // Attributes are sorted by type, and the unnamed one comes before the named ones
    DWORD off = hdr->firstAttrOffset;
    while (off + 8 <= hdr->usedSize)
    {
        const NTFS_ATTR_HEADER* cur = (const NTFS_ATTR_HEADER*)(rec + off);
        if (cur->type == NTFS_ATTR_END || cur->type > a->type || cur->length == 0) break;
        if (cur->type == a->type && a->nameLength == 0) break;
        off += cur->length;
    }
    DWORD k;
    for (k = hdr->usedSize - off; k > 0; k--) rec[off + len + k - 1] = rec[off + k - 1];
    MemCpy(rec + off, attr, len);
    ((NTFS_ATTR_HEADER*)(rec + off))->attrId = id;
    hdr->usedSize += len;
    return TRUE;
}

// =============================================================================
// Cluster Bitmap ($Bitmap, MFT #6) & MFT Bitmap ($MFT $BITMAP 0xB0)
// =============================================================================
static BOOL ntfs_bmp_set_range(NTFS_VOLUME* vol, QWORD startLCN, QWORD count, BOOL used)
{
    if (vol->bmpRunCount == 0 || count == 0)
        return FALSE;
    QWORD firstByte = startLCN / 8;
    QWORD lastByte  = (startLCN + count - 1) / 8;
    QWORD span = lastByte - firstByte + 1;
    BYTE* tmp = (BYTE*)AllocateMemory((size_t)span);
    if (!tmp)
        return FALSE;

    if (!ntfs_read_runs(vol, vol->bmpRuns, vol->bmpRunCount, firstByte, span, tmp))
    {
        FreeMemory(tmp);
        return FALSE;
    }

    QWORD i, changed = 0;
    for (i = 0; i < count; i++)
    {
        QWORD bitIdx = startLCN + i;
        QWORD byteIdx = (bitIdx / 8) - firstByte;
        BYTE mask = (BYTE)(1U << (bitIdx & 7));
        if (used == !(tmp[byteIdx] & mask)) changed++;
        if (used) tmp[byteIdx] |= mask;
        else      tmp[byteIdx] &= (BYTE)~mask;
    }

    BOOL ok = ntfs_write_runs(vol, vol->bmpRuns, vol->bmpRunCount, firstByte, span, tmp);
    if (!ok)       vol->freeKnown = FALSE;
    else if (used) vol->freeClusters -= changed;
    else           vol->freeClusters += changed;
    FreeMemory(tmp);
    return ok;
}

// ~0 if the bitmap cannot be read
QWORD NTFS_GetFreeBytes(NTFS_VOLUME* vol)
{
    if (!vol->freeKnown)
    {
        QWORD total = vol->totalClusters, lcn = 0, count = 0;
        if (total > vol->bmpSizeBytes * 8) total = vol->bmpSizeBytes * 8;
        if (vol->bmpRunCount == 0) return ~0ULL;
        BYTE* buf = (BYTE*)AllocateMemory(65536);
        if (!buf) return ~0ULL;
        while (lcn < total)
        {
            QWORD bits = (total - lcn < 65536 * 8) ? total - lcn : 65536 * 8;
            if (!ntfs_read_runs(vol, vol->bmpRuns, vol->bmpRunCount, lcn / 8, (bits + 7) / 8, buf))
            {
                FreeMemory(buf);
                return ~0ULL;
            }
            count += VFS_CountClearBits(buf, (DWORD)bits);
            lcn += bits;
        }
        FreeMemory(buf);
        vol->freeClusters = count;
        vol->freeKnown = TRUE;
    }
    return vol->freeClusters * vol->clusterSize;
}

// Search the bitmap for runs of at least minRun free clusters. `needed` clusters in at most maxRuns runs.
static BOOL ntfs_find_free(NTFS_VOLUME* vol, BYTE* buf, DWORD bufSize, QWORD needed, QWORD minRun,
                           NTFS_RUN* outRuns, int* outRunCount, int maxRuns)
{
    QWORD total = vol->totalClusters;
    if (total > vol->bmpSizeBytes * 8) total = vol->bmpSizeBytes * 8;
    QWORD start = (vol->allocHint >= 32 && vol->allocHint < total) ? (vol->allocHint & ~7ULL) : 32;
    QWORD collected = 0;
    int runCount = 0, pass;
    // From the last allocation to the end, then from the beginning
    for (pass = 0; pass < 2; pass++)
    {
        QWORD lcn = pass ? 32 : start;
        QWORD end = pass ? start : total;
        QWORD winStart = 0, winBits = 0, runStart = 0, runLen = 0;
        while (lcn <= end)
        {
            BOOL freeBit = FALSE;
            if (lcn < end)
            {
                if (lcn - winStart >= winBits)
                {
                    winStart = lcn & ~7ULL;
                    QWORD bytes = (end + 7) / 8 - winStart / 8;
                    if (bytes > bufSize) bytes = bufSize;
                    if (!ntfs_read_runs(vol, vol->bmpRuns, vol->bmpRunCount, winStart / 8, bytes, buf))
                        return FALSE;
                    winBits = bytes * 8;
                }
                QWORD rel = lcn - winStart;
                if ((rel & 7) == 0 && buf[rel / 8] == 0xFF && lcn + 8 <= end && runLen == 0)
                {
                    lcn += 8;
                    continue;
                }
                freeBit = !(buf[rel / 8] & (1U << (rel & 7)));
            }
            if (freeBit)
            {
                if (runLen++ == 0) runStart = lcn;
            }
            if (runLen && (!freeBit || collected + runLen >= needed))
            {
                if (runLen >= minRun || collected + runLen >= needed)
                {
                    if (runCount >= maxRuns) return FALSE;
                    outRuns[runCount].lcn = runStart;
                    outRuns[runCount].length = runLen;
                    runCount++;
                    collected += runLen;
                    if (collected >= needed)
                    {
                        *outRunCount = runCount;
                        return TRUE;
                    }
                }
                runLen = 0;
            }
            lcn++;
        }
    }
    return FALSE;
}

// All of it in one run if possible. Every run takes bytes in the MFT record, so there must not be many.
static BOOL ntfs_alloc_clusters(NTFS_VOLUME* vol, QWORD needed, NTFS_RUN* outRuns, int* outRunCount, int maxRuns)
{
    if (needed == 0 || vol->bmpRunCount == 0 || needed > vol->totalClusters)
        return FALSE;
    const DWORD bufSize = 65536;
    BYTE* buf = (BYTE*)AllocateMemory(bufSize);
    if (!buf)
        return FALSE;
    if (maxRuns > 90) maxRuns = 90;
    BOOL ok = ntfs_find_free(vol, buf, bufSize, needed, needed, outRuns, outRunCount, 1) ||
              ntfs_find_free(vol, buf, bufSize, needed, (needed + 15) / 16, outRuns, outRunCount, maxRuns) ||
              ntfs_find_free(vol, buf, bufSize, needed, (needed + maxRuns - 1) / maxRuns, outRuns, outRunCount, maxRuns) ||
              ntfs_find_free(vol, buf, bufSize, needed, 1, outRuns, outRunCount, maxRuns);
    FreeMemory(buf);
    if (!ok)
        return FALSE;
    int r;
    for (r = 0; r < *outRunCount; r++)
    {
        if (ntfs_bmp_set_range(vol, outRuns[r].lcn, outRuns[r].length, TRUE)) continue;
        while (--r >= 0) ntfs_bmp_set_range(vol, outRuns[r].lcn, outRuns[r].length, FALSE);
        return FALSE;
    }
    vol->allocHint = outRuns[*outRunCount - 1].lcn + outRuns[*outRunCount - 1].length;
    return TRUE;
}

static void ntfs_free_runs(NTFS_VOLUME* vol, const NTFS_RUN* runs, int runCount)
{
    int r;
    for (r = 0; r < runCount; r++)
    {
        if (runs[r].lcn > 0 && runs[r].length > 0 && runs[r].lcn + runs[r].length <= vol->totalClusters)
            ntfs_bmp_set_range(vol, runs[r].lcn, runs[r].length, FALSE);
    }
}

// Room for one bit per MFT record. mft0 is changed, but not written yet.
static BOOL ntfs_grow_mft_bitmap(NTFS_VOLUME* vol, BYTE* mft0, QWORD records, NTFS_RUN* addRun)
{
    addRun->length = 0;
    NTFS_ATTR_HEADER* bmp = ntfs_find_attr(mft0, vol->mftRecordSize, NTFS_ATTR_BITMAP, TRUE);
    QWORD needed = ((records + 63) / 64) * 8;
    if (!bmp || !bmp->nonResident) return bmp && bmp->res.valueLength >= needed;
    if (bmp->nonRes.realSize >= needed) return TRUE;

    NTFS_STREAM st;
    MemSet(&st, 0, sizeof(st));
    if (!ntfs_stream_add(&st, bmp)) return FALSE;
    BOOL ok = TRUE;
    QWORD oldReal = st.realSize;
    if (needed > st.allocSize)
    {
        // One more cluster, next to the last one if it is free
        NTFS_RUN* runs = (NTFS_RUN*)AllocateMemory((QWORD)(st.runCount + 1) * sizeof(NTFS_RUN));
        BYTE* attr = (BYTE*)AllocateMemory(vol->mftRecordSize);
        int count = 0;
        ok = runs && attr && ntfs_alloc_clusters(vol, 1, addRun, &count, 1);
        if (ok)
        {
            MemCpy(runs, st.runs, st.runCount * (int)sizeof(NTFS_RUN));
            count = st.runCount;
            if (runs[count - 1].lcn + runs[count - 1].length == addRun->lcn) runs[count - 1].length++;
            else runs[count++] = *addRun;
            FreeMemory(st.runs);
            st.runs = runs;
            st.runCount = count;
            runs = NULL;
            DWORD len = ntfs_make_nonresident(vol, attr, vol->mftRecordSize, NTFS_ATTR_BITMAP, FALSE,
                                              st.runs, st.runCount, needed);
            ok = ntfs_set_attr(vol, mft0, attr, len);
        }
        if (runs) FreeMemory(runs);
        if (attr) FreeMemory(attr);
    }
    else
    {
        bmp->nonRes.realSize = needed;
        bmp->nonRes.initSize = needed;
    }
    if (ok)
    {
        BYTE* zeros = (BYTE*)AllocateMemory(needed - oldReal);
        ok = zeros != NULL;
        if (ok)
        {
            MemSet(zeros, 0, (int)(needed - oldReal));
            ok = ntfs_write_runs(vol, st.runs, st.runCount, oldReal, needed - oldReal, zeros);
            FreeMemory(zeros);
        }
    }
    if (!ok && addRun->length)
    {
        ntfs_free_runs(vol, addRun, 1);
        addRun->length = 0;
    }
    ntfs_close_stream(&st);
    return ok;
}

// More MFT records: use the rest of the allocated space, or append clusters
static BOOL ntfs_grow_mft(NTFS_VOLUME* vol, BYTE* mft0)
{
    NTFS_ATTR_HEADER* data = ntfs_find_attr(mft0, vol->mftRecordSize, NTFS_ATTR_DATA, TRUE);
    if (!data || !data->nonResident || vol->mftFragmented)
        return FALSE;

    const DWORD recSize = vol->mftRecordSize;
    QWORD oldSize = data->nonRes.initSize;
    QWORD newSize = data->nonRes.allocSize / recSize * recSize;
    NTFS_RUN addRun, bmpRun;
    addRun.length = bmpRun.length = 0;
    NTFS_RUN* runs = (NTFS_RUN*)AllocateMemory(sizeof(NTFS_RUN) * NTFS_MAX_RUNS);
    BYTE* tmp = (BYTE*)AllocateMemory(recSize);
    int runCount = vol->mftRunCount;
    BOOL ok = runs && tmp;
    if (ok) MemCpy(runs, vol->mftRuns, runCount * (int)sizeof(NTFS_RUN));

    if (ok && newSize < oldSize + recSize)
    {
        DWORD clusters = 65536U / vol->clusterSize;
        int count = 0;
        if (clusters < 1) clusters = 1;
        // Prefer the clusters right behind the MFT, so that its run list stays short
        QWORD hint = vol->allocHint;
        vol->allocHint = runs[runCount - 1].lcn + runs[runCount - 1].length;
        ok = ntfs_alloc_clusters(vol, clusters, &addRun, &count, 1);
        vol->allocHint = hint;
        if (!ok) addRun.length = 0;
        if (ok)
        {
            if (runs[runCount - 1].lcn + runs[runCount - 1].length == addRun.lcn) runs[runCount - 1].length += addRun.length;
            else if (runCount < NTFS_MAX_RUNS) runs[runCount++] = addRun;
            else ok = FALSE;
        }
        newSize = (data->nonRes.allocSize + (QWORD)clusters * vol->clusterSize) / recSize * recSize;
    }

    // Unused records are formatted, not only zero
    if (ok)
    {
        QWORD pos;
        for (pos = oldSize; ok && pos + recSize <= newSize; pos += recSize)
        {
            MemSet(tmp, 0, recSize);
            NTFS_MFT_HEADER* h = (NTFS_MFT_HEADER*)tmp;
            MemCpy(h->magic, "FILE", 4);
            h->usaOffset = 0x30;
            h->usaCount = (WORD)(1 + recSize / 512);
            h->sequenceNumber = 1;
            h->firstAttrOffset = (WORD)((0x30 + h->usaCount * 2 + 7) & ~7);
            h->usedSize = h->firstAttrOffset + 8;
            h->allocSize = recSize;
            h->mftRecordNumber = (DWORD)(pos / recSize);
            *(DWORD*)(tmp + h->firstAttrOffset) = NTFS_ATTR_END;
            ntfs_apply_fixup_write(tmp, recSize, h->usaOffset, h->usaCount);
            ok = ntfs_write_runs(vol, runs, runCount, pos, recSize, tmp);
        }
    }

    if (ok) ok = ntfs_grow_mft_bitmap(vol, mft0, newSize / recSize, &bmpRun);
    if (ok)
    {
        DWORD len = ntfs_make_nonresident(vol, tmp, recSize, NTFS_ATTR_DATA, FALSE, runs, runCount, newSize);
        ok = ntfs_set_attr(vol, mft0, tmp, len);
    }
    if (ok)
    {
        data = ntfs_find_attr(mft0, recSize, NTFS_ATTR_DATA, TRUE);
        NTFS_ATTR_HEADER* fnAttr = ntfs_find_attr(mft0, recSize, NTFS_ATTR_FILENAME, TRUE);
        if (fnAttr && !fnAttr->nonResident)
        {
            NTFS_FILENAME_ATTR* fn = (NTFS_FILENAME_ATTR*)((BYTE*)fnAttr + fnAttr->res.valueOffset);
            fn->realSize = newSize;
            fn->allocSize = data->nonRes.allocSize;
        }
        ok = ntfs_write_mft_record(vol, NTFS_MFT_MFT, mft0);
    }
    if (ok)
    {
        MemCpy(vol->mftRuns, runs, runCount * (int)sizeof(NTFS_RUN));
        vol->mftRunCount = runCount;
        vol->mftSizeBytes = newSize;
    }
    else
    {
        if (addRun.length) ntfs_free_runs(vol, &addRun, 1);
        if (bmpRun.length) ntfs_free_runs(vol, &bmpRun, 1);
    }
    if (runs) FreeMemory(runs);
    if (tmp) FreeMemory(tmp);
    return ok;
}

// Take (or give back) an MFT record
static BOOL ntfs_mft_bitmap_alloc(NTFS_VOLUME* vol, QWORD* outMftNum)
{
    BYTE* mft0 = (BYTE*)AllocateMemory(vol->mftRecordSize);
    BYTE* bits = (BYTE*)AllocateMemory(4096);
    BOOL ok = FALSE, stop = FALSE;
    int attempt;
    for (attempt = 0; mft0 && bits && attempt < 2 && !ok && !stop; attempt++)
    {
        if (!ntfs_read_mft_record(vol, NTFS_MFT_MFT, mft0)) break;
        NTFS_STREAM st;
        if (ntfs_open_stream(vol, NTFS_MFT_MFT, mft0, NTFS_ATTR_BITMAP, 0, &st) != 1) break;

        QWORD maxRecords = vol->mftSizeBytes / vol->mftRecordSize;
        if (maxRecords > st.realSize * 8) maxRecords = st.realSize * 8;
        QWORD rec = NTFS_MFT_FIRST_USER, winStart = 0, winBytes = 0;
        if (vol->mftHint > rec && vol->mftHint < maxRecords) rec = vol->mftHint;
        QWORD first = rec;
        int pass;
        for (pass = 0; pass < 2 && !ok && !stop; pass++)
        {
            QWORD end = pass ? first : maxRecords;
            if (pass) { rec = NTFS_MFT_FIRST_USER; winBytes = 0; }
            for (; rec < end; rec++)
            {
                if (rec / 8 < winStart || rec / 8 >= winStart + winBytes)
                {
                    winStart = rec / 8;
                    winBytes = st.realSize - winStart;
                    if (winBytes > 4096) winBytes = 4096;
                    if (!ntfs_stream_read(vol, &st, winStart, winBytes, bits)) { stop = TRUE; break; }
                }
                BYTE* b = &bits[rec / 8 - winStart];
                if (*b & (1U << (rec & 7))) continue;
                *b |= (BYTE)(1U << (rec & 7));
                if (st.data)
                {
                    NTFS_ATTR_HEADER* a = ntfs_find_attr(mft0, vol->mftRecordSize, NTFS_ATTR_BITMAP, TRUE);
                    if (a) ((BYTE*)a)[a->res.valueOffset + rec / 8] = *b;
                    ok = a && ntfs_write_mft_record(vol, NTFS_MFT_MFT, mft0);
                }
                else
                    ok = ntfs_write_runs(vol, st.runs, st.runCount, rec / 8, 1, b);
                stop = !ok;
                break;
            }
        }
        ntfs_close_stream(&st);
        if (ok)
        {
            *outMftNum = rec;
            vol->mftHint = rec + 1;
        }
        // All MFT records are in use: grow $MFT and retry once
        else if (!stop && (attempt || !ntfs_grow_mft(vol, mft0))) break;
    }
    if (mft0) FreeMemory(mft0);
    if (bits) FreeMemory(bits);
    return ok;
}

static BOOL ntfs_mft_bitmap_free(NTFS_VOLUME* vol, QWORD mftNum)
{
    BYTE* mft0 = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!mft0) return FALSE;
    NTFS_STREAM st;
    BOOL ok = ntfs_read_mft_record(vol, NTFS_MFT_MFT, mft0) &&
              ntfs_open_stream(vol, NTFS_MFT_MFT, mft0, NTFS_ATTR_BITMAP, 0, &st) == 1;
    if (ok)
    {
        BYTE b = 0;
        ok = ntfs_stream_read(vol, &st, mftNum / 8, 1, &b);
        b &= (BYTE)~(1U << (mftNum & 7));
        if (ok && st.data)
        {
            NTFS_ATTR_HEADER* a = ntfs_find_attr(mft0, vol->mftRecordSize, NTFS_ATTR_BITMAP, TRUE);
            if (a) ((BYTE*)a)[a->res.valueOffset + mftNum / 8] = b;
            ok = a && ntfs_write_mft_record(vol, NTFS_MFT_MFT, mft0);
        }
        else if (ok)
            ok = ntfs_write_runs(vol, st.runs, st.runCount, mftNum / 8, 1, &b);
        ntfs_close_stream(&st);
        if (ok && mftNum < vol->mftHint) vol->mftHint = mftNum;
    }
    FreeMemory(mft0);
    return ok;
}

// =============================================================================
// Probe & Mount
// =============================================================================
BOOL NTFS_Probe(BLOCKDEV* dev, QWORD partStartLBA)
{
    BYTE* sec = (BYTE*)AllocateMemory(512);
    if (!sec) return FALSE;
    BOOL ok = FALSE;
    if (BlockDev_Read(dev, partStartLBA, 1, sec))
    {
        if (MemCmp(sec + 3, "NTFS    ", 8) == 0 && sec[510] == 0x55 && sec[511] == 0xAA)
            ok = TRUE;
    }
    FreeMemory(sec);
    return ok;
}

BOOL NTFS_Mount(NTFS_VOLUME* vol, BLOCKDEV* dev, QWORD partStartLBA, QWORD sectorCount)
{
    MemSet(vol, 0, sizeof(NTFS_VOLUME));
    BYTE* sec = (BYTE*)AllocateMemory(512);
    if (!sec) return FALSE;
    if (!BlockDev_Read(dev, partStartLBA, 1, sec))
    {
        FreeMemory(sec);
        return FALSE;
    }

    const NTFS_BOOT_SECTOR* bs = (const NTFS_BOOT_SECTOR*)sec;
    if (MemCmp(bs->oem, "NTFS    ", 8) != 0 || bs->bytesPerSector == 0 || bs->sectorsPerCluster == 0)
    {
        FreeMemory(sec);
        return FALSE;
    }

    vol->dev = dev;
    vol->partStartLBA = partStartLBA;
    vol->bytesPerSector = bs->bytesPerSector;
    vol->sectorsPerCluster = bs->sectorsPerCluster;
    vol->clusterSize = vol->bytesPerSector * vol->sectorsPerCluster;
    vol->totalSectors = (bs->totalSectors != 0) ? bs->totalSectors : sectorCount;
    vol->totalClusters = vol->totalSectors / vol->sectorsPerCluster;
    vol->mftCluster = bs->mftCluster;
    vol->mftMirrCluster = bs->mftMirrCluster;

    if (bs->clustersPerMftRecord < 0)
        vol->mftRecordSize = 1U << (-(int)bs->clustersPerMftRecord);
    else
        vol->mftRecordSize = (DWORD)bs->clustersPerMftRecord * vol->clusterSize;

    if (bs->clustersPerIndexBlock < 0)
        vol->indexBlockSize = 1U << (-(int)bs->clustersPerIndexBlock);
    else
        vol->indexBlockSize = (DWORD)bs->clustersPerIndexBlock * vol->clusterSize;

    if (vol->mftRecordSize < 512 || vol->mftRecordSize > 4096)
        vol->mftRecordSize = 1024;
    if (vol->indexBlockSize < 512 || vol->indexBlockSize > 16384)
        vol->indexBlockSize = 4096;

    FreeMemory(sec);

    // 1. Read MFT Record #0 ($MFT) to cache $MFT data runs
    BYTE* rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!rec) return FALSE;

    if (!ntfs_read_mft_record(vol, NTFS_MFT_MFT, rec))
    {
        FreeMemory(rec);
        return FALSE;
    }

    NTFS_ATTR_HEADER* dataAttr = ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_DATA, TRUE);
    if (dataAttr && dataAttr->nonResident)
    {
        vol->mftRunCount = ntfs_decode_runs((BYTE*)dataAttr + dataAttr->nonRes.runOffset,
                                            dataAttr->length - dataAttr->nonRes.runOffset,
                                            vol->mftRuns, NTFS_MAX_RUNS);
        vol->mftSizeBytes = (dataAttr->nonRes.initSize < dataAttr->nonRes.realSize)
                            ? dataAttr->nonRes.initSize : dataAttr->nonRes.realSize;
        // $MFT itself in several records: the first runs are enough to read the others
        if (ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_LIST, TRUE))
        {
            NTFS_STREAM st;
            vol->mftFragmented = TRUE;
            if (ntfs_open_stream(vol, NTFS_MFT_MFT, rec, NTFS_ATTR_DATA, 0, &st) == 1)
            {
                if (st.runCount <= NTFS_MAX_RUNS)
                {
                    MemCpy(vol->mftRuns, st.runs, st.runCount * (int)sizeof(NTFS_RUN));
                    vol->mftRunCount = st.runCount;
                }
                ntfs_close_stream(&st);
            }
        }
    }

    // 2. Read MFT Record #6 ($Bitmap) to cache cluster bitmap runs
    if (ntfs_read_mft_record(vol, NTFS_MFT_BITMAP, rec))
    {
        NTFS_ATTR_HEADER* bmpData = ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_DATA, TRUE);
        if (bmpData && bmpData->nonResident)
        {
            vol->bmpRunCount = ntfs_decode_runs((BYTE*)bmpData + bmpData->nonRes.runOffset,
                                                bmpData->length - bmpData->nonRes.runOffset,
                                                vol->bmpRuns, NTFS_MAX_RUNS);
            vol->bmpSizeBytes = bmpData->nonRes.realSize;
        }
    }

    // 3. Read MFT Record #3 ($Volume) for volume label
    SPrintf(vol->label, "NTFS");
    if (ntfs_read_mft_record(vol, NTFS_MFT_VOLUME, rec))
    {
        NTFS_ATTR_HEADER* volName = ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_VOLUME_NAME, TRUE);
        if (volName && !volName->nonResident && volName->res.valueLength > 0)
        {
            int chars = (int)(volName->res.valueLength / 2);
            ntfs_utf16_to_ascii((const WORD*)((BYTE*)volName + volName->res.valueOffset),
                                chars, vol->label, sizeof(vol->label));
            if (vol->label[0] == '\0')
                SPrintf(vol->label, "NTFS");
        }
    }

    if (!g_ntfsUpcase && ntfs_read_mft_record(vol, NTFS_MFT_UPCASE, rec))
    {
        NTFS_STREAM st;
        WORD* table = (WORD*)AllocateMemory(131072);
        if (table && ntfs_open_stream(vol, NTFS_MFT_UPCASE, rec, NTFS_ATTR_DATA, 0, &st) == 1)
        {
            if (st.realSize == 131072 && ntfs_stream_read(vol, &st, 0, 131072, (BYTE*)table))
            {
                g_ntfsUpcase = table;
                table = NULL;
            }
            ntfs_close_stream(&st);
        }
        if (table) FreeMemory(table);
    }

    FreeMemory(rec);
    DebugLog_Write("NTFS", "MOUNT lba=%lu clSz=%u totCl=%lu mftRuns=%d mftSz=%lu label=%s ok=%d",
                   partStartLBA, vol->clusterSize, vol->totalClusters, vol->mftRunCount,
                   vol->mftSizeBytes, vol->label, (vol->mftRunCount > 0) ? 1 : 0);
    return (vol->mftRunCount > 0);
}

// =============================================================================
// Directory Enumeration & Lookup
// =============================================================================
static QWORD ntfs_get_file_real_size(NTFS_VOLUME* vol, QWORD mftNum, QWORD fallbackSize)
{
    BYTE* rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!rec) return fallbackSize;
    QWORD sz = fallbackSize;
    if (ntfs_read_mft_record(vol, mftNum, rec))
    {
        NTFS_STREAM st;
        if (ntfs_open_stream(vol, mftNum, rec, NTFS_ATTR_DATA, 0, &st) == 1)
        {
            sz = st.realSize;
            ntfs_close_stream(&st);
        }
    }
    FreeMemory(rec);
    return sz;
}

typedef struct
{
    VFS_DIRENTRY* entries;
    int           maxEntries;
    int           count;
    // Or lookup mode:
    const char*   findName;
    BOOL          found;
    QWORD         foundMftNum;
    BOOL          foundIsDir;
} NTFS_ENUM_CTX;

// An open directory index
typedef struct
{
    NTFS_VOLUME* vol;
    QWORD        dirMft;
    BYTE*        rec;          // MFT record of the directory
    NTFS_STREAM  alloc;        // $INDEX_ALLOCATION
    NTFS_STREAM  bitmap;       // $BITMAP: which index blocks are in use
    QWORD        numBlocks;
    DWORD        vcnSize;      // bytes per VCN of an index block
} NTFS_DIR;

static void ntfs_dir_close(NTFS_DIR* d)
{
    if (d->rec) FreeMemory(d->rec);
    ntfs_close_stream(&d->alloc);
    ntfs_close_stream(&d->bitmap);
    d->rec = NULL;
}

static NTFS_ATTR_HEADER* ntfs_dir_root_attr(NTFS_DIR* d)
{
    DWORD recSize = d->vol->mftRecordSize;
    NTFS_ATTR_HEADER* a = ntfs_find_attr_vcn(d->rec, recSize, NTFS_ATTR_INDEX_ROOT, 4, 0);
    if (!a || a->nonResident || a->res.valueLength < sizeof(NTFS_INDEX_ROOT) ||
        (DWORD)a->res.valueOffset + a->res.valueLength > a->length)
        return NULL;
    return a;
}

static NTFS_INDEX_ROOT* ntfs_dir_root(NTFS_DIR* d)
{
    NTFS_ATTR_HEADER* a = ntfs_dir_root_attr(d);
    if (!a) return NULL;
    NTFS_INDEX_ROOT* ir = (NTFS_INDEX_ROOT*)((BYTE*)a + a->res.valueOffset);
    if (ir->entriesOffset < 16 || ir->totalSize > a->res.valueLength - 16 || ir->entriesOffset > ir->totalSize)
        return NULL;
    return ir;
}

static BOOL ntfs_dir_open(NTFS_VOLUME* vol, QWORD dirMft, NTFS_DIR* d)
{
    MemSet(d, 0, sizeof(*d));
    d->vol = vol;
    d->dirMft = dirMft;
    d->vcnSize = (vol->clusterSize <= vol->indexBlockSize) ? vol->clusterSize : 512;
    d->rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    NTFS_INDEX_ROOT* ir;
    if (!d->rec || !ntfs_read_mft_record(vol, dirMft, d->rec) || (ir = ntfs_dir_root(d)) == NULL)
    {
        DebugLog_Write("NTFS", "DIR_OPEN_FAIL dirMft=%lu", dirMft);
        ntfs_dir_close(d);
        return FALSE;
    }
    if (ir->flags & 0x01)
    {
        if (ntfs_open_stream(vol, dirMft, d->rec, NTFS_ATTR_INDEX_ALLOC, 4, &d->alloc) != 1 ||
            ntfs_open_stream(vol, dirMft, d->rec, NTFS_ATTR_BITMAP, 4, &d->bitmap) != 1 || !d->alloc.runs)
        {
            DebugLog_Write("NTFS", "DIR_INDEX_FAIL dirMft=%lu", dirMft);
            ntfs_dir_close(d);
            return FALSE;
        }
        d->numBlocks = d->alloc.realSize / vol->indexBlockSize;
        if (d->numBlocks > d->bitmap.realSize * 8) d->numBlocks = d->bitmap.realSize * 8;
    }
    return TRUE;
}

// The bits of all index blocks. NULL on error.
static BYTE* ntfs_dir_load_bitmap(NTFS_DIR* d)
{
    QWORD bytes = (d->numBlocks + 7) / 8;
    BYTE* bits = (BYTE*)AllocateMemory(bytes + 8);
    if (bits && bytes && !ntfs_stream_read(d->vol, &d->bitmap, 0, bytes, bits))
    {
        FreeMemory(bits);
        bits = NULL;
    }
    return bits;
}

static BOOL ntfs_dir_read_block(NTFS_DIR* d, QWORD block, BYTE* blk)
{
    DWORD size = d->vol->indexBlockSize;
    if (block >= d->numBlocks || !ntfs_read_runs(d->vol, d->alloc.runs, d->alloc.runCount, block * size, size, blk))
        return FALSE;
    NTFS_INDX_HEADER* ih = (NTFS_INDX_HEADER*)blk;
    return MemCmp(ih->magic, "INDX", 4) == 0 &&
           ntfs_apply_fixup_read(blk, size, ih->usaOffset, ih->usaCount) &&
           ih->entriesOffset >= 16 && ih->entriesOffset <= ih->totalSize && ih->totalSize <= size - 24;
}

static BOOL ntfs_dir_write_block(NTFS_DIR* d, QWORD block, BYTE* blk)
{
    DWORD size = d->vol->indexBlockSize;
    NTFS_INDX_HEADER* ih = (NTFS_INDX_HEADER*)blk;
    ntfs_apply_fixup_write(blk, size, ih->usaOffset, ih->usaCount);
    return ntfs_write_runs(d->vol, d->alloc.runs, d->alloc.runCount, block * size, size, blk);
}

// Next entry of a node, NULL at the end (the last entry has no name). *bad is set if the node is damaged.
static NTFS_INDEX_ENTRY* ntfs_node_entry(BYTE* node, DWORD off, DWORD total, BOOL* bad)
{
    NTFS_INDEX_ENTRY* e = (NTFS_INDEX_ENTRY*)(node + off);
    if (off + sizeof(NTFS_INDEX_ENTRY) > total || e->entryLength < sizeof(NTFS_INDEX_ENTRY) ||
        (e->entryLength & 7) || off + e->entryLength > total)
    {
        *bad = TRUE;
        return NULL;
    }
    if (e->flags & 0x02) return NULL;
    const NTFS_FILENAME_ATTR* fn = (const NTFS_FILENAME_ATTR*)(e + 1);
    if (e->keyLength < 68 || sizeof(NTFS_INDEX_ENTRY) + e->keyLength > e->entryLength ||
        66 + (DWORD)fn->nameLength * 2 > e->keyLength)
    {
        *bad = TRUE;
        return NULL;
    }
    return e;
}

static BOOL ntfs_scan_node(NTFS_DIR* d, BYTE* node, DWORD off, DWORD total, NTFS_ENUM_CTX* ctx)
{
    BOOL bad = FALSE;
    NTFS_INDEX_ENTRY* e;
    for (; !ctx->found && (e = ntfs_node_entry(node, off, total, &bad)) != NULL; off += e->entryLength)
    {
        const NTFS_FILENAME_ATTR* fn = (const NTFS_FILENAME_ATTR*)(e + 1);
        QWORD mftNum = e->mftRef & 0x0000FFFFFFFFFFFFULL;
        if (fn->nameNamespace == 2 || fn->nameLength == 0 || mftNum < 16)
            continue;   // 8.3 alias, or a system file
        char name[VFS_MAX_NAME];
        ntfs_utf16_to_ascii(fn->name, fn->nameLength, name, sizeof(name));
        if ((d->dirMft == NTFS_MFT_ROOT && name[0] == '$') || (name[0] == '.' && name[1] == '\0'))
            continue;   // $Recycle.Bin and the like
        BOOL isDir = ((fn->flags & 0x10000000U) != 0);
        if (ctx->findName)
        {
            if (ntfs_stricmp(name, ctx->findName) == 0)
            {
                ctx->found = TRUE;
                ctx->foundMftNum = mftNum;
                ctx->foundIsDir = isDir;
            }
        }
        else if (ctx->count < ctx->maxEntries)
        {
            VFS_DIRENTRY* out = &ctx->entries[ctx->count++];
            MemSet(out, 0, sizeof(*out));
            MemCpy(out->name, name, strlen(name) + 1);
            out->isDir = isDir;
            out->mtime = VFS_FromNtTime(fn->modifyTime);
            if (!isDir)
                out->size = (fn->realSize > 0 || fn->allocSize == 0) ? fn->realSize
                            : ntfs_get_file_real_size(d->vol, mftNum, fn->realSize);
        }
        else
            return !bad;
    }
    return !bad;
}

// Follow the order of the index to a name. FALSE only means "not on this way", see ntfs_walk_dir.
static BOOL ntfs_find_sorted(NTFS_DIR* d, NTFS_ENUM_CTX* ctx)
{
    WORD wName[VFS_MAX_NAME];
    int nLen = ntfs_ascii_to_utf16(ctx->findName, wName, VFS_MAX_NAME);
    NTFS_INDEX_ROOT* ir = ntfs_dir_root(d);
    BYTE* node = (BYTE*)ir + 16;
    DWORD off = ir->entriesOffset, total = ir->totalSize;
    BYTE* blk = NULL;
    int depth;
    for (depth = 0; depth < 16 && !ctx->found; depth++)
    {
        BOOL bad = FALSE;
        NTFS_INDEX_ENTRY* e;
        int cmp = -1;
        for (; (e = ntfs_node_entry(node, off, total, &bad)) != NULL; off += e->entryLength)
        {
            const NTFS_FILENAME_ATTR* fn = (const NTFS_FILENAME_ATTR*)(e + 1);
            cmp = ntfs_cmp_utf16_ci(wName, nLen, fn->name, fn->nameLength);
            if (cmp <= 0) break;
        }
        if (bad) break;
        if (e && cmp == 0)
        {
            // Same rules as for the whole directory (system files, 8.3 aliases)
            DWORD len = e->entryLength;
            ntfs_scan_node(d, (BYTE*)e, 0, len, ctx);
            break;
        }
        e = (NTFS_INDEX_ENTRY*)(node + off);
        if (!(e->flags & 0x01)) break;
        QWORD vcn;
        MemCpy(&vcn, (BYTE*)e + e->entryLength - 8, 8);
        if (!blk) blk = (BYTE*)AllocateMemory(d->vol->indexBlockSize);
        if (!blk || !ntfs_dir_read_block(d, vcn * d->vcnSize / d->vol->indexBlockSize, blk)) break;
        node = blk + 24;
        off = ((NTFS_INDX_HEADER*)blk)->entriesOffset;
        total = ((NTFS_INDX_HEADER*)blk)->totalSize;
    }
    if (blk) FreeMemory(blk);
    return ctx->found;
}

static BOOL ntfs_walk_dir(NTFS_VOLUME* vol, QWORD dirMft, NTFS_ENUM_CTX* ctx)
{
    QWORD walkStart = GetTickCount();
    NTFS_DIR d;
    if (!ntfs_dir_open(vol, dirMft, &d))
        return FALSE;
    // Names that older versions put into the wrong block, and cut off names, are found by the full scan below
    if (ctx->findName && d.numBlocks > 1 && ntfs_find_sorted(&d, ctx))
    {
        ntfs_dir_close(&d);
        return TRUE;
    }
    NTFS_INDEX_ROOT* ir = ntfs_dir_root(&d);
    BOOL whole = ntfs_scan_node(&d, (BYTE*)ir + 16, ir->entriesOffset, ir->totalSize, ctx);

    if (d.numBlocks > 0 && !ctx->found)
    {
        // Blocks that are not in use still hold old entries, so the bitmap decides
        BYTE* bits = ntfs_dir_load_bitmap(&d);
        BYTE* blk = (BYTE*)AllocateMemory(vol->indexBlockSize);
        QWORD b;
        int errors = 0;
        if (!bits || !blk) whole = FALSE;
        for (b = 0; bits && blk && b < d.numBlocks && !ctx->found && errors < 4; b++)
        {
            if (!ctx->findName && ctx->count >= ctx->maxEntries) break;
            if (!(bits[b / 8] & (1U << (b & 7)))) continue;
            NTFS_INDX_HEADER* ih = (NTFS_INDX_HEADER*)blk;
            if (!ntfs_dir_read_block(&d, b, blk) ||
                !ntfs_scan_node(&d, blk + 24, ih->entriesOffset, ih->totalSize, ctx))
            {
                DebugLog_Write("NTFS", "WALK_BAD_BLOCK dirMft=%lu blk=%lu/%lu", dirMft, b, d.numBlocks);
                whole = FALSE;
                errors++;
            }
        }
        if (bits) FreeMemory(bits);
        if (blk) FreeMemory(blk);
    }
    if (!whole) vol->scanError = TRUE;

    QWORD walkDt = GetTickCount() - walkStart;
    if (walkDt >= 200)
    {
        DebugLog_Write("NTFS", "WALK_SLOW dirMft=%lu dt=%lums cnt=%d find=%s",
                       dirMft, walkDt, ctx->count, ctx->findName ? ctx->findName : "-");
    }
    ntfs_dir_close(&d);
    return TRUE;
}

static BOOL ntfs_resolve_path(NTFS_VOLUME* vol, const char* relPath, QWORD* outMft, BOOL* outIsDir)
{
    QWORD curMft = NTFS_MFT_ROOT;
    BOOL curIsDir = TRUE;

    const char* p = relPath;
    while (*p == '/' || *p == '\\') p++;
    if (*p == '\0')
    {
        *outMft = curMft;
        if (outIsDir) *outIsDir = TRUE;
        return TRUE;
    }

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

        NTFS_ENUM_CTX ctx;
        MemSet(&ctx, 0, sizeof(ctx));
        ctx.findName = comp;
        if (!ntfs_walk_dir(vol, curMft, &ctx) || !ctx.found)
        {
            return FALSE;
        }

        curMft = ctx.foundMftNum;
        curIsDir = ctx.foundIsDir;
        if (*p && !curIsDir)
            return FALSE;
    }

    *outMft = curMft;
    if (outIsDir) *outIsDir = curIsDir;
    return TRUE;
}

static BOOL ntfs_split_parent(NTFS_VOLUME* vol, const char* relPath, QWORD* outParentMft, char* outLeafName)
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
    if (len == 0)
        return FALSE;

    int lastSlash = -1, i;
    for (i = 0; i < len; i++)
    {
        if (clean[i] == '/' || clean[i] == '\\')
            lastSlash = i;
    }

    if (lastSlash < 0)
    {
        *outParentMft = NTFS_MFT_ROOT;
        MemCpy(outLeafName, clean, len + 1);
        return TRUE;
    }

    clean[lastSlash] = '\0';
    MemCpy(outLeafName, clean + lastSlash + 1, len - lastSlash);
    BOOL isDir = FALSE;
    if (!ntfs_resolve_path(vol, clean, outParentMft, &isDir) || !isDir)
        return FALSE;
    return TRUE;
}

int NTFS_ListDir(NTFS_VOLUME* vol, const char* relPath, VFS_DIRENTRY* entries, int maxEntries)
{
    QWORD dirMft = NTFS_MFT_ROOT;
    BOOL isDir = TRUE;
    if (!ntfs_resolve_path(vol, relPath, &dirMft, &isDir) || !isDir)
        return -1;

    NTFS_ENUM_CTX ctx;
    MemSet(&ctx, 0, sizeof(ctx));
    ctx.entries = entries;
    ctx.maxEntries = maxEntries;
    vol->scanError = FALSE;
    if (!ntfs_walk_dir(vol, dirMft, &ctx))
        return -1;
    return ctx.count;
}

BOOL NTFS_Stat(NTFS_VOLUME* vol, const char* relPath, VFS_DIRENTRY* out)
{
    QWORD mftNum = 0;
    BOOL isDir = FALSE;
    if (!ntfs_resolve_path(vol, relPath, &mftNum, &isDir))
        return FALSE;
    MemSet(out, 0, sizeof(*out));
    out->isDir = isDir;
    out->size = isDir ? 0 : ntfs_get_file_real_size(vol, mftNum, 0);
    BYTE* rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (rec && ntfs_read_mft_record(vol, mftNum, rec))
    {
        NTFS_ATTR_HEADER* a = ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_STD_INFO, TRUE);
        if (a) out->mtime = VFS_FromNtTime(((NTFS_STD_INFO*)((BYTE*)a + a->res.valueOffset))->modifyTime);
    }
    if (rec) FreeMemory(rec);
    return TRUE;
}

BOOL NTFS_ReadFileAt(NTFS_VOLUME* vol, const char* relPath, QWORD offset, void* buf, QWORD maxLen, QWORD* outRead)
{
    if (outRead) *outRead = 0;
    QWORD mftNum = 0;
    BOOL isDir = FALSE;
    if (!ntfs_resolve_path(vol, relPath, &mftNum, &isDir) || isDir)
        return FALSE;

    BYTE* rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!rec) return FALSE;
    NTFS_STREAM st;
    BOOL ok = ntfs_read_mft_record(vol, mftNum, rec) &&
              ntfs_open_stream(vol, mftNum, rec, NTFS_ATTR_DATA, 0, &st) == 1;
    if (ok)
    {
        // The bytes on the disk are not the contents of compressed, encrypted or cloud files.
        // Handing them out would make a copy look good although it is not.
        if ((st.flags & 0x40FF) || ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_REPARSE, TRUE))
        {
            DebugLog_Write("NTFS", "READ_UNSUPPORTED rel=%s flags=%x", relPath, st.flags);
            ok = FALSE;
        }
        else if (offset < st.realSize)
        {
            QWORD toRead = st.realSize - offset;
            if (toRead > maxLen) toRead = maxLen;
            ok = toRead == 0 || ntfs_stream_read(vol, &st, offset, toRead, (BYTE*)buf);
            if (ok && outRead) *outRead = toRead;
        }
        ntfs_close_stream(&st);
    }
    FreeMemory(rec);
    return ok;
}

BOOL NTFS_ReadFile(NTFS_VOLUME* vol, const char* relPath, void* buf, QWORD maxLen, QWORD* outRead)
{
    return NTFS_ReadFileAt(vol, relPath, 0, buf, maxLen, outRead);
}

// =============================================================================
// Directory index (B+ tree, sorted by name). Windows looks names up by following the order,
// so an entry in the wrong place cannot be found there.
// =============================================================================
static int ntfs_cmp_entries(const NTFS_INDEX_ENTRY* a, const NTFS_INDEX_ENTRY* b)
{
    const NTFS_FILENAME_ATTR* fa = (const NTFS_FILENAME_ATTR*)(a + 1);
    const NTFS_FILENAME_ATTR* fb = (const NTFS_FILENAME_ATTR*)(b + 1);
    int r = ntfs_cmp_utf16_ci(fa->name, fa->nameLength, fb->name, fb->nameLength);
    int i;
    for (i = 0; r == 0 && i < fa->nameLength; i++)
        if (fa->name[i] != fb->name[i]) r = (fa->name[i] < fb->name[i]) ? -1 : 1;
    return r;
}

static void ntfs_sort_entries(NTFS_INDEX_ENTRY** list, NTFS_INDEX_ENTRY** tmp, int count)
{
    int width;
    for (width = 1; width < count; width *= 2)
    {
        int lo;
        for (lo = 0; lo < count; lo += 2 * width)
        {
            int mid = (lo + width < count) ? lo + width : count;
            int hi = (lo + 2 * width < count) ? lo + 2 * width : count;
            int a = lo, b = mid, k = lo;
            while (a < mid || b < hi)
                tmp[k++] = (b >= hi || (a < mid && ntfs_cmp_entries(list[a], list[b]) <= 0)) ? list[a++] : list[b++];
        }
        MemCpy(list, tmp, count * (int)sizeof(*list));
    }
}

static DWORD ntfs_put_entry(BYTE* out, const NTFS_INDEX_ENTRY* e, BOOL hasChild, QWORD child)
{
    // e == NULL: the last entry of a node
    DWORD len = e ? (DWORD)((sizeof(NTFS_INDEX_ENTRY) + e->keyLength + 7) & ~7U) : (DWORD)sizeof(NTFS_INDEX_ENTRY);
    NTFS_INDEX_ENTRY* o = (NTFS_INDEX_ENTRY*)out;
    MemSet(out, 0, len);
    if (e) MemCpy(out, e, sizeof(NTFS_INDEX_ENTRY) + e->keyLength);
    o->flags = (e ? 0 : 0x02) | (hasChild ? 0x01 : 0);
    if (hasChild)
    {
        MemCpy(out + len, &child, 8);
        len += 8;
    }
    o->entryLength = (WORD)len;
    return len;
}

// Finish a node of the new tree
static void ntfs_close_node(NTFS_VOLUME* vol, BYTE* blk, DWORD off, QWORD vcn, BOOL inner)
{
    NTFS_INDX_HEADER* ih = (NTFS_INDX_HEADER*)blk;
    MemCpy(ih->magic, "INDX", 4);
    ih->usaOffset = 0x28;
    ih->usaCount = (WORD)(1 + vol->indexBlockSize / 512);
    ih->vcn = vcn;
    ih->entriesOffset = ((0x28 + ih->usaCount * 2 + 7) & ~7U) - 24;
    ih->totalSize = off - 24;
    ih->allocSize = vol->indexBlockSize - 24;
    ih->flags = inner ? 1 : 0;
    ntfs_apply_fixup_write(blk, vol->indexBlockSize, ih->usaOffset, ih->usaCount);
}

// Build the tree again from its sorted entries, without the entries of removeMft and with addEntry.
// It goes to new clusters and becomes valid with a single write of the directory's MFT record.
static BOOL ntfs_dir_rebuild(NTFS_DIR* d, QWORD removeMft, NTFS_INDEX_ENTRY* addEntry)
{
    NTFS_VOLUME* vol = d->vol;
    const DWORD size = vol->indexBlockSize, recSize = vol->mftRecordSize;
    NTFS_INDEX_ROOT* ir = ntfs_dir_root(d);
    if (!ir || size < 4096 || ntfs_find_attr(d->rec, recSize, NTFS_ATTR_LIST, TRUE))
    {
        DebugLog_Write("NTFS", "REBUILD_UNSUPPORTED dirMft=%lu", d->dirMft);
        return FALSE;
    }

    BOOL ok = FALSE;
    BYTE* arena = NULL;             // all old nodes
    BYTE* image = NULL;             // all new blocks
    BYTE* newRec = (BYTE*)AllocateMemory(recSize);
    BYTE* attr = (BYTE*)AllocateMemory(recSize);
    BYTE* bits = ntfs_dir_load_bitmap(d);
    NTFS_INDEX_ENTRY** list = NULL;
    NTFS_INDEX_ENTRY** seps = NULL;
    QWORD* child = NULL;
    NTFS_RUN newRuns[16];
    int newRunCount = 0, count = 0;
    QWORD b, used = 0, totalBytes = 0;
    if (!newRec || !attr || !bits) goto done;

    // 1. Collect all entries
    for (b = 0; b < d->numBlocks; b++)
        if (bits[b / 8] & (1U << (b & 7))) used++;
    QWORD cap = (used * size + recSize) / 80 + 2;
    arena = (BYTE*)AllocateMemory(used * size + 8);
    list = (NTFS_INDEX_ENTRY**)AllocateMemory(cap * sizeof(*list));
    seps = (NTFS_INDEX_ENTRY**)AllocateMemory(cap * sizeof(*seps));
    child = (QWORD*)AllocateMemory((cap + 1) * sizeof(*child));
    if (!arena || !list || !seps || !child) goto done;
    QWORD n = 0;
    for (b = 0; b <= d->numBlocks; b++)
    {
        BYTE* node;
        DWORD off, total;
        if (b == d->numBlocks)      // the root comes last
        {
            node = (BYTE*)ir + 16;
            off = ir->entriesOffset;
            total = ir->totalSize;
        }
        else
        {
            if (!(bits[b / 8] & (1U << (b & 7)))) continue;
            BYTE* blk = arena + n++ * size;
            if (!ntfs_dir_read_block(d, b, blk)) goto done;
            node = blk + 24;
            off = ((NTFS_INDX_HEADER*)blk)->entriesOffset;
            total = ((NTFS_INDX_HEADER*)blk)->totalSize;
        }
        BOOL bad = FALSE;
        NTFS_INDEX_ENTRY* e;
        for (; (e = ntfs_node_entry(node, off, total, &bad)) != NULL; off += e->entryLength)
        {
            if ((e->mftRef & 0x0000FFFFFFFFFFFFULL) == removeMft) continue;
            if ((QWORD)count + 1 >= cap) goto done;
            list[count++] = e;
        }
        if (bad) goto done;
    }
    if (addEntry) list[count++] = addEntry;
    ntfs_sort_entries(list, seps, count);
    int i;
    for (i = 0; i < count; i++)
        totalBytes += (sizeof(NTFS_INDEX_ENTRY) + list[i]->keyLength + 7) & ~7U;

    // 2. Few entries: all of them in $INDEX_ROOT
    MemCpy(newRec, d->rec, recSize);
    NTFS_ATTR_HEADER* a;
    if ((a = ntfs_find_attr_vcn(newRec, recSize, NTFS_ATTR_INDEX_ALLOC, 4, 0)) != NULL) ntfs_remove_attr(newRec, a);
    if ((a = ntfs_find_attr_vcn(newRec, recSize, NTFS_ATTR_BITMAP, 4, 0)) != NULL) ntfs_remove_attr(newRec, a);
    if ((a = ntfs_find_attr_vcn(newRec, recSize, NTFS_ATTR_INDEX_ROOT, 4, 0)) != NULL) ntfs_remove_attr(newRec, a);

    BYTE root[4096];
    NTFS_INDEX_ROOT* nr = (NTFS_INDEX_ROOT*)root;
    MemSet(root, 0, sizeof(*nr));
    nr->attrType = NTFS_ATTR_FILENAME;
    nr->collationRule = 1;
    nr->indexBlockSize = size;
    nr->clustersPerIndexBlock = (BYTE)(size / d->vcnSize);
    nr->entriesOffset = 16;
    DWORD off = sizeof(*nr);
    if (((NTFS_MFT_HEADER*)newRec)->usedSize + 32 + off + totalBytes + 16 <= recSize)
    {
        for (i = 0; i < count; i++) off += ntfs_put_entry(root + off, list[i], FALSE, 0);
        off += ntfs_put_entry(root + off, NULL, FALSE, 0);
    }
    else
    {
        // 3. Fill blocks from the leaves up. Between two blocks one entry moves up to the next level.
        const DWORD first = (0x28 + (1 + size / 512) * 2 + 7) & ~7U;
        const DWORD target = size * 3 / 4;
        QWORD maxBlocks = totalBytes / (size / 2) * 5 / 4 + 16, blocks = 0;
        image = (BYTE*)AllocateMemory(maxBlocks * size);
        if (!image) goto done;
        BOOL inner = FALSE;
        for (;;)
        {
            int sepCount = 0;
            QWORD levelStart = blocks;
            i = 0;
            do
            {
                if (blocks >= maxBlocks) goto done;
                BYTE* blk = image + blocks * size;
                MemSet(blk, 0, size);
                off = first;
                BOOL split = FALSE;
                DWORD start = off;
                while (i < count)
                {
                    DWORD len = ((sizeof(NTFS_INDEX_ENTRY) + list[i]->keyLength + 7) & ~7U) + (inner ? 8 : 0);
                    if (off > start && off + len > target && i < count - 1) { split = TRUE; break; }
                    if (off + len + 24 > size) goto done;
                    off += ntfs_put_entry(blk + off, list[i], inner, inner ? child[i] : 0);
                    i++;
                }
                off += ntfs_put_entry(blk + off, NULL, inner, inner ? child[i] : 0);
                ntfs_close_node(vol, blk, off, blocks * size / d->vcnSize, inner);
                blocks++;
                if (split) seps[sepCount++] = list[i++];
            } while (sepCount > 0 && (QWORD)sepCount == blocks - levelStart);
            // The next level: the entries that moved up, each with the block on its left
            for (i = 0; i <= sepCount; i++) child[i] = (levelStart + i) * size / d->vcnSize;
            for (i = 0; i < sepCount; i++) list[i] = seps[i];
            count = sepCount;
            inner = TRUE;
            if (sepCount == 0) break;
        }

        QWORD bytes = blocks * size;
        if (!ntfs_alloc_clusters(vol, (bytes + vol->clusterSize - 1) / vol->clusterSize, newRuns, &newRunCount, 16))
        {
            newRunCount = 0;
            goto done;
        }
        if (!ntfs_write_runs(vol, newRuns, newRunCount, 0, bytes, image)) goto done;

        DWORD len = ntfs_make_nonresident(vol, attr, recSize, NTFS_ATTR_INDEX_ALLOC, TRUE, newRuns, newRunCount, bytes);
        if (!ntfs_set_attr(vol, newRec, attr, len)) goto done;
        DWORD bmpLen = (DWORD)((blocks + 63) / 64) * 8;
        if (bmpLen > recSize) goto done;
        BYTE* bmp = image;          // written already
        MemSet(bmp, 0, bmpLen);
        for (b = 0; b < blocks; b++) bmp[b / 8] |= (BYTE)(1U << (b & 7));
        len = ntfs_make_resident(attr, recSize, NTFS_ATTR_BITMAP, TRUE, bmp, bmpLen);
        if (!ntfs_set_attr(vol, newRec, attr, len)) goto done;

        off = sizeof(*nr);
        off += ntfs_put_entry(root + off, NULL, TRUE, child[0]);
        nr->flags = 0x01;
    }

    nr->totalSize = nr->allocSize = off - 16;
    DWORD rootLen = ntfs_make_resident(attr, recSize, NTFS_ATTR_INDEX_ROOT, TRUE, root, off);
    if (!ntfs_set_attr(vol, newRec, attr, rootLen)) goto done;
    ok = ntfs_write_mft_record(vol, d->dirMft, newRec);
    if (ok)
    {
        ntfs_free_runs(vol, d->alloc.runs, d->alloc.runCount);
        MemCpy(d->rec, newRec, recSize);
    }

done:
    if (!ok && newRunCount) ntfs_free_runs(vol, newRuns, newRunCount);
    if (!ok) DebugLog_Write("NTFS", "REBUILD_FAIL dirMft=%lu entries=%d", d->dirMft, count);
    if (newRec) FreeMemory(newRec);
    if (attr) FreeMemory(attr);
    if (bits) FreeMemory(bits);
    if (arena) FreeMemory(arena);
    if (image) FreeMemory(image);
    if (list) FreeMemory(list);
    if (seps) FreeMemory(seps);
    if (child) FreeMemory(child);
    return ok;
}

// like: dates and attributes of an entry that moves, NULL for a new one
static BOOL ntfs_dir_insert_entry(NTFS_VOLUME* vol, QWORD dirMft, QWORD fileMftRef,
                                  const char* fileName, QWORD realSize, QWORD allocSize, BOOL isDir,
                                  const NTFS_FILENAME_ATTR* like)
{
    // The new entry
    BYTE newEnt[16 + 66 + VFS_MAX_NAME * 2 + 8];
    MemSet(newEnt, 0, sizeof(newEnt));
    NTFS_INDEX_ENTRY* ie = (NTFS_INDEX_ENTRY*)newEnt;
    NTFS_FILENAME_ATTR* fn = (NTFS_FILENAME_ATTR*)(newEnt + sizeof(NTFS_INDEX_ENTRY));
    WORD wName[VFS_MAX_NAME];
    int nLen = ntfs_ascii_to_utf16(fileName, wName, VFS_MAX_NAME - 1);
    DWORD keyLen = 66 + (DWORD)nLen * 2;
    DWORD entLen = (sizeof(NTFS_INDEX_ENTRY) + keyLen + 7) & ~7U;
    ie->mftRef = fileMftRef;
    ie->entryLength = (WORD)entLen;
    ie->keyLength = (WORD)keyLen;

    NTFS_DIR d;
    if (!ntfs_dir_open(vol, dirMft, &d))
        return FALSE;
    fn->parentRef = (dirMft & 0x0000FFFFFFFFFFFFULL) | ((QWORD)((NTFS_MFT_HEADER*)d.rec)->sequenceNumber << 48);
    fn->createTime = fn->modifyTime = fn->mftChangeTime = fn->accessTime = VFS_ToNtTime(VFS_Now());
    fn->allocSize = allocSize;
    fn->realSize = realSize;
    fn->flags = isDir ? 0x10000000U : 0x20U;
    if (like)
    {
        fn->createTime = like->createTime; fn->modifyTime = like->modifyTime; fn->accessTime = like->accessTime;
        fn->flags = like->flags; fn->reparse = like->reparse;
    }
    fn->nameLength = (BYTE)nLen;
    fn->nameNamespace = ntfs_is_dos_name(fileName) ? 3 : 1;
    MemCpy(fn->name, wName, nLen * 2);

    // Go down to the leaf where the name belongs
    NTFS_INDEX_ROOT* ir = ntfs_dir_root(&d);
    BYTE* blk = NULL;
    BYTE* node = (BYTE*)ir + 16;
    DWORD off = ir->entriesOffset, total = ir->totalSize;
    QWORD block = 0;
    BOOL ok = TRUE;
    int depth;
    for (depth = 0; ok && depth < 16; depth++)
    {
        BOOL bad = FALSE;
        NTFS_INDEX_ENTRY* e;
        while ((e = ntfs_node_entry(node, off, total, &bad)) != NULL && ntfs_cmp_entries(ie, e) > 0)
            off += e->entryLength;
        if (bad) { ok = FALSE; break; }
        e = (NTFS_INDEX_ENTRY*)(node + off);
        if (!(e->flags & 0x01)) break;
        QWORD vcn;
        MemCpy(&vcn, (BYTE*)e + e->entryLength - 8, 8);
        block = vcn * d.vcnSize / vol->indexBlockSize;
        if (!blk) blk = (BYTE*)AllocateMemory(vol->indexBlockSize);
        ok = blk && ntfs_dir_read_block(&d, block, blk);
        if (!ok) break;
        node = blk + 24;
        off = ((NTFS_INDX_HEADER*)blk)->entriesOffset;
        total = ((NTFS_INDX_HEADER*)blk)->totalSize;
    }
    if (depth >= 16) ok = FALSE;

    if (ok)
    {
        NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)d.rec;
        DWORD k;
        if (blk ? (24 + total + entLen <= vol->indexBlockSize) : (hdr->usedSize + entLen <= vol->mftRecordSize))
        {
            BYTE* base = blk ? node : d.rec;
            DWORD end = blk ? total : hdr->usedSize;
            DWORD at = (DWORD)(node + off - base);
            for (k = end - at; k > 0; k--) base[at + entLen + k - 1] = base[at + k - 1];
            MemCpy(base + at, newEnt, entLen);
            if (blk)
            {
                ((NTFS_INDX_HEADER*)blk)->totalSize += entLen;
                ok = ntfs_dir_write_block(&d, block, blk);
            }
            else
            {
                NTFS_ATTR_HEADER* a = ntfs_find_attr_vcn(d.rec, vol->mftRecordSize, NTFS_ATTR_INDEX_ROOT, 4, 0);
                a->length += entLen;
                a->res.valueLength += entLen;
                ir->totalSize += entLen;
                ir->allocSize += entLen;
                hdr->usedSize += entLen;
                ok = ntfs_write_mft_record(vol, dirMft, d.rec);
            }
        }
        else
            ok = ntfs_dir_rebuild(&d, ~0ULL, ie);
    }
    if (blk) FreeMemory(blk);
    ntfs_dir_close(&d);
    return ok;
}

// Remove all entries of a file from a directory (it can have a second one with its 8.3 name),
// or only update the sizes in them.
static BOOL ntfs_dir_update_or_remove(NTFS_VOLUME* vol, QWORD dirMft, QWORD fileMft,
                                      BOOL doRemove, QWORD newRealSize, QWORD newAllocSize)
{
    NTFS_DIR d;
    if (!ntfs_dir_open(vol, dirMft, &d))
        return FALSE;
    BYTE* bits = ntfs_dir_load_bitmap(&d);
    BYTE* blk = (BYTE*)AllocateMemory(vol->indexBlockSize);
    BOOL ok = bits && blk, rebuild = FALSE;
    int hits = 0;
    QWORD b;
    for (b = 0; ok && !rebuild && b <= d.numBlocks; b++)
    {
        BOOL isRoot = (b == 0);
        NTFS_INDEX_ROOT* ir = ntfs_dir_root(&d);
        NTFS_INDX_HEADER* ih = (NTFS_INDX_HEADER*)blk;
        if (!isRoot)
        {
            QWORD i = b - 1;
            if (!(bits[i / 8] & (1U << (i & 7)))) continue;
            if (!ntfs_dir_read_block(&d, i, blk)) { ok = FALSE; break; }
        }
        BYTE* node = isRoot ? (BYTE*)ir + 16 : blk + 24;
        DWORD off = isRoot ? ir->entriesOffset : ih->entriesOffset;
        BOOL bad = FALSE, dirty = FALSE;
        NTFS_INDEX_ENTRY* e;
        while ((e = ntfs_node_entry(node, off, isRoot ? ir->totalSize : ih->totalSize, &bad)) != NULL)
        {
            if ((e->mftRef & 0x0000FFFFFFFFFFFFULL) != fileMft) { off += e->entryLength; continue; }
            hits++;
            dirty = TRUE;
            if (!doRemove)
            {
                NTFS_FILENAME_ATTR* fn = (NTFS_FILENAME_ATTR*)(e + 1);
                fn->realSize = newRealSize;
                fn->allocSize = newAllocSize;
                fn->modifyTime = fn->mftChangeTime = VFS_ToNtTime(VFS_Now());
                off += e->entryLength;
                continue;
            }
            // An entry between two blocks cannot simply disappear
            if (e->flags & 0x01) { rebuild = TRUE; break; }
            DWORD len = e->entryLength, k;
            if (isRoot)
            {
                NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)d.rec;
                NTFS_ATTR_HEADER* a = ntfs_find_attr_vcn(d.rec, vol->mftRecordSize, NTFS_ATTR_INDEX_ROOT, 4, 0);
                for (k = (DWORD)((BYTE*)e - d.rec); k + len < hdr->usedSize; k++) d.rec[k] = d.rec[k + len];
                MemSet(d.rec + hdr->usedSize - len, 0, len);
                hdr->usedSize -= len;
                a->length -= len;
                a->res.valueLength -= len;
                ir->totalSize -= len;
                ir->allocSize -= len;
            }
            else
            {
                for (k = off; k + len < ih->totalSize; k++) node[k] = node[k + len];
                ih->totalSize -= len;
                // An index block without a name is not allowed
                if (((NTFS_INDEX_ENTRY*)(node + ih->entriesOffset))->flags & 0x02) { rebuild = TRUE; break; }
            }
        }
        if (bad) ok = FALSE;
        if (ok && dirty && !rebuild)
            ok = isRoot ? ntfs_write_mft_record(vol, dirMft, d.rec) : ntfs_dir_write_block(&d, b - 1, blk);
    }
    if (ok && rebuild) ok = ntfs_dir_rebuild(&d, fileMft, NULL);
    if (bits) FreeMemory(bits);
    if (blk) FreeMemory(blk);
    ntfs_dir_close(&d);
    return ok && hits > 0;
}

static BOOL ntfs_dir_is_empty(NTFS_VOLUME* vol, QWORD dirMft)
{
    NTFS_DIR d;
    if (!ntfs_dir_open(vol, dirMft, &d))
        return FALSE;
    BYTE* bits = ntfs_dir_load_bitmap(&d);
    BYTE* blk = (BYTE*)AllocateMemory(vol->indexBlockSize);
    BOOL bad = !bits || !blk, empty = TRUE;
    NTFS_INDEX_ROOT* ir = ntfs_dir_root(&d);
    if (ntfs_node_entry((BYTE*)ir + 16, ir->entriesOffset, ir->totalSize, &bad)) empty = FALSE;
    QWORD b;
    for (b = 0; empty && !bad && b < d.numBlocks; b++)
    {
        if (!(bits[b / 8] & (1U << (b & 7)))) continue;
        NTFS_INDX_HEADER* ih = (NTFS_INDX_HEADER*)blk;
        if (!ntfs_dir_read_block(&d, b, blk)) bad = TRUE;
        else if (ntfs_node_entry(blk + 24, ih->entriesOffset, ih->totalSize, &bad)) empty = FALSE;
    }
    if (bits) FreeMemory(bits);
    if (blk) FreeMemory(blk);
    ntfs_dir_close(&d);
    return empty && !bad;
}

// =============================================================================
// NTFS Write / Create / Delete
// =============================================================================
static BOOL ntfs_name_allowed(const char* name)
{
    if (name[0] == '\0' || (name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0')))) return FALSE;
    for (; *name; name++)
        if ((BYTE)*name < 0x20 || *name == '"' || *name == '*' || *name == ':' || *name == '<' ||
            *name == '>' || *name == '?' || *name == '|')
            return FALSE;
    return TRUE;
}

// A new MFT record with $STANDARD_INFORMATION and $FILE_NAME
static void ntfs_build_record(NTFS_VOLUME* vol, QWORD mftNum, WORD seqNum, QWORD parentRef, const char* name,
                              BOOL isDir, QWORD realSize, QWORD allocSize, BYTE* rec)
{
    MemSet(rec, 0, vol->mftRecordSize);
    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)rec;
    MemCpy(hdr->magic, "FILE", 4);
    hdr->usaOffset = 0x30;
    hdr->usaCount = (WORD)(1 + vol->mftRecordSize / 512);
    hdr->sequenceNumber = (seqNum == 0) ? 1 : seqNum;
    hdr->hardLinkCount = 1;
    hdr->firstAttrOffset = (WORD)((0x30 + hdr->usaCount * 2 + 7) & ~7);
    hdr->flags = isDir ? 0x0003 : 0x0001;
    hdr->allocSize = vol->mftRecordSize;
    hdr->mftRecordNumber = (DWORD)mftNum;
    *(WORD*)(rec + hdr->usaOffset) = 1;
    *(DWORD*)(rec + hdr->firstAttrOffset) = NTFS_ATTR_END;
    hdr->usedSize = hdr->firstAttrOffset + 8;

    BYTE value[66 + VFS_MAX_NAME * 2];
    BYTE attr[32 + sizeof(value) + 8];
    NTFS_STD_INFO si;
    MemSet(&si, 0, sizeof(si));
    si.createTime = si.modifyTime = si.mftChangeTime = si.accessTime = VFS_ToNtTime(VFS_Now());
    si.fileAttrs = isDir ? 0 : 0x20; // ARCHIVE
    DWORD len = ntfs_make_resident(attr, sizeof(attr), NTFS_ATTR_STD_INFO, FALSE, &si, sizeof(si));
    ntfs_set_attr(vol, rec, attr, len);

    NTFS_FILENAME_ATTR* fn = (NTFS_FILENAME_ATTR*)value;
    WORD wName[VFS_MAX_NAME];
    int nLen = ntfs_ascii_to_utf16(name, wName, VFS_MAX_NAME - 1);
    MemSet(value, 0, sizeof(value));
    fn->parentRef = parentRef;
    fn->createTime = fn->modifyTime = fn->mftChangeTime = fn->accessTime = VFS_ToNtTime(VFS_Now());
    fn->allocSize = allocSize;
    fn->realSize = realSize;
    fn->flags = isDir ? 0x10000000U : 0x20;
    fn->nameLength = (BYTE)nLen;
    fn->nameNamespace = ntfs_is_dos_name(name) ? 3 : 1;
    MemCpy(fn->name, wName, nLen * 2);
    len = ntfs_make_resident(attr, sizeof(attr), NTFS_ATTR_FILENAME, FALSE, value, 66 + (DWORD)nLen * 2);
    ((NTFS_ATTR_HEADER*)attr)->res.indexedFlag = 1;
    ntfs_set_attr(vol, rec, attr, len);
}

// Free an MFT record, the records that belong to it and all their clusters
static void ntfs_release_record(NTFS_VOLUME* vol, QWORD mftNum, BYTE* rec, BOOL withList)
{
    BYTE* list = NULL;
    DWORD listLen = 0;
    if (withList) ntfs_load_attr_list(vol, rec, &list, &listLen);

    // First the record: its clusters are free only when nothing points to them any more
    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)rec;
    hdr->flags = 0;
    if (++hdr->sequenceNumber == 0) hdr->sequenceNumber = 1;
    if (!ntfs_write_mft_record(vol, mftNum, rec))
    {
        if (list) FreeMemory(list);
        return;
    }
    DWORD off = hdr->firstAttrOffset;
    while (off + 24 <= vol->mftRecordSize)
    {
        NTFS_ATTR_HEADER* a = (NTFS_ATTR_HEADER*)(rec + off);
        if (a->type == NTFS_ATTR_END || a->length < 24 || off + a->length > vol->mftRecordSize) break;
        if (a->nonResident)
        {
            NTFS_STREAM st;
            MemSet(&st, 0, sizeof(st));
            if (ntfs_stream_add(&st, a)) ntfs_free_runs(vol, st.runs, st.runCount);
            ntfs_close_stream(&st);
        }
        off += a->length;
    }
    ntfs_mft_bitmap_free(vol, mftNum);

    if (list)
    {
        DWORD pos = 0;
        const NTFS_LIST_ENTRY* e;
        while ((e = ntfs_next_list_entry(list, listLen, &pos)) != NULL)
        {
            QWORD num = e->mftRef & 0x0000FFFFFFFFFFFFULL;
            if (num == mftNum || num < NTFS_MFT_FIRST_USER || !ntfs_read_mft_record(vol, num, rec)) continue;
            if ((hdr->flags & 0x01) && (hdr->baseRecord & 0x0000FFFFFFFFFFFFULL) == mftNum)
                ntfs_release_record(vol, num, rec, FALSE);
        }
        FreeMemory(list);
    }
}

// Names of a file, not counting the 8.3 aliases
static int ntfs_count_links(NTFS_VOLUME* vol, BYTE* rec)
{
    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)rec;
    DWORD off = hdr->firstAttrOffset;
    int aliases = 0;
    while (off + 24 <= vol->mftRecordSize)
    {
        NTFS_ATTR_HEADER* a = (NTFS_ATTR_HEADER*)(rec + off);
        if (a->type == NTFS_ATTR_END || a->length < 24 || off + a->length > vol->mftRecordSize) break;
        if (a->type == NTFS_ATTR_FILENAME &&
            ((NTFS_FILENAME_ATTR*)((BYTE*)a + a->res.valueOffset))->nameNamespace == 2) aliases++;
        off += a->length;
    }
    return hdr->hardLinkCount - aliases;
}

static BOOL ntfs_read_parent(NTFS_VOLUME* vol, const char* relPath, QWORD* parentMft, QWORD* parentRef, char* leaf, BYTE* rec)
{
    if (!ntfs_split_parent(vol, relPath, parentMft, leaf) || !ntfs_read_mft_record(vol, *parentMft, rec))
        return FALSE;
    *parentRef = (*parentMft & 0x0000FFFFFFFFFFFFULL) | ((QWORD)((NTFS_MFT_HEADER*)rec)->sequenceNumber << 48);
    return TRUE;
}

// Take a new MFT record. A record that was in use before keeps counting its sequence number.
static BOOL ntfs_new_record(NTFS_VOLUME* vol, QWORD* mftNum, WORD* seqNum, BYTE* rec)
{
    if (!ntfs_mft_bitmap_alloc(vol, mftNum))
        return FALSE;
    *seqNum = 1;
    if (ntfs_read_mft_record(vol, *mftNum, rec))
    {
        NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)rec;
        if (hdr->flags & 0x01)
        {
            // In use, although the bitmap says it is free: damaged volume, leave it alone
            DebugLog_Write("NTFS", "MFT_IN_USE mft=%lu", *mftNum);
            return FALSE;
        }
        if (hdr->sequenceNumber) *seqNum = hdr->sequenceNumber;
    }
    return TRUE;
}

// Reserve clusters, write the data in pieces, then publish the file in its directory.
// An existing file stays untouched until the new data is completely on the disk.
#define NTFS_RESIDENT_MAX 400

static BOOL ntfs_job_alloc(NTFS_VOLUME* vol, VFS_WRITE_JOB* job)
{
    NTFS_RUN* runs = (NTFS_RUN*)AllocateMemory(sizeof(NTFS_RUN) * NTFS_MAX_RUNS);
    int count = 0;
    if (!runs) return FALSE;
    if (!ntfs_alloc_clusters(vol, (job->len + vol->clusterSize - 1) / vol->clusterSize, runs, &count, NTFS_MAX_RUNS))
    {
        FreeMemory(runs);
        return FALSE;
    }
    job->map = runs;
    job->count = (DWORD)count;
    return TRUE;
}

BOOL NTFS_WriteBegin(NTFS_VOLUME* vol, QWORD len, VFS_WRITE_JOB* job)
{
    MemSet(job, 0, sizeof(*job));
    job->len = len;
    if (len == 0) return TRUE;
    if (len > NTFS_RESIDENT_MAX) return ntfs_job_alloc(vol, job);
    job->map = AllocateMemory(NTFS_RESIDENT_MAX);   // count stays 0: the data itself
    return job->map != NULL;
}

// Fill the job with the runs of an existing plain file, to write into it. The record is read again every time.
BOOL NTFS_UpdateBegin(NTFS_VOLUME* vol, const char* relPath, VFS_WRITE_JOB* job)
{
    if (job->map) FreeMemory(job->map);
    MemSet(job, 0, sizeof(*job));
    QWORD mftNum = 0;
    BOOL isDir = FALSE;
    if (!ntfs_resolve_path(vol, relPath, &mftNum, &isDir) || isDir || mftNum < NTFS_MFT_FIRST_USER)
        return FALSE;
    BYTE* rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!rec) return FALSE;
    NTFS_STREAM st;
    BOOL ok = ntfs_read_mft_record(vol, mftNum, rec) &&
              ntfs_open_stream(vol, mftNum, rec, NTFS_ATTR_DATA, 0, &st) == 1;
    if (ok)
    {
        QWORD clusters = 0;
        int i;
        ok = st.runs && st.runCount > 0 && st.flags == 0 && st.realSize > 0 && st.initSize == st.realSize &&
             !ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_REPARSE, TRUE);
        for (i = 0; ok && i < st.runCount; i++)
        {
            if (st.runs[i].lcn == 0) ok = FALSE;    // a hole (cluster 0 is the boot sector)
            clusters += st.runs[i].length;
        }
        if (ok && clusters * vol->clusterSize >= st.realSize && (job->map = AllocateMemory((QWORD)st.runCount * sizeof(NTFS_RUN))) != NULL)
        {
            MemCpy(job->map, st.runs, st.runCount * (int)sizeof(NTFS_RUN));
            job->count = (DWORD)st.runCount;
            job->len = st.realSize;
        }
        else ok = FALSE;
        ntfs_close_stream(&st);
    }
    FreeMemory(rec);
    return ok;
}

BOOL NTFS_WriteChunk(NTFS_VOLUME* vol, const VFS_WRITE_JOB* job, QWORD offset, const void* buf, QWORD len)
{
    if (offset + len > job->len) return FALSE;
    if (job->count == 0)
    {
        MemCpy((BYTE*)job->map + offset, buf, (int)len);
        return TRUE;
    }
    return ntfs_write_runs(vol, (NTFS_RUN*)job->map, (int)job->count, offset, len, buf);
}

void NTFS_WriteAbort(NTFS_VOLUME* vol, VFS_WRITE_JOB* job)
{
    if (job->map)
    {
        if (job->count) ntfs_free_runs(vol, (NTFS_RUN*)job->map, (int)job->count);
        FreeMemory(job->map);
    }
    job->map = NULL;
    job->count = 0;
}

// Put the new $DATA into the record. Small data moves to clusters if the record has no room for it.
static BOOL ntfs_set_job_data(NTFS_VOLUME* vol, VFS_WRITE_JOB* job, BYTE* rec, BYTE* attr)
{
    BYTE* save = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!save) return FALSE;
    MemCpy(save, rec, vol->mftRecordSize);
    BOOL ok = FALSE;
    if (job->count == 0)
    {
        DWORD len = ntfs_make_resident(attr, vol->mftRecordSize, NTFS_ATTR_DATA, FALSE, job->map, (DWORD)job->len);
        ok = ntfs_set_attr(vol, rec, attr, len);
        if (!ok && job->len)
        {
            void* small = job->map;
            MemCpy(rec, save, vol->mftRecordSize);
            if (ntfs_job_alloc(vol, job))
            {
                ok = ntfs_write_runs(vol, (NTFS_RUN*)job->map, (int)job->count, 0, job->len, small);
                FreeMemory(small);
                if (ok)
                {
                    len = ntfs_make_nonresident(vol, attr, vol->mftRecordSize, NTFS_ATTR_DATA, FALSE,
                                                (NTFS_RUN*)job->map, (int)job->count, job->len);
                    ok = ntfs_set_attr(vol, rec, attr, len);
                }
            }
        }
    }
    else
    {
        DWORD len = ntfs_make_nonresident(vol, attr, vol->mftRecordSize, NTFS_ATTR_DATA, FALSE,
                                          (NTFS_RUN*)job->map, (int)job->count, job->len);
        ok = ntfs_set_attr(vol, rec, attr, len);
    }
    FreeMemory(save);
    return ok;
}

static QWORD ntfs_job_alloc_size(NTFS_VOLUME* vol, const VFS_WRITE_JOB* job)
{
    if (job->count == 0) return (job->len + 7) & ~7ULL;
    return (job->len + vol->clusterSize - 1) / vol->clusterSize * vol->clusterSize;
}

BOOL NTFS_WriteCommit(NTFS_VOLUME* vol, const char* relPath, VFS_WRITE_JOB* job)
{
    QWORD parentMft, parentRef, targetMft = 0;
    char leaf[VFS_MAX_NAME];
    BYTE* rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    BYTE* attr = (BYTE*)AllocateMemory(vol->mftRecordSize);
    BOOL isDir = FALSE, ok = FALSE;
    if (!rec || !attr || !ntfs_read_parent(vol, relPath, &parentMft, &parentRef, leaf, rec) || !ntfs_name_allowed(leaf))
        goto done;

    if (ntfs_resolve_path(vol, relPath, &targetMft, &isDir))
    {
        if (isDir || targetMft < NTFS_MFT_FIRST_USER || !ntfs_read_mft_record(vol, targetMft, rec)) goto done;
        NTFS_ATTR_HEADER* old = ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_DATA, TRUE);
        if (ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_REPARSE, TRUE) || (old && (old->flags & 0x4000)))
            goto done;      // cloud or encrypted file
        if (!ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_LIST, TRUE))
        {
            // Replace only $DATA. Names, permissions and other streams of the file stay.
            NTFS_STREAM oldData;
            MemSet(&oldData, 0, sizeof(oldData));
            if (old && !ntfs_stream_add(&oldData, old)) goto done;
            ok = ntfs_set_job_data(vol, job, rec, attr);
            if (ok)
            {
                NTFS_ATTR_HEADER* a = ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_STD_INFO, TRUE);
                if (a)
                {
                    NTFS_STD_INFO* si = (NTFS_STD_INFO*)((BYTE*)a + a->res.valueOffset);
                    si->fileAttrs &= ~(0x200U | 0x800U);
                    si->modifyTime = si->mftChangeTime = VFS_ToNtTime(VFS_Now());
                }
                ok = ntfs_write_mft_record(vol, targetMft, rec);
            }
            if (ok)
            {
                if (oldData.runs) ntfs_free_runs(vol, oldData.runs, oldData.runCount);
                ntfs_dir_update_or_remove(vol, parentMft, targetMft, FALSE, job->len, ntfs_job_alloc_size(vol, job));
            }
            ntfs_close_stream(&oldData);
            goto done;
        }
        // A file in many pieces: the data is safe on the disk, so replace the file
        if (!NTFS_DeleteFile(vol, relPath)) goto done;
    }

    WORD seqNum;
    if (!ntfs_new_record(vol, &targetMft, &seqNum, rec)) goto done;
    ntfs_build_record(vol, targetMft, seqNum, parentRef, leaf, FALSE, job->len, ntfs_job_alloc_size(vol, job), rec);
    ok = ntfs_set_job_data(vol, job, rec, attr) && ntfs_write_mft_record(vol, targetMft, rec);
    if (ok && !ntfs_dir_insert_entry(vol, parentMft, targetMft | ((QWORD)seqNum << 48), leaf,
                                     job->len, ntfs_job_alloc_size(vol, job), FALSE, NULL))
    {
        ((NTFS_MFT_HEADER*)rec)->flags = 0;
        ntfs_write_mft_record(vol, targetMft, rec);
        ok = FALSE;
    }
    if (!ok) ntfs_mft_bitmap_free(vol, targetMft);

done:
    if (rec) FreeMemory(rec);
    if (attr) FreeMemory(attr);
    if (ok)
    {
        if (job->map) FreeMemory(job->map);
        job->map = NULL;
        job->count = 0;
    }
    return ok;
}

BOOL NTFS_WriteFile(NTFS_VOLUME* vol, const char* relPath, const void* buf, QWORD len)
{
    VFS_WRITE_JOB job;
    if (!NTFS_WriteBegin(vol, len, &job))
        return FALSE;
    if ((len == 0 || NTFS_WriteChunk(vol, &job, 0, buf, len)) && NTFS_WriteCommit(vol, relPath, &job))
        return TRUE;
    NTFS_WriteAbort(vol, &job);
    return FALSE;
}

BOOL NTFS_DeleteFile(NTFS_VOLUME* vol, const char* relPath)
{
    QWORD parentMft = NTFS_MFT_ROOT, targetMft = 0;
    char leaf[VFS_MAX_NAME];
    BOOL isDir = FALSE;
    if (!ntfs_split_parent(vol, relPath, &parentMft, leaf) ||
        !ntfs_resolve_path(vol, relPath, &targetMft, &isDir) || isDir || targetMft < NTFS_MFT_FIRST_USER)
        return FALSE;

    BYTE* rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!rec) return FALSE;
    BOOL ok = ntfs_read_mft_record(vol, targetMft, rec);
    if (ok && ntfs_count_links(vol, rec) > 1)
    {
        // Another directory still shows this file
        DebugLog_Write("NTFS", "DELETE_HARDLINK rel=%s links=%d", relPath, ((NTFS_MFT_HEADER*)rec)->hardLinkCount);
        ok = FALSE;
    }
    if (ok) ok = ntfs_dir_update_or_remove(vol, parentMft, targetMft, TRUE, 0, 0);
    if (ok) ntfs_release_record(vol, targetMft, rec, TRUE);
    FreeMemory(rec);
    return ok;
}

BOOL NTFS_CreateDir(NTFS_VOLUME* vol, const char* relPath)
{
    QWORD existMft = 0;
    BOOL existIsDir = FALSE;
    if (ntfs_resolve_path(vol, relPath, &existMft, &existIsDir))
        return existIsDir; // Already exists: OK if dir, fail if file

    QWORD parentMft, parentRef, newMft = 0;
    WORD seqNum;
    char leaf[VFS_MAX_NAME];
    BYTE* rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!rec) return FALSE;
    if (!ntfs_read_parent(vol, relPath, &parentMft, &parentRef, leaf, rec) || !ntfs_name_allowed(leaf) ||
        !ntfs_new_record(vol, &newMft, &seqNum, rec))
    {
        FreeMemory(rec);
        return FALSE;
    }

    // Empty $INDEX_ROOT "$I30"
    BYTE value[sizeof(NTFS_INDEX_ROOT) + sizeof(NTFS_INDEX_ENTRY)];
    BYTE attr[32 + sizeof(value) + 8];
    NTFS_INDEX_ROOT* ir = (NTFS_INDEX_ROOT*)value;
    MemSet(value, 0, sizeof(value));
    ir->attrType = NTFS_ATTR_FILENAME;
    ir->collationRule = 1;
    ir->indexBlockSize = vol->indexBlockSize;
    ir->clustersPerIndexBlock = (BYTE)(vol->indexBlockSize /
                                       ((vol->clusterSize <= vol->indexBlockSize) ? vol->clusterSize : 512));
    ir->entriesOffset = 16;
    ir->totalSize = ir->allocSize = 16 + ntfs_put_entry(value + sizeof(*ir), NULL, FALSE, 0);

    ntfs_build_record(vol, newMft, seqNum, parentRef, leaf, TRUE, 0, 0, rec);
    DWORD len = ntfs_make_resident(attr, sizeof(attr), NTFS_ATTR_INDEX_ROOT, TRUE, value, sizeof(value));
    BOOL ok = ntfs_set_attr(vol, rec, attr, len) && ntfs_write_mft_record(vol, newMft, rec);
    if (ok && !ntfs_dir_insert_entry(vol, parentMft, newMft | ((QWORD)seqNum << 48), leaf, 0, 0, TRUE, NULL))
    {
        ((NTFS_MFT_HEADER*)rec)->flags = 0;
        ntfs_write_mft_record(vol, newMft, rec);
        ok = FALSE;
    }
    if (!ok) ntfs_mft_bitmap_free(vol, newMft);
    FreeMemory(rec);
    return ok;
}

// Only an empty directory can be deleted. Otherwise its files would stay behind without a name.
BOOL NTFS_DeleteDir(NTFS_VOLUME* vol, const char* relPath)
{
    QWORD parentMft = NTFS_MFT_ROOT, targetMft = 0;
    char leaf[VFS_MAX_NAME];
    BOOL isDir = FALSE;
    if (!ntfs_split_parent(vol, relPath, &parentMft, leaf) ||
        !ntfs_resolve_path(vol, relPath, &targetMft, &isDir) || !isDir || targetMft < NTFS_MFT_FIRST_USER)
        return FALSE;

    BYTE* rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!rec) return FALSE;
    BOOL ok = ntfs_read_mft_record(vol, targetMft, rec) && ntfs_dir_is_empty(vol, targetMft) &&
              ntfs_dir_update_or_remove(vol, parentMft, targetMft, TRUE, 0, 0);
    if (ok) ntfs_release_record(vol, targetMft, rec, TRUE);
    FreeMemory(rec);
    return ok;
}

// Is dirMft the directory inner, or somewhere below it?
static BOOL ntfs_is_below(NTFS_VOLUME* vol, QWORD dirMft, QWORD inner, BYTE* rec)
{
    int depth;
    for (depth = 0; depth < 64; depth++)
    {
        if (dirMft == inner) return TRUE;
        if (dirMft == NTFS_MFT_ROOT) return FALSE;
        if (!ntfs_read_mft_record(vol, dirMft, rec)) return TRUE;
        NTFS_ATTR_HEADER* a = ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_FILENAME, TRUE);
        if (!a || a->nonResident) return TRUE;
        dirMft = ((NTFS_FILENAME_ATTR*)((BYTE*)a + a->res.valueOffset))->parentRef & 0x0000FFFFFFFFFFFFULL;
    }
    return TRUE;
}

// Give a file or directory another name or another parent
BOOL NTFS_Rename(NTFS_VOLUME* vol, const char* oldPath, const char* newPath)
{
    QWORD oldParent, newParent, parentRef, target = 0, other = 0, realSize = 0, allocSize = 0;
    char oldLeaf[VFS_MAX_NAME], newLeaf[VFS_MAX_NAME];
    BOOL isDir = FALSE, otherDir, ok = FALSE;
    const DWORD recSize = vol->mftRecordSize;
    BYTE* rec = (BYTE*)AllocateMemory(recSize);
    BYTE* save = (BYTE*)AllocateMemory(recSize);
    if (!rec || !save) goto done;
    if (!ntfs_split_parent(vol, oldPath, &oldParent, oldLeaf) || !ntfs_resolve_path(vol, oldPath, &target, &isDir) ||
        target < NTFS_MFT_FIRST_USER || !ntfs_read_parent(vol, newPath, &newParent, &parentRef, newLeaf, rec) || !ntfs_name_allowed(newLeaf))
        goto done;
    if (ntfs_resolve_path(vol, newPath, &other, &otherDir) && other != target) goto done;
    if (isDir && ntfs_is_below(vol, newParent, target, rec)) goto done;

    // Only plain cases. Everything else is copied by the caller.
    if (!ntfs_read_mft_record(vol, target, rec) || ntfs_count_links(vol, rec) > 1 ||
        ntfs_find_attr(rec, recSize, NTFS_ATTR_LIST, TRUE) || ntfs_find_attr(rec, recSize, NTFS_ATTR_REPARSE, TRUE))
        goto done;
    MemCpy(save, rec, recSize);
    NTFS_ATTR_HEADER* a = ntfs_find_attr(save, recSize, NTFS_ATTR_FILENAME, TRUE);
    if (!a || a->nonResident) goto done;
    NTFS_FILENAME_ATTR like = *(NTFS_FILENAME_ATTR*)((BYTE*)a + a->res.valueOffset);
    if ((a = ntfs_find_attr(save, recSize, NTFS_ATTR_STD_INFO, TRUE)) != NULL && !a->nonResident)
    {
        const NTFS_STD_INFO* si = (const NTFS_STD_INFO*)((BYTE*)a + a->res.valueOffset);
        like.createTime = si->createTime; like.modifyTime = si->modifyTime; like.accessTime = si->accessTime;
        like.flags = (like.flags & 0x30000000U) | (si->fileAttrs & 0x0000FFFFU);
    }
    if (isDir) like.flags |= 0x10000000U;
    else if ((a = ntfs_find_attr(save, recSize, NTFS_ATTR_DATA, TRUE)) != NULL)
    {
        realSize = a->nonResident ? a->nonRes.realSize : a->res.valueLength;
        allocSize = a->nonResident ? a->nonRes.allocSize : (realSize + 7) & ~7ULL;
    }

    // The record with its new name
    BYTE value[66 + VFS_MAX_NAME * 2];
    BYTE attr[32 + sizeof(value) + 8];
    NTFS_FILENAME_ATTR* fn = (NTFS_FILENAME_ATTR*)value;
    WORD wName[VFS_MAX_NAME];
    int nLen = ntfs_ascii_to_utf16(newLeaf, wName, VFS_MAX_NAME - 1);
    MemSet(value, 0, sizeof(value));
    *fn = like;
    fn->parentRef = parentRef;
    fn->allocSize = allocSize;
    fn->realSize = realSize;
    fn->nameLength = (BYTE)nLen;
    fn->nameNamespace = ntfs_is_dos_name(newLeaf) ? 3 : 1;
    MemCpy(fn->name, wName, nLen * 2);
    while ((a = ntfs_find_attr(rec, recSize, NTFS_ATTR_FILENAME, TRUE)) != NULL) ntfs_remove_attr(rec, a);
    DWORD len = ntfs_make_resident(attr, sizeof(attr), NTFS_ATTR_FILENAME, FALSE, value, 66 + (DWORD)nLen * 2);
    ((NTFS_ATTR_HEADER*)attr)->res.indexedFlag = 1;
    if (!ntfs_set_attr(vol, rec, attr, len)) goto done;
    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)rec;
    hdr->hardLinkCount = 1;
    const QWORD ref = target | ((QWORD)hdr->sequenceNumber << 48);

    if (oldParent == newParent)
    {
        // The old entry is found by its number, so it has to go first
        if (!ntfs_dir_update_or_remove(vol, oldParent, target, TRUE, 0, 0)) goto done;
        ok = ntfs_dir_insert_entry(vol, newParent, ref, newLeaf, realSize, allocSize, isDir, &like);
        if (ok && !ntfs_write_mft_record(vol, target, rec))
        {
            ntfs_dir_update_or_remove(vol, newParent, target, TRUE, 0, 0);
            ok = FALSE;
        }
        if (!ok) ntfs_dir_insert_entry(vol, oldParent, ref, oldLeaf, realSize, allocSize, isDir, &like);
    }
    else
    {
        if (!ntfs_dir_insert_entry(vol, newParent, ref, newLeaf, realSize, allocSize, isDir, &like)) goto done;
        ok = ntfs_write_mft_record(vol, target, rec);
        if (ok && !ntfs_dir_update_or_remove(vol, oldParent, target, TRUE, 0, 0))
        {
            ntfs_write_mft_record(vol, target, save);
            ok = FALSE;
        }
        if (!ok) ntfs_dir_update_or_remove(vol, newParent, target, TRUE, 0, 0);
    }

done:
    if (rec) FreeMemory(rec);
    if (save) FreeMemory(save);
    return ok;
}
