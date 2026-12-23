/*
 * AMD Radeon HD 7850 (1002:6819, Pitcairn PRO / GCN 1.0) — Stage 4
 * Unified capability & 2D/3D API bridge.
 * Uses fast aligned CPU QWORD Fill / MemCpy until Pitcairn microcode
 * (pitcairn_pfp/me/ce/mc/rlc/smc.bin) is loaded for active HW submission.
 */
#include "amd_si.h"
#include "../Utility.h"
#include "../DebugLog.h"

BOOL AMD_SI_API_Init(void)
{
    AMD_SI_STATE* st = AMD_SI_GetMutableState();
    if (!st || !st->initialized) return FALSE;

    DWORD caps = AMD_SI_CAP_MMIO_OK | AMD_SI_CAP_NEEDS_FW;
    if (st->configMemSizeMb > 0) caps |= AMD_SI_CAP_VRAM_DETECTED;
    if (st->dmaReady)            caps |= AMD_SI_CAP_DMA_RING_READY | AMD_SI_CAP_DMA_CMD_ENCODED;
    if (st->gfxReady)            caps |= AMD_SI_CAP_GFX_PM4_READY;
    caps |= AMD_SI_CAP_API_READY;

    st->capsFlags = caps;
    st->apiReady = TRUE;

    DebugLog_Write("AMDSI", "S4 API ready caps=0x%X vram=%uMB dmaDw=%u gfxDw=%u fwRequired=1",
                   caps, st->configMemSizeMb, st->dmaCmdDwords, st->gfxBatchDwords);
    return TRUE;
}

void AMD_SI_API_GetCaps(AMD_SI_CAPS* outCaps)
{
    if (!outCaps) return;
    MemSet(outCaps, 0, sizeof(*outCaps));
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

BOOL AMD_SI_API_FillRect32(DWORD* cpuBuf, DWORD pitchBytes, WORD x, WORD y, WORD w, WORD h, DWORD color)
{
    if (!cpuBuf || w == 0 || h == 0 || pitchBytes == 0) return FALSE;
    DWORD stridePx = pitchBytes >> 2;
    QWORD qColor = ((QWORD)color << 32) | (QWORD)color;
    for (WORD row = 0; row < h; row++)
    {
        DWORD* dst = cpuBuf + (QWORD)(y + row) * stridePx + x;
        WORD col = 0;
        if ((((uintptr_t)dst) & 7U) != 0U && w > 0)
        {
            dst[0] = color;
            col = 1;
        }
        QWORD* dstQ = (QWORD*)(dst + col);
        WORD qCount = (WORD)((w - col) >> 1);
        for (WORD q = 0; q < qCount; q++) dstQ[q] = qColor;
        col = (WORD)(col + (qCount << 1));
        if (col < w) dst[col] = color;
    }
    return TRUE;
}

BOOL AMD_SI_API_CopyRect32(DWORD* dstBuf, DWORD dstPitchBytes, WORD dx, WORD dy,
                           const DWORD* srcBuf, DWORD srcPitchBytes, WORD sx, WORD sy, WORD w, WORD h)
{
    if (!dstBuf || !srcBuf || w == 0 || h == 0 || dstPitchBytes == 0 || srcPitchBytes == 0) return FALSE;
    DWORD dstStride = dstPitchBytes >> 2;
    DWORD srcStride = srcPitchBytes >> 2;
    DWORD rowBytes  = (DWORD)w * 4U;
    for (WORD row = 0; row < h; row++)
        MemCpy(dstBuf + (QWORD)(dy + row) * dstStride + dx,
               srcBuf + (QWORD)(sy + row) * srcStride + sx,
               rowBytes);
    return TRUE;
}
