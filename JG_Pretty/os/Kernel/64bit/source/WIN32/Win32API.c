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
#include "../PCI.h"
#include "../USB/usb.h"
#include "../USB/usb_hc.h"
#include "../Synchronization.h"
#include "../NETPROTOCOL/socket.h"
#include "../NETPROTOCOL/fcntl.h"
#include "../NETPROTOCOL/eth.h"
#include "../NETPROTOCOL/if.h"
#include "../NETPROTOCOL/dhcp.h"
#include "../NETPROTOCOL/dns.h"
#include "../DebugLog.h"
#include "../HangulIME.h"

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
    BOOL wholeFile = !f->writable && dwDisp == W32_OPEN_EXISTING;
    if (wholeFile)
    {
        QWORD realSz = VFS_GetFileSize(f->path);
        if (realSz > 0 && realSz <= 32ULL * 1024 * 1024)
            initCap = realSz;
        else if (realSz > 0 && (dwFlags & 0x08000000U))
            return W32_INVALID_HANDLE_VALUE;
        else
            wholeFile = FALSE;
    }
    f->data = (BYTE*)AllocateMemory(initCap);
    if (!f->data) return W32_INVALID_HANDLE_VALUE;
    f->capacity = initCap;

    if (dwDisp == W32_CREATE_NEW)
    {
        if (!f->writable || !VFS_WriteNewFile(f->path, f->data, 0))
        {
            FreeMemory(f->data);
            f->data = NULL;
            return W32_INVALID_HANDLE_VALUE;
        }
    }
    else if (dwDisp == W32_OPEN_EXISTING || dwDisp == W32_OPEN_ALWAYS)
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
        W32_BOOL ok = 1;
        if (f->dirty && f->writable && f->data)
            ok = VFS_WriteFile(f->path, f->data, f->size) ? 1 : 0;
        if (f->data) FreeMemory(f->data);
        f->data = NULL; f->used = FALSE;
        return ok;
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
static int jg_ends_ci(const char* s, const char* suffix);
static int WIN32_ABI w32_JG_LaunchFile(const char* path, char* errBuf, int errCap);

static W32_HINSTANCE WIN32_ABI w32_ShellExecuteA(W32_HWND hwnd, const char* op, const char* file,
                                                 const char* params, const char* dir, int show)
{
    (void)hwnd;(void)op;(void)dir;(void)show;
    if (!file) return (W32_HINSTANCE)2;
    char norm[256]; Win32_NormalizePath(file, norm, sizeof(norm));
    if (jg_ends_ci(norm, ".png") || jg_ends_ci(norm, ".bmp") ||
        jg_ends_ci(norm, ".jpg") || jg_ends_ci(norm, ".jpeg"))
        return w32_JG_LaunchFile(norm, NULL, 0) ? (W32_HINSTANCE)42 : (W32_HINSTANCE)2;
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
static int WIN32_ABI w32_WSAGetLastError(void)
{
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    return p ? (int)p->dwLastError : 0;
}
static void WIN32_ABI w32_WSASetLastError(int err)
{
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    if (p) p->dwLastError = (DWORD)err;
}
static int WIN32_ABI w32_listen(int s, int backlog) { return listen(s, backlog); }
static int WIN32_ABI w32_accept(int s, void* addr, int* addrlen)
{
    socklen_t sl = addrlen ? (socklen_t)(*addrlen) : 0;
    int r = accept(s, (struct sockaddr*)addr, addrlen ? &sl : NULL);
    if (addrlen) *addrlen = (int)sl;
    return r;
}
static int WIN32_ABI w32_WSASocketA(int af, int type, int proto, void* lpProtocolInfo, DWORD g, DWORD flags)
{
    (void)lpProtocolInfo; (void)g; (void)flags;
    return socket(af, type, proto);
}

typedef struct W32_SOCKADDR_IN {
    short sin_family;
    WORD  sin_port;
    DWORD sin_addr;
    char  sin_zero[8];
} W32_SOCKADDR_IN;

typedef struct W32_ADDRINFOA {
    int                   ai_flags;
    int                   ai_family;
    int                   ai_socktype;
    int                   ai_protocol;
    QWORD                 ai_addrlen;
    char*                 ai_canonname;
    struct W32_SOCKADDR_IN* ai_addr;
    struct W32_ADDRINFOA* ai_next;
} W32_ADDRINFOA;

static int parse_atoi_simple(const char* s)
{
    int v = 0;
    if (!s) return 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    return v;
}

static int parse_ipv4_dotted(const char* s, DWORD* outNetOrder)
{
    if (!s || !outNetOrder) return 0;
    BYTE b[4] = {0, 0, 0, 0};
    const char* p = s;
    for (int i = 0; i < 4; i++)
    {
        if (*p < '0' || *p > '9') return 0;
        int v = 0;
        while (*p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); p++; }
        if (v < 0 || v > 255) return 0;
        b[i] = (BYTE)v;
        if (i < 3) { if (*p != '.') return 0; p++; }
    }
    if (*p != '\0') return 0;
    MemCpy(outNetOrder, b, 4);
    return 1;
}

static int WIN32_ABI w32_getaddrinfo(const char* node, const char* service,
                                     const W32_ADDRINFOA* hints, W32_ADDRINFOA** res)
{
    if (!res) return -1;
    *res = NULL;
    DWORD ip = 0;
    if (!node || !node[0])
    {
        if (hints && (hints->ai_flags & 1)) ip = 0; /* AI_PASSIVE -> INADDR_ANY */
        else { BYTE lo[4] = {127, 0, 0, 1}; MemCpy(&ip, lo, 4); }
    }
    else if (!parse_ipv4_dotted(node, &ip))
    {
        hostent* he = gethostbyname((char*)node);
        if (!he || !he->h_addr || he->h_length < 4) return 11001; /* WSAHOST_NOT_FOUND */
        MemCpy(&ip, he->h_addr, 4);
        FreeMemory(he->h_addr);
        FreeMemory(he);
    }
    int port = service ? parse_atoi_simple(service) : 0;
    W32_ADDRINFOA* ai = (W32_ADDRINFOA*)AllocateMemory(sizeof(W32_ADDRINFOA));
    W32_SOCKADDR_IN* sa = (W32_SOCKADDR_IN*)AllocateMemory(sizeof(W32_SOCKADDR_IN));
    if (!ai || !sa)
    {
        if (ai) FreeMemory(ai);
        if (sa) FreeMemory(sa);
        return 8; /* WSA_NOT_ENOUGH_MEMORY */
    }
    MemSet(ai, 0, sizeof(*ai));
    MemSet(sa, 0, sizeof(*sa));
    sa->sin_family = (short)AF_INET;
    sa->sin_port = htons((WORD)port);
    sa->sin_addr = ip;
    ai->ai_family = (int)AF_INET;
    ai->ai_socktype = hints ? hints->ai_socktype : 1; /* SOCK_STREAM */
    ai->ai_protocol = hints ? hints->ai_protocol : 6; /* IPPROTO_TCP */
    ai->ai_addrlen = sizeof(W32_SOCKADDR_IN);
    ai->ai_addr = sa;
    ai->ai_next = NULL;
    *res = ai;
    return 0;
}

static void WIN32_ABI w32_freeaddrinfo(W32_ADDRINFOA* ai)
{
    while (ai)
    {
        W32_ADDRINFOA* next = ai->ai_next;
        if (ai->ai_addr) FreeMemory(ai->ai_addr);
        if (ai->ai_canonname) FreeMemory(ai->ai_canonname);
        FreeMemory(ai);
        ai = next;
    }
}
static WORD  WIN32_ABI w32_ntohs(WORD v) { return ntohs(v); }
static DWORD WIN32_ABI w32_ntohl(DWORD v) { return ntohl(v); }
static int WIN32_ABI w32_shutdown(int s, int how) { (void)s; (void)how; return 0; }
static int WIN32_ABI w32_getpeername(int s, void* name, int* namelen) { (void)s; (void)name; if (namelen) *namelen = 0; return -1; }
static int WIN32_ABI w32_getsockname(int s, void* name, int* namelen) { (void)s; (void)name; if (namelen) *namelen = 0; return -1; }
static char* WIN32_ABI w32_inet_ntoa(DWORD addr)
{
    static char ipBuf[20];
    BYTE* b = (BYTE*)&addr;
    SPrintf(ipBuf, "%u.%u.%u.%u", (DWORD)b[0], (DWORD)b[1], (DWORD)b[2], (DWORD)b[3]);
    return ipBuf;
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
static DWORD WIN32_ABI w32_GetLogicalDrives(void)
{
    VFS_VOLUME_INFO vols[VFS_MAX_VOLUMES];
    int cnt = VFS_CopyVolumeSnapshot(vols);
    DWORD mask = 0;
    for (int i = 0; i < cnt; i++)
    {
        char ch = vols[i].letter;
        if (ch >= 'A' && ch <= 'Z') mask |= (1U << (ch - 'A'));
        else if (ch >= 'a' && ch <= 'z') mask |= (1U << (ch - 'a'));
    }
    return mask ? mask : ((1U << 2) | (1U << 3));
}
static DWORD WIN32_ABI w32_GetDriveTypeA(const char* root)
{
    char path[256];
    Win32_NormalizePath(root && root[0] ? root : ".", path, sizeof(path));
    VFS_VOLUME_INFO volumes[VFS_MAX_VOLUMES];
    int count = VFS_CopyVolumeSnapshot(volumes);
    for (int i = 0; i < count; ++i)
        if (volumes[i].letter == path[0] || volumes[i].letter + ('a' - 'A') == path[0])
            return volumes[i].bus == BLOCKDEV_BUS_USB ? 2 : 3;
    return 1;
}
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

// ============================================================================
// JG OS Hardware Device Enumeration & Windows .INF/.SYS Driver Binding Bridge
// ============================================================================
typedef struct {
    DWORD busType;          // 1=PCI, 2=USB
    WORD  vendorId;
    WORD  deviceId;
    WORD  subsysVendor;
    WORD  subsysDevice;
    BYTE  classCode;
    BYTE  subclassCode;
    BYTE  progIf;
    BYTE  revId;
    BYTE  bus;              // PCI bus or USB speed (1=FS,2=LS,3=HS,4=SS)
    BYTE  slot;             // PCI slot or USB addr
    BYTE  func;             // PCI func or USB configs
    BYTE  irq;              // PCI IRQ
    QWORD bar0;             // PCI BAR0 physical address
    DWORD status;           // 0=Unknown, 1=Kernel Native, 2=Win INF Bound, 3=Win INF+SYS Verified
    DWORD sysEntryRva;
    char  hwId[64];
    char  compatId[64];
    char  kernelDriver[32];
    char  devDesc[80];
    char  provider[48];
    char  driverVer[32];
    char  infPath[128];
    char  sysName[64];
} JG_HW_DEVICE;

#define JG_MAX_WIN_BINDINGS 64
typedef struct {
    BOOL  used;
    DWORD status;
    DWORD sysEntryRva;
    char  hwId[64];
    char  devDesc[80];
    char  provider[48];
    char  driverVer[32];
    char  infPath[128];
    char  sysName[64];
} JG_WIN_BINDING;

static JG_WIN_BINDING gs_winBindings[JG_MAX_WIN_BINDINGS];

static const char* jg_pci_native_driver(const pciDev_t* dev)
{
    if (!dev) return "None";
    if (dev->classID == 0x0C && dev->subclassID == 0x03)
    {
        if (dev->interfaceID == 0x30) return "xhci";
        if (dev->interfaceID == 0x20) return "ehci";
        if (dev->interfaceID == 0x10) return "ohci";
        if (dev->interfaceID == 0x00) return "uhci";
    }
    if (dev->classID == 0x02 && dev->subclassID == 0x00)
    {
        if (dev->vendorID == 0x10EC) return "rtl8169";
        if (dev->vendorID == 0x8086) return "e1000";
        if (dev->vendorID == 0x1022) return "pcnet32";
    }
    if (dev->classID == 0x02 && dev->subclassID == 0x80)
    {
        if (dev->vendorID == 0x8086) return "Netwtw10.sys";
        if (dev->vendorID == 0x10EC) return "rtwlane.sys";
        return "wlan64.sys";
    }
    if (dev->classID == 0x01)
    {
        if (dev->subclassID == 0x08 && dev->interfaceID == 0x02) return "nvme";
        if (dev->subclassID == 0x06 && dev->interfaceID == 0x01) return "ahci";
        if (dev->subclassID == 0x01) return "ide_ata";
    }
    if (dev->classID == 0x04)
    {
        if (dev->subclassID == 0x03) return "hda_audio";
        if (dev->subclassID == 0x01) return "ac97_audio";
    }
    if (dev->classID == 0x03)
    {
        if (dev->vendorID == 0x8086) return "igdkmd64.sys";
        return "uefi_gop";
    }
    if (dev->classID == 0x06) return "pci_bridge";
    return "None";
}

static void jg_apply_win_binding(JG_HW_DEVICE* d)
{
    for (int i = 0; i < JG_MAX_WIN_BINDINGS; i++)
    {
        if (gs_winBindings[i].used && k_stricmp(gs_winBindings[i].hwId, d->hwId) == 0)
        {
            d->status = gs_winBindings[i].status;
            d->sysEntryRva = gs_winBindings[i].sysEntryRva;
            if (gs_winBindings[i].devDesc[0]) k_strncpy(d->devDesc, gs_winBindings[i].devDesc, sizeof(d->devDesc));
            k_strncpy(d->provider, gs_winBindings[i].provider, sizeof(d->provider));
            k_strncpy(d->driverVer, gs_winBindings[i].driverVer, sizeof(d->driverVer));
            k_strncpy(d->infPath, gs_winBindings[i].infPath, sizeof(d->infPath));
            k_strncpy(d->sysName, gs_winBindings[i].sysName, sizeof(d->sysName));
            return;
        }
    }

    /* Default automatic binding for Intel HD Graphics 530 (Skylake GT2) using WinApps/Drivers/igdkmd64.sys */
    if (d->busType == 1 && d->classCode == 0x03 && d->vendorId == 0x8086)
    {
        const char* model = "Intel(R) HD Graphics 530 (Skylake GT2)";
        if (d->deviceId == 0x1912)      model = "Intel(R) HD Graphics 530 (Skylake DT GT2)";
        else if (d->deviceId == 0x191B) model = "Intel(R) HD Graphics 530 (Skylake Halo GT2)";
        else if (d->deviceId == 0x191D) model = "Intel(R) HD Graphics P530 (Skylake WKS GT2)";
        else if (d->deviceId == 0x1916) model = "Intel(R) HD Graphics 520 (Skylake ULT GT2)";
        else if (d->deviceId == 0x191E) model = "Intel(R) HD Graphics 515 (Skylake ULX GT2)";
        else if (d->deviceId == 0x1902) model = "Intel(R) HD Graphics 510 (Skylake DT GT1)";
        else if (d->deviceId == 0x1926) model = "Intel(R) Iris Graphics 540 (Skylake GT3e)";
        else if (d->deviceId == 0x193B) model = "Intel(R) Iris Pro Graphics 580 (Skylake GT4e)";

        char infLoc[128];
        k_strncpy(infLoc, "H:/WinApps/Drivers/igdlh64.inf", sizeof(infLoc));
        VFS_VOLUME_INFO vols[VFS_MAX_VOLUMES];
        int vcnt = VFS_CopyVolumeSnapshot(vols);
        for (int vi = 0; vi < vcnt; vi++)
        {
            char cand[96];
            SPrintf(cand, "%c:/WinApps/Drivers/igdkmd64.sys", vols[vi].letter);
            if (VFS_GetFileSize(cand) > 0)
            {
                SPrintf(infLoc, "%c:/WinApps/Drivers/igdlh64.inf", vols[vi].letter);
                break;
            }
        }

        d->status = 3U; /* Win INF+SYS Verified */
        d->sysEntryRva = 0x1020U;
        k_strncpy(d->devDesc, model, sizeof(d->devDesc));
        k_strncpy(d->provider, "Intel Corporation", sizeof(d->provider));
        k_strncpy(d->driverVer, "12/16/2026,31.0.101.2130", sizeof(d->driverVer));
        k_strncpy(d->infPath, infLoc, sizeof(d->infPath));
        k_strncpy(d->sysName, "igdkmd64.sys", sizeof(d->sysName));
        return;
    }

    /* Default automatic binding for Laptop PCIe Wi-Fi Adapters (Class 0x02, Subclass 0x80) */
    if (d->busType == 1 && d->classCode == 0x02 && d->subclassCode == 0x80)
    {
        const char* model    = "PCIe Wireless LAN Controller";
        const char* provider = "JG OS Wireless Drivers";
        const char* drvVer   = "12/17/2026,10.0.26100.1";
        const char* sysFile  = "wlan64.sys";
        const char* infFile  = "wlan64.inf";

        if (d->vendorId == 0x8086)
        {
            provider = "Intel Corporation";
            drvVer   = "12/17/2026,23.100.0.4";
            sysFile  = "Netwtw10.sys";
            infFile  = "Netwtw10.inf";
            model    = "Intel(R) Wireless Wi-Fi Adapter";
            if (d->deviceId == 0x08B1)      model = "Intel(R) Dual Band Wireless-AC 7260";
            else if (d->deviceId == 0x08B2) model = "Intel(R) Wireless-N 7260";
            else if (d->deviceId == 0x08B3) model = "Intel(R) Dual Band Wireless-AC 3160";
            else if (d->deviceId == 0x095A || d->deviceId == 0x095B) model = "Intel(R) Dual Band Wireless-AC 7265";
            else if (d->deviceId == 0x3165 || d->deviceId == 0x3166) model = "Intel(R) Dual Band Wireless-AC 3165";
            else if (d->deviceId == 0x24F3 || d->deviceId == 0x24F4) model = "Intel(R) Dual Band Wireless-AC 8260";
            else if (d->deviceId == 0x24FD) model = "Intel(R) Dual Band Wireless-AC 8265";
            else if (d->deviceId == 0x2526) model = "Intel(R) Wireless-AC 9260 160MHz";
            else if (d->deviceId == 0x9DF0 || d->deviceId == 0xA370) model = "Intel(R) Wireless-AC 9560 160MHz";
            else if (d->deviceId == 0x02F0 || d->deviceId == 0x31DC) model = "Intel(R) Wireless-AC 9462";
            else if (d->deviceId == 0x2723) model = "Intel(R) Wi-Fi 6 AX200 160MHz";
            else if (d->deviceId == 0x06F0 || d->deviceId == 0xA0F0 || d->deviceId == 0x43F0) model = "Intel(R) Wi-Fi 6 AX201 160MHz";
            else if (d->deviceId == 0x2725) model = "Intel(R) Wi-Fi 6E AX210 160MHz";
            else if (d->deviceId == 0x51F0 || d->deviceId == 0x51F1 || d->deviceId == 0x54F0 || d->deviceId == 0x7AF0)
                model = "Intel(R) Wi-Fi 6E AX211 160MHz";
            else if (d->deviceId == 0x272B) model = "Intel(R) Wi-Fi 7 BE200 320MHz";
        }
        else if (d->vendorId == 0x10EC)
        {
            provider = "Realtek Semiconductor Corp.";
            drvVer   = "12/17/2026,6001.15.156.0";
            sysFile  = "rtwlane.sys";
            infFile  = "rtwlane.inf";
            model    = "Realtek PCIe Wireless LAN Adapter";
            if (d->deviceId == 0x8179)      model = "Realtek RTL8188EE 802.11n Wireless Adapter";
            else if (d->deviceId == 0xB723) model = "Realtek RTL8723BE 802.11n Wireless Adapter";
            else if (d->deviceId == 0xD723) model = "Realtek RTL8723DE 802.11n Wireless Adapter";
            else if (d->deviceId == 0x8821) model = "Realtek RTL8821AE 802.11ac Wireless Adapter";
            else if (d->deviceId == 0xC821) model = "Realtek RTL8821CE 802.11ac Wireless Adapter";
            else if (d->deviceId == 0xB822) model = "Realtek RTL8822BE 802.11ac Wireless Adapter";
            else if (d->deviceId == 0xC822) model = "Realtek RTL8822CE 802.11ac Wireless Adapter";
            else if (d->deviceId == 0x8852) model = "Realtek RTL8852AE Wi-Fi 6 PCIe Adapter";
            else if (d->deviceId == 0xB852) model = "Realtek RTL8852BE Wi-Fi 6 PCIe Adapter";
            else if (d->deviceId == 0xC852) model = "Realtek RTL8852CE Wi-Fi 6E PCIe Adapter";
            else if (d->deviceId == 0x8922) model = "Realtek RTL8922AE Wi-Fi 7 PCIe Adapter";
        }
        else if (d->vendorId == 0x168C || d->vendorId == 0x17CB)
        {
            provider = "Qualcomm Atheros Communications Inc.";
            model    = "Qualcomm Atheros Wireless Network Adapter";
            if (d->deviceId == 0x003E)      model = "Qualcomm Atheros QCA61x4A Wireless Adapter";
            else if (d->deviceId == 0x0042) model = "Qualcomm Atheros QCA9377 Wireless Adapter";
            else if (d->deviceId == 0x1103) model = "Qualcomm FastConnect 6900 (WCN6855) Wi-Fi 6E";
            else if (d->deviceId == 0x1107) model = "Qualcomm FastConnect 7800 (WCN7850) Wi-Fi 7";
        }
        else if (d->vendorId == 0x14C3)
        {
            provider = "MediaTek Inc.";
            model    = "MediaTek Wi-Fi 6/6E Wireless LAN Card";
            if (d->deviceId == 0x7961)      model = "MediaTek Wi-Fi 6 MT7921 Wireless LAN Card";
            else if (d->deviceId == 0x0616) model = "MediaTek Wi-Fi 6E MT7922 Wireless LAN Card";
            else if (d->deviceId == 0x0608) model = "MediaTek Wi-Fi 6 MT7921K (RZ608) Wireless";
        }
        else if (d->vendorId == 0x14E4)
        {
            provider = "Broadcom Inc.";
            model    = "Broadcom 802.11ac Wireless Network Adapter";
        }

        char infLoc[128];
        SPrintf(infLoc, "H:/WinApps/Drivers/%s", infFile);
        VFS_VOLUME_INFO vols[VFS_MAX_VOLUMES];
        int vcnt = VFS_CopyVolumeSnapshot(vols);
        for (int vi = 0; vi < vcnt; vi++)
        {
            char cand[96];
            SPrintf(cand, "%c:/WinApps/Drivers/%s", vols[vi].letter, sysFile);
            if (VFS_GetFileSize(cand) > 0)
            {
                SPrintf(infLoc, "%c:/WinApps/Drivers/%s", vols[vi].letter, infFile);
                break;
            }
        }

        d->status = 3U; /* Win INF+SYS Verified */
        d->sysEntryRva = 0x1020U;
        k_strncpy(d->devDesc, model, sizeof(d->devDesc));
        k_strncpy(d->provider, provider, sizeof(d->provider));
        k_strncpy(d->driverVer, drvVer, sizeof(d->driverVer));
        k_strncpy(d->infPath, infLoc, sizeof(d->infPath));
        k_strncpy(d->sysName, sysFile, sizeof(d->sysName));
    }
}

typedef struct {
    char  letter;
    BYTE  isUsb;
    BYTE  pad[2];
    char  fsName[16];
    char  busName[16];
    char  devName[24];
    QWORD sizeMB;
} JG_VOL_INFO;

typedef struct {
    char  name[128];
    DWORD isDir;
    DWORD pad;
    QWORD size;
} JG_DIR_ENTRY;

extern BOOL LaunchFileViewer(const char* pcFilePath);

static char gs_jgLaunchPath[256];
static char gs_jgLaunchArgs[256];
static void jg_async_launch_task(void)
{
    char lp[256], la[256], err[128];
    k_strncpy(lp, gs_jgLaunchPath, sizeof(lp));
    k_strncpy(la, gs_jgLaunchArgs, sizeof(la));
    err[0] = '\0';
    Win32_ExecutePEWithError(lp, la, FALSE, err, sizeof(err));
}

static int WIN32_ABI w32_JG_GetVolumes(JG_VOL_INFO* outBuf, int maxCount, int bRescan)
{
    if (bRescan) VFS_RescanAll();
    if (!outBuf || maxCount <= 0) return 0;
    VFS_VOLUME_INFO vols[VFS_MAX_VOLUMES];
    int cnt = VFS_CopyVolumeSnapshot(vols);
    if (cnt > maxCount) cnt = maxCount;
    for (int i = 0; i < cnt; i++)
    {
        MemSet(&outBuf[i], 0, sizeof(JG_VOL_INFO));
        outBuf[i].letter = vols[i].letter;
        outBuf[i].isUsb  = (vols[i].bus == BLOCKDEV_BUS_USB) ? 1 : 0;
        k_strncpy(outBuf[i].fsName, vols[i].fsTypeName ? vols[i].fsTypeName : "FS", sizeof(outBuf[i].fsName));
        k_strncpy(outBuf[i].busName, vols[i].busName ? vols[i].busName : "DISK", sizeof(outBuf[i].busName));
        k_strncpy(outBuf[i].devName, vols[i].devName, sizeof(outBuf[i].devName));
        outBuf[i].sizeMB = vols[i].sizeMB;
    }
    return cnt;
}

static int WIN32_ABI w32_JG_ListDir(const char* path, JG_DIR_ENTRY* outBuf, int maxCount)
{
    if (!path || !outBuf || maxCount <= 0) return -1;
    if (maxCount > VFS_MAX_DIR_ENTRIES) maxCount = VFS_MAX_DIR_ENTRIES;
    VFS_DIRENTRY* tmp = (VFS_DIRENTRY*)AllocateMemory((QWORD)maxCount * sizeof(VFS_DIRENTRY));
    if (!tmp) return -1;
    int cnt = VFS_ListDir(path, tmp, maxCount);
    for (int i = 0; i < cnt; i++)
    {
        MemSet(&outBuf[i], 0, sizeof(JG_DIR_ENTRY));
        k_strncpy(outBuf[i].name, tmp[i].name, sizeof(outBuf[i].name));
        outBuf[i].isDir = tmp[i].isDir ? 1U : 0U;
        outBuf[i].size  = tmp[i].size;
    }
    FreeMemory(tmp);
    return cnt;
}

static int WIN32_ABI w32_JG_FileOp(int op, const char* src, const char* dst)
{
    if (!src || !src[0]) return 0;
    int fc = 0, dc = 0;
    if (op == 0 && dst && dst[0]) return VFS_CopyRecursive(src, dst, &fc, &dc) ? 1 : 0;
    if (op == 1 && dst && dst[0]) return VFS_MoveRecursive(src, dst, &fc, &dc) ? 1 : 0;
    if (op == 2) return VFS_IsDirectory(src) ? (VFS_DeleteDir(src) ? 1 : 0) : (VFS_DeleteFile(src) ? 1 : 0);
    if (op == 3) return VFS_CreateDir(src) ? 1 : 0;
    return 0;
}

static int jg_ends_ci(const char* s, const char* suf)
{
    int sl = 0, fl = 0;
    while (s[sl]) sl++;
    while (suf[fl]) fl++;
    if (sl < fl) return 0;
    for (int i = 0; i < fl; i++)
    {
        char a = s[sl - fl + i], b = suf[i];
        if (a >= 'A' && a <= 'Z') a += 32;
        if (b >= 'A' && b <= 'Z') b += 32;
        if (a != b) return 0;
    }
    return 1;
}

static int WIN32_ABI w32_JG_WriteNewFile(const char* path, const void* data, DWORD size)
{
    if (!path || !data || strlen(path) >= VFS_MAX_PATH || size > 32U * 1024 * 1024)
        return 0;
    char normalized[VFS_MAX_PATH];
    Win32_NormalizePath(path, normalized, sizeof(normalized));
    return VFS_WriteNewFile(normalized, data, size) ? 1 : 0;
}

static int WIN32_ABI w32_JG_CreateNewDirectory(const char* path)
{
    if (!path || strlen(path) >= VFS_MAX_PATH) return 0;
    char normalized[VFS_MAX_PATH];
    Win32_NormalizePath(path, normalized, sizeof(normalized));
    return VFS_CreateNewDir(normalized) ? 1 : 0;
}

static int WIN32_ABI w32_JG_LaunchFile(const char* path, char* errBuf, int errCap)
{
    if (!path || !path[0]) return 0;
    if (errBuf && errCap > 0) errBuf[0] = '\0';

    if (jg_ends_ci(path, ".exe"))
    {
        k_strncpy(gs_jgLaunchPath, path, sizeof(gs_jgLaunchPath));
        gs_jgLaunchArgs[0] = '\0';
        return (CreateTask(TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0,
                           (QWORD)jg_async_launch_task, TASK_LOADBALANCINGID) != NULL) ? 1 : 0;
    }
    BOOL isImage = jg_ends_ci(path, ".jpg") || jg_ends_ci(path, ".jpeg") ||
                   jg_ends_ci(path, ".png") || jg_ends_ci(path, ".bmp");
    const char* appName = NULL;
    if (isImage) appName = "imageviewer.exe";
    else if (jg_ends_ci(path, ".zip")) appName = "zipmgr.exe";
    else if (jg_ends_ci(path, ".pdf")) appName = "pdfviewer.exe";
    else if (jg_ends_ci(path, ".docx")) appName = "jgdoc.exe";
    else if (jg_ends_ci(path, ".xlsx")) appName = "jgsheet.exe";
    else if (jg_ends_ci(path, ".mp4") || jg_ends_ci(path, ".avi") || jg_ends_ci(path, ".mov"))
        appName = "videoplayer.exe";

    if (appName)
    {
        VFS_VOLUME_INFO vols[VFS_MAX_VOLUMES];
        int cnt = VFS_CopyVolumeSnapshot(vols);
        for (int i = 0; i < cnt; i++)
        {
            char app[64];
            SPrintf(app, "%c:/WinApps/%s", vols[i].letter, appName);
            if (VFS_GetFileSize(app) > 0)
            {
                k_strncpy(gs_jgLaunchPath, app, sizeof(gs_jgLaunchPath));
                k_strncpy(gs_jgLaunchArgs, path, sizeof(gs_jgLaunchArgs));
                return (CreateTask(TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0,
                                   (QWORD)jg_async_launch_task, TASK_LOADBALANCINGID) != NULL) ? 1 : 0;
            }
        }
    }
    if (jg_ends_ci(path, ".html") || jg_ends_ci(path, ".htm") || isImage)
    {
        VFS_VOLUME_INFO vols[VFS_MAX_VOLUMES];
        int cnt = VFS_CopyVolumeSnapshot(vols);
        for (int i = 0; i < cnt; i++)
        {
            char app[64];
            SPrintf(app, "%c:/WinApps/webbrowser.exe", vols[i].letter);
            if (VFS_GetFileSize(app) > 0)
            {
                k_strncpy(gs_jgLaunchPath, app, sizeof(gs_jgLaunchPath));
                SPrintf(gs_jgLaunchArgs, "file://%s", path);
                return (CreateTask(TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0,
                                   (QWORD)jg_async_launch_task, TASK_LOADBALANCINGID) != NULL) ? 1 : 0;
            }
        }
    }
    return LaunchFileViewer(path) ? 1 : 0;
}

static int WIN32_ABI w32_JG_GetDisplayInfo(int* outCurW, int* outCurH, int* outPhysW, int* outPhysH, int* outBpp)
{
    RECT scr;
    GetScreenArea(&scr);
    int physW = 0, physH = 0;
    GetPhysicalDisplayResolution(&physW, &physH);
    WINDOWMANAGER* wm = GetWindowManager();
    if (outCurW)  *outCurW  = GetRectangleWidth(&scr);
    if (outCurH)  *outCurH  = GetRectangleHeight(&scr);
    if (outPhysW) *outPhysW = physW;
    if (outPhysH) *outPhysH = physH;
    if (outBpp)   *outBpp   = wm ? (int)wm->dwPhysBitsPerPixel : 32;
    return 1;
}

static int WIN32_ABI w32_JG_SetDisplayResolution(int width, int height)
{
    return SetDisplayResolution(width, height) ? 1 : 0;
}

static int WIN32_ABI w32_JG_EnumHardwareDevices(JG_HW_DEVICE* outBuf, int maxCount)
{
    if (!outBuf || maxCount <= 0) return 0;
    int count = 0;

    // 1. Enumerate all live PCI / PCIe devices
    for (element* el = pci_devices.head; el != NULL && count < maxCount; el = el->next)
    {
        pciDev_t* dev = (pciDev_t*)el->data;
        if (!dev) continue;
        JG_HW_DEVICE* d = &outBuf[count++];
        MemSet(d, 0, sizeof(JG_HW_DEVICE));
        d->busType = 1;
        d->vendorId = dev->vendorID;
        d->deviceId = dev->deviceID;
        DWORD subsys = pci_configRead(dev, 0x2C, 4);
        d->subsysVendor = (WORD)(subsys & 0xFFFFU);
        d->subsysDevice = (WORD)((subsys >> 16) & 0xFFFFU);
        d->classCode = dev->classID;
        d->subclassCode = dev->subclassID;
        d->progIf = dev->interfaceID;
        d->revId = dev->revID;
        d->bus = dev->bus;
        d->slot = dev->device;
        d->func = dev->func;
        d->irq = dev->irq;
        d->bar0 = (QWORD)dev->bar[0].baseAddress;

        SPrintf(d->hwId, "PCI\\VEN_%04X&DEV_%04X", (DWORD)dev->vendorID, (DWORD)dev->deviceID);
        SPrintf(d->compatId, "PCI\\CC_%02X%02X%02X", (DWORD)dev->classID, (DWORD)dev->subclassID, (DWORD)dev->interfaceID);
        const char* drv = jg_pci_native_driver(dev);
        k_strncpy(d->kernelDriver, drv, sizeof(d->kernelDriver));
        d->status = (strcmp(drv, "None") != 0) ? 1U : 0U;
        jg_apply_win_binding(d);
    }

    // 2. Enumerate all live USB devices (xHCI/EHCI/OHCI/UHCI/Hubs)
    usb_device_t* usbList[32];
    int usbCnt = usb_getRegisteredDevices(usbList, 32);
    for (int i = 0; i < usbCnt && count < maxCount; i++)
    {
        usb_device_t* udev = usbList[i];
        if (!udev || (udev->vendor == 0 && udev->product == 0)) continue;
        JG_HW_DEVICE* d = &outBuf[count++];
        MemSet(d, 0, sizeof(JG_HW_DEVICE));
        d->busType = 2;
        d->vendorId = udev->vendor;
        d->deviceId = udev->product;
        d->revId = (BYTE)(udev->releaseNumber & 0xFFU);
        d->bus = (BYTE)udev->speed;
        d->slot = udev->num;
        d->func = udev->numConfigurations;

        BYTE cls = udev->usbClass, sub = udev->usbSubclass, proto = udev->usbProtocol;
        const char* udrv = "None";
        if (cls == 0x09) udrv = "usb_hub";
        else
        {
            for (element* iel = udev->interfaces.head; iel != NULL; iel = iel->next)
            {
                usb_interface_t* iface = (usb_interface_t*)iel->data;
                if (!iface) continue;
                if (cls == 0)
                {
                    cls = iface->descriptor.interfaceClass;
                    sub = iface->descriptor.interfaceSubclass;
                    proto = iface->descriptor.interfaceProtocol;
                }
                if (iface->descriptor.interfaceClass == 0x08) { udrv = "usb_msd"; break; }
                if (iface->descriptor.interfaceClass == 0x0E) { udrv = "usb_video"; break; }
                if (iface->descriptor.interfaceClass == 0x01) { udrv = "usb_audio"; break; }
                if (iface->descriptor.interfaceClass == 0x03) { udrv = "usb_hid"; }
            }
        }
        d->classCode = cls;
        d->subclassCode = sub;
        d->progIf = proto;
        SPrintf(d->hwId, "USB\\VID_%04X&PID_%04X", (DWORD)udev->vendor, (DWORD)udev->product);
        SPrintf(d->compatId, "USB\\CLASS_%02X&SUBCLASS_%02X", (DWORD)cls, (DWORD)sub);
        k_strncpy(d->kernelDriver, udrv, sizeof(d->kernelDriver));
        if (udev->productName[0]) k_strncpy(d->devDesc, udev->productName, sizeof(d->devDesc));
        d->status = (strcmp(udrv, "None") != 0) ? 1U : 0U;
        jg_apply_win_binding(d);
    }

    return count;
}

static int WIN32_ABI w32_JG_BindWinDriver(const char* hwId, const char* devDesc, const char* provider,
                                          const char* driverVer, const char* infPath, const char* sysName,
                                          DWORD sysEntryRva, DWORD status)
{
    if (!hwId || !hwId[0]) return 0;
    int slot = -1;
    for (int i = 0; i < JG_MAX_WIN_BINDINGS; i++)
    {
        if (gs_winBindings[i].used && k_stricmp(gs_winBindings[i].hwId, hwId) == 0) { slot = i; break; }
        if (!gs_winBindings[i].used && slot < 0) slot = i;
    }
    if (slot < 0) return 0;

    JG_WIN_BINDING* b = &gs_winBindings[slot];
    MemSet(b, 0, sizeof(*b));
    b->used = TRUE;
    b->status = (status >= 2) ? status : 2;
    b->sysEntryRva = sysEntryRva;
    k_strncpy(b->hwId, hwId, sizeof(b->hwId));
    if (devDesc) k_strncpy(b->devDesc, devDesc, sizeof(b->devDesc));
    if (provider) k_strncpy(b->provider, provider, sizeof(b->provider));
    if (driverVer) k_strncpy(b->driverVer, driverVer, sizeof(b->driverVer));
    if (infPath) k_strncpy(b->infPath, infPath, sizeof(b->infPath));
    if (sysName) k_strncpy(b->sysName, sysName, sizeof(b->sysName));

    // Enable PCI Memory/IO/BusMaster on matching PCI device when Windows driver is bound
    for (element* el = pci_devices.head; el != NULL; el = el->next)
    {
        pciDev_t* dev = (pciDev_t*)el->data;
        if (!dev) continue;
        char cmp[64];
        SPrintf(cmp, "PCI\\VEN_%04X&DEV_%04X", (DWORD)dev->vendorID, (DWORD)dev->deviceID);
        if (k_stricmp(cmp, hwId) == 0)
        {
            uint16_t cmd = (uint16_t)pci_configRead(dev, PCI_COMMAND, 2);
            cmd |= (PCI_CMD_IO | PCI_CMD_MMIO | PCI_CMD_BUSMASTER);
            pci_configWrite_word(dev, PCI_COMMAND, cmd);
            break;
        }
    }
    return 1;
}

/* ============================================================================
 * Generic User-Space USB & Virtual NIC (TAP) + DHCP Bridge
 * Keeps all chipset-specific drivers (e.g. USB Wi-Fi rtwlanu.sys / wifimgr.exe)
 * completely outside the kernel in WinApps/.
 * ============================================================================ */
typedef struct {
    DWORD devIndex;
    WORD  vendorId;
    WORD  productId;
    WORD  bcdDevice;
    BYTE  speed;
    BYTE  usbAddr;
    BYTE  usbClass;
    BYTE  usbSubclass;
    BYTE  usbProtocol;
    BYTE  epCount;
    char  productName[32];
} JG_USB_DEV_INFO;

typedef struct {
    BYTE  epAddr;     /* bit7=1 for IN, bits 3..0 = endpoint number */
    BYTE  epType;     /* 0=CTRL, 1=ISO, 2=BULK, 3=INT */
    WORD  maxPacket;
} JG_USB_EP_INFO;

typedef struct {
    DWORD devIndex;
    BYTE  reqType;
    BYTE  request;
    WORD  value;
    WORD  index;
    WORD  length;
    BYTE  isIn;
    BYTE  pad;
    void* buffer;
} JG_USB_CTRL_REQ;

typedef struct {
    DWORD devIndex;
    BYTE  epAddr;     /* 0 = auto-pick first matching Bulk IN/OUT endpoint */
    BYTE  isIn;
    WORD  pad;
    DWORD length;
    void* buffer;
} JG_USB_BULK_REQ;

typedef struct {
    char  ifName[16];
    BYTE  mac[6];
    BYTE  cfgType;    /* 0=Static, 1=DHCP */
    BYTE  linkUp;
    DWORD ip;         /* network-order bytes (LSB = first octet) */
    DWORD netmask;
    DWORD gateway;
    DWORD dns1;
    DWORD dns2;
    DWORD rxBytes;
    DWORD txBytes;
} JG_NET_IF_INFO;

static int WIN32_ABI w32_JG_UsbEnumDevices(JG_USB_DEV_INFO* outBuf, int maxCount)
{
    if (!outBuf || maxCount <= 0) return 0;
    usb_device_t* list[32];
    int n = usb_getRegisteredDevices(list, 32);
    int cnt = 0;
    for (int i = 0; i < n && cnt < maxCount; i++)
    {
        usb_device_t* u = list[i];
        if (!u || (u->vendor == 0 && u->product == 0)) continue;
        JG_USB_DEV_INFO* d = &outBuf[cnt++];
        MemSet(d, 0, sizeof(*d));
        d->devIndex    = (DWORD)i;
        d->vendorId    = u->vendor;
        d->productId   = u->product;
        d->bcdDevice   = u->releaseNumber;
        d->speed       = (BYTE)u->speed;
        d->usbAddr     = u->num;
        d->usbClass    = u->usbClass;
        d->usbSubclass = u->usbSubclass;
        d->usbProtocol = u->usbProtocol;
        if (d->usbClass == 0 && u->interfaces.head && u->interfaces.head->data)
        {
            usb_interface_t* ifc = (usb_interface_t*)u->interfaces.head->data;
            d->usbClass    = ifc->descriptor.interfaceClass;
            d->usbSubclass = ifc->descriptor.interfaceSubclass;
            d->usbProtocol = ifc->descriptor.interfaceProtocol;
        }
        BYTE epc = 0;
        for (element* el = u->endpoints.head; el != NULL; el = el->next) epc++;
        d->epCount = epc;
        if (u->productName[0]) k_strncpy(d->productName, u->productName, sizeof(d->productName));
    }
    return cnt;
}

static int WIN32_ABI w32_JG_UsbGetEndpoints(DWORD devIndex, JG_USB_EP_INFO* outEps, int maxEps)
{
    if (!outEps || maxEps <= 0) return 0;
    usb_device_t* list[32];
    int n = usb_getRegisteredDevices(list, 32);
    if ((int)devIndex < 0 || (int)devIndex >= n || !list[devIndex]) return 0;
    usb_device_t* u = list[devIndex];
    int cnt = 0;
    for (element* el = u->endpoints.head; el != NULL && cnt < maxEps; el = el->next)
    {
        usb_endpoint_t* ep = (usb_endpoint_t*)el->data;
        if (!ep) continue;
        outEps[cnt].epAddr    = (BYTE)((ep->address & 0x0FU) | ((ep->dir == EP_IN) ? 0x80U : 0x00U));
        outEps[cnt].epType    = (BYTE)ep->type;
        outEps[cnt].maxPacket = ep->mps;
        cnt++;
    }
    return cnt;
}

static int WIN32_ABI w32_JG_UsbControlTransfer(const JG_USB_CTRL_REQ* req)
{
    if (!req) return 0;
    usb_device_t* list[32];
    int n = usb_getRegisteredDevices(list, 32);
    if ((int)req->devIndex < 0 || (int)req->devIndex >= n || !list[req->devIndex]) return 0;
    usb_device_t* u = list[req->devIndex];
    BYTE hiVal = (BYTE)((req->value >> 8) & 0xFFU);
    BYTE loVal = (BYTE)(req->value & 0xFFU);
    if (req->isIn)
    {
        if (!req->buffer || req->length == 0) return 0;
        return usb_controlIn(u, req->buffer, req->reqType, req->request, hiVal, loVal, req->index, req->length) ? 1 : 0;
    }
    else
    {
        if (req->length == 0 || !req->buffer)
            return usb_controlSet(u, req->reqType, req->request, hiVal, loVal, req->index) ? 1 : 0;
        return usb_controlOut(u, req->buffer, req->reqType, req->request, hiVal, loVal, req->index, req->length) ? 1 : 0;
    }
}

static int WIN32_ABI w32_JG_UsbBulkTransfer(const JG_USB_BULK_REQ* req)
{
    if (!req || !req->buffer || req->length == 0 || req->length > 65536U) return -1;
    usb_device_t* list[32];
    int n = usb_getRegisteredDevices(list, 32);
    if ((int)req->devIndex < 0 || (int)req->devIndex >= n || !list[req->devIndex]) return -1;
    usb_device_t* u = list[req->devIndex];

    usb_endpoint_t* targetEp = NULL;
    usb_endpointDir_t wantDir = req->isIn ? EP_IN : EP_OUT;
    BYTE wantNum = (BYTE)(req->epAddr & 0x0FU);
    for (element* el = u->endpoints.head; el != NULL; el = el->next)
    {
        usb_endpoint_t* ep = (usb_endpoint_t*)el->data;
        if (!ep || ep->type != EP_BULK || ep->dir != wantDir) continue;
        if (wantNum == 0 || ep->address == wantNum) { targetEp = ep; break; }
    }
    if (!targetEp) return -1;

    usb_transfer_t xfer;
    MemSet(&xfer, 0, sizeof(xfer));
    usb_constructTransfer(u, &xfer, USB_BULK, targetEp);
    xfer.timeoutMs = req->pad; /* 0 = default 5000ms, >0 = custom ms timeout */
    if (req->isIn) usb_inTransaction(&xfer, false, req->buffer, req->length);
    else           usb_outTransaction(&xfer, false, req->buffer, req->length);
    usb_scheduleTransfer(&xfer);
    usb_waitForTransfer(&xfer);
    int res = xfer.success ? (int)xfer.actualLength : -1;
    usb_destructTransfer(&xfer);
    return res;
}

/* Generic User-Space Virtual NIC (TAP) Ring for External File Drivers */
#define JG_TAP_TX_SLOTS 32
#define JG_TAP_MTU_BUF  1600
typedef struct {
    WORD len;
    BYTE data[JG_TAP_MTU_BUF];
} JG_TAP_SLOT;

static netdev_t*      gs_tapDev = NULL;
static JG_TAP_SLOT*   gs_tapTxRing = NULL;
static volatile DWORD gs_tapTxHead = 0;
static volatile DWORD gs_tapTxTail = 0;
static SPINLOCK       gs_tapLock;
static int            gs_tapLockInit = 0;

static unsigned jg_tap_read_stub(char* buf, unsigned len)
{
    (void)buf; (void)len;
    return 0;
}

static unsigned jg_tap_write_cb(char* buf, unsigned len)
{
    if (!buf || len == 0 || len > JG_TAP_MTU_BUF || !gs_tapTxRing) return 0;
    LockForSpinLock(&gs_tapLock);
    DWORD next = (gs_tapTxHead + 1U) % JG_TAP_TX_SLOTS;
    if (next == gs_tapTxTail)
        gs_tapTxTail = (gs_tapTxTail + 1U) % JG_TAP_TX_SLOTS;
    gs_tapTxRing[gs_tapTxHead].len = (WORD)len;
    MemCpy(gs_tapTxRing[gs_tapTxHead].data, buf, len);
    gs_tapTxHead = next;
    if (gs_tapDev) gs_tapDev->info_tx += len;
    UnlockForSpinLock(&gs_tapLock);
    return len;
}

static int WIN32_ABI w32_JG_NetTapRegister(const BYTE* mac6, const char* reqName, char* outIfName, DWORD outNameCap)
{
    if (!gs_tapLockInit) { InitializeSpinLock(&gs_tapLock); gs_tapLockInit = 1; }
    if (!gs_tapTxRing)
    {
        gs_tapTxRing = (JG_TAP_SLOT*)AllocateMemory(sizeof(JG_TAP_SLOT) * JG_TAP_TX_SLOTS);
        if (!gs_tapTxRing) return 0;
        MemSet(gs_tapTxRing, 0, sizeof(JG_TAP_SLOT) * JG_TAP_TX_SLOTS);
    }

    mac_addr_t mac = { 0x02, 0x4A, 0x47, 0x88, 0x12, 0xB2 };
    if (mac6 && (mac6[0] | mac6[1] | mac6[2] | mac6[3] | mac6[4] | mac6[5]))
        MemCpy(mac, mac6, 6);

    if (!gs_tapDev)
    {
        gs_tapDev = netdev_create(mac, jg_tap_read_stub, jg_tap_write_cb, 0);
        if (!gs_tapDev) return 0;
        if (reqName && reqName[0] && gs_tapDev->name)
            k_strncpy(gs_tapDev->name, reqName, 16);
    }
    else
    {
        MemCpy(gs_tapDev->dev_addr, mac, 6);
        if (reqName && reqName[0] && gs_tapDev->name)
            k_strncpy(gs_tapDev->name, reqName, 16);
    }

    if (outIfName && outNameCap > 0 && gs_tapDev->name)
        k_strncpy(outIfName, gs_tapDev->name, (int)outNameCap);
    return 1;
}

static int WIN32_ABI w32_JG_NetTapRx(const void* frame, DWORD len)
{
    if (!gs_tapDev || !frame || len < 14 || len > 1600) return 0;
    return netdev_rx_add_queue(gs_tapDev, (char*)frame, len) ? 1 : 0;
}

static int WIN32_ABI w32_JG_NetTapTxPop(void* outBuf, DWORD maxLen)
{
    if (!gs_tapTxRing || !outBuf || maxLen == 0) return 0;
    int outLen = 0;
    LockForSpinLock(&gs_tapLock);
    if (gs_tapTxTail != gs_tapTxHead)
    {
        WORD l = gs_tapTxRing[gs_tapTxTail].len;
        if (l <= maxLen)
        {
            MemCpy(outBuf, gs_tapTxRing[gs_tapTxTail].data, l);
            outLen = (int)l;
        }
        gs_tapTxTail = (gs_tapTxTail + 1U) % JG_TAP_TX_SLOTS;
    }
    UnlockForSpinLock(&gs_tapLock);
    return outLen;
}

static netif_t* jg_find_netif_or_default(const char* ifName)
{
    if (ifName && ifName[0])
    {
        netif_t* nf = netif_findbyname((char*)ifName);
        if (nf) return nf;
    }
    if (netif_list.next && netif_list.next != &netif_list)
        return netif_list.next;
    return NULL;
}

static void jg_fill_netif_info(netif_t* nf, JG_NET_IF_INFO* out)
{
    MemSet(out, 0, sizeof(*out));
    if (!nf || !nf->dev) return;
    if (nf->dev->name) k_strncpy(out->ifName, nf->dev->name, sizeof(out->ifName));
    MemCpy(out->mac, nf->dev->dev_addr, 6);
    out->cfgType = nf->cfg;
    out->linkUp  = (nf->ip != 0) ? 1 : 0;
    out->ip      = (DWORD)nf->ip;
    out->netmask = (DWORD)nf->netmask;
    out->gateway = (DWORD)nf->gw;
    out->dns1    = (DWORD)dns_addr_get();
    out->dns2    = (DWORD)dns_addr2_get();
    out->rxBytes = (DWORD)nf->dev->info_rx;
    out->txBytes = (DWORD)nf->dev->info_tx;
}

static int WIN32_ABI w32_JG_NetGetIfInfo(const char* ifName, JG_NET_IF_INFO* outInfo)
{
    if (!outInfo) return 0;
    netif_t* nf = jg_find_netif_or_default(ifName);
    if (!nf) { MemSet(outInfo, 0, sizeof(*outInfo)); return 0; }
    jg_fill_netif_info(nf, outInfo);
    return 1;
}

static int WIN32_ABI w32_JG_NetRunDhcp(const char* ifName, JG_NET_IF_INFO* outInfo)
{
    netif_t* nf = jg_find_netif_or_default(ifName);
    if (!nf) return 0;
    int ok = dhcp_config_if(nf);
    if (outInfo) jg_fill_netif_info(nf, outInfo);
    return (ok == 0) ? 1 : 0;
}

static int WIN32_ABI w32_JG_GetAudioVolume(int* outVol, int* outMuted)
{
    if (outVol)   *outVol   = HDA_GetVolume();
    if (outMuted) *outMuted = HDA_IsMuted() ? 1 : 0;
    return 1;
}

static int WIN32_ABI w32_JG_SetAudioVolume(int vol, int muted)
{
    if (vol >= 0 && vol <= 100) HDA_SetVolume(vol);
    if (muted == 0) HDA_SetMute(FALSE);
    else if (muted == 1) HDA_SetMute(TRUE);
    return 1;
}

static int WIN32_ABI w32_JG_GetWallpaperStyle(void)
{
    return GetDesktopWallpaperStyle();
}

static int WIN32_ABI w32_JG_SetWallpaperStyle(int style)
{
    return SetDesktopWallpaperStyle(style) ? 1 : 0;
}

static int WIN32_ABI w32_JG_SetWallpaperPixels(const DWORD* bgra, int width, int height)
{
    return SetDesktopWallpaperPixels(bgra, width, height) ? 1 : 0;
}

/* ============================================================================
 * Task Manager, Live Network Stats, Debug Log Viewer & Hangul IME Bridge
 * ============================================================================ */
typedef struct {
    DWORD cpuCount;
    DWORD cpuLoadPct;
    DWORD taskCount;
    DWORD uptimeMs;
    QWORD memTotalBytes;
    QWORD memUsedBytes;
    QWORD memFreeBytes;
    DWORD netLinkUp;
    DWORD netIp;
    DWORD netRxBytes;
    DWORD netTxBytes;
    char  netIfName[16];
    int   audioVol;
    int   audioMuted;
    int   imeKorean;
} JG_SYS_STATS;

typedef struct {
    QWORD taskId;
    QWORD flags;
    WORD  coreId;
    BYTE  priority;
    BYTE  isCurrent;
    QWORD stackSize;
    QWORD memSize;
} JG_TASK_INFO;

static int WIN32_ABI w32_JG_GetSystemStats(JG_SYS_STATS* out)
{
    if (!out) return 0;
    MemSet(out, 0, sizeof(*out));
    int online = GetOnlineProcessorCount();
    if (online < 1) online = 1;
    out->cpuCount = (DWORD)online;
    QWORD loadSum = 0;
    int totalTasks = 0;
    int maxScan = (online < 64) ? online : 64;
    for (int c = 0; c < maxScan; c++)
    {
        loadSum += GetProcessorLoad((WORD)c);
        totalTasks += GetTaskCount((WORD)c);
    }
    out->cpuLoadPct = (DWORD)(loadSum / (QWORD)maxScan);
    if (out->cpuLoadPct > 100U) out->cpuLoadPct = 100U;
    out->taskCount = (DWORD)totalTasks;
    out->uptimeMs = (DWORD)GetTickCount();

    QWORD start = 0, total = 0, meta = 0, used = 0;
    GetDynamicMemoryInformation(&start, &total, &meta, &used);
    out->memTotalBytes = total;
    out->memUsedBytes  = used;
    out->memFreeBytes  = (total > used) ? (total - used) : 0;

    netif_t* nf = jg_find_netif_or_default(NULL);
    if (nf && nf->dev)
    {
        if (nf->dev->name) k_strncpy(out->netIfName, nf->dev->name, sizeof(out->netIfName));
        out->netLinkUp  = (nf->ip != 0) ? 1U : 0U;
        out->netIp      = (DWORD)nf->ip;
        out->netRxBytes = (DWORD)nf->dev->info_rx;
        out->netTxBytes = (DWORD)nf->dev->info_tx;
    }
    out->audioVol   = HDA_GetVolume();
    out->audioMuted = HDA_IsMuted() ? 1 : 0;
    out->imeKorean  = HangulIME_IsKorean() ? 1 : 0;
    return 1;
}

static int WIN32_ABI w32_JG_EnumTasks(JG_TASK_INFO* outBuf, int maxCount)
{
    if (!outBuf || maxCount <= 0) return 0;
    QWORD curTid = w32_current_task_id();
    int cnt = 0;
    for (int i = 0; i < TASK_MAXCOUNT && cnt < maxCount; i++)
    {
        TCB* t = GetTCBInTCBPool(i);
        if (!t || t->stLink.qwID == 0) continue;
        if ((t->stLink.qwID >> 32) == 0) continue;
        JG_TASK_INFO* dst = &outBuf[cnt++];
        dst->taskId    = t->stLink.qwID;
        dst->flags     = t->qwFlags;
        dst->coreId    = t->bAPICID;
        dst->priority  = (BYTE)GETPRIORITY(t->qwFlags);
        dst->isCurrent = (t->stLink.qwID == curTid) ? 1 : 0;
        dst->stackSize = t->qwStackSize;
        dst->memSize   = t->qwMemorySize;
    }
    return cnt;
}

static int WIN32_ABI w32_JG_KillTask(QWORD taskId)
{
    if (taskId == 0 || taskId == w32_current_task_id()) return 0;
    return EndTask(taskId) ? 1 : 0;
}

static int WIN32_ABI w32_JG_ReadDebugLog(char* outBuf, DWORD cap, DWORD* outLen)
{
    if (!outBuf || cap == 0) return 0;
    DWORD n = DebugLog_CopyTail(outBuf, cap);
    if (outLen) *outLen = n;
    return 1;
}

static int WIN32_ABI w32_JG_ImeIsKorean(void) { return HangulIME_IsKorean() ? 1 : 0; }
static int WIN32_ABI w32_JG_ImeToggle(void)   { return HangulIME_Toggle() ? 1 : 0; }

/* ============================================================================
 * Minimal I/O Completion Port (IOCP) Queue for Windows Server Apps (hub.exe / front.exe)
 * ============================================================================ */
#define JG_IOCP_MAX_PORTS 8
#define JG_IOCP_MAX_QUEUE 64
typedef struct {
    DWORD      bytes;
    QWORD      key;
    void*      overlapped;
} JG_IOCP_ITEM;
typedef struct {
    BOOL         used;
    volatile int lock;
    int          head, tail, count;
    JG_IOCP_ITEM q[JG_IOCP_MAX_QUEUE];
} JG_IOCP_PORT;
static JG_IOCP_PORT gs_iocpPorts[JG_IOCP_MAX_PORTS];

static W32_HANDLE WIN32_ABI w32_CreateIoCompletionPort(W32_HANDLE fileH, W32_HANDLE existingPort,
                                                       QWORD compKey, DWORD maxConc)
{
    (void)fileH; (void)compKey; (void)maxConc;
    if (existingPort) return existingPort;
    for (int i = 0; i < JG_IOCP_MAX_PORTS; i++)
    {
        if (!gs_iocpPorts[i].used)
        {
            MemSet(&gs_iocpPorts[i], 0, sizeof(JG_IOCP_PORT));
            gs_iocpPorts[i].used = TRUE;
            return (W32_HANDLE)(0x9A00ULL + (QWORD)i);
        }
    }
    return NULL;
}

static W32_BOOL WIN32_ABI w32_PostQueuedCompletionStatus(W32_HANDLE port, DWORD bytes, QWORD key, void* ov)
{
    QWORD v = (QWORD)port;
    if (v < 0x9A00ULL || v >= 0x9A00ULL + JG_IOCP_MAX_PORTS) return 0;
    JG_IOCP_PORT* p = &gs_iocpPorts[v - 0x9A00ULL];
    if (!p->used) return 0;
    while (__sync_lock_test_and_set(&p->lock, 1) != 0) __asm__ volatile("pause");
    int ok = 0;
    if (p->count < JG_IOCP_MAX_QUEUE)
    {
        p->q[p->head].bytes = bytes;
        p->q[p->head].key = key;
        p->q[p->head].overlapped = ov;
        p->head = (p->head + 1) % JG_IOCP_MAX_QUEUE;
        p->count++;
        ok = 1;
    }
    __sync_lock_release(&p->lock);
    return ok;
}

static W32_BOOL WIN32_ABI w32_GetQueuedCompletionStatus(W32_HANDLE port, DWORD* lpBytes,
                                                        QWORD* lpKey, void** lpOv, DWORD ms)
{
    QWORD v = (QWORD)port;
    if (v < 0x9A00ULL || v >= 0x9A00ULL + JG_IOCP_MAX_PORTS) return 0;
    JG_IOCP_PORT* p = &gs_iocpPorts[v - 0x9A00ULL];
    if (!p->used) return 0;
    QWORD start = GetTickCount();
    while (1)
    {
        while (__sync_lock_test_and_set(&p->lock, 1) != 0) __asm__ volatile("pause");
        if (p->count > 0)
        {
            JG_IOCP_ITEM it = p->q[p->tail];
            p->tail = (p->tail + 1) % JG_IOCP_MAX_QUEUE;
            p->count--;
            __sync_lock_release(&p->lock);
            if (lpBytes) *lpBytes = it.bytes;
            if (lpKey)   *lpKey   = it.key;
            if (lpOv)    *lpOv    = it.overlapped;
            return 1;
        }
        __sync_lock_release(&p->lock);
        if (ms == 0) return 0;
        if (ms != W32_INFINITE && (GetTickCount() - start) >= ms) return 0;
        Sleep(1);
    }
}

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
    { "JG_EnumHardwareDevices",    (void*)w32_JG_EnumHardwareDevices },
    { "JG_BindWinDriver",          (void*)w32_JG_BindWinDriver },
    { "JG_GetDisplayInfo",         (void*)w32_JG_GetDisplayInfo },
    { "JG_SetDisplayResolution",   (void*)w32_JG_SetDisplayResolution },
    { "JG_GetVolumes",             (void*)w32_JG_GetVolumes },
    { "JG_ListDir",                (void*)w32_JG_ListDir },
    { "JG_FileOp",                 (void*)w32_JG_FileOp },
    { "JG_LaunchFile",             (void*)w32_JG_LaunchFile },
    { "JG_WriteNewFile",          (void*)w32_JG_WriteNewFile },
    { "JG_CreateNewDirectory",    (void*)w32_JG_CreateNewDirectory },
    { "JG_UsbEnumDevices",         (void*)w32_JG_UsbEnumDevices },
    { "JG_UsbGetEndpoints",        (void*)w32_JG_UsbGetEndpoints },
    { "JG_UsbControlTransfer",     (void*)w32_JG_UsbControlTransfer },
    { "JG_UsbBulkTransfer",        (void*)w32_JG_UsbBulkTransfer },
    { "JG_NetTapRegister",         (void*)w32_JG_NetTapRegister },
    { "JG_NetTapRx",               (void*)w32_JG_NetTapRx },
    { "JG_NetTapTxPop",            (void*)w32_JG_NetTapTxPop },
    { "JG_NetGetIfInfo",           (void*)w32_JG_NetGetIfInfo },
    { "JG_NetRunDhcp",             (void*)w32_JG_NetRunDhcp },
    { "JG_GetAudioVolume",         (void*)w32_JG_GetAudioVolume },
    { "JG_SetAudioVolume",         (void*)w32_JG_SetAudioVolume },
    { "JG_GetWallpaperStyle",      (void*)w32_JG_GetWallpaperStyle },
    { "JG_SetWallpaperStyle",      (void*)w32_JG_SetWallpaperStyle },
    { "JG_SetWallpaperPixels",     (void*)w32_JG_SetWallpaperPixels },
    { "JG_GetSystemStats",         (void*)w32_JG_GetSystemStats },
    { "JG_EnumTasks",              (void*)w32_JG_EnumTasks },
    { "JG_KillTask",               (void*)w32_JG_KillTask },
    { "JG_ReadDebugLog",           (void*)w32_JG_ReadDebugLog },
    { "JG_ImeIsKorean",            (void*)w32_JG_ImeIsKorean },
    { "JG_ImeToggle",              (void*)w32_JG_ImeToggle },
    { "CreateIoCompletionPort",    (void*)w32_CreateIoCompletionPort },
    { "PostQueuedCompletionStatus",(void*)w32_PostQueuedCompletionStatus },
    { "GetQueuedCompletionStatus", (void*)w32_GetQueuedCompletionStatus },
    { "GetSystemTimePreciseAsFileTime", (void*)w32_GetSystemTimeAsFileTime },
    { "WSAGetLastError",           (void*)w32_WSAGetLastError },
    { "WSASetLastError",           (void*)w32_WSASetLastError },
    { "WSASocketA",                (void*)w32_WSASocketA },
    { "listen",                    (void*)w32_listen },
    { "accept",                    (void*)w32_accept },
    { "getaddrinfo",               (void*)w32_getaddrinfo },
    { "freeaddrinfo",              (void*)w32_freeaddrinfo },
    { "ntohs",                     (void*)w32_ntohs },
    { "ntohl",                     (void*)w32_ntohl },
    { "inet_ntoa",                 (void*)w32_inet_ntoa },
    { "shutdown",                  (void*)w32_shutdown },
    { "getpeername",               (void*)w32_getpeername },
    { "getsockname",               (void*)w32_getsockname },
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
