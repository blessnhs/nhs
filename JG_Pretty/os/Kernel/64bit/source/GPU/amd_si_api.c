/**
 *  파일 : GPU/amd_si_api.c
 *
 *  전체 기능 : AMD HD 7850 드라이버 4단계: 할 수 있는 일 알리기와, CPU로 하는 사각형 채우기, 복사
 *
 *  이 파일을 쓰는 곳 : Main.c
 */
/*
 * AMD Radeon HD 7850 (1002:6819, Pitcairn PRO / GCN 1.0) — Stage 4
 * Unified capability & 2D/3D API bridge.
 * Uses fast aligned CPU QWORD Fill / memcpy until Pitcairn microcode
 * (pitcairn_pfp/me/ce/mc/rlc/smc.bin) is loaded for active HW submission.
 */
#include "amd_si.h"
#include "../Utility.h"
#include "../DebugLog.h"

/**
 *  할 수 있는 일을 비트로 모으기
 *
 *  입력   : 없음
 *  반환   : BOOL - 쓸 수 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → AMD_SI_API_Init()
 *  호출하는 곳 : BootDevices()
 *  호출하는 함수 : AMD_SI_GetMutableState(), DebugLog_Write()
 */
BOOL AMD_SI_API_Init(void)
{
    AMD_SI_STATE* st = AMD_SI_GetMutableState();
    if (!st || !st->initialized) return FALSE;

    // [비트] 되는 기능의 비트를 하나씩 켠다
    DWORD caps = AMD_SI_CAP_MMIO_OK | AMD_SI_CAP_NEEDS_FW;
    if (st->configMemSizeMb > 0) caps |= AMD_SI_CAP_VRAM_DETECTED;
    if (st->dmaReady)            caps |= AMD_SI_CAP_DMA_RING_READY | AMD_SI_CAP_DMA_CMD_ENCODED;
    if (st->gfxReady)            caps |= AMD_SI_CAP_GFX_PM4_READY;
    // [비트] AMD_SI_CAP_API_READY 표시를 켠다 (다른 비트는 그대로)
    caps |= AMD_SI_CAP_API_READY;

    st->capsFlags = caps;
    st->apiReady = TRUE;

    DebugLog_Write("AMDSI", "S4 API ready caps=0x%X vram=%uMB dmaDw=%u gfxDw=%u fwRequired=1",
                   caps, st->configMemSizeMb, st->dmaCmdDwords, st->gfxBatchDwords);
    return TRUE;
}

/**
 *  드라이버가 할 수 있는 일 읽기 (gfxinfo 명령, 시스템 콜)
 *
 *  입력   : 없음
 *  출력   : outCaps (AMD_SI_CAPS*) - 장치 번호와 기능의 비트
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : memset(), AMD_SI_GetState()
 */
void AMD_SI_API_GetCaps(AMD_SI_CAPS* outCaps)
{
    if (!outCaps) return;
    memset(outCaps, 0, sizeof(*outCaps));
    const AMD_SI_STATE* st = AMD_SI_GetState();
    if (!st || !st->initialized) return;

    outCaps->vendorId       = st->vendorId;
    outCaps->deviceId       = st->deviceId;
    outCaps->revId          = st->revId;
    outCaps->capsFlags      = st->capsFlags;
    outCaps->vramMB         = st->configMemSizeMb;
    outCaps->dmaCmdDwords   = st->dmaCmdDwords;
    outCaps->gfxBatchDwords = st->gfxBatchDwords;
    outCaps->vramPhys       = st->vramPhys;
    outCaps->mmioPhys       = st->mmioPhys;
}

/**
 *  사각형 채우기 (CPU로 8바이트씩)
 *
 *  입력   : cpuBuf (DWORD*) - 32비트 색의 그림
 *           pitchBytes (DWORD) - 한 줄의 바이트 수
 *           x (WORD) - 왼쪽 위치
 *           y (WORD) - 위쪽 위치
 *           w (WORD) - 너비
 *           h (WORD) - 높이
 *           color (DWORD) - 색
 *  반환   : BOOL - 채웠으면 TRUE
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
BOOL AMD_SI_API_FillRect32(DWORD* cpuBuf, DWORD pitchBytes, WORD x, WORD y, WORD w, WORD h, DWORD color)
{
    if (!cpuBuf || w == 0 || h == 0 || pitchBytes == 0) return FALSE;
    // [비트] 바이트 수를 4로 나눈 점의 수
    DWORD stridePx = pitchBytes >> 2;
    // [비트] 두 점의 색을 64비트 하나로 만든다
    QWORD qColor = ((QWORD)color << 32) | (QWORD)color;
    for (WORD row = 0; row < h; row++)
    {
        DWORD* dst = cpuBuf + (QWORD)(y + row) * stridePx + x;
        WORD col = 0;
        // [비트] 8의 배수 주소가 아니면 한 점을 먼저 쓴다
        if ((((uintptr_t)dst) & 7U) != 0U && w > 0)
        {
            dst[0] = color;
            col = 1;
        }
        QWORD* dstQ = (QWORD*)(dst + col);
        // [비트] 남은 점을 2로 나눈 횟수
        WORD qCount = (WORD)((w - col) >> 1);
        for (WORD q = 0; q < qCount; q++) dstQ[q] = qColor;
        // [비트] 채운 점의 수를 더한다
        col = (WORD)(col + (qCount << 1));
        if (col < w) dst[col] = color;
    }
    return TRUE;
}

/**
 *  사각형 복사 (CPU로 한 줄씩)
 *
 *  입력   : dstBuf (DWORD*) - 받을 그림
 *           dstPitchBytes (DWORD) - 받을 그림의 한 줄 바이트 수
 *           dx (WORD) - 받을 왼쪽 위치
 *           dy (WORD) - 받을 위쪽 위치
 *           srcBuf (const DWORD*) - 원본 그림
 *           srcPitchBytes (DWORD) - 원본의 한 줄 바이트 수
 *           sx (WORD) - 원본의 왼쪽 위치
 *           sy (WORD) - 원본의 위쪽 위치
 *           w (WORD) - 너비
 *           h (WORD) - 높이
 *  반환   : BOOL - 복사했으면 TRUE
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : memcpy()
 */
BOOL AMD_SI_API_CopyRect32(DWORD* dstBuf, DWORD dstPitchBytes, WORD dx, WORD dy,
                           const DWORD* srcBuf, DWORD srcPitchBytes, WORD sx, WORD sy, WORD w, WORD h)
{
    if (!dstBuf || !srcBuf || w == 0 || h == 0 || dstPitchBytes == 0 || srcPitchBytes == 0) return FALSE;
    // [비트] 바이트 수를 4로 나눈 점의 수
    DWORD dstStride = dstPitchBytes >> 2;
    // [비트] 바이트 수를 4로 나눈 점의 수
    DWORD srcStride = srcPitchBytes >> 2;
    DWORD rowBytes  = (DWORD)w * 4U;
    for (WORD row = 0; row < h; row++)
        memcpy(dstBuf + (QWORD)(dy + row) * dstStride + dx,
               srcBuf + (QWORD)(sy + row) * srcStride + sx,
               rowBytes);
    return TRUE;
}
