/* jgextra.c - the C functions that are missing in the system; see jgcrt.c */
#include <stdarg.h>
#include <stddef.h>
typedef unsigned long long u64;
typedef struct _iobuf FILE;
__declspec(dllimport) unsigned GetCurrentDirectoryA(unsigned n, char* out);
__declspec(dllimport) int   SetCurrentDirectoryA(const char* path);
__declspec(dllimport) int   CreateDirectoryA(const char* path, void* sec);
__declspec(dllimport) int   RemoveDirectoryA(const char* path);
void*  malloc(size_t n);
void   abort(void);
int    remove(const char* path);
size_t strlen(const char* s);
int    fgetc(FILE* f);
int    vsnprintf(char* out, size_t cap, const char* fmt, va_list ap);
int    fprintf(FILE* f, const char* fmt, ...);
FILE*  __acrt_iob_func(unsigned i);
int    __stdio_common_vsscanf(u64 opt, const char* s, size_t n, const char* fmt, void* loc, va_list ap);
int    __stdio_common_vfscanf(u64 opt, FILE* f, const char* fmt, void* loc, va_list ap);

int sscanf(const char* s, const char* fmt, ...) { va_list a; int r; va_start(a, fmt); r = __stdio_common_vsscanf(0, s, (size_t)-1, fmt, 0, a); va_end(a); return r; }
int fscanf(FILE* f, const char* fmt, ...) { va_list a; int r; va_start(a, fmt); r = __stdio_common_vfscanf(0, f, fmt, 0, a); va_end(a); return r; }
int scanf(const char* fmt, ...) { va_list a; int r; va_start(a, fmt); r = __stdio_common_vfscanf(0, __acrt_iob_func(0), fmt, 0, a); va_end(a); return r; }
int _vsnprintf(char* o, size_t n, const char* f, va_list a) { return vsnprintf(o, n, f, a); }
int _snprintf(char* o, size_t n, const char* f, ...) { va_list a; int r; va_start(a, f); r = vsnprintf(o, n, f, a); va_end(a); return r; }
char* gets(char* s) { int c, n = 0; FILE* f = __acrt_iob_func(0); while ((c = fgetc(f)) != -1 && c != '\n') s[n++] = (char)c; s[n] = 0; return c == -1 && !n ? 0 : s; }

void _assert(const char* what, const char* file, unsigned line)
{
    fprintf(__acrt_iob_func(2), "Assertion failed: %s, %s:%u\n", what, file, line);
    abort();
}

static char* digits(u64 v, int neg, char* out, int base)
{
    char t[66];
    int n = 0, k = 0;
    if (base < 2 || base > 36) { *out = 0; return out; }
    do { int d = (int)(v % base); t[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); v /= base; } while (v);
    if (neg) out[k++] = '-';
    while (n) out[k++] = t[--n];
    out[k] = 0;
    return out;
}
char* _i64toa(long long v, char* out, int base) { int m = v < 0 && base == 10; return digits(m ? 0 - (u64)v : (u64)v, m, out, base); }
char* _ui64toa(u64 v, char* out, int base) { return digits(v, 0, out, base); }
char* _itoa(int v, char* out, int base) { return base == 10 ? _i64toa(v, out, 10) : digits((unsigned)v, 0, out, base); }
char* _ltoa(long v, char* out, int base) { return _itoa((int)v, out, base); }
char* _ultoa(unsigned long v, char* out, int base) { return digits((unsigned)v, 0, out, base); }
char* itoa(int v, char* out, int base) { return _itoa(v, out, base); }

char* _strlwr(char* s) { for (char* p = s; *p; ++p) if (*p >= 'A' && *p <= 'Z') *p += 32; return s; }
char* _strupr(char* s) { for (char* p = s; *p; ++p) if (*p >= 'a' && *p <= 'z') *p -= 32; return s; }
char* _strrev(char* s) { size_t n = strlen(s); for (size_t i = 0; i < n / 2; ++i) { char c = s[i]; s[i] = s[n - 1 - i]; s[n - 1 - i] = c; } return s; }

int _unlink(const char* p) { return remove(p); }
int _mkdir(const char* p) { return CreateDirectoryA(p, 0) ? 0 : -1; }
int _rmdir(const char* p) { return RemoveDirectoryA(p) ? 0 : -1; }
int _chdir(const char* p) { return SetCurrentDirectoryA(p) ? 0 : -1; }
char* _getcwd(char* out, int cap)
{
    if (!out && !(out = (char*)malloc((size_t)(cap = cap > 260 ? cap : 260)))) return 0;
    return GetCurrentDirectoryA((unsigned)cap, out) ? out : 0;
}

/* C:/a/../b -> C:/b. Good enough for the names that a program is given */
char* _fullpath(char* out, const char* in, size_t cap)
{
    char t[1024];
    int n = 0, k = 0;
    if (!cap) cap = 260;
    if (!out && !(out = (char*)malloc(cap))) return 0;
    if (!(in[0] && in[1] == ':'))
    {
        if (!GetCurrentDirectoryA(512, t)) return 0;
        n = (int)strlen(t);
        if (in[0] == '/' || in[0] == '\\') n = 2; else if (n && t[n - 1] != '/' && t[n - 1] != '\\') t[n++] = '/';
    }
    while (*in && n < 1000) t[n++] = *in++;
    t[n] = 0;
    for (int i = 0; i < n; )
    {
        int e = i;
        while (e < n && t[e] != '/' && t[e] != '\\') ++e;
        if (e - i == 2 && t[i] == '.' && t[i + 1] == '.') { if (k > 3) for (--k; k > 3 && out[k - 1] != '/'; --k) {} }
        else if (e > i && !(e - i == 1 && t[i] == '.'))
        {
            if ((size_t)(k + e - i + 2) > cap) return 0;
            while (i < e) out[k++] = t[i++];
            if (e < n) out[k++] = '/';
        }
        i = e + 1;
    }
    out[k] = 0;
    return out;
}

unsigned long long strtoull(const char* s, char** end, int base);
long long strtoll(const char* s, char** end, int base);
u64 _strtoui64(const char* s, char** end, int base) { return strtoull(s, end, base); }
long long _strtoi64(const char* s, char** end, int base) { return strtoll(s, end, base); }
