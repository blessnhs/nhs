#include "blockdev.h"
#include "../STORAGE/ahci.h"
#include "../STORAGE/nvme.h"
#include "../HardDisk.h"
#include "../USB/devicemanager.h"
#include "../USB/array.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Synchronization.h"

extern array(disk_t*) disks;

static BLOCKDEV g_blockDevs[BLOCKDEV_MAX_DEVICES];
static int g_blockDevCount = 0;
static SPINLOCK g_cacheLock;

const char* BlockDev_BusName(BLOCKDEV_BUS bus)
{
    switch (bus)
    {
        case BLOCKDEV_BUS_SATA: return "SATA";
        case BLOCKDEV_BUS_IDE:  return "IDE";
        case BLOCKDEV_BUS_USB:  return "USB";
        case BLOCKDEV_BUS_NVME: return "NVMe";
        case BLOCKDEV_BUS_NET:  return "Network";
        default:                return "DISK";
    }
}

static BOOL nvme_read(BLOCKDEV* dev, QWORD lba, DWORD count, void* buf)
{
    return nvme_readSectors(dev->index, lba, count, buf);
}

static BOOL nvme_write(BLOCKDEV* dev, QWORD lba, DWORD count, const void* buf)
{
    return nvme_writeSectors(dev->index, lba, count, buf);
}

static BOOL sata_read(BLOCKDEV* dev, QWORD lba, DWORD count, void* buf)
{
    return ahci_readSectors(dev->index, lba, count, buf);
}

static BOOL sata_write(BLOCKDEV* dev, QWORD lba, DWORD count, const void* buf)
{
    return ahci_writeSectors(dev->index, lba, count, buf);
}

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

static BOOL usb_read(BLOCKDEV* dev, QWORD lba, DWORD count, void* buf)
{
    disk_t* disk = (disk_t*)dev->ctx;
    if (!disk || disk->ejected || !disk->type || !disk->type->readSectors)
        return FALSE;
    return (disk->type->readSectors((uint32_t)lba, buf, count, disk) == CE_GOOD) ? TRUE : FALSE;
}

static BOOL usb_write(BLOCKDEV* dev, QWORD lba, DWORD count, const void* buf)
{
    disk_t* disk = (disk_t*)dev->ctx;
    if (!disk || disk->ejected || !disk->type || !disk->type->writeSectors)
        return FALSE;
    return (disk->type->writeSectors((uint32_t)lba, buf, count, disk) == CE_GOOD) ? TRUE : FALSE;
}

static void addBlockDev(const BLOCKDEV* tmpl)
{
    if (g_blockDevCount >= BLOCKDEV_MAX_DEVICES)
        return;
    g_blockDevs[g_blockDevCount] = *tmpl;
    g_blockDevs[g_blockDevCount].id = g_blockDevCount;
    g_blockDevCount++;
}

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
    MemSet(g_blockDevs, 0, sizeof(g_blockDevs));

    // 0. Scan all NVMe SSD drives
    int nvmeCount = nvme_getDriveCount();
    int i;
    for (i = 0; i < nvmeCount; i++)
    {
        QWORD sectors = nvme_getDriveSectorCount(i);
        if (sectors == 0)
            continue;
        BLOCKDEV bd;
        MemSet(&bd, 0, sizeof(bd));
        bd.bus = BLOCKDEV_BUS_NVME;
        bd.sectorSize = 512;
        bd.totalSectors = sectors;
        bd.index = i;
        SPrintf(bd.name, "NVME%d", i);
        const char* m = nvme_getDriveModel(i);
        if (m && m[0])
            MemCpy(bd.model, m, 40);
        else
            SPrintf(bd.model, "NVMe SSD %d", i);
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
        MemSet(&bd, 0, sizeof(bd));
        bd.bus = BLOCKDEV_BUS_SATA;
        bd.sectorSize = 512;
        bd.totalSectors = sectors;
        bd.index = i;
        SPrintf(bd.name, "SATA%d", i);
        const char* m = ahci_getDriveModel(i);
        if (m && m[0])
            MemCpy(bd.model, m, 40);
        else
            SPrintf(bd.model, "SATA Disk %d", i);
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
            MemSet(&hddInfo, 0, sizeof(hddInfo));
            if (ReadHDDInformation(kPrim[i], kMast[i], &hddInfo) && hddInfo.dwTotalSectors > 0)
            {
                BLOCKDEV bd;
                MemSet(&bd, 0, sizeof(bd));
                bd.bus = BLOCKDEV_BUS_IDE;
                bd.sectorSize = 512;
                bd.totalSectors = hddInfo.dwTotalSectors;
                bd.bPrimary = kPrim[i];
                bd.bMaster = kMast[i];
                SPrintf(bd.name, "%s", kIdeNames[i]);
                MemCpy(bd.model, hddInfo.vwModelNumber, 40);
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
        MemSet(&bd, 0, sizeof(bd));
        bd.bus = BLOCKDEV_BUS_USB;
        bd.sectorSize = (disk->sectorSize != 0) ? (DWORD)disk->sectorSize : 512;
        bd.totalSectors = (disk->size != 0) ? (disk->size / bd.sectorSize) : 0;
        bd.ctx = disk;
        bd.index = usbIdx;
        SPrintf(bd.name, "USB%d", usbIdx);
        if (disk->port && disk->port->name[0])
            SPrintf(bd.model, "USB MSD (%s)", disk->port->name);
        else
            SPrintf(bd.model, "USB Mass Storage %d", usbIdx);
        bd.readSectors = usb_read;
        bd.writeSectors = usb_write;
        addBlockDev(&bd);
        usbIdx++;
    }
}

int BlockDev_GetCount(void)
{
    return g_blockDevCount;
}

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

static DWORD bcache_slot(const BLOCKDEV* dev, QWORD line)
{
    return (DWORD)((line ^ (line >> 10) ^ ((QWORD)dev->id * 389)) % BCACHE_LINES);
}

void BlockDev_DropCache(void)
{
    LockForSpinLock(&g_cacheLock);
    MemSet(g_cacheDev, 0, sizeof(g_cacheDev));
    g_cacheGen++;
    UnlockForSpinLock(&g_cacheLock);
}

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
        if (hit) MemCpy(out, data + in * 512, (int)n * 512);
        DWORD gen = g_cacheGen;
        UnlockForSpinLock(&g_cacheLock);
        if (!hit)
        {
            if (!tmp) tmp = (BYTE*)AllocateMemory(BCACHE_SECTORS * 512);
            ok = tmp && dev->readSectors(dev, line * BCACHE_SECTORS, BCACHE_SECTORS, tmp);
            if (ok)
            {
                MemCpy(out, tmp + in * 512, (int)n * 512);
                LockForSpinLock(&g_cacheLock);
                if (gen == g_cacheGen)
                {
                    MemCpy(data, tmp, BCACHE_SECTORS * 512);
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
static BOOL bounce_io(BLOCKDEV* dev, QWORD lba, DWORD count, BYTE* buf, BOOL write)
{
    BYTE* low = (BYTE*)AllocateMemory(BOUNCE_SECTORS * 512);
    BOOL ok = low != NULL;
    while (ok && count > 0)
    {
        DWORD n = count > BOUNCE_SECTORS ? BOUNCE_SECTORS : count;
        if (write) MemCpy(low, buf, (int)(n * 512));
        ok = write ? BlockDev_Write(dev, lba, n, low) : BlockDev_Read(dev, lba, n, low);
        if (ok && !write) MemCpy(buf, low, (int)(n * 512));
        lba += n;
        buf += (QWORD)n * 512;
        count -= n;
    }
    if (low) FreeMemory(low);
    return ok;
}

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
        ((lba + count + BCACHE_SECTORS - 1) & ~(QWORD)(BCACHE_SECTORS - 1)) <= dev->totalSectors &&
        bcache_read(dev, lba, count, (BYTE*)buf))
        return TRUE;
    return dev->readSectors(dev, lba, count, buf);
}

BOOL BlockDev_Write(BLOCKDEV* dev, QWORD lba, DWORD count, const void* buf)
{
    if (buf && dev && IsHighMemory(buf))
        return bounce_io(dev, lba, count, (BYTE*)buf, TRUE);
    if (!dev || !dev->writeSectors || !buf || count == 0)
        return FALSE;
    bcache_forget(dev, lba, count);
    BOOL ok = dev->writeSectors(dev, lba, count, buf);
    bcache_forget(dev, lba, count);
    return ok;
}

static BOOL isDirectFilesystemBootSector(const BYTE* sec)
{
    if (sec[510] != 0x55 || sec[511] != 0xAA)
        return FALSE;
    // NTFS
    if (MemCmp(sec + 3, "NTFS    ", 8) == 0)
        return TRUE;
    // exFAT / FAT64
    if (MemCmp(sec + 3, "EXFAT   ", 8) == 0)
        return TRUE;
    // FAT32 / FAT16 / FAT12
    if (MemCmp(sec + 82, "FAT32", 5) == 0 ||
        MemCmp(sec + 54, "FAT16", 5) == 0 ||
        MemCmp(sec + 54, "FAT12", 5) == 0 ||
        MemCmp(sec + 54, "FAT", 3) == 0)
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
            if (MemCmp(hdr->signature, "EFI PART", 8) == 0 &&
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
