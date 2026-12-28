/**
 *  파일 : WIN32/PELoader.c
 *
 *  전체 기능 : 64비트 Windows 프로그램(PE32+ .exe)을 읽어 메모리에 올리고, 필요한 DLL과 함수 주소를 이은 뒤 태스크로 실행한다. 끝나면 쓰던 메모리, 파일, 창, 스레드를 모두 돌려준다
 *    실행 순서 :
 *      1. Win32_ExecutePEWithError() : 파일을 통째로 읽고 PE 형식인지 확인한다
 *      2. pe_map_and_bind() : 섹션을 제자리에 복사하고, 재배치와 함수 주소 연결을 한다
 *         (32비트 프로그램은 WoW64_LoadPE32()가 대신한다)
 *      3. CreateTaskWithStack() : Win32_TaskTrampoline()을 시작 함수로 하는 태스크를 만든다
 *      4. Win32_TaskTrampoline() : TEB 준비 → DllMain → TLS 콜백 → 프로그램의 시작 함수 호출
 *      5. Win32_CleanupProcess() : 모두 돌려준다
 *    함수 주소는 커널에 넣어 둔 함수(Win32API.c, Win32GUI.c, Win32DirectX.c)에서 먼저 찾고, 없으면
 *    jgrt.dll이나 실행 파일 옆의 DLL에서 찾는다.
 *    프로그램이 잘못된 주소를 건드려도 OS 전체가 멈추지 않도록, 예외를 "프로그램 하나 끝내기"로 바꾸는
 *    기능(Win32_CanRecoverCrash, Win32_RedirectToCrashExit)도 여기에 있다.
 *
 *  이 파일을 쓰는 곳 : WIN32/Win32API.c, WIN32/Win32GUI.c, WIN32/Win32DirectX.c, FileExplorer.c, DebugLog.c, WIN32/WoW64.c, ConsoleShell.c, InterruptHandler.c, CrashDump.c, DriverKernel.c 외 2곳
 */
#include "PELoader.h"
#include "Win32API.h"
#include "WoW64.h"
#include "WaveIn.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Console.h"
#include "../Window.h"
#include "../Graphics.h"
#include "../Font.h"
#include "../Task.h"
#include "../Synchronization.h"
#include "../MultiProcessor.h"
#include "../Keyboard.h"
#include "../FS/vfs.h"
#include "../DebugLog.h"
#include "../CrashDump.h"
#include "../AssemblyUtility.h"
#include "../Panel.h"
#include "../Notify.h"

static WIN32_PROCESS* gs_apWin32Procs[WIN32_MAX_PROCS];
static BOOL           gs_bWin32Inited = FALSE;
static MUTEX          gs_stWin32LaunchMutex;
static SPINLOCK       gs_stWin32ProcLock;
static WIN32_PROCESS* volatile gs_pPendingLaunch = NULL;
static MUTEX          gs_stWin32ConsoleMutex;

/**
 *  영문 대문자를 소문자로 바꾸기
 *
 *  입력   : c (int) - 글자 하나
 *  반환   : int - 대문자이면 소문자, 아니면 그대로
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetModuleHandleA() → Win32_IsJgrtName() → w32_tolower()
 *  호출하는 곳 : w32_stricmp(), Win32_IsJgrtName()
 */
static int w32_tolower(int c)
{
    if (c >= 'A' && c <= 'Z') return c + ('a' - 'A');
    return c;
}

/**
 *  대소문자를 가리지 않고 두 글자를 비교
 *
 *  입력   : a (const char*) - 첫 번째 글자
 *           b (const char*) - 두 번째 글자
 *  반환   : int - 같으면 0, a가 앞이면 음수, 뒤이면 양수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetModuleHandleA() → Win32_IsJgrtName() → w32_stricmp()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] WinExecCmd() → Win32_ExecutePE() → Win32_ExecutePEWithError() → pe_map_and_bind() → w32_stricmp()
 *  호출하는 곳 : Win32_IsExeFileName(), Win32_IsJgrtName(), Win32_LookupJgrt(), Win32_SetImportError(), pe_map_and_bind(), Win32_LoadExternalDLL()
 *  호출하는 함수 : w32_tolower()
 */
static int w32_stricmp(const char* a, const char* b)
{
    while (*a && *b)
    {
        int d = w32_tolower((unsigned char)*a) - w32_tolower((unsigned char)*b);
        if (d != 0) return d;
        a++; b++;
    }
    return w32_tolower((unsigned char)*a) - w32_tolower((unsigned char)*b);
}

/**
 *  Windows 실행 환경을 한 번만 준비
 *
 *  기능   : 프로그램 목록을 비우고 잠금을 만든다. 이미 준비됐으면 아무 일도 하지 않는다.
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → Win32_InitSubsystem()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] WinExecCmd() → Win32_ExecutePE() → Win32_ExecutePEWithError() → Win32_InitSubsystem()
 *  호출하는 곳 : Win32_ExecutePEWithError()
 *  호출하는 함수 : memset(), InitializeMutex(), InitializeSpinLock()
 */
void Win32_InitSubsystem(void)
{
    if (gs_bWin32Inited)
        return;
    memset(gs_apWin32Procs, 0, sizeof(gs_apWin32Procs));
    InitializeMutex(&gs_stWin32LaunchMutex);
    InitializeMutex(&gs_stWin32ConsoleMutex);
    InitializeSpinLock(&gs_stWin32ProcLock);
    gs_pPendingLaunch = NULL;
    gs_bWin32Inited = TRUE;
}

/**
 *  이름이 .exe로 끝나는지 확인
 *
 *  입력   : szName (const char*) - 파일 이름이나 경로
 *  반환   : BOOL - 끝이 .exe이면(대소문자 무관) TRUE
 *  콜스택 : 부트로더 → START → Main() → … → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_draw() → Win32_IsExeFileName()
 *  호출하는 곳 : fe_open_or_view_selected(), fe_draw()
 *  호출하는 함수 : strlen(), w32_stricmp()
 */
BOOL Win32_IsExeFileName(const char* szName)
{
    if (!szName) return FALSE;
    int len = (int)strlen(szName);
    if (len < 4) return FALSE;
    return (w32_stricmp(szName + len - 4, ".exe") == 0) ? TRUE : FALSE;
}

/**
 *  지금 실행 중인 태스크가 속한 Windows 프로그램 찾기
 *
 *  기능   : 지금 태스크의 ID를 얻어, 프로그램들의 주 태스크와 스레드 목록에서 같은 ID를 찾는다. 이 파일들의 거의 모든
 *           함수가 "누가 불렀는가"를 이 함수로 알아낸다.
 *  입력   : 없음
 *  반환   : WIN32_PROCESS* - 프로그램의 상태. 커널 태스크가 불렀으면 NULL
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_CanRecoverCrash() → Win32_GetCurrentProcess()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_WriteConsoleA() → Win32_GetCurrentProcess()
 *  호출하는 곳 : Win32_LoadExternalDLL(), win32_free_process(), Win32_KillProcessOfTask(), Win32_CanRecoverCrash(), Win32_CrashExitThunk(), Win32_NormalizePath(), w32_WriteConsoleA(), w32_ReadConsoleA() 외 151곳
 *  호출하는 함수 : LockForSpinLock(), GetRunningTask(), GetAPICID(), UnlockForSpinLock()
 */
WIN32_PROCESS* Win32_GetCurrentProcess(void)
{
    if (!gs_bWin32Inited) return NULL;
    // Keep CPU selection and process table lookup atomic so cleanup cannot UAF pProc.
    LockForSpinLock(&gs_stWin32ProcLock);
    TCB* pTask = GetRunningTask(GetAPICID());
    QWORD tid = pTask ? pTask->stLink.qwID : TASK_INVALIDID;
    if (tid == TASK_INVALIDID)
    {
        UnlockForSpinLock(&gs_stWin32ProcLock);
        return NULL;
    }
    int i, t;
    for (i = 0; i < WIN32_MAX_PROCS; i++)
    {
        WIN32_PROCESS* p = gs_apWin32Procs[i];
        if (!p || !p->used) continue;
        if (p->qwTaskID == tid)
        {
            UnlockForSpinLock(&gs_stWin32ProcLock);
            return p;
        }
        for (t = 0; t < WIN32_MAX_THREADS; t++)
        {
            if (p->threads[t].used && !p->threads[t].exited && p->threads[t].qwTaskID == tid)
            {
                UnlockForSpinLock(&gs_stWin32ProcLock);
                return p;
            }
        }
    }
    UnlockForSpinLock(&gs_stWin32ProcLock);
    return NULL;
}

/**
 *  태스크가 속한 Windows 프로그램의 실행 파일 이름 얻기 (앱별 사용 시간에 쓴다)
 *
 *  입력   : qwTaskID (QWORD) - 태스크 ID
 *           iExeSize (int) - pcExe의 크기
 *           iSiteSize (int) - pcSite의 크기
 *  출력   : pcExe (char*) - 폴더를 뺀 파일 이름
 *           pcSite (char*) - 웹 브라우저가 보고 있는 사이트, 없으면 빈 글자
 *  반환   : BOOL - Windows 프로그램이면 TRUE
 *  콜스택 : (태스크) ApplicationPanelGUITask() → PxTick() → AppUsage_Tick() → UsageIdentify() → Win32_GetTaskApp()
 *  호출하는 곳 : UsageIdentify()
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock()
 */
BOOL Win32_GetTaskApp(QWORD qwTaskID, char* pcExe, int iExeSize, char* pcSite, int iSiteSize)
{
    BOOL bFound = FALSE;
    if (!gs_bWin32Inited) return FALSE;
    LockForSpinLock(&gs_stWin32ProcLock);
    for (int i = 0; i < WIN32_MAX_PROCS && !bFound; i++)
    {
        WIN32_PROCESS* p = gs_apWin32Procs[i];
        if (!p || !p->used) continue;
        bFound = p->qwTaskID == qwTaskID;
        for (int t = 0; t < WIN32_MAX_THREADS && !bFound; t++)
            bFound = p->threads[t].used && !p->threads[t].exited && p->threads[t].qwTaskID == qwTaskID;
        if (!bFound) continue;
        const char* name = p->exePath;
        for (const char* q = p->exePath; *q; q++) if (*q == '/' || *q == '\\') name = q + 1;
        int n = 0;
        while (n < iExeSize - 1 && name[n]) { pcExe[n] = name[n]; n++; }
        pcExe[n] = '\0';
        n = 0;
        while (n < iSiteSize - 1 && n < (int)sizeof(p->usageSite) && p->usageSite[n]) { pcSite[n] = p->usageSite[n]; n++; }
        pcSite[n] = '\0';
    }
    UnlockForSpinLock(&gs_stWin32ProcLock);
    return bFound;
}

/**
 *  프로그램의 메시지 큐 끝에 메시지 하나 넣기
 *
 *  기능   : 큐가 가득 차 있으면 새 메시지를 버린다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *           msg (const W32_MSG*) - 넣을 메시지
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_PostMessageA() → Win32_PostQueueMsg()
 *  호출하는 곳 : w32_PostQuitMessage(), w32_PostMessageA(), w32_poll_jg_events()
 */
void Win32_PostQueueMsg(WIN32_PROCESS* pProc, const W32_MSG* msg)
{
    if (!pProc || !msg) return;
    int nextTail = (pProc->msgTail + 1) % WIN32_MSG_QUEUE_SIZE;
    if (nextTail == pProc->msgHead)
        return;
    pProc->msgQueue[pProc->msgTail] = *msg;
    pProc->msgTail = nextTail;
}

/**
 *  메시지 큐의 맨 앞 메시지 읽기
 *
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *           bRemove (BOOL) - TRUE이면 큐에서 꺼내고, FALSE이면 남겨 둔다
 *  출력   : outMsg (W32_MSG*) - 읽은 메시지
 *  반환   : BOOL - 메시지가 있었으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetMessageA() → w32_poll_jg_events() → Win32_PeekQueueMsg()
 *  호출하는 곳 : Win32_PopQueueMsg(), w32_poll_jg_events()
 */
BOOL Win32_PeekQueueMsg(WIN32_PROCESS* pProc, W32_MSG* outMsg, BOOL bRemove)
{
    if (!pProc || !outMsg) return FALSE;
    if (pProc->msgHead == pProc->msgTail)
        return FALSE;
    *outMsg = pProc->msgQueue[pProc->msgHead];
    if (bRemove)
        pProc->msgHead = (pProc->msgHead + 1) % WIN32_MSG_QUEUE_SIZE;
    return TRUE;
}

/**
 *  메시지 큐의 맨 앞 메시지를 꺼내기
 *
 *  기능   : Win32_PeekQueueMsg(…, TRUE)와 같다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *  출력   : outMsg (W32_MSG*) - 꺼낸 메시지
 *  반환   : BOOL - 메시지가 있었으면 TRUE
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : Win32_PeekQueueMsg()
 */
BOOL Win32_PopQueueMsg(WIN32_PROCESS* pProc, W32_MSG* outMsg)
{
    return Win32_PeekQueueMsg(pProc, outMsg, TRUE);
}

// ============================================================================
// PE64 Export Directory Lookup (for external .dll loading)
// ============================================================================
/**
 *  이미지 안의 위치와 크기가 이미지 범위를 벗어나지 않는지 확인
 *
 *  기능   : 깨진 실행 파일이 이미지 밖의 메모리를 읽게 만들지 못하도록, 표를 읽기 전에 항상 확인한다.
 *  입력   : rva (DWORD) - 이미지 시작에서 떨어진 위치
 *           bytes (QWORD) - 필요한 크기(바이트)
 *           imageSize (DWORD) - 이미지의 크기(바이트)
 *  반환   : BOOL - 범위 안이면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetProcAddress() → Win32_LookupJgrt() → pe_rva_range()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] WinExecCmd() → Win32_ExecutePE() → Win32_ExecutePEWithError() → pe_map_and_bind() → pe_rva_range()
 *  호출하는 곳 : pe_get_export_directory(), pe_export_at_index(), Win32_LookupPEExport(), Win32_LookupJgrt(), pe_map_and_bind()
 */
static BOOL pe_rva_range(DWORD rva, QWORD bytes, DWORD imageSize)
{
    return (QWORD)rva <= imageSize && bytes <= (QWORD)imageSize - rva;
}

/**
 *  이미지의 내보내기 표(Export Directory) 찾기
 *
 *  입력   : imageBase (BYTE*) - 메모리에 올린 이미지의 시작 주소
 *           imageSize (DWORD) - 이미지의 크기(바이트)
 *  반환   : IMAGE_EXPORT_DIRECTORY* - 표의 주소. 없거나 범위를 벗어나면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetProcAddress() → Win32_LookupJgrt() → pe_get_export_directory()
 *  호출하는 곳 : Win32_LookupPEExportOrdinal(), Win32_LookupPEExport(), Win32_LookupJgrt()
 *  호출하는 함수 : pe_rva_range()
 */
static IMAGE_EXPORT_DIRECTORY* pe_get_export_directory(BYTE* imageBase, DWORD imageSize)
{
    if (!imageBase || imageSize < sizeof(IMAGE_DOS_HEADER)) return NULL;
    IMAGE_DOS_HEADER* dos = (IMAGE_DOS_HEADER*)imageBase;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 ||
        !pe_rva_range((DWORD)dos->e_lfanew, sizeof(IMAGE_NT_HEADERS64), imageSize))
        return NULL;

    IMAGE_NT_HEADERS64* nt = (IMAGE_NT_HEADERS64*)(imageBase + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
        return NULL;

    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dir.VirtualAddress || dir.Size < sizeof(IMAGE_EXPORT_DIRECTORY) ||
        !pe_rva_range(dir.VirtualAddress, sizeof(IMAGE_EXPORT_DIRECTORY), imageSize))
        return NULL;
    return (IMAGE_EXPORT_DIRECTORY*)(imageBase + dir.VirtualAddress);
}

/**
 *  내보내기 표의 index번째 함수 주소 얻기
 *
 *  입력   : imageBase (BYTE*) - 메모리에 올린 이미지의 시작 주소
 *           imageSize (DWORD) - 이미지의 크기(바이트)
 *           exp (IMAGE_EXPORT_DIRECTORY*) - 내보내기 표
 *           index (DWORD) - 함수 주소 배열에서의 순서(0부터)
 *  반환   : void* - 함수 주소. 범위를 벗어났거나 다른 DLL로 넘기는 항목(forwarder)이면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetProcAddress() → Win32_LookupJgrt() → pe_export_at_index()
 *  호출하는 곳 : Win32_LookupPEExportOrdinal(), Win32_LookupPEExport(), Win32_LookupJgrt()
 *  호출하는 함수 : pe_rva_range()
 */
static void* pe_export_at_index(BYTE* imageBase, DWORD imageSize,
                                IMAGE_EXPORT_DIRECTORY* exp, DWORD index)
{
    if (!exp || index >= exp->NumberOfFunctions ||
        !pe_rva_range(exp->AddressOfFunctions,
                      (QWORD)exp->NumberOfFunctions * sizeof(DWORD), imageSize))
        return NULL;

    DWORD rva = ((DWORD*)(imageBase + exp->AddressOfFunctions))[index];
    if (!rva || !pe_rva_range(rva, 1, imageSize)) return NULL;

    // Forwarded exports need API-set/module forwarding support, not a raw RVA.
    IMAGE_DOS_HEADER* dos = (IMAGE_DOS_HEADER*)imageBase;
    IMAGE_NT_HEADERS64* nt = (IMAGE_NT_HEADERS64*)(imageBase + dos->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if ((QWORD)rva >= dir.VirtualAddress &&
        (QWORD)rva < (QWORD)dir.VirtualAddress + dir.Size)
        return NULL;
    return imageBase + rva;
}

/**
 *  DLL에서 번호로 함수 주소 찾기
 *
 *  입력   : imageBase (BYTE*) - 메모리에 올린 이미지의 시작 주소
 *           imageSize (DWORD) - 이미지의 크기(바이트)
 *           ordinal (DWORD) - 이름 대신 쓰는 함수 번호
 *  반환   : void* - 함수 주소. 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetProcAddress() → Win32_LookupPEExportOrdinal()
 *  호출하는 곳 : pe_map_and_bind(), w32_GetProcAddress()
 *  호출하는 함수 : pe_get_export_directory(), pe_export_at_index()
 */
void* Win32_LookupPEExportOrdinal(BYTE* imageBase, DWORD imageSize, DWORD ordinal)
{
    IMAGE_EXPORT_DIRECTORY* exp = pe_get_export_directory(imageBase, imageSize);
    if (!exp || ordinal < exp->Base) return NULL;
    return pe_export_at_index(imageBase, imageSize, exp, ordinal - exp->Base);
}

/**
 *  DLL에서 이름으로 함수 주소 찾기
 *
 *  기능   : 내보내기 표의 이름 목록을 차례로 비교하고, 같은 이름의 번호로 주소를 얻는다.
 *  입력   : imageBase (BYTE*) - 메모리에 올린 이미지의 시작 주소
 *           imageSize (DWORD) - 이미지의 크기(바이트)
 *           szFuncName (const char*) - 함수 이름(대소문자를 가린다)
 *  반환   : void* - 함수 주소. 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetProcAddress() → Win32_LookupPEExport()
 *  호출하는 곳 : pe_map_and_bind(), w32_GetProcAddress()
 *  호출하는 함수 : pe_get_export_directory(), pe_rva_range(), Win32_PEString(), strcmp(), pe_export_at_index()
 */
void* Win32_LookupPEExport(BYTE* imageBase, DWORD imageSize, const char* szFuncName)
{
    if (!szFuncName) return NULL;
    IMAGE_EXPORT_DIRECTORY* exp = pe_get_export_directory(imageBase, imageSize);
    if (!exp ||
        !pe_rva_range(exp->AddressOfNames,
                      (QWORD)exp->NumberOfNames * sizeof(DWORD), imageSize) ||
        !pe_rva_range(exp->AddressOfNameOrdinals,
                      (QWORD)exp->NumberOfNames * sizeof(WORD), imageSize))
        return NULL;

    DWORD* names = (DWORD*)(imageBase + exp->AddressOfNames);
    WORD* ordinals = (WORD*)(imageBase + exp->AddressOfNameOrdinals);
    for (DWORD i = 0; i < exp->NumberOfNames; i++)
    {
        if (!pe_rva_range(names[i], 1, imageSize)) continue;
        const char* name = Win32_PEString(imageBase, imageSize, names[i]);
        if (name && strcmp(name, szFuncName) == 0)
            return pe_export_at_index(imageBase, imageSize, exp, ordinals[i]);
    }
    return NULL;
}

// ============================================================================
// jgrt.dll: Visual C++ 런타임과 IOCP 등 커널 표에 없는 함수를 모은 DLL.
// 가져올 함수가 커널에 없는 프로그램에만 쓰고, 그 프로그램에서는 커널 표보다 먼저 찾는다.
// ============================================================================
/**
 *  jgrt.dll이 대신하는 시스템 DLL의 이름인지 확인
 *
 *  입력   : dll (const char*) - DLL 이름
 *  반환   : BOOL - jgrt.dll이 대신하는 시스템 DLL이면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetModuleHandleA() → Win32_IsJgrtName()
 *  호출하는 곳 : pe_map_and_bind(), w32_GetModuleHandleA(), w32_LoadLibraryA()
 *  호출하는 함수 : w32_tolower(), w32_stricmp()
 */
BOOL Win32_IsJgrtName(const char* dll)
{
    static const char* const prefix[] = { "api-ms-", "ext-ms-", "msvcp1", "vcruntime1", "concrt1", "ucrtbase", "jgrt.", "jgkernel." };
    static const char* const names[] = {
        "kernel32.dll", "kernelbase.dll", "ntdll.dll", "user32.dll", "gdi32.dll", "advapi32.dll", "shell32.dll",
        "ole32.dll", "oleaut32.dll", "ws2_32.dll", "wsock32.dll", "mswsock.dll", "winmm.dll", "msvcrt.dll", "bcrypt.dll",
        "crypt32.dll", "secur32.dll", "dnsapi.dll", "winhttp.dll", "httpapi.dll", "rpcrt4.dll", "version.dll",
        "dbghelp.dll", "netapi32.dll", "iphlpapi.dll", "psapi.dll", "userenv.dll"
    };
    if (!dll) return FALSE;
    for (int i = 0; i < (int)(sizeof(prefix) / sizeof(prefix[0])); i++)
    {
        int k = 0;
        while (prefix[i][k] && w32_tolower((unsigned char)dll[k]) == prefix[i][k]) k++;
        if (!prefix[i][k]) return TRUE;
    }
    for (int i = 0; i < (int)(sizeof(names) / sizeof(names[0])); i++)
        if (w32_stricmp(dll, names[i]) == 0) return TRUE;
    return FALSE;
}

/**
 *  ws2_32.dll의 함수 번호를 이름으로 바꾸기
 *
 *  기능   : 소켓 함수는 이름 대신 번호로 가져오는 프로그램이 많다.
 *  입력   : ordinal (DWORD) - 이름 대신 쓰는 함수 번호
 *  반환   : const char* - 함수 이름. 모르는 번호이면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetProcAddress() → Win32_LookupJgrt() → pe_ws2_name()
 *  호출하는 곳 : Win32_LookupJgrt()
 */
static const char* pe_ws2_name(DWORD ordinal)
{
    static const struct { DWORD o; const char* n; } t[] = {
        {1, "accept"}, {2, "bind"}, {3, "closesocket"}, {4, "connect"}, {5, "getpeername"}, {6, "getsockname"},
        {7, "getsockopt"}, {8, "htonl"}, {9, "htons"}, {10, "ioctlsocket"}, {11, "inet_addr"}, {12, "inet_ntoa"},
        {13, "listen"}, {14, "ntohl"}, {15, "ntohs"}, {16, "recv"}, {17, "recvfrom"}, {18, "select"}, {19, "send"},
        {20, "sendto"}, {21, "setsockopt"}, {22, "shutdown"}, {23, "socket"}, {52, "gethostbyname"}, {57, "gethostname"},
        {111, "WSAGetLastError"}, {112, "WSASetLastError"}, {115, "WSAStartup"}, {116, "WSACleanup"}, {151, "__WSAFDIsSet"}
    };
    for (int i = 0; i < (int)(sizeof(t) / sizeof(t[0])); i++)
        if (t[i].o == ordinal) return t[i].n;
    return NULL;
}

/**
 *  jgrt.dll에서 함수 주소 찾기
 *
 *  기능   : 시스템 DLL의 이름으로 들어온 요청을, 프로그램에 올라와 있는 jgrt.dll의 함수로 잇는다. 번호로 들어온 ws2_32.dll의
 *           함수는 이름으로 바꾼 뒤 찾는다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *           dll (const char*) - DLL 이름
 *           symbol (const char*) - 함수 이름. 번호로 찾을 때는 NULL
 *           ordinal (DWORD) - 이름 대신 쓰는 함수 번호
 *  반환   : void* - 함수 주소. jgrt.dll이 없거나 그 함수가 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetProcAddress() → Win32_LookupJgrt()
 *  호출하는 곳 : pe_map_and_bind(), w32_GetProcAddress()
 *  호출하는 함수 : w32_stricmp(), pe_ws2_name(), pe_get_export_directory(), pe_rva_range(), Win32_PEString(), pe_export_at_index()
 */
void* Win32_LookupJgrt(WIN32_PROCESS* pProc, const char* dll, const char* symbol, DWORD ordinal)
{
    if (!pProc || !pProc->jgrtIndex) return NULL;
    WIN32_DLL_ENTRY* d = &pProc->dlls[pProc->jgrtIndex - 1];
    if (!symbol && dll && w32_stricmp(dll, "ws2_32.dll") == 0) symbol = pe_ws2_name(ordinal);
    if (!symbol || !d->used) return NULL;
    IMAGE_EXPORT_DIRECTORY* exp = pe_get_export_directory(d->imageBase, d->imageSize);
    if (!exp || !pe_rva_range(exp->AddressOfNames, (QWORD)exp->NumberOfNames * sizeof(DWORD), d->imageSize) ||
        !pe_rva_range(exp->AddressOfNameOrdinals, (QWORD)exp->NumberOfNames * sizeof(WORD), d->imageSize)) return NULL;
    // 이름은 정렬되어 있다. 큰 프로그램은 수천 개를 찾으므로 이진 탐색을 쓴다
    DWORD* names = (DWORD*)(d->imageBase + exp->AddressOfNames);
    int lo = 0, hi = (int)exp->NumberOfNames;
    while (lo < hi)
    {
        int m = (lo + hi) / 2;
        const char* name = Win32_PEString(d->imageBase, d->imageSize, names[m]);
        if (!name) return NULL;
        const unsigned char *a = (const unsigned char*)symbol, *b = (const unsigned char*)name;
        while (*a && *a == *b) { a++; b++; }
        if (*a == *b)
            return pe_export_at_index(d->imageBase, d->imageSize, exp, ((WORD*)(d->imageBase + exp->AddressOfNameOrdinals))[m]);
        if (*a < *b) hi = m; else lo = m + 1;
    }
    return NULL;
}

/**
 *  이미지 안의 글자가 온전한지 확인하고 주소 얻기
 *
 *  입력   : image (const BYTE*) - 이미지의 시작 주소
 *           size (DWORD) - 이미지의 크기(바이트)
 *           rva (QWORD) - 글자의 위치(이미지 시작에서의 거리)
 *  반환   : const char* - 이미지가 끝나기 전에 0으로 끝나는 글자이면 그 주소, 아니면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetProcAddress() → Win32_LookupJgrt() → Win32_PEString()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetProcAddress() → wow_module_proc() → Win32_PEString()
 *  호출하는 곳 : Win32_LookupPEExport(), Win32_LookupJgrt(), pe_map_and_bind(), dk_map_image(), wow_bind_imports(), wow_module_proc()
 */
const char* Win32_PEString(const BYTE* image, DWORD size, QWORD rva)
{
    for (QWORD i = rva; i < size; i++)
        if (!image[i]) return (const char*)(image + rva);
    return NULL;
}

/**
 *  글자를 정해진 크기 안에서 복사
 *
 *  입력   : capacity (int) - 결과 버퍼의 크기
 *           text (const char*) - 원본 글자
 *  출력   : dst (char*) - 결과 버퍼
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → pe_copy_text()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] WinExecCmd() → Win32_ExecutePE() → Win32_ExecutePEWithError() → pe_copy_text()
 *  호출하는 곳 : Win32_SetImportError(), pe_launch_error(), Win32_ExecutePEWithError()
 */
static void pe_copy_text(char* dst, int capacity, const char* text)
{
    if (!dst || capacity <= 0) return;
    int i = 0;
    while (i < capacity - 1 && text[i])
    {
        dst[i] = text[i];
        i++;
    }
    dst[i] = '\0';
}

/**
 *  찾지 못한 함수의 이름을 오류 글로 남기기
 *
 *  기능   : "DLL!함수" 꼴의 글을 만들어 proc->loadError에 적는다. 실행 실패 창에 그대로 나온다.
 *  입력   : proc (WIN32_PROCESS*) - 오류 글을 적을 프로그램
 *           dll (const char*) - DLL 이름
 *           symbol (const char*) - 함수 이름. 번호로 찾을 때는 NULL
 *           ordinal (DWORD) - 이름 대신 쓰는 함수 번호
 *  출력   : proc (WIN32_PROCESS*) - 오류 글을 적을 프로그램
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_LoadLibraryA() → Win32_LoadExternalDLL() → pe_map_and_bind() → Win32_SetImportError()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] WinExecCmd() → Win32_ExecutePE() → Win32_ExecutePEWithError() → pe_map_and_bind() → Win32_SetImportError()
 *  호출하는 곳 : pe_map_and_bind()
 *  호출하는 함수 : pe_copy_text(), sprintf(), w32_stricmp()
 */
void Win32_SetImportError(WIN32_PROCESS* proc, const char* dll, const char* symbol, DWORD ordinal)
{
    char module[40], name[52];
    pe_copy_text(module, sizeof(module), dll);
    if (symbol)
        pe_copy_text(name, sizeof(name), symbol);
    else
        sprintf(name, "ordinal #%d", ordinal);
    static const char* const builtIn[] = {
        "kernel32.dll", "kernelbase.dll", "ntdll.dll", "user32.dll", "gdi32.dll",
        "advapi32.dll", "ddraw.dll", "dsound.dll", "winmm.dll", "dinput.dll",
        "dinput8.dll", "dplayx.dll", "wsock32.dll", "ws2_32.dll", "comdlg32.dll",
        "shell32.dll", "msvcrt.dll", "ucrtbase.dll"
    };
    const char* kind = "Unsupported DLL/import";
    for (int i = 0; i < sizeof(builtIn) / sizeof(builtIn[0]); i++)
        if (w32_stricmp(dll, builtIn[i]) == 0)
        {
            kind = "Unsupported API";
            break;
        }
    sprintf(proc->loadError, "%s: %s!%s", kind, module, name);
}

/**
 *  PE32+ 파일을 메모리에 올리고 함수 주소 연결
 *
 *  기능   : 1. DOS/NT 헤더를 확인한다(x86-64, PE32+, 이미지 96MB 이하).
 *           2. 이미지 크기만큼 메모리를 얻고 4KB 경계에 맞춘 뒤 헤더와 섹션을 복사한다.
 *           3. 바라던 주소와 다른 곳에 올라왔으므로 재배치 표를 따라 주소들을 고친다.
 *           4. 가져오기 표(Import)를 읽어 DLL마다 함수 주소를 찾아 IAT에 적는다. 찾는 순서는 jgrt.dll(쓰는 경우) →
 *              이미 올린 DLL → 커널에 넣어 둔 함수 → 실행 파일 옆의 DLL이다.
 *           5. checkImports가 참이면(프로그램 자신) 스레드별 저장소(.tls)의 위치도 기록한다.
 *  입력   : pbFile (const BYTE*) - 파일 전체 내용
 *           qwFileSize (QWORD) - 파일 크기(바이트)
 *           pProc (WIN32_PROCESS*) - 프로그램의 상태. 올린 DLL, 오류 글, TLS 정보가 적힌다
 *           checkImports (BOOL) - TRUE이면 못 찾은 함수가 하나라도 있을 때 실패로 한다(프로그램). FALSE이면 빈 함수로 잇고 계속한다(DLL)
 *  출력   : outImageBase (BYTE**) - 올린 이미지의 시작 주소
 *           outRawAlloc (void**) - 돌려줄 때 쓸 실제 할당 주소
 *           outImageSize (DWORD*) - 이미지 크기(바이트)
 *           outEntryRva (DWORD*) - 시작 함수의 위치
 *           outSubsystem (WORD*) - 종류(2 창 프로그램, 3 콘솔 프로그램)
 *           pProc (WIN32_PROCESS*) - 프로그램의 상태. 올린 DLL, 오류 글, TLS 정보가 적힌다
 *  반환   : BOOL - 성공하면 TRUE. 실패하면 얻은 메모리를 돌려주고 FALSE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_LoadLibraryA() → Win32_LoadExternalDLL() → pe_map_and_bind()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] WinExecCmd() → Win32_ExecutePE() → Win32_ExecutePEWithError() → pe_map_and_bind()
 *  호출하는 곳 : Win32_LoadExternalDLL(), Win32_ExecutePEWithError()
 *  호출하는 함수 : AllocateMemory(), memset(), memcpy(), Win32_PEString(), w32_stricmp(), Win32_LoadExternalDLL(), Win32_IsJgrtName(), Win32_LookupJgrt(), Win32_LookupPEExport(), Win32_LookupPEExportOrdinal() 외 7개
 */
static BOOL pe_map_and_bind(const BYTE* pbFile, QWORD qwFileSize,
                            BYTE** outImageBase, void** outRawAlloc,
                            DWORD* outImageSize, DWORD* outEntryRva, WORD* outSubsystem,
                            WIN32_PROCESS* pProc, BOOL checkImports)
{
    if (qwFileSize < sizeof(IMAGE_DOS_HEADER)) return FALSE;
    const IMAGE_DOS_HEADER* pDos = (const IMAGE_DOS_HEADER*)pbFile;
    if (pDos->e_magic != IMAGE_DOS_SIGNATURE || pDos->e_lfanew <= 0 ||
        (QWORD)pDos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > qwFileSize)
        return FALSE;

    const IMAGE_NT_HEADERS64* pNt = (const IMAGE_NT_HEADERS64*)(pbFile + pDos->e_lfanew);
    if (pNt->Signature != IMAGE_NT_SIGNATURE ||
        pNt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        pNt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
        return FALSE;

    DWORD sizeOfImage = pNt->OptionalHeader.SizeOfImage;
    if (sizeOfImage == 0 || sizeOfImage > 96U * 1024U * 1024U)
        return FALSE;

    void* rawAlloc = AllocateMemory((QWORD)sizeOfImage + 0x1000);
    if (!rawAlloc) return FALSE;
    if (pProc && !pProc->mainStack) pProc->mainStack = pNt->OptionalHeader.SizeOfStackReserve;     // 가장 먼저 읽는 것이 exe다
    // [비트] 4KB(0x1000) 배수로 올림. 0xFFF를 더한 뒤 아래 12비트를 지운다
    BYTE* imageBase = (BYTE*)(((QWORD)rawAlloc + 0xFFFULL) & ~0xFFFULL);
    memset(imageBase, 0, (int)sizeOfImage);

    DWORD hdrSize = pNt->OptionalHeader.SizeOfHeaders;
    if (hdrSize > qwFileSize) hdrSize = (DWORD)qwFileSize;
    if (hdrSize > sizeOfImage) hdrSize = sizeOfImage;
    memcpy(imageBase, pbFile, (int)hdrSize);

    const IMAGE_SECTION_HEADER* pSec = (const IMAGE_SECTION_HEADER*)((const BYTE*)&pNt->OptionalHeader + pNt->FileHeader.SizeOfOptionalHeader);
    WORD s;
    for (s = 0; s < pNt->FileHeader.NumberOfSections; s++)
    {
        if (pSec[s].SizeOfRawData > 0 &&
            (QWORD)pSec[s].PointerToRawData + pSec[s].SizeOfRawData <= qwFileSize &&
            (QWORD)pSec[s].VirtualAddress + pSec[s].SizeOfRawData <= sizeOfImage)
        {
            memcpy(imageBase + pSec[s].VirtualAddress,
                   pbFile + pSec[s].PointerToRawData,
                   (int)pSec[s].SizeOfRawData);
        }
    }

    // Relocations
    long long delta = (long long)(QWORD)imageBase - (long long)pNt->OptionalHeader.ImageBase;
    IMAGE_DATA_DIRECTORY relocDir = pNt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    if (delta != 0 && relocDir.VirtualAddress != 0 && relocDir.Size >= sizeof(IMAGE_BASE_RELOCATION))
    {
        DWORD offset = 0;
        while (offset + sizeof(IMAGE_BASE_RELOCATION) <= relocDir.Size)
        {
            IMAGE_BASE_RELOCATION* pBlock = (IMAGE_BASE_RELOCATION*)(imageBase + relocDir.VirtualAddress + offset);
            if (pBlock->SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION)) break;
            DWORD count = (pBlock->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(WORD);
            WORD* entries = (WORD*)((BYTE*)pBlock + sizeof(IMAGE_BASE_RELOCATION));
            DWORD k;
            for (k = 0; k < count; k++)
            {
                // [비트] 재배치 항목 16비트를 나눈다. 위 4비트는 고치는 방법(10 = 64비트 주소, 3 = 32비트 주소), 아래 12비트는 4KB 쪽 안에서의 위치
                WORD type = entries[k] >> 12;
                WORD rvaOff = entries[k] & 0x0FFF;
                QWORD patchRva = (QWORD)pBlock->VirtualAddress + rvaOff;
                if (type == IMAGE_REL_BASED_DIR64 && patchRva + 8 <= sizeOfImage)
                    *(QWORD*)(imageBase + patchRva) += (QWORD)delta;
                else if (type == IMAGE_REL_BASED_HIGHLOW && patchRva + 4 <= sizeOfImage)
                    *(DWORD*)(imageBase + patchRva) += (DWORD)delta;
            }
            offset += pBlock->SizeOfBlock;
        }
    }

    IMAGE_DATA_DIRECTORY impDir = pNt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (impDir.VirtualAddress)
    {
        QWORD end = (QWORD)impDir.VirtualAddress + impDir.Size;
        if (end > sizeOfImage) goto invalidImports;
        BOOL terminated = FALSE;
        for (QWORD offset = impDir.VirtualAddress; offset + sizeof(IMAGE_IMPORT_DESCRIPTOR) <= end;
             offset += sizeof(IMAGE_IMPORT_DESCRIPTOR))
        {
            const IMAGE_IMPORT_DESCRIPTOR* desc = (const IMAGE_IMPORT_DESCRIPTOR*)(imageBase + offset);
            if (!desc->Name) { terminated = TRUE; break; }
            const char* dll = Win32_PEString(imageBase, sizeOfImage, desc->Name);
            QWORD ilt = desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk;
            QWORD iat = desc->FirstThunk;
            if (!dll || !ilt || !iat) goto invalidImports;

            WIN32_DLL_ENTRY* external = NULL;
            // jgrt.dll을 쓰는 프로그램: 시스템 DLL은 jgrt와 커널에서, 나머지는 실행 파일 옆의 DLL에서 찾는다
            if (checkImports && pProc && !pProc->useJgrt && w32_stricmp(dll, "jgrt.dll") == 0)
                Win32_LoadExternalDLL(pProc, dll);
            BOOL jgrt = pProc && pProc->useJgrt;
            BOOL jgrtFirst = jgrt && Win32_IsJgrtName(dll);
            if (jgrt && !jgrtFirst) Win32_LoadExternalDLL(pProc, dll);
            if (pProc)
                for (int i = 0; i < WIN32_MAX_DLLS; i++)
                    if (pProc->dlls[i].used && w32_stricmp(pProc->dlls[i].name, dll) == 0)
                    {
                        external = &pProc->dlls[i];
                        break;
                    }

            for (;; ilt += sizeof(QWORD), iat += sizeof(QWORD))
            {
                if (ilt + sizeof(QWORD) > sizeOfImage || iat + sizeof(QWORD) > sizeOfImage)
                    goto invalidImports;
                QWORD import = *(QWORD*)(imageBase + ilt);
                if (!import) break;
                const char* symbol = NULL;
                // [비트] 맨 위 비트(IMAGE_ORDINAL_FLAG64, 비트 63)가 1이면 이름이 아니라 번호로 가져온다. 번호는 아래 16비트에 있다
                DWORD ordinal = (DWORD)(import & 0xFFFF);
                if (!(import & IMAGE_ORDINAL_FLAG64))
                {
                    if (import >= sizeOfImage) goto invalidImports;
                    symbol = Win32_PEString(imageBase, sizeOfImage, import + sizeof(WORD));
                    if (!symbol) goto invalidImports;
                }
                void* fn = NULL;
                if (jgrtFirst && w32_stricmp(dll, "jgkernel.dll") != 0) fn = Win32_LookupJgrt(pProc, dll, symbol, ordinal);
                if (!fn && external && external->imageBase)
                    fn = symbol ?
                        Win32_LookupPEExport(external->imageBase, external->imageSize, symbol) :
                        Win32_LookupPEExportOrdinal(external->imageBase, external->imageSize, ordinal);
                if (!fn) fn = Win32_ResolveImportEx(dll, symbol, ordinal);
                if (jgrt && !checkImports && Win32_IsMissingImport(fn))
                    DebugLog_Write("WIN32", "DLL_IMPORT_MISSING %.40s!%.80s", dll, symbol ? symbol : "(ordinal)");
                if (checkImports && pProc && !jgrtFirst && Win32_IsMissingImport(fn))
                {
                    // Load app-local dependencies from the executable directory or D:/WinApps.
                    W32_HMODULE hDll = Win32_LoadExternalDLL(pProc, dll);
                    if (hDll)
                    {
                        for (int d = 0; d < WIN32_MAX_DLLS; d++)
                        {
                            WIN32_DLL_ENTRY* entry = &pProc->dlls[d];
                            if (entry->used && (W32_HMODULE)entry->imageBase == hDll)
                            {
                                fn = symbol ?
                                    Win32_LookupPEExport(entry->imageBase, entry->imageSize, symbol) :
                                    Win32_LookupPEExportOrdinal(entry->imageBase, entry->imageSize, ordinal);
                                break;
                            }
                        }
                    }
                }
                if (checkImports && Win32_IsMissingImport(fn))
                {
                    Win32_SetImportError(pProc, dll, symbol, ordinal);
                    FreeMemory(rawAlloc);
                    return FALSE;
                }
                *(QWORD*)(imageBase + iat) = (QWORD)fn;
            }
        }
        if (!terminated) goto invalidImports;
    }

    // Parse PE static .tls directory after relocations (addresses inside IMAGE_TLS_DIRECTORY64 are VAs)
    if (checkImports && pProc && pNt->OptionalHeader.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_TLS)
    {
        IMAGE_DATA_DIRECTORY tlsDir = pNt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS];
        if (tlsDir.VirtualAddress && tlsDir.Size >= sizeof(IMAGE_TLS_DIRECTORY64) &&
            pe_rva_range(tlsDir.VirtualAddress, sizeof(IMAGE_TLS_DIRECTORY64), sizeOfImage))
        {
            const IMAGE_TLS_DIRECTORY64* tls = (const IMAGE_TLS_DIRECTORY64*)(imageBase + tlsDir.VirtualAddress);
            if (tls->AddressOfIndex >= (QWORD)imageBase &&
                tls->AddressOfIndex + sizeof(DWORD) <= (QWORD)imageBase + sizeOfImage)
            {
                *(DWORD*)tls->AddressOfIndex = 0;
            }
            if (tls->StartAddressOfRawData >= (QWORD)imageBase &&
                tls->EndAddressOfRawData >= tls->StartAddressOfRawData &&
                tls->EndAddressOfRawData <= (QWORD)imageBase + sizeOfImage)
            {
                pProc->peTlsRawStart = tls->StartAddressOfRawData;
                pProc->peTlsRawSize  = tls->EndAddressOfRawData - tls->StartAddressOfRawData;
            }
            pProc->peTlsZeroSize = tls->SizeOfZeroFill;
            if (tls->AddressOfCallBacks >= (QWORD)imageBase &&
                tls->AddressOfCallBacks + sizeof(QWORD) <= (QWORD)imageBase + sizeOfImage)
            {
                pProc->peTlsCallbacksRva = tls->AddressOfCallBacks;
            }
        }
    }

    *outImageBase = imageBase;
    *outRawAlloc  = rawAlloc;
    *outImageSize = sizeOfImage;
    *outEntryRva  = pNt->OptionalHeader.AddressOfEntryPoint;
    *outSubsystem = pNt->OptionalHeader.Subsystem;
    return TRUE;

invalidImports:
    if (checkImports) strcpy(pProc->loadError, "PE32+ import table is invalid");
    FreeMemory(rawAlloc);
    return FALSE;
}

/**
 *  DLL 파일을 찾아 프로그램에 올리기
 *
 *  기능   : 이미 올라와 있으면 그 주소를 돌려준다. 아니면 적힌 이름 그대로 → 뒤에 .dll을 붙인 이름 → 프로그램의 지금 폴더 → D:/WinApps →
 *           지금 드라이브의 WinApps 차례로 파일(64MB 이하)을 찾아 pe_map_and_bind()로 올리고, 나중에 DllMain을 부를 순서를 기록한다.
 *  입력   : pProc (WIN32_PROCESS*) - DLL을 올릴 프로그램
 *           szDllName (const char*) - DLL 이름이나 경로. 확장자가 없으면 .dll을 붙인다
 *  출력   : pProc (WIN32_PROCESS*) - DLL을 올릴 프로그램
 *  반환   : W32_HMODULE - 올린 이미지의 시작 주소(모듈 핸들). 못 찾았거나 자리가 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_LoadLibraryA() → Win32_LoadExternalDLL()
 *  호출하는 곳 : pe_map_and_bind(), pe_load_jgrt(), w32_LoadLibraryA()
 *  호출하는 함수 : strlen(), memcpy(), w32_stricmp(), sprintf(), VFS_GetFileSize(), AllocateMemory(), VFS_ReadFile(), FreeMemory(), memset(), pe_map_and_bind() 외 2개
 */
W32_HMODULE Win32_LoadExternalDLL(WIN32_PROCESS* pProc, const char* szDllName)
{
    if (!pProc || !szDllName || !szDllName[0]) return NULL;

    // DLL identity is the case-insensitive basename, with .dll supplied for
    // common LoadLibrary("name") calls that omit the suffix.
    const char* moduleBase = szDllName;
    for (const char* p = szDllName; *p; p++)
        if (*p == '/' || *p == '\\') moduleBase = p + 1;
    int moduleLen = (int)strlen(moduleBase);
    if (moduleLen <= 0 || moduleLen >= 60) return NULL;
    char moduleName[64];
    memcpy(moduleName, moduleBase, moduleLen + 1);
    BOOL hasExtension = FALSE;
    for (int c = moduleLen - 1; c >= 0; c--)
    {
        if (moduleName[c] == '.') { hasExtension = TRUE; break; }
        if (moduleName[c] == '/' || moduleName[c] == '\\') break;
    }
    if (!hasExtension)
    {
        moduleName[moduleLen++] = '.';
        moduleName[moduleLen++] = 'd';
        moduleName[moduleLen++] = 'l';
        moduleName[moduleLen++] = 'l';
        moduleName[moduleLen] = '\0';
    }

    // Already loaded?
    int i, freeSlot = -1;
    for (i = 0; i < WIN32_MAX_DLLS; i++)
    {
        if (pProc->dlls[i].used && w32_stricmp(pProc->dlls[i].name, moduleName) == 0)
            return (W32_HMODULE)pProc->dlls[i].imageBase;
        if (!pProc->dlls[i].used && freeSlot < 0)
            freeSlot = i;
    }
    if (freeSlot < 0) return NULL;

    // Search exact path first, then its .dll form, executable directory, and WinApps (D: or the program's own drive).
    char tryPaths[5][256];
    sprintf(tryPaths[0], "%s", szDllName);
    sprintf(tryPaths[1], "%s.dll", szDllName);
    sprintf(tryPaths[2], "%s%s", pProc->curDir, moduleName);
    sprintf(tryPaths[3], "D:/WinApps/%s", moduleName);
    sprintf(tryPaths[4], "%c:/WinApps/%s", pProc->curDir[0] ? pProc->curDir[0] : 'C', moduleName);

    BYTE* pbFile = NULL;
    QWORD qwSize = 0;
    BOOL loaded = FALSE;
    for (i = 0; i < 5 && !loaded; i++)
    {
        QWORD diskSize = VFS_GetFileSize(tryPaths[i]);
        if (diskSize <= sizeof(IMAGE_DOS_HEADER) || diskSize > 64ULL * 1024 * 1024) continue;
        pbFile = (BYTE*)AllocateMemory(diskSize + 64);
        if (!pbFile) return NULL;
        if (VFS_ReadFile(tryPaths[i], pbFile, diskSize, &qwSize) && qwSize > sizeof(IMAGE_DOS_HEADER))
            loaded = TRUE;
        else
            FreeMemory(pbFile);
    }
    if (!loaded) return NULL;

    // 묶는 동안 다시 이 DLL을 찾는 경우(서로 가져오는 DLL)를 위해 자리를 먼저 잡는다
    WIN32_DLL_ENTRY* d = &pProc->dlls[freeSlot];
    memset(d, 0, sizeof(WIN32_DLL_ENTRY));
    int nlen = (int)strlen(moduleName);
    if (nlen >= (int)sizeof(d->name)) nlen = (int)sizeof(d->name) - 1;
    memcpy(d->name, moduleName, nlen);
    d->name[nlen] = '\0';
    d->used = TRUE;

    BYTE* imgBase = NULL;
    void* rawAlloc = NULL;
    DWORD imgSize = 0, entryRva = 0;
    WORD subsys = 0;
    BOOL bound = pe_map_and_bind(pbFile, qwSize, &imgBase, &rawAlloc, &imgSize, &entryRva, &subsys, pProc, FALSE);
    FreeMemory(pbFile);
    if (!bound)
    {
        d->used = FALSE;
        return NULL;
    }
    d->imageBase = imgBase;
    d->rawAlloc  = rawAlloc;
    d->imageSize = imgSize;
    if (w32_stricmp(moduleName, "jgrt.dll") == 0)
    {
        pProc->jgrtIndex = freeSlot + 1;
        pProc->useJgrt = TRUE;
    }
    if (entryRva != 0 && entryRva < imgSize)
    {
        // DllMain은 그 프로그램의 태스크에서 부른다 (TEB와 스레드 저장소가 있어야 한다)
        d->entryRva  = entryRva;
        d->initOrder = ++pProc->dllInitCount;
    }
    if (Win32_GetCurrentProcess() == pProc) Win32_RunDllInits(pProc);     // LoadLibrary
    return (W32_HMODULE)imgBase;
}

/**
 *  아직 부르지 않은 DllMain을 순서대로 부른다. jgrt.dll은 다른 DLL의 런타임이므로 항상 먼저다.
 *
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램. 부른 DLL은 initOrder가 0이 된다
 *  출력   : pProc (WIN32_PROCESS*) - 프로그램. 부른 DLL은 initOrder가 0이 된다
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_LoadLibraryA() → Win32_LoadExternalDLL() → Win32_RunDllInits()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] WinExecCmd() → Win32_ExecutePE() → Win32_ExecutePEWithError() → (태스크) Win32_TaskTrampoline() → Win32_RunDllInits()
 *  호출하는 곳 : Win32_LoadExternalDLL(), Win32_TaskTrampoline()
 *  호출하는 함수 : DebugLog_Write()
 */
void Win32_RunDllInits(WIN32_PROCESS* pProc)
{
    typedef W32_BOOL (WIN32_ABI *DLLMAIN)(void*, DWORD, void*);
    while (1)
    {
        WIN32_DLL_ENTRY* next = NULL;
        for (int i = 0; i < WIN32_MAX_DLLS; i++)
        {
            WIN32_DLL_ENTRY* d = &pProc->dlls[i];
            if (!d->used || !d->initOrder) continue;
            if (i + 1 == pProc->jgrtIndex) { next = d; break; }
            if (!next || d->initOrder < next->initOrder) next = d;
        }
        if (!next) return;
        next->initOrder = 0;
        if (!((DLLMAIN)(next->imageBase + next->entryRva))(next->imageBase, 1 /*DLL_PROCESS_ATTACH*/, NULL))
            DebugLog_Write("WIN32", "DLLMAIN_FALSE %s", next->name);
    }
}

/**
 *  프로그램에 올린 DLL을 모두 내리기
 *
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램
 *  출력   : pProc (WIN32_PROCESS*) - 프로그램
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Win32_CleanupProcess() → win32_free_process() → pe_free_dlls()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_RedirectToCrashExit() → (콜백) Win32_CrashExitThunk() → Win32_CleanupProcess() → win32_free_process() → pe_free_dlls()
 *  호출하는 곳 : win32_free_process(), Win32_ExecutePEWithError()
 *  호출하는 함수 : FreeMemory()
 */
static void pe_free_dlls(WIN32_PROCESS* pProc)
{
    for (int i = 0; i < WIN32_MAX_DLLS; i++)
    {
        if (pProc->dlls[i].used && pProc->dlls[i].rawAlloc)
            FreeMemory(pProc->dlls[i].rawAlloc);
        pProc->dlls[i].used = FALSE;
    }
    pProc->dllInitCount = 0;
    pProc->jgrtIndex = 0;
}

/**
 *  jgrt.dll(OS의 Windows 실행 도우미)을 올리기
 *
 *  기능   : 올린 뒤로는 시스템 DLL의 함수를 jgrt.dll에서 먼저 찾는다(useJgrt).
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램
 *  출력   : pProc (WIN32_PROCESS*) - 프로그램
 *  반환   : BOOL - 성공하면 TRUE, 실패하면 FALSE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → pe_load_jgrt()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] WinExecCmd() → Win32_ExecutePE() → Win32_ExecutePEWithError() → pe_load_jgrt()
 *  호출하는 곳 : Win32_ExecutePEWithError()
 *  호출하는 함수 : Win32_LoadExternalDLL()
 */
static BOOL pe_load_jgrt(WIN32_PROCESS* pProc)
{
    pProc->useJgrt = FALSE;             // jgrt 자신은 커널 함수만 가져온다
    return Win32_LoadExternalDLL(pProc, "jgrt.dll") ? TRUE : FALSE;
}

// ============================================================================
// JG_RunCapture: 콘솔 창 대신 메모리에 출력을 모은다
// ============================================================================
typedef struct WIN32_CAPTURE
{
    char*          out;
    DWORD          cap, len;            // out은 항상 0으로 끝난다
    volatile int   refs;                // 부른 쪽 하나, 프로그램 하나
    volatile BOOL  done;
    DWORD          exitCode;
    SPINLOCK       lock;
} WIN32_CAPTURE;

static BOOL pe_execute(const char* szVfsPath, const char* szArgs, BOOL bSyncShell,
                       char* error, int errorSize, WIN32_CAPTURE* capture, QWORD* taskId);

/**
 *  모으는 곳에 출력 더하기. 가득 차면 나머지는 버린다
 *
 *  입력   : c (WIN32_CAPTURE*) - 모으는 곳
 *           data (const char*) - 글
 *           len (DWORD) - 바이트 수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WriteConsoleA() → Win32_ConsoleWrite() → capture_add()
 *  호출하는 곳 : Win32_ConsoleWrite()
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock()
 */
static void capture_add(WIN32_CAPTURE* c, const char* data, DWORD len)
{
    DWORD i;
    LockForSpinLock(&c->lock);
    for (i = 0; i < len && c->len + 1 < c->cap; i++)
        if (data[i]) c->out[c->len++] = data[i];
    c->out[c->len] = '\0';
    UnlockForSpinLock(&c->lock);
}

/**
 *  모으는 곳의 참조 하나 놓기. 마지막이면 메모리를 돌려준다
 *
 *  입력   : c (WIN32_CAPTURE*) - 모으는 곳
 *           code (DWORD) - 프로그램의 종료 번호 (ended가 TRUE일 때만 쓴다)
 *           ended (BOOL) - 프로그램이 끝나서 놓는 것이면 TRUE
 *  반환   : 없음
 *  콜스택 : (끝나는 프로그램) Win32_CleanupProcess() → win32_free_process() → capture_release()
 *           Win32 앱 → [gs_vWin32Exports] w32_JG_RunCapture() → Win32_RunCapture() → capture_release()
 *  호출하는 곳 : win32_free_process(), Win32_RunCapture()
 *  호출하는 함수 : FreeMemory()
 */
static void capture_release(WIN32_CAPTURE* c, DWORD code, BOOL ended)
{
    if (ended)
    {
        c->exitCode = code;
        __atomic_store_n(&c->done, TRUE, __ATOMIC_RELEASE);
    }
    if (__atomic_sub_fetch(&c->refs, 1, __ATOMIC_ACQ_REL) == 0)
    {
        FreeMemory(c->out);
        FreeMemory(c);
    }
}

// ============================================================================
// Built-in Win32 Console Window
// ============================================================================
#define W32_CON_WIN_W   (WIN32_CON_COLS * FONT_ENGLISHWIDTH + 24)
#define W32_CON_WIN_H   (WINDOW_TITLEBAR_HEIGHT + WIN32_CON_LINES * FONT_ENGLISHHEIGHT + 18)

/**
 *  콘솔 프로그램의 글자 창을 처음 필요할 때 만들기
 *
 *  기능   : 화면 가운데에 한 줄 76칸짜리 창을 만들고 지금까지의 내용을 그린다. 이미 있으면 아무 일도 하지 않는다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램. 창 번호(conWinId)가 적힌다
 *  출력   : pProc (WIN32_PROCESS*) - 프로그램. 창 번호(conWinId)가 적힌다
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WriteConsoleA() → Win32_ConsoleWrite() → Win32_EnsureConsoleWindow()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_printf() → Win32_ConsoleWrite() → Win32_EnsureConsoleWindow()
 *  호출하는 곳 : Win32_ConsoleWrite(), Win32_TaskTrampoline()
 *  호출하는 함수 : GetScreenArea(), GetRectangleWidth(), GetRectangleHeight(), CreateWindow(), Win32_ConsoleRedraw()
 */
static void Win32_EnsureConsoleWindow(WIN32_PROCESS* pProc)
{
    if (!pProc || !pProc->guiConsoleMode || pProc->capture) return;
    if (pProc->conWinId != WINDOW_INVALIDID && pProc->conWinId != 0) return;

    RECT stScreen;
    GetScreenArea(&stScreen);
    int x = (GetRectangleWidth(&stScreen) - W32_CON_WIN_W) / 2;
    int y = (GetRectangleHeight(&stScreen) - W32_CON_WIN_H) / 2;
    if (x < 20) x = 20;
    if (y < 20) y = 20;

    pProc->conWinId = CreateWindow(x, y, W32_CON_WIN_W, W32_CON_WIN_H,
                                   WINDOW_FLAGS_DEFAULT, pProc->conTitle);
    if (pProc->conWinId != WINDOW_INVALIDID)
        Win32_ConsoleRedraw(pProc);
}

/**
 *  콘솔 창의 내용을 모두 다시 그리기
 *
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램(글자 버퍼 conBuf를 읽는다)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WriteConsoleA() → Win32_ConsoleWrite() → Win32_ConsoleRedraw()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_printf() → Win32_ConsoleWrite() → Win32_ConsoleRedraw()
 *  호출하는 곳 : Win32_EnsureConsoleWindow(), Win32_ConsoleWrite()
 *  호출하는 함수 : DrawRect(), DrawText(), strlen(), ShowWindow()
 */
void Win32_ConsoleRedraw(WIN32_PROCESS* pProc)
{
    if (!pProc || !pProc->guiConsoleMode) return;
    if (pProc->conWinId == WINDOW_INVALIDID || pProc->conWinId == 0) return;

    DrawRect(pProc->conWinId, 2, WINDOW_TITLEBAR_HEIGHT,
             W32_CON_WIN_W - 3, W32_CON_WIN_H - 3,
             RGB(16, 20, 28), TRUE);

    int row;
    for (row = 0; row < WIN32_CON_LINES; row++)
    {
        if (pProc->conBuf[row][0] != '\0')
        {
            DrawText(pProc->conWinId,
                     10, WINDOW_TITLEBAR_HEIGHT + 8 + row * FONT_ENGLISHHEIGHT,
                     RGB(228, 236, 245), RGB(16, 20, 28),
                     pProc->conBuf[row], (int)strlen(pProc->conBuf[row]));
        }
    }
    ShowWindow(pProc->conWinId, TRUE);
}

/**
 *  콘솔 버퍼를 한 줄 위로 올리기
 *
 *  기능   : 맨 위 줄이 사라지고 맨 아래에 빈 줄이 생긴다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램
 *  출력   : pProc (WIN32_PROCESS*) - 프로그램
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WriteConsoleA() → Win32_ConsoleWrite() → Win32_ConsoleScroll()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_printf() → Win32_ConsoleWrite() → Win32_ConsoleScroll()
 *  호출하는 곳 : Win32_ConsoleWrite()
 *  호출하는 함수 : memcpy(), memset()
 */
static void Win32_ConsoleScroll(WIN32_PROCESS* pProc)
{
    int r;
    for (r = 0; r < WIN32_CON_LINES - 1; r++)
        memcpy(pProc->conBuf[r], pProc->conBuf[r + 1], WIN32_CON_COLS + 1);
    memset(pProc->conBuf[WIN32_CON_LINES - 1], 0, WIN32_CON_COLS + 1);
    pProc->conCurRow = WIN32_CON_LINES - 1;
    pProc->conCurCol = 0;
}

/**
 *  프로그램이 출력한 글자를 콘솔에 쓰기
 *
 *  기능   : 창 콘솔 모드이면 자기 창의 버퍼에 쓰고, 아니면 이 프로그램을 실행한 콘솔 셸에 그대로 보낸다. 줄바꿈, 되돌림(\r),
 *           지움(\b), 탭을 처리하며, 창에는 영문자와 기호만 보인다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램. NULL이면 커널 콘솔에 쓴다
 *           data (const char*) - 쓸 글자
 *           len (DWORD) - 글자 수(바이트)
 *  출력   : pProc (WIN32_PROCESS*) - 프로그램. NULL이면 커널 콘솔에 쓴다
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WriteConsoleA() → Win32_ConsoleWrite()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_printf() → Win32_ConsoleWrite()
 *  호출하는 곳 : Win32_WaitConsoleWindowClose(), w32_WriteConsoleA(), w32_ReadConsoleA(), w32_OutputDebugStringA(), w32_ExitProcess(), w32_printf(), w32_puts(), w32_putchar(), h32_printf()
 *  호출하는 함수 : memcpy(), printf(), Lock(), Win32_EnsureConsoleWindow(), Win32_ConsoleScroll(), Win32_ConsoleRedraw(), Unlock()
 */
void Win32_ConsoleWrite(WIN32_PROCESS* pProc, const char* data, DWORD len)
{
    if (!data || len == 0) return;
    if (pProc && pProc->capture) { capture_add(pProc->capture, data, len); return; }

    if (!pProc || !pProc->guiConsoleMode)
    {
        char tmp[256];
        DWORD off = 0;
        while (off < len)
        {
            DWORD chunk = len - off;
            if (chunk > 255) chunk = 255;
            memcpy(tmp, data + off, (int)chunk);
            tmp[chunk] = '\0';
            printf("%s", tmp);
            off += chunk;
        }
        return;
    }

    Lock(&gs_stWin32ConsoleMutex);          // 여러 스레드가 동시에 출력할 수 있다
    Win32_EnsureConsoleWindow(pProc);

    DWORD i;
    for (i = 0; i < len; i++)
    {
        char ch = data[i];
        if (ch == '\r') pProc->conCurCol = 0;
        else if (ch == '\n')
        {
            pProc->conCurCol = 0;
            pProc->conCurRow++;
            if (pProc->conCurRow >= WIN32_CON_LINES) Win32_ConsoleScroll(pProc);
        }
        else if (ch == '\t')
        {
            // [비트] 아래 2비트를 지워 다음 4의 배수 칸으로 옮긴다(탭 간격 4칸)
            int nextTab = (pProc->conCurCol + 4) & ~3;
            while (pProc->conCurCol < nextTab && pProc->conCurCol < WIN32_CON_COLS)
            {
                pProc->conBuf[pProc->conCurRow][pProc->conCurCol++] = ' ';
                pProc->conBuf[pProc->conCurRow][pProc->conCurCol] = '\0';
            }
        }
        else if ((unsigned char)ch >= 0x20 && (unsigned char)ch < 0x7F)
        {
            if (pProc->conCurCol >= WIN32_CON_COLS)
            {
                pProc->conCurCol = 0;
                pProc->conCurRow++;
                if (pProc->conCurRow >= WIN32_CON_LINES) Win32_ConsoleScroll(pProc);
            }
            pProc->conBuf[pProc->conCurRow][pProc->conCurCol++] = ch;
            pProc->conBuf[pProc->conCurRow][pProc->conCurCol] = '\0';
        }
        else if (ch == '\b' && pProc->conCurCol > 0)
            pProc->conBuf[pProc->conCurRow][--pProc->conCurCol] = '\0';
    }
    Win32_ConsoleRedraw(pProc);
    Unlock(&gs_stWin32ConsoleMutex);
}

// ============================================================================
// Process Cleanup
// ============================================================================
/**
 *  프로그램이 쓰던 것을 모두 돌려주기
 *
 *  기능   : 1. 프로그램 목록에서 뺀다(새 창 메시지나 스레드가 더 오지 않게).
 *           2. 자기 자신을 뺀 모든 스레드와 주 태스크를 끝낸다.
 *           3. 소켓을 닫고, 쓰던 파일을 저장한 뒤 닫고, 찾기 핸들을 돌려준다.
 *           4. 창, 비트맵, DirectX, 콘솔 창, DLL, 32비트 상태, 이미지 메모리를 돌려준다.
 *  입력   : pProc (WIN32_PROCESS*) - 끝낼 프로그램. 끝나면 이 주소는 쓸 수 없다
 *  출력   : pProc (WIN32_PROCESS*) - 끝낼 프로그램. 끝나면 이 주소는 쓸 수 없다
 *  반환   : 없음
 *  주의   : 다른 태스크가 커널 잠금을 쥔 채 끝나지 않도록, 스레드는 EndTaskSafely()로 끝낸다.
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Win32_CleanupProcess() → win32_free_process()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_RedirectToCrashExit() → (콜백) Win32_CrashExitThunk() → Win32_CleanupProcess() → win32_free_process()
 *  호출하는 곳 : Win32_CleanupProcess(), Win32_KillProcessOfTask()
 *  호출하는 함수 : DebugLog_Write(), Lock(), LockForSpinLock(), UnlockForSpinLock(), Unlock(), SetInterruptFlag(), GetRunningTask(), GetAPICID(), WoW64_StopMedia(), EndTaskSafely() 외 11개
 */
static void win32_free_process(WIN32_PROCESS* pProc)
{
    if (!pProc) return;
    int i;

    DebugLog_Write("WIN32", "CLEANUP_BEGIN exe='%s' exit=%u task=0x%Q",
                   pProc->exePath, pProc->dwExitCode, pProc->qwTaskID);

    // [FIX] 리소스를 해제하기 전에 먼저 전역 목록에서 원자적으로 제거한다.
    Lock(&gs_stWin32LaunchMutex);
    LockForSpinLock(&gs_stWin32ProcLock);
    for (i = 0; i < WIN32_MAX_PROCS; i++)
    {
        if (gs_apWin32Procs[i] == pProc)
        {
            gs_apWin32Procs[i] = NULL;
            break;
        }
    }
    UnlockForSpinLock(&gs_stWin32ProcLock);
    Unlock(&gs_stWin32LaunchMutex);

    // [FIX] 리소스를 해제하기 '전에' 이 프로세스의 다른 태스크를 모두 종료하고, 실제로 CPU에서
    // 내려올 때까지 기다린다.
    {
        BOOL bPrevInt = SetInterruptFlag(FALSE);
        TCB* selfTask = GetRunningTask(GetAPICID());
        QWORD selfTid = selfTask ? selfTask->stLink.qwID : 0;
        SetInterruptFlag(bPrevInt);

        WoW64_StopMedia(pProc);
        // 다른 스레드가 커널의 뮤텍스를 쥔 채로 멈추면 화면, 네트워크, 파일이 모두 막힌다.
        // EndTaskSafely는 아무것도 쥐고 있지 않은 때에만 종료하고, CPU에서 내려올 때까지 기다린다.
        for (i = 0; i < WIN32_MAX_THREADS; i++)
        {
            if (pProc->threads[i].used && !pProc->threads[i].exited &&
                pProc->threads[i].qwTaskID != 0 && pProc->threads[i].qwTaskID != selfTid)
            {
                EndTaskSafely(pProc->threads[i].qwTaskID);
            }
            pProc->threads[i].exited = TRUE;
        }

        if (pProc->qwTaskID != 0 && pProc->qwTaskID != selfTid)
        {
            EndTaskSafely(pProc->qwTaskID);
        }
    }
    Win32_CloseSockets(pProc);
    WaveIn_Cleanup(pProc);

    for (i = 0; i < WIN32_MAX_FILES; i++)
    {
        if (pProc->files[i].used)
        {
            if (pProc->files[i].dirty && pProc->files[i].writable && pProc->files[i].data)
                VFS_WriteFile(pProc->files[i].path, pProc->files[i].data, pProc->files[i].size);
            if (pProc->files[i].data) FreeMemory(pProc->files[i].data);
            if (pProc->files[i].cacheBuf) FreeMemory(pProc->files[i].cacheBuf);
            pProc->files[i].cacheBuf = NULL;
            if (pProc->files[i].update) { VFS_UpdaterClose(pProc->files[i].update); FreeMemory(pProc->files[i].update); pProc->files[i].update = NULL; }
            pProc->files[i].used = FALSE;
        }
    }
    for (i = 0; i < WIN32_MAX_FINDS; i++)
    {
        if (pProc->finds[i].used && pProc->finds[i].entries) FreeMemory(pProc->finds[i].entries);
        pProc->finds[i].used = FALSE;
    }

    for (i = 0; i < WIN32_MAX_CONTROLS; i++)
    {
        if (pProc->controls[i].used && pProc->controls[i].multiText)
        {
            FreeMemory(pProc->controls[i].multiText);
            pProc->controls[i].multiText = NULL;
        }
        pProc->controls[i].used = FALSE;
    }

    for (i = 0; i < WIN32_MAX_BITMAPS; i++)
    {
        if (pProc->bitmaps[i].used && pProc->bitmaps[i].pixels)
        {
            FreeMemory(pProc->bitmaps[i].pixels);
            pProc->bitmaps[i].pixels = NULL;
        }
        pProc->bitmaps[i].used = FALSE;
    }

    for (i = 0; i < WIN32_MAX_WINDOWS; i++)
    {
        if (pProc->windows[i].used && !pProc->windows[i].isChild)
        {
            if (pProc->windows[i].jgWinId != WINDOW_INVALIDID && pProc->windows[i].jgWinId != 0)
                DeleteWindow(pProc->windows[i].jgWinId);
            pProc->windows[i].used = FALSE;
        }
    }

    if (pProc->isPE32 && !Win32_GetCurrentProcess()) WoW64_LeaveThread();     // not when another program ends this one
    for (i = 0; i < WIN32_MAX_THREADS; i++)
    {
        if (pProc->isPE32)
        {
            WoW64_FreeThreadBlock(pProc->threads[i].tebBlock);
            pProc->threads[i].tebBlock = NULL;
        }
        else if (pProc->threads[i].tebBlock)
        {
            QWORD* tlsArr = (QWORD*)((BYTE*)pProc->threads[i].tebBlock + 0x400);
            if (tlsArr[0]) FreeMemory((void*)tlsArr[0]);
            FreeMemory(pProc->threads[i].tebBlock);
            pProc->threads[i].tebBlock = NULL;
        }
        pProc->threads[i].used = FALSE;
    }

    if (pProc->isPE32)
    {
        WoW64_FreeThreadBlock(pProc->mainTebBlock);
        pProc->mainTebBlock = NULL;
    }
    else if (pProc->mainTebBlock)
    {
        QWORD* tlsArr = (QWORD*)((BYTE*)pProc->mainTebBlock + 0x400);
        if (tlsArr[0]) FreeMemory((void*)tlsArr[0]);
        FreeMemory(pProc->mainTebBlock);
        pProc->mainTebBlock = NULL;
    }

    Win32_CleanupDirectX(pProc);
    WoW64_CleanupProcess(pProc);

    for (i = 0; i < WIN32_MAX_MAPPINGS; i++)
    {
        if (pProc->mappings[i].used && pProc->mappings[i].ownedBuffer && pProc->mappings[i].viewPtr)
            FreeMemory(pProc->mappings[i].viewPtr);
        pProc->mappings[i].used = FALSE;
    }

    pe_free_dlls(pProc);
    for (i = 0; i < pProc->vmemCount; i++)
        if (pProc->vmem[i]) FreeMemory(pProc->vmem[i]);
    if (pProc->vmem) FreeMemory(pProc->vmem);
    pProc->vmem = NULL;
    pProc->vmemCount = 0;

    if (pProc->conWinId != WINDOW_INVALIDID && pProc->conWinId != 0)
    {
        DeleteWindow(pProc->conWinId);
        pProc->conWinId = WINDOW_INVALIDID;
    }

    if (pProc->rawAlloc)
    {
        FreeMemory(pProc->rawAlloc);
        pProc->rawAlloc = NULL;
        pProc->imageBase = NULL;
    }

    if (pProc->capture) capture_release(pProc->capture, pProc->dwExitCode, TRUE);
    pProc->used = FALSE;
    FreeMemory(pProc);
}

/**
 *  프로그램 정리를 한 번만 하기
 *
 *  기능   : 두 태스크가 같은 프로그램을 동시에 정리하면 메모리를 두 번 돌려주게 되므로, 먼저 온 쪽만 정리하고 나중에 온 쪽은
 *           끝나기를 기다린다(정리하는 쪽이 그 태스크를 끝낸다).
 *  입력   : pProc (WIN32_PROCESS*) - 끝낼 프로그램
 *  출력   : pProc (WIN32_PROCESS*) - 끝낼 프로그램
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Win32_CleanupProcess()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_RedirectToCrashExit() → (콜백) Win32_CrashExitThunk() → Win32_CleanupProcess()
 *  호출하는 곳 : Win32_TaskTrampoline(), Win32_CrashExitThunk(), Win32_ExecutePEWithError(), w32_ReadConsoleA(), w32_ExitProcess()
 *  호출하는 함수 : Sleep(), win32_free_process()
 */
void Win32_CleanupProcess(WIN32_PROCESS* pProc)
{
    if (!pProc) return;
    // Two threads can leave at once, or the task manager ends the program while it leaves:
    // the first one frees it and ends the others
    if (__atomic_exchange_n(&pProc->bCleaning, TRUE, __ATOMIC_ACQ_REL))
        while (1) Sleep(100);
    win32_free_process(pProc);
}

/**
 *  태스크가 속한 프로그램을 스레드, 창, 메모리까지 통째로 끝내기
 *
 *  기능   : 작업 관리자나 kill 명령이 쓴다.
 *  입력   : tid (QWORD) - 태스크 ID(주 태스크나 스레드 중 하나)
 *  반환   : BOOL - 프로그램에 속한 태스크였으면 TRUE. 커널 태스크이면 FALSE(부른 쪽이 태스크 하나만 끝내야 한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_KillTask() → Win32_KillProcessOfTask()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] KillTask() → Win32_KillProcessOfTask()
 *  호출하는 곳 : KillTask(), w32_JG_KillTask()
 *  호출하는 함수 : Win32_GetCurrentProcess(), Lock(), LockForSpinLock(), UnlockForSpinLock(), Unlock(), DebugLog_Write(), win32_free_process()
 */
BOOL Win32_KillProcessOfTask(QWORD tid)
{
    WIN32_PROCESS *self = Win32_GetCurrentProcess(), *p = NULL;
    int i, t;
    BOOL first = FALSE;

    Lock(&gs_stWin32LaunchMutex);
    LockForSpinLock(&gs_stWin32ProcLock);
    for (i = 0; i < WIN32_MAX_PROCS && !p; i++)
    {
        WIN32_PROCESS* q = gs_apWin32Procs[i];
        if (!q || !q->used) continue;
        if (q->qwTaskID == tid) p = q;
        for (t = 0; t < WIN32_MAX_THREADS && !p; t++)
            if (q->threads[t].used && !q->threads[t].exited && q->threads[t].qwTaskID == tid) p = q;
    }
    if (p && p != self) first = !__atomic_exchange_n(&p->bCleaning, TRUE, __ATOMIC_ACQ_REL);
    UnlockForSpinLock(&gs_stWin32ProcLock);
    Unlock(&gs_stWin32LaunchMutex);
    if (!p) return FALSE;
    if (first)
    {
        DebugLog_Write("WIN32", "KILL exe='%s' task=0x%Q", p->exePath, tid);
        p->dwExitCode = 1;
        p->bExited = TRUE;
        win32_free_process(p);
    }
    return TRUE;
}

// ============================================================================
// MS x64 ABI Entry Trampoline
// ============================================================================
/**
 *  Windows 방식 호출 규약으로 프로그램의 시작 함수 부르기
 *
 *  기능   : 스택을 16바이트에 맞추고 32바이트의 shadow space를 만든 뒤 RCX = 인스턴스, RDX = 0, R8 = 명령줄, R9 = 1(보이기)로
 *           부른다. 콘솔 프로그램은 이 값들을 쓰지 않으므로 같은 방법으로 불러도 된다.
 *  입력   : pEntry (void*) - 시작 함수의 주소
 *           hInstance (void*) - 이미지의 시작 주소
 *           lpCmdLine (const char*) - 명령줄
 *  반환   : DWORD - 프로그램이 돌려준 종료 코드
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → (태스크) Win32_TaskTrampoline() → CallPEEntryPointMSABI()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] WinExecCmd() → Win32_ExecutePE() → Win32_ExecutePEWithError() → (태스크) Win32_TaskTrampoline() → CallPEEntryPointMSABI()
 *  호출하는 곳 : Win32_TaskTrampoline()
 */
static DWORD CallPEEntryPointMSABI(void* pEntry, void* hInstance, const char* lpCmdLine)
{
    DWORD dwRet = 0;
    __asm__ volatile (
        "push %%rbp\n\t"
        "mov %%rsp, %%rbp\n\t"
        "and $-16, %%rsp\n\t"
        "sub $32, %%rsp\n\t"
        "mov %2, %%rcx\n\t"
        "xor %%rdx, %%rdx\n\t"
        "mov %3, %%r8\n\t"
        "mov $1, %%r9d\n\t"
        "call *%1\n\t"
        "mov %%rbp, %%rsp\n\t"
        "pop %%rbp\n\t"
        : "=a"(dwRet)
        : "r"(pEntry), "r"(hInstance), "r"(lpCmdLine)
        : "rcx", "rdx", "r8", "r9", "r10", "r11", "memory"
    );
    return dwRet;
}

/**
 *  끝난 콘솔 프로그램의 창이 닫힐 때까지 기다리기
 *
 *  기능   : "끝났다"는 글을 쓰고, 사용자가 창을 닫거나 Esc를 누를 때까지 기다린다. 결과를 읽을 시간을 주기 위한 것이다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → (태스크) Win32_TaskTrampoline() → Win32_WaitConsoleWindowClose()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] WinExecCmd() → Win32_ExecutePE() → Win32_ExecutePEWithError() → (태스크) Win32_TaskTrampoline() → Win32_WaitConsoleWindowClose()
 *  호출하는 곳 : Win32_TaskTrampoline()
 *  호출하는 함수 : sprintf(), Win32_ConsoleWrite(), strlen(), ReceiveEventFromWindowQueue(), Sleep()
 */
static void Win32_WaitConsoleWindowClose(WIN32_PROCESS* pProc)
{
    if (!pProc || !pProc->guiConsoleMode) return;
    if (pProc->conWinId == WINDOW_INVALIDID || pProc->conWinId == 0) return;

    char footer[96];
    sprintf(footer, "\n[Process exited (code %d) - Close window or press ESC]\n", (int)pProc->dwExitCode);
    Win32_ConsoleWrite(pProc, footer, (DWORD)strlen(footer));

    EVENT stEvent;
    while (1)
    {
        if (ReceiveEventFromWindowQueue(pProc->conWinId, &stEvent) == FALSE)
        {
            Sleep(10);
            continue;
        }
        if (stEvent.qwType == EVENT_WINDOW_CLOSE) break;
        if (stEvent.qwType == EVENT_KEY_DOWN && stEvent.stKeyEvent.bASCIICode == KEY_ESC) break;
    }
}

/**
 *  Windows 프로그램 태스크의 시작 함수
 *
 *  기능   : gs_pPendingLaunch에서 자기 프로그램을 받아(받고 나면 비워서 다음 실행을 허락한다) 태스크 ID를 적고, 64비트이면
 *           TEB를 만들고 DllMain과 TLS 콜백을 부른 뒤 시작 함수를 부른다. 32비트이면 WoW64_RunEntry32()로 넘긴다.
 *           시작 함수가 돌아오면 종료 코드를 적고 정리한 뒤 태스크를 끝낸다.
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32_ExecutePE() → Win32_ExecutePEWithError() → CreateTaskWithStack() → (새 태스크) Win32_TaskTrampoline()
 *           → CallPEEntryPointMSABI() → 프로그램의 시작 함수
 *  호출하는 곳 : Win32_ExecutePEWithError()(주소를 넘김)
 *  호출하는 함수 : ExitTask(), SetInterruptFlag(), GetRunningTask(), GetAPICID(), DebugLog_SetStage(), DebugLog_Write(), Win32_SetupThreadTEB(), Win32_RunDllInits(), Win32_EnsureConsoleWindow(), WoW64_RunEntry32() 외 4개
 */
static void Win32_TaskTrampoline(void)
{
    WIN32_PROCESS* pProc = __atomic_load_n(&gs_pPendingLaunch, __ATOMIC_ACQUIRE);
    if (!pProc) { ExitTask(); return; }

    TCB* selfTask = NULL;
    {
        BOOL bPrevInt = SetInterruptFlag(FALSE);
        selfTask = GetRunningTask(GetAPICID());
        pProc->qwTaskID = selfTask ? selfTask->stLink.qwID : 0;
        SetInterruptFlag(bPrevInt);
    }
    __atomic_store_n(&gs_pPendingLaunch, NULL, __ATOMIC_RELEASE);

    DebugLog_SetStage("WIN32:run", pProc->exePath);
    DebugLog_Write("WIN32", "ENTER exe='%s' task=0x%Q pe32=%d base=0x%Q entry=0x%Q",
                   pProc->exePath, pProc->qwTaskID, pProc->isPE32 ? 1 : 0,
                   (QWORD)pProc->imageBase, (QWORD)pProc->entryPoint);

    if (!pProc->isPE32 && selfTask)
    {
        Win32_SetupThreadTEB(pProc, selfTask, pProc->qwTaskID, pProc->qwTaskID, &pProc->mainTebBlock);
        Win32_RunDllInits(pProc);
        if (pProc->peTlsCallbacksRva)
        {
            QWORD* cbs = (QWORD*)pProc->peTlsCallbacksRva;
            for (int ci = 0; ci < 32 && cbs[ci] != 0; ci++)
            {
                typedef void (WIN32_ABI *TLS_CB)(void*, DWORD, void*);
                ((TLS_CB)cbs[ci])(pProc->imageBase, 1 /*DLL_PROCESS_ATTACH*/, NULL);
            }
        }
    }

    if (pProc->guiConsoleMode && pProc->subsystem == IMAGE_SUBSYSTEM_WINDOWS_CUI)
        Win32_EnsureConsoleWindow(pProc);

    DWORD ret = pProc->isPE32
        ? WoW64_RunEntry32(pProc)
        : CallPEEntryPointMSABI(pProc->entryPoint, pProc->imageBase, pProc->cmdLine);
    if (selfTask)
        Win32_FreeThreadTEB(selfTask, &pProc->mainTebBlock);
    pProc->dwExitCode = ret;
    pProc->bExited = TRUE;

    DebugLog_Write("WIN32", "RETURN exe='%s' exit=%u", pProc->exePath, ret);

    if (pProc->guiConsoleMode && pProc->conWinId != WINDOW_INVALIDID && pProc->conWinId != 0)
        Win32_WaitConsoleWindowClose(pProc);

    Win32_CleanupProcess(pProc);
    ExitTask();
}

// ============================================================================
// 앱 예외 복구: 앱의 코드에서 난 예외이면 그 앱만 종료한다
// ============================================================================
static const char* win32_path_basename(const char* path);
static struct { QWORD taskId; int vector; QWORD rip; QWORD address; } gs_crashInfo[WIN32_MAX_PROCS];

/**
 *  주소가 Windows 프로그램이나 그 DLL 안인지 확인
 *
 *  입력   : addr (QWORD) - 확인할 주소
 *  반환   : BOOL - 성공하면 TRUE, 실패하면 FALSE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_CanRecoverCrash() → crash_in_pe_image()
 *  호출하는 곳 : Win32_CanRecoverCrash()
 *  호출하는 함수 : Win32_ResolveAddress()
 */
static BOOL crash_in_pe_image(QWORD addr)
{
    char name[16];
    return Win32_ResolveAddress(addr, name, sizeof(name));
}

/**
 *  앱이 직접 부르는 메모리/문자열 함수 (잠금을 쓰지 않는다)
 *
 *  입력   : addr (QWORD) - 확인할 주소
 *  반환   : BOOL - 그런 함수 안이면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_CanRecoverCrash() → crash_is_crt_wrapper()
 *  호출하는 곳 : Win32_CanRecoverCrash()
 *  호출하는 함수 : DebugLog_KernelFunctionStart(), DebugLog_ResolveSymbol(), memcmp()
 */
static BOOL crash_is_crt_wrapper(QWORD addr)
{
    char name[48];
    if (DebugLog_KernelFunctionStart(addr) == 0) return FALSE;
    DebugLog_ResolveSymbol(addr, name, sizeof(name));
    return (memcmp(name, "w32_mem", 7) == 0 ||
            (memcmp(name, "w32_str", 7) == 0 && memcmp(name, "w32_stricmp", 11) != 0)) ? TRUE : FALSE;
}

/**
 *  예외를 "프로그램 하나 끝내기"로 넘겨도 되는지 판단
 *
 *  기능   : 디버그, NMI, 더블 폴트, 머신 체크는 넘기지 않는다. 인터럽트가 꺼져 있었거나 커널 코드 안에서 났으면 잠금을 쥐고 있을 수
 *           있으므로 넘기지 않는다. 프로그램의 코드이거나, 프로그램이 직접 부른 메모리/문자열 함수 안이거나, 잘못된 함수 주소를
 *           부른 경우만 넘긴다.
 *  입력   : vector (int) - 예외 번호
 *           r (const CRASH_REGS*) - 예외가 났을 때의 레지스터
 *  반환   : BOOL - 프로그램만 끝내면 되면 TRUE, 커널 문제라서 멈춰야 하면 FALSE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_CanRecoverCrash()
 *  호출하는 곳 : CommonExceptionHandler()
 *  호출하는 함수 : crash_in_pe_image(), DebugLog_KernelFunctionStart(), CrashDump_TopOfStack(), crash_is_crt_wrapper(), CrashDump_SureCaller(), Win32_GetCurrentProcess()
 */
BOOL Win32_CanRecoverCrash(int vector, const CRASH_REGS* r)
{
    // NMI, 더블 폴트, 머신 체크는 앱 하나의 문제가 아니다
    if (vector == 1 || vector == 2 || vector == 8 || vector == 18) return FALSE;
    // 인터럽트를 끈 상태라면 커널의 임계 영역 안이다
    // [비트] RFLAGS 비트 9(IF)가 0이면 인터럽트를 끈 채 돌던 코드이므로 커널의 임계 영역으로 본다
    if (!gs_bWin32Inited || (r->rflags & 0x200) == 0) return FALSE;

    BOOL inApp = crash_in_pe_image(r->rip);
    if (!inApp && DebugLog_KernelFunctionStart(r->rip) == 0)
        inApp = crash_in_pe_image(CrashDump_TopOfStack(r));         // 앱이 잘못된 함수 포인터를 호출했다
    if (!inApp)
        inApp = crash_is_crt_wrapper(r->rip) || crash_is_crt_wrapper(CrashDump_SureCaller(r));
    if (!inApp) return FALSE;                                       // 커널 코드: 잠금을 쥐고 있을 수 있다

    // 여기까지 오면 이 코어는 커널 스핀락을 쥐고 있지 않으므로 프로세스 목록을 잠가도 된다
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    return (p && !p->bExited) ? TRUE : FALSE;                       // 종료 처리 중에 또 난 예외는 복구하지 않는다
}

/**
 *  잘못된 동작을 한 프로그램을 끝내는 함수
 *
 *  기능   : 예외 처리기가 돌아가면 이 함수부터 실행된다. FPU 상태를 처음으로 되돌리고, 저장하지 않은 파일은 원래 파일을 망치지 않도록
 *           버린 뒤, 어디에서 무슨 예외가 났는지 창으로 알리고 프로그램을 정리한다. 돌아가지 않는다.
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 예외 핸들러 → CommonExceptionHandler → Win32_RedirectToCrashExit(돌아갈 주소를 바꿈) → IRETQ → Win32_CrashExitThunk
 *  호출하는 곳 : Win32_RedirectToCrashExit()(주소를 넘김)
 *  호출하는 함수 : Win32_GetCurrentProcess(), Win32_ResolveGUIImport(), GetRunningTask(), GetAPICID(), DebugLog_ResolveSymbol(), sprintf(), DebugLog_Write(), win32_path_basename(), Win32_CleanupProcess(), ExitTask(), Sleep()
 */
static void Win32_CrashExitThunk(void)
{
    static const DWORD kDefaultMXCSR = 0x1F80;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    __asm__ volatile("fninit; ldmxcsr %0" : : "m"(kDefaultMXCSR));
    if (pProc)
    {
        typedef int (WIN32_ABI *MESSAGEBOXA)(void*, const char*, const char*, DWORD);
        MESSAGEBOXA pfnMessageBox = (MESSAGEBOXA)Win32_ResolveGUIImport("MessageBoxA");
        char text[256], where[64] = "unknown", what[64] = "";
        int vector = 14, i;

        pProc->bExited = TRUE;
        for (i = 0; i < WIN32_MAX_PROCS; i++)
        {
            if (gs_crashInfo[i].taskId == 0 || gs_crashInfo[i].taskId != GetRunningTask(GetAPICID())->stLink.qwID)
                continue;
            vector = gs_crashInfo[i].vector;
            DebugLog_ResolveSymbol(gs_crashInfo[i].rip, where, sizeof(where));
            if (vector == 14) sprintf(what, "Bad address 0x%Q", gs_crashInfo[i].address);
            else sprintf(what, "Exception #%d", vector);
            gs_crashInfo[i].taskId = 0;
        }

        // 쓰다 만 내용으로 원래 파일을 덮어쓰지 않는다 (정리 과정은 dirty 파일을 저장한다)
        for (i = 0; i < WIN32_MAX_FILES; i++)
        {
            if (pProc->files[i].used && pProc->files[i].dirty)
            {
                DebugLog_Write("CRASH", "Discarded unsaved write: %.200s", pProc->files[i].path);
                pProc->files[i].dirty = FALSE;
            }
        }

        if (pProc->capture)                     // 실행한 프로그램에 알린다. 창은 띄우지 않는다
        {
            sprintf(text, "\n[crashed: %.40s at %.60s]\n", what, where);
            Win32_ConsoleWrite(pProc, text, (DWORD)strlen(text));
            pfnMessageBox = NULL;
        }
        else
        {
            char kr[96];
            sprintf(kr, "%.30s이(가) 멈췄습니다. 누르면 AI 비서가 기록을 살핍니다.", win32_path_basename(pProc->exePath));
            Notify_Post("프로그램 오류", kr, "jgai.exe --log", WINDOW_INVALIDID);
        }
        sprintf(text, "%.30s stopped.\n%.40s\nat %.38s\nDetails: %s", win32_path_basename(pProc->exePath),
                what, where, DEBUGLOG_FILENAME);
        if (pfnMessageBox) pfnMessageBox(NULL, text, "Application Error", 0x10);

        pProc->dwExitCode = 0xC0000005U;
        Win32_CleanupProcess(pProc);
    }
    ExitTask();
    while (1) Sleep(100);
}

/**
 *  iretFrame: RIP, CS, RFLAGS, RSP, SS. 예외 처리기가 돌아가면 종료 함수부터 실행된다.
 *
 *  기능   : 예외가 난 태스크의 ID, 예외 번호, 위치를 적어 두고, 예외 프레임의 돌아갈 주소를 Win32_CrashExitThunk()로 바꾼다.
 *  입력   : vector (int) - 예외 번호
 *           r (const CRASH_REGS*) - 예외가 났을 때의 레지스터
 *           iretFrame (QWORD*) - 예외 프레임. RIP, CS, RFLAGS, RSP, SS 순서의 5개 값을 새로 쓴다
 *           stackHigh (QWORD) - 태스크 스택의 위쪽 끝
 *  출력   : iretFrame (QWORD*) - 예외 프레임. RIP, CS, RFLAGS, RSP, SS 순서의 5개 값을 새로 쓴다
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_RedirectToCrashExit()
 *  호출하는 곳 : CommonExceptionHandler()
 *  호출하는 함수 : GetRunningTask(), GetAPICID(), Win32_CrashExitThunk()(주소를 넘김)
 */
void Win32_RedirectToCrashExit(int vector, const CRASH_REGS* r, QWORD* iretFrame, QWORD stackHigh)
{
    TCB* task = GetRunningTask(GetAPICID());
    int i;
    for (i = 0; i < WIN32_MAX_PROCS && task; i++)
    {
        if (gs_crashInfo[i].taskId != 0 && gs_crashInfo[i].taskId != task->stLink.qwID) continue;
        gs_crashInfo[i].taskId = task->stLink.qwID;
        gs_crashInfo[i].vector = vector;
        gs_crashInfo[i].rip = r->rip;
        gs_crashInfo[i].address = r->cr2;
        break;
    }
    iretFrame[0] = (QWORD)Win32_CrashExitThunk;
    iretFrame[1] = 0x08;                                            // 32비트 앱이었어도 64비트 커널 코드로
    // [비트] RFLAGS 비트 9(IF)를 켜고 비트 8(TF 한 단계 실행), 10(DF 방향), 14(NT), 16(RF), 18(AC 정렬 검사)을 끈다
    iretFrame[2] = (r->rflags | 0x200ULL) & ~(0x100ULL | 0x400ULL | 0x4000ULL | 0x10000ULL | 0x40000ULL);
    // [비트] 16바이트 경계로 내린 뒤 8을 뺀다. CALL로 들어온 함수처럼 스택이 "16의 배수 - 8"이 되게 하는 것이다
    iretFrame[3] = ((stackHigh - 256) & ~15ULL) - 8;                // 돌아갈 일이 없으므로 스택을 처음부터 쓴다
    iretFrame[4] = 0x10;
}

/**
 *  실행하지 못한 까닭을 남기고 알리기
 *
 *  기능   : 로그에 쓰고 error에 담는다. 콘솔 셸에서 실행했으면 콘솔에도 출력하고, 아니면 "시작하는 중" 표시를 지운다.
 *  입력   : errorSize (int) - 버퍼의 크기
 *           shell (BOOL) - 콘솔 셸에서 실행했는지
 *           message (const char*) - 오류 글
 *  출력   : error (char*) - 오류 글을 받을 버퍼(NULL 가능)
 *  반환   : BOOL - 항상 FALSE. 부른 쪽이 그대로 돌려주면 된다
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → pe_launch_error()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] WinExecCmd() → Win32_ExecutePE() → Win32_ExecutePEWithError() → pe_launch_error()
 *  호출하는 곳 : Win32_ExecutePEWithError()
 *  호출하는 함수 : pe_copy_text(), DebugLog_Write(), DebugLog_Flush(), Panel_ProgramStarting(), printf()
 */
static BOOL pe_launch_error(char* error, int errorSize, BOOL shell, const char* message)
{
    pe_copy_text(error, errorSize, message);
    DebugLog_Write("WIN32", "LAUNCH_ERR msg='%s'", message ? message : "");
    DebugLog_Flush();
    if (!shell) Panel_ProgramStarting(NULL);
    if (shell) printf("[Win32] %s\n", message);
    return FALSE;
}

/**
 *  Windows 프로그램 실행
 *
 *  기능   : Win32_ExecutePEWithError()에서 오류 글을 뺀 것이다.
 *  입력   : path (const char*) - 실행 파일의 경로
 *           args (const char*) - 명령줄 인자
 *           syncShell (BOOL) - TRUE이면 콘솔 셸에서 실행한 것이다. 콘솔 프로그램은 끝날 때까지 기다린다
 *  반환   : BOOL - 성공하면 TRUE, 실패하면 FALSE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] WinExecCmd() → Win32_ExecutePE()
 *  호출하는 곳 : WinExecCmd(), LaunchTask(), w32_ShellExecuteA()
 *  호출하는 함수 : Win32_ExecutePEWithError()
 */
BOOL Win32_ExecutePE(const char* path, const char* args, BOOL syncShell)
{
    return Win32_ExecutePEWithError(path, args, syncShell, NULL, 0);
}

/**
 *  Windows 프로그램을 읽어 태스크로 실행하고, 실패하면 까닭을 알려 주기
 *
 *  기능   : 파일 크기(64MB 이하)를 확인하고 읽은 뒤, 32비트이면 WoW64_LoadPE32(), 64비트이면 pe_map_and_bind()로 올린다. 64비트
 *           프로그램이 커널에 없는 함수를 쓰면 DLL을 내리고 jgrt.dll을 올린 뒤 한 번 더 이어 본다. 그다음 명령줄과 콘솔 방식을
 *           정하고 태스크를 만든다. 한 번에 하나만 시작하도록 gs_stWin32LaunchMutex를 잡고, 새 태스크가 자기 프로그램을 받아 갈
 *           때까지 기다린다.
 *  입력   : szVfsPath (const char*) - 실행 파일의 경로(예: "D:/WinApps/calc.exe")
 *           szArgs (const char*) - 명령줄 인자
 *           bSyncShell (BOOL) - TRUE이면 콘솔 셸에서 실행한 것이다. 콘솔 프로그램은 끝날 때까지 기다린다
 *           errorSize (int) - error 버퍼의 크기
 *  출력   : error (char*) - 실패한 까닭
 *  반환   : BOOL - 태스크를 만들었으면 TRUE
 *  콜스택 : 바탕화면/시작 메뉴 → Panel_LaunchWinApp() → (새 태스크) LaunchTask() → Win32_ExecutePE() → Win32_ExecutePEWithError()
 *           콘솔 "winexec" 명령 → WinExecCmd() → Win32_ExecutePE() → Win32_ExecutePEWithError()
 *           파일 탐색기에서 열기 → FileExplorer.c → Win32_ExecutePEWithError()
 *  호출하는 곳 : Win32_ExecutePE(), fe_open_with(), fe_exe_launch_task(), jg_async_launch_task()
 *  호출하는 함수 : pe_copy_text(), Win32_InitSubsystem(), pe_launch_error(), Panel_ProgramStarting(), DebugLog_SetStage(), DebugLog_Write(), DebugLog_Flush(), VFS_GetFileSize(), AllocateMemory(), VFS_ReadFile() 외 22개
 */
BOOL Win32_ExecutePEWithError(const char* szVfsPath, const char* szArgs, BOOL bSyncShell,
                             char* error, int errorSize)
{
    return pe_execute(szVfsPath, szArgs, bSyncShell, error, errorSize, NULL, NULL);
}

/**
 *  Win32_ExecutePEWithError()의 본문. 콘솔 출력을 모을 곳을 함께 받는다
 *
 *  입력   : szVfsPath, szArgs, bSyncShell, errorSize - Win32_ExecutePEWithError()와 같다
 *           capture (WIN32_CAPTURE*) - 콘솔 창 대신 출력을 모을 곳. 없으면 NULL. 성공하면 참조 하나를 프로그램이 갖는다
 *  출력   : error (char*) - 실패한 까닭
 *           taskId (QWORD*) - 만든 태스크의 번호. 필요 없으면 NULL
 *  반환   : BOOL - 태스크를 만들었으면 TRUE
 *  콜스택 : (여러 곳) → Win32_ExecutePEWithError() → pe_execute()
 *           Win32 앱 → [gs_vWin32Exports] w32_JG_RunCapture() → Win32_RunCapture() → pe_execute()
 *  호출하는 곳 : Win32_ExecutePEWithError(), Win32_RunCapture()
 */
static BOOL pe_execute(const char* szVfsPath, const char* szArgs, BOOL bSyncShell,
                       char* error, int errorSize, WIN32_CAPTURE* capture, QWORD* taskId)
{
    pe_copy_text(error, errorSize, "");
    Win32_InitSubsystem();
    if (!szVfsPath || !szVfsPath[0]) return pe_launch_error(error, errorSize, bSyncShell, "No executable path");
    if (!bSyncShell && !capture) Panel_ProgramStarting(szVfsPath);

    DebugLog_SetStage("WIN32:load", szVfsPath);
    DebugLog_Write("WIN32", "LAUNCH_BEGIN path='%s' sync=%d", szVfsPath, bSyncShell ? 1 : 0);
    DebugLog_Flush();

    QWORD peDiskSz = VFS_GetFileSize(szVfsPath);
    const QWORD MAX_PE_FILE_SIZE = 64ULL * 1024 * 1024;
    if (peDiskSz < sizeof(IMAGE_DOS_HEADER) || peDiskSz > MAX_PE_FILE_SIZE)
        return pe_launch_error(error, errorSize, bSyncShell, "Executable file missing or exceeds 64MB limit");

    BYTE* pbFile = (BYTE*)AllocateMemory(peDiskSz + 64);
    if (!pbFile) return pe_launch_error(error, errorSize, bSyncShell, "Cannot allocate executable buffer");

    DebugLog_Write("WIN32", "READ_START sz=%Q buf=0x%Q", peDiskSz, (QWORD)pbFile);
    QWORD qwFileSize = 0;
    if (!VFS_ReadFile(szVfsPath, pbFile, peDiskSz, &qwFileSize) || qwFileSize < sizeof(IMAGE_DOS_HEADER))
    {
        FreeMemory(pbFile);
        return pe_launch_error(error, errorSize, bSyncShell, "Cannot read executable or file is too short");
    }
    DebugLog_Write("WIN32", "READ_OK sz=%Q", qwFileSize);
    DebugLog_Flush();

    WIN32_PROCESS* pProc = (WIN32_PROCESS*)AllocateMemory(sizeof(WIN32_PROCESS));
    if (!pProc)
    {
        FreeMemory(pbFile);
        return pe_launch_error(error, errorSize, bSyncShell, "Cannot allocate Win32 process");
    }
    memset(pProc, 0, sizeof(WIN32_PROCESS));
    pProc->used = TRUE;
    pProc->conWinId = WINDOW_INVALIDID;

    // Set initial current directory from exe path
    int plen = (int)strlen(szVfsPath);
    if (plen >= (int)sizeof(pProc->exePath)) plen = (int)sizeof(pProc->exePath) - 1;
    memcpy(pProc->exePath, szVfsPath, plen);
    pProc->exePath[plen] = '\0';

    int lastSlash = -1, k;
    for (k = 0; pProc->exePath[k]; k++)
        if (pProc->exePath[k] == '/' || pProc->exePath[k] == '\\') lastSlash = k;
    if (lastSlash >= 0)
    {
        memcpy(pProc->curDir, pProc->exePath, lastSlash + 1);
        pProc->curDir[lastSlash + 1] = '\0';
    }
    else
    {
        strcpy(pProc->curDir, "C:/");
    }

    BYTE* imageBase = NULL;
    void* rawAlloc = NULL;
    DWORD imageSize = 0, entryRva = 0;
    WORD subsystem = 0;
    if (WoW64_IsPE32File(pbFile, qwFileSize))
    {
        if (!WoW64_LoadPE32(pbFile, qwFileSize, pProc, bSyncShell))
        {
            pe_launch_error(error, errorSize, bSyncShell,
                            pProc->loadError[0] ? pProc->loadError : "PE32 image mapping or WoW64 setup failed");
            WoW64_CleanupProcess(pProc);
            FreeMemory(pbFile);
            FreeMemory(pProc);
            return FALSE;
        }
        subsystem = pProc->subsystem;
    }
    else
    {
        BOOL bound = pe_map_and_bind(pbFile, qwFileSize, &imageBase, &rawAlloc, &imageSize, &entryRva, &subsystem, pProc, TRUE);
        if (!bound && pProc->loadError[0])
        {
            // 커널에 없는 함수를 쓰는 프로그램: jgrt.dll과 함께 처음부터 다시 연결한다
            char firstError[128];
            memcpy(firstError, pProc->loadError, sizeof(firstError));
            pe_free_dlls(pProc);
            pProc->loadError[0] = '\0';
            if (pe_load_jgrt(pProc))
            {
                DebugLog_Write("WIN32", "JGRT path='%s' because '%s'", szVfsPath, firstError);
                bound = pe_map_and_bind(pbFile, qwFileSize, &imageBase, &rawAlloc, &imageSize, &entryRva, &subsystem, pProc, TRUE);
            }
            else memcpy(pProc->loadError, firstError, sizeof(firstError));
            if (!bound) pe_free_dlls(pProc);
        }
        if (!bound)
        {
            pe_launch_error(error, errorSize, bSyncShell,
                            pProc->loadError[0] ? pProc->loadError : "Invalid or unsupported PE executable");
            FreeMemory(pbFile);
            FreeMemory(pProc);
            return FALSE;
        }
        pProc->imageBase  = imageBase;
        pProc->rawAlloc   = rawAlloc;
        pProc->imageSize  = imageSize;
        pProc->entryPoint = imageBase + entryRva;
        pProc->subsystem  = subsystem;
        DebugLog_Write("WIN32", "MAP_OK base=0x%Q sz=%u", (QWORD)imageBase, imageSize);
    }
    FreeMemory(pbFile);

    pProc->guiConsoleMode = (!bSyncShell) ? TRUE : FALSE;

    int cmdLen = 0;
    for (const char* c = szVfsPath; *c && cmdLen < (int)sizeof(pProc->cmdLine) - 2; c++) pProc->cmdLine[cmdLen++] = *c;
    if (szArgs && szArgs[0])
    {
        pProc->cmdLine[cmdLen++] = ' ';
        for (const char* c = szArgs; *c && cmdLen < (int)sizeof(pProc->cmdLine) - 1; c++) pProc->cmdLine[cmdLen++] = *c;
    }
    pProc->cmdLine[cmdLen] = '\0';

    Win32_AsciiToWide(pProc->cmdLine, pProc->cmdLineW,
                      (int)(sizeof(pProc->cmdLineW) / sizeof(pProc->cmdLineW[0])));

    const char* baseName = (lastSlash >= 0) ? (pProc->exePath + lastSlash + 1) : pProc->exePath;
    sprintf(pProc->conTitle, "Win32 Console - %s", baseName);

    // [FIX] 슬롯 검색/등록을 런치 뮤텍스 + 스핀락 안에서 수행 (동시 실행/조회 경합 방지)
    int slot = -1, i;
    Lock(&gs_stWin32LaunchMutex);
    LockForSpinLock(&gs_stWin32ProcLock);
    for (i = 0; i < WIN32_MAX_PROCS; i++)
    {
        if (gs_apWin32Procs[i] == NULL) { gs_apWin32Procs[i] = pProc; slot = i; break; }
    }
    UnlockForSpinLock(&gs_stWin32ProcLock);
    if (slot < 0)
    {
        Unlock(&gs_stWin32LaunchMutex);
        DebugLog_Write("WIN32", "LAUNCH_FAIL_MAXPROCS path='%s'", szVfsPath);
        Win32_CleanupProcess(pProc);
        return pe_launch_error(error, errorSize, bSyncShell, "Too many concurrent Win32 processes");
    }

    pProc->capture = capture;
    __atomic_store_n(&gs_pPendingLaunch, pProc, __ATOMIC_RELEASE);
    // Win32 앱은 독립 프로세스(TASK_FLAGS_PROCESS)로 생성해 파일 탐색기를 닫아도
    // 실행 중인 Win32 앱이 뮤텍스를 쥔 채 강제 종료되지 않도록 보호한다.
    // 스택은 exe가 요청한 만큼(1MB가 보통) 주되 256KB와 8MB 사이로 한다
    QWORD stackSize = pProc->mainStack > 8 * 1024 * 1024 ? 8 * 1024 * 1024 : pProc->mainStack;
    if (stackSize < (pProc->useJgrt ? 1024 * 1024 : 256 * 1024)) stackSize = pProc->useJgrt ? 1024 * 1024 : 256 * 1024;
    // [비트] 프로세스로 만들고 우선순위를 낮게(LOW) 한다
    TCB* pTask = CreateTaskWithStack(TASK_FLAGS_LOW | TASK_FLAGS_PROCESS, 0, 0,
                            (QWORD)Win32_TaskTrampoline, TASK_LOADBALANCINGID, stackSize);
    if (!pTask)
    {
        __atomic_store_n(&gs_pPendingLaunch, NULL, __ATOMIC_RELEASE);
        Unlock(&gs_stWin32LaunchMutex);
        DebugLog_Write("WIN32", "LAUNCH_FAIL_CREATETASK path='%s'", szVfsPath);
        pProc->capture = NULL;              // 실행하지 못했으니 참조는 부른 쪽에 남는다
        Win32_CleanupProcess(pProc);
        return pe_launch_error(error, errorSize, bSyncShell, "Cannot create Win32 task");
    }
    if (taskId) *taskId = pTask->stLink.qwID;
    {
        QWORD waitStart = GetTickCount();
        while (__atomic_load_n(&gs_pPendingLaunch, __ATOMIC_ACQUIRE) != NULL)
        {
            if (GetTickCount() - waitStart >= 5000)
            {
                DebugLog_Write("WIN32", "LAUNCH_HANDSHAKE_TIMEOUT path='%s' task=0x%Q",
                               szVfsPath, pTask->stLink.qwID);
                __atomic_store_n(&gs_pPendingLaunch, NULL, __ATOMIC_RELEASE);
                break;
            }
            Sleep(2);
        }
    }
    Unlock(&gs_stWin32LaunchMutex);
    DebugLog_Write("WIN32", "LAUNCH_OK path='%s' slot=%d pe32=%d subsys=%u",
                   szVfsPath, slot, pProc->isPE32 ? 1 : 0, (DWORD)subsystem);
    DebugLog_Flush();

    if (bSyncShell && subsystem == IMAGE_SUBSYSTEM_WINDOWS_CUI)
    {
        while (gs_apWin32Procs[slot] == pProc && !pProc->bExited)
            Sleep(5);
    }
    return TRUE;
}

/**
 *  경로에서 파일 이름만 얻기
 *
 *  입력   : path (const char*) - 경로
 *  반환   : const char* - 마지막 '/' 또는 '\' 다음의 주소
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_Report() → Win32_FormatActiveApps() → win32_path_basename()
 *           또는 부트로더 → START → Main() → ChangeKeyboardLED() → WaitForACKAndPutOtherScanCode() → ConvertScanCodeAndPutQueue() → DebugLog_TriggerFreezeDump() → Win32_FormatActiveApps() → win32_path_basename()
 *  호출하는 곳 : Win32_CrashExitThunk(), Win32_ResolveAddress(), Win32_FormatActiveApps()
 */
static const char* win32_path_basename(const char* path)
{
    if (!path) return "";
    const char* base = path;
    const char* p = path;
    while (*p)
    {
        if (*p == '/' || *p == '\\')
            base = p + 1;
        p++;
    }
    return base;
}

/**
 *  주소가 어느 프로그램이나 DLL 안인지 찾기
 *
 *  기능   : 예외 보고서와 CPU 표본 로그에 "이름+위치"를 적을 때 쓴다.
 *  입력   : addr (QWORD) - 확인할 주소
 *           outCap (int) - out 버퍼의 크기
 *  출력   : out (char*) - "calc.exe+0x1234" 꼴의 글
 *  반환   : BOOL - 찾았으면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_CanRecoverCrash() → crash_in_pe_image() → Win32_ResolveAddress()
 *           또는 부트로더 → START → MainForApplicationProcessor() → IdleTask() → LockForSpinLock() → DebugLog_ReportDeadlock() → DebugLog_ResolveSymbol() → Win32_ResolveAddress()
 *  호출하는 곳 : crash_in_pe_image(), cd_is_code(), DebugLog_ResolveSymbol()
 *  호출하는 함수 : sprintf(), win32_path_basename(), strlen(), memcpy()
 */
BOOL Win32_ResolveAddress(QWORD addr, char* out, int outCap)
{
    if (!out || outCap < 8 || !gs_bWin32Inited || addr == 0)
        return FALSE;

    int i, d;
    for (i = 0; i < WIN32_MAX_PROCS; i++)
    {
        WIN32_PROCESS* p = gs_apWin32Procs[i];
        if (!p || !p->used)
            continue;
        QWORD base = (QWORD)p->imageBase;
        if (base && p->imageSize > 0 && addr >= base && addr < base + (QWORD)p->imageSize)
        {
            char tmp[96];
            sprintf(tmp, "%s+0x%X", win32_path_basename(p->exePath), (DWORD)(addr - base));
            int len = (int)strlen(tmp);
            if (len >= outCap) len = outCap - 1;
            memcpy(out, tmp, len);
            out[len] = '\0';
            return TRUE;
        }
        for (d = 0; d < WIN32_MAX_DLLS; d++)
        {
            if (!p->dlls[d].used || !p->dlls[d].imageBase || p->dlls[d].imageSize == 0)
                continue;
            QWORD dbase = (QWORD)p->dlls[d].imageBase;
            if (addr >= dbase && addr < dbase + (QWORD)p->dlls[d].imageSize)
            {
                char tmp[96];
                sprintf(tmp, "%s+0x%X", p->dlls[d].name, (DWORD)(addr - dbase));
                int len = (int)strlen(tmp);
                if (len >= outCap) len = outCap - 1;
                memcpy(out, tmp, len);
                out[len] = '\0';
                return TRUE;
            }
        }
    }
    return FALSE;
}

/**
 *  실행 중인 Windows 프로그램 목록을 글자로 만들기
 *
 *  기능   : 예외 보고서와 정지 로그에 쓴다. 잠금을 기다리지 않으므로 예외 안에서도 부를 수 있다.
 *  입력   : outCap (int) - out 버퍼의 크기
 *  출력   : out (char*) - 이름을 이은 글
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_Report() → Win32_FormatActiveApps()
 *           또는 부트로더 → START → Main() → ChangeKeyboardLED() → WaitForACKAndPutOtherScanCode() → ConvertScanCodeAndPutQueue() → DebugLog_TriggerFreezeDump() → Win32_FormatActiveApps()
 *  호출하는 곳 : CrashDump_Report(), dbg_draw_freeze_banner(), DebugLog_TriggerFreezeDump()
 *  호출하는 함수 : memcpy(), sprintf(), win32_path_basename()
 */
void Win32_FormatActiveApps(char* out, int outCap)
{
    if (!out || outCap < 8)
        return;
    out[0] = '\0';
    if (!gs_bWin32Inited)
    {
        memcpy(out, "none", 5);
        return;
    }

    int pos = 0;
    int count = 0;
    int i;
    for (i = 0; i < WIN32_MAX_PROCS; i++)
    {
        WIN32_PROCESS* p = gs_apWin32Procs[i];
        if (!p || !p->used || p->bExited)
            continue;
        char item[80];
        int ilen = sprintf(item, "%s%s(0x%Q)", count ? ", " : "",
                           win32_path_basename(p->exePath), p->qwTaskID);
        if (pos + ilen >= outCap - 1)
            break;
        memcpy(out + pos, item, ilen);
        pos += ilen;
        out[pos] = '\0';
        count++;
    }
    if (count == 0)
        memcpy(out, "none", 5);
}

/**
 *  태스크가 보이는 창을 하나라도 띄웠는지
 *
 *  입력   : taskId (QWORD) - 태스크 번호
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_RunCapture() → Win32_RunCapture() → task_has_window()
 *  호출하는 곳 : Win32_RunCapture()
 *  호출하는 함수 : GetWindowListSnapshot()
 */
static BOOL task_has_window(QWORD taskId)
{
    WINDOW_SNAPSHOT win[32];
    int i, n = GetWindowListSnapshot(win, 32);
    for (i = 0; i < n; i++)
        if (win[i].qwTaskID == taskId) return TRUE;
    return FALSE;
}

/**
 *  프로그램을 실행하고 콘솔에 쓴 글과 끝난 결과 받기
 *
 *  기능   : 콘솔 창을 띄우지 않고 출력을 모은다. 창을 띄우는 프로그램이면 3초 동안 지켜본 뒤 켜 둔 채로 돌아온다. 창도 없이
 *           waitMs 안에 끝나지 않으면 프로그램을 끝낸다. 입력을 기다리는 프로그램에는 입력이 끝났다고 알린다.
 *  입력   : path (const char*) - 실행 파일의 경로
 *           args (const char*) - 명령줄 인자 (240바이트까지)
 *           cap (DWORD) - out의 크기
 *           waitMs (DWORD) - 가장 오래 기다릴 시간
 *  출력   : out (char*) - 콘솔에 쓴 글. 실행하지 못했으면 그 까닭
 *           exitCode (DWORD*) - 종료 번호. 필요 없으면 NULL
 *  반환   : int - RUNCAPTURE_ 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_RunCapture() → Win32_RunCapture()
 *  호출하는 곳 : w32_JG_RunCapture()
 *  호출하는 함수 : AllocateMemory(), pe_execute(), capture_release(), task_has_window(), Win32_KillProcessOfTask(), Sleep()
 */
int Win32_RunCapture(const char* path, const char* args, char* out, DWORD cap, DWORD waitMs, DWORD* exitCode)
{
    WIN32_CAPTURE* c;
    QWORD taskId = 0, start, seen = 0;
    int result = RUNCAPTURE_EXITED;
    DWORD i;

    if (exitCode) *exitCode = 0;
    if (!out || cap < 128) return RUNCAPTURE_FAILED;
    out[0] = '\0';
    if (!path || strlen(path) > 250 || (args && strlen(args) > 240))
    {
        pe_copy_text(out, (int)cap, "Path or arguments too long");
        return RUNCAPTURE_FAILED;
    }
    c = (WIN32_CAPTURE*)AllocateMemory(sizeof(WIN32_CAPTURE));
    if (!c) return RUNCAPTURE_FAILED;
    memset(c, 0, sizeof(*c));
    InitializeSpinLock(&c->lock);
    c->out = (char*)AllocateMemory(cap);
    if (!c->out) { FreeMemory(c); return RUNCAPTURE_FAILED; }
    c->out[0] = '\0';
    c->cap = cap;
    c->refs = 2;
    if (!pe_execute(path, args, FALSE, out, (int)cap, c, &taskId))
    {
        FreeMemory(c->out);
        FreeMemory(c);
        return RUNCAPTURE_FAILED;
    }

    start = GetTickCount();
    while (!__atomic_load_n(&c->done, __ATOMIC_ACQUIRE))
    {
        QWORD now = GetTickCount();
        Sleep(10);
        if (!seen && task_has_window(taskId)) seen = now;
        if (seen && now - seen >= 3000) { result = RUNCAPTURE_WINDOW; break; }
        if (!seen && now - start >= waitMs)
        {
            Win32_KillProcessOfTask(taskId);
            result = RUNCAPTURE_TIMEOUT;
            break;
        }
    }
    LockForSpinLock(&c->lock);
    for (i = 0; i < c->len; i++) out[i] = c->out[i];
    out[c->len] = '\0';
    UnlockForSpinLock(&c->lock);
    if (result == RUNCAPTURE_EXITED)
    {
        if (exitCode) *exitCode = c->exitCode;
        if (c->exitCode == 0xC0000005U) result = RUNCAPTURE_CRASHED;
    }
    capture_release(c, 0, FALSE);
    return result;
}
