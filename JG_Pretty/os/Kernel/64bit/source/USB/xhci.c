/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss f泥큥 die Verwendung dieses Sourcecodes siehe unten
*/

#include "xhci.h"
#include "usb_hub.h"
#include "irq.h"
#include "../Utility.h"
#include "../DynamicMemory.h"
#include "../DebugLog.h"

static list_t xhci = list_init();

static void* xhci_allocAligned(size_t size, size_t align)
{
    if (align < 64) align = 64;
    uint8_t* raw = (uint8_t*)AllocateMemory(size + align);
    if (!raw) return 0;
    void* aligned = (void*)(((uintptr_t)raw + (align - 1)) & ~(uintptr_t)(align - 1));
    memset(aligned, 0, size);
    return aligned;
}

// Waits up to ms milliseconds. (WAIT_FOR_CONDITION counts PIT ticks of 0.84 us: the waits for
// the reset and the BIOS were over after a few milliseconds, the specification allows a second.)
#define XHCI_WAIT_MS(condition, ms) \
    do { for (unsigned waited_ = 0; !(condition) && waited_ < (ms); waited_++) usb_delayMs(1); } while (0)

// The xHC writes the device context with 32 or 64 byte entries; entry 0 is the slot,
// entry DCI the endpoint.
static xhci_slotContext_t* xhci_outSlot(xhci_t* x, uint8_t slotNr)
{
    return (xhci_slotContext_t*)x->devContextPtr[slotNr-1];
}

static xhci_endpointContext_t* xhci_outEndpoint(xhci_t* x, uint8_t slotNr, uint8_t DCI)
{
    return (xhci_endpointContext_t*)((uint8_t*)x->devContextPtr[slotNr-1] + DCI * x->contextSize);
}

// Physical address of the input context in the layout of this controller
static uint32_t xhci_inputContextPhys(xhci_t* x, uint8_t slotNr)
{
    if (x->contextSize == 32)
        return (uint32_t)paging_getPhysAddr(x->devInputContextPtr[slotNr-1]);
    const uint8_t* from = (const uint8_t*)x->devInputContextPtr[slotNr-1];
    uint8_t* to = x->hwInputContext[slotNr-1];
    for (unsigned i = 0; i < sizeof(xhci_InputContext_t) / 32; i++)
        memcpy(to + i * x->contextSize, from + i * 32, 32);
    return (uint32_t)paging_getPhysAddr(to);
}

static void xhci_handler(pciDev_t* device);
static void xhci_analyze(xhci_t* x);
static void xhci_start(xhci_t* x);
static void xhci_initHC(xhci_t* x);
static void xhci_resetHC(xhci_t* x);
static void xhci_startHC(xhci_t* x);
static void xhci_prepareSlotsForControlTransfers(xhci_t* x);
static void xhci_resetSlot(xhci_t* x, uint8_t slotNr);
static void xhci_portCheck(xhci_t* x);
static void xhci_detectDevice(xhci_t* x, uint8_t j);
static void xhci_detachRootDevice(xhci_t* x, uint8_t j);
static void xhci_resetSlotRings(xhci_t* x, uint8_t slotNr);
//static void xhci_showPortStatus(xhci_t* x, uint8_t j);
//static void xhci_showSlotStatus(xhci_t* x, uint8_t firstPort, uint8_t lastPort);
static void xhci_prepareEventRing(xhci_t* x);
static void xhci_showStatus(xhci_t* x);
static void xhci_deactivateLegacySupport(xhci_t* x);
static void xhci_parseEvents(xhci_t* x);
static void xhci_showCompletionCodeError(uint8_t CompletionCode);
#ifdef _XHCI_DIAGNOSIS_
static void xhci_showTRBType(uint8_t trbType);
#endif
static void xhci_ringDoorbellAndWait_HC(xhci_t* x);
static void xhci_ringDoorbell_Device(xhci_t* x, uint8_t slotNr, uint8_t target, uint16_t streamID);
static void xhci_showStates(xhci_t* x, uint8_t slotNr, uint8_t portNr);
static void showCounter(xhci_t* x, uint8_t slotNr);
static xhci_LinkTRB_t* xhci_Enable_Slot_Command(xhci_t* x);
static void xhci_Disable_Slot_Command(xhci_t* x, uint8_t slotNr);
static void xhci_Address_Device_Command(xhci_t* x, uint8_t slotNr, bool BSR);
static void xhci_Configure_Endpoint_Command(xhci_t* x, uint8_t slotNr, bool DC);

static void xhci_Configure_Endpoint_Command(xhci_t* x, uint8_t slotNr, bool DC);
static void xhci_Evaluate_Context_Command(xhci_t* x, uint8_t slotNr);
static void xhci_Reset_Device_Command(xhci_t* x, uint8_t slotNr);
static uint8_t calculateDCI(usb_endpoint_t* endpoint);


static volatile DWORD xhciDetectedControllers;
static volatile DWORD xhciLastCommandError;
static volatile DWORD xhciProbeCount, xhciSlotCount, xhciSetupCount;

void xhci_read_diagnostics(DWORD* values)
{
    values[0] = xhciDetectedControllers;
    for (int i = 1; i < 9; i++) values[i] = 0;
    values[8] = xhciLastCommandError;
    values[9] = xhciProbeCount;
    values[10] = xhciSlotCount;
    values[11] = xhciSetupCount;
    for (element* item = xhci.head; item; item = item->next)
    {
        const xhci_t* controller = item->data;
        values[1]++;
        if (!(controller->OpRegs->status & STS_HCH)) values[2]++;
        if (controller->CapRegs->hccparams1 & BIT(2)) values[3]++;
        for (unsigned i = 0; i < controller->hc.rootPortCount; i++)
        {
            uint32_t state = controller->OpRegs->PortReg[i].portsc;
            values[4]++;
            if (state & PORT_PP) values[5]++;
            if (state & PORT_CCS) values[6]++;
            if (state & PORT_PED) values[7]++;
        }
    }
}

void xhci_install(pciDev_t* PCIdev)
{
    xhciDetectedControllers++;
    element* elem = list_alloc_elem(sizeof(xhci_t), "xhci");
    xhci_t* x             = elem->data;
    x->PCIdevice          = PCIdev;
    x->PCIdevice->data    = x;
    x->CmdPending         = 0;


    // Get MMIO space
    x->bar = 0;
    uint8_t i;
    for (i = 0; i < 6 && !x->bar; i++)
    {
        x->bar = pci_aquireMemoryForMMIO(PCIdev->bar + i);
    }
    if (!x->bar)
    {
        printf("\nxHCI: No valid MMIO BAR found!");
        return;
    }

    x->CapRegs     = (xhci_CapRegs_t*)x->bar;
    x->OpRegs      = (xhci_OpRegs_t*)(x->bar + x->CapRegs->caplength);
    x->RuntimeRegs = (xhci_RuntimeRegs_t*)(x->bar + (x->CapRegs->rtsoff & ~0x1FU));
    x->DoorbellRegs = (xhci_DoorbellRegs_t*)(x->bar + (x->CapRegs->dboff & ~0x3U));

    uint8_t rootPorts = BYTE4(x->CapRegs->hcsparams1);
    if (rootPorts > MAX_HC_PORTS) rootPorts = MAX_HC_PORTS;
    hc_constructRootPorts(&x->hc, rootPorts, &USB_XHCI); // Number of Ports 24:31
    printf("\nxHCI USB 3.0 Controller Initialized (Ports=%u, MaxSlots=%u)\n",
           x->hc.rootPortCount, (uint8_t)(x->CapRegs->hcsparams1 & 0xFF));

    list_append_elem(&xhci, elem);

    xhci_analyze(x); // print data (capregs, opregs, runtime base)

//    static uint8_t numPorts = 0;
//    char str[10];
//    snprintf(str, 10, "xHCI %u", ++numPorts);

    xhci_start(x);
//    task_t* thread = create_cthread((void*)&xhci_start, str);
//    task_passStackParameter(thread, &x, sizeof(x));
//    scheduler_insertTask(thread);
}
static uint32_t xhci_portsc_preserve(uint32_t portsc)
{
    // Do not echo write-one-to-clear status or initiate another port operation.
    return portsc & ~(0x00FE0000U | PORT_PED | PORT_PR | PORT_WPR | PORT_LWS);
}

static void xhci_power_root_ports(xhci_t* x)
{
    if (!(x->CapRegs->hccparams1 & BIT(3))) return; // Port Power Control
    bool powered = false;
    for (unsigned port = 0; port < x->hc.rootPortCount; port++)
    {
        uint32_t status = x->OpRegs->PortReg[port].portsc;
        if (!(status & PORT_PP))
        {
            x->OpRegs->PortReg[port].portsc = xhci_portsc_preserve(status) | PORT_PP;
            powered = true;
        }
    }
    if (powered) usb_delayMs(100);
}

// Extended capability 2 (Supported Protocol) tells which root ports are USB 3 ports
static void xhci_findUSB3Ports(xhci_t* x)
{
    uint32_t offset = (x->CapRegs->hccparams1 >> 16) << 2;
    for (unsigned n = 0; offset && n < 64; n++)
    {
        volatile uint32_t* cap = (volatile uint32_t*)((uint8_t*)x->bar + offset);
        uint32_t head = cap[0];
        if (head == 0xFFFFFFFFU) break;
        if ((head & 0xFF) == 2)
        {
            uint32_t range = cap[2];
            unsigned first = range & 0xFF, count = (range >> 8) & 0xFF;
            DebugLog_Write("XHCI", "PROTOCOL usb%u ports=%u+%u", head >> 24, first, count);
            if ((head >> 24) >= 3)
                for (unsigned port = first; port && port < first + count && port <= MAX_HC_PORTS; port++)
                    x->portIsUSB3[port - 1] = true;
        }
        uint32_t next = (head >> 8) & 0xFF;
        offset = next ? offset + (next << 2) : 0;
    }
}

// Intel 7/8/9 series: the USB 3 connectors belong to the EHCI controller, without SuperSpeed,
// until the operating system switches them over.
static void xhci_routeIntelPorts(xhci_t* x)
{
    if (x->PCIdevice->vendorID != 0x8086) return;
    bool hasEHCI = false;
    for (element* item = pci_devices.head; item; item = item->next)
    {
        const pciDev_t* dev = item->data;
        if (dev->vendorID == 0x8086 && dev->classID == 0x0C && dev->subclassID == 0x03 && dev->interfaceID == EHCI)
            hasEHCI = true;
    }
    if (!hasEHCI) return;
    uint32_t ss = pci_configRead(x->PCIdevice, 0xDC, 4);  // USB3PRM: switchable SuperSpeed ports
    uint32_t hs = pci_configRead(x->PCIdevice, 0xD4, 4);  // XUSB2PRM: switchable USB 2 ports
    if (ss == 0xFFFFFFFFU || hs == 0xFFFFFFFFU) return;
    pci_configWrite_dword(x->PCIdevice, 0xD8, ss);        // USB3_PSSEN
    pci_configWrite_dword(x->PCIdevice, 0xD0, hs);        // XUSB2PR
    DebugLog_Write("XHCI", "INTEL_ROUTE ss=0x%X hs=0x%X", ss, hs);
    usb_delayMs(150); // the devices connect again, now to this controller
}

// The link of a USB 3 port is stuck: SS.Inactive, Compliance Mode or cold attach. The port may
// still report a connected device. Only a warm reset helps (USB 3.0 10.3.1).
static bool xhci_linkIsDead(const xhci_t* x, uint8_t j, uint32_t portsc)
{
    if (!x->portIsUSB3[j] || (portsc & PORT_PR)) return false;
    uint32_t link = (portsc >> 5) & 0xF;
    return (portsc & PORT_CAS) || link == 6 || link == 10;
}

static void xhci_warmReset(xhci_t* x, uint8_t j)
{
    volatile uint32_t* portsc = &x->OpRegs->PortReg[j].portsc;
    DebugLog_Write("XHCI", "WARM_RESET port=%u portsc=0x%X", j + 1, *portsc);
    *portsc = xhci_portsc_preserve(*portsc) | PORT_WPR;
    XHCI_WAIT_MS((*portsc & PORT_WRC) && !(*portsc & PORT_PR), 300);
    // The link needs some time to train again
    XHCI_WAIT_MS((*portsc & (PORT_CCS | PORT_PED)) == (PORT_CCS | PORT_PED), 200);
    *portsc = xhci_portsc_preserve(*portsc) | PORT_WRC | PORT_PRC | PORT_PLC | PORT_CEC | PORT_CSC;
}

// True if the root port that leads to the device has lost it
static bool xhci_isUnplugged(xhci_t* x, const usb_device_t* dev)
{
    if (dev->gone) return true;
    const hc_port_t* port = (const hc_port_t*)dev->port->data;
    for (unsigned depth = 0; port->parentHub && depth < 6; depth++)
    {
        if (port->parentHub->gone) return true;
        port = (const hc_port_t*)port->parentHub->port->data;
    }
    unsigned portNr = (unsigned)(size_t)port->data;
    if (portNr == 0 || portNr > x->hc.rootPortCount) return false;
    uint32_t portsc = x->OpRegs->PortReg[portNr - 1].portsc;
    return !(portsc & PORT_CCS) || xhci_linkIsDead(x, (uint8_t)(portNr - 1), portsc);
}

static void xhci_start(xhci_t* x)
{
  #ifdef _XHCI_DIAGNOSIS_
    textColor(HEADLINE);
    printf("Start xHC:");
    textColor(TEXT);
  #endif

    uint8_t j=0;
    for (j=0; j<MAX_HC_PORTS; j++)
        x->portsEnabled[j] = false;
    x->portsDebounced = false;
    x->CmdCounter = 0;
    x->EvtCounter = 0;

    x->contextSize = (x->CapRegs->hccparams1 & BIT(2)) ? 64 : 32;
    for (j=0; j<MAX_HC_PORTS; j++)
    {
        x->portIsUSB3[j] = false;
        x->portWarmResets[j] = 0;
        x->portWarmRetry[j] = 0;
    }

    xhci_initHC(x);
    xhci_deactivateLegacySupport(x); // 7.1 - take the controller from the BIOS before the reset
    xhci_resetHC(x);
    XHCI_WAIT_MS(!(x->OpRegs->status & STS_CNR), 1000);
    xhci_findUSB3Ports(x);
    DebugLog_Write("XHCI", "START ven=0x%X dev=0x%X hcc=0x%X ctx=%u ports=%u status=0x%X",
                   x->PCIdevice->vendorID, x->PCIdevice->deviceID, x->CapRegs->hccparams1,
                   x->contextSize, x->hc.rootPortCount, x->OpRegs->status);
    if ((x->OpRegs->status & STS_CNR) || (x->OpRegs->command & CMD_RESET))
    {
        xhciLastCommandError = 258;
        return;
    }
    xhci_startHC(x);

    if (!(x->OpRegs->status & STS_HCH)) // HC not Halted
    {
        xhci_prepareSlotsForControlTransfers(x);
        xhci_routeIntelPorts(x);
        xhci_power_root_ports(x);
        // Connect debounce for all ports together: no port may change for 100ms
        uint64_t connected = 0;
        for (unsigned waited = 0, stableMs = 0; waited < 500 && stableMs < 100; waited += 10)
        {
            usb_delayMs(10);
            uint64_t now = 0;
            for (unsigned port = 0; port < x->hc.rootPortCount && port < 64; port++)
                if (x->OpRegs->PortReg[port].portsc & PORT_CCS) now |= 1ULL << port;
            stableMs = (now == connected) ? stableMs + 10 : 0;
            connected = now;
        }
        x->portsDebounced = true;
        // Probe all root ports for USB 2.0/3.0 devices already attached at boot!
        uint8_t p;
        for (p = 0; p < x->hc.rootPortCount; p++)
        {
            uint32_t portsc = x->OpRegs->PortReg[p].portsc;
            if (portsc & PORT_CCS)
            {
                // Clear CSC without clearing PED (RW1CS bits must not be inadvertently cleared)
                x->OpRegs->PortReg[p].portsc = xhci_portsc_preserve(portsc) | PORT_CSC;
                xhci_detectDevice(x, p);
                if (!x->hc.ports.data[p]->device)
                    xhci_detectDevice(x, p); // now with a port reset: a keyboard should be there from the start
            }
        }
        x->portsDebounced = false;
    }
    else // HC Halted
    {
        printf("\nFatal Error: HCHalted set. Ports cannot be enabled.");
        xhci_showStatus(x);
    }
}

static void xhci_initHC(xhci_t* x)
{
  #ifdef _XHCI_DIAGNOSIS_
    printf("\ninitHC");
  #endif

    // prepare PCI command register
    uint16_t pciCommandRegister = pci_configRead(x->PCIdevice, PCI_COMMAND, 2);
    pci_configWrite_word(x->PCIdevice, PCI_COMMAND, pciCommandRegister | PCI_CMD_MMIO | PCI_CMD_BUSMASTER); // resets status register, sets command register
}

static void xhci_resetHC(xhci_t* x)
{
  #ifdef _XHCI_DIAGNOSIS_
    textColor(HEADLINE);
    printf("\nresetHC");
    textColor(TEXT);
  #endif

    x->OpRegs->command &= ~CMD_RUN;  // clear Run-Stop-Bit

    XHCI_WAIT_MS(x->OpRegs->status & STS_HCH, 100);

    x->OpRegs->command |= CMD_RESET; // set Reset-Bit

    usb_delayMs(1); // Intel: no register access right after the reset
    XHCI_WAIT_MS((x->OpRegs->command & CMD_RESET) == 0, 1000);
}

static void xhci_configureInterrupts(xhci_t* x)
{
    // Use legacy PCI IRQ routing compatible with JG OS IOAPIC + active event ring polling
    x->msiCapEnabled = false;
    x->irq = x->PCIdevice->irq;
    irq_installPCIHandler(x->irq, xhci_handler, x->PCIdevice);
}

static void xhci_startHC(xhci_t* x)
{
  #ifdef _XHCI_DIAGNOSIS_
    textColor(HEADLINE);
    printf("\nstartHC");
    textColor(TEXT);
  #endif

    x->OpRegs->devnotifctrl = 0x2;   // device notification control register (5.4.4)
                                     // only for debugging a value other than 0x2 (cf. note below Table 35)

    // Program MaxSlotsEn clamped to hardware MaxSlots
    uint8_t hwMaxSlots = (uint8_t)(x->CapRegs->hcsparams1 & 0xFF);
    uint8_t useSlots = (hwMaxSlots < MAX_HC_SLOTS) ? hwMaxSlots : MAX_HC_SLOTS;
    x->OpRegs->config = (x->OpRegs->config & ~0xFFU) | useSlots;

    // Program DCBAAP via 32-bit DWORD MMIO writes (QEMU xhci_oper_ops requires 4-byte accesses!)
    x->virt_deviceContextPointerArrayBase = xhci_allocAligned(sizeof(xhci_DeviceContextArray_t), 4096);
    {
        uint64_t dcbaapPhys = (uint64_t)paging_getPhysAddr(x->virt_deviceContextPointerArrayBase);
        x->OpRegs->dcbaapLo = (uint32_t)(dcbaapPhys & 0xFFFFFFFFULL);
        x->OpRegs->dcbaapHi = (uint32_t)(dcbaapPhys >> 32);
    }

    // 6.1 - Scratchpad Buffers (each buffer is 1 page = 4096 bytes, 4KB aligned — NOT 4MB!)
    uint16_t MaxScratchpadBuffers = (uint16_t)(((x->CapRegs->hcsparams2 >> 27) & 0x1F) | (((x->CapRegs->hcsparams2 >> 21) & 0x1F) << 5));
    if (MaxScratchpadBuffers > 0)
    {
        uint64_t* ScratchpadBuffersPtr = AllocateMemory(sizeof(uint64_t) * MaxScratchpadBuffers + 64);
        ScratchpadBuffersPtr = (uint64_t*)(((uintptr_t)ScratchpadBuffersPtr + 63ULL) & ~63ULL);
        uint16_t si;
        for (si = 0; si < MaxScratchpadBuffers; si++)
        {
            BYTE* rawPage = (BYTE*)AllocateMemory(4096 + 4096);
            BYTE* alignedPage = (BYTE*)(((uintptr_t)rawPage + 4095ULL) & ~4095ULL);
            memset(alignedPage, 0, 4096);
            ScratchpadBuffersPtr[si] = (uint64_t)paging_getPhysAddr(alignedPage);
        }
        x->virt_deviceContextPointerArrayBase->scratchpadBufferArrBase = (uint64_t)paging_getPhysAddr(ScratchpadBuffersPtr);
    }
    else
    {
        x->virt_deviceContextPointerArrayBase->scratchpadBufferArrBase = 0;
    }

    // Device Contexts
    uint16_t i=0;
    for (i=0; i<MAX_HC_SLOTS; i++)
    {
        // must not cross a page boundary (Table 6-1)
        x->devContextPtr[i] = xhci_allocAligned(32 * x->contextSize, 4096);
        x->virt_deviceContextPointerArrayBase->devContextPtr[i] = (uintptr_t)paging_getPhysAddr(x->devContextPtr[i]);
    }

    // Input Device Contexts
    for (i=0; i<MAX_HC_SLOTS; i++)
    {
        x->devInputContextPtr[i] = xhci_allocAligned(sizeof(xhci_InputContext_t), 4096);
        x->hwInputContext[i] = (x->contextSize == 32) ? 0 : xhci_allocAligned(33 * x->contextSize, 4096);
    }

    // Transfer Rings
    uint16_t slotNr = 0;
    for (slotNr = 0; slotNr < MAX_HC_SLOTS; slotNr++)
    {
        x->slots[slotNr] = AllocateMemory(sizeof(xhci_slot_t));
        memset(x->slots[slotNr], 0, sizeof(xhci_slot_t));

        uint16_t i=0;
        for (i=0; i<NUM_ENDPOINTS; i++)
        {
            xhci_xfer_NormalTRB_t* trb = xhci_allocAligned(256 * sizeof(xhci_xfer_NormalTRB_t), 4096);
            x->trb[slotNr][i] = trb;

            // Software uses and maintains private copies of the Enqueue and Dequeue Pointers for each Transfer Ring.
            x->slots[slotNr]->endpoints[i].virtEnqTransferRingPtr = x->slots[slotNr]->endpoints[i].virtDeqTransferRingPtr = trb;
            x->slots[slotNr]->endpoints[i].TransferRingProducerCycleState = true; // PCS
            x->slots[slotNr]->endpoints[i].TransferCounter = 0; // Reset Transfer Counter
            x->slots[slotNr]->endpoints[i].timeEvent = 0;
            x->slots[slotNr]->endpoints[i].TransferRingbase = trb;

            // LinkTRB
            xhci_LinkTRB_t* linkTrb = (xhci_LinkTRB_t*)(trb + 255);
            linkTrb->RingSegmentPtrLo = paging_getPhysAddr(trb); // segment pointer
            linkTrb->IntTarget = 0;                              // intr target
            linkTrb->TC = 1;                                     // Toggle Cycle !! 4.11.5.1 Link TRB
            linkTrb->TRBtype = TRB_TYPE_LINK;                    // ID of link TRB, cf. table 131
        }
    }

    // Command Ring
    // Define the Command Ring Dequeue Pointer by programming the Command Ring Control Register (5.4.5) with a 64-bit address pointing to the starting address of the first TRB of the Command Ring.
    x->CmdRingbase = xhci_allocAligned(256 * sizeof(xhci_LinkTRB_t), 4096);
    x->virtEnqCmdRingPtr = x->CmdRingbase;

    // LinkTRB
    x->CmdRingbase[255].RingSegmentPtrLo = paging_getPhysAddr(x->CmdRingbase); // segment pointer
    x->CmdRingbase[255].TC = 1;                                                // Toggle Cycle
    x->CmdRingbase[255].TRBtype = TRB_TYPE_LINK;                               // ID of link TRB, cf. table 131

    // Command Ring Control Register (5.4.5), "crcr" — write as two 32-bit DWORDs!
    x->CmdRingProducerCycleState = true; // PCS
    {
        uint64_t crcrPhys = ((uint64_t)paging_getPhysAddr(x->CmdRingbase)) | (uint64_t)x->CmdRingProducerCycleState;
        x->OpRegs->crcrLo = (uint32_t)(crcrPhys & 0xFFFFFFFFULL);
        x->OpRegs->crcrHi = (uint32_t)(crcrPhys >> 32);
    }

    xhci_configureInterrupts(x);
    xhci_prepareEventRing(x);

    // Write the USBCMD (5.4.1) to turn the host controller ON via setting the Run/Stop (R/S) bit to 占쏙옙占쏙옙 This operation allows the xHC to begin accepting doorbell references.
    x->OpRegs->command |= CMD_RUN; // set Run/Stop bit
    WaitUsingDirectPIT(100); //  IMPORTANT

    xhci_showStatus(x);
}


/*******************************************************************************************************
*                                                                                                      *
*                                              PORT CHANGE                                             *
*                                                                                                      *
*******************************************************************************************************/

static void xhci_detectDevice(xhci_t* x, uint8_t j)
{
    if (j >= x->hc.rootPortCount || x->portProbeAttempts[j] >= 10) return;
    if (x->portProbeAttempts[j] >= 3 && GetTickCount() < x->portProbeNext[j]) return;
    x->portProbeAttempts[j]++;
    unsigned attemptNr = x->portProbeAttempts[j];
    x->portProbeNext[j] = GetTickCount() + (attemptNr < 3 ? 0U : attemptNr < 6 ? 2000U << (attemptNr - 3) : 10000U);
    xhciProbeCount++;

    // Connect debounce (USB 2.0 7.1.7.3): the connection must be stable for 100ms
    if (!x->portsDebounced)
    {
        unsigned stableMs = 0;
        for (unsigned waited = 0; waited < 500 && stableMs < 100; waited += 10)
        {
            usb_delayMs(10);
            stableMs = (x->OpRegs->PortReg[j].portsc & PORT_CCS) ? stableMs + 10 : 0;
        }
        if (stableMs < 100) return;
        // Contact bounce up to here belongs to this attach, not to a new one
        if (x->OpRegs->PortReg[j].portsc & PORT_CSC)
            x->OpRegs->PortReg[j].portsc = xhci_portsc_preserve(x->OpRegs->PortReg[j].portsc) | PORT_CSC;
    }

    // Reset port first if not already enabled (USB 3.0 SuperSpeed ports auto-enable to PED=1!)
    // After a failed attempt always: the device may have taken its new address already and then
    // no longer answers at address 0, although the port is still enabled.
    uint32_t psc = x->OpRegs->PortReg[j].portsc;
    if (!(psc & PORT_PED) || attemptNr > 1)
    {
        x->OpRegs->PortReg[j].portsc = xhci_portsc_preserve(psc) | PORT_PRC;
        x->OpRegs->PortReg[j].portsc = xhci_portsc_preserve(psc) | PORT_PR;
        // PR may clear before PED is asserted. Wait for the port to become usable.
        for (unsigned attempt = 0; attempt < 300; attempt++)
        {
            uint32_t state = x->OpRegs->PortReg[j].portsc;
            if (!(state & PORT_CCS) || ((state & PORT_PED) && (state & PORT_PRC) && !(state & PORT_PR)))
                break;
            usb_delayMs(1);
        }
        // Clear PRC
        x->OpRegs->PortReg[j].portsc = xhci_portsc_preserve(x->OpRegs->PortReg[j].portsc) | PORT_PRC;
        if (x->portIsUSB3[j] && !(x->OpRegs->PortReg[j].portsc & PORT_PED))
            xhci_warmReset(x, j);
    }

    psc = x->OpRegs->PortReg[j].portsc;
    if (!(psc & PORT_PP) || !(psc & PORT_PED))
    {
        xhciLastCommandError = (psc & PORT_PP) ? 260 : 259;
        return;
    }
    usb_delayMs(attemptNr > 1 ? 100 : 10); // reset recovery time (USB 2.0 7.1.7.5, TRSTRCY), more for slow devices
    // Some controllers report a connect change for the reset itself. A stale CSC would make
    // xhci_portCheck() take the working device for a replugged one.
    psc = x->OpRegs->PortReg[j].portsc;
    if (!(psc & PORT_CCS)) return;
    if (psc & PORT_CSC)
        x->OpRegs->PortReg[j].portsc = xhci_portsc_preserve(psc) | PORT_CSC;

    // Allocate/Enable a device slot dynamically if this port doesn't have one yet
    if (x->portSlotLink[j].slotNr == 0xFF || x->portSlotLink[j].slotNr == 0 ||
        x->portSlotLink[j].slotNr > MAX_HC_SLOTS)
    {
        x->portSlotLink[j].cmdPtr = xhci_Enable_Slot_Command(x);
        xhci_ringDoorbellAndWait_HC(x);
        if (x->portSlotLink[j].slotNr == 0xFF || x->portSlotLink[j].slotNr == 0 ||
            x->portSlotLink[j].slotNr > MAX_HC_SLOTS)
        {
            if (!xhciLastCommandError) xhciLastCommandError = 261;
            return;
        }
        xhciSlotCount++;
        xhci_resetSlot(x, x->portSlotLink[j].slotNr);
        x->portsEnabled[j] = true;
    }

    uint8_t slotNr = x->portSlotLink[j].slotNr;
    if (xhci_outSlot(x, slotNr)->slotState > 1)
    {
        xhci_Reset_Device_Command(x, slotNr);
        xhci_ringDoorbellAndWait_HC(x);
    }

    // Speed IDs above 4 are the faster SuperSpeedPlus rates; only the slot context needs them
    uint8_t portSpeed = (x->OpRegs->PortReg[j].portsc & 0x3C00) >> 10;
    usb_speed_t speed = (portSpeed > USB_SUPERSPEED) ? USB_SUPERSPEED : (usb_speed_t)portSpeed;
    printf("\nxHCI Port %u: device attached (slot=%u, speed=%u)\n", j + 1, slotNr, speed);

    xhci_InputContext_t* inputContext = x->devInputContextPtr[slotNr - 1];
    memset(inputContext, 0, sizeof(xhci_InputContext_t));
    xhci_resetSlot(x, slotNr);

    inputContext->ICC.A = BIT(0) | BIT(1);
    inputContext->ICC.D = 0; // Drop flags MUST be 0 on Address Device!

    inputContext->DC.slotContext.speed             = portSpeed;
    inputContext->DC.slotContext.contextEntries    = 1;
    inputContext->DC.slotContext.rootHubPortNumber = j + 1; // ACTUAL 1-based root hub port!
    inputContext->DC.slotContext.usbDeviceAddress  = 0;

    xhci_endpointContext_t* pEP = inputContext->DC.endpointContext;
    switch (speed)
    {
        case USB_LOWSPEED: case USB_FULLSPEED: pEP[0].maxPacketSize = 8; break;
        case USB_HIGHSPEED:                    pEP[0].maxPacketSize = 64; break;
        case USB_SUPERSPEED: default:          pEP[0].maxPacketSize = 512; break;
    }

    xhci_Address_Device_Command(x, slotNr, 1); // BSR=1
    xhci_ringDoorbellAndWait_HC(x);

    xhciSetupCount++;
    hc_setupUSBDevice(&x->hc, j, speed);

    // Enumeration failed: release slot and device so that xhci_pollDisk() can try again
    // (three attempts at once, then up to ten with growing pauses).
    hc_port_t* port = x->hc.ports.data[j];
    if (port->device && !port->device->ready)
    {
        DebugLog_Write("XHCI", "ENUM_FAIL port=%u try=%u err=%u",
                       j + 1, x->portProbeAttempts[j], xhciLastCommandError);
        xhci_detachRootDevice(x, j);
    }
    else if (port->device)
    {
        if (attemptNr > 1) DebugLog_Write("XHCI", "ENUM_OK port=%u try=%u", j + 1, attemptNr);
        x->portWarmResets[j] = 0;
    }
}

// Puts all transfer rings of a slot back into their initial state. The slot must be disabled.
static void xhci_resetSlotRings(xhci_t* x, uint8_t slotNr)
{
    for (uint16_t i = 0; i < NUM_ENDPOINTS; i++)
    {
        xhci_xfer_NormalTRB_t* trb = x->trb[slotNr-1][i];
        memset(trb, 0, 256 * sizeof(xhci_xfer_NormalTRB_t));
        // Restore Link TRB at the end of the ring so replugged devices wrap cleanly
        xhci_LinkTRB_t* linkTrb = (xhci_LinkTRB_t*)(trb + 255);
        linkTrb->RingSegmentPtrLo = paging_getPhysAddr(trb);
        linkTrb->RingSegmentPtrHi = (uint32_t)(((uint64_t)paging_getPhysAddr(trb)) >> 32);
        linkTrb->IntTarget = 0;
        linkTrb->TC = 1;
        linkTrb->TRBtype = TRB_TYPE_LINK;

        // Software uses and maintains private copies of the Enqueue and Dequeue Pointers for each Transfer Ring.
        xhci_endpoint_t* ep = &x->slots[slotNr-1]->endpoints[i];
        ep->virtEnqTransferRingPtr = ep->virtDeqTransferRingPtr = trb;
        ep->TransferRingProducerCycleState = true; // PCS
        ep->TransferCounter = 0; // Reset Transfer Counter
        ep->timeEvent = 0;
        ep->TransferRingbase = trb;
        ep->tdFirst = 0;
        ep->tdLast = 0;
        ep->tdOpen = false;
        ep->tdHeld = 0;
        ep->tdDone = false;
        ep->tdDataResidual = 0;
        ep->transferError = 0;
        ep->pendingTransfer = false;
    }
}

static void xhci_detachRootDevice(xhci_t* x, uint8_t j)
{
    hc_port_t* port = x->hc.ports.data[j];
    usb_device_t* device = port->device;

    // 1) Stop every user of the device while its slot and rings are still valid
    if (device)
    {
        usb_quiesceDevice(device);
        if (device->usbClass == 0x09)
            usb_destroyHub(device); // devices behind the hub go first
    }

    // 2) Disable the slot, so that the xHC no longer accesses the transfer buffers
    uint8_t slotNr = x->portSlotLink[j].slotNr;
    if (slotNr > 0 && slotNr <= MAX_HC_SLOTS)
    {
        printf("\nDisableSlot port: %u slot: %u", j+1, slotNr);
        xhci_Disable_Slot_Command(x, slotNr);
        xhci_ringDoorbellAndWait_HC(x);

        // released devContext (slot) to be filled by zero in Disabled State (owner: software)
        memset(x->devContextPtr[slotNr-1], 0, 32 * x->contextSize);
        xhci_resetSlotRings(x, slotNr);
    }
    x->portsEnabled[j] = false;
    x->portSlotLink[j].slotNr = 0xFF; // no valid slot
    x->portSlotLink[j].cmdPtr = 0;

    // 3) Free drivers and buffers
    if (device)
        usb_destroyDevice(device);
    port->device = 0;
    port->connected = false;
    port->port.insertedDisk = 0;
}

static void xhci_portCheck(xhci_t* x)
{


  #ifdef _XHCI_DIAGNOSIS_
    textColor(HEADLINE);
    printf("\nportCheck");
    textColor(TEXT);
  #endif

    uint8_t j;
    for (j=0; j<x->hc.rootPortCount; j++)
    {
        uint32_t status = x->OpRegs->PortReg[j].portsc;
        bool attached = (status & PORT_CCS) != 0;
        bool changed  = (status & PORT_CSC) != 0;
        hc_port_t* port = x->hc.ports.data[j];

        // Unplugged USB 3 devices can leave the port "connected" with a dead link. Without a
        // warm reset the port does not see the next device either.
        if (xhci_linkIsDead(x, j, status))
        {
            if (port->device)
            {
                DebugLog_Write("XHCI", "LINK_DEAD port=%u portsc=0x%X", j + 1, status);
                xhci_detachRootDevice(x, j);
            }
            if (GetTickCount() < x->portWarmRetry[j])
                continue;
            if (x->portWarmResets[j] < 3) x->portWarmResets[j]++;
            xhci_warmReset(x, j);
            x->portWarmRetry[j] = GetTickCount() + (x->portWarmResets[j] < 3 ? 200 : 5000);
            x->portProbeAttempts[j] = 0;
            if (x->OpRegs->PortReg[j].portsc & PORT_CCS)
                xhci_detectDevice(x, j);
            continue;
        }

        if (!attached) x->portProbeAttempts[j] = 0;
        if (changed)
            x->OpRegs->PortReg[j].portsc = xhci_portsc_preserve(status) | PORT_CSC; // clear CSC
        else if (attached || !port->device)
            continue;

        // Detached. A device that was unplugged and plugged in again between two polls shows
        // up as CSC=1 with CCS=1: the old device has to be released in that case as well.
        if (port->device || (x->portSlotLink[j].slotNr > 0 && x->portSlotLink[j].slotNr <= MAX_HC_SLOTS))
        {
            DebugLog_Write("XHCI", "PORT_DETACH port=%u slot=%u portsc=0x%X",
                           j + 1, x->portSlotLink[j].slotNr, status);
            printf("Port: %u, device detached", j+1);
            if (port->device && port->device->ready)
                x->portProbeAttempts[j] = 0; // it worked before: the replugged device gets new attempts
            xhci_detachRootDevice(x, j);
        }

        if (attached)
        {
            DebugLog_Write("XHCI", "PORT_ATTACH port=%u portsc=0x%X", j + 1, status);
            xhci_detectDevice(x, j);
        }
    }
}


/*******************************************************************************************************
*                                                                                                      *
*                                  Command & Transfer Ring Management                                  *
*                                                                                                      *
*******************************************************************************************************/

static xhci_LinkTRB_t* xhci_enqueueCommand(xhci_t* x, xhci_LinkTRB_t* pCmd)
{
  #ifdef _XHCI_DIAGNOSIS_
    textColor(HEADLINE);
    printf("\nenqueueCommand at phys: ");
    textColor(LIGHT_BLUE);
    printf("%X", paging_getPhysAddr(x->virtEnqCmdRingPtr));
    textColor(TEXT);
  #endif

    // [FIX] 명령 링 직렬화. 모든 enqueue는 같은 태스크의 xhci_ringDoorbellAndWait_HC()와
    // 짝을 이루며, 그 함수 끝에서 해제된다(재귀 뮤텍스라 연속 명령/제어 전송 중첩 허용).
    // 기존에는 장치 열거·LED 요청·디스크 오류 복구가 동시에 명령 링 enqueue 포인터와
    // CmdPending 카운터를 건드려 링이 깨지거나 남의 명령 완료를 자기 것으로 오인할 수 있었다.
    usb_lock(&x->ringLock);

    x->cmdPhys = paging_getPhysAddr(x->virtEnqCmdRingPtr);
    pCmd->cycle = x->CmdRingProducerCycleState;
    memcpy(x->virtEnqCmdRingPtr, pCmd, sizeof(xhci_LinkTRB_t));

    xhci_LinkTRB_t* CmdRingPtr = x->virtEnqCmdRingPtr;

    x->virtEnqCmdRingPtr++;
    x->CmdCounter++;
    // One command at a time: a completion that arrives after CMD_TIMEOUT must not be
    // taken for the completion of the next command (see TRB_EVENT_CMD_COMPLETE).
    __atomic_store_n(&x->CmdPending, 1, __ATOMIC_RELEASE);
    showCounter(x, 0);

    // Found end of ring, goto start
    if (x->virtEnqCmdRingPtr->TRBtype == TRB_TYPE_LINK)
    {
        __asm__ volatile("sfence" ::: "memory");
        x->virtEnqCmdRingPtr->cycle = x->CmdRingProducerCycleState;
        x->virtEnqCmdRingPtr = x->CmdRingbase;
        x->CmdRingProducerCycleState = !x->CmdRingProducerCycleState;
    }
    return CmdRingPtr;
}

// 4.9.3 Command Ring Management
// Software is responsible for advancing the Enqueue pointer.
// It does this by toggling the Cycle bit each pass through the Command Ring as it writes Command TRBs.
static void xhci_setEnqueueCommandPtr(xhci_t* x)
{
  #ifdef _XHCI_DIAGNOSIS_
    textColor(HEADLINE);
    printf("\nsetEnqueueCommandPtr");
    textColor(TEXT);
  #endif

    xhci_LinkTRB_t cmd = { 0 };
    cmd.cycle = !x->CmdRingProducerCycleState; // The Enq Ptr is defined by a Cycle bit transition.
    memcpy(x->virtEnqCmdRingPtr, &cmd, sizeof(xhci_LinkTRB_t));
}

/*
5.6: Note: Software shall not write the Doorbell of an endpoint until after it has issued a Configure Endpoint
Command for the endpoint and received a successful Command Completion Event.*/
static void xhci_ringDoorbell_Device(xhci_t* x, uint8_t slotNr, uint8_t target, uint16_t streamID)
{
  #ifdef _XHCI_DIAGNOSIS_
    textColor(HEADLINE);
    printf("\nringDoorbell_Device slot: %u target: %u streamID: %u time: %u", slotNr, target, streamID, 0);
    textColor(TEXT);
  #endif

    __asm__ volatile("mfence" ::: "memory");
    x->DoorbellRegs[slotNr].dword = (target | (streamID<<16));
}

static void xhci_ringDoorbellAndWait_HC(xhci_t* x)
{
    xhci_ringDoorbell_Device(x, 0, 0, 0); // 4.7, 4.6.1, 5.6

    QWORD startTick = GetTickCount();
    unsigned loops = 0;
    while (__atomic_load_n(&x->CmdPending, __ATOMIC_ACQUIRE) > 0)
    {
        // Actively poll Event Ring so commands complete immediately even before IRQs settle
        if (x->OpRegs->status & STS_EINT)
            x->OpRegs->status = STS_EINT;
        xhci_parseEvents(x);
        if (__atomic_load_n(&x->CmdPending, __ATOMIC_ACQUIRE) == 0)
            break;

        if (GetTickCount() - startTick >= 5000 || loops >= 500000)
        {
            DebugLog_Write("XHCI", "CMD_TIMEOUT pending=%u status=0x%X cmdCnt=%u evtCnt=%u dt=%lums loops=%u",
                           (unsigned)__atomic_load_n(&x->CmdPending, __ATOMIC_RELAXED),
                           x->OpRegs->status, x->CmdCounter, x->EvtCounter,
                           GetTickCount() - startTick, loops);
            xhciLastCommandError = 256;
            // The controller still works on the command and would never start another one:
            // abort it (4.6.1.2) and let the ring go on behind it.
            {
                uint64_t next = (uint64_t)paging_getPhysAddr(x->virtEnqCmdRingPtr) | (x->CmdRingProducerCycleState ? 1U : 0U);
                x->OpRegs->crcrLo = (uint32_t)next | BIT(2); // CA
                x->OpRegs->crcrHi = (uint32_t)(next >> 32);
                XHCI_WAIT_MS(!(x->OpRegs->crcrLo & BIT(3)), 1000);
                xhci_parseEvents(x); // "aborted" and "ring stopped" events
                if (!(x->OpRegs->crcrLo & BIT(3)))
                {
                    x->OpRegs->crcrLo = (uint32_t)next;
                    x->OpRegs->crcrHi = (uint32_t)(next >> 32);
                }
            }
            __atomic_store_n(&x->CmdPending, 0, __ATOMIC_RELEASE);
            break;
        }
        if (loops > 2000)
            Schedule();
        else
            __asm__ volatile("pause");
        loops++;
    }

    // [FIX] xhci_enqueueCommand()에서 잡은 명령 링 락 해제
    usb_unlock(&x->ringLock);
}

static xhci_xfer_NormalTRB_t* xhci_enqueueTransfer(xhci_t* x, xhci_xfer_NormalTRB_t* pTransfer, uint8_t slotNr, uint8_t DCI)
{
  #ifdef _XHCI_DIAGNOSIS_
    textColor(HEADLINE);
    printf("\nsetEnqueueTransfer DCI: %u EnqPtr: %X (%X)", DCI, x->slots[slotNr-1]->endpoints[DCI-1].virtEnqTransferRingPtr, paging_getPhysAddr(x->slots[slotNr-1]->endpoints[DCI-1].virtEnqTransferRingPtr));
    textColor(TEXT);
  #endif

    // The xHC may look for the next TRB on its own, without a doorbell. So the first TRB of a
    // transfer gets the wrong cycle bit until the whole transfer is on the ring: when the xHC
    // took it before IOC was set, the transfer was carried out but its end was never reported.
    bool firstTRB = false;

    // Register the TRB as part of the current transfer before the xHC can see it
    {
        xhci_endpoint_t* ep = &x->slots[slotNr-1]->endpoints[DCI-1];
        uint64_t trbPhys = (uint64_t)paging_getPhysAddr(ep->virtEnqTransferRingPtr);
        if (!ep->tdOpen)
        {
            ep->tdDone = false;
            ep->tdDataResidual = 0;
            ep->tdFirst = trbPhys;
            ep->tdOpen = true;
            ep->tdHeld = ep->virtEnqTransferRingPtr;
            ep->tdHeldCycle = ep->TransferRingProducerCycleState;
            firstTRB = true;
        }
        ep->tdLast = trbPhys;
    }

    // [FIX] 유효한 cycle 비트를 가진 TRB를 링에 쓰기 '전에' pendingTransfer를 세운다.
    __atomic_store_n(&x->slots[slotNr-1]->endpoints[DCI-1].pendingTransfer, true, __ATOMIC_RELEASE);

    pTransfer->cycle = x->slots[slotNr-1]->endpoints[DCI-1].TransferRingProducerCycleState;
    xhci_xfer_NormalTRB_t* destination = x->slots[slotNr-1]->endpoints[DCI - 1].virtEnqTransferRingPtr;
    // xHCI 4.11.1.1: write DWORDs 0..2 first, then DWORD 3 (containing cycle bit) last.
    uint32_t srcDw[4];
    memcpy(srcDw, pTransfer, sizeof(srcDw));
    volatile uint32_t* dstDw = (volatile uint32_t*)(uintptr_t)destination;
    dstDw[0] = srcDw[0];
    dstDw[1] = srcDw[1];
    dstDw[2] = srcDw[2];
    __asm__ volatile("sfence" ::: "memory");
    dstDw[3] = firstTRB ? srcDw[3] ^ 1U : srcDw[3];

    x->slots[slotNr-1]->endpoints[DCI-1].virtEnqTransferRingPtr++;
    x->slots[slotNr-1]->endpoints[DCI-1].TransferCounter++;
    showCounter(x, slotNr);

    // Found end of ring, goto start
    if (x->slots[slotNr-1]->endpoints[DCI-1].virtEnqTransferRingPtr->TRBtype == TRB_TYPE_LINK)
    {
        __asm__ volatile("sfence" ::: "memory");
        x->slots[slotNr-1]->endpoints[DCI-1].virtEnqTransferRingPtr->cycle = x->slots[slotNr-1]->endpoints[DCI-1].TransferRingProducerCycleState;
        x->slots[slotNr-1]->endpoints[DCI-1].virtEnqTransferRingPtr = x->slots[slotNr-1]->endpoints[DCI-1].TransferRingbase;
        x->slots[slotNr-1]->endpoints[DCI-1].TransferRingProducerCycleState = !x->slots[slotNr-1]->endpoints[DCI-1].TransferRingProducerCycleState;
        uint32_t xferCnt = x->slots[slotNr-1]->endpoints[DCI-1].TransferCounter;
        if (xferCnt == 255 || (xferCnt % 10200) == 0)
        {
            DebugLog_Write("XHCI", "RING_WRAP slot=%u dci=%u cnt=%u pcs=%u",
                           slotNr, DCI, xferCnt,
                           x->slots[slotNr-1]->endpoints[DCI-1].TransferRingProducerCycleState ? 1 : 0);
        }
    }
    return destination;
}

// Marks the end of the ring, then hands the finished transfer to the xHC
static void xhci_setEnqueueTransferPtr(xhci_t* x, uint8_t slotNr, uint8_t DCI)
{
  #ifdef _XHCI_DIAGNOSIS_
    textColor(HEADLINE);
    printf("\nsetEnqueueTransferPtr");
    textColor(TEXT);
  #endif

    xhci_xfer_NormalTRB_t transfer = {0};
    transfer.cycle = !x->slots[slotNr - 1]->endpoints[DCI - 1].TransferRingProducerCycleState; // Enq Ptr is marked in the Transfer Ring itself by a transition of the Cycle bit.
    memcpy(x->slots[slotNr - 1]->endpoints[DCI - 1].virtEnqTransferRingPtr, &transfer, sizeof(xhci_xfer_NormalTRB_t));

    xhci_endpoint_t* ep = &x->slots[slotNr - 1]->endpoints[DCI - 1];
    if (ep->tdHeld)
    {
        volatile uint32_t* dw = (volatile uint32_t*)(uintptr_t)ep->tdHeld;
        __asm__ volatile("sfence" ::: "memory");
        dw[3] = (dw[3] & ~1U) | (ep->tdHeldCycle ? 1U : 0U);
        ep->tdHeld = 0;
    }
}


/*******************************************************************************************************
*                                                                                                      *
*                                           PREPARE SLOTS & ENDPOINTS                                  *
*                                                                                                      *
*******************************************************************************************************/

static void xhci_resetSlot(xhci_t* x, uint8_t slotNr)
{
    // 6.2.2.1 Address Device Command Usage
    /*The Input Slot Context is considered 占쎌릸alid占쏙옙by the Address Device Command if:
    1) the Route String field defines a valid route string,
    2) the Speed field identifies the speed of the device,
    3) the Context Entries field is set to 占쏙옙占쏙옙(i.e. Only the Control Endpoint Context is valid),
    4) the value of the Root Hub Port Number field is between 1 and MaxPorts,
    5) if the device is LS/FS and connected through a HS hub, then the TT Hub Slot ID field references a Device Slot that is assigned to the HS hub,
    the MTT field indicates whether the HS hub supports Multi-TTs, and the TT Port Number field indicates the correct TT port number on the HS hub,
    else these fields are cleared to 占쏙옙占쏙옙
    6) the Interrupter Target field set to a valid value, and
    7) all other fields are cleared to 占쏙옙占쏙옙*/

    xhci_InputContext_t* inputContext = x->devInputContextPtr[slotNr-1];
    inputContext->ICC.A = 0;
    inputContext->ICC.A |= BIT(0); // 4.3.3 Device Slot Initialization
    inputContext->ICC.A |= BIT(1); // These flags indicate that the Slot Context and the Endpoint 0 Context
                                                    // of the Input Context are affected by the command.
    inputContext->ICC.D = ~inputContext->ICC.A;

    xhci_slotContext_t* pSlot = &(inputContext->DC.slotContext);
    if (pSlot)
    {
        // To access a device attached directly to a Root Hub port, the Route String shall equal 占쏙옙占쏙옙
        // and the Root Hub Port Number shall indicate the specific Root Hub port to use.
        pSlot->routeString       = 0;      // 1)
        pSlot->speed             = 3;      // 2)
        pSlot->contextEntries    = 1;      // 3)
        pSlot->rootHubPortNumber = slotNr; // 4)
        pSlot->interrupterTarget = 0;      // 6)

        pSlot->MTT = 0, // MTT is set to '1' by software if this is a High-speed hub (Speed = 占쏙옙占쏙옙and Hub = 占쏙옙占쏙옙
        pSlot->hub = 0; // set to '1' by software if this device is a USB hub, or '0' if it is a USB function.

        pSlot->usbDeviceAddress = 0;    // As Input, software shall initialize the field to 占쏙옙占쏙옙
    }

    /* 6.2.3.1 Address Device Command Usage (rev. 1.1)
    The Input Endpoint 0 Context is considered 占쎌릸alid占쏙옙by the Address Device Command if:
    1) the EP Type field = Control,
    2) the values of the Max Packet Size, Max Burst Size, and the Interval are considered within range for endpoint type and the speed of the device,
    3) the TR Dequeue Pointer field points to a valid Transfer Ring,
    4) the DCS field = 占쏙옙占쏙옙
    5) the MaxPStreams field = 占쏙옙占쏙옙 and
    6) all other fields are within the valid range of values.
    */

    xhci_endpointContext_t* pEP = inputContext->DC.endpointContext; // pEP[0] is for EP0
    if (pEP)
    {
        pEP[0].epState = 0;        // As Input, this field is initialized to 占쏙옙占쏙옙by software.
        pEP[0].epType = 4;         // Control
        pEP[0].maxPacketSize = 8;  // not 512! The default maximum packet size for the Default Control Endpoint, as function of the PORTSC Port Speed field. HS = 64, SS = 512.
        pEP[0].maxBurstSize = 0;   // max number of consecutive USB transactions that should be executed per scheduling opportunity.
                                    // This is a 占쎌릾ero-based占쏙옙value, where 0 to 15 represents burst sizes of 1 to 16, respectively.

        //????????
        pEP[0].TRdequeuePtrLo = paging_getPhysAddr(x->slots[slotNr-1]->endpoints[0].virtDeqTransferRingPtr) >> 4; // Start address of first segment of the Default Control EP Transfer (bits 63:4 !!)
        pEP[0].TRdequeuePtrHi = 0;
        pEP[0].interval = 0;       // The Interval field defines the Interval for polling endpoint for data transfers, expressed in 125 �뿙s units.
                                    // For SuperSpeed bulk and control endpoints, the Interval field shall not be used by the xHC.
        pEP[0].maxPStreams = 0;    // 占쏙옙占쏙옙indicates that Streams are not supported by this endpoint and the Endpoint Context TR Dequeue Pointer field references a Transfer Ring.
        pEP[0].mult = 0;           // This field shall be 占쏙옙占쏙옙for all endpoint types except for SS Isochronous.
        pEP[0].errCount = 3;       // 3;
        pEP[0].dcs = 1;            // This field shall be 占쏙옙占쏙옙if MaxPStreams > 占쏙옙占쏙옙
        pEP[0].averageTRBLenghth = 8; // ??? The value of this field shall be greater than 占쏙옙占쏙옙
    }
}

static void xhci_prepareSlotsForControlTransfers(xhci_t* x)
{
    uint8_t j = 0;
    for (j = 0; j < MAX_HC_PORTS; j++)
    {
        x->portSlotLink[j].slotNr = 0xFF;
        x->portSlotLink[j].cmdPtr = 0;
        x->portsEnabled[j] = false;
        x->portProbeAttempts[j] = 0;
    }
}

static void updateEndpointInformation(xhci_t* x, uint8_t slotNr, usb_endpoint_t* ep)
{
  #ifdef _XHCI_DIAGNOSIS_
    printf("\nendpoint %u: mps=%u, interval=%u, type=%u", ep->address, ep->mps, ep->interval, ep->type);
  #endif
    uint8_t DCI = calculateDCI(ep);
    x->devInputContextPtr[slotNr-1]->ICC.A |= BIT(DCI);

    xhci_endpointContext_t* pEP = x->devInputContextPtr[slotNr-1]->DC.endpointContext;
    if (pEP) // cf. 4.8.2.3 Bulk Endpoints
    {
        pEP[DCI - 1].epState = 0; // As Input, this field is initialized to 占쏙옙占쏙옙by software.
        switch (ep->type)
        {
            case EP_CONTROL:
                pEP[DCI - 1].epType = 4;
                break;
            case EP_ISOCHRONOUS:
                pEP[DCI - 1].epType = 1;
                break;
            case EP_BULK:
                pEP[DCI - 1].epType = 2;
                break;
            case EP_INTERRUPT:
                pEP[DCI - 1].epType = 3;
                break;
        }
        if (ep->dir == EP_IN)
            pEP[DCI - 1].epType += 4;
        uint16_t rawMps  = ep->mps;
        uint16_t baseMps = rawMps & 0x07FFU;
        uint8_t  burst   = (ep->type == EP_ISOCHRONOUS || ep->type == EP_INTERRUPT)
                           ? (uint8_t)((rawMps >> 11) & 0x03U) : 0;
        if (x->devInputContextPtr[slotNr-1]->DC.slotContext.speed >= USB_SUPERSPEED)
        {
            if (ep->type == EP_CONTROL)
                baseMps = 512;
            else if (ep->maxBurst > 0 && ep->maxBurst <= 15)
                burst = ep->maxBurst;
        }
        if (baseMps == 0) baseMps = 8;
        pEP[DCI - 1].maxPacketSize = baseMps;
        if (ep->type == EP_INTERRUPT || ep->type == EP_ISOCHRONOUS)
            pEP[DCI - 1].maxESITPayload = (uint16_t)(baseMps * (burst + 1));
        // This is a zero-based value, where 0 to 15 represents burst sizes of 1 to 16, respectively.
        pEP[DCI - 1].maxBurstSize = burst;

        //???????????
        uint64_t trDeqPhys = (uint64_t)paging_getPhysAddr(x->slots[slotNr-1]->endpoints[DCI - 1].virtEnqTransferRingPtr);
        pEP[DCI - 1].TRdequeuePtrLo = (uint32_t)(trDeqPhys >> 4);

      #ifdef _XHCI_DIAGNOSIS_
        textColor(IMPORTANT);
        printf("\npEP[%u].TRdequeuePtrLo (32bit): virt: %X phys: %X", DCI-1, paging_getVirtAddr(pEP[DCI-1].TRdequeuePtrLo<<4), pEP[DCI-1].TRdequeuePtrLo<<4);
        textColor(TEXT);
      #endif

        pEP[DCI - 1].TRdequeuePtrHi = (uint32_t)(trDeqPhys >> 32);
        // For SuperSpeed bulk and control endpoints, the Interval field shall not be used by the xHC.
        pEP[DCI - 1].interval = ep->interval; // The Interval field defines the Interval for polling endpoint for data transfers, expressed in 125 �뿙s units.
        pEP[DCI - 1].maxPStreams = 0; // 占쏙옙占쏙옙indicates that Streams are not supported by this endpoint and the Endpoint Context TR Dequeue Pointer field references a Transfer Ring.
        pEP[DCI - 1].mult = 0;        // This field shall be 占쏙옙占쏙옙for all endpoint types except for SS Isochronous.
        pEP[DCI - 1].errCount = (ep->type == EP_ISOCHRONOUS) ? 0 : 3;
        pEP[DCI - 1].dcs = x->slots[slotNr-1]->endpoints[DCI - 1].TransferRingProducerCycleState ? 1 : 0;
        pEP[DCI - 1].averageTRBLenghth = (ep->type == EP_ISOCHRONOUS)
                                         ? (uint16_t)(baseMps * (burst + 1))
                                         : (ep->type == EP_CONTROL ? 8 : (uint16_t)baseMps);
    }
}

static unsigned xhci_periodic_interval(const usb_device_t* dev, const usb_endpoint_t* ep)
{
    unsigned interval = ep->interval;
    if (!interval) interval = 1;
    if (ep->type == EP_ISOCHRONOUS && dev->speed == USB_FULLSPEED)
    {
        // xHCI Table 6-12: Full-Speed Isoch bInterval (1..16) is 2^(bInterval-1) ms frames
        // = 2^(bInterval-1)*8 microframes -> xHCI Interval = bInterval + 2 (range 3..18).
        if (interval > 16) interval = 16;
        return interval + 2;
    }
    if (ep->type == EP_INTERRUPT &&
        (dev->speed == USB_FULLSPEED || dev->speed == USB_LOWSPEED))
    {
        // Full/low-speed interrupt bInterval is in frames, not an exponent.
        unsigned microframes = interval * 8;
        unsigned exponent = 0;
        while ((microframes >>= 1) != 0) exponent++;
        return exponent;
    }
    if (interval > 16) interval = 16;
    return interval - 1;
}

void xhci_updateEndpointInformation(hc_port_t* hc_port)
{
    xhci_t* x = (xhci_t*)hc_port->hc;
    uint8_t portNr = (uint8_t)(size_t)hc_port->data;
    if (portNr == 0 || portNr > MAX_HC_PORTS)
        return;
    uint8_t slotNr = x->portSlotLink[portNr-1].slotNr;
    if (slotNr == 0 || slotNr == 0xFF || slotNr > MAX_HC_SLOTS)
        return;

    xhci_InputContext_t* inputContext = x->devInputContextPtr[slotNr-1];
    inputContext->DC.slotContext.contextEntries = 0;
    inputContext->DC.slotContext.interrupterTarget = 0;

    /*
    The Add Context flag A1 and Drop Context flags D0 and D1 of the Input Control Context (in the Input
    Context) shall be cleared to 占쏙옙占쏙옙 Endpoint 0 Context does not apply to the Configure Endpoint Command
    and shall be ignored by the xHC. A0 shall be set to 占쏙옙占쏙옙and refer to section 6.2.2.2 for the Slot Context fields
    used by the Configure Endpoint Command.
    */
    inputContext->ICC.A = 0;
    inputContext->ICC.A |= BIT(0);
    inputContext->ICC.A &= ~BIT(1); //EP0

    usb_device_t* dev = hc_port->device;
    if (dev)
    {
    	element* el;
        for (el = dev->endpoints.head; el; el = el->next)
        {
            usb_endpoint_t* ep = el->data;
            // The UASP pipes of a disk are an alternate setting that is never selected
            if (ep->interface && ep->interface->descriptor.interfaceClass == 0x08 &&
                ep->interface->descriptor.alternateSetting != 0)
                continue;
            inputContext->DC.slotContext.contextEntries = max(inputContext->DC.slotContext.contextEntries, calculateDCI(ep));

            updateEndpointInformation(x, slotNr, ep);
            {
                uint8_t dci = calculateDCI(ep);
                xhci_endpointContext_t* pEP = inputContext->DC.endpointContext;
                if (ep->type == EP_BULK || ep->type == EP_CONTROL)
                    pEP[dci - 1].interval = 0;
                else
                    pEP[dci - 1].interval = xhci_periodic_interval(dev, ep);
                if (pEP[dci - 1].averageTRBLenghth == 0)
                    pEP[dci - 1].averageTRBLenghth = 8;
            }
        }
    }

    inputContext->ICC.D = 0; // Drop flags MUST be 0 when adding endpoints!
    // Evaluate Context only evaluates Slot + EP0; Configure Endpoint (on SET_CONFIGURE) adds Bulk/Int/Isoch endpoints!
    uint8_t savedEntries = inputContext->DC.slotContext.contextEntries;
    uint32_t savedAdd = inputContext->ICC.A;
    inputContext->DC.slotContext.contextEntries = 1;
    inputContext->ICC.A = BIT(0) | BIT(1);
    xhci_Evaluate_Context_Command(x, slotNr);
    xhci_ringDoorbellAndWait_HC(x);
    // Restore Add flags (Slot + non-EP0 endpoints) and contextEntries for Configure Endpoint on SET_CONFIGURE
    inputContext->DC.slotContext.contextEntries = (savedEntries > 0) ? savedEntries : 1;
    inputContext->ICC.A = (savedAdd | BIT(0)) & ~BIT(1);
}


/*******************************************************************************************************
*                                                                                                      *
*                                            Event-Ring and Interrupters                               *
*                                                                                                      *
*******************************************************************************************************/

static void xhci_prepareEventRing(xhci_t* x)
{
    // Initialize each active interrupter by:
    // Defining the Event Ring: (4.9.4), allocate and initialize the Event Ring Segment(s).
    x->evtSegmentSize    = 256; // at least 16!
    x->evtNumberSegments =   1;

    void* EvtRingSegment = xhci_allocAligned(x->evtSegmentSize * sizeof(xhci_eventTRB_t), 4096);
    x->EvtRingbase = (xhci_eventTRB_t*)EvtRingSegment;

    // Allocate the Event Ring Segment Table (ERST) (6.5).
    // Initialize ERST table entries to point to and to define the size (in TRBs) of the respective Event Ring Segment.
    xhci_eventRingSegmentTableEntry_t* EvtRingSegmentEntry = xhci_allocAligned(sizeof(xhci_eventRingSegmentTableEntry_t), 64);
    EvtRingSegmentEntry->physBaseAddressLo = paging_getPhysAddr(EvtRingSegment);
    EvtRingSegmentEntry->physBaseAddressHi = 0;
    EvtRingSegmentEntry->ringSegmentSize   = x->evtSegmentSize;
    EvtRingSegmentEntry->reserved2         = 0;

    x->virtDeqEvtRingPtr = x->EvtRingbase;

    // Program ERSTSZ, ERDP, ERSTBA, IMOD, IMAN using strict 32-bit DWORD MMIO accesses!
    x->RuntimeRegs->IRS[0].erstsz = (uint32_t)(x->evtNumberSegments & 0xFFFFU);

    x->RuntimeRegs->IRS[0].eventRingDequeuePointerLo = EvtRingSegmentEntry->physBaseAddressLo | BIT(3);
    x->RuntimeRegs->IRS[0].eventRingDequeuePointerHi = EvtRingSegmentEntry->physBaseAddressHi;

    x->RuntimeRegs->IRS[0].eventRingSegmentTableBaseAddressLo = (uint32_t)paging_getPhysAddr(EvtRingSegmentEntry);
    x->RuntimeRegs->IRS[0].eventRingSegmentTableBaseAddressHi = (uint32_t)(((uint64_t)paging_getPhysAddr(EvtRingSegmentEntry)) >> 32);

    // Software CCS
    x->EvtRingConsumerCycleState = true;
    x->eventConsumerBusy = false;

    // Switch to MSI interrupt mechanism if available
    if (x->msiCapEnabled)
        pci_switchToMSI(x->PCIdevice);

    x->RuntimeRegs->IRS[0].imod = 4000U; // Interval = 4000 (~1ms), Counter = 0

    x->OpRegs->command |= CMD_INTE; // Interrupter Enable

    // Enable Interrupter 0 (IE = bit 1; IP = bit 0 RW1C)
    if (!x->msiCapEnabled)
        x->RuntimeRegs->IRS[0].iman = 0x3U; // Clear IP (bit 0) + Set IE (bit 1)
    else
        x->RuntimeRegs->IRS[0].iman |= 0x2U; // Set IE (bit 1)
    WaitUsingDirectPIT(20);
}

// Decides whether a transfer event finishes the transfer that is on the ring now.
// The slot/endpoint number alone is not enough: late events of a cancelled transfer and the
// second event of a short control IN (data stage + status stage) used to finish the NEXT
// transfer too early, with wrong data.
static void xhci_handleTransferEvent(xhci_endpoint_t* ep, uint8_t DCI, uint8_t code, uint32_t residual, uint64_t trbPtr)
{
    // 14/15: Ring Underrun/Overrun, no TRB involved (xHCI 4.10.3.1)
    // 26-28: Stopped, reported by the Stop Endpoint command; nothing was completed
    if (code == 14 || code == 15 || (code >= 26 && code <= 28))
        return;

    uint64_t first = ep->tdFirst;
    uint64_t last  = ep->tdLast;
    bool ours = (first <= last) ? (trbPtr >= first && trbPtr <= last)
                                : (trbPtr >= first || trbPtr <= last); // wrapped at the ring end
    if (first == 0)
        ours = false;

    if (code == 1 || code == 13) // success, short packet
    {
        if (!ours)
            return;
        if (DCI == 1 && (ep->tdOpen || trbPtr != last))
        {
            // Data stage of a control transfer; the status stage reports the completion
            if (code == 13)
                ep->tdDataResidual = residual;
            return;
        }
        if (DCI == 1)
            residual = ep->tdDataResidual;
    }
    else if (!ours && trbPtr != 0)
        return; // error of an already cancelled transfer

    ep->timeEvent = 0;
    ep->transferError = code;
    ep->transferResidual = residual;
    ep->tdDone = true;
    __atomic_store_n(&ep->pendingTransfer, false, __ATOMIC_RELEASE);
}

static void xhci_parseEvents(xhci_t* x)
{
  #ifdef _XHCI_DIAGNOSIS_
  //  printf("\nparseEvents time: %u", timer_getMilliseconds());
  #endif

    // Storage waits, HID polling and port polling share one event ring.
    if (__atomic_exchange_n(&x->eventConsumerBusy, true, __ATOMIC_ACQUIRE))
        return;

    volatile xhci_eventTRB_t* events = x->virtDeqEvtRingPtr;
    unsigned processed = 0;
    for (unsigned count = 0;
         count < x->evtSegmentSize && events->cycle == x->EvtRingConsumerCycleState;
         count++)
    {
        processed++;
        x->virtDeqEvtRingPtr++;
        x->EvtCounter++;
        showCounter(x, 0);

      #ifdef _XHCI_DIAGNOSIS_
        if (events->completionCode != 13)
            xhci_showCompletionCodeError(events->completionCode);
      #endif

        switch (events->TRBtype)
        {
            case TRB_EVENT_TRANSFER:
                if (events->slot == 0 || events->slot > sizeof(x->slots) / sizeof(x->slots[0]) ||
                    !x->slots[events->slot - 1] ||
                    (events->byte3 & 0x1F) == 0 || (events->byte3 & 0x1F) > NUM_ENDPOINTS)
                    break;
                xhci_handleTransferEvent(&x->slots[events->slot-1]->endpoints[(events->byte3 & 0x1F) - 1],
                                         events->byte3 & 0x1F, events->completionCode, events->transferLength,
                                         ((uint64_t)events->eventDataHi << 32) | events->eventDataLo);

              #ifdef _XHCI_DIAGNOSIS_
                printf("\tslot:%u EP:%u ED:%u Addr: %X len:%u type:%s time: %u",
                    events->slot,
                    events->byte3 & 0x1F, // bit 16-20
                    events->ED, /* ED = 1: event generated by an Event Data TRB,
                                            TRB Pointer points to a 64-bit value provided by the Event Data TRB.
                                    ED = 0: TRB Pointer points to the TRB that generated this event.
                                */
                    events->eventDataLo,
                    events->transferLength, // cf. Table 91: Offset 08h 占쏙옙Transfer Event TRB Field Definitions
                                            // This field shall reflect the residual number of bytes not transferred.
                    "Transfer",
                    x->slots[events->slot-1]->endpoints[(events->byte3 & 0x1F) - 1].timeEvent);
              #endif

                break;

            case TRB_EVENT_CMD_COMPLETE:    // 6.4.2.2 - Command Completion Event TRB
             #ifdef _XHCI_DIAGNOSIS_
                printf("\tCmd: ");
                textColor(LIGHT_BLUE);
                printf("%X ", events->eventDataLo);
                textColor(IMPORTANT);
                printf("slot: %u ", events->slot);
                textColor(TEXT);
              #endif

                bool expected = (((uint64_t)events->eventDataHi << 32) | events->eventDataLo) == x->cmdPhys;
                if (expected && events->completionCode != 1) xhciLastCommandError = events->completionCode;
                uint8_t j=0;
                for (j=0; j<MAX_HC_PORTS; j++)
                {
                    if (x->portSlotLink[j].cmdPtr &&
                        paging_getPhysAddr(x->portSlotLink[j].cmdPtr) == events->eventDataLo)
                    {
                        if (events->completionCode == 1)
                            x->portSlotLink[j].slotNr = events->slot;
                        x->portSlotLink[j].cmdPtr = 0;

                      #ifdef _XHCI_DIAGNOSIS_
                        printf("\nLink: port=%u slot=%u ", j+1, x->portSlotLink[j].slotNr);
                      #endif
                    }
                }

                // Publish the slot result before announcing command completion.
                if (expected)
                    __atomic_store_n(&x->CmdPending, 0, __ATOMIC_RELEASE);

              #ifdef _XHCI_DIAGNOSIS_
                xhci_showTRBType(((xhci_LinkTRB_t*)paging_getVirtAddr(events->eventDataLo))->TRBtype);

                printf("slot: %u", events->slot);
              #endif
                break;

          #ifdef _XHCI_DIAGNOSIS_
            case TRB_EVENT_PORT_STS_CHANGE: // 6.4.2.3 - Port Status Change Event TRB
                printf("\tPort: %u type: %s", BYTE4(events->eventDataLo), "Port Status Change");
                break;

            case TRB_EVENT_HOST_CTRL:       // 6.4.2.6 Host Controller Event TRB (xHC state changes and errors)
                printf("\tc:%u type:%s", events->cycle ? 1 : 0, "xHC Event");
                break;
          #endif

            default:
              #ifdef _XHCI_DIAGNOSIS_
                printf("\tLo:%Xh Hi:%Xh Compl.:%u type:%yh", events->eventDataLo, events->eventDataHi, events->completionCode, events->TRBtype);
              #endif
                break;
        }//switch

        if (x->virtDeqEvtRingPtr == x->EvtRingbase + x->evtSegmentSize)
        {
            events = x->virtDeqEvtRingPtr = x->EvtRingbase;



            x->EvtRingConsumerCycleState = !x->EvtRingConsumerCycleState;
        }
        else
            events++;
    }//while

    // Only advance ERDP when events were consumed or EHB/IP needs clearing.
    if (processed > 0 || (x->RuntimeRegs->IRS[0].iman & 0x1U))
    {
        uint64_t erdpPhys = (uint64_t)paging_getPhysAddr((void*)events);
        x->RuntimeRegs->IRS[0].eventRingDequeuePointerLo = (uint32_t)(erdpPhys & 0xFFFFFFFFULL) | BIT(3);
        x->RuntimeRegs->IRS[0].eventRingDequeuePointerHi = (uint32_t)(erdpPhys >> 32);
        if (x->RuntimeRegs->IRS[0].iman & 0x1U)
            x->RuntimeRegs->IRS[0].iman = x->RuntimeRegs->IRS[0].iman | 0x1U;
    }
    __atomic_store_n(&x->eventConsumerBusy, false, __ATOMIC_RELEASE);

  #ifdef _XHCI_DIAGNOSIS_
    waitForKeyStroke();
  #endif
}


/*******************************************************************************************************
*                                                                                                      *
*                                            Commands                                                  *
*                                                                                                      *
*******************************************************************************************************/

/*
static void xhci_NoOp_Command(xhci_t* x)
{
    xhci_cmd_linkTRB_t cmdNoOp = {0};
    cmdNoOp.TRBtype = TRB_TYPE_NOOP; // 6.4.3.1 No Op Command TRB
    xhci_enqueueCommand(x, &cmdNoOp);
    xhci_setEnqueueCommandPtr(x);
}
*/

static xhci_LinkTRB_t* xhci_Enable_Slot_Command(xhci_t* x)
{
    printf("\nxhci_Enable_Slot_Command");

    xhci_LinkTRB_t cmdEnSlot = { 0 };
    cmdEnSlot.TRBtype = TRB_TYPE_ENABLE_SLOT; // 6.4.3.2 Enable Slot Command TRB

    xhci_LinkTRB_t* cmdPtr = xhci_enqueueCommand(x, &cmdEnSlot);
    xhci_setEnqueueCommandPtr(x);
    return cmdPtr;
}

static void xhci_Disable_Slot_Command(xhci_t* x, uint8_t slotNr)
{
    xhci_cmd_DeviceTRB_t cmdDisSlot = {0};
    cmdDisSlot.TRBtype = TRB_TYPE_DISABLE_SLOT; // 6.4.3.3 Disable Slot Command TRB
    cmdDisSlot.SlotID = slotNr;

    xhci_enqueueCommand(x, (xhci_LinkTRB_t*)&cmdDisSlot);
    xhci_setEnqueueCommandPtr(x);
}

static void xhci_Address_Device_Command(xhci_t* x, uint8_t slotNr, bool BSR)
{
    printf("\nxhci_Address_Device_Command BSR=%u", BSR);

    xhci_cmd_DeviceTRB_t cmdAddr = {0};
    cmdAddr.InputContextPtrLo = xhci_inputContextPhys(x, slotNr);
    cmdAddr.InputContextPtrHi = 0;
    cmdAddr.TRBtype = TRB_TYPE_ADDRESS_DEVICE; // 6.4.3.4 Address Device Command TRB
    cmdAddr.SlotID = slotNr;
    cmdAddr.BSR_DC = BSR; // BSR = 占쏙옙占쏙옙 USB SET_ADDRESS request, '1': no request

    xhci_enqueueCommand(x, (xhci_LinkTRB_t*)&cmdAddr);
    xhci_setEnqueueCommandPtr(x);
}

// [FIX] Halted 엔드포인트 복구 (xHCI 4.6.8 Reset Endpoint + 4.6.10 Set TR Dequeue Pointer)
// STALL(완료 코드 6) 등으로 엔드포인트가 Halted 상태가 되면 xHC는 이후 doorbell을 무시한다.
// 기존 코드에는 복구 경로가 없어서, EP0가 한 번 STALL되면 그 장치의 모든 제어 전송
// (키보드 LED SET_REPORT 등)이 매번 5초 타임아웃으로 실패했다.
static uint8_t xhci_getEndpointState(xhci_t* x, uint8_t slotNr, uint8_t DCI)
{
    if (!x->devContextPtr[slotNr-1]) return 0;
    return xhci_outEndpoint(x, slotNr, DCI)->epState;
}

static void xhci_recoverHaltedEndpoint(xhci_t* x, uint8_t slotNr, uint8_t DCI)
{
    uint8_t stateBefore = xhci_getEndpointState(x, slotNr, DCI);
    static DWORD s_recoverLogCnt = 0;
    s_recoverLogCnt++;
    if (s_recoverLogCnt <= 8 || (s_recoverLogCnt % 500U) == 0)
        DebugLog_Write("XHCI", "RECOVER_HALTED slot=%u dci=%u epState=%u cnt=%u", slotNr, DCI, stateBefore, s_recoverLogCnt);

    // 1) Reset Endpoint: Halted -> Stopped (TSP=0: 데이터 토글/시퀀스도 리셋)
    xhci_cmd_ResetEndpointTRB_t cmdReset = {0};
    cmdReset.TRBtype    = TRB_TYPE_RESET_EP;
    cmdReset.TSP        = 0;
    cmdReset.EndpointID = DCI;
    cmdReset.SlotID     = slotNr;
    xhci_enqueueCommand(x, (xhci_LinkTRB_t*)&cmdReset);
    xhci_setEnqueueCommandPtr(x);
    xhci_ringDoorbellAndWait_HC(x);

    // 2) Set TR Dequeue Pointer: 남아 있는 미처리 TRB(STALL된 TD의 Data/Status 단계)를
    //    건너뛰고, 소프트웨어 enqueue 위치와 현재 Producer Cycle State로 링을 다시 맞춘다.
    uintptr_t enqPhys = paging_getPhysAddr(x->slots[slotNr-1]->endpoints[DCI-1].virtEnqTransferRingPtr);
    xhci_TR_DequeuePointerTRB_t cmdDeq = {0};
    cmdDeq.NewTRDeqPtrLo = (uint32_t)(enqPhys & ~0xFULL) |
                           (x->slots[slotNr-1]->endpoints[DCI-1].TransferRingProducerCycleState ? 1U : 0U); // DCS
    cmdDeq.NewTRDeqPtrHi = (uint32_t)(((uint64_t)enqPhys) >> 32);
    cmdDeq.TRBtype       = TRB_TYPE_SET_TR_DEQUEUE;
    cmdDeq.EndpointID    = DCI;
    cmdDeq.SlotID        = slotNr;
    xhci_enqueueCommand(x, (xhci_LinkTRB_t*)&cmdDeq);
    xhci_setEnqueueCommandPtr(x);
    xhci_ringDoorbellAndWait_HC(x);

    __atomic_store_n(&x->slots[slotNr-1]->endpoints[DCI-1].pendingTransfer, false, __ATOMIC_RELEASE);
}

static bool xhci_stopAndFlushEndpoint(xhci_t* x, uint8_t slotNr, uint8_t DCI, bool silent)
{
    uint8_t state = xhci_getEndpointState(x, slotNr, DCI);
    if (!silent)
        DebugLog_Write("XHCI", "STOP_FLUSH_BEGIN slot=%u dci=%u epState=%u", slotNr, DCI, state);
    if (state == 2) // Halted
    {
        xhci_recoverHaltedEndpoint(x, slotNr, DCI);
        return true;
    }
    if (state == 1) // Running -> Stop Endpoint first so in-flight DMA stops before freeing TDBuffer
    {
        xhci_cmd_StopEndpointTRB_t cmdStop = {0};
        cmdStop.TRBtype    = TRB_TYPE_STOP_EP;
        cmdStop.SlotID     = slotNr;
        cmdStop.EndpointID = DCI;
        cmdStop.SP         = 0;
        xhci_enqueueCommand(x, (xhci_LinkTRB_t*)&cmdStop);
        xhci_setEnqueueCommandPtr(x);
        xhci_ringDoorbellAndWait_HC(x);
    }

    state = xhci_getEndpointState(x, slotNr, DCI);
    if (state == 2) // Became Halted while stopping
    {
        xhci_recoverHaltedEndpoint(x, slotNr, DCI);
        return true;
    }
    if (state == 3) // Stopped -> advance TR Dequeue Pointer past the timed-out TRB
    {
        xhci_endpoint_t* ep = &x->slots[slotNr-1]->endpoints[DCI-1];
        uintptr_t enqPhys = paging_getPhysAddr(ep->virtEnqTransferRingPtr);

        // The stopped endpoint tells how far the xHC came. Past the end: the transfer is done and
        // only its event is missing.
        xhci_endpointContext_t* out = xhci_outEndpoint(x, slotNr, DCI);
        uint64_t deqPhys = ((uint64_t)out->TRdequeuePtrHi << 32) | ((uint64_t)out->TRdequeuePtrLo << 4);
        if (!silent)
        {
            bool consumed = ep->tdFirst != 0 && (deqPhys == enqPhys || deqPhys == ep->tdLast + sizeof(xhci_xfer_NormalTRB_t));
            if (ep->pendingTransfer)
                DebugLog_Write("XHCI", "%s slot=%u dci=%u deq=0x%lX first=0x%lX last=0x%lX enq=0x%lX", consumed ? "LOST_EVENT" : "NOT_DONE",
                               slotNr, DCI, deqPhys, (uint64_t)ep->tdFirst, (uint64_t)ep->tdLast, (uint64_t)enqPhys);
            if (consumed && ep->pendingTransfer && !ep->tdDone)
            {
                ep->transferError = 1;
                ep->transferResidual = 0;
                ep->tdDone = true;
            }
        }
        xhci_TR_DequeuePointerTRB_t cmdDeq = {0};
        cmdDeq.NewTRDeqPtrLo = (uint32_t)(enqPhys & ~0xFULL) |
                               (x->slots[slotNr-1]->endpoints[DCI-1].TransferRingProducerCycleState ? 1U : 0U);
        cmdDeq.NewTRDeqPtrHi = (uint32_t)(((uint64_t)enqPhys) >> 32);
        cmdDeq.TRBtype       = TRB_TYPE_SET_TR_DEQUEUE;
        cmdDeq.EndpointID    = DCI;
        cmdDeq.SlotID        = slotNr;
        xhci_enqueueCommand(x, (xhci_LinkTRB_t*)&cmdDeq);
        xhci_setEnqueueCommandPtr(x);
        xhci_ringDoorbellAndWait_HC(x);
        __atomic_store_n(&x->slots[slotNr-1]->endpoints[DCI-1].pendingTransfer, false, __ATOMIC_RELEASE);
        return true;
    }
    DebugLog_Write("XHCI", "STOP_FLUSH_FAIL slot=%u dci=%u epState=%u", slotNr, DCI, state);
    return false;
}

static uint8_t xhci_find_port_idx_for_hcport(xhci_t* x, const hc_port_t* target)
{
    if (!x || !target) return 0xFF;
    for (uint8_t i = 0; i < MAX_HC_PORTS && i < x->hc.ports.size; i++)
    {
        if (x->hc.ports.data[i] == target)
            return i;
    }
    return 0xFF;
}

static void xhci_compute_hub_routing(xhci_t* x, usb_device_t* parentHub, uint8_t hubPort,
                                     uint32_t* outRoute, uint8_t* outRootPort,
                                     uint8_t* outTtSlot, uint8_t* outTtPort, uint8_t* outMtt)
{
    uint32_t route = 0;
    uint8_t rootPort1Based = 1;
    uint8_t ttSlot = 0, ttPort = 0, mtt = 0;

    uint8_t chainPorts[6];
    int depth = 0;
    if (hubPort > 0)
        chainPorts[depth++] = (hubPort > 15) ? 15 : hubPort;

    usb_device_t* curHub = parentHub;
    hc_port_t* curPort = (curHub && curHub->port) ? (hc_port_t*)curHub->port->data : 0;
    usb_device_t* hsTtHub = 0;
    uint8_t hsTtChildPort = hubPort;

    while (curPort && curPort->parentHub != 0 && depth < 6)
    {
        if (!hsTtHub && curHub && curHub->speed == USB_HIGHSPEED)
        {
            hsTtHub = curHub;
            hsTtChildPort = (curHub == parentHub) ? hubPort : chainPorts[depth - 1];
        }
        chainPorts[depth++] = (curPort->hubPort > 15) ? 15 : curPort->hubPort;
        curHub = curPort->parentHub;
        curPort = (curHub && curHub->port) ? (hc_port_t*)curHub->port->data : 0;
    }
    if (!hsTtHub && curHub && curHub->speed == USB_HIGHSPEED)
    {
        hsTtHub = curHub;
        hsTtChildPort = (curHub == parentHub) ? hubPort : chainPorts[depth - 1];
    }

    if (curPort)
    {
        uint8_t rpIdx = xhci_find_port_idx_for_hcport(x, curPort);
        if (rpIdx < x->hc.rootPortCount)
            rootPort1Based = (uint8_t)(rpIdx + 1);
    }

    /* Route String nibble [3:0] = Tier 1 (port on root hub), [7:4] = Tier 2, ... (up to 5 hub tiers) */
    int shift = 0;
    for (int i = depth - 1; i >= 0 && shift < 20; i--, shift += 4)
        route |= ((uint32_t)(chainPorts[i] & 0xFU)) << shift;

    if (hsTtHub && hsTtHub->port && hsTtHub->port->data)
    {
        uint8_t hubPortIdx = xhci_find_port_idx_for_hcport(x, (hc_port_t*)hsTtHub->port->data);
        if (hubPortIdx < MAX_HC_PORTS)
        {
            uint8_t s = x->portSlotLink[hubPortIdx].slotNr;
            if (s > 0 && s <= MAX_HC_SLOTS)
            {
                ttSlot = s;
                ttPort = hsTtChildPort;
                mtt = (hsTtHub->usbProtocol == 2) ? 1 : 0;
            }
        }
    }

    *outRoute    = route;
    *outRootPort = rootPort1Based;
    *outTtSlot   = ttSlot;
    *outTtPort   = ttPort;
    *outMtt      = mtt;
}

void xhci_configureHubSlot(usb_device_t* hubDev, uint8_t numPorts, uint8_t ttt, uint8_t mtt)
{
    if (!hubDev || !hubDev->port || hubDev->port->type != &USB_XHCI || !hubDev->port->data)
        return;
    hc_port_t* hp = (hc_port_t*)hubDev->port->data;
    xhci_t* x = (xhci_t*)hp->hc;
    if (!x) return;
    uint8_t portNr = xhci_find_port_idx_for_hcport(x, hp);
    if (portNr >= MAX_HC_PORTS) return;
    uint8_t slotNr = x->portSlotLink[portNr].slotNr;
    if (slotNr == 0 || slotNr == 0xFF || slotNr > MAX_HC_SLOTS) return;

    xhci_InputContext_t* inputContext = x->devInputContextPtr[slotNr - 1];
    xhci_slotContext_t* pSlot = &(inputContext->DC.slotContext);
    pSlot->hub = 1;
    pSlot->numberOfPorts = numPorts;
    pSlot->TTT = (hubDev->speed == USB_HIGHSPEED) ? (ttt & 0x3U) : 0;
    pSlot->MTT = (hubDev->speed == USB_HIGHSPEED && mtt) ? 1 : 0;

    if (xhci_outSlot(x, slotNr)->slotState >= 3)
    {
        uint32_t savedA = inputContext->ICC.A;
        uint32_t savedD = inputContext->ICC.D;
        uint8_t outEntries = xhci_outSlot(x, slotNr)->contextEntries;
        if (pSlot->contextEntries < outEntries) pSlot->contextEntries = outEntries;
        inputContext->ICC.D = 0;
        inputContext->ICC.A = BIT(0);
        xhci_Evaluate_Context_Command(x, slotNr);
        xhci_ringDoorbellAndWait_HC(x);
        inputContext->ICC.A = savedA;
        inputContext->ICC.D = savedD;
    }
    DebugLog_Write("XHCI", "HUB_CFG slot=%u speed=%u ports=%u ttt=%u mtt=%u state=%u",
                   slotNr, (unsigned)hubDev->speed, numPorts, pSlot->TTT, pSlot->MTT,
                   xhci_outSlot(x, slotNr)->slotState);
}

bool xhci_setupHubChildDevice(hc_t* hc, uint8_t portNumber, usb_speed_t speed, usb_device_t* parentHub, uint8_t hubPort)
{
    xhci_t* x = (xhci_t*)hc;
    if (!x || portNumber >= MAX_HC_PORTS || !parentHub) return false;

    uint32_t route = 0;
    uint8_t rootPort = 1, ttSlot = 0, ttPort = 0, mtt = 0;
    xhci_compute_hub_routing(x, parentHub, hubPort, &route, &rootPort, &ttSlot, &ttPort, &mtt);

    if (x->portSlotLink[portNumber].slotNr != 0xFF && x->portSlotLink[portNumber].slotNr > 0 &&
        x->portSlotLink[portNumber].slotNr <= MAX_HC_SLOTS)
    {
        xhci_Disable_Slot_Command(x, x->portSlotLink[portNumber].slotNr);
        xhci_ringDoorbellAndWait_HC(x);
        x->portSlotLink[portNumber].slotNr = 0xFF;
    }

    x->portSlotLink[portNumber].cmdPtr = xhci_Enable_Slot_Command(x);
    xhci_ringDoorbellAndWait_HC(x);
    uint8_t slotNr = x->portSlotLink[portNumber].slotNr;
    if (slotNr == 0xFF || slotNr == 0 || slotNr > MAX_HC_SLOTS)
    {
        DebugLog_Write("XHCI", "HUB_CHILD_ENSLOT_FAIL port=%u hubPort=%u err=%u",
                       portNumber, hubPort, xhciLastCommandError);
        return false;
    }

    xhciSlotCount++;
    xhci_InputContext_t* inputContext = x->devInputContextPtr[slotNr - 1];
    memset(inputContext, 0, sizeof(xhci_InputContext_t));
    xhci_resetSlot(x, slotNr);

    inputContext->ICC.A = BIT(0) | BIT(1);
    inputContext->ICC.D = 0;
    inputContext->DC.slotContext.routeString       = route & 0xFFFFFU;
    inputContext->DC.slotContext.speed             = speed;
    inputContext->DC.slotContext.contextEntries    = 1;
    inputContext->DC.slotContext.rootHubPortNumber = rootPort;
    inputContext->DC.slotContext.usbDeviceAddress  = 0;
    if (speed == USB_LOWSPEED || speed == USB_FULLSPEED)
    {
        inputContext->DC.slotContext.TThubSlotID  = ttSlot;
        inputContext->DC.slotContext.TTportNumber = ttPort;
        inputContext->DC.slotContext.MTT          = mtt;
    }

    xhci_endpointContext_t* pEP = inputContext->DC.endpointContext;
    switch (speed)
    {
        case USB_LOWSPEED: case USB_FULLSPEED: pEP[0].maxPacketSize = 8; break;
        case USB_HIGHSPEED:                    pEP[0].maxPacketSize = 64; break;
        case USB_SUPERSPEED: default:          pEP[0].maxPacketSize = 512; break;
    }

    hc_port_t* hp = hc_getPort(hc, portNumber);
    if (hp) hp->data = (void*)(uintptr_t)(portNumber + 1);

    xhci_Address_Device_Command(x, slotNr, 1); // BSR=1
    xhci_ringDoorbellAndWait_HC(x);
    xhciSetupCount++;

    DebugLog_Write("XHCI", "HUB_CHILD port=%u hubPort=%u slot=%u speed=%u route=0x%X root=%u tt=%u/%u",
                   portNumber, hubPort, slotNr, (unsigned)speed, route, rootPort, ttSlot, ttPort);
    return true;
}

void xhci_destroyHubChildDevice(hc_t* hc, uint8_t portNumber)
{
    xhci_t* x = (xhci_t*)hc;
    if (!x || portNumber >= MAX_HC_PORTS) return;
    uint8_t slotNr = x->portSlotLink[portNumber].slotNr;
    if (slotNr > 0 && slotNr <= MAX_HC_SLOTS)
    {
        xhci_Disable_Slot_Command(x, slotNr);
        xhci_ringDoorbellAndWait_HC(x);
        memset(x->devContextPtr[slotNr - 1], 0, 32 * x->contextSize);
        xhci_resetSlotRings(x, slotNr);
    }
    x->portSlotLink[portNumber].slotNr = 0xFF;
    x->portSlotLink[portNumber].cmdPtr = 0;
}

static void xhci_Configure_Endpoint_Command(xhci_t* x, uint8_t slotNr, bool DC)
{
    xhci_cmd_DeviceTRB_t cmdConfigEP = {0};
    cmdConfigEP.InputContextPtrLo = xhci_inputContextPhys(x, slotNr);
    cmdConfigEP.InputContextPtrHi = 0;
    cmdConfigEP.TRBtype = TRB_TYPE_CONFIGURE_EP; // 6.4.3.5 Configure Endpoint Command TRB
    cmdConfigEP.SlotID = slotNr;
    cmdConfigEP.BSR_DC = DC; // not deconfigure

    xhci_enqueueCommand(x, (xhci_LinkTRB_t*)&cmdConfigEP);
    xhci_setEnqueueCommandPtr(x);
}

// Reconfigure a single endpoint (e.g. UVC/UAC Isoch AltSetting switch after SET_INTERFACE)
void xhci_reconfigureEndpoint(usb_device_t* dev, usb_endpoint_t* ep)
{
    if (!dev || !dev->port || dev->port->type != &USB_XHCI || !ep)
        return;
    hc_port_t* hc_port = (hc_port_t*)dev->port->data;
    if (!hc_port || !hc_port->hc)
        return;
    xhci_t* x = (xhci_t*)hc_port->hc;
    uint8_t portNr = (uint8_t)(size_t)hc_port->data;
    if (portNr == 0 || portNr > MAX_HC_PORTS)
        return;
    uint8_t slotNr = x->portSlotLink[portNr - 1].slotNr;
    if (slotNr == 0 || slotNr == 0xFF || !x->slots[slotNr - 1] || !x->devInputContextPtr[slotNr - 1])
        return;

    uint8_t dci = calculateDCI(ep);
    if (dci < 2 || dci > NUM_ENDPOINTS)
        return;

    uint8_t epSt = xhci_getEndpointState(x, slotNr, dci);
    if (epSt == 1 || epSt == 2)
        xhci_stopAndFlushEndpoint(x, slotNr, dci, false);

    usb_lock(&x->ringLock); // the input context is shared by all endpoints of the slot
    xhci_InputContext_t* inputContext = x->devInputContextPtr[slotNr - 1];
    inputContext->ICC.D = BIT(dci);
    inputContext->ICC.A = BIT(0) | BIT(dci);
    if (inputContext->DC.slotContext.contextEntries < dci)
        inputContext->DC.slotContext.contextEntries = dci;

    updateEndpointInformation(x, slotNr, ep);
    xhci_endpointContext_t* pEP = inputContext->DC.endpointContext;
    if (ep->type == EP_BULK || ep->type == EP_CONTROL)
        pEP[dci - 1].interval = 0;
    else
        pEP[dci - 1].interval = xhci_periodic_interval(dev, ep);

    xhci_Configure_Endpoint_Command(x, slotNr, false);
    xhci_ringDoorbellAndWait_HC(x);

    inputContext->ICC.D = 0;
    usb_unlock(&x->ringLock);
    DebugLog_Write("XHCI", "RECFG_EP slot=%u dci=%u mps=%u burst=%u esit=%u iv=%u st=%u",
                   slotNr, dci, (unsigned)pEP[dci - 1].maxPacketSize,
                   (unsigned)pEP[dci - 1].maxBurstSize, (unsigned)pEP[dci - 1].maxESITPayload,
                   (unsigned)pEP[dci - 1].interval, (unsigned)xhci_getEndpointState(x, slotNr, dci));
}

// CLEAR_FEATURE(ENDPOINT_HALT) sets the device back to DATA0. The controller keeps its own
// toggle/sequence number, which only starts again when the endpoint is dropped and added.
void xhci_resetEndpointToggle(usb_device_t* dev, usb_endpoint_t* ep)
{
    if (!dev || dev->gone || !ep || ep->type == EP_CONTROL)
        return;
    usb_lock(&ep->lock); // no transfer may be on the ring
    xhci_reconfigureEndpoint(dev, ep); // also takes a kept receive off the ring
    ep->rxArmed = false;
    usb_unlock(&ep->lock);
}

static void xhci_Evaluate_Context_Command(xhci_t* x, uint8_t slotNr)
{
    xhci_cmd_DeviceTRB_t cmdEvalContext = {0};
    cmdEvalContext.InputContextPtrLo = xhci_inputContextPhys(x, slotNr);
    cmdEvalContext.InputContextPtrHi = 0;
    cmdEvalContext.TRBtype = TRB_TYPE_EVALUATE_CTX; // 6.4.3.6 Evaluate Context Command TRB
    cmdEvalContext.SlotID = slotNr;

    xhci_enqueueCommand(x, (xhci_LinkTRB_t*)&cmdEvalContext);
    xhci_setEnqueueCommandPtr(x);
}



/*
static void xhci_Stop_Endpoint_Command(xhci_t* x, uint8_t slotNr, uint8_t DCI, bool Suspend)
{
    xhci_cmd_StopEndpointTRB_t cmdStop = {0};
    cmdStop.TRBtype = TRB_TYPE_STOP_EP; // 6.4.3.8 Stop Endpoint Command TRB
    cmdStop.SlotID = slotNr;
    cmdStop.EndpointID = DCI;
    cmdStop.SP = Suspend;

    xhci_enqueueCommand(x, (xhci_LinkTRB_t*)&cmdStop);
    xhci_setEnqueueCommandPtr(x);
}
*/



static void xhci_Reset_Device_Command(xhci_t* x, uint8_t slotNr)
{
    xhci_cmd_DeviceTRB_t cmdReset = {0};
    cmdReset.TRBtype = TRB_TYPE_RESET_DEVICE; // 6.4.3.10 Reset Device Command TRB
    cmdReset.SlotID = slotNr;

    xhci_enqueueCommand(x, (xhci_LinkTRB_t*)&cmdReset);
    xhci_setEnqueueCommandPtr(x);
}


/*******************************************************************************************************
*                                                                                                      *
*                                            Transactions                                              *
*                                                                                                      *
*******************************************************************************************************/

typedef struct
{
    xhci_xfer_NormalTRB_t* TD;
    void*  TDBuffer;
    void*  TDBufferAlloc;
    void*  inBuffer;
    size_t inLength;
    size_t outLength;
} xhci_transaction_t;

/* Allocate a DMA buffer guaranteed not to cross a 64KB physical boundary (xHCI 4.11.5.1) */
static void* xhci_alloc_dma_buf(size_t length, void** outAlloc)
{
    *outAlloc = 0;
    if (length == 0) return 0;
    void* base = AllocateMemory(length);
    if (!base) return 0;
    uint64_t phys = (uint64_t)paging_getPhysAddr(base);
    if (length <= 32768 && ((phys & 0xFFFFULL) + (uint64_t)length) > 0x10000ULL)
    {
        FreeMemory(base);
        void* big = AllocateMemory(length + 65536ULL);
        if (!big) return 0;
        uint64_t bPhys = (uint64_t)paging_getPhysAddr(big);
        uint64_t rem = 0x10000ULL - (bPhys & 0xFFFFULL);
        uint64_t off = (rem < (uint64_t)length) ? rem : 0ULL;
        *outAlloc = big;
        return (void*)((uintptr_t)big + (uintptr_t)off);
    }
    *outAlloc = base;
    return base;
}

void xhci_setupTransfer(usb_transfer_t* transfer)
{
    transfer->data = 0;

    // [FIX] EP0 링은 장치당 하나뿐인데 열거, LED 워커, MSD 리셋 등이 동시에 제어 전송을
    // 만들 수 있다. Setup/Data/Status TRB가 섞이지 않도록 construct~destruct 전체를 잠근다.
    if (transfer->type == USB_CONTROL)
    {
        xhci_t* xl = (xhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
        usb_lock(&xl->ringLock);
    }

  #ifdef _XHCI_DIAGNOSIS_
    printf("\nxhci_setupTransfer");
    xhci_t* x = (xhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    uint8_t slotNr = (uint8_t)(size_t)((hc_port_t*)transfer->device->port->data)->data;
    printf("\nbefore Xfer: ");
    xhci_showStates(x, slotNr, slotNr-1);
  #endif
}

uint8_t xhci_setupTransaction(usb_transfer_t* transfer, usb_transaction_t* uTransaction, bool toggle, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t index, uint16_t length)
{
  #ifdef _XHCI_DIAGNOSIS_
    printf("\nxhci_setupTransaction. req = %u hiVal = %u loVal = %u", req, hiVal, loVal);
  #endif

    xhci_t* x = (xhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    uint8_t portNr = (uint8_t)(size_t)((hc_port_t*)transfer->device->port->data)->data;
    uint8_t slotNr = x->portSlotLink[portNr - 1].slotNr;
    if (slotNr == 0xFF || slotNr == 0x00) // no valid slot
        return loVal;

    bool isSetAddress = (type == 0x00 && req == 5 && index == 0 && length == 0);
    bool isSetConfig  = (type == 0x00 && req == 9);
    transfer->data = (void*)(uintptr_t)(isSetAddress ? 5 : 0);

    if (isSetAddress) // SET_ADDRESS (Standard Device Request bmRequestType=0x00, bRequest=5)
    {
        // Sync EP0 Input Context TR Dequeue Pointer & DCS with current software EP0 enqueue pointer!
        uintptr_t ep0DeqPhys = paging_getPhysAddr(x->slots[slotNr-1]->endpoints[0].virtEnqTransferRingPtr);
        x->devInputContextPtr[slotNr-1]->ICC.A = BIT(0) | BIT(1);
        x->devInputContextPtr[slotNr-1]->ICC.D = 0;
        x->devInputContextPtr[slotNr-1]->DC.endpointContext[0].TRdequeuePtrLo = (uint32_t)(ep0DeqPhys >> 4);
        x->devInputContextPtr[slotNr-1]->DC.endpointContext[0].TRdequeuePtrHi = (uint32_t)(((uint64_t)ep0DeqPhys) >> 32);
        x->devInputContextPtr[slotNr-1]->DC.endpointContext[0].dcs =
            x->slots[slotNr-1]->endpoints[0].TransferRingProducerCycleState ? 1 : 0;

        xhci_Address_Device_Command(x, slotNr, 0); // SlotNr for usb Device Address
        xhci_ringDoorbellAndWait_HC(x);

        // wait for xHC Addressed State (2)
        if (xhci_outSlot(x, slotNr)->slotState < 2)
        {
            printf("\nAddress Device Command failed, current xHc slot state: %u", xhci_outSlot(x, slotNr)->slotState);
        }

      #ifdef _XHCI_DIAGNOSIS_
        printf("\nAfter Address Dev Cmd - slotContext.usbDeviceAddress: %u", xhci_outSlot(x, slotNr)->usbDeviceAddress);
      #endif

        return xhci_outSlot(x, slotNr)->usbDeviceAddress;
    }

    else if (isSetConfig) // SET_CONFIGURE (Standard Device Request bmRequestType=0x00, bRequest=9)
    {
      #ifdef _XHCI_DIAGNOSIS_
        printf("\nxhci: SET CONFIGURE");
      #endif
        if (transfer->device->usbClass == 0x09)
        {
            usb_hub_t* hub = (usb_hub_t*)transfer->device->hub;
            if (hub)
            {
                uint8_t nports = hub->hubDesc.numberPorts;
                uint8_t ttt = (uint8_t)hub->hubDesc.ttThinkTime;
                uint8_t mtt = (transfer->device->usbProtocol == 2) ? 1 : 0;
                xhci_configureHubSlot(transfer->device, nports, ttt, mtt);
            }
        }
        xhci_Configure_Endpoint_Command(x, slotNr, false);
        xhci_ringDoorbellAndWait_HC(x);

        // wait for xHC Configured State (3)
        if (xhci_outSlot(x, slotNr)->slotState < 3)
        {
            printf("\nSwitching to xHC Configured State failed! Current xHC State: %u", x->slots[slotNr-1]->slotState);
        }

      #ifdef _XHCI_DIAGNOSIS_
        xhci_showStates(x, slotNr, slotNr-1);
        xhci_endpointContext_t* pEPo = xhci_outEndpoint(x, slotNr, 1); // diagnosis, 32 byte entries only
        for (uint8_t i=0; i<5;i++)
        {
            //printf("\nEP %u Context-Input:  type %u TRDeq %X dcs %u", i, pEP[i].epType,  pEP[i].TRdequeuePtrLo<<4,  pEP[i].dcs);
            printf("\nEP %u Context-Output: type %u TRDeq %X dcs %u", i, pEPo[i].epType, pEPo[i].TRdequeuePtrLo<<4, pEPo[i].dcs);
        }
      #endif
    }

    xhci_transaction_t* xTransaction = uTransaction->data = AllocateMemory(sizeof(xhci_transaction_t));
    xTransaction->inBuffer = 0;
    xTransaction->inLength = 0;
    xTransaction->outLength = 0;
    xTransaction->TDBuffer = 0;
    xTransaction->TDBufferAlloc = 0;

    xhci_xfer_SetupStageTRB_t TD = { 0 };
    TD.TRBtype = TRB_TYPE_SETUP_STAGE;
    TD.transferLength = 8;
    TD.IOC = 0; // We want an interrupt only from last transaction
    TD.IDT = 1; // This bit shall be set to 占쏙옙占쏙옙in a Setup Stage TRB. It specifies that the Parameter component of this TRB contains Setup Data.

    TD.bmRequestType = type;
    TD.bRequest = req;
    TD.wValue = (hiVal << 8) | loVal;
    TD.wIndex = index;
    TD.wLength = length;

    // EP0
    uint8_t DCI = calculateDCI(transfer->endpoint);

    TD.cycle = x->slots[slotNr-1]->endpoints[DCI-1].TransferRingProducerCycleState;

    TD.IntTarget = 0;
    TD.TRT = (length == 0) ? 0 : 3; // 0=No Data Stage, 3=IN Data Stage (fixed to 2 in xhci_outTransaction if OUT)

    xTransaction->TD = xhci_enqueueTransfer(x, (xhci_xfer_NormalTRB_t*)&TD, slotNr, DCI);

    return loVal;
}

void xhci_inTransaction(usb_transfer_t* transfer, usb_transaction_t* uTransaction, bool toggle, void* buffer, size_t length, uint16_t remainingIn)
{
  #ifdef _XHCI_DIAGNOSIS_
    printf("\nxhci_inTransaction len=%u remaining=%u", length, remainingIn);
  #endif

    if ((uintptr_t)transfer->data == 5) // SET_ADDRESS
        return;

    xhci_t* x = (xhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    uint8_t portNr = (uint8_t)(size_t)((hc_port_t*)transfer->device->port->data)->data; // TODO: check
    uint8_t slotNr = x->portSlotLink[portNr - 1].slotNr;
    if (slotNr == 0xFF || slotNr == 0x00) // no valid slot
        return;

    xhci_transaction_t* xTransaction = uTransaction->data = AllocateMemory(sizeof(xhci_transaction_t));
    if (!xTransaction)
        return;
    xTransaction->inBuffer = buffer;
    xTransaction->inLength = length;
    xTransaction->outLength = 0;
    xTransaction->TDBuffer = 0;
    xTransaction->TDBufferAlloc = 0;

    xhci_xfer_DataStageTRB_t TD = { 0 };
    TD.DIR = 1; // 0 = OUT, 1 = IN
    TD.IOC = 0; // We want an interrupt only from last transaction
    TD.ISP = 1;
    TD.CH  = 0;
    TD.IDT = 0;
    TD.IntTarget = 0;
    TD.TDsize = remainingIn;
    TD.transferLength = length;
    TD.NS = 0;
    TD.ENT = 0;

    if (buffer != 0) // In transaction
    {
        // Control EP0 uses DATA_STAGE; Bulk/Interrupt use NORMAL; Isochronous uses ISOCH!
        if (transfer->type == USB_CONTROL)
            TD.TRBtype = TRB_TYPE_DATA_STAGE;
        else if (transfer->type == USB_ISOCHRONOUS)
        {
            TD.TRBtype = TRB_TYPE_ISOCH;
            TD.DIR = 0; // Bit 16 is TLBPC in Isoch TRB (xHCI 6.4.1.3)
            ((uint32_t*)&TD)[3] |= (1U << 31); // SIA = 1 (Start Isoch ASAP)
            // xHCI 4.11.2.3: Isoch TD Transfer Size must be <= Max ESIT Payload
            uint16_t rawMps = transfer->endpoint ? transfer->endpoint->mps : 0;
            uint32_t maxEsit = (uint32_t)(rawMps & 0x07FFU) * (1U + (uint32_t)((rawMps >> 11) & 0x03U));
            if (maxEsit > 0 && length > maxEsit)
            {
                length = maxEsit;
                TD.transferLength = length;
                xTransaction->inLength = length;
            }
        }
        else
            TD.TRBtype = TRB_TYPE_NORMAL;

        xTransaction->TDBuffer = xhci_alloc_dma_buf(length, &xTransaction->TDBufferAlloc);
        if (!xTransaction->TDBuffer)
            return;
        if (transfer->type != USB_BULK) // bulk copies only the received bytes, see xhci_waitForTransfer
            memset(xTransaction->TDBuffer, 0, length);

        uint64_t bufPhys = (uint64_t)paging_getPhysAddr(xTransaction->TDBuffer);
        TD.dataBufferPtrLo = (uint32_t)(bufPhys & 0xFFFFFFFFULL);
        TD.dataBufferPtrHi = (uint32_t)(bufPhys >> 32);
    }
    else // Status transaction
    {
      #ifdef _XHCI_DIAGNOSIS_
        printf("\nxhci_inTransaction - Status transaction");
      #endif

        TD.TRBtype = TRB_TYPE_STATUS_STAGE;
    }

    uint8_t DCI = calculateDCI(transfer->endpoint);
    TD.cycle = x->slots[slotNr-1]->endpoints[DCI-1].TransferRingProducerCycleState;
    xTransaction->TD = xhci_enqueueTransfer(x, (xhci_xfer_NormalTRB_t*)&TD, slotNr, DCI);
}

void xhci_outTransaction(usb_transfer_t* transfer, usb_transaction_t* uTransaction, bool toggle, const void* buffer, size_t length, uint16_t remainingOut)
{
  #ifdef _XHCI_DIAGNOSIS_
    printf("\nxhci_outTransaction");
  #endif

    if ((uintptr_t)transfer->data == 5) // SET_ADDRESS
        return;

    xhci_t* x = (xhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    uint8_t portNr = (uint8_t)(size_t)((hc_port_t*)transfer->device->port->data)->data;
    uint8_t slotNr = x->portSlotLink[portNr - 1].slotNr;
    if (slotNr == 0xFF || slotNr == 0x00) // no valid slot
        return;

    xhci_transaction_t* xTransaction = uTransaction->data = AllocateMemory(sizeof(xhci_transaction_t));
    if (!xTransaction)
        return;
    xTransaction->inBuffer = 0;
    xTransaction->inLength = 0;
    xTransaction->outLength = (buffer != 0 && length != 0) ? length : 0;
    xTransaction->TDBuffer = 0;
    xTransaction->TDBufferAlloc = 0;

    if (transfer->transactions.tail)
    {
        usb_transaction_t* prevTransaction = transfer->transactions.tail->data;
        if (prevTransaction->type == USB_TT_SETUP) // Control followed by Out means: OUT Data Stage
        {
            xhci_transaction_t* prevXTransaction = prevTransaction->data;
            if (prevXTransaction && prevXTransaction->TD)
                ((xhci_xfer_SetupStageTRB_t*)prevXTransaction->TD)->TRT = 2; // OUT
        }
    }

    xhci_xfer_DataStageTRB_t TD = { 0 };
    TD.DIR = 0; // 0 = OUT, 1 = IN
    TD.IOC = 0; // We want an interrupt only from last transaction
    TD.ISP = 1;
    TD.CH  = 0;
    TD.IDT = 0;
    TD.IntTarget = 0;
    TD.TDsize = remainingOut;

    if (buffer != 0 && length != 0) // Out transaction
    {
        xTransaction->TDBuffer = xhci_alloc_dma_buf(length, &xTransaction->TDBufferAlloc);
        if (!xTransaction->TDBuffer)
            return;
        memcpy(xTransaction->TDBuffer, buffer, length);

        if (transfer->type == USB_CONTROL)
            TD.TRBtype = TRB_TYPE_DATA_STAGE;
        else if (transfer->type == USB_ISOCHRONOUS)
        {
            TD.TRBtype = TRB_TYPE_ISOCH;
            ((uint32_t*)&TD)[3] |= (1U << 31); // SIA = 1 (Start Isoch ASAP)
        }
        else
            TD.TRBtype = TRB_TYPE_NORMAL;

        TD.transferLength = length;
        uint64_t outPhys = (uint64_t)paging_getPhysAddr(xTransaction->TDBuffer);
        TD.dataBufferPtrLo = (uint32_t)(outPhys & 0xFFFFFFFFULL);
        TD.dataBufferPtrHi = (uint32_t)(outPhys >> 32);
    }
    else // Status transaction
    {
      #ifdef _XHCI_DIAGNOSIS_
        printf("\nxhci_outTransaction - Status transaction");
      #endif

        TD.TRBtype = TRB_TYPE_STATUS_STAGE;
    }

    uint8_t DCI = calculateDCI(transfer->endpoint);
    TD.cycle = x->slots[slotNr-1]->endpoints[DCI-1].TransferRingProducerCycleState;
    xTransaction->TD = xhci_enqueueTransfer(x, (xhci_xfer_NormalTRB_t*)&TD, slotNr, DCI);
}

void xhci_scheduleTransfer(usb_transfer_t* transfer)
{
  #ifdef _XHCI_DIAGNOSIS_
    printf("\nxhci_scheduleTransfer");
  #endif

    if ((uintptr_t)transfer->data == 5) // SET_ADDRESS
    {
      #ifdef _XHCI_DIAGNOSIS_
        printf("\tleft at once due to transfer->data == 5 <== SET_ADDRESS");
      #endif

      return;
    }

    xhci_t* x = (xhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    uint8_t portNr = (uint8_t) (size_t) ((hc_port_t*) transfer->device->port->data)->data;
    uint8_t slotNr = x->portSlotLink[portNr-1].slotNr;

    if (slotNr == 0xFF || slotNr == 0x00) // no valid slot
    {
        transfer->success = false;
        printf("\nNo valid slot!");
        return;
    }

    uint8_t DCI = calculateDCI(transfer->endpoint);

    xhci_endpoint_t* ep = &x->slots[slotNr-1]->endpoints[DCI-1];

    // Request interrupt from last transaction
    usb_transaction_t* lastTransaction = transfer->transactions.tail ? transfer->transactions.tail->data : 0;
    xhci_transaction_t* lastXTransaction = lastTransaction ? lastTransaction->data : 0;
    if (!lastXTransaction || !lastXTransaction->TD) // out of memory: there is nothing to wait for
    {
        if (ep->tdHeld) // take the unfinished transfer off the ring
        {
            ep->virtEnqTransferRingPtr = ep->tdHeld;
            ep->TransferRingProducerCycleState = ep->tdHeldCycle;
            ep->tdHeld = 0;
        }
        ep->tdOpen = false;
        ep->transferError = 5; // TRB error
        ep->pendingTransfer = false;
        transfer->success = false;
        return;
    }
    lastXTransaction->TD->IOC = 1;
    ep->tdOpen = false; // the transfer is complete on the ring

   //??? irq_resetCounter(x->irq);
    // [FIX] pendingTransfer는 xhci_enqueueTransfer()에서 TRB 기록 전에 이미 세워진다.
    // 여기서 다시 true를 쓰면 그 사이 도착한 완료(pending=false)를 덮어쓸 수 있으므로 제거.
    xhci_setEnqueueTransferPtr(x, slotNr, DCI);

  #ifdef _XHCI_DIAGNOSIS_
    if (transfer->type == USB_CONTROL) printf("\nDoorbell Device at slotNr.: %u DCI(ctrl): %u", slotNr, DCI);
    if (transfer->type == USB_BULK)    printf("\nDoorbell Device at slotNr.: %u DCI(bulk): %u type: %s",
                                                slotNr, DCI, "TODO: correct code!"/*transfer->device->endpoints[transfer->endpoint]->type ? "IN" : "OUT"*/);
  #endif

    x->slots[slotNr-1]->endpoints[DCI-1].timeTransfer = 0;//timer_getMilliseconds();
    xhci_ringDoorbell_Device(x, slotNr, DCI, 0);
}

bool xhci_pollTransfer(usb_transfer_t* transfer)
{
    if (!transfer || transfer->type != USB_INTERRUPT)
        return false;

    xhci_t* x = (xhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    uint8_t portNr = (uint8_t)(size_t)((hc_port_t*)transfer->device->port->data)->data;
    if (!x || portNr == 0 || portNr > MAX_HC_PORTS) return false;
    uint8_t slotNr = x->portSlotLink[portNr - 1].slotNr;
    if (slotNr == 0xFF || slotNr == 0) return false;
    if (transfer->device->gone) return false; // never put TRBs on the ring of an unplugged device
    uint8_t DCI = calculateDCI(transfer->endpoint);

    if (x->OpRegs->status & STS_EINT)
        x->OpRegs->status = STS_EINT;
    xhci_parseEvents(x);

    if (__atomic_load_n(&x->slots[slotNr - 1]->endpoints[DCI - 1].pendingTransfer, __ATOMIC_ACQUIRE))
        return false;

    bool ok = (x->slots[slotNr - 1]->endpoints[DCI - 1].transferError == 1 ||
               x->slots[slotNr - 1]->endpoints[DCI - 1].transferError == 13);

    // [FIX] 인터럽트 IN이 STALL/Babble 등으로 Halted 되면 재등록한 TRB가 영원히 처리되지
    // 않아 마우스/키보드가 완전히 멈춘다. 재등록 전에 엔드포인트를 복구한다.
    if (!ok)
    {
        uint8_t epSt = xhci_getEndpointState(x, slotNr, DCI);
        DebugLog_Write("XHCI", "POLL_ERR slot=%u dci=%u err=%u epState=%u",
                       slotNr, DCI, x->slots[slotNr - 1]->endpoints[DCI - 1].transferError, epSt);
        if (epSt == 2)
            xhci_recoverHaltedEndpoint(x, slotNr, DCI);
    }

    bool requeued = false;
    element* elem;
    for (elem = transfer->transactions.head; elem != 0; elem = elem->next)
    {
        xhci_transaction_t* tr = ((usb_transaction_t*)elem->data)->data;
        if (tr && tr->inBuffer && tr->TDBuffer && tr->inLength > 0)
        {
            requeued = true;
            if (ok) memcpy(tr->inBuffer, tr->TDBuffer, tr->inLength);
            // Re-enqueue Normal IN TRB for next periodic interrupt report
            xhci_xfer_DataStageTRB_t TD = { 0 };
            TD.TRBtype = TRB_TYPE_NORMAL;
            TD.DIR = 1;
            TD.IOC = 1;
            TD.ISP = 1;
            TD.transferLength = tr->inLength;
            TD.dataBufferPtrLo = paging_getPhysAddr(tr->TDBuffer);
            tr->TD = xhci_enqueueTransfer(x, (xhci_xfer_NormalTRB_t*)&TD, slotNr, DCI);
        }
    }
    x->slots[slotNr - 1]->endpoints[DCI - 1].tdOpen = false;
    // [FIX] 재등록한 경우 pending은 enqueue에서 이미 true. (기존처럼 여기서 다시 true를 쓰면
    // 그 사이 다른 코어가 처리한 완료를 덮어써 HID 입력이 영구 정지할 수 있음)
    if (!requeued)
        x->slots[slotNr - 1]->endpoints[DCI - 1].pendingTransfer = true;
    xhci_setEnqueueTransferPtr(x, slotNr, DCI);
    xhci_ringDoorbell_Device(x, slotNr, DCI, 0);
    transfer->success = ok;
    return ok;
}

void xhci_waitForTransfer(usb_transfer_t* transfer)
{
    if ((uintptr_t)transfer->data == 5) // SET_ADDRESS
        return;

    xhci_t* x = (xhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    uint8_t portNr = (uint8_t)(size_t)((hc_port_t*)transfer->device->port->data)->data;
    uint8_t slotNr = x->portSlotLink[portNr - 1].slotNr;
    if (slotNr == 0xFF || slotNr == 0x00)
        return;
    uint8_t DCI = calculateDCI(transfer->endpoint);

    transfer->success = true;
    bool timedOut = false;
    bool unplugged = false;
    QWORD startTick = GetTickCount();
    unsigned loops = 0;

    while (__atomic_load_n(&x->slots[slotNr - 1]->endpoints[DCI - 1].pendingTransfer, __ATOMIC_ACQUIRE))
    {
        if (x->OpRegs->status & STS_EINT)
            x->OpRegs->status = STS_EINT;
        xhci_parseEvents(x);
        if (!__atomic_load_n(&x->slots[slotNr - 1]->endpoints[DCI - 1].pendingTransfer, __ATOMIC_ACQUIRE))
            break;

        QWORD timeoutMs = (transfer->timeoutMs > 0) ? (QWORD)transfer->timeoutMs
                          : ((transfer->type == USB_ISOCHRONOUS) ? 150ULL : 5000ULL);
        // Only for the case that the tick stands still
        unsigned maxLoops = (transfer->type == USB_ISOCHRONOUS) ? 30000U : (timeoutMs > 5000ULL) ? 3000000U : 500000U;
        // Do not wait for the full timeout when the device has been unplugged
        unplugged = xhci_isUnplugged(x, transfer->device);
        if (unplugged)
        {
            transfer->success = false;
            timedOut = true;
            break;
        }
        if (GetTickCount() - startTick >= timeoutMs || loops >= maxLoops)
        {
            static QWORD s_lastIsoToTick = 0;
            QWORD nowT = GetTickCount();
            if ((transfer->timeoutMs == 0 || transfer->timeoutMs >= 1000U) &&
                (transfer->type != USB_ISOCHRONOUS || (nowT - s_lastIsoToTick) >= 500ULL))
            {
                if (transfer->type == USB_ISOCHRONOUS) s_lastIsoToTick = nowT;
                DebugLog_Write("XHCI", "XFER_TIMEOUT slot=%u dci=%u type=%u epState=%u status=0x%X dt=%lums loops=%u",
                               slotNr, DCI, (unsigned)transfer->type, xhci_getEndpointState(x, slotNr, DCI),
                               x->OpRegs->status, nowT - startTick, loops);
            }
            xhciLastCommandError = 257;
            transfer->success = false;
            timedOut = true;
            break;
        }
        if (loops > 2000)
            Schedule();
        else
            __asm__ volatile("pause");
        loops++;
    }

    if (!timedOut &&
        !((x->slots[slotNr-1]->endpoints[DCI-1].transferError ==  1) ||  // success
          (x->slots[slotNr-1]->endpoints[DCI-1].transferError == 13) ||  // short packet
          (x->slots[slotNr-1]->endpoints[DCI-1].transferError == 21)))   // event ring full
    {
        static QWORD s_lastIsoErrTick = 0;
        QWORD nowE = GetTickCount();
        if (transfer->type != USB_ISOCHRONOUS || (nowE - s_lastIsoErrTick) >= 500ULL)
        {
            if (transfer->type == USB_ISOCHRONOUS) s_lastIsoErrTick = nowE;
            static DWORD s_xferErrLogCnt = 0;
            s_xferErrLogCnt++;
            if (s_xferErrLogCnt <= 8 || (s_xferErrLogCnt % 500U) == 0)
                DebugLog_Write("XHCI", "XFER_ERR slot=%u dci=%u type=%u err=%u epState=%u cnt=%u",
                               slotNr, DCI, (unsigned)transfer->type,
                               x->slots[slotNr-1]->endpoints[DCI-1].transferError,
                               xhci_getEndpointState(x, slotNr, DCI), s_xferErrLogCnt);
        }
        xhciLastCommandError = 512 + x->slots[slotNr-1]->endpoints[DCI-1].transferError;
        transfer->success = false;
    }

    // [FIX] 실패/타임아웃 후 엔드포인트가 Running 또는 Halted라면 정지/복구해서
    // 미완료 TRB가 해제된 TDBuffer에 DMA를 쓰거나 다음 전송과 어긋나지 않게 한다.
    if (!transfer->success)
    {
        bool safeToFree = true;
        if (timedOut) {
            bool silentStop = unplugged || (transfer->timeoutMs > 0 && transfer->timeoutMs < 1000U);
            safeToFree = xhci_stopAndFlushEndpoint(x, slotNr, DCI, silentStop);

            // The transfer may have finished between the last check and the Stop Endpoint
            // command. Keep that data: short Wi-Fi RX polls lost auth/EAPOL frames here.
            xhci_endpoint_t* ep = &x->slots[slotNr-1]->endpoints[DCI-1];
            if (!unplugged && safeToFree && ep->tdDone &&
                (ep->transferError == 1 || ep->transferError == 13))
                transfer->success = true;
        }
        else if (xhci_getEndpointState(x, slotNr, DCI) == 2)
            xhci_recoverHaltedEndpoint(x, slotNr, DCI);

        if (!safeToFree)
        {
            // Keep DMA buffer pinned if HC refused to stop the endpoint.
            element* elem;
            for (elem = transfer->transactions.head; elem != 0; elem = elem->next)
            {
                xhci_transaction_t* tr = ((usb_transaction_t*)elem->data)->data;
                if (tr) { tr->TDBuffer = 0; tr->TDBufferAlloc = 0; }
            }
        }
        if (!transfer->success)
            return;
    }

    uint32_t residual = x->slots[slotNr-1]->endpoints[DCI-1].transferResidual;
    uint32_t totalActual = 0;
    element* elem;
    for ( elem = transfer->transactions.head; elem != 0; elem = elem->next)
    {
        xhci_transaction_t* transaction = ((usb_transaction_t*) elem->data)->data;

        if (transaction && transaction->inBuffer != 0 && transaction->inLength != 0 && transaction->TDBuffer != 0)
        {
            uint32_t copyLen = (uint32_t)transaction->inLength;
            if (transfer->type == USB_ISOCHRONOUS || transfer->type == USB_BULK || transfer->type == USB_CONTROL)
            {
                if (residual >= copyLen)
                    copyLen = 0;
                else
                    copyLen -= residual;
            }
            if (copyLen > 0)
                memcpy(transaction->inBuffer, transaction->TDBuffer, copyLen);
            totalActual += copyLen;
        }
        else if (transaction && transaction->outLength != 0 && transaction->TDBuffer != 0)
        {
            uint32_t sentLen = (uint32_t)transaction->outLength;
            if (transfer->type == USB_ISOCHRONOUS || transfer->type == USB_BULK || transfer->type == USB_CONTROL)
            {
                if (residual >= sentLen)
                    sentLen = 0;
                else
                    sentLen -= residual;
            }
            totalActual += sentLen;
        }
    }
    transfer->actualLength = totalActual;
}

void xhci_destructTransfer(usb_transfer_t* transfer)
{
  #ifdef _XHCI_DIAGNOSIS_
    printf("\nxhci_destructTransfer");
  #endif

    // [FIX] xhci_setupTransfer()에서 잡은 EP0 락 해제 (SET_ADDRESS 조기 반환보다 먼저)
    if (transfer->type == USB_CONTROL)
    {
        xhci_t* xl = (xhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
        usb_unlock(&xl->ringLock);
    }

    if ((uintptr_t)transfer->data == 5) // SET_ADDRESS
        return;

    xhci_t* x = (xhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    uint8_t portNr = (uint8_t)(size_t)((hc_port_t*)transfer->device->port->data)->data;
    uint8_t slotNr = x->portSlotLink[portNr - 1].slotNr;
    uint8_t DCI = calculateDCI(transfer->endpoint);

    element* elem;
    for (elem = transfer->transactions.head; elem != 0; elem = elem->next)
    {
        usb_transaction_t* ut = (usb_transaction_t*)elem->data;
        if (!ut || ((QWORD)ut >> 48) != 0) continue;
        xhci_transaction_t* transaction = (xhci_transaction_t*)ut->data;
        if (!transaction || ((QWORD)transaction >> 48) != 0) continue;
        void* freePtr = transaction->TDBufferAlloc ? transaction->TDBufferAlloc : transaction->TDBuffer;
        if (freePtr)
            FreeMemory(freePtr);
        FreeMemory(transaction);
        ut->data = 0;
    }

    if (slotNr > 0 && slotNr <= MAX_HC_SLOTS && x->slots[slotNr-1] && DCI > 0 && DCI <= NUM_ENDPOINTS)
        x->slots[slotNr-1]->endpoints[DCI-1].timeTransfer = x->slots[slotNr-1]->endpoints[DCI-1].timeEvent = 0;
}

static void xhci_armReceive(xhci_t* x, uint8_t slotNr, uint8_t DCI, usb_endpoint_t* ep, uint32_t length)
{
    uint64_t bufPhys = (uint64_t)paging_getPhysAddr(ep->rxBuffer);
    xhci_xfer_DataStageTRB_t TD = { 0 };
    TD.TRBtype = TRB_TYPE_NORMAL;
    TD.DIR = 1;
    TD.IOC = 1;
    TD.ISP = 1;
    TD.transferLength = length;
    TD.dataBufferPtrLo = (uint32_t)(bufPhys & 0xFFFFFFFFULL);
    TD.dataBufferPtrHi = (uint32_t)(bufPhys >> 32);

    ep->rxLength = length;
    ep->rxSince = GetTickCount();
    ep->rxArmed = true;
    xhci_enqueueTransfer(x, (xhci_xfer_NormalTRB_t*)&TD, slotNr, DCI);
    x->slots[slotNr-1]->endpoints[DCI-1].tdOpen = false;
    xhci_setEnqueueTransferPtr(x, slotNr, DCI);
    xhci_ringDoorbell_Device(x, slotNr, DCI, 0);
}

// Bulk IN for devices that send at any time (Wi-Fi). The transfer is not cancelled when the
// timeout is over: it stays on the ring and the next call takes its data. Cancelling costs two
// controller commands per call, and nothing could be received until the next call.
// Returns the number of bytes, 0 if nothing arrived in time, -1 on error or unplug.
int xhci_receiveBulk(usb_device_t* dev, usb_endpoint_t* ep, void* buffer, uint32_t length, uint32_t timeoutMs)
{
    hc_port_t* port = (hc_port_t*)dev->port->data;
    xhci_t* x = (xhci_t*)port->hc;
    uint8_t portNr = (uint8_t)(size_t)port->data;
    if (!x || portNr == 0 || portNr > MAX_HC_PORTS)
        return -1;
    uint8_t DCI = calculateDCI(ep);
    if (length > XHCI_RX_SIZE)
        length = XHCI_RX_SIZE;

    usb_lock(&ep->lock);
    uint8_t slotNr = x->portSlotLink[portNr - 1].slotNr;
    if (dev->gone || slotNr == 0 || slotNr == 0xFF || slotNr > MAX_HC_SLOTS)
    {
        usb_unlock(&ep->lock);
        return -1;
    }
    if (!ep->rxBuffer)
        ep->rxBuffer = xhci_alloc_dma_buf(XHCI_RX_SIZE, &ep->rxAlloc); // freed by usb_destroyDevice
    if (!ep->rxBuffer)
    {
        usb_unlock(&ep->lock);
        return -1;
    }

    xhci_endpoint_t* xe = &x->slots[slotNr-1]->endpoints[DCI-1];
    int result = 0;

    // The caller cannot take as much as the waiting transfer may bring
    if (ep->rxArmed && length < ep->rxLength &&
        __atomic_load_n(&xe->pendingTransfer, __ATOMIC_ACQUIRE) &&
        xhci_stopAndFlushEndpoint(x, slotNr, DCI, true) && !xe->tdDone)
        ep->rxArmed = false;

    if (!ep->rxArmed)
        xhci_armReceive(x, slotNr, DCI, ep, length);

    QWORD start = GetTickCount();
    unsigned loops = 0;
    while (__atomic_load_n(&xe->pendingTransfer, __ATOMIC_ACQUIRE))
    {
        if (x->OpRegs->status & STS_EINT)
            x->OpRegs->status = STS_EINT;
        xhci_parseEvents(x);
        if (!__atomic_load_n(&xe->pendingTransfer, __ATOMIC_ACQUIRE))
            break;

        if (xhci_isUnplugged(x, dev))
        {
            result = -1;
            break;
        }
        QWORD now = GetTickCount();
        if (now - start >= timeoutMs || loops >= 500000U)
        {
            // Long silence: put it on the ring again, in case the endpoint was restarted
            // or a completion event was lost
            if (now - ep->rxSince >= 1000)
            {
                ep->rxSince = now;
                xhci_stopAndFlushEndpoint(x, slotNr, DCI, true); // pendingTransfer is false if it worked
            }
            break;
        }
        if (loops > 2000)
            Schedule();
        else
            __asm__ volatile("pause");
        loops++;
    }

    if (result == 0 && !__atomic_load_n(&xe->pendingTransfer, __ATOMIC_ACQUIRE))
    {
        ep->rxArmed = false;
        if (xe->tdDone && (xe->transferError == 1 || xe->transferError == 13)) // success, short packet
        {
            uint32_t received = (xe->transferResidual < ep->rxLength) ? ep->rxLength - xe->transferResidual : 0;
            if (received > length)
                received = length;
            if (received > 0)
                memcpy(buffer, ep->rxBuffer, received);
            result = (int)received;
        }
        else if (xe->tdDone)
        {
            DebugLog_Write("XHCI", "RX_ERR slot=%u dci=%u err=%u epState=%u",
                           slotNr, DCI, xe->transferError, xhci_getEndpointState(x, slotNr, DCI));
            if (xhci_getEndpointState(x, slotNr, DCI) == 2)
                xhci_recoverHaltedEndpoint(x, slotNr, DCI);
            result = -1;
        }
        if (result >= 0 && !dev->gone)
            xhci_armReceive(x, slotNr, DCI, ep, length); // receive on while the caller works
    }
    usb_unlock(&ep->lock);
    return result;
}


/*******************************************************************************************************
*                                                                                                      *
*                                            Helpers                                                   *
*                                                                                                      *
*******************************************************************************************************/

static void xhci_analyze(xhci_t* x)
{
  #ifdef _XHCI_DIAGNOSIS_
    printf("\n--------------");
    printf("\nxHCI bar physical address: %Xh", (uintptr_t)paging_getPhysAddr(x->bar));
    printf("\nHCIVERSION:  %y.%y", BYTE2(x->CapRegs->hciversion), BYTE1(x->CapRegs->hciversion)); // Interface Version Number
    printf("\nHCSPARAMS 1: %Xh", x->CapRegs->hcsparams1);             // Structural Parameters
    printf("\tHCSPARAMS 2: %Xh", x->CapRegs->hcsparams2);             // Structural Parameters
    printf("\tHCSPARAMS 3: %Xh", x->CapRegs->hcsparams3);             // Structural Parameters
    printf("\nPorts:       %u",  x->hc.rootPortCount);                // Number of Ports
    printf("\nHCCPARAMS:   %Xh", x->CapRegs->hccparams1);             // Capability Parameters
    printf("\nOpRegs Address: %Xh", x->OpRegs);                       // Host Controller Operational Registers
    printf("\nRuntime Base: %Xh", x->RuntimeRegs);                    // Host Controller Runtime Registers
    printf("\n--------------\n");
  #endif
}

/*
static void xhci_showPortStatus(xhci_t* x, uint8_t j) // TODO: clarify: ports or slots???
{
    printf("  Port: %u PORTSC: %X\nCCS:%u CSC:%u PED:%u PEC:%u PP:%u PLS:%u PLC:%u WRC:%u PRC:%u",
            j+1, x->OpRegs->PortReg[j].portsc,
            (x->OpRegs->PortReg[j].portsc & PORT_CCS) ? 1 : 0,  // Current Connect Status
            (x->OpRegs->PortReg[j].portsc & PORT_CSC) ? 1 : 0,  // Connect Status Change, 占쏙옙占쏙옙= Change in CCS. 占쏙옙占쏙옙= No change.
            (x->OpRegs->PortReg[j].portsc & PORT_PED) ? 1 : 0,  // Port Enabled/Disabled, 占쏙옙占쏙옙= Change in PED. 占쏙옙占쏙옙= No change.
            (x->OpRegs->PortReg[j].portsc & PORT_PEC) ? 1 : 0,  // Port Enabled Change
            (x->OpRegs->PortReg[j].portsc & PORT_PP)  ? 1 : 0,  // Port Power
            (x->OpRegs->PortReg[j].portsc >> 5) & 0xF,          // Port Link State
            (x->OpRegs->PortReg[j].portsc & PORT_PLC) ? 1 : 0,  // Port Link State Change
            (x->OpRegs->PortReg[j].portsc & PORT_WRC) ? 1 : 0,  // Warm Port Reset Change
            (x->OpRegs->PortReg[j].portsc & PORT_PRC) ? 1 : 0); // Port Reset Change
}

static void xhci_showSlotStatus(xhci_t* x, uint8_t firstPort, uint8_t lastPort)
{
    for (uint8_t j = firstPort-1; j<lastPort; j++)
    {
        uint8_t slotNr = x->portSlotLink[j].slotNr;
        xhci_slotContext_t* pSlot = xhci_outSlot(x, slotNr);

        printf("\nPort: %u  Slot: %u  Addr(slot): %u  Addr(usb): %u  slotState: %u",
               j+1,
               slotNr,
               pSlot->usbDeviceAddress,
               x->hc.rootPorts->device->num,
               pSlot->slotState);
    }
}
*/

static void xhci_showStatus(xhci_t* x)
{
  #ifdef _XHCI_DIAGNOSIS_
    printf("\nxHCI status: ");
    printf("%Xh", x->OpRegs->status);
  #endif
    if (x->OpRegs->status & STS_HCH)  { printf("\nStatus: HC Halted");                      x->OpRegs->status |= STS_HCH; }
    if (x->OpRegs->status & STS_HSE)  { printf("\nStatus: Host System Error");              x->OpRegs->status |= STS_HSE; }
    if (x->OpRegs->status & STS_HCE)  { printf("\nStatus: Internal Host Controller Error"); x->OpRegs->status |= STS_HCE; }
    if (x->OpRegs->status & STS_SRE)  { printf("\nStatus: Save/Restore Error");             x->OpRegs->status |= STS_SRE; }
    if (x->OpRegs->status & STS_EINT) { printf("\nStatus: Event Interrupt");                x->OpRegs->status |= STS_EINT;}
    if (x->OpRegs->status & STS_PCD)  { printf("\nStatus: Port Change Detect");             x->OpRegs->status |= STS_PCD; }
    if (x->OpRegs->status & STS_SSS)  { printf("\nStatus: Save State Status");              x->OpRegs->status |= STS_SSS; }
    if (x->OpRegs->status & STS_RSS)  { printf("\nStatus: Restore State Status");           x->OpRegs->status |= STS_RSS; }
    if (x->OpRegs->status & STS_CNR)  { printf("\nStatus: Controller Not Ready");           x->OpRegs->status |= STS_CNR; }
}

static void xhci_showStates(xhci_t* x, uint8_t slotNr, uint8_t portNr)
{
    // EP state
    // uint8_t DCI = ((endpoint + 1) * 2)-1; // Control EP
    // uint8_t DCI_bulk_out = endpoint * 2;
    // uint8_t DCI_bulk_in  = DCI_bulk_out + 1;

    xhci_endpointContext_t* pEP = xhci_outEndpoint(x, slotNr, 1); // diagnosis, 32 byte entries only
    printf("\nslot: %u, states EP0: %u EP1: %u %u EP2: %u %u",
        slotNr, pEP[0].epState, pEP[1].epState, pEP[2].epState, pEP[3].epState, pEP[4].epState);

    // Port PLS
    uint8_t pls = ((x->OpRegs->PortReg[portNr].portsc >> 5) & 0xF);
    printf(" pls: %u ", pls);

    //  PLS - Read Value Meaning
    //  0 Link is in the U0 State                   1 Link is in the U1 State
    //  2 Link is in the U2 State                   3 Link is in the U3 State (Device Suspended)
    //  4 Link is in the Disabled State             5 Link is in the RxDetect State
    //  6 Link is in the Inactive State             7 Link is in the Polling State
    //  8 Link is in the Recovery State             9 Link is in the Hot Reset State
    // 10 Link is in the Compliance Mode State     11 Link is in the Test Modei State  12-14 Reserved
    // 15 Link is in the Resume State

    // slotState
    xhci_slotContext_t* pSlot = xhci_outSlot(x, slotNr);
    printf("slot st.: %u, ", pSlot->slotState);
}

static void showCounter(xhci_t* x, uint8_t slotNr)
{
#ifdef _XHCI_DIAGNOSIS_
    if (slotNr)
    {
        printf("slot: %u Cmd: %u, Evt0: %u, Xfer: %u  %u %u  %u %u",
            slotNr,
            x->CmdCounter,
            x->EvtCounter,
            x->slots[slotNr-1]->endpoints[0].TransferCounter,
            x->slots[slotNr-1]->endpoints[1].TransferCounter,
            x->slots[slotNr-1]->endpoints[2].TransferCounter,
            x->slots[slotNr-1]->endpoints[3].TransferCounter,
            x->slots[slotNr-1]->endpoints[4].TransferCounter);
    }
    else // xHC (slotNr == 0)
    {
      #ifdef _XHCI_DIAGNOSIS_
        printf("xHC Cmd: %u Evt0: %u", x->CmdCounter, x->EvtCounter);
      #endif
    }
#endif
}

static uint8_t calculateDCI(usb_endpoint_t* endpoint)
{
    if (endpoint->dir == EP_BIDIR || endpoint->dir == EP_IN) // Assumption: EP_BIDIR calculated like EP_IN
        return endpoint->address * 2 + 1;
    if (endpoint->dir == EP_OUT)
        return endpoint->address * 2;
    return (0); // Should not happen
}

void xhci_showCompletionCodeError(uint8_t CompletionCode)
{
    // 6.4.5 TRB Completion Codes
    static const char* completionCodes[] =
    {
        "Invalid              ",
        "",
        "Data Buffer          ",
        "Babble Detected      ",
        "USB Transaction      ",
        "TRB                  ",
        "Stall                ",
        "Resource             ",
        "Bandwidth            ",
        "No Slots Available   ",
        "Invalid Stream Type  ",
        "Slot Not Enabled     ",
        "EP Not Enabled       ",
        "Short Packet         ",
        "Ring Underrun        ",
        "Ring Overrun         ",
        "VF Event Ring Full   ",
        "Parameter            ",
        "Bandwidth Overrun    ",
        "Context State        ",
        "No Ping Response     ",
        "Event Ring Full      ",
        "Incompatible Device  ",
        "Missed Service       ",
        "Command Ring Stopped ",
        "Command Aborted      ",
        "Stopped              ",
        "Stop: Length Invalid ",
        "Reserved             ",
        "MaxExitLat Too Large ",
        "Reserved             ",
        "Isoch Buffer Overrun ",
        "Event Lost           ",
        "Undefined            ",
        "Invalid Stream ID    ",
        "Secondary Bandwidth  ",
        "Split Transaction    "
    };

    if (CompletionCode == 1)
    {
      #ifdef _XHCI_DIAGNOSIS_
        textColor(SUCCESS);
        printf("\nSuccess              ");
        textColor(TEXT);
      #endif
        return;
    }
    printf("\n");
    if (CompletionCode < 37)
        printf("%s", completionCodes[CompletionCode]);
    else
        printf("???                  ");
 }

#ifdef _XHCI_DIAGNOSIS_
static void xhci_showTRBType(uint8_t trbType)
{
    textColor(IMPORTANT);
    switch (trbType)
    {
        case  0: printf(" RESERVED        ");  break;
        case  1: printf(" NORMAL          ");  break;
        case  2: printf(" SETUP_STAGE     ");  break;
        case  3: printf(" DATA_STAGE      ");  break;
        case  4: printf(" STATUS_STAGE    ");  break;
        case  5: printf(" ISOCH           ");  break;
        case  6: printf(" LINK            ");  break;
        case  7: printf(" EVENT_DATA      ");  break;
        case  8: printf(" NOOP            ");  break;
        case  9: printf(" ENABLE_SLOT     ");  break;
        case 10: printf(" DISABLE_SLOT    ");  break;
        case 11: printf(" ADDRESS_DEVICE  ");  break;
        case 12: printf(" CONFIGURE_EP    ");  break;
        case 13: printf(" EVALUATE_CTX    ");  break;
        case 14: printf(" RESET_EP        ");  break;
        case 15: printf(" STOP_EP         ");  break;
        case 16: printf(" SET_TR_DEQUEUE  ");  break;
        case 17: printf(" RESET_DEVICE    ");  break;
        case 18: printf(" FORCE_EVENT     ");  break;
        case 19: printf(" NEGOTIATE_BW    ");  break;
        case 20: printf(" SET_LATENCY_TOL ");  break;
        case 21: printf(" GET_PORT_BW     ");  break;
        case 22: printf(" FORCE_HEADER    ");  break;
        case 23: printf(" NOOP_CMD        ");  break;
        default: printf(" ???             ");  break;
    }
    textColor(TEXT);
}
#endif

static void xhci_deactivateLegacySupport(xhci_t* x)
{
    uint32_t offset = (x->CapRegs->hccparams1 >> 16) << 2;
    for (unsigned n = 0; offset && n < 64; n++)
    {
        volatile uint32_t* cap = (volatile uint32_t*)((uint8_t*)x->bar + offset);
        uint32_t head = cap[0];
        if (head == 0xFFFFFFFFU) return;
        if ((head & 0xFF) == 1) // USB Legacy Support
        {
            if (head & BIT(16)) // owned by the BIOS
            {
                cap[0] = head | BIT(24);
                XHCI_WAIT_MS(!(cap[0] & BIT(16)), 1000);
                if (cap[0] & BIT(16))
                {
                    DebugLog_Write("XHCI", "BIOS_KEEPS_XHC cap=0x%X", cap[0]);
                    cap[0] = (cap[0] | BIT(24)) & ~BIT(16);
                }
            }
            // No SMI from this controller any more, clear pending ones (bits 29-31, RW1C)
            cap[1] = (cap[1] & 0x000E1FEEU) | 0xE0000000U;
            return;
        }
        uint32_t next = (head >> 8) & 0xFF;
        offset = next ? offset + (next << 2) : 0;
    }
}


/*******************************************************************************************************
*                                                                                                      *
*                                            Interrupt Handler                                         *
*                                                                                                      *
*******************************************************************************************************/

static void xhci_handler(pciDev_t* device)
{
    // Check if an xHCI controller issued this interrupt
    xhci_t* x = device->data;
    bool found = false;
    element* el;
    for (el = xhci.head; el != 0; el = el->next)
    {
        if (el->data == x)
        {
            found = true;
            break;
        }
    }

    if (!found || x == 0) // Interrupt did not come from xHCI device
    {
      #ifdef _XHCI_DIAGNOSIS_
        printf("Interrupt did not come from xHCI device!\n");
      #endif
        return;
    }

    uint32_t val = x->OpRegs->status;

    if ((val & STS_INTMASK) == 0) // Interrupt came from another xHCI device
        return;

    // Software sets a bit to 1 in this register by writing a 1 to it (RW1C).
    x->OpRegs->status = val; // reset interrupt
    if (x->RuntimeRegs && (x->RuntimeRegs->IRS[0].iman & 0x1U))
        x->RuntimeRegs->IRS[0].iman = x->RuntimeRegs->IRS[0].iman | 0x1U;

    if (val & STS_HCH)
    {
        DebugLog_Write("XHCI", "IRQ_FATAL STS_HCH val=0x%X", val);
        printf("\nxhci-handler: HC Halted (RO)");
    }

    if (val & STS_HSE)
    {
        DebugLog_Write("XHCI", "IRQ_FATAL STS_HSE val=0x%X", val);
        printf("\nxhci-handler: Host System Error");
        pci_analyzeHostSystemError(x->PCIdevice);
    }

    if (val & STS_EINT)
    {
      #ifdef _XHCI_DIAGNOSIS_
        static uint32_t count = 0;
        count++;

        textColor(LIGHT_BLUE);
        printf("\nxhci-handler: Event Interrupt No. %u", count);
        textColor(TEXT);
      #endif

        // Command, transfer, and device polling consume the event ring in task context.
    }

    if (val & STS_PCD)
    {
        printf("\nxhci-handler: Port Change Detect (deferred)");

    }

    if (val & STS_SSS)
    {
        printf("xhci-handler: Save State Status (RO)");
    }

    if (val & STS_RSS)
    {
        printf("xhci-handler: Restore State Status (RO)");
    }

    if (val & STS_SRE)
    {
        printf("xhci-handler: Save/Restore Error");
    }

    if (val & STS_CNR)
    {
        printf("xhci-handler: Controller not ready (RO)");
   }

    if (val & STS_HCE)
    {
        DebugLog_Write("XHCI", "IRQ_FATAL STS_HCE val=0x%X", val);
        printf("xhci-handler: Host Controller Error (RO)");
    }
}

void xhci_pollDisk(port_t* dev)
{
    if (!dev || !dev->data) return;
    xhci_t* x = (xhci_t*)((hc_port_t*)dev->data)->hc;
    if (!x || !x->OpRegs) return;
    uint32_t val = x->OpRegs->status;

    if (val & STS_EINT)
    {
        x->OpRegs->status = STS_EINT;
        xhci_parseEvents(x);
    }
    if (val & STS_PCD) x->OpRegs->status = STS_PCD;
    if (val & STS_HCH) return;

    hc_port_t* port = dev->data;
    // Scan changes once per controller cycle, even if the IRQ already cleared PCD.
    if (port == hc_getPort(&x->hc, 0)) xhci_portCheck(x);
    for (unsigned i = 0; i < x->hc.rootPortCount; i++)
    {
        if (port != hc_getPort(&x->hc, i)) continue;
        if ((x->OpRegs->PortReg[i].portsc & PORT_CCS) && !port->connected)
            xhci_detectDevice(x, i);
        break;
    }
}

/*
* Copyright (c) 2013-2016 The PrettyOS Project. All rights reserved.
*
* http://www.prettyos.de
*
* Redistribution and use in source and binary forms, with or without modification,
* are permitted provided that the following conditions are met:
*
* 1. Redistributions of source code must retain the above copyright notice,
*    this list of conditions and the following disclaimer.
*
* 2. Redistributions in binary form must reproduce the above copyright
*    notice, this list of conditions and the following disclaimer in the
*    documentation and/or other materials provided with the distribution.
*
* THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
* ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
* TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
* PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDERS OR
* CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
* EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
* PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS;
* OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
* WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR
* OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF
* ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/
