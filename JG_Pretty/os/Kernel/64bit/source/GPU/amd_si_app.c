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
/**
 *  파일 : GPU/amd_si_app.c
 *
 *  전체 기능 : AMD HD 7850 드라이버 7단계: 그래픽 카드로 그리는 프로그램(Direct3D 9)을 위한 서비스
 *    프로그램이 메모리를 얻고, 스스로 만든 명령 묶음(batch)을 넘기면 실행하고 끝날 때까지 기다린다
 *    "amdtest 3d" 시험에 성공한 컴퓨터에서만 켜진다. 끝나지 않는 묶음이 나오면 카드를 멈추고 다음 부팅까지 끈다
 *
 *  이 파일을 쓰는 곳 : WIN32/WoW64Wide.c, GPU/amd_si_3d.c, GPU/amd_si_test.c, WIN32/WoW64Api.c
 */
#include "amd_si.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Synchronization.h"
#include "../DebugLog.h"
#include "../Window.h"

#define PC_SPACE    0x3FF00000U         /* the last MB of the addresses is not for programs */
// [비트] 192MB. 앞쪽은 화면, 시험 자리, 명령 고리, 페이지 표가 쓴다
#define CARD_FIRST  (192ULL << 20)      /* in front: screen, test area with ring and page table */
// [비트] 32MB. 끝부분을 비워 둔다
#define CARD_LAST   (32ULL << 20)       /* free at the end */
#define BATCH_SIGN  0x4942474AU

typedef struct APPMEM { struct APPMEM* next; void* owner; void* raw; DWORD addr; QWORD at, size; } APPMEM;    /* raw NULL: memory of the card */
typedef struct APPUSER { struct APPUSER* next; void* owner; } APPUSER;

static MUTEX    gs_lock;
static BOOL     gs_lockReady, gs_dead, gs_tested;
static BOOL     gs_off;                 /* did not start, the card is free. "amdtest 3d" may allow it again */
static APPMEM   *gs_pcMem, *gs_cardMem; /* sorted by at */
static APPUSER* gs_users;

/**
 *  서비스를 쓰고 있는 프로그램인가
 *
 *  입력   : owner (void*) - 프로그램 (프로세스)
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuAlloc() → AMD_SI_App_IsUser()
 *  호출하는 곳 : h32_JG_GpuAlloc(), h32_JG_GpuFree(), h32_JG_GpuRun()
 *  호출하는 함수 : Lock(), Unlock()
 */
BOOL AMD_SI_App_IsUser(void* owner)
{
    BOOL yes = FALSE;
    if (!gs_lockReady || !gs_users) return FALSE;
    Lock(&gs_lock);
    for (APPUSER* u = gs_users; u; u = u->next) if (u->owner == owner) yes = TRUE;
    Unlock(&gs_lock);
    return yes;
}
/**
 *  서비스를 쓰는 프로그램이 있거나 카드가 멈춰 있는가 (amdtest가 확인한다)
 *
 *  입력   : 없음
 *  반환   : BOOL - 그러면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_App_Busy()
 *  호출하는 곳 : AMD_SI_RunTest3D(), AMD_SI_RunTest()
 */
BOOL AMD_SI_App_Busy(void) { return gs_users != NULL || gs_dead; }
/**
 *  시작하지 못해 꺼 둔 카드를 다시 쓰게 하기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_App_Allow()
 *  호출하는 곳 : AMD_SI_RunTest3D()
 */
void AMD_SI_App_Allow(void) { gs_off = FALSE; }

/**
 *  카드의 3D 부분 켜기. 부팅 뒤 처음이면 시험 그림부터 그려 확인한다
 *
 *  입력   : 없음
 *  반환   : BOOL - 켜졌으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start()
 *  호출하는 곳 : AMD_SI_App_Open()
 *  호출하는 함수 : AMD_SI_GetState(), GetWindowManager(), AMD_SI_3D_Flag(), DebugLog_Write(), AMD_SI_TestQuiet(), AMD_SI_3D_Start()
 */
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
    // [비트] 화면이 카드 메모리의 128MB 뒤에 있으면 자리가 겹치므로 쓰지 않는다
    if (screen >= st->vramPhys + (128ULL << 20) && screen < st->vramPhys + st->vramSize) return FALSE;     /* the screen is where our memory begins */
    AMD_SI_TestQuiet(gs_tested ? 2 : 1);
    if (!gs_tested) AMD_SI_3D_Flag(&no);
    BOOL ok = AMD_SI_3D_Start(!gs_tested, FALSE);
    /* the file only had to be away in case the PC stops. It goes on, so the next start of the PC may try again */
    if (!gs_tested) AMD_SI_3D_Flag(&yes);
    if (ok) gs_tested = TRUE;
    AMD_SI_TestQuiet(0);
    DebugLog_Write("AMDSI", ok ? "S7 open: the card draws for programs" : "S7 the 3D part does not start, the processor draws");
    if (!ok) gs_off = TRUE;
    return ok;
}

/**
 *  프로그램이 서비스를 쓰기 시작한다
 *
 *  입력   : owner (void*) - 프로그램 (프로세스)
 *  반환   : int - 쓸 수 있으면 1, 아니면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open()
 *  호출하는 곳 : h32_JG_GpuOpen()
 *  호출하는 함수 : AMD_SI_GetState(), InitializeMutex(), Lock(), Unlock(), AllocateMemory(), app_start(), FreeMemory()
 */
int AMD_SI_App_Open(void* owner)
{
    APPUSER* u;
    if (!AMD_SI_GetState()->initialized || gs_dead || gs_off) return 0;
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

/**
 *  메모리 목록에서 첫 빈자리 찾아 넣기
 *
 *  기능   : First free place. gap: bytes that stay free behind each piece
 *  입력   : list (APPMEM**) - 메모리 목록 (위치 순서)
 *           m (APPMEM*) - 넣을 메모리 (위치를 정해 준다)
 *           first (QWORD) - 쓸 수 있는 첫 위치
 *           end (QWORD) - 쓸 수 있는 끝 위치
 *           gap (QWORD) - 조각 사이에 비워 둘 바이트 수
 *  출력   : m (APPMEM*) - 넣을 메모리 (위치를 정해 준다)
 *  반환   : BOOL - 자리가 있으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuAlloc() → AMD_SI_App_Alloc() → app_place()
 *  호출하는 곳 : AMD_SI_App_Alloc()
 */
static BOOL app_place(APPMEM** list, APPMEM* m, QWORD first, QWORD end, QWORD gap)
{
    APPMEM** at; QWORD v = first;
    for (at = list; *at && (*at)->at - v < m->size + gap; at = &(*at)->next) v = (*at)->at + (*at)->size + gap;
    if (v + m->size + gap > end) return FALSE;
    m->at = v; m->next = *at; *at = m;
    return TRUE;
}
/**
 *  카드와 함께 쓸 메모리 얻기
 *
 *  입력   : owner (void*) - 프로그램 (프로세스)
 *           bytes (DWORD) - 바이트 수. 비트 31을 켜면 카드의 메모리(그림용)
 *  출력   : va (DWORD*) - 카드가 보는 주소 (카드의 메모리면 256으로 나눈 값)
 *  반환   : DWORD - CPU가 보는 주소 (카드의 메모리면 표시용 번호), 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuAlloc() → AMD_SI_App_Alloc()
 *  호출하는 곳 : h32_JG_GpuAlloc()
 *  호출하는 함수 : AllocateMemory(), AMD_SI_Read32(), Lock(), app_place(), AMD_SI_GetState(), Unlock(), FreeMemory(), memset(), AMD_SI_3D_Base(), AMD_SI_3D_Map()
 */
DWORD AMD_SI_App_Alloc(void* owner, DWORD bytes, DWORD* va)
{
    // [비트] 비트 31 = 카드의 메모리를 원한다. 크기는 4096의 배수로 올린다
    BOOL card = (bytes & 0x80000000U) != 0, ok; APPMEM* m; DWORD size = ((bytes & 0x7FFFFFFFU) + 4095U) & ~4095U;
    if (!size || size > (card ? 0x40000000U : 0x10000000U) || gs_dead || !gs_lockReady || !(m = (APPMEM*)AllocateMemory(sizeof(APPMEM)))) return 0;
    m->owner = owner; m->size = size; m->raw = NULL;
    if (card)
    {
        // [비트] 비트 15~0 = 카드 메모리의 시작 (16MB 단위)
        QWORD base = (QWORD)(AMD_SI_Read32(AMD_SI_MC_VM_FB_LOCATION) & 0xFFFFU) << 24;
        Lock(&gs_lock);
        // [비트] MB를 바이트로 바꾼다
        ok = app_place(&gs_cardMem, m, CARD_FIRST, ((QWORD)AMD_SI_GetState()->configMemSizeMb << 20) - CARD_LAST, 0);
        // [비트] 주소를 256으로 나누어 돌려주고, 비트 0으로 카드의 메모리임을 표시한다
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
    // [비트] 4096의 배수로 올린다
    m->addr = (DWORD)(((QWORD)m->raw + 4095ULL) & ~4095ULL);
    memset((void*)(QWORD)m->addr, 0, (int)size);
    Lock(&gs_lock);
    ok = app_place(&gs_pcMem, m, 0, PC_SPACE, 4096);        /* one page behind each leads nowhere */
    // [비트] 페이지 수만큼 카드의 페이지 표에 연결한다
    if (ok) { *va = AMD_SI_3D_Base() + (DWORD)m->at; AMD_SI_3D_Map(*va, size >> 12, m->addr); }
    Unlock(&gs_lock);
    if (!ok) { FreeMemory(m->raw); FreeMemory(m); return 0; }
    return m->addr;
}

/**
 *  프로그램의 메모리 돌려받기
 *
 *  기능   : Every batch is waited for, so memory is never in use here, except after a hang: then it stays
 *  입력   : list (APPMEM**) - 메모리 목록 (위치 순서)
 *           owner (void*) - 프로그램 (프로세스)
 *           addr (DWORD) - 돌려받을 메모리. 0이면 그 프로그램의 것을 모두
 *  반환   : BOOL - 찾았으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuFree() → AMD_SI_App_Free() → app_release()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Win32_CleanupProcess() → win32_free_process() → WoW64_CleanupProcess() → wow_api_cleanup() → AMD_SI_App_Close() → app_release()
 *  호출하는 곳 : AMD_SI_App_Free(), AMD_SI_App_Close()
 *  호출하는 함수 : AMD_SI_3D_Map(), AMD_SI_3D_Base(), FreeMemory()
 */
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
        // [비트] 카드의 페이지 표에서 연결을 푼다
        if (m->raw) { AMD_SI_3D_Map(AMD_SI_3D_Base() + (DWORD)m->at, (DWORD)(m->size >> 12), 0); FreeMemory(m->raw); }
        FreeMemory(m);
    }
    return found;
}
/**
 *  메모리 돌려주기
 *
 *  입력   : owner (void*) - 프로그램 (프로세스)
 *           addr (DWORD) - 메모리의 주소. 비트 0이 1이면 카드의 메모리
 *  반환   : BOOL - 찾았으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuFree() → AMD_SI_App_Free()
 *  호출하는 곳 : h32_JG_GpuFree()
 *  호출하는 함수 : Lock(), app_release(), Unlock()
 */
BOOL AMD_SI_App_Free(void* owner, DWORD addr)
{
    if (!gs_lockReady || !addr) return FALSE;
    Lock(&gs_lock);
    // [비트] 비트 0 = 카드의 메모리인가
    BOOL found = app_release(addr & 1U ? &gs_cardMem : &gs_pcMem, owner, addr);
    Unlock(&gs_lock);
    return found;
}
/**
 *  프로그램이 끝날 때 정리하기. 마지막 프로그램이면 3D 부분을 끈다
 *
 *  입력   : owner (void*) - 프로그램 (프로세스)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Win32_CleanupProcess() → win32_free_process() → WoW64_CleanupProcess() → wow_api_cleanup() → AMD_SI_App_Close()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → … → Win32_CleanupProcess() → win32_free_process() → WoW64_CleanupProcess() → wow_api_cleanup() → AMD_SI_App_Close()
 *  호출하는 곳 : wow_api_cleanup()
 *  호출하는 함수 : Lock(), app_release(), FreeMemory(), AMD_SI_TestQuiet(), AMD_SI_3D_Stop(), DebugLog_Write(), Unlock()
 */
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

/**
 *  명령 묶음 실행하고 끝날 때까지 기다리기
 *
 *  입력   : owner (void*) - 프로그램 (프로세스)
 *           va (DWORD) - 묶음의 주소 (32의 배수). 앞에 표시와 길이가 있다
 *           ms (DWORD) - 최대 시간 (ms)
 *  반환   : int - 0 성공, 1 실행하지 못함, 2 끝나지 않음 (비트 4부터는 그린 점의 수를 세는 값)
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuRun() → AMD_SI_App_Run()
 *  호출하는 곳 : h32_JG_GpuRun()
 *  호출하는 함수 : Lock(), AMD_SI_3D_Base(), AMD_SI_3D_RunBatch(), AMD_SI_Read32(), DebugLog_Write(), DebugLog_Flush(), Unlock()
 */
int AMD_SI_App_Run(void* owner, DWORD va, DWORD ms)
{
    APPMEM* m; int r = 1; DWORD at;
    if (!gs_lockReady) return 1;
    Lock(&gs_lock);
    at = va - AMD_SI_3D_Base();
    for (m = gs_pcMem; m && (m->owner != owner || at < m->at || at - m->at + 64U > m->size); m = m->next) ;
    // [비트] 32의 배수 주소여야 한다
    if (m && !gs_dead && !(va & 31U))
    {
        const DWORD* p = (const DWORD*)(QWORD)(m->addr + (at - (DWORD)m->at));
        DWORD n = p[1];
        // [비트] 표시가 맞고, 길이가 8의 배수이고, 메모리 안에 들어가는지 확인한다
        if (p[0] == BATCH_SIGN && n && !(n & 7U) && n < 0x100000U && at - m->at + 32U + (QWORD)n * 4U <= m->size)
        {
            r = AMD_SI_3D_RunBatch(va + 32U, n, ms) ? 2 : 0;
            if (r)
            {
                // [비트] 비트 23~0의 값을 결과의 비트 27~4에 넣는다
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
