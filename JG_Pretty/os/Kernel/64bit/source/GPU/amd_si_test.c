/**
 *  파일 : GPU/amd_si_test.c
 *
 *  전체 기능 : AMD HD 7850 드라이버 5단계: 콘솔 명령 "amdtest"의 복사기(DMA) 시험
 *    복사기는 펌웨어가 없어도 된다. 카드의 메모리 안에서만 쓰고 읽으므로 PC의 메모리는 건드리지 않는다
 *
 *  이 파일을 쓰는 곳 : GPU/amd_si_3d.c, GPU/amd_si_app.c, ConsoleShell.c
 */
/*
 * AMD Radeon HD 7850 (1002:6819) - Stage 5: runs the DMA engine for the first time.
 * This engine needs no firmware (the 3D part does). Everything stays inside the memory of the card,
 * so nothing in the memory of the PC can be hit. Only started by the console command "amdtest".
 */
#include "amd_si.h"
#include "../PCI.h"
#include "../Window.h"
#include "../Console.h"
#include "../Task.h"
#include "../Utility.h"
#include "../DebugLog.h"

// [비트] 128MB. 화면에서 멀리 떨어진 자리
#define T_AREA      (128ULL << 20)      /* offsets in the memory of the card, far behind the screen */
#define T_RING      (T_AREA)
#define T_FENCE     (T_AREA + 0x10000ULL)
#define T_SRC       (T_AREA + 0x100000ULL)
#define T_DST       (T_AREA + 0x1100000ULL)
#define T_END       (T_AREA + 0x2100000ULL)
// [비트] 16MB
#define T_COPY      (16U << 20)
#define T_RING_LOG2 10                  /* 1024 dwords */
#define T_SMALL     4096U

static volatile BYTE* gs_vram;
static QWORD gs_mc;                     /* address of the card's memory as the card sees it */
static DWORD gs_wptr;

static int gs_quiet;                    /* 1: only into the log, 2: and it is written later */
/**
 *  시험 결과를 어디에 보일지 정하기
 *
 *  입력   : quiet (int) - 0 화면과 로그, 1 로그만, 2 로그만 (파일 쓰기는 나중에)
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_TestQuiet()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Win32_CleanupProcess() → win32_free_process() → WoW64_CleanupProcess() → wow_api_cleanup() → AMD_SI_App_Close() → AMD_SI_TestQuiet()
 *  호출하는 곳 : app_start(), AMD_SI_App_Close()
 */
void AMD_SI_TestQuiet(int quiet) { gs_quiet = quiet; }
/**
 *  시험 결과 한 줄 남기기 (멈춰도 남도록 바로 파일에 쓴다)
 *
 *  입력   : what (const char*) - 무엇인가
 *           a (DWORD) - 첫째 값
 *           b (DWORD) - 둘째 값
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuRun() → AMD_SI_App_Run() → AMD_SI_3D_RunBatch() → AMD_SI_TestLog()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_TestLog()
 *  호출하는 곳 : t_run(), t_steps(), AMD_SI_TestOpen(), AMD_SI_RunTest(), log_state(), setup_units(), start_cp(), check() 외 8곳
 *  호출하는 함수 : printf(), DebugLog_Write(), DebugLog_Flush()
 */
void AMD_SI_TestLog(const char* what, DWORD a, DWORD b)
{
    if (!gs_quiet) printf("[AMD] %s 0x%X 0x%X\n", what, a, b);
    DebugLog_Write("AMDSI", "TEST %s 0x%X 0x%X", what, a, b);
    if (gs_quiet < 2) DebugLog_Flush(); /* if the PC stops, the last line tells where */
}

/**
 *  CPU가 쓴 것을 카드의 메모리에 보내고, 다음 읽기가 새 값을 가져오게 하기
 *
 *  기능   : What the processor wrote goes to the memory of the card, and what it reads next comes from there. The second part
 *           needs bit 0 of HDP_MISC_CNTL (AMD_SI_TestOpen): without it the card repeats the value of an earlier read for ever
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest() → AMD_SI_TestFlush()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → AMD_SI_TestFlush()
 *  호출하는 곳 : t_run(), t_steps(), AMD_SI_TestOpen(), AMD_SI_RunTest(), run_to(), start_cp(), check(), forget_addresses() 외 2곳
 *  호출하는 함수 : AMD_SI_Write32(), AMD_SI_Read32()
 */
void AMD_SI_TestFlush(void)
{
    __asm__ __volatile__("mfence" ::: "memory");
    AMD_SI_Write32(AMD_SI_HDP_MEM_FLUSH, 1U);
    AMD_SI_Read32(AMD_SI_HDP_MEM_FLUSH);
}

/**
 *  카드의 메모리를 레지스터를 거쳐 읽기 (창으로 읽은 값이 맞는지 비교용)
 *
 *  입력   : offset (QWORD) - 카드 메모리에서의 위치
 *  반환   : DWORD - 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuRun() → AMD_SI_App_Run() → AMD_SI_3D_RunBatch() → log_state() → AMD_SI_TestPeek()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → log_state() → AMD_SI_TestPeek()
 *  호출하는 곳 : t_run(), log_state()
 *  호출하는 함수 : AMD_SI_Write32(), AMD_SI_Read32()
 */
DWORD AMD_SI_TestPeek(QWORD offset)     /* below 2 GB */
{
    // [비트] 비트 31 = 레지스터가 아니라 카드의 메모리를 뜻한다
    AMD_SI_Write32(0, (DWORD)offset | 1U << 31);    /* MM_INDEX, MM_DATA */
    return AMD_SI_Read32(4);
}

/**
 *  명령 고리에 한 칸 쓰기
 *
 *  입력   : v (DWORD) - 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest() → t_steps() → t_put()
 *  호출하는 곳 : t_run(), t_steps()
 */
static void t_put(DWORD v)
{
    ((volatile DWORD*)(gs_vram + T_RING))[gs_wptr] = v;
    // [비트] 1024칸의 고리를 돌아가며 쓴다
    gs_wptr = (gs_wptr + 1U) & ((1U << T_RING_LOG2) - 1U);
}

/**
 *  고리의 명령을 실행하고 끝나기를 기다리기
 *
 *  기능   : Starts what is in the ring and waits for the fence. Returns milliseconds, -1 = no answer
 *  입력   : seq (DWORD) - 순서 번호
 *  반환   : int - 걸린 시간 (ms), 답이 없으면 -1
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest() → t_steps() → t_run()
 *  호출하는 곳 : t_steps()
 *  호출하는 함수 : AMD_SI_DMA_EncodeFence(), t_put(), AMD_SI_TestFlush(), AMD_SI_Write32(), GetTickCount(), AMD_SI_TestLog(), AMD_SI_TestPeek()
 */
static int t_run(DWORD seq)
{
    DWORD cmd[8];
    int n = AMD_SI_DMA_EncodeFence(cmd, 8, gs_mc + T_FENCE, seq);
    for (int i = 0; i < n; i++) t_put(cmd[i]);
    AMD_SI_TestFlush();
    // [비트] 칸 번호에 4를 곱한 바이트 위치
    AMD_SI_Write32(AMD_SI_DMA0_RB_WPTR, gs_wptr << 2);
    QWORD t0 = GetTickCount();
    for (;;)
    {
        AMD_SI_TestFlush();
        if (*(volatile DWORD*)(gs_vram + T_FENCE) == seq) return (int)(GetTickCount() - t0);
        if (GetTickCount() - t0 > 1000ULL)
        {
            AMD_SI_TestLog("  no number. Expected, seen", seq, *(volatile DWORD*)(gs_vram + T_FENCE));
            AMD_SI_TestLog("  through registers: number, ring", AMD_SI_TestPeek(T_FENCE), AMD_SI_TestPeek(T_RING));
            return -1;
        }
    }
}

/**
 *  시험하기: 순서 번호, 채우기, 복사, 큰 복사의 속도
 *
 *  입력   : 없음
 *  반환   : BOOL - 모두 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest() → t_steps()
 *  호출하는 곳 : AMD_SI_RunTest()
 *  호출하는 함수 : t_run(), AMD_SI_TestLog(), AMD_SI_Read32(), AMD_SI_DMA_EncodeConstFill(), t_put(), AMD_SI_TestFlush(), AMD_SI_DMA_EncodeCopy(), GetTickCount()
 */
static BOOL t_steps(void)
{
    DWORD cmd[8];
    volatile DWORD* src = (volatile DWORD*)(gs_vram + T_SRC);
    volatile DWORD* dst = (volatile DWORD*)(gs_vram + T_DST);
    DWORD bad = 0;

    int ms = t_run(0x68190101U);
    AMD_SI_TestLog("1 fence: ms, status", (DWORD)ms, AMD_SI_Read32(AMD_SI_DMA0_STATUS));
    if (ms < 0) return FALSE;

    for (DWORD i = 0; i < T_SMALL / 4 + 1; i++) dst[i] = 0x11111111U;
    int n = AMD_SI_DMA_EncodeConstFill(cmd, 8, gs_mc + T_DST, T_SMALL, 0x00AABBCCU);
    for (int i = 0; i < n; i++) t_put(cmd[i]);
    ms = t_run(0x68190102U);
    AMD_SI_TestFlush();
    for (DWORD i = 0; i < T_SMALL / 4; i++) if (dst[i] != 0x00AABBCCU) bad++;
    if (dst[T_SMALL / 4] != 0x11111111U) bad += 0x10000U;      /* wrote too far */
    AMD_SI_TestLog("2 fill: ms, wrong", (DWORD)ms, bad);
    if (ms < 0 || bad) return FALSE;

    for (DWORD i = 0; i < T_SMALL / 4; i++) src[i] = i * 0x01010101U + 7U;
    dst[T_SMALL / 4] = 0x22222222U;
    n = AMD_SI_DMA_EncodeCopy(cmd, 8, gs_mc + T_DST, gs_mc + T_SRC, T_SMALL);
    for (int i = 0; i < n; i++) t_put(cmd[i]);
    ms = t_run(0x68190103U);
    AMD_SI_TestFlush();
    for (DWORD i = 0; i < T_SMALL / 4; i++) if (dst[i] != i * 0x01010101U + 7U) bad++;
    if (dst[T_SMALL / 4] != 0x22222222U) bad += 0x10000U;
    AMD_SI_TestLog("3 copy: ms, wrong", (DWORD)ms, bad);
    if (ms < 0 || bad) return FALSE;

    /* speed: 16 MB, eight times */
    QWORD t0 = GetTickCount();
    for (int r = 0; r < 8; r++)
        for (DWORD done = 0; done < T_COPY; done += 0x80000U)
        {
            n = AMD_SI_DMA_EncodeCopy(cmd, 8, gs_mc + T_DST + done, gs_mc + T_SRC + done, 0x80000U);
            /* 256 packets of 5 dwords do not fit at once */
            // [비트] 고리의 절반을 넘길 때마다 끝나기를 기다린다
            if (((gs_wptr + (DWORD)n + 8U) >> 9) != (gs_wptr >> 9) && (r || done))
                // [비트] 차례마다 다른 순서 번호를 만든다
                if (t_run(0x68191000U + (DWORD)r * 64U + (done >> 19)) < 0) return FALSE;
            for (int i = 0; i < n; i++) t_put(cmd[i]);
        }
    ms = t_run(0x68190104U);
    AMD_SI_TestLog("4 copy of 128 MB: ms, status", ms < 0 ? 0xFFFFFFFFU : (DWORD)(GetTickCount() - t0), AMD_SI_Read32(AMD_SI_DMA0_STATUS));
    return ms >= 0;
}

/**
 *  카드의 상태를 확인하고 시험에 쓸 메모리 33MB 열기
 *
 *  기능   : Checks the card and opens 33 MB of its memory behind the screen for a test. NULL = nothing may be started
 *  입력   : 없음
 *  출력   : mc (QWORD*) - 그 메모리의 주소 (카드가 보는 주소)
 *  반환   : volatile BYTE* - CPU가 보는 주소. 시험하면 안 되는 상태면 NULL
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest() → AMD_SI_TestOpen()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → AMD_SI_TestOpen()
 *  호출하는 곳 : AMD_SI_RunTest(), AMD_SI_3D_Start()
 *  호출하는 함수 : AMD_SI_GetState(), printf(), AMD_SI_Read32(), AMD_SI_TestLog(), GetWindowManager(), pci_mapMMIO(), AMD_SI_Write32(), AMD_SI_TestFlush()
 */
volatile BYTE* AMD_SI_TestOpen(QWORD* mc)
{
    const AMD_SI_STATE* st = AMD_SI_GetState();
    if (!st->initialized)
    {
        printf("[AMD] Radeon HD 7850 (1002:6819) not found.\n");
        return NULL;
    }
    DWORD fbLoc = AMD_SI_Read32(AMD_SI_MC_VM_FB_LOCATION);
    // [비트] 비트 15~0 = 카드 메모리의 시작 (16MB 단위)
    *mc = ((QWORD)(fbLoc & 0xFFFFU) << 24) + T_AREA;
    AMD_SI_TestLog("memory of the card: location, MB", fbLoc, st->configMemSizeMb);
    AMD_SI_TestLog("L1 TLB, context 0", AMD_SI_Read32(AMD_SI_MC_VM_L1_TLB_CNTL), AMD_SI_Read32(AMD_SI_VM_CONTEXT0_CNTL));
    AMD_SI_TestLog("aperture low, high", AMD_SI_Read32(AMD_SI_MC_VM_APERTURE_LOW), AMD_SI_Read32(AMD_SI_MC_VM_APERTURE_HIGH));
    AMD_SI_TestLog("SRBM, SRBM2", AMD_SI_Read32(AMD_SI_SRBM_STATUS), AMD_SI_Read32(AMD_SI_SRBM_STATUS2));

    WINDOWMANAGER* wm = GetWindowManager();
    QWORD screen = wm->qwPhysVideoMemoryAddress;
    if (st->vramSize < T_END || st->configMemSizeMb < 512U || st->configMemSizeMb > 16384U ||
        // [비트] 화면이 시험할 자리와 겹치는지 확인한다
        (screen < st->vramPhys + T_END && screen + (64ULL << 20) > st->vramPhys + T_AREA))
    {
        // [비트] 바이트를 MB로 바꾼다
        AMD_SI_TestLog("the card is not in the expected state, nothing was started. Window MB, screen", (DWORD)(st->vramSize >> 20),
              (DWORD)((screen - st->vramPhys) >> 20));
        return NULL;
    }
    pci_mapMMIO((uintptr_t)(st->vramPhys + T_AREA), (size_t)(T_END - T_AREA));
    DWORD misc = AMD_SI_Read32(AMD_SI_HDP_MISC_CNTL);
    // [비트] 비트 0 = 읽기 캐시를 비울 수 있게 한다
    AMD_SI_Write32(AMD_SI_HDP_MISC_CNTL, misc | 1U);
    AMD_SI_TestLog("read cache control before, now", misc, AMD_SI_Read32(AMD_SI_HDP_MISC_CNTL));

    /* the processor reaches the memory of the card? */
    volatile DWORD* f = (volatile DWORD*)(uintptr_t)(st->vramPhys + T_FENCE);
    *f = 0x5A5A1234U;
    AMD_SI_TestFlush();
    if (*f != 0x5A5A1234U)
    {
        AMD_SI_TestLog("memory of the card does not keep a value", *f, 0);
        return NULL;
    }
    return (volatile BYTE*)(uintptr_t)(st->vramPhys + T_AREA);
}

/**
 *  복사기 시험하기 (콘솔 명령 "amdtest"). 끝나면 레지스터를 원래대로 되돌린다
 *
 *  입력   : 없음
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest()
 *  호출하는 곳 : AmdTestCmd()
 *  호출하는 함수 : AMD_SI_App_Busy(), printf(), AMD_SI_TestOpen(), AMD_SI_Read32(), AMD_SI_TestLog(), AMD_SI_TestFlush(), AMD_SI_Write32(), GetTickCount(), t_steps()
 */
BOOL AMD_SI_RunTest(void)
{
    if (AMD_SI_App_Busy()) { printf("[AMD] a program is drawing with the card.\n"); return FALSE; }
    volatile BYTE* area = AMD_SI_TestOpen(&gs_mc);
    if (!area) return FALSE;
    gs_vram = area - T_AREA;            /* offsets count from the start of the memory */
    gs_mc -= T_AREA;
    DWORD oldRb = AMD_SI_Read32(AMD_SI_DMA0_RB_CNTL), oldCntl = AMD_SI_Read32(AMD_SI_DMA0_CNTL);
    DWORD oldIb = AMD_SI_Read32(AMD_SI_DMA0_IB_CNTL);
    AMD_SI_TestLog("DMA ring control, status", oldRb, AMD_SI_Read32(AMD_SI_DMA0_STATUS));
    // [비트] 비트 0이 1이면 다른 것이 복사기를 쓰는 중이다
    if (oldRb & 1U)
    {
        AMD_SI_TestLog("the DMA engine is in use, nothing was started", 0, 0);
        return FALSE;
    }
    // [비트] 고리의 모든 칸을 비운다
    for (DWORD i = 0; i < (1U << T_RING_LOG2); i++)
        ((volatile DWORD*)(gs_vram + T_RING))[i] = AMD_SI_DMA_PKT_HEADER(AMD_SI_DMA_CMD_NOP, 0U);
    AMD_SI_TestFlush();

    gs_wptr = 0;
    AMD_SI_Write32(AMD_SI_DMA0_SEM_INCOMPLETE, 0);
    AMD_SI_Write32(AMD_SI_DMA0_SEM_WAIT_FAIL, 0);
    // [비트] 비트 5~1 = 고리의 크기 (2의 거듭제곱)
    AMD_SI_Write32(AMD_SI_DMA0_RB_CNTL, T_RING_LOG2 << 1);
    AMD_SI_Write32(AMD_SI_DMA0_RB_RPTR, 0);
    AMD_SI_Write32(AMD_SI_DMA0_RB_WPTR, 0);
    // [비트] 주소를 256으로 나누어 넣는다
    AMD_SI_Write32(AMD_SI_DMA0_RB_BASE, (DWORD)((gs_mc + T_RING) >> 8));
    // [비트] 비트 28 = 인터럽트. 끈다
    AMD_SI_Write32(AMD_SI_DMA0_CNTL, oldCntl & ~(1U << 28));    /* no interrupts */
    // [비트] 비트 0 = 켜기
    AMD_SI_Write32(AMD_SI_DMA0_RB_CNTL, (T_RING_LOG2 << 1) | 1U);

    QWORD t0 = GetTickCount();
    BOOL ok = t_steps();
    // [비트] 칸 번호에 4를 곱한 바이트 위치
    AMD_SI_TestLog("read and write position", AMD_SI_Read32(AMD_SI_DMA0_RB_RPTR), gs_wptr << 2);
    AMD_SI_TestLog(ok ? "RESULT: OK, total ms" : "RESULT: FAILED, total ms", (DWORD)(GetTickCount() - t0), AMD_SI_Read32(AMD_SI_DMA0_STATUS));

    // [비트] 비트 0을 빼서 멈춘다
    AMD_SI_Write32(AMD_SI_DMA0_RB_CNTL, T_RING_LOG2 << 1);      /* stopped */
    AMD_SI_Write32(AMD_SI_DMA0_CNTL, oldCntl);
    AMD_SI_Write32(AMD_SI_DMA0_IB_CNTL, oldIb);
    return ok;
}

/**
 *  그래픽 카드의 클럭과 온도 보이기 (읽기만 한다)
 *
 *  기능   : Only reads: clock of the drawing units and temperature. The clocks stay as the card's own start-up program has set them:
 *           higher ones need a higher voltage, which only the power controller of the card may set
 *  입력   : 없음
 *  반환   : BOOL - 읽었으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_ShowClock()
 *  호출하는 곳 : AmdTestCmd(), AMD_SI_RunTest3D()
 *  호출하는 함수 : AMD_SI_GetState(), printf(), AMD_SI_Read32(), DebugLog_Write()
 */
BOOL AMD_SI_ShowClock(void)
{
    if (!AMD_SI_GetState()->initialized)
    {
        printf("[AMD] Radeon HD 7850 (1002:6819) not found.\n");
        return FALSE;
    }
    // [비트] 비트 17~9 = 온도
    DWORD c1 = AMD_SI_Read32(0x600U), c2 = AMD_SI_Read32(0x604U), c3 = AMD_SI_Read32(0x608U), temp = (AMD_SI_Read32(0x714U) >> 9) & 0x1FFU;
    // [비트] 비트 9~4와 비트 26~20 = 클럭을 나누는 값
    DWORD div = (((c1 >> 4) & 0x3FU) + 1U) * ((c1 >> 20) & 0x7FU), ref = AMD_SI_Read32(0x660U) & 2U ? 675U : 2700U;       /* 10 kHz */
    // [비트] 비트 3이 1이면 기본 클럭 그대로다. 아니면 비트 25~0을 곱하고 나눈다
    DWORD mhz = c1 & 8U ? ref / 100U : div ? (DWORD)((QWORD)ref * (c3 & 0x3FFFFFFU) / 16384ULL / div / 100ULL) : 0;
    printf("[AMD] drawing units: %d MHz, temperature: %d C\n", (int)mhz, (int)temp);
    DebugLog_Write("AMDSI", "TEST clock %d MHz, %d C, engine 0x%X 0x%X 0x%X", (int)mhz, (int)temp, c1, c2, c3);
    DebugLog_Write("AMDSI", "TEST memory clock 0x%X 0x%X 0x%X", AMD_SI_Read32(0x2BB4U), AMD_SI_Read32(0x2BB8U), AMD_SI_Read32(0x2BC0U));
    return TRUE;
}
