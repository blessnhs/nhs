/**
 *  파일 : USB/usb_video.c
 *
 *  전체 기능 : USB 카메라(UVC) 드라이버
 *    설명자를 읽어 카메라가 낼 수 있는 화면 크기와 형식을 알아내고, PROBE/COMMIT으로 형식을 정한 뒤 사진을 한 장씩 받아 32비트 색으로 바꾼다
 *    USB 묶음의 앞에는 짧은 머리가 있고, 그 안의 FID 비트가 뒤바뀌면 새 사진, EOF 비트가 1이면 사진의 끝이다
 *    YUY2(압축하지 않은 색)와 MJPEG(사진마다 JPEG)을 다룬다
 *
 *  이 파일을 쓰는 곳 : CameraApp.c, USB/usb.c, ConsoleShell.c
 */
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

/**
 *  카메라 표를 처음 한 번 비우기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] UsbCamCmd() → USB_Video_PrintInfo() → video_ensure_init()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → hc_detachHubChildDevice() → usb_destroyDevice() → usb_destroyVideo() → video_find_by_device() → video_ensure_init()
 *  호출하는 곳 : video_find_by_device(), usb_setupVideo(), USB_Video_IsAvailable(), USB_Video_GetDeviceCount(), video_acquire(), USB_Video_GetDebugStatus(), USB_Video_PrintInfo()
 *  호출하는 함수 : memset()
 */
static void video_ensure_init(void)
{
    if (!gs_videoInit)
    {
        memset(gs_videoDevices, 0, sizeof(gs_videoDevices));
        gs_videoInit = TRUE;
    }
}

/**
 *  USB 장치에 해당하는 카메라 찾기
 *
 *  입력   : dev (usb_device_t*) - USB 장치
 *  반환   : usb_video_device_t* - 카메라, 없으면 0
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_detachHubChildDevice() → usb_destroyDevice() → usb_destroyVideo() → video_find_by_device()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → hc_detachHubChildDevice() → usb_destroyDevice() → usb_destroyVideo() → video_find_by_device()
 *  호출하는 곳 : usb_setupVideo(), usb_destroyVideo()
 *  호출하는 함수 : video_ensure_init()
 */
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

/**
 *  번호가 맞는 받기 엔드포인트 찾기
 *
 *  입력   : dev (usb_device_t*) - USB 장치
 *           epNum (uint8_t) - 엔드포인트 번호
 *  반환   : usb_endpoint_t* - 엔드포인트, 없으면 0
 *  콜스택 : 부트로더 → START → Main() → … → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_StartStream() → video_start_stream() → video_find_in_endpoint()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupVideo() → video_parse_config_descriptor() → video_find_in_endpoint()
 *  호출하는 곳 : video_parse_config_descriptor(), video_start_stream()
 */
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

/**
 *  메모리에서 16비트 값 읽기 (낮은 바이트가 먼저)
 *
 *  입력   : p (const uint8_t*) - 읽을 위치
 *  반환   : uint16_t - 값
 *  콜스택 : 부트로더 → START → Main() → … → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupVideo() → video_parse_config_descriptor() → rd_u16()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupVideo() → video_parse_config_descriptor() → rd_u16()
 *  호출하는 곳 : video_parse_config_descriptor()
 */
static uint16_t rd_u16(const uint8_t* p)
{
    // [비트] 둘째 바이트를 8비트 위로 올려 합친다
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

/**
 *  메모리에서 32비트 값 읽기 (낮은 바이트가 먼저)
 *
 *  입력   : p (const uint8_t*) - 읽을 위치
 *  반환   : uint32_t - 값
 *  콜스택 : 부트로더 → START → Main() → … → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupVideo() → video_parse_config_descriptor() → rd_u32()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupVideo() → video_parse_config_descriptor() → rd_u32()
 *  호출하는 곳 : video_parse_config_descriptor()
 */
static uint32_t rd_u32(const uint8_t* p)
{
    // [비트] 바이트를 0, 8, 16, 24비트 위로 올려 합친다
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/**
 *  구성 설명자를 처음부터 끝까지 읽어 카메라의 정보를 모으기
 *
 *  기능   : 설명자는 [길이, 종류, 내용]이 이어진 것이다. 화면 형식, 크기의 목록, 스트림용 엔드포인트와 그 대체 설정들을 모은다
 *  입력   : vid (usb_video_device_t*) - 카메라 (모은 정보를 넣는다)
 *  출력   : vid (usb_video_device_t*) - 카메라 (모은 정보를 넣는다)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupVideo() → video_parse_config_descriptor()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupVideo() → video_parse_config_descriptor()
 *  호출하는 곳 : usb_setupVideo()
 *  호출하는 함수 : rd_u16(), rd_u32(), video_find_in_endpoint()
 */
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
            // [비트] 비트 1~0 = 전송 종류 (1 = 등시, 2 = 벌크, 3 = 인터럽트)
            uint8_t xferType = epd->attributes & 0x03;
            // [비트] 비트 3~0 = 엔드포인트 번호
            uint8_t epNum    = epd->endpointAddress & 0x0F;
            // [비트] 비트 7 = 방향 (1 = 받기)
            BOOL    isIn     = (epd->endpointAddress & 0x80) ? TRUE : FALSE;

            if (isIn && epNum != 0 && (xferType == EP_ISOCHRONOUS || xferType == EP_BULK))
            {
                if (headerEpAddr == 0 || epd->endpointAddress == headerEpAddr)
                {
                    uint16_t rawMps = epd->maxPacketSize;
                    // [비트] 비트 10~0 = 최대 패킷, 비트 12~11 = 마이크로프레임마다 더 보내는 수. 곱하면 한 번에 받는 가장 큰 크기다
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

/**
 *  카메라 인터페이스 준비하기 (usb.c의 드라이버 표에서 부른다)
 *
 *  기능   : 한 카메라에 인터페이스가 둘(제어, 스트림)이라 이미 준비했으면 다시 하지 않는다
 *  입력   : interface (usb_interface_t*) - USB 인터페이스
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupVideo()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupVideo()
 *  호출하는 곳 : usb_setupDevice()
 *  호출하는 함수 : video_ensure_init(), video_find_by_device(), printf(), memset(), video_parse_config_descriptor()
 */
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
        printf("\n[USB-Video] Maximum UVC device count reached.");
        return;
    }

    usb_video_device_t* vid = &gs_videoDevices[slot];
    memset(vid, 0, sizeof(usb_video_device_t));
    vid->active = TRUE;
    vid->device = interface->device;
    vid->bcdUVC = 0x0100;
    interface->data = vid;

    video_parse_config_descriptor(vid);

    printf("\n[USB-Video] Registered UVC %x.%02x Webcam #%d VID=%04X PID=%04X",
           // [비트] 비트 15~8 = 버전의 큰 자리, 비트 7~0 = 작은 자리
           (vid->bcdUVC >> 8) & 0xFF, vid->bcdUVC & 0xFF,
           slot, vid->device->vendor, vid->device->product);
    if (vid->device->productName[0])
        printf(" (%s)", vid->device->productName);
    printf("\n[USB-Video]   VC if=%d, VS if=%d alt=%d ep=0x%02X (%s mps=%d), formats/frames=%d",
           vid->vcInterfaceNum, vid->vsInterfaceNum, vid->vsAltSetting, vid->vsEpAddr,
           (vid->vsEpType == EP_ISOCHRONOUS) ? "ISO" : "BULK",
           vid->vsEpMps, vid->frameCount);
    if (vid->frameCount > 0)
    {
        uvc_frame_desc_t* fr = &vid->frames[vid->selectedFrame];
        const char* fn = (fr->pixelFormat == UVC_FMT_YUY2) ? "YUY2" :
                         (fr->pixelFormat == UVC_FMT_NV12) ? "NV12" : "MJPEG";
        printf(" [default: %s %ux%u]", fn, fr->width, fr->height);
    }
}

/**
 *  카메라가 빠졌을 때 정리하기
 *
 *  입력   : interface (usb_interface_t*) - USB 인터페이스
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_detachHubChildDevice() → usb_destroyDevice() → usb_destroyVideo()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → hc_detachHubChildDevice() → usb_destroyDevice() → usb_destroyVideo()
 *  호출하는 곳 : usb_destroyDevice()
 *  호출하는 함수 : video_find_by_device(), FreeMemory(), printf(), memset()
 */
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
        printf("\n[USB-Video] Detached UVC camera VID=%04X PID=%04X",
               vid->device->vendor, vid->device->product);
        memset(vid, 0, sizeof(usb_video_device_t));
    }
    interface->data = 0;
}

/**
 *  사진을 받을 수 있는 카메라가 있는가
 *
 *  입력   : 없음
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_IsAvailable()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_IsAvailable()
 *  호출하는 곳 : CameraAppTask()
 *  호출하는 함수 : video_ensure_init()
 */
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

/**
 *  꽂힌 카메라 수
 *
 *  입력   : 없음
 *  반환   : int - 수
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : video_ensure_init()
 */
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

/**
 *  카메라의 USB 장치를 잡아 두기 (쓰는 동안 빠져도 메모리가 사라지지 않게)
 *
 *  기능   : Returns the USB device of an active camera with a reference held, 0 if it is unplugged.
 *  입력   : devIndex (int) - 카메라 번호 (0부터)
 *  반환   : usb_device_t* - USB 장치, 빠졌으면 0. 다 쓰면 usb_releaseDevice()로 놓는다
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_StartStream() → video_acquire()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_StartStream() → video_acquire()
 *  호출하는 곳 : USB_Video_StartStream(), USB_Video_StopStream(), USB_Video_CaptureFrame()
 *  호출하는 함수 : video_ensure_init(), usb_acquireDevicePtr()
 */
static usb_device_t* video_acquire(int devIndex)
{
    video_ensure_init();
    if (devIndex < 0 || devIndex >= USB_VIDEO_MAX_DEVICES || !gs_videoDevices[devIndex].active)
        return 0;
    usb_device_t* device = gs_videoDevices[devIndex].device;
    return usb_acquireDevicePtr(device) ? device : 0;
}

/**
 *  화면 형식을 정하고 사진 보내기를 시작하게 하기
 *
 *  기능   : 원하는 형식을 보내고(PROBE), 카메라가 정한 값을 읽고, 그 값으로 확정(COMMIT)한다
 *           등시 전송이면 필요한 속도가 나오는 대체 설정 중에서 가장 작은 것을 고른다
 *  입력   : devIndex (int) - 카메라 번호 (0부터)
 *  반환   : BOOL - 시작했으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_StartStream() → video_start_stream()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_StartStream() → video_start_stream()
 *  호출하는 곳 : USB_Video_StartStream(), video_capture_frame()
 *  호출하는 함수 : memset(), usb_controlOut(), usb_controlIn(), video_find_in_endpoint(), usb_setInterface(), xhci_reconfigureEndpoint(), DebugLog_Write(), FreeMemory(), AllocateMemory()
 */
static BOOL video_start_stream(int devIndex)
{
    usb_video_device_t* vid = &gs_videoDevices[devIndex];
    if (!vid->active || !vid->hasStream || !vid->vsEndpoint)
        return FALSE;
    if (vid->streaming)
        return TRUE;

    uint16_t probeLen = (vid->bcdUVC >= 0x0110) ? 34 : 26;
    uvc_probe_commit_t probe;
    memset(&probe, 0, sizeof(probe));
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
        // [비트] 비트 3~0 = 엔드포인트 번호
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

/**
 *  카메라 켜기
 *
 *  입력   : devIndex (int) - 카메라 번호 (0부터)
 *  반환   : BOOL - 켰으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_StartStream()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_StartStream()
 *  호출하는 곳 : CameraAppTask()
 *  호출하는 함수 : video_acquire(), video_start_stream(), usb_releaseDevice()
 */
BOOL USB_Video_StartStream(int devIndex)
{
    usb_device_t* device = video_acquire(devIndex);
    if (!device)
        return FALSE;
    BOOL ok = video_start_stream(devIndex);
    usb_releaseDevice(device);
    return ok;
}

/**
 *  카메라 끄기 (대체 설정을 0으로 되돌린다)
 *
 *  입력   : devIndex (int) - 카메라 번호 (0부터)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_StopStream()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_StopStream()
 *  호출하는 곳 : CameraAppTask()
 *  호출하는 함수 : video_acquire(), usb_setInterface(), usb_releaseDevice()
 */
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

/**
 *  값을 0에서 255 사이로 자르기
 *
 *  입력   : v (int) - 값
 *  반환   : uint8_t - 자른 값
 *  콜스택 : 부트로더 → START → Main() → … → [gs_vstPrograms] CameraAppTask() → USB_Video_CaptureFrame() → video_capture_frame() → USB_Video_ConvertYUY2ToRGB32() → clamp_u8()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → … → [gs_vstPrograms] CameraAppTask() → USB_Video_CaptureFrame() → video_capture_frame() → USB_Video_ConvertYUY2ToRGB32() → clamp_u8()
 *  호출하는 곳 : USB_Video_ConvertYUY2ToRGB32()
 */
static inline uint8_t clamp_u8(int v)
{
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (uint8_t)v;
}

/**
 *  YUY2 사진을 32비트 색으로 바꾸기
 *
 *  기능   : YUY2는 두 점이 밝기(Y)는 따로, 색(U, V)은 함께 써서 4바이트다
 *  입력   : yuy2 (const uint8_t*) - 원래 사진
 *           width (int) - 너비
 *           height (int) - 높이
 *  출력   : rgb32 (DWORD*) - 바꾼 사진
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_CaptureFrame() → video_capture_frame() → USB_Video_ConvertYUY2ToRGB32()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → … → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_CaptureFrame() → video_capture_frame() → USB_Video_ConvertYUY2ToRGB32()
 *  호출하는 곳 : video_capture_frame()
 *  호출하는 함수 : clamp_u8()
 */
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

        // [비트] 붉은색 = Y + 1.402 V. 256을 곱한 수(359)로 계산하고 8비트를 내려 되돌린다
        int r0 = y0 + ((359 * v) >> 8);
        // [비트] 초록색 = Y - 0.344 U - 0.714 V
        int g0 = y0 - ((88 * u + 183 * v) >> 8);
        // [비트] 푸른색 = Y + 1.772 U
        int b0 = y0 + ((454 * u) >> 8);

        // [비트] 둘째 점도 같은 방법으로 계산한다
        int r1 = y1 + ((359 * v) >> 8);
        int g1 = y1 - ((88 * u + 183 * v) >> 8);
        int b1 = y1 + ((454 * u) >> 8);

        // [비트] 비트 31~24 = 0xFF, 23~16 = 붉은색, 15~8 = 초록색, 7~0 = 푸른색
        rgb32[i * 2 + 0] = 0xFF000000U | ((DWORD)clamp_u8(r0) << 16) | ((DWORD)clamp_u8(g0) << 8) | (DWORD)clamp_u8(b0);
        // [비트] 둘째 점의 색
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

/**
 *  사진을 정해진 크기 안에 비율을 지켜 줄이기
 *
 *  입력   : src (const DWORD*) - 원래 사진
 *           sw (int) - 원래 너비
 *           sh (int) - 원래 높이
 *           maxW (int) - outRGB32에 들어가는 가장 큰 너비
 *           maxH (int) - outRGB32에 들어가는 가장 큰 높이
 *           outW (int*) - 실제 너비 (NULL이면 넣지 않는다)
 *           outH (int*) - 실제 높이 (NULL이면 넣지 않는다)
 *  출력   : dst (DWORD*) - 줄인 사진
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_CaptureFrame() → video_capture_frame() → scale_rgb32_fit()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → … → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_CaptureFrame() → video_capture_frame() → scale_rgb32_fit()
 *  호출하는 곳 : decode_mjpeg_frame(), video_capture_frame()
 */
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

/**
 *  MJPEG 사진 한 장 풀기
 *
 *  기능   : UVC 카메라는 허프만 표(DHT)를 빼고 보내는 일이 많으므로, 없으면 표준 표를 끼워 넣은 뒤 JPEG.c로 푼다
 *  입력   : data (const uint8_t*) - JPEG 데이터
 *           len (uint32_t) - 바이트 수
 *           outRGB32 (DWORD*) - 32비트 색으로 바꾼 사진
 *           maxW (int) - outRGB32에 들어가는 가장 큰 너비
 *           maxH (int) - outRGB32에 들어가는 가장 큰 높이
 *           outW (int*) - 실제 너비 (NULL이면 넣지 않는다)
 *           outH (int*) - 실제 높이 (NULL이면 넣지 않는다)
 *  반환   : BOOL - 풀었으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_CaptureFrame() → video_capture_frame() → decode_mjpeg_frame()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → … → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_CaptureFrame() → video_capture_frame() → decode_mjpeg_frame()
 *  호출하는 곳 : video_capture_frame()
 *  호출하는 함수 : AllocateMemory(), memcpy(), memset(), JPEGInit(), JPEGDecode(), scale_rgb32_fit(), FreeMemory()
 */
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
        // [비트] JPEG는 높은 바이트가 먼저다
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
            memcpy(patched, data, sosPos);
            memcpy(patched + sosPos, gs_mjpegStdDHT, sizeof(gs_mjpegStdDHT));
            memcpy(patched + sosPos + sizeof(gs_mjpegStdDHT), data + sosPos, len - sosPos);
            jpgData = patched;
        }
    }

    BOOL decoded = FALSE;
    JPEG* jpg = (JPEG*)AllocateMemory(sizeof(JPEG));
    if (jpg)
    {
        memset(jpg, 0, sizeof(JPEG));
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

/**
 *  사진 한 장 받기 (가장 오래 0.45초)
 *
 *  기능   : 먼저 사진의 시작(JPEG 시작 표시, FID가 바뀜, EOF 다음)을 찾고, 끝날 때까지 묶음을 이어 붙인 뒤 색을 바꾼다
 *  입력   : devIndex (int) - 카메라 번호 (0부터)
 *           outRGB32 (DWORD*) - 32비트 색으로 바꾼 사진
 *           maxW (int) - outRGB32에 들어가는 가장 큰 너비
 *           maxH (int) - outRGB32에 들어가는 가장 큰 높이
 *           outW (int*) - 실제 너비 (NULL이면 넣지 않는다)
 *           outH (int*) - 실제 높이 (NULL이면 넣지 않는다)
 *  반환   : BOOL - 받았으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_CaptureFrame() → video_capture_frame()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_CaptureFrame() → video_capture_frame()
 *  호출하는 곳 : USB_Video_CaptureFrame()
 *  호출하는 함수 : video_start_stream(), AllocateMemory(), GetTickCount(), usb_IsochronousInTransferEx(), memset(), usb_constructTransfer(), usb_inTransaction(), usb_scheduleTransfer(), usb_waitForTransfer(), usb_destructTransfer() 외 6개
 */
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
            memset(&xfer, 0, sizeof(xfer));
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
        // [비트] 머리가 이상하거나 오류 비트가 있는 묶음은 버린다
        if (hdrLen < 2 || hdrLen > actualLen || (hdrInfo & UVC_STREAM_ERR))
            continue;

        // [비트] 비트 0(FID) = 사진마다 뒤바뀌는 표시
        int fid = hdrInfo & UVC_STREAM_FID;
        // [비트] 비트 1(EOF) = 사진의 끝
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
                memcpy(vid->rawFrameBuf + dstPos, pktBuf + hdrLen, copyLen);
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

/**
 *  사진 한 장 받기 (카메라 앱에서 부른다)
 *
 *  입력   : devIndex (int) - 카메라 번호 (0부터)
 *           outRGB32 (DWORD*) - 32비트 색으로 바꾼 사진
 *           maxW (int) - outRGB32에 들어가는 가장 큰 너비
 *           maxH (int) - outRGB32에 들어가는 가장 큰 높이
 *           outW (int*) - 실제 너비 (NULL이면 넣지 않는다)
 *           outH (int*) - 실제 높이 (NULL이면 넣지 않는다)
 *  반환   : BOOL - 받았으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_CaptureFrame()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_CaptureFrame()
 *  호출하는 곳 : CameraAppTask()
 *  호출하는 함수 : video_acquire(), video_capture_frame(), usb_releaseDevice()
 */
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

/**
 *  마지막 사진의 묶음 수, 크기, 오류 수를 글로 만들기
 *
 *  입력   : devIndex (int) - 카메라 번호 (0부터)
 *           cap (int) - outBuf의 크기
 *  출력   : outBuf (char*) - 글
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_GetDebugStatus()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_GetDebugStatus()
 *  호출하는 곳 : CameraAppTask()
 *  호출하는 함수 : video_ensure_init(), sprintf()
 */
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
    sprintf(outBuf, "UVC %s %dx%d alt=%u mps=%u | pkts=%u/%u B=%u fail=%u ok=%u",
            fn, fw, fh, (DWORD)v->vsAltSetting, (DWORD)v->vsEpMps,
            v->lastNonEmpty, v->lastPkts, v->lastBytes, v->lastFailCount, v->framesCaptured);
}

/**
 *  카메라의 정보 출력 (콘솔 명령)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] UsbCamCmd() → USB_Video_PrintInfo()
 *  호출하는 곳 : UsbCamCmd(), usb_printDeviceList()
 *  호출하는 함수 : video_ensure_init(), printf()
 */
void USB_Video_PrintInfo(void)
{
    int i, f, found = 0;
    video_ensure_init();
    printf("---------------- USB Video / UVC Webcams (Class 0x0E) ----------\n");
    for (i = 0; i < USB_VIDEO_MAX_DEVICES; i++)
    {
        usb_video_device_t* v = &gs_videoDevices[i];
        if (!v->active) continue;
        found++;
        printf("  [Camera #%d] UVC %x.%02x VID=0x%04X PID=0x%04X",
               // [비트] 비트 15~8 = 버전의 큰 자리, 비트 7~0 = 작은 자리
               i, (v->bcdUVC >> 8) & 0xFF, v->bcdUVC & 0xFF,
               v->device->vendor, v->device->product);
        if (v->device->productName[0])
            printf(" (%s)", v->device->productName);
        printf("\n");
        printf("    VC if=%d, VS if=%d alt=%d ep=0x%02X (%s mps=%d) frames=%u captured=%u\n",
               v->vcInterfaceNum, v->vsInterfaceNum, v->vsAltSetting, v->vsEpAddr,
               (v->vsEpType == EP_ISOCHRONOUS) ? "ISO" : "BULK",
               v->vsEpMps, v->frameCount, v->framesCaptured);
        for (f = 0; f < v->frameCount; f++)
        {
            uvc_frame_desc_t* fr = &v->frames[f];
            const char* fn = (fr->pixelFormat == UVC_FMT_YUY2) ? "YUY2" :
                             (fr->pixelFormat == UVC_FMT_NV12) ? "NV12" : "MJPEG";
            uint32_t fps = fr->defaultInterval ? (10000000U / fr->defaultInterval) : 30;
            printf("      #%d: %s %ux%u @ %ufps%s\n",
                   f, fn, fr->width, fr->height, fps,
                   (f == v->selectedFrame) ? " [default]" : "");
        }
    }
    if (found == 0)
        printf("  (No USB Video / UVC Webcams connected)\n");
}
