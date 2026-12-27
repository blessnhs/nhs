#include "PELoader.h"
#include "Win32API.h"
#include "WoW64.h"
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

static WIN32_PROCESS* gs_apWin32Procs[WIN32_MAX_PROCS];
static BOOL           gs_bWin32Inited = FALSE;
static MUTEX          gs_stWin32LaunchMutex;
static SPINLOCK       gs_stWin32ProcLock;
static WIN32_PROCESS* volatile gs_pPendingLaunch = NULL;
static MUTEX          gs_stWin32ConsoleMutex;

static int w32_tolower(int c)
{
    if (c >= 'A' && c <= 'Z') return c + ('a' - 'A');
    return c;
}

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

void Win32_InitSubsystem(void)
{
    if (gs_bWin32Inited)
        return;
    MemSet(gs_apWin32Procs, 0, sizeof(gs_apWin32Procs));
    InitializeMutex(&gs_stWin32LaunchMutex);
    InitializeMutex(&gs_stWin32ConsoleMutex);
    InitializeSpinLock(&gs_stWin32ProcLock);
    gs_pPendingLaunch = NULL;
    gs_bWin32Inited = TRUE;
}

BOOL Win32_IsExeFileName(const char* szName)
{
    if (!szName) return FALSE;
    int len = (int)strlen(szName);
    if (len < 4) return FALSE;
    return (w32_stricmp(szName + len - 4, ".exe") == 0) ? TRUE : FALSE;
}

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

void Win32_PostQueueMsg(WIN32_PROCESS* pProc, const W32_MSG* msg)
{
    if (!pProc || !msg) return;
    int nextTail = (pProc->msgTail + 1) % WIN32_MSG_QUEUE_SIZE;
    if (nextTail == pProc->msgHead)
        return;
    pProc->msgQueue[pProc->msgTail] = *msg;
    pProc->msgTail = nextTail;
}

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

BOOL Win32_PopQueueMsg(WIN32_PROCESS* pProc, W32_MSG* outMsg)
{
    return Win32_PeekQueueMsg(pProc, outMsg, TRUE);
}

// ============================================================================
// PE64 Export Directory Lookup (for external .dll loading)
// ============================================================================
static BOOL pe_rva_range(DWORD rva, QWORD bytes, DWORD imageSize)
{
    return (QWORD)rva <= imageSize && bytes <= (QWORD)imageSize - rva;
}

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

void* Win32_LookupPEExportOrdinal(BYTE* imageBase, DWORD imageSize, DWORD ordinal)
{
    IMAGE_EXPORT_DIRECTORY* exp = pe_get_export_directory(imageBase, imageSize);
    if (!exp || ordinal < exp->Base) return NULL;
    return pe_export_at_index(imageBase, imageSize, exp, ordinal - exp->Base);
}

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

const char* Win32_PEString(const BYTE* image, DWORD size, QWORD rva)
{
    for (QWORD i = rva; i < size; i++)
        if (!image[i]) return (const char*)(image + rva);
    return NULL;
}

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

void Win32_SetImportError(WIN32_PROCESS* proc, const char* dll, const char* symbol, DWORD ordinal)
{
    char module[40], name[52];
    pe_copy_text(module, sizeof(module), dll);
    if (symbol)
        pe_copy_text(name, sizeof(name), symbol);
    else
        SPrintf(name, "ordinal #%d", ordinal);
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
    SPrintf(proc->loadError, "%s: %s!%s", kind, module, name);
}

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
    BYTE* imageBase = (BYTE*)(((QWORD)rawAlloc + 0xFFFULL) & ~0xFFFULL);
    MemSet(imageBase, 0, (int)sizeOfImage);

    DWORD hdrSize = pNt->OptionalHeader.SizeOfHeaders;
    if (hdrSize > qwFileSize) hdrSize = (DWORD)qwFileSize;
    if (hdrSize > sizeOfImage) hdrSize = sizeOfImage;
    MemCpy(imageBase, pbFile, (int)hdrSize);

    const IMAGE_SECTION_HEADER* pSec = (const IMAGE_SECTION_HEADER*)((const BYTE*)&pNt->OptionalHeader + pNt->FileHeader.SizeOfOptionalHeader);
    WORD s;
    for (s = 0; s < pNt->FileHeader.NumberOfSections; s++)
    {
        if (pSec[s].SizeOfRawData > 0 &&
            (QWORD)pSec[s].PointerToRawData + pSec[s].SizeOfRawData <= qwFileSize &&
            (QWORD)pSec[s].VirtualAddress + pSec[s].SizeOfRawData <= sizeOfImage)
        {
            MemCpy(imageBase + pSec[s].VirtualAddress,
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
    MemCpy(moduleName, moduleBase, moduleLen + 1);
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
    SPrintf(tryPaths[0], "%s", szDllName);
    SPrintf(tryPaths[1], "%s.dll", szDllName);
    SPrintf(tryPaths[2], "%s%s", pProc->curDir, moduleName);
    SPrintf(tryPaths[3], "D:/WinApps/%s", moduleName);
    SPrintf(tryPaths[4], "%c:/WinApps/%s", pProc->curDir[0] ? pProc->curDir[0] : 'C', moduleName);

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
    MemSet(d, 0, sizeof(WIN32_DLL_ENTRY));
    int nlen = (int)strlen(moduleName);
    if (nlen >= (int)sizeof(d->name)) nlen = (int)sizeof(d->name) - 1;
    MemCpy(d->name, moduleName, nlen);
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

// 아직 부르지 않은 DllMain을 순서대로 부른다. jgrt.dll은 다른 DLL의 런타임이므로 항상 먼저다.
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

static BOOL pe_load_jgrt(WIN32_PROCESS* pProc)
{
    pProc->useJgrt = FALSE;             // jgrt 자신은 커널 함수만 가져온다
    return Win32_LoadExternalDLL(pProc, "jgrt.dll") ? TRUE : FALSE;
}

// ============================================================================
// Built-in Win32 Console Window
// ============================================================================
#define W32_CON_WIN_W   (WIN32_CON_COLS * FONT_ENGLISHWIDTH + 24)
#define W32_CON_WIN_H   (WINDOW_TITLEBAR_HEIGHT + WIN32_CON_LINES * FONT_ENGLISHHEIGHT + 18)

static void Win32_EnsureConsoleWindow(WIN32_PROCESS* pProc)
{
    if (!pProc || !pProc->guiConsoleMode) return;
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

static void Win32_ConsoleScroll(WIN32_PROCESS* pProc)
{
    int r;
    for (r = 0; r < WIN32_CON_LINES - 1; r++)
        MemCpy(pProc->conBuf[r], pProc->conBuf[r + 1], WIN32_CON_COLS + 1);
    MemSet(pProc->conBuf[WIN32_CON_LINES - 1], 0, WIN32_CON_COLS + 1);
    pProc->conCurRow = WIN32_CON_LINES - 1;
    pProc->conCurCol = 0;
}

void Win32_ConsoleWrite(WIN32_PROCESS* pProc, const char* data, DWORD len)
{
    if (!data || len == 0) return;

    if (!pProc || !pProc->guiConsoleMode)
    {
        char tmp[256];
        DWORD off = 0;
        while (off < len)
        {
            DWORD chunk = len - off;
            if (chunk > 255) chunk = 255;
            MemCpy(tmp, data + off, (int)chunk);
            tmp[chunk] = '\0';
            Printf("%s", tmp);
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

    pProc->used = FALSE;
    FreeMemory(pProc);
}

void Win32_CleanupProcess(WIN32_PROCESS* pProc)
{
    if (!pProc) return;
    // Two threads can leave at once, or the task manager ends the program while it leaves:
    // the first one frees it and ends the others
    if (__atomic_exchange_n(&pProc->bCleaning, TRUE, __ATOMIC_ACQ_REL))
        while (1) Sleep(100);
    win32_free_process(pProc);
}

// Ends the program that a task belongs to, with all its threads, windows and memory. FALSE: the task is of no program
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

static void Win32_WaitConsoleWindowClose(WIN32_PROCESS* pProc)
{
    if (!pProc || !pProc->guiConsoleMode) return;
    if (pProc->conWinId == WINDOW_INVALIDID || pProc->conWinId == 0) return;

    char footer[96];
    SPrintf(footer, "\n[Process exited (code %d) - Close window or press ESC]\n", (int)pProc->dwExitCode);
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

static BOOL crash_in_pe_image(QWORD addr)
{
    char name[16];
    return Win32_ResolveAddress(addr, name, sizeof(name));
}

// 앱이 직접 부르는 메모리/문자열 함수 (잠금을 쓰지 않는다)
static BOOL crash_is_crt_wrapper(QWORD addr)
{
    char name[48];
    if (DebugLog_KernelFunctionStart(addr) == 0) return FALSE;
    DebugLog_ResolveSymbol(addr, name, sizeof(name));
    return (MemCmp(name, "w32_mem", 7) == 0 ||
            (MemCmp(name, "w32_str", 7) == 0 && MemCmp(name, "w32_stricmp", 11) != 0)) ? TRUE : FALSE;
}

BOOL Win32_CanRecoverCrash(int vector, const CRASH_REGS* r)
{
    // NMI, 더블 폴트, 머신 체크는 앱 하나의 문제가 아니다
    if (vector == 1 || vector == 2 || vector == 8 || vector == 18) return FALSE;
    // 인터럽트를 끈 상태라면 커널의 임계 영역 안이다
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
            if (vector == 14) SPrintf(what, "Bad address 0x%Q", gs_crashInfo[i].address);
            else SPrintf(what, "Exception #%d", vector);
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

        SPrintf(text, "%.30s stopped.\n%.40s\nat %.38s\nDetails: %s", win32_path_basename(pProc->exePath),
                what, where, DEBUGLOG_FILENAME);
        if (pfnMessageBox) pfnMessageBox(NULL, text, "Application Error", 0x10);

        pProc->dwExitCode = 0xC0000005U;
        Win32_CleanupProcess(pProc);
    }
    ExitTask();
    while (1) Sleep(100);
}

// iretFrame: RIP, CS, RFLAGS, RSP, SS. 예외 처리기가 돌아가면 종료 함수부터 실행된다.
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
    iretFrame[2] = (r->rflags | 0x200ULL) & ~(0x100ULL | 0x400ULL | 0x4000ULL | 0x10000ULL | 0x40000ULL);
    iretFrame[3] = ((stackHigh - 256) & ~15ULL) - 8;                // 돌아갈 일이 없으므로 스택을 처음부터 쓴다
    iretFrame[4] = 0x10;
}

static BOOL pe_launch_error(char* error, int errorSize, BOOL shell, const char* message)
{
    pe_copy_text(error, errorSize, message);
    DebugLog_Write("WIN32", "LAUNCH_ERR msg='%s'", message ? message : "");
    DebugLog_Flush();
    if (!shell) Panel_ProgramStarting(NULL);
    if (shell) Printf("[Win32] %s\n", message);
    return FALSE;
}

BOOL Win32_ExecutePE(const char* path, const char* args, BOOL syncShell)
{
    return Win32_ExecutePEWithError(path, args, syncShell, NULL, 0);
}

BOOL Win32_ExecutePEWithError(const char* szVfsPath, const char* szArgs, BOOL bSyncShell,
                             char* error, int errorSize)
{
    pe_copy_text(error, errorSize, "");
    Win32_InitSubsystem();
    if (!szVfsPath || !szVfsPath[0]) return pe_launch_error(error, errorSize, bSyncShell, "No executable path");
    if (!bSyncShell) Panel_ProgramStarting(szVfsPath);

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
    MemSet(pProc, 0, sizeof(WIN32_PROCESS));
    pProc->used = TRUE;
    pProc->conWinId = WINDOW_INVALIDID;

    // Set initial current directory from exe path
    int plen = (int)strlen(szVfsPath);
    if (plen >= (int)sizeof(pProc->exePath)) plen = (int)sizeof(pProc->exePath) - 1;
    MemCpy(pProc->exePath, szVfsPath, plen);
    pProc->exePath[plen] = '\0';

    int lastSlash = -1, k;
    for (k = 0; pProc->exePath[k]; k++)
        if (pProc->exePath[k] == '/' || pProc->exePath[k] == '\\') lastSlash = k;
    if (lastSlash >= 0)
    {
        MemCpy(pProc->curDir, pProc->exePath, lastSlash + 1);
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
            MemCpy(firstError, pProc->loadError, sizeof(firstError));
            pe_free_dlls(pProc);
            pProc->loadError[0] = '\0';
            if (pe_load_jgrt(pProc))
            {
                DebugLog_Write("WIN32", "JGRT path='%s' because '%s'", szVfsPath, firstError);
                bound = pe_map_and_bind(pbFile, qwFileSize, &imageBase, &rawAlloc, &imageSize, &entryRva, &subsystem, pProc, TRUE);
            }
            else MemCpy(pProc->loadError, firstError, sizeof(firstError));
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

    if (szArgs && szArgs[0]) SPrintf(pProc->cmdLine, "%s %s", szVfsPath, szArgs);
    else SPrintf(pProc->cmdLine, "%s", szVfsPath);

    Win32_AsciiToWide(pProc->cmdLine, pProc->cmdLineW,
                      (int)(sizeof(pProc->cmdLineW) / sizeof(pProc->cmdLineW[0])));

    const char* baseName = (lastSlash >= 0) ? (pProc->exePath + lastSlash + 1) : pProc->exePath;
    SPrintf(pProc->conTitle, "Win32 Console - %s", baseName);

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

    __atomic_store_n(&gs_pPendingLaunch, pProc, __ATOMIC_RELEASE);
    // Win32 앱은 독립 프로세스(TASK_FLAGS_PROCESS)로 생성해 파일 탐색기를 닫아도
    // 실행 중인 Win32 앱이 뮤텍스를 쥔 채 강제 종료되지 않도록 보호한다.
    // 스택은 exe가 요청한 만큼(1MB가 보통) 주되 256KB와 8MB 사이로 한다
    QWORD stackSize = pProc->mainStack > 8 * 1024 * 1024 ? 8 * 1024 * 1024 : pProc->mainStack;
    if (stackSize < (pProc->useJgrt ? 1024 * 1024 : 256 * 1024)) stackSize = pProc->useJgrt ? 1024 * 1024 : 256 * 1024;
    TCB* pTask = CreateTaskWithStack(TASK_FLAGS_LOW | TASK_FLAGS_PROCESS, 0, 0,
                            (QWORD)Win32_TaskTrampoline, TASK_LOADBALANCINGID, stackSize);
    if (!pTask)
    {
        __atomic_store_n(&gs_pPendingLaunch, NULL, __ATOMIC_RELEASE);
        Unlock(&gs_stWin32LaunchMutex);
        DebugLog_Write("WIN32", "LAUNCH_FAIL_CREATETASK path='%s'", szVfsPath);
        Win32_CleanupProcess(pProc);
        return pe_launch_error(error, errorSize, bSyncShell, "Cannot create Win32 task");
    }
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
            SPrintf(tmp, "%s+0x%X", win32_path_basename(p->exePath), (DWORD)(addr - base));
            int len = (int)strlen(tmp);
            if (len >= outCap) len = outCap - 1;
            MemCpy(out, tmp, len);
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
                SPrintf(tmp, "%s+0x%X", p->dlls[d].name, (DWORD)(addr - dbase));
                int len = (int)strlen(tmp);
                if (len >= outCap) len = outCap - 1;
                MemCpy(out, tmp, len);
                out[len] = '\0';
                return TRUE;
            }
        }
    }
    return FALSE;
}

void Win32_FormatActiveApps(char* out, int outCap)
{
    if (!out || outCap < 8)
        return;
    out[0] = '\0';
    if (!gs_bWin32Inited)
    {
        MemCpy(out, "none", 5);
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
        int ilen = SPrintf(item, "%s%s(0x%Q)", count ? ", " : "",
                           win32_path_basename(p->exePath), p->qwTaskID);
        if (pos + ilen >= outCap - 1)
            break;
        MemCpy(out + pos, item, ilen);
        pos += ilen;
        out[pos] = '\0';
        count++;
    }
    if (count == 0)
        MemCpy(out, "none", 5);
}
