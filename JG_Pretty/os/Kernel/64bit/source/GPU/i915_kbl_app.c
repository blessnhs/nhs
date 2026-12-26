/*
 * Intel UHD Graphics 620 (8086:5917, Gen9.5) - Stage 5
 * Service for programs that draw with the graphics unit (Direct3D 9, WinApps/win32/d3d9_gen9.h):
 * - memory that the graphics unit can reach (GGTT addresses from 0x10000000 up, far from the picture of the screen)
 * - runs one batch at a time on the render ring and waits for its end
 * - a batch that does not end: the render engine is reset and the program is told; after too many the service stays off
 * Commands and shaders are made by the program. The register values are those of the public documentation.
 */
#include "i915_kbl.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Synchronization.h"
#include "../DebugLog.h"

#define APP_VA_START   0x10000000U
#define APP_VA_END     0xE0000000U
#define APP_FENCE_OFF  0x140U
#define APP_DUMMY_OFF  0x180U
#define RCS(off)       (I915_RCS_BASE + (off))

typedef struct APPMEM { struct APPMEM* next; void* owner; void* raw; DWORD addr, va, pages; } APPMEM;
typedef struct APPUSER { struct APPUSER* next; void* owner; } APPUSER;

static MUTEX    gs_lock;
static BOOL     gs_lockReady, gs_dead;
static int      gs_hangs;
static APPMEM*  gs_mem;             /* sorted by va */
static APPUSER* gs_users;
static QWORD    gs_scratch;         /* unused addresses lead here */
static DWORD    gs_seqno = 0x3D200000U, gs_oldFreq;

static void app_flush(const void* p, DWORD n)
{
    const BYTE* a = (const BYTE*)((QWORD)p & ~63ULL);
    for (; a < (const BYTE*)p + n; a += 64) __asm__ __volatile__("clflush (%0)" :: "r"(a) : "memory");
    __asm__ __volatile__("mfence" ::: "memory");
}
static BOOL app_wait(DWORD reg, DWORD mask, DWORD value, DWORD us)
{
    for (; us; us--)
    {
        if ((I915_KBL_Read32(reg) & mask) == value) return TRUE;
        for (int i = 0; i < 20; i++) __asm__ __volatile__("pause");
    }
    return FALSE;
}
static void app_setup(void)         /* settings that every driver makes for this chip */
{
    static const DWORD set[][2] = {
        { 0x7014U, 0x21002100U }, { 0xE194U, 0x01140114U }, { 0xE4F0U, 0x81008100U }, { 0x7004U, 0x00420042U }, { 0xE188U, 0x00080000U },
        { 0x7300U, 0x80308030U }, { 0xE184U, 0x00020002U }, { 0xE180U, 0x20002000U }, { 0xE100U, 0x00100010U }, { 0x2580U, 0x00070004U } };
    DWORD i;
    for (i = 0; i < sizeof(set) / sizeof(set[0]); i++) I915_KBL_Write32(set[i][0], set[i][1]);
    I915_KBL_Write32(0x4090U, I915_KBL_Read32(0x4090U) | 1U << 8 | 1U << 25);
    I915_KBL_Write32(0x4DDCU, I915_KBL_Read32(0x4DDCU) | 1U << 31 | 1U << 27);
    I915_KBL_Write32(0x940CU, I915_KBL_Read32(0x940CU) | 1U << 14);
    I915_KBL_Write32(0x4AB0U, I915_KBL_Read32(0x4AB0U) | 1U << 18);
    /* cache control: 0 none, 1 as the page table says, 2 all caches */
    I915_KBL_Write32(0xC800U, 0x09U); I915_KBL_Write32(0xC804U, 0x38U); I915_KBL_Write32(0xC808U, 0x3BU);
    I915_KBL_Write32(0xB020U, 0x00300010U); I915_KBL_Write32(0xB024U, 0x00100030U);
}
static BOOL app_ring(I915_KBL_STATE* st)
{
    I915_KBL_Write32(RCS(I915_RING_CTL), 0);
    I915_KBL_Write32(RCS(I915_KBL_RING_HWS_PGA), (DWORD)I915_KBL_RCS_HWS_VA);
    I915_KBL_Write32(RCS(I915_RING_HEAD), 0);
    I915_KBL_Write32(RCS(I915_RING_TAIL), 0);
    I915_KBL_Write32(RCS(I915_RING_START), (DWORD)I915_KBL_RCS_RING_VA);
    I915_KBL_Write32(RCS(I915_RING_CTL), 1U);
    I915_KBL_Write32(RCS(I915_KBL_RING_MI_MODE), 0x01000000U);
    st->rcsRingTail = 0;
    return app_wait(RCS(I915_RING_CTL), 1U, 1U, 5000);
}
static void app_reset(void)
{
    int i;
    /* the ring has to stand still before the reset, otherwise the whole computer can stop */
    I915_KBL_Write32(RCS(I915_KBL_RING_MI_MODE), 0x01000100U);
    app_wait(RCS(I915_KBL_RING_MI_MODE), I915_KBL_MI_MODE_IDLE, I915_KBL_MI_MODE_IDLE, 1000);
    I915_KBL_Write32(RCS(I915_RING_HEAD), I915_KBL_Read32(RCS(I915_RING_TAIL)));
    I915_KBL_Write32(RCS(I915_RING_HEAD), 0);
    I915_KBL_Write32(RCS(I915_RING_TAIL), 0);
    I915_KBL_Write32(RCS(I915_RING_CTL), 0);
    (void)I915_KBL_Read32(RCS(I915_RING_CTL));
    I915_KBL_Write32(RCS(0xD0U), 0x00010001U);
    app_wait(RCS(0xD0U), 2U, 2U, 1000);
    for (i = 0; i < 2; i++) { I915_KBL_Write32(0x941CU, 2U); if (!app_wait(0x941CU, 2U, 0, 3000)) break; }
    I915_KBL_Write32(RCS(0xD0U), 0x00010000U);
}
static void app_map(DWORD va, DWORD pages, QWORD phys)     /* phys 0: nothing there */
{
    volatile QWORD* t = I915_KBL_GetState()->ggtt + (va >> 12);
    DWORD i;
    for (i = 0; i < pages; i++) t[i] = (phys ? phys + (QWORD)i * 4096 : gs_scratch) | I915_GGTT_PTE_PRESENT;
    (void)t[pages - 1];
    I915_KBL_Write32(0x101008U, 1U);                        /* forget the old addresses */
    (void)I915_KBL_Read32(0x101008U);
}

int I915_App_Open(void* owner)
{
    I915_KBL_STATE* st = I915_KBL_GetMutableState();
    APPUSER* u;
    if (!st->initialized || !st->rcsFenceOk || !st->rcsBatchExecOk || !st->rcs3dPrimOk || !st->rcsEuShaderOk || gs_dead) return 0;
    if (!gs_lockReady) { InitializeMutex(&gs_lock); gs_lockReady = TRUE; }
    Lock(&gs_lock);
    for (u = gs_users; u && u->owner != owner; u = u->next) ;
    if (u) { Unlock(&gs_lock); return 1; }
    if (!gs_scratch)
    {
        BYTE* p = (BYTE*)AllocateMemory(8192);
        if (p) { gs_scratch = ((QWORD)p + 4095) & ~4095ULL; MemSet((void*)gs_scratch, 0, 4096); app_flush((void*)gs_scratch, 4096); }
    }
    u = (APPUSER*)AllocateMemory(sizeof(APPUSER));
    if (!u || !gs_scratch) { if (u) FreeMemory(u); Unlock(&gs_lock); return 0; }
    if (!gs_users)
    {
        DWORD cap, max;
        if (!I915_KBL_ForcewakeGet(I915_FORCEWAKE_RENDER_GEN9, I915_FORCEWAKE_ACK_RENDER_GEN9, TRUE) ||
            !I915_KBL_ForcewakeGet(I915_FORCEWAKE_BLITTER_GEN9, I915_FORCEWAKE_ACK_BLITTER_GEN9, TRUE))
        {
            DebugLog_Write("I915", "S5 the graphics unit does not wake up");
            FreeMemory(u); Unlock(&gs_lock);
            return 0;
        }
        app_setup();
        cap = I915_KBL_Read32(0x145998U); max = (cap & 255U) * 3U;      /* highest clock, in steps of 16.67 MHz */
        gs_oldFreq = I915_KBL_Read32(0xA008U);
        if (max) I915_KBL_Write32(0xA008U, max << 23);
        Sleep(2);
        DebugLog_Write("I915", "S5 open: clock max=%d MHz now=%d MHz, ring ctl=0x%X head=0x%X tail=0x%X", (int)(max * 50 / 3),
                       (int)((I915_KBL_Read32(0xA01CU) >> 23) * 50 / 3), I915_KBL_Read32(RCS(I915_RING_CTL)), I915_KBL_Read32(RCS(I915_RING_HEAD)), I915_KBL_Read32(RCS(I915_RING_TAIL)));
    }
    u->owner = owner; u->next = gs_users; gs_users = u;
    Unlock(&gs_lock);
    return 1;
}

static BOOL app_is_user(void* owner)
{
    APPUSER* u;
    for (u = gs_users; u; u = u->next) if (u->owner == owner) return TRUE;
    return FALSE;
}
DWORD I915_App_Alloc(void* owner, DWORD bytes, DWORD* va)
{
    APPMEM *m, **at; DWORD pages = (bytes + 4095U) >> 12, v = APP_VA_START;
    if (!bytes || bytes > 0x10000000U || !gs_lockReady || !(m = (APPMEM*)AllocateMemory(sizeof(APPMEM)))) return 0;
    if (!(m->raw = AllocateMemory((QWORD)pages * 4096 + 4096)) || (QWORD)m->raw + (QWORD)pages * 4096 + 4096 > 0xFFFFFFFFULL)
    {
        if (m->raw) FreeMemory(m->raw);
        FreeMemory(m);
        return 0;
    }
    m->owner = owner; m->pages = pages; m->addr = (DWORD)(((QWORD)m->raw + 4095) & ~4095ULL);
    MemSet((void*)(QWORD)m->addr, 0, (int)(pages * 4096U));
    app_flush((void*)(QWORD)m->addr, pages * 4096U);
    Lock(&gs_lock);
    for (at = &gs_mem; *at && (*at)->va - v < (pages + 1) * 4096U; at = &(*at)->next) v = (*at)->va + ((*at)->pages + 1) * 4096U;   /* one free page behind each */
    if (!app_is_user(owner) || v >= APP_VA_END || APP_VA_END - v < (pages + 1) * 4096U) { Unlock(&gs_lock); FreeMemory(m->raw); FreeMemory(m); return 0; }
    m->va = v; m->next = *at; *at = m;
    app_map(v, pages, m->addr);
    app_map(v + pages * 4096U, 1, 0);
    Unlock(&gs_lock);
    *va = v;
    return m->addr;
}
static void app_idle(void)          /* memory may only be given back when nothing is running */
{
    if (gs_dead) return;
    if (app_wait(RCS(I915_RING_HEAD), 0x001FFFFCU, I915_KBL_GetState()->rcsRingTail, 1000000)) return;
    app_reset();
    app_setup();
    if (!app_ring(I915_KBL_GetMutableState())) gs_dead = TRUE;
}
BOOL I915_App_Free(void* owner, DWORD addr)
{
    APPMEM **at, *m;
    if (!gs_lockReady) return FALSE;
    Lock(&gs_lock);
    for (at = &gs_mem; (m = *at) != NULL && (m->owner != owner || m->addr != addr); at = &m->next) ;
    if (m) { app_idle(); *at = m->next; app_map(m->va, m->pages, 0); }
    Unlock(&gs_lock);
    if (!m) return FALSE;
    FreeMemory(m->raw); FreeMemory(m);
    return TRUE;
}
void I915_App_Close(void* owner)    /* the program ends */
{
    APPUSER **u, *d; APPMEM **at, *m;
    if (!gs_lockReady) return;
    Lock(&gs_lock);
    for (u = &gs_users; (d = *u) != NULL && d->owner != owner; u = &d->next) ;
    if (d)
    {
        app_idle();
        for (at = &gs_mem; (m = *at) != NULL; )
        {
            if (m->owner != owner) { at = &m->next; continue; }
            *at = m->next;
            app_map(m->va, m->pages, 0);
            FreeMemory(m->raw); FreeMemory(m);
        }
        *u = d->next;
        FreeMemory(d);
        if (!gs_users)
        {
            I915_KBL_Write32(0xA008U, gs_oldFreq);
            I915_KBL_ForcewakeGet(I915_FORCEWAKE_BLITTER_GEN9, I915_FORCEWAKE_ACK_BLITTER_GEN9, FALSE);
            I915_KBL_ForcewakeGet(I915_FORCEWAKE_RENDER_GEN9, I915_FORCEWAKE_ACK_RENDER_GEN9, FALSE);
        }
    }
    Unlock(&gs_lock);
}

static void app_hang_report(void* owner, DWORD va)
{
    DWORD at = I915_KBL_Read32(RCS(I915_KBL_RING_ACTHD)); APPMEM* m; int i;
    DebugLog_Write("I915", "S5 HANG batch=0x%X at=0x%X ipehr=0x%X instdone=0x%X head=0x%X tail=0x%X", va, at, I915_KBL_Read32(RCS(0x68U)), I915_KBL_Read32(RCS(0x6CU)),
                   I915_KBL_Read32(RCS(I915_RING_HEAD)), I915_KBL_Read32(RCS(I915_RING_TAIL)));
    DebugLog_Write("I915", "S5 HANG fault=0x%X fault_tlb=0x%X/0x%X sc=0x%X row=0x%X sampler=0x%X", I915_KBL_Read32(0x4094U), I915_KBL_Read32(0x4B10U), I915_KBL_Read32(0x4B14U),
                   I915_KBL_Read32(0x7100U), I915_KBL_Read32(0xE164U), I915_KBL_Read32(0xE160U));
    for (m = gs_mem; m; m = m->next)
        if (m->owner == owner && at >= m->va && at - m->va < m->pages * 4096U)
            for (i = -24; i < 8; i += 8)
            {
                DWORD o = (at - m->va) & ~3U; const DWORD* d = (const DWORD*)(QWORD)(m->addr + o) + i;
                if ((int)(o / 4) + i < 0 || o + (DWORD)(i + 8) * 4 > m->pages * 4096U) continue;
                DebugLog_Write("I915", "S5 HANG %d: %X %X %X %X %X %X %X %X", i, d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7]);
            }
}
int I915_App_Run(void* owner, DWORD va, DWORD ms)
{
    I915_KBL_STATE* st = I915_KBL_GetMutableState();
    volatile DWORD* fence; DWORD seq, i; QWORD t; DWORD c[16]; APPMEM* m; BOOL ok = FALSE;
    if (!gs_lockReady) return 1;
    Lock(&gs_lock);
    for (m = gs_mem; m && (m->owner != owner || va < m->va || va - m->va >= m->pages * 4096U); m = m->next) ;
    if (gs_dead || !m || (va & 7)) { Unlock(&gs_lock); return 1; }
    if (!(I915_KBL_Read32(RCS(I915_RING_CTL)) & 1U) || I915_KBL_Read32(RCS(I915_RING_START)) != (DWORD)I915_KBL_RCS_RING_VA)
    {
        app_setup();                /* the state was lost, for example in a pause of the power */
        if (!app_ring(st)) { gs_dead = TRUE; Unlock(&gs_lock); DebugLog_Write("I915", "S5 the ring does not start"); return 1; }
    }
    fence = (volatile DWORD*)((BYTE*)st->rcsHwsCpu + APP_FENCE_OFF);
    seq = ++gs_seqno;
    c[0] = I915_CMD_PIPE_CONTROL; c[1] = I915_PIPE_CONTROL_CS_STALL | I915_PIPE_CONTROL_QW_WRITE | I915_PIPE_CONTROL_USE_GGTT | 1U << 18 | 1U << 11 | 1U << 10 | 1U << 3 | 1U << 2;
    c[2] = (DWORD)I915_KBL_RCS_HWS_VA + APP_DUMMY_OFF; c[3] = c[4] = c[5] = 0;
    c[6] = I915_MI_BATCH_BUFFER_START; c[7] = va; c[8] = 0; c[9] = I915_MI_NOOP;
    c[10] = I915_CMD_PIPE_CONTROL; c[11] = I915_PIPE_CONTROL_CS_STALL | I915_PIPE_CONTROL_QW_WRITE | I915_PIPE_CONTROL_USE_GGTT | 1U << 12 | 1U << 5 | 1U;
    c[12] = (DWORD)I915_KBL_RCS_HWS_VA + APP_FENCE_OFF; c[13] = 0; c[14] = seq; c[15] = 0;
    while (st->rcsRingTail & 63U) { st->rcsRingCpu[st->rcsRingTail / 4] = I915_MI_NOOP; app_flush(&st->rcsRingCpu[st->rcsRingTail / 4], 4); st->rcsRingTail = (st->rcsRingTail + 4U) & 4095U; }
    for (i = 0; i < 16; i++) st->rcsRingCpu[st->rcsRingTail / 4 + i] = c[i];
    app_flush(&st->rcsRingCpu[st->rcsRingTail / 4], 64);
    st->rcsRingTail = (st->rcsRingTail + 64U) & 4095U;
    I915_KBL_Write32(RCS(I915_RING_TAIL), st->rcsRingTail);
    for (i = 0; i < 20000 && !(ok = *fence == seq); i++) { if (!(i & 255)) app_flush((void*)fence, 4); __asm__ __volatile__("pause"); }
    for (t = GetTickCount(); !ok && GetTickCount() - t <= ms; ) { app_flush((void*)fence, 4); ok = *fence == seq; if (!ok) Sleep(1); }
    if (!ok)
    {
        app_hang_report(owner, va);
        Sleep(400);                 /* the log task writes the report before the reset, which is the dangerous part */
        app_reset();
        app_setup();
        if (!app_ring(st) || ++gs_hangs >= 40) gs_dead = TRUE;
        DebugLog_Write("I915", "S5 reset done, hang %d, %s", gs_hangs, gs_dead ? "off until the next start" : "continues");
    }
    Unlock(&gs_lock);
    return ok ? 0 : 2;
}
