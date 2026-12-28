/**
 *  파일 : USB/usb_audio.h
 *
 *  전체 기능 : USB 소리 장치(UAC)의 상수, 구조체, 함수 선언
 */
#ifndef USB_AUDIO_H
#define USB_AUDIO_H

#include "usb.h"
#include "usb_mic_format.h"

// USB Audio Class (Class 0x01) Subclasses
#define USB_CLASS_AUDIO             0x01
#define USB_SUBCLASS_AUDIOCONTROL   0x01
#define USB_SUBCLASS_AUDIOSTREAMING 0x02
#define USB_SUBCLASS_MIDISTREAMING  0x03

// Class-specific descriptor types
#define USB_DESC_CS_INTERFACE       0x24
#define USB_DESC_CS_ENDPOINT        0x25

// Audio Control Class-Specific Interface Descriptor Subtypes
#define UAC_AC_HEADER               0x01
#define UAC_AC_INPUT_TERMINAL       0x02
#define UAC_AC_OUTPUT_TERMINAL      0x03
#define UAC_AC_MIXER_UNIT           0x04
#define UAC_AC_SELECTOR_UNIT        0x05
#define UAC_AC_FEATURE_UNIT         0x06

// Audio Streaming Class-Specific Interface Descriptor Subtypes
#define UAC_AS_GENERAL              0x01
#define UAC_AS_FORMAT_TYPE          0x02

// Audio Class-Specific Requests (UAC 1.0)
#define UAC_SET_CUR                 0x01
#define UAC_GET_CUR                 0x81
#define UAC_SET_MIN                 0x02
#define UAC_GET_MIN                 0x82
#define UAC_SET_MAX                 0x03
#define UAC_GET_MAX                 0x83

// Feature Unit Control Selectors
#define UAC_FU_MUTE_CONTROL         0x01
#define UAC_FU_VOLUME_CONTROL       0x02

// Endpoint Control Selectors
#define UAC_EP_SAMPLING_FREQ_CTRL   0x01

#define USB_AUDIO_MAX_DEVICES       4
#define USB_AUDIO_MAX_RATES         8

typedef struct
{
    BOOL            active;
    usb_device_t*   device;
    uint16_t        bcdADC;             // e.g. 0x0100 (UAC 1.0), 0x0200 (UAC 2.0)
    uint8_t         acInterfaceNum;     // Audio Control interface number
    uint8_t         featureUnitId;      // Feature unit ID (for mute/volume)

    // Playback (Speaker / OUT) stream
    BOOL            hasOutStream;
    uint8_t         outInterfaceNum;
    uint8_t         outAltSetting;
    uint8_t         outEpAddr;          // Full endpoint address (0x01..0x0F)
    uint16_t        outEpMps;
    uint8_t         outEpInterval;
    usb_endpoint_t* outEndpoint;
    uint8_t         outChannels;
    uint8_t         outBitDepth;
    uint8_t         outSubframeSize;
    uint32_t        outSampleRate;
    uint32_t        outSupportedRates[USB_AUDIO_MAX_RATES];
    uint8_t         outRateCount;
    BOOL            outStreamEnabled;

    // Capture (Microphone / IN) stream
    BOOL            hasInStream;
    uint8_t         inInterfaceNum;
    uint8_t         inAltSetting;
    uint8_t         inEpAddr;
    uint16_t        inEpMps;
    uint8_t         inEpInterval;
    usb_endpoint_t* inEndpoint;
    uint8_t         inChannels;
    uint8_t         inBitDepth;
    uint32_t        inSampleRate;
    MIC_FORMAT      mic;                // all about it, see usb_mic.c

    // Telemetry & fault backoff
    uint32_t        packetsSent;
    uint32_t        bytesSent;
    uint32_t        failCount;
    QWORD           retryAfterTick;
} usb_audio_device_t;

void usb_setupAudio(usb_interface_t* interface);
void usb_destroyAudio(usb_interface_t* interface);

BOOL USB_Audio_IsAvailable(void);
int  USB_Audio_GetDeviceCount(void);
BOOL USB_Audio_PlayPCM(const void* pcmData, DWORD byteLen, DWORD sampleRate, WORD channels, WORD bitsPerSample);
BOOL USB_Audio_PlayTone(DWORD freqHz, DWORD durationMs);
void USB_Audio_PrintInfo(void);
usb_audio_device_t* USB_Audio_GetDevice(int index);  // 0 behind the last place, also for places not in use check active

#endif /* USB_AUDIO_H */
