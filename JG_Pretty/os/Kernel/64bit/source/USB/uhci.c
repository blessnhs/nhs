/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss f?r die Verwendung dieses Sourcecodes siehe unten
*/
/**
 *  파일 : USB/uhci.c
 *
 *  전체 기능 : USB 1 컨트롤러(UHCI) 드라이버 (인텔, VIA의 메인보드)
 *    1024칸의 프레임 목록이 있고, 모든 칸이 인터럽트용 QH 사슬을 거쳐 제어/벌크용 QH 하나를 가리킨다
 *    메모리가 아니라 I/O 포트로 레지스터를 읽고 쓴다
 *    PrettyOS 프로젝트의 코드를 바탕으로 한다 (라이선스는 파일 끝에 있다)
 *
 *  이 파일을 쓰는 곳 : USB/usb_hc.c
 */

#include "uhci.h"
#include "irq.h"
#include "../DynamicMemory.h"
#include "usb.h"
#include "../Utility.h"
#include "../PIT.h"
#include "../DebugLog.h"
#include "../../../32bit/Source/Page.h"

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


/**
 *  PCI에서 찾은 UHCI 컨트롤러 초기화
 *
 *  입력   : PCIdev (pciDev_t*) - PCI 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → uhci_install()
 *  호출하는 곳 : usb_hc_install()
 *  호출하는 함수 : printf(), list_alloc_elem(), list_append_elem(), uhci_start()
 */
void uhci_install(pciDev_t* PCIdev)
{
  #ifdef _UHCI_DIAGNOSIS_
    printf("\n>>>uhci_install<<<");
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

            printf("bar found %d memSize %d\n",i,u->memSize);
            break;
        }
    }
    if (!u->bar)
    {
        printf("\nUHCI: No valid I/O BAR found!");
        return;
    }

    list_append_elem(&uhci, elem);

    //char str[10];
    //snprintf(str, 10, "UHCI %u", u->num+1);

    uhci_start(u);

//    task_t* thread = create_cthread((void*)&uhci_start, str);
    //task_passStackParameter(thread, &u, sizeof(u));
    //scheduler_insertTask(thread);
}

/**
 *  컨트롤러 시작하기
 *
 *  입력   : u (uhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_UHCI] uhci_pollDisk() → uhci_start()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_start()
 *  호출하는 곳 : uhci_install(), uhci_pollDisk()
 *  호출하는 함수 : printf(), uhci_initHC()
 */
static void uhci_start(uhci_t* u)
{
  #ifdef _UHCI_DIAGNOSIS_
    printf("\n>>>startUHCI<<<\n");
  #endif

    uhci_initHC(u);

    printf("\n\n>>> Press key to close this console. <<<");
//    getch();
}

/**
 *  PCI 장치로 켜고 인터럽트 등록하기
 *
 *  입력   : u (uhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_UHCI] uhci_pollDisk() → uhci_start() → uhci_initHC()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_start() → uhci_initHC()
 *  호출하는 곳 : uhci_start()
 *  호출하는 함수 : printf(), pci_configRead(), pci_configWrite_word(), irq_installPCIHandler(), uhci_handler()(주소를 넘김), uhci_resetHC()
 */
static void uhci_initHC(uhci_t* u)
{
    printf("Initialize UHCI Host Controller:");

    // prepare PCI command register
    uint16_t pciCommandRegister = pci_configRead(u->PCIdevice, PCI_COMMAND, 2);
    // [비트] I/O 포트 접근과 DMA(버스 마스터)를 켠다
    pci_configWrite_word(u->PCIdevice, PCI_COMMAND, pciCommandRegister | PCI_CMD_IO | PCI_CMD_BUSMASTER); // resets status register, sets command register

  #ifdef _UHCI_DIAGNOSIS_
    printf("\nPCI Command Register before:          %d", pciCommandRegister);
    printf("\nPCI Command Register plus bus master: %d", pci_configRead(u->PCIdevice, PCI_COMMAND, 2));
 #endif

    if (!u->irqInstalled) // not again when the controller is restarted
    {
        irq_installPCIHandler(u->PCIdevice->irq, uhci_handler, u->PCIdevice);
        u->irqInstalled = true;
    }

    uhci_resetHC(u);
}

/**
 *  프레임 목록의 모든 칸이 첫 QH를 가리키게 하기
 *
 *  입력   : u (uhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → uhci_scheduleTransfer() → uhci_updateFrameList()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer() → uhci_scheduleTransfer() → uhci_updateFrameList()
 *  호출하는 곳 : uhci_resetHC(), uhci_scheduleTransfer(), uhci_destructTransfer()
 *  호출하는 함수 : paging_getPhysAddr()
 */
static void uhci_updateFrameList(uhci_t* u)
{
    void* first = u->interruptQHHead ? (void*)u->interruptQHHead : (void*)u->qhPointerVirt;
    // [비트] 비트 1 = 가리키는 것이 QH다
    uint32_t entry = (uint32_t)paging_getPhysAddr(first) | BIT_QH;
    uint32_t i;
    for (i = 0; i < 1024; i++)
        u->framelistAddrVirt->frPtr[i] = entry;
}

/**
 *  컨트롤러를 처음 상태로 만들고, 목록을 만들고, 실행하기
 *
 *  입력   : u (uhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_UHCI] uhci_pollDisk() → uhci_start() → uhci_initHC() → uhci_resetHC()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_start() → uhci_initHC() → uhci_resetHC()
 *  호출하는 곳 : uhci_initHC()
 *  호출하는 함수 : printf(), WaitUsingDirectPIT(), pci_configRead(), OutPortWord, Sleep(), InPortWord, hc_constructRootPorts(), pci_configWrite_word(), AllocateMemory(), usb_allocAligned() 외 6개
 */
static void uhci_resetHC(uhci_t* u)
{
  #ifdef _UHCI_DIAGNOSIS_
    printf("\n\n>>>uhci_resetHostController<<<\n");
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
        // [비트] 비트 7은 항상 1이다. 0이면 포트가 아니므로 포트 수가 정해진다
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
    printf("\nUHCI root ports: %d", u->hc.rootPortCount);
  #endif

    uint16_t uhci_usbcmd = InPortWord(u->bar + UHCI_USBCMD);
    // [비트] BIOS가 쓰고 있거나 멈춰 있지 않으면 처음 상태로 만든다
    if ((legacySupport & ~(UHCI_PCI_LEGACY_SUPPORT_STATUS | UHCI_PCI_LEGACY_SUPPORT_NO_CHG | UHCI_PCI_LEGACY_SUPPORT_PIRQ)) ||
         (uhci_usbcmd & UHCI_CMD_RS)   ||
         (uhci_usbcmd & UHCI_CMD_CF)   ||
        !(uhci_usbcmd & UHCI_CMD_EGSM) ||
         // [비트] 인터럽트가 켜져 있는가
         (InPortWord(u->bar + UHCI_USBINTR) & UHCI_INT_MASK))
    {
        OutPortWord(u->bar + UHCI_USBSTS, UHCI_STS_MASK);    // reset all status bits
        Sleep(2);                                            // wait one frame
        pci_configWrite_word(u->PCIdevice, UHCI_PCI_LEGACY_SUPPORT, UHCI_PCI_LEGACY_SUPPORT_STATUS); // resets support status bits in Legacy support register
        OutPortWord(u->bar + UHCI_USBCMD, UHCI_CMD_HCRESET); // reset hostcontroller

        // [비트] 초기화가 끝나면 이 비트가 0이 된다
        WAIT_FOR_CONDITION(!(InPortWord(u->bar + UHCI_USBCMD) & UHCI_CMD_HCRESET), 50, MSTOCOUNT(1), "USBCMD_HCRESET timed out!");

        OutPortWord(u->bar + UHCI_USBINTR, 0); // switch off all interrupts
        OutPortWord(u->bar + UHCI_USBCMD,  0); // switch off the host controller

        printf("\nUHCI lagacy disable root ports: %d", u->hc.rootPortCount);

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
    // [비트] 실행, 설정 끝, 64바이트 패킷
    OutPortWord(u->bar + UHCI_USBCMD, UHCI_CMD_RS | UHCI_CMD_CF | UHCI_CMD_MAXP);
    OutPortWord(u->bar + UHCI_USBINTR, UHCI_INT_MASK);  // switch on all interrupts

    for (i=0; i<u->hc.rootPortCount; i++) // reset the CSC of the valid root ports
    {
        OutPortWord(u->bar + UHCI_PORTSC1 + i*2, UHCI_PORT_CS_CHANGE);
    }

    // [비트] 장치를 깨우는 신호를 더한다
    OutPortWord(u->bar + UHCI_USBCMD, UHCI_CMD_RS | UHCI_CMD_CF | UHCI_CMD_MAXP | UHCI_CMD_FGR);
    Sleep(20);
    // [비트] 깨우는 신호를 끈다
    OutPortWord(u->bar + UHCI_USBCMD, UHCI_CMD_RS | UHCI_CMD_CF | UHCI_CMD_MAXP);
    Sleep(50);

  #ifdef _UHCI_DIAGNOSIS_
    printf("\n\nRoot-Ports   port1: %d  port2: %d\n", InPortWord (u->bar + UHCI_PORTSC1), InPortWord (u->bar + UHCI_PORTSC2));
  #endif

    // [비트] 비트 0 = 실행 중
    bool run = InPortWord(u->bar + UHCI_USBCMD) & UHCI_CMD_RS;

    // [비트] 비트 5 = 멈춤
    if (!(InPortWord(u->bar + UHCI_USBSTS) & UHCI_STS_HCHALTED))
    {
        printf("\n\nRunStop bit: %d\n", run);

        uhci_enablePorts(u); // attaches the ports
    }
    else
    {
        printf("\nFatal Error: UHCI - HCHalted. Ports will not be enabled.");
        printf("\nRunStop Bit: %d  Frame Number: %d", run, InPortWord(u->bar + UHCI_FRNUM));
    }


}

// ports

/**
 *  포트 확인 시작하기
 *
 *  입력   : u (uhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → [USB_UHCI] uhci_pollDisk() → uhci_start() → uhci_initHC() → uhci_resetHC() → uhci_enablePorts()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_start() → uhci_initHC() → uhci_resetHC() → uhci_enablePorts()
 *  호출하는 곳 : uhci_resetHC()
 *  호출하는 함수 : printf(), uhci_portCheck()
 */
static void uhci_enablePorts(uhci_t* u)
{
  #ifdef _UHCI_DIAGNOSIS_
    printf("\n\n>>>uhci_enablePorts<<<\n");
  #endif

    u->enabledPortFlag = true;
    uhci_portCheck(u);
}

/**
 *  포트를 다시 시작하고 쓸 수 있게 하기
 *
 *  입력   : u (uhci_t*) - 컨트롤러
 *           port (uint8_t) - 포트 번호 (0부터)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → uhci_resetPort()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → uhci_resetPort()
 *  호출하는 곳 : uhci_portCheck()
 *  호출하는 함수 : printf(), WaitUsingDirectPIT(), OutPortWord, usb_delayMs(), InPortWord
 */
static void uhci_resetPort(uhci_t* u, uint8_t port)
{
    OutPortWord(u->bar + UHCI_PORTSC1 + 2*port, UHCI_PORT_RESET);
    usb_delayMs(50); // USB 2.0 spec: 50ms root port reset
    // [비트] 다시 시작 비트를 끈다. 바뀜 표시는 1을 쓰면 지워지므로 0으로 쓴다
    OutPortWord(u->bar + UHCI_PORTSC1 + 2*port, InPortWord(u->bar + UHCI_PORTSC1 + 2*port) & ~(UHCI_PORT_RESET | UHCI_PORT_CHANGE_BITS)); // clear reset bit

    // wait and check, whether reset bit is really zero
    // [비트] 다시 시작이 끝날 때까지 기다린다
    WAIT_FOR_CONDITION((InPortWord(u->bar + UHCI_PORTSC1 + 2 * port) & UHCI_PORT_RESET) == 0, 20, 20, "\nTimeour Error: Port did not reset! ");

    // Enable at once: without traffic for 3 ms the device would go to suspend
    uint8_t n;
    for (n = 0; n < 10; n++)
    {
        OutPortWord(u->bar + UHCI_PORTSC1 + 2 * port, UHCI_PORT_CHANGE_BITS // clear Change-Bits Connected and Enabled
                 | UHCI_PORT_ENABLE);      // set Enable-Bit
        WaitUsingDirectPIT(60);
        // [비트] 쓸 수 있게 되었으면 그만 기다린다
        if (InPortWord(u->bar + UHCI_PORTSC1 + 2 * port) & UHCI_PORT_ENABLE)
            break;
    }
    usb_delayMs(10); // reset recovery

  #ifdef _UHCI_DIAGNOSIS_
    printf("Port Status: %d", InPortWord(u->bar + UHCI_PORTSC1 + 2 * port));
    //waitForKeyStroke();
  #endif
}


/*******************************************************************************************************
*                                                                                                      *
*                                              uhci handler                                            *
*                                                                                                      *
*******************************************************************************************************/

/**
 *  UHCI 인터럽트 처리하기
 *
 *  입력   : device (pciDev_t*) - PCI 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_UHCI] uhci_pollDisk() → uhci_start() → uhci_initHC() → (콜백) uhci_handler()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_start() → uhci_initHC() → (콜백) uhci_handler()
 *  호출하는 곳 : uhci_initHC()(주소를 넘김)
 *  호출하는 함수 : printf(), InPortWord, OutPortWord
 */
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
        printf("Interrupt did not came from UHCI device!\n");
      #endif
        return;
    }

    uint16_t reg = u->bar + UHCI_USBSTS;
    uint16_t val = InPortWord(reg);

    if (val==0) // Interrupt came from another UHCI device
    {
      #ifdef _UHCI_DIAGNOSIS_
        printf("Interrupt came from another UHCI device!\n");
      #endif
        return;
    }

    OutPortWord(reg, val); // reset interrupt

    // The restart sleeps and takes locks, uhci_pollDisk() does it.
    // [비트] 심각한 오류. 장치 확인 태스크가 컨트롤러를 다시 시작한다
    if (val & (UHCI_STS_HC_PROCESS_ERROR | UHCI_STS_HOST_SYSTEM_ERROR))
        u->restartPending = true;
}


/*******************************************************************************************************
*                                                                                                      *
*                                              PORT CHANGE                                             *
*                                                                                                      *
*******************************************************************************************************/

/**
 *  포트의 상태를 글로 출력 (진단용으로 빌드할 때)
 *
 *  입력   : val (uint16_t) - 포트의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → uhci_showPortState()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → uhci_showPortState()
 *  호출하는 곳 : uhci_portCheck()
 *  호출하는 함수 : printf()
 */
static void uhci_showPortState(uint16_t val)
{
  #ifdef _UHCI_DIAGNOSIS_
    // [비트] 상태 비트마다 이름을 출력한다
    if (val & UHCI_PORT_RESET)           {printf(" RESET");}

    if (val & UHCI_SUSPEND)              {printf(" SUSPEND");}
    // [비트] 장치가 깨우는 신호를 보냈다
    if (val & UHCI_PORT_RESUME_DETECT)   {printf(" RESUME DETECT");}

    if (val & UHCI_PORT_LOWSPEED_DEVICE) {printf(" LOWSPEED DEVICE");}
    else                                 {printf(" FULLSPEED DEVICE");}
    // [비트] 비트 5, 4 = 두 신호선의 상태
    if (val & BIT(5))                    {printf(" Line State: D-");}
    if (val & BIT(4))                    {printf(" Line State: D+");}

    if (val & UHCI_PORT_ENABLE_CHANGE)   {printf(" ENABLE CHANGE");}
    // [비트] 포트를 쓸 수 있다
    if (val & UHCI_PORT_ENABLE)          {printf(" ENABLED");}

    if (val & UHCI_PORT_CS_CHANGE)       {printf(" DEVICE CHANGE");}
    // [비트] 장치가 꽂혀 있다
    if (val & UHCI_PORT_CS)              {printf(" DEVICE ATTACHED");}
    else                                 {printf(" NO DEVICE ATTACHED");}
  #endif
}

/**
 *  모든 포트를 확인해 꽂고 뽑은 장치 처리하기
 *
 *  입력   : u (uhci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck()
 *  호출하는 곳 : uhci_enablePorts(), uhci_pollDisk()
 *  호출하는 함수 : InPortWord, OutPortWord, printf(), hc_detachHubChildDevice(), usb_delayMs(), uhci_resetPort(), uhci_showPortState(), hc_setupUSBDevice()
 */
static void uhci_portCheck(uhci_t* u)
{
    uint8_t j;
    for (j=0; j < u->hc.rootPortCount; j++)
    {
        hc_port_t* port = u->hc.ports.data[j];
        uint16_t reg = u->bar + UHCI_PORTSC1 + 2*j;
        uint16_t val = InPortWord(reg);

        // Acknowledge changes, but do not write 0 to the enable bit of a working port
        // [비트] 바뀜 표시는 1을 쓰면 지워진다
        if (val & UHCI_PORT_CHANGE_BITS)
            OutPortWord(reg, val);
        // [비트] 꽂힘 상태가 바뀌었으면 시도 횟수를 처음으로 되돌린다
        if (val & UHCI_PORT_CS_CHANGE)
            port->probeAttempts = 0;

        // A quick replug shows "connected" again, but the old device is gone all the same.
        // [비트] 뽑혔거나, 그 사이에 뽑았다 꽂았으면 장치를 정리한다
        if (port->device && ((val & UHCI_PORT_CS_CHANGE) || !(val & UHCI_PORT_CS)))
        {
            printf("\nUHCI %d: Port %d: device removed", u->num, j+1);
            hc_detachHubChildDevice(&u->hc, j);
        }

        // [비트] 장치가 없거나, 이미 준비됐거나, 세 번 실패했으면 넘어간다
        if (!(val & UHCI_PORT_CS) || port->connected || port->probeAttempts >= 3)
            continue;

        port->probeAttempts++;
        usb_delayMs(100); // Wait until power is stable (USB 2.0, 9.1.2)
        val = InPortWord(reg);
        // [비트] 기다리는 사이에 빠졌으면 넘어간다
        if (!(val & UHCI_PORT_CS))
            continue;
        printf("\nUHCI %d: Port %d: %s device attached", u->num, j+1,
               // [비트] 비트 8이 1이면 저속 장치다
               (val & UHCI_PORT_LOWSPEED_DEVICE) ? "Lowspeed" : "Fullspeed");
        uhci_resetPort(u, j);   // reset on attached
        uhci_showPortState(InPortWord(reg));

        // [비트] 비트 8이 1이면 저속 장치다
        hc_setupUSBDevice(&u->hc, j, (val&UHCI_PORT_LOWSPEED_DEVICE)?USB_LOWSPEED:USB_FULLSPEED);

        // Enumeration failed: clean up and try again in the next cycle
        if (!port->device || !port->device->ready)
            hc_detachHubChildDevice(&u->hc, j);
    }
}

/**
 *  주기적으로 포트를 확인하기 (장치 확인 태스크). 심각한 오류가 있었으면 컨트롤러를 다시 시작한다
 *
 *  입력   : dev (port_t*) - 포트
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_UHCI] uhci_pollDisk()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk()
 *  등록된 표 : USB_UHCI
 *  호출하는 함수 : hc_getPort(), DebugLog_Write(), hc_detachHubChildDevice(), uhci_start(), uhci_portCheck()
 */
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

/**
 *  전송에 쓸 QH 얻기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → uhci_setupTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_constructTransfer() → uhci_setupTransfer()
 *  호출하는 곳 : usb_constructTransfer()
 *  호출하는 함수 : AllocateMemory(), memset()
 */
void uhci_setupTransfer(usb_transfer_t* transfer)
{
    uhci_t* u = (uhci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    if (transfer->type == USB_INTERRUPT)
    {
        transfer->data = AllocateMemory(sizeof(uhci_intQH_t));
        memset(transfer->data, 0, sizeof(uhci_intQH_t));
    }
    else
        transfer->data = u->qhPointerVirt; // Use main QH
}

/**
 *  SETUP 단계 넣기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *           usbTransaction (usb_transaction_t*) - 트랜잭션
 *           toggle (bool) - 데이터 순서 (DATA0이면 false, DATA1이면 true)
 *           type (uint8_t) - 요청 종류
 *           req (uint8_t) - 요청 번호
 *           hiVal (uint8_t) - wValue의 위 바이트
 *           loVal (uint8_t) - wValue의 아래 바이트
 *           i (uint16_t) - wIndex
 *           length (uint16_t) - 데이터의 바이트 수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_setupTransaction() → uhci_setupTransaction()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbControl() → usb_controlSet() → usb_setupTransaction() → uhci_setupTransaction()
 *  호출하는 곳 : usb_setupTransaction()
 *  호출하는 함수 : uhci_createTD_SETUP(), printf(), paging_getPhysAddr()
 */
void uhci_setupTransaction(usb_transfer_t* transfer, usb_transaction_t* usbTransaction, bool toggle, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t i, uint16_t length)
{
    hc_port_t* port = (hc_port_t*)transfer->device->port->data;

    uhciTD_t* uTD = usbTransaction->data = uhci_createTD_SETUP(port, BIT_T, toggle, type, req, hiVal, loVal, i, length, transfer->device->num, transfer->endpoint->address);

  #ifdef _UHCI_DIAGNOSIS_
    usb_request_t* request = (usb_request_t*)uTD->virtBuffer;
    printf("\ntype: %d req: %d valHi: %d valLo: %d index: %d len: %d", request->type, request->request, request->valueHi, request->valueLo, request->index, request->length);
    printf("\nuhci_setup - \ttoggle: %d \tlength: %d \tdev: %d \tendp: %d", toggle, length, transfer->device->num, transfer->endpoint->address);
  #endif

    if (transfer->transactions.tail)
    {
        uhciTD_t* uTD_last = ((usb_transaction_t*)transfer->transactions.tail->data)->data;
        // [비트] 아래 4비트를 비우고 비트 2(세로 먼저)를 켠다
        uTD_last->next = (paging_getPhysAddr(uTD) & 0xFFFFFFF0) | BIT_Vf; // build vertical TD queue // BIT_Vf=1 Depth first, BIT_Vf=0 Breadth first
    }
}

/**
 *  받기 단계 넣기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *           usbTransaction (usb_transaction_t*) - 트랜잭션
 *           toggle (bool) - 데이터 순서 (DATA0이면 false, DATA1이면 true)
 *           length (size_t) - 데이터의 바이트 수
 *  출력   : buffer (void*) - 받은 데이터 (전송이 끝난 뒤에 채워진다)
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → USB_MSD_Flush() → usb_sendSCSICommand() → usb_inTransaction() → uhci_inTransaction()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_inTransaction() → uhci_inTransaction()
 *  호출하는 곳 : usb_inTransaction()
 *  호출하는 함수 : uhci_createTD_IO(), printf(), paging_getPhysAddr()
 */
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
    printf("\nuhci_in - \ttoggle: %d \tlength: %d \tdev: %d \tendp: %d", toggle, length, transfer->device->num, transfer->endpoint->address);
  #endif

    if (transfer->transactions.tail)
    {
        uhciTD_t* uTD_last = ((usb_transaction_t*)transfer->transactions.tail->data)->data;
        // [비트] 아래 4비트를 비우고 비트 2(세로 먼저)를 켠다
        uTD_last->next = (paging_getPhysAddr(uTD) & 0xFFFFFFF0) | BIT_Vf; // build vertical TD queue // BIT_Vf=1 Depth first, BIT_Vf=0 Breadth first
        if (transfer->type == USB_INTERRUPT) // Refresh duplicate
            uTD_last[1].next = uTD_last[0].next;
    }
}

/**
 *  보내기 단계 넣기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *           usbTransaction (usb_transaction_t*) - 트랜잭션
 *           toggle (bool) - 데이터 순서 (DATA0이면 false, DATA1이면 true)
 *           buffer (const void*) - 보낼 데이터
 *           length (size_t) - 데이터의 바이트 수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_outTransaction() → uhci_outTransaction()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_outTransaction() → uhci_outTransaction()
 *  호출하는 곳 : usb_outTransaction()
 *  호출하는 함수 : uhci_createTD_IO(), memcpy(), printf(), paging_getPhysAddr()
 */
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
        memcpy(uTD->virtBuffer, buffer, length);
    }

  #ifdef _UHCI_DIAGNOSIS_
    printf("\nuhci_out - \ttoggle: %d \tlength: %d \tdev: %d \tendp: %d", toggle, length, transfer->device->num, transfer->endpoint->address);
  #endif

    if (transfer->transactions.tail)
    {
        uhciTD_t* uTD_last = ((usb_transaction_t*)transfer->transactions.tail->data)->data;
        // [비트] 아래 4비트를 비우고 비트 2(세로 먼저)를 켠다
        uTD_last->next = (paging_getPhysAddr(uTD) & 0xFFFFFFF0) | BIT_Vf; // build vertical TD queue // BIT_Vf=1 Depth first, BIT_Vf=0 Breadth first
        if (transfer->type == USB_INTERRUPT) // Refresh duplicate
            uTD_last[1].next = uTD_last[0].next;
    }
}

/**
 *  QH에 전송 조각을 연결하고 시작하기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → uhci_scheduleTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer() → uhci_scheduleTransfer()
 *  호출하는 곳 : usb_scheduleTransfer()
 *  호출하는 함수 : printf(), usb_lock(), paging_getPhysAddr(), uhci_updateFrameList(), usb_unlock(), uhci_fillQH(), InPortWord, OutPortWord
 */
void uhci_scheduleTransfer(usb_transfer_t* transfer)
{
  #ifdef _UHCI_DIAGNOSIS_
    printf("\n\nuhci_issue_Transfer");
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
            // [비트] 비트 1 = 가리키는 것이 QH다
            iqh->qh.next = (uint32_t)(paging_getPhysAddr(u->interruptQHHead) | BIT_QH);
        else
            // [비트] 비트 1 = 가리키는 것이 QH다
            iqh->qh.next = (uint32_t)(paging_getPhysAddr(u->qhPointerVirt) | BIT_QH);

        // [비트] 아래 4비트를 비운다 (0 = 전송 조각)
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
    // [비트] 컨트롤러가 멈춰 있으면 다시 실행한다
    if (InPortWord(u->bar + UHCI_USBSTS) & UHCI_STS_HCHALTED)
    {
        OutPortWord(u->bar + UHCI_FRNUM, 0);
        // [비트] 실행 비트를 켠다
        OutPortWord(u->bar + UHCI_USBCMD, InPortWord(u->bar + UHCI_USBCMD) | UHCI_CMD_RS);
    }
}

/**
 *  인터럽트 전송에 새 데이터가 왔는지 확인하고, 왔으면 다음 읽기를 준비하기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : bool - 왔고 오류가 없으면 true
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → uhci_pollTransfer()
 *  호출하는 곳 : usb_pollTransfer()
 *  호출하는 함수 : isTransactionSuccessful(), memcpy(), paging_getPhysAddr()
 */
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
        memcpy(uTD, uTD + 1, sizeof(*uTD));
    }

    // Re-arm QH transfer pointer ONLY (do NOT overwrite qh->next so sibling HID QHs stay chained!)
    uhciQH_t* qh = (uhciQH_t*)transfer->data;
    uhciTD_t* firstTD = ((usb_transaction_t*)transfer->transactions.head->data)->data;
    // [비트] 아래 4비트를 비운다 (0 = 전송 조각)
    qh->transfer = (uint32_t)(paging_getPhysAddr(firstTD) & 0xFFFFFFF0);

    return transfer->success;
}

/**
 *  전송 조각이 요청한 바이트 수
 *
 *  입력   : uTD (const uhciTD_t*) - 전송 조각
 *  반환   : uint32_t - 바이트 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_waitForTransfer() → uhci_waitForTransfer() → uhci_tdRequested()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_waitForTransfer() → uhci_waitForTransfer() → uhci_tdRequested()
 *  호출하는 곳 : uhci_waitForTransfer()
 */
// [비트] 길이는 1을 뺀 값으로 적혀 있다. 0x7FF는 0을 뜻한다
static uint32_t uhci_tdRequested(const uhciTD_t* uTD) { return (uTD->maxLength    + 1U) & 0x7FF; }
/**
 *  전송 조각이 옮긴 바이트 수
 *
 *  입력   : uTD (const uhciTD_t*) - 전송 조각
 *  반환   : uint32_t - 바이트 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_waitForTransfer() → uhci_waitForTransfer() → uhci_tdDone()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_waitForTransfer() → uhci_waitForTransfer() → uhci_tdDone()
 *  호출하는 곳 : uhci_waitForTransfer()
 */
// [비트] 길이는 1을 뺀 값으로 적혀 있다. 0x7FF는 0을 뜻한다
static uint32_t uhci_tdDone(const uhciTD_t* uTD)      { return (uTD->actualLength + 1U) & 0x7FF; }

/**
 *  장치나 그 장치가 꽂힌 포트가 빠졌는가
 *
 *  입력   : u (uhci_t*) - 컨트롤러
 *           transfer (usb_transfer_t*) - 전송
 *  반환   : bool - 빠졌으면 true
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_waitForTransfer() → uhci_waitForTransfer() → uhci_unplugged()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_waitForTransfer() → uhci_waitForTransfer() → uhci_unplugged()
 *  호출하는 곳 : uhci_waitForTransfer()
 *  호출하는 함수 : InPortWord
 */
static bool uhci_unplugged(uhci_t* u, usb_transfer_t* transfer)
{
    if (transfer->device->gone)
        return true;
    uint8_t j;
    for (j = 0; j < u->hc.rootPortCount; j++)
        if (u->hc.ports.data[j] == transfer->device->port->data)
            // [비트] 비트 0 = 꽂힘
            return !(InPortWord(u->bar + UHCI_PORTSC1 + 2*j) & UHCI_PORT_CS);
    return false;
}

/**
 *  전송이 끝날 때까지 기다리고 받은 데이터를 옮기기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_waitForTransfer() → uhci_waitForTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_waitForTransfer() → uhci_waitForTransfer()
 *  호출하는 곳 : usb_waitForTransfer()
 *  호출하는 함수 : GetTickCount(), isTransactionSuccessful(), uhci_tdDone(), uhci_tdRequested(), paging_getPhysAddr(), uhci_unplugged(), DebugLog_Write(), usb_delayMs(), usb_unlock(), uhci_showStatusbyteTD(), printf()
 */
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
                // [비트] 아래 4비트를 비운다 (0 = 전송 조각)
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
    // [비트] BIT_T가 1이면 QH에 남은 조각이 없다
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
    printf("\nQH:%d,QH->tfer:%d,", paging_getPhysAddr(transfer->data), ((uhciQH_t*)transfer->data)->transfer);

    for (elem = transfer->transactions.head; elem != 0; elem = elem->next)
    {
        uhciTD_t* uTD = ((usb_transaction_t*)elem->data)->data;

        if (elem == transfer->transactions.head)
        {
            printf("\nTD:%d->%d,", paging_getPhysAddr(uTD), uTD->next);
        }
        else
        {
            printf(" TD:%d->%d,", paging_getPhysAddr(uTD), uTD->next);
        }
    }
    #endif

    if (transfer->success)
    {
        #ifdef _UHCI_DIAGNOSIS_
        printf("\nTransfer successful.");
        #endif
    }
}

/**
 *  전송 없애기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_destructTransfer() → uhci_destructTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_destructTransfer() → uhci_destructTransfer()
 *  호출하는 곳 : usb_destructTransfer()
 *  호출하는 함수 : usb_lock(), uhci_updateFrameList(), usb_unlock(), usb_delayMs(), FreeMemory()
 */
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

/**
 *  빈 전송 조각 만들기
 *
 *  입력   : next (uintptr_t) - 다음 조각의 주소, 끝이면 BIT_T
 *           port (hc_port_t*) - 장치가 꽂힌 포트
 *           duplicates (size_t) - 똑같은 사본을 뒤에 더 만들 수 (인터럽트 전송을 되풀이할 때 되돌리는 데 쓴다)
 *  반환   : uhciTD_t* - 전송 조각
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_outTransaction() → uhci_outTransaction() → uhci_createTD_IO() → uhci_allocTD()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_outTransaction() → uhci_outTransaction() → uhci_createTD_IO() → uhci_allocTD()
 *  호출하는 곳 : uhci_createTD_SETUP(), uhci_createTD_IO()
 *  호출하는 함수 : AllocateMemory(), memset(), paging_getPhysAddr()
 */
static uhciTD_t* uhci_allocTD(uintptr_t next, hc_port_t* port, size_t duplicates)
{
    size_t size = (1 + duplicates) * sizeof(uhciTD_t);
    uhciTD_t* td = (uhciTD_t*)AllocateMemory(size); // 16 byte alignment
    memset(td, 0, size);

    if (next != BIT_T)
        // [비트] 아래 4비트를 비우고 비트 2(세로 먼저)를 켠다
        td->next = (paging_getPhysAddr((void*)next) & 0xFFFFFFF0) | BIT_Vf;
    else
        td->next = BIT_T;

    td->errorCounter       = 3;                // Stop after three errors
    td->lowSpeedDevice     = (port->device->speed==USB_LOWSPEED)?1:0;
    td->active             = 1;                // to be executed
    td->intOnComplete      = 0;                // We want an interrupt after complete transfer

    return td;
}

/**
 *  전송 조각에 버퍼 붙이기
 *
 *  입력   : td (uhciTD_t*) - 전송 조각
 *           length (size_t) - 데이터의 바이트 수
 *  반환   : void* - 버퍼
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_outTransaction() → uhci_outTransaction() → uhci_createTD_IO() → uhci_allocTDbuffer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_outTransaction() → uhci_outTransaction() → uhci_createTD_IO() → uhci_allocTDbuffer()
 *  호출하는 곳 : uhci_createTD_SETUP(), uhci_createTD_IO()
 *  호출하는 함수 : AllocateMemory(), paging_getPhysAddr()
 */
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


/**
 *  SETUP 조각 만들기 (요청 8바이트)
 *
 *  입력   : port (hc_port_t*) - 장치가 꽂힌 포트
 *           next (uintptr_t) - 다음 조각의 주소, 끝이면 BIT_T
 *           toggle (bool) - 데이터 순서 (DATA0이면 false, DATA1이면 true)
 *           type (uint8_t) - 요청 종류
 *           req (uint8_t) - 요청 번호
 *           hiVal (uint8_t) - wValue의 위 바이트
 *           loVal (uint8_t) - wValue의 아래 바이트
 *           i (uint16_t) - wIndex
 *           length (uint16_t) - 데이터의 바이트 수
 *           device (uint32_t) - 장치 주소
 *           endpoint (uint8_t) - 엔드포인트 번호
 *  반환   : uhciTD_t* - 전송 조각
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_setupTransaction() → uhci_setupTransaction() → uhci_createTD_SETUP()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbControl() → usb_controlSet() → usb_setupTransaction() → uhci_setupTransaction() → uhci_createTD_SETUP()
 *  호출하는 곳 : uhci_setupTransaction()
 *  호출하는 함수 : uhci_allocTD(), uhci_allocTDbuffer()
 */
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

/**
 *  받기나 보내기 조각 만들기
 *
 *  입력   : port (hc_port_t*) - 장치가 꽂힌 포트
 *           next (uintptr_t) - 다음 조각의 주소, 끝이면 BIT_T
 *           direction (uint8_t) - 방향
 *           toggle (bool) - 데이터 순서 (DATA0이면 false, DATA1이면 true)
 *           tokenBytes (uint16_t) - 바이트 수
 *           device (uint32_t) - 장치 주소
 *           endpoint (uint8_t) - 엔드포인트 번호
 *           buffer (void*) - 쓸 버퍼. 0이면 새로 만든다
 *           duplicates (size_t) - 똑같은 사본을 뒤에 더 만들 수 (인터럽트 전송을 되풀이할 때 되돌리는 데 쓴다)
 *  반환   : uhciTD_t* - 전송 조각
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_outTransaction() → uhci_outTransaction() → uhci_createTD_IO()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_outTransaction() → uhci_outTransaction() → uhci_createTD_IO()
 *  호출하는 곳 : uhci_inTransaction(), uhci_outTransaction()
 *  호출하는 함수 : uhci_allocTD(), paging_getPhysAddr(), uhci_allocTDbuffer(), memcpy()
 */
static uhciTD_t* uhci_createTD_IO(hc_port_t* port, uintptr_t next, uint8_t direction, bool toggle, uint16_t tokenBytes, uint32_t device, uint8_t endpoint, void* buffer, size_t duplicates)
{
    uhciTD_t* td = uhci_allocTD(next, port, duplicates);

    td->PacketID      = direction; // UHCI_TD_IN or UHCI_TD_OUT

    if (tokenBytes)
        // [비트] 1을 뺀 값을 11비트로 적는다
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
        memcpy(td + i + 1, td, sizeof(*td));
    }
    return (td);
}

/**
 *  QH 채우기
 *
 *  입력   : u (uhci_t*) - 컨트롤러
 *           firstTD (const uhciTD_t*) - 첫 전송 조각
 *           terminate (bool) - true면 다음 QH가 없다
 *  출력   : head (uhciQH_t*) - QH
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → uhci_scheduleTransfer() → uhci_fillQH()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer() → uhci_scheduleTransfer() → uhci_fillQH()
 *  호출하는 곳 : uhci_resetHC(), uhci_scheduleTransfer()
 *  호출하는 함수 : paging_getPhysAddr()
 */
static void uhci_fillQH(uhci_t* u, uhciQH_t* head, const uhciTD_t* firstTD, bool terminate)
{
    if (terminate)
        head->next = BIT_T;
    else
        // [비트] 비트 1 = 가리키는 것이 QH다
        head->next = paging_getPhysAddr(u->qhPointerVirt) | BIT_QH;

    if (firstTD == 0)
        head->transfer = BIT_T;
    else
        // [비트] 아래 4비트를 비운다 (0 = 전송 조각)
        head->transfer = (paging_getPhysAddr(firstTD) & 0xFFFFFFF0);
}


////////////////////
// analysis tools //
////////////////////

/**
 *  전송 조각의 상태를 글로 출력
 *
 *  입력   : uTD (uhciTD_t*) - 전송 조각
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_waitForTransfer() → uhci_waitForTransfer() → uhci_showStatusbyteTD()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_waitForTransfer() → uhci_waitForTransfer() → uhci_showStatusbyteTD()
 *  호출하는 곳 : uhci_waitForTransfer()
 *  호출하는 함수 : printf()
 */
static void uhci_showStatusbyteTD(uhciTD_t* uTD)
{
    if (uTD->bitstuffError)     printf("\nBitstuff Error ");          // receive data stream contained a sequence of more than 6 ones in a row
    if (uTD->crc_timeoutError)  printf("\nNo Response from Device "); // no response from the device (CRC or timeout)
    if (uTD->nakReceived)       printf("\nNAK received ");            // NAK handshake
    if (uTD->babbleDetected)    printf("\nBabble detected ");         // Babble (fatal error), e.g. more data from the device than MAXP
    if (uTD->dataBufferError)   printf("\nData Buffer Error ");       // HC cannot keep up with the data  (overrun) or cannot supply data fast enough (underrun)
    if (uTD->stall)             printf("\tStalled ");                 // can be caused by babble, error counter (0) or STALL from device
    if (uTD->active)            printf("\tHC still active ");         // 1: HC will execute   0: set by HC after excution (HC will not excute next time)
  #ifdef _UHCI_DIAGNOSIS_
    if (uTD->intOnComplete)     printf("\ninterrupt on complete ");   // 1: HC issues interrupt on completion of the frame in which the TD is executed
    if (uTD->isochrSelect)      printf("\nisochronous TD ");          // 1: Isochronous TD
    if (uTD->lowSpeedDevice)    printf("\nLowspeed Device ");         // 1: LS      0: FS
    if (uTD->shortPacketDetect) printf("\nShortPacketDetect ");       // 1: enable  0: disable
  #endif
}

/**
 *  전송 조각이 오류 없이 끝났는가
 *
 *  입력   : uTD (uhciTD_t*) - 전송 조각
 *  반환   : bool - 성공이면 true
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → uhci_pollTransfer() → isTransactionSuccessful()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_waitForTransfer() → uhci_waitForTransfer() → isTransactionSuccessful()
 *  호출하는 곳 : uhci_pollTransfer(), uhci_waitForTransfer()
 */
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
