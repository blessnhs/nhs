// Small runtime for the 32-bit DLLs of JG OS (no C library)
#ifndef RT32_H
#define RT32_H
#include <emmintrin.h>
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef int BOOL;
typedef struct { int l, t, r, b; } RECT;
#define NULL ((void*)0)
#define STD __stdcall
#ifdef __linux__
#define API extern
#undef STD
#define STD __attribute__((stdcall))
#else
#define API __declspec(dllimport)
#endif
API void* STD GetProcessHeap(void);
API void* STD HeapAlloc(void* h, u32 flags, u32 n);
API int   STD HeapFree(void* h, u32 flags, void* p);
API u32   STD HeapSize(void* h, u32 flags, const void* p);
API void  STD OutputDebugStringA(const char* s);

static inline void* mem_new(u32 n)
{
    u8* p = (u8*)HeapAlloc(GetProcessHeap(), 8, n + 32), *q;
    if (!p) return NULL;
    q = (u8*)(((u32)p + 32) & ~15u);
    ((void**)q)[-1] = p;
    return q;
}
static inline void mem_del(void* p) { if (p) HeapFree(GetProcessHeap(), 0, ((void**)p)[-1]); }
void* memcpy(void* d, const void* s, u32 n);
void* memset(void* d, int c, u32 n);
#ifdef RT32_IMPL
void* memcpy(void* d, const void* s, u32 n)
{
    void* r = d; u32 k = n >> 2;
    __asm__ volatile("rep movsl" : "+D"(d), "+S"(s), "+c"(k) : : "memory");
    k = n & 3;
    __asm__ volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(k) : : "memory");
    return r;
}
void* memset(void* d, int c, u32 n)
{
    void* r = d; u32 v = (c & 255) * 0x01010101u, k = n >> 2;
    __asm__ volatile("rep stosl" : "+D"(d), "+c"(k) : "a"(v) : "memory");
    k = n & 3;
    __asm__ volatile("rep stosb" : "+D"(d), "+c"(k) : "a"(v) : "memory");
    return r;
}
int memcmp(const void* a, const void* b, u32 n) { const u8 *x = a, *y = b; while (n--) { if (*x != *y) return *x - *y; x++; y++; } return 0; }
int _fltused = 0;
#endif
int memcmp(const void* a, const void* b, u32 n);

static inline void log_hex(const char* s, u32 v)
{
    char b[96]; int i = 0, k;
    while (s[i] && i < 80) { b[i] = s[i]; i++; }
    for (k = 28; k >= 0; k -= 4) b[i++] = "0123456789ABCDEF"[(v >> k) & 15];
    b[i++] = '\n'; b[i] = 0;
    OutputDebugStringA(b);
}

static inline float fsqrt(float x) { return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(x))); }
static inline float fabs_(float x) { return x < 0 ? -x : x; }
static inline int ffloor(float x) { int i = (int)x; return ((float)i > x) ? i - 1 : i; }
static inline __m128 v_floor(__m128 x)
{
    __m128 t = _mm_cvtepi32_ps(_mm_cvttps_epi32(x));
    return _mm_sub_ps(t, _mm_and_ps(_mm_cmpgt_ps(t, x), _mm_set1_ps(1.0f)));
}
static inline __m128 v_sel(__m128 m, __m128 a, __m128 b) { return _mm_or_ps(_mm_and_ps(m, a), _mm_andnot_ps(m, b)); }
// 2^x and log2(x) for four values, about 20 bits exact
static inline __m128 v_exp2(__m128 x)
{
    x = _mm_max_ps(_mm_min_ps(x, _mm_set1_ps(127.99f)), _mm_set1_ps(-126.0f));
    __m128 i = v_floor(x), f = _mm_sub_ps(x, i), p = _mm_set1_ps(1.8775767e-3f);
    p = _mm_add_ps(_mm_mul_ps(p, f), _mm_set1_ps(8.9893397e-3f));
    p = _mm_add_ps(_mm_mul_ps(p, f), _mm_set1_ps(5.5826318e-2f));
    p = _mm_add_ps(_mm_mul_ps(p, f), _mm_set1_ps(2.4015361e-1f));
    p = _mm_add_ps(_mm_mul_ps(p, f), _mm_set1_ps(6.9315308e-1f));
    p = _mm_add_ps(_mm_mul_ps(p, f), _mm_set1_ps(9.9999994e-1f));
    return _mm_mul_ps(p, _mm_castsi128_ps(_mm_slli_epi32(_mm_add_epi32(_mm_cvttps_epi32(i), _mm_set1_epi32(127)), 23)));
}
static inline __m128 v_log2(__m128 x)
{
    x = _mm_max_ps(x, _mm_set1_ps(1.17549435e-38f));
    __m128i b = _mm_castps_si128(x), e = _mm_sub_epi32(_mm_srli_epi32(_mm_sub_epi32(b, _mm_set1_epi32(0x3F3504F3)), 23), _mm_setzero_si128());
    e = _mm_srai_epi32(_mm_sub_epi32(b, _mm_set1_epi32(0x3F3504F3)), 23);
    __m128 m = _mm_castsi128_ps(_mm_sub_epi32(b, _mm_slli_epi32(e, 23)));     // 0.707 .. 1.414
    __m128 s = _mm_div_ps(_mm_sub_ps(m, _mm_set1_ps(1.0f)), _mm_add_ps(m, _mm_set1_ps(1.0f))), z = _mm_mul_ps(s, s);
    __m128 p = _mm_set1_ps(0.43429448f);
    p = _mm_add_ps(_mm_mul_ps(p, z), _mm_set1_ps(0.57677190f));
    p = _mm_add_ps(_mm_mul_ps(p, z), _mm_set1_ps(0.96179669f));
    p = _mm_add_ps(_mm_mul_ps(p, z), _mm_set1_ps(2.88539008f));
    return _mm_add_ps(_mm_mul_ps(p, s), _mm_cvtepi32_ps(e));
}
#endif
