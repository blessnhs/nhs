/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss f�r die Verwendung dieses Sourcecodes siehe unten
*/
/**
 *  파일 : USB/usb.c
 *
 *  전체 기능 : USB의 공통 부분: 장치 정보 읽기, 주소 정하기, 드라이버 연결, 키보드 같은 장치의 주기적인 읽기
 *    장치를 꽂으면 usb_setupDevice()가 디스크립터를 읽고 종류에 맞는 드라이버(저장장치, 키보드/마우스, 소리, 카메라, 블루투스, 허브)를 부른다
 *    장치를 뽑을 때 다른 태스크가 쓰고 있을 수 있어, 쓰는 수(refs)를 세고 0이 된 뒤에 메모리를 푼다
 *    PrettyOS 프로젝트의 USB 코드를 바탕으로 한다 (라이선스는 파일 끝에 있다)
 *
 *  이 파일을 쓰는 곳 : USB/xhci.c, USB/ehciQHqTD.c, USB/ohci.c, USB/uhci.c, USB/usb_hub.c, STORAGE/usb_msd.c, WIN32/Win32API.c, USB/ehci.c, USB/usb_hc.c, USB/usb_video.c 외 7곳
 */

#include "usb.h"
#include "usb_hc.h"
#include "usb_hub.h"
#include "xhci.h"
#include "usb_audio.h"
#include "usb_video.h"
#include "../DynamicMemory.h"
#include "../STORAGE/usb_msd.h"
#include "../Task.h"
#include "../FAT32/fat_access.h"
#include "../Utility.h"
#include "../Synchronization.h"
#include "../MultiProcessor.h"
#include "../DebugLog.h"
#include "../Bluetooth.h"
#include "../PIT.h"
#include "devicemanager.h"

list_t usb_interruptTransfers = list_init();

static usb_device_t* gs_usbRegisteredDevices[USB_MAX_REGISTERED_DEVICES];
static int gs_usbNextSlot = 0;
static MUTEX_CREATE(gs_usbRegistryLock);   // registry, gone, refs
static MUTEX_CREATE(gs_usbInterruptLock);  // usb_interruptTransfers

/**
 *  잠시 기다리기
 *
 *  기능   : 인터럽트가 켜져 있으면 다른 태스크에 CPU를 넘기고, 꺼져 있으면(부팅 초기) PIT를 직접 읽으며 기다린다
 *  입력   : ms (uint32_t) - 밀리초
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → usb_delayMs()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → ohci_setupTransfer() → usb_delayMs()
 *  호출하는 곳 : usb_setupDevice(), testDeviceReady(), usb_recoverMSD(), ehci_resetHC(), ehci_deactivateLegacySupport(), ehci_enablePorts(), ehci_resetPort(), ehci_checkPortLineStatus() 외 27곳
 *  호출하는 함수 : Sleep(), WaitUsingDirectPIT()
 */
void usb_delayMs(uint32_t ms)
{
    QWORD rflags;
    __asm__ volatile("pushfq\n\tpop %0" : "=r"(rflags));
    // [비트] 비트 9(IF): 인터럽트가 켜져 있는가
    if (rflags & 0x200)
    {
        Sleep(ms);
        return;
    }
    // Interrupts are off: the tick does not advance, so busy-wait.
    while (ms-- > 0)
        WaitUsingDirectPIT(MSTOCOUNT(1));
}

/**
 *  등록 번호로 장치를 잡기 (쓰는 동안 사라지지 않게)
 *
 *  입력   : slot (int) - 등록 번호
 *  반환   : usb_device_t* - 장치, 없거나 뽑혔으면 0. 다 쓰면 usb_releaseDevice를 불러야 한다
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbEnumDevices() → usb_acquireDevice()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbGetDevice() → DriverManager_AcquireUsb() → usb_acquireDevice()
 *  호출하는 곳 : DriverManager_AcquireUsb(), dm_poll_usb(), jg_enum_devices(), w32_JG_UsbEnumDevices(), w32_JG_UsbGetEndpoints(), w32_JG_UsbControlTransfer(), w32_JG_UsbBulkTransfer()
 *  호출하는 함수 : Lock(), Unlock()
 */
usb_device_t* usb_acquireDevice(int slot)
{
    if (slot < 0 || slot >= USB_MAX_REGISTERED_DEVICES)
        return 0;
    Lock(&gs_usbRegistryLock);
    usb_device_t* device = gs_usbRegisteredDevices[slot];
    if (device && device->ready && !device->gone)
        device->refs++;
    else
        device = 0;
    Unlock(&gs_usbRegistryLock);
    return device;
}

/**
 *  이미 아는 장치를 잡기 (쓰는 동안 사라지지 않게)
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *  반환   : bool - 아직 꽂혀 있으면 true
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → usb_acquireDevicePtr()
 *           또는 Win32 앱 → [gs_vDSBufVtbl] dsb_Play() → USB_Audio_PlayPCM() → usb_acquireDevicePtr()
 *  호출하는 곳 : Bluetooth_Attach(), Bluetooth_Task(), usb_hidLedWorker(), usb_readSectors(), usb_writeSectors(), USB_Audio_PlayPCM(), video_acquire()
 *  호출하는 함수 : Lock(), Unlock()
 */
bool usb_acquireDevicePtr(usb_device_t* device)
{
    bool found = false;
    if (!device)
        return false;
    Lock(&gs_usbRegistryLock);
    for (int i = 0; i < USB_MAX_REGISTERED_DEVICES; i++)
    {
        // Compare only: the pointer may be stale and must not be dereferenced before a match.
        if (gs_usbRegisteredDevices[i] == device)
        {
            if (!device->gone)
            {
                device->refs++;
                found = true;
            }
            break;
        }
    }
    Unlock(&gs_usbRegistryLock);
    return found;
}

/**
 *  잡은 장치 놓기
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbEnumDevices() → usb_releaseDevice()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbGetDevice() → usb_releaseDevice()
 *  호출하는 곳 : Bluetooth_Attach(), Bluetooth_Task(), dk_JgUsbGetDevice(), dk_JgUsbGetEndpoint(), dk_JgUsbControl(), dk_JgUsbBulk(), DriverManager_AcquireUsb(), dm_poll_usb() 외 12곳
 *  호출하는 함수 : Lock(), Unlock()
 */
void usb_releaseDevice(usb_device_t* device)
{
    if (!device)
        return;
    Lock(&gs_usbRegistryLock);
    if (device->refs > 0)
        device->refs--;
    Unlock(&gs_usbRegistryLock);
}

/**
 *  장치를 뽑힌 것으로 표시하고 쓰는 태스크가 없어질 때까지 기다리기
 *
 *  기능   : 6초까지 기다린다
 *  입력   : device (usb_device_t*) - USB 장치
 *  반환   : bool - 아무도 쓰지 않으면 true. false면 장치의 메모리를 풀면 안 된다
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_detachHubChildDevice() → usb_quiesceDevice()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → hc_detachHubChildDevice() → usb_quiesceDevice()
 *  호출하는 곳 : usb_destroyDevice(), hc_detachHubChildDevice(), xhci_detachRootDevice()
 *  호출하는 함수 : Lock(), Unlock(), GetTickCount(), DebugLog_Write(), Sleep()
 */
bool usb_quiesceDevice(usb_device_t* device)
{
    if (!device)
        return true;

    Lock(&gs_usbRegistryLock);
    device->gone = true;
    for (int i = 0; i < USB_MAX_REGISTERED_DEVICES; i++)
    {
        if (gs_usbRegisteredDevices[i] == device)
            gs_usbRegisteredDevices[i] = 0;
    }
    Unlock(&gs_usbRegistryLock);

    // Wait for a poll pass that may have started before "gone" was set.
    Lock(&gs_usbInterruptLock);
    Unlock(&gs_usbInterruptLock);

    // Running transfers of every controller type abort on "gone".
    QWORD start = GetTickCount();
    while (__atomic_load_n(&device->refs, __ATOMIC_ACQUIRE) > 0)
    {
        if (GetTickCount() - start >= 6000)
        {
            DebugLog_Write("USB", "QUIESCE_BUSY vid=0x%X pid=0x%X refs=%u",
                           device->vendor, device->product, (unsigned)device->refs);
            return false;
        }
        Sleep(1);
    }
    return true;
}

/**
 *  주기적으로 읽는 목록에서 전송 빼기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_destructTransfer() → usb_removeInterruptTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_destructTransfer() → usb_removeInterruptTransfer()
 *  호출하는 곳 : usb_destructTransfer()
 *  호출하는 함수 : Lock(), list_delete(), list_find(), Unlock()
 */
void usb_removeInterruptTransfer(usb_transfer_t* transfer)
{
    Lock(&gs_usbInterruptLock);
    list_delete(&usb_interruptTransfers, list_find(&usb_interruptTransfers, transfer));
    Unlock(&gs_usbInterruptLock);
}

/**
 *  연결된 장치 목록
 *
 *  입력   : maxCount (int) - outBuf의 크기
 *  출력   : outBuf (usb_device_t**) - 장치들
 *  반환   : int - 넣은 장치 수
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
int usb_getRegisteredDevices(usb_device_t** outBuf, int maxCount)
{
    if (!outBuf || maxCount <= 0) return 0;
    int n = 0;
    for (int i = 0; i < USB_MAX_REGISTERED_DEVICES && n < maxCount; i++)
    {
        if (gs_usbRegisteredDevices[i] != 0)
            outBuf[n++] = gs_usbRegisteredDevices[i];
    }
    return n;
}


static void analyzeDeviceDescriptor(const struct usb_deviceDescriptor* d, usb_device_t* usbDev);
static void showDevice(const usb_device_t* usbDev, bool first);
static void showConfigurationDescriptor(const struct usb_configurationDescriptor* d);
static void showInterfaceAssociationDescriptor(const struct usb_interfaceAssociationDescriptor* d);
static void showInterfaceDescriptor(const struct usb_interfaceDescriptor* d);
static void showEndpointDescriptor(const struct usb_endpointDescriptor* d);
static void showStringDescriptor(const struct usb_stringDescriptor* d);
static void showUnicodeStringDescriptor(const struct usb_stringDescriptorUnicode* d, usb_device_t* device, uint32_t stringIndex);

/**
 *  장치 구조체 만들기 (0번 엔드포인트 포함)
 *
 *  입력   : port (port_t*) - 꽂힌 포트
 *           speed (usb_speed_t) - 속도
 *  반환   : usb_device_t* - 새 장치
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_createDevice()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_createDevice()
 *  호출하는 곳 : hc_setupUSBDevice(), hc_setupHubChildDevice()
 *  호출하는 함수 : AllocateMemory(), memset(), list_construct(), list_alloc_elem(), list_append_elem(), Lock(), Unlock()
 */
usb_device_t* usb_createDevice(port_t* port, usb_speed_t speed)
{
    usb_device_t* device = AllocateMemory(sizeof(usb_device_t));
    memset(device, 0, sizeof(usb_device_t));
    device->port = port;
    device->speed = speed;
    list_construct(&device->interfaces);
    list_construct(&device->endpoints);
    element* ep0_elem = list_alloc_elem(sizeof(usb_endpoint_t), "usb_endpoint 0");
    usb_endpoint_t* ep0 = ep0_elem->data;
    ep0->interface = 0;
    ep0->address = 0;
    switch (speed)
    {
        case USB_LOWSPEED: case USB_FULLSPEED:
            ep0->mps = 8; // fullspeed can have MPS between 8 and 64 - we will find out later, start with 8
            break;
        case USB_HIGHSPEED:
            ep0->mps = 64;
            break;
        case USB_SUPERSPEED:
            ep0->mps = 512;
            break;
    }
    ep0->dir = EP_BIDIR;
    ep0->type = EP_CONTROL;
    ep0->toggle = false;
    ep0->interval = 0;
    list_append_elem(&device->endpoints, ep0_elem);
    memset(device->serialNumber, 0, 13);
    // Slots are handed out round-robin: applications keep the slot number as devIndex, and
    // a replugged device must not silently take over the index of the unplugged one.
    Lock(&gs_usbRegistryLock);
    for (int n = 0; n < USB_MAX_REGISTERED_DEVICES; n++)
    {
        int slot = (gs_usbNextSlot + n) % USB_MAX_REGISTERED_DEVICES;
        if (gs_usbRegisteredDevices[slot] == 0)
        {
            gs_usbRegisteredDevices[slot] = device;
            gs_usbNextSlot = (slot + 1) % USB_MAX_REGISTERED_DEVICES;
            break;
        }
    }
    Unlock(&gs_usbRegistryLock);
    return (device);
}

/**
 *  장치 없애기 (드라이버 정리, 메모리 풀기)
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_detachHubChildDevice() → usb_destroyDevice()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → hc_detachHubChildDevice() → usb_destroyDevice()
 *  호출하는 곳 : hc_detachHubChildDevice(), hc_destroyPort(), xhci_detachRootDevice()
 *  호출하는 함수 : usb_quiesceDevice(), usb_destroyHub(), usb_destroyMSD(), usb_destroyHID(), usb_destroyAudio(), usb_destroyVideo(), FreeMemory(), list_destruct()
 */
void usb_destroyDevice(usb_device_t* device)
{
    if (!device)
        return;

    bool idle = usb_quiesceDevice(device);

    if (device->usbClass == 0x09) // Hub
        usb_destroyHub(device);

    element *el;
    for (el = device->interfaces.head; el; el = el->next)
    {
        usb_interface_t* interface = el->data;
        if (interface->descriptor.interfaceClass == 0x08 && (interface->descriptor.interfaceSubclass == 0x06 || // MSD (SCSI transparent command set)
                                                             interface->descriptor.interfaceSubclass == 0x04))  // UFI (usb-Floppy)
            usb_destroyMSD(interface);
        else if (interface->descriptor.interfaceClass == 0x03) // HID
            usb_destroyHID(interface);
        else if (interface->descriptor.interfaceClass == 0x01) // Audio (UAC)
            usb_destroyAudio(interface);
        else if (interface->descriptor.interfaceClass == 0x0E) // Video (UVC)
            usb_destroyVideo(interface);
    }
    if (!idle)
        return; // still referenced: leak the device rather than free it under a running task
    if (device->totalConfigDescriptor)
    {
        FreeMemory(device->totalConfigDescriptor);
        device->totalConfigDescriptor = 0;
        device->totalConfigDescriptorSize = 0;
    }
    for (el = device->endpoints.head; el; el = el->next)
    {
        usb_endpoint_t* ep = el->data;
        if (ep->rxAlloc) // the controller no longer uses the slot
            FreeMemory(ep->rxAlloc);
    }
    list_destruct(&device->interfaces);
    list_destruct(&device->endpoints);
    FreeMemory(device);
}

static volatile DWORD gs_usbDescriptorsRead;
static volatile DWORD gs_usbConfigurationsRead;
static volatile DWORD gs_usbHIDInterfaces;
static volatile DWORD gs_usbReports;

/**
 *  입력 장치가 어디까지 준비됐는지 세어 둔 값
 *
 *  기능   : 부팅 화면의 진단 표시가 쓴다
 *  입력   : 없음
 *  출력   : values (DWORD*) - 읽은 장치 디스크립터 수, 구성 디스크립터 수, 키보드/마우스 인터페이스 수, 받은 입력 수
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
void usb_read_input_diagnostics(DWORD* values)
{
    values[0] = gs_usbDescriptorsRead;
    values[1] = gs_usbConfigurationsRead;
    values[2] = gs_usbHIDInterfaces;
    values[3] = gs_usbReports;
}

/**
 *  새로 꽂힌 장치 준비하기
 *
 *  기능   : 주소를 정하고 디스크립터를 읽은 뒤, 인터페이스의 종류에 맞는 드라이버를 부른다
 *           USB 3 장치는 주소를 먼저 정한다. 다른 장치도 다시 시도할 때 두 번에 한 번은 주소를 먼저 정한다
 *  입력   : device (usb_device_t*) - USB 장치
 *           address (uint8_t) - 정할 주소
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice()
 *  호출하는 곳 : hc_setupUSBDevice(), hc_setupHubChildDevice()
 *  호출하는 함수 : usb_setDeviceAddress(), printf(), usb_delayMs(), usb_getDeviceDescriptor(), usb_getConfigDescriptor(), usb_setConfiguration(), usb_getUnicodeStringDescriptor(), usb_getConfiguration(), usb_setupHub(), usb_setupMSD() 외 9개
 */
void usb_setupDevice(usb_device_t* device, uint8_t address)
{

    device->num = 0; // device number has to be set to 0
    device->hub = 0;
    device->totalConfigDescriptor = 0;
    bool success = false;


    // SuperSpeed devices get their address first; many do not answer a request before that.
    bool addressFirst = false;
    if (device->port->type == &USB_XHCI)
    {
        // Every second attempt does it for the others, too: some keyboards only work one way round.
        const hc_port_t* port = (const hc_port_t*)device->port->data;
        unsigned portNr = (unsigned)(size_t)port->data;
        unsigned attempt = (!port->parentHub && portNr > 0 && portNr <= MAX_HC_PORTS)
                         ? ((const xhci_t*)port->hc)->portProbeAttempts[portNr - 1] : 0;
        addressFirst = device->speed == USB_SUPERSPEED || (attempt > 0 && attempt % 2 == 0);
    }
    if (addressFirst)
    {
        device->num = usb_setDeviceAddress(device, address);
        if (device->num == 0)
        {
            printf("\nSet Address failed!");
            return;
        }
        usb_delayMs(10);
    }

    bool startWith8 = (device->speed == USB_FULLSPEED || device->speed == USB_LOWSPEED); // Start with 8 bytes, since MPS is unknown
    success = usb_getDeviceDescriptor(device, startWith8?8:18, true);
    if (!success)
    {
        usb_delayMs(50);
        success = usb_getDeviceDescriptor(device, startWith8?8:18, true);
    }
    if (!success)
    {
        printf("\nGet Device Descriptor failed!");
        return;
    }
  
    gs_usbDescriptorsRead++;
    if (!addressFirst)
        device->num = usb_setDeviceAddress(device, address);
    if (device->num == 0 && device->port->type == &USB_XHCI)
    {
        printf("\nSet Address failed!"); // every further request would only run into its timeout
        return;
    }
    usb_delayMs(10); // USB 2.0 9.2.6.3: the device needs time to accept its new address

    if (startWith8)
        usb_getDeviceDescriptor(device, 18, false); // Get all 18 bytes

 #ifdef _USB_DIAGNOSIS_
    printf("\ndevice address: %u", device->num);
 #endif

    success = usb_getConfigDescriptor(device);
    if (!success)
    {
        usb_delayMs(50);
        success = usb_getConfigDescriptor(device);
    }

    if (!success)
    {
        printf("\nConfigDescriptor could not be read! Setup Device interrupted!");
        return;
    }

    gs_usbConfigurationsRead++;
    // set first configuration; its number is usually, but not always, 1
    usb_setConfiguration(device, ((struct usb_configurationDescriptor*)device->totalConfigDescriptor)->configurationValue);
    if (device->productStringID)
        usb_getUnicodeStringDescriptor(device, device->productStringID); // fetch product name string

  #ifdef _USB_DIAGNOSIS_
    printf("\nconfiguration: %u", usb_getConfiguration(device)); // check configuration
  #endif

    if (device->usbClass == 0x09) // Hub
        usb_setupHub(device);
    else
    {
        bool foundSomething = false;
        element* el;
        for (el = device->interfaces.head; el; el = el->next)
        {
            usb_interface_t* interface = el->data;
            if (interface->descriptor.interfaceClass == 0x08 && (interface->descriptor.interfaceSubclass == 0x06 || // MSD (SCSI transparent command set)
                                                                 interface->descriptor.interfaceSubclass == 0x04))  // UFI (usb-Floppy)
            {
                foundSomething = true;
                // Alternate settings are other protocols (UASP) for the same disk
                if (interface->descriptor.alternateSetting != 0)
                    continue;
                usb_setupMSD(interface);

                fl_init();
                fl_attach_media(usb_diskio_read,usb_diskio_write);

            }
            else if (interface->descriptor.interfaceClass == 0x03) // HID
            {
                foundSomething = true;
                gs_usbHIDInterfaces++;
                usb_setupHID(interface);
            }
            else if (interface->descriptor.interfaceClass == 0x01) // Audio (UAC)
            {
                foundSomething = true;
                if (interface->descriptor.alternateSetting == 0)
                    usb_setupAudio(interface);
            }
            else if (interface->descriptor.interfaceClass == 0x0E) // Video (UVC)
            {
                foundSomething = true;
                if (interface->descriptor.alternateSetting == 0)
                    usb_setupVideo(interface);
            }
            else if (interface->descriptor.interfaceClass == 0xE0) // Wireless controller: Bluetooth
            {
                foundSomething = true;
                Bluetooth_Attach(interface);
            }
        }
        if (!foundSomething)
        {
            printf("\nUnsupported device type!");
        }
    }

    if (device->totalConfigDescriptor)
    {
        FreeMemory(device->totalConfigDescriptor);
        device->totalConfigDescriptor = 0;
        device->totalConfigDescriptorSize = 0;
    }
    device->ready = true;
}

/**
 *  제어 전송으로 데이터 받기 (SETUP → 받기 → 확인)
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *           type (uint8_t) - 요청 종류 (비트 7 = 방향, 6~5 = 표준/클래스/제조사, 4~0 = 대상)
 *           req (uint8_t) - 요청 번호
 *           hiVal (uint8_t) - wValue의 위 바이트
 *           loVal (uint8_t) - wValue의 아래 바이트
 *           index (uint16_t) - wIndex
 *           length (uint16_t) - 데이터의 바이트 수
 *  출력   : buffer (void*) - 받은 데이터
 *  반환   : bool - 성공하면 true
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbControl() → usb_controlIn()
 *  호출하는 곳 : usb_getDeviceDescriptor(), usb_getConfigDescriptor(), usb_getStringDescriptor(), usb_getUnicodeStringDescriptor(), usb_getConfiguration(), usb_getInterface(), usb_getStatus(), dk_JgUsbControl() 외 8곳
 *  호출하는 함수 : usb_constructTransfer(), usb_setupTransaction(), usb_inTransaction(), usb_outTransaction(), usb_scheduleTransfer(), usb_waitForTransfer(), usb_destructTransfer()
 */
bool usb_controlIn(usb_device_t* device, void* buffer, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t index, uint16_t length)
{
    usb_transfer_t transfer;

    usb_constructTransfer(device, &transfer, USB_CONTROL, device->endpoints.head->data);
    usb_setupTransaction(&transfer, type, req, hiVal, loVal, index, length);
    usb_inTransaction(&transfer, false, buffer, length);
    usb_outTransaction(&transfer, true, 0, 0);
    usb_scheduleTransfer(&transfer);
    usb_waitForTransfer(&transfer);
    usb_destructTransfer(&transfer);

    return transfer.success;
}

/**
 *  제어 전송으로 데이터 보내기 (SETUP → 보내기 → 확인)
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *           buffer (const void*) - 보낼 데이터
 *           type (uint8_t) - 요청 종류 (비트 7 = 방향, 6~5 = 표준/클래스/제조사, 4~0 = 대상)
 *           req (uint8_t) - 요청 번호
 *           hiVal (uint8_t) - wValue의 위 바이트
 *           loVal (uint8_t) - wValue의 아래 바이트
 *           index (uint16_t) - wIndex
 *           length (uint16_t) - 데이터의 바이트 수
 *  반환   : bool - 성공하면 true
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlOut()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbControl() → usb_controlOut()
 *  호출하는 곳 : SendCommand(), dk_JgUsbControl(), usb_hidSendLeds(), usb_sendSCSICommand(), usb_sendSCSICommand_out(), audio_configure_device(), usb_setHubDescriptor(), video_start_stream(), w32_JG_UsbControlTransfer()
 *  호출하는 함수 : usb_constructTransfer(), usb_setupTransaction(), usb_outTransaction(), usb_inTransaction(), usb_scheduleTransfer(), usb_waitForTransfer(), usb_destructTransfer()
 */
bool usb_controlOut(usb_device_t* device, const void* buffer, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t index, uint16_t length)
{
    usb_transfer_t transfer;
    usb_constructTransfer(device, &transfer, USB_CONTROL, device->endpoints.head->data);
    usb_setupTransaction(&transfer, type, req, hiVal, loVal, index, length);
    usb_outTransaction(&transfer, false, buffer, length);
    usb_inTransaction(&transfer, true, 0, 0);
    usb_scheduleTransfer(&transfer);
    usb_waitForTransfer(&transfer);
    usb_destructTransfer(&transfer);
    return transfer.success;
}

/**
 *  데이터 없는 제어 전송 (SETUP → 확인)
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *           type (uint8_t) - 요청 종류 (비트 7 = 방향, 6~5 = 표준/클래스/제조사, 4~0 = 대상)
 *           req (uint8_t) - 요청 번호
 *           hiVal (uint8_t) - wValue의 위 바이트
 *           loVal (uint8_t) - wValue의 아래 바이트
 *           index (uint16_t) - wIndex
 *  반환   : bool - 성공하면 true
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlSet()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbControl() → usb_controlSet()
 *  호출하는 곳 : usb_setConfiguration(), usb_setInterface(), usb_setFeatureHALT(), usb_clearFeatureHALT(), dk_JgUsbControl(), usb_setupHID(), usb_bulkReset(), usb_getHubDescriptor() 외 8곳
 *  호출하는 함수 : usb_constructTransfer(), usb_setupTransaction(), usb_inTransaction(), usb_scheduleTransfer(), usb_waitForTransfer(), usb_destructTransfer()
 */
bool usb_controlSet(usb_device_t* device, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t index)
{
    usb_transfer_t transfer;
    usb_constructTransfer(device, &transfer, USB_CONTROL, device->endpoints.head->data);
    usb_setupTransaction(&transfer, type, req, hiVal, loVal, index, 0);
    usb_inTransaction(&transfer, true, 0, 0);
    usb_scheduleTransfer(&transfer);
    usb_waitForTransfer(&transfer);
    usb_destructTransfer(&transfer);
    return transfer.success;
}

/**
 *  장치의 주소 정하기 (SET_ADDRESS)
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *           num (uint8_t) - 주소. xHCI에서는 컨트롤러가 주소를 정한다
 *  반환   : uint8_t - 정해진 주소, 실패하면 0
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_setDeviceAddress()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setDeviceAddress()
 *  호출하는 곳 : usb_setupDevice()
 *  호출하는 함수 : printf(), usb_constructTransfer(), usb_setupTransaction(), usb_inTransaction(), usb_scheduleTransfer(), usb_waitForTransfer(), usb_destructTransfer()
 */
uint8_t usb_setDeviceAddress(usb_device_t* device, uint8_t num)
{
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    textColor(LIGHT_CYAN);
    printf("\n\nUSB: SET_ADDRESS: %u", num);
    textColor(TEXT);
  #endif

    uint8_t new_address = num; // indicated port number

    usb_transfer_t transfer;
    usb_constructTransfer(device, &transfer, USB_CONTROL, device->endpoints.head->data);
    new_address = usb_setupTransaction(&transfer, 0x00, SET_ADDRESS, 0, new_address, 0, 0);
    usb_inTransaction(&transfer, true, 0, 0);
    usb_scheduleTransfer(&transfer);
    usb_waitForTransfer(&transfer);
    usb_destructTransfer(&transfer);

  #ifdef _USB_TRANSFER_DIAGNOSIS_
    printf("\nnew address: %u", new_address);
  #endif

    return new_address;
}

/**
 *  장치 디스크립터 읽기 (제조사, 제품, 종류)
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *           length (uint8_t) - 읽을 바이트 수 (처음에는 8, 다음에 18)
 *           first (bool) - 처음 읽는 것이면 true
 *  반환   : bool - 성공하면 true
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_getDeviceDescriptor()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_getDeviceDescriptor()
 *  호출하는 곳 : usb_setupDevice()
 *  호출하는 함수 : printf(), memset(), usb_controlIn(), analyzeDeviceDescriptor(), showDevice()
 */
bool usb_getDeviceDescriptor(usb_device_t* device, uint8_t length, bool first)
{
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    printf("\n\nUSB: GET_DESCRIPTOR Device");
  #endif

    struct usb_deviceDescriptor descriptor;
    memset(&descriptor, 0, sizeof(descriptor)); // the first request may only fetch 8 bytes

    bool success = usb_controlIn(device, &descriptor, 0x80, GET_DESCRIPTOR, 1, 0, 0, length);

    if (success)
    {
        analyzeDeviceDescriptor(&descriptor, device);
        showDevice(device, first);
    }


    return success;
}

/**
 *  구성 디스크립터를 읽어 인터페이스와 엔드포인트 목록 만들기
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *  반환   : bool - 성공하면 true
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_getConfigDescriptor()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_getConfigDescriptor()
 *  호출하는 곳 : usb_setupDevice()
 *  호출하는 함수 : printf(), usb_controlIn(), AllocateMemory(), memset(), memcpy(), showConfigurationDescriptor(), showInterfaceAssociationDescriptor(), showInterfaceDescriptor(), list_alloc_elem(), list_append_elem() 외 3개
 */
bool usb_getConfigDescriptor(usb_device_t* device)
{
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    printf("\n\nUSB: GET_DESCRIPTOR Config");
  #endif

    struct usb_configurationDescriptor cfgdesc;
    bool success = usb_controlIn(device, &cfgdesc, 0x80, GET_DESCRIPTOR, 2, 0, 0, sizeof(cfgdesc));

    if (!success)
        return false;

    // The device chooses this size (up to 64KB): do not put it on the kernel stack.
    const uint16_t bufferSize = cfgdesc.totalLength;
    if (bufferSize < sizeof(cfgdesc))
        return false;
    char* buffer = AllocateMemory(bufferSize);
    if (!buffer)
        return false;
    memset(buffer, 0, bufferSize);

    success = usb_controlIn(device, buffer, 0x80, GET_DESCRIPTOR, 2, 0, 0, bufferSize);

    if (success)
    {
        uint16_t configSize = min(bufferSize, *(uint16_t*)(buffer + 2));

      #ifdef _USB_TRANSFER_DIAGNOSIS_
        printf("\n---------------------------------------------------------------------\n");
        printf("\nconfig descriptor - total length: %u", configSize);
      #endif
        device->totalConfigDescriptor = AllocateMemory(configSize);
        device->totalConfigDescriptorSize = configSize;
        memcpy(device->totalConfigDescriptor, buffer, configSize);

      #ifdef _USB_TRANSFER_DIAGNOSIS_
        //memshow(buffer, configSize, false);
        printf("\n");
      #endif

        void* addr     = buffer;
        void* lastByte = addr + configSize; // totalLength (WORD)

        usb_interface_t* currentInterface = 0;
        usb_endpoint_t*  lastEndpoint     = 0;

        // Analyze descriptors
        while ((uintptr_t)addr + 2 <= (uintptr_t)lastByte)
        {
            uint8_t length  = *(uint8_t*)(addr+0);
            uint8_t type    = *(uint8_t*)(addr+1);
            if (length < 2 || (uintptr_t)addr + length > (uintptr_t)lastByte)
                break;

            if (length == 9 && type == CONFIGURATION) // CONFIGURATION descriptor
            {
                struct usb_configurationDescriptor* descriptor = addr;
                showConfigurationDescriptor(descriptor);
            }
            else if (length == 8 && type == 0x0B) // INTERFACE ASSOCIATION Descriptor
            {
                struct usb_interfaceAssociationDescriptor* descriptor = addr;
                showInterfaceAssociationDescriptor(descriptor);
            }
            else if (length == 9 && type == INTERFACE) // INTERFACE descriptor
            {
                struct usb_interfaceDescriptor* descriptor = addr;
                showInterfaceDescriptor(descriptor);

                element* elem = list_alloc_elem(sizeof(usb_interface_t), "usb_interface_t");
                usb_interface_t* interface = elem->data;
                memcpy(&interface->descriptor, descriptor, sizeof(struct usb_interfaceDescriptor));
                interface->device = device;
                interface->data   = 0;
                list_append_elem(&device->interfaces, elem);
                currentInterface = interface;
                lastEndpoint = 0;
            }
            else if (length >= 7 && type == ENDPOINT) // ENDPOINT descriptor (7B standard, 9B UAC 1.0)
            {
                struct usb_endpointDescriptor* descriptor = addr;
                showEndpointDescriptor(descriptor);

                element* elem = list_alloc_elem(sizeof(usb_endpoint_t), "usb_endpoint_t");
                usb_endpoint_t* ep = elem->data;

                // [비트] 비트 7이 1이면 받는(IN) 엔드포인트다
                if (descriptor->endpointAddress & 0x80)
                    ep->dir = EP_IN;
                else
                    ep->dir = EP_OUT;

                ep->interface = currentInterface;
                // [비트] 비트 3~0 = 엔드포인트 번호
                ep->address  = descriptor->endpointAddress & 0xF;
                ep->mps      = descriptor->maxPacketSize;
                ep->interval = descriptor->interval;
                ep->toggle   = false;
                // [비트] 비트 1~0 = 전송 종류 (0 제어, 1 등시, 2 벌크, 3 인터럽트)
                ep->type     = descriptor->attributes & 0x3;
                ep->maxBurst = 0;

              #ifdef _USB_TRANSFER_DIAGNOSIS_
                printf("\nep address: %u", ep->address);
              #endif

                list_append_elem(&device->endpoints, elem);
                lastEndpoint = ep;
            }
            else if (length >= 6 && type == 0x30 && lastEndpoint != 0) // SuperSpeed Endpoint Companion
            {
                lastEndpoint->maxBurst = *(uint8_t*)(addr + 2);
            }
            else
            {
              #ifdef _USB_TRANSFER_DIAGNOSIS_
                printf("\nUnknown part of ConfigDescriptor: length: %u type: %u\n", length, type);
                //waitForKeyStroke();
              #endif
            }
            addr += length;
        }//while

        hc_updateEndpointInformation(device->port->data); // We now have information about all EPs
    }//if

    FreeMemory(buffer);
    return success;
}

/**
 *  지원하는 언어 목록 읽기
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupMSD() → usb_getStringDescriptor()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupMSD() → usb_getStringDescriptor()
 *  호출하는 곳 : usb_setupMSD()
 *  호출하는 함수 : printf(), memset(), usb_controlIn(), showStringDescriptor()
 */
void usb_getStringDescriptor(usb_device_t* device)
{
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    textColor(LIGHT_CYAN);
    printf("\n\nUSB: GET_DESC string, dev: %X endpoint: 0 languageIDs", device);
    textColor(TEXT);
  #endif

    struct usb_stringDescriptor descriptor;
    memset(&descriptor, 0, sizeof(descriptor));
    usb_controlIn(device, &descriptor, 0x80, GET_DESCRIPTOR, 3, 0, 0, sizeof(descriptor));

  #ifdef _USB_TRANSFER_DIAGNOSIS_
    //memshow(&descriptor, sizeof(descriptor), false);
    printf('\n');
  #endif
    showStringDescriptor(&descriptor);
}

/**
 *  이름 문자열 읽기 (제조사, 제품, 일련번호)
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *           stringIndex (uint8_t) - 문자열 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_getUnicodeStringDescriptor()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_getUnicodeStringDescriptor()
 *  호출하는 곳 : usb_setupDevice(), usb_setupMSD()
 *  호출하는 함수 : printf(), memset(), usb_controlIn(), showUnicodeStringDescriptor()
 */
void usb_getUnicodeStringDescriptor(usb_device_t* device, uint8_t stringIndex)
{
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    textColor(LIGHT_CYAN);
    printf("\n\nUSB: GET_DESC unicode string, dev: %X endp.: 0 strIndex: %u", device, stringIndex);
    textColor(TEXT);
  #endif

    char buffer[64];
    memset(buffer, 0, sizeof(buffer));
    usb_controlIn(device, buffer, 0x80, GET_DESCRIPTOR, 3, stringIndex, 0x0409, 64);

  #ifdef _USB_TRANSFER_DIAGNOSIS_
    //memshow(buffer, 64, false);
    printf('\n');
  #endif

    showUnicodeStringDescriptor((struct usb_stringDescriptorUnicode*)buffer, device, stringIndex);
}

/**
 *  장치의 구성 고르기 (이때부터 장치가 동작한다)
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *           configuration (uint8_t) - 구성 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_setConfiguration()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setConfiguration()
 *  호출하는 곳 : usb_setupDevice()
 *  호출하는 함수 : printf(), usb_controlSet()
 */
void usb_setConfiguration(usb_device_t* device, uint8_t configuration)
{
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    textColor(LIGHT_CYAN);
    printf("\n\nUSB: SET_CONFIGURATION %u", configuration);
    textColor(TEXT);
  #endif

    usb_controlSet(device, 0x00, SET_CONFIGURATION, 0, configuration, 0);
}

/**
 *  지금 구성 번호 읽기
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *  반환   : uint8_t - 구성 번호
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_getConfiguration()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_getConfiguration()
 *  호출하는 곳 : usb_setupDevice()
 *  호출하는 함수 : printf(), usb_controlIn()
 */
uint8_t usb_getConfiguration(usb_device_t* device)
{
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    textColor(LIGHT_CYAN);
    printf("\n\nUSB: GET_CONFIGURATION");
    textColor(TEXT);
  #endif

    uint8_t configuration;
    usb_controlIn(device, &configuration, 0x80, GET_CONFIGURATION, 0, 0, 0, 1);
    return configuration;
}

/**
 *  인터페이스의 다른 설정 고르기 (소리, 영상의 전송 크기 등)
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *           alternateInterface (uint8_t) - 설정 번호
 *           interfaceID (uint16_t) - 인터페이스 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_StopStream() → usb_setInterface()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_StopStream() → usb_setInterface()
 *  호출하는 곳 : audio_configure_device(), video_start_stream(), USB_Video_StopStream()
 *  호출하는 함수 : printf(), usb_controlSet()
 */
void usb_setInterface(usb_device_t* device, uint8_t alternateInterface, uint16_t interfaceID)
{
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    textColor(LIGHT_CYAN);
    printf("\n\nUSB: SET_INTERFACE %u alternate Interface: %u", interfaceID, alternateInterface);
    textColor(TEXT);
  #endif

    usb_controlSet(device, 0x01, SET_INTERFACE, 0, alternateInterface, interfaceID);
}

/**
 *  인터페이스의 지금 설정 번호 읽기
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *           interfaceID (uint16_t) - 인터페이스 번호
 *  반환   : uint8_t - 설정 번호
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : printf(), usb_controlIn()
 */
uint8_t usb_getInterface(usb_device_t* device, uint16_t interfaceID)
{
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    textColor(LIGHT_CYAN);
    printf("\n\nUSB: GET_INTERFACE %u", interfaceID);
    textColor(TEXT);
  #endif

    uint8_t alternateInterface;
    usb_controlIn(device, &alternateInterface, 0x81, GET_INTERFACE, 0, 0, interfaceID, 1);
    return alternateInterface;
}

/**
 *  엔드포인트 멈추기
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *           endpoint (usb_endpoint_t*) - 엔드포인트
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : printf(), usb_controlSet()
 */
void usb_setFeatureHALT(usb_device_t* device, usb_endpoint_t* endpoint)
{
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    textColor(LIGHT_CYAN);
    printf("\n\nUSB: usbSetFeatureHALT, endpoint: %u", endpoint);
    textColor(TEXT);
  #endif

    usb_controlSet(device, 0x02, SET_FEATURE, 0, 0, endpoint->address);

  #ifdef _USB_TRANSFER_DIAGNOSIS_
    printf("\nset HALT at dev: %X endpoint: %u", device, endpoint);
  #endif
}

/**
 *  멈춘 엔드포인트 다시 쓰기
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *           endpoint (usb_endpoint_t*) - 엔드포인트
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → USB_MSD_Flush() → usb_sendSCSICommand() → usb_clearFeatureHALT()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] FormatHDD() → testMSD() → usb_sendSCSICommand() → usb_clearFeatureHALT()
 *  호출하는 곳 : usb_sendSCSICommand(), usb_sendSCSICommand_out(), usb_resetRecoveryMSD()
 *  호출하는 함수 : printf(), usb_controlSet(), xhci_resetEndpointToggle()
 */
void usb_clearFeatureHALT(usb_device_t* device, usb_endpoint_t* endpoint)
{
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    textColor(LIGHT_CYAN);
    printf("\n\nUSB: usbClearFeatureHALT, endpoint: %u", endpoint);
    textColor(TEXT);
  #endif

    // [비트] 받는 방향이면 주소의 비트 7을 1로 한다
    uint16_t epAddr = (uint16_t)(endpoint->address | ((endpoint->dir == EP_IN) ? 0x80U : 0U));
    if (usb_controlSet(device, 0x02, CLEAR_FEATURE, 0, 0, epAddr))
    {
        // The device starts again with DATA0, so the host has to do the same
        endpoint->toggle = false;
        if (device->port->type == &USB_XHCI)
            xhci_resetEndpointToggle(device, endpoint);
    }

  #ifdef _USB_DIAGNOSIS_
    printf("\nclear HALT at dev: %X endpoint: %u", device, endpoint);
  #endif
}

/**
 *  엔드포인트의 상태 읽기
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *           endpoint (usb_endpoint_t*) - 엔드포인트
 *  반환   : uint16_t - 상태 (비트 0 = 멈춤)
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : printf(), usb_controlIn()
 */
uint16_t usb_getStatus(usb_device_t* device, usb_endpoint_t* endpoint)
{
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    textColor(LIGHT_CYAN);
    printf("\n\nUSB: usbGetStatus at device: %X endp.: %u", device, endpoint);
    textColor(TEXT);
  #endif

    uint16_t status = 0;
    // [비트] 받는 방향이면 주소의 비트 7을 1로 한다
    uint16_t epAddr = (uint16_t)(endpoint->address | ((endpoint->dir == EP_IN) ? 0x80U : 0U));
    usb_controlIn(device, &status, 0x82, GET_STATUS, 0, 0, epAddr, 2); // device-to-host, standard, endpoint
    return status;
}

/**
 *  장치 디스크립터의 내용을 장치 구조체에 옮기기
 *
 *  입력   : d (const struct usb_deviceDescriptor*) - 디스크립터
 *           usbDev (usb_device_t*) - USB 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_getDeviceDescriptor() → analyzeDeviceDescriptor()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_getDeviceDescriptor() → analyzeDeviceDescriptor()
 *  호출하는 곳 : usb_getDeviceDescriptor()
 *  호출하는 함수 : hc_updateEndpointInformation()
 */
static void analyzeDeviceDescriptor(const struct usb_deviceDescriptor* d, usb_device_t* usbDev)
{
    usbDev->usbSpec              = d->bcdUSB;
    usbDev->usbClass             = d->deviceClass;
    usbDev->usbSubclass          = d->deviceSubclass;
    usbDev->usbProtocol          = d->deviceProtocol;
    usb_endpoint_t* ep0 = usbDev->endpoints.head->data;
    uint16_t rawMps = d->maxPacketSize;
    uint16_t ep0Mps = rawMps;
    if (d->bcdUSB >= 0x0300 && rawMps > 0 && rawMps <= 16)
        // [비트] USB 3은 최대 크기를 2의 지수로 적는다 (9 = 512)
        ep0Mps = (uint16_t)(1U << rawMps); // USB 3.0 stores bMaxPacketSize0 as log2(MPS) e.g. 9 -> 512
    else if (ep0Mps == 0)
        ep0Mps = 8;
    bool changedMPS = ep0->mps != ep0Mps;
    if (changedMPS)
    {
        ep0->mps = ep0Mps;
        hc_updateEndpointInformation(usbDev->port->data);
    }
    if (d->length > 8)
    {
        usbDev->vendor               = d->idVendor;
        usbDev->product              = d->idProduct;
        usbDev->releaseNumber        = d->bcdDevice;
        usbDev->manufacturerStringID = d->manufacturer;
        usbDev->productStringID      = d->product;
        usbDev->serNumberStringID    = d->serialNumber;
        usbDev->numConfigurations    = d->numConfigurations;
    }
}

/**
 *  장치 정보 출력
 *
 *  입력   : usbDev (const usb_device_t*) - USB 장치
 *           first (bool) - 처음 읽은 것이면 true
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_getDeviceDescriptor() → showDevice()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_getDeviceDescriptor() → showDevice()
 *  호출하는 곳 : usb_getDeviceDescriptor()
 *  호출하는 함수 : printf()
 */
static void showDevice(const usb_device_t* usbDev, bool first)
{
    if (usbDev->usbSpec == 0x0100 || usbDev->usbSpec == 0x0110 ||
        usbDev->usbSpec == 0x0200 || usbDev->usbSpec == 0x0201 || usbDev->usbSpec == 0x0210 || usbDev->usbSpec == 0x0213 ||
        usbDev->usbSpec == 0x0300 || usbDev->usbSpec == 0x0310 || usbDev->usbSpec == 0x0320)
    {
        if (first)
        {
            printf("\nUSB %d.%d\t", BYTE2(usbDev->usbSpec), BYTE1(usbDev->usbSpec)); // e.g. 0x0210 means 2.10
        }
    }
    else
    {
        printf("\nInvalid USB version %y.%y!", BYTE2(usbDev->usbSpec), BYTE1(usbDev->usbSpec));
        return;
    }

    if (first)
    {
        if (usbDev->usbClass == 0x09)
        {
            switch (usbDev->usbProtocol)
            {
            case 0:
                printf(" - Full speed USB hub");
                break;
            case 1:
                printf(" - Hi-speed USB hub with single TT");
                break;
            case 2:
                printf(" - Hi-speed USB hub with multiple TTs");
                break;
            }
        }

        usb_endpoint_t* ep0 = usbDev->endpoints.head->data;
        printf("\nendpoint 0 mps: %u bytes.", ep0->mps);
    }
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    printf("\nDevice: Class %d, subclass: %d, protocol %d.\n", usbDev->usbClass, usbDev->usbSubclass, usbDev->usbProtocol);
    printf("vendor:            %x\n",   usbDev->vendor);
    printf("product:           %x\t",   usbDev->product);
    printf("release number:    %x.%x\n", BYTE2(usbDev->releaseNumber), BYTE1(usbDev->releaseNumber));
    printf("manufacturer:      %x\t",   usbDev->manufacturerStringID);
    printf("product:           %x\n",   usbDev->productStringID);
    printf("serial number:     %x\t",   usbDev->serNumberStringID);
    printf("number of config.: %x\n",    usbDev->numConfigurations); // number of possible configurations
  #endif
}

/**
 *  구성 디스크립터 출력 (진단용으로 빌드할 때)
 *
 *  입력   : d (const struct usb_configurationDescriptor*) - 디스크립터
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_getConfigDescriptor() → showConfigurationDescriptor()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_getConfigDescriptor() → showConfigurationDescriptor()
 *  호출하는 곳 : usb_getConfigDescriptor()
 *  호출하는 함수 : printf()
 */
static void showConfigurationDescriptor(const struct usb_configurationDescriptor* d)
{
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    if (d->length)
    {
        printf("length:               %u\t\t", d->length);
        printf("descriptor type:      %u\n", d->descriptorType);
        printf("total length:         %u\t", d->totalLength);
        printf("\nNumber of interfaces: %u", d->numInterfaces);
        printf("ID of config:         %xh\t", d->configurationValue);
        printf("ID of config name     %xh\n", d->configuration);
        // [비트] 비트 5 = 잠든 PC를 깨울 수 있음
        printf("remote wakeup:        %s\t", (d->attributes & BIT(5)) ? "yes" : "no");
        // [비트] 비트 6 = 따로 전원이 있음
        printf("self-powered:         %s\n", (d->attributes & BIT(6)) ? "yes" : "no");
        printf("max power (mA):       %u\n", d->maxPower*2); // 2 mA steps used
    }
  #endif
}

/**
 *  묶음 인터페이스 디스크립터 출력
 *
 *  입력   : d (const struct usb_interfaceAssociationDescriptor*) - 디스크립터
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_getConfigDescriptor() → showInterfaceAssociationDescriptor()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_getConfigDescriptor() → showInterfaceAssociationDescriptor()
 *  호출하는 곳 : usb_getConfigDescriptor()
 *  호출하는 함수 : printf()
 */
static void showInterfaceAssociationDescriptor(const struct usb_interfaceAssociationDescriptor* d)
{
    printf("\n\nInterfaceAssociationDescriptor:");
    printf("\n-------------------------------");
    printf("\nfirst interface:   %u",   d->firstInterface  );
    printf("\tinterface count:   %u",   d->interfaceCount  );
    printf("\nfunction class:    %u",   d->functionClass   );
    printf("\tfunction subclass: %u",   d->functionSubclass);
    printf("\nfunction protocol: %u",   d->functionProtocol);
    printf("\tIndex stringDesc:  %u\n", d->function        );
}

/**
 *  인터페이스 디스크립터 출력 (진단용으로 빌드할 때)
 *
 *  입력   : d (const struct usb_interfaceDescriptor*) - 디스크립터
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_getConfigDescriptor() → showInterfaceDescriptor()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_getConfigDescriptor() → showInterfaceDescriptor()
 *  호출하는 곳 : usb_getConfigDescriptor()
 *  호출하는 함수 : printf()
 */
static void showInterfaceDescriptor(const struct usb_interfaceDescriptor* d)
{
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    if (d->length)
    {
    	printf('\n');

        printf("---------------------------------------------------------------------\n");
        printf("length:               %u\t\t", d->length);          // 9
        printf("descriptor type:      %u\n",   d->descriptorType);  // 4

        switch (d->numEndpoints)
        {
            case 0:
                printf("Interface %u has no endpoint and belongs to class:\n", d->interfaceNumber);
                break;
            case 1:
                printf("Interface %u has only one endpoint and belongs to class:\n", d->interfaceNumber);
                break;
            default:
                printf("Interface %u has %u endpoints and belongs to class:\n", d->interfaceNumber, d->numEndpoints);
                break;
        }

        switch (d->interfaceClass)
        {
            case 0x01:
                printf("Audio");
                break;
            case 0x02:
                printf("Communications and CDC Control");
                break;
            case 0x03:
                printf("HID (Human Interface Device)");
                break;
            case 0x05:
                printf("Physical");
                break;
            case 0x06:
                printf("Image");
                break;
            case 0x07:
                printf("Printer");
                break;
            case 0x08:
                printf("Mass Storage, ");
                switch (d->interfaceSubclass)
                {
                    case 0x01:
                        printf("Reduced Block Commands, ");
                        break;
                    case 0x02:
                        printf("SFF-8020i or MMC-2(ATAPI), ");
                        break;
                    case 0x03:
                        printf("QIC-157 (tape device), ");
                        break;
                    case 0x04:
                        printf("UFI (e.g. Floppy Disk), ");
                        break;
                    case 0x05:
                        printf("SFF-8070i (e.g. Floppy Disk), ");
                        break;
                    case 0x06:
                        printf("SCSI transparent command set, ");
                        break;
                }
                switch (d->interfaceProtocol)
                {
                    case 0x00:
                        printf("CBI protocol with command completion interrupt.");
                        break;
                    case 0x01:
                        printf("CBI protocol without command completion interrupt.");
                        break;
                    case 0x50:
                        printf("Bulk-Only Transport protocol.");
                        break;
                }
                break;
            case 0x0A:
                printf("CDC-Data");
                break;
            case 0x0B:
                printf("Smart Card");
                break;
            case 0x0D:
                printf("Content Security");
                break;
            case 0x0E:
                printf("Video, ");
                switch (d->interfaceSubclass)
                {
                    case 0x00:
                        printf("Subclass: Undefined, ");
                        break;
                    case 0x01:
                        printf("Subclass: Video Control, ");
                        break;
                    case 0x02:
                        printf("Subclass: Video Streaming, ");
                        break;
                    case 0x03:
                        printf("Subclass: Video Interface Collection, ");
                        break;
                }
                switch (d->interfaceProtocol)
                {
                    case 0x00:
                        printf("Protocol: Undefined.");
                        break;
                    case 0x01:
                        printf("Protocol: Protocol_15.");
                        break;
                }
                break;
            case 0x0F:
                printf("Personal Healthcare");
                break;
            case 0xDC:
                printf("Diagnostic Device");
                break;
            case 0xE0:
                printf("Wireless Controller, subclass: %yh protocol: %yh.", d->interfaceSubclass, d->interfaceProtocol);
                break;
            case 0xEF:
                printf("Miscellaneous");
                break;
            case 0xFE:
                printf("Application Specific");
                break;
            case 0xFF:
                printf("Vendor Specific");
                break;
        }

        printf("\nalternate Setting:  %u\n",  d->alternateSetting);
        printf("interface class:      %u\n",  d->interfaceClass);
        printf("interface subclass:   %u\n",  d->interfaceSubclass);
        printf("interface protocol:   %u\n",  d->interfaceProtocol);
        printf("interface:            %xh\n", d->interface);
    }
  #endif
}

/**
 *  엔드포인트 디스크립터 출력 (진단용으로 빌드할 때)
 *
 *  입력   : d (const struct usb_endpointDescriptor*) - 디스크립터
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_getConfigDescriptor() → showEndpointDescriptor()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_getConfigDescriptor() → showEndpointDescriptor()
 *  호출하는 곳 : usb_getConfigDescriptor()
 *  호출하는 함수 : printf()
 */
static void showEndpointDescriptor(const struct usb_endpointDescriptor* d)
{
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    if (d->length)
    {
        printf("\n---------------------------------------------------------------------\n");
        //printf("length:      %u\t\t",   d->length);         // 7
        //printf("descriptor type: %u\n", d->descriptorType); // 5
        // [비트] 비트 3~0 = 번호, 비트 7 = 방향
        printf("endpoint %u: %s, ",     d->endpointAddress & 0xF, (d->endpointAddress & 0x80) ? "IN " : "OUT");
        printf("attributes: %yh\t",     d->attributes);
        // bit 1:0 00 control    01 isochronous    10 bulk                         11 interrupt
        // bit 3:2 00 no sync    01 async          10 adaptive                     11 sync (only if isochronous)
        // bit 5:4 00 data endp. 01 feedback endp. 10 explicit feedback data endp. 11 reserved (Iso Mode)

        if (d->attributes == 2)
        {
            printf("\nbulk data,");
        }
        printf(" mps: %u byte",  d->maxPacketSize);
        printf(" interval: %u\n",  d->interval);
    }
  #endif
}

/**
 *  지원하는 언어 출력
 *
 *  입력   : d (const struct usb_stringDescriptor*) - 디스크립터
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupMSD() → usb_getStringDescriptor() → showStringDescriptor()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupMSD() → usb_getStringDescriptor() → showStringDescriptor()
 *  호출하는 곳 : usb_getStringDescriptor()
 *  호출하는 함수 : printf()
 */
static void showStringDescriptor(const struct usb_stringDescriptor* d)
{
    if (d->length)
    {

      #ifdef _USB_TRANSFER_DIAGNOSIS_
        printf("\nlength:          %u\t", d->length);         // 12
        printf("\tdescriptor type: %u\n", d->descriptorType); //  3
      #endif

        printf("\n\nlanguages: ");
        uint8_t i=0;
        for (i=0; i<10; i++)
        {
            if (d->wstring[i] >= 0x0400 && d->wstring[i] <= 0x0465)
            {
                switch (d->wstring[i])
                {
                    case 0x401:
                        printf("Arabic");
                        break;
                    case 0x404:
                        printf("Chinese");
                        break;
                    case 0x407:
                        printf("German");
                        break;
                    case 0x409:
                        printf("English");
                        break;
                    case 0x40A:
                        printf("Spanish");
                        break;
                    case 0x40C:
                        printf("French");
                        break;
                    case 0x410:
                        printf("Italian");
                        break;
                    case 0x411:
                        printf("Japanese");
                        break;
                    case 0x416:
                        printf("Portuguese");
                        break;
                    case 0x419:
                        printf("Russian");
                        break;
                    default:
                        printf("language code: %xh", d->wstring[i]);
                        break;
                }
            }
        }
        printf("\n");
    }
}

/**
 *  이름 문자열을 장치 구조체에 저장하고 출력
 *
 *  입력   : d (const struct usb_stringDescriptorUnicode*) - 디스크립터
 *           device (usb_device_t*) - USB 장치
 *           stringIndex (uint32_t) - 문자열 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_getUnicodeStringDescriptor() → showUnicodeStringDescriptor()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_getUnicodeStringDescriptor() → showUnicodeStringDescriptor()
 *  호출하는 곳 : usb_getUnicodeStringDescriptor()
 *  호출하는 함수 : printf(), memcpy(), strlen()
 */
static void showUnicodeStringDescriptor(const struct usb_stringDescriptorUnicode* d, usb_device_t* device, uint32_t stringIndex)
{
    if (d->length)
    {
      #ifdef _USB_TRANSFER_DIAGNOSIS_
        printf("\nlength:          %u\t", d->length);
        printf("\tdescriptor type: %u", d->descriptorType);
        printf("\nstring:          ");
       #endif
        char asciichar[31] = {0};

        uint8_t i;
        for (i=0; i<min(60, (d->length-2)); i+=2) // show only low value of Unicode character
        {
            if (d->string[i])
            {
              #ifdef _USB_TRANSFER_DIAGNOSIS_
            	printf(d->string[i]);
              #endif
                asciichar[i/2] = (char)d->string[i];
            }
        }
      #ifdef _USB_TRANSFER_DIAGNOSIS_
        printf('\t');
      #endif

        if (device->productStringID && stringIndex == device->productStringID) // product name
        {
            memcpy(device->productName, asciichar, 15);
            device->productName[15] = 0;

          #ifdef _USB_TRANSFER_DIAGNOSIS_
            printf(" product name: %s", device->productName);
          #endif
        }
        else if (device->serNumberStringID && stringIndex == device->serNumberStringID) // serial number
        {
            // take the last 12 characters:

            size_t last = strlen(asciichar); // store last position
            size_t j = (size_t)max((int)(last - 12), 0); // step 12 characters backwards, but not below zero

            memcpy(device->serialNumber, asciichar + j, 12);
            device->serialNumber[12] = 0;
          #ifdef _USB_TRANSFER_DIAGNOSIS_
            printf(" serial: %s", device->serialNumber);
          #endif
        }
    }
}

/**
 *  주기적으로 읽는 전송 시작하기 (키보드, 마우스 등)
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *           epInterrupt (usb_endpoint_t*) - 인터럽트 엔드포인트
 *           length (size_t) - 데이터의 바이트 수
 *           handler (void(*)(usb_transfer_t*, void*)) - 데이터가 오면 부를 함수
 *           handlerData (void*) - handler에 넘길 값
 *           frequency (uint8_t) - 읽는 간격
 *  출력   : transfer (usb_transfer_t*) - 전송. 끝낼 때까지 남아 있어야 한다
 *           buffer (void*) - 읽은 데이터가 들어갈 곳
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupHID() → usb_startInterruptInTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupHID() → usb_startInterruptInTransfer()
 *  호출하는 곳 : usb_setupHID()
 *  호출하는 함수 : usb_constructTransfer(), usb_inTransaction(), usb_scheduleTransfer(), Lock(), list_append(), Unlock()
 */
void usb_startInterruptInTransfer(usb_transfer_t* transfer, usb_device_t* device, usb_endpoint_t* epInterrupt, void* buffer, size_t length, void(*handler)(usb_transfer_t*, void*), void* handlerData, uint8_t frequency)
{
    usb_constructTransfer(device, transfer, USB_INTERRUPT, epInterrupt);
    transfer->handler = handler;
    transfer->handlerData = handlerData;
    transfer->frequency = frequency;
    usb_inTransaction(transfer, false, buffer, length);
    usb_scheduleTransfer(transfer);
    Lock(&gs_usbInterruptLock);
    list_append(&usb_interruptTransfers, transfer);
    Unlock(&gs_usbInterruptLock);
}

/**
 *  USB 입력 태스크: 등록된 전송을 계속 확인하며 새 데이터가 오면 드라이버를 부른다
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers()
 *  호출하는 곳 : Main()(주소를 넘김)
 *  호출하는 함수 : Sleep(), Lock(), usb_pollTransfer(), Unlock()
 */
void usb_pollInterruptTransfers()
{
	while(1)
	{
		if (usb_interruptTransfers.head == 0)
		{
			Sleep(50);
			continue;
		}

		// The lock keeps an unplug from freeing list elements and HID buffers mid-pass.
		Lock(&gs_usbInterruptLock);
		element* e;
		for (e = usb_interruptTransfers.head; e; e = e->next)
		{
			usb_transfer_t* transfer = e->data;
			// Skip a broken entry with continue, never return: the lock would stay taken and all USB input would stop.
			if (!transfer || !transfer->device || !transfer->device->port || transfer->device->gone)
				continue;
			if (usb_pollTransfer(transfer))
			{
				if (transfer->handler)
                {
                    gs_usbReports++;
                    transfer->handler(transfer, transfer->handlerData);
                }
			}
		}
		Unlock(&gs_usbInterruptLock);

		Sleep(1);
	}
}

/**
 *  포트와 연결된 장치 목록 출력 (콘솔 명령)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowUSBInfo() → usb_printDeviceList()
 *  호출하는 곳 : ShowUSBInfo()
 *  호출하는 함수 : printf(), list_getCount(), USB_Audio_PrintInfo(), USB_Video_PrintInfo()
 */
void usb_printDeviceList(void)
{
	extern array(port_t*) ports;
	size_t i;
	int found = 0;
	printf("================ USB Ports & Connected Devices ================\n");
	for (i = 0; i < ports.size; i++)
	{
		port_t* p = ports.data[i];
		if (!p || !p->type)
			continue;
		if (p->type != &USB_UHCI && p->type != &USB_OHCI &&
		    p->type != &USB_EHCI && p->type != &USB_XHCI)
			continue;

		hc_port_t* hcp = (hc_port_t*)p->data;
		const char* hcType = (p->type == &USB_UHCI) ? "UHCI" :
		                     (p->type == &USB_OHCI) ? "OHCI" :
		                     (p->type == &USB_EHCI) ? "EHCI" : "xHCI";
		printf("  [%s] %s : ", hcType, p->name);
		if (hcp && hcp->connected && hcp->device)
		{
			usb_device_t* dev = hcp->device;
			static const char* speeds[] = {"Unknown", "Full 12 Mbps", "Low 1.5 Mbps",
			                               "High 480 Mbps", "SuperSpeed"};
			unsigned int speed = dev->speed;
			printf("%s ", speed < sizeof(speeds) / sizeof(speeds[0]) ? speeds[speed] : speeds[0]);
			printf("CONNECTED addr=%d VID=0x%X PID=0x%X class=0x%X",
				dev->num, dev->vendor, dev->product, dev->usbClass);
			if (dev->productName[0])
				printf(" (%s)", dev->productName);
			element* el;
			for (el = dev->interfaces.head; el; el = el->next)
			{
				usb_interface_t* iface = el->data;
				if (iface->descriptor.interfaceClass == 0x03)
				{
					if (iface->descriptor.interfaceProtocol == 1)
						printf(" [HID:Keyboard]");
					else if (iface->descriptor.interfaceProtocol == 2)
						printf(" [HID:Mouse]");
					else
						printf(" [HID:Other]");
				}
				else if (iface->descriptor.interfaceClass == 0x08)
				{
					disk_t* disk = p->insertedDisk;
					printf(" [MassStorage: %s]", !disk || !disk->size ? "not ready" :
					       disk->ejected ? "safe to unplug" : "ready");
				}
				else if (iface->descriptor.interfaceClass == 0x09)
					printf(" [Hub]");
				else if (iface->descriptor.interfaceClass == 0x01 && iface->descriptor.alternateSetting == 0)
				{
					if (iface->descriptor.interfaceSubclass == 0x01)
						printf(" [Audio:Control]");
					else if (iface->descriptor.interfaceSubclass == 0x02)
						printf(" [Audio:Stream]");
					else
						printf(" [Audio]");
				}
				else if (iface->descriptor.interfaceClass == 0x0E && iface->descriptor.alternateSetting == 0)
				{
					if (iface->descriptor.interfaceSubclass == 0x01)
						printf(" [Video:UVC-Ctrl]");
					else if (iface->descriptor.interfaceSubclass == 0x02)
						printf(" [Video:UVC-Stream]");
					else
						printf(" [Video:UVC]");
				}
			}
			printf("\n");
			found++;
		}
		else
		{
			printf("empty\n");
		}
	}
	printf("Active USB Interrupt Transfers: %d (Connected devices: %d)\n",
		(int)list_getCount(&usb_interruptTransfers), found);
	USB_Audio_PrintInfo();
	USB_Video_PrintInfo();
}

/**
 *  등시 전송으로 받기 (카메라, 마이크). 받은 크기도 돌려준다
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *           epIsochronous (usb_endpoint_t*) - 등시(소리, 영상) 엔드포인트
 *           length (size_t) - 데이터의 바이트 수
 *           times (uint16_t) - 이 전송을 되풀이할 횟수 (컨트롤러에 넘기는 값)
 *           numChains (uint16_t) - 이어 놓은 수 (컨트롤러에 넘기는 값)
 *  출력   : buffer (void*) - 받은 데이터
 *           outActualLen (uint32_t*) - 받은 바이트 수
 *  반환   : bool - 성공하면 true
 *  콜스택 : 부트로더 → START → Main() → … → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_CaptureFrame() → video_capture_frame() → usb_IsochronousInTransferEx()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → … → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_CaptureFrame() → video_capture_frame() → usb_IsochronousInTransferEx()
 *  호출하는 곳 : usb_IsochronousInTransfer(), video_capture_frame()
 *  호출하는 함수 : memset(), usb_constructTransfer(), usb_inTransaction(), usb_scheduleTransfer(), usb_waitForTransfer(), usb_destructTransfer()
 */
bool usb_IsochronousInTransferEx(usb_device_t* device, usb_endpoint_t* epIsochronous, size_t length, void* buffer, uint16_t times, uint16_t numChains, uint32_t* outActualLen)
{
    if (outActualLen) *outActualLen = 0;
    usb_transfer_t transfer;
    memset(&transfer, 0, sizeof(transfer));
    // [비트] 위 16비트에 횟수, 아래 16비트에 이어 놓은 수를 넣는다
    uint32_t numberITD = ((uint32_t)times << 16) | numChains;
    transfer.data = &numberITD;
    usb_constructTransfer(device, &transfer, USB_ISOCHRONOUS, epIsochronous);
    usb_inTransaction(&transfer, false, buffer, length);
    usb_scheduleTransfer(&transfer);
    usb_waitForTransfer(&transfer);
    bool ok = transfer.success;
    if (ok && outActualLen)
        *outActualLen = transfer.actualLength;
    usb_destructTransfer(&transfer);
    return ok;
}

/**
 *  등시 전송으로 받기 (카메라, 마이크)
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *           epIsochronous (usb_endpoint_t*) - 등시(소리, 영상) 엔드포인트
 *           length (size_t) - 데이터의 바이트 수
 *           times (uint16_t) - 이 전송을 되풀이할 횟수 (컨트롤러에 넘기는 값)
 *           numChains (uint16_t) - 이어 놓은 수 (컨트롤러에 넘기는 값)
 *  출력   : buffer (void*) - 받은 데이터
 *  반환   : bool - 성공하면 true
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : usb_IsochronousInTransferEx()
 */
bool usb_IsochronousInTransfer(usb_device_t* device, usb_endpoint_t* epIsochronous, size_t length, void* buffer, uint16_t times, uint16_t numChains)
{
    return usb_IsochronousInTransferEx(device, epIsochronous, length, buffer, times, numChains, 0);
}

/**
 *  등시 전송으로 보내기 (스피커)
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *           epIsochronous (usb_endpoint_t*) - 등시(소리, 영상) 엔드포인트
 *           length (size_t) - 데이터의 바이트 수
 *           buffer (const void*) - 보낼 데이터
 *           times (uint16_t) - 이 전송을 되풀이할 횟수 (컨트롤러에 넘기는 값)
 *           numChains (uint16_t) - 이어 놓은 수 (컨트롤러에 넘기는 값)
 *  반환   : bool - 성공하면 true
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_Play() → USB_Audio_PlayPCM() → audio_play_pcm() → usb_IsochronousOutTransfer()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] UsbAudioCmd() → USB_Audio_PlayTone() → USB_Audio_PlayPCM() → audio_play_pcm() → usb_IsochronousOutTransfer()
 *  호출하는 곳 : audio_play_pcm()
 *  호출하는 함수 : memset(), usb_constructTransfer(), usb_outTransaction(), usb_scheduleTransfer(), usb_waitForTransfer(), usb_destructTransfer()
 */
bool usb_IsochronousOutTransfer(usb_device_t* device, usb_endpoint_t* epIsochronous, size_t length, const void* buffer, uint16_t times, uint16_t numChains)
{
    usb_transfer_t transfer;
    memset(&transfer, 0, sizeof(transfer));
    // [비트] 위 16비트에 횟수, 아래 16비트에 이어 놓은 수를 넣는다
    uint32_t numberITD = ((uint32_t)times << 16) | numChains;
    transfer.data = &numberITD;
    usb_constructTransfer(device, &transfer, USB_ISOCHRONOUS, epIsochronous);
    usb_outTransaction(&transfer, false, buffer, length);
    usb_scheduleTransfer(&transfer);
    usb_waitForTransfer(&transfer);
    bool ok = transfer.success;
    usb_destructTransfer(&transfer);
    return ok;
}

/**
 *  지금 태스크를 나타내는 값 (잠금의 주인 표시)
 *
 *  입력   : 없음
 *  반환   : QWORD - 태스크 ID + 1 (0은 주인 없음)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → usb_lock() → usb_lockSelf()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_constructTransfer() → usb_lock() → usb_lockSelf()
 *  호출하는 곳 : usb_lock(), usb_unlock()
 *  호출하는 함수 : SetInterruptFlag(), GetRunningTask(), GetAPICID()
 */
static QWORD usb_lockSelf(void)
{
    BOOL old = SetInterruptFlag(FALSE);
    QWORD id = GetRunningTask(GetAPICID())->stLink.qwID + 1;
    SetInterruptFlag(old);
    return id;
}

/**
 *  같은 태스크가 여러 번 잠글 수 있는 잠금
 *
 *  기능   : 잠근 태스크가 사라졌으면 넘겨받는다
 *  입력   : lock (usb_lock_t*) - 잠금
 *  출력   : lock (usb_lock_t*) - 잠금
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → usb_lock()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_constructTransfer() → usb_lock()
 *  호출하는 곳 : ehci_addToAsyncScheduler(), ehci_addInterruptQH(), ehci_removeInterruptQH(), ohci_scheduleTransfer(), ohci_destructTransfer(), uhci_scheduleTransfer(), uhci_destructTransfer(), usb_constructTransfer() 외 5곳
 *  호출하는 함수 : usb_lockSelf(), IsTaskExist(), DebugLog_Write(), Schedule()
 */
void usb_lock(usb_lock_t* lock)
{
    QWORD self = usb_lockSelf();
    if (__atomic_load_n(&lock->owner, __ATOMIC_ACQUIRE) == self)
    {
        lock->count++;
        return;
    }
    while (1)
    {
        QWORD owner = 0;
        if (__atomic_compare_exchange_n(&lock->owner, &owner, self, false, __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE))
            break;
        if (!IsTaskExist(owner - 1) &&
            __atomic_compare_exchange_n(&lock->owner, &owner, self, false, __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE))
        {
            DebugLog_Write("USB", "LOCK_TAKEOVER dead task=0x%Q", owner - 1);
            break;
        }
        Schedule();
    }
    lock->count = 1;
}

/**
 *  잠금 풀기 (잠근 횟수만큼 불러야 풀린다)
 *
 *  입력   : lock (usb_lock_t*) - 잠금
 *  출력   : lock (usb_lock_t*) - 잠금
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_destructTransfer() → usb_unlock()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_destructTransfer() → usb_unlock()
 *  호출하는 곳 : ehci_addToAsyncScheduler(), ehci_addInterruptQH(), ehci_removeInterruptQH(), ohci_scheduleTransfer(), ohci_destructTransfer(), uhci_scheduleTransfer(), uhci_waitForTransfer(), uhci_destructTransfer() 외 6곳
 *  호출하는 함수 : usb_lockSelf()
 */
void usb_unlock(usb_lock_t* lock)
{
    if (__atomic_load_n(&lock->owner, __ATOMIC_ACQUIRE) != usb_lockSelf())
        return;
    if (--lock->count == 0)
        __atomic_store_n(&lock->owner, 0, __ATOMIC_RELEASE);
}

/**
 *  정해진 배수의 주소에서 시작하는 메모리 얻기 (0으로 채움)
 *
 *  입력   : size (size_t) - 바이트 수
 *           align (size_t) - 배수 (2의 거듭제곱)
 *  반환   : void* - 메모리, 실패하면 0. 풀 수 없다
 *  콜스택 : 부트로더 → START → Main() → … → [USB_UHCI] uhci_pollDisk() → uhci_start() → uhci_initHC() → uhci_resetHC() → usb_allocAligned()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_start() → uhci_initHC() → uhci_resetHC() → usb_allocAligned()
 *  호출하는 곳 : ehci_initializePeriodicList(), uhci_resetHC()
 *  호출하는 함수 : AllocateMemory(), memset()
 */
void* usb_allocAligned(size_t size, size_t align)
{
    void* raw = AllocateMemory(size + align);
    if (!raw)
        return 0;
    memset(raw, 0, size + align);
    // [비트] align - 1을 더하고 아래 비트를 지워 align의 배수로 올린다
    return (void*)(((uintptr_t)raw + align - 1) & ~(uintptr_t)(align - 1));
}

/**
 *  물리 주소 얻기 (이 커널은 가상 주소와 같다)
 *
 *  입력   : address (void*) - 주소
 *  반환   : uintptr_t - 물리 주소
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → xhci_pollTransfer() → paging_getPhysAddr()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_outTransaction() → xhci_outTransaction() → paging_getPhysAddr()
 *  호출하는 곳 : ehci_analyze(), ehci_setupTransaction(), ehci_inTransaction(), ehci_outTransaction(), ehci_scheduleTransfer(), ehci_pollTransfer(), ehci_createQH(), allocQTD() 외 53곳
 */
uintptr_t  paging_getPhysAddr(void* address)
{
	return (uintptr_t)address;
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
