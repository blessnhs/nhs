// Functions of 32-bit programs with UTF-16 text (...W), folders of the user, and small functions of newer programs.
// The text becomes UTF-8 and the function with 8-bit text does the work.

#include "WoW64Int.h"
#include "../FS/vfs.h"
#include "../GPU/i915_kbl.h"
#include "../GPU/amd_si.h"
#include "../MultiProcessor.h"

#define H(name)      static QWORD h32_##name(DWORD* a)
#define ERR(e, r)    do { wow_set_error(e); return (r); } while (0)
#define INVALID32    0xFFFFFFFFU

// Same arguments, no text in them
static const char* const gs_vSame[][2] = {
    { "SetWindowLongW", "SetWindowLongA" }, { "CallWindowProcW", "CallWindowProcA" }, { "PostMessageW", "PostMessageA" },
    { "GetMessageW", "GetMessageA" }, { "PeekMessageW", "PeekMessageA" }, { "DispatchMessageW", "DispatchMessageA" },
    { "CreateDCW", "CreateDCA" }, { NULL, NULL }
};
const char* wow_same_function(const char* name)
{
    int i;
    for (i = 0; gs_vSame[i][0]; i++) if (strcmp(gs_vSame[i][0], name) == 0) return gs_vSame[i][1];
    return name;
}

// The handler of a function with 8-bit text
static QWORD call_a(const char* name, DWORD* a)
{
    static const WOW64_SIG* const t[] = { gs_vWoW64ApiSigs, gs_vWoW64GuiSigs };
    int i, k;
    for (k = 0; k < 2; k++)
        for (i = 0; t[k][i].name; i++)
            if (t[k][i].custom && strcmp(t[k][i].name, name) == 0) return t[k][i].custom(a);
    return 0;
}

static char* narrow(DWORD w, char* out, int cap)        // NULL stays NULL
{
    const WORD* s = (const WORD*)P32(w);
    int n = 0;
    if (!s) return NULL;
    while (s[n] && n < cap - 1) n++;
    out[0] = '\0';
    int len = n ? (int)W64("WideCharToMultiByte", 65001, 0, s, n, out, cap - 1, 0, 0) : 0;
    out[len > 0 ? len : 0] = '\0';
    return out;
}
static int widen(const char* s, WORD* out, int cap)     // characters without the end
{
    WORD t[512];
    int n = (int)W64("MultiByteToWideChar", 65001, 0, s, -1, t, 512), i;
    if (n > 0) n--;
    if (n < 0) n = 0;
    for (i = 0; i < n && i < cap - 1; i++) out[i] = t[i];
    if (cap > 0) out[i] = 0;
    return n;
}

#define PATHW(n)     char n[512]; DWORD b[8]; int i; for (i = 0; i < 8; i++) b[i] = a[i]; b[0] = A32(narrow(a[0], n, sizeof(n)))
H(CreateFileW)          { PATHW(p); return call_a("CreateFileA", b); }
H(CreateDirectoryW)     { PATHW(p); return call_a("CreateDirectoryA", b); }
H(SetCurrentDirectoryW) { PATHW(p); return call_a("SetCurrentDirectoryA", b); }
H(GetModuleHandleW)     { PATHW(p); return call_a("GetModuleHandleA", b); }
H(GetCurrentDirectoryW)
{
    char p[512];
    WORD w[512];
    DWORD b[2] = { sizeof(p), A32(p) };
    call_a("GetCurrentDirectoryA", b);
    DWORD n = (DWORD)widen(p, w, 512);
    if (!a[1] || a[0] <= n) return n + 1;
    memcpy(P32(a[1]), w, (int)(n + 1) * 2);
    return n;
}
H(GetFullPathNameW)
{
    char in[512], p[512];
    WORD w[512];
    DWORD b[4] = { A32(narrow(a[0], in, sizeof(in))), sizeof(p), A32(p), 0 };
    if (!a[0] || !call_a("GetFullPathNameA", b)) return 0;
    DWORD n = (DWORD)widen(p, w, 512), i, last = 0;
    if (!a[2] || a[1] <= n) return n + 1;
    memcpy(P32(a[2]), w, (int)(n + 1) * 2);
    for (i = 0; i < n; i++) if (w[i] == '\\') last = i + 1;
    if (a[3]) *(DWORD*)P32(a[3]) = last < n ? a[2] + last * 2 : 0;
    return n;
}
static void find_out(const BYTE* f, BYTE* o)            // WIN32_FIND_DATA: 44 bytes, name[260], short name[14]
{
    memcpy(o, f, 44);
    widen((const char*)f + 44, (WORD*)(o + 44), 260);
    widen((const char*)f + 304, (WORD*)(o + 564), 14);
}
H(FindFirstFileW)
{
    char p[512];
    BYTE f[336];
    DWORD b[2] = { A32(narrow(a[0], p, sizeof(p))), A32(f) };
    memset(f, 0, sizeof(f));
    if (!a[0] || !a[1]) ERR(87, INVALID32);
    DWORD h = (DWORD)call_a("FindFirstFileA", b);
    if (h != INVALID32) find_out(f, (BYTE*)P32(a[1]));
    return h;
}
H(FindNextFileW)
{
    BYTE f[336];
    DWORD b[2] = { a[0], A32(f) };
    memset(f, 0, sizeof(f));
    if (!call_a("FindNextFileA", b)) return 0;
    find_out(f, (BYTE*)P32(a[1]));
    return 1;
}

H(VariantInit)   { *(WORD*)P32(a[0]) = 0; return 0; }
H(ret0)          { (void)a; return 0; }
H(ret1)          { (void)a; return 1; }
H(GetActiveProcessorCount) { int n = GetOnlineProcessorCount(); (void)a; return (QWORD)(n > 0 ? n : 1); }     // GetSystemInfo says 1 for old programs
// Drawing with the graphics unit (d3d9.dll). 1: Intel, 2: AMD Radeon HD 7850
#define GPU_AMD AMD_SI_App_IsUser(wow_state())
H(JG_GpuOpen)    { return a[0] == 1 ? (QWORD)I915_App_Open(wow_state()) : a[0] == 2 ? (QWORD)AMD_SI_App_Open(wow_state()) : 0; }
H(JG_GpuAlloc)
{
    DWORD va, p = 0;
    if (a[1]) p = GPU_AMD ? AMD_SI_App_Alloc(wow_state(), a[0], &va) : I915_App_Alloc(wow_state(), a[0], &va);
    if (p) *(DWORD*)P32(a[1]) = va;
    return p;
}
H(JG_GpuFree)    { return GPU_AMD ? (QWORD)AMD_SI_App_Free(wow_state(), a[0]) : (QWORD)I915_App_Free(wow_state(), a[0]); }
H(JG_GpuRun)     { return GPU_AMD ? (QWORD)AMD_SI_App_Run(wow_state(), a[0], a[1]) : (QWORD)I915_App_Run(wow_state(), a[0], a[1]); }
H(nochange)      { (void)a; ERR(50, INVALID32); }       // changes of folders are not reported
H(unsupported)   { (void)a; ERR(50, 0); }
H(GetNumberOfConsoleInputEvents) { if (a[1]) *(DWORD*)P32(a[1]) = 0; return 1; }
H(WriteConsoleW)
{
    char t[256];
    WORD w[128];
    DWORD done = 0, n, i;
    const WORD* s = (const WORD*)P32(a[1]);
    for (; s && done < a[2]; done += n)
    {
        for (n = 0; n < 80 && done + n < a[2]; n++) w[n] = s[done + n];
        w[n] = 0;
        narrow(A32(w), t, sizeof(t));
        W64("WriteConsoleA", a[0], t, strlen(t), &i, 0);
    }
    if (a[3]) *(DWORD*)P32(a[3]) = done;
    return 1;
}

H(MessageBoxW)
{
    char t[1024], c[256];
    DWORD b[4] = { a[0], A32(narrow(a[1], t, sizeof(t))), A32(narrow(a[2], c, sizeof(c))), a[3] };
    return call_a("MessageBoxA", b);
}
H(SetWindowTextW) { char t[512]; return W64("SetWindowTextA", a[0], narrow(a[1], t, sizeof(t))); }
H(CharLowerBuffW) { DWORD i; WORD* p = (WORD*)P32(a[0]); for (i = 0; i < a[1]; i++) if ((p[i] >= 'A' && p[i] <= 'Z') || (p[i] >= 0x410 && p[i] < 0x430)) p[i] += 32; return a[1]; }
H(EnumDisplaySettingsW)
{
    BYTE m[156], *o = (BYTE*)P32(a[2]);
    DWORD b[3] = { 0, a[1], A32(m) };
    memset(m, 0, sizeof(m));
    if (!o || !call_a("EnumDisplaySettingsA", b)) return 0;
    *(DWORD*)(o + 72) = *(DWORD*)(m + 40);              // the names are twice as long
    memcpy(o + 168, m + 104, 20);
    return 1;
}
H(AddFontMemResourceEx) { if (a[3]) *(DWORD*)P32(a[3]) = 1; return 1; }
H(TextOutW)
{
    char t[1024];
    WORD w[256];
    DWORD i, n = a[4] < 255 ? a[4] : 255;
    for (i = 0; i < n; i++) w[i] = ((const WORD*)P32(a[3]))[i];
    w[n] = 0;
    narrow(A32(w), t, sizeof(t));
    DWORD b[5] = { a[0], a[1], a[2], A32(t), (DWORD)strlen(t) };
    return call_a("TextOutA", b);
}
H(GetTextExtentExPointW)        // as wide as TextOutW draws it: Korean characters take twice the room of others
{
    const WORD* s = (const WORD*)P32(a[1]);
    DWORD i, w = 0, fit = 0, *size = (DWORD*)P32(a[6]);
    for (i = 0; s && i < a[2]; i++)
    {
        int one[2] = { 8, 16 };
        W64("GetTextExtentPoint32W", a[0], s + i, 1, one);
        w += (DWORD)one[0];
        if (a[5] && (!a[4] || w <= a[3])) ((DWORD*)P32(a[5]))[i] = w;
        if (w <= a[3]) fit = i + 1;
    }
    if (a[4]) *(DWORD*)P32(a[4]) = fit;
    if (!size) return 0;
    size[0] = w; size[1] = 16;
    return 1;
}

// Folders of the user: \JGOS_User on the drive of the program, or on another one if that cannot be written
static BOOL user_folder(char drive, const char* sub, char* out)
{
    char p[64];
    sprintf(p, "%c:/JGOS_User", drive);
    if (!VFS_IsDirectory(p) && !VFS_CreateDir(p)) return FALSE;
    sprintf(out, "%c:/JGOS_User/%s", drive, sub);
    return VFS_IsDirectory(out) || VFS_CreateDir(out);
}
H(SHGetFolderPathA)                                     // (window, folder, token, flags, path)
{
    WOW64_STATE* st = wow_state();
    DWORD id = a[1] & 0xFF;
    const char* sub = id == 5 ? "Documents" : id == 0x1A ? "AppData" : id == 0x1C ? "LocalAppData" :
                      (id == 0x23 || id == 0x2E) ? "Common" : id == 0x27 ? "Pictures" : id == 0x0D ? "Music" : "Desktop";
    char p[96];
    int i, n = VFS_GetVolumeCount();
    BOOL ok;
    if (!a[4]) return 0x80070057U;
    if (id == 0x24 || id == 0x25 || id == 0x29) { strcpy((char*)P32(a[4]), "C:\\WINDOWS"); return 0; }
    ok = user_folder(st->exeDir[0], sub, p);
    for (i = 0; i < n && !ok; i++)
    {
        VFS_VOLUME_INFO v;
        if (VFS_GetVolumeInfo(i, &v)) ok = user_folder(v.letter, sub, p);
    }
    *(char*)P32(a[4]) = '\0';
    if (!ok) return 0x80004005U;
    wow_path_out(p, (char*)P32(a[4]), 260);
    DebugLog_Write("WOW64", "Folder %d is %s", (int)id, p);
    return 0;
}

#define C(n, c)       { #n, c, 0, h32_##n, 0 }
#define A_(n, c, f)   { #n, c, 0, h32_##f, 0 }
const WOW64_SIG gs_vWoW64WideSigs[] = {
    C(CreateFileW, 7), C(CreateDirectoryW, 2), C(SetCurrentDirectoryW, 1), C(GetModuleHandleW, 1), C(GetCurrentDirectoryW, 2), C(GetFullPathNameW, 4),
    C(FindFirstFileW, 2), C(FindNextFileW, 2), A_(FindFirstChangeNotificationW, 3, nochange), A_(FindNextChangeNotification, 1, ret0),
    A_(FindCloseChangeNotification, 1, ret1), A_(ReadDirectoryChangesW, 8, unsupported), A_(Module32First, 2, ret0), A_(Module32Next, 2, ret0),
    A_(ReadConsoleInputA, 4, ret0), C(GetNumberOfConsoleInputEvents, 2), A_(WriteFileEx, 5, unsupported), C(WriteConsoleW, 5),
    C(MessageBoxW, 4), C(SetWindowTextW, 2), C(CharLowerBuffW, 2), C(EnumDisplaySettingsW, 3), A_(CreateIconFromResourceEx, 7, ret1),
    C(AddFontMemResourceEx, 4), A_(RemoveFontMemResourceEx, 1, ret1), A_(SetDeviceGammaRamp, 2, ret1), C(TextOutW, 5), C(GetTextExtentExPointW, 7),
    C(SHGetFolderPathA, 5), C(VariantInit, 1), A_(VariantClear, 1, VariantInit), C(GetActiveProcessorCount, 1),
    C(JG_GpuOpen, 1), C(JG_GpuAlloc, 2), C(JG_GpuFree, 1), C(JG_GpuRun, 2),
    { NULL, 0, 0, NULL, 0 }
};
