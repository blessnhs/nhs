/* jgcrt.h - declarations of the C runtime that JGRT implements itself. The other headers in this folder only include this one;
 * they exist because the C++ library (github.com/microsoft/STL) asks for them by name. */
#pragma once
#pragma clang system_header
#define _VCRUNTIME_H
#define _INC_VCRUNTIME
#define _CRT_BEGIN_C_HEADER __pragma(pack(push, 8)) extern "C" {
#define _CRT_END_C_HEADER } __pragma(pack(pop))
#define _CRT_STDIO_INLINE inline
#define _CRTIMP
#ifdef JG_USER          /* a program that uses jgrt.dll */
#define JG_PORT __declspec(dllimport)
#else
#define JG_PORT __declspec(dllexport)
#endif
#define _CRTIMP2 JG_PORT
#define _CRTIMP1 JG_PORT
#define _CRTDATA2 JG_PORT
#define _ACRTIMP
#define _VCRTIMP
#define _MRTIMP
#define _DCRTIMP
#define _ACRTIMP_ALT
#define _CRT_STRINGIZE_(x) #x
#define _CRT_STRINGIZE(x) _CRT_STRINGIZE_(x)
#define _CRT_WIDE_(s) L ## s
#define _CRT_WIDE(s) _CRT_WIDE_(s)
#define _CRT_CONCATENATE_(a, b) a ## b
#define _CRT_CONCATENATE(a, b) _CRT_CONCATENATE_(a, b)
#define __CRTDECL __cdecl
#define __CLRCALL_OR_CDECL __cdecl
#define __CLRCALL_PURE_OR_CDECL __cdecl
#define __CLR_OR_THIS_CALL
#define __VCRTDECL __cdecl
#define _VCRT_ALIGN(x) __declspec(align(x))
#define _CRT_ALIGN(x) __declspec(align(x))
#define _VCRT_NOALIAS __declspec(noalias)
#define _VCRT_RESTRICT __declspec(restrict)
#define _CRTNOALIAS
#define _CRTRESTRICT
#define _CRTALLOCATOR
#define _CRT_UNUSED(x) (void)x
#define _HAS_EXCEPTIONS 1
#ifndef _HAS_NODISCARD
#define _HAS_NODISCARD 1
#endif
#define _NODISCARD [[nodiscard]]
#define _CRT_SATELLITE_2 JG_PORT
#define _CRT_SATELLITE_CODECVT_IDS JG_PORT
#define _CRT_SATELLITE_CODECVT_IDS_NOIMPORT
#define _PGLOBAL
#define _malloc_crt_t(t, n) jg_heap<t>((t*)malloc((n) * sizeof(t)))
#define _calloc_crt_t(t, n) jg_heap<t>((t*)calloc(n, sizeof(t)))
#define _realloc_crt realloc
#define EncodePointer(p) (p)
#define DecodePointer(p) (p)
#define _CRT_SATELLITE_1 JG_PORT
#define _wcsdup_dbg(s, t, f, l) _wcsdup(s)
#define MB_PRECOMPOSED 1
#define MB_ERR_INVALID_CHARS 8
#define __max(a, b) (((a) > (b)) ? (a) : (b))
#define __min(a, b) (((a) < (b)) ? (a) : (b))
#define _INTRIN_ACQUIRE(x) x
#define _INTRIN_RELEASE(x) x
#define _INTRIN_RELAXED(x) x
#define _MSVC_CONSTEXPR [[msvc::constexpr]]
#define _RPTF0(a, b) ((void)0)
#define _CRT_SECURE_INVALID_PARAMETER(x) ::_invalid_parameter_noinfo_noreturn()
#define _CRT_GUARDOVERFLOW
#define _MRTIMP2 JG_PORT
#define WCHAR_MIN 0
#define WCHAR_MAX 0xffff
#define _calloc_crt calloc
#define _malloc_crt malloc
#define _free_crt free
#define _CRT_BLOCK 2
#define _NLSCMPERROR 0x7fffffff
#define _malloc_dbg(n, t, f, l) malloc(n)
#define _calloc_dbg(n, c, t, f, l) calloc(n, c)
#define _free_dbg(p, t) free(p)
#define _ERRCHECK(x) ((void)(x))
#define _VALIDATE_RETURN(e, c, r) { if (!(e)) { errno = c; return r; } }
#define _EXIT_LOCK1 13
#define _HAS_CXX17 1
#define _HAS_CXX20 1
#define _HAS_CXX23 0
#define _VCRT_EXPORT_STD
#define _CRT_INSECURE_DEPRECATE(x)
#define _CRT_INSECURE_DEPRECATE_MEMORY(x)
#define _CRT_NONSTDC_DEPRECATE(x)
#define _CRT_SECURE_NO_WARNINGS
#define _CRT_HAS_CXX17 1
#define _CRT_BUILD_DESKTOP_APP 1
#define _UCRT_DISABLED_WARNINGS 4324
#define _STATIC_ASSERT(e) static_assert(e, #e)
#define _VCRT_COMPILER_PREPROCESSOR 1
#define _CONST_RETURN const
#define _WConst_return const
#include "sal.h"
#include <stddef.h>
#include <stdarg.h>
#include <limits.h>
#include <float.h>
typedef unsigned long long uintptr_t_; typedef unsigned __int64 size_t; typedef __int64 ptrdiff_t; typedef __int64 intptr_t; typedef unsigned __int64 uintptr_t;
#define _INTPTR_T_DEFINED
#define _UINTPTR_T_DEFINED
#define _VA_LIST_DEFINED
#define __crt_bool bool
typedef bool __vcrt_bool;
typedef unsigned short wint_t, wctype_t; typedef long __time32_t; typedef __int64 __time64_t; typedef __int64 time_t; typedef int errno_t; typedef size_t rsize_t; typedef unsigned short _ino_t; typedef unsigned int _dev_t; typedef long _off_t;
#define _ERRNO_T_DEFINED
#define _TRUNCATE ((size_t)-1)
#define WEOF ((wint_t)0xFFFF)
#define EOF (-1)
#ifndef NULL
#define NULL 0
#endif
typedef int (__cdecl* _CoreCrtNonSecureSearchSortCompareFunction)(void const*, void const*);

extern "C" {
void _lock_locales(void); void _unlock_locales(void);
/* ---- errors */
int* _errno(void); errno_t _set_errno(int); errno_t _get_errno(int*);
#define errno (*_errno())
unsigned long* __doserrno(void);
#define _doserrno (*__doserrno())
#define EPERM 1
#define ENOENT 2
#define ESRCH 3
#define EINTR 4
#define EIO 5
#define ENXIO 6
#define E2BIG 7
#define ENOEXEC 8
#define EBADF 9
#define ECHILD 10
#define EAGAIN 11
#define ENOMEM 12
#define EACCES 13
#define EFAULT 14
#define EBUSY 16
#define EEXIST 17
#define EXDEV 18
#define ENODEV 19
#define ENOTDIR 20
#define EISDIR 21
#define ENFILE 23
#define EMFILE 24
#define ENOTTY 25
#define EFBIG 27
#define ENOSPC 28
#define ESPIPE 29
#define EROFS 30
#define EMLINK 31
#define EPIPE 32
#define EDOM 33
#define EDEADLK 36
#define EDEADLOCK EDEADLK
#define ENAMETOOLONG 38
#define ENOLCK 39
#define ENOSYS 40
#define ENOTEMPTY 41
#define EINVAL 22
#define ERANGE 34
#define EILSEQ 42
#define STRUNCATE 80
#define EADDRINUSE 100
#define EADDRNOTAVAIL 101
#define EAFNOSUPPORT 102
#define EALREADY 103
#define EBADMSG 104
#define ECANCELED 105
#define ECONNABORTED 106
#define ECONNREFUSED 107
#define ECONNRESET 108
#define EDESTADDRREQ 109
#define EHOSTUNREACH 110
#define EIDRM 111
#define EINPROGRESS 112
#define EISCONN 113
#define ELOOP 114
#define EMSGSIZE 115
#define ENETDOWN 116
#define ENETRESET 117
#define ENETUNREACH 118
#define ENOBUFS 119
#define ENODATA 120
#define ENOLINK 121
#define ENOMSG 122
#define ENOPROTOOPT 123
#define ENOSR 124
#define ENOSTR 125
#define ENOTCONN 126
#define ENOTRECOVERABLE 127
#define ENOTSOCK 128
#define ENOTSUP 129
#define EOPNOTSUPP 130
#define EOTHER 131
#define EOVERFLOW 132
#define EOWNERDEAD 133
#define EPROTO 134
#define EPROTONOSUPPORT 135
#define EPROTOTYPE 136
#define ETIME 137
#define ETIMEDOUT 138
#define ETXTBSY 139
#define EWOULDBLOCK 140
void _invalid_parameter_noinfo(void); __declspec(noreturn) void _invalid_parameter_noinfo_noreturn(void); __declspec(noreturn) void _invoke_watson(wchar_t const*, wchar_t const*, wchar_t const*, unsigned int, uintptr_t);
void _invalid_parameter(wchar_t const*, wchar_t const*, wchar_t const*, unsigned int, uintptr_t);
/* ---- memory */
__declspec(allocator) void* malloc(size_t); void free(void*); void* calloc(size_t, size_t); void* realloc(void*, size_t); void* _recalloc(void*, size_t, size_t); size_t _msize(void*); void* _aligned_malloc(size_t, size_t); void _aligned_free(void*); int _callnewh(size_t); void* _malloc_base(size_t); void _free_base(void*); void* _calloc_base(size_t, size_t);
#define _alloca __builtin_alloca
void* memcpy(void*, const void*, size_t); void* memmove(void*, const void*, size_t); void* memset(void*, int, size_t); int memcmp(const void*, const void*, size_t);
errno_t memcpy_s(void*, rsize_t, const void*, rsize_t); errno_t memmove_s(void*, rsize_t, const void*, rsize_t);
/* ---- letters */
size_t strlen(const char*); size_t strnlen(const char*, size_t); int strcmp(const char*, const char*); int strncmp(const char*, const char*, size_t); int strcoll(const char*, const char*); size_t strxfrm(char*, const char*, size_t); size_t strcspn(const char*, const char*); size_t strspn(const char*, const char*); char* strcpy(char*, const char*); char* strcat(char*, const char*); char* strncpy(char*, const char*, size_t); char* strncat(char*, const char*, size_t); char* strtok(char*, const char*); char* strerror(int); errno_t strerror_s(char*, size_t, int); errno_t strcpy_s(char*, rsize_t, const char*); errno_t strcat_s(char*, rsize_t, const char*); errno_t strncpy_s(char*, rsize_t, const char*, rsize_t); char* _strdup(const char*); int _stricmp(const char*, const char*); int _strnicmp(const char*, const char*, size_t);
size_t wcslen(const wchar_t*); size_t wcsnlen(const wchar_t*, size_t); int wcscmp(const wchar_t*, const wchar_t*); int wcsncmp(const wchar_t*, const wchar_t*, size_t); int wcscoll(const wchar_t*, const wchar_t*); size_t wcsxfrm(wchar_t*, const wchar_t*, size_t); size_t wcscspn(const wchar_t*, const wchar_t*); size_t wcsspn(const wchar_t*, const wchar_t*); wchar_t* wcscpy(wchar_t*, const wchar_t*); wchar_t* wcscat(wchar_t*, const wchar_t*); wchar_t* wcsncpy(wchar_t*, const wchar_t*, size_t); wchar_t* wcsncat(wchar_t*, const wchar_t*, size_t); wchar_t* wcstok(wchar_t*, const wchar_t*, wchar_t**); errno_t wcscpy_s(wchar_t*, rsize_t, const wchar_t*); errno_t wcscat_s(wchar_t*, rsize_t, const wchar_t*); errno_t wcsncpy_s(wchar_t*, rsize_t, const wchar_t*, rsize_t); wchar_t* _wcsdup(const wchar_t*);
int isalpha(int); int isupper(int); int islower(int); int isdigit(int); int isxdigit(int); int isspace(int); int ispunct(int); int isblank(int); int isalnum(int); int isprint(int); int isgraph(int); int iscntrl(int); int toupper(int); int tolower(int);
int iswalpha(wint_t); int iswupper(wint_t); int iswlower(wint_t); int iswdigit(wint_t); int iswxdigit(wint_t); int iswspace(wint_t); int iswpunct(wint_t); int iswblank(wint_t); int iswalnum(wint_t); int iswprint(wint_t); int iswgraph(wint_t); int iswcntrl(wint_t); wint_t towupper(wint_t); wint_t towlower(wint_t); int iswctype(wint_t, wctype_t); wctype_t wctype(const char*); wint_t towctrans(wint_t, wctype_t); wctype_t wctrans(const char*);
#define _UPPER 0x01
#define _LOWER 0x02
#define _DIGIT 0x04
#define _SPACE 0x08
#define _PUNCT 0x10
#define _CONTROL 0x20
#define _BLANK 0x40
#define _HEX 0x80
#define _LEADBYTE 0x8000
#define _ALPHA (0x0100 | _UPPER | _LOWER)
const unsigned short* __pctype_func(void); const wctype_t* __pwctype_func(void);
#define _pctype (__pctype_func())
/* ---- numbers */
int abs(int); long labs(long); long long llabs(long long); typedef struct { int quot, rem; } div_t; typedef struct { long quot, rem; } ldiv_t; typedef struct { long long quot, rem; } lldiv_t; div_t div(int, int); ldiv_t ldiv(long, long); lldiv_t lldiv(long long, long long);
double atof(const char*); int atoi(const char*); long atol(const char*); long long atoll(const char*); double strtod(const char*, char**); float strtof(const char*, char**); long double strtold(const char*, char**); long strtol(const char*, char**, int); unsigned long strtoul(const char*, char**, int); long long strtoll(const char*, char**, int); unsigned long long strtoull(const char*, char**, int); double wcstod(const wchar_t*, wchar_t**); float wcstof(const wchar_t*, wchar_t**); long double wcstold(const wchar_t*, wchar_t**); long wcstol(const wchar_t*, wchar_t**, int); unsigned long wcstoul(const wchar_t*, wchar_t**, int); long long wcstoll(const wchar_t*, wchar_t**, int); unsigned long long wcstoull(const wchar_t*, wchar_t**, int);
int rand(void); void srand(unsigned); errno_t rand_s(unsigned*); void* bsearch(const void*, const void*, size_t, size_t, int (*)(const void*, const void*)); void qsort(void*, size_t, size_t, int (*)(const void*, const void*)); int system(const char*); char* getenv(const char*); 
#define RAND_MAX 0x7fff
#define MB_LEN_MAX 5
#define MB_CUR_MAX 2
#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1
/* ---- letters of more than a byte */
typedef struct _Mbstatet { unsigned long _Wchar; unsigned short _Byte, _State; } _Mbstatet; typedef _Mbstatet mbstate_t;
int mblen(const char*, size_t); int mbtowc(wchar_t*, const char*, size_t); size_t mbstowcs(wchar_t*, const char*, size_t); int wctomb(char*, wchar_t); size_t wcstombs(char*, const wchar_t*, size_t); wint_t btowc(int); int wctob(wint_t); size_t mbrlen(const char*, size_t, mbstate_t*); size_t mbrtowc(wchar_t*, const char*, size_t, mbstate_t*); size_t mbsrtowcs(wchar_t*, const char**, size_t, mbstate_t*); size_t wcrtomb(char*, wchar_t, mbstate_t*); size_t wcsrtombs(char*, const wchar_t**, size_t, mbstate_t*); int mbsinit(const mbstate_t*); errno_t wctomb_s(int*, char*, rsize_t, wchar_t); errno_t wcrtomb_s(size_t*, char*, rsize_t, wchar_t, mbstate_t*);
size_t mbrtoc16(char16_t*, const char*, size_t, mbstate_t*); size_t c16rtomb(char*, char16_t, mbstate_t*); size_t mbrtoc32(char32_t*, const char*, size_t, mbstate_t*); size_t c32rtomb(char*, char32_t, mbstate_t*);
/* ---- files */
typedef struct _iobuf { void* _Placeholder; } FILE; typedef __int64 fpos_t;
FILE* __acrt_iob_func(unsigned);
#define stdin (__acrt_iob_func(0))
#define stdout (__acrt_iob_func(1))
#define stderr (__acrt_iob_func(2))
#define BUFSIZ 512
#define _IOFBF 0
#define _IOLBF 0x40
#define _IONBF 4
#define L_tmpnam 260
#define TMP_MAX 32767
#define FOPEN_MAX 20
#define FILENAME_MAX 260
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
FILE* fopen(const char*, const char*); errno_t fopen_s(FILE**, const char*, const char*); FILE* _fsopen(const char*, const char*, int); FILE* _wfopen(const wchar_t*, const wchar_t*); FILE* _wfsopen(const wchar_t*, const wchar_t*, int); int fclose(FILE*); int fflush(FILE*); int feof(FILE*); int ferror(FILE*); void clearerr(FILE*); size_t fread(void*, size_t, size_t, FILE*); size_t fwrite(const void*, size_t, size_t, FILE*); int fgetc(FILE*); int getc(FILE*); int fputc(int, FILE*); int putc(int, FILE*); int ungetc(int, FILE*); char* fgets(char*, int, FILE*); int fputs(const char*, FILE*); wint_t fgetwc(FILE*); wint_t getwc(FILE*); wint_t fputwc(wchar_t, FILE*); wint_t putwc(wchar_t, FILE*); wint_t ungetwc(wint_t, FILE*); wchar_t* fgetws(wchar_t*, int, FILE*); int fputws(const wchar_t*, FILE*); int fwide(FILE*, int); wint_t getwchar(void); wint_t putwchar(wchar_t); int getchar(void); int putchar(int); int puts(const char*); void perror(const char*); int fseek(FILE*, long, int); long ftell(FILE*); int _fseeki64(FILE*, __int64, int); __int64 _ftelli64(FILE*); int fgetpos(FILE*, fpos_t*); int fsetpos(FILE*, const fpos_t*); void rewind(FILE*); void setbuf(FILE*, char*); int setvbuf(FILE*, char*, int, size_t); int remove(const char*); int rename(const char*, const char*); FILE* tmpfile(void); char* tmpnam(char*); FILE* freopen(const char*, const char*, FILE*); void _lock_file(FILE*); void _unlock_file(FILE*); int _get_stream_buffer_pointers(FILE*, char***, char***, int**); int _fileno(FILE*); int _isatty(int); intptr_t _get_osfhandle(int); int _fclose_nolock(FILE*); int _putch(int); wint_t _putwch(wchar_t); size_t _fwrite_nolock(const void*, size_t, size_t, FILE*); int _fputc_nolock(int, FILE*); int _setmode(int, int);
int _scprintf(const char*, ...); int _scwprintf(const wchar_t*, ...); int __stdcall MultiByteToWideChar(unsigned, unsigned long, const char*, int, wchar_t*, int); int printf(const char*, ...); int fprintf(FILE*, const char*, ...); int sprintf(char*, const char*, ...); int snprintf(char*, size_t, const char*, ...); int vprintf(const char*, va_list); int vfprintf(FILE*, const char*, va_list); int vsprintf(char*, const char*, va_list); int vsnprintf(char*, size_t, const char*, va_list); int sprintf_s(char*, size_t, const char*, ...); int scanf(const char*, ...); int fscanf(FILE*, const char*, ...); int sscanf(const char*, const char*, ...); int vscanf(const char*, va_list); int vfscanf(FILE*, const char*, va_list); int vsscanf(const char*, const char*, va_list);
int wprintf(const wchar_t*, ...); int fwprintf(FILE*, const wchar_t*, ...); int swprintf(wchar_t*, size_t, const wchar_t*, ...); int vwprintf(const wchar_t*, va_list); int vfwprintf(FILE*, const wchar_t*, va_list); int vswprintf(wchar_t*, size_t, const wchar_t*, va_list); int swprintf_s(wchar_t*, size_t, const wchar_t*, ...); int wscanf(const wchar_t*, ...); int fwscanf(FILE*, const wchar_t*, ...); int swscanf(const wchar_t*, const wchar_t*, ...); int vwscanf(const wchar_t*, va_list); int vfwscanf(FILE*, const wchar_t*, va_list); int vswscanf(const wchar_t*, const wchar_t*, va_list);
#define _SH_DENYRW 0x10
#define _SH_DENYWR 0x20
#define _SH_DENYRD 0x30
#define _SH_DENYNO 0x40
/* ---- time */
struct tm { int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst; }; struct timespec { time_t tv_sec; long tv_nsec; }; struct _timespec64 { __time64_t tv_sec; long tv_nsec; }; typedef long clock_t;
#define CLOCKS_PER_SEC ((clock_t)1000)
#define TIME_UTC 1
clock_t clock(void); time_t time(time_t*); double difftime(time_t, time_t); time_t mktime(struct tm*); char* asctime(const struct tm*); char* ctime(const time_t*); struct tm* gmtime(const time_t*); struct tm* localtime(const time_t*); errno_t gmtime_s(struct tm*, const time_t*); errno_t localtime_s(struct tm*, const time_t*); size_t strftime(char*, size_t, const char*, const struct tm*); size_t wcsftime(wchar_t*, size_t, const wchar_t*, const struct tm*); int timespec_get(struct timespec*, int);
char* _Getdays(void); char* _Getmonths(void); void* _Gettnames(void); wchar_t* _W_Getdays(void); wchar_t* _W_Getmonths(void); void* _W_Gettnames(void); size_t _Strftime(char*, size_t, const char*, const struct tm*, void*); size_t _Wcsftime(wchar_t*, size_t, const wchar_t*, const struct tm*, void*);
/* ---- country */
struct lconv { char *decimal_point, *thousands_sep, *grouping, *int_curr_symbol, *currency_symbol, *mon_decimal_point, *mon_thousands_sep, *mon_grouping, *positive_sign, *negative_sign, int_frac_digits, frac_digits, p_cs_precedes, p_sep_by_space, n_cs_precedes, n_sep_by_space, p_sign_posn, n_sign_posn; wchar_t *_W_decimal_point, *_W_thousands_sep, *_W_int_curr_symbol, *_W_currency_symbol, *_W_mon_decimal_point, *_W_mon_thousands_sep, *_W_positive_sign, *_W_negative_sign; };
typedef struct __crt_locale_pointers { struct __crt_locale_data* locinfo; struct __crt_multibyte_data* mbcinfo; } __crt_locale_pointers; typedef __crt_locale_pointers* _locale_t;
#define LC_ALL 0
#define LC_COLLATE 1
#define LC_CTYPE 2
#define LC_MONETARY 3
#define LC_NUMERIC 4
#define LC_TIME 5
#define LC_MIN 0
#define LC_MAX 5
char* setlocale(int, const char*); wchar_t* _wsetlocale(int, const wchar_t*); struct lconv* localeconv(void); int _configthreadlocale(int); unsigned ___lc_codepage_func(void); wchar_t** ___lc_locale_name_func(void); unsigned ___lc_collate_cp_func(void); int ___mb_cur_max_func(void); _locale_t _create_locale(int, const char*); void _free_locale(_locale_t); _locale_t _get_current_locale(void);
/* ---- ends */
__declspec(noreturn) void abort(void); __declspec(noreturn) void exit(int); __declspec(noreturn) void _exit(int); __declspec(noreturn) void _Exit(int); __declspec(noreturn) void quick_exit(int); int atexit(void (*)(void)); int at_quick_exit(void (*)(void)); __declspec(noreturn) void terminate(void);
typedef void (__cdecl* terminate_handler)(void); typedef void (__cdecl* unexpected_handler)(void); typedef void (__cdecl* _purecall_handler)(void); typedef int (__cdecl* _PNH)(size_t); typedef void (__cdecl* _invalid_parameter_handler)(wchar_t const*, wchar_t const*, wchar_t const*, unsigned int, uintptr_t);
terminate_handler set_terminate(terminate_handler); terminate_handler _get_terminate(void); unexpected_handler set_unexpected(unexpected_handler);
typedef unsigned (__stdcall* _beginthreadex_proc_type)(void*); uintptr_t _beginthreadex(void*, unsigned, _beginthreadex_proc_type, void*, unsigned, unsigned*); void _endthreadex(unsigned); int _getpid(void);
/* ---- exceptions */
struct _EXCEPTION_POINTERS; void** __current_exception(void); void** __current_exception_context(void); int* __processing_throw(void); bool __uncaught_exception(void); int __uncaught_exceptions(void);
struct __std_exception_data { char const* _What; bool _DoFree; }; void __std_exception_copy(__std_exception_data const*, __std_exception_data*); void __std_exception_destroy(__std_exception_data*);
struct __type_info_node; extern __type_info_node __type_info_root_node; struct __std_type_info_data { const char* _UndecoratedName; const char _DecoratedName[1]; __std_type_info_data() = delete; __std_type_info_data(const __std_type_info_data&) = delete; __std_type_info_data(__std_type_info_data&&) = delete; __std_type_info_data& operator=(const __std_type_info_data&) = delete; __std_type_info_data& operator=(__std_type_info_data&&) = delete; }; int __std_type_info_compare(const __std_type_info_data*, const __std_type_info_data*); size_t __std_type_info_hash(const __std_type_info_data*); const char* __std_type_info_name(__std_type_info_data*, __type_info_node*);
int _CrtDbgReport(int, const char*, int, const char*, const char*, ...);
typedef enum { _crt_unknown_app, _crt_console_app, _crt_gui_app } _crt_app_type;
void* memchr_(const void*, int, size_t);
/* ---- mathematics */
double ceil(double); double floor(double); double sqrt(double); double fabs(double); double ldexp(double, int); double frexp(double, int*); double modf(double, double*); double fmod(double, double); double pow(double, double); double exp(double); double log(double); double log10(double); double log2(double); double exp2(double); double expm1(double); double log1p(double); double sin(double); double cos(double); double tan(double); double asin(double); double acos(double); double atan(double); double atan2(double, double); double sinh(double); double cosh(double); double tanh(double); double asinh(double); double acosh(double); double atanh(double); double cbrt(double); double hypot(double, double); double round(double); double trunc(double); double rint(double); double nearbyint(double); double copysign(double, double); double erf(double); double erfc(double); double tgamma(double); double lgamma(double); double logb(double); double nextafter(double, double); double nexttoward(double, long double); double remainder(double, double); double remquo(double, double, int*); double scalbn(double, int); double scalbln(double, long); double fdim(double, double); double fmax(double, double); double fmin(double, double); double fma(double, double, double); int ilogb(double); long lrint(double); long lround(double); long long llrint(double); long long llround(double); double nan(const char*);
float ceilf(float); float floorf(float); float sqrtf(float); float fabsf(float); float ldexpf(float, int); float frexpf(float, int*); float modff(float, float*); float fmodf(float, float); float powf(float, float); float expf(float); float logf(float); float log10f(float); float log2f(float); float exp2f(float); float expm1f(float); float log1pf(float); float sinf(float); float cosf(float); float tanf(float); float asinf(float); float acosf(float); float atanf(float); float atan2f(float, float); float sinhf(float); float coshf(float); float tanhf(float); float asinhf(float); float acoshf(float); float atanhf(float); float cbrtf(float); float hypotf(float, float); float roundf(float); float truncf(float); float rintf(float); float nearbyintf(float); float copysignf(float, float); float erff(float); float erfcf(float); float tgammaf(float); float lgammaf(float); float logbf(float); float nextafterf(float, float); float nexttowardf(float, long double); float remainderf(float, float); float remquof(float, float, int*); float scalbnf(float, int); float scalblnf(float, long); float fdimf(float, float); float fmaxf(float, float); float fminf(float, float); float fmaf(float, float, float); int ilogbf(float); long lrintf(float); long lroundf(float); long long llrintf(float); long long llroundf(float); float nanf(const char*);
long double ceill(long double); long double floorl(long double); long double sqrtl(long double); long double fabsl(long double); long double ldexpl(long double, int); long double frexpl(long double, int*); long double modfl(long double, long double*); long double fmodl(long double, long double); long double powl(long double, long double); long double expl(long double); long double logl(long double); long double log10l(long double); long double log2l(long double); long double exp2l(long double); long double expm1l(long double); long double log1pl(long double); long double sinl(long double); long double cosl(long double); long double tanl(long double); long double asinl(long double); long double acosl(long double); long double atanl(long double); long double atan2l(long double, long double); long double sinhl(long double); long double coshl(long double); long double tanhl(long double); long double asinhl(long double); long double acoshl(long double); long double atanhl(long double); long double cbrtl(long double); long double hypotl(long double, long double); long double roundl(long double); long double truncl(long double); long double rintl(long double); long double nearbyintl(long double); long double copysignl(long double, long double); long double erfl(long double); long double erfcl(long double); long double tgammal(long double); long double lgammal(long double); long double logbl(long double); long double nextafterl(long double, long double); long double nexttowardl(long double, long double); long double remainderl(long double, long double); long double remquol(long double, long double, int*); long double scalbnl(long double, int); long double scalblnl(long double, long); long double fdiml(long double, long double); long double fmaxl(long double, long double); long double fminl(long double, long double); long double fmal(long double, long double, long double); int ilogbl(long double); long lrintl(long double); long lroundl(long double); long long llrintl(long double); long long llroundl(long double); long double nanl(const char*);
short _dtest(double*); short _ldtest(long double*); short _fdtest(float*); short _dclass(double); short _ldclass(long double); short _fdclass(float); int _dsign(double); int _ldsign(long double); int _fdsign(float); int _dpcomp(double, double); int _ldpcomp(long double, long double); int _fdpcomp(float, float);
}
#define HUGE_VAL ((double)__builtin_huge_val())
#define HUGE_VALF __builtin_huge_valf()
#define HUGE_VALL __builtin_huge_vall()
#define INFINITY __builtin_huge_valf()
#define NAN __builtin_nanf("0")
#define FP_INFINITE 1
#define FP_NAN 2
#define FP_NORMAL (-1)
#define FP_SUBNORMAL (-2)
#define FP_ZERO 0
#define _FINITE (-1)
#define _DENORM (-2)
#define _INFCODE 1
#define _NANCODE 2
#define FP_ILOGB0 (-0x7fffffff - 1)
#define FP_ILOGBNAN 0x7fffffff
typedef float float_t; typedef double double_t;
extern "C++" {
inline const void* memchr(const void* s, int c, size_t n) { return __builtin_memchr(s, c, n); } inline void* memchr(void* s, int c, size_t n) { return __builtin_memchr(s, c, n); }
}
extern "C" { const char* __jg_strchr(const char*, int); const char* __jg_strrchr(const char*, int); const char* __jg_strstr(const char*, const char*); const char* __jg_strpbrk(const char*, const char*); const wchar_t* __jg_wcschr(const wchar_t*, wchar_t); const wchar_t* __jg_wcsrchr(const wchar_t*, wchar_t); const wchar_t* __jg_wcsstr(const wchar_t*, const wchar_t*); const wchar_t* __jg_wcspbrk(const wchar_t*, const wchar_t*); }
#ifndef JG_NO_STR_OVERLOADS
extern "C++" {
template <class T> struct jg_heap { T* p; explicit jg_heap(T* q) : p(q) {} jg_heap(jg_heap&& o) : p(o.p) { o.p = 0; } ~jg_heap() { free(p); } T* get() const { return p; } T& operator[](size_t i) const { return p[i]; } explicit operator bool() const { return p != 0; } T* detach() { T* q = p; p = 0; return q; } };
#define JG_TWO(name, T, A) inline const T* name(const T* s, A a) { return __jg_##name(s, a); } inline T* name(T* s, A a) { return (T*)__jg_##name(s, a); }
JG_TWO(strchr, char, int) JG_TWO(strrchr, char, int) JG_TWO(strstr, char, const char*) JG_TWO(strpbrk, char, const char*) JG_TWO(wcschr, wchar_t, wchar_t) JG_TWO(wcsrchr, wchar_t, wchar_t) JG_TWO(wcsstr, wchar_t, const wchar_t*) JG_TWO(wcspbrk, wchar_t, const wchar_t*)
inline wchar_t* wmemcpy(wchar_t* d, const wchar_t* s, size_t n) { return (wchar_t*)memcpy(d, s, n * 2); } inline wchar_t* wmemmove(wchar_t* d, const wchar_t* s, size_t n) { return (wchar_t*)memmove(d, s, n * 2); } inline wchar_t* wmemset(wchar_t* d, wchar_t c, size_t n) { for (size_t i = 0; i < n; ++i) d[i] = c; return d; }
inline int wmemcmp(const wchar_t* a, const wchar_t* b, size_t n) { for (; n; ++a, ++b, --n) if (*a != *b) return *a < *b ? -1 : 1; return 0; } inline const wchar_t* wmemchr(const wchar_t* s, wchar_t c, size_t n) { for (; n; ++s, --n) if (*s == c) return s; return 0; } inline wchar_t* wmemchr(wchar_t* s, wchar_t c, size_t n) { return (wchar_t*)wmemchr((const wchar_t*)s, c, n); }
 inline long abs(long x) { return x < 0 ? -x : x; } inline long long abs(long long x) { return x < 0 ? -x : x; } inline ldiv_t div(long a, long b) { return ldiv(a, b); } inline lldiv_t div(long long a, long long b) { return lldiv(a, b); }

inline int fpclassify(float x) { return _fdtest(&x); } inline int fpclassify(double x) { return _dtest(&x); } inline int fpclassify(long double x) { return _ldtest(&x); }
inline bool signbit(float x) { return __builtin_signbit(x); } inline bool signbit(double x) { return __builtin_signbit(x); } inline bool signbit(long double x) { return __builtin_signbit(x); }
template <class T> inline bool isfinite(T x) { return __builtin_isfinite(x); } template <class T> inline bool isinf(T x) { return __builtin_isinf(x); } template <class T> inline bool isnan(T x) { return __builtin_isnan(x); } template <class T> inline bool isnormal(T x) { return __builtin_isnormal(x); } template <class T, class U> inline bool isgreater(T x, U y) { return x > y; } template <class T, class U> inline bool isgreaterequal(T x, U y) { return x >= y; } template <class T, class U> inline bool isless(T x, U y) { return x < y; } template <class T, class U> inline bool islessequal(T x, U y) { return x <= y; } template <class T, class U> inline bool islessgreater(T x, U y) { return x < y || x > y; } template <class T, class U> inline bool isunordered(T x, U y) { return __builtin_isunordered(x, y); }
}
#endif
