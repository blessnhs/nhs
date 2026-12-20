#ifndef JG_QJS_STDIO_H
#define JG_QJS_STDIO_H
#include <stddef.h>
#include <stdarg.h>
typedef void FILE;
extern FILE* stderr;
extern FILE* stdout;
extern FILE* stdin;
#define EOF (-1)
int snprintf(char* buf, size_t cap, const char* fmt, ...);
int vsnprintf(char* buf, size_t cap, const char* fmt, va_list ap);
int printf(const char* fmt, ...);
int fprintf(FILE* f, const char* fmt, ...);
int fputc(int c, FILE* f);
int fputs(const char* s, FILE* f);
size_t fwrite(const void* ptr, size_t sz, size_t nmemb, FILE* f);
int fflush(FILE* f);
int putchar(int c);
int puts(const char* s);
int sscanf(const char* s, const char* fmt, ...);
#endif
