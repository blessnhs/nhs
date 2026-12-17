#ifndef JG_E264_PROFILEAPI_H
#define JG_E264_PROFILEAPI_H
#include <stdint.h>
typedef union { int64_t QuadPart; } LARGE_INTEGER;
static inline int QueryPerformanceFrequency(LARGE_INTEGER *f) { if (f) f->QuadPart = 1000000; return 1; }
static inline int QueryPerformanceCounter(LARGE_INTEGER *c) { if (c) c->QuadPart = 0; return 1; }
#endif
