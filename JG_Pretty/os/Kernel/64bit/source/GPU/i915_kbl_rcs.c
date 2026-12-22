/*
 * Intel UHD Graphics 620 (8086:5917, Gen9.5) — Stage 3
 * RCS (Render Command Streamer) ring startup, GGTT mapping,
 * PIPE_CONTROL GGTT fence hardware self-test, and Gen9.5 3D batch builder.
 */
#include "i915_kbl.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../DebugLog.h"

#define RCS_RING_SIZE       4096U
#define RCS_RING_DWORDS     (RCS_RING_SIZE / 4U)
#define RCS_HWS_SEQNO_OFF   0x100U
#define RCS_HWS_SEQNO_IDX   (RCS_HWS_SEQNO_OFF / 4U)

static inline void rcs_clflush_range(const void* addr, DWORD len)
{
    const BYTE* p = (const BYTE*)addr;
    for (DWORD i = 0; i < len; i += 64U)
        __asm__ __volatile__("clflush (%0)" :: "r"(p + i) : "memory");
    __asm__ __volatile__("sfence" ::: "memory");
}

static void* rcs_alloc_4k(DWORD size, QWORD* outPhys)
{
    BYTE* raw = (BYTE*)AllocateMemory(size + 4096U);
    if (!raw) return NULL;
    QWORD aligned = (((QWORD)(uintptr_t)raw) + 4095ULL) & ~4095ULL;
    MemSet((void*)(uintptr_t)aligned, 0, (int)size);
    rcs_clflush_range((const void*)(uintptr_t)aligned, size);
    if (outPhys) *outPhys = aligned;
    return (void*)(uintptr_t)aligned;
}

static void rcs_ring_emit(I915_KBL_STATE* st, DWORD dw)
{
    DWORD idx = (st->rcsRingTail >> 2) % RCS_RING_DWORDS;
    st->rcsRingCpu[idx] = dw;
    st->rcsRingTail = (st->rcsRingTail + 4U) & (RCS_RING_SIZE - 1U);
}

int I915_KBL_RCS_BuildInitBatch(DWORD* outBuf, int maxDwords,
                                QWORD vbGgtt, DWORD vertexCount,
                                QWORD fenceGgtt, DWORD fenceSeqno)
{
    if (!outBuf || maxDwords < 48) return 0;
    int n = 0;

    outBuf[n++] = I915_CMD_PIPELINE_SELECT_3D;

    outBuf[n++] = I915_CMD_STATE_BASE_ADDR;
    for (int i = 0; i < 18; i++) outBuf[n++] = 0U;
    outBuf[n - 1] = 0x00000001U;

    outBuf[n++] = I915_CMD_3DSTATE_VF;
    outBuf[n++] = 0U;

    outBuf[n++] = I915_CMD_3DSTATE_PS_BLEND;
    outBuf[n++] = 0U;

    if (vertexCount >= 3U && vbGgtt != 0ULL)
    {
        outBuf[n++] = I915_CMD_3DPRIMITIVE;
        outBuf[n++] = 0x00000004U;
        outBuf[n++] = vertexCount;
        outBuf[n++] = 0U;
        outBuf[n++] = 1U;
        outBuf[n++] = 0U;
        outBuf[n++] = 0U;
    }

    outBuf[n++] = I915_CMD_PIPE_CONTROL;
    outBuf[n++] = I915_PIPE_CONTROL_CS_STALL | I915_PIPE_CONTROL_QW_WRITE | I915_PIPE_CONTROL_USE_GGTT;
    outBuf[n++] = (DWORD)(fenceGgtt & 0xFFFFFFF8ULL);
    outBuf[n++] = (DWORD)(fenceGgtt >> 32);
    outBuf[n++] = fenceSeqno;
    outBuf[n++] = 0U;

    outBuf[n++] = I915_MI_BATCH_BUFFER_END;
    if (n & 1) outBuf[n++] = I915_MI_NOOP;
    return n;
}

BOOL I915_KBL_RCS_Init(void)
{
    I915_KBL_STATE* st = I915_KBL_GetMutableState();
    if (!st || !st->initialized) return FALSE;

    st->rcsRingCpu  = (DWORD*)rcs_alloc_4k(RCS_RING_SIZE, &st->rcsRingPhys);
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
                                         I915_KBL_RCS_HWS_VA + RCS_HWS_SEQNO_OFF, 0x3D150001U);
    st->rcsBatchDwords = (DWORD)dw;
    st->rcsReady = (dw > 0);
    st->rcsRingTail = 0;

    DWORD seqno = 0x3D150001U;
    DWORD obs = 0;
    BOOL fenceOk = FALSE;
    DWORD postHead = 0, postTail = 0, postCtl = 0, postMiMode = 0, postGfxMode = 0, postActhd = 0;

    if (st->rcsReady && ((st->rcsMode & (1U << 15)) == 0U) &&
        I915_KBL_ForcewakeGet(I915_FORCEWAKE_RENDER_GEN9, I915_FORCEWAKE_ACK_RENDER_GEN9, TRUE))
    {
        I915_KBL_Write32(I915_RCS_BASE + I915_KBL_RING_MI_MODE, 0x01000000U);
        (void)I915_KBL_Read32(I915_RCS_BASE + I915_KBL_RING_MI_MODE);
        I915_KBL_Write32(I915_RCS_BASE + I915_KBL_GFX_MODE, 0x80000000U);
        (void)I915_KBL_Read32(I915_RCS_BASE + I915_KBL_GFX_MODE);

        I915_KBL_Write32(I915_RCS_BASE + I915_RING_CTL, 0U);
        I915_KBL_Write32(I915_RCS_BASE + I915_KBL_RING_HWS_PGA, (DWORD)I915_KBL_RCS_HWS_VA);
        I915_KBL_Write32(I915_RCS_BASE + I915_RING_HEAD, 0U);
        I915_KBL_Write32(I915_RCS_BASE + I915_RING_TAIL, 0U);
        I915_KBL_Write32(I915_RCS_BASE + I915_RING_START, (DWORD)I915_KBL_RCS_RING_VA);
        I915_KBL_Write32(I915_RCS_BASE + I915_RING_CTL, ((RCS_RING_SIZE - 4096U) & 0x001FF000U) | 1U);
        (void)I915_KBL_Read32(I915_RCS_BASE + I915_RING_CTL);

        /* Safe hardware fence test on RCS: PIPELINE_SELECT(3D) + PIPE_CONTROL(GGTT QW write) */
        QWORD fenceVa = I915_KBL_RCS_HWS_VA + RCS_HWS_SEQNO_OFF;
        rcs_ring_emit(st, I915_CMD_PIPELINE_SELECT_3D);
        rcs_ring_emit(st, I915_MI_NOOP);
        rcs_ring_emit(st, I915_CMD_PIPE_CONTROL);
        rcs_ring_emit(st, I915_PIPE_CONTROL_CS_STALL | I915_PIPE_CONTROL_QW_WRITE | I915_PIPE_CONTROL_USE_GGTT);
        rcs_ring_emit(st, (DWORD)(fenceVa & 0xFFFFFFF8ULL));
        rcs_ring_emit(st, (DWORD)(fenceVa >> 32));
        rcs_ring_emit(st, seqno);
        rcs_ring_emit(st, 0U);

        rcs_clflush_range(st->rcsRingCpu, RCS_RING_SIZE);
        rcs_clflush_range(st->rcsHwsCpu, 4096U);

        I915_KBL_Write32(I915_RCS_BASE + I915_RING_TAIL, st->rcsRingTail);
        (void)I915_KBL_Read32(I915_RCS_BASE + I915_RING_TAIL);

        for (DWORD i = 0; i < 250000U; i++)
        {
            if ((i & 0xFFU) == 0U)
                rcs_clflush_range(&st->rcsHwsCpu[RCS_HWS_SEQNO_IDX], 64U);
            obs = st->rcsHwsCpu[RCS_HWS_SEQNO_IDX];
            if (obs == seqno)
            {
                st->rcsLastCompleted = obs;
                st->rcsFenceOk = TRUE;
                fenceOk = TRUE;
                break;
            }
            __asm__ __volatile__("pause" ::: "memory");
        }

        postHead    = I915_KBL_Read32(I915_RCS_BASE + I915_RING_HEAD);
        postTail    = I915_KBL_Read32(I915_RCS_BASE + I915_RING_TAIL);
        postCtl     = I915_KBL_Read32(I915_RCS_BASE + I915_RING_CTL);
        postMiMode  = I915_KBL_Read32(I915_RCS_BASE + I915_KBL_RING_MI_MODE);
        postGfxMode = I915_KBL_Read32(I915_RCS_BASE + I915_KBL_GFX_MODE);
        postActhd   = I915_KBL_Read32(I915_RCS_BASE + I915_KBL_RING_ACTHD);

        I915_KBL_ForcewakeGet(I915_FORCEWAKE_RENDER_GEN9, I915_FORCEWAKE_ACK_RENDER_GEN9, FALSE);
    }

    DebugLog_Write("I915", "S3 RCS ready=%d fence=%d obs=0x%X batchDw=%d batchVA=0x%Q",
                   (int)st->rcsReady, (int)fenceOk, obs, dw, I915_KBL_RCS_BATCH_VA);
    DebugLog_Write("I915", "S3 POST head=0x%X tail=0x%X ctl=0x%X mi=0x%X gfx=0x%X acthd=0x%X",
                   postHead, postTail, postCtl, postMiMode, postGfxMode, postActhd);
    return st->rcsReady;
}
