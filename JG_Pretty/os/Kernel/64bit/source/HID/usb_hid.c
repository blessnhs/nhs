/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss f? die Verwendung dieses Sourcecodes siehe unten
*/

#include "usb_hid.h"
#include "../usb/usb_hc.h"
#include "../DynamicMemory.h"
#include "../Task.h"
#include "../Utility.h"
//#include "mouse.h"
#include "../keyboard.h"
#include "../mouse.h"

static bool usb_getHidDescriptor(usb_device_t* device, uint8_t descType, uint8_t descIndex, uint16_t interfaceNum);
static void parseMouseReport(usb_transfer_t* transfer, void* data);
static void parseTabletReport(usb_transfer_t* transfer, void* data);
static void parseKeyboardReport(usb_transfer_t* transfer, void* data);
static volatile DWORD keyboardInterfaces, keyboardBootProtocols, keyboardReports;
static volatile DWORD keyboardLedOk, keyboardLedFail;

void usb_read_keyboard_diagnostics(DWORD values[3])
{
    values[0] = keyboardInterfaces;
    values[1] = keyboardBootProtocols;
    values[2] = keyboardReports;
}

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

static bool usb_hidSendLeds(usb_device_t* device, uint8_t interfaceNumber, uint8_t leds)
{
    uint8_t report = leds;
    bool ok = usb_controlOut(device, &report, 0x21, HID_SET_REPORT, 2, 0, interfaceNumber, 1);
    if (ok) keyboardLedOk++; else keyboardLedFail++;
    return ok;
}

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

static void usb_hidRequestLeds(usb_hid_t* hid)
{
    s_ledInterface = hid->interface->descriptor.interfaceNumber;
    s_ledDevice = hid->interface->device;
    __atomic_store_n(&s_ledPending, true, __ATOMIC_RELEASE);
    if (!__atomic_exchange_n(&s_ledWorkerStarted, true, __ATOMIC_ACQ_REL))
    {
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


void usb_setupHID(usb_interface_t* interface)
{
    Printf("\n\nSetup HID...");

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
        Printf("\nHID has no interrupt endpoint!");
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

    Printf("\nInterrupt endpoint: ep=%u, mps=%u, interval=%u", endpointInterrupt->address, endpointInterrupt->mps, endpointInterrupt->interval);
    Printf("\nInterface protocol: ");

    if (isTablet)
    {
        Printf("Absolute Tablet (1:1 Pointer) ");
        size_t size = (endpointInterrupt->mps >= 6) ? 6 : endpointInterrupt->mps;
        hid->reportSize = (uint8_t)size;
        hid->buffer = AllocateMemory(8);
        MemSet(hid->buffer, 0, 8);
        usb_startInterruptInTransfer(&hid->interruptTransfer, hid->interface->device, endpointInterrupt, hid->buffer, size, &parseTabletReport, hid, endpointInterrupt->interval);
    }
    else switch (interface->descriptor.interfaceProtocol)
    {
        case 1:
            Printf("Keyboard ");
            if (interface->descriptor.interfaceSubclass == 1 || endpointInterrupt->mps >= 8)
            {
                size_t ksz = clamp(8, endpointInterrupt->mps, 16);
                hid->reportSize = (uint8_t)ksz;
                hid->buffer = AllocateMemory(ksz); // Keyboard sends reports of 8+ bytes
                MemSet(hid->buffer, 0, ksz);
                // [FIX] 부팅 시 현재 LED 상태(NumLock ON)를 키보드에 한 번 반영 (열거 중이므로 동기 전송)
                hid->LEDs = keyboard_getHidLedReport();
                usb_hidSendLeds(interface->device, interface->descriptor.interfaceNumber, hid->LEDs);
                usb_startInterruptInTransfer(&hid->interruptTransfer, hid->interface->device, endpointInterrupt, hid->buffer, ksz, &parseKeyboardReport, hid, endpointInterrupt->interval);
            }
            break;
        case 2:
        	Printf("Mouse ");
            if (interface->descriptor.interfaceSubclass == 1 || endpointInterrupt->mps >= 3)
            {
                size_t size = clamp(3, endpointInterrupt->mps, 8); // Mouse sends reports of 3+ bytes (byte 3 = wheel)
                hid->reportSize = (uint8_t)size;
                hid->buffer = AllocateMemory(size);
                MemSet(hid->buffer, 0, size);
                usb_startInterruptInTransfer(&hid->interruptTransfer, hid->interface->device, endpointInterrupt, hid->buffer, size, &parseMouseReport, hid, endpointInterrupt->interval);
            }
            break;
        case 0: default:
            Printf("None (%u)", interface->descriptor.interfaceProtocol);
            break;
    }


}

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
            MemSet(hid->buffer, 0, hid->reportSize);
        if (hid->interruptTransfer.handler)
            hid->interruptTransfer.handler(&hid->interruptTransfer, hid);

        usb_destructTransfer(&hid->interruptTransfer);
        FreeMemory(hid->buffer);
    }
    interface->data = 0;
    FreeMemory(hid);
}

static void parseMouseReport(usb_transfer_t* transfer, void* data)
{
    static BYTE s_bPrevStatus = 0;
    usb_hid_t* hid = data;

    BYTE Status = 0;

    // USB HID Boot Mouse standard: Bit0=Left, Bit1=Right, Bit2=Middle
    if(hid->buffer[0] & BIT(0))
        Status |= MOUSE_LBUTTONDOWN;
    if(hid->buffer[0] & BIT(1))
        Status |= MOUSE_RBUTTONDOWN;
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
    if (hid->buffer[0] & BIT(0)) Status |= MOUSE_LBUTTONDOWN;
    if (hid->buffer[0] & BIT(1)) Status |= MOUSE_RBUTTONDOWN;
    if (hid->buffer[0] & BIT(2)) Status |= MOUSE_MBUTTONDOWN;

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

static void parseFlag(uint8_t flag, uint8_t bit, KEY_t key)
{
    bool pressed = (flag & BIT(bit)) != 0;
    if (pressed != keyPressed(key))
    {
        keyboard_keyPressedEvent(key, pressed);
    }
}



// Changes the report. Returns true if a key that switches a lamp was pressed.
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

void usb_hidKeyboardInput(const uint8_t* report)
{
    uint8_t buffer[8];
    MemCpy(buffer, report, 8);
    if (keyboardInput(buffer))
        __atomic_store_n(&s_ledPending, true, __ATOMIC_RELEASE); // the lamps of the USB keyboard follow
}

#ifdef _USB_HID_DIAGNOSIS_
static void showHidDescriptor(usb_hidDescriptor_t* d)
{
    textColor(IMPORTANT);
    Printf("\nHID descriptor (size: %u):", d->length);
    textColor(TEXT);

    Printf("\n    HID descriptor type:    ");
    switch (d->descType)
    {
        case DESC_HID:      Printf("HID Descriptor"); break;
        case DESC_REPORT:   Printf("Report Descriptor"); break;
        case DESC_PHYSICAL: Printf("Physical Descriptor"); break;
    }

    Printf("\n    Specification release:  %x", d->cdHID);
    Printf("\n    Country code:           %u", d->countryCode);
    Printf("\n    Number of class desc:   %u", d->numDescriptors);

    Printf("\n    Descriptor type 2:      ");
    switch (d->descType2)
    {
        case DESC_HID:      Printf("HID Descriptor"); break;
        case DESC_REPORT:   Printf("Report Descriptor"); break;
        case DESC_PHYSICAL: Printf("Physical Descriptor"); break;
    }

    Printf(" (size: %u)\n", d->descLength);
}
#endif

static bool usb_getHidDescriptor(usb_device_t* device, uint8_t descType, uint8_t descIndex, uint16_t interfaceNum)
{
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    Printf("\n\nUSB: GET_DESCRIPTOR HID");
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
