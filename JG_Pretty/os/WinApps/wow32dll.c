// DLL for wow32test.exe: imported by number, like Storm.dll by StarCraft
typedef unsigned int DWORD;
__declspec(dllimport) DWORD __stdcall GetCurrentThreadId(void);
int g_attach, g_threads, g_detach;
static __declspec(thread) int t_value = 77;

int __stdcall DllMain(void* h, DWORD reason, void* r)
{
    (void)h; (void)r;
    if (reason == 1) g_attach++;
    if (reason == 2) __sync_fetch_and_add(&g_threads, 1);
    if (reason == 3) __sync_fetch_and_add(&g_detach, 1);
    return 1;
}
int __stdcall DllAdd(int a, int b) { return a + b; }
int __stdcall DllState(int what) { return what == 0 ? g_attach : what == 1 ? g_threads : g_detach; }
int __stdcall DllTls(int add) { t_value += add; return t_value; }
#include "wow32tls.h"
