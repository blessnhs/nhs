/**
 *  파일 : FS/ntfs.h
 *
 *  전체 기능 : NTFS 볼륨 구조체와 함수 선언
 */
#ifndef __FS_NTFS_H__
#define __FS_NTFS_H__

#include "vfs.h"
#include "blockdev.h"

#define NTFS_MAX_RUNS 256

typedef struct
{
    QWORD lcn;
    QWORD length; // in clusters
} NTFS_RUN;

typedef struct tagNtfsVolume
{
    BLOCKDEV* dev;
    QWORD     partStartLBA;
    QWORD     totalSectors;
    DWORD     bytesPerSector;
    DWORD     sectorsPerCluster;
    DWORD     clusterSize;
    QWORD     totalClusters;
    QWORD     mftCluster;
    QWORD     mftMirrCluster;
    DWORD     mftRecordSize;
    DWORD     indexBlockSize;
    char      label[32];

    // Cached $MFT data runs so any MFT record number can be addressed
    NTFS_RUN  mftRuns[NTFS_MAX_RUNS];
    int       mftRunCount;
    QWORD     mftSizeBytes;

    // Cached $Bitmap (MFT #6) data runs for cluster allocation/free
    NTFS_RUN  bmpRuns[NTFS_MAX_RUNS];
    int       bmpRunCount;
    QWORD     bmpSizeBytes;

    BOOL      mftFragmented;   // $MFT has an $ATTRIBUTE_LIST: it cannot grow here
    QWORD     allocHint;       // Where to look for free clusters / MFT records
    QWORD     mftHint;
    BOOL      freeKnown;       // freeClusters was counted and is kept up to date
    QWORD     freeClusters;
    BOOL      scanError;       // The last NTFS_ListDir could not read the whole directory
} NTFS_VOLUME;

BOOL NTFS_Probe(BLOCKDEV* dev, QWORD partStartLBA);
BOOL NTFS_Mount(NTFS_VOLUME* vol, BLOCKDEV* dev, QWORD partStartLBA, QWORD sectorCount);
int  NTFS_ListDir(NTFS_VOLUME* vol, const char* relPath, VFS_DIRENTRY* entries, int maxEntries);
BOOL NTFS_ReadFile(NTFS_VOLUME* vol, const char* relPath, void* buf, QWORD maxLen, QWORD* outRead);
BOOL NTFS_ReadFileAt(NTFS_VOLUME* vol, const char* relPath, QWORD offset, void* buf, QWORD maxLen, QWORD* outRead);
BOOL NTFS_WriteFile(NTFS_VOLUME* vol, const char* relPath, const void* buf, QWORD len);
BOOL NTFS_UpdateBegin(NTFS_VOLUME* vol, const char* relPath, VFS_WRITE_JOB* job);
BOOL NTFS_WriteBegin(NTFS_VOLUME* vol, QWORD len, VFS_WRITE_JOB* job);
BOOL NTFS_WriteChunk(NTFS_VOLUME* vol, const VFS_WRITE_JOB* job, QWORD offset, const void* buf, QWORD len);
BOOL NTFS_WriteCommit(NTFS_VOLUME* vol, const char* relPath, VFS_WRITE_JOB* job);
void NTFS_WriteAbort(NTFS_VOLUME* vol, VFS_WRITE_JOB* job);
BOOL NTFS_Stat(NTFS_VOLUME* vol, const char* relPath, VFS_DIRENTRY* out);
BOOL NTFS_DeleteFile(NTFS_VOLUME* vol, const char* relPath);
BOOL NTFS_CreateDir(NTFS_VOLUME* vol, const char* relPath);
QWORD NTFS_GetFreeBytes(NTFS_VOLUME* vol);
BOOL NTFS_Rename(NTFS_VOLUME* vol, const char* oldPath, const char* newPath);
BOOL NTFS_DeleteDir(NTFS_VOLUME* vol, const char* relPath);

#endif /* __FS_NTFS_H__ */
