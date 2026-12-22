/*
 * Intel UHD Graphics 620 (8086:5917, Gen9.5) — Stage 3
 * RCS (Render Command Streamer) 3D pipeline state buffer allocation,
 * GGTT mapping, and minimal Gen9.5 3D batch builder (PIPELINE_SELECT,
 * STATE_BASE_ADDRESS, 3DSTATE_VF, 3DSTATE_PS_BLEND, 3DPRIMITIVE, PIPE_CONTROL).
 */
#include "i915_kbl.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../DebugLog.h"

static void* rcs_alloc_4k(DWORD size, QWORD* outPhys)
{
    BYTE* raw = (BYTE*)AllocateMemory(size + 4096U);
    if (!raw) return NULL;
    QWORD aligned = (((QWORD)(uintptr_t)raw) + 4095ULL) & ~4095ULL;
    MemSet((void*)(uintptr_t)aligned, 0, (int)size);
    if (outPhys) *outPhys = aligned;
    return (void*)(uintptr_t)aligned;
}

int I915_KBL_RCS_BuildInitBatch(DWORD* outBuf, int maxDwords,
                                QWORD vbGgtt, DWORD vertexCount,
                                QWORD fenceGgtt, DWORD fenceSeqno)
{
    if (!outBuf || maxDwords < 48) return 0;
    int n = 0;

    /* 1. Select 3D pipeline (Gen9+) */
    outBuf[n++] = I915_CMD_PIPELINE_SELECT_3D;

    /* 2. STATE_BASE_ADDRESS (19 DWORDs on Gen9) */
    outBuf[n++] = I915_CMD_STATE_BASE_ADDR;
    for (int i = 0; i < 18; i++) outBuf[n++] = 0U;
    /* General/Surface/Dynamic/Indirect/Instruction base pointers stay 0 until shader ISA loader lands */
    outBuf[n - 1] = 0x00000001U; /* Instruction buffer size modify enable (0 pages) */

    /* 3. Disable instancing / reset vertex fetch */
    outBuf[n++] = I915_CMD_3DSTATE_VF;
    outBuf[n++] = 0U;

    /* 4. Default blend state (opaque pass-through) */
    outBuf[n++] = I915_CMD_3DSTATE_PS_BLEND;
    outBuf[n++] = 0U;

    /* 5. Placeholder 3DPRIMITIVE (TRILIST) */
    if (vertexCount >= 3U && vbGgtt != 0ULL)
    {
        outBuf[n++] = I915_CMD_3DPRIMITIVE;
        outBuf[n++] = 0x00000004U; /* 3DPRIM_TRILIST */
        outBuf[n++] = vertexCount;
        outBuf[n++] = 0U;          /* start vertex */
        outBuf[n++] = 1U;          /* instance count */
        outBuf[n++] = 0U;          /* start instance */
        outBuf[n++] = 0U;          /* base vertex */
    }

    /* 6. PIPE_CONTROL with CS stall + GGTT QWORD fence write */
    outBuf[n++] = I915_CMD_PIPE_CONTROL;
    outBuf[n++] = I915_PIPE_CONTROL_CS_STALL | I915_PIPE_CONTROL_QW_WRITE | I915_PIPE_CONTROL_USE_GGTT;
    outBuf[n++] = (DWORD)(fenceGgtt & 0xFFFFFFF8ULL);
    outBuf[n++] = (DWORD)(fenceGgtt >> 32);
    outBuf[n++] = fenceSeqno;
    outBuf[n++] = 0U;

    /* 7. End of batch */
    outBuf[n++] = I915_MI_BATCH_BUFFER_END;
    if (n & 1) outBuf[n++] = I915_MI_NOOP;
    return n;
}

BOOL I915_KBL_RCS_Init(void)
{
    I915_KBL_STATE* st = I915_KBL_GetMutableState();
    if (!st || !st->initialized) return FALSE;

    st->rcsRingCpu  = (DWORD*)rcs_alloc_4k(4096U, &st->rcsRingPhys);
    st->rcsHwsCpu   = (DWORD*)rcs_alloc_4k(4096U, &st->rcsHwsPhys);
    st->rcsBatchCpu = (DWORD*)rcs_alloc_4k(4096U, &st->rcsBatchPhys);
    st->rcsVbCpu    = (DWORD*)rcs_alloc_4k(4096U, &st->rcsVbPhys);
    if (!st->rcsRingCpu || !st->rcsHwsCpu || !st->rcsBatchCpu || !st->rcsVbCpu)
    {
        DebugLog_Write("I915", "S3 RCS alloc failed");
        return FALSE;
    }

    I915_KBL_GGTTWrite((DWORD)(I915_KBL_RCS_RING_VA  >> 12), st->rcsRingPhys,  I915_GGTT_PTE_PRESENT);
    I915_KBL_GGTTWrite((DWORD)(I915_KBL_RCS_HWS_VA   >> 12), st->rcsHwsPhys,   I915_GGTT_PTE_PRESENT);
    I915_KBL_GGTTWrite((DWORD)(I915_KBL_RCS_BATCH_VA >> 12), st->rcsBatchPhys, I915_GGTT_PTE_PRESENT);
    I915_KBL_GGTTWrite((DWORD)(I915_KBL_RCS_VB_VA    >> 12), st->rcsVbPhys,    I915_GGTT_PTE_PRESENT);

    int dw = I915_KBL_RCS_BuildInitBatch(st->rcsBatchCpu, 1024,
                                         I915_KBL_RCS_VB_VA, 3U,
                                         I915_KBL_RCS_HWS_VA + 0x100ULL, 0x3D150001U);
    st->rcsBatchDwords = (DWORD)dw;
    st->rcsReady = (dw > 0);

    DebugLog_Write("I915", "S3 RCS ready=%d batchDw=%d batchVA=0x%Q vbVA=0x%Q",
                   (int)st->rcsReady, dw, I915_KBL_RCS_BATCH_VA, I915_KBL_RCS_VB_VA);
    return st->rcsReady;
}
