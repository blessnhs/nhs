/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss f�r die Verwendung dieses Sourcecodes siehe unten
*/

#include "usb_hc.h"
#include "uhci.h"
#include "ohci.h"
#include "ehci.h"
#include "xhci.h"
#include "usb_hub.h"
#include "../DynamicMemory.h"
#include "devicemanager.h"
#include "../Utility.h"

void usb_hc_install(pciDev_t* PCIdev)
{
    switch (PCIdev->interfaceID)
    {
        case XHCI:
            xhci_install(PCIdev);
            break;
        case EHCI:
            ehci_install(PCIdev);
            break;
        case OHCI:
         	ohci_install(PCIdev);
            break;
        case UHCI:
            uhci_install(PCIdev);
            break;
    }
}


void usb_constructTransfer(usb_device_t* usbDevice, usb_transfer_t* transfer, usb_transferType_t type, usb_endpoint_t* endpoint)
{
    transfer->device       = usbDevice;
    transfer->endpoint     = endpoint;
    transfer->type         = type;
    transfer->packetSize   = endpoint->mps;
    transfer->handler      = 0;
    transfer->success      = false;
    // [FIX] usb_transfer_t usually lives on the stack. timeoutMs was never initialized, so
    // control/MSD transfers used garbage: 1ms (instant timeout) up to 65s (looks frozen).
    transfer->timeoutMs    = 0;     // 0 = default timeout
    transfer->actualLength = 0;
    list_construct(&transfer->transactions);

    // The data toggle and the transfer queue of an endpoint belong to one synchronous
    // transfer at a time. Released in usb_destructTransfer().
    if (type != USB_INTERRUPT)
        usb_lock(&endpoint->lock);

    if (transfer->device->port->type == &USB_XHCI)
    {
        xhci_setupTransfer(transfer);
    }
    else if (transfer->device->port->type == &USB_EHCI)
    {
        ehci_setupTransfer(transfer);
    }
    else if (transfer->device->port->type == &USB_OHCI)
    {
        ohci_setupTransfer(transfer);
    }
    else if (transfer->device->port->type == &USB_UHCI)
    {
        uhci_setupTransfer(transfer);
    }
    else
    {
        Printf("\nusb_constructTransfer - Unknown port type: Xfer: %X, dev: %X, port: %X, type: %X",
            transfer, transfer->device, transfer->device->port, transfer->device->port->type);
    }
}

uint8_t usb_setupTransaction(usb_transfer_t* transfer, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t index, uint16_t length)
{
    element* elem = list_alloc_elem(sizeof(usb_transaction_t), "usb_transaction_t");
    usb_transaction_t* transaction = elem->data;
    transaction->type = USB_TT_SETUP;
    uint8_t retVal = loVal;

    if (transfer->device->port->type == &USB_XHCI)
    {
        retVal = xhci_setupTransaction(transfer, transaction, false, type, req, hiVal, loVal, index, length);
    }
    else if (transfer->device->port->type == &USB_EHCI)
    {
        ehci_setupTransaction(transfer, transaction, false, type, req, hiVal, loVal, index, length);
    }
    else if (transfer->device->port->type == &USB_OHCI)
    {
        ohci_setupTransaction(transfer, transaction, false, type, req, hiVal, loVal, index, length);
    }
    else if (transfer->device->port->type == &USB_UHCI)
    {
        uhci_setupTransaction(transfer, transaction, false, type, req, hiVal, loVal, index, length);
    }
    else
    {
        Printf("\nusb_setupTransaction - Unknown port type: Xfer: %X, dev: %X, port: %X, type: %X",
            transfer, transfer->device, transfer->device->port, transfer->device->port->type);
    }

    list_append_elem(&transfer->transactions, elem);

    transfer->endpoint->toggle = true;
    return retVal;
}

void usb_inTransaction(usb_transfer_t* transfer, bool controlHandshake, void* buffer, size_t length)
{
    size_t clampedLength;
    uint16_t remainingTransactions;

    if (transfer->type == USB_ISOCHRONOUS ||
        (transfer->device->port->type == &USB_XHCI && length <= 65536))
    {
        // Isochronous & xHCI TRBs handle up to 64KB in a single TRB and packetize in hardware!
        clampedLength = length;
        length = 0;
        remainingTransactions = 0;
    }
    else
    {
        clampedLength = min(transfer->packetSize, length);
        length -= clampedLength;
        remainingTransactions = length / transfer->packetSize;
        if (length % transfer->packetSize != 0)
            remainingTransactions++;
    }

    element* elem = list_alloc_elem(sizeof(usb_transaction_t), "usb_transaction_t");
    usb_transaction_t* transaction = elem->data;
    transaction->type = USB_TT_IN;

    if (controlHandshake) // Handshake transaction of control transfers have always set toggle to 1
    {
        transfer->endpoint->toggle = true;
    }

    if (transfer->device->port->type == &USB_XHCI)
    {
        xhci_inTransaction(transfer, transaction, transfer->endpoint->toggle, buffer, clampedLength, remainingTransactions);
    }
    else if (transfer->device->port->type == &USB_EHCI)
    {
        ehci_inTransaction(transfer, transaction, transfer->endpoint->toggle, buffer, clampedLength);
    }
    else if (transfer->device->port->type == &USB_OHCI)
    {
        ohci_inTransaction(transfer, transaction, transfer->endpoint->toggle, buffer, clampedLength);
    }
    else if (transfer->device->port->type == &USB_UHCI)
    {
        uhci_inTransaction(transfer, transaction, transfer->endpoint->toggle, buffer, clampedLength);
    }
    else
    {
        Printf("\nusb_inTransaction - Unknown port type: Xfer: %X, dev: %X, port: %X, type: %X",
            transfer, transfer->device, transfer->device->port, transfer->device->port->type);
    }

    list_append_elem(&transfer->transactions, elem);

    transfer->endpoint->toggle = !transfer->endpoint->toggle; // Switch toggle

    if (remainingTransactions > 0)
    {
        usb_inTransaction(transfer, false, buffer + clampedLength, length);
    }
}

void usb_outTransaction(usb_transfer_t* transfer, bool controlHandshake, const void* buffer, size_t length)
{
    size_t clampedLength;
    uint16_t remainingTransactions;

    if (transfer->type == USB_ISOCHRONOUS ||
        (transfer->device->port->type == &USB_XHCI && length <= 65536))
    {
        clampedLength = length;
        length = 0;
        remainingTransactions = 0;
    }
    else
    {
        if (transfer->packetSize == 0)
            return;
        clampedLength = min(transfer->packetSize, length);
        length -= clampedLength;
        remainingTransactions = length / transfer->packetSize;
        if (length % transfer->packetSize != 0)
            remainingTransactions++;
    }

    element* elem = list_alloc_elem(sizeof(usb_transaction_t), "usb_transaction_t");
    usb_transaction_t* transaction = elem->data;
    transaction->type = USB_TT_OUT;

    if (controlHandshake) // Handshake transaction of control transfers have always set toggle to 1
    {
        transfer->endpoint->toggle = true;
    }

    if (transfer->device->port->type == &USB_XHCI)
    {
        xhci_outTransaction(transfer, transaction, transfer->endpoint->toggle, buffer, clampedLength, remainingTransactions);
    }
    else if (transfer->device->port->type == &USB_EHCI)
    {
        ehci_outTransaction(transfer, transaction, transfer->endpoint->toggle, buffer, clampedLength);
    }
    else if (transfer->device->port->type == &USB_OHCI)
    {
        ohci_outTransaction(transfer, transaction, transfer->endpoint->toggle, buffer, clampedLength);
    }
    else if (transfer->device->port->type == &USB_UHCI)
    {
        uhci_outTransaction(transfer, transaction, transfer->endpoint->toggle, buffer, clampedLength);
    }
    else
    {
        Printf("\nusb_outTransaction - Unknown port type: Xfer: %X, dev: %X, port: %X, type: %X",
            transfer, transfer->device, transfer->device->port, transfer->device->port->type);
    }

    list_append_elem(&transfer->transactions, elem);

    transfer->endpoint->toggle = !transfer->endpoint->toggle; // Switch toggle

    if (remainingTransactions > 0)
    {
        usb_outTransaction(transfer, false, buffer + clampedLength, length);
    }
}

void usb_scheduleTransfer(usb_transfer_t* transfer)
{
    if (transfer->device->port->type == &USB_XHCI)
        xhci_scheduleTransfer(transfer);
    else if (transfer->device->port->type == &USB_EHCI)
        ehci_scheduleTransfer(transfer);
    else if (transfer->device->port->type == &USB_OHCI)
        ohci_scheduleTransfer(transfer);
    else if (transfer->device->port->type == &USB_UHCI)
        uhci_scheduleTransfer(transfer);
    else
        Printf("\nusb_scheduleTransfer - Unknown port type: Xfer: %X, dev: %X, port: %X, type: %X",
            transfer, transfer->device, transfer->device->port, transfer->device->port->type);
}

bool usb_pollTransfer(usb_transfer_t* transfer)
{
    if (!transfer || !transfer->device || !transfer->device->port)
        return false;

    if (transfer->device->port->type == &USB_XHCI)
        return xhci_pollTransfer(transfer);
    else if (transfer->device->port->type == &USB_EHCI)
        return ehci_pollTransfer(transfer);
    else if (transfer->device->port->type == &USB_OHCI)
        return ohci_pollTransfer(transfer);
    else if (transfer->device->port->type == &USB_UHCI)
        return uhci_pollTransfer(transfer);

    // Polled every millisecond: say it once per second at most
    static QWORD nextLog;
    QWORD now = GetTickCount();
    if (now >= nextLog)
    {
        nextLog = now + 1000;
        Printf("\nusb_pollTransfer - Unknown port type: Xfer: %X, dev: %X, port: %X, type: %X",
            transfer, transfer->device, transfer->device->port, transfer->device->port->type);
    }
    return false;
}

void usb_waitForTransfer(usb_transfer_t* transfer)
{
    if (transfer->device->port->type == &USB_XHCI)
        xhci_waitForTransfer(transfer);
    else if (transfer->device->port->type == &USB_EHCI)
        ehci_waitForTransfer(transfer);
    else if (transfer->device->port->type == &USB_OHCI)
        ohci_waitForTransfer(transfer);
    else if (transfer->device->port->type == &USB_UHCI)
        uhci_waitForTransfer(transfer);
    else
        Printf("\nusb_waitForTransfer - Unknown port type: Xfer: %X, dev: %X, port: %X, type: %X",
            transfer, transfer->device, transfer->device->port, transfer->device->port->type);
}

int usb_bulkIn(usb_device_t* device, usb_endpoint_t* endpoint, void* buffer, uint32_t length, uint32_t timeoutMs)
{
    // A short timeout means that the caller polls: keep the transfer on the ring between the
    // polls. Once that was done, all receives of the endpoint have to go the same way.
    if (device->port->type == &USB_XHCI &&
        (endpoint->rxBuffer || (timeoutMs > 0 && timeoutMs < 1000 && length <= XHCI_RX_SIZE)))
        return xhci_receiveBulk(device, endpoint, buffer, length, timeoutMs ? timeoutMs : 5000);

    usb_transfer_t transfer;
    MemSet(&transfer, 0, sizeof(transfer));
    usb_constructTransfer(device, &transfer, USB_BULK, endpoint);
    transfer.timeoutMs = (uint16_t)timeoutMs;
    usb_inTransaction(&transfer, false, buffer, length);
    usb_scheduleTransfer(&transfer);
    usb_waitForTransfer(&transfer);
    int result = transfer.success ? (int)transfer.actualLength : -1;
    usb_destructTransfer(&transfer);
    return result;
}

void usb_destructTransfer(usb_transfer_t* transfer)
{
    // Take it out of the polling list first; the poll task must not see freed buffers.
    if (transfer->type == USB_INTERRUPT)
        usb_removeInterruptTransfer(transfer);

    if (transfer->device->port->type == &USB_XHCI)
        xhci_destructTransfer(transfer);
    else if (transfer->device->port->type == &USB_EHCI)
        ehci_destructTransfer(transfer);
    else if (transfer->device->port->type == &USB_OHCI)
        ohci_destructTransfer(transfer);
    else if (transfer->device->port->type == &USB_UHCI)
        uhci_destructTransfer(transfer);
    else
        Printf("\nusb_destructTransfer - Unknown port type: Xfer: %X, dev: %X, port: %X, type: %X",
            transfer, transfer->device, transfer->device->port, transfer->device->port->type);

    list_destruct(&transfer->transactions);

    if (transfer->type != USB_INTERRUPT)
        usb_unlock(&transfer->endpoint->lock);
}

void hc_setupUSBDevice(hc_t* hc, uint8_t portNumber, usb_speed_t speed)
{
    Printf("\nhc_setupUSBDevice, portNumber: %d, usb speed: %d\n", portNumber, speed);

    hc_port_t* port = hc_getPort(hc, portNumber);
    port->connected = true;

    port->device = usb_createDevice(&port->port, speed);


    if (port->port.type == &USB_XHCI)
    {
        port->data = (void*)(uintptr_t)(portNumber+1);
        port->parentHub = 0;
        port->hubPort = 0;
        uint8_t slotNr = ((xhci_t*)port->hc)->portSlotLink[portNumber].slotNr;
        usb_setupDevice(port->device, slotNr);
    }
    else
    {
        port->parentHub = 0;
        port->hubPort = 0;
        usb_setupDevice(port->device, portNumber+1);
    }
}

void hc_setupHubChildDevice(hc_t* hc, uint8_t portNumber, usb_speed_t speed, usb_device_t* parentHub, uint8_t hubPort)
{
    hc_port_t* port = hc_getPort(hc, portNumber);
    if (!port) return;
    port->parentHub = parentHub;
    port->hubPort   = hubPort;
    port->data      = (void*)(uintptr_t)(portNumber + 1);
    port->connected = true;
    port->device    = usb_createDevice(&port->port, speed);

    if (port->port.type == &USB_XHCI)
    {
        if (!xhci_setupHubChildDevice(hc, portNumber, speed, parentHub, hubPort))
        {
            hc_detachHubChildDevice(hc, portNumber);
            return;
        }
        uint8_t slotNr = ((xhci_t*)port->hc)->portSlotLink[portNumber].slotNr;
        usb_setupDevice(port->device, slotNr);
    }
    else
    {
        usb_setupDevice(port->device, portNumber + 1);
    }

    // Enumeration failed: release everything so that the hub watchdog can try again.
    if (port->device && !port->device->ready)
        hc_detachHubChildDevice(hc, portNumber);
}

void hc_detachHubChildDevice(hc_t* hc, uint8_t portNumber)
{
    hc_port_t* port = hc_getPort(hc, portNumber);
    if (!port) return;

    usb_device_t* device = port->device;
    if (device)
    {
        usb_quiesceDevice(device);     // no task uses the device any more
        if (device->usbClass == 0x09)
            usb_destroyHub(device);    // children first
    }
    if (port->port.type == &USB_XHCI)
        xhci_destroyHubChildDevice(hc, portNumber); // stops DMA before buffers are freed
    if (device)
        usb_destroyDevice(device);
    port->device = 0;
    port->connected = false;
    port->port.insertedDisk = 0;
}

void hc_updateEndpointInformation(hc_port_t* port)
{
    if (port->port.type == &USB_XHCI)
    {
        xhci_updateEndpointInformation(port);
    }
}

static void hc_constructPort(hc_t* hc, uint8_t num, const portType_t* type)
{
    hc_port_t* port = hc_getPort(hc, num);

    port->connected = false;
    port->hc = hc;
    port->device = 0;
    port->parentHub = 0;
    port->hubPort = 0;
    port->probeAttempts = 0;
    port->data = (void*)(uintptr_t)(num + 1);
    port->port.data = port;
    port->port.insertedDisk = 0;
    port->port.type = type;

    if (type == &USB_XHCI)
    {
        SPrintf(port->port.name, "xHCI-Port %d", num + 1);
    }
    else if (type == &USB_EHCI)
    {
        SPrintf(port->port.name, "EHCI-Port %d", num + 1);
    }
    else if (type == &USB_OHCI)
    {
        SPrintf(port->port.name, "OHCI-Port %d", num + 1);
    }
    else if (type == &USB_UHCI)
    {
        SPrintf(port->port.name, "UHCI-Port %d", num + 1);
    }
    else
    {
        Printf("\nhc_constructPort - Unknown port type");
    }

    deviceManager_attachPort(&port->port);
}

void hc_constructRootPorts(hc_t* hc, uint8_t rootPortCount, const portType_t* type)
{
	Printf("hc rootpoRtCount %d\n",rootPortCount);

    array_construct(&hc->ports);
    hc_port_t* rootPorts = AllocateMemory(sizeof(hc_port_t)*rootPortCount);
    array_resize(&hc->ports, rootPortCount);

    uint8_t j = 0;
    for (j = 0; j < rootPortCount; j++)
    {
        hc->ports.data[j] = rootPorts+j;
        hc_constructPort(hc, j, type);
    }
    hc->rootPortCount = rootPortCount;
}

static uint8_t hc_aquirePort(hc_t* hc, hc_port_t* data)
{
    // Find next free list element
    size_t i = hc->rootPortCount;
    for (; i < hc->ports.size; i++)
    {
        if (hc->ports.data[i] == 0)
        {
            hc->ports.data[i] = data;
            return i;
        }
    }

    array_resize(&hc->ports, hc->ports.size+1);
    hc->ports.data[i] = data;
    return i;
}

uint8_t hc_addPort(usb_device_t* usbDevice)
{
    hc_t* hc = ((hc_port_t*)usbDevice->port->data)->hc;
    hc_port_t* port = AllocateMemory(sizeof(hc_port_t));
    uint8_t num = hc_aquirePort(hc, port);
    hc_constructPort(hc, num, usbDevice->port->type);

  #ifdef _USB_FUNCTION_DIAGNOSIS_
    Printf("\nhc_addPort: %u", num+1);
  #endif

    return num;
}

uint8_t hc_addHubPort(usb_device_t* usbDevice, uint8_t hubPort)
{
    uint8_t num = hc_addPort(usbDevice);
    hc_t* hc = ((hc_port_t*)usbDevice->port->data)->hc;
    hc_port_t* port = hc_getPort(hc, num);
    if (port)
    {
        port->parentHub = usbDevice;
        port->hubPort   = hubPort;
    }
    return num;
}

hc_port_t* hc_getPort(hc_t* hc, uint8_t num)
{
    if (num < hc->ports.size)
        return hc->ports.data[num];

    return 0;
}

void hc_destroyPort(hc_t* hc, uint8_t num)
{
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    Printf("\nhc_destroyPort: %u", num+1);
  #endif

    hc_port_t* port = hc_getPort(hc, num);
    if (!port)
        return;
    if (port->device)
        usb_destroyDevice(port->device);
    hc->ports.data[num] = 0;
    deviceManager_destructPort(&port->port);
    FreeMemory(port);
}

/*
* Copyright (c) 2010-2016 The PrettyOS Project. All rights reserved.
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
