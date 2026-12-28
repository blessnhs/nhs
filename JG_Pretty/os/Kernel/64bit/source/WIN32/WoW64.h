/**
 *  파일 : WIN32/WoW64.h
 *
 *  전체 기능 : 32비트 Windows 프로그램(PE32)을 64비트 커널에서 실행하는 부분(WoW64)의 공개 함수 선언
 *    실행 방법은 WoW64.c의 첫머리를 본다.
 */
#ifndef __WIN32_WOW64_H__
#define __WIN32_WOW64_H__

#include "Win32Types.h"
#include "PELoader.h"
#include "../CrashDump.h"

// Assembly bridge functions in WoW64Trampoline.asm
extern DWORD WoW64_Call32(DWORD fn32, DWORD argCount, const DWORD* args32);
extern void  WoW64_Thunk32To64(void);
extern void  WoW64_Resume32(const DWORD* context);

// C API dispatcher called by WoW64Trampoline.asm
QWORD WoW64_DispatchAPI(DWORD thunkIdx, DWORD* pArgs32);

// PE32 (32-bit x86) loader & lifecycle
BOOL  WoW64_IsPE32File(const BYTE* pbFile, QWORD qwFileSize);
BOOL  WoW64_LoadPE32(const BYTE* pbFile, QWORD qwFileSize, WIN32_PROCESS* pProc, BOOL bSyncShell);
DWORD WoW64_RunEntry32(WIN32_PROCESS* pProc);
DWORD WoW64_RunThread32(WIN32_PROCESS* pProc, DWORD entry, DWORD param, void** tebBlock);
void  WoW64_FreeThreadBlock(void* block);
BOOL  WoW64_AttachNew(void);
W32_LRESULT WoW64_CallWndProc32(DWORD wndProc32, W32_HWND hwnd, W32_UINT msg, W32_WPARAM wParam, W32_LPARAM lParam);
void  WoW64_LeaveThread(void);
void  WoW64_StopMedia(WIN32_PROCESS* pProc);        // no more pictures and sound from this program
void  WoW64_LockMedia(BOOL lock);
void  WoW64_CleanupProcess(WIN32_PROCESS* pProc);

// Hardware exceptions in 32-bit code become Windows exceptions (InterruptHandler.c)
BOOL  WoW64_HandleTrap(int vector, QWORD errorCode, const CRASH_REGS* regs, QWORD* iretFrame);

#endif /* __WIN32_WOW64_H__ */
