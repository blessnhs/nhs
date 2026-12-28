/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss f泥큥 die Verwendung dieses Sourcecodes siehe unten
*/
/**
 *  파일 : USB/ehci.c
 *
 *  전체 기능 : USB 2 컨트롤러(EHCI) 드라이버: 초기화, 포트 확인, 전송
 *    제어와 벌크 전송은 비동기 목록에, 인터럽트와 등시 전송은 1024칸의 주기 목록에 넣는다 (목록 처리는 ehciQHqTD.c)
 *    고속 장치만 다룬다. 포트에 느린 장치가 꽂히면 짝이 되는 UHCI/OHCI에 포트를 넘기고, 고속 허브 아래의 느린 장치는 나누어 보내기(split)로 다룬다
 *    PrettyOS 프로젝트의 코드를 바탕으로 한다 (라이선스는 파일 끝에 있다)
 *
 *  이 파일을 쓰는 곳 : USB/usb_hc.c
 */

#include "ehci.h"
#include "ehciQHqTD.h"
#include "irq.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../PIT.h"
#include "../DebugLog.h"

static list_t ehci = list_init();


static void ehci_handler(pciDev_t* device);
static void ehci_deactivateLegacySupport(ehci_t* e);
static void ehci_analyze(ehci_t* e);
static void ehci_checkPortLineStatus(ehci_t* e, uint8_t j);
static void ehci_detectDevice(ehci_t* e, uint8_t j);
static void ehci_start(ehci_t* e);
static void ehci_initHC(ehci_t* e);
static void ehci_startHC(ehci_t* e);
static void ehci_resetHC(ehci_t* e);
static void ehci_enablePorts(ehci_t* e);
static void ehci_portCheck(ehci_t* e);
static void ehci_showUSBSTS(ehci_t* e);


/**
 *  PCI에서 찾은 EHCI 컨트롤러 초기화
 *
 *  입력   : PCIdev (pciDev_t*) - PCI 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → ehci_install()
 *  호출하는 곳 : usb_hc_install()
 *  호출하는 함수 : list_alloc_elem(), pci_aquireMemoryForMMIO(), printf(), hc_constructRootPorts(), list_append_elem(), ehci_analyze(), ehci_start()
 */
void ehci_install(pciDev_t* PCIdev)
{
    element* elem = list_alloc_elem(sizeof(ehci_t), "ehci");
    ehci_t* e             = elem->data;
    e->PCIdevice          = PCIdev;
    e->PCIdevice->data    = e;
    e->enabledPortFlag    = false;
    e->USBasyncIntPending = false;
    e->idleQH = e->intQH = 0;

    // Get MMIO space
    e->bar = 0;
    uint8_t i = 0;
    for (i = 0; i < 6 && !e->bar; i++)
    {
        e->bar = (uintptr_t)pci_aquireMemoryForMMIO(PCIdev->bar + i);
    }
    if (!e->bar)
    {
        printf("\nEHCI: No valid MMIO BAR found!");
        return;
    }

    e->CapRegs   = (ehci_CapRegs_t*) e->bar;
    e->OpRegs    = (ehci_OpRegs_t*)(e->bar + e->CapRegs->CAPLENGTH);
    // [비트] 비트 3~0 = 포트 수
    hc_constructRootPorts(&e->hc, (e->CapRegs->HCSPARAMS & 0x000F), &USB_EHCI);
    // [비트] 비트 7~4 = 등시 전송을 미리 넣어야 하는 간격
    e->isochronousSchedulingThreshold = (e->CapRegs->HCCPARAMS & 0xF0) >> 4;
    list_append_elem(&ehci, elem);

    ehci_analyze(e); // get data (capregs, opregs)

    static uint8_t numPorts = 0;

    ehci_start(e);

    /*
    char str[10];
    snprintf(str, 10, "EHCI %u", ++numPorts);

    task_t* thread = create_cthread((void*)&ehci_start, str);
    task_passStackParameter(thread, &e, sizeof(e));
    scheduler_insertTask(thread);

    */
}

/**
 *  컨트롤러의 정보 출력 (진단용으로 빌드할 때)
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → ehci_install() → ehci_analyze()
 *  호출하는 곳 : ehci_install()
 *  호출하는 함수 : printf(), paging_getPhysAddr()
 */
void ehci_analyze(ehci_t* e)
{
  #ifdef _EHCI_DIAGNOSIS_
    printf("\nEHCI bar get_physAddress: %Xh\n", (uintptr_t)paging_getPhysAddr((void*)e->bar));
    printf("HCIVERSION: %xh ",  e->CapRegs->HCIVERSION);             // Interface Version Number
    printf("HCSPARAMS: %Xh ",   e->CapRegs->HCSPARAMS);              // Structural Parameters
    printf("Ports: %u",         e->hc.rootPortCount);                // Number of Ports
    printf("\nHCCPARAMS: %Xh ", e->CapRegs->HCCPARAMS);              // Capability Parameters
    if (BYTE2(e->CapRegs->HCCPARAMS)==0) printf("No ext. capabil."); // Extended Capabilities Pointer
    printf("\nOpRegs Address: %Xh", e->OpRegs);                      // Host Controller Operational Registers
  #endif
}

/**
 *  컨트롤러 시작하기: 켜기 → 처음 상태로 → 실행 → 포트 확인
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_start()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_start()
 *  호출하는 곳 : ehci_install(), ehci_pollDisk()
 *  호출하는 함수 : printf(), ehci_initHC(), ehci_resetHC(), ehci_startHC(), ehci_initializeAsyncScheduler(), ehci_enablePorts(), ehci_showUSBSTS()
 */
void ehci_start(ehci_t* e)
{
    printf("Start EHCI Host Controller:");

    ehci_initHC(e);
    ehci_resetHC(e);
    ehci_startHC(e);
    ehci_initializeAsyncScheduler(e);

    // [비트] HCHalted가 0이면 동작 중이다
    if (!(e->OpRegs->USBSTS & STS_HCHALTED))
    {
        ehci_enablePorts(e);
    }
    else
    {
        printf("\nFatal Error: HCHalted set. Ports cannot be enabled.");
        ehci_showUSBSTS(e);
    }

    printf("\n\n>>> Press key to close this console. <<<");
//    getch();
}

/**
 *  PCI 장치로 켜고 인터럽트 등록하기
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_start() → ehci_initHC()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_start() → ehci_initHC()
 *  호출하는 곳 : ehci_start()
 *  호출하는 함수 : printf(), pci_configRead(), pci_configWrite_word(), irq_installPCIHandler(), ehci_handler()(주소를 넘김)
 */
void ehci_initHC(ehci_t* e)
{
    printf(" Initialize %d",e->PCIdevice->irq);

    // prepare PCI command register
    uint16_t pciCommandRegister = pci_configRead(e->PCIdevice, PCI_COMMAND, 2);
    // [비트] 메모리 접근과 DMA(버스 마스터)를 켠다
    pci_configWrite_word(e->PCIdevice, PCI_COMMAND, pciCommandRegister | PCI_CMD_MMIO | PCI_CMD_BUSMASTER); // resets status register, sets command register

  #ifdef _EHCI_DIAGNOSIS_
    uint8_t pciCapabilitiesList = pci_configRead(e->PCIdevice, PCI_CAPLIST, 1);
    printf("\nPCI Command Register before:          %xh", pciCommandRegister);
    printf("\nPCI Command Register plus bus master: %xh", pci_configRead(e->PCIdevice, PCI_COMMAND, 2));
    printf("\nPCI Capabilities List: first Pointer: %yh", pciCapabilitiesList);

    if (pciCapabilitiesList) // pointer != 0
    {
        uint16_t nextCapability = 0;
        do
        {
            nextCapability = pci_configRead(e->PCIdevice, BYTE2(nextCapability), 2);
            printf("\nPCI Capabilities List: ID: %yh, next Pointer: %yh", BYTE1(nextCapability), BYTE2(nextCapability));
        } while (BYTE2(nextCapability)); // pointer to next capability != 0
    }
  #endif

    if (!e->irqInstalled) // not again when the controller is restarted
    {
        irq_installPCIHandler(e->PCIdevice->irq, ehci_handler, e->PCIdevice);
        e->irqInstalled = true;
    }
}

/**
 *  BIOS에서 넘겨받고, 목록을 만들고, 실행하기
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_start() → ehci_startHC()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_start() → ehci_startHC()
 *  호출하는 곳 : ehci_start()
 *  호출하는 함수 : printf(), ehci_deactivateLegacySupport(), ehci_initializePeriodicList()
 */
void ehci_startHC(ehci_t* e)
{
    printf(" Start");

    /*
    Intel Intel(R) 82801EB (ICH5), 82801ER (ICH5R), and 82801DB (ICH4)
    Enhanced Host Controller Interface (EHCI) Programmer's Reference Manual (PRM) April 2003:
    After the reset has completed, the system software must reinitialize the host controller so as to
    return the host controller to an operational state (See Section 4.3.3.3, Post-Operating System Initialization)

    ... software must complete the controller initialization by performing the following steps:
    */

    // 1. Claim/request ownership of the EHCI. This process is described in detail in Section 5 - EHCI Ownership.
    ehci_deactivateLegacySupport(e);

    // 2. Program the CTRLDSSEGMENT register. This value must be programmed since the ICH4/5 only uses 64bit addressing
    //    (See Section 4.3.3.1.2-HCCPARAMS - Host Controller Capability Parameters).
    //    This register must be programmed before the periodic and asynchronous schedules are enabled.
    e->OpRegs->CTRLDSSEGMENT = 0; // Program the CTRLDSSEGMENT register with 4-GiB-segment where all of the interface data structures are allocated.

    // TEST: periodic list
    ehci_initializePeriodicList(e);
    // 3. Determine which events should cause an interrupt. System software programs the USB2INTR register
    //    with the appropriate value. See Section 9 - Hardware Interrupt Routing - for additional details.
    e->OpRegs->USBSTS = 0x0000103F; // Note: Always insure that the USB2STS registers bits 5:0 are clear
    // [비트] 받을 인터럽트의 비트를 모두 켠다
    e->OpRegs->USBINTR = STS_ASYNC_INT|STS_HOST_SYSTEM_ERROR|STS_PORT_CHANGE|STS_USBERRINT|STS_USBINT/*|STS_FRAMELIST_ROLLOVER*/;
    // 4. Program the USB2CMD.InterruptThresholdControl bits to set the desired interrupt threshold
    // [비트] 인터럽트를 8마이크로프레임(1ms)에 한 번으로 모은다
    e->OpRegs->USBCMD |= CMD_8_MICROFRAME;

    //    and turn the host controller ON via setting the USB2CMD.Run/Stop bit. Setting the Run/Stop
    //    bit with both the periodic and asynchronous schedules disabled will still allow interrupts and
    //    enabled port events to be visible to software
    // [비트] HCHalted가 1이면 아직 멈춰 있다
    if (e->OpRegs->USBSTS & STS_HCHALTED)
    {
        // [비트] 실행 비트를 켠다
        e->OpRegs->USBCMD |= CMD_RUN_STOP; // set Run-Stop-Bit
    }
    // 5. Write a 1 to CONFIGFLAG register to default-route all ports to the EHCI. The EHCI can temporarily release control
    //    of the port to a cHC by setting the PortOwner bit in the PORTSC register to a one
    e->OpRegs->CONFIGFLAG = CF; // if zero, EHCI is not enabled and all usb devices go to the cHC

  #ifdef _EHCI_DIAGNOSIS_
    // 60 bits = 15 nibble  for the 15 possible ports of the EHCI show number of cHC
    // [비트] 64비트 값을 위아래 32비트로 나누어 출력한다
    printf("\nHCSPPORTROUTE_Hi: %X  HCSPPORTROUTE_Lo: %X", (uint32_t)(e->CapRegs->HCSPPORTROUTE<<32), (uint32_t)(e->CapRegs->HCSPPORTROUTE));
    // There VMWare has a bug! You can write to this Read-Only register, and then it does not reset.
  #endif

}

/**
 *  컨트롤러를 멈추고 처음 상태로 만들기
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_start() → ehci_resetHC()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_start() → ehci_resetHC()
 *  호출하는 곳 : ehci_start()
 *  호출하는 함수 : usb_delayMs(), printf()
 */
void ehci_resetHC(ehci_t* e)
{
    printf(" Reset");
    /*
    Intel Intel(R) 82801EB (ICH5), 82801ER (ICH5R), and 82801DB (ICH4)
    Enhanced Host Controller Interface (EHCI) Programmer's Reference Manual (PRM) April 2003

    To initiate a host controller reset system software must:
    */

    // 1. Stop the host controller.
    //    System software must program the USB2CMD.Run/Stop bit to 0 to stop the host controller.
    // [비트] 실행 비트를 끈다
    e->OpRegs->USBCMD &= ~CMD_RUN_STOP;            // set Run-Stop-Bit to 0

    // 2. Wait for the host controller to halt.
    //    To determine when the host controller has halted, system software must read the USB2STS.HCHalted bit;
    //    the host controller will set this bit to 1 as soon as
    //    it has successfully transitioned from a running state to a stopped state (halted).
    //    Attempting to reset an actively running host controller will result in undefined behavior.
    // [비트] HCHalted가 1이 될 때까지 기다린다
    EHCI_WAIT(e->OpRegs->USBSTS & STS_HCHALTED, 100); // takes up to 16 microframes (2 ms)

    // 3. Program the USB2CMD.HostControllerReset bit to a 1.
    //    This will cause the host controller to begin the host controller reset.
    // [비트] 초기화를 시작한다
    e->OpRegs->USBCMD |= CMD_HCRESET;              // set Reset-Bit to 1

    // 4. Wait until the host controller has completed its reset.
    // To determine when the reset is complete, system software must read the USB2CMD.HostControllerReset bit;
    // the host controller will set this bit to 0 upon completion of the reset.
    // [비트] 초기화가 끝나면 이 비트가 0이 된다
    EHCI_WAIT((e->OpRegs->USBCMD & CMD_HCRESET) == 0, 250);
    if (e->OpRegs->USBCMD & CMD_HCRESET)
        printf("Timeout Error: HC Reset-Bit still set to 1\n");
}

/**
 *  BIOS가 쓰던 컨트롤러를 넘겨받기
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_start() → ehci_startHC() → ehci_deactivateLegacySupport()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_start() → ehci_startHC() → ehci_deactivateLegacySupport()
 *  호출하는 곳 : ehci_startHC()
 *  호출하는 함수 : usb_delayMs(), printf(), pci_configRead(), pci_configWrite_byte(), pci_configWrite_dword()
 */
void ehci_deactivateLegacySupport(ehci_t* e)
{
    pciDev_t* dev = e->PCIdevice;
    uint8_t eecp = BYTE2(e->CapRegs->HCCPARAMS);

  #ifdef _EHCI_DIAGNOSIS_
    printf("\nDeactivateLegacySupport: eecp = %yh\n",eecp);
  #endif
    /*
    cf. EHCI 1.0 spec, 2.2.4 HCCPARAMS - Capability Parameters, Bit 15:8 (BYTE2)
    EHCI Extended Capabilities Pointer (EECP). Default = Implementation Dependent.
    This optional field indicates the existence of a capabilities list.
    A value of 00h indicates no extended capabilities are implemented.
    A non-zero value in this register indicates the offset in PCI configuration space
    of the first EHCI extended capability. The pointer value must be 40h or greater
    if implemented to maintain the consistency of the PCI header defined for this class of device.
    */
    // cf. http://wiki.osdev.org/PCI#PCI_Device_Structure

    //   eecp     // RO - This field identifies the extended capability.
                  //      01h identifies the capability as Legacy Support.
    if (eecp >= 0x40)
    {
        uint8_t eecp_id=0;

        while (eecp) // 00h indicates end of the ext. cap. list.
        {
          #ifdef _EHCI_DIAGNOSIS_
            printf("eecp = %yh, ",eecp);
          #endif
            eecp_id = pci_configRead(dev, eecp, 1);
          #ifdef _EHCI_DIAGNOSIS_
            printf("eecp_id = %xh\n",eecp_id);
          #endif
            if (eecp_id == 1)
            {
                break;
            }
            eecp = pci_configRead(dev, eecp + 1, 1);
        }
        uint8_t BIOSownedSemaphore = eecp + 2; // R/W - only Bit 16 (Bit 23:17 Reserved, must be set to zero)
        uint8_t OSownedSemaphore   = eecp + 3; // R/W - only Bit 24 (Bit 31:25 Reserved, must be set to zero)
        uint8_t USBLEGCTLSTS       = eecp + 4; // USB Legacy Support Control/Status (DWORD, cf. EHCI 1.0 spec, 2.1.8)

        // Legacy-Support-EC found? BIOS-Semaphore set?
        // [비트] 비트 0이 1이면 BIOS가 쓰고 있다
        if (eecp_id == 1 && (pci_configRead(dev, BIOSownedSemaphore, 1) & 0x01))
        {
          #ifdef _EHCI_DIAGNOSIS_
            printf("set OS-Semaphore.\n");
          #endif
            pci_configWrite_byte(dev, OSownedSemaphore, 0x01);
            // [비트] BIOS가 놓을 때까지 기다린다
            EHCI_WAIT((pci_configRead(dev, BIOSownedSemaphore, 1) & 0x01) == 0, 1000);
            EHCI_WAIT((pci_configRead(dev, OSownedSemaphore, 1) & 0x01) != 0, 100);
          #ifdef _EHCI_DIAGNOSIS_
            printf("Check: BIOSownedSemaphore: %u OSownedSemaphore: %u\n",
                pci_configRead(dev, BIOSownedSemaphore, 1),
                pci_configRead(dev, OSownedSemaphore, 1));
          #endif

            // USB SMI Enable R/W. 0=Default.
            // The OS tries to set SMI to disabled in case that BIOS bit stays at one.
            pci_configWrite_dword(dev, USBLEGCTLSTS, 0x0); // USB SMI disabled
        }
      #ifdef _EHCI_DIAGNOSIS_
        else
        {
            printf("\nBIOS did not own the EHCI. No action needed.\n");
        }
    }
    else
    {
        printf("No valid eecp found.\n");
  #endif
    }

}

/**
 *  포트 레지스터의 비트를 켜고 끄기
 *
 *  기능   : 바뀜 표시는 1을 쓰면 지워지므로, 그냥 "|="을 쓰면 아직 처리하지 않은 표시까지 사라진다
 *  입력   : e (ehci_t*) - 컨트롤러
 *           j (uint8_t) - 포트 번호 (0부터)
 *           set (uint32_t) - 켤 비트
 *           clear (uint32_t) - 끌 비트
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_portCheck() → ehci_writePort()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_portCheck() → ehci_writePort()
 *  호출하는 곳 : ehci_enablePorts(), ehci_resetPort(), ehci_portCheck(), ehci_checkPortLineStatus(), ehci_detectDevice()
 */
static void ehci_writePort(ehci_t* e, uint8_t j, uint32_t set, uint32_t clear)
{
    // [비트] 바뀜 표시와 끌 비트를 0으로 하고 켤 비트를 넣는다
    e->OpRegs->PORTSC[j] = (e->OpRegs->PORTSC[j] & ~(PSTS_CHANGE_BITS | clear)) | set;
}

/**
 *  모든 포트에 전원을 넣고 확인하기
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_start() → ehci_enablePorts()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_start() → ehci_enablePorts()
 *  호출하는 곳 : ehci_start()
 *  호출하는 함수 : ehci_writePort(), usb_delayMs(), ehci_portCheck()
 */
void ehci_enablePorts(ehci_t* e)
{
    uint8_t j=0;
    for (j=0; j<e->hc.rootPortCount; j++)
        ehci_writePort(e, j, PSTS_POWERON, 0);
    usb_delayMs(100); // power good, connect debounce

    e->enabledPortFlag = true;
    ehci_portCheck(e);
}

/**
 *  포트를 다시 시작하기 (50ms)
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *           j (uint8_t) - 포트 번호 (0부터)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → [USB_EHCI] ehci_pollDisk() → ehci_portCheck() → ehci_checkPortLineStatus() → ehci_detectDevice() → ehci_resetPort()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_portCheck() → ehci_checkPortLineStatus() → ehci_detectDevice() → ehci_resetPort()
 *  호출하는 곳 : ehci_detectDevice()
 *  호출하는 함수 : usb_delayMs(), printf(), ehci_writePort(), ehci_showUSBSTS()
 */
void ehci_resetPort(ehci_t* e, uint8_t j)
{
  #ifdef _EHCI_DIAGNOSIS_
    printf("Reset port %u\n", j+1);
  #endif

    // This field is zero if Port Power is zero.
    ehci_writePort(e, j, PSTS_POWERON, 0);

    /*
     The HCHalted bit in the USBSTS register should be a zero before software attempts to use this bit.
     The host controller may hold Port Reset asserted to a one when the HCHalted bit is a one.
    */
    // [비트] HCHalted가 1이면 컨트롤러가 멈춰 있다
    if (e->OpRegs->USBSTS & STS_HCHALTED) // TEST
    {
        printf("\nHCHalted set to 1 (Not OK!)");
        ehci_showUSBSTS(e);
    }

    /*
     When software writes a one to this bit (from a zero), the bus reset sequence as defined in the USB Specification Revision 2.0 is started.
     Software writes a zero to this bit to terminate the bus reset sequence.
     Software must keep this bit at a one long enough to ensure the reset sequence, as specified in the USB Specification Revision 2.0, completes.
     Note: when software writes this bit to a one, it must also write a zero to the Port Enable bit.
    */
    // start reset sequence
    ehci_writePort(e, j, PSTS_PORT_RESET, PSTS_ENABLED);
    usb_delayMs(50);             // USB 2.0 spec: 50 ms port reset
    ehci_writePort(e, j, 0, PSTS_PORT_RESET); // stop reset sequence

    // [비트] 다시 시작이 끝나면 이 비트가 0이 된다
    EHCI_WAIT((e->OpRegs->PORTSC[j] & PSTS_PORT_RESET) == 0, 10); // spec: at most 2 ms
    usb_delayMs(10);             // USB 2.0, 7.1.7.5: reset recovery time
}



/*******************************************************************************************************
*                                                                                                      *
*                                              ehci handler                                            *
*                                                                                                      *
*******************************************************************************************************/

/**
 *  EHCI 인터럽트 처리하기
 *
 *  입력   : device (pciDev_t*) - PCI 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_start() → ehci_initHC() → (콜백) ehci_handler()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_start() → ehci_initHC() → (콜백) ehci_handler()
 *  호출하는 곳 : ehci_initHC()(주소를 넘김)
 *  호출하는 함수 : printf()
 */
void ehci_handler(pciDev_t* device)
{
    // Check if an EHCI controller issued this interrupt
    ehci_t* e = device->data;
    bool found = false;
    element* el = ehci.head;
    for (el = ehci.head; el != 0; el = el->next)
    {
        if (el->data == e)
        {
            found = true;
            break;
        }
    }

    if (!found || e == 0) // Interrupt did not come from EHCI device
    {
      #ifdef _EHCI_DIAGNOSIS_
        printf("Interrupt did not came from EHCI device!\n");
      #endif
        return;
    }

    uint32_t val = e->OpRegs->USBSTS;

    if (val==0) // Interrupt came from another EHCI device
    {
      #ifdef _EHCI_DIAGNOSIS_
        printf("Interrupt came from another EHCI device!\n");
      #endif
        return;
    }

    e->OpRegs->USBSTS = val; // reset interrupt


  #ifdef _EHCI_DIAGNOSIS_
    // [비트] 자주 오는 두 가지가 아니면 진단 글을 출력한다
    if (!(val & STS_FRAMELIST_ROLLOVER) && !(val & STS_USBINT))
    {
        printf("\nehci_handler: ");
    }
  #endif

    // Enumeration, teardown and controller restart sleep and take locks.
    // The interrupt only records the event, ehci_pollDisk() does the work.
    // [비트] 포트 상태가 바뀌었다. 처리는 장치 확인 태스크가 한다
    if (val & STS_PORT_CHANGE)
        e->portChangePending = true;

    // [비트] 주기 목록을 한 바퀴 돌았다
    if (val & STS_FRAMELIST_ROLLOVER)
    {
        //printf("Frame List Rollover Interrupt");
    }

    // [비트] 버스 오류. 장치 확인 태스크가 컨트롤러를 다시 시작한다
    if (val & STS_HOST_SYSTEM_ERROR)
    {
        e->restartPending = true;
    }

    // [비트] 도어벨의 답이 왔다 (목록에서 뺀 항목을 더 쓰지 않는다)
    if (val & STS_ASYNC_INT)
    {
        e->USBasyncIntPending = false;
      #ifdef _EHCI_DIAGNOSIS_
        printf("Interrupt on Async Advance");
      #endif
    }

    // [비트] 전송이 끝났다
    if (val & STS_USBINT)
    {
        // printf("USB Interrupt"); // Issued on completion of qTD/iTD if IOC is set
    }
}



/*******************************************************************************************************
*                                                                                                      *
*                                              PORT CHANGE                                             *
*                                                                                                      *
*******************************************************************************************************/

/**
 *  모든 포트를 확인해 꽂고 뽑은 장치 처리하기
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_portCheck()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_portCheck()
 *  호출하는 곳 : ehci_enablePorts(), ehci_pollDisk()
 *  호출하는 함수 : ehci_writePort(), printf(), hc_detachHubChildDevice(), ehci_checkPortLineStatus()
 */
void ehci_portCheck(ehci_t* e)
{
    uint8_t j=0;
    for (j=0; j<e->hc.rootPortCount; j++)
    {
        hc_port_t* port = e->hc.ports.data[j];
        uint32_t portsc = e->OpRegs->PORTSC[j];

        // [비트] 바뀜 표시가 있는가
        if (portsc & PSTS_CHANGE_BITS)
            ehci_writePort(e, j, portsc & PSTS_CHANGE_BITS, 0); // acknowledge

        // [비트] 꽂힘 상태가 바뀌었으면 시도 횟수를 처음으로 되돌린다
        if (portsc & PSTS_CONNECTED_CHANGE)
            port->probeAttempts = 0;

        // A quick replug shows "connected" again, but the old device is gone all the same.
        // [비트] 뽑혔거나, 그 사이에 뽑았다 꽂았으면 장치를 정리한다
        if (port->device && ((portsc & PSTS_CONNECTED_CHANGE) || !(portsc & PSTS_CONNECTED)))
        {
            printf("\nEHCI port %u: device removed", j+1);
            hc_detachHubChildDevice(&e->hc, j);
        }

        // [비트] 장치가 있고, 다른 컨트롤러에 넘기지 않았고, 세 번 넘게 실패하지 않았으면 준비한다
        if ((portsc & PSTS_CONNECTED) && !(portsc & PSTS_COMPANION_HC_OWNED) &&
            !port->connected && port->probeAttempts < 3)
        {
            port->probeAttempts++;
            ehci_checkPortLineStatus(e, j);
        }
    }
}

/**
 *  신호선의 상태로 느린 장치인지 알아내기
 *
 *  기능   : 느린 장치면 짝이 되는 컨트롤러로 포트를 넘기고, 아니면 ehci_detectDevice()를 부른다
 *  입력   : e (ehci_t*) - 컨트롤러
 *           j (uint8_t) - 포트 번호 (0부터)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_portCheck() → ehci_checkPortLineStatus()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_portCheck() → ehci_checkPortLineStatus()
 *  호출하는 곳 : ehci_portCheck()
 *  호출하는 함수 : printf(), usb_delayMs(), ehci_writePort(), ehci_detectDevice()
 */
void ehci_checkPortLineStatus(ehci_t* e, uint8_t j)
{
    // [비트] 꽂힌 장치가 없다
    if (!(e->OpRegs->PORTSC[j] & PSTS_CONNECTED))
    {
        printf("\nline state: -");
        return;
    }

    usb_delayMs(100); // connect debounce (USB 2.0, 7.1.7.3)

    // [비트] 비트 11~10 = 신호선 상태 (1 = 저속 장치)
    uint8_t lineStatus = (e->OpRegs->PORTSC[j]>>10) & 3; // bits 11:10

    static const char* const state[] = {"SE0", "K-state", "J-state", "undefined"};
  #ifdef _EHCI_DIAGNOSIS_
    // field lineStatus is valid only when the port enable bit is zero and the current connect status bit is set to a one
    // [비트] 두 상태 비트를 출력한다
    printf("\nehci_checkPortLineStatus:  PSTS_ENABLED: %u  PSTS_CONNECTED: %u", e->OpRegs->PORTSC[j] & PSTS_ENABLED, e->OpRegs->PORTSC[j] & PSTS_CONNECTED);
    printf("\nport %u: %xh, line: %yh (%s) ", j+1, e->OpRegs->PORTSC[j], lineStatus, state[lineStatus]);
  #else
    printf("\nline state: %s", state[lineStatus]);
  #endif

    switch (lineStatus)
    {
        case 1: // K-state, release ownership of port, because a low speed device is attached
            // [비트] 비트 15~12 = 짝이 되는 컨트롤러 수
            if(e->CapRegs->HCSPARAMS & 0xF000)
                ehci_writePort(e, j, PSTS_COMPANION_HC_OWNED, 0); // release it to the cHC (if there is one)
            break;
        case 0: // SE0
        case 2: // J-state
        case 3: // undefined
            ehci_detectDevice(e, j); // cf. spec: reset necessary for SE0, J-state, undefined
            break;
    }
}

/**
 *  포트에 꽂힌 고속 장치 준비하기
 *
 *  기능   : 다시 시작한 뒤 포트가 켜지지 않으면 전속 장치라서 짝이 되는 컨트롤러로 넘긴다
 *  입력   : e (ehci_t*) - 컨트롤러
 *           j (uint8_t) - 포트 번호 (0부터)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_portCheck() → ehci_checkPortLineStatus() → ehci_detectDevice()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_portCheck() → ehci_checkPortLineStatus() → ehci_detectDevice()
 *  호출하는 곳 : ehci_checkPortLineStatus()
 *  호출하는 함수 : ehci_resetPort(), printf(), hc_setupUSBDevice(), hc_detachHubChildDevice(), ehci_writePort()
 */
void ehci_detectDevice(ehci_t* e, uint8_t j)
{
    ehci_resetPort(e,j);
    // [비트] 전원이 들어와 있다
    if (e->enabledPortFlag && (e->OpRegs->PORTSC[j] & PSTS_POWERON)) // power on
    {
        // ehci only set PSTS_ENABLED when the reset sequence determines that the attached device is a high-speed device
        // [비트] 고속 장치만 다시 시작한 뒤에 이 비트가 켜진다
        if (e->OpRegs->PORTSC[j] & PSTS_ENABLED)
        {
        	printf( "Port: %u, hi-speed device attached", j+1);
            hc_setupUSBDevice(&e->hc, j, USB_HIGHSPEED);

            // Enumeration failed: clean up, ehci_portCheck() tries again
            usb_device_t* device = e->hc.ports.data[j]->device;
            if (!device || !device->ready)
                hc_detachHubChildDevice(&e->hc, j);
        }
        else // Full speed
        {
            // [비트] 비트 15~12 = 짝이 되는 컨트롤러 수
            if (e->CapRegs->HCSPARAMS & 0xF000)
                ehci_writePort(e, j, PSTS_COMPANION_HC_OWNED, 0); // release it to the cHC (if there is one)
        }
    }
}


/**
 *  상태 레지스터의 비트를 글로 출력
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_start() → ehci_showUSBSTS()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_start() → ehci_showUSBSTS()
 *  호출하는 곳 : ehci_start(), ehci_resetPort()
 *  호출하는 함수 : printf()
 */
void ehci_showUSBSTS(ehci_t* e)
{
  #ifdef _EHCI_DIAGNOSIS_
    printf("\nUSB status: ");
    printf("%Xh", e->OpRegs->USBSTS);
  #endif
    // These bits are read-only. Writing the register back would acknowledge pending events.
    uint32_t sts = e->OpRegs->USBSTS;
    // [비트] 상태 비트마다 이름을 출력한다
    if (sts & STS_HCHALTED)         printf("\nHCHalted");
    if (sts & STS_RECLAMATION)      printf("\nReclamation");
    if (sts & STS_PERIODIC_ENABLED) printf("\nPeriodic Schedule Status");
    // [비트] 비동기 목록이 동작 중
    if (sts & STS_ASYNC_ENABLED)    printf("\nAsynchronous Schedule Status");
}



/*******************************************************************************************************
*                                                                                                      *
*                                            Transactions                                              *
*                                                                                                      *
*******************************************************************************************************/


/**
 *  전송 준비하기 (큐 머리나 등시 전송 구조체 만들기)
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → ehci_setupTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_constructTransfer() → ehci_setupTransfer()
 *  호출하는 곳 : usb_constructTransfer()
 *  호출하는 함수 : AllocateMemory(), memset(), ehci_createiTDchain()
 */
void ehci_setupTransfer(usb_transfer_t* transfer)
{
    if (transfer->type == USB_ISOCHRONOUS)
    {
        ehci_iTDchainTransfer_t* iTDchainTransfer = AllocateMemory(sizeof(ehci_iTDchainTransfer_t));
        memset(iTDchainTransfer, 0, sizeof(ehci_iTDchainTransfer_t));
        // [비트] 위 16비트 = 횟수, 아래 16비트 = 이어 놓은 수
        uint32_t cfg = transfer->data ? *(uint32_t*)transfer->data : ((1U << 16) | 1U);
        iTDchainTransfer->times = WORD2(cfg) ? WORD2(cfg) : 1;
        iTDchainTransfer->numChain = WORD1(cfg) ? WORD1(cfg) : 1;
        iTDchainTransfer->iTD = AllocateMemory(iTDchainTransfer->times * iTDchainTransfer->numChain * sizeof(ehci_iTD_t));

        transfer->data = iTDchainTransfer;

 //       serial_log(SER_LOG_EHCI_ITD, "\n\n>>>>>> number of chains: %u, chain length: %u ==> %u iTD <<<<<<", iTDchainTransfer->numChain, iTDchainTransfer->times, (uint32_t)iTDchainTransfer->numChain * (uint32_t)iTDchainTransfer->times * 8);
 //       serial_log(SER_LOG_EHCI_ITD, "\nmax Transfer: %u bytes", (uint32_t)iTDchainTransfer->numChain * (uint32_t)iTDchainTransfer->times * 8 * 3072);

        ehci_createiTDchain(transfer, iTDchainTransfer);
    }
    else
    {
        transfer->data = AllocateMemory(sizeof(ehci_qhd_t)); // the heap aligns to 1 KiB
    }
}

/**
 *  SETUP 단계 넣기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *           uTransaction (usb_transaction_t*) - 트랜잭션
 *           toggle (bool) - 데이터 순서 (DATA0이면 false, DATA1이면 true)
 *           type (uint8_t) - 요청 종류
 *           req (uint8_t) - 요청 번호
 *           hiVal (uint8_t) - wValue의 위 바이트
 *           loVal (uint8_t) - wValue의 아래 바이트
 *           index (uint16_t) - wIndex
 *           length (uint16_t) - 데이터의 바이트 수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_setupTransaction() → ehci_setupTransaction()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbControl() → usb_controlSet() → usb_setupTransaction() → ehci_setupTransaction()
 *  호출하는 곳 : usb_setupTransaction()
 *  호출하는 함수 : AllocateMemory(), ehci_createQTD_SETUP(), paging_getPhysAddr()
 */
void ehci_setupTransaction(usb_transfer_t* transfer, usb_transaction_t* uTransaction, bool toggle, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t index, uint16_t length)
{
    ehci_transaction_t* eTransaction = uTransaction->data = AllocateMemory(sizeof(ehci_transaction_t));
    eTransaction->length = 8;
    eTransaction->qTDBuffer = 0;
    eTransaction->qTD = ehci_createQTD_SETUP(1, toggle, type, req, hiVal, loVal, index, length, &eTransaction->qTDBuffer);
    if (transfer->transactions.tail)
    {
        ehci_transaction_t* eLastTransaction = ((usb_transaction_t*)transfer->transactions.tail->data)->data;
        eLastTransaction->qTD->next = paging_getPhysAddr(eTransaction->qTD);
    }
}

/**
 *  받기 단계 넣기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *           uTransaction (usb_transaction_t*) - 트랜잭션
 *           toggle (bool) - 데이터 순서 (DATA0이면 false, DATA1이면 true)
 *           length (size_t) - 바이트 수
 *  출력   : buffer (void*) - 받은 데이터 (전송이 끝난 뒤에 채워진다)
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → USB_MSD_Flush() → usb_sendSCSICommand() → usb_inTransaction() → ehci_inTransaction()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_inTransaction() → ehci_inTransaction()
 *  호출하는 곳 : usb_inTransaction()
 *  호출하는 함수 : AllocateMemory(), ehci_createQTD_IO(), paging_getPhysAddr()
 */
void ehci_inTransaction(usb_transfer_t* transfer, usb_transaction_t* uTransaction, bool toggle, void* buffer, size_t length)
{
    if (transfer->type == USB_ISOCHRONOUS)
    {
        // serial_log(SER_LOG_EHCI_ITD, "\nehci_inTransaction");

        ehci_iTDchainTransfer_t* ehci_iTDchainTransfer = (ehci_iTDchainTransfer_t*)transfer->data;
        ehci_iTD_t* iTD = ehci_iTDchainTransfer->iTD;

        if (buffer)
        {
            uTransaction->data = buffer;
            ehci_iTDchainTransfer->length = length;

            uint16_t k=0;
            for (k=0; k<ehci_iTDchainTransfer->numChain; k++)
            {
            	uint16_t j=0;
                for (j=0; j<ehci_iTDchainTransfer->times; j++)
                {
                     // [비트] 비트 11 = 방향 (1 = 받기)
                     iTD->buffer[1] |= BIT(11); // Direction (I/O). 0 = OUT; 1 = IN
                     iTD++;
                }
            }
        }
    }
    else
    {
        ehci_transaction_t* eTransaction = uTransaction->data = AllocateMemory(sizeof(ehci_transaction_t));
        eTransaction->length = length;
        eTransaction->qTDBuffer = buffer;
        eTransaction->qTD = ehci_createQTD_IO(1, USB_TT_IN, toggle, length, &eTransaction->qTDBuffer);
        if (buffer)
            eTransaction->qTDBuffer = 0;
        if (transfer->transactions.tail)
        {
            ehci_transaction_t* eLastTransaction = ((usb_transaction_t*)transfer->transactions.tail->data)->data;
            eLastTransaction->qTD->next = paging_getPhysAddr(eTransaction->qTD);
        }
    }
}

/**
 *  보내기 단계 넣기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *           uTransaction (usb_transaction_t*) - 트랜잭션
 *           toggle (bool) - 데이터 순서 (DATA0이면 false, DATA1이면 true)
 *           buffer (const void*) - 보낼 데이터
 *           length (size_t) - 바이트 수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_outTransaction() → ehci_outTransaction()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_outTransaction() → ehci_outTransaction()
 *  호출하는 곳 : usb_outTransaction()
 *  호출하는 함수 : AllocateMemory(), ehci_createQTD_IO(), memcpy(), paging_getPhysAddr()
 */
void ehci_outTransaction(usb_transfer_t* transfer, usb_transaction_t* uTransaction, bool toggle, const void* buffer, size_t length)
{
    if (transfer->type == USB_ISOCHRONOUS)
    {
        // serial_log(SER_LOG_EHCI_ITD, "\nehci_inTransaction");

        ehci_iTDchainTransfer_t* ehci_iTDchainTransfer = (ehci_iTDchainTransfer_t*)transfer->data;
        ehci_iTD_t* iTD = ehci_iTDchainTransfer->iTD;

        if (buffer != 0)
        {
            uTransaction->data = (void*)buffer;

            uint16_t k=0;
            for (k=0; k<ehci_iTDchainTransfer->numChain; k++)
            {
            	uint16_t j=0;
                for (j=0; j<ehci_iTDchainTransfer->times; j++)
                {
                     // [비트] 비트 11 = 방향 (0 = 보내기)
                     iTD->buffer[1] &= ~BIT(11); // Direction (I/O). 0 = OUT; 1 = IN
                     iTD++;
                }
            }
        }
    }
    else
    {
        ehci_transaction_t* eTransaction = uTransaction->data = AllocateMemory(sizeof(ehci_transaction_t));
        eTransaction->length = length;
        eTransaction->qTDBuffer = 0;
        eTransaction->qTD = ehci_createQTD_IO(1, USB_TT_OUT, toggle, length, &eTransaction->qTDBuffer);
        if (buffer != 0 && length != 0)
            memcpy(eTransaction->qTDBuffer, buffer, length);
        if (transfer->transactions.tail)
        {
            ehci_transaction_t* eLastTransaction = ((usb_transaction_t*)transfer->transactions.tail->data)->data;
            eLastTransaction->qTD->next = paging_getPhysAddr(eTransaction->qTD);
        }
    }
}

/**
 *  고속 허브 아래의 느린 장치에 맞게 큐 머리 설정하기
 *
 *  입력   : qh (ehci_qhd_t*) - 큐 머리
 *           transfer (usb_transfer_t*) - 전송
 *  출력   : qh (ehci_qhd_t*) - 큐 머리
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_setSplitTransaction()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_setSplitTransaction()
 *  호출하는 곳 : ehci_scheduleTransfer()
 */
static void ehci_setSplitTransaction(ehci_qhd_t* qh, usb_transfer_t* transfer)
{
    usb_device_t* device = transfer->device;
    if (device->speed == USB_HIGHSPEED)
        return;
    hc_port_t* port = device->port->data;
    while (port && port->parentHub && port->parentHub->speed != USB_HIGHSPEED)
        port = port->parentHub->port->data; // full speed hub in between
    if (!port || !port->parentHub)
        return;
    qh->endpointSpeed       = (device->speed == USB_LOWSPEED) ? 1 : 0;
    qh->controlEndpointFlag = (transfer->type == USB_CONTROL) ? 1 : 0;
    qh->hubAddr             = port->parentHub->num;
    qh->portNumber          = port->hubPort;
    if (transfer->type == USB_INTERRUPT)
    {
        qh->interruptScheduleMask = 0x01; // start split in micro-frame 0
        qh->splitCompletionMask   = 0x1C; // complete split in micro-frames 2-4
    }
}

/**
 *  전송을 알맞은 목록에 넣고 시작하기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → ehci_scheduleTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer() → ehci_scheduleTransfer()
 *  호출하는 곳 : usb_scheduleTransfer()
 *  호출하는 함수 : ehci_createQH(), ehci_setSplitTransaction(), paging_getPhysAddr(), ehci_addToAsyncScheduler(), ehci_addToPeriodicScheduler()
 */
void ehci_scheduleTransfer(usb_transfer_t* transfer)
{
    ehci_t* e = (ehci_t*)((hc_port_t*)transfer->device->port->data)->hc;

    ehci_transaction_t* firstTransaction = ((usb_transaction_t*)transfer->transactions.head->data)->data;

    uint8_t s_mask = 0;
    if (transfer->type == USB_INTERRUPT)
        s_mask = BIT(7);

    if (transfer->type != USB_ISOCHRONOUS)
    {
        ehci_createQH(transfer->data, BIT(0), firstTransaction->qTD, 0, transfer->device->num, transfer->endpoint->address, transfer->packetSize, s_mask);
        ehci_setSplitTransaction(transfer->data, transfer);
        ehci_transaction_t* lastTransaction = ((usb_transaction_t*)transfer->transactions.tail->data)->data;
        if (transfer->type != USB_INTERRUPT)
        {
            lastTransaction->qTD->token.interrupt = 0x1; // Receive interrupt from last qTD

            // A short packet ends the data: go on with the status stage of a control
            // transfer, stop the queue of a bulk transfer.
            element* elem;
            for (elem = transfer->transactions.head; elem != transfer->transactions.tail; elem = elem->next)
            {
                usb_transaction_t* uT = elem->data;
                if (uT->type == USB_TT_IN)
                    ((ehci_transaction_t*)uT->data)->qTD->nextAlt = (transfer->type == USB_CONTROL) ?
                        paging_getPhysAddr(lastTransaction->qTD) : paging_getPhysAddr(e->stopQTD);
            }
        }
    }

    if (transfer->type == USB_CONTROL || transfer->type == USB_BULK)
    {
        ehci_addToAsyncScheduler(e, transfer);
    }
    else if (transfer->type == USB_INTERRUPT || transfer->type == USB_ISOCHRONOUS)
    {
        //serial_log(SER_LOG_EHCI_ITD, "\nehci_scheduleTransfer");
        ehci_addToPeriodicScheduler(e, transfer);
    }
}

/**
 *  인터럽트 전송에 새 데이터가 왔는지 확인하고, 왔으면 다음 읽기를 준비하기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : bool - 왔고 오류가 없으면 true
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → ehci_pollTransfer()
 *  호출하는 곳 : usb_pollTransfer()
 *  호출하는 함수 : paging_getPhysAddr()
 */
bool ehci_pollTransfer(usb_transfer_t* transfer)
{
    if (!transfer || transfer->type != USB_INTERRUPT)
        return false;

    bool completed = true;
    bool ok = true;
    element* elem;
    for (elem = transfer->transactions.head; elem; elem = elem->next)
    {
        ehci_transaction_t* transaction = ((usb_transaction_t*)elem->data)->data;
        if (!transaction || !transaction->qTD)
            return false;

        uint8_t status = transaction->qTD->token.status;
        // [비트] 비트 7 = 아직 진행 중
        if (status & 0x80) // Active bit still set
        {
            completed = false;
            break;
        }
        // [비트] 비트 6~3 = 멈춤, 버퍼 오류, 넘침, 전송 오류
        if (status & 0x78) // Halted | DataBufferError | Babble | TransactionError
        {
            ok = false;
        }
    }

    if (!completed)
        return false;

    // Re-arm qTD and QH overlay for next periodic interrupt IN report
    ehci_qhd_t* qh = (ehci_qhd_t*)transfer->data;
    for (elem = transfer->transactions.head; elem; elem = elem->next)
    {
        ehci_transaction_t* transaction = ((usb_transaction_t*)elem->data)->data;
        ehci_qtd_t* qtd = transaction->qTD;
        qtd->token.status = 0x80; // Active
        qtd->token.errorCounter = 3;
        qtd->token.currPage = 0;
        qtd->token.bytes = transaction->length;
        if (ok)
        {
            qtd->token.dataToggle = transfer->endpoint->toggle;
            transfer->endpoint->toggle = !transfer->endpoint->toggle;
        }
    }

    ehci_transaction_t* firstTransaction = ((usb_transaction_t*)transfer->transactions.head->data)->data;
    if (qh && firstTransaction && firstTransaction->qTD)
    {
        qh->qtd.next = (uint32_t)paging_getPhysAddr(firstTransaction->qTD);
        qh->qtd.token.status = 0;
    }

    transfer->success = ok;
    return ok;
}

/**
 *  전송 결과를 확인하고 받은 데이터를 옮기기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_waitForTransfer() → ehci_waitForTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_waitForTransfer() → ehci_waitForTransfer()
 *  호출하는 곳 : usb_waitForTransfer()
 *  호출하는 함수 : memcpy()
 */
void ehci_waitForTransfer(usb_transfer_t* transfer)
{
    transfer->success = true;
    transfer->actualLength = 0;
    bool shortPacket = false;
    element* elem = transfer->transactions.head;
    for (elem = transfer->transactions.head; elem != 0; elem = elem->next)
    {
        ehci_transaction_t* transaction = ((usb_transaction_t*)elem->data)->data;

        if (transfer->type == USB_ISOCHRONOUS)
        {
            if (((usb_transaction_t*)elem->data)->type == USB_TT_OUT)
            {
                transfer->success = false; // isochronous OUT is not implemented for EHCI
                return;
            }
            ehci_iTDchainTransfer_t* ehci_iTDchainTransfer = (ehci_iTDchainTransfer_t*)transfer->data;
            ehci_iTD_t* iTD = ehci_iTDchainTransfer->iTD;

            if (!ehci_iTDchainTransfer->veryLast_iTD) // out of memory
            {
                transfer->success = false;
                return;
            }

            // Packets are smaller than their 3 KiB slots: hand them out without gaps.
            uint32_t bytesTransferred = 0;
            BYTE* dest = ((usb_transaction_t*)elem->data)->data;

            uint16_t k=0;
            for (k=0; k<ehci_iTDchainTransfer->numChain; k++)
            {
             	uint16_t j=0;
                for (j=0; j<ehci_iTDchainTransfer->times; j++)
                {
                    BYTE* source = (BYTE*)ehci_iTDchainTransfer->iTDvirtBuffer0 +
                                   (k * ehci_iTDchainTransfer->times + j) * EHCI_ITD_BUFFER;
                	uint8_t i=0;
                    for (i=0; i<8; i++)
                    {
                        uint32_t len = iTD->tsc[i].transactionLength;
                        if (iTD->tsc[i].status_Active || iTD->tsc[i].status_DataBufferError ||
                            iTD->tsc[i].status_Babble || iTD->tsc[i].status_TransactionError)
                            continue;
                        if (!dest || bytesTransferred + len > ehci_iTDchainTransfer->length)
                            continue;
                        memcpy(dest + bytesTransferred, source + i * 3072, len);
                        bytesTransferred += len;
                    }

                    iTD++;
                }
            }
            transfer->actualLength = bytesTransferred;
            transfer->success = !transfer->device->gone;
        }
        else
        {
            usb_transaction_t* uT = elem->data;
            ehci_qtdToken_t token = transaction->qTD->token;

            // Data stages after a short packet were skipped by the controller
            if (shortPacket && !(transfer->type == USB_CONTROL && elem == transfer->transactions.tail))
            {
                if (transfer->type == USB_BULK)
                {
                    transfer->endpoint->toggle = token.dataToggle;
                    break;
                }
                continue;
            }
            // [비트] 비트 7(끝나지 않음)이나 비트 6(멈춤)이 남아 있으면 실패
            if (token.status & (BIT(7) | BIT(6))) // still active (timeout, unplugged) or halted
            {
                transfer->success = false;
                if (transfer->type == USB_BULK)
                    transfer->endpoint->toggle = token.dataToggle; // this packet was not transferred
                break;
            }
            uint32_t left = min(token.bytes, transaction->length);
            if (uT->type != USB_TT_SETUP)
                transfer->actualLength += transaction->length - left;
            if (uT->type == USB_TT_IN && left > 0)
                shortPacket = true;
        }
    }
}

/**
 *  전송 없애기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_destructTransfer() → ehci_destructTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_destructTransfer() → ehci_destructTransfer()
 *  호출하는 곳 : usb_destructTransfer()
 *  호출하는 함수 : FreeMemory(), ehci_removeInterruptQH()
 */
void ehci_destructTransfer(usb_transfer_t* transfer)
{
    ehci_t* e = (ehci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    if (transfer->type == USB_ISOCHRONOUS)
    {
        ehci_iTDchainTransfer_t* ehci_iTDchainTransfer = (ehci_iTDchainTransfer_t*)transfer->data;
        if (ehci_iTDchainTransfer->iTDblock)
            FreeMemory(ehci_iTDchainTransfer->iTDblock);
        FreeMemory(ehci_iTDchainTransfer->iTD);
        FreeMemory(transfer->data);
    }
    else
    {
        if (transfer->type == USB_INTERRUPT && transfer->transactions.head)
            ehci_removeInterruptQH(e, transfer->data);
        if (!transfer->data)
            return; // the controller may still use the descriptors: rather leak them
        FreeMemory(transfer->data);
        element* elem;
        for (elem = transfer->transactions.head; elem != 0; elem = elem->next)
        {
            ehci_transaction_t* transaction = ((usb_transaction_t*)elem->data)->data;
            if (!transaction)
                continue;
            if (transaction->qTDBuffer)
                FreeMemory(transaction->qTDBuffer);
            FreeMemory(transaction->qTD);
            FreeMemory(transaction);
        }
    }
}

/**
 *  주기적으로 포트를 확인하기 (장치 확인 태스크). 버스 오류가 있었으면 컨트롤러를 다시 시작한다
 *
 *  입력   : dev (port_t*) - 포트
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_EHCI] ehci_pollDisk()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_EHCI] ehci_pollDisk()
 *  등록된 표 : USB_EHCI
 *  호출하는 함수 : hc_getPort(), DebugLog_Write(), hc_detachHubChildDevice(), ehci_start(), ehci_portCheck()
 */
void ehci_pollDisk(port_t* dev)
{
    if (!dev || !dev->data) return;
    ehci_t* e = (ehci_t*)((hc_port_t*)dev->data)->hc;
    if (!e || !e->OpRegs || !e->enabledPortFlag) return;
    if (dev->data != hc_getPort(&e->hc, 0)) return; // once per controller and cycle

    if (e->restartPending)
    {
        e->restartPending = false;
        DebugLog_Write("EHCI", "HOST_SYSTEM_ERROR sts=0x%X restarts=%u", e->OpRegs->USBSTS, (unsigned)e->restarts);
        uint8_t j;
        for (j = 0; j < e->hc.rootPortCount; j++)
            if (e->hc.ports.data[j]->device)
                hc_detachHubChildDevice(&e->hc, j);
        if (e->restarts >= 3)
        {
            e->enabledPortFlag = false; // broken hardware, do not loop forever
            return;
        }
        e->restarts++;
        ehci_start(e);
        return;
    }

    // [비트] 포트 바뀜 표시를 지운다
    if (e->OpRegs->USBSTS & STS_PORT_CHANGE)
        e->OpRegs->USBSTS = STS_PORT_CHANGE;
    e->portChangePending = false;

    // Also looks at the port state itself, so a lost interrupt or a failed
    // enumeration is picked up in the next cycle.
    // [비트] 동작 중일 때만 포트를 확인한다
    if (!(e->OpRegs->USBSTS & STS_HCHALTED))
        ehci_portCheck(e);
}

/*
* Copyright (c) 2009-2016 The PrettyOS Project. All rights reserved.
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
