/**
 *  파일 : WIN32/WaveIn.h
 *
 *  전체 기능 : winmm의 소리 입력(waveIn) 함수들의 선언. 이름 표는 Win32DirectX.c에 있다
 */
#ifndef WIN32_WAVEIN_H
#define WIN32_WAVEIN_H

#include "PELoader.h"
#include "Win32DirectX.h"

DWORD WIN32_ABI w32_waveInGetNumDevs(void);
DWORD WIN32_ABI w32_waveInGetDevCapsA(QWORD devId, BYTE* caps, DWORD cb);
DWORD WIN32_ABI w32_waveInGetDevCapsW(QWORD devId, BYTE* caps, DWORD cb);
DWORD WIN32_ABI w32_waveInOpen(W32_HANDLE* phwi, DWORD devId, const W32_WAVEFORMATEX* pwfx, QWORD cb, QWORD inst, DWORD flags);
DWORD WIN32_ABI w32_waveInPrepareHeader(W32_HANDLE hwi, W32_WAVEHDR* pwh, DWORD cb);
DWORD WIN32_ABI w32_waveInUnprepareHeader(W32_HANDLE hwi, W32_WAVEHDR* pwh, DWORD cb);
DWORD WIN32_ABI w32_waveInAddBuffer(W32_HANDLE hwi, W32_WAVEHDR* pwh, DWORD cb);
DWORD WIN32_ABI w32_waveInStart(W32_HANDLE hwi);
DWORD WIN32_ABI w32_waveInStop(W32_HANDLE hwi);
DWORD WIN32_ABI w32_waveInReset(W32_HANDLE hwi);
DWORD WIN32_ABI w32_waveInClose(W32_HANDLE hwi);
DWORD WIN32_ABI w32_waveInGetPosition(W32_HANDLE hwi, DWORD* mmtime, DWORD cb);
DWORD WIN32_ABI w32_waveInGetID(W32_HANDLE hwi, DWORD* id);
DWORD WIN32_ABI w32_waveInGetErrorTextA(DWORD err, char* text, DWORD cch);
int   WIN32_ABI w32_JG_MicInfo(char* name, int cap, DWORD* rate, int* channels);
int   WIN32_ABI w32_JG_MicGain(int percent);

void WaveIn_Cleanup(WIN32_PROCESS* process);    // the program ends, its threads are already gone

#endif /* WIN32_WAVEIN_H */
