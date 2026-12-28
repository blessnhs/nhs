/**
 *  파일 : STORAGE/ahci.c
 *
 *  전체 기능 : SATA 디스크 드라이버 (AHCI 컨트롤러)
 *    컨트롤러의 포트마다 명령 목록(32칸)이 메모리에 있고, 각 칸이 명령 테이블(명령 FIS + 데이터 버퍼 목록)을 가리킨다
 *    명령을 보내는 순서: 빈 칸 찾기 → 버퍼 목록과 명령 FIS 채우기 → CI 레지스터의 비트를 1로 → 디스크가 끝내면 0이 된다
 *    인터럽트를 쓰지 않고 끝날 때까지 기다리며, 시간이 넘으면 포트를 다시 시작한다
 *
 *  이 파일을 쓰는 곳 : FS/blockdev.c, FAT32/fat_access.c, PCI.c, DebugLog.c
 */


#include "ahci.h"
#include "../Console.h"
#include "../PCI.h"
#include "../FAT32/fat_access.h"
#include "../USB/devicemanager.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../DebugLog.h"

/**
 *  32비트 포트 쓰기
 *
 *  입력   : port (unsigned short) - 포트 번호
 *           val (uint32_t) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → ahca_installDevice() → ReadWord() → sysOutLong()
 *  호출하는 곳 : ReadWord()
 */
static inline void sysOutLong( unsigned short port, uint32_t val ){
    __asm__ volatile( "outl %0, %1"
                  : : "a"(val), "Nd"(port) );
}

/**
 *  32비트 포트 읽기
 *
 *  입력   : port (unsigned short) - 포트 번호
 *  반환   : uint32_t - 읽은 값
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → ahca_installDevice() → ReadWord() → sysInLong()
 *  호출하는 곳 : ReadWord()
 */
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
	BOOL      smart;        // 디스크가 상태 기록(SMART)을 켜 두었다
	BOOL      ssd;
} AHCI_DRIVE_INFO;

static AHCI_DRIVE_INFO g_ahciDrives[AHCI_MAX_DRIVES];
static int g_ahciDriveCount = 0;

HBA_MEM *gabar;

void probe_port(HBA_MEM *abar);
void identify_port(HBA_MEM *abar, HBA_PORT *port, int portno);
static BOOL stop_cmd(HBA_PORT *port);

/**
 *  PCI 설정 공간에서 32비트 읽기 (포트 0xCF8, 0xCFC)
 *
 *  입력   : bus (unsigned short) - 버스
 *           slot (unsigned short) - 장치
 *           func (unsigned short) - 기능
 *           offset (unsigned short) - 레지스터 위치
 *  반환   : unsigned long - 읽은 값
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → ahca_installDevice() → ReadWord()
 *  호출하는 곳 : ahca_installDevice()
 *  호출하는 함수 : sysOutLong(), sysInLong()
 */
unsigned long ReadWord (unsigned short bus, unsigned short slot,unsigned short func, unsigned short offset){
    uint32_t address;
    uint32_t lbus = (uint32_t)bus;
    uint32_t lslot = (uint32_t)slot;
    uint32_t lfunc = (uint32_t)func;
    unsigned long tmp = 0;


    // [비트] 비트 23~16 = 버스, 15~11 = 장치
    address = (uint32_t)((lbus << 16) | (lslot << 11) |
              // [비트] 비트 10~8 = 기능, 7~2 = 레지스터(4의 배수), 비트 31 = 사용
              (lfunc << 8) | (offset & 0xfc) | ((uint32_t)0x80000000));
    sysOutLong (0xCF8, address);
    tmp = (unsigned long)(sysInLong (0xCFC) /* & 0xffff*/);
    return (tmp);
 }

/**
 *  SATA 컨트롤러를 찾았을 때 초기화
 *
 *  입력   : device (pciDev_t*) - PCI 장치
 *  반환   : QWORD - 레지스터의 주소(BAR5), 없으면 0
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → ahca_installDevice()
 *  호출하는 곳 : pci_installDevices()
 *  호출하는 함수 : pci_configRead(), pci_configWrite_word(), ReadWord(), probe_port()
 */
QWORD ahca_installDevice(pciDev_t* device)
{
	uint16_t cmd = pci_configRead(device, PCI_COMMAND, 2);
	// [비트] 메모리 접근과 DMA(버스 마스터)를 켠다
	pci_configWrite_word(device, PCI_COMMAND, cmd | PCI_CMD_MMIO | PCI_CMD_BUSMASTER);

	// [비트] 아래 4비트는 주소가 아니라 BAR의 종류 표시라 지운다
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

/**
 *  포트에 연결된 장치의 종류
 *
 *  입력   : port (HBA_PORT*) - 포트의 레지스터
 *  반환   : int - AHCI_DEV_SATA, AHCI_DEV_SATAPI 등. 없거나 꺼져 있으면 AHCI_DEV_NULL
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → ahca_installDevice() → probe_port() → check_type()
 *  호출하는 곳 : probe_port()
 */
int check_type(HBA_PORT *port)
{
	uint32_t ssts = port->ssts;

	// [비트] 비트 11~8 = 전원 상태 (1 = 켜짐)
	uint8_t ipm = (ssts >> 8) & 0x0F;
	// [비트] 비트 3~0 = 연결 상태 (3 = 장치가 있고 통신이 됨)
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

/**
 *  모든 포트에서 SATA 디스크 찾기
 *
 *  입력   : abar (HBA_MEM*) - 컨트롤러의 레지스터 (BAR5)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → ahca_installDevice() → probe_port()
 *  호출하는 곳 : ahca_installDevice()
 *  호출하는 함수 : check_type(), port_rebase(), identify_port()
 */
void probe_port(HBA_MEM *abar)
{
	// Search disks across ALL implemented SATA ports (do not stop after port 0)
	uint32_t pi = abar->pi;
	int i = 0;
	while (i < 32)
	{
		// [비트] 비트 0이 1이면 이 번호의 포트가 있다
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

		// [비트] 다음 포트의 비트를 비트 0으로 가져온다
		pi >>= 1;
		i++;
	}
}

/**
 *  포트가 쓸 메모리를 정하고 포트 시작하기
 *
 *  기능   : 16KB를 받아 명령 목록 1KB, 받은 FIS 256바이트, 명령 테이블 32개로 나눈다
 *  입력   : port (HBA_PORT*) - 포트의 레지스터
 *           portno (int) - 포트 번호 (0~31)
 *  반환   : BOOL - 성공하면 TRUE, 포트가 멈추지 않으면 FALSE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → ahca_installDevice() → probe_port() → port_rebase()
 *  호출하는 곳 : probe_port()
 *  호출하는 함수 : stop_cmd(), printf(), AllocateMemory(), memset()
 */
BOOL port_rebase(HBA_PORT *port, int portno)
{
	if (!stop_cmd(port))
	{
		printf("[AHCI] Port %d did not stop; skipping it.\n", portno);
		return FALSE;
	}

	// Dynamically allocate 16KB aligned DMA memory per port (1KB CLB + 256B FB + 8KB CTBA)
	// Avoids overwriting Kernel64 memory at hardcoded 0x400000
	BYTE* pbRaw = (BYTE*)AllocateMemory(16 * 1024);
	if (!pbRaw) return FALSE;
	// [비트] 1024의 배수로 올린다 (명령 목록의 조건)
	QWORD qwBase = ((QWORD)pbRaw + 0x3FFULL) & ~0x3FFULL;

	// Command list offset: 1K aligned (32 entries * 32 bytes = 1KB)
	// [비트] 주소의 아래 32비트
	port->clb = (DWORD)(qwBase & 0xFFFFFFFFULL);
	// [비트] 주소의 위 32비트
	port->clbu = (DWORD)(qwBase >> 32);
	memset((void*)qwBase, 0, 1024);

	// FIS offset: 256B aligned at +1KB
	QWORD qwFB = qwBase + 1024;
	// [비트] 주소의 아래 32비트
	port->fb = (DWORD)(qwFB & 0xFFFFFFFFULL);
	// [비트] 주소의 위 32비트
	port->fbu = (DWORD)(qwFB >> 32);
	memset((void*)qwFB, 0, 256);

	// Command table offset: 256B aligned at +2KB (32 entries * 256 bytes = 8KB)
	QWORD qwCTBase = qwBase + 2048;
	HBA_CMD_HEADER *cmdheader = (HBA_CMD_HEADER*)qwBase;
	int i;
	for (i=0; i<32; i++)
	{
		// [비트] 명령 테이블은 하나에 256바이트(2의 8제곱)다
		QWORD qwCT = qwCTBase + ((QWORD)i << 8);
		cmdheader[i].prdtl = 8;	// 8 prdt entries per command table
		// [비트] 주소의 아래 32비트
		cmdheader[i].ctba = (DWORD)(qwCT & 0xFFFFFFFFULL);
		// [비트] 주소의 위 32비트
		cmdheader[i].ctbau = (DWORD)(qwCT >> 32);
		memset((void*)qwCT, 0, 256);
	}

	port->serr = (uint32_t)-1;
	port->is = (uint32_t)-1;
	// [비트] FRE 비트: 장치가 보내는 FIS 받기 시작
	port->cmd |= HBA_PxCMD_FRE;
	// [비트] ST 비트: 명령 처리 시작
	port->cmd |= HBA_PxCMD_ST;
	return TRUE;
}

/**
 *  명령 레지스터의 비트가 꺼질 때까지 기다리기
 *
 *  입력   : port (HBA_PORT*) - 포트의 레지스터
 *           mask (DWORD) - 기다릴 비트
 *  반환   : BOOL - 꺼지면 TRUE, 시간이 넘으면 FALSE
 *  콜스택 : 부트로더 → START → Main() → … → ahca_installDevice() → probe_port() → port_rebase() → stop_cmd() → wait_command_clear()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) sata_read() → ahci_readSectors() → ahci_read() → ahci_recover_port() → wait_command_clear()
 *  호출하는 곳 : stop_cmd(), ahci_recover_port()
 */
static BOOL wait_command_clear(HBA_PORT *port, DWORD mask)
{
	for (unsigned i = 0; i < 1000000; i++)
	{
		// [비트] 기다리는 비트가 모두 0인가
		if (!(port->cmd & mask)) return TRUE;
		__asm__ volatile("pause");
	}
	return FALSE;
}

/**
 *  포트 멈추기
 *
 *  입력   : port (HBA_PORT*) - 포트의 레지스터
 *  반환   : BOOL - 멈췄으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → ahca_installDevice() → probe_port() → port_rebase() → stop_cmd()
 *  호출하는 곳 : port_rebase()
 *  호출하는 함수 : wait_command_clear()
 */
static BOOL stop_cmd(HBA_PORT *port)
{
	// CR follows ST, and FR follows FRE. Stop each engine before waiting for it.
	// [비트] ST 비트를 꺼서 명령 처리를 멈춘다
	port->cmd &= ~HBA_PxCMD_ST;
	if (!wait_command_clear(port, HBA_PxCMD_CR)) return FALSE;
	// [비트] FRE 비트를 꺼서 FIS 받기를 멈춘다
	port->cmd &= ~HBA_PxCMD_FRE;
	return wait_command_clear(port, HBA_PxCMD_FR);
}

/**
 *  오류가 난 포트를 다시 시작하기
 *
 *  기능   : 멈춤 → 오류 비트 지우기 → 디스크가 한가해질 때까지 기다림 → 다시 시작
 *  입력   : port (HBA_PORT*) - 포트의 레지스터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → BlockDev_ScanAll() → (콜백) sata_read() → ahci_readSectors() → ahci_read() → ahci_recover_port()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) sata_read() → ahci_readSectors() → ahci_read() → ahci_recover_port()
 *  호출하는 곳 : ahci_read(), ahci_write()
 *  호출하는 함수 : wait_command_clear(), DebugLog_Write(), GetTickCount()
 */
static BOOL ahci_recover_port(HBA_PORT *port)
{
	DWORD oldCmd = port->cmd, oldTfd = port->tfd, oldIs = port->is;
	DWORD oldSerr = port->serr, oldCi = port->ci, oldSact = port->sact;

	// AHCI 1.3.1 section 6.2.2.1: clear PxCMD.ST, wait for PxCMD.CR == 0,
	// clear error/interrupt status, then restart PxCMD.ST.
	// [비트] ST 비트를 꺼서 명령 처리를 멈춘다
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
	// [비트] 디스크가 바쁘거나(BUSY) 데이터를 기다리는(DRQ) 동안 기다린다
	while ((port->tfd & (ATA_DEV_BUSY | ATA_DEV_DRQ)) && fallback < 200000)
	{
		if (GetTickCount() - start >= 500)
			break;
		__asm__ volatile("pause");
		fallback++;
	}

	// [비트] ST 비트: 명령 처리 시작
	port->cmd |= HBA_PxCMD_ST;
	DebugLog_Write("AHCI", "RECOVER_OK old(is=0x%X tfd=0x%X serr=0x%X ci=0x%X) new(tfd=0x%X ci=0x%X)",
	               oldIs, oldTfd, oldSerr, oldCi, port->tfd, port->ci);
	return TRUE;
}

/**
 *  비어 있는 명령 칸 찾기
 *
 *  입력   : port (HBA_PORT*) - 포트의 레지스터
 *  반환   : int - 칸 번호, 모두 쓰는 중이면 -1
 *  콜스택 : 부트로더 → START → Main() → … → BlockDev_ScanAll() → (콜백) sata_read() → ahci_readSectors() → ahci_read() → find_cmdslot()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) sata_read() → ahci_readSectors() → ahci_read() → find_cmdslot()
 *  호출하는 곳 : ahci_read(), ahci_write()
 */
int find_cmdslot(HBA_PORT *port)
{
    // [비트] 두 레지스터 가운데 하나라도 1이면 쓰는 중인 칸이다
    DWORD slots = (port->sact | port->ci);
    // [비트] CAP의 비트 12~8 = 명령 칸 수 - 1
    int num_of_slots = gabar ? (int)(((gabar->cap >> 8) & 0x1F) + 1) : 32;
    if (num_of_slots < 1) num_of_slots = 1;
    if (num_of_slots > 32) num_of_slots = 32;

    int i;
    for (i = 0; i < num_of_slots; i++)
    {
        // [비트] 비트 0이 0이면 빈 칸이다
        if ((slots & 1) == 0)
        {
            return i;
        }
        // [비트] 다음 칸의 비트를 비트 0으로 가져온다
        slots >>= 1;
    }

    return -1;
}

#define ATA_IDENT_MAX_LBA_EXT 200

/**
 *  찾은 디스크를 옛 장치 목록에도 등록
 *
 *  입력   : size (QWORD) - 디스크의 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → ahca_installDevice() → probe_port() → identify_port() → attach_ahci_disk()
 *  호출하는 곳 : identify_port()
 *  호출하는 함수 : AllocateMemory(), deviceManager_attachDisk()
 */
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

/**
 *  디스크에 IDENTIFY 명령을 보내 크기와 모델 이름 얻기
 *
 *  입력   : abar (HBA_MEM*) - 컨트롤러의 레지스터 (BAR5)
 *           port (HBA_PORT*) - 포트의 레지스터
 *           portno (int) - 포트 번호 (0~31)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → ahca_installDevice() → probe_port() → identify_port()
 *  호출하는 곳 : probe_port(), identify()
 *  호출하는 함수 : AllocateMemory(), memset(), attach_ahci_disk(), FreeMemory()
 */
void identify_port(HBA_MEM *abar, HBA_PORT *port, int portno)
{
	BYTE *buf = (BYTE*)AllocateMemory(1024);
	if (!buf)
		return;
	memset(buf, 0, 1024);

	port->is = (uint32_t)-1;
	// [비트] 위아래 32비트를 합쳐 명령 목록의 주소를 만든다
	HBA_CMD_HEADER *cmdhead = (HBA_CMD_HEADER*)(((QWORD)port->clbu << 32) | port->clb);
	cmdhead->cfl = sizeof(FIS_REG_H2D) / 4;
	cmdhead->w = 0;
	cmdhead->prdtl = 1;
	cmdhead->p = 1;

	// [비트] 위아래 32비트를 합쳐 명령 테이블의 주소를 만든다
	HBA_CMD_TBL *cmdtbl = (HBA_CMD_TBL*)(((QWORD)cmdhead->ctbau << 32) | cmdhead->ctba);
	memset(cmdtbl, 0, sizeof(HBA_CMD_TBL));

	QWORD qwBuf = (QWORD)buf;
	// [비트] 주소의 아래 32비트
	cmdtbl->prdt_entry[0].dba = (DWORD)(qwBuf & 0xFFFFFFFFULL);
	// [비트] 주소의 위 32비트
	cmdtbl->prdt_entry[0].dbau = (DWORD)(qwBuf >> 32);
	cmdtbl->prdt_entry[0].dbc = 511;
	cmdtbl->prdt_entry[0].i = 1;

	FIS_REG_H2D *cmdfis = (FIS_REG_H2D*)cmdtbl->cfis;
	cmdfis->fis_type = FIS_TYPE_REG_H2D;
	cmdfis->c = 1;
	cmdfis->command = ATA_CMD_IDENTIFY;

	int spin = 0;
	// [비트] 디스크가 바쁘거나(BUSY) 데이터를 기다리는(DRQ) 동안 기다린다
	while ((port->tfd & (ATA_DEV_BUSY | ATA_DEV_DRQ)) && spin < 1000000)
		spin++;

	port->ci = 1;

	spin = 0;
	// [비트] CI의 비트 0(0번 칸)이 꺼지면 명령이 끝난 것이다
	while ((port->ci & 1) != 0 && spin < 5000000)
	{
		// [비트] TFES: 디스크가 오류를 알렸다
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
		// [비트] IDENTIFY 85번 워드의 비트 0 = SMART 켜짐. 217번 워드가 1이면 회전하지 않는 디스크다
		info->smart = (((WORD*)buf)[85] & 1) != 0 && ((WORD*)buf)[85] != 0xFFFF;
		info->ssd = ((WORD*)buf)[217] == 1;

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

/**
 *  0번 디스크 확인 (옛 이름)
 *
 *  입력   : port (HBA_PORT*) - 포트의 레지스터
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : identify_port()
 */
void identify(HBA_PORT *port)
{
	identify_port(gabar, port, 0);
}

/**
 *  SATA 디스크 수
 *
 *  입력   : 없음
 *  반환   : int - 디스크 수
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → ahci_getDriveCount()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → ahci_getDriveCount()
 *  호출하는 곳 : DebugLog_Init(), BlockDev_ScanAll()
 */
int ahci_getDriveCount(void)
{
	return g_ahciDriveCount;
}

/**
 *  디스크의 섹터 수
 *
 *  입력   : idx (int) - 디스크 번호 (0부터)
 *  반환   : QWORD - 섹터 수 (512바이트 단위)
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → ahci_getDriveSectorCount()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → ahci_getDriveSectorCount()
 *  호출하는 곳 : BlockDev_ScanAll()
 */
QWORD ahci_getDriveSectorCount(int idx)
{
	if (idx < 0 || idx >= g_ahciDriveCount)
		return 0;
	return g_ahciDrives[idx].totalSectors;
}

/**
 *  디스크의 모델 이름
 *
 *  입력   : idx (int) - 디스크 번호 (0부터)
 *  반환   : const char* - 이름 문자열
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → ahci_getDriveModel()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → ahci_getDriveModel()
 *  호출하는 곳 : BlockDev_ScanAll()
 */
const char* ahci_getDriveModel(int idx)
{
	if (idx < 0 || idx >= g_ahciDriveCount)
		return "";
	return g_ahciDrives[idx].model;
}

/**
 *  디스크 읽기 (16섹터씩 나누어)
 *
 *  입력   : idx (int) - 디스크 번호 (0부터)
 *           lba (QWORD) - 시작 섹터
 *           count (DWORD) - 섹터 수
 *  출력   : buf (void*) - 읽은 데이터
 *  반환   : BOOL - 성공하면 TRUE. 디스크 끝을 넘으면 로그를 남기고 FALSE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) sata_read() → ahci_readSectors()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) sata_read() → ahci_readSectors()
 *  호출하는 곳 : sata_read()
 *  호출하는 함수 : DebugLog_Write(), ahci_read()
 */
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

/**
 *  디스크 쓰기 (16섹터씩 나누어)
 *
 *  입력   : idx (int) - 디스크 번호 (0부터)
 *           lba (QWORD) - 시작 섹터
 *           count (DWORD) - 섹터 수
 *           buf (const void*) - 쓸 데이터
 *  반환   : BOOL - 성공하면 TRUE. 디스크 끝을 넘으면 로그를 남기고 FALSE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) sata_write() → ahci_writeSectors()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) sata_write() → ahci_writeSectors()
 *  호출하는 곳 : sata_write()
 *  호출하는 함수 : DebugLog_Write(), ahci_write()
 */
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

/**
 *  디스크에서 데이터를 받는 명령 하나 보내기
 *
 *  기능   : 시간이 넘거나 오류가 나면 포트를 다시 시작한다
 *  입력   : port (HBA_PORT*) - 포트의 레지스터
 *           command (BYTE) - 명령 (ATA_CMD_READ_DMA_EX, ATA_CMD_SMART)
 *           feature (BYTE) - 명령의 세부 종류, 읽기면 0
 *           startl (QWORD) - 시작 섹터
 *           count (QWORD) - 섹터 수 (128까지)
 *  출력   : buf (QWORD*) - 읽은 데이터
 *  반환   : bool - 성공하면 true
 *  콜스택 : 부트로더 → START → Main() → … → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) sata_read() → ahci_readSectors() → ahci_read()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) sata_read() → ahci_readSectors() → ahci_read()
 *  호출하는 곳 : ahci_read(), ahci_getSmart()
 *  호출하는 함수 : ahci_recover_port(), GetTickCount(), DebugLog_Write(), printf(), Schedule(), find_cmdslot(), AllocateMemory(), memset(), FreeMemory(), memcpy()
 */
static bool ahci_data_in(HBA_PORT *port, BYTE command, BYTE feature, QWORD startl, QWORD count, QWORD *buf)
{
	if (!port || !buf || count == 0 || count > 8 * 16)
		return false;

	// If a previous command left error status set, recover the port first.
	// [비트] 지난 명령의 오류가 남아 있으면 먼저 포트를 다시 시작한다
	if (port->is & HBA_PxIS_ERR_MASK)
		ahci_recover_port(port);

	// Wait until the port is no longer busy before issuing a new command
	{
		QWORD start = GetTickCount();
		unsigned spin = 0;
		// [비트] 디스크가 바쁘거나(BUSY) 데이터를 기다리는(DRQ) 동안 기다린다
		while (port->tfd & (ATA_DEV_BUSY | ATA_DEV_DRQ))
		{
			if (GetTickCount() - start >= 5000 || spin >= 2000000)
			{
				DebugLog_Write("AHCI", "READ_BUSY_TIMEOUT lba=%lu cnt=%lu tfd=0x%X is=0x%X ci=0x%X",
				               startl, count, port->tfd, port->is, port->ci);
				ahci_recover_port(port);
				// [비트] 다시 시작한 뒤에도 바쁘면 포기한다
				if (port->tfd & (ATA_DEV_BUSY | ATA_DEV_DRQ))
				{
					printf("Port is hung\n");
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

	// [비트] 위아래 32비트를 합쳐 명령 목록의 주소를 만든다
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
	// [비트] 버퍼 조각 하나에 16섹터(8KB)씩이므로 16으로 나누어 올린다
	cmdheader->prdtl = (uint16_t)((count-1)>>4) + 1;	// PRDT entries count

	// [비트] 위아래 32비트를 합쳐 명령 테이블의 주소를 만든다
	HBA_CMD_TBL *cmdtbl = (HBA_CMD_TBL*)(((QWORD)cmdheader->ctbau << 32) | cmdheader->ctba);
	memset(cmdtbl, 0, sizeof(HBA_CMD_TBL) +
 		(cmdheader->prdtl-1)*sizeof(HBA_PRDT_ENTRY));

	QWORD qwRemain = count;
	QWORD qwBufAddr = (QWORD)dmaBuffer;
	int i=0;
	// 8K bytes (16 sectors) per PRDT
	for (i=0; i<cmdheader->prdtl-1; i++)
	{
		// [비트] 주소의 아래 32비트
		cmdtbl->prdt_entry[i].dba = (DWORD)(qwBufAddr & 0xFFFFFFFFULL);
		// [비트] 주소의 위 32비트
		cmdtbl->prdt_entry[i].dbau = (DWORD)(qwBufAddr >> 32);
		cmdtbl->prdt_entry[i].dbc = 8*1024-1;	// 8K bytes (0-based)
		cmdtbl->prdt_entry[i].i = 0;
		qwBufAddr += 8*1024;	// 8K bytes
		qwRemain -= 16;	// 16 sectors
	}
	// Last entry
	// [비트] 주소의 아래 32비트
	cmdtbl->prdt_entry[i].dba = (DWORD)(qwBufAddr & 0xFFFFFFFFULL);
	// [비트] 주소의 위 32비트
	cmdtbl->prdt_entry[i].dbau = (DWORD)(qwBufAddr >> 32);
	// [비트] 섹터 수에 512를 곱한다. 이 칸에는 바이트 수 - 1을 적는다
	cmdtbl->prdt_entry[i].dbc = (DWORD)((qwRemain<<9)-1);	// 512 bytes per sector
	cmdtbl->prdt_entry[i].i = 0;

	// Setup command
	FIS_REG_H2D *cmdfis = (FIS_REG_H2D*)(&cmdtbl->cfis);

	cmdfis->fis_type = FIS_TYPE_REG_H2D;
	cmdfis->c = 1;	// Command
	cmdfis->command = command;
	cmdfis->featurel = feature;

	// [비트] 섹터 번호를 낮은 바이트부터 여섯 칸에 나누어 적는다
	cmdfis->lba0 = (BYTE)startl & 0xff;
	cmdfis->lba1 = (BYTE)(startl>>8);
	cmdfis->lba2 = (BYTE)(startl>>16);
	// [비트] 비트 6 = 섹터 번호(LBA) 방식
	cmdfis->device = 1<<6;	// LBA mode

	// [비트] 섹터 번호의 비트 31~24
	cmdfis->lba3 = (BYTE)(startl>>24);
	cmdfis->lba4 = (BYTE)(startl>>32);
	cmdfis->lba5 = (BYTE)(startl>>40);

	// [비트] 섹터 수를 두 바이트로 나누어 적는다
	cmdfis->countl = count & 0xFF;
	cmdfis->counth = (count >> 8) & 0xFF;

	// [비트] 이 칸의 비트
	DWORD commandBit = 1U << slot;
	__asm__ volatile("mfence" ::: "memory");
	port->ci = commandBit;	// Issue command

	// Wait for completion with fast-spin then tick-based timeout
	QWORD start = GetTickCount();
	unsigned loops = 0;
	bool ok = true;
	// [비트] 비트가 꺼지면 명령이 끝난 것이다
	while ((port->ci & commandBit) != 0)
	{
		// [비트] 네 가지 오류 가운데 하나라도 있으면 그만둔다
		if (port->is & HBA_PxIS_ERR_MASK)
		{
			DebugLog_Write("AHCI", "READ_ERR lba=%lu cnt=%lu slot=%d is=0x%X tfd=0x%X serr=0x%X ci=0x%X",
			               startl, count, slot, port->is, port->tfd, port->serr, port->ci);
			printf("Read disk error\n");
			ok = false;
			break;
		}
		if (GetTickCount() - start >= 5000 || loops >= 20000000)
		{
			DebugLog_Write("AHCI", "READ_TIMEOUT lba=%lu cnt=%lu slot=%d dt=%lums is=0x%X tfd=0x%X serr=0x%X ci=0x%X",
			               startl, count, slot, GetTickCount() - start, port->is, port->tfd, port->serr, port->ci);
			printf("AHCI read timeout at sector %Q\n", startl);
			ok = false;
			break;
		}
		if (loops > 4000)
			Schedule();
		else
			__asm__ volatile("pause");
		loops++;
	}

	// [비트] 끝났어도 오류 비트가 있으면 실패다
	if (ok && (port->is & HBA_PxIS_ERR_MASK))
	{
		DebugLog_Write("AHCI", "READ_POST_ERR lba=%lu cnt=%lu is=0x%X tfd=0x%X serr=0x%X",
		               startl, count, port->is, port->tfd, port->serr);
		printf("Read disk error\n");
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
		// [비트] 다시 시작한 뒤에 명령이 남아 있지 않은지 확인한다
		if (recovered && (port->ci & commandBit) == 0)
			FreeMemory(dmaBuffer);
		return false;
	}

	memcpy(buf, dmaBuffer, (int)(count * 512));
	FreeMemory(dmaBuffer);
	return true;
}

/**
 *  읽기 명령 하나 보내기 (READ DMA EXT)
 *
 *  입력   : port (HBA_PORT*) - 포트의 레지스터
 *           startl (QWORD) - 시작 섹터
 *           count (QWORD) - 섹터 수 (128까지)
 *  출력   : buf (QWORD*) - 읽은 데이터
 *  반환   : bool - 성공하면 true
 *  콜스택 : 부트로더 → START → Main() → … → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) sata_read() → ahci_readSectors() → ahci_read()
 *  호출하는 곳 : ahci_readSectors(), ahci_diskio_read()
 *  호출하는 함수 : ahci_data_in()
 */
bool ahci_read(HBA_PORT *port, QWORD startl, QWORD count, QWORD *buf)
{
	return ahci_data_in(port, ATA_CMD_READ_DMA_EX, 0, startl, count, buf);
}

/**
 *  디스크의 상태 기록(SMART) 읽기. 디스크에 쓰지 않는다
 *
 *  입력   : idx (int) - 디스크 번호 (0부터)
 *  출력   : values (BYTE*) - 상태 값 512바이트
 *           limits (BYTE*) - 고장으로 보는 기준 512바이트. 디스크가 주지 않으면 모두 0
 *           ssd (BOOL*) - SSD면 TRUE
 *  반환   : BOOL - 읽었으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetDisk() → VFS_GetDisk() → DiskHealth_Read() → ahci_getSmart()
 *  호출하는 곳 : DiskHealth_Read()
 *  호출하는 함수 : ahci_data_in(), memset()
 */
BOOL ahci_getSmart(int idx, BYTE* values, BYTE* limits, BOOL* ssd)
{
	if (idx < 0 || idx >= g_ahciDriveCount)
		return FALSE;
	*ssd = g_ahciDrives[idx].ssd;
	if (!g_ahciDrives[idx].smart)
		return FALSE;
	gabar = g_ahciDrives[idx].abar;
	// [비트] 섹터 번호의 비트 23~8에 0xC24F를 넣어야 SMART 명령으로 받아들인다. 0xD0 = 값, 0xD1 = 기준
	if (!ahci_data_in(g_ahciDrives[idx].port, ATA_CMD_SMART, 0xD0, 0xC24F00, 1, (QWORD*)values))
		return FALSE;
	if (!ahci_data_in(g_ahciDrives[idx].port, ATA_CMD_SMART, 0xD1, 0xC24F00, 1, (QWORD*)limits))
		memset(limits, 0, 512);
	return TRUE;
}


/**
 *  쓰기 명령 하나 보내기 (WRITE DMA EXT)
 *
 *  기능   : 데이터를 따로 할당한 버퍼에 복사해서 보낸다. 끝나지 않은 명령의 버퍼는 디스크가 아직 쓸 수 있어 풀지 않는다
 *  입력   : port (HBA_PORT*) - 포트의 레지스터
 *           startl (QWORD) - 시작 섹터
 *           count (QWORD) - 섹터 수 (128까지)
 *           buf (QWORD) - 쓸 데이터의 주소
 *  반환   : int - 성공하면 1, 실패하면 0
 *  콜스택 : 부트로더 → START → Main() → … → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) sata_write() → ahci_writeSectors() → ahci_write()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) sata_write() → ahci_writeSectors() → ahci_write()
 *  호출하는 곳 : ahci_writeSectors(), ahci_diskio_write()
 *  호출하는 함수 : GetTickCount(), Sleep(), find_cmdslot(), printf(), AllocateMemory(), memcpy(), memset(), DebugLog_Write(), ahci_recover_port(), FreeMemory(), Schedule()
 */
int ahci_write(HBA_PORT *port, QWORD startl, QWORD count, QWORD buf)
{
        if (count == 0 || count > 8 * 16 || port->ci != 0 || port->sact != 0)
            return 0;

        QWORD start = GetTickCount();
        // [비트] 디스크가 바쁘거나(BUSY) 데이터를 기다리는(DRQ) 동안 기다린다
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
        	printf(" cant found cmdslot %d\n",port);
        	return 0;
        }
        // [비트] 위아래 32비트를 합쳐 명령 목록의 주소를 만든다
        uint64_t addr = (((uint64_t)port->clbu << 32) | port->clb);
        HBA_CMD_HEADER *cmdheader = (HBA_CMD_HEADER*)addr;

        // Keep the DMA source owned by the driver if completion times out.
        BYTE* dmaBuffer = AllocateMemory(count * 512);
        if (!dmaBuffer)
            return 0;
        memcpy(dmaBuffer, (void*)buf, count * 512);

        cmdheader += slot;
        cmdheader->prdbc = 0;
        cmdheader->cfl = sizeof(FIS_REG_H2D)/sizeof(DWORD);     // Command FIS size
        cmdheader->w = 1;               // Write to device
        cmdheader->c = 0;
        cmdheader->p = 0;
        // 8K bytes (16 sectors) per PRDT
        // [비트] 버퍼 조각 하나에 16섹터(8KB)씩이므로 16으로 나누어 올린다
        cmdheader->prdtl = (WORD)((count-1)>>4) + 1;    // PRDT entries count

        // [비트] 위아래 32비트를 합쳐 명령 테이블의 주소를 만든다
        addr = (((uint64_t)cmdheader->ctbau << 32) | cmdheader->ctba);
        HBA_CMD_TBL *cmdtbl = (HBA_CMD_TBL*)(addr);
        memset(cmdtbl, 0, sizeof(HBA_CMD_TBL) + (cmdheader->prdtl - 1) * sizeof(HBA_PRDT_ENTRY));
        QWORD qwRemain = count;
        QWORD qwBufAddr = (QWORD)dmaBuffer;
        int i = 0;
        // 8K bytes (16 sectors) per PRDT
        for (i=0; i<cmdheader->prdtl-1; i++)
        {
               // [비트] 주소의 아래 32비트
               cmdtbl->prdt_entry[i].dba = (DWORD)(qwBufAddr & 0xFFFFFFFFULL);
               // [비트] 주소의 위 32비트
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

        // [비트] 주소의 아래 32비트
        cmdtbl->prdt_entry[i].dba = (DWORD)(qwBufAddr & 0xFFFFFFFFULL);
        // [비트] 주소의 위 32비트
        cmdtbl->prdt_entry[i].dbau = (DWORD)(qwBufAddr >> 32);
        // [비트] 섹터 수에 512를 곱한다. 이 칸에는 바이트 수 - 1을 적는다
        cmdtbl->prdt_entry[i].dbc = (DWORD)((qwRemain << 9) - 1);   // 512 bytes per sector (0-based)
        cmdtbl->prdt_entry[i].i = 0;


        // Setup command
        FIS_REG_H2D *cmdfis = (FIS_REG_H2D*)(&cmdtbl->cfis);

        cmdfis->fis_type = FIS_TYPE_REG_H2D;
        cmdfis->c = 1;  // Command
        cmdfis->command = ATA_CMD_WRITE_DMA_EX;

        // [비트] 섹터 번호를 낮은 바이트부터 여섯 칸에 나누어 적는다
        cmdfis->lba0 = (BYTE)startl & 0xff;
        cmdfis->lba1 = (BYTE)(startl>>8);
        cmdfis->lba2 = (BYTE)(startl>>16);
        // [비트] 비트 6 = 섹터 번호(LBA) 방식
        cmdfis->device = 1<<6;  // LBA mode

        // [비트] 섹터 번호의 비트 31~24
        cmdfis->lba3 = (BYTE)(startl>>24);
        cmdfis->lba4 = (BYTE)(startl>>32);
        cmdfis->lba5 = (BYTE)(startl>>40);

        // [비트] 섹터 수를 두 바이트로 나누어 적는다
        cmdfis->countl = count & 0xff;
        cmdfis->counth = (count>>8) & 0xff;

        // [비트] 이 칸의 비트
        DWORD commandBit = 1U << slot;
        __asm__ volatile("mfence" ::: "memory");
        port->ci = commandBit;
        start = GetTickCount();
        unsigned loops = 0;
        // [비트] 비트가 꺼지면 명령이 끝난 것이다
        while (port->ci & commandBit)
        {
            // [비트] 오류가 나거나 5초가 지나면 그만둔다
            if ((port->is & HBA_PxIS_ERR_MASK) || GetTickCount() - start >= 5000)
            {
                DebugLog_Write("AHCI", "WRITE_ERR_OR_TIMEOUT lba=%lu cnt=%lu dt=%lums is=0x%X tfd=0x%X serr=0x%X ci=0x%X",
                               startl, count, GetTickCount() - start, port->is, port->tfd, port->serr, port->ci);
                printf("AHCI write did not complete at sector %Q\n", startl);
                // [비트] 다시 시작한 뒤에 명령이 남아 있지 않은지 확인한다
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

        // [비트] 오류 비트가 하나도 없으면 성공
        int ok = (port->is & HBA_PxIS_ERR_MASK) == 0;
        if (!ok)
            ahci_recover_port(port);
        FreeMemory(dmaBuffer);
        return ok;
}

