#ifndef __WIN32_WOW64_H__
#define __WIN32_WOW64_H__

#include "Win32Types.h"
#include "PELoader.h"

// Assembly bridge functions in WoW64Trampoline.asm
extern DWORD WoW64_Call32(DWORD fn32, DWORD argCount, const DWORD* args32);
extern void  WoW64_Thunk32To64(void);

// C API dispatcher called by WoW64Trampoline.asm
QWORD WoW64_DispatchAPI(DWORD thunkIdx, DWORD* pArgs32);

// PE32 (32-bit x86) loader & lifecycle
BOOL  WoW64_IsPE32File(const BYTE* pbFile, QWORD qwFileSize);
BOOL  WoW64_LoadPE32(const BYTE* pbFile, QWORD qwFileSize, WIN32_PROCESS* pProc, BOOL bSyncShell);
DWORD WoW64_RunEntry32(WIN32_PROCESS* pProc);
W32_LRESULT WoW64_CallWndProc32(DWORD wndProc32, W32_HWND hwnd, W32_UINT msg, W32_WPARAM wParam, W32_LPARAM lParam);
void  WoW64_CleanupProcess(WIN32_PROCESS* pProc);

#endif /* __WIN32_WOW64_H__ */
