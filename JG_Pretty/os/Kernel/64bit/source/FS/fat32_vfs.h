/**
 *  파일 : FS/fat32_vfs.h
 *
 *  전체 기능 : FAT 볼륨 구조체와 함수 선언
 */
#ifndef __FS_FAT32_VFS_H__
#define __FS_FAT32_VFS_H__

#include "vfs.h"
#include "blockdev.h"

typedef struct tagFatVol
{
    BLOCKDEV* dev;
    QWORD     partStartLBA;
    BOOL      isFAT32;
    DWORD     bytesPerSector;
    DWORD     sectorsPerCluster;
    DWORD     clusterSize;
    DWORD     reservedSectors;
    DWORD     numFATs;
    DWORD     fatSizeSectors;
    DWORD     rootEntryCount;
    DWORD     rootDirSectors;
    DWORD     fatStartLBA;
    DWORD     rootDirStartLBA;   // FAT16 fixed root
    DWORD     dataStartLBA;
    DWORD     rootCluster;       // FAT32 root cluster
    DWORD     totalClusters;
    DWORD     nextAllocCluster;  // Hint for fast linear cluster allocation
    DWORD     fsInfoSector;      // 0 = nothing (more) to do
    DWORD     freeSeq;           // Counts how often clusters were given back
    DWORD     seqFirst;          // Where the last sequential read stopped (0 = unknown)
    DWORD     seqCluster;
    QWORD     seqIndex;
    BOOL      scanError;         // The last FATVFS_ListDir could not read the whole directory
    BOOL      freeKnown;         // The FAT did not change since freeClusters was counted
    DWORD     freeClusters;
    char      label[32];
} FAT_VOLUME;

BOOL FATVFS_Probe(BLOCKDEV* dev, QWORD partStartLBA, BOOL* outIsFAT32);
BOOL FATVFS_Mount(FAT_VOLUME* vol, BLOCKDEV* dev, QWORD partStartLBA, QWORD sectorCount);
int  FATVFS_ListDir(FAT_VOLUME* vol, const char* relPath, VFS_DIRENTRY* entries, int maxEntries);
BOOL FATVFS_ReadFile(FAT_VOLUME* vol, const char* relPath, void* buf, QWORD maxLen, QWORD* outRead);
BOOL FATVFS_ReadFileAt(FAT_VOLUME* vol, const char* relPath, QWORD offset, void* buf, QWORD maxLen, QWORD* outRead);
BOOL FATVFS_WriteFile(FAT_VOLUME* vol, const char* relPath, const void* buf, QWORD len);
BOOL FATVFS_UpdateBegin(FAT_VOLUME* vol, const char* relPath, VFS_WRITE_JOB* job);
BOOL FATVFS_WriteBegin(FAT_VOLUME* vol, QWORD len, VFS_WRITE_JOB* job);
BOOL FATVFS_WriteChunk(FAT_VOLUME* vol, const VFS_WRITE_JOB* job, QWORD offset, const void* buf, DWORD len);
BOOL FATVFS_WriteCommit(FAT_VOLUME* vol, const char* relPath, VFS_WRITE_JOB* job);
void FATVFS_WriteAbort(FAT_VOLUME* vol, VFS_WRITE_JOB* job);
BOOL FATVFS_Stat(FAT_VOLUME* vol, const char* relPath, VFS_DIRENTRY* out);
BOOL FATVFS_DeleteFile(FAT_VOLUME* vol, const char* relPath);
BOOL FATVFS_CreateDir(FAT_VOLUME* vol, const char* relPath);
QWORD FATVFS_GetFreeBytes(FAT_VOLUME* vol);
BOOL FATVFS_Rename(FAT_VOLUME* vol, const char* oldPath, const char* newPath);
BOOL FATVFS_DeleteDir(FAT_VOLUME* vol, const char* relPath);
int  FATVFS_GetFileSectorMap(FAT_VOLUME* vol, const char* relPath, QWORD* outLBAs, int maxSectors);

#endif /* __FS_FAT32_VFS_H__ */
