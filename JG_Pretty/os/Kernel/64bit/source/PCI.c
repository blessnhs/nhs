/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss f占� die Verwendung dieses Sourcecodes siehe unten
*/

#include "UEFIBootTrace.h"
#include "pci.h"
#include "usb/list2.h"
#include "Synchronization.h"
#include "AssemblyUtility.h"
#include "DynamicMemory.h"
#include "utility.h"
#include "storage/ahci.h"
#include "NETWORK/pcnet32.h"
#include "AUDIO/ac97.h"
#include "AUDIO/hda.h"
#include "STORAGE/nvme.h"
#include "NETWORK/e1000.h"
#include "NETWORK/rtl8169.h"
#include "DebugLog.h"

list_t pci_devices = list_init();
static  MUTEX pci_mutex;

void pci_analyzeHostSystemError(pciDev_t* pciDev)
{
    // check pci status register of the device
    uint16_t pciStatus = pci_configRead(pciDev, PCI_STATUS, 2);

    Printf("\nPCI status word: %xh\n", pciStatus);
    // bits 0...2 reserved
    if (pciStatus & PCI_STS_INTERRUPTSTATUS)       Printf("Interrupt Status\n");
    if (pciStatus & PCI_STS_CAPABILITIESLIST)      Printf("Capabilities List\n");
    if (pciStatus & PCI_STS_66MHZCAPABLE)          Printf("66 MHz Capable\n");
    // bit 6 reserved
    if (pciStatus & PCI_STS_FASTBACKTOBACKCAPABLE) Printf("Fast Back-to-Back Transactions Capable\n");
    if (pciStatus & PCI_STS_MASTERDATAPARITYERROR) Printf("Master Data Parity Error\n");
    // DEVSEL Timing: bits 10:9
    if (pciStatus & PCI_STS_SIGNALEDTARGETABORT)   Printf("Signalled Target-Abort\n");
    if (pciStatus & PCI_STS_RECEIVEDTARGETABORT)   Printf("Received Target-Abort\n");
    if (pciStatus & PCI_STS_RECEIVEDMASTERABORT)   Printf("Received Master-Abort\n");
    if (pciStatus & PCI_STS_SIGNALEDSYSTEMERROR)   Printf("Signalled System Error\n");
    if (pciStatus & PCI_STS_DETECTEDPARITYERROR)   Printf("Detected Parity Error\n");
}

static uint32_t config_read(uint8_t bus, uint8_t device, uint8_t func, uint8_t reg_off, uint8_t length)
{
    uint8_t reg    = reg_off & 0xFC;     // bit mask: 11111100b
    uint8_t offset = reg_off % 0x04;     // remainder of modulo operation provides offset

    Lock(&pci_mutex);
    OutPortDWord(PCI_CONFIGURATION_ADDRESS,
             0x80000000
             | (bus    << 16)
             | (device << 11)
             | (func   <<  8)
             |  reg);

    // use offset to find searched content
    uint32_t readVal = InPortDWord(PCI_CONFIGURATION_DATA) >> (8 * offset);
    Unlock(&pci_mutex);

    switch (length)
    {
        case 1:
            readVal &= 0x000000FF;
            break;
        case 2:
            readVal &= 0x0000FFFF;
            break;
        case 4:
            readVal &= 0xFFFFFFFF;
            break;
    }
    return readVal;
}

static void config_write_byte(uint8_t bus, uint8_t device, uint8_t func, uint8_t reg, uint8_t val)
{
    Lock(&pci_mutex);
    OutPortDWord(PCI_CONFIGURATION_ADDRESS,
             0x80000000
             | (bus     << 16)
             | (device  << 11)
             | (func    <<  8)
             | (reg & 0xFC));

    OutPortByte(PCI_CONFIGURATION_DATA + (reg & 0x03), val);
    Unlock(&pci_mutex);
}

static void config_write_word(uint8_t bus, uint8_t device, uint8_t func, uint8_t reg, uint16_t val)
{
    Lock(&pci_mutex);
    OutPortDWord(PCI_CONFIGURATION_ADDRESS,
             0x80000000
             | (bus     << 16)
             | (device  << 11)
             | (func    <<  8)
             | (reg & 0xFC));

    OutPortWord(PCI_CONFIGURATION_DATA + (reg & 0x02), val);
    Unlock(&pci_mutex);
}

static void config_write_dword(uint8_t bus, uint8_t device, uint8_t func, uint8_t reg, uint32_t val)
{
    Lock(&pci_mutex);
    OutPortDWord(PCI_CONFIGURATION_ADDRESS,
             0x80000000
             | (bus     << 16)
             | (device  << 11)
             | (func    <<  8)
             | (reg & 0xFC));

    OutPortDWord(PCI_CONFIGURATION_DATA, val);
    Unlock(&pci_mutex);
}

uint32_t pci_configRead(pciDev_t* pciDev, uint8_t reg_off, uint8_t length)
{
    return config_read(pciDev->bus, pciDev->device, pciDev->func, reg_off, length);
}

void pci_configWrite_byte(pciDev_t* pciDev, uint8_t reg, uint8_t  val)
{
    config_write_byte(pciDev->bus, pciDev->device, pciDev->func, reg, val);
}

void pci_configWrite_word(pciDev_t* pciDev, uint8_t reg, uint16_t val)
{
    config_write_word(pciDev->bus, pciDev->device, pciDev->func, reg, val);
}

void pci_configWrite_dword(pciDev_t* pciDev, uint8_t reg, uint32_t val)
{
    config_write_dword(pciDev->bus, pciDev->device, pciDev->func, reg, val);
}


bool pci_deviceSentInterrupt(pciDev_t* dev)
{
    uint16_t statusRegister = pci_configRead(dev, PCI_STATUS, 2);
    return (statusRegister & PCI_STS_INTERRUPTSTATUS);
}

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


bool pci_trySetMSIVector(pciDev_t* dev, IRQ_NUM_t irq)
{
    uint8_t xCP;
    if (pci_getExtendedCapability(dev, 5, &xCP))
    {
        Printf("\nCapability for MSI found!"); // DEBUG

        uint8_t MESSAGEADDRLO;
        uint8_t MESSAGEADDRHI;
        uint8_t MESSAGEDATA;
        uint8_t MESSAGECONTROL;
        MESSAGECONTROL = xCP + 2; // Message Control (bit0: MSI on/off, bit7: 0: 32-bit-, 1: 64-bit-addresses)
        MESSAGEADDRLO = xCP + 4;  // Message Address

        uint16_t msiMessageControl = pci_configRead(dev, MESSAGECONTROL, 2); // xHCI spec, Figure 49 (5.2.6.1 MSI configuration)

        if (msiMessageControl & MSI_64BITADDR)
        {
            Printf("\n64-bit-address");

            MESSAGEADDRHI = xCP + 8; // Message Upper Address
            MESSAGEDATA = xCP + 12;  // Message Data
        }
        else
        {
            Printf("\n32-bit-address");

            MESSAGEADDRHI = 0;     // Does not exist
            MESSAGEDATA = xCP + 8; // Message Data
        }

        // Intel 3A, 10.11.1 Message Address Register Format:
        //   Bits 31-20 占폯hese bits contain a fixed value for interrupt messages (0FEEH).
        //   This value locates interrupts at the 1-MByte area with a base address of 4G 占�18M.
        //   All accesses to this region are directed as interrupt messages.
        //   Care must to be taken to ensure that no other device claims the region as I/O space.
        uint32_t address = 0xFEE00000 | GetAPICID() << 12;

        uint16_t data = irq + 32; // vector, edge
        data |= pci_configRead(dev, MESSAGEDATA, 2) & 0x3800; // "Reserved fields are not assumed to be any value. Software must preserve their contents on writes."

        pci_configWrite_dword(dev, MESSAGEADDRLO, address);
        if (MESSAGEADDRHI)
            pci_configWrite_dword(dev, MESSAGEADDRHI, 0);

        pci_configWrite_word(dev, MESSAGEDATA, data);
        return true;
    }
    Printf("\nCapability for MSI not found!");
    return false;
}

void pci_switchToMSI(pciDev_t* dev)
{
    // Disable legacy interrupt
    uint16_t cmd = pci_configRead(dev, PCI_COMMAND, 2);
    pci_configWrite_word(dev, PCI_COMMAND, cmd | PCI_CMD_INTERRUPTDISABLE);

    // Get PCI capability for MSI
    uint8_t MSI_xCP = 0;
    pci_getExtendedCapability(dev, 5, &MSI_xCP);
    uint8_t MESSAGECONTROL = MSI_xCP + 2;

    // Enable the MSI interrupt mechanism by setting the MSI Enable flag in the MSI Capability Structure Message Control register
    uint16_t control = pci_configRead(dev, MESSAGECONTROL, 2);
    pci_configWrite_word(dev, MESSAGECONTROL, control | MSI_ENABLED);
}

void pci_mapMMIO(uintptr_t physBase, size_t byteSize)
{
    // BootMain.c pre-maps 0..64GB (0x0 .. 0x1000000000ULL). Dynamically map any 64-bit MMIO BAR >= 64GB!
    if (physBase < 0x1000000ULL)
        return;

    if (byteSize < 0x200000ULL)
        byteSize = 0x200000ULL;

    uint64_t start2M = ((uint64_t)physBase) & ~0x1FFFFFULL;
    uint64_t end2M   = (((uint64_t)physBase) + byteSize + 0x1FFFFFULL) & ~0x1FFFFFULL;
    uint64_t* pml4   = (uint64_t*)(uintptr_t)(ReadCr3() & ~0xFFFULL);
    uint64_t addr;

    for (addr = start2M; addr < end2M; addr += 0x200000ULL)
    {
        uint64_t pml4Idx = (addr >> 39) & 0x1FFULL;
        uint64_t pdptIdx = (addr >> 30) & 0x1FFULL;
        uint64_t pdIdx   = (addr >> 21) & 0x1FFULL;

        if (!(pml4[pml4Idx] & 0x01ULL))
        {
            uint8_t* raw = (uint8_t*)AllocateMemory(4096 + 4096);
            if (!raw) return;
            uint64_t* newPdpt = (uint64_t*)(((uintptr_t)raw + 4095ULL) & ~4095ULL);
            MemSet(newPdpt, 0, 4096);
            pml4[pml4Idx] = ((uint64_t)(uintptr_t)newPdpt) | 0x07ULL; // P | RW | US
        }
        uint64_t* pdpt = (uint64_t*)(uintptr_t)(pml4[pml4Idx] & 0x000FFFFFFFFFF000ULL);
        if ((pdpt[pdptIdx] & 0x01ULL) && (pdpt[pdptIdx] & 0x80ULL)) continue;

        if (!(pdpt[pdptIdx] & 0x01ULL))
        {
            uint8_t* raw = (uint8_t*)AllocateMemory(4096 + 4096);
            if (!raw) return;
            uint64_t* newPd = (uint64_t*)(((uintptr_t)raw + 4095ULL) & ~4095ULL);
            MemSet(newPd, 0, 4096);
            pdpt[pdptIdx] = ((uint64_t)(uintptr_t)newPd) | 0x07ULL; // P | RW | US
        }
        uint64_t* pd = (uint64_t*)(uintptr_t)(pdpt[pdptIdx] & 0x000FFFFFFFFFF000ULL);
        if (pd[pdIdx] & 0x01ULL) continue;

        // 2MB huge page, uncacheable MMIO (P | RW | US | PWT | PCD | PS)
        pd[pdIdx] = addr | 0x9FULL;
    }

    // Flush TLB
    {
        uint64_t cr3Val = (uint64_t)ReadCr3();
        __asm__ volatile("mov %0, %%cr3" : : "r"(cr3Val) : "memory");
    }
}

void* pci_aquireMemoryForMMIO(pciBar_t* bar)
{
    if (!bar || bar->memoryType != PCI_MMIO || bar->baseAddress == 0)
        return 0;
    pci_mapMMIO(bar->baseAddress, bar->memorySize);
    return (void*)bar->baseAddress;
}

static BOOL pciVisitedBus[256];

static void pci_trace_device(unsigned driver, const pciDev_t* dev)
{
    const UEFIBOOTINFO* info = GetUEFIBootInfo();
    unsigned fields[] = {driver, dev->bus >> 4, dev->bus & 15, dev->device >> 4,
                         dev->device & 15, dev->func, dev->interfaceID >> 4, dev->interfaceID & 15};
    for (unsigned i = 0; i < sizeof(fields) / sizeof(fields[0]); i++)
        UEFIBootTraceDigit(info, 16 + 22 * i, 88, fields[i], 0x00FFFFFFU);
}

void pci_scanBus(uint8_t bus, int64_t* counter)
{
    if (pciVisitedBus[bus]) return;
    pciVisitedBus[bus] = TRUE;
	uint8_t device;
    for (device = 0; device < PCIDEVICES; ++device)
    {
        uint8_t headerType = config_read(bus, device, 0, PCI_HEADERTYPE, 1);
        uint8_t funcCount = PCIFUNCS;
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
                    Printf("\nPCI-to-PCI Bridge Device, secondary bus: %u", secondaryBus);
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

                     Printf("\nPCI-to-(E)ISA-Bridge Device: #A %d  #B %d  #C %d  #D %d",
                        BYTE1(irqABCD), BYTE2(irqABCD), BYTE3(irqABCD), BYTE4(irqABCD));
                    Printf("\nPCI-to-(E)ISA-Bridge Device: #E %d  #F %d  #G %d  #H %d",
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
                    if (i < 2 || !(headerType & 0x01)) // Devices with header type 0x00 have 6 bars
                    {
                        uint32_t rawLo = pci_configRead(PCIdev, PCI_BAR0 + i * 4, 4);
                        bool isIO   = (rawLo & 0x01) != 0;
                        bool is64   = (!isIO) && (((rawLo >> 1) & 0x03) == 0x02) && (i + 1 < 6);
                        uint32_t rawHi = is64 ? pci_configRead(PCIdev, PCI_BAR0 + (i + 1) * 4, 4) : 0;

                        if (is64)
                        {
                            uint64_t fullBase = ((uint64_t)rawHi << 32) | (uint64_t)(rawLo & 0xFFFFFFF0U);
                            if (fullBase != 0)
                            {
                                cli();
                                uint16_t origCmd = (uint16_t)pci_configRead(PCIdev, PCI_COMMAND, 2);
                                pci_configWrite_word(PCIdev, PCI_COMMAND, origCmd & ~(PCI_CMD_IO | PCI_CMD_MMIO));
                                pci_configWrite_dword(PCIdev, PCI_BAR0 + 4 * i, 0xFFFFFFFFU);
                                pci_configWrite_dword(PCIdev, PCI_BAR0 + 4 * (i + 1), 0xFFFFFFFFU);
                                uint32_t szLo = pci_configRead(PCIdev, PCI_BAR0 + 4 * i, 4) & 0xFFFFFFF0U;
                                uint32_t szHi = pci_configRead(PCIdev, PCI_BAR0 + 4 * (i + 1), 4);
                                pci_configWrite_dword(PCIdev, PCI_BAR0 + 4 * i, rawLo);
                                pci_configWrite_dword(PCIdev, PCI_BAR0 + 4 * (i + 1), rawHi);
                                pci_configWrite_word(PCIdev, PCI_COMMAND, origCmd);
                                sti();

                                uint64_t szMask = ((uint64_t)szHi << 32) | (uint64_t)szLo;
                                PCIdev->bar[i].baseAddress = (uintptr_t)fullBase;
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
                            pci_configWrite_word(PCIdev, PCI_COMMAND, origCmd & ~(PCI_CMD_IO | PCI_CMD_MMIO));
                            pci_configWrite_dword(PCIdev, PCI_BAR0 + 4 * i, mask | rawLo);
                            PCIdev->bar[i].memorySize = ((~pci_configRead(PCIdev, PCI_BAR0 + 4 * i, 4) & mask) | (~mask & 0x0F)) + 1;
                            pci_configWrite_dword(PCIdev, PCI_BAR0 + 4 * i, rawLo);
                            pci_configWrite_word(PCIdev, PCI_COMMAND, origCmd);
                            sti();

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
                if (pciStatusRegister & PCI_STS_CAPABILITIESLIST) // capabilities list exists -> read it
                {
                    uint8_t xCP = pci_configRead(PCIdev, PCI_CAPLIST, 1);

                    // Conventional capabilities occupy aligned offsets 0x40 through 0xFC.
                    QWORD seenCapabilities = 0;
                    while (xCP >= 0x40 && xCP <= 0xFC && !(xCP & 3))
                    {
                        QWORD bit = 1ULL << (xCP / 4);
                        if (seenCapabilities & bit) break;
                        seenCapabilities |= bit;
                        uint8_t xCP_id = pci_configRead(PCIdev, xCP, 1);
                        list_append(&PCIdev->extendedCapabilities, (void*)(uintptr_t)(xCP_id | (xCP << 8)));

                        xCP = pci_configRead(PCIdev, xCP + 1, 1);
                    }
                }

                list_append_elem(&pci_devices, elem);
/*
                // Fill IPC
                char path[30];
                snPrintf(path, 30, "PrettyOS/PCI/%u", (uint32_t)*counter);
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
                    Printf("%d:%d.%d\t%d", PCIdev->bus, PCIdev->device, PCIdev->func, PCIdev->irq);
                    Printf("\tvend: %xh, dev: %xh", PCIdev->vendorID, PCIdev->deviceID);
                }
              #endif
                (*counter)++;
            } // if pciVendor
        } // for function
    } // for device
}

void pci_scan(void)
{
    Printf("\n   => PCI devices:\n");
    int64_t counter = 0;
    MemSet(pciVisitedBus, 0, sizeof(pciVisitedBus));
    pci_scanBus(0, &counter); // Scan always bus 0, all others will be scanned recursively, if PCI-to-PCI bridges are found
    Printf("--------------------------------------------------------------------------------\n");
}

void pci_installDevices(void)
{
    // Install device drivers
	element* elem;
    for (elem = pci_devices.head; elem; elem = elem->next)
    {
        pciDev_t* PCIdev = elem->data;
        Printf("   => PCI devices:\n");
        if (PCIdev->classID == 0x0C && PCIdev->subclassID == 0x03)      // USB Host Controller
        {
        	pci_trace_device(2, PCIdev);
            usb_hc_install(PCIdev);
        }
        else if (PCIdev->classID == 0x02 && PCIdev->subclassID == 0x00) // Network Adapters
        {
        	pci_trace_device(3, PCIdev);
            DebugLog_Write("PCI", "NIC %u:%u.%u ven=0x%X dev=0x%X rev=0x%X irq=%u",
                           (DWORD)PCIdev->bus, (DWORD)PCIdev->device, (DWORD)PCIdev->func,
                           (DWORD)PCIdev->vendorID, (DWORD)PCIdev->deviceID,
                           (DWORD)PCIdev->revID, (DWORD)PCIdev->irq);
            if (PCIdev->vendorID == 0x8086)
                e1000_installDevice(PCIdev);
            else if (PCIdev->vendorID == 0x10EC)
                rtl8169_installDevice(PCIdev);
            else
                pcnet32_acthandler(DEV_ACT_INIT,0,0);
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
        else if (PCIdev->classID == 0x04 && PCIdev->subclassID == 0x01) // Intel AC97 Audio
        {
        	pci_trace_device(5, PCIdev);
            AC97_InstallDevice(PCIdev);
        }
        else if (PCIdev->classID == 0x04 && PCIdev->subclassID == 0x03) // Intel HD Audio
        {
            HDA_InstallDevice(PCIdev);
        }
 /*       else if (PCIdev->classID == 0x03)  // Graphics Adapter
            vga_installPCIDevice(PCIdev);
        else if(PCIdev->classID == 0x04 && PCIdev->subclassID == 0x01)  // Multimedia Controller Audio
            audio_installDevice(PCIdev);*/

    }
}

void CheckPciDriver()
{
	 pci_scan();
	 pci_installDevices();
}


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

