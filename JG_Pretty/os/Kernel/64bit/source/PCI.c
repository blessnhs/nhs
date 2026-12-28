/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss f占� die Verwendung dieses Sourcecodes siehe unten
*/
/**
 *  파일 : PCI.c
 *
 *  전체 기능 : PCI 버스에 꽂힌 장치를 찾고, 설정 공간을 읽고 쓴다
 *    부팅할 때 CheckPciDriver()가 모든 버스를 훑어 pci_devices 목록을 만들고, 디스크를 읽는 데 필요한 컨트롤러(USB, AHCI, NVMe)만
 *    먼저 시작한다. 네트워크, 사운드 같은 나머지는 DriverManager.c가 드라이버 파일까지 확인한 뒤 시작한다
 *    설정 공간은 포트 0xCF8에 주소를 쓰고 0xCFC로 데이터를 읽고 쓰는 방식이며, 여러 코어가 섞이지 않게 뮤텍스로 보호한다
 *
 *  이 파일을 쓰는 곳 : DriverManager.c, USB/xhci.c, AUDIO/hda.c, USB/ehci.c, DriverKernel.c, GPU/amd_si.c, GPU/i915_kbl.c, NETWORK/rtl8169.c, USB/uhci.c, GPU/amd_si_3d.c 외 12곳
 */

#include "UEFIBootTrace.h"
#include "Window.h"
#include "PCI.h"
#include "USB/list2.h"
#include "Synchronization.h"
#include "AssemblyUtility.h"
#include "DynamicMemory.h"
#include "Utility.h"
#include "STORAGE/ahci.h"
#include "STORAGE/nvme.h"

list_t pci_devices = list_init();
static  MUTEX pci_mutex;

/**
 *  상태 레지스터의 오류를 풀어서 출력
 *
 *  입력   : pciDev (pciDev_t*) - PCI 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → xhci_start() → xhci_startHC() → xhci_configureInterrupts() → (콜백) xhci_handler() → pci_analyzeHostSystemError()
 *  호출하는 곳 : xhci_handler()
 *  호출하는 함수 : pci_configRead(), printf()
 */
void pci_analyzeHostSystemError(pciDev_t* pciDev)
{
    // check pci status register of the device
    uint16_t pciStatus = pci_configRead(pciDev, PCI_STATUS, 2);

    printf("\nPCI status word: %xh\n", pciStatus);
    // bits 0...2 reserved
    // [비트] 비트 3 : 인터럽트를 요청 중
    if (pciStatus & PCI_STS_INTERRUPTSTATUS)       printf("Interrupt Status\n");
    // [비트] 비트 4 : 추가 기능 목록이 있음
    if (pciStatus & PCI_STS_CAPABILITIESLIST)      printf("Capabilities List\n");
    // [비트] 비트 5 : 66MHz로 동작할 수 있음
    if (pciStatus & PCI_STS_66MHZCAPABLE)          printf("66 MHz Capable\n");
    // bit 6 reserved
    // [비트] 비트 7 : 빠른 연속 전송 가능
    if (pciStatus & PCI_STS_FASTBACKTOBACKCAPABLE) printf("Fast Back-to-Back Transactions Capable\n");
    // [비트] 비트 8 : 마스터 데이터 패리티 오류
    if (pciStatus & PCI_STS_MASTERDATAPARITYERROR) printf("Master Data Parity Error\n");
    // DEVSEL Timing: bits 10:9
    // [비트] 비트 11 : 이 장치가 전송을 거부함
    if (pciStatus & PCI_STS_SIGNALEDTARGETABORT)   printf("Signalled Target-Abort\n");
    // [비트] 비트 12 : 상대가 전송을 거부함
    if (pciStatus & PCI_STS_RECEIVEDTARGETABORT)   printf("Received Target-Abort\n");
    // [비트] 비트 13 : 응답하는 장치가 없음
    if (pciStatus & PCI_STS_RECEIVEDMASTERABORT)   printf("Received Master-Abort\n");
    // [비트] 비트 14 : 시스템 오류를 알림
    if (pciStatus & PCI_STS_SIGNALEDSYSTEMERROR)   printf("Signalled System Error\n");
    // [비트] 비트 15 : 패리티 오류를 찾음
    if (pciStatus & PCI_STS_DETECTEDPARITYERROR)   printf("Detected Parity Error\n");
}

/**
 *  설정 공간 읽기
 *
 *  입력   : bus (uint8_t) - 버스 번호 (0~255)
 *           device (uint8_t) - 장치 번호 (0~31)
 *           func (uint8_t) - 기능 번호 (0~7)
 *           reg_off (uint8_t) - 설정 공간의 위치 (0~255)
 *           length (uint8_t) - 읽을 바이트 수 (1, 2, 4)
 *  반환   : uint32_t - 읽은 값 (length 바이트)
 *  콜스택 : 부트로더 → START → Main() → pci_scan() → pci_scanBus() → config_read()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_EnumHardwareDevices() → jg_enum_devices() → pci_configRead() → config_read()
 *  호출하는 곳 : pci_configRead(), pci_scanBus()
 *  호출하는 함수 : Lock(), OutPortDWord, InPortDWord, Unlock()
 */
static uint32_t config_read(uint8_t bus, uint8_t device, uint8_t func, uint8_t reg_off, uint8_t length)
{
    // [비트] 주소 레지스터에는 4의 배수만 쓸 수 있다
    uint8_t reg    = reg_off & 0xFC;     // bit mask: 11111100b
    uint8_t offset = reg_off % 0x04;     // remainder of modulo operation provides offset

    Lock(&pci_mutex);
    OutPortDWord(PCI_CONFIGURATION_ADDRESS,
             0x80000000
             // [비트] 비트 23~16 : 버스 번호
             | (bus    << 16)
             // [비트] 비트 15~11 : 장치 번호
             | (device << 11)
             // [비트] 비트 10~8 : 기능 번호
             | (func   <<  8)
             |  reg);

    // use offset to find searched content
    // [비트] 4바이트를 읽은 뒤 원하는 바이트가 아래로 오게 민다
    uint32_t readVal = InPortDWord(PCI_CONFIGURATION_DATA) >> (8 * offset);
    Unlock(&pci_mutex);

    switch (length)
    {
        case 1:
            // [비트] 1바이트만 남긴다
            readVal &= 0x000000FF;
            break;
        case 2:
            // [비트] 2바이트만 남긴다
            readVal &= 0x0000FFFF;
            break;
        case 4:
            // [비트] 4바이트 전부
            readVal &= 0xFFFFFFFF;
            break;
    }
    return readVal;
}

/**
 *  설정 공간에 1바이트 쓰기
 *
 *  입력   : bus (uint8_t) - 버스 번호 (0~255)
 *           device (uint8_t) - 장치 번호 (0~31)
 *           func (uint8_t) - 기능 번호 (0~7)
 *           reg (uint8_t) - 설정 공간의 위치 (0~255)
 *           val (uint8_t) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_HalGetBusDataByOffset() → dk_bus_data() → pci_configWrite_byte() → config_write_byte()
 *           또는 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (콜백) dm_bus_dispatch() → pci_configWrite_byte() → config_write_byte()
 *  호출하는 곳 : pci_configWrite_byte()
 *  호출하는 함수 : Lock(), OutPortDWord, OutPortByte, Unlock()
 */
static void config_write_byte(uint8_t bus, uint8_t device, uint8_t func, uint8_t reg, uint8_t val)
{
    Lock(&pci_mutex);
    OutPortDWord(PCI_CONFIGURATION_ADDRESS,
             0x80000000
             // [비트] 비트 23~16 : 버스 번호
             | (bus     << 16)
             // [비트] 비트 15~11 : 장치 번호
             | (device  << 11)
             // [비트] 비트 10~8 : 기능 번호
             | (func    <<  8)
             // [비트] 비트 7~2 : 4의 배수로 맞춘 위치
             | (reg & 0xFC));

    // [비트] 4바이트 안에서 몇 번째 바이트인지는 데이터 포트로 고른다
    OutPortByte(PCI_CONFIGURATION_DATA + (reg & 0x03), val);
    Unlock(&pci_mutex);
}

/**
 *  설정 공간에 2바이트 쓰기
 *
 *  입력   : bus (uint8_t) - 버스 번호 (0~255)
 *           device (uint8_t) - 장치 번호 (0~31)
 *           func (uint8_t) - 기능 번호 (0~7)
 *           reg (uint8_t) - 설정 공간의 위치 (0~255)
 *           val (uint16_t) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_Init() → pci_configWrite_word() → config_write_word()
 *           또는 드라이버(.sys) → [gs_ntExports] dk_HalGetBusDataByOffset() → dk_bus_data() → pci_configWrite_word() → config_write_word()
 *  호출하는 곳 : pci_configWrite_word()
 *  호출하는 함수 : Lock(), OutPortDWord, OutPortWord, Unlock()
 */
static void config_write_word(uint8_t bus, uint8_t device, uint8_t func, uint8_t reg, uint16_t val)
{
    Lock(&pci_mutex);
    OutPortDWord(PCI_CONFIGURATION_ADDRESS,
             0x80000000
             // [비트] 비트 23~16 : 버스 번호
             | (bus     << 16)
             // [비트] 비트 15~11 : 장치 번호
             | (device  << 11)
             // [비트] 비트 10~8 : 기능 번호
             | (func    <<  8)
             // [비트] 비트 7~2 : 4의 배수로 맞춘 위치
             | (reg & 0xFC));

    // [비트] 앞쪽 2바이트인지 뒤쪽 2바이트인지는 데이터 포트로 고른다
    OutPortWord(PCI_CONFIGURATION_DATA + (reg & 0x02), val);
    Unlock(&pci_mutex);
}

/**
 *  설정 공간에 4바이트 쓰기
 *
 *  입력   : bus (uint8_t) - 버스 번호 (0~255)
 *           device (uint8_t) - 장치 번호 (0~31)
 *           func (uint8_t) - 기능 번호 (0~7)
 *           reg (uint8_t) - 설정 공간의 위치 (0~255)
 *           val (uint32_t) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → pci_scan() → pci_scanBus() → pci_configWrite_dword() → config_write_dword()
 *           또는 드라이버(.sys) → [gs_ntExports] dk_HalGetBusDataByOffset() → dk_bus_data() → pci_configWrite_dword() → config_write_dword()
 *  호출하는 곳 : pci_configWrite_dword()
 *  호출하는 함수 : Lock(), OutPortDWord, Unlock()
 */
static void config_write_dword(uint8_t bus, uint8_t device, uint8_t func, uint8_t reg, uint32_t val)
{
    Lock(&pci_mutex);
    OutPortDWord(PCI_CONFIGURATION_ADDRESS,
             0x80000000
             // [비트] 비트 23~16 : 버스 번호
             | (bus     << 16)
             // [비트] 비트 15~11 : 장치 번호
             | (device  << 11)
             // [비트] 비트 10~8 : 기능 번호
             | (func    <<  8)
             // [비트] 비트 7~2 : 4의 배수로 맞춘 위치
             | (reg & 0xFC));

    OutPortDWord(PCI_CONFIGURATION_DATA, val);
    Unlock(&pci_mutex);
}

/**
 *  장치의 설정 공간 읽기
 *
 *  입력   : pciDev (pciDev_t*) - PCI 장치
 *           reg_off (uint8_t) - 설정 공간의 위치 (0~255)
 *           length (uint8_t) - 읽을 바이트 수 (1, 2, 4)
 *  반환   : uint32_t - 읽은 값
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_Init() → pci_configRead()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_EnumHardwareDevices() → jg_enum_devices() → pci_configRead()
 *  호출하는 곳 : pci_analyzeHostSystemError(), pci_deviceSentInterrupt(), pci_trySetMSIVector(), pci_switchToMSI(), pci_scanBus(), AC97_InstallDevice(), hda_pci_setup(), HDA_InstallDevice() 외 22곳
 *  호출하는 함수 : config_read()
 */
uint32_t pci_configRead(pciDev_t* pciDev, uint8_t reg_off, uint8_t length)
{
    return config_read(pciDev->bus, pciDev->device, pciDev->func, reg_off, length);
}

/**
 *  장치의 설정 공간에 1바이트 쓰기
 *
 *  입력   : pciDev (pciDev_t*) - PCI 장치
 *           reg (uint8_t) - 설정 공간의 위치 (0~255)
 *           val (uint8_t) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_HalGetBusDataByOffset() → dk_bus_data() → pci_configWrite_byte()
 *           또는 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (콜백) dm_bus_dispatch() → pci_configWrite_byte()
 *  호출하는 곳 : hda_pci_setup(), dk_bus_data(), DriverManager_ConfigSpace(), dm_bus_dispatch(), ehci_deactivateLegacySupport()
 *  호출하는 함수 : config_write_byte()
 */
void pci_configWrite_byte(pciDev_t* pciDev, uint8_t reg, uint8_t  val)
{
    config_write_byte(pciDev->bus, pciDev->device, pciDev->func, reg, val);
}

/**
 *  장치의 설정 공간에 2바이트 쓰기
 *
 *  입력   : pciDev (pciDev_t*) - PCI 장치
 *           reg (uint8_t) - 설정 공간의 위치 (0~255)
 *           val (uint16_t) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_Init() → pci_configWrite_word()
 *           또는 드라이버(.sys) → [gs_ntExports] dk_HalGetBusDataByOffset() → dk_bus_data() → pci_configWrite_word()
 *  호출하는 곳 : pci_trySetMSIVector(), pci_switchToMSI(), pci_scanBus(), AC97_InstallDevice(), hda_pci_setup(), HDA_InstallDevice(), dk_bus_data(), DriverManager_ConfigSpace() 외 15곳
 *  호출하는 함수 : config_write_word()
 */
void pci_configWrite_word(pciDev_t* pciDev, uint8_t reg, uint16_t val)
{
    config_write_word(pciDev->bus, pciDev->device, pciDev->func, reg, val);
}

/**
 *  장치의 설정 공간에 4바이트 쓰기
 *
 *  입력   : pciDev (pciDev_t*) - PCI 장치
 *           reg (uint8_t) - 설정 공간의 위치 (0~255)
 *           val (uint32_t) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → pci_scan() → pci_scanBus() → pci_configWrite_dword()
 *           또는 드라이버(.sys) → [gs_ntExports] dk_HalGetBusDataByOffset() → dk_bus_data() → pci_configWrite_dword()
 *  호출하는 곳 : pci_trySetMSIVector(), pci_scanBus(), dk_bus_data(), DriverManager_ConfigSpace(), ehci_deactivateLegacySupport(), xhci_routeIntelPorts()
 *  호출하는 함수 : config_write_dword()
 */
void pci_configWrite_dword(pciDev_t* pciDev, uint8_t reg, uint32_t val)
{
    config_write_dword(pciDev->bus, pciDev->device, pciDev->func, reg, val);
}


/**
 *  이 장치가 인터럽트를 냈는가
 *
 *  기능   : 여러 장치가 같은 IRQ를 함께 쓸 때 누가 냈는지 확인한다
 *  입력   : dev (pciDev_t*) - PCI 장치
 *  반환   : bool - 냈으면 true
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : pci_configRead()
 */
bool pci_deviceSentInterrupt(pciDev_t* dev)
{
    uint16_t statusRegister = pci_configRead(dev, PCI_STATUS, 2);
    // [비트] 상태 레지스터의 비트 3(인터럽트 상태)만 본다
    return (statusRegister & PCI_STS_INTERRUPTSTATUS);
}

/**
 *  장치의 추가 기능 찾기
 *
 *  입력   : dev (pciDev_t*) - PCI 장치
 *           id (uint8_t) - 기능 번호 (5 = MSI, 0x10 = PCI Express, 0x11 = MSI-X)
 *  출력   : value (uint8_t*) - 설정 공간에서 그 기능이 있는 위치
 *  반환   : bool - 있으면 true
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) dm_task() → dm_update() → dm_stop_file() → dm_pci_enable() → pci_getExtendedCapability()
 *  호출하는 곳 : pci_trySetMSIVector(), pci_switchToMSI(), dm_pci_enable(), rtl8169_installDevice()
 */
bool pci_getExtendedCapability(pciDev_t* dev, uint8_t id, uint8_t* value)
{
	element* e;
    for (e = dev->extendedCapabilities.head; e; e = e->next)
    {
        uint8_t this_id = BYTE1((uintptr_t)e->data);
        if (this_id == id) {
            *value = BYTE2((uintptr_t)e->data);
            return true;
        }
    }
    return false;
}


/**
 *  MSI의 주소와 벡터 번호 설정하기 (지금은 부르는 곳이 없다)
 *
 *  기능   : MSI는 인터럽트 선 대신 정해진 메모리 주소에 값을 써서 인터럽트를 알리는 방식이다
 *  입력   : dev (pciDev_t*) - PCI 장치
 *           irq (IRQ_NUM_t) - IRQ 번호. 벡터는 irq + 32가 된다
 *  반환   : bool - 장치가 MSI를 지원하면 true
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : pci_getExtendedCapability(), printf(), pci_configRead(), GetAPICID(), pci_configWrite_dword(), pci_configWrite_word()
 */
bool pci_trySetMSIVector(pciDev_t* dev, IRQ_NUM_t irq)
{
    uint8_t xCP;
    if (pci_getExtendedCapability(dev, 5, &xCP))
    {
        printf("\nCapability for MSI found!"); // DEBUG

        uint8_t MESSAGEADDRLO;
        uint8_t MESSAGEADDRHI;
        uint8_t MESSAGEDATA;
        uint8_t MESSAGECONTROL;
        MESSAGECONTROL = xCP + 2; // Message Control (bit0: MSI on/off, bit7: 0: 32-bit-, 1: 64-bit-addresses)
        MESSAGEADDRLO = xCP + 4;  // Message Address

        uint16_t msiMessageControl = pci_configRead(dev, MESSAGECONTROL, 2); // xHCI spec, Figure 49 (5.2.6.1 MSI configuration)

        // [비트] 비트 7 : 64비트 주소를 쓰는 장치라 데이터 위치가 4바이트 뒤로 밀린다
        if (msiMessageControl & MSI_64BITADDR)
        {
            printf("\n64-bit-address");

            MESSAGEADDRHI = xCP + 8; // Message Upper Address
            MESSAGEDATA = xCP + 12;  // Message Data
        }
        else
        {
            printf("\n32-bit-address");

            MESSAGEADDRHI = 0;     // Does not exist
            MESSAGEDATA = xCP + 8; // Message Data
        }

        // Intel 3A, 10.11.1 Message Address Register Format:
        //   Bits 31-20 占폯hese bits contain a fixed value for interrupt messages (0FEEH).
        //   This value locates interrupts at the 1-MByte area with a base address of 4G 占�18M.
        //   All accesses to this region are directed as interrupt messages.
        //   Care must to be taken to ensure that no other device claims the region as I/O space.
        // [비트] 0xFEE00000 + 받을 코어의 APIC ID(비트 19~12)
        uint32_t address = 0xFEE00000 | GetAPICID() << 12;

        uint16_t data = irq + 32; // vector, edge
        // [비트] 예약된 비트(13~11)는 원래 값을 그대로 둔다
        data |= pci_configRead(dev, MESSAGEDATA, 2) & 0x3800; // "Reserved fields are not assumed to be any value. Software must preserve their contents on writes."

        pci_configWrite_dword(dev, MESSAGEADDRLO, address);
        if (MESSAGEADDRHI)
            pci_configWrite_dword(dev, MESSAGEADDRHI, 0);

        pci_configWrite_word(dev, MESSAGEDATA, data);
        return true;
    }
    printf("\nCapability for MSI not found!");
    return false;
}

/**
 *  인터럽트 선을 끄고 MSI를 켜기
 *
 *  입력   : dev (pciDev_t*) - PCI 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → xhci_install() → xhci_start() → xhci_startHC() → xhci_prepareEventRing() → pci_switchToMSI()
 *  호출하는 곳 : xhci_prepareEventRing()
 *  호출하는 함수 : pci_configRead(), pci_configWrite_word(), pci_getExtendedCapability()
 */
void pci_switchToMSI(pciDev_t* dev)
{
    // Disable legacy interrupt
    uint16_t cmd = pci_configRead(dev, PCI_COMMAND, 2);
    // [비트] 비트 10 : 예전 방식의 인터럽트 선을 쓰지 않는다
    pci_configWrite_word(dev, PCI_COMMAND, cmd | PCI_CMD_INTERRUPTDISABLE);

    // Get PCI capability for MSI
    uint8_t MSI_xCP = 0;
    pci_getExtendedCapability(dev, 5, &MSI_xCP);
    uint8_t MESSAGECONTROL = MSI_xCP + 2;

    // Enable the MSI interrupt mechanism by setting the MSI Enable flag in the MSI Capability Structure Message Control register
    uint16_t control = pci_configRead(dev, MESSAGECONTROL, 2);
    // [비트] 비트 0 : MSI 사용
    pci_configWrite_word(dev, MESSAGECONTROL, control | MSI_ENABLED);
}

/**
 *  장치 레지스터의 물리 주소를 페이지 테이블에 넣기
 *
 *  기능   : 부트로더가 매핑하지 않은 높은 주소(64비트 BAR 등)를 쓰기 전에 부른다. 이미 매핑되어 있으면 그대로 둔다
 *           2MB 페이지를 캐시 없이 물리 주소와 같은 가상 주소에 만든다
 *  입력   : physBase (uintptr_t) - 물리 주소
 *           byteSize (size_t) - 크기 (2MB보다 작으면 2MB)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_Init() → pci_mapMMIO()
 *           또는 드라이버(.sys) → [gs_ntExports] dk_MmMapIoSpace() → pci_mapMMIO()
 *  호출하는 곳 : pci_aquireMemoryForMMIO(), HDA_InstallDevice(), RegionAccess(), dk_MmMapIoSpace(), AMD_SI_Init(), AMD_SI_TestOpen(), I915_KBL_Init(), I2C_Touchpad_Init() 외 4곳
 *  호출하는 함수 : ReadCr3, AllocateMemory(), memset()
 */
void pci_mapMMIO(uintptr_t physBase, size_t byteSize)
{
    // BootMain.c pre-maps 0..64GB (0x0 .. 0x1000000000ULL). Dynamically map any 64-bit MMIO BAR >= 64GB!
    if (physBase < 0x1000000ULL)
        return;

    if (byteSize < 0x200000ULL)
        byteSize = 0x200000ULL;

    // [비트] 아래 21비트를 지워 2MB 경계로 내린다
    uint64_t start2M = ((uint64_t)physBase) & ~0x1FFFFFULL;
    // [비트] 끝 주소는 2MB 경계로 올린다
    uint64_t end2M   = (((uint64_t)physBase) + byteSize + 0x1FFFFFULL) & ~0x1FFFFFULL;
    // [비트] CR3의 아래 12비트는 플래그이므로 지운다
    uint64_t* pml4   = (uint64_t*)(uintptr_t)(ReadCr3() & ~0xFFFULL);
    uint64_t addr;

    for (addr = start2M; addr < end2M; addr += 0x200000ULL)
    {
        // [비트] 비트 47~39 : PML4 번호 (512칸)
        uint64_t pml4Idx = (addr >> 39) & 0x1FFULL;
        // [비트] 비트 38~30 : PDPT 번호
        uint64_t pdptIdx = (addr >> 30) & 0x1FFULL;
        // [비트] 비트 29~21 : PD 번호
        uint64_t pdIdx   = (addr >> 21) & 0x1FFULL;

        // [비트] 비트 0(P)이 0이면 아래 단계의 표가 없다
        if (!(pml4[pml4Idx] & 0x01ULL))
        {
            uint8_t* raw = (uint8_t*)AllocateMemory(4096 + 4096);
            if (!raw) return;
            // [비트] 4KB 경계로 맞춘다
            uint64_t* newPdpt = (uint64_t*)(((uintptr_t)raw + 4095ULL) & ~4095ULL);
            memset(newPdpt, 0, 4096);
            // [비트] 7 = P(있음) + R/W(쓰기) + U/S(유저)
            pml4[pml4Idx] = ((uint64_t)(uintptr_t)newPdpt) | 0x07ULL; // P | RW | US
        }
        // [비트] 비트 51~12가 다음 표의 주소다
        uint64_t* pdpt = (uint64_t*)(uintptr_t)(pml4[pml4Idx] & 0x000FFFFFFFFFF000ULL);
        // [비트] 비트 7(PS)이 켜진 1GB 페이지면 이미 매핑되어 있다
        if ((pdpt[pdptIdx] & 0x01ULL) && (pdpt[pdptIdx] & 0x80ULL)) continue;

        // [비트] 다음 단계의 표도 없으면 만든다
        if (!(pdpt[pdptIdx] & 0x01ULL))
        {
            uint8_t* raw = (uint8_t*)AllocateMemory(4096 + 4096);
            if (!raw) return;
            // [비트] 4KB 경계로 맞춘다
            uint64_t* newPd = (uint64_t*)(((uintptr_t)raw + 4095ULL) & ~4095ULL);
            memset(newPd, 0, 4096);
            // [비트] 7 = P + R/W + U/S
            pdpt[pdptIdx] = ((uint64_t)(uintptr_t)newPd) | 0x07ULL; // P | RW | US
        }
        // [비트] 비트 51~12가 다음 표의 주소다
        uint64_t* pd = (uint64_t*)(uintptr_t)(pdpt[pdptIdx] & 0x000FFFFFFFFFF000ULL);
        // [비트] 이미 매핑된 2MB 페이지는 건드리지 않는다
        if (pd[pdIdx] & 0x01ULL) continue;

        // 2MB huge page, uncacheable MMIO (P | RW | US | PWT | PCD | PS)
        // [비트] 0x9F = P + R/W + U/S + PWT(비트 3) + PCD(비트 4, 캐시 안 함) + PS(비트 7, 2MB)
        pd[pdIdx] = addr | 0x9FULL;
    }

    // Flush TLB
    {
        uint64_t cr3Val = (uint64_t)ReadCr3();
        __asm__ volatile("mov %0, %%cr3" : : "r"(cr3Val) : "memory");
    }
}

/**
 *  BAR의 메모리를 쓸 수 있게 하기
 *
 *  입력   : bar (pciBar_t*) - 장치의 BAR
 *  반환   : void* - 레지스터의 시작 주소. 메모리 방식이 아니거나 비었으면 0
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → xhci_install() → pci_aquireMemoryForMMIO()
 *  호출하는 곳 : ehci_install(), ohci_install(), xhci_install()
 *  호출하는 함수 : pci_mapMMIO()
 */
void* pci_aquireMemoryForMMIO(pciBar_t* bar)
{
    if (!bar || bar->memoryType != PCI_MMIO || bar->baseAddress == 0)
        return 0;
    pci_mapMMIO(bar->baseAddress, bar->memorySize);
    return (void*)bar->baseAddress;
}

static BOOL pciVisitedBus[256];

/**
 *  부팅 화면에 지금 시작하는 장치의 번호 표시
 *
 *  기능   : 화면이 멈췄을 때 어떤 장치에서 멈췄는지 알 수 있다. 창 화면이 시작된 뒤에는 그리지 않는다
 *  입력   : driver (unsigned) - 드라이버 종류 (2 = USB, 4 = AHCI)
 *           dev (const pciDev_t*) - PCI 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → pci_trace_device()
 *  호출하는 곳 : pci_installDevices()
 *  호출하는 함수 : GetWindowManager(), GetUEFIBootInfo(), UEFIBootTraceDigit()
 */
static void pci_trace_device(unsigned driver, const pciDev_t* dev)
{
    if (GetWindowManager()->pbDrawBitmap) return;       // the desktop is on the screen already
    const UEFIBOOTINFO* info = GetUEFIBootInfo();
    // [비트] 두 자리 16진수로 보여 주려고 위 4비트와 아래 4비트로 나눈다
    unsigned fields[] = {driver, dev->bus >> 4, dev->bus & 15, dev->device >> 4,
                         // [비트] 아래 4비트
                         dev->device & 15, dev->func, dev->interfaceID >> 4, dev->interfaceID & 15};
    for (unsigned i = 0; i < sizeof(fields) / sizeof(fields[0]); i++)
        UEFIBootTraceDigit(info, 16 + 22 * i, 88, fields[i], 0x00FFFFFFU);
}

/**
 *  버스 하나의 장치 모두 찾기
 *
 *  기능   : 장치마다 종류, BAR의 주소와 크기, 추가 기능 목록을 읽어 pci_devices에 넣는다. 브리지를 만나면 그 아래 버스도 훑는다
 *  입력   : bus (uint8_t) - 버스 번호 (0~255)
 *           counter (int64_t*) - 찾은 장치의 수
 *  출력   : counter (int64_t*) - 찾은 장치의 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → pci_scan() → pci_scanBus()
 *  호출하는 곳 : pci_scan()
 *  호출하는 함수 : config_read(), list_alloc_elem(), pci_configRead(), printf(), cli(), pci_configWrite_word(), pci_configWrite_dword(), sti(), list_construct(), list_append(), list_append_elem()
 */
void pci_scanBus(uint8_t bus, int64_t* counter)
{
    if (pciVisitedBus[bus]) return;
    pciVisitedBus[bus] = TRUE;
	uint8_t device;
    for (device = 0; device < PCIDEVICES; ++device)
    {
        uint8_t headerType = config_read(bus, device, 0, PCI_HEADERTYPE, 1);
        uint8_t funcCount = PCIFUNCS;
        // [비트] 비트 7이 0이면 기능이 하나뿐인 장치다
        if (!(headerType & 0x80)) // Bit 7 in header type (Bit 23-16) --> multifunctional
        {
            funcCount = 1; // --> not multifunctional, only function 0 used
        }
        uint8_t func;
        for (func = 0; func < funcCount; ++func)
        {
            uint16_t vendorID = config_read(bus, device, func, PCI_VENDOR_ID, 2);
            if (vendorID != 0xFFFF)
            {
                element* elem = list_alloc_elem(sizeof(pciDev_t), "pciDev_t");
                if (!elem) return;
                pciDev_t* PCIdev = elem->data;

                PCIdev->bus = bus;
                PCIdev->device = device;
                PCIdev->func = func;

                PCIdev->data = 0;
                PCIdev->vendorID = vendorID;
                PCIdev->deviceID = pci_configRead(PCIdev, PCI_DEVICE_ID, 2);
                PCIdev->classID = pci_configRead(PCIdev, PCI_CLASS, 1);
                PCIdev->subclassID = pci_configRead(PCIdev, PCI_SUBCLASS, 1);
                PCIdev->interfaceID = pci_configRead(PCIdev, PCI_INTERFACE, 1);
                PCIdev->revID = pci_configRead(PCIdev, PCI_REVISION, 1);
                PCIdev->irq = pci_configRead(PCIdev, PCI_IRQLINE, 1);
                PCIdev->interruptPin = pci_configRead(PCIdev, PCI_IRQPIN, 1);

                if ((PCIdev->classID == 0x06) && (PCIdev->subclassID == 0x04))
                {
                    uint8_t secondaryBus = pci_configRead(PCIdev, PCI_SECONDARY, 1);
                    printf("\nPCI-to-PCI Bridge Device, secondary bus: %u", secondaryBus);
                    uint8_t subordinateBus = pci_configRead(PCIdev, 0x1A, 1);
                    if (secondaryBus != 0)
                    {
                        uint8_t endBus = (subordinateBus >= secondaryBus) ? subordinateBus : secondaryBus;
                        for (uint16_t b = secondaryBus; b <= endBus; b++)
                            pci_scanBus((uint8_t)b, counter);
                    }
                }
                else if ((PCIdev->classID == 0x06) && (PCIdev->subclassID == 0x01 || PCIdev->subclassID == 0x02) && (PCIdev->interfaceID == 0x00))
                {
                    uint32_t irqABCD = pci_configRead(PCIdev, PCI_IRQ_ABCD, 4);
                    uint32_t irqEFGH = pci_configRead(PCIdev, PCI_IRQ_EFGH, 4);

                     printf("\nPCI-to-(E)ISA-Bridge Device: #A %d  #B %d  #C %d  #D %d",
                        BYTE1(irqABCD), BYTE2(irqABCD), BYTE3(irqABCD), BYTE4(irqABCD));
                    printf("\nPCI-to-(E)ISA-Bridge Device: #E %d  #F %d  #G %d  #H %d",
                        BYTE1(irqEFGH), BYTE2(irqEFGH), BYTE3(irqEFGH), BYTE4(irqEFGH));

 //                   ipc_setTaskWorkingNode("PrettyOS/PCI/ISABridge", true);
/*                    int64_t irqA = BYTE1(irqABCD); ipc_setInt(">/irqA", &irqA, IPC_UINT);
                    int64_t irqB = BYTE2(irqABCD); ipc_setInt(">/irqB", &irqB, IPC_UINT);
                    int64_t irqC = BYTE3(irqABCD); ipc_setInt(">/irqC", &irqC, IPC_UINT);
                    int64_t irqD = BYTE4(irqABCD); ipc_setInt(">/irqD", &irqD, IPC_UINT);
                    int64_t irqE = BYTE1(irqEFGH); ipc_setInt(">/irqE", &irqE, IPC_UINT);
                    int64_t irqF = BYTE2(irqEFGH); ipc_setInt(">/irqF", &irqF, IPC_UINT);
                    int64_t irqG = BYTE3(irqEFGH); ipc_setInt(">/irqG", &irqG, IPC_UINT);
                    int64_t irqH = BYTE4(irqEFGH); ipc_setInt(">/irqH", &irqH, IPC_UINT);*/
                }

                // Read BARs (supports both 32-bit and 64-bit MMIO BARs under UEFI/OVMF)
                uint8_t i = 0;
                for (i = 0; i < 6; i++)
                {
                    // [비트] 브리지(종류 1)는 BAR가 2개, 일반 장치는 6개다
                    if (i < 2 || !(headerType & 0x01)) // Devices with header type 0x00 have 6 bars
                    {
                        uint32_t rawLo = pci_configRead(PCIdev, PCI_BAR0 + i * 4, 4);
                        // [비트] 비트 0 : 1이면 I/O 포트, 0이면 메모리
                        bool isIO   = (rawLo & 0x01) != 0;
                        // [비트] 비트 2~1이 2면 64비트 주소라 BAR 두 개를 함께 쓴다
                        bool is64   = (!isIO) && (((rawLo >> 1) & 0x03) == 0x02) && (i + 1 < 6);
                        uint32_t rawHi = is64 ? pci_configRead(PCIdev, PCI_BAR0 + (i + 1) * 4, 4) : 0;

                        if (is64)
                        {
                            // [비트] 두 BAR를 합치고 아래 4비트(종류)는 버린다
                            uint64_t fullBase = ((uint64_t)rawHi << 32) | (uint64_t)(rawLo & 0xFFFFFFF0U);
                            if (fullBase != 0)
                            {
                                cli();
                                uint16_t origCmd = (uint16_t)pci_configRead(PCIdev, PCI_COMMAND, 2);
                                // [비트] 크기를 재는 동안 장치가 응답하지 않게 I/O와 메모리 사용을 끈다
                                pci_configWrite_word(PCIdev, PCI_COMMAND, origCmd & ~(PCI_CMD_IO | PCI_CMD_MMIO));
                                pci_configWrite_dword(PCIdev, PCI_BAR0 + 4 * i, 0xFFFFFFFFU);
                                pci_configWrite_dword(PCIdev, PCI_BAR0 + 4 * (i + 1), 0xFFFFFFFFU);
                                // [비트] 모두 1을 쓴 뒤 읽으면 쓸 수 있는 비트만 1로 남는다
                                uint32_t szLo = pci_configRead(PCIdev, PCI_BAR0 + 4 * i, 4) & 0xFFFFFFF0U;
                                uint32_t szHi = pci_configRead(PCIdev, PCI_BAR0 + 4 * (i + 1), 4);
                                pci_configWrite_dword(PCIdev, PCI_BAR0 + 4 * i, rawLo);
                                pci_configWrite_dword(PCIdev, PCI_BAR0 + 4 * (i + 1), rawHi);
                                pci_configWrite_word(PCIdev, PCI_COMMAND, origCmd);
                                sti();

                                // [비트] 위와 아래 32비트를 합친다
                                uint64_t szMask = ((uint64_t)szHi << 32) | (uint64_t)szLo;
                                PCIdev->bar[i].baseAddress = (uintptr_t)fullBase;
                                // [비트] 뒤집고 1을 더하면 크기가 된다
                                PCIdev->bar[i].memorySize  = (szMask != 0) ? (size_t)((~szMask) + 1ULL) : 0x10000;
                                PCIdev->bar[i].memoryType  = PCI_MMIO;
                            }
                            else
                            {
                                PCIdev->bar[i].baseAddress = 0;
                                PCIdev->bar[i].memorySize  = 0;
                                PCIdev->bar[i].memoryType  = PCI_INVALIDBAR;
                            }
                            // Upper 32-bit slot of a 64-bit BAR is not an independent BAR
                            PCIdev->bar[i + 1].baseAddress = 0;
                            PCIdev->bar[i + 1].memorySize  = 0;
                            PCIdev->bar[i + 1].memoryType  = PCI_INVALIDBAR;
                            i++;
                        }
                        else if (rawLo != 0) // Valid 32-bit MMIO or I/O BAR
                        {
                            uint32_t mask = isIO ? 0xFFFCU : 0xFFFFFFF0U;
                            PCIdev->bar[i].memoryType = isIO ? PCI_IO : PCI_MMIO;

                            cli();
                            uint16_t origCmd = (uint16_t)pci_configRead(PCIdev, PCI_COMMAND, 2);
                            // [비트] 크기를 재는 동안 I/O와 메모리 사용을 끈다
                            pci_configWrite_word(PCIdev, PCI_COMMAND, origCmd & ~(PCI_CMD_IO | PCI_CMD_MMIO));
                            // [비트] 주소 비트를 모두 1로 쓴다
                            pci_configWrite_dword(PCIdev, PCI_BAR0 + 4 * i, mask | rawLo);
                            // [비트] 0으로 읽힌 주소 비트의 수가 크기를 알려 준다
                            PCIdev->bar[i].memorySize = ((~pci_configRead(PCIdev, PCI_BAR0 + 4 * i, 4) & mask) | (~mask & 0x0F)) + 1;
                            pci_configWrite_dword(PCIdev, PCI_BAR0 + 4 * i, rawLo);
                            pci_configWrite_word(PCIdev, PCI_COMMAND, origCmd);
                            sti();

                            // [비트] 종류 비트를 지운 시작 주소
                            PCIdev->bar[i].baseAddress = (uintptr_t)(rawLo & mask);
                            if (PCIdev->bar[i].baseAddress == 0)
                                PCIdev->bar[i].memoryType = PCI_INVALIDBAR;
                        }
                        else
                        {
                            PCIdev->bar[i].baseAddress = 0;
                            PCIdev->bar[i].memorySize  = 0;
                            PCIdev->bar[i].memoryType  = PCI_INVALIDBAR;
                        }
                    }
                    else
                    {
                        PCIdev->bar[i].baseAddress = 0;
                        PCIdev->bar[i].memorySize  = 0;
                        PCIdev->bar[i].memoryType  = PCI_INVALIDBAR;
                    }
                }

                list_construct(&PCIdev->extendedCapabilities);
                uint16_t pciStatusRegister = pci_configRead(PCIdev, PCI_STATUS, 2);
                // [비트] 비트 4 : 추가 기능 목록이 있다
                if (pciStatusRegister & PCI_STS_CAPABILITIESLIST) // capabilities list exists -> read it
                {
                    uint8_t xCP = pci_configRead(PCIdev, PCI_CAPLIST, 1);

                    // Conventional capabilities occupy aligned offsets 0x40 through 0xFC.
                    QWORD seenCapabilities = 0;
                    // [비트] 목록의 위치는 0x40~0xFC의 4의 배수여야 한다
                    while (xCP >= 0x40 && xCP <= 0xFC && !(xCP & 3))
                    {
                        // [비트] 위치마다 한 비트를 정해
                        QWORD bit = 1ULL << (xCP / 4);
                        // [비트] 같은 곳에 다시 오면(끝없이 도는 목록) 멈춘다
                        if (seenCapabilities & bit) break;
                        // [비트] 지나온 위치로 표시한다
                        seenCapabilities |= bit;
                        uint8_t xCP_id = pci_configRead(PCIdev, xCP, 1);
                        // [비트] 아래 바이트 = 기능 번호, 위 바이트 = 위치
                        list_append(&PCIdev->extendedCapabilities, (void*)(uintptr_t)(xCP_id | (xCP << 8)));

                        xCP = pci_configRead(PCIdev, xCP + 1, 1);
                    }
                }

                list_append_elem(&pci_devices, elem);
/*
                // Fill IPC
                char path[30];
                snprintf(path, 30, "PrettyOS/PCI/%u", (uint32_t)*counter);
                ipc_setTaskWorkingNode(path, true);

                int64_t Bus = bus;
                ipc_setInt(">/Bus", &Bus, IPC_QWORD);

                int64_t Device = device;
                ipc_setInt(">/Device", &Device, IPC_QWORD);

                int64_t Function = func;
                ipc_setInt(">/Function", &Function, IPC_QWORD);

                int64_t Irq = PCIdev->irq;
                ipc_setInt(">/IRQ", &Irq, IPC_UINT);

                int64_t Irqp = PCIdev->interruptPin;
                ipc_setInt(">/InterruptPin", &Irqp, IPC_UINT);

                int64_t VendorID = PCIdev->vendorID;
                ipc_setInt(">/VendorID", &VendorID, IPC_QWORD);

                int64_t DeviceID = PCIdev->deviceID;
                ipc_setInt(">/DeviceID", &DeviceID, IPC_QWORD);

                int64_t ClassID = PCIdev->classID;
                ipc_setInt(">/ClassID", &ClassID, IPC_QWORD);

                int64_t SubclassID = PCIdev->subclassID;
                ipc_setInt(">/SubclassID", &SubclassID, IPC_QWORD);

                int64_t InterfaceID = PCIdev->interfaceID;
                ipc_setInt(">/InterfaceID", &InterfaceID, IPC_QWORD);
*/
              #ifdef _DIAGNOSIS_
                if (PCIdev->irq != 255)
                {
                    printf("%d:%d.%d\t%d", PCIdev->bus, PCIdev->device, PCIdev->func, PCIdev->irq);
                    printf("\tvend: %xh, dev: %xh", PCIdev->vendorID, PCIdev->deviceID);
                }
              #endif
                (*counter)++;
            } // if pciVendor
        } // for function
    } // for device
}

/**
 *  모든 PCI 장치 찾기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → pci_scan()
 *  호출하는 곳 : CheckPciDriver(), Main()
 *  호출하는 함수 : printf(), memset(), pci_scanBus()
 */
void pci_scan(void)
{
    printf("\n   => PCI devices:\n");
    int64_t counter = 0;
    memset(pciVisitedBus, 0, sizeof(pciVisitedBus));
    pci_scanBus(0, &counter); // Scan always bus 0, all others will be scanned recursively, if PCI-to-PCI bridges are found
    printf("--------------------------------------------------------------------------------\n");
}

/**
 *  디스크를 읽는 데 필요한 장치만 시작하기
 *
 *  기능   : USB 컨트롤러, AHCI(SATA), NVMe
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices()
 *  호출하는 곳 : CheckPciDriver(), BootDevices()
 *  호출하는 함수 : printf(), pci_trace_device(), usb_hc_install(), ahca_installDevice(), nvme_installDevice()
 */
void pci_installDevices(void)
{
    // Install device drivers
	element* elem;
    for (elem = pci_devices.head; elem; elem = elem->next)
    {
        pciDev_t* PCIdev = elem->data;
        printf("   => PCI devices:\n");
        if (PCIdev->classID == 0x0C && PCIdev->subclassID == 0x03)      // USB Host Controller
        {
        	pci_trace_device(2, PCIdev);
            usb_hc_install(PCIdev);
        }
        else if (PCIdev->classID == 0x01 && PCIdev->subclassID == 0x06) // SATA
        {
        	pci_trace_device(4, PCIdev);
            ahca_installDevice(PCIdev);
        }
        else if (PCIdev->classID == 0x01 && PCIdev->subclassID == 0x08) // NVMe SSD
        {
            nvme_installDevice(PCIdev);
        }
 /*       else if (PCIdev->classID == 0x03)  // Graphics Adapter
            vga_installPCIDevice(PCIdev);
        else if(PCIdev->classID == 0x04 && PCIdev->subclassID == 0x01)  // Multimedia Controller Audio
            audio_installDevice(PCIdev);*/

    }
}

/**
 *  PCI 장치를 찾고 디스크 컨트롤러 시작하기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : pci_scan(), pci_installDevices()
 */
void CheckPciDriver()
{
	 pci_scan();
	 pci_installDevices();
}


/**
 *  제조사와 장치 번호로 찾기
 *
 *  입력   : vendor (unsigned short) - 제조사 번호
 *           device (unsigned short) - 장치 번호
 *  반환   : pciDev_t* - 장치, 없으면 0
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_Init() → pcidev_find()
 *  호출하는 곳 : AMD_SI_Init(), table_on(), I915_KBL_Init(), pcnet32_detect()
 */
pciDev_t *pcidev_find (unsigned short vendor, unsigned short device)
{
	element* elem;
	for (elem = pci_devices.head; elem; elem = elem->next)
	{
	    pciDev_t* PCIdev = elem->data;

	    if(PCIdev->vendorID == vendor &&
    		PCIdev->deviceID == device)

    	return PCIdev;
	}

	return 0;
}

