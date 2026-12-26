/* run_print.h - opens a file in the print app (WinApps/print), which is found from the place of this program */
#ifndef RUN_PRINT_H
#define RUN_PRINT_H
__declspec(dllimport) void* ShellExecuteA(void* w, const char* op, const char* file, const char* args, const char* dir, int show);

static int run_print(const char* file)
{
    char exe[300], arg[400];
    const char *c = GetCommandLineA(), *end = "print/print.exe";
    int n = 0, slash[2] = {0, 0}, quoted = c && *c == '"';
    if (!c || !file || !file[0]) return 0;
    for (c += quoted; *c && *c != (quoted ? '"' : ' ') && n < 250; ++c)
    {
        exe[n++] = *c == '\\' ? '/' : *c;
        if (exe[n - 1] == '/') { slash[0] = slash[1]; slash[1] = n; }
    }
    n = slash[0];
    while (*end) exe[n++] = *end++;
    exe[n] = 0;
    n = 0;
    arg[n++] = '"';
    while (*file && n < 390) arg[n++] = *file++;
    arg[n++] = '"';
    arg[n] = 0;
    return (long long)ShellExecuteA(0, "open", exe, arg, 0, 1) > 32;
}
#endif
