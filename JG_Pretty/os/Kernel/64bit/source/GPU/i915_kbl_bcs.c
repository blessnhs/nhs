/*
 * Intel UHD Graphics 620 (8086:5917, Gen9.5) — Stage 2
 * BCS (Blitter Command Streamer) ring allocation, GGTT mapping,
 * cache-coherent MI_FLUSH_DW fence, XY_COLOR_BLT & XY_SRC_COPY_BLT hardware tests.
 */
#include "i915_kbl.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../DebugLog.h"

#define BCS_RING_SIZE       4096U
#define BCS_RING_DWORDS     (BCS_RING_SIZE / 4U)
#define BCS_HWS_SEQNO_IDX   0x30U

static inline void i915_clflush_range(const void* addr, DWORD len)
{
    const BYTE* p = (const BYTE*)addr;
    for (DWORD i = 0; i < len; i += 64U)
        __asm__ __volatile__("clflush (%0)" :: "r"(p + i) : "memory");
    __asm__ __volatile__("sfence" ::: "memory");
}

static void* i915_alloc_4k(DWORD size, QWORD* outPhys)
{
    BYTE* raw = (BYTE*)AllocateMemory(size + 4096U);
    if (!raw) return NULL;
    QWORD aligned = (((QWORD)(uintptr_t)raw) + 4095ULL) & ~4095ULL;
    MemSet((void*)(uintptr_t)aligned, 0, (int)size);
    i915_clflush_range((const void*)(uintptr_t)aligned, size);
    if (outPhys) *outPhys = aligned;
    return (void*)(uintptr_t)aligned;
}

BOOL I915_KBL_BCS_EncodeColorBlt(DWORD* outCmds, int maxDwords,
                                 QWORD dstGgtt, DWORD dstPitch,
                                 WORD x1, WORD y1, WORD x2, WORD y2, DWORD color)
{
    if (!outCmds || maxDwords < 7) return FALSE;
    outCmds[0] = I915_XY_COLOR_BLT_CMD | I915_BLT_WRITE_ALPHA | I915_BLT_WRITE_RGB;
    outCmds[1] = (0xF0U << 16) | (3U << 24) | (dstPitch & 0xFFFFU); /* ROP=PATCOPY, 32bpp */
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
    DWORD idx = (st->bcsRingTail >> 2) % BCS_RING_DWORDS;
    st->bcsRingCpu[idx] = dw;
    st->bcsRingTail = (st->bcsRingTail + 4U) & (BCS_RING_SIZE - 1U);
}

BOOL I915_KBL_BCS_SubmitFlushFence(DWORD seqno, DWORD* outObserved)
{
    I915_KBL_STATE* st = I915_KBL_GetMutableState();
    if (!st || !st->bcsReady || !st->bcsRingCpu || !st->bcsHwsCpu)
        return FALSE;

    if (st->bcsExeclistMode)
    {
        if (outObserved) *outObserved = st->bcsHwsCpu[BCS_HWS_SEQNO_IDX];
        return FALSE;
    }

    QWORD hwsSeqVa = I915_KBL_BCS_HWS_VA + (QWORD)(BCS_HWS_SEQNO_IDX * 4U);
    bcs_ring_emit(st, I915_MI_FLUSH_DW | I915_MI_FLUSH_DW_POST_IMM);
    bcs_ring_emit(st, (DWORD)(hwsSeqVa & 0xFFFFFFFCULL) | I915_MI_FLUSH_DW_USE_GGTT);
    bcs_ring_emit(st, (DWORD)(hwsSeqVa >> 32));
    bcs_ring_emit(st, seqno);
    bcs_ring_emit(st, I915_MI_NOOP);
    bcs_ring_emit(st, I915_MI_NOOP);

    i915_clflush_range(st->bcsRingCpu, BCS_RING_SIZE);
    i915_clflush_range(st->bcsHwsCpu, 4096U);

    I915_KBL_Write32(I915_BCS_BASE + I915_RING_TAIL, st->bcsRingTail);
    (void)I915_KBL_Read32(I915_BCS_BASE + I915_RING_TAIL);

    DWORD obs = 0;
    for (DWORD i = 0; i < 250000U; i++)
    {
        if ((i & 0xFFU) == 0U)
            i915_clflush_range(&st->bcsHwsCpu[BCS_HWS_SEQNO_IDX], 64U);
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
    st->bcsSurfCpu = (DWORD*)i915_alloc_4k(4096U, &st->bcsSurfPhys);
    QWORD dstCopyPhys = 0;
    DWORD* dstCopyCpu = (DWORD*)i915_alloc_4k(4096U, &dstCopyPhys);
    if (!st->bcsRingCpu || !st->bcsHwsCpu || !st->bcsSurfCpu || !dstCopyCpu)
    {
        DebugLog_Write("I915", "S2 BCS alloc failed");
        return FALSE;
    }

    QWORD dstCopyVa = I915_KBL_BCS_SURF_VA + 0x1000ULL;
    I915_KBL_GGTTWrite((DWORD)(I915_KBL_BCS_RING_VA >> 12), st->bcsRingPhys, I915_GGTT_PTE_PRESENT);
    I915_KBL_GGTTWrite((DWORD)(I915_KBL_BCS_HWS_VA  >> 12), st->bcsHwsPhys,  I915_GGTT_PTE_PRESENT);
    I915_KBL_GGTTWrite((DWORD)(I915_KBL_BCS_SURF_VA >> 12), st->bcsSurfPhys, I915_GGTT_PTE_PRESENT);
    I915_KBL_GGTTWrite((DWORD)(dstCopyVa            >> 12), dstCopyPhys,     I915_GGTT_PTE_PRESENT);

    DWORD gfxMode = st->bcsMode;
    st->bcsExeclistMode = ((gfxMode & (1U << 15)) != 0U);
    st->bcsRingTail = 0;
    st->bcsSeqno = 0x5A150001U;

    DWORD sampleColor[8];
    DWORD sampleCopy[10];
    BOOL cOk = I915_KBL_BCS_EncodeColorBlt(sampleColor, 8, I915_KBL_BCS_SURF_VA, 64U * 4U, 0, 0, 16, 16, 0x00AABBCCU);
    BOOL sOk = I915_KBL_BCS_EncodeSrcCopyBlt(sampleCopy, 10, dstCopyVa, 64U * 4U, 0, 0,
                                             I915_KBL_BCS_SURF_VA, 64U * 4U, 0, 0, 16, 16);
    st->bcsReady = (cOk && sOk);

    DWORD obs = 0;
    BOOL fenceOk = FALSE;
    BOOL blitOk = FALSE;
    BOOL copyOk = FALSE;
    DWORD surfPixel0 = 0;
    DWORD copyPixel0 = 0;
    DWORD postHead = 0, postTail = 0, postCtl = 0, postMiMode = 0, postGfxMode = 0, postActhd = 0, postElSt = 0;

    if (!st->bcsExeclistMode && I915_KBL_ForcewakeGet(I915_FORCEWAKE_BLITTER_GEN9, I915_FORCEWAKE_ACK_BLITTER_GEN9, TRUE))
    {
        I915_KBL_Write32(I915_BCS_BASE + I915_KBL_RING_MI_MODE, 0x01000000U);
        (void)I915_KBL_Read32(I915_BCS_BASE + I915_KBL_RING_MI_MODE);
        I915_KBL_Write32(I915_BCS_BASE + I915_KBL_GFX_MODE, 0x80000000U);
        (void)I915_KBL_Read32(I915_BCS_BASE + I915_KBL_GFX_MODE);

        I915_KBL_Write32(I915_BCS_BASE + I915_RING_CTL, 0U);
        I915_KBL_Write32(I915_BCS_BASE + I915_KBL_RING_HWS_PGA, (DWORD)I915_KBL_BCS_HWS_VA);
        I915_KBL_Write32(I915_BCS_BASE + I915_RING_HEAD, 0U);
        I915_KBL_Write32(I915_BCS_BASE + I915_RING_TAIL, 0U);
        I915_KBL_Write32(I915_BCS_BASE + I915_RING_START, (DWORD)I915_KBL_BCS_RING_VA);
        I915_KBL_Write32(I915_BCS_BASE + I915_RING_CTL, ((BCS_RING_SIZE - 4096U) & 0x001FF000U) | 1U);
        (void)I915_KBL_Read32(I915_BCS_BASE + I915_RING_CTL);

        fenceOk = I915_KBL_BCS_SubmitFlushFence(st->bcsSeqno, &obs);

        if (fenceOk)
        {
            /* 1) XY_COLOR_BLT test into surfCpu (16x16, 0x00AABBCC) */
            for (int i = 0; i < 7; i++) bcs_ring_emit(st, sampleColor[i]);
            bcs_ring_emit(st, I915_MI_NOOP);
            DWORD obs2 = 0;
            if (I915_KBL_BCS_SubmitFlushFence(st->bcsSeqno + 1U, &obs2))
            {
                i915_clflush_range(st->bcsSurfCpu, 4096U);
                surfPixel0 = st->bcsSurfCpu[0];
                blitOk = ((surfPixel0 & 0x00FFFFFFU) == 0x00AABBCCU);
                st->bcsColorBlitOk = blitOk;
            }

            /* 2) XY_SRC_COPY_BLT test from surfCpu -> dstCopyCpu (16x16) */
            if (blitOk)
            {
                for (int i = 0; i < 10; i++) bcs_ring_emit(st, sampleCopy[i]);
                DWORD obs3 = 0;
                if (I915_KBL_BCS_SubmitFlushFence(st->bcsSeqno + 2U, &obs3))
                {
                    i915_clflush_range(dstCopyCpu, 4096U);
                    copyPixel0 = dstCopyCpu[0];
                    copyOk = ((copyPixel0 & 0x00FFFFFFU) == 0x00AABBCCU);
                    st->bcsCopyBlitOk = copyOk;
                }
            }
        }

        postHead    = I915_KBL_Read32(I915_BCS_BASE + I915_RING_HEAD);
        postTail    = I915_KBL_Read32(I915_BCS_BASE + I915_RING_TAIL);
        postCtl     = I915_KBL_Read32(I915_BCS_BASE + I915_RING_CTL);
        postMiMode  = I915_KBL_Read32(I915_BCS_BASE + I915_KBL_RING_MI_MODE);
        postGfxMode = I915_KBL_Read32(I915_BCS_BASE + I915_KBL_GFX_MODE);
        postActhd   = I915_KBL_Read32(I915_BCS_BASE + I915_KBL_RING_ACTHD);
        postElSt    = I915_KBL_Read32(I915_BCS_BASE + I915_KBL_EXECLIST_STATUS);

        I915_KBL_ForcewakeGet(I915_FORCEWAKE_BLITTER_GEN9, I915_FORCEWAKE_ACK_BLITTER_GEN9, FALSE);
    }

    DebugLog_Write("I915", "S2 BCS fence=%d obs=0x%X color=%d(0x%X) copy=%d(0x%X)",
                   (int)fenceOk, obs, (int)blitOk, surfPixel0, (int)copyOk, copyPixel0);
    DebugLog_Write("I915", "S2 POST head=0x%X tail=0x%X ctl=0x%X mi=0x%X gfx=0x%X acthd=0x%X elst=0x%X",
                   postHead, postTail, postCtl, postMiMode, postGfxMode, postActhd, postElSt);
    return st->bcsReady;
}

BOOL I915_KBL_BCS_HwFill32(QWORD dstGgtt, DWORD pitchBytes,
                           WORD x1, WORD y1, WORD x2, WORD y2, DWORD color)
{
    I915_KBL_STATE* st = I915_KBL_GetMutableState();
    if (!st || !st->bcsReady || !st->bcsFenceOk || st->bcsExeclistMode) return FALSE;
    DWORD cmds[8];
    if (!I915_KBL_BCS_EncodeColorBlt(cmds, 8, dstGgtt, pitchBytes, x1, y1, x2, y2, color))
        return FALSE;
    if (!I915_KBL_ForcewakeGet(I915_FORCEWAKE_BLITTER_GEN9, I915_FORCEWAKE_ACK_BLITTER_GEN9, TRUE))
        return FALSE;
    for (int i = 0; i < 7; i++) bcs_ring_emit(st, cmds[i]);
    bcs_ring_emit(st, I915_MI_NOOP);
    st->bcsSeqno++;
    DWORD obs = 0;
    BOOL ok = I915_KBL_BCS_SubmitFlushFence(st->bcsSeqno, &obs);
    I915_KBL_ForcewakeGet(I915_FORCEWAKE_BLITTER_GEN9, I915_FORCEWAKE_ACK_BLITTER_GEN9, FALSE);
    return ok;
}

BOOL I915_KBL_BCS_BenchAsyncFill4(QWORD dstGgtt, DWORD pitchBytes, WORD w, WORD h, DWORD color)
{
    I915_KBL_STATE* st = I915_KBL_GetMutableState();
    if (!st || !st->bcsReady || !st->bcsFenceOk || st->bcsExeclistMode) return FALSE;
    DWORD cmds[8];
    if (!I915_KBL_BCS_EncodeColorBlt(cmds, 8, dstGgtt, pitchBytes, 0, 0, w, h, color))
        return FALSE;
    if (!I915_KBL_ForcewakeGet(I915_FORCEWAKE_BLITTER_GEN9, I915_FORCEWAKE_ACK_BLITTER_GEN9, TRUE))
        return FALSE;
    for (int f = 0; f < 4; f++)
    {
        for (int i = 0; i < 7; i++) bcs_ring_emit(st, cmds[i]);
        bcs_ring_emit(st, I915_MI_NOOP);
    }
    st->bcsSeqno++;
    DWORD obs = 0;
    BOOL ok = I915_KBL_BCS_SubmitFlushFence(st->bcsSeqno, &obs);
    I915_KBL_ForcewakeGet(I915_FORCEWAKE_BLITTER_GEN9, I915_FORCEWAKE_ACK_BLITTER_GEN9, FALSE);
    return ok;
}

BOOL I915_KBL_BCS_HwCopy32(QWORD dstGgtt, DWORD dstPitch, WORD dx, WORD dy,
                           QWORD srcGgtt, DWORD srcPitch, WORD sx, WORD sy,
                           WORD w, WORD h)
{
    I915_KBL_STATE* st = I915_KBL_GetMutableState();
    if (!st || !st->bcsReady || !st->bcsFenceOk || st->bcsExeclistMode) return FALSE;
    DWORD cmds[10];
    if (!I915_KBL_BCS_EncodeSrcCopyBlt(cmds, 10, dstGgtt, dstPitch, dx, dy,
                                       srcGgtt, srcPitch, sx, sy, w, h))
        return FALSE;
    if (!I915_KBL_ForcewakeGet(I915_FORCEWAKE_BLITTER_GEN9, I915_FORCEWAKE_ACK_BLITTER_GEN9, TRUE))
        return FALSE;
    for (int i = 0; i < 10; i++) bcs_ring_emit(st, cmds[i]);
    st->bcsSeqno++;
    DWORD obs = 0;
    BOOL ok = I915_KBL_BCS_SubmitFlushFence(st->bcsSeqno, &obs);
    I915_KBL_ForcewakeGet(I915_FORCEWAKE_BLITTER_GEN9, I915_FORCEWAKE_ACK_BLITTER_GEN9, FALSE);
    return ok;
}
