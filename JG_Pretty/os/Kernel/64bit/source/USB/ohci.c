/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss f?r die Verwendung dieses Sourcecodes siehe unten
*/
/**
 *  파일 : USB/ohci.c
 *
 *  전체 기능 : USB 1 컨트롤러(OHCI) 드라이버 (AMD, NVIDIA 등의 메인보드)
 *    엔드포인트마다 ED가 있고, 그 아래에 전송 조각 TD가 이어진다. 메모리 표(HCCA)에 주기적으로 볼 ED의 주소를 넣는다
 *    제어와 벌크용 ED와 TD는 미리 만들어 둔 것을 돌려 쓴다
 *    PrettyOS 프로젝트의 코드를 바탕으로 한다 (라이선스는 파일 끝에 있다)
 *
 *  이 파일을 쓰는 곳 : USB/usb_hc.c
 */

#include "../PCI.h"
#include "ohci.h"
#include "irq.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../PIT.h"
#include "../DebugLog.h"
/*#include "util/util.h"
#include "timer.h"
#include "kheap.h"
#include "tasking/task.h"
#include "irq.h"
#include "hid/keyboard.h"
*/

static list_t ohci = list_init();


static void ohci_handler(pciDev_t* device);
static void ohci_start(ohci_t* o);
static void ohci_initHC(ohci_t* o);
static void ohci_resetHC(ohci_t* o);
static void ohci_setupHC(ohci_t* o);
static void ohci_portCheck(ohci_t* o);
static void ohci_resetPort(ohci_t* o, uint8_t j);

static void ohci_toggleFrameInterval(ohci_t* o);
static ohciTD_t* ohci_createTD_SETUP(ohci_t* o, ohciED_t* oED, ohciTD_t* oTD, bool toggle, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t i, uint16_t length, void** buffer);
static void      ohci_initTD_IO(ohciTD_t* oTD, uint8_t direction, bool toggle, uint16_t tokenBytes, void* buffer);
static ohciTD_t* ohci_createTD_IO(ohci_t* o, ohciED_t* oED, ohciTD_t* oTD, uint8_t direction, bool toggle, uint16_t tokenBytes, void* buffer);
static void      ohci_initED(hc_port_t* port, ohciED_t* oED, ohciTD_t* head, ohciTD_t* tail, uint32_t device, usb_endpoint_t* endpoint);
static uint8_t   ohci_showStatusbyteTD(ohciTD_t* TD);


/**
 *  PCI에서 찾은 OHCI 컨트롤러 초기화
 *
 *  입력   : PCIdev (pciDev_t*) - PCI 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → ohci_install()
 *  호출하는 곳 : usb_hc_install()
 *  호출하는 함수 : list_alloc_elem(), list_append_elem(), pci_aquireMemoryForMMIO(), printf(), ohci_start()
 */
void ohci_install(pciDev_t* PCIdev)
{
    static uint8_t numHC = 0;
    element* elem = list_alloc_elem(sizeof(ohci_t), "ohci");
    ohci_t* o = elem->data;
    o->PCIdevice  = PCIdev;
    o->PCIdevice->data = o;
    o->num        = numHC++;
    o->enabledPortFlag = false;
    list_append_elem(&ohci, elem);

    // Get MMIO space
    void* bar = 0;
    uint8_t i;
    for (i = 0; i < 6 && !bar; i++)
    {
        bar = pci_aquireMemoryForMMIO(PCIdev->bar + i);

    }

    if (!bar)
    {
        printf("\nOHCI: No valid MMIO BAR found!");
        return;
    }
    o->OpRegs = (ohci_OpRegs_t*)bar;

//    task_t* thread = create_cthread((void*)&ohci_start, str);
//    task_passStackParameter(thread, &o, sizeof(o));
//    scheduler_insertTask(thread);

    ohci_start(o);
}

/**
 *  컨트롤러 시작하기: 켜기 → 넘겨받기 → 처음 상태로 → 설정
 *
 *  입력   : o (ohci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_start()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_start()
 *  호출하는 곳 : ohci_install(), ohci_pollDisk()
 *  호출하는 함수 : printf(), pci_configRead(), pci_configWrite_word(), irq_installPCIHandler(), ohci_handler()(주소를 넘김), ohci_initHC(), ohci_resetHC(), ohci_setupHC()
 */
static void ohci_start(ohci_t* o)
{
  #ifdef _OHCI_DIAGNOSIS_
    printf("\n>>> ohci_start <<<\n");
  #else
    printf("Initialize OHCI Host Controller:\n");
  #endif

    // prepare PCI command register
    uint16_t pciCommandRegister = pci_configRead(o->PCIdevice, PCI_COMMAND, 2);
    // [비트] 메모리 접근과 DMA(버스 마스터)를 켠다
    pci_configWrite_word(o->PCIdevice, PCI_COMMAND, pciCommandRegister | PCI_CMD_MMIO | PCI_CMD_BUSMASTER); // resets status register, sets command register

  #ifdef _OHCI_DIAGNOSIS_
    printf("\nPCI Command Register before: %xh", pciCommandRegister);
    printf("\nPCI Command Register after:  %xh", pci_configRead(o->PCIdevice, PCI_COMMAND, 2));
  #endif

    if (!o->irqInstalled) // not again when the controller is restarted
    {
        irq_installPCIHandler(o->PCIdevice->irq, ohci_handler, o->PCIdevice);
        o->irqInstalled = true;
    }

    ohci_initHC(o);
    ohci_resetHC(o);
    ohci_setupHC(o);

//    getch();
}

/**
 *  BIOS에서 컨트롤러를 넘겨받고 시작 상태로 만들기
 *
 *  입력   : o (ohci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_start() → ohci_initHC()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_start() → ohci_initHC()
 *  호출하는 곳 : ohci_start()
 *  호출하는 함수 : printf(), usb_delayMs()
 */
static void ohci_initHC(ohci_t* o)
{
    // Check revision
    // When checking the Revision, the HC Driver must mask the rest of the bits in the HcRevision register
    // as they are used to specify which optional features that are supported by the HC.
    printf("\nOHCI: Revision %d.%d\n",
        // [비트] 위 4비트 = 버전의 큰 자리
        BYTE1(o->OpRegs->HcRevision) >> 4,
        // [비트] 아래 4비트 = 버전의 작은 자리
        BYTE1(o->OpRegs->HcRevision) & 0xF);

    if (!((BYTE1(o->OpRegs->HcRevision)) == 0x10 || BYTE1(o->OpRegs->HcRevision) == 0x11))
    {
        printf("Revision not valid!");
    }

    // Take control of host controller (5.1.1.3)
    // [비트] IR 비트가 1이면 BIOS(SMM)가 쓰고 있다
    if (o->OpRegs->HcControl & OHCI_CTRL_IR) // SMM driver is active because the InterruptRouting bit is set
    {
        // [비트] 소유권을 넘겨 달라고 요청한다
        o->OpRegs->HcCommandStatus |= OHCI_STATUS_OCR; // ownership change request

        // monitor the IR bit to determine when the ownership change has taken effect
        uint16_t i;
        // [비트] BIOS가 놓을 때까지 기다린다
        for (i=0; (o->OpRegs->HcControl & OHCI_CTRL_IR) && (i < 500); i++)
        {
            usb_delayMs(1);
        }

        if (i < 500)
        {
          #ifdef _OHCI_DIAGNOSIS_
            // Once the IR bit is cleared, the HC driver may proceed to the setup of the HC.
            printf("\nOHCI took control from SMM after %u loops.", i);
          #endif
        }
        else
        {
          #ifdef _OHCI_DIAGNOSIS_
            printf("\nOwnership change request did not work. SMM has still control.");
          #endif

            // [비트] 놓지 않으면 IR 비트를 강제로 끈다
            o->OpRegs->HcControl &= ~OHCI_CTRL_IR; // we try to reset the IR bit
            for (i = 0; (o->OpRegs->HcControl & OHCI_CTRL_IR) && (i < 20); i++)
            {
                usb_delayMs(1);
            }

            // [비트] 그래도 켜져 있으면 실패
            if (o->OpRegs->HcControl & OHCI_CTRL_IR) // SMM driver is still active
            {
                printf("\nOHCI taking control from SMM did not work."); // evil
            }
          #ifdef _OHCI_DIAGNOSIS_
            else
            {
                printf("\nSuccess in taking control from SMM.");
            }
          #endif
        }
    }
    else // InterruptRouting bit is not set
    {
        // [비트] 비트 7~6 = 동작 상태 (00 = 처음 상태)
        if ((o->OpRegs->HcControl & OHCI_CTRL_HCFS) != OHCI_USB_RESET)
        {
            // there is an active BIOS driver, if the InterruptRouting bit is not set
            // and the HostControllerFunctionalState (HCFS) is not USBRESET
          #ifdef _OHCI_DIAGNOSIS_
            printf("\nThere is an active BIOS OHCI driver");
          #endif

            // [비트] 동작 중이 아니면 깨운다
            if ((o->OpRegs->HcControl & OHCI_CTRL_HCFS) != OHCI_USB_OPERATIONAL)
            {
                // If the HostControllerFunctionalState is not USBOPERATIONAL, the OS driver should set the HCFS to USBRESUME
              #ifdef _OHCI_DIAGNOSIS_
                printf("\nActivate RESUME");
              #endif
                // [비트] 비트 7~6을 "깨우기"로 바꾼다
                o->OpRegs->HcControl = (o->OpRegs->HcControl & ~OHCI_CTRL_HCFS) | OHCI_USB_RESUME; // set specific HCFS bit for USBRESUME

                // and wait the minimum time specified in the USB Specification for assertion of resume on the USB (20ms in USB 1.1)
                usb_delayMs(30);
            }
        }
        else // HCFS is USBRESET
        {
            // Neither SMM nor BIOS
            usb_delayMs(30);
        }
    }
}

/**
 *  컨트롤러를 처음 상태로 만들기
 *
 *  입력   : o (ohci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_start() → ohci_resetHC()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_start() → ohci_resetHC()
 *  호출하는 곳 : ohci_start()
 *  호출하는 함수 : printf(), WaitUsingDirectPIT(), ohci_toggleFrameInterval(), usb_delayMs()
 */
static void ohci_resetHC(ohci_t* o)
{
  #ifdef _OHCI_DIAGNOSIS_
    printf("\n\n>>> ohci_resetHC <<<\n");
  #endif
    // The HC Driver should now save the contents of the HcFmInterval register ...
    uint32_t saveHcFmInterval = o->OpRegs->HcFmInterval;

    // ... and then issue a software reset
    o->OpRegs->HcCommandStatus = OHCI_STATUS_RESET;

    WaitUsingDirectPIT(20); // about 17 microseconds

    // After the software reset is complete (a maximum of 10 탎), the Host Controller Driver
    // should restore the value of the HcFmInterval register

    o->OpRegs->HcFmInterval = saveHcFmInterval;
    ohci_toggleFrameInterval(o);

    // The HC is now in the USBSUSPEND state; it must not stay in this state more than 2 ms
    // or the USBRESUME state will need to be entered for the minimum time specified
    // in the USB Specification for the assertion of resume on the USB (20ms in USB 1.1).

    // [비트] 비트 7~6이 "잠듦"이면 깨운다
    if ((o->OpRegs->HcControl & OHCI_CTRL_HCFS) == OHCI_USB_SUSPEND)
    {
        // [비트] 비트 7~6을 "깨우기"로 바꾼다
        o->OpRegs->HcControl = (o->OpRegs->HcControl & ~OHCI_CTRL_HCFS) | OHCI_USB_RESUME; // set specific HCFS bit for USBRESUME
        usb_delayMs(30);
    }
}

/**
 *  HCCA, ED, TD를 미리 만들어 두기
 *
 *  입력   : o (ohci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_start() → ohci_setupHC() → ohci_allocSchedule()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_start() → ohci_setupHC() → ohci_allocSchedule()
 *  호출하는 곳 : ohci_setupHC()
 *  호출하는 함수 : printf(), AllocateMemory(), memset(), paging_getPhysAddr(), list_construct()
 */
static void ohci_allocSchedule(ohci_t* o)
{
    // Setup of the Host Controller (5.1.1.4)
  #ifdef _OHCI_DIAGNOSIS_
    printf("\n\n>>> ohci_setupHC <<<\n");
  #endif

    // Initialize the device data HCCA block to match the current device data state;
    // i.e., all virtual queues are run and constructed into physical queues on the HCCA block
    // and other fields initialized accordingly.
    o->hcca = AllocateMemory(/*sizeof(ohci_HCCA_t)*/ 128 * 1024); // HCCA must be minimum 256-byte aligned
    memset(o->hcca, 0, /*sizeof(ohci_HCCA_t)*/128 * 1024);

    // Initialize the Operational Registers to match the current device data state;
    // i.e., all virtual queues are run and constructed into physical queues for HcControlHeadED and HcBulkHeadED

    // 5.2.7.2 - Periodic list (interrupt and isochronous)
    const uint32_t maxFrequencyIndex = 6;
    o->interrupt_baseEDs = AllocateMemory((sizeof(ohciED_t) + sizeof(ohciTD_t)) * maxFrequencyIndex);
    memset(o->interrupt_baseEDs, 0, (sizeof(ohciED_t) + sizeof(ohciTD_t)) * maxFrequencyIndex);

    uint32_t i = 0;
    for (i = 0; i < maxFrequencyIndex; i++)
    {
        o->interrupt_baseEDs[i].sKip = 1;
        o->interrupt_baseEDs[i].tdQueueHead = o->interrupt_baseEDs[i].tdQueueTail = paging_getPhysAddr(((ohciTD_t*)(o->interrupt_baseEDs + maxFrequencyIndex)) + i);
        list_construct(&o->interruptEDs[i]);
    }

    // Prepare frequencies between 2ms and 32ms
    uint32_t start = 0;
    uint32_t frequencyIndex = maxFrequencyIndex-1;
    uint32_t frequency;
    for (frequency = 32; frequency > 1; frequency /= 2)
    {
    	uint32_t head;
        for (head = 0; head < 32/frequency; head++)
        {
            o->hcca->interrruptTable[start + head*frequency] = paging_getPhysAddr(o->interrupt_baseEDs + frequencyIndex);
            //printf("\nLink: %u -> %u ms", start + head*frequency, frequency);
        }
        start++;
        frequencyIndex--;
    }

    // Link all together (frequency of 1ms)

    for (i = 0; i < 32; i++)
        if (!o->hcca->interrruptTable[i])
            o->hcca->interrruptTable[i] = paging_getPhysAddr(o->interrupt_baseEDs + 0);
    for (i = 1; i < maxFrequencyIndex; i++)
        o->interrupt_baseEDs[i].nextED = paging_getPhysAddr(o->interrupt_baseEDs + 0);

    // Async list (bulk and control)
    // ED pool: NUM_ED EDs
    o->pooledED = AllocateMemory(sizeof(ohciED_t)*NUM_ED);
    o->pooledTD = AllocateMemory(sizeof(ohciTD_t*)*NUM_ED);
    memset(o->pooledED, 0, sizeof(ohciED_t)*NUM_ED);
    for (i=0; i<NUM_ED; i++)
    {
        if ((i == NUM_ED_BULK - 1) || (i == NUM_ED - 1))
        {
            o->pooledED[i].nextED = 0; // no next ED, end of control or bulk list
        }
        else
        {
            o->pooledED[i].nextED = paging_getPhysAddr(&o->pooledED[i+1]);
        }
        o->pooledED[i].sKip = 1;
        o->pooledTD[i] = AllocateMemory(sizeof(ohciTD_t));
        memset(o->pooledTD[i], 0, sizeof(ohciTD_t));
        o->pooledTD[i]->nextTD = BIT(0);
        o->pooledED[i].tdQueueHead = o->pooledED[i].tdQueueTail = paging_getPhysAddr(o->pooledTD[i]); // Each ED has to point on a valid TD
    }
}

/**
 *  목록의 주소를 적고 컨트롤러를 실행하기
 *
 *  입력   : o (ohci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_start() → ohci_setupHC()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_start() → ohci_setupHC()
 *  호출하는 곳 : ohci_start()
 *  호출하는 함수 : ohci_allocSchedule(), paging_getPhysAddr(), printf(), usb_delayMs(), hc_constructRootPorts(), ohci_portCheck()
 */
static void ohci_setupHC(ohci_t* o)
{
    if (!o->hcca) // the lists are kept when the controller is restarted
        ohci_allocSchedule(o);

    o->OpRegs->HcControlHeadED = paging_getPhysAddr(&o->pooledED[NUM_ED_CONTROL]);
    o->OpRegs->HcBulkHeadED    = paging_getPhysAddr(&o->pooledED[NUM_ED_BULK]);
    o->OpRegs->HcControlCurrentED = 0; // 0 = start at the head
    o->OpRegs->HcBulkCurrentED    = 0;

    // Set the HcHCCA to the physical address of the HCCA block
    o->OpRegs->HcHCCA = paging_getPhysAddr(o->hcca);

  #ifdef _OHCI_DIAGNOSIS_
    printf("\nHCCA (phys. address): %X", o->OpRegs->HcHCCA);
  #endif

    // Set HcInterruptEnable to have all interrupt enabled except Start-of-Frame detect
    o->OpRegs->HcInterruptDisable = OHCI_INT_SF   | // start of frame
                                    OHCI_INT_MIE;   // deactivates interrupts
    // [비트] 모든 인터럽트 표시를 지운다 (1을 쓰면 지워진다)
    o->OpRegs->HcInterruptStatus  = ~0U;
    o->OpRegs->HcInterruptEnable  = OHCI_INT_SO   | // scheduling overrun
                                    OHCI_INT_WDH  | // write back done head
                                    OHCI_INT_RD   | // resume detected
                                    OHCI_INT_UE   | // unrecoverable error
                                    OHCI_INT_FNO  | // frame number overflow
                                    OHCI_INT_RHSC | // root hub status change
                                    OHCI_INT_OC   | // ownership change
                                    OHCI_INT_MIE;   // activates interrupts

    // [비트] 제어, 주기, 벌크 목록을 처리하게 한다
    o->OpRegs->HcControl |= (OHCI_CTRL_CLE | OHCI_CTRL_PLE | /*OHCI_CTRL_IE |*/ OHCI_CTRL_BLE);  // Set HcControl to have "all queues on" (5.1.1.4)

    // [비트] 장치가 PC를 깨울 수 있게 한다
    o->OpRegs->HcControl |= OHCI_CTRL_RWE; // activate RemoteWakeup

    // Set HcPeriodicStart to a value that is 90% of the value in FrameInterval field of the HcFmInterval register
    // When HcFmRemaining reaches this value, periodic lists gets priority over control/bulk processing
    // [비트] 비트 13~0 = 프레임 길이. 그 90%에서 주기 전송을 시작한다
    o->OpRegs->HcPeriodicStart = (o->OpRegs->HcFmInterval & 0x3FFF) * 90/100;

    // The HCD then begins to send SOF tokens on the USB by writing to the HcControl register with
    // the HostControllerFunctionalState set to USBOPERATIONAL and the appropriate enable bits set.
    // The Host Controller begins sending SOF tokens within one ms
    // (if the HCD needs to know when the SOFs it may unmask the StartOfFrame interrupt).
    printf("\nHC will be set to USB Operational.\n");
    // [비트] 비트 7~6을 "동작"으로 바꾼다
    o->OpRegs->HcControl = (o->OpRegs->HcControl & ~OHCI_CTRL_HCFS) | OHCI_USB_OPERATIONAL; // set HCFS bits

    // duration HCD has to wait before accessing a powered-on port of the Root Hub.
    // It is implementation-specific. Duration is calculated as POTPGT * 2 ms.
    uint16_t powerWait = max(20, 2 * BYTE4(o->OpRegs->HcRhDescriptorA));

    // Configure ports
    // [비트] 포트 전원을 항상 켜 두게 설정한다
    o->OpRegs->HcRhDescriptorA = (o->OpRegs->HcRhDescriptorA & ~(OHCI_RHA_DT | OHCI_RHA_NDP)) | OHCI_RHA_NPS; // No power switching
    o->OpRegs->HcRhDescriptorB = 0; // DR: devices removable; PPCM: PortPowerControlMask is set to global power switching mode

    o->OpRegs->HcRhStatus = OHCI_RHS_LPSC;           // SetGlobalPower: turn on power to all ports
    usb_delayMs(powerWait);

    uint8_t rootPortCount = min(OHCIPORTMAX, BYTE1(o->OpRegs->HcRhDescriptorA)); // NumberDownstreamPorts
    printf("\nFound %d Rootports. Power wait: %d ms\n", rootPortCount, powerWait);

    if (!o->hc.rootPortCount)
        hc_constructRootPorts(&o->hc, rootPortCount, &USB_OHCI);
    o->enabledPortFlag = true;
    ohci_portCheck(o);
}


/*******************************************************************************************************
*                                                                                                      *
*                                              PORTS                                                   *
*                                                                                                      *
*******************************************************************************************************/

/**
 *  포트에 꽂힌 장치 준비하기
 *
 *  입력   : o (ohci_t*) - 컨트롤러
 *           j (uint8_t) - 포트 번호 (0부터)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_portCheck() → ohci_attachSequence()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_portCheck() → ohci_attachSequence()
 *  호출하는 곳 : ohci_portCheck()
 *  호출하는 함수 : usb_delayMs(), ohci_resetPort(), printf(), hc_setupUSBDevice(), hc_detachHubChildDevice()
 */
static void ohci_attachSequence(ohci_t* o, uint8_t j)
{
    usb_delayMs(100); // Wait 100ms until power is stable (USB 2.0, 9.1.2)
    // [비트] 그 사이에 빠졌으면 그만둔다
    if (!(o->OpRegs->HcRhPortStatus[j] & OHCI_PORT_CCS))
        return;

    ohci_resetPort(o, j);   // Reset on attached

    uint32_t val = o->OpRegs->HcRhPortStatus[j];
    // [비트] 다시 시작한 뒤 포트를 쓸 수 있는가
    if (val & OHCI_PORT_PES)
    {
        printf(" enabled  ");

        // [비트] 전원이 있고 장치가 꽂혀 있는가
        if ((val & OHCI_PORT_PPS) && (val & OHCI_PORT_CCS)) // powered, device attached
        {
            // [비트] LSDA 비트가 1이면 저속 장치다
            hc_setupUSBDevice(&o->hc, j, (val & OHCI_PORT_LSDA)?USB_LOWSPEED:USB_FULLSPEED);

            // Enumeration failed: clean up, ohci_portCheck() tries again
            usb_device_t* device = o->hc.ports.data[j]->device;
            if (!device || !device->ready)
                hc_detachHubChildDevice(&o->hc, j);
        }
    }
    else
    {
        printf(" disabled ");
    }

    // [비트] 전류가 너무 많이 흐른다
    if (val & OHCI_PORT_POCI)
    {
        printf(" overcurrent ");
    }
}

/**
 *  모든 포트를 확인해 꽂고 뽑은 장치 처리하기
 *
 *  입력   : o (ohci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_portCheck()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_portCheck()
 *  호출하는 곳 : ohci_setupHC(), ohci_pollDisk()
 *  호출하는 함수 : printf(), hc_detachHubChildDevice(), ohci_attachSequence()
 */
static void ohci_portCheck(ohci_t* o)
{
    uint8_t j;
    for (j = 0; j < o->hc.rootPortCount; j++)
    {
        hc_port_t* port = o->hc.ports.data[j];
        uint32_t val = o->OpRegs->HcRhPortStatus[j];
        // [비트] 바뀜 표시 다섯 가지를 모은다. 1을 써서 지운다
        uint32_t changes = val & (OHCI_PORT_CSC | OHCI_PORT_PESC | OHCI_PORT_PSSC | OHCI_PORT_OCIC | OHCI_PORT_PRSC);

        if (changes)
            o->OpRegs->HcRhPortStatus[j] = changes; // acknowledge
        // [비트] 꽂힘 상태가 바뀌었으면 시도 횟수를 처음으로 되돌린다
        if (val & OHCI_PORT_CSC)
            port->probeAttempts = 0;

        // A quick replug shows "connected" again, but the old device is gone all the same.
        // [비트] 뽑혔거나, 그 사이에 뽑았다 꽂았으면 장치를 정리한다
        if (port->device && ((val & OHCI_PORT_CSC) || !(val & OHCI_PORT_CCS)))
        {
            printf("\nOHCI port[%d]: device removed.", j + 1);
            hc_detachHubChildDevice(&o->hc, j);
        }

        // [비트] 새로 꽂혔고 세 번 넘게 실패하지 않았으면 준비한다
        if ((val & OHCI_PORT_CCS) && !port->connected && port->probeAttempts < 3)
        {
            // [비트] LSDA 비트가 1이면 저속 장치다
            printf("\nOHCI port[%d]: %s", j + 1, (val & OHCI_PORT_LSDA) ? "LowSpeed" : "FullSpeed");
            port->probeAttempts++;
            ohci_attachSequence(o, j);
        }
    }
}

/**
 *  포트를 다시 시작하기 (다섯 번)
 *
 *  입력   : o (ohci_t*) - 컨트롤러
 *           j (uint8_t) - 포트 번호 (0부터)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_portCheck() → ohci_attachSequence() → ohci_resetPort()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_portCheck() → ohci_attachSequence() → ohci_resetPort()
 *  호출하는 곳 : ohci_attachSequence()
 *  호출하는 함수 : usb_delayMs()
 */
static void ohci_resetPort(ohci_t* o, uint8_t j)
{
    // The controller ends each reset after 10 ms, a root port needs 50 ms in total
    uint8_t n, ms;
    for (n = 0; n < 5; n++)
    {
        o->OpRegs->HcRhPortStatus[j] = OHCI_PORT_PRS; // reset
        // [비트] 다시 시작이 끝나면 PRS 비트가 0이 된다
        for (ms = 0; ms < 30 && (o->OpRegs->HcRhPortStatus[j] & OHCI_PORT_PRS); ms++)
            usb_delayMs(1);
        o->OpRegs->HcRhPortStatus[j] = OHCI_PORT_PRSC;
        // [비트] 그 사이에 빠졌으면 그만둔다
        if (!(o->OpRegs->HcRhPortStatus[j] & OHCI_PORT_CCS))
            return;
    }

    o->OpRegs->HcRhPortStatus[j] = OHCI_PORT_PES; // enable

    usb_delayMs(10); // reset recovery
}


/*******************************************************************************************************
*                                                                                                      *
*                                              ohci handler                                            *
*                                                                                                      *
*******************************************************************************************************/

/**
 *  OHCI 인터럽트 처리하기
 *
 *  입력   : device (pciDev_t*) - PCI 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_start() → (콜백) ohci_handler()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_start() → (콜백) ohci_handler()
 *  호출하는 곳 : ohci_start()(주소를 넘김)
 *  호출하는 함수 : printf()
 */
void ohci_handler(pciDev_t* device)
{
    // Check if an OHCI controller issued this interrupt
    ohci_t* o = device->data;
    bool found = false;
    element* el;

    for (el = ohci.head; el != 0; el = el->next)
    {
        if (el->data == o)
        {
            found = true;
            break;
        }
    }

    if (!found || o == 0)
    {
      #ifdef _OHCI_DIAGNOSIS_
        printf("Interrupt did not came from OHCI device!\n");
      #endif
        return;
    }

    uint32_t val = o->OpRegs->HcInterruptStatus;

    if (val==0)
    {
      #ifdef _OHCI_DIAGNOSIS_
        printf("Interrupt came from another OHCI device!\n");
      #endif
        return;
    }

    // Enumeration and teardown sleep and take locks, ohci_pollDisk() does that work.
    // [비트] 포트 상태가 바뀌었다. 장치 확인 태스크가 처리한 뒤 다시 켠다
    if (val & OHCI_INT_RHSC) // root hub status change, enabled again by ohci_pollDisk()
        o->OpRegs->HcInterruptDisable = OHCI_INT_RHSC;

    // [비트] 심각한 오류. 장치 확인 태스크가 컨트롤러를 다시 시작한다
    if (val & OHCI_INT_UE) // unrecoverable error
    {
        o->OpRegs->HcInterruptDisable = OHCI_INT_UE;
        o->restartPending = true;
    }

    o->OpRegs->HcInterruptStatus = val; // reset interrupts
}


/*******************************************************************************************************
*                                                                                                      *
*                                            Transactions                                              *
*                                                                                                      *
*******************************************************************************************************/

typedef struct
{
    ohciTD_t* TD;
    ohciTD_t* TD_copy;
    void*     TDBuffer;
    void*     inBuffer;
    size_t    inLength;
    uint32_t  length;   // requested bytes, both directions
} ohci_transaction_t;


/**
 *  전송에 쓸 ED 얻기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → ohci_setupTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_constructTransfer() → ohci_setupTransfer()
 *  호출하는 곳 : usb_constructTransfer()
 *  호출하는 함수 : usb_delayMs(), AllocateMemory(), memset()
 */
void ohci_setupTransfer(usb_transfer_t* transfer)
{
    ohci_t* o = (ohci_t*)((hc_port_t*)transfer->device->port->data)->hc;

    if (transfer->type == USB_BULK || transfer->type == USB_CONTROL)
    {
        // Reserve an endpoint descriptor until ohci_destructTransfer()
        uint16_t first = (transfer->type == USB_CONTROL) ? NUM_ED_CONTROL : NUM_ED_BULK;
        uint16_t last  = (transfer->type == USB_CONTROL) ? NUM_ED_BULK : NUM_ED;
        uint16_t indexED = first;
        uint32_t waited = 0;
        while (__atomic_exchange_n(&o->edBusy[indexED], 1, __ATOMIC_ACQUIRE))
        {
            if (++indexED < last)
                continue;
            indexED = first;
            if (waited++ > 10000) // its owner was killed
                break;
            usb_delayMs(1);
        }
        transfer->data = (void*)(size_t)indexED;
    }
    else if (transfer->type == USB_INTERRUPT)
    {
        ohciED_t* ed = transfer->data = AllocateMemory(sizeof(ohciED_t));
        memset(ed, 0, sizeof(ohciED_t));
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
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_setupTransaction() → ohci_setupTransaction()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbControl() → usb_controlSet() → usb_setupTransaction() → ohci_setupTransaction()
 *  호출하는 곳 : usb_setupTransaction()
 *  호출하는 함수 : AllocateMemory(), ohci_createTD_SETUP(), printf()
 */
void ohci_setupTransaction(usb_transfer_t* transfer, usb_transaction_t* uTransaction, bool toggle, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t index, uint16_t length)
{
    ohci_transaction_t* oTransaction = uTransaction->data = AllocateMemory(sizeof(ohci_transaction_t));
    oTransaction->inBuffer = 0;
    oTransaction->inLength = 0;
    oTransaction->length = sizeof(usb_request_t);

    ohci_t* o = (ohci_t*)((hc_port_t*)transfer->device->port->data)->hc;

    size_t indexED = (size_t)transfer->data;
    oTransaction->TD = o->pooledTD[indexED];
    oTransaction->TD_copy = 0;
    o->pooledTD[indexED] = ohci_createTD_SETUP(o, o->pooledED + indexED, oTransaction->TD, toggle, type, req, hiVal, loVal, index, length, &oTransaction->TDBuffer);

  #ifdef _OHCI_DIAGNOSIS_
    usb_request_t* request = (usb_request_t*)oTransaction->TDBuffer;
    printf("\ntype: %u req: %u valHi: %u valLo: %u i: %u len: %u", request->type, request->request, request->valueHi, request->valueLo, request->index, request->length);
  #endif
}

/**
 *  받기 단계 넣기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *           uTransaction (usb_transaction_t*) - 트랜잭션
 *           toggle (bool) - 데이터 순서 (DATA0이면 false, DATA1이면 true)
 *           length (size_t) - 데이터의 바이트 수
 *  출력   : buffer (void*) - 받은 데이터 (전송이 끝난 뒤에 채워진다)
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → USB_MSD_Flush() → usb_sendSCSICommand() → usb_inTransaction() → ohci_inTransaction()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_inTransaction() → ohci_inTransaction()
 *  호출하는 곳 : usb_inTransaction()
 *  호출하는 함수 : AllocateMemory(), ohci_createTD_IO(), ohci_initTD_IO(), paging_getPhysAddr()
 */
void ohci_inTransaction(usb_transfer_t* transfer, usb_transaction_t* uTransaction, bool toggle, void* buffer, size_t length)
{
    ohci_t* o = (ohci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    ohci_transaction_t* oTransaction = uTransaction->data = AllocateMemory(sizeof(ohci_transaction_t));
    oTransaction->inBuffer = buffer;
    oTransaction->inLength = length;
    oTransaction->length = length;
    oTransaction->TDBuffer = length ? AllocateMemory(length) : 0;

    if (transfer->type == USB_BULK || transfer->type == USB_CONTROL)
    {
        size_t indexED = (size_t)transfer->data;
        oTransaction->TD = o->pooledTD[indexED];
        oTransaction->TD_copy = 0;
        o->pooledTD[indexED] = ohci_createTD_IO(o, o->pooledED + indexED, oTransaction->TD, OHCI_TD_IN, toggle, length, oTransaction->TDBuffer);
    }
    else if (transfer->type == USB_INTERRUPT)
    {
        oTransaction->TD_copy = AllocateMemory(2 * sizeof(ohciTD_t));                  // Allocate TD for usage and dummy TD to be copied into TD_copy
        oTransaction->TD      = AllocateMemory(2 * sizeof(ohciTD_t));
        ohci_initTD_IO(oTransaction->TD_copy, OHCI_TD_IN, toggle, length, oTransaction->TDBuffer);
        oTransaction->TD_copy->nextTD = paging_getPhysAddr(oTransaction->TD + 1);
        (oTransaction->TD_copy + 1)->nextTD = BIT(0);
    }
}

/**
 *  보내기 단계 넣기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *           uTransaction (usb_transaction_t*) - 트랜잭션
 *           toggle (bool) - 데이터 순서 (DATA0이면 false, DATA1이면 true)
 *           buffer (const void*) - 데이터
 *           length (size_t) - 데이터의 바이트 수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_outTransaction() → ohci_outTransaction()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_outTransaction() → ohci_outTransaction()
 *  호출하는 곳 : usb_outTransaction()
 *  호출하는 함수 : AllocateMemory(), ohci_createTD_IO(), ohci_initTD_IO(), paging_getPhysAddr(), memcpy()
 */
void ohci_outTransaction(usb_transfer_t* transfer, usb_transaction_t* uTransaction, bool toggle, const void* buffer, size_t length)
{
    ohci_t* o = (ohci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    ohci_transaction_t* oTransaction = uTransaction->data = AllocateMemory(sizeof(ohci_transaction_t));
    oTransaction->inBuffer = 0;
    oTransaction->inLength = 0;
    oTransaction->length = length;
    oTransaction->TDBuffer = length ? AllocateMemory(length) : 0;

    if (transfer->type == USB_BULK || transfer->type == USB_CONTROL)
    {
        size_t indexED = (size_t)transfer->data;
        oTransaction->TD = o->pooledTD[indexED];
        oTransaction->TD_copy = 0;
        o->pooledTD[indexED] = ohci_createTD_IO(o, o->pooledED + indexED, oTransaction->TD, OHCI_TD_OUT, toggle, length, oTransaction->TDBuffer);
    }
    else if (transfer->type == USB_INTERRUPT)
    {
        oTransaction->TD_copy = AllocateMemory(2 * sizeof(ohciTD_t));                  // Allocate TD for usage and dummy TD to be copied into TD
        oTransaction->TD      = AllocateMemory(2 * sizeof(ohciTD_t)); // Allocate TD for usage and dummy TD to be accessed by the OHCI
        ohci_initTD_IO(oTransaction->TD_copy, OHCI_TD_OUT, toggle, length, oTransaction->TDBuffer);
        oTransaction->TD_copy->nextTD = paging_getPhysAddr(oTransaction->TD + 1);
        (oTransaction->TD_copy + 1)->nextTD = BIT(0);
    }

    if (buffer != 0 && length != 0)
    {
        memcpy(oTransaction->TDBuffer, buffer, length);
    }
}

/**
 *  인터럽트 전송의 간격에 맞는 목록 번호 (1, 2, 4, 8, 16, 32ms)
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : size_t - 0부터 5까지
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → ohci_scheduleTransfer() → ohci_frequencyIndex()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer() → ohci_scheduleTransfer() → ohci_frequencyIndex()
 *  호출하는 곳 : ohci_scheduleTransfer(), ohci_destructTransfer()
 *  호출하는 함수 : bsr()
 */
static size_t ohci_frequencyIndex(usb_transfer_t* transfer)
{
    // Calculate frequency index with bsr intrinsic (undefined for 0)
    uint32_t frequency = transfer->frequency ? transfer->frequency : 1;
    uint8_t power = bsr(frequency);
    if (BIT(power) != frequency)
        power++;
    return min(5, power);
}

/**
 *  전송 조각이 옮긴 바이트 수
 *
 *  입력   : oT (ohci_transaction_t*) - 트랜잭션
 *  반환   : uint32_t - 바이트 수
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → ohci_pollTransfer() → ohci_bytesDone()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_waitForTransfer() → ohci_waitForTransfer() → ohci_bytesDone()
 *  호출하는 곳 : ohci_pollTransfer(), ohci_waitForTransfer()
 *  호출하는 함수 : paging_getPhysAddr()
 */
static uint32_t ohci_bytesDone(ohci_transaction_t* oT)
{
    if (oT->length == 0 || oT->TD->curBuffPtr == 0)
        return oT->length;
    uint32_t done = oT->TD->curBuffPtr - (uint32_t)paging_getPhysAddr(oT->TDBuffer);
    return min(done, oT->length);
}

/**
 *  ED에 전송 조각을 연결하고 시작하기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → ohci_scheduleTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer() → ohci_scheduleTransfer()
 *  호출하는 곳 : usb_scheduleTransfer()
 *  호출하는 함수 : printf(), ohci_initED(), memcpy(), ohci_frequencyIndex(), usb_lock(), paging_getPhysAddr(), list_insert(), usb_unlock(), list_getCount()
 */
void ohci_scheduleTransfer(usb_transfer_t* transfer)
{

    ohci_t* o = (ohci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    ohci_transaction_t* firstTransaction = ((usb_transaction_t*)transfer->transactions.head->data)->data;

  #ifdef _OHCI_DIAGNOSIS_
    printf("\nohci_createED: devNum = %u endp = %u packetsize = %u", transfer->device->num, transfer->endpoint, transfer->packetSize);
  #endif

    if (transfer->type == USB_CONTROL || transfer->type == USB_BULK)
    {
        size_t indexED = (size_t)transfer->data;
        ohciED_t* ed = o->pooledED + indexED;

        // Stop the queue at a short IN packet (DATAUNDERRUN). Otherwise the controller
        // would ask for data that belongs to the next transfer.
        element* elem;
        for (elem = transfer->transactions.head; elem != transfer->transactions.tail; elem = elem->next)
            if (((usb_transaction_t*)elem->data)->type == USB_TT_IN)
                ((ohci_transaction_t*)((usb_transaction_t*)elem->data)->data)->TD->bufRounding = 0;

        ohci_initED(transfer->device->port->data, ed, firstTransaction->TD, o->pooledTD[indexED], transfer->device->num, transfer->endpoint);

      #ifdef _OHCI_DIAGNOSIS_
        printf("\nHcControlCurrentED: %X", o->OpRegs->HcControlCurrentED);
        // [비트] 비트 0 = 오류로 멈춤
        printf(" ED->skip = %u ED->Halted = %u", ed->sKip, ed->tdQueueHead & BIT(0));
        printf("\nHeadP = %X TailP = %X", ed->tdQueueHead, ed->tdQueueTail);
        printf("\nHcCommandStatus: %X", o->OpRegs->HcCommandStatus);
      #endif

        transfer->success = true;

        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        o->OpRegs->HcCommandStatus = (transfer->type == USB_CONTROL) ? OHCI_STATUS_CLF : OHCI_STATUS_BLF; // list filled
    }
    else if (transfer->type == USB_INTERRUPT)
    {
        ohciED_t* ed = transfer->data;
        memcpy(firstTransaction->TD, firstTransaction->TD_copy, sizeof(ohciTD_t) * 2);
        ohci_initED(transfer->device->port->data, ed, firstTransaction->TD, firstTransaction->TD + 1, transfer->device->num, transfer->endpoint);
        size_t index = ohci_frequencyIndex(transfer);

        // Insert new ED at beginning
        usb_lock(&o->lock);
        ed->nextED = o->interrupt_baseEDs[index].nextED;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        o->interrupt_baseEDs[index].nextED = paging_getPhysAddr(ed);
        list_insert(&o->interruptEDs[index], o->interruptEDs[index].head, ed);
        usb_unlock(&o->lock);
    }

  #ifdef _OHCI_DIAGNOSIS_
    printf("\nNumber of TD elements: %u", list_getCount(&transfer->transactions));
  #endif
}

/**
 *  인터럽트 전송에 새 데이터가 왔는지 확인하고, 왔으면 다음 읽기를 준비하기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : bool - 왔고 오류가 없으면 true
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → ohci_pollTransfer()
 *  호출하는 곳 : usb_pollTransfer()
 *  호출하는 함수 : memcpy(), ohci_bytesDone(), ohci_initED()
 */
bool ohci_pollTransfer(usb_transfer_t* transfer)
{
    if (!transfer || transfer->type != USB_INTERRUPT || !transfer->data || !transfer->transactions.head)
        return false;

    // check completion: the TD is retired and the controller has updated the ED as well
    ohciED_t* ed = transfer->data;
    ohci_transaction_t* firstTransaction = ((usb_transaction_t*)transfer->transactions.head->data)->data;
    if (firstTransaction->TD->cond >= 14) // not accessed
        return false;
    uint32_t head = ed->tdQueueHead;
    // [비트] 멈추지 않았는데(비트 0) 아직 남은 조각이 있으면 끝나지 않은 것이다. 아래 4비트는 주소가 아니다
    if (!(head & BIT(0)) && (head & ~0xFU) != ed->tdQueueTail)
        return false;

    transfer->success = (firstTransaction->TD->cond == 0);
    if (transfer->success && firstTransaction->inBuffer != 0)
    {
        memcpy(firstTransaction->inBuffer, firstTransaction->TDBuffer, ohci_bytesDone(firstTransaction));

        // The next report comes with the other data toggle
        firstTransaction->TD_copy->toggle = !firstTransaction->TD_copy->toggle;
    }

    // Schedule it again
    memcpy(firstTransaction->TD, firstTransaction->TD_copy, sizeof(ohciTD_t) * 2);
    ohci_initED(transfer->device->port->data, ed, firstTransaction->TD, firstTransaction->TD + 1, transfer->device->num, transfer->endpoint);

    return transfer->success;
}

/**
 *  장치나 그 장치가 꽂힌 포트가 빠졌는가
 *
 *  입력   : o (ohci_t*) - 컨트롤러
 *           transfer (usb_transfer_t*) - 전송
 *  반환   : bool - 빠졌으면 true
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_waitForTransfer() → ohci_waitForTransfer() → ohci_unplugged()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_waitForTransfer() → ohci_waitForTransfer() → ohci_unplugged()
 *  호출하는 곳 : ohci_waitForTransfer()
 */
static bool ohci_unplugged(ohci_t* o, usb_transfer_t* transfer)
{
    if (transfer->device->gone)
        return true;
    uint8_t j;
    for (j = 0; j < o->hc.rootPortCount; j++)
        if (o->hc.ports.data[j] == transfer->device->port->data)
            // [비트] 꽂힘 비트가 0이면 빠진 것이다
            return !(o->OpRegs->HcRhPortStatus[j] & OHCI_PORT_CCS);
    return false;
}

/**
 *  전송이 끝날 때까지 기다리고 받은 데이터를 옮기기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_waitForTransfer() → ohci_waitForTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_waitForTransfer() → ohci_waitForTransfer()
 *  호출하는 곳 : usb_waitForTransfer()
 *  호출하는 함수 : GetTickCount(), paging_getPhysAddr(), ohci_unplugged(), DebugLog_Write(), usb_delayMs(), ohci_showStatusbyteTD(), ohci_bytesDone(), memcpy()
 */
void ohci_waitForTransfer(usb_transfer_t* transfer)
{
    ohci_t* o = (ohci_t*)((hc_port_t*)transfer->device->port->data)->hc;

    // A transfer is completed when the Host Controller successfully transfers, to or from an endpoint, the byte pointed to by BufferEnd.
    // Upon successful completion, the Host Controller sets CurrentBufferPointer to zero, sets ConditionCode to NOERROR,
    // and retires the General TD to the Done Queue.

    transfer->actualLength = 0;
    if (transfer->type != USB_CONTROL && transfer->type != USB_BULK)
    {
        transfer->success = false; // isochronous transfers are not implemented for OHCI
        return;
    }

    ohciED_t* ed = o->pooledED + (size_t)transfer->data;
    element* const tail = transfer->transactions.tail;
    element* shortElem = 0; // IN transaction that ended with a short packet

    // wait for completion
    QWORD timeoutMs = transfer->timeoutMs ? transfer->timeoutMs : 5000;
    QWORD start = GetTickCount();
    uint32_t loops = 0;
    element* dlE = transfer->transactions.head;
    while (dlE)
    {
        ohci_transaction_t* oT = ((usb_transaction_t*)dlE->data)->data;
        uint8_t cond = oT->TD->cond;

        if (cond == 0)
        {
            dlE = dlE->next;
            continue;
        }
        if (cond == OHCI_CC_DATAUNDERRUN && ((usb_transaction_t*)dlE->data)->type == USB_TT_IN)
        {
            // [비트] 비트 0 = 오류나 짧은 패킷으로 멈춤
            if (ed->tdQueueHead & BIT(0)) // queue is halted now
            {
                shortElem = dlE;
                if (transfer->type != USB_CONTROL || dlE == tail)
                    break;
                // Skip the other data stages, continue with the status stage
                ohci_transaction_t* status = ((usb_transaction_t*)tail->data)->data;
                ed->tdQueueHead = paging_getPhysAddr(status->TD);
                o->OpRegs->HcCommandStatus = OHCI_STATUS_CLF;
                dlE = tail;
                continue;
            }
        }
        else if (cond < 14) // error, the queue is halted. 14 and 15 mean: not accessed
            break;

        if (ohci_unplugged(o, transfer))
            break;
        if (GetTickCount() - start >= timeoutMs || loops >= 2000 + timeoutMs)
        {
            if (timeoutMs >= 1000)
                DebugLog_Write("OHCI", "XFER_TIMEOUT dev=%u ep=%u type=%u", (unsigned)transfer->device->num,
                               (unsigned)transfer->endpoint->address, (unsigned)transfer->type);
            break;
        }
        if (loops++ >= 2000)
            usb_delayMs(1);
        else
            __asm__ volatile("pause");
    }

    // Take the queue away from the controller. It may use it until the end of the frame.
    ed->sKip = 1;
    // [비트] 멈추지 않았고 조각이 남아 있으면 컨트롤러가 손을 뗄 때까지 잠시 기다린다
    if (!(ed->tdQueueHead & BIT(0)) && (ed->tdQueueHead & ~0xFU) != ed->tdQueueTail)
        usb_delayMs(2);
    ed->tdQueueHead = ed->tdQueueTail = paging_getPhysAddr(o->pooledTD[(size_t)transfer->data]);

    // check conditions and hand out the data
    transfer->success = true;
    element* elem;
    for (elem = transfer->transactions.head; elem; elem = elem->next)
    {
        usb_transaction_t* uT = elem->data;
        ohci_transaction_t* transaction = uT->data;
        uint8_t cond = transaction->TD->cond;

        if (cond != 0 && elem != shortElem)
        {
            ohci_showStatusbyteTD(transaction->TD);
            transfer->success = false;
            if (transfer->type == USB_BULK)
                transfer->endpoint->toggle = transaction->TD->toggle; // this packet was not transferred
            break;
        }

        uint32_t done = ohci_bytesDone(transaction);
        if (uT->type != USB_TT_SETUP)
            transfer->actualLength += done;
        if (transaction->inBuffer != 0 && done != 0)
            memcpy(transaction->inBuffer, transaction->TDBuffer, done);

        if (elem == shortElem)
        {
            if (transfer->type == USB_BULK)
            {
                if (elem->next)
                    transfer->endpoint->toggle =
                        ((ohci_transaction_t*)((usb_transaction_t*)elem->next->data)->data)->TD->toggle;
                break;
            }
            // control: only the status stage is left
            if (elem != tail)
            {
                transaction = ((usb_transaction_t*)tail->data)->data;
                transfer->success = (transaction->TD->cond == 0);
            }
            break;
        }
    }
}

/**
 *  전송 없애기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_destructTransfer() → ohci_destructTransfer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_destructTransfer() → ohci_destructTransfer()
 *  호출하는 곳 : usb_destructTransfer()
 *  호출하는 함수 : ohci_frequencyIndex(), usb_lock(), list_find(), list_delete(), usb_unlock(), usb_delayMs(), FreeMemory()
 */
void ohci_destructTransfer(usb_transfer_t* transfer)
{
    ohci_t* o = (ohci_t*)((hc_port_t*)transfer->device->port->data)->hc;

    if (transfer->type == USB_INTERRUPT)
    {
        size_t index = ohci_frequencyIndex(transfer);
        // Take ED out
        usb_lock(&o->lock);
        element* elem = list_find(&o->interruptEDs[index], transfer->data);
        if (elem)
        {
            ((ohciED_t*)elem->data)->sKip = 1;
            if (elem->prev)
                ((ohciED_t*)elem->prev->data)->nextED = ((ohciED_t*)elem->data)->nextED;
            else
                o->interrupt_baseEDs[index].nextED = ((ohciED_t*)elem->data)->nextED;
            list_delete(&o->interruptEDs[index], elem);
        }
        usb_unlock(&o->lock);
        usb_delayMs(2); // the controller may still work on the ED in the current frame
    }

    element* elem;
    for (elem = transfer->transactions.head; elem != 0; elem = elem->next)
    {
        ohci_transaction_t* transaction = ((usb_transaction_t*)elem->data)->data;
        if (!transaction)
            continue;
        FreeMemory(transaction->TD);
        if (transaction->TD_copy)
            FreeMemory(transaction->TD_copy);
        if (transaction->TDBuffer)
            FreeMemory(transaction->TDBuffer);
        FreeMemory(transaction);
    }
    if (transfer->type == USB_INTERRUPT)
        FreeMemory(transfer->data);
    else if (transfer->type == USB_BULK || transfer->type == USB_CONTROL)
        __atomic_store_n(&o->edBusy[(size_t)transfer->data], 0, __ATOMIC_RELEASE);
}


/*******************************************************************************************************
*                                                                                                      *
*                                            ohci ED TD functions                                      *
*                                                                                                      *
*******************************************************************************************************/

/**
 *  다음에 쓸 빈 전송 조각을 만들어 잇기
 *
 *  입력   : o (ohci_t*) - 컨트롤러
 *           oED (ohciED_t*) - 엔드포인트의 ED
 *           oTD_at (ohciTD_t*) - 이 조각 뒤에 잇는다
 *  반환   : ohciTD_t* - 새 조각
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_outTransaction() → ohci_outTransaction() → ohci_createTD_IO() → ohci_appendTDtoED()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_outTransaction() → ohci_outTransaction() → ohci_createTD_IO() → ohci_appendTDtoED()
 *  호출하는 곳 : ohci_createTD_SETUP(), ohci_createTD_IO()
 *  호출하는 함수 : AllocateMemory(), memset(), paging_getPhysAddr()
 */
static ohciTD_t* ohci_appendTDtoED(ohci_t* o, ohciED_t* oED, ohciTD_t* oTD_at)
{
    // Create next TD (see 5.2.8.2)
    ohciTD_t* next = AllocateMemory(sizeof(ohciTD_t));
    memset(next, 0, sizeof(ohciTD_t));
    next->nextTD = BIT(0);

    if(oTD_at)
        oTD_at->nextTD = paging_getPhysAddr(next);

    return next;
}

/**
 *  SETUP 조각 만들기 (요청 8바이트)
 *
 *  입력   : o (ohci_t*) - 컨트롤러
 *           oED (ohciED_t*) - 엔드포인트의 ED
 *           oTD (ohciTD_t*) - 전송 조각
 *           toggle (bool) - 데이터 순서 (DATA0이면 false, DATA1이면 true)
 *           type (uint8_t) - 요청 종류
 *           req (uint8_t) - 요청 번호
 *           hiVal (uint8_t) - wValue의 위 바이트
 *           loVal (uint8_t) - wValue의 아래 바이트
 *           i (uint16_t) - wIndex
 *           length (uint16_t) - 데이터의 바이트 수
 *  출력   : buffer (void**) - 요청이 든 버퍼
 *  반환   : ohciTD_t* - 다음 조각
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_setupTransaction() → ohci_setupTransaction() → ohci_createTD_SETUP()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbControl() → usb_controlSet() → usb_setupTransaction() → ohci_setupTransaction() → ohci_createTD_SETUP()
 *  호출하는 곳 : ohci_setupTransaction()
 *  호출하는 함수 : ohci_appendTDtoED(), printf(), AllocateMemory(), paging_getPhysAddr()
 */
static ohciTD_t* ohci_createTD_SETUP(ohci_t* o, ohciED_t* oED, ohciTD_t* oTD, bool toggle, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t i, uint16_t length, void** buffer)
{
    ohciTD_t* next = ohci_appendTDtoED(o, oED, oTD);

  #ifdef _OHCI_DIAGNOSIS_
    printf("\nohci_createTD_SETUP: toggle: %u", oTD->toggle);
  #endif

    oTD->direction    = OHCI_TD_SETUP;
    oTD->toggle       = toggle;
    oTD->toggleFromTD = 1;
    oTD->cond         = OHCI_TD_NOCC; // to be executed
    oTD->delayInt     = OHCI_TD_NOINT;
    oTD->errCnt       = 0;
    oTD->bufRounding  = 1;

    usb_request_t* request = *buffer = AllocateMemory(sizeof(usb_request_t));
    request->type     = type;
    request->request  = req;
    request->valueHi  = hiVal;
    request->valueLo  = loVal;
    request->index    = i;
    request->length   = length;

    oTD->curBuffPtr   = paging_getPhysAddr(request);
    oTD->buffEnd      = oTD->curBuffPtr + sizeof(usb_request_t) - 1; // physical address of the last byte in the buffer

    oED->tdQueueTail = paging_getPhysAddr(oTD);

    return next;
}

/**
 *  받기나 보내기 조각 채우기
 *
 *  입력   : direction (uint8_t) - 방향
 *           toggle (bool) - 데이터 순서 (DATA0이면 false, DATA1이면 true)
 *           tokenBytes (uint16_t) - 바이트 수
 *           buffer (void*) - 데이터
 *  출력   : oTD (ohciTD_t*) - 전송 조각
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_outTransaction() → ohci_outTransaction() → ohci_initTD_IO()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_outTransaction() → ohci_outTransaction() → ohci_initTD_IO()
 *  호출하는 곳 : ohci_inTransaction(), ohci_outTransaction(), ohci_createTD_IO()
 *  호출하는 함수 : paging_getPhysAddr()
 */
static void ohci_initTD_IO(ohciTD_t* oTD, uint8_t direction, bool toggle, uint16_t tokenBytes, void* buffer)
{
    oTD->direction = direction;
    oTD->toggle = toggle;
    oTD->toggleFromTD = 1;
    oTD->cond = OHCI_TD_NOCC; // to be executed
    oTD->delayInt = OHCI_TD_NOINT;
    oTD->errCnt = 0;
    oTD->bufRounding = 1;

    // A zero length packet is described by CurrentBufferPointer = 0
    oTD->curBuffPtr = tokenBytes ? paging_getPhysAddr(buffer) : 0;
    oTD->buffEnd    = tokenBytes ? oTD->curBuffPtr + tokenBytes - 1 : 0; // physical address of the last byte in the buffer
}

/**
 *  받기나 보내기 조각 만들기
 *
 *  입력   : o (ohci_t*) - 컨트롤러
 *           oED (ohciED_t*) - 엔드포인트의 ED
 *           oTD (ohciTD_t*) - 전송 조각
 *           direction (uint8_t) - 방향
 *           toggle (bool) - 데이터 순서 (DATA0이면 false, DATA1이면 true)
 *           tokenBytes (uint16_t) - 바이트 수
 *           buffer (void*) - 데이터
 *  반환   : ohciTD_t* - 다음 조각
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_outTransaction() → ohci_outTransaction() → ohci_createTD_IO()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_outTransaction() → ohci_outTransaction() → ohci_createTD_IO()
 *  호출하는 곳 : ohci_inTransaction(), ohci_outTransaction()
 *  호출하는 함수 : ohci_appendTDtoED(), printf(), ohci_initTD_IO(), paging_getPhysAddr()
 */
static ohciTD_t* ohci_createTD_IO(ohci_t* o, ohciED_t* oED, ohciTD_t* oTD, uint8_t direction, bool toggle, uint16_t tokenBytes, void* buffer)
{
    ohciTD_t* next = ohci_appendTDtoED(o, oED, oTD);
    if (!oTD)
        oTD = next;

  #ifdef _OHCI_DIAGNOSIS_
    printf("\nohci_createTD_IO: toggle: %u", oTD->toggle);
  #endif

    ohci_initTD_IO(oTD, direction, toggle, tokenBytes, buffer);

    oED->tdQueueTail = paging_getPhysAddr(oTD);

    return next;
}

/**
 *  엔드포인트의 ED 채우기
 *
 *  입력   : port (hc_port_t*) - 장치가 꽂힌 포트
 *           head (ohciTD_t*) - 첫 전송 조각
 *           tail (ohciTD_t*) - 끝 표시 조각
 *           device (uint32_t) - 장치 주소
 *           endpoint (usb_endpoint_t*) - 엔드포인트
 *  출력   : oED (ohciED_t*) - ED
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → ohci_pollTransfer() → ohci_initED()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → ohci_scheduleTransfer() → ohci_initED()
 *  호출하는 곳 : ohci_scheduleTransfer(), ohci_pollTransfer()
 *  호출하는 함수 : printf(), paging_getPhysAddr()
 */
static void ohci_initED(hc_port_t* port, ohciED_t* oED, ohciTD_t* head, ohciTD_t* tail, uint32_t device, usb_endpoint_t* endpoint)
{

    oED->endpNum = endpoint->address;

  #ifdef _OHCI_DIAGNOSIS_
    printf("\nendpoint: %u", oED->endpNum);
  #endif

    oED->devAddr = device;

  #ifdef _OHCI_DIAGNOSIS_
    printf("  device: %u", oED->devAddr);
  #endif

    oED->mps     = endpoint->mps;
    oED->dir     = OHCI_ED_TD ;     // 00b Get direction From TD
    oED->speed   = (port->device->speed==USB_LOWSPEED)?1:0;  // speed of the endpoint: full-speed (0), low-speed (1)
    oED->format  = 0;               // format of the TDs: Control, Bulk, or Interrupt Endpoint (0); Isochronous Endpoint (1)

    oED->tdQueueHead = paging_getPhysAddr(head); // head TD in queue
    oED->tdQueueTail = paging_getPhysAddr(tail); // tail TD in queue
  #ifdef _OHCI_DIAGNOSIS_
    //printf("\nohci_createED: %X tdQueueHead = %X tdQueueTail = %X", paging_getPhysAddr(oED), ed->tdQueueHead, oED->tdQueueTail); // Tail is read-only
  #endif

    oED->sKip = 0;  // 1: HC continues on to next ED w/o attempting access to the TD queue or issuing any USB token for the endpoint
}


////////////////////
// analysis tools //
////////////////////

/**
 *  전송 조각의 결과를 글로 출력
 *
 *  입력   : TD (ohciTD_t*) - 전송 조각
 *  반환   : uint8_t - 결과 코드 (0 = 성공)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_waitForTransfer() → ohci_waitForTransfer() → ohci_showStatusbyteTD()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_waitForTransfer() → ohci_waitForTransfer() → ohci_showStatusbyteTD()
 *  호출하는 곳 : ohci_waitForTransfer()
 *  호출하는 함수 : printf()
 */
static uint8_t ohci_showStatusbyteTD(ohciTD_t* TD)
{
    static const char* texts[] =
    {
        0, // "Successful Completion."
        "Last data packet from EP contained a CRC error.",
        "Last data packet from EP contained a bit stuffing violation.",
        "Toggle PID from EP did not match the expected value.",
        "TD was moved to the Done Queue because the EP returned a STALL PID.",
        "Device: no response to token (IN) or no handshake (OUT)",
        "Check bits on PID from EP failed on data PID (IN) or handshake (OUT).",
        "Receive PID was not valid when encountered or PID value is not defined.",
        "DATAOVERRUN: Too many data returned by the EP.",
        "DATAUNDERRUN: EP returned less than MPS.",
        0,
        0,
        "BUFFEROVERRUN",
        "BUFFERUNDERRUN",
        0, // "Not accessed."
        0  // "Not accessed."
    };
    if (TD->cond < 16 && texts[TD->cond])
        printf("\nOHCI: %s", texts[TD->cond]);
    return TD->cond;
}


/**
 *  프레임 간격을 바꿨다고 알리기
 *
 *  입력   : o (ohci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_start() → ohci_resetHC() → ohci_toggleFrameInterval()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_start() → ohci_resetHC() → ohci_toggleFrameInterval()
 *  호출하는 곳 : ohci_resetHC()
 */
static void ohci_toggleFrameInterval(ohci_t* o)
{
    // [비트] 비트 31(FRT)을 뒤집으면 새 값을 읽는다
    o->OpRegs->HcFmInterval ^= BIT(31); // toggle FRT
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

/**
 *  주기적으로 포트를 확인하기 (장치 확인 태스크). 심각한 오류가 있었으면 컨트롤러를 다시 시작한다
 *
 *  입력   : dev (port_t*) - 포트
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_OHCI] ohci_pollDisk()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_OHCI] ohci_pollDisk()
 *  등록된 표 : USB_OHCI
 *  호출하는 함수 : hc_getPort(), DebugLog_Write(), hc_detachHubChildDevice(), ohci_start(), ohci_portCheck()
 */
void ohci_pollDisk(port_t* dev)
{
    if (!dev || !dev->data) return;
    ohci_t* o = (ohci_t*)((hc_port_t*)dev->data)->hc;
    if (!o || !o->OpRegs || !o->enabledPortFlag) return;
    if (dev->data != hc_getPort(&o->hc, 0)) return; // once per controller and cycle

    if (o->restartPending)
    {
        o->restartPending = false;
        DebugLog_Write("OHCI", "UNRECOVERABLE_ERROR restarts=%u", (unsigned)o->restarts);
        uint8_t j;
        for (j = 0; j < o->hc.rootPortCount; j++)
            if (o->hc.ports.data[j]->device)
                hc_detachHubChildDevice(&o->hc, j);
        if (o->restarts >= 3)
        {
            o->enabledPortFlag = false; // broken hardware, do not loop forever
            return;
        }
        o->restarts++;
        ohci_start(o);
        return;
    }

    ohci_portCheck(o);
    o->OpRegs->HcInterruptStatus = OHCI_INT_RHSC;
    o->OpRegs->HcInterruptEnable = OHCI_INT_RHSC;
}
