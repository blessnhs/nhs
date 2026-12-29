/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss f? die Verwendung dieses Sourcecodes siehe unten
*/
/**
 *  파일 : HID/usb_hid.c
 *
 *  전체 기능 : USB 키보드, 마우스, 태블릿 드라이버
 *    장치가 보낸 보고(report)를 풀어 Keyboard.c와 Mouse.c의 큐에 넣는다. 블루투스 키보드도 여기의 함수를 쓴다
 *    키보드 불(Num/Caps/Scroll Lock)은 별도 태스크가 보내, 느린 장치가 입력 전체를 멈추지 않게 한다
 *    PrettyOS 프로젝트의 코드를 바탕으로 한다 (라이선스는 파일 끝에 있다)
 *
 *  이 파일을 쓰는 곳 : USB/usb.c, Bluetooth.c
 */

#include "usb_hid.h"
#include "../USB/usb_hc.h"
#include "../DynamicMemory.h"
#include "../Task.h"
#include "../Utility.h"
//#include "Mouse.h"
#include "../Keyboard.h"
#include "../Mouse.h"

static bool usb_getHidDescriptor(usb_device_t* device, uint8_t descType, uint8_t descIndex, uint16_t interfaceNum);
static void parseMouseReport(usb_transfer_t* transfer, void* data);
static void parseTabletReport(usb_transfer_t* transfer, void* data);
static void parseKeyboardReport(usb_transfer_t* transfer, void* data);
static volatile DWORD keyboardInterfaces, keyboardBootProtocols, keyboardReports;
static volatile DWORD keyboardLedOk, keyboardLedFail;

/**
 *  키보드 진단 값 읽기 (selftest, 로그)
 *
 *  입력   : 없음
 *  출력   : values (DWORD[3]) - [0] 찾은 키보드 수, [1] 부트 모드로 바꾼 수, [2] 받은 보고 수
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
void usb_read_keyboard_diagnostics(DWORD values[3])
{
    values[0] = keyboardInterfaces;
    values[1] = keyboardBootProtocols;
    values[2] = keyboardReports;
}

/**
 *  키보드 불 보내기의 성공과 실패 수
 *
 *  입력   : 없음
 *  출력   : values (DWORD[2]) - [0] 성공, [1] 실패
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
void usb_read_led_diagnostics(DWORD values[2])
{
    values[0] = keyboardLedOk;
    values[1] = keyboardLedFail;
}

//------------------------------------------------------------------------------
// [FIX] 키보드 LED(SET_REPORT) 비동기 처리
//  기존: parseKeyboardReport() 안(= usb_pollInterruptTransfers 폴링 태스크)에서 동기
//  제어 전송을 수행. 전송이 실패/타임아웃되면 xhci_waitForTransfer가 최대 5초 동안
//  바쁜 대기를 하므로 그동안 모든 USB 키보드/마우스 입력이 멈췄다.
//  변경: 요청만 기록하고 별도 워커 태스크가 EP0 제어 전송을 수행한다.
//------------------------------------------------------------------------------
static usb_device_t* volatile s_ledDevice = 0;    // only valid together with usb_acquireDevicePtr()
static volatile uint8_t       s_ledInterface = 0;
static volatile bool       s_ledPending = false;
static volatile bool       s_ledWorkerStarted = false;

/**
 *  키보드의 불 켜고 끄기 (제어 전송)
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *           interfaceNumber (uint8_t) - 인터페이스 번호
 *           leds (uint8_t) - 켤 불의 비트
 *  반환   : bool - 보냈으면 true
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupHID() → usb_hidSendLeds()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupHID() → usb_hidSendLeds()
 *  호출하는 곳 : usb_hidLedWorker(), usb_setupHID()
 *  호출하는 함수 : usb_controlOut()
 */
static bool usb_hidSendLeds(usb_device_t* device, uint8_t interfaceNumber, uint8_t leds)
{
    uint8_t report = leds;
    bool ok = usb_controlOut(device, &report, 0x21, HID_SET_REPORT, 2, 0, interfaceNumber, 1);
    if (ok) keyboardLedOk++; else keyboardLedFail++;
    return ok;
}

/**
 *  키보드 불을 보내는 태스크의 본체
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_setupDevice() → usb_setupHID() → (콜백) parseKeyboardReport() → usb_hidRequestLeds() → (태스크) usb_hidLedWorker()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → … → usb_setupDevice() → usb_setupHID() → (콜백) parseKeyboardReport() → usb_hidRequestLeds() → (태스크) usb_hidLedWorker()
 *  호출하는 곳 : usb_hidRequestLeds()(주소를 넘김)
 *  호출하는 함수 : usb_acquireDevicePtr(), usb_hidSendLeds(), keyboard_getHidLedReport(), usb_releaseDevice(), Sleep()
 */
static void usb_hidLedWorker(void)
{
    while (1)
    {
        if (__atomic_exchange_n(&s_ledPending, false, __ATOMIC_ACQ_REL))
        {
            // The keyboard may have been unplugged since the request
            usb_device_t* device = s_ledDevice;
            if (usb_acquireDevicePtr(device))
            {
                usb_hidSendLeds(device, s_ledInterface, keyboard_getHidLedReport());
                usb_releaseDevice(device);
            }
            continue;
        }
        Sleep(10);
    }
}

/**
 *  키보드 불을 바꿔 달라고 부탁하기 (바로 돌아온다)
 *
 *  입력   : hid (usb_hid_t*) - 키보드
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupHID() → (콜백) parseKeyboardReport() → usb_hidRequestLeds()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupHID() → (콜백) parseKeyboardReport() → usb_hidRequestLeds()
 *  호출하는 곳 : parseKeyboardReport()
 *  호출하는 함수 : CreateTask(), usb_hidLedWorker()(주소를 넘김)
 */
static void usb_hidRequestLeds(usb_hid_t* hid)
{
    s_ledInterface = hid->interface->descriptor.interfaceNumber;
    s_ledDevice = hid->interface->device;
    __atomic_store_n(&s_ledPending, true, __ATOMIC_RELEASE);
    if (!__atomic_exchange_n(&s_ledWorkerStarted, true, __ATOMIC_ACQ_REL))
    {
        // [비트] 낮은 우선순위의 스레드로 만든다
        if (CreateTask(TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0,
                       (QWORD)usb_hidLedWorker, TASK_LOADBALANCINGID) == NULL)
            __atomic_store_n(&s_ledWorkerStarted, false, __ATOMIC_RELEASE);
    }
}

static const KEY_t usageIdToKey[] =
{
//  0           1           2           3           4           5            6             7
//---------------------------------------------------------------------------------------------------------
    0,          0,          0,          0,          USB_KEY_A,      USB_KEY_B,      USB_KEY_C,       USB_KEY_D,      // 0
    USB_KEY_E,      USB_KEY_F,      USB_KEY_G,      USB_KEY_H,      USB_KEY_I,      USB_KEY_J,       USB_KEY_K,        USB_KEY_L,
    USB_KEY_M,      USB_KEY_N,      USB_KEY_O,      USB_KEY_P,      USB_KEY_Q,      USB_KEY_R,       USB_KEY_S,        USB_KEY_T,      // 1
    USB_KEY_U,      USB_KEY_V,      USB_KEY_W,      USB_KEY_X,      USB_KEY_Y,      USB_KEY_Z,       USB_KEY_1,        USB_KEY_2,
    USB_KEY_3,      USB_KEY_4,      USB_KEY_5,      USB_KEY_6,      USB_KEY_7,      USB_KEY_8,       USB_KEY_9,        USB_KEY_0,      // 2
    USB_KEY_ENTER,  USB_KEY_ESC,    USB_KEY_BACK,   USB_KEY_TAB,    USB_KEY_SPACE,  USB_KEY_MINUS,   USB_KEY_EQUAL,    USB_KEY_OSQBRA,
    USB_KEY_CSQBRA, USB_KEY_BACKSL, 0,          	USB_KEY_SEMI,   USB_KEY_APPOS,  USB_KEY_ACC,     USB_KEY_COMMA,    USB_KEY_DOT,    // 3
    USB_KEY_SLASH,  USB_KEY_CAPS,   USB_KEY_F1,     USB_KEY_F2,     USB_KEY_F3,     USB_KEY_F4,      USB_KEY_F5,       USB_KEY_F6,
    USB_KEY_F7,     USB_KEY_F8,     USB_KEY_F9,     USB_KEY_F10,    USB_KEY_F11,    USB_KEY_F12,     USB_KEY_PRINT,    USB_KEY_SCROLL, // 4
    USB_KEY_PAUSE,  USB_KEY_INS,    USB_KEY_HOME,   USB_KEY_PGUP,   USB_KEY_DEL,    USB_KEY_END,     USB_KEY_PGDWN,    USB_KEY_ARRR,
    USB_KEY_ARRL,   USB_KEY_ARRD,   USB_KEY_ARRU,   USB_KEY_NUM,    USB_KEY_KPSLASH,USB_KEY_KPMULT,  USB_KEY_KPMIN,    USB_KEY_KPPLUS, // 5
    USB_KEY_KPEN,   USB_KEY_KP1,    USB_KEY_KP2,    USB_KEY_KP3,    USB_KEY_KP4,    USB_KEY_KP5,     USB_KEY_KP6,      USB_KEY_KP7,
    USB_KEY_KP8,    USB_KEY_KP9,    USB_KEY_KP0,    USB_KEY_KPDOT,  0,          				0,           0,            0,          // 6
    0,          0,          0,          0,          0,          0,           0,            0,
    0,          0,          0,          0,          0,          0,           0,            0,          // 7
    0,          0,          0,          0,          0,          0,           0,            0,
    0,          0,          0,          0,          0,          0,           0,            0,          // 8
    0,          0,          0,          0,          0,          0,           0,            0,
    0,          0,          0,          0,          0,          0,           0,            0,          // 9
    0,          0,          0,          0,          0,          0,           0,            0,
    0,          0,          0,          0,          0,          0,           0,            0,          // 10
    0,          0,          0,          0,          0,          0,           0,            0,
    0,          0,          0,          0,          0,          0,           0,            0,          // 11
    0,          0,          0,          0,          0,          0,           0,            0,
    0,          0,          0,          0,          0,          0,           0,            0,          // 12
    0,          0,          0,          0,          0,          0,           0,            0,
    0,          0,          0,          0,          0,          0,           0,            0,          // 13
    0,          0,          0,          0,          0,          0,           0,            0,
    USB_KEY_LCTRL,  USB_KEY_LSHIFT, USB_KEY_LALT,   USB_KEY_LGUI,   USB_KEY_RCTRL,  USB_KEY_RSHIFT,  USB_KEY_ALTGR,    USB_KEY_RGUI,   // 14
    0,          0,          0,          0,          0,          0,           0,            0,
    0,          0,          0,          0,          0,          0,           0,            0,          // 15
    0,          0,          0,          0,          0,          0,           0,            0
};


/**
 *  입력 장치 준비하기 (usb.c의 드라이버 표에서 부른다)
 *
 *  기능   : 키보드는 간단한 부트 모드로 바꾸고, 인터럽트 전송을 등록해 보고가 올 때마다 아래의 함수를 부르게 한다
 *  입력   : interface (usb_interface_t*) - USB 인터페이스
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupHID()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupHID()
 *  호출하는 곳 : usb_setupDevice()
 *  호출하는 함수 : printf(), AllocateMemory(), usb_controlSet(), memset(), usb_startInterruptInTransfer(), parseTabletReport()(주소를 넘김), keyboard_getHidLedReport(), usb_hidSendLeds(), parseKeyboardReport()(주소를 넘김), parseMouseReport()(주소를 넘김)
 */
void usb_setupHID(usb_interface_t* interface)
{
    printf("\n\nSetup HID...");

    if (interface->descriptor.alternateSetting != 0)
        return;

    bool isBootKeyboard = interface->descriptor.interfaceSubclass == 1 &&
                          interface->descriptor.interfaceProtocol == 1;
    if (isBootKeyboard)
        keyboardInterfaces++;

    // Get interrupt endpoint (IN) matching this interface (supports composite USB HID devices)
    usb_endpoint_t* endpointInterrupt = 0;
    element* el;
    for (el = interface->device->endpoints.head; el; el = el->next)
    {
        usb_endpoint_t* ep = el->data;
        if (ep->interface == interface && ep->type == EP_INTERRUPT && ep->dir == EP_IN)
        {
            endpointInterrupt = ep;
            break;
        }
    }
    if (!endpointInterrupt)
    {
        printf("\nHID has no interrupt endpoint!");
        return;
    }

    // The absolute report parser expects the QEMU tablet layout.
    bool isTablet = interface->device->vendor == 0x0627 &&
                    interface->device->product == 0x0001 &&
                    interface->descriptor.interfaceProtocol == 0;
    // QEMU PenPartner (056a:0000) rejects HID_SET_PROTOCOL; keep report protocol.
    bool isWacomPenPartner = interface->device->vendor == 0x056A &&
                             interface->device->product == 0x0000;

    usb_hid_t* hid = AllocateMemory(sizeof(usb_hid_t));
    if (!hid)
        return;
    interface->data = hid;
    hid->interface = interface;
    hid->buffer = 0;
    hid->LEDs = 0;
    hid->reportSize = 0;

    // Put Boot Interface Keyboard/Mouse into Boot Protocol (0), but NEVER force Tablet into Boot Protocol!
    if (!isTablet && !isWacomPenPartner && interface->descriptor.interfaceSubclass == 1)
    {
        bool bootProtocol = usb_controlSet(interface->device, 0x21, HID_SET_PROTOCOL,
                                           0, HID_PROTO_BOOT, interface->descriptor.interfaceNumber);
        if (isBootKeyboard)
        {
            if (bootProtocol)
                keyboardBootProtocols++;
        }
        else
            usb_controlSet(interface->device, 0x21, HID_SET_IDLE, 0, 0, interface->descriptor.interfaceNumber);
    }
    else if (isTablet || isWacomPenPartner)
    {
        usb_controlSet(interface->device, 0x21, HID_SET_IDLE, 0, 0, interface->descriptor.interfaceNumber);
    }

    printf("\nInterrupt endpoint: ep=%u, mps=%u, interval=%u", endpointInterrupt->address, endpointInterrupt->mps, endpointInterrupt->interval);
    printf("\nInterface protocol: ");

    if (isTablet)
    {
        printf("Absolute Tablet (1:1 Pointer) ");
        size_t size = (endpointInterrupt->mps >= 6) ? 6 : endpointInterrupt->mps;
        hid->reportSize = (uint8_t)size;
        hid->buffer = AllocateMemory(8);
        memset(hid->buffer, 0, 8);
        usb_startInterruptInTransfer(&hid->interruptTransfer, hid->interface->device, endpointInterrupt, hid->buffer, size, &parseTabletReport, hid, endpointInterrupt->interval);
    }
    else switch (interface->descriptor.interfaceProtocol)
    {
        case 1:
            printf("Keyboard ");
            if (interface->descriptor.interfaceSubclass == 1 || endpointInterrupt->mps >= 8)
            {
                size_t ksz = clamp(8, endpointInterrupt->mps, 16);
                hid->reportSize = (uint8_t)ksz;
                hid->buffer = AllocateMemory(ksz); // Keyboard sends reports of 8+ bytes
                memset(hid->buffer, 0, ksz);
                // [FIX] 부팅 시 현재 LED 상태(NumLock ON)를 키보드에 한 번 반영 (열거 중이므로 동기 전송)
                hid->LEDs = keyboard_getHidLedReport();
                usb_hidSendLeds(interface->device, interface->descriptor.interfaceNumber, hid->LEDs);
                usb_startInterruptInTransfer(&hid->interruptTransfer, hid->interface->device, endpointInterrupt, hid->buffer, ksz, &parseKeyboardReport, hid, endpointInterrupt->interval);
            }
            break;
        case 2:
        	printf("Mouse ");
            if (interface->descriptor.interfaceSubclass == 1 || endpointInterrupt->mps >= 3)
            {
                size_t size = clamp(3, endpointInterrupt->mps, 8); // Mouse sends reports of 3+ bytes (byte 3 = wheel)
                hid->reportSize = (uint8_t)size;
                hid->buffer = AllocateMemory(size);
                memset(hid->buffer, 0, size);
                usb_startInterruptInTransfer(&hid->interruptTransfer, hid->interface->device, endpointInterrupt, hid->buffer, size, &parseMouseReport, hid, endpointInterrupt->interval);
            }
            break;
        case 0: default:
            printf("None (%u)", interface->descriptor.interfaceProtocol);
            break;
    }


}

/**
 *  입력 장치가 빠졌을 때 정리하기 (눌린 채였던 키와 버튼을 떼어 준다)
 *
 *  입력   : interface (usb_interface_t*) - USB 인터페이스
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_detachHubChildDevice() → usb_destroyDevice() → usb_destroyHID()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → hc_detachHubChildDevice() → usb_destroyDevice() → usb_destroyHID()
 *  호출하는 곳 : usb_destroyDevice()
 *  호출하는 함수 : parseTabletReport()(주소를 넘김), memset(), usb_destructTransfer(), FreeMemory()
 */
void usb_destroyHID(usb_interface_t* interface)
{
    usb_hid_t* hid = interface->data;
    if (!hid)
        return;
    if (hid->buffer)
    {
        // Keys and buttons that are held while unplugging would stay pressed forever:
        // hand an "all released" report to the parser. The tablet keeps its position.
        if (hid->interruptTransfer.handler == &parseTabletReport)
            hid->buffer[0] = 0;
        else
            memset(hid->buffer, 0, hid->reportSize);
        if (hid->interruptTransfer.handler)
            hid->interruptTransfer.handler(&hid->interruptTransfer, hid);

        usb_destructTransfer(&hid->interruptTransfer);
        FreeMemory(hid->buffer);
    }
    interface->data = 0;
    FreeMemory(hid);
}

/**
 *  마우스 보고 풀기: [0] 버튼, [1] X 이동, [2] Y 이동, [3] 휠
 *
 *  입력   : transfer (usb_transfer_t*) - 끝난 전송
 *           data (void*) - 입력 장치 (usb_hid_t)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupHID() → (콜백) parseMouseReport()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupHID() → (콜백) parseMouseReport()
 *  호출하는 곳 : usb_setupHID()(주소를 넘김)
 *  호출하는 함수 : AccumulateMouseDataAndPutQueueUSBWheel()
 */
static void parseMouseReport(usb_transfer_t* transfer, void* data)
{
    static BYTE s_bPrevStatus = 0;
    usb_hid_t* hid = data;

    BYTE Status = 0;

    // USB HID Boot Mouse standard: Bit0=Left, Bit1=Right, Bit2=Middle
    // [비트] 비트 0 = 왼쪽 버튼
    if(hid->buffer[0] & BIT(0))
        Status |= MOUSE_LBUTTONDOWN;
    // [비트] 비트 1 = 오른쪽 버튼
    if(hid->buffer[0] & BIT(1))
        Status |= MOUSE_RBUTTONDOWN;
    // [비트] 비트 2 = 가운데 버튼
    if(hid->buffer[0] & BIT(2))
        Status |= MOUSE_MBUTTONDOWN;

    signed char wheel = (hid->reportSize >= 4) ? (signed char)hid->buffer[3] : 0;
    if (wheel > 15 || wheel < -15) wheel = 0;
    if (hid->reportSize >= 4) hid->buffer[3] = 0;

    if (hid->buffer[1] != 0 || hid->buffer[2] != 0 || Status != s_bPrevStatus || wheel != 0)
    {
        s_bPrevStatus = Status;
        AccumulateMouseDataAndPutQueueUSBWheel(hid->buffer[1], hid->buffer[2], Status, wheel);
    }
}

/**
 *  태블릿 보고 풀기: [0] 버튼, [1~2] X 위치, [3~4] Y 위치 (QEMU의 usb-tablet)
 *
 *  입력   : transfer (usb_transfer_t*) - 끝난 전송
 *           data (void*) - 입력 장치 (usb_hid_t)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_detachHubChildDevice() → usb_destroyDevice() → usb_destroyHID() → (콜백) parseTabletReport()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → hc_detachHubChildDevice() → usb_destroyDevice() → usb_destroyHID() → (콜백) parseTabletReport()
 *  호출하는 곳 : usb_setupHID()(주소를 넘김), usb_destroyHID()(주소를 넘김)
 *  호출하는 함수 : AccumulateMouseDataAndPutQueueAbsoluteWheel()
 */
static void parseTabletReport(usb_transfer_t* transfer, void* data)
{
    static WORD s_wPrevX = 0xFFFF;
    static WORD s_wPrevY = 0xFFFF;
    static BYTE s_bPrevStatus = 0;
    (void)transfer;
    usb_hid_t* hid = data;

    // QEMU / Standard USB HID Tablet report (6 bytes):
    // [0] buttons (bit0=L, bit1=R, bit2=M), [1..2] X (0..32767 LE), [3..4] Y (0..32767 LE), [5] wheel
    BYTE Status = 0;
    // [비트] 비트 0, 1, 2 = 왼쪽, 오른쪽, 가운데 버튼
    if (hid->buffer[0] & BIT(0)) Status |= MOUSE_LBUTTONDOWN;
    if (hid->buffer[0] & BIT(1)) Status |= MOUSE_RBUTTONDOWN;
    if (hid->buffer[0] & BIT(2)) Status |= MOUSE_MBUTTONDOWN;

    // [비트] 두 바이트를 합쳐 위치(0~32767)를 만든다
    WORD absX = (WORD)hid->buffer[1] | ((WORD)hid->buffer[2] << 8);
    WORD absY = (WORD)hid->buffer[3] | ((WORD)hid->buffer[4] << 8);
    if (absX > 32767) absX = 32767;
    if (absY > 32767) absY = 32767;

    signed char wheel = (hid->reportSize >= 6) ? (signed char)hid->buffer[5] : 0;
    if (wheel > 15 || wheel < -15) wheel = 0;
    if (hid->reportSize >= 6) hid->buffer[5] = 0;

    if (absX != s_wPrevX || absY != s_wPrevY || Status != s_bPrevStatus || wheel != 0)
    {
        s_wPrevX = absX;
        s_wPrevY = absY;
        s_bPrevStatus = Status;
        AccumulateMouseDataAndPutQueueAbsoluteWheel(absX, absY, Status, wheel);
    }
}

/**
 *  특수 키 하나의 상태가 바뀌었으면 알리기
 *
 *  입력   : flag (uint8_t) - 특수 키 바이트
 *           bit (uint8_t) - 비트 번호
 *           key (KEY_t) - 키
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → StartAdapter() → [gs_stOps] OpKeyboard() → usb_hidKeyboardInput() → keyboardInput() → parseFlag()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → … → usb_setupDevice() → usb_setupHID() → (콜백) parseKeyboardReport() → keyboardInput() → parseFlag()
 *  호출하는 곳 : keyboardInput()
 *  호출하는 함수 : keyPressed(), keyboard_keyPressedEvent()
 */
static void parseFlag(uint8_t flag, uint8_t bit, KEY_t key)
{
    // [비트] 해당하는 비트가 1이면 눌려 있다
    bool pressed = (flag & BIT(bit)) != 0;
    if (pressed != keyPressed(key))
    {
        keyboard_keyPressedEvent(key, pressed);
    }
}

/**
 *  키 하나를 HID 번호로 누르거나 떼기
 *
 *  입력   : usage (uint8_t) - HID 키 번호 (0xE0~0xE7은 Ctrl, Shift, Alt, Windows)
 *           down (bool) - 눌렸는가
 *  콜스택 : 드라이버(.sys) → dk_JgInputKey() → usb_hidKeyEvent() → keyboard_keyPressedEvent()
 */
void usb_hidKeyEvent(uint8_t usage, bool down)
{
    static const KEY_t modifiers[8] = { USB_KEY_LCTRL, USB_KEY_LSHIFT, USB_KEY_LALT, USB_KEY_LGUI,
                                         USB_KEY_RCTRL, USB_KEY_RSHIFT, USB_KEY_ALTGR, USB_KEY_RGUI };
    if (usage >= 0xE0 && usage <= 0xE7)
        parseFlag(down ? 1 : 0, 0, modifiers[usage - 0xE0]);
    else if (usage < sizeof(usageIdToKey) / sizeof(usageIdToKey[0]) && usageIdToKey[usage])
        keyboard_keyPressedEvent(usageIdToKey[usage], down);
}



/**
 *  키보드 보고 풀기: [0] 특수 키 8개, [2~7] 눌린 키의 번호 (최대 6개)
 *
 *  기능   : Changes the report. Returns true if a key that switches a lamp was pressed.
 *  입력   : buffer (uint8_t*) - 보고 (처리하면서 바꾼다)
 *  출력   : buffer (uint8_t*) - 보고 (처리하면서 바꾼다)
 *  반환   : bool - 불을 바꾸는 키가 눌렸으면 true
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Bluetooth_Task() → StartAdapter() → [gs_stOps] OpKeyboard() → usb_hidKeyboardInput() → keyboardInput()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupHID() → (콜백) parseKeyboardReport() → keyboardInput()
 *  호출하는 곳 : parseKeyboardReport(), usb_hidKeyboardInput()
 *  호출하는 함수 : parseFlag(), keyPressed(), keyboard_keyPressedEvent()
 */
static bool keyboardInput(uint8_t* buffer)
{
	 bool lamps = false;

	 // The first byte of the report consists of 8 flags indicating the status of the Ctrl, Shift, Alt and GUI Keys
	 parseFlag(buffer[0], 0, USB_KEY_LCTRL);
	 parseFlag(buffer[0], 1, USB_KEY_LSHIFT);
	 parseFlag(buffer[0], 2, USB_KEY_LALT);
	 parseFlag(buffer[0], 3, USB_KEY_LGUI);
	 parseFlag(buffer[0], 4, USB_KEY_RCTRL);
	 parseFlag(buffer[0], 5, USB_KEY_RSHIFT);
	 parseFlag(buffer[0], 6, USB_KEY_ALTGR);
	 parseFlag(buffer[0], 7, USB_KEY_RGUI);

    // There are no notifications when keys are released, instead we have to check all pressed keys if they are still reported as pressed.
	 KEY_t key;
    for (key = 0; key < _USB_KEY_LAST; key++)
    {
	    if (key == USB_KEY_LCTRL || key == USB_KEY_LSHIFT || key == USB_KEY_LALT || key == USB_KEY_LGUI ||
	        key == USB_KEY_RCTRL || key == USB_KEY_RSHIFT || key == USB_KEY_ALTGR || key == USB_KEY_RGUI)

	    	continue;

	        if (keyPressed(key))
	        {
	            bool stillPressed = false;
	            int i;
	            for (i = 0; i < 6; i++)
	            {
	                KEY_t pressedKey = usageIdToKey[buffer[2 + i]];
	                if (pressedKey == key)
	                {
	                    stillPressed = true;
	                    buffer[2 + i] = 0; // Avoid spurious repetitions of keyPressedEvent in the code below
	                    break;
	                }
	            }
	            if (!stillPressed)
	            {
	                keyboard_keyPressedEvent(key, false);
	            }
	        }
	    }

	    // USB Boot Keyboards support up to 6-Key-Rollover (in contrast to PS/2, which supports up to N-Key-Rollover)
    	uint8_t i;
	    for (i = 0; i < 6; i++)
	    {
	        KEY_t key = usageIdToKey[buffer[2 + i]];
	        if (key == _USB_KEY_INVALID)
	            continue;
	        keyboard_keyPressedEvent(key, true);
	        if (key == USB_KEY_CAPS || key == USB_KEY_NUM || key == USB_KEY_SCROLL)
	        {
	            lamps = true;
	        }
	    }
    return lamps;
}

/**
 *  USB 키보드의 보고 처리하기
 *
 *  입력   : transfer (usb_transfer_t*) - 끝난 전송
 *           data (void*) - 입력 장치 (usb_hid_t)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupHID() → (콜백) parseKeyboardReport()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupHID() → (콜백) parseKeyboardReport()
 *  호출하는 곳 : usb_setupHID()(주소를 넘김)
 *  호출하는 함수 : keyboardInput(), keyboard_getHidLedReport(), usb_hidRequestLeds()
 */
static void parseKeyboardReport(usb_transfer_t* transfer, void* data)
{
    usb_hid_t* hid = data;
    keyboardReports++;
    if (keyboardInput(hid->buffer))
    {
        // [FIX] LED 상태는 Keyboard.c의 단일 상태에서 가져오고(키보드별 별도 토글로
        // 어긋나지 않게), 제어 전송은 워커 태스크로 넘겨 폴링 태스크를 막지 않는다.
        hid->LEDs = keyboard_getHidLedReport();
        usb_hidRequestLeds(hid);
    }
}

/**
 *  블루투스 키보드의 보고 처리하기 (Bluetooth.c에서 부른다)
 *
 *  입력   : report (const uint8_t*) - 보고 (8바이트)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → StartAdapter() → [gs_stOps] OpKeyboard() → usb_hidKeyboardInput()
 *  호출하는 곳 : OpKeyboard()
 *  호출하는 함수 : memcpy(), keyboardInput()
 */
void usb_hidKeyboardInput(const uint8_t* report)
{
    uint8_t buffer[8];
    memcpy(buffer, report, 8);
    if (keyboardInput(buffer))
        __atomic_store_n(&s_ledPending, true, __ATOMIC_RELEASE); // the lamps of the USB keyboard follow
}

#ifdef _USB_HID_DIAGNOSIS_
/**
 *  HID 설명자를 글로 출력 (진단용으로 빌드할 때)
 *
 *  입력   : d (usb_hidDescriptor_t*) - HID 설명자
 *  반환   : 없음
 *  콜스택 : 상위 호출이 없는 함수에서만 쓰인다 (지금은 실행되지 않는다)
 *  호출하는 곳 : usb_getHidDescriptor()
 *  호출하는 함수 : printf()
 */
static void showHidDescriptor(usb_hidDescriptor_t* d)
{
    textColor(IMPORTANT);
    printf("\nHID descriptor (size: %u):", d->length);
    textColor(TEXT);

    printf("\n    HID descriptor type:    ");
    switch (d->descType)
    {
        case DESC_HID:      printf("HID Descriptor"); break;
        case DESC_REPORT:   printf("Report Descriptor"); break;
        case DESC_PHYSICAL: printf("Physical Descriptor"); break;
    }

    printf("\n    Specification release:  %x", d->cdHID);
    printf("\n    Country code:           %u", d->countryCode);
    printf("\n    Number of class desc:   %u", d->numDescriptors);

    printf("\n    Descriptor type 2:      ");
    switch (d->descType2)
    {
        case DESC_HID:      printf("HID Descriptor"); break;
        case DESC_REPORT:   printf("Report Descriptor"); break;
        case DESC_PHYSICAL: printf("Physical Descriptor"); break;
    }

    printf(" (size: %u)\n", d->descLength);
}
#endif

/**
 *  HID 설명자 읽기
 *
 *  입력   : device (usb_device_t*) - USB 장치
 *           descType (uint8_t) - 설명자 종류
 *           descIndex (uint8_t) - 설명자 번호
 *           interfaceNum (uint16_t) - 인터페이스 번호
 *  반환   : bool - 읽었으면 true
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : printf(), usb_controlIn(), showHidDescriptor()
 */
static bool usb_getHidDescriptor(usb_device_t* device, uint8_t descType, uint8_t descIndex, uint16_t interfaceNum)
{
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    printf("\n\nUSB: GET_DESCRIPTOR HID");
  #endif

    usb_hidDescriptor_t descriptor;

    bool success = usb_controlIn(device, &descriptor, 0x81, 6, descType, descIndex, interfaceNum, sizeof(descriptor));

    if (success)
    {
      #ifdef _USB_HID_DIAGNOSIS_
        showHidDescriptor(&descriptor);
      #endif
    }

    return success;
}
