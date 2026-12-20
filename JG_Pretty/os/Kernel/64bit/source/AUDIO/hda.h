#ifndef __AUDIO_HDA_H__
#define __AUDIO_HDA_H__

#include "../Types.h"
#include "../PCI.h"

void HDA_InstallDevice(pciDev_t* pciDev);
BOOL HDA_IsAvailable(void);
BOOL HDA_PlayPCM(const void* pcmData, DWORD byteLen, DWORD sampleRate, WORD channels, WORD bitsPerSample);
void HDA_Stop(void);
void HDA_WatchdogTick(void);
void HDA_PlayTone(DWORD freqHz, DWORD durationMs);
DWORD HDA_GetFramesPlayed(void);
const char* HDA_GetCodecInfo(void);
void HDA_SetVolume(int pct);
int  HDA_GetVolume(void);
void HDA_SetMute(BOOL mute);
BOOL HDA_IsMuted(void);

#endif /* __AUDIO_HDA_H__ */
