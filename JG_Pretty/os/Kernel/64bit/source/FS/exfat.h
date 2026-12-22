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
    char      label[32];
} EXFAT_VOLUME;

BOOL EXFAT_Probe(BLOCKDEV* dev, QWORD partStartLBA);
BOOL EXFAT_Mount(EXFAT_VOLUME* vol, BLOCKDEV* dev, QWORD partStartLBA, QWORD sectorCount);
int  EXFAT_ListDir(EXFAT_VOLUME* vol, const char* relPath, VFS_DIRENTRY* entries, int maxEntries);
BOOL EXFAT_ReadFile(EXFAT_VOLUME* vol, const char* relPath, void* buf, QWORD maxLen, QWORD* outRead);
BOOL EXFAT_ReadFileAt(EXFAT_VOLUME* vol, const char* relPath, QWORD offset, void* buf, QWORD maxLen, QWORD* outRead);
BOOL EXFAT_WriteFile(EXFAT_VOLUME* vol, const char* relPath, const void* buf, QWORD len);
BOOL EXFAT_DeleteFile(EXFAT_VOLUME* vol, const char* relPath);
BOOL EXFAT_CreateDir(EXFAT_VOLUME* vol, const char* relPath);
BOOL EXFAT_DeleteDir(EXFAT_VOLUME* vol, const char* relPath);

#endif /* __FS_EXFAT_H__ */
