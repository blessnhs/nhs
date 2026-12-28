/**
 *  파일 : WIN32/WoW64Wide.c
 *
 *  전체 기능 : 32비트 프로그램의 UTF-16 함수(…W), 사용자 폴더, 최근 프로그램이 쓰는 작은 함수들
 *    UTF-16 글자를 UTF-8로 바꾼 뒤, 같은 일을 하는 8비트 함수(…A)의 처리기를 부른다. 결과 글자는 다시 UTF-16으로 바꿔 돌려준다.
 *    일이 똑같고 글자가 들어 있지 않은 함수(SetWindowLongW 등)는 이름만 A 함수로 바꿔 같은 코드를 쓴다(wow_same_function).
 *    표에서 A_(이름, 인자 수, 처리기)는 "이 함수는 저 처리기로 충분하다"는 뜻이다(ret0 = 늘 0, ret1 = 늘 1).
 *
 *  이 파일을 쓰는 곳 : WIN32/WoW64.c
 */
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
/**
 *  W 함수의 이름을 하는 일이 똑같은 A 함수의 이름으로 바꾸기
 *
 *  입력   : name (const char*) - 함수 이름
 *  반환   : const char* - 바꾼 이름. 표에 없으면 받은 이름 그대로
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetProcAddress() → wow_module_proc() → wow_get_import() → wow_same_function()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_bind_imports() → wow_get_import() → wow_same_function()
 *  호출하는 곳 : wow_get_import()
 *  호출하는 함수 : strcmp()
 */
const char* wow_same_function(const char* name)
{
    int i;
    for (i = 0; gs_vSame[i][0]; i++) if (strcmp(gs_vSame[i][0], name) == 0) return gs_vSame[i][1];
    return name;
}

/**
 *  8비트 글자 함수(…A)의 처리기를 이름으로 찾아 부르기
 *
 *  입력   : name (const char*) - 함수 이름
 *           a (DWORD*) - 그 처리기에 넘길 인자 배열(UTF-8로 바꾼 것)
 *  반환   : QWORD - 처리기가 돌려준 값. 못 찾으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_CreateFileW() → call_a()
 *  호출하는 곳 : h32_CreateFileW(), h32_CreateDirectoryW(), h32_SetCurrentDirectoryW(), h32_GetModuleHandleW(), h32_GetCurrentDirectoryW(), h32_GetFullPathNameW(), h32_FindFirstFileW(), h32_FindNextFileW() 외 3곳
 *  호출하는 함수 : strcmp()
 */
static QWORD call_a(const char* name, DWORD* a)
{
    static const WOW64_SIG* const t[] = { gs_vWoW64ApiSigs, gs_vWoW64GuiSigs };
    int i, k;
    for (k = 0; k < 2; k++)
        for (i = 0; t[k][i].name; i++)
            if (t[k][i].custom && strcmp(t[k][i].name, name) == 0) return t[k][i].custom(a);
    return 0;
}

/**
 *  UTF-16 글자를 UTF-8로 바꾸기
 *
 *  입력   : w (DWORD) - UTF-16 글자의 32비트 주소
 *           cap (int) - out의 크기
 *  출력   : out (char*) - UTF-8 글자
 *  반환   : char* - out. 주소가 0이면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_CreateFileW() → narrow()
 *  호출하는 곳 : h32_CreateFileW(), h32_CreateDirectoryW(), h32_SetCurrentDirectoryW(), h32_GetModuleHandleW(), h32_GetFullPathNameW(), h32_FindFirstFileW(), h32_WriteConsoleW(), h32_MessageBoxW() 외 2곳
 */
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
/**
 *  UTF-8 글자를 UTF-16으로 바꾸기
 *
 *  입력   : s (const char*) - UTF-8 글자
 *           cap (int) - out에 담을 수 있는 글자 수
 *  출력   : out (WORD*) - UTF-16 글자(늘 0으로 끝난다)
 *  반환   : int - 끝 표시를 뺀 전체 글자 수. cap보다 클 수도 있다
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_GetCurrentDirectoryW() → widen()
 *  호출하는 곳 : h32_GetCurrentDirectoryW(), h32_GetFullPathNameW(), find_out()
 */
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
/**
 *  파일 열기나 만들기. a[0] = 경로(UTF-16), 나머지는 CreateFileA와 같다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 파일 핸들. 실패하면 0xFFFFFFFF
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_CreateFileW()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : narrow(), call_a()
 */
H(CreateFileW)          { PATHW(p); return call_a("CreateFileA", b); }
/**
 *  폴더 만들기. a[0] = 경로(UTF-16)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_CreateDirectoryW()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : narrow(), call_a()
 */
H(CreateDirectoryW)     { PATHW(p); return call_a("CreateDirectoryA", b); }
/**
 *  지금 폴더 바꾸기. a[0] = 경로(UTF-16)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_SetCurrentDirectoryW()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : narrow(), call_a()
 */
H(SetCurrentDirectoryW) { PATHW(p); return call_a("SetCurrentDirectoryA", b); }
/**
 *  올라와 있는 모듈의 핸들 얻기. a[0] = 이름(UTF-16), 0이면 프로그램 자신
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 모듈 핸들. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_GetModuleHandleW()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : narrow(), call_a()
 */
H(GetModuleHandleW)     { PATHW(p); return call_a("GetModuleHandleA", b); }
/**
 *  지금 폴더 얻기. a[0] = 버퍼에 담을 수 있는 글자 수, a[1] = 결과(UTF-16)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수. 버퍼가 작으면 필요한 크기(끝 표시 포함)
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_GetCurrentDirectoryW()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : call_a(), widen(), memcpy()
 */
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
/**
 *  완전한 경로로 바꾸기. a[0] = 경로, a[1] = 버퍼 크기, a[2] = 결과, a[3] = 결과 안에서 파일 이름이 시작되는 곳을 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수. 버퍼가 작으면 필요한 크기(끝 표시 포함), 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_GetFullPathNameW()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : narrow(), call_a(), widen(), memcpy()
 */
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
/**
 *  찾은 파일의 정보를 W 함수의 모양으로 바꾸기
 *
 *  기능   : WIN32_FIND_DATA의 앞 44바이트(속성, 시각, 크기)는 같고, 이름 260자와 짧은 이름 14자만 두 배로 길다.
 *  입력   : f (const BYTE*) - A 함수가 채운 정보
 *  출력   : o (BYTE*) - W 함수가 돌려줄 정보
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_FindFirstFileW() → find_out()
 *  호출하는 곳 : h32_FindFirstFileW(), h32_FindNextFileW()
 *  호출하는 함수 : memcpy(), widen()
 */
static void find_out(const BYTE* f, BYTE* o)            // WIN32_FIND_DATA: 44 bytes, name[260], short name[14]
{
    memcpy(o, f, 44);
    widen((const char*)f + 44, (WORD*)(o + 44), 260);
    widen((const char*)f + 304, (WORD*)(o + 564), 14);
}
/**
 *  파일 찾기 시작하기. a[0] = 찾을 이름(UTF-16), a[1] = 결과를 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 찾기 핸들. 없으면 0xFFFFFFFF
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_FindFirstFileW()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : wow_set_error(), narrow(), memset(), call_a(), find_out()
 */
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
/**
 *  다음 파일 찾기. a[0] = 찾기 핸들, a[1] = 결과를 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_FindNextFileW()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : memset(), call_a(), find_out()
 */
H(FindNextFileW)
{
    BYTE f[336];
    DWORD b[2] = { a[0], A32(f) };
    memset(f, 0, sizeof(f));
    if (!call_a("FindNextFileA", b)) return 0;
    find_out(f, (BYTE*)P32(a[1]));
    return 1;
}

/**
 *  VARIANT를 빈 값으로 만들기. a[0] = VARIANT의 주소
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0(S_OK)
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_VariantInit()
 *  등록된 표 : gs_vWoW64WideSigs
 */
H(VariantInit)   { *(WORD*)P32(a[0]) = 0; return 0; }
/**
 *  늘 0을 돌려주는 처리기. 할 일이 없거나 지원하지 않는 함수에 쓴다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_ret0()
 *  등록된 표 : gs_vWoW64WideSigs
 */
H(ret0)          { (void)a; return 0; }
/**
 *  늘 1을 돌려주는 처리기. 성공했다고만 답하면 되는 함수에 쓴다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_ret1()
 *  등록된 표 : gs_vWoW64WideSigs
 */
H(ret1)          { (void)a; return 1; }
/**
 *  켜져 있는 논리 CPU 수 얻기. GetSystemInfo는 옛 프로그램을 위해 1이라고 답한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - CPU 수(1 이상)
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_GetActiveProcessorCount()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : GetOnlineProcessorCount()
 */
H(GetActiveProcessorCount) { int n = GetOnlineProcessorCount(); (void)a; return (QWORD)(n > 0 ? n : 1); }     // GetSystemInfo says 1 for old programs
// Drawing with the graphics unit (d3d9.dll). 1: Intel, 2: AMD Radeon HD 7850
#define GPU_AMD AMD_SI_App_IsUser(wow_state())
/**
 *  우리 d3d9.dll이 그래픽 카드로 그리도록 열기. a[0] = 1이면 Intel 내장 그래픽, 2이면 AMD Radeon HD 7850
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 쓸 수 있으면 1, 아니면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : I915_App_Open(), wow_state(), AMD_SI_App_Open()
 */
H(JG_GpuOpen)    { return a[0] == 1 ? (QWORD)I915_App_Open(wow_state()) : a[0] == 2 ? (QWORD)AMD_SI_App_Open(wow_state()) : 0; }
/**
 *  그래픽 카드와 함께 쓰는 메모리 얻기. a[0] = 크기, a[1] = 카드가 보는 주소를 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 프로그램이 볼 32비트 주소. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuAlloc()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : AMD_SI_App_IsUser(), wow_state(), AMD_SI_App_Alloc(), I915_App_Alloc()
 */
H(JG_GpuAlloc)
{
    DWORD va, p = 0;
    if (a[1]) p = GPU_AMD ? AMD_SI_App_Alloc(wow_state(), a[0], &va) : I915_App_Alloc(wow_state(), a[0], &va);
    if (p) *(DWORD*)P32(a[1]) = va;
    return p;
}
/**
 *  그래픽 카드와 함께 쓰던 메모리 돌려주기. a[0] = JG_GpuAlloc이 준 주소
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuFree()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : AMD_SI_App_IsUser(), wow_state(), AMD_SI_App_Free(), I915_App_Free()
 */
H(JG_GpuFree)    { return GPU_AMD ? (QWORD)AMD_SI_App_Free(wow_state(), a[0]) : (QWORD)I915_App_Free(wow_state(), a[0]); }
/**
 *  그래픽 카드에 명령 실행시키기. a[0] = 명령이 있는 곳(카드가 보는 주소), a[1] = 기다릴 시간(밀리초)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0 끝났다, 1 할 수 없다, 2 카드가 멈췄다(AMD는 멈춘 그리기 번호를 4비트 위에 함께 넣는다)
 *  콜스택 : d3d9.dll(그리기) → JG_GpuRun → WoW64_Thunk32To64 → WoW64_DispatchAPI() → h32_JG_GpuRun() → I915_App_Run() 또는 AMD_SI_App_Run()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : AMD_SI_App_IsUser(), wow_state(), AMD_SI_App_Run(), I915_App_Run()
 */
H(JG_GpuRun)     { return GPU_AMD ? (QWORD)AMD_SI_App_Run(wow_state(), a[0], a[1]) : (QWORD)I915_App_Run(wow_state(), a[0], a[1]); }
/**
 *  폴더가 바뀌는 것을 지켜보는 함수. 지원하지 않는다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 0xFFFFFFFF(오류 50)
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_nochange()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : wow_set_error()
 */
H(nochange)      { (void)a; ERR(50, INVALID32); }       // changes of folders are not reported
/**
 *  지원하지 않는 함수. 오류 50(ERROR_NOT_SUPPORTED)을 적는다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_unsupported()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : wow_set_error()
 */
H(unsupported)   { (void)a; ERR(50, 0); }
/**
 *  콘솔에 들어온 입력의 수 얻기. 항상 0개. a[1] = 개수를 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_GetNumberOfConsoleInputEvents()
 *  등록된 표 : gs_vWoW64WideSigs
 */
H(GetNumberOfConsoleInputEvents) { if (a[1]) *(DWORD*)P32(a[1]) = 0; return 1; }
/**
 *  콘솔에 UTF-16 글자 쓰기. a[1] = 글자, a[2] = 글자 수, a[3] = 쓴 글자 수를 받을 자리
 *
 *  기능   : 80글자씩 UTF-8로 바꿔 WriteConsoleA로 넘긴다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_WriteConsoleW()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : narrow(), strlen()
 */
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

/**
 *  메시지 창 띄우기. a[0] = 부모 창, a[1] = 내용, a[2] = 제목, a[3] = 버튼 종류
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 누른 버튼의 번호
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_MessageBoxW()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : narrow(), call_a()
 */
H(MessageBoxW)
{
    char t[1024], c[256];
    DWORD b[4] = { a[0], A32(narrow(a[1], t, sizeof(t))), A32(narrow(a[2], c, sizeof(c))), a[3] };
    return call_a("MessageBoxA", b);
}
/**
 *  창의 제목 바꾸기. a[0] = 창, a[1] = 제목(UTF-16)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_SetWindowTextW()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : narrow()
 */
H(SetWindowTextW) { char t[512]; return W64("SetWindowTextA", a[0], narrow(a[1], t, sizeof(t))); }
/**
 *  글자들을 소문자로 바꾸기(영문자와 러시아 글자). a[0] = 글자, a[1] = 글자 수
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 바꾼 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_CharLowerBuffW()
 *  등록된 표 : gs_vWoW64WideSigs
 */
H(CharLowerBuffW) { DWORD i; WORD* p = (WORD*)P32(a[0]); for (i = 0; i < a[1]; i++) if ((p[i] >= 'A' && p[i] <= 'Z') || (p[i] >= 0x410 && p[i] < 0x430)) p[i] += 32; return a[1]; }
/**
 *  쓸 수 있는 화면 해상도 얻기. a[1] = 순서, a[2] = 결과(DEVMODEW)
 *
 *  기능   : W 함수의 DEVMODE는 이름이 두 배로 길어서, A 함수의 결과를 자리만 옮겨 담는다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 있으면 1, 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_EnumDisplaySettingsW()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : memset(), call_a(), memcpy()
 */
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
/**
 *  메모리에 있는 글꼴 등록하기. 흉내만 낸다. a[3] = 글꼴 수를 받을 자리(1)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_AddFontMemResourceEx()
 *  등록된 표 : gs_vWoW64WideSigs
 */
H(AddFontMemResourceEx) { if (a[3]) *(DWORD*)P32(a[3]) = 1; return 1; }
/**
 *  글자 그리기. a[0] = DC, a[1] = X, a[2] = Y, a[3] = 글자(UTF-16), a[4] = 글자 수(255까지)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_TextOutW()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : narrow(), strlen(), call_a()
 */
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
/**
 *  글자마다의 너비와, 정해진 너비에 들어가는 글자 수 얻기
 *
 *  기능   : 한글은 다른 글자의 두 배 너비로 센다(TextOutW가 그렇게 그린다). a[0] = DC, a[1] = 글자(UTF-16), a[2] = 글자 수, a[3] = 최대 너비,
 *           a[4] = 들어가는 글자 수를 받을 자리, a[5] = 글자마다의 누적 너비를 받을 배열, a[6] = 전체 크기를 받을 자리
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_GetTextExtentExPointW()
 *  등록된 표 : gs_vWoW64WideSigs
 */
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

/**
 *  사용자 폴더(드라이브:/JGOS_User/…)를 찾고, 없으면 만들기
 *
 *  입력   : drive (char) - 드라이브 글자
 *           sub (const char*) - 폴더 이름(Documents 등)
 *  출력   : out (char*) - 만들어진 경로
 *  반환   : BOOL - 폴더가 있거나 만들었으면 TRUE. 쓸 수 없는 드라이브이면 FALSE
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_SHGetFolderPathA() → user_folder()
 *  호출하는 곳 : h32_SHGetFolderPathA()
 *  호출하는 함수 : sprintf(), VFS_IsDirectory(), VFS_CreateDir()
 */
static BOOL user_folder(char drive, const char* sub, char* out)
{
    char p[64];
    sprintf(p, "%c:/JGOS_User", drive);
    if (!VFS_IsDirectory(p) && !VFS_CreateDir(p)) return FALSE;
    sprintf(out, "%c:/JGOS_User/%s", drive, sub);
    return VFS_IsDirectory(out) || VFS_CreateDir(out);
}
/**
 *  내 문서, 바탕 화면 같은 폴더의 경로 얻기
 *
 *  기능   : a[1] = 폴더 번호(CSIDL), a[4] = 경로를 받을 자리(260바이트). 프로그램이 있는 드라이브의 \JGOS_User 아래에 두고, 그 드라이브에 쓸 수
 *           없으면 다른 드라이브를 차례로 해 본다. Windows 폴더와 Program Files를 바라면 "C:\WINDOWS"를 준다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0(S_OK). 자리가 없으면 0x80070057, 만들지 못했으면 0x80004005
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_SHGetFolderPathA()
 *  등록된 표 : gs_vWoW64WideSigs
 *  호출하는 함수 : wow_state(), VFS_GetVolumeCount(), strcpy(), user_folder(), VFS_GetVolumeInfo(), wow_path_out(), DebugLog_Write()
 */
H(SHGetFolderPathA)                                     // (window, folder, token, flags, path)
{
    WOW64_STATE* st = wow_state();
    // [비트] 아래 8비트만 쓴다
    DWORD id = a[1] & 0xFF;
    // [비트] 폴더 번호는 아래 8비트다. 위쪽 비트(0x8000 CSIDL_FLAG_CREATE 등)는 옵션이라 뗀다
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
