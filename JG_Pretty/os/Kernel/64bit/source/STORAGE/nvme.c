/**
 *  파일 : STORAGE/nvme.c
 *
 *  전체 기능 : NVMe SSD 드라이버
 *    명령은 메모리에 있는 원형 큐(제출 큐)에 넣고, 도어벨 레지스터에 새 끝 위치를 적어 알린다. 결과는 완료 큐에 온다
 *    완료 큐의 새 항목은 위상 비트(phase)로 알아본다. 큐를 한 바퀴 돌 때마다 이 비트의 뜻이 뒤집힌다
 *    관리용 큐 하나와 읽기/쓰기용 큐 하나를 쓰고, 인터럽트 없이 끝날 때까지 기다린다. 데이터는 4KB 버퍼를 거친다
 *
 *  이 파일을 쓰는 곳 : FS/blockdev.c, PCI.c, DebugLog.c, SettingsApp.c, WebBrowser.c
 */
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
#define NVME_ADMIN_GET_LOG      0x02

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

/**
 *  32비트 레지스터 읽기
 *
 *  입력   : c (NVME_CTRL*) - 컨트롤러
 *           off (DWORD) - 레지스터의 위치
 *  반환   : DWORD - 값
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → nvme_installDevice() → nvme_rd32()
 *  호출하는 곳 : nvme_installDevice()
 */
static inline DWORD nvme_rd32(NVME_CTRL* c, DWORD off)
{
    return *(volatile DWORD*)(c->mmio + off);
}

/**
 *  32비트 레지스터 쓰기
 *
 *  입력   : c (NVME_CTRL*) - 컨트롤러
 *           off (DWORD) - 레지스터의 위치
 *           val (DWORD) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → nvme_installDevice() → nvme_wr32()
 *  호출하는 곳 : nvme_ring_sq(), nvme_ring_cq(), nvme_installDevice()
 */
static inline void nvme_wr32(NVME_CTRL* c, DWORD off, DWORD val)
{
    *(volatile DWORD*)(c->mmio + off) = val;
}

/**
 *  64비트 레지스터 읽기
 *
 *  입력   : c (NVME_CTRL*) - 컨트롤러
 *           off (DWORD) - 레지스터의 위치
 *  반환   : QWORD - 값
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → nvme_installDevice() → nvme_rd64()
 *  호출하는 곳 : nvme_installDevice()
 */
static inline QWORD nvme_rd64(NVME_CTRL* c, DWORD off)
{
    DWORD lo = *(volatile DWORD*)(c->mmio + off);
    DWORD hi = *(volatile DWORD*)(c->mmio + off + 4);
    // [비트] 위 32비트를 밀어 합친다
    return ((QWORD)hi << 32) | (QWORD)lo;
}

/**
 *  64비트 레지스터 쓰기
 *
 *  입력   : c (NVME_CTRL*) - 컨트롤러
 *           off (DWORD) - 레지스터의 위치
 *           val (QWORD) - 쓸 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → nvme_installDevice() → nvme_wr64()
 *  호출하는 곳 : nvme_installDevice()
 */
static inline void nvme_wr64(NVME_CTRL* c, DWORD off, QWORD val)
{
    // [비트] 아래 32비트
    *(volatile DWORD*)(c->mmio + off)     = (DWORD)(val & 0xFFFFFFFFULL);
    // [비트] 위 32비트
    *(volatile DWORD*)(c->mmio + off + 4) = (DWORD)(val >> 32);
}

/**
 *  4096의 배수 주소에서 시작하는 4KB 메모리 얻기
 *
 *  입력   : 없음
 *  출력   : outRaw (void**) - 실제로 할당한 주소 (풀 때 쓴다)
 *  반환   : void* - 0으로 채운 4KB, 실패하면 NULL
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → nvme_installDevice() → nvme_alloc_page4k()
 *  호출하는 곳 : nvme_installDevice()
 *  호출하는 함수 : AllocateMemory(), memset()
 */
static void* nvme_alloc_page4k(void** outRaw)
{
    void* raw = AllocateMemory(8192);
    if (!raw)
    {
        if (outRaw) *outRaw = NULL;
        return NULL;
    }
    if (outRaw) *outRaw = raw;
    // [비트] 4095를 더하고 아래 12비트를 지워 4096의 배수로 올린다
    QWORD aligned = ((QWORD)raw + 4095ULL) & ~4095ULL;
    memset((void*)aligned, 0, 4096);
    return (void*)aligned;
}

/**
 *  제출 큐의 도어벨 누르기 (새 명령이 있다고 알림)
 *
 *  입력   : c (NVME_CTRL*) - 컨트롤러
 *           qid (WORD) - 큐 번호 (0 = 관리용, 1 = 읽기/쓰기용)
 *           tail (WORD) - 새 끝 위치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → nvme_installDevice() → nvme_submit_sync() → nvme_ring_sq()
 *  호출하는 곳 : nvme_submit_sync()
 *  호출하는 함수 : nvme_wr32()
 */
static void nvme_ring_sq(NVME_CTRL* c, WORD qid, WORD tail)
{
    DWORD off = 0x1000U + (DWORD)(2 * qid) * c->doorbellStride;
    __asm__ volatile("mfence" ::: "memory");
    nvme_wr32(c, off, (DWORD)tail);
}

/**
 *  완료 큐의 도어벨 누르기 (결과를 읽었다고 알림)
 *
 *  입력   : c (NVME_CTRL*) - 컨트롤러
 *           qid (WORD) - 큐 번호 (0 = 관리용, 1 = 읽기/쓰기용)
 *           head (WORD) - 새 처음 위치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → nvme_installDevice() → nvme_submit_sync() → nvme_ring_cq()
 *  호출하는 곳 : nvme_submit_sync()
 *  호출하는 함수 : nvme_wr32()
 */
static void nvme_ring_cq(NVME_CTRL* c, WORD qid, WORD head)
{
    DWORD off = 0x1000U + (DWORD)(2 * qid + 1) * c->doorbellStride;
    __asm__ volatile("mfence" ::: "memory");
    nvme_wr32(c, off, (DWORD)head);
}

/**
 *  명령 하나를 보내고 끝날 때까지 기다리기
 *
 *  입력   : c (NVME_CTRL*) - 컨트롤러
 *           isAdmin (BOOL) - TRUE면 관리용 큐
 *           cmd (const NVME_SQE*) - 명령
 *  출력   : outResult (DWORD*) - 결과 값. NULL이면 넣지 않는다
 *  반환   : BOOL - 성공하면 TRUE, 오류나 시간 초과면 FALSE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → nvme_installDevice() → nvme_submit_sync()
 *  호출하는 곳 : nvme_installDevice(), nvme_io_native()
 *  호출하는 함수 : nvme_ring_sq(), GetTickCount(), nvme_ring_cq(), DebugLog_Write(), Pause
 */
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
    // [비트] 아래 16비트 = 명령 종류, 위 16비트 = 이 명령의 번호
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
        // [비트] 비트 0(위상)이 기다리는 값과 같으면 새 결과다
        if ((st & 1U) == *pPhase)
        {
            DWORD res = cqe->result;
            // [비트] 비트 15~1이 상태다. 0이면 성공
            WORD sc = (WORD)(st >> 1);
            WORD nextHead = (WORD)((*pHead + 1) % NVME_QUEUE_DEPTH);
            // [비트] 큐를 한 바퀴 돌면 기다리는 위상을 뒤집는다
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
                               // [비트] 아래 8비트가 명령 종류다
                               (DWORD)qid, (DWORD)(cmd->cdw0 & 0xFFU), (DWORD)cid);
                return FALSE;
            }
            Pause();
        }
    }
}

/**
 *  공백으로 채워진 이름을 문자열로 (뒤쪽 공백 제거)
 *
 *  입력   : src (const BYTE*) - 이름
 *           len (int) - 글자 수
 *  출력   : dst (char*) - 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → nvme_installDevice() → nvme_copy_trimmed()
 *  호출하는 곳 : nvme_installDevice()
 */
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

/**
 *  NVMe 컨트롤러를 찾았을 때 초기화
 *
 *  기능   : 다시 시작 → 관리용 큐 만들기 → 켜기 → 컨트롤러 정보 읽기 → 읽기/쓰기용 큐 만들기 → 디스크(네임스페이스)마다 크기 읽기
 *  입력   : pciDev (pciDev_t*) - PCI 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → nvme_installDevice()
 *  호출하는 곳 : pci_installDevices()
 *  호출하는 함수 : pci_configRead(), pci_configWrite_word(), pci_mapMMIO(), memset(), InitializeMutex(), nvme_rd64(), nvme_rd32(), nvme_wr32(), GetTickCount(), DebugLog_Write() 외 7개
 */
void nvme_installDevice(pciDev_t* pciDev)
{
    if (!pciDev || gs_nvmeCtrlCount >= NVME_MAX_CONTROLLERS)
        return;

    // Enable Memory Space (bit 1) + Bus Master (bit 2) + disable legacy INTx (bit 10)
    WORD cmdReg = (WORD)pci_configRead(pciDev, PCI_COMMAND, 2);
    // [비트] 비트 1 = 메모리 접근, 비트 2 = DMA(버스 마스터)를 켠다
    cmdReg |= 0x0006;
    // [비트] 비트 10(인터럽트 끄기)을 지운다
    cmdReg &= ~0x0400;
    pci_configWrite_word(pciDev, PCI_COMMAND, cmdReg);

    // BAR0 is 64-bit MMIO on NVMe (BAR0 low + BAR1 high)
    DWORD bar0 = pci_configRead(pciDev, PCI_BAR0, 4);
    DWORD bar1 = pci_configRead(pciDev, PCI_BAR1, 4);
    // [비트] 비트 0이 1이면 포트 방식 BAR라 NVMe가 아니다
    if (bar0 & 1U)
        return; // I/O BAR invalid for NVMe
    // [비트] 아래 4비트는 주소가 아니라 BAR의 종류 표시라 지운다
    QWORD mmioBase = (QWORD)(bar0 & ~0xFULL);
    // [비트] 비트 2~1이 10이면 64비트 주소다
    if (((bar0 >> 1) & 3U) == 2U)
        // [비트] 다음 BAR가 주소의 위 32비트다
        mmioBase |= ((QWORD)bar1 << 32);
    if (mmioBase == 0)
        return;

    pci_mapMMIO((uintptr_t)mmioBase, 0x20000);
    NVME_CTRL* c = &gs_nvmeCtrls[gs_nvmeCtrlCount];
    memset(c, 0, sizeof(NVME_CTRL));
    InitializeMutex(&c->lock);
    c->mmio = (volatile BYTE*)mmioBase;

    QWORD cap = nvme_rd64(c, NVME_REG_CAP);
    // [비트] CAP의 비트 35~32 = 도어벨 간격
    DWORD dstrd = (DWORD)((cap >> 32) & 0xFULL);
    // [비트] 간격은 4 x 2^DSTRD 바이트다
    c->doorbellStride = 4U << dstrd;

    // 1. Disable controller and wait for CSTS.RDY == 0
    DWORD cc = nvme_rd32(c, NVME_REG_CC);
    // [비트] CC의 비트 0(켜기)이 1이면 이미 켜져 있다
    if (cc & 1U)
    {
        // [비트] 비트 0을 꺼서 컨트롤러를 멈춘다
        nvme_wr32(c, NVME_REG_CC, cc & ~1U);
        QWORD t0 = GetTickCount();
        // [비트] CSTS의 비트 0(준비됨)이 0이 될 때까지 기다린다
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
    // [비트] 비트 27~16 = 완료 큐 크기 - 1, 비트 11~0 = 제출 큐 크기 - 1
    DWORD aqa = ((DWORD)(NVME_QUEUE_DEPTH - 1) << 16) | (DWORD)(NVME_QUEUE_DEPTH - 1);
    nvme_wr32(c, NVME_REG_AQA, aqa);
    nvme_wr64(c, NVME_REG_ASQ, (QWORD)c->adminSQ);
    nvme_wr64(c, NVME_REG_ACQ, (QWORD)c->adminCQ);
    nvme_wr32(c, NVME_REG_INTMS, 0xFFFFFFFFU); // Polling mode

    // [비트] 비트 23~20 = 완료 항목 크기(2^4), 19~16 = 명령 크기(2^6), 비트 0 = 켜기
    DWORD newCC = (4U << 20) | (6U << 16) | 1U;
    nvme_wr32(c, NVME_REG_CC, newCC);

    QWORD t0 = GetTickCount();
    // [비트] 비트 0(준비됨)이 1이 될 때까지 기다린다
    while ((nvme_rd32(c, NVME_REG_CSTS) & 1U) == 0)
    {
        // [비트] 비트 1 = 컨트롤러가 심각한 오류를 알림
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
    memset(&idCmd, 0, sizeof(idCmd));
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
    memset(&cqCmd, 0, sizeof(cqCmd));
    cqCmd.cdw0  = NVME_ADMIN_CREATE_IOCQ;
    cqCmd.prp1  = (QWORD)c->ioCQ;
    // [비트] 비트 31~16 = 큐 크기 - 1, 비트 15~0 = 큐 번호 1
    cqCmd.cdw10 = ((DWORD)(NVME_QUEUE_DEPTH - 1) << 16) | 1U;
    cqCmd.cdw11 = 1U; // PC=1 (Physically Contiguous), IEN=0
    if (!nvme_submit_sync(c, TRUE, &cqCmd, NULL))
    {
        DebugLog_Write("NVME", "CREATE_IOCQ_FAIL");
        return;
    }

    NVME_SQE sqCmd;
    memset(&sqCmd, 0, sizeof(sqCmd));
    sqCmd.cdw0  = NVME_ADMIN_CREATE_IOSQ;
    sqCmd.prp1  = (QWORD)c->ioSQ;
    // [비트] 비트 31~16 = 큐 크기 - 1, 비트 15~0 = 큐 번호 1
    sqCmd.cdw10 = ((DWORD)(NVME_QUEUE_DEPTH - 1) << 16) | 1U;
    // [비트] 비트 31~16 = 완료 큐 번호 1, 비트 0 = 메모리가 이어져 있음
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
        memset(c->dmaPage, 0, 4096);
        memset(&idCmd, 0, sizeof(idCmd));
        idCmd.cdw0  = NVME_ADMIN_IDENTIFY;
        idCmd.nsid  = ns;
        idCmd.prp1  = (QWORD)c->dmaPage;
        idCmd.cdw10 = 0; // CNS = Identify Namespace
        if (!nvme_submit_sync(c, TRUE, &idCmd, NULL))
            continue;

        QWORD nsze = *(QWORD*)(c->dmaPage + 0);
        if (nsze == 0)
            continue;
        // [비트] 아래 4비트가 지금 쓰는 섹터 형식의 번호다
        BYTE flbas = c->dmaPage[26] & 0x0F;
        DWORD lbaf = *(DWORD*)(c->dmaPage + 128 + flbas * 4);
        // [비트] 비트 23~16 = 섹터 크기의 지수
        BYTE lbads = (BYTE)((lbaf >> 16) & 0xFF);
        // [비트] 섹터 크기는 2의 이 값 제곱이다 (9 = 512, 12 = 4096)
        DWORD lbaSize = (lbads >= 9 && lbads <= 12) ? (1U << lbads) : 512U;

        NVME_DRIVE* drv = &gs_nvmeDrives[gs_nvmeDriveCount++];
        drv->ctrl            = c;
        drv->nsid            = ns;
        drv->lbaSize         = lbaSize;
        drv->totalNativeLBAs = nsze;
        drv->total512Sectors = nsze * (QWORD)(lbaSize / 512U);
        memcpy(drv->model, c->model, sizeof(drv->model));
        drv->used            = TRUE;

        printf("[NVMe] Drive %d: %s (NSID=%u, LBA=%uB, %u MB)\n",
               gs_nvmeDriveCount - 1, drv->model, ns, lbaSize,
               (DWORD)((drv->total512Sectors * 512ULL) / (1024ULL * 1024ULL)));
        DebugLog_Write("NVME", "READY drv=%d nsid=%u lbaSz=%u sec512=%lu model='%s'",
                       gs_nvmeDriveCount - 1, ns, lbaSize, drv->total512Sectors, drv->model);
    }
}

/**
 *  NVMe 디스크 수
 *
 *  입력   : 없음
 *  반환   : int - 디스크 수
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → nvme_getDriveCount()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → nvme_getDriveCount()
 *  호출하는 곳 : DebugLog_Init(), BlockDev_ScanAll(), DrawSettingsUI(), wb_load_builtin_sysinfo()
 */
int nvme_getDriveCount(void)
{
    return gs_nvmeDriveCount;
}

/**
 *  디스크의 섹터 수
 *
 *  입력   : driveIdx (int) - 디스크 번호 (0부터)
 *  반환   : QWORD - 섹터 수 (512바이트 단위)
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → nvme_getDriveSectorCount()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → nvme_getDriveSectorCount()
 *  호출하는 곳 : BlockDev_ScanAll()
 */
QWORD nvme_getDriveSectorCount(int driveIdx)
{
    if (driveIdx < 0 || driveIdx >= gs_nvmeDriveCount || !gs_nvmeDrives[driveIdx].used)
        return 0;
    return gs_nvmeDrives[driveIdx].total512Sectors;
}

/**
 *  바깥에서 보는 섹터 크기
 *
 *  입력   : driveIdx (int) - 디스크 번호 (0부터)
 *  반환   : DWORD - 항상 512
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
DWORD nvme_getDriveSectorSize(int driveIdx)
{
    if (driveIdx < 0 || driveIdx >= gs_nvmeDriveCount || !gs_nvmeDrives[driveIdx].used)
        return 512;
    return 512; // Exposed uniformly as 512-byte sectors to VFS (handles 4K native transparently)
}

/**
 *  디스크의 모델 이름
 *
 *  입력   : driveIdx (int) - 디스크 번호 (0부터)
 *  반환   : const char* - 이름 문자열
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → nvme_getDriveModel()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → nvme_getDriveModel()
 *  호출하는 곳 : BlockDev_ScanAll()
 */
const char* nvme_getDriveModel(int driveIdx)
{
    if (driveIdx < 0 || driveIdx >= gs_nvmeDriveCount || !gs_nvmeDrives[driveIdx].used)
        return "";
    return gs_nvmeDrives[driveIdx].model;
}

/**
 *  디스크의 원래 섹터 크기로 읽기나 쓰기 (4KB 버퍼 하나까지)
 *
 *  입력   : drv (NVME_DRIVE*) - 디스크
 *           isWrite (BOOL) - TRUE면 쓰기
 *           nativeLba (QWORD) - 시작 섹터
 *           nativeCount (DWORD) - 섹터 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) nvme_read() → nvme_readSectors() → nvme_io_native()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) nvme_read() → nvme_readSectors() → nvme_io_native()
 *  호출하는 곳 : nvme_readSectors(), nvme_writeSectors()
 *  호출하는 함수 : memset(), nvme_submit_sync()
 */
static BOOL nvme_io_native(NVME_DRIVE* drv, BOOL isWrite, QWORD nativeLba, DWORD nativeCount)
{
    NVME_SQE cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.cdw0  = isWrite ? NVME_CMD_WRITE : NVME_CMD_READ;
    cmd.nsid  = drv->nsid;
    cmd.prp1  = (QWORD)drv->ctrl->dmaPage;
    // [비트] 섹터 번호의 아래 32비트
    cmd.cdw10 = (DWORD)(nativeLba & 0xFFFFFFFFULL);
    // [비트] 섹터 번호의 위 32비트
    cmd.cdw11 = (DWORD)(nativeLba >> 32);
    // [비트] 섹터 수는 1을 뺀 값으로 아래 16비트에 적는다
    cmd.cdw12 = (nativeCount - 1U) & 0xFFFFU;
    return nvme_submit_sync(drv->ctrl, FALSE, &cmd, NULL);
}

/**
 *  디스크 읽기
 *
 *  기능   : 섹터가 4096바이트인 디스크도 512바이트 단위로 읽을 수 있게 필요한 부분만 꺼낸다
 *  입력   : driveIdx (int) - 디스크 번호 (0부터)
 *           lba (QWORD) - 시작 섹터 (512바이트 단위)
 *           count (DWORD) - 섹터 수 (512바이트 단위)
 *  출력   : buffer (void*) - 읽은 데이터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) nvme_read() → nvme_readSectors()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) nvme_read() → nvme_readSectors()
 *  호출하는 곳 : nvme_read()
 *  호출하는 함수 : Lock(), nvme_io_native(), memcpy(), Unlock()
 */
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
            memcpy(dst, drv->ctrl->dmaPage, (int)(chunk * 512));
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
            memcpy(dst + i * 512, drv->ctrl->dmaPage + subIdx * 512, 512);
        }
    }

    Unlock(&drv->ctrl->lock);
    return ok;
}

/**
 *  디스크 쓰기
 *
 *  기능   : 섹터가 4096바이트인 디스크에서 일부만 쓸 때는 원래 내용을 읽어 합친 뒤 쓴다
 *  입력   : driveIdx (int) - 디스크 번호 (0부터)
 *           lba (QWORD) - 시작 섹터 (512바이트 단위)
 *           count (DWORD) - 섹터 수 (512바이트 단위)
 *           buffer (const void*) - 쓸 데이터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) nvme_write() → nvme_writeSectors()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → (콜백) nvme_write() → nvme_writeSectors()
 *  호출하는 곳 : nvme_write()
 *  호출하는 함수 : Lock(), memcpy(), nvme_io_native(), Unlock()
 */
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
            memcpy(drv->ctrl->dmaPage, src, (int)(chunk * 512));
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
            memcpy(drv->ctrl->dmaPage + subIdx * 512, src + i * 512, 512);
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

/**
 *  디스크의 상태 기록 읽기 (SMART / Health Information). 디스크에 쓰지 않는다
 *
 *  입력   : driveIdx (int) - 디스크 번호 (0부터)
 *  출력   : page (BYTE*) - 상태 기록 512바이트
 *  반환   : BOOL - 읽었으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetDisk() → VFS_GetDisk() → DiskHealth_Read() → nvme_getHealth()
 *  호출하는 곳 : DiskHealth_Read()
 *  호출하는 함수 : memset(), Lock(), nvme_submit_sync(), memcpy(), Unlock()
 */
BOOL nvme_getHealth(int driveIdx, BYTE* page)
{
    if (driveIdx < 0 || driveIdx >= gs_nvmeDriveCount || !gs_nvmeDrives[driveIdx].used)
        return FALSE;
    NVME_CTRL* c = gs_nvmeDrives[driveIdx].ctrl;
    NVME_SQE cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.cdw0  = NVME_ADMIN_GET_LOG;
    cmd.nsid  = 0xFFFFFFFFU;    // 디스크 전체
    cmd.prp1  = (QWORD)c->dmaPage;
    // [비트] 비트 31~16 = 받을 32비트 값의 수 - 1 (128개), 비트 7~0 = 기록 번호 2
    cmd.cdw10 = (127U << 16) | 2U;
    Lock(&c->lock);
    BOOL ok = nvme_submit_sync(c, TRUE, &cmd, NULL);
    if (ok) memcpy(page, c->dmaPage, 512);
    Unlock(&c->lock);
    return ok;
}
