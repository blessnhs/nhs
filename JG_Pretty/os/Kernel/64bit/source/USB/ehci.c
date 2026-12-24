/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss f泥큥 die Verwendung dieses Sourcecodes siehe unten
*/

#include "ehci.h"
#include "ehciQHqTD.h"
#include "irq.h"
#include "../DynamicMemory.h"
#include "../utility.h"
#include "../PIT.h"
#include "../DebugLog.h"

static list_t ehci = list_init();


static void ehci_handler(pciDev_t* device);
static void ehci_deactivateLegacySupport(ehci_t* e);
static void ehci_analyze(ehci_t* e);
static void ehci_checkPortLineStatus(ehci_t* e, uint8_t j);
static void ehci_detectDevice(ehci_t* e, uint8_t j);
static void ehci_start(ehci_t* e);
static void ehci_initHC(ehci_t* e);
static void ehci_startHC(ehci_t* e);
static void ehci_resetHC(ehci_t* e);
static void ehci_enablePorts(ehci_t* e);
static void ehci_portCheck(ehci_t* e);
static void ehci_showUSBSTS(ehci_t* e);


void ehci_install(pciDev_t* PCIdev)
{
    element* elem = list_alloc_elem(sizeof(ehci_t), "ehci");
    ehci_t* e             = elem->data;
    e->PCIdevice          = PCIdev;
    e->PCIdevice->data    = e;
    e->enabledPortFlag    = false;
    e->USBasyncIntPending = false;
    e->idleQH = e->intQH = 0;

    // Get MMIO space
    e->bar = 0;
    uint8_t i = 0;
    for (i = 0; i < 6 && !e->bar; i++)
    {
        e->bar = (uintptr_t)pci_aquireMemoryForMMIO(PCIdev->bar + i);
    }
    if (!e->bar)
    {
        Printf("\nEHCI: No valid MMIO BAR found!");
        return;
    }

    e->CapRegs   = (ehci_CapRegs_t*) e->bar;
    e->OpRegs    = (ehci_OpRegs_t*)(e->bar + e->CapRegs->CAPLENGTH);
    hc_constructRootPorts(&e->hc, (e->CapRegs->HCSPARAMS & 0x000F), &USB_EHCI);
    e->isochronousSchedulingThreshold = (e->CapRegs->HCCPARAMS & 0xF0) >> 4;
    list_append_elem(&ehci, elem);

    ehci_analyze(e); // get data (capregs, opregs)

    static uint8_t numPorts = 0;

    ehci_start(e);

    /*
    char str[10];
    snPrintf(str, 10, "EHCI %u", ++numPorts);

    task_t* thread = create_cthread((void*)&ehci_start, str);
    task_passStackParameter(thread, &e, sizeof(e));
    scheduler_insertTask(thread);

    */
}

void ehci_analyze(ehci_t* e)
{
  #ifdef _EHCI_DIAGNOSIS_
    Printf("\nEHCI bar get_physAddress: %Xh\n", (uintptr_t)paging_getPhysAddr((void*)e->bar));
    Printf("HCIVERSION: %xh ",  e->CapRegs->HCIVERSION);             // Interface Version Number
    Printf("HCSPARAMS: %Xh ",   e->CapRegs->HCSPARAMS);              // Structural Parameters
    Printf("Ports: %u",         e->hc.rootPortCount);                // Number of Ports
    Printf("\nHCCPARAMS: %Xh ", e->CapRegs->HCCPARAMS);              // Capability Parameters
    if (BYTE2(e->CapRegs->HCCPARAMS)==0) Printf("No ext. capabil."); // Extended Capabilities Pointer
    Printf("\nOpRegs Address: %Xh", e->OpRegs);                      // Host Controller Operational Registers
  #endif
}

void ehci_start(ehci_t* e)
{
    Printf("Start EHCI Host Controller:");

    ehci_initHC(e);
    ehci_resetHC(e);
    ehci_startHC(e);
    ehci_initializeAsyncScheduler(e);

    if (!(e->OpRegs->USBSTS & STS_HCHALTED))
    {
        ehci_enablePorts(e);
    }
    else
    {
        Printf("\nFatal Error: HCHalted set. Ports cannot be enabled.");
        ehci_showUSBSTS(e);
    }

    Printf("\n\n>>> Press key to close this console. <<<");
//    getch();
}

void ehci_initHC(ehci_t* e)
{
    Printf(" Initialize %d",e->PCIdevice->irq);

    // prepare PCI command register
    uint16_t pciCommandRegister = pci_configRead(e->PCIdevice, PCI_COMMAND, 2);
    pci_configWrite_word(e->PCIdevice, PCI_COMMAND, pciCommandRegister | PCI_CMD_MMIO | PCI_CMD_BUSMASTER); // resets status register, sets command register

  #ifdef _EHCI_DIAGNOSIS_
    uint8_t pciCapabilitiesList = pci_configRead(e->PCIdevice, PCI_CAPLIST, 1);
    Printf("\nPCI Command Register before:          %xh", pciCommandRegister);
    Printf("\nPCI Command Register plus bus master: %xh", pci_configRead(e->PCIdevice, PCI_COMMAND, 2));
    Printf("\nPCI Capabilities List: first Pointer: %yh", pciCapabilitiesList);

    if (pciCapabilitiesList) // pointer != 0
    {
        uint16_t nextCapability = 0;
        do
        {
            nextCapability = pci_configRead(e->PCIdevice, BYTE2(nextCapability), 2);
            Printf("\nPCI Capabilities List: ID: %yh, next Pointer: %yh", BYTE1(nextCapability), BYTE2(nextCapability));
        } while (BYTE2(nextCapability)); // pointer to next capability != 0
    }
  #endif

    if (!e->irqInstalled) // not again when the controller is restarted
    {
        irq_installPCIHandler(e->PCIdevice->irq, ehci_handler, e->PCIdevice);
        e->irqInstalled = true;
    }
}

void ehci_startHC(ehci_t* e)
{
    Printf(" Start");

    /*
    Intel Intel吏� 82801EB (ICH5), 82801ER (ICH5R), and 82801DB (ICH4)
    Enhanced Host Controller Interface (EHCI) Programmer占쎌뀼 Reference Manual (PRM) April 2003:
    After the reset has completed, the system software must reinitialize the host controller so as to
    return the host controller to an operational state (See Section 4.3.3.3, Post-Operating System Initialization)

    ... software must complete the controller initialization by performing the following steps:
    */

    // 1. Claim/request ownership of the EHCI. This process is described in detail in Section 5 - EHCI Ownership.
    ehci_deactivateLegacySupport(e);

    // 2. Program the CTRLDSSEGMENT register. This value must be programmed since the ICH4/5 only uses 64bit addressing
    //    (See Section 4.3.3.1.2-HCCPARAMS 占쏙옙Host Controller Capability Parameters).
    //    This register must be programmed before the periodic and asynchronous schedules are enabled.
    e->OpRegs->CTRLDSSEGMENT = 0; // Program the CTRLDSSEGMENT register with 4-GiB-segment where all of the interface data structures are allocated.

    // TEST: periodic list
    ehci_initializePeriodicList(e);
    // 3. Determine which events should cause an interrupt. System software programs the USB2INTR register
    //    with the appropriate value. See Section 9 - Hardware Interrupt Routing - for additional details.
    e->OpRegs->USBSTS = 0x0000103F; // Note: Always insure that the USB2STS registers bits 5:0 are clear
    e->OpRegs->USBINTR = STS_ASYNC_INT|STS_HOST_SYSTEM_ERROR|STS_PORT_CHANGE|STS_USBERRINT|STS_USBINT/*|STS_FRAMELIST_ROLLOVER*/;
    // 4. Program the USB2CMD.InterruptThresholdControl bits to set the desired interrupt threshold
    e->OpRegs->USBCMD |= CMD_8_MICROFRAME;

    //    and turn the host controller ON via setting the USB2CMD.Run/Stop bit. Setting the Run/Stop
    //    bit with both the periodic and asynchronous schedules disabled will still allow interrupts and
    //    enabled port events to be visible to software
    if (e->OpRegs->USBSTS & STS_HCHALTED)
    {
        e->OpRegs->USBCMD |= CMD_RUN_STOP; // set Run-Stop-Bit
    }
    // 5. Write a 1 to CONFIGFLAG register to default-route all ports to the EHCI. The EHCI can temporarily release control
    //    of the port to a cHC by setting the PortOwner bit in the PORTSC register to a one
    e->OpRegs->CONFIGFLAG = CF; // if zero, EHCI is not enabled and all usb devices go to the cHC

  #ifdef _EHCI_DIAGNOSIS_
    // 60 bits = 15 nibble  for the 15 possible ports of the EHCI show number of cHC
    Printf("\nHCSPPORTROUTE_Hi: %X  HCSPPORTROUTE_Lo: %X", (uint32_t)(e->CapRegs->HCSPPORTROUTE<<32), (uint32_t)(e->CapRegs->HCSPPORTROUTE));
    // There VMWare has a bug! You can write to this Read-Only register, and then it does not reset.
  #endif

}

void ehci_resetHC(ehci_t* e)
{
    Printf(" Reset");
    /*
    Intel Intel吏� 82801EB (ICH5), 82801ER (ICH5R), and 82801DB (ICH4)
    Enhanced Host Controller Interface (EHCI) Programmer占쎌뀼 Reference Manual (PRM) April 2003

    To initiate a host controller reset system software must:
    */

    // 1. Stop the host controller.
    //    System software must program the USB2CMD.Run/Stop bit to 0 to stop the host controller.
    e->OpRegs->USBCMD &= ~CMD_RUN_STOP;            // set Run-Stop-Bit to 0

    // 2. Wait for the host controller to halt.
    //    To determine when the host controller has halted, system software must read the USB2STS.HCHalted bit;
    //    the host controller will set this bit to 1 as soon as
    //    it has successfully transitioned from a running state to a stopped state (halted).
    //    Attempting to reset an actively running host controller will result in undefined behavior.
    EHCI_WAIT(e->OpRegs->USBSTS & STS_HCHALTED, 100); // takes up to 16 microframes (2 ms)

    // 3. Program the USB2CMD.HostControllerReset bit to a 1.
    //    This will cause the host controller to begin the host controller reset.
    e->OpRegs->USBCMD |= CMD_HCRESET;              // set Reset-Bit to 1

    // 4. Wait until the host controller has completed its reset.
    // To determine when the reset is complete, system software must read the USB2CMD.HostControllerReset bit;
    // the host controller will set this bit to 0 upon completion of the reset.
    EHCI_WAIT((e->OpRegs->USBCMD & CMD_HCRESET) == 0, 250);
    if (e->OpRegs->USBCMD & CMD_HCRESET)
        Printf("Timeout Error: HC Reset-Bit still set to 1\n");
}

void ehci_deactivateLegacySupport(ehci_t* e)
{
    pciDev_t* dev = e->PCIdevice;
    uint8_t eecp = BYTE2(e->CapRegs->HCCPARAMS);

  #ifdef _EHCI_DIAGNOSIS_
    Printf("\nDeactivateLegacySupport: eecp = %yh\n",eecp);
  #endif
    /*
    cf. EHCI 1.0 spec, 2.2.4 HCCPARAMS - Capability Parameters, Bit 15:8 (BYTE2)
    EHCI Extended Capabilities Pointer (EECP). Default = Implementation Dependent.
    This optional field indicates the existence of a capabilities list.
    A value of 00h indicates no extended capabilities are implemented.
    A non-zero value in this register indicates the offset in PCI configuration space
    of the first EHCI extended capability. The pointer value must be 40h or greater
    if implemented to maintain the consistency of the PCI header defined for this class of device.
    */
    // cf. http://wiki.osdev.org/PCI#PCI_Device_Structure

    //   eecp     // RO - This field identifies the extended capability.
                  //      01h identifies the capability as Legacy Support.
    if (eecp >= 0x40)
    {
        uint8_t eecp_id=0;

        while (eecp) // 00h indicates end of the ext. cap. list.
        {
          #ifdef _EHCI_DIAGNOSIS_
            Printf("eecp = %yh, ",eecp);
          #endif
            eecp_id = pci_configRead(dev, eecp, 1);
          #ifdef _EHCI_DIAGNOSIS_
            Printf("eecp_id = %xh\n",eecp_id);
          #endif
            if (eecp_id == 1)
            {
                break;
            }
            eecp = pci_configRead(dev, eecp + 1, 1);
        }
        uint8_t BIOSownedSemaphore = eecp + 2; // R/W - only Bit 16 (Bit 23:17 Reserved, must be set to zero)
        uint8_t OSownedSemaphore   = eecp + 3; // R/W - only Bit 24 (Bit 31:25 Reserved, must be set to zero)
        uint8_t USBLEGCTLSTS       = eecp + 4; // USB Legacy Support Control/Status (DWORD, cf. EHCI 1.0 spec, 2.1.8)

        // Legacy-Support-EC found? BIOS-Semaphore set?
        if (eecp_id == 1 && (pci_configRead(dev, BIOSownedSemaphore, 1) & 0x01))
        {
          #ifdef _EHCI_DIAGNOSIS_
            Printf("set OS-Semaphore.\n");
          #endif
            pci_configWrite_byte(dev, OSownedSemaphore, 0x01);
            EHCI_WAIT((pci_configRead(dev, BIOSownedSemaphore, 1) & 0x01) == 0, 1000);
            EHCI_WAIT((pci_configRead(dev, OSownedSemaphore, 1) & 0x01) != 0, 100);
          #ifdef _EHCI_DIAGNOSIS_
            Printf("Check: BIOSownedSemaphore: %u OSownedSemaphore: %u\n",
                pci_configRead(dev, BIOSownedSemaphore, 1),
                pci_configRead(dev, OSownedSemaphore, 1));
          #endif

            // USB SMI Enable R/W. 0=Default.
            // The OS tries to set SMI to disabled in case that BIOS bit stays at one.
            pci_configWrite_dword(dev, USBLEGCTLSTS, 0x0); // USB SMI disabled
        }
      #ifdef _EHCI_DIAGNOSIS_
        else
        {
            Printf("\nBIOS did not own the EHCI. No action needed.\n");
        }
    }
    else
    {
        Printf("No valid eecp found.\n");
  #endif
    }

}

// The change bits are cleared by writing 1, so a plain "|=" would swallow events.
static void ehci_writePort(ehci_t* e, uint8_t j, uint32_t set, uint32_t clear)
{
    e->OpRegs->PORTSC[j] = (e->OpRegs->PORTSC[j] & ~(PSTS_CHANGE_BITS | clear)) | set;
}

void ehci_enablePorts(ehci_t* e)
{
    uint8_t j=0;
    for (j=0; j<e->hc.rootPortCount; j++)
        ehci_writePort(e, j, PSTS_POWERON, 0);
    usb_delayMs(100); // power good, connect debounce

    e->enabledPortFlag = true;
    ehci_portCheck(e);
}

void ehci_resetPort(ehci_t* e, uint8_t j)
{
  #ifdef _EHCI_DIAGNOSIS_
    Printf("Reset port %u\n", j+1);
  #endif

    // This field is zero if Port Power is zero.
    ehci_writePort(e, j, PSTS_POWERON, 0);

    /*
     The HCHalted bit in the USBSTS register should be a zero before software attempts to use this bit.
     The host controller may hold Port Reset asserted to a one when the HCHalted bit is a one.
    */
    if (e->OpRegs->USBSTS & STS_HCHALTED) // TEST
    {
        Printf("\nHCHalted set to 1 (Not OK!)");
        ehci_showUSBSTS(e);
    }

    /*
     When software writes a one to this bit (from a zero), the bus reset sequence as defined in the USB Specification Revision 2.0 is started.
     Software writes a zero to this bit to terminate the bus reset sequence.
     Software must keep this bit at a one long enough to ensure the reset sequence, as specified in the USB Specification Revision 2.0, completes.
     Note: when software writes this bit to a one, it must also write a zero to the Port Enable bit.
    */
    // start reset sequence
    ehci_writePort(e, j, PSTS_PORT_RESET, PSTS_ENABLED);
    usb_delayMs(50);             // USB 2.0 spec: 50 ms port reset
    ehci_writePort(e, j, 0, PSTS_PORT_RESET); // stop reset sequence

    EHCI_WAIT((e->OpRegs->PORTSC[j] & PSTS_PORT_RESET) == 0, 10); // spec: at most 2 ms
    usb_delayMs(10);             // USB 2.0, 7.1.7.5: reset recovery time
}



/*******************************************************************************************************
*                                                                                                      *
*                                              ehci handler                                            *
*                                                                                                      *
*******************************************************************************************************/

void ehci_handler(pciDev_t* device)
{
    // Check if an EHCI controller issued this interrupt
    ehci_t* e = device->data;
    bool found = false;
    element* el = ehci.head;
    for (el = ehci.head; el != 0; el = el->next)
    {
        if (el->data == e)
        {
            found = true;
            break;
        }
    }

    if (!found || e == 0) // Interrupt did not come from EHCI device
    {
      #ifdef _EHCI_DIAGNOSIS_
        Printf("Interrupt did not came from EHCI device!\n");
      #endif
        return;
    }

    uint32_t val = e->OpRegs->USBSTS;

    if (val==0) // Interrupt came from another EHCI device
    {
      #ifdef _EHCI_DIAGNOSIS_
        Printf("Interrupt came from another EHCI device!\n");
      #endif
        return;
    }

    e->OpRegs->USBSTS = val; // reset interrupt


  #ifdef _EHCI_DIAGNOSIS_
    if (!(val & STS_FRAMELIST_ROLLOVER) && !(val & STS_USBINT))
    {
        Printf("\nehci_handler: ");
    }
  #endif

    // Enumeration, teardown and controller restart sleep and take locks.
    // The interrupt only records the event, ehci_pollDisk() does the work.
    if (val & STS_PORT_CHANGE)
        e->portChangePending = true;

    if (val & STS_FRAMELIST_ROLLOVER)
    {
        //Printf("Frame List Rollover Interrupt");
    }

    if (val & STS_HOST_SYSTEM_ERROR)
    {
        e->restartPending = true;
    }

    if (val & STS_ASYNC_INT)
    {
        e->USBasyncIntPending = false;
      #ifdef _EHCI_DIAGNOSIS_
        Printf("Interrupt on Async Advance");
      #endif
    }

    if (val & STS_USBINT)
    {
        // Printf("USB Interrupt"); // Issued on completion of qTD/iTD if IOC is set
    }
}



/*******************************************************************************************************
*                                                                                                      *
*                                              PORT CHANGE                                             *
*                                                                                                      *
*******************************************************************************************************/

void ehci_portCheck(ehci_t* e)
{
    uint8_t j=0;
    for (j=0; j<e->hc.rootPortCount; j++)
    {
        hc_port_t* port = e->hc.ports.data[j];
        uint32_t portsc = e->OpRegs->PORTSC[j];

        if (portsc & PSTS_CHANGE_BITS)
            ehci_writePort(e, j, portsc & PSTS_CHANGE_BITS, 0); // acknowledge

        if (portsc & PSTS_CONNECTED_CHANGE)
            port->probeAttempts = 0;

        // A quick replug shows "connected" again, but the old device is gone all the same.
        if (port->device && ((portsc & PSTS_CONNECTED_CHANGE) || !(portsc & PSTS_CONNECTED)))
        {
            Printf("\nEHCI port %u: device removed", j+1);
            hc_detachHubChildDevice(&e->hc, j);
        }

        if ((portsc & PSTS_CONNECTED) && !(portsc & PSTS_COMPANION_HC_OWNED) &&
            !port->connected && port->probeAttempts < 3)
        {
            port->probeAttempts++;
            ehci_checkPortLineStatus(e, j);
        }
    }
}

void ehci_checkPortLineStatus(ehci_t* e, uint8_t j)
{
    if (!(e->OpRegs->PORTSC[j] & PSTS_CONNECTED))
    {
        Printf("\nline state: -");
        return;
    }

    usb_delayMs(100); // connect debounce (USB 2.0, 7.1.7.3)

    uint8_t lineStatus = (e->OpRegs->PORTSC[j]>>10) & 3; // bits 11:10

    static const char* const state[] = {"SE0", "K-state", "J-state", "undefined"};
  #ifdef _EHCI_DIAGNOSIS_
    // field lineStatus is valid only when the port enable bit is zero and the current connect status bit is set to a one
    Printf("\nehci_checkPortLineStatus:  PSTS_ENABLED: %u  PSTS_CONNECTED: %u", e->OpRegs->PORTSC[j] & PSTS_ENABLED, e->OpRegs->PORTSC[j] & PSTS_CONNECTED);
    Printf("\nport %u: %xh, line: %yh (%s) ", j+1, e->OpRegs->PORTSC[j], lineStatus, state[lineStatus]);
  #else
    Printf("\nline state: %s", state[lineStatus]);
  #endif

    switch (lineStatus)
    {
        case 1: // K-state, release ownership of port, because a low speed device is attached
            if(e->CapRegs->HCSPARAMS & 0xF000)
                ehci_writePort(e, j, PSTS_COMPANION_HC_OWNED, 0); // release it to the cHC (if there is one)
            break;
        case 0: // SE0
        case 2: // J-state
        case 3: // undefined
            ehci_detectDevice(e, j); // cf. spec: reset necessary for SE0, J-state, undefined
            break;
    }
}

void ehci_detectDevice(ehci_t* e, uint8_t j)
{
    ehci_resetPort(e,j);
    if (e->enabledPortFlag && (e->OpRegs->PORTSC[j] & PSTS_POWERON)) // power on
    {
        // ehci only set PSTS_ENABLED when the reset sequence determines that the attached device is a high-speed device
        if (e->OpRegs->PORTSC[j] & PSTS_ENABLED)
        {
        	Printf( "Port: %u, hi-speed device attached", j+1);
            hc_setupUSBDevice(&e->hc, j, USB_HIGHSPEED);

            // Enumeration failed: clean up, ehci_portCheck() tries again
            usb_device_t* device = e->hc.ports.data[j]->device;
            if (!device || !device->ready)
                hc_detachHubChildDevice(&e->hc, j);
        }
        else // Full speed
        {
            if (e->CapRegs->HCSPARAMS & 0xF000)
                ehci_writePort(e, j, PSTS_COMPANION_HC_OWNED, 0); // release it to the cHC (if there is one)
        }
    }
}


void ehci_showUSBSTS(ehci_t* e)
{
  #ifdef _EHCI_DIAGNOSIS_
    Printf("\nUSB status: ");
    Printf("%Xh", e->OpRegs->USBSTS);
  #endif
    // These bits are read-only. Writing the register back would acknowledge pending events.
    uint32_t sts = e->OpRegs->USBSTS;
    if (sts & STS_HCHALTED)         Printf("\nHCHalted");
    if (sts & STS_RECLAMATION)      Printf("\nReclamation");
    if (sts & STS_PERIODIC_ENABLED) Printf("\nPeriodic Schedule Status");
    if (sts & STS_ASYNC_ENABLED)    Printf("\nAsynchronous Schedule Status");
}



/*******************************************************************************************************
*                                                                                                      *
*                                            Transactions                                              *
*                                                                                                      *
*******************************************************************************************************/


void ehci_setupTransfer(usb_transfer_t* transfer)
{
    if (transfer->type == USB_ISOCHRONOUS)
    {
        ehci_iTDchainTransfer_t* iTDchainTransfer = AllocateMemory(sizeof(ehci_iTDchainTransfer_t));
        MemSet(iTDchainTransfer, 0, sizeof(ehci_iTDchainTransfer_t));
        uint32_t cfg = transfer->data ? *(uint32_t*)transfer->data : ((1U << 16) | 1U);
        iTDchainTransfer->times = WORD2(cfg) ? WORD2(cfg) : 1;
        iTDchainTransfer->numChain = WORD1(cfg) ? WORD1(cfg) : 1;
        iTDchainTransfer->iTD = AllocateMemory(iTDchainTransfer->times * iTDchainTransfer->numChain * sizeof(ehci_iTD_t));

        transfer->data = iTDchainTransfer;

 //       serial_log(SER_LOG_EHCI_ITD, "\n\n>>>>>> number of chains: %u, chain length: %u ==> %u iTD <<<<<<", iTDchainTransfer->numChain, iTDchainTransfer->times, (uint32_t)iTDchainTransfer->numChain * (uint32_t)iTDchainTransfer->times * 8);
 //       serial_log(SER_LOG_EHCI_ITD, "\nmax Transfer: %u bytes", (uint32_t)iTDchainTransfer->numChain * (uint32_t)iTDchainTransfer->times * 8 * 3072);

        ehci_createiTDchain(transfer, iTDchainTransfer);
    }
    else
    {
        transfer->data = AllocateMemory(sizeof(ehci_qhd_t)); // the heap aligns to 1 KiB
    }
}

void ehci_setupTransaction(usb_transfer_t* transfer, usb_transaction_t* uTransaction, bool toggle, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t index, uint16_t length)
{
    ehci_transaction_t* eTransaction = uTransaction->data = AllocateMemory(sizeof(ehci_transaction_t));
    eTransaction->length = 8;
    eTransaction->qTDBuffer = 0;
    eTransaction->qTD = ehci_createQTD_SETUP(1, toggle, type, req, hiVal, loVal, index, length, &eTransaction->qTDBuffer);
    if (transfer->transactions.tail)
    {
        ehci_transaction_t* eLastTransaction = ((usb_transaction_t*)transfer->transactions.tail->data)->data;
        eLastTransaction->qTD->next = paging_getPhysAddr(eTransaction->qTD);
    }
}

void ehci_inTransaction(usb_transfer_t* transfer, usb_transaction_t* uTransaction, bool toggle, void* buffer, size_t length)
{
    if (transfer->type == USB_ISOCHRONOUS)
    {
        // serial_log(SER_LOG_EHCI_ITD, "\nehci_inTransaction");

        ehci_iTDchainTransfer_t* ehci_iTDchainTransfer = (ehci_iTDchainTransfer_t*)transfer->data;
        ehci_iTD_t* iTD = ehci_iTDchainTransfer->iTD;

        if (buffer)
        {
            uTransaction->data = buffer;
            ehci_iTDchainTransfer->length = length;

            uint16_t k=0;
            for (k=0; k<ehci_iTDchainTransfer->numChain; k++)
            {
            	uint16_t j=0;
                for (j=0; j<ehci_iTDchainTransfer->times; j++)
                {
                     iTD->buffer[1] |= BIT(11); // Direction (I/O). 0 = OUT; 1 = IN
                     iTD++;
                }
            }
        }
    }
    else
    {
        ehci_transaction_t* eTransaction = uTransaction->data = AllocateMemory(sizeof(ehci_transaction_t));
        eTransaction->length = length;
        eTransaction->qTDBuffer = buffer;
        eTransaction->qTD = ehci_createQTD_IO(1, USB_TT_IN, toggle, length, &eTransaction->qTDBuffer);
        if (buffer)
            eTransaction->qTDBuffer = 0;
        if (transfer->transactions.tail)
        {
            ehci_transaction_t* eLastTransaction = ((usb_transaction_t*)transfer->transactions.tail->data)->data;
            eLastTransaction->qTD->next = paging_getPhysAddr(eTransaction->qTD);
        }
    }
}

void ehci_outTransaction(usb_transfer_t* transfer, usb_transaction_t* uTransaction, bool toggle, const void* buffer, size_t length)
{
    if (transfer->type == USB_ISOCHRONOUS)
    {
        // serial_log(SER_LOG_EHCI_ITD, "\nehci_inTransaction");

        ehci_iTDchainTransfer_t* ehci_iTDchainTransfer = (ehci_iTDchainTransfer_t*)transfer->data;
        ehci_iTD_t* iTD = ehci_iTDchainTransfer->iTD;

        if (buffer != 0)
        {
            uTransaction->data = (void*)buffer;

            uint16_t k=0;
            for (k=0; k<ehci_iTDchainTransfer->numChain; k++)
            {
            	uint16_t j=0;
                for (j=0; j<ehci_iTDchainTransfer->times; j++)
                {
                     iTD->buffer[1] &= ~BIT(11); // Direction (I/O). 0 = OUT; 1 = IN
                     iTD++;
                }
            }
        }
    }
    else
    {
        ehci_transaction_t* eTransaction = uTransaction->data = AllocateMemory(sizeof(ehci_transaction_t));
        eTransaction->length = length;
        eTransaction->qTDBuffer = 0;
        eTransaction->qTD = ehci_createQTD_IO(1, USB_TT_OUT, toggle, length, &eTransaction->qTDBuffer);
        if (buffer != 0 && length != 0)
            MemCpy(eTransaction->qTDBuffer, buffer, length);
        if (transfer->transactions.tail)
        {
            ehci_transaction_t* eLastTransaction = ((usb_transaction_t*)transfer->transactions.tail->data)->data;
            eLastTransaction->qTD->next = paging_getPhysAddr(eTransaction->qTD);
        }
    }
}

// Low and full speed devices behind a high speed hub are reached with split
// transactions through the transaction translator of that hub.
static void ehci_setSplitTransaction(ehci_qhd_t* qh, usb_transfer_t* transfer)
{
    usb_device_t* device = transfer->device;
    if (device->speed == USB_HIGHSPEED)
        return;
    hc_port_t* port = device->port->data;
    while (port && port->parentHub && port->parentHub->speed != USB_HIGHSPEED)
        port = port->parentHub->port->data; // full speed hub in between
    if (!port || !port->parentHub)
        return;
    qh->endpointSpeed       = (device->speed == USB_LOWSPEED) ? 1 : 0;
    qh->controlEndpointFlag = (transfer->type == USB_CONTROL) ? 1 : 0;
    qh->hubAddr             = port->parentHub->num;
    qh->portNumber          = port->hubPort;
    if (transfer->type == USB_INTERRUPT)
    {
        qh->interruptScheduleMask = 0x01; // start split in micro-frame 0
        qh->splitCompletionMask   = 0x1C; // complete split in micro-frames 2-4
    }
}

void ehci_scheduleTransfer(usb_transfer_t* transfer)
{
    ehci_t* e = (ehci_t*)((hc_port_t*)transfer->device->port->data)->hc;

    ehci_transaction_t* firstTransaction = ((usb_transaction_t*)transfer->transactions.head->data)->data;

    uint8_t s_mask = 0;
    if (transfer->type == USB_INTERRUPT)
        s_mask = BIT(7);

    if (transfer->type != USB_ISOCHRONOUS)
    {
        ehci_createQH(transfer->data, BIT(0), firstTransaction->qTD, 0, transfer->device->num, transfer->endpoint->address, transfer->packetSize, s_mask);
        ehci_setSplitTransaction(transfer->data, transfer);
        ehci_transaction_t* lastTransaction = ((usb_transaction_t*)transfer->transactions.tail->data)->data;
        if (transfer->type != USB_INTERRUPT)
        {
            lastTransaction->qTD->token.interrupt = 0x1; // Receive interrupt from last qTD

            // A short packet ends the data: go on with the status stage of a control
            // transfer, stop the queue of a bulk transfer.
            element* elem;
            for (elem = transfer->transactions.head; elem != transfer->transactions.tail; elem = elem->next)
            {
                usb_transaction_t* uT = elem->data;
                if (uT->type == USB_TT_IN)
                    ((ehci_transaction_t*)uT->data)->qTD->nextAlt = (transfer->type == USB_CONTROL) ?
                        paging_getPhysAddr(lastTransaction->qTD) : paging_getPhysAddr(e->stopQTD);
            }
        }
    }

    if (transfer->type == USB_CONTROL || transfer->type == USB_BULK)
    {
        ehci_addToAsyncScheduler(e, transfer);
    }
    else if (transfer->type == USB_INTERRUPT || transfer->type == USB_ISOCHRONOUS)
    {
        //serial_log(SER_LOG_EHCI_ITD, "\nehci_scheduleTransfer");
        ehci_addToPeriodicScheduler(e, transfer);
    }
}

bool ehci_pollTransfer(usb_transfer_t* transfer)
{
    if (!transfer || transfer->type != USB_INTERRUPT)
        return false;

    bool completed = true;
    bool ok = true;
    element* elem;
    for (elem = transfer->transactions.head; elem; elem = elem->next)
    {
        ehci_transaction_t* transaction = ((usb_transaction_t*)elem->data)->data;
        if (!transaction || !transaction->qTD)
            return false;

        uint8_t status = transaction->qTD->token.status;
        if (status & 0x80) // Active bit still set
        {
            completed = false;
            break;
        }
        if (status & 0x78) // Halted | DataBufferError | Babble | TransactionError
        {
            ok = false;
        }
    }

    if (!completed)
        return false;

    // Re-arm qTD and QH overlay for next periodic interrupt IN report
    ehci_qhd_t* qh = (ehci_qhd_t*)transfer->data;
    for (elem = transfer->transactions.head; elem; elem = elem->next)
    {
        ehci_transaction_t* transaction = ((usb_transaction_t*)elem->data)->data;
        ehci_qtd_t* qtd = transaction->qTD;
        qtd->token.status = 0x80; // Active
        qtd->token.errorCounter = 3;
        qtd->token.currPage = 0;
        qtd->token.bytes = transaction->length;
        if (ok)
        {
            qtd->token.dataToggle = transfer->endpoint->toggle;
            transfer->endpoint->toggle = !transfer->endpoint->toggle;
        }
    }

    ehci_transaction_t* firstTransaction = ((usb_transaction_t*)transfer->transactions.head->data)->data;
    if (qh && firstTransaction && firstTransaction->qTD)
    {
        qh->qtd.next = (uint32_t)paging_getPhysAddr(firstTransaction->qTD);
        qh->qtd.token.status = 0;
    }

    transfer->success = ok;
    return ok;
}

void ehci_waitForTransfer(usb_transfer_t* transfer)
{
    transfer->success = true;
    transfer->actualLength = 0;
    bool shortPacket = false;
    element* elem = transfer->transactions.head;
    for (elem = transfer->transactions.head; elem != 0; elem = elem->next)
    {
        ehci_transaction_t* transaction = ((usb_transaction_t*)elem->data)->data;

        if (transfer->type == USB_ISOCHRONOUS)
        {
            if (((usb_transaction_t*)elem->data)->type == USB_TT_OUT)
            {
                transfer->success = false; // isochronous OUT is not implemented for EHCI
                return;
            }
            ehci_iTDchainTransfer_t* ehci_iTDchainTransfer = (ehci_iTDchainTransfer_t*)transfer->data;
            ehci_iTD_t* iTD = ehci_iTDchainTransfer->iTD;

            if (!ehci_iTDchainTransfer->veryLast_iTD) // out of memory
            {
                transfer->success = false;
                return;
            }

            // Packets are smaller than their 3 KiB slots: hand them out without gaps.
            uint32_t bytesTransferred = 0;
            BYTE* dest = ((usb_transaction_t*)elem->data)->data;

            uint16_t k=0;
            for (k=0; k<ehci_iTDchainTransfer->numChain; k++)
            {
             	uint16_t j=0;
                for (j=0; j<ehci_iTDchainTransfer->times; j++)
                {
                    BYTE* source = (BYTE*)ehci_iTDchainTransfer->iTDvirtBuffer0 +
                                   (k * ehci_iTDchainTransfer->times + j) * EHCI_ITD_BUFFER;
                	uint8_t i=0;
                    for (i=0; i<8; i++)
                    {
                        uint32_t len = iTD->tsc[i].transactionLength;
                        if (iTD->tsc[i].status_Active || iTD->tsc[i].status_DataBufferError ||
                            iTD->tsc[i].status_Babble || iTD->tsc[i].status_TransactionError)
                            continue;
                        if (!dest || bytesTransferred + len > ehci_iTDchainTransfer->length)
                            continue;
                        MemCpy(dest + bytesTransferred, source + i * 3072, len);
                        bytesTransferred += len;
                    }

                    iTD++;
                }
            }
            transfer->actualLength = bytesTransferred;
            transfer->success = !transfer->device->gone;
        }
        else
        {
            usb_transaction_t* uT = elem->data;
            ehci_qtdToken_t token = transaction->qTD->token;

            // Data stages after a short packet were skipped by the controller
            if (shortPacket && !(transfer->type == USB_CONTROL && elem == transfer->transactions.tail))
            {
                if (transfer->type == USB_BULK)
                {
                    transfer->endpoint->toggle = token.dataToggle;
                    break;
                }
                continue;
            }
            if (token.status & (BIT(7) | BIT(6))) // still active (timeout, unplugged) or halted
            {
                transfer->success = false;
                if (transfer->type == USB_BULK)
                    transfer->endpoint->toggle = token.dataToggle; // this packet was not transferred
                break;
            }
            uint32_t left = min(token.bytes, transaction->length);
            if (uT->type != USB_TT_SETUP)
                transfer->actualLength += transaction->length - left;
            if (uT->type == USB_TT_IN && left > 0)
                shortPacket = true;
        }
    }
}

void ehci_destructTransfer(usb_transfer_t* transfer)
{
    ehci_t* e = (ehci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    if (transfer->type == USB_ISOCHRONOUS)
    {
        ehci_iTDchainTransfer_t* ehci_iTDchainTransfer = (ehci_iTDchainTransfer_t*)transfer->data;
        if (ehci_iTDchainTransfer->iTDblock)
            FreeMemory(ehci_iTDchainTransfer->iTDblock);
        FreeMemory(ehci_iTDchainTransfer->iTD);
        FreeMemory(transfer->data);
    }
    else
    {
        if (transfer->type == USB_INTERRUPT && transfer->transactions.head)
            ehci_removeInterruptQH(e, transfer->data);
        if (!transfer->data)
            return; // the controller may still use the descriptors: rather leak them
        FreeMemory(transfer->data);
        element* elem;
        for (elem = transfer->transactions.head; elem != 0; elem = elem->next)
        {
            ehci_transaction_t* transaction = ((usb_transaction_t*)elem->data)->data;
            if (!transaction)
                continue;
            if (transaction->qTDBuffer)
                FreeMemory(transaction->qTDBuffer);
            FreeMemory(transaction->qTD);
            FreeMemory(transaction);
        }
    }
}

void ehci_pollDisk(port_t* dev)
{
    if (!dev || !dev->data) return;
    ehci_t* e = (ehci_t*)((hc_port_t*)dev->data)->hc;
    if (!e || !e->OpRegs || !e->enabledPortFlag) return;
    if (dev->data != hc_getPort(&e->hc, 0)) return; // once per controller and cycle

    if (e->restartPending)
    {
        e->restartPending = false;
        DebugLog_Write("EHCI", "HOST_SYSTEM_ERROR sts=0x%X restarts=%u", e->OpRegs->USBSTS, (unsigned)e->restarts);
        uint8_t j;
        for (j = 0; j < e->hc.rootPortCount; j++)
            if (e->hc.ports.data[j]->device)
                hc_detachHubChildDevice(&e->hc, j);
        if (e->restarts >= 3)
        {
            e->enabledPortFlag = false; // broken hardware, do not loop forever
            return;
        }
        e->restarts++;
        ehci_start(e);
        return;
    }

    if (e->OpRegs->USBSTS & STS_PORT_CHANGE)
        e->OpRegs->USBSTS = STS_PORT_CHANGE;
    e->portChangePending = false;

    // Also looks at the port state itself, so a lost interrupt or a failed
    // enumeration is picked up in the next cycle.
    if (!(e->OpRegs->USBSTS & STS_HCHALTED))
        ehci_portCheck(e);
}

/*
* Copyright (c) 2009-2016 The PrettyOS Project. All rights reserved.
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
