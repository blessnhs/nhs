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
} NTFS_VOLUME;

BOOL NTFS_Probe(BLOCKDEV* dev, QWORD partStartLBA);
BOOL NTFS_Mount(NTFS_VOLUME* vol, BLOCKDEV* dev, QWORD partStartLBA, QWORD sectorCount);
int  NTFS_ListDir(NTFS_VOLUME* vol, const char* relPath, VFS_DIRENTRY* entries, int maxEntries);
BOOL NTFS_ReadFile(NTFS_VOLUME* vol, const char* relPath, void* buf, QWORD maxLen, QWORD* outRead);
BOOL NTFS_ReadFileAt(NTFS_VOLUME* vol, const char* relPath, QWORD offset, void* buf, QWORD maxLen, QWORD* outRead);
BOOL NTFS_WriteFile(NTFS_VOLUME* vol, const char* relPath, const void* buf, QWORD len);
BOOL NTFS_DeleteFile(NTFS_VOLUME* vol, const char* relPath);
BOOL NTFS_CreateDir(NTFS_VOLUME* vol, const char* relPath);
BOOL NTFS_DeleteDir(NTFS_VOLUME* vol, const char* relPath);

#endif /* __FS_NTFS_H__ */
