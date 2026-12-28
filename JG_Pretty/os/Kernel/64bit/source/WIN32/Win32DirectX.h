/**
 *  파일 : WIN32/Win32DirectX.h
 *
 *  전체 기능 : DirectDraw, DirectSound, DirectInput과 winmm(waveOut)의 상수와 구조체 정의
 *    COM 개체는 첫 필드가 함수 표(vtable)의 주소다. 프로그램은 표의 몇 번째 함수인지만 알고 부르므로, 표의 순서가 Windows SDK와
 *    같아야 한다.
 */
#ifndef __WIN32_DIRECTX_H__
#define __WIN32_DIRECTX_H__

#include "Win32Types.h"
#include "PELoader.h"

// ============================================================================
// DirectDraw (ddraw.dll) Constants & Standard x64 Struct Layouts
// ============================================================================
#define DD_OK                         0
#define DDERR_GENERIC                 ((W32_HRESULT)0x80004005)
#define DDERR_INVALIDPARAMS           ((W32_HRESULT)0x80070057)
#define DDERR_OUTOFMEMORY             ((W32_HRESULT)0x8007000E)
#define DDERR_NOTFOUND                ((W32_HRESULT)0x887600FF)
#define DDERR_UNSUPPORTED             ((W32_HRESULT)0x80004001)

#define DDSCL_FULLSCREEN              0x00000001U
#define DDSCL_NORMAL                  0x00000008U
#define DDSCL_EXCLUSIVE               0x00000010U

#define DDSD_CAPS                     0x00000001U
#define DDSD_HEIGHT                   0x00000002U
#define DDSD_WIDTH                    0x00000004U
#define DDSD_PITCH                    0x00000008U
#define DDSD_BACKBUFFERCOUNT          0x00000020U
#define DDSD_PIXELFORMAT              0x00001000U
#define DDSD_LPSURFACE                0x00000800U

#define DDSCAPS_BACKBUFFER            0x00000004U
#define DDSCAPS_COMPLEX               0x00000008U
#define DDSCAPS_FLIP                  0x00000010U
#define DDSCAPS_OFFSCREENPLAIN        0x00000040U
#define DDSCAPS_PALETTE               0x00000100U
#define DDSCAPS_PRIMARYSURFACE        0x00000200U
#define DDSCAPS_SYSTEMMEMORY          0x00000800U

#define DDPF_PALETTEINDEXED8          0x00000020U
#define DDPF_RGB                      0x00000040U

#define DDBLT_COLORFILL               0x00000400U
#define DDBLT_KEYSRC                  0x00008000U
#define DDBLT_WAIT                    0x01000000U

#define DDBLTFAST_NOCOLORKEY          0x00000000U
#define DDBLTFAST_SRCCOLORKEY         0x00000001U
#define DDBLTFAST_WAIT                0x00000010U

#define DDCKEY_SRCBLT                 0x00000008U

#define DDPCAPS_8BIT                  0x00000004U

typedef struct {
    DWORD dwCaps;
} W32_DDSCAPS;

typedef struct {
    DWORD dwColorSpaceLowValue;
    DWORD dwColorSpaceHighValue;
} W32_DDCOLORKEY;

typedef struct {
    DWORD dwSize;
    DWORD dwFlags;
    DWORD dwFourCC;
    DWORD dwRGBBitCount;
    DWORD dwRBitMask;
    DWORD dwGBitMask;
    DWORD dwBBitMask;
    DWORD dwRGBAlphaBitMask;
} W32_DDPIXELFORMAT;

typedef struct {
    DWORD             dwSize;
    DWORD             dwFlags;
    DWORD             dwHeight;
    DWORD             dwWidth;
    int               lPitch;
    DWORD             dwBackBufferCount;
    DWORD             dwMipMapCount;
    DWORD             dwAlphaBitDepth;
    DWORD             dwReserved;
    void*             lpSurface;
    W32_DDCOLORKEY    ddckCKDestOverlay;
    W32_DDCOLORKEY    ddckCKDestBlt;
    W32_DDCOLORKEY    ddckCKSrcOverlay;
    W32_DDCOLORKEY    ddckCKSrcBlt;
    W32_DDPIXELFORMAT ddpfPixelFormat;
    W32_DDSCAPS       ddsCaps;
} W32_DDSURFACEDESC;

typedef struct {
    DWORD          dwSize;
    DWORD          dwDDFX;
    DWORD          dwROP;
    DWORD          dwDDROP;
    DWORD          dwRotationAngle;
    DWORD          dwZBufferOpCode;
    DWORD          dwZBufferLow;
    DWORD          dwZBufferHigh;
    DWORD          dwZBufferBaseDest;
    DWORD          dwZDestConstBitDepth;
    DWORD          dwZDestConst;
    DWORD          dwZSrcConstBitDepth;
    DWORD          dwZSrcConst;
    DWORD          dwAlphaEdgeBlendBitDepth;
    DWORD          dwAlphaEdgeBlend;
    DWORD          dwReserved;
    DWORD          dwAlphaDestConstBitDepth;
    DWORD          dwAlphaDestConst;
    DWORD          dwAlphaSrcConstBitDepth;
    DWORD          dwAlphaSrcConst;
    DWORD          dwFillColor;
    W32_DDCOLORKEY ddckDestColorkey;
    W32_DDCOLORKEY ddckSrcColorkey;
} W32_DDBLTFX;

// ============================================================================
// DirectSound (dsound.dll) Structs
// ============================================================================
#define DS_OK                0
#define DSBCAPS_PRIMARYBUFFER 0x00000001U
#define DSBPLAY_LOOPING      0x00000001U
#define DSBSTATUS_PLAYING    0x00000001U
#define DSBSTATUS_LOOPING    0x00000004U

typedef struct {
    DWORD             dwSize;
    DWORD             dwFlags;
    DWORD             dwBufferBytes;
    DWORD             dwReserved;
    W32_WAVEFORMATEX* lpwfxFormat;
} W32_DSBUFFERDESC;

// ============================================================================
// WinMM (winmm.dll) WaveOut Structs
// ============================================================================
typedef struct {
    char* lpData;
    DWORD dwBufferLength;
    DWORD dwBytesRecorded;
    QWORD dwUser;
    DWORD dwFlags;
    DWORD dwLoops;
    void* lpNext;
    QWORD reserved;
} W32_WAVEHDR;

// Public resolver & lifecycle hooks
void* Win32_ResolveDirectXImport(const char* szFuncName);
void  Win32_CleanupDirectX(WIN32_PROCESS* pProc);

#endif /* __WIN32_DIRECTX_H__ */
