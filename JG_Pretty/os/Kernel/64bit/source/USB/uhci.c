/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss f?r die Verwendung dieses Sourcecodes siehe unten
*/

#include "uhci.h"
#include "irq.h"
#include "../DynamicMemory.h"
#include "usb.h"
#include "../utility.h"
#include "../PIT.h"
#include "../DebugLog.h"
#include "../../../32bit/source/page.h"

static list_t uhci = list_init();


static void uhci_start(uhci_t* u);
static void uhci_portCheck(uhci_t* u);
static void uhci_handler(pciDev_t* device);
static void uhci_initHC(uhci_t* u);
static void uhci_resetHC(uhci_t* u);
static void uhci_enablePorts(uhci_t* u);
static void uhci_resetPort(uhci_t* u, uint8_t port);
static uhciTD_t* uhci_createTD_SETUP(hc_port_t* port, uintptr_t next, bool toggle, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t i, uint16_t length, uint32_t device, uint8_t endpoint);
static uhciTD_t* uhci_createTD_IO(hc_port_t* port, uintptr_t next, uint8_t direction, bool toggle, uint16_t tokenBytes, uint32_t device, uint8_t endpoint, void* buffer, size_t duplicates);
static void      uhci_fillQH(uhci_t* u, uhciQH_t* head, const uhciTD_t* firstTD, bool terminate);


void uhci_install(pciDev_t* PCIdev)
{
  #ifdef _UHCI_DIAGNOSIS_
    Printf("\n>>>uhci_install<<<");
  #endif

    static uint8_t numHC = 0;
    element* elem = list_alloc_elem(sizeof(uhci_t), "uhci");
    uhci_t* u = elem->data;
    u->PCIdevice  = PCIdev;
    u->PCIdevice->data = u;
    u->num = numHC++;
    u->enabledPortFlag = false;

    u->interruptQHHead = 0;

    uint8_t i;
    u->bar = 0;
    for (i = 0; i < 6; i++)
    {
        if (PCIdev->bar[i].memoryType == PCI_IO)
        {
            u->bar = PCIdev->bar[i].baseAddress;
            u->memSize = PCIdev->bar[i].memorySize;

            Printf("bar found %d memSize %d\n",i,u->memSize);
            break;
        }
    }
    if (!u->bar)
    {
        Printf("\nUHCI: No valid I/O BAR found!");
        return;
    }

    list_append_elem(&uhci, elem);

    //char str[10];
    //snPrintf(str, 10, "UHCI %u", u->num+1);

    uhci_start(u);

//    task_t* thread = create_cthread((void*)&uhci_start, str);
    //task_passStackParameter(thread, &u, sizeof(u));
    //scheduler_insertTask(thread);
}

static void uhci_start(uhci_t* u)
{
  #ifdef _UHCI_DIAGNOSIS_
    Printf("\n>>>startUHCI<<<\n");
  #endif

    uhci_initHC(u);

    Printf("\n\n>>> Press key to close this console. <<<");
//    getch();
}

static void uhci_initHC(uhci_t* u)
{
    Printf("Initialize UHCI Host Controller:");

    // prepare PCI command register
    uint16_t pciCommandRegister = pci_configRead(u->PCIdevice, PCI_COMMAND, 2);
    pci_configWrite_word(u->PCIdevice, PCI_COMMAND, pciCommandRegister | PCI_CMD_IO | PCI_CMD_BUSMASTER); // resets status register, sets command register

  #ifdef _UHCI_DIAGNOSIS_
    Printf("\nPCI Command Register before:          %d", pciCommandRegister);
    Printf("\nPCI Command Register plus bus master: %d", pci_configRead(u->PCIdevice, PCI_COMMAND, 2));
 #endif

    if (!u->irqInstalled) // not again when the controller is restarted
    {
        irq_installPCIHandler(u->PCIdevice->irq, uhci_handler, u->PCIdevice);
        u->irqInstalled = true;
    }

    uhci_resetHC(u);
}

// All frames start with the interrupt QHs, the last of them links to the QH for control and bulk
static void uhci_updateFrameList(uhci_t* u)
{
    void* first = u->interruptQHHead ? (void*)u->interruptQHHead : (void*)u->qhPointerVirt;
    uint32_t entry = (uint32_t)paging_getPhysAddr(first) | BIT_QH;
    uint32_t i;
    for (i = 0; i < 1024; i++)
        u->framelistAddrVirt->frPtr[i] = entry;
}

static void uhci_resetHC(uhci_t* u)
{
  #ifdef _UHCI_DIAGNOSIS_
    Printf("\n\n>>>uhci_resetHostController<<<\n");
  #endif

    // http://www.lowlevel.eu/wiki/Universal_Host_Controller_Interface#Informationen_vom_PCI-Treiber_holen

    uint16_t legacySupport = pci_configRead(u->PCIdevice, UHCI_PCI_LEGACY_SUPPORT, 2);

    OutPortWord(u->bar + UHCI_USBCMD, UHCI_CMD_GRESET);
    Sleep(50); // at least 50 msec
    OutPortWord(u->bar + UHCI_USBCMD, 0);

    // get number of valid root ports
    uint8_t i;
    uint8_t rootPortCount = (u->memSize - UHCI_PORTSC1) / 2; // each port has a two byte PORTSC register
    for (i=2; i<rootPortCount; i++)
    {
        uint16_t portVal = InPortWord(u->bar + UHCI_PORTSC1 + i * 2);
        if (((portVal & UHCI_PORT_VALID) == 0) || // reserved bit 7 is already read as 1
             (portVal == 0xFFFF))
        {
            rootPortCount = i;
            break;
        }
    }

    if (rootPortCount > UHCIPORTMAX)
    {
        rootPortCount = UHCIPORTMAX;
    }

    if (!u->hc.rootPortCount)
        hc_constructRootPorts(&u->hc, rootPortCount, &USB_UHCI);

  #ifdef _UHCI_DIAGNOSIS_
    Printf("\nUHCI root ports: %d", u->hc.rootPortCount);
  #endif

    uint16_t uhci_usbcmd = InPortWord(u->bar + UHCI_USBCMD);
    if ((legacySupport & ~(UHCI_PCI_LEGACY_SUPPORT_STATUS | UHCI_PCI_LEGACY_SUPPORT_NO_CHG | UHCI_PCI_LEGACY_SUPPORT_PIRQ)) ||
         (uhci_usbcmd & UHCI_CMD_RS)   ||
         (uhci_usbcmd & UHCI_CMD_CF)   ||
        !(uhci_usbcmd & UHCI_CMD_EGSM) ||
         (InPortWord(u->bar + UHCI_USBINTR) & UHCI_INT_MASK))
    {
        OutPortWord(u->bar + UHCI_USBSTS, UHCI_STS_MASK);    // reset all status bits
        Sleep(2);                                            // wait one frame
        pci_configWrite_word(u->PCIdevice, UHCI_PCI_LEGACY_SUPPORT, UHCI_PCI_LEGACY_SUPPORT_STATUS); // resets support status bits in Legacy support register
        OutPortWord(u->bar + UHCI_USBCMD, UHCI_CMD_HCRESET); // reset hostcontroller

        WAIT_FOR_CONDITION(!(InPortWord(u->bar + UHCI_USBCMD) & UHCI_CMD_HCRESET), 50, MSTOCOUNT(1), "USBCMD_HCRESET timed out!");

        OutPortWord(u->bar + UHCI_USBINTR, 0); // switch off all interrupts
        OutPortWord(u->bar + UHCI_USBCMD,  0); // switch off the host controller

        Printf("\nUHCI lagacy disable root ports: %d", u->hc.rootPortCount);

        for (i=0; i<u->hc.rootPortCount; i++) // switch off the valid root ports
        {
            OutPortWord(u->bar + UHCI_PORTSC1 + i*2, 0);
        }

    }

    // We work with a single QH for bulk and control transfers
    if (!u->qhPointerVirt) // the lists are kept when the controller is restarted
    {
        u->qhPointerVirt = AllocateMemory(sizeof(uhciQH_t));
        u->framelistAddrVirt = usb_allocAligned(sizeof(frPtr_t), 4096);
    }
    uhci_fillQH(u, u->qhPointerVirt, 0, true);

    // frame list
    uhci_updateFrameList(u);

    // define each millisecond one frame, provide physical address of frame list, and start at frame 0
    OutPortByte(u->bar + UHCI_SOFMOD, 0x40); // SOF cycle time: 12000. For a 12 MHz SOF counter clock input, this produces a 1 ms Frame period.

    OutPortDWord(u->bar + UHCI_FRBASEADD, (DWORD)paging_getPhysAddr((void*)u->framelistAddrVirt->frPtr));
    OutPortWord(u->bar + UHCI_FRNUM, 0);

    // set PIRQ
    pci_configWrite_word(u->PCIdevice, UHCI_PCI_LEGACY_SUPPORT, UHCI_PCI_LEGACY_SUPPORT_PIRQ);

    // start hostcontroller and mark it configured with a 64-byte max packet
    OutPortWord(u->bar + UHCI_USBCMD, UHCI_CMD_RS | UHCI_CMD_CF | UHCI_CMD_MAXP);
    OutPortWord(u->bar + UHCI_USBINTR, UHCI_INT_MASK);  // switch on all interrupts

    for (i=0; i<u->hc.rootPortCount; i++) // reset the CSC of the valid root ports
    {
        OutPortWord(u->bar + UHCI_PORTSC1 + i*2, UHCI_PORT_CS_CHANGE);
    }

    OutPortWord(u->bar + UHCI_USBCMD, UHCI_CMD_RS | UHCI_CMD_CF | UHCI_CMD_MAXP | UHCI_CMD_FGR);
    Sleep(20);
    OutPortWord(u->bar + UHCI_USBCMD, UHCI_CMD_RS | UHCI_CMD_CF | UHCI_CMD_MAXP);
    Sleep(50);

  #ifdef _UHCI_DIAGNOSIS_
    Printf("\n\nRoot-Ports   port1: %d  port2: %d\n", InPortWord (u->bar + UHCI_PORTSC1), InPortWord (u->bar + UHCI_PORTSC2));
  #endif

    bool run = InPortWord(u->bar + UHCI_USBCMD) & UHCI_CMD_RS;

    if (!(InPortWord(u->bar + UHCI_USBSTS) & UHCI_STS_HCHALTED))
    {
        Printf("\n\nRunStop bit: %d\n", run);

        uhci_enablePorts(u); // attaches the ports
    }
    else
    {
        Printf("\nFatal Error: UHCI - HCHalted. Ports will not be enabled.");
        Printf("\nRunStop Bit: %d  Frame Number: %d", run, InPortWord(u->bar + UHCI_FRNUM));
    }


}

// ports

static void uhci_enablePorts(uhci_t* u)
{
  #ifdef _UHCI_DIAGNOSIS_
    Printf("\n\n>>>uhci_enablePorts<<<\n");
  #endif

    u->enabledPortFlag = true;
    uhci_portCheck(u);
}

static void uhci_resetPort(uhci_t* u, uint8_t port)
{
    OutPortWord(u->bar + UHCI_PORTSC1 + 2*port, UHCI_PORT_RESET);
    usb_delayMs(50); // USB 2.0 spec: 50ms root port reset
    OutPortWord(u->bar + UHCI_PORTSC1 + 2*port, InPortWord(u->bar + UHCI_PORTSC1 + 2*port) & ~(UHCI_PORT_RESET | UHCI_PORT_CHANGE_BITS)); // clear reset bit

    // wait and check, whether reset bit is really zero
    WAIT_FOR_CONDITION((InPortWord(u->bar + UHCI_PORTSC1 + 2 * port) & UHCI_PORT_RESET) == 0, 20, 20, "\nTimeour Error: Port did not reset! ");

    // Enable at once: without traffic for 3 ms the device would go to suspend
    uint8_t n;
    for (n = 0; n < 10; n++)
    {
        OutPortWord(u->bar + UHCI_PORTSC1 + 2 * port, UHCI_PORT_CHANGE_BITS // clear Change-Bits Connected and Enabled
                 | UHCI_PORT_ENABLE);      // set Enable-Bit
        WaitUsingDirectPIT(60);
        if (InPortWord(u->bar + UHCI_PORTSC1 + 2 * port) & UHCI_PORT_ENABLE)
            break;
    }
    usb_delayMs(10); // reset recovery

  #ifdef _UHCI_DIAGNOSIS_
    Printf("Port Status: %d", InPortWord(u->bar + UHCI_PORTSC1 + 2 * port));
    //waitForKeyStroke();
  #endif
}


/*******************************************************************************************************
*                                                                                                      *
*                                              uhci handler                                            *
*                                                                                                      *
*******************************************************************************************************/

static void uhci_handler(pciDev_t* device)
{
    // Check if an UHCI controller issued this interrupt
    if (!device)
        return;
    uhci_t* u = device->data;
    bool found = false;
    element* el;
    for (el = uhci.head; el != 0; el = el->next)
    {
        if (el->data == u)
        {
            found = true;
            break;
        }
    }

    if (!found || u == 0) // Interrupt did not came from UHCI device
    {
      #ifdef _UHCI_DIAGNOSIS_
        Printf("Interrupt did not came from UHCI device!\n");
      #endif
        return;
    }

    uint16_t reg = u->bar + UHCI_USBSTS;
    uint16_t val = InPortWord(reg);

    if (val==0) // Interrupt came from another UHCI device
    {
      #ifdef _UHCI_DIAGNOSIS_
        Printf("Interrupt came from another UHCI device!\n");
      #endif
        return;
    }

    OutPortWord(reg, val); // reset interrupt

    // The restart sleeps and takes locks, uhci_pollDisk() does it.
    if (val & (UHCI_STS_HC_PROCESS_ERROR | UHCI_STS_HOST_SYSTEM_ERROR))
        u->restartPending = true;
}


/*******************************************************************************************************
*                                                                                                      *
*                                              PORT CHANGE                                             *
*                                                                                                      *
*******************************************************************************************************/

static void uhci_showPortState(uint16_t val)
{
  #ifdef _UHCI_DIAGNOSIS_
    if (val & UHCI_PORT_RESET)           {Printf(" RESET");}

    if (val & UHCI_SUSPEND)              {Printf(" SUSPEND");}
    if (val & UHCI_PORT_RESUME_DETECT)   {Printf(" RESUME DETECT");}

    if (val & UHCI_PORT_LOWSPEED_DEVICE) {Printf(" LOWSPEED DEVICE");}
    else                                 {Printf(" FULLSPEED DEVICE");}
    if (val & BIT(5))                    {Printf(" Line State: D-");}
    if (val & BIT(4))                    {Printf(" Line State: D+");}

    if (val & UHCI_PORT_ENABLE_CHANGE)   {Printf(" ENABLE CHANGE");}
    if (val & UHCI_PORT_ENABLE)          {Printf(" ENABLED");}

    if (val & UHCI_PORT_CS_CHANGE)       {Printf(" DEVICE CHANGE");}
    if (val & UHCI_PORT_CS)              {Printf(" DEVICE ATTACHED");}
    else                                 {Printf(" NO DEVICE ATTACHED");}
  #endif
}

static void uhci_portCheck(uhci_t* u)
{
    uint8_t j;
    for (j=0; j < u->hc.rootPortCount; j++)
    {
        hc_port_t* port = u->hc.ports.data[j];
        uint16_t reg = u->bar + UHCI_PORTSC1 + 2*j;
        uint16_t val = InPortWord(reg);

        // Acknowledge changes, but do not write 0 to the enable bit of a working port
        if (val & UHCI_PORT_CHANGE_BITS)
            OutPortWord(reg, val);
        if (val & UHCI_PORT_CS_CHANGE)
            port->probeAttempts = 0;

        // A quick replug shows "connected" again, but the old device is gone all the same.
        if (port->device && ((val & UHCI_PORT_CS_CHANGE) || !(val & UHCI_PORT_CS)))
        {
            Printf("\nUHCI %d: Port %d: device removed", u->num, j+1);
            hc_detachHubChildDevice(&u->hc, j);
        }

        if (!(val & UHCI_PORT_CS) || port->connected || port->probeAttempts >= 3)
            continue;

        port->probeAttempts++;
        usb_delayMs(100); // Wait until power is stable (USB 2.0, 9.1.2)
        val = InPortWord(reg);
        if (!(val & UHCI_PORT_CS))
            continue;
        Printf("\nUHCI %d: Port %d: %s device attached", u->num, j+1,
               (val & UHCI_PORT_LOWSPEED_DEVICE) ? "Lowspeed" : "Fullspeed");
        uhci_resetPort(u, j);   // reset on attached
        uhci_showPortState(InPortWord(reg));

        hc_setupUSBDevice(&u->hc, j, (val&UHCI_PORT_LOWSPEED_DEVICE)?USB_LOWSPEED:USB_FULLSPEED);

        // Enumeration failed: clean up and try again in the next cycle
        if (!port->device || !port->device->ready)
            hc_detachHubChildDevice(&u->hc, j);
    }
}

void uhci_pollDisk(port_t* dev)
{
    if (!dev || !dev->data) return;
    uhci_t* u = (uhci_t*)((hc_port_t*)dev->data)->hc;
    if (!u || !u->enabledPortFlag) return;
    if (dev->data != hc_getPort(&u->hc, 0)) return; // once per controller and cycle

    if (u->restartPending)
    {
        u->restartPending = false;
        DebugLog_Write("UHCI", "FATAL_ERROR restarts=%u", (unsigned)u->restarts);
        uint8_t j;
        for (j = 0; j < u->hc.rootPortCount; j++)
            if (u->hc.ports.data[j]->device)
                hc_detachHubChildDevice(&u->hc, j);
        if (u->restarts >= 3)
        {
            u->enabledPortFlag = false; // broken hardware, do not loop forever
            return;
        }
        u->restarts++;
        uhci_start(u);
        return;
    }

    uhci_portCheck(u);
}


/*******************************************************************************************************
*                                                                                                      *
*                                            Transactions                                              *
*                                                                                                      *
*******************************************************************************************************/

static bool isTransactionSuccessful(uhciTD_t* uTD);
static void uhci_showStatusbyteTD(uhciTD_t* uTD);

void uhci_setupTransfer(usb_transfer_t* transfer)
{
    uhci_t* u = (uhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    if (transfer->type == USB_INTERRUPT)
    {
        transfer->data = AllocateMemory(sizeof(uhci_intQH_t));
        MemSet(transfer->data, 0, sizeof(uhci_intQH_t));
    }
    else
        transfer->data = u->qhPointerVirt; // Use main QH
}

void uhci_setupTransaction(usb_transfer_t* transfer, usb_transaction_t* usbTransaction, bool toggle, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t i, uint16_t length)
{
    hc_port_t* port = (hc_port_t*)transfer->device->port->data;

    uhciTD_t* uTD = usbTransaction->data = uhci_createTD_SETUP(port, BIT_T, toggle, type, req, hiVal, loVal, i, length, transfer->device->num, transfer->endpoint->address);

  #ifdef _UHCI_DIAGNOSIS_
    usb_request_t* request = (usb_request_t*)uTD->virtBuffer;
    Printf("\ntype: %d req: %d valHi: %d valLo: %d index: %d len: %d", request->type, request->request, request->valueHi, request->valueLo, request->index, request->length);
    Printf("\nuhci_setup - \ttoggle: %d \tlength: %d \tdev: %d \tendp: %d", toggle, length, transfer->device->num, transfer->endpoint->address);
  #endif

    if (transfer->transactions.tail)
    {
        uhciTD_t* uTD_last = ((usb_transaction_t*)transfer->transactions.tail->data)->data;
        uTD_last->next = (paging_getPhysAddr(uTD) & 0xFFFFFFF0) | BIT_Vf; // build vertical TD queue // BIT_Vf=1 Depth first, BIT_Vf=0 Breadth first
    }
}

void uhci_inTransaction(usb_transfer_t* transfer, usb_transaction_t* usbTransaction, bool toggle, void* buffer, size_t length)
{
    hc_port_t* port = (hc_port_t*)transfer->device->port->data;

    uhciTD_t* uTD = usbTransaction->data = uhci_createTD_IO(port, BIT_T, UHCI_TD_IN, toggle, length, transfer->device->num, transfer->endpoint->address, buffer, transfer->type == USB_INTERRUPT ? 1 : 0);
    if (transfer->type == USB_ISOCHRONOUS)
    {
        uTD->isochrSelect = 1;
        uTD->errorCounter = 0;
        uTD->dataToggle = 0;
    }

  #ifdef _UHCI_DIAGNOSIS_
    Printf("\nuhci_in - \ttoggle: %d \tlength: %d \tdev: %d \tendp: %d", toggle, length, transfer->device->num, transfer->endpoint->address);
  #endif

    if (transfer->transactions.tail)
    {
        uhciTD_t* uTD_last = ((usb_transaction_t*)transfer->transactions.tail->data)->data;
        uTD_last->next = (paging_getPhysAddr(uTD) & 0xFFFFFFF0) | BIT_Vf; // build vertical TD queue // BIT_Vf=1 Depth first, BIT_Vf=0 Breadth first
        if (transfer->type == USB_INTERRUPT) // Refresh duplicate
            uTD_last[1].next = uTD_last[0].next;
    }
}

void uhci_outTransaction(usb_transfer_t* transfer, usb_transaction_t* usbTransaction, bool toggle, const void* buffer, size_t length)
{
    hc_port_t* port = (hc_port_t*)transfer->device->port->data;

    uhciTD_t* uTD = usbTransaction->data = uhci_createTD_IO(port, BIT_T, UHCI_TD_OUT, toggle, length, transfer->device->num, transfer->endpoint->address, 0, transfer->type == USB_INTERRUPT ? 1 : 0);
    if (transfer->type == USB_ISOCHRONOUS)
    {
        uTD->isochrSelect = 1;
        uTD->errorCounter = 0;
        uTD->dataToggle = 0;
    }

    if (buffer != 0 && length != 0)
    {
        MemCpy(uTD->virtBuffer, buffer, length);
    }

  #ifdef _UHCI_DIAGNOSIS_
    Printf("\nuhci_out - \ttoggle: %d \tlength: %d \tdev: %d \tendp: %d", toggle, length, transfer->device->num, transfer->endpoint->address);
  #endif

    if (transfer->transactions.tail)
    {
        uhciTD_t* uTD_last = ((usb_transaction_t*)transfer->transactions.tail->data)->data;
        uTD_last->next = (paging_getPhysAddr(uTD) & 0xFFFFFFF0) | BIT_Vf; // build vertical TD queue // BIT_Vf=1 Depth first, BIT_Vf=0 Breadth first
        if (transfer->type == USB_INTERRUPT) // Refresh duplicate
            uTD_last[1].next = uTD_last[0].next;
    }
}

void uhci_scheduleTransfer(usb_transfer_t* transfer)
{
  #ifdef _UHCI_DIAGNOSIS_
    Printf("\n\nuhci_issue_Transfer");
  #endif

    uhci_t* u = (uhci_t*)((hc_port_t*)transfer->device->port->data)->hc; // HC
    uhciTD_t* firstTD = ((usb_transaction_t*)transfer->transactions.head->data)->data;
    if (transfer->type == USB_INTERRUPT)
    {
        uhci_intQH_t* iqh = transfer->data;
        usb_lock(&u->intLock);
        // Chain this Interrupt QH in front of any existing Interrupt QHs -> main async QH
        iqh->next = u->interruptQHHead;
        if (u->interruptQHHead != 0)
            iqh->qh.next = (uint32_t)(paging_getPhysAddr(u->interruptQHHead) | BIT_QH);
        else
            iqh->qh.next = (uint32_t)(paging_getPhysAddr(u->qhPointerVirt) | BIT_QH);

        iqh->qh.transfer = (uint32_t)(paging_getPhysAddr(firstTD) & 0xFFFFFFF0);
        u->interruptQHHead = iqh;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        uhci_updateFrameList(u);
        usb_unlock(&u->intLock);
    }
    else
    {
        // Stop the queue at a short IN packet, so that the rest does not take data
        // that belongs to the next transfer.
        element* elem;
        if (transfer->type != USB_ISOCHRONOUS)
            for (elem = transfer->transactions.head; elem != transfer->transactions.tail; elem = elem->next)
                if (((usb_transaction_t*)elem->data)->type == USB_TT_IN)
                    ((uhciTD_t*)((usb_transaction_t*)elem->data)->data)->shortPacketDetect = 1;

        usb_lock(&u->lock); // released in uhci_waitForTransfer
        uhci_fillQH(u, transfer->data, firstTD, true);
    }

    transfer->success = true;

    // start scheduler, if necessary
    if (InPortWord(u->bar + UHCI_USBSTS) & UHCI_STS_HCHALTED)
    {
        OutPortWord(u->bar + UHCI_FRNUM, 0);
        OutPortWord(u->bar + UHCI_USBCMD, InPortWord(u->bar + UHCI_USBCMD) | UHCI_CMD_RS);
    }
}

bool uhci_pollTransfer(usb_transfer_t* transfer)
{
    // check completion
    transfer->success = true;
    bool completed = true;
    element* elem;
    for (elem = transfer->transactions.head; elem; elem = elem->next)
    {
        uhciTD_t* uTD = ((usb_transaction_t*)elem->data)->data;
        transfer->success = transfer->success && isTransactionSuccessful(uTD);
        completed = completed && !uTD->active;
    }
    if (!completed)
        return false;

    // Re-arm TD from clean duplicate copy (usb_inTransaction already pre-toggled endpoint->toggle for the next TD)
    for (elem = transfer->transactions.head; elem; elem = elem->next)
    {
        uhciTD_t* uTD = ((usb_transaction_t*)elem->data)->data;
        // After an error the device still expects the same toggle
        uTD[1].dataToggle = transfer->success ? transfer->endpoint->toggle : uTD->dataToggle;
        if (transfer->success)
            transfer->endpoint->toggle = !transfer->endpoint->toggle;
        MemCpy(uTD, uTD + 1, sizeof(*uTD));
    }

    // Re-arm QH transfer pointer ONLY (do NOT overwrite qh->next so sibling HID QHs stay chained!)
    uhciQH_t* qh = (uhciQH_t*)transfer->data;
    uhciTD_t* firstTD = ((usb_transaction_t*)transfer->transactions.head->data)->data;
    qh->transfer = (uint32_t)(paging_getPhysAddr(firstTD) & 0xFFFFFFF0);

    return transfer->success;
}

// Length fields are stored as n-1, 0x7FF stands for 0
static uint32_t uhci_tdRequested(const uhciTD_t* uTD) { return (uTD->maxLength    + 1U) & 0x7FF; }
static uint32_t uhci_tdDone(const uhciTD_t* uTD)      { return (uTD->actualLength + 1U) & 0x7FF; }

// Device is gone, or the root port it is plugged into lost its connection
static bool uhci_unplugged(uhci_t* u, usb_transfer_t* transfer)
{
    if (transfer->device->gone)
        return true;
    uint8_t j;
    for (j = 0; j < u->hc.rootPortCount; j++)
        if (u->hc.ports.data[j] == transfer->device->port->data)
            return !(InPortWord(u->bar + UHCI_PORTSC1 + 2*j) & UHCI_PORT_CS);
    return false;
}

void uhci_waitForTransfer(usb_transfer_t* transfer)
{
    uhci_t* u = (uhci_t*)((hc_port_t*)transfer->device->port->data)->hc; // HC
    transfer->actualLength = 0;
    if (transfer->type == USB_INTERRUPT) // polled, not waited for
        return;

    // wait for completion
    QWORD timeoutMs = transfer->timeoutMs ? transfer->timeoutMs : 5000;
    QWORD start = GetTickCount();
    uint32_t loops = 0;
    uhciQH_t* qh = transfer->data;
    element* const tail = transfer->transactions.tail;
    element* shortElem = 0; // IN transaction that ended with a short packet
    element* dlE = transfer->transactions.head;
    while (dlE)
    {
        volatile uhciTD_t* uTD = ((usb_transaction_t*)dlE->data)->data;

        if (!uTD->active)
        {
            // If this TD failed (e.g. STALL or CRC/timeout), UHCI halts the QH
            // and subsequent TDs will never execute: stop waiting immediately!
            if (!isTransactionSuccessful((uhciTD_t*)uTD))
                break;
            if (transfer->type != USB_ISOCHRONOUS && ((usb_transaction_t*)dlE->data)->type == USB_TT_IN &&
                uhci_tdDone((uhciTD_t*)uTD) < uhci_tdRequested((uhciTD_t*)uTD))
            {
                shortElem = dlE;
                if (transfer->type != USB_CONTROL || dlE == tail)
                    break;
                // Skip the other data stages, continue with the status stage
                qh->transfer = (uint32_t)(paging_getPhysAddr(((usb_transaction_t*)tail->data)->data) & 0xFFFFFFF0);
                dlE = tail;
                continue;
            }
            dlE = dlE->next;
            continue;
        }

        if (uhci_unplugged(u, transfer))
            break;
        if (GetTickCount() - start >= timeoutMs || loops >= 2000 + timeoutMs)
        {
            if (timeoutMs >= 1000)
                DebugLog_Write("UHCI", "XFER_TIMEOUT dev=%u ep=%u type=%u", (unsigned)transfer->device->num,
                               (unsigned)transfer->endpoint->address, (unsigned)transfer->type);
            break;
        }
        if (loops++ >= 2000)
            usb_delayMs(1);
        else
            __asm__ volatile("pause");
    }

    // Take the TDs away from the controller. It may use them until the end of the frame.
    bool idle = (qh->transfer & BIT_T) != 0;
    qh->transfer = BIT_T;
    if (!idle)
        usb_delayMs(2);
    usb_unlock(&u->lock);

    // check conditions
    transfer->success = true;
    element* elem;
    for (elem = transfer->transactions.head; elem != 0; elem = elem->next)
    {
        usb_transaction_t* uT = elem->data;
        uhciTD_t* uTD = uT->data;
        if (!isTransactionSuccessful(uTD))
        {
            uhci_showStatusbyteTD(uTD);
            transfer->success = false;
            if (transfer->type == USB_BULK)
                transfer->endpoint->toggle = uTD->dataToggle; // this packet was not transferred
            break;
        }
        if (uT->type != USB_TT_SETUP)
            transfer->actualLength += uhci_tdDone(uTD);
        if (elem == shortElem)
        {
            if (transfer->type == USB_BULK && elem->next)
                transfer->endpoint->toggle = ((uhciTD_t*)((usb_transaction_t*)elem->next->data)->data)->dataToggle;
            else if (transfer->type == USB_CONTROL && elem != tail) // only the status stage is left
                transfer->success = isTransactionSuccessful(((usb_transaction_t*)tail->data)->data);
            break;
        }
    }

    #ifdef _UHCI_DIAGNOSIS_
    Printf("\nQH:%d,QH->tfer:%d,", paging_getPhysAddr(transfer->data), ((uhciQH_t*)transfer->data)->transfer);

    for (elem = transfer->transactions.head; elem != 0; elem = elem->next)
    {
        uhciTD_t* uTD = ((usb_transaction_t*)elem->data)->data;

        if (elem == transfer->transactions.head)
        {
            Printf("\nTD:%d->%d,", paging_getPhysAddr(uTD), uTD->next);
        }
        else
        {
            Printf(" TD:%d->%d,", paging_getPhysAddr(uTD), uTD->next);
        }
    }
    #endif

    if (transfer->success)
    {
        #ifdef _UHCI_DIAGNOSIS_
        Printf("\nTransfer successful.");
        #endif
    }
}

void uhci_destructTransfer(usb_transfer_t* transfer)
{
    if (transfer->type == USB_INTERRUPT && transfer->data)
    {
        // Unlink the QH, wait until the controller has left the current frame, then free it
        uhci_t* u = (uhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
        uhci_intQH_t* iqh = transfer->data;
        uhci_intQH_t* prev = 0;
        uhci_intQH_t* cur;
        usb_lock(&u->intLock);
        for (cur = u->interruptQHHead; cur && cur != iqh; cur = cur->next)
            prev = cur;
        if (cur && prev)
        {
            prev->next = iqh->next;
            prev->qh.next = iqh->qh.next;
        }
        else if (cur)
        {
            u->interruptQHHead = iqh->next;
            uhci_updateFrameList(u);
        }
        usb_unlock(&u->intLock);
        usb_delayMs(2);
        FreeMemory(iqh);
        transfer->data = 0;
    }

    element* elem;
    for (elem = transfer->transactions.head; elem != 0; elem = elem->next)
    {
        uhciTD_t* uTD = ((usb_transaction_t*)elem->data)->data;
        if (!uTD)
            continue;
        if (uTD->virtBuffer)
            FreeMemory(uTD->virtBuffer);
        FreeMemory(uTD);
    }

  #ifdef _UHCI_DIAGNOSIS_
    //waitForKeyStroke();
  #endif
}


/*******************************************************************************************************
*                                                                                                      *
*                                            uhci QH TD functions                                      *
*                                                                                                      *
*******************************************************************************************************/

static uhciTD_t* uhci_allocTD(uintptr_t next, hc_port_t* port, size_t duplicates)
{
    size_t size = (1 + duplicates) * sizeof(uhciTD_t);
    uhciTD_t* td = (uhciTD_t*)AllocateMemory(size); // 16 byte alignment
    MemSet(td, 0, size);

    if (next != BIT_T)
        td->next = (paging_getPhysAddr((void*)next) & 0xFFFFFFF0) | BIT_Vf;
    else
        td->next = BIT_T;

    td->errorCounter       = 3;                // Stop after three errors
    td->lowSpeedDevice     = (port->device->speed==USB_LOWSPEED)?1:0;
    td->active             = 1;                // to be executed
    td->intOnComplete      = 0;                // We want an interrupt after complete transfer

    return td;
}

static void* uhci_allocTDbuffer(uhciTD_t* td, size_t length)
{
    if (length)
    {
        td->virtBuffer = AllocateMemory(length);
        td->buffer = paging_getPhysAddr(td->virtBuffer);
    }
    else
    {
        td->virtBuffer = 0;
        td->buffer = 0;
    }

    return td->virtBuffer;
}


static uhciTD_t* uhci_createTD_SETUP(hc_port_t* port, uintptr_t next, bool toggle, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t i, uint16_t length, uint32_t device, uint8_t endpoint)
{
    uhciTD_t* td = uhci_allocTD(next, port, 0);

    td->PacketID      = UHCI_TD_SETUP;

    td->dataToggle    = toggle; // Should be toggled every list entry

    td->deviceAddress = device;
    td->endpoint      = endpoint;
    td->maxLength     = 8-1;

    usb_request_t* request = uhci_allocTDbuffer(td, sizeof(usb_request_t));
    request->type    = type;
    request->request = req;
    request->valueHi = hiVal;
    request->valueLo = loVal;
    request->index   = i;
    request->length  = length;

    return (td);
}

static uhciTD_t* uhci_createTD_IO(hc_port_t* port, uintptr_t next, uint8_t direction, bool toggle, uint16_t tokenBytes, uint32_t device, uint8_t endpoint, void* buffer, size_t duplicates)
{
    uhciTD_t* td = uhci_allocTD(next, port, duplicates);

    td->PacketID      = direction; // UHCI_TD_IN or UHCI_TD_OUT

    if (tokenBytes)
        td->maxLength = (tokenBytes-1U) & 0x7FFU;
    else
        td->maxLength = 0x7FF;

    td->dataToggle    = toggle; // Should be toggled every list entry

    td->deviceAddress = device;
    td->endpoint      = endpoint;

    if (buffer)
        td->buffer = paging_getPhysAddr(buffer);
    else
        uhci_allocTDbuffer(td, tokenBytes);

    size_t i = 0;
    for(i = 0; i < duplicates; i++)
    {
        MemCpy(td + i + 1, td, sizeof(*td));
    }
    return (td);
}

static void uhci_fillQH(uhci_t* u, uhciQH_t* head, const uhciTD_t* firstTD, bool terminate)
{
    if (terminate)
        head->next = BIT_T;
    else
        head->next = paging_getPhysAddr(u->qhPointerVirt) | BIT_QH;

    if (firstTD == 0)
        head->transfer = BIT_T;
    else
        head->transfer = (paging_getPhysAddr(firstTD) & 0xFFFFFFF0);
}


////////////////////
// analysis tools //
////////////////////

static void uhci_showStatusbyteTD(uhciTD_t* uTD)
{
    if (uTD->bitstuffError)     Printf("\nBitstuff Error ");          // receive data stream contained a sequence of more than 6 ones in a row
    if (uTD->crc_timeoutError)  Printf("\nNo Response from Device "); // no response from the device (CRC or timeout)
    if (uTD->nakReceived)       Printf("\nNAK received ");            // NAK handshake
    if (uTD->babbleDetected)    Printf("\nBabble detected ");         // Babble (fatal error), e.g. more data from the device than MAXP
    if (uTD->dataBufferError)   Printf("\nData Buffer Error ");       // HC cannot keep up with the data  (overrun) or cannot supply data fast enough (underrun)
    if (uTD->stall)             Printf("\tStalled ");                 // can be caused by babble, error counter (0) or STALL from device
    if (uTD->active)            Printf("\tHC still active ");         // 1: HC will execute   0: set by HC after excution (HC will not excute next time)
  #ifdef _UHCI_DIAGNOSIS_
    if (uTD->intOnComplete)     Printf("\ninterrupt on complete ");   // 1: HC issues interrupt on completion of the frame in which the TD is executed
    if (uTD->isochrSelect)      Printf("\nisochronous TD ");          // 1: Isochronous TD
    if (uTD->lowSpeedDevice)    Printf("\nLowspeed Device ");         // 1: LS      0: FS
    if (uTD->shortPacketDetect) Printf("\nShortPacketDetect ");       // 1: enable  0: disable
  #endif
}

static bool isTransactionSuccessful(uhciTD_t* uTD)
{
    // Note: In UHCI, nakReceived (bit 19) is sticky from earlier NAK polls before
    // an interrupt/control TD succeeds and clears active=0 — it is NOT a fatal error!
    return
    (
        // no fatal error
        (uTD->bitstuffError  == 0) && (uTD->crc_timeoutError == 0) &&
        (uTD->babbleDetected == 0) && (uTD->dataBufferError  == 0) && (uTD->stall == 0) &&
        // executed
        (uTD->active == 0)
    );
}

/*
* Copyright (c) 2011-2017 The PrettyOS Project. All rights reserved.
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
