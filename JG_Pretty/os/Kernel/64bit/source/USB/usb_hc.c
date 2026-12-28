/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss f�r die Verwendung dieses Sourcecodes siehe unten
*/
/**
 *  파일 : USB/usb_hc.c
 *
 *  전체 기능 : USB 컨트롤러 네 가지(UHCI, OHCI, EHCI, xHCI)를 같은 함수로 쓰게 하는 중간 층
 *    전송은 만들기 → 트랜잭션 넣기 → 보내기 → 기다리기 → 없애기의 순서이고, 각 단계에서 포트의 종류를 보고 해당 드라이버의 함수를 부른다
 *    포트 관리(만들기, 허브 아래 포트, 뽑힘)도 여기서 한다
 *
 *  이 파일을 쓰는 곳 : USB/usb.c, STORAGE/usb_msd.c, DriverKernel.c, USB/usb_hub.c, WIN32/Win32API.c, USB/ehci.c, USB/ohci.c, Bluetooth.c, USB/usb_video.c, USB/uhci.c 외 3곳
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

/**
 *  PCI에서 찾은 USB 컨트롤러를 종류에 맞게 초기화
 *
 *  입력   : PCIdev (pciDev_t*) - PCI 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install()
 *  호출하는 곳 : pci_installDevices()
 *  호출하는 함수 : xhci_install(), ehci_install(), ohci_install(), uhci_install()
 */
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


/**
 *  전송 준비하기
 *
 *  기능   : 인터럽트 전송이 아니면 끝날 때까지 엔드포인트를 잠근다
 *  입력   : usbDevice (usb_device_t*) - USB 장치
 *           type (usb_transferType_t) - 전송 종류
 *           endpoint (usb_endpoint_t*) - 엔드포인트
 *  출력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_constructTransfer()
 *  호출하는 곳 : usb_bulkIn(), SendData(), dk_uhci_bulk_in(), dk_JgUsbBulk(), usb_sendSCSICommand(), usb_sendSCSICommand_out(), usb_controlIn(), usb_controlOut() 외 7곳
 *  호출하는 함수 : list_construct(), usb_lock(), xhci_setupTransfer(), ehci_setupTransfer(), ohci_setupTransfer(), uhci_setupTransfer(), printf()
 */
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
        printf("\nusb_constructTransfer - Unknown port type: Xfer: %X, dev: %X, port: %X, type: %X",
            transfer, transfer->device, transfer->device->port, transfer->device->port->type);
    }
}

/**
 *  제어 전송의 SETUP 단계 넣기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *           type (uint8_t) - 요청 종류
 *           req (uint8_t) - 요청 번호
 *           hiVal (uint8_t) - wValue의 위 바이트
 *           loVal (uint8_t) - wValue의 아래 바이트
 *           index (uint16_t) - wIndex
 *           length (uint16_t) - 데이터의 바이트 수
 *  반환   : uint8_t - loVal. xHCI의 주소 정하기 요청이면 컨트롤러가 정한 주소
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_setupTransaction()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbControl() → usb_controlSet() → usb_setupTransaction()
 *  호출하는 곳 : usb_controlIn(), usb_controlOut(), usb_controlSet(), usb_setDeviceAddress()
 *  호출하는 함수 : list_alloc_elem(), xhci_setupTransaction(), ehci_setupTransaction(), ohci_setupTransaction(), uhci_setupTransaction(), printf(), list_append_elem()
 */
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
        printf("\nusb_setupTransaction - Unknown port type: Xfer: %X, dev: %X, port: %X, type: %X",
            transfer, transfer->device, transfer->device->port, transfer->device->port->type);
    }

    list_append_elem(&transfer->transactions, elem);

    transfer->endpoint->toggle = true;
    return retVal;
}

/**
 *  받기 단계 넣기 (크면 여러 개로 나누어)
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *           controlHandshake (bool) - 제어 전송의 확인 단계면 true
 *           length (size_t) - 바이트 수
 *  출력   : buffer (void*) - 받은 데이터
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → USB_MSD_Flush() → usb_sendSCSICommand() → usb_inTransaction()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_inTransaction()
 *  호출하는 곳 : usb_bulkIn(), dk_uhci_bulk_in(), usb_sendSCSICommand(), usb_sendSCSICommand_out(), usb_controlIn(), usb_controlOut(), usb_controlSet(), usb_setDeviceAddress() 외 3곳
 *  호출하는 함수 : list_alloc_elem(), xhci_inTransaction(), ehci_inTransaction(), ohci_inTransaction(), uhci_inTransaction(), printf(), list_append_elem()
 */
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
        printf("\nusb_inTransaction - Unknown port type: Xfer: %X, dev: %X, port: %X, type: %X",
            transfer, transfer->device, transfer->device->port, transfer->device->port->type);
    }

    list_append_elem(&transfer->transactions, elem);

    transfer->endpoint->toggle = !transfer->endpoint->toggle; // Switch toggle

    if (remainingTransactions > 0)
    {
        usb_inTransaction(transfer, false, buffer + clampedLength, length);
    }
}

/**
 *  보내기 단계 넣기 (크면 여러 개로 나누어)
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *           controlHandshake (bool) - 제어 전송의 확인 단계면 true
 *           buffer (const void*) - 보낼 데이터
 *           length (size_t) - 바이트 수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_outTransaction()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_outTransaction()
 *  호출하는 곳 : SendData(), dk_JgUsbBulk(), usb_sendSCSICommand(), usb_sendSCSICommand_out(), usb_controlIn(), usb_controlOut(), usb_IsochronousOutTransfer(), w32_JG_UsbBulkTransfer()
 *  호출하는 함수 : list_alloc_elem(), xhci_outTransaction(), ehci_outTransaction(), ohci_outTransaction(), uhci_outTransaction(), printf(), list_append_elem()
 */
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
        printf("\nusb_outTransaction - Unknown port type: Xfer: %X, dev: %X, port: %X, type: %X",
            transfer, transfer->device, transfer->device->port, transfer->device->port->type);
    }

    list_append_elem(&transfer->transactions, elem);

    transfer->endpoint->toggle = !transfer->endpoint->toggle; // Switch toggle

    if (remainingTransactions > 0)
    {
        usb_outTransaction(transfer, false, buffer + clampedLength, length);
    }
}

/**
 *  전송 시작하기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer()
 *  호출하는 곳 : usb_bulkIn(), SendData(), dk_uhci_bulk_in(), dk_JgUsbBulk(), usb_sendSCSICommand(), usb_sendSCSICommand_out(), usb_controlIn(), usb_controlOut() 외 7곳
 *  호출하는 함수 : xhci_scheduleTransfer(), ehci_scheduleTransfer(), ohci_scheduleTransfer(), uhci_scheduleTransfer(), printf()
 */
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
        printf("\nusb_scheduleTransfer - Unknown port type: Xfer: %X, dev: %X, port: %X, type: %X",
            transfer, transfer->device, transfer->device->port, transfer->device->port->type);
}

/**
 *  전송에 새 데이터가 왔는지 확인 (기다리지 않는다)
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : bool - 왔으면 true
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer()
 *  호출하는 곳 : usb_pollInterruptTransfers()
 *  호출하는 함수 : xhci_pollTransfer(), ehci_pollTransfer(), ohci_pollTransfer(), uhci_pollTransfer(), GetTickCount(), printf()
 */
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
        printf("\nusb_pollTransfer - Unknown port type: Xfer: %X, dev: %X, port: %X, type: %X",
            transfer, transfer->device, transfer->device->port, transfer->device->port->type);
    }
    return false;
}

/**
 *  전송이 끝날 때까지 기다리기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_waitForTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_waitForTransfer()
 *  호출하는 곳 : usb_bulkIn(), SendData(), dk_uhci_bulk_in(), dk_JgUsbBulk(), usb_sendSCSICommand(), usb_sendSCSICommand_out(), usb_controlIn(), usb_controlOut() 외 6곳
 *  호출하는 함수 : xhci_waitForTransfer(), ehci_waitForTransfer(), ohci_waitForTransfer(), uhci_waitForTransfer(), printf()
 */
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
        printf("\nusb_waitForTransfer - Unknown port type: Xfer: %X, dev: %X, port: %X, type: %X",
            transfer, transfer->device, transfer->device->port, transfer->device->port->type);
}

/**
 *  벌크 전송으로 받기 (무선랜, 이더넷 어댑터 등)
 *
 *  기능   : xHCI에서 짧게 기다리는 경우에는 전송을 취소하지 않고 다음 호출에서 이어 받는다
 *  입력   : device (usb_device_t*) - USB 장치
 *           endpoint (usb_endpoint_t*) - 엔드포인트
 *           length (uint32_t) - buffer의 크기
 *           timeoutMs (uint32_t) - 기다릴 시간. 0이면 기본값
 *  출력   : buffer (void*) - 받은 데이터
 *  반환   : int - 받은 바이트 수, 오지 않았으면 0, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_bulkIn()
 *  호출하는 곳 : dk_JgUsbBulk(), w32_JG_UsbBulkTransfer()
 *  호출하는 함수 : xhci_receiveBulk(), memset(), usb_constructTransfer(), usb_inTransaction(), usb_scheduleTransfer(), usb_waitForTransfer(), usb_destructTransfer()
 */
int usb_bulkIn(usb_device_t* device, usb_endpoint_t* endpoint, void* buffer, uint32_t length, uint32_t timeoutMs)
{
    // A short timeout means that the caller polls: keep the transfer on the ring between the
    // polls. Once that was done, all receives of the endpoint have to go the same way.
    if (device->port->type == &USB_XHCI &&
        (endpoint->rxBuffer || (timeoutMs > 0 && timeoutMs < 1000 && length <= XHCI_RX_SIZE)))
        return xhci_receiveBulk(device, endpoint, buffer, length, timeoutMs ? timeoutMs : 5000);

    usb_transfer_t transfer;
    memset(&transfer, 0, sizeof(transfer));
    usb_constructTransfer(device, &transfer, USB_BULK, endpoint);
    transfer.timeoutMs = (uint16_t)timeoutMs;
    usb_inTransaction(&transfer, false, buffer, length);
    usb_scheduleTransfer(&transfer);
    usb_waitForTransfer(&transfer);
    int result = transfer.success ? (int)transfer.actualLength : -1;
    usb_destructTransfer(&transfer);
    return result;
}

/**
 *  전송 없애기 (메모리와 잠금 풀기)
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_destructTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_destructTransfer()
 *  호출하는 곳 : usb_bulkIn(), SendData(), dk_uhci_bulk_in(), dk_JgUsbBulk(), usb_destroyHID(), usb_sendSCSICommand(), usb_sendSCSICommand_out(), usb_controlIn() 외 7곳
 *  호출하는 함수 : usb_removeInterruptTransfer(), xhci_destructTransfer(), ehci_destructTransfer(), ohci_destructTransfer(), uhci_destructTransfer(), printf(), list_destruct(), usb_unlock()
 */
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
        printf("\nusb_destructTransfer - Unknown port type: Xfer: %X, dev: %X, port: %X, type: %X",
            transfer, transfer->device, transfer->device->port, transfer->device->port->type);

    list_destruct(&transfer->transactions);

    if (transfer->type != USB_INTERRUPT)
        usb_unlock(&transfer->endpoint->lock);
}

/**
 *  컨트롤러의 포트에 꽂힌 장치 준비하기
 *
 *  입력   : hc (hc_t*) - USB 컨트롤러
 *           portNumber (uint8_t) - 포트 번호 (0부터)
 *           speed (usb_speed_t) - 장치의 속도
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice()
 *  호출하는 곳 : ehci_detectDevice(), ohci_attachSequence(), uhci_portCheck(), xhci_detectDevice()
 *  호출하는 함수 : printf(), hc_getPort(), usb_createDevice(), usb_setupDevice()
 */
void hc_setupUSBDevice(hc_t* hc, uint8_t portNumber, usb_speed_t speed)
{
    printf("\nhc_setupUSBDevice, portNumber: %d, usb speed: %d\n", portNumber, speed);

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

/**
 *  허브에 꽂힌 장치 준비하기
 *
 *  입력   : hc (hc_t*) - USB 컨트롤러
 *           portNumber (uint8_t) - 포트 번호 (0부터)
 *           speed (usb_speed_t) - 장치의 속도
 *           parentHub (usb_device_t*) - 허브
 *           hubPort (uint8_t) - 허브의 포트 번호 (1부터)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_setupHubChildDevice()
 *  호출하는 곳 : usb_setupHub(), usb_hubWatchdog()
 *  호출하는 함수 : hc_getPort(), usb_createDevice(), xhci_setupHubChildDevice(), hc_detachHubChildDevice(), usb_setupDevice()
 */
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

/**
 *  허브에서 뽑힌 장치 정리하기
 *
 *  입력   : hc (hc_t*) - USB 컨트롤러
 *           portNumber (uint8_t) - 포트 번호 (0부터)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_detachHubChildDevice()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → hc_detachHubChildDevice()
 *  호출하는 곳 : hc_setupHubChildDevice(), ehci_portCheck(), ehci_detectDevice(), ehci_pollDisk(), ohci_attachSequence(), ohci_portCheck(), ohci_pollDisk(), uhci_portCheck() 외 3곳
 *  호출하는 함수 : hc_getPort(), usb_quiesceDevice(), usb_destroyHub(), xhci_destroyHubChildDevice(), usb_destroyDevice()
 */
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

/**
 *  엔드포인트의 정보가 바뀌었음을 컨트롤러에 알리기 (xHCI만)
 *
 *  입력   : port (hc_port_t*) - 포트
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_getConfigDescriptor() → hc_updateEndpointInformation()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_getConfigDescriptor() → hc_updateEndpointInformation()
 *  호출하는 곳 : usb_getConfigDescriptor(), analyzeDeviceDescriptor()
 *  호출하는 함수 : xhci_updateEndpointInformation()
 */
void hc_updateEndpointInformation(hc_port_t* port)
{
    if (port->port.type == &USB_XHCI)
    {
        xhci_updateEndpointInformation(port);
    }
}

/**
 *  포트 구조체 채우기
 *
 *  입력   : hc (hc_t*) - USB 컨트롤러
 *           num (uint8_t) - 포트 번호 (0부터)
 *           type (const portType_t*) - 포트의 종류
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → xhci_install() → hc_constructRootPorts() → hc_constructPort()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_start() → ohci_setupHC() → hc_constructRootPorts() → hc_constructPort()
 *  호출하는 곳 : hc_constructRootPorts(), hc_addPort()
 *  호출하는 함수 : hc_getPort(), sprintf(), printf(), deviceManager_attachPort()
 */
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
        sprintf(port->port.name, "xHCI-Port %d", num + 1);
    }
    else if (type == &USB_EHCI)
    {
        sprintf(port->port.name, "EHCI-Port %d", num + 1);
    }
    else if (type == &USB_OHCI)
    {
        sprintf(port->port.name, "OHCI-Port %d", num + 1);
    }
    else if (type == &USB_UHCI)
    {
        sprintf(port->port.name, "UHCI-Port %d", num + 1);
    }
    else
    {
        printf("\nhc_constructPort - Unknown port type");
    }

    deviceManager_attachPort(&port->port);
}

/**
 *  컨트롤러에 있는 포트들의 구조체 만들기
 *
 *  입력   : hc (hc_t*) - USB 컨트롤러
 *           rootPortCount (uint8_t) - 포트 수
 *           type (const portType_t*) - 포트의 종류
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → xhci_install() → hc_constructRootPorts()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_start() → ohci_setupHC() → hc_constructRootPorts()
 *  호출하는 곳 : ehci_install(), ohci_setupHC(), uhci_resetHC(), xhci_install()
 *  호출하는 함수 : array_resize_(), printf(), array_construct(), AllocateMemory(), hc_constructPort()
 */
void hc_constructRootPorts(hc_t* hc, uint8_t rootPortCount, const portType_t* type)
{
	printf("hc rootpoRtCount %d\n",rootPortCount);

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

/**
 *  빈 포트 번호 얻기 (허브의 포트용)
 *
 *  입력   : hc (hc_t*) - USB 컨트롤러
 *           data (hc_port_t*) - 포트
 *  반환   : uint8_t - 포트 번호
 *  콜스택 : 부트로더 → START → Main() → … → usb_setupDevice() → usb_setupHub() → hc_addHubPort() → hc_addPort() → hc_aquirePort()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → … → usb_setupDevice() → usb_setupHub() → hc_addHubPort() → hc_addPort() → hc_aquirePort()
 *  호출하는 곳 : hc_addPort()
 *  호출하는 함수 : array_resize_()
 */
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

/**
 *  포트 하나 더하기
 *
 *  입력   : usbDevice (usb_device_t*) - 허브 장치
 *  반환   : uint8_t - 새 포트 번호
 *  콜스택 : 부트로더 → START → Main() → … → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupHub() → hc_addHubPort() → hc_addPort()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupHub() → hc_addHubPort() → hc_addPort()
 *  호출하는 곳 : hc_addHubPort()
 *  호출하는 함수 : AllocateMemory(), hc_aquirePort(), hc_constructPort(), printf()
 */
uint8_t hc_addPort(usb_device_t* usbDevice)
{
    hc_t* hc = ((hc_port_t*)usbDevice->port->data)->hc;
    hc_port_t* port = AllocateMemory(sizeof(hc_port_t));
    uint8_t num = hc_aquirePort(hc, port);
    hc_constructPort(hc, num, usbDevice->port->type);

  #ifdef _USB_FUNCTION_DIAGNOSIS_
    printf("\nhc_addPort: %u", num+1);
  #endif

    return num;
}

/**
 *  허브의 포트 더하기
 *
 *  입력   : usbDevice (usb_device_t*) - 허브 장치
 *           hubPort (uint8_t) - 허브의 포트 번호 (1부터)
 *  반환   : uint8_t - 새 포트 번호
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupHub() → hc_addHubPort()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupHub() → hc_addHubPort()
 *  호출하는 곳 : usb_setupHub()
 *  호출하는 함수 : hc_addPort(), hc_getPort()
 */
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

/**
 *  포트 번호로 포트 얻기
 *
 *  입력   : hc (hc_t*) - USB 컨트롤러
 *           num (uint8_t) - 포트 번호 (0부터)
 *  반환   : hc_port_t* - 포트, 없으면 0
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_getPort()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → hc_getPort()
 *  호출하는 곳 : hc_setupUSBDevice(), hc_setupHubChildDevice(), hc_detachHubChildDevice(), hc_constructPort(), hc_addHubPort(), hc_destroyPort(), ehci_pollDisk(), ohci_pollDisk() 외 4곳
 */
hc_port_t* hc_getPort(hc_t* hc, uint8_t num)
{
    if (num < hc->ports.size)
        return hc->ports.data[num];

    return 0;
}

/**
 *  포트 없애기
 *
 *  입력   : hc (hc_t*) - USB 컨트롤러
 *           num (uint8_t) - 포트 번호 (0부터)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_detachHubChildDevice() → usb_destroyHub() → hc_destroyPort()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → hc_detachHubChildDevice() → usb_destroyHub() → hc_destroyPort()
 *  호출하는 곳 : usb_destroyHub()
 *  호출하는 함수 : printf(), hc_getPort(), usb_destroyDevice(), deviceManager_destructPort(), FreeMemory()
 */
void hc_destroyPort(hc_t* hc, uint8_t num)
{
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    printf("\nhc_destroyPort: %u", num+1);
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
