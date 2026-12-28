/**
 *  파일 : GPU/i915_kbl.h
 *
 *  전체 기능 : 인텔 UHD 620 드라이버의 레지스터, 명령, 상태 구조체, 함수 선언
 */
#ifndef _I915_KBL_H_
#define _I915_KBL_H_

#include "../Types.h"

#define I915_VENDOR_INTEL           0x8086U
#define I915_DEVID_KBL_UHD620       0x5917U

/* Intel Gen9 / Gen9.5 (Kaby Lake-R) BAR0 layout */
#define I915_GEN9_MMIO_SIZE         0x00800000ULL /* 8MB MMIO registers */
#define I915_GEN9_GGTT_OFFSET       0x00800000ULL /* 8MB GGTT table (1M * 8B = 4GB VA) */
#define I915_GEN9_GGTT_MAX_ENTRIES  (0x00800000ULL / 8ULL)

/* Forcewake registers (Gen9+) */
#define I915_FORCEWAKE_RENDER_GEN9      0x0A278U
#define I915_FORCEWAKE_ACK_RENDER_GEN9  0x00D84U
#define I915_FORCEWAKE_BLITTER_GEN9     0x0A188U
#define I915_FORCEWAKE_ACK_BLITTER_GEN9 0x130044U
#define I915_FORCEWAKE_MEDIA_GEN9       0x0A270U
#define I915_FORCEWAKE_ACK_MEDIA_GEN9   0x00D88U

/* Engine register bases */
#define I915_RCS_BASE               0x02000U
#define I915_BCS_BASE               0x22000U

/* Common ring / execlist offsets relative to engine base */
#define I915_RING_TAIL              0x0030U
#define I915_RING_HEAD              0x0034U
#define I915_RING_START             0x0038U
#define I915_RING_CTL               0x003CU
#define I915_RING_MODE              0x029CU

/* Display Pipe A read-only probe registers */
#define I915_PIPECONF_A             0x70008U
#define I915_PLANE_SURF_1_A         0x7019CU

/* PCI config space offset for GMCH graphics control (stolen size) */
#define I915_MGGC_REG               0x50U

/* GGTT PTE flags (Gen8/9+) */
#define I915_GGTT_PTE_PRESENT       0x01ULL

/* Safe GGTT window inside BAR2/GMADR (default 128MB offset, well above GOP framebuffer) */
#define I915_KBL_SCRATCH_VA         0x08000000ULL
// [비트] 주소를 4096(2의 12제곱)으로 나누어 GGTT의 칸 번호를 얻는다
#define I915_KBL_SCRATCH_PTE_IDX    (I915_KBL_SCRATCH_VA >> 12)

/* Stage 2: BCS (Blitter) ring / HWS / staging aperture GGTT window */
#define I915_KBL_BCS_RING_VA        0x08100000ULL
#define I915_KBL_BCS_HWS_VA         0x08102000ULL
#define I915_KBL_BCS_SURF_VA        0x08110000ULL
#define I915_KBL_BCS_STAGE_VA       0x09000000ULL /* 16MB dynamic staging window (0x09000..0x09FFF) */
#define I915_KBL_BCS_STAGE_MAX_PGS  4096U
#define I915_KBL_RING_HWS_PGA       0x0080U
#define I915_KBL_RING_MI_MODE       0x009CU
#define I915_KBL_GFX_MODE           0x029CU
#define I915_KBL_EXECLIST_STATUS    0x0234U
#define I915_KBL_RING_INSTPM        0x00C0U
#define I915_KBL_RING_ACTHD         0x0074U
// [비트] 비트 하나씩을 쓰는 표시. |로 합쳐 함께 쓰고 &로 하나씩 확인한다
#define I915_KBL_MI_MODE_STOP_RING  (1U << 8)
#define I915_KBL_MI_MODE_IDLE       (1U << 9)

/* Gen9 MI / Blitter opcodes */
#define I915_MI_NOOP                0x00000000U
// [비트] 비트 26, 24가 1인 값
#define I915_MI_BATCH_BUFFER_END    (0x0AU << 23)
// [비트] 비트 28, 25, 24, 1이 1인 값
#define I915_MI_FLUSH_DW            ((0x26U << 23) | 2U)
// [비트] 비트 하나씩을 쓰는 표시. |로 합쳐 함께 쓰고 &로 하나씩 확인한다
#define I915_MI_FLUSH_DW_POST_IMM   (1U << 14)
#define I915_MI_FLUSH_DW_USE_GGTT   (1U << 2)
// [비트] 그리기 명령의 첫 값: 비트 31~29 = 2(복사 엔진), 비트 28~22 = 명령 번호, 아래 비트 = 명령의 길이(칸 수 - 2)
#define I915_XY_COLOR_BLT_CMD       ((0x2U << 29) | (0x50U << 22) | 5U)
#define I915_XY_SRC_COPY_BLT_CMD    ((0x2U << 29) | (0x53U << 22) | 8U)
#define I915_BLT_WRITE_ALPHA        (1U << 21)
#define I915_BLT_WRITE_RGB          (1U << 20)

/* Stage 3: RCS (Render) GGTT window */
#define I915_KBL_RCS_RING_VA        0x08200000ULL
#define I915_KBL_RCS_HWS_VA         0x08202000ULL
#define I915_KBL_RCS_BATCH_VA       0x08210000ULL
#define I915_KBL_RCS_VB_VA          0x08220000ULL
#define I915_KBL_RCS_STATE_VA       0x08230000ULL
#define I915_KBL_RCS_RT_VA          0x08240000ULL

/* Gen9 MI indirect batch opcode (bit 8 = 0 selects GGTT, bit 8 = 1 selects PPGTT!) */
// [비트] 비트 28, 27, 23, 0이 1인 값
#define I915_MI_BATCH_BUFFER_START  ((0x31U << 23) | 1U) /* GGTT, 3 DWORDs */

/* Gen9 3D state opcodes */
#define I915_CMD_PIPELINE_SELECT_3D     0x69040000U
#define I915_CMD_STATE_BASE_ADDR        0x61010011U /* 19 DWORDs */
#define I915_CMD_3DSTATE_VF_STATS       0x780B0001U /* 1 DWORD (Enable=1) */
#define I915_CMD_3DSTATE_VF             0x780C0000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_MULTISAMPLE    0x780D0000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_SCISSOR_PTRS   0x780F0000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_SAMPLE_MASK    0x78180000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_SBE            0x781F0004U /* 6 DWORDs (Gen9) */
#define I915_CMD_3DSTATE_VP_CC_PTRS     0x78230000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_BLEND_PTRS     0x78240000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_BT_PS_PTRS     0x782A0000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_VERTEX_ELEMS_2 0x78090003U /* 5 DWORDs (2 VEs) */
#define I915_CMD_3DSTATE_URB_VS         0x78300000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_URB_HS         0x78310000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_URB_DS         0x78320000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_URB_GS         0x78330000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_VF_INSTANCING  0x78490001U /* 3 DWORDs */
#define I915_CMD_3DSTATE_VF_SGVS        0x784A0000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_PUSH_VS        0x79120000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_PUSH_HS        0x79130000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_PUSH_DS        0x79140000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_PUSH_GS        0x79150000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_PUSH_PS        0x79160000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_VERTEX_BUFFERS 0x78080003U /* 5 DWORDs (1 VB) */
#define I915_CMD_3DSTATE_VERTEX_ELEMS   0x78090001U /* 3 DWORDs (1 VE) */
#define I915_CMD_3DSTATE_VS             0x78100007U /* 9 DWORDs */
#define I915_CMD_3DSTATE_GS             0x78110008U /* 10 DWORDs */
#define I915_CMD_3DSTATE_CLIP           0x78120002U /* 4 DWORDs */
#define I915_CMD_3DSTATE_SF             0x78130002U /* 4 DWORDs */
#define I915_CMD_3DSTATE_WM             0x78140000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_HS             0x781B0007U /* 9 DWORDs */
#define I915_CMD_3DSTATE_TE             0x781C0002U /* 4 DWORDs */
#define I915_CMD_3DSTATE_DS             0x781D0009U /* 11 DWORDs */
#define I915_CMD_3DSTATE_STREAMOUT      0x781E0003U /* 5 DWORDs */
#define I915_CMD_3DSTATE_PS             0x7820000AU /* 12 DWORDs */
#define I915_CMD_3DSTATE_VF_TOPOLOGY    0x784B0000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_PS_BLEND       0x784D0000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_WM_DS          0x784E0002U /* 4 DWORDs */
#define I915_CMD_3DSTATE_PS_EXTRA       0x784F0000U /* 2 DWORDs */
#define I915_CMD_3DSTATE_RASTER         0x78500003U /* 5 DWORDs */
#define I915_CMD_3DSTATE_DRAW_RECT      0x79000002U /* 4 DWORDs */
#define I915_CMD_3DPRIMITIVE            0x7B000005U /* 7 DWORDs */
#define I915_CMD_PIPE_CONTROL           0x7A000004U /* 6 DWORDs */
// [비트] 비트 하나씩을 쓰는 표시. |로 합쳐 함께 쓰고 &로 하나씩 확인한다
#define I915_PIPE_CONTROL_CS_STALL  (1U << 20)
#define I915_PIPE_CONTROL_QW_WRITE  (1U << 14)
#define I915_PIPE_CONTROL_USE_GGTT  (1U << 24)

typedef struct {
    BOOL     detected;
    BOOL     initialized;
    BOOL     fwRenderOk;
    BOOL     fwBlitterOk;
    BOOL     ggttProbeOk;

    WORD     vendorId;
    WORD     deviceId;
    BYTE     revId;
    BYTE     bus;
    BYTE     device;
    BYTE     func;
    BYTE     irq;

    QWORD    bar0Phys;     /* GTTMMADR (MMIO + GGTT) */
    QWORD    bar0Size;
    QWORD    bar2Phys;     /* GMADR (Aperture) */
    QWORD    bar2Size;
    volatile BYTE* mmio;   /* BAR0 + 0x000000 */
    volatile QWORD* ggtt;  /* BAR0 + 0x800000 */
    DWORD    ggttEntries;

    DWORD    gmchCtrl;
    DWORD    bcsHead, bcsTail, bcsCtl, bcsMode;
    DWORD    rcsHead, rcsTail, rcsCtl, rcsMode;
    DWORD    pipeConfA;
    DWORD    planeSurfA;
    QWORD    ggttEntry0;
    QWORD    ggttScratchOrig;
    QWORD    ggttScratchReadback;

    /* Stage 2: BCS Blitter state */
    BOOL     bcsReady;
    BOOL     bcsExeclistMode;
    BOOL     bcsFenceOk;
    BOOL     bcsColorBlitOk;
    BOOL     bcsCopyBlitOk;
    DWORD    bcsSeqno;
    DWORD    bcsLastCompleted;
    DWORD*   bcsRingCpu;
    QWORD    bcsRingPhys;
    DWORD*   bcsHwsCpu;
    QWORD    bcsHwsPhys;
    DWORD*   bcsSurfCpu;
    QWORD    bcsSurfPhys;
    DWORD    bcsRingTail;

    /* Stage 3: RCS 3D pipeline state */
    BOOL     rcsReady;
    BOOL     rcsFenceOk;
    BOOL     rcsBatchExecOk;
    BOOL     rcs3dPrimOk;
    BOOL     rcsEuShaderOk;
    DWORD    rcsRtPixel;
    DWORD    rcsLastCompleted;
    DWORD    rcsBatchDwords;
    DWORD*   rcsRingCpu;
    QWORD    rcsRingPhys;
    DWORD*   rcsHwsCpu;
    QWORD    rcsHwsPhys;
    DWORD*   rcsBatchCpu;
    QWORD    rcsBatchPhys;
    DWORD*   rcsVbCpu;
    QWORD    rcsVbPhys;
    DWORD*   rcsRtCpu;
    DWORD    rcsRingTail;

    /* Stage 4: API bridge flags */
    BOOL     apiReady;
    DWORD    capsFlags;
} I915_KBL_STATE;

// [비트] 비트 하나씩을 쓰는 표시. |로 합쳐 함께 쓰고 &로 하나씩 확인한다
#define I915_CAP_MMIO_OK            (1U << 0)
#define I915_CAP_GGTT_OK            (1U << 1)
#define I915_CAP_BCS_2D_READY       (1U << 2)
#define I915_CAP_BCS_HW_VERIFIED    (1U << 3)
#define I915_CAP_RCS_3D_BATCH_READY (1U << 4)
#define I915_CAP_API_READY          (1U << 5)
#define I915_CAP_RCS_HW_VERIFIED    (1U << 6)
#define I915_CAP_BCS_COPY_VERIFIED  (1U << 7)

typedef struct {
    WORD  vendorId;
    WORD  deviceId;
    BYTE  revId;
    BYTE  reserved;
    DWORD capsFlags;
    DWORD bcsLastSeqno;
    DWORD rcsBatchDwords;
    QWORD bar0Phys;
    QWORD bar2Phys;
} I915_KBL_CAPS;

/* Stage 1 */
BOOL I915_KBL_Init(void);
BOOL I915_KBL_IsReady(void);
const I915_KBL_STATE* I915_KBL_GetState(void);
I915_KBL_STATE* I915_KBL_GetMutableState(void);
DWORD I915_KBL_Read32(DWORD reg);
void  I915_KBL_Write32(DWORD reg, DWORD val);
BOOL  I915_KBL_ForcewakeGet(DWORD fwReg, DWORD ackReg, BOOL enable);
void  I915_KBL_GGTTWrite(DWORD pteIndex, QWORD physAddr, QWORD flags);
QWORD I915_KBL_GGTTRead(DWORD pteIndex);

/* Stage 2: BCS Blitter ring & 2D commands */
BOOL I915_KBL_BCS_Init(void);
BOOL I915_KBL_BCS_SubmitFlushFence(DWORD seqno, DWORD* outObserved);
BOOL I915_KBL_BCS_HwFill32(QWORD dstGgtt, DWORD pitchBytes,
                           WORD x1, WORD y1, WORD x2, WORD y2, DWORD color);
BOOL I915_KBL_BCS_HwCopy32(QWORD dstGgtt, DWORD dstPitch, WORD dx, WORD dy,
                           QWORD srcGgtt, DWORD srcPitch, WORD sx, WORD sy,
                           WORD w, WORD h);
BOOL I915_KBL_BCS_EncodeColorBlt(DWORD* outCmds, int maxDwords,
                                 QWORD dstGgtt, DWORD dstPitch,
                                 WORD x1, WORD y1, WORD x2, WORD y2, DWORD color);
BOOL I915_KBL_BCS_EncodeSrcCopyBlt(DWORD* outCmds, int maxDwords,
                                   QWORD dstGgtt, DWORD dstPitch, WORD dx, WORD dy,
                                   QWORD srcGgtt, DWORD srcPitch, WORD sx, WORD sy,
                                   WORD w, WORD h);

/* Stage 3: RCS 3D pipeline builder */
BOOL I915_KBL_RCS_Init(void);
int  I915_KBL_RCS_BuildInitBatch(DWORD* outBuf, int maxDwords,
                                 QWORD vbGgtt, DWORD vertexCount,
                                 QWORD fenceGgtt, DWORD fenceSeqno);
const DWORD* I915_KBL_RCS_GetRenderTarget(void);

/* Stage 4: GPU API bridge */
BOOL I915_KBL_API_Init(void);
void I915_KBL_API_GetCaps(I915_KBL_CAPS* outCaps);
BOOL I915_KBL_API_CanUseHwBlit(void);
BOOL I915_KBL_API_FillRect32(DWORD* cpuBuf, DWORD pitchBytes,
                             WORD x, WORD y, WORD w, WORD h, DWORD color);
BOOL I915_KBL_API_CopyRect32(DWORD* dstBuf, DWORD dstPitchBytes, WORD dx, WORD dy,
                             const DWORD* srcBuf, DWORD srcPitchBytes, WORD sx, WORD sy,
                             WORD w, WORD h);

/* Stage 5: programs that draw with the graphics unit. owner: the program */
int   I915_App_Open(void* owner);                               /* 1: usable */
DWORD I915_App_Alloc(void* owner, DWORD bytes, DWORD* va);      /* address for the processor, 0: failed */
BOOL  I915_App_Free(void* owner, DWORD addr);
int   I915_App_Run(void* owner, DWORD va, DWORD ms);            /* 0: finished, 1: not possible, 2: hang, off until the next start of the computer */
void  I915_App_Close(void* owner);

#endif /* _I915_KBL_H_ */
