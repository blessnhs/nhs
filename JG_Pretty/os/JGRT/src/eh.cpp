/* eh.cpp - exceptions of programs made with Visual C++ for x64: walking the stack with the tables of the image (.pdata),
 * finding a catch block, running destructors on the way, __try/__except, exception_ptr and dynamic_cast.
 * Layouts: Microsoft's published ehdata.h / ehdata4_export.h and the x64 exception handling documentation. */
#include "jg.h"
#include "vcruntime_typeinfo.h"
#define CXX 0xE06D7363u
#define CONSOLIDATE 0x80000029u
enum { F_NONCONT = 1, F_UNWINDING = 2, F_EXIT = 4, F_TARGET = 0x20, F_UNWIND = 0x66 };
typedef unsigned long long Q;

/* ============================================================ modules */
static struct MOD { Q base, end; RUNTIME_FUNCTION* f; DWORD n; } g_mod[64]; static int g_nmod;
static void mods()
{
    void* b; DWORD z; char nm[64]; int n = 0;
    for (DWORD i = 0; n < 64 && JgModule(i, &b, &z, nm, sizeof(nm)); ++i)
    {
        if (!b) continue;
        BYTE* p = (BYTE*)b; DWORD nt = *(DWORD*)(p + 0x3C), rva = *(DWORD*)(p + nt + 0x88 + 3 * 8), sz = *(DWORD*)(p + nt + 0x88 + 3 * 8 + 4);
        g_mod[n].base = (Q)b; g_mod[n].end = (Q)b + z; g_mod[n].f = rva ? (RUNTIME_FUNCTION*)(p + rva) : 0; g_mod[n].n = rva ? sz / 12 : 0; ++n;
    }
    g_nmod = n;
}
static MOD* mod_of(Q pc)
{
    for (int again = 0; again < 2; ++again) { for (int i = 0; i < g_nmod; ++i) if (pc >= g_mod[i].base && pc < g_mod[i].end) return &g_mod[i]; if (!again) mods(); }
    return 0;
}
EXP PVOID NTAPI RtlPcToFileHeader(PVOID pc, PVOID* base) { MOD* m = mod_of((Q)pc); if (base) *base = m ? (PVOID)m->base : 0; return m ? (PVOID)m->base : 0; }
EXP PRUNTIME_FUNCTION NTAPI RtlLookupFunctionEntry(DWORD64 pc, PDWORD64 base, PVOID)
{
    MOD* m = mod_of(pc);
    if (base) *base = m ? m->base : 0;
    if (!m) return 0;
    DWORD r = (DWORD)(pc - m->base), lo = 0, hi = m->n;
    while (lo < hi) { DWORD k = (lo + hi) / 2; if (r < m->f[k].BeginAddress) hi = k; else if (r >= m->f[k].EndAddress) lo = k + 1; else { RUNTIME_FUNCTION* f = &m->f[k]; if (f->UnwindData & 1) f = (RUNTIME_FUNCTION*)(m->base + (f->UnwindData & ~1u)); return f; } }
    return 0;
}

/* ============================================================ registers */
__asm__(
".globl RtlCaptureContext\n RtlCaptureContext:\n"
"  pushfq\n  mov %rax,0x78(%rcx)\n  mov %rcx,0x80(%rcx)\n  mov %rdx,0x88(%rcx)\n  mov %rbx,0x90(%rcx)\n  mov %rbp,0xA0(%rcx)\n  mov %rsi,0xA8(%rcx)\n  mov %rdi,0xB0(%rcx)\n"
"  mov %r8,0xB8(%rcx)\n  mov %r9,0xC0(%rcx)\n  mov %r10,0xC8(%rcx)\n  mov %r11,0xD0(%rcx)\n  mov %r12,0xD8(%rcx)\n  mov %r13,0xE0(%rcx)\n  mov %r14,0xE8(%rcx)\n  mov %r15,0xF0(%rcx)\n"
"  movups %xmm6,0x200(%rcx)\n  movups %xmm7,0x210(%rcx)\n  movups %xmm8,0x220(%rcx)\n  movups %xmm9,0x230(%rcx)\n  movups %xmm10,0x240(%rcx)\n  movups %xmm11,0x250(%rcx)\n  movups %xmm12,0x260(%rcx)\n  movups %xmm13,0x270(%rcx)\n  movups %xmm14,0x280(%rcx)\n  movups %xmm15,0x290(%rcx)\n"
"  stmxcsr 0x34(%rcx)\n  lea 16(%rsp),%rax\n  mov %rax,0x98(%rcx)\n  mov 8(%rsp),%rax\n  mov %rax,0xF8(%rcx)\n  mov (%rsp),%eax\n  mov %eax,0x44(%rcx)\n  movl $0x10000F,0x30(%rcx)\n  mov 0x78(%rcx),%rax\n  popfq\n  ret\n"
/* rcx = CONTEXT to go to */
".globl jg_restore\n jg_restore:\n"
"  movups 0x200(%rcx),%xmm6\n  movups 0x210(%rcx),%xmm7\n  movups 0x220(%rcx),%xmm8\n  movups 0x230(%rcx),%xmm9\n  movups 0x240(%rcx),%xmm10\n  movups 0x250(%rcx),%xmm11\n  movups 0x260(%rcx),%xmm12\n  movups 0x270(%rcx),%xmm13\n  movups 0x280(%rcx),%xmm14\n  movups 0x290(%rcx),%xmm15\n"
"  mov 0x90(%rcx),%rbx\n  mov 0xA0(%rcx),%rbp\n  mov 0xA8(%rcx),%rsi\n  mov 0xB0(%rcx),%rdi\n  mov 0xD8(%rcx),%r12\n  mov 0xE0(%rcx),%r13\n  mov 0xE8(%rcx),%r14\n  mov 0xF0(%rcx),%r15\n"
"  mov 0x78(%rcx),%rax\n  mov 0x88(%rcx),%rdx\n  mov 0xB8(%rcx),%r8\n  mov 0xC0(%rcx),%r9\n  mov 0xF8(%rcx),%r10\n  mov 0x98(%rcx),%rsp\n  jmp *%r10\n"
/* rcx = CONTEXT, rdx = record: calls record->ExceptionInformation[0](record) below everything that is on the stack, then goes on in the context
 * at the address that it returned. The unwinder knows this function by its address: the frame above it is that of the context. */
".globl jg_consolidate\n jg_consolidate:\n"
"  sub $0x48,%rsp\n  mov %rcx,0x28(%rsp)\n  mov %rdx,0x30(%rsp)\n  mov 0x20(%rdx),%rax\n  mov %rdx,%rcx\n  call *%rax\n  mov 0x28(%rsp),%rcx\n  mov %rax,0xF8(%rcx)\n  jmp jg_restore\n"
".globl jg_consolidate_end\n jg_consolidate_end:\n  nop\n"
/* rcx = funclet, rdx = frame, r8 = first argument */
".globl jg_funclet\n .def jg_funclet; .scl 2; .type 32; .endef\n .seh_proc jg_funclet\n jg_funclet:\n"
"  push %rbx\n .seh_pushreg %rbx\n  push %rbp\n .seh_pushreg %rbp\n  push %rsi\n .seh_pushreg %rsi\n  push %rdi\n .seh_pushreg %rdi\n  push %r12\n .seh_pushreg %r12\n  push %r13\n .seh_pushreg %r13\n  push %r14\n .seh_pushreg %r14\n  push %r15\n .seh_pushreg %r15\n  sub $0x28,%rsp\n .seh_stackalloc 0x28\n .seh_endprologue\n"
"  mov %rcx,%rax\n  mov %r8,%rcx\n  call *%rax\n  nop\n  add $0x28,%rsp\n  pop %r15\n  pop %r14\n  pop %r13\n  pop %r12\n  pop %rdi\n  pop %rsi\n  pop %rbp\n  pop %rbx\n  ret\n .seh_endproc\n"
);
extern "C" { void jg_restore(CONTEXT*); void jg_consolidate(CONTEXT*, EXCEPTION_RECORD*); void jg_consolidate_end(); Q jg_funclet(void* fn, Q frame, void* arg); }

/* ============================================================ one step up the stack */
static Q* reg(CONTEXT* c, int i) { return &c->Rax + i; }
EXP PEXCEPTION_ROUTINE NTAPI RtlVirtualUnwind(DWORD type, DWORD64 base, DWORD64 pc, PRUNTIME_FUNCTION fe, PCONTEXT c, PVOID* hdata, PDWORD64 frame, PVOID)
{
    BYTE* u = (BYTE*)(base + fe->UnwindData); DWORD off = (DWORD)(pc - base - fe->BeginAddress); int first = 1, mach = 0;
    /* the frame: the stack pointer of the body, or what the frame register says */
    { int fr = u[3] & 15, fo = u[3] >> 4, set = 0; if (fr) { if (off >= u[0]) set = 1; else for (int i = 0; i < u[2]; ) { WORD w = *(WORD*)(u + 4 + i * 2); int op = w >> 8 & 15; if (op == 3) { set = off >= (w & 255); break; } i += op == 0 || op == 2 || op == 3 || op == 10 ? 1 : op == 1 ? (w >> 12 ? 3 : 2) : op == 5 || op == 9 ? 3 : 2; } } *frame = set ? *reg(c, fr) - (Q)fo * 16 : c->Rsp; }
    for (;;)
    {
        int n = u[2];
        for (int i = 0; i < n; )
        {
            WORD* w = (WORD*)(u + 4 + i * 2); int op = *w >> 8 & 15, info = *w >> 12, size = op == 0 || op == 2 || op == 3 || op == 10 ? 1 : op == 1 ? (info ? 3 : 2) : op == 5 || op == 9 ? 3 : 2;
            if (!first || off >= (*w & 255u))
                switch (op)
                {
                    case 0: *reg(c, info) = *(Q*)c->Rsp; c->Rsp += 8; break;
                    case 1: c->Rsp += info ? *(DWORD*)(w + 1) : w[1] * 8u; break;
                    case 2: c->Rsp += info * 8u + 8; break;
                    case 3: c->Rsp = *reg(c, u[3] & 15) - (Q)(u[3] >> 4) * 16; break;
                    case 4: *reg(c, info) = *(Q*)(*frame + w[1] * 8u); break;
                    case 5: *reg(c, info) = *(Q*)(*frame + *(DWORD*)(w + 1)); break;
                    case 8: c->XmmRegisters[info] = *(M128A*)(*frame + w[1] * 16u); break;
                    case 9: c->XmmRegisters[info] = *(M128A*)(*frame + *(DWORD*)(w + 1)); break;
                    case 10: { Q* s = (Q*)(c->Rsp + (info ? 8 : 0)); c->Rip = s[0]; c->Rsp = s[3]; mach = 1; break; }
                }
            i += size;
        }
        if (!(u[0 + 0] >> 3 & 4)) break;            /* flags live in the upper five bits of the first byte */
        fe = (RUNTIME_FUNCTION*)(u + 4 + ((n + 1) & ~1) * 2); u = (BYTE*)(base + fe->UnwindData); first = 0;
    }
    if (!mach) { c->Rip = *(Q*)c->Rsp; c->Rsp += 8; }
    int flags = u[0] >> 3;
    if (!(flags & type) || (first && off < u[1])) return 0;
    DWORD* h = (DWORD*)(u + 4 + ((u[2] + 1) & ~1) * 2);
    if (hdata) *hdata = h + 1;
    return (PEXCEPTION_ROUTINE)(base + h[0]);
}

/* Which catch block of a function frame is active: its funclet comes first on the way up, then the frame itself */
struct MEM { struct { Q frame; int state; } e[24]; int n; };
static int* mem_state(MEM* m, Q frame) { for (int i = 0; i < m->n; ++i) if (m->e[i].frame == frame) return &m->e[i].state; return 0; }
static void mem_set(MEM* m, Q frame, int s) { int* p = mem_state(m, frame); if (p) *p = s; else if (m->n < 24) { m->e[m->n].frame = frame; m->e[m->n++].state = s; } }

static void abandon(EXCEPTION_RECORD* call, EXCEPTION_RECORD* goes);
/* Steps over functions without tables and over the place where a catch block was called; 0 at the end of the stack */
static int step_plain(CONTEXT* c, EXCEPTION_RECORD** crossed)
{
    *crossed = 0;
    if (c->Rip >= (Q)&jg_consolidate && c->Rip < (Q)&jg_consolidate_end) { CONTEXT* t = *(CONTEXT**)(c->Rsp + 0x28); *crossed = *(EXCEPTION_RECORD**)(c->Rsp + 0x30); *c = *t; return 1; }
    if (!mod_of(c->Rip) || (c->Rsp & 7)) return 0;
    c->Rip = *(Q*)c->Rsp; c->Rsp += 8;
    return 1;
}
static int at_consolidate(const CONTEXT* c) { return c->Rip >= (Q)&jg_consolidate && c->Rip < (Q)&jg_consolidate_end; }

static LPVOID g_filter;
EXP LPVOID WINAPI SetUnhandledExceptionFilter(LPVOID f) { LPVOID o = g_filter; g_filter = f; return o; }
EXP LONG WINAPI UnhandledExceptionFilter(PEXCEPTION_POINTERS) { return EXCEPTION_CONTINUE_SEARCH; }
static void describe(EXCEPTION_RECORD* r, CONTEXT* c);
static int dispatch(EXCEPTION_RECORD* rec, CONTEXT* ctx)
{
    CONTEXT c = *ctx; MEM mem; EXCEPTION_RECORD* x; mem.n = 0;
    for (int depth = 0; depth < 4000; ++depth)
    {
        DISPATCHER_CONTEXT d; Q base; RUNTIME_FUNCTION* f = at_consolidate(&c) ? 0 : RtlLookupFunctionEntry(c.Rip, &base, 0);
        if (!f) { if (!step_plain(&c, &x)) break; continue; }
        memset(&d, 0, sizeof(d)); d.ControlPc = c.Rip; d.ImageBase = base; d.FunctionEntry = f; d.HistoryTable = &mem; d.ContextRecord = &c;
        PEXCEPTION_ROUTINE h = RtlVirtualUnwind(1, base, c.Rip, f, &c, &d.HandlerData, &d.EstablisherFrame, 0);
        if (!h) continue;
        d.LanguageHandler = h;
        if (h(rec, (PVOID)d.EstablisherFrame, ctx, &d) == ExceptionContinueExecution) return 1;
    }
    if (g_filter) { EXCEPTION_POINTERS p = {rec, ctx}; if (((LONG (WINAPI*)(PEXCEPTION_POINTERS))g_filter)(&p) == EXCEPTION_CONTINUE_EXECUTION) return 1; }
    return 0;
}
EXP void NTAPI RtlRestoreContext(PCONTEXT c, PEXCEPTION_RECORD r) { if (r && r->ExceptionCode == CONSOLIDATE && r->NumberParameters) jg_consolidate(c, r); jg_restore(c); }
EXP void NTAPI RtlUnwindEx(PVOID target, PVOID ip, PEXCEPTION_RECORD rec, PVOID ret, PCONTEXT scratch, PVOID)
{
    CONTEXT a, b, *cur = &a, *prev = &b; EXCEPTION_RECORD own, *x; MEM mem; mem.n = 0;
    RtlCaptureContext(cur);
    if (!rec) { memset(&own, 0, sizeof(own)); own.ExceptionCode = 0xC0000027; rec = &own; }
    EXCEPTION_RECORD* goes = rec->ExceptionCode == CONSOLIDATE ? (EXCEPTION_RECORD*)rec->ExceptionInformation[5] : rec;
    rec->ExceptionFlags |= F_UNWINDING | (target ? 0 : F_EXIT);
    for (;;)
    {
        DISPATCHER_CONTEXT d; Q base; RUNTIME_FUNCTION* f = at_consolidate(cur) ? 0 : RtlLookupFunctionEntry(cur->Rip, &base, 0);
        if (!f) { if (!step_plain(cur, &x)) jg_fatal("unwinding ran off the stack"); if (x) abandon(x, goes); continue; }
        memset(&d, 0, sizeof(d)); *prev = *cur; d.ControlPc = cur->Rip; d.ImageBase = base; d.FunctionEntry = f; d.HistoryTable = &mem; d.ContextRecord = cur; d.TargetIp = (Q)ip;
        PEXCEPTION_ROUTINE h = RtlVirtualUnwind(2, base, cur->Rip, f, prev, &d.HandlerData, &d.EstablisherFrame, 0); int here = d.EstablisherFrame == (Q)target;
        if (h) { if (here) rec->ExceptionFlags |= F_TARGET; d.LanguageHandler = h; cur->Rax = (Q)ret; h(rec, (PVOID)d.EstablisherFrame, cur, &d); rec->ExceptionFlags &= ~F_TARGET; }
        if (here) break;
        if (target && d.EstablisherFrame > (Q)target) jg_fatal("unwinding missed its frame");
        CONTEXT* t = cur; cur = prev; prev = t;
    }
    cur->Rax = (Q)ret;
    if (rec->ExceptionCode != CONSOLIDATE) cur->Rip = (Q)ip;
    RtlRestoreContext(cur, rec);
}
EXP void WINAPI RaiseException(DWORD code, DWORD flags, DWORD n, const ULONG_PTR* args)
{
    EXCEPTION_RECORD r; CONTEXT c; Q base, fr; memset(&r, 0, sizeof(r));
    r.ExceptionCode = code; r.ExceptionFlags = flags & 1; r.NumberParameters = args ? (n < 15 ? n : 15) : 0;
    for (DWORD i = 0; i < r.NumberParameters; ++i) r.ExceptionInformation[i] = args[i];
    RtlCaptureContext(&c);
    RUNTIME_FUNCTION* f = RtlLookupFunctionEntry(c.Rip, &base, 0); if (f) RtlVirtualUnwind(0, base, c.Rip, f, &c, 0, &fr, 0);
    r.ExceptionAddress = (PVOID)c.Rip;
    if (dispatch(&r, &c)) return;
    if (code == 0x406D1388) return;           /* name of a thread, for a debugger */
    describe(&r, &c);
    if (code == CXX) terminate();
    ExitProcess(code);
}

/* ============================================================ __try */
EXP EXCEPTION_DISPOSITION __C_specific_handler(PEXCEPTION_RECORD rec, PVOID frame, PCONTEXT ctx, PDISPATCHER_CONTEXT d)
{
    DWORD* t = (DWORD*)d->HandlerData; DWORD n = *t++, pc = (DWORD)(d->ControlPc - d->ImageBase); Q b = d->ImageBase;
    if (rec->ExceptionFlags & F_UNWIND)
    {
        DWORD to = (DWORD)(d->TargetIp - b);
        for (DWORD i = d->ScopeIndex; i < n; ++i)
        {
            DWORD* s = t + i * 4;
            if (pc < s[0] || pc >= s[1]) continue;
            if (rec->ExceptionFlags & F_TARGET) { DWORD k = 0; for (; k < n; ++k) { DWORD* q = t + k * 4; if (to >= q[0] && to < q[1] && q[3] == s[3] && q[2] == s[2]) break; } if (k != n) break; }
            if (s[3]) { if (to == s[3] && rec->ExceptionFlags & F_TARGET) break; }
            else { d->ScopeIndex = i + 1; jg_funclet((void*)(b + s[2]), (Q)frame, (void*)1); }
        }
        return ExceptionContinueSearch;
    }
    for (DWORD i = 0; i < n; ++i)
    {
        DWORD* s = t + i * 4;
        if (pc < s[0] || pc >= s[1] || !s[3]) continue;
        LONG v = 1;
        if (s[2] != 1) { EXCEPTION_POINTERS p = {rec, ctx}; v = (LONG)jg_funclet((void*)(b + s[2]), (Q)frame, &p); }
        if (v < 0) return ExceptionContinueExecution;
        if (v > 0) RtlUnwindEx(frame, (PVOID)(b + s[3]), rec, (PVOID)(Q)rec->ExceptionCode, d->ContextRecord, d->HistoryTable);
    }
    return ExceptionContinueSearch;
}

/* ============================================================ tables of C++ functions, old (3) and packed (4) */
struct PMD { int mdisp, pdisp, vdisp; };
struct CATCHABLE { unsigned props; int type; PMD disp; int size, copy; };
struct THROWINFO { unsigned attr; int dtor, compat, types; };
struct TRY { int lo, hi, chi, n; BYTE* h; };                     /* h: handlers */
struct HANDLER { unsigned adj; int type; unsigned obj; int fn; int ncont; Q cont[2]; };
struct INFO { int v4, isCatch, ehs, noexc; unsigned dispFrame; Q base; int maxState; BYTE *unw, *tries, *ips; int ntry, nip; unsigned helper; };

static unsigned rd(BYTE*& p)            /* packed number of 1 to 5 bytes */
{
    unsigned b = *p;
    if (!(b & 1)) { p += 1; return b >> 1; }
    if (!(b & 2)) { unsigned v = p[0] | p[1] << 8; p += 2; return v >> 2; }
    if (!(b & 4)) { unsigned v = p[0] | p[1] << 8 | p[2] << 16; p += 3; return v >> 3; }
    if (!(b & 8)) { unsigned v = *(unsigned*)p; p += 4; return v >> 4; }
    unsigned v = *(unsigned*)(p + 1); p += 5; return v;
}
static int rdi(BYTE*& p) { int v = *(int*)p; p += 4; return v; }
static void info_of(INFO* f, DISPATCHER_CONTEXT* d, int v4)
{
    /* a piece of a function counts as the function */
    for (;;) { BYTE* u = (BYTE*)(d->ImageBase + d->FunctionEntry->UnwindData); if (!(u[0] >> 3 & 4)) break; d->FunctionEntry = (RUNTIME_FUNCTION*)(u + 4 + ((u[2] + 1) & ~1) * 2); }
    BYTE* p = (BYTE*)(d->ImageBase + *(DWORD*)d->HandlerData); memset(f, 0, sizeof(*f)); f->v4 = v4; f->base = d->ImageBase;
    if (!v4)
    {
        int* q = (int*)p; f->maxState = q[1]; f->unw = q[2] ? (BYTE*)(f->base + q[2]) : 0; f->ntry = q[3]; f->tries = q[4] ? (BYTE*)(f->base + q[4]) : 0; f->nip = q[5]; f->ips = q[6] ? (BYTE*)(f->base + q[6]) : 0;
        if ((q[0] & 0x1FFFFFFF) >= 0x19930522) { f->ehs = q[9] & 1; f->noexc = q[9] >> 2 & 1; } else f->ehs = 1;
        return;
    }
    BYTE h = *p++; f->isCatch = h & 1; f->ehs = h >> 5 & 1; f->noexc = h >> 6 & 1;
    if (h & 4) rd(p);
    if (h & 8) { f->unw = (BYTE*)(f->base + rdi(p)); BYTE* u = f->unw; f->maxState = (int)rd(u); f->unw = u; }
    if (h & 16) { f->tries = (BYTE*)(f->base + rdi(p)); BYTE* u = f->tries; f->ntry = (int)rd(u); f->tries = u; }
    int ip = rdi(p);
    if (h & 2) { BYTE* m = (BYTE*)(f->base + ip); int n = (int)rd(m); ip = 0; for (int i = 0; i < n; ++i) { int a = rdi(m), b = rdi(m); if ((DWORD)a == d->FunctionEntry->BeginAddress) { ip = b; break; } } }
    if (ip) { f->ips = (BYTE*)(f->base + ip); BYTE* u = f->ips; f->nip = (int)rd(u); f->ips = u; }
    if (f->isCatch) f->dispFrame = rd(p);
}
static int state_of(INFO* f, DISPATCHER_CONTEXT* d)
{
    int s = -1; DWORD pc = (DWORD)(d->ControlPc - f->base);
    if (!f->v4) { int* m = (int*)f->ips; for (int i = 0; i < f->nip && pc >= (DWORD)m[i * 2]; ++i) s = m[i * 2 + 1]; return s; }
    BYTE* p = f->ips; DWORD at = d->FunctionEntry->BeginAddress;
    for (int i = 0; i < f->nip; ++i) { at += rd(p); int v = (int)rd(p) - 1; if (pc < at) break; s = v; }
    return s;
}
/* One entry of the way out: the state after it, and what has to be run */
struct WAY { int to; int kind; int fn; unsigned obj; };           /* kind 0 nothing, 1 object, 2 pointer to it, 3 funclet */
static WAY way_of(INFO* f, int state)
{
    WAY w = {-1, 0, 0, 0};
    if (!f->unw || state < 0 || state >= f->maxState) return w;
    if (!f->v4) { int* m = (int*)f->unw + state * 2; w.to = m[0]; w.fn = m[1]; w.kind = m[1] ? 3 : 0; return w; }
    BYTE *p = f->unw, *at[1] = {0}; unsigned next = 0;
    for (int i = 0; i <= state; ++i) { at[0] = p; unsigned v = rd(p); w.kind = v & 3; next = v >> 2; w.fn = 0; w.obj = 0; if (w.kind) w.fn = rdi(p); if (w.kind == 1 || w.kind == 2) w.obj = rd(p); }
    BYTE* goal = at[0] - next; w.to = -1; p = f->unw;
    for (int i = 0; i < state; ++i) { if (p == goal) { w.to = i; break; } unsigned v = rd(p); if (v & 3) rdi(p); if ((v & 3) == 1 || (v & 3) == 2) rd(p); }
    return w;
}
static TRY try_of(INFO* f, int i)
{
    TRY t;
    if (!f->v4) { int* q = (int*)f->tries + i * 5; t.lo = q[0]; t.hi = q[1]; t.chi = q[2]; t.n = q[3]; t.h = (BYTE*)(f->base + q[4]); return t; }
    BYTE* p = f->tries;
    for (int k = 0; ; ++k) { t.lo = (int)rd(p); t.hi = (int)rd(p); t.chi = (int)rd(p); int h = rdi(p); if (k == i) { t.h = (BYTE*)(f->base + h); break; } }
    t.n = (int)rd(t.h); return t;
}
static HANDLER handler_of(INFO* f, DISPATCHER_CONTEXT* d, TRY* t, int i)
{
    HANDLER h; memset(&h, 0, sizeof(h));
    if (!f->v4) { int* q = (int*)t->h + i * 5; h.adj = (unsigned)q[0]; h.type = q[1]; h.obj = (unsigned)q[2]; h.fn = q[3]; return h; }
    BYTE* p = t->h;
    for (int k = 0; k <= i; ++k)
    {
        BYTE b = *p++; memset(&h, 0, sizeof(h));
        if (b & 1) h.adj = rd(p);
        if (b & 2) h.type = rdi(p);
        if (b & 4) h.obj = rd(p);
        h.fn = rdi(p); h.ncont = b >> 4 & 3;
        for (int c = 0; c < h.ncont && c < 2; ++c) h.cont[c] = b & 8 ? f->base + (DWORD)rdi(p) : f->base + d->FunctionEntry->BeginAddress + rd(p);
    }
    return h;
}

/* ============================================================ C++ exceptions */
#define PAR(r, i) ((r)->ExceptionInformation[i])
static int is_cxx(EXCEPTION_RECORD* r) { return r->ExceptionCode == CXX && r->NumberParameters == 4 && PAR(r, 0) >= 0x19930520 && PAR(r, 0) <= 0x19930522; }
static char* adjust(char* p, const PMD* m) { char* r = p + m->mdisp; if (m->pdisp >= 0) { r += *(int*)(*(char**)(p + m->pdisp) + m->vdisp); r += m->pdisp; } return r; }
static void destroy(EXCEPTION_RECORD* r)
{
    THROWINFO* t = (THROWINFO*)PAR(r, 2);
    if (is_cxx(r) && PAR(r, 1) && t && t->dtor) ((void (*)(void*))(PAR(r, 3) + t->dtor))((void*)PAR(r, 1));
}
/* A catch block is left by another exception: its own object goes, unless it is the one that goes on */
static void abandon(EXCEPTION_RECORD* call, EXCEPTION_RECORD* goes)
{
    PTD* t = ptd(); EXCEPTION_RECORD* old = (EXCEPTION_RECORD*)PAR(call, 5);
    if (PAR(call, 7)) return;
    PAR(call, 7) = 1; t->cur = (EXCEPTION_RECORD*)PAR(call, 6); t->curctx = (CONTEXT*)PAR(call, 11);
    if (old != goes && old != t->cur) destroy(old);
}
static Q call_catch(EXCEPTION_RECORD* call)
{
    PTD* t = ptd(); EXCEPTION_RECORD* ex = (EXCEPTION_RECORD*)PAR(call, 5);
    PAR(call, 6) = (Q)t->cur; PAR(call, 11) = (Q)t->curctx; t->cur = ex; t->curctx = (CONTEXT*)PAR(call, 4);
    if (t->throwing > 0) --t->throwing;
    Q at = jg_funclet((void*)PAR(call, 2), PAR(call, 1), 0);
    if (at < 2 && PAR(call, 8 + at)) at = PAR(call, 8 + at);
    PAR(call, 7) = 1; t = ptd(); t->cur = (EXCEPTION_RECORD*)PAR(call, 6); t->curctx = (CONTEXT*)PAR(call, 11);
    if (ex != t->cur) destroy(ex);
    return at;
}
static void run_out(INFO* f, Q frame, int* state, int until)
{
    int guard = 0;
    while (*state > until && *state >= 0 && ++guard < 100000)
    {
        WAY w = way_of(f, *state); *state = w.to;
        if (!w.kind) continue;
        void* fn = (void*)(f->base + w.fn);
        if (w.kind == 3) jg_funclet(fn, frame, 0); else ((void (*)(void*))fn)(w.kind == 1 ? (void*)(frame + w.obj) : *(void**)(frame + w.obj));
    }
}
static int same_type(Q hb, int ht, Q tb, int tt) { if (hb + ht == tb + tt) return 1; return !strcmp((char*)(hb + ht) + 16, (char*)(tb + tt) + 16); }
static void take(EXCEPTION_RECORD* ex, INFO* f, DISPATCHER_CONTEXT* d, CONTEXT* ctx, Q frame, TRY* t, HANDLER* h, CATCHABLE* c)
{
    if (h->obj && c && h->type && ((char*)(f->base + h->type))[16])
    {
        char *to = (char*)(frame + h->obj), *from = (char*)PAR(ex, 1);
        if (h->adj & 8) *(char**)to = adjust(from, &c->disp);
        else if (c->props & 1) { memmove(to, from, (size_t)c->size); if (c->size == 8 && *(char**)to) *(char**)to = adjust(*(char**)to, &c->disp); }
        else if (!c->copy) memmove(to, adjust(from, &c->disp), (size_t)c->size);
        else if (c->props & 4) ((void (*)(void*, void*, int))(PAR(ex, 3) + c->copy))(to, adjust(from, &c->disp), 1);
        else ((void (*)(void*, void*))(PAR(ex, 3) + c->copy))(to, adjust(from, &c->disp));
    }
    EXCEPTION_RECORD call; memset(&call, 0, sizeof(call)); call.ExceptionCode = CONSOLIDATE; call.ExceptionFlags = 1; call.NumberParameters = 15;
    PAR(&call, 0) = (Q)&call_catch; PAR(&call, 1) = frame; PAR(&call, 2) = f->base + h->fn; PAR(&call, 3) = (Q)(long long)t->lo; PAR(&call, 4) = (Q)ctx; PAR(&call, 5) = (Q)ex; PAR(&call, 8) = h->cont[0]; PAR(&call, 9) = h->cont[1];
    RtlUnwindEx((PVOID)d->EstablisherFrame, (PVOID)d->ControlPc, &call, 0, 0, 0);
}
static EXCEPTION_DISPOSITION cxx_handler(EXCEPTION_RECORD* rec, Q own, CONTEXT* ctx, DISPATCHER_CONTEXT* d, int v4)
{
    INFO f; info_of(&f, d, v4); MEM* mem = (MEM*)d->HistoryTable; Q frame = own; int inCatch = -1, state = state_of(&f, d), *seen;
    /* In a catch block the variables are those of the function around it */
    if (f.v4) { if (f.isCatch) { frame = *(Q*)(own + f.dispFrame); inCatch = 0; } }
    else
        for (int i = 0; i < f.ntry && inCatch < 0; ++i) { int* q = (int*)f.tries + i * 5; for (int k = 0; k < q[3]; ++k) { int* h = (int*)(f.base + q[4]) + k * 5; if ((DWORD)h[3] == d->FunctionEntry->BeginAddress) { inCatch = i; frame = *(Q*)(own + h[4]); break; } } }
    if (inCatch >= 0)
    {
        inCatch = -1;               /* the innermost block that holds this state */
        for (int i = 0; i < f.ntry; ++i) { TRY t = try_of(&f, i); if (state > t.hi && state <= t.chi && (inCatch < 0 || t.hi > try_of(&f, inCatch).hi)) inCatch = i; }
        if (inCatch < 0) inCatch = -2;
    }
    if (mem) { seen = mem_state(mem, frame); if (seen) state = *seen; }
    if (rec->ExceptionFlags & F_UNWIND)
    {
        int until = -1;
        if (rec->ExceptionFlags & F_TARGET && rec->ExceptionCode == CONSOLIDATE) until = (int)PAR(rec, 3);
        else if (inCatch >= 0) until = try_of(&f, inCatch).hi;
        run_out(&f, frame, &state, until);
        if (mem) mem_set(mem, frame, state);
        return ExceptionContinueSearch;
    }
    if (mem && inCatch != -1) mem_set(mem, frame, state);
    EXCEPTION_RECORD* ex = rec; CONTEXT* xc = ctx;
    if (is_cxx(rec) && !PAR(rec, 2)) { PTD* t = ptd(); if (!t->cur) terminate(); ex = t->cur; }         /* throw; */
    int cxx = is_cxx(ex); THROWINFO* ti = cxx ? (THROWINFO*)PAR(ex, 2) : 0; Q tb = cxx ? PAR(ex, 3) : 0; int* list = ti ? (int*)(tb + ti->types) : 0;
    for (int i = 0; i < f.ntry; ++i)
    {
        TRY t = try_of(&f, i);
        if (state < t.lo || state > t.hi) continue;
        /* a catch block only answers for the try blocks inside itself; the outer ones belong to the function's own frame */
        if (inCatch == -2 || (inCatch >= 0 && !(t.lo > try_of(&f, inCatch).hi && t.hi <= try_of(&f, inCatch).chi))) continue;
        for (int k = 0; k < t.n; ++k)
        {
            HANDLER h = handler_of(&f, d, &t, k); int any = !h.type || !((char*)(f.base + h.type))[16];
            if (!cxx) { if (any && !f.ehs) take(ex, &f, d, xc, frame, &t, &h, 0); continue; }
            if (any) take(ex, &f, d, xc, frame, &t, &h, 0);
            for (int c = 0; c < list[0]; ++c)
            {
                CATCHABLE* ct = (CATCHABLE*)(tb + list[1 + c]);
                if (!same_type(f.base, h.type, tb, ct->type)) continue;
                if ((ct->props & 2 && !(h.adj & 8)) || (ti->attr & 1 && !(h.adj & 1)) || (ti->attr & 2 && !(h.adj & 2)) || (ti->attr & 4 && !(h.adj & 4))) continue;
                take(ex, &f, d, xc, frame, &t, &h, ct);
            }
        }
    }
    if (f.noexc && cxx) { describe(ex, ctx); terminate(); }
    return ExceptionContinueSearch;
}
EXP EXCEPTION_DISPOSITION __CxxFrameHandler3(PEXCEPTION_RECORD r, PVOID fr, PCONTEXT c, PDISPATCHER_CONTEXT d) { return cxx_handler(r, (Q)fr, c, d, 0); }
EXP EXCEPTION_DISPOSITION __CxxFrameHandler4(PEXCEPTION_RECORD r, PVOID fr, PCONTEXT c, PDISPATCHER_CONTEXT d) { return cxx_handler(r, (Q)fr, c, d, 1); }
EXP EXCEPTION_DISPOSITION __CxxFrameHandler(PEXCEPTION_RECORD r, PVOID fr, PCONTEXT c, PDISPATCHER_CONTEXT d) { return cxx_handler(r, (Q)fr, c, d, 0); }

EXP __declspec(noreturn) void __stdcall _CxxThrowException(void* obj, THROWINFO* ti)
{
    ULONG_PTR a[4] = {0x19930520, (Q)obj, (Q)ti, 0}; PVOID b = 0;
    if (ti) { RtlPcToFileHeader(ti, &b); a[3] = (Q)b; if (ti->attr & 0x10) a[0] = 0x01994000; }
    ++ptd()->throwing;
    RaiseException(CXX, F_NONCONT, 4, a);
    terminate();
}
static void describe(EXCEPTION_RECORD* r, CONTEXT* c)
{
    char w[300]; w[0] = 0; EXCEPTION_RECORD* e = is_cxx(r) && !PAR(r, 2) && ptd()->cur ? ptd()->cur : r;
    if (is_cxx(e) && PAR(e, 2))
    {
        THROWINFO* t = (THROWINFO*)PAR(e, 2); int* l = (int*)(PAR(e, 3) + t->types);
        CATCHABLE* f = (CATCHABLE*)(PAR(e, 3) + l[1]); const char* what = "";
        for (int i = 0; i < l[0]; ++i) { CATCHABLE* k = (CATCHABLE*)(PAR(e, 3) + l[1 + i]); if (!strcmp((char*)(PAR(e, 3) + k->type) + 16, ".?AVexception@std@@")) what = ((std::exception*)adjust((char*)PAR(e, 1), &k->disp))->what(); }
        jg_log("[JGRT] exception %s: %s, thrown at %p\n", (char*)(PAR(e, 3) + f->type) + 16, what, (void*)c->Rip);
    }
    else jg_log("[JGRT] exception %08lx at %p\n", e->ExceptionCode, e->ExceptionAddress);
    /* where it came from */
    CONTEXT k = *c; EXCEPTION_RECORD* x;
    for (int i = 0; i < 14; ++i)
    {
        MOD* m = mod_of(k.Rip); Q base, fr;
        if (m) jg_log("    module %p + %llx\n", (void*)m->base, k.Rip - m->base);
        RUNTIME_FUNCTION* f = at_consolidate(&k) ? 0 : RtlLookupFunctionEntry(k.Rip, &base, 0);
        if (f) RtlVirtualUnwind(0, base, k.Rip, f, &k, 0, &fr, 0); else if (!step_plain(&k, &x)) break;
    }
}

/* ============================================================ what programs ask about exceptions */
EXP void** __current_exception(void) { return (void**)&ptd()->cur; }
EXP void** __current_exception_context(void) { return (void**)&ptd()->curctx; }
EXP int* __processing_throw(void) { return &ptd()->throwing; }
EXP bool __uncaught_exception(void) { return ptd()->throwing > 0; }
EXP int __uncaught_exceptions(void) { return ptd()->throwing; }
static terminate_handler g_term; static unexpected_handler g_unexp; static _purecall_handler g_pure; static _invalid_parameter_handler g_inval;
EXP terminate_handler set_terminate(terminate_handler h) { terminate_handler o = g_term; g_term = h; return o; }
EXP terminate_handler _get_terminate(void) { return g_term; }
EXP unexpected_handler set_unexpected(unexpected_handler h) { unexpected_handler o = g_unexp; g_unexp = h; return o; }
EXP _purecall_handler _set_purecall_handler(_purecall_handler h) { _purecall_handler o = g_pure; g_pure = h; return o; }
EXP _invalid_parameter_handler _set_invalid_parameter_handler(_invalid_parameter_handler h) { _invalid_parameter_handler o = g_inval; g_inval = h; return o; }
EXP __declspec(noreturn) void terminate(void) { if (g_term) g_term(); jg_log("[JGRT] terminate\n"); abort(); }
EXP __declspec(noreturn) void __std_terminate(void) { terminate(); }
EXP int _purecall(void) { if (g_pure) g_pure(); jg_log("[JGRT] pure virtual function call\n"); abort(); }
EXP void _invalid_parameter(wchar_t const* a, wchar_t const* b, wchar_t const* c, unsigned l, uintptr_t r) { if (g_inval) g_inval(a, b, c, l, r); }
EXP void _invalid_parameter_noinfo(void) { if (g_inval) g_inval(0, 0, 0, 0, 0); }
EXP __declspec(noreturn) void _invalid_parameter_noinfo_noreturn(void) { if (g_inval) g_inval(0, 0, 0, 0, 0); jg_fatal("invalid parameter"); __builtin_unreachable(); }
EXP __declspec(noreturn) void _invoke_watson(wchar_t const*, wchar_t const*, wchar_t const*, unsigned, uintptr_t) { jg_fatal("invalid parameter"); __builtin_unreachable(); }
EXP void __std_exception_copy(__std_exception_data const* a, __std_exception_data* b) { if (a->_DoFree && a->_What) { size_t n = strlen(a->_What) + 1; char* p = (char*)malloc(n); if (p) { memcpy(p, a->_What, n); b->_What = p; b->_DoFree = true; } } else { b->_What = a->_What; b->_DoFree = false; } }
EXP void __std_exception_destroy(__std_exception_data* d) { if (d->_DoFree) free((void*)d->_What); d->_What = 0; d->_DoFree = false; }
EXP int __std_type_info_compare(const __std_type_info_data* a, const __std_type_info_data* b) { return a == b ? 0 : strcmp(a->_DecoratedName + 1, b->_DecoratedName + 1); }
EXP size_t __std_type_info_hash(const __std_type_info_data* a) { size_t h = 14695981039346656037ULL; for (const char* p = a->_DecoratedName + 1; *p; ++p) { h ^= (BYTE)*p; h *= 1099511628211ULL; } return h ^ h >> 32; }
struct __type_info_node { void* p[2]; }; __type_info_node __type_info_root_node;
EXP const char* __std_type_info_name(__std_type_info_data* d, __type_info_node*) { return d->_DecoratedName + 1; }
EXP void __std_type_info_destroy_list(void*) {}
type_info::~type_info() noexcept {}
static void* jg_ti_gone(void* p, unsigned) { return p; }
extern "C" void* const jg_ti_vt[2] = {0, (void*)jg_ti_gone};
__asm__(".globl \"??_7type_info@@6B@\"\n .set \"??_7type_info@@6B@\", jg_ti_vt+8\n");
extern "C" int _fltused; int _fltused = 0x9875;

/* ============================================================ exception_ptr: {record, count} */
struct XP { long refs; EXCEPTION_RECORD r; __declspec(align(16)) char obj[1]; };
struct XPTR { EXCEPTION_RECORD* r; XP* x; };
static XP* xp_make(const EXCEPTION_RECORD* r)
{
    CATCHABLE* c = 0; int cxx = is_cxx((EXCEPTION_RECORD*)r) && PAR(r, 2); size_t n = 0;
    if (cxx) { THROWINFO* t = (THROWINFO*)PAR(r, 2); c = (CATCHABLE*)(PAR(r, 3) + ((int*)(PAR(r, 3) + t->types))[1]); n = (size_t)c->size; }
    XP* x = (XP*)calloc(1, sizeof(XP) + n + 16);
    if (!x) return 0;
    x->refs = 1; x->r = *r; x->r.ExceptionRecord = 0;
    if (cxx)
    {
        char* from = (char*)PAR(r, 1);
        if (c->props & 1 || !c->copy) memcpy(x->obj, from, n); else if (c->props & 4) ((void (*)(void*, void*, int))(PAR(r, 3) + c->copy))(x->obj, from, 1); else ((void (*)(void*, void*))(PAR(r, 3) + c->copy))(x->obj, from);
        PAR(&x->r, 1) = (Q)x->obj;
    }
    return x;
}
static void xp_drop(XP* x) { if (x && !_InterlockedDecrement(&x->refs)) { destroy(&x->r); free(x); } }
#define XF __declspec(dllexport)
XF void __cdecl __ExceptionPtrCreate(void* p) { ((XPTR*)p)->r = 0; ((XPTR*)p)->x = 0; }
XF void __cdecl __ExceptionPtrDestroy(void* p) { xp_drop(((XPTR*)p)->x); }
XF void __cdecl __ExceptionPtrCopy(void* d, const void* s) { *(XPTR*)d = *(const XPTR*)s; if (((XPTR*)d)->x) _InterlockedIncrement(&((XPTR*)d)->x->refs); }
XF void __cdecl __ExceptionPtrAssign(void* d, const void* s) { XPTR t = *(XPTR*)d; __ExceptionPtrCopy(d, s); xp_drop(t.x); }
XF bool __cdecl __ExceptionPtrCompare(const void* a, const void* b) { return ((const XPTR*)a)->r == ((const XPTR*)b)->r; }
XF bool __cdecl __ExceptionPtrToBool(const void* p) { return ((const XPTR*)p)->r != 0; }
XF void __cdecl __ExceptionPtrSwap(void* a, void* b) { XPTR t = *(XPTR*)a; *(XPTR*)a = *(XPTR*)b; *(XPTR*)b = t; }
static void xp_set(void* p, XP* x) { XPTR t = *(XPTR*)p; ((XPTR*)p)->x = x; ((XPTR*)p)->r = x ? &x->r : 0; xp_drop(t.x); }
XF void __cdecl __ExceptionPtrCurrentException(void* p) { EXCEPTION_RECORD* c = ptd()->cur; if (c) xp_set(p, xp_make(c)); }
XF void __cdecl __ExceptionPtrCopyException(void* p, const void* obj, const void* ti) { EXCEPTION_RECORD r; PVOID b = 0; memset(&r, 0, sizeof(r)); RtlPcToFileHeader((PVOID)ti, &b); r.ExceptionCode = CXX; r.ExceptionFlags = 1; r.NumberParameters = 4; PAR(&r, 0) = 0x19930520; PAR(&r, 1) = (Q)obj; PAR(&r, 2) = (Q)ti; PAR(&r, 3) = (Q)b; xp_set(p, xp_make(&r)); }
XF __declspec(noreturn) void __cdecl __ExceptionPtrRethrow(const void* p)
{
    const EXCEPTION_RECORD* r = ((const XPTR*)p)->r;
    if (!r) throw std::bad_exception();
    ULONG_PTR a[15]; for (int i = 0; i < 15; ++i) a[i] = PAR(r, i);
    if (is_cxx((EXCEPTION_RECORD*)r) && PAR(r, 2))         /* a copy on the stack is thrown, the pointer keeps its own */
    {
        THROWINFO* t = (THROWINFO*)PAR(r, 2); CATCHABLE* c = (CATCHABLE*)(PAR(r, 3) + ((int*)(PAR(r, 3) + t->types))[1]); char *to = (char*)__builtin_alloca((size_t)c->size + 32), *from = (char*)PAR(r, 1); to = (char*)(((Q)to + 15) & ~15ULL);
        if (c->props & 1 || !c->copy) memcpy(to, from, (size_t)c->size); else if (c->props & 4) ((void (*)(void*, void*, int))(PAR(r, 3) + c->copy))(to, from, 1); else ((void (*)(void*, void*))(PAR(r, 3) + c->copy))(to, from);
        a[1] = (Q)to; ++ptd()->throwing;
    }
    RaiseException(r->ExceptionCode, r->ExceptionFlags, r->NumberParameters, a);
    terminate();
}

/* ============================================================ dynamic_cast */
struct COL { DWORD sig; int off, cd; int type, cls, self; }; struct CHD { DWORD sig, attr; int n, arr; }; struct BCD { int type, sub; PMD where; DWORD attr; int cls; };
EXP void* __RTDynamicCast(void* in, long vf, void* src, void* to, int isRef)
{
    if (!in) return 0;
    char* p = (char*)in + vf; COL* col = ((COL***)in)[0][-1]; Q b = col->sig ? (Q)col - col->self : 0; (void)vf;
    char* whole = (char*)in - col->off; if (col->cd) whole -= *(int*)((char*)in - col->cd);
    CHD* h = (CHD*)(b + col->cls); int* arr = (int*)(b + h->arr); const char *sn = (char*)src + 16, *tn = (char*)to + 16; void* best = 0; int srcOpen = 0;
    #define B(i) ((BCD*)(b + arr[i]))
    #define NAME(x) ((char*)(b + (x)->type) + 16)
    #define IS(x, t, n) ((void*)(b + (x)->type) == (t) || !strcmp(NAME(x), n))
    for (int i = 0; i < h->n; ++i)
    {
        if (IS(B(i), src, sn) && adjust(whole, &B(i)->where) == p && !(B(i)->attr & 5)) srcOpen = 1;
        if (!IS(B(i), to, tn)) continue;
        for (int k = i; k <= i + B(i)->sub && k < h->n; ++k) if (IS(B(k), src, sn) && adjust(whole, &B(k)->where) == p && !(B(k)->attr & 1)) return adjust(whole, &B(i)->where);
        if (!(B(i)->attr & 7) && !best) best = adjust(whole, &B(i)->where);
    }
    if (best && srcOpen) return best;
    if (isRef) throw std::bad_cast::__construct_from_string_literal("Bad dynamic_cast!");
    return 0;
}
EXP void* __RTtypeid(void* in) { if (!in) throw std::bad_typeid::__construct_from_string_literal("Attempted a typeid of nullptr pointer!"); COL* col = ((COL***)in)[0][-1]; Q b = col->sig ? (Q)col - col->self : 0; return (void*)(b + col->type); }
