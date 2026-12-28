/**
 *  파일 : GPU/amd_si_dma.c
 *
 *  전체 기능 : AMD HD 7850 드라이버 2단계: 복사기(DMA) 명령 만들기 (채우기, 복사, 순서 번호 쓰기)
 *    여기서는 명령을 메모리에 만들기만 한다. 실제로 실행하는 것은 amd_si_test.c다
 *
 *  이 파일을 쓰는 곳 : GPU/amd_si_test.c, Main.c
 */
/*
 * AMD Radeon HD 7850 (1002:6819, Pitcairn PRO / GCN 1.0) — Stage 2
 * Async DMA0 read-only probe, DMA ring/fence buffer allocation,
 * and SI DMA packet encoders (CONST_FILL, COPY, FENCE).
 * Does not start the engine. That is done by amd_si_test.c; this engine needs no microcode.
 */
#include "amd_si.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../DebugLog.h"

#define AMD_SI_DMA_RING_BYTES 4096U

/**
 *  4096의 배수 주소에서 시작하는 메모리 얻기
 *
 *  입력   : size (DWORD) - 바이트 수
 *  출력   : outPhys (QWORD*) - 실제 메모리 주소
 *  반환   : void* - 메모리, 실패하면 NULL
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → AMD_SI_DMA_Init() → amd_alloc_4k()
 *  호출하는 곳 : AMD_SI_DMA_Init()
 *  호출하는 함수 : AllocateMemory(), memset()
 */
static void* amd_alloc_4k(DWORD size, QWORD* outPhys)
{
    BYTE* raw = (BYTE*)AllocateMemory(size + 4096U);
    if (!raw) return NULL;
    // [비트] 4096의 배수로 올린다
    QWORD aligned = (((QWORD)(uintptr_t)raw) + 4095ULL) & ~4095ULL;
    memset((void*)(uintptr_t)aligned, 0, (int)size);
    if (outPhys) *outPhys = aligned;
    return (void*)(uintptr_t)aligned;
}

/**
 *  "같은 값으로 채우기" 명령 만들기
 *
 *  입력   : maxDwords (int) - outBuf의 칸 수
 *           dstAddr (QWORD) - 받을 주소
 *           byteSize (DWORD) - 바이트 수
 *           color (DWORD) - 채울 값
 *  출력   : outBuf (DWORD*) - 만든 명령
 *  반환   : int - 명령의 칸 수, 실패하면 0
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → AMD_SI_DMA_Init() → AMD_SI_DMA_EncodeConstFill()
 *  호출하는 곳 : AMD_SI_DMA_Init(), t_steps()
 */
int AMD_SI_DMA_EncodeConstFill(DWORD* outBuf, int maxDwords, QWORD dstAddr, DWORD byteSize, DWORD color)
{
    if (!outBuf || maxDwords < 5 || byteSize == 0) return 0;
    // [비트] 4바이트 단위의 수 (올림)
    DWORD dwords = (byteSize + 3U) >> 2;
    int n = 0;
    /* SI DMA_PACKET_CONSTANT_FILL (0x0D): DW count = byteSize/4 */
    outBuf[n++] = AMD_SI_DMA_PKT_HEADER(AMD_SI_DMA_CMD_CONST_FILL, dwords);
    // [비트] 주소의 아래 32비트 (4의 배수)
    outBuf[n++] = (DWORD)(dstAddr & 0xFFFFFFFCULL);
    outBuf[n++] = color;
    // [비트] 주소의 비트 39~32를 비트 23~16에 넣는다
    outBuf[n++] = (DWORD)((dstAddr >> 32) & 0xFFULL) << 16;
    outBuf[n++] = AMD_SI_DMA_PKT_HEADER(AMD_SI_DMA_CMD_NOP, 0U);
    return n;
}

/**
 *  "복사" 명령 만들기
 *
 *  입력   : maxDwords (int) - outBuf의 칸 수
 *           dstAddr (QWORD) - 받을 주소
 *           srcAddr (QWORD) - 원본 주소
 *           byteSize (DWORD) - 바이트 수
 *  출력   : outBuf (DWORD*) - 만든 명령
 *  반환   : int - 명령의 칸 수, 실패하면 0
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → AMD_SI_DMA_Init() → AMD_SI_DMA_EncodeCopy()
 *  호출하는 곳 : AMD_SI_DMA_Init(), t_steps()
 */
int AMD_SI_DMA_EncodeCopy(DWORD* outBuf, int maxDwords, QWORD dstAddr, QWORD srcAddr, DWORD byteSize)
{
    if (!outBuf || maxDwords < 6 || byteSize == 0) return 0;
    if (byteSize > 0xFFFFFU) return 0;
    int n = 0;
    /* SI DMA_PACKET_COPY (0x03) linear copy, bit 26: the count is in bytes */
    // [비트] 비트 26 = 바이트 단위로 복사
    outBuf[n++] = AMD_SI_DMA_PKT_HEADER(AMD_SI_DMA_CMD_COPY, byteSize) | (1U << 26);
    // [비트] 받을 주소의 아래 32비트 (4의 배수)
    outBuf[n++] = (DWORD)(dstAddr & 0xFFFFFFFCULL);
    // [비트] 원본 주소의 아래 32비트 (4의 배수)
    outBuf[n++] = (DWORD)(srcAddr & 0xFFFFFFFCULL);
    // [비트] 받을 주소의 비트 39~32
    outBuf[n++] = (DWORD)((dstAddr >> 32) & 0xFFULL);
    // [비트] 원본 주소의 비트 39~32
    outBuf[n++] = (DWORD)((srcAddr >> 32) & 0xFFULL);
    outBuf[n++] = AMD_SI_DMA_PKT_HEADER(AMD_SI_DMA_CMD_NOP, 0U);
    return n;
}

/**
 *  "정한 곳에 순서 번호 쓰기" 명령 만들기 (끝난 것을 알기 위해)
 *
 *  입력   : maxDwords (int) - outBuf의 칸 수
 *           fenceAddr (QWORD) - 번호를 쓸 주소
 *           seqno (DWORD) - 순서 번호
 *  출력   : outBuf (DWORD*) - 만든 명령
 *  반환   : int - 명령의 칸 수, 실패하면 0
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → AMD_SI_DMA_Init() → AMD_SI_DMA_EncodeFence()
 *  호출하는 곳 : AMD_SI_DMA_Init(), t_run()
 */
int AMD_SI_DMA_EncodeFence(DWORD* outBuf, int maxDwords, QWORD fenceAddr, DWORD seqno)
{
    if (!outBuf || maxDwords < 4) return 0;
    int n = 0;
    /* SI DMA_PACKET_FENCE (0x06) */
    outBuf[n++] = AMD_SI_DMA_PKT_HEADER(AMD_SI_DMA_CMD_FENCE, 0U);
    // [비트] 주소의 아래 32비트 (4의 배수)
    outBuf[n++] = (DWORD)(fenceAddr & 0xFFFFFFFCULL);
    // [비트] 주소의 비트 39~32
    outBuf[n++] = (DWORD)((fenceAddr >> 32) & 0xFFULL);
    outBuf[n++] = seqno;
    return n;
}

/**
 *  복사기의 상태를 읽고 명령 버퍼 준비하기 (실행하지 않는다)
 *
 *  입력   : 없음
 *  반환   : BOOL - 준비됐으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → AMD_SI_DMA_Init()
 *  호출하는 곳 : BootDevices()
 *  호출하는 함수 : AMD_SI_GetMutableState(), AMD_SI_Read32(), amd_alloc_4k(), DebugLog_Write(), AMD_SI_DMA_EncodeConstFill(), AMD_SI_DMA_EncodeCopy(), AMD_SI_DMA_EncodeFence()
 */
BOOL AMD_SI_DMA_Init(void)
{
    AMD_SI_STATE* st = AMD_SI_GetMutableState();
    if (!st || !st->initialized) return FALSE;

    st->dmaRbCntl = AMD_SI_Read32(AMD_SI_DMA0_RB_CNTL);
    st->dmaRbBase = AMD_SI_Read32(AMD_SI_DMA0_RB_BASE);

    st->dmaRingCpu  = (DWORD*)amd_alloc_4k(AMD_SI_DMA_RING_BYTES, &st->dmaRingPhys);
    st->dmaFenceCpu = (DWORD*)amd_alloc_4k(4096U, &st->dmaFencePhys);
    if (!st->dmaRingCpu || !st->dmaFenceCpu)
    {
        DebugLog_Write("AMDSI", "S2 DMA alloc failed");
        return FALSE;
    }

    int n = 0;
    n += AMD_SI_DMA_EncodeConstFill(st->dmaRingCpu + n, 256 - n, st->dmaFencePhys + 0x100ULL, 1024U, 0x00AABBCCU);
    n += AMD_SI_DMA_EncodeCopy(st->dmaRingCpu + n, 256 - n, st->dmaFencePhys + 0x800ULL, st->dmaFencePhys + 0x100ULL, 1024U);
    n += AMD_SI_DMA_EncodeFence(st->dmaRingCpu + n, 256 - n, st->dmaFencePhys, 0x68190001U);

    st->dmaCmdDwords = (DWORD)n;
    st->dmaReady = (n > 0);

    DebugLog_Write("AMDSI", "S2 DMA ready=%d rbCntl=0x%X rbBase=0x%X cmdDw=%d ring=0x%Q",
                   (int)st->dmaReady, st->dmaRbCntl, st->dmaRbBase, n, st->dmaRingPhys);
    return st->dmaReady;
}
