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

/* Safe scratch GGTT window (at 256MB GPU VA, well above UEFI GOP framebuffer) */
#define I915_KBL_SCRATCH_VA         0x10000000ULL
#define I915_KBL_SCRATCH_PTE_IDX    (I915_KBL_SCRATCH_VA >> 12)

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
} I915_KBL_STATE;

BOOL I915_KBL_Init(void);
BOOL I915_KBL_IsReady(void);
const I915_KBL_STATE* I915_KBL_GetState(void);
DWORD I915_KBL_Read32(DWORD reg);
void  I915_KBL_Write32(DWORD reg, DWORD val);
BOOL  I915_KBL_ForcewakeGet(DWORD fwReg, DWORD ackReg, BOOL enable);
void  I915_KBL_GGTTWrite(DWORD pteIndex, QWORD physAddr, QWORD flags);
QWORD I915_KBL_GGTTRead(DWORD pteIndex);

#endif /* _I915_KBL_H_ */
