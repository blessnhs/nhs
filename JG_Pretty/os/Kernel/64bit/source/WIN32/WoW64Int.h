/**
 *  파일 : WIN32/WoW64Int.h
 *
 *  전체 기능 : WoW64의 여러 파일(WoW64.c, WoW64Api.c, WoW64Gui.c, WoW64Com.c, WoW64Wide.c)이 함께 쓰는 구조체와 선언
 *    WOW64_STATE는 32비트 프로그램 하나의 상태(가상 메모리, 핸들, 예외, 소리, DirectX 개체)를 담는다. H(이름) 꼴의 함수는 32비트
 *    프로그램이 부르는 함수의 처리기로, 32비트 스택에 있는 인자 배열의 주소 하나(DWORD* a)를 받고 EAX에 넣을 값을 돌려준다.
 *
 *  이 파일을 쓰는 곳 : WIN32/WoW64Api.c, WIN32/WoW64Gui.c, WIN32/WoW64.c, WIN32/WoW64Wide.c, WIN32/WoW64Com.c
 */
#ifndef __WIN32_WOW64INT_H__
#define __WIN32_WOW64INT_H__

// Shared by WoW64.c (loader, thunks, exceptions), WoW64Api.c (API functions) and WoW64Com.c (DirectX)

#include "WoW64.h"
#include "Win32API.h"
#include "Win32DirectX.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Synchronization.h"
#include "../Task.h"
#include "../MultiProcessor.h"
#include "../DebugLog.h"

#define WOW64_MAX_THUNKS     3072
#define WOW64_THUNK_SIZE     16
#define WOW64_MAX_MODULES    48
#define WOW64_MAX_STATIC_TLS 48
#define WOW64_TEB_SIZE       8192
#define WOW64_TEB_TLSSLOTS   ( 0xE10 / 4 )     // TlsSlots[64], as in Windows
#define WOW64_TEB_TLSEXTRA   ( 0x1100 / 4 )    // 64 more slots
#define WOW64_TEB_TLSPTRS    ( 0x1300 / 4 )    // array of ThreadLocalStoragePointer
#define WOW64_TEB_TRAP       0x1800            // registers of a hardware exception
#define WOW64_MAX_TLS        128
#define WOW64_HEAP_CLASSES   14

typedef QWORD (*WOW64_CUSTOM_HANDLER)(DWORD* args32);

typedef struct {
    void*                fn64;       // direct 64-bit WIN32_ABI target (if custom == NULL)
    WOW64_CUSTOM_HANDLER custom;     // struct-translating / COM32 wrapper handler
    const char*          name;       // NULL for COM methods
    BYTE                 argCount;
    BYTE                 isCdecl;
    BYTE                 isMissing;  // calling it ends the program with a message
    DWORD                signMask;   // arguments that must be sign-extended (handles)
} WOW64_THUNK_ENTRY;

typedef struct {
    BOOL  used;
    BOOL  builtin;                   // system DLL provided by the kernel
    BOOL  attached;
    int   refCount;
    char  name[64];
    char  path[512];
    BYTE* base;
    void* raw;
    DWORD size;
    DWORD entryRva;
    int   tlsIndex;                  // -1 if the module has no static TLS
    DWORD tlsStart, tlsBytes, tlsZero, tlsCallbacks;
} WOW64_MODULE;

typedef struct { void* raw; DWORD addr; DWORD size; } WOW64_VREGION;

typedef struct WOW64_REGVAL {
    struct WOW64_REGVAL* next;
    char  key[256];
    char  name[128];
    DWORD type, len;                 // type 0xFFFFFFFF: the key itself
    BYTE  data[4];
} WOW64_REGVAL;

typedef struct WOW64_STATE {
    WIN32_PROCESS*    proc;
    MUTEX             lock;
    BYTE*             peb32;
    BYTE*             thunkCodeBuf;  // executable 32-bit thunk code pool (< 4GB)
    volatile int      thunkCount;
    WOW64_THUNK_ENTRY thunks[WOW64_MAX_THUNKS];
    struct WOW64_GFX* gfx;           // WoW64Com.c
    struct WOW64_GUI* gui;           // WoW64Gui.c
    BOOL              usedFixed;
    WOW64_MODULE      mods[WOW64_MAX_MODULES];   // [0] is the exe
    int               attachOrder[WOW64_MAX_MODULES];
    int               attachCount;
    int               loadDepth;
    int               tlsStaticCount;
    BYTE              tlsUsed[WOW64_MAX_TLS];
    char              exeDir[512];
    char              cmdLine32[640];
    char              envA[256];
    DWORD             unhandledFilter;
    MUTEX             heapLock;
    DWORD             heapFree[WOW64_HEAP_CLASSES];   // free small blocks, linked through their first DWORD
    void*             heapChunks;    // memory of the small blocks
    void*             heapBig;       // large blocks
    WOW64_VREGION*    regions;
    int               regionCount, regionCap;
    WOW64_REGVAL*     reg;
    BOOL              regLoaded, regDirty;
    char              regOpen[64][256];
    BYTE              regUsed[64];
    int               missingLogged, fileFailLogged;
    char*             names;         // names of functions that are not in the table
    int               namesUsed;
    DWORD             nextTimerId;
    DWORD             mmTimers[16];  // thread handles of timeSetEvent
    BYTE              hostent32[512];
    // what the program is doing, for the log
    DWORD             runStart, runTick, runLines, runOpens;
    char              runFile[96];
    WORD              lostName[64][64];             // last texts WideCharToMultiByte could not keep (lost_add)
    DWORD             lostNext;
    struct { DWORD tid, call; } runThread[16];      // call: thunk number + 1, bit 31 = still inside
} WOW64_STATE;

#define WOW64_NAMES_BYTES  32768

typedef struct {
    const char*          name;
    BYTE                 argCount;
    BYTE                 isCdecl;
    WOW64_CUSTOM_HANDLER custom;
    DWORD                signMask;
} WOW64_SIG;

// Tables of API functions: WoW64Api.c, WoW64Gui.c, WoW64Com.c
extern const WOW64_SIG gs_vWoW64ApiSigs[], gs_vWoW64GuiSigs[], gs_vWoW64ComSigs[], gs_vWoW64WideSigs[];
const char* wow_same_function(const char* name);        // WoW64Wide.c

/**
 *  지금 도는 32비트 스레드의 정보 블록(TEB) 얻기
 *
 *  기능   : TEB는 자기 주소를 0x18 자리에 적어 두므로 FS:[0x18]을 읽으면 된다. FS는 커널 코드가 도는 동안에도 그대로 남아 있다.
 *  입력   : 없음
 *  반환   : DWORD* - TEB의 주소. DWORD 배열로 쓴다([0] 예외 처리기 목록, [1] 스택 위쪽, [2] 스택 아래쪽, [8] 프로그램 ID, [9] 스레드 ID)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_VirtualQuery() → wow_teb()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → WoW64_HandleTrap() → (콜백) WoW64_TrapEntry() → wow_teb()
 *  호출하는 곳 : wow_state(), wow_set_error(), wow_note_thread(), wow_dispatch_exception(), wow_unhandled(), h32_RtlUnwind(), WoW64_TrapEntry(), WoW64_AttachNew() 외 19곳
 */
static inline DWORD* wow_teb(void)
{
    DWORD t;
    __asm__ volatile( "movl %%fs:0x18, %0" : "=r"( t ) );
    return (DWORD*)(QWORD)t;
}
/**
 *  지금 도는 스레드가 속한 32비트 프로그램의 상태 얻기. TEB의 0xF50 자리에 적어 둔 주소를 읽는다
 *
 *  입력   : 없음
 *  반환   : WOW64_STATE* - 프로그램의 상태
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_HeapAlloc() → wow_state()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → WoW64_HandleTrap() → (콜백) WoW64_TrapEntry() → wow_dispatch_exception() → wow_state()
 *  호출하는 곳 : wow_proc(), WoW64_DispatchAPI(), wow_call_entry(), wow_dispatch_exception(), wow_unhandled(), wow_fatal(), WoW64_AttachNew(), h32_HeapAlloc() 외 56곳
 *  호출하는 함수 : wow_teb()
 */
static inline WOW64_STATE* wow_state(void) { return *(WOW64_STATE**)((BYTE*)wow_teb() + 0xF50); }
/**
 *  지금 도는 스레드가 속한 Windows 프로그램 얻기
 *
 *  입력   : 없음
 *  반환   : WIN32_PROCESS* - 프로그램(WIN32_PROCESS)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_OpenNamed() → wow_proc()
 *  호출하는 곳 : wow_set_error(), h32_printf(), h32_DuplicateHandle(), name_error(), h32_OpenNamed(), h32_GetCurrentDirectoryA(), h32_timer_thread(), winx() 외 30곳
 *  호출하는 함수 : wow_state()
 */
static inline WIN32_PROCESS* wow_proc(void) { return wow_state()->proc; }
/**
 *  마지막 오류 번호 정하기. 프로그램이 GetLastError로 읽는다
 *
 *  기능   : 스레드의 TEB(0x34 자리)와 프로그램의 상태에 함께 적는다. 64비트 함수들이 프로그램의 상태만 보기 때문이다.
 *  입력   : e (DWORD) - Windows 오류 번호(2 파일 없음, 5 권한 없음, 6 잘못된 핸들, 87 잘못된 인자 …)
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_HeapAlloc() → wow_set_error()
 *  호출하는 곳 : h32_HeapAlloc(), h32_LocalAlloc(), h32_VirtualAlloc(), h32_VirtualFree(), h32_TlsAlloc(), h32_TlsGetValue(), h32_TlsSetValue(), h32_TlsFree() 외 41곳
 *  호출하는 함수 : wow_teb(), wow_proc()
 */
static inline void wow_set_error(DWORD e) { wow_teb()[0x34 / 4] = e; wow_proc()->dwLastError = e; }

#define P32(x)   ((void*)(QWORD)(DWORD)(x))
#define A32(p)   ((DWORD)(QWORD)(p))

typedef QWORD (WIN32_ABI *WOW64_FN64)(QWORD, QWORD, QWORD, QWORD, QWORD, QWORD, QWORD,
                                      QWORD, QWORD, QWORD, QWORD, QWORD, QWORD, QWORD);
// Calls a function of the 64-bit implementation by name (looked up once)
#define W64X(name, a, b, c, d, e, f, g, h, i, j, k, l, m, n, ...) \
    ({ static WOW64_FN64 s_fn; if (!s_fn) s_fn = (WOW64_FN64)Win32_ResolveImport("kernel32.dll", name); \
       s_fn((QWORD)(a), (QWORD)(b), (QWORD)(c), (QWORD)(d), (QWORD)(e), (QWORD)(f), (QWORD)(g), \
            (QWORD)(h), (QWORD)(i), (QWORD)(j), (QWORD)(k), (QWORD)(l), (QWORD)(m), (QWORD)(n)); })
#define W64(name, ...)  W64X(name, ##__VA_ARGS__, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)

// WoW64.c
int           wow_stricmp(const char* a, const char* b);
DWORD         wow_alloc_thunk(WOW64_STATE* st, const char* name, void* fn64, WOW64_CUSTOM_HANDLER custom,
                              BYTE argCount, BYTE isCdecl);
DWORD         wow_get_import(WOW64_STATE* st, const char* dll, const char* func, DWORD ordinal, BOOL allowMissing);
WOW64_MODULE* wow_module_from_handle(WOW64_STATE* st, DWORD h);
WOW64_MODULE* wow_find_module(WOW64_STATE* st, const char* name);
WOW64_MODULE* wow_load_library(WOW64_STATE* st, const char* name);
void          wow_free_library(WOW64_STATE* st, WOW64_MODULE* m);
DWORD         wow_module_proc(WOW64_STATE* st, WOW64_MODULE* m, const char* name, DWORD ordinal);
void          wow_notify_modules(WOW64_STATE* st, DWORD reason);
void          wow_fatal(const char* what);
QWORD         h32_RaiseException(DWORD* a);
QWORD         h32_RtlUnwind(DWORD* a);
QWORD         h32_UnhandledExceptionFilter(DWORD* a);
void          wow_path_out(const char* in, char* out, int cap);       // "C:/dir/x" -> "C:\dir\x"

// WoW64Api.c
BOOL  wow_api_init(WOW64_STATE* st);
void  wow_api_cleanup(WOW64_STATE* st);
void* wow_heap_alloc(WOW64_STATE* st, QWORD size, BOOL zero);
BOOL  wow_heap_free(WOW64_STATE* st, void* p);
QWORD wow_heap_size(void* p);
int   wow_format(char* out, int cap, const char* fmt, const DWORD* args);
const BYTE* wow_find_resource(WOW64_MODULE* m, DWORD type, DWORD name, DWORD* size, DWORD** entry);

// WoW64Gui.c
BOOL  wow_gui_init(WOW64_STATE* st);
void  wow_activate_window(DWORD hwnd);              // makes it visible and sends WM_ACTIVATEAPP and so on, once

// WoW64Com.c: DirectDraw and DirectSound
BOOL  wow_com_init(WOW64_STATE* st);
void  wow_com_cleanup(WOW64_STATE* st);              // the pictures and sounds are no longer used after this
void  wow_com_expose(WOW64_STATE* st);               // draws the picture again
DWORD wow_thread_thunk(WOW64_STATE* st, WOW64_CUSTOM_HANDLER fn);     // 32-bit address of a thread function

#endif /* __WIN32_WOW64INT_H__ */
