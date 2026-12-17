#ifndef JG_E264_STRING_H
#define JG_E264_STRING_H
#include <stddef.h>
__declspec(dllimport) void *memcpy(void *dst, const void *src, size_t n);
__declspec(dllimport) void *memmove(void *dst, const void *src, size_t n);
__declspec(dllimport) void *memset(void *dst, int c, size_t n);
__declspec(dllimport) int memcmp(const void *a, const void *b, size_t n);
__declspec(dllimport) size_t strlen(const char *s);
__declspec(dllimport) int strncmp(const char *a, const char *b, size_t n);
#endif
