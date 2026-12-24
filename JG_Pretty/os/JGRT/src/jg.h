/* jg.h - shared by the parts of JGRT */
#pragma once
#include "Windows.h"
#include <intrin.h>
#define _byteswap_ulong(x) __builtin_bswap32(x)
static __forceinline void __writegsdword(unsigned long o, unsigned long v) { __asm__ volatile("movl %1, %%gs:(%0)" : : "r"((unsigned long long)o), "r"((unsigned)v) : "memory"); }
#define EXP extern "C"         /* found through jgrt.def */
/* What every thread has of its own */
struct PTD {
    int err; unsigned long doserr; EXCEPTION_RECORD* cur; CONTEXT* curctx; int throwing; unsigned rnd; char* tok; struct tm tmbuf; char timebuf[32]; char errbuf[96];
    LPTHREAD_START_ROUTINE fn; void* arg; void* atexit[16]; int natexit; HANDLE wake; void* slot[128]; };        /* slot: TlsAlloc and FlsAlloc */
struct PTD_END {
};
PTD* ptd();
extern "C" {
/* made for JGRT by the kernel: module number i of this process */
__declspec(dllimport) BOOL WINAPI JgModule(DWORD i, void** base, DWORD* size, char* name, DWORD cap);
void jg_log(const char* fmt, ...);
void jg_fatal(const char* what);
}
