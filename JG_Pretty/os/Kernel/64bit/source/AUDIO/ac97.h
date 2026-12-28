/**
 *  파일 : AUDIO/ac97.h
 *
 *  전체 기능 : AC97 사운드 드라이버의 함수 선언
 */
#ifndef __AUDIO_AC97_H__
#define __AUDIO_AC97_H__

#include "../Types.h"
#include "../PCI.h"

void AC97_InstallDevice(pciDev_t* pciDev);
BOOL AC97_IsAvailable(void);
BOOL AC97_PlayPCM(const void* pcmData, DWORD byteLen, DWORD sampleRate, WORD channels, WORD bitsPerSample);
void AC97_PlayTone(DWORD freqHz, DWORD durationMs);
DWORD AC97_GetFramesPlayed(void);

#endif /* __AUDIO_AC97_H__ */
