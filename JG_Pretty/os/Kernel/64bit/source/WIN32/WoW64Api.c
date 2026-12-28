#include "WoW64Int.h"
#include "../FS/vfs.h"
#include "../GPU/i915_kbl.h"
#include "../GPU/amd_si.h"

// ============================================================================
// Functions of kernel32, advapi32, version, wsock32, msvcrt and others for 32-bit programs.
// Functions without pointers inside their structures run the 64-bit version directly (see the table
// at the end), the others are written here. a[0], a[1], ... are the arguments on the 32-bit stack.
// ============================================================================
#define H(name)      static QWORD h32_##name(DWORD* a)
#define ERR(e, r)    do { wow_set_error(e); return (r); } while (0)
#define INVALID32    0xFFFFFFFFU

H(ret0)  { (void)a; return 0; }
H(ret1)  { (void)a; return 1; }

static int  up(int c)      { return (c >= 'a' && c <= 'z') ? c - 32 : c; }
static void copyn(char* d, const char* s, int cap)
{
    int i = 0;
    if (cap <= 0) return;
    while (s[i] && i < cap - 1) { d[i] = s[i]; i++; }
    d[i] = '\0';
}

// ============================================================================
// Formatting: arguments are DWORDs (64-bit numbers take two)
// ============================================================================
int wow_format(char* out, int cap, const char* fmt, const DWORD* args)
{
    int o = 0;
#define PUT(c) do { if (o < cap - 1) out[o] = (char)(c); o++; } while (0)
    for (; *fmt; fmt++)
    {
        if (*fmt != '%') { PUT(*fmt); continue; }
        BOOL left = FALSE, zero = FALSE, plus = FALSE, alt = FALSE, big = FALSE, space = FALSE;
        int width = 0, prec = -1, i;
        for (fmt++; ; fmt++)
        {
            if (*fmt == '-') left = TRUE; else if (*fmt == '0') zero = TRUE; else if (*fmt == '+') plus = TRUE;
            else if (*fmt == '#') alt = TRUE; else if (*fmt == ' ') space = TRUE; else break;
        }
        if (*fmt == '*') { width = (int)*args++; fmt++; if (width < 0) { left = TRUE; width = -width; } }
        else while (*fmt >= '0' && *fmt <= '9') width = width * 10 + *fmt++ - '0';
        if (*fmt == '.')
        {
            prec = 0; fmt++;
            if (*fmt == '*') { prec = (int)*args++; fmt++; }
            else while (*fmt >= '0' && *fmt <= '9') prec = prec * 10 + *fmt++ - '0';
        }
        if (fmt[0] == 'I' && fmt[1] == '6' && fmt[2] == '4') { big = TRUE; fmt += 3; }
        while (*fmt == 'l' || *fmt == 'h' || *fmt == 'L') { if (fmt[0] == 'l' && fmt[1] == 'l') big = TRUE; fmt++; }
        char tmp[72];
        const char* s = tmp;
        int len = 0, zeros = 0;
        char pre[3] = { 0, 0, 0 };
        if (!*fmt) break;
        if (*fmt == 's' || *fmt == 'S')
        {
            s = (const char*)P32(*args++);
            if (!s) s = "(null)";
            while (s[len] && (prec < 0 || len < prec)) len++;
            zero = FALSE;
        }
        else if (*fmt == 'c' || *fmt == 'C') { tmp[0] = (char)*args++; len = 1; zero = FALSE; }
        else if (*fmt == 'd' || *fmt == 'i' || *fmt == 'u' || *fmt == 'x' || *fmt == 'X' || *fmt == 'o' || *fmt == 'p')
        {
            QWORD v = *args++;
            if (big) v |= (QWORD)*args++ << 32;
            if (*fmt == 'd' || *fmt == 'i')
            {
                long long sv = big ? (long long)v : (long long)(int)v;
                if (sv < 0) { pre[0] = '-'; v = (QWORD)-sv; }
                else { v = (QWORD)sv; if (plus) pre[0] = '+'; else if (space) pre[0] = ' '; }
            }
            unsigned base = (*fmt == 'x' || *fmt == 'X' || *fmt == 'p') ? 16 : (*fmt == 'o') ? 8 : 10;
            const char* dig = (*fmt == 'X' || *fmt == 'p') ? "0123456789ABCDEF" : "0123456789abcdef";
            if (*fmt == 'p' && prec < 0) prec = 8;
            if (alt && base == 16 && v) { pre[0] = '0'; pre[1] = *fmt; }
            char* e = tmp + 70;
            char* p = e;
            while (v || (p == e && prec != 0)) { *--p = dig[v % base]; v /= base; }
            s = p; len = (int)(e - p);
            if (prec > len) zeros = prec - len;
            if (prec >= 0) zero = FALSE;
        }
        else if (*fmt == 'f' || *fmt == 'g' || *fmt == 'e')
        {
            double d = *(const double*)args;
            args += 2;
            if (d < 0) { pre[0] = '-'; d = -d; }
            if (prec < 0) prec = 6;
            if (prec > 9) prec = 9;
            QWORD mul = 1;
            for (i = 0; i < prec; i++) mul *= 10;
            QWORD v = (d < 9e9) ? (QWORD)(d * (double)mul + 0.5) : 0;
            char* p = tmp + 70;
            char* e = p;
            for (i = 0; i < prec; i++) { *--p = (char)('0' + v % 10); v /= 10; }
            if (prec) *--p = '.';
            do { *--p = (char)('0' + v % 10); v /= 10; } while (v);
            s = p; len = (int)(e - p);
        }
        else { tmp[0] = *fmt; len = 1; }
        int plen = pre[0] ? (pre[1] ? 2 : 1) : 0;
        int pad = width - len - zeros - plen;
        if (!left && !zero) while (pad-- > 0) PUT(' ');
        for (i = 0; i < plen; i++) PUT(pre[i]);
        if (!left && zero) while (pad-- > 0) PUT('0');
        while (zeros-- > 0) PUT('0');
        for (i = 0; i < len; i++) PUT(s[i]);
        if (left) while (pad-- > 0) PUT(' ');
    }
    if (cap > 0) out[o < cap ? o : cap - 1] = '\0';
    return o;
#undef PUT
}

H(wsprintfA)  { return (QWORD)wow_format(P32(a[0]), 1024, P32(a[1]), a + 2); }
H(wvsprintfA) { return (QWORD)wow_format(P32(a[0]), 1024, P32(a[1]), P32(a[2])); }
H(sprintf)    { return (QWORD)wow_format(P32(a[0]), 0x100000, P32(a[1]), a + 2); }
H(vsprintf)   { return (QWORD)wow_format(P32(a[0]), 0x100000, P32(a[1]), P32(a[2])); }
H(snprintf)   { int n = wow_format(P32(a[0]), (int)a[1], P32(a[2]), a + 3); return (QWORD)(n < (int)a[1] ? n : -1); }
H(vsnprintf)  { int n = wow_format(P32(a[0]), (int)a[1], P32(a[2]), P32(a[3])); return (QWORD)(n < (int)a[1] ? n : -1); }
H(printf)
{
    char* buf = (char*)AllocateMemory(4096);
    if (!buf) return 0;
    int n = wow_format(buf, 4096, P32(a[0]), a + 1);
    Win32_ConsoleWrite(wow_proc(), buf, (DWORD)strlen(buf));
    FreeMemory(buf);
    return (QWORD)n;
}

// ============================================================================
// Heap. Small blocks come from 64 KB chunks, large ones from the kernel. Everything is freed at the end.
// ============================================================================
typedef struct { DWORD magic, cls, size, rsv; } HEAPHDR;             // directly before the memory of the program
typedef struct BIGBLK { struct BIGBLK *prev, *next; QWORD rsv[4]; HEAPHDR hdr; } BIGBLK;
#define HEAP_MAGIC  0x4A47484DU
#define HEAP_CHUNK  65536
static const WORD gs_heapSize[WOW64_HEAP_CLASSES] =
    { 16, 32, 48, 64, 96, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048 };

void* wow_heap_alloc(WOW64_STATE* st, QWORD size, BOOL zero)
{
    int c;
    HEAPHDR* h = NULL;
    if (size > 0x60000000ULL) return NULL;
    for (c = 0; c < WOW64_HEAP_CLASSES && size > gs_heapSize[c]; c++) ;
    if (c == WOW64_HEAP_CLASSES)
    {
        BIGBLK* b = (BIGBLK*)AllocateMemory(sizeof(BIGBLK) + size);
        if (!b) return NULL;
        Lock(&st->heapLock);
        b->prev = NULL;
        b->next = (BIGBLK*)st->heapBig;
        if (b->next) b->next->prev = b;
        st->heapBig = b;
        Unlock(&st->heapLock);
        h = &b->hdr;
    }
    else
    {
        Lock(&st->heapLock);
        if (!st->heapFree[c])
        {
            BYTE* chunk = (BYTE*)AllocateMemory(HEAP_CHUNK);
            if (chunk)
            {
                *(void**)chunk = st->heapChunks;
                st->heapChunks = chunk;
                DWORD step = gs_heapSize[c] + sizeof(HEAPHDR), off;
                for (off = 16; off + step <= HEAP_CHUNK; off += step)
                {
                    HEAPHDR* f = (HEAPHDR*)(chunk + off);
                    f->magic = 0;
                    *(DWORD*)(f + 1) = st->heapFree[c];
                    st->heapFree[c] = A32(f + 1);
                }
            }
        }
        if (st->heapFree[c])
        {
            DWORD* p = (DWORD*)P32(st->heapFree[c]);
            st->heapFree[c] = *p;
            h = (HEAPHDR*)p - 1;
        }
        Unlock(&st->heapLock);
        if (!h) return NULL;
    }
    h->magic = HEAP_MAGIC;
    h->cls = (DWORD)c;
    h->size = (DWORD)size;
    if (zero) memset(h + 1, 0, (int)size);
    return h + 1;
}

QWORD wow_heap_size(void* p)
{
    HEAPHDR* h = (HEAPHDR*)p - 1;
    return (p && h->magic == HEAP_MAGIC) ? h->size : INVALID32;
}

BOOL wow_heap_free(WOW64_STATE* st, void* p)
{
    if (!p) return TRUE;
    HEAPHDR* h = (HEAPHDR*)p - 1;
    if (((QWORD)p & 15) || (QWORD)p < 0x10000 || h->magic != HEAP_MAGIC) return FALSE;
    Lock(&st->heapLock);
    h->magic = 0;
    if (h->cls < WOW64_HEAP_CLASSES)
    {
        *(DWORD*)p = st->heapFree[h->cls];
        st->heapFree[h->cls] = A32(p);
        Unlock(&st->heapLock);
        return TRUE;
    }
    BIGBLK* b = (BIGBLK*)((BYTE*)h - __builtin_offsetof(BIGBLK, hdr));
    if (b->prev) b->prev->next = b->next; else st->heapBig = b->next;
    if (b->next) b->next->prev = b->prev;
    Unlock(&st->heapLock);
    FreeMemory(b);
    return TRUE;
}

static void* heap_realloc(WOW64_STATE* st, void* p, QWORD size, BOOL zero, BOOL inPlace)
{
    if (!p) return wow_heap_alloc(st, size, zero);
    HEAPHDR* h = (HEAPHDR*)p - 1;
    if (h->magic != HEAP_MAGIC) return NULL;
    DWORD old = h->size;
    QWORD room = (h->cls < WOW64_HEAP_CLASSES) ? gs_heapSize[h->cls] : old;
    if (size <= room)
    {
        if (zero && size > old) memset((BYTE*)p + old, 0, (int)(size - old));
        h->size = (DWORD)size;
        return p;
    }
    if (inPlace) return NULL;
    void* n = wow_heap_alloc(st, size, FALSE);
    if (!n) return NULL;
    memcpy(n, p, (int)old);
    if (zero) memset((BYTE*)n + old, 0, (int)(size - old));
    wow_heap_free(st, p);
    return n;
}

H(HeapAlloc)   { void* p = wow_heap_alloc(wow_state(), a[2], (a[1] & 8) ? TRUE : FALSE); if (!p) ERR(8, 0); return A32(p); }
H(HeapFree)    { return wow_heap_free(wow_state(), P32(a[2])); }
H(HeapSize)    { return wow_heap_size(P32(a[2])); }
H(HeapReAlloc) { return a[2] ? A32(heap_realloc(wow_state(), P32(a[2]), a[3], (a[1] & 8) ? TRUE : FALSE, (a[1] & 0x10) ? TRUE : FALSE)) : 0; }
H(GetProcessHeap) { (void)a; return 0x60000001; }
H(HeapCreate)  { static volatile int s_n; (void)a; return 0x60000002U + (DWORD)__sync_fetch_and_add(&s_n, 1); }
H(LocalAlloc)  { void* p = wow_heap_alloc(wow_state(), a[1], (a[0] & 0x40) ? TRUE : FALSE); if (!p) ERR(8, 0); return A32(p); }
H(LocalReAlloc){ return A32(heap_realloc(wow_state(), P32(a[0]), a[1], (a[2] & 0x40) ? TRUE : FALSE, FALSE)); }
H(LocalFree)   { return wow_heap_free(wow_state(), P32(a[0])) ? 0 : a[0]; }
H(LocalSize)   { return wow_heap_size(P32(a[0])); }
H(LocalLock)   { return a[0]; }
H(malloc)      { return A32(wow_heap_alloc(wow_state(), a[0], FALSE)); }
H(calloc)      { return A32(wow_heap_alloc(wow_state(), (QWORD)a[0] * a[1], TRUE)); }
H(realloc)     { return A32(heap_realloc(wow_state(), P32(a[0]), a[1], FALSE, FALSE)); }
H(free)        { wow_heap_free(wow_state(), P32(a[0])); return 0; }

static WOW64_VREGION* region_of(WOW64_STATE* st, DWORD addr)
{
    int i;
    for (i = 0; i < st->regionCount; i++)
        if (addr >= st->regions[i].addr && addr - st->regions[i].addr < st->regions[i].size) return &st->regions[i];
    return NULL;
}

H(VirtualAlloc)
{
    WOW64_STATE* st = wow_state();
    QWORD size = ((QWORD)a[1] + (a[0] & 0xFFF) + 0xFFF) & ~0xFFFULL;
    if (a[0])
    {
        // The memory was cleared when it was reserved
        Lock(&st->heapLock);
        WOW64_VREGION* r = region_of(st, a[0]);
        BOOL ok = r && (a[0] & ~0xFFFU) - r->addr + size <= r->size;
        Unlock(&st->heapLock);
        if (!ok) ERR(487, 0);
        return a[0] & ~0xFFFU;
    }
    if (!size || size > 0x60000000ULL) ERR(87, 0);
    size = (size + 0xFFFF) & ~0xFFFFULL;
    BYTE* raw = (BYTE*)AllocateMemory(size);
    BYTE* p = raw;
    if (raw && ((QWORD)raw & 0xFFFF))
    {
        FreeMemory(raw);
        raw = (BYTE*)AllocateMemory(size + 0x10000);
        p = (BYTE*)(((QWORD)raw + 0xFFFF) & ~0xFFFFULL);
    }
    if (!raw)
    {
        DebugLog_Write("WOW64", "VirtualAlloc of %d KB failed", (int)(size / 1024));
        ERR(8, 0);
    }
    memset(p, 0, (int)size);
    Lock(&st->heapLock);
    if (st->regionCount == st->regionCap)
    {
        int cap = st->regionCap ? st->regionCap * 2 : 128;
        WOW64_VREGION* n = (WOW64_VREGION*)AllocateMemory(sizeof(WOW64_VREGION) * cap);
        if (!n) { Unlock(&st->heapLock); FreeMemory(raw); ERR(8, 0); }
        if (st->regions) { memcpy(n, st->regions, (int)sizeof(WOW64_VREGION) * st->regionCount); FreeMemory(st->regions); }
        st->regions = n;
        st->regionCap = cap;
    }
    WOW64_VREGION* r = &st->regions[st->regionCount++];
    r->raw = raw; r->addr = A32(p); r->size = (DWORD)size;
    Unlock(&st->heapLock);
    return A32(p);
}

H(VirtualFree)
{
    WOW64_STATE* st = wow_state();
    void* raw = NULL;
    BOOL ok = FALSE;
    Lock(&st->heapLock);
    WOW64_VREGION* r = region_of(st, a[0]);
    if (r && (a[2] & 0x8000))
    {
        if (r->addr == a[0]) { raw = r->raw; *r = st->regions[--st->regionCount]; ok = TRUE; }
    }
    else if (r && (a[2] & 0x4000))
    {
        DWORD from = a[0] & ~0xFFFU, len = a[1] ? ((a[0] & 0xFFF) + a[1] + 0xFFF) & ~0xFFFU : r->size;
        if (from - r->addr + (QWORD)len <= r->size) { memset(P32(from), 0, (int)len); ok = TRUE; }
    }
    Unlock(&st->heapLock);
    if (raw) FreeMemory(raw);
    if (!ok) ERR(487, 0);
    return 1;
}

H(VirtualQuery)
{
    WOW64_STATE* st = wow_state();
    DWORD* m = (DWORD*)P32(a[1]);
    DWORD* teb = wow_teb();
    int i;
    if (!m || a[2] < 28) return 0;
    DWORD page = a[0] & ~0xFFFU, base = 0, size = 0, type = 0x20000;
    for (i = 0; i < WOW64_MAX_MODULES && !size; i++)
        if (st->mods[i].used && a[0] >= A32(st->mods[i].base) && a[0] - A32(st->mods[i].base) < st->mods[i].size)
            { base = A32(st->mods[i].base); size = st->mods[i].size; type = 0x1000000; }
    if (!size)
    {
        Lock(&st->heapLock);
        WOW64_VREGION* r = region_of(st, a[0]);
        if (r) { base = r->addr; size = r->size; }
        Unlock(&st->heapLock);
    }
    if (!size && a[0] >= teb[2] && a[0] < teb[1]) { base = teb[2]; size = teb[1] - teb[2]; }
    memset(m, 0, 28);
    m[0] = page;
    if (!size) { m[3] = 0x1000; m[4] = 0x10000; m[5] = 1; return 28; }
    m[1] = base; m[2] = 0x40; m[3] = size - (page - base); m[4] = 0x1000; m[5] = 0x40; m[6] = type;
    return 28;
}
H(VirtualProtect) { if (a[3]) *(DWORD*)P32(a[3]) = 0x40; return 1; }
H(IsBadPtr)       { return (a[1] && (a[0] < 0x10000U || (QWORD)a[0] + a[1] > 0xC0000000ULL)) ? 1 : 0; }
H(IsBadCodePtr)   { return a[0] < 0x10000U ? 1 : 0; }
H(IsBadStringPtr) { return (a[1] && a[0] < 0x10000U) ? 1 : 0; }

// ============================================================================
// Critical sections: { DebugInfo, LockCount, RecursionCount, OwningThread, LockSemaphore, SpinCount }
// ============================================================================
static BOOL cs_try(volatile DWORD* cs, DWORD tid)
{
    if (cs[3] == tid) { cs[2]++; return TRUE; }
    if (cs[3] || !__sync_bool_compare_and_swap(&cs[3], 0, tid)) return FALSE;
    cs[2] = 1;
    return TRUE;
}
H(InitializeCriticalSection) { DWORD* cs = (DWORD*)P32(a[0]); memset(cs, 0, 24); cs[1] = INVALID32; return 1; }
H(DeleteCriticalSection)     { memset(P32(a[0]), 0, 24); return 0; }
H(TryEnterCriticalSection)   { return cs_try((DWORD*)P32(a[0]), wow_teb()[9]); }
H(EnterCriticalSection)
{
    volatile DWORD* cs = (volatile DWORD*)P32(a[0]);
    DWORD tid = wow_teb()[9];
    int i, n;
    for (n = 0; ; n++)
    {
        for (i = 0; i < 500; i++)
        {
            if (cs_try(cs, tid)) return 0;
            __asm__ volatile( "pause" );
        }
        if (n < 20) Schedule(); else Sleep(1);
    }
}
H(LeaveCriticalSection)
{
    volatile DWORD* cs = (volatile DWORD*)P32(a[0]);
    if (cs[3] == wow_teb()[9] && (int)--cs[2] <= 0) { cs[2] = 0; __atomic_store_n(&cs[3], 0, __ATOMIC_RELEASE); }
    return 0;
}

H(TlsAlloc)
{
    WOW64_STATE* st = wow_state();
    DWORD i;
    (void)a;
    for (i = 1; i < WOW64_MAX_TLS; i++)
        if (__sync_bool_compare_and_swap(&st->tlsUsed[i], 0, 1)) return i;
    ERR(8, INVALID32);
}
static DWORD* tls_slot(DWORD i)
{
    if (i >= WOW64_MAX_TLS) return NULL;
    return &wow_teb()[i < 64 ? WOW64_TEB_TLSSLOTS + i : WOW64_TEB_TLSEXTRA + i - 64];
}
H(TlsGetValue) { DWORD* p = tls_slot(a[0]); if (!p) ERR(87, 0); wow_teb()[0x34 / 4] = 0; return *p; }
H(TlsSetValue) { DWORD* p = tls_slot(a[0]); if (!p) ERR(87, 0); *p = a[1]; return 1; }
H(TlsFree)     { DWORD* p = tls_slot(a[0]); if (!p) ERR(87, 0); *p = 0; wow_state()->tlsUsed[a[0]] = 0; return 1; }

H(GetLastError) { (void)a; return wow_teb()[0x34 / 4]; }
H(SetLastError) { wow_teb()[0x34 / 4] = a[0]; return 0; }

// ============================================================================
// Threads and waiting
// ============================================================================
H(GetCurrentThreadId)  { (void)a; return wow_teb()[9]; }
H(GetCurrentProcessId) { (void)a; return wow_teb()[8]; }
H(GetCurrentProcess)   { (void)a; return INVALID32; }
H(GetCurrentThread)    { (void)a; return 0xFFFFFFFEU; }
H(ExitThread)          { wow_notify_modules(wow_state(), 3); return W64("ExitThread", a[0]); }
H(ExitProcess)         { return W64("ExitProcess", a[0]); }
H(TerminateProcess)    { if (a[0] == INVALID32) W64("ExitProcess", a[1]); return 0; }
H(SleepEx)             { W64("Sleep", a[0]); return 0; }
H(CreateThread)
{
    QWORD t = W64("CreateThread", 0, a[1], a[2], a[3], a[4], a[5]);
    if (!t) ERR(8, 0);
    return t;
}
static DWORD wait_many(DWORD n, const DWORD* h, DWORD all, DWORD ms)
{
    QWORD q[64];
    DWORD i;
    if (n == 0 || n > 64 || !h) ERR(87, INVALID32);
    for (i = 0; i < n; i++) q[i] = h[i];
    return (DWORD)W64("WaitForMultipleObjects", n, q, all, ms);
}
H(WaitForMultipleObjects) { return wait_many(a[0], P32(a[1]), a[2], a[3]); }
H(DuplicateHandle)
{
    // Handles are not counted; a second one for the same object is the same number
    DWORD src = a[1];
    int i;
    if (src == 0xFFFFFFFEU)
    {
        WIN32_PROCESS* p = wow_proc();
        for (i = 0; i < WIN32_MAX_THREADS; i++)
            if (p->threads[i].used && (DWORD)p->threads[i].qwTaskID == wow_teb()[9]) src = 0x8000U + (DWORD)i;
    }
    if (a[3]) *(DWORD*)P32(a[3]) = src;
    return 1;
}
static void name_error(const char* name)
{
    WIN32_PROCESS* p = wow_proc();
    int i;
    DWORD e = 0;
    if (name && name[0])
        for (i = 0; i < WIN32_MAX_SYNCOBJS; i++)
            if (p->syncObjs[i].used && strcmp(p->syncObjs[i].name, name) == 0) e = 183;     // it exists already
    wow_set_error(e);
}
H(CreateEventA)     { name_error(P32(a[3])); return W64("CreateEventA", 0, a[1], a[2], a[3]); }
H(CreateMutexA)     { name_error(P32(a[2])); return W64("CreateMutexA", 0, a[1], a[2]); }
H(CreateSemaphoreA) { name_error(P32(a[3])); return W64("CreateSemaphoreA", 0, a[1], a[2], a[3]); }
H(OpenNamed)
{
    WIN32_PROCESS* p = wow_proc();
    const char* n = (const char*)P32(a[2]);
    int i;
    if (n)
        for (i = 0; i < WIN32_MAX_SYNCOBJS; i++)
            if (p->syncObjs[i].used && p->syncObjs[i].name[0] && strcmp(p->syncObjs[i].name, n) == 0) return 0x8400U + (DWORD)i;
    ERR(2, 0);
}
H(InterlockedExchangeAdd)     { return (DWORD)__sync_fetch_and_add((volatile int*)P32(a[0]), (int)a[1]); }
H(InterlockedExchange)        { return __atomic_exchange_n((volatile DWORD*)P32(a[0]), a[1], __ATOMIC_SEQ_CST); }
H(InterlockedCompareExchange) { return __sync_val_compare_and_swap((volatile DWORD*)P32(a[0]), a[2], a[1]); }

// ============================================================================
// Modules
// ============================================================================
H(GetModuleHandleA)
{
    WOW64_STATE* st = wow_state();
    const char* n = (const char*)P32(a[0]);
    if (!n) return A32(st->mods[0].base);
    WOW64_MODULE* m = wow_find_module(st, n);
    if (!m) ERR(126, 0);
    return A32(m->base);
}
H(LoadLibraryA)
{
    WOW64_STATE* st = wow_state();
    WOW64_MODULE* m = a[0] ? wow_load_library(st, P32(a[0])) : NULL;
    if (!m || !WoW64_AttachNew()) ERR(126, 0);
    return A32(m->base);
}
H(FreeLibrary) { WOW64_STATE* st = wow_state(); WOW64_MODULE* m = wow_module_from_handle(st, a[0]); if (!a[0] || !m) return 0; wow_free_library(st, m); return 1; }
H(GetProcAddress)
{
    WOW64_STATE* st = wow_state();
    WOW64_MODULE* m = wow_module_from_handle(st, a[0]);
    DWORD p = m ? (a[1] < 0x10000U ? wow_module_proc(st, m, NULL, a[1]) : wow_module_proc(st, m, P32(a[1]), 0)) : 0;
    if (!p) ERR(127, 0);
    return p;
}
static DWORD out_string(const char* s, char* buf, DWORD cap, BOOL needZero)
{
    DWORD len = (DWORD)strlen(s);
    if (!buf || cap == 0) return len + (needZero ? 1 : 0);
    copyn(buf, s, (int)cap);
    return len < cap ? len : (needZero ? len + 1 : cap);
}
H(GetModuleFileNameA)
{
    WOW64_MODULE* m = wow_module_from_handle(wow_state(), a[0]);
    char path[512];
    if (!m) ERR(126, 0);
    wow_path_out(m->path, path, sizeof(path));
    return out_string(path, P32(a[1]), a[2], FALSE);
}
H(GetModuleFileNameW)
{
    WOW64_MODULE* m = wow_module_from_handle(wow_state(), a[0]);
    char path[512];
    if (!m) ERR(126, 0);
    wow_path_out(m->path, path, sizeof(path));
    Win32_AsciiToWide(path, P32(a[1]), (int)a[2]);
    return strlen(path);
}
H(GetCommandLineA) { (void)a; return A32(wow_state()->cmdLine32); }
H(GetStartupInfoA)
{
    DWORD* s = (DWORD*)P32(a[0]);
    memset(s, 0, 68);
    s[0] = 68; s[11] = 1; *(WORD*)&s[12] = 1;               // STARTF_USESHOWWINDOW, SW_SHOWNORMAL
    s[14] = 1; s[15] = 2; s[16] = 3;
    return 0;
}

// Resources: type and name are numbers or pointers to strings
static const BYTE* res_entry(const BYTE* root, DWORD rootSize, const BYTE* dir, DWORD id)
{
    if (dir < root || dir + 16 > root + rootSize) return NULL;
    WORD named = *(const WORD*)(dir + 12), ids = *(const WORD*)(dir + 14), i;
    const DWORD* e = (const DWORD*)(dir + 16);
    if ((const BYTE*)(e + 2 * (named + ids)) > root + rootSize) return NULL;
    for (i = 0; i < named + ids; i++, e += 2)
    {
        BOOL match = FALSE;
        if (id == INVALID32) match = TRUE;                  // the first one (any language)
        else if (e[0] & 0x80000000U)
        {
            const WORD* s = (const WORD*)(root + (e[0] & 0x7FFFFFFF));
            const char* n = (id >= 0x10000U) ? (const char*)P32(id) : NULL;
            if (n && (const BYTE*)(s + 1) <= root + rootSize)
            {
                WORD k, len = s[0];
                for (k = 0; k < len && n[k] && up((BYTE)n[k]) == up(s[k + 1]); k++) ;
                match = (k == len && !n[k]) ? TRUE : FALSE;
            }
        }
        else match = (id < 0x10000U && e[0] == id) ? TRUE : FALSE;
        if (match) return root + (e[1] & 0x7FFFFFFF);
    }
    return NULL;
}
static DWORD res_id(DWORD id)
{
    // "#123" is the number 123
    if (id >= 0x10000U && *(const char*)P32(id) == '#') return (DWORD)atoi((const char*)P32(id) + 1);
    return id;
}
static const BYTE* res_find(BYTE* base, DWORD imgSize, DWORD type, DWORD name, DWORD* size, DWORD** entry)
{
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY d = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_RESOURCE];
    if (!d.VirtualAddress || (QWORD)d.VirtualAddress + d.Size > imgSize) return NULL;
    const BYTE* root = base + d.VirtualAddress;
    const BYTE* p = res_entry(root, d.Size, root, res_id(type));
    if (p) p = res_entry(root, d.Size, p, res_id(name));
    if (p) p = res_entry(root, d.Size, p, INVALID32);
    if (!p || p + 16 > root + d.Size) return NULL;
    DWORD* e = (DWORD*)p;
    if ((QWORD)e[0] + e[1] > imgSize) return NULL;
    if (size) *size = e[1];
    if (entry) *entry = e;
    return base + e[0];
}
const BYTE* wow_find_resource(WOW64_MODULE* m, DWORD type, DWORD name, DWORD* size, DWORD** entry)
{
    return (m && !m->builtin) ? res_find(m->base, m->size, type, name, size, entry) : NULL;
}
H(FindResourceA)
{
    DWORD* e = NULL;
    if (!wow_find_resource(wow_module_from_handle(wow_state(), a[0]), a[2], a[1], NULL, &e)) ERR(1814, 0);
    return A32(e);
}
H(FindResourceExA) { DWORD b[3] = { a[0], a[2], a[1] }; return h32_FindResourceA(b); }
H(LoadResource)
{
    WOW64_MODULE* m = wow_module_from_handle(wow_state(), a[0]);
    return (m && a[1]) ? A32(m->base) + *(DWORD*)P32(a[1]) : 0;
}
H(LockResource)    { return a[0]; }
H(SizeofResource)  { return a[1] ? ((DWORD*)P32(a[1]))[1] : 0; }
H(LoadStringA)
{
    DWORD size = 0;
    const WORD* p = (const WORD*)wow_find_resource(wow_module_from_handle(wow_state(), a[0]), 6, (a[1] >> 4) + 1, &size, NULL);
    const WORD* end = p + size / 2;
    char* out = (char*)P32(a[2]);
    DWORD i, n = 0;
    if (!p || !out || !a[3]) return 0;
    for (i = 0; i < (a[1] & 15) && p < end; i++) p += *p + 1;
    if (p < end)
        for (i = 0; i < *p && n < a[3] - 1; i++) out[n++] = p[i + 1] < 256 ? (char)p[i + 1] : '?';
    out[n] = '\0';
    return n;
}

// Version information
#define VER_HEAD 16
H(GetFileVersionInfoSizeA);
static BYTE* ver_load(const char* name, DWORD* size)
{
    WOW64_STATE* st = wow_state();
    WOW64_MODULE* m = wow_find_module(st, name);
    const BYTE* r = m ? wow_find_resource(m, 16, 1, size, NULL) : NULL;
    BYTE* out = NULL;
    char path[512];
    if (r)
    {
        out = (BYTE*)AllocateMemory(*size + 4);
        if (out) memcpy(out, r, (int)*size);
        return out;
    }
    // Not loaded: put the headers and the section with the resources in their places
    Win32_NormalizePath(name, path, sizeof(path));
    QWORD got = 0;
    BYTE* head = (BYTE*)AllocateMemory(4096);
    if (!head) return NULL;
    memset(head, 0, 4096);
    if (VFS_ReadFileAt(path, 0, head, 4096, &got) && WoW64_IsPE32File(head, got))
    {
        IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(head + ((IMAGE_DOS_HEADER*)head)->e_lfanew);
        IMAGE_SECTION_HEADER* s = (IMAGE_SECTION_HEADER*)((BYTE*)&nt->OptionalHeader + nt->FileHeader.SizeOfOptionalHeader);
        DWORD rva = nt->OptionalHeader.DataDirectory[2].VirtualAddress, img = nt->OptionalHeader.SizeOfImage;
        int i;
        for (i = 0; rva && i < nt->FileHeader.NumberOfSections && (BYTE*)(s + 1) <= head + 4096; i++, s++)
        {
            if (rva < s->VirtualAddress || rva - s->VirtualAddress >= s->SizeOfRawData) continue;
            if (img > 0x8000000U || (QWORD)s->VirtualAddress + s->SizeOfRawData > img) break;
            BYTE* image = (BYTE*)AllocateMemory(img);
            if (!image) break;
            memset(image, 0, (int)img);
            memcpy(image, head, 4096);
            if (VFS_ReadFileAt(path, s->PointerToRawData, image + s->VirtualAddress, s->SizeOfRawData, &got))
            {
                r = res_find(image, img, 16, 1, size, NULL);
                out = r ? (BYTE*)AllocateMemory(*size + 4) : NULL;
                if (out) memcpy(out, r, (int)*size);
            }
            FreeMemory(image);
            break;
        }
    }
    FreeMemory(head);
    return out;
}
H(GetFileVersionInfoSizeA)
{
    DWORD size = 0;
    if (a[1]) *(DWORD*)P32(a[1]) = 0;
    BYTE* p = a[0] ? ver_load(P32(a[0]), &size) : NULL;
    if (!p) ERR(1813, 0);
    FreeMemory(p);
    return size;
}
H(GetFileVersionInfoA)
{
    DWORD size = 0;
    BYTE* p = (a[0] && a[3]) ? ver_load(P32(a[0]), &size) : NULL;
    if (!p) ERR(1813, 0);
    memcpy(P32(a[3]), p, (int)(size < a[2] ? size : a[2]));
    FreeMemory(p);
    return 1;
}
// Block: WORD length, WORD value length, WORD type, name, value, children. All parts are aligned to 4 bytes.
H(VerQueryValueA)
{
    BYTE* root = (BYTE*)P32(a[0]);
    const char* path = (const char*)P32(a[1]);
    BYTE* blk = root;
    if (!root || !path) return 0;
    while (1)
    {
        WORD* w = (WORD*)blk;
        int n = 3;
        while (w[n]) n++;
        BYTE* val = root + (((BYTE*)(w + n + 1) - root + 3) & ~3);
        DWORD vlen = w[1];
        while (*path == '\\') path++;
        if (!*path)
        {
            if (w[2] == 1 && vlen)
            {
                WORD* s = (WORD*)val;
                char* o = (char*)val;                       // converted in place
                DWORD i;
                for (i = 0; i < vlen && s[i]; i++) o[i] = s[i] < 256 ? (char)s[i] : '?';
                o[i] = '\0';
                w[2] = 0; w[1] = (WORD)(i + 1);
                vlen = i + 1;
            }
            if (a[2]) *(DWORD*)P32(a[2]) = A32(val);
            if (a[3]) *(DWORD*)P32(a[3]) = vlen;
            return 1;
        }
        BYTE* child = root + ((val + (w[2] == 1 ? vlen * 2 : vlen) - root + 3) & ~3);
        BYTE* end = blk + w[0];
        for (blk = NULL; child + 6 < end && *(WORD*)child; child = root + ((child + *(WORD*)child - root + 3) & ~3))
        {
            const WORD* name = (const WORD*)child + 3;
            int k = 0;
            while (name[k] && up(name[k]) == up((BYTE)path[k])) k++;
            if (!name[k] && (!path[k] || path[k] == '\\')) { blk = child; path += k; break; }
        }
        if (!blk) return 0;
    }
}

// ============================================================================
// Files
// ============================================================================
// WideCharToMultiByte gives '?' for a character without a place in the ANSI code page. A program that makes a file name
// that way (King's Bounty: "<name of the map>.sav") would ask for "???.sav". No file can have a '?' in its name, so the
// text it was made from is remembered and put back when a file is asked for
static void lost_add(const WORD* s, int n)
{
    WOW64_STATE* st = wow_state();
    int i, k;
    while (n > 0 && !s[n - 1]) n--;
    if (n < 1 || n > 63) return;
    Lock(&st->lock);
    WORD* d = st->lostName[(st->lostNext + 63) % 64];
    for (i = 0; i < n && d[i] == s[i]; i++) ;
    if (i < n || d[n])
    {
        d = st->lostName[st->lostNext % 64];
        for (k = 0; k < n; k++) d[k] = s[k];
        d[n] = 0;
        st->lostNext = (st->lostNext + 1) % 64;
    }
    Unlock(&st->lock);
}
static const char* real_name(const char* name, char* out, int cap)
{
    WOW64_STATE* st = wow_state();
    const char* p = name;
    int i, k, from, len;
    if (!name) return name;
    while (*p && *p != '?') p++;
    if (!*p) return name;
    while (p > name && p[-1] != '\\' && p[-1] != '/') p--;
    from = (int)(p - name);
    Lock(&st->lock);
    for (i = 1; i <= 64; i++)
    {
        const WORD* w = st->lostName[(st->lostNext + 64 - i) % 64];
        for (k = 0; w[k] && (BYTE)p[k] == (w[k] < 256 ? w[k] : '?'); k++) ;
        if (!k || w[k] || (p[k] && p[k] != '.' && p[k] != '\\' && p[k] != '/')) continue;
        if (from + k * 3 + (int)strlen(p + k) + 1 > cap) continue;
        memcpy(out, name, from);
        len = (int)W64("WideCharToMultiByte", 65001, 0, w, k, out + from, cap - 1 - from, 0, 0);
        strcpy(out + from + len, p + k);
        name = out;
        break;
    }
    Unlock(&st->lock);
    return name;
}
#define REALNAME(i)  char real##i[512]; const char* name##i = real_name((const char*)P32(a[i]), real##i, sizeof(real##i))
static BOOL file_exists(const char* name)
{
    return (DWORD)W64("GetFileAttributesA", name) != INVALID32;
}
H(CreateFileA)
{
    WOW64_STATE* st = wow_state();
    REALNAME(0);
    const char* n = name0;
    if (!n || (n[0] == '\\' && n[1] == '\\')) ERR(n ? 2 : 87, INVALID32);              // devices, network
    BOOL had = (a[4] == W32_OPEN_EXISTING) ? TRUE : file_exists(n);
    if (a[4] == W32_CREATE_NEW && had) ERR(80, INVALID32);
    QWORD h = W64("CreateFileA", n, a[1], a[2], 0, a[4], a[5], 0);
    st->runOpens++;
    copyn(st->runFile, n, sizeof(st->runFile));
    if ((DWORD)h == INVALID32)
    {
        BOOL exists = file_exists(n);
        if (exists || st->fileFailLogged < 60)
        {
            st->fileFailLogged++;
            DebugLog_Write("WOW64", "NO_FILE %.200s access=0x%X mode=%d%s", n, a[1], (int)a[4], exists ? " (it exists)" : "");
        }
        ERR(exists ? 5 : 2, INVALID32);
    }
    wow_set_error((had && (a[4] == W32_CREATE_ALWAYS || a[4] == W32_OPEN_ALWAYS)) ? 183 : 0);
    return h;
}
static QWORD file_io(DWORD* a, BOOL write)
{
    DWORD done = 0;
    DWORD* ov = (DWORD*)P32(a[4]);
    struct { QWORD in, inHigh; DWORD off, offHigh; QWORD ev; } o64;
    BOOL wasFile = (a[0] >= 0x1000 && a[0] < 0x1000 + WIN32_MAX_FILES);
    if (ov)
    {
        memset(&o64, 0, sizeof(o64));
        o64.off = ov[2]; o64.offHigh = ov[3];
        if (write && wasFile) W64("SetFilePointer", a[0], ov[2], &ov[3], 0);
    }
    QWORD r;
    if (write) r = W64("WriteFile", a[0], P32(a[1]), a[2], &done, 0);
    else r = W64("ReadFile", a[0], P32(a[1]), a[2], &done, (ov && wasFile) ? (void*)&o64 : NULL);
    if (a[3]) *(DWORD*)P32(a[3]) = done;
    if (ov)
    {
        ov[0] = 0; ov[1] = done;
        if (ov[4]) W64("SetEvent", ov[4]);     // the handles of JG OS can be odd
        if (!write && (DWORD)r && a[2] && !done) { ov[0] = 0xC0000011U; ERR(38, 0); }   // end of file
    }
    if (!(DWORD)r) ERR(wasFile ? 30 : 6, 0);
    return 1;
}
H(ReadFile)  { return file_io(a, FALSE); }
H(WriteFile) { return file_io(a, TRUE); }
H(GetOverlappedResult)
{
    DWORD* ov = (DWORD*)P32(a[1]);
    if (a[2]) *(DWORD*)P32(a[2]) = ov[1];
    if (ov[0]) ERR(38, 0);
    return 1;
}
H(CloseHandle)      { return (a[0] == INVALID32 || !a[0]) ? 0 : W64("CloseHandle", a[0]); }
H(SetFilePointer)
{
    DWORD r = (DWORD)W64("SetFilePointer", a[0], a[1], P32(a[2]), a[3]);
    if (r != INVALID32) wow_set_error(0);
    return r;
}
H(GetFileSize)
{
    DWORD hi = 0, r = (DWORD)W64("GetFileSize", a[0], &hi);
    if (a[1]) *(DWORD*)P32(a[1]) = hi;
    wow_set_error(r == INVALID32 ? 6 : 0);
    return r;
}
H(GetFileType)      { return a[0] >= 1 && a[0] <= 3 ? 2 : (a[0] >= 0x1000 && a[0] < 0x1000 + WIN32_MAX_FILES) ? 1 : 0; }
H(GetFileAttributesA)
{
    REALNAME(0);
    DWORD r = a[0] ? (DWORD)W64("GetFileAttributesA", name0) : INVALID32;
    if (r == INVALID32) ERR(2, r);
    return r;
}
H(DeleteFileA)      { REALNAME(0); if (!a[0] || !(DWORD)W64("DeleteFileA", name0)) ERR(2, 0); return 1; }
H(CreateDirectoryA)
{
    if (file_exists(P32(a[0]))) ERR(183, 0);
    if (!(DWORD)W64("CreateDirectoryA", P32(a[0]), 0)) ERR(3, 0);
    return 1;
}
H(CopyFileA)
{
    if (a[2] && file_exists(P32(a[1]))) ERR(80, 0);
    if (!(DWORD)W64("CopyFileA", P32(a[0]), P32(a[1]), a[2])) ERR(2, 0);
    return 1;
}
H(MoveFileExA)
{
    REALNAME(0); REALNAME(1);
    if ((a[2] & 1) && file_exists(name1) && file_exists(name0)) W64("DeleteFileA", name1);
    if (!(DWORD)W64("MoveFileA", name0, name1)) ERR(2, 0);
    return 1;
}
H(MoveFileA)        { DWORD b[3] = { a[0], a[1], 0 }; return h32_MoveFileExA(b); }
H(FindFirstFileA)
{
    DWORD h = (DWORD)W64("FindFirstFileA", P32(a[0]), P32(a[1]));
    if (h == INVALID32) ERR(2, h);
    return h;
}
H(FindNextFileA)    { if (!(DWORD)W64("FindNextFileA", a[0], P32(a[1]))) ERR(18, 0); return 1; }
H(GetCurrentDirectoryA)
{
    char p[512];
    wow_path_out(wow_proc()->curDir, p, sizeof(p));
    int len = (int)strlen(p);
    if (len > 3 && p[len - 1] == '\\') p[len - 1] = '\0';
    return out_string(p, P32(a[1]), a[0], TRUE);
}
H(SetCurrentDirectoryA)
{
    DWORD at = a[0] ? (DWORD)W64("GetFileAttributesA", P32(a[0])) : INVALID32;
    if (at == INVALID32 || !(at & 0x10)) ERR(3, 0);
    return W64("SetCurrentDirectoryA", P32(a[0]));
}
static void full_path(const char* in, char* out, int cap)
{
    char p[512];
    char* seg[64];
    int n = 0, i, o;
    Win32_NormalizePath(in, p, sizeof(p));
    char* s = p + 2;
    while (*s && n < 64)
    {
        while (*s == '/') *s++ = '\0';
        if (!*s) break;
        seg[n++] = s;
        while (*s && *s != '/') s++;
        char keep = *s;
        *s = '\0';
        if (strcmp(seg[n - 1], ".") == 0) n--;
        else if (strcmp(seg[n - 1], "..") == 0) { n -= 2; if (n < 0) n = 0; }
        if (keep) s++;
    }
    o = 0;
    out[o++] = (char)up(p[0]); out[o++] = ':'; out[o++] = '\\'; out[o] = '\0';
    for (i = 0; i < n && o + (int)strlen(seg[i]) + 2 < cap; i++)
    {
        if (i) out[o++] = '\\';
        strcpy(out + o, seg[i]);
        o += (int)strlen(seg[i]);
    }
}
H(GetFullPathNameA)
{
    char p[512];
    if (!a[0]) return 0;
    full_path(P32(a[0]), p, sizeof(p));
    DWORD len = out_string(p, P32(a[2]), a[1], TRUE);
    if (a[3])
    {
        char* b = (char*)P32(a[2]);
        char* f = b;
        for (; b && *b; b++) if (*b == '\\') f = b + 1;
        *(DWORD*)P32(a[3]) = (f && *f) ? A32(f) : 0;
    }
    return len;
}
H(GetShortPathNameA) { return a[0] ? out_string(P32(a[0]), P32(a[1]), a[2], TRUE) : 0; }
H(SearchPathA)
{
    char p[512], full[512];
    const char* ext = (const char*)P32(a[2]);
    if (!a[1]) return 0;
    copyn(p, P32(a[1]), 400);
    if (ext && !strchr(p, '.')) strcpy(p + strlen(p), ext);
    if (!file_exists(p)) ERR(2, 0);
    full_path(p, full, sizeof(full));
    DWORD len = out_string(full, P32(a[4]), a[3], TRUE);
    if (a[5])
    {
        char* b = (char*)P32(a[4]);
        char* f = b;
        for (; b && *b; b++) if (*b == '\\') f = b + 1;
        *(DWORD*)P32(a[5]) = A32(f);
    }
    return len;
}
// File functions of 16-bit Windows
H(_lopen)
{
    static const DWORD access[4] = { 0x80000000U, 0x40000000U, 0xC0000000U, 0xC0000000U };
    DWORD b[7] = { a[0], access[a[1] & 3], 3, 0, 3, 0x80, 0 };
    return h32_CreateFileA(b);
}
H(_lcreat) { DWORD b[7] = { a[0], 0xC0000000U, 3, 0, 2, 0x80, 0 }; return h32_CreateFileA(b); }
static DWORD old_io(DWORD* a, BOOL write)
{
    DWORD done = 0;
    DWORD b[5] = { a[0], a[1], a[2], A32(&done), 0 };       // the stack is the one of the 32-bit program
    return file_io(b, write) ? done : INVALID32;
}
H(_lread)  { return old_io(a, FALSE); }
H(_lwrite) { return old_io(a, TRUE); }
H(_lclose) { return W64("CloseHandle", a[0]) ? 0 : INVALID32; }
H(_llseek) { DWORD b[4] = { a[0], a[1], 0, a[2] }; return h32_SetFilePointer(b); }
H(GetTempPathA)     { char p[512]; wow_path_out(wow_state()->exeDir, p, sizeof(p)); return out_string(p, P32(a[1]), a[0], TRUE); }
H(GetTempFileNameA)
{
    static volatile int s_n;
    const char* dir = (const char*)P32(a[0]);
    char pre[4];
    DWORD id = a[2] & 0xFFFF;
    copyn(pre, a[1] ? (const char*)P32(a[1]) : "", 4);
    int l = (int)strlen(dir);
    if (!id) id = (DWORD)((GetTickCount() + (QWORD)__sync_fetch_and_add(&s_n, 1) * 17) & 0xFFFF) | 1;
    sprintf(P32(a[3]), "%.200s%s%s%x.tmp", dir, (l && dir[l - 1] != '\\' && dir[l - 1] != '/') ? "\\" : "", pre, id);
    return id;
}
H(GetWindowsDirectoryA) { return out_string("C:\\WINDOWS", P32(a[0]), a[1], TRUE); }
H(GetSystemDirectoryA)  { return out_string("C:\\WINDOWS\\system32", P32(a[0]), a[1], TRUE); }
static DWORD drive_mask(void)
{
    int i, n = VFS_GetVolumeCount();
    DWORD m = 0;
    VFS_VOLUME_INFO v;
    for (i = 0; i < n; i++)
        if (VFS_GetVolumeInfo(i, &v) && up(v.letter) >= 'A' && up(v.letter) <= 'Z') m |= 1U << (up(v.letter) - 'A');
    return m ? m : 4;
}
H(GetLogicalDrives) { (void)a; return drive_mask(); }
H(GetLogicalDriveStringsA)
{
    DWORD m = drive_mask(), n = 0;
    int i;
    char* o = (char*)P32(a[1]);
    for (i = 0; i < 26; i++) if (m & (1U << i)) n += 4;
    if (!o || a[0] <= n) return n + 1;
    for (i = 0; i < 26; i++) if (m & (1U << i)) { *o++ = (char)('A' + i); *o++ = ':'; *o++ = '\\'; *o++ = '\0'; }
    *o = '\0';
    return n;
}
H(GetDriveTypeA)
{
    const char* p = (const char*)P32(a[0]);
    int d = up(p ? p[0] : wow_state()->exeDir[0]);
    return (d >= 'A' && d <= 'Z' && (drive_mask() & (1U << (d - 'A')))) ? 3 : 1;
}
H(GetVolumeInformationA)
{
    if (a[1] && a[2]) *(char*)P32(a[1]) = '\0';
    if (a[3]) *(DWORD*)P32(a[3]) = 0x4A474F53U;
    if (a[4]) *(DWORD*)P32(a[4]) = 255;
    if (a[5]) *(DWORD*)P32(a[5]) = 2;
    if (a[6]) copyn(P32(a[6]), "FAT32", (int)a[7]);
    return 1;
}
H(GetDiskFreeSpaceA)
{
    QWORD avail = 0, total = 0, unused = 0;
    if (!W64("GetDiskFreeSpaceExA", P32(a[0]), &avail, &total, &unused)) ERR(3, 0);
    avail /= 32768; total /= 32768;                          // at most just below 2 GB, old programs use 32-bit numbers
    if (a[1]) *(DWORD*)P32(a[1]) = 64;
    if (a[2]) *(DWORD*)P32(a[2]) = 512;
    if (a[3]) *(DWORD*)P32(a[3]) = (DWORD)(avail < 60000 ? avail : 60000);
    if (a[4]) *(DWORD*)P32(a[4]) = (DWORD)(total < 65000 ? total : 65000);
    return 1;
}
H(GetDiskFreeSpaceExA)
{
    QWORD avail = 0, total = 0, unused = 0;
    if (!W64("GetDiskFreeSpaceExA", P32(a[0]), &avail, &total, &unused)) ERR(3, 0);
    if (a[1]) *(QWORD*)P32(a[1]) = avail;
    if (a[2]) *(QWORD*)P32(a[2]) = total;
    if (a[3]) *(QWORD*)P32(a[3]) = avail;
    return 1;
}
// Files stay in memory while they are mapped: a mapping of a large file is a copy
H(CreateFileMappingA) { QWORD h = W64("CreateFileMappingA", a[0] == INVALID32 ? ~0ULL : (QWORD)a[0], 0, a[2], a[3], a[4], P32(a[5])); if (!h) ERR(8, 0); wow_set_error(0); return h; }

// ============================================================================
// Time
// ============================================================================
static QWORD to_filetime(const W32_SYSTEMTIME* s)
{
    int y = s->wYear, m = s->wMonth;
    if (m <= 2) { y--; m += 12; }
    QWORD days = 365ULL * y + y / 4 - y / 100 + y / 400 + (153 * (m - 3) + 2) / 5 + s->wDay - 1 - 584694ULL;   // since 1601-01-01
    return ((((days * 24 + s->wHour) * 60 + s->wMinute) * 60 + s->wSecond) * 1000 + s->wMilliseconds) * 10000ULL;
}
static void from_filetime(QWORD t, W32_SYSTEMTIME* s)
{
    QWORD ms = t / 10000ULL, days = ms / 86400000ULL;
    DWORD r = (DWORD)(ms % 86400000ULL);
    s->wMilliseconds = (WORD)(r % 1000); r /= 1000;
    s->wSecond = (WORD)(r % 60); r /= 60;
    s->wMinute = (WORD)(r % 60); s->wHour = (WORD)(r / 60);
    s->wDayOfWeek = (WORD)((days + 1) % 7);
    QWORD z = days + 584694ULL, era = z / 146097, doe = z % 146097;
    QWORD yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    QWORD mp = (5 * doy + 2) / 153, m = mp < 10 ? mp + 3 : mp - 9;
    s->wDay = (WORD)(doy - (153 * mp + 2) / 5 + 1);
    s->wMonth = (WORD)m;
    s->wYear = (WORD)(yoe + era * 400 + (m <= 2));
}
H(GetSystemTimeAsFileTime) { W32_SYSTEMTIME s; W64("GetLocalTime", &s); *(QWORD*)P32(a[0]) = to_filetime(&s); return 0; }
H(SystemTimeToFileTime)    { *(QWORD*)P32(a[1]) = to_filetime(P32(a[0])); return 1; }
H(FileTimeToSystemTime)    { from_filetime(*(QWORD*)P32(a[0]), P32(a[1])); return 1; }
H(FileTimeToLocalFileTime) { *(QWORD*)P32(a[1]) = *(QWORD*)P32(a[0]); return 1; }
H(CompareFileTime)         { QWORD x = *(QWORD*)P32(a[0]), y = *(QWORD*)P32(a[1]); return x < y ? (QWORD)-1 : x > y; }
H(FileTimeToDosDateTime)
{
    W32_SYSTEMTIME s;
    from_filetime(*(QWORD*)P32(a[0]), &s);
    *(WORD*)P32(a[1]) = (WORD)(((s.wYear - 1980) << 9) | (s.wMonth << 5) | s.wDay);
    *(WORD*)P32(a[2]) = (WORD)((s.wHour << 11) | (s.wMinute << 5) | (s.wSecond / 2));
    return 1;
}
H(DosDateTimeToFileTime)
{
    W32_SYSTEMTIME s;
    memset(&s, 0, sizeof(s));
    s.wYear = (WORD)(1980 + ((a[0] >> 9) & 127)); s.wMonth = (WORD)((a[0] >> 5) & 15); s.wDay = (WORD)(a[0] & 31);
    s.wHour = (WORD)((a[1] >> 11) & 31); s.wMinute = (WORD)((a[1] >> 5) & 63); s.wSecond = (WORD)((a[1] & 31) * 2);
    *(QWORD*)P32(a[2]) = to_filetime(&s);
    return 1;
}
H(GetFileTime)
{
    // The file systems do not give the time of a file to programs: all files are from the same day
    W32_SYSTEMTIME s = { 2009, 1, 3, 21, 12, 0, 0, 0 };
    int i;
    for (i = 1; i < 4; i++) if (a[i]) *(QWORD*)P32(a[i]) = to_filetime(&s);
    return 1;
}
H(GetTimeZoneInformation) { memset(P32(a[0]), 0, 172); return 0; }
static DWORD date_time(DWORD* a, BOOL date)
{
    W32_SYSTEMTIME now, *s = (W32_SYSTEMTIME*)P32(a[2]);
    char t[32];
    if (!s) { W64("GetLocalTime", &now); s = &now; }
    if (date) sprintf(t, "%d/%d/%d", s->wMonth, s->wDay, s->wYear);
    else wow_format(t, sizeof(t), "%d:%02d:%02d", (DWORD[]){ s->wHour, s->wMinute, s->wSecond });
    if (!a[5]) return (DWORD)strlen(t) + 1;
    copyn(P32(a[4]), t, (int)a[5]);
    return (DWORD)strlen(P32(a[4])) + 1;
}
H(GetDateFormatA) { return date_time(a, TRUE); }
H(GetTimeFormatA) { return date_time(a, FALSE); }
H(CrtTime)        { W32_SYSTEMTIME s; W64("GetLocalTime", &s); DWORD t = (DWORD)(to_filetime(&s) / 10000000ULL - 11644473600ULL); if (a[0]) *(DWORD*)P32(a[0]) = t; return t; }

// ============================================================================
// System information
// ============================================================================
H(GetVersion)       { (void)a; return 0x0A280105U; }       // Windows XP
H(GetVersionExA)
{
    DWORD* v = (DWORD*)P32(a[0]);
    DWORD size = v[0];
    if (size < 148) return 0;
    memset(v + 1, 0, (int)size - 4);
    v[1] = 5; v[2] = 1; v[3] = 2600; v[4] = 2;
    strcpy((char*)(v + 5), "Service Pack 2");
    if (size >= 156) { ((WORD*)v)[74] = 2; ((BYTE*)v)[154] = 1; }
    return 1;
}
H(GetSystemInfo)
{
    DWORD* s = (DWORD*)P32(a[0]);
    memset(s, 0, 36);
    s[1] = 4096; s[2] = 0x10000; s[3] = 0x7FFEFFFF; s[4] = 1; s[5] = 1; s[6] = 586; s[7] = 65536;
    s[8] = 6 | (0x0F00U << 16);
    return 0;
}
H(GlobalMemoryStatusEx)
{
    static const DWORD v[14] = { 0x3FF00000U, 0, 0x20000000U, 0, 0x7FF00000U, 0, 0x40000000U, 0, 0x7FFE0000U, 0, 0x60000000U, 0, 0, 0 };
    DWORD* m = (DWORD*)P32(a[0]);
    m[1] = 40;
    memcpy(m + 2, v, sizeof(v));
    return 1;
}
H(GlobalMemoryStatus)
{
    DWORD* m = (DWORD*)P32(a[0]);
    m[0] = 32; m[1] = 40;
    m[2] = 0x3FF00000U; m[3] = 0x20000000U; m[4] = 0x7FF00000U; m[5] = 0x40000000U; m[6] = 0x7FFE0000U; m[7] = 0x60000000U;
    return 0;
}
H(GetComputerNameA) { copyn(P32(a[0]), "JGOS-PC", (int)*(DWORD*)P32(a[1])); *(DWORD*)P32(a[1]) = 7; return 1; }
H(GetUserNameA)     { copyn(P32(a[0]), "JGUser", (int)*(DWORD*)P32(a[1])); *(DWORD*)P32(a[1]) = 7; return 1; }
H(GetEnvironmentStrings) { (void)a; return A32(wow_state()->envA); }
H(GetEnvironmentVariableA)
{
    DWORD n = (DWORD)W64("GetEnvironmentVariableA", P32(a[0]), P32(a[1]), a[2]);
    if (!n) ERR(203, 0);
    return n < a[2] ? n : n + 1;
}
H(ExpandEnvironmentStringsA) { return out_string(P32(a[0]), P32(a[1]), a[2], TRUE) + 1; }
H(MulDiv)
{
    if (!a[2]) return (QWORD)-1;
    long long p = (long long)(int)a[0] * (int)a[1], d = (int)a[2];
    long long h = (d < 0 ? -d : d) / 2;
    return (QWORD)((p < 0 ? p - h : p + h) / d);
}
H(FormatMessageA)
{
    char t[48];
    sprintf(t, "Error %d", (int)a[2]);
    if (a[0] & 0x100)
    {
        char* p = (char*)wow_heap_alloc(wow_state(), 64, TRUE);
        if (!p) return 0;
        strcpy(p, t);
        *(DWORD*)P32(a[4]) = A32(p);
        return strlen(t);
    }
    if (a[0] & 0x400) { copyn(P32(a[4]), P32(a[1]), (int)a[5]); return strlen(P32(a[4])); }
    return out_string(t, P32(a[4]), a[5], FALSE);
}
H(OutputDebugStringA) { if (a[0]) DebugLog_Write("WOW64", "DBG %.180s", (const char*)P32(a[0])); return 0; }
H(SetUnhandledExceptionFilter) { WOW64_STATE* st = wow_state(); DWORD o = st->unhandledFilter; st->unhandledFilter = a[0]; return o; }

// ============================================================================
// Strings and languages
// ============================================================================
H(lstrcpyA)   { char* d = (char*)P32(a[0]); const char* s = (const char*)P32(a[1]); if (!d || !s) return 0; strcpy(d, s); return a[0]; }
H(lstrcpynA)  { if (!a[0] || !a[1]) return 0; copyn(P32(a[0]), P32(a[1]), (int)a[2]); return a[0]; }
H(lstrcatA)   { char* d = (char*)P32(a[0]); const char* s = (const char*)P32(a[1]); if (!d || !s) return 0; strcpy(d + strlen(d), s); return a[0]; }
H(lstrlenA)   { return a[0] ? strlen(P32(a[0])) : 0; }
H(lstrcmpiA)  { if (!a[0] || !a[1]) return a[0] ? 1 : a[1] ? (QWORD)-1 : 0; return (QWORD)(long)wow_stricmp(P32(a[0]), P32(a[1])); }
H(lstrcmpA)   { if (!a[0] || !a[1]) return a[0] ? 1 : a[1] ? (QWORD)-1 : 0; int r = strcmp(P32(a[0]), P32(a[1])); return (QWORD)(long)r; }
H(strnicmp)
{
    const char *x = (const char*)P32(a[0]), *y = (const char*)P32(a[1]);
    DWORD i;
    for (i = 0; i < a[2]; i++)
    {
        int d = up((BYTE)x[i]) - up((BYTE)y[i]);
        if (d || !x[i]) return (QWORD)(long)d;
    }
    return 0;
}
H(CharUpperA)
{
    if (a[0] < 0x10000U) return (DWORD)up((int)a[0]);
    char* p;
    for (p = (char*)P32(a[0]); *p; p++) *p = (char)up((BYTE)*p);
    return a[0];
}
H(CharLowerA)
{
    char* p;
    if (a[0] < 0x10000U) return (a[0] >= 'A' && a[0] <= 'Z') ? a[0] + 32 : a[0];
    for (p = (char*)P32(a[0]); *p; p++) if (*p >= 'A' && *p <= 'Z') *p += 32;
    return a[0];
}
H(CharUpperBuffA) { DWORD i; char* p = (char*)P32(a[0]); for (i = 0; i < a[1]; i++) p[i] = (char)up((BYTE)p[i]); return a[1]; }
H(CharLowerBuffA) { DWORD i; char* p = (char*)P32(a[0]); for (i = 0; i < a[1]; i++) if (p[i] >= 'A' && p[i] <= 'Z') p[i] += 32; return a[1]; }
H(CharNextA)      { return *(char*)P32(a[0]) ? a[0] + 1 : a[0]; }
H(CharPrevA)      { return a[1] > a[0] ? a[1] - 1 : a[0]; }
H(CharToOemA)     { strcpy(P32(a[1]), P32(a[0])); return 1; }
static BOOL is_alpha(DWORD c) { return (c | 32) >= 'a' && (c | 32) <= 'z' && c < 128; }
H(IsCharAlphaA)        { return is_alpha(a[0] & 255); }
H(IsCharAlphaNumericA) { DWORD c = a[0] & 255; return is_alpha(c) || (c >= '0' && c <= '9'); }
H(IsCharUpperA)        { DWORD c = a[0] & 255; return c >= 'A' && c <= 'Z'; }
H(IsCharLowerA)        { DWORD c = a[0] & 255; return c >= 'a' && c <= 'z'; }

static WORD char_type(BYTE c)
{
    WORD t = 0;
    if (c < 0x20 || c == 0x7F) t |= 0x20;
    if (c == ' ' || (c >= 9 && c <= 13)) t |= 8;
    if (c == ' ' || c == 9) t |= 0x40;
    if (c >= '0' && c <= '9') t |= 4 | 0x80;
    if (is_alpha(c)) t |= 0x100 | (c < 'a' ? 1 : 2) | (((c | 32) <= 'f') ? 0x80 : 0);
    if (c > 0x20 && c < 0x7F && !(t & 0x104)) t |= 0x10;
    return t;
}
// GetStringTypeA(locale, type, text, count, out), GetStringTypeExA is the same
H(GetStringTypeA)
{
    const BYTE* s = (const BYTE*)P32(a[2]);
    WORD* o = (WORD*)P32(a[4]);
    int n = (int)a[3], i;
    if (!s || !o) return 0;
    if (n < 0) n = (int)strlen((const char*)s) + 1;
    for (i = 0; i < n; i++) o[i] = (a[1] == 1) ? char_type(s[i]) : 0;
    return 1;
}
H(LCMapStringA)
{
    const char* s = (const char*)P32(a[2]);
    char* o = (char*)P32(a[4]);
    int n = (int)a[3], i;
    if (!s) return 0;
    if (n < 0) n = (int)strlen(s) + 1;
    if (!a[5]) return (QWORD)n;
    if (n > (int)a[5]) ERR(122, 0);
    for (i = 0; i < n; i++)
    {
        char c = s[i];
        if ((a[1] & 0x100) && c >= 'A' && c <= 'Z') c += 32;
        else if (a[1] & 0x200) c = (char)up((BYTE)c);
        o[i] = c;
    }
    return (QWORD)n;
}
H(CompareStringA)
{
    const char *x = (const char*)P32(a[2]), *y = (const char*)P32(a[4]);
    int nx = (int)a[3], ny = (int)a[5], i;
    if (!x || !y) return 0;
    if (nx < 0) nx = (int)strlen(x);
    if (ny < 0) ny = (int)strlen(y);
    for (i = 0; i < nx && i < ny; i++)
    {
        int cx = (BYTE)x[i], cy = (BYTE)y[i];
        if (a[1] & 1) { cx = up(cx); cy = up(cy); }
        if (cx != cy) return cx < cy ? 1 : 3;
    }
    return nx == ny ? 2 : nx < ny ? 1 : 3;
}
H(GetLocaleInfoA)
{
    static const struct { WORD id; const char* s; } t[] = {
        { 1, "0409" }, { 2, "English (United States)" }, { 3, "ENU" }, { 4, "English" }, { 5, "1" }, { 6, "United States" },
        { 7, "USA" }, { 9, "0409" }, { 0xA, "1" }, { 0xB, "437" }, { 0xC, "," }, { 0xE, "." }, { 0xF, "," }, { 0x10, "3;0" },
        { 0x11, "2" }, { 0x12, "1" }, { 0x14, "$" }, { 0x1D, "/" }, { 0x1E, ":" }, { 0x1F, "M/d/yyyy" }, { 0x20, "dddd, MMMM dd, yyyy" },
        { 0x21, "0" }, { 0x23, "0" }, { 0x28, "AM" }, { 0x29, "PM" }, { 0x59, "en" }, { 0x5A, "US" }, { 0x1001, "English" },
        { 0x1002, "United States" }, { 0x1003, "h:mm:ss tt" }, { 0x1004, "1252" }, { 0, NULL } };
    int i;
    DWORD id = a[1] & 0xFFFF;
    for (i = 0; t[i].s && t[i].id != id; i++) ;
    if (!t[i].s) ERR(1004, 0);
    if (a[1] & 0x20000000U) { if (a[3] >= 4) *(DWORD*)P32(a[2]) = (DWORD)atoi(t[i].s); return 4; }
    DWORD len = (DWORD)strlen(t[i].s) + 1;
    if (!a[3]) return len;
    copyn(P32(a[2]), t[i].s, (int)a[3]);
    return len <= a[3] ? len : 0;
}
H(LangId)     { (void)a; return 0x0409; }
H(GetACP)     { (void)a; return 1252; }
H(GetOEMCP)   { (void)a; return 437; }
H(GetCPInfo)  { DWORD* p = (DWORD*)P32(a[1]); memset(p, 0, 20); p[0] = 1; ((BYTE*)p)[4] = '?'; return 1; }
H(MultiByteToWideChar)
{
    const BYTE* s = (const BYTE*)P32(a[2]);
    int n = (int)a[3], i;
    WORD* o = (WORD*)P32(a[4]);
    if (!s) return 0;
    if (a[0] == 65001) return W64("MultiByteToWideChar", a[0], a[1], s, a[3], o, a[5]);
    if (n < 0) n = (int)strlen((const char*)s) + 1;
    if (!a[5]) return (QWORD)n;
    if (n > (int)a[5]) ERR(122, 0);
    for (i = 0; i < n; i++) o[i] = s[i];                    // bytes above 0x7F come back unchanged
    return (QWORD)n;
}
H(WideCharToMultiByte)
{
    const WORD* s = (const WORD*)P32(a[2]);
    int n = (int)a[3], i;
    BYTE* o = (BYTE*)P32(a[4]);
    if (!s) return 0;
    if (a[0] == 65001) return W64("WideCharToMultiByte", a[0], a[1], s, a[3], o, a[5], 0, 0);
    if (n < 0) { for (n = 0; s[n]; n++) ; n++; }
    if (a[7]) *(DWORD*)P32(a[7]) = 0;
    if (!a[5]) return (QWORD)n;
    if (n > (int)a[5]) ERR(122, 0);
    BOOL lost = FALSE;
    for (i = 0; i < n; i++) { if (s[i] >= 256) lost = TRUE; o[i] = s[i] < 256 ? (BYTE)s[i] : '?'; }
    if (lost) lost_add(s, n);
    return (QWORD)n;
}

// Settings files: [section] and key=value lines
static char* ini_load(const char* name)
{
    char p[512];
    QWORD size, got = 0;
    Win32_NormalizePath(name, p, sizeof(p));
    size = VFS_GetFileSize(p);
    char* t = (size && size < 1024 * 1024) ? (char*)AllocateMemory(size + 1) : NULL;
    if (!t) return NULL;
    if (!VFS_ReadFile(p, t, size, &got)) { FreeMemory(t); return NULL; }
    t[got] = '\0';
    return t;
}
static const char* ini_find(const char* t, const char* sec, const char* key, int* len)
{
    BOOL in = FALSE;
    int sl = (int)strlen(sec), kl = (int)strlen(key), i;
    while (t && *t)
    {
        const char* e = t;
        while (*e && *e != '\r' && *e != '\n') e++;
        while (*t == ' ' || *t == '\t') t++;
        if (*t == '[')
        {
            for (i = 0; i < sl && up((BYTE)t[1 + i]) == up((BYTE)sec[i]); i++) ;
            in = (i == sl && t[1 + i] == ']') ? TRUE : FALSE;
        }
        else if (in)
        {
            for (i = 0; i < kl && up((BYTE)t[i]) == up((BYTE)key[i]); i++) ;
            const char* v = t + i;
            while (*v == ' ' || *v == '\t') v++;
            if (i == kl && *v == '=')
            {
                v++;
                while (*v == ' ' || *v == '\t') v++;
                while (e > v && (e[-1] == ' ' || e[-1] == '\t')) e--;
                if (e - v >= 2 && *v == '"' && e[-1] == '"') { v++; e--; }
                *len = (int)(e - v);
                return v;
            }
        }
        t = e;
        while (*t == '\r' || *t == '\n') t++;
    }
    return NULL;
}
H(GetPrivateProfileStringA)
{
    char* t = (a[5] && a[0] && a[1]) ? ini_load(P32(a[5])) : NULL;
    int len = 0;
    const char* v = t ? ini_find(t, P32(a[0]), P32(a[1]), &len) : NULL;
    char* o = (char*)P32(a[3]);
    if (!v) { v = a[2] ? (const char*)P32(a[2]) : ""; len = (int)strlen(v); }
    if (len > (int)a[4] - 1) len = (int)a[4] - 1;
    if (len < 0) len = 0;
    if (a[4]) { memcpy(o, v, len); o[len] = '\0'; }
    if (t) FreeMemory(t);
    return (QWORD)len;
}
H(GetProfileIntA) { return a[2]; }
H(GetPrivateProfileIntA)
{
    char* t = a[3] ? ini_load(P32(a[3])) : NULL;
    int len = 0;
    const char* v = t ? ini_find(t, P32(a[0]), P32(a[1]), &len) : NULL;
    DWORD r = v ? (DWORD)atoi(v) : a[2];
    if (t) FreeMemory(t);
    return r;
}

// ============================================================================
// Registry: kept in JGREG.DAT in the folder of the program
// ============================================================================
#define REG_FILE     "JGREG.DAT"
#define REG_MAGIC    0x3147524AU
#define REG_KEY      0xFFFFFFFFU
#define HKEY_BASE    0x71000000U

static WOW64_REGVAL* reg_get(WOW64_STATE* st, const char* key, const char* name, DWORD keyType)
{
    WOW64_REGVAL* v;
    for (v = st->reg; v; v = v->next)
        if ((v->type == REG_KEY) == (keyType == REG_KEY) && wow_stricmp(v->key, key) == 0 && wow_stricmp(v->name, name) == 0) return v;
    return NULL;
}
static void reg_remove(WOW64_STATE* st, WOW64_REGVAL* v)
{
    WOW64_REGVAL** p;
    for (p = &st->reg; *p; p = &(*p)->next)
        if (*p == v) { *p = v->next; FreeMemory(v); st->regDirty = TRUE; return; }
}
static BOOL reg_put(WOW64_STATE* st, const char* key, const char* name, DWORD type, const void* data, DWORD len)
{
    WOW64_REGVAL* v = reg_get(st, key, name, type);
    WOW64_REGVAL* n = (WOW64_REGVAL*)AllocateMemory(sizeof(WOW64_REGVAL) + len);
    WOW64_REGVAL** p;
    if (!n) return FALSE;
    memset(n, 0, sizeof(*n));
    copyn(n->key, key, sizeof(n->key));
    copyn(n->name, name, sizeof(n->name));
    n->type = type; n->len = len;
    if (len) memcpy(n->data, data, (int)len);
    if (v) reg_remove(st, v);
    for (p = &st->reg; *p; p = &(*p)->next) ;
    *p = n;
    st->regDirty = TRUE;
    return TRUE;
}
static BOOL reg_has_key(WOW64_STATE* st, const char* key)
{
    WOW64_REGVAL* v;
    int n = (int)strlen(key), i;
    for (v = st->reg; v; v = v->next)
    {
        for (i = 0; i < n && up((BYTE)v->key[i]) == up((BYTE)key[i]); i++) ;
        if (i == n && (!v->key[n] || v->key[n] == '\\')) return TRUE;
    }
    return FALSE;
}
static void reg_save(WOW64_STATE* st)
{
    WOW64_REGVAL* v;
    DWORD size = 8;
    char path[600];
    if (!st->regDirty) return;
    for (v = st->reg; v; v = v->next) size += 16 + (DWORD)strlen(v->key) + (DWORD)strlen(v->name) + v->len;
    BYTE* b = (BYTE*)AllocateMemory(size);
    if (!b) return;
    DWORD* h = (DWORD*)b;
    h[0] = REG_MAGIC; h[1] = size;
    BYTE* o = b + 8;
    for (v = st->reg; v; v = v->next)
    {
        DWORD r[4] = { (DWORD)strlen(v->key), (DWORD)strlen(v->name), v->type, v->len };
        memcpy(o, r, 16); o += 16;
        memcpy(o, v->key, (int)r[0]); o += r[0];
        memcpy(o, v->name, (int)r[1]); o += r[1];
        memcpy(o, v->data, (int)r[3]); o += r[3];
    }
    sprintf(path, "%.500s%s", st->exeDir, REG_FILE);
    if (VFS_WriteFile(path, b, size)) st->regDirty = FALSE;
    FreeMemory(b);
}
static void reg_load(WOW64_STATE* st)
{
    static const char* const keys[] = { "HKLM\\SOFTWARE\\Blizzard Entertainment\\Starcraft", "HKCU\\SOFTWARE\\Blizzard Entertainment\\Starcraft" };
    char path[600], exe[512];
    QWORD size, got = 0;
    if (st->regLoaded) return;
    st->regLoaded = TRUE;
    sprintf(path, "%.500s%s", st->exeDir, REG_FILE);
    size = VFS_GetFileSize(path);
    if (size >= 8 && size < 4 * 1024 * 1024)
    {
        BYTE* b = (BYTE*)AllocateMemory(size);
        if (b && VFS_ReadFile(path, b, size, &got) && got == size && *(DWORD*)b == REG_MAGIC && ((DWORD*)b)[1] == size)
        {
            QWORD at = 8;
            while (at + 16 <= size)
            {
                DWORD r[4];
                char key[256], name[128];
                memcpy(r, b + at, 16); at += 16;
                if (r[0] >= sizeof(key) || r[1] >= sizeof(name) || r[3] > size || at + r[0] + r[1] + r[3] > size) break;
                memcpy(key, b + at, (int)r[0]); key[r[0]] = '\0'; at += r[0];
                memcpy(name, b + at, (int)r[1]); name[r[1]] = '\0'; at += r[1];
                reg_put(st, key, name, r[2], b + at, r[3]); at += r[3];
            }
        }
        if (b) FreeMemory(b);
    }
    // The game asks the registry where it is installed; it runs from the folder it was copied to
    int i, n;
    for (i = 0; i < 2; i++)
    {
        wow_path_out(st->exeDir, exe, sizeof(exe));
        n = (int)strlen(exe);
        if (n > 3 && exe[n - 1] == '\\') exe[n - 1] = '\0';
        reg_put(st, keys[i], "InstallPath", 1, exe, (DWORD)strlen(exe) + 1);
        wow_path_out(st->mods[0].path, exe, sizeof(exe));
        reg_put(st, keys[i], "Program", 1, exe, (DWORD)strlen(exe) + 1);
        if (!reg_get(st, keys[i], "Brood War", 1)) reg_put(st, keys[i], "Brood War", 1, "y", 2);
    }
    st->regDirty = FALSE;
}
static BOOL reg_path(WOW64_STATE* st, DWORD h, const char* sub, char* out)
{
    static const char* const roots[] = { "HKCR", "HKCU", "HKLM", "HKU", "HKPD", "HKCC" };
    const char* base;
    int n, i;
    if (h >= 0x80000000U && h <= 0x80000005U) base = roots[h - 0x80000000U];
    else if (h >= HKEY_BASE && h < HKEY_BASE + 64 && st->regUsed[h - HKEY_BASE]) base = st->regOpen[h - HKEY_BASE];
    else return FALSE;
    copyn(out, base, 256);
    n = (int)strlen(out);
    if (sub && *sub)
    {
        out[n++] = '\\';
        for (i = 0; sub[i] && n < 255; i++) if (!(sub[i] == '\\' && out[n - 1] == '\\')) out[n++] = sub[i];
        while (n && out[n - 1] == '\\') n--;
        out[n] = '\0';
    }
    return TRUE;
}
static DWORD reg_handle(WOW64_STATE* st, const char* path)
{
    DWORD i;
    for (i = 0; i < 64; i++)
        if (!st->regUsed[i]) { st->regUsed[i] = 1; strcpy(st->regOpen[i], path); return HKEY_BASE + i; }
    return 0;
}
static DWORD reg_open(DWORD h, DWORD sub, DWORD out, BOOL create, DWORD disp)
{
    WOW64_STATE* st = wow_state();
    char path[256];
    DWORD r = 0;
    Lock(&st->lock);
    reg_load(st);
    if (!out || !reg_path(st, h, P32(sub), path)) r = 6;
    else
    {
        BOOL has = (h >= 0x80000000U && (!sub || !*(char*)P32(sub))) ? TRUE : reg_has_key(st, path);
        if (!has && create) reg_put(st, path, "", REG_KEY, NULL, 0);
        if (!has && !create) r = 2;
        else if (!(*(DWORD*)P32(out) = reg_handle(st, path))) r = 8;
        if (disp) *(DWORD*)P32(disp) = has ? 2 : 1;
    }
    Unlock(&st->lock);
    return r;
}
H(RegOpenKeyA)     { return reg_open(a[0], a[1], a[2], FALSE, 0); }
H(RegOpenKeyExA)   { return reg_open(a[0], a[1], a[4], FALSE, 0); }
H(RegCreateKeyA)   { return reg_open(a[0], a[1], a[2], TRUE, 0); }
H(RegCreateKeyExA) { return reg_open(a[0], a[1], a[7], TRUE, a[8]); }
H(RegCloseKey)
{
    WOW64_STATE* st = wow_state();
    Lock(&st->lock);
    if (a[0] >= HKEY_BASE && a[0] < HKEY_BASE + 64) st->regUsed[a[0] - HKEY_BASE] = 0;
    reg_save(st);
    Unlock(&st->lock);
    return 0;
}
H(RegFlushKey)     { WOW64_STATE* st = wow_state(); (void)a; Lock(&st->lock); reg_save(st); Unlock(&st->lock); return 0; }
static DWORD reg_out(const WOW64_REGVAL* v, DWORD type, DWORD data, DWORD cb)
{
    DWORD cap = cb ? *(DWORD*)P32(cb) : 0;
    if (type) *(DWORD*)P32(type) = v->type;
    if (cb) *(DWORD*)P32(cb) = v->len;
    if (!data) return 0;
    if (cap < v->len) return 234;
    memcpy(P32(data), v->data, (int)v->len);
    return 0;
}
H(RegQueryValueExA)
{
    WOW64_STATE* st = wow_state();
    char path[256];
    DWORD r = 2;
    Lock(&st->lock);
    reg_load(st);
    if (!reg_path(st, a[0], NULL, path)) r = 6;
    else
    {
        WOW64_REGVAL* v = reg_get(st, path, a[1] ? (const char*)P32(a[1]) : "", 0);
        if (v) r = reg_out(v, a[3], a[4], a[5]);
    }
    Unlock(&st->lock);
    return r;
}
H(RegQueryValueA)
{
    DWORD k = 0, r = reg_open(a[0], a[1], A32(&k), FALSE, 0);
    if (r) return r;
    DWORD q[6] = { k, 0, 0, 0, a[2], a[3] };
    r = h32_RegQueryValueExA(q);
    h32_RegCloseKey(&k);
    return r;
}
H(RegSetValueExA)
{
    WOW64_STATE* st = wow_state();
    char path[256];
    DWORD r = 6;
    Lock(&st->lock);
    reg_load(st);
    if (reg_path(st, a[0], NULL, path))
        r = reg_put(st, path, a[1] ? (const char*)P32(a[1]) : "", a[3], P32(a[4]), a[4] ? a[5] : 0) ? 0 : 8;
    Unlock(&st->lock);
    return r;
}
H(RegDeleteValueA)
{
    WOW64_STATE* st = wow_state();
    char path[256];
    DWORD r = 6;
    Lock(&st->lock);
    reg_load(st);
    if (reg_path(st, a[0], NULL, path))
    {
        WOW64_REGVAL* v = reg_get(st, path, a[1] ? (const char*)P32(a[1]) : "", 0);
        r = v ? 0 : 2;
        if (v) reg_remove(st, v);
    }
    Unlock(&st->lock);
    return r;
}
H(RegDeleteKeyA)
{
    WOW64_STATE* st = wow_state();
    WOW64_REGVAL *v, *n;
    char path[256];
    DWORD r = 6;
    Lock(&st->lock);
    reg_load(st);
    if (a[1] && reg_path(st, a[0], P32(a[1]), path))
        for (r = 2, v = st->reg; v; v = n)
        {
            n = v->next;
            if (wow_stricmp(v->key, path) == 0) { reg_remove(st, v); r = 0; }
        }
    Unlock(&st->lock);
    return r;
}
H(RegEnumValueA)
{
    WOW64_STATE* st = wow_state();
    WOW64_REGVAL* v;
    char path[256];
    DWORD r = 6, i = 0;
    Lock(&st->lock);
    reg_load(st);
    if (reg_path(st, a[0], NULL, path))
        for (r = 259, v = st->reg; v; v = v->next)
        {
            if (v->type == REG_KEY || wow_stricmp(v->key, path) != 0 || i++ != a[1]) continue;
            DWORD len = (DWORD)strlen(v->name);
            if (*(DWORD*)P32(a[3]) <= len) { r = 234; break; }
            strcpy(P32(a[2]), v->name);
            *(DWORD*)P32(a[3]) = len;
            r = reg_out(v, a[5], a[6], a[7]);
            break;
        }
    Unlock(&st->lock);
    return r;
}
// Name of sub key number index. Returns its length, or 0 if there is none
static DWORD reg_subkey(WOW64_STATE* st, const char* path, DWORD index, char* out)
{
    WOW64_REGVAL *v, *w;
    int n = (int)strlen(path), i, k;
    for (v = st->reg; v; v = v->next)
    {
        for (i = 0; i < n && up((BYTE)v->key[i]) == up((BYTE)path[i]); i++) ;
        if (i < n || v->key[n] != '\\') continue;
        for (k = n + 1; v->key[k] && v->key[k] != '\\'; k++) ;
        for (w = st->reg; w != v; w = w->next)                       // counted before?
        {
            for (i = 0; i < k && up((BYTE)w->key[i]) == up((BYTE)v->key[i]); i++) ;
            if (i == k && (!w->key[k] || w->key[k] == '\\')) break;
        }
        if (w != v || index-- != 0) continue;
        memcpy(out, v->key + n + 1, k - n - 1);
        out[k - n - 1] = '\0';
        return (DWORD)(k - n - 1);
    }
    return 0;
}
static DWORD reg_enum(DWORD h, DWORD index, DWORD out, DWORD cap, DWORD* len)
{
    WOW64_STATE* st = wow_state();
    char path[256], name[256];
    DWORD r = 6, n;
    Lock(&st->lock);
    reg_load(st);
    if (reg_path(st, h, NULL, path))
    {
        n = reg_subkey(st, path, index, name);
        r = !n ? 259 : n >= cap ? 234 : 0;
        if (!r) { strcpy(P32(out), name); if (len) *len = n; }
    }
    Unlock(&st->lock);
    return r;
}
H(RegEnumKeyA)   { return reg_enum(a[0], a[1], a[2], a[3], NULL); }
H(RegEnumKeyExA) { DWORD* len = (DWORD*)P32(a[3]); return reg_enum(a[0], a[1], a[2], *len, len); }
H(RegQueryInfoKeyA)
{
    WOW64_STATE* st = wow_state();
    WOW64_REGVAL* v;
    char path[256], name[256];
    DWORD r = 6, keys = 0, maxKey = 0, vals = 0, maxName = 0, maxData = 0, n;
    int i;
    Lock(&st->lock);
    reg_load(st);
    if (reg_path(st, a[0], NULL, path))
    {
        r = 0;
        while ((n = reg_subkey(st, path, keys, name)) != 0) { keys++; if (n > maxKey) maxKey = n; }
        for (v = st->reg; v; v = v->next)
            if (v->type != REG_KEY && wow_stricmp(v->key, path) == 0)
            {
                vals++;
                if (strlen(v->name) > maxName) maxName = (DWORD)strlen(v->name);
                if (v->len > maxData) maxData = v->len;
            }
    }
    Unlock(&st->lock);
    DWORD out[7] = { keys, maxKey, 0, vals, maxName, maxData, 0 };
    for (i = 0; i < 7; i++) if (a[4 + i]) *(DWORD*)P32(a[4 + i]) = out[i];
    return r;
}

// ============================================================================
// Network
// ============================================================================
H(WSAStartup)
{
    BYTE* w = (BYTE*)P32(a[1]);
    BYTE own[600];
    W64("WSAStartup", a[0], own);
    if (w)
    {
        memset(w, 0, 400);
        *(WORD*)w = (WORD)a[0]; *(WORD*)(w + 2) = 0x0202;
        strcpy((char*)w + 4, "JG OS sockets");
        strcpy((char*)w + 261, "Running");
        *(WORD*)(w + 390) = 1024; *(WORD*)(w + 392) = 1467;
    }
    return 0;
}
H(gethostbyname)
{
    WOW64_STATE* st = wow_state();
    char** he = (char**)W64("gethostbyname", P32(a[0]));    // { name, aliases, type and length, addresses }
    if (!he) { W64("WSASetLastError", 11001); return 0; }
    DWORD* o = (DWORD*)st->hostent32;
    memcpy(o + 8, ((char***)he)[3][0], 4);                  // address
    o[4] = 0; o[5] = A32(o + 8); o[6] = 0;                  // lists
    copyn((char*)(o + 16), he[0], 256);
    o[0] = A32(o + 16); o[1] = A32(o + 4); o[2] = 2 | (4U << 16); o[3] = A32(o + 5);
    return A32(o);
}
H(select)
{
    DWORD* set[3] = { (DWORD*)P32(a[1]), (DWORD*)P32(a[2]), (DWORD*)P32(a[3]) };       // { count, sockets[64] }
    int* tv = (int*)P32(a[4]);
    QWORD start = GetTickCount(), limit = tv ? (QWORD)tv[0] * 1000 + (QWORD)tv[1] / 1000 : ~0ULL;
    BYTE ready[2][64];
    DWORD i, k, total;
    while (1)
    {
        total = 0;
        for (k = 0; k < 2; k++)
            for (i = 0; set[k] && i < set[k][0] && i < 64; i++)
            {
                ready[k][i] = ((int)W64("JgSockReady", set[k][i + 1], k) > 0) ? 1 : 0;
                total += ready[k][i];
            }
        if (total || GetTickCount() - start >= limit) break;
        Sleep(1);
    }
    for (k = 0; k < 2; k++)
        if (set[k])
        {
            DWORD n = 0, cnt = set[k][0] > 64 ? 64 : set[k][0];
            for (i = 0; i < cnt; i++) if (ready[k][i]) set[k][1 + n++] = set[k][i + 1];
            set[k][0] = n;
        }
    if (set[2]) set[2][0] = 0;
    return total;
}
H(WSAFDIsSet) { DWORD* s = (DWORD*)P32(a[1]); DWORD i; for (i = 0; s && i < s[0] && i < 64; i++) if (s[i + 1] == a[0]) return 1; return 0; }
H(sockfail)   { (void)a; W64("WSASetLastError", 10045); return (QWORD)-1; }

// ============================================================================
BOOL wow_api_init(WOW64_STATE* st)
{
    static const char env[] = "PATH=C:\\WINDOWS\0TEMP=C:\\TEMP\0";
    memcpy(st->envA, env, sizeof(env));
    return TRUE;
}

void wow_api_cleanup(WOW64_STATE* st)
{
    int i;
    void *p, *n;
    I915_App_Close(st);
    AMD_SI_App_Close(st);
    reg_save(st);
    while (st->reg) { WOW64_REGVAL* v = st->reg; st->reg = v->next; FreeMemory(v); }
    for (i = 0; i < st->regionCount; i++) FreeMemory(st->regions[i].raw);
    if (st->regions) FreeMemory(st->regions);
    st->regions = NULL;
    st->regionCount = 0;
    for (p = st->heapBig; p; p = n) { n = ((BIGBLK*)p)->next; FreeMemory(p); }
    for (p = st->heapChunks; p; p = n) { n = *(void**)p; FreeMemory(p); }
    st->heapBig = st->heapChunks = NULL;
}

// ============================================================================
// Table: name, number of arguments, cdecl, handler (NULL: the 64-bit function is called as it is)
// ============================================================================
#define D(n, c)       { #n, c, 0, NULL, 0 }
#define C(n, c)       { #n, c, 0, h32_##n, 0 }
#define A_(n, c, f)   { #n, c, 0, h32_##f, 0 }
#define K(n)          { #n, 0, 1, NULL, 0 }
#define KC(n, f)      { #n, 0, 1, h32_##f, 0 }

const WOW64_SIG gs_vWoW64ApiSigs[] = {
    // memory
    C(HeapAlloc, 3), C(HeapFree, 3), C(HeapReAlloc, 4), C(HeapSize, 3), C(GetProcessHeap, 0), C(HeapCreate, 3),
    A_(HeapDestroy, 1, ret1), A_(HeapValidate, 3, ret1), A_(HeapCompact, 2, ret0), A_(HeapSetInformation, 4, ret1),
    A_(HeapLock, 1, ret1), A_(HeapUnlock, 1, ret1),
    C(LocalAlloc, 2), C(LocalReAlloc, 3), C(LocalFree, 1), C(LocalSize, 1), C(LocalLock, 1), A_(LocalUnlock, 1, ret1),
    A_(GlobalAlloc, 2, LocalAlloc), A_(GlobalReAlloc, 3, LocalReAlloc), A_(GlobalFree, 1, LocalFree), A_(GlobalSize, 1, LocalSize),
    A_(GlobalLock, 1, LocalLock), A_(GlobalUnlock, 1, ret1), A_(GlobalHandle, 1, LocalLock), A_(GlobalFlags, 1, ret0),
    A_(LocalHandle, 1, LocalLock), A_(LocalFlags, 1, ret0),
    C(VirtualAlloc, 4), C(VirtualFree, 3), C(VirtualQuery, 3), C(VirtualProtect, 4), A_(VirtualLock, 2, ret1), A_(VirtualUnlock, 2, ret1),
    A_(IsBadReadPtr, 2, IsBadPtr), A_(IsBadWritePtr, 2, IsBadPtr), C(IsBadCodePtr, 1), A_(IsBadStringPtrA, 2, IsBadStringPtr),
    D(RtlZeroMemory, 2), D(RtlMoveMemory, 3),
    // critical sections, thread local storage, errors
    C(InitializeCriticalSection, 1), A_(InitializeCriticalSectionAndSpinCount, 2, InitializeCriticalSection),
    A_(SetCriticalSectionSpinCount, 2, ret0),
    C(DeleteCriticalSection, 1), C(EnterCriticalSection, 1), C(TryEnterCriticalSection, 1), C(LeaveCriticalSection, 1),
    C(TlsAlloc, 0), C(TlsGetValue, 1), C(TlsSetValue, 2), C(TlsFree, 1), C(GetLastError, 0), C(SetLastError, 1),
    C(RaiseException, 4), C(RtlUnwind, 4), C(UnhandledExceptionFilter, 1), C(SetUnhandledExceptionFilter, 1),
    A_(SetErrorMode, 1, ret0), A_(IsDebuggerPresent, 0, ret0), A_(DebugBreak, 0, ret0), A_(FatalAppExitA, 2, ret0),
    // threads and waiting
    C(GetCurrentThreadId, 0), C(GetCurrentProcessId, 0), C(GetCurrentProcess, 0), C(GetCurrentThread, 0),
    C(CreateThread, 6), C(ExitThread, 1), C(ExitProcess, 1), C(TerminateProcess, 2), D(TerminateThread, 2), D(GetExitCodeThread, 2),
    D(ResumeThread, 1), D(SuspendThread, 1), A_(SetThreadPriority, 2, ret1), A_(GetThreadPriority, 1, ret0),
    A_(SetPriorityClass, 2, ret1), A_(GetPriorityClass, 1, ret0), A_(SetThreadPriorityBoost, 2, ret1), A_(SetProcessPriorityBoost, 2, ret1),
    A_(SetThreadAffinityMask, 2, ret1), A_(SetProcessAffinityMask, 2, ret1), A_(SetThreadIdealProcessor, 2, ret0),
    A_(SetThreadExecutionState, 1, ret1), A_(GetExitCodeProcess, 2, ret0), A_(OpenProcess, 3, ret0),
    A_(CreateProcessA, 10, ret0), A_(WinExec, 2, ret0), A_(DisableThreadLibraryCalls, 1, ret1), A_(GetThreadTimes, 5, ret0),
    A_(GetProcessTimes, 5, ret0), A_(GetProcessVersion, 1, ret0), A_(SetProcessWorkingSetSize, 3, ret1),
    D(Sleep, 1), C(SleepEx, 2), D(SwitchToThread, 0), D(WaitForSingleObject, 2), D(WaitForSingleObjectEx, 3), C(WaitForMultipleObjects, 4),
    A_(WaitForMultipleObjectsEx, 5, WaitForMultipleObjects), A_(WaitForInputIdle, 2, ret0),
    C(CreateEventA, 4), C(CreateMutexA, 3), C(CreateSemaphoreA, 4), A_(OpenEventA, 3, OpenNamed), A_(OpenMutexA, 3, OpenNamed),
    A_(OpenSemaphoreA, 3, OpenNamed), D(SetEvent, 1), D(ResetEvent, 1), D(PulseEvent, 1), D(ReleaseMutex, 1), D(ReleaseSemaphore, 3),
    C(DuplicateHandle, 7), D(InterlockedIncrement, 1), D(InterlockedDecrement, 1), C(InterlockedExchange, 2),
    C(InterlockedExchangeAdd, 2), C(InterlockedCompareExchange, 3), A_(CreateToolhelp32Snapshot, 2, ret0),
    // modules and resources
    C(GetModuleHandleA, 1), C(LoadLibraryA, 1), A_(LoadLibraryExA, 3, LoadLibraryA), C(FreeLibrary, 1), C(GetProcAddress, 2),
    C(GetModuleFileNameA, 3), C(GetModuleFileNameW, 3), C(GetCommandLineA, 0), D(GetCommandLineW, 0), C(GetStartupInfoA, 1),
    C(FindResourceA, 3), C(FindResourceExA, 4), C(LoadResource, 2), C(LockResource, 1), C(SizeofResource, 2), A_(FreeResource, 1, ret0),
    C(LoadStringA, 4), C(GetFileVersionInfoSizeA, 2), C(GetFileVersionInfoA, 4), C(VerQueryValueA, 4),
    // files
    C(_lopen, 2), C(_lcreat, 2), C(_lread, 3), A_(_hread, 3, _lread), C(_lwrite, 3), A_(_hwrite, 3, _lwrite), C(_llseek, 3), C(_lclose, 1),
    C(CreateFileA, 7), C(ReadFile, 5), C(WriteFile, 5), C(GetOverlappedResult, 4), C(CloseHandle, 1), C(SetFilePointer, 4), C(GetFileSize, 2),
    C(GetFileType, 1), C(GetFileAttributesA, 1), A_(SetFileAttributesA, 2, ret1), C(DeleteFileA, 1), C(CreateDirectoryA, 2),
    D(RemoveDirectoryA, 1), C(CopyFileA, 3), C(MoveFileA, 2), C(MoveFileExA, 3), C(FindFirstFileA, 2), C(FindNextFileA, 2), D(FindClose, 1),
    C(GetCurrentDirectoryA, 2), C(SetCurrentDirectoryA, 1), C(GetFullPathNameA, 4), C(GetShortPathNameA, 3), C(SearchPathA, 6),
    C(GetTempPathA, 2), C(GetTempFileNameA, 4), C(GetWindowsDirectoryA, 2), C(GetSystemDirectoryA, 2), C(GetLogicalDrives, 0),
    C(GetLogicalDriveStringsA, 2), C(GetDriveTypeA, 1), C(GetVolumeInformationA, 8), C(GetDiskFreeSpaceA, 5), C(GetDiskFreeSpaceExA, 4),
    D(SetEndOfFile, 1), D(FlushFileBuffers, 1), A_(LockFile, 5, ret1), A_(UnlockFile, 5, ret1), A_(CancelIo, 1, ret1),
    A_(DeviceIoControl, 8, ret0), C(GetFileTime, 4), A_(SetFileTime, 4, ret1), A_(GetFileInformationByHandle, 2, ret0),
    C(CreateFileMappingA, 6), A_(OpenFileMappingA, 3, ret0), D(MapViewOfFile, 5), D(MapViewOfFileEx, 6), D(UnmapViewOfFile, 1), D(FlushViewOfFile, 2),
    C(GetPrivateProfileStringA, 6), C(GetPrivateProfileIntA, 4), A_(WritePrivateProfileStringA, 4, ret1), A_(GetProfileStringA, 5, ret0),
    C(GetProfileIntA, 3), A_(WriteProfileStringA, 3, ret1),
    // console
    D(GetStdHandle, 1), A_(SetStdHandle, 2, ret1), A_(SetHandleCount, 1, LocalLock), D(WriteConsoleA, 5), D(ReadConsoleA, 5),
    D(SetConsoleTitleA, 1), A_(SetConsoleCtrlHandler, 2, ret1), A_(AllocConsole, 0, ret1), A_(FreeConsole, 0, ret1),
    A_(GetConsoleMode, 2, ret0), A_(SetConsoleMode, 2, ret1), A_(GetConsoleCP, 0, GetOEMCP), A_(GetConsoleOutputCP, 0, GetOEMCP),
    // time
    D(GetTickCount, 0), D(GetLocalTime, 1), D(GetSystemTime, 1), D(QueryPerformanceCounter, 1), D(QueryPerformanceFrequency, 1),
    C(GetSystemTimeAsFileTime, 1), C(SystemTimeToFileTime, 2), C(FileTimeToSystemTime, 2), C(FileTimeToLocalFileTime, 2),
    A_(LocalFileTimeToFileTime, 2, FileTimeToLocalFileTime), C(CompareFileTime, 2), C(FileTimeToDosDateTime, 3), C(DosDateTimeToFileTime, 3),
    C(GetTimeZoneInformation, 1), C(GetDateFormatA, 6), C(GetTimeFormatA, 6), A_(SetLocalTime, 1, ret0), A_(SetSystemTime, 1, ret0),
    // system
    C(GetVersion, 0), C(GetVersionExA, 1), C(GetSystemInfo, 1), C(GlobalMemoryStatus, 1), C(GlobalMemoryStatusEx, 1), A_(FlushInstructionCache, 3, ret1), C(GetComputerNameA, 2), C(GetUserNameA, 2),
    A_(GetEnvironmentStringsA, 0, GetEnvironmentStrings), C(GetEnvironmentStrings, 0), A_(FreeEnvironmentStringsA, 1, ret1),
    D(GetEnvironmentStringsW, 0), D(FreeEnvironmentStringsW, 1), C(GetEnvironmentVariableA, 3), A_(SetEnvironmentVariableA, 2, ret1),
    C(ExpandEnvironmentStringsA, 3), C(MulDiv, 3), C(FormatMessageA, 7), C(OutputDebugStringA, 1), D(IsProcessorFeaturePresent, 1),
    A_(Beep, 2, ret1), A_(QueryDosDeviceA, 3, ret0), A_(GetSystemPowerStatus, 1, ret0),
    // strings and languages
    C(lstrcpyA, 2), C(lstrcpynA, 3), C(lstrcatA, 2), C(lstrlenA, 1), C(lstrcmpA, 2), C(lstrcmpiA, 2), D(lstrlenW, 1),
    C(CharUpperA, 1), C(CharLowerA, 1), C(CharUpperBuffA, 2), C(CharLowerBuffA, 2), C(CharNextA, 1), C(CharPrevA, 2),
    C(CharToOemA, 2), A_(OemToCharA, 2, CharToOemA), C(IsCharAlphaA, 1), C(IsCharAlphaNumericA, 1), C(IsCharUpperA, 1), C(IsCharLowerA, 1),
    C(GetStringTypeA, 5), A_(GetStringTypeExA, 5, GetStringTypeA), D(GetStringTypeW, 4), C(LCMapStringA, 6), D(LCMapStringW, 6),
    C(CompareStringA, 6), D(CompareStringW, 6), C(GetLocaleInfoA, 4), D(GetLocaleInfoW, 4), C(GetACP, 0), C(GetOEMCP, 0), C(GetCPInfo, 2),
    A_(IsValidCodePage, 1, ret1), A_(IsValidLocale, 2, ret1), A_(EnumSystemLocalesA, 2, ret1), A_(GetUserDefaultLCID, 0, LangId),
    A_(GetUserDefaultLangID, 0, LangId), A_(GetSystemDefaultLangID, 0, LangId), A_(GetSystemDefaultLCID, 0, LangId),
    A_(GetThreadLocale, 0, LangId), A_(SetThreadLocale, 1, ret1), A_(IsDBCSLeadByte, 1, ret0), A_(IsDBCSLeadByteEx, 2, ret0),
    A_(GetUserDefaultUILanguage, 0, LangId), A_(GetSystemDefaultUILanguage, 0, LangId),
    C(MultiByteToWideChar, 6), C(WideCharToMultiByte, 8), { "wsprintfA", 0, 1, h32_wsprintfA, 0 }, C(wvsprintfA, 3),
    // registry and security
    C(RegOpenKeyA, 3), C(RegOpenKeyExA, 5), C(RegCreateKeyA, 3), C(RegCreateKeyExA, 9), C(RegCloseKey, 1), C(RegFlushKey, 1),
    C(RegQueryValueExA, 6), C(RegQueryValueA, 4), C(RegSetValueExA, 6), C(RegDeleteValueA, 2), C(RegDeleteKeyA, 2),
    C(RegEnumValueA, 8), C(RegEnumKeyA, 4), C(RegEnumKeyExA, 8), C(RegQueryInfoKeyA, 12), A_(RegConnectRegistryA, 3, ret1),
    A_(OpenProcessToken, 3, ret0), A_(OpenThreadToken, 4, ret0), A_(LookupPrivilegeValueA, 3, ret0), A_(AdjustTokenPrivileges, 6, ret0),
    A_(GetTokenInformation, 5, ret0), A_(AllocateAndInitializeSid, 11, ret0), A_(FreeSid, 1, ret0), A_(EqualSid, 2, ret0),
    A_(InitializeSecurityDescriptor, 2, ret1), A_(SetSecurityDescriptorDacl, 4, ret1), A_(OpenSCManagerA, 3, ret0),
    A_(CryptAcquireContextA, 5, ret0), A_(CryptReleaseContext, 2, ret1),
    // network
    C(WSAStartup, 2), D(WSACleanup, 0), D(WSAGetLastError, 0), D(WSASetLastError, 1), D(socket, 3), D(connect, 3), D(send, 4), D(recv, 4),
    D(closesocket, 1), D(htons, 1), D(htonl, 1), D(ntohs, 1), D(ntohl, 1), D(inet_addr, 1), D(inet_ntoa, 1), D(bind, 3), D(listen, 2),
    D(accept, 3), D(sendto, 6), D(recvfrom, 6), D(setsockopt, 5), A_(getsockopt, 5, ret0), D(ioctlsocket, 3), D(shutdown, 2),
    D(getpeername, 3), D(getsockname, 3), D(gethostname, 2), C(gethostbyname, 1), C(select, 5), { "__WSAFDIsSet", 2, 0, h32_WSAFDIsSet, 0 },
    A_(gethostbyaddr, 3, ret0), A_(getprotobyname, 1, ret0), A_(getprotobynumber, 1, ret0), A_(getservbyname, 2, ret0),
    A_(getservbyport, 2, ret0), A_(WSAAsyncSelect, 4, sockfail), A_(WSAAsyncGetHostByName, 5, ret0), A_(WSAAsyncGetHostByAddr, 7, ret0),
    A_(WSACancelAsyncRequest, 1, ret0), A_(WSACancelBlockingCall, 0, ret0), A_(WSASetBlockingHook, 1, ret0),
    A_(WSAUnhookBlockingHook, 0, ret0), A_(WSAIsBlocking, 0, ret0), A_(WSAEnumProtocolsA, 3, sockfail), A_(WSAEventSelect, 3, sockfail),
    A_(InternetGetConnectedState, 2, ret1), A_(RasEnumConnectionsA, 3, ret1),
    // shell and ole
    D(ShellExecuteA, 6), A_(ShellExecuteExA, 1, ret0), A_(SHGetMalloc, 1, sockfail), A_(SHGetSpecialFolderLocation, 3, sockfail),
    A_(SHGetSpecialFolderPathA, 4, ret0), A_(SHGetPathFromIDListA, 2, ret0), A_(SHBrowseForFolderA, 1, ret0),
    A_(SHGetFileInfoA, 5, ret0), A_(SHChangeNotify, 4, ret0), A_(SHAppBarMessage, 2, ret0), A_(FindExecutableA, 3, ret0),
    A_(DragAcceptFiles, 2, ret0), A_(ExtractIconA, 3, ret0), A_(ExtractIconExA, 5, ret0), A_(Shell_NotifyIconA, 2, ret0),
    A_(CoInitialize, 1, ret0), A_(CoInitializeEx, 2, ret0), A_(CoUninitialize, 0, ret0), A_(OleInitialize, 1, ret0), A_(OleUninitialize, 0, ret0),
    A_(CoCreateInstance, 5, sockfail), A_(CoTaskMemFree, 1, LocalFree), A_(CoTaskMemAlloc, 1, malloc), A_(CoFreeUnusedLibraries, 0, ret0),
    // msvcrt
    KC(printf, printf), KC(sprintf, sprintf), KC(vsprintf, vsprintf), KC(_snprintf, snprintf), KC(snprintf, snprintf), KC(_vsnprintf, vsnprintf),
    KC(malloc, malloc), KC(calloc, calloc), KC(realloc, realloc), KC(free, free), KC(exit, ExitProcess), KC(_exit, ExitProcess),
    KC(??2@YAPAXI@Z, malloc), KC(??3@YAXPAX@Z, free), KC(_stricmp, lstrcmpiA), KC(_strcmpi, lstrcmpiA), KC(stricmp, lstrcmpiA),
    KC(_strnicmp, strnicmp), KC(strnicmp, strnicmp), KC(_strupr, CharUpperA), KC(_strlwr, CharLowerA), KC(time, CrtTime),
    K(puts), K(putchar), K(fopen), K(fclose), K(fread), K(fwrite), K(fseek), K(ftell), K(fgets), K(fputs), K(feof), K(fflush), K(remove),
    K(memcpy), K(memmove), K(memset), K(memcmp), K(strlen), K(strcpy), K(strncpy), K(strcat), K(strcmp), K(strncmp), K(strchr), K(strrchr),
    K(strstr), K(atoi), K(strtol), K(abs), K(tolower), K(toupper), K(isdigit), K(isalpha), K(isspace), K(srand), K(rand),
    { NULL, 0, 0, NULL, 0 }
};
