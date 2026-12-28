/**
 *  파일 : GPU/i915_kbl_bcs.c
 *
 *  전체 기능 : 인텔 UHD 620 드라이버 2단계: 복사기(BCS)의 명령 고리를 만들고 채우기와 복사를 시험한다
 *
 *  이 파일을 쓰는 곳 : GPU/i915_kbl_api.c, Main.c
 */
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

/**
 *  CPU 캐시의 내용을 메모리로 내보내기
 *
 *  입력   : addr (const void*) - 시작 주소
 *           len (DWORD) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_BCS_Init() → i915_clflush_range()
 *  호출하는 곳 : i915_alloc_4k(), I915_KBL_BCS_SubmitFlushFence(), I915_KBL_BCS_Init()
 */
static inline void i915_clflush_range(const void* addr, DWORD len)
{
    const BYTE* p = (const BYTE*)addr;
    for (DWORD i = 0; i < len; i += 64U)
        __asm__ __volatile__("clflush (%0)" :: "r"(p + i) : "memory");
    __asm__ __volatile__("sfence" ::: "memory");
}

/**
 *  4096의 배수 주소에서 시작하는 메모리 얻기
 *
 *  입력   : size (DWORD) - 바이트 수
 *  출력   : outPhys (QWORD*) - 실제 메모리 주소
 *  반환   : void* - 메모리, 실패하면 NULL
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_BCS_Init() → i915_alloc_4k()
 *  호출하는 곳 : I915_KBL_BCS_Init()
 *  호출하는 함수 : AllocateMemory(), memset(), i915_clflush_range()
 */
static void* i915_alloc_4k(DWORD size, QWORD* outPhys)
{
    BYTE* raw = (BYTE*)AllocateMemory(size + 4096U);
    if (!raw) return NULL;
    // [비트] 4096의 배수로 올린다
    QWORD aligned = (((QWORD)(uintptr_t)raw) + 4095ULL) & ~4095ULL;
    memset((void*)(uintptr_t)aligned, 0, (int)size);
    i915_clflush_range((const void*)(uintptr_t)aligned, size);
    if (outPhys) *outPhys = aligned;
    return (void*)(uintptr_t)aligned;
}

/**
 *  "사각형 채우기" 명령 만들기 (7칸)
 *
 *  입력   : maxDwords (int) - outCmds의 칸 수
 *           dstGgtt (QWORD) - 받을 그림의 주소 (그래픽 장치가 보는 주소)
 *           dstPitch (DWORD) - 받을 그림의 한 줄 바이트 수
 *           x1 (WORD) - 왼쪽
 *           y1 (WORD) - 위쪽
 *           x2 (WORD) - 오른쪽 (바로 다음 점)
 *           y2 (WORD) - 아래쪽 (바로 다음 줄)
 *           color (DWORD) - 색
 *  출력   : outCmds (DWORD*) - 명령
 *  반환   : BOOL - 만들었으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_BCS_Init() → I915_KBL_BCS_EncodeColorBlt()
 *  호출하는 곳 : I915_KBL_BCS_Init(), I915_KBL_BCS_HwFill32(), I915_KBL_BCS_BenchAsyncFill4()
 */
BOOL I915_KBL_BCS_EncodeColorBlt(DWORD* outCmds, int maxDwords,
                                 QWORD dstGgtt, DWORD dstPitch,
                                 WORD x1, WORD y1, WORD x2, WORD y2, DWORD color)
{
    if (!outCmds || maxDwords < 7) return FALSE;
    // [비트] 명령 번호에 "투명도와 색을 모두 쓴다"는 비트를 더한다
    outCmds[0] = I915_XY_COLOR_BLT_CMD | I915_BLT_WRITE_ALPHA | I915_BLT_WRITE_RGB;
    // [비트] 비트 23~16 = 그리는 방법 (0xF0 = 색으로 채우기), 25~24 = 32비트 색, 15~0 = 한 줄의 크기
    outCmds[1] = (0xF0U << 16) | (3U << 24) | (dstPitch & 0xFFFFU); /* ROP=PATCOPY, 32bpp */
    // [비트] 위 16비트 = 위쪽, 아래 16비트 = 왼쪽
    outCmds[2] = ((DWORD)y1 << 16) | (DWORD)x1;
    // [비트] 위 16비트 = 아래쪽, 아래 16비트 = 오른쪽
    outCmds[3] = ((DWORD)y2 << 16) | (DWORD)x2;
    // [비트] 주소의 아래 32비트
    outCmds[4] = (DWORD)(dstGgtt & 0xFFFFFFFFULL);
    // [비트] 주소의 위 32비트
    outCmds[5] = (DWORD)(dstGgtt >> 32);
    outCmds[6] = color;
    return TRUE;
}

/**
 *  "사각형 복사" 명령 만들기 (10칸)
 *
 *  입력   : maxDwords (int) - outCmds의 칸 수
 *           dstGgtt (QWORD) - 받을 그림의 주소 (그래픽 장치가 보는 주소)
 *           dstPitch (DWORD) - 받을 그림의 한 줄 바이트 수
 *           dx (WORD) - 받을 왼쪽 위치
 *           dy (WORD) - 받을 위쪽 위치
 *           srcGgtt (QWORD) - 원본 그림의 주소 (그래픽 장치가 보는 주소)
 *           srcPitch (DWORD) - 원본의 한 줄 바이트 수
 *           sx (WORD) - 원본의 왼쪽 위치
 *           sy (WORD) - 원본의 위쪽 위치
 *           w (WORD) - 너비
 *           h (WORD) - 높이
 *  출력   : outCmds (DWORD*) - 명령
 *  반환   : BOOL - 만들었으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_BCS_Init() → I915_KBL_BCS_EncodeSrcCopyBlt()
 *  호출하는 곳 : I915_KBL_BCS_Init(), I915_KBL_BCS_HwCopy32()
 */
BOOL I915_KBL_BCS_EncodeSrcCopyBlt(DWORD* outCmds, int maxDwords,
                                   QWORD dstGgtt, DWORD dstPitch, WORD dx, WORD dy,
                                   QWORD srcGgtt, DWORD srcPitch, WORD sx, WORD sy,
                                   WORD w, WORD h)
{
    if (!outCmds || maxDwords < 10) return FALSE;
    // [비트] 명령 번호에 "투명도와 색을 모두 쓴다"는 비트를 더한다
    outCmds[0] = I915_XY_SRC_COPY_BLT_CMD | I915_BLT_WRITE_ALPHA | I915_BLT_WRITE_RGB;
    // [비트] 비트 23~16 = 그리는 방법 (0xCC = 그대로 복사), 25~24 = 32비트 색, 15~0 = 한 줄의 크기
    outCmds[1] = (0xCCU << 16) | (3U << 24) | (dstPitch & 0xFFFFU); /* ROP=SRCCOPY, 32bpp */
    // [비트] 위 16비트 = 위쪽, 아래 16비트 = 왼쪽
    outCmds[2] = ((DWORD)dy << 16) | (DWORD)dx;
    // [비트] 위 16비트 = 아래쪽, 아래 16비트 = 오른쪽
    outCmds[3] = ((DWORD)(dy + h) << 16) | (DWORD)(dx + w);
    // [비트] 주소의 아래 32비트
    outCmds[4] = (DWORD)(dstGgtt & 0xFFFFFFFFULL);
    // [비트] 주소의 위 32비트
    outCmds[5] = (DWORD)(dstGgtt >> 32);
    // [비트] 원본의 위쪽과 왼쪽
    outCmds[6] = ((DWORD)sy << 16) | (DWORD)sx;
    // [비트] 원본의 한 줄 크기
    outCmds[7] = (srcPitch & 0xFFFFU);
    // [비트] 원본 주소의 아래 32비트
    outCmds[8] = (DWORD)(srcGgtt & 0xFFFFFFFFULL);
    // [비트] 원본 주소의 위 32비트
    outCmds[9] = (DWORD)(srcGgtt >> 32);
    return TRUE;
}

/**
 *  명령 고리에 한 칸 쓰기
 *
 *  입력   : st (I915_KBL_STATE*) - 그래픽 장치의 상태
 *           dw (DWORD) - 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_BCS_Init() → bcs_ring_emit()
 *  호출하는 곳 : I915_KBL_BCS_SubmitFlushFence(), I915_KBL_BCS_Init(), I915_KBL_BCS_HwFill32(), I915_KBL_BCS_BenchAsyncFill4(), I915_KBL_BCS_HwCopy32()
 */
static void bcs_ring_emit(I915_KBL_STATE* st, DWORD dw)
{
    // [비트] 바이트 위치를 4로 나눈 칸 번호
    DWORD idx = (st->bcsRingTail >> 2) % BCS_RING_DWORDS;
    st->bcsRingCpu[idx] = dw;
    // [비트] 4096바이트의 고리를 돌아가며 쓴다
    st->bcsRingTail = (st->bcsRingTail + 4U) & (BCS_RING_SIZE - 1U);
}

/**
 *  고리의 명령을 실행하고 끝나기를 기다리기 (끝나면 순서 번호를 쓰게 한다)
 *
 *  입력   : seqno (DWORD) - 순서 번호
 *  출력   : outObserved (DWORD*) - 실제로 쓰인 번호 (NULL이면 넣지 않는다)
 *  반환   : BOOL - 끝났으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_BCS_Init() → I915_KBL_BCS_SubmitFlushFence()
 *  호출하는 곳 : I915_KBL_BCS_Init(), I915_KBL_BCS_HwFill32(), I915_KBL_BCS_BenchAsyncFill4(), I915_KBL_BCS_HwCopy32()
 *  호출하는 함수 : I915_KBL_GetMutableState(), bcs_ring_emit(), i915_clflush_range(), I915_KBL_Write32(), I915_KBL_Read32()
 */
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
    // [비트] "캐시를 비운 뒤 값을 쓰라"는 명령
    bcs_ring_emit(st, I915_MI_FLUSH_DW | I915_MI_FLUSH_DW_POST_IMM);
    // [비트] 쓸 주소. 비트 2 = GGTT 주소를 쓴다
    bcs_ring_emit(st, (DWORD)(hwsSeqVa & 0xFFFFFFFCULL) | I915_MI_FLUSH_DW_USE_GGTT);
    // [비트] 쓸 주소의 위 32비트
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
        // [비트] 256번마다 CPU 캐시를 비우고 다시 읽는다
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

/**
 *  명령 고리를 만들어 켜고, 순서 번호, 채우기, 복사를 차례로 시험하기
 *
 *  입력   : 없음
 *  반환   : BOOL - 시험에 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_BCS_Init()
 *  호출하는 곳 : Main()
 *  호출하는 함수 : I915_KBL_GetMutableState(), i915_alloc_4k(), DebugLog_Write(), I915_KBL_GGTTWrite(), I915_KBL_BCS_EncodeColorBlt(), I915_KBL_BCS_EncodeSrcCopyBlt(), I915_KBL_ForcewakeGet(), I915_KBL_Write32(), I915_KBL_Read32(), I915_KBL_BCS_SubmitFlushFence() 외 2개
 */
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
    // [비트] 주소를 4096으로 나누면 변환표의 칸 번호다
    I915_KBL_GGTTWrite((DWORD)(I915_KBL_BCS_RING_VA >> 12), st->bcsRingPhys, I915_GGTT_PTE_PRESENT);
    I915_KBL_GGTTWrite((DWORD)(I915_KBL_BCS_HWS_VA  >> 12), st->bcsHwsPhys,  I915_GGTT_PTE_PRESENT);
    I915_KBL_GGTTWrite((DWORD)(I915_KBL_BCS_SURF_VA >> 12), st->bcsSurfPhys, I915_GGTT_PTE_PRESENT);
    I915_KBL_GGTTWrite((DWORD)(dstCopyVa            >> 12), dstCopyPhys,     I915_GGTT_PTE_PRESENT);

    DWORD gfxMode = st->bcsMode;
    // [비트] 비트 15 = 새 방식(execlist)을 쓰는 중. 이때는 고리를 쓸 수 없다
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
        // [비트] 비트 20~12 = 고리의 크기, 비트 0 = 켜기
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
                // [비트] 투명도(위 8비트)를 뺀 색만 비교한다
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
                    // [비트] 투명도(위 8비트)를 뺀 색만 비교한다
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

/**
 *  사각형 채우기 실행하기
 *
 *  입력   : dstGgtt (QWORD) - 받을 그림의 주소 (그래픽 장치가 보는 주소)
 *           pitchBytes (DWORD) - 한 줄의 바이트 수
 *           x1 (WORD) - 왼쪽
 *           y1 (WORD) - 위쪽
 *           x2 (WORD) - 오른쪽 (바로 다음 점)
 *           y2 (WORD) - 아래쪽 (바로 다음 줄)
 *           color (DWORD) - 색
 *  반환   : BOOL - 끝났으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_API_Init() → I915_KBL_BCS_HwFill32()
 *  호출하는 곳 : bcs_hw_fill_cpu_buf(), I915_KBL_API_Init()
 *  호출하는 함수 : I915_KBL_GetMutableState(), I915_KBL_BCS_EncodeColorBlt(), I915_KBL_ForcewakeGet(), bcs_ring_emit(), I915_KBL_BCS_SubmitFlushFence()
 */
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

/**
 *  채우기 네 번을 한꺼번에 넣고 끝나기를 기다리기 (속도 재기)
 *
 *  입력   : dstGgtt (QWORD) - 받을 그림의 주소 (그래픽 장치가 보는 주소)
 *           pitchBytes (DWORD) - 한 줄의 바이트 수
 *           w (WORD) - 너비
 *           h (WORD) - 높이
 *           color (DWORD) - 색
 *  반환   : BOOL - 끝났으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_API_Init() → I915_KBL_BCS_BenchAsyncFill4()
 *  호출하는 곳 : I915_KBL_API_Init()
 *  호출하는 함수 : I915_KBL_GetMutableState(), I915_KBL_BCS_EncodeColorBlt(), I915_KBL_ForcewakeGet(), bcs_ring_emit(), I915_KBL_BCS_SubmitFlushFence()
 */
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

/**
 *  사각형 복사 실행하기
 *
 *  입력   : dstGgtt (QWORD) - 받을 그림의 주소 (그래픽 장치가 보는 주소)
 *           dstPitch (DWORD) - 받을 그림의 한 줄 바이트 수
 *           dx (WORD) - 받을 왼쪽 위치
 *           dy (WORD) - 받을 위쪽 위치
 *           srcGgtt (QWORD) - 원본 그림의 주소 (그래픽 장치가 보는 주소)
 *           srcPitch (DWORD) - 원본의 한 줄 바이트 수
 *           sx (WORD) - 원본의 왼쪽 위치
 *           sy (WORD) - 원본의 위쪽 위치
 *           w (WORD) - 너비
 *           h (WORD) - 높이
 *  반환   : BOOL - 끝났으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_API_Init() → I915_KBL_BCS_HwCopy32()
 *  호출하는 곳 : bcs_hw_copy_cpu_buf(), I915_KBL_API_Init()
 *  호출하는 함수 : I915_KBL_GetMutableState(), I915_KBL_BCS_EncodeSrcCopyBlt(), I915_KBL_ForcewakeGet(), bcs_ring_emit(), I915_KBL_BCS_SubmitFlushFence()
 */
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
