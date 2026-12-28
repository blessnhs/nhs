/**
 *  파일 : USB/usb_mic_format.h
 *
 *  전체 기능 : USB 마이크의 설명자 해석과 소리 형식 변환의 선언 (장치를 만지지 않는 계산만 있다)
 */
#ifndef USB_MIC_FORMAT_H
#define USB_MIC_FORMAT_H

#include "../Types.h"

#define MIC_MAX_RATES 8

typedef struct
{
    BYTE  interfaceNum, altSetting;
    BYTE  epAddr;                       // 0x81..0x8F
    WORD  epMps;                        // wMaxPacketSize as in the descriptor
    BYTE  epInterval;
    BYTE  channels, subframeSize, bitDepth;
    BOOL  uac2;
    BOOL  rateControl;                  // UAC 1: the endpoint understands SET_CUR of the sampling frequency
    BYTE  rateCount;                    // 0 = not known from the descriptors (UAC 2)
    DWORD rates[MIC_MAX_RATES];
    DWORD rate;                         // the chosen one
    BYTE  acInterfaceNum;
    BYTE  clockId;                      // UAC 2
    BYTE  featureUnitId;                // on the way from the microphone to USB, 0 = none
    WORD  terminalType;                 // 0x0201 = microphone, 0x0402 = headset, 0 = unknown
} MIC_FORMAT;

typedef struct
{
    QWORD pos;                          // [비트] 위 32비트 = 표본 번호, 아래 32비트 = 그 사이의 위치
    int   last[2];                      // sample before in[0]
} MIC_RESAMPLER;

BOOL  Mic_FindFormat(const BYTE* desc, DWORD size, BOOL fullSpeed, MIC_FORMAT* out);
DWORD Mic_ToStereo16(const BYTE* in, DWORD frames, int channels, int subframe, int gainPercent, short* out);
int   Mic_Resample(MIC_RESAMPLER* r, const short* in, int inFrames, DWORD inRate, DWORD outRate,
                   short* out, int outCap, int* used);

#endif /* USB_MIC_FORMAT_H */
