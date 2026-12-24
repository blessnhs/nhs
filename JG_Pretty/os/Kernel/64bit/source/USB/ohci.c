/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss f?r die Verwendung dieses Sourcecodes siehe unten
*/

#include "../PCI.h"
#include "ohci.h"
#include "irq.h"
#include "../DynamicMemory.h"
#include "../utility.h"
#include "../PIT.h"
#include "../DebugLog.h"
/*#include "util/util.h"
#include "timer.h"
#include "kheap.h"
#include "tasking/task.h"
#include "irq.h"
#include "hid/keyboard.h"
*/

static list_t ohci = list_init();


static void ohci_handler(pciDev_t* device);
static void ohci_start(ohci_t* o);
static void ohci_initHC(ohci_t* o);
static void ohci_resetHC(ohci_t* o);
static void ohci_setupHC(ohci_t* o);
static void ohci_portCheck(ohci_t* o);
static void ohci_resetPort(ohci_t* o, uint8_t j);

static void ohci_toggleFrameInterval(ohci_t* o);
static ohciTD_t* ohci_createTD_SETUP(ohci_t* o, ohciED_t* oED, ohciTD_t* oTD, bool toggle, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t i, uint16_t length, void** buffer);
static void      ohci_initTD_IO(ohciTD_t* oTD, uint8_t direction, bool toggle, uint16_t tokenBytes, void* buffer);
static ohciTD_t* ohci_createTD_IO(ohci_t* o, ohciED_t* oED, ohciTD_t* oTD, uint8_t direction, bool toggle, uint16_t tokenBytes, void* buffer);
static void      ohci_initED(hc_port_t* port, ohciED_t* oED, ohciTD_t* head, ohciTD_t* tail, uint32_t device, usb_endpoint_t* endpoint);
static uint8_t   ohci_showStatusbyteTD(ohciTD_t* TD);


void ohci_install(pciDev_t* PCIdev)
{
    static uint8_t numHC = 0;
    element* elem = list_alloc_elem(sizeof(ohci_t), "ohci");
    ohci_t* o = elem->data;
    o->PCIdevice  = PCIdev;
    o->PCIdevice->data = o;
    o->num        = numHC++;
    o->enabledPortFlag = false;
    list_append_elem(&ohci, elem);

    // Get MMIO space
    void* bar = 0;
    uint8_t i;
    for (i = 0; i < 6 && !bar; i++)
    {
        bar = pci_aquireMemoryForMMIO(PCIdev->bar + i);

    }

    if (!bar)
    {
        Printf("\nOHCI: No valid MMIO BAR found!");
        return;
    }
    o->OpRegs = (ohci_OpRegs_t*)bar;

//    task_t* thread = create_cthread((void*)&ohci_start, str);
//    task_passStackParameter(thread, &o, sizeof(o));
//    scheduler_insertTask(thread);

    ohci_start(o);
}

static void ohci_start(ohci_t* o)
{
  #ifdef _OHCI_DIAGNOSIS_
    Printf("\n>>> ohci_start <<<\n");
  #else
    Printf("Initialize OHCI Host Controller:\n");
  #endif

    // prepare PCI command register
    uint16_t pciCommandRegister = pci_configRead(o->PCIdevice, PCI_COMMAND, 2);
    pci_configWrite_word(o->PCIdevice, PCI_COMMAND, pciCommandRegister | PCI_CMD_MMIO | PCI_CMD_BUSMASTER); // resets status register, sets command register

  #ifdef _OHCI_DIAGNOSIS_
    Printf("\nPCI Command Register before: %xh", pciCommandRegister);
    Printf("\nPCI Command Register after:  %xh", pci_configRead(o->PCIdevice, PCI_COMMAND, 2));
  #endif

    if (!o->irqInstalled) // not again when the controller is restarted
    {
        irq_installPCIHandler(o->PCIdevice->irq, ohci_handler, o->PCIdevice);
        o->irqInstalled = true;
    }

    ohci_initHC(o);
    ohci_resetHC(o);
    ohci_setupHC(o);

//    getch();
}

static void ohci_initHC(ohci_t* o)
{
    // Check revision
    // When checking the Revision, the HC Driver must mask the rest of the bits in the HcRevision register
    // as they are used to specify which optional features that are supported by the HC.
    Printf("\nOHCI: Revision %d.%d\n",
        BYTE1(o->OpRegs->HcRevision) >> 4,
        BYTE1(o->OpRegs->HcRevision) & 0xF);

    if (!((BYTE1(o->OpRegs->HcRevision)) == 0x10 || BYTE1(o->OpRegs->HcRevision) == 0x11))
    {
        Printf("Revision not valid!");
    }

    // Take control of host controller (5.1.1.3)
    if (o->OpRegs->HcControl & OHCI_CTRL_IR) // SMM driver is active because the InterruptRouting bit is set
    {
        o->OpRegs->HcCommandStatus |= OHCI_STATUS_OCR; // ownership change request

        // monitor the IR bit to determine when the ownership change has taken effect
        uint16_t i;
        for (i=0; (o->OpRegs->HcControl & OHCI_CTRL_IR) && (i < 500); i++)
        {
            usb_delayMs(1);
        }

        if (i < 500)
        {
          #ifdef _OHCI_DIAGNOSIS_
            // Once the IR bit is cleared, the HC driver may proceed to the setup of the HC.
            Printf("\nOHCI took control from SMM after %u loops.", i);
          #endif
        }
        else
        {
          #ifdef _OHCI_DIAGNOSIS_
            Printf("\nOwnership change request did not work. SMM has still control.");
          #endif

            o->OpRegs->HcControl &= ~OHCI_CTRL_IR; // we try to reset the IR bit
            for (i = 0; (o->OpRegs->HcControl & OHCI_CTRL_IR) && (i < 20); i++)
            {
                usb_delayMs(1);
            }

            if (o->OpRegs->HcControl & OHCI_CTRL_IR) // SMM driver is still active
            {
                Printf("\nOHCI taking control from SMM did not work."); // evil
            }
          #ifdef _OHCI_DIAGNOSIS_
            else
            {
                Printf("\nSuccess in taking control from SMM.");
            }
          #endif
        }
    }
    else // InterruptRouting bit is not set
    {
        if ((o->OpRegs->HcControl & OHCI_CTRL_HCFS) != OHCI_USB_RESET)
        {
            // there is an active BIOS driver, if the InterruptRouting bit is not set
            // and the HostControllerFunctionalState (HCFS) is not USBRESET
          #ifdef _OHCI_DIAGNOSIS_
            Printf("\nThere is an active BIOS OHCI driver");
          #endif

            if ((o->OpRegs->HcControl & OHCI_CTRL_HCFS) != OHCI_USB_OPERATIONAL)
            {
                // If the HostControllerFunctionalState is not USBOPERATIONAL, the OS driver should set the HCFS to USBRESUME
              #ifdef _OHCI_DIAGNOSIS_
                Printf("\nActivate RESUME");
              #endif
                o->OpRegs->HcControl = (o->OpRegs->HcControl & ~OHCI_CTRL_HCFS) | OHCI_USB_RESUME; // set specific HCFS bit for USBRESUME

                // and wait the minimum time specified in the USB Specification for assertion of resume on the USB (20ms in USB 1.1)
                usb_delayMs(30);
            }
        }
        else // HCFS is USBRESET
        {
            // Neither SMM nor BIOS
            usb_delayMs(30);
        }
    }
}

static void ohci_resetHC(ohci_t* o)
{
  #ifdef _OHCI_DIAGNOSIS_
    Printf("\n\n>>> ohci_resetHC <<<\n");
  #endif
    // The HC Driver should now save the contents of the HcFmInterval register ...
    uint32_t saveHcFmInterval = o->OpRegs->HcFmInterval;

    // ... and then issue a software reset
    o->OpRegs->HcCommandStatus = OHCI_STATUS_RESET;

    WaitUsingDirectPIT(20); // about 17 microseconds

    // After the software reset is complete (a maximum of 10 µs), the Host Controller Driver
    // should restore the value of the HcFmInterval register

    o->OpRegs->HcFmInterval = saveHcFmInterval;
    ohci_toggleFrameInterval(o);

    // The HC is now in the USBSUSPEND state; it must not stay in this state more than 2 ms
    // or the USBRESUME state will need to be entered for the minimum time specified
    // in the USB Specification for the assertion of resume on the USB (20ms in USB 1.1).

    if ((o->OpRegs->HcControl & OHCI_CTRL_HCFS) == OHCI_USB_SUSPEND)
    {
        o->OpRegs->HcControl = (o->OpRegs->HcControl & ~OHCI_CTRL_HCFS) | OHCI_USB_RESUME; // set specific HCFS bit for USBRESUME
        usb_delayMs(30);
    }
}

static void ohci_allocSchedule(ohci_t* o)
{
    // Setup of the Host Controller (5.1.1.4)
  #ifdef _OHCI_DIAGNOSIS_
    Printf("\n\n>>> ohci_setupHC <<<\n");
  #endif

    // Initialize the device data HCCA block to match the current device data state;
    // i.e., all virtual queues are run and constructed into physical queues on the HCCA block
    // and other fields initialized accordingly.
    o->hcca = AllocateMemory(/*sizeof(ohci_HCCA_t)*/ 128 * 1024); // HCCA must be minimum 256-byte aligned
    MemSet(o->hcca, 0, /*sizeof(ohci_HCCA_t)*/128 * 1024);

    // Initialize the Operational Registers to match the current device data state;
    // i.e., all virtual queues are run and constructed into physical queues for HcControlHeadED and HcBulkHeadED

    // 5.2.7.2 - Periodic list (interrupt and isochronous)
    const uint32_t maxFrequencyIndex = 6;
    o->interrupt_baseEDs = AllocateMemory((sizeof(ohciED_t) + sizeof(ohciTD_t)) * maxFrequencyIndex);
    MemSet(o->interrupt_baseEDs, 0, (sizeof(ohciED_t) + sizeof(ohciTD_t)) * maxFrequencyIndex);

    uint32_t i = 0;
    for (i = 0; i < maxFrequencyIndex; i++)
    {
        o->interrupt_baseEDs[i].sKip = 1;
        o->interrupt_baseEDs[i].tdQueueHead = o->interrupt_baseEDs[i].tdQueueTail = paging_getPhysAddr(((ohciTD_t*)(o->interrupt_baseEDs + maxFrequencyIndex)) + i);
        list_construct(&o->interruptEDs[i]);
    }

    // Prepare frequencies between 2ms and 32ms
    uint32_t start = 0;
    uint32_t frequencyIndex = maxFrequencyIndex-1;
    uint32_t frequency;
    for (frequency = 32; frequency > 1; frequency /= 2)
    {
    	uint32_t head;
        for (head = 0; head < 32/frequency; head++)
        {
            o->hcca->interrruptTable[start + head*frequency] = paging_getPhysAddr(o->interrupt_baseEDs + frequencyIndex);
            //Printf("\nLink: %u -> %u ms", start + head*frequency, frequency);
        }
        start++;
        frequencyIndex--;
    }

    // Link all together (frequency of 1ms)

    for (i = 0; i < 32; i++)
        if (!o->hcca->interrruptTable[i])
            o->hcca->interrruptTable[i] = paging_getPhysAddr(o->interrupt_baseEDs + 0);
    for (i = 1; i < maxFrequencyIndex; i++)
        o->interrupt_baseEDs[i].nextED = paging_getPhysAddr(o->interrupt_baseEDs + 0);

    // Async list (bulk and control)
    // ED pool: NUM_ED EDs
    o->pooledED = AllocateMemory(sizeof(ohciED_t)*NUM_ED);
    o->pooledTD = AllocateMemory(sizeof(ohciTD_t*)*NUM_ED);
    MemSet(o->pooledED, 0, sizeof(ohciED_t)*NUM_ED);
    for (i=0; i<NUM_ED; i++)
    {
        if ((i == NUM_ED_BULK - 1) || (i == NUM_ED - 1))
        {
            o->pooledED[i].nextED = 0; // no next ED, end of control or bulk list
        }
        else
        {
            o->pooledED[i].nextED = paging_getPhysAddr(&o->pooledED[i+1]);
        }
        o->pooledED[i].sKip = 1;
        o->pooledTD[i] = AllocateMemory(sizeof(ohciTD_t));
        MemSet(o->pooledTD[i], 0, sizeof(ohciTD_t));
        o->pooledTD[i]->nextTD = BIT(0);
        o->pooledED[i].tdQueueHead = o->pooledED[i].tdQueueTail = paging_getPhysAddr(o->pooledTD[i]); // Each ED has to point on a valid TD
    }
}

static void ohci_setupHC(ohci_t* o)
{
    if (!o->hcca) // the lists are kept when the controller is restarted
        ohci_allocSchedule(o);

    o->OpRegs->HcControlHeadED = paging_getPhysAddr(&o->pooledED[NUM_ED_CONTROL]);
    o->OpRegs->HcBulkHeadED    = paging_getPhysAddr(&o->pooledED[NUM_ED_BULK]);
    o->OpRegs->HcControlCurrentED = 0; // 0 = start at the head
    o->OpRegs->HcBulkCurrentED    = 0;

    // Set the HcHCCA to the physical address of the HCCA block
    o->OpRegs->HcHCCA = paging_getPhysAddr(o->hcca);

  #ifdef _OHCI_DIAGNOSIS_
    Printf("\nHCCA (phys. address): %X", o->OpRegs->HcHCCA);
  #endif

    // Set HcInterruptEnable to have all interrupt enabled except Start-of-Frame detect
    o->OpRegs->HcInterruptDisable = OHCI_INT_SF   | // start of frame
                                    OHCI_INT_MIE;   // deactivates interrupts
    o->OpRegs->HcInterruptStatus  = ~0U;
    o->OpRegs->HcInterruptEnable  = OHCI_INT_SO   | // scheduling overrun
                                    OHCI_INT_WDH  | // write back done head
                                    OHCI_INT_RD   | // resume detected
                                    OHCI_INT_UE   | // unrecoverable error
                                    OHCI_INT_FNO  | // frame number overflow
                                    OHCI_INT_RHSC | // root hub status change
                                    OHCI_INT_OC   | // ownership change
                                    OHCI_INT_MIE;   // activates interrupts

    o->OpRegs->HcControl |= (OHCI_CTRL_CLE | OHCI_CTRL_PLE | /*OHCI_CTRL_IE |*/ OHCI_CTRL_BLE);  // Set HcControl to have "all queues on" (5.1.1.4)

    o->OpRegs->HcControl |= OHCI_CTRL_RWE; // activate RemoteWakeup

    // Set HcPeriodicStart to a value that is 90% of the value in FrameInterval field of the HcFmInterval register
    // When HcFmRemaining reaches this value, periodic lists gets priority over control/bulk processing
    o->OpRegs->HcPeriodicStart = (o->OpRegs->HcFmInterval & 0x3FFF) * 90/100;

    // The HCD then begins to send SOF tokens on the USB by writing to the HcControl register with
    // the HostControllerFunctionalState set to USBOPERATIONAL and the appropriate enable bits set.
    // The Host Controller begins sending SOF tokens within one ms
    // (if the HCD needs to know when the SOFs it may unmask the StartOfFrame interrupt).
    Printf("\nHC will be set to USB Operational.\n");
    o->OpRegs->HcControl = (o->OpRegs->HcControl & ~OHCI_CTRL_HCFS) | OHCI_USB_OPERATIONAL; // set HCFS bits

    // duration HCD has to wait before accessing a powered-on port of the Root Hub.
    // It is implementation-specific. Duration is calculated as POTPGT * 2 ms.
    uint16_t powerWait = max(20, 2 * BYTE4(o->OpRegs->HcRhDescriptorA));

    // Configure ports
    o->OpRegs->HcRhDescriptorA = (o->OpRegs->HcRhDescriptorA & ~(OHCI_RHA_DT | OHCI_RHA_NDP)) | OHCI_RHA_NPS; // No power switching
    o->OpRegs->HcRhDescriptorB = 0; // DR: devices removable; PPCM: PortPowerControlMask is set to global power switching mode

    o->OpRegs->HcRhStatus = OHCI_RHS_LPSC;           // SetGlobalPower: turn on power to all ports
    usb_delayMs(powerWait);

    uint8_t rootPortCount = min(OHCIPORTMAX, BYTE1(o->OpRegs->HcRhDescriptorA)); // NumberDownstreamPorts
    Printf("\nFound %d Rootports. Power wait: %d ms\n", rootPortCount, powerWait);

    if (!o->hc.rootPortCount)
        hc_constructRootPorts(&o->hc, rootPortCount, &USB_OHCI);
    o->enabledPortFlag = true;
    ohci_portCheck(o);
}


/*******************************************************************************************************
*                                                                                                      *
*                                              PORTS                                                   *
*                                                                                                      *
*******************************************************************************************************/

static void ohci_attachSequence(ohci_t* o, uint8_t j)
{
    usb_delayMs(100); // Wait 100ms until power is stable (USB 2.0, 9.1.2)
    if (!(o->OpRegs->HcRhPortStatus[j] & OHCI_PORT_CCS))
        return;

    ohci_resetPort(o, j);   // Reset on attached

    uint32_t val = o->OpRegs->HcRhPortStatus[j];
    if (val & OHCI_PORT_PES)
    {
        Printf(" enabled  ");

        if ((val & OHCI_PORT_PPS) && (val & OHCI_PORT_CCS)) // powered, device attached
        {
            hc_setupUSBDevice(&o->hc, j, (val & OHCI_PORT_LSDA)?USB_LOWSPEED:USB_FULLSPEED);

            // Enumeration failed: clean up, ohci_portCheck() tries again
            usb_device_t* device = o->hc.ports.data[j]->device;
            if (!device || !device->ready)
                hc_detachHubChildDevice(&o->hc, j);
        }
    }
    else
    {
        Printf(" disabled ");
    }

    if (val & OHCI_PORT_POCI)
    {
        Printf(" overcurrent ");
    }
}

// Runs in task context only (start-up and ohci_pollDisk)
static void ohci_portCheck(ohci_t* o)
{
    uint8_t j;
    for (j = 0; j < o->hc.rootPortCount; j++)
    {
        hc_port_t* port = o->hc.ports.data[j];
        uint32_t val = o->OpRegs->HcRhPortStatus[j];
        uint32_t changes = val & (OHCI_PORT_CSC | OHCI_PORT_PESC | OHCI_PORT_PSSC | OHCI_PORT_OCIC | OHCI_PORT_PRSC);

        if (changes)
            o->OpRegs->HcRhPortStatus[j] = changes; // acknowledge
        if (val & OHCI_PORT_CSC)
            port->probeAttempts = 0;

        // A quick replug shows "connected" again, but the old device is gone all the same.
        if (port->device && ((val & OHCI_PORT_CSC) || !(val & OHCI_PORT_CCS)))
        {
            Printf("\nOHCI port[%d]: device removed.", j + 1);
            hc_detachHubChildDevice(&o->hc, j);
        }

        if ((val & OHCI_PORT_CCS) && !port->connected && port->probeAttempts < 3)
        {
            Printf("\nOHCI port[%d]: %s", j + 1, (val & OHCI_PORT_LSDA) ? "LowSpeed" : "FullSpeed");
            port->probeAttempts++;
            ohci_attachSequence(o, j);
        }
    }
}

static void ohci_resetPort(ohci_t* o, uint8_t j)
{
    // The controller ends each reset after 10 ms, a root port needs 50 ms in total
    uint8_t n, ms;
    for (n = 0; n < 5; n++)
    {
        o->OpRegs->HcRhPortStatus[j] = OHCI_PORT_PRS; // reset
        for (ms = 0; ms < 30 && (o->OpRegs->HcRhPortStatus[j] & OHCI_PORT_PRS); ms++)
            usb_delayMs(1);
        o->OpRegs->HcRhPortStatus[j] = OHCI_PORT_PRSC;
        if (!(o->OpRegs->HcRhPortStatus[j] & OHCI_PORT_CCS))
            return;
    }

    o->OpRegs->HcRhPortStatus[j] = OHCI_PORT_PES; // enable

    usb_delayMs(10); // reset recovery
}


/*******************************************************************************************************
*                                                                                                      *
*                                              ohci handler                                            *
*                                                                                                      *
*******************************************************************************************************/

void ohci_handler(pciDev_t* device)
{
    // Check if an OHCI controller issued this interrupt
    ohci_t* o = device->data;
    bool found = false;
    element* el;

    for (el = ohci.head; el != 0; el = el->next)
    {
        if (el->data == o)
        {
            found = true;
            break;
        }
    }

    if (!found || o == 0)
    {
      #ifdef _OHCI_DIAGNOSIS_
        Printf("Interrupt did not came from OHCI device!\n");
      #endif
        return;
    }

    uint32_t val = o->OpRegs->HcInterruptStatus;

    if (val==0)
    {
      #ifdef _OHCI_DIAGNOSIS_
        Printf("Interrupt came from another OHCI device!\n");
      #endif
        return;
    }

    // Enumeration and teardown sleep and take locks, ohci_pollDisk() does that work.
    if (val & OHCI_INT_RHSC) // root hub status change, enabled again by ohci_pollDisk()
        o->OpRegs->HcInterruptDisable = OHCI_INT_RHSC;

    if (val & OHCI_INT_UE) // unrecoverable error
    {
        o->OpRegs->HcInterruptDisable = OHCI_INT_UE;
        o->restartPending = true;
    }

    o->OpRegs->HcInterruptStatus = val; // reset interrupts
}


/*******************************************************************************************************
*                                                                                                      *
*                                            Transactions                                              *
*                                                                                                      *
*******************************************************************************************************/

typedef struct
{
    ohciTD_t* TD;
    ohciTD_t* TD_copy;
    void*     TDBuffer;
    void*     inBuffer;
    size_t    inLength;
    uint32_t  length;   // requested bytes, both directions
} ohci_transaction_t;


void ohci_setupTransfer(usb_transfer_t* transfer)
{
    ohci_t* o = (ohci_t*)((hc_port_t*)transfer->device->port->data)->hc;

    if (transfer->type == USB_BULK || transfer->type == USB_CONTROL)
    {
        // Reserve an endpoint descriptor until ohci_destructTransfer()
        uint16_t first = (transfer->type == USB_CONTROL) ? NUM_ED_CONTROL : NUM_ED_BULK;
        uint16_t last  = (transfer->type == USB_CONTROL) ? NUM_ED_BULK : NUM_ED;
        uint16_t indexED = first;
        uint32_t waited = 0;
        while (__atomic_exchange_n(&o->edBusy[indexED], 1, __ATOMIC_ACQUIRE))
        {
            if (++indexED < last)
                continue;
            indexED = first;
            if (waited++ > 10000) // its owner was killed
                break;
            usb_delayMs(1);
        }
        transfer->data = (void*)(size_t)indexED;
    }
    else if (transfer->type == USB_INTERRUPT)
    {
        ohciED_t* ed = transfer->data = AllocateMemory(sizeof(ohciED_t));
        MemSet(ed, 0, sizeof(ohciED_t));
    }

}

void ohci_setupTransaction(usb_transfer_t* transfer, usb_transaction_t* uTransaction, bool toggle, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t index, uint16_t length)
{
    ohci_transaction_t* oTransaction = uTransaction->data = AllocateMemory(sizeof(ohci_transaction_t));
    oTransaction->inBuffer = 0;
    oTransaction->inLength = 0;
    oTransaction->length = sizeof(usb_request_t);

    ohci_t* o = (ohci_t*)((hc_port_t*)transfer->device->port->data)->hc;

    size_t indexED = (size_t)transfer->data;
    oTransaction->TD = o->pooledTD[indexED];
    oTransaction->TD_copy = 0;
    o->pooledTD[indexED] = ohci_createTD_SETUP(o, o->pooledED + indexED, oTransaction->TD, toggle, type, req, hiVal, loVal, index, length, &oTransaction->TDBuffer);

  #ifdef _OHCI_DIAGNOSIS_
    usb_request_t* request = (usb_request_t*)oTransaction->TDBuffer;
    Printf("\ntype: %u req: %u valHi: %u valLo: %u i: %u len: %u", request->type, request->request, request->valueHi, request->valueLo, request->index, request->length);
  #endif
}

void ohci_inTransaction(usb_transfer_t* transfer, usb_transaction_t* uTransaction, bool toggle, void* buffer, size_t length)
{
    ohci_t* o = (ohci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    ohci_transaction_t* oTransaction = uTransaction->data = AllocateMemory(sizeof(ohci_transaction_t));
    oTransaction->inBuffer = buffer;
    oTransaction->inLength = length;
    oTransaction->length = length;
    oTransaction->TDBuffer = length ? AllocateMemory(length) : 0;

    if (transfer->type == USB_BULK || transfer->type == USB_CONTROL)
    {
        size_t indexED = (size_t)transfer->data;
        oTransaction->TD = o->pooledTD[indexED];
        oTransaction->TD_copy = 0;
        o->pooledTD[indexED] = ohci_createTD_IO(o, o->pooledED + indexED, oTransaction->TD, OHCI_TD_IN, toggle, length, oTransaction->TDBuffer);
    }
    else if (transfer->type == USB_INTERRUPT)
    {
        oTransaction->TD_copy = AllocateMemory(2 * sizeof(ohciTD_t));                  // Allocate TD for usage and dummy TD to be copied into TD_copy
        oTransaction->TD      = AllocateMemory(2 * sizeof(ohciTD_t));
        ohci_initTD_IO(oTransaction->TD_copy, OHCI_TD_IN, toggle, length, oTransaction->TDBuffer);
        oTransaction->TD_copy->nextTD = paging_getPhysAddr(oTransaction->TD + 1);
        (oTransaction->TD_copy + 1)->nextTD = BIT(0);
    }
}

void ohci_outTransaction(usb_transfer_t* transfer, usb_transaction_t* uTransaction, bool toggle, const void* buffer, size_t length)
{
    ohci_t* o = (ohci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    ohci_transaction_t* oTransaction = uTransaction->data = AllocateMemory(sizeof(ohci_transaction_t));
    oTransaction->inBuffer = 0;
    oTransaction->inLength = 0;
    oTransaction->length = length;
    oTransaction->TDBuffer = length ? AllocateMemory(length) : 0;

    if (transfer->type == USB_BULK || transfer->type == USB_CONTROL)
    {
        size_t indexED = (size_t)transfer->data;
        oTransaction->TD = o->pooledTD[indexED];
        oTransaction->TD_copy = 0;
        o->pooledTD[indexED] = ohci_createTD_IO(o, o->pooledED + indexED, oTransaction->TD, OHCI_TD_OUT, toggle, length, oTransaction->TDBuffer);
    }
    else if (transfer->type == USB_INTERRUPT)
    {
        oTransaction->TD_copy = AllocateMemory(2 * sizeof(ohciTD_t));                  // Allocate TD for usage and dummy TD to be copied into TD
        oTransaction->TD      = AllocateMemory(2 * sizeof(ohciTD_t)); // Allocate TD for usage and dummy TD to be accessed by the OHCI
        ohci_initTD_IO(oTransaction->TD_copy, OHCI_TD_OUT, toggle, length, oTransaction->TDBuffer);
        oTransaction->TD_copy->nextTD = paging_getPhysAddr(oTransaction->TD + 1);
        (oTransaction->TD_copy + 1)->nextTD = BIT(0);
    }

    if (buffer != 0 && length != 0)
    {
        MemCpy(oTransaction->TDBuffer, buffer, length);
    }
}

static size_t ohci_frequencyIndex(usb_transfer_t* transfer)
{
    // Calculate frequency index with bsr intrinsic (undefined for 0)
    uint32_t frequency = transfer->frequency ? transfer->frequency : 1;
    uint8_t power = bsr(frequency);
    if (BIT(power) != frequency)
        power++;
    return min(5, power);
}

// Bytes moved by a retired TD. CurrentBufferPointer is 0 when all of them were.
static uint32_t ohci_bytesDone(ohci_transaction_t* oT)
{
    if (oT->length == 0 || oT->TD->curBuffPtr == 0)
        return oT->length;
    uint32_t done = oT->TD->curBuffPtr - (uint32_t)paging_getPhysAddr(oT->TDBuffer);
    return min(done, oT->length);
}

void ohci_scheduleTransfer(usb_transfer_t* transfer)
{

    ohci_t* o = (ohci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    ohci_transaction_t* firstTransaction = ((usb_transaction_t*)transfer->transactions.head->data)->data;

  #ifdef _OHCI_DIAGNOSIS_
    Printf("\nohci_createED: devNum = %u endp = %u packetsize = %u", transfer->device->num, transfer->endpoint, transfer->packetSize);
  #endif

    if (transfer->type == USB_CONTROL || transfer->type == USB_BULK)
    {
        size_t indexED = (size_t)transfer->data;
        ohciED_t* ed = o->pooledED + indexED;

        // Stop the queue at a short IN packet (DATAUNDERRUN). Otherwise the controller
        // would ask for data that belongs to the next transfer.
        element* elem;
        for (elem = transfer->transactions.head; elem != transfer->transactions.tail; elem = elem->next)
            if (((usb_transaction_t*)elem->data)->type == USB_TT_IN)
                ((ohci_transaction_t*)((usb_transaction_t*)elem->data)->data)->TD->bufRounding = 0;

        ohci_initED(transfer->device->port->data, ed, firstTransaction->TD, o->pooledTD[indexED], transfer->device->num, transfer->endpoint);

      #ifdef _OHCI_DIAGNOSIS_
        Printf("\nHcControlCurrentED: %X", o->OpRegs->HcControlCurrentED);
        Printf(" ED->skip = %u ED->Halted = %u", ed->sKip, ed->tdQueueHead & BIT(0));
        Printf("\nHeadP = %X TailP = %X", ed->tdQueueHead, ed->tdQueueTail);
        Printf("\nHcCommandStatus: %X", o->OpRegs->HcCommandStatus);
      #endif

        transfer->success = true;

        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        o->OpRegs->HcCommandStatus = (transfer->type == USB_CONTROL) ? OHCI_STATUS_CLF : OHCI_STATUS_BLF; // list filled
    }
    else if (transfer->type == USB_INTERRUPT)
    {
        ohciED_t* ed = transfer->data;
        MemCpy(firstTransaction->TD, firstTransaction->TD_copy, sizeof(ohciTD_t) * 2);
        ohci_initED(transfer->device->port->data, ed, firstTransaction->TD, firstTransaction->TD + 1, transfer->device->num, transfer->endpoint);
        size_t index = ohci_frequencyIndex(transfer);

        // Insert new ED at beginning
        usb_lock(&o->lock);
        ed->nextED = o->interrupt_baseEDs[index].nextED;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        o->interrupt_baseEDs[index].nextED = paging_getPhysAddr(ed);
        list_insert(&o->interruptEDs[index], o->interruptEDs[index].head, ed);
        usb_unlock(&o->lock);
    }

  #ifdef _OHCI_DIAGNOSIS_
    Printf("\nNumber of TD elements: %u", list_getCount(&transfer->transactions));
  #endif
}

bool ohci_pollTransfer(usb_transfer_t* transfer)
{
    if (!transfer || transfer->type != USB_INTERRUPT || !transfer->data || !transfer->transactions.head)
        return false;

    // check completion: the TD is retired and the controller has updated the ED as well
    ohciED_t* ed = transfer->data;
    ohci_transaction_t* firstTransaction = ((usb_transaction_t*)transfer->transactions.head->data)->data;
    if (firstTransaction->TD->cond >= 14) // not accessed
        return false;
    uint32_t head = ed->tdQueueHead;
    if (!(head & BIT(0)) && (head & ~0xFU) != ed->tdQueueTail)
        return false;

    transfer->success = (firstTransaction->TD->cond == 0);
    if (transfer->success && firstTransaction->inBuffer != 0)
    {
        MemCpy(firstTransaction->inBuffer, firstTransaction->TDBuffer, ohci_bytesDone(firstTransaction));

        // The next report comes with the other data toggle
        firstTransaction->TD_copy->toggle = !firstTransaction->TD_copy->toggle;
    }

    // Schedule it again
    MemCpy(firstTransaction->TD, firstTransaction->TD_copy, sizeof(ohciTD_t) * 2);
    ohci_initED(transfer->device->port->data, ed, firstTransaction->TD, firstTransaction->TD + 1, transfer->device->num, transfer->endpoint);

    return transfer->success;
}

// Device is gone, or the root port it is plugged into lost its connection
static bool ohci_unplugged(ohci_t* o, usb_transfer_t* transfer)
{
    if (transfer->device->gone)
        return true;
    uint8_t j;
    for (j = 0; j < o->hc.rootPortCount; j++)
        if (o->hc.ports.data[j] == transfer->device->port->data)
            return !(o->OpRegs->HcRhPortStatus[j] & OHCI_PORT_CCS);
    return false;
}

void ohci_waitForTransfer(usb_transfer_t* transfer)
{
    ohci_t* o = (ohci_t*)((hc_port_t*)transfer->device->port->data)->hc;

    // A transfer is completed when the Host Controller successfully transfers, to or from an endpoint, the byte pointed to by BufferEnd.
    // Upon successful completion, the Host Controller sets CurrentBufferPointer to zero, sets ConditionCode to NOERROR,
    // and retires the General TD to the Done Queue.

    transfer->actualLength = 0;
    if (transfer->type != USB_CONTROL && transfer->type != USB_BULK)
    {
        transfer->success = false; // isochronous transfers are not implemented for OHCI
        return;
    }

    ohciED_t* ed = o->pooledED + (size_t)transfer->data;
    element* const tail = transfer->transactions.tail;
    element* shortElem = 0; // IN transaction that ended with a short packet

    // wait for completion
    QWORD timeoutMs = transfer->timeoutMs ? transfer->timeoutMs : 5000;
    QWORD start = GetTickCount();
    uint32_t loops = 0;
    element* dlE = transfer->transactions.head;
    while (dlE)
    {
        ohci_transaction_t* oT = ((usb_transaction_t*)dlE->data)->data;
        uint8_t cond = oT->TD->cond;

        if (cond == 0)
        {
            dlE = dlE->next;
            continue;
        }
        if (cond == OHCI_CC_DATAUNDERRUN && ((usb_transaction_t*)dlE->data)->type == USB_TT_IN)
        {
            if (ed->tdQueueHead & BIT(0)) // queue is halted now
            {
                shortElem = dlE;
                if (transfer->type != USB_CONTROL || dlE == tail)
                    break;
                // Skip the other data stages, continue with the status stage
                ohci_transaction_t* status = ((usb_transaction_t*)tail->data)->data;
                ed->tdQueueHead = paging_getPhysAddr(status->TD);
                o->OpRegs->HcCommandStatus = OHCI_STATUS_CLF;
                dlE = tail;
                continue;
            }
        }
        else if (cond < 14) // error, the queue is halted. 14 and 15 mean: not accessed
            break;

        if (ohci_unplugged(o, transfer))
            break;
        if (GetTickCount() - start >= timeoutMs || loops >= 2000 + timeoutMs)
        {
            if (timeoutMs >= 1000)
                DebugLog_Write("OHCI", "XFER_TIMEOUT dev=%u ep=%u type=%u", (unsigned)transfer->device->num,
                               (unsigned)transfer->endpoint->address, (unsigned)transfer->type);
            break;
        }
        if (loops++ >= 2000)
            usb_delayMs(1);
        else
            __asm__ volatile("pause");
    }

    // Take the queue away from the controller. It may use it until the end of the frame.
    ed->sKip = 1;
    if (!(ed->tdQueueHead & BIT(0)) && (ed->tdQueueHead & ~0xFU) != ed->tdQueueTail)
        usb_delayMs(2);
    ed->tdQueueHead = ed->tdQueueTail = paging_getPhysAddr(o->pooledTD[(size_t)transfer->data]);

    // check conditions and hand out the data
    transfer->success = true;
    element* elem;
    for (elem = transfer->transactions.head; elem; elem = elem->next)
    {
        usb_transaction_t* uT = elem->data;
        ohci_transaction_t* transaction = uT->data;
        uint8_t cond = transaction->TD->cond;

        if (cond != 0 && elem != shortElem)
        {
            ohci_showStatusbyteTD(transaction->TD);
            transfer->success = false;
            if (transfer->type == USB_BULK)
                transfer->endpoint->toggle = transaction->TD->toggle; // this packet was not transferred
            break;
        }

        uint32_t done = ohci_bytesDone(transaction);
        if (uT->type != USB_TT_SETUP)
            transfer->actualLength += done;
        if (transaction->inBuffer != 0 && done != 0)
            MemCpy(transaction->inBuffer, transaction->TDBuffer, done);

        if (elem == shortElem)
        {
            if (transfer->type == USB_BULK)
            {
                if (elem->next)
                    transfer->endpoint->toggle =
                        ((ohci_transaction_t*)((usb_transaction_t*)elem->next->data)->data)->TD->toggle;
                break;
            }
            // control: only the status stage is left
            if (elem != tail)
            {
                transaction = ((usb_transaction_t*)tail->data)->data;
                transfer->success = (transaction->TD->cond == 0);
            }
            break;
        }
    }
}

void ohci_destructTransfer(usb_transfer_t* transfer)
{
    ohci_t* o = (ohci_t*)((hc_port_t*)transfer->device->port->data)->hc;

    if (transfer->type == USB_INTERRUPT)
    {
        size_t index = ohci_frequencyIndex(transfer);
        // Take ED out
        usb_lock(&o->lock);
        element* elem = list_find(&o->interruptEDs[index], transfer->data);
        if (elem)
        {
            ((ohciED_t*)elem->data)->sKip = 1;
            if (elem->prev)
                ((ohciED_t*)elem->prev->data)->nextED = ((ohciED_t*)elem->data)->nextED;
            else
                o->interrupt_baseEDs[index].nextED = ((ohciED_t*)elem->data)->nextED;
            list_delete(&o->interruptEDs[index], elem);
        }
        usb_unlock(&o->lock);
        usb_delayMs(2); // the controller may still work on the ED in the current frame
    }

    element* elem;
    for (elem = transfer->transactions.head; elem != 0; elem = elem->next)
    {
        ohci_transaction_t* transaction = ((usb_transaction_t*)elem->data)->data;
        if (!transaction)
            continue;
        FreeMemory(transaction->TD);
        if (transaction->TD_copy)
            FreeMemory(transaction->TD_copy);
        if (transaction->TDBuffer)
            FreeMemory(transaction->TDBuffer);
        FreeMemory(transaction);
    }
    if (transfer->type == USB_INTERRUPT)
        FreeMemory(transfer->data);
    else if (transfer->type == USB_BULK || transfer->type == USB_CONTROL)
        __atomic_store_n(&o->edBusy[(size_t)transfer->data], 0, __ATOMIC_RELEASE);
}


/*******************************************************************************************************
*                                                                                                      *
*                                            ohci ED TD functions                                      *
*                                                                                                      *
*******************************************************************************************************/

static ohciTD_t* ohci_appendTDtoED(ohci_t* o, ohciED_t* oED, ohciTD_t* oTD_at)
{
    // Create next TD (see 5.2.8.2)
    ohciTD_t* next = AllocateMemory(sizeof(ohciTD_t));
    MemSet(next, 0, sizeof(ohciTD_t));
    next->nextTD = BIT(0);

    if(oTD_at)
        oTD_at->nextTD = paging_getPhysAddr(next);

    return next;
}

static ohciTD_t* ohci_createTD_SETUP(ohci_t* o, ohciED_t* oED, ohciTD_t* oTD, bool toggle, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t i, uint16_t length, void** buffer)
{
    ohciTD_t* next = ohci_appendTDtoED(o, oED, oTD);

  #ifdef _OHCI_DIAGNOSIS_
    Printf("\nohci_createTD_SETUP: toggle: %u", oTD->toggle);
  #endif

    oTD->direction    = OHCI_TD_SETUP;
    oTD->toggle       = toggle;
    oTD->toggleFromTD = 1;
    oTD->cond         = OHCI_TD_NOCC; // to be executed
    oTD->delayInt     = OHCI_TD_NOINT;
    oTD->errCnt       = 0;
    oTD->bufRounding  = 1;

    usb_request_t* request = *buffer = AllocateMemory(sizeof(usb_request_t));
    request->type     = type;
    request->request  = req;
    request->valueHi  = hiVal;
    request->valueLo  = loVal;
    request->index    = i;
    request->length   = length;

    oTD->curBuffPtr   = paging_getPhysAddr(request);
    oTD->buffEnd      = oTD->curBuffPtr + sizeof(usb_request_t) - 1; // physical address of the last byte in the buffer

    oED->tdQueueTail = paging_getPhysAddr(oTD);

    return next;
}

static void ohci_initTD_IO(ohciTD_t* oTD, uint8_t direction, bool toggle, uint16_t tokenBytes, void* buffer)
{
    oTD->direction = direction;
    oTD->toggle = toggle;
    oTD->toggleFromTD = 1;
    oTD->cond = OHCI_TD_NOCC; // to be executed
    oTD->delayInt = OHCI_TD_NOINT;
    oTD->errCnt = 0;
    oTD->bufRounding = 1;

    // A zero length packet is described by CurrentBufferPointer = 0
    oTD->curBuffPtr = tokenBytes ? paging_getPhysAddr(buffer) : 0;
    oTD->buffEnd    = tokenBytes ? oTD->curBuffPtr + tokenBytes - 1 : 0; // physical address of the last byte in the buffer
}

static ohciTD_t* ohci_createTD_IO(ohci_t* o, ohciED_t* oED, ohciTD_t* oTD, uint8_t direction, bool toggle, uint16_t tokenBytes, void* buffer)
{
    ohciTD_t* next = ohci_appendTDtoED(o, oED, oTD);
    if (!oTD)
        oTD = next;

  #ifdef _OHCI_DIAGNOSIS_
    Printf("\nohci_createTD_IO: toggle: %u", oTD->toggle);
  #endif

    ohci_initTD_IO(oTD, direction, toggle, tokenBytes, buffer);

    oED->tdQueueTail = paging_getPhysAddr(oTD);

    return next;
}

static void ohci_initED(hc_port_t* port, ohciED_t* oED, ohciTD_t* head, ohciTD_t* tail, uint32_t device, usb_endpoint_t* endpoint)
{

    oED->endpNum = endpoint->address;

  #ifdef _OHCI_DIAGNOSIS_
    Printf("\nendpoint: %u", oED->endpNum);
  #endif

    oED->devAddr = device;

  #ifdef _OHCI_DIAGNOSIS_
    Printf("  device: %u", oED->devAddr);
  #endif

    oED->mps     = endpoint->mps;
    oED->dir     = OHCI_ED_TD ;     // 00b Get direction From TD
    oED->speed   = (port->device->speed==USB_LOWSPEED)?1:0;  // speed of the endpoint: full-speed (0), low-speed (1)
    oED->format  = 0;               // format of the TDs: Control, Bulk, or Interrupt Endpoint (0); Isochronous Endpoint (1)

    oED->tdQueueHead = paging_getPhysAddr(head); // head TD in queue
    oED->tdQueueTail = paging_getPhysAddr(tail); // tail TD in queue
  #ifdef _OHCI_DIAGNOSIS_
    //Printf("\nohci_createED: %X tdQueueHead = %X tdQueueTail = %X", paging_getPhysAddr(oED), ed->tdQueueHead, oED->tdQueueTail); // Tail is read-only
  #endif

    oED->sKip = 0;  // 1: HC continues on to next ED w/o attempting access to the TD queue or issuing any USB token for the endpoint
}


////////////////////
// analysis tools //
////////////////////

static uint8_t ohci_showStatusbyteTD(ohciTD_t* TD)
{
    static const char* texts[] =
    {
        0, // "Successful Completion."
        "Last data packet from EP contained a CRC error.",
        "Last data packet from EP contained a bit stuffing violation.",
        "Toggle PID from EP did not match the expected value.",
        "TD was moved to the Done Queue because the EP returned a STALL PID.",
        "Device: no response to token (IN) or no handshake (OUT)",
        "Check bits on PID from EP failed on data PID (IN) or handshake (OUT).",
        "Receive PID was not valid when encountered or PID value is not defined.",
        "DATAOVERRUN: Too many data returned by the EP.",
        "DATAUNDERRUN: EP returned less than MPS.",
        0,
        0,
        "BUFFEROVERRUN",
        "BUFFERUNDERRUN",
        0, // "Not accessed."
        0  // "Not accessed."
    };
    if (TD->cond < 16 && texts[TD->cond])
        Printf("\nOHCI: %s", texts[TD->cond]);
    return TD->cond;
}


static void ohci_toggleFrameInterval(ohci_t* o)
{
    o->OpRegs->HcFmInterval ^= BIT(31); // toggle FRT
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

void ohci_pollDisk(port_t* dev)
{
    if (!dev || !dev->data) return;
    ohci_t* o = (ohci_t*)((hc_port_t*)dev->data)->hc;
    if (!o || !o->OpRegs || !o->enabledPortFlag) return;
    if (dev->data != hc_getPort(&o->hc, 0)) return; // once per controller and cycle

    if (o->restartPending)
    {
        o->restartPending = false;
        DebugLog_Write("OHCI", "UNRECOVERABLE_ERROR restarts=%u", (unsigned)o->restarts);
        uint8_t j;
        for (j = 0; j < o->hc.rootPortCount; j++)
            if (o->hc.ports.data[j]->device)
                hc_detachHubChildDevice(&o->hc, j);
        if (o->restarts >= 3)
        {
            o->enabledPortFlag = false; // broken hardware, do not loop forever
            return;
        }
        o->restarts++;
        ohci_start(o);
        return;
    }

    ohci_portCheck(o);
    o->OpRegs->HcInterruptStatus = OHCI_INT_RHSC;
    o->OpRegs->HcInterruptEnable = OHCI_INT_RHSC;
}
