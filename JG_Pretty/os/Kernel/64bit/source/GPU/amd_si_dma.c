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

static void* amd_alloc_4k(DWORD size, QWORD* outPhys)
{
    BYTE* raw = (BYTE*)AllocateMemory(size + 4096U);
    if (!raw) return NULL;
    QWORD aligned = (((QWORD)(uintptr_t)raw) + 4095ULL) & ~4095ULL;
    memset((void*)(uintptr_t)aligned, 0, (int)size);
    if (outPhys) *outPhys = aligned;
    return (void*)(uintptr_t)aligned;
}

int AMD_SI_DMA_EncodeConstFill(DWORD* outBuf, int maxDwords, QWORD dstAddr, DWORD byteSize, DWORD color)
{
    if (!outBuf || maxDwords < 5 || byteSize == 0) return 0;
    DWORD dwords = (byteSize + 3U) >> 2;
    int n = 0;
    /* SI DMA_PACKET_CONSTANT_FILL (0x0D): DW count = byteSize/4 */
    outBuf[n++] = AMD_SI_DMA_PKT_HEADER(AMD_SI_DMA_CMD_CONST_FILL, dwords);
    outBuf[n++] = (DWORD)(dstAddr & 0xFFFFFFFCULL);
    outBuf[n++] = color;
    outBuf[n++] = (DWORD)((dstAddr >> 32) & 0xFFULL) << 16;
    outBuf[n++] = AMD_SI_DMA_PKT_HEADER(AMD_SI_DMA_CMD_NOP, 0U);
    return n;
}

int AMD_SI_DMA_EncodeCopy(DWORD* outBuf, int maxDwords, QWORD dstAddr, QWORD srcAddr, DWORD byteSize)
{
    if (!outBuf || maxDwords < 6 || byteSize == 0) return 0;
    if (byteSize > 0xFFFFFU) return 0;
    int n = 0;
    /* SI DMA_PACKET_COPY (0x03) linear copy, bit 26: the count is in bytes */
    outBuf[n++] = AMD_SI_DMA_PKT_HEADER(AMD_SI_DMA_CMD_COPY, byteSize) | (1U << 26);
    outBuf[n++] = (DWORD)(dstAddr & 0xFFFFFFFCULL);
    outBuf[n++] = (DWORD)(srcAddr & 0xFFFFFFFCULL);
    outBuf[n++] = (DWORD)((dstAddr >> 32) & 0xFFULL);
    outBuf[n++] = (DWORD)((srcAddr >> 32) & 0xFFULL);
    outBuf[n++] = AMD_SI_DMA_PKT_HEADER(AMD_SI_DMA_CMD_NOP, 0U);
    return n;
}

int AMD_SI_DMA_EncodeFence(DWORD* outBuf, int maxDwords, QWORD fenceAddr, DWORD seqno)
{
    if (!outBuf || maxDwords < 4) return 0;
    int n = 0;
    /* SI DMA_PACKET_FENCE (0x06) */
    outBuf[n++] = AMD_SI_DMA_PKT_HEADER(AMD_SI_DMA_CMD_FENCE, 0U);
    outBuf[n++] = (DWORD)(fenceAddr & 0xFFFFFFFCULL);
    outBuf[n++] = (DWORD)((fenceAddr >> 32) & 0xFFULL);
    outBuf[n++] = seqno;
    return n;
}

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
