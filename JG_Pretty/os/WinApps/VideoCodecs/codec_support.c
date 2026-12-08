#include <stdint.h>
#include <stdlib.h>
#include <string.h>

__declspec(dllimport) void *GetProcessHeap(void);
__declspec(dllimport) void *HeapAlloc(void *heap, unsigned flags, size_t size);
__declspec(dllimport) int HeapFree(void *heap, unsigned flags, void *ptr);

typedef struct { size_t size; uint64_t alignment; } Allocation;

void *malloc(size_t size)
{
    if (size > 64U * 1024U * 1024U) return NULL;
    Allocation *block = HeapAlloc(GetProcessHeap(), 0, sizeof(*block) + (size ? size : 1));
    if (!block) return NULL;
    block->size = size;
    return block + 1;
}

void free(void *ptr)
{
    if (ptr) HeapFree(GetProcessHeap(), 0, (Allocation *)ptr - 1);
}

void *calloc(size_t count, size_t size)
{
    if (size && count > SIZE_MAX / size) return NULL;
    void *ptr = malloc(count * size);
    if (ptr) memset(ptr, 0, count * size);
    return ptr;
}

void *realloc(void *ptr, size_t size)
{
    if (!ptr) return malloc(size);
    if (!size) { free(ptr); return NULL; }
    Allocation *block = (Allocation *)ptr - 1;
    void *next = malloc(size);
    if (!next) return NULL;
    memcpy(next, ptr, block->size < size ? block->size : size);
    free(ptr);
    return next;
}

void *memcpy(void *dst, const void *src, size_t size)
{
    unsigned char *d = dst;
    const unsigned char *s = src;
    for (size_t i = 0; i < size; i++) d[i] = s[i];
    return dst;
}

void *memmove(void *dst, const void *src, size_t size)
{
    if ((uintptr_t)dst <= (uintptr_t)src) return memcpy(dst, src, size);
    unsigned char *d = dst;
    const unsigned char *s = src;
    while (size) { size--; d[size] = s[size]; }
    return dst;
}

void *memset(void *dst, int value, size_t size)
{
    unsigned char *d = dst;
    for (size_t i = 0; i < size; i++) d[i] = (unsigned char)value;
    return dst;
}

int memcmp(const void *a, const void *b, size_t size)
{
    const unsigned char *x = a, *y = b;
    for (size_t i = 0; i < size; i++)
        if (x[i] != y[i]) return (int)x[i] - y[i];
    return 0;
}

size_t strlen(const char *s)
{
    size_t size = 0;
    while (s[size]) size++;
    return size;
}

char *strdup(const char *str)
{
    size_t size = strlen(str) + 1;
    char *out = malloc(size);
    return out ? memcpy(out, str, size) : NULL;
}

int abs(int value) { return value < 0 ? (int)(0U - (unsigned)value) : value; }
void *helix_malloc(int size) { return size >= 0 ? malloc((size_t)size) : NULL; }
void helix_free(void *ptr) { free(ptr); }
int _fltused;

void *memchr(const void *ptr, int value, size_t size)
{
    const unsigned char *bytes = ptr;
    for (size_t i = 0; i < size; i++)
        if (bytes[i] == (unsigned char)value) return (void *)(bytes + i);
    return NULL;
}
