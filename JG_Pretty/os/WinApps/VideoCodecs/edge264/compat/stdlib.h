#ifndef JG_E264_STDLIB_H
#define JG_E264_STDLIB_H
#include <stddef.h>
#include <stdint.h>
__declspec(dllimport) void *malloc(size_t size);
__declspec(dllimport) void *calloc(size_t count, size_t size);
__declspec(dllimport) void *realloc(void *ptr, size_t size);
__declspec(dllimport) void free(void *ptr);
__declspec(dllimport) int atoi(const char *s);
static inline const char *getenv(const char *name) { (void)name; return "1"; }
static inline int abs(int x) { return x < 0 ? -x : x; }
static inline long long llabs(long long x) { return x < 0 ? -x : x; }
static inline void *_aligned_malloc(size_t size, size_t align)
{
    if (align < sizeof(void*)) align = sizeof(void*);
    void *raw = malloc(size + align + sizeof(void*));
    if (!raw) return NULL;
    uintptr_t addr = ((uintptr_t)raw + sizeof(void*) + align - 1) & ~(align - 1);
    ((void**)addr)[-1] = raw;
    return (void*)addr;
}
static inline void _aligned_free(void *ptr)
{
    if (ptr) free(((void**)ptr)[-1]);
}
#endif
