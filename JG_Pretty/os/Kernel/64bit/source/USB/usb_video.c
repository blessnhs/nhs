#include "usb_video.h"
#include "usb_hc.h"
#include "xhci.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Console.h"
#include "../DebugLog.h"
#include "../JPEG.h"

static usb_video_device_t gs_videoDevices[USB_VIDEO_MAX_DEVICES];
static BOOL gs_videoInit = FALSE;

static void video_ensure_init(void)
{
    if (!gs_videoInit)
    {
        MemSet(gs_videoDevices, 0, sizeof(gs_videoDevices));
        gs_videoInit = TRUE;
    }
}

static usb_video_device_t* video_find_by_device(usb_device_t* dev)
{
    int i;
    video_ensure_init();
    for (i = 0; i < USB_VIDEO_MAX_DEVICES; i++)
    {
        if (gs_videoDevices[i].active && gs_videoDevices[i].device == dev)
            return &gs_videoDevices[i];
    }
    return 0;
}

static usb_endpoint_t* video_find_in_endpoint(usb_device_t* dev, uint8_t epNum)
{
    element* el;
    for (el = dev->endpoints.head; el; el = el->next)
    {
        usb_endpoint_t* ep = (usb_endpoint_t*)el->data;
        if (ep && ep->address == epNum && ep->dir == EP_IN)
            return ep;
    }
    return 0;
}

static uint16_t rd_u16(const uint8_t* p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd_u32(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void video_parse_config_descriptor(usb_video_device_t* vid)
{
    usb_device_t* dev = vid->device;
    if (!dev || !dev->totalConfigDescriptor || dev->totalConfigDescriptorSize < 9)
        return;

    const uint8_t* base = (const uint8_t*)dev->totalConfigDescriptor;
    const uint8_t* end  = base + dev->totalConfigDescriptorSize;
    const uint8_t* ptr  = base;

    int curIfaceClass     = -1;
    int curIfaceSubclass  = -1;
    uint8_t curIfaceNum   = 0;
    uint8_t curAltSet     = 0;

    uint8_t curFmtIndex   = 0;
    uvc_pixel_format_t curPixFmt = UVC_FMT_NONE;
    uint8_t headerEpAddr  = 0;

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

            if (curIfaceClass == USB_CLASS_VIDEO && curIfaceSubclass == USB_SUBCLASS_VIDEOCONTROL && curAltSet == 0)
            {
                vid->vcInterfaceNum = curIfaceNum;
            }
            else if (curIfaceClass == USB_CLASS_VIDEO && curIfaceSubclass == USB_SUBCLASS_VIDEOSTREAMING && curAltSet == 0)
            {
                vid->vsInterfaceNum = curIfaceNum;
            }
        }
        else if (type == UVC_DESC_CS_INTERFACE && curIfaceClass == USB_CLASS_VIDEO && len >= 3)
        {
            uint8_t subtype = ptr[2];

            if (curIfaceSubclass == USB_SUBCLASS_VIDEOCONTROL)
            {
                if (subtype == UVC_VC_HEADER && len >= 12)
                {
                    vid->bcdUVC    = rd_u16(ptr + 3);
                    vid->clockFreq = rd_u32(ptr + 7);
                    if (len >= 13 && ptr[11] > 0)
                        vid->vsInterfaceNum = ptr[12];
                }
                else if (subtype == UVC_VC_INPUT_TERMINAL && len >= 6)
                {
                    uint16_t termType = rd_u16(ptr + 4);
                    if (termType == 0x0201) // ITT_CAMERA
                        vid->cameraTerminalId = ptr[3];
                }
                else if (subtype == UVC_VC_PROCESSING_UNIT && len >= 4)
                {
                    vid->processingUnitId = ptr[3];
                }
            }
            else if (curIfaceSubclass == USB_SUBCLASS_VIDEOSTREAMING)
            {
                if (subtype == UVC_VS_INPUT_HEADER && len >= 7)
                {
                    headerEpAddr = ptr[6];
                }
                else if (subtype == UVC_VS_FORMAT_UNCOMPRESSED && len >= 21)
                {
                    curFmtIndex = ptr[3];
                    // GUID starts at ptr + 5; first 4 bytes are FourCC ('YUY2', 'NV12', ...)
                    if (ptr[5] == 'Y' && ptr[6] == 'U' && ptr[7] == 'Y' && ptr[8] == '2')
                        curPixFmt = UVC_FMT_YUY2;
                    else if (ptr[5] == 'N' && ptr[6] == 'V' && ptr[7] == '1' && ptr[8] == '2')
                        curPixFmt = UVC_FMT_NV12;
                    else
                        curPixFmt = UVC_FMT_YUY2;
                }
                else if (subtype == UVC_VS_FRAME_UNCOMPRESSED && len >= 25)
                {
                    if (vid->frameCount < USB_VIDEO_MAX_FRAMES)
                    {
                        uvc_frame_desc_t* fr = &vid->frames[vid->frameCount++];
                        fr->formatIndex     = curFmtIndex;
                        fr->frameIndex      = ptr[3];
                        fr->pixelFormat     = curPixFmt;
                        fr->width           = rd_u16(ptr + 5);
                        fr->height          = rd_u16(ptr + 7);
                        fr->maxFrameBytes   = rd_u32(ptr + 17);
                        fr->defaultInterval = rd_u32(ptr + 21);
                    }
                }
                else if (subtype == UVC_VS_FORMAT_MJPEG && len >= 5)
                {
                    curFmtIndex = ptr[3];
                    curPixFmt   = UVC_FMT_MJPEG;
                }
                else if (subtype == UVC_VS_FRAME_MJPEG && len >= 25)
                {
                    if (vid->frameCount < USB_VIDEO_MAX_FRAMES)
                    {
                        uvc_frame_desc_t* fr = &vid->frames[vid->frameCount++];
                        fr->formatIndex     = curFmtIndex;
                        fr->frameIndex      = ptr[3];
                        fr->pixelFormat     = UVC_FMT_MJPEG;
                        fr->width           = rd_u16(ptr + 5);
                        fr->height          = rd_u16(ptr + 7);
                        fr->maxFrameBytes   = rd_u32(ptr + 17);
                        fr->defaultInterval = rd_u32(ptr + 21);
                    }
                }
            }
        }
        else if (type == ENDPOINT && len >= 7 && curIfaceClass == USB_CLASS_VIDEO &&
                 curIfaceSubclass == USB_SUBCLASS_VIDEOSTREAMING)
        {
            const struct usb_endpointDescriptor* epd = (const struct usb_endpointDescriptor*)ptr;
            uint8_t xferType = epd->attributes & 0x03;
            uint8_t epNum    = epd->endpointAddress & 0x0F;
            BOOL    isIn     = (epd->endpointAddress & 0x80) ? TRUE : FALSE;

            if (isIn && epNum != 0 && (xferType == EP_ISOCHRONOUS || xferType == EP_BULK))
            {
                if (headerEpAddr == 0 || epd->endpointAddress == headerEpAddr)
                {
                    uint16_t rawMps = epd->maxPacketSize;
                    uint16_t mps    = (rawMps & 0x07FF) * (1 + ((rawMps >> 11) & 0x03));
                    uint8_t  intv   = epd->interval ? epd->interval : 1;

                    if (vid->altCount < USB_VIDEO_MAX_ALTS)
                    {
                        uvc_alt_desc_t* a = &vid->alts[vid->altCount++];
                        a->altSetting = curAltSet;
                        a->epAddr     = epd->endpointAddress;
                        a->epType     = xferType;
                        a->mps        = mps;
                        a->rawMps     = rawMps;
                        a->interval   = intv;
                    }

                    // Initial fallback selection (will be refined in StartStream against dwMaxPayloadTransferSize)
                    if (!vid->hasStream || (mps > vid->vsEpMps && mps <= 3072))
                    {
                        vid->hasStream    = TRUE;
                        vid->vsAltSetting = curAltSet;
                        vid->vsEpAddr     = epd->endpointAddress;
                        vid->vsEpType     = xferType;
                        vid->vsEpMps      = mps;
                        vid->vsEpRawMps   = rawMps;
                        vid->vsEpInterval = intv;
                        vid->vsEndpoint   = video_find_in_endpoint(dev, epNum);
                    }
                }
            }
        }

        ptr += len;
    }

    // Pick preferred default frame:
    // 1) YUY2 320x240 (fast, zero-decode, small bandwidth)
    // 2) MJPEG 640x480 or 320x240
    // 3) YUY2 640x480
    // 4) smallest available resolution
    vid->selectedFrame = 0;
    int i;
    int bestScore = -1;
    for (i = 0; i < vid->frameCount; i++)
    {
        uvc_frame_desc_t* fr = &vid->frames[i];
        int score = 0;
        if (fr->pixelFormat == UVC_FMT_YUY2)
        {
            if (fr->width == 320 && fr->height == 240) score = 100;
            else if (fr->width == 640 && fr->height == 480) score = 80;
            else if (fr->width <= 640) score = 70;
            else score = 40;
        }
        else if (fr->pixelFormat == UVC_FMT_MJPEG)
        {
            if (fr->width == 640 && fr->height == 480) score = 90;
            else if (fr->width == 320 && fr->height == 240) score = 88;
            else if (fr->width <= 800) score = 75;
            else score = 50;
        }
        else
        {
            score = 10;
        }
        if (score > bestScore)
        {
            bestScore = score;
            vid->selectedFrame = i;
        }
    }
}

void usb_setupVideo(usb_interface_t* interface)
{
    video_ensure_init();
    if (!interface || !interface->device)
        return;

    // Avoid duplicate registration across VC + VS interfaces of the same camera
    usb_video_device_t* existing = video_find_by_device(interface->device);
    if (existing)
    {
        interface->data = existing;
        return;
    }

    int slot = -1;
    int i;
    for (i = 0; i < USB_VIDEO_MAX_DEVICES; i++)
    {
        if (!gs_videoDevices[i].active)
        {
            slot = i;
            break;
        }
    }
    if (slot < 0)
    {
        Printf("\n[USB-Video] Maximum UVC device count reached.");
        return;
    }

    usb_video_device_t* vid = &gs_videoDevices[slot];
    MemSet(vid, 0, sizeof(usb_video_device_t));
    vid->active = TRUE;
    vid->device = interface->device;
    vid->bcdUVC = 0x0100;
    interface->data = vid;

    video_parse_config_descriptor(vid);

    Printf("\n[USB-Video] Registered UVC %x.%02x Webcam #%d VID=%04X PID=%04X",
           (vid->bcdUVC >> 8) & 0xFF, vid->bcdUVC & 0xFF,
           slot, vid->device->vendor, vid->device->product);
    if (vid->device->productName[0])
        Printf(" (%s)", vid->device->productName);
    Printf("\n[USB-Video]   VC if=%d, VS if=%d alt=%d ep=0x%02X (%s mps=%d), formats/frames=%d",
           vid->vcInterfaceNum, vid->vsInterfaceNum, vid->vsAltSetting, vid->vsEpAddr,
           (vid->vsEpType == EP_ISOCHRONOUS) ? "ISO" : "BULK",
           vid->vsEpMps, vid->frameCount);
    if (vid->frameCount > 0)
    {
        uvc_frame_desc_t* fr = &vid->frames[vid->selectedFrame];
        const char* fn = (fr->pixelFormat == UVC_FMT_YUY2) ? "YUY2" :
                         (fr->pixelFormat == UVC_FMT_NV12) ? "NV12" : "MJPEG";
        Printf(" [default: %s %ux%u]", fn, fr->width, fr->height);
    }
}

void usb_destroyVideo(usb_interface_t* interface)
{
    if (!interface || !interface->device)
        return;
    usb_video_device_t* vid = video_find_by_device(interface->device);
    if (vid)
    {
        if (vid->rawFrameBuf)
        {
            FreeMemory(vid->rawFrameBuf);
            vid->rawFrameBuf = 0;
        }
        Printf("\n[USB-Video] Detached UVC camera VID=%04X PID=%04X",
               vid->device->vendor, vid->device->product);
        MemSet(vid, 0, sizeof(usb_video_device_t));
    }
    interface->data = 0;
}

BOOL USB_Video_IsAvailable(void)
{
    int i;
    video_ensure_init();
    for (i = 0; i < USB_VIDEO_MAX_DEVICES; i++)
    {
        if (gs_videoDevices[i].active && gs_videoDevices[i].hasStream && gs_videoDevices[i].vsEndpoint)
            return TRUE;
    }
    return FALSE;
}

int USB_Video_GetDeviceCount(void)
{
    int i, count = 0;
    video_ensure_init();
    for (i = 0; i < USB_VIDEO_MAX_DEVICES; i++)
    {
        if (gs_videoDevices[i].active)
            count++;
    }
    return count;
}

// Returns the USB device of an active camera with a reference held, 0 if it is unplugged.
static usb_device_t* video_acquire(int devIndex)
{
    video_ensure_init();
    if (devIndex < 0 || devIndex >= USB_VIDEO_MAX_DEVICES || !gs_videoDevices[devIndex].active)
        return 0;
    usb_device_t* device = gs_videoDevices[devIndex].device;
    return usb_acquireDevicePtr(device) ? device : 0;
}

static BOOL video_start_stream(int devIndex)
{
    usb_video_device_t* vid = &gs_videoDevices[devIndex];
    if (!vid->active || !vid->hasStream || !vid->vsEndpoint)
        return FALSE;
    if (vid->streaming)
        return TRUE;

    uint16_t probeLen = (vid->bcdUVC >= 0x0110) ? 34 : 26;
    uvc_probe_commit_t probe;
    MemSet(&probe, 0, sizeof(probe));
    probe.bmHint = 0x0001; // dwFrameInterval hint
    if (vid->frameCount > 0)
    {
        uvc_frame_desc_t* fr = &vid->frames[vid->selectedFrame];
        probe.bFormatIndex    = fr->formatIndex;
        probe.bFrameIndex     = fr->frameIndex;
        probe.dwFrameInterval = fr->defaultInterval ? fr->defaultInterval : 333333;
    }
    else
    {
        probe.bFormatIndex    = 1;
        probe.bFrameIndex     = 1;
        probe.dwFrameInterval = 333333;
    }

    // UVC Probe SET_CUR -> GET_CUR -> Commit SET_CUR
    usb_controlOut(vid->device, &probe, 0x21, UVC_SET_CUR, UVC_VS_PROBE_CONTROL, 0, vid->vsInterfaceNum, probeLen);
    if (!usb_controlIn(vid->device, &probe, 0xA1, UVC_GET_CUR, UVC_VS_PROBE_CONTROL, 0, vid->vsInterfaceNum, probeLen))
        return FALSE;
    if (!usb_controlOut(vid->device, &probe, 0x21, UVC_SET_CUR, UVC_VS_COMMIT_CONTROL, 0, vid->vsInterfaceNum, probeLen))
        return FALSE;

    vid->probeState = probe;

    // Select the optimal VS Alternate Setting matching negotiated dwMaxPayloadTransferSize (UVC 1.1 §4.3.1.1)
    if (vid->altCount > 0 && vid->vsEpType == EP_ISOCHRONOUS)
    {
        uint32_t needMps = probe.dwMaxPayloadTransferSize;
        int bestAlt = -1;
        int largestAlt = 0;
        for (int a = 0; a < vid->altCount; a++)
        {
            if (vid->alts[a].mps > vid->alts[largestAlt].mps)
                largestAlt = a;
            if (needMps > 0 && vid->alts[a].mps >= needMps)
            {
                if (bestAlt < 0 || vid->alts[a].mps < vid->alts[bestAlt].mps)
                    bestAlt = a;
            }
        }
        int chosen = (bestAlt >= 0) ? bestAlt : largestAlt;
        vid->vsAltSetting = vid->alts[chosen].altSetting;
        vid->vsEpAddr     = vid->alts[chosen].epAddr;
        vid->vsEpType     = vid->alts[chosen].epType;
        vid->vsEpMps      = vid->alts[chosen].mps;
        vid->vsEpRawMps   = vid->alts[chosen].rawMps;
        vid->vsEpInterval = vid->alts[chosen].interval;
        vid->vsEndpoint   = video_find_in_endpoint(vid->device, vid->vsEpAddr & 0x0F);
    }

    // Activate streaming alternate setting (for Isochronous endpoints) & sync xHCI Endpoint Context!
    if (vid->vsEndpoint && vid->vsEpRawMps != 0)
    {
        vid->vsEndpoint->mps      = vid->vsEpRawMps;
        vid->vsEndpoint->interval = vid->vsEpInterval ? vid->vsEpInterval : 1;
    }
    if (vid->vsAltSetting > 0)
        usb_setInterface(vid->device, vid->vsAltSetting, vid->vsInterfaceNum);
    if (vid->vsEndpoint && vid->device && vid->device->port && vid->device->port->type == &USB_XHCI)
        xhci_reconfigureEndpoint(vid->device, vid->vsEndpoint);

    {
        int fw = (vid->frameCount > 0) ? vid->frames[vid->selectedFrame].width : 0;
        int fh = (vid->frameCount > 0) ? vid->frames[vid->selectedFrame].height : 0;
        int fm = (vid->frameCount > 0) ? (int)vid->frames[vid->selectedFrame].pixelFormat : 0;
        DebugLog_Write("UVC", "STREAM_START alt=%u/%d ep=0x%X rawMps=0x%X mps=%u need=%u maxFrame=%u fmt=%d %dx%d",
                       (DWORD)vid->vsAltSetting, vid->altCount, (DWORD)vid->vsEpAddr,
                       (DWORD)vid->vsEpRawMps, (DWORD)vid->vsEpMps,
                       probe.dwMaxPayloadTransferSize, probe.dwMaxVideoFrameSize, fm, fw, fh);
    }

    // Allocate raw capture buffer
    uint32_t bufSz = probe.dwMaxVideoFrameSize;
    if (bufSz == 0 && vid->frameCount > 0)
        bufSz = vid->frames[vid->selectedFrame].maxFrameBytes;
    if (bufSz == 0)
        bufSz = 640 * 480 * 2;
    if (bufSz > 2 * 1024 * 1024)
        bufSz = 2 * 1024 * 1024;

    if (!vid->rawFrameBuf || vid->rawFrameBufSize < bufSz)
    {
        if (vid->rawFrameBuf)
            FreeMemory(vid->rawFrameBuf);
        vid->rawFrameBuf = (uint8_t*)AllocateMemory(bufSz);
        vid->rawFrameBufSize = vid->rawFrameBuf ? bufSz : 0;
    }

    vid->streaming = (vid->rawFrameBuf != 0);
    return vid->streaming;
}

BOOL USB_Video_StartStream(int devIndex)
{
    usb_device_t* device = video_acquire(devIndex);
    if (!device)
        return FALSE;
    BOOL ok = video_start_stream(devIndex);
    usb_releaseDevice(device);
    return ok;
}

void USB_Video_StopStream(int devIndex)
{
    usb_device_t* device = video_acquire(devIndex);
    if (!device)
        return;
    usb_video_device_t* vid = &gs_videoDevices[devIndex];
    if (vid->streaming)
    {
        if (vid->vsAltSetting > 0)
            usb_setInterface(device, 0, vid->vsInterfaceNum);
        vid->streaming = FALSE;
    }
    usb_releaseDevice(device);
}

static inline uint8_t clamp_u8(int v)
{
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (uint8_t)v;
}

void USB_Video_ConvertYUY2ToRGB32(const uint8_t* yuy2, DWORD* rgb32, int width, int height)
{
    if (!yuy2 || !rgb32 || width <= 0 || height <= 0)
        return;

    int totalPairs = (width * height) / 2;
    int i;
    for (i = 0; i < totalPairs; i++)
    {
        int y0 = (int)yuy2[i * 4 + 0];
        int u  = (int)yuy2[i * 4 + 1] - 128;
        int y1 = (int)yuy2[i * 4 + 2];
        int v  = (int)yuy2[i * 4 + 3] - 128;

        int r0 = y0 + ((359 * v) >> 8);
        int g0 = y0 - ((88 * u + 183 * v) >> 8);
        int b0 = y0 + ((454 * u) >> 8);

        int r1 = y1 + ((359 * v) >> 8);
        int g1 = y1 - ((88 * u + 183 * v) >> 8);
        int b1 = y1 + ((454 * u) >> 8);

        rgb32[i * 2 + 0] = 0xFF000000U | ((DWORD)clamp_u8(r0) << 16) | ((DWORD)clamp_u8(g0) << 8) | (DWORD)clamp_u8(b0);
        rgb32[i * 2 + 1] = 0xFF000000U | ((DWORD)clamp_u8(r1) << 16) | ((DWORD)clamp_u8(g1) << 8) | (DWORD)clamp_u8(b1);
    }
}

// Standard JPEG Annex K Huffman Table (420 bytes) required for UVC MJPEG streams that omit DHT
static const uint8_t gs_mjpegStdDHT[420] = {
    0xFF, 0xC4, 0x01, 0xA2,
    0x00, 0x00, 0x01, 0x05, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B,
    0x01, 0x00, 0x03, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B,
    0x10, 0x00, 0x02, 0x01, 0x03, 0x03, 0x02, 0x04, 0x03, 0x05, 0x05, 0x04, 0x04, 0x00, 0x00, 0x01, 0x7D,
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07,
    0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xA1, 0x08, 0x23, 0x42, 0xB1, 0xC1, 0x15, 0x52, 0xD1, 0xF0,
    0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0A, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x25, 0x26, 0x27, 0x28,
    0x29, 0x2A, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
    0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
    0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
    0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7,
    0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5,
    0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE1, 0xE2,
    0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8,
    0xF9, 0xFA,
    0x11, 0x00, 0x02, 0x01, 0x02, 0x04, 0x04, 0x03, 0x04, 0x07, 0x05, 0x04, 0x04, 0x00, 0x01, 0x02, 0x77,
    0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71,
    0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xA1, 0xB1, 0xC1, 0x09, 0x23, 0x33, 0x52, 0xF0,
    0x15, 0x62, 0x72, 0xD1, 0x0A, 0x16, 0x24, 0x34, 0xE1, 0x25, 0xF1, 0x17, 0x18, 0x19, 0x1A, 0x26,
    0x27, 0x28, 0x29, 0x2A, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48,
    0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68,
    0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
    0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5,
    0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3,
    0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA,
    0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8,
    0xF9, 0xFA
};

static void scale_rgb32_fit(const DWORD* src, int sw, int sh, DWORD* dst, int maxW, int maxH, int* outW, int* outH)
{
    int dw = sw, dh = sh;
    if (dw > maxW) { dh = (dh * maxW) / dw; dw = maxW; }
    if (dh > maxH) { dw = (dw * maxH) / dh; dh = maxH; }
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;

    for (int y = 0; y < dh; y++)
    {
        int sy = (y * sh) / dh;
        const DWORD* sr = src + sy * sw;
        DWORD* dr = dst + y * dw;
        for (int x = 0; x < dw; x++)
            dr[x] = sr[(x * sw) / dw];
    }
    if (outW) *outW = dw;
    if (outH) *outH = dh;
}

static BOOL decode_mjpeg_frame(const uint8_t* data, uint32_t len, DWORD* outRGB32, int maxW, int maxH, int* outW, int* outH)
{
    if (!data || len < 16) return FALSE;
    // Locate SOI (0xFF 0xD8)
    uint32_t soi = 0;
    while (soi + 1 < len && !(data[soi] == 0xFF && data[soi + 1] == 0xD8)) soi++;
    if (soi + 16 >= len) return FALSE;
    data += soi;
    len -= soi;

    // Scan JPEG markers to check for DHT (0xFF 0xC4) and locate SOS (0xFF 0xDA)
    BOOL hasDHT = FALSE;
    uint32_t sosPos = 0;
    uint32_t p = 2;
    while (p + 3 < len)
    {
        if (data[p] != 0xFF) { p++; continue; }
        while (p < len && data[p] == 0xFF) p++;
        if (p >= len) break;
        uint8_t marker = data[p++];
        if (marker == 0xD9) break; // EOI
        if (marker == 0x00 || (marker >= 0xD0 && marker <= 0xD8)) continue;
        if (marker == 0xC4) hasDHT = TRUE;
        if (marker == 0xDA) { sosPos = p - 2; break; }
        if (p + 2 > len) break;
        uint16_t segLen = ((uint16_t)data[p] << 8) | data[p + 1];
        if (segLen < 2) break;
        p += segLen;
    }

    const uint8_t* jpgData = data;
    uint32_t jpgLen = len;
    uint8_t* patched = 0;
    if (!hasDHT && sosPos > 2 && sosPos < len)
    {
        jpgLen = len + sizeof(gs_mjpegStdDHT);
        patched = (uint8_t*)AllocateMemory(jpgLen);
        if (patched)
        {
            MemCpy(patched, data, sosPos);
            MemCpy(patched + sosPos, gs_mjpegStdDHT, sizeof(gs_mjpegStdDHT));
            MemCpy(patched + sosPos + sizeof(gs_mjpegStdDHT), data + sosPos, len - sosPos);
            jpgData = patched;
        }
    }

    BOOL decoded = FALSE;
    JPEG* jpg = (JPEG*)AllocateMemory(sizeof(JPEG));
    if (jpg)
    {
        MemSet(jpg, 0, sizeof(JPEG));
        if (JPEGInit(jpg, (BYTE*)jpgData, jpgLen) && jpg->width > 0 && jpg->height > 0 &&
            jpg->width <= 1920 && jpg->height <= 1080)
        {
            if (jpg->width <= maxW && jpg->height <= maxH)
            {
                JPEGDecode(jpg, (COLOR*)outRGB32);
                if (outW) *outW = jpg->width;
                if (outH) *outH = jpg->height;
                decoded = TRUE;
            }
            else
            {
                DWORD* tmp = (DWORD*)AllocateMemory((QWORD)jpg->width * (QWORD)jpg->height * sizeof(DWORD));
                if (tmp)
                {
                    JPEGDecode(jpg, (COLOR*)tmp);
                    scale_rgb32_fit(tmp, jpg->width, jpg->height, outRGB32, maxW, maxH, outW, outH);
                    FreeMemory(tmp);
                    decoded = TRUE;
                }
            }
        }
        FreeMemory(jpg);
    }
    if (patched) FreeMemory(patched);
    return decoded;
}

static BOOL video_capture_frame(int devIndex, DWORD* outRGB32, int maxW, int maxH, int* outW, int* outH)
{
    usb_video_device_t* vid = &gs_videoDevices[devIndex];
    if (!vid->active || !vid->hasStream || !vid->vsEndpoint)
        return FALSE;

    if (!vid->streaming && !video_start_stream(devIndex))
        return FALSE;

    int srcW = (vid->frameCount > 0) ? vid->frames[vid->selectedFrame].width  : 320;
    int srcH = (vid->frameCount > 0) ? vid->frames[vid->selectedFrame].height : 240;
    uvc_pixel_format_t pixFmt = (vid->frameCount > 0) ? vid->frames[vid->selectedFrame].pixelFormat : UVC_FMT_YUY2;

    // Match Isoch TRB transfer size strictly to negotiated endpoint ESIT payload (xHCI 4.11.2.3)
    uint32_t pktSize = vid->vsEpMps ? vid->vsEpMps : 1024;
    if (vid->vsEpType == EP_BULK && pktSize < 4096)
        pktSize = 4096;
    uint8_t* pktBuf = (uint8_t*)AllocateMemory(pktSize);
    if (!pktBuf)
        return FALSE;

    uint32_t dstPos = 0;
    uint32_t nonEmptyPkts = 0;
    uint32_t totalPkts = 0;
    uint32_t failPkts = 0;
    BOOL gotEof = FALSE;
    BOOL synced = FALSE;
    int  lastFid = -1;
    int  activeFid = -1;
    int  consecFail = 0;
    QWORD startTick = GetTickCount();

    uint32_t expectedBytes = (pixFmt == UVC_FMT_YUY2) ? (uint32_t)(srcW * srcH * 2) : vid->rawFrameBufSize;
    if (expectedBytes > vid->rawFrameBufSize) expectedBytes = vid->rawFrameBufSize;

    for (int p = 0; p < 1600 && !gotEof; p++)
    {
        if ((GetTickCount() - startTick) >= 450ULL)
            break;

        uint32_t actualLen = 0;
        BOOL ok = FALSE;
        if (vid->vsEpType == EP_ISOCHRONOUS)
        {
            ok = usb_IsochronousInTransferEx(vid->device, vid->vsEndpoint, pktSize, pktBuf, 1, 1, &actualLen);
            if (!ok)
            {
                failPkts++;
                if (++consecFail >= 8)
                    break;
                continue;
            }
            consecFail = 0;
        }
        else
        {
            usb_transfer_t xfer;
            MemSet(&xfer, 0, sizeof(xfer));
            usb_constructTransfer(vid->device, &xfer, USB_BULK, vid->vsEndpoint);
            usb_inTransaction(&xfer, false, pktBuf, pktSize);
            usb_scheduleTransfer(&xfer);
            usb_waitForTransfer(&xfer);
            ok = xfer.success;
            actualLen = xfer.actualLength;
            usb_destructTransfer(&xfer);
            if (!ok) { failPkts++; break; }
        }
        totalPkts++;

        if (actualLen < 2)
            continue;

        uint8_t hdrLen  = pktBuf[0];
        uint8_t hdrInfo = pktBuf[1];
        if (hdrLen < 2 || hdrLen > actualLen || (hdrInfo & UVC_STREAM_ERR))
            continue;

        int fid = hdrInfo & UVC_STREAM_FID;
        BOOL isEof = (hdrInfo & UVC_STREAM_EOF) ? TRUE : FALSE;
        uint32_t payloadLen = actualLen - hdrLen;

        // Frame boundary synchronization: wait for EOF or FID flip (or MJPEG SOI 0xFF 0xD8)
        if (!synced)
        {
            if (pixFmt == UVC_FMT_MJPEG && payloadLen >= 2 &&
                pktBuf[hdrLen] == 0xFF && pktBuf[hdrLen + 1] == 0xD8)
            {
                synced = TRUE;
                activeFid = fid;
            }
            else if (lastFid >= 0 && fid != lastFid)
            {
                synced = TRUE;
                activeFid = fid;
            }
            else if (isEof)
            {
                lastFid = fid;
                synced = TRUE;
                activeFid = -1; // next packet starts new frame
                continue;
            }
            else if (p >= 220 && payloadLen > 0)
            {
                // Fallback if camera doesn't toggle FID
                synced = TRUE;
                activeFid = fid;
            }
            else
            {
                lastFid = fid;
                continue;
            }
        }

        if (activeFid < 0 && payloadLen > 0)
            activeFid = fid;
        else if (activeFid >= 0 && fid != activeFid && dstPos > 0)
        {
            // Next frame started before EOF flag was seen
            gotEof = TRUE;
            break;
        }

        if (payloadLen > 0)
        {
            nonEmptyPkts++;
            uint32_t copyLen = payloadLen;
            if (dstPos + copyLen > vid->rawFrameBufSize)
                copyLen = vid->rawFrameBufSize - dstPos;
            if (copyLen > 0)
            {
                MemCpy(vid->rawFrameBuf + dstPos, pktBuf + hdrLen, copyLen);
                dstPos += copyLen;
            }
        }

        if (isEof && dstPos > 0)
            gotEof = TRUE;
        if (pixFmt == UVC_FMT_YUY2 && dstPos >= expectedBytes)
            gotEof = TRUE;
    }

    FreeMemory(pktBuf);

    vid->lastPkts      = totalPkts;
    vid->lastNonEmpty  = nonEmptyPkts;
    vid->lastBytes     = dstPos;
    vid->lastFailCount = failPkts;

    BOOL okDecode = FALSE;
    int finalW = srcW, finalH = srcH;
    if (dstPos > 0)
    {
        if (pixFmt == UVC_FMT_MJPEG)
        {
            okDecode = decode_mjpeg_frame(vid->rawFrameBuf, dstPos, outRGB32, maxW, maxH, &finalW, &finalH);
        }
        else
        {
            if (srcW <= maxW && srcH <= maxH)
            {
                USB_Video_ConvertYUY2ToRGB32(vid->rawFrameBuf, outRGB32, srcW, srcH);
                finalW = srcW; finalH = srcH;
                okDecode = TRUE;
            }
            else
            {
                DWORD* tmp = (DWORD*)AllocateMemory((QWORD)srcW * (QWORD)srcH * sizeof(DWORD));
                if (tmp)
                {
                    USB_Video_ConvertYUY2ToRGB32(vid->rawFrameBuf, tmp, srcW, srcH);
                    scale_rgb32_fit(tmp, srcW, srcH, outRGB32, maxW, maxH, &finalW, &finalH);
                    FreeMemory(tmp);
                    okDecode = TRUE;
                }
            }
        }
    }

    if (!vid->loggedFirstCapture)
    {
        vid->loggedFirstCapture = TRUE;
        DebugLog_Write("UVC", "FIRST_CAP pkts=%u data=%u fail=%u bytes=%u eof=%d fmt=%d ok=%d %dx%d hdr=%02X%02X",
                       totalPkts, nonEmptyPkts, failPkts, dstPos, gotEof ? 1 : 0, (int)pixFmt,
                       okDecode ? 1 : 0, finalW, finalH,
                       (dstPos >= 1) ? vid->rawFrameBuf[0] : 0,
                       (dstPos >= 2) ? vid->rawFrameBuf[1] : 0);
    }

    if (okDecode)
    {
        vid->framesCaptured++;
        if (outW) *outW = finalW;
        if (outH) *outH = finalH;
        return TRUE;
    }
    return FALSE;
}

BOOL USB_Video_CaptureFrame(int devIndex, DWORD* outRGB32, int maxW, int maxH, int* outW, int* outH)
{
    if (!outRGB32)
        return FALSE;
    usb_device_t* device = video_acquire(devIndex);
    if (!device)
        return FALSE;
    BOOL ok = video_capture_frame(devIndex, outRGB32, maxW, maxH, outW, outH);
    usb_releaseDevice(device);
    return ok;
}

void USB_Video_GetDebugStatus(int devIndex, char* outBuf, int cap)
{
    if (!outBuf || cap <= 0) return;
    outBuf[0] = '\0';
    video_ensure_init();
    if (devIndex < 0 || devIndex >= USB_VIDEO_MAX_DEVICES || !gs_videoDevices[devIndex].active)
        return;
    usb_video_device_t* v = &gs_videoDevices[devIndex];
    const char* fn = "RAW";
    int fw = 0, fh = 0;
    if (v->frameCount > 0)
    {
        uvc_frame_desc_t* fr = &v->frames[v->selectedFrame];
        fn = (fr->pixelFormat == UVC_FMT_YUY2) ? "YUY2" :
             (fr->pixelFormat == UVC_FMT_NV12) ? "NV12" : "MJPEG";
        fw = fr->width; fh = fr->height;
    }
    SPrintf(outBuf, "UVC %s %dx%d alt=%u mps=%u | pkts=%u/%u B=%u fail=%u ok=%u",
            fn, fw, fh, (DWORD)v->vsAltSetting, (DWORD)v->vsEpMps,
            v->lastNonEmpty, v->lastPkts, v->lastBytes, v->lastFailCount, v->framesCaptured);
}

void USB_Video_PrintInfo(void)
{
    int i, f, found = 0;
    video_ensure_init();
    Printf("---------------- USB Video / UVC Webcams (Class 0x0E) ----------\n");
    for (i = 0; i < USB_VIDEO_MAX_DEVICES; i++)
    {
        usb_video_device_t* v = &gs_videoDevices[i];
        if (!v->active) continue;
        found++;
        Printf("  [Camera #%d] UVC %x.%02x VID=0x%04X PID=0x%04X",
               i, (v->bcdUVC >> 8) & 0xFF, v->bcdUVC & 0xFF,
               v->device->vendor, v->device->product);
        if (v->device->productName[0])
            Printf(" (%s)", v->device->productName);
        Printf("\n");
        Printf("    VC if=%d, VS if=%d alt=%d ep=0x%02X (%s mps=%d) frames=%u captured=%u\n",
               v->vcInterfaceNum, v->vsInterfaceNum, v->vsAltSetting, v->vsEpAddr,
               (v->vsEpType == EP_ISOCHRONOUS) ? "ISO" : "BULK",
               v->vsEpMps, v->frameCount, v->framesCaptured);
        for (f = 0; f < v->frameCount; f++)
        {
            uvc_frame_desc_t* fr = &v->frames[f];
            const char* fn = (fr->pixelFormat == UVC_FMT_YUY2) ? "YUY2" :
                             (fr->pixelFormat == UVC_FMT_NV12) ? "NV12" : "MJPEG";
            uint32_t fps = fr->defaultInterval ? (10000000U / fr->defaultInterval) : 30;
            Printf("      #%d: %s %ux%u @ %ufps%s\n",
                   f, fn, fr->width, fr->height, fps,
                   (f == v->selectedFrame) ? " [default]" : "");
        }
    }
    if (found == 0)
        Printf("  (No USB Video / UVC Webcams connected)\n");
}
