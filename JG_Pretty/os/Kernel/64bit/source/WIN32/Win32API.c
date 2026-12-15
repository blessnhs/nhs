#include "Win32API.h"
#include "PELoader.h"
#include "WoW64.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Console.h"
#include "../Window.h"
#include "../Graphics.h"
#include "../RTC.h"
#include "../Task.h"
#include "../Keyboard.h"
#include "../MultiProcessor.h"
#include "../FS/vfs.h"
#include "../NETPROTOCOL/socket.h"
#include "../NETPROTOCOL/fcntl.h"

#define H_FILE_BASE     0x1000ULL
#define H_FIND_BASE     0x1800ULL
#define H_THREAD_BASE   0x8000ULL
#define H_SYNC_BASE     0x8400ULL
#define H_MAP_BASE      0x8800ULL
#define H_HEAP_MAGIC    ((W32_HANDLE)0x60000001ULL)

static int k_tolower(int c) { return (c >= 'A' && c <= 'Z') ? (c + 32) : c; }
static int k_toupper(int c) { return (c >= 'a' && c <= 'z') ? (c - 32) : c; }
static int k_stricmp(const char* a, const char* b)
{
    if (!a || !b) return (a != NULL) - (b != NULL);
    while (*a && *b)
    {
        int d = k_tolower((unsigned char)*a) - k_tolower((unsigned char)*b);
        if (d) return d;
        a++; b++;
    }
    return k_tolower((unsigned char)*a) - k_tolower((unsigned char)*b);
}

static BOOL w32_normalize_module_name(const char* src, char* dst, int capacity)
{
    if (!src || !dst || capacity < 5) return FALSE;
    const char* base = src;
    for (const char* p = src; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    int len = (int)strlen(base);
    if (len <= 0 || len >= capacity) return FALSE;
    MemCpy(dst, base, len + 1);
    BOOL hasExtension = FALSE;
    for (int i = len - 1; i >= 0; i--)
    {
        if (dst[i] == '.') { hasExtension = TRUE; break; }
    }
    if (!hasExtension)
    {
        if (len + 4 >= capacity) return FALSE;
        dst[len++] = '.';
        dst[len++] = 'd';
        dst[len++] = 'l';
        dst[len++] = 'l';
        dst[len] = '\0';
    }
    return TRUE;
}

static const char* const gs_builtinModuleNames[] = {
    "kernel32.dll", "kernelbase.dll", "ntdll.dll", "user32.dll", "gdi32.dll",
    "advapi32.dll", "ddraw.dll", "dsound.dll", "winmm.dll", "dinput.dll",
    "dinput8.dll", "dplayx.dll", "wsock32.dll", "ws2_32.dll", "comdlg32.dll",
    "shell32.dll", "msvcrt.dll", "ucrtbase.dll"
};

static W32_HMODULE w32_get_builtin_module(const char* name)
{
    if (!name) return NULL;
    for (int i = 0; i < sizeof(gs_builtinModuleNames) / sizeof(gs_builtinModuleNames[0]); i++)
        if (k_stricmp(name, gs_builtinModuleNames[i]) == 0)
            return (W32_HMODULE)&gs_builtinModuleNames[i];
    return NULL;
}

static const char* w32_get_builtin_name_from_handle(W32_HMODULE handle)
{
    if (!handle) return NULL;
    for (int i = 0; i < sizeof(gs_builtinModuleNames) / sizeof(gs_builtinModuleNames[0]); i++)
        if (handle == (W32_HMODULE)&gs_builtinModuleNames[i])
            return gs_builtinModuleNames[i];
    return NULL;
}

static void k_strncpy(char* dst, const char* src, int maxLen)
{
    if (!dst || maxLen <= 0) return;
    if (!src) { dst[0] = '\0'; return; }
    int i = 0;
    while (i < maxLen - 1 && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

DWORD Win32_ColorRefToJG(DWORD colorRef)
{
    BYTE r = (BYTE)(colorRef & 0xFF);
    BYTE g = (BYTE)((colorRef >> 8) & 0xFF);
    BYTE b = (BYTE)((colorRef >> 16) & 0xFF);
    return RGB(r, g, b);
}

void Win32_WideToAscii(const W32_WCHAR* src, char* dst, int maxDst)
{
    if (!dst || maxDst <= 0) return;
    if (!src) { dst[0] = '\0'; return; }
    int i = 0;
    while (i < maxDst - 1 && src[i] != 0)
    {
        dst[i] = (src[i] < 128) ? (char)src[i] : '?';
        i++;
    }
    dst[i] = '\0';
}

void Win32_AsciiToWide(const char* src, W32_WCHAR* dst, int maxDst)
{
    if (!dst || maxDst <= 0) return;
    if (!src) { dst[0] = 0; return; }
    int i = 0;
    while (i < maxDst - 1 && src[i] != '\0')
    {
        dst[i] = (W32_WCHAR)(unsigned char)src[i];
        i++;
    }
    dst[i] = 0;
}

void Win32_NormalizePath(const char* inPath, char* outPath, int maxLen)
{
    if (!inPath || !inPath[0]) { outPath[0] = '\0'; return; }
    int o = 0, i = 0;
    if (!(inPath[1] == ':' && ((inPath[0] >= 'A' && inPath[0] <= 'Z') || (inPath[0] >= 'a' && inPath[0] <= 'z'))))
    {
        WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
        if (inPath[0] != '/' && inPath[0] != '\\' && pProc && pProc->curDir[0])
        {
            const char* cd = pProc->curDir;
            while (*cd && o < maxLen - 1) outPath[o++] = (*cd == '\\') ? '/' : *cd, cd++;
            if (o > 0 && outPath[o - 1] != '/' && o < maxLen - 1) outPath[o++] = '/';
        }
        else
        {
            char drv = VFS_GetDefaultDriveLetter();
            if (!drv) drv = 'C';
            outPath[o++] = drv; outPath[o++] = ':';
            if (inPath[0] != '/' && inPath[0] != '\\') outPath[o++] = '/';
        }
    }
    while (inPath[i] && o < maxLen - 1)
    {
        char c = inPath[i++];
        if (c == '\\') c = '/';
        outPath[o++] = c;
    }
    outPath[o] = '\0';
}

static int file_to_idx(W32_HANDLE h)
{
    QWORD v = (QWORD)h;
    if (v >= H_FILE_BASE && v < H_FILE_BASE + WIN32_MAX_FILES)
        return (int)(v - H_FILE_BASE);
    return -1;
}

static int find_to_idx(W32_HANDLE h)
{
    QWORD v = (QWORD)h;
    if (v >= H_FIND_BASE && v < H_FIND_BASE + WIN32_MAX_FINDS)
        return (int)(v - H_FIND_BASE);
    return -1;
}

static int thread_to_idx(W32_HANDLE h)
{
    QWORD v = (QWORD)h;
    if (v >= H_THREAD_BASE && v < H_THREAD_BASE + WIN32_MAX_THREADS)
        return (int)(v - H_THREAD_BASE);
    return -1;
}

static int sync_to_idx(W32_HANDLE h)
{
    QWORD v = (QWORD)h;
    if (v >= H_SYNC_BASE && v < H_SYNC_BASE + WIN32_MAX_SYNCOBJS)
        return (int)(v - H_SYNC_BASE);
    return -1;
}

static int map_to_idx(W32_HANDLE h)
{
    QWORD v = (QWORD)h;
    if (v >= H_MAP_BASE && v < H_MAP_BASE + WIN32_MAX_MAPPINGS)
        return (int)(v - H_MAP_BASE);
    return -1;
}

static BOOL wildcard_match(const char* pat, const char* str)
{
    if (!pat || !pat[0] || strcmp(pat, "*") == 0 || strcmp(pat, "*.*") == 0)
        return TRUE;
    while (*pat && *str)
    {
        if (*pat == '*')
        {
            pat++;
            if (!*pat) return TRUE;
            while (*str) { if (wildcard_match(pat, str)) return TRUE; str++; }
            return FALSE;
        }
        else if (*pat == '?' || k_tolower((unsigned char)*pat) == k_tolower((unsigned char)*str))
        {
            pat++; str++;
        }
        else return FALSE;
    }
    while (*pat == '*') pat++;
    return (*pat == '\0' && *str == '\0');
}

// ============================================================================
// MS-ABI Variadic Formatter
// ============================================================================
static int w32_vformat(char* out, int maxLen, const char* fmt, __builtin_ms_va_list ap)
{
    int pos = 0;
    if (!out || maxLen <= 0 || !fmt) return 0;

    while (*fmt && pos < maxLen - 1)
    {
        if (*fmt != '%') { out[pos++] = *fmt++; continue; }
        fmt++;
        BOOL leftAlign = FALSE, zeroPad = FALSE, isLL = FALSE;
        int width = 0;
        if (*fmt == '-') { leftAlign = TRUE; fmt++; }
        if (*fmt == '0') { zeroPad = TRUE; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') { width = width * 10 + (*fmt - '0'); fmt++; }
        if (*fmt == 'l') { fmt++; if (*fmt == 'l') { isLL = TRUE; fmt++; } }
        else if (*fmt == 'z' || *fmt == 'I') { isLL = TRUE; fmt++; if (*fmt == '6' && fmt[1] == '4') fmt += 2; }

        char spec = *fmt ? *fmt++ : '\0';
        char numBuf[64];
        const char* str = numBuf;
        int slen = 0;

        if (spec == '%') { numBuf[0] = '%'; numBuf[1] = '\0'; slen = 1; }
        else if (spec == 'c') { numBuf[0] = (char)__builtin_va_arg(ap, int); numBuf[1] = '\0'; slen = 1; }
        else if (spec == 's')
        {
            str = __builtin_va_arg(ap, const char*);
            if (!str) str = "(null)";
            slen = (int)strlen(str);
        }
        else if (spec == 'd' || spec == 'i')
        {
            long long v = isLL ? __builtin_va_arg(ap, long long) : (long long)__builtin_va_arg(ap, int);
            BOOL neg = (v < 0);
            QWORD uv = neg ? (QWORD)(-v) : (QWORD)v;
            int n = 0;
            if (uv == 0) numBuf[n++] = '0';
            else { while (uv > 0) { numBuf[n++] = (char)('0' + (uv % 10)); uv /= 10; } }
            if (neg) numBuf[n++] = '-';
            int a = 0, b = n - 1;
            while (a < b) { char t = numBuf[a]; numBuf[a] = numBuf[b]; numBuf[b] = t; a++; b--; }
            numBuf[n] = '\0'; slen = n;
        }
        else if (spec == 'u' || spec == 'x' || spec == 'X' || spec == 'p')
        {
            QWORD uv = (spec == 'p' || isLL) ? __builtin_va_arg(ap, QWORD) : (QWORD)__builtin_va_arg(ap, unsigned int);
            int base = (spec == 'u') ? 10 : 16;
            const char* digits = (spec == 'X') ? "0123456789ABCDEF" : "0123456789abcdef";
            int n = 0;
            if (uv == 0) numBuf[n++] = '0';
            else { while (uv > 0) { numBuf[n++] = digits[uv % base]; uv /= base; } }
            if (spec == 'p') { numBuf[n++] = 'x'; numBuf[n++] = '0'; }
            int a = 0, b = n - 1;
            while (a < b) { char t = numBuf[a]; numBuf[a] = numBuf[b]; numBuf[b] = t; a++; b--; }
            numBuf[n] = '\0'; slen = n;
        }
        else { numBuf[0] = spec; numBuf[1] = '\0'; slen = 1; }

        int pad = (width > slen) ? (width - slen) : 0;
        char padCh = (zeroPad && !leftAlign) ? '0' : ' ';
        if (!leftAlign) while (pad-- > 0 && pos < maxLen - 1) out[pos++] = padCh;
        int k;
        for (k = 0; k < slen && pos < maxLen - 1; k++) out[pos++] = str[k];
        if (leftAlign) while (pad-- > 0 && pos < maxLen - 1) out[pos++] = ' ';
    }
    out[pos] = '\0';
    return pos;
}

// ============================================================================
// KERNEL32.DLL — Console, Files, Directories, Memory, Time, Threads, Unicode
// ============================================================================
static W32_HANDLE WIN32_ABI w32_GetStdHandle(DWORD n)
{
    if (n == W32_STD_INPUT_HANDLE)  return (W32_HANDLE)1;
    if (n == W32_STD_OUTPUT_HANDLE) return (W32_HANDLE)2;
    if (n == W32_STD_ERROR_HANDLE)  return (W32_HANDLE)3;
    return W32_INVALID_HANDLE_VALUE;
}

static W32_BOOL WIN32_ABI w32_WriteConsoleA(W32_HANDLE hOut, const void* lpBuf,
                                            DWORD nChars, DWORD* lpWritten, void* lpRsv)
{
    (void)hOut; (void)lpRsv;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (lpBuf && nChars > 0) Win32_ConsoleWrite(pProc, (const char*)lpBuf, nChars);
    if (lpWritten) *lpWritten = nChars;
    return 1;
}

static W32_BOOL WIN32_ABI w32_WriteConsoleW(W32_HANDLE hOut, const W32_WCHAR* lpBuf,
                                            DWORD nChars, DWORD* lpWritten, void* lpRsv)
{
    char tmp[512];
    DWORD n = (nChars < 511) ? nChars : 511;
    DWORD i;
    for (i = 0; i < n; i++) tmp[i] = (lpBuf[i] < 128) ? (char)lpBuf[i] : '?';
    tmp[n] = '\0';
    return w32_WriteConsoleA(hOut, tmp, n, lpWritten, lpRsv);
}

static W32_BOOL WIN32_ABI w32_ReadConsoleA(W32_HANDLE hIn, void* lpBuf,
                                           DWORD nMax, DWORD* lpRead, void* lpRsv)
{
    (void)hIn; (void)lpRsv;
    if (!lpBuf || nMax == 0) { if (lpRead) *lpRead = 0; return 1; }
    char* dst = (char*)lpBuf;
    DWORD count = 0;
    while (count < nMax - 1)
    {
        BYTE ch = GetCh();
        dst[count++] = (char)ch;
        if (ch == '\n' || ch == '\r') break;
    }
    if (lpRead) *lpRead = count;
    return 1;
}

static W32_BOOL WIN32_ABI w32_SetConsoleTitleA(const char* lpTitle)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (pProc && lpTitle)
    {
        k_strncpy(pProc->conTitle, lpTitle, sizeof(pProc->conTitle));
        if (pProc->conWinId != WINDOW_INVALIDID && pProc->conWinId != 0)
        {
            DrawWindowTitle(pProc->conWinId, pProc->conTitle, TRUE);
            UpdateScreenByID(pProc->conWinId);
        }
    }
    return 1;
}

static W32_HANDLE WIN32_ABI w32_CreateFileA(const char* lpFileName, DWORD dwAccess,
                                            DWORD dwShare, void* lpSec, DWORD dwDisp,
                                            DWORD dwFlags, W32_HANDLE hTmpl)
{
    (void)dwShare; (void)lpSec; (void)hTmpl;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !lpFileName) return W32_INVALID_HANDLE_VALUE;

    int slot = -1, i;
    for (i = 0; i < WIN32_MAX_FILES; i++) if (!pProc->files[i].used) { slot = i; break; }
    if (slot < 0) return W32_INVALID_HANDLE_VALUE;

    WIN32_FILE* f = &pProc->files[slot];
    MemSet(f, 0, sizeof(WIN32_FILE));
    Win32_NormalizePath(lpFileName, f->path, sizeof(f->path));
    f->writable = (dwAccess & W32_GENERIC_WRITE) ? TRUE : FALSE;

    QWORD initCap = 131072; // Existing default file buffer
    BOOL wholeFile = !f->writable && dwDisp == W32_OPEN_EXISTING && (dwFlags & 0x08000000U);
    if (wholeFile)
    {
        initCap = VFS_GetFileSize(f->path);
        if (initCap == 0 || initCap > 32ULL * 1024 * 1024) return W32_INVALID_HANDLE_VALUE;
    }
    f->data = (BYTE*)AllocateMemory(initCap);
    if (!f->data) return W32_INVALID_HANDLE_VALUE;
    f->capacity = initCap;

    if (dwDisp == W32_OPEN_EXISTING || dwDisp == W32_OPEN_ALWAYS)
    {
        QWORD bytesRead = 0;
        BOOL ok = VFS_ReadFile(f->path, f->data, f->capacity, &bytesRead);
        if ((!ok || (wholeFile && bytesRead != initCap)) && dwDisp == W32_OPEN_EXISTING)
        {
            FreeMemory(f->data); f->data = NULL;
            return W32_INVALID_HANDLE_VALUE;
        }
        if (ok) f->size = bytesRead;
    }
    else
    {
        f->size = 0;
        f->dirty = TRUE;
    }
    f->pos = 0; f->used = TRUE; f->eof = FALSE;
    return (W32_HANDLE)(H_FILE_BASE + (QWORD)slot);
}

static W32_HANDLE WIN32_ABI w32_CreateFileW(const W32_WCHAR* nameW, DWORD acc, DWORD share,
                                            void* sec, DWORD disp, DWORD flg, W32_HANDLE tmpl)
{
    char path[256];
    Win32_WideToAscii(nameW, path, sizeof(path));
    return w32_CreateFileA(path, acc, share, sec, disp, flg, tmpl);
}

static W32_BOOL WIN32_ABI w32_ReadFile(W32_HANDLE hFile, void* lpBuf, DWORD nBytes,
                                       DWORD* lpRead, void* lpOv)
{
    (void)lpOv;
    if (hFile == (W32_HANDLE)1) return w32_ReadConsoleA(hFile, lpBuf, nBytes, lpRead, NULL);
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = file_to_idx(hFile);
    if (!pProc || idx < 0 || !pProc->files[idx].used || !lpBuf) { if (lpRead) *lpRead = 0; return 0; }
    WIN32_FILE* f = &pProc->files[idx];
    if (f->pos >= f->size) { f->eof = TRUE; if (lpRead) *lpRead = 0; return 1; }
    QWORD avail = f->size - f->pos;
    DWORD toRead = (avail < nBytes) ? (DWORD)avail : nBytes;
    MemCpy(lpBuf, f->data + f->pos, (int)toRead);
    f->pos += toRead;
    if (lpRead) *lpRead = toRead;
    return 1;
}

static W32_BOOL WIN32_ABI w32_WriteFile(W32_HANDLE hFile, const void* lpBuf, DWORD nBytes,
                                        DWORD* lpWritten, void* lpOv)
{
    (void)lpOv;
    if (hFile == (W32_HANDLE)2 || hFile == (W32_HANDLE)3)
        return w32_WriteConsoleA(hFile, lpBuf, nBytes, lpWritten, NULL);
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = file_to_idx(hFile);
    if (!pProc || idx < 0 || !pProc->files[idx].used || !lpBuf) { if (lpWritten) *lpWritten = 0; return 0; }
    WIN32_FILE* f = &pProc->files[idx];
    if (f->pos + nBytes > f->capacity)
    {
        QWORD newCap = f->capacity * 2;
        if (newCap < f->pos + nBytes) newCap = f->pos + nBytes + 8192;
        BYTE* nb = (BYTE*)AllocateMemory(newCap);
        if (!nb) return 0;
        if (f->size > 0) MemCpy(nb, f->data, (int)f->size);
        FreeMemory(f->data);
        f->data = nb; f->capacity = newCap;
    }
    MemCpy(f->data + f->pos, lpBuf, (int)nBytes);
    f->pos += nBytes;
    if (f->pos > f->size) f->size = f->pos;
    f->dirty = TRUE;
    if (lpWritten) *lpWritten = nBytes;
    return 1;
}

static W32_BOOL WIN32_ABI w32_CloseHandle(W32_HANDLE hObj)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return 1;
    int idx = file_to_idx(hObj);
    if (idx >= 0 && pProc->files[idx].used)
    {
        WIN32_FILE* f = &pProc->files[idx];
        if (f->dirty && f->writable && f->data)
            VFS_WriteFile(f->path, f->data, f->size);
        if (f->data) FreeMemory(f->data);
        f->data = NULL; f->used = FALSE;
        return 1;
    }
    int tidx = thread_to_idx(hObj);
    if (tidx >= 0 && pProc->threads[tidx].used)
    {
        if (pProc->threads[tidx].exited)
            pProc->threads[tidx].used = FALSE;
        return 1;
    }
    int sidx = sync_to_idx(hObj);
    if (sidx >= 0 && pProc->syncObjs[sidx].used)
    {
        pProc->syncObjs[sidx].used = FALSE;
        return 1;
    }
    int midx = map_to_idx(hObj);
    if (midx >= 0 && pProc->mappings[midx].used)
    {
        if (pProc->mappings[midx].ownedBuffer && pProc->mappings[midx].viewPtr)
            FreeMemory(pProc->mappings[midx].viewPtr);
        pProc->mappings[midx].viewPtr = NULL;
        pProc->mappings[midx].used = FALSE;
        return 1;
    }
    return 1;
}

static DWORD WIN32_ABI w32_SetFilePointer(W32_HANDLE hFile, int lDist, int* lpHigh, DWORD dwMethod)
{
    (void)lpHigh;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = file_to_idx(hFile);
    if (!pProc || idx < 0 || !pProc->files[idx].used) return 0xFFFFFFFFU;
    WIN32_FILE* f = &pProc->files[idx];
    long long np = 0;
    if (dwMethod == W32_FILE_BEGIN) np = lDist;
    else if (dwMethod == W32_FILE_CURRENT) np = (long long)f->pos + lDist;
    else if (dwMethod == W32_FILE_END) np = (long long)f->size + lDist;
    if (np < 0) np = 0;
    f->pos = (QWORD)np;
    f->eof = FALSE;
    return (DWORD)f->pos;
}

static DWORD WIN32_ABI w32_GetFileSize(W32_HANDLE hFile, DWORD* lpHigh)
{
    if (lpHigh) *lpHigh = 0;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = file_to_idx(hFile);
    if (!pProc || idx < 0 || !pProc->files[idx].used) return 0xFFFFFFFFU;
    return (DWORD)pProc->files[idx].size;
}

static DWORD WIN32_ABI w32_GetFileAttributesA(const char* lpPath)
{
    char norm[256];
    Win32_NormalizePath(lpPath, norm, sizeof(norm));
    if (VFS_IsDirectory(norm)) return W32_FILE_ATTRIBUTE_DIRECTORY;
    BYTE probe[4]; QWORD got = 0;
    if (VFS_ReadFile(norm, probe, 4, &got)) return W32_FILE_ATTRIBUTE_NORMAL;
    return W32_INVALID_FILE_ATTRIBUTES;
}

static W32_BOOL WIN32_ABI w32_DeleteFileA(const char* lpFileName)
{
    char norm[256]; Win32_NormalizePath(lpFileName, norm, sizeof(norm));
    return VFS_DeleteFile(norm) ? 1 : 0;
}

static W32_BOOL WIN32_ABI w32_CreateDirectoryA(const char* lpPath, void* lpSec)
{
    (void)lpSec; char norm[256]; Win32_NormalizePath(lpPath, norm, sizeof(norm));
    return VFS_CreateDir(norm) ? 1 : 0;
}

static W32_BOOL WIN32_ABI w32_RemoveDirectoryA(const char* lpPath)
{
    char norm[256]; Win32_NormalizePath(lpPath, norm, sizeof(norm));
    return VFS_DeleteDir(norm) ? 1 : 0;
}

static W32_BOOL WIN32_ABI w32_CopyFileA(const char* src, const char* dst, W32_BOOL bFailIfExists)
{
    (void)bFailIfExists;
    char ns[256], nd[256]; QWORD copied = 0;
    Win32_NormalizePath(src, ns, sizeof(ns));
    Win32_NormalizePath(dst, nd, sizeof(nd));
    return VFS_CopyFile(ns, nd, &copied) ? 1 : 0;
}

static W32_BOOL WIN32_ABI w32_MoveFileA(const char* src, const char* dst)
{
    char ns[256], nd[256]; int f = 0, d = 0;
    Win32_NormalizePath(src, ns, sizeof(ns));
    Win32_NormalizePath(dst, nd, sizeof(nd));
    return VFS_MoveRecursive(ns, nd, &f, &d) ? 1 : 0;
}

static DWORD WIN32_ABI w32_GetFileAttributesW(const W32_WCHAR* pathW)
{
    char path[256];
    if (!pathW) return W32_INVALID_FILE_ATTRIBUTES;
    Win32_WideToAscii(pathW, path, sizeof(path));
    return w32_GetFileAttributesA(path);
}

static W32_BOOL WIN32_ABI w32_DeleteFileW(const W32_WCHAR* pathW)
{
    char path[256];
    if (!pathW) return 0;
    Win32_WideToAscii(pathW, path, sizeof(path));
    return w32_DeleteFileA(path);
}

static W32_BOOL WIN32_ABI w32_CreateDirectoryW(const W32_WCHAR* pathW, void* sec)
{
    char path[256];
    if (!pathW) return 0;
    Win32_WideToAscii(pathW, path, sizeof(path));
    return w32_CreateDirectoryA(path, sec);
}

static W32_BOOL WIN32_ABI w32_RemoveDirectoryW(const W32_WCHAR* pathW)
{
    char path[256];
    if (!pathW) return 0;
    Win32_WideToAscii(pathW, path, sizeof(path));
    return w32_RemoveDirectoryA(path);
}

static W32_BOOL WIN32_ABI w32_CopyFileW(const W32_WCHAR* srcW, const W32_WCHAR* dstW,
                                        W32_BOOL failIfExists)
{
    char src[256], dst[256];
    if (!srcW || !dstW) return 0;
    Win32_WideToAscii(srcW, src, sizeof(src));
    Win32_WideToAscii(dstW, dst, sizeof(dst));
    return w32_CopyFileA(src, dst, failIfExists);
}

static W32_BOOL WIN32_ABI w32_MoveFileW(const W32_WCHAR* srcW, const W32_WCHAR* dstW)
{
    char src[256], dst[256];
    if (!srcW || !dstW) return 0;
    Win32_WideToAscii(srcW, src, sizeof(src));
    Win32_WideToAscii(dstW, dst, sizeof(dst));
    return w32_MoveFileA(src, dst);
}

// FindFirstFileA / FindNextFileA / FindClose
static BOOL w32_fill_find_data(WIN32_FIND* fn, W32_FIND_DATAA* out)
{
    while (fn->index < fn->count)
    {
        VFS_DIRENTRY* e = &fn->entries[fn->index++];
        if (wildcard_match(fn->pattern, e->name))
        {
            MemSet(out, 0, sizeof(W32_FIND_DATAA));
            out->dwFileAttributes = e->isDir ? W32_FILE_ATTRIBUTE_DIRECTORY : W32_FILE_ATTRIBUTE_NORMAL;
            out->nFileSizeLow = (DWORD)(e->size & 0xFFFFFFFFULL);
            out->nFileSizeHigh = (DWORD)(e->size >> 32);
            k_strncpy(out->cFileName, e->name, sizeof(out->cFileName));
            return TRUE;
        }
    }
    return FALSE;
}

static void w32_find_data_a_to_w(const W32_FIND_DATAA* src, W32_FIND_DATAW* dst)
{
    MemSet(dst, 0, sizeof(*dst));
    dst->dwFileAttributes = src->dwFileAttributes;
    dst->ftCreationTime = src->ftCreationTime;
    dst->ftLastAccessTime = src->ftLastAccessTime;
    dst->ftLastWriteTime = src->ftLastWriteTime;
    dst->nFileSizeHigh = src->nFileSizeHigh;
    dst->nFileSizeLow = src->nFileSizeLow;
    dst->dwReserved0 = src->dwReserved0;
    dst->dwReserved1 = src->dwReserved1;
    Win32_AsciiToWide(src->cFileName, dst->cFileName, 260);
    Win32_AsciiToWide(src->cAlternateFileName, dst->cAlternateFileName, 14);
}

static W32_HANDLE WIN32_ABI w32_FindFirstFileA(const char* lpSpec, W32_FIND_DATAA* lpData)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !lpSpec || !lpData) return W32_INVALID_HANDLE_VALUE;
    int slot = -1, i;
    for (i = 0; i < WIN32_MAX_FINDS; i++) if (!pProc->finds[i].used) { slot = i; break; }
    if (slot < 0) return W32_INVALID_HANDLE_VALUE;

    char norm[256];
    Win32_NormalizePath(lpSpec, norm, sizeof(norm));
    int lastSlash = -1;
    for (i = 0; norm[i]; i++) if (norm[i] == '/') lastSlash = i;

    char dir[256];
    WIN32_FIND* fn = &pProc->finds[slot];
    MemSet(fn, 0, sizeof(WIN32_FIND));
    if (lastSlash >= 0)
    {
        MemCpy(dir, norm, lastSlash + 1);
        dir[lastSlash + 1] = '\0';
        k_strncpy(fn->pattern, norm + lastSlash + 1, sizeof(fn->pattern));
    }
    else
    {
        strcpy(dir, "C:/");
        k_strncpy(fn->pattern, norm, sizeof(fn->pattern));
    }
    fn->count = VFS_ListDir(dir, fn->entries, VFS_MAX_DIR_ENTRIES);
    fn->index = 0;
    if (fn->count <= 0 || !w32_fill_find_data(fn, lpData))
        return W32_INVALID_HANDLE_VALUE;
    fn->used = TRUE;
    return (W32_HANDLE)(H_FIND_BASE + (QWORD)slot);
}

static W32_HANDLE WIN32_ABI w32_FindFirstFileW(const W32_WCHAR* specW, W32_FIND_DATAW* dataW)
{
    if (!specW || !dataW) return W32_INVALID_HANDLE_VALUE;
    char spec[256];
    W32_FIND_DATAA dataA;
    Win32_WideToAscii(specW, spec, sizeof(spec));
    W32_HANDLE hFind = w32_FindFirstFileA(spec, &dataA);
    if (hFind != W32_INVALID_HANDLE_VALUE) w32_find_data_a_to_w(&dataA, dataW);
    return hFind;
}

static W32_BOOL WIN32_ABI w32_FindNextFileA(W32_HANDLE hFind, W32_FIND_DATAA* lpData)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = find_to_idx(hFind);
    if (!pProc || idx < 0 || !pProc->finds[idx].used || !lpData) return 0;
    return w32_fill_find_data(&pProc->finds[idx], lpData) ? 1 : 0;
}

static W32_BOOL WIN32_ABI w32_FindNextFileW(W32_HANDLE hFind, W32_FIND_DATAW* dataW)
{
    if (!dataW) return 0;
    W32_FIND_DATAA dataA;
    if (!w32_FindNextFileA(hFind, &dataA)) return 0;
    w32_find_data_a_to_w(&dataA, dataW);
    return 1;
}

static W32_BOOL WIN32_ABI w32_FindClose(W32_HANDLE hFind)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = find_to_idx(hFind);
    if (pProc && idx >= 0) pProc->finds[idx].used = FALSE;
    return 1;
}

static DWORD WIN32_ABI w32_GetCurrentDirectoryA(DWORD nBufLen, char* lpBuf)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    const char* cd = (pProc && pProc->curDir[0]) ? pProc->curDir : "C:/";
    int len = (int)strlen(cd);
    if (lpBuf && nBufLen > 0) k_strncpy(lpBuf, cd, (int)nBufLen);
    return (DWORD)len;
}

static W32_BOOL WIN32_ABI w32_SetCurrentDirectoryA(const char* lpPath)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !lpPath) return 0;
    Win32_NormalizePath(lpPath, pProc->curDir, sizeof(pProc->curDir));
    int len = (int)strlen(pProc->curDir);
    if (len > 0 && pProc->curDir[len - 1] != '/' && len < 254)
    {
        pProc->curDir[len] = '/'; pProc->curDir[len + 1] = '\0';
    }
    return 1;
}

static DWORD WIN32_ABI w32_GetCurrentDirectoryW(DWORD nBufLen, W32_WCHAR* lpBuf)
{
    char path[256];
    DWORD len = w32_GetCurrentDirectoryA(sizeof(path), path);
    if (!lpBuf || nBufLen == 0) return len + 1;
    if (nBufLen <= len)
    {
        if (nBufLen > 0) lpBuf[0] = 0;
        return len + 1;
    }
    Win32_AsciiToWide(path, lpBuf, (int)nBufLen);
    return len;
}

static W32_BOOL WIN32_ABI w32_SetCurrentDirectoryW(const W32_WCHAR* pathW)
{
    char path[256];
    if (!pathW) return 0;
    Win32_WideToAscii(pathW, path, sizeof(path));
    return w32_SetCurrentDirectoryA(path);
}

static DWORD WIN32_ABI w32_GetTempPathA(DWORD nBufLen, char* lpBuf)
{
    if (lpBuf && nBufLen > 0) k_strncpy(lpBuf, "C:/", (int)nBufLen);
    return 3;
}

static DWORD WIN32_ABI w32_GetModuleFileNameA(W32_HMODULE hMod, char* lpBuf, DWORD nSize)
{
    (void)hMod;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    const char* p = pProc ? pProc->exePath : "C:/app.exe";
    if (lpBuf && nSize > 0) k_strncpy(lpBuf, p, (int)nSize);
    return (DWORD)strlen(p);
}

// Memory / Heap
static W32_HANDLE WIN32_ABI w32_GetProcessHeap(void) { return H_HEAP_MAGIC; }
static void* WIN32_ABI w32_HeapAlloc(W32_HANDLE h, DWORD f, QWORD n)
{
    (void)h; if (!n) n = 16;
    void* p = AllocateMemory(n);
    if (p && (f & 0x08)) MemSet(p, 0, (int)n);
    return p;
}
static void* WIN32_ABI w32_HeapReAlloc(W32_HANDLE h, DWORD f, void* m, QWORD n)
{
    (void)h;
    QWORD req = n ? n : 16;
    void* p = AllocateMemory(req);
    if (!p) return NULL;
    if (f & 0x08) MemSet(p, 0, (int)req);
    if (m)
    {
        QWORD oldSz = GetAllocatedBlockSize(m);
        QWORD copySz = (oldSz > 0 && oldSz < req) ? oldSz : req;
        MemCpy(p, m, (int)copySz);
        FreeMemory(m);
    }
    return p;
}
static W32_BOOL WIN32_ABI w32_HeapFree(W32_HANDLE h, DWORD f, void* m) { (void)h;(void)f; if (m) FreeMemory(m); return 1; }
static void* WIN32_ABI w32_VirtualAlloc(void* a, QWORD n, DWORD t, DWORD pr)
{
    (void)a;(void)t;(void)pr; if (!n) n = 4096;
    void* p = AllocateMemory(n); if (p) MemSet(p, 0, (int)n); return p;
}
static W32_BOOL WIN32_ABI w32_VirtualFree(void* a, QWORD n, DWORD t) { (void)n;(void)t; if (a) FreeMemory(a); return 1; }
static void* WIN32_ABI w32_GlobalAlloc(W32_UINT f, QWORD n)
{
    void* p = AllocateMemory(n ? n : 16);
    if (p && (f & 0x40)) MemSet(p, 0, (int)(n ? n : 16));
    return p;
}
static void* WIN32_ABI w32_GlobalFree(void* m) { if (m) FreeMemory(m); return NULL; }

// Time / System Info / TLS / Startup
static DWORD WIN32_ABI w32_GetTickCount(void)   { return (DWORD)GetTickCount(); }
static QWORD WIN32_ABI w32_GetTickCount64(void) { return GetTickCount(); }
static void  WIN32_ABI w32_Sleep(DWORD dwMs)    { Sleep(dwMs); }

static void WIN32_ABI w32_GetLocalTime(W32_SYSTEMTIME* lpTime)
{
    if (!lpTime) return;
    MemSet(lpTime, 0, sizeof(W32_SYSTEMTIME));
    WORD y = 2026; BYTE mo = 1, d = 1, dow = 0, h = 0, mi = 0, s = 0;
    ReadRTCDate(&y, &mo, &d, &dow); ReadRTCTime(&h, &mi, &s);
    lpTime->wYear = y; lpTime->wMonth = mo; lpTime->wDay = d; lpTime->wDayOfWeek = dow;
    lpTime->wHour = h; lpTime->wMinute = mi; lpTime->wSecond = s;
    lpTime->wMilliseconds = (WORD)(GetTickCount() % 1000);
}

static W32_BOOL WIN32_ABI w32_QueryPerformanceCounter(QWORD* c) { if (c) *c = GetTickCount() * 1000ULL; return 1; }
static W32_BOOL WIN32_ABI w32_QueryPerformanceFrequency(QWORD* f) { if (f) *f = 1000000ULL; return 1; }

static void WIN32_ABI w32_GetStartupInfoA(W32_STARTUPINFOA* si)
{
    if (!si) return;
    MemSet(si, 0, sizeof(W32_STARTUPINFOA));
    si->cb = sizeof(W32_STARTUPINFOA);
    si->hStdInput = (W32_HANDLE)1; si->hStdOutput = (W32_HANDLE)2; si->hStdError = (W32_HANDLE)3;
}

static W32_BOOL WIN32_ABI w32_GetVersionExA(W32_OSVERSIONINFOA* vi)
{
    if (!vi) return 0;
    vi->dwMajorVersion = 10; vi->dwMinorVersion = 0; vi->dwBuildNumber = 19045; vi->dwPlatformId = 2;
    k_strncpy(vi->szCSDVersion, "JG OS Win32", sizeof(vi->szCSDVersion));
    return 1;
}

static void WIN32_ABI w32_GetSystemInfo(W32_SYSTEM_INFO* si)
{
    if (!si) return;
    MemSet(si, 0, sizeof(W32_SYSTEM_INFO));
    si->wProcessorArchitecture = 9; // PROCESSOR_ARCHITECTURE_AMD64
    si->dwPageSize = 4096;
    int online = GetOnlineProcessorCount();
    si->dwNumberOfProcessors = (DWORD)(online > 0 ? online : 1);
    si->dwAllocationGranularity = 65536;
}

static W32_BOOL WIN32_ABI w32_IsDebuggerPresent(void) { return 0; }

static DWORD WIN32_ABI w32_TlsAlloc(void)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return 0xFFFFFFFFU;
    int i;
    for (i = 0; i < WIN32_MAX_TLS; i++)
        if (!pProc->tlsUsed[i]) { pProc->tlsUsed[i] = TRUE; pProc->tlsValues[i] = NULL; return (DWORD)i; }
    return 0xFFFFFFFFU;
}
static void* WIN32_ABI w32_TlsGetValue(DWORD idx)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    return (pProc && idx < WIN32_MAX_TLS && pProc->tlsUsed[idx]) ? pProc->tlsValues[idx] : NULL;
}
static W32_BOOL WIN32_ABI w32_TlsSetValue(DWORD idx, void* val)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || idx >= WIN32_MAX_TLS) return 0;
    pProc->tlsValues[idx] = val; return 1;
}
static W32_BOOL WIN32_ABI w32_TlsFree(DWORD idx)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (pProc && idx < WIN32_MAX_TLS) pProc->tlsUsed[idx] = FALSE;
    return 1;
}

static QWORD w32_current_task_id(void)
{
    BOOL bPrevInt = SetInterruptFlag(FALSE);
    TCB* task = GetRunningTask(GetAPICID());
    QWORD tid = task ? task->stLink.qwID : 0;
    SetInterruptFlag(bPrevInt);
    return tid;
}

static void WIN32_ABI w32_InitCritSec(void* cs)
{
    if (!cs) return;
    // Windows x64 CRITICAL_SECTION: LockCount at byte 8, recursion at 12,
    // OwningThread at 16. -1 means unowned.
    MemSet(cs, 0, 40);
    *(volatile int*)((BYTE*)cs + 8) = -1;
}

static W32_BOOL w32_try_enter_critsec(void* cs, QWORD tid)
{
    if (!cs || !tid) return 0;
    volatile int* lockCount = (volatile int*)((BYTE*)cs + 8);
    volatile int* recursion = (volatile int*)((BYTE*)cs + 12);
    volatile QWORD* owner = (volatile QWORD*)((BYTE*)cs + 16);

    if (__atomic_load_n(owner, __ATOMIC_ACQUIRE) == tid)
    {
        (*recursion)++;
        return 1;
    }
    if (!__sync_bool_compare_and_swap(lockCount, -1, 0)) return 0;
    *recursion = 1;
    __atomic_store_n(owner, tid, __ATOMIC_RELEASE);
    return 1;
}

static void WIN32_ABI w32_EnterCritSec(void* cs)
{
    QWORD tid = w32_current_task_id();
    unsigned spin = 0;
    while (!w32_try_enter_critsec(cs, tid))
    {
        if (spin < 256)
        {
            __asm__ volatile("pause");
            spin++;
        }
        else
        {
            Schedule();
        }
    }
}

static W32_BOOL WIN32_ABI w32_TryEnterCritSec(void* cs)
{
    return w32_try_enter_critsec(cs, w32_current_task_id());
}

static void WIN32_ABI w32_LeaveCritSec(void* cs)
{
    if (!cs) return;
    QWORD tid = w32_current_task_id();
    volatile int* lockCount = (volatile int*)((BYTE*)cs + 8);
    volatile int* recursion = (volatile int*)((BYTE*)cs + 12);
    volatile QWORD* owner = (volatile QWORD*)((BYTE*)cs + 16);
    if (!tid || __atomic_load_n(owner, __ATOMIC_ACQUIRE) != tid) return;
    if (*recursion > 1)
    {
        (*recursion)--;
        return;
    }
    *recursion = 0;
    __atomic_store_n(owner, 0, __ATOMIC_RELEASE);
    __atomic_store_n(lockCount, -1, __ATOMIC_RELEASE);
}

static W32_BOOL WIN32_ABI w32_InitCritSecAndSpin(void* cs, DWORD spin)
{
    (void)spin;
    w32_InitCritSec(cs);
    return cs ? 1 : 0;
}

static W32_BOOL WIN32_ABI w32_InitCritSecEx(void* cs, DWORD spin, DWORD flags)
{
    (void)flags;
    return w32_InitCritSecAndSpin(cs, spin);
}

static void WIN32_ABI w32_DeleteCritSec(void* cs)
{
    (void)cs;
}

static int WIN32_ABI w32_MultiByteToWideChar(W32_UINT cp, DWORD fl, const char* src, int cchSrc, W32_WCHAR* dst, int cchDst)
{
    (void)cp; (void)fl;
    if (!src) return 0;
    int len = (cchSrc < 0) ? ((int)strlen(src) + 1) : cchSrc;
    if (!dst || cchDst == 0) return len;
    int n = (len < cchDst) ? len : cchDst;
    int i;
    for (i = 0; i < n; i++) dst[i] = (W32_WCHAR)(unsigned char)src[i];
    return n;
}

static int WIN32_ABI w32_WideCharToMultiByte(W32_UINT cp, DWORD fl, const W32_WCHAR* src, int cchSrc,
                                             char* dst, int cchDst, const char* def, W32_BOOL* usedDef)
{
    (void)cp;(void)fl;(void)def;(void)usedDef;
    if (!src) return 0;
    int len = 0;
    if (cchSrc < 0) { while (src[len]) len++; len++; } else len = cchSrc;
    if (!dst || cchDst == 0) return len;
    int n = (len < cchDst) ? len : cchDst;
    int i;
    for (i = 0; i < n; i++) dst[i] = (src[i] < 128) ? (char)src[i] : '?';
    return n;
}

static const char* WIN32_ABI w32_GetCommandLineA(void)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    return pProc ? pProc->cmdLine : "";
}
static const W32_WCHAR* WIN32_ABI w32_GetCommandLineW(void)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    return pProc ? pProc->cmdLineW : NULL;
}

static W32_HMODULE WIN32_ABI w32_GetModuleHandleA(const char* lpName)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return NULL;
    if (!lpName) return (W32_HMODULE)pProc->imageBase;

    char moduleName[128];
    if (!w32_normalize_module_name(lpName, moduleName, sizeof(moduleName)))
        return NULL;
    for (int i = 0; i < WIN32_MAX_DLLS; i++)
        if (pProc->dlls[i].used && pProc->dlls[i].imageBase &&
            k_stricmp(pProc->dlls[i].name, moduleName) == 0)
            return (W32_HMODULE)pProc->dlls[i].imageBase;
    return w32_get_builtin_module(moduleName);
}
static W32_HMODULE WIN32_ABI w32_GetModuleHandleW(const W32_WCHAR* lpName)
{
    if (!lpName) return w32_GetModuleHandleA(NULL);
    char buf[128];
    Win32_WideToAscii(lpName, buf, sizeof(buf));
    return w32_GetModuleHandleA(buf);
}

static W32_HMODULE WIN32_ABI w32_LoadLibraryA(const char* lpLib)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !lpLib || !lpLib[0])
    {
        if (pProc) pProc->dwLastError = 126; // ERROR_MOD_NOT_FOUND
        return NULL;
    }
    char moduleName[128];
    W32_HMODULE builtin = NULL;
    if (w32_normalize_module_name(lpLib, moduleName, sizeof(moduleName)))
        builtin = w32_get_builtin_module(moduleName);
    if (builtin) return builtin;
    W32_HMODULE ext = Win32_LoadExternalDLL(pProc, lpLib);
    if (ext) return ext;
    pProc->dwLastError = 126; // ERROR_MOD_NOT_FOUND
    return NULL;
}
static W32_HMODULE WIN32_ABI w32_LoadLibraryW(const W32_WCHAR* lpLibW)
{
    if (!lpLibW) return w32_LoadLibraryA(NULL);
    char buf[128];
    Win32_WideToAscii(lpLibW, buf, sizeof(buf));
    return w32_LoadLibraryA(buf);
}

static void* WIN32_ABI w32_GetProcAddress(W32_HMODULE hMod, const char* lpProcName)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !hMod || !lpProcName) return NULL;

    const char* builtinName = w32_get_builtin_name_from_handle(hMod);
    if (builtinName)
    {
        if ((QWORD)lpProcName <= 0xFFFFULL) return NULL;
        void* fn = Win32_ResolveImport(builtinName, lpProcName);
        if (!Win32_IsMissingImport(fn)) return fn;
        pProc->dwLastError = 127; // ERROR_PROC_NOT_FOUND
        return NULL;
    }

    for (int i = 0; i < WIN32_MAX_DLLS; i++)
    {
        WIN32_DLL_ENTRY* module = &pProc->dlls[i];
        if (!module->used || !module->imageBase ||
            (W32_HMODULE)module->imageBase != hMod)
            continue;

        QWORD procValue = (QWORD)lpProcName;
        void* fn = (procValue <= 0xFFFFULL) ?
            Win32_LookupPEExportOrdinal(module->imageBase, module->imageSize, (DWORD)procValue) :
            Win32_LookupPEExport(module->imageBase, module->imageSize, lpProcName);
        if (fn) return fn;
        pProc->dwLastError = 127; // ERROR_PROC_NOT_FOUND
        return NULL;
    }
    if ((W32_HMODULE)pProc->imageBase == hMod)
    {
        QWORD procValue = (QWORD)lpProcName;
        void* fn = (procValue <= 0xFFFFULL) ?
            Win32_LookupPEExportOrdinal(pProc->imageBase, (DWORD)pProc->imageSize, (DWORD)procValue) :
            Win32_LookupPEExport(pProc->imageBase, (DWORD)pProc->imageSize, lpProcName);
        if (fn) return fn;
    }
    pProc->dwLastError = 126; // ERROR_MOD_NOT_FOUND
    return NULL;
}

static DWORD WIN32_ABI w32_GetLastError(void) { WIN32_PROCESS* p = Win32_GetCurrentProcess(); return p ? p->dwLastError : 0; }
static void  WIN32_ABI w32_SetLastError(DWORD e) { WIN32_PROCESS* p = Win32_GetCurrentProcess(); if (p) p->dwLastError = e; }
static DWORD WIN32_ABI w32_GetCurrentProcessId(void) { WIN32_PROCESS* p = Win32_GetCurrentProcess(); return p ? (DWORD)(p->qwTaskID & 0xFFFFFFFFULL) : 1; }
static DWORD WIN32_ABI w32_GetCurrentThreadId(void) { return (DWORD)(w32_current_task_id() & 0xFFFFFFFFULL); }
static void  WIN32_ABI w32_OutputDebugStringA(const char* s) { if (s) Win32_ConsoleWrite(Win32_GetCurrentProcess(), s, (DWORD)strlen(s)); }

static void WIN32_ABI w32_ExitProcess(W32_UINT uExitCode)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (pProc)
    {
        pProc->dwExitCode = uExitCode;
        pProc->bExited = TRUE;
        if (pProc->guiConsoleMode && pProc->conWinId != WINDOW_INVALIDID && pProc->conWinId != 0)
        {
            char footer[96];
            SPrintf(footer, "\n[Process exited (code %d) - Close window or press ESC]\n", (int)uExitCode);
            Win32_ConsoleWrite(pProc, footer, (DWORD)strlen(footer));
            EVENT stEvent;
            while (1)
            {
                if (!ReceiveEventFromWindowQueue(pProc->conWinId, &stEvent)) { Sleep(10); continue; }
                if (stEvent.qwType == EVENT_WINDOW_CLOSE) break;
                if (stEvent.qwType == EVENT_KEY_DOWN && stEvent.stKeyEvent.bASCIICode == KEY_ESC) break;
            }
        }
        Win32_CleanupProcess(pProc);
    }
    ExitTask();
    while (1) Sleep(100);
}

static int   WIN32_ABI w32_lstrlenA(const char* s) { return s ? (int)strlen(s) : 0; }
static int   WIN32_ABI w32_lstrlenW(const W32_WCHAR* s) { int n = 0; if (s) while (s[n]) n++; return n; }
static char* WIN32_ABI w32_lstrcpyA(char* d, const char* s) { return strcpy(d, s); }
static char* WIN32_ABI w32_lstrcatA(char* d, const char* s) { return strcat(d, s); }
static int   WIN32_ABI w32_lstrcmpA(const char* a, const char* b) { return strcmp(a, b); }
static void  WIN32_ABI w32_RtlZeroMemory(void* d, QWORD n) { MemSet(d, 0, (int)n); }
static void  WIN32_ABI w32_RtlMoveMemory(void* d, const void* s, QWORD n)
{
    BYTE* bd = (BYTE*)d; const BYTE* bs = (const BYTE*)s;
    if (bd < bs) MemCpy(bd, bs, (int)n);
    else if (bd > bs) { while (n--) bd[n] = bs[n]; }
}

// ============================================================================
// MSVCRT.DLL — Full Stdio FILE*, Stdlib, Strings, Math/Random/Sort
// ============================================================================
static int WIN32_ABI w32_printf(const char* fmt, ...)
{
    char buf[1024]; __builtin_ms_va_list ap; __builtin_ms_va_start(ap, fmt);
    int n = w32_vformat(buf, sizeof(buf), fmt, ap); __builtin_ms_va_end(ap);
    Win32_ConsoleWrite(Win32_GetCurrentProcess(), buf, (DWORD)n);
    return n;
}
static int WIN32_ABI w32_sprintf(char* dst, const char* fmt, ...)
{
    __builtin_ms_va_list ap; __builtin_ms_va_start(ap, fmt);
    int n = w32_vformat(dst, 2048, fmt, ap); __builtin_ms_va_end(ap);
    return n;
}
static int WIN32_ABI w32_snprintf(char* dst, QWORD maxLen, const char* fmt, ...)
{
    __builtin_ms_va_list ap; __builtin_ms_va_start(ap, fmt);
    int n = w32_vformat(dst, (int)maxLen, fmt, ap); __builtin_ms_va_end(ap);
    return n;
}
static int WIN32_ABI w32_puts(const char* s)
{
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    if (s) Win32_ConsoleWrite(p, s, (DWORD)strlen(s));
    Win32_ConsoleWrite(p, "\n", 1); return 1;
}
static int WIN32_ABI w32_putchar(int c)
{
    char ch = (char)c; Win32_ConsoleWrite(Win32_GetCurrentProcess(), &ch, 1); return c;
}

// Standard C FILE* backed by w32_CreateFileA / ReadFile / WriteFile
static void* WIN32_ABI w32_fopen(const char* path, const char* mode)
{
    if (!path || !mode) return NULL;
    DWORD acc = W32_GENERIC_READ, disp = W32_OPEN_EXISTING;
    if (strchr(mode, 'w')) { acc = W32_GENERIC_WRITE | W32_GENERIC_READ; disp = W32_CREATE_ALWAYS; }
    else if (strchr(mode, 'a')) { acc = W32_GENERIC_WRITE | W32_GENERIC_READ; disp = W32_OPEN_ALWAYS; }
    else if (strchr(mode, '+')) { acc = W32_GENERIC_WRITE | W32_GENERIC_READ; }
    W32_HANDLE h = w32_CreateFileA(path, acc, 0, NULL, disp, 0, NULL);
    if (h == W32_INVALID_HANDLE_VALUE) return NULL;
    if (strchr(mode, 'a')) w32_SetFilePointer(h, 0, NULL, W32_FILE_END);
    return (void*)h;
}
static int WIN32_ABI w32_fclose(void* fp) { return w32_CloseHandle((W32_HANDLE)fp) ? 0 : -1; }
static QWORD WIN32_ABI w32_fread(void* ptr, QWORD sz, QWORD nm, void* fp)
{
    DWORD got = 0; if (!sz || !nm) return 0;
    w32_ReadFile((W32_HANDLE)fp, ptr, (DWORD)(sz * nm), &got, NULL);
    return (QWORD)got / sz;
}
static QWORD WIN32_ABI w32_fwrite(const void* ptr, QWORD sz, QWORD nm, void* fp)
{
    DWORD wr = 0; if (!sz || !nm) return 0;
    w32_WriteFile((W32_HANDLE)fp, ptr, (DWORD)(sz * nm), &wr, NULL);
    return (QWORD)wr / sz;
}
static int WIN32_ABI w32_fseek(void* fp, long off, int whence)
{
    return (w32_SetFilePointer((W32_HANDLE)fp, (int)off, NULL, (DWORD)whence) == 0xFFFFFFFFU) ? -1 : 0;
}
static long WIN32_ABI w32_ftell(void* fp)
{
    return (long)w32_SetFilePointer((W32_HANDLE)fp, 0, NULL, W32_FILE_CURRENT);
}
static char* WIN32_ABI w32_fgets(char* buf, int n, void* fp)
{
    if (!buf || n <= 1) return NULL;
    int i = 0;
    while (i < n - 1)
    {
        char c = 0; DWORD got = 0;
        if (!w32_ReadFile((W32_HANDLE)fp, &c, 1, &got, NULL) || got == 0) break;
        buf[i++] = c;
        if (c == '\n') break;
    }
    if (i == 0) return NULL;
    buf[i] = '\0';
    return buf;
}
static int WIN32_ABI w32_fputs(const char* s, void* fp)
{
    if (!s) return -1;
    DWORD wr = 0;
    return w32_WriteFile((W32_HANDLE)fp, s, (DWORD)strlen(s), &wr, NULL) ? 1 : -1;
}
static int WIN32_ABI w32_fprintf(void* fp, const char* fmt, ...)
{
    char buf[1024]; __builtin_ms_va_list ap; __builtin_ms_va_start(ap, fmt);
    int n = w32_vformat(buf, sizeof(buf), fmt, ap); __builtin_ms_va_end(ap);
    DWORD wr = 0;
    w32_WriteFile((W32_HANDLE)fp, buf, (DWORD)n, &wr, NULL);
    return n;
}
static int WIN32_ABI w32_feof(void* fp)
{
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    int idx = file_to_idx((W32_HANDLE)fp);
    return (p && idx >= 0 && p->files[idx].used && p->files[idx].pos >= p->files[idx].size) ? 1 : 0;
}
static int WIN32_ABI w32_fflush(void* fp)
{
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    int idx = file_to_idx((W32_HANDLE)fp);
    if (p && idx >= 0 && p->files[idx].used && p->files[idx].dirty && p->files[idx].writable)
    {
        VFS_WriteFile(p->files[idx].path, p->files[idx].data, p->files[idx].size);
        p->files[idx].dirty = FALSE;
    }
    return 0;
}
static int WIN32_ABI w32_remove(const char* path) { return w32_DeleteFileA(path) ? 0 : -1; }

static void* WIN32_ABI w32_malloc(QWORD sz) { return AllocateMemory(sz ? sz : 16); }
static void* WIN32_ABI w32_calloc(QWORD nm, QWORD sz)
{
    QWORD tot = nm * sz; void* p = AllocateMemory(tot ? tot : 16);
    if (p) MemSet(p, 0, (int)(tot ? tot : 16)); return p;
}
static void* WIN32_ABI w32_realloc(void* ptr, QWORD sz) { return w32_HeapReAlloc(H_HEAP_MAGIC, 0, ptr, sz); }
static void  WIN32_ABI w32_free(void* ptr) { if (ptr) FreeMemory(ptr); }
static void* WIN32_ABI w32_memcpy(void* d, const void* s, QWORD n) { MemCpy(d, s, (int)n); return d; }
static void* WIN32_ABI w32_memmove(void* d, const void* s, QWORD n) { w32_RtlMoveMemory(d, s, n); return d; }
static void* WIN32_ABI w32_memset(void* d, int v, QWORD n) { MemSet(d, (BYTE)v, (int)n); return d; }
static int   WIN32_ABI w32_memcmp(const void* a, const void* b, QWORD n) { return MemCmp(a, b, (int)n); }
static QWORD WIN32_ABI w32_strlen(const char* s) { return s ? (QWORD)strlen(s) : 0; }
static char* WIN32_ABI w32_strcpy(char* d, const char* s) { return strcpy(d, s); }
static char* WIN32_ABI w32_strncpy(char* d, const char* s, QWORD n)
{
    QWORD i; for (i = 0; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = '\0'; return d;
}
static char* WIN32_ABI w32_strcat(char* d, const char* s) { return strcat(d, s); }
static int   WIN32_ABI w32_strcmp(const char* a, const char* b) { return strcmp(a, b); }
static int   WIN32_ABI w32_strncmp(const char* a, const char* b, QWORD n) { return strncmp(a, b, (size_t)n); }
static char* WIN32_ABI w32_strchr(const char* s, int c) { return strchr(s, c); }
static char* WIN32_ABI w32_strrchr(const char* s, int c)
{
    const char* last = NULL;
    if (!s) return NULL;
    do { if (*s == (char)c) last = s; } while (*s++);
    return (char*)last;
}
static char* WIN32_ABI w32_strstr(char* h, char* n) { return strstr(h, n); }
static int   WIN32_ABI w32_atoi(const char* s) { return atoi(s); }
static long  WIN32_ABI w32_strtol(const char* s, char** e, int b) { return strtol(s, e, b); }
static int   WIN32_ABI w32_abs(int x) { return (x < 0) ? -x : x; }
static int   WIN32_ABI w32_tolower_fn(int c) { return k_tolower(c); }
static int   WIN32_ABI w32_toupper_fn(int c) { return k_toupper(c); }
static int   WIN32_ABI w32_isdigit(int c) { return (c >= '0' && c <= '9') ? 1 : 0; }
static int   WIN32_ABI w32_isalpha(int c) { return ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) ? 1 : 0; }
static int   WIN32_ABI w32_isspace(int c) { return (c == ' ' || c == '\t' || c == '\n' || c == '\r') ? 1 : 0; }
static void  WIN32_ABI w32_exit(int code) { w32_ExitProcess((W32_UINT)code); }

static DWORD gs_w32RandSeed = 1234567;
static void WIN32_ABI w32_srand(unsigned int s) { gs_w32RandSeed = s ? s : 1; }
static int  WIN32_ABI w32_rand(void)
{
    gs_w32RandSeed = gs_w32RandSeed * 1103515245U + 12345U;
    return (int)((gs_w32RandSeed >> 16) & 0x7FFF);
}

static void WIN32_ABI w32_qsort(void* base, QWORD nmemb, QWORD size,
                                int (WIN32_ABI *compar)(const void*, const void*))
{
    if (!base || nmemb < 2 || size == 0 || !compar) return;
    BYTE* b = (BYTE*)base;
    BYTE* tmp = (BYTE*)AllocateMemory(size);
    if (!tmp) return;
    QWORD i, j;
    for (i = 1; i < nmemb; i++)
    {
        MemCpy(tmp, b + i * size, (int)size);
        j = i;
        while (j > 0 && compar(b + (j - 1) * size, tmp) > 0)
        {
            MemCpy(b + j * size, b + (j - 1) * size, (int)size);
            j--;
        }
        MemCpy(b + j * size, tmp, (int)size);
    }
    FreeMemory(tmp);
}

// ============================================================================
// ADVAPI32.DLL — In-Memory Windows Registry
// ============================================================================
#define W32_REG_MAX 32
typedef struct {
    BOOL  used;
    char  key[96];
    char  name[48];
    DWORD type;
    BYTE  data[128];
    DWORD len;
} W32_REG_ENTRY;

static W32_REG_ENTRY gs_vReg[W32_REG_MAX];
static char gs_vOpenKeys[8][96];

static int WIN32_ABI w32_RegCreateKeyExA(W32_HKEY hKey, const char* sub, DWORD rsv, char* cls,
                                         DWORD opt, DWORD sam, void* sec, W32_HKEY* phk, DWORD* disp)
{
    (void)hKey;(void)rsv;(void)cls;(void)opt;(void)sam;(void)sec;
    if (disp) *disp = 1;
    static int nextK = 0;
    int slot = nextK++ % 8;
    k_strncpy(gs_vOpenKeys[slot], sub ? sub : "", 96);
    if (phk) *phk = (W32_HKEY)(0x7000ULL + (QWORD)slot);
    return 0;
}
static int WIN32_ABI w32_RegOpenKeyExA(W32_HKEY hKey, const char* sub, DWORD opt, DWORD sam, W32_HKEY* phk)
{
    return w32_RegCreateKeyExA(hKey, sub, 0, NULL, opt, sam, NULL, phk, NULL);
}
static int WIN32_ABI w32_RegSetValueExA(W32_HKEY hKey, const char* name, DWORD rsv, DWORD type, const BYTE* data, DWORD cb)
{
    (void)rsv;
    int kidx = (int)((QWORD)hKey - 0x7000ULL);
    const char* keyPath = (kidx >= 0 && kidx < 8) ? gs_vOpenKeys[kidx] : "";
    int i, freeSlot = -1;
    for (i = 0; i < W32_REG_MAX; i++)
    {
        if (gs_vReg[i].used && strcmp(gs_vReg[i].key, keyPath) == 0 && strcmp(gs_vReg[i].name, name ? name : "") == 0)
        { freeSlot = i; break; }
        if (!gs_vReg[i].used && freeSlot < 0) freeSlot = i;
    }
    if (freeSlot < 0) return 5;
    gs_vReg[freeSlot].used = TRUE;
    k_strncpy(gs_vReg[freeSlot].key, keyPath, 96);
    k_strncpy(gs_vReg[freeSlot].name, name ? name : "", 48);
    gs_vReg[freeSlot].type = type;
    DWORD n = (cb > 128) ? 128 : cb;
    if (data && n > 0) MemCpy(gs_vReg[freeSlot].data, data, (int)n);
    gs_vReg[freeSlot].len = n;
    return 0;
}
static int WIN32_ABI w32_RegQueryValueExA(W32_HKEY hKey, const char* name, DWORD* rsv, DWORD* type, BYTE* data, DWORD* cb)
{
    (void)rsv;
    int kidx = (int)((QWORD)hKey - 0x7000ULL);
    const char* keyPath = (kidx >= 0 && kidx < 8) ? gs_vOpenKeys[kidx] : "";
    int i;
    for (i = 0; i < W32_REG_MAX; i++)
    {
        if (gs_vReg[i].used && strcmp(gs_vReg[i].key, keyPath) == 0 && strcmp(gs_vReg[i].name, name ? name : "") == 0)
        {
            if (type) *type = gs_vReg[i].type;
            if (cb)
            {
                DWORD n = (gs_vReg[i].len < *cb) ? gs_vReg[i].len : *cb;
                if (data && n > 0) MemCpy(data, gs_vReg[i].data, (int)n);
                *cb = gs_vReg[i].len;
            }
            return 0;
        }
    }
    return 2; // ERROR_FILE_NOT_FOUND
}
static int WIN32_ABI w32_RegCloseKey(W32_HKEY hKey) { (void)hKey; return 0; }

// ============================================================================
// SHELL32.DLL — ShellExecuteA
// ============================================================================
static W32_HINSTANCE WIN32_ABI w32_ShellExecuteA(W32_HWND hwnd, const char* op, const char* file,
                                                 const char* params, const char* dir, int show)
{
    (void)hwnd;(void)op;(void)dir;(void)show;
    if (!file) return (W32_HINSTANCE)2;
    char norm[256]; Win32_NormalizePath(file, norm, sizeof(norm));
    return Win32_ExecutePE(norm, params ? params : "", FALSE) ? (W32_HINSTANCE)42 : (W32_HINSTANCE)2;
}

// ============================================================================
// WS2_32.DLL — Winsock2 Mapped to JG OS Native TCP/IP Stack!
// ============================================================================
static int WIN32_ABI w32_WSAStartup(WORD ver, void* lpData) { (void)ver; if (lpData) MemSet(lpData, 0, 16); return 0; }
static int WIN32_ABI w32_WSACleanup(void) { return 0; }
static int WIN32_ABI w32_socket(int af, int type, int proto) { return socket(af, type, proto); }
static int WIN32_ABI w32_connect(int s, void* name, int namelen) { return connect(s, (sockaddr*)name, (socklen_t)namelen); }
static int WIN32_ABI w32_send(int s, const char* buf, int len, int flags) { return send(s, (char*)buf, (size_t)len, flags); }
static int WIN32_ABI w32_recv(int s, char* buf, int len, int flags) { return recv(s, buf, (size_t)len, flags); }
static int WIN32_ABI w32_closesocket(int s) { return sclose(s); }
static WORD  WIN32_ABI w32_htons(WORD v) { return htons(v); }
static DWORD WIN32_ABI w32_htonl(DWORD v) { return htonl(v); }
static DWORD WIN32_ABI w32_inet_addr(const char* cp)
{
    net_ipv4 ip4 = 0;
    return (inet_pton(AF_INET, cp, &ip4) == 1) ? (DWORD)ip4 : 0xFFFFFFFFU;
}

static int WIN32_ABI w32_bind(int s, void* name, int namelen) { return bind(s, (sockaddr*)name, (socklen_t)namelen); }
static int WIN32_ABI w32_sendto(int s, const char* buf, int len, int flags, void* to, int tolen)
{
    (void)to; (void)tolen;
    return send(s, (char*)buf, (size_t)len, flags);
}
static int WIN32_ABI w32_recvfrom(int s, char* buf, int len, int flags, void* from, int* fromlen)
{
    (void)from; (void)fromlen;
    return recv(s, buf, (size_t)len, flags);
}
static int WIN32_ABI w32_setsockopt(int s, int level, int optname, const char* optval, int optlen)
{
    (void)s; (void)level; (void)optname; (void)optval; (void)optlen;
    return 0;
}
static int WIN32_ABI w32_ioctlsocket(int s, int cmd, DWORD* argp)
{
    // FIONBIO = 0x8004667E (standard Winsock2 non-blocking mode ioctl)
    if ((DWORD)cmd == 0x8004667EU && argp)
        return sfcntl(s, 4 /* F_SETFL */, (*argp != 0) ? O_NONBLOCK : 0);
    return 0;
}
static int WIN32_ABI w32_select(int nfds, void* r, void* w, void* e, void* tv)
{
    (void)nfds; (void)r; (void)w; (void)e; (void)tv;
    return 0;
}
static int WIN32_ABI w32_gethostname(char* name, int namelen)
{
    if (name && namelen > 0) k_strncpy(name, "jg-os-pc", namelen);
    return 0;
}

typedef struct {
    char*  h_name;
    char** h_aliases;
    short  h_addrtype;
    short  h_length;
    char** h_addr_list;
} W32_HOSTENT;

static W32_HOSTENT gs_w32HostEnt;
static char  gs_w32HostName[128];
static BYTE  gs_w32HostAddr[4];
static char* gs_w32HostAddrList[2];
static char* gs_w32HostAliases[1] = { NULL };

static void* WIN32_ABI w32_gethostbyname(const char* name)
{
    if (!name || !name[0]) return NULL;
    hostent* he = gethostbyname((char*)name);
    if (!he || !he->h_addr || he->h_length < 4) return NULL;
    k_strncpy(gs_w32HostName, name, sizeof(gs_w32HostName));
    MemCpy(gs_w32HostAddr, he->h_addr, 4);
    FreeMemory(he->h_addr);
    FreeMemory(he);
    gs_w32HostAddrList[0] = (char*)gs_w32HostAddr;
    gs_w32HostAddrList[1] = NULL;
    gs_w32HostEnt.h_name = gs_w32HostName;
    gs_w32HostEnt.h_aliases = gs_w32HostAliases;
    gs_w32HostEnt.h_addrtype = (short)AF_INET;
    gs_w32HostEnt.h_length = 4;
    gs_w32HostEnt.h_addr_list = gs_w32HostAddrList;
    return &gs_w32HostEnt;
}

// ============================================================================
// KERNEL32.DLL — SMP Multithreading, Sync Primitives, Interlocked, FileMapping
// ============================================================================
static WIN32_THREAD_ENTRY* volatile gs_pPendingWin32Thread = NULL;
static volatile BYTE gs_bWin32ThreadLaunchLock = 0;

static void Win32_ChildThreadTrampoline(void)
{
    WIN32_THREAD_ENTRY* pThr = __atomic_load_n(&gs_pPendingWin32Thread, __ATOMIC_ACQUIRE);
    if (!pThr) { ExitTask(); return; }
    pThr->qwTaskID = w32_current_task_id();
    __atomic_store_n(&gs_pPendingWin32Thread, NULL, __ATOMIC_RELEASE);

    DWORD ret = 0;
    if (pThr->entry)
    {
        WIN32_PROCESS* pOwner = (WIN32_PROCESS*)pThr->ownerProc;
        if (pOwner && pOwner->isPE32)
        {
            DWORD p32 = (DWORD)(QWORD)pThr->param;
            ret = WoW64_Call32((DWORD)(QWORD)pThr->entry, 1, &p32);
        }
        else
        {
            __asm__ volatile (
                "push %%rbp\n\t"
                "mov %%rsp, %%rbp\n\t"
                "and $-16, %%rsp\n\t"
                "sub $32, %%rsp\n\t"
                "mov %2, %%rcx\n\t"
                "call *%1\n\t"
                "mov %%rbp, %%rsp\n\t"
                "pop %%rbp\n\t"
                : "=a"(ret)
                : "r"(pThr->entry), "r"(pThr->param)
                : "rcx", "rdx", "r8", "r9", "r10", "r11", "memory"
            );
        }
    }
    pThr->exitCode = ret;
    __atomic_store_n(&pThr->exited, TRUE, __ATOMIC_RELEASE);
    ExitTask();
}

static W32_HANDLE WIN32_ABI w32_CreateThread(void* lpSec, QWORD dwStackSize,
                                             W32_THREADPROC lpStart, void* lpParam,
                                             DWORD dwFlags, DWORD* lpThreadId)
{
    (void)lpSec; (void)dwStackSize; (void)dwFlags;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !lpStart) return NULL;
    int slot = -1, i;
    for (i = 0; i < WIN32_MAX_THREADS; i++)
    {
        if (!pProc->threads[i].used || pProc->threads[i].exited)
        {
            slot = i;
            break;
        }
    }
    if (slot < 0) return NULL;

    WIN32_THREAD_ENTRY* t = &pProc->threads[slot];
    MemSet(t, 0, sizeof(WIN32_THREAD_ENTRY));
    t->used = TRUE;
    t->exited = FALSE;
    t->entry = lpStart;
    t->param = lpParam;
    t->ownerProc = pProc;

    while (__atomic_exchange_n(&gs_bWin32ThreadLaunchLock, 1, __ATOMIC_ACQUIRE) != 0)
        Sleep(1);
    __atomic_store_n(&gs_pPendingWin32Thread, t, __ATOMIC_RELEASE);
    TCB* pTask = CreateTask(TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0,
                            (QWORD)Win32_ChildThreadTrampoline, TASK_LOADBALANCINGID);
    if (!pTask)
    {
        __atomic_store_n(&gs_pPendingWin32Thread, NULL, __ATOMIC_RELEASE);
        __atomic_store_n(&gs_bWin32ThreadLaunchLock, 0, __ATOMIC_RELEASE);
        t->used = FALSE;
        return NULL;
    }
    {
        QWORD waitStart = GetTickCount();
        while (__atomic_load_n(&gs_pPendingWin32Thread, __ATOMIC_ACQUIRE) != NULL)
        {
            if (GetTickCount() - waitStart >= 5000)
            {
                __atomic_store_n(&gs_pPendingWin32Thread, NULL, __ATOMIC_RELEASE);
                break;
            }
            Sleep(1);
        }
    }
    __atomic_store_n(&gs_bWin32ThreadLaunchLock, 0, __ATOMIC_RELEASE);
    if (lpThreadId) *lpThreadId = (DWORD)(t->qwTaskID & 0xFFFFFFFFULL);
    return (W32_HANDLE)(H_THREAD_BASE + (QWORD)slot);
}

static void WIN32_ABI w32_ExitThread(DWORD dwExitCode)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    QWORD tid = w32_current_task_id();
    if (pProc)
    {
        int i;
        for (i = 0; i < WIN32_MAX_THREADS; i++)
        {
            if (pProc->threads[i].used && pProc->threads[i].qwTaskID == tid)
            {
                pProc->threads[i].exitCode = dwExitCode;
                __atomic_store_n(&pProc->threads[i].exited, TRUE, __ATOMIC_RELEASE);
                break;
            }
        }
    }
    ExitTask();
}

static W32_BOOL WIN32_ABI w32_GetExitCodeThread(W32_HANDLE hThread, DWORD* lpExitCode)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = thread_to_idx(hThread);
    if (!pProc || idx < 0 || !pProc->threads[idx].used) return 0;
    if (lpExitCode)
        *lpExitCode = pProc->threads[idx].exited ? pProc->threads[idx].exitCode : W32_STILL_ACTIVE;
    return 1;
}

static W32_BOOL WIN32_ABI w32_TerminateThread(W32_HANDLE hThread, DWORD dwExitCode)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = thread_to_idx(hThread);
    if (!pProc || idx < 0 || !pProc->threads[idx].used) return 0;
    QWORD tid = pProc->threads[idx].qwTaskID;
    BOOL wasRunning = (!pProc->threads[idx].exited && tid != 0);
    pProc->threads[idx].exitCode = dwExitCode;
    pProc->threads[idx].exited = TRUE;
    if (wasRunning)
    {
        // [FIX] 자기 자신이면 상태를 먼저 기록한 뒤 종료(기존엔 EndTask에서 바로 전환되어
        // exited가 기록되지 않았음). 다른 코어에서 실행 중이면 실제로 내려올 때까지 대기해서
        // 호출자가 곧바로 스레드가 쓰던 자원을 해제해도 안전하게 한다.
        if (tid == w32_current_task_id())
            ExitTask();
        EndTask(tid);
        WaitForTaskOffCPU(tid);
    }
    return 1;
}

static W32_BOOL WIN32_ABI w32_SetThreadPriority(W32_HANDLE hThread, int nPriority) { (void)hThread; (void)nPriority; return 1; }
static DWORD WIN32_ABI w32_ResumeThread(W32_HANDLE hThread) { (void)hThread; return 0; }
static DWORD WIN32_ABI w32_SuspendThread(W32_HANDLE hThread) { (void)hThread; return 0; }

static W32_HANDLE WIN32_ABI w32_CreateEventA(void* lpSec, W32_BOOL bManualReset, W32_BOOL bInitialState, const char* lpName)
{
    (void)lpSec;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return NULL;
    int i, slot = -1;
    for (i = 0; i < WIN32_MAX_SYNCOBJS; i++)
    {
        if (pProc->syncObjs[i].used && lpName && lpName[0] && strcmp(pProc->syncObjs[i].name, lpName) == 0)
            return (W32_HANDLE)(H_SYNC_BASE + (QWORD)i);
        if (!pProc->syncObjs[i].used && slot < 0) slot = i;
    }
    if (slot < 0) return NULL;
    WIN32_SYNC_OBJ* o = &pProc->syncObjs[slot];
    MemSet(o, 0, sizeof(WIN32_SYNC_OBJ));
    o->used = TRUE; o->kind = 1; o->manualReset = bManualReset ? TRUE : FALSE;
    o->signaled = bInitialState ? 1 : 0;
    if (lpName) k_strncpy(o->name, lpName, sizeof(o->name));
    return (W32_HANDLE)(H_SYNC_BASE + (QWORD)slot);
}

static W32_HANDLE WIN32_ABI w32_CreateEventW(void* lpSec, W32_BOOL bManual, W32_BOOL bInit, const W32_WCHAR* lpNameW)
{
    char nm[64]; nm[0] = '\0';
    if (lpNameW) Win32_WideToAscii(lpNameW, nm, sizeof(nm));
    return w32_CreateEventA(lpSec, bManual, bInit, nm[0] ? nm : NULL);
}

static W32_BOOL WIN32_ABI w32_SetEvent(W32_HANDLE hEvent)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = sync_to_idx(hEvent);
    if (!pProc || idx < 0 || !pProc->syncObjs[idx].used) return 0;
    pProc->syncObjs[idx].signaled = 1;
    return 1;
}

static W32_BOOL WIN32_ABI w32_ResetEvent(W32_HANDLE hEvent)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = sync_to_idx(hEvent);
    if (!pProc || idx < 0 || !pProc->syncObjs[idx].used) return 0;
    pProc->syncObjs[idx].signaled = 0;
    return 1;
}

static W32_HANDLE WIN32_ABI w32_CreateMutexA(void* lpSec, W32_BOOL bInitialOwner, const char* lpName)
{
    (void)lpSec;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return NULL;
    int i, slot = -1;
    for (i = 0; i < WIN32_MAX_SYNCOBJS; i++)
    {
        if (pProc->syncObjs[i].used && lpName && lpName[0] && strcmp(pProc->syncObjs[i].name, lpName) == 0)
            return (W32_HANDLE)(H_SYNC_BASE + (QWORD)i);
        if (!pProc->syncObjs[i].used && slot < 0) slot = i;
    }
    if (slot < 0) return NULL;
    WIN32_SYNC_OBJ* o = &pProc->syncObjs[slot];
    MemSet(o, 0, sizeof(WIN32_SYNC_OBJ));
    o->used = TRUE; o->kind = 2; o->signaled = bInitialOwner ? 0 : 1;
    if (bInitialOwner) o->ownerTaskID = w32_current_task_id();
    if (lpName) k_strncpy(o->name, lpName, sizeof(o->name));
    return (W32_HANDLE)(H_SYNC_BASE + (QWORD)slot);
}

static W32_HANDLE WIN32_ABI w32_CreateMutexW(void* lpSec, W32_BOOL bOwner, const W32_WCHAR* lpNameW)
{
    char nm[64]; nm[0] = '\0';
    if (lpNameW) Win32_WideToAscii(lpNameW, nm, sizeof(nm));
    return w32_CreateMutexA(lpSec, bOwner, nm[0] ? nm : NULL);
}

static W32_BOOL WIN32_ABI w32_ReleaseMutex(W32_HANDLE hMutex)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = sync_to_idx(hMutex);
    if (!pProc || idx < 0 || !pProc->syncObjs[idx].used) return 0;
    __atomic_store_n(&pProc->syncObjs[idx].ownerTaskID, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&pProc->syncObjs[idx].signaled, 1, __ATOMIC_RELEASE);
    return 1;
}

static W32_HANDLE WIN32_ABI w32_CreateSemaphoreA(void* lpSec, int lInit, int lMax, const char* lpName)
{
    (void)lpSec;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return NULL;
    int i, slot = -1;
    for (i = 0; i < WIN32_MAX_SYNCOBJS; i++) if (!pProc->syncObjs[i].used) { slot = i; break; }
    if (slot < 0) return NULL;
    WIN32_SYNC_OBJ* o = &pProc->syncObjs[slot];
    MemSet(o, 0, sizeof(WIN32_SYNC_OBJ));
    o->used = TRUE; o->kind = 3; o->signaled = lInit; o->maxCount = (lMax > 0) ? lMax : 1;
    if (lpName) k_strncpy(o->name, lpName, sizeof(o->name));
    return (W32_HANDLE)(H_SYNC_BASE + (QWORD)slot);
}

static W32_BOOL WIN32_ABI w32_ReleaseSemaphore(W32_HANDLE hSem, int lRel, int* lpPrev)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = sync_to_idx(hSem);
    if (!pProc || idx < 0 || !pProc->syncObjs[idx].used) return 0;
    if (lpPrev) *lpPrev = pProc->syncObjs[idx].signaled;
    pProc->syncObjs[idx].signaled += lRel;
    if (pProc->syncObjs[idx].signaled > pProc->syncObjs[idx].maxCount)
        pProc->syncObjs[idx].signaled = pProc->syncObjs[idx].maxCount;
    return 1;
}

static BOOL sync_try_acquire(WIN32_PROCESS* pProc, W32_HANDLE hObj)
{
    int tidx = thread_to_idx(hObj);
    if (tidx >= 0 && pProc->threads[tidx].used)
        return pProc->threads[tidx].exited ? TRUE : FALSE;

    int sidx = sync_to_idx(hObj);
    if (sidx >= 0 && pProc->syncObjs[sidx].used)
    {
        WIN32_SYNC_OBJ* o = &pProc->syncObjs[sidx];
        if (o->kind == 1) // Event
        {
            if (o->manualReset)
                return __atomic_load_n(&o->signaled, __ATOMIC_ACQUIRE) ? TRUE : FALSE;
            return __sync_bool_compare_and_swap(&o->signaled, 1, 0) ? TRUE : FALSE;
        }
        else if (o->kind == 2) // Mutex
        {
            QWORD tid = w32_current_task_id();
            if (__atomic_load_n(&o->ownerTaskID, __ATOMIC_ACQUIRE) == tid)
                return TRUE;
            if (__sync_bool_compare_and_swap(&o->signaled, 1, 0))
            {
                __atomic_store_n(&o->ownerTaskID, tid, __ATOMIC_RELEASE);
                return TRUE;
            }
            return FALSE;
        }
        else if (o->kind == 3) // Semaphore
        {
            int cur = __atomic_load_n(&o->signaled, __ATOMIC_ACQUIRE);
            while (cur > 0)
            {
                if (__sync_bool_compare_and_swap(&o->signaled, cur, cur - 1))
                    return TRUE;
                cur = __atomic_load_n(&o->signaled, __ATOMIC_ACQUIRE);
            }
            return FALSE;
        }
    }
    return TRUE;
}

static DWORD WIN32_ABI w32_WaitForSingleObject(W32_HANDLE hHandle, DWORD dwMilliseconds)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return W32_WAIT_FAILED;
    QWORD start = GetTickCount();
    while (1)
    {
        if (sync_try_acquire(pProc, hHandle))
            return W32_WAIT_OBJECT_0;
        if (dwMilliseconds == 0)
            return W32_WAIT_TIMEOUT;
        if (dwMilliseconds != W32_INFINITE && (GetTickCount() - start) >= dwMilliseconds)
            return W32_WAIT_TIMEOUT;
        Sleep(1);
    }
}

static DWORD WIN32_ABI w32_WaitForMultipleObjects(DWORD nCount, const W32_HANDLE* lpHandles,
                                                  W32_BOOL bWaitAll, DWORD dwMilliseconds)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !lpHandles || nCount == 0) return W32_WAIT_FAILED;
    QWORD start = GetTickCount();
    while (1)
    {
        DWORD i;
        if (!bWaitAll)
        {
            for (i = 0; i < nCount; i++)
                if (sync_try_acquire(pProc, lpHandles[i]))
                    return W32_WAIT_OBJECT_0 + i;
        }
        else
        {
            BOOL allDone = TRUE;
            for (i = 0; i < nCount; i++)
            {
                int tidx = thread_to_idx(lpHandles[i]);
                int sidx = sync_to_idx(lpHandles[i]);
                if (tidx >= 0 && pProc->threads[tidx].used && !pProc->threads[tidx].exited) allDone = FALSE;
                else if (sidx >= 0 && pProc->syncObjs[sidx].used && !pProc->syncObjs[sidx].signaled) allDone = FALSE;
            }
            if (allDone)
            {
                for (i = 0; i < nCount; i++) sync_try_acquire(pProc, lpHandles[i]);
                return W32_WAIT_OBJECT_0;
            }
        }
        if (dwMilliseconds == 0) return W32_WAIT_TIMEOUT;
        if (dwMilliseconds != W32_INFINITE && (GetTickCount() - start) >= dwMilliseconds)
            return W32_WAIT_TIMEOUT;
        Sleep(1);
    }
}

static int WIN32_ABI w32_InterlockedIncrement(volatile int* pAddend)
{
    return __sync_add_and_fetch(pAddend, 1);
}
static int WIN32_ABI w32_InterlockedDecrement(volatile int* pAddend)
{
    return __sync_sub_and_fetch(pAddend, 1);
}
static int WIN32_ABI w32_InterlockedExchange(volatile int* pTarget, int val)
{
    return __sync_lock_test_and_set(pTarget, val);
}
static int WIN32_ABI w32_InterlockedCompareExchange(volatile int* pDest, int exch, int comp)
{
    return __sync_val_compare_and_swap(pDest, comp, exch);
}

// Memory-Mapped Files (used by MPQ / game asset loaders like storm.dll)
static W32_HANDLE WIN32_ABI w32_CreateFileMappingA(W32_HANDLE hFile, void* lpSec, DWORD flProtect,
                                                   DWORD dwMaxHigh, DWORD dwMaxLow, const char* lpName)
{
    (void)lpSec; (void)flProtect; (void)dwMaxHigh; (void)lpName;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return NULL;
    int i, slot = -1;
    for (i = 0; i < WIN32_MAX_MAPPINGS; i++) if (!pProc->mappings[i].used) { slot = i; break; }
    if (slot < 0) return NULL;

    WIN32_FILEMAP_ENTRY* m = &pProc->mappings[slot];
    MemSet(m, 0, sizeof(WIN32_FILEMAP_ENTRY));
    int fidx = file_to_idx(hFile);
    if (fidx >= 0 && pProc->files[fidx].used)
    {
        m->used = TRUE;
        m->fileIdx = fidx;
        m->viewPtr = pProc->files[fidx].data;
        m->size = (dwMaxLow > 0) ? (QWORD)dwMaxLow : pProc->files[fidx].size;
        m->ownedBuffer = FALSE;
        return (W32_HANDLE)(H_MAP_BASE + (QWORD)slot);
    }
    // Anonymous pagefile-backed mapping
    QWORD sz = (dwMaxLow > 0) ? (QWORD)dwMaxLow : 65536;
    BYTE* buf = (BYTE*)AllocateMemory(sz);
    if (!buf) return NULL;
    MemSet(buf, 0, (int)sz);
    m->used = TRUE;
    m->fileIdx = -1;
    m->viewPtr = buf;
    m->size = sz;
    m->ownedBuffer = TRUE;
    return (W32_HANDLE)(H_MAP_BASE + (QWORD)slot);
}

static W32_HANDLE WIN32_ABI w32_CreateFileMappingW(W32_HANDLE hFile, void* lpSec, DWORD flProtect,
                                                   DWORD dwMaxHigh, DWORD dwMaxLow, const W32_WCHAR* lpNameW)
{
    char nm[64]; nm[0] = '\0';
    if (lpNameW) Win32_WideToAscii(lpNameW, nm, sizeof(nm));
    return w32_CreateFileMappingA(hFile, lpSec, flProtect, dwMaxHigh, dwMaxLow, nm[0] ? nm : NULL);
}

static void* WIN32_ABI w32_MapViewOfFile(W32_HANDLE hMap, DWORD dwAccess, DWORD dwOffHigh, DWORD dwOffLow, QWORD dwBytes)
{
    (void)dwAccess; (void)dwOffHigh; (void)dwBytes;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = map_to_idx(hMap);
    if (!pProc || idx < 0 || !pProc->mappings[idx].used || !pProc->mappings[idx].viewPtr) return NULL;
    return pProc->mappings[idx].viewPtr + dwOffLow;
}

static W32_BOOL WIN32_ABI w32_UnmapViewOfFile(const void* lpBase) { (void)lpBase; return 1; }
static W32_BOOL WIN32_ABI w32_FlushViewOfFile(const void* lpBase, QWORD dwBytes) { (void)lpBase; (void)dwBytes; return 1; }
static W32_BOOL WIN32_ABI w32_FlushFileBuffers(W32_HANDLE hFile) { (void)hFile; return 1; }
static W32_BOOL WIN32_ABI w32_SetEndOfFile(W32_HANDLE hFile)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = file_to_idx(hFile);
    if (!pProc || idx < 0 || !pProc->files[idx].used) return 0;
    pProc->files[idx].size = pProc->files[idx].pos;
    pProc->files[idx].dirty = TRUE;
    return 1;
}
static W32_BOOL WIN32_ABI w32_GetFileSizeEx(W32_HANDLE hFile, QWORD* lpFileSize)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = file_to_idx(hFile);
    if (!pProc || idx < 0 || !pProc->files[idx].used || !lpFileSize) return 0;
    *lpFileSize = pProc->files[idx].size;
    return 1;
}

// System / Drive / Memory / Module / Resource Helpers
static DWORD WIN32_ABI w32_GetSystemDirectoryA(char* buf, DWORD sz)
{
    const char* p = "C:\\Windows\\System32";
    if (buf && sz > 0) k_strncpy(buf, p, (int)sz);
    return (DWORD)strlen(p);
}
static DWORD WIN32_ABI w32_GetWindowsDirectoryA(char* buf, DWORD sz)
{
    const char* p = "C:\\Windows";
    if (buf && sz > 0) k_strncpy(buf, p, (int)sz);
    return (DWORD)strlen(p);
}
static DWORD WIN32_ABI w32_GetLogicalDrives(void) { return (1U << 2) | (1U << 3); } // C: and D:
static DWORD WIN32_ABI w32_GetDriveTypeA(const char* root) { (void)root; return 3; } // DRIVE_FIXED
static W32_BOOL WIN32_ABI w32_GetDiskFreeSpaceA(const char* root, DWORD* spc, DWORD* bps, DWORD* freeC, DWORD* totalC)
{
    (void)root;
    if (spc) *spc = 8;
    if (bps) *bps = 512;
    if (freeC) *freeC = 16384;
    if (totalC) *totalC = 32768;
    return 1;
}
static void WIN32_ABI w32_GlobalMemoryStatus(W32_MEMORYSTATUS* lpBuf)
{
    if (!lpBuf) return;
    QWORD start = 0, total = 0, meta = 0, used = 0;
    GetDynamicMemoryInformation(&start, &total, &meta, &used);
    lpBuf->dwLength = sizeof(W32_MEMORYSTATUS);
    lpBuf->dwTotalPhys = (DWORD)total;
    lpBuf->dwAvailPhys = (total > used) ? (DWORD)(total - used) : 0;
    lpBuf->dwMemoryLoad = (total > 0) ? (DWORD)((used * 100ULL) / total) : 10;
    lpBuf->dwTotalPageFile = lpBuf->dwTotalPhys;
    lpBuf->dwAvailPageFile = lpBuf->dwAvailPhys;
    lpBuf->dwTotalVirtual = 0x7FFE0000U;
    lpBuf->dwAvailVirtual = 0x60000000U;
}
static void* WIN32_ABI w32_GlobalLock(W32_HANDLE hMem) { return hMem; }
static W32_BOOL WIN32_ABI w32_GlobalUnlock(W32_HANDLE hMem) { (void)hMem; return 1; }
static QWORD WIN32_ABI w32_GlobalSize(W32_HANDLE hMem) { return hMem ? 4096ULL : 0ULL; }
static W32_HANDLE WIN32_ABI w32_GlobalReAlloc(W32_HANDLE hMem, QWORD dwBytes, DWORD uFlags)
{
    (void)uFlags;
    return w32_HeapReAlloc(H_HEAP_MAGIC, 0, hMem, dwBytes);
}
static void WIN32_ABI w32_GetSystemTimeAsFileTime(QWORD* lpFT)
{
    if (!lpFT) return;
    // Epoch offset + ticks in 100ns units
    *lpFT = 134100000000000000ULL + GetTickCount() * 10000ULL;
}
static DWORD WIN32_ABI w32_GetEnvironmentVariableA(const char* lpName, char* lpBuf, DWORD nSize)
{
    if (!lpName) return 0;
    const char* val = NULL;
    if (k_stricmp(lpName, "PATH") == 0) val = "C:\\Windows\\System32;C:\\Windows;C:\\WinApps";
    else if (k_stricmp(lpName, "TEMP") == 0 || k_stricmp(lpName, "TMP") == 0) val = "C:\\Temp";
    else if (k_stricmp(lpName, "USERNAME") == 0) val = "JGUser";
    else if (k_stricmp(lpName, "COMPUTERNAME") == 0) val = "JGOS-PC";
    else if (k_stricmp(lpName, "OS") == 0) val = "Windows_NT";
    if (!val) return 0;
    DWORD len = (DWORD)strlen(val);
    if (lpBuf && nSize > 0) k_strncpy(lpBuf, val, (int)nSize);
    return len;
}
static W32_BOOL WIN32_ABI w32_GetComputerNameA(char* lpBuf, DWORD* lpnSize)
{
    const char* s = "JGOS-PC";
    if (!lpBuf || !lpnSize || *lpnSize < 8) return 0;
    strcpy(lpBuf, s);
    *lpnSize = 7;
    return 1;
}
static W32_BOOL WIN32_ABI w32_GetUserNameA(char* lpBuf, DWORD* lpnSize)
{
    const char* s = "JGUser";
    if (!lpBuf || !lpnSize || *lpnSize < 7) return 0;
    strcpy(lpBuf, s);
    *lpnSize = 6;
    return 1;
}
static W32_BOOL WIN32_ABI w32_FreeLibrary(W32_HMODULE hMod)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !hMod) return 0;
    if (w32_get_builtin_name_from_handle(hMod)) return 1;
    for (int i = 0; i < WIN32_MAX_DLLS; i++)
        if (pProc->dlls[i].used && pProc->dlls[i].imageBase == (BYTE*)hMod)
        {
            // DLLs stay pinned until process teardown while import tables may
            // still reference their code; report success without unsafe unmap.
            return 1;
        }
    return 0;
}
static W32_BOOL WIN32_ABI w32_VirtualProtect(void* addr, QWORD sz, DWORD newProt, DWORD* oldProt)
{
    (void)addr; (void)sz; (void)newProt;
    if (oldProt) *oldProt = 0x40; // PAGE_EXECUTE_READWRITE
    return 1;
}
static W32_HANDLE WIN32_ABI w32_FindResourceA(W32_HMODULE hMod, const char* name, const char* type)
{ (void)hMod; (void)name; (void)type; return NULL; }
static W32_HANDLE WIN32_ABI w32_LoadResource(W32_HMODULE hMod, W32_HANDLE hRes) { (void)hMod; (void)hRes; return NULL; }
static void* WIN32_ABI w32_LockResource(W32_HANDLE hResData) { (void)hResData; return NULL; }
static DWORD WIN32_ABI w32_SizeofResource(W32_HMODULE hMod, W32_HANDLE hRes) { (void)hMod; (void)hRes; return 0; }

static QWORD WIN32_ABI w32_StubUnimplemented(void) { return 0; }

// ============================================================================
// Master Import Resolution Table
// ============================================================================
typedef struct { const char* name; void* func; } WIN32_EXPORT_ENTRY;

static const WIN32_EXPORT_ENTRY gs_vWin32Exports[] = {
    // kernel32.dll
    { "GetStdHandle",              (void*)w32_GetStdHandle },
    { "WriteConsoleA",             (void*)w32_WriteConsoleA },
    { "WriteConsoleW",             (void*)w32_WriteConsoleW },
    { "ReadConsoleA",              (void*)w32_ReadConsoleA },
    { "SetConsoleTitleA",          (void*)w32_SetConsoleTitleA },
    { "CreateFileA",               (void*)w32_CreateFileA },
    { "CreateFileW",               (void*)w32_CreateFileW },
    { "ReadFile",                  (void*)w32_ReadFile },
    { "WriteFile",                 (void*)w32_WriteFile },
    { "CloseHandle",               (void*)w32_CloseHandle },
    { "SetFilePointer",            (void*)w32_SetFilePointer },
    { "GetFileSize",               (void*)w32_GetFileSize },
    { "GetFileAttributesA",        (void*)w32_GetFileAttributesA },
    { "GetFileAttributesW",        (void*)w32_GetFileAttributesW },
    { "DeleteFileA",               (void*)w32_DeleteFileA },
    { "DeleteFileW",               (void*)w32_DeleteFileW },
    { "CreateDirectoryA",          (void*)w32_CreateDirectoryA },
    { "CreateDirectoryW",          (void*)w32_CreateDirectoryW },
    { "RemoveDirectoryA",          (void*)w32_RemoveDirectoryA },
    { "RemoveDirectoryW",          (void*)w32_RemoveDirectoryW },
    { "CopyFileA",                 (void*)w32_CopyFileA },
    { "CopyFileW",                 (void*)w32_CopyFileW },
    { "MoveFileA",                 (void*)w32_MoveFileA },
    { "MoveFileW",                 (void*)w32_MoveFileW },
    { "FindFirstFileA",            (void*)w32_FindFirstFileA },
    { "FindFirstFileW",            (void*)w32_FindFirstFileW },
    { "FindNextFileA",             (void*)w32_FindNextFileA },
    { "FindNextFileW",             (void*)w32_FindNextFileW },
    { "FindClose",                 (void*)w32_FindClose },
    { "GetCurrentDirectoryA",      (void*)w32_GetCurrentDirectoryA },
    { "GetCurrentDirectoryW",      (void*)w32_GetCurrentDirectoryW },
    { "SetCurrentDirectoryA",      (void*)w32_SetCurrentDirectoryA },
    { "SetCurrentDirectoryW",      (void*)w32_SetCurrentDirectoryW },
    { "GetTempPathA",              (void*)w32_GetTempPathA },
    { "GetModuleFileNameA",        (void*)w32_GetModuleFileNameA },
    { "GetProcessHeap",            (void*)w32_GetProcessHeap },
    { "HeapAlloc",                 (void*)w32_HeapAlloc },
    { "HeapReAlloc",               (void*)w32_HeapReAlloc },
    { "HeapFree",                  (void*)w32_HeapFree },
    { "VirtualAlloc",              (void*)w32_VirtualAlloc },
    { "VirtualFree",               (void*)w32_VirtualFree },
    { "GlobalAlloc",               (void*)w32_GlobalAlloc },
    { "GlobalFree",                (void*)w32_GlobalFree },
    { "LocalAlloc",                (void*)w32_GlobalAlloc },
    { "LocalFree",                 (void*)w32_GlobalFree },
    { "GetTickCount",              (void*)w32_GetTickCount },
    { "GetTickCount64",            (void*)w32_GetTickCount64 },
    { "Sleep",                     (void*)w32_Sleep },
    { "GetLocalTime",              (void*)w32_GetLocalTime },
    { "GetSystemTime",             (void*)w32_GetLocalTime },
    { "QueryPerformanceCounter",   (void*)w32_QueryPerformanceCounter },
    { "QueryPerformanceFrequency", (void*)w32_QueryPerformanceFrequency },
    { "GetStartupInfoA",           (void*)w32_GetStartupInfoA },
    { "GetVersionExA",             (void*)w32_GetVersionExA },
    { "GetSystemInfo",             (void*)w32_GetSystemInfo },
    { "IsDebuggerPresent",         (void*)w32_IsDebuggerPresent },
    { "TlsAlloc",                  (void*)w32_TlsAlloc },
    { "TlsGetValue",               (void*)w32_TlsGetValue },
    { "TlsSetValue",               (void*)w32_TlsSetValue },
    { "TlsFree",                   (void*)w32_TlsFree },
    { "InitializeCriticalSection", (void*)w32_InitCritSec },
    { "InitializeCriticalSectionAndSpinCount", (void*)w32_InitCritSecAndSpin },
    { "InitializeCriticalSectionEx", (void*)w32_InitCritSecEx },
    { "EnterCriticalSection",      (void*)w32_EnterCritSec },
    { "TryEnterCriticalSection",   (void*)w32_TryEnterCritSec },
    { "LeaveCriticalSection",      (void*)w32_LeaveCritSec },
    { "DeleteCriticalSection",     (void*)w32_DeleteCritSec },
    { "MultiByteToWideChar",       (void*)w32_MultiByteToWideChar },
    { "WideCharToMultiByte",       (void*)w32_WideCharToMultiByte },
    { "GetCommandLineA",           (void*)w32_GetCommandLineA },
    { "GetCommandLineW",           (void*)w32_GetCommandLineW },
    { "GetModuleHandleA",          (void*)w32_GetModuleHandleA },
    { "GetModuleHandleW",          (void*)w32_GetModuleHandleW },
    { "LoadLibraryA",              (void*)w32_LoadLibraryA },
    { "LoadLibraryW",              (void*)w32_LoadLibraryW },
    { "GetProcAddress",            (void*)w32_GetProcAddress },
    { "GetLastError",              (void*)w32_GetLastError },
    { "SetLastError",              (void*)w32_SetLastError },
    { "GetCurrentProcessId",       (void*)w32_GetCurrentProcessId },
    { "GetCurrentThreadId",        (void*)w32_GetCurrentThreadId },
    { "OutputDebugStringA",        (void*)w32_OutputDebugStringA },
    { "ExitProcess",               (void*)w32_ExitProcess },
    { "lstrlenA",                  (void*)w32_lstrlenA },
    { "lstrlenW",                  (void*)w32_lstrlenW },
    { "lstrcpyA",                  (void*)w32_lstrcpyA },
    { "lstrcatA",                  (void*)w32_lstrcatA },
    { "lstrcmpA",                  (void*)w32_lstrcmpA },
    { "RtlZeroMemory",             (void*)w32_RtlZeroMemory },
    { "RtlMoveMemory",             (void*)w32_RtlMoveMemory },
    { "RtlCopyMemory",             (void*)w32_RtlMoveMemory },
    { "wsprintfA",                 (void*)w32_sprintf },

    // msvcrt.dll / ucrtbase.dll
    { "printf",                    (void*)w32_printf },
    { "sprintf",                   (void*)w32_sprintf },
    { "snprintf",                  (void*)w32_snprintf },
    { "_snprintf",                 (void*)w32_snprintf },
    { "puts",                      (void*)w32_puts },
    { "putchar",                   (void*)w32_putchar },
    { "fopen",                     (void*)w32_fopen },
    { "fclose",                    (void*)w32_fclose },
    { "fread",                     (void*)w32_fread },
    { "fwrite",                    (void*)w32_fwrite },
    { "fseek",                     (void*)w32_fseek },
    { "ftell",                     (void*)w32_ftell },
    { "fgets",                     (void*)w32_fgets },
    { "fputs",                     (void*)w32_fputs },
    { "fprintf",                   (void*)w32_fprintf },
    { "feof",                      (void*)w32_feof },
    { "fflush",                    (void*)w32_fflush },
    { "remove",                    (void*)w32_remove },
    { "malloc",                    (void*)w32_malloc },
    { "calloc",                    (void*)w32_calloc },
    { "realloc",                   (void*)w32_realloc },
    { "free",                      (void*)w32_free },
    { "memcpy",                    (void*)w32_memcpy },
    { "memmove",                   (void*)w32_memmove },
    { "memset",                    (void*)w32_memset },
    { "memcmp",                    (void*)w32_memcmp },
    { "strlen",                    (void*)w32_strlen },
    { "strcpy",                    (void*)w32_strcpy },
    { "strncpy",                   (void*)w32_strncpy },
    { "strcat",                    (void*)w32_strcat },
    { "strcmp",                    (void*)w32_strcmp },
    { "strncmp",                   (void*)w32_strncmp },
    { "strchr",                    (void*)w32_strchr },
    { "strrchr",                   (void*)w32_strrchr },
    { "strstr",                    (void*)w32_strstr },
    { "atoi",                      (void*)w32_atoi },
    { "strtol",                    (void*)w32_strtol },
    { "abs",                       (void*)w32_abs },
    { "tolower",                   (void*)w32_tolower_fn },
    { "toupper",                   (void*)w32_toupper_fn },
    { "isdigit",                   (void*)w32_isdigit },
    { "isalpha",                   (void*)w32_isalpha },
    { "isspace",                   (void*)w32_isspace },
    { "srand",                     (void*)w32_srand },
    { "rand",                      (void*)w32_rand },
    { "qsort",                     (void*)w32_qsort },
    { "exit",                      (void*)w32_exit },
    { "_exit",                     (void*)w32_exit },

    // advapi32.dll
    { "RegCreateKeyExA",           (void*)w32_RegCreateKeyExA },
    { "RegOpenKeyExA",             (void*)w32_RegOpenKeyExA },
    { "RegSetValueExA",            (void*)w32_RegSetValueExA },
    { "RegQueryValueExA",          (void*)w32_RegQueryValueExA },
    { "RegCloseKey",               (void*)w32_RegCloseKey },

    // shell32.dll
    { "ShellExecuteA",             (void*)w32_ShellExecuteA },

    // ws2_32.dll (Winsock2)
    { "WSAStartup",                (void*)w32_WSAStartup },
    { "WSACleanup",                (void*)w32_WSACleanup },
    { "socket",                    (void*)w32_socket },
    { "connect",                   (void*)w32_connect },
    { "send",                      (void*)w32_send },
    { "recv",                      (void*)w32_recv },
    { "closesocket",               (void*)w32_closesocket },
    { "htons",                     (void*)w32_htons },
    { "htonl",                     (void*)w32_htonl },
    { "ntohs",                     (void*)w32_htons },
    { "ntohl",                     (void*)w32_htonl },
    { "inet_addr",                 (void*)w32_inet_addr },
    { "bind",                      (void*)w32_bind },
    { "sendto",                    (void*)w32_sendto },
    { "recvfrom",                  (void*)w32_recvfrom },
    { "setsockopt",                (void*)w32_setsockopt },
    { "ioctlsocket",               (void*)w32_ioctlsocket },
    { "select",                    (void*)w32_select },
    { "gethostname",               (void*)w32_gethostname },
    { "gethostbyname",             (void*)w32_gethostbyname },

    // kernel32.dll — Multithreading, Sync, Interlocked, FileMapping, System
    { "CreateThread",              (void*)w32_CreateThread },
    { "ExitThread",                (void*)w32_ExitThread },
    { "GetExitCodeThread",         (void*)w32_GetExitCodeThread },
    { "TerminateThread",           (void*)w32_TerminateThread },
    { "SetThreadPriority",         (void*)w32_SetThreadPriority },
    { "ResumeThread",              (void*)w32_ResumeThread },
    { "SuspendThread",             (void*)w32_SuspendThread },
    { "CreateEventA",              (void*)w32_CreateEventA },
    { "CreateEventW",              (void*)w32_CreateEventW },
    { "SetEvent",                  (void*)w32_SetEvent },
    { "ResetEvent",                (void*)w32_ResetEvent },
    { "PulseEvent",                (void*)w32_SetEvent },
    { "CreateMutexA",              (void*)w32_CreateMutexA },
    { "CreateMutexW",              (void*)w32_CreateMutexW },
    { "ReleaseMutex",              (void*)w32_ReleaseMutex },
    { "CreateSemaphoreA",          (void*)w32_CreateSemaphoreA },
    { "ReleaseSemaphore",          (void*)w32_ReleaseSemaphore },
    { "WaitForSingleObject",       (void*)w32_WaitForSingleObject },
    { "WaitForMultipleObjects",    (void*)w32_WaitForMultipleObjects },
    { "InterlockedIncrement",      (void*)w32_InterlockedIncrement },
    { "InterlockedDecrement",      (void*)w32_InterlockedDecrement },
    { "InterlockedExchange",       (void*)w32_InterlockedExchange },
    { "InterlockedCompareExchange",(void*)w32_InterlockedCompareExchange },
    { "CreateFileMappingA",        (void*)w32_CreateFileMappingA },
    { "CreateFileMappingW",        (void*)w32_CreateFileMappingW },
    { "MapViewOfFile",             (void*)w32_MapViewOfFile },
    { "UnmapViewOfFile",           (void*)w32_UnmapViewOfFile },
    { "FlushViewOfFile",           (void*)w32_FlushViewOfFile },
    { "FlushFileBuffers",          (void*)w32_FlushFileBuffers },
    { "SetEndOfFile",              (void*)w32_SetEndOfFile },
    { "GetFileSizeEx",             (void*)w32_GetFileSizeEx },
    { "GetSystemDirectoryA",       (void*)w32_GetSystemDirectoryA },
    { "GetWindowsDirectoryA",      (void*)w32_GetWindowsDirectoryA },
    { "GetLogicalDrives",          (void*)w32_GetLogicalDrives },
    { "GetDriveTypeA",             (void*)w32_GetDriveTypeA },
    { "GetDiskFreeSpaceA",         (void*)w32_GetDiskFreeSpaceA },
    { "GlobalMemoryStatus",        (void*)w32_GlobalMemoryStatus },
    { "GlobalLock",                (void*)w32_GlobalLock },
    { "GlobalUnlock",              (void*)w32_GlobalUnlock },
    { "GlobalSize",                (void*)w32_GlobalSize },
    { "GlobalReAlloc",             (void*)w32_GlobalReAlloc },
    { "GetSystemTimeAsFileTime",   (void*)w32_GetSystemTimeAsFileTime },
    { "GetEnvironmentVariableA",   (void*)w32_GetEnvironmentVariableA },
    { "GetComputerNameA",          (void*)w32_GetComputerNameA },
    { "GetUserNameA",              (void*)w32_GetUserNameA },
    { "FreeLibrary",               (void*)w32_FreeLibrary },
    { "VirtualProtect",            (void*)w32_VirtualProtect },
    { "FindResourceA",             (void*)w32_FindResourceA },
    { "LoadResource",              (void*)w32_LoadResource },
    { "LockResource",              (void*)w32_LockResource },
    { "SizeofResource",            (void*)w32_SizeofResource },
    { NULL, NULL }
};

BOOL Win32_IsMissingImport(const void* fn)
{
    return !fn || fn == (void*)w32_StubUnimplemented;
}

void* Win32_ResolveImport(const char* szDllName, const char* szFuncName)
{
    (void)szDllName;
    if (!szFuncName) return (void*)w32_StubUnimplemented;

    int i;
    for (i = 0; gs_vWin32Exports[i].name != NULL; i++)
    {
        if (strcmp(gs_vWin32Exports[i].name, szFuncName) == 0)
            return gs_vWin32Exports[i].func;
    }

    void* guiFn = Win32_ResolveGUIImport(szFuncName);
    if (guiFn) return guiFn;

    void* dxFn = Win32_ResolveDirectXImport(szFuncName);
    if (dxFn) return dxFn;

    return (void*)w32_StubUnimplemented;
}
