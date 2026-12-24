/* crt.cpp - functions of the C runtime: memory, letters, numbers, printf and scanf, files, time, start and end of a program */
#include "jg.h"
#include <charconv>
#include <new>
#include <signal.h>
typedef unsigned long long Q;

/* ============================================================ small things that everything needs */
void* operator new(size_t n) { for (;;) { void* p = malloc(n); if (p) return p; if (!_callnewh(n)) throw std::bad_alloc(); } }
void* operator new[](size_t n) { return operator new(n); }
void* operator new(size_t n, const std::nothrow_t&) noexcept { return malloc(n); }
void* operator new[](size_t n, const std::nothrow_t&) noexcept { return malloc(n); }
void operator delete(void* p) noexcept { free(p); }
void operator delete[](void* p) noexcept { free(p); }
void operator delete(void* p, size_t) noexcept { free(p); }
void operator delete[](void* p, size_t) noexcept { free(p); }
void* operator new(size_t n, std::align_val_t a) { void* p = _aligned_malloc(n, (size_t)a); if (!p) throw std::bad_alloc(); return p; }
void operator delete(void* p, std::align_val_t) noexcept { _aligned_free(p); }
void operator delete(void* p, size_t, std::align_val_t) noexcept { _aligned_free(p); }
extern "C" {
#pragma function(memcpy, memset, memmove, memcmp, strlen, strcmp, wcslen)
void* memcpy(void* d, const void* s, size_t n) { void* r = d; __asm__ volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory"); return r; }
void* memmove(void* d, const void* s, size_t n) { if ((Q)d - (Q)s >= n) return memcpy(d, s, n); char* a = (char*)d + n - 1; const char* b = (const char*)s + n - 1; __asm__ volatile("std\n rep movsb\n cld" : "+D"(a), "+S"(b), "+c"(n) : : "memory"); return d; }
void* memset(void* d, int c, size_t n) { void* r = d; __asm__ volatile("rep stosb" : "+D"(d), "+c"(n) : "a"((char)c) : "memory"); return r; }
int memcmp(const void* a, const void* b, size_t n) { const BYTE *x = (const BYTE*)a, *y = (const BYTE*)b; for (; n; --n, ++x, ++y) if (*x != *y) return *x - *y; return 0; }
void* memchr_(const void* s, int c, size_t n) { const BYTE* p = (const BYTE*)s; for (; n; --n, ++p) if (*p == (BYTE)c) return (void*)p; return 0; }
__asm__(".globl memchr\n memchr:\n jmp memchr_\n");
/* Big frames touch their pages one by one; the stacks of JG OS are there from the start */
__asm__(".globl __chkstk\n __chkstk:\n ret\n");
errno_t memcpy_s(void* d, rsize_t c, const void* s, rsize_t n) { if (!n) return 0; if (!d) return EINVAL; if (!s || c < n) { memset(d, 0, c); return s ? ERANGE : EINVAL; } memcpy(d, s, n); return 0; }
errno_t memmove_s(void* d, rsize_t c, const void* s, rsize_t n) { if (!n) return 0; if (!d || !s) return EINVAL; if (c < n) return ERANGE; memmove(d, s, n); return 0; }
}

/* ============================================================ what a thread has of its own */
/* The last of the 128 places that a thread has for modules holds it */
#define SLOT (((PTD**)__readgsqword(0x58))[127])
PTD* ptd() { PTD* p = SLOT; if (!p) { p = (PTD*)VirtualAlloc(0, sizeof(PTD), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); if (!p) jg_fatal("no memory"); memset(p, 0, sizeof(PTD)); p->rnd = 1; SLOT = p; } return p; }
static void (WINAPI* g_fls[128])(PVOID); static volatile long g_slot[128];
void jg_thread_end() { PTD* p = SLOT; if (!p) return; for (int i = 0; i < 128; ++i) if (p->slot[i] && g_slot[i] == 2 && g_fls[i]) { void* v = p->slot[i]; p->slot[i] = 0; g_fls[i](v); } SLOT = 0; VirtualFree(p, 0, MEM_RELEASE); }
void jg_crt_start() { ptd(); }
static DWORD slot_new(int kind) { for (int i = 0; i < 128; ++i) if (!g_slot[i] && !_InterlockedCompareExchange(&g_slot[i], kind, 0)) return (DWORD)i; return TLS_OUT_OF_INDEXES; }
EXP DWORD WINAPI TlsAlloc(void) { return slot_new(1); } EXP LPVOID WINAPI TlsGetValue(DWORD i) { SetLastError(0); return i < 128 ? ptd()->slot[i] : 0; } EXP BOOL WINAPI TlsSetValue(DWORD i, LPVOID v) { if (i > 127) return 0; ptd()->slot[i] = v; return 1; } EXP BOOL WINAPI TlsFree(DWORD i) { if (i > 127) return 0; g_fls[i] = 0; g_slot[i] = 0; return 1; }
EXP DWORD WINAPI FlsAlloc(PFLS_CALLBACK_FUNCTION f) { DWORD i = slot_new(2); if (i < 128) g_fls[i] = f; return i; } EXP LPVOID WINAPI FlsGetValue(DWORD i) { return TlsGetValue(i); } EXP BOOL WINAPI FlsSetValue(DWORD i, LPVOID v) { return TlsSetValue(i, v); } EXP BOOL WINAPI FlsFree(DWORD i) { return TlsFree(i); }
EXP DWORD WINAPI GetLastError(void) { return __readgsdword(0x68); } EXP void WINAPI SetLastError(DWORD e) { __writegsdword(0x68, e); }
EXP int* _errno(void) { return &ptd()->err; }
EXP unsigned long* __doserrno(void) { return &ptd()->doserr; }
EXP errno_t _set_errno(int e) { errno = e; return 0; }
EXP errno_t _get_errno(int* e) { *e = errno; return 0; }
static int from_win(DWORD e)
{
    switch (e) { case 0: return 0; case 2: case 3: case 15: case 53: case 67: case 161: return ENOENT; case 4: return EMFILE; case 5: case 16: case 19: case 32: case 33: return EACCES; case 6: case 1006: return EBADF; case 8: case 14: return ENOMEM; case 17: return EXDEV; case 18: return ENOENT; case 80: case 183: return EEXIST; case 109: return EPIPE; case 112: return ENOSPC; case 145: return ENOTEMPTY; }
    return EINVAL;
}
static int bad() { DWORD e = GetLastError(); ptd()->doserr = e; errno = from_win(e ? e : 2); return -1; }

/* ============================================================ memory: pieces of equal size on lists, taken from big blocks */
struct HEAD { Q size; Q mark; };                    /* 16 bytes before every piece; size without it */
#define MARK 0x4A47525448454150ull
static SRWLOCK g_heap; static void* g_free[64]; static char *g_top, *g_lim;
static int klass(size_t n, size_t* r) { if (n <= 256) { int k = n ? (int)((n + 15) / 16) : 1; *r = (size_t)k * 16; return k - 1; } int k = 16; size_t z = 256; while (z < n) { size_t s = z / 4; for (int i = 1; i <= 4; ++i) { ++k; if (z + s * (size_t)i >= n) { *r = z + s * (size_t)i; return k - 1; } } z *= 2; } *r = z; return k; }
/* Larger pieces come out of arenas. The kernel rounds every request up to a power of two, and a server asks for thousands of
 * pieces of 1.25 MB: from the kernel each would take 2 MB. An arena is a row of blocks, free neighbours are joined. */
struct ARENA { ARENA* next; char *end, *rove; Q used; };
static ARENA* g_arena; static SRWLOCK g_alock;
#define BIG 0x4A47524249474D45ull                   /* marks: in use, free */
#define BIGFREE 0x4A47524249474652ull
#define BIGMAX (6u << 20)
static HEAD* arena_fit(ARENA* a, char* from, char* to, size_t z)
{
    for (char* p = from; p < to; )
    {
        HEAD* h = (HEAD*)p; if (h->mark != BIGFREE) { p += h->size + sizeof(HEAD); continue; }
        for (;;) { HEAD* n = (HEAD*)(p + sizeof(HEAD) + h->size); if ((char*)n >= a->end || n->mark != BIGFREE) break; h->size += n->size + sizeof(HEAD); n->mark = 0; if (a->rove == (char*)n) a->rove = p; }
        if (h->size >= z)
        {
            if (h->size >= z + 4096) { HEAD* n = (HEAD*)(p + sizeof(HEAD) + z); n->size = h->size - z - sizeof(HEAD); n->mark = BIGFREE; h->size = z; }
            h->mark = BIG; ++a->used; a->rove = p; return h;
        }
        p += h->size + sizeof(HEAD);
    }
    return 0;
}
static void* big_alloc(size_t n)
{
    size_t z = (n + 63) & ~(size_t)63; HEAD* h = 0;
    AcquireSRWLockExclusive(&g_alock);
    for (ARENA* a = g_arena; a && !h; a = a->next) { h = arena_fit(a, a->rove, a->end, z); if (!h) h = arena_fit(a, (char*)a + 48, a->end, z); }
    if (!h)
    {
        size_t big = g_arena ? 32u << 20 : 8u << 20; ARENA* a = (ARENA*)VirtualAlloc(0, big, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!a && big > (8u << 20)) a = (ARENA*)VirtualAlloc(0, big = 8u << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (a) { a->end = (char*)a + big; a->rove = (char*)a + 48; a->used = 0; HEAD* f = (HEAD*)a->rove; f->size = big - 48 - sizeof(HEAD); f->mark = BIGFREE; a->next = g_arena; g_arena = a; h = arena_fit(a, a->rove, a->end, z); }
    }
    ReleaseSRWLockExclusive(&g_alock);
    return h ? h + 1 : 0;
}
static void big_free(HEAD* h)
{
    AcquireSRWLockExclusive(&g_alock); h->mark = BIGFREE;
    for (ARENA** q = &g_arena; *q; q = &(*q)->next)
    {
        ARENA* a = *q; if ((char*)h < (char*)a || (char*)h >= a->end) continue;
        if ((char*)h < a->rove) a->rove = (char*)a + 48;
        if (!--a->used && g_arena->next) { *q = a->next; VirtualFree(a, 0, MEM_RELEASE); }
        break;
    }
    ReleaseSRWLockExclusive(&g_alock);
}
EXP void* malloc(size_t n)
{
    size_t z;
    if (n > 0x7FFFFFFF0000ull) { errno = ENOMEM; return 0; }
    if (n > 32768 && n <= BIGMAX) { void* p = big_alloc(n); if (!p) errno = ENOMEM; return p; }
    if (n > 32768) { HEAD* h = (HEAD*)VirtualAlloc(0, n + sizeof(HEAD) + 48, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); if (!h) { errno = ENOMEM; return 0; } h->size = n; h->mark = MARK + 1; return h + 1; }
    int k = klass(n, &z); HEAD* h;
    AcquireSRWLockExclusive(&g_heap);
    if (g_free[k]) { h = (HEAD*)g_free[k]; g_free[k] = *(void**)(h + 1); }
    else
    {
        if (!g_top || (size_t)(g_lim - g_top) < z + sizeof(HEAD)) { size_t big = 1 << 20; char* b = (char*)VirtualAlloc(0, big, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); if (!b) { ReleaseSRWLockExclusive(&g_heap); errno = ENOMEM; return 0; } g_top = (char*)(((Q)b + 15) & ~15ull); g_lim = b + big; }
        h = (HEAD*)g_top; g_top += z + sizeof(HEAD);
    }
    h->size = z; h->mark = MARK;
    ReleaseSRWLockExclusive(&g_heap);
    return h + 1;
}
EXP void free(void* p)
{
    if (!p) return;
    HEAD* h = (HEAD*)p - 1; size_t z;
    if (h->mark == BIG) { big_free(h); return; }
    if (h->mark == MARK + 1) { h->mark = 0; VirtualFree(h, 0, MEM_RELEASE); return; }
    if (h->mark != MARK) { jg_fatal("free of memory that is not allocated"); return; }
    int k = klass(h->size, &z);
    AcquireSRWLockExclusive(&g_heap); h->mark = 0; *(void**)p = g_free[k]; g_free[k] = h; ReleaseSRWLockExclusive(&g_heap);
}
EXP size_t _msize(void* p) { return (size_t)((HEAD*)p - 1)->size; }
EXP void* calloc(size_t a, size_t b) { if (b && a > (size_t)-1 / b) { errno = ENOMEM; return 0; } void* p = malloc(a * b); if (p) memset(p, 0, a * b); return p; }
EXP void* realloc(void* p, size_t n) { if (!p) return malloc(n); if (!n) { free(p); return 0; } size_t o = _msize(p); if (n <= o && n > o / 2) return p; void* q = malloc(n); if (q) { memcpy(q, p, o < n ? o : n); free(p); } return q; }
EXP void* _recalloc(void* p, size_t a, size_t b) { size_t o = p ? _msize(p) : 0, n = a * b; p = realloc(p, n); if (p && n > o) memset((char*)p + o, 0, n - o); return p; }
EXP void* _malloc_base(size_t n) { return malloc(n); } EXP void _free_base(void* p) { free(p); } EXP void* _calloc_base(size_t a, size_t b) { return calloc(a, b); }
EXP void* _aligned_malloc(size_t n, size_t a) { if (a < 16) a = 16; char* p = (char*)malloc(n + a + 16); if (!p) return 0; char* q = (char*)(((Q)p + 16 + a - 1) & ~(a - 1)); ((void**)q)[-1] = p; return q; }
EXP void _aligned_free(void* p) { if (p) free(((void**)p)[-1]); }
static _PNH g_newh; EXP int _callnewh(size_t n) { return g_newh ? g_newh(n) : 0; }
extern "C++" { _PNH __cdecl _set_new_handler(_PNH h); }
__declspec(dllexport) _PNH __cdecl _set_new_handler(_PNH h) { _PNH o = g_newh; g_newh = h; return o; }
extern "C" _PNH jg_set_new_handler(_PNH h) { return _set_new_handler(h); }
EXP int _set_new_mode(int) { return 0; }

/* ============================================================ letters */
extern "C" {
size_t strlen(const char* s) { const char* p = s; while (*p) ++p; return (size_t)(p - s); } size_t wcslen(const wchar_t* s) { const wchar_t* p = s; while (*p) ++p; return (size_t)(p - s); }
size_t strnlen(const char* s, size_t n) { size_t i = 0; while (i < n && s[i]) ++i; return i; } size_t wcsnlen(const wchar_t* s, size_t n) { size_t i = 0; while (i < n && s[i]) ++i; return i; }
int strcmp(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return (BYTE)*a - (BYTE)*b; } int strncmp(const char* a, const char* b, size_t n) { for (; n; --n, ++a, ++b) { if (*a != *b) return (BYTE)*a - (BYTE)*b; if (!*a) break; } return 0; } int strcoll(const char* a, const char* b) { return strcmp(a, b); }
int wcscmp(const wchar_t* a, const wchar_t* b) { while (*a && *a == *b) { ++a; ++b; } return *a < *b ? -1 : *a > *b; } int wcsncmp(const wchar_t* a, const wchar_t* b, size_t n) { for (; n; --n, ++a, ++b) { if (*a != *b) return *a < *b ? -1 : 1; if (!*a) break; } return 0; } int wcscoll(const wchar_t* a, const wchar_t* b) { return wcscmp(a, b); }
char* strcpy(char* d, const char* s) { char* r = d; while ((*d++ = *s++)) ; return r; } char* strcat(char* d, const char* s) { strcpy(d + strlen(d), s); return d; } char* strncpy(char* d, const char* s, size_t n) { size_t i = 0; for (; i < n && s[i]; ++i) d[i] = s[i]; for (; i < n; ++i) d[i] = 0; return d; } char* strncat(char* d, const char* s, size_t n) { char* p = d + strlen(d); while (n-- && *s) *p++ = *s++; *p = 0; return d; }
wchar_t* wcscpy(wchar_t* d, const wchar_t* s) { wchar_t* r = d; while ((*d++ = *s++)) ; return r; } wchar_t* wcscat(wchar_t* d, const wchar_t* s) { wcscpy(d + wcslen(d), s); return d; } wchar_t* wcsncpy(wchar_t* d, const wchar_t* s, size_t n) { size_t i = 0; for (; i < n && s[i]; ++i) d[i] = s[i]; for (; i < n; ++i) d[i] = 0; return d; } wchar_t* wcsncat(wchar_t* d, const wchar_t* s, size_t n) { wchar_t* p = d + wcslen(d); while (n-- && *s) *p++ = *s++; *p = 0; return d; }
#define FIND(T, chr, rchr, str, pbrk, spn, cspn, len, ncmp, tch) \
const T* __jg_##chr(const T* s, tch c) { for (;; ++s) { if (*s == (T)c) return s; if (!*s) return 0; } } const T* __jg_##rchr(const T* s, tch c) { const T* r = 0; for (;; ++s) { if (*s == (T)c) r = s; if (!*s) return r; } } \
const T* __jg_##str(const T* s, const T* t) { size_t n = len(t); if (!n) return s; for (; *s; ++s) if (*s == *t && !ncmp(s, t, n)) return s; return 0; } const T* __jg_##pbrk(const T* s, const T* t) { for (; *s; ++s) for (const T* q = t; *q; ++q) if (*q == *s) return s; return 0; } \
size_t spn(const T* s, const T* t) { size_t n = 0; for (; s[n]; ++n) { const T* q = t; while (*q && *q != s[n]) ++q; if (!*q) break; } return n; } size_t cspn(const T* s, const T* t) { size_t n = 0; for (; s[n]; ++n) for (const T* q = t; *q; ++q) if (*q == s[n]) return n; return n; }
FIND(char, strchr, strrchr, strstr, strpbrk, strspn, strcspn, strlen, strncmp, int) FIND(wchar_t, wcschr, wcsrchr, wcsstr, wcspbrk, wcsspn, wcscspn, wcslen, wcsncmp, wchar_t)
__asm__(".globl strchr\n strchr:\n jmp __jg_strchr\n .globl strrchr\n strrchr:\n jmp __jg_strrchr\n .globl strstr\n strstr:\n jmp __jg_strstr\n .globl strpbrk\n strpbrk:\n jmp __jg_strpbrk\n .globl wcschr\n wcschr:\n jmp __jg_wcschr\n .globl wcsrchr\n wcsrchr:\n jmp __jg_wcsrchr\n .globl wcsstr\n wcsstr:\n jmp __jg_wcsstr\n .globl wcspbrk\n wcspbrk:\n jmp __jg_wcspbrk\n .globl _mbsrchr\n _mbsrchr:\n jmp __jg_strrchr\n");
size_t strxfrm(char* d, const char* s, size_t n) { size_t l = strlen(s); if (n) { strncpy(d, s, n); } return l; } size_t wcsxfrm(wchar_t* d, const wchar_t* s, size_t n) { size_t l = wcslen(s); if (n) wcsncpy(d, s, n); return l; }
#define SAFE(T, cpy, cat, ncpy, len) \
errno_t cpy(T* d, rsize_t n, const T* s) { if (!d || !n) return EINVAL; if (!s) { *d = 0; return EINVAL; } size_t l = len(s); if (l >= n) { *d = 0; _invalid_parameter_noinfo(); return errno = ERANGE; } memcpy(d, s, (l + 1) * sizeof(T)); return 0; } \
errno_t cat(T* d, rsize_t n, const T* s) { if (!d || !n || !s) return EINVAL; size_t a = len(d), l = len(s); if (a + l >= n) { *d = 0; _invalid_parameter_noinfo(); return errno = ERANGE; } memcpy(d + a, s, (l + 1) * sizeof(T)); return 0; } \
errno_t ncpy(T* d, rsize_t n, const T* s, rsize_t c) { if (!c && !d && !n) return 0; if (!d || !n) return EINVAL; if (!c) { *d = 0; return 0; } if (!s) { *d = 0; return EINVAL; } size_t l = 0; while (l < c && s[l]) ++l; if (l >= n) { if (c == _TRUNCATE) { memcpy(d, s, (n - 1) * sizeof(T)); d[n - 1] = 0; return STRUNCATE; } *d = 0; _invalid_parameter_noinfo(); return errno = ERANGE; } memcpy(d, s, l * sizeof(T)); d[l] = 0; return 0; }
SAFE(char, strcpy_s, strcat_s, strncpy_s, strlen) SAFE(wchar_t, wcscpy_s, wcscat_s, wcsncpy_s, wcslen)
char* _strdup(const char* s) { if (!s) return 0; size_t n = strlen(s) + 1; char* p = (char*)malloc(n); if (p) memcpy(p, s, n); return p; } wchar_t* _wcsdup(const wchar_t* s) { if (!s) return 0; size_t n = (wcslen(s) + 1) * 2; wchar_t* p = (wchar_t*)malloc(n); if (p) memcpy(p, s, n); return p; }
int _stricmp(const char* a, const char* b) { int x, y; do { x = tolower((BYTE)*a++); y = tolower((BYTE)*b++); } while (x && x == y); return x - y; } int _strnicmp(const char* a, const char* b, size_t n) { for (; n; --n) { int x = tolower((BYTE)*a++), y = tolower((BYTE)*b++); if (x != y) return x - y; if (!x) break; } return 0; }
char* strtok(char* s, const char* d) { PTD* t = ptd(); if (!s) s = t->tok; if (!s) return 0; s += strspn(s, d); if (!*s) { t->tok = 0; return 0; } char* e = s + strcspn(s, d); if (*e) { *e = 0; t->tok = e + 1; } else t->tok = 0; return s; }
wchar_t* wcstok(wchar_t* s, const wchar_t* d, wchar_t** c) { if (!s) s = *c; if (!s) return 0; s += wcsspn(s, d); if (!*s) { *c = 0; return 0; } wchar_t* e = s + wcscspn(s, d); if (*e) { *e = 0; *c = e + 1; } else *c = 0; return s; }
/* classes of the first 256 letters, as the "C" locale has them */
static unsigned short g_ct[257];
static unsigned short klass_of(int c) { unsigned short r = 0; if (c >= 'A' && c <= 'Z') r |= _UPPER; if (c >= 'a' && c <= 'z') r |= _LOWER; if (r) r |= 0x100; if (c >= '0' && c <= '9') r |= _DIGIT | _HEX; if ((c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f')) r |= _HEX; if (c == ' ' || (c >= 9 && c <= 13)) r |= _SPACE; if (c == ' ') r |= _BLANK; if (c < 32 || c == 127) r |= _CONTROL; if (c > 32 && c < 127 && !(r & (_UPPER | _LOWER | _DIGIT))) r |= _PUNCT; return c > 127 ? 0 : r; }
void jg_ct_start() { for (int i = 0; i < 256; ++i) g_ct[i + 1] = klass_of(i); }
const unsigned short* __pctype_func(void) { if (!g_ct['A' + 1]) jg_ct_start(); return g_ct + 1; } const wctype_t* __pwctype_func(void) { return __pctype_func(); }
#define CLS(c, m) (((unsigned)(c) < 256 ? __pctype_func()[(unsigned)(c)] : 0) & (m))
int _isctype_l(int c, int m, _locale_t) { return CLS(c, m); } int isalpha(int c) { return CLS(c, 0x103); } int isupper(int c) { return CLS(c, 1); } int islower(int c) { return CLS(c, 2); } int isdigit(int c) { return CLS(c, 4); } int isxdigit(int c) { return CLS(c, 128); } int isspace(int c) { return CLS(c, 8); } int ispunct(int c) { return CLS(c, 16); } int isblank(int c) { return c == ' ' || c == 9; } int isalnum(int c) { return CLS(c, 0x107); } int isprint(int c) { return c >= 32 && c < 127; } int isgraph(int c) { return c > 32 && c < 127; } int iscntrl(int c) { return CLS(c, 32); }
int toupper(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; } int tolower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
int iswalpha(wint_t c) { return c < 128 ? isalpha(c) : (c >= 0xAC00 && c < 0xD7A4) || (c >= 0xC0 && c < 0x250 && c != 0xD7 && c != 0xF7) || (c >= 0x370 && c < 0x590) || (c >= 0x3041 && c < 0x3190) || (c >= 0x4E00 && c < 0xA000); } int iswupper(wint_t c) { return c < 128 ? isupper(c) : 0; } int iswlower(wint_t c) { return c < 128 ? islower(c) : 0; } int iswdigit(wint_t c) { return c < 128 && isdigit(c); } int iswxdigit(wint_t c) { return c < 128 && isxdigit(c); } int iswspace(wint_t c) { return c < 128 ? isspace(c) : c == 0x85 || c == 0xA0 || c == 0x3000 || (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029; } int iswpunct(wint_t c) { return c < 128 && ispunct(c); } int iswblank(wint_t c) { return c == ' ' || c == 9; } int iswalnum(wint_t c) { return iswalpha(c) || iswdigit(c); } int iswprint(wint_t c) { return c >= 32 && c != 127; } int iswgraph(wint_t c) { return c > 32 && c != 127; } int iswcntrl(wint_t c) { return c < 32 || (c >= 127 && c < 160); }
wint_t towupper(wint_t c) { return c < 128 ? (wint_t)toupper(c) : (c >= 0xE0 && c <= 0xFE && c != 0xF7) || (c >= 0x3B1 && c <= 0x3C9 && c != 0x3C2) || (c >= 0x430 && c <= 0x44F) ? (wint_t)(c - 32) : c; } wint_t towlower(wint_t c) { return c < 128 ? (wint_t)tolower(c) : (c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3A9) || (c >= 0x410 && c <= 0x42F) ? (wint_t)(c + 32) : c; }
int iswctype(wint_t c, wctype_t t) { return ((t & 3) && iswalpha(c) && ((t & 0x103) == 0x103 || ((t & 1) && iswupper(c)) || ((t & 2) && iswlower(c)))) || ((t & 4) && iswdigit(c)) || ((t & 8) && iswspace(c)) || ((t & 16) && iswpunct(c)) || ((t & 32) && iswcntrl(c)) || ((t & 64) && iswblank(c)) || ((t & 128) && iswxdigit(c)); }
wctype_t wctype(const char* n) { static const struct { const char* n; wctype_t t; } k[] = {{"alnum", 0x107}, {"alpha", 0x103}, {"blank", 0x48}, {"cntrl", 0x20}, {"digit", 4}, {"graph", 0x117}, {"lower", 2}, {"print", 0x157}, {"punct", 0x10}, {"space", 8}, {"upper", 1}, {"xdigit", 0x80}}; for (auto& i : k) if (!strcmp(i.n, n)) return i.t; return 0; } wint_t towctrans(wint_t c, wctype_t t) { return t == 1 ? towupper(c) : towlower(c); } wctype_t wctrans(const char* n) { return !strcmp(n, "toupper") ? 1 : !strcmp(n, "tolower") ? 2 : 0; }

/* ============================================================ numbers */
int abs(int x) { return x < 0 ? -x : x; } long labs(long x) { return x < 0 ? -x : x; } long long llabs(long long x) { return x < 0 ? -x : x; } div_t div(int a, int b) { div_t r = {a / b, a % b}; return r; } ldiv_t ldiv(long a, long b) { ldiv_t r = {a / b, a % b}; return r; } lldiv_t lldiv(long long a, long long b) { lldiv_t r = {a / b, a % b}; return r; }
}
template <class T> static Q to_int(const T* s, T** end, int base, int sgn, Q max)       /* sgn: result is signed, max its largest value */
{
    const T* p = s; int neg = 0, any = 0, over = 0; Q v = 0;
    while (*p == ' ' || (*p >= 9 && *p <= 13)) ++p;
    if (*p == '+' || *p == '-') neg = *p++ == '-';
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { int d = p[2]; if ((d >= '0' && d <= '9') || ((d | 32) >= 'a' && (d | 32) <= 'f')) { p += 2; base = 16; } }
    if (!base) base = *p == '0' ? 8 : 10;
    for (;; ++p) { int c = *p, d = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'z' && c < 128 ? (c | 32) - 'a' + 10 : 99; if (d >= base) break; any = 1; if (v > (~0ull - (Q)d) / (Q)base) over = 1; else v = v * (Q)base + (Q)d; }
    if (end) *end = (T*)(any ? p : s);
    if (sgn) { if (over || v > max + (Q)neg) { errno = ERANGE; return neg ? (Q)-(long long)max - 1 : max; } return neg ? 0 - v : v; }
    if (over || v > max) { errno = ERANGE; return max; }
    return neg ? 0 - v : v;
}
template <class T> static double to_dbl(const T* s, T** end, int flt)
{
    const T* p = s; int neg = 0; char b[800]; int n = 0; double v = 0; float f = 0;
    while (*p == ' ' || (*p >= 9 && *p <= 13)) ++p;
    if (*p == '+' || *p == '-') neg = *p++ == '-';
    while (n < 799 && p[n] && p[n] < 128 && ((p[n] >= '0' && p[n] <= '9') || p[n] == '.' || ((p[n] | 32) >= 'a' && (p[n] | 32) <= 'z') || ((p[n] == '+' || p[n] == '-') && n))) { b[n] = (char)p[n]; ++n; }
    b[n] = 0; int hex = b[0] == '0' && (b[1] | 32) == 'x'; const char* q = b + (hex ? 2 : 0); auto fmt = hex ? std::chars_format::hex : std::chars_format::general;
    if (!hex && (b[0] == '+' || b[0] == '-')) n = 0;
    std::from_chars_result r = flt ? std::from_chars(q, b + n, f, fmt) : std::from_chars(q, b + n, v, fmt);
    if (r.ec == std::errc::invalid_argument) { if (hex) { if (end) *end = (T*)p + 1; return neg ? -0.0 : 0.0; } if (end) *end = (T*)s; return 0; }
    if (flt) v = f;
    if (r.ec == std::errc::result_out_of_range) { errno = ERANGE; int e = 0, small = 0; for (const char* z = q; z < r.ptr; ++z) if ((*z | 32) == (hex ? 'p' : 'e')) { e = 1; small = z[1] == '-'; } if (!e) small = q[0] == '0' || q[0] == '.'; v = small ? 0 : __builtin_huge_val(); }
    if (end) *end = (T*)p + (r.ptr - b);
    return neg ? -v : v;
}
extern "C" {
double atof(const char* s) { return to_dbl(s, (char**)0, 0); } int atoi(const char* s) { return (int)to_int(s, (char**)0, 10, 1, 0x7FFFFFFF); } long atol(const char* s) { return (long)to_int(s, (char**)0, 10, 1, 0x7FFFFFFF); } long long atoll(const char* s) { return (long long)to_int(s, (char**)0, 10, 1, ~0ull >> 1); } long long _atoi64(const char* s) { return atoll(s); }
double strtod(const char* s, char** e) { return to_dbl(s, e, 0); } float strtof(const char* s, char** e) { return (float)to_dbl(s, e, 1); } long double strtold(const char* s, char** e) { return to_dbl(s, e, 0); } double _strtod_l(const char* s, char** e, _locale_t) { return to_dbl(s, e, 0); } double wcstod(const wchar_t* s, wchar_t** e) { return to_dbl(s, e, 0); } float wcstof(const wchar_t* s, wchar_t** e) { return (float)to_dbl(s, e, 1); } long double wcstold(const wchar_t* s, wchar_t** e) { return to_dbl(s, e, 0); } double _wcstod_l(const wchar_t* s, wchar_t** e, _locale_t) { return to_dbl(s, e, 0); }
long strtol(const char* s, char** e, int b) { return (long)to_int(s, e, b, 1, 0x7FFFFFFF); } unsigned long strtoul(const char* s, char** e, int b) { return (unsigned long)to_int(s, e, b, 0, 0xFFFFFFFF); } long long strtoll(const char* s, char** e, int b) { return (long long)to_int(s, e, b, 1, ~0ull >> 1); } unsigned long long strtoull(const char* s, char** e, int b) { return to_int(s, e, b, 0, ~0ull); }
long wcstol(const wchar_t* s, wchar_t** e, int b) { return (long)to_int(s, e, b, 1, 0x7FFFFFFF); } unsigned long wcstoul(const wchar_t* s, wchar_t** e, int b) { return (unsigned long)to_int(s, e, b, 0, 0xFFFFFFFF); } long long wcstoll(const wchar_t* s, wchar_t** e, int b) { return (long long)to_int(s, e, b, 1, ~0ull >> 1); } unsigned long long wcstoull(const wchar_t* s, wchar_t** e, int b) { return to_int(s, e, b, 0, ~0ull); }
/* what the C++ library reads numbers with: "0.mmm" shifted by ten to the pten */
static double shift(double v, long p, int* err) { if (err) *err = 0; if (!p || v == 0) return v; char b[80]; auto r = std::to_chars(b, b + 40, v, std::chars_format::scientific); *r.ptr = 0; char* e = b; while (*e && *e != 'e') ++e; long x = p; if (*e) x += strtol(e + 1, 0, 10); *e++ = 'e'; auto q = std::to_chars(e, b + 79, x); *q.ptr = 0; int o = errno; errno = 0; v = strtod(b, 0); if (errno && err) *err = 1; errno = o; return v; }
#define STODX(name, R, T, f) __declspec(dllexport) R name(const T* s, T** e, long p, int* err) { int o = errno; errno = 0; R v = f(s, e); int bad = errno == ERANGE, b2 = 0; if (p) v = (R)shift((double)v, p, &b2); errno = o; if (err) *err = bad || b2; return v; }
STODX(_Stodx, double, char, strtod) STODX(_Stofx, float, char, strtof) STODX(_Stoldx, long double, char, strtold) STODX(_WStodx, double, wchar_t, wcstod) STODX(_WStofx, float, wchar_t, wcstof) STODX(_WStoldx, long double, wchar_t, wcstold)
#define ITOA(name, V, T, sgn) errno_t name(V v, T* d, size_t n, int b) { T t[70]; int k = 0; Q u = (Q)v; int neg = sgn && (long long)v < 0 && b == 10; if (!d || !n || b < 2 || b > 36) return EINVAL; if (neg) u = 0 - u; do { int c = (int)(u % (Q)b); t[k++] = (T)(c < 10 ? '0' + c : 'a' + c - 10); u /= (Q)b; } while (u); if (neg) t[k++] = '-'; if ((size_t)k >= n) { *d = 0; return ERANGE; } while (k) *d++ = t[--k]; *d = 0; return 0; }
ITOA(_i64toa_s, long long, char, 1) ITOA(_ui64toa_s, Q, char, 0) ITOA(_i64tow_s, long long, wchar_t, 1) ITOA(_ui64tow_s, Q, wchar_t, 0) ITOA(_itoa_s, int, char, 1)
int rand(void) { PTD* p = ptd(); p->rnd = p->rnd * 214013 + 2531011; return p->rnd >> 16 & 0x7FFF; } void srand(unsigned s) { ptd()->rnd = s; }
errno_t rand_s(unsigned* v) { static Q s; LARGE_INTEGER t; QueryPerformanceCounter(&t); Q z = (Q)_InterlockedExchangeAdd64((volatile long long*)&s, (long long)0x9E3779B97F4A7C15ull) ^ (Q)t.QuadPart * 0xD1342543DE82EF95ull ^ __rdtsc(); z = (z ^ z >> 30) * 0xBF58476D1CE4E5B9ull; z = (z ^ z >> 27) * 0x94D049BB133111EBull; *v = (unsigned)(z ^ z >> 31); return 0; }
void* bsearch(const void* k, const void* b, size_t n, size_t z, int (*c)(const void*, const void*)) { size_t lo = 0, hi = n; while (lo < hi) { size_t m = (lo + hi) / 2; const char* p = (const char*)b + m * z; int r = c(k, p); if (!r) return (void*)p; if (r < 0) hi = m; else lo = m + 1; } return 0; }
void qsort(void* b, size_t n, size_t z, int (*c)(const void*, const void*))
{
    char* a = (char*)b;                          /* heap sort: no bad cases, no stack */
    auto swap = [&](size_t i, size_t j) { char *x = a + i * z, *y = a + j * z; for (size_t k = 0; k < z; ++k) { char t = x[k]; x[k] = y[k]; y[k] = t; } };
    auto sift = [&](size_t i, size_t m) { for (;;) { size_t k = i * 2 + 1; if (k >= m) return; if (k + 1 < m && c(a + k * z, a + (k + 1) * z) < 0) ++k; if (c(a + i * z, a + k * z) >= 0) return; swap(i, k); i = k; } };
    if (n < 2) return;
    for (size_t i = n / 2; i--; ) sift(i, n);
    for (size_t i = n; --i; ) { swap(0, i); sift(0, i); }
}
#define BITS(x) (*(Q*)&(x))
short _dtest(double* x) { Q b = BITS(*x); int e = (int)(b >> 52 & 2047); Q m = b << 12; return e == 2047 ? (m ? FP_NAN : FP_INFINITE) : e ? FP_NORMAL : m ? FP_SUBNORMAL : FP_ZERO; } short _ldtest(long double* x) { return _dtest((double*)x); } short _fdtest(float* x) { unsigned b = *(unsigned*)x; int e = b >> 23 & 255; b <<= 9; return e == 255 ? (b ? FP_NAN : FP_INFINITE) : e ? FP_NORMAL : b ? FP_SUBNORMAL : FP_ZERO; } short _dclass(double x) { return _dtest(&x); } short _ldclass(long double x) { return _ldtest(&x); } short _fdclass(float x) { return _fdtest(&x); }
static __attribute__((noinline)) double down(double x) { double t = (double)(long long)x; if (!(x > -4.5e15 && x < 4.5e15)) return x; return t > x ? t - 1 : t; } double floor(double x) { return down(x); } double ceil(double x) { return -down(-x); } float ceilf(float x) { return (float)-down(-(double)x); } float floorf(float x) { return (float)down(x); }  /* not through floor(): clang would turn that into a call of floorf itself */ double sqrt(double x) { __asm__("sqrtsd %0,%0" : "+x"(x)); return x; } float sqrtf(float x) { __asm__("sqrtss %0,%0" : "+x"(x)); return x; } long double ceill(long double x) { return ceil((double)x); } long double floorl(long double x) { return floor((double)x); }
double ldexp(double x, int n) { while (n > 1000) { x *= 0x1p1000; n -= 1000; if (x == 0 || x - x != 0) return x; } while (n < -1000) { x *= 0x1p-1000; n += 1000; if (x == 0) return x; } Q b = (Q)(1023 + n) << 52; return x * *(double*)&b; } float ldexpf(float x, int n) { return (float)ldexp(x, n); } long double ldexpl(long double x, int n) { return ldexp((double)x, n); } double frexp(double x, int* e) { Q b = BITS(x); int k = (int)(b >> 52 & 2047); if (!k) { if (x == 0) { *e = 0; return x; } x = frexp(x * 0x1p64, e); *e -= 64; return x; } if (k == 2047) return x; *e = k - 1022; b = (b & ~(2047ull << 52)) | 1022ull << 52; return *(double*)&b; } long double frexpl(long double x, int* e) { return frexp((double)x, e); } double trunc(double x) { return x < 0 ? ceil(x) : floor(x); } double round(double x) { return x < 0 ? -floor(-x + 0.5) : floor(x + 0.5); }
double fmod(double x, double y) { if (y == 0 || x - x != 0) return __builtin_nan(""); double a = __builtin_fabs(x), b = __builtin_fabs(y); while (a >= b) { double t = b; while (t * 2 <= a) t *= 2; a -= t; } return x < 0 ? -a : a; }
void __setusermatherr(void*) {} int _set_SSE2_enable(int) { return 1; }

/* ============================================================ letters of more than one byte: as the kernel converts them */
int mbtowc(wchar_t* w, const char* s, size_t n) { if (!s) return 0; if (!n) return -1; if (!*s) { if (w) *w = 0; return 0; } wchar_t t; int l = (BYTE)*s >= 0x81 && n > 1 && s[1] ? 2 : 1; if (l == 1) t = (BYTE)*s; else if (MultiByteToWideChar(CP_ACP, 0, s, 2, &t, 1) < 1) return -1; if (w) *w = t; return l; }
int mblen(const char* s, size_t n) { return mbtowc(0, s, n); } int mbsinit(const mbstate_t* s) { return !s || !s->_Wchar; }
size_t mbrtowc(wchar_t* w, const char* s, size_t n, mbstate_t* st) { static mbstate_t own; if (!st) st = &own; if (!s) { st->_Wchar = 0; return 0; } if (!n) return (size_t)-2; if (st->_Wchar) { char b[2] = {(char)st->_Wchar, *s}; wchar_t t; st->_Wchar = 0; if (MultiByteToWideChar(CP_ACP, 0, b, 2, &t, 1) < 1) { errno = EILSEQ; return (size_t)-1; } if (w) *w = t; return 1; } if ((BYTE)*s >= 0x81 && n < 2) { st->_Wchar = (BYTE)*s; return (size_t)-2; } int r = mbtowc(w, s, n); if (r < 0) { errno = EILSEQ; return (size_t)-1; } return (size_t)r; }
size_t mbrlen(const char* s, size_t n, mbstate_t* st) { return mbrtowc(0, s, n, st); } size_t mbstowcs(wchar_t* w, const char* s, size_t n) { size_t k = 0; while (*s && (!w || k < n)) { wchar_t t; int l = mbtowc(&t, s, 2); if (l <= 0) return (size_t)-1; if (w) w[k] = t; ++k; s += l; } if (w && k < n) w[k] = 0; return k; }
size_t mbsrtowcs(wchar_t* w, const char** s, size_t n, mbstate_t*) { size_t r = mbstowcs(w, *s, n); if (w) *s = 0; return r; }
size_t wcrtomb(char* s, wchar_t w, mbstate_t*) { if (!s) return 1; if (w < 128) { *s = (char)w; return 1; } int l = WideCharToMultiByte(CP_ACP, 0, &w, 1, s, 2, 0, 0); if (l < 1) { errno = EILSEQ; return (size_t)-1; } return (size_t)l; } int wctomb(char* s, wchar_t w) { return s ? (int)wcrtomb(s, w, 0) : 0; } errno_t wctomb_s(int* r, char* s, rsize_t, wchar_t w) { int l = wctomb(s, w); if (r) *r = l; return l < 0 ? EILSEQ : 0; } errno_t wcrtomb_s(size_t* r, char* s, rsize_t, wchar_t w, mbstate_t* t) { size_t l = wcrtomb(s, w, t); if (r) *r = l; return l == (size_t)-1 ? EILSEQ : 0; }
size_t wcstombs(char* s, const wchar_t* w, size_t n) { size_t k = 0; char b[4]; for (; *w; ++w) { size_t l = wcrtomb(b, *w, 0); if (l == (size_t)-1) return l; if (s) { if (k + l > n) return k; memcpy(s + k, b, l); } k += l; } if (s && k < n) s[k] = 0; return k; } size_t wcsrtombs(char* s, const wchar_t** w, size_t n, mbstate_t*) { size_t r = wcstombs(s, *w, n); if (s) *w = 0; return r; } wint_t btowc(int c) { return c >= 0 && c < 128 ? (wint_t)c : WEOF; } int wctob(wint_t c) { return c < 128 ? c : EOF; }
}

/* ============================================================ printf */
template <class T> struct PF { T* d; size_t cap, n; FILE* f; T b[256]; int k; };
static void file_put(FILE* f, const char* s, size_t n); static void file_put(FILE* f, const wchar_t* s, size_t n);
template <class T> static void put(PF<T>* o, T c) { if (o->f) { o->b[o->k++] = c; if (o->k == 256) { file_put(o->f, o->b, 256); o->k = 0; } } else if (o->n < o->cap) o->d[o->n] = c; ++o->n; }
template <class T> static void pad(PF<T>* o, int n, char c) { while (n-- > 0) put(o, (T)c); }
template <class T> static void field(PF<T>* o, const char* sign, const char* s, int n, int width, int zeros, int left, int zero)
{
    int l = (int)strlen(sign), z = zeros, p = width - l - z - n;
    if (!left && zero && p > 0) { z += p; p = 0; }
    if (!left) pad(o, p, ' ');
    while (*sign) put(o, (T)*sign++);
    pad(o, z, '0'); for (int i = 0; i < n; ++i) put(o, (T)s[i]);
    if (left) pad(o, p, ' ');
}
template <class T> static void text(PF<T>* o, const T* t, int prec, int width, int left) { int n = 0; while ((prec < 0 || n < prec) && t[n]) ++n; if (!left) pad(o, width - n, ' '); for (int i = 0; i < n; ++i) put(o, t[i]); if (left) pad(o, width - n, ' '); }
template <class T> static void other_text(PF<T>* o, const char* t, int prec, int width, int left) { size_t n = strnlen(t, prec < 0 ? 0x7FFFFFFF : (size_t)prec); T* w = (T*)malloc((n + 1) * sizeof(T)); size_t k = 0; if (!w) return; for (size_t i = 0; i < n; ) { wchar_t c; int l = mbtowc(&c, t + i, n - i); if (l < 1) { c = (BYTE)t[i]; l = 1; } w[k++] = (T)c; i += (size_t)l; } w[k] = 0; text(o, w, -1, width, left); free(w); }
static void other_text(PF<char>* o, const wchar_t* t, int prec, int width, int left) { size_t n = 0, k = 0; while ((prec < 0 || n < (size_t)prec) && t[n]) ++n; char* w = (char*)malloc(n * 2 + 1); if (!w) return; for (size_t i = 0; i < n; ++i) { size_t l = wcrtomb(w + k, t[i], 0); if (l == (size_t)-1) w[k++] = '?'; else k += l; } w[k] = 0; text(o, (const char*)w, prec, width, left); free(w); }
template <class T> static int print(PF<T>* o, const T* f, va_list v, int legacy)
{
    char* num = 0;
    for (; *f; ++f)
    {
        if (*f != '%') { put(o, *f); continue; }
        int left = 0, plus = 0, space = 0, alt = 0, zero = 0, width = 0, prec = -1, size = 0;
        for (++f; ; ++f) { if (*f == '-') left = 1; else if (*f == '+') plus = 1; else if (*f == ' ') space = 1; else if (*f == '#') alt = 1; else if (*f == '0') zero = 1; else break; }
        if (*f == '*') { width = va_arg(v, int); if (width < 0) { left = 1; width = -width; } ++f; } else while (*f >= '0' && *f <= '9') width = width * 10 + *f++ - '0';
        if (*f == '.') { ++f; prec = 0; if (*f == '*') { prec = va_arg(v, int); ++f; } else while (*f >= '0' && *f <= '9') prec = prec * 10 + *f++ - '0'; }
        for (;; ++f) { if (*f == 'h') size = size == 1 ? 2 : 1; else if (*f == 'l') size = size == 3 ? 4 : 3; else if (*f == 'j' || *f == 'z' || *f == 't') size = 4; else if (*f == 'L') size = 5; else if (*f == 'w') size = 6; else if (*f == 'I') { if (f[1] == '6' && f[2] == '4') { size = 4; f += 2; } else if (f[1] == '3' && f[2] == '2') { size = 0; f += 2; } else size = 4; } else break; }
        char b[80], sign[4] = ""; int c = (int)*f, n = 0;
        if (!c) break;
        switch (c)
        {
            case '%': put(o, (T)'%'); break;
            case 'c': case 'C':
            {
                int x = va_arg(v, int), wide = size == 3 || size == 6 ? 1 : size == 1 ? 0 : (c == 'C') != (sizeof(T) == 2);
                if (!left) pad(o, width - 1, ' ');
                if (sizeof(T) == 1 && wide) { char m[4]; size_t l = wcrtomb(m, (wchar_t)x, 0); for (size_t i = 0; l != (size_t)-1 && i < l; ++i) put(o, (T)m[i]); } else put(o, (T)(sizeof(T) == 2 && !wide ? (BYTE)x : x));
                if (left) pad(o, width - 1, ' ');
                break;
            }
            case 's': case 'S': case 'Z':
            {
                void* p = va_arg(v, void*); int wide = size == 3 || size == 6 ? 1 : size == 1 ? 0 : (c == 'S') != (sizeof(T) == 2 && legacy);
                if (!p) { p = (void*)(wide ? (void*)L"(null)" : (void*)"(null)"); }
                if (wide == (sizeof(T) == 2)) text(o, (const T*)p, prec, width, left); else if constexpr (sizeof(T) == 2) other_text(o, (const char*)p, prec, width, left); else other_text(o, (const wchar_t*)p, prec, width, left);
                break;
            }
            case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'p':
            {
                Q x; int base = c == 'x' || c == 'X' || c == 'p' ? 16 : c == 'o' ? 8 : 10;
                if (c == 'p') { x = (Q)va_arg(v, void*); prec = 16; c = 'X'; }
                else if (c == 'd' || c == 'i') { long long y = size == 4 ? va_arg(v, long long) : va_arg(v, int); if (size == 1) y = (short)y; if (size == 2) y = (signed char)y; if (y < 0) { sign[0] = '-'; x = 0 - (Q)y; } else { x = (Q)y; if (plus) sign[0] = '+'; else if (space) sign[0] = ' '; } sign[1] = 0; }
                else { x = size == 4 ? va_arg(v, Q) : va_arg(v, unsigned); if (size == 1) x = (unsigned short)x; if (size == 2) x = (BYTE)x; }
                if (alt && x && base == 16) { sign[0] = '0'; sign[1] = (char)c; sign[2] = 0; }
                char* e = b + 79; *e = 0;
                for (Q y = x; y; y /= (Q)base) *--e = (c == 'X' ? "0123456789ABCDEF" : "0123456789abcdef")[y % (Q)base];
                n = (int)(b + 79 - e); if (alt && base == 8 && prec <= n) prec = n + 1;
                if (prec < 0 && !n) { *--e = '0'; n = 1; }
                field(o, sign, e, n, width, prec > n ? prec - n : 0, left, zero && prec < 0); break;
            }
            case 'e': case 'E': case 'f': case 'F': case 'g': case 'G': case 'a': case 'A':
            {
                double x = va_arg(v, double); int low = c | 32, inf = x - x != 0;
                if (BITS(x) >> 63) { sign[0] = '-'; x = -x; } else if (plus) sign[0] = '+'; else if (space) sign[0] = ' ';
                if (inf) { const char* w = x != x ? (c & 32 ? "nan" : "NAN") : (c & 32 ? "inf" : "INF"); field(o, sign, w, 3, width, 0, left, 0); break; }
                if (!num && !(num = (char*)malloc(5400))) break;
                if (prec > 5000) prec = 5000;
                if (low == 'a') { num[0] = '0'; num[1] = 'x'; auto r = prec < 0 ? std::to_chars(num + 2, num + 5300, x, std::chars_format::hex, 13) : std::to_chars(num + 2, num + 5300, x, std::chars_format::hex, prec); n = (int)(r.ptr - num); }
                else
                {
                    if (prec < 0) prec = 6;
                    if (low == 'g' && !prec) prec = 1;
                    auto r = std::to_chars(num, num + 5390, x, low == 'f' ? std::chars_format::fixed : low == 'e' ? std::chars_format::scientific : std::chars_format::general, prec); n = (int)(r.ptr - num);
                    if (alt) { int dot = 0, e = n, dig = 0; for (int i = 0; i < n; ++i) { if (num[i] == '.') dot = 1; if (num[i] == 'e') { e = i; break; } if (num[i] >= '0' && num[i] <= '9' && (dig || num[i] != '0')) ++dig; } int add = (dot ? 0 : 1) + (low == 'g' && prec > dig ? prec - dig : 0); if (x == 0 && low == 'g') add = prec; memmove(num + e + add, num + e, (size_t)(n - e)); for (int i = 0; i < add; ++i) num[e + i] = !dot && !i ? '.' : '0'; n += add; }
                }
                if (!(c & 32)) for (int i = 0; i < n; ++i) num[i] = (char)toupper(num[i]);
                field(o, sign, num, n, width, 0, left, zero); break;
            }
            case 'n': { void* p = va_arg(v, void*); (void)p; break; }
            default: put(o, *f);
        }
    }
    if (num) free(num);
    if (o->f && o->k) { file_put(o->f, o->b, (size_t)o->k); o->k = 0; }
    return (int)o->n;
}
/* options: 1 old way of cutting (no ending 0), 2 length wanted when the buffer is too small, 4 old meaning of %s in wide text */
template <class T> static int to_buf(Q opt, T* d, size_t cap, const T* f, va_list v)
{
    PF<T> o; o.d = d; o.cap = d ? cap : 0; o.n = 0; o.f = 0; o.k = 0; int n = print(&o, f, v, !(opt & 0) );
    if (!d) return n;
    if (cap && (size_t)n < cap) { d[n] = 0; return n; }
    if (opt & 1) return (size_t)n == cap ? n : -1;
    if (cap) d[cap - 1] = 0;
    return opt & 2 ? n : -1;
}
static int to_file(FILE* s, const char* f, va_list v) { PF<char> o; o.d = 0; o.cap = o.n = 0; o.f = s; o.k = 0; return print(&o, f, v, 1); }
extern "C" {
int __stdio_common_vsprintf(Q opt, char* d, size_t n, const char* f, _locale_t, va_list v) { return to_buf(opt, d, n, f, v); }
int __stdio_common_vswprintf(Q opt, wchar_t* d, size_t n, const wchar_t* f, _locale_t, va_list v) { return to_buf(opt, d, n, f, v); }
int __stdio_common_vsprintf_s(Q, char* d, size_t n, const char* f, _locale_t, va_list v) { if (!d || !n) return -1; int r = to_buf(2, d, n, f, v); if ((size_t)r >= n) { *d = 0; errno = ERANGE; _invalid_parameter_noinfo(); return -1; } return r; }
int __stdio_common_vswprintf_s(Q, wchar_t* d, size_t n, const wchar_t* f, _locale_t, va_list v) { if (!d || !n) return -1; int r = to_buf(2, d, n, f, v); if ((size_t)r >= n) { *d = 0; errno = ERANGE; _invalid_parameter_noinfo(); return -1; } return r; }
int __stdio_common_vsnprintf_s(Q, char* d, size_t n, size_t max, const char* f, _locale_t, va_list v) { if (!d || !n) return -1; size_t lim = max == _TRUNCATE || max >= n ? n : max + 1; int r = to_buf(2, d, lim, f, v); if ((size_t)r < lim) return r; if (max == _TRUNCATE || max < n) return -1; *d = 0; errno = ERANGE; _invalid_parameter_noinfo(); return -1; }
int __stdio_common_vsnwprintf_s(Q, wchar_t* d, size_t n, size_t max, const wchar_t* f, _locale_t, va_list v) { if (!d || !n) return -1; size_t lim = max == _TRUNCATE || max >= n ? n : max + 1; int r = to_buf(2, d, lim, f, v); if ((size_t)r < lim) return r; if (max == _TRUNCATE || max < n) return -1; *d = 0; errno = ERANGE; return -1; }
int __stdio_common_vfprintf(Q, FILE* s, const char* f, _locale_t, va_list v) { return to_file(s, f, v); }
int __stdio_common_vfwprintf(Q, FILE* s, const wchar_t* f, _locale_t, va_list v) { PF<wchar_t> o; o.d = 0; o.cap = o.n = 0; o.f = s; o.k = 0; return print(&o, f, v, 1); }
int vsnprintf(char* d, size_t n, const char* f, va_list v) { return to_buf(2, d, n, f, v); } int vsprintf(char* d, const char* f, va_list v) { return to_buf(2, d, 0x7FFFFFFF, f, v); } int snprintf(char* d, size_t n, const char* f, ...) { va_list v; va_start(v, f); int r = to_buf(2, d, n, f, v); va_end(v); return r; } int sprintf(char* d, const char* f, ...) { va_list v; va_start(v, f); int r = to_buf(2, d, 0x7FFFFFFF, f, v); va_end(v); return r; } int sprintf_s(char* d, size_t n, const char* f, ...) { va_list v; va_start(v, f); int r = __stdio_common_vsprintf_s(0, d, n, f, 0, v); va_end(v); return r; }
int _scprintf(const char* f, ...) { va_list v; va_start(v, f); int r = to_buf(2, (char*)0, 0, f, v); va_end(v); return r; } int _scwprintf(const wchar_t* f, ...) { va_list v; va_start(v, f); int r = to_buf(2, (wchar_t*)0, 0, f, v); va_end(v); return r; } int swprintf_s(wchar_t* d, size_t n, const wchar_t* f, ...) { va_list v; va_start(v, f); int r = __stdio_common_vswprintf_s(0, d, n, f, 0, v); va_end(v); return r; } int vswprintf(wchar_t* d, size_t n, const wchar_t* f, va_list v) { return to_buf(0, d, n, f, v); } int swprintf(wchar_t* d, size_t n, const wchar_t* f, ...) { va_list v; va_start(v, f); int r = to_buf(0, d, n, f, v); va_end(v); return r; }
int vfprintf(FILE* s, const char* f, va_list v) { return to_file(s, f, v); } int vprintf(const char* f, va_list v) { return to_file(stdout, f, v); } int printf(const char* f, ...) { va_list v; va_start(v, f); int r = to_file(stdout, f, v); va_end(v); return r; } int fprintf(FILE* s, const char* f, ...) { va_list v; va_start(v, f); int r = to_file(s, f, v); va_end(v); return r; }
void jg_log(const char* f, ...) { char b[900]; DWORD n; va_list v; va_start(v, f); int r = to_buf(2, b, sizeof(b), f, v); va_end(v); if (r > (int)sizeof(b) - 1) r = sizeof(b) - 1; WriteFile(GetStdHandle(STD_ERROR_HANDLE), b, (DWORD)r, &n, 0); OutputDebugStringA(b); }
void jg_fatal(const char* w) { jg_log("[JGRT] stopped: %s\n", w); ExitProcess(3); }
}

/* ============================================================ files. Numbers 0 to 2 are the console */
struct JF { void* base; char* pbase; char* pnext; int pcnt; int fd; int flags; int back[4]; int nback; CRITICAL_SECTION cs; int used; };     /* flags: 1 end, 2 error, 4 text, 8 append */
struct FD { HANDLE h; int used, text, append; };
static FD g_fd[128]; static JF g_file[128]; static SRWLOCK g_flock;
void jg_io_start() { for (int i = 0; i < 3; ++i) { g_fd[i].h = GetStdHandle((DWORD)(-10 - i)); g_fd[i].used = 1; g_fd[i].text = 0; } for (int i = 0; i < 128; ++i) InitializeCriticalSection(&g_file[i].cs); for (int i = 0; i < 3; ++i) { g_file[i].fd = i; g_file[i].used = 1; } }
#define JFP(f) ((JF*)(f))
static int fd_ok(int fd) { if (fd < 0 || fd >= 128 || !g_fd[fd].used) { errno = EBADF; return 0; } return 1; }
static int fd_open(const char* path, int flags)
{
    DWORD acc = (flags & 3) == 0 ? GENERIC_READ : (flags & 3) == 1 ? GENERIC_WRITE : GENERIC_READ | GENERIC_WRITE, how = flags & 0x100 ? (flags & 0x400 ? CREATE_NEW : flags & 0x200 ? CREATE_ALWAYS : OPEN_ALWAYS) : flags & 0x200 ? TRUNCATE_EXISTING : OPEN_EXISTING; int fd = -1;
    HANDLE h = CreateFileA(path, acc, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, how, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE || !h) return bad();
    AcquireSRWLockExclusive(&g_flock); for (int i = 3; i < 128; ++i) if (!g_fd[i].used) { fd = i; g_fd[i].used = 1; break; } ReleaseSRWLockExclusive(&g_flock);
    if (fd < 0) { CloseHandle(h); errno = EMFILE; return -1; }
    g_fd[fd].h = h; g_fd[fd].text = !(flags & 0x8000); g_fd[fd].append = flags & 8;
    return fd;
}
static char* narrow(const wchar_t* w, char* b, int n) { int l = WideCharToMultiByte(CP_ACP, 0, w, -1, b, n, 0, 0); if (l < 1) b[0] = 0; b[n - 1] = 0; return b; }
extern "C" {
int _read(int fd, void* d, unsigned n)
{
    DWORD g = 0; if (!fd_ok(fd)) return -1;
    if (!ReadFile(g_fd[fd].h, d, n, &g, 0)) { if (GetLastError() == ERROR_BROKEN_PIPE) return 0; return bad(); }
    if (g_fd[fd].text) { char* s = (char*)d; DWORD k = 0; for (DWORD i = 0; i < g; ++i) if (!(s[i] == '\r' && i + 1 < g && s[i + 1] == '\n')) s[k++] = s[i]; g = k; }
    return (int)g;
}
int _write(int fd, const void* s, unsigned n)
{
    DWORD g; const char* p = (const char*)s; if (!fd_ok(fd)) return -1;
    if (g_fd[fd].append) SetFilePointer(g_fd[fd].h, 0, 0, FILE_END);
    if (!g_fd[fd].text) return WriteFile(g_fd[fd].h, s, n, &g, 0) ? (int)g : bad();
    for (unsigned i = 0; i < n; ) { unsigned k = i; while (k < n && p[k] != '\n') ++k; if (k > i && !WriteFile(g_fd[fd].h, p + i, k - i, &g, 0)) return bad(); if (k < n) { if (!WriteFile(g_fd[fd].h, "\r\n", 2, &g, 0)) return bad(); ++k; } i = k; }
    return (int)n;
}
int _close(int fd) { if (!fd_ok(fd)) return -1; if (fd > 2) { HANDLE h = g_fd[fd].h; int shared = 0; for (int i = 0; i < 128; ++i) if (i != fd && g_fd[i].used && g_fd[i].h == h) shared = 1; if (!shared) CloseHandle(h); } g_fd[fd].used = 0; return 0; }
__int64 _lseeki64(int fd, __int64 o, int w) { LARGE_INTEGER a, r; if (!fd_ok(fd)) return -1; a.QuadPart = o; if (!SetFilePointerEx(g_fd[fd].h, a, &r, (DWORD)w)) return bad(); return r.QuadPart; } long _lseek(int fd, long o, int w) { return (long)_lseeki64(fd, o, w); }
int _open(const char* p, int f, ...) { return fd_open(p, f); } int _wopen(const wchar_t* p, int f, ...) { char b[520]; return fd_open(narrow(p, b, 520), f); } errno_t _sopen_s(int* fd, const char* p, int f, int, int) { *fd = fd_open(p, f); return *fd < 0 ? errno : 0; } int _sopen(const char* p, int f, int, ...) { return fd_open(p, f); } errno_t _wsopen_dispatch(const wchar_t* p, int f, int, int, int* fd, int) { char b[520]; *fd = fd_open(narrow(p, b, 520), f); return *fd < 0 ? errno : 0; }
int _commit(int fd) { return fd_ok(fd) && FlushFileBuffers(g_fd[fd].h) ? 0 : -1; } int _dup(int fd) { if (!fd_ok(fd)) return -1; for (int i = 3; i < 128; ++i) if (!g_fd[i].used) { g_fd[i] = g_fd[fd]; return i; } errno = EMFILE; return -1; } int _dup2(int a, int b) { if (!fd_ok(a) || b < 0 || b >= 128) return -1; if (g_fd[b].used && b != a) _close(b); g_fd[b] = g_fd[a]; return 0; } int _setmode(int fd, int m) { if (!fd_ok(fd)) return -1; int o = g_fd[fd].text ? 0x4000 : 0x8000; g_fd[fd].text = m != 0x8000 && fd > 2; return o; } intptr_t _get_osfhandle(int fd) { return fd_ok(fd) ? (intptr_t)g_fd[fd].h : -1; } int _isatty(int fd) { return fd >= 0 && fd < 3 ? 64 : 0; }
static errno_t old_path(const char* p) { DWORD a = GetFileAttributesA(p); if (a == INVALID_FILE_ATTRIBUTES) { bad(); return errno = ENOENT; } return 0; }
int _access(const char* p, int) { return old_path(p) ? -1 : 0; } int _waccess(const wchar_t* p, int m) { char b[520]; return _access(narrow(p, b, 520), m); } int _wmkdir(const wchar_t* p) { char b[520]; return CreateDirectoryA(narrow(p, b, 520), 0) ? 0 : bad(); } int _wchdir(const wchar_t* p) { char b[520]; return SetCurrentDirectoryA(narrow(p, b, 520)) ? 0 : bad(); } int remove(const char* p) { return DeleteFileA(p) ? 0 : bad(); } int rename(const char* a, const char* b) { return MoveFileA(a, b) ? 0 : bad(); }
struct ST { _dev_t dev; _ino_t ino; unsigned short mode; short nlink, uid, gid; _dev_t rdev; long size; __time64_t a, m, c; };
int _wstat64i32(const wchar_t* w, ST* s) { char p[520]; narrow(w, p, 520); DWORD a = GetFileAttributesA(p); memset(s, 0, sizeof(*s)); if (a == INVALID_FILE_ATTRIBUTES) { errno = ENOENT; return -1; } s->nlink = 1; s->mode = a & FILE_ATTRIBUTE_DIRECTORY ? 0x4000 | 0777 : 0x8000 | 0666; if (!(a & FILE_ATTRIBUTE_DIRECTORY)) { HANDLE h = CreateFileA(p, GENERIC_READ, 1, 0, OPEN_EXISTING, 0, 0); if (h != INVALID_HANDLE_VALUE) { LARGE_INTEGER z = {}, r; if (SetFilePointerEx(h, z, &r, FILE_END)) s->size = (long)r.QuadPart; CloseHandle(h); } } s->a = s->m = s->c = time(0); return 0; }

FILE* __acrt_iob_func(unsigned i) { return (FILE*)&g_file[i < 3 ? i : 2]; }
void _lock_file(FILE* f) { EnterCriticalSection(&JFP(f)->cs); } void _unlock_file(FILE* f) { LeaveCriticalSection(&JFP(f)->cs); }
int _get_stream_buffer_pointers(FILE* f, char*** b, char*** p, int** c) { if (b) *b = &JFP(f)->pbase; if (p) *p = &JFP(f)->pnext; if (c) *c = &JFP(f)->pcnt; return 0; }      /* nothing is kept back, so there is no buffer to look into */
static FILE* on_fd(int fd, int fl) { if (fd < 0) return 0; JF* j = 0; AcquireSRWLockExclusive(&g_flock); for (int i = 3; i < 128; ++i) if (!g_file[i].used) { j = &g_file[i]; j->used = 1; break; } ReleaseSRWLockExclusive(&g_flock); if (!j) { _close(fd); errno = EMFILE; return 0; } j->fd = fd; j->flags = fl; j->nback = 0; j->pbase = j->pnext = 0; j->pcnt = 0; return (FILE*)j; }
static int mode_of(const char* m) { int f = *m == 'r' ? 0 : *m == 'w' ? 0x301 : 0x109, bin = 0; for (const char* p = m + 1; *p && *p != ','; ++p) { if (*p == '+') f = (f & ~3) | 2; if (*p == 'b') bin = 1; if (*p == 'x') f |= 0x400; } return f | (bin ? 0x8000 : 0); }
FILE* fopen(const char* p, const char* m) { if (!p || !m || !*m) { errno = EINVAL; return 0; } return on_fd(fd_open(p, mode_of(m)), 0); } FILE* _fsopen(const char* p, const char* m, int) { return fopen(p, m); } errno_t fopen_s(FILE** f, const char* p, const char* m) { *f = fopen(p, m); return *f ? 0 : errno; } FILE* _wfopen(const wchar_t* p, const wchar_t* m) { char a[520], b[16]; return fopen(narrow(p, a, 520), narrow(m, b, 16)); } FILE* _wfsopen(const wchar_t* p, const wchar_t* m, int) { return _wfopen(p, m); } FILE* _fdopen(int fd, const char* m) { if (!fd_ok(fd)) return 0; if (mode_of(m) & 0x8000) g_fd[fd].text = 0; return on_fd(fd, 0); }
int fclose(FILE* f) { if (!f || !JFP(f)->used) { errno = EINVAL; return EOF; } int r = _close(JFP(f)->fd); if (JFP(f) - g_file > 2) JFP(f)->used = 0; return r ? EOF : 0; } int _fclose_nolock(FILE* f) { return fclose(f); }
int fflush(FILE* f) { if (f && JFP(f)->fd > 2 && fd_ok(JFP(f)->fd)) FlushFileBuffers(g_fd[JFP(f)->fd].h); return 0; } int feof(FILE* f) { return JFP(f)->flags & 1; } int ferror(FILE* f) { return JFP(f)->flags & 2; } void clearerr(FILE* f) { JFP(f)->flags &= ~3; } int _fileno(FILE* f) { return JFP(f)->fd; } int setvbuf(FILE*, char*, int, size_t) { return 0; } void setbuf(FILE*, char*) {} int _set_fmode(int) { return 0; } int* __p__commode(void) { static int c; return &c; } int* __p__fmode(void) { static int c; return &c; }
size_t fwrite(const void* s, size_t z, size_t n, FILE* f) { size_t t = z * n; if (!t) return 0; _lock_file(f); int r = _write(JFP(f)->fd, s, (unsigned)t); if (r < 0) JFP(f)->flags |= 2; _unlock_file(f); return r < 0 ? 0 : (size_t)r / z; } size_t _fwrite_nolock(const void* s, size_t z, size_t n, FILE* f) { return fwrite(s, z, n, f); }
size_t fread(void* d, size_t z, size_t n, FILE* f) { size_t t = z * n, k = 0; char* p = (char*)d; if (!t) return 0; _lock_file(f); while (k < t && JFP(f)->nback) p[k++] = (char)JFP(f)->back[--JFP(f)->nback]; while (k < t) { int r = _read(JFP(f)->fd, p + k, (unsigned)(t - k)); if (r <= 0) { JFP(f)->flags |= r ? 2 : 1; break; } k += (size_t)r; } _unlock_file(f); return k / z; }
int fgetc(FILE* f) { BYTE c; return fread(&c, 1, 1, f) == 1 ? c : EOF; } int getc(FILE* f) { return fgetc(f); } int getchar(void) { return fgetc(stdin); } int fputc(int c, FILE* f) { char b = (char)c; return fwrite(&b, 1, 1, f) == 1 ? (BYTE)c : EOF; } int _fputc_nolock(int c, FILE* f) { return fputc(c, f); } int putc(int c, FILE* f) { return fputc(c, f); } int putchar(int c) { return fputc(c, stdout); } int ungetc(int c, FILE* f) { if (c == EOF || JFP(f)->nback > 3) return EOF; JFP(f)->back[JFP(f)->nback++] = c; JFP(f)->flags &= ~1; return c; }
char* fgets(char* d, int n, FILE* f) { int k = 0, c = 0; while (k < n - 1 && (c = fgetc(f)) != EOF) { d[k++] = (char)c; if (c == '\n') break; } if (!k) return 0; d[k] = 0; return d; } int fputs(const char* s, FILE* f) { size_t n = strlen(s); return !n || fwrite(s, 1, n, f) == n ? 0 : EOF; } int puts(const char* s) { return printf("%s\n", s) < 0 ? EOF : 0; }
wint_t fgetwc(FILE* f) { if (!g_fd[JFP(f)->fd].text) { wchar_t w; return fread(&w, 2, 1, f) == 1 ? w : WEOF; } int c = fgetc(f); if (c == EOF) return WEOF; if (c < 0x81) return (wint_t)c; char b[2] = {(char)c, (char)fgetc(f)}; wchar_t w; return mbtowc(&w, b, 2) > 0 ? w : WEOF; } wint_t fputwc(wchar_t c, FILE* f) { file_put(f, &c, 1); return c; } wint_t getwc(FILE* f) { return fgetwc(f); } wint_t putwc(wchar_t c, FILE* f) { return fputwc(c, f); } wint_t ungetwc(wint_t c, FILE* f) { if (c == WEOF) return WEOF; if (c < 128) { ungetc(c, f); return c; } char b[4]; size_t l = wcrtomb(b, c, 0); while (l != (size_t)-1 && l) ungetc((BYTE)b[--l], f); return c; }
int _fseeki64(FILE* f, __int64 o, int w) { JFP(f)->flags &= ~1; if (w == SEEK_CUR) o -= JFP(f)->nback; JFP(f)->nback = 0; return _lseeki64(JFP(f)->fd, o, w) < 0 ? -1 : 0; } int fseek(FILE* f, long o, int w) { return _fseeki64(f, o, w); } __int64 _ftelli64(FILE* f) { __int64 r = _lseeki64(JFP(f)->fd, 0, SEEK_CUR); return r < 0 ? r : r - JFP(f)->nback; } long ftell(FILE* f) { return (long)_ftelli64(f); } int fgetpos(FILE* f, fpos_t* p) { *p = _ftelli64(f); return *p < 0 ? -1 : 0; } int fsetpos(FILE* f, const fpos_t* p) { return _fseeki64(f, *p, SEEK_SET); } void rewind(FILE* f) { _fseeki64(f, 0, SEEK_SET); clearerr(f); } void perror(const char* s) { fprintf(stderr, "%s: %s\n", s, strerror(errno)); }
}
static void file_put(FILE* f, const char* s, size_t n) { fwrite(s, 1, n, f); }
static void file_put(FILE* f, const wchar_t* s, size_t n) { char b[800]; size_t k = 0; for (size_t i = 0; i < n; ++i) { size_t l = wcrtomb(b + k, s[i], 0); if (l == (size_t)-1) b[k++] = '?'; else k += l; if (k > 790) { fwrite(b, 1, k, f); k = 0; } } if (k) fwrite(b, 1, k, f); }

/* ============================================================ scanf */
struct SF { const char* s; size_t n, at; FILE* f; };
static int peek(SF* i) { if (i->f) { int c = fgetc(i->f); if (c != EOF) ungetc(c, i->f); return c; } return i->at < i->n && i->s[i->at] ? (BYTE)i->s[i->at] : EOF; }
static void next(SF* i) { if (i->f) fgetc(i->f); ++i->at; }
static int scan(SF* in, const char* f, va_list v, int safe)       /* safe: scanf_s, letters come with the size of their place */
{
    int got = 0;
    for (; *f; ++f)
    {
        if (isspace((BYTE)*f)) { while (isspace(peek(in))) next(in); continue; }
        if (*f != '%') { if (peek(in) != (BYTE)*f) return got || peek(in) != EOF ? got : EOF; next(in); continue; }
        int skip = 0, width = 0, size = 0; ++f;
        if (*f == '*') { skip = 1; ++f; }
        while (*f >= '0' && *f <= '9') width = width * 10 + *f++ - '0';
        for (;; ++f) { if (*f == 'h') size = size == 1 ? 2 : 1; else if (*f == 'l') size = size == 3 ? 4 : 3; else if (*f == 'z' || *f == 'j' || *f == 't') size = 4; else if (*f == 'I' && f[1] == '6') { size = 4; f += 2; } else break; }
        int c = (BYTE)*f, max = width ? width : 0x7FFFFFFF; char b[500]; int n = 0;
        if (c == '%') { while (isspace(peek(in))) next(in); if (peek(in) != '%') return got; next(in); continue; }
        if (c == 'n') { if (!skip) *va_arg(v, int*) = (int)in->at; continue; }
        if (c != 'c' && c != '[') while (isspace(peek(in))) next(in);
        if (peek(in) == EOF) return got ? got : EOF;
        if (c == 'c' || c == 's' || c == '[')
        {
            char* d = skip ? 0 : va_arg(v, char*); unsigned room = safe && d ? va_arg(v, unsigned) : 0xFFFFFFFF; BYTE set[256]; int inv = 0;
            if (c == '[') { memset(set, 0, 256); ++f; if (*f == '^') { inv = 1; ++f; } const char* st = f; while (*f && (*f != ']' || f == st)) { if (f[1] == '-' && f[2] && f[2] != ']') { for (int k = (BYTE)*f; k <= (BYTE)f[2]; ++k) set[k] = 1; f += 3; } else set[(BYTE)*f++] = 1; } }
            if (c == 'c' && !width) max = 1;
            int p; while (n < max && (p = peek(in)) != EOF && (c == 'c' || (c == 's' ? !isspace(p) : set[p] != inv))) { if (d && (unsigned)n < room) d[n] = (char)p; ++n; next(in); }
            if (!n) return got;
            if (d && (unsigned)n + (c != 'c') > room) { *d = 0; errno = ENOMEM; return got; }
            if (d && c != 'c') d[n] = 0;
            if (!skip) ++got;
            continue;
        }
        int flt = c == 'f' || c == 'e' || c == 'g' || c == 'a' || c == 'E' || c == 'G', p; if (max > 499) max = 499;
        while (n < max && (p = peek(in)) != EOF && (isdigit(p) || ((p == '+' || p == '-') && (!n || (flt && (b[n - 1] | 32) == 'e'))) || (flt ? p == '.' || (p | 32) == 'e' : c == 'x' || c == 'X' || c == 'p' ? isxdigit(p) || ((p | 32) == 'x' && n && b[n - 1] == '0') : c == 'i' && (isxdigit(p) || (p | 32) == 'x')))) { b[n++] = (char)p; next(in); }
        b[n] = 0; if (!n || (n == 1 && !isalnum((BYTE)b[0]))) return got;
        if (skip) continue;
        void* d = va_arg(v, void*); ++got;
        if (flt) { if (size >= 3) *(double*)d = strtod(b, 0); else *(float*)d = strtof(b, 0); continue; }
        int base = c == 'x' || c == 'X' || c == 'p' ? 16 : c == 'o' ? 8 : c == 'i' ? 0 : 10; Q x = c == 'd' || c == 'i' ? (Q)strtoll(b, 0, base) : strtoull(b, 0, base);
        if (size == 4 || c == 'p') *(Q*)d = x; else if (size == 1) *(short*)d = (short)x; else if (size == 2) *(char*)d = (char)x; else *(int*)d = (int)x;
    }
    return got;
}
EXP int __stdio_common_vsscanf(Q opt, const char* s, size_t n, const char* f, _locale_t, va_list v) { SF i = {s, n, 0, 0}; return scan(&i, f, v, opt & 1); }
EXP int __stdio_common_vfscanf(Q opt, FILE* s, const char* f, _locale_t, va_list v) { SF i = {0, 0, 0, s}; return scan(&i, f, v, opt & 1); }

/* ============================================================ time */
static long long days(int y, int m, int d) { y -= m <= 2; long long e = (y >= 0 ? y : y - 399) / 400; unsigned a = (unsigned)(y - e * 400), b = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1); return e * 146097 + (long long)(a * 365 + a / 4 - a / 100 + b) - 719468; }
static void to_tm(__time64_t t, struct tm* r) { long long d = t / 86400, s = t % 86400; if (s < 0) { s += 86400; --d; } r->tm_hour = (int)(s / 3600); r->tm_min = (int)(s / 60 % 60); r->tm_sec = (int)(s % 60); r->tm_wday = (int)(((d + 4) % 7 + 7) % 7); long long z = d + 719468, e = (z >= 0 ? z : z - 146096) / 146097; unsigned a = (unsigned)(z - e * 146097), y = (a - a / 1460 + a / 36524 - a / 146096) / 365, dy = a - (365 * y + y / 4 - y / 100), mp = (5 * dy + 2) / 153; r->tm_mday = (int)(dy - (153 * mp + 2) / 5 + 1); int m = (int)(mp < 10 ? mp + 3 : mp - 9), Y = (int)(y + e * 400) + (m <= 2); r->tm_mon = m - 1; r->tm_year = Y - 1900; r->tm_yday = (int)(d - days(Y, 1, 1)); r->tm_isdst = 0; }
static long zone() { static long z = 99999999; if (z == 99999999) { SYSTEMTIME l; FILETIME f; GetLocalTime(&l); GetSystemTimeAsFileTime(&f); long long u = (long long)(((Q)f.dwHighDateTime << 32 | f.dwLowDateTime) / 10000000 - 11644473600ull), w = days(l.wYear, l.wMonth, l.wDay) * 86400 + l.wHour * 3600 + l.wMinute * 60 + l.wSecond; long d = (long)(w - u); z = (d + (d < 0 ? -450 : 450)) / 900 * 900; if (z > 50400 || z < -50400) z = 0; } return z; }
extern "C" {
__time64_t _time64(__time64_t* t) { FILETIME f; GetSystemTimeAsFileTime(&f); __time64_t r = (__time64_t)(((Q)f.dwHighDateTime << 32 | f.dwLowDateTime) / 10000000 - 11644473600ull); if (t) *t = r; return r; } time_t time(time_t* t) { return _time64(t); } double difftime(time_t a, time_t b) { return (double)(a - b); } clock_t clock(void) { static ULONGLONG s; if (!s) s = GetTickCount64() - 1; return (clock_t)(GetTickCount64() - s); }
errno_t _gmtime64_s(struct tm* r, const __time64_t* t) { if (!r || !t) return EINVAL; to_tm(*t, r); return 0; } errno_t _localtime64_s(struct tm* r, const __time64_t* t) { if (!r || !t) return EINVAL; to_tm(*t + zone(), r); return 0; } struct tm* _gmtime64(const __time64_t* t) { struct tm* r = &ptd()->tmbuf; to_tm(*t, r); return r; } struct tm* _localtime64(const __time64_t* t) { struct tm* r = &ptd()->tmbuf; to_tm(*t + zone(), r); return r; } struct tm* gmtime(const time_t* t) { return _gmtime64(t); } struct tm* localtime(const time_t* t) { return _localtime64(t); }
time_t mktime(struct tm* t) { int m = t->tm_mon, y = t->tm_year + 1900 + m / 12; m %= 12; if (m < 0) { m += 12; --y; } time_t r = days(y, m + 1, 1) * 86400 + (long long)(t->tm_mday - 1) * 86400 + (long long)t->tm_hour * 3600 + (long long)t->tm_min * 60 + t->tm_sec; to_tm(r, t); return r - zone(); } time_t _mktime64(struct tm* t) { return mktime(t); }
static const char* const DN[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"}; static const char* const MN[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
size_t strftime(char* d, size_t cap, const char* f, const struct tm* t)
{
    size_t n = 0; if (!d || !cap) return 0;
    for (; *f; ++f)
    {
        char b[80]; const char* s = b; b[0] = 0;
        if (*f != '%') { b[0] = *f; b[1] = 0; }
        else
        {
            ++f; if (*f == '#' || *f == 'E' || *f == 'O') ++f;
            int h = t->tm_hour, w = t->tm_wday;
            switch (*f)
            {
                case 'a': memcpy(b, DN[w], 3); b[3] = 0; break; case 'A': s = DN[w]; break; case 'b': case 'h': memcpy(b, MN[t->tm_mon], 3); b[3] = 0; break; case 'B': s = MN[t->tm_mon]; break;
                case 'c': strftime(b, 80, "%a %b %e %H:%M:%S %Y", t); break; case 'C': sprintf(b, "%02d", (t->tm_year + 1900) / 100); break; case 'd': sprintf(b, "%02d", t->tm_mday); break; case 'D': case 'x': strftime(b, 80, "%m/%d/%y", t); break; case 'e': sprintf(b, "%2d", t->tm_mday); break; case 'F': strftime(b, 80, "%Y-%m-%d", t); break;
                case 'H': sprintf(b, "%02d", h); break; case 'I': sprintf(b, "%02d", h % 12 ? h % 12 : 12); break; case 'j': sprintf(b, "%03d", t->tm_yday + 1); break; case 'm': sprintf(b, "%02d", t->tm_mon + 1); break; case 'M': sprintf(b, "%02d", t->tm_min); break; case 'n': s = "\n"; break; case 't': s = "\t"; break; case 'p': s = h < 12 ? "AM" : "PM"; break; case 'r': strftime(b, 80, "%I:%M:%S %p", t); break; case 'R': strftime(b, 80, "%H:%M", t); break;
                case 'S': sprintf(b, "%02d", t->tm_sec); break; case 'T': case 'X': strftime(b, 80, "%H:%M:%S", t); break; case 'u': sprintf(b, "%d", w ? w : 7); break; case 'w': sprintf(b, "%d", w); break; case 'U': sprintf(b, "%02d", (t->tm_yday + 7 - w) / 7); break; case 'W': sprintf(b, "%02d", (t->tm_yday + 7 - (w + 6) % 7) / 7); break;
                case 'y': sprintf(b, "%02d", t->tm_year % 100); break; case 'Y': sprintf(b, "%d", t->tm_year + 1900); break; case 'z': { long z = zone(); sprintf(b, "%c%02ld%02ld", z < 0 ? '-' : '+', labs(z) / 3600, labs(z) / 60 % 60); break; } case 'Z': s = zone() == 32400 ? "KST" : ""; break; case '%': s = "%"; break; case 0: --f; break;
            }
        }
        size_t l = strlen(s); if (n + l >= cap) { *d = 0; errno = ERANGE; return 0; } memcpy(d + n, s, l); n += l;
    }
    d[n] = 0; return n;
}
size_t wcsftime(wchar_t* d, size_t n, const wchar_t* f, const struct tm* t) { char a[400], b[600]; wcstombs(a, f, 400); size_t l = strftime(b, 600, a, t); if (!l || l >= n) return 0; return mbstowcs(d, b, n); } size_t _Strftime(char* d, size_t n, const char* f, const struct tm* t, void*) { return strftime(d, n, f, t); } size_t _Wcsftime(wchar_t* d, size_t n, const wchar_t* f, const struct tm* t, void*) { return wcsftime(d, n, f, t); }
static char* names(const char* const* l, int n) { char b[400]; int k = 0; for (int i = 0; i < n; ++i) k += sprintf(b + k, ":%.3s:%s", l[i], l[i]); return _strdup(b); } static wchar_t* wnames(const char* const* l, int n) { char* a = names(l, n); wchar_t b[400]; mbstowcs(b, a, 400); free(a); return _wcsdup(b); }
char* _Getdays(void) { return names(DN, 7); } char* _Getmonths(void) { return names(MN, 12); } wchar_t* _W_Getdays(void) { return wnames(DN, 7); } wchar_t* _W_Getmonths(void) { return wnames(MN, 12); } void* _Gettnames(void) { return calloc(1, 1024); } void* _W_Gettnames(void) { return calloc(1, 1024); }
char* asctime(const struct tm* t) { char* b = ptd()->timebuf; strftime(b, 32, "%a %b %e %H:%M:%S %Y\n", t); return b; } char* ctime(const time_t* t) { return asctime(localtime(t)); }

/* ============================================================ country: "C" only */
static char E0[] = "", DOT[] = "."; static wchar_t W0[] = L"", WDOT[] = L".";
struct lconv* localeconv(void) { static struct lconv l = {DOT, E0, E0, E0, E0, E0, E0, E0, E0, E0, 127, 127, 127, 127, 127, 127, 127, 127, WDOT, W0, W0, W0, W0, W0, W0, W0}; return &l; }
char* setlocale(int, const char*) { static char c[] = "C"; return c; } wchar_t* _wsetlocale(int, const wchar_t*) { static wchar_t c[] = L"C"; return c; } int _configthreadlocale(int) { return 2; } unsigned ___lc_codepage_func(void) { return 0; } unsigned ___lc_collate_cp_func(void) { return 0; } wchar_t** ___lc_locale_name_func(void) { static wchar_t* n[8]; return n; } int ___mb_cur_max_func(void) { return 2; }
static __crt_locale_pointers g_loc; _locale_t _create_locale(int, const char*) { return &g_loc; } void _free_locale(_locale_t) {} _locale_t _get_current_locale(void) { return &g_loc; } static CRITICAL_SECTION g_lcs; void _lock_locales(void) { if (!g_lcs.DebugInfo && !g_lcs.SpinCount) { InitializeCriticalSection(&g_lcs); g_lcs.SpinCount = 1; } EnterCriticalSection(&g_lcs); } void _unlock_locales(void) { LeaveCriticalSection(&g_lcs); }

/* ============================================================ words for errors */
static const char* const ES[] = {"No error", "Operation not permitted", "No such file or directory", "No such process", "Interrupted function call", "Input/output error", "No such device or address", "Arg list too long", "Exec format error", "Bad file descriptor", "No child processes", "Resource temporarily unavailable", "Not enough space", "Permission denied", "Bad address", "Unknown error", "Resource device", "File exists", "Improper link", "No such device", "Not a directory", "Is a directory", "Invalid argument", "Too many open files in system", "Too many open files", "Inappropriate I/O control operation", "Unknown error", "File too large", "No space left on device", "Invalid seek", "Read-only file system", "Too many links", "Broken pipe", "Domain error", "Result too large", "Unknown error", "Resource deadlock avoided", "Unknown error", "Filename too long", "No locks available", "Function not implemented", "Directory not empty", "Illegal byte sequence"};
char* strerror(int e) { char* b = ptd()->errbuf; strcpy(b, e >= 0 && e < (int)(sizeof(ES) / sizeof(*ES)) ? ES[e] : "Unknown error"); return b; } errno_t strerror_s(char* d, size_t n, int e) { return strncpy_s(d, n, strerror(e), _TRUNCATE) == EINVAL ? EINVAL : 0; }

/* ============================================================ start and end of a program */
typedef void (__cdecl* PVFV)(void); typedef int (__cdecl* PIFV)(void); typedef int (__cdecl* ONEXIT)(void); struct TABLE { ONEXIT *first, *last, *end; };
static SRWLOCK g_ex; static TABLE g_at; static int g_argc; static char** g_argv; static char* g_env[2]; static _crt_signal_t g_sig[32];
int _initialize_onexit_table(TABLE* t) { if (!t) return -1; if (t->first == t->end) t->first = t->last = t->end = 0; return 0; }
int _register_onexit_function(TABLE* t, ONEXIT f) { AcquireSRWLockExclusive(&g_ex); if (t->last == t->end) { size_t n = (size_t)(t->end - t->first), m = n ? n * 2 : 32; ONEXIT* p = (ONEXIT*)realloc(t->first, m * 8); if (!p) { ReleaseSRWLockExclusive(&g_ex); return -1; } t->first = p; t->last = p + n; t->end = p + m; } *t->last++ = f; ReleaseSRWLockExclusive(&g_ex); return 0; }
int _execute_onexit_table(TABLE* t) { while (t->first && t->last != t->first) { ONEXIT f = *--t->last; if (f) f(); } free(t->first); t->first = t->last = t->end = 0; return 0; }
int _crt_atexit(PVFV f) { return _register_onexit_function(&g_at, (ONEXIT)f); } int _crt_at_quick_exit(PVFV) { return 0; } int atexit(PVFV f) { return _crt_atexit(f); }
void _initterm(PVFV* a, PVFV* b) { for (; a < b; ++a) if (*a) (*a)(); } int _initterm_e(PIFV* a, PIFV* b) { for (; a < b; ++a) if (*a) { int r = (*a)(); if (r) return r; } return 0; }
void _cexit(void) { _execute_onexit_table(&g_at); } void _c_exit(void) {} void _exit(int c) { ExitProcess((UINT)c); } void _Exit(int c) { ExitProcess((UINT)c); } void exit(int c) { _cexit(); ExitProcess((UINT)c); } void quick_exit(int c) { ExitProcess((UINT)c); }
void abort(void) { if (g_sig[SIGABRT] && g_sig[SIGABRT] != SIG_IGN) g_sig[SIGABRT](SIGABRT); jg_log("[JGRT] abort\n"); ExitProcess(3); }
_crt_signal_t signal(int n, _crt_signal_t f) { if (n < 0 || n > 31) return SIG_ERR; _crt_signal_t o = g_sig[n]; g_sig[n] = f; return o; } int raise(int n) { if (n >= 0 && n < 32 && g_sig[n] && g_sig[n] != SIG_IGN) g_sig[n](n); else if (n == SIGABRT) abort(); return 0; }
int _configure_narrow_argv(int)
{
    if (g_argv) return 0;
    const char* c = GetCommandLineA(); char* b = _strdup(c ? c : "app"); int cap = 64; g_argv = (char**)calloc((size_t)cap, sizeof(char*));
    for (char* p = b; *p && g_argc < cap - 1; ) { while (*p == ' ' || *p == '\t') ++p; if (!*p) break; char* w = p; g_argv[g_argc++] = p; int q = 0; while (*p && (q || (*p != ' ' && *p != '\t'))) { if (*p == '"') { q = !q; ++p; continue; } *w++ = *p++; } if (*p) ++p; *w = 0; }
    return 0;
}
int* __p___argc(void) { _configure_narrow_argv(1); return &g_argc; } char*** __p___argv(void) { _configure_narrow_argv(1); return &g_argv; } int _initialize_narrow_environment(void) { return 0; } char** _get_initial_narrow_environment(void) { return g_env; } int _set_app_type(int) { return 0; } unsigned _set_abort_behavior(unsigned, unsigned) { return 0; } void _register_thread_local_exe_atexit_callback(void*) {} int _seh_filter_exe(unsigned long, PEXCEPTION_POINTERS) { return 0; } int _seh_filter_dll(unsigned long, PEXCEPTION_POINTERS) { return 0; } void** __pxcptinfoptrs(void) { static void* p; return &p; } char* getenv(const char*) { return 0; } int _getpid(void) { return (int)GetCurrentProcessId(); } int system(const char*) { return -1; } int _CrtDbgReport(int, const char*, int, const char*, const char*, ...) { return 0; }
int __isa_available = 1; UINT_PTR __security_cookie = 0x2B992DDFA232ull;
}
/* comparing and changing case for the C++ library: the kernel's converter first, then the wide functions */
EXP int __cdecl __crtCompareStringA(LPCWSTR, DWORD, LPCSTR a, int n, LPCSTR b, int m, int) { if (n < 0) n = (int)strlen(a); if (m < 0) m = (int)strlen(b); int k = memcmp(a, b, (size_t)(n < m ? n : m)); return k < 0 || (!k && n < m) ? CSTR_LESS_THAN : k || n > m ? CSTR_GREATER_THAN : CSTR_EQUAL; }
EXP int __cdecl __crtLCMapStringA(LPCWSTR, DWORD fl, LPCSTR a, int n, LPSTR d, int m, int, BOOL) { if (n < 0) n = (int)strlen(a) + 1; if (!m) return n; if (m < n) return 0; for (int i = 0; i < n; ++i) { BYTE c = (BYTE)a[i]; d[i] = (char)(c < 128 ? (fl & LCMAP_UPPERCASE ? toupper(c) : fl & LCMAP_LOWERCASE ? tolower(c) : c) : c); } return n; }
