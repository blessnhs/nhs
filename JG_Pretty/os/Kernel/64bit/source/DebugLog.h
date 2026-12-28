/**
 *  파일 : DebugLog.h
 *
 *  전체 기능 : 디버그 로그의 파일 이름, 크기와 함수 선언
 */
#ifndef __DEBUGLOG_H__
#define __DEBUGLOG_H__

#include "Types.h"

#define DEBUGLOG_FILENAME     "JGOSDBG.LOG"
#define DEBUGLOG_SIZE         (64 * 1024)
#define DEBUGLOG_SECTOR_SIZE  512
#define DEBUGLOG_MAX_SECTORS  (DEBUGLOG_SIZE / DEBUGLOG_SECTOR_SIZE)

// Initialize pre-allocated JGOSDBG.LOG on USB FAT32 (fallback: any FAT32)
void DebugLog_Init(void);
void DebugLog_DetachUSBDisk(void* usbDiskCtx);

// Lock-safe, zero-malloc in-memory logging (callable from any task/driver/exception)
void DebugLog_Write(const char* tag, const char* fmt, ...);
void DebugLog_SetStage(const char* stage, const char* path);
void DebugLog_GetStage(char* outStage, int stageMax, char* outPath, int pathMax);

// Flush dirty 512-byte sectors to JGOSDBG.LOG (call outside g_vfsMutex / USB locks)
void DebugLog_Flush(void);
BOOL DebugLog_HasPending(void);
char DebugLog_GetDriveLetter(void);

// Crash-time helpers (zero-malloc, zero-lock framebuffer banner + bounded flush)
void DebugLog_ResolveSymbol(QWORD addr, char* out, int outCap);
QWORD DebugLog_KernelFunctionStart(QWORD addr);     // 0 if addr is not in kernel code
void DebugLog_DrawCrashLines(const char* const* lines, int count);
void DebugLog_SetCrashMode(BOOL on);
void DebugLog_MarkCoreCrashed(WORD core, QWORD taskId);
BOOL DebugLog_IsKernelCrashed(void);                // a task died in the kernel since the start
BOOL DebugLog_IsCrashedTask(QWORD taskId);
BOOL DebugLog_EmergencyFlushFromException(void);    // TRUE if nothing is left to write

// Freeze / deadlock / watchdog diagnostics & F12 manual dump
void DebugLog_HeartbeatWM(void);
void DebugLog_OnTimerTick(WORD apicId, QWORD rip, QWORD rsp, QWORD rflags, QWORD taskId);
void DebugLog_ReportDeadlock(const char* kind, QWORD lockAddr,
                             QWORD waiterRIP, QWORD ownerRIP,
                             WORD waiterCore, WORD ownerCore,
                             QWORD waiterTask, QWORD ownerTask,
                             QWORD waitMs);
void DebugLog_TriggerFreezeDump(const char* reason);
void DebugLog_FlushTask(void);
DWORD DebugLog_CopyTail(char* outBuf, DWORD cap);

#endif /* __DEBUGLOG_H__ */
