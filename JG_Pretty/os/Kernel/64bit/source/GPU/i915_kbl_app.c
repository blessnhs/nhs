/**
 *  파일 : GPU/i915_kbl_app.c
 *
 *  전체 기능 : 인텔 UHD 620 드라이버 5단계: 그래픽 장치로 그리는 프로그램(Direct3D 9)을 위한 서비스
 *    프로그램이 메모리를 얻고, 스스로 만든 명령 묶음(batch)을 넘기면 실행하고 끝날 때까지 기다린다
 *    끝나지 않는 묶음이 나오면 그 뒤로는 서비스를 끄고, 프로그램은 CPU로 그린다
 *
 *  이 파일을 쓰는 곳 : WIN32/WoW64Wide.c, WIN32/WoW64Api.c
 */
/*
 * Intel UHD Graphics 620 (8086:5917, Gen9.5) - Stage 5
 * Service for programs that draw with the graphics unit (Direct3D 9, WinApps/win32/d3d9_gen9.h):
 * - memory that the graphics unit can reach (GGTT addresses from 0x10000000 up, far from the picture of the screen)
 * - runs one batch at a time on the render ring and waits for its end
 * - a batch that does not end: the program is told and the service stays off until the next start of the computer. The unit is
 *   not reset: on a real UHD 620 the whole computer stood still during the reset. The picture on the screen does not need the unit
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
static APPMEM*  gs_mem;             /* sorted by va */
static APPUSER* gs_users;
static QWORD    gs_scratch;         /* unused addresses lead here */
static DWORD    gs_seqno = 0x3D200000U, gs_oldFreq;

/**
 *  CPU 캐시의 내용을 메모리로 내보내기
 *
 *  입력   : p (const void*) - 시작 주소
 *           n (DWORD) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → I915_App_Open() → app_flush()
 *  호출하는 곳 : I915_App_Open(), I915_App_Alloc(), I915_App_Run()
 */
static void app_flush(const void* p, DWORD n)
{
    // [비트] 64바이트(캐시 한 줄)의 배수로 내린다
    const BYTE* a = (const BYTE*)((QWORD)p & ~63ULL);
    for (; a < (const BYTE*)p + n; a += 64) __asm__ __volatile__("clflush (%0)" :: "r"(a) : "memory");
    __asm__ __volatile__("mfence" ::: "memory");
}
/**
 *  레지스터가 원하는 값이 될 때까지 기다리기
 *
 *  입력   : reg (DWORD) - 레지스터의 위치
 *           mask (DWORD) - 볼 비트
 *           value (DWORD) - 원하는 값
 *           us (DWORD) - 최대 시간 (마이크로초쯤)
 *  반환   : BOOL - 되었으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuFree() → I915_App_Free() → app_idle() → app_wait()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Win32_CleanupProcess() → win32_free_process() → WoW64_CleanupProcess() → wow_api_cleanup() → I915_App_Close() → app_idle() → app_wait()
 *  호출하는 곳 : app_ring(), app_idle()
 *  호출하는 함수 : I915_KBL_Read32()
 */
static BOOL app_wait(DWORD reg, DWORD mask, DWORD value, DWORD us)
{
    for (; us; us--)
    {
        // [비트] 필요한 비트만 비교한다
        if ((I915_KBL_Read32(reg) & mask) == value) return TRUE;
        for (int i = 0; i < 20; i++) __asm__ __volatile__("pause");
    }
    return FALSE;
}
/**
 *  이 칩에 필요한 설정 하기 (공개 문서에 있는 값)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → I915_App_Open() → app_setup()
 *  호출하는 곳 : I915_App_Open(), I915_App_Run()
 *  호출하는 함수 : I915_KBL_Write32(), I915_KBL_Read32()
 */
static void app_setup(void)         /* settings that every driver makes for this chip */
{
    static const DWORD set[][2] = {
        { 0x7014U, 0x21002100U }, { 0xE194U, 0x01140114U }, { 0xE4F0U, 0x81008100U }, { 0x7004U, 0x00420042U }, { 0xE188U, 0x00080000U },
        { 0x7300U, 0x80308030U }, { 0xE184U, 0x00020002U }, { 0xE180U, 0x20002000U }, { 0xE100U, 0x00100010U }, { 0x2580U, 0x00070004U } };
    DWORD i;
    for (i = 0; i < sizeof(set) / sizeof(set[0]); i++) I915_KBL_Write32(set[i][0], set[i][1]);
    // [비트] 필요한 비트만 켠다
    I915_KBL_Write32(0x4090U, I915_KBL_Read32(0x4090U) | 1U << 8 | 1U << 25);
    // [비트] 필요한 비트만 켠다
    I915_KBL_Write32(0x4DDCU, I915_KBL_Read32(0x4DDCU) | 1U << 31 | 1U << 27);
    // [비트] 필요한 비트만 켠다
    I915_KBL_Write32(0x940CU, I915_KBL_Read32(0x940CU) | 1U << 14);
    // [비트] 필요한 비트만 켠다
    I915_KBL_Write32(0x4AB0U, I915_KBL_Read32(0x4AB0U) | 1U << 18);
    /* The same settings as in the driver of Linux: without the first one the start of threads can stop for ever,
       the next ones switch off uncached atomics in the cache, which can also stop the unit */
    // [비트] 필요한 비트만 켠다
    I915_KBL_Write32(0xB004U, I915_KBL_Read32(0xB004U) | 1U << 7);
    // [비트] 필요한 비트만 끈다
    I915_KBL_Write32(0xB008U, I915_KBL_Read32(0xB008U) & ~1U);
    // [비트] 한 비트를 켜고 다른 비트를 끈다
    I915_KBL_Write32(0xB118U, (I915_KBL_Read32(0xB118U) | 1U << 21) & ~(1U << 22));
    // [비트] 한 비트를 켜고 다른 비트를 끈다
    I915_KBL_Write32(0xB11CU, (I915_KBL_Read32(0xB11CU) | 1U << 2) & ~(1U << 8));
    I915_KBL_Write32(0x20D4U, 0x00040004U);
    /* cache control: 0 none, 1 as the page table says, 2 all caches */
    I915_KBL_Write32(0xC800U, 0x09U); I915_KBL_Write32(0xC804U, 0x38U); I915_KBL_Write32(0xC808U, 0x3BU);
    I915_KBL_Write32(0xB020U, 0x00300010U); I915_KBL_Write32(0xB024U, 0x00100030U);
}
/**
 *  명령 고리를 처음 상태로 만들고 켜기
 *
 *  입력   : st (I915_KBL_STATE*) - 그래픽 장치의 상태
 *  반환   : BOOL - 켜졌으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuRun() → I915_App_Run() → app_ring()
 *  호출하는 곳 : I915_App_Run()
 *  호출하는 함수 : I915_KBL_Write32(), app_wait()
 */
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
/**
 *  그래픽 장치의 주소에 메모리 연결하기
 *
 *  입력   : va (DWORD) - 그래픽 장치가 보는 주소
 *           pages (DWORD) - 4KB 페이지 수
 *           phys (QWORD) - 메모리 주소. 0이면 연결을 푼다 (빈 페이지를 가리키게 한다)
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuAlloc() → I915_App_Alloc() → app_map()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Win32_CleanupProcess() → win32_free_process() → WoW64_CleanupProcess() → wow_api_cleanup() → I915_App_Close() → app_map()
 *  호출하는 곳 : I915_App_Alloc(), I915_App_Free(), I915_App_Close()
 *  호출하는 함수 : I915_KBL_GetState(), I915_KBL_Write32(), I915_KBL_Read32()
 */
static void app_map(DWORD va, DWORD pages, QWORD phys)     /* phys 0: nothing there */
{
    // [비트] 주소를 4096으로 나누면 변환표의 칸 번호다
    volatile QWORD* t = I915_KBL_GetState()->ggtt + (va >> 12);
    DWORD i;
    // [비트] 주소에 비트 0(쓰는 칸)을 붙인다
    for (i = 0; i < pages; i++) t[i] = (phys ? phys + (QWORD)i * 4096 : gs_scratch) | I915_GGTT_PTE_PRESENT;
    (void)t[pages - 1];
    I915_KBL_Write32(0x101008U, 1U);                        /* forget the old addresses */
    (void)I915_KBL_Read32(0x101008U);
}

/**
 *  프로그램이 서비스를 쓰기 시작한다. 첫 프로그램이면 장치를 준비한다
 *
 *  입력   : owner (void*) - 프로그램 (프로세스)
 *  반환   : int - 쓸 수 있으면 1, 아니면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → I915_App_Open()
 *  호출하는 곳 : h32_JG_GpuOpen()
 *  호출하는 함수 : I915_KBL_GetMutableState(), InitializeMutex(), Lock(), Unlock(), AllocateMemory(), memset(), app_flush(), FreeMemory(), I915_KBL_ForcewakeGet(), DebugLog_Write() 외 4개
 */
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
        // [비트] 4096의 배수로 올린다
        if (p) { gs_scratch = ((QWORD)p + 4095) & ~4095ULL; memset((void*)gs_scratch, 0, 4096); app_flush((void*)gs_scratch, 4096); }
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
        // [비트] 비트 7~0 = 가장 높은 클럭 (50MHz 단위)
        cap = I915_KBL_Read32(0x145998U); max = (cap & 255U) * 3U;      /* highest clock, in steps of 16.67 MHz */
        gs_oldFreq = I915_KBL_Read32(0xA008U);
        // [비트] 비트 31~23 = 바라는 클럭 (16.67MHz 단위)
        if (max) I915_KBL_Write32(0xA008U, max << 23);
        Sleep(2);
        DebugLog_Write("I915", "S5 open: clock max=%d MHz now=%d MHz, ring ctl=0x%X head=0x%X tail=0x%X", (int)(max * 50 / 3),
                       // [비트] 비트 31~23 = 지금 클럭
                       (int)((I915_KBL_Read32(0xA01CU) >> 23) * 50 / 3), I915_KBL_Read32(RCS(I915_RING_CTL)), I915_KBL_Read32(RCS(I915_RING_HEAD)), I915_KBL_Read32(RCS(I915_RING_TAIL)));
    }
    u->owner = owner; u->next = gs_users; gs_users = u;
    Unlock(&gs_lock);
    return 1;
}

/**
 *  서비스를 쓰고 있는 프로그램인가
 *
 *  입력   : owner (void*) - 프로그램 (프로세스)
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuAlloc() → I915_App_Alloc() → app_is_user()
 *  호출하는 곳 : I915_App_Alloc()
 */
static BOOL app_is_user(void* owner)
{
    APPUSER* u;
    for (u = gs_users; u; u = u->next) if (u->owner == owner) return TRUE;
    return FALSE;
}
/**
 *  그래픽 장치와 함께 쓸 메모리 얻기
 *
 *  입력   : owner (void*) - 프로그램 (프로세스)
 *           bytes (DWORD) - 바이트 수
 *  출력   : va (DWORD*) - 그래픽 장치가 보는 주소
 *  반환   : DWORD - CPU가 보는 주소, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuAlloc() → I915_App_Alloc()
 *  호출하는 곳 : h32_JG_GpuAlloc()
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), memset(), app_flush(), Lock(), app_is_user(), Unlock(), app_map()
 */
DWORD I915_App_Alloc(void* owner, DWORD bytes, DWORD* va)
{
    // [비트] 4096으로 나눈 페이지 수 (올림)
    APPMEM *m, **at; DWORD pages = (bytes + 4095U) >> 12, v = APP_VA_START;
    if (!bytes || bytes > 0x10000000U || !gs_lockReady || !(m = (APPMEM*)AllocateMemory(sizeof(APPMEM)))) return 0;
    if (!(m->raw = AllocateMemory((QWORD)pages * 4096 + 4096)) || (QWORD)m->raw + (QWORD)pages * 4096 + 4096 > 0xFFFFFFFFULL)
    {
        if (m->raw) FreeMemory(m->raw);
        FreeMemory(m);
        return 0;
    }
    // [비트] 4096의 배수로 올린다
    m->owner = owner; m->pages = pages; m->addr = (DWORD)(((QWORD)m->raw + 4095) & ~4095ULL);
    memset((void*)(QWORD)m->addr, 0, (int)(pages * 4096U));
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
/**
 *  그래픽 장치가 일을 모두 마칠 때까지 기다리기
 *
 *  입력   : 없음
 *  반환   : BOOL - 마쳤으면 TRUE. FALSE면 멈춘 것이라 메모리를 돌려받지 않는다
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuFree() → I915_App_Free() → app_idle()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Win32_CleanupProcess() → win32_free_process() → WoW64_CleanupProcess() → wow_api_cleanup() → I915_App_Close() → app_idle()
 *  호출하는 곳 : I915_App_Free(), I915_App_Close()
 *  호출하는 함수 : app_wait(), I915_KBL_GetState(), DebugLog_Write()
 */
static BOOL app_idle(void)          /* memory may only be given back when nothing is running. FALSE: the unit hangs and keeps its memory */
{
    if (!gs_dead && !app_wait(RCS(I915_RING_HEAD), 0x001FFFFCU, I915_KBL_GetState()->rcsRingTail, 1000000))
    {
        gs_dead = TRUE;
        DebugLog_Write("I915", "S5 not idle, off until the next start of the computer");
    }
    return !gs_dead;
}
/**
 *  메모리 돌려주기
 *
 *  입력   : owner (void*) - 프로그램 (프로세스)
 *           addr (DWORD) - 메모리의 주소
 *  반환   : BOOL - 찾았으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuFree() → I915_App_Free()
 *  호출하는 곳 : h32_JG_GpuFree()
 *  호출하는 함수 : Lock(), app_idle(), app_map(), Unlock(), FreeMemory()
 */
BOOL I915_App_Free(void* owner, DWORD addr)
{
    APPMEM **at, *m; BOOL idle = FALSE;
    if (!gs_lockReady) return FALSE;
    Lock(&gs_lock);
    for (at = &gs_mem; (m = *at) != NULL && (m->owner != owner || m->addr != addr); at = &m->next) ;
    if (m && (idle = app_idle())) { *at = m->next; app_map(m->va, m->pages, 0); }
    else if (m) m->owner = NULL;
    Unlock(&gs_lock);
    if (!m) return FALSE;
    if (idle) { FreeMemory(m->raw); FreeMemory(m); }
    return TRUE;
}
/**
 *  프로그램이 끝날 때 남은 메모리를 모두 돌려받기
 *
 *  입력   : owner (void*) - 프로그램 (프로세스)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Win32_CleanupProcess() → win32_free_process() → WoW64_CleanupProcess() → wow_api_cleanup() → I915_App_Close()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → … → Win32_CleanupProcess() → win32_free_process() → WoW64_CleanupProcess() → wow_api_cleanup() → I915_App_Close()
 *  호출하는 곳 : wow_api_cleanup()
 *  호출하는 함수 : Lock(), app_idle(), app_map(), FreeMemory(), I915_KBL_Write32(), I915_KBL_ForcewakeGet(), Unlock()
 */
void I915_App_Close(void* owner)    /* the program ends */
{
    APPUSER **u, *d; APPMEM **at, *m;
    if (!gs_lockReady) return;
    Lock(&gs_lock);
    for (u = &gs_users; (d = *u) != NULL && d->owner != owner; u = &d->next) ;
    if (d)
    {
        BOOL idle = app_idle();
        for (at = &gs_mem; (m = *at) != NULL; )
        {
            if (m->owner == owner && !idle) m->owner = NULL;
            if (m->owner != owner) { at = &m->next; continue; }
            *at = m->next;
            app_map(m->va, m->pages, 0);
            FreeMemory(m->raw); FreeMemory(m);
        }
        *u = d->next;
        FreeMemory(d);
        if (!gs_users && idle)
        {
            I915_KBL_Write32(0xA008U, gs_oldFreq);
            I915_KBL_ForcewakeGet(I915_FORCEWAKE_BLITTER_GEN9, I915_FORCEWAKE_ACK_BLITTER_GEN9, FALSE);
            I915_KBL_ForcewakeGet(I915_FORCEWAKE_RENDER_GEN9, I915_FORCEWAKE_ACK_RENDER_GEN9, FALSE);
        }
    }
    Unlock(&gs_lock);
}

/**
 *  묶음이 끝나지 않을 때 장치의 상태와 멈춘 곳의 명령을 로그에 남기기
 *
 *  입력   : owner (void*) - 프로그램 (프로세스)
 *           va (DWORD) - 그래픽 장치가 보는 주소
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuRun() → I915_App_Run() → app_hang_report()
 *  호출하는 곳 : I915_App_Run()
 *  호출하는 함수 : I915_KBL_Read32(), DebugLog_Write()
 */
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
                // [비트] 4의 배수로 내린 멈춘 위치
                DWORD o = (at - m->va) & ~3U; const DWORD* d = (const DWORD*)(QWORD)(m->addr + o) + i;
                if ((int)(o / 4) + i < 0 || o + (DWORD)(i + 8) * 4 > m->pages * 4096U) continue;
                DebugLog_Write("I915", "S5 HANG %d: %X %X %X %X %X %X %X %X", i, d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7]);
            }
}
/**
 *  명령 묶음 실행하고 끝날 때까지 기다리기
 *
 *  입력   : owner (void*) - 프로그램 (프로세스)
 *           va (DWORD) - 묶음의 주소 (8의 배수)
 *           ms (DWORD) - 최대 시간 (ms)
 *  반환   : int - 0 성공, 1 실행하지 못함, 2 끝나지 않음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuRun() → I915_App_Run()
 *  호출하는 곳 : h32_JG_GpuRun()
 *  호출하는 함수 : I915_KBL_GetMutableState(), Lock(), Unlock(), I915_KBL_Read32(), app_setup(), app_ring(), DebugLog_Write(), app_flush(), I915_KBL_Write32(), GetTickCount() 외 2개
 */
int I915_App_Run(void* owner, DWORD va, DWORD ms)
{
    I915_KBL_STATE* st = I915_KBL_GetMutableState();
    volatile DWORD* fence; DWORD seq, i; QWORD t; DWORD c[16]; APPMEM* m; BOOL ok = FALSE;
    if (!gs_lockReady) return 1;
    Lock(&gs_lock);
    for (m = gs_mem; m && (m->owner != owner || va < m->va || va - m->va >= m->pages * 4096U); m = m->next) ;
    // [비트] 8의 배수 주소여야 한다
    if (gs_dead || !m || (va & 7)) { Unlock(&gs_lock); return 1; }
    // [비트] 비트 0 = 고리가 켜져 있음. 절전 뒤에 꺼졌으면 다시 켠다
    if (!(I915_KBL_Read32(RCS(I915_RING_CTL)) & 1U) || I915_KBL_Read32(RCS(I915_RING_START)) != (DWORD)I915_KBL_RCS_RING_VA)
    {
        app_setup();                /* the state was lost, for example in a pause of the power */
        if (!app_ring(st)) { gs_dead = TRUE; Unlock(&gs_lock); DebugLog_Write("I915", "S5 the ring does not start"); return 1; }
    }
    fence = (volatile DWORD*)((BYTE*)st->rcsHwsCpu + APP_FENCE_OFF);
    seq = ++gs_seqno;
    // [비트] 캐시를 비우고, 끝나면 정한 곳에 값을 쓰게 한다
    c[0] = I915_CMD_PIPE_CONTROL; c[1] = I915_PIPE_CONTROL_CS_STALL | I915_PIPE_CONTROL_QW_WRITE | I915_PIPE_CONTROL_USE_GGTT | 1U << 18 | 1U << 11 | 1U << 10 | 1U << 3 | 1U << 2;
    c[2] = (DWORD)I915_KBL_RCS_HWS_VA + APP_DUMMY_OFF; c[3] = c[4] = c[5] = 0;
    c[6] = I915_MI_BATCH_BUFFER_START; c[7] = va; c[8] = 0; c[9] = I915_MI_NOOP;
    // [비트] 캐시를 비우고, 끝나면 정한 곳에 순서 번호를 쓰게 한다
    c[10] = I915_CMD_PIPE_CONTROL; c[11] = I915_PIPE_CONTROL_CS_STALL | I915_PIPE_CONTROL_QW_WRITE | I915_PIPE_CONTROL_USE_GGTT | 1U << 12 | 1U << 5 | 1U;
    c[12] = (DWORD)I915_KBL_RCS_HWS_VA + APP_FENCE_OFF; c[13] = 0; c[14] = seq; c[15] = 0;
    // [비트] 고리의 위치를 64의 배수로 맞춘다
    while (st->rcsRingTail & 63U) { st->rcsRingCpu[st->rcsRingTail / 4] = I915_MI_NOOP; app_flush(&st->rcsRingCpu[st->rcsRingTail / 4], 4); st->rcsRingTail = (st->rcsRingTail + 4U) & 4095U; }
    for (i = 0; i < 16; i++) st->rcsRingCpu[st->rcsRingTail / 4 + i] = c[i];
    app_flush(&st->rcsRingCpu[st->rcsRingTail / 4], 64);
    // [비트] 4096바이트의 고리를 돌아가며 쓴다
    st->rcsRingTail = (st->rcsRingTail + 64U) & 4095U;
    I915_KBL_Write32(RCS(I915_RING_TAIL), st->rcsRingTail);
    // [비트] 256번마다 캐시를 비우고 순서 번호가 바뀌었는지 본다
    for (i = 0; i < 20000 && !(ok = *fence == seq); i++) { if (!(i & 255)) app_flush((void*)fence, 4); __asm__ __volatile__("pause"); }
    for (t = GetTickCount(); !ok && GetTickCount() - t <= ms; ) { app_flush((void*)fence, 4); ok = *fence == seq; if (!ok) Sleep(1); }
    if (!ok)
    {
        app_hang_report(owner, va);
        gs_dead = TRUE;
        DebugLog_Write("I915", "S5 off until the next start of the computer, the processor draws");
    }
    Unlock(&gs_lock);
    return ok ? 0 : 2;
}
