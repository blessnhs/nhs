// wow32test: checks the 32-bit Windows support (WoW64) of JG OS the way old games use it.
//   fixed address 0x400000, a DLL imported by number, exceptions, TLS, threads, registry, files,
//   640x480 with 256 colours, streaming sound, timers.
// Results go to the debug log and to WOW32.LOG next to the program. "wow32test.exe quick" ends after the checks,
// "wow32test.exe crash" ends with an error that nobody handles.
typedef unsigned char BYTE; typedef unsigned short WORD; typedef unsigned int DWORD; typedef int BOOL; typedef void* PTR;
typedef unsigned long long QWORD;
#define API(r, n) __declspec(dllimport) r __stdcall n
#define NULL ((void*)0)

API(void, Sleep)(DWORD); API(void, ExitProcess)(DWORD); API(PTR, GetModuleHandleA)(const char*); API(char*, GetCommandLineA)(void);
API(void, OutputDebugStringA)(const char*); API(DWORD, GetLastError)(void); API(void, SetLastError)(DWORD); API(DWORD, GetTickCount)(void);
API(PTR, HeapAlloc)(PTR, DWORD, DWORD); API(PTR, HeapReAlloc)(PTR, DWORD, PTR, DWORD); API(BOOL, HeapFree)(PTR, DWORD, PTR); API(DWORD, HeapSize)(PTR, DWORD, PTR);
API(PTR, GetProcessHeap)(void); API(PTR, VirtualAlloc)(PTR, DWORD, DWORD, DWORD); API(BOOL, VirtualFree)(PTR, DWORD, DWORD); API(DWORD, VirtualQuery)(PTR, PTR, DWORD);
API(void, InitializeCriticalSection)(PTR); API(void, EnterCriticalSection)(PTR); API(void, LeaveCriticalSection)(PTR); API(void, DeleteCriticalSection)(PTR);
API(DWORD, TlsAlloc)(void); API(BOOL, TlsSetValue)(DWORD, PTR); API(PTR, TlsGetValue)(DWORD); API(BOOL, TlsFree)(DWORD);
API(PTR, CreateThread)(PTR, DWORD, PTR, PTR, DWORD, DWORD*); API(DWORD, ResumeThread)(PTR); API(DWORD, WaitForSingleObject)(PTR, DWORD);
API(DWORD, WaitForMultipleObjects)(DWORD, PTR*, BOOL, DWORD); API(BOOL, GetExitCodeThread)(PTR, DWORD*); API(BOOL, CloseHandle)(PTR);
API(PTR, CreateEventA)(PTR, BOOL, BOOL, const char*); API(BOOL, SetEvent)(PTR); API(PTR, CreateMutexA)(PTR, BOOL, const char*);
API(PTR, LoadLibraryA)(const char*); API(PTR, GetProcAddress)(PTR, const char*); API(DWORD, GetModuleFileNameA)(PTR, char*, DWORD);
API(PTR, _lopen)(const char*, int); API(int, _lread)(PTR, PTR, DWORD); API(int, _llseek)(PTR, int, int); API(PTR, _lclose)(PTR); API(BOOL, GlobalMemoryStatusEx)(DWORD*);
API(void, RaiseException)(DWORD, DWORD, DWORD, const DWORD*); API(void, RtlUnwind)(PTR, PTR, PTR, DWORD);
API(PTR, CreateFileA)(const char*, DWORD, DWORD, PTR, DWORD, DWORD, PTR); API(BOOL, ReadFile)(PTR, PTR, DWORD, DWORD*, PTR); API(BOOL, WriteFile)(PTR, const void*, DWORD, DWORD*, PTR);
API(DWORD, SetFilePointer)(PTR, int, PTR, DWORD); API(DWORD, GetFileSize)(PTR, DWORD*); API(DWORD, GetFileAttributesA)(const char*); API(BOOL, DeleteFileA)(const char*);
API(BOOL, MoveFileA)(const char*, const char*); API(PTR, FindFirstFileA)(const char*, PTR); API(BOOL, FindNextFileA)(PTR, PTR); API(BOOL, FindClose)(PTR);
API(DWORD, GetFullPathNameA)(const char*, DWORD, char*, char**); API(DWORD, GetCurrentDirectoryA)(DWORD, char*); API(DWORD, GetVersion)(void); API(BOOL, GetVersionExA)(PTR);
API(BOOL, SystemTimeToFileTime)(const WORD*, QWORD*); API(BOOL, FileTimeToSystemTime)(const QWORD*, WORD*); API(int, lstrcmpiA)(const char*, const char*);
API(int, LCMapStringA)(DWORD, DWORD, const char*, int, char*, int); API(int, CompareStringA)(DWORD, DWORD, const char*, int, const char*, int); API(int, MulDiv)(int, int, int);
API(int, RegCreateKeyExA)(DWORD, const char*, DWORD, char*, DWORD, DWORD, PTR, DWORD*, DWORD*); API(int, RegOpenKeyExA)(DWORD, const char*, DWORD, DWORD, DWORD*);
API(int, RegSetValueExA)(DWORD, const char*, DWORD, DWORD, const void*, DWORD); API(int, RegQueryValueExA)(DWORD, const char*, DWORD*, DWORD*, void*, DWORD*);
API(int, RegEnumValueA)(DWORD, DWORD, char*, DWORD*, DWORD*, DWORD*, void*, DWORD*); API(int, RegCloseKey)(DWORD); API(int, RegDeleteValueA)(DWORD, const char*);
__declspec(dllimport) int __cdecl wsprintfA(char*, const char*, ...);
API(WORD, RegisterClassExA)(const DWORD*); API(PTR, CreateWindowExA)(DWORD, const char*, const char*, DWORD, int, int, int, int, PTR, PTR, PTR, PTR);
API(BOOL, DestroyWindow)(PTR); API(BOOL, ShowWindow)(PTR, int); API(int, DefWindowProcA)(PTR, DWORD, DWORD, int); API(BOOL, PeekMessageA)(PTR, PTR, DWORD, DWORD, DWORD);
API(BOOL, GetMessageA)(PTR, PTR, DWORD, DWORD); API(BOOL, TranslateMessage)(PTR); API(int, DispatchMessageA)(PTR); API(void, PostQuitMessage)(int); API(int, SendMessageA)(PTR, DWORD, DWORD, int);
API(BOOL, PostMessageA)(PTR, DWORD, DWORD, int); API(int, SetWindowLongA)(PTR, int, int); API(int, GetWindowLongA)(PTR, int); API(DWORD, SetTimer)(PTR, DWORD, DWORD, PTR); API(BOOL, KillTimer)(PTR, DWORD);
API(PTR, SetCursor)(PTR); API(BOOL, GetCursorPos)(int*); API(int, GetSystemMetrics)(int); API(BOOL, GetClientRect)(PTR, int*); API(int, DialogBoxIndirectParamA)(PTR, PTR, PTR, PTR, int); API(BOOL, EndDialog)(PTR, int);
API(PTR, GetDlgItem)(PTR, int); API(DWORD, GetDlgItemTextA)(PTR, int, char*, int); API(int, MessageBoxA)(PTR, const char*, const char*, DWORD); API(PTR, GetDC)(PTR); API(int, ReleaseDC)(PTR, PTR);
API(PTR, CreateCompatibleDC)(PTR); API(BOOL, DeleteDC)(PTR); API(PTR, CreateDIBSection)(PTR, PTR, DWORD, void**, PTR, DWORD); API(PTR, SelectObject)(PTR, PTR); API(BOOL, DeleteObject)(PTR);
API(BOOL, BitBlt)(PTR, int, int, int, int, PTR, int, int, DWORD); API(DWORD, SetPixel)(PTR, int, int, DWORD); API(DWORD, GetPixel)(PTR, int, int); API(BOOL, TextOutA)(PTR, int, int, const char*, int); API(int, SetBkMode)(PTR, int); API(DWORD, SetTextColor)(PTR, DWORD);
API(int, DirectDrawCreate)(PTR, PTR*, PTR); API(int, DirectSoundCreate)(PTR, PTR*, PTR);
API(DWORD, timeGetTime)(void); API(DWORD, timeSetEvent)(DWORD, DWORD, PTR, DWORD, DWORD); API(DWORD, timeKillEvent)(DWORD);
API(DWORD, waveOutOpen)(DWORD*, DWORD, PTR, DWORD, DWORD, DWORD); API(DWORD, waveOutPrepareHeader)(DWORD, PTR, DWORD); API(DWORD, waveOutWrite)(DWORD, PTR, DWORD); API(DWORD, waveOutClose)(DWORD); API(DWORD, waveOutUnprepareHeader)(DWORD, PTR, DWORD);
// wow32dll.dll, by number
API(int, DllAdd)(int, int); API(int, DllState)(int); API(int, DllTls)(int);

// a method of a COM object: vtable index, arguments
#define COM(o, i, T, ...) (((int (__stdcall*)T)((*(PTR**)(o))[i]))(o, ##__VA_ARGS__))

static BYTE g_big[2600 * 1024];                             // like a real game: more than 2 MB behind the code
static char g_text[24000];
static int g_len, g_pass, g_fail;
static char g_dir[260];
#include "wow32tls.h"
int _fltused;

void* memset(void* d, int v, DWORD n) { BYTE* p = d; while (n--) *p++ = (BYTE)v; return d; }
void* memcpy(void* d, const void* s, DWORD n) { BYTE* p = d; const BYTE* q = s; while (n--) *p++ = *q++; return d; }
static int same(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

static void check(const char* name, int ok, DWORD info)
{
    char t[200];
    int n = wsprintfA(t, "%s %s (0x%X)\r\n", ok ? "ok  " : "FAIL", name, info), i;
    for (i = 0; i < n && g_len < (int)sizeof(g_text) - 1; i++) g_text[g_len++] = t[i];
    if (n > 2) t[n - 2] = 0;
    OutputDebugStringA(t);
    if (ok) g_pass++; else g_fail++;
}

// ---------------------------------------------------------------- memory
static void test_memory(void)
{
    PTR h = GetProcessHeap();
    BYTE *p[300], *big;
    DWORD i, k, bad = 0, info[7];
    for (i = 0; i < 300; i++) { p[i] = HeapAlloc(h, 8, i * 37 + 1); for (k = 0; k < i * 37 + 1; k++) if (p[i][k]) bad++; memset(p[i], (int)i, i * 37 + 1); }
    for (i = 0; i < 300; i += 2) p[i] = HeapReAlloc(h, 8, p[i], i * 60 + 5);
    for (i = 0; i < 300; i++) { for (k = 0; k < i * 37 + 1; k++) if (p[i][k] != (BYTE)i) bad++; if (HeapSize(h, 0, p[i]) != ((i & 1) ? i * 37 + 1 : i * 60 + 5)) bad++; }
    for (i = 0; i < 300; i++) if (!HeapFree(h, 0, p[i])) bad++;
    check("heap", bad == 0, bad);
    big = VirtualAlloc(NULL, 16 * 1024 * 1024, 0x2000, 4);
    check("VirtualAlloc reserve", big && !((DWORD)big & 0xFFFF), (DWORD)big);
    check("VirtualAlloc commit", VirtualAlloc(big + 0x5000, 100, 0x1000, 4) == big + 0x5000, 0);
    big[0x5000] = 1; big[16 * 1024 * 1024 - 1] = 2;
    check("VirtualQuery", VirtualQuery(big + 0x5010, info, 28) == 28 && info[1] == (DWORD)big && info[4] == 0x1000, info[1]);
    check("VirtualFree", VirtualFree(big, 0, 0x8000), 0);
    check("exe address", GetModuleHandleA(NULL) == (PTR)0x400000 && g_big[sizeof(g_big) - 1] == 0, (DWORD)(g_big + sizeof(g_big)));
}

// ---------------------------------------------------------------- threads
static BYTE g_cs[24];
static volatile int g_count;
static DWORD g_slot;
static PTR g_event;
static __declspec(thread) int t_own = 5;
static DWORD __stdcall worker(PTR param)
{
    int i;
    TlsSetValue(g_slot, param);
    t_own += (int)param;
    for (i = 0; i < 20000; i++) { EnterCriticalSection(g_cs); EnterCriticalSection(g_cs); g_count++; LeaveCriticalSection(g_cs); LeaveCriticalSection(g_cs); }
    if (TlsGetValue(g_slot) != param || t_own != 5 + (int)param || DllTls((int)param) != 77 + (int)param) return 0xBAD;
    WaitForSingleObject(g_event, 5000);
    return 100 + (DWORD)param;
}
static void test_threads(void)
{
    PTR t[4];
    DWORD i, code, ids[4], bad = 0;
    int threads = DllState(1);
    InitializeCriticalSection(g_cs);
    g_slot = TlsAlloc();
    check("TlsAlloc", g_slot != 0xFFFFFFFF && TlsSetValue(g_slot, (PTR)9), g_slot);
    g_event = CreateEventA(NULL, 1, 0, NULL);
    for (i = 0; i < 4; i++) t[i] = CreateThread(NULL, 0, worker, (PTR)(i + 1), i == 3 ? 4 : 0, &ids[i]);
    check("WaitForMultipleObjects timeout", WaitForMultipleObjects(4, t, 1, 200) == 0x102, 0);
    i = (DWORD)g_count;
    ResumeThread(t[3]);
    SetEvent(g_event);
    code = WaitForMultipleObjects(4, t, 1, 20000);
    check("threads end", code == 0 && i <= 60000, code);
    for (i = 0; i < 4; i++) { GetExitCodeThread(t[i], &code); if (code != 101 + i) bad = code | 0x80000000; CloseHandle(t[i]); }
    check("thread results, TLS", !bad, bad);
    check("critical section", g_count == 80000, (DWORD)g_count);
    check("own TLS value", TlsGetValue(g_slot) == (PTR)9 && t_own == 5 && DllTls(0) == 77, (DWORD)TlsGetValue(g_slot));
    check("DllMain thread calls", DllState(1) == threads + 4 && DllState(2) == 4, (DWORD)(DllState(1) << 16 | DllState(2)));
    DeleteCriticalSection(g_cs); CloseHandle(g_event); TlsFree(g_slot);
}

// ---------------------------------------------------------------- exceptions, as the C runtime of Visual C++ 6 does it
typedef struct FRAME { struct FRAME* next; PTR handler; DWORD esp, eip, ebp; } FRAME;
static DWORD g_code, g_addr, g_unwound;
static int __cdecl inner_handler(DWORD* rec, FRAME* f, DWORD* ctx, PTR disp)
{ (void)f; (void)ctx; (void)disp; if (rec[1] & 6) g_unwound++; return 1; }
static int __cdecl handler(DWORD* rec, FRAME* f, DWORD* ctx, PTR disp)
{
    (void)ctx; (void)disp;
    if (rec[1] & 6) return 1;
    g_code = rec[0]; g_addr = rec[4] ? rec[6] : 0;
    __asm__ volatile("pushl %%ebx\n pushl %%edi\n pushl %%ebp\n pushl $0\n pushl %%ecx\n pushl $1f\n pushl %%esi\n call *%%eax\n 1: popl %%ebp\n popl %%edi\n popl %%ebx\n"
                     "movl 16(%%esi), %%ebp\n movl 8(%%esi), %%esp\n jmpl *12(%%esi)"
                     : : "S"(f), "c"(rec), "a"(RtlUnwind) : "memory", "cc");
    return 0;
}
static int __cdecl fixer(DWORD* rec, FRAME* f, DWORD* ctx, PTR disp)       // skips the instruction (ud2) and goes on
{ (void)f; (void)disp; g_code = rec[0]; ctx[0xB0 / 4] = 77; ctx[0xB8 / 4] += 2; return 0; }
static void __attribute__((noinline)) fault(int kind)
{
    FRAME in = { NULL, inner_handler, 0, 0, 0 };
    __asm__ volatile("movl %%fs:0, %%eax\n movl %%eax, (%0)\n movl %0, %%fs:0" : : "r"(&in) : "eax", "memory");
    if (kind == 0) { DWORD a[2] = { 1, 0x1234 }; RaiseException(0xE0000001, 0, 2, a); }
    if (kind == 1) __asm__ volatile("ud2");
    if (kind == 2) __asm__ volatile("xorl %%ecx, %%ecx\n movl $5, %%eax\n cltd\n idivl %%ecx" : : : "eax", "ecx", "edx");
    __asm__ volatile("movl (%0), %%eax\n movl %%eax, %%fs:0" : : "r"(&in) : "eax", "memory");
}
static int __attribute__((noinline)) guarded(int kind)
{
    static FRAME* s_frame;
    int result;
    FRAME f;
    f.handler = handler;
    s_frame = &f;
    // Only registers are used between pushal and popal, because the stack pointer moves
    __asm__ volatile("pushal\n movl %%esp, 8(%%esi)\n movl %%ebp, 16(%%esi)\n movl $2f, 12(%%esi)\n movl %%fs:0, %%eax\n movl %%eax, (%%esi)\n movl %%esi, %%fs:0\n"
                     "pushl %%edi\n call *%%ebx\n addl $4, %%esp\n movl $0, 28(%%esp)\n jmp 3f\n 2: movl $1, 28(%%esp)\n 3: popal"
                     : "=a"(result) : "S"(&f), "D"(kind), "b"(fault) : "ecx", "edx", "memory", "cc");
    __asm__ volatile("movl (%0), %%eax\n movl %%eax, %%fs:0" : : "r"(s_frame) : "eax", "memory");
    return result;
}
static void test_exceptions(void)
{
    DWORD before, after;
    FRAME f = { NULL, fixer, 0, 0, 0 };
    __asm__ volatile("movl %%fs:0, %0" : "=r"(before));
    check("RaiseException", guarded(0) && g_code == 0xE0000001 && g_addr == 0x1234 && g_unwound == 1, g_code);
    check("illegal instruction", guarded(1) && g_code == 0xC000001D, g_code);
    check("division by zero", guarded(2) && g_code == 0xC0000094 && g_unwound == 3, g_code);
    g_count = 0;
    __asm__ volatile("movl %%fs:0, %%eax\n movl %%eax, (%0)\n movl %0, %%fs:0\n ud2\n movl %%eax, %1\n movl (%0), %%eax\n movl %%eax, %%fs:0"
                     : : "S"(&f), "m"(g_count) : "eax", "memory");
    check("continue after exception", g_code == 0xC000001D && g_count == 77, g_code);
    __asm__ volatile("movl %%fs:0, %0" : "=r"(after));
    check("handler list", before == after, after);
}

// ---------------------------------------------------------------- DLL, text, registry, files
// A surface of 3 x 2 pixels, as much of one as D3DXSaveSurfaceToFileInMemory needs
static DWORD g_pix[6] = { 0x112233, 0x445566, 0x778899, 0xAABBCC, 0xDDEEFF, 0x010203 };
static int __stdcall sf_desc(void* s, DWORD* d) { d[0] = 22; d[1] = 1; d[2] = d[3] = d[4] = d[5] = 0; d[6] = 3; d[7] = 2; return 0; }
static int __stdcall sf_lock(void* s, DWORD* l, void* r, DWORD f) { l[0] = 12; l[1] = (DWORD)g_pix; return 0; }
static int __stdcall sf_unlock(void* s) { return 0; }

static void test_system(void)
{
    char t[300], u[300], *file;
    DWORD key = 0, v = 0, type = 0, n, disp, i;
    DWORD ver[40];
    QWORD ft;
    WORD st[8] = { 1998, 11, 0, 30, 12, 34, 56, 789 }, st2[8];
    check("DLL by number", DllAdd(40, 2) == 42 && DllState(0) == 1, (DWORD)DllState(0));
    PTR dll = LoadLibraryA("WOW32DLL");
    check("GetProcAddress", dll && GetProcAddress(dll, (char*)1) && GetProcAddress(dll, "DllAdd") == GetProcAddress(dll, (char*)1), (DWORD)dll);
    check("GetProcAddress of a missing function", !GetProcAddress(GetModuleHandleA("kernel32"), "NoSuchFunction") && GetLastError() == 127, GetLastError());
    wsprintfA(t, "%05d|%-6s|%6.3s|%c|%#x|%08lX|%u", -42, "ab", "xyzzy", 'Q', 255, 0xBEEFu, 4000000000u);
    check("wsprintfA", same(t, "-0042|ab    |   xyz|Q|0xff|0000BEEF|4000000000"), 0);
    GetModuleFileNameA(NULL, g_dir, sizeof(g_dir));
    for (i = n = 0; g_dir[i]; i++) if (g_dir[i] == '\\') n = i;
    g_dir[n] = 0;
    check("GetModuleFileNameA", n >= 2 && g_dir[1] == ':', n);
    check("GetVersion", (GetVersion() & 0x800000FF) == 5, GetVersion());
    memset(ver, 0, sizeof(ver)); ver[0] = 148;
    check("GetVersionExA", GetVersionExA(ver) && ver[1] == 5 && ver[4] == 2, ver[1]);
    check("SystemTimeToFileTime", SystemTimeToFileTime(st, &ft) && FileTimeToSystemTime(&ft, st2) && st2[0] == 1998 && st2[1] == 11 && st2[2] == 1 && st2[3] == 30 && st2[4] == 12 && st2[7] == 789 && ft == 125569028967890000ULL, st2[2]);
    LCMapStringA(0x409, 0x200, "Brood War", -1, t, sizeof(t));
    check("LCMapStringA, CompareStringA", same(t, "BROOD WAR") && CompareStringA(0x409, 1, "abc", -1, "ABD", -1) == 1 && lstrcmpiA("Storm", "sTORM") == 0, 0);
    check("MulDiv", MulDiv(-7, 3, 2) == -11 && MulDiv(100000, 100000, 3) == 0x7FFFFFFF - 0 ? 0 : MulDiv(1000, 1000, 3) == 333333, 0);

    check("game key in the registry", RegOpenKeyExA(0x80000002, "SOFTWARE\\Blizzard Entertainment\\Starcraft", 0, 1, &key) == 0, key);
    n = sizeof(t);
    check("InstallPath", RegQueryValueExA(key, "InstallPath", NULL, &type, t, &n) == 0 && type == 1 && n > 2, n);
    RegCloseKey(key);
    check("RegCreateKeyExA", RegCreateKeyExA(0x80000001, "Software\\JGOS\\Wow32", 0, NULL, 0, 3, NULL, &key, &disp) == 0, disp);
    v = 0x12345678;
    RegSetValueExA(key, "number", 0, 4, &v, 4);
    RegSetValueExA(key, "text", 0, 1, "hello", 6);
    v = 0; n = 4;
    check("RegQueryValueExA", RegQueryValueExA(key, "NUMBER", NULL, &type, &v, &n) == 0 && v == 0x12345678 && type == 4 && RegQueryValueExA(key, "none", NULL, NULL, NULL, NULL) == 2, v);
    n = sizeof(t); disp = sizeof(u);
    check("RegEnumValueA", RegEnumValueA(key, 1, t, &n, NULL, &type, u, &disp) == 0 && same(t, "text") && same(u, "hello") && RegEnumValueA(key, 2, t, &n, NULL, NULL, NULL, NULL) != 0, n);
    RegDeleteValueA(key, "number");
    RegCloseKey(key);

    wsprintfA(t, "%s\\WOW32.TMP", g_dir);
    DeleteFileA(t);
    check("missing file", CreateFileA(t, 0x80000000, 1, NULL, 3, 0x80, NULL) == (PTR)-1 && GetLastError() == 2, GetLastError());
    PTR f = CreateFileA(t, 0xC0000000, 0, NULL, 2, 0x80, NULL);
    for (i = 0; i < 300000 / 4; i++) ((DWORD*)g_big)[i] = i * 7;
    check("WriteFile", f != (PTR)-1 && WriteFile(f, g_big, 300000, &n, NULL) && n == 300000, n);
    CloseHandle(f);
    f = CreateFileA(t, 0xC0000000, 0, NULL, 3, 0x80, NULL);
    check("GetFileSize of an opened file", GetFileSize(f, NULL) == 300000, GetFileSize(f, NULL));
    SetFilePointer(f, -4, NULL, 2);
    v = 0; ReadFile(f, &v, 4, &n, NULL);
    check("end of the file", v == (300000 / 4 - 1) * 7 && n == 4, v);
    { DWORD ov[5] = { 0, 0, 400, 0, 0 }; v = 0; ReadFile(f, &v, 4, &n, ov); check("OVERLAPPED", v == 700 && ov[1] == 4, v); }
    {
        PTR e[4]; DWORD bad = 0, k;                     /* the event of a read is set, and no other one */
        for (k = 0; k < 4; k++) e[k] = CreateEventA(NULL, 0, 0, NULL);
        for (k = 0; k < 4; k++)
        {
            DWORD ov[5] = { 0, 0, 400, 0, 0 }, o; ov[4] = (DWORD)e[k];
            ReadFile(f, &v, 4, &n, ov);
            for (o = 0; o < 4; o++) if ((WaitForSingleObject(e[o], 0) == 0) != (o == k)) bad |= 1U << (k * 4 + o);
        }
        for (k = 0; k < 4; k++) CloseHandle(e[k]);
        check("events of OVERLAPPED reads", bad == 0, bad);
    }
    {
        static const unsigned short ko[] = { 0xBD88, 0xB7EC, ' ', 'a', 0 };     /* two Korean characters */
        BOOL (__stdcall *ext)(PTR, const unsigned short*, int, int, int*, int*, int*) = (void*)GetProcAddress(LoadLibraryA("gdi32"), "GetTextExtentExPointW");
        int fit = 0, dx[4] = { 0, 0, 0, 0 }, size[2] = { 0, 0 };
        check("width of Korean text", ext && ext(0, ko, 4, 40, &fit, dx, size) && fit == 3 && dx[0] == 16 && dx[1] == 32 && dx[2] == 40 && size[0] == 48, size[0]);
    }
    SetFilePointer(f, 100, NULL, 0); v = 0xCAFE; WriteFile(f, &v, 4, &n, NULL);
    CloseHandle(f);
    f = CreateFileA(t, 0x80000000, 1, NULL, 3, 0x80, NULL);
    check("changed file keeps its size", GetFileSize(f, NULL) == 300000, GetFileSize(f, NULL));
    SetFilePointer(f, 100, NULL, 0); ReadFile(f, &v, 4, &n, NULL);
    check("changed bytes", v == 0xCAFE, v);
    CloseHandle(f);
    f = _lopen(t, 0); v = 0; _llseek(f, 400, 0); n = (DWORD)_lread(f, &v, 4);
    check("_lopen, _lread", n == 4 && v == 700 && _lclose(f) == NULL && _lopen("C:\\NONE.XYZ", 0) == (PTR)-1, v);
    { DWORD ms[16]; ms[0] = 64; check("GlobalMemoryStatusEx", GlobalMemoryStatusEx(ms) && ms[2] >= 0x10000000 && !ms[3], ms[2]); }
    wsprintfA(u, "%s\\WOW32.TM?", g_dir);
    { DWORD fd[80]; PTR h = FindFirstFileA(u, fd); check("FindFirstFileA", h != (PTR)-1 && fd[8] == 300000 && !FindNextFileA(h, fd) && GetLastError() == 18, fd[8]); FindClose(h); }
    wsprintfA(u, "%s\\WOW32.TM2", g_dir);
    DeleteFileA(u);
    check("MoveFileA", MoveFileA(t, u) && GetFileAttributesA(u) != 0xFFFFFFFF && GetFileAttributesA(t) == 0xFFFFFFFF, 0);
    DeleteFileA(u);
    {   // the picture in the saved games of King's Bounty
        static const BYTE want[] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 0, 3, 0, 0, 0, 2, 8, 2, 0, 0, 0 };
        void *vt[15], *surf[1]; void** buf = NULL; int ok = 0;
        int (__stdcall *save)(void***, DWORD, void*, void*, void*) = (void*)GetProcAddress(LoadLibraryA("d3dx9_33"), "D3DXSaveSurfaceToFileInMemory");
        memset(vt, 0, sizeof(vt)); vt[12] = (void*)sf_desc; vt[13] = (void*)sf_lock; vt[14] = (void*)sf_unlock; surf[0] = vt;
        if (save && save(&buf, 3, surf, NULL, NULL) == 0 && buf)
        {
            const BYTE* b = ((BYTE* (__stdcall*)(void*))((void**)buf[0])[3])(buf);
            n = ((DWORD (__stdcall*)(void*))((void**)buf[0])[4])(buf);
            for (ok = 1, i = 0; i < sizeof(want); i++) if (b[i] != want[i]) ok = 0;
            // signature 8, IHDR 25, IDAT 8 + 2 + 5, then the first row: filter, red, green, blue
            if (n != 8 + 25 + 12 + 2 + 5 + 20 + 4 + 12 || b[48] != 0 || b[49] != 0x11 || b[50] != 0x22 || b[51] != 0x33 || b[n - 8] != 'I' || b[n - 5] != 'D') ok = 0;
        }
        check("picture written as PNG", ok, n);
    }
    {   // Korean file name made with the ANSI code page, as King's Bounty names its saved games
        static const unsigned short ko[] = { 0xC800, 0xC7A5, ' ', '1', 0 };
        int (__stdcall *w2a)(DWORD, DWORD, const unsigned short*, int, char*, int, PTR, PTR) = (void*)GetProcAddress(GetModuleHandleA("kernel32"), "WideCharToMultiByte");
        PTR (__stdcall *findw)(const unsigned short*, void*) = (void*)GetProcAddress(GetModuleHandleA("kernel32"), "FindFirstFileW");
        unsigned short pat[300], fd[300]; char nm[8] = "", tmp[300]; int k;
        w2a(0, 0x240, ko, 4, nm, 5, 0, 0); nm[4] = 0;
        wsprintfA(tmp, "%s\\%s.sv.tmp", g_dir, nm); wsprintfA(t, "%s\\%s.sv", g_dir, nm);
        f = CreateFileA(tmp, 0x40000000, 0, NULL, 2, 0x80, NULL); WriteFile(f, "abc", 3, &n, NULL); CloseHandle(f);
        v = MoveFileA(tmp, t) && GetFileAttributesA(t) != 0xFFFFFFFF && GetFileAttributesA(tmp) == 0xFFFFFFFF;
        wsprintfA(tmp, "%s\\*.sv", g_dir); for (k = 0; (pat[k] = (unsigned char)tmp[k]) != 0; k++) ;
        memset(fd, 0, sizeof(fd));
        PTR h = findw(pat, fd); FindClose(h);
        check("saved game with a Korean name", v && h != (PTR)-1 && fd[22] == 0xC800 && fd[23] == 0xC7A5 && fd[24] == ' ' && fd[26] == '.', fd[22]);
        check("  deleted", DeleteFileA(t) && findw(pat, fd) == (PTR)-1, 0);
    }
    // Archives of games: a big file, read in small pieces in any order
    f = CreateFileA(u, 0x40000000, 0, NULL, 2, 0x80, NULL);
    for (i = 0, disp = 0; i < 5; i++)
    {
        for (v = 0; v < 2097152 / 4; v++) ((DWORD*)g_big)[v] = (i * (2097152 / 4) + v) * 2654435761u;
        WriteFile(f, g_big, 2097152, &n, NULL); disp += n;
    }
    CloseHandle(f);
    f = CreateFileA(u, 0x80000000, 1, NULL, 3, 0x80, NULL);
    check("10 MB file", disp == 5 * 2097152 && GetFileSize(f, NULL) == disp, disp);
    key = 12345; ver[0] = 0; ver[1] = timeGetTime();
    for (i = 0; i < 400; i++)
    {
        key = key * 1103515245 + 12345;
        DWORD at = ((key >> 8) % (disp - 200000)) & ~3u, len = ((key >> 4) % (i % 10 == 9 ? 180000 : 4096)) & ~3u;
        SetFilePointer(f, (int)at, NULL, 0);
        if (!ReadFile(f, g_big, len, &n, NULL) || n != len) ver[0]++;
        if (i % 3 == 0) { ReadFile(f, g_big + len, 400, &n, NULL); len += 400; }    // goes on behind it
        for (v = 0; v < len / 4; v++) if (((DWORD*)g_big)[v] != (at / 4 + v) * 2654435761u) { ver[0]++; break; }
    }
    CloseHandle(f); DeleteFileA(u);
    check("reading it in pieces", ver[0] == 0, ver[0]);
    check("  time, ms", 1, timeGetTime() - ver[1]);
    check("GetFullPathNameA", GetFullPathNameA("C:\\a\\.\\b\\..\\c.txt", sizeof(t), t, &file) == 10 && same(t, "C:\\a\\c.txt") && same(file, "c.txt"), 0);
}

// ---------------------------------------------------------------- windows
static PTR g_hwnd;
static int g_created, g_nccreated, g_active, g_timerCb, g_ticks, g_user, g_paint, g_key, g_lbutton, g_dbl;
static int __stdcall wndproc(PTR h, DWORD m, DWORD w, int l)
{
    if (m == 0x81) g_nccreated = ((DWORD*)l)[0] == 0x5555;
    if (m == 1) { g_created = ((DWORD*)l)[0] == 0x5555 && same((char*)((DWORD*)l)[9], "32-bit test"); SetWindowLongA(h, 0, 0x7777); }
    if (m == 0x1C && w) g_active++;
    if (m == 0x400 + 5) { g_user = (int)w + l; return 1234; }
    if (m == 0x0F) g_paint++;
    if (m == 0x113) g_ticks++;
    if (m == 0x100) g_key = (int)w;
    if (m == 0x201) g_lbutton++;
    if (m == 0x203) g_dbl++;
    if (m == 0x20) { SetCursor(NULL); return 1; }
    if (m == 2) PostQuitMessage(3);
    return DefWindowProcA(h, m, w, l);
}
static void __stdcall on_timer(PTR h, DWORD m, DWORD id, DWORD t) { (void)h; (void)t; if (m == 0x113 && id == 7) g_timerCb++; }
static int __stdcall dlgproc(PTR h, DWORD m, DWORD w, int l)
{
    (void)w;
    if (m == 0x110) { char t[20]; GetDlgItemTextA(h, 101, t, 20); EndDialog(h, l == 99 && GetDlgItem(h, 101) && same(t, "Text") ? 4321 : 1); return 1; }
    return 0;
}
static void pump(DWORD ms)
{
    DWORD m[7], t = timeGetTime();
    while (timeGetTime() - t < ms) { while (PeekMessageA(m, NULL, 0, 0, 1)) { TranslateMessage(m); DispatchMessageA(m); } Sleep(2); }
}
static void test_windows(void)
{
    DWORD wc[12] = { 48, 8, (DWORD)wndproc, 0, 8, 0x400000, 0, 0, 0, 0, (DWORD)"WOW32TEST", 0 };
    check("RegisterClassExA", RegisterClassExA(wc) != 0, 0);
    check("class twice", RegisterClassExA(wc) == 0 && GetLastError() == 1410, GetLastError());
    g_hwnd = CreateWindowExA(0, "WOW32TEST", "32-bit test", 0x90000000, 40, 40, 400, 300, NULL, NULL, (PTR)0x400000, (PTR)0x5555);
    check("CreateWindowExA", g_hwnd && g_nccreated && g_created && g_active == 1, (DWORD)g_hwnd);
    check("window words", GetWindowLongA(g_hwnd, 0) == 0x7777 && GetWindowLongA(g_hwnd, -4) == (int)wndproc, (DWORD)GetWindowLongA(g_hwnd, 0));
    check("SendMessageA", SendMessageA(g_hwnd, 0x405, 5, -8) == 1234 && g_user == -3, (DWORD)g_user);
    g_user = 0;
    PostMessageA(g_hwnd, 0x405, 1, 2);
    SetTimer(g_hwnd, 7, 30, on_timer); SetTimer(g_hwnd, 8, 30, NULL);
    pump(400);
    check("PostMessageA, WM_PAINT", g_user == 3 && g_paint, (DWORD)g_user);
    check("timers", g_timerCb >= 4 && g_ticks >= 4, (DWORD)(g_timerCb << 16 | g_ticks));
    KillTimer(g_hwnd, 7); KillTimer(g_hwnd, 8);
    // DLGTEMPLATE with one text
    static WORD tpl[] = { 0, 0x9000, 0, 0, 1, 10, 10, 100, 50, 0, 0, 'D', 0, 0,
                          0, 0x5000, 0, 0, 5, 5, 60, 10, 101, 0xFFFF, 0x82, 'T', 'e', 'x', 't', 0, 0, 0 };
    check("dialog", DialogBoxIndirectParamA((PTR)0x400000, tpl, g_hwnd, dlgproc, 99) == 4321, 0);
    // 256-colour bitmap: drawing functions and the memory of the program see the same picture
    DWORD bmi[10 + 256];
    BYTE* bits = NULL;
    memset(bmi, 0, sizeof(bmi));
    bmi[0] = 40; bmi[1] = 30; bmi[2] = (DWORD)-20; bmi[3] = 1 | (8 << 16);
    bmi[10 + 5] = 0xFF0000; bmi[10 + 9] = 0x00FF00;
    PTR dc = CreateCompatibleDC(NULL), bm = CreateDIBSection(dc, bmi, 0, (void**)&bits, NULL, 0);
    SelectObject(dc, bm);
    if (bits) { bits[3 * 32 + 4] = 5; SetPixel(dc, 6, 7, 0x00FF00); }
    check("DIB section", bits && GetPixel(dc, 4, 3) == 0x0000FF && bits[7 * 32 + 6] == 9, bits ? bits[7 * 32 + 6] : 0);
    DeleteDC(dc); DeleteObject(bm);
}

// ---------------------------------------------------------------- DirectDraw, DirectSound
static volatile int g_mm;
static void __stdcall on_mm(DWORD id, DWORD m, DWORD user, DWORD a, DWORD b) { (void)id; (void)m; (void)a; (void)b; if (user == 0x99) g_mm++; }
static PTR g_dd, g_prim, g_back, g_pal, g_ds, g_buf;
static DWORD g_streamPos, g_phase;
static int g_filled;
static DWORD g_flipTime;
#define STREAM 16384
static void stream(void)                                    // keeps the ring buffer filled ahead of the play position
{
    DWORD play = 0, len1, len2;
    short *p1, *p2;
    COM(g_buf, 4, (PTR, DWORD*, DWORD*), &play, NULL);
    DWORD room = (play - g_streamPos + STREAM) % STREAM;
    if (room < 4096) return;
    if (COM(g_buf, 11, (PTR, DWORD, DWORD, short**, DWORD*, short**, DWORD*, DWORD), g_streamPos, 4096, &p1, &len1, &p2, &len2, 0)) return;
    DWORD i;
    for (i = 0; i < len1 / 2; i++) { g_phase++; p1[i] = (short)(((g_phase / 25) & 1) ? 3000 : -3000); }
    COM(g_buf, 19, (PTR, PTR, DWORD, PTR, DWORD), p1, len1, p2, 0);
    g_streamPos = (g_streamPos + 4096) % STREAM;
    g_filled++;
}
static void test_media(void)
{
    DWORD id = timeSetEvent(10, 0, on_mm, 0x99, 1), t0;
    int r;
    Sleep(300);
    timeKillEvent(id);
    int n = g_mm;
    check("timeSetEvent", n >= 15 && n <= 40, (DWORD)n);
    Sleep(60);
    check("timeKillEvent", g_mm <= n + 1, (DWORD)g_mm);

    check("DirectSoundCreate", DirectSoundCreate(NULL, &g_ds, NULL) == 0 && g_ds, (DWORD)g_ds);
    COM(g_ds, 6, (PTR, PTR, DWORD), g_hwnd, 3);
    WORD wfx[9] = { 1, 1, 22050, 0, 44100, 0, 2, 16, 0 };
    DWORD desc[5] = { 20, 0x100E0, STREAM, 0, (DWORD)wfx };
    r = COM(g_ds, 3, (PTR, PTR, PTR*, PTR), desc, &g_buf, NULL);
    check("CreateSoundBuffer", r == 0 && g_buf, (DWORD)r);
    if (g_buf)
    {
        DWORD p1, p2, st;
        int i;
        for (i = 0; i < 3; i++) { g_streamPos = (DWORD)i * 4096; COM(g_buf, 13, (PTR, DWORD), (i * 4096 + 8192) % STREAM); stream(); }
        COM(g_buf, 13, (PTR, DWORD), 0);
        COM(g_buf, 15, (PTR, int), -1000);
        COM(g_buf, 12, (PTR, DWORD, DWORD, DWORD), 0, 0, 1);
        COM(g_buf, 4, (PTR, DWORD*, DWORD*), &p1, NULL);
        Sleep(200);
        COM(g_buf, 4, (PTR, DWORD*, DWORD*), &p2, NULL);
        COM(g_buf, 9, (PTR, DWORD*), &st);
        p2 = (p2 - p1 + STREAM) % STREAM;
        check("sound position", p2 > 5000 && p2 < 14000 && st == 5, p2);
        PTR dup = NULL;
        check("DuplicateSoundBuffer", COM(g_ds, 5, (PTR, PTR, PTR*), g_buf, &dup) == 0 && dup && COM(dup, 2, (PTR)) == 0, 0);
    }
    DWORD hw = 0, hdr[8];
    PTR ev = CreateEventA(NULL, 0, 0, NULL);
    memset(hdr, 0, sizeof(hdr)); memset(g_big, 0, 8820);
    hdr[0] = (DWORD)g_big; hdr[1] = 8820;                   // 200 ms
    r = (int)waveOutOpen(&hw, 0xFFFFFFFF, wfx, (DWORD)ev, 0, 0x50000);
    waveOutPrepareHeader(hw, hdr, 32); t0 = timeGetTime();
    waveOutWrite(hw, hdr, 32);
    DWORD w = WaitForSingleObject(ev, 2000);
    check("waveOut", r == 0 && w == 0 && (hdr[4] & 1) && timeGetTime() - t0 > 60, timeGetTime() - t0);
    waveOutUnprepareHeader(hw, hdr, 32);
    check("waveOutClose", waveOutClose(hw) == 0, 0);

    check("DirectDrawCreate", DirectDrawCreate(NULL, &g_dd, NULL) == 0 && g_dd, (DWORD)g_dd);
    check("SetCooperativeLevel", COM(g_dd, 20, (PTR, PTR, DWORD), g_hwnd, 0x11) == 0, 0);
    check("SetDisplayMode", COM(g_dd, 21, (PTR, DWORD, DWORD, DWORD), 640, 480, 8) == 0 && GetSystemMetrics(0) == 640, (DWORD)GetSystemMetrics(0));
    DWORD sd[27];
    memset(sd, 0, sizeof(sd));
    sd[0] = 108; sd[1] = 0x21; sd[5] = 1; sd[26] = 0x218;
    r = COM(g_dd, 6, (PTR, PTR, PTR*, PTR), sd, &g_prim, NULL);
    check("CreateSurface", r == 0 && g_prim, (DWORD)r);
    DWORD caps = 4;
    check("GetAttachedSurface", g_prim && COM(g_prim, 12, (PTR, DWORD*, PTR*), &caps, &g_back) == 0 && g_back, (DWORD)g_back);
    static BYTE pe[256][4];
    int i;
    for (i = 0; i < 256; i++) { pe[i][0] = (BYTE)i; pe[i][1] = (BYTE)(255 - i); pe[i][2] = (BYTE)(i * 3); }
    pe[0][0] = pe[0][1] = pe[0][2] = 0; pe[255][0] = pe[255][1] = pe[255][2] = 255;
    check("CreatePalette", COM(g_dd, 5, (PTR, DWORD, PTR, PTR*, PTR), 0x44, pe, &g_pal, NULL) == 0 && COM(g_prim, 31, (PTR, PTR), g_pal) == 0, 0);
    int fx[25];
    memset(fx, 0, sizeof(fx)); fx[0] = 100; fx[20] = 0x20;
    check("colour fill", COM(g_back, 5, (PTR, PTR, PTR, PTR, DWORD, PTR), NULL, NULL, NULL, 0x1000400, fx) == 0, 0);
    sd[0] = 108;
    r = COM(g_back, 25, (PTR, PTR, PTR, DWORD, PTR), NULL, sd, 1, NULL);
    check("Lock", r == 0 && sd[4] >= 640 && ((BYTE*)sd[9])[100] == 0x20 && sd[2] == 480, sd[4]);
    COM(g_back, 32, (PTR, PTR), NULL);
}

static void draw_text(PTR surf, int x, int y, const char* s)
{
    PTR dc = NULL;
    int n = 0;
    while (s[n]) n++;
    if (COM(surf, 17, (PTR, PTR*), &dc)) return;
    SetBkMode(dc, 1); SetTextColor(dc, 0xFFFFFF);
    TextOutA(dc, x, y, s, n);
    COM(surf, 26, (PTR, PTR), dc);
}

static void picture(int frame, const char* line)
{
    DWORD sd[27];
    int x, y, pos[2];
    sd[0] = 108;
    if (COM(g_back, 25, (PTR, PTR, PTR, DWORD, PTR), NULL, sd, 1, NULL)) return;
    BYTE* p = (BYTE*)sd[9];
    for (y = 0; y < 480; y++) for (x = 0; x < 640; x++) p[y * sd[4] + x] = (BYTE)(y < 60 ? 0 : ((x + frame) ^ y) & 255);
    GetCursorPos(pos);
    for (y = 0; y < 14; y++) for (x = 0; x <= y / 2; x++)
        if (pos[0] + x < 640 && pos[1] + y < 480 && pos[0] >= 0 && pos[1] >= 0) p[(pos[1] + y) * sd[4] + pos[0] + x] = 255;
    COM(g_back, 32, (PTR, PTR), NULL);
    draw_text(g_back, 10, 8, line);
    char t[100];
    wsprintfA(t, "mouse %d,%d  click %d  double %d  key 0x%X  frame %d  sound %d", pos[0], pos[1], g_lbutton, g_dbl, g_key, frame, g_filled);
    draw_text(g_back, 10, 32, t);
    DWORD t0 = timeGetTime();
    COM(g_prim, 11, (PTR, PTR, DWORD), NULL, 1);
    g_flipTime += timeGetTime() - t0;
}

void __stdcall WinMainCRTStartup(void)
{
    char t[120];
    DWORD m[7], n, start;
    int frame = 0, quick = 0;
    const char* c = GetCommandLineA();
    for (; *c; c++) if (c[0] == ' ' && c[1] == 'q') quick = 1; else if (c[0] == ' ' && c[1] == 'c') __asm__ volatile("ud2");
    test_memory();
    test_threads();
    test_exceptions();
    test_system();
    test_windows();
    test_media();
    start = timeGetTime();
    wsprintfA(t, "32-bit test: %d passed, %d failed  (ESC: end)", g_pass, g_fail);
    while (g_back && g_key != 27 && !(quick && timeGetTime() - start > 3000))
    {
        while (PeekMessageA(m, NULL, 0, 0, 1)) { if (m[1] == 0x12) g_key = 27; TranslateMessage(m); DispatchMessageA(m); }
        if (g_buf) stream();
        picture(frame++, t);
        if (frame == 100)                                    // only a measurement: depends on the computer
        {
            check("100 pictures, ms", 1, timeGetTime() - start);
            check("  of that in Flip, ms", 1, g_flipTime);
        }
    }
    if (g_buf) { COM(g_buf, 18, (PTR)); COM(g_buf, 2, (PTR)); }
    if (g_ds) COM(g_ds, 2, (PTR));
    if (g_pal) COM(g_pal, 2, (PTR));
    if (g_back) COM(g_back, 2, (PTR));
    if (g_prim) COM(g_prim, 2, (PTR));
    if (g_dd) COM(g_dd, 2, (PTR));
    check("display mode restored", GetSystemMetrics(0) != 640, (DWORD)GetSystemMetrics(0));
    wsprintfA(t, "RESULT %d passed, %d failed", g_pass, g_fail);
    OutputDebugStringA(t);
    wsprintfA(t, "%s\\WOW32.LOG", g_dir);
    PTR f = CreateFileA(t, 0x40000000, 0, NULL, 2, 0x80, NULL);
    if (f != (PTR)-1) { WriteFile(f, g_text, (DWORD)g_len, &n, NULL); CloseHandle(f); }
    DestroyWindow(g_hwnd);
    ExitProcess((DWORD)g_fail);
}
