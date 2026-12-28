/**
 *  파일 : FS/smb.h
 *
 *  전체 기능 : 공유 폴더(SMB) 함수 선언
 */
#ifndef __FS_SMB_H__
#define __FS_SMB_H__

#include "vfs.h"

// Shared folders of Windows, NAS and Linux computers (SMB 2.0.2 - 3.0.2) as drives Z:, Y:, X: ...
// They never use the lock of the disks, so a slow server does not stop the rest of the system.
// Names are UTF-8. Every function returns FALSE / 0 / -1 on an error; SMB_LastError() tells more.

#define SMB_MAX_DRIVES  6

char SMB_Connect(const char* server, const char* share, const char* user, const char* password, BOOL remember);   // letter, 0 = error
BOOL SMB_Disconnect(char letter);
int  SMB_ListShares(const char* server, const char* user, const char* password, char* out, int cap);  // "name\tcomment\n"...
void SMB_List(char* out, int cap);      // the drives: "letter\tserver\tshare\tuser\tremember\n"...
const char* SMB_LastError(void);
void SMB_LoadSaved(void);               // the drives of the last time. They connect when they are used.
void SMB_Tick(void);                    // now and then: closes what is not used

int  SMB_AddVolumes(VFS_VOLUME_INFO* volumes, int count);
BOOL SMB_IsPath(const char* path);
int  SMB_ListDir(const char* path, VFS_DIRENTRY* entries, int maxEntries);
BOOL SMB_Stat(const char* path, VFS_DIRENTRY* out);
BOOL SMB_ReadFileAt(const char* path, QWORD offset, void* buf, QWORD maxLen, QWORD* outBytesRead);
BOOL SMB_CreateDir(const char* path);
BOOL SMB_Delete(const char* path, BOOL directory);
BOOL SMB_Rename(const char* oldPath, const char* newPath, BOOL replace);
BOOL SMB_GetSpace(const char* path, QWORD* outFree, QWORD* outTotal);
BOOL SMB_WriteAt(const char* path, QWORD offset, const void* buf, QWORD len, BOOL create);     // create: empties the file
BOOL SMB_SetSize(const char* path, QWORD len);

#endif
