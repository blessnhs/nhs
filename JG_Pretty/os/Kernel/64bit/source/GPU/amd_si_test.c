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

#define T_AREA      (128ULL << 20)      /* offsets in the memory of the card, far behind the screen */
#define T_RING      (T_AREA)
#define T_FENCE     (T_AREA + 0x10000ULL)
#define T_SRC       (T_AREA + 0x100000ULL)
#define T_DST       (T_AREA + 0x1100000ULL)
#define T_END       (T_AREA + 0x2100000ULL)
#define T_COPY      (16U << 20)
#define T_RING_LOG2 10                  /* 1024 dwords */
#define T_SMALL     4096U

static volatile BYTE* gs_vram;
static QWORD gs_mc;                     /* address of the card's memory as the card sees it */
static DWORD gs_wptr;

static int gs_quiet;                    /* 1: only into the log, 2: and it is written later */
void AMD_SI_TestQuiet(int quiet) { gs_quiet = quiet; }
void AMD_SI_TestLog(const char* what, DWORD a, DWORD b)
{
    if (!gs_quiet) Printf("[AMD] %s 0x%X 0x%X\n", what, a, b);
    DebugLog_Write("AMDSI", "TEST %s 0x%X 0x%X", what, a, b);
    if (gs_quiet < 2) DebugLog_Flush(); /* if the PC stops, the last line tells where */
}

/* What the processor wrote goes to the memory of the card, and what it reads next comes from there. The second part
   needs bit 0 of HDP_MISC_CNTL (AMD_SI_TestOpen): without it the card repeats the value of an earlier read for ever */
void AMD_SI_TestFlush(void)
{
    __asm__ __volatile__("mfence" ::: "memory");
    AMD_SI_Write32(AMD_SI_HDP_MEM_FLUSH, 1U);
    AMD_SI_Read32(AMD_SI_HDP_MEM_FLUSH);
}

DWORD AMD_SI_TestPeek(QWORD offset)     /* below 2 GB */
{
    AMD_SI_Write32(0, (DWORD)offset | 1U << 31);    /* MM_INDEX, MM_DATA */
    return AMD_SI_Read32(4);
}

static void t_put(DWORD v)
{
    ((volatile DWORD*)(gs_vram + T_RING))[gs_wptr] = v;
    gs_wptr = (gs_wptr + 1U) & ((1U << T_RING_LOG2) - 1U);
}

/* Starts what is in the ring and waits for the fence. Returns milliseconds, -1 = no answer */
static int t_run(DWORD seq)
{
    DWORD cmd[8];
    int n = AMD_SI_DMA_EncodeFence(cmd, 8, gs_mc + T_FENCE, seq);
    for (int i = 0; i < n; i++) t_put(cmd[i]);
    AMD_SI_TestFlush();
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
            if (((gs_wptr + (DWORD)n + 8U) >> 9) != (gs_wptr >> 9) && (r || done))
                if (t_run(0x68191000U + (DWORD)r * 64U + (done >> 19)) < 0) return FALSE;
            for (int i = 0; i < n; i++) t_put(cmd[i]);
        }
    ms = t_run(0x68190104U);
    AMD_SI_TestLog("4 copy of 128 MB: ms, status", ms < 0 ? 0xFFFFFFFFU : (DWORD)(GetTickCount() - t0), AMD_SI_Read32(AMD_SI_DMA0_STATUS));
    return ms >= 0;
}

/* Checks the card and opens 33 MB of its memory behind the screen for a test. NULL = nothing may be started */
volatile BYTE* AMD_SI_TestOpen(QWORD* mc)
{
    const AMD_SI_STATE* st = AMD_SI_GetState();
    if (!st->initialized)
    {
        Printf("[AMD] Radeon HD 7850 (1002:6819) not found.\n");
        return NULL;
    }
    DWORD fbLoc = AMD_SI_Read32(AMD_SI_MC_VM_FB_LOCATION);
    *mc = ((QWORD)(fbLoc & 0xFFFFU) << 24) + T_AREA;
    AMD_SI_TestLog("memory of the card: location, MB", fbLoc, st->configMemSizeMb);
    AMD_SI_TestLog("L1 TLB, context 0", AMD_SI_Read32(AMD_SI_MC_VM_L1_TLB_CNTL), AMD_SI_Read32(AMD_SI_VM_CONTEXT0_CNTL));
    AMD_SI_TestLog("aperture low, high", AMD_SI_Read32(AMD_SI_MC_VM_APERTURE_LOW), AMD_SI_Read32(AMD_SI_MC_VM_APERTURE_HIGH));
    AMD_SI_TestLog("SRBM, SRBM2", AMD_SI_Read32(AMD_SI_SRBM_STATUS), AMD_SI_Read32(AMD_SI_SRBM_STATUS2));

    WINDOWMANAGER* wm = GetWindowManager();
    QWORD screen = wm->qwPhysVideoMemoryAddress;
    if (st->vramSize < T_END || st->configMemSizeMb < 512U || st->configMemSizeMb > 16384U ||
        (screen < st->vramPhys + T_END && screen + (64ULL << 20) > st->vramPhys + T_AREA))
    {
        AMD_SI_TestLog("the card is not in the expected state, nothing was started. Window MB, screen", (DWORD)(st->vramSize >> 20),
              (DWORD)((screen - st->vramPhys) >> 20));
        return NULL;
    }
    pci_mapMMIO((uintptr_t)(st->vramPhys + T_AREA), (size_t)(T_END - T_AREA));
    DWORD misc = AMD_SI_Read32(AMD_SI_HDP_MISC_CNTL);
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

BOOL AMD_SI_RunTest(void)
{
    if (AMD_SI_App_Busy()) { Printf("[AMD] a program is drawing with the card.\n"); return FALSE; }
    volatile BYTE* area = AMD_SI_TestOpen(&gs_mc);
    if (!area) return FALSE;
    gs_vram = area - T_AREA;            /* offsets count from the start of the memory */
    gs_mc -= T_AREA;
    DWORD oldRb = AMD_SI_Read32(AMD_SI_DMA0_RB_CNTL), oldCntl = AMD_SI_Read32(AMD_SI_DMA0_CNTL);
    DWORD oldIb = AMD_SI_Read32(AMD_SI_DMA0_IB_CNTL);
    AMD_SI_TestLog("DMA ring control, status", oldRb, AMD_SI_Read32(AMD_SI_DMA0_STATUS));
    if (oldRb & 1U)
    {
        AMD_SI_TestLog("the DMA engine is in use, nothing was started", 0, 0);
        return FALSE;
    }
    for (DWORD i = 0; i < (1U << T_RING_LOG2); i++)
        ((volatile DWORD*)(gs_vram + T_RING))[i] = AMD_SI_DMA_PKT_HEADER(AMD_SI_DMA_CMD_NOP, 0U);
    AMD_SI_TestFlush();

    gs_wptr = 0;
    AMD_SI_Write32(AMD_SI_DMA0_SEM_INCOMPLETE, 0);
    AMD_SI_Write32(AMD_SI_DMA0_SEM_WAIT_FAIL, 0);
    AMD_SI_Write32(AMD_SI_DMA0_RB_CNTL, T_RING_LOG2 << 1);
    AMD_SI_Write32(AMD_SI_DMA0_RB_RPTR, 0);
    AMD_SI_Write32(AMD_SI_DMA0_RB_WPTR, 0);
    AMD_SI_Write32(AMD_SI_DMA0_RB_BASE, (DWORD)((gs_mc + T_RING) >> 8));
    AMD_SI_Write32(AMD_SI_DMA0_CNTL, oldCntl & ~(1U << 28));    /* no interrupts */
    AMD_SI_Write32(AMD_SI_DMA0_RB_CNTL, (T_RING_LOG2 << 1) | 1U);

    QWORD t0 = GetTickCount();
    BOOL ok = t_steps();
    AMD_SI_TestLog("read and write position", AMD_SI_Read32(AMD_SI_DMA0_RB_RPTR), gs_wptr << 2);
    AMD_SI_TestLog(ok ? "RESULT: OK, total ms" : "RESULT: FAILED, total ms", (DWORD)(GetTickCount() - t0), AMD_SI_Read32(AMD_SI_DMA0_STATUS));

    AMD_SI_Write32(AMD_SI_DMA0_RB_CNTL, T_RING_LOG2 << 1);      /* stopped */
    AMD_SI_Write32(AMD_SI_DMA0_CNTL, oldCntl);
    AMD_SI_Write32(AMD_SI_DMA0_IB_CNTL, oldIb);
    return ok;
}

/* Only reads: clock of the drawing units and temperature. The clocks stay as the card's own start-up program has set them:
   higher ones need a higher voltage, which only the power controller of the card may set */
BOOL AMD_SI_ShowClock(void)
{
    if (!AMD_SI_GetState()->initialized)
    {
        Printf("[AMD] Radeon HD 7850 (1002:6819) not found.\n");
        return FALSE;
    }
    DWORD c1 = AMD_SI_Read32(0x600U), c2 = AMD_SI_Read32(0x604U), c3 = AMD_SI_Read32(0x608U), temp = (AMD_SI_Read32(0x714U) >> 9) & 0x1FFU;
    DWORD div = (((c1 >> 4) & 0x3FU) + 1U) * ((c1 >> 20) & 0x7FU), ref = AMD_SI_Read32(0x660U) & 2U ? 675U : 2700U;       /* 10 kHz */
    DWORD mhz = c1 & 8U ? ref / 100U : div ? (DWORD)((QWORD)ref * (c3 & 0x3FFFFFFU) / 16384ULL / div / 100ULL) : 0;
    Printf("[AMD] drawing units: %d MHz, temperature: %d C\n", (int)mhz, (int)temp);
    DebugLog_Write("AMDSI", "TEST clock %d MHz, %d C, engine 0x%X 0x%X 0x%X", (int)mhz, (int)temp, c1, c2, c3);
    DebugLog_Write("AMDSI", "TEST memory clock 0x%X 0x%X 0x%X", AMD_SI_Read32(0x2BB4U), AMD_SI_Read32(0x2BB8U), AMD_SI_Read32(0x2BC0U));
    return TRUE;
}
