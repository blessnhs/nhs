/**
 *  파일 : GPU/i915_kbl_api.c
 *
 *  전체 기능 : 인텔 UHD 620 드라이버 4단계: 커널과 Win32 화면 함수가 쓰는 사각형 채우기와 복사
 *    시작할 때 그래픽 장치의 복사기(BCS)가 되는지, 얼마나 빠른지 시험한다. 평소의 채우기와 복사는 CPU가 한다
 *
 *  이 파일을 쓰는 곳 : WIN32/Win32GUI.c, Main.c
 */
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

/**
 *  CPU 캐시의 내용을 메모리로 내보내기 (그래픽 장치가 최신 값을 보게)
 *
 *  입력   : addr (const void*) - 시작 주소
 *           len (DWORD) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_API_Init() → api_clflush_range()
 *  호출하는 곳 : bcs_hw_fill_cpu_buf(), bcs_hw_copy_cpu_buf(), I915_KBL_API_Init()
 */
static inline void api_clflush_range(const void* addr, DWORD len)
{
    const BYTE* p = (const BYTE*)addr;
    for (DWORD i = 0; i < len; i += 64U)
        __asm__ __volatile__("clflush (%0)" :: "r"(p + i) : "memory");
    __asm__ __volatile__("sfence" ::: "memory");
}

/**
 *  그래픽 장치의 복사기로 사각형 채우기
 *
 *  기능   : 그림의 메모리를 잠시 그래픽 장치의 주소에 연결하고 채운다
 *  입력   : cpuBuf (DWORD*) - 32비트 색의 그림
 *           pitchBytes (DWORD) - 한 줄의 바이트 수
 *           x (WORD) - 왼쪽 위치
 *           y (WORD) - 위쪽 위치
 *           w (WORD) - 너비
 *           h (WORD) - 높이
 *           color (DWORD) - 색
 *  반환   : BOOL - 채웠으면 TRUE. FALSE면 부른 쪽이 CPU로 한다
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : I915_KBL_GetMutableState(), Lock(), I915_KBL_GGTTWrite(), api_clflush_range(), I915_KBL_BCS_HwFill32(), Unlock()
 */
static BOOL bcs_hw_fill_cpu_buf(DWORD* cpuBuf, DWORD pitchBytes,
                                WORD x, WORD y, WORD w, WORD h, DWORD color)
{
    I915_KBL_STATE* st = I915_KBL_GetMutableState();
    if (!st || !st->apiReady || !st->bcsFenceOk || !st->bcsColorBlitOk)
        return FALSE;

    QWORD bufStart = (QWORD)(uintptr_t)cpuBuf + (QWORD)y * pitchBytes + (QWORD)x * 4ULL;
    QWORD bufEnd   = (QWORD)(uintptr_t)cpuBuf + (QWORD)(y + h - 1U) * pitchBytes + (QWORD)(x + w) * 4ULL;
    // [비트] 4096의 배수로 내린다
    QWORD mapStart = bufStart & ~0xFFFULL;
    // [비트] 4096의 배수로 올린다
    QWORD mapEnd   = (bufEnd + 0xFFFULL) & ~0xFFFULL;
    // [비트] 4096으로 나눈 페이지 수
    DWORD pages    = (DWORD)((mapEnd - mapStart) >> 12);
    if (pages == 0 || pages > I915_KBL_BCS_STAGE_MAX_PGS || pitchBytes > 32768U)
        return FALSE;

    /* Adjust base relative to mapped GGTT start page so y=0, x in [0..pitch) */
    QWORD relOff = (QWORD)(uintptr_t)cpuBuf - mapStart;
    if ((QWORD)(uintptr_t)cpuBuf < mapStart)
    {
        /* If x/y region starts past page boundary after cpuBuf, map from y=0 page base */
        // [비트] 4096의 배수로 내린다
        QWORD basePage = ((QWORD)(uintptr_t)cpuBuf) & ~0xFFFULL;
        // [비트] 4096으로 나눈 페이지 수
        pages = (DWORD)((mapEnd - basePage) >> 12);
        if (pages == 0 || pages > I915_KBL_BCS_STAGE_MAX_PGS)
            return FALSE;
        mapStart = basePage;
        relOff = (QWORD)(uintptr_t)cpuBuf - mapStart;
    }

    Lock(&gs_i915ApiLock);
    for (DWORD p = 0; p < pages; p++)
        // [비트] 주소를 4096으로 나누면 변환표의 칸 번호다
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

/**
 *  그래픽 장치의 복사기로 사각형 복사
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
 *  호출하는 함수 : I915_KBL_GetMutableState(), Lock(), I915_KBL_GGTTWrite(), api_clflush_range(), I915_KBL_BCS_HwCopy32(), Unlock()
 */
static BOOL bcs_hw_copy_cpu_buf(DWORD* dstBuf, DWORD dstPitchBytes, WORD dx, WORD dy,
                                const DWORD* srcBuf, DWORD srcPitchBytes, WORD sx, WORD sy,
                                WORD w, WORD h)
{
    I915_KBL_STATE* st = I915_KBL_GetMutableState();
    if (!st || !st->apiReady || !st->bcsFenceOk || !st->bcsCopyBlitOk)
        return FALSE;
    if (dstPitchBytes > 32768U || srcPitchBytes > 32768U)
        return FALSE;

    // [비트] 4096의 배수로 내린다
    QWORD dstBase = ((QWORD)(uintptr_t)dstBuf) & ~0xFFFULL;
    // [비트] 4096의 배수로 올린다
    QWORD dstEnd  = (((QWORD)(uintptr_t)dstBuf + (QWORD)(dy + h - 1U) * dstPitchBytes + (QWORD)(dx + w) * 4ULL) + 0xFFFULL) & ~0xFFFULL;
    // [비트] 4096의 배수로 내린다
    QWORD srcBase = ((QWORD)(uintptr_t)srcBuf) & ~0xFFFULL;
    // [비트] 4096의 배수로 올린다
    QWORD srcEnd  = (((QWORD)(uintptr_t)srcBuf + (QWORD)(sy + h - 1U) * srcPitchBytes + (QWORD)(sx + w) * 4ULL) + 0xFFFULL) & ~0xFFFULL;
    // [비트] 페이지 수
    DWORD dstPgs  = (DWORD)((dstEnd - dstBase) >> 12);
    // [비트] 페이지 수
    DWORD srcPgs  = (DWORD)((srcEnd - srcBase) >> 12);
    if (dstPgs == 0 || srcPgs == 0 || (dstPgs + srcPgs) > I915_KBL_BCS_STAGE_MAX_PGS)
        return FALSE;

    QWORD dstVaBase = I915_KBL_BCS_STAGE_VA;
    // [비트] 받을 그림 바로 뒤의 주소에 원본을 연결한다
    QWORD srcVaBase = I915_KBL_BCS_STAGE_VA + ((QWORD)dstPgs << 12);
    QWORD dstOff    = (QWORD)(uintptr_t)dstBuf - dstBase;
    QWORD srcOff    = (QWORD)(uintptr_t)srcBuf - srcBase;

    Lock(&gs_i915ApiLock);
    for (DWORD p = 0; p < dstPgs; p++)
        // [비트] 주소를 4096으로 나누면 변환표의 칸 번호다
        I915_KBL_GGTTWrite((DWORD)(dstVaBase >> 12) + p, dstBase + (QWORD)p * 4096ULL, I915_GGTT_PTE_PRESENT);
    for (DWORD p = 0; p < srcPgs; p++)
        // [비트] 주소를 4096으로 나누면 변환표의 칸 번호다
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

/**
 *  할 수 있는 일을 비트로 모으고, 복사기의 속도를 재어 로그에 남기기
 *
 *  입력   : 없음
 *  반환   : BOOL - 쓸 수 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_API_Init()
 *  호출하는 곳 : Main()
 *  호출하는 함수 : I915_KBL_GetMutableState(), InitializeMutex(), I915_KBL_API_CanUseHwBlit(), AllocateMemory(), memset(), api_clflush_range(), I915_KBL_GGTTWrite(), GetTickCount(), I915_KBL_BCS_HwFill32(), I915_KBL_BCS_HwCopy32() 외 4개
 */
BOOL I915_KBL_API_Init(void)
{
    I915_KBL_STATE* st = I915_KBL_GetMutableState();
    if (!st || !st->initialized) return FALSE;

    InitializeMutex(&gs_i915ApiLock);

    DWORD caps = I915_CAP_MMIO_OK;
    // [비트] 시험에 성공한 기능의 비트를 하나씩 켠다
    if (st->ggttProbeOk)   caps |= I915_CAP_GGTT_OK;
    if (st->bcsReady)      caps |= I915_CAP_BCS_2D_READY;
    if (st->bcsFenceOk)    caps |= I915_CAP_BCS_HW_VERIFIED;
    if (st->bcsCopyBlitOk) caps |= I915_CAP_BCS_COPY_VERIFIED;
    // [비트] I915_CAP_RCS_3D_BATCH_READY 표시를 켠다 (다른 비트는 그대로)
    if (st->rcsReady)      caps |= I915_CAP_RCS_3D_BATCH_READY;
    // [비트] I915_CAP_RCS_HW_VERIFIED 표시를 켠다 (다른 비트는 그대로)
    if (st->rcsFenceOk)    caps |= I915_CAP_RCS_HW_VERIFIED;
    // [비트] I915_CAP_API_READY 표시를 켠다 (다른 비트는 그대로)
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
        // [비트] 페이지 수
        const DWORD bpgs = (bsz + 4095U) >> 12;
        BYTE* rawA = (BYTE*)AllocateMemory(bsz + 4096U);
        BYTE* rawB = (BYTE*)AllocateMemory(bsz + 4096U);
        if (rawA && rawB && (bpgs * 2U) <= I915_KBL_BCS_STAGE_MAX_PGS)
        {
            // [비트] 4096의 배수로 올린다
            DWORD* bufA = (DWORD*)((((QWORD)(uintptr_t)rawA) + 4095ULL) & ~4095ULL);
            DWORD* bufB = (DWORD*)((((QWORD)(uintptr_t)rawB) + 4095ULL) & ~4095ULL);
            memset(bufA, 0, (int)bsz);
            memset(bufB, 0, (int)bsz);
            api_clflush_range(bufA, bsz);
            api_clflush_range(bufB, bsz);

            QWORD vaA = I915_KBL_BCS_STAGE_VA;
            // [비트] 첫째 그림 바로 뒤의 주소
            QWORD vaB = I915_KBL_BCS_STAGE_VA + ((QWORD)bpgs << 12);
            for (DWORD p = 0; p < bpgs; p++)
            {
                // [비트] 주소를 4096으로 나누면 변환표의 칸 번호다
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
                // [비트] 투명도(위 8비트)를 뺀 색만 비교한다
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
                // [비트] 투명도(위 8비트)를 뺀 색만 비교한다
                benchCopyOk = ((bufB[0] & 0x00FFFFFFU) == 0x00123456U &&
                               (bufB[bw * bh - 1U] & 0x00FFFFFFU) == 0x00123456U);
            }

            /* 2) 4x 720p CPU vs GPU BCS comparison (reduces 1ms tick quantization) */
            // [비트] 8바이트씩 채울 횟수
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
                memcpy(bufB, bufA, bsz);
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

/**
 *  드라이버가 할 수 있는 일 읽기 (gfxinfo 명령, 시스템 콜)
 *
 *  입력   : 없음
 *  출력   : outCaps (I915_KBL_CAPS*) - 장치 번호와 기능의 비트
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : memset(), I915_KBL_GetState()
 */
void I915_KBL_API_GetCaps(I915_KBL_CAPS* outCaps)
{
    if (!outCaps) return;
    memset(outCaps, 0, sizeof(*outCaps));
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

/**
 *  그래픽 장치의 복사기를 쓸 수 있는가
 *
 *  입력   : 없음
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_API_Init() → I915_KBL_API_CanUseHwBlit()
 *  호출하는 곳 : I915_KBL_API_Init()
 *  호출하는 함수 : I915_KBL_GetState()
 */
BOOL I915_KBL_API_CanUseHwBlit(void)
{
    const I915_KBL_STATE* st = I915_KBL_GetState();
    return (st && st->apiReady && st->bcsFenceOk && st->bcsColorBlitOk);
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
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_FillRect() → dc_fill_rect() → I915_KBL_API_FillRect32()
 *  호출하는 곳 : dc_fill_rect()
 */
BOOL I915_KBL_API_FillRect32(DWORD* cpuBuf, DWORD pitchBytes,
                             WORD x, WORD y, WORD w, WORD h, DWORD color)
{
    if (!cpuBuf || w == 0 || h == 0 || pitchBytes == 0)
        return FALSE;

    /* Real-hardware S4 BENCH showed 4x720p CPU QWORD fill = 1ms vs sync GPU BCS = 11ms (shared RAM + clflush + fence).
     * Keep I915_KBL_BCS_HwFill32() available for explicit/async GPU work, use fast CPU QWORD path here. */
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
        for (WORD q = 0; q < qCount; q++)
            dstQ[q] = qColor;
        // [비트] 채운 점의 수를 더한다
        col = (WORD)(col + (qCount << 1));
        if (col < w)
            dst[col] = color;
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
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_BitBlt() → I915_KBL_API_CopyRect32()
 *  호출하는 곳 : w32_BitBlt()
 *  호출하는 함수 : memcpy()
 */
BOOL I915_KBL_API_CopyRect32(DWORD* dstBuf, DWORD dstPitchBytes, WORD dx, WORD dy,
                             const DWORD* srcBuf, DWORD srcPitchBytes, WORD sx, WORD sy,
                             WORD w, WORD h)
{
    if (!dstBuf || !srcBuf || w == 0 || h == 0 || dstPitchBytes == 0 || srcPitchBytes == 0)
        return FALSE;

    /* Real-hardware S4 BENCH showed 4x720p CPU memcpy = 2ms vs sync GPU BCS = 22ms. */
    // [비트] 바이트 수를 4로 나눈 점의 수
    DWORD dstStride = dstPitchBytes >> 2;
    // [비트] 바이트 수를 4로 나눈 점의 수
    DWORD srcStride = srcPitchBytes >> 2;
    DWORD rowBytes  = (DWORD)w * 4U;
    for (WORD row = 0; row < h; row++)
    {
        memcpy(dstBuf + (QWORD)(dy + row) * dstStride + dx,
               srcBuf + (QWORD)(sy + row) * srcStride + sx, (int)rowBytes);
    }
    return TRUE;
}
