/**
 *  파일 : FS/blockdev.h
 *
 *  전체 기능 : 디스크와 파티션의 구조체, 섹터 읽기/쓰기 함수 선언
 */
#ifndef __FS_BLOCKDEV_H__
#define __FS_BLOCKDEV_H__

#include "../Types.h"

#define BLOCKDEV_MAX_DEVICES    24
#define BLOCKDEV_MAX_PARTITIONS 32

typedef enum
{
    BLOCKDEV_BUS_SATA = 0,
    BLOCKDEV_BUS_IDE  = 1,
    BLOCKDEV_BUS_USB  = 2,
    BLOCKDEV_BUS_NVME = 3,
    BLOCKDEV_BUS_NET  = 4,
    BLOCKDEV_BUS_DRIVER = 5     // a disk that a driver file (.sys) registered
} BLOCKDEV_BUS;

typedef struct tagBlockDev
{
    int          id;
    BLOCKDEV_BUS bus;
    char         name[24];
    char         model[44];
    DWORD        sectorSize;
    QWORD        totalSectors;
    void*        ctx;
    int          index;
    BOOL         bPrimary;
    BOOL         bMaster;
    BOOL         bReadOnly;      // vfs.c: nothing on this disk may be changed
    BOOL (*readSectors)(struct tagBlockDev* dev, QWORD lba, DWORD count, void* buf);
    BOOL (*writeSectors)(struct tagBlockDev* dev, QWORD lba, DWORD count, const void* buf);
} BLOCKDEV;

typedef struct tagPartitionInfo
{
    BLOCKDEV* dev;
    QWORD     startLBA;
    QWORD     sectorCount;
    BYTE      mbrType;
    BOOL      isGPT;
    int       partIndex;
} PARTITION_INFO;

void BlockDev_ScanAll(void);
int  BlockDev_GetCount(void);
BLOCKDEV* BlockDev_Get(int index);
const char* BlockDev_BusName(BLOCKDEV_BUS bus);

BOOL BlockDev_Read(BLOCKDEV* dev, QWORD lba, DWORD count, void* buf);
BOOL BlockDev_Write(BLOCKDEV* dev, QWORD lba, DWORD count, const void* buf);
BOOL BlockDev_IdeReadOnly(BOOL primary, BOOL master);

// Forget cached sectors. Needed after writing to a disk without BlockDev_Write.
void BlockDev_DropCache(void);

// Partition table scanner (GPT, MBR, or Superfloppy LBA 0)
int BlockDev_ScanPartitions(BLOCKDEV* dev, PARTITION_INFO* outParts, int maxParts);

#endif /* __FS_BLOCKDEV_H__ */
