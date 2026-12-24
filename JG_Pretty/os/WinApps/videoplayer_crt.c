// C runtime for videoplayer.exe (built by videoplayer_build.sh).
//
// mingw-w64 programs use msvcrt.dll, and the JG OS kernel has only a part of it. This file replaces it, so
// that videoplayer.exe needs nothing but KERNEL32, USER32, GDI32, WINMM and bcrypt. It holds only what the
// player, FFmpeg, zlib and libstdc++ link to; files are read with the Win32 functions, so stdio is empty.
#define _CRT_RAND_S
#define _CRTIMP                    // the functions are here, not in a DLL
#define __USE_MINGW_ANSI_STDIO 0
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <errno.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>
#include <emmintrin.h>

#pragma GCC diagnostic ignored "-Wattributes"

// Defines the pointer that code compiled with dllimport declarations calls through
#define IMP(name) void* __imp_##name = (void*)name;

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int);
int __cdecl __mingw_vsnwprintf(wchar_t*, size_t, const wchar_t*, va_list);
void __main(void);
void _pei386_runtime_relocator(void);

// ---------------------------------------------------------------------------
// Memory
// ---------------------------------------------------------------------------
void* memcpy(void* dst, const void* src, size_t n)
{
    uint8_t* d = dst;
    const uint8_t* s = src;
    if (n >= 16) {
        __m128i last = _mm_loadu_si128((const __m128i*)(s + n - 16));
        uint8_t* end = d + n - 16;
        if (n >= 2048) {
            void* rd = d;
            const void* rs = s;
            __asm__ volatile("rep movsb" : "+D"(rd), "+S"(rs), "+c"(n) : : "memory");
            return dst;
        }
        for (; d < end; d += 16, s += 16) _mm_storeu_si128((__m128i*)d, _mm_loadu_si128((const __m128i*)s));
        _mm_storeu_si128((__m128i*)end, last);
        return dst;
    }
    for (size_t i = 0; i < n; i++) d[i] = s[i];
    return dst;
}

void* memmove(void* dst, const void* src, size_t n)
{
    uint8_t* d = dst;
    const uint8_t* s = src;
    if ((size_t)(d - s) >= n) {
        if ((size_t)(s - d) >= n) return memcpy(dst, src, n);
        size_t i = 0;
        for (; i + 16 <= n; i += 16) _mm_storeu_si128((__m128i*)(d + i), _mm_loadu_si128((const __m128i*)(s + i)));
        for (; i < n; i++) d[i] = s[i];
        return dst;
    }
    for (; n >= 16; n -= 16) _mm_storeu_si128((__m128i*)(d + n - 16), _mm_loadu_si128((const __m128i*)(s + n - 16)));
    while (n--) d[n] = s[n];
    return dst;
}

void* memset(void* dst, int c, size_t n)
{
    uint8_t* d = dst;
    if (n >= 16) {
        __m128i v = _mm_set1_epi8((char)c);
        uint8_t* end = d + n - 16;
        for (; d < end; d += 16) _mm_storeu_si128((__m128i*)d, v);
        _mm_storeu_si128((__m128i*)end, v);
        return dst;
    }
    for (size_t i = 0; i < n; i++) d[i] = (uint8_t)c;
    return dst;
}

int memcmp(const void* a, const void* b, size_t n)
{
    const uint8_t *x = a, *y = b;
    for (; n; n--, x++, y++) if (*x != *y) return *x - *y;
    return 0;
}

void* memchr(const void* s, int c, size_t n)
{
    const uint8_t* p = s;
    for (; n; n--, p++) if (*p == (uint8_t)c) return (void*)p;
    return NULL;
}

void* malloc(size_t n)
{
    void* p = HeapAlloc(GetProcessHeap(), 0, n ? n : 1);
    if (!p) errno = ENOMEM;
    return p;
}

void free(void* p)
{
    if (p) HeapFree(GetProcessHeap(), 0, p);
}

void* realloc(void* p, size_t n)
{
    if (!p) return malloc(n);
    void* q = HeapReAlloc(GetProcessHeap(), 0, p, n ? n : 1);
    if (!q) errno = ENOMEM;
    return q;
}

void* calloc(size_t n, size_t size)
{
    if (size && n > SIZE_MAX / size) return NULL;
    void* p = malloc(n * size);
    if (p) memset(p, 0, n * size);
    return p;
}

// Aligned blocks keep the start and the size of the block in front of the data
typedef struct { void* base; size_t size; } AlignedHead;

void* _aligned_malloc(size_t n, size_t align)
{
    if (align < 16) align = 16;
    if (n > SIZE_MAX - align - sizeof(AlignedHead)) return NULL;
    uint8_t* base = malloc(n + align + sizeof(AlignedHead));
    if (!base) return NULL;
    uint8_t* p = (uint8_t*)(((uintptr_t)base + sizeof(AlignedHead) + align - 1) & ~(uintptr_t)(align - 1));
    ((AlignedHead*)p)[-1] = (AlignedHead){ base, n };
    return p;
}

void _aligned_free(void* p)
{
    if (p) free(((AlignedHead*)p)[-1].base);
}

void* _aligned_realloc(void* p, size_t n, size_t align)
{
    if (!p) return _aligned_malloc(n, align);
    if (!n) { _aligned_free(p); return NULL; }
    void* q = _aligned_malloc(n, align);
    if (!q) return NULL;
    size_t old = ((AlignedHead*)p)[-1].size;
    memcpy(q, p, old < n ? old : n);
    _aligned_free(p);
    return q;
}
IMP(_aligned_malloc) IMP(_aligned_free) IMP(_aligned_realloc)

// ---------------------------------------------------------------------------
// Strings
// ---------------------------------------------------------------------------
size_t strlen(const char* s) { const char* p = s; while (*p) p++; return (size_t)(p - s); }
size_t wcslen(const wchar_t* s) { const wchar_t* p = s; while (*p) p++; return (size_t)(p - s); }
char* strcpy(char* d, const char* s) { char* r = d; while ((*d++ = *s++)) {} return r; }
wchar_t* wcscpy(wchar_t* d, const wchar_t* s) { wchar_t* r = d; while ((*d++ = *s++)) {} return r; }
wchar_t* wcscat(wchar_t* d, const wchar_t* s) { wcscpy(d + wcslen(d), s); return d; }

int strcmp(const char* a, const char* b)
{
    while (*a && *a == *b) { a++; b++; }
    return (uint8_t)*a - (uint8_t)*b;
}

int strncmp(const char* a, const char* b, size_t n)
{
    for (; n; n--, a++, b++) {
        if (*a != *b) return (uint8_t)*a - (uint8_t)*b;
        if (!*a) break;
    }
    return 0;
}

int tolower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
int isspace(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
int isxdigit(int c) { return (c >= '0' && c <= '9') || (tolower(c) >= 'a' && tolower(c) <= 'f'); }

int _strnicmp(const char* a, const char* b, size_t n)
{
    for (; n; n--, a++, b++) {
        int x = tolower((uint8_t)*a), y = tolower((uint8_t)*b);
        if (x != y) return x - y;
        if (!x) break;
    }
    return 0;
}
IMP(_strnicmp)

char* strchr(const char* s, int c)
{
    for (;; s++) {
        if (*s == (char)c) return (char*)s;
        if (!*s) return NULL;
    }
}

char* strrchr(const char* s, int c)
{
    const char* r = NULL;
    for (;; s++) {
        if (*s == (char)c) r = s;
        if (!*s) return (char*)r;
    }
}

char* strstr(const char* s, const char* what)
{
    size_t n = strlen(what);
    for (; *s; s++) if (!strncmp(s, what, n)) return (char*)s;
    return n ? NULL : (char*)s;
}

size_t strspn(const char* s, const char* set)
{
    size_t n = 0;
    while (s[n] && strchr(set, s[n])) n++;
    return n;
}

size_t strcspn(const char* s, const char* set)
{
    size_t n = 0;
    while (s[n] && !strchr(set, s[n])) n++;
    return n;
}

char* strerror(int e) { (void)e; return "error"; }

// One character per byte: only ASCII text of FFmpeg goes through these. Korean text uses the Win32 functions.
size_t mbrtowc(wchar_t* w, const char* s, size_t n, mbstate_t* st)
{
    (void)st;
    if (!s) return 0;
    if (!n) return (size_t)-2;
    if (w) *w = (uint8_t)*s;
    return *s != 0;
}
size_t mbrlen(const char* s, size_t n, mbstate_t* st) { return mbrtowc(NULL, s, n, st); }
size_t wcrtomb(char* s, wchar_t w, mbstate_t* st)
{
    (void)st;
    if (s) *s = w < 256 ? (char)w : '?';
    return 1;
}

// ---------------------------------------------------------------------------
// Numbers
// ---------------------------------------------------------------------------
static unsigned long long ParseNumber(const char* s, char** end, int base, unsigned long long max, int isSigned)
{
    const char* p = s;
    while (isspace((uint8_t)*p)) p++;
    int neg = *p == '-';
    if (*p == '-' || *p == '+') p++;
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] | 32) == 'x' && isxdigit((uint8_t)p[2])) { p += 2; base = 16; }
    if (base == 0) base = *p == '0' ? 8 : 10;
    unsigned long long limit = isSigned && neg ? max + 1 : max, v = 0;
    int any = 0, over = 0;
    for (;; p++) {
        int c = (uint8_t)*p, d = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'z' ? (c | 32) - 'a' + 10 : 99;
        if (d >= base) break;
        any = 1;
        if (over || v > (limit - (unsigned)d) / (unsigned)base) over = 1;
        else v = v * (unsigned)base + (unsigned)d;
    }
    if (end) *end = (char*)(any ? p : s);
    if (over) { errno = ERANGE; if (!isSigned) return max; v = limit; }
    return neg ? 0 - v : v;
}
long strtol(const char* s, char** e, int b) { return (long)ParseNumber(s, e, b, LONG_MAX, 1); }
unsigned long strtoul(const char* s, char** e, int b) { return (unsigned long)ParseNumber(s, e, b, ULONG_MAX, 0); }
long long strtoll(const char* s, char** e, int b) { return (long long)ParseNumber(s, e, b, LLONG_MAX, 1); }
unsigned long long strtoull(const char* s, char** e, int b) { return ParseNumber(s, e, b, ULLONG_MAX, 0); }
int atoi(const char* s) { return (int)strtol(s, NULL, 10); }
__int64 _atoi64(const char* s) { return strtoll(s, NULL, 10); }
IMP(_atoi64)

double acos(double x) { return (double)acosl(x); }
double asin(double x) { return (double)asinl(x); }
double atan(double x) { return (double)atanl(x); }
double tan(double x) { return (double)tanl(x); }
double cosh(double x) { return (double)coshl(x); }
double sinh(double x) { return (double)sinhl(x); }
double tanh(double x) { return (double)tanhl(x); }
double log10(double x) { return (double)log10l(x); }
double frexp(double x, int* e) { return (double)frexpl(x, e); }
double _hypot(double x, double y) { return (double)hypotl(x, y); }
#undef __setusermatherr
void __setusermatherr(int (__cdecl* f)(struct _exception*)) { (void)f; }

static unsigned g_rand = 1;
int rand(void) { g_rand = g_rand * 214013u + 2531011u; return (g_rand >> 16) & 0x7fff; }

errno_t rand_s(unsigned* v) { *v = (unsigned)rand() ^ (unsigned)rand() << 15 ^ GetTickCount(); return 0; }
IMP(rand_s)

void qsort(void* base, size_t count, size_t size, int (*cmp)(const void*, const void*))
{
    uint8_t* a = base;
    for (size_t gap = count / 2; gap; gap /= 2)
        for (size_t i = gap; i < count; i++)
            for (size_t j = i; j >= gap; j -= gap) {
                uint8_t *x = a + (j - gap) * size, *y = a + j * size;
                if (cmp(x, y) <= 0) break;
                for (size_t k = 0; k < size; k++) { uint8_t t = x[k]; x[k] = y[k]; y[k] = t; }
            }
}

void* bsearch(const void* key, const void* base, size_t count, size_t size, int (*cmp)(const void*, const void*))
{
    size_t lo = 0, hi = count;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        const void* p = (const uint8_t*)base + mid * size;
        int r = cmp(key, p);
        if (!r) return (void*)p;
        if (r < 0) hi = mid;
        else lo = mid + 1;
    }
    return NULL;
}

// ---------------------------------------------------------------------------
// Formatted text. In a wide format of Visual C++ %s is a wide string and %S a narrow one, mingw has it the
// other way round.
// ---------------------------------------------------------------------------
int _snwprintf(wchar_t* out, size_t n, const wchar_t* fmt, ...)
{
    wchar_t f[256];
    size_t i = 0;
    int spec = 0;
    for (; fmt[i] && i < 255; i++) {
        wchar_t c = fmt[i];
        if (c == L'%') spec = !spec;
        else if (spec && ((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z')) && !strchr("hlLjztIw", (char)c)) {
            if (c == L's') c = L'S';
            else if (c == L'S') c = L's';
            spec = 0;
        }
        f[i] = c;
    }
    f[i] = 0;
    va_list ap;
    va_start(ap, fmt);
    int r = __mingw_vsnwprintf(out, n, f, ap);
    va_end(ap);
    return r;
}
IMP(_snwprintf)

// ---------------------------------------------------------------------------
// Time (UTC only, for the dates in the files)
// ---------------------------------------------------------------------------
static int64_t DaysFromDate(int64_t y, int m, int d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

errno_t _gmtime64_s(struct tm* tm, const __time64_t* t)
{
    int64_t days = *t / 86400, rem = *t % 86400;
    if (rem < 0) { rem += 86400; days--; }
    int64_t z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    int mon = (int)(mp < 10 ? mp + 3 : mp - 9);
    int64_t year = yoe + era * 400 + (mon <= 2);
    memset(tm, 0, sizeof(*tm));
    tm->tm_sec = (int)(rem % 60);
    tm->tm_min = (int)(rem / 60 % 60);
    tm->tm_hour = (int)(rem / 3600);
    tm->tm_mday = (int)(doy - (153 * mp + 2) / 5 + 1);
    tm->tm_mon = mon - 1;
    tm->tm_year = (int)(year - 1900);
    tm->tm_wday = (int)(((days + 4) % 7 + 7) % 7);
    tm->tm_yday = (int)(days - DaysFromDate(year, 1, 1));
    return 0;
}
errno_t _localtime64_s(struct tm* tm, const __time64_t* t) { return _gmtime64_s(tm, t); }
__time64_t _mktime64(struct tm* tm)
{
    return DaysFromDate(tm->tm_year + 1900LL, tm->tm_mon + 1, tm->tm_mday) * 86400 +
           tm->tm_hour * 3600LL + tm->tm_min * 60LL + tm->tm_sec;
}
IMP(_gmtime64_s) IMP(_localtime64_s) IMP(_mktime64)

// %Y %m %d %H %M %S
size_t strftime(char* out, size_t max, const char* fmt, const struct tm* tm)
{
    size_t n = 0;
    for (; *fmt; fmt++) {
        int v = 0, width = 2;
        if (*fmt != '%') {
            if (n + 1 >= max) return 0;
            out[n++] = *fmt;
            continue;
        }
        switch (*++fmt) {
        case 'Y': v = tm->tm_year + 1900; width = 4; break;
        case 'm': v = tm->tm_mon + 1; break;
        case 'd': v = tm->tm_mday; break;
        case 'H': v = tm->tm_hour; break;
        case 'M': v = tm->tm_min; break;
        case 'S': v = tm->tm_sec; break;
        default: return 0;
        }
        if (n + (size_t)width >= max) return 0;
        for (int i = width - 1; i >= 0; i--, v /= 10) out[n + (size_t)i] = (char)('0' + v % 10);
        n += (size_t)width;
    }
    if (max) out[n] = 0;
    return n;
}

clock_t clock(void)
{
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (clock_t)((((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime) / 10000);
}

// ---------------------------------------------------------------------------
// Files of the C library: not used by the player
// ---------------------------------------------------------------------------
static FILE g_files[3];
FILE* __acrt_iob_func(unsigned i) { return &g_files[i < 3 ? i : 2]; }
IMP(__acrt_iob_func)
void _lock_file(FILE* f) { (void)f; }
void _unlock_file(FILE* f) { (void)f; }
size_t fwrite(const void* p, size_t size, size_t n, FILE* f) { (void)p; (void)size; (void)f; return n; }
size_t fread(void* p, size_t size, size_t n, FILE* f) { (void)p; (void)size; (void)n; (void)f; return 0; }
int fputs(const char* s, FILE* f) { (void)s; (void)f; return 0; }
int fputc(int c, FILE* f) { (void)f; return c; }
wint_t fputwc(wchar_t c, FILE* f) { (void)f; return c; }
int vfprintf(FILE* f, const char* fmt, va_list ap) { (void)f; (void)fmt; (void)ap; return 0; }
int __ms_fwprintf(FILE* f, const wchar_t* fmt, ...) { (void)f; (void)fmt; return 0; }
int getc(FILE* f) { (void)f; return EOF; }
int ungetc(int c, FILE* f) { (void)c; (void)f; return EOF; }
int fclose(FILE* f) { (void)f; return 0; }
int fflush(FILE* f) { (void)f; return 0; }
int setvbuf(FILE* f, char* b, int m, size_t n) { (void)f; (void)b; (void)m; (void)n; return 0; }
FILE* fdopen(int fd, const char* mode) { (void)fd; (void)mode; return NULL; }
int read(int fd, void* p, unsigned n) { (void)fd; (void)p; (void)n; return -1; }
int isatty(int fd) { (void)fd; return 0; }
int _sopen(const char* name, int flags, int share, ...) { (void)name; (void)flags; (void)share; errno = ENOENT; return -1; }
int _wsopen(const wchar_t* name, int flags, int share, ...) { (void)name; (void)flags; (void)share; errno = ENOENT; return -1; }
int _mkdir(const char* name) { (void)name; errno = EACCES; return -1; }
int _wmkdir(const wchar_t* name) { (void)name; errno = EACCES; return -1; }
IMP(_sopen) IMP(_wsopen) IMP(_mkdir) IMP(_wmkdir)

// ---------------------------------------------------------------------------
// Process
// ---------------------------------------------------------------------------
static int g_errno;
int* _errno(void) { return &g_errno; }
IMP(_errno)

char* getenv(const char* name) { (void)name; return NULL; }

struct lconv* localeconv(void)
{
    static struct lconv lc;
    lc.decimal_point = ".";
    lc.thousands_sep = lc.grouping = lc.int_curr_symbol = lc.currency_symbol = lc.mon_decimal_point = "";
    lc.mon_thousands_sep = lc.mon_grouping = lc.positive_sign = lc.negative_sign = "";
    lc._W_decimal_point = L".";
    lc._W_thousands_sep = lc._W_int_curr_symbol = lc._W_currency_symbol = L"";
    lc._W_mon_decimal_point = lc._W_mon_thousands_sep = lc._W_positive_sign = lc._W_negative_sign = L"";
    return &lc;
}

uintptr_t _beginthreadex(void* sec, unsigned stack, unsigned (__stdcall* fn)(void*), void* arg, unsigned flags, unsigned* id)
{
    return (uintptr_t)CreateThread(sec, stack, (LPTHREAD_START_ROUTINE)(void*)fn, arg, flags, (DWORD*)id);
}
IMP(_beginthreadex)

// Only libstdc++'s std::thread asks for this, the kernel does not have it
DWORD WINAPI GetThreadId(HANDLE h) { (void)h; return 0; }
IMP(GetThreadId)

static void (*g_atexit[64])(void);
static int g_atexitCount;
int atexit(void (*f)(void))
{
    if (g_atexitCount >= 64) return -1;
    g_atexit[g_atexitCount++] = f;
    return 0;
}

void abort(void)
{
    ExitProcess(3);
}

void WinMainCRTStartup(void)
{
    _pei386_runtime_relocator();
    __main(); // constructors of the C++ objects
    int code = WinMain(GetModuleHandleW(NULL), NULL, (char*)"", SW_SHOWNORMAL);
    while (g_atexitCount) g_atexit[--g_atexitCount]();
    ExitProcess((UINT)code);
}
