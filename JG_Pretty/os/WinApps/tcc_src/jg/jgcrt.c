/*
 * jgcrt.c - what a program made with tcc on JG OS needs besides the functions of the system: the start of the program
 * and the C functions that neither the kernel nor jgrt.dll has. Goes into lib/libtcc1.a.
 * Not part of TinyCC; written for JG OS. No code from other C libraries.
 */
#include <stddef.h>


__declspec(dllimport) void  ExitProcess(unsigned code);
void*  malloc(size_t n);
size_t strlen(const char* s);

/* ------------------------------------------------------------------- start */
int    __argc;
char** __argv;
static char* no_env[1];
char** _environ = no_env;
char*** _imp___environ = &_environ;       /* the headers take it for an import */

/* "a b" and \" as in Windows */
void _jg_args(const char* c)
{
    size_t n = strlen(c);
    char* o = (char*)malloc(n + 1);
    char** v = (char**)malloc((n / 2 + 2) * sizeof(char*));
    if (!o || !v) ExitProcess(255);
    __argc = 0;
    while (1)
    {
        int q = 0;
        while (*c == ' ' || *c == '\t') ++c;
        if (!*c) break;
        v[__argc++] = o;
        for (; *c && (q || (*c != ' ' && *c != '\t')); ++c)
        {
            if (*c == '\\' && c[1] == '"') *o++ = *++c;
            else if (*c == '"') q = !q;
            else *o++ = *c;
        }
        *o++ = 0;
    }
    v[__argc] = 0;
    __argv = v;
}

extern void (*__init_array_start[])(int, char**, char**);
extern void (*__init_array_end[])(int, char**, char**);

void _jg_ctors(void) { for (long long i = 0; &__init_array_start[i] < __init_array_end; ++i) (*__init_array_start[i])(__argc, __argv, _environ); }
