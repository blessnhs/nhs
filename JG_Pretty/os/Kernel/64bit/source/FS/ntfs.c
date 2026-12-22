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
#define NTFS_ATTR_FILENAME      0x30
#define NTFS_ATTR_VOLUME_NAME   0x60
#define NTFS_ATTR_DATA          0x80
#define NTFS_ATTR_INDEX_ROOT    0x90
#define NTFS_ATTR_INDEX_ALLOC   0xA0
#define NTFS_ATTR_BITMAP        0xB0
#define NTFS_ATTR_END           0xFFFFFFFF

#define NTFS_MFT_MFT            0
#define NTFS_MFT_VOLUME         3
#define NTFS_MFT_ROOT           5
#define NTFS_MFT_BITMAP         6
#define NTFS_MFT_FIRST_USER     24

// Default Windows FILETIME (~2026-01-01)
#define NTFS_DEFAULT_FILETIME   0x01DC7B0000000000ULL

// =============================================================================
// String helpers (UTF-16LE <-> ASCII, case-insensitive comparison)
// =============================================================================
static char ntfs_toupper(char c)
{
    if (c >= 'a' && c <= 'z') return (char)(c - 'a' + 'A');
    return c;
}

static WORD ntfs_upcase_w(WORD w)
{
    if (w >= 'a' && w <= 'z') return (WORD)(w - 'a' + 'A');
    return w;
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

    QWORD i;
    for (i = 0; i < count; i++)
    {
        QWORD bitIdx = startLCN + i;
        QWORD byteIdx = (bitIdx / 8) - firstByte;
        BYTE mask = (BYTE)(1U << (bitIdx & 7));
        if (used) tmp[byteIdx] |= mask;
        else      tmp[byteIdx] &= (BYTE)~mask;
    }

    BOOL ok = ntfs_write_runs(vol, vol->bmpRuns, vol->bmpRunCount, firstByte, span, tmp);
    FreeMemory(tmp);
    return ok;
}

static BOOL ntfs_alloc_clusters(NTFS_VOLUME* vol, QWORD needed, NTFS_RUN* outRuns, int* outRunCount, int maxRuns)
{
    if (needed == 0 || vol->bmpRunCount == 0)
        return FALSE;

    // Scan $Bitmap in 4KB chunks starting from cluster 32 (avoid boot/MFT area)
    DWORD chunkSize = 4096;
    BYTE* buf = (BYTE*)AllocateMemory(chunkSize);
    if (!buf)
        return FALSE;

    QWORD totalBytes = (vol->totalClusters + 7) / 8;
    if (totalBytes > vol->bmpSizeBytes)
        totalBytes = vol->bmpSizeBytes;

    int runCount = 0;
    QWORD collected = 0;
    QWORD bytePos = 4; // cluster 32

    while (bytePos < totalBytes && collected < needed && runCount < maxRuns)
    {
        DWORD toRead = (totalBytes - bytePos < chunkSize) ? (DWORD)(totalBytes - bytePos) : chunkSize;
        if (!ntfs_read_runs(vol, vol->bmpRuns, vol->bmpRunCount, bytePos, toRead, buf))
            break;

        BOOL dirty = FALSE;
        DWORD b;
        for (b = 0; b < toRead && collected < needed; b++)
        {
            if (buf[b] == 0xFF)
                continue;
            int bit;
            for (bit = 0; bit < 8 && collected < needed; bit++)
            {
                if (!(buf[b] & (1U << bit)))
                {
                    QWORD lcn = (bytePos + b) * 8 + (QWORD)bit;
                    if (lcn >= vol->totalClusters)
                        break;
                    buf[b] |= (BYTE)(1U << bit);
                    dirty = TRUE;
                    if (runCount > 0 && outRuns[runCount - 1].lcn + outRuns[runCount - 1].length == lcn)
                    {
                        outRuns[runCount - 1].length++;
                    }
                    else
                    {
                        if (runCount >= maxRuns)
                            break;
                        outRuns[runCount].lcn = lcn;
                        outRuns[runCount].length = 1;
                        runCount++;
                    }
                    collected++;
                }
            }
        }

        if (dirty)
        {
            if (!ntfs_write_runs(vol, vol->bmpRuns, vol->bmpRunCount, bytePos, toRead, buf))
            {
                FreeMemory(buf);
                return FALSE;
            }
        }
        bytePos += toRead;
    }

    FreeMemory(buf);
    if (collected < needed)
    {
        // Rollback
        int r;
        for (r = 0; r < runCount; r++)
            ntfs_bmp_set_range(vol, outRuns[r].lcn, outRuns[r].length, FALSE);
        return FALSE;
    }
    *outRunCount = runCount;
    return TRUE;
}

static void ntfs_free_runs(NTFS_VOLUME* vol, const NTFS_RUN* runs, int runCount)
{
    int r;
    for (r = 0; r < runCount; r++)
    {
        if (runs[r].lcn > 0 && runs[r].length > 0)
            ntfs_bmp_set_range(vol, runs[r].lcn, runs[r].length, FALSE);
    }
}

static BOOL ntfs_grow_mft(NTFS_VOLUME* vol, BYTE* mft0)
{
    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)mft0;
    NTFS_ATTR_HEADER* dataAttr = ntfs_find_attr(mft0, vol->mftRecordSize, NTFS_ATTR_DATA, TRUE);
    if (!dataAttr || !dataAttr->nonResident)
        return FALSE;

    // 1. If there is already unused allocated space in the last cluster (e.g. 27KB real / 28KB alloc), expose it first
    if (dataAttr->nonRes.realSize + vol->mftRecordSize <= dataAttr->nonRes.allocSize)
    {
        QWORD oldReal = dataAttr->nonRes.realSize;
        QWORD newReal = dataAttr->nonRes.allocSize;
        QWORD delta = newReal - oldReal;
        BYTE* zeros = (BYTE*)AllocateMemory((size_t)delta);
        if (zeros)
        {
            MemSet(zeros, 0, (size_t)delta);
            ntfs_write_runs(vol, vol->mftRuns, vol->mftRunCount, oldReal, delta, zeros);
            FreeMemory(zeros);
        }
        dataAttr->nonRes.realSize = newReal;
        dataAttr->nonRes.initSize = newReal;
        vol->mftSizeBytes = newReal;

        NTFS_ATTR_HEADER* fnAttr = ntfs_find_attr(mft0, vol->mftRecordSize, NTFS_ATTR_FILENAME, TRUE);
        if (fnAttr && !fnAttr->nonResident)
        {
            NTFS_FILENAME_ATTR* fn = (NTFS_FILENAME_ATTR*)((BYTE*)fnAttr + fnAttr->res.valueOffset);
            fn->realSize = newReal;
            fn->allocSize = dataAttr->nonRes.allocSize;
        }
        return ntfs_write_mft_record(vol, NTFS_MFT_MFT, mft0);
    }

    // 2. Otherwise allocate 4 fresh clusters (16KB = 16 new MFT records) from $Bitmap
    NTFS_RUN addRuns[8];
    int addCount = 0;
    if (!ntfs_alloc_clusters(vol, 4, addRuns, &addCount, 8))
        return FALSE;

    // Zero-fill newly allocated MFT clusters
    BYTE* clZero = (BYTE*)AllocateMemory(vol->clusterSize);
    if (clZero)
    {
        MemSet(clZero, 0, vol->clusterSize);
        int r;
        for (r = 0; r < addCount; r++)
        {
            QWORD c;
            for (c = 0; c < addRuns[r].length; c++)
                ntfs_write_clusters(vol, addRuns[r].lcn + c, 1, clZero);
        }
        FreeMemory(clZero);
    }

    // Merge into vol->mftRuns
    NTFS_RUN merged[NTFS_MAX_RUNS];
    int mergedCount = vol->mftRunCount;
    MemCpy(merged, vol->mftRuns, (size_t)mergedCount * sizeof(NTFS_RUN));
    int r;
    for (r = 0; r < addCount; r++)
    {
        if (mergedCount > 0 && merged[mergedCount - 1].lcn + merged[mergedCount - 1].length == addRuns[r].lcn)
        {
            merged[mergedCount - 1].length += addRuns[r].length;
        }
        else if (mergedCount < NTFS_MAX_RUNS)
        {
            merged[mergedCount++] = addRuns[r];
        }
        else
        {
            ntfs_free_runs(vol, addRuns, addCount);
            return FALSE;
        }
    }

    BYTE newRunBuf[256];
    DWORD newRunLen = ntfs_encode_runs(merged, mergedCount, newRunBuf, sizeof(newRunBuf));
    if (newRunLen == 0)
    {
        ntfs_free_runs(vol, addRuns, addCount);
        return FALSE;
    }

    DWORD newAttrLen = ((DWORD)dataAttr->nonRes.runOffset + newRunLen + 7) & ~7U;
    DWORD oldAttrLen = dataAttr->length;
    int diff = (int)newAttrLen - (int)oldAttrLen;

    if (diff > 0)
    {
        if (hdr->usedSize + (DWORD)diff > vol->mftRecordSize - 8)
        {
            ntfs_free_runs(vol, addRuns, addCount);
            return FALSE;
        }
        DWORD attrOff = (DWORD)((BYTE*)dataAttr - mft0);
        DWORD afterOff = attrOff + oldAttrLen;
        DWORD tailBytes = hdr->usedSize - afterOff;
        DWORD k;
        for (k = tailBytes; k > 0; k--)
            mft0[afterOff + (DWORD)diff + k - 1] = mft0[afterOff + k - 1];
        dataAttr->length = newAttrLen;
        hdr->usedSize += (DWORD)diff;
    }

    MemSet((BYTE*)dataAttr + dataAttr->nonRes.runOffset, 0, dataAttr->length - dataAttr->nonRes.runOffset);
    MemCpy((BYTE*)dataAttr + dataAttr->nonRes.runOffset, newRunBuf, newRunLen);

    QWORD addBytes = 4ULL * vol->clusterSize;
    dataAttr->nonRes.lastVCN += 4;
    dataAttr->nonRes.allocSize += addBytes;
    dataAttr->nonRes.realSize = dataAttr->nonRes.allocSize;
    dataAttr->nonRes.initSize = dataAttr->nonRes.allocSize;

    // Extend $MFT $BITMAP realSize if needed (already has 4096B allocated)
    NTFS_ATTR_HEADER* bmpAttr = ntfs_find_attr(mft0, vol->mftRecordSize, NTFS_ATTR_BITMAP, TRUE);
    QWORD newMaxRecs = dataAttr->nonRes.realSize / vol->mftRecordSize;
    QWORD neededBmpBytes = ((newMaxRecs + 63) / 64) * 8;
    if (bmpAttr && bmpAttr->nonResident && bmpAttr->nonRes.realSize < neededBmpBytes &&
        neededBmpBytes <= bmpAttr->nonRes.allocSize)
    {
        bmpAttr->nonRes.realSize = neededBmpBytes;
        bmpAttr->nonRes.initSize = neededBmpBytes;
    }

    NTFS_ATTR_HEADER* fnAttr = ntfs_find_attr(mft0, vol->mftRecordSize, NTFS_ATTR_FILENAME, TRUE);
    if (fnAttr && !fnAttr->nonResident)
    {
        NTFS_FILENAME_ATTR* fn = (NTFS_FILENAME_ATTR*)((BYTE*)fnAttr + fnAttr->res.valueOffset);
        fn->realSize = dataAttr->nonRes.realSize;
        fn->allocSize = dataAttr->nonRes.allocSize;
    }

    MemCpy(vol->mftRuns, merged, (size_t)mergedCount * sizeof(NTFS_RUN));
    vol->mftRunCount = mergedCount;
    vol->mftSizeBytes = dataAttr->nonRes.realSize;

    return ntfs_write_mft_record(vol, NTFS_MFT_MFT, mft0);
}

static BOOL ntfs_mft_bitmap_alloc(NTFS_VOLUME* vol, QWORD* outMftNum)
{
    BYTE* mft0 = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!mft0)
        return FALSE;

    int attempt;
    for (attempt = 0; attempt < 2; attempt++)
    {
        if (!ntfs_read_mft_record(vol, NTFS_MFT_MFT, mft0))
        {
            FreeMemory(mft0);
            return FALSE;
        }

        NTFS_ATTR_HEADER* bmpAttr = ntfs_find_attr(mft0, vol->mftRecordSize, NTFS_ATTR_BITMAP, TRUE);
        if (!bmpAttr)
        {
            FreeMemory(mft0);
            return FALSE;
        }

        QWORD maxMftRecords = vol->mftSizeBytes / vol->mftRecordSize;
        if (bmpAttr->nonResident == 0)
        {
            BYTE* bits = (BYTE*)bmpAttr + bmpAttr->res.valueOffset;
            DWORD len = bmpAttr->res.valueLength;
            QWORD rec;
            for (rec = NTFS_MFT_FIRST_USER; rec < maxMftRecords && (rec / 8) < len; rec++)
            {
                if (!(bits[rec / 8] & (1U << (rec & 7))))
                {
                    bits[rec / 8] |= (BYTE)(1U << (rec & 7));
                    BOOL ok = ntfs_write_mft_record(vol, NTFS_MFT_MFT, mft0);
                    FreeMemory(mft0);
                    if (ok) *outMftNum = rec;
                    return ok;
                }
            }
        }
        else
        {
            NTFS_RUN runs[NTFS_MAX_RUNS];
            int rc = ntfs_decode_runs((BYTE*)bmpAttr + bmpAttr->nonRes.runOffset,
                                      bmpAttr->length - bmpAttr->nonRes.runOffset, runs, NTFS_MAX_RUNS);
            DWORD bmpBytes = (DWORD)((bmpAttr->nonRes.realSize > 4096) ? 4096 : bmpAttr->nonRes.realSize);
            BYTE* bits = (BYTE*)AllocateMemory(bmpBytes);
            if (bits && rc > 0 && ntfs_read_runs(vol, runs, rc, 0, bmpBytes, bits))
            {
                QWORD rec;
                for (rec = NTFS_MFT_FIRST_USER; rec < maxMftRecords && (rec / 8) < bmpBytes; rec++)
                {
                    if (!(bits[rec / 8] & (1U << (rec & 7))))
                    {
                        bits[rec / 8] |= (BYTE)(1U << (rec & 7));
                        BOOL ok = ntfs_write_runs(vol, runs, rc, 0, bmpBytes, bits);
                        FreeMemory(bits);
                        FreeMemory(mft0);
                        if (ok) *outMftNum = rec;
                        return ok;
                    }
                }
            }
            if (bits) FreeMemory(bits);
        }

        // All existing MFT records are in use — grow $MFT and retry once
        if (attempt == 0)
        {
            if (!ntfs_grow_mft(vol, mft0))
                break;
        }
    }

    FreeMemory(mft0);
    return FALSE;
}

static BOOL ntfs_mft_bitmap_free(NTFS_VOLUME* vol, QWORD mftNum)
{
    BYTE* mft0 = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!mft0) return FALSE;
    if (!ntfs_read_mft_record(vol, NTFS_MFT_MFT, mft0))
    {
        FreeMemory(mft0);
        return FALSE;
    }
    NTFS_ATTR_HEADER* bmpAttr = ntfs_find_attr(mft0, vol->mftRecordSize, NTFS_ATTR_BITMAP, TRUE);
    if (!bmpAttr)
    {
        FreeMemory(mft0);
        return FALSE;
    }
    BOOL ok = FALSE;
    if (bmpAttr->nonResident == 0)
    {
        BYTE* bits = (BYTE*)bmpAttr + bmpAttr->res.valueOffset;
        if ((mftNum / 8) < bmpAttr->res.valueLength)
        {
            bits[mftNum / 8] &= (BYTE)~(1U << (mftNum & 7));
            ok = ntfs_write_mft_record(vol, NTFS_MFT_MFT, mft0);
        }
    }
    else
    {
        NTFS_RUN runs[NTFS_MAX_RUNS];
        int rc = ntfs_decode_runs((BYTE*)bmpAttr + bmpAttr->nonRes.runOffset,
                                  bmpAttr->length - bmpAttr->nonRes.runOffset, runs, NTFS_MAX_RUNS);
        BYTE b = 0;
        if (rc > 0 && ntfs_read_runs(vol, runs, rc, mftNum / 8, 1, &b))
        {
            b &= (BYTE)~(1U << (mftNum & 7));
            ok = ntfs_write_runs(vol, runs, rc, mftNum / 8, 1, &b);
        }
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
        vol->mftSizeBytes = dataAttr->nonRes.realSize;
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
        NTFS_ATTR_HEADER* dataAttr = ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_DATA, TRUE);
        if (dataAttr)
            sz = dataAttr->nonResident ? dataAttr->nonRes.realSize : (QWORD)dataAttr->res.valueLength;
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

static void ntfs_scan_index_entries(NTFS_VOLUME* vol, const BYTE* nodeStart, DWORD entriesOffset,
                                    DWORD totalSize, DWORD maxBufSize, NTFS_ENUM_CTX* ctx)
{
    if (entriesOffset > maxBufSize)
        return;
    if (totalSize > maxBufSize)
        totalSize = maxBufSize;

    DWORD off = entriesOffset;
    while (off + sizeof(NTFS_INDEX_ENTRY) <= totalSize)
    {
        if (!ctx->findName && ctx->entries && ctx->count >= ctx->maxEntries)
            return;

        const NTFS_INDEX_ENTRY* ent = (const NTFS_INDEX_ENTRY*)(nodeStart + off);
        if (ent->entryLength < sizeof(NTFS_INDEX_ENTRY) || off + ent->entryLength > maxBufSize)
            break;
        if (ent->flags & 0x02) // Last entry
            break;

        if (ent->keyLength >= sizeof(NTFS_FILENAME_ATTR) - 2 &&
            off + sizeof(NTFS_INDEX_ENTRY) + ent->keyLength <= maxBufSize)
        {
            const NTFS_FILENAME_ATTR* fn = (const NTFS_FILENAME_ATTR*)(nodeStart + off + sizeof(NTFS_INDEX_ENTRY));
            QWORD mftNum = ent->mftRef & 0x0000FFFFFFFFFFFFULL;
            DWORD fnBytes = 66 + (DWORD)fn->nameLength * 2;
            if (fn->nameNamespace != 2 && fn->nameLength > 0 &&
                fnBytes <= ent->keyLength &&
                off + sizeof(NTFS_INDEX_ENTRY) + fnBytes <= maxBufSize) // skip pure DOS 8.3 alias
            {
                char nameBuf[VFS_MAX_NAME];
                ntfs_utf16_to_ascii(fn->name, fn->nameLength, nameBuf, sizeof(nameBuf));

                // Skip NTFS system metadata files ($MFT, $Bitmap, etc.) and "."
                if (mftNum >= 16 && nameBuf[0] != '$' && !(nameBuf[0] == '.' && nameBuf[1] == '\0'))
                {
                    BOOL isDir = ((fn->flags & 0x10000000U) != 0);
                    if (ctx->findName)
                    {
                        if (ntfs_stricmp(nameBuf, ctx->findName) == 0)
                        {
                            ctx->found = TRUE;
                            ctx->foundMftNum = mftNum;
                            ctx->foundIsDir = isDir;
                            return;
                        }
                    }
                    else if (ctx->entries && ctx->count < ctx->maxEntries)
                    {
                        // Avoid duplicates (if POSIX + Win32 share same name)
                        int dup = 0, k;
                        for (k = 0; k < ctx->count; k++)
                        {
                            if (ntfs_stricmp(ctx->entries[k].name, nameBuf) == 0)
                            {
                                dup = 1;
                                break;
                            }
                        }
                        if (!dup)
                        {
                            VFS_DIRENTRY* out = &ctx->entries[ctx->count++];
                            MemSet(out, 0, sizeof(*out));
                            MemCpy(out->name, nameBuf, strlen(nameBuf) + 1);
                            out->isDir = isDir;
                            if (isDir)
                                out->size = 0;
                            else if (fn->realSize > 0 || fn->allocSize == 0)
                                out->size = fn->realSize;
                            else
                                out->size = ntfs_get_file_real_size(vol, mftNum, fn->realSize);
                        }
                    }
                }
            }
        }
        off += ent->entryLength;
    }
}

static BOOL ntfs_walk_dir(NTFS_VOLUME* vol, QWORD dirMft, NTFS_ENUM_CTX* ctx)
{
    QWORD walkStart = GetTickCount();
    BYTE* rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!rec) return FALSE;
    if (!ntfs_read_mft_record(vol, dirMft, rec))
    {
        DebugLog_Write("NTFS", "WALK_MFT_FAIL dirMft=%lu", dirMft);
        FreeMemory(rec);
        return FALSE;
    }

    NTFS_ATTR_HEADER* irAttr = ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_INDEX_ROOT, FALSE);
    if (!irAttr || irAttr->nonResident)
    {
        DebugLog_Write("NTFS", "WALK_NO_IR dirMft=%lu", dirMft);
        FreeMemory(rec);
        return FALSE;
    }

    DWORD irAttrOff = (DWORD)((BYTE*)irAttr - rec);
    if (irAttr->res.valueLength < sizeof(NTFS_INDEX_ROOT) ||
        (DWORD)irAttr->res.valueOffset + irAttr->res.valueLength > irAttr->length ||
        irAttrOff + (DWORD)irAttr->res.valueOffset + irAttr->res.valueLength > vol->mftRecordSize)
    {
        DebugLog_Write("NTFS", "WALK_BAD_IR dirMft=%lu valLen=%u valOff=%u attrLen=%u",
                       dirMft, irAttr->res.valueLength, irAttr->res.valueOffset, irAttr->length);
        FreeMemory(rec);
        return FALSE;
    }

    const BYTE* irBody = (const BYTE*)irAttr + irAttr->res.valueOffset;
    const NTFS_INDEX_ROOT* ir = (const NTFS_INDEX_ROOT*)irBody;
    ntfs_scan_index_entries(vol, irBody + 16, ir->entriesOffset, ir->totalSize,
                            irAttr->res.valueLength - 16, ctx);

    if ((ctx->findName && ctx->found) ||
        (!ctx->findName && ctx->entries && ctx->count >= ctx->maxEntries))
    {
        FreeMemory(rec);
        return TRUE;
    }

    // If large directory, also scan $INDEX_ALLOCATION INDX blocks
    NTFS_ATTR_HEADER* iaAttr = ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_INDEX_ALLOC, FALSE);
    if (iaAttr && iaAttr->nonResident && iaAttr->nonRes.runOffset < iaAttr->length && vol->indexBlockSize >= 48)
    {
        NTFS_RUN iaRuns[NTFS_MAX_RUNS];
        int iaRunCount = ntfs_decode_runs((BYTE*)iaAttr + iaAttr->nonRes.runOffset,
                                          iaAttr->length - iaAttr->nonRes.runOffset,
                                          iaRuns, NTFS_MAX_RUNS);
        QWORD maxRunBytes = 0;
        int r;
        for (r = 0; r < iaRunCount; r++)
            maxRunBytes += iaRuns[r].length * vol->clusterSize;

        QWORD totalBytes = iaAttr->nonRes.realSize;
        if (totalBytes > maxRunBytes)
            totalBytes = maxRunBytes;
        QWORD numBlocks = totalBytes / vol->indexBlockSize;
        QWORD blockLimit = ctx->findName ? 4096ULL : 1024ULL;
        if (numBlocks > blockLimit)
        {
            DebugLog_Write("NTFS", "WALK_CLAMP dirMft=%lu blocks=%lu limit=%lu runs=%d",
                           dirMft, numBlocks, blockLimit, iaRunCount);
            numBlocks = blockLimit;
        }

        BYTE* blk = (iaRunCount > 0 && numBlocks > 0) ? (BYTE*)AllocateMemory(vol->indexBlockSize) : NULL;
        if (blk)
        {
            QWORD b;
            int ioErrors = 0;
            for (b = 0; b < numBlocks; b++)
            {
                if (!ntfs_read_runs(vol, iaRuns, iaRunCount, b * vol->indexBlockSize, vol->indexBlockSize, blk))
                {
                    if (++ioErrors >= 4)
                    {
                        DebugLog_Write("NTFS", "WALK_IO_ABORT dirMft=%lu blk=%lu/%lu runs=%d",
                                       dirMft, b, numBlocks, iaRunCount);
                        break;
                    }
                    continue;
                }
                ioErrors = 0;
                NTFS_INDX_HEADER* ih = (NTFS_INDX_HEADER*)blk;
                if (MemCmp(ih->magic, "INDX", 4) != 0)
                    continue;
                if (!ntfs_apply_fixup_read(blk, vol->indexBlockSize, ih->usaOffset, ih->usaCount))
                    continue;
                ntfs_scan_index_entries(vol, blk + 24, ih->entriesOffset, ih->totalSize,
                                        vol->indexBlockSize - 24, ctx);
                if (ctx->findName && ctx->found)
                    break;
                if (!ctx->findName && ctx->entries && ctx->count >= ctx->maxEntries)
                    break;
            }
            FreeMemory(blk);
        }
    }

    QWORD walkDt = GetTickCount() - walkStart;
    if (walkDt >= 200)
    {
        DebugLog_Write("NTFS", "WALK_SLOW dirMft=%lu dt=%lums cnt=%d find=%s",
                       dirMft, walkDt, ctx->count, ctx->findName ? ctx->findName : "-");
    }

    FreeMemory(rec);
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
            DebugLog_Write("NTFS", "RESOLVE_FAIL rel=%s comp=%s curMft=%lu", relPath, comp, curMft);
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
    if (!ntfs_walk_dir(vol, dirMft, &ctx))
        return -1;
    return ctx.count;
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
    if (!ntfs_read_mft_record(vol, mftNum, rec))
    {
        FreeMemory(rec);
        return FALSE;
    }

    NTFS_ATTR_HEADER* dataAttr = ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_DATA, TRUE);
    if (!dataAttr)
    {
        FreeMemory(rec);
        return FALSE;
    }

    BOOL ok = FALSE;
    if (!dataAttr->nonResident)
    {
        QWORD realSize = dataAttr->res.valueLength;
        if (offset >= realSize)
        {
            if (outRead) *outRead = 0;
            ok = TRUE;
        }
        else
        {
            QWORD avail = realSize - offset;
            QWORD toCopy = (avail < maxLen) ? avail : maxLen;
            if (toCopy > 0)
                MemCpy(buf, (BYTE*)dataAttr + dataAttr->res.valueOffset + (size_t)offset, (size_t)toCopy);
            if (outRead) *outRead = toCopy;
            ok = TRUE;
        }
    }
    else
    {
        QWORD realSize = dataAttr->nonRes.realSize;
        if (offset >= realSize)
        {
            if (outRead) *outRead = 0;
            ok = TRUE;
        }
        else
        {
            QWORD avail = realSize - offset;
            QWORD toRead = (avail < maxLen) ? avail : maxLen;
            if (toRead == 0)
            {
                if (outRead) *outRead = 0;
                ok = TRUE;
            }
            else
            {
                const int kMaxRuns = 2048;
                NTFS_RUN* runs = (NTFS_RUN*)AllocateMemory((QWORD)sizeof(NTFS_RUN) * kMaxRuns);
                if (runs)
                {
                    int rc = ntfs_decode_runs((BYTE*)dataAttr + dataAttr->nonRes.runOffset,
                                              dataAttr->length - dataAttr->nonRes.runOffset,
                                              runs, kMaxRuns);
                    if (rc > 0 && ntfs_read_runs(vol, runs, rc, offset, toRead, buf))
                    {
                        if (outRead) *outRead = toRead;
                        ok = TRUE;
                    }
                    FreeMemory(runs);
                }
            }
        }
    }

    FreeMemory(rec);
    return ok;
}

BOOL NTFS_ReadFile(NTFS_VOLUME* vol, const char* relPath, void* buf, QWORD maxLen, QWORD* outRead)
{
    return NTFS_ReadFileAt(vol, relPath, 0, buf, maxLen, outRead);
}

// =============================================================================
// NTFS Write / Create / Delete
// =============================================================================
static BOOL ntfs_build_file_mft_record(NTFS_VOLUME* vol, QWORD mftNum, WORD seqNum,
                                       QWORD parentRef, const char* fileName,
                                       const void* dataBuf, QWORD dataLen,
                                       const NTFS_RUN* dataRuns, int dataRunCount,
                                       QWORD allocBytes, BYTE* outRec)
{
    MemSet(outRec, 0, vol->mftRecordSize);
    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)outRec;
    MemCpy(hdr->magic, "FILE", 4);
    hdr->usaOffset = 0x30;
    hdr->usaCount = (WORD)(1 + vol->mftRecordSize / 512);
    hdr->sequenceNumber = (seqNum == 0) ? 1 : seqNum;
    hdr->hardLinkCount = 1;
    hdr->firstAttrOffset = 0x38;
    hdr->flags = 0x0001; // In-use file
    hdr->allocSize = vol->mftRecordSize;
    hdr->mftRecordNumber = (DWORD)mftNum;
    *(WORD*)(outRec + hdr->usaOffset) = 1;

    DWORD pos = hdr->firstAttrOffset;
    WORD attrId = 0;

    // 1. $STANDARD_INFORMATION (0x10)
    {
        NTFS_ATTR_HEADER* a = (NTFS_ATTR_HEADER*)(outRec + pos);
        DWORD bodyLen = sizeof(NTFS_STD_INFO); // 72
        DWORD attrLen = (24 + bodyLen + 7) & ~7U;
        a->type = NTFS_ATTR_STD_INFO;
        a->length = attrLen;
        a->nonResident = 0;
        a->attrId = attrId++;
        a->res.valueLength = bodyLen;
        a->res.valueOffset = 24;
        NTFS_STD_INFO* si = (NTFS_STD_INFO*)(outRec + pos + 24);
        si->createTime = NTFS_DEFAULT_FILETIME;
        si->modifyTime = NTFS_DEFAULT_FILETIME;
        si->mftChangeTime = NTFS_DEFAULT_FILETIME;
        si->accessTime = NTFS_DEFAULT_FILETIME;
        si->fileAttrs = 0x20; // ARCHIVE
        pos += attrLen;
    }

    // 2. $FILE_NAME (0x30)
    {
        WORD wName[VFS_MAX_NAME];
        int nLen = ntfs_ascii_to_utf16(fileName, wName, VFS_MAX_NAME - 1);
        DWORD bodyLen = 66 + (DWORD)nLen * 2;
        DWORD attrLen = (24 + bodyLen + 7) & ~7U;
        NTFS_ATTR_HEADER* a = (NTFS_ATTR_HEADER*)(outRec + pos);
        a->type = NTFS_ATTR_FILENAME;
        a->length = attrLen;
        a->nonResident = 0;
        a->attrId = attrId++;
        a->res.valueLength = bodyLen;
        a->res.valueOffset = 24;
        a->res.indexedFlag = 1;

        NTFS_FILENAME_ATTR* fn = (NTFS_FILENAME_ATTR*)(outRec + pos + 24);
        fn->parentRef = parentRef;
        fn->createTime = NTFS_DEFAULT_FILETIME;
        fn->modifyTime = NTFS_DEFAULT_FILETIME;
        fn->mftChangeTime = NTFS_DEFAULT_FILETIME;
        fn->accessTime = NTFS_DEFAULT_FILETIME;
        fn->allocSize = allocBytes;
        fn->realSize = dataLen;
        fn->flags = 0x20;
        fn->nameLength = (BYTE)nLen;
        fn->nameNamespace = 3; // Win32 & DOS
        MemCpy(fn->name, wName, (size_t)nLen * 2);
        pos += attrLen;
    }

    // 3. $DATA (0x80)
    if (dataRunCount == 0)
    {
        // Resident $DATA
        DWORD attrLen = (24 + (DWORD)dataLen + 7) & ~7U;
        if (pos + attrLen + 8 > vol->mftRecordSize)
            return FALSE;
        NTFS_ATTR_HEADER* a = (NTFS_ATTR_HEADER*)(outRec + pos);
        a->type = NTFS_ATTR_DATA;
        a->length = attrLen;
        a->nonResident = 0;
        a->attrId = attrId++;
        a->res.valueLength = (DWORD)dataLen;
        a->res.valueOffset = 24;
        if (dataLen > 0 && dataBuf)
            MemCpy(outRec + pos + 24, dataBuf, (size_t)dataLen);
        pos += attrLen;
    }
    else
    {
        // Non-resident $DATA
        BYTE runBuf[256];
        DWORD runLen = ntfs_encode_runs(dataRuns, dataRunCount, runBuf, sizeof(runBuf));
        if (runLen == 0)
            return FALSE;
        DWORD attrLen = (64 + runLen + 7) & ~7U;
        if (pos + attrLen + 8 > vol->mftRecordSize)
            return FALSE;
        NTFS_ATTR_HEADER* a = (NTFS_ATTR_HEADER*)(outRec + pos);
        a->type = NTFS_ATTR_DATA;
        a->length = attrLen;
        a->nonResident = 1;
        a->attrId = attrId++;
        a->nonRes.startVCN = 0;
        a->nonRes.lastVCN = (allocBytes / vol->clusterSize) - 1;
        a->nonRes.runOffset = 64;
        a->nonRes.allocSize = allocBytes;
        a->nonRes.realSize = dataLen;
        a->nonRes.initSize = dataLen;
        MemCpy(outRec + pos + 64, runBuf, runLen);
        pos += attrLen;
    }

    // End marker
    *(DWORD*)(outRec + pos) = NTFS_ATTR_END;
    pos += 8;
    hdr->usedSize = pos;
    hdr->nextAttrId = attrId;
    return TRUE;
}

static BOOL ntfs_dir_insert_entry(NTFS_VOLUME* vol, QWORD dirMft, QWORD fileMftRef,
                                  const char* fileName, QWORD realSize, QWORD allocSize, BOOL isDir)
{
    BYTE* dirRec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!dirRec) return FALSE;
    if (!ntfs_read_mft_record(vol, dirMft, dirRec))
    {
        FreeMemory(dirRec);
        return FALSE;
    }

    NTFS_MFT_HEADER* dirHdr = (NTFS_MFT_HEADER*)dirRec;
    QWORD parentRef = (dirMft & 0x0000FFFFFFFFFFFFULL) | ((QWORD)dirHdr->sequenceNumber << 48);

    // Build new INDEX_ENTRY in temporary buffer
    WORD wName[VFS_MAX_NAME];
    int nLen = ntfs_ascii_to_utf16(fileName, wName, VFS_MAX_NAME - 1);
    DWORD keyLen = 66 + (DWORD)nLen * 2;
    DWORD entLen = (sizeof(NTFS_INDEX_ENTRY) + keyLen + 7) & ~7U;
    BYTE newEnt[512];
    if (entLen > sizeof(newEnt))
    {
        FreeMemory(dirRec);
        return FALSE;
    }
    MemSet(newEnt, 0, entLen);
    NTFS_INDEX_ENTRY* ie = (NTFS_INDEX_ENTRY*)newEnt;
    ie->mftRef = fileMftRef;
    ie->entryLength = (WORD)entLen;
    ie->keyLength = (WORD)keyLen;
    ie->flags = 0;

    NTFS_FILENAME_ATTR* fn = (NTFS_FILENAME_ATTR*)(newEnt + sizeof(NTFS_INDEX_ENTRY));
    fn->parentRef = parentRef;
    fn->createTime = NTFS_DEFAULT_FILETIME;
    fn->modifyTime = NTFS_DEFAULT_FILETIME;
    fn->mftChangeTime = NTFS_DEFAULT_FILETIME;
    fn->accessTime = NTFS_DEFAULT_FILETIME;
    fn->allocSize = allocSize;
    fn->realSize = realSize;
    fn->flags = isDir ? 0x10000000U : 0x20U;
    fn->nameLength = (BYTE)nLen;
    fn->nameNamespace = 3;
    MemCpy(fn->name, wName, (size_t)nLen * 2);

    NTFS_ATTR_HEADER* irAttr = ntfs_find_attr(dirRec, vol->mftRecordSize, NTFS_ATTR_INDEX_ROOT, FALSE);
    if (!irAttr || irAttr->nonResident)
    {
        FreeMemory(dirRec);
        return FALSE;
    }

    BYTE* irBody = (BYTE*)irAttr + irAttr->res.valueOffset;
    NTFS_INDEX_ROOT* ir = (NTFS_INDEX_ROOT*)irBody;

    // Case A: Small directory (no $INDEX_ALLOCATION) and fits inside MFT record
    if ((ir->flags & 0x01) == 0 && (dirHdr->usedSize + entLen <= vol->mftRecordSize - 8))
    {
        BYTE* nodeStart = irBody + 16;
        DWORD off = ir->entriesOffset;
        while (off + sizeof(NTFS_INDEX_ENTRY) <= ir->totalSize)
        {
            NTFS_INDEX_ENTRY* cur = (NTFS_INDEX_ENTRY*)(nodeStart + off);
            if (cur->flags & 0x02)
                break;
            NTFS_FILENAME_ATTR* curFn = (NTFS_FILENAME_ATTR*)(nodeStart + off + sizeof(NTFS_INDEX_ENTRY));
            if (ntfs_cmp_utf16_ci(wName, nLen, curFn->name, curFn->nameLength) < 0)
                break;
            off += cur->entryLength;
        }

        // Shift everything in the MFT record after insertPos to the right by entLen
        DWORD insertAbs = (DWORD)((nodeStart + off) - dirRec);
        DWORD tailBytes = dirHdr->usedSize - insertAbs;
        // Move backwards safely
        DWORD k;
        for (k = tailBytes; k > 0; k--)
            dirRec[insertAbs + entLen + k - 1] = dirRec[insertAbs + k - 1];
        MemCpy(dirRec + insertAbs, newEnt, entLen);

        ir->totalSize += entLen;
        ir->allocSize += entLen;
        irAttr->res.valueLength += entLen;
        irAttr->length += entLen;
        dirHdr->usedSize += entLen;

        BOOL ok = ntfs_write_mft_record(vol, dirMft, dirRec);
        FreeMemory(dirRec);
        return ok;
    }

    // Case B: Large directory with $INDEX_ALLOCATION — insert into a leaf INDX block with space
    NTFS_ATTR_HEADER* iaAttr = ntfs_find_attr(dirRec, vol->mftRecordSize, NTFS_ATTR_INDEX_ALLOC, FALSE);
    if (iaAttr && iaAttr->nonResident)
    {
        NTFS_RUN iaRuns[NTFS_MAX_RUNS];
        int iaRunCount = ntfs_decode_runs((BYTE*)iaAttr + iaAttr->nonRes.runOffset,
                                          iaAttr->length - iaAttr->nonRes.runOffset,
                                          iaRuns, NTFS_MAX_RUNS);
        QWORD numBlocks = iaAttr->nonRes.realSize / vol->indexBlockSize;
        BYTE* blk = (BYTE*)AllocateMemory(vol->indexBlockSize);
        if (blk)
        {
            QWORD b;
            for (b = 0; b < numBlocks; b++)
            {
                if (!ntfs_read_runs(vol, iaRuns, iaRunCount, b * vol->indexBlockSize, vol->indexBlockSize, blk))
                    continue;
                NTFS_INDX_HEADER* ih = (NTFS_INDX_HEADER*)blk;
                if (MemCmp(ih->magic, "INDX", 4) != 0)
                    continue;
                if (!ntfs_apply_fixup_read(blk, vol->indexBlockSize, ih->usaOffset, ih->usaCount))
                    continue;
                if ((ih->flags & 0x01) != 0)
                    continue; // skip internal nodes, insert into leaf block
                if (24 + ih->totalSize + entLen > vol->indexBlockSize)
                    continue;

                BYTE* nodeStart = blk + 24;
                DWORD off = ih->entriesOffset;
                while (off + sizeof(NTFS_INDEX_ENTRY) <= ih->totalSize)
                {
                    NTFS_INDEX_ENTRY* cur = (NTFS_INDEX_ENTRY*)(nodeStart + off);
                    if (cur->flags & 0x02)
                        break;
                    NTFS_FILENAME_ATTR* curFn = (NTFS_FILENAME_ATTR*)(nodeStart + off + sizeof(NTFS_INDEX_ENTRY));
                    if (ntfs_cmp_utf16_ci(wName, nLen, curFn->name, curFn->nameLength) < 0)
                        break;
                    off += cur->entryLength;
                }

                DWORD tailBytes = ih->totalSize - off;
                DWORD k;
                for (k = tailBytes; k > 0; k--)
                    nodeStart[off + entLen + k - 1] = nodeStart[off + k - 1];
                MemCpy(nodeStart + off, newEnt, entLen);
                ih->totalSize += entLen;

                ntfs_apply_fixup_write(blk, vol->indexBlockSize, ih->usaOffset, ih->usaCount);
                BOOL ok = ntfs_write_runs(vol, iaRuns, iaRunCount, b * vol->indexBlockSize, vol->indexBlockSize, blk);
                FreeMemory(blk);
                FreeMemory(dirRec);
                return ok;
            }
            FreeMemory(blk);
        }
    }

    FreeMemory(dirRec);
    return FALSE;
}

static BOOL ntfs_dir_update_or_remove(NTFS_VOLUME* vol, QWORD dirMft, const char* fileName,
                                      BOOL doRemove, QWORD newRealSize, QWORD newAllocSize)
{
    BYTE* dirRec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!dirRec) return FALSE;
    if (!ntfs_read_mft_record(vol, dirMft, dirRec))
    {
        FreeMemory(dirRec);
        return FALSE;
    }

    NTFS_MFT_HEADER* dirHdr = (NTFS_MFT_HEADER*)dirRec;
    NTFS_ATTR_HEADER* irAttr = ntfs_find_attr(dirRec, vol->mftRecordSize, NTFS_ATTR_INDEX_ROOT, FALSE);
    if (irAttr && !irAttr->nonResident)
    {
        BYTE* irBody = (BYTE*)irAttr + irAttr->res.valueOffset;
        NTFS_INDEX_ROOT* ir = (NTFS_INDEX_ROOT*)irBody;
        BYTE* nodeStart = irBody + 16;
        DWORD off = ir->entriesOffset;

        while (off + sizeof(NTFS_INDEX_ENTRY) <= ir->totalSize)
        {
            NTFS_INDEX_ENTRY* cur = (NTFS_INDEX_ENTRY*)(nodeStart + off);
            if (cur->flags & 0x02)
                break;
            NTFS_FILENAME_ATTR* curFn = (NTFS_FILENAME_ATTR*)(nodeStart + off + sizeof(NTFS_INDEX_ENTRY));
            char nm[VFS_MAX_NAME];
            ntfs_utf16_to_ascii(curFn->name, curFn->nameLength, nm, sizeof(nm));
            if (ntfs_stricmp(nm, fileName) == 0)
            {
                if (!doRemove)
                {
                    curFn->realSize = newRealSize;
                    curFn->allocSize = newAllocSize;
                    BOOL ok = ntfs_write_mft_record(vol, dirMft, dirRec);
                    FreeMemory(dirRec);
                    return ok;
                }
                else if ((cur->flags & 0x01) == 0)
                {
                    DWORD delLen = cur->entryLength;
                    DWORD delAbs = (DWORD)((nodeStart + off) - dirRec);
                    DWORD tailBytes = dirHdr->usedSize - (delAbs + delLen);
                    MemCpy(dirRec + delAbs, dirRec + delAbs + delLen, tailBytes);
                    MemSet(dirRec + dirHdr->usedSize - delLen, 0, delLen);
                    ir->totalSize -= delLen;
                    ir->allocSize -= delLen;
                    irAttr->res.valueLength -= delLen;
                    irAttr->length -= delLen;
                    dirHdr->usedSize -= delLen;
                    BOOL ok = ntfs_write_mft_record(vol, dirMft, dirRec);
                    FreeMemory(dirRec);
                    return ok;
                }
            }
            off += cur->entryLength;
        }
    }

    // Check $INDEX_ALLOCATION blocks
    NTFS_ATTR_HEADER* iaAttr = ntfs_find_attr(dirRec, vol->mftRecordSize, NTFS_ATTR_INDEX_ALLOC, FALSE);
    if (iaAttr && iaAttr->nonResident)
    {
        NTFS_RUN iaRuns[NTFS_MAX_RUNS];
        int iaRunCount = ntfs_decode_runs((BYTE*)iaAttr + iaAttr->nonRes.runOffset,
                                          iaAttr->length - iaAttr->nonRes.runOffset,
                                          iaRuns, NTFS_MAX_RUNS);
        QWORD numBlocks = iaAttr->nonRes.realSize / vol->indexBlockSize;
        BYTE* blk = (BYTE*)AllocateMemory(vol->indexBlockSize);
        if (blk)
        {
            QWORD b;
            for (b = 0; b < numBlocks; b++)
            {
                if (!ntfs_read_runs(vol, iaRuns, iaRunCount, b * vol->indexBlockSize, vol->indexBlockSize, blk))
                    continue;
                NTFS_INDX_HEADER* ih = (NTFS_INDX_HEADER*)blk;
                if (MemCmp(ih->magic, "INDX", 4) != 0)
                    continue;
                if (!ntfs_apply_fixup_read(blk, vol->indexBlockSize, ih->usaOffset, ih->usaCount))
                    continue;

                BYTE* nodeStart = blk + 24;
                DWORD off = ih->entriesOffset;
                while (off + sizeof(NTFS_INDEX_ENTRY) <= ih->totalSize)
                {
                    NTFS_INDEX_ENTRY* cur = (NTFS_INDEX_ENTRY*)(nodeStart + off);
                    if (cur->flags & 0x02)
                        break;
                    NTFS_FILENAME_ATTR* curFn = (NTFS_FILENAME_ATTR*)(nodeStart + off + sizeof(NTFS_INDEX_ENTRY));
                    char nm[VFS_MAX_NAME];
                    ntfs_utf16_to_ascii(curFn->name, curFn->nameLength, nm, sizeof(nm));
                    if (ntfs_stricmp(nm, fileName) == 0)
                    {
                        if (!doRemove)
                        {
                            curFn->realSize = newRealSize;
                            curFn->allocSize = newAllocSize;
                            ntfs_apply_fixup_write(blk, vol->indexBlockSize, ih->usaOffset, ih->usaCount);
                            BOOL ok = ntfs_write_runs(vol, iaRuns, iaRunCount, b * vol->indexBlockSize, vol->indexBlockSize, blk);
                            FreeMemory(blk);
                            FreeMemory(dirRec);
                            return ok;
                        }
                        else if ((cur->flags & 0x01) == 0)
                        {
                            DWORD delLen = cur->entryLength;
                            DWORD tailBytes = ih->totalSize - (off + delLen);
                            MemCpy(nodeStart + off, nodeStart + off + delLen, tailBytes);
                            ih->totalSize -= delLen;
                            ntfs_apply_fixup_write(blk, vol->indexBlockSize, ih->usaOffset, ih->usaCount);
                            BOOL ok = ntfs_write_runs(vol, iaRuns, iaRunCount, b * vol->indexBlockSize, vol->indexBlockSize, blk);
                            FreeMemory(blk);
                            FreeMemory(dirRec);
                            return ok;
                        }
                    }
                    off += cur->entryLength;
                }
            }
            FreeMemory(blk);
        }
    }

    FreeMemory(dirRec);
    return FALSE;
}

BOOL NTFS_WriteFile(NTFS_VOLUME* vol, const char* relPath, const void* buf, QWORD len)
{
    QWORD parentMft = NTFS_MFT_ROOT;
    char leafName[VFS_MAX_NAME];
    if (!ntfs_split_parent(vol, relPath, &parentMft, leafName))
        return FALSE;

    // Read parent sequence number
    BYTE* parentRec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!parentRec) return FALSE;
    if (!ntfs_read_mft_record(vol, parentMft, parentRec))
    {
        FreeMemory(parentRec);
        return FALSE;
    }
    WORD parentSeq = ((NTFS_MFT_HEADER*)parentRec)->sequenceNumber;
    QWORD parentRef = (parentMft & 0x0000FFFFFFFFFFFFULL) | ((QWORD)parentSeq << 48);
    FreeMemory(parentRec);

    // Check if file already exists
    QWORD targetMft = 0;
    BOOL existing = FALSE;
    BOOL isDir = FALSE;
    if (ntfs_resolve_path(vol, relPath, &targetMft, &isDir))
    {
        if (isDir)
            return FALSE;
        existing = TRUE;
    }

    WORD seqNum = 1;
    BYTE* fileRec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!fileRec) return FALSE;

    if (existing)
    {
        if (ntfs_read_mft_record(vol, targetMft, fileRec))
        {
            seqNum = ((NTFS_MFT_HEADER*)fileRec)->sequenceNumber;
            // Free previously allocated clusters if non-resident
            NTFS_ATTR_HEADER* oldData = ntfs_find_attr(fileRec, vol->mftRecordSize, NTFS_ATTR_DATA, TRUE);
            if (oldData && oldData->nonResident)
            {
                NTFS_RUN oldRuns[NTFS_MAX_RUNS];
                int orc = ntfs_decode_runs((BYTE*)oldData + oldData->nonRes.runOffset,
                                           oldData->length - oldData->nonRes.runOffset,
                                           oldRuns, NTFS_MAX_RUNS);
                ntfs_free_runs(vol, oldRuns, orc);
            }
        }
    }
    else
    {
        if (!ntfs_mft_bitmap_alloc(vol, &targetMft))
        {
            FreeMemory(fileRec);
            return FALSE;
        }
    }

    // Allocate clusters if data > 400 bytes (otherwise store resident in MFT record)
    NTFS_RUN newRuns[NTFS_MAX_RUNS];
    int newRunCount = 0;
    QWORD allocBytes = 0;

    if (len > 400)
    {
        QWORD clustersNeeded = (len + vol->clusterSize - 1) / vol->clusterSize;
        if (!ntfs_alloc_clusters(vol, clustersNeeded, newRuns, &newRunCount, NTFS_MAX_RUNS))
        {
            if (!existing) ntfs_mft_bitmap_free(vol, targetMft);
            FreeMemory(fileRec);
            return FALSE;
        }
        allocBytes = clustersNeeded * vol->clusterSize;

        // Write payload + zero-pad trailing bytes of last cluster
        if (!ntfs_write_runs(vol, newRuns, newRunCount, 0, len, buf))
        {
            ntfs_free_runs(vol, newRuns, newRunCount);
            if (!existing) ntfs_mft_bitmap_free(vol, targetMft);
            FreeMemory(fileRec);
            return FALSE;
        }
        if (allocBytes > len)
        {
            QWORD pad = allocBytes - len;
            BYTE* zeros = (BYTE*)AllocateMemory((size_t)pad);
            if (zeros)
            {
                MemSet(zeros, 0, (size_t)pad);
                ntfs_write_runs(vol, newRuns, newRunCount, len, pad, zeros);
                FreeMemory(zeros);
            }
        }
    }

    if (!ntfs_build_file_mft_record(vol, targetMft, seqNum, parentRef, leafName,
                                    buf, len, newRuns, newRunCount, allocBytes, fileRec) ||
        !ntfs_write_mft_record(vol, targetMft, fileRec))
    {
        if (newRunCount > 0) ntfs_free_runs(vol, newRuns, newRunCount);
        if (!existing) ntfs_mft_bitmap_free(vol, targetMft);
        FreeMemory(fileRec);
        return FALSE;
    }

    FreeMemory(fileRec);

    QWORD fileMftRef = (targetMft & 0x0000FFFFFFFFFFFFULL) | ((QWORD)seqNum << 48);
    if (existing)
    {
        ntfs_dir_update_or_remove(vol, parentMft, leafName, FALSE, len, allocBytes);
        return TRUE;
    }
    else
    {
        if (!ntfs_dir_insert_entry(vol, parentMft, fileMftRef, leafName, len, allocBytes, FALSE))
        {
            if (newRunCount > 0) ntfs_free_runs(vol, newRuns, newRunCount);
            ntfs_mft_bitmap_free(vol, targetMft);
            return FALSE;
        }
        return TRUE;
    }
}

BOOL NTFS_DeleteFile(NTFS_VOLUME* vol, const char* relPath)
{
    QWORD parentMft = NTFS_MFT_ROOT;
    char leafName[VFS_MAX_NAME];
    if (!ntfs_split_parent(vol, relPath, &parentMft, leafName))
        return FALSE;

    QWORD targetMft = 0;
    BOOL isDir = FALSE;
    if (!ntfs_resolve_path(vol, relPath, &targetMft, &isDir) || isDir)
        return FALSE;

    if (!ntfs_dir_update_or_remove(vol, parentMft, leafName, TRUE, 0, 0))
        return FALSE;

    BYTE* fileRec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (fileRec && ntfs_read_mft_record(vol, targetMft, fileRec))
    {
        NTFS_ATTR_HEADER* oldData = ntfs_find_attr(fileRec, vol->mftRecordSize, NTFS_ATTR_DATA, TRUE);
        if (oldData && oldData->nonResident)
        {
            NTFS_RUN oldRuns[NTFS_MAX_RUNS];
            int orc = ntfs_decode_runs((BYTE*)oldData + oldData->nonRes.runOffset,
                                       oldData->length - oldData->nonRes.runOffset,
                                       oldRuns, NTFS_MAX_RUNS);
            ntfs_free_runs(vol, oldRuns, orc);
        }
        NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)fileRec;
        hdr->flags = 0; // mark unused
        hdr->sequenceNumber++;
        ntfs_write_mft_record(vol, targetMft, fileRec);
    }
    if (fileRec) FreeMemory(fileRec);

    ntfs_mft_bitmap_free(vol, targetMft);
    return TRUE;
}

static BOOL ntfs_build_dir_mft_record(NTFS_VOLUME* vol, QWORD mftNum, WORD seqNum,
                                      QWORD parentRef, const char* dirName, BYTE* outRec)
{
    MemSet(outRec, 0, vol->mftRecordSize);
    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)outRec;
    MemCpy(hdr->magic, "FILE", 4);
    hdr->usaOffset = 0x30;
    hdr->usaCount = (WORD)(1 + vol->mftRecordSize / 512);
    hdr->sequenceNumber = (seqNum == 0) ? 1 : seqNum;
    hdr->hardLinkCount = 1;
    hdr->firstAttrOffset = 0x38;
    hdr->flags = 0x0003; // In-use + Directory
    hdr->allocSize = vol->mftRecordSize;
    hdr->mftRecordNumber = (DWORD)mftNum;
    *(WORD*)(outRec + hdr->usaOffset) = 1;

    DWORD pos = hdr->firstAttrOffset;
    WORD attrId = 0;

    // 1. $STANDARD_INFORMATION (0x10)
    {
        NTFS_ATTR_HEADER* a = (NTFS_ATTR_HEADER*)(outRec + pos);
        DWORD bodyLen = sizeof(NTFS_STD_INFO);
        DWORD attrLen = (24 + bodyLen + 7) & ~7U;
        a->type = NTFS_ATTR_STD_INFO;
        a->length = attrLen;
        a->nonResident = 0;
        a->attrId = attrId++;
        a->res.valueLength = bodyLen;
        a->res.valueOffset = 24;
        NTFS_STD_INFO* si = (NTFS_STD_INFO*)(outRec + pos + 24);
        si->createTime = NTFS_DEFAULT_FILETIME;
        si->modifyTime = NTFS_DEFAULT_FILETIME;
        si->mftChangeTime = NTFS_DEFAULT_FILETIME;
        si->accessTime = NTFS_DEFAULT_FILETIME;
        si->fileAttrs = 0x00;
        pos += attrLen;
    }

    // 2. $FILE_NAME (0x30)
    {
        WORD wName[VFS_MAX_NAME];
        int nLen = ntfs_ascii_to_utf16(dirName, wName, VFS_MAX_NAME - 1);
        DWORD bodyLen = 66 + (DWORD)nLen * 2;
        DWORD attrLen = (24 + bodyLen + 7) & ~7U;
        NTFS_ATTR_HEADER* a = (NTFS_ATTR_HEADER*)(outRec + pos);
        a->type = NTFS_ATTR_FILENAME;
        a->length = attrLen;
        a->nonResident = 0;
        a->attrId = attrId++;
        a->res.valueLength = bodyLen;
        a->res.valueOffset = 24;
        a->res.indexedFlag = 1;

        NTFS_FILENAME_ATTR* fn = (NTFS_FILENAME_ATTR*)(outRec + pos + 24);
        fn->parentRef = parentRef;
        fn->createTime = NTFS_DEFAULT_FILETIME;
        fn->modifyTime = NTFS_DEFAULT_FILETIME;
        fn->mftChangeTime = NTFS_DEFAULT_FILETIME;
        fn->accessTime = NTFS_DEFAULT_FILETIME;
        fn->allocSize = 0;
        fn->realSize = 0;
        fn->flags = 0x10000000U; // Directory (I30_INDEX)
        fn->nameLength = (BYTE)nLen;
        fn->nameNamespace = 3;
        MemCpy(fn->name, wName, (size_t)nLen * 2);
        pos += attrLen;
    }

    // 3. $INDEX_ROOT (0x90, name="$I30") — empty resident directory index
    {
        // Header (24) + Name "$I30" (8 bytes UTF-16LE) = valueOffset 32
        // Body: NTFS_INDEX_ROOT (32 bytes) + 16-byte END INDEX_ENTRY = 48 bytes
        DWORD nameBytes = 8;
        DWORD valueOff = 24 + nameBytes; // 32
        DWORD bodyLen = sizeof(NTFS_INDEX_ROOT) + sizeof(NTFS_INDEX_ENTRY); // 32 + 16 = 48
        DWORD attrLen = (valueOff + bodyLen + 7) & ~7U; // 80
        if (pos + attrLen + 8 > vol->mftRecordSize)
            return FALSE;

        NTFS_ATTR_HEADER* a = (NTFS_ATTR_HEADER*)(outRec + pos);
        a->type = NTFS_ATTR_INDEX_ROOT;
        a->length = attrLen;
        a->nonResident = 0;
        a->nameLength = 4;
        a->nameOffset = 24;
        a->attrId = attrId++;
        a->res.valueLength = bodyLen;
        a->res.valueOffset = (WORD)valueOff;

        WORD* attrName = (WORD*)(outRec + pos + 24);
        attrName[0] = '$'; attrName[1] = 'I'; attrName[2] = '3'; attrName[3] = '0';

        NTFS_INDEX_ROOT* ir = (NTFS_INDEX_ROOT*)(outRec + pos + valueOff);
        ir->attrType = NTFS_ATTR_FILENAME;
        ir->collationRule = 1;
        ir->indexBlockSize = vol->indexBlockSize;
        ir->clustersPerIndexBlock = (BYTE)(vol->indexBlockSize / vol->clusterSize);
        if (ir->clustersPerIndexBlock == 0) ir->clustersPerIndexBlock = 1;
        ir->entriesOffset = 16;
        ir->totalSize = 16 + sizeof(NTFS_INDEX_ENTRY); // 32
        ir->allocSize = 16 + sizeof(NTFS_INDEX_ENTRY); // 32
        ir->flags = 0;

        NTFS_INDEX_ENTRY* endEnt = (NTFS_INDEX_ENTRY*)(outRec + pos + valueOff + sizeof(NTFS_INDEX_ROOT));
        endEnt->mftRef = 0;
        endEnt->entryLength = sizeof(NTFS_INDEX_ENTRY); // 16
        endEnt->keyLength = 0;
        endEnt->flags = 0x02; // Last entry

        pos += attrLen;
    }

    *(DWORD*)(outRec + pos) = NTFS_ATTR_END;
    pos += 8;
    hdr->usedSize = pos;
    hdr->nextAttrId = attrId;
    return TRUE;
}

BOOL NTFS_CreateDir(NTFS_VOLUME* vol, const char* relPath)
{
    QWORD existMft = 0;
    BOOL existIsDir = FALSE;
    if (ntfs_resolve_path(vol, relPath, &existMft, &existIsDir))
        return existIsDir; // Already exists: OK if dir, fail if file

    QWORD parentMft = NTFS_MFT_ROOT;
    char leafName[VFS_MAX_NAME];
    if (!ntfs_split_parent(vol, relPath, &parentMft, leafName))
        return FALSE;

    BYTE* parentRec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!parentRec) return FALSE;
    if (!ntfs_read_mft_record(vol, parentMft, parentRec))
    {
        FreeMemory(parentRec);
        return FALSE;
    }
    WORD parentSeq = ((NTFS_MFT_HEADER*)parentRec)->sequenceNumber;
    QWORD parentRef = (parentMft & 0x0000FFFFFFFFFFFFULL) | ((QWORD)parentSeq << 48);
    FreeMemory(parentRec);

    QWORD newMft = 0;
    if (!ntfs_mft_bitmap_alloc(vol, &newMft))
        return FALSE;

    BYTE* dirRec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!dirRec)
    {
        ntfs_mft_bitmap_free(vol, newMft);
        return FALSE;
    }

    WORD seqNum = 1;
    if (!ntfs_build_dir_mft_record(vol, newMft, seqNum, parentRef, leafName, dirRec) ||
        !ntfs_write_mft_record(vol, newMft, dirRec))
    {
        FreeMemory(dirRec);
        ntfs_mft_bitmap_free(vol, newMft);
        return FALSE;
    }
    FreeMemory(dirRec);

    QWORD dirMftRef = (newMft & 0x0000FFFFFFFFFFFFULL) | ((QWORD)seqNum << 48);
    if (!ntfs_dir_insert_entry(vol, parentMft, dirMftRef, leafName, 0, 0, TRUE))
    {
        ntfs_mft_bitmap_free(vol, newMft);
        return FALSE;
    }
    return TRUE;
}

BOOL NTFS_DeleteDir(NTFS_VOLUME* vol, const char* relPath)
{
    QWORD parentMft = NTFS_MFT_ROOT;
    char leafName[VFS_MAX_NAME];
    if (!ntfs_split_parent(vol, relPath, &parentMft, leafName))
        return FALSE;

    QWORD targetMft = 0;
    BOOL isDir = FALSE;
    if (!ntfs_resolve_path(vol, relPath, &targetMft, &isDir) || !isDir || targetMft < 16)
        return FALSE;

    if (!ntfs_dir_update_or_remove(vol, parentMft, leafName, TRUE, 0, 0))
        return FALSE;

    BYTE* dirRec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (dirRec && ntfs_read_mft_record(vol, targetMft, dirRec))
    {
        NTFS_ATTR_HEADER* iaAttr = ntfs_find_attr(dirRec, vol->mftRecordSize, NTFS_ATTR_INDEX_ALLOC, FALSE);
        if (iaAttr && iaAttr->nonResident)
        {
            NTFS_RUN runs[NTFS_MAX_RUNS];
            int rc = ntfs_decode_runs((BYTE*)iaAttr + iaAttr->nonRes.runOffset,
                                      iaAttr->length - iaAttr->nonRes.runOffset,
                                      runs, NTFS_MAX_RUNS);
            ntfs_free_runs(vol, runs, rc);
        }
        NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)dirRec;
        hdr->flags = 0;
        hdr->sequenceNumber++;
        ntfs_write_mft_record(vol, targetMft, dirRec);
    }
    if (dirRec) FreeMemory(dirRec);

    ntfs_mft_bitmap_free(vol, targetMft);
    return TRUE;
}
