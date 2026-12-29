/**
 *  파일 : AUDIO/driver_audio.h
 *
 *  전체 기능 : 드라이버 파일(.sys)로 동작하는 사운드 카드의 소리 (driver_audio.c)
 */
#ifndef __AUDIO_DRIVER_AUDIO_H__
#define __AUDIO_DRIVER_AUDIO_H__

#include "../Types.h"

void* DriverAudio_Attach( const char* name, DWORD rate );       // 이미 카드가 있으면 NULL
void  DriverAudio_Detach( void* audio );
DWORD DriverAudio_Read( void* audio, short* out, DWORD frames );    // 인터럽트에서도 부른다
BOOL  DriverAudio_IsAvailable( void );
const char* DriverAudio_GetName( void );
DWORD DriverAudio_GetFrames( void );
BOOL  DriverAudio_Play( const void* owner, const void* pcm, DWORD bytes, DWORD rate, WORD channels, WORD bits );
void  DriverAudio_Stop( const void* owner );

#endif
