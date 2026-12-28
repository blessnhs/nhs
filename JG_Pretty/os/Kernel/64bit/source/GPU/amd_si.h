/**
 *  파일 : GPU/amd_si.h
 *
 *  전체 기능 : AMD HD 7850 드라이버의 레지스터, 명령, 상태 구조체, 함수 선언
 */
#ifndef _AMD_SI_H_
#define _AMD_SI_H_

#include "../Types.h"

#define AMD_VENDOR_ID               0x1002U
#define AMD_DEVID_PITCAIRN_PRO      0x6819U /* AMD Radeon HD 7850 (GCN 1.0 / Southern Islands) */

/* Southern Islands / Pitcairn MMIO register offsets (bytes) */
#define AMD_SI_SRBM_STATUS          0x0E50U
#define AMD_SI_HDP_NONSURFACE_BASE  0x2C04U
#define AMD_SI_CONFIG_MEMSIZE       0x5428U /* Total VRAM in MB */
#define AMD_SI_GRBM_STATUS          0x8010U /* Bit 31: GUI_ACTIVE */
#define AMD_SI_CP_ME_CNTL           0x86D8U /* CP Micro-Engine control/halt */
#define AMD_SI_CP_RB0_BASE          0xC100U
#define AMD_SI_CP_RB0_CNTL          0xC104U
#define AMD_SI_CP_RB0_RPTR          0x8700U
#define AMD_SI_CP_RB0_WPTR          0xC114U
#define AMD_SI_CC_RB_BACKEND_DIS    0x98F4U

/* SI Async DMA0 registers */
#define AMD_SI_DMA0_RB_CNTL         0xD000U
#define AMD_SI_DMA0_RB_BASE         0xD004U
#define AMD_SI_DMA0_RB_RPTR         0xD008U
#define AMD_SI_DMA0_RB_WPTR         0xD00CU
#define AMD_SI_DMA0_IB_CNTL         0xD024U
#define AMD_SI_DMA0_CNTL            0xD02CU
#define AMD_SI_DMA0_STATUS          0xD034U
#define AMD_SI_DMA0_SEM_INCOMPLETE  0xD044U
#define AMD_SI_DMA0_SEM_WAIT_FAIL   0xD048U

/* Memory controller, as the firmware of the card has set it */
#define AMD_SI_SRBM_STATUS2         0x0EC4U
#define AMD_SI_VM_CONTEXT0_CNTL     0x1410U
#define AMD_SI_MC_VM_FB_LOCATION    0x2024U
#define AMD_SI_MC_VM_APERTURE_LOW   0x2034U
#define AMD_SI_MC_VM_APERTURE_HIGH  0x2038U
#define AMD_SI_MC_VM_L1_TLB_CNTL    0x2064U
#define AMD_SI_HDP_MEM_FLUSH        0x5480U
#define AMD_SI_HDP_MISC_CNTL        0x2F4CU     /* bit 0: the flush also forgets what was read before */

/* SI DMA packet opcodes (top 4 bits) */
// [비트] 비트를 나누어 하나로 합친다: 비트 28부터 cmd, 비트 0부터 count
#define AMD_SI_DMA_PKT_HEADER(cmd, count) ((((DWORD)(cmd) & 0xFU) << 28) | ((DWORD)(count) & 0xFFFFFU))
#define AMD_SI_DMA_CMD_COPY         0x03U
#define AMD_SI_DMA_CMD_FENCE        0x06U
#define AMD_SI_DMA_CMD_TRAP         0x07U
#define AMD_SI_DMA_CMD_CONST_FILL   0x0DU
#define AMD_SI_DMA_CMD_NOP          0x0FU

/* SI PM4 Type-3 packet header helper */
// [비트] 명령 묶음의 첫 값: 비트 31~30 = 묶음의 종류(3형), 비트 29~16 = 뒤에 오는 값의 수 - 1, 비트 15~8 = 명령 번호
#define AMD_SI_PKT3(op, count) \
    ((3U << 30) | (((DWORD)(count) & 0x3FFFU) << 16) | (((DWORD)(op) & 0xFFU) << 8))

/* SI PM4 opcodes */
#define AMD_SI_IT_NOP               0x10U
#define AMD_SI_IT_DRAW_INDEX_AUTO   0x2DU
#define AMD_SI_IT_SURFACE_SYNC      0x43U
#define AMD_SI_IT_EVENT_WRITE_EOP   0x47U
#define AMD_SI_IT_SET_CONFIG_REG    0x68U
#define AMD_SI_IT_SET_CONTEXT_REG   0x69U
#define AMD_SI_IT_SET_SH_REG        0x76U

/* SI register bases for PM4 SET_*_REG packets */
#define AMD_SI_CONFIG_REG_BASE      0x00008000U
#define AMD_SI_CONTEXT_REG_BASE     0x00028000U
#define AMD_SI_SH_REG_BASE          0x0000B000U

/* Selected SI 3D context registers (byte offsets) */
#define AMD_SI_PA_SC_SCREEN_SCISSOR_TL  0x28030U
#define AMD_SI_PA_SC_SCREEN_SCISSOR_BR  0x28034U
#define AMD_SI_PA_SC_GENERIC_SCISSOR_TL 0x28240U
#define AMD_SI_PA_SC_GENERIC_SCISSOR_BR 0x28244U
#define AMD_SI_VGT_PRIMITIVE_TYPE       0x08958U
#define AMD_SI_CB_COLOR0_BASE           0x28C60U
#define AMD_SI_CB_COLOR0_PITCH          0x28C64U
#define AMD_SI_CB_COLOR0_SLICE          0x28C68U
#define AMD_SI_CB_COLOR0_VIEW           0x28C6CU
#define AMD_SI_CB_COLOR0_INFO           0x28C70U

/* Capability flags */
// [비트] 비트 하나씩을 쓰는 표시. |로 합쳐 함께 쓰고 &로 하나씩 확인한다
#define AMD_SI_CAP_MMIO_OK          (1U << 0)
#define AMD_SI_CAP_VRAM_DETECTED    (1U << 1)
#define AMD_SI_CAP_DMA_RING_READY   (1U << 2)
#define AMD_SI_CAP_DMA_CMD_ENCODED  (1U << 3)
#define AMD_SI_CAP_GFX_PM4_READY    (1U << 4)
#define AMD_SI_CAP_API_READY        (1U << 5)
#define AMD_SI_CAP_NEEDS_FW         (1U << 6)

typedef struct {
    BOOL           detected;
    BOOL           initialized;
    WORD           vendorId;
    WORD           deviceId;
    BYTE           revId;
    BYTE           bus;
    BYTE           device;
    BYTE           func;
    BYTE           irq;

    QWORD          vramPhys;
    QWORD          vramSize;
    QWORD          mmioPhys;
    QWORD          mmioSize;
    volatile BYTE* mmio;

    DWORD          configMemSizeMb;
    DWORD          grbmStatus;
    DWORD          srbmStatus;
    DWORD          cpMeCntl;
    DWORD          rbBackendDisable;
    DWORD          hdpNonSurfaceBase;

    /* Stage 2: Async DMA0 / ring state */
    BOOL           dmaReady;
    DWORD          dmaRbCntl;
    DWORD          dmaRbBase;
    DWORD          dmaCmdDwords;
    DWORD*         dmaRingCpu;
    QWORD          dmaRingPhys;
    DWORD*         dmaFenceCpu;
    QWORD          dmaFencePhys;

    /* Stage 3: GFX PM4 ring & batch state */
    BOOL           gfxReady;
    DWORD          cpRb0Cntl;
    DWORD          cpRb0Base;
    DWORD          gfxBatchDwords;
    DWORD*         gfxBatchCpu;
    QWORD          gfxBatchPhys;
    DWORD*         gfxRtCpu;
    QWORD          gfxRtPhys;

    /* Stage 4: API bridge state */
    BOOL           apiReady;
    DWORD          capsFlags;
} AMD_SI_STATE;

typedef struct {
    WORD  vendorId;
    WORD  deviceId;
    BYTE  revId;
    BYTE  reserved;
    DWORD capsFlags;
    DWORD vramMB;
    DWORD dmaCmdDwords;
    DWORD gfxBatchDwords;
    QWORD vramPhys;
    QWORD mmioPhys;
} AMD_SI_CAPS;

/* Stage 1 */
BOOL AMD_SI_Init(void);
BOOL AMD_SI_IsReady(void);
const AMD_SI_STATE* AMD_SI_GetState(void);
AMD_SI_STATE* AMD_SI_GetMutableState(void);
DWORD AMD_SI_Read32(DWORD reg);
void AMD_SI_Write32(DWORD reg, DWORD value);

/* Stage 2: Async DMA0 packet encoder & ring allocation */
BOOL AMD_SI_DMA_Init(void);
int  AMD_SI_DMA_EncodeConstFill(DWORD* outBuf, int maxDwords, QWORD dstAddr, DWORD byteSize, DWORD color);
int  AMD_SI_DMA_EncodeCopy(DWORD* outBuf, int maxDwords, QWORD dstAddr, QWORD srcAddr, DWORD byteSize);
int  AMD_SI_DMA_EncodeFence(DWORD* outBuf, int maxDwords, QWORD fenceAddr, DWORD seqno);

/* Stage 3: GFX PM4 Type-3 3D batch encoder */
BOOL AMD_SI_GFX_Init(void);
int  AMD_SI_GFX_BuildInitBatch(DWORD* outBuf, int maxDwords, QWORD rtAddr, DWORD width, DWORD height,
                               QWORD fenceAddr, DWORD fenceSeqno);

/* Stage 4: Unified API bridge */
BOOL AMD_SI_API_Init(void);
void AMD_SI_API_GetCaps(AMD_SI_CAPS* outCaps);
BOOL AMD_SI_API_FillRect32(DWORD* cpuBuf, DWORD pitchBytes, WORD x, WORD y, WORD w, WORD h, DWORD color);
BOOL AMD_SI_API_CopyRect32(DWORD* dstBuf, DWORD dstPitchBytes, WORD dx, WORD dy,
                           const DWORD* srcBuf, DWORD srcPitchBytes, WORD sx, WORD sy, WORD w, WORD h);

/* Stage 5: first run of the DMA engine, console command "amdtest" */
BOOL AMD_SI_RunTest(void);
BOOL AMD_SI_ShowClock(void);             /* "amdtest clock" */
void AMD_SI_TestLog(const char* what, DWORD a, DWORD b);
void AMD_SI_TestFlush(void);
volatile BYTE* AMD_SI_TestOpen(QWORD* mc);
DWORD AMD_SI_TestPeek(QWORD offset);    /* a value in the memory of the card, read through registers */
void AMD_SI_TestQuiet(int quiet);       /* 0: console and log, 1: log, 2: log, not written at once */

/* Stage 6: starts the 3D engine and draws, console command "amdtest 3d" */
BOOL AMD_SI_RunTest3D(void);
BOOL AMD_SI_3D_Start(BOOL test, BOOL speed);
void AMD_SI_3D_Stop(void);
int  AMD_SI_3D_RunBatch(DWORD va, DWORD dwords, DWORD ms);      /* 0: finished, -1: hang */
void AMD_SI_3D_Map(DWORD va, DWORD pages, QWORD phys);
DWORD AMD_SI_3D_Base(void);
BOOL AMD_SI_3D_Flag(BOOL* set);         /* NULL: has it worked on this PC? */

/* Stage 7: for programs that draw (Direct3D 9, WinApps/win32/d3d9_si.h), amd_si_app.c */
int   AMD_SI_App_Open(void* owner);                             /* 1: usable */
BOOL  AMD_SI_App_IsUser(void* owner);
DWORD AMD_SI_App_Alloc(void* owner, DWORD bytes, DWORD* va);    /* bit 31 of bytes: memory of the card, *va in units of 256 bytes */
BOOL  AMD_SI_App_Free(void* owner, DWORD addr);
int   AMD_SI_App_Run(void* owner, DWORD va, DWORD ms);          /* 0: finished, 1: not possible, 2: hang, + draw << 4 */
void  AMD_SI_App_Close(void* owner);
BOOL  AMD_SI_App_Busy(void);
void  AMD_SI_App_Allow(void);

#endif /* _AMD_SI_H_ */
