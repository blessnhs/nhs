/**
 *  파일 : FS/ext4.h
 *
 *  전체 기능 : ext2/3/4 볼륨 구조체와 함수 선언 (읽기 전용)
 */
#ifndef __FS_EXT4_H__
#define __FS_EXT4_H__

#include "vfs.h"
#include "blockdev.h"

// Linux ext2 / ext3 / ext4, read only
typedef struct tagExtVolume
{
    BLOCKDEV* dev;
    QWORD     partStartLBA;
    QWORD     blocksCount;
    QWORD     freeBlocks;      // From the superblock
    DWORD     blockSize;
    DWORD     blocksPerGroup;
    DWORD     inodesPerGroup;
    DWORD     inodesCount;
    DWORD     inodeSize;
    DWORD     descSize;
    DWORD     firstDataBlock;
    DWORD     firstMetaBg;
    DWORD     incompat;
    int       version;         // 2, 3 or 4
    BOOL      needsRecovery;   // Not unmounted cleanly in Linux: the newest changes are only in the journal
    BOOL      scanError;       // The last EXT_ListDir could not read the whole directory
    char      label[32];
} EXT_VOLUME;

BOOL EXT_Probe(BLOCKDEV* dev, QWORD partStartLBA);
BOOL EXT_Mount(EXT_VOLUME* vol, BLOCKDEV* dev, QWORD partStartLBA, QWORD sectorCount);
int  EXT_ListDir(EXT_VOLUME* vol, const char* relPath, VFS_DIRENTRY* entries, int maxEntries);
BOOL EXT_ReadFileAt(EXT_VOLUME* vol, const char* relPath, QWORD offset, void* buf, QWORD maxLen, QWORD* outRead);
BOOL EXT_Stat(EXT_VOLUME* vol, const char* relPath, VFS_DIRENTRY* out);

#endif /* __FS_EXT4_H__ */
