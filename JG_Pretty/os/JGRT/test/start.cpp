/* start.cpp - what Visual C++ puts in front of main(), for the test programs */
#include "Windows.h"
#include <intrin.h>
#pragma section(".tls", long, read, write)
#pragma section(".tls$ZZZ", long, read, write)
#pragma section(".CRT$XLA", long, read)
#pragma section(".CRT$XLZ", long, read)
#pragma section(".CRT$XCA", long, read)
#pragma section(".CRT$XCZ", long, read)
#pragma section(".CRT$XDA", long, read)
#pragma section(".CRT$XDZ", long, read)
extern "C" {
typedef void (*F)(); int main(int, char**); int* __p___argc(void); char*** __p___argv(void); int _configure_narrow_argv(int);
__declspec(allocate(".tls")) char _tls_start = 0; __declspec(allocate(".tls$ZZZ")) char _tls_end = 0; ULONG _tls_index;
__declspec(allocate(".CRT$XCA")) F xca[1] = {0}; __declspec(allocate(".CRT$XCZ")) F xcz[1] = {0}; __declspec(allocate(".CRT$XDA")) F xda[1] = {0}; __declspec(allocate(".CRT$XDZ")) F xdz[1] = {0};
static void NTAPI dyn(PVOID, DWORD why, PVOID) { if (why == 2) for (F* f = xda; f < xdz; ++f) if (*f) (*f)(); }
typedef void (NTAPI* CB)(PVOID, DWORD, PVOID); __declspec(allocate(".CRT$XLA")) CB xla[1] = {0}; __declspec(allocate(".CRT$XLZ")) CB xlz[1] = {0};
#pragma section(".CRT$XLC", long, read)
__declspec(allocate(".CRT$XLC")) CB xlc[1] = {dyn};
struct TD { void *a, *b, *i, *c; DWORD z, f; }; extern const TD _tls_used; const TD _tls_used = {&_tls_start, &_tls_end, &_tls_index, xla + 1, 0, 0};
int _fltused = 1; int __cdecl atexit(void (*f)(void)) { return 0; } bool __tls_guard; 
int mainCRTStartup() { _configure_narrow_argv(1); for (F* f = xca; f < xcz; ++f) if (*f) (*f)(); int r = main(*__p___argc(), *__p___argv()); exit(r); }
}
void* operator new(size_t n) { return malloc(n); } void operator delete(void* p) noexcept { free(p); } void operator delete(void* p, size_t) noexcept { free(p); } void* operator new[](size_t n) { return malloc(n); } void operator delete[](void* p) noexcept { free(p); } void operator delete[](void* p, size_t) noexcept { free(p); }
/* the parts that every program has of its own */
#include <xfacet>
#include <vcruntime_typeinfo.h>
static void* ti_gone(void* p, unsigned) { return p; } extern "C" void* const ti_vt[2] = {0, (void*)ti_gone}; __asm__(".globl \"??_7type_info@@6B@\"\n .set \"??_7type_info@@6B@\", ti_vt+8\n");
namespace std { void __cdecl _Facet_Register(_Facet_base*) {} }
