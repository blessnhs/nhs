

#include "ahci.h"
#include "../console.h"
#include "../pci.h"
#include "../fat32/fat_access.h"
#include "../usb/devicemanager.h"
#include "../dynamicmemory.h"
#include "../Utility.h"

static inline void sysOutLong( unsigned short port, uint32_t val ){
    __asm__ volatile( "outl %0, %1"
                  : : "a"(val), "Nd"(port) );
}

static inline uint32_t sysInLong( unsigned short port ){
    uint32_t ret;
    __asm__ volatile( "inl %1, %0"
                  : "=a"(ret) : "Nd"(port) );
    return ret;
}

typedef struct
{
	HBA_PORT* port;
	HBA_MEM*  abar;
	int       portNo;
	QWORD     totalSectors;
	char      model[41];
} AHCI_DRIVE_INFO;

static AHCI_DRIVE_INFO g_ahciDrives[AHCI_MAX_DRIVES];
static int g_ahciDriveCount = 0;

HBA_MEM *gabar;

void probe_port(HBA_MEM *abar);
void identify_port(HBA_MEM *abar, HBA_PORT *port, int portno);
static BOOL stop_cmd(HBA_PORT *port);

unsigned long ReadWord (unsigned short bus, unsigned short slot,unsigned short func, unsigned short offset){
    uint32_t address;
    uint32_t lbus = (uint32_t)bus;
    uint32_t lslot = (uint32_t)slot;
    uint32_t lfunc = (uint32_t)func;
    unsigned long tmp = 0;


    address = (uint32_t)((lbus << 16) | (lslot << 11) |
              (lfunc << 8) | (offset & 0xfc) | ((uint32_t)0x80000000));
    sysOutLong (0xCF8, address);
    tmp = (unsigned long)(sysInLong (0xCFC) /* & 0xffff*/);
    return (tmp);
 }

QWORD ahca_installDevice(pciDev_t* device)
{
	uint16_t cmd = pci_configRead(device, PCI_COMMAND, 2);
	pci_configWrite_word(device, PCI_COMMAND, cmd | PCI_CMD_MMIO | PCI_CMD_BUSMASTER);

	QWORD bar = ReadWord(device->bus, device->device, device->func, 0x24) & ~0xFULL;
	if (bar == 0 && device->bar[5].baseAddress != 0)
		bar = device->bar[5].baseAddress;

	if (bar != 0)
	{
		gabar = (HBA_MEM*)bar;
		probe_port((HBA_MEM*)bar);
	}
	return bar;
}

// Check device type
int check_type(HBA_PORT *port)
{
	uint32_t ssts = port->ssts;

	uint8_t ipm = (ssts >> 8) & 0x0F;
	uint8_t det = ssts & 0x0F;

	if (det != HBA_PORT_DET_PRESENT)	// Check drive status
		return AHCI_DEV_NULL;
	if (ipm != HBA_PORT_IPM_ACTIVE)
		return AHCI_DEV_NULL;

	switch (port->sig)
	{
	case SATA_SIG_ATAPI:
		return AHCI_DEV_SATAPI;
	case SATA_SIG_SEMB:
		return AHCI_DEV_SEMB;
	case SATA_SIG_PM:
		return AHCI_DEV_PM;
	default:
		return AHCI_DEV_SATA;
	}
}

void probe_port(HBA_MEM *abar)
{
	// Search disks across ALL implemented SATA ports (do not stop after port 0)
	uint32_t pi = abar->pi;
	int i = 0;
	while (i < 32)
	{
		if (pi & 1)
		{
			int dt = check_type(&abar->ports[i]);
			if (dt == AHCI_DEV_SATA)
			{
				gabar = abar;
				if (port_rebase(&abar->ports[i], i))
					identify_port(abar, &abar->ports[i], i);
			}
		}

		pi >>= 1;
		i++;
	}
}

BOOL port_rebase(HBA_PORT *port, int portno)
{
	if (!stop_cmd(port))
	{
		Printf("[AHCI] Port %d did not stop; skipping it.\n", portno);
		return FALSE;
	}

	// Dynamically allocate 16KB aligned DMA memory per port (1KB CLB + 256B FB + 8KB CTBA)
	// Avoids overwriting Kernel64 memory at hardcoded 0x400000
	BYTE* pbRaw = (BYTE*)AllocateMemory(16 * 1024);
	if (!pbRaw) return FALSE;
	QWORD qwBase = ((QWORD)pbRaw + 0x3FFULL) & ~0x3FFULL;

	// Command list offset: 1K aligned (32 entries * 32 bytes = 1KB)
	port->clb = (DWORD)(qwBase & 0xFFFFFFFFULL);
	port->clbu = (DWORD)(qwBase >> 32);
	memset((void*)qwBase, 0, 1024);

	// FIS offset: 256B aligned at +1KB
	QWORD qwFB = qwBase + 1024;
	port->fb = (DWORD)(qwFB & 0xFFFFFFFFULL);
	port->fbu = (DWORD)(qwFB >> 32);
	memset((void*)qwFB, 0, 256);

	// Command table offset: 256B aligned at +2KB (32 entries * 256 bytes = 8KB)
	QWORD qwCTBase = qwBase + 2048;
	HBA_CMD_HEADER *cmdheader = (HBA_CMD_HEADER*)qwBase;
	int i;
	for (i=0; i<32; i++)
	{
		QWORD qwCT = qwCTBase + ((QWORD)i << 8);
		cmdheader[i].prdtl = 8;	// 8 prdt entries per command table
		cmdheader[i].ctba = (DWORD)(qwCT & 0xFFFFFFFFULL);
		cmdheader[i].ctbau = (DWORD)(qwCT >> 32);
		memset((void*)qwCT, 0, 256);
	}

	port->cmd |= HBA_PxCMD_FRE;
	port->cmd |= HBA_PxCMD_ST;
	return TRUE;
}

static BOOL wait_command_clear(HBA_PORT *port, DWORD mask)
{
	for (unsigned i = 0; i < 1000000; i++)
	{
		if (!(port->cmd & mask)) return TRUE;
		__asm__ volatile("pause");
	}
	return FALSE;
}

static BOOL stop_cmd(HBA_PORT *port)
{
	// CR follows ST, and FR follows FRE. Stop each engine before waiting for it.
	port->cmd &= ~HBA_PxCMD_ST;
	if (!wait_command_clear(port, HBA_PxCMD_CR)) return FALSE;
	port->cmd &= ~HBA_PxCMD_FRE;
	return wait_command_clear(port, HBA_PxCMD_FR);
}

// Find a free command list slot
int find_cmdslot(HBA_PORT *port)
{
    DWORD slots = (port->sact | port->ci);
    int num_of_slots= (gabar->cap & 0x0f00)>>8 ; // Bit 8-12

    int i;
    for (i=0; i<num_of_slots; i++)
    {

       if ((slots&1) == 0)
       {
            return i;
       }

       slots >>= 1;
    }

    return -1;

}

#define ATA_IDENT_MAX_LBA_EXT 200

void attach_ahci_disk(QWORD size)
{

	disk_t *disk = NEW (sizeof(disk_t));
	disk->type            = &HDDDISK;
	disk->sectorSize      = 512;
	disk->data            = 0;
	disk->accessRemaining = 0;
	disk->BIOS_driveNum   = 0;
	disk->headCount       = 0;
	disk->size 			  = size;

	deviceManager_attachDisk(disk);

}

void identify_port(HBA_MEM *abar, HBA_PORT *port, int portno)
{
	BYTE *buf = (BYTE*)AllocateMemory(1024);
	if (!buf)
		return;
	memset(buf, 0, 1024);

	port->is = (uint32_t)-1;
	HBA_CMD_HEADER *cmdhead = (HBA_CMD_HEADER*)(((QWORD)port->clbu << 32) | port->clb);
	cmdhead->cfl = sizeof(FIS_REG_H2D) / 4;
	cmdhead->w = 0;
	cmdhead->prdtl = 1;
	cmdhead->p = 1;

	HBA_CMD_TBL *cmdtbl = (HBA_CMD_TBL*)(((QWORD)cmdhead->ctbau << 32) | cmdhead->ctba);
	memset(cmdtbl, 0, sizeof(HBA_CMD_TBL));

	QWORD qwBuf = (QWORD)buf;
	cmdtbl->prdt_entry[0].dba = (DWORD)(qwBuf & 0xFFFFFFFFULL);
	cmdtbl->prdt_entry[0].dbau = (DWORD)(qwBuf >> 32);
	cmdtbl->prdt_entry[0].dbc = 511;
	cmdtbl->prdt_entry[0].i = 1;

	FIS_REG_H2D *cmdfis = (FIS_REG_H2D*)cmdtbl->cfis;
	cmdfis->fis_type = FIS_TYPE_REG_H2D;
	cmdfis->c = 1;
	cmdfis->command = ATA_CMD_IDENTIFY;

	int spin = 0;
	while ((port->tfd & (ATA_DEV_BUSY | ATA_DEV_DRQ)) && spin < 1000000)
		spin++;

	port->ci = 1;

	spin = 0;
	while ((port->ci & 1) != 0 && spin < 5000000)
	{
		if (port->is & HBA_PxIS_TFES)
			break;
		spin++;
	}

	QWORD lba48 = *((QWORD*)(buf + ATA_IDENT_MAX_LBA_EXT));
	DWORD lba28 = *((DWORD*)(buf + 120));
	QWORD sectors = (lba48 != 0) ? lba48 : (QWORD)lba28;

	if (g_ahciDriveCount < AHCI_MAX_DRIVES && sectors > 0)
	{
		AHCI_DRIVE_INFO *info = &g_ahciDrives[g_ahciDriveCount];
		info->port = port;
		info->abar = abar;
		info->portNo = portno;
		info->totalSectors = sectors;

		// ATA IDENTIFY model string: words 27..46 (byte offset 54, 40 bytes, byte-swapped)
		int k;
		for (k = 0; k < 40; k += 2)
		{
			info->model[k]     = (char)buf[54 + k + 1];
			info->model[k + 1] = (char)buf[54 + k];
		}
		info->model[40] = '\0';
		for (k = 39; k >= 0 && info->model[k] == ' '; k--)
			info->model[k] = '\0';

		g_ahciDriveCount++;
	}

	attach_ahci_disk(sectors * 512);
	FreeMemory(buf);
}

void identify(HBA_PORT *port)
{
	identify_port(gabar, port, 0);
}

int ahci_getDriveCount(void)
{
	return g_ahciDriveCount;
}

QWORD ahci_getDriveSectorCount(int idx)
{
	if (idx < 0 || idx >= g_ahciDriveCount)
		return 0;
	return g_ahciDrives[idx].totalSectors;
}

const char* ahci_getDriveModel(int idx)
{
	if (idx < 0 || idx >= g_ahciDriveCount)
		return "";
	return g_ahciDrives[idx].model;
}

BOOL ahci_readSectors(int idx, QWORD lba, DWORD count, void* buf)
{
	if (idx < 0 || idx >= g_ahciDriveCount || !buf || count == 0)
		return FALSE;
	HBA_PORT *port = g_ahciDrives[idx].port;
	gabar = g_ahciDrives[idx].abar;

	BYTE *p = (BYTE*)buf;
	DWORD remain = count;
	QWORD curLba = lba;
	while (remain > 0)
	{
		DWORD chunk = (remain > 16) ? 16 : remain;
		if (!ahci_read(port, curLba, chunk, (QWORD*)p))
			return FALSE;
		p += chunk * 512;
		curLba += chunk;
		remain -= chunk;
	}
	return TRUE;
}

BOOL ahci_writeSectors(int idx, QWORD lba, DWORD count, const void* buf)
{
	if (idx < 0 || idx >= g_ahciDriveCount || !buf || count == 0)
		return FALSE;
	HBA_PORT *port = g_ahciDrives[idx].port;
	gabar = g_ahciDrives[idx].abar;

	const BYTE *p = (const BYTE*)buf;
	DWORD remain = count;
	QWORD curLba = lba;
	while (remain > 0)
	{
		DWORD chunk = (remain > 16) ? 16 : remain;
		if (!ahci_write(port, curLba, chunk, (QWORD)p))
			return FALSE;
		p += chunk * 512;
		curLba += chunk;
		remain -= chunk;
	}
	return TRUE;
}

bool ahci_read(HBA_PORT *port, QWORD startl, QWORD count, QWORD *buf)
{
	port->is = (uint32_t) -1;		// Clear pending interrupt bits
	int spin = 0; // Spin lock timeout counter
	int slot = find_cmdslot(port);
	if (slot == -1)
		return false;

	HBA_CMD_HEADER *cmdheader = (HBA_CMD_HEADER*)(((QWORD)port->clbu << 32) | port->clb);
	cmdheader += slot;
	cmdheader->cfl = sizeof(FIS_REG_H2D)/sizeof(uint32_t);	// Command FIS size
	cmdheader->w = 0;		// Read from device
	cmdheader->prdtl = (uint16_t)((count-1)>>4) + 1;	// PRDT entries count

	HBA_CMD_TBL *cmdtbl = (HBA_CMD_TBL*)(((QWORD)cmdheader->ctbau << 32) | cmdheader->ctba);
	memset(cmdtbl, 0, sizeof(HBA_CMD_TBL) +
 		(cmdheader->prdtl-1)*sizeof(HBA_PRDT_ENTRY));

	QWORD qwRemain = count;
	QWORD qwBufAddr = (QWORD)buf;
	int i=0;
	// 8K bytes (16 sectors) per PRDT
	for (i=0; i<cmdheader->prdtl-1; i++)
	{
		cmdtbl->prdt_entry[i].dba = (DWORD)(qwBufAddr & 0xFFFFFFFFULL);
		cmdtbl->prdt_entry[i].dbau = (DWORD)(qwBufAddr >> 32);
		cmdtbl->prdt_entry[i].dbc = 8*1024-1;	// 8K bytes (0-based)
		cmdtbl->prdt_entry[i].i = 1;
		qwBufAddr += 8*1024;	// 8K bytes
		qwRemain -= 16;	// 16 sectors
	}
	// Last entry
	cmdtbl->prdt_entry[i].dba = (DWORD)(qwBufAddr & 0xFFFFFFFFULL);
	cmdtbl->prdt_entry[i].dbau = (DWORD)(qwBufAddr >> 32);
	cmdtbl->prdt_entry[i].dbc = (DWORD)((qwRemain<<9)-1);	// 512 bytes per sector
	cmdtbl->prdt_entry[i].i = 1;

	// Setup command
	FIS_REG_H2D *cmdfis = (FIS_REG_H2D*)(&cmdtbl->cfis);

	cmdfis->fis_type = FIS_TYPE_REG_H2D;
	cmdfis->c = 1;	// Command
	cmdfis->command = ATA_CMD_READ_DMA_EX;

	cmdfis->lba0 = (BYTE)startl & 0xff;
	cmdfis->lba1 = (BYTE)(startl>>8);
	cmdfis->lba2 = (BYTE)(startl>>16);
	cmdfis->device = 1<<6;	// LBA mode

	cmdfis->lba3 = (BYTE)(startl>>24);
	cmdfis->lba4 = (BYTE)(startl>>32);
	cmdfis->lba5 = (BYTE)(startl>>40);

	cmdfis->countl = count & 0xFF;
	cmdfis->counth = (count >> 8) & 0xFF;

	// The below loop waits until the port is no longer busy before issuing a new command
	while ((port->tfd & (ATA_DEV_BUSY | ATA_DEV_DRQ)) && spin < 1000000)
	{
		spin++;
	}
	if (spin == 1000000)
	{
		Printf("Port is hung\n");
		return FALSE;
	}

	port->ci = 1<<slot;	// Issue command

	// Wait for completion
	while (1)
	{
		// In some longer duration reads, it may be helpful to spin on the DPS bit
		// in the PxIS port field as well (1 << 5)
		if ((port->ci & (1<<slot)) == 0)
			break;
		if (port->is & HBA_PxIS_TFES)	// Task file error
		{
			Printf("Read disk error\n");
			return FALSE;
		}
	}

	// Check again
	if (port->is & HBA_PxIS_TFES)
	{
		Printf("Read disk error\n");
		return FALSE;
	}

	return true;
}


int ahci_write(HBA_PORT *port, QWORD startl, QWORD count, QWORD buf)
{
        if (count == 0 || count > 8 * 16 || port->ci != 0 || port->sact != 0)
            return 0;

        QWORD start = GetTickCount();
        while (port->tfd & (ATA_DEV_BUSY | ATA_DEV_DRQ))
        {
            if (GetTickCount() - start >= 5000)
                return 0;
            Sleep(1);
        }

        port->is = (DWORD)-1; // Clear pending interrupt bits
        int slot = find_cmdslot(port);
        if (slot == -1)
        {
        	Printf(" cant found cmdslot %d\n",port);
        	return 0;
        }
        uint64_t addr = (((uint64_t)port->clbu << 32) | port->clb);
        HBA_CMD_HEADER *cmdheader = (HBA_CMD_HEADER*)addr;

        // Keep the DMA source owned by the driver if completion times out.
        BYTE* dmaBuffer = AllocateMemory(count * 512);
        if (!dmaBuffer)
            return 0;
        MemCpy(dmaBuffer, (void*)buf, count * 512);

        cmdheader += slot;
        cmdheader->prdbc = 0;
        cmdheader->cfl = sizeof(FIS_REG_H2D)/sizeof(DWORD);     // Command FIS size
        cmdheader->w = 1;               // Write to device
        cmdheader->c = 0;
        cmdheader->p = 0;
        // 8K bytes (16 sectors) per PRDT
        cmdheader->prdtl = (WORD)((count-1)>>4) + 1;    // PRDT entries count

        addr = (((uint64_t)cmdheader->ctbau << 32) | cmdheader->ctba);
        HBA_CMD_TBL *cmdtbl = (HBA_CMD_TBL*)(addr);
        memset(cmdtbl, 0, sizeof(HBA_CMD_TBL) + (cmdheader->prdtl - 1) * sizeof(HBA_PRDT_ENTRY));
        QWORD qwRemain = count;
        QWORD qwBufAddr = (QWORD)dmaBuffer;
        int i = 0;
        // 8K bytes (16 sectors) per PRDT
        for (i=0; i<cmdheader->prdtl-1; i++)
        {
               cmdtbl->prdt_entry[i].dba = (DWORD)(qwBufAddr & 0xFFFFFFFFULL);
               cmdtbl->prdt_entry[i].dbau = (DWORD)(qwBufAddr >> 32);
               cmdtbl->prdt_entry[i].dbc = 8*1024-1;     // 8K bytes
               cmdtbl->prdt_entry[i].i = 0;
               qwBufAddr += 8*1024;  // 8K bytes
               qwRemain -= 16;       // 16 sectors
        }
        /**If the final Data FIS transfer in a command is for an odd number of 16-bit words, the transmitter�뜝�릯
Transport layer is responsible for padding the final Dword of a FIS with zeros. If the HBA receives one
more word than is indicated in the PRD table due to this padding requirement, the HBA shall not signal
this as an overflow condition. In addition, if the HBA inserts padding as required in a FIS it is transmitting,
an overflow error shall not be indicated. The PRD Byte Count field shall be updated based on the
number of words specified in the PRD table, ignoring any additional padding.**/

        // Last entry

        cmdtbl->prdt_entry[i].dba = (DWORD)(qwBufAddr & 0xFFFFFFFFULL);
        cmdtbl->prdt_entry[i].dbau = (DWORD)(qwBufAddr >> 32);
        cmdtbl->prdt_entry[i].dbc = (DWORD)((qwRemain << 9) - 1);   // 512 bytes per sector (0-based)
        cmdtbl->prdt_entry[i].i = 0;


        // Setup command
        FIS_REG_H2D *cmdfis = (FIS_REG_H2D*)(&cmdtbl->cfis);

        cmdfis->fis_type = FIS_TYPE_REG_H2D;
        cmdfis->c = 1;  // Command
        cmdfis->command = ATA_CMD_WRITE_DMA_EX;

        cmdfis->lba0 = (BYTE)startl & 0xff;
        cmdfis->lba1 = (BYTE)(startl>>8);
        cmdfis->lba2 = (BYTE)(startl>>16);
        cmdfis->device = 1<<6;  // LBA mode

        cmdfis->lba3 = (BYTE)(startl>>24);
        cmdfis->lba4 = (BYTE)(startl>>32);
        cmdfis->lba5 = (BYTE)(startl>>40);

        cmdfis->countl = count & 0xff;
        cmdfis->counth = (count>>8) & 0xff;

        DWORD commandBit = 1U << slot;
        port->ci = commandBit;
        start = GetTickCount();
        while (port->ci & commandBit)
        {
            if ((port->is & HBA_PxIS_TFES) || GetTickCount() - start >= 5000)
            {
                // Leave the in-flight buffer intact. A busy port rejects new writes.
                Printf("AHCI write did not complete at sector %Q\n", startl);
                return 0;
            }
            Sleep(1);
        }

        int ok = (port->is & HBA_PxIS_TFES) == 0;
        FreeMemory(dmaBuffer);
        return ok;
}

