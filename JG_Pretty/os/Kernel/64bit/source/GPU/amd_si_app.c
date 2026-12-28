/*
 * AMD Radeon HD 7850 (1002:6819) - Stage 7
 * Service for programs that draw with the graphics card (Direct3D 9, WinApps/win32/d3d9_si.h):
 * - memory of the PC that the card reaches through a page table, and memory of the card for pictures
 * - runs one batch at a time and waits for its end
 * - a batch that does not end: the card is halted, the program is told and the service stays off until the next start of
 *   the computer. The memory of that program is not given back, the card could still use it
 * The 3D part runs only while a program uses it. The first start after each start of the computer draws the test pictures;
 * until they are right the file that allows it (amd3d_ok.txt, written by "amdtest 3d") is away, so if the PC stops here,
 * the next time the processor draws.
 */
#include "amd_si.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Synchronization.h"
#include "../DebugLog.h"
#include "../Window.h"

#define PC_SPACE    0x3FF00000U         /* the last MB of the addresses is not for programs */
#define CARD_FIRST  (192ULL << 20)      /* in front: screen, test area with ring and page table */
#define CARD_LAST   (32ULL << 20)       /* free at the end */
#define BATCH_SIGN  0x4942474AU

typedef struct APPMEM { struct APPMEM* next; void* owner; void* raw; DWORD addr; QWORD at, size; } APPMEM;    /* raw NULL: memory of the card */
typedef struct APPUSER { struct APPUSER* next; void* owner; } APPUSER;

static MUTEX    gs_lock;
static BOOL     gs_lockReady, gs_dead, gs_tested;
static APPMEM   *gs_pcMem, *gs_cardMem; /* sorted by at */
static APPUSER* gs_users;

BOOL AMD_SI_App_IsUser(void* owner)
{
    BOOL yes = FALSE;
    if (!gs_lockReady || !gs_users) return FALSE;
    Lock(&gs_lock);
    for (APPUSER* u = gs_users; u; u = u->next) if (u->owner == owner) yes = TRUE;
    Unlock(&gs_lock);
    return yes;
}
BOOL AMD_SI_App_Busy(void) { return gs_users != NULL || gs_dead; }

static BOOL app_start(void)
{
    const AMD_SI_STATE* st = AMD_SI_GetState();
    BOOL yes = TRUE, no = FALSE;
    QWORD screen = GetWindowManager()->qwPhysVideoMemoryAddress;
    if (!AMD_SI_3D_Flag(NULL))
    {
        DebugLog_Write("AMDSI", "S7 not used: run \"amdtest 3d\" in the console once");
        return FALSE;
    }
    if (screen >= st->vramPhys + (128ULL << 20) && screen < st->vramPhys + st->vramSize) return FALSE;     /* the screen is where our memory begins */
    AMD_SI_TestQuiet(gs_tested ? 2 : 1);
    if (!gs_tested) AMD_SI_3D_Flag(&no);
    BOOL ok = AMD_SI_3D_Start(!gs_tested, FALSE);
    if (ok && !gs_tested) { gs_tested = TRUE; AMD_SI_3D_Flag(&yes); }
    AMD_SI_TestQuiet(0);
    DebugLog_Write("AMDSI", ok ? "S7 open: the card draws for programs" : "S7 the 3D part does not start, the processor draws");
    if (!ok) gs_dead = TRUE;
    return ok;
}

int AMD_SI_App_Open(void* owner)
{
    APPUSER* u;
    if (!AMD_SI_GetState()->initialized || gs_dead) return 0;
    if (!gs_lockReady) { InitializeMutex(&gs_lock); gs_lockReady = TRUE; }
    Lock(&gs_lock);
    for (u = gs_users; u && u->owner != owner; u = u->next) ;
    if (u) { Unlock(&gs_lock); return 1; }
    u = (APPUSER*)AllocateMemory(sizeof(APPUSER));
    if (!u || (!gs_users && !app_start())) { if (u) FreeMemory(u); Unlock(&gs_lock); return 0; }
    u->owner = owner; u->next = gs_users; gs_users = u;
    Unlock(&gs_lock);
    return 1;
}

/* First free place. gap: bytes that stay free behind each piece */
static BOOL app_place(APPMEM** list, APPMEM* m, QWORD first, QWORD end, QWORD gap)
{
    APPMEM** at; QWORD v = first;
    for (at = list; *at && (*at)->at - v < m->size + gap; at = &(*at)->next) v = (*at)->at + (*at)->size + gap;
    if (v + m->size + gap > end) return FALSE;
    m->at = v; m->next = *at; *at = m;
    return TRUE;
}
DWORD AMD_SI_App_Alloc(void* owner, DWORD bytes, DWORD* va)
{
    BOOL card = (bytes & 0x80000000U) != 0, ok; APPMEM* m; DWORD size = ((bytes & 0x7FFFFFFFU) + 4095U) & ~4095U;
    if (!size || size > (card ? 0x40000000U : 0x10000000U) || gs_dead || !gs_lockReady || !(m = (APPMEM*)AllocateMemory(sizeof(APPMEM)))) return 0;
    m->owner = owner; m->size = size; m->raw = NULL;
    if (card)
    {
        QWORD base = (QWORD)(AMD_SI_Read32(AMD_SI_MC_VM_FB_LOCATION) & 0xFFFFU) << 24;
        Lock(&gs_lock);
        ok = app_place(&gs_cardMem, m, CARD_FIRST, ((QWORD)AMD_SI_GetState()->configMemSizeMb << 20) - CARD_LAST, 0);
        if (ok) { *va = (DWORD)((base + m->at) >> 8); m->addr = *va | 1U; }
        Unlock(&gs_lock);
        if (!ok) { FreeMemory(m); return 0; }
        return m->addr;
    }
    if (!(m->raw = AllocateMemory((QWORD)size + 4096ULL)) || (QWORD)m->raw + size + 4096ULL > 0xFFFFFFFFULL)
    {
        if (m->raw) FreeMemory(m->raw);
        FreeMemory(m);
        return 0;
    }
    m->addr = (DWORD)(((QWORD)m->raw + 4095ULL) & ~4095ULL);
    memset((void*)(QWORD)m->addr, 0, (int)size);
    Lock(&gs_lock);
    ok = app_place(&gs_pcMem, m, 0, PC_SPACE, 4096);        /* one page behind each leads nowhere */
    if (ok) { *va = AMD_SI_3D_Base() + (DWORD)m->at; AMD_SI_3D_Map(*va, size >> 12, m->addr); }
    Unlock(&gs_lock);
    if (!ok) { FreeMemory(m->raw); FreeMemory(m); return 0; }
    return m->addr;
}

/* Every batch is waited for, so memory is never in use here, except after a hang: then it stays */
static BOOL app_release(APPMEM** list, void* owner, DWORD addr)     /* addr 0: everything of this program */
{
    BOOL found = FALSE;
    for (APPMEM** at = list; *at; )
    {
        APPMEM* m = *at;
        if (m->owner != owner || (addr && m->addr != addr)) { at = &m->next; continue; }
        found = TRUE;
        if (gs_dead) { m->owner = NULL; at = &m->next; continue; }
        *at = m->next;
        if (m->raw) { AMD_SI_3D_Map(AMD_SI_3D_Base() + (DWORD)m->at, (DWORD)(m->size >> 12), 0); FreeMemory(m->raw); }
        FreeMemory(m);
    }
    return found;
}
BOOL AMD_SI_App_Free(void* owner, DWORD addr)
{
    if (!gs_lockReady || !addr) return FALSE;
    Lock(&gs_lock);
    BOOL found = app_release(addr & 1U ? &gs_cardMem : &gs_pcMem, owner, addr);
    Unlock(&gs_lock);
    return found;
}
void AMD_SI_App_Close(void* owner)      /* the program ends */
{
    APPUSER **u, *d;
    if (!gs_lockReady) return;
    Lock(&gs_lock);
    for (u = &gs_users; (d = *u) != NULL && d->owner != owner; u = &d->next) ;
    if (d)
    {
        app_release(&gs_pcMem, owner, 0);
        app_release(&gs_cardMem, owner, 0);
        *u = d->next;
        FreeMemory(d);
        if (!gs_users && !gs_dead)
        {
            AMD_SI_TestQuiet(2);
            AMD_SI_3D_Stop();
            AMD_SI_TestQuiet(0);
            DebugLog_Write("AMDSI", "S7 closed");
        }
    }
    Unlock(&gs_lock);
}

int AMD_SI_App_Run(void* owner, DWORD va, DWORD ms)
{
    APPMEM* m; int r = 1; DWORD at;
    if (!gs_lockReady) return 1;
    Lock(&gs_lock);
    at = va - AMD_SI_3D_Base();
    for (m = gs_pcMem; m && (m->owner != owner || at < m->at || at - m->at + 64U > m->size); m = m->next) ;
    if (m && !gs_dead && !(va & 31U))
    {
        const DWORD* p = (const DWORD*)(QWORD)(m->addr + (at - (DWORD)m->at));
        DWORD n = p[1];
        if (p[0] == BATCH_SIGN && n && !(n & 7U) && n < 0x100000U && at - m->at + 32U + (QWORD)n * 4U <= m->size)
        {
            r = AMD_SI_3D_RunBatch(va + 32U, n, ms) ? 2 : 0;
            if (r)
            {
                r |= (int)((AMD_SI_Read32(0x8504U) & 0xFFFFFFU) << 4);
                gs_dead = TRUE;
                DebugLog_Write("AMDSI", "S7 off until the next start of the computer, the processor draws");
                DebugLog_Flush();
            }
        }
    }
    Unlock(&gs_lock);
    return r;
}
