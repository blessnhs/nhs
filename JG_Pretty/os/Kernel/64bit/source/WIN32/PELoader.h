/**
 *  파일 : WIN32/PELoader.h
 *
 *  전체 기능 : Windows 프로그램 실행기의 자료 구조와 함수 선언
 *    WIN32_PROCESS 하나가 실행 중인 Windows 프로그램 하나다. 열린 파일, 창, 스레드, 동기화 개체, DLL, 콘솔 버퍼 등 그 프로그램이
 *    쓰는 것을 모두 이 구조체 안의 정해진 크기 배열에 담아, 프로그램이 끝날 때 빠짐없이 돌려줄 수 있게 한다.
 *    WIN32_MAX_… 값들이 프로그램마다 쓸 수 있는 최대 개수이고, WIN32_MAX_PROCS가 동시에 실행할 수 있는 프로그램 수다.
 */
#ifndef __WIN32_PELOADER_H__
#define __WIN32_PELOADER_H__

#include "../Types.h"
#include "../FS/vfs.h"
#include "../CrashDump.h"
#include "Win32Types.h"

#define WIN32_MAX_PROCS        8
#define WIN32_MAX_CLASSES      64
#define WIN32_MAX_WINDOWS      48
#define WIN32_MAX_CONTROLS     48
#define WIN32_MAX_GDIOBJS      96
#define WIN32_MAX_BITMAPS      24
#define WIN32_MAX_DCS          24
#define WIN32_MAX_FILES        64
#define WIN32_MAX_FINDS        16
#define WIN32_MAX_TIMERS       16
#define WIN32_MAX_TLS          128
#define WIN32_MAX_DLLS         48
#define WIN32_MAX_THREADS      192
#define WIN32_MAX_SYNCOBJS     512
#define WIN32_MAX_SOCKETS      2048
#define WIN32_JGRT_STACKSIZE   ( 512 * 1024 )     // jgrt.dll을 쓰는 프로그램의 스레드 스택
#define WIN32_MAX_MAPPINGS     16
#define WIN32_MAX_LB_ITEMS     32
#define WIN32_MAX_LB_TEXT      96      /* bytes of one line, UTF-8 */
#define WIN32_EDIT_MAX_BYTES   8192
#define WIN32_MSG_QUEUE_SIZE   128
#define WIN32_CON_LINES        28
#define WIN32_CON_COLS         76

typedef struct {
    BOOL        used;
    char        className[64];
    W32_WNDPROC lpfnWndProc;
    W32_HBRUSH  hbrBackground;
} WIN32_WNDCLASS_ENTRY;

typedef struct {
    BOOL        used;
    int         ctrlType;    // 1=BUTTON, 2=STATIC, 3=EDIT, 4=LISTBOX
    int         ctrlId;
    DWORD       style;
    int         x, y, w, h;
    char        text[128];   // used for BUTTON/STATIC/single-line EDIT
    char*       multiText;   // allocated 8KB buffer for ES_MULTILINE EDIT
    int         scrollLine;
    BOOL        pressed;
    BOOL        focused;
    BOOL        disabled;
    int         parentIdx;
    // ListBox items
    char        lbItems[WIN32_MAX_LB_ITEMS][WIN32_MAX_LB_TEXT];
    int         lbCount;
    int         lbSelected;
} WIN32_CONTROL;

typedef struct {
    BOOL        used;
    QWORD       jgWinId;
    W32_WNDPROC wndProc;
    char        title[128];
    int         x, y, w, h;
    int         clientW, clientH;
    BOOL        visible;
    BOOL        needsPaint;
    BOOL        isChild;
    int         ctrlIdx;     // if isChild, index into controls[]
    DWORD       bgColor;     // Win32 COLORREF
    QWORD       userData;    // GWLP_USERDATA
    DWORD       style;
} WIN32_WINDOW;

typedef struct {
    BOOL        used;
    int         objType;     // 1=BRUSH, 2=PEN, 3=BITMAP, 4=FONT
    DWORD       colorRef;    // 0x00BBGGRR
    int         penWidth;
    int         bitmapIdx;   // if objType == 3
} WIN32_GDIOBJ;

typedef struct {
    BOOL        used;
    int         w;
    int         h;
    DWORD*      pixels;      // 32-bit JG OS COLOR (0x00RRGGBB)
} WIN32_BITMAP;

typedef struct {
    BOOL        used;
    BOOL        isMemDC;
    int         winIdx;
    int         bitmapIdx;   // -1 if none selected
    int         penX, penY;
    DWORD       textColor;
    DWORD       bkColor;
    int         bkMode;
    DWORD       brushColor;
    DWORD       penColor;
    int         penWidth;
    BOOL        hasNullBrush;
    BOOL        hasNullPen;
} WIN32_DC;

typedef struct {
    BOOL        used;
    char        path[512];
    BYTE*       data;
    QWORD       size;
    QWORD       capacity;
    QWORD       pos;
    BOOL        writable;
    BOOL        dirty;
    BOOL        eof;
    BOOL        streaming;
    BYTE*       cacheBuf;
    DWORD       cacheCap;       // cacheBuf is divided into parts of 64 KB
    struct { QWORD off; DWORD len, use; } part[8];
    QWORD       cacheEnd;       // where the last read of the disk ended
    DWORD       cacheRun;       // how many reads went on from there
    DWORD       cacheUse;
    VFS_WRITER* update;     // JG_OpenUpdate: writes go straight into the file on the disk
} WIN32_FILE;

typedef struct {
    BOOL         used;
    char         pattern[128];
    VFS_DIRENTRY* entries;      // from VFS_ListDirAll, freed by FindClose or at the end of the process
    int          count;
    int          index;
} WIN32_FIND;

typedef struct {
    BOOL        used;
    W32_HWND    hwnd;
    QWORD       idEvent;
    DWORD       elapseMs;
    QWORD       lastTick;
} WIN32_TIMER;

typedef struct {
    BOOL        used;
    char        name[64];
    BYTE*       imageBase;
    void*       rawAlloc;
    DWORD       imageSize;
    DWORD       entryRva;    // DllMain (0이면 없음)
    int         initOrder;   // 0: DllMain을 부를 필요 없음, 1부터: 부를 순서 (의존하는 DLL이 먼저)
} WIN32_DLL_ENTRY;

typedef struct {
    BOOL           used;
    volatile BOOL  exited;
    volatile BOOL  suspended; // CREATE_SUSPENDED로 만들었고 아직 ResumeThread 전 (PE32)
    volatile BOOL  closed;    // 핸들을 닫았다. 끝난 뒤에 자리를 다시 써도 된다
    QWORD          qwTaskID;
    W32_THREADPROC entry;
    void*          param;
    DWORD          exitCode;
    void*          ownerProc;
    void*          tebBlock;
} WIN32_THREAD_ENTRY;

typedef struct {
    BOOL          used;
    int           kind;        // 1=Event, 2=Mutex, 3=Semaphore
    BOOL          manualReset;
    volatile int  signaled;    // Event: 0/1, Mutex: 1=free/0=locked, Sem: count
    int           maxCount;
    QWORD         ownerTaskID;
    char          name[64];
} WIN32_SYNC_OBJ;

typedef struct {
    BOOL        used;
    int         fileIdx;       // -1 for anonymous pagefile mapping
    BYTE*       viewPtr;
    QWORD       size;
    BOOL        ownedBuffer;
} WIN32_FILEMAP_ENTRY;

typedef struct {
    BOOL        used;
    QWORD       qwTaskID;
    char        exePath[256];
    char        loadError[128];
    char        curDir[512];
    char        cmdLine[1024];
    W32_WCHAR   cmdLineW[512];
    void*       imageBase;
    void*       rawAlloc;
    QWORD       imageSize;
    void*       entryPoint;
    WORD        subsystem;
    WORD        waveChannels, waveBits;
    DWORD       waveRate;
    void*       waveIn;             // open microphone (WaveIn.c)

    BOOL        guiConsoleMode;
    QWORD       conWinId;
    char        conBuf[WIN32_CON_LINES][WIN32_CON_COLS + 1];
    int         conCurRow;
    int         conCurCol;
    char        conTitle[96];

    volatile BOOL  bExited;
    volatile BOOL  bCleaning;        // a task is freeing the process
    DWORD          dwExitCode;
    DWORD          dwLastError;

    // Keyboard & mouse async state (indexed by Win32 VK code 0..255)
    BYTE        keyState[256];
    int         cursorX;
    int         cursorY;
    int         cursorShowCount;
    BOOL        cursorNone;      // SetCursor(NULL)
    // 32비트 게임이 바꾼 화면 해상도: 창 하나가 그 화면 노릇을 한다 (fsW가 0이면 사용 안 함)
    int         fsW, fsH, fsScale, fsBpp;
    W32_HWND    fsHwnd;
    int         fsSaveX, fsSaveY, fsSaveW, fsSaveH;
    int         fsLastX, fsLastY;
    W32_HWND    captureHwnd;
    W32_HWND    focusHwnd;
    W32_HWND    activeHwnd;

    // DirectX (DirectDraw / DirectSound / DirectInput) & WoW64 (PE32) state
    void*       dxState;
    BOOL        isPE32;
    void*       wow64State;

    // TLS slots & static PE .tls / TEB metadata
    BOOL        tlsUsed[WIN32_MAX_TLS];
    void*       tlsValues[WIN32_MAX_TLS];
    void*       flsValues[WIN32_MAX_TLS];
    void*       flsCallbacks[WIN32_MAX_TLS];
    BOOL        flsUsed[WIN32_MAX_TLS];
    QWORD       peTlsRawStart;
    QWORD       peTlsRawSize;
    QWORD       peTlsZeroSize;
    QWORD       peTlsCallbacksRva;
    void*       mainTebBlock;

    // jgrt.dll: 커널에 없는 C/C++ 런타임과 서버용 Win32 함수 (JG_Pretty/os/JGRT)
    BOOL        useJgrt;
    QWORD       mainStack;                     // 첫 스레드의 스택 크기 (exe 헤더의 SizeOfStackReserve)
    int         jgrtIndex;                     // dlls[] 번호 + 1
    int         dllInitCount;
    int         socks[WIN32_MAX_SOCKETS];      // 열어 둔 소켓. 끝날 때 남은 것을 닫는다
    void**      vmem;                          // VirtualAlloc 블록 (useJgrt일 때만 기록)
    int         vmemCount, vmemCap;
    char        conIn[256];                    // 콘솔 창에서 입력한 한 줄
    int         conInLen, conInPos;

    // Posted message queue
    W32_MSG     msgQueue[WIN32_MSG_QUEUE_SIZE];
    int         msgHead;
    int         msgTail;

    WIN32_WNDCLASS_ENTRY classes[WIN32_MAX_CLASSES];
    WIN32_WINDOW         windows[WIN32_MAX_WINDOWS];
    WIN32_CONTROL        controls[WIN32_MAX_CONTROLS];
    WIN32_GDIOBJ         gdiObjs[WIN32_MAX_GDIOBJS];
    WIN32_BITMAP         bitmaps[WIN32_MAX_BITMAPS];
    WIN32_DC             dcs[WIN32_MAX_DCS];
    WIN32_FILE           files[WIN32_MAX_FILES];
    WIN32_FIND           finds[WIN32_MAX_FINDS];
    WIN32_TIMER          timers[WIN32_MAX_TIMERS];
    WIN32_DLL_ENTRY      dlls[WIN32_MAX_DLLS];
    WIN32_THREAD_ENTRY   threads[WIN32_MAX_THREADS];
    WIN32_SYNC_OBJ       syncObjs[WIN32_MAX_SYNCOBJS];
    WIN32_FILEMAP_ENTRY  mappings[WIN32_MAX_MAPPINGS];
    struct WIN32_CAPTURE* capture;             // JG_RunCapture로 실행한 프로그램: 콘솔 창 대신 여기에 출력을 모은다
    char        usageSite[64];                 // 웹 브라우저가 보고 있는 사이트 (JG_SetUsageSite)
} WIN32_PROCESS;

void Win32_InitSubsystem(void);
const char* Win32_PEString(const BYTE* image, DWORD size, QWORD rva);
void Win32_SetImportError(WIN32_PROCESS* proc, const char* dll, const char* symbol, DWORD ordinal);
void* Win32_LookupPEExportOrdinal(BYTE* imageBase, DWORD imageSize, DWORD ordinal);
BOOL Win32_ExecutePEWithError(const char* path, const char* args, BOOL syncShell, char* error, int errorSize);

// 다른 프로그램을 실행하고 콘솔에 쓴 글과 끝난 결과를 받는다 (AI 비서의 빌드와 실행)
enum { RUNCAPTURE_FAILED, RUNCAPTURE_EXITED, RUNCAPTURE_WINDOW, RUNCAPTURE_TIMEOUT, RUNCAPTURE_CRASHED };
int  Win32_RunCapture(const char* path, const char* args, char* out, DWORD cap, DWORD waitMs, DWORD* exitCode);
BOOL Win32_ExecutePE(const char* szVfsPath, const char* szArgs, BOOL bSyncShell);
BOOL Win32_IsExeFileName(const char* szName);

// External PE64 DLL loader & export lookup
W32_HMODULE Win32_LoadExternalDLL(WIN32_PROCESS* pProc, const char* szDllName);
void        Win32_RunDllInits(WIN32_PROCESS* pProc);
BOOL        Win32_IsJgrtName(const char* dll);
void*       Win32_LookupJgrt(WIN32_PROCESS* pProc, const char* dll, const char* symbol, DWORD ordinal);
void*       Win32_LookupPEExport(BYTE* imageBase, DWORD imageSize, const char* szFuncName);

// Internal helpers
WIN32_PROCESS* Win32_GetCurrentProcess(void);
BOOL Win32_GetTaskApp(QWORD qwTaskID, char* pcExe, int iExeSize, char* pcSite, int iSiteSize);
void Win32_ConsoleWrite(WIN32_PROCESS* pProc, const char* data, DWORD len);
void Win32_ConsoleRedraw(WIN32_PROCESS* pProc);
void Win32_CleanupProcess(WIN32_PROCESS* pProc);
BOOL Win32_KillProcessOfTask(QWORD tid);
void Win32_PostQueueMsg(WIN32_PROCESS* pProc, const W32_MSG* msg);
BOOL Win32_PopQueueMsg(WIN32_PROCESS* pProc, W32_MSG* outMsg);
BOOL Win32_PeekQueueMsg(WIN32_PROCESS* pProc, W32_MSG* outMsg, BOOL bRemove);

// Lock-free diagnostic helpers (safe from ISR / exception / watchdog)
BOOL Win32_ResolveAddress(QWORD addr, char* out, int outCap);

// 앱 코드에서 난 예외이면 OS를 멈추지 않고 그 앱만 종료한다 (InterruptHandler.c에서 호출)
BOOL Win32_CanRecoverCrash(int vector, const CRASH_REGS* regs);
void Win32_RedirectToCrashExit(int vector, const CRASH_REGS* regs, QWORD* iretFrame, QWORD stackHigh);
// 창을 clientW x clientH 화면으로 쓴다. hwnd가 NULL이면 원래대로 되돌린다
void Win32_SetFullScreen(WIN32_PROCESS* pProc, W32_HWND hwnd, int w, int h);
void Win32_FormatActiveApps(char* out, int outCap);

#endif /* __WIN32_PELOADER_H__ */
