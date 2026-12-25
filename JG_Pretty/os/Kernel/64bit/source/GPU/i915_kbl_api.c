/*
 * Intel UHD Graphics 620 (8086:5917, Gen9.5) — Stage 4
 * Kernel/Win32 Graphics API capability bridge:
 * - Dynamic GGTT staging aperture mapping for arbitrary OS/Win32 2D buffers
 * - Spinlock-protected BCS XY_COLOR_BLT FillRect32 with automatic CPU fallback
 * - 1280x720 real-hardware BCS fill & copy throughput self-test at boot
 */
#include "i915_kbl.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Synchronization.h"
#include "../DebugLog.h"

static MUTEX gs_i915ApiLock;
extern BOOL I915_KBL_BCS_BenchAsyncFill4(QWORD dstGgtt, DWORD pitchBytes, WORD w, WORD h, DWORD color);

static inline void api_clflush_range(const void* addr, DWORD len)
{
    const BYTE* p = (const BYTE*)addr;
    for (DWORD i = 0; i < len; i += 64U)
        __asm__ __volatile__("clflush (%0)" :: "r"(p + i) : "memory");
    __asm__ __volatile__("sfence" ::: "memory");
}

static BOOL bcs_hw_fill_cpu_buf(DWORD* cpuBuf, DWORD pitchBytes,
                                WORD x, WORD y, WORD w, WORD h, DWORD color)
{
    I915_KBL_STATE* st = I915_KBL_GetMutableState();
    if (!st || !st->apiReady || !st->bcsFenceOk || !st->bcsColorBlitOk)
        return FALSE;

    QWORD bufStart = (QWORD)(uintptr_t)cpuBuf + (QWORD)y * pitchBytes + (QWORD)x * 4ULL;
    QWORD bufEnd   = (QWORD)(uintptr_t)cpuBuf + (QWORD)(y + h - 1U) * pitchBytes + (QWORD)(x + w) * 4ULL;
    QWORD mapStart = bufStart & ~0xFFFULL;
    QWORD mapEnd   = (bufEnd + 0xFFFULL) & ~0xFFFULL;
    DWORD pages    = (DWORD)((mapEnd - mapStart) >> 12);
    if (pages == 0 || pages > I915_KBL_BCS_STAGE_MAX_PGS || pitchBytes > 32768U)
        return FALSE;

    /* Adjust base relative to mapped GGTT start page so y=0, x in [0..pitch) */
    QWORD relOff = (QWORD)(uintptr_t)cpuBuf - mapStart;
    if ((QWORD)(uintptr_t)cpuBuf < mapStart)
    {
        /* If x/y region starts past page boundary after cpuBuf, map from y=0 page base */
        QWORD basePage = ((QWORD)(uintptr_t)cpuBuf) & ~0xFFFULL;
        pages = (DWORD)((mapEnd - basePage) >> 12);
        if (pages == 0 || pages > I915_KBL_BCS_STAGE_MAX_PGS)
            return FALSE;
        mapStart = basePage;
        relOff = (QWORD)(uintptr_t)cpuBuf - mapStart;
    }

    Lock(&gs_i915ApiLock);
    for (DWORD p = 0; p < pages; p++)
        I915_KBL_GGTTWrite((DWORD)(I915_KBL_BCS_STAGE_VA >> 12) + p,
                           mapStart + (QWORD)p * 4096ULL, I915_GGTT_PTE_PRESENT);

    /* Write back any CPU dirty cache lines before GPU DMA overwrite */
    api_clflush_range((const void*)(uintptr_t)mapStart, pages * 4096U);

    BOOL ok = I915_KBL_BCS_HwFill32(I915_KBL_BCS_STAGE_VA + relOff, pitchBytes,
                                    x, y, (WORD)(x + w), (WORD)(y + h), color);

    /* Invalidate cache lines so subsequent CPU reads see GPU-blitted pixels */
    if (ok)
        api_clflush_range((const void*)(uintptr_t)mapStart, pages * 4096U);

    Unlock(&gs_i915ApiLock);
    return ok;
}

static BOOL bcs_hw_copy_cpu_buf(DWORD* dstBuf, DWORD dstPitchBytes, WORD dx, WORD dy,
                                const DWORD* srcBuf, DWORD srcPitchBytes, WORD sx, WORD sy,
                                WORD w, WORD h)
{
    I915_KBL_STATE* st = I915_KBL_GetMutableState();
    if (!st || !st->apiReady || !st->bcsFenceOk || !st->bcsCopyBlitOk)
        return FALSE;
    if (dstPitchBytes > 32768U || srcPitchBytes > 32768U)
        return FALSE;

    QWORD dstBase = ((QWORD)(uintptr_t)dstBuf) & ~0xFFFULL;
    QWORD dstEnd  = (((QWORD)(uintptr_t)dstBuf + (QWORD)(dy + h - 1U) * dstPitchBytes + (QWORD)(dx + w) * 4ULL) + 0xFFFULL) & ~0xFFFULL;
    QWORD srcBase = ((QWORD)(uintptr_t)srcBuf) & ~0xFFFULL;
    QWORD srcEnd  = (((QWORD)(uintptr_t)srcBuf + (QWORD)(sy + h - 1U) * srcPitchBytes + (QWORD)(sx + w) * 4ULL) + 0xFFFULL) & ~0xFFFULL;
    DWORD dstPgs  = (DWORD)((dstEnd - dstBase) >> 12);
    DWORD srcPgs  = (DWORD)((srcEnd - srcBase) >> 12);
    if (dstPgs == 0 || srcPgs == 0 || (dstPgs + srcPgs) > I915_KBL_BCS_STAGE_MAX_PGS)
        return FALSE;

    QWORD dstVaBase = I915_KBL_BCS_STAGE_VA;
    QWORD srcVaBase = I915_KBL_BCS_STAGE_VA + ((QWORD)dstPgs << 12);
    QWORD dstOff    = (QWORD)(uintptr_t)dstBuf - dstBase;
    QWORD srcOff    = (QWORD)(uintptr_t)srcBuf - srcBase;

    Lock(&gs_i915ApiLock);
    for (DWORD p = 0; p < dstPgs; p++)
        I915_KBL_GGTTWrite((DWORD)(dstVaBase >> 12) + p, dstBase + (QWORD)p * 4096ULL, I915_GGTT_PTE_PRESENT);
    for (DWORD p = 0; p < srcPgs; p++)
        I915_KBL_GGTTWrite((DWORD)(srcVaBase >> 12) + p, srcBase + (QWORD)p * 4096ULL, I915_GGTT_PTE_PRESENT);

    api_clflush_range((const void*)(uintptr_t)srcBase, srcPgs * 4096U);
    api_clflush_range((const void*)(uintptr_t)dstBase, dstPgs * 4096U);

    BOOL ok = I915_KBL_BCS_HwCopy32(dstVaBase + dstOff, dstPitchBytes, dx, dy,
                                    srcVaBase + srcOff, srcPitchBytes, sx, sy, w, h);
    if (ok)
        api_clflush_range((const void*)(uintptr_t)dstBase, dstPgs * 4096U);

    Unlock(&gs_i915ApiLock);
    return ok;
}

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

    /* Real-hardware 4x 1280x720 (3.52MB) CPU vs GPU BCS Fill + Copy benchmark */
    DWORD benchFillMs = 0, benchCopyMs = 0;
    DWORD cpuFillMs = 0, cpuCopyMs = 0;
    DWORD gpuFill4Ms = 0, gpuAsyncFill4Ms = 0, gpuCopy4Ms = 0;
    BOOL benchFillOk = FALSE, benchCopyOk = FALSE;
    if (I915_KBL_API_CanUseHwBlit())
    {
        const DWORD bw = 1280U, bh = 720U, bp = 1280U * 4U;
        const DWORD bsz = bw * bh * 4U; /* 3,686,400 bytes */
        const DWORD bpgs = (bsz + 4095U) >> 12;
        BYTE* rawA = (BYTE*)AllocateMemory(bsz + 4096U);
        BYTE* rawB = (BYTE*)AllocateMemory(bsz + 4096U);
        if (rawA && rawB && (bpgs * 2U) <= I915_KBL_BCS_STAGE_MAX_PGS)
        {
            DWORD* bufA = (DWORD*)((((QWORD)(uintptr_t)rawA) + 4095ULL) & ~4095ULL);
            DWORD* bufB = (DWORD*)((((QWORD)(uintptr_t)rawB) + 4095ULL) & ~4095ULL);
            MemSet(bufA, 0, (int)bsz);
            MemSet(bufB, 0, (int)bsz);
            api_clflush_range(bufA, bsz);
            api_clflush_range(bufB, bsz);

            QWORD vaA = I915_KBL_BCS_STAGE_VA;
            QWORD vaB = I915_KBL_BCS_STAGE_VA + ((QWORD)bpgs << 12);
            for (DWORD p = 0; p < bpgs; p++)
            {
                I915_KBL_GGTTWrite((DWORD)(vaA >> 12) + p, (QWORD)(uintptr_t)bufA + (QWORD)p * 4096ULL, I915_GGTT_PTE_PRESENT);
                I915_KBL_GGTTWrite((DWORD)(vaB >> 12) + p, (QWORD)(uintptr_t)bufB + (QWORD)p * 4096ULL, I915_GGTT_PTE_PRESENT);
            }

            /* 1) Single-shot correctness check + legacy single-frame ms */
            QWORD t0 = GetTickCount();
            BOOL fOk = I915_KBL_BCS_HwFill32(vaA, bp, 0, 0, (WORD)bw, (WORD)bh, 0x00123456U);
            QWORD t1 = GetTickCount();
            benchFillMs = (DWORD)(t1 - t0);
            if (fOk)
            {
                api_clflush_range(bufA, bsz);
                benchFillOk = ((bufA[0] & 0x00FFFFFFU) == 0x00123456U &&
                               (bufA[bw * bh - 1U] & 0x00FFFFFFU) == 0x00123456U);
            }

            QWORD t2 = GetTickCount();
            BOOL cOk = I915_KBL_BCS_HwCopy32(vaB, bp, 0, 0, vaA, bp, 0, 0, (WORD)bw, (WORD)bh);
            QWORD t3 = GetTickCount();
            benchCopyMs = (DWORD)(t3 - t2);
            if (cOk)
            {
                api_clflush_range(bufB, bsz);
                benchCopyOk = ((bufB[0] & 0x00FFFFFFU) == 0x00123456U &&
                               (bufB[bw * bh - 1U] & 0x00FFFFFFU) == 0x00123456U);
            }

            /* 2) 4x 720p CPU vs GPU BCS comparison (reduces 1ms tick quantization) */
            const DWORD qCnt = bsz >> 3;
            QWORD qVal = 0x0012345600123456ULL;
            QWORD ct0 = GetTickCount();
            for (int it = 0; it < 4; it++)
            {
                QWORD* dstQ = (QWORD*)bufA;
                for (DWORD qi = 0; qi < qCnt; qi++) dstQ[qi] = qVal;
            }
            cpuFillMs = (DWORD)(GetTickCount() - ct0);

            QWORD gt0 = GetTickCount();
            for (int it = 0; it < 4; it++)
                I915_KBL_BCS_HwFill32(vaA, bp, 0, 0, (WORD)bw, (WORD)bh, 0x00123456U);
            gpuFill4Ms = (DWORD)(GetTickCount() - gt0);

            QWORD gat0 = GetTickCount();
            I915_KBL_BCS_BenchAsyncFill4(vaA, bp, (WORD)bw, (WORD)bh, 0x00654321U);
            gpuAsyncFill4Ms = (DWORD)(GetTickCount() - gat0);

            QWORD ct1 = GetTickCount();
            for (int it = 0; it < 4; it++)
                MemCpy(bufB, bufA, bsz);
            cpuCopyMs = (DWORD)(GetTickCount() - ct1);

            QWORD gt1 = GetTickCount();
            for (int it = 0; it < 4; it++)
                I915_KBL_BCS_HwCopy32(vaB, bp, 0, 0, vaA, bp, 0, 0, (WORD)bw, (WORD)bh);
            gpuCopy4Ms = (DWORD)(GetTickCount() - gt1);
        }
        if (rawA) FreeMemory(rawA);
        if (rawB) FreeMemory(rawB);
    }

    int fillGainPct = (cpuFillMs > 0) ? (((int)cpuFillMs - (int)gpuFill4Ms) * 100) / (int)cpuFillMs : 0;
    int copyGainPct = (cpuCopyMs > 0) ? (((int)cpuCopyMs - (int)gpuCopy4Ms) * 100) / (int)cpuCopyMs : 0;

    DebugLog_Write("I915", "S4 API ready caps=0x%X 720pFill=%d(%ums) 720pCopy=%d(%ums) 3DPRIM=%d EU_PS=%d(0x%X)",
                   caps, (int)benchFillOk, benchFillMs, (int)benchCopyOk, benchCopyMs,
                   (int)st->rcs3dPrimOk, (int)st->rcsEuShaderOk, st->rcsRtPixel);
    DebugLog_Write("I915", "S4 BENCH 4x720p Fill cpu=%ums syncGpu=%ums asyncGpu=%ums (%d%%) | Copy cpu=%ums gpu=%ums (%d%%)",
                   cpuFillMs, gpuFill4Ms, gpuAsyncFill4Ms, fillGainPct, cpuCopyMs, gpuCopy4Ms, copyGainPct);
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

    /* Real-hardware S4 BENCH showed 4x720p CPU QWORD fill = 1ms vs sync GPU BCS = 11ms (shared RAM + clflush + fence).
     * Keep I915_KBL_BCS_HwFill32() available for explicit/async GPU work, use fast CPU QWORD path here. */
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
        for (WORD q = 0; q < qCount; q++)
            dstQ[q] = qColor;
        col = (WORD)(col + (qCount << 1));
        if (col < w)
            dst[col] = color;
    }
    return TRUE;
}

BOOL I915_KBL_API_CopyRect32(DWORD* dstBuf, DWORD dstPitchBytes, WORD dx, WORD dy,
                             const DWORD* srcBuf, DWORD srcPitchBytes, WORD sx, WORD sy,
                             WORD w, WORD h)
{
    if (!dstBuf || !srcBuf || w == 0 || h == 0 || dstPitchBytes == 0 || srcPitchBytes == 0)
        return FALSE;

    /* Real-hardware S4 BENCH showed 4x720p CPU MemCpy = 2ms vs sync GPU BCS = 22ms. */
    DWORD dstStride = dstPitchBytes >> 2;
    DWORD srcStride = srcPitchBytes >> 2;
    DWORD rowBytes  = (DWORD)w * 4U;
    for (WORD row = 0; row < h; row++)
    {
        MemCpy(dstBuf + (QWORD)(dy + row) * dstStride + dx,
               srcBuf + (QWORD)(sy + row) * srcStride + sx, (int)rowBytes);
    }
    return TRUE;
}
