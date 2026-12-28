/**
 *  파일 : USB/usb_video.h
 *
 *  전체 기능 : USB 카메라(UVC)의 상수, 구조체, 함수 선언
 */
#ifndef USB_VIDEO_H
#define USB_VIDEO_H

#include "usb.h"

// USB Video Class (UVC, Class 0x0E)
#define USB_CLASS_VIDEO                 0x0E
#define USB_SUBCLASS_VIDEOCONTROL       0x01
#define USB_SUBCLASS_VIDEOSTREAMING     0x02
#define USB_SUBCLASS_VIDEO_COLLECTION   0x03

// Class-specific descriptor types
#define UVC_DESC_CS_INTERFACE           0x24
#define UVC_DESC_CS_ENDPOINT            0x25

// Video Control Class-Specific Interface Descriptor Subtypes
#define UVC_VC_HEADER                   0x01
#define UVC_VC_INPUT_TERMINAL           0x02
#define UVC_VC_OUTPUT_TERMINAL          0x03
#define UVC_VC_SELECTOR_UNIT            0x04
#define UVC_VC_PROCESSING_UNIT          0x05

// Video Streaming Class-Specific Interface Descriptor Subtypes
#define UVC_VS_INPUT_HEADER             0x01
#define UVC_VS_FORMAT_UNCOMPRESSED      0x04
#define UVC_VS_FRAME_UNCOMPRESSED       0x05
#define UVC_VS_FORMAT_MJPEG             0x06
#define UVC_VS_FRAME_MJPEG              0x07

// UVC Class-Specific Requests
#define UVC_SET_CUR                     0x01
#define UVC_GET_CUR                     0x81
#define UVC_GET_MIN                     0x82
#define UVC_GET_MAX                     0x83
#define UVC_GET_DEF                     0x87

// Video Streaming Interface Control Selectors (wValue high byte)
#define UVC_VS_PROBE_CONTROL            0x01
#define UVC_VS_COMMIT_CONTROL           0x02

// Payload header flags
#define UVC_STREAM_FID                  0x01
#define UVC_STREAM_EOF                  0x02
#define UVC_STREAM_ERR                  0x40

#define USB_VIDEO_MAX_DEVICES           4
#define USB_VIDEO_MAX_FRAMES            16
#define USB_VIDEO_MAX_ALTS              16

typedef struct
{
    uint8_t  altSetting;
    uint8_t  epAddr;
    uint8_t  epType;
    uint16_t mps;
    uint16_t rawMps;
    uint8_t  interval;
} uvc_alt_desc_t;

typedef enum
{
    UVC_FMT_NONE = 0,
    UVC_FMT_YUY2 = 1,
    UVC_FMT_NV12 = 2,
    UVC_FMT_MJPEG = 3
} uvc_pixel_format_t;

typedef struct
{
    uint8_t            formatIndex;
    uint8_t            frameIndex;
    uvc_pixel_format_t pixelFormat;
    uint16_t           width;
    uint16_t           height;
    uint32_t           maxFrameBytes;
    uint32_t           defaultInterval; // in 100ns units (333333 = 30fps)
} uvc_frame_desc_t;

// UVC 1.0/1.1 Video Probe and Commit Controls (26 bytes for UVC 1.0, 34 bytes for UVC 1.1)
typedef struct
{
    uint16_t bmHint;
    uint8_t  bFormatIndex;
    uint8_t  bFrameIndex;
    uint32_t dwFrameInterval;
    uint16_t wKeyFrameRate;
    uint16_t wPFrameRate;
    uint16_t wCompQuality;
    uint16_t wCompWindowSize;
    uint16_t wDelay;
    uint32_t dwMaxVideoFrameSize;
    uint32_t dwMaxPayloadTransferSize;
    // UVC 1.1 extension (bytes 26..33)
    uint32_t dwClockFrequency;
    uint8_t  bmFramingInfo;
    uint8_t  bPreferedVersion;
    uint8_t  bMinVersion;
    uint8_t  bMaxVersion;
} __attribute__((packed)) uvc_probe_commit_t;

typedef struct
{
    BOOL              active;
    usb_device_t*     device;
    uint16_t          bcdUVC;           // e.g. 0x0100, 0x0110, 0x0150
    uint32_t          clockFreq;
    uint8_t           vcInterfaceNum;
    uint8_t           vsInterfaceNum;
    uint8_t           cameraTerminalId;
    uint8_t           processingUnitId;

    // Negotiated streaming endpoint
    BOOL              hasStream;
    uint8_t           vsAltSetting;
    uint8_t           vsEpAddr;
    uint8_t           vsEpType;         // EP_ISOCHRONOUS or EP_BULK
    uint16_t          vsEpMps;
    uint16_t          vsEpRawMps;       // Raw wMaxPacketSize (bits 10:0 = MPS, bits 12:11 = additional tx/uframe)
    uint8_t           vsEpInterval;
    usb_endpoint_t*   vsEndpoint;

    // Supported VS alternate settings (for matching dwMaxPayloadTransferSize)
    uvc_alt_desc_t    alts[USB_VIDEO_MAX_ALTS];
    int               altCount;

    // Supported frames
    uvc_frame_desc_t  frames[USB_VIDEO_MAX_FRAMES];
    int               frameCount;
    int               selectedFrame;

    // Active stream state
    BOOL              streaming;
    uvc_probe_commit_t probeState;
    uint8_t*          rawFrameBuf;
    uint32_t          rawFrameBufSize;
    uint32_t          framesCaptured;
    uint32_t          lastPkts;
    uint32_t          lastNonEmpty;
    uint32_t          lastBytes;
    uint32_t          lastFailCount;
    BOOL              loggedFirstCapture;
} usb_video_device_t;

void usb_setupVideo(usb_interface_t* interface);
void usb_destroyVideo(usb_interface_t* interface);

BOOL USB_Video_IsAvailable(void);
int  USB_Video_GetDeviceCount(void);
BOOL USB_Video_StartStream(int devIndex);
void USB_Video_StopStream(int devIndex);
BOOL USB_Video_CaptureFrame(int devIndex, DWORD* outRGB32, int maxW, int maxH, int* outW, int* outH);
void USB_Video_ConvertYUY2ToRGB32(const uint8_t* yuy2, DWORD* rgb32, int width, int height);
void USB_Video_GetDebugStatus(int devIndex, char* outBuf, int cap);
void USB_Video_PrintInfo(void);

#endif /* USB_VIDEO_H */
