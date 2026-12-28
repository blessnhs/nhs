/**
 *  파일 : USB/usb_audio.c
 *
 *  전체 기능 : USB 스피커와 마이크(UAC) 드라이버
 *    설명자에서 소리의 형식과 엔드포인트를 알아내고, 소리 데이터를 장치의 형식으로 바꾸어 등시 전송으로 보낸다
 *
 *  이 파일을 쓰는 곳 : WIN32/Win32DirectX.c, SettingsApp.c, USB/usb.c, ConsoleShell.c, Notify.c, WIN32/Win32GUI.c, WIN32/WoW64Com.c
 */
#include "usb_audio.h"
#include "usb_hc.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Console.h"
#include "../DebugLog.h"
#include "../Notify.h"

static usb_audio_device_t gs_audioDevices[USB_AUDIO_MAX_DEVICES];
static BOOL gs_audioInit = FALSE;

/**
 *  소리 장치 표를 처음 한 번 비우기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_Play() → USB_Audio_IsAvailable() → audio_ensure_init()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] UsbAudioCmd() → USB_Audio_IsAvailable() → audio_ensure_init()
 *  호출하는 곳 : audio_find_by_device(), usb_setupAudio(), USB_Audio_IsAvailable(), USB_Audio_GetDeviceCount(), USB_Audio_PlayPCM(), USB_Audio_PrintInfo()
 *  호출하는 함수 : memset()
 */
static void audio_ensure_init(void)
{
    if (!gs_audioInit)
    {
        memset(gs_audioDevices, 0, sizeof(gs_audioDevices));
        gs_audioInit = TRUE;
    }
}

/**
 *  USB 장치에 해당하는 소리 장치 찾기
 *
 *  입력   : dev (usb_device_t*) - USB 장치
 *  반환   : usb_audio_device_t* - 소리 장치, 없으면 0
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_detachHubChildDevice() → usb_destroyDevice() → usb_destroyAudio() → audio_find_by_device()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → hc_detachHubChildDevice() → usb_destroyDevice() → usb_destroyAudio() → audio_find_by_device()
 *  호출하는 곳 : usb_setupAudio(), usb_destroyAudio()
 *  호출하는 함수 : audio_ensure_init()
 */
static usb_audio_device_t* audio_find_by_device(usb_device_t* dev)
{
    int i;
    audio_ensure_init();
    for (i = 0; i < USB_AUDIO_MAX_DEVICES; i++)
    {
        if (gs_audioDevices[i].active && gs_audioDevices[i].device == dev)
            return &gs_audioDevices[i];
    }
    return 0;
}

/**
 *  번호와 방향이 맞는 엔드포인트 찾기
 *
 *  입력   : dev (usb_device_t*) - USB 장치
 *           epNum (uint8_t) - 엔드포인트 번호
 *           dir (usb_endpointDir_t) - 방향
 *  반환   : usb_endpoint_t* - 엔드포인트, 없으면 0
 *  콜스택 : 부트로더 → START → Main() → … → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupAudio() → audio_parse_config_descriptor() → audio_find_endpoint()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupAudio() → audio_parse_config_descriptor() → audio_find_endpoint()
 *  호출하는 곳 : audio_parse_config_descriptor()
 */
static usb_endpoint_t* audio_find_endpoint(usb_device_t* dev, uint8_t epNum, usb_endpointDir_t dir)
{
    element* el;
    for (el = dev->endpoints.head; el; el = el->next)
    {
        usb_endpoint_t* ep = (usb_endpoint_t*)el->data;
        if (ep && ep->address == epNum && ep->dir == dir)
            return ep;
    }
    return 0;
}

/**
 *  메모리에서 24비트 값 읽기 (낮은 바이트가 먼저)
 *
 *  입력   : p (const uint8_t*) - 읽을 위치
 *  반환   : uint32_t - 값
 *  콜스택 : 부트로더 → START → Main() → … → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupAudio() → audio_parse_config_descriptor() → read_u24_le()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupAudio() → audio_parse_config_descriptor() → read_u24_le()
 *  호출하는 곳 : audio_parse_config_descriptor()
 */
static uint32_t read_u24_le(const uint8_t* p)
{
    // [비트] 바이트를 0, 8, 16비트 위로 올려 합친다
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
}

/**
 *  구성 설명자를 읽어 소리 형식과 엔드포인트를 모으기
 *
 *  입력   : audio (usb_audio_device_t*) - 소리 장치 (모은 정보를 넣는다)
 *  출력   : audio (usb_audio_device_t*) - 소리 장치 (모은 정보를 넣는다)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupAudio() → audio_parse_config_descriptor()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupAudio() → audio_parse_config_descriptor()
 *  호출하는 곳 : usb_setupAudio()
 *  호출하는 함수 : read_u24_le(), memcpy(), audio_find_endpoint()
 */
static void audio_parse_config_descriptor(usb_audio_device_t* audio)
{
    usb_device_t* dev = audio->device;
    if (!dev || !dev->totalConfigDescriptor || dev->totalConfigDescriptorSize < 9)
        return;

    const uint8_t* base = (const uint8_t*)dev->totalConfigDescriptor;
    const uint8_t* end  = base + dev->totalConfigDescriptorSize;
    const uint8_t* ptr  = base;

    int curIfaceClass    = -1;
    int curIfaceSubclass = -1;
    uint8_t curIfaceNum  = 0;
    uint8_t curAltSet    = 0;

    // Temporary format info for current AudioStreaming alt-setting
    uint8_t  curChannels    = 2;
    uint8_t  curSubframe    = 2;
    uint8_t  curBitDepth    = 16;
    uint32_t curRates[USB_AUDIO_MAX_RATES];
    uint8_t  curRateCount   = 0;

    while (ptr + 2 <= end)
    {
        uint8_t len  = ptr[0];
        uint8_t type = ptr[1];
        if (len < 2 || ptr + len > end)
            break;

        if (type == INTERFACE && len >= 9)
        {
            const struct usb_interfaceDescriptor* id = (const struct usb_interfaceDescriptor*)ptr;
            curIfaceClass    = id->interfaceClass;
            curIfaceSubclass = id->interfaceSubclass;
            curIfaceNum      = id->interfaceNumber;
            curAltSet        = id->alternateSetting;

            curChannels  = 2;
            curSubframe  = 2;
            curBitDepth  = 16;
            curRateCount = 0;

            if (curIfaceClass == USB_CLASS_AUDIO && curIfaceSubclass == USB_SUBCLASS_AUDIOCONTROL && curAltSet == 0)
            {
                audio->acInterfaceNum = curIfaceNum;
            }
        }
        else if (type == USB_DESC_CS_INTERFACE && curIfaceClass == USB_CLASS_AUDIO && len >= 3)
        {
            uint8_t subtype = ptr[2];

            if (curIfaceSubclass == USB_SUBCLASS_AUDIOCONTROL)
            {
                if (subtype == UAC_AC_HEADER && len >= 5)
                {
                    // [비트] 두 바이트를 합친 버전 (0x0100 = 1.0)
                    audio->bcdADC = (uint16_t)ptr[3] | ((uint16_t)ptr[4] << 8);
                }
                else if (subtype == UAC_AC_FEATURE_UNIT && len >= 4)
                {
                    if (audio->featureUnitId == 0)
                        audio->featureUnitId = ptr[3];
                }
            }
            else if (curIfaceSubclass == USB_SUBCLASS_AUDIOSTREAMING)
            {
                if (subtype == UAC_AS_FORMAT_TYPE && len >= 8)
                {
                    uint8_t fmtType = ptr[3]; // 1 = FORMAT_TYPE_I (PCM)
                    if (fmtType == 1)
                    {
                        curChannels = ptr[4];
                        curSubframe = ptr[5];
                        curBitDepth = ptr[6];
                        uint8_t samFreqType = ptr[7];
                        curRateCount = 0;
                        if (samFreqType == 0 && len >= 14)
                        {
                            // Continuous range: tLowerSamFreq (3B), tUpperSamFreq (3B)
                            uint32_t low  = read_u24_le(ptr + 8);
                            uint32_t high = read_u24_le(ptr + 11);
                            curRates[curRateCount++] = (high >= 48000 && low <= 48000) ? 48000 : high;
                        }
                        else if (samFreqType > 0)
                        {
                            uint8_t r;
                            for (r = 0; r < samFreqType && curRateCount < USB_AUDIO_MAX_RATES; r++)
                            {
                                if (8 + (r + 1) * 3 <= len)
                                    curRates[curRateCount++] = read_u24_le(ptr + 8 + r * 3);
                            }
                        }
                    }
                }
            }
        }
        else if (type == ENDPOINT && len >= 7 && curIfaceClass == USB_CLASS_AUDIO &&
                 curIfaceSubclass == USB_SUBCLASS_AUDIOSTREAMING && curAltSet > 0)
        {
            const struct usb_endpointDescriptor* epd = (const struct usb_endpointDescriptor*)ptr;
            // [비트] 비트 1~0 = 전송 종류 (1 = 등시)
            uint8_t xferType = epd->attributes & 0x03;
            // [비트] 비트 3~0 = 엔드포인트 번호
            uint8_t epNum    = epd->endpointAddress & 0x0F;
            // [비트] 비트 7 = 방향 (1 = 마이크)
            BOOL    isIn     = (epd->endpointAddress & 0x80) ? TRUE : FALSE;

            if (xferType == EP_ISOCHRONOUS && epNum != 0)
            {
                uint32_t chosenRate = 48000;
                if (curRateCount > 0)
                {
                    uint8_t r;
                    chosenRate = curRates[0];
                    for (r = 0; r < curRateCount; r++)
                    {
                        if (curRates[r] == 48000 || curRates[r] == 44100)
                        {
                            chosenRate = curRates[r];
                            if (chosenRate == 48000) break;
                        }
                    }
                }

                if (!isIn)
                {
                    // Prefer 16-bit stereo or higher-bandwidth alt setting
                    if (!audio->hasOutStream ||
                        (curBitDepth == 16 && curChannels == 2 && !(audio->outBitDepth == 16 && audio->outChannels == 2)))
                    {
                        audio->hasOutStream    = TRUE;
                        audio->outInterfaceNum = curIfaceNum;
                        audio->outAltSetting   = curAltSet;
                        audio->outEpAddr       = epd->endpointAddress;
                        // [비트] 비트 10~0 = 최대 패킷
                        audio->outEpMps        = epd->maxPacketSize & 0x07FF;
                        audio->outEpInterval   = epd->interval;
                        audio->outChannels     = curChannels ? curChannels : 2;
                        audio->outBitDepth     = curBitDepth ? curBitDepth : 16;
                        audio->outSubframeSize = curSubframe ? curSubframe : 2;
                        audio->outSampleRate   = chosenRate;
                        audio->outRateCount    = curRateCount;
                        if (curRateCount > 0)
                            memcpy(audio->outSupportedRates, curRates, curRateCount * sizeof(uint32_t));
                        audio->outEndpoint = audio_find_endpoint(dev, epNum, EP_OUT);
                    }
                }
            }
        }

        ptr += len;
    }

    // Microphone: the best format of all alternate settings
    if (Mic_FindFormat(base, dev->totalConfigDescriptorSize, dev->speed == USB_FULLSPEED, &audio->mic))
    {
        audio->hasInStream    = TRUE;
        audio->inInterfaceNum = audio->mic.interfaceNum;
        audio->inAltSetting   = audio->mic.altSetting;
        audio->inEpAddr       = audio->mic.epAddr;
        // [비트] 비트 10~0 = 최대 패킷
        audio->inEpMps        = audio->mic.epMps & 0x07FF;
        audio->inEpInterval   = audio->mic.epInterval;
        audio->inChannels     = audio->mic.channels;
        audio->inBitDepth     = audio->mic.bitDepth;
        audio->inSampleRate   = audio->mic.rate;
        // [비트] 비트 3~0 = 엔드포인트 번호
        audio->inEndpoint     = audio_find_endpoint(dev, audio->inEpAddr & 0x0F, EP_IN);
    }
}

/**
 *  음소거를 풀고, 대체 설정을 고르고, 표본 속도를 정하기
 *
 *  입력   : audio (usb_audio_device_t*) - 소리 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupAudio() → audio_configure_device()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupAudio() → audio_configure_device()
 *  호출하는 곳 : usb_setupAudio()
 *  호출하는 함수 : usb_controlOut(), usb_setInterface()
 */
static void audio_configure_device(usb_audio_device_t* audio)
{
    if (!audio || !audio->device)
        return;

    // Unmute Feature Unit (channel 0 = master) if present (UAC 1.0)
    if (audio->featureUnitId != 0 && audio->bcdADC < 0x0200)
    {
        uint8_t muteOff = 0;
        // [비트] 비트 15~8 = 음량 유닛 번호, 비트 7~0 = 인터페이스 번호
        uint16_t wIndex = ((uint16_t)audio->featureUnitId << 8) | audio->acInterfaceNum;
        usb_controlOut(audio->device, &muteOff, 0x21, UAC_SET_CUR, UAC_FU_MUTE_CONTROL, 0, wIndex, 1);
    }

    // Activate Playback (OUT) streaming alternate setting
    if (audio->hasOutStream)
    {
        usb_setInterface(audio->device, audio->outAltSetting, audio->outInterfaceNum);
        audio->outStreamEnabled = TRUE;

        // Set endpoint sampling frequency (UAC 1.0 3-byte LE Hz)
        if (audio->bcdADC < 0x0200 && audio->outSampleRate > 0)
        {
            uint8_t rateBuf[3];
            // [비트] 표본 속도를 3바이트로 나누어 보낸다 (낮은 바이트가 먼저)
            rateBuf[0] = (uint8_t)(audio->outSampleRate & 0xFF);
            rateBuf[1] = (uint8_t)((audio->outSampleRate >> 8) & 0xFF);
            rateBuf[2] = (uint8_t)((audio->outSampleRate >> 16) & 0xFF);
            usb_controlOut(audio->device, rateBuf, 0x22, UAC_SET_CUR, UAC_EP_SAMPLING_FREQ_CTRL, 0,
                           audio->outEpAddr, 3);
        }
    }
}

/**
 *  소리 인터페이스 준비하기 (usb.c의 드라이버 표에서 부른다)
 *
 *  입력   : interface (usb_interface_t*) - USB 인터페이스
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupAudio()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupAudio()
 *  호출하는 곳 : usb_setupDevice()
 *  호출하는 함수 : audio_ensure_init(), audio_find_by_device(), printf(), memset(), audio_parse_config_descriptor(), audio_configure_device()
 */
void usb_setupAudio(usb_interface_t* interface)
{
    audio_ensure_init();
    if (!interface || !interface->device)
        return;

    // Avoid duplicate setup across multiple Audio Control / Audio Streaming interfaces of the same device
    usb_audio_device_t* existing = audio_find_by_device(interface->device);
    if (existing)
    {
        interface->data = existing;
        return;
    }

    int slot = -1;
    int i;
    for (i = 0; i < USB_AUDIO_MAX_DEVICES; i++)
    {
        if (!gs_audioDevices[i].active)
        {
            slot = i;
            break;
        }
    }
    if (slot < 0)
    {
        printf("\n[USB-Audio] Maximum USB audio device count reached.");
        return;
    }

    usb_audio_device_t* audio = &gs_audioDevices[slot];
    memset(audio, 0, sizeof(usb_audio_device_t));
    audio->active = TRUE;
    audio->device = interface->device;
    audio->bcdADC = 0x0100;
    interface->data = audio;

    audio_parse_config_descriptor(audio);
    audio_configure_device(audio);

    printf("\n[USB-Audio] Registered UAC %x.%02x device #%d VID=%04X PID=%04X",
           // [비트] 비트 15~8 = 버전의 큰 자리, 비트 7~0 = 작은 자리
           (audio->bcdADC >> 8) & 0xFF, audio->bcdADC & 0xFF,
           slot, audio->device->vendor, audio->device->product);
    if (audio->device->productName[0])
        printf(" (%s)", audio->device->productName);
    if (audio->hasOutStream)
    {
        printf("\n[USB-Audio]   Speaker OUT: if=%d alt=%d ep=0x%02X mps=%d %uHz %dch %dbit",
               audio->outInterfaceNum, audio->outAltSetting, audio->outEpAddr,
               audio->outEpMps, audio->outSampleRate, audio->outChannels, audio->outBitDepth);
    }
    if (audio->hasInStream)
    {
        printf("\n[USB-Audio]   Mic IN:      if=%d alt=%d ep=0x%02X mps=%d %uHz %dch %dbit",
               audio->inInterfaceNum, audio->inAltSetting, audio->inEpAddr,
               audio->inEpMps, audio->inSampleRate, audio->inChannels, audio->inBitDepth);
    }
    // Not at the start of the system: there the device was already connected
    if (audio->hasInStream && GetTickCount() > 10000)
        Notify_Post("USB 마이크", audio->device->port->type == &USB_XHCI ? "연결되었습니다. 누르면 녹음기가 열립니다."
                                  : "이 포트에서는 쓸 수 없습니다. USB 3 포트에 꽂으세요.", "recorder.exe", 0);
}

/**
 *  소리 장치가 빠졌을 때 정리하기
 *
 *  입력   : interface (usb_interface_t*) - USB 인터페이스
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_detachHubChildDevice() → usb_destroyDevice() → usb_destroyAudio()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → hc_detachHubChildDevice() → usb_destroyDevice() → usb_destroyAudio()
 *  호출하는 곳 : usb_destroyDevice()
 *  호출하는 함수 : audio_find_by_device(), printf(), memset()
 */
void usb_destroyAudio(usb_interface_t* interface)
{
    if (!interface || !interface->device)
        return;
    usb_audio_device_t* audio = audio_find_by_device(interface->device);
    if (audio)
    {
        printf("\n[USB-Audio] Detached device VID=%04X PID=%04X",
               audio->device->vendor, audio->device->product);
        memset(audio, 0, sizeof(usb_audio_device_t));
    }
    interface->data = 0;
}

/**
 *  소리 장치 표의 한 자리 얻기
 *
 *  입력   : index (int) - 자리 번호 (0부터)
 *  반환   : usb_audio_device_t* - 자리. active가 꺼져 있으면 비어 있다. 번호가 표를 넘으면 0
 *  콜스택 : (태스크) mic_task() → mic_start() → mic_find() → USB_Audio_GetDevice()
 *  호출하는 곳 : mic_find()
 *  호출하는 함수 : audio_ensure_init()
 */
usb_audio_device_t* USB_Audio_GetDevice(int index)
{
    audio_ensure_init();
    return index >= 0 && index < USB_AUDIO_MAX_DEVICES ? &gs_audioDevices[index] : 0;
}

/**
 *  소리를 낼 수 있는 USB 장치가 있는가
 *
 *  입력   : 없음
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_Play() → USB_Audio_IsAvailable()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] UsbAudioCmd() → USB_Audio_IsAvailable()
 *  호출하는 곳 : USB_Audio_PlayTone(), UsbAudioCmd(), PlayPing(), PlayUnifiedTone(), DrawSettingsUI(), dsb_Play(), w32_waveOutGetNumDevs(), w32_waveOutOpen() 외 4곳
 *  호출하는 함수 : audio_ensure_init()
 */
BOOL USB_Audio_IsAvailable(void)
{
    int i;
    audio_ensure_init();
    for (i = 0; i < USB_AUDIO_MAX_DEVICES; i++)
    {
        if (gs_audioDevices[i].active && gs_audioDevices[i].hasOutStream && gs_audioDevices[i].outEndpoint)
            return TRUE;
    }
    return FALSE;
}

/**
 *  꽂힌 USB 소리 장치 수
 *
 *  입력   : 없음
 *  반환   : int - 수
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → USB_Audio_GetDeviceCount()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → USB_Audio_GetDeviceCount()
 *  호출하는 곳 : DrawSettingsUI()
 *  호출하는 함수 : audio_ensure_init()
 */
int USB_Audio_GetDeviceCount(void)
{
    int i, count = 0;
    audio_ensure_init();
    for (i = 0; i < USB_AUDIO_MAX_DEVICES; i++)
    {
        if (gs_audioDevices[i].active)
            count++;
    }
    return count;
}

/**
 *  소리를 장치의 형식으로 바꾸어 보내기 (한 번에 최대 0.25초)
 *
 *  입력   : audio (usb_audio_device_t*) - 소리 장치
 *           pcmData (const void*) - 소리 데이터
 *           byteLen (DWORD) - 바이트 수
 *           sampleRate (DWORD) - 1초의 표본 수 (Hz)
 *           channels (WORD) - 채널 수 (1 = 모노, 2 = 스테레오)
 *           bitsPerSample (WORD) - 표본 하나의 비트 수 (8 또는 16)
 *  반환   : BOOL - 보냈으면 TRUE. 실패한 뒤 잠시 동안은 바로 FALSE
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_Play() → USB_Audio_PlayPCM() → audio_play_pcm()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] UsbAudioCmd() → USB_Audio_PlayTone() → USB_Audio_PlayPCM() → audio_play_pcm()
 *  호출하는 곳 : USB_Audio_PlayPCM()
 *  호출하는 함수 : GetTickCount(), AllocateMemory(), usb_IsochronousOutTransfer(), DebugLog_Write(), DebugLog_Flush(), FreeMemory()
 */
static BOOL audio_play_pcm(usb_audio_device_t* audio, const void* pcmData, DWORD byteLen, DWORD sampleRate, WORD channels, WORD bitsPerSample)
{
    if (sampleRate == 0) sampleRate = 48000;
    if (channels == 0) channels = 1;
    if (bitsPerSample == 0) bitsPerSample = 16;

    DWORD outRate = audio->outSampleRate ? audio->outSampleRate : 48000;
    WORD  outCh   = audio->outChannels ? audio->outChannels : 2;
    WORD  outBits = audio->outBitDepth ? audio->outBitDepth : 16;
    DWORD inFrameBytes = (DWORD)channels * (bitsPerSample / 8);
    if (inFrameBytes == 0) return FALSE;
    DWORD inFrames = byteLen / inFrameBytes;
    if (inFrames == 0) return FALSE;

    if (audio->retryAfterTick && GetTickCount() < audio->retryAfterTick)
        return FALSE;

    // Limit single synchronous burst to ~250ms so UI never stalls
    DWORD outFrames = (DWORD)(((QWORD)inFrames * outRate) / sampleRate);
    DWORD maxFrames = outRate / 4;
    if (outFrames > maxFrames) outFrames = maxFrames;
    if (outFrames == 0) return FALSE;

    DWORD bytesPerOutFrame = (DWORD)outCh * (outBits / 8);
    DWORD packetBytes = (outRate / 1000) * bytesPerOutFrame; // 1ms USB frame payload (e.g. 192 bytes @ 48kHz 16-bit stereo)
    if (packetBytes == 0) packetBytes = 192;
    if (audio->outEpMps > 0 && packetBytes > audio->outEpMps)
        packetBytes = audio->outEpMps;

    DWORD totalOutBytes = outFrames * bytesPerOutFrame;
    uint8_t* outBuf = (uint8_t*)AllocateMemory(totalOutBytes);
    if (!outBuf)
        return FALSE;

    // Convert + nearest-neighbor resample into target UAC PCM format
    DWORD f;
    for (f = 0; f < outFrames; f++)
    {
        DWORD srcIdx = (DWORD)(((QWORD)f * sampleRate) / outRate);
        if (srcIdx >= inFrames) srcIdx = inFrames - 1;

        int32_t sampleL = 0, sampleR = 0;
        if (bitsPerSample == 8)
        {
            const uint8_t* s = ((const uint8_t*)pcmData) + srcIdx * channels;
            // [비트] 8비트(0~255)를 16비트(-32768~32767)로 넓힌다
            sampleL = ((int32_t)s[0] - 128) << 8;
            sampleR = (channels >= 2) ? (((int32_t)s[1] - 128) << 8) : sampleL;
        }
        else
        {
            const int16_t* s = ((const int16_t*)pcmData) + srcIdx * channels;
            sampleL = s[0];
            sampleR = (channels >= 2) ? s[1] : sampleL;
        }

        if (outBits == 8)
        {
            uint8_t* d = outBuf + f * outCh;
            // [비트] 16비트를 8비트로 줄인다
            d[0] = (uint8_t)((sampleL >> 8) + 128);
            if (outCh >= 2) d[1] = (uint8_t)((sampleR >> 8) + 128);
        }
        else
        {
            int16_t* d = (int16_t*)(outBuf + f * bytesPerOutFrame);
            d[0] = (int16_t)sampleL;
            if (outCh >= 2) d[1] = (int16_t)sampleR;
        }
    }

    // Stream in 1ms-sized Isochronous OUT transfers with timeout/failure abort
    DWORD offset = 0;
    QWORD startTick = GetTickCount();
    while (offset < totalOutBytes)
    {
        DWORD chunk = totalOutBytes - offset;
        if (chunk > packetBytes) chunk = packetBytes;
        BOOL ok = usb_IsochronousOutTransfer(audio->device, audio->outEndpoint, chunk, outBuf + offset, 1, 1);
        QWORD elapsed = GetTickCount() - startTick;
        if (!ok || elapsed > 350ULL)
        {
            audio->failCount++;
            audio->retryAfterTick = GetTickCount() + 5000ULL;
            DebugLog_Write("USBAUDIO", "ISOCH_ABORT ok=%d ep=0x%X off=%u/%u dt=%ums fail=%u",
                           ok ? 1 : 0, (DWORD)audio->outEpAddr, offset, totalOutBytes,
                           (DWORD)elapsed, audio->failCount);
            DebugLog_Flush();
            FreeMemory(outBuf);
            return FALSE;
        }
        audio->packetsSent++;
        audio->bytesSent += chunk;
        offset += chunk;
    }

    audio->retryAfterTick = 0;
    FreeMemory(outBuf);
    return TRUE;
}

/**
 *  소리 내기 (첫 번째로 쓸 수 있는 USB 스피커)
 *
 *  입력   : pcmData (const void*) - 소리 데이터
 *           byteLen (DWORD) - 바이트 수
 *           sampleRate (DWORD) - 1초의 표본 수 (Hz)
 *           channels (WORD) - 채널 수 (1 = 모노, 2 = 스테레오)
 *           bitsPerSample (WORD) - 표본 하나의 비트 수 (8 또는 16)
 *  반환   : BOOL - 보냈으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_Play() → USB_Audio_PlayPCM()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] UsbAudioCmd() → USB_Audio_PlayTone() → USB_Audio_PlayPCM()
 *  호출하는 곳 : USB_Audio_PlayTone(), dsb_Play(), w32_waveOutWrite(), play_chunk()
 *  호출하는 함수 : audio_ensure_init(), usb_acquireDevicePtr(), audio_play_pcm(), usb_releaseDevice()
 */
BOOL USB_Audio_PlayPCM(const void* pcmData, DWORD byteLen, DWORD sampleRate, WORD channels, WORD bitsPerSample)
{
    int i;
    audio_ensure_init();
    if (!pcmData || byteLen == 0)
        return FALSE;
    for (i = 0; i < USB_AUDIO_MAX_DEVICES; i++)
    {
        usb_audio_device_t* audio = &gs_audioDevices[i];
        if (!audio->active || !audio->hasOutStream || !audio->outEndpoint)
            continue;

        // Keep the device alive while playing; it may be unplugged at any time
        usb_device_t* device = audio->device;
        if (!usb_acquireDevicePtr(device))
            continue;
        BOOL ok = audio_play_pcm(audio, pcmData, byteLen, sampleRate, channels, bitsPerSample);
        usb_releaseDevice(device);
        return ok;
    }
    return FALSE;
}

/**
 *  네모 물결의 소리 내기
 *
 *  입력   : freqHz (DWORD) - 높이 (Hz)
 *           durationMs (DWORD) - 길이 (ms, 최대 250)
 *  반환   : BOOL - 냈으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_PlaySoundA() → USB_Audio_PlayTone()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] UsbAudioCmd() → USB_Audio_PlayTone()
 *  호출하는 곳 : UsbAudioCmd(), PlayPing(), PlayUnifiedTone(), w32_PlaySoundA(), w32_MessageBeep()
 *  호출하는 함수 : USB_Audio_IsAvailable(), AllocateMemory(), USB_Audio_PlayPCM(), FreeMemory()
 */
BOOL USB_Audio_PlayTone(DWORD freqHz, DWORD durationMs)
{
    if (!USB_Audio_IsAvailable())
        return FALSE;
    if (freqHz < 50) freqHz = 440;
    if (durationMs < 10) durationMs = 100;
    if (durationMs > 250) durationMs = 250;

    DWORD rate = 48000;
    DWORD frames = (rate * durationMs) / 1000;
    DWORD bytes = frames * 4; // 16-bit stereo
    int16_t* buf = (int16_t*)AllocateMemory(bytes);
    if (!buf) return FALSE;

    DWORD halfPeriod = rate / (freqHz * 2);
    if (halfPeriod == 0) halfPeriod = 1;
    DWORD i;
    for (i = 0; i < frames; i++)
    {
        // [비트] 반 주기마다 부호를 바꾼다
        int16_t v = ((i / halfPeriod) & 1) ? 8000 : -8000;
        buf[i * 2]     = v;
        buf[i * 2 + 1] = v;
    }

    BOOL ok = USB_Audio_PlayPCM(buf, bytes, rate, 2, 16);
    FreeMemory(buf);
    return ok;
}

/**
 *  USB 소리 장치의 정보 출력 (콘솔 명령)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] UsbAudioCmd() → USB_Audio_PrintInfo()
 *  호출하는 곳 : UsbAudioCmd(), usb_printDeviceList()
 *  호출하는 함수 : audio_ensure_init(), printf()
 */
void USB_Audio_PrintInfo(void)
{
    int i, found = 0;
    audio_ensure_init();
    printf("---------------- USB Audio Devices (Class 0x01) ----------------\n");
    for (i = 0; i < USB_AUDIO_MAX_DEVICES; i++)
    {
        usb_audio_device_t* a = &gs_audioDevices[i];
        if (!a->active) continue;
        found++;
        printf("  [Audio #%d] UAC %x.%02x VID=0x%04X PID=0x%04X",
               // [비트] 비트 15~8 = 버전의 큰 자리, 비트 7~0 = 작은 자리
               i, (a->bcdADC >> 8) & 0xFF, a->bcdADC & 0xFF,
               a->device->vendor, a->device->product);
        if (a->device->productName[0])
            printf(" (%s)", a->device->productName);
        printf("\n");
        if (a->hasOutStream)
            printf("    OUT (Speaker): if=%d alt=%d ep=0x%02X mps=%d %uHz %dch %dbit sent=%u pkts (%u B)\n",
                   a->outInterfaceNum, a->outAltSetting, a->outEpAddr, a->outEpMps,
                   a->outSampleRate, a->outChannels, a->outBitDepth, a->packetsSent, a->bytesSent);
        if (a->hasInStream)
            printf("    IN  (Mic):     if=%d alt=%d ep=0x%02X mps=%d %uHz %dch %dbit\n",
                   a->inInterfaceNum, a->inAltSetting, a->inEpAddr, a->inEpMps,
                   a->inSampleRate, a->inChannels, a->inBitDepth);
    }
    if (found == 0)
        printf("  (No USB Audio devices connected)\n");
}
