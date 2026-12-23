#ifndef _AMD_SI_H_
#define _AMD_SI_H_

#include "../Types.h"

#define AMD_VENDOR_ID               0x1002U
#define AMD_DEVID_PITCAIRN_PRO      0x6819U /* AMD Radeon HD 7850 (GCN 1.0 / Southern Islands) */

/* Southern Islands / Pitcairn read-only MMIO probe registers (byte offsets) */
#define AMD_SI_SRBM_STATUS          0x0E50U
#define AMD_SI_HDP_NONSURFACE_BASE  0x2C04U
#define AMD_SI_CONFIG_MEMSIZE       0x5428U /* Total VRAM in MB */
#define AMD_SI_GRBM_STATUS          0x8010U /* Bit 31: GUI_ACTIVE */
#define AMD_SI_CP_ME_CNTL           0x86D8U /* CP Micro-Engine control/halt */
#define AMD_SI_CC_RB_BACKEND_DIS    0x98F4U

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
} AMD_SI_STATE;

BOOL AMD_SI_Init(void);
BOOL AMD_SI_IsReady(void);
const AMD_SI_STATE* AMD_SI_GetState(void);
DWORD AMD_SI_Read32(DWORD reg);

#endif /* _AMD_SI_H_ */
