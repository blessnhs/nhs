/**
 *  파일 : FS/exfat.h
 *
 *  전체 기능 : exFAT 볼륨 구조체와 함수 선언
 */
#ifndef __FS_EXFAT_H__
#define __FS_EXFAT_H__

#include "vfs.h"
#include "blockdev.h"

typedef struct tagExfatVolume
{
    BLOCKDEV* dev;
    QWORD     partStartLBA;
    QWORD     volumeLength;
    DWORD     bytesPerSector;
    DWORD     sectorsPerCluster;
    DWORD     clusterSize;
    DWORD     fatOffset;
    DWORD     fatLength;
    DWORD     clusterHeapOffset;
    DWORD     clusterCount;
    DWORD     rootCluster;
    DWORD     bitmapCluster;
    QWORD     bitmapLength;
    DWORD     freeSeq;       // Counts how often clusters were given back
    DWORD     seqFirst;      // Where the last sequential read stopped (0 = unknown)
    DWORD     seqCluster;
    QWORD     seqIndex;
    BOOL      scanError;     // The last EXFAT_ListDir could not read the whole directory
    BOOL      freeKnown;     // freeClusters was counted and is kept up to date
    DWORD     freeClusters;
    char      label[32];
} EXFAT_VOLUME;

BOOL EXFAT_Probe(BLOCKDEV* dev, QWORD partStartLBA);
BOOL EXFAT_Mount(EXFAT_VOLUME* vol, BLOCKDEV* dev, QWORD partStartLBA, QWORD sectorCount);
int  EXFAT_ListDir(EXFAT_VOLUME* vol, const char* relPath, VFS_DIRENTRY* entries, int maxEntries);
BOOL EXFAT_ReadFile(EXFAT_VOLUME* vol, const char* relPath, void* buf, QWORD maxLen, QWORD* outRead);
BOOL EXFAT_ReadFileAt(EXFAT_VOLUME* vol, const char* relPath, QWORD offset, void* buf, QWORD maxLen, QWORD* outRead);
BOOL EXFAT_WriteFile(EXFAT_VOLUME* vol, const char* relPath, const void* buf, QWORD len);
BOOL EXFAT_UpdateBegin(EXFAT_VOLUME* vol, const char* relPath, VFS_WRITE_JOB* job);
BOOL EXFAT_WriteBegin(EXFAT_VOLUME* vol, QWORD len, VFS_WRITE_JOB* job);
BOOL EXFAT_WriteChunk(EXFAT_VOLUME* vol, const VFS_WRITE_JOB* job, QWORD offset, const void* buf, QWORD len);
BOOL EXFAT_WriteCommit(EXFAT_VOLUME* vol, const char* relPath, VFS_WRITE_JOB* job);
void EXFAT_WriteAbort(EXFAT_VOLUME* vol, VFS_WRITE_JOB* job);
BOOL EXFAT_Stat(EXFAT_VOLUME* vol, const char* relPath, VFS_DIRENTRY* out);
BOOL EXFAT_DeleteFile(EXFAT_VOLUME* vol, const char* relPath);
BOOL EXFAT_CreateDir(EXFAT_VOLUME* vol, const char* relPath);
QWORD EXFAT_GetFreeBytes(EXFAT_VOLUME* vol);
BOOL EXFAT_Rename(EXFAT_VOLUME* vol, const char* oldPath, const char* newPath);
BOOL EXFAT_DeleteDir(EXFAT_VOLUME* vol, const char* relPath);

#endif /* __FS_EXFAT_H__ */
