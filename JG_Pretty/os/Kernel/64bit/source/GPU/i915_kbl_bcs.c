/*
 * Intel UHD Graphics 620 (8086:5917, Gen9.5) — Stage 2
 * BCS (Blitter Command Streamer) ring allocation, GGTT mapping,
 * MI_FLUSH_DW fence self-test, and XY_COLOR_BLT / XY_SRC_COPY_BLT encoders.
 */
#include "i915_kbl.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../DebugLog.h"

#define BCS_RING_SIZE       4096U
#define BCS_RING_DORDS      (BCS_RING_SIZE / 4U)
#define BCS_HWS_SEQNO_IDX   0x30U /* dword offset inside HWS page */

static void* i915_alloc_4k(DWORD size, QWORD* outPhys)
{
    BYTE* raw = (BYTE*)AllocateMemory(size + 4096U);
    if (!raw) return NULL;
    QWORD aligned = (((QWORD)(uintptr_t)raw) + 4095ULL) & ~4095ULL;
    MemSet((void*)(uintptr_t)aligned, 0, (int)size);
    if (outPhys) *outPhys = aligned;
    return (void*)(uintptr_t)aligned;
}

BOOL I915_KBL_BCS_EncodeColorBlt(DWORD* outCmds, int maxDwords,
                                 QWORD dstGgtt, DWORD dstPitch,
                                 WORD x1, WORD y1, WORD x2, WORD y2, DWORD color)
{
    if (!outCmds || maxDwords < 7) return FALSE;
    outCmds[0] = I915_XY_COLOR_BLT_CMD | I915_BLT_WRITE_ALPHA | I915_BLT_WRITE_RGB;
    outCmds[1] = (0xF0U << 16) | (3U << 24) | (dstPitch & 0xFFFFU); /* ROP=SRCCOPY, 32bpp */
    outCmds[2] = ((DWORD)y1 << 16) | (DWORD)x1;
    outCmds[3] = ((DWORD)y2 << 16) | (DWORD)x2;
    outCmds[4] = (DWORD)(dstGgtt & 0xFFFFFFFFULL);
    outCmds[5] = (DWORD)(dstGgtt >> 32);
    outCmds[6] = color;
    return TRUE;
}

BOOL I915_KBL_BCS_EncodeSrcCopyBlt(DWORD* outCmds, int maxDwords,
                                   QWORD dstGgtt, DWORD dstPitch, WORD dx, WORD dy,
                                   QWORD srcGgtt, DWORD srcPitch, WORD sx, WORD sy,
                                   WORD w, WORD h)
{
    if (!outCmds || maxDwords < 10) return FALSE;
    outCmds[0] = I915_XY_SRC_COPY_BLT_CMD | I915_BLT_WRITE_ALPHA | I915_BLT_WRITE_RGB;
    outCmds[1] = (0xCCU << 16) | (3U << 24) | (dstPitch & 0xFFFFU); /* ROP=SRCCOPY, 32bpp */
    outCmds[2] = ((DWORD)dy << 16) | (DWORD)dx;
    outCmds[3] = ((DWORD)(dy + h) << 16) | (DWORD)(dx + w);
    outCmds[4] = (DWORD)(dstGgtt & 0xFFFFFFFFULL);
    outCmds[5] = (DWORD)(dstGgtt >> 32);
    outCmds[6] = ((DWORD)sy << 16) | (DWORD)sx;
    outCmds[7] = (srcPitch & 0xFFFFU);
    outCmds[8] = (DWORD)(srcGgtt & 0xFFFFFFFFULL);
    outCmds[9] = (DWORD)(srcGgtt >> 32);
    return TRUE;
}

static void bcs_ring_emit(I915_KBL_STATE* st, DWORD dw)
{
    DWORD idx = (st->bcsRingTail >> 2) % BCS_RING_DORDS;
    st->bcsRingCpu[idx] = dw;
    st->bcsRingTail = (st->bcsRingTail + 4U) & (BCS_RING_SIZE - 1U);
}

BOOL I915_KBL_BCS_SubmitFlushFence(DWORD seqno, DWORD* outObserved)
{
    I915_KBL_STATE* st = I915_KBL_GetMutableState();
    if (!st || !st->bcsReady || !st->bcsRingCpu || !st->bcsHwsCpu)
        return FALSE;

    /* On Gen9+, Execlist mode is enabled by hardware (GFX_MODE bit 15 = 1).
     * Never poke legacy RING_TAIL blindly while Execlist mode owns BCS. */
    if (st->bcsExeclistMode)
    {
        if (outObserved) *outObserved = st->bcsHwsCpu[BCS_HWS_SEQNO_IDX];
        return FALSE;
    }

    QWORD hwsSeqVa = I915_KBL_BCS_HWS_VA + (QWORD)(BCS_HWS_SEQNO_IDX * 4U);
    bcs_ring_emit(st, I915_MI_FLUSH_DW | I915_MI_FLUSH_DW_POST_IMM | I915_MI_FLUSH_DW_USE_GGTT);
    bcs_ring_emit(st, (DWORD)(hwsSeqVa & 0xFFFFFFFCULL));
    bcs_ring_emit(st, (DWORD)(hwsSeqVa >> 32));
    bcs_ring_emit(st, seqno);
    bcs_ring_emit(st, I915_MI_NOOP);
    bcs_ring_emit(st, I915_MI_NOOP);

    __asm__ __volatile__("sfence" ::: "memory");
    I915_KBL_Write32(I915_BCS_BASE + I915_RING_TAIL, st->bcsRingTail);
    (void)I915_KBL_Read32(I915_BCS_BASE + I915_RING_TAIL);

    DWORD obs = 0;
    for (DWORD i = 0; i < 200000U; i++)
    {
        obs = st->bcsHwsCpu[BCS_HWS_SEQNO_IDX];
        if (obs == seqno)
        {
            st->bcsLastCompleted = obs;
            st->bcsFenceOk = TRUE;
            if (outObserved) *outObserved = obs;
            return TRUE;
        }
        __asm__ __volatile__("pause" ::: "memory");
    }
    if (outObserved) *outObserved = obs;
    return FALSE;
}

BOOL I915_KBL_BCS_Init(void)
{
    I915_KBL_STATE* st = I915_KBL_GetMutableState();
    if (!st || !st->initialized) return FALSE;

    st->bcsRingCpu = (DWORD*)i915_alloc_4k(BCS_RING_SIZE, &st->bcsRingPhys);
    st->bcsHwsCpu  = (DWORD*)i915_alloc_4k(4096U, &st->bcsHwsPhys);
    if (!st->bcsRingCpu || !st->bcsHwsCpu)
    {
        DebugLog_Write("I915", "S2 BCS alloc failed");
        return FALSE;
    }

    /* Map BCS ring and HWS into high GGTT window (above 256MB) */
    I915_KBL_GGTTWrite((DWORD)(I915_KBL_BCS_RING_VA >> 12), st->bcsRingPhys, I915_GGTT_PTE_PRESENT);
    I915_KBL_GGTTWrite((DWORD)(I915_KBL_BCS_HWS_VA  >> 12), st->bcsHwsPhys,  I915_GGTT_PTE_PRESENT);

    /* Inspect whether Gen9 Execlist mode is active (GFX_MODE bit 15) */
    DWORD gfxMode = st->bcsMode;
    st->bcsExeclistMode = ((gfxMode & (1U << 15)) != 0U);
    st->bcsRingTail = 0;
    st->bcsSeqno = 0x5A150001U;

    /* Encode verification sample BLT packets into memory (safe offline validation) */
    DWORD sampleColor[8];
    DWORD sampleCopy[10];
    BOOL cOk = I915_KBL_BCS_EncodeColorBlt(sampleColor, 8, I915_KBL_BCS_SURF_VA, 1920U * 4U, 0, 0, 64, 64, 0x00112233U);
    BOOL sOk = I915_KBL_BCS_EncodeSrcCopyBlt(sampleCopy, 10, I915_KBL_BCS_SURF_VA, 1920U * 4U, 0, 0,
                                             I915_KBL_BCS_SURF_VA, 1920U * 4U, 0, 0, 64, 64);

    st->bcsReady = (cOk && sOk);

    DWORD obs = 0;
    BOOL fenceOk = FALSE;
    if (!st->bcsExeclistMode && I915_KBL_ForcewakeGet(I915_FORCEWAKE_BLITTER_GEN9, I915_FORCEWAKE_ACK_BLITTER_GEN9, TRUE))
    {
        /* Only configure legacy ring when Execlist bit is explicitly 0 */
        I915_KBL_Write32(I915_BCS_BASE + I915_RING_CTL, 0U);
        I915_KBL_Write32(I915_BCS_BASE + I915_KBL_RING_HWS_PGA, (DWORD)I915_KBL_BCS_HWS_VA);
        I915_KBL_Write32(I915_BCS_BASE + I915_RING_START, (DWORD)I915_KBL_BCS_RING_VA);
        I915_KBL_Write32(I915_BCS_BASE + I915_RING_HEAD, 0U);
        I915_KBL_Write32(I915_BCS_BASE + I915_RING_TAIL, 0U);
        I915_KBL_Write32(I915_BCS_BASE + I915_RING_CTL, ((BCS_RING_SIZE - 4096U) & 0x001FF000U) | 1U);
        fenceOk = I915_KBL_BCS_SubmitFlushFence(st->bcsSeqno, &obs);
        I915_KBL_ForcewakeGet(I915_FORCEWAKE_BLITTER_GEN9, I915_FORCEWAKE_ACK_BLITTER_GEN9, FALSE);
    }

    DebugLog_Write("I915", "S2 BCS ready=%d execlist=%d ringVA=0x%Q hwsVA=0x%Q fence=%d obs=0x%X",
                   (int)st->bcsReady, (int)st->bcsExeclistMode,
                   I915_KBL_BCS_RING_VA, I915_KBL_BCS_HWS_VA, (int)fenceOk, obs);
    return st->bcsReady;
}
