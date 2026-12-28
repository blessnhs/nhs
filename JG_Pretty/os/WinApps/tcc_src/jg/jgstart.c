/* jgstart.c - the start of a program with main; see jgcrt.c */
__declspec(dllimport) char* GetCommandLineA(void);
extern int    __argc;
extern char **__argv, **_environ;
void exit(int code);
void _jg_args(const char* c);
void _jg_ctors(void);
extern int main(int argc, char** argv, char** env);

void _start(void)
{
    _jg_args(GetCommandLineA());
    _jg_ctors();
    exit(main(__argc, __argv, _environ));
}
