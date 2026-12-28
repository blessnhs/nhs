/**
 *  파일 : WIN32/Win32API.h
 *
 *  전체 기능 : 함수 이름으로 커널이 대신하는 Windows 함수의 주소를 찾는 함수와, 글자/경로 변환 함수의 선언
 *    찾는 순서와 표의 위치는 Win32API.c의 Win32_ResolveImport() 설명을 본다.
 */
#ifndef __WIN32_API_H__
#define __WIN32_API_H__

#include "Win32Types.h"
#include "PELoader.h"
#include "../Task.h"

BOOL Win32_IsMissingImport(const void* fn);
void* Win32_ResolveImport(const char* szDllName, const char* szFuncName);
void* Win32_ResolveImportEx(const char* szDllName, const char* szFuncName, DWORD ordinal);
void* Win32_ResolveGUIImport(const char* szFuncName);
void* Win32_ResolveDirectXImport(const char* szFuncName);
void  Win32_CleanupDirectX(WIN32_PROCESS* pProc);
DWORD Win32_ColorRefToJG(DWORD colorRef);
int   Win32_VFormat(char* out, int maxLen, const char* fmt, __builtin_ms_va_list ap);     // ms_abi 가변 인자
void  Win32_DrawWindowControls(WIN32_PROCESS* pProc, int winIdx);
void  Win32_FreeControl(WIN32_PROCESS* pProc, int wi);
WIN32_WINDOW* Win32_GetWindowByHwnd(WIN32_PROCESS* pProc, W32_HWND hwnd);
BOOL  Win32_ResizeWindowClient(WIN32_PROCESS* pProc, W32_HWND hwnd, int clientW, int clientH);

// Shared UTF-16LE <-> ASCII helpers
void Win32_WideToAscii(const W32_WCHAR* src, char* dst, int maxDst);
void Win32_AsciiToWide(const char* src, W32_WCHAR* dst, int maxDst);
const char* Win32_Utf8ToKr(const char* src, char* dst, int cap);     // for DrawText of the kernel
void Win32_NormalizePath(const char* inPath, char* outPath, int maxLen);
BOOL Win32_ResolveAppExePath(char driveLetter, const char* exeName, char* outPath, int maxLen);
void Win32_SetupThreadTEB(WIN32_PROCESS* pProc, TCB* task, QWORD pid, QWORD tid, void** outTebBlock);
void Win32_FreeThreadTEB(TCB* task, void** ioTebBlock);
void Win32_LockShared(BOOL lock);               // 파일, 네트워크, 메모리 목록의 뮤텍스를 한꺼번에
void Win32_CloseSockets(WIN32_PROCESS* pProc);

#endif /* __WIN32_API_H__ */
