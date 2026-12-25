

#include "ahci.h"
#include "../console.h"
#include "../pci.h"
#include "../fat32/fat_access.h"
#include "../usb/devicemanager.h"
#include "../dynamicmemory.h"
#include "../Utility.h"
#include "../DebugLog.h"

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

	port->serr = (uint32_t)-1;
	port->is = (uint32_t)-1;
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

static BOOL ahci_recover_port(HBA_PORT *port)
{
	DWORD oldCmd = port->cmd, oldTfd = port->tfd, oldIs = port->is;
	DWORD oldSerr = port->serr, oldCi = port->ci, oldSact = port->sact;

	// AHCI 1.3.1 section 6.2.2.1: clear PxCMD.ST, wait for PxCMD.CR == 0,
	// clear error/interrupt status, then restart PxCMD.ST.
	port->cmd &= ~HBA_PxCMD_ST;
	if (!wait_command_clear(port, HBA_PxCMD_CR))
	{
		DebugLog_Write("AHCI", "RECOVER_FAIL CR_STUCK cmd=0x%X tfd=0x%X is=0x%X serr=0x%X ci=0x%X sact=0x%X",
		               oldCmd, oldTfd, oldIs, oldSerr, oldCi, oldSact);
		return FALSE;
	}

	port->serr = (uint32_t)-1;
	port->is = (uint32_t)-1;

	QWORD start = GetTickCount();
	unsigned fallback = 0;
	while ((port->tfd & (ATA_DEV_BUSY | ATA_DEV_DRQ)) && fallback < 200000)
	{
		if (GetTickCount() - start >= 500)
			break;
		__asm__ volatile("pause");
		fallback++;
	}

	port->cmd |= HBA_PxCMD_ST;
	DebugLog_Write("AHCI", "RECOVER_OK old(is=0x%X tfd=0x%X serr=0x%X ci=0x%X) new(tfd=0x%X ci=0x%X)",
	               oldIs, oldTfd, oldSerr, oldCi, port->tfd, port->ci);
	return TRUE;
}

// Find a free command list slot
int find_cmdslot(HBA_PORT *port)
{
    DWORD slots = (port->sact | port->ci);
    int num_of_slots = gabar ? (int)(((gabar->cap >> 8) & 0x1F) + 1) : 32;
    if (num_of_slots < 1) num_of_slots = 1;
    if (num_of_slots > 32) num_of_slots = 32;

    int i;
    for (i = 0; i < num_of_slots; i++)
    {
        if ((slots & 1) == 0)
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
	QWORD total = g_ahciDrives[idx].totalSectors;
	if (total > 0 && (lba >= total || (QWORD)count > total - lba))
	{
		DebugLog_Write("AHCI", "READ_OOB idx=%d lba=%lu cnt=%u total=%lu", idx, lba, count, total);
		return FALSE;
	}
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
	QWORD total = g_ahciDrives[idx].totalSectors;
	if (total > 0 && (lba >= total || (QWORD)count > total - lba))
	{
		DebugLog_Write("AHCI", "WRITE_OOB idx=%d lba=%lu cnt=%u total=%lu", idx, lba, count, total);
		return FALSE;
	}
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
	if (!port || !buf || count == 0 || count > 8 * 16)
		return false;

	// If a previous command left error status set, recover the port first.
	if (port->is & HBA_PxIS_ERR_MASK)
		ahci_recover_port(port);

	// Wait until the port is no longer busy before issuing a new command
	{
		QWORD start = GetTickCount();
		unsigned spin = 0;
		while (port->tfd & (ATA_DEV_BUSY | ATA_DEV_DRQ))
		{
			if (GetTickCount() - start >= 5000 || spin >= 2000000)
			{
				DebugLog_Write("AHCI", "READ_BUSY_TIMEOUT lba=%lu cnt=%lu tfd=0x%X is=0x%X ci=0x%X",
				               startl, count, port->tfd, port->is, port->ci);
				ahci_recover_port(port);
				if (port->tfd & (ATA_DEV_BUSY | ATA_DEV_DRQ))
				{
					Printf("Port is hung\n");
					return false;
				}
				break;
			}
			if (spin > 4000)
				Schedule();
			else
				__asm__ volatile("pause");
			spin++;
		}
	}

	port->serr = (uint32_t)-1;
	port->is = (uint32_t)-1;		// Clear pending interrupt bits
	int slot = find_cmdslot(port);
	if (slot == -1)
	{
		ahci_recover_port(port);
		slot = find_cmdslot(port);
		if (slot == -1)
			return false;
	}

	// Driver-owned DMA bounce buffer prevents DMA-after-free if a read times out.
	BYTE *dmaBuffer = (BYTE*)AllocateMemory(count * 512);
	if (!dmaBuffer)
		return false;

	HBA_CMD_HEADER *cmdheader = (HBA_CMD_HEADER*)(((QWORD)port->clbu << 32) | port->clb);
	cmdheader += slot;
	cmdheader->cfl = sizeof(FIS_REG_H2D)/sizeof(uint32_t);	// Command FIS size
	cmdheader->a = 0;
	cmdheader->w = 0;		// Read from device
	cmdheader->p = 0;
	cmdheader->r = 0;
	cmdheader->b = 0;
	cmdheader->c = 0;
	cmdheader->pmp = 0;
	cmdheader->prdbc = 0;
	cmdheader->prdtl = (uint16_t)((count-1)>>4) + 1;	// PRDT entries count

	HBA_CMD_TBL *cmdtbl = (HBA_CMD_TBL*)(((QWORD)cmdheader->ctbau << 32) | cmdheader->ctba);
	memset(cmdtbl, 0, sizeof(HBA_CMD_TBL) +
 		(cmdheader->prdtl-1)*sizeof(HBA_PRDT_ENTRY));

	QWORD qwRemain = count;
	QWORD qwBufAddr = (QWORD)dmaBuffer;
	int i=0;
	// 8K bytes (16 sectors) per PRDT
	for (i=0; i<cmdheader->prdtl-1; i++)
	{
		cmdtbl->prdt_entry[i].dba = (DWORD)(qwBufAddr & 0xFFFFFFFFULL);
		cmdtbl->prdt_entry[i].dbau = (DWORD)(qwBufAddr >> 32);
		cmdtbl->prdt_entry[i].dbc = 8*1024-1;	// 8K bytes (0-based)
		cmdtbl->prdt_entry[i].i = 0;
		qwBufAddr += 8*1024;	// 8K bytes
		qwRemain -= 16;	// 16 sectors
	}
	// Last entry
	cmdtbl->prdt_entry[i].dba = (DWORD)(qwBufAddr & 0xFFFFFFFFULL);
	cmdtbl->prdt_entry[i].dbau = (DWORD)(qwBufAddr >> 32);
	cmdtbl->prdt_entry[i].dbc = (DWORD)((qwRemain<<9)-1);	// 512 bytes per sector
	cmdtbl->prdt_entry[i].i = 0;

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

	DWORD commandBit = 1U << slot;
	__asm__ volatile("mfence" ::: "memory");
	port->ci = commandBit;	// Issue command

	// Wait for completion with fast-spin then tick-based timeout
	QWORD start = GetTickCount();
	unsigned loops = 0;
	bool ok = true;
	while ((port->ci & commandBit) != 0)
	{
		if (port->is & HBA_PxIS_ERR_MASK)
		{
			DebugLog_Write("AHCI", "READ_ERR lba=%lu cnt=%lu slot=%d is=0x%X tfd=0x%X serr=0x%X ci=0x%X",
			               startl, count, slot, port->is, port->tfd, port->serr, port->ci);
			Printf("Read disk error\n");
			ok = false;
			break;
		}
		if (GetTickCount() - start >= 5000 || loops >= 20000000)
		{
			DebugLog_Write("AHCI", "READ_TIMEOUT lba=%lu cnt=%lu slot=%d dt=%lums is=0x%X tfd=0x%X serr=0x%X ci=0x%X",
			               startl, count, slot, GetTickCount() - start, port->is, port->tfd, port->serr, port->ci);
			Printf("AHCI read timeout at sector %Q\n", startl);
			ok = false;
			break;
		}
		if (loops > 4000)
			Schedule();
		else
			__asm__ volatile("pause");
		loops++;
	}

	if (ok && (port->is & HBA_PxIS_ERR_MASK))
	{
		DebugLog_Write("AHCI", "READ_POST_ERR lba=%lu cnt=%lu is=0x%X tfd=0x%X serr=0x%X",
		               startl, count, port->is, port->tfd, port->serr);
		Printf("Read disk error\n");
		ok = false;
	}

	QWORD elapsed = GetTickCount() - start;
	if (ok && elapsed >= 500)
	{
		DebugLog_Write("AHCI", "READ_SLOW lba=%lu cnt=%lu dt=%lums", startl, count, elapsed);
	}

	if (!ok)
	{
		bool recovered = ahci_recover_port(port);
		if (recovered && (port->ci & commandBit) == 0)
			FreeMemory(dmaBuffer);
		return false;
	}

	MemCpy(buf, dmaBuffer, (int)(count * 512));
	FreeMemory(dmaBuffer);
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
        __asm__ volatile("mfence" ::: "memory");
        port->ci = commandBit;
        start = GetTickCount();
        unsigned loops = 0;
        while (port->ci & commandBit)
        {
            if ((port->is & HBA_PxIS_ERR_MASK) || GetTickCount() - start >= 5000)
            {
                DebugLog_Write("AHCI", "WRITE_ERR_OR_TIMEOUT lba=%lu cnt=%lu dt=%lums is=0x%X tfd=0x%X serr=0x%X ci=0x%X",
                               startl, count, GetTickCount() - start, port->is, port->tfd, port->serr, port->ci);
                Printf("AHCI write did not complete at sector %Q\n", startl);
                if (ahci_recover_port(port) && (port->ci & commandBit) == 0)
                    FreeMemory(dmaBuffer);
                return 0;
            }
            // Most writes end within microseconds in the cache of the drive, like the reads above
            if (loops++ < 4000)
                __asm__ volatile("pause");
            else
                Schedule();
        }

        int ok = (port->is & HBA_PxIS_ERR_MASK) == 0;
        if (!ok)
            ahci_recover_port(port);
        FreeMemory(dmaBuffer);
        return ok;
}

