#ifndef JG_E264_STDIO_H
#define JG_E264_STDIO_H
#include <stddef.h>
#include <stdarg.h>
__declspec(dllimport) int snprintf(char *buf, size_t cap, const char *fmt, ...);
static inline int vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap) { (void)fmt; (void)ap; if (buf && cap) buf[0] = '\0'; return 0; }
#endif
