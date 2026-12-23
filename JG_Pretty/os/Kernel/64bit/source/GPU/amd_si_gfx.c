/*
 * AMD Radeon HD 7850 (1002:6819, Pitcairn PRO / GCN 1.0) — Stage 3
 * GFX PM4 Type-3 3D pipeline state batch builder and render-target allocation.
 * Safe by default: probes CP_RB0 registers and builds validated PM4 batch in RAM;
 * does not execute on hardware until Pitcairn PFP/ME/CE/MC microcode is loaded.
 */
#include "amd_si.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../DebugLog.h"

static void* amd_gfx_alloc_4k(DWORD size, QWORD* outPhys)
{
    BYTE* raw = (BYTE*)AllocateMemory(size + 4096U);
    if (!raw) return NULL;
    QWORD aligned = (((QWORD)(uintptr_t)raw) + 4095ULL) & ~4095ULL;
    MemSet((void*)(uintptr_t)aligned, 0, (int)size);
    if (outPhys) *outPhys = aligned;
    return (void*)(uintptr_t)aligned;
}

static int pm4_set_context_reg(DWORD* buf, int n, DWORD regByteOffset, DWORD val)
{
    buf[n++] = AMD_SI_PKT3(AMD_SI_IT_SET_CONTEXT_REG, 1U);
    buf[n++] = (regByteOffset - AMD_SI_CONTEXT_REG_BASE) >> 2;
    buf[n++] = val;
    return n;
}

static int pm4_set_config_reg(DWORD* buf, int n, DWORD regByteOffset, DWORD val)
{
    buf[n++] = AMD_SI_PKT3(AMD_SI_IT_SET_CONFIG_REG, 1U);
    buf[n++] = (regByteOffset - AMD_SI_CONFIG_REG_BASE) >> 2;
    buf[n++] = val;
    return n;
}

int AMD_SI_GFX_BuildInitBatch(DWORD* outBuf, int maxDwords, QWORD rtAddr, DWORD width, DWORD height,
                              QWORD fenceAddr, DWORD fenceSeqno)
{
    if (!outBuf || maxDwords < 64 || width == 0 || height == 0) return 0;
    int n = 0;

    /* 1. Screen & generic scissor (0,0 -> width,height) */
    n = pm4_set_context_reg(outBuf, n, AMD_SI_PA_SC_SCREEN_SCISSOR_TL, 0U);
    n = pm4_set_context_reg(outBuf, n, AMD_SI_PA_SC_SCREEN_SCISSOR_BR, (height << 16) | width);
    n = pm4_set_context_reg(outBuf, n, AMD_SI_PA_SC_GENERIC_SCISSOR_TL, 0U);
    n = pm4_set_context_reg(outBuf, n, AMD_SI_PA_SC_GENERIC_SCISSOR_BR, (height << 16) | width);

    /* 2. Color buffer 0 (256B-aligned base, linear pitch/slice) */
    DWORD pitchTileMax = ((width + 7U) / 8U) - 1U;
    DWORD sliceTileMax = (((width + 7U) / 8U) * ((height + 7U) / 8U)) - 1U;
    n = pm4_set_context_reg(outBuf, n, AMD_SI_CB_COLOR0_BASE,  (DWORD)(rtAddr >> 8));
    n = pm4_set_context_reg(outBuf, n, AMD_SI_CB_COLOR0_PITCH, pitchTileMax);
    n = pm4_set_context_reg(outBuf, n, AMD_SI_CB_COLOR0_SLICE, sliceTileMax);
    n = pm4_set_context_reg(outBuf, n, AMD_SI_CB_COLOR0_VIEW,  0U);
    n = pm4_set_context_reg(outBuf, n, AMD_SI_CB_COLOR0_INFO,  (10U << 2) /* COLOR_8_8_8_8 */);

    /* 3. Primitive topology: DI_PT_TRILIST (4) + 3-vertex auto draw */
    n = pm4_set_config_reg(outBuf, n, AMD_SI_VGT_PRIMITIVE_TYPE, 4U);
    outBuf[n++] = AMD_SI_PKT3(AMD_SI_IT_DRAW_INDEX_AUTO, 1U);
    outBuf[n++] = 3U; /* vertex count */
    outBuf[n++] = 0U; /* draw initiator */

    /* 4. SURFACE_SYNC + EVENT_WRITE_EOP fence */
    outBuf[n++] = AMD_SI_PKT3(AMD_SI_IT_SURFACE_SYNC, 3U);
    outBuf[n++] = (1U << 23) | (1U << 22); /* CB_ACTION_ENA | TC_ACTION_ENA */
    outBuf[n++] = 0xFFFFFFFFU;
    outBuf[n++] = 0U;
    outBuf[n++] = 10U;

    outBuf[n++] = AMD_SI_PKT3(AMD_SI_IT_EVENT_WRITE_EOP, 4U);
    outBuf[n++] = 0x04U | (1U << 8); /* CACHE_FLUSH_AND_INV_TS_EVENT */
    outBuf[n++] = (DWORD)(fenceAddr & 0xFFFFFFFCULL);
    outBuf[n++] = (DWORD)((fenceAddr >> 32) & 0xFFULL) | (1U << 29) /* DATA_SEL=32bit */;
    outBuf[n++] = fenceSeqno;
    outBuf[n++] = 0U;

    outBuf[n++] = AMD_SI_PKT3(AMD_SI_IT_NOP, 0U);
    outBuf[n++] = 0U;
    return n;
}

BOOL AMD_SI_GFX_Init(void)
{
    AMD_SI_STATE* st = AMD_SI_GetMutableState();
    if (!st || !st->initialized) return FALSE;

    st->cpRb0Cntl = AMD_SI_Read32(AMD_SI_CP_RB0_CNTL);
    st->cpRb0Base = AMD_SI_Read32(AMD_SI_CP_RB0_BASE);

    st->gfxBatchCpu = (DWORD*)amd_gfx_alloc_4k(4096U, &st->gfxBatchPhys);
    st->gfxRtCpu    = (DWORD*)amd_gfx_alloc_4k(16384U, &st->gfxRtPhys); /* 64x64 BGRA8 */
    if (!st->gfxBatchCpu || !st->gfxRtCpu)
    {
        DebugLog_Write("AMDSI", "S3 GFX alloc failed");
        return FALSE;
    }

    int dw = AMD_SI_GFX_BuildInitBatch(st->gfxBatchCpu, 1024,
                                       st->gfxRtPhys, 64U, 64U,
                                       st->dmaFencePhys ? (st->dmaFencePhys + 0x40ULL) : st->gfxBatchPhys + 0xF00ULL,
                                       0x68190003U);
    st->gfxBatchDwords = (DWORD)dw;
    st->gfxReady = (dw > 0);

    DebugLog_Write("AMDSI", "S3 GFX ready=%d cpRb0Cntl=0x%X cpRb0Base=0x%X batchDw=%d rt=0x%Q",
                   (int)st->gfxReady, st->cpRb0Cntl, st->cpRb0Base, dw, st->gfxRtPhys);
    return st->gfxReady;
}
