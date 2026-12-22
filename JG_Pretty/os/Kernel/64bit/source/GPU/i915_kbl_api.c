/*
 * Intel UHD Graphics 620 (8086:5917, Gen9.5) — Stage 4
 * Kernel/Win32 Graphics API capability bridge & locked 2D FillRect32 helper.
 */
#include "i915_kbl.h"
#include "../Utility.h"
#include "../Synchronization.h"
#include "../DebugLog.h"

static MUTEX gs_i915ApiLock;

BOOL I915_KBL_API_Init(void)
{
    I915_KBL_STATE* st = I915_KBL_GetMutableState();
    if (!st || !st->initialized) return FALSE;

    InitializeMutex(&gs_i915ApiLock);

    DWORD caps = I915_CAP_MMIO_OK;
    if (st->ggttProbeOk)   caps |= I915_CAP_GGTT_OK;
    if (st->bcsReady)      caps |= I915_CAP_BCS_2D_READY;
    if (st->bcsFenceOk)    caps |= I915_CAP_BCS_HW_VERIFIED;
    if (st->bcsCopyBlitOk) caps |= I915_CAP_BCS_COPY_VERIFIED;
    if (st->rcsReady)      caps |= I915_CAP_RCS_3D_BATCH_READY;
    if (st->rcsFenceOk)    caps |= I915_CAP_RCS_HW_VERIFIED;
    caps |= I915_CAP_API_READY;

    st->capsFlags = caps;
    st->apiReady = TRUE;

    DebugLog_Write("I915", "S4 API ready caps=0x%X (MMIO=%d GGTT=%d BCS=%d HW=%d COPY=%d RCS=%d RCSHW=%d)",
                   caps,
                   (caps & I915_CAP_MMIO_OK) ? 1 : 0,
                   (caps & I915_CAP_GGTT_OK) ? 1 : 0,
                   (caps & I915_CAP_BCS_2D_READY) ? 1 : 0,
                   (caps & I915_CAP_BCS_HW_VERIFIED) ? 1 : 0,
                   (caps & I915_CAP_BCS_COPY_VERIFIED) ? 1 : 0,
                   (caps & I915_CAP_RCS_3D_BATCH_READY) ? 1 : 0,
                   (caps & I915_CAP_RCS_HW_VERIFIED) ? 1 : 0);
    return TRUE;
}

void I915_KBL_API_GetCaps(I915_KBL_CAPS* outCaps)
{
    if (!outCaps) return;
    MemSet(outCaps, 0, sizeof(*outCaps));
    const I915_KBL_STATE* st = I915_KBL_GetState();
    if (!st || !st->initialized) return;

    outCaps->vendorId       = st->vendorId;
    outCaps->deviceId       = st->deviceId;
    outCaps->revId          = st->revId;
    outCaps->capsFlags      = st->capsFlags;
    outCaps->bcsLastSeqno   = st->bcsLastCompleted;
    outCaps->rcsBatchDwords = st->rcsBatchDwords;
    outCaps->bar0Phys       = st->bar0Phys;
    outCaps->bar2Phys       = st->bar2Phys;
}

BOOL I915_KBL_API_CanUseHwBlit(void)
{
    const I915_KBL_STATE* st = I915_KBL_GetState();
    return (st && st->apiReady && st->bcsFenceOk && st->bcsColorBlitOk);
}

BOOL I915_KBL_API_FillRect32(DWORD* cpuBuf, DWORD pitchBytes,
                             WORD x, WORD y, WORD w, WORD h, DWORD color)
{
    if (!cpuBuf || w == 0 || h == 0 || pitchBytes == 0)
        return FALSE;
    DWORD stridePx = pitchBytes >> 2;
    for (WORD row = 0; row < h; row++)
    {
        DWORD* dst = cpuBuf + (QWORD)(y + row) * stridePx + x;
        for (WORD col = 0; col < w; col++)
            dst[col] = color;
    }
    return TRUE;
}
