/**
 *  파일 : WIN32/WoW64.c
 *
 *  전체 기능 : 32비트 Windows 프로그램(PE32)을 64비트 커널에서 실행한다 : 실행 파일과 DLL 올리기, 함수 호출 이어 주기, 스레드, 예외 처리
 *    64비트 CPU는 코드 세그먼트를 바꾸는 것만으로 32비트 코드를 그대로 실행할 수 있다(호환 모드, CS = 0x28). 그래서 명령을 흉내 내지
 *    않고 진짜로 실행하며, Windows 함수를 부를 때만 64비트로 넘어온다.
 *
 *    함수 호출이 지나가는 길 :
 *      32비트 코드가 CALL → 그 함수의 짧은 코드(thunk : mov eax, 번호 / jmp WoW64_Thunk32To64)
 *      → WoW64Trampoline.asm이 64비트로 바꿈 → WoW64_DispatchAPI(번호, 인자) → 처리기 또는 w32_… 함수 → 32비트로 돌아감
 *    반대로 커널이 32비트 함수(창 프로시저, 스레드 함수, DllMain)를 부를 때는 WoW64_Call32()를 쓴다.
 *
 *    지켜야 할 것 :
 *      - 32비트 프로그램이 보는 주소는 모두 4GB 아래여야 한다(메모리, 스택, 개체).
 *      - 재배치 정보가 없는 exe는 정해진 주소(0x00400000~0x007FFFFF)에서만 돈다. 커널이 그 범위를 비워 두며, 한 번에 하나만 쓸 수 있다.
 *      - FS 레지스터가 스레드 정보(TEB)를 가리킨다. FS:[0]은 예외 처리기 목록의 머리다.
 *    파일 나누기 : WoW64Api.c = 함수 표와 kernel32 등, WoW64Gui.c = 창과 그리기, WoW64Com.c = DirectX 개체, WoW64Wide.c = UTF-16 이름.
 *
 *  이 파일을 쓰는 곳 : WIN32/WoW64Api.c, WIN32/WoW64Gui.c, WIN32/PELoader.c, WIN32/WoW64Com.c, WIN32/Win32API.c, WIN32/WoW64Wide.c, WoW64Trampoline.asm, InterruptHandler.c, WIN32/Win32GUI.c
 */
#include "WoW64Int.h"
#include "../Descriptor.h"
#include "../AssemblyUtility.h"
#include "../Console.h"
#include "../FS/vfs.h"

// ============================================================================
// WoW64: runs 32-bit Windows programs (PE32) in compatibility mode.
//   this file      loader for the exe and its DLLs, API thunks, threads, exceptions
//   WoW64Api.c     table of the API functions and the ones that need conversion
//   WoW64Com.c     DirectDraw and DirectSound objects
// ============================================================================

// Programs without relocations can only run at the address they were linked for. The kernel leaves
// this range free (elf_x86_64.x), so one such program can run at a time.
#define WOW64_FIXED_START   0x00400000U
#define WOW64_FIXED_END     0x00800000U

#define WOW64_MAX_IMAGE     ( 64 * 1024 * 1024 )

static volatile BOOL gs_bFixedInUse = FALSE;

#pragma pack(push, 1)
typedef struct {
    DWORD Characteristics, TimeDateStamp, Version, Name, Base;
    DWORD NumberOfFunctions, NumberOfNames, AddressOfFunctions, AddressOfNames, AddressOfNameOrdinals;
} WOW64_EXPORT_DIR;
#pragma pack(pop)

typedef struct { DWORD code, flags, next, address, count, info[15]; } WOW64_EXCEPTION32;

#define CTX_SIZE   0x2CC
#define CTX(c, o)  (*(DWORD*)((BYTE*)(c) + (o)))
#define CTX_EDI 0x9C
#define CTX_ESI 0xA0
#define CTX_EBX 0xA4
#define CTX_EDX 0xA8
#define CTX_ECX 0xAC
#define CTX_EAX 0xB0
#define CTX_EBP 0xB4
#define CTX_EIP 0xB8
#define CTX_EFL 0xC0
#define CTX_ESP 0xC4

/**
 *  영문 대문자를 소문자로 바꾸기
 *
 *  입력   : c (int) - 글자
 *  반환   : int - 바꾼 글자
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_lstrcmpiA() → wow_stricmp() → wow_tolower()
 *  호출하는 곳 : wow_stricmp()
 */
static int wow_tolower(int c) { return (c >= 'A' && c <= 'Z') ? (c + 32) : c; }

/**
 *  대소문자를 가리지 않고 두 글자를 비교
 *
 *  입력   : a (const char*) - 첫 번째 글자
 *           b (const char*) - 두 번째 글자
 *  반환   : int - 같으면 0, a가 앞이면 음수, 뒤이면 양수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_lstrcmpiA() → wow_stricmp()
 *  호출하는 곳 : wow_is_builtin(), wow_get_import(), wow_find_module(), h32_lstrcmpiA(), reg_get(), h32_RegDeleteKeyA(), h32_RegEnumValueA(), h32_RegQueryInfoKeyA() 외 6곳
 *  호출하는 함수 : wow_tolower()
 */
int wow_stricmp(const char* a, const char* b)
{
    while (*a && *b)
    {
        int d = wow_tolower((unsigned char)*a) - wow_tolower((unsigned char)*b);
        if (d) return d;
        a++; b++;
    }
    return wow_tolower((unsigned char)*a) - wow_tolower((unsigned char)*b);
}

/**
 *  글자를 정해진 크기 안에서 복사(늘 0으로 끝낸다)
 *
 *  입력   : src (const char*) - 원본
 *           cap (int) - dst의 크기
 *  출력   : dst (char*) - 결과
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LoadLibraryA() → wow_load_library() → wow_copy()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_copy()
 *  호출하는 곳 : wow_module_name(), wow_new_module(), wow_load_library(), WoW64_LoadPE32()
 */
static void wow_copy(char* dst, const char* src, int cap)
{
    int i = 0;
    while (src[i] && i < cap - 1) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

/**
 *  커널 경로를 Windows 식 경로로 바꾸기
 *
 *  기능   : '/'를 '\'로 바꾸고, 이어진 '\'는 하나로 줄인다. 프로그램에 경로를 돌려줄 때 쓴다.
 *  입력   : in (const char*) - 커널 경로
 *           cap (int) - 결과 버퍼의 크기
 *  출력   : out (char*) - 결과
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetModuleFileNameA() → wow_path_out()
 *  호출하는 곳 : WoW64_RunEntry32(), h32_GetModuleFileNameA(), h32_GetModuleFileNameW(), h32_GetCurrentDirectoryA(), h32_GetTempPathA(), reg_load(), h32_SHGetFolderPathA()
 */
void wow_path_out(const char* in, char* out, int cap)
{
    int o = 0;
    while (*in && o < cap - 1)
    {
        char c = (*in == '/') ? '\\' : *in;
        in++;
        if (c == '\\' && o > 0 && out[o - 1] == '\\') continue;
        out[o++] = c;
    }
    out[o] = '\0';
}

// ============================================================================
// Thunks: every API function gets a 10-byte 32-bit stub: mov eax, idx; jmp WoW64_Thunk32To64
// ============================================================================
/**
 *  32비트 프로그램이 부를 짧은 코드(thunk) 하나 만들기
 *
 *  기능   : 표에 처리기를 적고, "mov eax, 번호 / jmp WoW64_Thunk32To64" 10바이트를 4GB 아래의 코드 영역에 쓴다.
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           name (const char*) - 함수 이름(로그용). COM 함수이면 NULL
 *           fn64 (void*) - 바로 부를 64비트 함수. 처리기가 따로 있으면 NULL
 *           custom (WOW64_CUSTOM_HANDLER) - 인자를 바꿔야 하는 함수의 처리기
 *           argCount (BYTE) - 인자 수(4바이트 단위)
 *           isCdecl (BYTE) - 부른 쪽이 스택을 치우는 방식(cdecl)인지
 *  반환   : DWORD - 짧은 코드의 32비트 주소. 자리(3072개)가 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetProcAddress() → wow_module_proc() → wow_get_import() → wow_alloc_thunk()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_gui_init() → wow_alloc_thunk()
 *  호출하는 곳 : wow_get_import(), make_table(), wow_thread_thunk(), wow_gui_init()
 *  호출하는 함수 : Lock(), Unlock(), WoW64_Thunk32To64(주소를 넘김)
 */
DWORD wow_alloc_thunk(WOW64_STATE* st, const char* name, void* fn64, WOW64_CUSTOM_HANDLER custom,
                      BYTE argCount, BYTE isCdecl)
{
    Lock(&st->lock);
    int idx = st->thunkCount;
    if (idx >= WOW64_MAX_THUNKS)
    {
        Unlock(&st->lock);
        return 0;
    }
    WOW64_THUNK_ENTRY* e = &st->thunks[idx];
    e->fn64     = fn64;
    e->custom   = custom;
    e->name     = name;
    e->argCount = argCount;
    e->isCdecl  = isCdecl;

    BYTE* p = st->thunkCodeBuf + (QWORD)idx * WOW64_THUNK_SIZE;
    p[0] = 0xB8;                                        // mov eax, imm32
    *(DWORD*)(p + 1) = (DWORD)idx;
    p[5] = 0xE9;                                        // jmp rel32
    *(DWORD*)(p + 6) = A32(&WoW64_Thunk32To64) - (A32(p) + 10);
    __atomic_store_n(&st->thunkCount, idx + 1, __ATOMIC_RELEASE);
    Unlock(&st->lock);
    return A32(p);
}

/**
 *  이름을 프로그램이 끝날 때까지 남는 곳에 복사해 두기
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           name (const char*) - 이름
 *  반환   : const char* - 복사한 이름의 주소. 자리가 없으면 "?"
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetProcAddress() → wow_module_proc() → wow_get_import() → wow_keep_name()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_bind_imports() → wow_get_import() → wow_keep_name()
 *  호출하는 곳 : wow_get_import()
 *  호출하는 함수 : strlen(), memcpy()
 */
static const char* wow_keep_name(WOW64_STATE* st, const char* name)
{
    int len = (int)strlen(name) + 1;
    if (st->namesUsed + len > WOW64_NAMES_BYTES) return "?";
    char* p = st->names + st->namesUsed;
    memcpy(p, name, len);
    st->namesUsed += len;
    return p;
}

// Functions that old programs import by number
typedef struct { const char* dll; WORD ordinal; const char* name; } WOW64_ORDINAL;
static const WOW64_ORDINAL gs_vOrdinals[] = {
    { "dsound.dll", 1, "DirectSoundCreate" },  { "dsound.dll", 2, "DirectSoundEnumerateA" },
    { "comctl32.dll", 17, "InitCommonControls" }, { "oleaut32.dll", 8, "VariantInit" }, { "oleaut32.dll", 9, "VariantClear" },
    { "wsock32.dll", 10, "inet_addr" }, { "wsock32.dll", 11, "inet_ntoa" }, { "wsock32.dll", 12, "ioctlsocket" },
    { "ws2_32.dll", 10, "ioctlsocket" }, { "ws2_32.dll", 11, "inet_addr" }, { "ws2_32.dll", 12, "inet_ntoa" },
    { "ws", 1, "accept" }, { "ws", 2, "bind" }, { "ws", 3, "closesocket" }, { "ws", 4, "connect" },
    { "ws", 5, "getpeername" }, { "ws", 6, "getsockname" }, { "ws", 7, "getsockopt" }, { "ws", 8, "htonl" },
    { "ws", 9, "htons" }, { "ws", 13, "listen" }, { "ws", 14, "ntohl" }, { "ws", 15, "ntohs" },
    { "ws", 16, "recv" }, { "ws", 17, "recvfrom" }, { "ws", 18, "select" }, { "ws", 19, "send" },
    { "ws", 20, "sendto" }, { "ws", 21, "setsockopt" }, { "ws", 22, "shutdown" }, { "ws", 23, "socket" },
    { "ws", 51, "gethostbyaddr" }, { "ws", 52, "gethostbyname" }, { "ws", 53, "getprotobyname" },
    { "ws", 54, "getprotobynumber" }, { "ws", 55, "getservbyname" }, { "ws", 56, "getservbyport" },
    { "ws", 57, "gethostname" }, { "ws", 101, "WSAAsyncSelect" }, { "ws", 102, "WSAAsyncGetHostByAddr" },
    { "ws", 103, "WSAAsyncGetHostByName" }, { "ws", 108, "WSACancelAsyncRequest" },
    { "ws", 109, "WSASetBlockingHook" }, { "ws", 110, "WSAUnhookBlockingHook" }, { "ws", 111, "WSAGetLastError" },
    { "ws", 112, "WSASetLastError" }, { "ws", 113, "WSACancelBlockingCall" }, { "ws", 114, "WSAIsBlocking" },
    { "ws", 115, "WSAStartup" }, { "ws", 116, "WSACleanup" }, { "ws", 151, "__WSAFDIsSet" },
    { NULL, 0, NULL }
};

static const char* const gs_vBuiltinDlls[] = {
    "kernel32.dll", "user32.dll", "gdi32.dll", "advapi32.dll", "ddraw.dll", "dsound.dll", "winmm.dll",
    "shell32.dll", "ole32.dll", "oleaut32.dll", "version.dll", "comctl32.dll", "comdlg32.dll", "imm32.dll",
    "wsock32.dll", "ws2_32.dll", "dinput.dll", "dplayx.dll", "msvcrt.dll", "ntdll.dll", "msacm32.dll",
    "rasapi32.dll", "wininet.dll", "psapi.dll", "uxtheme.dll", NULL
};

/**
 *  커널이 대신하는 시스템 DLL인지 확인
 *
 *  입력   : name (const char*) - DLL 이름
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LoadLibraryA() → wow_load_library() → wow_is_builtin()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_bind_imports() → wow_is_builtin()
 *  호출하는 곳 : wow_bind_imports(), wow_load_library()
 *  호출하는 함수 : wow_stricmp()
 */
static BOOL wow_is_builtin(const char* name)
{
    int i;
    for (i = 0; gs_vBuiltinDlls[i]; i++)
        if (wow_stricmp(gs_vBuiltinDlls[i], name) == 0) return TRUE;
    return FALSE;
}

/**
 *  함수 이름이나 번호로 32비트 프로그램이 부를 주소 얻기
 *
 *  기능   : 번호는 gs_vOrdinals 표에서 이름으로 바꾸고, "_Sleep@4" 같은 꾸밈을 떼고, W 함수는 같은 일을 하는 이름으로 바꾼다. 이미 만든 짧은
 *           코드가 있으면 그것을 주고, 없으면 네 개의 표(gs_vWoW64ApiSigs, GuiSigs, ComSigs, WideSigs)에서 찾아 새로 만든다. 어디에도 없으면
 *           부르는 순간 이름을 알리고 끝나는 코드를 준다. 그래서 그 함수를 실제로 부르지 않는 프로그램은 그대로 돈다.
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           dll (const char*) - DLL 이름
 *           func (const char*) - 함수 이름. 번호로 찾을 때는 NULL
 *           ordinal (DWORD) - 함수 번호
 *           allowMissing (BOOL) - TRUE이면 없는 함수에도 "끝나는 코드"를 준다. FALSE이면 0을 준다(GetProcAddress)
 *  반환   : DWORD - 32비트 주소. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetProcAddress() → wow_module_proc() → wow_get_import()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_bind_imports() → wow_get_import()
 *  호출하는 곳 : wow_bind_imports(), wow_module_proc()
 *  호출하는 함수 : wow_stricmp(), strcmp(), sprintf(), strchr(), strcpy(), wow_same_function(), Win32_ResolveImport(), Win32_IsMissingImport(), wow_alloc_thunk(), DebugLog_Write(), wow_keep_name()
 */
DWORD wow_get_import(WOW64_STATE* st, const char* dll, const char* func, DWORD ordinal, BOOL allowMissing)
{
    char clean[128];
    int i, n = 0;
    if (!func)
    {
        BOOL ws = (wow_stricmp(dll, "wsock32.dll") == 0 || wow_stricmp(dll, "ws2_32.dll") == 0);
        for (i = 0; gs_vOrdinals[i].dll; i++)
            if (gs_vOrdinals[i].ordinal == ordinal &&
                (wow_stricmp(gs_vOrdinals[i].dll, dll) == 0 || (ws && strcmp(gs_vOrdinals[i].dll, "ws") == 0)))
            {
                func = gs_vOrdinals[i].name;
                break;
            }
        if (!func)
        {
            sprintf(clean, "%.60s#%d", dll, (int)ordinal);
            goto missing;
        }
    }

    // import libraries may keep the stdcall decoration: "_Sleep@4"
    BOOL decorated = strchr(func, '@') != NULL && func[0] != '?';
    const char* s = (func[0] == '_' && (decorated || (func[1] >= 'A' && func[1] <= 'Z'))) ? func + 1 : func;
    while (s[n] && (!decorated || s[n] != '@') && n < 127) { clean[n] = s[n]; n++; }
    clean[n] = '\0';
    if (strcmp(func, "__WSAFDIsSet") == 0) strcpy(clean, func);
    strcpy(clean, wow_same_function(clean));

    int count = __atomic_load_n(&st->thunkCount, __ATOMIC_ACQUIRE);
    for (i = 0; i < count; i++)
        if (st->thunks[i].name && !st->thunks[i].isMissing && strcmp(st->thunks[i].name, clean) == 0)
            return A32(st->thunkCodeBuf + (QWORD)i * WOW64_THUNK_SIZE);

    static const WOW64_SIG* const tables[] = { gs_vWoW64ApiSigs, gs_vWoW64GuiSigs, gs_vWoW64ComSigs, gs_vWoW64WideSigs };
    int t;
    for (t = 0; t < 4; t++)
    for (i = 0; tables[t][i].name; i++)
    {
        const WOW64_SIG* sig = &tables[t][i];
        if (strcmp(sig->name, clean) != 0) continue;
        void* fn64 = sig->custom ? NULL : Win32_ResolveImport(dll, clean);
        if (!sig->custom && Win32_IsMissingImport(fn64)) goto missing;
        DWORD addr = wow_alloc_thunk(st, sig->name, fn64, sig->custom, sig->argCount, sig->isCdecl);
        if (addr) st->thunks[(addr - A32(st->thunkCodeBuf)) / WOW64_THUNK_SIZE].signMask = sig->signMask;
        return addr;
    }

missing:
    if (st->missingLogged < 100)
    {
        st->missingLogged++;
        DebugLog_Write("WOW64", "NO_FUNCTION %s!%s", dll, clean);
    }
    if (!allowMissing) return 0;
    count = __atomic_load_n(&st->thunkCount, __ATOMIC_ACQUIRE);
    for (i = 0; i < count; i++)
        if (st->thunks[i].name && st->thunks[i].isMissing && strcmp(st->thunks[i].name, clean) == 0)
            return A32(st->thunkCodeBuf + (QWORD)i * WOW64_THUNK_SIZE);
    DWORD stub = wow_alloc_thunk(st, wow_keep_name(st, clean), NULL, NULL, 0, 0);
    if (stub) st->thunks[(stub - A32(st->thunkCodeBuf)) / WOW64_THUNK_SIZE].isMissing = TRUE;
    return stub;
}

// A line in the log every five seconds (after a minute: every minute): how much was read, and which function every
// thread called last (* = it has not returned). Shows where a game stands that shows nothing.
extern QWORD g_qwStreamAsked, g_qwStreamDisk;
extern DWORD g_dwStreamReads;
/**
 *  프로그램이 무엇을 하는 중인지 로그에 한 줄 남기기
 *
 *  기능   : 5초마다(1분이 지나면 1분마다, 모두 40줄까지) 읽은 양과 스레드마다 마지막에 부른 함수를 적는다. *가 붙으면 아직 돌아오지 않은
 *           호출이다. 화면에 아무것도 나오지 않는 게임이 어디에서 멈췄는지 알 수 있다.
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           now (DWORD) - 지금 시각(밀리초)
 *  반환   : 없음
 *  콜스택 : 상위 호출이 없는 함수에서만 쓰인다 (지금은 실행되지 않는다)
 *  호출하는 곳 : WoW64_DispatchAPI()
 *  호출하는 함수 : sprintf(), strlen(), DebugLog_Write()
 */
static void wow_note_run(WOW64_STATE* st, DWORD now)
{
    char line[240];
    int i, o = 0;
    DWORD was = st->runTick;
    if (st->runLines >= 40 || now - was < (now - st->runStart < 60000 ? 5000U : 60000U)) return;
    if (!__sync_bool_compare_and_swap(&st->runTick, was, now)) return;
    st->runLines++;
    line[0] = '\0';
    for (i = 0; i < 16 && o < (int)sizeof(line) - 60; i++)
    {
        // [비트] 비트 31 = "아직 돌아오지 않은 호출"이라는 표시. 나머지 31비트가 함수 번호 + 1이다
        DWORD c = st->runThread[i].call, k = (c & 0x7FFFFFFF) - 1;
        if (!st->runThread[i].tid || !c || k >= (DWORD)st->thunkCount) continue;
        sprintf(line + o, " %u:%.32s%s", st->runThread[i].tid, st->thunks[k].name ? st->thunks[k].name : "COM", (c >> 31) ? "*" : "");
        o += (int)strlen(line + o);
    }
    DebugLog_Write("WOW64", "RUN %us opened=%u read=%uMB disk=%uMB/%u%s", (now - st->runStart) / 1000, st->runOpens,
                   // [비트] 20비트를 밀어 바이트를 MB로 바꾼다
                   (DWORD)(g_qwStreamAsked >> 20), (DWORD)(g_qwStreamDisk >> 20), g_dwStreamReads, line);
    if (st->runFile[0]) DebugLog_Write("WOW64", "RUN last file %.95s", st->runFile);
}

/**
 *  이 스레드의 "마지막에 부른 함수"를 적을 자리 얻기
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *  반환   : DWORD* - 자리의 주소. 스레드가 16개를 넘으면 NULL
 *  콜스택 : 상위 호출이 없는 함수에서만 쓰인다 (지금은 실행되지 않는다)
 *  호출하는 곳 : WoW64_DispatchAPI()
 *  호출하는 함수 : wow_teb()
 */
static DWORD* wow_note_thread(WOW64_STATE* st)
{
    DWORD tid = wow_teb()[9];
    int i;
    for (i = 0; i < 16; i++)
    {
        if (st->runThread[i].tid == tid) return &st->runThread[i].call;
        if (!st->runThread[i].tid && __sync_bool_compare_and_swap(&st->runThread[i].tid, 0, tid)) return &st->runThread[i].call;
    }
    return NULL;
}

/**
 *  32비트 프로그램이 부른 Windows 함수를 실행하기
 *
 *  기능   : WoW64Trampoline.asm이 64비트로 바꾼 뒤 부른다. 처리기(custom)가 있으면 그것을, 아니면 인자를 64비트로 늘려 w32_… 함수를 바로
 *           부른다. 없는 함수이면 이름을 알리고 프로그램을 끝낸다.
 *  입력   : thunkIdx (DWORD) - 함수 번호(짧은 코드가 EAX에 넣은 값)
 *           a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 위 32비트는 스택에서 치울 바이트 수, 아래 32비트는 결과(EAX)
 *  콜스택 : 32비트 프로그램 → 짧은 코드(thunk) → WoW64_Thunk32To64(WoW64Trampoline.asm) → WoW64_DispatchAPI() → 처리기 또는 w32_… 함수
 *  호출하는 곳 : wow64_thunk_enter64
 *  호출하는 함수 : wow_state(), GetTickCount(), wow_note_thread(), wow_note_run(), sprintf(), wow_fatal()
 */
QWORD WoW64_DispatchAPI(DWORD thunkIdx, DWORD* a)
{
    WOW64_STATE* st = wow_state();
    if (thunkIdx >= (DWORD)st->thunkCount) return 0;
    WOW64_THUNK_ENTRY* e = &st->thunks[thunkIdx];
    QWORD ret = 0;
    DWORD now = (DWORD)GetTickCount();
    DWORD* note = wow_note_thread(st);
    if (!st->runStart) st->runStart = st->runTick = now ? now : 1;
    // [비트] 번호에 1을 더하고, 비트 31을 켜서 "호출 중"이라고 적는다
    if (note) *note = (thunkIdx + 1) | 0x80000000U;
    wow_note_run(st, now);
    if (e->custom)
        ret = e->custom(a);
    else if (e->fn64)
    {
        QWORD q[14];
        int i, n = e->isCdecl ? 8 : (int)e->argCount;
        for (i = 0; i < 14; i++)
            // [비트] signMask의 비트 i가 켜진 인자는 부호를 늘려 64비트로 만든다. -1 같은 핸들이 0xFFFFFFFF로 바뀌지 않게 하려는 것이다
            q[i] = (i >= n) ? 0 : ((e->signMask >> i) & 1) ? (QWORD)(long)(int)a[i] : (QWORD)a[i];
        WOW64_FN64 f = (WOW64_FN64)e->fn64;
        ret = f(q[0], q[1], q[2], q[3], q[4], q[5], q[6], q[7], q[8], q[9], q[10], q[11], q[12], q[13]);
    }
    else if (e->isMissing)
    {
        char text[160];
        sprintf(text, "Windows function not supported:\n%.100s", e->name);
        wow_fatal(text);
    }
    if (note) *note = thunkIdx + 1;
    DWORD popBytes = e->isCdecl ? 0U : ((DWORD)e->argCount * 4U);
    // [비트] 위 32비트 = 스택에서 치울 바이트 수(stdcall은 인자 수 × 4), 아래 32비트 = EAX에 넣을 결과
    return ((QWORD)popBytes << 32) | (ret & 0xFFFFFFFFULL);
}

// ============================================================================
// Modules: the exe, its DLLs and handles for the DLLs provided by the kernel
// ============================================================================
/**
 *  경로에서 파일 이름만 얻기
 *
 *  입력   : path (const char*) - 경로
 *  반환   : const char* - 파일 이름의 주소
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LoadLibraryA() → wow_load_library() → wow_basename()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_basename()
 *  호출하는 곳 : wow_module_name(), wow_load_library(), WoW64_LoadPE32()
 */
static const char* wow_basename(const char* path)
{
    const char* b = path;
    for (; *path; path++)
        if (*path == '/' || *path == '\\' || *path == ':') b = path + 1;
    return b;
}

/**
 *  모듈 이름의 모양을 하나로 맞추기 ("Storm" → "Storm.dll", 폴더는 뗀다)
 *
 *  입력   : path (const char*) - 이름이나 경로
 *           cap (int) - 결과 버퍼의 크기
 *  출력   : out (char*) - 결과
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetModuleHandleA() → wow_find_module() → wow_module_name()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_bind_imports() → wow_module_name()
 *  호출하는 곳 : wow_find_module(), wow_builtin_module(), wow_bind_imports(), wow_load_library()
 *  호출하는 함수 : wow_basename(), wow_copy(), strlen(), strchr(), strcpy()
 */
static void wow_module_name(const char* path, char* out, int cap)
{
    const char* b = wow_basename(path);
    wow_copy(out, b, cap - 5);
    int len = (int)strlen(out);
    if (!strchr(out, '.')) strcpy(out + len, ".dll");
    else if (len > 0 && out[len - 1] == '.') out[len - 1] = '\0';
}

/**
 *  모듈 핸들에서 모듈 찾기
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           h (DWORD) - 모듈 핸들. 0이면 프로그램 자신
 *  반환   : WOW64_MODULE* - 모듈. 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_FreeLibrary() → wow_module_from_handle()
 *  호출하는 곳 : h32_FreeLibrary(), h32_GetProcAddress(), h32_GetModuleFileNameA(), h32_GetModuleFileNameW(), h32_FindResourceA(), h32_LoadResource(), h32_LoadStringA(), dlg_template()
 */
WOW64_MODULE* wow_module_from_handle(WOW64_STATE* st, DWORD h)
{
    int i;
    if (h == 0) return &st->mods[0];
    for (i = 0; i < WOW64_MAX_MODULES; i++)
        // [비트] 모듈 핸들의 아래 2비트는 LoadLibraryEx가 표시로 쓰기도 하므로 지우고 비교한다
        if (st->mods[i].used && A32(st->mods[i].base) == (h & ~3U)) return &st->mods[i];
    return NULL;
}

/**
 *  이름으로 올라와 있는 모듈 찾기
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           name (const char*) - 모듈 이름
 *  반환   : WOW64_MODULE* - 모듈. 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetModuleHandleA() → wow_find_module()
 *  호출하는 곳 : wow_builtin_module(), wow_load_library(), h32_GetModuleHandleA(), ver_load()
 *  호출하는 함수 : wow_module_name(), wow_stricmp()
 */
WOW64_MODULE* wow_find_module(WOW64_STATE* st, const char* name)
{
    char nm[64];
    int i;
    wow_module_name(name, nm, sizeof(nm));
    for (i = 0; i < WOW64_MAX_MODULES; i++)
        if (st->mods[i].used && wow_stricmp(st->mods[i].name, nm) == 0) return &st->mods[i];
    return NULL;
}

/**
 *  모듈 목록에서 빈 자리 하나 잡기
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           name (const char*) - 모듈 이름
 *  반환   : WOW64_MODULE* - 모듈. 자리가 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LoadLibraryA() → wow_load_library() → wow_new_module()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_new_module()
 *  호출하는 곳 : wow_builtin_module(), wow_load_library(), WoW64_LoadPE32()
 *  호출하는 함수 : memset(), wow_copy()
 */
static WOW64_MODULE* wow_new_module(WOW64_STATE* st, const char* name)
{
    int i;
    for (i = 0; i < WOW64_MAX_MODULES; i++)
        if (!st->mods[i].used)
        {
            WOW64_MODULE* m = &st->mods[i];
            memset(m, 0, sizeof(*m));
            m->used = TRUE;
            m->refCount = 1;
            m->tlsIndex = -1;
            wow_copy(m->name, name, sizeof(m->name));
            return m;
        }
    return NULL;
}

/**
 *  커널이 대신하는 DLL의 핸들 만들기
 *
 *  기능   : 시스템 DLL의 머리말을 직접 읽는 프로그램이 있어서, 머리말만 있는 4KB짜리 가짜 이미지를 만들어 그 주소를 핸들로 쓴다.
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           name (const char*) - DLL 이름
 *  반환   : WOW64_MODULE* - 모듈. 메모리나 자리가 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LoadLibraryA() → wow_load_library() → wow_builtin_module()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_bind_imports() → wow_builtin_module()
 *  호출하는 곳 : wow_bind_imports(), wow_load_library()
 *  호출하는 함수 : wow_find_module(), wow_module_name(), wow_new_module(), AllocateMemory(), memset(), sprintf()
 */
static WOW64_MODULE* wow_builtin_module(WOW64_STATE* st, const char* name)
{
    WOW64_MODULE* m = wow_find_module(st, name);
    if (m) return m;
    char nm[64];
    wow_module_name(name, nm, sizeof(nm));
    m = wow_new_module(st, nm);
    if (!m) return NULL;
    m->builtin = TRUE;
    m->attached = TRUE;
    m->size = 4096;
    m->raw = AllocateMemory(8192);
    if (!m->raw) { m->used = FALSE; return NULL; }
    // [비트] 4KB 경계로 올린다(0xFFF를 더하고 아래 12비트를 지운다)
    m->base = (BYTE*)(((QWORD)m->raw + 0xFFF) & ~0xFFFULL);
    memset(m->base, 0, 4096);
    m->base[0] = 'M'; m->base[1] = 'Z';
    *(DWORD*)(m->base + 0x3C) = 0x40;
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(m->base + 0x40);
    nt->Signature = IMAGE_NT_SIGNATURE;
    nt->FileHeader.Machine = IMAGE_FILE_MACHINE_I386;
    nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR32_MAGIC;
    nt->OptionalHeader.ImageBase = A32(m->base);
    nt->OptionalHeader.SizeOfImage = 4096;
    sprintf(m->path, "C:/Windows/System32/%.60s", nm);
    return m;
}

/**
 *  이미지 안의 범위가 이미지를 벗어나지 않는지 확인
 *
 *  입력   : m (const WOW64_MODULE*) - 모듈(exe나 DLL)
 *           rva (QWORD) - 이미지 시작에서 떨어진 위치
 *           len (QWORD) - 크기
 *  반환   : BOOL - 범위 안이면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetProcAddress() → wow_module_proc() → wow_range_ok()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_map_image() → wow_range_ok()
 *  호출하는 곳 : wow_map_image(), wow_bind_imports(), wow_module_proc()
 */
static BOOL wow_range_ok(const WOW64_MODULE* m, QWORD rva, QWORD len)
{
    return (rva < m->size && rva + len <= m->size) ? TRUE : FALSE;
}

/**
 *  PE32 파일을 메모리에 올리기
 *
 *  기능   : 재배치 정보가 있으면 4GB 아래의 아무 곳에, 없으면 바라는 주소(0x00400000~0x007FFFFF)에 올린다. 섹션을 복사하고, 옮긴 만큼 주소들을
 *           고치고, 스레드별 저장소(.tls)의 위치를 기록한다.
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           m (WOW64_MODULE*) - 모듈. 주소, 크기, 시작 함수가 채워진다
 *           file (const BYTE*) - 파일 내용
 *           fileSize (QWORD) - 파일 크기(바이트)
 *  출력   : m (WOW64_MODULE*) - 모듈. 주소, 크기, 시작 함수가 채워진다
 *  반환   : BOOL - 성공하면 TRUE. 실패하면 까닭이 proc->loadError에 있다
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LoadLibraryA() → wow_load_library() → wow_map_image()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_map_image()
 *  호출하는 곳 : wow_load_library(), WoW64_LoadPE32()
 *  호출하는 함수 : sprintf(), strcpy(), AllocateMemory(), memset(), memcpy(), wow_range_ok(), DebugLog_Write()
 */
static BOOL wow_map_image(WOW64_STATE* st, WOW64_MODULE* m, const BYTE* file, QWORD fileSize)
{
    WIN32_PROCESS* proc = st->proc;
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)file;
    const IMAGE_NT_HEADERS32* nt = (const IMAGE_NT_HEADERS32*)(file + dos->e_lfanew);
    // [비트] 이미지 크기를 4KB의 배수로 올린다
    DWORD size = (nt->OptionalHeader.SizeOfImage + 0xFFFU) & ~0xFFFU;
    DWORD pref = nt->OptionalHeader.ImageBase;
    if (size == 0 || size > WOW64_MAX_IMAGE)
    {
        sprintf(proc->loadError, "%.40s: image size is not supported", m->name);
        return FALSE;
    }
    IMAGE_DATA_DIRECTORY rel = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    BOOL hasReloc = (nt->OptionalHeader.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_BASERELOC &&
                     rel.VirtualAddress && rel.Size) ? TRUE : FALSE;
    // [비트] 비트 13(DLL)만 켜지고 비트 0(재배치 정보를 지웠음)은 꺼진 파일 : 고칠 주소가 하나도 없는 DLL이므로 어디에 올려도 된다
    if (!hasReloc && (nt->FileHeader.Characteristics & 0x2001) == 0x2000)
    {
        rel.Size = 0;                       // a DLL without any address in it: every place is right
        hasReloc = TRUE;
    }
    if (!hasReloc)
    {
        if (pref < WOW64_FIXED_START || (QWORD)pref + size > WOW64_FIXED_END)
        {
            sprintf(proc->loadError, "%.40s cannot be moved from address 0x%X (size 0x%X)", m->name, pref, size);
            return FALSE;
        }
        if (st->usedFixed || __sync_lock_test_and_set(&gs_bFixedInUse, TRUE))
        {
            strcpy(proc->loadError, "Another 32-bit program with a fixed address is already running");
            return FALSE;
        }
        st->usedFixed = TRUE;
        m->base = (BYTE*)P32(pref);
    }
    else
    {
        m->raw = AllocateMemory((QWORD)size + 0x10000ULL);
        if (!m->raw || (QWORD)m->raw + size + 0x10000ULL > 0xFFFFFFFFULL)
        {
            sprintf(proc->loadError, "%.40s: not enough memory", m->name);
            return FALSE;
        }
        // [비트] Windows처럼 64KB 경계에 올린다(0xFFFF를 더하고 아래 16비트를 지운다)
        m->base = (BYTE*)(((QWORD)m->raw + 0xFFFFULL) & ~0xFFFFULL);
    }
    m->size = size;
    m->entryRva = nt->OptionalHeader.AddressOfEntryPoint;
    memset(m->base, 0, (int)size);

    DWORD hdr = nt->OptionalHeader.SizeOfHeaders;
    if (hdr > fileSize) hdr = (DWORD)fileSize;
    if (hdr > size) hdr = size;
    memcpy(m->base, file, (int)hdr);

    QWORD secOff = (QWORD)dos->e_lfanew + 4 + sizeof(IMAGE_FILE_HEADER) + nt->FileHeader.SizeOfOptionalHeader;
    const IMAGE_SECTION_HEADER* sec = (const IMAGE_SECTION_HEADER*)(file + secOff);
    WORD s;
    for (s = 0; s < nt->FileHeader.NumberOfSections; s++)
    {
        if (secOff + (QWORD)(s + 1) * sizeof(IMAGE_SECTION_HEADER) > fileSize) break;
        DWORD raw = sec[s].SizeOfRawData, off = sec[s].PointerToRawData, va = sec[s].VirtualAddress;
        if (raw == 0 || off >= fileSize || va >= size) continue;
        if ((QWORD)off + raw > fileSize) raw = (DWORD)(fileSize - off);
        if ((QWORD)va + raw > size) raw = size - va;
        memcpy(m->base + va, file + off, (int)raw);
    }

    DWORD delta = A32(m->base) - pref;
    if (delta != 0)
    {
        QWORD off = 0;
        while (off + sizeof(IMAGE_BASE_RELOCATION) <= rel.Size &&
               wow_range_ok(m, rel.VirtualAddress + off, sizeof(IMAGE_BASE_RELOCATION)))
        {
            IMAGE_BASE_RELOCATION* blk = (IMAGE_BASE_RELOCATION*)(m->base + rel.VirtualAddress + off);
            if (blk->SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION) ||
                !wow_range_ok(m, rel.VirtualAddress + off, blk->SizeOfBlock)) break;
            DWORD i, n = (blk->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(WORD);
            WORD* ent = (WORD*)(blk + 1);
            for (i = 0; i < n; i++)
            {
                // [비트] 재배치 항목 16비트 : 아래 12비트 = 4KB 쪽 안의 위치, 위 4비트 = 고치는 방법(3 = 32비트 주소 전체)
                QWORD rva = (QWORD)blk->VirtualAddress + (ent[i] & 0xFFF);
                if ((ent[i] >> 12) == IMAGE_REL_BASED_HIGHLOW && wow_range_ok(m, rva, 4))
                    *(DWORD*)(m->base + rva) += delta;
            }
            off += blk->SizeOfBlock;
        }
    }

    // static TLS (__declspec(thread))
    IMAGE_DATA_DIRECTORY tls = nt->OptionalHeader.DataDirectory[9];
    if (nt->OptionalHeader.NumberOfRvaAndSizes > 9 && tls.VirtualAddress && wow_range_ok(m, tls.VirtualAddress, 24) &&
        st->tlsStaticCount < WOW64_MAX_STATIC_TLS)
    {
        DWORD* t = (DWORD*)(m->base + tls.VirtualAddress);  // start, end, index address, callbacks, zero fill
        m->tlsIndex = st->tlsStaticCount++;
        m->tlsStart = t[0];
        m->tlsBytes = (t[1] > t[0] && t[1] - t[0] < WOW64_MAX_IMAGE) ? t[1] - t[0] : 0;
        m->tlsCallbacks = t[3];
        m->tlsZero = (t[4] < WOW64_MAX_IMAGE) ? t[4] : 0;
        if (t[2]) *(DWORD*)P32(t[2]) = (DWORD)m->tlsIndex;
    }
    DebugLog_Write("WOW64", "MAP %s base=0x%X size=0x%X entry=0x%X", m->name, A32(m->base), size, m->entryRva);
    return TRUE;
}

/**
 *  모듈이 가져오는 함수들의 주소를 이어 주기
 *
 *  기능   : DLL마다 커널이 대신하는 것이면 짧은 코드를, 파일이면 그 DLL을 올려(wow_load_library) 함수 주소를 가져오기 표(IAT)에 적는다.
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           m (WOW64_MODULE*) - 모듈(exe나 DLL)
 *  반환   : BOOL - 모두 이었으면 TRUE. 실패하면 까닭이 proc->loadError에 있다
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LoadLibraryA() → wow_load_library() → wow_bind_imports()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_bind_imports()
 *  호출하는 곳 : wow_load_library(), WoW64_LoadPE32()
 *  호출하는 함수 : wow_range_ok(), Win32_PEString(), wow_module_name(), wow_is_builtin(), wow_builtin_module(), wow_load_library(), sprintf(), wow_get_import(), wow_module_proc()
 */
static BOOL wow_bind_imports(WOW64_STATE* st, WOW64_MODULE* m)
{
    WIN32_PROCESS* proc = st->proc;
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(m->base + ((IMAGE_DOS_HEADER*)m->base)->e_lfanew);
    IMAGE_DATA_DIRECTORY imp = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!imp.VirtualAddress || nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_IMPORT) return TRUE;

    QWORD off;
    for (off = imp.VirtualAddress; wow_range_ok(m, off, sizeof(IMAGE_IMPORT_DESCRIPTOR)); off += sizeof(IMAGE_IMPORT_DESCRIPTOR))
    {
        IMAGE_IMPORT_DESCRIPTOR* d = (IMAGE_IMPORT_DESCRIPTOR*)(m->base + off);
        if (!d->Name || !d->FirstThunk) return TRUE;
        const char* dll = Win32_PEString(m->base, m->size, d->Name);
        if (!dll) break;
        char nm[64];
        wow_module_name(dll, nm, sizeof(nm));
        WOW64_MODULE* dep = NULL;
        BOOL builtin = wow_is_builtin(nm);
        if (builtin) wow_builtin_module(st, nm);
        else
        {
            dep = wow_load_library(st, nm);
            if (!dep)
            {
                if (!proc->loadError[0])
                    sprintf(proc->loadError, "%.40s needs the file %.40s, which was not found", m->name, nm);
                return FALSE;
            }
        }

        QWORD ilt = d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk, iat = d->FirstThunk;
        for (;; ilt += 4, iat += 4)
        {
            if (!wow_range_ok(m, ilt, 4) || !wow_range_ok(m, iat, 4)) goto invalid;
            DWORD v = *(DWORD*)(m->base + ilt);
            if (!v) break;
            const char* sym = NULL;
            // [비트] 가져오기 항목 : 맨 위 비트(비트 31)가 1이면 이름 대신 번호로 가져오며, 번호는 아래 16비트에 있다
            DWORD ord = v & 0xFFFF, addr;
            if (!(v & 0x80000000U))
            {
                sym = Win32_PEString(m->base, m->size, (QWORD)v + 2);
                if (!sym) goto invalid;
            }
            addr = builtin ? wow_get_import(st, nm, sym, ord, TRUE) : wow_module_proc(st, dep, sym, ord);
            if (!addr)
            {
                if (sym) sprintf(proc->loadError, "%.40s has no function %.60s", nm, sym);
                else sprintf(proc->loadError, "%.40s has no function #%d", nm, (int)ord);
                return FALSE;
            }
            *(DWORD*)(m->base + iat) = addr;
        }
    }
invalid:
    sprintf(proc->loadError, "%.40s: import table is invalid", m->name);
    return FALSE;
}

/**
 *  모듈에서 이름이나 번호로 함수 주소 찾기
 *
 *  기능   : 커널이 대신하는 모듈이면 짧은 코드를 준다. 파일로 올린 모듈이면 내보내기 표를 읽고, 다른 DLL로 넘긴 항목("OTHER.함수")은 그 DLL을
 *           올려 다시 찾는다.
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           m (WOW64_MODULE*) - 모듈(exe나 DLL)
 *           name (const char*) - 함수 이름. 번호로 찾을 때는 NULL
 *           ordinal (DWORD) - 함수 번호
 *  반환   : DWORD - 32비트 주소. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetProcAddress() → wow_module_proc()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_bind_imports() → wow_module_proc()
 *  호출하는 곳 : wow_bind_imports(), h32_GetProcAddress()
 *  호출하는 함수 : wow_get_import(), wow_range_ok(), Win32_PEString(), strcmp(), strchr(), memcpy(), wow_load_library(), atoi()
 */
DWORD wow_module_proc(WOW64_STATE* st, WOW64_MODULE* m, const char* name, DWORD ordinal)
{
    if (m->builtin) return wow_get_import(st, m->name, name, ordinal, FALSE);
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(m->base + ((IMAGE_DOS_HEADER*)m->base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[0];
    if (!wow_range_ok(m, dir.VirtualAddress, sizeof(WOW64_EXPORT_DIR)) || !dir.VirtualAddress) return 0;
    WOW64_EXPORT_DIR* ex = (WOW64_EXPORT_DIR*)(m->base + dir.VirtualAddress);
    if (!wow_range_ok(m, ex->AddressOfFunctions, (QWORD)ex->NumberOfFunctions * 4)) return 0;
    DWORD idx = ordinal - ex->Base;
    if (name)
    {
        if (!wow_range_ok(m, ex->AddressOfNames, (QWORD)ex->NumberOfNames * 4) ||
            !wow_range_ok(m, ex->AddressOfNameOrdinals, (QWORD)ex->NumberOfNames * 2)) return 0;
        DWORD i, *names = (DWORD*)(m->base + ex->AddressOfNames);
        idx = 0xFFFFFFFFU;
        for (i = 0; i < ex->NumberOfNames; i++)
        {
            const char* n = Win32_PEString(m->base, m->size, names[i]);
            if (n && strcmp(n, name) == 0) { idx = ((WORD*)(m->base + ex->AddressOfNameOrdinals))[i]; break; }
        }
    }
    if (idx >= ex->NumberOfFunctions) return 0;
    DWORD rva = ((DWORD*)(m->base + ex->AddressOfFunctions))[idx];
    if (!rva || rva >= m->size) return 0;
    if (rva >= dir.VirtualAddress && rva < dir.VirtualAddress + dir.Size)
    {
        // forwarded: "OTHER.Function" or "OTHER.#12"
        const char* fwd = Win32_PEString(m->base, m->size, rva);
        const char* dot = fwd ? strchr(fwd, '.') : NULL;
        char dll[64];
        if (!dot || dot - fwd >= 58) return 0;
        memcpy(dll, fwd, (int)(dot - fwd));
        dll[dot - fwd] = '\0';
        WOW64_MODULE* o = wow_load_library(st, dll);
        if (!o || o == m) return 0;
        return dot[1] == '#' ? wow_module_proc(st, o, NULL, (DWORD)atoi(dot + 2)) : wow_module_proc(st, o, dot + 1, 0);
    }
    return A32(m->base) + rva;
}

/**
 *  파일을 통째로 읽기(64MB까지)
 *
 *  입력   : path (const char*) - 파일 경로
 *  출력   : size (QWORD*) - 파일 크기
 *  반환   : BYTE* - 파일 내용. 실패하면 NULL. 다 쓰면 FreeMemory()로 돌려줘야 한다
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LoadLibraryA() → wow_load_library() → wow_read_file()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_bind_imports() → wow_load_library() → wow_read_file()
 *  호출하는 곳 : wow_read_system(), wow_load_library()
 *  호출하는 함수 : VFS_GetFileSize(), AllocateMemory(), VFS_ReadFile(), FreeMemory()
 */
static BYTE* wow_read_file(const char* path, QWORD* size)
{
    QWORD sz = VFS_GetFileSize(path), got = 0;
    if (sz < sizeof(IMAGE_DOS_HEADER) || sz > WOW64_MAX_IMAGE) return NULL;
    BYTE* buf = (BYTE*)AllocateMemory(sz + 16);
    if (!buf) return NULL;
    if (!VFS_ReadFile(path, buf, sz, &got) || got != sz) { FreeMemory(buf); return NULL; }
    *size = sz;
    return buf;
}

/**
 *  파일로 된 시스템 DLL 읽기 : 모든 드라이브의 WinApps/SysWOW64 폴더에서 찾는다(Direct3D 9, DirectInput 8 등)
 *
 *  입력   : nm (const char*) - DLL 이름
 *  출력   : path (char*) - 찾은 경로
 *           size (QWORD*) - 파일 크기
 *  반환   : BYTE* - 파일 내용. 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LoadLibraryA() → wow_load_library() → wow_read_system()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_bind_imports() → wow_load_library() → wow_read_system()
 *  호출하는 곳 : wow_load_library()
 *  호출하는 함수 : VFS_GetVolumeCount(), VFS_GetVolumeInfo(), sprintf(), wow_read_file()
 */
static BYTE* wow_read_system(const char* nm, char* path, QWORD* size)
{
    int i, n = VFS_GetVolumeCount();
    for (i = 0; i < n; i++)
    {
        VFS_VOLUME_INFO v;
        if (!VFS_GetVolumeInfo(i, &v)) continue;
        sprintf(path, "%c:/WinApps/SysWOW64/%.60s", v.letter, nm);
        BYTE* file = wow_read_file(path, size);
        if (file) return file;
    }
    return NULL;
}

/**
 *  DLL 올리기(이미 있으면 횟수만 늘린다)
 *
 *  기능   : 적힌 경로 → WinApps/SysWOW64 → 실행 파일이 있는 폴더 → 지금 폴더 차례로 찾는다. DllMain은 여기서 부르지 않고, 필요한 DLL이 먼저
 *           시작되도록 순서만 적어 둔다(wow_attach_modules가 부른다).
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           name (const char*) - DLL 이름이나 경로
 *  반환   : WOW64_MODULE* - 모듈. 못 찾았거나 실패하면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LoadLibraryA() → wow_load_library()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_bind_imports() → wow_load_library()
 *  호출하는 곳 : wow_bind_imports(), wow_module_proc(), h32_LoadLibraryA()
 *  호출하는 함수 : wow_find_module(), wow_module_name(), wow_is_builtin(), wow_builtin_module(), strchr(), wow_copy(), wow_basename(), strcpy(), strlen(), Win32_NormalizePath() 외 9개
 */
WOW64_MODULE* wow_load_library(WOW64_STATE* st, const char* name)
{
    char nm[64], path[512];
    WOW64_MODULE* m = wow_find_module(st, name);
    if (m) { m->refCount++; return m; }
    wow_module_name(name, nm, sizeof(nm));
    if (wow_is_builtin(nm)) return wow_builtin_module(st, nm);
    if (st->loadDepth >= 16) return NULL;

    BYTE* file = NULL;
    QWORD size = 0;
    if (strchr(name, '\\') || strchr(name, '/'))
    {
        char full[512];
        wow_copy(full, name, sizeof(full) - 5);
        if (!strchr(wow_basename(full), '.')) strcpy(full + strlen(full), ".dll");
        Win32_NormalizePath(full, path, sizeof(path));
        file = wow_read_file(path, &size);
    }
    if (!file) file = wow_read_system(nm, path, &size);
    if (!file)
    {
        sprintf(path, "%.440s%.60s", st->exeDir, nm);
        file = wow_read_file(path, &size);
    }
    if (!file)
    {
        Win32_NormalizePath(nm, path, sizeof(path));
        file = wow_read_file(path, &size);
    }
    if (!file)
    {
        DebugLog_Write("WOW64", "NO_DLL %s", nm);
        return NULL;
    }
    if (!WoW64_IsPE32File(file, size))
    {
        DebugLog_Write("WOW64", "NOT_PE32 %s", path);
        FreeMemory(file);
        return NULL;
    }
    m = wow_new_module(st, nm);
    if (!m) { FreeMemory(file); return NULL; }
    wow_copy(m->path, path, sizeof(m->path));
    st->loadDepth++;
    BOOL ok = wow_map_image(st, m, file, size);
    FreeMemory(file);
    ok = ok && wow_bind_imports(st, m);
    st->loadDepth--;
    if (!ok)
    {
        DebugLog_Write("WOW64", "DLL_FAIL %s: %s", nm, st->proc->loadError);
        if (m->raw) FreeMemory(m->raw);
        m->used = FALSE;
        return NULL;
    }
    if (st->attachCount < WOW64_MAX_MODULES) st->attachOrder[st->attachCount++] = (int)(m - st->mods);
    return m;
}

/**
 *  모듈의 TLS 콜백과 DllMain 부르기
 *
 *  기능   : 프로그램 자신이면 TLS 콜백만 부른다.
 *  입력   : m (WOW64_MODULE*) - 모듈(exe나 DLL)
 *           reason (DWORD) - DllMain에 알릴 까닭(1 시작, 2 스레드 시작, 3 스레드 끝, 0 끝)
 *  반환   : DWORD - DllMain이 돌려준 값. 부를 것이 없으면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_ExitThread() → wow_notify_modules() → wow_call_entry()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateThread() → (태스크) Win32_ChildThreadTrampoline() → WoW64_RunThread32() → wow_notify_modules() → wow_call_entry()
 *  호출하는 곳 : wow_attach_modules(), wow_notify_modules(), WoW64_RunEntry32()
 *  호출하는 함수 : WoW64_Call32, wow_state()
 */
static DWORD wow_call_entry(WOW64_MODULE* m, DWORD reason)
{
    DWORD args[3] = { A32(m->base), reason, 0 };
    if (m->tlsCallbacks)
    {
        DWORD* cb = (DWORD*)P32(m->tlsCallbacks);
        int i;
        for (i = 0; i < 32 && cb[i]; i++) WoW64_Call32(cb[i], 3, args);
    }
    if (m == wow_state()->mods || !m->entryRva) return 1;
    args[2] = (reason < 2) ? 1 : 0;
    return WoW64_Call32(A32(m->base) + m->entryRva, 3, args);
}

/**
 *  아직 시작하지 않은 DLL을 차례로 시작하기(DllMain에 1을 알린다)
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *  반환   : BOOL - 모두 성공했으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LoadLibraryA() → WoW64_AttachNew() → wow_attach_modules()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → (태스크) Win32_TaskTrampoline() → WoW64_RunEntry32() → wow_attach_modules()
 *  호출하는 곳 : WoW64_RunEntry32(), WoW64_AttachNew()
 *  호출하는 함수 : wow_call_entry(), DebugLog_Write()
 */
static BOOL wow_attach_modules(WOW64_STATE* st)
{
    int i;
    for (i = 0; i < st->attachCount; i++)
    {
        WOW64_MODULE* m = &st->mods[st->attachOrder[i]];
        if (!m->used || m->attached) continue;
        m->attached = TRUE;
        // [비트] DllMain은 1바이트 결과(AL)만 정해져 있을 수 있으므로 아래 8비트만 본다
        if (!(wow_call_entry(m, 1) & 0xFF))
        {
            DebugLog_Write("WOW64", "DllMain of %s returned FALSE", m->name);
            return FALSE;
        }
    }
    return TRUE;
}

/**
 *  모든 DLL에 스레드의 시작이나 끝 알리기
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           reason (DWORD) - DllMain에 알릴 까닭(1 시작, 2 스레드 시작, 3 스레드 끝, 0 끝)
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_ExitThread() → wow_notify_modules()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateThread() → (태스크) Win32_ChildThreadTrampoline() → WoW64_RunThread32() → wow_notify_modules()
 *  호출하는 곳 : WoW64_RunThread32(), h32_ExitThread()
 *  호출하는 함수 : wow_call_entry()
 */
void wow_notify_modules(WOW64_STATE* st, DWORD reason)
{
    int i;
    for (i = 0; i < st->attachCount; i++)
    {
        WOW64_MODULE* m = &st->mods[st->attachOrder[i]];
        if (m->used && m->attached && !m->builtin) wow_call_entry(m, reason);
    }
    if (st->mods[0].tlsCallbacks) wow_call_entry(&st->mods[0], reason);
}

/**
 *  DLL 내리기. 횟수만 줄이고 실제로 내리지는 않는다(다른 모듈이 그 안을 가리킬 수 있다)
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE) (받기만 하고 쓰지 않는다)
 *           m (WOW64_MODULE*) - 모듈(exe나 DLL)
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_FreeLibrary() → wow_free_library()
 *  호출하는 곳 : h32_FreeLibrary()
 */
void wow_free_library(WOW64_STATE* st, WOW64_MODULE* m)
{
    (void)st;
    if (m->refCount > 1) m->refCount--;                 // stays loaded: other modules may point into it
}

// ============================================================================
// Threads: every 32-bit thread has its own TEB, addressed by FS
// ============================================================================
/**
 *  이 스레드가 쓸 모듈의 스레드별 저장소 만들기
 *
 *  기능   : 처음 값을 복사하고 나머지는 0으로 채운 메모리를 만들어 TEB의 표에 적는다. 이미 있으면 그대로 둔다.
 *  입력   : teb (DWORD*) - 스레드 정보 블록(TEB)
 *           m (WOW64_MODULE*) - 모듈(exe나 DLL)
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LoadLibraryA() → WoW64_AttachNew() → wow_tls_for_module()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateThread() → (태스크) Win32_ChildThreadTrampoline() → WoW64_RunThread32() → wow_thread_begin() → wow_tls_for_module()
 *  호출하는 곳 : wow_thread_begin(), WoW64_AttachNew()
 *  호출하는 함수 : AllocateMemory(), memset(), memcpy()
 */
static void wow_tls_for_module(DWORD* teb, WOW64_MODULE* m)
{
    if (m->tlsIndex < 0 || teb[WOW64_TEB_TLSPTRS + m->tlsIndex]) return;
    DWORD total = m->tlsBytes + m->tlsZero;
    BYTE* mem = (BYTE*)AllocateMemory(total + 16);
    if (!mem) return;
    memset(mem, 0, (int)total + 16);
    if (m->tlsBytes) memcpy(mem, P32(m->tlsStart), (int)m->tlsBytes);
    teb[WOW64_TEB_TLSPTRS + m->tlsIndex] = A32(mem);
}

/**
 *  지금 태스크의 FS 레지스터가 TEB를 가리키게 하기
 *
 *  기능   : 태스크 정보에도 적어 두어, 태스크가 바뀌었다가 돌아올 때 다시 설정되게 한다.
 *  입력   : teb (QWORD) - TEB의 주소. 0이면 끈다
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateThread() → (태스크) Win32_ChildThreadTrampoline() → WoW64_RunThread32() → wow_set_task_fs()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_RedirectToCrashExit() → (콜백) Win32_CrashExitThunk() → Win32_CleanupProcess() → win32_free_process() → WoW64_LeaveThread() → wow_set_task_fs()
 *  호출하는 곳 : wow_thread_begin(), WoW64_RunThread32(), WoW64_RunEntry32(), WoW64_LeaveThread()
 *  호출하는 함수 : SetInterruptFlag(), GetRunningTask(), GetAPICID(), LoadCompat32FS()
 */
static void wow_set_task_fs(QWORD teb)
{
    BOOL prev = SetInterruptFlag(FALSE);
    TCB* task = GetRunningTask(GetAPICID());
    task->qwFSBase = teb;
    if (teb) LoadCompat32FS(teb);
    SetInterruptFlag(prev);
}

/**
 *  32비트 스레드의 정보 블록(TEB)을 만들고 FS와 FPU 준비하기
 *
 *  기능   : TEB의 배치(Windows와 같다) : +0 예외 처리기 목록, +4 스택 위쪽, +8 스택 아래쪽, +0x18 자기 주소, +0x20 프로그램 ID,
 *           +0x24 스레드 ID, +0x2C TLS 표, +0x30 PEB, +0xF50 WOW64_STATE(우리가 쓰는 자리). FPU는 Windows처럼 53비트 정밀도로 시작한다.
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *  반환   : void* - TEB. 메모리가 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateThread() → (태스크) Win32_ChildThreadTrampoline() → WoW64_RunThread32() → wow_thread_begin()
 *           또는 부트로더 → START → Main() → … → Win32_ExecutePE() → Win32_ExecutePEWithError() → (태스크) Win32_TaskTrampoline() → WoW64_RunEntry32() → wow_thread_begin()
 *  호출하는 곳 : WoW64_RunThread32(), WoW64_RunEntry32()
 *  호출하는 함수 : AllocateMemory(), memset(), SetInterruptFlag(), GetRunningTask(), GetAPICID(), wow_tls_for_module(), wow_set_task_fs()
 */
static void* wow_thread_begin(WOW64_STATE* st)
{
    BYTE* mem = (BYTE*)AllocateMemory(WOW64_TEB_SIZE);
    if (!mem) return NULL;
    memset(mem, 0, WOW64_TEB_SIZE);
    BOOL prev = SetInterruptFlag(FALSE);
    TCB* task = GetRunningTask(GetAPICID());
    SetInterruptFlag(prev);
    DWORD* teb = (DWORD*)mem;
    teb[0x00 / 4] = 0xFFFFFFFFU;                                            // no exception handler
    teb[0x04 / 4] = A32((QWORD)task->pvStackAddress + task->qwStackSize);
    teb[0x08 / 4] = A32(task->pvStackAddress);
    teb[0x18 / 4] = A32(teb);
    teb[0x20 / 4] = (DWORD)st->proc->qwTaskID;
    teb[0x24 / 4] = (DWORD)task->stLink.qwID;
    teb[0x2C / 4] = A32(&teb[WOW64_TEB_TLSPTRS]);
    teb[0x30 / 4] = A32(st->peb32);
    *(WOW64_STATE**)(mem + 0xF50) = st;
    int i;
    for (i = 0; i < WOW64_MAX_MODULES; i++)
        if (st->mods[i].used) wow_tls_for_module(teb, &st->mods[i]);
    wow_set_task_fs((QWORD)mem);
    // Windows starts programs with 53-bit precision for the FPU
    WORD cw = 0x027F;
    __asm__ volatile( "fninit; fldcw %0" : : "m"( cw ) );
    return mem;
}

/**
 *  TEB와 그 스레드의 저장소 돌려주기
 *
 *  입력   : mem (void*) - TEB(NULL 가능)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateThread() → WoW64_FreeThreadBlock() → wow_free_teb()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_RedirectToCrashExit() → (콜백) Win32_CrashExitThunk() → Win32_CleanupProcess() → win32_free_process() → WoW64_FreeThreadBlock() → wow_free_teb()
 *  호출하는 곳 : WoW64_FreeThreadBlock(), WoW64_RunThread32(), WoW64_RunEntry32()
 *  호출하는 함수 : FreeMemory()
 */
static void wow_free_teb(void* mem)
{
    DWORD* teb = (DWORD*)mem;
    int i;
    if (!teb) return;
    for (i = 0; i < WOW64_MAX_STATIC_TLS; i++)
        if (teb[WOW64_TEB_TLSPTRS + i]) FreeMemory(P32(teb[WOW64_TEB_TLSPTRS + i]));
    FreeMemory(teb);
}

/**
 *  wow_free_teb()를 다른 파일에서 쓰기 위한 함수
 *
 *  입력   : block (void*) - TEB
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateThread() → WoW64_FreeThreadBlock()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_RedirectToCrashExit() → (콜백) Win32_CrashExitThunk() → Win32_CleanupProcess() → win32_free_process() → WoW64_FreeThreadBlock()
 *  호출하는 곳 : win32_free_process(), w32_CreateThread()
 *  호출하는 함수 : wow_free_teb()
 */
void WoW64_FreeThreadBlock(void* block) { wow_free_teb(block); }

/**
 *  32비트 프로그램이 만든 스레드를 실행하기
 *
 *  기능   : TEB를 만들고, DLL들에 스레드 시작을 알리고, 스레드 함수를 부른 뒤 끝을 알리고 TEB를 돌려준다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *           entry (DWORD) - 스레드 함수의 32비트 주소
 *           param (DWORD) - 넘길 값
 *  출력   : tebBlock (void**) - 스레드가 도는 동안의 TEB. 끝나면 NULL
 *  반환   : DWORD - 스레드 함수가 돌려준 값
 *  콜스택 : 32비트 앱 → CreateThread → w32_CreateThread() → (새 태스크) Win32_ChildThreadTrampoline() → WoW64_RunThread32() → WoW64_Call32() → 앱의 스레드 함수
 *  호출하는 곳 : Win32_ChildThreadTrampoline()
 *  호출하는 함수 : wow_thread_begin(), wow_notify_modules(), WoW64_Call32, wow_set_task_fs(), wow_free_teb()
 */
DWORD WoW64_RunThread32(WIN32_PROCESS* pProc, DWORD entry, DWORD param, void** tebBlock)
{
    WOW64_STATE* st = (WOW64_STATE*)pProc->wow64State;
    *tebBlock = wow_thread_begin(st);
    if (!*tebBlock) return 0;
    wow_notify_modules(st, 2);                          // DLL_THREAD_ATTACH
    DWORD ret = WoW64_Call32(entry, 1, &param);
    wow_notify_modules(st, 3);                          // DLL_THREAD_DETACH
    wow_set_task_fs(0);
    void* teb = *tebBlock;
    *tebBlock = NULL;
    wow_free_teb(teb);
    return ret;
}

// ============================================================================
// Exceptions (structured exception handling of x86: a list of handlers at FS:[0])
// ============================================================================
// returns TRUE if the program wants to go on at the (possibly changed) context
/**
 *  예외를 프로그램의 처리기들에게 차례로 넘기기 (x86의 SEH : FS:[0]에서 시작하는 처리기 목록)
 *
 *  기능   : 가장 안쪽 처리기부터 WoW64_Call32()로 부른다. 0을 돌려주면 "고쳤으니 이어서 실행", 1이면 다음 처리기로 간다. 예외를 맡은 처리기는
 *           돌아오지 않고 스택을 풀어 자기 함수로 뛴다. 아무도 맡지 않으면 SetUnhandledExceptionFilter로 등록한 함수를 부른다.
 *  입력   : rec (WOW64_EXCEPTION32*) - 예외 정보(EXCEPTION_RECORD)
 *           ctx (DWORD*) - 예외가 났을 때의 레지스터(CONTEXT)
 *  출력   : ctx (DWORD*) - 예외가 났을 때의 레지스터(CONTEXT)
 *  반환   : BOOL - 이어서 실행하면 되면 TRUE, 아무도 맡지 않았으면 FALSE
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RaiseException() → wow_dispatch_exception()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → WoW64_HandleTrap() → (콜백) WoW64_TrapEntry() → wow_dispatch_exception()
 *  호출하는 곳 : h32_RaiseException(), WoW64_TrapEntry()
 *  호출하는 함수 : wow_teb(), WoW64_Call32, wow_state(), DebugLog_Write()
 */
static BOOL wow_dispatch_exception(WOW64_EXCEPTION32* rec, DWORD* ctx)
{
    DWORD* teb = wow_teb();
    DWORD cur = teb[0], disp = 0;
    int depth;
    for (depth = 0; depth < 256 && cur != 0xFFFFFFFFU; depth++)
    {
        // [비트] 예외 처리기 목록의 주소는 4의 배수이고 이 스레드의 스택 안이어야 한다. 아니면 목록이 깨진 것이다
        if ((cur & 3) || cur < teb[0x08 / 4] || cur >= teb[0x04 / 4]) break;     // must be on the stack
        DWORD* frame = (DWORD*)P32(cur);
        DWORD args[4] = { A32(rec), cur, A32(ctx), A32(&disp) };
        // A handler that takes the exception does not return: it unwinds and jumps into its function
        DWORD r = WoW64_Call32(frame[1], 4, args);
        // [비트] 비트 0(EXCEPTION_NONCONTINUABLE)이 켜진 예외는 이어서 실행할 수 없다
        if (r == 0) return (rec->flags & 1) ? FALSE : TRUE;
        cur = frame[0];
    }
    WOW64_STATE* st = wow_state();
    if (st->unhandledFilter)
    {
        DWORD ptrs[2] = { A32(rec), A32(ctx) }, arg = A32(ptrs);
        DWORD r = WoW64_Call32(st->unhandledFilter, 1, &arg);
        if (r == 0xFFFFFFFFU) return TRUE;
        if (r == 1)
        {
            DebugLog_Write("WOW64", "Exception 0x%X at 0x%X: the program's own handler ended it", rec->code, rec->address);
            W64("ExitProcess", rec->code);
        }
    }
    return FALSE;
}

/**
 *  주소가 어느 모듈의 어디인지 글로 만들기
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           addr (DWORD) - 주소
 *  출력   : out (char*) - "이름.dll+0x1234" 꼴. 모듈 밖이면 "0x주소"
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RaiseException() → wow_unhandled() → wow_describe()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → WoW64_HandleTrap() → (콜백) WoW64_TrapEntry() → wow_unhandled() → wow_describe()
 *  호출하는 곳 : wow_unhandled()
 *  호출하는 함수 : sprintf()
 */
static void wow_describe(WOW64_STATE* st, DWORD addr, char* out)
{
    int i;
    for (i = 0; i < WOW64_MAX_MODULES; i++)
    {
        WOW64_MODULE* m = &st->mods[i];
        if (m->used && addr >= A32(m->base) && addr - A32(m->base) < m->size)
        {
            sprintf(out, "%.40s+0x%X", m->name, addr - A32(m->base));
            return;
        }
    }
    sprintf(out, "0x%X", addr);
}

/**
 *  아무도 맡지 않은 예외를 로그에 남기고 프로그램 끝내기
 *
 *  기능   : 예외 번호, 위치, 레지스터, 스택에서 찾은 코드 주소 12개를 적는다. 돌아오지 않는다.
 *  입력   : rec (WOW64_EXCEPTION32*) - 예외 정보(EXCEPTION_RECORD)
 *           ctx (DWORD*) - 예외가 났을 때의 레지스터(CONTEXT)
 *  출력   : ctx (DWORD*) - 예외가 났을 때의 레지스터(CONTEXT)
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RaiseException() → wow_unhandled()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → WoW64_HandleTrap() → (콜백) WoW64_TrapEntry() → wow_unhandled()
 *  호출하는 곳 : h32_RaiseException(), h32_UnhandledExceptionFilter(), WoW64_TrapEntry()
 *  호출하는 함수 : wow_state(), wow_describe(), DebugLog_Write(), wow_teb(), sprintf(), wow_fatal()
 */
static void wow_unhandled(WOW64_EXCEPTION32* rec, DWORD* ctx)
{
    WOW64_STATE* st = wow_state();
    char where[80], text[256];
    int i, n = 0;
    wow_describe(st, rec->address, where);
    DebugLog_Write("WOW64", "UNHANDLED code=0x%X at %s info=0x%X,0x%X", rec->code, where, rec->info[0], rec->info[1]);
    DebugLog_Write("WOW64", "eax=%X ebx=%X ecx=%X edx=%X esi=%X edi=%X ebp=%X esp=%X", CTX(ctx, CTX_EAX), CTX(ctx, CTX_EBX),
                   CTX(ctx, CTX_ECX), CTX(ctx, CTX_EDX), CTX(ctx, CTX_ESI), CTX(ctx, CTX_EDI), CTX(ctx, CTX_EBP), CTX(ctx, CTX_ESP));
    DWORD* teb = wow_teb();
    // [비트] 스택 위치를 4의 배수로 내린다
    DWORD* sp = (DWORD*)P32(CTX(ctx, CTX_ESP) & ~3U);
    for (i = 0; i < 512 && n < 12 && A32(sp + i) >= teb[2] && A32(sp + i) < teb[1]; i++)
    {
        char w[80];
        wow_describe(st, sp[i], w);
        if (w[0] == '0' && w[1] == 'x') continue;       // not inside a module
        DebugLog_Write("WOW64", "  stack %s", w);
        n++;
    }
    sprintf(text, "Exception 0x%X\nat %.60s", rec->code, where);
    wow_fatal(text);
}

/**
 *  프로그램이 일으킨 예외 처리하기(C++의 throw도 이것을 쓴다)
 *
 *  기능   : 짧은 코드로 들어올 때 스택에 남은 레지스터 값(a[-5]~a[-1])으로 CONTEXT를 만들어 처리기들에게 넘긴다. 이어서 실행하라고 하면 그
 *           레지스터로 돌아간다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0(이어서 실행하면 여기로 돌아오지 않는다)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RaiseException()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : memset(), wow_dispatch_exception(), wow_unhandled(), WoW64_Resume32
 */
QWORD h32_RaiseException(DWORD* a)
{
    WOW64_EXCEPTION32 rec;
    DWORD ctx[CTX_SIZE / 4 + 1], i;
    memset(&rec, 0, sizeof(rec));
    memset(ctx, 0, sizeof(ctx));
    rec.code = a[0];
    // [비트] 비트 0(이어서 실행할 수 없음)만 받는다
    rec.flags = a[1] & 1;
    rec.address = a[-1];
    rec.count = a[3] ? (a[2] > 15 ? 15 : a[2]) : 0;
    for (i = 0; i < rec.count; i++) rec.info[i] = ((DWORD*)P32(a[3]))[i];
    ctx[0] = 0x10007;
    CTX(ctx, CTX_EDI) = a[-5]; CTX(ctx, CTX_ESI) = a[-4]; CTX(ctx, CTX_EBX) = a[-3]; CTX(ctx, CTX_EBP) = a[-2];
    CTX(ctx, CTX_EIP) = a[-1]; CTX(ctx, CTX_ESP) = A32(a + 4); CTX(ctx, CTX_EFL) = 0x202;
    if (!wow_dispatch_exception(&rec, ctx)) wow_unhandled(&rec, ctx);
    WoW64_Resume32(ctx);
    return 0;
}

/**
 *  처리하지 못한 예외를 커널에 넘기기. 로그에 남기고 프로그램을 끝낸다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 예외 정보가 없을 때만 1을 돌려준다
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_UnhandledExceptionFilter()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_unhandled()
 */
QWORD h32_UnhandledExceptionFilter(DWORD* a)
{
    DWORD* ptrs = (DWORD*)P32(a[0]);
    if (ptrs && ptrs[0] && ptrs[1]) wow_unhandled((WOW64_EXCEPTION32*)P32(ptrs[0]), (DWORD*)P32(ptrs[1]));
    return 1;
}

/**
 *  RtlUnwind(멈출 처리기, 돌아갈 주소, 예외 정보, 돌려줄 값) : 예외를 맡은 처리기까지 스택 풀기
 *
 *  기능   : 멈출 처리기를 만날 때까지 안쪽 처리기들에게 "스택을 푸는 중"이라고 알리고 목록에서 뺀다. C++의 소멸자가 이때 불린다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - a[3] (EAX에 들어갈 값)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RtlUnwind()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_teb(), memset(), WoW64_Call32
 */
QWORD h32_RtlUnwind(DWORD* a)
{
    WOW64_EXCEPTION32 own, *rec = (WOW64_EXCEPTION32*)P32(a[2]);
    DWORD ctx[CTX_SIZE / 4 + 1], disp = 0;
    DWORD* teb = wow_teb();
    int depth;
    memset(ctx, 0, sizeof(ctx));
    CTX(ctx, CTX_EBP) = a[-2]; CTX(ctx, CTX_EIP) = a[-1]; CTX(ctx, CTX_ESP) = A32(a + 4);
    if (!rec)
    {
        memset(&own, 0, sizeof(own));
        own.code = 0xC0000027U;                         // STATUS_UNWIND
        own.address = a[-1];
        rec = &own;
    }
    // [비트] 비트 1(EXCEPTION_UNWINDING) : 스택을 푸는 중. 멈출 곳이 없으면 비트 2(EXCEPTION_EXIT_UNWIND)도 켠다
    rec->flags |= a[0] ? 2 : 6;                         // unwinding, exit unwind
    for (depth = 0; depth < 256 && teb[0] != 0xFFFFFFFFU && teb[0] != a[0]; depth++)
    {
        DWORD cur = teb[0];
        // [비트] 4의 배수이고 이 스레드의 스택 안인지 확인한다
        if ((cur & 3) || cur < teb[0x08 / 4] || cur >= teb[0x04 / 4]) break;
        DWORD* frame = (DWORD*)P32(cur);
        DWORD next = frame[0];
        DWORD args[4] = { A32(rec), cur, A32(ctx), A32(&disp) };
        WoW64_Call32(frame[1], 4, args);
        teb[0] = next;
    }
    return a[3];
}

/**
 *  32비트 코드에서 난 CPU 예외를 Windows 예외로 바꿔 처리하기
 *
 *  기능   : 예외 핸들러가 끝나면 원래 코드 대신 이 함수가 그 스레드의 스택에서 실행된다. TEB에 적어 둔 레지스터로 CONTEXT를 만들고, 예외 번호를
 *           Windows의 번호로 바꾼 뒤(0으로 나누기 0xC0000094, 잘못된 주소 0xC0000005 등) 프로그램의 처리기들에게 넘긴다.
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : CPU 예외 → 예외 핸들러(ISR.asm) → CommonExceptionHandler → WoW64_HandleTrap()(돌아갈 주소를 바꿈) → IRETQ → WoW64_TrapEntry()
 *  호출하는 곳 : WoW64_HandleTrap()(주소를 넘김)
 *  호출하는 함수 : wow_teb(), memset(), wow_dispatch_exception(), wow_unhandled(), WoW64_Resume32
 */
static void WoW64_TrapEntry(void)
{
    DWORD* teb = wow_teb();
    DWORD* t = (DWORD*)((BYTE*)teb + WOW64_TEB_TRAP);
    WOW64_EXCEPTION32 rec;
    DWORD ctx[CTX_SIZE / 4 + 1];
    memset(&rec, 0, sizeof(rec));
    memset(ctx, 0, sizeof(ctx));
    ctx[0] = 0x10007;
    CTX(ctx, CTX_EAX) = t[0]; CTX(ctx, CTX_EBX) = t[1]; CTX(ctx, CTX_ECX) = t[2]; CTX(ctx, CTX_EDX) = t[3];
    CTX(ctx, CTX_ESI) = t[4]; CTX(ctx, CTX_EDI) = t[5]; CTX(ctx, CTX_EBP) = t[6]; CTX(ctx, CTX_ESP) = t[7];
    CTX(ctx, CTX_EIP) = t[8]; CTX(ctx, CTX_EFL) = t[9];
    CTX(ctx, 0xBC) = 0x23; CTX(ctx, 0xC8) = 0x2B;
    rec.address = t[8];
    switch (t[10])
    {
        case 0:  rec.code = 0xC0000094U; break;         // integer divide by zero
        case 1:  rec.code = 0x80000004U; break;
        case 3:  rec.code = 0x80000003U; rec.address--; CTX(ctx, CTX_EIP)--; break;
        case 4:  rec.code = 0xC0000095U; break;
        case 5:  rec.code = 0xC000008CU; break;
        case 6:  rec.code = 0xC000001DU; break;
        case 16: rec.code = 0xC0000090U; __asm__ volatile( "fnclex" ); break;
        default:
            rec.code = 0xC0000005U;                     // access violation
            rec.count = 2;
            // [비트] 페이지 폴트의 오류 코드 비트 1 = 쓰다가 난 것(1)인지 읽다가 난 것(0)인지
            rec.info[0] = (t[10] == 14 && (t[11] & 2)) ? 1 : 0;
            rec.info[1] = (t[10] == 14) ? t[12] : 0xFFFFFFFFU;
            break;
    }
    if (!wow_dispatch_exception(&rec, ctx)) wow_unhandled(&rec, ctx);
    WoW64_Resume32(ctx);
}

/**
 *  32비트 코드에서 난 예외이면 프로그램이 처리하도록 돌아갈 곳 바꾸기
 *
 *  기능   : 커널의 예외 핸들러가 부른다. 레지스터를 TEB에 적어 두고, 예외 프레임을 고쳐 핸들러가 끝나면 WoW64_TrapEntry()가 실행되게 한다.
 *           스택이 8KB도 남지 않았으면(스택 넘침) 넘기지 않는다.
 *  입력   : vector (int) - 예외 번호
 *           errorCode (QWORD) - CPU가 준 오류 코드
 *           r (const CRASH_REGS*) - 예외가 났을 때의 레지스터
 *           iretFrame (QWORD*) - 예외 프레임(RIP, CS, RFLAGS, RSP, SS)
 *  출력   : iretFrame (QWORD*) - 예외 프레임(RIP, CS, RFLAGS, RSP, SS)
 *  반환   : BOOL - 프로그램에 넘겼으면 TRUE, 커널이 처리해야 하면 FALSE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → WoW64_HandleTrap()
 *  호출하는 곳 : CommonExceptionHandler()
 *  호출하는 함수 : GetRunningTask(), GetAPICID(), WoW64_TrapEntry()(주소를 넘김)
 */
BOOL WoW64_HandleTrap(int vector, QWORD errorCode, const CRASH_REGS* r, QWORD* iretFrame)
{
    // [비트] CS가 0x28(32비트 코드)이고 RFLAGS 비트 9(IF, 인터럽트 허용)가 켜져 있을 때만 프로그램에 넘긴다
    if ((r->cs & 0xFFFF) != 0x28 || (r->rflags & 0x200) == 0) return FALSE;
    if (vector == 2 || vector == 8 || vector == 18) return FALSE;
    TCB* task = GetRunningTask(GetAPICID());
    if (!task || !task->qwFSBase) return FALSE;
    // [비트] 32비트 코드의 스택 위치는 아래 32비트만 뜻이 있다
    QWORD low = (QWORD)task->pvStackAddress, sp = r->rsp & 0xFFFFFFFFULL;
    if (sp < low + 8192 || sp > low + task->qwStackSize) return FALSE;       // no room: stack overflow
    DWORD* t = (DWORD*)(task->qwFSBase + WOW64_TEB_TRAP);
    t[0] = (DWORD)r->rax; t[1] = (DWORD)r->rbx; t[2] = (DWORD)r->rcx; t[3] = (DWORD)r->rdx;
    t[4] = (DWORD)r->rsi; t[5] = (DWORD)r->rdi; t[6] = (DWORD)r->rbp; t[7] = (DWORD)sp;
    t[8] = (DWORD)r->rip; t[9] = (DWORD)r->rflags;
    t[10] = (DWORD)vector; t[11] = (DWORD)errorCode; t[12] = (DWORD)r->cr2;
    iretFrame[0] = (QWORD)WoW64_TrapEntry;
    iretFrame[1] = 0x08;
    iretFrame[2] = 0x202;
    // [비트] 128바이트를 띄우고 16의 배수로 내린 뒤 8을 뺀다. 함수가 CALL로 불린 것과 같은 스택 모양이 된다
    iretFrame[3] = ((sp - 128) & ~15ULL) - 8;
    iretFrame[4] = 0x10;
    return TRUE;
}

/**
 *  까닭을 알리고 프로그램 끝내기. 돌아오지 않는다
 *
 *  입력   : what (const char*) - 까닭
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RaiseException() → wow_unhandled() → wow_fatal()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → WoW64_HandleTrap() → (콜백) WoW64_TrapEntry() → wow_unhandled() → wow_fatal()
 *  호출하는 곳 : WoW64_DispatchAPI(), wow_unhandled()
 *  호출하는 함수 : wow_state(), DebugLog_Write(), DebugLog_Flush(), sprintf(), Sleep()
 */
void wow_fatal(const char* what)
{
    WOW64_STATE* st = wow_state();
    char text[256];
    DebugLog_Write("WOW64", "STOP %s: %s", st->proc->exePath, what);
    DebugLog_Flush();
    sprintf(text, "%.40s stopped.\n%.150s\nDetails: %s", st->mods[0].name, what, DEBUGLOG_FILENAME);
    W64("MessageBoxA", 0, text, "Application Error", 0x10);
    W64("ExitProcess", 0xC0000005U);
    while (1) Sleep(100);
}

// ============================================================================
// Process
// ============================================================================
/**
 *  32비트 Windows 실행 파일인지 확인
 *
 *  입력   : pbFile (const BYTE*) - 파일 내용
 *           qwFileSize (QWORD) - 파일 크기
 *  반환   : BOOL - x86용 PE32이면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LoadLibraryA() → wow_load_library() → WoW64_IsPE32File()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_IsPE32File()
 *  호출하는 곳 : wow_load_library(), WoW64_LoadPE32(), Win32_ExecutePEWithError(), ver_load()
 */
BOOL WoW64_IsPE32File(const BYTE* pbFile, QWORD qwFileSize)
{
    if (!pbFile || qwFileSize < sizeof(IMAGE_DOS_HEADER) + sizeof(IMAGE_NT_HEADERS32))
        return FALSE;
    const IMAGE_DOS_HEADER* pDos = (const IMAGE_DOS_HEADER*)pbFile;
    if (pDos->e_magic != IMAGE_DOS_SIGNATURE) return FALSE;
    if (pDos->e_lfanew < 0 || (QWORD)pDos->e_lfanew + sizeof(IMAGE_NT_HEADERS32) > qwFileSize) return FALSE;
    const IMAGE_NT_HEADERS32* pNt = (const IMAGE_NT_HEADERS32*)(pbFile + pDos->e_lfanew);
    return (pNt->Signature == IMAGE_NT_SIGNATURE &&
            pNt->FileHeader.Machine == IMAGE_FILE_MACHINE_I386 &&
            pNt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC) ? TRUE : FALSE;
}

/**
 *  32비트 프로그램을 메모리에 올릴 준비를 모두 하기
 *
 *  기능   : WOW64_STATE와 짧은 코드 영역을 만들고, 이미지를 올리고, 함수 주소를 이은 뒤 PEB를 채운다. Windows XP(5.1.2600)로 보이게 한다.
 *           실행은 아직 하지 않는다. 실패하면 부른 쪽이 WoW64_CleanupProcess()로 치워야 한다.
 *  입력   : pbFile (const BYTE*) - 파일 내용
 *           qwFileSize (QWORD) - 파일 크기
 *           pProc (WIN32_PROCESS*) - 프로그램. 이미지 주소, 시작 함수, 스택 크기가 채워진다
 *           bSyncShell (BOOL) - 콘솔 셸에서 실행했는지
 *  출력   : pProc (WIN32_PROCESS*) - 프로그램. 이미지 주소, 시작 함수, 스택 크기가 채워진다
 *  반환   : BOOL - 성공하면 TRUE. 실패하면 까닭이 pProc->loadError에 있다
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] WinExecCmd() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32()
 *  호출하는 곳 : Win32_ExecutePEWithError()
 *  호출하는 함수 : WoW64_IsPE32File(), AllocateMemory(), memset(), InitializeMutex(), wow_copy(), wow_new_module(), wow_basename(), wow_api_init(), wow_gui_init(), wow_com_init() 외 6개
 */
BOOL WoW64_LoadPE32(const BYTE* pbFile, QWORD qwFileSize, WIN32_PROCESS* pProc, BOOL bSyncShell)
{
    if (!WoW64_IsPE32File(pbFile, qwFileSize) || !pProc)
        return FALSE;
    const IMAGE_NT_HEADERS32* nt = (const IMAGE_NT_HEADERS32*)(pbFile + ((const IMAGE_DOS_HEADER*)pbFile)->e_lfanew);

    WOW64_STATE* st = (WOW64_STATE*)AllocateMemory(sizeof(WOW64_STATE));
    if (!st) return FALSE;
    memset(st, 0, sizeof(WOW64_STATE));
    InitializeMutex(&st->lock);
    st->proc = pProc;
    InitializeMutex(&st->heapLock);
    pProc->wow64State = st;
    pProc->isPE32 = TRUE;
    st->peb32        = (BYTE*)AllocateMemory(4096);
    st->thunkCodeBuf = (BYTE*)AllocateMemory(WOW64_MAX_THUNKS * WOW64_THUNK_SIZE);
    st->names        = (char*)AllocateMemory(WOW64_NAMES_BYTES);
    if (!st->peb32 || !st->thunkCodeBuf || !st->names)
        return FALSE;                                   // the caller runs WoW64_CleanupProcess
    memset(st->peb32, 0, 4096);
    memset(st->thunkCodeBuf, 0xCC, WOW64_MAX_THUNKS * WOW64_THUNK_SIZE);

    int i, slash = -1;
    wow_copy(st->exeDir, pProc->exePath, sizeof(st->exeDir));
    for (i = 0; st->exeDir[i]; i++) if (st->exeDir[i] == '/' || st->exeDir[i] == '\\') slash = i;
    st->exeDir[slash + 1] = '\0';

    WOW64_MODULE* m = wow_new_module(st, wow_basename(pProc->exePath));
    wow_copy(m->path, pProc->exePath, sizeof(m->path));
    m->attached = TRUE;
    if (!wow_api_init(st) || !wow_gui_init(st) || !wow_com_init(st)) return FALSE;
    if (!wow_map_image(st, m, pbFile, qwFileSize) || !wow_bind_imports(st, m))
    {
        if (!pProc->loadError[0]) strcpy(pProc->loadError, "The 32-bit program could not be loaded");
        DebugLog_Write("WOW64", "LOAD_FAIL path=%s err=%s", pProc->exePath, pProc->loadError);
        DebugLog_Flush();
        return FALSE;
    }

    DWORD* peb = (DWORD*)st->peb32;
    peb[0x08 / 4] = A32(m->base);
    peb[0x18 / 4] = 0x60000001U;                        // process heap
    peb[0xA4 / 4] = 5; peb[0xA8 / 4] = 1;               // Windows XP
    peb[0xAC / 4] = 2600; peb[0xB0 / 4] = 2;

    pProc->imageBase   = m->base;
    pProc->rawAlloc    = NULL;                          // belongs to the module list
    pProc->imageSize   = m->size;
    pProc->entryPoint  = m->base + m->entryRva;
    pProc->subsystem   = nt->OptionalHeader.Subsystem;
    pProc->mainStack   = nt->OptionalHeader.SizeOfStackReserve;
    if (pProc->mainStack < 1024 * 1024) pProc->mainStack = 1024 * 1024;
    if (bSyncShell)
        printf("[WoW64] Loaded 32-bit PE32: %s @ 0x%X (Entry 0x%X, %d functions)\n",
               pProc->exePath, A32(m->base), A32(pProc->entryPoint), st->thunkCount);
    DebugLog_Write("WOW64", "LOAD_OK path=%s base=0x%X entry=0x%X thunks=%d fixed=%d",
                   pProc->exePath, A32(m->base), A32(pProc->entryPoint), st->thunkCount, st->usedFixed ? 1 : 0);
    return TRUE;
}

/**
 *  32비트 프로그램 실행하기
 *
 *  기능   : 주 스레드의 TEB를 만들고, DLL들을 시작하고, TLS 콜백을 부른 뒤 시작 함수를 부른다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *  반환   : DWORD - 프로그램의 종료 코드. DLL이 시작되지 않았으면 0xC0000142
 *  콜스택 : Win32_ExecutePEWithError() → (새 태스크) Win32_TaskTrampoline() → WoW64_RunEntry32() → WoW64_Call32() → 앱의 시작 함수
 *  호출하는 곳 : Win32_TaskTrampoline()
 *  호출하는 함수 : wow_thread_begin(), strlen(), wow_path_out(), sprintf(), wow_attach_modules(), wow_call_entry(), WoW64_Call32, wow_set_task_fs(), wow_free_teb()
 */
DWORD WoW64_RunEntry32(WIN32_PROCESS* pProc)
{
    WOW64_STATE* st = (WOW64_STATE*)pProc->wow64State;
    void* teb = pProc->mainTebBlock = st ? wow_thread_begin(st) : NULL;
    if (!teb) return 0;
    DWORD ret = 0xC0000142U;                            // DLL initialization failed
    char path[512];
    const char* args = pProc->cmdLine + strlen(pProc->exePath);
    wow_path_out(pProc->exePath, path, sizeof(path));
    sprintf(st->cmdLine32, "\"%.500s\"%.120s", path, (strlen(pProc->cmdLine) > strlen(pProc->exePath)) ? args : "");
    if (wow_attach_modules(st))
    {
        if (st->mods[0].tlsCallbacks) wow_call_entry(&st->mods[0], 1);
        DWORD a[4] = { A32(pProc->imageBase), 0, A32(st->cmdLine32), 1 };
        ret = WoW64_Call32(A32(pProc->entryPoint), 4, a);
    }
    else
        W64("MessageBoxA", 0, "A DLL of the program could not be started", st->mods[0].name, 0x10);
    wow_set_task_fs(0);
    pProc->mainTebBlock = NULL;
    wow_free_teb(teb);
    return ret;
}

/**
 *  프로그램을 끝내는 스레드가 자기 TEB를 더 쓰지 않게 하기(곧 돌려줄 메모리다)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Win32_CleanupProcess() → win32_free_process() → WoW64_LeaveThread()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_RedirectToCrashExit() → (콜백) Win32_CrashExitThunk() → Win32_CleanupProcess() → win32_free_process() → WoW64_LeaveThread()
 *  호출하는 곳 : win32_free_process()
 *  호출하는 함수 : wow_set_task_fs()
 */
void WoW64_LeaveThread(void) { wow_set_task_fs(0); }

/**
 *  실행 중에 올린 DLL을 바로 시작하기
 *
 *  입력   : 없음
 *  반환   : BOOL - DllMain이 모두 성공했으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LoadLibraryA() → WoW64_AttachNew()
 *  호출하는 곳 : h32_LoadLibraryA()
 *  호출하는 함수 : wow_state(), wow_tls_for_module(), wow_teb(), wow_attach_modules()
 */
BOOL WoW64_AttachNew(void)
{
    WOW64_STATE* st = wow_state();
    int i;
    for (i = 0; i < WOW64_MAX_MODULES; i++)
        if (st->mods[i].used) wow_tls_for_module(wow_teb(), &st->mods[i]);
    return wow_attach_modules(st);
}

/**
 *  32비트 창 프로시저 부르기
 *
 *  입력   : wndProc32 (DWORD) - 창 프로시저의 32비트 주소
 *           hwnd (W32_HWND) - 창 핸들
 *           msg (W32_UINT) - 창 메시지 번호
 *           wParam (W32_WPARAM) - 메시지의 첫 번째 값
 *           lParam (W32_LPARAM) - 메시지의 두 번째 값
 *  반환   : W32_LRESULT - 창 프로시저가 돌려준 값
 *  콜스택 : w32_DispatchMessageA() 또는 w32_SendMessageA() → invoke_wndproc() → WoW64_CallWndProc32() → WoW64_Call32() → 앱의 창 프로시저
 *  호출하는 곳 : invoke_wndproc()
 *  호출하는 함수 : WoW64_Call32
 */
W32_LRESULT WoW64_CallWndProc32(DWORD wndProc32, W32_HWND hwnd, W32_UINT msg, W32_WPARAM wParam, W32_LPARAM lParam)
{
    DWORD args[4] = { A32(hwnd), (DWORD)msg, (DWORD)wParam, (DWORD)lParam };
    return (W32_LRESULT)(int)WoW64_Call32(wndProc32, 4, args);
}

/**
 *  32비트 프로그램이 쓰던 것을 모두 돌려주기
 *
 *  기능   : DirectX, 힙과 핸들, 모듈, 짧은 코드, PEB를 차례로 돌려주고, 정해진 주소를 썼으면 다음 프로그램이 쓸 수 있게 한다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Win32_CleanupProcess() → win32_free_process() → WoW64_CleanupProcess()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_RedirectToCrashExit() → (콜백) Win32_CrashExitThunk() → Win32_CleanupProcess() → win32_free_process() → WoW64_CleanupProcess()
 *  호출하는 곳 : win32_free_process(), Win32_ExecutePEWithError()
 *  호출하는 함수 : wow_com_cleanup(), wow_api_cleanup(), FreeMemory()
 */
void WoW64_CleanupProcess(WIN32_PROCESS* pProc)
{
    if (!pProc || !pProc->wow64State) return;
    WOW64_STATE* st = (WOW64_STATE*)pProc->wow64State;
    int i;
    BOOL releaseFixed = st->usedFixed;
    wow_com_cleanup(st);
    wow_api_cleanup(st);
    for (i = 0; i < WOW64_MAX_MODULES; i++)
        if (st->mods[i].used && st->mods[i].raw) FreeMemory(st->mods[i].raw);
    if (st->peb32)        FreeMemory(st->peb32);
    if (st->thunkCodeBuf) FreeMemory(st->thunkCodeBuf);
    if (st->names)        FreeMemory(st->names);
    FreeMemory(st);
    pProc->wow64State = NULL;
    if (releaseFixed)
        __sync_lock_release(&gs_bFixedInUse);
}
