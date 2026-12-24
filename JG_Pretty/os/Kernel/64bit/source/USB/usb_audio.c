#include "usb_audio.h"
#include "usb_hc.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Console.h"
#include "../DebugLog.h"

static usb_audio_device_t gs_audioDevices[USB_AUDIO_MAX_DEVICES];
static BOOL gs_audioInit = FALSE;

static void audio_ensure_init(void)
{
    if (!gs_audioInit)
    {
        MemSet(gs_audioDevices, 0, sizeof(gs_audioDevices));
        gs_audioInit = TRUE;
    }
}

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

static uint32_t read_u24_le(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
}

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
            uint8_t xferType = epd->attributes & 0x03;
            uint8_t epNum    = epd->endpointAddress & 0x0F;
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
                        audio->outEpMps        = epd->maxPacketSize & 0x07FF;
                        audio->outEpInterval   = epd->interval;
                        audio->outChannels     = curChannels ? curChannels : 2;
                        audio->outBitDepth     = curBitDepth ? curBitDepth : 16;
                        audio->outSubframeSize = curSubframe ? curSubframe : 2;
                        audio->outSampleRate   = chosenRate;
                        audio->outRateCount    = curRateCount;
                        if (curRateCount > 0)
                            MemCpy(audio->outSupportedRates, curRates, curRateCount * sizeof(uint32_t));
                        audio->outEndpoint = audio_find_endpoint(dev, epNum, EP_OUT);
                    }
                }
                else
                {
                    if (!audio->hasInStream)
                    {
                        audio->hasInStream    = TRUE;
                        audio->inInterfaceNum = curIfaceNum;
                        audio->inAltSetting   = curAltSet;
                        audio->inEpAddr       = epd->endpointAddress;
                        audio->inEpMps        = epd->maxPacketSize & 0x07FF;
                        audio->inEpInterval   = epd->interval;
                        audio->inChannels     = curChannels ? curChannels : 1;
                        audio->inBitDepth     = curBitDepth ? curBitDepth : 16;
                        audio->inSampleRate   = chosenRate;
                        audio->inEndpoint     = audio_find_endpoint(dev, epNum, EP_IN);
                    }
                }
            }
        }

        ptr += len;
    }
}

static void audio_configure_device(usb_audio_device_t* audio)
{
    if (!audio || !audio->device)
        return;

    // Unmute Feature Unit (channel 0 = master) if present (UAC 1.0)
    if (audio->featureUnitId != 0 && audio->bcdADC < 0x0200)
    {
        uint8_t muteOff = 0;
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
            rateBuf[0] = (uint8_t)(audio->outSampleRate & 0xFF);
            rateBuf[1] = (uint8_t)((audio->outSampleRate >> 8) & 0xFF);
            rateBuf[2] = (uint8_t)((audio->outSampleRate >> 16) & 0xFF);
            usb_controlOut(audio->device, rateBuf, 0x22, UAC_SET_CUR, UAC_EP_SAMPLING_FREQ_CTRL, 0,
                           audio->outEpAddr, 3);
        }
    }
}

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
        Printf("\n[USB-Audio] Maximum USB audio device count reached.");
        return;
    }

    usb_audio_device_t* audio = &gs_audioDevices[slot];
    MemSet(audio, 0, sizeof(usb_audio_device_t));
    audio->active = TRUE;
    audio->device = interface->device;
    audio->bcdADC = 0x0100;
    interface->data = audio;

    audio_parse_config_descriptor(audio);
    audio_configure_device(audio);

    Printf("\n[USB-Audio] Registered UAC %x.%02x device #%d VID=%04X PID=%04X",
           (audio->bcdADC >> 8) & 0xFF, audio->bcdADC & 0xFF,
           slot, audio->device->vendor, audio->device->product);
    if (audio->device->productName[0])
        Printf(" (%s)", audio->device->productName);
    if (audio->hasOutStream)
    {
        Printf("\n[USB-Audio]   Speaker OUT: if=%d alt=%d ep=0x%02X mps=%d %uHz %dch %dbit",
               audio->outInterfaceNum, audio->outAltSetting, audio->outEpAddr,
               audio->outEpMps, audio->outSampleRate, audio->outChannels, audio->outBitDepth);
    }
    if (audio->hasInStream)
    {
        Printf("\n[USB-Audio]   Mic IN:      if=%d alt=%d ep=0x%02X mps=%d %uHz %dch %dbit",
               audio->inInterfaceNum, audio->inAltSetting, audio->inEpAddr,
               audio->inEpMps, audio->inSampleRate, audio->inChannels, audio->inBitDepth);
    }
}

void usb_destroyAudio(usb_interface_t* interface)
{
    if (!interface || !interface->device)
        return;
    usb_audio_device_t* audio = audio_find_by_device(interface->device);
    if (audio)
    {
        Printf("\n[USB-Audio] Detached device VID=%04X PID=%04X",
               audio->device->vendor, audio->device->product);
        MemSet(audio, 0, sizeof(usb_audio_device_t));
    }
    interface->data = 0;
}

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
        int16_t v = ((i / halfPeriod) & 1) ? 8000 : -8000;
        buf[i * 2]     = v;
        buf[i * 2 + 1] = v;
    }

    BOOL ok = USB_Audio_PlayPCM(buf, bytes, rate, 2, 16);
    FreeMemory(buf);
    return ok;
}

void USB_Audio_PrintInfo(void)
{
    int i, found = 0;
    audio_ensure_init();
    Printf("---------------- USB Audio Devices (Class 0x01) ----------------\n");
    for (i = 0; i < USB_AUDIO_MAX_DEVICES; i++)
    {
        usb_audio_device_t* a = &gs_audioDevices[i];
        if (!a->active) continue;
        found++;
        Printf("  [Audio #%d] UAC %x.%02x VID=0x%04X PID=0x%04X",
               i, (a->bcdADC >> 8) & 0xFF, a->bcdADC & 0xFF,
               a->device->vendor, a->device->product);
        if (a->device->productName[0])
            Printf(" (%s)", a->device->productName);
        Printf("\n");
        if (a->hasOutStream)
            Printf("    OUT (Speaker): if=%d alt=%d ep=0x%02X mps=%d %uHz %dch %dbit sent=%u pkts (%u B)\n",
                   a->outInterfaceNum, a->outAltSetting, a->outEpAddr, a->outEpMps,
                   a->outSampleRate, a->outChannels, a->outBitDepth, a->packetsSent, a->bytesSent);
        if (a->hasInStream)
            Printf("    IN  (Mic):     if=%d alt=%d ep=0x%02X mps=%d %uHz %dch %dbit\n",
                   a->inInterfaceNum, a->inAltSetting, a->inEpAddr, a->inEpMps,
                   a->inSampleRate, a->inChannels, a->inBitDepth);
    }
    if (found == 0)
        Printf("  (No USB Audio devices connected)\n");
}
