#include "nvme.h"
#include "../DynamicMemory.h"
#include "../Synchronization.h"
#include "../Utility.h"
#include "../Console.h"
#include "../DebugLog.h"

// NVMe Controller MMIO Register Offsets (NVMe 1.4 Spec)
#define NVME_REG_CAP        0x0000  // 64-bit Controller Capabilities
#define NVME_REG_VS         0x0008  // 32-bit Version
#define NVME_REG_INTMS      0x000C
#define NVME_REG_INTMC      0x0010
#define NVME_REG_CC         0x0014  // 32-bit Controller Configuration
#define NVME_REG_CSTS       0x001C  // 32-bit Controller Status
#define NVME_REG_AQA        0x0024  // 32-bit Admin Queue Attributes
#define NVME_REG_ASQ        0x0028  // 64-bit Admin SQ Base Address
#define NVME_REG_ACQ        0x0030  // 64-bit Admin CQ Base Address

// Admin Opcodes
#define NVME_ADMIN_CREATE_IOSQ  0x01
#define NVME_ADMIN_CREATE_IOCQ  0x05
#define NVME_ADMIN_IDENTIFY     0x06

// NVM I/O Opcodes
#define NVME_CMD_WRITE          0x01
#define NVME_CMD_READ           0x02

#define NVME_QUEUE_DEPTH        32

#pragma pack(push, 1)
typedef struct {
    DWORD cdw0;     // opcode[7:0], flags[15:8], cid[31:16]
    DWORD nsid;
    DWORD rsvd2;
    DWORD rsvd3;
    QWORD mptr;
    QWORD prp1;
    QWORD prp2;
    DWORD cdw10;
    DWORD cdw11;
    DWORD cdw12;
    DWORD cdw13;
    DWORD cdw14;
    DWORD cdw15;
} NVME_SQE;

typedef struct {
    DWORD result;
    DWORD rsvd;
    WORD  sqHead;
    WORD  sqId;
    WORD  cid;
    WORD  status;   // bit 0 = Phase Tag, bits 15:1 = Status Field
} NVME_CQE;
#pragma pack(pop)

typedef struct {
    volatile BYTE* mmio;
    DWORD          doorbellStride;  // 4 << DSTRD
    NVME_SQE*      adminSQ;
    NVME_CQE*      adminCQ;
    void*          adminSQRaw;
    void*          adminCQRaw;
    WORD           adminSQTail;
    WORD           adminCQHead;
    WORD           adminCQPhase;

    NVME_SQE*      ioSQ;
    NVME_CQE*      ioCQ;
    void*          ioSQRaw;
    void*          ioCQRaw;
    WORD           ioSQTail;
    WORD           ioCQHead;
    WORD           ioCQPhase;

    BYTE*          dmaPage;         // 4KB-aligned single-page bounce buffer
    void*          dmaPageRaw;
    WORD           nextCid;
    MUTEX          lock;
    char           model[44];
    BOOL           ready;
} NVME_CTRL;

typedef struct {
    NVME_CTRL* ctrl;
    DWORD      nsid;
    DWORD      lbaSize;         // native LBA size (512 or 4096)
    QWORD      totalNativeLBAs;
    QWORD      total512Sectors; // exposed 512-byte sectors for VFS
    char       model[44];
    BOOL       used;
} NVME_DRIVE;

static NVME_CTRL  gs_nvmeCtrls[NVME_MAX_CONTROLLERS];
static int        gs_nvmeCtrlCount = 0;
static NVME_DRIVE gs_nvmeDrives[NVME_MAX_DRIVES];
static int        gs_nvmeDriveCount = 0;

static inline DWORD nvme_rd32(NVME_CTRL* c, DWORD off)
{
    return *(volatile DWORD*)(c->mmio + off);
}

static inline void nvme_wr32(NVME_CTRL* c, DWORD off, DWORD val)
{
    *(volatile DWORD*)(c->mmio + off) = val;
}

static inline QWORD nvme_rd64(NVME_CTRL* c, DWORD off)
{
    DWORD lo = *(volatile DWORD*)(c->mmio + off);
    DWORD hi = *(volatile DWORD*)(c->mmio + off + 4);
    return ((QWORD)hi << 32) | (QWORD)lo;
}

static inline void nvme_wr64(NVME_CTRL* c, DWORD off, QWORD val)
{
    *(volatile DWORD*)(c->mmio + off)     = (DWORD)(val & 0xFFFFFFFFULL);
    *(volatile DWORD*)(c->mmio + off + 4) = (DWORD)(val >> 32);
}

static void* nvme_alloc_page4k(void** outRaw)
{
    void* raw = AllocateMemory(8192);
    if (!raw)
    {
        if (outRaw) *outRaw = NULL;
        return NULL;
    }
    if (outRaw) *outRaw = raw;
    QWORD aligned = ((QWORD)raw + 4095ULL) & ~4095ULL;
    MemSet((void*)aligned, 0, 4096);
    return (void*)aligned;
}

static void nvme_ring_sq(NVME_CTRL* c, WORD qid, WORD tail)
{
    DWORD off = 0x1000U + (DWORD)(2 * qid) * c->doorbellStride;
    __asm__ volatile("mfence" ::: "memory");
    nvme_wr32(c, off, (DWORD)tail);
}

static void nvme_ring_cq(NVME_CTRL* c, WORD qid, WORD head)
{
    DWORD off = 0x1000U + (DWORD)(2 * qid + 1) * c->doorbellStride;
    __asm__ volatile("mfence" ::: "memory");
    nvme_wr32(c, off, (DWORD)head);
}

static BOOL nvme_submit_sync(NVME_CTRL* c, BOOL isAdmin, const NVME_SQE* cmd, DWORD* outResult)
{
    NVME_SQE* sq    = isAdmin ? c->adminSQ : c->ioSQ;
    NVME_CQE* cq    = isAdmin ? c->adminCQ : c->ioCQ;
    WORD*     pTail = isAdmin ? &c->adminSQTail : &c->ioSQTail;
    WORD*     pHead = isAdmin ? &c->adminCQHead : &c->ioCQHead;
    WORD*     pPhase= isAdmin ? &c->adminCQPhase : &c->ioCQPhase;
    WORD      qid   = isAdmin ? 0 : 1;

    WORD cid = ++c->nextCid;
    if (cid == 0) cid = ++c->nextCid;

    NVME_SQE sqe = *cmd;
    sqe.cdw0 = (sqe.cdw0 & 0xFFFFU) | ((DWORD)cid << 16);

    WORD tail = *pTail;
    sq[tail] = sqe;
    tail = (WORD)((tail + 1) % NVME_QUEUE_DEPTH);
    *pTail = tail;

    nvme_ring_sq(c, qid, tail);

    // Poll completion queue with bounded timeout (~3000ms)
    QWORD t0 = GetTickCount();
    int spin = 0;
    while (1)
    {
        __asm__ volatile("lfence" ::: "memory");
        volatile NVME_CQE* cqe = &cq[*pHead];
        WORD st = cqe->status;
        if ((st & 1U) == *pPhase)
        {
            DWORD res = cqe->result;
            WORD sc = (WORD)(st >> 1);
            WORD nextHead = (WORD)((*pHead + 1) % NVME_QUEUE_DEPTH);
            if (nextHead == 0) *pPhase ^= 1U;
            *pHead = nextHead;
            nvme_ring_cq(c, qid, nextHead);
            if (outResult) *outResult = res;
            return (sc == 0) ? TRUE : FALSE;
        }
        if (++spin > 2000)
        {
            spin = 0;
            if ((GetTickCount() - t0) > 3000ULL)
            {
                DebugLog_Write("NVME", "TIMEOUT qid=%u op=0x%X cid=%u",
                               (DWORD)qid, (DWORD)(cmd->cdw0 & 0xFFU), (DWORD)cid);
                return FALSE;
            }
            Pause();
        }
    }
}

static void nvme_copy_trimmed(char* dst, const BYTE* src, int len)
{
    int i;
    for (i = 0; i < len; i++)
    {
        char ch = (char)src[i];
        dst[i] = (ch >= 0x20 && ch < 0x7F) ? ch : ' ';
    }
    dst[len] = '\0';
    for (i = len - 1; i >= 0 && dst[i] == ' '; i--)
        dst[i] = '\0';
}

void nvme_installDevice(pciDev_t* pciDev)
{
    if (!pciDev || gs_nvmeCtrlCount >= NVME_MAX_CONTROLLERS)
        return;

    // Enable Memory Space (bit 1) + Bus Master (bit 2) + disable legacy INTx (bit 10)
    WORD cmdReg = (WORD)pci_configRead(pciDev, PCI_COMMAND, 2);
    cmdReg |= 0x0006;
    cmdReg &= ~0x0400;
    pci_configWrite_word(pciDev, PCI_COMMAND, cmdReg);

    // BAR0 is 64-bit MMIO on NVMe (BAR0 low + BAR1 high)
    DWORD bar0 = pci_configRead(pciDev, PCI_BAR0, 4);
    DWORD bar1 = pci_configRead(pciDev, PCI_BAR1, 4);
    if (bar0 & 1U)
        return; // I/O BAR invalid for NVMe
    QWORD mmioBase = (QWORD)(bar0 & ~0xFULL);
    if (((bar0 >> 1) & 3U) == 2U)
        mmioBase |= ((QWORD)bar1 << 32);
    if (mmioBase == 0)
        return;

    pci_mapMMIO((uintptr_t)mmioBase, 0x20000);
    NVME_CTRL* c = &gs_nvmeCtrls[gs_nvmeCtrlCount];
    MemSet(c, 0, sizeof(NVME_CTRL));
    InitializeMutex(&c->lock);
    c->mmio = (volatile BYTE*)mmioBase;

    QWORD cap = nvme_rd64(c, NVME_REG_CAP);
    DWORD dstrd = (DWORD)((cap >> 32) & 0xFULL);
    c->doorbellStride = 4U << dstrd;

    // 1. Disable controller and wait for CSTS.RDY == 0
    DWORD cc = nvme_rd32(c, NVME_REG_CC);
    if (cc & 1U)
    {
        nvme_wr32(c, NVME_REG_CC, cc & ~1U);
        QWORD t0 = GetTickCount();
        while ((nvme_rd32(c, NVME_REG_CSTS) & 1U) != 0)
        {
            if (GetTickCount() - t0 > 3000ULL)
            {
                DebugLog_Write("NVME", "RESET_TIMEOUT mmio=0x%Q", mmioBase);
                return;
            }
            Pause();
        }
    }

    // 2. Allocate 4KB-aligned Admin SQ/CQ, I/O SQ/CQ, and DMA page
    c->adminSQ = (NVME_SQE*)nvme_alloc_page4k(&c->adminSQRaw);
    c->adminCQ = (NVME_CQE*)nvme_alloc_page4k(&c->adminCQRaw);
    c->ioSQ    = (NVME_SQE*)nvme_alloc_page4k(&c->ioSQRaw);
    c->ioCQ    = (NVME_CQE*)nvme_alloc_page4k(&c->ioCQRaw);
    c->dmaPage = (BYTE*)nvme_alloc_page4k(&c->dmaPageRaw);
    if (!c->adminSQ || !c->adminCQ || !c->ioSQ || !c->ioCQ || !c->dmaPage)
        return;

    c->adminCQPhase = 1;
    c->ioCQPhase    = 1;

    // 3. Configure AQA, ASQ, ACQ and enable controller (IOSQES=6 (64B), IOCQES=4 (16B), MPS=0 (4KB))
    DWORD aqa = ((DWORD)(NVME_QUEUE_DEPTH - 1) << 16) | (DWORD)(NVME_QUEUE_DEPTH - 1);
    nvme_wr32(c, NVME_REG_AQA, aqa);
    nvme_wr64(c, NVME_REG_ASQ, (QWORD)c->adminSQ);
    nvme_wr64(c, NVME_REG_ACQ, (QWORD)c->adminCQ);
    nvme_wr32(c, NVME_REG_INTMS, 0xFFFFFFFFU); // Polling mode

    DWORD newCC = (4U << 20) | (6U << 16) | 1U;
    nvme_wr32(c, NVME_REG_CC, newCC);

    QWORD t0 = GetTickCount();
    while ((nvme_rd32(c, NVME_REG_CSTS) & 1U) == 0)
    {
        if (nvme_rd32(c, NVME_REG_CSTS) & 2U)
        {
            DebugLog_Write("NVME", "CTRL_FATAL mmio=0x%Q", mmioBase);
            return;
        }
        if (GetTickCount() - t0 > 3000ULL)
        {
            DebugLog_Write("NVME", "ENABLE_TIMEOUT mmio=0x%Q", mmioBase);
            return;
        }
        Pause();
    }

    // 4. Identify Controller (CNS = 1)
    NVME_SQE idCmd;
    MemSet(&idCmd, 0, sizeof(idCmd));
    idCmd.cdw0  = NVME_ADMIN_IDENTIFY;
    idCmd.prp1  = (QWORD)c->dmaPage;
    idCmd.cdw10 = 1; // CNS = Identify Controller
    if (!nvme_submit_sync(c, TRUE, &idCmd, NULL))
    {
        DebugLog_Write("NVME", "IDENTIFY_CTRL_FAIL mmio=0x%Q", mmioBase);
        return;
    }

    nvme_copy_trimmed(c->model, c->dmaPage + 24, 40);
    DWORD nn = *(DWORD*)(c->dmaPage + 516); // Number of Namespaces
    if (nn == 0) nn = 1;
    if (nn > 4) nn = 4;

    // 5. Create I/O Completion Queue (QID=1) & I/O Submission Queue (QID=1)
    NVME_SQE cqCmd;
    MemSet(&cqCmd, 0, sizeof(cqCmd));
    cqCmd.cdw0  = NVME_ADMIN_CREATE_IOCQ;
    cqCmd.prp1  = (QWORD)c->ioCQ;
    cqCmd.cdw10 = ((DWORD)(NVME_QUEUE_DEPTH - 1) << 16) | 1U;
    cqCmd.cdw11 = 1U; // PC=1 (Physically Contiguous), IEN=0
    if (!nvme_submit_sync(c, TRUE, &cqCmd, NULL))
    {
        DebugLog_Write("NVME", "CREATE_IOCQ_FAIL");
        return;
    }

    NVME_SQE sqCmd;
    MemSet(&sqCmd, 0, sizeof(sqCmd));
    sqCmd.cdw0  = NVME_ADMIN_CREATE_IOSQ;
    sqCmd.prp1  = (QWORD)c->ioSQ;
    sqCmd.cdw10 = ((DWORD)(NVME_QUEUE_DEPTH - 1) << 16) | 1U;
    sqCmd.cdw11 = (1U << 16) | 1U; // CQID=1, PC=1
    if (!nvme_submit_sync(c, TRUE, &sqCmd, NULL))
    {
        DebugLog_Write("NVME", "CREATE_IOSQ_FAIL");
        return;
    }

    c->ready = TRUE;
    gs_nvmeCtrlCount++;

    // 6. Identify each active Namespace (NSID 1..nn)
    DWORD ns;
    for (ns = 1; ns <= nn && gs_nvmeDriveCount < NVME_MAX_DRIVES; ns++)
    {
        MemSet(c->dmaPage, 0, 4096);
        MemSet(&idCmd, 0, sizeof(idCmd));
        idCmd.cdw0  = NVME_ADMIN_IDENTIFY;
        idCmd.nsid  = ns;
        idCmd.prp1  = (QWORD)c->dmaPage;
        idCmd.cdw10 = 0; // CNS = Identify Namespace
        if (!nvme_submit_sync(c, TRUE, &idCmd, NULL))
            continue;

        QWORD nsze = *(QWORD*)(c->dmaPage + 0);
        if (nsze == 0)
            continue;
        BYTE flbas = c->dmaPage[26] & 0x0F;
        DWORD lbaf = *(DWORD*)(c->dmaPage + 128 + flbas * 4);
        BYTE lbads = (BYTE)((lbaf >> 16) & 0xFF);
        DWORD lbaSize = (lbads >= 9 && lbads <= 12) ? (1U << lbads) : 512U;

        NVME_DRIVE* drv = &gs_nvmeDrives[gs_nvmeDriveCount++];
        drv->ctrl            = c;
        drv->nsid            = ns;
        drv->lbaSize         = lbaSize;
        drv->totalNativeLBAs = nsze;
        drv->total512Sectors = nsze * (QWORD)(lbaSize / 512U);
        MemCpy(drv->model, c->model, sizeof(drv->model));
        drv->used            = TRUE;

        Printf("[NVMe] Drive %d: %s (NSID=%u, LBA=%uB, %u MB)\n",
               gs_nvmeDriveCount - 1, drv->model, ns, lbaSize,
               (DWORD)((drv->total512Sectors * 512ULL) / (1024ULL * 1024ULL)));
        DebugLog_Write("NVME", "READY drv=%d nsid=%u lbaSz=%u sec512=%lu model='%s'",
                       gs_nvmeDriveCount - 1, ns, lbaSize, drv->total512Sectors, drv->model);
    }
}

int nvme_getDriveCount(void)
{
    return gs_nvmeDriveCount;
}

QWORD nvme_getDriveSectorCount(int driveIdx)
{
    if (driveIdx < 0 || driveIdx >= gs_nvmeDriveCount || !gs_nvmeDrives[driveIdx].used)
        return 0;
    return gs_nvmeDrives[driveIdx].total512Sectors;
}

DWORD nvme_getDriveSectorSize(int driveIdx)
{
    if (driveIdx < 0 || driveIdx >= gs_nvmeDriveCount || !gs_nvmeDrives[driveIdx].used)
        return 512;
    return 512; // Exposed uniformly as 512-byte sectors to VFS (handles 4K native transparently)
}

const char* nvme_getDriveModel(int driveIdx)
{
    if (driveIdx < 0 || driveIdx >= gs_nvmeDriveCount || !gs_nvmeDrives[driveIdx].used)
        return "";
    return gs_nvmeDrives[driveIdx].model;
}

static BOOL nvme_io_native(NVME_DRIVE* drv, BOOL isWrite, QWORD nativeLba, DWORD nativeCount)
{
    NVME_SQE cmd;
    MemSet(&cmd, 0, sizeof(cmd));
    cmd.cdw0  = isWrite ? NVME_CMD_WRITE : NVME_CMD_READ;
    cmd.nsid  = drv->nsid;
    cmd.prp1  = (QWORD)drv->ctrl->dmaPage;
    cmd.cdw10 = (DWORD)(nativeLba & 0xFFFFFFFFULL);
    cmd.cdw11 = (DWORD)(nativeLba >> 32);
    cmd.cdw12 = (nativeCount - 1U) & 0xFFFFU;
    return nvme_submit_sync(drv->ctrl, FALSE, &cmd, NULL);
}

BOOL nvme_readSectors(int driveIdx, QWORD lba, DWORD count, void* buffer)
{
    if (driveIdx < 0 || driveIdx >= gs_nvmeDriveCount || !buffer || count == 0)
        return FALSE;
    NVME_DRIVE* drv = &gs_nvmeDrives[driveIdx];
    if (!drv->used || !drv->ctrl || !drv->ctrl->ready)
        return FALSE;
    if (lba >= drv->total512Sectors || lba + count > drv->total512Sectors)
        return FALSE;

    Lock(&drv->ctrl->lock);
    BYTE* dst = (BYTE*)buffer;
    BOOL ok = TRUE;

    if (drv->lbaSize == 512)
    {
        DWORD remain = count;
        QWORD cur = lba;
        while (remain > 0)
        {
            DWORD chunk = (remain > 8) ? 8 : remain; // 8 * 512 = 4096B (fits 1 PRP page!)
            if (!nvme_io_native(drv, FALSE, cur, chunk))
            {
                ok = FALSE;
                break;
            }
            MemCpy(dst, drv->ctrl->dmaPage, (int)(chunk * 512));
            dst += chunk * 512;
            cur += chunk;
            remain -= chunk;
        }
    }
    else
    {
        // Transparent 4KB native LBA -> 512B sector translation
        DWORD ratio = drv->lbaSize / 512U;
        DWORD i;
        for (i = 0; i < count; i++)
        {
            QWORD natLba = (lba + i) / ratio;
            DWORD subIdx = (DWORD)((lba + i) % ratio);
            if (!nvme_io_native(drv, FALSE, natLba, 1))
            {
                ok = FALSE;
                break;
            }
            MemCpy(dst + i * 512, drv->ctrl->dmaPage + subIdx * 512, 512);
        }
    }

    Unlock(&drv->ctrl->lock);
    return ok;
}

BOOL nvme_writeSectors(int driveIdx, QWORD lba, DWORD count, const void* buffer)
{
    if (driveIdx < 0 || driveIdx >= gs_nvmeDriveCount || !buffer || count == 0)
        return FALSE;
    NVME_DRIVE* drv = &gs_nvmeDrives[driveIdx];
    if (!drv->used || !drv->ctrl || !drv->ctrl->ready)
        return FALSE;
    if (lba >= drv->total512Sectors || lba + count > drv->total512Sectors)
        return FALSE;

    Lock(&drv->ctrl->lock);
    const BYTE* src = (const BYTE*)buffer;
    BOOL ok = TRUE;

    if (drv->lbaSize == 512)
    {
        DWORD remain = count;
        QWORD cur = lba;
        while (remain > 0)
        {
            DWORD chunk = (remain > 8) ? 8 : remain;
            MemCpy(drv->ctrl->dmaPage, src, (int)(chunk * 512));
            if (!nvme_io_native(drv, TRUE, cur, chunk))
            {
                ok = FALSE;
                break;
            }
            src += chunk * 512;
            cur += chunk;
            remain -= chunk;
        }
    }
    else
    {
        // Read-modify-write for 4KB native LBA
        DWORD ratio = drv->lbaSize / 512U;
        DWORD i;
        for (i = 0; i < count; i++)
        {
            QWORD natLba = (lba + i) / ratio;
            DWORD subIdx = (DWORD)((lba + i) % ratio);
            if (!nvme_io_native(drv, FALSE, natLba, 1))
            {
                ok = FALSE;
                break;
            }
            MemCpy(drv->ctrl->dmaPage + subIdx * 512, src + i * 512, 512);
            if (!nvme_io_native(drv, TRUE, natLba, 1))
            {
                ok = FALSE;
                break;
            }
        }
    }

    Unlock(&drv->ctrl->lock);
    return ok;
}
