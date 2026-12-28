/**
 *  파일 : USB/usb_mic.h
 *
 *  전체 기능 : USB 마이크로 소리를 받는 함수들의 선언
 */
#ifndef USB_MIC_H
#define USB_MIC_H

#include "../Types.h"

// USB_Mic_GetState()
#define MIC_STATE_NONE        0     // no USB microphone
#define MIC_STATE_READY       1
#define MIC_STATE_RUNNING     2     // a program is listening
#define MIC_STATE_WRONG_PORT  3     // connected to a controller that is not USB 3 (xHCI)
#define MIC_STATE_FAILED      4     // the device did not start

#define MIC_GAIN_MIN 25
#define MIC_GAIN_MAX 800

int  USB_Mic_GetState(char* name, int cap, DWORD* rate, int* channels);
int  USB_Mic_Open(void);                                        // number of the listener, -1 if there is no microphone
void USB_Mic_Close(int listener);
int  USB_Mic_Read(int listener, short* out, int frames, DWORD* rate); // 16-bit stereo, does not wait
int  USB_Mic_SetGain(int percent);                              // below 0: only asks
void USB_Mic_PrintInfo(void);

#endif /* USB_MIC_H */
