/* jgwincrt.c - the start of a program with WinMain; see jgcrt.c */
__declspec(dllimport) char* GetCommandLineA(void);
__declspec(dllimport) void* GetModuleHandleA(const char* name);
void exit(int code);
void _jg_args(const char* c);
void _jg_ctors(void);
extern int WinMain(void* inst, void* prev, char* cmd, int show);

void _winstart(void)
{
    char* c = GetCommandLineA();
    _jg_args(c);
    _jg_ctors();
    if (*c == '"') { ++c; while (*c && *c != '"') ++c; if (*c) ++c; } else while (*c && *c != ' ') ++c;
    while (*c == ' ') ++c;
    exit(WinMain(GetModuleHandleA(0), 0, c, 1));
}
