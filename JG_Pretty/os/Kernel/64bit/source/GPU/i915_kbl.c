/*
 * Intel UHD Graphics 620 (VEN_8086&DEV_5917, Kaby Lake-R / Gen9.5 GT2)
 * Stage 1 Driver: PCI detection, BAR0/BAR2 mapping, Forcewake handshake,
 * read-only engine/display probe, and GGTT PTE read/write verification.
 */
#include "i915_kbl.h"
#include "../PCI.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../DebugLog.h"

static I915_KBL_STATE gs_i915;

static inline void i915_pause(void)
{
    __asm__ __volatile__("pause" ::: "memory");
}

DWORD I915_KBL_Read32(DWORD reg)
{
    if (!gs_i915.mmio || reg >= I915_GEN9_MMIO_SIZE)
        return 0;
    return *(volatile DWORD*)(gs_i915.mmio + reg);
}

void I915_KBL_Write32(DWORD reg, DWORD val)
{
    if (!gs_i915.mmio || reg >= I915_GEN9_MMIO_SIZE)
        return;
    *(volatile DWORD*)(gs_i915.mmio + reg) = val;
}

BOOL I915_KBL_ForcewakeGet(DWORD fwReg, DWORD ackReg, BOOL enable)
{
    if (!gs_i915.mmio) return FALSE;
    DWORD req = enable ? 0x00010001U : 0x00010000U;
    I915_KBL_Write32(fwReg, req);
    /* Posting read ensures MMIO write reaches the GPU before polling ACK */
    (void)I915_KBL_Read32(fwReg);

    for (DWORD i = 0; i < 100000U; i++)
    {
        DWORD ack = I915_KBL_Read32(ackReg);
        if (enable ? ((ack & 1U) != 0U) : ((ack & 1U) == 0U))
            return TRUE;
        i915_pause();
    }
    return FALSE;
}

void I915_KBL_GGTTWrite(DWORD pteIndex, QWORD physAddr, QWORD flags)
{
    if (!gs_i915.ggtt || pteIndex >= gs_i915.ggttEntries)
        return;
    gs_i915.ggtt[pteIndex] = (physAddr & 0x000FFFFFFFFFF000ULL) | flags;
    /* Posting read to flush write-combined/MMIO posted write */
    (void)gs_i915.ggtt[pteIndex];
}

QWORD I915_KBL_GGTTRead(DWORD pteIndex)
{
    if (!gs_i915.ggtt || pteIndex >= gs_i915.ggttEntries)
        return 0;
    return gs_i915.ggtt[pteIndex];
}

BOOL I915_KBL_IsReady(void)
{
    return gs_i915.initialized;
}

const I915_KBL_STATE* I915_KBL_GetState(void)
{
    return &gs_i915;
}

I915_KBL_STATE* I915_KBL_GetMutableState(void)
{
    return &gs_i915;
}

BOOL I915_KBL_Init(void)
{
    MemSet(&gs_i915, 0, sizeof(gs_i915));

    /* Find exact target GPU: Intel UHD Graphics 620 (Kaby Lake-R, 8086:5917) */
    pciDev_t* dev = pcidev_find(I915_VENDOR_INTEL, I915_DEVID_KBL_UHD620);
    if (!dev)
    {
        /* Log any other PCI display controller (class 0x03) for reference */
        for (element* el = pci_devices.head; el != NULL; el = el->next)
        {
            pciDev_t* d = (pciDev_t*)el->data;
            if (d && d->classID == 0x03)
            {
                DebugLog_Write("I915", "TARGET 8086:5917 not found; other GPU %X:%X sub=%X bdf=%d:%d.%d bar0=0x%Q",
                               (DWORD)d->vendorID, (DWORD)d->deviceID, (DWORD)d->subclassID,
                               (int)d->bus, (int)d->device, (int)d->func, (QWORD)d->bar[0].baseAddress);
            }
        }
        return FALSE;
    }

    gs_i915.detected = TRUE;
    gs_i915.vendorId = dev->vendorID;
    gs_i915.deviceId = dev->deviceID;
    gs_i915.revId    = dev->revID;
    gs_i915.bus      = dev->bus;
    gs_i915.device   = dev->device;
    gs_i915.func     = dev->func;
    gs_i915.irq      = dev->irq;

    /* Enable MMIO decoding + Bus Master DMA while preserving existing command bits */
    WORD cmd = (WORD)pci_configRead(dev, PCI_COMMAND, 2);
    cmd |= (WORD)(PCI_CMD_MMIO | PCI_CMD_BUSMASTER);
    pci_configWrite_word(dev, PCI_COMMAND, cmd);

    gs_i915.gmchCtrl = pci_configRead(dev, I915_MGGC_REG, 2);
    gs_i915.bar0Phys = (QWORD)dev->bar[0].baseAddress;
    gs_i915.bar0Size = (QWORD)dev->bar[0].memorySize;
    gs_i915.bar2Phys = (QWORD)dev->bar[2].baseAddress;
    gs_i915.bar2Size = (QWORD)dev->bar[2].memorySize;

    DebugLog_Write("I915", "FOUND 8086:5917 rev=0x%X bdf=%d:%d.%d irq=%d cmd=0x%X gmch=0x%X",
                   (DWORD)gs_i915.revId, (int)gs_i915.bus, (int)gs_i915.device, (int)gs_i915.func,
                   (int)gs_i915.irq, (DWORD)cmd, gs_i915.gmchCtrl);
    DebugLog_Write("I915", "BAR0(GTTMMADR)=0x%Q sz=0x%Q BAR2(GMADR)=0x%Q sz=0x%Q",
                   gs_i915.bar0Phys, gs_i915.bar0Size, gs_i915.bar2Phys, gs_i915.bar2Size);

    if (gs_i915.bar0Phys == 0 || dev->bar[0].memoryType != PCI_MMIO)
    {
        DebugLog_Write("I915", "ERR: BAR0 invalid");
        return FALSE;
    }

    /* Map BAR0 (16MB: 8MB MMIO + 8MB GGTT) */
    if (gs_i915.bar0Size < 0x01000000ULL)
        gs_i915.bar0Size = 0x01000000ULL;
    pci_mapMMIO((uintptr_t)gs_i915.bar0Phys, (size_t)gs_i915.bar0Size);
    gs_i915.mmio = (volatile BYTE*)(uintptr_t)gs_i915.bar0Phys;
    gs_i915.ggtt = (volatile QWORD*)(uintptr_t)(gs_i915.bar0Phys + I915_GEN9_GGTT_OFFSET);
    gs_i915.ggttEntries = (DWORD)I915_GEN9_GGTT_MAX_ENTRIES;

    /* Stage 1 safe Forcewake handshake on Render & Blitter domains */
    gs_i915.fwRenderOk  = I915_KBL_ForcewakeGet(I915_FORCEWAKE_RENDER_GEN9, I915_FORCEWAKE_ACK_RENDER_GEN9, TRUE);
    gs_i915.fwBlitterOk = I915_KBL_ForcewakeGet(I915_FORCEWAKE_BLITTER_GEN9, I915_FORCEWAKE_ACK_BLITTER_GEN9, TRUE);

    /* Read-only engine & display state snapshot */
    gs_i915.bcsHead    = I915_KBL_Read32(I915_BCS_BASE + I915_RING_HEAD);
    gs_i915.bcsTail    = I915_KBL_Read32(I915_BCS_BASE + I915_RING_TAIL);
    gs_i915.bcsCtl     = I915_KBL_Read32(I915_BCS_BASE + I915_RING_CTL);
    gs_i915.bcsMode    = I915_KBL_Read32(I915_BCS_BASE + I915_RING_MODE);

    gs_i915.rcsHead    = I915_KBL_Read32(I915_RCS_BASE + I915_RING_HEAD);
    gs_i915.rcsTail    = I915_KBL_Read32(I915_RCS_BASE + I915_RING_TAIL);
    gs_i915.rcsCtl     = I915_KBL_Read32(I915_RCS_BASE + I915_RING_CTL);
    gs_i915.rcsMode    = I915_KBL_Read32(I915_RCS_BASE + I915_RING_MODE);

    gs_i915.pipeConfA  = I915_KBL_Read32(I915_PIPECONF_A);
    gs_i915.planeSurfA = I915_KBL_Read32(I915_PLANE_SURF_1_A);

    /* Safe non-destructive GGTT read/write/restore test at scratch VA (256MB) */
    gs_i915.ggttEntry0 = I915_KBL_GGTTRead(0);
    gs_i915.ggttScratchOrig = I915_KBL_GGTTRead((DWORD)I915_KBL_SCRATCH_PTE_IDX);
    void* scratchRaw = AllocateMemory(4096 + 4096);
    if (scratchRaw)
    {
        QWORD scratchPhys = (((QWORD)(uintptr_t)scratchRaw) + 4095ULL) & ~4095ULL;
        MemSet((void*)(uintptr_t)scratchPhys, 0, 4096);
        I915_KBL_GGTTWrite((DWORD)I915_KBL_SCRATCH_PTE_IDX, scratchPhys, I915_GGTT_PTE_PRESENT);
        gs_i915.ggttScratchReadback = I915_KBL_GGTTRead((DWORD)I915_KBL_SCRATCH_PTE_IDX);
        gs_i915.ggttProbeOk = ((gs_i915.ggttScratchReadback & 0x000FFFFFFFFFF001ULL) ==
                               (scratchPhys | I915_GGTT_PTE_PRESENT));
        /* Restore original scratch PTE cleanly in Stage 1 */
        gs_i915.ggtt[I915_KBL_SCRATCH_PTE_IDX] = gs_i915.ggttScratchOrig;
        (void)gs_i915.ggtt[I915_KBL_SCRATCH_PTE_IDX];
        FreeMemory(scratchRaw);
    }

    /* Release forcewake so GPU returns to normal power state until Stage 2 */
    if (gs_i915.fwBlitterOk)
        I915_KBL_ForcewakeGet(I915_FORCEWAKE_BLITTER_GEN9, I915_FORCEWAKE_ACK_BLITTER_GEN9, FALSE);
    if (gs_i915.fwRenderOk)
        I915_KBL_ForcewakeGet(I915_FORCEWAKE_RENDER_GEN9, I915_FORCEWAKE_ACK_RENDER_GEN9, FALSE);

    gs_i915.initialized = TRUE;

    DebugLog_Write("I915", "FW rcs=%d bcs=%d PIPE_A=0x%X SURF_A=0x%X",
                   (int)gs_i915.fwRenderOk, (int)gs_i915.fwBlitterOk,
                   gs_i915.pipeConfA, gs_i915.planeSurfA);
    DebugLog_Write("I915", "BCS head=0x%X tail=0x%X ctl=0x%X mode=0x%X",
                   gs_i915.bcsHead, gs_i915.bcsTail, gs_i915.bcsCtl, gs_i915.bcsMode);
    DebugLog_Write("I915", "RCS head=0x%X tail=0x%X ctl=0x%X mode=0x%X",
                   gs_i915.rcsHead, gs_i915.rcsTail, gs_i915.rcsCtl, gs_i915.rcsMode);
    DebugLog_Write("I915", "GGTT[0]=0x%Q scratchOrig=0x%Q rb=0x%Q probe=%d",
                   gs_i915.ggttEntry0, gs_i915.ggttScratchOrig,
                   gs_i915.ggttScratchReadback, (int)gs_i915.ggttProbeOk);
    return TRUE;
}
