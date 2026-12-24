/* win.cpp - what the kernel of JG OS does not have, or has in a simpler way: locks, threads and pools, timers, completion ports,
 * sockets that work in the background, .ini files, check sums. Functions of other systems (certificates, HTTP servers) say that
 * they are not there. Names that the kernel has too are asked for through JgProc; programs get the ones of this file. */
#include "jg.h"
typedef unsigned long long Q;
extern "C" __declspec(dllimport) void* WINAPI JgProc(const char* name);
void jg_thread_end(); void jg_crt_start(); void jg_io_start();
static __forceinline DWORD tid() { return (DWORD)__readgsqword(0x48); }
static void rest(int* n) { if (++*n < 100) _mm_pause(); else Sleep(*n < 400 ? 0 : 1); }
static struct { HANDLE (WINAPI* CreateThread)(LPSECURITY_ATTRIBUTES, SIZE_T, LPTHREAD_START_ROUTINE, LPVOID, DWORD, LPDWORD); DWORD (WINAPI* Wait)(HANDLE, DWORD); BOOL (WINAPI* Close)(HANDLE);
    int (WINAPI* socket)(int, int, int); int (WINAPI* connect)(int, void*, int); int (WINAPI* send)(int, const char*, int, int); int (WINAPI* recv)(int, char*, int, int); int (WINAPI* closesocket)(int); int (WINAPI* bind)(int, void*, int); int (WINAPI* listen)(int, int); int (WINAPI* accept)(int, void*, int*); int (WINAPI* ioctl)(int, int, DWORD*); int (WINAPI* sendto)(int, const char*, int, int, void*, int); int (WINAPI* recvfrom)(int, char*, int, int, void*, int*);
    int (WINAPI* ready)(int, int); int (WINAPI* name)(int, int, void*); int (WINAPI* some)(int, const char*, int); } K;

/* ============================================================ locks */
#define CS_FREE (-1)
EXP void WINAPI InitializeCriticalSection(LPCRITICAL_SECTION c) { memset(c, 0, sizeof(*c)); c->LockCount = CS_FREE; }
EXP BOOL WINAPI InitializeCriticalSectionAndSpinCount(LPCRITICAL_SECTION c, DWORD) { InitializeCriticalSection(c); return 1; }
EXP BOOL WINAPI InitializeCriticalSectionEx(LPCRITICAL_SECTION c, DWORD, DWORD) { InitializeCriticalSection(c); return 1; }
EXP void WINAPI DeleteCriticalSection(LPCRITICAL_SECTION c) { memset(c, 0, sizeof(*c)); c->LockCount = CS_FREE; }
EXP BOOL WINAPI TryEnterCriticalSection(LPCRITICAL_SECTION c) { HANDLE me = (HANDLE)(Q)tid(); if (c->OwningThread == me && c->RecursionCount) { ++c->RecursionCount; return 1; } if (_InterlockedCompareExchange(&c->LockCount, 0, CS_FREE) != CS_FREE) return 0; c->OwningThread = me; c->RecursionCount = 1; return 1; }
EXP void WINAPI EnterCriticalSection(LPCRITICAL_SECTION c) { int n = 0; while (!TryEnterCriticalSection(c)) { while (*(volatile LONG*)&c->LockCount != CS_FREE) rest(&n); } }
EXP void WINAPI LeaveCriticalSection(LPCRITICAL_SECTION c) { if (--c->RecursionCount) return; c->OwningThread = 0; _InterlockedExchange(&c->LockCount, CS_FREE); }
/* 0 free, -1 one writer, n readers; a waiting writer does not hold readers back */
#define SRW(l) ((volatile LONG64*)&(l)->Ptr)
EXP void WINAPI InitializeSRWLock(PSRWLOCK l) { l->Ptr = 0; }
EXP BOOLEAN WINAPI TryAcquireSRWLockExclusive(PSRWLOCK l) { return _InterlockedCompareExchange64(SRW(l), -1, 0) == 0; }
EXP void WINAPI AcquireSRWLockExclusive(PSRWLOCK l) { int n = 0; while (!TryAcquireSRWLockExclusive(l)) rest(&n); }
EXP void WINAPI ReleaseSRWLockExclusive(PSRWLOCK l) { _InterlockedExchange64(SRW(l), 0); }
EXP BOOLEAN WINAPI TryAcquireSRWLockShared(PSRWLOCK l) { LONG64 v = *SRW(l); while (v >= 0) { LONG64 o = _InterlockedCompareExchange64(SRW(l), v + 1, v); if (o == v) return 1; v = o; } return 0; }
EXP void WINAPI AcquireSRWLockShared(PSRWLOCK l) { int n = 0; while (!TryAcquireSRWLockShared(l)) rest(&n); }
EXP void WINAPI ReleaseSRWLockShared(PSRWLOCK l) { _InterlockedDecrement64(SRW(l)); }
/* Waiting threads stand in a line; the lowest bit of the pointer locks it */
struct WAITER { WAITER* next; volatile long go; };
static WAITER* cv_lock(PCONDITION_VARIABLE v) { int n = 0; for (;;) { LONG64 o = *(volatile LONG64*)&v->Ptr; if (!(o & 1) && _InterlockedCompareExchange64((volatile LONG64*)&v->Ptr, o | 1, o) == o) return (WAITER*)o; rest(&n); } }
static void cv_unlock(PCONDITION_VARIABLE v, WAITER* w) { _InterlockedExchange64((volatile LONG64*)&v->Ptr, (LONG64)w); }
EXP void WINAPI InitializeConditionVariable(PCONDITION_VARIABLE v) { v->Ptr = 0; }
static BOOL cv_wait(PCONDITION_VARIABLE v, WAITER* w, DWORD ms)
{
    ULONGLONG t0 = GetTickCount64(); int n = 60;
    for (;;)
    {
        if (w->go) return 1;
        if (ms != INFINITE && GetTickCount64() - t0 >= ms)
        {
            WAITER *f = cv_lock(v), **p = &f; while (*p && *p != w) p = &(*p)->next;
            if (*p) { *p = w->next; cv_unlock(v, f); SetLastError(ERROR_TIMEOUT); return 0; }
            cv_unlock(v, f); return 1;
        }
        rest(&n);
    }
}
static void cv_join(PCONDITION_VARIABLE v, WAITER* w) { w->next = 0; w->go = 0; WAITER *f = cv_lock(v), **p = &f; while (*p) p = &(*p)->next; *p = w; cv_unlock(v, f); }
EXP BOOL WINAPI SleepConditionVariableCS(PCONDITION_VARIABLE v, PCRITICAL_SECTION c, DWORD ms) { WAITER w; cv_join(v, &w); LeaveCriticalSection(c); BOOL r = cv_wait(v, &w, ms); DWORD e = GetLastError(); EnterCriticalSection(c); SetLastError(e); return r; }
EXP BOOL WINAPI SleepConditionVariableSRW(PCONDITION_VARIABLE v, PSRWLOCK l, DWORD ms, ULONG fl) { WAITER w; cv_join(v, &w); if (fl & 1) ReleaseSRWLockShared(l); else ReleaseSRWLockExclusive(l); BOOL r = cv_wait(v, &w, ms); DWORD e = GetLastError(); if (fl & 1) AcquireSRWLockShared(l); else AcquireSRWLockExclusive(l); SetLastError(e); return r; }
EXP void WINAPI WakeConditionVariable(PCONDITION_VARIABLE v) { WAITER* f = cv_lock(v); WAITER* n = f ? f->next : 0; if (f) _InterlockedExchange(&f->go, 1); cv_unlock(v, n); }
EXP void WINAPI WakeAllConditionVariable(PCONDITION_VARIABLE v) { WAITER* f = cv_lock(v); while (f) { WAITER* n = f->next; _InterlockedExchange(&f->go, 1); f = n; } cv_unlock(v, 0); }
/* 0 not begun, 1 at it, 2 done with the value in the upper bits */
EXP BOOL WINAPI InitOnceBeginInitialize(LPINIT_ONCE o, DWORD fl, PBOOL pending, LPVOID* ctx)
{
    int n = 0;
    for (;;)
    {
        LONG64 v = *(volatile LONG64*)&o->Ptr;
        if ((v & 3) == 2) { *pending = 0; if (ctx) *ctx = (LPVOID)(v & ~3ll); return 1; }
        if (fl & INIT_ONCE_CHECK_ONLY) { *pending = 1; SetLastError(ERROR_GEN_FAILURE); return 0; }
        if (fl & INIT_ONCE_ASYNC) { *pending = 1; return 1; }
        if (!v && !_InterlockedCompareExchange64((volatile LONG64*)&o->Ptr, 1, 0)) { *pending = 1; return 1; }
        rest(&n);
    }
}
EXP BOOL WINAPI InitOnceComplete(LPINIT_ONCE o, DWORD fl, LPVOID ctx) { if (fl & INIT_ONCE_ASYNC) return _InterlockedCompareExchange64((volatile LONG64*)&o->Ptr, (LONG64)ctx | 2, 0) == 0; _InterlockedExchange64((volatile LONG64*)&o->Ptr, fl & INIT_ONCE_INIT_FAILED ? 0 : (LONG64)ctx | 2); return 1; }
EXP BOOL WINAPI InitOnceExecuteOnce(PINIT_ONCE o, PINIT_ONCE_FN f, PVOID p, LPVOID* ctx) { BOOL pend; LPVOID c = 0; if (!InitOnceBeginInitialize(o, 0, &pend, ctx)) return 0; if (!pend) return 1; if (!f(o, p, &c)) { InitOnceComplete(o, INIT_ONCE_INIT_FAILED, 0); return 0; } InitOnceComplete(o, 0, c); if (ctx) *ctx = c; return 1; }

/* ============================================================ things of this file that programs hold a handle of */
enum { O_NONE, O_PORT, O_TIMER, O_QUEUE, O_STORE };
struct PACK { DWORD n, err; Q key; LPOVERLAPPED ov; PACK* next; };
struct OBJ { volatile long kind; volatile long refs; SRWLOCK l; PACK *first, *last; volatile long count; int closed; ULONGLONG due; int armed; DWORD period; } static g_obj[256];
#define OBASE 0x4A470000ull
static OBJ* obj(HANDLE h, int kind) { Q v = (Q)h - OBASE; return v < 256 && g_obj[v].kind == kind ? &g_obj[v] : 0; }
static HANDLE obj_new(int kind) { for (int i = 1; i < 256; ++i) if (!g_obj[i].kind && !_InterlockedCompareExchange(&g_obj[i].kind, 99, 0)) { OBJ* o = &g_obj[i]; o->refs = 1; o->first = o->last = 0; o->count = 0; o->closed = 0; o->armed = 0; o->l.Ptr = 0; _InterlockedExchange(&o->kind, kind); return (HANDLE)(OBASE + (Q)i); } SetLastError(ERROR_NOT_ENOUGH_MEMORY); return 0; }
static void sock_drop_port(HANDLE port);
EXP int WINAPI jg_closesocket(int s); static int is_sock(Q s);
EXP BOOL WINAPI CloseHandle(HANDLE h)
{
    Q v = (Q)h - OBASE;
    if (v >= 256 || !g_obj[v].kind) return K.Close(h);
    OBJ* o = &g_obj[v]; if (o->kind == O_PORT) { sock_drop_port(h); o->closed = 1; for (int i = 0; i < 40; ++i) Sleep(1); }        /* threads that wait see it */
    for (PACK* p = o->first; p; ) { PACK* n = p->next; free(p); p = n; } o->first = o->last = 0; _InterlockedExchange(&o->kind, 0); return 1;
}

/* ============================================================ threads */
struct SUSP { HANDLE h; volatile long held; }; static SUSP g_susp[64];
struct START { LPTHREAD_START_ROUTINE f; void* a; volatile long* gate; DWORD id; };
static void tls_callbacks(DWORD why)
{
    void* b; DWORD z; char n[64];
    for (DWORD i = 0; JgModule(i, &b, &z, n, 64); ++i)
    {
        if (!b) continue;
        BYTE* p = (BYTE*)b; DWORD nt = *(DWORD*)(p + 0x3C), rva = *(DWORD*)(p + nt + 0x88 + 9 * 8); if (!rva) continue;
        Q* t = (Q*)(p + rva); void (NTAPI** cb)(PVOID, DWORD, PVOID) = (void (NTAPI**)(PVOID, DWORD, PVOID))t[3];
        for (; cb && *cb; ++cb) (*cb)(b, why, 0);
    }
}
/* Every module has a number for its own variables of a thread; the kernel fills number 0, the program */
static struct { BYTE* from; Q raw, zero; } g_tl[40]; static int g_ntl = 1;
static void tls_number(void* b)
{
    BYTE* p = (BYTE*)b; DWORD nt = *(DWORD*)(p + 0x3C), rva = *(DWORD*)(p + nt + 0x88 + 9 * 8);
    if (!rva || g_ntl >= 40) return;
    Q* t = (Q*)(p + rva); g_tl[g_ntl].from = (BYTE*)t[0]; g_tl[g_ntl].raw = t[1] - t[0]; g_tl[g_ntl].zero = *(DWORD*)(t + 4); *(DWORD*)t[2] = (DWORD)g_ntl++;
}
static void tls_make() { void** a = (void**)__readgsqword(0x58); for (int i = 1; i < g_ntl; ++i) if (!a[i]) { BYTE* m = (BYTE*)calloc(1, g_tl[i].raw + g_tl[i].zero + 16); memcpy(m, g_tl[i].from, g_tl[i].raw); a[i] = m; } }
static void tls_free() { void** a = (void**)__readgsqword(0x58); for (int i = 1; i < g_ntl; ++i) { free(a[i]); a[i] = 0; } }
static DWORD WINAPI thread_main(LPVOID p)
{
    START s = *(START*)p; free(p); int n = 0; if (s.gate) while (*s.gate) rest(&n);
    tls_make(); tls_callbacks(DLL_THREAD_ATTACH);
    DWORD r = s.f(s.a);
    tls_callbacks(DLL_THREAD_DETACH); tls_free(); jg_thread_end();
    return r;
}
EXP HANDLE WINAPI CreateThread(LPSECURITY_ATTRIBUTES, SIZE_T stack, LPTHREAD_START_ROUTINE f, LPVOID a, DWORD fl, LPDWORD id)
{
    START* s = (START*)calloc(1, sizeof(START)); DWORD x; SUSP* u = 0; if (!s) return 0;
    s->f = f; s->a = a;
    if (fl & CREATE_SUSPENDED) { for (int i = 0; i < 64 && !u; ++i) if (!_InterlockedCompareExchange(&g_susp[i].held, 1, 0)) u = &g_susp[i]; if (!u) { free(s); return 0; } s->gate = &u->held; }
    HANDLE h = K.CreateThread(0, stack, thread_main, s, 0, id ? id : &x);
    if (!h) { free(s); if (u) u->held = 0; } else if (u) u->h = h;
    return h;
}
EXP DWORD WINAPI ResumeThread(HANDLE h) { for (int i = 0; i < 64; ++i) if (g_susp[i].held && g_susp[i].h == h) { g_susp[i].h = 0; _InterlockedExchange(&g_susp[i].held, 0); return 1; } return 0; }
EXP DWORD WINAPI SuspendThread(HANDLE) { return 0; }
EXP uintptr_t _beginthreadex(void*, unsigned stack, _beginthreadex_proc_type f, void* a, unsigned fl, unsigned* id) { HANDLE h = CreateThread(0, stack, (LPTHREAD_START_ROUTINE)f, a, fl, (LPDWORD)id); if (!h) errno = EAGAIN; return (uintptr_t)h; }
EXP void _endthreadex(unsigned c) { tls_callbacks(DLL_THREAD_DETACH); tls_free(); jg_thread_end(); ExitThread(c); }
EXP DWORD WINAPI GetThreadId(HANDLE h) { return h == GetCurrentThread() ? tid() : (DWORD)(Q)h; }

/* ============================================================ waiting */
static int timer_due(OBJ* o) { if (!o->armed || GetTickCount64() < o->due) return 0; if (o->period) o->due += o->period; else o->armed = 2; return 1; }
EXP DWORD WINAPI WaitForSingleObject(HANDLE h, DWORD ms)
{
    OBJ* t = obj(h, O_TIMER); if (!t) return K.Wait(h, ms);
    ULONGLONG s = GetTickCount64(); while (!timer_due(t)) { if (ms != INFINITE && GetTickCount64() - s >= ms) return WAIT_TIMEOUT; Sleep(1); } return 0;
}
EXP DWORD WINAPI WaitForSingleObjectEx(HANDLE h, DWORD ms, BOOL) { return WaitForSingleObject(h, ms); }
EXP DWORD WINAPI WaitForMultipleObjects(DWORD n, const HANDLE* h, BOOL all, DWORD ms)
{
    ULONGLONG s = GetTickCount64(); char got[64] = {0}; DWORD left = n;
    if (!n || n > 64) { SetLastError(ERROR_INVALID_PARAMETER); return WAIT_FAILED; }
    for (;;)
    {
        for (DWORD i = 0; i < n; ++i) { if (got[i]) continue; DWORD r = WaitForSingleObject(h[i], 0); if (r == WAIT_FAILED) return r; if (r == 0) { if (!all) return i; got[i] = 1; if (!--left) return 0; } }
        if (ms != INFINITE && GetTickCount64() - s >= ms) return WAIT_TIMEOUT;
        Sleep(1);
    }
}
EXP HANDLE WINAPI CreateWaitableTimerA(LPSECURITY_ATTRIBUTES, BOOL, LPCSTR) { return obj_new(O_TIMER); }
EXP HANDLE WINAPI CreateWaitableTimerW(LPSECURITY_ATTRIBUTES, BOOL, LPCWSTR) { return obj_new(O_TIMER); }
EXP BOOL WINAPI SetWaitableTimer(HANDLE h, const LARGE_INTEGER* t, LONG period, void*, void*, BOOL) { OBJ* o = obj(h, O_TIMER); if (!o) return 0; long long v = t->QuadPart; if (v > 0) { FILETIME f; GetSystemTimeAsFileTime(&f); v = (long long)((Q)f.dwHighDateTime << 32 | f.dwLowDateTime) - v; } o->due = GetTickCount64() + (v < 0 ? (Q)-v / 10000 : 0); o->period = (DWORD)period; o->armed = 1; return 1; }
EXP BOOL WINAPI CancelWaitableTimer(HANDLE h) { OBJ* o = obj(h, O_TIMER); if (o) o->armed = 0; return o != 0; }

/* ============================================================ a pool of threads for short jobs, and timers that use it */
struct JOB { void (*f)(void*, void*); void *a, *b; JOB* next; };
static SRWLOCK g_jl; static CONDITION_VARIABLE g_jc; static JOB *g_j1, *g_j2; static int g_jt, g_jidle, g_jn;
static DWORD WINAPI pool_main(LPVOID)
{
    for (;;)
    {
        AcquireSRWLockExclusive(&g_jl); ++g_jidle;
        while (!g_j1) if (!SleepConditionVariableSRW(&g_jc, &g_jl, 30000, 0) && !g_j1 && g_jt > 2) { --g_jidle; --g_jt; ReleaseSRWLockExclusive(&g_jl); return 0; }
        --g_jidle; JOB* j = g_j1; g_j1 = j->next; if (!g_j1) g_j2 = 0; --g_jn; ReleaseSRWLockExclusive(&g_jl);
        j->f(j->a, j->b); free(j);
    }
}
int jg_job(void (*f)(void*, void*), void* a, void* b)
{
    JOB* j = (JOB*)malloc(sizeof(JOB)); if (!j) return 0; j->f = f; j->a = a; j->b = b; j->next = 0;
    AcquireSRWLockExclusive(&g_jl); if (g_j2) g_j2->next = j; else g_j1 = j; g_j2 = j; ++g_jn; int more = g_jidle < g_jn && g_jt < 24; if (more) ++g_jt; ReleaseSRWLockExclusive(&g_jl);
    if (more) { HANDLE h = CreateThread(0, 0, pool_main, 0, 0, 0); if (h) K.Close(h); else { AcquireSRWLockExclusive(&g_jl); --g_jt; ReleaseSRWLockExclusive(&g_jl); } }
    WakeConditionVariable(&g_jc); return 1;
}
static void job_item(void* f, void* a) { ((LPTHREAD_START_ROUTINE)f)(a); }
EXP BOOL WINAPI QueueUserWorkItem(LPTHREAD_START_ROUTINE f, PVOID a, ULONG) { return jg_job(job_item, (void*)f, a); }
struct QT { void (CALLBACK* f)(PVOID, BOOLEAN); void* a; ULONGLONG due; DWORD period; HANDLE q; QT* next; volatile long busy; int dead; };
static QT* g_qt; static SRWLOCK g_ql; static int g_qrun;
static void qt_job(void* p, void*) { QT* t = (QT*)p; if (!t->dead) t->f(t->a, 1); _InterlockedDecrement(&t->busy); }
static DWORD WINAPI qt_main(LPVOID)
{
    for (;; Sleep(1))
    {
        ULONGLONG n = GetTickCount64(); AcquireSRWLockExclusive(&g_ql);
        for (QT** p = &g_qt; *p; ) { QT* t = *p; if (t->dead && !t->busy) { *p = t->next; free(t); continue; } if (!t->dead && t->due && n >= t->due) { if (t->period) { t->due += t->period; if (t->due < n) t->due = n + t->period; } else t->due = 0; _InterlockedIncrement(&t->busy); if (!jg_job(qt_job, t, 0)) _InterlockedDecrement(&t->busy); } p = &t->next; }
        ReleaseSRWLockExclusive(&g_ql);
    }
}
EXP HANDLE WINAPI CreateTimerQueue(void) { return obj_new(O_QUEUE); }
EXP BOOL WINAPI CreateTimerQueueTimer(PHANDLE out, HANDLE q, void (CALLBACK* f)(PVOID, BOOLEAN), PVOID a, DWORD due, DWORD period, ULONG)
{
    QT* t = (QT*)calloc(1, sizeof(QT)); if (!t) return 0; t->f = f; t->a = a; t->due = GetTickCount64() + due; t->period = period; t->q = q;
    AcquireSRWLockExclusive(&g_ql); t->next = g_qt; g_qt = t; int run = g_qrun; g_qrun = 1; ReleaseSRWLockExclusive(&g_ql);
    if (!run) { HANDLE h = CreateThread(0, 0, qt_main, 0, 0, 0); if (h) K.Close(h); }
    if (out) *out = (HANDLE)t;
    return 1;
}
EXP BOOL WINAPI DeleteTimerQueueTimer(HANDLE, HANDLE t, HANDLE done) { QT* q = (QT*)t; int n = 0; AcquireSRWLockExclusive(&g_ql); QT* x = g_qt; while (x && x != q) x = x->next; if (x) { if (done == INVALID_HANDLE_VALUE) _InterlockedIncrement(&q->busy); q->dead = 1; } ReleaseSRWLockExclusive(&g_ql); if (!x) return 0; if (done == INVALID_HANDLE_VALUE) { while (q->busy > 1) rest(&n); _InterlockedDecrement(&q->busy); } else if (done) SetEvent(done); return 1; }
EXP BOOL WINAPI ChangeTimerQueueTimer(HANDLE, HANDLE t, ULONG due, ULONG period) { ((QT*)t)->due = GetTickCount64() + due; ((QT*)t)->period = period; return 1; }
EXP BOOL WINAPI DeleteTimerQueueEx(HANDLE q, HANDLE) { AcquireSRWLockExclusive(&g_ql); for (QT* t = g_qt; t; t = t->next) if (t->q == q) t->dead = 1; ReleaseSRWLockExclusive(&g_ql); return CloseHandle(q); }
EXP BOOL WINAPI DeleteTimerQueue(HANDLE q) { return DeleteTimerQueueEx(q, 0); }
struct _TP_WORK { PTP_WORK_CALLBACK f; void* a; volatile long busy; int dead; };
static void tp_job(void* p, void*) { PTP_WORK w = (PTP_WORK)p; w->f(0, w->a, w); if (!_InterlockedDecrement(&w->busy) && w->dead) free(w); }
EXP PTP_WORK WINAPI CreateThreadpoolWork(PTP_WORK_CALLBACK f, PVOID a, PTP_CALLBACK_ENVIRON) { PTP_WORK w = (PTP_WORK)calloc(1, sizeof(*w)); if (w) { w->f = f; w->a = a; } return w; }
EXP void WINAPI SubmitThreadpoolWork(PTP_WORK w) { _InterlockedIncrement(&w->busy); jg_job(tp_job, w, 0); }
EXP void WINAPI WaitForThreadpoolWorkCallbacks(PTP_WORK w, BOOL) { int n = 0; while (w->busy) rest(&n); }
EXP void WINAPI CloseThreadpoolWork(PTP_WORK w) { _InterlockedIncrement(&w->busy); w->dead = 1; if (!_InterlockedDecrement(&w->busy)) free(w); }
static void simple_job(void* f, void* a) { ((PTP_SIMPLE_CALLBACK)f)(0, a); }
EXP BOOL WINAPI TrySubmitThreadpoolCallback(PTP_SIMPLE_CALLBACK f, PVOID a, PTP_CALLBACK_ENVIRON) { return jg_job(simple_job, (void*)f, a); }
EXP void WINAPI FreeLibraryWhenCallbackReturns(PTP_CALLBACK_INSTANCE, HMODULE) {}

/* ============================================================ completion ports */
static int port_post(HANDLE h, DWORD n, Q key, LPOVERLAPPED ov, DWORD err)
{
    OBJ* o = obj(h, O_PORT); PACK* p; if (!o || o->closed) { SetLastError(ERROR_INVALID_HANDLE); return 0; } p = (PACK*)malloc(sizeof(PACK)); if (!p) return 0;
    p->n = n; p->key = key; p->ov = ov; p->err = err; p->next = 0;
    AcquireSRWLockExclusive(&o->l); if (o->last) o->last->next = p; else o->first = p; o->last = p; ++o->count; ReleaseSRWLockExclusive(&o->l); return 1;
}
EXP BOOL WINAPI PostQueuedCompletionStatus(HANDLE h, DWORD n, ULONG_PTR key, LPOVERLAPPED ov) { return port_post(h, n, key, ov, 0); }
EXP BOOL WINAPI GetQueuedCompletionStatus(HANDLE h, LPDWORD n, PULONG_PTR key, LPOVERLAPPED* ov, DWORD ms)
{
    ULONGLONG t0 = GetTickCount64(); int spin = 0; *ov = 0; *n = 0;
    for (;;)
    {
        OBJ* o = obj(h, O_PORT); if (!o) { SetLastError(ERROR_INVALID_HANDLE); return 0; }
        if (o->closed) { SetLastError(ERROR_ABANDONED_WAIT_0); return 0; }
        if (o->count)
        {
            AcquireSRWLockExclusive(&o->l); PACK* p = o->first; if (p) { o->first = p->next; if (!o->first) o->last = 0; --o->count; } ReleaseSRWLockExclusive(&o->l);
            if (p) { DWORD e = p->err; *n = p->n; *key = p->key; *ov = p->ov; free(p); if (e) SetLastError(e); return e == 0; }
        }
        if (ms != INFINITE && GetTickCount64() - t0 >= ms) { SetLastError(WAIT_TIMEOUT); return 0; }
        rest(&spin);
    }
}

/* ============================================================ sockets: numbers of this file in front of those of the kernel, so that
 * a connection can move into a socket that the program made before (AcceptEx) */
struct BUFS { ULONG len; char* buf; };
struct SIN { short fam; WORD port; DWORD ip; char z[8]; };
enum { P_RECV, P_SEND, P_ACCEPT, P_RECVFROM, P_SENDTO, P_CONNECT };
struct PEND { int kind; LPOVERLAPPED ov; char* buf; DWORD len, done; int as; SIN* from; int* fromlen; SIN to; DWORD loc; PEND* next; char* own; BUFS b[8]; int nb; };
struct SOCK { volatile long used; int k; /* the kernel's number, 0 not made yet, -1 gone */ int type; int bound, nonblock, listening, connecting, connected; HANDLE port; Q key; SRWLOCK l; PEND *first; int err; DWORD rtmo, stmo; HANDLE ev; long mask, seen; };
#define NSOCK 4096
#define SBASE 0x100
static SOCK* g_sock; static HANDLE g_poll; static volatile long g_busy; static int g_top_sock;
EXP int WINAPI WSAGetLastError(void) { return (int)GetLastError(); }
EXP void WINAPI WSASetLastError(int e) { SetLastError((DWORD)e); }
extern "C" WORD WINAPI jg_htons(WORD v);
static int fail(DWORD e) { SetLastError(e); return -1; }
static SOCK* sk(Q s) { return s >= SBASE && s < SBASE + NSOCK && g_sock && g_sock[s - SBASE].used ? &g_sock[s - SBASE] : 0; }
static int is_sock(Q s) { return sk(s) != 0; }
static int sock_new(int k, int type)
{
    if (!g_sock) { static SRWLOCK l; AcquireSRWLockExclusive(&l); if (!g_sock) g_sock = (SOCK*)calloc(NSOCK, sizeof(SOCK)); ReleaseSRWLockExclusive(&l); if (!g_sock) return fail(WSAENOBUFS); }
    for (int i = 0; i < NSOCK; ++i) if (!g_sock[i].used && !_InterlockedCompareExchange(&g_sock[i].used, 1, 0))
    { SOCK* s = &g_sock[i]; memset((char*)s + sizeof(long), 0, sizeof(*s) - sizeof(long)); s->k = k; s->type = type; if (i >= g_top_sock) g_top_sock = i + 1; if (k > 0) { DWORD on = 1; K.ioctl(k, (int)0x8004667E, &on); } return SBASE + i; }
    return fail(WSAEMFILE);
}
/* The kernel's socket is made when it is first needed: servers keep hundreds of unused ones for AcceptEx */
static int own(SOCK* s)
{
    if (!s->k) { int k = K.socket(2, s->type, s->type == 2 ? 17 : 6); if (k <= 0) return 0; DWORD on = 1; K.ioctl(k, (int)0x8004667E, &on); if (_InterlockedCompareExchange((volatile long*)&s->k, k, 0)) K.closesocket(k); }
    return s->k > 0;
}
/* 1 there is something (or it ended), 0 not yet, below 0 broken */
static int can(SOCK* s, int write) { return s->k > 0 ? K.ready(s->k, write) : -1; }
static void finish(SOCK* s, PEND* p, DWORD n, DWORD err)
{
    p->ov->InternalHigh = n; p->ov->Internal = err ? 0xC0000001 : 0; if (p->own) free(p->own);
    HANDLE e = p->ov->hEvent; if (s->port && !((Q)e & 1)) port_post(s->port, n, s->key, p->ov, err); if (e) SetEvent((HANDLE)((Q)e & ~1ull)); free(p);
}
static int put_bufs(PEND* p, const char* d, DWORD n) { DWORD k = 0; for (int i = 0; i < p->nb && k < n; ++i) { DWORD c = p->b[i].len < n - k ? p->b[i].len : n - k; memcpy(p->b[i].buf, d + k, c); k += c; } return 0; }
/* One try at a job: 1 when it is over (and gone) */
static int try_one(SOCK* s, PEND* p)
{
    int r;
    switch (p->kind)
    {
        case P_RECV:
            r = can(s, 0); if (!r) return 0; if (r < 0) { finish(s, p, 0, WSAECONNRESET); return 1; }
            { DWORD done = 0; for (int i = 0; i < p->nb; ++i) { r = K.recv(s->k, p->b[i].buf, (int)p->b[i].len, 0); if (r <= 0) break; done += (DWORD)r; if ((DWORD)r < p->b[i].len) break; } if (!done && r < 0) finish(s, p, 0, WSAECONNRESET); else finish(s, p, done, 0); }
            return 1;
        case P_SEND: case P_SENDTO:
            if (p->kind == P_SENDTO) { r = !own(s) ? -1 : K.sendto(s->k, p->buf, (int)p->len, 0, &p->to, sizeof(SIN)); finish(s, p, r < 0 ? 0 : (DWORD)r, r < 0 ? WSAENOBUFS : 0); return 1; }
            { DWORD c = p->len - p->done; if (c > 65536) c = 65536; r = s->k > 0 ? c ? K.some(s->k, p->buf + p->done, (int)c) : 0 : -1; } if (r < 0) { finish(s, p, 0, WSAECONNRESET); return 1; }
            p->done += (DWORD)r; if (p->done < p->len) return 0; finish(s, p, p->done, 0); return 1;
        case P_RECVFROM:
            r = can(s, 0); if (r <= 0) return 0;
            { char* t = (char*)malloc(65536); SIN f; int fl = sizeof(f); memset(&f, 0, sizeof(f)); r = K.recvfrom(s->k, t, 65535, 0, &f, &fl); if (r > 0 || (r == 0 && f.port)) { put_bufs(p, t, (DWORD)r); if (p->from) *p->from = f; if (p->fromlen) *p->fromlen = sizeof(SIN); finish(s, p, (DWORD)r, 0); free(t); return 1; } free(t); }
            return 0;
        case P_ACCEPT:
            r = can(s, 0); if (!r) return 0; if (r < 0) { finish(s, p, 0, ERROR_OPERATION_ABORTED); return 1; }
            {
                SIN a; int al = sizeof(a); memset(&a, 0, sizeof(a)); r = K.accept(s->k, &a, &al); if (r <= 0) return 0;
                SOCK* n = sk((Q)p->as); if (!n) { K.closesocket(r); finish(s, p, 0, ERROR_OPERATION_ABORTED); return 1; }
                if (n->k > 0) K.closesocket(n->k);
                n->k = r; n->connected = 1; DWORD on = 1; K.ioctl(r, (int)0x8004667E, &on);
                SIN l; memset(&l, 0, sizeof(l)); K.name(r, 0, &l); memcpy(p->buf, &l, sizeof(l)); memcpy(p->buf + p->loc, &a, sizeof(a)); finish(s, p, 0, 0);
            }
            return 1;
        case P_CONNECT:
            r = can(s, 1); if (!r) return 0; if (r > 0 && K.name(s->k, 2, 0) == 1) { s->connected = 1; finish(s, p, 0, 0); } else finish(s, p, 0, ERROR_SEM_TIMEOUT); return 1;
    }
    return 1;
}
static int same_way(int a, int b) { int x = a == P_SEND || a == P_SENDTO || a == P_CONNECT, y = b == P_SEND || b == P_SENDTO || b == P_CONNECT; return x == y; }
static void signals(SOCK* s) { if (!s->ev) return; long n = 0; int r = can(s, 0); if (r) n |= s->listening ? 8 : r < 0 ? 32 : 1; n &= s->mask; if (n & ~s->seen) SetEvent(s->ev); s->seen = n; }
static DWORD WINAPI poll_main(LPVOID)
{
    int idle = 0;
    for (;;)
    {
        int did = 0;
        for (int i = 0; i < g_top_sock; ++i)
        {
            SOCK* s = &g_sock[i]; if (!s->used) continue;
            if (s->ev) signals(s);
            if (!s->first) continue;
            AcquireSRWLockExclusive(&s->l);
            int stuckIn = 0, stuckOut = 0;
            for (PEND** p = &s->first; *p; ) { PEND* c = *p; int out = same_way(c->kind, P_SEND); if (out ? stuckOut : stuckIn) { p = &c->next; continue; } PEND* n = c->next; if (try_one(s, c)) { *p = n; did = 1; _InterlockedDecrement(&g_busy); } else { if (out) stuckOut = 1; else stuckIn = 1; p = &c->next; } }
            ReleaseSRWLockExclusive(&s->l);
        }
        if (did) idle = 0; else { ++idle; Sleep(idle < 50 ? 0 : 1); }
    }
}
static void poller() { static volatile long once; if (!_InterlockedCompareExchange(&once, 1, 0)) g_poll = CreateThread(0, 0, poll_main, 0, 0, 0); }
static int submit(SOCK* s, PEND* p)            /* 0 done at once, else -1 and "pending" */
{
    poller(); p->ov->Internal = 0x103; p->ov->InternalHigh = 0; p->next = 0;
    AcquireSRWLockExclusive(&s->l);
    int first = 1; for (PEND* q = s->first; q; q = q->next) if (same_way(q->kind, p->kind)) first = 0;
    if (first && try_one(s, p)) { ReleaseSRWLockExclusive(&s->l); return 0; }
    PEND** e = &s->first; while (*e) e = &(*e)->next; *e = p; _InterlockedIncrement(&g_busy);
    ReleaseSRWLockExclusive(&s->l); SetLastError(ERROR_IO_PENDING); return -1;
}
static void cancel(SOCK* s, LPOVERLAPPED one, DWORD err) { AcquireSRWLockExclusive(&s->l); for (PEND** p = &s->first; *p; ) { PEND* c = *p; if (one && c->ov != one) { p = &c->next; continue; } *p = c->next; finish(s, c, 0, err); _InterlockedDecrement(&g_busy); } ReleaseSRWLockExclusive(&s->l); }
static void sock_drop_port(HANDLE port) { for (int i = 0; g_sock && i < g_top_sock; ++i) if (g_sock[i].port == port) g_sock[i].port = 0; }
EXP HANDLE WINAPI CreateIoCompletionPort(HANDLE f, HANDLE port, ULONG_PTR key, DWORD) { if (!port) port = obj_new(O_PORT); if (f != INVALID_HANDLE_VALUE) { SOCK* s = sk((Q)f); if (!s) { SetLastError(ERROR_INVALID_HANDLE); return 0; } if (s->port && s->port != port) { SetLastError(ERROR_INVALID_PARAMETER); return 0; } s->port = port; s->key = key; } return port; }
EXP BOOL WINAPI CancelIoEx(HANDLE f, LPOVERLAPPED ov) { SOCK* s = sk((Q)f); if (!s || !s->first) { SetLastError(ERROR_NOT_FOUND); return 0; } cancel(s, ov, ERROR_OPERATION_ABORTED); return 1; }
EXP BOOL WINAPI CancelIo(HANDLE f) { CancelIoEx(f, 0); return 1; }
EXP BOOL WINAPI GetOverlappedResult(HANDLE, LPOVERLAPPED ov, LPDWORD n, BOOL wait) { int k = 0; while (ov->Internal == 0x103) { if (!wait) { SetLastError(ERROR_IO_INCOMPLETE); return 0; } rest(&k); } *n = (DWORD)ov->InternalHigh; if (ov->Internal) { SetLastError(WSAECONNRESET); return 0; } return 1; }
EXP BOOL WINAPI WSAGetOverlappedResult(Q s, LPOVERLAPPED ov, LPDWORD n, BOOL w, LPDWORD fl) { if (fl) *fl = 0; return GetOverlappedResult((HANDLE)s, ov, n, w); }
/* Programs that did not ask for "do not wait" wait here */
static int until(SOCK* s, int write, DWORD ms) { ULONGLONG t0 = GetTickCount64(); int n = 0, k = s->k; for (;;) { int r = can(s, write); if (r) return r; if (!s->used || s->k != k) return -1; if (ms && GetTickCount64() - t0 >= ms) return -2; rest(&n); } }

EXP int WINAPI WSAStartup(WORD, void* d) { if (d) { memset(d, 0, 408); ((WORD*)d)[0] = ((WORD*)d)[1] = 0x202; } return 0; } EXP int WINAPI WSACleanup(void) { return 0; }
extern "C" {
Q WINAPI jg_socket(int af, int type, int proto) { if (af == 0) af = 2; if (af != 2) return (Q)(long long)fail(WSAEAFNOSUPPORT); (void)proto; if (type != 1 && type != 2) return (Q)(long long)fail(WSAEAFNOSUPPORT); return (Q)(long long)sock_new(0, type); }
Q WINAPI WSASocketW(int af, int t, int p, void*, unsigned, DWORD) { return jg_socket(af, t, p); } Q WINAPI WSASocketA(int af, int t, int p, void*, unsigned, DWORD) { return jg_socket(af, t, p); }
int WINAPI jg_closesocket(int h) { SOCK* s = sk((Q)h); if (!s) return fail(WSAENOTSOCK); int k = s->k; s->k = -1; cancel(s, 0, ERROR_OPERATION_ABORTED); if (k > 0) K.closesocket(k); s->port = 0; s->ev = 0; _InterlockedExchange(&s->used, 0); return 0; }
int WINAPI jg_shutdown(int h, int how) { SOCK* s = sk((Q)h); if (!s) return fail(WSAENOTSOCK); if (how == 0) return 0; int k = s->k; if (how == 2 && s->connected) { s->k = -1; if (k > 0) K.closesocket(k); s->connected = 0; } return 0; }
int WINAPI jg_bind(int h, void* a, int n) { SOCK* s = sk((Q)h); if (!s) return fail(WSAENOTSOCK); if (s->type == 1 && !((SIN*)a)->port) return 0; /* any port: connect or listen picks one */ if (!own(s)) return fail(WSAENOBUFS); s->bound = 1; return K.bind(s->k, a, n) < 0 ? fail(WSAEADDRINUSE) : 0; }
int WINAPI jg_listen(int h, int n) { SOCK* s = sk((Q)h); if (!s) return fail(WSAENOTSOCK); if (!own(s)) return fail(WSAENOBUFS); if (!s->bound) { static WORD p = 50000; SIN a; memset(&a, 0, sizeof(a)); *(WORD*)&a = 2; for (int i = 0; i < 200; ++i) { a.port = jg_htons(++p); if (K.bind(s->k, &a, sizeof(a)) >= 0) break; } } if (K.listen(s->k, n) < 0) return fail(WSAEINVAL); s->listening = 1; return 0; }
int WINAPI jg_connect(int h, void* a, int n)
{
    SOCK* s = sk((Q)h); if (!s) return fail(WSAENOTSOCK); if (s->connected) return fail(WSAEISCONN); if (s->connecting) return fail(WSAEALREADY);
    if (!own(s)) return fail(WSAENOBUFS); if (K.connect(s->k, a, n) < 0) return fail(WSAECONNREFUSED);
    if (s->type == 2) { s->connected = 1; return 0; } s->connecting = 1;
    if (s->nonblock) return fail(WSAEWOULDBLOCK);
    ULONGLONG t0 = GetTickCount64(); int c = 0; for (;;) { int r = K.name(s->k, 2, 0); if (r == 1) break; if (r < 0 || GetTickCount64() - t0 > 21000) { s->connecting = 0; return fail(r < 0 ? WSAECONNREFUSED : WSAETIMEDOUT); } rest(&c); }
    s->connecting = 0; s->connected = 1; return 0;
}
int WINAPI WSAConnect(int h, void* a, int n, void*, void*, void*, void*) { return jg_connect(h, a, n); }
Q WINAPI jg_accept(int h, void* a, int* n) { SOCK* s = sk((Q)h); if (!s) return (Q)(long long)fail(WSAENOTSOCK); int r; for (;;) { r = s->nonblock ? can(s, 0) : until(s, 0, 0); if (!r) return (Q)(long long)fail(WSAEWOULDBLOCK); if (r < 0) return (Q)(long long)fail(WSAEINTR); r = K.accept(s->k, a, n); if (r > 0) break; if (s->nonblock) return (Q)(long long)fail(WSAEWOULDBLOCK); } int x = sock_new(r, 1); if (x < 0) { K.closesocket(r); return (Q)(long long)-1; } sk((Q)x)->connected = 1; return (Q)x; }
int WINAPI jg_recv(int h, char* d, int n, int fl) { SOCK* s = sk((Q)h); if (!s) return fail(WSAENOTSOCK); int r = s->nonblock ? can(s, 0) : until(s, 0, s->rtmo); if (r == -2) return fail(WSAETIMEDOUT); if (r < 0) return fail(s->type == 1 && !s->connected ? WSAENOTCONN : WSAECONNRESET); if (!r) return fail(WSAEWOULDBLOCK); (void)fl; r = K.recv(s->k, d, n, 0); return r < 0 ? fail(WSAECONNRESET) : r; }
int WINAPI jg_send(int h, const char* d, int n, int) { SOCK* s = sk((Q)h); if (!s) return fail(WSAENOTSOCK); if (n <= 0) return 0; if (s->connecting && K.name(s->k, 2, 0) == 1) { s->connecting = 0; s->connected = 1; } if (s->type == 1 && !s->connected) return fail(WSAENOTCONN); int k = 0, w = 0; ULONGLONG t0 = GetTickCount64(); for (;;) { int r = s->k > 0 ? K.some(s->k, d + k, n - k) : -1; if (r < 0) return k ? k : fail(WSAECONNRESET); k += r; if (k == n) return k; if (s->nonblock) return k ? k : fail(WSAEWOULDBLOCK); if (r) { w = 0; t0 = GetTickCount64(); } else { if (s->stmo && GetTickCount64() - t0 >= s->stmo) return k ? k : fail(WSAETIMEDOUT); rest(&w); } } }
int WINAPI jg_sendto(int h, const char* d, int n, int fl, void* a, int al) { SOCK* s = sk((Q)h); if (!s) return fail(WSAENOTSOCK); if (!a || s->type == 1) return jg_send(h, d, n, fl); if (!own(s)) return fail(WSAENOBUFS); int r = K.sendto(s->k, d, n, 0, a, al); return r < 0 ? fail(WSAENOBUFS) : r; }
int WINAPI jg_recvfrom(int h, char* d, int n, int fl, void* a, int* al) { SOCK* s = sk((Q)h); if (!s) return fail(WSAENOTSOCK); if (s->type == 1) return jg_recv(h, d, n, fl); int r = s->nonblock ? can(s, 0) : until(s, 0, s->rtmo); if (r == -2) return fail(WSAETIMEDOUT); if (r <= 0) return fail(WSAEWOULDBLOCK); r = K.recvfrom(s->k, d, n, 0, a, al); return r < 0 ? fail(WSAEWOULDBLOCK) : r; }
static PEND* pend(int kind, LPOVERLAPPED ov, BUFS* b, DWORD nb) { PEND* p = (PEND*)calloc(1, sizeof(PEND)); if (!p) return 0; p->kind = kind; p->ov = ov; for (DWORD i = 0; i < nb && i < 8; ++i) p->b[p->nb++] = b[i]; return p; }
static char* joined(BUFS* b, DWORD nb, DWORD* n) { DWORD t = 0; for (DWORD i = 0; i < nb; ++i) t += b[i].len; char* d = (char*)malloc(t + 1); DWORD k = 0; if (d) for (DWORD i = 0; i < nb; ++i) { memcpy(d + k, b[i].buf, b[i].len); k += b[i].len; } *n = t; return d; }
int WINAPI WSARecv(int h, BUFS* b, DWORD nb, LPDWORD got, LPDWORD fl, LPOVERLAPPED ov, void*) { SOCK* s = sk((Q)h); if (!s) return fail(WSAENOTSOCK); if (fl) *fl = 0; if (!ov) { int r = jg_recv(h, b[0].buf, (int)b[0].len, 0); if (r < 0) return r; if (got) *got = (DWORD)r; return 0; } PEND* p = pend(P_RECV, ov, b, nb); if (!p) return fail(WSAENOBUFS); int r = submit(s, p); if (got) *got = r ? 0 : (DWORD)ov->InternalHigh; return r; }
int WINAPI WSASend(int h, BUFS* b, DWORD nb, LPDWORD sent, DWORD, LPOVERLAPPED ov, void*) { SOCK* s = sk((Q)h); if (!s) return fail(WSAENOTSOCK); DWORD n; char* d = joined(b, nb, &n); if (!d) return fail(WSAENOBUFS); if (!ov) { DWORD k = 0; while (k < n) { int r = jg_send(h, d + k, (int)(n - k), 0); if (r < 0) { if (k) break; DWORD e = GetLastError(); free(d); return fail(e); } k += (DWORD)r; } free(d); if (sent) *sent = k; return 0; } if (!s->connected && s->type == 1) { free(d); return fail(WSAENOTCONN); } PEND* p = pend(P_SEND, ov, 0, 0); if (!p) { free(d); return fail(WSAENOBUFS); } p->buf = p->own = d; p->len = n; int r = submit(s, p); if (sent) *sent = r ? 0 : n; return r; }
int WINAPI WSARecvFrom(int h, BUFS* b, DWORD nb, LPDWORD got, LPDWORD fl, void* a, int* al, LPOVERLAPPED ov, void*) { SOCK* s = sk((Q)h); if (!s) return fail(WSAENOTSOCK); if (fl) *fl = 0; if (!ov) { int r = jg_recvfrom(h, b[0].buf, (int)b[0].len, 0, a, al); if (r < 0) return r; if (got) *got = (DWORD)r; return 0; } PEND* p = pend(P_RECVFROM, ov, b, nb); if (!p) return fail(WSAENOBUFS); p->from = (SIN*)a; p->fromlen = al; int r = submit(s, p); if (got) *got = r ? 0 : (DWORD)ov->InternalHigh; return r; }
int WINAPI WSASendTo(int h, BUFS* b, DWORD nb, LPDWORD sent, DWORD, const void* a, int al, LPOVERLAPPED ov, void*) { SOCK* s = sk((Q)h); if (!s) return fail(WSAENOTSOCK); DWORD n; char* d = joined(b, nb, &n); if (!d) return fail(WSAENOBUFS); if (!ov) { int r = jg_sendto(h, d, (int)n, 0, (void*)a, al); free(d); if (r < 0) return r; if (sent) *sent = (DWORD)r; return 0; } PEND* p = pend(P_SENDTO, ov, 0, 0); if (!p) { free(d); return fail(WSAENOBUFS); } p->buf = p->own = d; p->len = n; if (a) p->to = *(const SIN*)a; int r = submit(s, p); if (sent) *sent = r ? 0 : n; return r; }
BOOL WINAPI AcceptEx(int l, int a, PVOID buf, DWORD, DWORD loc, DWORD, LPDWORD got, LPOVERLAPPED ov) { SOCK* s = sk((Q)l); if (!s || !sk((Q)a)) { SetLastError(WSAENOTSOCK); return 0; } if (!s->listening) { SetLastError(WSAEINVAL); return 0; } PEND* p = pend(P_ACCEPT, ov, 0, 0); if (!p) return 0; p->as = a; p->buf = (char*)buf; p->loc = loc; int r = submit(s, p); if (got) *got = 0; return r == 0; }
void WINAPI GetAcceptExSockaddrs(PVOID b, DWORD, DWORD loc, DWORD, void** l, int* ll, void** r, int* rl) { *l = b; *ll = sizeof(SIN); *r = (char*)b + loc; *rl = sizeof(SIN); }
BOOL WINAPI ConnectEx(int h, void* a, int n, PVOID, DWORD, LPDWORD, LPOVERLAPPED ov) { SOCK* s = sk((Q)h); if (!s) { SetLastError(WSAENOTSOCK); return 0; } if (!own(s) || K.connect(s->k, a, n) < 0) { SetLastError(WSAECONNREFUSED); return 0; } PEND* p = pend(P_CONNECT, ov, 0, 0); return submit(s, p) == 0; }
BOOL WINAPI DisconnectEx(int h, LPOVERLAPPED ov, DWORD, DWORD) { SOCK* s = sk((Q)h); if (!s) { SetLastError(WSAENOTSOCK); return 0; } jg_shutdown(h, 2); if (s->k < 0) s->k = 0; s->bound = 0; if (ov) { PEND* p = pend(P_CONNECT, ov, 0, 0); finish(s, p, 0, 0); } return 1; }
int WINAPI WSAIoctl(int h, DWORD code, LPVOID in, DWORD, LPVOID out, DWORD, LPDWORD n, LPOVERLAPPED, void*)
{
    if (!sk((Q)h)) return fail(WSAENOTSOCK); if (n) *n = 0;
    if (code != 0xC8000006) return 0;
    DWORD g = *(DWORD*)in; void* f = g == 0xb5367df1 ? (void*)AcceptEx : g == 0xb5367df2 ? (void*)GetAcceptExSockaddrs : g == 0x25a207b9 ? (void*)ConnectEx : g == 0x7fda2e11 ? (void*)DisconnectEx : 0;
    if (!f) return fail(WSAEINVAL); *(void**)out = f; if (n) *n = 8; return 0;
}
int WINAPI jg_ioctlsocket(int h, long c, DWORD* a) { SOCK* s = sk((Q)h); if (!s) return fail(WSAENOTSOCK); if ((DWORD)c == 0x8004667E) s->nonblock = *a != 0; else if ((DWORD)c == 0x4004667F) *a = can(s, 0) > 0 ? 1 : 0; return 0; }
int WINAPI jg_setsockopt(int h, int lv, int o, const char* v, int n) { SOCK* s = sk((Q)h); if (!s) return fail(WSAENOTSOCK); if (lv == 0xFFFF && n >= 4) { if (o == 0x1006) s->rtmo = *(DWORD*)v; if (o == 0x1005) s->stmo = *(DWORD*)v; } return 0; }
int WINAPI jg_getsockopt(int h, int lv, int o, char* v, int* n) { SOCK* s = sk((Q)h); if (!s) return fail(WSAENOTSOCK); if (!v || !n || *n < 4) return fail(WSAEFAULT); int r = 0; if (lv == 0xFFFF) { if (o == 0x1007 && s->connecting) { int c = K.name(s->k, 2, 0); if (c == 1) { s->connecting = 0; s->connected = 1; } else if (c < 0) { s->connecting = 0; r = WSAECONNREFUSED; } } if (o == 0x1008) r = s->type; if (o == 0x1001 || o == 0x1002) r = 65536; if (o == 0x1006) r = (int)s->rtmo; if (o == 0x1005) r = (int)s->stmo; if (o == 2) r = s->listening; } *(int*)v = r; *n = 4; return 0; }
int WINAPI jg_getsockname(int h, void* a, int* n) { SOCK* s = sk((Q)h); if (!s) return fail(WSAENOTSOCK); if (*n < 16) return fail(WSAEFAULT); *n = 16; if (!s->k) { memset(a, 0, 16); *(WORD*)a = 2; return 0; } return K.name(s->k, 0, a) < 0 ? fail(WSAEINVAL) : 0; }
int WINAPI jg_getpeername(int h, void* a, int* n) { SOCK* s = sk((Q)h); if (!s) return fail(WSAENOTSOCK); if (!s->connected) return fail(WSAENOTCONN); if (*n < 16) return fail(WSAEFAULT); *n = 16; return K.name(s->k, 1, a) < 0 ? fail(WSAENOTCONN) : 0; }
struct FDS { unsigned n; Q s[64]; }; struct TV { long s, us; };
int WINAPI jg_select(int, FDS* r, FDS* w, FDS* e, const TV* t)
{
    ULONGLONG t0 = GetTickCount64(); DWORD ms = t ? (DWORD)t->s * 1000 + (DWORD)(t->us + 999) / 1000 : INFINITE; int spin = 60;
    for (;;)
    {
        FDS a, b, c; a.n = b.n = c.n = 0;
        for (unsigned i = 0; r && i < r->n; ++i) { SOCK* s = sk(r->s[i]); if (!s) return fail(WSAENOTSOCK); if (can(s, 0)) a.s[a.n++] = r->s[i]; }
        for (unsigned i = 0; w && i < w->n; ++i) { SOCK* s = sk(w->s[i]); if (!s) return fail(WSAENOTSOCK); if (s->connecting) { int k = K.name(s->k, 2, 0); if (k == 1) { b.s[b.n++] = w->s[i]; s->connected = 1; s->connecting = 0; } } else if (can(s, 1) > 0) b.s[b.n++] = w->s[i]; }
        for (unsigned i = 0; e && i < e->n; ++i) { SOCK* s = sk(e->s[i]); if (s && s->connecting && K.name(s->k, 2, 0) < 0) c.s[c.n++] = e->s[i]; }
        if (a.n + b.n + c.n || (ms != INFINITE && GetTickCount64() - t0 >= ms)) { if (r) *r = a; if (w) *w = b; if (e) *e = c; return (int)(a.n + b.n + c.n); }
        rest(&spin);
    }
}
int WINAPI __WSAFDIsSet(Q s, FDS* f) { for (unsigned i = 0; i < f->n; ++i) if (f->s[i] == s) return 1; return 0; }
int WINAPI WSAEventSelect(int h, HANDLE e, long m) { SOCK* s = sk((Q)h); if (!s) return fail(WSAENOTSOCK); s->nonblock = 1; s->mask = m; s->seen = 0; s->ev = m ? e : 0; poller(); return 0; }
struct WNE { long ev; int err[10]; }; int WINAPI WSAEnumNetworkEvents(int h, HANDLE e, WNE* n) { SOCK* s = sk((Q)h); if (!s) return fail(WSAENOTSOCK); if (e) ResetEvent(e); memset(n, 0, sizeof(*n)); int r = can(s, 0); if (r) n->ev = (s->listening ? 8 : r < 0 ? 32 : 1) & s->mask; s->seen = 0; return 0; }
HANDLE WINAPI WSACreateEvent(void) { return CreateEventA(0, 1, 0, 0); } BOOL WINAPI WSACloseEvent(HANDLE h) { return CloseHandle(h); } BOOL WINAPI WSASetEvent(HANDLE h) { return SetEvent(h); } BOOL WINAPI WSAResetEvent(HANDLE h) { return ResetEvent(h); } DWORD WINAPI WSAWaitForMultipleEvents(DWORD n, const HANDLE* h, BOOL a, DWORD ms, BOOL) { return WaitForMultipleObjects(n, h, a, ms); }
WORD WINAPI jg_htons(WORD v) { return (WORD)(v << 8 | v >> 8); } DWORD WINAPI jg_htonl(DWORD v) { return _byteswap_ulong(v); }
char* WINAPI jg_inet_ntoa(DWORD a) { static char b[8][20]; static volatile long k; char* d = b[_InterlockedIncrement(&k) & 7]; BYTE* p = (BYTE*)&a; sprintf(d, "%u.%u.%u.%u", p[0], p[1], p[2], p[3]); return d; }
const wchar_t* WINAPI InetNtopW(int, const void* a, wchar_t* d, size_t n) { BYTE* p = (BYTE*)a; swprintf_s(d, n, L"%u.%u.%u.%u", p[0], p[1], p[2], p[3]); return d; }
int WINAPI getnameinfo(const SIN* a, int, char* h, DWORD hn, char* s, DWORD sn, int) { if (h && hn) { char b[20]; BYTE* p = (BYTE*)&a->ip; sprintf(b, "%u.%u.%u.%u", p[0], p[1], p[2], p[3]); if (strlen(b) >= hn) return 122; strcpy(h, b); } if (s && sn) { char b[8]; sprintf(b, "%u", jg_htons(a->port)); if (strlen(b) >= sn) return 122; strcpy(s, b); } return 0; }
}

/* ============================================================ .ini files */
static char* ini_value(const char* sec, const char* key, const char* file, char* line, int cap)
{
    char path[520]; FILE* f; int in = 0; size_t sl = strlen(sec), kl = strlen(key); if (file[0] == '.' && (file[1] == '/' || file[1] == '\\')) file += 2; strcpy_s(path, 520, file);
    if (!(f = fopen(path, "r"))) return 0;
    while (fgets(line, cap, f))
    {
        char* p = line; if ((BYTE)p[0] == 0xEF && (BYTE)p[1] == 0xBB) p += 3; while (isspace((BYTE)*p)) ++p;
        if (*p == '[') { in = !_strnicmp(p + 1, sec, sl) && p[sl + 1] == ']'; continue; }
        if (!in || _strnicmp(p, key, kl)) continue;
        p += kl; while (*p == ' ' || *p == '\t') ++p; if (*p != '=') continue; ++p; while (*p == ' ' || *p == '\t') ++p;
        char* e = p + strlen(p); while (e > p && isspace((BYTE)e[-1])) --e; *e = 0; if (e - p >= 2 && (*p == '"' || *p == '\'') && e[-1] == *p) { e[-1] = 0; ++p; }
        fclose(f); return p;
    }
    fclose(f); return 0;
}
EXP DWORD WINAPI GetPrivateProfileStringA(LPCSTR s, LPCSTR k, LPCSTR d, LPSTR out, DWORD n, LPCSTR f) { char l[1024]; if (!out || !n) return 0; const char* v = s && k && f ? ini_value(s, k, f, l, 1024) : 0; if (!v) v = d ? d : ""; strncpy_s(out, n, v, _TRUNCATE); return (DWORD)strlen(out); }
EXP UINT WINAPI GetPrivateProfileIntA(LPCSTR s, LPCSTR k, INT d, LPCSTR f) { char l[1024]; const char* v = ini_value(s, k, f, l, 1024); return v ? (UINT)strtol(v, 0, 0) : (UINT)d; }

/* ============================================================ check sums (bcrypt): MD5, SHA-1, SHA-256, with or without a key */
struct HASH { int kind; DWORD h[8]; BYTE b[64]; Q n; BYTE key[64]; int keyed; };
static DWORD rol(DWORD x, int n) { return _rotl(x, n); }
static void block(HASH* s, const BYTE* p)
{
    DWORD w[80], *h = s->h, a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f, k, t;
    if (s->kind == 0)
    {
        static DWORD T[64]; static const BYTE R[] = {7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21};
        if (!T[63]) { static const DWORD V[64] = {0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391}; memcpy(T, V, sizeof(T)); }
        for (int i = 0; i < 64; ++i) { int g; if (i < 16) { f = (b & c) | (~b & d); g = i; } else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) & 15; } else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) & 15; } else { f = c ^ (b | ~d); g = 7 * i & 15; } t = d; d = c; c = b; b += rol(a + f + T[i] + ((const DWORD*)p)[g], R[i / 16 * 4 + (i & 3)]); a = t; }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; return;
    }
    for (int i = 0; i < 16; ++i) w[i] = _byteswap_ulong(((const DWORD*)p)[i]);
    if (s->kind == 1)
    {
        for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        for (int i = 0; i < 80; ++i) { if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; } else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; } else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; } else { f = b ^ c ^ d; k = 0xCA62C1D6; } t = rol(a, 5) + f + e + k + w[i]; e = d; d = c; c = rol(b, 30); b = a; a = t; }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; return;
    }
    static const DWORD X[64] = {0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    #define RR(x, n) _rotr(x, n)
    for (int i = 16; i < 64; ++i) w[i] = (RR(w[i - 2], 17) ^ RR(w[i - 2], 19) ^ w[i - 2] >> 10) + w[i - 7] + (RR(w[i - 15], 7) ^ RR(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 16];
    DWORD v[8]; memcpy(v, h, 32); for (int i = 0; i < 64; ++i) { DWORD t1 = v[7] + (RR(v[4], 6) ^ RR(v[4], 11) ^ RR(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + X[i] + w[i], t2 = (RR(v[0], 2) ^ RR(v[0], 13) ^ RR(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2])); for (int j = 7; j; --j) v[j] = v[j - 1]; v[4] += t1; v[0] = t1 + t2; } for (int i = 0; i < 8; ++i) h[i] += v[i];
}
static void h_start(HASH* s) { static const DWORD A[] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0}, B[] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19}; s->n = 0; memcpy(s->h, s->kind == 2 ? B : A, s->kind == 2 ? 32 : 20); }
static void h_add(HASH* s, const BYTE* p, size_t n) { while (n) { size_t at = (size_t)(s->n & 63), c = 64 - at < n ? 64 - at : n; memcpy(s->b + at, p, c); s->n += c; p += c; n -= c; if (!(s->n & 63)) block(s, s->b); } }
static int h_end(HASH* s, BYTE* out) { Q bits = s->n * 8; BYTE x = 0x80, z = 0, l[8]; h_add(s, &x, 1); while ((s->n & 63) != 56) h_add(s, &z, 1); for (int i = 0; i < 8; ++i) l[i] = (BYTE)(bits >> (s->kind ? 56 - i * 8 : i * 8)); h_add(s, l, 8); int n = s->kind == 0 ? 4 : s->kind == 1 ? 5 : 8; for (int i = 0; i < n; ++i) ((DWORD*)out)[i] = s->kind ? _byteswap_ulong(s->h[i]) : s->h[i]; return n * 4; }
#define ALG(k, m) ((void*)(Q)(0x4A480000 + (k) + (m) * 16))
EXP LONG WINAPI BCryptOpenAlgorithmProvider(void** a, LPCWSTR id, LPCWSTR, ULONG fl) { int k = !wcscmp(id, L"MD5") ? 0 : !wcscmp(id, L"SHA1") ? 1 : !wcscmp(id, L"SHA256") ? 2 : !wcscmp(id, L"RNG") ? 3 : -1; if (k < 0) return (LONG)0xC0000225; *a = ALG(k, fl & 8 ? 1 : 0); return 0; }
EXP LONG WINAPI BCryptCloseAlgorithmProvider(void*, ULONG) { return 0; }
EXP LONG WINAPI BCryptGetProperty(void* a, LPCWSTR p, UCHAR* out, ULONG, ULONG* n, ULONG) { int k = (int)(Q)a & 15; *n = 4; if (!wcscmp(p, L"ObjectLength")) *(ULONG*)out = sizeof(HASH) + 16; else if (!wcscmp(p, L"HashDigestLength")) *(ULONG*)out = k == 0 ? 16 : k == 1 ? 20 : 32; else if (!wcscmp(p, L"HashBlockLength")) *(ULONG*)out = 64; else return (LONG)0xC00000BB; return 0; }
EXP LONG WINAPI BCryptCreateHash(void* a, void** h, UCHAR*, ULONG, UCHAR* key, ULONG kn, ULONG) { HASH* s = (HASH*)calloc(1, sizeof(HASH)); if (!s) return (LONG)0xC0000017; s->kind = (int)(Q)a & 15; s->keyed = (Q)a >> 4 & 1; if (s->keyed) { if (kn > 64) { h_start(s); h_add(s, key, kn); h_end(s, s->key); } else if (key) memcpy(s->key, key, kn); BYTE p[64]; for (int i = 0; i < 64; ++i) p[i] = s->key[i] ^ 0x36; h_start(s); h_add(s, p, 64); } else h_start(s); *h = s; return 0; }
EXP LONG WINAPI BCryptHashData(void* h, UCHAR* p, ULONG n, ULONG) { h_add((HASH*)h, p, n); return 0; }
EXP LONG WINAPI BCryptFinishHash(void* h, UCHAR* out, ULONG n, ULONG) { HASH* s = (HASH*)h; BYTE d[32]; int l = h_end(s, d); if (s->keyed) { BYTE p[64], in[32]; memcpy(in, d, 32); for (int i = 0; i < 64; ++i) p[i] = s->key[i] ^ 0x5c; h_start(s); h_add(s, p, 64); h_add(s, in, (size_t)l); h_end(s, d); } memcpy(out, d, n < (ULONG)l ? n : (ULONG)l); return 0; }
EXP LONG WINAPI BCryptDestroyHash(void* h) { free(h); return 0; }
EXP LONG WINAPI BCryptGenRandom(void*, UCHAR* p, ULONG n, ULONG) { for (ULONG i = 0; i < n; i += 4) { unsigned v; rand_s(&v); memcpy(p + i, &v, n - i < 4 ? n - i : 4); } return 0; }
EXP LONG WINAPI UuidCreate(UUID* u) { BCryptGenRandom(0, (UCHAR*)u, 16, 0); u->Data3 = (WORD)((u->Data3 & 0xFFF) | 0x4000); u->Data4[0] = (BYTE)((u->Data4[0] & 0x3F) | 0x80); return 0; }
EXP LONG WINAPI UuidToStringA(const UUID* u, UCHAR** s) { char* b = (char*)malloc(40); if (!b) return 14; sprintf(b, "%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", u->Data1, u->Data2, u->Data3, u->Data4[0], u->Data4[1], u->Data4[2], u->Data4[3], u->Data4[4], u->Data4[5], u->Data4[6], u->Data4[7]); *s = (UCHAR*)b; return 0; }
EXP LONG WINAPI RpcStringFreeA(UCHAR** s) { free(*s); *s = 0; return 0; }
EXP BOOL WINAPI CryptProtectMemory(LPVOID, DWORD, DWORD) { return 1; } EXP BOOL WINAPI CryptUnprotectMemory(LPVOID, DWORD, DWORD) { return 1; }

/* ============================================================ the rest of kernel32 and friends */
EXP DWORD WINAPI GetVersion(void) { return 0x0A000000 | 10; }
EXP BOOL WINAPI DisableThreadLibraryCalls(HMODULE) { return 1; }
EXP BOOL WINAPI SetConsoleCursorPosition(HANDLE, DWORD) { return 1; }
EXP BOOL WINAPI ReadProcessMemory(HANDLE, LPCVOID a, LPVOID d, SIZE_T n, SIZE_T* g) { memcpy(d, a, n); if (g) *g = n; return 1; }
EXP BOOL WINAPI WriteProcessMemory(HANDLE, LPVOID a, LPCVOID s, SIZE_T n, SIZE_T* g) { memcpy(a, s, n); if (g) *g = n; return 1; }
EXP BOOL WINAPI SetFileCompletionNotificationModes(HANDLE, UCHAR) { return 0; }
EXP LONG WINAPI CoInitialize(LPVOID) { return 0; }
EXP BOOL WINAPI MiniDumpWriteDump(HANDLE, DWORD, HANDLE, DWORD, PVOID, PVOID, PVOID) { SetLastError(ERROR_CALL_NOT_IMPLEMENTED); return 0; }
EXP BOOL WINAPI GetFileVersionInfoA(LPCSTR, DWORD, DWORD, LPVOID) { return 0; } EXP BOOL WINAPI VerQueryValueA(LPCVOID, LPCSTR, LPVOID*, UINT*) { return 0; }
/* Not there: certificates and secure channels of Windows, HTTP servers, WinHTTP, names by DnsQuery. Each says so in its own way */
#define NO0(n) EXP Q WINAPI n(void) { SetLastError(ERROR_CALL_NOT_IMPLEMENTED); return 0; }
#define NOE(n) EXP Q WINAPI n(void) { return ERROR_CALL_NOT_IMPLEMENTED; }
#define NOS(n) EXP Q WINAPI n(void) { return 0x80090302; }
NO0(CryptAcquireContextA) NO0(CryptImportKey) NO0(CertAddCertificateContextToStore) NO0(CertCloseStore) NO0(CertCreateCertificateContext) NO0(CertFreeCertificateChain) NO0(CertFreeCertificateContext) NO0(CertGetCertificateChain) NO0(CertGetNameStringA) NO0(CertOpenStore) NO0(CertSetCertificateContextProperty) NO0(CertVerifyCertificateChainPolicy) NO0(CryptBinaryToStringA) NO0(CryptDecodeObjectEx) NO0(CryptQueryObject) NO0(CryptStringToBinaryA) NO0(CreateThreadpoolIo) NO0(StartThreadpoolIo) NO0(CancelThreadpoolIo) NO0(CloseThreadpoolIo) NO0(DnsFree) NOE(DnsQuery_UTF8)
NOE(HttpAddUrlToUrlGroup) NOE(HttpCancelHttpRequest) NOE(HttpCloseRequestQueue) NOE(HttpCloseServerSession) NOE(HttpCloseUrlGroup) NOE(HttpCreateRequestQueue) NOE(HttpCreateServerSession) NOE(HttpCreateUrlGroup) NOE(HttpInitialize) NOE(HttpReceiveHttpRequest) NOE(HttpReceiveRequestEntityBody) NOE(HttpSendHttpResponse) NOE(HttpSendResponseEntityBody) NOE(HttpSetUrlGroupProperty) NOE(HttpShutdownRequestQueue) NOE(HttpTerminate)
NOS(AcquireCredentialsHandleA) NOS(AcquireCredentialsHandleW) NOS(ApplyControlToken) NOS(DecryptMessage) NOS(DeleteSecurityContext) NOS(EncryptMessage) NOS(FreeContextBuffer) NOS(FreeCredentialsHandle) NOS(InitializeSecurityContextA) NOS(InitializeSecurityContextW) NOS(QueryContextAttributesA) NOS(QueryContextAttributesW)
NO0(WinHttpAddRequestHeaders) NO0(WinHttpCloseHandle) NO0(WinHttpConnect) NO0(WinHttpGetDefaultProxyConfiguration) NO0(WinHttpGetIEProxyConfigForCurrentUser) NO0(WinHttpGetProxyForUrl) NO0(WinHttpOpen) NO0(WinHttpOpenRequest) NO0(WinHttpQueryAuthSchemes) NO0(WinHttpQueryDataAvailable) NO0(WinHttpQueryHeaders) NO0(WinHttpQueryOption) NO0(WinHttpReadData) NO0(WinHttpReceiveResponse) NO0(WinHttpSendRequest) NO0(WinHttpSetCredentials) NO0(WinHttpSetOption) NO0(WinHttpSetStatusCallback) NO0(WinHttpSetTimeouts) NO0(WinHttpWriteData)

/* ============================================================ start: called before any other module, on the first thread of the program */
extern "C" { extern void (*__xc_a[])(); extern void (*__xc_z[])(); }
#pragma section(".CRT$XCA", long, read)
#pragma section(".CRT$XCZ", long, read)
__declspec(allocate(".CRT$XCA")) void (*__xc_a[1])() = {0};
__declspec(allocate(".CRT$XCZ")) void (*__xc_z[1])() = {0};
#pragma comment(linker, "/merge:.CRT=.rdata")
EXP BOOL WINAPI jg_main(HINSTANCE me, DWORD why, LPVOID)
{
    if (why != DLL_PROCESS_ATTACH) return 1;
    #define G(f, n) *(void**)&K.f = JgProc(n)
    G(CreateThread, "CreateThread"); G(Wait, "WaitForSingleObject"); G(Close, "CloseHandle"); G(socket, "socket"); G(connect, "connect"); G(send, "send"); G(recv, "recv"); G(closesocket, "closesocket"); G(bind, "bind"); G(listen, "listen"); G(accept, "accept"); G(ioctl, "ioctlsocket"); G(sendto, "sendto"); G(recvfrom, "recvfrom"); G(ready, "JgSockReady"); G(name, "JgSockName"); G(some, "JgSockSend");
    jg_crt_start(); jg_io_start();
    void* b; DWORD z; char n[64]; for (DWORD i = 0; JgModule(i, &b, &z, n, 64); ++i) if (b && i && b != (void*)me) tls_number(b);         /* module 0 is the program */
    tls_make();
    for (void (**f)() = __xc_a; f < __xc_z; ++f) if (*f) (*f)();
    return 1;
}
