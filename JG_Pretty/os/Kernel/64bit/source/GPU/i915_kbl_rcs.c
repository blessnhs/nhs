/*
 * Intel UHD Graphics 620 (8086:5917, Gen9.5) — Stage 3
 * RCS (Render Command Streamer) ring startup, GGTT mapping,
 * PIPE_CONTROL fence test, and indirect 3D state batch execution
 * via MI_BATCH_BUFFER_START (STATE_BASE_ADDRESS + 3DSTATE_DRAWING_RECTANGLE
 * + 3DSTATE_VF + 3DSTATE_VF_TOPOLOGY + 3DSTATE_PS_BLEND + PIPE_CONTROL).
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
    (void)vbGgtt;
    (void)vertexCount;
    if (!outBuf || maxDwords < 64) return 0;
    int n = 0;

    /* 1. Select 3D pipeline */
    outBuf[n++] = I915_CMD_PIPELINE_SELECT_3D;

    /* 2. STATE_BASE_ADDRESS (19 DWORDs on Gen9) */
    outBuf[n++] = I915_CMD_STATE_BASE_ADDR;
    for (int i = 0; i < 18; i++) outBuf[n++] = 0U;
    outBuf[n - 1] = 0x00000001U; /* Instruction buffer size modify enable */

    /* 3. 3DSTATE_DRAWING_RECTANGLE (0,0 -> 63,63) */
    outBuf[n++] = I915_CMD_3DSTATE_DRAW_RECT;
    outBuf[n++] = 0x00000000U;               /* clip rect min */
    outBuf[n++] = (63U << 16) | 63U;         /* clip rect max (inclusive) */
    outBuf[n++] = 0x00000000U;               /* drawing origin */

    /* 4. Reset vertex fetch & set TRILIST topology */
    outBuf[n++] = I915_CMD_3DSTATE_VF;
    outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_VF_TOPOLOGY;
    outBuf[n++] = 0x00000004U;               /* 3DPRIM_TRILIST */

    /* 5. Default opaque PS blend state */
    outBuf[n++] = I915_CMD_3DSTATE_PS_BLEND;
    outBuf[n++] = 0U;

    /* 7. PIPE_CONTROL with CS stall + GGTT QWORD fence write */
    outBuf[n++] = I915_CMD_PIPE_CONTROL;
    outBuf[n++] = I915_PIPE_CONTROL_CS_STALL | I915_PIPE_CONTROL_QW_WRITE |
                  I915_PIPE_CONTROL_USE_GGTT | (1U << 12) /* RT_CACHE_FLUSH */ | (1U << 9) /* DC_FLUSH */;
    outBuf[n++] = (DWORD)(fenceGgtt & 0xFFFFFFF8ULL);
    outBuf[n++] = (DWORD)(fenceGgtt >> 32);
    outBuf[n++] = fenceSeqno;
    outBuf[n++] = 0U;

    /* 8. Return from batch buffer */
    outBuf[n++] = I915_MI_BATCH_BUFFER_END;
    if (n & 1) outBuf[n++] = I915_MI_NOOP;
    return n;
}

static int rcs_build_3dprim_batch(DWORD* outBuf, int maxDwords,
                                  QWORD vbGgtt, DWORD vbBytes,
                                  QWORD fenceGgtt, DWORD fenceSeqno)
{
    if (!outBuf || maxDwords < 128) return 0;
    int n = 0;

    outBuf[n++] = I915_CMD_PIPELINE_SELECT_3D;

    /* STATE_BASE_ADDRESS (19 DWORDs) */
    outBuf[n++] = I915_CMD_STATE_BASE_ADDR;
    for (int i = 0; i < 18; i++) outBuf[n++] = 0U;
    outBuf[n - 1] = 0x00000001U;

    /* Fixed-function 3D clip / SF / raster / WM / DS / PS disabled (full pipeline validation) */
    outBuf[n++] = I915_CMD_3DSTATE_DRAW_RECT;
    outBuf[n++] = 0x00000000U;
    outBuf[n++] = (63U << 16) | 63U;
    outBuf[n++] = 0x00000000U;

    /* Gen9 Push Constant & URB allocation (required before any 3DPRIMITIVE) */
    outBuf[n++] = I915_CMD_3DSTATE_PUSH_VS;   outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_PUSH_HS;   outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_PUSH_DS;   outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_PUSH_GS;   outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_PUSH_PS;   outBuf[n++] = 0U;

    outBuf[n++] = I915_CMD_3DSTATE_URB_VS;    outBuf[n++] = (2U << 25) | (0U << 16) | 64U;
    outBuf[n++] = I915_CMD_3DSTATE_URB_HS;    outBuf[n++] = (2U << 25);
    outBuf[n++] = I915_CMD_3DSTATE_URB_DS;    outBuf[n++] = (2U << 25);
    outBuf[n++] = I915_CMD_3DSTATE_URB_GS;    outBuf[n++] = (2U << 25);

    outBuf[n++] = I915_CMD_3DSTATE_VS;        for (int i = 0; i < 8; i++) outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_HS;        for (int i = 0; i < 8; i++) outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_TE;        for (int i = 0; i < 3; i++) outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_DS;        for (int i = 0; i < 10; i++) outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_GS;        for (int i = 0; i < 9; i++) outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_STREAMOUT; for (int i = 0; i < 4; i++) outBuf[n++] = 0U;

    outBuf[n++] = I915_CMD_3DSTATE_CLIP;      for (int i = 0; i < 3; i++) outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_SF;        for (int i = 0; i < 3; i++) outBuf[n++] = 0U;

    outBuf[n++] = I915_CMD_3DSTATE_RASTER;
    outBuf[n++] = (1U << 16); /* CULLMODE_NONE */
    outBuf[n++] = 0U; outBuf[n++] = 0U; outBuf[n++] = 0U;

    outBuf[n++] = I915_CMD_3DSTATE_MULTISAMPLE; outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_SAMPLE_MASK; outBuf[n++] = 1U;

    /* 3DSTATE_SBE (Gen9: 6 DWORDs) */
    outBuf[n++] = I915_CMD_3DSTATE_SBE;
    outBuf[n++] = (1U << 22) | (1U << 4) | 1U; /* Force URB read len=1, 1 output attr */
    outBuf[n++] = 0U; outBuf[n++] = 0U; outBuf[n++] = 0U; outBuf[n++] = 0U;

    outBuf[n++] = I915_CMD_3DSTATE_WM;        outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_WM_DS;     outBuf[n++] = 0U; outBuf[n++] = 0U; outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_PS;        for (int i = 0; i < 11; i++) outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_PS_EXTRA;  outBuf[n++] = 0U; /* PS Valid = 0 (safe null PS) */
    outBuf[n++] = I915_CMD_3DSTATE_PS_BLEND;  outBuf[n++] = 0U;

    /* Vertex Buffer 0 & Element 0: R32G32B32A32_FLOAT screen-space triangle */
    outBuf[n++] = I915_CMD_3DSTATE_VF_SGVS;   outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_VF;
    outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_VF_TOPOLOGY;
    outBuf[n++] = 0x00000004U; /* 3DPRIM_TRILIST */

    outBuf[n++] = I915_CMD_3DSTATE_VERTEX_BUFFERS;
    outBuf[n++] = (1U << 14) | 16U; /* VB0, Address Modify Enable, pitch=16B */
    outBuf[n++] = (DWORD)(vbGgtt & 0xFFFFFFFFULL);
    outBuf[n++] = (DWORD)(vbGgtt >> 32);
    outBuf[n++] = vbBytes;

    outBuf[n++] = I915_CMD_3DSTATE_VERTEX_ELEMS;
    outBuf[n++] = (1U << 25) | 0U;  /* Valid (bit 25, HW-confirmed), R32G32B32A32_FLOAT (0x000), offset 0 */
    outBuf[n++] = (1U << 28) | (1U << 24) | (1U << 20) | (1U << 16); /* STORE_SRC x4 */
    outBuf[n++] = I915_CMD_3DSTATE_VF_INSTANCING;
    outBuf[n++] = 0U; outBuf[n++] = 0U;

    /* Draw 1 triangle (3 vertices) */
    outBuf[n++] = I915_CMD_3DPRIMITIVE;
    outBuf[n++] = 0x00000004U; /* 3DPRIM_TRILIST */
    outBuf[n++] = 3U;          /* 3 vertices */
    outBuf[n++] = 0U;
    outBuf[n++] = 1U;
    outBuf[n++] = 0U;
    outBuf[n++] = 0U;

    /* PIPE_CONTROL fence after 3DPRIMITIVE */
    outBuf[n++] = I915_CMD_PIPE_CONTROL;
    outBuf[n++] = I915_PIPE_CONTROL_CS_STALL | I915_PIPE_CONTROL_QW_WRITE |
                  I915_PIPE_CONTROL_USE_GGTT | (1U << 12) /* RT_CACHE_FLUSH */ | (1U << 9) /* DC_FLUSH */;
    outBuf[n++] = (DWORD)(fenceGgtt & 0xFFFFFFF8ULL);
    outBuf[n++] = (DWORD)(fenceGgtt >> 32);
    outBuf[n++] = fenceSeqno;
    outBuf[n++] = 0U;

    outBuf[n++] = I915_MI_BATCH_BUFFER_END;
    if (n & 1) outBuf[n++] = I915_MI_NOOP;
    return n;
}

static void rcs_emit_gen9_mov_imm_f32(DWORD* insn, DWORD dstGrf, DWORD immF32Bits)
{
    /* Gen9 EU: mov(8) g<dstGrf><1>:f imm32:f (Align1, NoMask) */
    insn[0] = 0x00000001U | (3U << 21); /* OPCODE_MOV | ExecSize=8 */
    insn[1] = (1U << 3)                 /* DstRegFile = GRF (Gen8+ bits 36:35) */
            | (1U << 2)                 /* MaskCtrl = NoMask (bit 34) */
            | (7U << 5)                 /* DstType = F */
            | (3U << 9)                 /* Src0RegFile = IMM */
            | (7U << 11)                /* Src0Type = F */
            | ((dstGrf & 0xFFU) << 21)  /* DstRegNum */
            | (1U << 29);               /* DstHorzStride = 1 */
    insn[2] = 0U;
    insn[3] = immF32Bits;
}

static void rcs_emit_gen9_mov1_subreg_imm_f32(DWORD* insn, DWORD dstGrf, DWORD subregBytes, DWORD immF32Bits)
{
    /* Gen9 EU: mov(1) g<dstGrf>.<subreg/4><1>:f imm32:f (Align1, NoMask) */
    insn[0] = 0x00000001U | (0U << 21); /* OPCODE_MOV | ExecSize=1 */
    insn[1] = (1U << 3)                 /* DstRegFile = GRF (Gen8+ bits 36:35) */
            | (1U << 2)                 /* MaskCtrl = NoMask (bit 34) */
            | (7U << 5)                 /* DstType = F */
            | (3U << 9)                 /* Src0RegFile = IMM */
            | (7U << 11)                /* Src0Type = F */
            | ((subregBytes & 0x1FU) << 16) /* DstSubRegNum (bytes) */
            | ((dstGrf & 0xFFU) << 21)  /* DstRegNum */
            | (1U << 29);               /* DstHorzStride = 1 */
    insn[2] = 0U;
    insn[3] = immF32Bits;
}

static void rcs_emit_gen9_rt_write_eot(DWORD* insn, DWORD srcGrf)
{
    /* Gen9 EU: sendc(16) null<1>:ud g<srcGrf><8;8,1>:f RT_WRITE(SIMD16_REPDATA, Header=0, len=1, LastRT=1, BTI=0, EOT) */
    insn[0] = 0x00000032U | (4U << 21) | (5U << 24); /* OPCODE_SENDC | ExecSize=16 | SFID=RT */
    insn[1] = (0U << 0)                 /* DstRegFile = ARF (null) */
            | (1U << 2)                 /* MaskCtrl = NoMask */
            | (0U << 5)                 /* DstType = UD */
            | (1U << 9)                 /* Src0RegFile = GRF */
            | (7U << 11)                /* Src0Type = F */
            | (1U << 29);               /* DstHorzStride = 1 */
    insn[2] = ((srcGrf & 0xFFU) << 5)   /* Src0RegNum */
            | (1U << 16)                /* Src0HorzStride = 1 */
            | (3U << 18)                /* Src0Width = 8 */
            | (3U << 21)                /* Src0VertStride = 8 */
            | (3U << 25);               /* Src1RegFile = IMM (MsgDesc in d3) */
    insn[3] = (1U << 31)                /* EOT = 1 */
            | (1U << 25)                /* MsgLength = 1 GRF (4 floats RGBA) */
            | (0xCU << 14)              /* MsgType = RT_WRITE */
            | (1U << 12)                /* Last Render Target Select = 1 */
            | (1U << 8)                 /* SubType = SIMD16 RepData (1) */
            | 0U;                       /* BTI = 0 */
}

static void rcs_emit_gen9_solid_ps(DWORD* sh, DWORD rBits, DWORD gBits, DWORD bBits, DWORD aBits)
{
    rcs_emit_gen9_mov1_subreg_imm_f32(&sh[0],  112, 0U,  rBits);
    rcs_emit_gen9_mov1_subreg_imm_f32(&sh[4],  112, 4U,  gBits);
    rcs_emit_gen9_mov1_subreg_imm_f32(&sh[8],  112, 8U,  bBits);
    rcs_emit_gen9_mov1_subreg_imm_f32(&sh[12], 112, 12U, aBits);
    for (int ni = 0; ni < 4; ni++)
    {
        sh[16 + ni * 4 + 0] = 0x0000007EU;
        sh[16 + ni * 4 + 1] = 0U;
        sh[16 + ni * 4 + 2] = 0U;
        sh[16 + ni * 4 + 3] = 0U;
    }
    rcs_emit_gen9_rt_write_eot(&sh[32], 112);
}

static int rcs_build_eu_ps_batch_ex(DWORD* outBuf, int maxDwords,
                                     QWORD vbGgtt, DWORD vbBytes,
                                     DWORD psKspOffset, DWORD scissorOffset,
                                     BOOL enableScissor, BOOL enableAlphaBlend,
                                     QWORD fenceGgtt, DWORD fenceSeqno)
{
    if (!outBuf || maxDwords < 200) return 0;
    int n = 0;

    outBuf[n++] = I915_CMD_PIPELINE_SELECT_3D;

    /* STATE_BASE_ADDRESS (19 DWORDs): Surface/Dynamic/Instruction base = I915_KBL_RCS_STATE_VA */
    outBuf[n++] = I915_CMD_STATE_BASE_ADDR;
    outBuf[n++] = 0U; outBuf[n++] = 0U; /* General State Base */
    outBuf[n++] = 0U;                   /* Stateless DP */
    outBuf[n++] = (DWORD)(I915_KBL_RCS_STATE_VA | 1ULL); /* Surface Base Low + Modify */
    outBuf[n++] = (DWORD)(I915_KBL_RCS_STATE_VA >> 32);
    outBuf[n++] = (DWORD)(I915_KBL_RCS_STATE_VA | 1ULL); /* Dynamic Base Low + Modify */
    outBuf[n++] = (DWORD)(I915_KBL_RCS_STATE_VA >> 32);
    outBuf[n++] = 1U; outBuf[n++] = 0U; /* Indirect Base */
    outBuf[n++] = (DWORD)(I915_KBL_RCS_STATE_VA | 1ULL); /* Instruction Base Low + Modify */
    outBuf[n++] = (DWORD)(I915_KBL_RCS_STATE_VA >> 32);
    outBuf[n++] = 1U;                   /* General Size */
    outBuf[n++] = 0x00001001U;          /* Dynamic Size = 4KB + Modify */
    outBuf[n++] = 1U;                   /* Indirect Size */
    outBuf[n++] = 0x00001001U;          /* Instruction Size = 4KB + Modify */
    outBuf[n++] = 0U; outBuf[n++] = 0U; outBuf[n++] = 0U;

    outBuf[n++] = I915_CMD_3DSTATE_DRAW_RECT;
    outBuf[n++] = 0x00000000U;
    outBuf[n++] = (63U << 16) | 63U;
    outBuf[n++] = 0x00000000U;

    outBuf[n++] = I915_CMD_3DSTATE_VP_CC_PTRS;  outBuf[n++] = 0x00000140U;
    outBuf[n++] = I915_CMD_3DSTATE_BLEND_PTRS;  outBuf[n++] = 0x00000181U; /* offset 0x180 + pointer valid */
    outBuf[n++] = I915_CMD_3DSTATE_SCISSOR_PTRS; outBuf[n++] = scissorOffset;
    outBuf[n++] = I915_CMD_3DSTATE_BT_PS_PTRS;   outBuf[n++] = 0x00000100U;

    outBuf[n++] = I915_CMD_3DSTATE_PUSH_VS;   outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_PUSH_HS;   outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_PUSH_DS;   outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_PUSH_GS;   outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_PUSH_PS;   outBuf[n++] = 0U;

    outBuf[n++] = I915_CMD_3DSTATE_URB_VS;    outBuf[n++] = (2U << 25) | 64U;
    outBuf[n++] = I915_CMD_3DSTATE_URB_HS;    outBuf[n++] = (2U << 25);
    outBuf[n++] = I915_CMD_3DSTATE_URB_DS;    outBuf[n++] = (2U << 25);
    outBuf[n++] = I915_CMD_3DSTATE_URB_GS;    outBuf[n++] = (2U << 25);

    outBuf[n++] = I915_CMD_3DSTATE_VS;        for (int i = 0; i < 8; i++) outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_HS;        for (int i = 0; i < 8; i++) outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_TE;        for (int i = 0; i < 3; i++) outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_DS;        for (int i = 0; i < 10; i++) outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_GS;        for (int i = 0; i < 9; i++) outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_STREAMOUT; for (int i = 0; i < 4; i++) outBuf[n++] = 0U;

    outBuf[n++] = I915_CMD_3DSTATE_CLIP;
    outBuf[n++] = (1U << 10); /* Statistics Enable */
    outBuf[n++] = 0U;         /* Clip Enable = 0 (bypass) */
    outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_SF;
    outBuf[n++] = (1U << 12); /* Statistics Enable */
    outBuf[n++] = 0U; outBuf[n++] = 0U;

    outBuf[n++] = I915_CMD_3DSTATE_RASTER;
    outBuf[n++] = (1U << 16) | (enableScissor ? (1U << 11) : 0U); /* CULLMODE_NONE | optional Scissor Enable */
    outBuf[n++] = 0U; outBuf[n++] = 0U; outBuf[n++] = 0U;

    outBuf[n++] = I915_CMD_3DSTATE_MULTISAMPLE; outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_SAMPLE_MASK; outBuf[n++] = 1U;

    outBuf[n++] = I915_CMD_3DSTATE_SBE;
    outBuf[n++] = (1U << 22) | (1U << 4) | 1U;
    outBuf[n++] = 0U; outBuf[n++] = 0U; outBuf[n++] = 0U; outBuf[n++] = 0U;

    outBuf[n++] = I915_CMD_3DSTATE_WM;        outBuf[n++] = (1U << 31) | (2U << 19); /* Stats + FORCEON */
    outBuf[n++] = I915_CMD_3DSTATE_WM_DS;     outBuf[n++] = 0U; outBuf[n++] = 0U; outBuf[n++] = 0U;

    /* 3DSTATE_PS (12 DWORDs): KSP0 & KSP2 @ psKspOffset, BTI=1, MaxThreads=62, SIMD16 RepData dispatch */
    outBuf[n++] = I915_CMD_3DSTATE_PS;
    outBuf[n++] = psKspOffset;          /* Kernel Start Pointer 0 */
    outBuf[n++] = 0U;
    outBuf[n++] = (1U << 18);           /* Binding Table Entry Count = 1 */
    outBuf[n++] = 0U; outBuf[n++] = 0U;
    outBuf[n++] = (62U << 23) | (1U << 1); /* MaxThreads=62 | 16-Pixel Dispatch Enable */
    outBuf[n++] = (2U << 16) | (2U << 0);  /* Dispatch GRF Start Reg 0 & 2 = r2 */
    outBuf[n++] = 0U; outBuf[n++] = 0U;
    outBuf[n++] = psKspOffset;          /* Kernel Start Pointer 2 */
    outBuf[n++] = 0U;

    outBuf[n++] = I915_CMD_3DSTATE_PS_EXTRA; outBuf[n++] = (1U << 31); /* PS Valid = 1 */
    outBuf[n++] = I915_CMD_3DSTATE_PS_BLEND;
    outBuf[n++] = (1U << 30) | (enableAlphaBlend ? (1U << 31) : 0U); /* HasWriteableRT(30) | AlphaBlendEnable(31) */

    outBuf[n++] = I915_CMD_3DSTATE_VF_SGVS;   outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_VF_STATS;  /* 1 DWORD: IA Statistics Enable = 1 */
    outBuf[n++] = I915_CMD_3DSTATE_VF;        outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_VF_TOPOLOGY; outBuf[n++] = 0x00000004U;

    outBuf[n++] = I915_CMD_3DSTATE_VERTEX_BUFFERS;
    outBuf[n++] = (1U << 14) | 16U;
    outBuf[n++] = (DWORD)(vbGgtt & 0xFFFFFFFFULL);
    outBuf[n++] = (DWORD)(vbGgtt >> 32);
    outBuf[n++] = vbBytes;

    /* VE[0]: 16B VUE Header (DW0..3 = 0,0,0,0) so CLIP/SF find XYZW at VUE DW4..7! */
    outBuf[n++] = I915_CMD_3DSTATE_VERTEX_ELEMS_2;
    outBuf[n++] = (1U << 25) | 0U; /* Valid (bit 25, HW-confirmed) */
    outBuf[n++] = (2U << 28) | (2U << 24) | (2U << 20) | (2U << 16); /* STORE_0 x4 */
    outBuf[n++] = (1U << 25) | 0U; /* Valid (bit 25, HW-confirmed) */
    outBuf[n++] = (1U << 28) | (1U << 24) | (1U << 20) | (1U << 16); /* STORE_SRC x4 (XYZW) */
    outBuf[n++] = I915_CMD_3DSTATE_VF_INSTANCING;
    outBuf[n++] = 0U; outBuf[n++] = 0U;
    outBuf[n++] = I915_CMD_3DSTATE_VF_INSTANCING;
    outBuf[n++] = (1U << 0); outBuf[n++] = 0U; /* VE 1 */

    outBuf[n++] = I915_CMD_3DPRIMITIVE;
    outBuf[n++] = 0x00000004U;
    outBuf[n++] = 3U;
    outBuf[n++] = 0U; outBuf[n++] = 1U; outBuf[n++] = 0U; outBuf[n++] = 0U;

    outBuf[n++] = I915_CMD_PIPE_CONTROL;
    outBuf[n++] = I915_PIPE_CONTROL_CS_STALL | I915_PIPE_CONTROL_QW_WRITE |
                  I915_PIPE_CONTROL_USE_GGTT | (1U << 12) /* RT_CACHE_FLUSH */ | (1U << 9) /* DC_FLUSH */;
    outBuf[n++] = (DWORD)(fenceGgtt & 0xFFFFFFF8ULL);
    outBuf[n++] = (DWORD)(fenceGgtt >> 32);
    outBuf[n++] = fenceSeqno;
    outBuf[n++] = 0U;

    outBuf[n++] = I915_MI_BATCH_BUFFER_END;
    if (n & 1) outBuf[n++] = I915_MI_NOOP;
    return n;
}

static BOOL rcs_wait_seqno(I915_KBL_STATE* st, DWORD seqno, DWORD* outObs)
{
    DWORD obs = 0;
    for (DWORD i = 0; i < 250000U; i++)
    {
        if ((i & 0xFFU) == 0U)
            rcs_clflush_range(&st->rcsHwsCpu[RCS_HWS_SEQNO_IDX], 64U);
        obs = st->rcsHwsCpu[RCS_HWS_SEQNO_IDX];
        if (obs == seqno)
        {
            st->rcsLastCompleted = obs;
            if (outObs) *outObs = obs;
            return TRUE;
        }
        __asm__ __volatile__("pause" ::: "memory");
    }
    if (outObs) *outObs = obs;
    return FALSE;
}

BOOL I915_KBL_RCS_Init(void)
{
    I915_KBL_STATE* st = I915_KBL_GetMutableState();
    if (!st || !st->initialized) return FALSE;

    st->rcsRingCpu  = (DWORD*)rcs_alloc_4k(RCS_RING_SIZE, &st->rcsRingPhys);
    st->rcsHwsCpu   = (DWORD*)rcs_alloc_4k(4096U, &st->rcsHwsPhys);
    st->rcsBatchCpu = (DWORD*)rcs_alloc_4k(4096U, &st->rcsBatchPhys);
    st->rcsVbCpu    = (DWORD*)rcs_alloc_4k(4096U, &st->rcsVbPhys);
    QWORD statePhys = 0, rtPhys = 0;
    void* stateCpu  = rcs_alloc_4k(4096U, &statePhys);
    void* rtCpu     = rcs_alloc_4k(16384U, &rtPhys); /* 64x64 BGRA8 */
    if (!st->rcsRingCpu || !st->rcsHwsCpu || !st->rcsBatchCpu || !st->rcsVbCpu || !stateCpu || !rtCpu)
    {
        DebugLog_Write("I915", "S3 RCS alloc failed");
        return FALSE;
    }
    st->rcsRtCpu = (DWORD*)rtCpu;

    I915_KBL_GGTTWrite((DWORD)(I915_KBL_RCS_RING_VA  >> 12), st->rcsRingPhys,  I915_GGTT_PTE_PRESENT);
    I915_KBL_GGTTWrite((DWORD)(I915_KBL_RCS_HWS_VA   >> 12), st->rcsHwsPhys,   I915_GGTT_PTE_PRESENT);
    I915_KBL_GGTTWrite((DWORD)(I915_KBL_RCS_BATCH_VA >> 12), st->rcsBatchPhys, I915_GGTT_PTE_PRESENT);
    I915_KBL_GGTTWrite((DWORD)(I915_KBL_RCS_VB_VA    >> 12), st->rcsVbPhys,    I915_GGTT_PTE_PRESENT);
    I915_KBL_GGTTWrite((DWORD)(I915_KBL_RCS_STATE_VA >> 12), statePhys,        I915_GGTT_PTE_PRESENT);
    for (DWORD p = 0; p < 4U; p++)
        I915_KBL_GGTTWrite((DWORD)((I915_KBL_RCS_RT_VA >> 12) + p), rtPhys + p * 4096ULL, I915_GGTT_PTE_PRESENT);

    QWORD fenceVa = I915_KBL_RCS_HWS_VA + RCS_HWS_SEQNO_OFF;
    int dw = I915_KBL_RCS_BuildInitBatch(st->rcsBatchCpu, 1024,
                                         I915_KBL_RCS_VB_VA, 3U,
                                         fenceVa, 0x3D150002U);
    st->rcsBatchDwords = (DWORD)dw;
    st->rcsReady = (dw > 0);
    st->rcsRingTail = 0;
    rcs_clflush_range(st->rcsBatchCpu, 4096U);

    DWORD obs1 = 0, obs2 = 0;
    BOOL fenceOk = FALSE, batchOk = FALSE;
    DWORD postHead = 0, postTail = 0, postCtl = 0, postMiMode = 0, postActhd = 0;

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

        /* Test 1: Direct PIPE_CONTROL fence */
        rcs_ring_emit(st, I915_CMD_PIPELINE_SELECT_3D);
        rcs_ring_emit(st, I915_MI_NOOP);
        rcs_ring_emit(st, I915_CMD_PIPE_CONTROL);
        rcs_ring_emit(st, I915_PIPE_CONTROL_CS_STALL | I915_PIPE_CONTROL_QW_WRITE | I915_PIPE_CONTROL_USE_GGTT);
        rcs_ring_emit(st, (DWORD)(fenceVa & 0xFFFFFFF8ULL));
        rcs_ring_emit(st, (DWORD)(fenceVa >> 32));
        rcs_ring_emit(st, 0x3D150001U);
        rcs_ring_emit(st, 0U);
        rcs_clflush_range(st->rcsRingCpu, RCS_RING_SIZE);
        I915_KBL_Write32(I915_RCS_BASE + I915_RING_TAIL, st->rcsRingTail);
        (void)I915_KBL_Read32(I915_RCS_BASE + I915_RING_TAIL);
        fenceOk = rcs_wait_seqno(st, 0x3D150001U, &obs1);
        st->rcsFenceOk = fenceOk;

        /* Test 2: Indirect 3D state batch via MI_BATCH_BUFFER_START */
        if (fenceOk)
        {
            rcs_ring_emit(st, I915_MI_BATCH_BUFFER_START);
            rcs_ring_emit(st, (DWORD)(I915_KBL_RCS_BATCH_VA & 0xFFFFFFFCULL));
            rcs_ring_emit(st, (DWORD)(I915_KBL_RCS_BATCH_VA >> 32));
            rcs_ring_emit(st, I915_MI_NOOP);
            rcs_clflush_range(st->rcsRingCpu, RCS_RING_SIZE);
            I915_KBL_Write32(I915_RCS_BASE + I915_RING_TAIL, st->rcsRingTail);
            (void)I915_KBL_Read32(I915_RCS_BASE + I915_RING_TAIL);
            batchOk = rcs_wait_seqno(st, 0x3D150002U, &obs2);
            st->rcsBatchExecOk = batchOk;
        }

        /* Test 3: Full 3D pipeline + VertexBuffer + 3DPRIMITIVE(TRILIST, 3 verts) */
        DWORD obs3 = 0;
        BOOL primOk = FALSE;
        if (batchOk)
        {
            /* Cover (-1,-1) to (256,256) so all 4096 pixels of 64x64 RT are covered */
            static const DWORD triVerts[12] = {
                0xBF800000U, 0xBF800000U, 0x3F000000U, 0x3F800000U, /* ( -1.0,  -1.0, 0.5, 1.0) */
                0x43800000U, 0xBF800000U, 0x3F000000U, 0x3F800000U, /* (256.0,  -1.0, 0.5, 1.0) */
                0xBF800000U, 0x43800000U, 0x3F000000U, 0x3F800000U  /* ( -1.0, 256.0, 0.5, 1.0) */
            };
            MemCpy(st->rcsVbCpu, triVerts, sizeof(triVerts));
            rcs_clflush_range(st->rcsVbCpu, 4096U);

            int pdw = rcs_build_3dprim_batch(st->rcsBatchCpu, 1024,
                                             I915_KBL_RCS_VB_VA, sizeof(triVerts),
                                             fenceVa, 0x3D150003U);
            if (pdw > 0)
            {
                rcs_clflush_range(st->rcsBatchCpu, 4096U);
                rcs_ring_emit(st, I915_MI_BATCH_BUFFER_START);
                rcs_ring_emit(st, (DWORD)(I915_KBL_RCS_BATCH_VA & 0xFFFFFFFCULL));
                rcs_ring_emit(st, (DWORD)(I915_KBL_RCS_BATCH_VA >> 32));
                rcs_ring_emit(st, I915_MI_NOOP);
                rcs_clflush_range(st->rcsRingCpu, RCS_RING_SIZE);
                I915_KBL_Write32(I915_RCS_BASE + I915_RING_TAIL, st->rcsRingTail);
                (void)I915_KBL_Read32(I915_RCS_BASE + I915_RING_TAIL);
                primOk = rcs_wait_seqno(st, 0x3D150003U, &obs3);
                st->rcs3dPrimOk = primOk;
            }
        }

        /* Test 4: Gen9 EU Pixel Shader writing solid Red (1,0,0,1) into 64x64 RT */
        DWORD obs4 = 0, rtPx = 0, nzCnt = 0, nzIdx = 0;
        DWORD ia0 = 0, ia1 = 0, cl0 = 0, cl1 = 0, ps0 = 0, ps1 = 0, dp0 = 0, dp1 = 0;
        BOOL euOk = FALSE;
        if (primOk)
        {
            ia0 = I915_KBL_Read32(0x2310U);
            cl0 = I915_KBL_Read32(0x2330U);
            ps0 = I915_KBL_Read32(0x2348U);
            dp0 = I915_KBL_Read32(0x2350U);

            DWORD* stD = (DWORD*)stateCpu;
            /* RENDER_SURFACE_STATE @ +0x000 (16 DWORDs): 2D B8G8R8A8_UNORM Linear 64x64 */
            stD[0] = (1U << 29) | (0xC0U << 18) | (1U << 16) | (1U << 14);
            stD[2] = (63U << 16) | 63U;
            stD[3] = (64U * 4U) - 1U;
            stD[7] = (4U << 25) | (5U << 22) | (6U << 19) | (7U << 16);
            stD[8] = (DWORD)(I915_KBL_RCS_RT_VA & 0xFFFFFFFFULL);
            stD[9] = (DWORD)(I915_KBL_RCS_RT_VA >> 32);
            /* Binding Table @ +0x100 */
            stD[0x100 / 4] = 0U;
            /* CC_VIEWPORT @ +0x140 (0.0f, 1.0f) */
            stD[0x140 / 4] = 0x00000000U;
            stD[(0x140 / 4) + 1] = 0x3F800000U;
            /* SCISSOR_RECT @ +0x160 (0,0 -> 63,63) */
            stD[0x160 / 4] = 0U;
            stD[(0x160 / 4) + 1] = (63U << 16) | 63U;
            /* BLEND_STATE @ +0x180 (all zeros = no write disable bits, blend off) */
            MemSet(&stD[0x180 / 4], 0, 32);
            /* EU SIMD16 RepData Pixel Shader @ +0x200: g112.0..3 = RGBA (1.0, 0.5, 0.25, 1.0) -> expect uniform 0xFFFF8040 */
            DWORD* sh = stD + (0x200 / 4);
            rcs_emit_gen9_mov1_subreg_imm_f32(&sh[0],  112, 0U,  0x3F800000U); /* g112.0 R = 1.0f */
            rcs_emit_gen9_mov1_subreg_imm_f32(&sh[4],  112, 4U,  0x3F000000U); /* g112.1 G = 0.5f */
            rcs_emit_gen9_mov1_subreg_imm_f32(&sh[8],  112, 8U,  0x3E800000U); /* g112.2 B = 0.25f */
            rcs_emit_gen9_mov1_subreg_imm_f32(&sh[12], 112, 12U, 0x3F800000U); /* g112.3 A = 1.0f */
            /* 4 explicit Gen9 EU NOP instructions (BRW_OPCODE_NOP = 0x7E) */
            for (int ni = 0; ni < 4; ni++)
            {
                sh[16 + ni * 4 + 0] = 0x0000007EU;
                sh[16 + ni * 4 + 1] = 0U;
                sh[16 + ni * 4 + 2] = 0U;
                sh[16 + ni * 4 + 3] = 0U;
            }
            rcs_emit_gen9_rt_write_eot(&sh[32], 112);
            rcs_clflush_range(stateCpu, 4096U);
            rcs_clflush_range(rtCpu, 16384U);

            int edw = rcs_build_eu_ps_batch_ex(st->rcsBatchCpu, 1024,
                                               I915_KBL_RCS_VB_VA, 48U,
                                               0x00000200U, 0x00000160U, FALSE, FALSE,
                                               fenceVa, 0x3D150004U);
            if (edw > 0)
            {
                rcs_clflush_range(st->rcsBatchCpu, 4096U);
                rcs_ring_emit(st, I915_MI_BATCH_BUFFER_START);
                rcs_ring_emit(st, (DWORD)(I915_KBL_RCS_BATCH_VA & 0xFFFFFFFCULL));
                rcs_ring_emit(st, (DWORD)(I915_KBL_RCS_BATCH_VA >> 32));
                rcs_ring_emit(st, I915_MI_NOOP);
                rcs_clflush_range(st->rcsRingCpu, RCS_RING_SIZE);
                I915_KBL_Write32(I915_RCS_BASE + I915_RING_TAIL, st->rcsRingTail);
                (void)I915_KBL_Read32(I915_RCS_BASE + I915_RING_TAIL);
                euOk = rcs_wait_seqno(st, 0x3D150004U, &obs4);
                if (euOk)
                {
                    rcs_clflush_range(rtCpu, 16384U);
                    const DWORD* rtP = (const DWORD*)rtCpu;
                    for (DWORD k = 0; k < 64U * 64U; k++)
                    {
                        if (rtP[k] != 0U)
                        {
                            if (nzCnt == 0U) { rtPx = rtP[k]; nzIdx = k; }
                            nzCnt++;
                        }
                    }
                    st->rcsRtPixel = rtPx;
                    st->rcsEuShaderOk = (nzCnt > 0U);
                }
            }
            ia1 = I915_KBL_Read32(0x2310U);
            cl1 = I915_KBL_Read32(0x2330U);
            ps1 = I915_KBL_Read32(0x2348U);
            dp1 = I915_KBL_Read32(0x2350U);
        }

        /* Test 5: Hardware Alpha Blending + 2nd Triangle (diagonal bottom-right half) */
        DWORD obs5 = 0;
        BOOL blendOk = FALSE;
        if (euOk)
        {
            DWORD* stD = (DWORD*)stateCpu;
            /* BLEND_STATE @ +0x180: Header (DW0=0), Entry[0] (DW1): Enable=1(bit31), Src=SRC_ALPHA(3<<5), Dst=INV_SRC_ALPHA(19<<0) */
            stD[(0x180 / 4) + 0] = 0U;
            stD[(0x180 / 4) + 1] = (1U << 31) | (3U << 5) | (19U << 0);
            /* EU Pixel Shader #2 @ +0x300: translucent blue RGBA = (0.0, 0.25, 1.0, 0.5) */
            DWORD* sh2 = stD + (0x300 / 4);
            rcs_emit_gen9_mov1_subreg_imm_f32(&sh2[0],  112, 0U,  0x00000000U); /* R = 0.0f */
            rcs_emit_gen9_mov1_subreg_imm_f32(&sh2[4],  112, 4U,  0x3E800000U); /* G = 0.25f */
            rcs_emit_gen9_mov1_subreg_imm_f32(&sh2[8],  112, 8U,  0x3F800000U); /* B = 1.0f */
            rcs_emit_gen9_mov1_subreg_imm_f32(&sh2[12], 112, 12U, 0x3F000000U); /* A = 0.5f */
            for (int ni = 0; ni < 4; ni++)
            {
                sh2[16 + ni * 4 + 0] = 0x0000007EU;
                sh2[16 + ni * 4 + 1] = 0U;
                sh2[16 + ni * 4 + 2] = 0U;
                sh2[16 + ni * 4 + 3] = 0U;
            }
            rcs_emit_gen9_rt_write_eot(&sh2[32], 112);
            rcs_clflush_range(stateCpu, 4096U);

            /* Bottom-right diagonal triangle covering (64,0), (64,64), (0,64) */
            static const DWORD tri2Verts[12] = {
                0x42800000U, 0x00000000U, 0x3F000000U, 0x3F800000U, /* (64.0,  0.0, 0.5, 1.0) */
                0x42800000U, 0x42800000U, 0x3F000000U, 0x3F800000U, /* (64.0, 64.0, 0.5, 1.0) */
                0x00000000U, 0x42800000U, 0x3F000000U, 0x3F800000U  /* ( 0.0, 64.0, 0.5, 1.0) */
            };
            MemCpy(st->rcsVbCpu, tri2Verts, sizeof(tri2Verts));
            rcs_clflush_range(st->rcsVbCpu, 4096U);

            int bdw = rcs_build_eu_ps_batch_ex(st->rcsBatchCpu, 1024,
                                               I915_KBL_RCS_VB_VA, 48U,
                                               0x00000300U, 0x00000160U, FALSE, TRUE,
                                               fenceVa, 0x3D150005U);
            if (bdw > 0)
            {
                rcs_clflush_range(st->rcsBatchCpu, 4096U);
                rcs_ring_emit(st, I915_MI_BATCH_BUFFER_START);
                rcs_ring_emit(st, (DWORD)(I915_KBL_RCS_BATCH_VA & 0xFFFFFFFCULL));
                rcs_ring_emit(st, (DWORD)(I915_KBL_RCS_BATCH_VA >> 32));
                rcs_ring_emit(st, I915_MI_NOOP);
                rcs_clflush_range(st->rcsRingCpu, RCS_RING_SIZE);
                I915_KBL_Write32(I915_RCS_BASE + I915_RING_TAIL, st->rcsRingTail);
                (void)I915_KBL_Read32(I915_RCS_BASE + I915_RING_TAIL);
                blendOk = rcs_wait_seqno(st, 0x3D150005U, &obs5);
                if (blendOk)
                    rcs_clflush_range(rtCpu, 16384U);
            }
            const DWORD* rtB = (const DWORD*)rtCpu;
            DebugLog_Write("I915", "S3 BLEND=%d(0x%X) tl=0x%X center=0x%X br=0x%X blendDw=0x%X",
                           (int)blendOk, obs5, rtB[8 * 64 + 8], rtB[32 * 64 + 32], rtB[52 * 64 + 52],
                           stD[(0x180 / 4) + 1]);

            /* Test 6: 4-Quadrant Multi-Draw using REAL screen-space Vertex Buffer geometry (6 verts/quad = 2 tris) */
            static const DWORD qShOff[4]   = { 0x200U, 0x300U, 0x400U, 0x500U };
            static const DWORD qCol[4][4]  = {
                { 0x3F800000U, 0x00000000U, 0x00000000U, 0x3F800000U }, /* Q0 Red    */
                { 0x00000000U, 0x3F800000U, 0x00000000U, 0x3F800000U }, /* Q1 Green  */
                { 0x00000000U, 0x00000000U, 0x3F800000U, 0x3F800000U }, /* Q2 Blue   */
                { 0x3F800000U, 0x3F800000U, 0x00000000U, 0x3F800000U }  /* Q3 Yellow */
            };
            static const DWORD qRects[4][4] = {
                { 0x00000000U, 0x00000000U, 0x42000000U, 0x42000000U }, /* Q0: ( 0, 0) -> (32,32) */
                { 0x42000000U, 0x00000000U, 0x42800000U, 0x42000000U }, /* Q1: (32, 0) -> (64,32) */
                { 0x00000000U, 0x42000000U, 0x42000000U, 0x42800000U }, /* Q2: ( 0,32) -> (32,64) */
                { 0x42000000U, 0x42000000U, 0x42800000U, 0x42800000U }  /* Q3: (32,32) -> (64,64) */
            };
            for (int q = 0; q < 4; q++)
                rcs_emit_gen9_solid_ps(stD + (qShOff[q] / 4), qCol[q][0], qCol[q][1], qCol[q][2], qCol[q][3]);
            stD[(0x180 / 4) + 0] = 0U;
            stD[(0x180 / 4) + 1] = 0U;
            rcs_clflush_range(stateCpu, 4096U);

            int qOkCnt = 0;
            for (int q = 0; q < 4; q++)
            {
                DWORD x0 = qRects[q][0], y0 = qRects[q][1], x1 = qRects[q][2], y1 = qRects[q][3];
                DWORD z = 0x3F000000U, w = 0x3F800000U;
                /* Use a single right triangle covering each quadrant corner cleanly */
                DWORD qVerts[24] = {
                    x0, y0, z, w,  x1, y0, z, w,  x0, y1, z, w,
                    x1, y0, z, w,  x1, y1, z, w,  x0, y1, z, w
                };
                MemCpy(st->rcsVbCpu, qVerts, sizeof(qVerts));
                rcs_clflush_range(st->rcsVbCpu, 4096U);

                DWORD qObs = 0;
                DWORD qSeq = 0x3D150006U + (DWORD)q;
                int qdw = rcs_build_eu_ps_batch_ex(st->rcsBatchCpu, 1024,
                                                   I915_KBL_RCS_VB_VA, sizeof(qVerts),
                                                   qShOff[q], 0x00000160U, FALSE, FALSE,
                                                   fenceVa, qSeq);
                if (qdw > 0)
                {
                    /* Update 3DPRIMITIVE vertex count from 3 -> 6 */
                    for (int k = 0; k < qdw - 2; k++)
                    {
                        if (st->rcsBatchCpu[k] == I915_CMD_3DPRIMITIVE)
                        {
                            st->rcsBatchCpu[k + 2] = 6U;
                            break;
                        }
                    }
                    rcs_clflush_range(st->rcsBatchCpu, 4096U);
                    rcs_ring_emit(st, I915_MI_BATCH_BUFFER_START);
                    rcs_ring_emit(st, (DWORD)(I915_KBL_RCS_BATCH_VA & 0xFFFFFFFCULL));
                    rcs_ring_emit(st, (DWORD)(I915_KBL_RCS_BATCH_VA >> 32));
                    rcs_ring_emit(st, I915_MI_NOOP);
                    rcs_clflush_range(st->rcsRingCpu, RCS_RING_SIZE);
                    I915_KBL_Write32(I915_RCS_BASE + I915_RING_TAIL, st->rcsRingTail);
                    (void)I915_KBL_Read32(I915_RCS_BASE + I915_RING_TAIL);
                    if (rcs_wait_seqno(st, qSeq, &qObs)) qOkCnt++;
                }
            }
            rcs_clflush_range(rtCpu, 16384U);
            DebugLog_Write("I915", "S3 QUAD4=%d/4 q0=0x%X q1=0x%X q2=0x%X q3=0x%X",
                           qOkCnt, rtB[16 * 64 + 16], rtB[16 * 64 + 48],
                           rtB[48 * 64 + 16], rtB[48 * 64 + 48]);
        }

        postHead   = I915_KBL_Read32(I915_RCS_BASE + I915_RING_HEAD);
        postTail   = I915_KBL_Read32(I915_RCS_BASE + I915_RING_TAIL);
        postCtl    = I915_KBL_Read32(I915_RCS_BASE + I915_RING_CTL);
        postMiMode = I915_KBL_Read32(I915_RCS_BASE + I915_KBL_RING_MI_MODE);
        postActhd  = I915_KBL_Read32(I915_RCS_BASE + I915_KBL_RING_ACTHD);

        I915_KBL_ForcewakeGet(I915_FORCEWAKE_RENDER_GEN9, I915_FORCEWAKE_ACK_RENDER_GEN9, FALSE);
        const DWORD* rtP = (const DWORD*)rtCpu;
        DWORD lastNz = 0;
        for (DWORD k = 0; k < 64U * 64U; k++)
            if (rtP[k] != 0U) lastNz = k;
        DebugLog_Write("I915", "S3 3DPRIM=%d(0x%X) EU=%d(0x%X) nz=%u px=0x%X@%u last=%u stats IA=%u CL=%u PS=%u DP=%u",
                       (int)primOk, obs3, (int)euOk, obs4, nzCnt, rtPx, nzIdx, lastNz,
                       ia1 - ia0, cl1 - cl0, ps1 - ps0, dp1 - dp0);
        DebugLog_Write("I915", "S3 RT (8,8)=0x%X (16,16)=0x%X (32,32)=0x%X (48,48)=0x%X (63,63)=0x%X",
                       rtP[8 * 64 + 8], rtP[16 * 64 + 16], rtP[32 * 64 + 32],
                       rtP[48 * 64 + 48], rtP[63 * 64 + 63]);
    }

    DebugLog_Write("I915", "S3 RCS fence=%d(0x%X) batchExec=%d(0x%X) batchDw=%d",
                   (int)fenceOk, obs1, (int)batchOk, obs2, dw);
    DebugLog_Write("I915", "S3 POST head=0x%X tail=0x%X ctl=0x%X mi=0x%X acthd=0x%X",
                   postHead, postTail, postCtl, postMiMode, postActhd);
    return st->rcsReady;
}

const DWORD* I915_KBL_RCS_GetRenderTarget(void)
{
    const I915_KBL_STATE* st = I915_KBL_GetState();
    return (st && st->rcsEuShaderOk) ? st->rcsRtCpu : NULL;
}
