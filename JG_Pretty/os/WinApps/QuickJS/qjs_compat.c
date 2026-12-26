/*
 * qjs_compat.c - Minimal freestanding runtime & IEEE-754 math shim for QuickJS
 * on JG OS Win64 PE32+ (zero POSIX / glibc dependencies).
 */
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "math.h"
#include "time.h"
#include "sys/time.h"

__declspec(dllimport) uint32_t GetTickCount(void);

int jg_qjs_errno = 0;
FILE* stderr = (FILE*)0;
FILE* stdout = (FILE*)0;
FILE* stdin  = (FILE*)0;

void abort(void) { exit(134); }
int fputc(int c, FILE* f) { (void)c; (void)f; return c; }
int fputs(const char* s, FILE* f) { (void)s; (void)f; return 0; }
size_t fwrite(const void* ptr, size_t sz, size_t nmemb, FILE* f) { (void)ptr; (void)f; return sz * nmemb; }
int fprintf(FILE* f, const char* fmt, ...) { (void)f; (void)fmt; return 0; }
int fflush(FILE* f) { (void)f; return 0; }
int sscanf(const char* s, const char* fmt, ...) { (void)s; (void)fmt; return 0; }
int vsnprintf(char* buf, size_t cap, const char* fmt, va_list ap)
{
    if (!buf || cap == 0) return 0;
    /* Simple freestanding formatter for QuickJS error/debug messages */
    size_t o = 0;
    for (const char* p = fmt; *p && o + 1 < cap; p++)
    {
        if (*p != '%') { buf[o++] = *p; continue; }
        p++;
        int isLong = 0;
        while (*p == '-' || *p == '+' || *p == ' ' || *p == '0' || *p == '#' || (*p >= '1' && *p <= '9') || *p == '.') p++;
        while (*p == 'l' || *p == 'z' || *p == 'h') { if (*p == 'l' || *p == 'z') isLong = 1; p++; }
        if (*p == '%') { buf[o++] = '%'; }
        else if (*p == 's')
        {
            const char* s = va_arg(ap, const char*);
            if (!s) s = "(null)";
            while (*s && o + 1 < cap) buf[o++] = *s++;
        }
        else if (*p == 'c') { buf[o++] = (char)va_arg(ap, int); }
        else if (*p == 'd' || *p == 'i')
        {
            long long v = isLong ? va_arg(ap, long long) : (long long)va_arg(ap, int);
            char tmp[32]; int n = 0;
            unsigned long long u = (v < 0) ? (unsigned long long)(-v) : (unsigned long long)v;
            if (v < 0 && o + 1 < cap) buf[o++] = '-';
            if (u == 0) tmp[n++] = '0';
            while (u > 0) { tmp[n++] = (char)('0' + (u % 10)); u /= 10; }
            while (n > 0 && o + 1 < cap) buf[o++] = tmp[--n];
        }
        else if (*p == 'u' || *p == 'x' || *p == 'X' || *p == 'p')
        {
            unsigned long long u = (isLong || *p == 'p') ? va_arg(ap, unsigned long long) : (unsigned long long)va_arg(ap, unsigned int);
            unsigned base = (*p == 'u') ? 10U : 16U;
            const char* hx = (*p == 'X') ? "0123456789ABCDEF" : "0123456789abcdef";
            char tmp[32]; int n = 0;
            if (u == 0) tmp[n++] = '0';
            while (u > 0) { tmp[n++] = hx[u % base]; u /= base; }
            while (n > 0 && o + 1 < cap) buf[o++] = tmp[--n];
        }
        else if (*p == 'g' || *p == 'f' || *p == 'e')
        {
            double v = va_arg(ap, double);
            int neg = (v < 0.0); if (neg) v = -v;
            if (neg && o + 1 < cap) buf[o++] = '-';
            long long ip = (long long)v;
            char tmp[32]; int n = 0;
            if (ip == 0) tmp[n++] = '0';
            while (ip > 0 && n < 30) { tmp[n++] = (char)('0' + (ip % 10)); ip /= 10; }
            while (n > 0 && o + 1 < cap) buf[o++] = tmp[--n];
        }
        else if (*p == '\0') break;
    }
    buf[o] = '\0';
    return (int)o;
}

char* strerror(int e) { (void)e; return (char*)"error"; }

unsigned long strtoul(const char* s, char** end, int base)
{
    return (unsigned long)strtol(s, end, base);
}

double strtod(const char* s, char** end)
{
    if (!s) { if (end) *end = (char*)s; return 0.0; }
    const char* p = s;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    else if (*p == '+') p++;
    double val = 0.0;
    int any = 0;
    while (*p >= '0' && *p <= '9') { val = val * 10.0 + (*p - '0'); p++; any = 1; }
    if (*p == '.')
    {
        p++;
        double frac = 0.1;
        while (*p >= '0' && *p <= '9') { val += (*p - '0') * frac; frac *= 0.1; p++; any = 1; }
    }
    if (any && (*p == 'e' || *p == 'E'))
    {
        p++;
        int eneg = 0;
        if (*p == '-') { eneg = 1; p++; }
        else if (*p == '+') p++;
        int ev = 0;
        while (*p >= '0' && *p <= '9') { ev = ev * 10 + (*p - '0'); p++; }
        double mul = 1.0, b = eneg ? 0.1 : 10.0;
        while (ev > 0) { if (ev & 1) mul *= b; b *= b; ev >>= 1; }
        val *= mul;
    }
    if (end) *end = (char*)(any ? p : s);
    return neg ? -val : val;
}

/* The clock of the scripts: the browser sets it from the clock of the computer and of the servers (qjs_set_clock) */
static long long g_clockMs = 1798761600000LL;      /* 2027-01-01, until it is set */
static uint32_t g_clockTick;
static int g_clockZone;                            /* minutes east of UTC */
void qjs_set_clock(long long unixMs, int zoneMinutes) { g_clockMs = unixMs; g_clockTick = GetTickCount(); g_clockZone = zoneMinutes; }
static long long clock_ms(void)
{
    uint32_t gone = GetTickCount() - g_clockTick;
    if (gone > 0x40000000U) { g_clockMs += gone; g_clockTick += gone; gone = 0; }
    return g_clockMs + gone;
}

time_t time(time_t* t)
{
    time_t v = clock_ms() / 1000;
    if (t) *t = v;
    return v;
}

int gettimeofday(struct timeval* tv, void* tz)
{
    (void)tz;
    if (tv)
    {
        long long ms = clock_ms();
        uint32_t lo, hi;
        __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
        tv->tv_sec = ms / 1000;
        tv->tv_usec = (long)((ms % 1000) * 1000 + lo % 1000);      /* also the seed of Math.random */
    }
    return 0;
}

struct tm* gmtime_r(const time_t* t, struct tm* out)
{
    if (!out) return (struct tm*)0;
    long long s = t ? (long long)(*t) : 0, days = s / 86400, r = s % 86400, era, y;
    unsigned doe, yoe, doy, mp;
    if (r < 0) { r += 86400; days--; }
    memset(out, 0, sizeof(*out));
    out->tm_sec = (int)(r % 60); out->tm_min = (int)(r / 60 % 60); out->tm_hour = (int)(r / 3600);
    out->tm_wday = (int)(((days + 4) % 7 + 7) % 7);
    days += 719468;
    era = (days >= 0 ? days : days - 146096) / 146097;
    doe = (unsigned)(days - era * 146097);
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    out->tm_mday = (int)(doy - (153 * mp + 2) / 5 + 1);
    out->tm_mon = (int)(mp < 10 ? mp + 2 : mp - 10);
    y = (long long)yoe + era * 400 + (out->tm_mon <= 1);
    out->tm_year = (int)(y - 1900);
    return out;
}
struct tm* localtime_r(const time_t* t, struct tm* out)
{
    time_t v = (t ? *t : 0) + g_clockZone * 60LL;
    if (!gmtime_r(&v, out)) return (struct tm*)0;
    out->tm_gmtoff = g_clockZone * 60L;
    return out;
}
struct tm* gmtime(const time_t* t) { static struct tm s; return gmtime_r(t, &s); }
struct tm* localtime(const time_t* t) { static struct tm s; return localtime_r(t, &s); }

/* --- Pure C IEEE-754 Math Functions --- */
static uint64_t f64_bits(double x) { uint64_t b; memcpy(&b, &x, 8); return b; }
static double bits_f64(uint64_t b) { double x; memcpy(&x, &b, 8); return x; }

/* Without the zone: QuickJS takes the difference of mktime(gmtime()) and mktime(localtime()) */
time_t mktime(struct tm* tm)
{
    long long y = tm->tm_year + 1900LL - (tm->tm_mon <= 1), era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400), mp = (unsigned)(tm->tm_mon + (tm->tm_mon > 1 ? -2 : 10));
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + (153 * mp + 2) / 5 + (unsigned)tm->tm_mday - 1;
    return (era * 146097 + (long long)doe - 719468) * 86400 + tm->tm_hour * 3600LL + tm->tm_min * 60LL + tm->tm_sec;
}
int clock_gettime(int clk, struct timespec* ts)
{
    (void)clk;
    if (ts)
    {
        uint32_t ms = GetTickCount();
        ts->tv_sec = (long long)(ms / 1000U);
        ts->tv_nsec = (long)((ms % 1000U) * 1000000U);
    }
    return 0;
}
double fabs(double x) { return bits_f64(f64_bits(x) & 0x7FFFFFFFFFFFFFFFULL); }
double sqrt(double x)
{
    if (isnan(x) || x < 0.0) return NAN;
    if (x == 0.0 || isinf(x)) return x;
    __asm__("sqrtsd %1, %0" : "=x"(x) : "x"(x));
    return x;
}

double trunc(double x)
{
    if (!isfinite(x) || x == 0.0) return x;
    uint64_t b = f64_bits(x);
    int e = (int)((b >> 52) & 0x7FF) - 1023;
    if (e < 0) return copysign(0.0, x);
    if (e >= 52) return x;
    uint64_t mask = (1ULL << (52 - e)) - 1ULL;
    return bits_f64(b & ~mask);
}
double floor(double x)
{
    double t = trunc(x);
    return (t > x) ? (t - 1.0) : t;
}
double ceil(double x)
{
    double t = trunc(x);
    return (t < x) ? (t + 1.0) : t;
}
double round(double x) { return (x >= 0.0) ? floor(x + 0.5) : ceil(x - 0.5); }
double rint(double x)  { return round(x); }
double lrint(double x) { return (double)(long long)round(x); }
double fmod(double x, double y)
{
    if (!isfinite(x) || y == 0.0) return NAN;
    return x - trunc(x / y) * y;
}
double fmax(double x, double y) { return isnan(x) ? y : (isnan(y) ? x : (x > y ? x : y)); }
double fmin(double x, double y) { return isnan(x) ? y : (isnan(y) ? x : (x < y ? x : y)); }
float  fmaxf(float x, float y)  { return (float)fmax(x, y); }
float  fminf(float x, float y)  { return (float)fmin(x, y); }

double scalbn(double x, int n)
{
    if (!isfinite(x) || x == 0.0) return x;
    double mul = (n >= 0) ? 2.0 : 0.5;
    int k = (n >= 0) ? n : -n;
    while (k > 0) { if (k & 1) x *= mul; mul *= mul; k >>= 1; }
    return x;
}
double ldexp(double x, int n) { return scalbn(x, n); }
double frexp(double x, int* exp)
{
    if (!isfinite(x) || x == 0.0) { if (exp) *exp = 0; return x; }
    uint64_t b = f64_bits(x);
    int e = (int)((b >> 52) & 0x7FF) - 1022;
    if (exp) *exp = e;
    b = (b & ~(0x7FFULL << 52)) | (1022ULL << 52);
    return bits_f64(b);
}
double modf(double x, double* iptr)
{
    double t = trunc(x);
    if (iptr) *iptr = t;
    return isinf(x) ? copysign(0.0, x) : (x - t);
}

double exp(double x)
{
    if (isnan(x)) return x;
    if (x > 709.0) return INFINITY;
    if (x < -745.0) return 0.0;
    double k = round(x / M_LN2);
    double r = x - k * M_LN2;
    double sum = 1.0, term = 1.0;
    for (int i = 1; i <= 16; i++) { term *= r / (double)i; sum += term; }
    return scalbn(sum, (int)k);
}
double expm1(double x) { return (fabs(x) < 1e-4) ? (x + 0.5 * x * x) : (exp(x) - 1.0); }

double log(double x)
{
    if (x < 0.0) return NAN;
    if (x == 0.0) return -INFINITY;
    if (!isfinite(x)) return x;
    int e = 0;
    double m = frexp(x, &e);
    if (m < M_SQRT1_2) { m *= 2.0; e--; }
    double t = (m - 1.0) / (m + 1.0);
    double t2 = t * t;
    double sum = 0.0, p = t;
    for (int i = 1; i <= 19; i += 2) { sum += p / (double)i; p *= t2; }
    return 2.0 * sum + (double)e * M_LN2;
}
double log1p(double x) { return (fabs(x) < 1e-4) ? (x - 0.5 * x * x) : log(1.0 + x); }
double log2(double x)  { return log(x) / M_LN2; }
double log10(double x) { return log(x) / M_LN10; }

double pow(double x, double y)
{
    if (y == 0.0) return 1.0;
    if (isnan(x) || isnan(y)) return NAN;
    if (x == 0.0) return (y > 0.0) ? 0.0 : INFINITY;
    if (x == 1.0) return 1.0;
    double iy = trunc(y);
    if (x < 0.0)
    {
        if (iy != y) return NAN;
        double r = exp(y * log(-x));
        return (((long long)iy) & 1) ? -r : r;
    }
    return exp(y * log(x));
}
double cbrt(double x)  { return (x < 0.0) ? -pow(-x, 1.0/3.0) : pow(x, 1.0/3.0); }
double hypot(double x, double y) { return sqrt(x*x + y*y); }

double sin(double x)
{
    if (!isfinite(x)) return NAN;
    x = fmod(x, 2.0 * M_PI);
    if (x > M_PI) x -= 2.0 * M_PI;
    if (x < -M_PI) x += 2.0 * M_PI;
    double sum = x, term = x, x2 = x * x;
    for (int i = 1; i <= 11; i++) { term *= -x2 / (double)((2*i)*(2*i+1)); sum += term; }
    return sum;
}
double cos(double x)  { return sin(x + M_PI * 0.5); }
double tan(double x)  { double c = cos(x); return (c == 0.0) ? INFINITY : (sin(x) / c); }
double atan(double x)
{
    if (isnan(x)) return x;
    int neg = 0; if (x < 0.0) { neg = 1; x = -x; }
    int inv = 0; if (x > 1.0) { inv = 1; x = 1.0 / x; }
    double sum = 0.0, p = x, x2 = x * x;
    for (int i = 0; i < 16; i++) { sum += ((i & 1) ? -p : p) / (double)(2*i + 1); p *= x2; }
    if (inv) sum = M_PI * 0.5 - sum;
    return neg ? -sum : sum;
}
double atan2(double y, double x)
{
    if (x > 0.0) return atan(y / x);
    if (x < 0.0 && y >= 0.0) return atan(y / x) + M_PI;
    if (x < 0.0 && y < 0.0)  return atan(y / x) - M_PI;
    if (x == 0.0 && y > 0.0) return M_PI * 0.5;
    if (x == 0.0 && y < 0.0) return -M_PI * 0.5;
    return 0.0;
}
double asin(double x) { return (fabs(x) > 1.0) ? NAN : atan2(x, sqrt(1.0 - x*x)); }
double acos(double x) { return (fabs(x) > 1.0) ? NAN : (M_PI * 0.5 - asin(x)); }
double sinh(double x) { double e = exp(x); return 0.5 * (e - 1.0 / e); }
double cosh(double x) { double e = exp(x); return 0.5 * (e + 1.0 / e); }
double tanh(double x) { if (x > 20.0) return 1.0; if (x < -20.0) return -1.0; double e = exp(2.0*x); return (e - 1.0)/(e + 1.0); }
double asinh(double x) { return log(x + sqrt(x*x + 1.0)); }
double acosh(double x) { return (x < 1.0) ? NAN : log(x + sqrt(x*x - 1.0)); }
double atanh(double x) { return (fabs(x) >= 1.0) ? NAN : 0.5 * log((1.0 + x)/(1.0 - x)); }

unsigned __int128 __udivti3(unsigned __int128 n, unsigned __int128 d)
{
    if (d == 0) return 0;
    unsigned __int128 q = 0, r = 0;
    for (int i = 127; i >= 0; i--)
    {
        r = (r << 1) | ((n >> i) & 1U);
        if (r >= d)
        {
            r -= d;
            q |= ((unsigned __int128)1U << i);
        }
    }
    return q;
}
