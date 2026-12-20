#ifndef JG_QJS_STDLIB_H
#define JG_QJS_STDLIB_H
#include <stddef.h>
#include <stdint.h>
void* malloc(size_t n);
void* calloc(size_t nmemb, size_t sz);
void* realloc(void* p, size_t n);
void  free(void* p);
static inline size_t _msize(void* p) { (void)p; return 0; }
void  abort(void);
void  exit(int code);
int   abs(int x);
long  strtol(const char* s, char** end, int base);
unsigned long strtoul(const char* s, char** end, int base);
double strtod(const char* s, char** end);
int   atoi(const char* s);
void  qsort(void* base, size_t nmemb, size_t sz, int (*cmp)(const void*, const void*));
#ifndef alloca
#define alloca(n) __builtin_alloca(n)
#endif
#endif
