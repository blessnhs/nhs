/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss f?r die Verwendung dieses Sourcecodes siehe unten
*/

#include "ehciQHqTD.h"
#include "ehci.h"
#include "usb_hc.h"
#include "../utility.h"
#include "../DynamicMemory.h"
#include "../DebugLog.h"
/////////////////////
// Queue Head (QH) //
/////////////////////

void ehci_createQH(ehci_qhd_t* head, uint32_t horizPtr, ehci_qtd_t* firstQTD, uint8_t H, uint32_t device, uint8_t endpoint, uint32_t packetSize, uint8_t s_mask)
{
    MemSet(head, 0, sizeof(ehci_qhd_t));
                                                  // bit 31:5 Horizontal Link Pointer, bit 4:3 reserved,
    head->horizontalPointer     = horizPtr | 0x2; // bit 2:1  type:  00b iTD,   01b QH,   10b siTD,   11b FSTN
                                                  // bit 0    T-Bit: is set to zero
    head->deviceAddress         = device;         // The device address
    head->inactive              = 0;
    head->endpoint              = endpoint;       // endpoint 0 contains Device infos such as name
    head->endpointSpeed         = 2;              // 00b = full speed; 01b = low speed; 10b = high speed
    head->dataToggleControl     = 1;              // get the Data Toggle bit out of the included qTD
    head->H                     = H;              // mark a queue head as being the head of the reclaim list
    head->maxPacketLength       = packetSize;     // 64 byte for a control transfer to a high speed device
    head->controlEndpointFlag   = 0;              // only used if endpoint is a control endpoint and not high speed
    head->nakCountReload        = 0;              // this value is used by EHCI to reload the Nak Counter field. 0=ignores NAK counter.
    head->interruptScheduleMask = s_mask;         // 0 for async schedule, non-zero for periodic schedule
    head->splitCompletionMask   = 0;              // unused if not low/full speed && periodic schedule
    head->hubAddr               = 0;              // unused if high speed (Split transfer)
    head->portNumber            = 0;              // unused if high speed (Split transfer)
    head->mult                  = 1;              // 1-3 transaction per micro-frame, 0 means undefined results
    if (firstQTD == 0)
        head->qtd.next = 0x1;
    else
        head->qtd.next = paging_getPhysAddr(firstQTD);
}

/////////////////////////////////////////////
// Queue Element Transfer Descriptor (qTD) //
/////////////////////////////////////////////

static ehci_qtd_t* allocQTD(uintptr_t next)
{
    ehci_qtd_t* td = (ehci_qtd_t*)AllocateMemory(sizeof(ehci_qtd_t)); // can be 32 byte alignment
    MemSet(td, 0, sizeof(ehci_qtd_t));

    if (next != 0x1)
        td->next = paging_getPhysAddr((void*)next);
    else
        td->next = 0x1;
    td->nextAlt            = 0x1;  // No alternate next, so T-Bit is set to 1
    td->token.status       = 0x80; // This will be filled by the Host Controller. Active bit set
    td->token.errorCounter = 0x3;  // 3 retries. The Host controller aborts if the error counter transitions from 1 to 0 and issues an error interrupt.
    td->token.currPage     = 0x0;  // Written by the Host Controller.
    td->token.interrupt    = 0x0;  // We want an interrupt after complete transfer, but not after each transaction

    return td;
}

static void* allocQTDbuffer(ehci_qtd_t* td, void** buffer, size_t size)
{
    if (size == 0)
        return 0;

    if(*buffer == 0)
    {
        *buffer = AllocateMemory(size);
        MemSet(*buffer, 0, size);
    }

    // The first pointer has a byte offset, the others are 4 KiB page addresses
    uint32_t addr = (uint32_t)paging_getPhysAddr(*buffer);
    uint32_t page = addr & ~(EHCI_PAGE - 1);
    td->buffer0 = addr;
    td->buffer1 = page + 1 * EHCI_PAGE;
    td->buffer2 = page + 2 * EHCI_PAGE;
    td->buffer3 = page + 3 * EHCI_PAGE;
    td->buffer4 = page + 4 * EHCI_PAGE;

    return *buffer;
}

ehci_qtd_t* ehci_createQTD_SETUP(uintptr_t next, bool toggle, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t index, uint16_t length, void** buffer)
{
    ehci_qtd_t* td = allocQTD(next);

    td->token.pid        = USB_TT_SETUP; // SETUP = 2
    td->token.bytes      = 8;            // Setup stage transfer length is always 8
    td->token.dataToggle = toggle;       // Should be toggled every list entry

    usb_request_t* request = allocQTDbuffer(td, buffer, 8);
    request->type    = type;
    request->request = req;
    request->valueHi = hiVal;
    request->valueLo = loVal;
    request->index   = index;
    request->length  = length;

    return td;
}

ehci_qtd_t* ehci_createQTD_IO(uintptr_t next, uint8_t direction, bool toggle, uint16_t tokenBytes, void** buffer)
{
    ehci_qtd_t* td = allocQTD(next);

    td->token.pid        = direction;  // OUT = 0, IN = 1
    td->token.bytes      = tokenBytes; // dependent on transfer
    td->token.dataToggle = toggle;     // Should be toggled every list entry

    allocQTDbuffer(td, buffer, tokenBytes);

    return td;
}


////////////////////
// analysis tools //
////////////////////

uint8_t ehci_showStatusbyteQTD(const ehci_qtd_t* qTD)
{
    if (qTD->token.status != 0x00)
    {
        if (qTD->token.status & BIT(6))
        {
            Printf("\nHalted - serious error at the device/endpoint");
            Printf("\nError Counter: %u", qTD->token.errorCounter);
        }
        if (qTD->token.status & BIT(5)) { Printf("\nData Buffer Error (overrun or underrun)"); }
        if (qTD->token.status & BIT(4)) { Printf("\nBabble - fatal error leads to Halted"); }
        if (qTD->token.status & BIT(3)) { Printf("\nTransaction Err - no valid response, e.g. Timeout, CRC, Bad PID, etc."); }
        if (qTD->token.status & BIT(2)) { Printf("\nMissed Micro-Frame"); }

      //#ifdef _EHCI_DIAGNOSIS_
       if (qTD->token.status & BIT(7)) { Printf("\nActive - HC transactions enabled"); }
        if (qTD->token.status & BIT(1)) { Printf("\nDo Complete Split"); }
        if (qTD->token.status & BIT(0)) { Printf("\nDo Ping"); }
      //#endif

     }
    return qTD->token.status;
}

uint8_t ehci_getNakCounter(const ehci_qhd_t* qh)
{
    return (qh->qtd.nextAlt & 0x1E)>>1;
}

///////////////////////////
// Asynchronous schedule //
///////////////////////////

static void enableAsyncScheduler(ehci_t* e)
{
    e->OpRegs->USBCMD |= CMD_ASYNCH_ENABLE;

    EHCI_WAIT(e->OpRegs->USBSTS & STS_ASYNC_ENABLED, 20); // wait until it is really on
}

void ehci_initializeAsyncScheduler(ehci_t* e)
{
    if (!e->idleQH)
    {
        e->idleQH = AllocateMemory(sizeof(ehci_qhd_t));
    }
    if (!e->stopQTD)
    {
        ehci_qtd_t* stop = AllocateMemory(sizeof(ehci_qtd_t));
        MemSet(stop, 0, sizeof(ehci_qtd_t)); // not active
        stop->next = stop->nextAlt = 0x1;
        e->stopQTD = stop;
    }
    ehci_createQH(e->idleQH, paging_getPhysAddr(e->idleQH), 0, 1, 0, 0, 0, 0);
    e->OpRegs->ASYNCLISTADDR = paging_getPhysAddr(e->idleQH);
    enableAsyncScheduler(e);
}

// Finished means: all done, halted, or ended early by a short packet
static bool ehci_transferFinished(usb_transfer_t* transfer)
{
    element* elem;
    for (elem = transfer->transactions.head; elem != 0; elem = elem->next)
    {
        usb_transaction_t* uT = elem->data;
        ehci_qtdToken_t token = *(volatile ehci_qtdToken_t*)&((ehci_transaction_t*)uT->data)->qTD->token;
        if (token.status & BIT(7))
            return false;
        if (token.status & BIT(6))
            return true;
        if (uT->type == USB_TT_IN && token.bytes > 0)
        {
            if (transfer->type != USB_CONTROL || elem == transfer->transactions.tail)
                return true;
            uT = transfer->transactions.tail->data; // continues with the status stage
            token = *(volatile ehci_qtdToken_t*)&((ehci_transaction_t*)uT->data)->qTD->token;
            return !(token.status & BIT(7));
        }
    }
    return true;
}

// Device is gone, or the root port it is plugged into lost its connection
static bool ehci_unplugged(ehci_t* e, usb_transfer_t* transfer)
{
    if (transfer->device->gone)
        return true;
    uint8_t j;
    for (j = 0; j < e->hc.rootPortCount; j++)
        if (e->hc.ports.data[j] == transfer->device->port->data)
            return !(e->OpRegs->PORTSC[j] & PSTS_CONNECTED);
    return false;
}

// After unlinking a QH the controller may still have it cached until it answers the doorbell
static bool ehci_ringDoorbell(ehci_t* e)
{
    e->OpRegs->USBSTS = STS_ASYNC_INT;
    e->USBasyncIntPending = true;
    e->OpRegs->USBCMD |= CMD_ASYNCH_INT_DOORBELL;

    uint32_t loops;
    for (loops = 0; loops < 2100; loops++) // the IRQ clears the flag, or we see the status bit here
    {
        uint32_t sts = e->OpRegs->USBSTS;
        if (!e->USBasyncIntPending || (sts & (STS_ASYNC_INT | STS_HCHALTED)))
        {
            if (sts & STS_ASYNC_INT)
                e->OpRegs->USBSTS = STS_ASYNC_INT;
            e->USBasyncIntPending = false;
            return true;
        }
        if (loops >= 2000)
            usb_delayMs(1);
    }
    return false;
}

void ehci_addToAsyncScheduler(ehci_t* e, usb_transfer_t* transfer)
{
    ehci_qhd_t* qh = transfer->data;

    // The lock only covers the ring, so transfers of different endpoints run in parallel
    usb_lock(&e->lock);
    if (!(e->OpRegs->USBSTS & STS_ASYNC_ENABLED))
        enableAsyncScheduler(e); // Start async scheduler, when it is not running
    qh->horizontalPointer = e->idleQH->horizontalPointer;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    e->idleQH->horizontalPointer = paging_getPhysAddr(qh) | BIT(1);
    usb_unlock(&e->lock);

    QWORD timeoutMs = transfer->timeoutMs ? transfer->timeoutMs : 5000;
    QWORD start = GetTickCount();
    uint32_t loops = 0;
    while (!ehci_transferFinished(transfer))
    {
        if (ehci_unplugged(e, transfer))
            break;
        if (GetTickCount() - start >= timeoutMs || loops >= 2000 + timeoutMs)
        {
            if (timeoutMs >= 1000)
                DebugLog_Write("EHCI", "XFER_TIMEOUT dev=%u ep=%u type=%u", (unsigned)transfer->device->num,
                               (unsigned)transfer->endpoint->address, (unsigned)transfer->type);
            break;
        }
        if (loops++ >= 2000)
            usb_delayMs(1);
        else
            __asm__ volatile("pause");
    }

    usb_lock(&e->lock);
    ehci_qhd_t* prev = e->idleQH;
    uint32_t link = paging_getPhysAddr(qh);
    while ((prev->horizontalPointer & ~0x1FU) != link &&
           (prev->horizontalPointer & ~0x1FU) != (uint32_t)paging_getPhysAddr(e->idleQH))
        prev = (ehci_qhd_t*)(uintptr_t)(prev->horizontalPointer & ~0x1FU);
    if ((prev->horizontalPointer & ~0x1FU) == link)
        prev->horizontalPointer = qh->horizontalPointer;
    bool released = ehci_ringDoorbell(e);
    usb_unlock(&e->lock);

    if (!released)
    {
        DebugLog_Write("EHCI", "DOORBELL_TIMEOUT sts=0x%X", e->OpRegs->USBSTS);
        transfer->data = 0; // see ehci_destructTransfer
    }
}


///////////////////
// Periodic List //
///////////////////

// The periodic frame list is a 4K-page aligned array of Frame List Link pointers. Software must support all possible lenghths: 256, 512, or 1024 elements.
// The programmability of the periodic frame list is exported to system software via the HCCPARAMS register.
// If non-programmable, the length is 1024 elements.
// Programming the number of elements is done by writing the appropriate value into Frame List Size field in the USBCMD register.

// Interrupt Transfers
// System software sets a bit in a QH's S-Mask to indicate which micro-frame with-in a 1 millisecond period a transaction should be executed
// for the QH. Software must ensure that all QH in the periodic schedule have S-Mask set to a non-zero value.

static void enablePeriodicList(ehci_t* e)
{
    e->OpRegs->USBCMD |= CMD_PERIODIC_ENABLE;
    EHCI_WAIT(e->OpRegs->USBSTS & STS_PERIODIC_ENABLED, 20); // wait until it is really on
}

// Every 8th frame (8 ms) serves the interrupt queue heads, the others are free for iTDs
static uint32_t periodicIdleEntry(ehci_t* e, uint32_t index)
{
    return (index % 8 == 4) ? (uint32_t)(paging_getPhysAddr(e->intQH) | BIT(1)) : 0x1;
}

static void ehci_addInterruptQH(ehci_t* e, ehci_qhd_t* qh)
{
    usb_lock(&e->lock);
    qh->horizontalPointer = e->intQH->horizontalPointer;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    e->intQH->horizontalPointer = paging_getPhysAddr(qh) | BIT(1);
    usb_unlock(&e->lock);
}

void ehci_removeInterruptQH(ehci_t* e, ehci_qhd_t* qh)
{
    if (!qh || !e->intQH)
        return;
    usb_lock(&e->lock);
    ehci_qhd_t* prev = e->intQH;
    uint32_t link = paging_getPhysAddr(qh);
    while (!(prev->horizontalPointer & BIT(0)))
    {
        if ((prev->horizontalPointer & ~0x1FU) == link)
        {
            prev->horizontalPointer = qh->horizontalPointer;
            break;
        }
        prev = (ehci_qhd_t*)(uintptr_t)(prev->horizontalPointer & ~0x1FU);
    }
    usb_unlock(&e->lock);
    usb_delayMs(2); // the controller may still work on the current frame
}

/*
static void disablePeriodicList(ehci_t* e)
{
    e->OpRegs->USBCMD &= ~CMD_PERIODIC_ENABLE;
    WAIT_FOR_CONDITION(!(e->OpRegs->USBSTS & STS_PERIODIC_ENABLED), 7, 100, "\nTimeout Error - STS_PERIODIC_ENABLED still set!"); // wait until it is really off
}
*/

void ehci_initializePeriodicList(ehci_t* e)
{
    e->OpRegs->USBCMD = (e->OpRegs->USBCMD & CMD_FRAMELIST_SIZE) | CMD_FRAMELIST_1024;  // bit 3-2: framelistsize, default: 1024
    if (!e->periodicList) // kept when the controller is restarted
    {
        e->periodicList = usb_allocAligned(sizeof(uint32_t)*1024, EHCI_PAGE);
        e->intQH = AllocateMemory(sizeof(ehci_qhd_t));
    }
    ehci_createQH(e->intQH, BIT(0), 0, 0, 0, 0, 0, BIT(7)); // stays empty, only links the others

    uint32_t index;
    for (index = 0; index < 1024; index++)
        e->periodicList[index] = periodicIdleEntry(e, index);

    e->OpRegs->PERIODICLISTBASE = paging_getPhysAddr(e->periodicList);
}

void ehci_addToPeriodicScheduler(ehci_t* e, usb_transfer_t* transfer)
{
    // serial_log(SER_LOG_EHCI_ITD,"\n\n\nAdd to periodic list: ep: %u mps: %u interval: %u packetsize: %u", transfer->endpoint->address, transfer->endpoint->mps, transfer->endpoint->interval, transfer->packetSize);

    // ehci_show_iTD((ehci_iTD_t*)transfer->data);

    if (!(e->OpRegs->USBSTS & STS_PERIODIC_ENABLED)) //Enable periodic list, when it is not running
    {
        enablePeriodicList(e);
    }

    uint16_t index = 0;

    if (transfer->type == USB_INTERRUPT)
    {
        // Stays linked: ehci_pollTransfer() re-arms it, ehci_destructTransfer() removes it
        ehci_addInterruptQH(e, transfer->data);
    }
    else if (transfer->type == USB_ISOCHRONOUS)
    {
        //serial_log(SER_LOG_EHCI_ITD, "\nslots at periodic list:");
        //serial_log(SER_LOG_EHCI_ITD, "\n-----------------------\n");

        ehci_iTDchainTransfer_t* ehci_iTDchainTransfer = (ehci_iTDchainTransfer_t*)transfer->data;
        if (!ehci_iTDchainTransfer->veryLast_iTD) // out of memory
            return;
        ehci_iTD_t* headOfiTDchain = ehci_iTDchainTransfer->iTD;
        uint16_t chainCounter = 0;

        uint16_t iTD_distance = 1020/ehci_iTDchainTransfer->numChain;

        uint16_t sidesteps = 0;
        uint16_t frame = (e->OpRegs->FRINDEX & 0x1FF8) >>3;

        index = frame + 10; // which value is the optimum distance behind FRINDEX? Goal: keep first iTD chain at first place to be served!
        while (index < frame+1024)
        {
            if ((e->periodicList[index%1024] == 0x1) &&
               ((index%1024 > ((((e->OpRegs->FRINDEX & 0x1FF8)>>3) + e->isochronousSchedulingThreshold)%1024)) ||
               ( index%1024 < ((((e->OpRegs->FRINDEX & 0x1FF8)>>3) - e->isochronousSchedulingThreshold)%1024))))
            {
                // current iTD chain
                e->periodicList[index%1024] = paging_getPhysAddr(headOfiTDchain) | 0x0; // iTD: 00b siTD: 10 FSTN: 11b (bit 2:1 !!!)
                //serial_log(SER_LOG_EHCI_ITD, "\ni: %u\tframe: %u: addr: %X", chainCounter, index%1024, headOfiTDchain);

                // prepare next iTD chain
                headOfiTDchain += ehci_iTDchainTransfer->times;
                chainCounter++;

                if (chainCounter >= ehci_iTDchainTransfer->numChain)
                {
                    break;
                }

                index += iTD_distance;
            }
            else
            {
                index++;
                sidesteps++;
            }
        }

        uint16_t startFrame = (e->OpRegs->FRINDEX & 0x1FF8) >>3;
        uint32_t timeout = transfer->timeoutMs ? transfer->timeoutMs : 1100; // the list takes 1024 ms
        uint32_t startTimeout = timeout;

        while ((ehci_iTDchainTransfer->veryLast_iTD->tsc[7].status_Active != 0) && (timeout > 0) &&
               !ehci_unplugged(e, transfer))
        {
            timeout--;
            usb_delayMs(1);
        }

        uint16_t endFrame = (e->OpRegs->FRINDEX & 0x1FF8) >>3;
        Printf( "\n\n>>> FRINDEX - PRESTART: %u  START: %u  END: %u  sidesteps: %u <<<", frame, startFrame, endFrame, sidesteps);

        uint16_t deltaFrame = 0;
        if (endFrame > startFrame)
        {
            deltaFrame = endFrame - startFrame;
        }
        else
        {
            deltaFrame = (endFrame + 1024) - startFrame;
        }

        if(deltaFrame > 0)
        {
        	Printf( "\nDELTA FRAMES: %u    ===> iTD per frame: %u <===", deltaFrame, ehci_iTDchainTransfer->numChain * ehci_iTDchainTransfer->times/deltaFrame);
        }
        else
        {
        	Printf( "\nDELTA FRAMES: %u    ===> iTD per frame: n/a <===", deltaFrame);
        }

        // check timeout
        Printf( "\nEHCI Periodic Scheduler: Timeout = %u. Start timeout counter was: %u", timeout, startTimeout);
        Printf( "\nlast iTD active Bit: %u nextLP: %X",
                                      ehci_iTDchainTransfer->veryLast_iTD->tsc[7].status_Active, ehci_iTDchainTransfer->veryLast_iTD->nextLP);

        // reset periodic list
        for (index=0; index < 1024; index++)
        {
            e->periodicList[index] = periodicIdleEntry(e, index);
        }
        usb_delayMs(2); // the controller may still work on the current frame
    }
}

void ehci_createiTD(ehci_t* e, ehci_iTD_t* iTD, uint8_t devNum, uint8_t epAddr, uint16_t packetSize, void* virtBuffer0)
{
    //static uint16_t counter = 0;
    //serial_log(SER_LOG_EHCI_ITD, "\nehci_createiTD[ %u ] at %X: devNum=%u ep=%u packetSize=%u virtBuffer=%X", counter, iTD, devNum, epAddr, packetSize, virtBuffer0);
    //counter++;

    MemSet(iTD, 0, sizeof(ehci_iTD_t));
    iTD->nextLP = 0x01; // 1= Link Pointer field is not valid. bit 2:1 : 0x00 = iTD

    uint32_t totLength = 0; // bytes to be transferred by all transactions

    uint8_t i;
    for (i=0; i<8; i++)
    {
        iTD->tsc[i].transactionLength = 3072;   // min(transfer->packetSize, 3072); // max value: 0xC00 (3*1024=3072)
        iTD->tsc[i].status_Active = 1;          // to be done by periodic list
        iTD->tsc[i].IOC = 0;                    // iTD chain, only last iTD will get IOC=1

        // TODO: calculate PG+Offset for all buffers
        iTD->tsc[i].PageSelect        = totLength / EHCI_PAGE; // 0-6 (bufferPtr)
        iTD->tsc[i].transactionOffset = totLength % EHCI_PAGE; // This field is concatenated onto the buffer page pointer
        totLength += iTD->tsc[i].transactionLength;
        //serial_log(SER_LOG_EHCI_ITD, "\ni=%u, PG=%u, offset=%u", i, iTD->tsc[i].PageSelect, iTD->tsc[i].transactionOffset);
    }

    //serial_log(SER_LOG_EHCI_ITD, "\n");

    for (i=0; i<7; i++)
    {
        iTD->buffer[i] = paging_getPhysAddr((void*)((uintptr_t)virtBuffer0 + (i * EHCI_PAGE)));
        iTD->extend[i] = 0;
        //serial_log(SER_LOG_EHCI_ITD, "\niTD->buffer[%u]=%X", i, iTD->buffer[i]);
    }
    //serial_log(SER_LOG_EHCI_ITD, "\n");

    iTD->buffer[0] |= epAddr << 8 | devNum;
    iTD->buffer[1] |= min(packetSize, 1024); // "Software should not set a value larger than 1024"
    iTD->buffer[2] |= 3; // number of transactions to be issued for this endpoint per micro-frame (125µs)
}

void ehci_createiTDchain(usb_transfer_t* transfer, ehci_iTDchainTransfer_t* iTDchainTransfer)
{
    ehci_t* e = (ehci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    ehci_iTD_t* current_iTD = iTDchainTransfer->iTD;

    ehci_iTD_t* old_iTD = 0;

    // Page aligned inside a larger block; the block itself is what gets freed later
    size_t dataSize = (size_t)iTDchainTransfer->numChain * iTDchainTransfer->times * EHCI_ITD_BUFFER;
    iTDchainTransfer->iTDblock = AllocateMemory(dataSize + EHCI_PAGE);
    if (!iTDchainTransfer->iTDblock)
        return;
    MemSet(iTDchainTransfer->iTDblock, 0, dataSize + EHCI_PAGE);
    iTDchainTransfer->iTDvirtBuffer0 = (void*)(((uintptr_t)iTDchainTransfer->iTDblock + EHCI_PAGE - 1) &
                                               ~(uintptr_t)(EHCI_PAGE - 1));

    uint16_t k=0;
    for (k=0; k<iTDchainTransfer->numChain; k++)
    {
    	uint16_t j=0;
        for (j=0; j<iTDchainTransfer->times; j++)
        {
            void* virtBuffer0 = iTDchainTransfer->iTDvirtBuffer0 + ((k * iTDchainTransfer->times + j ) * EHCI_ITD_BUFFER);
            ehci_createiTD(e, current_iTD, transfer->device->num, transfer->endpoint->address, transfer->packetSize, virtBuffer0);

            old_iTD = current_iTD;
            current_iTD++;

            if (j == (iTDchainTransfer->times-1))
            {
                old_iTD->nextLP = 1; // signals last iTD in chain, no valid link
                //serial_log(SER_LOG_EHCI_ITD, "\nchain %u:\t last iTD: %X", k, old_iTD);
                old_iTD->tsc[7].IOC = 1;
            }
            else
            {
                old_iTD->nextLP = paging_getPhysAddr(current_iTD);
                //serial_log(SER_LOG_EHCI_ITD, "\nchain %u:\t iDT: %X nextLP: %X", k, old_iTD, current_iTD);
            }
        }
    }
    iTDchainTransfer->veryLast_iTD = old_iTD;
}

void ehci_show_iTD(ehci_iTD_t* iTD)
{
    Printf("\n\niTD:");
    Printf("\n----");

    Printf("\nNext Link Ptr: %X", iTD->nextLP);

    uint8_t i;
    for (i=0; i<8; i++)
    {
        Printf("\nT%u: sts: %u %u %u %u len: %u ioc: %u PG: %u off: %u \tlen: %u",
            i,
            iTD->tsc[i].status_Active,
            iTD->tsc[i].status_DataBufferError,
            iTD->tsc[i].status_Babble,
            iTD->tsc[i].status_TransactionError,
            iTD->tsc[i].transactionLength,
            iTD->tsc[i].IOC,
            iTD->tsc[i].PageSelect,
            iTD->tsc[i].transactionOffset,
            iTD->tsc[i].transactionLength);
    }

    for (i=0; i<7; i++)
    {
        Printf("\nphys. bufPtr[%u]: %X", i, iTD->buffer[i]);
    }
}

/*
* Copyright (c) 2009-2017 The PrettyOS Project. All rights reserved.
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
