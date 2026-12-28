/**
 *  파일 : USB/usb_hc.h
 *
 *  전체 기능 : USB 컨트롤러 중간 층의 구조체와 함수 선언
 */
#ifndef USB_HC_H
#define USB_HC_H

#include "usb.h"
#include "../PCI.h"
#include "array.h"
#include "../Types.h"
#include "devicemanager.h"

#define UHCI    0x00
#define OHCI    0x10
#define EHCI    0x20
#define XHCI    0x30
#define NO_HCI  0x80
#define ANY_HCI 0xFE


struct hc;

typedef struct
{
    port_t        port;
    struct hc*    hc;
    usb_device_t* device;
    void*         data;
    usb_device_t* parentHub;
    uint8_t       hubPort;   // 1-based port index on parentHub (0 if root port)
    bool          connected;
    uint8_t       probeAttempts; // failed enumerations since the last connect (hub ports)
} hc_port_t;

typedef struct hc
{
    array(hc_port_t*) ports;
    uint8_t           rootPortCount; // number of rootports
} hc_t;


void usb_hc_install(pciDev_t* PCIdev);

void usb_constructTransfer(usb_device_t* usbDevice, usb_transfer_t* transfer, usb_transferType_t type, usb_endpoint_t* endpoint);
uint8_t usb_setupTransaction(usb_transfer_t* transfer, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t index, uint16_t length);
void usb_inTransaction(usb_transfer_t* transfer, bool controlHandshake, void* buffer, size_t length);
void usb_outTransaction(usb_transfer_t* transfer, bool controlHandshake, const void* buffer, size_t length);
void usb_scheduleTransfer(usb_transfer_t* transfer);
bool usb_pollTransfer(usb_transfer_t* transfer);
void usb_waitForTransfer(usb_transfer_t* transfer);
int  usb_bulkIn(usb_device_t* device, usb_endpoint_t* endpoint, void* buffer, uint32_t length, uint32_t timeoutMs); // bytes, 0: nothing arrived (xHCI), -1: failed; timeoutMs 0: default
void usb_destructTransfer(usb_transfer_t* transfer);

void hc_setupUSBDevice(hc_t* hc, uint8_t portNumber, usb_speed_t speed);
void hc_setupHubChildDevice(hc_t* hc, uint8_t portNumber, usb_speed_t speed, usb_device_t* parentHub, uint8_t hubPort);
void hc_detachHubChildDevice(hc_t* hc, uint8_t portNumber);
void hc_updateEndpointInformation(hc_port_t* port);
void hc_constructRootPorts(hc_t* hc, uint8_t rootPortCount, const portType_t* type);
uint8_t hc_addPort(usb_device_t* usbDevice);
uint8_t hc_addHubPort(usb_device_t* usbDevice, uint8_t hubPort);
hc_port_t* hc_getPort(hc_t* hc, uint8_t num);
void hc_destroyPort(hc_t* hc, uint8_t num);


#endif
