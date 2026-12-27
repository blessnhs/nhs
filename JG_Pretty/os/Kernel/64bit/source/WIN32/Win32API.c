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
#include "../FS/smb.h"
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
#include "../NETPROTOCOL/tcp.h"
#include "../NETPROTOCOL/udp.h"
#include "../DebugLog.h"
#include "../HangulIME.h"
#include "../AssemblyUtility.h"
#include "../AUDIO/hda.h"
#include "../DriverManager.h"
#include "../NETWORK/rtl8169.h"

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
    int si = 0, di = 0;
    while (src[si] != 0)
    {
        DWORD cp = (DWORD)src[si++];
        if (cp >= 0xD800 && cp <= 0xDBFF && src[si] >= 0xDC00 && src[si] <= 0xDFFF)
        {
            DWORD lo = (DWORD)src[si++];
            cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
        }
        if (cp < 0x80u)
        {
            if (di + 1 >= maxDst) break;
            dst[di++] = (char)cp;
        }
        else if (cp < 0x800u)
        {
            if (di + 2 >= maxDst) break;
            dst[di++] = (char)(0xC0u | (cp >> 6));
            dst[di++] = (char)(0x80u | (cp & 0x3Fu));
        }
        else if (cp < 0x10000u)
        {
            if (di + 3 >= maxDst) break;
            dst[di++] = (char)(0xE0u | (cp >> 12));
            dst[di++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            dst[di++] = (char)(0x80u | (cp & 0x3Fu));
        }
        else
        {
            if (di + 4 >= maxDst) break;
            dst[di++] = (char)(0xF0u | (cp >> 18));
            dst[di++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
            dst[di++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            dst[di++] = (char)(0x80u | (cp & 0x3Fu));
        }
    }
    dst[di] = '\0';
}

void Win32_AsciiToWide(const char* src, W32_WCHAR* dst, int maxDst)
{
    if (!dst || maxDst <= 0) return;
    if (!src) { dst[0] = 0; return; }
    int si = 0, di = 0;
    while (di < maxDst - 1 && src[si] != '\0')
    {
        BYTE b0 = (BYTE)src[si];
        if (b0 < 0x80u)
        {
            dst[di++] = (W32_WCHAR)b0;
            si++;
        }
        else if ((b0 & 0xE0u) == 0xC0u && (src[si + 1] & 0xC0) == 0x80)
        {
            DWORD cp = ((DWORD)(b0 & 0x1Fu) << 6) | (DWORD)(src[si + 1] & 0x3Fu);
            dst[di++] = (W32_WCHAR)cp;
            si += 2;
        }
        else if ((b0 & 0xF0u) == 0xE0u &&
                 (src[si + 1] & 0xC0) == 0x80 && (src[si + 2] & 0xC0) == 0x80)
        {
            DWORD cp = ((DWORD)(b0 & 0x0Fu) << 12) |
                       ((DWORD)(src[si + 1] & 0x3Fu) << 6) |
                       (DWORD)(src[si + 2] & 0x3Fu);
            dst[di++] = (W32_WCHAR)cp;
            si += 3;
        }
        else if ((b0 & 0xF8u) == 0xF0u &&
                 (src[si + 1] & 0xC0) == 0x80 && (src[si + 2] & 0xC0) == 0x80 &&
                 (src[si + 3] & 0xC0) == 0x80)
        {
            DWORD cp = ((DWORD)(b0 & 0x07u) << 18) |
                       ((DWORD)(src[si + 1] & 0x3Fu) << 12) |
                       ((DWORD)(src[si + 2] & 0x3Fu) << 6) |
                       (DWORD)(src[si + 3] & 0x3Fu);
            if (cp >= 0x10000u && di + 2 < maxDst)
            {
                cp -= 0x10000u;
                dst[di++] = (W32_WCHAR)(0xD800u + (cp >> 10));
                dst[di++] = (W32_WCHAR)(0xDC00u + (cp & 0x3FFu));
            }
            else if (di + 1 < maxDst)
            {
                dst[di++] = (W32_WCHAR)'?';
            }
            si += 4;
        }
        else
        {
            dst[di++] = (W32_WCHAR)b0;
            si++;
        }
    }
    dst[di] = 0;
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

BOOL Win32_ResolveAppExePath(char driveLetter, const char* exeName, char* outPath, int maxLen)
{
    if (!exeName || !exeName[0] || !outPath || maxLen < 32) return FALSE;
    char stem[64];
    int i = 0;
    while (exeName[i] && i < (int)sizeof(stem) - 1)
    {
        stem[i] = exeName[i];
        i++;
    }
    stem[i] = '\0';
    if (i > 4 &&
        (stem[i - 4] == '.') &&
        (stem[i - 3] == 'e' || stem[i - 3] == 'E') &&
        (stem[i - 2] == 'x' || stem[i - 2] == 'X') &&
        (stem[i - 1] == 'e' || stem[i - 1] == 'E'))
    {
        stem[i - 4] = '\0';
    }

    char cand[128];
    SPrintf(cand, "%c:/WinApps/%s/%s", driveLetter, stem, exeName);
    if (VFS_GetFileSize(cand) > 0)
    {
        k_strncpy(outPath, cand, maxLen);
        return TRUE;
    }
    SPrintf(cand, "%c:/WinApps/%s", driveLetter, exeName);
    if (VFS_GetFileSize(cand) > 0)
    {
        k_strncpy(outPath, cand, maxLen);
        return TRUE;
    }
    return FALSE;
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
        int width = 0, prec = -1;
        if (*fmt == '-') { leftAlign = TRUE; fmt++; }
        if (*fmt == '0') { zeroPad = TRUE; fmt++; }
        if (*fmt == '*')
        {
            width = __builtin_va_arg(ap, int); fmt++;
            if (width < 0) { leftAlign = TRUE; width = -width; }
        }
        while (*fmt >= '0' && *fmt <= '9') { width = width * 10 + (*fmt - '0'); fmt++; }
        if (*fmt == '.')
        {
            prec = 0; fmt++;
            if (*fmt == '*') { prec = __builtin_va_arg(ap, int); fmt++; }
            while (*fmt >= '0' && *fmt <= '9') { prec = prec * 10 + (*fmt - '0'); fmt++; }
        }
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
            // With a precision the text may have no end mark
            while ((prec < 0 || slen < prec) && str[slen]) slen++;
        }
        else if (spec == 'd' || spec == 'i')
        {
            long long v = isLL ? __builtin_va_arg(ap, long long) : (long long)__builtin_va_arg(ap, int);
            BOOL neg = (v < 0);
            QWORD uv = neg ? (QWORD)(-v) : (QWORD)v;
            int n = 0;
            if (uv == 0) numBuf[n++] = '0';
            else { while (uv > 0) { numBuf[n++] = (char)('0' + (uv % 10)); uv /= 10; } }
            while (n < prec && n < 40) numBuf[n++] = '0';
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
            while (n < prec && n < 40) numBuf[n++] = '0';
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

int Win32_VFormat(char* out, int maxLen, const char* fmt, __builtin_ms_va_list ap)
{
    return w32_vformat(out, maxLen, fmt, ap);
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
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (pProc && pProc->guiConsoleMode)
    {
        // 자기 콘솔 창에서 한 줄을 입력받는다. Enter를 누를 때까지 기다린다.
        while (pProc->conInPos >= pProc->conInLen)
        {
            static const char prompt = 0;
            EVENT stEvent;
            int len = 0;
            BOOL done = FALSE;
            if (pProc->conWinId == WINDOW_INVALIDID || pProc->conWinId == 0) Win32_ConsoleWrite(pProc, &prompt, 1);
            while (!done)
            {
                if (pProc->bExited || !ReceiveEventFromWindowQueue(pProc->conWinId, &stEvent)) { Sleep(10); continue; }
                if (stEvent.qwType == EVENT_WINDOW_CLOSE)
                {
                    pProc->bExited = TRUE;
                    pProc->dwExitCode = 0;
                    Win32_CleanupProcess(pProc);
                    ExitTask();
                    while (1) Sleep(100);
                }
                if (stEvent.qwType != EVENT_KEY_DOWN) continue;
                BYTE ch = stEvent.stKeyEvent.bASCIICode;
                if (ch == KEY_ENTER || ch == '\r')
                {
                    pProc->conIn[len++] = '\n';
                    Win32_ConsoleWrite(pProc, "\n", 1);
                    done = TRUE;
                }
                else if (ch == KEY_BACKSPACE)
                {
                    if (len > 0) { len--; Win32_ConsoleWrite(pProc, "\b", 1); }
                }
                else if (ch >= 0x20 && ch < 0x7F && len < (int)sizeof(pProc->conIn) - 2)
                {
                    pProc->conIn[len++] = (char)ch;
                    Win32_ConsoleWrite(pProc, (const char*)&ch, 1);
                }
            }
            pProc->conInPos = 0;
            pProc->conInLen = len;
        }
        while (count < nMax && pProc->conInPos < pProc->conInLen) dst[count++] = pProc->conIn[pProc->conInPos++];
        if (lpRead) *lpRead = count;
        return 1;
    }
    while (count < (nMax > 1 ? nMax - 1 : 1))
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
    QWORD realSz = 0;
    if (f->writable && (dwDisp == W32_OPEN_EXISTING || dwDisp == W32_OPEN_ALWAYS))
    {
        // the whole file has to fit, or the rest would be lost when it is written back
        realSz = VFS_GetFileSize(f->path);
        if (realSz > initCap) initCap = realSz;
    }
    BOOL wholeFile = !f->writable && (dwDisp == W32_OPEN_EXISTING || dwDisp == W32_OPEN_ALWAYS);
    if (wholeFile)
    {
        realSz = VFS_GetFileSize(f->path);
        if (realSz > 8ULL * 1024 * 1024)
        {
            BYTE probe = 0;
            QWORD got = 0;
            if (!VFS_ReadFileAt(f->path, 0, &probe, 1, &got))
                return W32_INVALID_HANDLE_VALUE;
            f->streaming = TRUE;
            f->size = realSz;
            f->data = NULL;
            f->capacity = 0;
            f->cacheBuf = (BYTE*)AllocateMemory(524288);
            f->cacheCap = f->cacheBuf ? 524288U : 0U;
            if (!f->cacheBuf)
            {
                f->cacheBuf = (BYTE*)AllocateMemory(65536);
                f->cacheCap = f->cacheBuf ? 65536U : 0U;
            }
            f->pos = 0; f->used = TRUE; f->eof = FALSE;
            return (W32_HANDLE)(H_FILE_BASE + (QWORD)slot);
        }
        else if (realSz > 0)
            initCap = realSz;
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
    char path[512];
    Win32_WideToAscii(nameW, path, sizeof(path));
    return w32_CreateFileA(path, acc, share, sec, disp, flg, tmpl);
}

typedef struct {
    QWORD Internal;
    QWORD InternalHigh;
    DWORD Offset;
    DWORD OffsetHigh;
    QWORD hEvent;
} W32_OVERLAPPED;

static MUTEX gs_fileIoLock;
static BOOL  gs_fileIoLockInit = FALSE;

static void w32_lock_file_io(void)
{
    if (!gs_fileIoLockInit)
    {
        InitializeMutex(&gs_fileIoLock);
        gs_fileIoLockInit = TRUE;
    }
    Lock(&gs_fileIoLock);
}

// Reads of large files. Game archives are read in small pieces all over the file, often in a few places by turns:
// a jump fetches 16 KB, going on from there 64 KB, and a long run the whole buffer.
#define STREAM_PART 65536U
QWORD g_qwStreamAsked, g_qwStreamDisk;      // bytes, for the log
DWORD g_dwStreamReads;

static BOOL w32_stream_read(WIN32_FILE* f, BYTE* out, DWORD n, DWORD* done)
{
    DWORD parts = f->cacheBuf ? f->cacheCap / STREAM_PART : 0;
    if (parts > 8) parts = 8;
    g_qwStreamAsked += n;
    while (n > 0)
    {
        DWORD i, slot = 0;
        for (i = 0; i < parts; i++)
            if (f->pos >= f->part[i].off && f->pos < f->part[i].off + f->part[i].len) break;
        if (i < parts)
        {
            DWORD in = (DWORD)(f->pos - f->part[i].off), k = f->part[i].len - in;
            if (k > n) k = n;
            MemCpy(out, f->cacheBuf + i * STREAM_PART + in, (int)k);
            f->part[i].use = ++f->cacheUse;
            f->pos += k; out += k; n -= k; *done += k;
            continue;
        }
        QWORD start = f->pos & ~4095ULL, got = 0, len;
        f->cacheRun = f->pos == f->cacheEnd ? f->cacheRun + 1 : 0;
        g_dwStreamReads++;
        if (parts == 0 || n >= STREAM_PART)
        {
            if (!VFS_ReadFileAt(f->path, f->pos, out, n, &got)) return *done > 0;
            f->pos += got; *done += (DWORD)got;
            f->cacheEnd = f->pos;
            g_qwStreamDisk += got;
            return TRUE;
        }
        // a part that holds more than 64 KB covers the others
        if (f->part[0].len > STREAM_PART) f->part[0].len = STREAM_PART;
        if (f->cacheRun >= 3 && parts > 1)
        {
            for (i = 0; i < parts; i++) f->part[i].len = 0;
            len = (QWORD)parts * STREAM_PART;
        }
        else
        {
            for (i = 1; i < parts; i++)
                if (f->part[i].len == 0 ? f->part[slot].len != 0 : (f->part[slot].len != 0 && f->part[i].use < f->part[slot].use)) slot = i;
            len = f->cacheRun ? STREAM_PART : 16384;
            if (f->pos - start + n > len) len = STREAM_PART;
        }
        if (len > f->size - start) len = f->size - start;
        f->part[slot].len = 0;
        if (!VFS_ReadFileAt(f->path, start, f->cacheBuf + slot * STREAM_PART, len, &got)) return *done > 0;
        g_qwStreamDisk += got;
        f->part[slot].off = start;
        f->part[slot].len = (DWORD)got;
        f->part[slot].use = ++f->cacheUse;
        f->cacheEnd = start + got;
        if (start + got <= f->pos) return TRUE;     // the file is shorter than it was
    }
    return TRUE;
}

static W32_BOOL WIN32_ABI w32_ReadFile(W32_HANDLE hFile, void* lpBuf, DWORD nBytes,
                                       DWORD* lpRead, void* lpOv)
{
    if (hFile == (W32_HANDLE)1) return w32_ReadConsoleA(hFile, lpBuf, nBytes, lpRead, NULL);
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = file_to_idx(hFile);
    if (!pProc || idx < 0 || !pProc->files[idx].used || !lpBuf) { if (lpRead) *lpRead = 0; return 0; }
    WIN32_FILE* f = &pProc->files[idx];

    w32_lock_file_io();
    if (lpOv)
    {
        const W32_OVERLAPPED* ov = (const W32_OVERLAPPED*)lpOv;
        f->pos = ((QWORD)ov->OffsetHigh << 32) | (QWORD)ov->Offset;
        f->eof = FALSE;
    }
    if (f->pos >= f->size)
    {
        f->eof = TRUE;
        if (lpRead) *lpRead = 0;
        Unlock(&gs_fileIoLock);
        return 1;
    }
    QWORD avail = f->size - f->pos;
    DWORD toRead = (avail < nBytes) ? (DWORD)avail : nBytes;
    if (f->streaming)
    {
        if (toRead == 0)
        {
            if (lpRead) *lpRead = 0;
            Unlock(&gs_fileIoLock);
            return 1;
        }
        DWORD copied = 0;
        BOOL ok = w32_stream_read(f, (BYTE*)lpBuf, toRead, &copied);
        if (copied < toRead) f->eof = TRUE;
        if (lpRead) *lpRead = copied;
        Unlock(&gs_fileIoLock);
        return ok ? 1 : 0;
    }
    MemCpy(lpBuf, f->data + f->pos, (int)toRead);
    f->pos += toRead;
    if (lpRead) *lpRead = toRead;
    Unlock(&gs_fileIoLock);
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
    if (f->update)
    {
        w32_lock_file_io();
        BOOL done = VFS_UpdaterWriteAt(f->update, f->pos, lpBuf, nBytes);
        MemSet(f->part, 0, sizeof(f->part));
        if (done) f->pos += nBytes;
        Unlock(&gs_fileIoLock);
        if (lpWritten) *lpWritten = done ? nBytes : 0;
        return done ? 1 : 0;
    }
    if (f->streaming) { if (lpWritten) *lpWritten = 0; return 0; }     // opened for reading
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
        if (f->cacheBuf) FreeMemory(f->cacheBuf);
        if (f->update) { VFS_UpdaterClose(f->update); FreeMemory(f->update); f->update = NULL; }
        f->data = NULL; f->cacheBuf = NULL; f->cacheCap = 0; f->used = FALSE;
        return ok;
    }
    int tidx = thread_to_idx(hObj);
    if (tidx >= 0 && pProc->threads[tidx].used)
    {
        pProc->threads[tidx].closed = TRUE;
        if (pProc->threads[tidx].exited && !pProc->threads[tidx].tebBlock)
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

static W32_BOOL WIN32_ABI w32_SetFilePointerEx(W32_HANDLE hFile, long long liDist,
                                                 long long* lpNewPos, DWORD dwMethod)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = file_to_idx(hFile);
    if (!pProc || idx < 0 || !pProc->files[idx].used) return 0;
    WIN32_FILE* f = &pProc->files[idx];
    long long np = 0;
    if (dwMethod == W32_FILE_BEGIN) np = liDist;
    else if (dwMethod == W32_FILE_CURRENT) np = (long long)f->pos + liDist;
    else if (dwMethod == W32_FILE_END) np = (long long)f->size + liDist;
    else return 0;
    if (np < 0) np = 0;
    f->pos = (QWORD)np;
    f->eof = FALSE;
    if (lpNewPos) *lpNewPos = np;
    return 1;
}

static DWORD WIN32_ABI w32_SetFilePointer(W32_HANDLE hFile, int lDist, int* lpHigh, DWORD dwMethod)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = file_to_idx(hFile);
    if (!pProc || idx < 0 || !pProc->files[idx].used) return 0xFFFFFFFFU;
    WIN32_FILE* f = &pProc->files[idx];
    long long dist = lpHigh ? (((long long)*lpHigh << 32) | (QWORD)(DWORD)lDist) : (long long)lDist;
    long long np = 0;
    if (dwMethod == W32_FILE_BEGIN) np = dist;
    else if (dwMethod == W32_FILE_CURRENT) np = (long long)f->pos + dist;
    else if (dwMethod == W32_FILE_END) np = (long long)f->size + dist;
    if (np < 0) np = 0;
    f->pos = (QWORD)np;
    f->eof = FALSE;
    if (lpHigh) *lpHigh = (int)(f->pos >> 32);
    return (DWORD)(f->pos & 0xFFFFFFFFU);
}

static DWORD WIN32_ABI w32_GetFileSize(W32_HANDLE hFile, DWORD* lpHigh)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = file_to_idx(hFile);
    if (!pProc || idx < 0 || !pProc->files[idx].used)
    {
        if (lpHigh) *lpHigh = 0;
        return 0xFFFFFFFFU;
    }
    if (lpHigh) *lpHigh = (DWORD)(pProc->files[idx].size >> 32);
    return (DWORD)(pProc->files[idx].size & 0xFFFFFFFFU);
}

static DWORD WIN32_ABI w32_GetFileAttributesA(const char* lpPath)
{
    char norm[512];
    Win32_NormalizePath(lpPath, norm, sizeof(norm));
    if (VFS_IsDirectory(norm)) return W32_FILE_ATTRIBUTE_DIRECTORY;
    if (VFS_GetFileSize(norm) > 0) return W32_FILE_ATTRIBUTE_NORMAL;
    BYTE probe[4]; QWORD got = 0;
    if (VFS_ReadFileAt(norm, 0, probe, 1, &got)) return W32_FILE_ATTRIBUTE_NORMAL;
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
    char path[512];
    if (!pathW) return W32_INVALID_FILE_ATTRIBUTES;
    Win32_WideToAscii(pathW, path, sizeof(path));
    return w32_GetFileAttributesA(path);
}

static W32_BOOL WIN32_ABI w32_DeleteFileW(const W32_WCHAR* pathW)
{
    char path[512];
    if (!pathW) return 0;
    Win32_WideToAscii(pathW, path, sizeof(path));
    return w32_DeleteFileA(path);
}

static W32_BOOL WIN32_ABI w32_CreateDirectoryW(const W32_WCHAR* pathW, void* sec)
{
    char path[512];
    if (!pathW) return 0;
    Win32_WideToAscii(pathW, path, sizeof(path));
    return w32_CreateDirectoryA(path, sec);
}

static W32_BOOL WIN32_ABI w32_RemoveDirectoryW(const W32_WCHAR* pathW)
{
    char path[512];
    if (!pathW) return 0;
    Win32_WideToAscii(pathW, path, sizeof(path));
    return w32_RemoveDirectoryA(path);
}

static W32_BOOL WIN32_ABI w32_CopyFileW(const W32_WCHAR* srcW, const W32_WCHAR* dstW,
                                        W32_BOOL failIfExists)
{
    char src[512], dst[512];
    if (!srcW || !dstW) return 0;
    Win32_WideToAscii(srcW, src, sizeof(src));
    Win32_WideToAscii(dstW, dst, sizeof(dst));
    return w32_CopyFileA(src, dst, failIfExists);
}

static W32_BOOL WIN32_ABI w32_MoveFileW(const W32_WCHAR* srcW, const W32_WCHAR* dstW)
{
    char src[512], dst[512];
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
            if (e->isLink) out->dwFileAttributes |= 0x400;      // FILE_ATTRIBUTE_REPARSE_POINT
            out->nFileSizeLow = (DWORD)(e->size & 0xFFFFFFFFULL);
            out->nFileSizeHigh = (DWORD)(e->size >> 32);
            if (e->mtime)
            {
                QWORD t = VFS_ToNtTime(e->mtime);
                out->ftLastWriteTime.dwLowDateTime = (DWORD)t;
                out->ftLastWriteTime.dwHighDateTime = (DWORD)(t >> 32);
                out->ftCreationTime = out->ftLastAccessTime = out->ftLastWriteTime;
            }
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

    char norm[512];
    Win32_NormalizePath(lpSpec, norm, sizeof(norm));
    int lastSlash = -1;
    for (i = 0; norm[i]; i++) if (norm[i] == '/') lastSlash = i;

    char dir[512];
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
    fn->entries = VFS_ListDirAll(dir, &fn->count);
    fn->index = 0;
    if (!fn->entries || !w32_fill_find_data(fn, lpData))
    {
        pProc->dwLastError = fn->entries ? 2 : 3;   // nothing fits: ERROR_FILE_NOT_FOUND; no such folder or it cannot be read
        if (fn->entries) FreeMemory(fn->entries);
        fn->entries = NULL;
        return W32_INVALID_HANDLE_VALUE;
    }
    fn->used = TRUE;
    return (W32_HANDLE)(H_FIND_BASE + (QWORD)slot);
}

static W32_HANDLE WIN32_ABI w32_FindFirstFileW(const W32_WCHAR* specW, W32_FIND_DATAW* dataW)
{
    if (!specW || !dataW) return W32_INVALID_HANDLE_VALUE;
    char spec[512];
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
    if (w32_fill_find_data(&pProc->finds[idx], lpData)) return 1;
    pProc->dwLastError = 18;                        // ERROR_NO_MORE_FILES
    return 0;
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
    if (pProc && idx >= 0 && pProc->finds[idx].used)
    {
        FreeMemory(pProc->finds[idx].entries);
        pProc->finds[idx].entries = NULL;
        pProc->finds[idx].used = FALSE;
    }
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
static void w32_zero_mem_qword(void* dst, QWORD bytes);
// 64비트 프로그램의 큰 블록은 4GB 위쪽에서 준다. 32비트 프로그램은 그 주소를 쓸 수 없다
static void* w32_app_alloc(QWORD n)
{
    if (n >= HIGHMEMORY_MIN_SIZE)
    {
        WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
        if (pProc && !pProc->wow64State) return AllocateMemoryHigh(n);
    }
    return AllocateMemory(n);
}
static void* WIN32_ABI w32_HeapAlloc(W32_HANDLE h, DWORD f, QWORD n)
{
    (void)h; if (!n) n = 16;
    void* p = w32_app_alloc(n);
    if (p && (f & 0x08)) w32_zero_mem_qword(p, n);
    return p;
}
static void* WIN32_ABI w32_HeapReAlloc(W32_HANDLE h, DWORD f, void* m, QWORD n)
{
    (void)h;
    QWORD req = n ? n : 16;
    void* p = w32_app_alloc(req);
    if (!p) return NULL;
    if (f & 0x08) w32_zero_mem_qword(p, req);
    if (m)
    {
        QWORD oldSz = GetAllocatedBlockSize(m);
        QWORD copySz = (oldSz > 0 && oldSz < req) ? oldSz : req;
        QWORD done, part;
        for (done = 0; done < copySz; done += part)
        {
            part = copySz - done > 0x40000000ULL ? 0x40000000ULL : copySz - done;
            MemCpy((BYTE*)p + done, (BYTE*)m + done, (int)part);
        }
        FreeMemory(m);
    }
    return p;
}
static W32_BOOL WIN32_ABI w32_HeapFree(W32_HANDLE h, DWORD f, void* m) { (void)h;(void)f; if (m) FreeMemory(m); return 1; }
static void w32_zero_mem_qword(void* dst, QWORD bytes)
{
    BYTE* p = (BYTE*)dst;
    while (bytes > 0)
    {
        QWORD chunk = (bytes > (16ULL * 1024ULL * 1024ULL)) ? (16ULL * 1024ULL * 1024ULL) : bytes;
        MemSet(p, 0, (int)chunk);
        p += chunk;
        bytes -= chunk;
    }
}

// jgrt.dll을 쓰는 프로그램은 VirtualAlloc 블록을 기록해 두고, 끝날 때 남은 것을 돌려준다
static MUTEX gs_vmemLock;
static BOOL  gs_vmemLockInit = FALSE;
static void w32_vmem_lock(void)
{
    if (!gs_vmemLockInit) { InitializeMutex(&gs_vmemLock); gs_vmemLockInit = TRUE; }
    Lock(&gs_vmemLock);
}
static void w32_vmem_note(void* p, BOOL add)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int i;
    if (!pProc || !pProc->useJgrt || !p) return;
    w32_vmem_lock();
    if (add)
    {
        if (pProc->vmemCount == pProc->vmemCap)
        {
            int cap = pProc->vmemCap ? pProc->vmemCap * 2 : 1024;
            void** v = (void**)AllocateMemory((QWORD)cap * sizeof(void*));
            if (v)
            {
                if (pProc->vmem)
                {
                    MemCpy(v, pProc->vmem, pProc->vmemCount * (int)sizeof(void*));
                    FreeMemory(pProc->vmem);
                }
                pProc->vmem = v;
                pProc->vmemCap = cap;
            }
        }
        if (pProc->vmemCount < pProc->vmemCap) pProc->vmem[pProc->vmemCount++] = p;
    }
    else
    {
        for (i = pProc->vmemCount - 1; i >= 0; i--)
            if (pProc->vmem[i] == p) { pProc->vmem[i] = pProc->vmem[--pProc->vmemCount]; break; }
    }
    Unlock(&gs_vmemLock);
}

void Win32_LockShared(BOOL lock)
{
    if (lock)
    {
        w32_lock_file_io();
        w32_vmem_lock();
        net_proto_tcp_lock(TRUE);
        WoW64_LockMedia(TRUE);
    }
    else
    {
        WoW64_LockMedia(FALSE);
        net_proto_tcp_lock(FALSE);
        Unlock(&gs_vmemLock);
        Unlock(&gs_fileIoLock);
    }
}

static void* WIN32_ABI w32_VirtualAlloc(void* a, QWORD n, DWORD t, DWORD pr)
{
    if (!n) n = 4096;
    if (a != NULL && (t & 0x3000U) == 0x1000U)
        return a;
    // 원하는 주소가 있거나 실행할 코드이면 프로그램 가까이(4GB 아래)에 둔다
    void* p = (a != NULL || (pr & 0xF0U)) ? AllocateMemory(n) : w32_app_alloc(n);
    if (p) { w32_zero_mem_qword(p, n); w32_vmem_note(p, TRUE); }
    return p;
}
static W32_BOOL WIN32_ABI w32_VirtualFree(void* a, QWORD n, DWORD t)
{
    (void)n;
    if (a && (t == 0 || (t & 0x8000U))) { w32_vmem_note(a, FALSE); FreeMemory(a); }
    return 1;
}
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
    si->lpMinimumApplicationAddress = (void*)0x10000ULL;
    si->lpMaximumApplicationAddress = (void*)0x7FFFFFFF0000ULL;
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
    if (!src || cchSrc == 0) return 0;
    int srcLen = (cchSrc < 0) ? ((int)strlen(src) + 1) : cchSrc;
    int si = 0, out = 0;
    while (si < srcLen)
    {
        BYTE b0 = (BYTE)src[si];
        DWORD cpVal = '?';
        int adv = 1;
        if (b0 < 0x80u)
        {
            cpVal = b0;
        }
        else if ((b0 & 0xE0u) == 0xC0u && si + 1 < srcLen && ((BYTE)src[si + 1] & 0xC0u) == 0x80u)
        {
            cpVal = ((DWORD)(b0 & 0x1Fu) << 6) | (DWORD)((BYTE)src[si + 1] & 0x3Fu);
            adv = 2;
        }
        else if ((b0 & 0xF0u) == 0xE0u && si + 2 < srcLen &&
                 ((BYTE)src[si + 1] & 0xC0u) == 0x80u && ((BYTE)src[si + 2] & 0xC0u) == 0x80u)
        {
            cpVal = ((DWORD)(b0 & 0x0Fu) << 12) |
                    ((DWORD)((BYTE)src[si + 1] & 0x3Fu) << 6) |
                    (DWORD)((BYTE)src[si + 2] & 0x3Fu);
            adv = 3;
        }
        else if ((b0 & 0xF8u) == 0xF0u && si + 3 < srcLen &&
                 ((BYTE)src[si + 1] & 0xC0u) == 0x80u && ((BYTE)src[si + 2] & 0xC0u) == 0x80u &&
                 ((BYTE)src[si + 3] & 0xC0u) == 0x80u)
        {
            cpVal = ((DWORD)(b0 & 0x07u) << 18) |
                    ((DWORD)((BYTE)src[si + 1] & 0x3Fu) << 12) |
                    ((DWORD)((BYTE)src[si + 2] & 0x3Fu) << 6) |
                    (DWORD)((BYTE)src[si + 3] & 0x3Fu);
            adv = 4;
        }
        else
        {
            cpVal = b0;
        }
        si += adv;
        if (cpVal < 0x10000u)
        {
            if (dst && cchDst > 0)
            {
                if (out >= cchDst) return 0;
                dst[out] = (W32_WCHAR)cpVal;
            }
            out++;
        }
        else
        {
            DWORD v = cpVal - 0x10000u;
            if (dst && cchDst > 0)
            {
                if (out + 1 >= cchDst) return 0;
                dst[out] = (W32_WCHAR)(0xD800u + (v >> 10));
                dst[out + 1] = (W32_WCHAR)(0xDC00u + (v & 0x3FFu));
            }
            out += 2;
        }
    }
    return out;
}

static int WIN32_ABI w32_WideCharToMultiByte(W32_UINT cp, DWORD fl, const W32_WCHAR* src, int cchSrc,
                                             char* dst, int cchDst, const char* def, W32_BOOL* usedDef)
{
    (void)cp; (void)fl; (void)def;
    if (usedDef) *usedDef = 0;
    if (!src || cchSrc == 0) return 0;
    int srcLen = 0;
    if (cchSrc < 0) { while (src[srcLen]) srcLen++; srcLen++; } else srcLen = cchSrc;
    int si = 0, out = 0;
    while (si < srcLen)
    {
        DWORD cpVal = (DWORD)src[si++];
        if (cpVal >= 0xD800u && cpVal <= 0xDBFFu && si < srcLen &&
            src[si] >= 0xDC00u && src[si] <= 0xDFFFu)
        {
            DWORD lo = (DWORD)src[si++];
            cpVal = 0x10000u + (((cpVal - 0xD800u) << 10) | (lo - 0xDC00u));
        }
        if (cpVal < 0x80u)
        {
            if (dst && cchDst > 0) { if (out >= cchDst) return 0; dst[out] = (char)cpVal; }
            out += 1;
        }
        else if (cpVal < 0x800u)
        {
            if (dst && cchDst > 0)
            {
                if (out + 1 >= cchDst) return 0;
                dst[out] = (char)(0xC0u | (cpVal >> 6));
                dst[out + 1] = (char)(0x80u | (cpVal & 0x3Fu));
            }
            out += 2;
        }
        else if (cpVal < 0x10000u)
        {
            if (dst && cchDst > 0)
            {
                if (out + 2 >= cchDst) return 0;
                dst[out] = (char)(0xE0u | (cpVal >> 12));
                dst[out + 1] = (char)(0x80u | ((cpVal >> 6) & 0x3Fu));
                dst[out + 2] = (char)(0x80u | (cpVal & 0x3Fu));
            }
            out += 3;
        }
        else
        {
            if (dst && cchDst > 0)
            {
                if (out + 3 >= cchDst) return 0;
                dst[out] = (char)(0xF0u | (cpVal >> 18));
                dst[out + 1] = (char)(0x80u | ((cpVal >> 12) & 0x3Fu));
                dst[out + 2] = (char)(0x80u | ((cpVal >> 6) & 0x3Fu));
                dst[out + 3] = (char)(0x80u | (cpVal & 0x3Fu));
            }
            out += 4;
        }
    }
    return out;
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
    W32_HMODULE builtin = w32_get_builtin_module(moduleName);
    if (!builtin && pProc->jgrtIndex && Win32_IsJgrtName(moduleName))
        builtin = (W32_HMODULE)pProc->dlls[pProc->jgrtIndex - 1].imageBase;
    return builtin;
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
    if (pProc->jgrtIndex && Win32_IsJgrtName(moduleName))
        return (W32_HMODULE)pProc->dlls[pProc->jgrtIndex - 1].imageBase;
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
        void* fn = Win32_LookupJgrt(pProc, builtinName, lpProcName, 0);
        if (fn) return fn;
        fn = Win32_ResolveImport(builtinName, lpProcName);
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

static void* WIN32_ABI w32_malloc(QWORD sz) { return w32_app_alloc(sz ? sz : 16); }
static void* WIN32_ABI w32_calloc(QWORD nm, QWORD sz)
{
    QWORD tot = nm * sz; void* p = w32_app_alloc(tot ? tot : 16);
    if (p) w32_zero_mem_qword(p, tot ? tot : 16); return p;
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
// 프로그램이 소켓을 닫지 않고 끝나도 포트가 풀리도록 누가 열었는지 기록한다
static int w32_sock_note(int fd, BOOL add)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (pProc && fd > 0)
        for (int i = 0; i < WIN32_MAX_SOCKETS; i++)
            if (__sync_bool_compare_and_swap(&pProc->socks[i], add ? 0 : fd, add ? fd : 0)) break;
    return fd;
}
void Win32_CloseSockets(WIN32_PROCESS* pProc)
{
    for (int i = 0; i < WIN32_MAX_SOCKETS; i++)
        if (pProc->socks[i] > 0) { sclose(pProc->socks[i]); pProc->socks[i] = 0; }
}
static int WIN32_ABI w32_socket(int af, int type, int proto) { return w32_sock_note(socket(af, type, proto), TRUE); }
static int WIN32_ABI w32_connect(int s, void* name, int namelen) { return connect(s, (sockaddr*)name, (socklen_t)namelen); }
static int WIN32_ABI w32_send(int s, const char* buf, int len, int flags) { return send(s, (char*)buf, (size_t)len, flags); }
static int WIN32_ABI w32_recv(int s, char* buf, int len, int flags) { return recv(s, buf, (size_t)len, flags); }
static int WIN32_ABI w32_closesocket(int s) { w32_sock_note(s, FALSE); return sclose(s); }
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
    if (!to) return send(s, (char*)buf, (size_t)len, flags);
    return sendto(s, (char*)buf, (size_t)len, flags, (sockaddr*)to, (socklen_t)tolen);
}
static int WIN32_ABI w32_recvfrom(int s, char* buf, int len, int flags, void* from, int* fromlen)
{
    if (!from) return recv(s, buf, (size_t)len, flags);
    return recvfrom(s, buf, (size_t)len, flags, (sockaddr*)from, fromlen ? (socklen_t)*fromlen : 16);
}
static int WIN32_ABI w32_setsockopt(int s, int level, int optname, const char* optval, int optlen)
{
    (void)s; (void)level; (void)optname; (void)optval; (void)optlen;
    return 0;
}
static int WIN32_ABI w32_getsockopt(int s, int level, int optname, char* optval, int* optlen)
{
    (void)s; (void)level; (void)optname;
    if (optval && optlen && *optlen >= 4) *(int*)optval = 0;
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
    return w32_sock_note(r, TRUE);
}
static int WIN32_ABI w32_WSASocketA(int af, int type, int proto, void* lpProtocolInfo, DWORD g, DWORD flags)
{
    (void)lpProtocolInfo; (void)g; (void)flags;
    return w32_socket(af, type, proto);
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
// what: 0 내 주소, 1 상대 주소, 2 연결 상태 (1 연결됨, 0 아직, -1 실패)
static int WIN32_ABI w32_JgSockName(int s, int what, void* name)
{
    int r = net_proto_tcp_info(s, what, (sockaddr_in*)name);
    return r != -2 ? r : net_proto_udp_info(s, what, (sockaddr_in*)name);
}
static int WIN32_ABI w32_JgSockReady(int s, int write) { return write ? sselect(0, s, 0) : sselect(s, 0, 0); }
// 기다리지 않는 send. 받아들인 바이트 수를 돌려준다 (자리가 없으면 0)
static int WIN32_ABI w32_JgSockSend(int s, const char* buf, int len)
{
    if (net_proto_tcp_info(s, 2, NULL) == -2) return send(s, (char*)buf, (size_t)len, 0);
    return net_proto_tcp_send_some(s, (char*)buf, (unsigned)len);
}
static int WIN32_ABI w32_getpeername(int s, void* name, int* namelen)
{
    if (!name || !namelen || *namelen < 16) return -1;
    *namelen = 16;
    return w32_JgSockName(s, 1, name);
}
static int WIN32_ABI w32_getsockname(int s, void* name, int* namelen)
{
    if (!name || !namelen || *namelen < 16) return -1;
    *namelen = 16;
    return w32_JgSockName(s, 0, name);
}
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
    if (strcmp(name, "jg-os-pc") == 0)          // 이 컴퓨터 (gethostname이 주는 이름)
    {
        static char own[16];
        netif_t* nif = netif_get_default();
        const BYTE* b = nif ? (const BYTE*)&nif->ip : NULL;
        if (b && nif->ip) SPrintf(own, "%d.%d.%d.%d", b[0], b[1], b[2], b[3]);
        else MemCpy(own, "127.0.0.1", 10);
        name = own;
    }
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

void Win32_SetupThreadTEB(WIN32_PROCESS* pProc, TCB* task, QWORD pid, QWORD tid, void** outTebBlock)
{
    if (!task || !outTebBlock) return;
    BYTE* teb = (BYTE*)AllocateMemory(4096);
    if (!teb) return;
    MemSet(teb, 0, 4096);

    QWORD stackBot = (QWORD)task->pvStackAddress;
    QWORD stackTop = stackBot + task->qwStackSize;
    *(QWORD*)(teb + 0x08) = stackTop;
    *(QWORD*)(teb + 0x10) = stackBot;
    *(QWORD*)(teb + 0x30) = (QWORD)teb;
    *(QWORD*)(teb + 0x40) = pid;
    *(QWORD*)(teb + 0x48) = tid;

    /* Minimal zeroed PEB & RTL_USER_PROCESS_PARAMETERS inside TEB page so
     * CRT/Win32 code reading gs:[0x30]->PEB(0x60)->ProcessParameters(0x20)
     * never dereferences NULL (physical 0x20 -> non-canonical #GP on real HW). */
    BYTE* peb = teb + 0x800;
    BYTE* procParams = teb + 0xA00;
    *(QWORD*)(peb + 0x10) = pProc ? pProc->imageBase : 0;
    *(QWORD*)(peb + 0x20) = (QWORD)procParams;
    *(QWORD*)(teb + 0x60) = (QWORD)peb;

    QWORD* tlsArray = (QWORD*)(teb + 0x400);
    *(QWORD*)(teb + 0x58) = (QWORD)tlsArray;
    if (pProc && (pProc->peTlsRawSize > 0 || pProc->peTlsZeroSize > 0))
    {
        QWORD total = pProc->peTlsRawSize + pProc->peTlsZeroSize;
        BYTE* tlsMem = (BYTE*)AllocateMemory(total ? total : 64);
        if (tlsMem)
        {
            if (total > 0) w32_zero_mem_qword(tlsMem, total);
            if (pProc->peTlsRawStart && pProc->peTlsRawSize > 0)
                MemCpy(tlsMem, (const void*)pProc->peTlsRawStart, (int)pProc->peTlsRawSize);
            tlsArray[0] = (QWORD)tlsMem;
        }
    }

    *outTebBlock = teb;
    task->qwGSBase = (QWORD)teb;
    WriteMSR(0xC0000101ULL, ((QWORD)teb) >> 32, ((QWORD)teb) & 0xFFFFFFFFULL);
}

void Win32_FreeThreadTEB(TCB* task, void** ioTebBlock)
{
    if (task)
    {
        task->qwGSBase = 0;
        WriteMSR(0xC0000101ULL, 0, 0);
    }
    if (ioTebBlock && *ioTebBlock)
    {
        QWORD* tlsArray = (QWORD*)((BYTE*)(*ioTebBlock) + 0x400);
        if (tlsArray[0]) FreeMemory((void*)tlsArray[0]);
        FreeMemory(*ioTebBlock);
        *ioTebBlock = NULL;
    }
}

static void Win32_ChildThreadTrampoline(void)
{
    WIN32_THREAD_ENTRY* pThr = __atomic_load_n(&gs_pPendingWin32Thread, __ATOMIC_ACQUIRE);
    if (!pThr) { ExitTask(); return; }
    TCB* selfTask = NULL;
    {
        BOOL bPrevInt = SetInterruptFlag(FALSE);
        selfTask = GetRunningTask(GetAPICID());
        pThr->qwTaskID = selfTask ? selfTask->stLink.qwID : 0;
        SetInterruptFlag(bPrevInt);
    }
    __atomic_store_n(&gs_pPendingWin32Thread, NULL, __ATOMIC_RELEASE);

    WIN32_PROCESS* pOwner = (WIN32_PROCESS*)pThr->ownerProc;
    if (selfTask && (!pOwner || !pOwner->isPE32))
    {
        QWORD pid = pOwner ? pOwner->qwTaskID : pThr->qwTaskID;
        Win32_SetupThreadTEB(pOwner, selfTask, pid, pThr->qwTaskID, &pThr->tebBlock);
    }

    DWORD ret = 0;
    if (pThr->entry)
    {
        if (pOwner && pOwner->isPE32)
        {
            while (pThr->suspended) Sleep(1);
            ret = WoW64_RunThread32(pOwner, (DWORD)(QWORD)pThr->entry, (DWORD)(QWORD)pThr->param, &pThr->tebBlock);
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
    if (selfTask)
        Win32_FreeThreadTEB(selfTask, &pThr->tebBlock);
    pThr->exitCode = ret;
    __atomic_store_n(&pThr->exited, TRUE, __ATOMIC_RELEASE);
    ExitTask();
}

static W32_HANDLE WIN32_ABI w32_CreateThread(void* lpSec, QWORD dwStackSize,
                                             W32_THREADPROC lpStart, void* lpParam,
                                             DWORD dwFlags, DWORD* lpThreadId)
{
    (void)lpSec; (void)dwStackSize;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !lpStart) return NULL;
    int slot = -1, i, pass;
    while (__atomic_exchange_n(&gs_bWin32ThreadLaunchLock, 1, __ATOMIC_ACQUIRE) != 0)
        Sleep(1);
    // 끝난 스레드의 자리는 핸들까지 닫힌 것부터 다시 쓴다. 아직 핸들을 가진 쪽이 기다릴(join) 수 있다.
    for (pass = 0; pass < 2 && slot < 0; pass++)
    {
        for (i = 0; i < WIN32_MAX_THREADS; i++)
        {
            WIN32_THREAD_ENTRY* e = &pProc->threads[i];
            if (!e->used || (e->exited && (pass == 1 || e->closed)))
            {
                slot = i;
                break;
            }
        }
    }
    if (slot < 0)
    {
        __atomic_store_n(&gs_bWin32ThreadLaunchLock, 0, __ATOMIC_RELEASE);
        return NULL;
    }

    WIN32_THREAD_ENTRY* t = &pProc->threads[slot];
    if (t->used && t->tebBlock && pProc->isPE32)
    {
        WaitForTaskOffCPU(t->qwTaskID);
        WoW64_FreeThreadBlock(t->tebBlock);
    }
    else if (t->used && t->tebBlock)
    {
        QWORD* tlsArr = (QWORD*)((BYTE*)t->tebBlock + 0x400);       // ExitThread나 TerminateThread로 끝난 스레드
        WaitForTaskOffCPU(t->qwTaskID);
        if (tlsArr[0]) FreeMemory((void*)tlsArr[0]);
        FreeMemory(t->tebBlock);
    }
    MemSet(t, 0, sizeof(WIN32_THREAD_ENTRY));
    t->exited = FALSE;
    t->entry = lpStart;
    t->param = lpParam;
    t->ownerProc = pProc;
    t->suspended = (pProc->isPE32 && (dwFlags & 4)) ? TRUE : FALSE;
    t->used = TRUE;

    __atomic_store_n(&gs_pPendingWin32Thread, t, __ATOMIC_RELEASE);
    TCB* pTask = CreateTaskWithStack(TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0,
                            (QWORD)Win32_ChildThreadTrampoline, TASK_LOADBALANCINGID,
                            (pProc->useJgrt || pProc->isPE32) ? WIN32_JGRT_STACKSIZE : TASK_STACKSIZE);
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
        EndTaskSafely(tid);
    }
    return 1;
}

static W32_BOOL WIN32_ABI w32_SetThreadPriority(W32_HANDLE hThread, int nPriority) { (void)hThread; (void)nPriority; return 1; }
static DWORD WIN32_ABI w32_ResumeThread(W32_HANDLE hThread)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = thread_to_idx(hThread);
    if (!pProc || idx < 0 || !pProc->threads[idx].suspended) return 0;
    pProc->threads[idx].suspended = FALSE;
    return 1;
}
static DWORD WIN32_ABI w32_SuspendThread(W32_HANDLE hThread) { (void)hThread; return 0; }

// A free slot, taken in one step: threads create events at the same time. All but the kind is empty
static int sync_new(WIN32_PROCESS* pProc)
{
    for (int i = 0; i < WIN32_MAX_SYNCOBJS; i++)
    {
        WIN32_SYNC_OBJ* o = &pProc->syncObjs[i];
        BOOL unused = FALSE;
        if (o->used || !__atomic_compare_exchange_n(&o->used, &unused, TRUE, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) continue;
        o->kind = 0; o->manualReset = FALSE; o->signaled = 0; o->maxCount = 0; o->ownerTaskID = 0; o->name[0] = '\0';
        return i;
    }
    return -1;
}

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
    }
    if ((slot = sync_new(pProc)) < 0) return NULL;
    WIN32_SYNC_OBJ* o = &pProc->syncObjs[slot];
    o->kind = 1; o->manualReset = bManualReset ? TRUE : FALSE;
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
    }
    if ((slot = sync_new(pProc)) < 0) return NULL;
    WIN32_SYNC_OBJ* o = &pProc->syncObjs[slot];
    o->kind = 2; o->signaled = bInitialOwner ? 0 : 1;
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
    int slot = sync_new(pProc);
    if (slot < 0) return NULL;
    WIN32_SYNC_OBJ* o = &pProc->syncObjs[slot];
    o->kind = 3; o->signaled = lInit; o->maxCount = (lMax > 0) ? lMax : 1;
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
static W32_BOOL WIN32_ABI w32_FlushFileBuffers(W32_HANDLE hFile)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = file_to_idx(hFile);
    if (!pProc || idx < 0 || !pProc->files[idx].used) return 1;
    WIN32_FILE* f = &pProc->files[idx];
    W32_BOOL ok = 1;
    w32_lock_file_io();
    if (f->dirty && f->writable && f->data)
    {
        ok = VFS_WriteFile(f->path, f->data, f->size) ? 1 : 0;
        if (ok) f->dirty = FALSE;
    }
    Unlock(&gs_fileIoLock);
    return ok;
}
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
    int count = VFS_CopyAllVolumes(volumes);
    for (int i = 0; i < count; ++i)
        if (volumes[i].letter == path[0] || volumes[i].letter + ('a' - 'A') == path[0])
            return volumes[i].bus == BLOCKDEV_BUS_USB ? 2 : volumes[i].bus == BLOCKDEV_BUS_NET ? 4 : 3;
    return 1;
}
static W32_BOOL WIN32_ABI w32_GetDiskFreeSpaceA(const char* root, DWORD* spc, DWORD* bps, DWORD* freeC, DWORD* totalC)
{
    QWORD freeBytes, total;
    char path[VFS_MAX_PATH];
    Win32_NormalizePath(root && root[0] ? root : ".", path, sizeof(path));
    if (!VFS_GetSpace(path, &freeBytes, &total)) return 0;
    DWORD per = 8;      // sectors per cluster, enough for the cluster numbers to fit in 32 bits
    while (total / (per * 512ULL) > 0xFFFFFFFFULL) per *= 2;
    if (spc) *spc = per;
    if (bps) *bps = 512;
    if (freeC) *freeC = (DWORD)(freeBytes / (per * 512ULL));
    if (totalC) *totalC = (DWORD)(total / (per * 512ULL));
    return 1;
}
static W32_BOOL WIN32_ABI w32_GetDiskFreeSpaceExA(const char* root, QWORD* avail, QWORD* tot, QWORD* freeB)
{
    QWORD freeBytes, total;
    char path[VFS_MAX_PATH];
    Win32_NormalizePath(root && root[0] ? root : ".", path, sizeof(path));
    if (!VFS_GetSpace(path, &freeBytes, &total)) return 0;
    if (avail) *avail = freeBytes;
    if (tot)   *tot   = total;
    if (freeB) *freeB = freeBytes;
    return 1;
}
static void WIN32_ABI w32_GlobalMemoryStatus(W32_MEMORYSTATUS* lpBuf)
{
    if (!lpBuf) return;
    QWORD start = 0, total = 0, meta = 0, used = 0;
    QWORD highTotal, highUsed, avail;
    GetDynamicMemoryInformation(&start, &total, &meta, &used);
    GetHighMemoryInformation(&highTotal, &highUsed);
    total += highTotal; used += highUsed;
    avail = (total > used) ? total - used : 0;
    lpBuf->dwLength = sizeof(W32_MEMORYSTATUS);
    lpBuf->dwTotalPhys = total > 0xFFFFF000ULL ? 0xFFFFF000U : (DWORD)total;    // 이 구조체는 4GB까지만 나타낸다
    lpBuf->dwAvailPhys = avail > 0xFFFFF000ULL ? 0xFFFFF000U : (DWORD)avail;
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
    // The clock of the computer, read once, and the ticks since then (100 ns units since 1601)
    static QWORD base;
    if (!base)
    {
        WORD y = 2026; BYTE mo = 1, d = 1, dow = 0, h = 0, mi = 0, s = 0;
        ReadRTCDate(&y, &mo, &d, &dow); ReadRTCTime(&h, &mi, &s);
        QWORD yy = y - (mo <= 2), days = yy * 365 + yy / 4 - yy / 100 + yy / 400 + (153 * (QWORD)(mo > 2 ? mo - 3 : mo + 9) + 2) / 5 + d - 1;
        QWORD sec = (days - 584694) * 86400ULL + h * 3600ULL + mi * 60ULL + s;     // 584694: 1601-01-01
        base = sec * 10000000ULL - GetTickCount() * 10000ULL;
    }
    *lpFT = base + GetTickCount() * 10000ULL;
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
    DWORD status;           // 0=No driver, 1=Kernel driver, 2=INF found but no driver file runs, 3=Driver file runs
    DWORD reserved;
    char  hwId[64];
    char  compatId[64];
    char  kernelDriver[32];
    char  devDesc[80];
    char  provider[48];
    char  driverVer[32];
    char  infPath[128];
    char  sysName[64];
} JG_HW_DEVICE;

// Same layout as in WinApps/devmgr.c
typedef struct {
    JG_HW_DEVICE base;
    DWORD state;            // DRIVER_STATE_*
    DWORD problem;          // DRIVER_PROBLEM_* (the codes of the Windows Device Manager)
    DWORD ntStatus;
    DWORD pad;
    char  service[32];
    char  matchedId[64];
    char  detail[160];
} JG_HW_DEVICE_EX;

static void jg_fill_driver(JG_HW_DEVICE* d, BYTE* out, DWORD stride, BOOL known, const DRIVER_STATUS* st)
{
    JG_HW_DEVICE_EX* ex = (stride >= sizeof(JG_HW_DEVICE_EX)) ? (JG_HW_DEVICE_EX*)out : NULL;
    k_strncpy(d->kernelDriver, "None", sizeof(d->kernelDriver));
    if (known)
    {
        d->status = st->state == DRIVER_STATE_FILE ? 3U : st->state == DRIVER_STATE_KERNEL ? 1U : st->infPath[0] ? 2U : 0U;
        if (st->state == DRIVER_STATE_KERNEL) k_strncpy(d->kernelDriver, st->service, sizeof(d->kernelDriver));
        if (st->desc[0]) k_strncpy(d->devDesc, st->desc, sizeof(d->devDesc));
        k_strncpy(d->provider, st->provider, sizeof(d->provider));
        k_strncpy(d->driverVer, st->driverVer, sizeof(d->driverVer));
        k_strncpy(d->infPath, st->infPath, sizeof(d->infPath));
        const char* leaf = st->sysPath;
        for (const char* p = st->sysPath; *p; p++) if (*p == '/') leaf = p + 1;
        k_strncpy(d->sysName, leaf, sizeof(d->sysName));
    }
    if (ex)
    {
        MemSet(ex, 0, sizeof(*ex));
        ex->state = known ? st->state : DRIVER_STATE_WAITING;
        if (known)
        {
            ex->problem = st->problem;
            ex->ntStatus = st->ntStatus;
            k_strncpy(ex->service, st->service, sizeof(ex->service));
            k_strncpy(ex->matchedId, st->matchedId, sizeof(ex->matchedId));
            k_strncpy(ex->detail, st->detail, sizeof(ex->detail));
        }
    }
    MemCpy(out, d, sizeof(*d));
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
static char gs_jgLaunchArgs[512];
static void jg_async_launch_task(void)
{
    char lp[256], la[512], err[128];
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
    int cnt = VFS_CopyAllVolumes(vols);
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

// Shared folders of other computers (FS/smb.h). Texts are UTF-8.
static int WIN32_ABI w32_JG_SmbConnect(const char* server, const char* share, const char* user, const char* password, int remember)
{
    return server && share && user && password ? SMB_Connect(server, share, user, password, remember != 0) : 0;
}
static int WIN32_ABI w32_JG_SmbDisconnect(int letter) { return SMB_Disconnect((char)letter) ? 1 : 0; }
static int WIN32_ABI w32_JG_SmbShares(const char* server, const char* user, const char* password, char* out, int cap)
{
    return server && user && password && out && cap > 1 ? SMB_ListShares(server, user, password, out, cap) : -1;
}
static void WIN32_ABI w32_JG_SmbDrives(char* out, int cap) { if (out && cap > 1) SMB_List(out, cap); }
static void WIN32_ABI w32_JG_SmbError(char* out, int cap) { if (out && cap > 1) k_strncpy(out, SMB_LastError(), cap); }

static int WIN32_ABI w32_JG_ListDir(const char* path, JG_DIR_ENTRY* outBuf, int maxCount)
{
    if (!path || !outBuf || maxCount <= 0) return -1;
    if (maxCount > 65536) maxCount = 65536;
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
    if (op == 4 && dst && dst[0]) return VFS_Rename(src, dst) ? 1 : 0;     // only inside of one drive, at once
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

// A file of this size with undefined contents, to be filled through JG_OpenUpdate. Replaces a file of that name.
static int WIN32_ABI w32_JG_ReserveFile(const char* path, QWORD size)
{
    if (!path || strlen(path) >= VFS_MAX_PATH) return 0;
    char normalized[VFS_MAX_PATH];
    Win32_NormalizePath(path, normalized, sizeof(normalized));
    return VFS_ReserveFile(normalized, size) ? 1 : 0;
}

// Handle for reading and writing anywhere inside an existing file larger than 64 KB. Its size cannot change.
static W32_HANDLE WIN32_ABI w32_JG_OpenUpdate(const char* path)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int slot;
    if (!pProc || !path || strlen(path) >= VFS_MAX_PATH) return W32_INVALID_HANDLE_VALUE;
    for (slot = 0; slot < WIN32_MAX_FILES && pProc->files[slot].used; slot++) {}
    if (slot == WIN32_MAX_FILES) return W32_INVALID_HANDLE_VALUE;
    WIN32_FILE* f = &pProc->files[slot];
    MemSet(f, 0, sizeof(WIN32_FILE));
    Win32_NormalizePath(path, f->path, sizeof(f->path));
    f->update = (VFS_WRITER*)AllocateMemory(sizeof(VFS_WRITER));
    if (!f->update) return W32_INVALID_HANDLE_VALUE;
    if (!VFS_UpdaterOpen(f->update, f->path) || f->update->job.len <= 65536)
    {
        VFS_UpdaterClose(f->update);
        FreeMemory(f->update);
        f->update = NULL;
        return W32_INVALID_HANDLE_VALUE;
    }
    f->size = f->update->job.len;
    f->streaming = TRUE;
    f->cacheBuf = (BYTE*)AllocateMemory(65536);
    f->cacheCap = f->cacheBuf ? 65536U : 0U;
    f->used = TRUE;
    return (W32_HANDLE)(H_FILE_BASE + (QWORD)slot);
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
    else if (jg_ends_ci(path, ".torrent") || jg_ends_ci(path, ".magnet")) appName = "jgtorrent.exe";
    else if (jg_ends_ci(path, ".mp4") || jg_ends_ci(path, ".mkv") || jg_ends_ci(path, ".avi") ||
             jg_ends_ci(path, ".flv") || jg_ends_ci(path, ".mov") || jg_ends_ci(path, ".m4v"))
        appName = "videoplayer.exe";
    else if (jg_ends_ci(path, ".wav") || jg_ends_ci(path, ".aac")) appName = "musicplayer.exe";
    else if (jg_ends_ci(path, ".txt") || jg_ends_ci(path, ".md") || jg_ends_ci(path, ".log") ||
             jg_ends_ci(path, ".ini") || jg_ends_ci(path, ".cfg"))
        appName = "jgedit.exe"; // the built-in viewer below is used when it is missing

    if (appName)
    {
        VFS_VOLUME_INFO vols[VFS_MAX_VOLUMES];
        int cnt = VFS_CopyVolumeSnapshot(vols);
        for (int i = 0; i < cnt; i++)
        {
            char app[128];
            if (Win32_ResolveAppExePath(vols[i].letter, appName, app, sizeof(app)))
            {
                k_strncpy(gs_jgLaunchPath, app, sizeof(gs_jgLaunchPath));
                if (strcmp(appName, "videoplayer.exe") == 0)
                    SPrintf(gs_jgLaunchArgs, "\"%s\"", path);
                else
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
            char app[128];
            if (Win32_ResolveAppExePath(vols[i].letter, "webbrowser.exe", app, sizeof(app)))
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

static int jg_enum_devices(BYTE* out, int maxCount, DWORD stride)
{
    if (!out || maxCount <= 0) return 0;
    int count = 0;
    JG_HW_DEVICE dev;
    JG_HW_DEVICE* d = &dev;
    DRIVER_STATUS st;

    // 1. Enumerate all live PCI / PCIe devices
    for (element* el = pci_devices.head; el != NULL && count < maxCount; el = el->next)
    {
        pciDev_t* p = (pciDev_t*)el->data;
        if (!p) continue;
        MemSet(d, 0, sizeof(*d));
        d->busType = 1;
        d->vendorId = p->vendorID;
        d->deviceId = p->deviceID;
        DWORD subsys = pci_configRead(p, 0x2C, 4);
        d->subsysVendor = (WORD)(subsys & 0xFFFFU);
        d->subsysDevice = (WORD)((subsys >> 16) & 0xFFFFU);
        d->classCode = p->classID;
        d->subclassCode = p->subclassID;
        d->progIf = p->interfaceID;
        d->revId = p->revID;
        d->bus = p->bus;
        d->slot = p->device;
        d->func = p->func;
        d->irq = p->irq;
        d->bar0 = (QWORD)p->bar[0].baseAddress;

        SPrintf(d->hwId, "PCI\\VEN_%04X&DEV_%04X", (DWORD)p->vendorID, (DWORD)p->deviceID);
        SPrintf(d->compatId, "PCI\\CC_%02X%02X%02X", (DWORD)p->classID, (DWORD)p->subclassID, (DWORD)p->interfaceID);
        BOOL known = DriverManager_GetPciStatus(p, &st);
        jg_fill_driver(d, out + (QWORD)count++ * stride, stride, known, &st);
    }

    // 2. Enumerate all live USB devices (xHCI/EHCI/OHCI/UHCI/Hubs)
    for (int i = 0; i < USB_MAX_REGISTERED_DEVICES && count < maxCount; i++)
    {
        usb_device_t* udev = usb_acquireDevice(i);
        if (!udev) continue;
        if (udev->vendor == 0 && udev->product == 0) { usb_releaseDevice(udev); continue; }
        MemSet(d, 0, sizeof(*d));
        d->busType = 2;
        d->vendorId = udev->vendor;
        d->deviceId = udev->product;
        d->revId = (BYTE)(udev->releaseNumber & 0xFFU);
        d->bus = (BYTE)udev->speed;
        d->slot = udev->num;
        d->func = udev->numConfigurations;
        d->classCode = udev->usbClass;
        d->subclassCode = udev->usbSubclass;
        d->progIf = udev->usbProtocol;
        if (d->classCode == 0 && udev->interfaces.head && udev->interfaces.head->data)
        {
            usb_interface_t* iface = (usb_interface_t*)udev->interfaces.head->data;
            d->classCode = iface->descriptor.interfaceClass;
            d->subclassCode = iface->descriptor.interfaceSubclass;
            d->progIf = iface->descriptor.interfaceProtocol;
        }
        SPrintf(d->hwId, "USB\\VID_%04X&PID_%04X", (DWORD)udev->vendor, (DWORD)udev->product);
        SPrintf(d->compatId, "USB\\CLASS_%02X&SUBCLASS_%02X", (DWORD)d->classCode, (DWORD)d->subclassCode);
        if (udev->productName[0]) k_strncpy(d->devDesc, udev->productName, sizeof(d->devDesc));
        BOOL known = DriverManager_GetUsbStatus(udev, &st);
        jg_fill_driver(d, out + (QWORD)count++ * stride, stride, known, &st);
        usb_releaseDevice(udev);
    }

    return count;
}

static int WIN32_ABI w32_JG_EnumHardwareDevices(JG_HW_DEVICE* outBuf, int maxCount)
{
    return jg_enum_devices((BYTE*)outBuf, maxCount, sizeof(JG_HW_DEVICE));
}

static int WIN32_ABI w32_JG_EnumHardwareDevicesEx(void* outBuf, int maxCount, DWORD structSize)
{
    return structSize >= sizeof(JG_HW_DEVICE_EX) ? jg_enum_devices((BYTE*)outBuf, maxCount, structSize) : 0;
}

// Copies the .inf and its files to WinApps/Drivers and starts the driver for the devices it matches
static int WIN32_ABI w32_JG_InstallDriver(const char* infPath, char* message, DWORD messageCap)
{
    char path[256];
    if (!infPath || !message || messageCap == 0) return 0;
    Win32_NormalizePath(infPath, path, sizeof(path));
    return DriverManager_InstallInf(path, message, (int)messageCap) ? 1 : 0;
}

static int WIN32_ABI w32_JG_RescanDrivers(char* message, DWORD messageCap)
{
    return (message && messageCap > 0 && DriverManager_Rescan(message, (int)messageCap)) ? 1 : 0;
}

// Called by programs that run a device themselves (wifimgr.exe). It only marks the device: whether a
// driver file works is decided by the driver manager.
static int WIN32_ABI w32_JG_BindWinDriver(const char* hwId, const char* devDesc, const char* provider,
                                          const char* driverVer, const char* infPath, const char* sysName,
                                          DWORD sysEntryRva, DWORD status)
{
    (void)provider; (void)driverVer; (void)infPath; (void)sysName; (void)sysEntryRva; (void)status;
    WIN32_PROCESS* proc = Win32_GetCurrentProcess();
    if (!hwId || !hwId[0] || !proc) return 0;
    const char* app = proc->exePath;
    for (const char* p = proc->exePath; *p; p++) if (*p == '/' || *p == '\\') app = p + 1;
    return DriverManager_SetUserMode(hwId, app, devDesc) ? 1 : 0;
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
    int cnt = 0;
    // devIndex is the registry slot: it stays the same until the device is unplugged
    for (int i = 0; i < USB_MAX_REGISTERED_DEVICES && cnt < maxCount; i++)
    {
        usb_device_t* u = usb_acquireDevice(i);
        if (!u) continue;
        if (u->vendor == 0 && u->product == 0) { usb_releaseDevice(u); continue; }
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
        usb_releaseDevice(u);
    }
    return cnt;
}

static int WIN32_ABI w32_JG_UsbGetEndpoints(DWORD devIndex, JG_USB_EP_INFO* outEps, int maxEps)
{
    if (!outEps || maxEps <= 0) return 0;
    usb_device_t* u = usb_acquireDevice((int)devIndex);
    if (!u) return 0;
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
    usb_releaseDevice(u);
    return cnt;
}

// USB 컨트롤러가 닿지 못할 수 있는 4GB 위쪽 버퍼의 복사본
static void* w32_usb_low(const void* buffer, DWORD length)
{
    void* p = AllocateMemory(length ? length : 16);
    if (p) MemCpy(p, buffer, (int)length);
    return p;
}

static int WIN32_ABI w32_JG_UsbControlTransfer(const JG_USB_CTRL_REQ* req)
{
    if (!req) return 0;
    if (req->isIn && (!req->buffer || req->length == 0)) return 0;
    if (req->buffer && IsHighMemory(req->buffer))
    {
        JG_USB_CTRL_REQ low = *req;
        low.buffer = w32_usb_low(req->buffer, req->length);
        if (!low.buffer) return 0;
        int done = w32_JG_UsbControlTransfer(&low);
        if (req->isIn) MemCpy(req->buffer, low.buffer, (int)req->length);
        FreeMemory(low.buffer);
        return done;
    }
    usb_device_t* u = usb_acquireDevice((int)req->devIndex);
    if (!u) return 0; // unplugged
    BYTE hiVal = (BYTE)((req->value >> 8) & 0xFFU);
    BYTE loVal = (BYTE)(req->value & 0xFFU);
    bool ok;
    if (req->isIn)
        ok = usb_controlIn(u, req->buffer, req->reqType, req->request, hiVal, loVal, req->index, req->length);
    else if (req->length == 0 || !req->buffer)
        ok = usb_controlSet(u, req->reqType, req->request, hiVal, loVal, req->index);
    else
        ok = usb_controlOut(u, req->buffer, req->reqType, req->request, hiVal, loVal, req->index, req->length);
    usb_releaseDevice(u);
    return ok ? 1 : 0;
}

static int WIN32_ABI w32_JG_UsbBulkTransfer(const JG_USB_BULK_REQ* req)
{
    if (!req || !req->buffer || req->length == 0 || req->length > 65536U) return -1;
    if (IsHighMemory(req->buffer))
    {
        JG_USB_BULK_REQ low = *req;
        low.buffer = w32_usb_low(req->buffer, req->length);
        if (!low.buffer) return -1;
        int done = w32_JG_UsbBulkTransfer(&low);
        if (req->isIn && done > 0) MemCpy(req->buffer, low.buffer, done);
        FreeMemory(low.buffer);
        return done;
    }
    usb_device_t* u = usb_acquireDevice((int)req->devIndex);
    if (!u) return -1; // unplugged

    usb_endpoint_t* targetEp = NULL;
    usb_endpointDir_t wantDir = req->isIn ? EP_IN : EP_OUT;
    BYTE wantNum = (BYTE)(req->epAddr & 0x0FU);
    for (element* el = u->endpoints.head; el != NULL; el = el->next)
    {
        usb_endpoint_t* ep = (usb_endpoint_t*)el->data;
        if (!ep || ep->type != EP_BULK || ep->dir != wantDir) continue;
        if (wantNum == 0 || ep->address == wantNum) { targetEp = ep; break; }
    }
    if (!targetEp) { usb_releaseDevice(u); return -1; }

    if (req->isIn)
    {
        int received = usb_bulkIn(u, targetEp, req->buffer, req->length, req->pad);
        usb_releaseDevice(u);
        return received;
    }

    usb_transfer_t xfer;
    MemSet(&xfer, 0, sizeof(xfer));
    usb_constructTransfer(u, &xfer, USB_BULK, targetEp);
    xfer.timeoutMs = req->pad; /* 0 = default 5000ms, >0 = custom ms timeout */
    usb_outTransaction(&xfer, false, req->buffer, req->length);
    usb_scheduleTransfer(&xfer);
    usb_waitForTransfer(&xfer);
    int res = xfer.success ? (int)xfer.actualLength : -1;
    usb_destructTransfer(&xfer);
    usb_releaseDevice(u);
    return res;
}

/* Built-in Wi-Fi adapters whose driver file (.sys) runs in the kernel, see WinApps/jgwlan.h */
static int WIN32_ABI w32_JG_WlanGetInfo(DWORD index, DRIVER_WLAN_INFO* out)
{
    return (out && DriverKernel_WlanGetInfo(index, out)) ? 1 : 0;
}

static int WIN32_ABI w32_JG_WlanControl(DWORD index, const JG_WLAN_REQUEST* request)
{
    return request ? DriverKernel_WlanControl(index, request) : STATUS_INVALID_PARAMETER;
}

static int WIN32_ABI w32_JG_WlanSend(DWORD index, const void* frame, DWORD length)
{
    return (frame && DriverKernel_WlanSend(index, frame, length)) ? 1 : 0;
}

static int WIN32_ABI w32_JG_WlanReceive(DWORD index, void* buffer, DWORD capacity, DWORD timeoutMs)
{
    return buffer ? DriverKernel_WlanReceive(index, (BYTE*)buffer, capacity, timeoutMs) : -1;
}

/* Generic User-Space Virtual NIC (TAP) Ring for External File Drivers */
#define JG_TAP_TX_SLOTS 256
#define JG_TAP_MTU_BUF  1600
#define JG_TAP_STALE_MS 2000    /* Frames queued while Wi-Fi was down are worthless after this */
typedef struct {
    DWORD tick;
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

/* IPv4 TCP segment that only confirms: no data and no options (such as SACK) */
static int jg_tap_pure_ack(const BYTE* f, unsigned len)
{
    return len >= 54 && f[12] == 0x08 && f[13] == 0x00 && f[14] == 0x45 && f[16] == 0 && f[17] == 40 &&
           f[23] == 6 && (f[46] >> 4) == 5 && f[47] == 0x10;
}

static unsigned jg_tap_write_cb(char* buf, unsigned len)
{
    if (!buf || len == 0 || len > JG_TAP_MTU_BUF || !gs_tapTxRing) return 0;
    LockForSpinLock(&gs_tapLock);
    /* On the air a small confirmation takes nearly as long as a full data frame. If the one queued
     * last belongs to the same connection and confirms less, the new one says it all. */
    if (gs_tapTxHead != gs_tapTxTail && jg_tap_pure_ack((const BYTE*)buf, len))
    {
        JG_TAP_SLOT* last = &gs_tapTxRing[(gs_tapTxHead + JG_TAP_TX_SLOTS - 1U) % JG_TAP_TX_SLOTS];
        const BYTE *n = (const BYTE*)buf, *o = last->data;
        if (jg_tap_pure_ack(o, last->len) && MemCmp(n, o, 12) == 0 && MemCmp(n + 26, o + 26, 12) == 0)
        {
            DWORD an = ((DWORD)n[42] << 24) | ((DWORD)n[43] << 16) | ((DWORD)n[44] << 8) | n[45];
            DWORD ao = ((DWORD)o[42] << 24) | ((DWORD)o[43] << 16) | ((DWORD)o[44] << 8) | o[45];
            if ((int)(an - ao) > 0)     /* equal ones report a loss and have to stay */
            {
                MemCpy(last->data, buf, len);
                last->len = (WORD)len;
                UnlockForSpinLock(&gs_tapLock);
                return len;
            }
        }
    }
    DWORD next = (gs_tapTxHead + 1U) % JG_TAP_TX_SLOTS;
    if (next == gs_tapTxTail)
    {
        /* Full. Report it so TCP waits: silently dropping an accepted frame looks like loss on
         * the air and cuts the upload speed. Only frames nobody will send are thrown away. */
        if ((DWORD)GetTickCount() - gs_tapTxRing[gs_tapTxTail].tick < JG_TAP_STALE_MS)
        {
            UnlockForSpinLock(&gs_tapLock);
            return 0;
        }
        gs_tapTxTail = (gs_tapTxTail + 1U) % JG_TAP_TX_SLOTS;
    }
    gs_tapTxRing[gs_tapTxHead].tick = (DWORD)GetTickCount();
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
    while (gs_tapTxTail != gs_tapTxHead &&
           (DWORD)GetTickCount() - gs_tapTxRing[gs_tapTxTail].tick >= JG_TAP_STALE_MS)
        gs_tapTxTail = (gs_tapTxTail + 1U) % JG_TAP_TX_SLOTS;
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
    return netif_get_default();
}

static void jg_fill_netif_info(netif_t* nf, JG_NET_IF_INFO* out)
{
    MemSet(out, 0, sizeof(*out));
    if (!nf || !nf->dev) return;
    if (nf->dev->name) k_strncpy(out->ifName, nf->dev->name, sizeof(out->ifName));
    MemCpy(out->mac, nf->dev->dev_addr, 6);
    out->cfgType = nf->cfg;
    // eth0 has a fixed address until DHCP answers, also without a cable
    out->linkUp  = (nf->ip != 0) ? 1 : 0;
    if (rtl8169_isAvailable() && !rtl8169_isLinkUp() && strcmp(out->ifName, "eth0") == 0) out->linkUp = 0;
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
    QWORD highTotal, highUsed;
    GetHighMemoryInformation(&highTotal, &highUsed);
    total += highTotal; used += highUsed;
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
    if (Win32_KillProcessOfTask(taskId)) return 1;
    return EndTaskSafely(taskId) ? 1 : 0;
}

static int WIN32_ABI w32_JG_ReadDebugLog(char* outBuf, DWORD cap, DWORD* outLen)
{
    if (!outBuf || cap == 0) return 0;
    DWORD n = DebugLog_CopyTail(outBuf, cap);
    if (outLen) *outLen = n;
    return 1;
}

// One line of a program for JGOSDBG.LOG
static void WIN32_ABI w32_JG_WriteDebugLog(const char* tag, const char* text)
{
    char name[16], line[320];
    if (!tag || !text) return;
    k_strncpy(name, tag, sizeof(name) - 1);
    k_strncpy(line, text, sizeof(line) - 1);
    DebugLog_Write(name, "%s", line);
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

/* ============================================================================
 * MSVC /MT C++17 CRT, SRWLock/CV, Codepage/Locale, Wide File & Winsock2 Extras
 * ============================================================================ */
typedef struct {
    DWORD        dwFileAttributes;
    W32_FILETIME ftCreationTime;
    W32_FILETIME ftLastAccessTime;
    W32_FILETIME ftLastWriteTime;
    DWORD        nFileSizeHigh;
    DWORD        nFileSizeLow;
} W32_FILE_ATTRIBUTE_DATA;

typedef struct {
    void* BaseAddress;
    void* AllocationBase;
    DWORD AllocationProtect;
    WORD  PartitionId;
    WORD  Pad1;
    QWORD RegionSize;
    DWORD State;
    DWORD Protect;
    DWORD Type;
    DWORD Pad2;
} W32_MEM_BASIC_INFO;

static void WIN32_ABI w32_InitializeSListHead(void* listHead)
{
    if (listHead) MemSet(listHead, 0, 16);
}
static void* WIN32_ABI w32_EncodePointer(void* p) { return (void*)((QWORD)p ^ 0x5A3C9E712D4B8F01ULL); }
static void* WIN32_ABI w32_DecodePointer(void* p) { return (void*)((QWORD)p ^ 0x5A3C9E712D4B8F01ULL); }

static DWORD WIN32_ABI w32_FlsAlloc(void* cb)
{
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    if (!p) return 0xFFFFFFFFU;
    for (int i = 0; i < WIN32_MAX_TLS; i++)
    {
        if (!p->flsUsed[i])
        {
            p->flsUsed[i] = TRUE;
            p->flsValues[i] = NULL;
            p->flsCallbacks[i] = cb;
            return (DWORD)i;
        }
    }
    return 0xFFFFFFFFU;
}
static void* WIN32_ABI w32_FlsGetValue(DWORD idx)
{
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    if (!p || idx >= WIN32_MAX_TLS || !p->flsUsed[idx]) return NULL;
    return p->flsValues[idx];
}
static W32_BOOL WIN32_ABI w32_FlsSetValue(DWORD idx, void* val)
{
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    if (!p || idx >= WIN32_MAX_TLS || !p->flsUsed[idx]) return 0;
    p->flsValues[idx] = val;
    return 1;
}
static W32_BOOL WIN32_ABI w32_FlsFree(DWORD idx)
{
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    if (!p || idx >= WIN32_MAX_TLS) return 0;
    if (p->flsUsed[idx] && p->flsCallbacks[idx] && p->flsValues[idx])
    {
        typedef void (WIN32_ABI *FLS_CB)(void*);
        ((FLS_CB)p->flsCallbacks[idx])(p->flsValues[idx]);
    }
    p->flsUsed[idx] = FALSE;
    p->flsValues[idx] = NULL;
    p->flsCallbacks[idx] = NULL;
    return 1;
}

static void WIN32_ABI w32_InitializeSRWLock(volatile QWORD* lock)
{
    if (lock) *lock = 0ULL;
}
static void WIN32_ABI w32_AcquireSRWLockExclusive(volatile QWORD* lock)
{
    if (!lock) return;
    unsigned spin = 0;
    while (__sync_lock_test_and_set(lock, 1ULL) != 0ULL)
    {
        if (spin < 256) { __asm__ volatile("pause"); spin++; }
        else Schedule();
    }
}
static W32_BOOL WIN32_ABI w32_TryAcquireSRWLockExclusive(volatile QWORD* lock)
{
    if (!lock) return 0;
    return (__sync_lock_test_and_set(lock, 1ULL) == 0ULL) ? 1 : 0;
}
static void WIN32_ABI w32_ReleaseSRWLockExclusive(volatile QWORD* lock)
{
    if (lock) __sync_lock_release(lock);
}
static void WIN32_ABI w32_AcquireSRWLockShared(volatile QWORD* lock)
{ w32_AcquireSRWLockExclusive(lock); }
static void WIN32_ABI w32_ReleaseSRWLockShared(volatile QWORD* lock)
{ w32_ReleaseSRWLockExclusive(lock); }

static void WIN32_ABI w32_InitializeConditionVariable(volatile QWORD* cv)
{
    if (cv) *cv = 0ULL;
}
static void WIN32_ABI w32_WakeConditionVariable(volatile QWORD* cv)
{
    if (cv) __atomic_add_fetch(cv, 1ULL, __ATOMIC_SEQ_CST);
}
static void WIN32_ABI w32_WakeAllConditionVariable(volatile QWORD* cv)
{
    if (cv) __atomic_add_fetch(cv, 1ULL, __ATOMIC_SEQ_CST);
}
static W32_BOOL WIN32_ABI w32_SleepConditionVariableSRW(volatile QWORD* cv, volatile QWORD* lock,
                                                      DWORD ms, DWORD flags)
{
    (void)flags;
    if (!cv || !lock) return 0;
    QWORD seq = __atomic_load_n(cv, __ATOMIC_ACQUIRE);
    w32_ReleaseSRWLockExclusive(lock);
    QWORD start = GetTickCount();
    W32_BOOL ok = 1;
    while (__atomic_load_n(cv, __ATOMIC_ACQUIRE) == seq)
    {
        if (ms != W32_INFINITE && (GetTickCount() - start) >= ms) { ok = 0; break; }
        Sleep(1);
    }
    w32_AcquireSRWLockExclusive(lock);
    return ok;
}
static W32_BOOL WIN32_ABI w32_InitOnceBeginInitialize(volatile QWORD* once, DWORD flags, W32_BOOL* pending, void** ctx)
{
    (void)flags;
    if (!once || !pending) return 0;
    while (1)
    {
        QWORD v = __atomic_load_n(once, __ATOMIC_ACQUIRE);
        if (v & 2ULL) { *pending = 0; if (ctx) *ctx = (void*)(v & ~3ULL); return 1; }
        if (__sync_bool_compare_and_swap(once, 0ULL, 1ULL)) { *pending = 1; return 1; }
        Sleep(1);
    }
}
static W32_BOOL WIN32_ABI w32_InitOnceComplete(volatile QWORD* once, DWORD flags, void* ctx)
{
    (void)flags;
    if (!once) return 0;
    __atomic_store_n(once, ((QWORD)ctx & ~3ULL) | 2ULL, __ATOMIC_RELEASE);
    return 1;
}

static W32_BOOL WIN32_ABI w32_IsProcessorFeaturePresent(DWORD feat)
{
    if (feat == 2 || feat == 6 || feat == 8 || feat == 10 || feat == 12 ||
        feat == 13 || feat == 14 || feat == 17 || feat == 23)
        return 1;
    return 0;
}
static void WIN32_ABI w32_GetStartupInfoW(W32_STARTUPINFOW* si)
{
    if (!si) return;
    MemSet(si, 0, sizeof(W32_STARTUPINFOW));
    si->cb = sizeof(W32_STARTUPINFOW);
    si->hStdInput = (W32_HANDLE)1;
    si->hStdOutput = (W32_HANDLE)2;
    si->hStdError = (W32_HANDLE)3;
}
static W32_HANDLE WIN32_ABI w32_GetCurrentProcess(void) { return (W32_HANDLE)(long long)-1; }
static W32_HANDLE WIN32_ABI w32_GetCurrentThread(void) { return (W32_HANDLE)(long long)-2; }
static W32_BOOL WIN32_ABI w32_TerminateProcess(W32_HANDLE h, W32_UINT code)
{
    if (h == (W32_HANDLE)(long long)-1) w32_ExitProcess(code);
    return 1;
}
static W32_BOOL WIN32_ABI w32_GetExitCodeProcess(W32_HANDLE h, DWORD* pCode)
{ (void)h; if (pCode) *pCode = 0; return 1; }
static W32_BOOL WIN32_ABI w32_CreateProcessW(const W32_WCHAR* a, W32_WCHAR* c, void* pa, void* ta,
                                             W32_BOOL inh, DWORD fl, void* env, const W32_WCHAR* cd,
                                             void* si, void* pi)
{
    (void)a;(void)c;(void)pa;(void)ta;(void)inh;(void)fl;(void)env;(void)cd;(void)si;(void)pi;
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    if (p) p->dwLastError = 2;
    return 0;
}
static W32_BOOL WIN32_ABI w32_GetModuleHandleExW(DWORD fl, const W32_WCHAR* nameW, W32_HMODULE* outMod)
{
    (void)fl;
    if (!outMod) return 0;
    *outMod = w32_GetModuleHandleW(nameW);
    return (*outMod != NULL) ? 1 : 0;
}
static DWORD WIN32_ABI w32_GetModuleFileNameW(W32_HMODULE hMod, W32_WCHAR* bufW, DWORD nSize)
{
    char tmp[256];
    DWORD len = w32_GetModuleFileNameA(hMod, tmp, sizeof(tmp));
    if (bufW && nSize > 0) Win32_AsciiToWide(tmp, bufW, (int)nSize);
    return len;
}
static W32_HMODULE WIN32_ABI w32_LoadLibraryExA(const char* lib, W32_HANDLE h, DWORD fl)
{ (void)h;(void)fl; return w32_LoadLibraryA(lib); }
static W32_HMODULE WIN32_ABI w32_LoadLibraryExW(const W32_WCHAR* libW, W32_HANDLE h, DWORD fl)
{ (void)h;(void)fl; return w32_LoadLibraryW(libW); }
static void WIN32_ABI w32_FreeLibraryAndExitThread(W32_HMODULE hMod, DWORD code)
{ (void)hMod; w32_ExitThread(code); }
static W32_BOOL WIN32_ABI w32_SwitchToThread(void) { Schedule(); return 1; }
static DWORD WIN32_ABI w32_WaitForSingleObjectEx(W32_HANDLE h, DWORD ms, W32_BOOL alert)
{ (void)alert; return w32_WaitForSingleObject(h, ms); }

static QWORD WIN32_ABI w32_VirtualQuery(const void* addr, W32_MEM_BASIC_INFO* mbi, QWORD len)
{
    if (!mbi || len < sizeof(W32_MEM_BASIC_INFO)) return 0;
    MemSet(mbi, 0, sizeof(W32_MEM_BASIC_INFO));
    mbi->BaseAddress = (void*)((QWORD)addr & ~0xFFFULL);
    mbi->AllocationBase = mbi->BaseAddress;
    mbi->AllocationProtect = 0x40;
    mbi->RegionSize = 16ULL * 1024ULL * 1024ULL;
    mbi->State = 0x1000;
    mbi->Protect = 0x40;
    mbi->Type = 0x20000;
    return sizeof(W32_MEM_BASIC_INFO);
}
static void* WIN32_ABI w32_MapViewOfFileEx(W32_HANDLE hMap, DWORD acc, DWORD hi, DWORD lo, QWORD bytes, void* base)
{
    if (base != NULL) return base;
    return w32_MapViewOfFile(hMap, acc, hi, lo, bytes);
}

static void* WIN32_ABI w32_SetUnhandledExceptionFilter(void* fn) { (void)fn; return NULL; }
static long WIN32_ABI w32_UnhandledExceptionFilter(void* ep) { (void)ep; return 0; }
static void WIN32_ABI w32_RaiseException(DWORD code, DWORD flags, DWORD nArgs, const QWORD* args)
{ (void)code;(void)flags;(void)nArgs;(void)args; }
static void WIN32_ABI w32_DebugBreak(void) {}
static DWORD WIN32_ABI w32_SetErrorMode(DWORD m) { (void)m; return 0; }
static void* WIN32_ABI w32_AddVectoredExceptionHandler(DWORD first, void* h) { (void)first;(void)h; return (void*)1ULL; }
static DWORD WIN32_ABI w32_RemoveVectoredExceptionHandler(void* h) { (void)h; return 1; }
static W32_BOOL WIN32_ABI w32_RtlAddFunctionTable(void* ft, DWORD cnt, QWORD base) { (void)ft;(void)cnt;(void)base; return 1; }
static W32_BOOL WIN32_ABI w32_RtlDeleteFunctionTable(void* ft) { (void)ft; return 1; }
static void WIN32_ABI w32_RtlCaptureContext(void* ctx) { if (ctx) MemSet(ctx, 0, 1232); }
static void* WIN32_ABI w32_RtlPcToFileHeader(void* pc, void** base) { (void)pc; if (base) *base = NULL; return NULL; }
static void* WIN32_ABI w32_RtlLookupFunctionEntry(QWORD pc, QWORD* base, void* hist) { (void)pc;(void)hist; if (base) *base = 0; return NULL; }
static void* WIN32_ABI w32_RtlVirtualUnwind(DWORD t, QWORD b, QWORD pc, void* rf, void* ctx, void** hd, QWORD* ed, void* kp)
{ (void)t;(void)b;(void)pc;(void)rf;(void)ctx;(void)ed;(void)kp; if (hd) *hd = NULL; return NULL; }
static void WIN32_ABI w32_RtlUnwind(void* tf, void* ti, void* er, void* rv) { (void)tf;(void)ti;(void)er;(void)rv; }
static void WIN32_ABI w32_RtlUnwindEx(void* tf, void* ti, void* er, void* rv, void* ctx, void* hist)
{ (void)tf;(void)ti;(void)er;(void)rv;(void)ctx;(void)hist; }
static WORD WIN32_ABI w32_RtlCaptureStackBackTrace(DWORD skip, DWORD frames, void** bt, DWORD* hash)
{ (void)skip;(void)frames;(void)bt; if (hash) *hash = 0; return 0; }

static DWORD WIN32_ABI w32_GetFileType(W32_HANDLE h)
{
    if (h == (W32_HANDLE)1 || h == (W32_HANDLE)2 || h == (W32_HANDLE)3) return 2; // FILE_TYPE_CHAR
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    int idx = file_to_idx(h);
    if (p && idx >= 0 && p->files[idx].used) return 1; // FILE_TYPE_DISK
    return 0;
}
static W32_BOOL WIN32_ABI w32_GetFileAttributesExW(const W32_WCHAR* pathW, int infoLevel, void* lpInfo)
{
    (void)infoLevel;
    if (!pathW || !lpInfo) return 0;
    char norm[256], path[256];
    Win32_WideToAscii(pathW, path, sizeof(path));
    Win32_NormalizePath(path, norm, sizeof(norm));
    W32_FILE_ATTRIBUTE_DATA* d = (W32_FILE_ATTRIBUTE_DATA*)lpInfo;
    MemSet(d, 0, sizeof(W32_FILE_ATTRIBUTE_DATA));
    if (VFS_IsDirectory(norm))
    {
        d->dwFileAttributes = W32_FILE_ATTRIBUTE_DIRECTORY;
        return 1;
    }
    QWORD sz = VFS_GetFileSize(norm);
    BYTE probe = 0; QWORD got = 0;
    if (sz == 0 && !VFS_ReadFileAt(norm, 0, &probe, 1, &got))
        return 0;
    d->dwFileAttributes = W32_FILE_ATTRIBUTE_NORMAL;
    d->nFileSizeLow = (DWORD)(sz & 0xFFFFFFFFULL);
    d->nFileSizeHigh = (DWORD)(sz >> 32);
    return 1;
}
static W32_HANDLE WIN32_ABI w32_FindFirstFileExW(const W32_WCHAR* patW, int infoLevel, void* lpData,
                                                 int searchOp, void* filter, DWORD flags)
{ (void)infoLevel;(void)searchOp;(void)filter;(void)flags; return w32_FindFirstFileW(patW, (W32_FIND_DATAW*)lpData); }
static DWORD WIN32_ABI w32_GetTempPathW(DWORD nLen, W32_WCHAR* bufW)
{ if (bufW && nLen > 0) Win32_AsciiToWide("C:/", bufW, (int)nLen); return 3; }
static DWORD WIN32_ABI w32_GetFullPathNameW(const W32_WCHAR* fnW, DWORD nLen, W32_WCHAR* bufW, W32_WCHAR** filePart)
{
    if (filePart) *filePart = NULL;
    if (!fnW) return 0;
    char tmp[512], norm[512];
    Win32_WideToAscii(fnW, tmp, sizeof(tmp));
    Win32_NormalizePath(tmp, norm, sizeof(norm));
    int len = (int)strlen(norm);
    if (bufW && nLen > 0) Win32_AsciiToWide(norm, bufW, (int)nLen);
    return (DWORD)len;
}
static DWORD WIN32_ABI w32_GetLongPathNameW(const W32_WCHAR* sW, W32_WCHAR* dW, DWORD nLen)
{
    int len = w32_lstrlenW(sW);
    if (dW && nLen > 0)
    {
        int i;
        for (i = 0; i < (int)nLen - 1 && i < len; i++) dW[i] = sW[i];
        dW[i] = 0;
    }
    return (DWORD)len;
}
static W32_BOOL WIN32_ABI w32_MoveFileExW(const W32_WCHAR* sW, const W32_WCHAR* dW, DWORD fl)
{ (void)fl; return w32_MoveFileW(sW, dW); }
static W32_BOOL WIN32_ABI w32_SetFileAttributesW(const W32_WCHAR* pW, DWORD a) { (void)pW;(void)a; return 1; }
static W32_BOOL WIN32_ABI w32_GetFileTime(W32_HANDLE h, W32_FILETIME* c, W32_FILETIME* a, W32_FILETIME* w)
{
    (void)h;
    if (c) { c->dwLowDateTime = 0; c->dwHighDateTime = 0x01DB0000; }
    if (a) { a->dwLowDateTime = 0; a->dwHighDateTime = 0x01DB0000; }
    if (w) { w->dwLowDateTime = 0; w->dwHighDateTime = 0x01DB0000; }
    return 1;
}
static W32_BOOL WIN32_ABI w32_SystemTimeToFileTime(const W32_SYSTEMTIME* st, W32_FILETIME* ft)
{ (void)st; if (ft) { ft->dwLowDateTime = 0; ft->dwHighDateTime = 0x01DB0000; } return 1; }
static W32_BOOL WIN32_ABI w32_GetFileInformationByHandle(W32_HANDLE h, void* info)
{
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    int idx = file_to_idx(h);
    if (!p || idx < 0 || !p->files[idx].used || !info) return 0;
    DWORD* dw = (DWORD*)info;
    MemSet(info, 0, 52);
    dw[0] = W32_FILE_ATTRIBUTE_NORMAL;
    dw[8] = (DWORD)(p->files[idx].size >> 32);
    dw[9] = (DWORD)(p->files[idx].size & 0xFFFFFFFFULL);
    dw[10] = 1;
    return 1;
}
static W32_BOOL WIN32_ABI w32_GetFileInformationByHandleEx(W32_HANDLE h, int cls, void* buf, DWORD sz)
{ (void)h;(void)cls;(void)buf;(void)sz; return 0; }
static W32_BOOL WIN32_ABI w32_SetFileInformationByHandle(W32_HANDLE h, int cls, void* buf, DWORD sz)
{ (void)h;(void)cls;(void)buf;(void)sz; return 1; }
static W32_HANDLE WIN32_ABI w32_CreateFile2(const W32_WCHAR* nameW, DWORD acc, DWORD sh, DWORD disp, void* ext)
{ (void)ext; return w32_CreateFileW(nameW, acc, sh, NULL, disp, 0, NULL); }
static int WIN32_ABI w32_CopyFile2(const W32_WCHAR* sW, const W32_WCHAR* dW, void* ext)
{ (void)ext; return w32_CopyFileW(sW, dW, 0) ? 0 : -2147467259; }
static DWORD WIN32_ABI w32_GetLogicalDriveStringsW(DWORD nLen, W32_WCHAR* bufW)
{
    DWORD mask = w32_GetLogicalDrives();
    int pos = 0;
    for (int i = 0; i < 26; i++)
    {
        if (mask & (1U << i))
        {
            if (bufW && (DWORD)(pos + 4) < nLen)
            {
                bufW[pos] = (W32_WCHAR)('A' + i);
                bufW[pos + 1] = ':'; bufW[pos + 2] = '\\'; bufW[pos + 3] = 0;
            }
            pos += 4;
        }
    }
    if (bufW && (DWORD)pos < nLen) bufW[pos] = 0;
    return (DWORD)pos;
}
static W32_BOOL WIN32_ABI w32_GetDiskFreeSpaceExW(const W32_WCHAR* rootW, QWORD* avail, QWORD* tot, QWORD* freeB)
{
    char root[VFS_MAX_PATH];
    root[0] = 0;
    if (rootW) Win32_WideToAscii(rootW, root, sizeof(root));
    return w32_GetDiskFreeSpaceExA(root, avail, tot, freeB);
}

static W32_BOOL WIN32_ABI w32_IsValidCodePage(W32_UINT cp) { (void)cp; return 1; }
static W32_UINT WIN32_ABI w32_GetACP(void) { return 65001; }
static W32_UINT WIN32_ABI w32_GetOEMCP(void) { return 437; }
static W32_BOOL WIN32_ABI w32_AreFileApisANSI(void) { return 1; }
static W32_BOOL WIN32_ABI w32_GetCPInfo(W32_UINT cp, BYTE* cpInfo)
{
    (void)cp;
    if (!cpInfo) return 0;
    MemSet(cpInfo, 0, 20);
    *(DWORD*)cpInfo = 4; // MaxCharSize
    cpInfo[4] = '?';
    return 1;
}
static int WIN32_ABI w32_CompareStringW(DWORD loc, DWORD fl, const W32_WCHAR* s1, int n1, const W32_WCHAR* s2, int n2)
{
    (void)loc;(void)fl;
    if (!s1 || !s2) return 2;
    int l1 = (n1 < 0) ? w32_lstrlenW(s1) : n1;
    int l2 = (n2 < 0) ? w32_lstrlenW(s2) : n2;
    int m = (l1 < l2) ? l1 : l2;
    for (int i = 0; i < m; i++)
    {
        W32_WCHAR a = s1[i], b = s2[i];
        if (fl & 1) { if (a >= 'A' && a <= 'Z') a += 32; if (b >= 'A' && b <= 'Z') b += 32; }
        if (a < b) return 1;
        if (a > b) return 3;
    }
    if (l1 < l2) return 1;
    if (l1 > l2) return 3;
    return 2;
}
static int WIN32_ABI w32_CompareStringEx(const W32_WCHAR* loc, DWORD fl, const W32_WCHAR* s1, int n1,
                                         const W32_WCHAR* s2, int n2, void* vi, void* res, QWORD p)
{ (void)loc;(void)vi;(void)res;(void)p; return w32_CompareStringW(0, fl, s1, n1, s2, n2); }
static int WIN32_ABI w32_LCMapStringW(DWORD loc, DWORD fl, const W32_WCHAR* src, int cchSrc, W32_WCHAR* dst, int cchDst)
{
    (void)loc;
    if (!src) return 0;
    int len = (cchSrc < 0) ? (w32_lstrlenW(src) + 1) : cchSrc;
    if (!dst || cchDst == 0) return len;
    int n = (len < cchDst) ? len : cchDst;
    for (int i = 0; i < n; i++)
    {
        W32_WCHAR c = src[i];
        if ((fl & 0x100) && c >= 'A' && c <= 'Z') c += 32;
        else if ((fl & 0x200) && c >= 'a' && c <= 'z') c -= 32;
        dst[i] = c;
    }
    return n;
}
static int WIN32_ABI w32_LCMapStringEx(const W32_WCHAR* loc, DWORD fl, const W32_WCHAR* s, int cs,
                                       W32_WCHAR* d, int cd, void* vi, void* res, QWORD p)
{ (void)loc;(void)vi;(void)res;(void)p; return w32_LCMapStringW(0, fl, s, cs, d, cd); }
static W32_BOOL WIN32_ABI w32_GetStringTypeW(DWORD infoType, const W32_WCHAR* src, int cch, WORD* charType)
{
    (void)infoType;
    if (!src || !charType) return 0;
    int len = (cch < 0) ? (w32_lstrlenW(src) + 1) : cch;
    for (int i = 0; i < len; i++)
    {
        W32_WCHAR c = src[i]; WORD t = 0;
        if (c >= 'A' && c <= 'Z') t = 0x0001 | 0x0100;
        else if (c >= 'a' && c <= 'z') t = 0x0002 | 0x0100;
        else if (c >= '0' && c <= '9') t = 0x0004 | 0x0080;
        else if (c == ' ' || c == '\t' || c == '\r' || c == '\n') t = 0x0008;
        else if (c < 0x20) t = 0x0020;
        else t = 0x0010;
        charType[i] = t;
    }
    return 1;
}
static int WIN32_ABI w32_GetLocaleInfoW(DWORD loc, DWORD lct, W32_WCHAR* buf, int cch)
{ (void)loc;(void)lct; if (buf && cch > 0) buf[0] = 0; return 1; }
static int WIN32_ABI w32_GetLocaleInfoEx(const W32_WCHAR* loc, DWORD lct, W32_WCHAR* buf, int cch)
{ (void)loc;(void)lct; if (buf && cch > 0) buf[0] = 0; return 1; }
static W32_BOOL WIN32_ABI w32_IsValidLocale(DWORD loc, DWORD fl) { (void)loc;(void)fl; return 1; }
static DWORD WIN32_ABI w32_GetUserDefaultLCID(void) { return 0x0409; }
static W32_BOOL WIN32_ABI w32_EnumSystemLocalesW(void* cb, DWORD fl) { (void)cb;(void)fl; return 1; }
static int WIN32_ABI w32_GetDateFormatW(DWORD a, DWORD b, const void* c, const void* d, W32_WCHAR* buf, int n)
{ (void)a;(void)b;(void)c;(void)d; if (buf && n > 0) Win32_AsciiToWide("2026-12-22", buf, n); return 11; }
static int WIN32_ABI w32_GetTimeFormatW(DWORD a, DWORD b, const void* c, const void* d, W32_WCHAR* buf, int n)
{ (void)a;(void)b;(void)c;(void)d; if (buf && n > 0) Win32_AsciiToWide("12:00:00", buf, n); return 9; }
static DWORD WIN32_ABI w32_GetTimeZoneInformation(void* tzi) { if (tzi) MemSet(tzi, 0, 172); return 0; }
static W32_WCHAR* WIN32_ABI w32_GetEnvironmentStringsW(void)
{
    W32_WCHAR* env = (W32_WCHAR*)AllocateMemory(64);
    if (env) { MemSet(env, 0, 64); }
    return env;
}
static W32_BOOL WIN32_ABI w32_FreeEnvironmentStringsW(W32_WCHAR* env) { if (env) FreeMemory(env); return 1; }
static W32_BOOL WIN32_ABI w32_SetEnvironmentVariableW(const W32_WCHAR* n, const W32_WCHAR* v) { (void)n;(void)v; return 1; }
static W32_BOOL WIN32_ABI w32_SetStdHandle(DWORD id, W32_HANDLE h) { (void)id;(void)h; return 1; }
static W32_UINT WIN32_ABI w32_GetConsoleOutputCP(void) { return 65001; }
static W32_BOOL WIN32_ABI w32_GetConsoleMode(W32_HANDLE h, DWORD* m) { (void)h; if (m) *m = 7; return 1; }
static W32_BOOL WIN32_ABI w32_GetConsoleScreenBufferInfo(W32_HANDLE h, void* info)
{
    (void)h;
    if (!info) return 0;
    BYTE* b = (BYTE*)info;
    MemSet(b, 0, 22);
    *(WORD*)(b + 0) = 80; *(WORD*)(b + 2) = 25;
    *(WORD*)(b + 12) = 79; *(WORD*)(b + 14) = 24;
    *(WORD*)(b + 18) = 80; *(WORD*)(b + 20) = 25;
    return 1;
}
static W32_BOOL WIN32_ABI w32_GetProcessAffinityMask(W32_HANDLE h, QWORD* lpProcMask, QWORD* lpSysMask)
{
    (void)h;
    int online = GetOnlineProcessorCount();
    if (online < 1) online = 1;
    if (online > 63) online = 63;
    QWORD mask = (1ULL << online) - 1ULL;
    if (lpProcMask) *lpProcMask = mask;
    if (lpSysMask) *lpSysMask = mask;
    return 1;
}
static W32_UINT WIN32_ABI w32_GetSystemDirectoryW(W32_WCHAR* buf, W32_UINT uSize)
{
    const char* sysDir = "C:\\Windows\\System32";
    int len = (int)strlen(sysDir);
    if (buf && uSize > 0) Win32_AsciiToWide(sysDir, buf, (int)uSize);
    return (W32_UINT)len;
}
static W32_BOOL WIN32_ABI w32_ReadConsoleW(W32_HANDLE h, void* buf, DWORD n, DWORD* rd, void* ov)
{ (void)h;(void)buf;(void)n;(void)ov; if (rd) *rd = 0; return 1; }
static W32_BOOL WIN32_ABI w32_FreeConsole(void) { return 1; }
static W32_BOOL WIN32_ABI w32_SetConsoleTextAttribute(W32_HANDLE h, WORD a) { (void)h;(void)a; return 1; }
static QWORD WIN32_ABI w32_HeapSize(W32_HANDLE h, DWORD f, const void* m)
{ (void)h;(void)f; return m ? GetAllocatedBlockSize((void*)m) : 0; }
static W32_BOOL WIN32_ABI w32_HeapQueryInformation(W32_HANDLE h, int c, void* info, QWORD len, QWORD* outLen)
{ (void)h;(void)c;(void)info;(void)len; if (outLen) *outLen = 0; return 1; }
static W32_BOOL WIN32_ABI w32_DuplicateHandle(W32_HANDLE sp, W32_HANDLE sh, W32_HANDLE tp, W32_HANDLE* th,
                                              DWORD acc, W32_BOOL inh, DWORD opt)
{ (void)sp;(void)tp;(void)acc;(void)inh;(void)opt; if (th) *th = sh; return 1; }
static W32_BOOL WIN32_ABI w32_CreatePipe(W32_HANDLE* rd, W32_HANDLE* wr, void* sa, DWORD sz)
{ (void)sa;(void)sz; if (rd) *rd = (W32_HANDLE)1; if (wr) *wr = (W32_HANDLE)2; return 1; }
static W32_HANDLE WIN32_ABI w32_OpenThread(DWORD acc, W32_BOOL inh, DWORD tid)
{
    (void)acc;(void)inh;
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    if (!p) return NULL;
    for (int i = 0; i < WIN32_MAX_THREADS; i++)
        if (p->threads[i].used && (DWORD)(p->threads[i].qwTaskID & 0xFFFFFFFFULL) == tid)
            return (W32_HANDLE)(H_THREAD_BASE + (QWORD)i);
    return NULL;
}
static W32_BOOL WIN32_ABI w32_GetThreadContext(W32_HANDLE h, void* ctx) { (void)h; if (ctx) MemSet(ctx, 0, 1232); return 1; }
static W32_HANDLE WIN32_ABI w32_CreateWaitableTimerExW(void* sa, const W32_WCHAR* nm, DWORD fl, DWORD acc)
{ (void)sa;(void)nm;(void)fl;(void)acc; return w32_CreateEventA(NULL, 0, 1, NULL); }
static W32_BOOL WIN32_ABI w32_SetWaitableTimer(W32_HANDLE h, const long long* due, long per, void* comp, void* arg, W32_BOOL res)
{ (void)due;(void)per;(void)comp;(void)arg;(void)res; return w32_SetEvent(h); }
static W32_BOOL WIN32_ABI w32_GetLogicalProcessorInformation(void* buf, DWORD* retLen)
{ (void)buf; if (retLen) *retLen = 0; return 0; }
static QWORD WIN32_ABI w32_VerSetConditionMask(QWORD mask, DWORD typeMask, BYTE cond) { (void)typeMask;(void)cond; return mask; }
static W32_BOOL WIN32_ABI w32_VerifyVersionInfoW(void* vi, DWORD typeMask, QWORD condMask) { (void)vi;(void)typeMask;(void)condMask; return 1; }
static void WIN32_ABI w32_OutputDebugStringW(const W32_WCHAR* sW)
{ char tmp[256]; if (sW) { Win32_WideToAscii(sW, tmp, sizeof(tmp)); w32_OutputDebugStringA(tmp); } }
static DWORD WIN32_ABI w32_FormatMessageA(DWORD fl, const void* src, DWORD id, DWORD lang, char* buf, DWORD sz, void* args)
{ (void)fl;(void)src;(void)lang;(void)args; if (buf && sz > 0) SPrintf(buf, "Err %u", id); return buf ? (DWORD)strlen(buf) : 0; }
static DWORD WIN32_ABI w32_FormatMessageW(DWORD fl, const void* src, DWORD id, DWORD lang, W32_WCHAR* buf, DWORD sz, void* args)
{ char tmp[64]; DWORD n = w32_FormatMessageA(fl, src, id, lang, tmp, sizeof(tmp), args); if (buf && sz > 0) Win32_AsciiToWide(tmp, buf, (int)sz); return n; }

// Winsock2 extras & ADVAPI32 / VERSION / dbghelp / NETAPI32 / ole32 / SHELL32
static int WIN32_ABI w32_inet_pton(int af, const char* src, void* dst)
{ (void)af; return parse_ipv4_dotted(src, (DWORD*)dst) ? 1 : 0; }
static const char* WIN32_ABI w32_inet_ntop(int af, const void* src, char* dst, QWORD cnt)
{
    (void)af;
    if (!src || !dst || cnt < 16) return NULL;
    const BYTE* b = (const BYTE*)src;
    SPrintf(dst, "%u.%u.%u.%u", (DWORD)b[0], (DWORD)b[1], (DWORD)b[2], (DWORD)b[3]);
    return dst;
}
static int WIN32_ABI w32_WSAAddressToStringW(void* sa, DWORD slen, void* pi, W32_WCHAR* str, DWORD* strLen)
{ (void)sa;(void)slen;(void)pi; if (str && strLen && *strLen > 8) { Win32_AsciiToWide("0.0.0.0", str, (int)*strLen); *strLen = 8; return 0; } return -1; }
typedef struct { QWORD fd; short events, revents; } W32_POLLFD;
static int WIN32_ABI w32_WSAPoll(W32_POLLFD* fds, W32_UINT nfds, int timeout)
{
    QWORD start = GetTickCount();
    if (!fds) return -1;
    while (1)
    {
        int hits = 0;
        for (W32_UINT i = 0; i < nfds; i++)
        {
            int r = (int)fds[i].fd < 0 ? 0 : sock_ready((int)fds[i].fd);
            fds[i].revents = 0;
            if (r < 0) continue;                                        // TCP(IPv4)가 아닌 소켓은 알 수 없다
            if (r & 1) fds[i].revents |= fds[i].events & 0x0300;        // POLLRDNORM | POLLRDBAND
            if (r & 2) fds[i].revents |= 0x0002;                        // POLLHUP
            if (r & 4) fds[i].revents |= fds[i].events & 0x0010;        // POLLWRNORM
            if (fds[i].revents) hits++;
        }
        if (hits || timeout == 0 || (timeout > 0 && GetTickCount() - start >= (QWORD)timeout)) return hits;
        Sleep(1);
    }
}
static int WIN32_ABI w32_WSAIoctl(int s, DWORD code, void* inB, DWORD inL, void* outB, DWORD outL, DWORD* retB, void* ov, void* cr)
{ (void)s;(void)code;(void)inB;(void)inL;(void)outB;(void)outL;(void)ov;(void)cr; if (retB) *retB = 0; return 0; }
static int WIN32_ABI w32_WSARecvFrom(int s, void* bufs, DWORD cnt, DWORD* recvd, DWORD* fl, void* from, int* flen, void* ov, void* cr)
{ (void)bufs;(void)cnt;(void)fl;(void)ov;(void)cr; (void)s;(void)from;(void)flen; if (recvd) *recvd = 0; return -1; }
static int WIN32_ABI w32_WSASendTo(int s, void* bufs, DWORD cnt, DWORD* sent, DWORD fl, const void* to, int tlen, void* ov, void* cr)
{ (void)bufs;(void)cnt;(void)fl;(void)to;(void)tlen;(void)ov;(void)cr;(void)s; if (sent) *sent = 0; return -1; }
static int WIN32_ABI w32_WSAFDIsSet(int fd, void* set)
{
    if (!set) return 0;
    DWORD* p = (DWORD*)set;
    DWORD n = p[0];
    if (n > 64) n = 64;
    for (DWORD i = 0; i < n; i++) if ((int)p[1 + i] == fd) return 1;
    return 0;
}

static DWORD gs_w32CryptoSeed = 0x9E3779B9U;
static W32_BOOL WIN32_ABI w32_CryptAcquireContextW(void* h, const void* c, const void* p, DWORD t, DWORD fl)
{ (void)c;(void)p;(void)t;(void)fl; if (h) *(QWORD*)h = 0xA501ULL; return 1; }
static W32_BOOL WIN32_ABI w32_CryptGenRandom(QWORD h, DWORD len, BYTE* pb)
{
    (void)h;
    if (!pb) return 0;
    gs_w32CryptoSeed ^= (DWORD)GetTickCount();
    for (DWORD i = 0; i < len; i++)
    {
        gs_w32CryptoSeed = gs_w32CryptoSeed * 1664525U + 1013904223U;
        pb[i] = (BYTE)(gs_w32CryptoSeed >> 24);
    }
    return 1;
}
static W32_BOOL WIN32_ABI w32_CryptReleaseContext(QWORD h, DWORD fl) { (void)h;(void)fl; return 1; }
static DWORD WIN32_ABI w32_BCryptOpenAlgorithmProvider(QWORD* phAlg, const W32_WCHAR* algId, const W32_WCHAR* impl, DWORD fl)
{
    (void)algId; (void)impl; (void)fl;
    if (phAlg) *phAlg = 0xBC01ULL;
    return 0;
}
static DWORD WIN32_ABI w32_BCryptCloseAlgorithmProvider(QWORD hAlg, DWORD fl)
{
    (void)hAlg; (void)fl;
    return 0;
}
static DWORD WIN32_ABI w32_BCryptGenRandom(QWORD hAlg, BYTE* pbBuf, DWORD cbBuf, DWORD fl)
{
    (void)hAlg; (void)fl;
    return w32_CryptGenRandom(0, cbBuf, pbBuf) ? 0 : 0xC0000001U;
}
static DWORD WIN32_ABI w32_GetSecurityInfo(W32_HANDLE h, int t, DWORD si, void* a, void* b, void* c, void* d, void* e)
{ (void)h;(void)t;(void)si;(void)a;(void)b;(void)c;(void)d;(void)e; return 0; }
static DWORD WIN32_ABI w32_GetFileVersionInfoSizeA(const char* f, DWORD* h) { (void)f; if (h) *h = 0; return 0; }
static W32_BOOL WIN32_ABI w32_GetFileVersionInfoW(const W32_WCHAR* f, DWORD h, DWORD l, void* d) { (void)f;(void)h;(void)l;(void)d; return 0; }
static W32_BOOL WIN32_ABI w32_VerQueryValueW(const void* b, const W32_WCHAR* s, void** val, W32_UINT* len)
{ (void)b;(void)s;(void)val; if (len) *len = 0; return 0; }
static W32_BOOL WIN32_ABI w32_SymInitialize(W32_HANDLE h, const char* sp, W32_BOOL inv) { (void)h;(void)sp;(void)inv; return 0; }
static DWORD WIN32_ABI w32_SymSetOptions(DWORD opt) { (void)opt; return 0; }
static W32_BOOL WIN32_ABI w32_SymFromAddr(W32_HANDLE h, QWORD addr, QWORD* disp, void* sym)
{ (void)h;(void)addr;(void)sym; if (disp) *disp = 0; return 0; }
static W32_BOOL WIN32_ABI w32_SymGetLineFromAddr64(W32_HANDLE h, QWORD addr, DWORD* disp, void* line)
{ (void)h;(void)addr;(void)line; if (disp) *disp = 0; return 0; }
static DWORD WIN32_ABI w32_NetShareEnum(void* a, DWORD b, void** c, DWORD d, DWORD* e, DWORD* f, DWORD* g)
{ (void)a;(void)b;(void)d;(void)g; if (c) *c = NULL; if (e) *e = 0; if (f) *f = 0; return 5; }
static DWORD WIN32_ABI w32_NetApiBufferFree(void* b) { (void)b; return 0; }
static int WIN32_ABI w32_CoInitializeEx(void* res, DWORD fl) { (void)res;(void)fl; return 0; }
static void WIN32_ABI w32_CoUninitialize(void) {}
static void WIN32_ABI w32_CoTaskMemFree(void* p) { if (p) FreeMemory(p); }
static int WIN32_ABI w32_SHGetKnownFolderItem(const void* rfid, DWORD fl, W32_HANDLE tok, const void* riid, void** ppv)
{ (void)rfid;(void)fl;(void)tok;(void)riid; if (ppv) *ppv = NULL; return -2147467259; }
static W32_HINSTANCE WIN32_ABI w32_ShellExecuteW(W32_HWND hw, const W32_WCHAR* op, const W32_WCHAR* f,
                                                 const W32_WCHAR* p, const W32_WCHAR* d, int show)
{ (void)hw;(void)op;(void)f;(void)p;(void)d;(void)show; return (W32_HINSTANCE)32; }

// ============================================================================
// Master Import Resolution Table
// ============================================================================
typedef struct { const char* name; void* func; } WIN32_EXPORT_ENTRY;

static W32_BOOL WIN32_ABI w32_JgModule(DWORD index, void** base, DWORD* size, char* name, DWORD cap);
static void* WIN32_ABI w32_JgProc(const char* name);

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
    { "SetFilePointerEx",          (void*)w32_SetFilePointerEx },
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
    { "JG_EnumHardwareDevicesEx",  (void*)w32_JG_EnumHardwareDevicesEx },
    { "JG_InstallDriver",          (void*)w32_JG_InstallDriver },
    { "JG_RescanDrivers",          (void*)w32_JG_RescanDrivers },
    { "JG_GetDisplayInfo",         (void*)w32_JG_GetDisplayInfo },
    { "JG_SetDisplayResolution",   (void*)w32_JG_SetDisplayResolution },
    { "JG_GetVolumes",             (void*)w32_JG_GetVolumes },
    { "JG_ListDir",                (void*)w32_JG_ListDir },
    { "JG_FileOp",                 (void*)w32_JG_FileOp },
    { "JG_LaunchFile",             (void*)w32_JG_LaunchFile },
    { "JG_SmbConnect",             (void*)w32_JG_SmbConnect },
    { "JG_SmbDisconnect",          (void*)w32_JG_SmbDisconnect },
    { "JG_SmbShares",              (void*)w32_JG_SmbShares },
    { "JG_SmbDrives",              (void*)w32_JG_SmbDrives },
    { "JG_SmbError",               (void*)w32_JG_SmbError },
    { "JG_WriteNewFile",          (void*)w32_JG_WriteNewFile },
    { "JG_ReserveFile",           (void*)w32_JG_ReserveFile },
    { "JG_OpenUpdate",            (void*)w32_JG_OpenUpdate },
    { "JG_CreateNewDirectory",    (void*)w32_JG_CreateNewDirectory },
    { "JG_UsbEnumDevices",         (void*)w32_JG_UsbEnumDevices },
    { "JG_UsbGetEndpoints",        (void*)w32_JG_UsbGetEndpoints },
    { "JG_UsbControlTransfer",     (void*)w32_JG_UsbControlTransfer },
    { "JG_UsbBulkTransfer",        (void*)w32_JG_UsbBulkTransfer },
    { "JG_WlanGetInfo",            (void*)w32_JG_WlanGetInfo },
    { "JG_WlanControl",            (void*)w32_JG_WlanControl },
    { "JG_WlanSend",               (void*)w32_JG_WlanSend },
    { "JG_WlanReceive",            (void*)w32_JG_WlanReceive },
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
    { "JG_WriteDebugLog",          (void*)w32_JG_WriteDebugLog },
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
    { "InitializeSListHead",       (void*)w32_InitializeSListHead },
    { "EncodePointer",             (void*)w32_EncodePointer },
    { "DecodePointer",             (void*)w32_DecodePointer },
    { "FlsAlloc",                  (void*)w32_FlsAlloc },
    { "FlsGetValue",               (void*)w32_FlsGetValue },
    { "FlsSetValue",               (void*)w32_FlsSetValue },
    { "FlsFree",                   (void*)w32_FlsFree },
    { "InitializeSRWLock",         (void*)w32_InitializeSRWLock },
    { "AcquireSRWLockExclusive",   (void*)w32_AcquireSRWLockExclusive },
    { "TryAcquireSRWLockExclusive",(void*)w32_TryAcquireSRWLockExclusive },
    { "ReleaseSRWLockExclusive",   (void*)w32_ReleaseSRWLockExclusive },
    { "AcquireSRWLockShared",      (void*)w32_AcquireSRWLockShared },
    { "ReleaseSRWLockShared",      (void*)w32_ReleaseSRWLockShared },
    { "InitializeConditionVariable",(void*)w32_InitializeConditionVariable },
    { "WakeConditionVariable",     (void*)w32_WakeConditionVariable },
    { "WakeAllConditionVariable",  (void*)w32_WakeAllConditionVariable },
    { "SleepConditionVariableSRW", (void*)w32_SleepConditionVariableSRW },
    { "InitOnceBeginInitialize",   (void*)w32_InitOnceBeginInitialize },
    { "InitOnceComplete",          (void*)w32_InitOnceComplete },
    { "IsProcessorFeaturePresent", (void*)w32_IsProcessorFeaturePresent },
    { "GetStartupInfoW",           (void*)w32_GetStartupInfoW },
    { "GetCurrentProcess",         (void*)w32_GetCurrentProcess },
    { "GetCurrentThread",          (void*)w32_GetCurrentThread },
    { "TerminateProcess",          (void*)w32_TerminateProcess },
    { "GetExitCodeProcess",        (void*)w32_GetExitCodeProcess },
    { "CreateProcessW",            (void*)w32_CreateProcessW },
    { "GetModuleHandleExW",        (void*)w32_GetModuleHandleExW },
    { "GetModuleFileNameW",        (void*)w32_GetModuleFileNameW },
    { "LoadLibraryExA",            (void*)w32_LoadLibraryExA },
    { "LoadLibraryExW",            (void*)w32_LoadLibraryExW },
    { "FreeLibraryAndExitThread",  (void*)w32_FreeLibraryAndExitThread },
    { "SwitchToThread",            (void*)w32_SwitchToThread },
    { "WaitForSingleObjectEx",     (void*)w32_WaitForSingleObjectEx },
    { "VirtualQuery",              (void*)w32_VirtualQuery },
    { "MapViewOfFileEx",           (void*)w32_MapViewOfFileEx },
    { "SetUnhandledExceptionFilter", (void*)w32_SetUnhandledExceptionFilter },
    { "UnhandledExceptionFilter",  (void*)w32_UnhandledExceptionFilter },
    { "RaiseException",            (void*)w32_RaiseException },
    { "DebugBreak",                (void*)w32_DebugBreak },
    { "SetErrorMode",              (void*)w32_SetErrorMode },
    { "AddVectoredExceptionHandler", (void*)w32_AddVectoredExceptionHandler },
    { "RemoveVectoredExceptionHandler", (void*)w32_RemoveVectoredExceptionHandler },
    { "RtlAddFunctionTable",       (void*)w32_RtlAddFunctionTable },
    { "RtlDeleteFunctionTable",    (void*)w32_RtlDeleteFunctionTable },
    { "RtlCaptureContext",         (void*)w32_RtlCaptureContext },
    { "RtlPcToFileHeader",         (void*)w32_RtlPcToFileHeader },
    { "RtlLookupFunctionEntry",    (void*)w32_RtlLookupFunctionEntry },
    { "RtlVirtualUnwind",          (void*)w32_RtlVirtualUnwind },
    { "RtlUnwind",                 (void*)w32_RtlUnwind },
    { "RtlUnwindEx",               (void*)w32_RtlUnwindEx },
    { "RtlCaptureStackBackTrace",  (void*)w32_RtlCaptureStackBackTrace },
    { "GetFileType",               (void*)w32_GetFileType },
    { "GetFileAttributesExW",      (void*)w32_GetFileAttributesExW },
    { "FindFirstFileExW",          (void*)w32_FindFirstFileExW },
    { "GetTempPathW",              (void*)w32_GetTempPathW },
    { "GetFullPathNameW",          (void*)w32_GetFullPathNameW },
    { "GetLongPathNameW",          (void*)w32_GetLongPathNameW },
    { "MoveFileExW",               (void*)w32_MoveFileExW },
    { "SetFileAttributesW",        (void*)w32_SetFileAttributesW },
    { "GetFileTime",               (void*)w32_GetFileTime },
    { "SystemTimeToFileTime",      (void*)w32_SystemTimeToFileTime },
    { "GetFileInformationByHandle",(void*)w32_GetFileInformationByHandle },
    { "GetFileInformationByHandleEx", (void*)w32_GetFileInformationByHandleEx },
    { "SetFileInformationByHandle",(void*)w32_SetFileInformationByHandle },
    { "CreateFile2",               (void*)w32_CreateFile2 },
    { "CopyFile2",                 (void*)w32_CopyFile2 },
    { "GetLogicalDriveStringsW",   (void*)w32_GetLogicalDriveStringsW },
    { "GetDiskFreeSpaceExA",       (void*)w32_GetDiskFreeSpaceExA },
    { "GetDiskFreeSpaceExW",       (void*)w32_GetDiskFreeSpaceExW },
    { "IsValidCodePage",           (void*)w32_IsValidCodePage },
    { "GetACP",                    (void*)w32_GetACP },
    { "GetOEMCP",                  (void*)w32_GetOEMCP },
    { "AreFileApisANSI",           (void*)w32_AreFileApisANSI },
    { "GetCPInfo",                 (void*)w32_GetCPInfo },
    { "CompareStringW",            (void*)w32_CompareStringW },
    { "CompareStringEx",           (void*)w32_CompareStringEx },
    { "LCMapStringW",              (void*)w32_LCMapStringW },
    { "LCMapStringEx",             (void*)w32_LCMapStringEx },
    { "GetStringTypeW",            (void*)w32_GetStringTypeW },
    { "GetLocaleInfoW",            (void*)w32_GetLocaleInfoW },
    { "GetLocaleInfoEx",           (void*)w32_GetLocaleInfoEx },
    { "IsValidLocale",             (void*)w32_IsValidLocale },
    { "GetUserDefaultLCID",        (void*)w32_GetUserDefaultLCID },
    { "EnumSystemLocalesW",        (void*)w32_EnumSystemLocalesW },
    { "GetDateFormatW",            (void*)w32_GetDateFormatW },
    { "GetTimeFormatW",            (void*)w32_GetTimeFormatW },
    { "GetTimeZoneInformation",    (void*)w32_GetTimeZoneInformation },
    { "GetEnvironmentStringsW",    (void*)w32_GetEnvironmentStringsW },
    { "FreeEnvironmentStringsW",   (void*)w32_FreeEnvironmentStringsW },
    { "SetEnvironmentVariableW",   (void*)w32_SetEnvironmentVariableW },
    { "SetStdHandle",              (void*)w32_SetStdHandle },
    { "GetConsoleOutputCP",        (void*)w32_GetConsoleOutputCP },
    { "GetConsoleMode",            (void*)w32_GetConsoleMode },
    { "GetConsoleScreenBufferInfo",(void*)w32_GetConsoleScreenBufferInfo },
    { "GetProcessAffinityMask",    (void*)w32_GetProcessAffinityMask },
    { "GetSystemDirectoryW",       (void*)w32_GetSystemDirectoryW },
    { "ReadConsoleW",              (void*)w32_ReadConsoleW },
    { "FreeConsole",               (void*)w32_FreeConsole },
    { "SetConsoleTextAttribute",   (void*)w32_SetConsoleTextAttribute },
    { "HeapSize",                  (void*)w32_HeapSize },
    { "HeapQueryInformation",      (void*)w32_HeapQueryInformation },
    { "DuplicateHandle",           (void*)w32_DuplicateHandle },
    { "CreatePipe",                (void*)w32_CreatePipe },
    { "OpenThread",                (void*)w32_OpenThread },
    { "GetThreadContext",          (void*)w32_GetThreadContext },
    { "CreateWaitableTimerExW",    (void*)w32_CreateWaitableTimerExW },
    { "SetWaitableTimer",          (void*)w32_SetWaitableTimer },
    { "GetLogicalProcessorInformation", (void*)w32_GetLogicalProcessorInformation },
    { "VerSetConditionMask",       (void*)w32_VerSetConditionMask },
    { "VerifyVersionInfoW",        (void*)w32_VerifyVersionInfoW },
    { "OutputDebugStringW",        (void*)w32_OutputDebugStringW },
    { "FormatMessageA",            (void*)w32_FormatMessageA },
    { "FormatMessageW",            (void*)w32_FormatMessageW },
    { "inet_pton",                 (void*)w32_inet_pton },
    { "inet_ntop",                 (void*)w32_inet_ntop },
    { "WSAAddressToStringW",       (void*)w32_WSAAddressToStringW },
    { "WSAPoll",                   (void*)w32_WSAPoll },
    { "WSAIoctl",                  (void*)w32_WSAIoctl },
    { "WSARecvFrom",               (void*)w32_WSARecvFrom },
    { "WSASendTo",                 (void*)w32_WSASendTo },
    { "__WSAFDIsSet",              (void*)w32_WSAFDIsSet },
    { "CryptAcquireContextW",      (void*)w32_CryptAcquireContextW },
    { "CryptGenRandom",            (void*)w32_CryptGenRandom },
    { "CryptReleaseContext",       (void*)w32_CryptReleaseContext },
    { "BCryptOpenAlgorithmProvider",(void*)w32_BCryptOpenAlgorithmProvider },
    { "BCryptCloseAlgorithmProvider",(void*)w32_BCryptCloseAlgorithmProvider },
    { "BCryptGenRandom",           (void*)w32_BCryptGenRandom },
    { "GetSecurityInfo",           (void*)w32_GetSecurityInfo },
    { "GetFileVersionInfoSizeA",   (void*)w32_GetFileVersionInfoSizeA },
    { "GetFileVersionInfoW",       (void*)w32_GetFileVersionInfoW },
    { "VerQueryValueW",            (void*)w32_VerQueryValueW },
    { "SymInitialize",             (void*)w32_SymInitialize },
    { "SymSetOptions",             (void*)w32_SymSetOptions },
    { "SymFromAddr",               (void*)w32_SymFromAddr },
    { "SymGetLineFromAddr64",      (void*)w32_SymGetLineFromAddr64 },
    { "NetShareEnum",              (void*)w32_NetShareEnum },
    { "NetApiBufferFree",          (void*)w32_NetApiBufferFree },
    { "CoInitializeEx",            (void*)w32_CoInitializeEx },
    { "CoUninitialize",            (void*)w32_CoUninitialize },
    { "CoTaskMemFree",             (void*)w32_CoTaskMemFree },
    { "SHGetKnownFolderItem",      (void*)w32_SHGetKnownFolderItem },
    { "ShellExecuteW",             (void*)w32_ShellExecuteW },
    { "JgModule",                  (void*)w32_JgModule },
    { "JgProc",                    (void*)w32_JgProc },
    { "JgSockReady",               (void*)w32_JgSockReady },
    { "JgSockName",                (void*)w32_JgSockName },
    { "JgSockSend",                (void*)w32_JgSockSend },
    { NULL, NULL }
};

// jgrt.dll이 쓰는 함수: 올라와 있는 모듈(0번이 프로그램)과 커널 표의 함수 주소
static W32_BOOL WIN32_ABI w32_JgModule(DWORD index, void** base, DWORD* size, char* name, DWORD cap)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return 0;
    if (index == 0)
    {
        const char* n = pProc->exePath;
        for (const char* p = n; *p; p++) if (*p == '/' || *p == '\\') n = p + 1;
        if (base) *base = pProc->imageBase;
        if (size) *size = (DWORD)pProc->imageSize;
        if (name) k_strncpy(name, n, (int)cap);
        return 1;
    }
    for (int i = 0; i < WIN32_MAX_DLLS; i++)
    {
        WIN32_DLL_ENTRY* d = &pProc->dlls[i];
        if (!d->used || !d->imageBase || --index) continue;
        if (base) *base = d->imageBase;
        if (size) *size = d->imageSize;
        if (name) k_strncpy(name, d->name, (int)cap);
        return 1;
    }
    return 0;
}
static void* WIN32_ABI w32_JgProc(const char* name)
{
    void* fn = Win32_ResolveImport("jgkernel.dll", name);
    return Win32_IsMissingImport(fn) ? NULL : fn;
}

BOOL Win32_IsMissingImport(const void* fn)
{
    return !fn || fn == (void*)w32_StubUnimplemented;
}

void* Win32_ResolveImportEx(const char* szDllName, const char* szFuncName, DWORD ordinal)
{
    if (!szFuncName && szDllName && k_stricmp(szDllName, "ws2_32.dll") == 0)
    {
        switch (ordinal)
        {
            case 1:   return (void*)w32_accept;
            case 2:   return (void*)w32_bind;
            case 3:   return (void*)w32_closesocket;
            case 4:   return (void*)w32_connect;
            case 5:   return (void*)w32_getpeername;
            case 6:   return (void*)w32_getsockname;
            case 7:   return (void*)w32_getsockopt;
            case 8:   return (void*)w32_htonl;
            case 9:   return (void*)w32_htons;
            case 10:  return (void*)w32_ioctlsocket;
            case 11:  return (void*)w32_inet_addr;
            case 12:  return (void*)w32_inet_ntoa;
            case 13:  return (void*)w32_listen;
            case 14:  return (void*)w32_ntohl;
            case 15:  return (void*)w32_ntohs;
            case 16:  return (void*)w32_recv;
            case 17:  return (void*)w32_recvfrom;
            case 18:  return (void*)w32_select;
            case 19:  return (void*)w32_send;
            case 20:  return (void*)w32_sendto;
            case 21:  return (void*)w32_setsockopt;
            case 22:  return (void*)w32_shutdown;
            case 23:  return (void*)w32_socket;
            case 52:  return (void*)w32_gethostbyname;
            case 57:  return (void*)w32_gethostname;
            case 111: return (void*)w32_WSAGetLastError;
            case 112: return (void*)w32_WSASetLastError;
            case 115: return (void*)w32_WSAStartup;
            case 116: return (void*)w32_WSACleanup;
            case 151: return (void*)w32_WSAFDIsSet;
            default:  return (void*)w32_StubUnimplemented;
        }
    }
    return Win32_ResolveImport(szDllName, szFuncName);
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
