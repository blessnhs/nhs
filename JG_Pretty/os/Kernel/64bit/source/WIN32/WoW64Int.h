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

// The TEB of the running 32-bit thread. FS stays valid while kernel code runs for it.
static inline DWORD* wow_teb(void)
{
    DWORD t;
    __asm__ volatile( "movl %%fs:0x18, %0" : "=r"( t ) );
    return (DWORD*)(QWORD)t;
}
static inline WOW64_STATE* wow_state(void) { return *(WOW64_STATE**)((BYTE*)wow_teb() + 0xF50); }
static inline WIN32_PROCESS* wow_proc(void) { return wow_state()->proc; }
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
