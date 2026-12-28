/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss f泥큥 die Verwendung dieses Sourcecodes siehe unten
*/
/**
 *  파일 : USB/xhci.c
 *
 *  전체 기능 : USB 3 컨트롤러(xHCI) 드라이버
 *    컨트롤러와 드라이버는 메모리에 있는 원형 목록(링)으로 일을 주고받는다. 목록의 한 칸을 TRB(16바이트)라고 한다
 *      - 명령 링: 슬롯 만들기, 주소 정하기, 엔드포인트 설정 같은 명령
 *      - 전송 링: 엔드포인트마다 하나. 보내고 받을 버퍼의 주소를 넣는다
 *      - 이벤트 링: 컨트롤러가 결과를 적는 곳
 *    새 칸은 cycle 비트로 알아본다. 링을 한 바퀴 돌 때마다 이 비트의 뜻이 뒤집힌다
 *    칸을 넣은 뒤 도어벨 레지스터에 쓰면 컨트롤러가 읽기 시작한다
 *    장치마다 슬롯 번호가 있고, 슬롯과 엔드포인트의 상태는 컨텍스트라는 메모리 구조체에 있다
 *    PrettyOS 프로젝트의 코드를 바탕으로 한다 (라이선스는 파일 끝에 있다)
 *
 *  이 파일을 쓰는 곳 : USB/usb_hc.c, DebugLog.c, FileExplorer.c, USB/usb_hub.c, USB/usb_video.c, USB/usb.c, Bluetooth.c
 */

#include "xhci.h"
#include "usb_hub.h"
#include "irq.h"
#include "../Utility.h"
#include "../DynamicMemory.h"
#include "../DebugLog.h"

static list_t xhci = list_init();

/**
 *  정해진 배수의 주소에서 시작하는 메모리 얻기 (0으로 채움)
 *
 *  입력   : size (size_t) - 바이트 수
 *           align (size_t) - 배수 (64보다 작으면 64)
 *  반환   : void* - 메모리, 실패하면 0. 풀 수 없다
 *  콜스택 : 부트로더 → START → Main() → … → usb_hc_install() → xhci_install() → xhci_start() → xhci_startHC() → xhci_allocAligned()
 *  호출하는 곳 : xhci_startHC(), xhci_prepareEventRing()
 *  호출하는 함수 : AllocateMemory(), memset()
 */
static void* xhci_allocAligned(size_t size, size_t align)
{
    if (align < 64) align = 64;
    uint8_t* raw = (uint8_t*)AllocateMemory(size + align);
    if (!raw) return 0;
    // [비트] align - 1을 더하고 아래 비트를 지워 align의 배수로 올린다
    void* aligned = (void*)(((uintptr_t)raw + (align - 1)) & ~(uintptr_t)(align - 1));
    memset(aligned, 0, size);
    return aligned;
}

// Waits up to ms milliseconds. (WAIT_FOR_CONDITION counts PIT ticks of 0.84 us: the waits for
// the reset and the BIOS were over after a few milliseconds, the specification allows a second.)
#define XHCI_WAIT_MS(condition, ms) \
    do { for (unsigned waited_ = 0; !(condition) && waited_ < (ms); waited_++) usb_delayMs(1); } while (0)

/**
 *  컨트롤러가 적은 슬롯 상태 얻기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           slotNr (uint8_t) - 슬롯 번호 (1부터)
 *  반환   : xhci_slotContext_t* - 슬롯 컨텍스트
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_XHCI] xhci_pollDisk() → xhci_detectDevice() → xhci_outSlot()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_setupTransaction() → xhci_setupTransaction() → xhci_outSlot()
 *  호출하는 곳 : xhci_detectDevice(), xhci_configureHubSlot(), xhci_setupTransaction(), xhci_showStates()
 */
static xhci_slotContext_t* xhci_outSlot(xhci_t* x, uint8_t slotNr)
{
    return (xhci_slotContext_t*)x->devContextPtr[slotNr-1];
}

/**
 *  컨트롤러가 적은 엔드포인트 상태 얻기
 *
 *  기능   : 한 칸의 크기는 컨트롤러에 따라 32바이트이거나 64바이트다
 *  입력   : x (xhci_t*) - 컨트롤러
 *           slotNr (uint8_t) - 슬롯 번호 (1부터)
 *           DCI (uint8_t) - 엔드포인트 번호 (1 = 제어, 짝수 = 보내기, 홀수 = 받기)
 *  반환   : xhci_endpointContext_t* - 엔드포인트 컨텍스트
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → xhci_pollTransfer() → xhci_getEndpointState() → xhci_outEndpoint()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_setupTransaction() → xhci_setupTransaction() → xhci_outEndpoint()
 *  호출하는 곳 : xhci_getEndpointState(), xhci_stopAndFlushEndpoint(), xhci_setupTransaction(), xhci_showStates()
 */
static xhci_endpointContext_t* xhci_outEndpoint(xhci_t* x, uint8_t slotNr, uint8_t DCI)
{
    return (xhci_endpointContext_t*)((uint8_t*)x->devContextPtr[slotNr-1] + DCI * x->contextSize);
}

/**
 *  명령에 넘길 입력 컨텍스트의 주소
 *
 *  기능   : 드라이버는 32바이트 칸으로 만들어 두고, 64바이트 칸을 쓰는 컨트롤러면 옮겨 적은 사본을 쓴다
 *  입력   : x (xhci_t*) - 컨트롤러
 *           slotNr (uint8_t) - 슬롯 번호 (1부터)
 *  반환   : uint32_t - 물리 주소
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_XHCI] xhci_pollDisk() → xhci_detectDevice() → xhci_Address_Device_Command() → xhci_inputContextPhys()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_setupTransaction() → xhci_setupTransaction() → xhci_Address_Device_Command() → xhci_inputContextPhys()
 *  호출하는 곳 : xhci_Address_Device_Command(), xhci_Configure_Endpoint_Command(), xhci_Evaluate_Context_Command()
 *  호출하는 함수 : paging_getPhysAddr(), memcpy()
 */
static uint32_t xhci_inputContextPhys(xhci_t* x, uint8_t slotNr)
{
    if (x->contextSize == 32)
        return (uint32_t)paging_getPhysAddr(x->devInputContextPtr[slotNr-1]);
    const uint8_t* from = (const uint8_t*)x->devInputContextPtr[slotNr-1];
    uint8_t* to = x->hwInputContext[slotNr-1];
    for (unsigned i = 0; i < sizeof(xhci_InputContext_t) / 32; i++)
        memcpy(to + i * x->contextSize, from + i * 32, 32);
    return (uint32_t)paging_getPhysAddr(to);
}

static void xhci_handler(pciDev_t* device);
static void xhci_analyze(xhci_t* x);
static void xhci_start(xhci_t* x);
static void xhci_initHC(xhci_t* x);
static void xhci_resetHC(xhci_t* x);
static void xhci_startHC(xhci_t* x);
static void xhci_prepareSlotsForControlTransfers(xhci_t* x);
static void xhci_resetSlot(xhci_t* x, uint8_t slotNr);
static void xhci_portCheck(xhci_t* x);
static void xhci_detectDevice(xhci_t* x, uint8_t j);
static void xhci_detachRootDevice(xhci_t* x, uint8_t j);
static void xhci_resetSlotRings(xhci_t* x, uint8_t slotNr);
//static void xhci_showPortStatus(xhci_t* x, uint8_t j);
//static void xhci_showSlotStatus(xhci_t* x, uint8_t firstPort, uint8_t lastPort);
static void xhci_prepareEventRing(xhci_t* x);
static void xhci_showStatus(xhci_t* x);
static void xhci_deactivateLegacySupport(xhci_t* x);
static void xhci_parseEvents(xhci_t* x);
static void xhci_showCompletionCodeError(uint8_t CompletionCode);
#ifdef _XHCI_DIAGNOSIS_
static void xhci_showTRBType(uint8_t trbType);
#endif
static void xhci_ringDoorbellAndWait_HC(xhci_t* x);
static void xhci_ringDoorbell_Device(xhci_t* x, uint8_t slotNr, uint8_t target, uint16_t streamID);
static void xhci_showStates(xhci_t* x, uint8_t slotNr, uint8_t portNr);
static void showCounter(xhci_t* x, uint8_t slotNr);
static xhci_LinkTRB_t* xhci_Enable_Slot_Command(xhci_t* x);
static void xhci_Disable_Slot_Command(xhci_t* x, uint8_t slotNr);
static void xhci_Address_Device_Command(xhci_t* x, uint8_t slotNr, bool BSR);
static void xhci_Configure_Endpoint_Command(xhci_t* x, uint8_t slotNr, bool DC);

static void xhci_Configure_Endpoint_Command(xhci_t* x, uint8_t slotNr, bool DC);
static void xhci_Evaluate_Context_Command(xhci_t* x, uint8_t slotNr);
static void xhci_Reset_Device_Command(xhci_t* x, uint8_t slotNr);
static uint8_t calculateDCI(usb_endpoint_t* endpoint);


static volatile DWORD xhciDetectedControllers;
static volatile DWORD xhciLastCommandError;
static volatile DWORD xhciProbeCount, xhciSlotCount, xhciSetupCount;

/**
 *  부팅 화면에 보여 줄 진단 값 모으기
 *
 *  입력   : 없음
 *  출력   : values (DWORD*) - 컨트롤러 수, 동작 중인 수, 포트 상태별 개수, 마지막 오류 등 12개
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → xhci_read_diagnostics()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → DebugLog_OnTimerTick() → DebugLog_TriggerFreezeDump() → xhci_read_diagnostics()
 *  호출하는 곳 : DebugLog_Init(), dbg_draw_freeze_banner(), DebugLog_TriggerFreezeDump(), fe_list_directory()
 */
void xhci_read_diagnostics(DWORD* values)
{
    values[0] = xhciDetectedControllers;
    for (int i = 1; i < 9; i++) values[i] = 0;
    values[8] = xhciLastCommandError;
    values[9] = xhciProbeCount;
    values[10] = xhciSlotCount;
    values[11] = xhciSetupCount;
    for (element* item = xhci.head; item; item = item->next)
    {
        const xhci_t* controller = item->data;
        values[1]++;
        // [비트] HCH(멈춤)가 0이면 동작 중이다
        if (!(controller->OpRegs->status & STS_HCH)) values[2]++;
        // [비트] 비트 2 = 컨텍스트 한 칸이 64바이트
        if (controller->CapRegs->hccparams1 & BIT(2)) values[3]++;
        for (unsigned i = 0; i < controller->hc.rootPortCount; i++)
        {
            uint32_t state = controller->OpRegs->PortReg[i].portsc;
            values[4]++;
            // [비트] 전원이 들어온 포트
            if (state & PORT_PP) values[5]++;
            // [비트] 장치가 꽂힌 포트
            if (state & PORT_CCS) values[6]++;
            // [비트] 쓸 수 있게 된 포트
            if (state & PORT_PED) values[7]++;
        }
    }
}

/**
 *  PCI에서 찾은 xHCI 컨트롤러 초기화
 *
 *  기능   : 레지스터 주소를 구하고, 포트 구조체를 만들고, 컨트롤러를 시작한다
 *  입력   : PCIdev (pciDev_t*) - PCI 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → xhci_install()
 *  호출하는 곳 : usb_hc_install()
 *  호출하는 함수 : list_alloc_elem(), pci_aquireMemoryForMMIO(), printf(), hc_constructRootPorts(), list_append_elem(), xhci_analyze(), xhci_start()
 */
void xhci_install(pciDev_t* PCIdev)
{
    xhciDetectedControllers++;
    element* elem = list_alloc_elem(sizeof(xhci_t), "xhci");
    xhci_t* x             = elem->data;
    x->PCIdevice          = PCIdev;
    x->PCIdevice->data    = x;
    x->CmdPending         = 0;


    // Get MMIO space
    x->bar = 0;
    uint8_t i;
    for (i = 0; i < 6 && !x->bar; i++)
    {
        x->bar = pci_aquireMemoryForMMIO(PCIdev->bar + i);
    }
    if (!x->bar)
    {
        printf("\nxHCI: No valid MMIO BAR found!");
        return;
    }

    x->CapRegs     = (xhci_CapRegs_t*)x->bar;
    x->OpRegs      = (xhci_OpRegs_t*)(x->bar + x->CapRegs->caplength);
    // [비트] 아래 5비트는 예약된 비트라 지운다
    x->RuntimeRegs = (xhci_RuntimeRegs_t*)(x->bar + (x->CapRegs->rtsoff & ~0x1FU));
    // [비트] 아래 2비트는 예약된 비트라 지운다
    x->DoorbellRegs = (xhci_DoorbellRegs_t*)(x->bar + (x->CapRegs->dboff & ~0x3U));

    uint8_t rootPorts = BYTE4(x->CapRegs->hcsparams1);
    if (rootPorts > MAX_HC_PORTS) rootPorts = MAX_HC_PORTS;
    hc_constructRootPorts(&x->hc, rootPorts, &USB_XHCI); // Number of Ports 24:31
    printf("\nxHCI USB 3.0 Controller Initialized (Ports=%u, MaxSlots=%u)\n",
           // [비트] HCSPARAMS1의 비트 7~0 = 쓸 수 있는 슬롯 수
           x->hc.rootPortCount, (uint8_t)(x->CapRegs->hcsparams1 & 0xFF));

    list_append_elem(&xhci, elem);

    xhci_analyze(x); // print data (capregs, opregs, runtime base)

//    static uint8_t numPorts = 0;
//    char str[10];
//    snprintf(str, 10, "xHCI %u", ++numPorts);

    xhci_start(x);
//    task_t* thread = create_cthread((void*)&xhci_start, str);
//    task_passStackParameter(thread, &x, sizeof(x));
//    scheduler_insertTask(thread);
}
/**
 *  포트 레지스터에 다시 써도 되는 값 만들기
 *
 *  기능   : PORTSC에는 1을 쓰면 지워지거나 동작이 시작되는 비트가 있어, 그 비트를 모두 0으로 한다
 *  입력   : portsc (uint32_t) - 읽은 값
 *  반환   : uint32_t - 다시 써도 되는 값
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_XHCI] xhci_pollDisk() → xhci_portCheck() → xhci_portsc_preserve()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → [USB_XHCI] xhci_pollDisk() → xhci_portCheck() → xhci_portsc_preserve()
 *  호출하는 곳 : xhci_power_root_ports(), xhci_warmReset(), xhci_start(), xhci_detectDevice(), xhci_portCheck()
 */
static uint32_t xhci_portsc_preserve(uint32_t portsc)
{
    // Do not echo write-one-to-clear status or initiate another port operation.
    // [비트] 바뀜 표시(비트 23~17), PED(비트 1), PR(비트 4), LWS(비트 16), WPR(비트 31)을 지운다
    return portsc & ~(0x00FE0000U | PORT_PED | PORT_PR | PORT_WPR | PORT_LWS);
}

/**
 *  전원이 꺼진 포트 켜기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → xhci_install() → xhci_start() → xhci_power_root_ports()
 *  호출하는 곳 : xhci_start()
 *  호출하는 함수 : xhci_portsc_preserve(), usb_delayMs()
 */
static void xhci_power_root_ports(xhci_t* x)
{
    // [비트] 비트 3이 1인 컨트롤러만 포트 전원을 끄고 켤 수 있다
    if (!(x->CapRegs->hccparams1 & BIT(3))) return; // Port Power Control
    bool powered = false;
    for (unsigned port = 0; port < x->hc.rootPortCount; port++)
    {
        uint32_t status = x->OpRegs->PortReg[port].portsc;
        // [비트] PP(비트 9)가 0이면 전원이 꺼져 있다
        if (!(status & PORT_PP))
        {
            // [비트] PP를 1로 한다
            x->OpRegs->PortReg[port].portsc = xhci_portsc_preserve(status) | PORT_PP;
            powered = true;
        }
    }
    if (powered) usb_delayMs(100);
}

/**
 *  어떤 포트가 USB 3인지 알아내기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → xhci_install() → xhci_start() → xhci_findUSB3Ports()
 *  호출하는 곳 : xhci_start()
 *  호출하는 함수 : DebugLog_Write()
 */
static void xhci_findUSB3Ports(xhci_t* x)
{
    // [비트] 비트 31~16 = 확장 기능 목록의 위치 (4바이트 단위)
    uint32_t offset = (x->CapRegs->hccparams1 >> 16) << 2;
    for (unsigned n = 0; offset && n < 64; n++)
    {
        volatile uint32_t* cap = (volatile uint32_t*)((uint8_t*)x->bar + offset);
        uint32_t head = cap[0];
        if (head == 0xFFFFFFFFU) break;
        // [비트] 비트 7~0 = 기능 종류 (2 = 지원하는 USB 버전)
        if ((head & 0xFF) == 2)
        {
            uint32_t range = cap[2];
            // [비트] 비트 7~0 = 첫 포트 번호, 비트 15~8 = 포트 수
            unsigned first = range & 0xFF, count = (range >> 8) & 0xFF;
            DebugLog_Write("XHCI", "PROTOCOL usb%u ports=%u+%u", head >> 24, first, count);
            // [비트] 비트 31~24 = USB 버전의 큰 자리
            if ((head >> 24) >= 3)
                for (unsigned port = first; port && port < first + count && port <= MAX_HC_PORTS; port++)
                    x->portIsUSB3[port - 1] = true;
        }
        // [비트] 비트 15~8 = 다음 기능까지의 거리 (4바이트 단위)
        uint32_t next = (head >> 8) & 0xFF;
        offset = next ? offset + (next << 2) : 0;
    }
}

/**
 *  인텔 7/8/9 시리즈에서 USB 3 포트를 EHCI에서 xHCI로 넘기기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → xhci_install() → xhci_start() → xhci_routeIntelPorts()
 *  호출하는 곳 : xhci_start()
 *  호출하는 함수 : pci_configRead(), pci_configWrite_dword(), DebugLog_Write(), usb_delayMs()
 */
static void xhci_routeIntelPorts(xhci_t* x)
{
    if (x->PCIdevice->vendorID != 0x8086) return;
    bool hasEHCI = false;
    for (element* item = pci_devices.head; item; item = item->next)
    {
        const pciDev_t* dev = item->data;
        if (dev->vendorID == 0x8086 && dev->classID == 0x0C && dev->subclassID == 0x03 && dev->interfaceID == EHCI)
            hasEHCI = true;
    }
    if (!hasEHCI) return;
    uint32_t ss = pci_configRead(x->PCIdevice, 0xDC, 4);  // USB3PRM: switchable SuperSpeed ports
    uint32_t hs = pci_configRead(x->PCIdevice, 0xD4, 4);  // XUSB2PRM: switchable USB 2 ports
    if (ss == 0xFFFFFFFFU || hs == 0xFFFFFFFFU) return;
    pci_configWrite_dword(x->PCIdevice, 0xD8, ss);        // USB3_PSSEN
    pci_configWrite_dword(x->PCIdevice, 0xD0, hs);        // XUSB2PR
    DebugLog_Write("XHCI", "INTEL_ROUTE ss=0x%X hs=0x%X", ss, hs);
    usb_delayMs(150); // the devices connect again, now to this controller
}

/**
 *  USB 3 포트의 연결이 멈춘 상태인가 (웜 리셋이 필요한가)
 *
 *  입력   : x (const xhci_t*) - 컨트롤러
 *           j (uint8_t) - 포트 번호 (0부터)
 *           portsc (uint32_t) - 포트의 상태
 *  반환   : bool - 멈췄으면 true
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_XHCI] xhci_pollDisk() → xhci_portCheck() → xhci_linkIsDead()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → xhci_receiveBulk() → xhci_isUnplugged() → xhci_linkIsDead()
 *  호출하는 곳 : xhci_isUnplugged(), xhci_portCheck()
 */
static bool xhci_linkIsDead(const xhci_t* x, uint8_t j, uint32_t portsc)
{
    // [비트] USB 2 포트이거나 다시 시작하는 중(PR)이면 아니다
    if (!x->portIsUSB3[j] || (portsc & PORT_PR)) return false;
    // [비트] 비트 8~5 = 연결 상태 (6 = 비활성, 10 = 시험 모드)
    uint32_t link = (portsc >> 5) & 0xF;
    // [비트] CAS(비트 24): 장치가 있는데 연결이 되지 않았다
    return (portsc & PORT_CAS) || link == 6 || link == 10;
}

/**
 *  USB 3 포트를 웜 리셋으로 다시 연결하기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           j (uint8_t) - 포트 번호 (0부터)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_XHCI] xhci_pollDisk() → xhci_portCheck() → xhci_warmReset()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → [USB_XHCI] xhci_pollDisk() → xhci_portCheck() → xhci_warmReset()
 *  호출하는 곳 : xhci_detectDevice(), xhci_portCheck()
 *  호출하는 함수 : usb_delayMs(), DebugLog_Write(), xhci_portsc_preserve()
 */
static void xhci_warmReset(xhci_t* x, uint8_t j)
{
    volatile uint32_t* portsc = &x->OpRegs->PortReg[j].portsc;
    DebugLog_Write("XHCI", "WARM_RESET port=%u portsc=0x%X", j + 1, *portsc);
    // [비트] WPR(비트 31)을 1로 하면 시작한다
    *portsc = xhci_portsc_preserve(*portsc) | PORT_WPR;
    // [비트] 끝나면 WRC(비트 19)가 1, PR(비트 4)이 0이 된다
    XHCI_WAIT_MS((*portsc & PORT_WRC) && !(*portsc & PORT_PR), 300);
    // The link needs some time to train again
    // [비트] 장치가 있고(CCS) 쓸 수 있게(PED) 될 때까지 기다린다
    XHCI_WAIT_MS((*portsc & (PORT_CCS | PORT_PED)) == (PORT_CCS | PORT_PED), 200);
    // [비트] 바뀜 표시는 1을 쓰면 지워진다
    *portsc = xhci_portsc_preserve(*portsc) | PORT_WRC | PORT_PRC | PORT_PLC | PORT_CEC | PORT_CSC;
}

/**
 *  장치로 가는 길의 포트에서 뽑혔는가
 *
 *  기능   : 허브 아래 장치면 위로 올라가며 컨트롤러의 포트까지 확인한다
 *  입력   : x (xhci_t*) - 컨트롤러
 *           dev (const usb_device_t*) - USB 장치
 *  반환   : bool - 뽑혔으면 true
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → xhci_receiveBulk() → xhci_isUnplugged()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_bulkIn() → xhci_receiveBulk() → xhci_isUnplugged()
 *  호출하는 곳 : xhci_waitForTransfer(), xhci_receiveBulk()
 *  호출하는 함수 : xhci_linkIsDead()
 */
static bool xhci_isUnplugged(xhci_t* x, const usb_device_t* dev)
{
    if (dev->gone) return true;
    const hc_port_t* port = (const hc_port_t*)dev->port->data;
    for (unsigned depth = 0; port->parentHub && depth < 6; depth++)
    {
        if (port->parentHub->gone) return true;
        port = (const hc_port_t*)port->parentHub->port->data;
    }
    unsigned portNr = (unsigned)(size_t)port->data;
    if (portNr == 0 || portNr > x->hc.rootPortCount) return false;
    uint32_t portsc = x->OpRegs->PortReg[portNr - 1].portsc;
    // [비트] CCS(비트 0)가 0이면 꽂혀 있지 않다
    return !(portsc & PORT_CCS) || xhci_linkIsDead(x, (uint8_t)(portNr - 1), portsc);
}

/**
 *  컨트롤러 시작하기
 *
 *  기능   : BIOS에서 넘겨받기 → 초기화 → 링 만들기 → 시작 → 포트 전원 → 이미 꽂힌 장치 준비
 *  입력   : x (xhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → xhci_install() → xhci_start()
 *  호출하는 곳 : xhci_install()
 *  호출하는 함수 : usb_delayMs(), printf(), xhci_initHC(), xhci_deactivateLegacySupport(), xhci_resetHC(), xhci_findUSB3Ports(), DebugLog_Write(), xhci_startHC(), xhci_prepareSlotsForControlTransfers(), xhci_routeIntelPorts() 외 4개
 */
static void xhci_start(xhci_t* x)
{
  #ifdef _XHCI_DIAGNOSIS_
    textColor(HEADLINE);
    printf("Start xHC:");
    textColor(TEXT);
  #endif

    uint8_t j=0;
    for (j=0; j<MAX_HC_PORTS; j++)
        x->portsEnabled[j] = false;
    x->portsDebounced = false;
    x->CmdCounter = 0;
    x->EvtCounter = 0;

    // [비트] 비트 2 = 컨텍스트 한 칸이 64바이트
    x->contextSize = (x->CapRegs->hccparams1 & BIT(2)) ? 64 : 32;
    for (j=0; j<MAX_HC_PORTS; j++)
    {
        x->portIsUSB3[j] = false;
        x->portWarmResets[j] = 0;
        x->portWarmRetry[j] = 0;
    }

    xhci_initHC(x);
    xhci_deactivateLegacySupport(x); // 7.1 - take the controller from the BIOS before the reset
    xhci_resetHC(x);
    // [비트] CNR(준비 안 됨)이 0이 될 때까지 기다린다
    XHCI_WAIT_MS(!(x->OpRegs->status & STS_CNR), 1000);
    xhci_findUSB3Ports(x);
    DebugLog_Write("XHCI", "START ven=0x%X dev=0x%X hcc=0x%X ctx=%u ports=%u status=0x%X",
                   x->PCIdevice->vendorID, x->PCIdevice->deviceID, x->CapRegs->hccparams1,
                   x->contextSize, x->hc.rootPortCount, x->OpRegs->status);
    // [비트] 준비되지 않았거나 초기화가 끝나지 않았으면 포기한다
    if ((x->OpRegs->status & STS_CNR) || (x->OpRegs->command & CMD_RESET))
    {
        xhciLastCommandError = 258;
        return;
    }
    xhci_startHC(x);

    // [비트] HCH(멈춤)가 0이면 잘 시작한 것이다
    if (!(x->OpRegs->status & STS_HCH)) // HC not Halted
    {
        xhci_prepareSlotsForControlTransfers(x);
        xhci_routeIntelPorts(x);
        xhci_power_root_ports(x);
        // Connect debounce for all ports together: no port may change for 100ms
        uint64_t connected = 0;
        for (unsigned waited = 0, stableMs = 0; waited < 500 && stableMs < 100; waited += 10)
        {
            usb_delayMs(10);
            uint64_t now = 0;
            for (unsigned port = 0; port < x->hc.rootPortCount && port < 64; port++)
                // [비트] 장치가 꽂힌 포트의 비트를 1로 한다
                if (x->OpRegs->PortReg[port].portsc & PORT_CCS) now |= 1ULL << port;
            stableMs = (now == connected) ? stableMs + 10 : 0;
            connected = now;
        }
        x->portsDebounced = true;
        // Probe all root ports for USB 2.0/3.0 devices already attached at boot!
        uint8_t p;
        for (p = 0; p < x->hc.rootPortCount; p++)
        {
            uint32_t portsc = x->OpRegs->PortReg[p].portsc;
            // [비트] CCS(비트 0): 장치가 꽂혀 있다
            if (portsc & PORT_CCS)
            {
                // Clear CSC without clearing PED (RW1CS bits must not be inadvertently cleared)
                // [비트] CSC(비트 17)에 1을 써서 바뀜 표시를 지운다
                x->OpRegs->PortReg[p].portsc = xhci_portsc_preserve(portsc) | PORT_CSC;
                xhci_detectDevice(x, p);
                if (!x->hc.ports.data[p]->device)
                    xhci_detectDevice(x, p); // now with a port reset: a keyboard should be there from the start
            }
        }
        x->portsDebounced = false;
    }
    else // HC Halted
    {
        printf("\nFatal Error: HCHalted set. Ports cannot be enabled.");
        xhci_showStatus(x);
    }
}

/**
 *  PCI 장치로 켜기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → xhci_install() → xhci_start() → xhci_initHC()
 *  호출하는 곳 : xhci_start()
 *  호출하는 함수 : printf(), pci_configRead(), pci_configWrite_word()
 */
static void xhci_initHC(xhci_t* x)
{
  #ifdef _XHCI_DIAGNOSIS_
    printf("\ninitHC");
  #endif

    // prepare PCI command register
    uint16_t pciCommandRegister = pci_configRead(x->PCIdevice, PCI_COMMAND, 2);
    // [비트] 메모리 접근과 DMA(버스 마스터)를 켠다
    pci_configWrite_word(x->PCIdevice, PCI_COMMAND, pciCommandRegister | PCI_CMD_MMIO | PCI_CMD_BUSMASTER); // resets status register, sets command register
}

/**
 *  컨트롤러를 멈추고 처음 상태로 만들기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → xhci_install() → xhci_start() → xhci_resetHC()
 *  호출하는 곳 : xhci_start()
 *  호출하는 함수 : usb_delayMs(), printf()
 */
static void xhci_resetHC(xhci_t* x)
{
  #ifdef _XHCI_DIAGNOSIS_
    textColor(HEADLINE);
    printf("\nresetHC");
    textColor(TEXT);
  #endif

    // [비트] 실행 비트를 끈다
    x->OpRegs->command &= ~CMD_RUN;  // clear Run-Stop-Bit

    // [비트] HCH(멈춤)가 1이 될 때까지 기다린다
    XHCI_WAIT_MS(x->OpRegs->status & STS_HCH, 100);

    // [비트] 초기화를 시작한다
    x->OpRegs->command |= CMD_RESET; // set Reset-Bit

    usb_delayMs(1); // Intel: no register access right after the reset
    // [비트] 초기화가 끝나면 이 비트가 0이 된다
    XHCI_WAIT_MS((x->OpRegs->command & CMD_RESET) == 0, 1000);
}

/**
 *  인터럽트 함수 등록하기 (PCI 인터럽트 선)
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_hc_install() → xhci_install() → xhci_start() → xhci_startHC() → xhci_configureInterrupts()
 *  호출하는 곳 : xhci_startHC()
 *  호출하는 함수 : irq_installPCIHandler(), xhci_handler()(주소를 넘김)
 */
static void xhci_configureInterrupts(xhci_t* x)
{
    // Use legacy PCI IRQ routing compatible with JG OS IOAPIC + active event ring polling
    x->msiCapEnabled = false;
    x->irq = x->PCIdevice->irq;
    irq_installPCIHandler(x->irq, xhci_handler, x->PCIdevice);
}

/**
 *  컨트롤러가 쓸 메모리(컨텍스트 표, 링)를 만들고 실행하기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → xhci_install() → xhci_start() → xhci_startHC()
 *  호출하는 곳 : xhci_start()
 *  호출하는 함수 : printf(), xhci_allocAligned(), paging_getPhysAddr(), AllocateMemory(), memset(), xhci_configureInterrupts(), xhci_prepareEventRing(), WaitUsingDirectPIT(), xhci_showStatus()
 */
static void xhci_startHC(xhci_t* x)
{
  #ifdef _XHCI_DIAGNOSIS_
    textColor(HEADLINE);
    printf("\nstartHC");
    textColor(TEXT);
  #endif

    x->OpRegs->devnotifctrl = 0x2;   // device notification control register (5.4.4)
                                     // only for debugging a value other than 0x2 (cf. note below Table 35)

    // Program MaxSlotsEn clamped to hardware MaxSlots
    // [비트] 비트 7~0 = 컨트롤러가 지원하는 슬롯 수
    uint8_t hwMaxSlots = (uint8_t)(x->CapRegs->hcsparams1 & 0xFF);
    uint8_t useSlots = (hwMaxSlots < MAX_HC_SLOTS) ? hwMaxSlots : MAX_HC_SLOTS;
    // [비트] 비트 7~0에 쓸 슬롯 수를 적는다
    x->OpRegs->config = (x->OpRegs->config & ~0xFFU) | useSlots;

    // Program DCBAAP via 32-bit DWORD MMIO writes (QEMU xhci_oper_ops requires 4-byte accesses!)
    x->virt_deviceContextPointerArrayBase = xhci_allocAligned(sizeof(xhci_DeviceContextArray_t), 4096);
    {
        uint64_t dcbaapPhys = (uint64_t)paging_getPhysAddr(x->virt_deviceContextPointerArrayBase);
        // [비트] 주소의 아래 32비트
        x->OpRegs->dcbaapLo = (uint32_t)(dcbaapPhys & 0xFFFFFFFFULL);
        // [비트] 주소의 위 32비트
        x->OpRegs->dcbaapHi = (uint32_t)(dcbaapPhys >> 32);
    }

    // 6.1 - Scratchpad Buffers (each buffer is 1 page = 4096 bytes, 4KB aligned — NOT 4MB!)
    // [비트] 컨트롤러가 요구하는 임시 버퍼 수: 비트 31~27이 아래 5비트, 비트 25~21이 위 5비트
    uint16_t MaxScratchpadBuffers = (uint16_t)(((x->CapRegs->hcsparams2 >> 27) & 0x1F) | (((x->CapRegs->hcsparams2 >> 21) & 0x1F) << 5));
    if (MaxScratchpadBuffers > 0)
    {
        uint64_t* ScratchpadBuffersPtr = AllocateMemory(sizeof(uint64_t) * MaxScratchpadBuffers + 64);
        // [비트] 64의 배수로 올린다
        ScratchpadBuffersPtr = (uint64_t*)(((uintptr_t)ScratchpadBuffersPtr + 63ULL) & ~63ULL);
        uint16_t si;
        for (si = 0; si < MaxScratchpadBuffers; si++)
        {
            BYTE* rawPage = (BYTE*)AllocateMemory(4096 + 4096);
            // [비트] 4096의 배수로 올린다
            BYTE* alignedPage = (BYTE*)(((uintptr_t)rawPage + 4095ULL) & ~4095ULL);
            memset(alignedPage, 0, 4096);
            ScratchpadBuffersPtr[si] = (uint64_t)paging_getPhysAddr(alignedPage);
        }
        x->virt_deviceContextPointerArrayBase->scratchpadBufferArrBase = (uint64_t)paging_getPhysAddr(ScratchpadBuffersPtr);
    }
    else
    {
        x->virt_deviceContextPointerArrayBase->scratchpadBufferArrBase = 0;
    }

    // Device Contexts
    uint16_t i=0;
    for (i=0; i<MAX_HC_SLOTS; i++)
    {
        // must not cross a page boundary (Table 6-1)
        x->devContextPtr[i] = xhci_allocAligned(32 * x->contextSize, 4096);
        x->virt_deviceContextPointerArrayBase->devContextPtr[i] = (uintptr_t)paging_getPhysAddr(x->devContextPtr[i]);
    }

    // Input Device Contexts
    for (i=0; i<MAX_HC_SLOTS; i++)
    {
        x->devInputContextPtr[i] = xhci_allocAligned(sizeof(xhci_InputContext_t), 4096);
        x->hwInputContext[i] = (x->contextSize == 32) ? 0 : xhci_allocAligned(33 * x->contextSize, 4096);
    }

    // Transfer Rings
    uint16_t slotNr = 0;
    for (slotNr = 0; slotNr < MAX_HC_SLOTS; slotNr++)
    {
        x->slots[slotNr] = AllocateMemory(sizeof(xhci_slot_t));
        memset(x->slots[slotNr], 0, sizeof(xhci_slot_t));

        uint16_t i=0;
        for (i=0; i<NUM_ENDPOINTS; i++)
        {
            xhci_xfer_NormalTRB_t* trb = xhci_allocAligned(256 * sizeof(xhci_xfer_NormalTRB_t), 4096);
            x->trb[slotNr][i] = trb;

            // Software uses and maintains private copies of the Enqueue and Dequeue Pointers for each Transfer Ring.
            x->slots[slotNr]->endpoints[i].virtEnqTransferRingPtr = x->slots[slotNr]->endpoints[i].virtDeqTransferRingPtr = trb;
            x->slots[slotNr]->endpoints[i].TransferRingProducerCycleState = true; // PCS
            x->slots[slotNr]->endpoints[i].TransferCounter = 0; // Reset Transfer Counter
            x->slots[slotNr]->endpoints[i].timeEvent = 0;
            x->slots[slotNr]->endpoints[i].TransferRingbase = trb;

            // LinkTRB
            xhci_LinkTRB_t* linkTrb = (xhci_LinkTRB_t*)(trb + 255);
            linkTrb->RingSegmentPtrLo = paging_getPhysAddr(trb); // segment pointer
            linkTrb->IntTarget = 0;                              // intr target
            linkTrb->TC = 1;                                     // Toggle Cycle !! 4.11.5.1 Link TRB
            linkTrb->TRBtype = TRB_TYPE_LINK;                    // ID of link TRB, cf. table 131
        }
    }

    // Command Ring
    // Define the Command Ring Dequeue Pointer by programming the Command Ring Control Register (5.4.5) with a 64-bit address pointing to the starting address of the first TRB of the Command Ring.
    x->CmdRingbase = xhci_allocAligned(256 * sizeof(xhci_LinkTRB_t), 4096);
    x->virtEnqCmdRingPtr = x->CmdRingbase;

    // LinkTRB
    x->CmdRingbase[255].RingSegmentPtrLo = paging_getPhysAddr(x->CmdRingbase); // segment pointer
    x->CmdRingbase[255].TC = 1;                                                // Toggle Cycle
    x->CmdRingbase[255].TRBtype = TRB_TYPE_LINK;                               // ID of link TRB, cf. table 131

    // Command Ring Control Register (5.4.5), "crcr" — write as two 32-bit DWORDs!
    x->CmdRingProducerCycleState = true; // PCS
    {
        // [비트] 비트 0에 cycle 비트의 처음 값을 넣는다
        uint64_t crcrPhys = ((uint64_t)paging_getPhysAddr(x->CmdRingbase)) | (uint64_t)x->CmdRingProducerCycleState;
        // [비트] 주소의 아래 32비트
        x->OpRegs->crcrLo = (uint32_t)(crcrPhys & 0xFFFFFFFFULL);
        // [비트] 주소의 위 32비트
        x->OpRegs->crcrHi = (uint32_t)(crcrPhys >> 32);
    }

    xhci_configureInterrupts(x);
    xhci_prepareEventRing(x);

    // Write the USBCMD (5.4.1) to turn the host controller ON via setting the Run/Stop (R/S) bit to '1'. This operation allows the xHC to begin accepting doorbell references.
    // [비트] 실행 비트를 켠다
    x->OpRegs->command |= CMD_RUN; // set Run/Stop bit
    WaitUsingDirectPIT(100); //  IMPORTANT

    xhci_showStatus(x);
}


/*******************************************************************************************************
*                                                                                                      *
*                                              PORT CHANGE                                             *
*                                                                                                      *
*******************************************************************************************************/

/**
 *  포트에 새로 꽂힌 장치 준비하기
 *
 *  기능   : 안정될 때까지 기다리고, 포트를 다시 시작하고, 슬롯을 만들고, hc_setupUSBDevice()로 넘긴다. 실패하면 간격을 늘리며 열 번까지 시도한다
 *  입력   : x (xhci_t*) - 컨트롤러
 *           j (uint8_t) - 포트 번호 (0부터)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_XHCI] xhci_pollDisk() → xhci_detectDevice()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → [USB_XHCI] xhci_pollDisk() → xhci_detectDevice()
 *  호출하는 곳 : xhci_start(), xhci_portCheck(), xhci_pollDisk()
 *  호출하는 함수 : GetTickCount(), usb_delayMs(), xhci_portsc_preserve(), xhci_warmReset(), xhci_Enable_Slot_Command(), xhci_ringDoorbellAndWait_HC(), xhci_resetSlot(), xhci_outSlot(), xhci_Reset_Device_Command(), printf() 외 5개
 */
static void xhci_detectDevice(xhci_t* x, uint8_t j)
{
    if (j >= x->hc.rootPortCount || x->portProbeAttempts[j] >= 10) return;
    if (x->portProbeAttempts[j] >= 3 && GetTickCount() < x->portProbeNext[j]) return;
    x->portProbeAttempts[j]++;
    unsigned attemptNr = x->portProbeAttempts[j];
    // [비트] 세 번째 실패부터 2초, 4초, 8초로 두 배씩 늘리고 그 뒤에는 10초마다 시도한다
    x->portProbeNext[j] = GetTickCount() + (attemptNr < 3 ? 0U : attemptNr < 6 ? 2000U << (attemptNr - 3) : 10000U);
    xhciProbeCount++;

    // Connect debounce (USB 2.0 7.1.7.3): the connection must be stable for 100ms
    if (!x->portsDebounced)
    {
        unsigned stableMs = 0;
        for (unsigned waited = 0; waited < 500 && stableMs < 100; waited += 10)
        {
            usb_delayMs(10);
            // [비트] 꽂힌 상태가 이어진 시간을 센다. 떨어지면 처음부터 다시 센다
            stableMs = (x->OpRegs->PortReg[j].portsc & PORT_CCS) ? stableMs + 10 : 0;
        }
        if (stableMs < 100) return;
        // Contact bounce up to here belongs to this attach, not to a new one
        // [비트] CSC: 그 사이에 꽂힘 상태가 바뀌었다
        if (x->OpRegs->PortReg[j].portsc & PORT_CSC)
            // [비트] 바뀜 표시를 지운다
            x->OpRegs->PortReg[j].portsc = xhci_portsc_preserve(x->OpRegs->PortReg[j].portsc) | PORT_CSC;
    }

    // Reset port first if not already enabled (USB 3.0 SuperSpeed ports auto-enable to PED=1!)
    // After a failed attempt always: the device may have taken its new address already and then
    // no longer answers at address 0, although the port is still enabled.
    uint32_t psc = x->OpRegs->PortReg[j].portsc;
    // [비트] 아직 쓸 수 없거나 다시 시도하는 것이면 포트를 다시 시작한다
    if (!(psc & PORT_PED) || attemptNr > 1)
    {
        // [비트] PRC(다시 시작 끝) 표시를 지운다
        x->OpRegs->PortReg[j].portsc = xhci_portsc_preserve(psc) | PORT_PRC;
        // [비트] PR(비트 4)을 1로 하면 포트를 다시 시작한다
        x->OpRegs->PortReg[j].portsc = xhci_portsc_preserve(psc) | PORT_PR;
        // PR may clear before PED is asserted. Wait for the port to become usable.
        for (unsigned attempt = 0; attempt < 300; attempt++)
        {
            uint32_t state = x->OpRegs->PortReg[j].portsc;
            // [비트] 뽑혔거나, 다시 시작이 끝나 쓸 수 있게 되면 그만 기다린다
            if (!(state & PORT_CCS) || ((state & PORT_PED) && (state & PORT_PRC) && !(state & PORT_PR)))
                break;
            usb_delayMs(1);
        }
        // Clear PRC
        // [비트] PRC 표시를 지운다
        x->OpRegs->PortReg[j].portsc = xhci_portsc_preserve(x->OpRegs->PortReg[j].portsc) | PORT_PRC;
        // [비트] USB 3 포트가 쓸 수 있게 되지 않았으면 웜 리셋을 한다
        if (x->portIsUSB3[j] && !(x->OpRegs->PortReg[j].portsc & PORT_PED))
            xhci_warmReset(x, j);
    }

    psc = x->OpRegs->PortReg[j].portsc;
    // [비트] 전원이 없거나 쓸 수 없으면 실패
    if (!(psc & PORT_PP) || !(psc & PORT_PED))
    {
        // [비트] 260 = 포트를 쓸 수 없음, 259 = 전원이 없음
        xhciLastCommandError = (psc & PORT_PP) ? 260 : 259;
        return;
    }
    usb_delayMs(attemptNr > 1 ? 100 : 10); // reset recovery time (USB 2.0 7.1.7.5, TRSTRCY), more for slow devices
    // Some controllers report a connect change for the reset itself. A stale CSC would make
    // xhci_portCheck() take the working device for a replugged one.
    psc = x->OpRegs->PortReg[j].portsc;
    // [비트] 그 사이에 뽑혔으면 그만둔다
    if (!(psc & PORT_CCS)) return;
    // [비트] CSC: 꽂힘 상태가 바뀌었다
    if (psc & PORT_CSC)
        // [비트] 바뀜 표시를 지운다
        x->OpRegs->PortReg[j].portsc = xhci_portsc_preserve(psc) | PORT_CSC;

    // Allocate/Enable a device slot dynamically if this port doesn't have one yet
    if (x->portSlotLink[j].slotNr == 0xFF || x->portSlotLink[j].slotNr == 0 ||
        x->portSlotLink[j].slotNr > MAX_HC_SLOTS)
    {
        x->portSlotLink[j].cmdPtr = xhci_Enable_Slot_Command(x);
        xhci_ringDoorbellAndWait_HC(x);
        if (x->portSlotLink[j].slotNr == 0xFF || x->portSlotLink[j].slotNr == 0 ||
            x->portSlotLink[j].slotNr > MAX_HC_SLOTS)
        {
            if (!xhciLastCommandError) xhciLastCommandError = 261;
            return;
        }
        xhciSlotCount++;
        xhci_resetSlot(x, x->portSlotLink[j].slotNr);
        x->portsEnabled[j] = true;
    }

    uint8_t slotNr = x->portSlotLink[j].slotNr;
    if (xhci_outSlot(x, slotNr)->slotState > 1)
    {
        xhci_Reset_Device_Command(x, slotNr);
        xhci_ringDoorbellAndWait_HC(x);
    }

    // Speed IDs above 4 are the faster SuperSpeedPlus rates; only the slot context needs them
    // [비트] 비트 13~10 = 장치의 속도
    uint8_t portSpeed = (x->OpRegs->PortReg[j].portsc & 0x3C00) >> 10;
    usb_speed_t speed = (portSpeed > USB_SUPERSPEED) ? USB_SUPERSPEED : (usb_speed_t)portSpeed;
    printf("\nxHCI Port %u: device attached (slot=%u, speed=%u)\n", j + 1, slotNr, speed);

    xhci_InputContext_t* inputContext = x->devInputContextPtr[slotNr - 1];
    memset(inputContext, 0, sizeof(xhci_InputContext_t));
    xhci_resetSlot(x, slotNr);

    // [비트] 비트 0 = 슬롯, 비트 1 = 0번 엔드포인트의 내용을 넣는다
    inputContext->ICC.A = BIT(0) | BIT(1);
    inputContext->ICC.D = 0; // Drop flags MUST be 0 on Address Device!

    inputContext->DC.slotContext.speed             = portSpeed;
    inputContext->DC.slotContext.contextEntries    = 1;
    inputContext->DC.slotContext.rootHubPortNumber = j + 1; // ACTUAL 1-based root hub port!
    inputContext->DC.slotContext.usbDeviceAddress  = 0;

    xhci_endpointContext_t* pEP = inputContext->DC.endpointContext;
    switch (speed)
    {
        case USB_LOWSPEED: case USB_FULLSPEED: pEP[0].maxPacketSize = 8; break;
        case USB_HIGHSPEED:                    pEP[0].maxPacketSize = 64; break;
        case USB_SUPERSPEED: default:          pEP[0].maxPacketSize = 512; break;
    }

    xhci_Address_Device_Command(x, slotNr, 1); // BSR=1
    xhci_ringDoorbellAndWait_HC(x);

    xhciSetupCount++;
    hc_setupUSBDevice(&x->hc, j, speed);

    // Enumeration failed: release slot and device so that xhci_pollDisk() can try again
    // (three attempts at once, then up to ten with growing pauses).
    hc_port_t* port = x->hc.ports.data[j];
    if (port->device && !port->device->ready)
    {
        DebugLog_Write("XHCI", "ENUM_FAIL port=%u try=%u err=%u",
                       j + 1, x->portProbeAttempts[j], xhciLastCommandError);
        xhci_detachRootDevice(x, j);
    }
    else if (port->device)
    {
        if (attemptNr > 1) DebugLog_Write("XHCI", "ENUM_OK port=%u try=%u", j + 1, attemptNr);
        x->portWarmResets[j] = 0;
    }
}

/**
 *  슬롯의 전송 링을 모두 처음 상태로 되돌리기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           slotNr (uint8_t) - 슬롯 번호 (1부터)
 *  반환   : 없음
 *  주의   : 슬롯을 끈 뒤에만 불러야 한다
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_detachHubChildDevice() → xhci_destroyHubChildDevice() → xhci_resetSlotRings()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → hc_detachHubChildDevice() → xhci_destroyHubChildDevice() → xhci_resetSlotRings()
 *  호출하는 곳 : xhci_detachRootDevice(), xhci_destroyHubChildDevice()
 *  호출하는 함수 : memset(), paging_getPhysAddr()
 */
static void xhci_resetSlotRings(xhci_t* x, uint8_t slotNr)
{
    for (uint16_t i = 0; i < NUM_ENDPOINTS; i++)
    {
        xhci_xfer_NormalTRB_t* trb = x->trb[slotNr-1][i];
        memset(trb, 0, 256 * sizeof(xhci_xfer_NormalTRB_t));
        // Restore Link TRB at the end of the ring so replugged devices wrap cleanly
        xhci_LinkTRB_t* linkTrb = (xhci_LinkTRB_t*)(trb + 255);
        linkTrb->RingSegmentPtrLo = paging_getPhysAddr(trb);
        // [비트] 주소의 위 32비트
        linkTrb->RingSegmentPtrHi = (uint32_t)(((uint64_t)paging_getPhysAddr(trb)) >> 32);
        linkTrb->IntTarget = 0;
        linkTrb->TC = 1;
        linkTrb->TRBtype = TRB_TYPE_LINK;

        // Software uses and maintains private copies of the Enqueue and Dequeue Pointers for each Transfer Ring.
        xhci_endpoint_t* ep = &x->slots[slotNr-1]->endpoints[i];
        ep->virtEnqTransferRingPtr = ep->virtDeqTransferRingPtr = trb;
        ep->TransferRingProducerCycleState = true; // PCS
        ep->TransferCounter = 0; // Reset Transfer Counter
        ep->timeEvent = 0;
        ep->TransferRingbase = trb;
        ep->tdFirst = 0;
        ep->tdLast = 0;
        ep->tdOpen = false;
        ep->tdHeld = 0;
        ep->tdDone = false;
        ep->tdDataResidual = 0;
        ep->isoch = 0;
        ep->transferError = 0;
        ep->pendingTransfer = false;
    }
}

/**
 *  포트에서 뽑힌 장치 정리하기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           j (uint8_t) - 포트 번호 (0부터)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_XHCI] xhci_pollDisk() → xhci_portCheck() → xhci_detachRootDevice()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → [USB_XHCI] xhci_pollDisk() → xhci_portCheck() → xhci_detachRootDevice()
 *  호출하는 곳 : xhci_detectDevice(), xhci_portCheck()
 *  호출하는 함수 : usb_quiesceDevice(), usb_destroyHub(), printf(), xhci_Disable_Slot_Command(), xhci_ringDoorbellAndWait_HC(), memset(), xhci_resetSlotRings(), usb_destroyDevice()
 */
static void xhci_detachRootDevice(xhci_t* x, uint8_t j)
{
    hc_port_t* port = x->hc.ports.data[j];
    usb_device_t* device = port->device;

    // 1) Stop every user of the device while its slot and rings are still valid
    if (device)
    {
        usb_quiesceDevice(device);
        if (device->usbClass == 0x09)
            usb_destroyHub(device); // devices behind the hub go first
    }

    // 2) Disable the slot, so that the xHC no longer accesses the transfer buffers
    uint8_t slotNr = x->portSlotLink[j].slotNr;
    if (slotNr > 0 && slotNr <= MAX_HC_SLOTS)
    {
        printf("\nDisableSlot port: %u slot: %u", j+1, slotNr);
        xhci_Disable_Slot_Command(x, slotNr);
        xhci_ringDoorbellAndWait_HC(x);

        // released devContext (slot) to be filled by zero in Disabled State (owner: software)
        memset(x->devContextPtr[slotNr-1], 0, 32 * x->contextSize);
        xhci_resetSlotRings(x, slotNr);
    }
    x->portsEnabled[j] = false;
    x->portSlotLink[j].slotNr = 0xFF; // no valid slot
    x->portSlotLink[j].cmdPtr = 0;

    // 3) Free drivers and buffers
    if (device)
        usb_destroyDevice(device);
    port->device = 0;
    port->connected = false;
    port->port.insertedDisk = 0;
}

/**
 *  모든 포트의 상태를 확인해 꽂고 뽑은 장치 처리하기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_XHCI] xhci_pollDisk() → xhci_portCheck()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → [USB_XHCI] xhci_pollDisk() → xhci_portCheck()
 *  호출하는 곳 : xhci_pollDisk()
 *  호출하는 함수 : printf(), xhci_linkIsDead(), DebugLog_Write(), xhci_detachRootDevice(), GetTickCount(), xhci_warmReset(), xhci_detectDevice(), xhci_portsc_preserve()
 */
static void xhci_portCheck(xhci_t* x)
{


  #ifdef _XHCI_DIAGNOSIS_
    textColor(HEADLINE);
    printf("\nportCheck");
    textColor(TEXT);
  #endif

    uint8_t j;
    for (j=0; j<x->hc.rootPortCount; j++)
    {
        uint32_t status = x->OpRegs->PortReg[j].portsc;
        // [비트] CCS(비트 0): 장치가 꽂혀 있다
        bool attached = (status & PORT_CCS) != 0;
        // [비트] CSC(비트 17): 꽂힘 상태가 바뀌었다
        bool changed  = (status & PORT_CSC) != 0;
        hc_port_t* port = x->hc.ports.data[j];

        // Unplugged USB 3 devices can leave the port "connected" with a dead link. Without a
        // warm reset the port does not see the next device either.
        if (xhci_linkIsDead(x, j, status))
        {
            if (port->device)
            {
                DebugLog_Write("XHCI", "LINK_DEAD port=%u portsc=0x%X", j + 1, status);
                xhci_detachRootDevice(x, j);
            }
            if (GetTickCount() < x->portWarmRetry[j])
                continue;
            if (x->portWarmResets[j] < 3) x->portWarmResets[j]++;
            xhci_warmReset(x, j);
            x->portWarmRetry[j] = GetTickCount() + (x->portWarmResets[j] < 3 ? 200 : 5000);
            x->portProbeAttempts[j] = 0;
            // [비트] 정리한 뒤에도 꽂혀 있으면 새 장치로 준비한다
            if (x->OpRegs->PortReg[j].portsc & PORT_CCS)
                xhci_detectDevice(x, j);
            continue;
        }

        if (!attached) x->portProbeAttempts[j] = 0;
        if (changed)
            // [비트] 바뀜 표시를 지운다
            x->OpRegs->PortReg[j].portsc = xhci_portsc_preserve(status) | PORT_CSC; // clear CSC
        else if (attached || !port->device)
            continue;

        // Detached. A device that was unplugged and plugged in again between two polls shows
        // up as CSC=1 with CCS=1: the old device has to be released in that case as well.
        if (port->device || (x->portSlotLink[j].slotNr > 0 && x->portSlotLink[j].slotNr <= MAX_HC_SLOTS))
        {
            DebugLog_Write("XHCI", "PORT_DETACH port=%u slot=%u portsc=0x%X",
                           j + 1, x->portSlotLink[j].slotNr, status);
            printf("Port: %u, device detached", j+1);
            if (port->device && port->device->ready)
                x->portProbeAttempts[j] = 0; // it worked before: the replugged device gets new attempts
            xhci_detachRootDevice(x, j);
        }

        if (attached)
        {
            DebugLog_Write("XHCI", "PORT_ATTACH port=%u portsc=0x%X", j + 1, status);
            xhci_detectDevice(x, j);
        }
    }
}


/*******************************************************************************************************
*                                                                                                      *
*                                  Command & Transfer Ring Management                                  *
*                                                                                                      *
*******************************************************************************************************/

/**
 *  명령 링에 명령 넣기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           pCmd (xhci_LinkTRB_t*) - 명령
 *  반환   : xhci_LinkTRB_t* - 링에 넣은 위치
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → xhci_pollTransfer() → xhci_recoverHaltedEndpoint() → xhci_enqueueCommand()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → xhci_receiveBulk() → xhci_stopAndFlushEndpoint() → xhci_enqueueCommand()
 *  호출하는 곳 : xhci_Enable_Slot_Command(), xhci_Disable_Slot_Command(), xhci_Address_Device_Command(), xhci_recoverHaltedEndpoint(), xhci_stopAndFlushEndpoint(), xhci_Configure_Endpoint_Command(), xhci_Evaluate_Context_Command(), xhci_Reset_Device_Command()
 *  호출하는 함수 : printf(), paging_getPhysAddr(), usb_lock(), memcpy(), showCounter()
 */
static xhci_LinkTRB_t* xhci_enqueueCommand(xhci_t* x, xhci_LinkTRB_t* pCmd)
{
  #ifdef _XHCI_DIAGNOSIS_
    textColor(HEADLINE);
    printf("\nenqueueCommand at phys: ");
    textColor(LIGHT_BLUE);
    printf("%X", paging_getPhysAddr(x->virtEnqCmdRingPtr));
    textColor(TEXT);
  #endif

    // [FIX] 명령 링 직렬화. 모든 enqueue는 같은 태스크의 xhci_ringDoorbellAndWait_HC()와
    // 짝을 이루며, 그 함수 끝에서 해제된다(재귀 뮤텍스라 연속 명령/제어 전송 중첩 허용).
    // 기존에는 장치 열거·LED 요청·디스크 오류 복구가 동시에 명령 링 enqueue 포인터와
    // CmdPending 카운터를 건드려 링이 깨지거나 남의 명령 완료를 자기 것으로 오인할 수 있었다.
    usb_lock(&x->ringLock);

    x->cmdPhys = paging_getPhysAddr(x->virtEnqCmdRingPtr);
    pCmd->cycle = x->CmdRingProducerCycleState;
    memcpy(x->virtEnqCmdRingPtr, pCmd, sizeof(xhci_LinkTRB_t));

    xhci_LinkTRB_t* CmdRingPtr = x->virtEnqCmdRingPtr;

    x->virtEnqCmdRingPtr++;
    x->CmdCounter++;
    // One command at a time: a completion that arrives after CMD_TIMEOUT must not be
    // taken for the completion of the next command (see TRB_EVENT_CMD_COMPLETE).
    __atomic_store_n(&x->CmdPending, 1, __ATOMIC_RELEASE);
    showCounter(x, 0);

    // Found end of ring, goto start
    if (x->virtEnqCmdRingPtr->TRBtype == TRB_TYPE_LINK)
    {
        __asm__ volatile("sfence" ::: "memory");
        x->virtEnqCmdRingPtr->cycle = x->CmdRingProducerCycleState;
        x->virtEnqCmdRingPtr = x->CmdRingbase;
        x->CmdRingProducerCycleState = !x->CmdRingProducerCycleState;
    }
    return CmdRingPtr;
}

/**
 *  명령 링의 끝 표시하기
 *
 *  기능   : 다음 칸의 cycle 비트를 지금과 반대로 해서 컨트롤러가 더 읽지 않게 한다
 *  입력   : x (xhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → xhci_pollTransfer() → xhci_recoverHaltedEndpoint() → xhci_setEnqueueCommandPtr()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → xhci_receiveBulk() → xhci_stopAndFlushEndpoint() → xhci_setEnqueueCommandPtr()
 *  호출하는 곳 : xhci_Enable_Slot_Command(), xhci_Disable_Slot_Command(), xhci_Address_Device_Command(), xhci_recoverHaltedEndpoint(), xhci_stopAndFlushEndpoint(), xhci_Configure_Endpoint_Command(), xhci_Evaluate_Context_Command(), xhci_Reset_Device_Command()
 *  호출하는 함수 : printf(), memcpy()
 */
static void xhci_setEnqueueCommandPtr(xhci_t* x)
{
  #ifdef _XHCI_DIAGNOSIS_
    textColor(HEADLINE);
    printf("\nsetEnqueueCommandPtr");
    textColor(TEXT);
  #endif

    xhci_LinkTRB_t cmd = { 0 };
    cmd.cycle = !x->CmdRingProducerCycleState; // The Enq Ptr is defined by a Cycle bit transition.
    memcpy(x->virtEnqCmdRingPtr, &cmd, sizeof(xhci_LinkTRB_t));
}

/**
 *  도어벨 누르기 (새 일이 있다고 알림)
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           slotNr (uint8_t) - 슬롯 번호. 0이면 명령 링
 *           target (uint8_t) - 엔드포인트 번호
 *           streamID (uint16_t) - 스트림 번호 (쓰지 않아 0)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → xhci_pollTransfer() → xhci_ringDoorbell_Device()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → xhci_scheduleTransfer() → xhci_ringDoorbell_Device()
 *  호출하는 곳 : xhci_ringDoorbellAndWait_HC(), xhci_scheduleTransfer(), xhci_pollTransfer(), xhci_armReceive()
 *  호출하는 함수 : printf()
 */
static void xhci_ringDoorbell_Device(xhci_t* x, uint8_t slotNr, uint8_t target, uint16_t streamID)
{
  #ifdef _XHCI_DIAGNOSIS_
    textColor(HEADLINE);
    printf("\nringDoorbell_Device slot: %u target: %u streamID: %u time: %u", slotNr, target, streamID, 0);
    textColor(TEXT);
  #endif

    __asm__ volatile("mfence" ::: "memory");
    // [비트] 비트 7~0 = 엔드포인트, 비트 31~16 = 스트림 번호
    x->DoorbellRegs[slotNr].dword = (target | (streamID<<16));
}

/**
 *  명령을 시작시키고 끝날 때까지 기다리기 (5초까지)
 *
 *  기능   : 시간이 넘으면 명령 링을 멈추고 다시 쓸 수 있게 만든다
 *  입력   : x (xhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → xhci_pollTransfer() → xhci_recoverHaltedEndpoint() → xhci_ringDoorbellAndWait_HC()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_setupTransaction() → xhci_setupTransaction() → xhci_ringDoorbellAndWait_HC()
 *  호출하는 곳 : xhci_detectDevice(), xhci_detachRootDevice(), xhci_updateEndpointInformation(), xhci_recoverHaltedEndpoint(), xhci_stopAndFlushEndpoint(), xhci_configureHubSlot(), xhci_setupHubChildDevice(), xhci_destroyHubChildDevice() 외 2곳
 *  호출하는 함수 : usb_delayMs(), xhci_ringDoorbell_Device(), GetTickCount(), xhci_parseEvents(), DebugLog_Write(), paging_getPhysAddr(), Schedule(), usb_unlock()
 */
static void xhci_ringDoorbellAndWait_HC(xhci_t* x)
{
    xhci_ringDoorbell_Device(x, 0, 0, 0); // 4.7, 4.6.1, 5.6

    QWORD startTick = GetTickCount();
    unsigned loops = 0;
    while (__atomic_load_n(&x->CmdPending, __ATOMIC_ACQUIRE) > 0)
    {
        // Actively poll Event Ring so commands complete immediately even before IRQs settle
        // [비트] EINT(이벤트 있음)는 1을 쓰면 지워진다
        if (x->OpRegs->status & STS_EINT)
            x->OpRegs->status = STS_EINT;
        xhci_parseEvents(x);
        if (__atomic_load_n(&x->CmdPending, __ATOMIC_ACQUIRE) == 0)
            break;

        if (GetTickCount() - startTick >= 5000 || loops >= 500000)
        {
            DebugLog_Write("XHCI", "CMD_TIMEOUT pending=%u status=0x%X cmdCnt=%u evtCnt=%u dt=%lums loops=%u",
                           (unsigned)__atomic_load_n(&x->CmdPending, __ATOMIC_RELAXED),
                           x->OpRegs->status, x->CmdCounter, x->EvtCounter,
                           GetTickCount() - startTick, loops);
            xhciLastCommandError = 256;
            // The controller still works on the command and would never start another one:
            // abort it (4.6.1.2) and let the ring go on behind it.
            {
                // [비트] 비트 0에 cycle 비트를 넣는다
                uint64_t next = (uint64_t)paging_getPhysAddr(x->virtEnqCmdRingPtr) | (x->CmdRingProducerCycleState ? 1U : 0U);
                // [비트] CA(비트 2)를 1로 하면 하던 명령을 취소한다
                x->OpRegs->crcrLo = (uint32_t)next | BIT(2); // CA
                // [비트] 주소의 위 32비트
                x->OpRegs->crcrHi = (uint32_t)(next >> 32);
                // [비트] CRR(비트 3)이 0이 되면 링이 멈춘 것이다
                XHCI_WAIT_MS(!(x->OpRegs->crcrLo & BIT(3)), 1000);
                xhci_parseEvents(x); // "aborted" and "ring stopped" events
                // [비트] 멈췄으면 다음 칸부터 다시 읽게 한다
                if (!(x->OpRegs->crcrLo & BIT(3)))
                {
                    x->OpRegs->crcrLo = (uint32_t)next;
                    // [비트] 주소의 위 32비트
                    x->OpRegs->crcrHi = (uint32_t)(next >> 32);
                }
            }
            __atomic_store_n(&x->CmdPending, 0, __ATOMIC_RELEASE);
            break;
        }
        if (loops > 2000)
            Schedule();
        else
            __asm__ volatile("pause");
        loops++;
    }

    // [FIX] xhci_enqueueCommand()에서 잡은 명령 링 락 해제
    usb_unlock(&x->ringLock);
}

/**
 *  전송 링에 TRB 하나 넣기
 *
 *  기능   : 전송의 첫 칸은 cycle 비트를 반대로 넣어 두고, 전송 전체가 준비된 뒤에 바로잡는다
 *  입력   : x (xhci_t*) - 컨트롤러
 *           pTransfer (xhci_xfer_NormalTRB_t*) - 넣을 TRB
 *           slotNr (uint8_t) - 슬롯 번호 (1부터)
 *           DCI (uint8_t) - 엔드포인트 번호 (1 = 제어, 짝수 = 보내기, 홀수 = 받기)
 *  반환   : xhci_xfer_NormalTRB_t* - 링에 넣은 위치
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → xhci_pollTransfer() → xhci_enqueueTransfer()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_outTransaction() → xhci_outTransaction() → xhci_enqueueTransfer()
 *  호출하는 곳 : xhci_setupTransaction(), xhci_inTransaction(), xhci_outTransaction(), xhci_pollTransfer(), xhci_armReceive()
 *  호출하는 함수 : printf(), paging_getPhysAddr(), memcpy(), showCounter(), DebugLog_Write()
 */
static xhci_xfer_NormalTRB_t* xhci_enqueueTransfer(xhci_t* x, xhci_xfer_NormalTRB_t* pTransfer, uint8_t slotNr, uint8_t DCI)
{
  #ifdef _XHCI_DIAGNOSIS_
    textColor(HEADLINE);
    printf("\nsetEnqueueTransfer DCI: %u EnqPtr: %X (%X)", DCI, x->slots[slotNr-1]->endpoints[DCI-1].virtEnqTransferRingPtr, paging_getPhysAddr(x->slots[slotNr-1]->endpoints[DCI-1].virtEnqTransferRingPtr));
    textColor(TEXT);
  #endif

    // The xHC may look for the next TRB on its own, without a doorbell. So the first TRB of a
    // transfer gets the wrong cycle bit until the whole transfer is on the ring: when the xHC
    // took it before IOC was set, the transfer was carried out but its end was never reported.
    bool firstTRB = false;

    // Register the TRB as part of the current transfer before the xHC can see it
    {
        xhci_endpoint_t* ep = &x->slots[slotNr-1]->endpoints[DCI-1];
        uint64_t trbPhys = (uint64_t)paging_getPhysAddr(ep->virtEnqTransferRingPtr);
        if (!ep->tdOpen)
        {
            ep->tdDone = false;
            ep->tdDataResidual = 0;
            ep->tdFirst = trbPhys;
            ep->tdOpen = true;
            ep->tdHeld = ep->virtEnqTransferRingPtr;
            ep->tdHeldCycle = ep->TransferRingProducerCycleState;
            firstTRB = true;
        }
        ep->tdLast = trbPhys;
    }

    // [FIX] 유효한 cycle 비트를 가진 TRB를 링에 쓰기 '전에' pendingTransfer를 세운다.
    __atomic_store_n(&x->slots[slotNr-1]->endpoints[DCI-1].pendingTransfer, true, __ATOMIC_RELEASE);

    pTransfer->cycle = x->slots[slotNr-1]->endpoints[DCI-1].TransferRingProducerCycleState;
    xhci_xfer_NormalTRB_t* destination = x->slots[slotNr-1]->endpoints[DCI - 1].virtEnqTransferRingPtr;
    // xHCI 4.11.1.1: write DWORDs 0..2 first, then DWORD 3 (containing cycle bit) last.
    uint32_t srcDw[4];
    memcpy(srcDw, pTransfer, sizeof(srcDw));
    volatile uint32_t* dstDw = (volatile uint32_t*)(uintptr_t)destination;
    dstDw[0] = srcDw[0];
    dstDw[1] = srcDw[1];
    dstDw[2] = srcDw[2];
    __asm__ volatile("sfence" ::: "memory");
    // [비트] 첫 칸이면 비트 0(cycle)을 뒤집어 컨트롤러가 아직 읽지 못하게 한다
    dstDw[3] = firstTRB ? srcDw[3] ^ 1U : srcDw[3];

    x->slots[slotNr-1]->endpoints[DCI-1].virtEnqTransferRingPtr++;
    x->slots[slotNr-1]->endpoints[DCI-1].TransferCounter++;
    showCounter(x, slotNr);

    // Found end of ring, goto start
    if (x->slots[slotNr-1]->endpoints[DCI-1].virtEnqTransferRingPtr->TRBtype == TRB_TYPE_LINK)
    {
        __asm__ volatile("sfence" ::: "memory");
        x->slots[slotNr-1]->endpoints[DCI-1].virtEnqTransferRingPtr->cycle = x->slots[slotNr-1]->endpoints[DCI-1].TransferRingProducerCycleState;
        x->slots[slotNr-1]->endpoints[DCI-1].virtEnqTransferRingPtr = x->slots[slotNr-1]->endpoints[DCI-1].TransferRingbase;
        x->slots[slotNr-1]->endpoints[DCI-1].TransferRingProducerCycleState = !x->slots[slotNr-1]->endpoints[DCI-1].TransferRingProducerCycleState;
        uint32_t xferCnt = x->slots[slotNr-1]->endpoints[DCI-1].TransferCounter;
        if (xferCnt == 255 || (xferCnt % (x->slots[slotNr-1]->endpoints[DCI-1].isoch ? 1020000 : 10200)) == 0)
        {
            DebugLog_Write("XHCI", "RING_WRAP slot=%u dci=%u cnt=%u pcs=%u",
                           slotNr, DCI, xferCnt,
                           x->slots[slotNr-1]->endpoints[DCI-1].TransferRingProducerCycleState ? 1 : 0);
        }
    }
    return destination;
}

/**
 *  전송 링의 끝을 표시하고 전송을 컨트롤러에 넘기기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           slotNr (uint8_t) - 슬롯 번호 (1부터)
 *           DCI (uint8_t) - 엔드포인트 번호 (1 = 제어, 짝수 = 보내기, 홀수 = 받기)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → xhci_pollTransfer() → xhci_setEnqueueTransferPtr()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → xhci_scheduleTransfer() → xhci_setEnqueueTransferPtr()
 *  호출하는 곳 : xhci_scheduleTransfer(), xhci_pollTransfer(), xhci_armReceive()
 *  호출하는 함수 : printf(), memcpy()
 */
static void xhci_setEnqueueTransferPtr(xhci_t* x, uint8_t slotNr, uint8_t DCI)
{
  #ifdef _XHCI_DIAGNOSIS_
    textColor(HEADLINE);
    printf("\nsetEnqueueTransferPtr");
    textColor(TEXT);
  #endif

    xhci_xfer_NormalTRB_t transfer = {0};
    transfer.cycle = !x->slots[slotNr - 1]->endpoints[DCI - 1].TransferRingProducerCycleState; // Enq Ptr is marked in the Transfer Ring itself by a transition of the Cycle bit.
    memcpy(x->slots[slotNr - 1]->endpoints[DCI - 1].virtEnqTransferRingPtr, &transfer, sizeof(xhci_xfer_NormalTRB_t));

    xhci_endpoint_t* ep = &x->slots[slotNr - 1]->endpoints[DCI - 1];
    if (ep->tdHeld)
    {
        volatile uint32_t* dw = (volatile uint32_t*)(uintptr_t)ep->tdHeld;
        __asm__ volatile("sfence" ::: "memory");
        // [비트] 첫 칸의 비트 0(cycle)을 올바른 값으로 바꾸면 컨트롤러가 전송 전체를 읽을 수 있다
        dw[3] = (dw[3] & ~1U) | (ep->tdHeldCycle ? 1U : 0U);
        ep->tdHeld = 0;
    }
}


/*******************************************************************************************************
*                                                                                                      *
*                                           PREPARE SLOTS & ENDPOINTS                                  *
*                                                                                                      *
*******************************************************************************************************/

/**
 *  주소 정하기 명령에 넣을 입력 컨텍스트를 기본값으로 만들기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           slotNr (uint8_t) - 슬롯 번호 (1부터)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_XHCI] xhci_pollDisk() → xhci_detectDevice() → xhci_resetSlot()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → [USB_XHCI] xhci_pollDisk() → xhci_detectDevice() → xhci_resetSlot()
 *  호출하는 곳 : xhci_detectDevice(), xhci_setupHubChildDevice()
 *  호출하는 함수 : paging_getPhysAddr()
 */
static void xhci_resetSlot(xhci_t* x, uint8_t slotNr)
{
    // 6.2.2.1 Address Device Command Usage
    /*The Input Slot Context is considered 'valid' by the Address Device Command if:
    1) the Route String field defines a valid route string,
    2) the Speed field identifies the speed of the device,
    3) the Context Entries field is set to '1' (i.e. Only the Control Endpoint Context is valid),
    4) the value of the Root Hub Port Number field is between 1 and MaxPorts,
    5) if the device is LS/FS and connected through a HS hub, then the TT Hub Slot ID field references a Device Slot that is assigned to the HS hub,
    the MTT field indicates whether the HS hub supports Multi-TTs, and the TT Port Number field indicates the correct TT port number on the HS hub,
    else these fields are cleared to '0'.
    6) the Interrupter Target field set to a valid value, and
    7) all other fields are cleared to '0'.*/

    xhci_InputContext_t* inputContext = x->devInputContextPtr[slotNr-1];
    inputContext->ICC.A = 0;
    // [비트] 비트 0 = 슬롯의 내용을 넣는다
    inputContext->ICC.A |= BIT(0); // 4.3.3 Device Slot Initialization
    // [비트] 비트 1 = 0번 엔드포인트의 내용을 넣는다
    inputContext->ICC.A |= BIT(1); // These flags indicate that the Slot Context and the Endpoint 0 Context
                                                    // of the Input Context are affected by the command.
    // [비트] 넣지 않는 나머지는 모두 빼는 것으로 표시한다
    inputContext->ICC.D = ~inputContext->ICC.A;

    xhci_slotContext_t* pSlot = &(inputContext->DC.slotContext);
    if (pSlot)
    {
        // To access a device attached directly to a Root Hub port, the Route String shall equal 占쏙옙占쏙옙
        // and the Root Hub Port Number shall indicate the specific Root Hub port to use.
        pSlot->routeString       = 0;      // 1)
        pSlot->speed             = 3;      // 2)
        pSlot->contextEntries    = 1;      // 3)
        pSlot->rootHubPortNumber = slotNr; // 4)
        pSlot->interrupterTarget = 0;      // 6)

        pSlot->MTT = 0, // MTT is set to '1' by software if this is a High-speed hub (Speed = 占쏙옙占쏙옙and Hub = 占쏙옙占쏙옙
        pSlot->hub = 0; // set to '1' by software if this device is a USB hub, or '0' if it is a USB function.

        pSlot->usbDeviceAddress = 0;    // As Input, software shall initialize the field to '0'
    }

    /* 6.2.3.1 Address Device Command Usage (rev. 1.1)
    The Input Endpoint 0 Context is considered 'valid' by the Address Device Command if:
    1) the EP Type field = Control,
    2) the values of the Max Packet Size, Max Burst Size, and the Interval are considered within range for endpoint type and the speed of the device,
    3) the TR Dequeue Pointer field points to a valid Transfer Ring,
    4) the DCS field = '1',
    5) the MaxPStreams field = '0' and
    6) all other fields are within the valid range of values.
    */

    xhci_endpointContext_t* pEP = inputContext->DC.endpointContext; // pEP[0] is for EP0
    if (pEP)
    {
        pEP[0].epState = 0;        // As Input, this field is initialized to '0' by software.
        pEP[0].epType = 4;         // Control
        pEP[0].maxPacketSize = 8;  // not 512! The default maximum packet size for the Default Control Endpoint, as function of the PORTSC Port Speed field. HS = 64, SS = 512.
        pEP[0].maxBurstSize = 0;   // max number of consecutive USB transactions that should be executed per scheduling opportunity.
                                    // This is a 'zero-based' value, where 0 to 15 represents burst sizes of 1 to 16, respectively.

        //????????
        // [비트] TR 위치 칸은 비트 4부터 시작한다 (주소는 16의 배수)
        pEP[0].TRdequeuePtrLo = paging_getPhysAddr(x->slots[slotNr-1]->endpoints[0].virtDeqTransferRingPtr) >> 4; // Start address of first segment of the Default Control EP Transfer (bits 63:4 !!)
        pEP[0].TRdequeuePtrHi = 0;
        pEP[0].interval = 0;       // The Interval field defines the Interval for polling endpoint for data transfers, expressed in 125 us units.
                                    // For SuperSpeed bulk and control endpoints, the Interval field shall not be used by the xHC.
        pEP[0].maxPStreams = 0;    // 占쏙옙占쏙옙indicates that Streams are not supported by this endpoint and the Endpoint Context TR Dequeue Pointer field references a Transfer Ring.
        pEP[0].mult = 0;           // This field shall be 占쏙옙占쏙옙for all endpoint types except for SS Isochronous.
        pEP[0].errCount = 3;       // 3;
        pEP[0].dcs = 1;            // This field shall be 占쏙옙占쏙옙if MaxPStreams > 占쏙옙占쏙옙
        pEP[0].averageTRBLenghth = 8; // ??? The value of this field shall be greater than 占쏙옙占쏙옙
    }
}

/**
 *  포트와 슬롯의 연결 정보 비우기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → xhci_install() → xhci_start() → xhci_prepareSlotsForControlTransfers()
 *  호출하는 곳 : xhci_start()
 */
static void xhci_prepareSlotsForControlTransfers(xhci_t* x)
{
    uint8_t j = 0;
    for (j = 0; j < MAX_HC_PORTS; j++)
    {
        x->portSlotLink[j].slotNr = 0xFF;
        x->portSlotLink[j].cmdPtr = 0;
        x->portsEnabled[j] = false;
        x->portProbeAttempts[j] = 0;
    }
}

/**
 *  엔드포인트 하나의 설정을 입력 컨텍스트에 적기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           slotNr (uint8_t) - 슬롯 번호 (1부터)
 *           ep (usb_endpoint_t*) - 엔드포인트
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → … → usb_sendSCSICommand() → usb_clearFeatureHALT() → xhci_resetEndpointToggle() → xhci_reconfigureEndpoint() → updateEndpointInformation()
 *           또는 부트로더 → START → Main() → … → [gs_vstPrograms] CameraAppTask() → USB_Video_StartStream() → video_start_stream() → xhci_reconfigureEndpoint() → updateEndpointInformation()
 *  호출하는 곳 : xhci_updateEndpointInformation(), xhci_reconfigureEndpoint()
 *  호출하는 함수 : printf(), calculateDCI(), paging_getPhysAddr()
 */
static void updateEndpointInformation(xhci_t* x, uint8_t slotNr, usb_endpoint_t* ep)
{
  #ifdef _XHCI_DIAGNOSIS_
    printf("\nendpoint %u: mps=%u, interval=%u, type=%u", ep->address, ep->mps, ep->interval, ep->type);
  #endif
    uint8_t DCI = calculateDCI(ep);
    // [비트] 이 엔드포인트의 내용을 넣는다는 표시
    x->devInputContextPtr[slotNr-1]->ICC.A |= BIT(DCI);

    xhci_endpointContext_t* pEP = x->devInputContextPtr[slotNr-1]->DC.endpointContext;
    if (pEP) // cf. 4.8.2.3 Bulk Endpoints
    {
        pEP[DCI - 1].epState = 0; // As Input, this field is initialized to '0' by software.
        switch (ep->type)
        {
            case EP_CONTROL:
                pEP[DCI - 1].epType = 4;
                break;
            case EP_ISOCHRONOUS:
                pEP[DCI - 1].epType = 1;
                break;
            case EP_BULK:
                pEP[DCI - 1].epType = 2;
                break;
            case EP_INTERRUPT:
                pEP[DCI - 1].epType = 3;
                break;
        }
        if (ep->dir == EP_IN)
            pEP[DCI - 1].epType += 4;
        uint16_t rawMps  = ep->mps;
        // [비트] 비트 10~0 = 최대 패킷 크기
        uint16_t baseMps = rawMps & 0x07FFU;
        uint8_t  burst   = (ep->type == EP_ISOCHRONOUS || ep->type == EP_INTERRUPT)
                           // [비트] 비트 12~11 = 한 번에 더 보낼 수 있는 패킷 수
                           ? (uint8_t)((rawMps >> 11) & 0x03U) : 0;
        if (x->devInputContextPtr[slotNr-1]->DC.slotContext.speed >= USB_SUPERSPEED)
        {
            if (ep->type == EP_CONTROL)
                baseMps = 512;
            else if (ep->maxBurst > 0 && ep->maxBurst <= 15)
                burst = ep->maxBurst;
        }
        if (baseMps == 0) baseMps = 8;
        pEP[DCI - 1].maxPacketSize = baseMps;
        if (ep->type == EP_INTERRUPT || ep->type == EP_ISOCHRONOUS)
            pEP[DCI - 1].maxESITPayload = (uint16_t)(baseMps * (burst + 1));
        // This is a zero-based value, where 0 to 15 represents burst sizes of 1 to 16, respectively.
        pEP[DCI - 1].maxBurstSize = burst;

        //???????????
        uint64_t trDeqPhys = (uint64_t)paging_getPhysAddr(x->slots[slotNr-1]->endpoints[DCI - 1].virtEnqTransferRingPtr);
        // [비트] 주소의 비트 31~4
        pEP[DCI - 1].TRdequeuePtrLo = (uint32_t)(trDeqPhys >> 4);

      #ifdef _XHCI_DIAGNOSIS_
        textColor(IMPORTANT);
        // [비트] 비트 4부터 적힌 값을 주소로 되돌린다
        printf("\npEP[%u].TRdequeuePtrLo (32bit): virt: %X phys: %X", DCI-1, paging_getVirtAddr(pEP[DCI-1].TRdequeuePtrLo<<4), pEP[DCI-1].TRdequeuePtrLo<<4);
        textColor(TEXT);
      #endif

        // [비트] 주소의 위 32비트
        pEP[DCI - 1].TRdequeuePtrHi = (uint32_t)(trDeqPhys >> 32);
        // For SuperSpeed bulk and control endpoints, the Interval field shall not be used by the xHC.
        pEP[DCI - 1].interval = ep->interval; // The Interval field defines the Interval for polling endpoint for data transfers, expressed in 125 us units.
        pEP[DCI - 1].maxPStreams = 0; // '0' indicates that Streams are not supported by this endpoint and the Endpoint Context TR Dequeue Pointer field references a Transfer Ring.
        pEP[DCI - 1].mult = 0;        // This field shall be '0' for all endpoint types except for SS Isochronous.
        pEP[DCI - 1].errCount = (ep->type == EP_ISOCHRONOUS) ? 0 : 3;
        pEP[DCI - 1].dcs = x->slots[slotNr-1]->endpoints[DCI - 1].TransferRingProducerCycleState ? 1 : 0;
        pEP[DCI - 1].averageTRBLenghth = (ep->type == EP_ISOCHRONOUS)
                                         ? (uint16_t)(baseMps * (burst + 1))
                                         : (ep->type == EP_CONTROL ? 8 : (uint16_t)baseMps);
    }
}

/**
 *  주기적인 엔드포인트의 간격을 xHCI의 단위로 바꾸기
 *
 *  기능   : xHCI는 간격을 125us x 2^n의 n으로 적는다
 *  입력   : dev (const usb_device_t*) - USB 장치
 *           ep (const usb_endpoint_t*) - 엔드포인트
 *  반환   : unsigned - n
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → … → usb_sendSCSICommand() → usb_clearFeatureHALT() → xhci_resetEndpointToggle() → xhci_reconfigureEndpoint() → xhci_periodic_interval()
 *           또는 부트로더 → START → Main() → … → [gs_vstPrograms] CameraAppTask() → USB_Video_StartStream() → video_start_stream() → xhci_reconfigureEndpoint() → xhci_periodic_interval()
 *  호출하는 곳 : xhci_updateEndpointInformation(), xhci_reconfigureEndpoint()
 */
static unsigned xhci_periodic_interval(const usb_device_t* dev, const usb_endpoint_t* ep)
{
    unsigned interval = ep->interval;
    if (!interval) interval = 1;
    if (ep->type == EP_ISOCHRONOUS && dev->speed == USB_FULLSPEED)
    {
        // xHCI Table 6-12: Full-Speed Isoch bInterval (1..16) is 2^(bInterval-1) ms frames
        // = 2^(bInterval-1)*8 microframes -> xHCI Interval = bInterval + 2 (range 3..18).
        if (interval > 16) interval = 16;
        return interval + 2;
    }
    if (ep->type == EP_INTERRUPT &&
        (dev->speed == USB_FULLSPEED || dev->speed == USB_LOWSPEED))
    {
        // Full/low-speed interrupt bInterval is in frames, not an exponent.
        unsigned microframes = interval * 8;
        unsigned exponent = 0;
        // [비트] 2로 몇 번 나눌 수 있는지 센다 (2를 밑으로 하는 로그)
        while ((microframes >>= 1) != 0) exponent++;
        return exponent;
    }
    if (interval > 16) interval = 16;
    return interval - 1;
}

/**
 *  장치의 모든 엔드포인트를 컨트롤러에 설정하기
 *
 *  기능   : 구성 디스크립터를 읽은 뒤와 0번 엔드포인트의 최대 크기가 바뀌었을 때 불린다
 *  입력   : hc_port (hc_port_t*) - 장치가 꽂힌 포트
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → hc_setupHubChildDevice() → usb_setupDevice() → usb_getConfigDescriptor() → hc_updateEndpointInformation() → xhci_updateEndpointInformation()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_getConfigDescriptor() → hc_updateEndpointInformation() → xhci_updateEndpointInformation()
 *  호출하는 곳 : hc_updateEndpointInformation()
 *  호출하는 함수 : calculateDCI(), updateEndpointInformation(), xhci_periodic_interval(), xhci_Evaluate_Context_Command(), xhci_ringDoorbellAndWait_HC()
 */
void xhci_updateEndpointInformation(hc_port_t* hc_port)
{
    xhci_t* x = (xhci_t*)hc_port->hc;
    uint8_t portNr = (uint8_t)(size_t)hc_port->data;
    if (portNr == 0 || portNr > MAX_HC_PORTS)
        return;
    uint8_t slotNr = x->portSlotLink[portNr-1].slotNr;
    if (slotNr == 0 || slotNr == 0xFF || slotNr > MAX_HC_SLOTS)
        return;

    xhci_InputContext_t* inputContext = x->devInputContextPtr[slotNr-1];
    inputContext->DC.slotContext.contextEntries = 0;
    inputContext->DC.slotContext.interrupterTarget = 0;

    /*
    The Add Context flag A1 and Drop Context flags D0 and D1 of the Input Control Context (in the Input
    Context) shall be cleared to '0'. Endpoint 0 Context does not apply to the Configure Endpoint Command
    and shall be ignored by the xHC. A0 shall be set to '1' and refer to section 6.2.2.2 for the Slot Context fields
    used by the Configure Endpoint Command.
    */
    inputContext->ICC.A = 0;
    // [비트] 비트 0 = 슬롯의 내용을 넣는다
    inputContext->ICC.A |= BIT(0);
    // [비트] 비트 1(0번 엔드포인트)은 이 명령에서 쓰지 않는다
    inputContext->ICC.A &= ~BIT(1); //EP0

    usb_device_t* dev = hc_port->device;
    if (dev)
    {
    	element* el;
        for (el = dev->endpoints.head; el; el = el->next)
        {
            usb_endpoint_t* ep = el->data;
            // The UASP pipes of a disk are an alternate setting that is never selected
            if (ep->interface && ep->interface->descriptor.interfaceClass == 0x08 &&
                ep->interface->descriptor.alternateSetting != 0)
                continue;
            inputContext->DC.slotContext.contextEntries = max(inputContext->DC.slotContext.contextEntries, calculateDCI(ep));

            updateEndpointInformation(x, slotNr, ep);
            {
                uint8_t dci = calculateDCI(ep);
                xhci_endpointContext_t* pEP = inputContext->DC.endpointContext;
                if (ep->type == EP_BULK || ep->type == EP_CONTROL)
                    pEP[dci - 1].interval = 0;
                else
                    pEP[dci - 1].interval = xhci_periodic_interval(dev, ep);
                if (pEP[dci - 1].averageTRBLenghth == 0)
                    pEP[dci - 1].averageTRBLenghth = 8;
            }
        }
    }

    inputContext->ICC.D = 0; // Drop flags MUST be 0 when adding endpoints!
    // Evaluate Context only evaluates Slot + EP0; Configure Endpoint (on SET_CONFIGURE) adds Bulk/Int/Isoch endpoints!
    uint8_t savedEntries = inputContext->DC.slotContext.contextEntries;
    uint32_t savedAdd = inputContext->ICC.A;
    inputContext->DC.slotContext.contextEntries = 1;
    // [비트] 슬롯과 0번 엔드포인트의 내용만 넣는다
    inputContext->ICC.A = BIT(0) | BIT(1);
    xhci_Evaluate_Context_Command(x, slotNr);
    xhci_ringDoorbellAndWait_HC(x);
    // Restore Add flags (Slot + non-EP0 endpoints) and contextEntries for Configure Endpoint on SET_CONFIGURE
    inputContext->DC.slotContext.contextEntries = (savedEntries > 0) ? savedEntries : 1;
    // [비트] 0번 엔드포인트를 빼고 나머지 표시를 되돌린다
    inputContext->ICC.A = (savedAdd | BIT(0)) & ~BIT(1);
}


/*******************************************************************************************************
*                                                                                                      *
*                                            Event-Ring and Interrupters                               *
*                                                                                                      *
*******************************************************************************************************/

/**
 *  이벤트 링을 만들고 인터럽트 켜기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → usb_hc_install() → xhci_install() → xhci_start() → xhci_startHC() → xhci_prepareEventRing()
 *  호출하는 곳 : xhci_startHC()
 *  호출하는 함수 : xhci_allocAligned(), paging_getPhysAddr(), pci_switchToMSI(), WaitUsingDirectPIT()
 */
static void xhci_prepareEventRing(xhci_t* x)
{
    // Initialize each active interrupter by:
    // Defining the Event Ring: (4.9.4), allocate and initialize the Event Ring Segment(s).
    x->evtSegmentSize    = 256; // at least 16!
    x->evtNumberSegments =   1;

    void* EvtRingSegment = xhci_allocAligned(x->evtSegmentSize * sizeof(xhci_eventTRB_t), 4096);
    x->EvtRingbase = (xhci_eventTRB_t*)EvtRingSegment;

    // Allocate the Event Ring Segment Table (ERST) (6.5).
    // Initialize ERST table entries to point to and to define the size (in TRBs) of the respective Event Ring Segment.
    xhci_eventRingSegmentTableEntry_t* EvtRingSegmentEntry = xhci_allocAligned(sizeof(xhci_eventRingSegmentTableEntry_t), 64);
    EvtRingSegmentEntry->physBaseAddressLo = paging_getPhysAddr(EvtRingSegment);
    EvtRingSegmentEntry->physBaseAddressHi = 0;
    EvtRingSegmentEntry->ringSegmentSize   = x->evtSegmentSize;
    EvtRingSegmentEntry->reserved2         = 0;

    x->virtDeqEvtRingPtr = x->EvtRingbase;

    // Program ERSTSZ, ERDP, ERSTBA, IMOD, IMAN using strict 32-bit DWORD MMIO accesses!
    // [비트] 비트 15~0 = 링의 조각 수
    x->RuntimeRegs->IRS[0].erstsz = (uint32_t)(x->evtNumberSegments & 0xFFFFU);

    // [비트] EHB(비트 3)는 1을 쓰면 지워진다
    x->RuntimeRegs->IRS[0].eventRingDequeuePointerLo = EvtRingSegmentEntry->physBaseAddressLo | BIT(3);
    x->RuntimeRegs->IRS[0].eventRingDequeuePointerHi = EvtRingSegmentEntry->physBaseAddressHi;

    x->RuntimeRegs->IRS[0].eventRingSegmentTableBaseAddressLo = (uint32_t)paging_getPhysAddr(EvtRingSegmentEntry);
    // [비트] 주소의 위 32비트
    x->RuntimeRegs->IRS[0].eventRingSegmentTableBaseAddressHi = (uint32_t)(((uint64_t)paging_getPhysAddr(EvtRingSegmentEntry)) >> 32);

    // Software CCS
    x->EvtRingConsumerCycleState = true;
    x->eventConsumerBusy = false;

    // Switch to MSI interrupt mechanism if available
    if (x->msiCapEnabled)
        pci_switchToMSI(x->PCIdevice);

    x->RuntimeRegs->IRS[0].imod = 4000U; // Interval = 4000 (~1ms), Counter = 0

    // [비트] INTE(비트 2): 컨트롤러의 인터럽트를 켠다
    x->OpRegs->command |= CMD_INTE; // Interrupter Enable

    // Enable Interrupter 0 (IE = bit 1; IP = bit 0 RW1C)
    if (!x->msiCapEnabled)
        x->RuntimeRegs->IRS[0].iman = 0x3U; // Clear IP (bit 0) + Set IE (bit 1)
    else
        // [비트] IE(비트 1): 0번 인터럽트를 켠다
        x->RuntimeRegs->IRS[0].iman |= 0x2U; // Set IE (bit 1)
    WaitUsingDirectPIT(20);
}

/**
 *  전송 이벤트가 지금 전송의 끝인지 판단하기
 *
 *  기능   : 취소한 전송의 늦은 이벤트나, 짧게 끝난 제어 전송의 두 번째 이벤트를 다음 전송의 끝으로 잘못 여기지 않게 한다
 *  입력   : ep (xhci_endpoint_t*) - 엔드포인트의 상태
 *           DCI (uint8_t) - 엔드포인트 번호 (1 = 제어, 짝수 = 보내기, 홀수 = 받기)
 *           code (uint8_t) - 완료 코드 (1 = 성공, 6 = STALL, 13 = 짧게 끝남)
 *           residual (uint32_t) - 전송하지 못한 바이트 수
 *           trbPtr (uint64_t) - 이벤트를 만든 TRB의 주소
 *  출력   : ep (xhci_endpoint_t*) - 엔드포인트의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → xhci_pollTransfer() → xhci_parseEvents() → xhci_handleTransferEvent()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → xhci_receiveBulk() → xhci_parseEvents() → xhci_handleTransferEvent()
 *  호출하는 곳 : xhci_parseEvents()
 */
static void xhci_handleTransferEvent(xhci_endpoint_t* ep, uint8_t DCI, uint8_t code, uint32_t residual, uint64_t trbPtr)
{
    xhci_isochIn_t* iso = ep->isoch;
    if (iso)
    {
        uint32_t wr = __atomic_load_n(&iso->wr, __ATOMIC_ACQUIRE), k = iso->hd;
        while (k != wr && iso->trb[k % XHCI_ISOCH_PACKETS] != trbPtr) k++;
        if (k == wr)
            return; // ring overrun, stopped, or a missed interval that names no packet
        // Events come in order: packets before this one were passed over (missed service interval)
        for (uint32_t i = iso->hd; i != k; i++)
        {
            iso->length[i % XHCI_ISOCH_PACKETS] = 0;
            iso->missed++;
        }
        bool good = code == 1 || code == 13;
        if (!good) iso->errors++;
        iso->length[k % XHCI_ISOCH_PACKETS] = (good && residual < iso->size) ? iso->size - residual : 0;
        __atomic_store_n(&iso->hd, k + 1, __ATOMIC_RELEASE);
        return;
    }

    // 14/15: Ring Underrun/Overrun, no TRB involved (xHCI 4.10.3.1)
    // 26-28: Stopped, reported by the Stop Endpoint command; nothing was completed
    if (code == 14 || code == 15 || (code >= 26 && code <= 28))
        return;

    uint64_t first = ep->tdFirst;
    uint64_t last  = ep->tdLast;
    bool ours = (first <= last) ? (trbPtr >= first && trbPtr <= last)
                                : (trbPtr >= first || trbPtr <= last); // wrapped at the ring end
    if (first == 0)
        ours = false;

    if (code == 1 || code == 13) // success, short packet
    {
        if (!ours)
            return;
        if (DCI == 1 && (ep->tdOpen || trbPtr != last))
        {
            // Data stage of a control transfer; the status stage reports the completion
            if (code == 13)
                ep->tdDataResidual = residual;
            return;
        }
        if (DCI == 1)
            residual = ep->tdDataResidual;
    }
    else if (!ours && trbPtr != 0)
        return; // error of an already cancelled transfer

    ep->timeEvent = 0;
    ep->transferError = code;
    ep->transferResidual = residual;
    ep->tdDone = true;
    __atomic_store_n(&ep->pendingTransfer, false, __ATOMIC_RELEASE);
}

/**
 *  이벤트 링에 온 결과를 모두 처리하기
 *
 *  기능   : 명령이 끝난 것, 전송이 끝난 것, 포트가 바뀐 것을 구조체에 적어 기다리는 쪽이 보게 한다
 *  입력   : x (xhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → xhci_pollTransfer() → xhci_parseEvents()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → xhci_receiveBulk() → xhci_parseEvents()
 *  호출하는 곳 : xhci_ringDoorbellAndWait_HC(), xhci_pollTransfer(), xhci_waitForTransfer(), xhci_receiveBulk(), xhci_pollDisk()
 *  호출하는 함수 : showCounter(), xhci_showCompletionCodeError(), xhci_handleTransferEvent(), printf(), paging_getPhysAddr(), xhci_showTRBType()
 */
static void xhci_parseEvents(xhci_t* x)
{
  #ifdef _XHCI_DIAGNOSIS_
  //  printf("\nparseEvents time: %u", timer_getMilliseconds());
  #endif

    // Storage waits, HID polling and port polling share one event ring.
    if (__atomic_exchange_n(&x->eventConsumerBusy, true, __ATOMIC_ACQUIRE))
        return;

    volatile xhci_eventTRB_t* events = x->virtDeqEvtRingPtr;
    unsigned processed = 0;
    for (unsigned count = 0;
         count < x->evtSegmentSize && events->cycle == x->EvtRingConsumerCycleState;
         count++)
    {
        processed++;
        x->virtDeqEvtRingPtr++;
        x->EvtCounter++;
        showCounter(x, 0);

      #ifdef _XHCI_DIAGNOSIS_
        if (events->completionCode != 13)
            xhci_showCompletionCodeError(events->completionCode);
      #endif

        switch (events->TRBtype)
        {
            case TRB_EVENT_TRANSFER:
                if (events->slot == 0 || events->slot > sizeof(x->slots) / sizeof(x->slots[0]) ||
                    !x->slots[events->slot - 1] ||
                    // [비트] 비트 4~0 = 엔드포인트 번호. 범위를 넘으면 버린다
                    (events->byte3 & 0x1F) == 0 || (events->byte3 & 0x1F) > NUM_ENDPOINTS)
                    break;
                // [비트] 비트 4~0 = 엔드포인트 번호
                xhci_handleTransferEvent(&x->slots[events->slot-1]->endpoints[(events->byte3 & 0x1F) - 1],
                                         events->byte3 & 0x1F, events->completionCode, events->transferLength,
                                         // [비트] 위아래 32비트를 합쳐 TRB의 주소를 만든다
                                         ((uint64_t)events->eventDataHi << 32) | events->eventDataLo);

              #ifdef _XHCI_DIAGNOSIS_
                printf("\tslot:%u EP:%u ED:%u Addr: %X len:%u type:%s time: %u",
                    events->slot,
                    // [비트] 비트 4~0 = 엔드포인트 번호
                    events->byte3 & 0x1F, // bit 16-20
                    events->ED, /* ED = 1: event generated by an Event Data TRB,
                                            TRB Pointer points to a 64-bit value provided by the Event Data TRB.
                                    ED = 0: TRB Pointer points to the TRB that generated this event.
                                */
                    events->eventDataLo,
                    events->transferLength, // cf. Table 91: Offset 08h - Transfer Event TRB Field Definitions
                                            // This field shall reflect the residual number of bytes not transferred.
                    "Transfer",
                    // [비트] 비트 4~0 = 엔드포인트 번호
                    x->slots[events->slot-1]->endpoints[(events->byte3 & 0x1F) - 1].timeEvent);
              #endif

                break;

            case TRB_EVENT_CMD_COMPLETE:    // 6.4.2.2 - Command Completion Event TRB
             #ifdef _XHCI_DIAGNOSIS_
                printf("\tCmd: ");
                textColor(LIGHT_BLUE);
                printf("%X ", events->eventDataLo);
                textColor(IMPORTANT);
                printf("slot: %u ", events->slot);
                textColor(TEXT);
              #endif

                // [비트] 결과가 온 TRB가 우리가 넣은 명령인가
                bool expected = (((uint64_t)events->eventDataHi << 32) | events->eventDataLo) == x->cmdPhys;
                if (expected && events->completionCode != 1) xhciLastCommandError = events->completionCode;
                uint8_t j=0;
                for (j=0; j<MAX_HC_PORTS; j++)
                {
                    if (x->portSlotLink[j].cmdPtr &&
                        paging_getPhysAddr(x->portSlotLink[j].cmdPtr) == events->eventDataLo)
                    {
                        if (events->completionCode == 1)
                            x->portSlotLink[j].slotNr = events->slot;
                        x->portSlotLink[j].cmdPtr = 0;

                      #ifdef _XHCI_DIAGNOSIS_
                        printf("\nLink: port=%u slot=%u ", j+1, x->portSlotLink[j].slotNr);
                      #endif
                    }
                }

                // Publish the slot result before announcing command completion.
                if (expected)
                    __atomic_store_n(&x->CmdPending, 0, __ATOMIC_RELEASE);

              #ifdef _XHCI_DIAGNOSIS_
                xhci_showTRBType(((xhci_LinkTRB_t*)paging_getVirtAddr(events->eventDataLo))->TRBtype);

                printf("slot: %u", events->slot);
              #endif
                break;

          #ifdef _XHCI_DIAGNOSIS_
            case TRB_EVENT_PORT_STS_CHANGE: // 6.4.2.3 - Port Status Change Event TRB
                printf("\tPort: %u type: %s", BYTE4(events->eventDataLo), "Port Status Change");
                break;

            case TRB_EVENT_HOST_CTRL:       // 6.4.2.6 Host Controller Event TRB (xHC state changes and errors)
                printf("\tc:%u type:%s", events->cycle ? 1 : 0, "xHC Event");
                break;
          #endif

            default:
              #ifdef _XHCI_DIAGNOSIS_
                printf("\tLo:%Xh Hi:%Xh Compl.:%u type:%yh", events->eventDataLo, events->eventDataHi, events->completionCode, events->TRBtype);
              #endif
                break;
        }//switch

        if (x->virtDeqEvtRingPtr == x->EvtRingbase + x->evtSegmentSize)
        {
            events = x->virtDeqEvtRingPtr = x->EvtRingbase;



            x->EvtRingConsumerCycleState = !x->EvtRingConsumerCycleState;
        }
        else
            events++;
    }//while

    // Only advance ERDP when events were consumed or EHB/IP needs clearing.
    // [비트] IP(비트 0): 처리하지 않은 인터럽트가 있다
    if (processed > 0 || (x->RuntimeRegs->IRS[0].iman & 0x1U))
    {
        uint64_t erdpPhys = (uint64_t)paging_getPhysAddr((void*)events);
        // [비트] 읽은 위치를 알리면서 EHB(비트 3)에 1을 써서 지운다
        x->RuntimeRegs->IRS[0].eventRingDequeuePointerLo = (uint32_t)(erdpPhys & 0xFFFFFFFFULL) | BIT(3);
        // [비트] 주소의 위 32비트
        x->RuntimeRegs->IRS[0].eventRingDequeuePointerHi = (uint32_t)(erdpPhys >> 32);
        // [비트] IP(비트 0)는 1을 쓰면 지워진다
        if (x->RuntimeRegs->IRS[0].iman & 0x1U)
            x->RuntimeRegs->IRS[0].iman = x->RuntimeRegs->IRS[0].iman | 0x1U;
    }
    __atomic_store_n(&x->eventConsumerBusy, false, __ATOMIC_RELEASE);

  #ifdef _XHCI_DIAGNOSIS_
    waitForKeyStroke();
  #endif
}


/*******************************************************************************************************
*                                                                                                      *
*                                            Commands                                                  *
*                                                                                                      *
*******************************************************************************************************/

/*
static void xhci_NoOp_Command(xhci_t* x)
{
    xhci_cmd_linkTRB_t cmdNoOp = {0};
    cmdNoOp.TRBtype = TRB_TYPE_NOOP; // 6.4.3.1 No Op Command TRB
    xhci_enqueueCommand(x, &cmdNoOp);
    xhci_setEnqueueCommandPtr(x);
}
*/

/**
 *  새 슬롯을 달라는 명령 넣기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *  반환   : xhci_LinkTRB_t* - 링에 넣은 위치
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_XHCI] xhci_pollDisk() → xhci_detectDevice() → xhci_Enable_Slot_Command()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → [USB_XHCI] xhci_pollDisk() → xhci_detectDevice() → xhci_Enable_Slot_Command()
 *  호출하는 곳 : xhci_detectDevice(), xhci_setupHubChildDevice()
 *  호출하는 함수 : printf(), xhci_enqueueCommand(), xhci_setEnqueueCommandPtr()
 */
static xhci_LinkTRB_t* xhci_Enable_Slot_Command(xhci_t* x)
{
    printf("\nxhci_Enable_Slot_Command");

    xhci_LinkTRB_t cmdEnSlot = { 0 };
    cmdEnSlot.TRBtype = TRB_TYPE_ENABLE_SLOT; // 6.4.3.2 Enable Slot Command TRB

    xhci_LinkTRB_t* cmdPtr = xhci_enqueueCommand(x, &cmdEnSlot);
    xhci_setEnqueueCommandPtr(x);
    return cmdPtr;
}

/**
 *  슬롯을 돌려주는 명령 넣기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           slotNr (uint8_t) - 슬롯 번호 (1부터)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_detachHubChildDevice() → xhci_destroyHubChildDevice() → xhci_Disable_Slot_Command()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → hc_detachHubChildDevice() → xhci_destroyHubChildDevice() → xhci_Disable_Slot_Command()
 *  호출하는 곳 : xhci_detachRootDevice(), xhci_setupHubChildDevice(), xhci_destroyHubChildDevice()
 *  호출하는 함수 : xhci_enqueueCommand(), xhci_setEnqueueCommandPtr()
 */
static void xhci_Disable_Slot_Command(xhci_t* x, uint8_t slotNr)
{
    xhci_cmd_DeviceTRB_t cmdDisSlot = {0};
    cmdDisSlot.TRBtype = TRB_TYPE_DISABLE_SLOT; // 6.4.3.3 Disable Slot Command TRB
    cmdDisSlot.SlotID = slotNr;

    xhci_enqueueCommand(x, (xhci_LinkTRB_t*)&cmdDisSlot);
    xhci_setEnqueueCommandPtr(x);
}

/**
 *  장치의 주소를 정하는 명령 넣기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           slotNr (uint8_t) - 슬롯 번호 (1부터)
 *           BSR (bool) - true면 장치에 요청을 보내지 않고 준비만 한다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_XHCI] xhci_pollDisk() → xhci_detectDevice() → xhci_Address_Device_Command()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_setupTransaction() → xhci_setupTransaction() → xhci_Address_Device_Command()
 *  호출하는 곳 : xhci_detectDevice(), xhci_setupHubChildDevice(), xhci_setupTransaction()
 *  호출하는 함수 : printf(), xhci_inputContextPhys(), xhci_enqueueCommand(), xhci_setEnqueueCommandPtr()
 */
static void xhci_Address_Device_Command(xhci_t* x, uint8_t slotNr, bool BSR)
{
    printf("\nxhci_Address_Device_Command BSR=%u", BSR);

    xhci_cmd_DeviceTRB_t cmdAddr = {0};
    cmdAddr.InputContextPtrLo = xhci_inputContextPhys(x, slotNr);
    cmdAddr.InputContextPtrHi = 0;
    cmdAddr.TRBtype = TRB_TYPE_ADDRESS_DEVICE; // 6.4.3.4 Address Device Command TRB
    cmdAddr.SlotID = slotNr;
    cmdAddr.BSR_DC = BSR; // BSR = '0': USB SET_ADDRESS request, '1': no request

    xhci_enqueueCommand(x, (xhci_LinkTRB_t*)&cmdAddr);
    xhci_setEnqueueCommandPtr(x);
}

/**
 *  엔드포인트의 상태
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           slotNr (uint8_t) - 슬롯 번호 (1부터)
 *           DCI (uint8_t) - 엔드포인트 번호 (1 = 제어, 짝수 = 보내기, 홀수 = 받기)
 *  반환   : uint8_t - 0 꺼짐, 1 동작 중, 2 멈춤(STALL), 3 정지, 4 오류
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → xhci_pollTransfer() → xhci_getEndpointState()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → xhci_receiveBulk() → xhci_getEndpointState()
 *  호출하는 곳 : xhci_recoverHaltedEndpoint(), xhci_stopAndFlushEndpoint(), xhci_reconfigureEndpoint(), xhci_pollTransfer(), xhci_waitForTransfer(), xhci_receiveBulk()
 *  호출하는 함수 : xhci_outEndpoint()
 */
static uint8_t xhci_getEndpointState(xhci_t* x, uint8_t slotNr, uint8_t DCI)
{
    if (!x->devContextPtr[slotNr-1]) return 0;
    return xhci_outEndpoint(x, slotNr, DCI)->epState;
}

/**
 *  STALL로 멈춘 엔드포인트를 다시 쓸 수 있게 하기
 *
 *  기능   : Reset Endpoint 명령 뒤에 Set TR Dequeue Pointer 명령으로 읽을 위치를 새로 정한다
 *           이것을 하지 않으면 컨트롤러가 도어벨을 무시해, 그 장치의 전송이 모두 시간 초과가 된다
 *  입력   : x (xhci_t*) - 컨트롤러
 *           slotNr (uint8_t) - 슬롯 번호 (1부터)
 *           DCI (uint8_t) - 엔드포인트 번호 (1 = 제어, 짝수 = 보내기, 홀수 = 받기)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → xhci_pollTransfer() → xhci_recoverHaltedEndpoint()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → xhci_receiveBulk() → xhci_recoverHaltedEndpoint()
 *  호출하는 곳 : xhci_stopAndFlushEndpoint(), xhci_pollTransfer(), xhci_waitForTransfer(), xhci_receiveBulk()
 *  호출하는 함수 : xhci_getEndpointState(), DebugLog_Write(), xhci_enqueueCommand(), xhci_setEnqueueCommandPtr(), xhci_ringDoorbellAndWait_HC(), paging_getPhysAddr()
 */
static void xhci_recoverHaltedEndpoint(xhci_t* x, uint8_t slotNr, uint8_t DCI)
{
    uint8_t stateBefore = xhci_getEndpointState(x, slotNr, DCI);
    static DWORD s_recoverLogCnt = 0;
    s_recoverLogCnt++;
    if (s_recoverLogCnt <= 8 || (s_recoverLogCnt % 500U) == 0)
        DebugLog_Write("XHCI", "RECOVER_HALTED slot=%u dci=%u epState=%u cnt=%u", slotNr, DCI, stateBefore, s_recoverLogCnt);

    // 1) Reset Endpoint: Halted -> Stopped (TSP=0: 데이터 토글/시퀀스도 리셋)
    xhci_cmd_ResetEndpointTRB_t cmdReset = {0};
    cmdReset.TRBtype    = TRB_TYPE_RESET_EP;
    cmdReset.TSP        = 0;
    cmdReset.EndpointID = DCI;
    cmdReset.SlotID     = slotNr;
    xhci_enqueueCommand(x, (xhci_LinkTRB_t*)&cmdReset);
    xhci_setEnqueueCommandPtr(x);
    xhci_ringDoorbellAndWait_HC(x);

    // 2) Set TR Dequeue Pointer: 남아 있는 미처리 TRB(STALL된 TD의 Data/Status 단계)를
    //    건너뛰고, 소프트웨어 enqueue 위치와 현재 Producer Cycle State로 링을 다시 맞춘다.
    uintptr_t enqPhys = paging_getPhysAddr(x->slots[slotNr-1]->endpoints[DCI-1].virtEnqTransferRingPtr);
    xhci_TR_DequeuePointerTRB_t cmdDeq = {0};
    // [비트] 아래 4비트를 비우고 비트 0에 cycle 비트를 넣는다
    cmdDeq.NewTRDeqPtrLo = (uint32_t)(enqPhys & ~0xFULL) |
                           (x->slots[slotNr-1]->endpoints[DCI-1].TransferRingProducerCycleState ? 1U : 0U); // DCS
    // [비트] 주소의 위 32비트
    cmdDeq.NewTRDeqPtrHi = (uint32_t)(((uint64_t)enqPhys) >> 32);
    cmdDeq.TRBtype       = TRB_TYPE_SET_TR_DEQUEUE;
    cmdDeq.EndpointID    = DCI;
    cmdDeq.SlotID        = slotNr;
    xhci_enqueueCommand(x, (xhci_LinkTRB_t*)&cmdDeq);
    xhci_setEnqueueCommandPtr(x);
    xhci_ringDoorbellAndWait_HC(x);

    __atomic_store_n(&x->slots[slotNr-1]->endpoints[DCI-1].pendingTransfer, false, __ATOMIC_RELEASE);
}

/**
 *  엔드포인트를 멈추고 남은 전송 버리기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           slotNr (uint8_t) - 슬롯 번호 (1부터)
 *           DCI (uint8_t) - 엔드포인트 번호 (1 = 제어, 짝수 = 보내기, 홀수 = 받기)
 *           silent (bool) - true면 로그를 남기지 않는다
 *  반환   : bool - 다시 쓸 수 있으면 true
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → xhci_receiveBulk() → xhci_stopAndFlushEndpoint()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_bulkIn() → xhci_receiveBulk() → xhci_stopAndFlushEndpoint()
 *  호출하는 곳 : xhci_reconfigureEndpoint(), xhci_waitForTransfer(), xhci_receiveBulk()
 *  호출하는 함수 : xhci_getEndpointState(), DebugLog_Write(), xhci_recoverHaltedEndpoint(), xhci_enqueueCommand(), xhci_setEnqueueCommandPtr(), xhci_ringDoorbellAndWait_HC(), paging_getPhysAddr(), xhci_outEndpoint()
 */
static bool xhci_stopAndFlushEndpoint(xhci_t* x, uint8_t slotNr, uint8_t DCI, bool silent)
{
    uint8_t state = xhci_getEndpointState(x, slotNr, DCI);
    if (!silent)
        DebugLog_Write("XHCI", "STOP_FLUSH_BEGIN slot=%u dci=%u epState=%u", slotNr, DCI, state);
    if (state == 2) // Halted
    {
        xhci_recoverHaltedEndpoint(x, slotNr, DCI);
        return true;
    }
    if (state == 1) // Running -> Stop Endpoint first so in-flight DMA stops before freeing TDBuffer
    {
        xhci_cmd_StopEndpointTRB_t cmdStop = {0};
        cmdStop.TRBtype    = TRB_TYPE_STOP_EP;
        cmdStop.SlotID     = slotNr;
        cmdStop.EndpointID = DCI;
        cmdStop.SP         = 0;
        xhci_enqueueCommand(x, (xhci_LinkTRB_t*)&cmdStop);
        xhci_setEnqueueCommandPtr(x);
        xhci_ringDoorbellAndWait_HC(x);
    }

    state = xhci_getEndpointState(x, slotNr, DCI);
    if (state == 2) // Became Halted while stopping
    {
        xhci_recoverHaltedEndpoint(x, slotNr, DCI);
        return true;
    }
    if (state == 3) // Stopped -> advance TR Dequeue Pointer past the timed-out TRB
    {
        xhci_endpoint_t* ep = &x->slots[slotNr-1]->endpoints[DCI-1];
        uintptr_t enqPhys = paging_getPhysAddr(ep->virtEnqTransferRingPtr);

        // The stopped endpoint tells how far the xHC came. Past the end: the transfer is done and
        // only its event is missing.
        xhci_endpointContext_t* out = xhci_outEndpoint(x, slotNr, DCI);
        // [비트] 위아래로 나뉜 값을 합쳐 읽을 위치의 주소를 만든다 (아래 4비트는 0)
        uint64_t deqPhys = ((uint64_t)out->TRdequeuePtrHi << 32) | ((uint64_t)out->TRdequeuePtrLo << 4);
        if (!silent)
        {
            bool consumed = ep->tdFirst != 0 && (deqPhys == enqPhys || deqPhys == ep->tdLast + sizeof(xhci_xfer_NormalTRB_t));
            if (ep->pendingTransfer)
                DebugLog_Write("XHCI", "%s slot=%u dci=%u deq=0x%lX first=0x%lX last=0x%lX enq=0x%lX", consumed ? "LOST_EVENT" : "NOT_DONE",
                               slotNr, DCI, deqPhys, (uint64_t)ep->tdFirst, (uint64_t)ep->tdLast, (uint64_t)enqPhys);
            if (consumed && ep->pendingTransfer && !ep->tdDone)
            {
                ep->transferError = 1;
                ep->transferResidual = 0;
                ep->tdDone = true;
            }
        }
        xhci_TR_DequeuePointerTRB_t cmdDeq = {0};
        // [비트] 아래 4비트를 비우고 비트 0에 cycle 비트를 넣는다
        cmdDeq.NewTRDeqPtrLo = (uint32_t)(enqPhys & ~0xFULL) |
                               (x->slots[slotNr-1]->endpoints[DCI-1].TransferRingProducerCycleState ? 1U : 0U);
        // [비트] 주소의 위 32비트
        cmdDeq.NewTRDeqPtrHi = (uint32_t)(((uint64_t)enqPhys) >> 32);
        cmdDeq.TRBtype       = TRB_TYPE_SET_TR_DEQUEUE;
        cmdDeq.EndpointID    = DCI;
        cmdDeq.SlotID        = slotNr;
        xhci_enqueueCommand(x, (xhci_LinkTRB_t*)&cmdDeq);
        xhci_setEnqueueCommandPtr(x);
        xhci_ringDoorbellAndWait_HC(x);
        __atomic_store_n(&x->slots[slotNr-1]->endpoints[DCI-1].pendingTransfer, false, __ATOMIC_RELEASE);
        return true;
    }
    DebugLog_Write("XHCI", "STOP_FLUSH_FAIL slot=%u dci=%u epState=%u", slotNr, DCI, state);
    return false;
}

/**
 *  포트 구조체의 번호 찾기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           target (const hc_port_t*) - 포트
 *  반환   : uint8_t - 번호, 없으면 0xFF
 *  콜스택 : 부트로더 → START → Main() → … → usb_hubWatchdog() → hc_setupHubChildDevice() → xhci_setupHubChildDevice() → xhci_compute_hub_routing() → xhci_find_port_idx_for_hcport()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_setupTransaction() → xhci_setupTransaction() → xhci_configureHubSlot() → xhci_find_port_idx_for_hcport()
 *  호출하는 곳 : xhci_compute_hub_routing(), xhci_configureHubSlot()
 */
static uint8_t xhci_find_port_idx_for_hcport(xhci_t* x, const hc_port_t* target)
{
    if (!x || !target) return 0xFF;
    for (uint8_t i = 0; i < MAX_HC_PORTS && i < x->hc.ports.size; i++)
    {
        if (x->hc.ports.data[i] == target)
            return i;
    }
    return 0xFF;
}

/**
 *  허브 아래 장치까지 가는 길 계산하기
 *
 *  기능   : 허브를 위로 따라가며 각 단계의 포트 번호를 모은다. 느린 장치면 중간의 USB 2 허브(변환기)도 찾는다
 *  입력   : x (xhci_t*) - 컨트롤러
 *           parentHub (usb_device_t*) - 허브
 *           hubPort (uint8_t) - 허브의 포트 번호 (1부터)
 *  출력   : outRoute (uint32_t*) - 단계마다 4비트씩 넣은 포트 번호
 *           outRootPort (uint8_t*) - 컨트롤러의 포트 번호 (1부터)
 *           outTtSlot (uint8_t*) - 변환기가 있는 허브의 슬롯, 없으면 0
 *           outTtPort (uint8_t*) - 변환기 쪽 포트 번호
 *           outMtt (uint8_t*) - 포트마다 변환기가 있으면 1
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_setupHubChildDevice() → xhci_setupHubChildDevice() → xhci_compute_hub_routing()
 *  호출하는 곳 : xhci_setupHubChildDevice()
 *  호출하는 함수 : xhci_find_port_idx_for_hcport()
 */
static void xhci_compute_hub_routing(xhci_t* x, usb_device_t* parentHub, uint8_t hubPort,
                                     uint32_t* outRoute, uint8_t* outRootPort,
                                     uint8_t* outTtSlot, uint8_t* outTtPort, uint8_t* outMtt)
{
    uint32_t route = 0;
    uint8_t rootPort1Based = 1;
    uint8_t ttSlot = 0, ttPort = 0, mtt = 0;

    uint8_t chainPorts[6];
    int depth = 0;
    if (hubPort > 0)
        chainPorts[depth++] = (hubPort > 15) ? 15 : hubPort;

    usb_device_t* curHub = parentHub;
    hc_port_t* curPort = (curHub && curHub->port) ? (hc_port_t*)curHub->port->data : 0;
    usb_device_t* hsTtHub = 0;
    uint8_t hsTtChildPort = hubPort;

    while (curPort && curPort->parentHub != 0 && depth < 6)
    {
        if (!hsTtHub && curHub && curHub->speed == USB_HIGHSPEED)
        {
            hsTtHub = curHub;
            hsTtChildPort = (curHub == parentHub) ? hubPort : chainPorts[depth - 1];
        }
        chainPorts[depth++] = (curPort->hubPort > 15) ? 15 : curPort->hubPort;
        curHub = curPort->parentHub;
        curPort = (curHub && curHub->port) ? (hc_port_t*)curHub->port->data : 0;
    }
    if (!hsTtHub && curHub && curHub->speed == USB_HIGHSPEED)
    {
        hsTtHub = curHub;
        hsTtChildPort = (curHub == parentHub) ? hubPort : chainPorts[depth - 1];
    }

    if (curPort)
    {
        uint8_t rpIdx = xhci_find_port_idx_for_hcport(x, curPort);
        if (rpIdx < x->hc.rootPortCount)
            rootPort1Based = (uint8_t)(rpIdx + 1);
    }

    /* Route String nibble [3:0] = Tier 1 (port on root hub), [7:4] = Tier 2, ... (up to 5 hub tiers) */
    int shift = 0;
    for (int i = depth - 1; i >= 0 && shift < 20; i--, shift += 4)
        // [비트] 단계마다 4비트씩 밀어 넣는다
        route |= ((uint32_t)(chainPorts[i] & 0xFU)) << shift;

    if (hsTtHub && hsTtHub->port && hsTtHub->port->data)
    {
        uint8_t hubPortIdx = xhci_find_port_idx_for_hcport(x, (hc_port_t*)hsTtHub->port->data);
        if (hubPortIdx < MAX_HC_PORTS)
        {
            uint8_t s = x->portSlotLink[hubPortIdx].slotNr;
            if (s > 0 && s <= MAX_HC_SLOTS)
            {
                ttSlot = s;
                ttPort = hsTtChildPort;
                mtt = (hsTtHub->usbProtocol == 2) ? 1 : 0;
            }
        }
    }

    *outRoute    = route;
    *outRootPort = rootPort1Based;
    *outTtSlot   = ttSlot;
    *outTtPort   = ttPort;
    *outMtt      = mtt;
}

/**
 *  슬롯의 장치가 허브라는 것을 컨트롤러에 알리기
 *
 *  입력   : hubDev (usb_device_t*) - 허브
 *           numPorts (uint8_t) - 포트 수
 *           ttt (uint8_t) - 변환기의 처리 시간
 *           mtt (uint8_t) - 포트마다 변환기가 있으면 1
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_setupTransaction() → xhci_setupTransaction() → xhci_configureHubSlot()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbControl() → usb_controlSet() → usb_setupTransaction() → xhci_setupTransaction() → xhci_configureHubSlot()
 *  호출하는 곳 : xhci_setupTransaction(), usb_setupHub()
 *  호출하는 함수 : xhci_find_port_idx_for_hcport(), xhci_outSlot(), xhci_Evaluate_Context_Command(), xhci_ringDoorbellAndWait_HC(), DebugLog_Write()
 */
void xhci_configureHubSlot(usb_device_t* hubDev, uint8_t numPorts, uint8_t ttt, uint8_t mtt)
{
    if (!hubDev || !hubDev->port || hubDev->port->type != &USB_XHCI || !hubDev->port->data)
        return;
    hc_port_t* hp = (hc_port_t*)hubDev->port->data;
    xhci_t* x = (xhci_t*)hp->hc;
    if (!x) return;
    uint8_t portNr = xhci_find_port_idx_for_hcport(x, hp);
    if (portNr >= MAX_HC_PORTS) return;
    uint8_t slotNr = x->portSlotLink[portNr].slotNr;
    if (slotNr == 0 || slotNr == 0xFF || slotNr > MAX_HC_SLOTS) return;

    xhci_InputContext_t* inputContext = x->devInputContextPtr[slotNr - 1];
    xhci_slotContext_t* pSlot = &(inputContext->DC.slotContext);
    pSlot->hub = 1;
    pSlot->numberOfPorts = numPorts;
    // [비트] 비트 1~0만 쓴다
    pSlot->TTT = (hubDev->speed == USB_HIGHSPEED) ? (ttt & 0x3U) : 0;
    pSlot->MTT = (hubDev->speed == USB_HIGHSPEED && mtt) ? 1 : 0;

    if (xhci_outSlot(x, slotNr)->slotState >= 3)
    {
        uint32_t savedA = inputContext->ICC.A;
        uint32_t savedD = inputContext->ICC.D;
        uint8_t outEntries = xhci_outSlot(x, slotNr)->contextEntries;
        if (pSlot->contextEntries < outEntries) pSlot->contextEntries = outEntries;
        inputContext->ICC.D = 0;
        inputContext->ICC.A = BIT(0);
        xhci_Evaluate_Context_Command(x, slotNr);
        xhci_ringDoorbellAndWait_HC(x);
        inputContext->ICC.A = savedA;
        inputContext->ICC.D = savedD;
    }
    DebugLog_Write("XHCI", "HUB_CFG slot=%u speed=%u ports=%u ttt=%u mtt=%u state=%u",
                   slotNr, (unsigned)hubDev->speed, numPorts, pSlot->TTT, pSlot->MTT,
                   xhci_outSlot(x, slotNr)->slotState);
}

/**
 *  허브에 꽂힌 장치의 슬롯 만들기
 *
 *  입력   : hc (hc_t*) - 컨트롤러
 *           portNumber (uint8_t) - 포트 번호 (0부터)
 *           speed (usb_speed_t) - 장치의 속도
 *           parentHub (usb_device_t*) - 허브
 *           hubPort (uint8_t) - 허브의 포트 번호 (1부터)
 *  반환   : bool - 성공하면 true
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_setupHubChildDevice() → xhci_setupHubChildDevice()
 *  호출하는 곳 : hc_setupHubChildDevice()
 *  호출하는 함수 : xhci_compute_hub_routing(), xhci_Disable_Slot_Command(), xhci_ringDoorbellAndWait_HC(), xhci_Enable_Slot_Command(), DebugLog_Write(), memset(), xhci_resetSlot(), hc_getPort(), xhci_Address_Device_Command()
 */
bool xhci_setupHubChildDevice(hc_t* hc, uint8_t portNumber, usb_speed_t speed, usb_device_t* parentHub, uint8_t hubPort)
{
    xhci_t* x = (xhci_t*)hc;
    if (!x || portNumber >= MAX_HC_PORTS || !parentHub) return false;

    uint32_t route = 0;
    uint8_t rootPort = 1, ttSlot = 0, ttPort = 0, mtt = 0;
    xhci_compute_hub_routing(x, parentHub, hubPort, &route, &rootPort, &ttSlot, &ttPort, &mtt);

    if (x->portSlotLink[portNumber].slotNr != 0xFF && x->portSlotLink[portNumber].slotNr > 0 &&
        x->portSlotLink[portNumber].slotNr <= MAX_HC_SLOTS)
    {
        xhci_Disable_Slot_Command(x, x->portSlotLink[portNumber].slotNr);
        xhci_ringDoorbellAndWait_HC(x);
        x->portSlotLink[portNumber].slotNr = 0xFF;
    }

    x->portSlotLink[portNumber].cmdPtr = xhci_Enable_Slot_Command(x);
    xhci_ringDoorbellAndWait_HC(x);
    uint8_t slotNr = x->portSlotLink[portNumber].slotNr;
    if (slotNr == 0xFF || slotNr == 0 || slotNr > MAX_HC_SLOTS)
    {
        DebugLog_Write("XHCI", "HUB_CHILD_ENSLOT_FAIL port=%u hubPort=%u err=%u",
                       portNumber, hubPort, xhciLastCommandError);
        return false;
    }

    xhciSlotCount++;
    xhci_InputContext_t* inputContext = x->devInputContextPtr[slotNr - 1];
    memset(inputContext, 0, sizeof(xhci_InputContext_t));
    xhci_resetSlot(x, slotNr);

    // [비트] 비트 0 = 슬롯, 비트 1 = 0번 엔드포인트의 내용을 넣는다
    inputContext->ICC.A = BIT(0) | BIT(1);
    inputContext->ICC.D = 0;
    // [비트] 길은 20비트(5단계 x 4비트)다
    inputContext->DC.slotContext.routeString       = route & 0xFFFFFU;
    inputContext->DC.slotContext.speed             = speed;
    inputContext->DC.slotContext.contextEntries    = 1;
    inputContext->DC.slotContext.rootHubPortNumber = rootPort;
    inputContext->DC.slotContext.usbDeviceAddress  = 0;
    if (speed == USB_LOWSPEED || speed == USB_FULLSPEED)
    {
        inputContext->DC.slotContext.TThubSlotID  = ttSlot;
        inputContext->DC.slotContext.TTportNumber = ttPort;
        inputContext->DC.slotContext.MTT          = mtt;
    }

    xhci_endpointContext_t* pEP = inputContext->DC.endpointContext;
    switch (speed)
    {
        case USB_LOWSPEED: case USB_FULLSPEED: pEP[0].maxPacketSize = 8; break;
        case USB_HIGHSPEED:                    pEP[0].maxPacketSize = 64; break;
        case USB_SUPERSPEED: default:          pEP[0].maxPacketSize = 512; break;
    }

    hc_port_t* hp = hc_getPort(hc, portNumber);
    if (hp) hp->data = (void*)(uintptr_t)(portNumber + 1);

    xhci_Address_Device_Command(x, slotNr, 1); // BSR=1
    xhci_ringDoorbellAndWait_HC(x);
    xhciSetupCount++;

    DebugLog_Write("XHCI", "HUB_CHILD port=%u hubPort=%u slot=%u speed=%u route=0x%X root=%u tt=%u/%u",
                   portNumber, hubPort, slotNr, (unsigned)speed, route, rootPort, ttSlot, ttPort);
    return true;
}

/**
 *  허브에서 뽑힌 장치의 슬롯 돌려주기
 *
 *  입력   : hc (hc_t*) - 컨트롤러
 *           portNumber (uint8_t) - 포트 번호 (0부터)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_detachHubChildDevice() → xhci_destroyHubChildDevice()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → hc_detachHubChildDevice() → xhci_destroyHubChildDevice()
 *  호출하는 곳 : hc_detachHubChildDevice()
 *  호출하는 함수 : xhci_Disable_Slot_Command(), xhci_ringDoorbellAndWait_HC(), memset(), xhci_resetSlotRings()
 */
void xhci_destroyHubChildDevice(hc_t* hc, uint8_t portNumber)
{
    xhci_t* x = (xhci_t*)hc;
    if (!x || portNumber >= MAX_HC_PORTS) return;
    uint8_t slotNr = x->portSlotLink[portNumber].slotNr;
    if (slotNr > 0 && slotNr <= MAX_HC_SLOTS)
    {
        xhci_Disable_Slot_Command(x, slotNr);
        xhci_ringDoorbellAndWait_HC(x);
        memset(x->devContextPtr[slotNr - 1], 0, 32 * x->contextSize);
        xhci_resetSlotRings(x, slotNr);
    }
    x->portSlotLink[portNumber].slotNr = 0xFF;
    x->portSlotLink[portNumber].cmdPtr = 0;
}

/**
 *  엔드포인트를 설정하는 명령 넣기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           slotNr (uint8_t) - 슬롯 번호 (1부터)
 *           DC (bool) - true면 모든 엔드포인트를 뺀다
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_setupTransaction() → xhci_setupTransaction() → xhci_Configure_Endpoint_Command()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbControl() → usb_controlSet() → usb_setupTransaction() → xhci_setupTransaction() → xhci_Configure_Endpoint_Command()
 *  호출하는 곳 : xhci_reconfigureEndpoint(), xhci_setupTransaction()
 *  호출하는 함수 : xhci_inputContextPhys(), xhci_enqueueCommand(), xhci_setEnqueueCommandPtr()
 */
static void xhci_Configure_Endpoint_Command(xhci_t* x, uint8_t slotNr, bool DC)
{
    xhci_cmd_DeviceTRB_t cmdConfigEP = {0};
    cmdConfigEP.InputContextPtrLo = xhci_inputContextPhys(x, slotNr);
    cmdConfigEP.InputContextPtrHi = 0;
    cmdConfigEP.TRBtype = TRB_TYPE_CONFIGURE_EP; // 6.4.3.5 Configure Endpoint Command TRB
    cmdConfigEP.SlotID = slotNr;
    cmdConfigEP.BSR_DC = DC; // not deconfigure

    xhci_enqueueCommand(x, (xhci_LinkTRB_t*)&cmdConfigEP);
    xhci_setEnqueueCommandPtr(x);
}

/**
 *  엔드포인트 하나만 다시 설정하기
 *
 *  기능   : 인터페이스의 설정을 바꾼 뒤(카메라, 소리)나 데이터 순서를 처음으로 되돌릴 때 쓴다
 *  입력   : dev (usb_device_t*) - USB 장치
 *           ep (usb_endpoint_t*) - 엔드포인트
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → USB_MSD_Flush() → usb_sendSCSICommand() → usb_clearFeatureHALT() → xhci_resetEndpointToggle() → xhci_reconfigureEndpoint()
 *           또는 부트로더 → START → Main() → … → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → USB_Video_StartStream() → video_start_stream() → xhci_reconfigureEndpoint()
 *  호출하는 곳 : xhci_resetEndpointToggle(), video_start_stream()
 *  호출하는 함수 : calculateDCI(), xhci_getEndpointState(), xhci_stopAndFlushEndpoint(), usb_lock(), updateEndpointInformation(), xhci_periodic_interval(), xhci_Configure_Endpoint_Command(), xhci_ringDoorbellAndWait_HC(), usb_unlock(), DebugLog_Write()
 */
void xhci_reconfigureEndpoint(usb_device_t* dev, usb_endpoint_t* ep)
{
    if (!dev || !dev->port || dev->port->type != &USB_XHCI || !ep)
        return;
    hc_port_t* hc_port = (hc_port_t*)dev->port->data;
    if (!hc_port || !hc_port->hc)
        return;
    xhci_t* x = (xhci_t*)hc_port->hc;
    uint8_t portNr = (uint8_t)(size_t)hc_port->data;
    if (portNr == 0 || portNr > MAX_HC_PORTS)
        return;
    uint8_t slotNr = x->portSlotLink[portNr - 1].slotNr;
    if (slotNr == 0 || slotNr == 0xFF || !x->slots[slotNr - 1] || !x->devInputContextPtr[slotNr - 1])
        return;

    uint8_t dci = calculateDCI(ep);
    if (dci < 2 || dci > NUM_ENDPOINTS)
        return;

    uint8_t epSt = xhci_getEndpointState(x, slotNr, dci);
    if (epSt == 1 || epSt == 2)
        xhci_stopAndFlushEndpoint(x, slotNr, dci, false);

    usb_lock(&x->ringLock); // the input context is shared by all endpoints of the slot
    xhci_InputContext_t* inputContext = x->devInputContextPtr[slotNr - 1];
    inputContext->ICC.D = BIT(dci);
    // [비트] 비트 0 = 슬롯, 이 엔드포인트의 비트 = 새 내용을 넣는다
    inputContext->ICC.A = BIT(0) | BIT(dci);
    if (inputContext->DC.slotContext.contextEntries < dci)
        inputContext->DC.slotContext.contextEntries = dci;

    updateEndpointInformation(x, slotNr, ep);
    xhci_endpointContext_t* pEP = inputContext->DC.endpointContext;
    if (ep->type == EP_BULK || ep->type == EP_CONTROL)
        pEP[dci - 1].interval = 0;
    else
        pEP[dci - 1].interval = xhci_periodic_interval(dev, ep);

    xhci_Configure_Endpoint_Command(x, slotNr, false);
    xhci_ringDoorbellAndWait_HC(x);

    inputContext->ICC.D = 0;
    usb_unlock(&x->ringLock);
    DebugLog_Write("XHCI", "RECFG_EP slot=%u dci=%u mps=%u burst=%u esit=%u iv=%u st=%u",
                   slotNr, dci, (unsigned)pEP[dci - 1].maxPacketSize,
                   (unsigned)pEP[dci - 1].maxBurstSize, (unsigned)pEP[dci - 1].maxESITPayload,
                   (unsigned)pEP[dci - 1].interval, (unsigned)xhci_getEndpointState(x, slotNr, dci));
}

/**
 *  컨트롤러가 가진 데이터 순서(DATA0/1)를 처음으로 되돌리기
 *
 *  기능   : 장치 쪽을 CLEAR_FEATURE로 되돌린 뒤에 부른다
 *  입력   : dev (usb_device_t*) - USB 장치
 *           ep (usb_endpoint_t*) - 엔드포인트
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → USB_MSD_Flush() → usb_sendSCSICommand() → usb_clearFeatureHALT() → xhci_resetEndpointToggle()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] FormatHDD() → testMSD() → usb_sendSCSICommand() → usb_clearFeatureHALT() → xhci_resetEndpointToggle()
 *  호출하는 곳 : usb_clearFeatureHALT()
 *  호출하는 함수 : usb_lock(), xhci_reconfigureEndpoint(), usb_unlock()
 */
void xhci_resetEndpointToggle(usb_device_t* dev, usb_endpoint_t* ep)
{
    if (!dev || dev->gone || !ep || ep->type == EP_CONTROL)
        return;
    usb_lock(&ep->lock); // no transfer may be on the ring
    xhci_reconfigureEndpoint(dev, ep); // also takes a kept receive off the ring
    ep->rxArmed = false;
    usb_unlock(&ep->lock);
}

/**
 *  바뀐 설정을 다시 읽게 하는 명령 넣기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           slotNr (uint8_t) - 슬롯 번호 (1부터)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_setupTransaction() → xhci_setupTransaction() → xhci_configureHubSlot() → xhci_Evaluate_Context_Command()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbControl() → usb_controlSet() → usb_setupTransaction() → xhci_setupTransaction() → xhci_configureHubSlot() → xhci_Evaluate_Context_Command()
 *  호출하는 곳 : xhci_updateEndpointInformation(), xhci_configureHubSlot()
 *  호출하는 함수 : xhci_inputContextPhys(), xhci_enqueueCommand(), xhci_setEnqueueCommandPtr()
 */
static void xhci_Evaluate_Context_Command(xhci_t* x, uint8_t slotNr)
{
    xhci_cmd_DeviceTRB_t cmdEvalContext = {0};
    cmdEvalContext.InputContextPtrLo = xhci_inputContextPhys(x, slotNr);
    cmdEvalContext.InputContextPtrHi = 0;
    cmdEvalContext.TRBtype = TRB_TYPE_EVALUATE_CTX; // 6.4.3.6 Evaluate Context Command TRB
    cmdEvalContext.SlotID = slotNr;

    xhci_enqueueCommand(x, (xhci_LinkTRB_t*)&cmdEvalContext);
    xhci_setEnqueueCommandPtr(x);
}



/*
static void xhci_Stop_Endpoint_Command(xhci_t* x, uint8_t slotNr, uint8_t DCI, bool Suspend)
{
    xhci_cmd_StopEndpointTRB_t cmdStop = {0};
    cmdStop.TRBtype = TRB_TYPE_STOP_EP; // 6.4.3.8 Stop Endpoint Command TRB
    cmdStop.SlotID = slotNr;
    cmdStop.EndpointID = DCI;
    cmdStop.SP = Suspend;

    xhci_enqueueCommand(x, (xhci_LinkTRB_t*)&cmdStop);
    xhci_setEnqueueCommandPtr(x);
}
*/



/**
 *  장치를 다시 시작했다고 알리는 명령 넣기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           slotNr (uint8_t) - 슬롯 번호 (1부터)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_XHCI] xhci_pollDisk() → xhci_detectDevice() → xhci_Reset_Device_Command()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → [USB_XHCI] xhci_pollDisk() → xhci_detectDevice() → xhci_Reset_Device_Command()
 *  호출하는 곳 : xhci_detectDevice()
 *  호출하는 함수 : xhci_enqueueCommand(), xhci_setEnqueueCommandPtr()
 */
static void xhci_Reset_Device_Command(xhci_t* x, uint8_t slotNr)
{
    xhci_cmd_DeviceTRB_t cmdReset = {0};
    cmdReset.TRBtype = TRB_TYPE_RESET_DEVICE; // 6.4.3.10 Reset Device Command TRB
    cmdReset.SlotID = slotNr;

    xhci_enqueueCommand(x, (xhci_LinkTRB_t*)&cmdReset);
    xhci_setEnqueueCommandPtr(x);
}


/*******************************************************************************************************
*                                                                                                      *
*                                            Transactions                                              *
*                                                                                                      *
*******************************************************************************************************/

typedef struct
{
    xhci_xfer_NormalTRB_t* TD;
    void*  TDBuffer;
    void*  TDBufferAlloc;
    void*  inBuffer;
    size_t inLength;
    size_t outLength;
} xhci_transaction_t;

/**
 *  DMA 버퍼 얻기 (64KB 경계를 넘지 않게)
 *
 *  입력   : length (size_t) - 바이트 수
 *  출력   : outAlloc (void**) - 실제로 할당한 주소 (풀 때 쓴다)
 *  반환   : void* - 버퍼, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → xhci_receiveBulk() → xhci_alloc_dma_buf()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_bulkIn() → xhci_receiveBulk() → xhci_alloc_dma_buf()
 *  호출하는 곳 : xhci_inTransaction(), xhci_outTransaction(), xhci_receiveBulk()
 *  호출하는 함수 : AllocateMemory(), paging_getPhysAddr(), FreeMemory()
 */
static void* xhci_alloc_dma_buf(size_t length, void** outAlloc)
{
    *outAlloc = 0;
    if (length == 0) return 0;
    void* base = AllocateMemory(length);
    if (!base) return 0;
    uint64_t phys = (uint64_t)paging_getPhysAddr(base);
    // [비트] 주소의 아래 16비트에 길이를 더해 64KB를 넘으면 경계에 걸친 것이다
    if (length <= 32768 && ((phys & 0xFFFFULL) + (uint64_t)length) > 0x10000ULL)
    {
        FreeMemory(base);
        void* big = AllocateMemory(length + 65536ULL);
        if (!big) return 0;
        uint64_t bPhys = (uint64_t)paging_getPhysAddr(big);
        // [비트] 다음 64KB 경계까지의 거리
        uint64_t rem = 0x10000ULL - (bPhys & 0xFFFFULL);
        uint64_t off = (rem < (uint64_t)length) ? rem : 0ULL;
        *outAlloc = big;
        return (void*)((uintptr_t)big + (uintptr_t)off);
    }
    *outAlloc = base;
    return base;
}

/**
 *  전송 준비하기 (제어 전송이면 링을 잠근다)
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → xhci_setupTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_constructTransfer() → xhci_setupTransfer()
 *  호출하는 곳 : usb_constructTransfer()
 *  호출하는 함수 : usb_lock(), printf(), xhci_showStates()
 */
void xhci_setupTransfer(usb_transfer_t* transfer)
{
    transfer->data = 0;

    // [FIX] EP0 링은 장치당 하나뿐인데 열거, LED 워커, MSD 리셋 등이 동시에 제어 전송을
    // 만들 수 있다. Setup/Data/Status TRB가 섞이지 않도록 construct~destruct 전체를 잠근다.
    if (transfer->type == USB_CONTROL)
    {
        xhci_t* xl = (xhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
        usb_lock(&xl->ringLock);
    }

  #ifdef _XHCI_DIAGNOSIS_
    printf("\nxhci_setupTransfer");
    xhci_t* x = (xhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    uint8_t slotNr = (uint8_t)(size_t)((hc_port_t*)transfer->device->port->data)->data;
    printf("\nbefore Xfer: ");
    xhci_showStates(x, slotNr, slotNr-1);
  #endif
}

/**
 *  SETUP 단계 넣기
 *
 *  기능   : 주소 정하기 요청이면 TRB 대신 주소 정하기 명령을 쓴다. 구성 고르기 요청이면 엔드포인트도 설정한다
 *  입력   : transfer (usb_transfer_t*) - 전송
 *           uTransaction (usb_transaction_t*) - 트랜잭션
 *           toggle (bool) - 쓰지 않음 (컨트롤러가 관리한다)
 *           type (uint8_t) - 요청 종류
 *           req (uint8_t) - 요청 번호
 *           hiVal (uint8_t) - wValue의 위 바이트
 *           loVal (uint8_t) - wValue의 아래 바이트
 *           index (uint16_t) - wIndex
 *           length (uint16_t) - 데이터의 바이트 수
 *  반환   : uint8_t - loVal, 주소를 정했으면 정해진 주소
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_setupTransaction() → xhci_setupTransaction()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbControl() → usb_controlSet() → usb_setupTransaction() → xhci_setupTransaction()
 *  호출하는 곳 : usb_setupTransaction()
 *  호출하는 함수 : printf(), paging_getPhysAddr(), xhci_Address_Device_Command(), xhci_ringDoorbellAndWait_HC(), xhci_outSlot(), xhci_configureHubSlot(), xhci_Configure_Endpoint_Command(), xhci_showStates(), xhci_outEndpoint(), AllocateMemory() 외 2개
 */
uint8_t xhci_setupTransaction(usb_transfer_t* transfer, usb_transaction_t* uTransaction, bool toggle, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t index, uint16_t length)
{
  #ifdef _XHCI_DIAGNOSIS_
    printf("\nxhci_setupTransaction. req = %u hiVal = %u loVal = %u", req, hiVal, loVal);
  #endif

    xhci_t* x = (xhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    uint8_t portNr = (uint8_t)(size_t)((hc_port_t*)transfer->device->port->data)->data;
    uint8_t slotNr = x->portSlotLink[portNr - 1].slotNr;
    if (slotNr == 0xFF || slotNr == 0x00) // no valid slot
        return loVal;

    bool isSetAddress = (type == 0x00 && req == 5 && index == 0 && length == 0);
    bool isSetConfig  = (type == 0x00 && req == 9);
    transfer->data = (void*)(uintptr_t)(isSetAddress ? 5 : 0);

    if (isSetAddress) // SET_ADDRESS (Standard Device Request bmRequestType=0x00, bRequest=5)
    {
        // Sync EP0 Input Context TR Dequeue Pointer & DCS with current software EP0 enqueue pointer!
        uintptr_t ep0DeqPhys = paging_getPhysAddr(x->slots[slotNr-1]->endpoints[0].virtEnqTransferRingPtr);
        // [비트] 비트 0 = 슬롯, 비트 1 = 0번 엔드포인트의 내용을 넣는다
        x->devInputContextPtr[slotNr-1]->ICC.A = BIT(0) | BIT(1);
        x->devInputContextPtr[slotNr-1]->ICC.D = 0;
        // [비트] TR 위치 칸은 비트 4부터 시작한다
        x->devInputContextPtr[slotNr-1]->DC.endpointContext[0].TRdequeuePtrLo = (uint32_t)(ep0DeqPhys >> 4);
        // [비트] 주소의 위 32비트
        x->devInputContextPtr[slotNr-1]->DC.endpointContext[0].TRdequeuePtrHi = (uint32_t)(((uint64_t)ep0DeqPhys) >> 32);
        x->devInputContextPtr[slotNr-1]->DC.endpointContext[0].dcs =
            x->slots[slotNr-1]->endpoints[0].TransferRingProducerCycleState ? 1 : 0;

        xhci_Address_Device_Command(x, slotNr, 0); // SlotNr for usb Device Address
        xhci_ringDoorbellAndWait_HC(x);

        // wait for xHC Addressed State (2)
        if (xhci_outSlot(x, slotNr)->slotState < 2)
        {
            printf("\nAddress Device Command failed, current xHc slot state: %u", xhci_outSlot(x, slotNr)->slotState);
        }

      #ifdef _XHCI_DIAGNOSIS_
        printf("\nAfter Address Dev Cmd - slotContext.usbDeviceAddress: %u", xhci_outSlot(x, slotNr)->usbDeviceAddress);
      #endif

        return xhci_outSlot(x, slotNr)->usbDeviceAddress;
    }

    else if (isSetConfig) // SET_CONFIGURE (Standard Device Request bmRequestType=0x00, bRequest=9)
    {
      #ifdef _XHCI_DIAGNOSIS_
        printf("\nxhci: SET CONFIGURE");
      #endif
        if (transfer->device->usbClass == 0x09)
        {
            usb_hub_t* hub = (usb_hub_t*)transfer->device->hub;
            if (hub)
            {
                uint8_t nports = hub->hubDesc.numberPorts;
                uint8_t ttt = (uint8_t)hub->hubDesc.ttThinkTime;
                uint8_t mtt = (transfer->device->usbProtocol == 2) ? 1 : 0;
                xhci_configureHubSlot(transfer->device, nports, ttt, mtt);
            }
        }
        xhci_Configure_Endpoint_Command(x, slotNr, false);
        xhci_ringDoorbellAndWait_HC(x);

        // wait for xHC Configured State (3)
        if (xhci_outSlot(x, slotNr)->slotState < 3)
        {
            printf("\nSwitching to xHC Configured State failed! Current xHC State: %u", x->slots[slotNr-1]->slotState);
        }

      #ifdef _XHCI_DIAGNOSIS_
        xhci_showStates(x, slotNr, slotNr-1);
        xhci_endpointContext_t* pEPo = xhci_outEndpoint(x, slotNr, 1); // diagnosis, 32 byte entries only
        for (uint8_t i=0; i<5;i++)
        {
            //printf("\nEP %u Context-Input:  type %u TRDeq %X dcs %u", i, pEP[i].epType,  pEP[i].TRdequeuePtrLo<<4,  pEP[i].dcs);
            // [비트] 비트 4부터 적힌 값을 주소로 되돌린다
            printf("\nEP %u Context-Output: type %u TRDeq %X dcs %u", i, pEPo[i].epType, pEPo[i].TRdequeuePtrLo<<4, pEPo[i].dcs);
        }
      #endif
    }

    xhci_transaction_t* xTransaction = uTransaction->data = AllocateMemory(sizeof(xhci_transaction_t));
    xTransaction->inBuffer = 0;
    xTransaction->inLength = 0;
    xTransaction->outLength = 0;
    xTransaction->TDBuffer = 0;
    xTransaction->TDBufferAlloc = 0;

    xhci_xfer_SetupStageTRB_t TD = { 0 };
    TD.TRBtype = TRB_TYPE_SETUP_STAGE;
    TD.transferLength = 8;
    TD.IOC = 0; // We want an interrupt only from last transaction
    TD.IDT = 1; // This bit shall be set to '1' in a Setup Stage TRB. It specifies that the Parameter component of this TRB contains Setup Data.

    TD.bmRequestType = type;
    TD.bRequest = req;
    // [비트] 위 바이트와 아래 바이트를 합쳐 16비트 값으로 만든다
    TD.wValue = (hiVal << 8) | loVal;
    TD.wIndex = index;
    TD.wLength = length;

    // EP0
    uint8_t DCI = calculateDCI(transfer->endpoint);

    TD.cycle = x->slots[slotNr-1]->endpoints[DCI-1].TransferRingProducerCycleState;

    TD.IntTarget = 0;
    TD.TRT = (length == 0) ? 0 : 3; // 0=No Data Stage, 3=IN Data Stage (fixed to 2 in xhci_outTransaction if OUT)

    // [비트] TD에 1인 비트만 남긴다
    xTransaction->TD = xhci_enqueueTransfer(x, (xhci_xfer_NormalTRB_t*)&TD, slotNr, DCI);

    return loVal;
}

/**
 *  받기 단계 넣기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *           uTransaction (usb_transaction_t*) - 트랜잭션
 *           toggle (bool) - 쓰지 않음 (컨트롤러가 관리한다)
 *           length (size_t) - 바이트 수
 *           remainingIn (uint16_t) - 뒤에 남은 패킷 수
 *  출력   : buffer (void*) - 받은 데이터 (전송이 끝난 뒤에 채워진다)
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → USB_MSD_Flush() → usb_sendSCSICommand() → usb_inTransaction() → xhci_inTransaction()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_inTransaction() → xhci_inTransaction()
 *  호출하는 곳 : usb_inTransaction()
 *  호출하는 함수 : printf(), AllocateMemory(), xhci_alloc_dma_buf(), memset(), paging_getPhysAddr(), calculateDCI(), xhci_enqueueTransfer()
 */
void xhci_inTransaction(usb_transfer_t* transfer, usb_transaction_t* uTransaction, bool toggle, void* buffer, size_t length, uint16_t remainingIn)
{
  #ifdef _XHCI_DIAGNOSIS_
    printf("\nxhci_inTransaction len=%u remaining=%u", length, remainingIn);
  #endif

    if ((uintptr_t)transfer->data == 5) // SET_ADDRESS
        return;

    xhci_t* x = (xhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    uint8_t portNr = (uint8_t)(size_t)((hc_port_t*)transfer->device->port->data)->data; // TODO: check
    uint8_t slotNr = x->portSlotLink[portNr - 1].slotNr;
    if (slotNr == 0xFF || slotNr == 0x00) // no valid slot
        return;

    xhci_transaction_t* xTransaction = uTransaction->data = AllocateMemory(sizeof(xhci_transaction_t));
    if (!xTransaction)
        return;
    xTransaction->inBuffer = buffer;
    xTransaction->inLength = length;
    xTransaction->outLength = 0;
    xTransaction->TDBuffer = 0;
    xTransaction->TDBufferAlloc = 0;

    xhci_xfer_DataStageTRB_t TD = { 0 };
    TD.DIR = 1; // 0 = OUT, 1 = IN
    TD.IOC = 0; // We want an interrupt only from last transaction
    TD.ISP = 1;
    TD.CH  = 0;
    TD.IDT = 0;
    TD.IntTarget = 0;
    TD.TDsize = remainingIn;
    TD.transferLength = length;
    TD.NS = 0;
    TD.ENT = 0;

    if (buffer != 0) // In transaction
    {
        // Control EP0 uses DATA_STAGE; Bulk/Interrupt use NORMAL; Isochronous uses ISOCH!
        if (transfer->type == USB_CONTROL)
            TD.TRBtype = TRB_TYPE_DATA_STAGE;
        else if (transfer->type == USB_ISOCHRONOUS)
        {
            TD.TRBtype = TRB_TYPE_ISOCH;
            TD.DIR = 0; // Bit 16 is TLBPC in Isoch TRB (xHCI 6.4.1.3)
            // [비트] 비트 31(SIA) = 가장 빠른 때에 시작한다
            ((uint32_t*)&TD)[3] |= (1U << 31); // SIA = 1 (Start Isoch ASAP)
            // xHCI 4.11.2.3: Isoch TD Transfer Size must be <= Max ESIT Payload
            uint16_t rawMps = transfer->endpoint ? transfer->endpoint->mps : 0;
            // [비트] 비트 10~0 = 패킷 크기, 비트 12~11 = 한 번에 더 보내는 수
            uint32_t maxEsit = (uint32_t)(rawMps & 0x07FFU) * (1U + (uint32_t)((rawMps >> 11) & 0x03U));
            if (maxEsit > 0 && length > maxEsit)
            {
                length = maxEsit;
                TD.transferLength = length;
                xTransaction->inLength = length;
            }
        }
        else
            TD.TRBtype = TRB_TYPE_NORMAL;

        xTransaction->TDBuffer = xhci_alloc_dma_buf(length, &xTransaction->TDBufferAlloc);
        if (!xTransaction->TDBuffer)
            return;
        if (transfer->type != USB_BULK) // bulk copies only the received bytes, see xhci_waitForTransfer
            memset(xTransaction->TDBuffer, 0, length);

        uint64_t bufPhys = (uint64_t)paging_getPhysAddr(xTransaction->TDBuffer);
        // [비트] 주소의 아래 32비트
        TD.dataBufferPtrLo = (uint32_t)(bufPhys & 0xFFFFFFFFULL);
        // [비트] 주소의 위 32비트
        TD.dataBufferPtrHi = (uint32_t)(bufPhys >> 32);
    }
    else // Status transaction
    {
      #ifdef _XHCI_DIAGNOSIS_
        printf("\nxhci_inTransaction - Status transaction");
      #endif

        TD.TRBtype = TRB_TYPE_STATUS_STAGE;
    }

    uint8_t DCI = calculateDCI(transfer->endpoint);
    TD.cycle = x->slots[slotNr-1]->endpoints[DCI-1].TransferRingProducerCycleState;
    // [비트] TD에 1인 비트만 남긴다
    xTransaction->TD = xhci_enqueueTransfer(x, (xhci_xfer_NormalTRB_t*)&TD, slotNr, DCI);
}

/**
 *  보내기 단계 넣기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *           uTransaction (usb_transaction_t*) - 트랜잭션
 *           toggle (bool) - 쓰지 않음 (컨트롤러가 관리한다)
 *           buffer (const void*) - 보낼 데이터
 *           length (size_t) - 바이트 수
 *           remainingOut (uint16_t) - 뒤에 남은 패킷 수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_outTransaction() → xhci_outTransaction()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_outTransaction() → xhci_outTransaction()
 *  호출하는 곳 : usb_outTransaction()
 *  호출하는 함수 : printf(), AllocateMemory(), xhci_alloc_dma_buf(), memcpy(), paging_getPhysAddr(), calculateDCI(), xhci_enqueueTransfer()
 */
void xhci_outTransaction(usb_transfer_t* transfer, usb_transaction_t* uTransaction, bool toggle, const void* buffer, size_t length, uint16_t remainingOut)
{
  #ifdef _XHCI_DIAGNOSIS_
    printf("\nxhci_outTransaction");
  #endif

    if ((uintptr_t)transfer->data == 5) // SET_ADDRESS
        return;

    xhci_t* x = (xhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    uint8_t portNr = (uint8_t)(size_t)((hc_port_t*)transfer->device->port->data)->data;
    uint8_t slotNr = x->portSlotLink[portNr - 1].slotNr;
    if (slotNr == 0xFF || slotNr == 0x00) // no valid slot
        return;

    xhci_transaction_t* xTransaction = uTransaction->data = AllocateMemory(sizeof(xhci_transaction_t));
    if (!xTransaction)
        return;
    xTransaction->inBuffer = 0;
    xTransaction->inLength = 0;
    xTransaction->outLength = (buffer != 0 && length != 0) ? length : 0;
    xTransaction->TDBuffer = 0;
    xTransaction->TDBufferAlloc = 0;

    if (transfer->transactions.tail)
    {
        usb_transaction_t* prevTransaction = transfer->transactions.tail->data;
        if (prevTransaction->type == USB_TT_SETUP) // Control followed by Out means: OUT Data Stage
        {
            xhci_transaction_t* prevXTransaction = prevTransaction->data;
            if (prevXTransaction && prevXTransaction->TD)
                ((xhci_xfer_SetupStageTRB_t*)prevXTransaction->TD)->TRT = 2; // OUT
        }
    }

    xhci_xfer_DataStageTRB_t TD = { 0 };
    TD.DIR = 0; // 0 = OUT, 1 = IN
    TD.IOC = 0; // We want an interrupt only from last transaction
    TD.ISP = 1;
    TD.CH  = 0;
    TD.IDT = 0;
    TD.IntTarget = 0;
    TD.TDsize = remainingOut;

    if (buffer != 0 && length != 0) // Out transaction
    {
        xTransaction->TDBuffer = xhci_alloc_dma_buf(length, &xTransaction->TDBufferAlloc);
        if (!xTransaction->TDBuffer)
            return;
        memcpy(xTransaction->TDBuffer, buffer, length);

        if (transfer->type == USB_CONTROL)
            TD.TRBtype = TRB_TYPE_DATA_STAGE;
        else if (transfer->type == USB_ISOCHRONOUS)
        {
            TD.TRBtype = TRB_TYPE_ISOCH;
            // [비트] 비트 31(SIA) = 가장 빠른 때에 시작한다
            ((uint32_t*)&TD)[3] |= (1U << 31); // SIA = 1 (Start Isoch ASAP)
        }
        else
            TD.TRBtype = TRB_TYPE_NORMAL;

        TD.transferLength = length;
        uint64_t outPhys = (uint64_t)paging_getPhysAddr(xTransaction->TDBuffer);
        // [비트] 주소의 아래 32비트
        TD.dataBufferPtrLo = (uint32_t)(outPhys & 0xFFFFFFFFULL);
        // [비트] 주소의 위 32비트
        TD.dataBufferPtrHi = (uint32_t)(outPhys >> 32);
    }
    else // Status transaction
    {
      #ifdef _XHCI_DIAGNOSIS_
        printf("\nxhci_outTransaction - Status transaction");
      #endif

        TD.TRBtype = TRB_TYPE_STATUS_STAGE;
    }

    uint8_t DCI = calculateDCI(transfer->endpoint);
    TD.cycle = x->slots[slotNr-1]->endpoints[DCI-1].TransferRingProducerCycleState;
    // [비트] TD에 1인 비트만 남긴다
    xTransaction->TD = xhci_enqueueTransfer(x, (xhci_xfer_NormalTRB_t*)&TD, slotNr, DCI);
}

/**
 *  링에 넣은 전송을 시작시키기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → xhci_scheduleTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer() → xhci_scheduleTransfer()
 *  호출하는 곳 : usb_scheduleTransfer()
 *  호출하는 함수 : printf(), calculateDCI(), xhci_setEnqueueTransferPtr(), xhci_ringDoorbell_Device()
 */
void xhci_scheduleTransfer(usb_transfer_t* transfer)
{
  #ifdef _XHCI_DIAGNOSIS_
    printf("\nxhci_scheduleTransfer");
  #endif

    if ((uintptr_t)transfer->data == 5) // SET_ADDRESS
    {
      #ifdef _XHCI_DIAGNOSIS_
        printf("\tleft at once due to transfer->data == 5 <== SET_ADDRESS");
      #endif

      return;
    }

    xhci_t* x = (xhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    uint8_t portNr = (uint8_t) (size_t) ((hc_port_t*) transfer->device->port->data)->data;
    uint8_t slotNr = x->portSlotLink[portNr-1].slotNr;

    if (slotNr == 0xFF || slotNr == 0x00) // no valid slot
    {
        transfer->success = false;
        printf("\nNo valid slot!");
        return;
    }

    uint8_t DCI = calculateDCI(transfer->endpoint);

    xhci_endpoint_t* ep = &x->slots[slotNr-1]->endpoints[DCI-1];

    // Request interrupt from last transaction
    usb_transaction_t* lastTransaction = transfer->transactions.tail ? transfer->transactions.tail->data : 0;
    xhci_transaction_t* lastXTransaction = lastTransaction ? lastTransaction->data : 0;
    if (!lastXTransaction || !lastXTransaction->TD) // out of memory: there is nothing to wait for
    {
        if (ep->tdHeld) // take the unfinished transfer off the ring
        {
            ep->virtEnqTransferRingPtr = ep->tdHeld;
            ep->TransferRingProducerCycleState = ep->tdHeldCycle;
            ep->tdHeld = 0;
        }
        ep->tdOpen = false;
        ep->transferError = 5; // TRB error
        ep->pendingTransfer = false;
        transfer->success = false;
        return;
    }
    lastXTransaction->TD->IOC = 1;
    ep->tdOpen = false; // the transfer is complete on the ring

   //??? irq_resetCounter(x->irq);
    // [FIX] pendingTransfer는 xhci_enqueueTransfer()에서 TRB 기록 전에 이미 세워진다.
    // 여기서 다시 true를 쓰면 그 사이 도착한 완료(pending=false)를 덮어쓸 수 있으므로 제거.
    xhci_setEnqueueTransferPtr(x, slotNr, DCI);

  #ifdef _XHCI_DIAGNOSIS_
    if (transfer->type == USB_CONTROL) printf("\nDoorbell Device at slotNr.: %u DCI(ctrl): %u", slotNr, DCI);
    if (transfer->type == USB_BULK)    printf("\nDoorbell Device at slotNr.: %u DCI(bulk): %u type: %s",
                                                slotNr, DCI, "TODO: correct code!"/*transfer->device->endpoints[transfer->endpoint]->type ? "IN" : "OUT"*/);
  #endif

    x->slots[slotNr-1]->endpoints[DCI-1].timeTransfer = 0;//timer_getMilliseconds();
    xhci_ringDoorbell_Device(x, slotNr, DCI, 0);
}

/**
 *  인터럽트 전송에 새 데이터가 왔는지 확인하고, 왔으면 다음 읽기를 넣기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : bool - 왔으면 true
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → xhci_pollTransfer()
 *  호출하는 곳 : usb_pollTransfer()
 *  호출하는 함수 : calculateDCI(), xhci_parseEvents(), xhci_getEndpointState(), DebugLog_Write(), xhci_recoverHaltedEndpoint(), memcpy(), paging_getPhysAddr(), xhci_enqueueTransfer(), xhci_setEnqueueTransferPtr(), xhci_ringDoorbell_Device()
 */
bool xhci_pollTransfer(usb_transfer_t* transfer)
{
    if (!transfer || transfer->type != USB_INTERRUPT)
        return false;

    xhci_t* x = (xhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    uint8_t portNr = (uint8_t)(size_t)((hc_port_t*)transfer->device->port->data)->data;
    if (!x || portNr == 0 || portNr > MAX_HC_PORTS) return false;
    uint8_t slotNr = x->portSlotLink[portNr - 1].slotNr;
    if (slotNr == 0xFF || slotNr == 0) return false;
    if (transfer->device->gone) return false; // never put TRBs on the ring of an unplugged device
    uint8_t DCI = calculateDCI(transfer->endpoint);

    // [비트] EINT(이벤트 있음)는 1을 쓰면 지워진다
    if (x->OpRegs->status & STS_EINT)
        x->OpRegs->status = STS_EINT;
    xhci_parseEvents(x);

    if (__atomic_load_n(&x->slots[slotNr - 1]->endpoints[DCI - 1].pendingTransfer, __ATOMIC_ACQUIRE))
        return false;

    bool ok = (x->slots[slotNr - 1]->endpoints[DCI - 1].transferError == 1 ||
               x->slots[slotNr - 1]->endpoints[DCI - 1].transferError == 13);

    // [FIX] 인터럽트 IN이 STALL/Babble 등으로 Halted 되면 재등록한 TRB가 영원히 처리되지
    // 않아 마우스/키보드가 완전히 멈춘다. 재등록 전에 엔드포인트를 복구한다.
    if (!ok)
    {
        uint8_t epSt = xhci_getEndpointState(x, slotNr, DCI);
        DebugLog_Write("XHCI", "POLL_ERR slot=%u dci=%u err=%u epState=%u",
                       slotNr, DCI, x->slots[slotNr - 1]->endpoints[DCI - 1].transferError, epSt);
        if (epSt == 2)
            xhci_recoverHaltedEndpoint(x, slotNr, DCI);
    }

    bool requeued = false;
    element* elem;
    for (elem = transfer->transactions.head; elem != 0; elem = elem->next)
    {
        xhci_transaction_t* tr = ((usb_transaction_t*)elem->data)->data;
        if (tr && tr->inBuffer && tr->TDBuffer && tr->inLength > 0)
        {
            requeued = true;
            if (ok) memcpy(tr->inBuffer, tr->TDBuffer, tr->inLength);
            // Re-enqueue Normal IN TRB for next periodic interrupt report
            xhci_xfer_DataStageTRB_t TD = { 0 };
            TD.TRBtype = TRB_TYPE_NORMAL;
            TD.DIR = 1;
            TD.IOC = 1;
            TD.ISP = 1;
            TD.transferLength = tr->inLength;
            TD.dataBufferPtrLo = paging_getPhysAddr(tr->TDBuffer);
            // [비트] TD에 1인 비트만 남긴다
            tr->TD = xhci_enqueueTransfer(x, (xhci_xfer_NormalTRB_t*)&TD, slotNr, DCI);
        }
    }
    x->slots[slotNr - 1]->endpoints[DCI - 1].tdOpen = false;
    // [FIX] 재등록한 경우 pending은 enqueue에서 이미 true. (기존처럼 여기서 다시 true를 쓰면
    // 그 사이 다른 코어가 처리한 완료를 덮어써 HID 입력이 영구 정지할 수 있음)
    if (!requeued)
        x->slots[slotNr - 1]->endpoints[DCI - 1].pendingTransfer = true;
    xhci_setEnqueueTransferPtr(x, slotNr, DCI);
    xhci_ringDoorbell_Device(x, slotNr, DCI, 0);
    transfer->success = ok;
    return ok;
}

/**
 *  전송이 끝날 때까지 기다리기
 *
 *  기능   : 장치가 뽑히거나 시간이 넘으면 엔드포인트를 멈추고 실패로 한다
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_waitForTransfer() → xhci_waitForTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_waitForTransfer() → xhci_waitForTransfer()
 *  호출하는 곳 : usb_waitForTransfer()
 *  호출하는 함수 : calculateDCI(), GetTickCount(), xhci_parseEvents(), xhci_isUnplugged(), DebugLog_Write(), xhci_getEndpointState(), Schedule(), xhci_stopAndFlushEndpoint(), xhci_recoverHaltedEndpoint(), memcpy()
 */
void xhci_waitForTransfer(usb_transfer_t* transfer)
{
    if ((uintptr_t)transfer->data == 5) // SET_ADDRESS
        return;

    xhci_t* x = (xhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    uint8_t portNr = (uint8_t)(size_t)((hc_port_t*)transfer->device->port->data)->data;
    uint8_t slotNr = x->portSlotLink[portNr - 1].slotNr;
    if (slotNr == 0xFF || slotNr == 0x00)
        return;
    uint8_t DCI = calculateDCI(transfer->endpoint);

    transfer->success = true;
    bool timedOut = false;
    bool unplugged = false;
    QWORD startTick = GetTickCount();
    unsigned loops = 0;

    while (__atomic_load_n(&x->slots[slotNr - 1]->endpoints[DCI - 1].pendingTransfer, __ATOMIC_ACQUIRE))
    {
        // [비트] EINT(이벤트 있음)는 1을 쓰면 지워진다
        if (x->OpRegs->status & STS_EINT)
            x->OpRegs->status = STS_EINT;
        xhci_parseEvents(x);
        if (!__atomic_load_n(&x->slots[slotNr - 1]->endpoints[DCI - 1].pendingTransfer, __ATOMIC_ACQUIRE))
            break;

        QWORD timeoutMs = (transfer->timeoutMs > 0) ? (QWORD)transfer->timeoutMs
                          : ((transfer->type == USB_ISOCHRONOUS) ? 150ULL : 5000ULL);
        // Only for the case that the tick stands still
        unsigned maxLoops = (transfer->type == USB_ISOCHRONOUS) ? 30000U : (timeoutMs > 5000ULL) ? 3000000U : 500000U;
        // Do not wait for the full timeout when the device has been unplugged
        unplugged = xhci_isUnplugged(x, transfer->device);
        if (unplugged)
        {
            transfer->success = false;
            timedOut = true;
            break;
        }
        if (GetTickCount() - startTick >= timeoutMs || loops >= maxLoops)
        {
            static QWORD s_lastIsoToTick = 0;
            QWORD nowT = GetTickCount();
            if ((transfer->timeoutMs == 0 || transfer->timeoutMs >= 1000U) &&
                (transfer->type != USB_ISOCHRONOUS || (nowT - s_lastIsoToTick) >= 500ULL))
            {
                if (transfer->type == USB_ISOCHRONOUS) s_lastIsoToTick = nowT;
                DebugLog_Write("XHCI", "XFER_TIMEOUT slot=%u dci=%u type=%u epState=%u status=0x%X dt=%lums loops=%u",
                               slotNr, DCI, (unsigned)transfer->type, xhci_getEndpointState(x, slotNr, DCI),
                               x->OpRegs->status, nowT - startTick, loops);
            }
            xhciLastCommandError = 257;
            transfer->success = false;
            timedOut = true;
            break;
        }
        if (loops > 2000)
            Schedule();
        else
            __asm__ volatile("pause");
        loops++;
    }

    if (!timedOut &&
        !((x->slots[slotNr-1]->endpoints[DCI-1].transferError ==  1) ||  // success
          (x->slots[slotNr-1]->endpoints[DCI-1].transferError == 13) ||  // short packet
          (x->slots[slotNr-1]->endpoints[DCI-1].transferError == 21)))   // event ring full
    {
        static QWORD s_lastIsoErrTick = 0;
        QWORD nowE = GetTickCount();
        if (transfer->type != USB_ISOCHRONOUS || (nowE - s_lastIsoErrTick) >= 500ULL)
        {
            if (transfer->type == USB_ISOCHRONOUS) s_lastIsoErrTick = nowE;
            static DWORD s_xferErrLogCnt = 0;
            s_xferErrLogCnt++;
            if (s_xferErrLogCnt <= 8 || (s_xferErrLogCnt % 500U) == 0)
                DebugLog_Write("XHCI", "XFER_ERR slot=%u dci=%u type=%u err=%u epState=%u cnt=%u",
                               slotNr, DCI, (unsigned)transfer->type,
                               x->slots[slotNr-1]->endpoints[DCI-1].transferError,
                               xhci_getEndpointState(x, slotNr, DCI), s_xferErrLogCnt);
        }
        xhciLastCommandError = 512 + x->slots[slotNr-1]->endpoints[DCI-1].transferError;
        transfer->success = false;
    }

    // [FIX] 실패/타임아웃 후 엔드포인트가 Running 또는 Halted라면 정지/복구해서
    // 미완료 TRB가 해제된 TDBuffer에 DMA를 쓰거나 다음 전송과 어긋나지 않게 한다.
    if (!transfer->success)
    {
        bool safeToFree = true;
        if (timedOut) {
            bool silentStop = unplugged || (transfer->timeoutMs > 0 && transfer->timeoutMs < 1000U);
            safeToFree = xhci_stopAndFlushEndpoint(x, slotNr, DCI, silentStop);

            // The transfer may have finished between the last check and the Stop Endpoint
            // command. Keep that data: short Wi-Fi RX polls lost auth/EAPOL frames here.
            xhci_endpoint_t* ep = &x->slots[slotNr-1]->endpoints[DCI-1];
            if (!unplugged && safeToFree && ep->tdDone &&
                (ep->transferError == 1 || ep->transferError == 13))
                transfer->success = true;
        }
        else if (xhci_getEndpointState(x, slotNr, DCI) == 2)
            xhci_recoverHaltedEndpoint(x, slotNr, DCI);

        if (!safeToFree)
        {
            // Keep DMA buffer pinned if HC refused to stop the endpoint.
            element* elem;
            for (elem = transfer->transactions.head; elem != 0; elem = elem->next)
            {
                xhci_transaction_t* tr = ((usb_transaction_t*)elem->data)->data;
                if (tr) { tr->TDBuffer = 0; tr->TDBufferAlloc = 0; }
            }
        }
        if (!transfer->success)
            return;
    }

    uint32_t residual = x->slots[slotNr-1]->endpoints[DCI-1].transferResidual;
    uint32_t totalActual = 0;
    element* elem;
    for ( elem = transfer->transactions.head; elem != 0; elem = elem->next)
    {
        xhci_transaction_t* transaction = ((usb_transaction_t*) elem->data)->data;

        if (transaction && transaction->inBuffer != 0 && transaction->inLength != 0 && transaction->TDBuffer != 0)
        {
            uint32_t copyLen = (uint32_t)transaction->inLength;
            if (transfer->type == USB_ISOCHRONOUS || transfer->type == USB_BULK || transfer->type == USB_CONTROL)
            {
                if (residual >= copyLen)
                    copyLen = 0;
                else
                    copyLen -= residual;
            }
            if (copyLen > 0)
                memcpy(transaction->inBuffer, transaction->TDBuffer, copyLen);
            totalActual += copyLen;
        }
        else if (transaction && transaction->outLength != 0 && transaction->TDBuffer != 0)
        {
            uint32_t sentLen = (uint32_t)transaction->outLength;
            if (transfer->type == USB_ISOCHRONOUS || transfer->type == USB_BULK || transfer->type == USB_CONTROL)
            {
                if (residual >= sentLen)
                    sentLen = 0;
                else
                    sentLen -= residual;
            }
            totalActual += sentLen;
        }
    }
    transfer->actualLength = totalActual;
}

/**
 *  전송 없애기 (버퍼 풀기, 잠금 풀기)
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_destructTransfer() → xhci_destructTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_destructTransfer() → xhci_destructTransfer()
 *  호출하는 곳 : usb_destructTransfer()
 *  호출하는 함수 : printf(), usb_unlock(), calculateDCI(), FreeMemory()
 */
void xhci_destructTransfer(usb_transfer_t* transfer)
{
  #ifdef _XHCI_DIAGNOSIS_
    printf("\nxhci_destructTransfer");
  #endif

    // [FIX] xhci_setupTransfer()에서 잡은 EP0 락 해제 (SET_ADDRESS 조기 반환보다 먼저)
    if (transfer->type == USB_CONTROL)
    {
        xhci_t* xl = (xhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
        usb_unlock(&xl->ringLock);
    }

    if ((uintptr_t)transfer->data == 5) // SET_ADDRESS
        return;

    xhci_t* x = (xhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    uint8_t portNr = (uint8_t)(size_t)((hc_port_t*)transfer->device->port->data)->data;
    uint8_t slotNr = x->portSlotLink[portNr - 1].slotNr;
    uint8_t DCI = calculateDCI(transfer->endpoint);

    element* elem;
    for (elem = transfer->transactions.head; elem != 0; elem = elem->next)
    {
        usb_transaction_t* ut = (usb_transaction_t*)elem->data;
        // [비트] 위 16비트가 0이 아니면 올바른 주소가 아니라 건너뛴다
        if (!ut || ((QWORD)ut >> 48) != 0) continue;
        xhci_transaction_t* transaction = (xhci_transaction_t*)ut->data;
        // [비트] 위 16비트가 0이 아니면 올바른 주소가 아니라 건너뛴다
        if (!transaction || ((QWORD)transaction >> 48) != 0) continue;
        void* freePtr = transaction->TDBufferAlloc ? transaction->TDBufferAlloc : transaction->TDBuffer;
        if (freePtr)
            FreeMemory(freePtr);
        FreeMemory(transaction);
        ut->data = 0;
    }

    if (slotNr > 0 && slotNr <= MAX_HC_SLOTS && x->slots[slotNr-1] && DCI > 0 && DCI <= NUM_ENDPOINTS)
        x->slots[slotNr-1]->endpoints[DCI-1].timeTransfer = x->slots[slotNr-1]->endpoints[DCI-1].timeEvent = 0;
}

/**
 *  받기 전송 하나를 링에 넣어 두기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           slotNr (uint8_t) - 슬롯 번호 (1부터)
 *           DCI (uint8_t) - 엔드포인트 번호 (1 = 제어, 짝수 = 보내기, 홀수 = 받기)
 *           ep (usb_endpoint_t*) - 엔드포인트
 *           length (uint32_t) - 받을 수 있는 바이트 수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → xhci_receiveBulk() → xhci_armReceive()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_bulkIn() → xhci_receiveBulk() → xhci_armReceive()
 *  호출하는 곳 : xhci_receiveBulk()
 *  호출하는 함수 : paging_getPhysAddr(), GetTickCount(), xhci_enqueueTransfer(), xhci_setEnqueueTransferPtr(), xhci_ringDoorbell_Device()
 */
static void xhci_armReceive(xhci_t* x, uint8_t slotNr, uint8_t DCI, usb_endpoint_t* ep, uint32_t length)
{
    uint64_t bufPhys = (uint64_t)paging_getPhysAddr(ep->rxBuffer);
    xhci_xfer_DataStageTRB_t TD = { 0 };
    TD.TRBtype = TRB_TYPE_NORMAL;
    TD.DIR = 1;
    TD.IOC = 1;
    TD.ISP = 1;
    TD.transferLength = length;
    // [비트] 주소의 아래 32비트
    TD.dataBufferPtrLo = (uint32_t)(bufPhys & 0xFFFFFFFFULL);
    // [비트] 주소의 위 32비트
    TD.dataBufferPtrHi = (uint32_t)(bufPhys >> 32);

    ep->rxLength = length;
    ep->rxSince = GetTickCount();
    ep->rxArmed = true;
    // [비트] TD에 1인 비트만 남긴다
    xhci_enqueueTransfer(x, (xhci_xfer_NormalTRB_t*)&TD, slotNr, DCI);
    x->slots[slotNr-1]->endpoints[DCI-1].tdOpen = false;
    xhci_setEnqueueTransferPtr(x, slotNr, DCI);
    xhci_ringDoorbell_Device(x, slotNr, DCI, 0);
}

/**
 *  언제 올지 모르는 데이터 받기 (무선랜, 이더넷 어댑터)
 *
 *  기능   : 시간이 지나도 전송을 취소하지 않고 남겨 두어, 다음 호출이 그 데이터를 받는다
 *  입력   : dev (usb_device_t*) - USB 장치
 *           ep (usb_endpoint_t*) - 엔드포인트
 *           length (uint32_t) - buffer의 크기
 *           timeoutMs (uint32_t) - 기다릴 시간
 *  출력   : buffer (void*) - 받은 데이터
 *  반환   : int - 받은 바이트 수, 오지 않았으면 0, 오류나 뽑힘이면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → xhci_receiveBulk()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_bulkIn() → xhci_receiveBulk()
 *  호출하는 곳 : Receive(), usb_bulkIn()
 *  호출하는 함수 : calculateDCI(), usb_lock(), usb_unlock(), xhci_alloc_dma_buf(), xhci_stopAndFlushEndpoint(), xhci_armReceive(), GetTickCount(), xhci_parseEvents(), xhci_isUnplugged(), Schedule() 외 4개
 */
int xhci_receiveBulk(usb_device_t* dev, usb_endpoint_t* ep, void* buffer, uint32_t length, uint32_t timeoutMs)
{
    hc_port_t* port = (hc_port_t*)dev->port->data;
    xhci_t* x = (xhci_t*)port->hc;
    uint8_t portNr = (uint8_t)(size_t)port->data;
    if (!x || portNr == 0 || portNr > MAX_HC_PORTS)
        return -1;
    uint8_t DCI = calculateDCI(ep);
    if (length > XHCI_RX_SIZE)
        length = XHCI_RX_SIZE;

    usb_lock(&ep->lock);
    uint8_t slotNr = x->portSlotLink[portNr - 1].slotNr;
    if (dev->gone || slotNr == 0 || slotNr == 0xFF || slotNr > MAX_HC_SLOTS)
    {
        usb_unlock(&ep->lock);
        return -1;
    }
    if (!ep->rxBuffer)
        ep->rxBuffer = xhci_alloc_dma_buf(XHCI_RX_SIZE, &ep->rxAlloc); // freed by usb_destroyDevice
    if (!ep->rxBuffer)
    {
        usb_unlock(&ep->lock);
        return -1;
    }

    xhci_endpoint_t* xe = &x->slots[slotNr-1]->endpoints[DCI-1];
    int result = 0;

    // The caller cannot take as much as the waiting transfer may bring
    if (ep->rxArmed && length < ep->rxLength &&
        __atomic_load_n(&xe->pendingTransfer, __ATOMIC_ACQUIRE) &&
        xhci_stopAndFlushEndpoint(x, slotNr, DCI, true) && !xe->tdDone)
        ep->rxArmed = false;

    if (!ep->rxArmed)
        xhci_armReceive(x, slotNr, DCI, ep, length);

    QWORD start = GetTickCount();
    unsigned loops = 0;
    while (__atomic_load_n(&xe->pendingTransfer, __ATOMIC_ACQUIRE))
    {
        // [비트] EINT(이벤트 있음)는 1을 쓰면 지워진다
        if (x->OpRegs->status & STS_EINT)
            x->OpRegs->status = STS_EINT;
        xhci_parseEvents(x);
        if (!__atomic_load_n(&xe->pendingTransfer, __ATOMIC_ACQUIRE))
            break;

        if (xhci_isUnplugged(x, dev))
        {
            result = -1;
            break;
        }
        QWORD now = GetTickCount();
        if (now - start >= timeoutMs || loops >= 500000U)
        {
            // Long silence: put it on the ring again, in case the endpoint was restarted
            // or a completion event was lost
            if (now - ep->rxSince >= 1000)
            {
                ep->rxSince = now;
                xhci_stopAndFlushEndpoint(x, slotNr, DCI, true); // pendingTransfer is false if it worked
            }
            break;
        }
        if (loops > 2000)
            Schedule();
        else
            __asm__ volatile("pause");
        loops++;
    }

    if (result == 0 && !__atomic_load_n(&xe->pendingTransfer, __ATOMIC_ACQUIRE))
    {
        ep->rxArmed = false;
        if (xe->tdDone && (xe->transferError == 1 || xe->transferError == 13)) // success, short packet
        {
            uint32_t received = (xe->transferResidual < ep->rxLength) ? ep->rxLength - xe->transferResidual : 0;
            if (received > length)
                received = length;
            if (received > 0)
                memcpy(buffer, ep->rxBuffer, received);
            result = (int)received;
        }
        else if (xe->tdDone)
        {
            DebugLog_Write("XHCI", "RX_ERR slot=%u dci=%u err=%u epState=%u",
                           slotNr, DCI, xe->transferError, xhci_getEndpointState(x, slotNr, DCI));
            if (xhci_getEndpointState(x, slotNr, DCI) == 2)
                xhci_recoverHaltedEndpoint(x, slotNr, DCI);
            result = -1;
        }
        if (result >= 0 && !dev->gone)
            xhci_armReceive(x, slotNr, DCI, ep, length); // receive on while the caller works
    }
    usb_unlock(&ep->lock);
    return result;
}

/**
 *  빈 자리만큼 받기 전송을 링에 걸고 컨트롤러 깨우기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           iso (xhci_isochIn_t*) - 연속 받기의 상태
 *  반환   : 없음
 *  콜스택 : (태스크) mic_task() → xhci_isochRead() → xhci_isochRefill()
 *  호출하는 곳 : xhci_isochStart(), xhci_isochRead()
 *  호출하는 함수 : paging_getPhysAddr(), xhci_enqueueTransfer(), xhci_setEnqueueTransferPtr(), xhci_ringDoorbell_Device()
 */
static void xhci_isochRefill(xhci_t* x, xhci_isochIn_t* iso)
{
    xhci_endpoint_t* xe = &x->slots[iso->slotNr-1]->endpoints[iso->DCI-1];
    bool added = false;
    while (iso->wr - iso->rd < iso->packets)
    {
        uint32_t k = iso->wr % XHCI_ISOCH_PACKETS;
        uint64_t bufPhys = (uint64_t)paging_getPhysAddr(iso->buffer + (iso->wr % iso->packets) * iso->size);
        xhci_xfer_DataStageTRB_t TD = { 0 };
        TD.TRBtype = TRB_TYPE_ISOCH;
        TD.IOC = 1;
        TD.ISP = 1;
        TD.transferLength = iso->size;
        // [비트] 주소의 아래 32비트와 위 32비트
        TD.dataBufferPtrLo = (uint32_t)(bufPhys & 0xFFFFFFFFULL);
        TD.dataBufferPtrHi = (uint32_t)(bufPhys >> 32);
        // [비트] 비트 31(SIA) = 가장 빠른 때에 시작한다. 앞의 전송이 있으면 바로 다음 간격이 된다
        ((uint32_t*)&TD)[3] |= (1U << 31);

        // The xHC sees the packet only after setEnqueueTransferPtr: its address is known by then
        iso->trb[k] = (uint64_t)paging_getPhysAddr(xhci_enqueueTransfer(x, (xhci_xfer_NormalTRB_t*)&TD, iso->slotNr, iso->DCI));
        __atomic_store_n(&iso->wr, iso->wr + 1, __ATOMIC_RELEASE);
        xe->tdOpen = false;
        xhci_setEnqueueTransferPtr(x, iso->slotNr, iso->DCI);
        added = true;
    }
    if (added)
        xhci_ringDoorbell_Device(x, iso->slotNr, iso->DCI, 0);
}

/**
 *  등시 엔드포인트에서 끊김 없이 받기 시작 (마이크)
 *
 *  기능   : 전송 여러 개를 링에 미리 걸어 두어, 태스크가 잠시 늦어도 소리가 빠지지 않는다
 *  입력   : iso (xhci_isochIn_t*) - 연속 받기의 상태 (정적 변수여야 한다. 버퍼는 다음에 다시 쓴다)
 *           dev (usb_device_t*) - USB 장치 (부른 쪽이 usb_acquireDevicePtr()로 잡고 있어야 한다)
 *           ep (usb_endpoint_t*) - 받기 엔드포인트. mps와 interval이 고른 대체 설정의 값이어야 한다
 *  반환   : bool - 시작했으면 true. xHCI에 연결된 장치가 아니면 false
 *  콜스택 : (태스크) mic_task() → mic_start() → xhci_isochStart()
 *  호출하는 곳 : mic_start()
 *  호출하는 함수 : calculateDCI(), usb_lock(), FreeMemory(), AllocateMemory(), xhci_reconfigureEndpoint(), xhci_isochRefill(), usb_unlock()
 */
bool xhci_isochStart(xhci_isochIn_t* iso, usb_device_t* dev, usb_endpoint_t* ep)
{
    if (!dev || !dev->port || dev->port->type != &USB_XHCI || !ep)
        return false;
    hc_port_t* port = (hc_port_t*)dev->port->data;
    xhci_t* x = port ? (xhci_t*)port->hc : 0;
    uint8_t portNr = port ? (uint8_t)(size_t)port->data : 0;
    if (!x || portNr == 0 || portNr > MAX_HC_PORTS)
        return false;

    usb_lock(&ep->lock);
    uint8_t slotNr = x->portSlotLink[portNr - 1].slotNr;
    // [비트] 비트 10~0 = 패킷 크기, 비트 12~11 = 한 번에 더 보내는 수
    uint32_t size = (uint32_t)(ep->mps & 0x07FFU) * (1U + ((ep->mps >> 11) & 3U));
    uint32_t packets = 65536 / (size ? size : 1);
    if (packets > XHCI_ISOCH_PACKETS) packets = XHCI_ISOCH_PACKETS;
    bool ok = !dev->gone && slotNr != 0 && slotNr != 0xFF && slotNr <= MAX_HC_SLOTS && x->slots[slotNr-1] && size > 0;
    if (ok && iso->bufferSize < size * packets)
    {
        if (iso->alloc) FreeMemory(iso->alloc); // no controller uses it: the last receive was stopped
        iso->alloc = 0;
        iso->alloc = AllocateMemory(size * packets + 65536ULL);
        // [비트] 64KB의 배수로 올린다. 패킷 하나가 64KB 경계에 걸치면 안 된다
        iso->buffer = iso->alloc ? (uint8_t*)(((uintptr_t)iso->alloc + 0xFFFFULL) & ~0xFFFFULL) : 0;
        iso->bufferSize = iso->buffer ? size * packets : 0;
    }
    if (ok && iso->buffer)
    {
        xhci_reconfigureEndpoint(dev, ep);
        iso->dev = dev; iso->ep = ep;
        iso->slotNr = slotNr; iso->DCI = calculateDCI(ep); iso->portNr = portNr;
        iso->size = size; iso->packets = packets;
        iso->rd = iso->hd = iso->wr = 0;
        iso->missed = iso->errors = 0;
        __atomic_store_n(&x->slots[slotNr-1]->endpoints[iso->DCI-1].isoch, iso, __ATOMIC_RELEASE);
        xhci_isochRefill(x, iso);
    }
    else
        ok = false;
    usb_unlock(&ep->lock);
    return ok;
}

/**
 *  연속 받기에 그동안 온 패킷 꺼내기 (기다리지 않는다)
 *
 *  입력   : iso (xhci_isochIn_t*) - 연속 받기의 상태
 *           cap (uint32_t) - out의 크기. 패킷 하나보다 커야 한다
 *  출력   : out (uint8_t*) - 받은 데이터를 이어 붙인 것
 *  반환   : int - 받은 바이트 수, 장치가 뽑혔으면 -1
 *  콜스택 : (태스크) mic_task() → xhci_isochRead()
 *  호출하는 곳 : mic_task()
 *  호출하는 함수 : usb_lock(), xhci_parseEvents(), memcpy(), xhci_isochRefill(), usb_unlock()
 */
int xhci_isochRead(xhci_isochIn_t* iso, uint8_t* out, uint32_t cap)
{
    usb_device_t* dev = iso->dev;
    if (!dev || dev->gone)
        return -1;
    xhci_t* x = (xhci_t*)((hc_port_t*)dev->port->data)->hc;
    int got = 0;
    usb_lock(&iso->ep->lock);
    // [비트] EINT(이벤트 있음)는 1을 쓰면 지워진다
    if (x->OpRegs->status & STS_EINT)
        x->OpRegs->status = STS_EINT;
    xhci_parseEvents(x);
    uint32_t hd = __atomic_load_n(&iso->hd, __ATOMIC_ACQUIRE);
    while (iso->rd != hd)
    {
        uint32_t n = iso->length[iso->rd % XHCI_ISOCH_PACKETS];
        if (got + n > cap)
            break;
        memcpy(out + got, iso->buffer + (iso->rd % iso->packets) * iso->size, n);
        got += n;
        iso->rd++;
    }
    if (!dev->gone)
        xhci_isochRefill(x, iso);
    usb_unlock(&iso->ep->lock);
    return got;
}

/**
 *  연속 받기 끝내기
 *
 *  입력   : iso (xhci_isochIn_t*) - 연속 받기의 상태
 *  반환   : 없음
 *  콜스택 : (태스크) mic_task() → mic_stop() → xhci_isochStop()
 *  호출하는 곳 : mic_stop()
 *  호출하는 함수 : usb_lock(), xhci_stopAndFlushEndpoint(), usb_unlock()
 */
void xhci_isochStop(xhci_isochIn_t* iso)
{
    usb_device_t* dev = iso->dev;
    if (!dev)
        return;
    xhci_t* x = (xhci_t*)((hc_port_t*)dev->port->data)->hc;
    usb_lock(&iso->ep->lock);
    if (!dev->gone && x->portSlotLink[iso->portNr - 1].slotNr == iso->slotNr)
        xhci_stopAndFlushEndpoint(x, iso->slotNr, iso->DCI, true);
    x->slots[iso->slotNr-1]->endpoints[iso->DCI-1].isoch = 0;
    x->slots[iso->slotNr-1]->endpoints[iso->DCI-1].pendingTransfer = false;
    usb_unlock(&iso->ep->lock);
    iso->dev = 0;
}


/*******************************************************************************************************
*                                                                                                      *
*                                            Helpers                                                   *
*                                                                                                      *
*******************************************************************************************************/

/**
 *  컨트롤러의 정보 출력 (진단용으로 빌드할 때)
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → xhci_install() → xhci_analyze()
 *  호출하는 곳 : xhci_install()
 *  호출하는 함수 : printf(), paging_getPhysAddr()
 */
static void xhci_analyze(xhci_t* x)
{
  #ifdef _XHCI_DIAGNOSIS_
    printf("\n--------------");
    printf("\nxHCI bar physical address: %Xh", (uintptr_t)paging_getPhysAddr(x->bar));
    printf("\nHCIVERSION:  %y.%y", BYTE2(x->CapRegs->hciversion), BYTE1(x->CapRegs->hciversion)); // Interface Version Number
    printf("\nHCSPARAMS 1: %Xh", x->CapRegs->hcsparams1);             // Structural Parameters
    printf("\tHCSPARAMS 2: %Xh", x->CapRegs->hcsparams2);             // Structural Parameters
    printf("\tHCSPARAMS 3: %Xh", x->CapRegs->hcsparams3);             // Structural Parameters
    printf("\nPorts:       %u",  x->hc.rootPortCount);                // Number of Ports
    printf("\nHCCPARAMS:   %Xh", x->CapRegs->hccparams1);             // Capability Parameters
    printf("\nOpRegs Address: %Xh", x->OpRegs);                       // Host Controller Operational Registers
    printf("\nRuntime Base: %Xh", x->RuntimeRegs);                    // Host Controller Runtime Registers
    printf("\n--------------\n");
  #endif
}

/*
static void xhci_showPortStatus(xhci_t* x, uint8_t j) // TODO: clarify: ports or slots???
{
    printf("  Port: %u PORTSC: %X\nCCS:%u CSC:%u PED:%u PEC:%u PP:%u PLS:%u PLC:%u WRC:%u PRC:%u",
            j+1, x->OpRegs->PortReg[j].portsc,
            (x->OpRegs->PortReg[j].portsc & PORT_CCS) ? 1 : 0,  // Current Connect Status
            (x->OpRegs->PortReg[j].portsc & PORT_CSC) ? 1 : 0,  // Connect Status Change, '1' = Change in CCS. '0' = No change.
            (x->OpRegs->PortReg[j].portsc & PORT_PED) ? 1 : 0,  // Port Enabled/Disabled, '1' = Change in PED. '0' = No change.
            (x->OpRegs->PortReg[j].portsc & PORT_PEC) ? 1 : 0,  // Port Enabled Change
            (x->OpRegs->PortReg[j].portsc & PORT_PP)  ? 1 : 0,  // Port Power
            (x->OpRegs->PortReg[j].portsc >> 5) & 0xF,          // Port Link State
            (x->OpRegs->PortReg[j].portsc & PORT_PLC) ? 1 : 0,  // Port Link State Change
            (x->OpRegs->PortReg[j].portsc & PORT_WRC) ? 1 : 0,  // Warm Port Reset Change
            (x->OpRegs->PortReg[j].portsc & PORT_PRC) ? 1 : 0); // Port Reset Change
}

static void xhci_showSlotStatus(xhci_t* x, uint8_t firstPort, uint8_t lastPort)
{
    for (uint8_t j = firstPort-1; j<lastPort; j++)
    {
        uint8_t slotNr = x->portSlotLink[j].slotNr;
        xhci_slotContext_t* pSlot = xhci_outSlot(x, slotNr);

        printf("\nPort: %u  Slot: %u  Addr(slot): %u  Addr(usb): %u  slotState: %u",
               j+1,
               slotNr,
               pSlot->usbDeviceAddress,
               x->hc.rootPorts->device->num,
               pSlot->slotState);
    }
}
*/

/**
 *  상태 레지스터의 비트를 글로 출력
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → xhci_install() → xhci_start() → xhci_showStatus()
 *  호출하는 곳 : xhci_start(), xhci_startHC()
 *  호출하는 함수 : printf()
 */
static void xhci_showStatus(xhci_t* x)
{
  #ifdef _XHCI_DIAGNOSIS_
    printf("\nxHCI status: ");
    printf("%Xh", x->OpRegs->status);
  #endif
    // [비트] 상태 비트마다 이름을 출력하고, 1을 써서 지운다
    if (x->OpRegs->status & STS_HCH)  { printf("\nStatus: HC Halted");                      x->OpRegs->status |= STS_HCH; }
    if (x->OpRegs->status & STS_HSE)  { printf("\nStatus: Host System Error");              x->OpRegs->status |= STS_HSE; }
    if (x->OpRegs->status & STS_HCE)  { printf("\nStatus: Internal Host Controller Error"); x->OpRegs->status |= STS_HCE; }
    if (x->OpRegs->status & STS_SRE)  { printf("\nStatus: Save/Restore Error");             x->OpRegs->status |= STS_SRE; }
    // [비트] 상태 비트마다 이름을 출력하고, 1을 써서 지운다
    if (x->OpRegs->status & STS_EINT) { printf("\nStatus: Event Interrupt");                x->OpRegs->status |= STS_EINT;}
    if (x->OpRegs->status & STS_PCD)  { printf("\nStatus: Port Change Detect");             x->OpRegs->status |= STS_PCD; }
    if (x->OpRegs->status & STS_SSS)  { printf("\nStatus: Save State Status");              x->OpRegs->status |= STS_SSS; }
    if (x->OpRegs->status & STS_RSS)  { printf("\nStatus: Restore State Status");           x->OpRegs->status |= STS_RSS; }
    // [비트] CNR: 컨트롤러가 준비되지 않았다
    if (x->OpRegs->status & STS_CNR)  { printf("\nStatus: Controller Not Ready");           x->OpRegs->status |= STS_CNR; }
}

/**
 *  엔드포인트, 포트, 슬롯의 상태 출력
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           slotNr (uint8_t) - 슬롯 번호 (1부터)
 *           portNr (uint8_t) - 포트 번호 (0부터)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → xhci_setupTransfer() → xhci_showStates()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_constructTransfer() → xhci_setupTransfer() → xhci_showStates()
 *  호출하는 곳 : xhci_setupTransfer(), xhci_setupTransaction()
 *  호출하는 함수 : xhci_outEndpoint(), printf(), xhci_outSlot()
 */
static void xhci_showStates(xhci_t* x, uint8_t slotNr, uint8_t portNr)
{
    // EP state
    // uint8_t DCI = ((endpoint + 1) * 2)-1; // Control EP
    // uint8_t DCI_bulk_out = endpoint * 2;
    // uint8_t DCI_bulk_in  = DCI_bulk_out + 1;

    xhci_endpointContext_t* pEP = xhci_outEndpoint(x, slotNr, 1); // diagnosis, 32 byte entries only
    printf("\nslot: %u, states EP0: %u EP1: %u %u EP2: %u %u",
        slotNr, pEP[0].epState, pEP[1].epState, pEP[2].epState, pEP[3].epState, pEP[4].epState);

    // Port PLS
    // [비트] 비트 8~5 = 연결 상태
    uint8_t pls = ((x->OpRegs->PortReg[portNr].portsc >> 5) & 0xF);
    printf(" pls: %u ", pls);

    //  PLS - Read Value Meaning
    //  0 Link is in the U0 State                   1 Link is in the U1 State
    //  2 Link is in the U2 State                   3 Link is in the U3 State (Device Suspended)
    //  4 Link is in the Disabled State             5 Link is in the RxDetect State
    //  6 Link is in the Inactive State             7 Link is in the Polling State
    //  8 Link is in the Recovery State             9 Link is in the Hot Reset State
    // 10 Link is in the Compliance Mode State     11 Link is in the Test Modei State  12-14 Reserved
    // 15 Link is in the Resume State

    // slotState
    xhci_slotContext_t* pSlot = xhci_outSlot(x, slotNr);
    printf("slot st.: %u, ", pSlot->slotState);
}

/**
 *  명령, 이벤트, 전송 횟수 출력 (진단용으로 빌드할 때)
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *           slotNr (uint8_t) - 슬롯 번호. 0이면 컨트롤러 전체
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → xhci_pollTransfer() → xhci_parseEvents() → showCounter()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → xhci_receiveBulk() → xhci_parseEvents() → showCounter()
 *  호출하는 곳 : xhci_enqueueCommand(), xhci_enqueueTransfer(), xhci_parseEvents()
 *  호출하는 함수 : printf()
 */
static void showCounter(xhci_t* x, uint8_t slotNr)
{
#ifdef _XHCI_DIAGNOSIS_
    if (slotNr)
    {
        printf("slot: %u Cmd: %u, Evt0: %u, Xfer: %u  %u %u  %u %u",
            slotNr,
            x->CmdCounter,
            x->EvtCounter,
            x->slots[slotNr-1]->endpoints[0].TransferCounter,
            x->slots[slotNr-1]->endpoints[1].TransferCounter,
            x->slots[slotNr-1]->endpoints[2].TransferCounter,
            x->slots[slotNr-1]->endpoints[3].TransferCounter,
            x->slots[slotNr-1]->endpoints[4].TransferCounter);
    }
    else // xHC (slotNr == 0)
    {
      #ifdef _XHCI_DIAGNOSIS_
        printf("xHC Cmd: %u Evt0: %u", x->CmdCounter, x->EvtCounter);
      #endif
    }
#endif
}

/**
 *  엔드포인트의 번호(DCI) 계산: 주소 x 2 + (받기면 1)
 *
 *  입력   : endpoint (usb_endpoint_t*) - 엔드포인트
 *  반환   : uint8_t - DCI
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → xhci_pollTransfer() → calculateDCI()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → xhci_receiveBulk() → calculateDCI()
 *  호출하는 곳 : updateEndpointInformation(), xhci_updateEndpointInformation(), xhci_reconfigureEndpoint(), xhci_setupTransaction(), xhci_inTransaction(), xhci_outTransaction(), xhci_scheduleTransfer(), xhci_pollTransfer() 외 3곳
 */
static uint8_t calculateDCI(usb_endpoint_t* endpoint)
{
    if (endpoint->dir == EP_BIDIR || endpoint->dir == EP_IN) // Assumption: EP_BIDIR calculated like EP_IN
        return endpoint->address * 2 + 1;
    if (endpoint->dir == EP_OUT)
        return endpoint->address * 2;
    return (0); // Should not happen
}

/**
 *  완료 코드의 이름 출력
 *
 *  입력   : CompletionCode (uint8_t) - 완료 코드
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → xhci_pollTransfer() → xhci_parseEvents() → xhci_showCompletionCodeError()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → xhci_receiveBulk() → xhci_parseEvents() → xhci_showCompletionCodeError()
 *  호출하는 곳 : xhci_parseEvents()
 *  호출하는 함수 : printf()
 */
void xhci_showCompletionCodeError(uint8_t CompletionCode)
{
    // 6.4.5 TRB Completion Codes
    static const char* completionCodes[] =
    {
        "Invalid              ",
        "",
        "Data Buffer          ",
        "Babble Detected      ",
        "USB Transaction      ",
        "TRB                  ",
        "Stall                ",
        "Resource             ",
        "Bandwidth            ",
        "No Slots Available   ",
        "Invalid Stream Type  ",
        "Slot Not Enabled     ",
        "EP Not Enabled       ",
        "Short Packet         ",
        "Ring Underrun        ",
        "Ring Overrun         ",
        "VF Event Ring Full   ",
        "Parameter            ",
        "Bandwidth Overrun    ",
        "Context State        ",
        "No Ping Response     ",
        "Event Ring Full      ",
        "Incompatible Device  ",
        "Missed Service       ",
        "Command Ring Stopped ",
        "Command Aborted      ",
        "Stopped              ",
        "Stop: Length Invalid ",
        "Reserved             ",
        "MaxExitLat Too Large ",
        "Reserved             ",
        "Isoch Buffer Overrun ",
        "Event Lost           ",
        "Undefined            ",
        "Invalid Stream ID    ",
        "Secondary Bandwidth  ",
        "Split Transaction    "
    };

    if (CompletionCode == 1)
    {
      #ifdef _XHCI_DIAGNOSIS_
        textColor(SUCCESS);
        printf("\nSuccess              ");
        textColor(TEXT);
      #endif
        return;
    }
    printf("\n");
    if (CompletionCode < 37)
        printf("%s", completionCodes[CompletionCode]);
    else
        printf("???                  ");
 }

#ifdef _XHCI_DIAGNOSIS_
/**
 *  TRB 종류의 이름 출력 (진단용으로 빌드할 때)
 *
 *  입력   : trbType (uint8_t) - TRB 종류
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → xhci_pollTransfer() → xhci_parseEvents() → xhci_showTRBType()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → xhci_receiveBulk() → xhci_parseEvents() → xhci_showTRBType()
 *  호출하는 곳 : xhci_parseEvents()
 *  호출하는 함수 : printf()
 */
static void xhci_showTRBType(uint8_t trbType)
{
    textColor(IMPORTANT);
    switch (trbType)
    {
        case  0: printf(" RESERVED        ");  break;
        case  1: printf(" NORMAL          ");  break;
        case  2: printf(" SETUP_STAGE     ");  break;
        case  3: printf(" DATA_STAGE      ");  break;
        case  4: printf(" STATUS_STAGE    ");  break;
        case  5: printf(" ISOCH           ");  break;
        case  6: printf(" LINK            ");  break;
        case  7: printf(" EVENT_DATA      ");  break;
        case  8: printf(" NOOP            ");  break;
        case  9: printf(" ENABLE_SLOT     ");  break;
        case 10: printf(" DISABLE_SLOT    ");  break;
        case 11: printf(" ADDRESS_DEVICE  ");  break;
        case 12: printf(" CONFIGURE_EP    ");  break;
        case 13: printf(" EVALUATE_CTX    ");  break;
        case 14: printf(" RESET_EP        ");  break;
        case 15: printf(" STOP_EP         ");  break;
        case 16: printf(" SET_TR_DEQUEUE  ");  break;
        case 17: printf(" RESET_DEVICE    ");  break;
        case 18: printf(" FORCE_EVENT     ");  break;
        case 19: printf(" NEGOTIATE_BW    ");  break;
        case 20: printf(" SET_LATENCY_TOL ");  break;
        case 21: printf(" GET_PORT_BW     ");  break;
        case 22: printf(" FORCE_HEADER    ");  break;
        case 23: printf(" NOOP_CMD        ");  break;
        default: printf(" ???             ");  break;
    }
    textColor(TEXT);
}
#endif

/**
 *  BIOS가 쓰던 컨트롤러를 넘겨받기
 *
 *  입력   : x (xhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → xhci_install() → xhci_start() → xhci_deactivateLegacySupport()
 *  호출하는 곳 : xhci_start()
 *  호출하는 함수 : usb_delayMs(), DebugLog_Write()
 */
static void xhci_deactivateLegacySupport(xhci_t* x)
{
    // [비트] 비트 31~16 = 확장 기능 목록의 위치 (4바이트 단위)
    uint32_t offset = (x->CapRegs->hccparams1 >> 16) << 2;
    for (unsigned n = 0; offset && n < 64; n++)
    {
        volatile uint32_t* cap = (volatile uint32_t*)((uint8_t*)x->bar + offset);
        uint32_t head = cap[0];
        if (head == 0xFFFFFFFFU) return;
        // [비트] 비트 7~0 = 기능 종류 (1 = BIOS와의 소유권)
        if ((head & 0xFF) == 1) // USB Legacy Support
        {
            // [비트] 비트 16 = BIOS가 쓰고 있다
            if (head & BIT(16)) // owned by the BIOS
            {
                // [비트] 비트 24 = OS가 쓰겠다고 알린다
                cap[0] = head | BIT(24);
                // [비트] BIOS가 비트 16을 끌 때까지 1초까지 기다린다
                XHCI_WAIT_MS(!(cap[0] & BIT(16)), 1000);
                // [비트] 끝까지 놓지 않으면
                if (cap[0] & BIT(16))
                {
                    DebugLog_Write("XHCI", "BIOS_KEEPS_XHC cap=0x%X", cap[0]);
                    // [비트] 강제로 OS의 것으로 표시한다
                    cap[0] = (cap[0] | BIT(24)) & ~BIT(16);
                }
            }
            // No SMI from this controller any more, clear pending ones (bits 29-31, RW1C)
            // [비트] BIOS의 관리 인터럽트(SMI)를 모두 끄고, 남은 표시는 1을 써서 지운다
            cap[1] = (cap[1] & 0x000E1FEEU) | 0xE0000000U;
            return;
        }
        // [비트] 비트 15~8 = 다음 기능까지의 거리 (4바이트 단위)
        uint32_t next = (head >> 8) & 0xFF;
        offset = next ? offset + (next << 2) : 0;
    }
}


/*******************************************************************************************************
*                                                                                                      *
*                                            Interrupt Handler                                         *
*                                                                                                      *
*******************************************************************************************************/

/**
 *  xHCI 인터럽트가 오면 이벤트 처리하기
 *
 *  입력   : device (pciDev_t*) - PCI 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → xhci_install() → xhci_start() → xhci_startHC() → xhci_configureInterrupts() → (콜백) xhci_handler()
 *  호출하는 곳 : xhci_configureInterrupts()(주소를 넘김)
 *  호출하는 함수 : printf(), DebugLog_Write(), pci_analyzeHostSystemError()
 */
static void xhci_handler(pciDev_t* device)
{
    // Check if an xHCI controller issued this interrupt
    xhci_t* x = device->data;
    bool found = false;
    element* el;
    for (el = xhci.head; el != 0; el = el->next)
    {
        if (el->data == x)
        {
            found = true;
            break;
        }
    }

    if (!found || x == 0) // Interrupt did not come from xHCI device
    {
      #ifdef _XHCI_DIAGNOSIS_
        printf("Interrupt did not come from xHCI device!\n");
      #endif
        return;
    }

    uint32_t val = x->OpRegs->status;

    // [비트] 이 컨트롤러의 상태 비트가 하나도 없으면 다른 장치의 인터럽트다
    if ((val & STS_INTMASK) == 0) // Interrupt came from another xHCI device
        return;

    // Software sets a bit to 1 in this register by writing a 1 to it (RW1C).
    x->OpRegs->status = val; // reset interrupt
    // [비트] IP(비트 0): 처리하지 않은 인터럽트가 있다
    if (x->RuntimeRegs && (x->RuntimeRegs->IRS[0].iman & 0x1U))
        // [비트] IP는 1을 쓰면 지워진다
        x->RuntimeRegs->IRS[0].iman = x->RuntimeRegs->IRS[0].iman | 0x1U;

    // [비트] HCH: 컨트롤러가 멈췄다
    if (val & STS_HCH)
    {
        DebugLog_Write("XHCI", "IRQ_FATAL STS_HCH val=0x%X", val);
        printf("\nxhci-handler: HC Halted (RO)");
    }

    // [비트] HSE: 버스 오류
    if (val & STS_HSE)
    {
        DebugLog_Write("XHCI", "IRQ_FATAL STS_HSE val=0x%X", val);
        printf("\nxhci-handler: Host System Error");
        pci_analyzeHostSystemError(x->PCIdevice);
    }

    // [비트] EINT: 이벤트 링에 결과가 있다
    if (val & STS_EINT)
    {
      #ifdef _XHCI_DIAGNOSIS_
        static uint32_t count = 0;
        count++;

        textColor(LIGHT_BLUE);
        printf("\nxhci-handler: Event Interrupt No. %u", count);
        textColor(TEXT);
      #endif

        // Command, transfer, and device polling consume the event ring in task context.
    }

    // [비트] PCD: 포트 상태가 바뀌었다
    if (val & STS_PCD)
    {
        printf("\nxhci-handler: Port Change Detect (deferred)");

    }

    // [비트] SSS: 상태 저장 중
    if (val & STS_SSS)
    {
        printf("xhci-handler: Save State Status (RO)");
    }

    // [비트] RSS: 상태 되돌리는 중
    if (val & STS_RSS)
    {
        printf("xhci-handler: Restore State Status (RO)");
    }

    // [비트] SRE: 저장이나 되돌리기 오류
    if (val & STS_SRE)
    {
        printf("xhci-handler: Save/Restore Error");
    }

    // [비트] CNR: 컨트롤러가 준비되지 않았다
    if (val & STS_CNR)
    {
        printf("xhci-handler: Controller not ready (RO)");
   }

    // [비트] HCE: 컨트롤러 안의 오류
    if (val & STS_HCE)
    {
        DebugLog_Write("XHCI", "IRQ_FATAL STS_HCE val=0x%X", val);
        printf("xhci-handler: Host Controller Error (RO)");
    }
}

/**
 *  주기적으로 이벤트와 포트를 확인하기 (장치 확인 태스크)
 *
 *  입력   : dev (port_t*) - 포트
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_XHCI] xhci_pollDisk()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_bulkIn() → [USB_XHCI] xhci_pollDisk()
 *  등록된 표 : USB_XHCI
 *  호출하는 함수 : xhci_parseEvents(), hc_getPort(), xhci_portCheck(), xhci_detectDevice()
 */
void xhci_pollDisk(port_t* dev)
{
    if (!dev || !dev->data) return;
    xhci_t* x = (xhci_t*)((hc_port_t*)dev->data)->hc;
    if (!x || !x->OpRegs) return;
    uint32_t val = x->OpRegs->status;

    // [비트] EINT: 이벤트 링에 결과가 있다
    if (val & STS_EINT)
    {
        x->OpRegs->status = STS_EINT;
        xhci_parseEvents(x);
    }
    // [비트] PCD 표시는 1을 쓰면 지워진다
    if (val & STS_PCD) x->OpRegs->status = STS_PCD;
    // [비트] 멈춘 컨트롤러면 그만둔다
    if (val & STS_HCH) return;

    hc_port_t* port = dev->data;
    // Scan changes once per controller cycle, even if the IRQ already cleared PCD.
    if (port == hc_getPort(&x->hc, 0)) xhci_portCheck(x);
    for (unsigned i = 0; i < x->hc.rootPortCount; i++)
    {
        if (port != hc_getPort(&x->hc, i)) continue;
        // [비트] 장치가 꽂혀 있는데 아직 준비되지 않았으면 준비한다
        if ((x->OpRegs->PortReg[i].portsc & PORT_CCS) && !port->connected)
            xhci_detectDevice(x, i);
        break;
    }
}

/*
* Copyright (c) 2013-2016 The PrettyOS Project. All rights reserved.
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
