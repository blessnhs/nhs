/* copyright(C) 2003 H.Kawai (under KL-01). */
/**
 *  파일 : stdarg.h
 *
 *  전체 기능 : 가변 인자(...)를 다루는 매크로. gcc에 내장된 기능을 쓴다
 */

#if (!defined(STDARG_H))

#define STDARG_H	1

#if (defined(__cplusplus))
	extern "C" {
#endif

#define va_start(v,l)	__builtin_va_start((v),l)
#define va_end			__builtin_va_end
#define va_arg			__builtin_va_arg
#define va_copy(d,s)	__builtin_va_copy((d),(s))
#define	va_list			__builtin_va_list

#if (defined(__cplusplus))
	}
#endif

#endif
