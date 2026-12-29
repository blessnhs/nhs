/**
 *  파일 : FS/vfs.h
 *
 *  전체 기능 : 가상 파일 시스템의 구조체(드라이브, 파일 정보, 쓰기 상태)와 함수 선언
 */
#ifndef __FS_VFS_H__
#define __FS_VFS_H__

#include "../Types.h"
#include "blockdev.h"

#define VFS_MAX_VOLUMES     16
#define VFS_MAX_NAME        260     // bytes of UTF-8 with the 0: 86 Korean letters
#define VFS_MAX_PATH        512
#define VFS_MAX_DIR_ENTRIES 128

typedef enum
{
    VFS_FS_UNKNOWN = 0,
    VFS_FS_NTFS    = 1,
    VFS_FS_EXFAT   = 2,
    VFS_FS_FAT32   = 3,
    VFS_FS_FAT16   = 4,
    VFS_FS_EXT     = 5,    // Linux ext2/3/4, read only
    VFS_FS_SMB     = 6     // a shared folder of another computer (smb.c)
} VFS_FSTYPE;

typedef struct tagVfsDirEntry
{
    char  name[VFS_MAX_NAME];
    BOOL  isDir;
    QWORD size;
    QWORD mtime;          // last change: seconds since 1970 as the local clock showed them, 0 = unknown
    BOOL  isLink;         // a symbolic link: the rest tells about what it leads to
} VFS_DIRENTRY;

// A file that is being written: the space is reserved, but the file is not in its directory yet
typedef struct tagVfsWriteJob
{
    QWORD len;
    void* map;            // FAT/exFAT: cluster numbers, NTFS: runs (or the data itself if it is very small)
    DWORD count;
    BOOL  contiguous;
    DWORD seq;            // update of an existing file: state of the volume the map was made for
} VFS_WRITE_JOB;

typedef struct tagVfsVolumeInfo
{
    char         letter;          // 'C', 'D', 'E', ...
    VFS_FSTYPE   fsType;
    const char*  fsTypeName;      // "NTFS", "exFAT", "FAT32", "FAT16", "ext4"
    BLOCKDEV_BUS bus;
    const char*  busName;         // "SATA", "IDE", "USB"
    char         devName[24];
    char         label[32];
    QWORD        startLBA;
    QWORD        sectorCount;
    QWORD        sizeMB;
    BOOL         isSystemDefault; // TRUE for default NTFS volume (or first volume)
    BYTE         readOnly;        // VFS_RO_...: why nothing can be saved, 0 = it can
} VFS_VOLUME_INFO;

#define VFS_RO_FILESYSTEM  1      // this file system is only read (ext4)
#define VFS_RO_PROTECTED   2      // the user protects the built-in disks
#define VFS_RO_HIBERNATED  3      // Windows sleeps on this PC and expects its disks unchanged

#define VFS_GUARD_OFF      0      // write everywhere, also below a sleeping Windows
#define VFS_GUARD_AUTO     1      // the built-in disks are read only while Windows sleeps on them
#define VFS_GUARD_ALL      2      // the built-in disks are read only
void VFS_SetGuard(int mode);

// A disk with its partitions, also those that cannot be opened
typedef struct tagVfsPart
{
    char  letter;                 // 0 = not opened
    BYTE  readOnly;
    char  fs[14];                 // "NTFS", "BitLocker", "" = unknown
    QWORD sizeMB;
} VFS_PART;

typedef struct tagDiskHealth
{
    int   status;                 // 0 = unknown, 1 = good, 2 = watch it, 3 = failing
    int   temperature;            // Celsius, -1 = unknown
    int   lifeLeft;               // percent of an SSD, -1 = unknown
    int   ssd;                    // 1 = SSD, 0 = hard disk, -1 = unknown
    QWORD hours;                  // switched on, (QWORD)-1 = unknown
    QWORD badSectors;             // SATA: replaced, NVMe: media errors
    QWORD weakSectors;            // SATA: waiting to be read or replaced
} DISKHEALTH;

typedef struct tagVfsDiskInfo
{
    char       name[24], model[44], bus[12];
    QWORD      sizeMB;
    DISKHEALTH health;
    int        partCount;
    VFS_PART   parts[VFS_MAX_VOLUMES];
} VFS_DISK_INFO;
BOOL VFS_GetDisk(int index, VFS_DISK_INFO* out);

void  VFS_Initialize(void);
void  VFS_RescanAll(void);
struct disk;
void  VFS_AttachUSBDisk(struct disk* disk);
void  VFS_DetachUSBDisk(struct disk* disk);
void  VFS_DetachDriverDisk(const void* disk);
BOOL  VFS_EjectUSB(char drive);
BOOL  VFS_IsInitialized(void);
DWORD VFS_GetGeneration(void);
DWORD VFS_GetDriverFolderChanges(void);         // counts the files written below X:/WinApps/Drivers
int   VFS_GetVolumeCount(void);
int   VFS_CopyVolumeSnapshot(VFS_VOLUME_INFO* volumes);
int   VFS_CopyAllVolumes(VFS_VOLUME_INFO* volumes);    // with the shared folders of other computers
void  VFS_VolumesChanged(void);
BOOL VFS_GetVolumeInfo(int index, VFS_VOLUME_INFO* outInfo);
char VFS_GetDefaultDriveLetter(void);
// Free and total bytes of the volume that path is on. FALSE if there is no such volume or it cannot be read.
BOOL VFS_GetSpace(const char* path, QWORD* outFree, QWORD* outTotal);
DWORD VFS_CountClearBits(const BYTE* bits, DWORD count);

// Path format: "C:/dir/file.txt" or "C:\dir\file.txt" or "/file.txt" (uses default drive)
int  VFS_ListDir(const char* path, VFS_DIRENTRY* entries, int maxEntries);
QWORD VFS_GetFileSize(const char* path);
BOOL VFS_ReadFile(const char* path, void* buf, QWORD maxLen, QWORD* outBytesRead);
BOOL VFS_ReadFileAt(const char* path, QWORD offset, void* buf, QWORD maxLen, QWORD* outBytesRead);
BOOL VFS_WriteFile(const char* path, const void* buf, QWORD len);
BOOL VFS_WriteNewFile(const char* path, const void* buf, QWORD len);
BOOL VFS_CreateNewDir(const char* path);

// Write a file in pieces (all but the last one a multiple of 4096 bytes). It appears when it is closed.
typedef struct tagVfsWriter
{
    VFS_WRITE_JOB job;
    QWORD         pos;
    BOOL          open;
    char          rel[VFS_MAX_PATH];
    // The volume
    VFS_FSTYPE    fsType;
    QWORD         startLBA;
    QWORD         sectorCount;
    char          devName[24];
    void*         disk;
} VFS_WRITER;

BOOL VFS_WriterOpen(VFS_WRITER* w, const char* path, QWORD len);
BOOL VFS_WriterWrite(VFS_WRITER* w, const void* buf, QWORD len);
BOOL VFS_WriterClose(VFS_WRITER* w);
void VFS_WriterAbort(VFS_WRITER* w);

// Big files that are filled in any order (downloads). Reserve makes a file of this size; what is in it is
// undefined until it is written. The updater then writes anywhere inside an existing file without changing its size.
BOOL VFS_ReserveFile(const char* path, QWORD len);
BOOL VFS_UpdaterOpen(VFS_WRITER* w, const char* path);
BOOL VFS_UpdaterWriteAt(VFS_WRITER* w, QWORD offset, const void* buf, QWORD len);
void VFS_UpdaterClose(VFS_WRITER* w);

// Dates of files. The clock of the computer runs in local time; NTFS and ext4 store UTC.
#define VFS_UTC_OFFSET   (9 * 3600)      // Korea
#define VFS_NT_EPOCH     11644473600ULL  // seconds from 1601 to 1970
QWORD VFS_Now(void);
QWORD VFS_FromDosTime(DWORD dosTime);    // date << 16 | time
DWORD VFS_ToDosTime(QWORD seconds);
QWORD VFS_FromNtTime(QWORD fileTime);
QWORD VFS_ToNtTime(QWORD seconds);

BOOL VFS_Stat(const char* path, VFS_DIRENTRY* out);
VFS_DIRENTRY* VFS_ListDirAll(const char* path, int* outCount);
BOOL VFS_DeleteFile(const char* path);
BOOL VFS_CreateDir(const char* path);
BOOL VFS_DeleteDir(const char* path);
BOOL VFS_IsDirectory(const char* path);
// Another name or another folder on the same drive. The data stays where it is, so it takes no time and no space.
BOOL VFS_Rename(const char* oldPath, const char* newPath);
typedef void (*VFS_PROGRESS_CALLBACK)(const char* currentItem,
                                      QWORD bytesDone, QWORD bytesTotal,
                                      int itemsDone, int itemsTotal,
                                      void* userData);

BOOL VFS_CopyFile(const char* srcPath, const char* dstPath, QWORD* outBytesCopied);
BOOL VFS_CopyRecursive(const char* srcPath, const char* dstPath, int* outFilesCopied, int* outDirsCopied);
BOOL VFS_CopyRecursiveWithProgress(const char* srcPath, const char* dstPath,
                                   int* outFilesCopied, int* outDirsCopied,
                                   VFS_PROGRESS_CALLBACK cb, void* userData);
BOOL VFS_MoveRecursive(const char* srcPath, const char* dstPath, int* outFilesMoved, int* outDirsMoved);
BOOL VFS_MoveRecursiveWithProgress(const char* srcPath, const char* dstPath,
                                   int* outFilesMoved, int* outDirsMoved,
                                   VFS_PROGRESS_CALLBACK cb, void* userData);
BOOL VFS_DeleteRecursive(const char* path, int* outFilesDeleted, int* outDirsDeleted);

// Diagnostics / Shell helper
void VFS_PrintVolumes(void);
BOOL VFS_IsLocked(void);
BOOL VFS_TryLock(void);                 // for the crash report; never waits
void VFS_Release(void);
BOOL VFS_IsLockedByCrash(void);         // the owner died in the kernel and never unlocks
int  VFS_GetFileSectorMap(const char* path, BLOCKDEV** outDev, QWORD* outLBAs, int maxSectors);
BOOL VFS_WriteRawSectors(BLOCKDEV* dev, QWORD lba, DWORD count, const void* buf);

#endif /* __FS_VFS_H__ */
