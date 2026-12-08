#include "usb_video.h"
#include "usb_hc.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Console.h"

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
                    // Choose a reasonable streaming alt-setting (prefer highest MPS <= 1024 for broad HC compatibility)
                    if (!vid->hasStream || (mps > vid->vsEpMps && mps <= 1024))
                    {
                        vid->hasStream    = TRUE;
                        vid->vsAltSetting = curAltSet;
                        vid->vsEpAddr     = epd->endpointAddress;
                        vid->vsEpType     = xferType;
                        vid->vsEpMps      = mps;
                        vid->vsEndpoint   = video_find_in_endpoint(dev, epNum);
                    }
                }
            }
        }

        ptr += len;
    }

    // Pick preferred default frame: YUY2 320x240 or 640x480 if available, otherwise frame 0
    vid->selectedFrame = 0;
    int i;
    for (i = 0; i < vid->frameCount; i++)
    {
        if (vid->frames[i].pixelFormat == UVC_FMT_YUY2 &&
            (vid->frames[i].width == 320 || vid->frames[i].width == 640))
        {
            vid->selectedFrame = i;
            if (vid->frames[i].width == 320) break;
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

BOOL USB_Video_StartStream(int devIndex)
{
    video_ensure_init();
    if (devIndex < 0 || devIndex >= USB_VIDEO_MAX_DEVICES)
        return FALSE;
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

    // Activate streaming alternate setting (for Isochronous endpoints)
    if (vid->vsAltSetting > 0)
        usb_setInterface(vid->device, vid->vsAltSetting, vid->vsInterfaceNum);

    // Allocate raw capture buffer
    uint32_t bufSz = probe.dwMaxVideoFrameSize;
    if (bufSz == 0 && vid->frameCount > 0)
        bufSz = vid->frames[vid->selectedFrame].maxFrameBytes;
    if (bufSz == 0)
        bufSz = 320 * 240 * 2;
    if (bufSz > 1024 * 1024)
        bufSz = 1024 * 1024;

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

void USB_Video_StopStream(int devIndex)
{
    video_ensure_init();
    if (devIndex < 0 || devIndex >= USB_VIDEO_MAX_DEVICES)
        return;
    usb_video_device_t* vid = &gs_videoDevices[devIndex];
    if (!vid->active || !vid->streaming)
        return;

    if (vid->vsAltSetting > 0)
        usb_setInterface(vid->device, 0, vid->vsInterfaceNum);
    vid->streaming = FALSE;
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

BOOL USB_Video_CaptureFrame(int devIndex, DWORD* outRGB32, int maxW, int maxH, int* outW, int* outH)
{
    video_ensure_init();
    if (devIndex < 0 || devIndex >= USB_VIDEO_MAX_DEVICES || !outRGB32)
        return FALSE;
    usb_video_device_t* vid = &gs_videoDevices[devIndex];
    if (!vid->active || !vid->hasStream || !vid->vsEndpoint)
        return FALSE;

    if (!vid->streaming && !USB_Video_StartStream(devIndex))
        return FALSE;

    int w = (vid->frameCount > 0) ? vid->frames[vid->selectedFrame].width  : 320;
    int h = (vid->frameCount > 0) ? vid->frames[vid->selectedFrame].height : 240;
    if (w > maxW) w = maxW;
    if (h > maxH) h = maxH;

    uint32_t pktSize = vid->vsEpMps ? vid->vsEpMps : 512;
    uint8_t* pktBuf = (uint8_t*)AllocateMemory(pktSize);
    if (!pktBuf)
        return FALSE;

    uint32_t dstPos = 0;
    BOOL gotEof = FALSE;
    int maxPackets = 256;
    int p;
    for (p = 0; p < maxPackets && dstPos < vid->rawFrameBufSize && !gotEof; p++)
    {
        MemSet(pktBuf, 0, pktSize);
        if (vid->vsEpType == EP_ISOCHRONOUS)
        {
            usb_IsochronousInTransfer(vid->device, vid->vsEndpoint, pktSize, pktBuf, 1, 1);
        }
        else
        {
            usb_transfer_t xfer;
            usb_constructTransfer(vid->device, &xfer, USB_BULK, vid->vsEndpoint);
            usb_inTransaction(&xfer, false, pktBuf, pktSize);
            usb_scheduleTransfer(&xfer);
            usb_waitForTransfer(&xfer);
            usb_destructTransfer(&xfer);
            if (!xfer.success)
                break;
        }

        uint8_t hdrLen = pktBuf[0];
        uint8_t hdrInfo = (pktSize >= 2) ? pktBuf[1] : 0;
        if (hdrLen >= 2 && hdrLen < pktSize && !(hdrInfo & UVC_STREAM_ERR))
        {
            uint32_t payloadLen = pktSize - hdrLen;
            if (dstPos + payloadLen > vid->rawFrameBufSize)
                payloadLen = vid->rawFrameBufSize - dstPos;
            MemCpy(vid->rawFrameBuf + dstPos, pktBuf + hdrLen, payloadLen);
            dstPos += payloadLen;
            if (hdrInfo & UVC_STREAM_EOF)
                gotEof = TRUE;
        }
    }

    FreeMemory(pktBuf);

    if (dstPos > 0)
    {
        USB_Video_ConvertYUY2ToRGB32(vid->rawFrameBuf, outRGB32, w, h);
        vid->framesCaptured++;
        if (outW) *outW = w;
        if (outH) *outH = h;
        return TRUE;
    }
    return FALSE;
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
