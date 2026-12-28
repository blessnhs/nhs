/*
 * AMD Radeon HD 7850 (VEN_1002&DEV_6819, Pitcairn PRO / GCN 1.0 / Southern Islands)
 * Stage 1 Driver: safe read-only PCI detection, BAR mapping, and MMIO status probe.
 */
#include "amd_si.h"
#include "../PCI.h"
#include "../Utility.h"
#include "../DebugLog.h"

static AMD_SI_STATE gs_amdSi;

DWORD AMD_SI_Read32(DWORD reg)
{
    if (!gs_amdSi.mmio || (QWORD)reg + 4ULL > gs_amdSi.mmioSize)
        return 0;
    return *(volatile DWORD*)(gs_amdSi.mmio + reg);
}

void AMD_SI_Write32(DWORD reg, DWORD value)
{
    if (!gs_amdSi.mmio || (QWORD)reg + 4ULL > gs_amdSi.mmioSize)
        return;
    *(volatile DWORD*)(gs_amdSi.mmio + reg) = value;
}

BOOL AMD_SI_IsReady(void)
{
    return gs_amdSi.initialized;
}

const AMD_SI_STATE* AMD_SI_GetState(void)
{
    return &gs_amdSi;
}

AMD_SI_STATE* AMD_SI_GetMutableState(void)
{
    return &gs_amdSi;
}

BOOL AMD_SI_Init(void)
{
    memset(&gs_amdSi, 0, sizeof(gs_amdSi));

    pciDev_t* dev = pcidev_find(AMD_VENDOR_ID, AMD_DEVID_PITCAIRN_PRO);
    if (!dev)
        return FALSE;

    gs_amdSi.detected = TRUE;
    gs_amdSi.vendorId = dev->vendorID;
    gs_amdSi.deviceId = dev->deviceID;
    gs_amdSi.revId    = dev->revID;
    gs_amdSi.bus      = dev->bus;
    gs_amdSi.device   = dev->device;
    gs_amdSi.func     = dev->func;
    gs_amdSi.irq      = dev->irq;

    /* Preserve existing PCI command bits and ensure MMIO decoding is enabled */
    WORD cmd = (WORD)pci_configRead(dev, PCI_COMMAND, 2);
    cmd |= (WORD)PCI_CMD_MMIO;
    pci_configWrite_word(dev, PCI_COMMAND, cmd);

    QWORD b0 = (QWORD)dev->bar[0].baseAddress;
    QWORD s0 = (QWORD)dev->bar[0].memorySize;
    QWORD b2 = (QWORD)dev->bar[2].baseAddress;
    QWORD s2 = (QWORD)dev->bar[2].memorySize;
    QWORD b5 = (QWORD)dev->bar[5].baseAddress;
    QWORD s5 = (QWORD)dev->bar[5].memorySize;

    gs_amdSi.vramPhys = b0;
    gs_amdSi.vramSize = s0;

    /* On Southern Islands, MMIO register aperture is BAR2 (256KB) or BAR5 if BAR2 is unused */
    if (b2 != 0 && s2 >= 0x10000ULL && s2 <= 0x100000ULL)
    {
        gs_amdSi.mmioPhys = b2;
        gs_amdSi.mmioSize = s2;
    }
    else if (b5 != 0 && s5 >= 0x10000ULL && s5 <= 0x100000ULL)
    {
        gs_amdSi.mmioPhys = b5;
        gs_amdSi.mmioSize = s5;
    }

    DebugLog_Write("AMDSI", "FOUND 1002:6819 rev=0x%X bdf=%d:%d.%d irq=%u cmd=0x%X",
                   (DWORD)gs_amdSi.revId, (int)gs_amdSi.bus, (int)gs_amdSi.device,
                   (int)gs_amdSi.func, (DWORD)gs_amdSi.irq, (DWORD)cmd);
    DebugLog_Write("AMDSI", "BAR0(VRAM)=0x%Q sz=0x%Q BAR2=0x%Q sz=0x%Q BAR5=0x%Q sz=0x%Q",
                   b0, s0, b2, s2, b5, s5);

    if (gs_amdSi.mmioPhys == 0 || gs_amdSi.mmioSize < 0x10000ULL)
    {
        DebugLog_Write("AMDSI", "MMIO BAR not found or too small; skipping register probe");
        return FALSE;
    }

    pci_mapMMIO((uintptr_t)gs_amdSi.mmioPhys, (size_t)gs_amdSi.mmioSize);
    gs_amdSi.mmio = (volatile BYTE*)(uintptr_t)gs_amdSi.mmioPhys;

    /* Safe read-only register probe (no writes, no resets, no ring activation) */
    gs_amdSi.configMemSizeMb   = AMD_SI_Read32(AMD_SI_CONFIG_MEMSIZE);
    gs_amdSi.grbmStatus        = AMD_SI_Read32(AMD_SI_GRBM_STATUS);
    gs_amdSi.srbmStatus        = AMD_SI_Read32(AMD_SI_SRBM_STATUS);
    gs_amdSi.cpMeCntl          = AMD_SI_Read32(AMD_SI_CP_ME_CNTL);
    gs_amdSi.rbBackendDisable  = AMD_SI_Read32(AMD_SI_CC_RB_BACKEND_DIS);
    gs_amdSi.hdpNonSurfaceBase = AMD_SI_Read32(AMD_SI_HDP_NONSURFACE_BASE);

    gs_amdSi.initialized = (gs_amdSi.grbmStatus != 0xFFFFFFFFU);

    DebugLog_Write("AMDSI", "VRAM=%uMB GRBM=0x%X SRBM=0x%X CP_ME=0x%X RB_DIS=0x%X HDP=0x%X ok=%d",
                   gs_amdSi.configMemSizeMb, gs_amdSi.grbmStatus, gs_amdSi.srbmStatus,
                   gs_amdSi.cpMeCntl, gs_amdSi.rbBackendDisable, gs_amdSi.hdpNonSurfaceBase,
                   (int)gs_amdSi.initialized);
    return gs_amdSi.initialized;
}
