#ifndef JG_QJS_SETJMP_H
#define JG_QJS_SETJMP_H
typedef long long jmp_buf[16];
static inline int setjmp(jmp_buf env) { (void)env; return 0; }
static inline void longjmp(jmp_buf env, int val) { (void)env; (void)val; for(;;){} }
#endif
