/**
 *  파일 : WIN32/Win32API.c
 *
 *  전체 기능 : Windows 프로그램이 부르는 창 이외의 함수(kernel32, msvcrt, advapi32, ws2_32 등)를 JG OS의 기능으로 구현하고, 함수 이름으로 주소를 찾아 준다
 *    프로그램의 가져오기 표에 적힌 함수 이름을 PELoader.c가 Win32_ResolveImport()로 물어보면, 이 파일 끝의
 *    gs_vWin32Exports[] 표에서 이름을 찾아 w32_… 함수의 주소를 준다. 그 뒤로 프로그램은 그 함수를 직접 부른다.
 *    시스템 콜이 아니라 보통의 함수 호출이며, 커널과 같은 권한(링 0)으로 실행된다.
 *
 *    핸들 번호 규칙 (H_…_BASE) :
 *      1~3          표준 입력, 출력, 오류
 *      0x1000~      파일            0x1800~  찾기(FindFirstFile)
 *      0x8000~      스레드          0x8400~  이벤트, 뮤텍스, 세마포어
 *      0x8800~      파일 매핑       0x9A00~  IOCP 포트
 *    이름이 A로 끝나는 함수는 8비트 글자(UTF-8), W로 끝나는 함수는 UTF-16 글자를 받는다. W 함수는 글자를 바꾼 뒤
 *    A 함수를 부른다. 모든 함수는 WIN32_ABI(Windows x64 호출 규약: RCX, RDX, R8, R9)로 불린다.
 *    JG_로 시작하는 함수는 Windows에 없는 것으로, JG OS의 앱이 커널 기능을 쓰려고 부른다(WinApps의 jgos.h).
 *
 *  이 파일을 쓰는 곳 : WIN32/Win32GUI.c, WIN32/PELoader.c, WIN32/WoW64Api.c, WIN32/WoW64.c, FileExplorer.c, Panel.c
 */
#include "Win32API.h"
#include "PELoader.h"
#include "WoW64.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Console.h"
#include "../Display.h"
#include "../UserSettings.h"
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
#include "../DriverClass.h"
#include "../DriverManager.h"
#include "../NETWORK/rtl8169.h"

#define H_FILE_BASE     0x1000ULL
#define H_FIND_BASE     0x1800ULL
#define H_THREAD_BASE   0x8000ULL
#define H_SYNC_BASE     0x8400ULL
#define H_MAP_BASE      0x8800ULL
#define H_HEAP_MAGIC    ((W32_HANDLE)0x60000001ULL)

/**
 *  영문 대문자를 소문자로 바꾸기
 *
 *  입력   : c (int) - 글자 하나
 *  반환   : int - 바꾼 글자
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_tolower_fn() → k_tolower()
 *  호출하는 곳 : k_stricmp(), wildcard_match(), w32_tolower_fn()
 */
static int k_tolower(int c) { return (c >= 'A' && c <= 'Z') ? (c + 32) : c; }
/**
 *  영문 소문자를 대문자로 바꾸기
 *
 *  입력   : c (int) - 글자 하나
 *  반환   : int - 바꾼 글자
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_toupper_fn() → k_toupper()
 *  호출하는 곳 : w32_toupper_fn()
 */
static int k_toupper(int c) { return (c >= 'a' && c <= 'z') ? (c - 32) : c; }
/**
 *  대소문자를 가리지 않고 두 글자를 비교
 *
 *  입력   : a (const char*) - 첫 번째 글자
 *           b (const char*) - 두 번째 글자
 *  반환   : int - 같으면 0, a가 앞이면 음수, 뒤이면 양수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetModuleHandleA() → k_stricmp()
 *  호출하는 곳 : w32_get_builtin_module(), w32_GetModuleHandleA(), w32_GetEnvironmentVariableA(), Win32_ResolveImportEx()
 *  호출하는 함수 : k_tolower()
 */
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

/**
 *  DLL 경로에서 이름만 남기고, 확장자가 없으면 .dll 붙이기
 *
 *  입력   : src (const char*) - 원본 글자
 *           capacity (int) - dst의 크기
 *  출력   : dst (char*) - 결과 버퍼
 *  반환   : BOOL - 만들었으면 TRUE, 비었거나 너무 길면 FALSE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetModuleHandleA() → w32_normalize_module_name()
 *  호출하는 곳 : w32_GetModuleHandleA(), w32_LoadLibraryA()
 *  호출하는 함수 : strlen(), memcpy()
 */
static BOOL w32_normalize_module_name(const char* src, char* dst, int capacity)
{
    if (!src || !dst || capacity < 5) return FALSE;
    const char* base = src;
    for (const char* p = src; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    int len = (int)strlen(base);
    if (len <= 0 || len >= capacity) return FALSE;
    memcpy(dst, base, len + 1);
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

/**
 *  커널이 대신하는 DLL의 가짜 모듈 핸들 얻기
 *
 *  기능   : 표(gs_builtinModuleNames) 항목의 주소를 핸들로 쓴다. 실제 DLL이 올라와 있지는 않다.
 *  입력   : name (const char*) - 이름
 *  반환   : W32_HMODULE - 모듈 핸들. 표에 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetModuleHandleA() → w32_get_builtin_module()
 *  호출하는 곳 : w32_GetModuleHandleA(), w32_LoadLibraryA()
 *  호출하는 함수 : k_stricmp()
 */
static W32_HMODULE w32_get_builtin_module(const char* name)
{
    if (!name) return NULL;
    for (int i = 0; i < sizeof(gs_builtinModuleNames) / sizeof(gs_builtinModuleNames[0]); i++)
        if (k_stricmp(name, gs_builtinModuleNames[i]) == 0)
            return (W32_HMODULE)&gs_builtinModuleNames[i];
    return NULL;
}

/**
 *  가짜 모듈 핸들에서 DLL 이름 얻기
 *
 *  입력   : handle (W32_HMODULE) - 모듈 핸들
 *  반환   : const char* - DLL 이름. 가짜 핸들이 아니면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetProcAddress() → w32_get_builtin_name_from_handle()
 *  호출하는 곳 : w32_GetProcAddress(), w32_FreeLibrary()
 */
static const char* w32_get_builtin_name_from_handle(W32_HMODULE handle)
{
    if (!handle) return NULL;
    for (int i = 0; i < sizeof(gs_builtinModuleNames) / sizeof(gs_builtinModuleNames[0]); i++)
        if (handle == (W32_HMODULE)&gs_builtinModuleNames[i])
            return gs_builtinModuleNames[i];
    return NULL;
}

/**
 *  글자를 정해진 크기 안에서 복사(늘 0으로 끝낸다)
 *
 *  입력   : src (const char*) - 원본 글자
 *           maxLen (int) - dst의 크기
 *  출력   : dst (char*) - 결과 버퍼
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA() → k_strncpy()
 *  호출하는 곳 : Win32_ResolveAppExePath(), w32_SetConsoleTitleA(), w32_fill_find_data(), w32_FindFirstFileA(), w32_GetCurrentDirectoryA(), w32_GetTempPathA(), w32_GetModuleFileNameA(), w32_GetVersionExA() 외 23곳
 */
static void k_strncpy(char* dst, const char* src, int maxLen)
{
    if (!dst || maxLen <= 0) return;
    if (!src) { dst[0] = '\0'; return; }
    int i = 0;
    while (i < maxLen - 1 && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

/**
 *  Windows 색(0x00BBGGRR)을 커널 색으로 바꾸기
 *
 *  입력   : colorRef (DWORD) - Windows 색
 *  반환   : DWORD - 커널 색(COLOR)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreateWindowExA() → Win32_ColorRefToJG()
 *  호출하는 곳 : dc_draw_text(), Win32_DrawWindowControls(), w32_PatBlt(), w32_Rectangle(), w32_Ellipse(), w32_LineTo(), w32_SetPixel(), w32_CreateWindowExA() 외 3곳
 */
DWORD Win32_ColorRefToJG(DWORD colorRef)
{
    // [비트] Windows 색은 0x00BBGGRR 순서다. 아래 8비트가 빨강, 다음이 초록, 그다음이 파랑이다
    BYTE r = (BYTE)(colorRef & 0xFF);
    BYTE g = (BYTE)((colorRef >> 8) & 0xFF);
    BYTE b = (BYTE)((colorRef >> 16) & 0xFF);
    return RGB(r, g, b);
}

/**
 *  UTF-16 글자를 UTF-8로 바꾸기
 *
 *  기능   : 0xD800~0xDBFF 다음에 0xDC00~0xDFFF가 오면(대리 쌍) 두 칸을 합쳐 한 글자로 본다. 글자가 중간에 잘리지 않도록, 남은 칸이
 *           모자라면 그 글자부터 버린다.
 *  입력   : src (const W32_WCHAR*) - 원본 글자(UTF-16)
 *           maxDst (int) - dst의 크기(바이트)
 *  출력   : dst (char*) - 결과 버퍼
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileW() → Win32_WideToAscii()
 *  호출하는 곳 : w32_CreateFileW(), w32_GetFileAttributesW(), w32_DeleteFileW(), w32_CreateDirectoryW(), w32_RemoveDirectoryW(), w32_CopyFileW(), w32_MoveFileW(), w32_FindFirstFileW() 외 19곳
 */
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
            // [비트] 대리 쌍 합치기 : 앞 칸의 아래 10비트를 위쪽에, 뒤 칸의 아래 10비트를 아래쪽에 놓고 0x10000을 더한다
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
            // [비트] UTF-8 2바이트 : 110xxxxx 10xxxxxx. 위 5비트와 아래 6비트로 나눈다
            dst[di++] = (char)(0xC0u | (cp >> 6));
            dst[di++] = (char)(0x80u | (cp & 0x3Fu));
        }
        else if (cp < 0x10000u)
        {
            if (di + 3 >= maxDst) break;
            // [비트] UTF-8 3바이트 : 1110xxxx 10xxxxxx 10xxxxxx. 4비트, 6비트, 6비트로 나눈다(한글이 여기에 든다)
            dst[di++] = (char)(0xE0u | (cp >> 12));
            dst[di++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            dst[di++] = (char)(0x80u | (cp & 0x3Fu));
        }
        else
        {
            if (di + 4 >= maxDst) break;
            // [비트] UTF-8 4바이트 : 11110xxx 10xxxxxx 10xxxxxx 10xxxxxx. 3비트, 6비트, 6비트, 6비트로 나눈다
            dst[di++] = (char)(0xF0u | (cp >> 18));
            dst[di++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
            dst[di++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            dst[di++] = (char)(0x80u | (cp & 0x3Fu));
        }
    }
    dst[di] = '\0';
}

/**
 *  UTF-8 글자를 UTF-16으로 바꾸기
 *
 *  기능   : UTF-8로 맞지 않는 바이트는 그 값 그대로 한 칸에 넣는다.
 *  입력   : src (const char*) - 원본 글자
 *           maxDst (int) - dst의 크기(글자 수)
 *  출력   : dst (W32_WCHAR*) - 결과 버퍼(UTF-16)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetCurrentDirectoryW() → Win32_AsciiToWide()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetModuleFileNameW() → Win32_AsciiToWide()
 *  호출하는 곳 : w32_find_data_a_to_w(), w32_GetCurrentDirectoryW(), w32_GetModuleFileNameW(), w32_GetTempPathW(), w32_GetFullPathNameW(), w32_GetDateFormatW(), w32_GetTimeFormatW(), w32_GetSystemDirectoryW() 외 6곳
 */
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
        // [비트] 첫 바이트의 위 3비트가 110이면 2바이트 글자다. 뒤따르는 바이트는 위 2비트가 10이어야 한다
        else if ((b0 & 0xE0u) == 0xC0u && (src[si + 1] & 0xC0) == 0x80)
        {
            DWORD cp = ((DWORD)(b0 & 0x1Fu) << 6) | (DWORD)(src[si + 1] & 0x3Fu);
            dst[di++] = (W32_WCHAR)cp;
            si += 2;
        }
        // [비트] 첫 바이트의 위 4비트가 1110이면 3바이트 글자다
        else if ((b0 & 0xF0u) == 0xE0u &&
                 (src[si + 1] & 0xC0) == 0x80 && (src[si + 2] & 0xC0) == 0x80)
        {
            DWORD cp = ((DWORD)(b0 & 0x0Fu) << 12) |
                       // [비트] 아래 6비트만 쓴다, 6비트 올린다 (64를 곱한 값)
                       ((DWORD)(src[si + 1] & 0x3Fu) << 6) |
                       // [비트] 아래 6비트만 쓴다
                       (DWORD)(src[si + 2] & 0x3Fu);
            dst[di++] = (W32_WCHAR)cp;
            si += 3;
        }
        // [비트] 첫 바이트의 위 5비트가 11110이면 4바이트 글자다
        else if ((b0 & 0xF8u) == 0xF0u &&
                 (src[si + 1] & 0xC0) == 0x80 && (src[si + 2] & 0xC0) == 0x80 &&
                 (src[si + 3] & 0xC0) == 0x80)
        {
            // [비트] 아래 3비트만 쓴다, 18비트 올린다 (2의 18제곱을 곱한 값)
            DWORD cp = ((DWORD)(b0 & 0x07u) << 18) |
                       // [비트] 아래 6비트만 쓴다, 12비트 올린다 (4KB를 곱한 값)
                       ((DWORD)(src[si + 1] & 0x3Fu) << 12) |
                       ((DWORD)(src[si + 2] & 0x3Fu) << 6) |
                       (DWORD)(src[si + 3] & 0x3Fu);
            if (cp >= 0x10000u && di + 2 < maxDst)
            {
                cp -= 0x10000u;
                // [비트] 0x10000을 뺀 20비트를 위 10비트와 아래 10비트로 나눠 대리 쌍(0xD800, 0xDC00)에 싣는다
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

/**
 *  Windows 식 경로를 커널 경로("D:/폴더/파일")로 바꾸기
 *
 *  기능   : '\'를 '/'로 바꾸고, 드라이브 글자가 없으면 앞에 지금 폴더(상대 경로)나 기본 드라이브('/'로 시작)를 붙인다.
 *  입력   : inPath (const char*) - 프로그램이 준 경로
 *           maxLen (int) - outPath의 크기
 *  출력   : outPath (char*) - 결과 경로
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → Win32_NormalizePath()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_LoadLibraryA() → wow_load_library() → Win32_NormalizePath()
 *  호출하는 곳 : w32_CreateFileA(), w32_GetFileAttributesA(), w32_DeleteFileA(), w32_CreateDirectoryA(), w32_RemoveDirectoryA(), w32_CopyFileA(), w32_MoveFileA(), w32_FindFirstFileA() 외 17곳
 *  호출하는 함수 : Win32_GetCurrentProcess(), VFS_GetDefaultDriveLetter()
 */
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

    // "D:/a/../b"와 "D:/a/./b"를 "D:/b", "D:/a/b"로 만든다
    for (i = o = 2; i < maxLen && outPath[i]; )
    {
        int n = 1;
        if (outPath[i] != '/') { outPath[o++] = outPath[i++]; continue; }
        while (outPath[i + n] && outPath[i + n] != '/') n++;        // 빗금과 이름 하나
        if (n == 2 && outPath[i + 1] == '.') i += 2;
        else if (n == 3 && outPath[i + 1] == '.' && outPath[i + 2] == '.')
        {
            i += 3;
            while (o > 2 && outPath[--o] != '/') {}
        }
        else while (n-- > 0) outPath[o++] = outPath[i++];
        if (!outPath[i] && o == 2) outPath[o++] = '/';              // 드라이브의 맨 위
    }
    outPath[o] = '\0';
}

/**
 *  드라이브에서 앱의 실행 파일 찾기
 *
 *  기능   : "X:/WinApps/이름/이름.exe"를 먼저 보고, 없으면 "X:/WinApps/이름.exe"를 본다.
 *  입력   : driveLetter (char) - 드라이브 글자
 *           exeName (const char*) - 실행 파일 이름(예: "calc.exe")
 *           maxLen (int) - outPath의 크기(32 이상)
 *  출력   : outPath (char*) - 찾은 경로
 *  반환   : BOOL - 찾았으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_LaunchFile() → Win32_ResolveAppExePath()
 *  호출하는 곳 : w32_JG_LaunchFile(), fe_open_with(), FindWinApp()
 *  호출하는 함수 : sprintf(), VFS_GetFileSize(), k_strncpy()
 */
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
    sprintf(cand, "%c:/WinApps/%s/%s", driveLetter, stem, exeName);
    if (VFS_GetFileSize(cand) > 0)
    {
        k_strncpy(outPath, cand, maxLen);
        return TRUE;
    }
    sprintf(cand, "%c:/WinApps/%s", driveLetter, exeName);
    if (VFS_GetFileSize(cand) > 0)
    {
        k_strncpy(outPath, cand, maxLen);
        return TRUE;
    }
    return FALSE;
}

/**
 *  파일 핸들을 pProc->files[]의 칸 번호로 바꾸기
 *
 *  입력   : h (W32_HANDLE) - 핸들
 *  반환   : int - 칸 번호. 파일 핸들이 아니면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReadFile() → file_to_idx()
 *  호출하는 곳 : w32_ReadFile(), w32_WriteFile(), w32_CloseHandle(), w32_SetFilePointerEx(), w32_SetFilePointer(), w32_GetFileSize(), w32_feof(), w32_fflush() 외 6곳
 */
static int file_to_idx(W32_HANDLE h)
{
    QWORD v = (QWORD)h;
    if (v >= H_FILE_BASE && v < H_FILE_BASE + WIN32_MAX_FILES)
        return (int)(v - H_FILE_BASE);
    return -1;
}

/**
 *  찾기 핸들을 pProc->finds[]의 칸 번호로 바꾸기
 *
 *  입력   : h (W32_HANDLE) - 핸들
 *  반환   : int - 칸 번호. 찾기 핸들이 아니면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FindNextFileA() → find_to_idx()
 *  호출하는 곳 : w32_FindNextFileA(), w32_FindClose()
 */
static int find_to_idx(W32_HANDLE h)
{
    QWORD v = (QWORD)h;
    if (v >= H_FIND_BASE && v < H_FIND_BASE + WIN32_MAX_FINDS)
        return (int)(v - H_FIND_BASE);
    return -1;
}

/**
 *  스레드 핸들을 pProc->threads[]의 칸 번호로 바꾸기
 *
 *  입력   : h (W32_HANDLE) - 핸들
 *  반환   : int - 칸 번호. 스레드 핸들이 아니면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → thread_to_idx()
 *  호출하는 곳 : w32_CloseHandle(), w32_GetExitCodeThread(), w32_TerminateThread(), w32_ResumeThread(), sync_try_acquire(), w32_WaitForMultipleObjects()
 */
static int thread_to_idx(W32_HANDLE h)
{
    QWORD v = (QWORD)h;
    if (v >= H_THREAD_BASE && v < H_THREAD_BASE + WIN32_MAX_THREADS)
        return (int)(v - H_THREAD_BASE);
    return -1;
}

/**
 *  이벤트/뮤텍스/세마포어 핸들을 pProc->syncObjs[]의 칸 번호로 바꾸기
 *
 *  입력   : h (W32_HANDLE) - 핸들
 *  반환   : int - 칸 번호. 해당 핸들이 아니면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → sync_to_idx()
 *  호출하는 곳 : w32_CloseHandle(), w32_SetEvent(), w32_ResetEvent(), w32_ReleaseMutex(), w32_ReleaseSemaphore(), sync_try_acquire(), w32_WaitForMultipleObjects()
 */
static int sync_to_idx(W32_HANDLE h)
{
    QWORD v = (QWORD)h;
    if (v >= H_SYNC_BASE && v < H_SYNC_BASE + WIN32_MAX_SYNCOBJS)
        return (int)(v - H_SYNC_BASE);
    return -1;
}

/**
 *  파일 매핑 핸들을 pProc->mappings[]의 칸 번호로 바꾸기
 *
 *  입력   : h (W32_HANDLE) - 핸들
 *  반환   : int - 칸 번호. 매핑 핸들이 아니면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → map_to_idx()
 *  호출하는 곳 : w32_CloseHandle(), w32_MapViewOfFile()
 */
static int map_to_idx(W32_HANDLE h)
{
    QWORD v = (QWORD)h;
    if (v >= H_MAP_BASE && v < H_MAP_BASE + WIN32_MAX_MAPPINGS)
        return (int)(v - H_MAP_BASE);
    return -1;
}

/**
 *  파일 이름이 "*.txt" 같은 모양에 맞는지 확인
 *
 *  기능   : '*'는 0개 이상의 글자, '?'는 글자 하나와 맞는다. 대소문자를 가리지 않는다. '*'를 만나면 남은 글자의 모든 자리에서
 *           자기 자신을 다시 부른다.
 *  입력   : pat (const char*) - 모양. 비었거나 "*", "*.*"이면 모두 맞는다
 *           str (const char*) - 파일 이름
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FindFirstFileA() → w32_fill_find_data() → wildcard_match()
 *  호출하는 곳 : w32_fill_find_data()
 *  호출하는 함수 : strcmp(), k_tolower()
 */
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
/**
 *  Windows 방식 가변 인자로 printf 서식 글자 만들기
 *
 *  기능   : %d %i %u %x %X %p %c %s %f 등과 너비, 정밀도, '-', '0', '*', l/ll/z/I64를 처리한다. Windows의 가변 인자 목록은 리눅스와
 *           모양이 달라서 커널의 vsprintf를 그대로 쓸 수 없다.
 *  입력   : maxLen (int) - 결과 버퍼의 크기
 *           fmt (const char*) - 서식 글자
 *           ap (__builtin_ms_va_list) - 가변 인자 목록(Windows 방식)
 *  출력   : out (char*) - 결과 글자
 *  반환   : int - 쓴 글자 수(끝의 0 제외)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_sprintf() → w32_vformat()
 *  호출하는 곳 : Win32_VFormat(), w32_printf(), w32_sprintf(), w32_snprintf(), w32_fprintf()
 */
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

/**
 *  w32_vformat()을 다른 파일에서 쓰기 위한 함수
 *
 *  입력   : maxLen (int) - 결과 버퍼의 크기
 *           fmt (const char*) - 서식 글자
 *           ap (__builtin_ms_va_list) - 가변 인자 목록(Windows 방식)
 *  출력   : out (char*) - 결과 글자
 *  반환   : int - 쓴 글자 수
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : w32_vformat()
 */
int Win32_VFormat(char* out, int maxLen, const char* fmt, __builtin_ms_va_list ap)
{
    return w32_vformat(out, maxLen, fmt, ap);
}

// ============================================================================
// KERNEL32.DLL — Console, Files, Directories, Memory, Time, Threads, Unicode
// ============================================================================
/**
 *  표준 입력, 출력, 오류 핸들 얻기
 *
 *  입력   : n (DWORD) - -10 입력, -11 출력, -12 오류
 *  반환   : W32_HANDLE - 1, 2, 3 중 하나. 모르는 번호이면 INVALID_HANDLE_VALUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetStdHandle()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_HANDLE WIN32_ABI w32_GetStdHandle(DWORD n)
{
    if (n == W32_STD_INPUT_HANDLE)  return (W32_HANDLE)1;
    if (n == W32_STD_OUTPUT_HANDLE) return (W32_HANDLE)2;
    if (n == W32_STD_ERROR_HANDLE)  return (W32_HANDLE)3;
    return W32_INVALID_HANDLE_VALUE;
}

/**
 *  콘솔에 글자 쓰기
 *
 *  입력   : hOut (W32_HANDLE) - 콘솔 출력 핸들 (받기만 하고 쓰지 않는다)
 *           lpBuf (const void*) - 쓸 글자
 *           nChars (DWORD) - 글자 수
 *           lpRsv (void*) - 예약된 인자 (받기만 하고 쓰지 않는다)
 *  출력   : lpWritten (DWORD*) - 실제로 쓴 수
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WriteConsoleA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_WriteConsoleW(), w32_WriteFile()
 *  호출하는 함수 : Win32_GetCurrentProcess(), Win32_ConsoleWrite()
 */
static W32_BOOL WIN32_ABI w32_WriteConsoleA(W32_HANDLE hOut, const void* lpBuf,
                                            DWORD nChars, DWORD* lpWritten, void* lpRsv)
{
    (void)hOut; (void)lpRsv;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (lpBuf && nChars > 0) Win32_ConsoleWrite(pProc, (const char*)lpBuf, nChars);
    if (lpWritten) *lpWritten = nChars;
    return 1;
}

/**
 *  콘솔에 UTF-16 글자 쓰기
 *
 *  기능   : 영문자만 그대로 나가고 다른 글자는 '?'가 된다. 한 번에 511글자까지만 쓴다.
 *  입력   : hOut (W32_HANDLE) - 콘솔 출력 핸들
 *           lpBuf (const W32_WCHAR*) - 쓸 글자
 *           nChars (DWORD) - 글자 수
 *           lpRsv (void*) - 예약된 인자
 *  출력   : lpWritten (DWORD*) - 실제로 쓴 수
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WriteConsoleW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_WriteConsoleA()
 */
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

/**
 *  콘솔에서 한 줄 읽기
 *
 *  기능   : 창 콘솔이면 자기 창의 키 입력을 모아 Enter까지 한 줄을 만들고(그동안 화면에 보여 준다), 다음 호출들이 그 줄에서 조금씩 꺼내
 *           간다. 셸에서 실행했으면 셸의 키 입력을 읽는다. 기다리는 동안 창이 닫히면 프로그램을 끝낸다.
 *  입력   : hIn (W32_HANDLE) - 콘솔 입력 핸들 (받기만 하고 쓰지 않는다)
 *           nMax (DWORD) - 버퍼 크기
 *           lpRsv (void*) - 예약된 인자 (받기만 하고 쓰지 않는다)
 *  출력   : lpBuf (void*) - 읽은 글자
 *           lpRead (DWORD*) - 실제로 읽은 수
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_ReadFile()
 *  호출하는 함수 : Win32_GetCurrentProcess(), Win32_ConsoleWrite(), ReceiveEventFromWindowQueue(), Sleep(), Win32_CleanupProcess(), ExitTask(), GetCh()
 */
static W32_BOOL WIN32_ABI w32_ReadConsoleA(W32_HANDLE hIn, void* lpBuf,
                                           DWORD nMax, DWORD* lpRead, void* lpRsv)
{
    (void)hIn; (void)lpRsv;
    if (!lpBuf || nMax == 0) { if (lpRead) *lpRead = 0; return 1; }
    char* dst = (char*)lpBuf;
    DWORD count = 0;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (pProc && pProc->capture) { if (lpRead) *lpRead = 0; return 1; }     // JG_RunCapture: 입력이 없다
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

/**
 *  콘솔 창의 제목 바꾸기
 *
 *  입력   : lpTitle (const char*) - 새 제목
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), k_strncpy(), DrawWindowTitle(), UpdateScreenByID()
 */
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

/**
 *  파일 열기 또는 만들기
 *
 *  기능   : 읽기 전용이면서 8MB보다 큰 파일은 내용을 메모리에 올리지 않고 조각조각 읽는다(streaming). 나머지는 파일 전체를 메모리에 올려
 *           두고 그 안에서 읽고 쓰며, 닫을 때(CloseHandle) 바뀐 내용을 디스크에 쓴다. 쓰기로 열 때는 뒷부분을 잃지 않도록 버퍼를 파일
 *           크기 이상으로 잡는다.
 *  입력   : lpFileName (const char*) - 파일 경로(UTF-8)
 *           dwAccess (DWORD) - 열 때 바라는 권한 비트
 *           dwShare (DWORD) - 공유 방식 (받기만 하고 쓰지 않는다)
 *           lpSec (void*) - 보안 설정 (받기만 하고 쓰지 않는다)
 *           dwDisp (DWORD) - 만들기 방식(새로 만들기, 있는 것 열기 등)
 *           dwFlags (DWORD) - 옵션 비트
 *           hTmpl (W32_HANDLE) - 본보기로 쓸 파일 핸들 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HANDLE - 파일 핸들(0x1000~). 못 열었거나 자리가 없으면 INVALID_HANDLE_VALUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_CreateFileW(), w32_fopen()
 *  호출하는 함수 : Win32_GetCurrentProcess(), memset(), Win32_NormalizePath(), VFS_GetFileSize(), VFS_ReadFileAt(), AllocateMemory(), VFS_WriteNewFile(), FreeMemory(), VFS_ReadFile()
 */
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
    memset(f, 0, sizeof(WIN32_FILE));
    Win32_NormalizePath(lpFileName, f->path, sizeof(f->path));
    // [비트] 권한 비트 30(GENERIC_WRITE)이 켜져 있으면 쓰기로 연 것이다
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

/**
 *  파일 열기 또는 만들기(UTF-16 이름)
 *
 *  입력   : nameW (const W32_WCHAR*) - 이름 또는 경로(UTF-16)
 *           acc (DWORD) - 열 때 바라는 권한 비트
 *           share (DWORD) - 공유 방식
 *           sec (void*) - 보안 설정
 *           disp (DWORD) - 만들기 방식(새로 만들기, 있는 것 열기 등)
 *           flg (DWORD) - 옵션 비트
 *           tmpl (W32_HANDLE) - 본보기로 쓸 파일 핸들
 *  반환   : W32_HANDLE - 파일 핸들. 실패하면 INVALID_HANDLE_VALUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_CreateFile2()
 *  호출하는 함수 : Win32_WideToAscii(), w32_CreateFileA()
 */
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

/**
 *  파일 읽기/쓰기 잠금 잡기
 *
 *  기능   : 한 프로그램의 여러 스레드가 같은 핸들을 읽어도 위치(pos)와 캐시가 섞이지 않게 한다. 처음 부를 때 잠금을 만든다.
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReadFile() → w32_lock_file_io()
 *  호출하는 곳 : w32_ReadFile(), w32_WriteFile(), Win32_LockShared(), w32_FlushFileBuffers()
 *  호출하는 함수 : InitializeMutex(), Lock()
 */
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

/**
 *  큰 파일을 캐시를 거쳐 조각조각 읽기
 *
 *  기능   : 게임의 자료 파일은 여러 곳을 번갈아 조금씩 읽는다. 버퍼를 64KB 조각 8개로 나눠 각각 다른 위치를 기억하게 하고, 건너뛴 곳은
 *           16KB, 이어 읽으면 64KB, 계속 이어 읽으면 버퍼 전체(512KB)를 한 번에 읽는다. 조각이 다 차면 가장 오래 쓰지 않은 것을 버린다.
 *  입력   : f (WIN32_FILE*) - 파일. pos와 캐시 상태가 바뀐다
 *           n (DWORD) - 읽을 바이트 수
 *           done (DWORD*) - 지금까지 읽은 바이트 수에 더한다
 *  출력   : f (WIN32_FILE*) - 파일. pos와 캐시 상태가 바뀐다
 *           out (BYTE*) - 읽은 내용
 *           done (DWORD*) - 지금까지 읽은 바이트 수에 더한다
 *  반환   : BOOL - 하나라도 읽었거나 오류가 없으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReadFile() → w32_stream_read()
 *  호출하는 곳 : w32_ReadFile()
 *  호출하는 함수 : memcpy(), VFS_ReadFileAt()
 */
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
            memcpy(out, f->cacheBuf + i * STREAM_PART + in, (int)k);
            f->part[i].use = ++f->cacheUse;
            f->pos += k; out += k; n -= k; *done += k;
            continue;
        }
        // [비트] 아래 12비트를 지워 4KB 경계에서부터 읽는다. 디스크의 섹터와 클러스터에 맞아 빠르다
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
        if (!VFS_ReadFileAt(f->path, start, f->cacheBuf + slot * STREAM_PART, len, &got))
        {
            // 부탁받지 않은 뒷부분이 나쁜 섹터일 수 있다. 꼭 필요한 만큼만 다시 읽는다
            // [비트] 4KB의 배수로 올린다
            QWORD need = (f->pos - start + n + 4095) & ~4095ULL;
            if (need >= len || !VFS_ReadFileAt(f->path, start, f->cacheBuf + slot * STREAM_PART, need, &got)) return *done > 0;
        }
        g_qwStreamDisk += got;
        f->part[slot].off = start;
        f->part[slot].len = (DWORD)got;
        f->part[slot].use = ++f->cacheUse;
        f->cacheEnd = start + got;
        if (start + got <= f->pos) return TRUE;     // the file is shorter than it was
    }
    return TRUE;
}

/**
 *  파일에서 읽기
 *
 *  기능   : 표준 입력 핸들이면 콘솔에서 읽는다. lpOv가 있으면 그 안의 위치부터 읽는다. 파일 끝이면 0바이트를 읽고 성공으로 한다.
 *  입력   : hFile (W32_HANDLE) - 파일 핸들(CreateFile이 돌려준 값)
 *           nBytes (DWORD) - 바이트 수
 *           lpOv (void*) - 읽을 위치를 담은 OVERLAPPED(NULL 가능)
 *  출력   : lpBuf (void*) - 읽은 내용
 *           lpRead (DWORD*) - 실제로 읽은 수
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReadFile()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_fread(), w32_fgets()
 *  호출하는 함수 : w32_ReadConsoleA(), Win32_GetCurrentProcess(), file_to_idx(), w32_lock_file_io(), Unlock(), w32_stream_read(), memcpy()
 */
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
        // [비트] OVERLAPPED의 위 32비트와 아래 32비트를 합쳐 64비트 위치를 만든다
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
    memcpy(lpBuf, f->data + f->pos, (int)toRead);
    f->pos += toRead;
    if (lpRead) *lpRead = toRead;
    Unlock(&gs_fileIoLock);
    return 1;
}

/**
 *  파일 버퍼를 필요한 크기까지 늘리기
 *
 *  기능   : 모자라면 두 배(그래도 모자라면 필요한 만큼 + 8KB)의 새 버퍼로 옮긴다. 지금 크기만큼의 내용은 그대로 남는다
 *  입력   : f (WIN32_FILE*) - 메모리에 올려 둔 파일
 *           need (QWORD) - 필요한 바이트 수
 *  출력   : f (WIN32_FILE*) - data와 capacity가 바뀐다
 *  반환   : BOOL - 쓸 수 있으면 TRUE. 메모리가 없거나 2GB가 넘으면 FALSE(파일은 그대로다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WriteFile() → w32_reserve()
 *  호출하는 곳 : w32_WriteFile(), w32_SetEndOfFile()
 *  호출하는 함수 : AllocateMemory(), memcpy(), FreeMemory()
 */
static BOOL w32_reserve(WIN32_FILE* f, QWORD need)
{
    if (need <= f->capacity) return TRUE;
    if (need > 0x7FFFFFFFULL) return FALSE;     // memcpy/memset take an int size
    QWORD newCap = f->capacity * 2;
    if (newCap < need) newCap = need + 8192;
    BYTE* nb = (BYTE*)AllocateMemory(newCap);
    if (!nb) return FALSE;
    if (f->size > 0) memcpy(nb, f->data, (int)f->size);
    FreeMemory(f->data);
    f->data = nb; f->capacity = newCap;
    return TRUE;
}

/**
 *  파일에 쓰기
 *
 *  기능   : 표준 출력/오류 핸들이면 콘솔에 쓴다. 보통 파일은 메모리의 버퍼에 쓰고(모자라면 두 배로 늘린다) dirty 표시만 한다.
 *           JG_OpenUpdate()로 연 파일은 디스크에 바로 쓴다. 읽기 전용으로 연 큰 파일에는 쓸 수 없다.
 *  입력   : hFile (W32_HANDLE) - 파일 핸들(CreateFile이 돌려준 값)
 *           lpBuf (const void*) - 쓸 내용
 *           nBytes (DWORD) - 바이트 수
 *           lpOv (void*) - 비동기 입출력 정보(OVERLAPPED) (받기만 하고 쓰지 않는다)
 *  출력   : lpWritten (DWORD*) - 실제로 쓴 수
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WriteFile()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_fwrite(), w32_fputs(), w32_fprintf()
 *  호출하는 함수 : w32_WriteConsoleA(), Win32_GetCurrentProcess(), file_to_idx(), w32_lock_file_io(), VFS_UpdaterWriteAt(), memset(), Unlock(), w32_reserve(), memcpy()
 */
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
        memset(f->part, 0, sizeof(f->part));
        if (done) f->pos += nBytes;
        Unlock(&gs_fileIoLock);
        if (lpWritten) *lpWritten = done ? nBytes : 0;
        return done ? 1 : 0;
    }
    if (f->streaming) { if (lpWritten) *lpWritten = 0; return 0; }     // opened for reading
    if (!w32_reserve(f, f->pos + nBytes)) { if (lpWritten) *lpWritten = 0; return 0; }
    // written after a seek beyond the end: the gap reads as 0
    if (f->pos > f->size && nBytes > 0) memset(f->data + f->size, 0, (int)(f->pos - f->size));
    memcpy(f->data + f->pos, lpBuf, (int)nBytes);
    f->pos += nBytes;
    if (nBytes > 0 && f->pos > f->size) f->size = f->pos;
    f->dirty = TRUE;
    if (lpWritten) *lpWritten = nBytes;
    return 1;
}

/**
 *  핸들 닫기
 *
 *  기능   : 파일이면 바뀐 내용을 디스크에 쓰고 버퍼를 돌려준다. 스레드이면 닫혔다는 표시만 하고(끝난 뒤 자리를 다시 쓴다), 이벤트 등은
 *           자리를 비운다.
 *  입력   : hObj (W32_HANDLE) - 핸들
 *  반환   : W32_BOOL - 성공하면 1. 바뀐 내용을 디스크에 쓰지 못했으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CloseHandle()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_fclose()
 *  호출하는 함수 : Win32_GetCurrentProcess(), file_to_idx(), VFS_WriteFile(), FreeMemory(), VFS_UpdaterClose(), thread_to_idx(), sync_to_idx(), map_to_idx()
 */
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

/**
 *  파일에서 읽고 쓸 위치 옮기기(64비트)
 *
 *  입력   : hFile (W32_HANDLE) - 파일 핸들(CreateFile이 돌려준 값)
 *           liDist (long long) - 옮길 거리
 *           dwMethod (DWORD) - 기준 위치(처음, 지금, 끝)
 *  출력   : lpNewPos (long long*) - 새 위치
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetFilePointerEx()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), file_to_idx()
 */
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

/**
 *  파일에서 읽고 쓸 위치 옮기기(32비트 두 개로 나눈 거리)
 *
 *  입력   : hFile (W32_HANDLE) - 파일 핸들(CreateFile이 돌려준 값)
 *           lDist (int) - 옮길 거리의 아래 32비트
 *           lpHigh (int*) - 거리의 위 32비트. 새 위치의 위 32비트가 돌아온다(NULL 가능)
 *           dwMethod (DWORD) - 기준 위치(처음, 지금, 끝)
 *  출력   : lpHigh (int*) - 거리의 위 32비트. 새 위치의 위 32비트가 돌아온다(NULL 가능)
 *  반환   : DWORD - 새 위치의 아래 32비트. 실패하면 0xFFFFFFFF
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetFilePointer()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_fopen(), w32_fseek(), w32_ftell()
 *  호출하는 함수 : Win32_GetCurrentProcess(), file_to_idx()
 */
static DWORD WIN32_ABI w32_SetFilePointer(W32_HANDLE hFile, int lDist, int* lpHigh, DWORD dwMethod)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = file_to_idx(hFile);
    if (!pProc || idx < 0 || !pProc->files[idx].used) return 0xFFFFFFFFU;
    WIN32_FILE* f = &pProc->files[idx];
    // [비트] 위 32비트와 아래 32비트를 합쳐 64비트 거리를 만든다. 아래쪽은 부호가 번지지 않게 부호 없는 값으로 바꾼 뒤 합친다
    long long dist = lpHigh ? (((long long)*lpHigh << 32) | (QWORD)(DWORD)lDist) : (long long)lDist;
    long long np = 0;
    if (dwMethod == W32_FILE_BEGIN) np = dist;
    else if (dwMethod == W32_FILE_CURRENT) np = (long long)f->pos + dist;
    else if (dwMethod == W32_FILE_END) np = (long long)f->size + dist;
    if (np < 0) np = 0;
    f->pos = (QWORD)np;
    f->eof = FALSE;
    // [비트] 비트 32 위쪽만 꺼낸다
    if (lpHigh) *lpHigh = (int)(f->pos >> 32);
    // [비트] 아래 32비트만 쓴다
    return (DWORD)(f->pos & 0xFFFFFFFFU);
}

/**
 *  열린 파일의 크기 얻기
 *
 *  입력   : hFile (W32_HANDLE) - 파일 핸들(CreateFile이 돌려준 값)
 *  출력   : lpHigh (DWORD*) - 크기의 위 32비트(NULL 가능)
 *  반환   : DWORD - 크기의 아래 32비트. 실패하면 0xFFFFFFFF
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetFileSize()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), file_to_idx()
 */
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

/**
 *  파일이나 폴더의 속성 얻기
 *
 *  기능   : 크기가 0인 파일도 있으므로, 크기가 0이면 1바이트 읽기를 해 보고 있는지 판단한다.
 *  입력   : lpPath (const char*) - 파일 경로(UTF-8)
 *  반환   : DWORD - 폴더이면 0x10, 파일이면 0x80. 없으면 0xFFFFFFFF
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetFileAttributesA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_GetFileAttributesW()
 *  호출하는 함수 : Win32_NormalizePath(), VFS_IsDirectory(), VFS_GetFileSize(), VFS_ReadFileAt()
 */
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

/**
 *  파일 지우기
 *
 *  입력   : lpFileName (const char*) - 파일 경로(UTF-8)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_DeleteFileW(), w32_remove()
 *  호출하는 함수 : Win32_NormalizePath(), VFS_DeleteFile()
 */
static W32_BOOL WIN32_ABI w32_DeleteFileA(const char* lpFileName)
{
    char norm[VFS_MAX_PATH]; Win32_NormalizePath(lpFileName, norm, sizeof(norm));
    return VFS_DeleteFile(norm) ? 1 : 0;
}

/**
 *  폴더 만들기
 *
 *  입력   : lpPath (const char*) - 파일 경로(UTF-8)
 *           lpSec (void*) - 보안 설정 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_CreateDirectoryW()
 *  호출하는 함수 : Win32_NormalizePath(), VFS_CreateDir()
 */
static W32_BOOL WIN32_ABI w32_CreateDirectoryA(const char* lpPath, void* lpSec)
{
    (void)lpSec; char norm[VFS_MAX_PATH]; Win32_NormalizePath(lpPath, norm, sizeof(norm));
    return VFS_CreateDir(norm) ? 1 : 0;
}

/**
 *  폴더 지우기
 *
 *  입력   : lpPath (const char*) - 파일 경로(UTF-8)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RemoveDirectoryA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_RemoveDirectoryW()
 *  호출하는 함수 : Win32_NormalizePath(), VFS_DeleteDir()
 */
static W32_BOOL WIN32_ABI w32_RemoveDirectoryA(const char* lpPath)
{
    char norm[VFS_MAX_PATH]; Win32_NormalizePath(lpPath, norm, sizeof(norm));
    return VFS_DeleteDir(norm) ? 1 : 0;
}

/**
 *  파일 복사
 *
 *  입력   : src (const char*) - 원본 경로
 *           dst (const char*) - 대상 경로
 *           bFailIfExists (W32_BOOL) - 대상이 있으면 실패할지 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CopyFileA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_CopyFileW()
 *  호출하는 함수 : Win32_NormalizePath(), VFS_CopyFile()
 */
static W32_BOOL WIN32_ABI w32_CopyFileA(const char* src, const char* dst, W32_BOOL bFailIfExists)
{
    (void)bFailIfExists;
    char ns[VFS_MAX_PATH], nd[VFS_MAX_PATH]; QWORD copied = 0;
    Win32_NormalizePath(src, ns, sizeof(ns));
    Win32_NormalizePath(dst, nd, sizeof(nd));
    return VFS_CopyFile(ns, nd, &copied) ? 1 : 0;
}

/**
 *  파일이나 폴더 옮기기, 이름 바꾸기
 *
 *  입력   : src (const char*) - 원본 경로
 *           dst (const char*) - 대상 경로
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_MoveFileA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_MoveFileW()
 *  호출하는 함수 : Win32_NormalizePath(), VFS_MoveRecursive()
 */
static W32_BOOL WIN32_ABI w32_MoveFileA(const char* src, const char* dst)
{
    char ns[VFS_MAX_PATH], nd[VFS_MAX_PATH]; int f = 0, d = 0;
    Win32_NormalizePath(src, ns, sizeof(ns));
    Win32_NormalizePath(dst, nd, sizeof(nd));
    return VFS_MoveRecursive(ns, nd, &f, &d) ? 1 : 0;
}

/**
 *  파일이나 폴더의 속성 얻기(UTF-16 이름)
 *
 *  입력   : pathW (const W32_WCHAR*) - 이름 또는 경로(UTF-16)
 *  반환   : DWORD - 폴더이면 0x10, 파일이면 0x80. 없으면 0xFFFFFFFF
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetFileAttributesW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_WideToAscii(), w32_GetFileAttributesA()
 */
static DWORD WIN32_ABI w32_GetFileAttributesW(const W32_WCHAR* pathW)
{
    char path[512];
    if (!pathW) return W32_INVALID_FILE_ATTRIBUTES;
    Win32_WideToAscii(pathW, path, sizeof(path));
    return w32_GetFileAttributesA(path);
}

/**
 *  파일 지우기(UTF-16 이름)
 *
 *  입력   : pathW (const W32_WCHAR*) - 이름 또는 경로(UTF-16)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_WideToAscii(), w32_DeleteFileA()
 */
static W32_BOOL WIN32_ABI w32_DeleteFileW(const W32_WCHAR* pathW)
{
    char path[512];
    if (!pathW) return 0;
    Win32_WideToAscii(pathW, path, sizeof(path));
    return w32_DeleteFileA(path);
}

/**
 *  폴더 만들기(UTF-16 이름)
 *
 *  입력   : pathW (const W32_WCHAR*) - 이름 또는 경로(UTF-16)
 *           sec (void*) - 보안 설정
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_WideToAscii(), w32_CreateDirectoryA()
 */
static W32_BOOL WIN32_ABI w32_CreateDirectoryW(const W32_WCHAR* pathW, void* sec)
{
    char path[512];
    if (!pathW) return 0;
    Win32_WideToAscii(pathW, path, sizeof(path));
    return w32_CreateDirectoryA(path, sec);
}

/**
 *  폴더 지우기(UTF-16 이름)
 *
 *  입력   : pathW (const W32_WCHAR*) - 이름 또는 경로(UTF-16)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RemoveDirectoryW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_WideToAscii(), w32_RemoveDirectoryA()
 */
static W32_BOOL WIN32_ABI w32_RemoveDirectoryW(const W32_WCHAR* pathW)
{
    char path[512];
    if (!pathW) return 0;
    Win32_WideToAscii(pathW, path, sizeof(path));
    return w32_RemoveDirectoryA(path);
}

/**
 *  파일 복사(UTF-16 이름)
 *
 *  입력   : srcW (const W32_WCHAR*) - 원본 경로나 글자(UTF-16)
 *           dstW (const W32_WCHAR*) - 대상 경로(UTF-16)
 *           failIfExists (W32_BOOL) - 대상이 있으면 실패할지
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CopyFileW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_CopyFile2()
 *  호출하는 함수 : Win32_WideToAscii(), w32_CopyFileA()
 */
static W32_BOOL WIN32_ABI w32_CopyFileW(const W32_WCHAR* srcW, const W32_WCHAR* dstW,
                                        W32_BOOL failIfExists)
{
    char src[512], dst[512];
    if (!srcW || !dstW) return 0;
    Win32_WideToAscii(srcW, src, sizeof(src));
    Win32_WideToAscii(dstW, dst, sizeof(dst));
    return w32_CopyFileA(src, dst, failIfExists);
}

/**
 *  파일이나 폴더 옮기기(UTF-16 이름)
 *
 *  입력   : srcW (const W32_WCHAR*) - 원본 경로나 글자(UTF-16)
 *           dstW (const W32_WCHAR*) - 대상 경로(UTF-16)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_MoveFileW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_MoveFileExW()
 *  호출하는 함수 : Win32_WideToAscii(), w32_MoveFileA()
 */
static W32_BOOL WIN32_ABI w32_MoveFileW(const W32_WCHAR* srcW, const W32_WCHAR* dstW)
{
    char src[512], dst[512];
    if (!srcW || !dstW) return 0;
    Win32_WideToAscii(srcW, src, sizeof(src));
    Win32_WideToAscii(dstW, dst, sizeof(dst));
    return w32_MoveFileA(src, dst);
}

/**
 *  폴더 목록에서 모양에 맞는 다음 항목을 찾아 정보 채우기
 *
 *  기능   : 속성, 크기, 시각(ntfs 방식 100나노초 단위), 이름을 채운다.
 *  입력   : fn (WIN32_FIND*) - 찾기 상태. 다음 항목으로 넘어간다
 *  출력   : fn (WIN32_FIND*) - 찾기 상태. 다음 항목으로 넘어간다
 *           out (W32_FIND_DATAA*) - 찾은 파일의 정보
 *  반환   : BOOL - 찾았으면 TRUE, 더 없으면 FALSE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FindFirstFileA() → w32_fill_find_data()
 *  호출하는 곳 : w32_FindFirstFileA(), w32_FindNextFileA()
 *  호출하는 함수 : wildcard_match(), memset(), VFS_ToNtTime(), k_strncpy()
 */
static BOOL w32_fill_find_data(WIN32_FIND* fn, W32_FIND_DATAA* out)
{
    while (fn->index < fn->count)
    {
        VFS_DIRENTRY* e = &fn->entries[fn->index++];
        if (wildcard_match(fn->pattern, e->name))
        {
            memset(out, 0, sizeof(W32_FIND_DATAA));
            out->dwFileAttributes = e->isDir ? W32_FILE_ATTRIBUTE_DIRECTORY : W32_FILE_ATTRIBUTE_NORMAL;
            // [비트] 비트 10(FILE_ATTRIBUTE_REPARSE_POINT) : 다른 곳을 가리키는 연결(링크)이라는 표시
            if (e->isLink) out->dwFileAttributes |= 0x400;      // FILE_ATTRIBUTE_REPARSE_POINT
            out->nFileSizeLow = (DWORD)(e->size & 0xFFFFFFFFULL);
            out->nFileSizeHigh = (DWORD)(e->size >> 32);
            if (e->mtime)
            {
                QWORD t = VFS_ToNtTime(e->mtime);
                out->ftLastWriteTime.dwLowDateTime = (DWORD)t;
                // [비트] 비트 32 위쪽만 꺼낸다
                out->ftLastWriteTime.dwHighDateTime = (DWORD)(t >> 32);
                out->ftCreationTime = out->ftLastAccessTime = out->ftLastWriteTime;
            }
            k_strncpy(out->cFileName, e->name, sizeof(out->cFileName));
            return TRUE;
        }
    }
    return FALSE;
}

/**
 *  찾은 파일의 정보를 UTF-16 구조체로 바꾸기
 *
 *  입력   : src (const W32_FIND_DATAA*) - UTF-8 정보
 *  출력   : dst (W32_FIND_DATAW*) - UTF-16 정보
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FindFirstFileW() → w32_find_data_a_to_w()
 *  호출하는 곳 : w32_FindFirstFileW(), w32_FindNextFileW()
 *  호출하는 함수 : memset(), Win32_AsciiToWide()
 */
static void w32_find_data_a_to_w(const W32_FIND_DATAA* src, W32_FIND_DATAW* dst)
{
    memset(dst, 0, sizeof(*dst));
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

/**
 *  폴더에서 모양에 맞는 첫 파일 찾기
 *
 *  기능   : 폴더 목록 전체를 한 번에 읽어 두고, FindNextFile이 그 안에서 차례로 꺼낸다.
 *  입력   : lpSpec (const char*) - 찾을 모양(예: "C:\\*.txt")
 *  출력   : lpData (W32_FIND_DATAA*) - 찾은 파일의 정보
 *  반환   : W32_HANDLE - 찾기 핸들(0x1800~). 없으면 INVALID_HANDLE_VALUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FindFirstFileA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_FindFirstFileW()
 *  호출하는 함수 : Win32_GetCurrentProcess(), Win32_NormalizePath(), memset(), memcpy(), k_strncpy(), strcpy(), VFS_ListDirAll(), w32_fill_find_data(), FreeMemory()
 */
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
    memset(fn, 0, sizeof(WIN32_FIND));
    if (lastSlash >= 0)
    {
        memcpy(dir, norm, lastSlash + 1);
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

/**
 *  폴더에서 모양에 맞는 첫 파일 찾기(UTF-16)
 *
 *  입력   : specW (const W32_WCHAR*) - 찾을 모양
 *  출력   : dataW (W32_FIND_DATAW*) - 찾은 파일의 정보(UTF-16)
 *  반환   : W32_HANDLE - 찾기 핸들. 없으면 INVALID_HANDLE_VALUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FindFirstFileW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_FindFirstFileExW()
 *  호출하는 함수 : Win32_WideToAscii(), w32_FindFirstFileA(), w32_find_data_a_to_w()
 */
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

/**
 *  다음 파일 찾기
 *
 *  입력   : hFind (W32_HANDLE) - 찾기 핸들(FindFirstFile이 돌려준 값)
 *  출력   : lpData (W32_FIND_DATAA*) - 찾은 파일의 정보
 *  반환   : W32_BOOL - 찾았으면 1. 더 없으면 0(오류 번호 18)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FindNextFileA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_FindNextFileW()
 *  호출하는 함수 : Win32_GetCurrentProcess(), find_to_idx(), w32_fill_find_data()
 */
static W32_BOOL WIN32_ABI w32_FindNextFileA(W32_HANDLE hFind, W32_FIND_DATAA* lpData)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = find_to_idx(hFind);
    if (!pProc || idx < 0 || !pProc->finds[idx].used || !lpData) return 0;
    if (w32_fill_find_data(&pProc->finds[idx], lpData)) return 1;
    pProc->dwLastError = 18;                        // ERROR_NO_MORE_FILES
    return 0;
}

/**
 *  다음 파일 찾기(UTF-16)
 *
 *  입력   : hFind (W32_HANDLE) - 찾기 핸들(FindFirstFile이 돌려준 값)
 *  출력   : dataW (W32_FIND_DATAW*) - 찾은 파일의 정보(UTF-16)
 *  반환   : W32_BOOL - 찾았으면 1. 더 없으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FindNextFileW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_FindNextFileA(), w32_find_data_a_to_w()
 */
static W32_BOOL WIN32_ABI w32_FindNextFileW(W32_HANDLE hFind, W32_FIND_DATAW* dataW)
{
    if (!dataW) return 0;
    W32_FIND_DATAA dataA;
    if (!w32_FindNextFileA(hFind, &dataA)) return 0;
    w32_find_data_a_to_w(&dataA, dataW);
    return 1;
}

/**
 *  찾기 끝내기. 폴더 목록 메모리를 돌려준다
 *
 *  입력   : hFind (W32_HANDLE) - 찾기 핸들(FindFirstFile이 돌려준 값)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FindClose()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), find_to_idx(), FreeMemory()
 */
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

/**
 *  지금 폴더 얻기
 *
 *  입력   : nBufLen (DWORD) - 버퍼 크기(글자 수)
 *  출력   : lpBuf (char*) - 결과 글자를 받을 버퍼
 *  반환   : DWORD - 폴더 이름의 길이
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetCurrentDirectoryA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_GetCurrentDirectoryW()
 *  호출하는 함수 : Win32_GetCurrentProcess(), strlen(), k_strncpy()
 */
static DWORD WIN32_ABI w32_GetCurrentDirectoryA(DWORD nBufLen, char* lpBuf)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    const char* cd = (pProc && pProc->curDir[0]) ? pProc->curDir : "C:/";
    int len = (int)strlen(cd);
    if (lpBuf && nBufLen > 0) k_strncpy(lpBuf, cd, (int)nBufLen);
    return (DWORD)len;
}

/**
 *  지금 폴더 바꾸기
 *
 *  기능   : 폴더가 실제로 있는지는 확인하지 않는다.
 *  입력   : lpPath (const char*) - 파일 경로(UTF-8)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetCurrentDirectoryA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_SetCurrentDirectoryW()
 *  호출하는 함수 : Win32_GetCurrentProcess(), Win32_NormalizePath(), strlen()
 */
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

/**
 *  지금 폴더 얻기(UTF-16)
 *
 *  입력   : nBufLen (DWORD) - 버퍼 크기(글자 수)
 *  출력   : lpBuf (W32_WCHAR*) - 결과 글자(UTF-16)를 받을 버퍼
 *  반환   : DWORD - 폴더 이름의 길이. 버퍼가 모자라면 필요한 크기(끝의 0 포함)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetCurrentDirectoryW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_GetCurrentDirectoryA(), Win32_AsciiToWide()
 */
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

/**
 *  지금 폴더 바꾸기(UTF-16)
 *
 *  입력   : pathW (const W32_WCHAR*) - 이름 또는 경로(UTF-16)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetCurrentDirectoryW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_WideToAscii(), w32_SetCurrentDirectoryA()
 */
static W32_BOOL WIN32_ABI w32_SetCurrentDirectoryW(const W32_WCHAR* pathW)
{
    char path[256];
    if (!pathW) return 0;
    Win32_WideToAscii(pathW, path, sizeof(path));
    return w32_SetCurrentDirectoryA(path);
}

/**
 *  임시 폴더의 경로 얻기
 *
 *  입력   : nBufLen (DWORD) - 버퍼 크기(글자 수)
 *  출력   : lpBuf (char*) - 결과 글자를 받을 버퍼
 *  반환   : DWORD - 항상 3 ("C:/"의 길이)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetTempPathA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : k_strncpy()
 */
static DWORD WIN32_ABI w32_GetTempPathA(DWORD nBufLen, char* lpBuf)
{
    if (lpBuf && nBufLen > 0) k_strncpy(lpBuf, "C:/", (int)nBufLen);
    return 3;
}

/**
 *  실행 파일의 경로 얻기
 *
 *  입력   : hMod (W32_HMODULE) - 모듈(DLL 또는 프로그램) 핸들 (받기만 하고 쓰지 않는다)
 *           nSize (DWORD) - 버퍼 크기
 *  출력   : lpBuf (char*) - 결과 글자를 받을 버퍼
 *  반환   : DWORD - 경로의 길이
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetModuleFileNameA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_GetModuleFileNameW()
 *  호출하는 함수 : Win32_GetCurrentProcess(), k_strncpy(), strlen()
 */
static DWORD WIN32_ABI w32_GetModuleFileNameA(W32_HMODULE hMod, char* lpBuf, DWORD nSize)
{
    (void)hMod;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    const char* p = pProc ? pProc->exePath : "C:/app.exe";
    if (lpBuf && nSize > 0) k_strncpy(lpBuf, p, (int)nSize);
    return (DWORD)strlen(p);
}

/**
 *  기본 힙 핸들 얻기
 *
 *  기능   : 힙은 하나뿐이므로 정해진 값을 준다.
 *  입력   : 없음
 *  반환   : W32_HANDLE - 항상 H_HEAP_MAGIC(0x60000001)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetProcessHeap()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_HANDLE WIN32_ABI w32_GetProcessHeap(void) { return H_HEAP_MAGIC; }
static void w32_zero_mem_qword(void* dst, QWORD bytes);
/**
 *  64비트 프로그램의 큰 블록은 4GB 위쪽에서 준다. 32비트 프로그램은 그 주소를 쓸 수 없다
 *
 *  입력   : n (QWORD) - 바이트 수
 *  반환   : void* - 메모리 주소. 모자라면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_HeapAlloc() → w32_app_alloc()
 *  호출하는 곳 : w32_HeapAlloc(), w32_HeapReAlloc(), w32_VirtualAlloc(), w32_malloc(), w32_calloc()
 *  호출하는 함수 : Win32_GetCurrentProcess(), AllocateMemoryHigh(), AllocateMemory()
 */
static void* w32_app_alloc(QWORD n)
{
    if (n >= HIGHMEMORY_MIN_SIZE)
    {
        WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
        if (pProc && !pProc->wow64State) return AllocateMemoryHigh(n);
    }
    return AllocateMemory(n);
}
/**
 *  힙에서 메모리 얻기
 *
 *  입력   : h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *           f (DWORD) - 옵션. 0x08이면 0으로 채운다
 *           n (QWORD) - 바이트 수. 0이면 16바이트를 준다
 *  반환   : void* - 메모리 주소. 모자라면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_HeapAlloc()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_app_alloc(), w32_zero_mem_qword()
 */
static void* WIN32_ABI w32_HeapAlloc(W32_HANDLE h, DWORD f, QWORD n)
{
    (void)h; if (!n) n = 16;
    void* p = w32_app_alloc(n);
    // [비트] 비트 3(HEAP_ZERO_MEMORY)이 켜져 있으면 0으로 채운다
    if (p && (f & 0x08)) w32_zero_mem_qword(p, n);
    return p;
}
/**
 *  메모리 블록의 크기 바꾸기
 *
 *  기능   : 늘 새 블록을 얻어 옛 내용을 복사한 뒤 옛 블록을 돌려준다. 복사 함수의 크기가 int라서 1GB씩 나눠 복사한다.
 *  입력   : h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *           f (DWORD) - 옵션. 0x08이면 0으로 채운 뒤 복사한다
 *           m (void*) - 옛 메모리(NULL이면 새로 얻기만 한다)
 *           n (QWORD) - 새 크기
 *  반환   : void* - 새 메모리 주소. 모자라면 NULL이고 옛 블록은 그대로 남는다
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_HeapReAlloc()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_realloc(), w32_GlobalReAlloc()
 *  호출하는 함수 : w32_app_alloc(), w32_zero_mem_qword(), GetAllocatedBlockSize(), memcpy(), FreeMemory()
 */
static void* WIN32_ABI w32_HeapReAlloc(W32_HANDLE h, DWORD f, void* m, QWORD n)
{
    (void)h;
    QWORD req = n ? n : 16;
    void* p = w32_app_alloc(req);
    if (!p) return NULL;
    // [비트] 비트 3(HEAP_ZERO_MEMORY)이 켜져 있으면 0으로 채운다
    if (f & 0x08) w32_zero_mem_qword(p, req);
    if (m)
    {
        QWORD oldSz = GetAllocatedBlockSize(m);
        QWORD copySz = (oldSz > 0 && oldSz < req) ? oldSz : req;
        QWORD done, part;
        for (done = 0; done < copySz; done += part)
        {
            part = copySz - done > 0x40000000ULL ? 0x40000000ULL : copySz - done;
            memcpy((BYTE*)p + done, (BYTE*)m + done, (int)part);
        }
        FreeMemory(m);
    }
    return p;
}
/**
 *  힙 메모리 돌려주기
 *
 *  입력   : h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *           f (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           m (void*) - 메모리 블록
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_HeapFree()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : FreeMemory()
 */
static W32_BOOL WIN32_ABI w32_HeapFree(W32_HANDLE h, DWORD f, void* m) { (void)h;(void)f; if (m) FreeMemory(m); return 1; }
/**
 *  큰 메모리를 0으로 채우기
 *
 *  기능   : memset()의 크기가 int라서 16MB씩 나눠 채운다.
 *  입력   : bytes (QWORD) - 바이트 수
 *  출력   : dst (void*) - 채울 곳
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_HeapAlloc() → w32_zero_mem_qword()
 *  호출하는 곳 : w32_HeapAlloc(), w32_HeapReAlloc(), w32_VirtualAlloc(), w32_calloc(), Win32_SetupThreadTEB()
 *  호출하는 함수 : memset()
 */
static void w32_zero_mem_qword(void* dst, QWORD bytes)
{
    BYTE* p = (BYTE*)dst;
    while (bytes > 0)
    {
        QWORD chunk = (bytes > (16ULL * 1024ULL * 1024ULL)) ? (16ULL * 1024ULL * 1024ULL) : bytes;
        memset(p, 0, (int)chunk);
        p += chunk;
        bytes -= chunk;
    }
}

// jgrt.dll을 쓰는 프로그램은 VirtualAlloc 블록을 기록해 두고, 끝날 때 남은 것을 돌려준다
static MUTEX gs_vmemLock;
static BOOL  gs_vmemLockInit = FALSE;
/**
 *  VirtualAlloc 기록의 잠금 잡기. 처음 부를 때 잠금을 만든다
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_VirtualAlloc() → w32_vmem_note() → w32_vmem_lock()
 *  호출하는 곳 : w32_vmem_note(), Win32_LockShared()
 *  호출하는 함수 : InitializeMutex(), Lock()
 */
static void w32_vmem_lock(void)
{
    if (!gs_vmemLockInit) { InitializeMutex(&gs_vmemLock); gs_vmemLockInit = TRUE; }
    Lock(&gs_vmemLock);
}
/**
 *  VirtualAlloc으로 얻은 블록을 기록하거나 기록에서 지우기
 *
 *  기능   : jgrt.dll을 쓰는 프로그램만 기록한다. 프로그램이 돌려주지 않고 끝나면 이 기록을 보고 커널이 돌려준다.
 *  입력   : p (void*) - 블록의 주소
 *           add (BOOL) - TRUE이면 기록, FALSE이면 지우기
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_VirtualAlloc() → w32_vmem_note()
 *  호출하는 곳 : w32_VirtualAlloc(), w32_VirtualFree()
 *  호출하는 함수 : Win32_GetCurrentProcess(), w32_vmem_lock(), AllocateMemory(), memcpy(), FreeMemory(), Unlock()
 */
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
                    memcpy(v, pProc->vmem, pProc->vmemCount * (int)sizeof(void*));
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

/**
 *  여러 프로그램이 함께 쓰는 잠금을 한꺼번에 잡거나 놓기
 *
 *  기능   : 태스크를 강제로 끝내기 직전에 잡는다. 그 태스크가 이 잠금들 중 하나를 쥔 채로 사라져 다른 프로그램까지 멈추는 일을 막는다.
 *  입력   : lock (BOOL) - TRUE이면 잡고, FALSE이면 반대 순서로 놓는다
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : w32_lock_file_io(), w32_vmem_lock(), net_proto_tcp_lock(), WoW64_LockMedia(), Unlock()
 */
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

/**
 *  큰 메모리 얻기
 *
 *  기능   : 항상 0으로 채워 준다. 이미 예약한 주소에 "확정(commit)"만 하라는 호출이면 그 주소를 그대로 돌려준다. 실행할 코드를 담을
 *           메모리(pr의 0xF0 비트)는 4GB 아래에서 준다.
 *  입력   : a (void*) - 바라는 주소(NULL이면 아무 곳)
 *           n (QWORD) - 바이트 수
 *           t (DWORD) - 종류. 0x1000 확정, 0x2000 예약
 *           pr (DWORD) - 보호 방식(PAGE_…)
 *  반환   : void* - 메모리 주소. 모자라면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_VirtualAlloc()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : AllocateMemory(), w32_app_alloc(), w32_zero_mem_qword(), w32_vmem_note()
 */
static void* WIN32_ABI w32_VirtualAlloc(void* a, QWORD n, DWORD t, DWORD pr)
{
    if (!n) n = 4096;
    // [비트] 종류의 비트 12(MEM_COMMIT)만 켜지고 비트 13(MEM_RESERVE)이 꺼져 있으면 이미 예약한 메모리를 확정만 하라는 뜻이다
    if (a != NULL && (t & 0x3000U) == 0x1000U)
        return a;
    // 원하는 주소가 있거나 실행할 코드이면 프로그램 가까이(4GB 아래)에 둔다
    // [비트] 보호 방식의 비트 4~7(PAGE_EXECUTE…)이 하나라도 켜져 있으면 실행할 코드이므로 4GB 아래에서 준다
    void* p = (a != NULL || (pr & 0xF0U)) ? AllocateMemory(n) : w32_app_alloc(n);
    if (p) { w32_zero_mem_qword(p, n); w32_vmem_note(p, TRUE); }
    return p;
}
/**
 *  VirtualAlloc으로 얻은 메모리 돌려주기
 *
 *  입력   : a (void*) - 메모리 주소
 *           n (QWORD) - 바이트 수 (받기만 하고 쓰지 않는다)
 *           t (DWORD) - 0x8000(MEM_RELEASE)일 때만 돌려준다. 확정 취소(0x4000)는 아무 일도 하지 않는다
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_VirtualFree()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_vmem_note(), FreeMemory()
 */
static W32_BOOL WIN32_ABI w32_VirtualFree(void* a, QWORD n, DWORD t)
{
    (void)n;
    // [비트] 비트 15(MEM_RELEASE)가 켜져 있을 때만 실제로 돌려준다
    if (a && (t == 0 || (t & 0x8000U))) { w32_vmem_note(a, FALSE); FreeMemory(a); }
    return 1;
}
/**
 *  전역 메모리 얻기
 *
 *  입력   : f (W32_UINT) - 옵션. 0x40이면 0으로 채운다
 *           n (QWORD) - 바이트 수
 *  반환   : void* - 메모리 주소(핸들과 같다). 모자라면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GlobalAlloc()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : AllocateMemory(), memset()
 */
static void* WIN32_ABI w32_GlobalAlloc(W32_UINT f, QWORD n)
{
    void* p = AllocateMemory(n ? n : 16);
    // [비트] 비트 6(GMEM_ZEROINIT)이 켜져 있으면 0으로 채운다
    if (p && (f & 0x40)) memset(p, 0, (int)(n ? n : 16));
    return p;
}
/**
 *  전역 메모리 돌려주기
 *
 *  입력   : m (void*) - 메모리 블록
 *  반환   : void* - 항상 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GlobalFree()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : FreeMemory()
 */
static void* WIN32_ABI w32_GlobalFree(void* m) { if (m) FreeMemory(m); return NULL; }

/**
 *  켜진 뒤 지난 시간 얻기
 *
 *  기능   : Time / System Info / TLS / Startup
 *  입력   : 없음
 *  반환   : DWORD - 밀리초(32비트라서 약 49.7일마다 0으로 돌아간다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetTickCount()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : GetTickCount()
 */
static DWORD WIN32_ABI w32_GetTickCount(void)   { return (DWORD)GetTickCount(); }
/**
 *  켜진 뒤 지난 시간 얻기(64비트)
 *
 *  입력   : 없음
 *  반환   : QWORD - 밀리초
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetTickCount64()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : GetTickCount()
 */
static QWORD WIN32_ABI w32_GetTickCount64(void) { return GetTickCount(); }
/**
 *  지금 스레드를 잠시 쉬게 하기
 *
 *  입력   : dwMs (DWORD) - 기다릴 시간(밀리초). 0xFFFFFFFF이면 끝없이 기다린다
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_Sleep()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Sleep()
 */
static void  WIN32_ABI w32_Sleep(DWORD dwMs)    { Sleep(dwMs); }

/**
 *  지금 날짜와 시각 얻기
 *
 *  기능   : 메인보드 시계(RTC)를 읽는다.
 *  입력   : 없음
 *  출력   : lpTime (W32_SYSTEMTIME*) - 연, 월, 일, 요일, 시, 분, 초, 밀리초
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetLocalTime()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : memset(), ReadRTCDate(), ReadRTCTime(), GetTickCount()
 */
static void WIN32_ABI w32_GetLocalTime(W32_SYSTEMTIME* lpTime)
{
    if (!lpTime) return;
    memset(lpTime, 0, sizeof(W32_SYSTEMTIME));
    WORD y = 2026; BYTE mo = 1, d = 1, dow = 0, h = 0, mi = 0, s = 0;
    ReadRTCDate(&y, &mo, &d, &dow); ReadRTCTime(&h, &mi, &s);
    lpTime->wYear = y; lpTime->wMonth = mo; lpTime->wDay = d; lpTime->wDayOfWeek = dow;
    lpTime->wHour = h; lpTime->wMinute = mi; lpTime->wSecond = s;
    lpTime->wMilliseconds = (WORD)(GetTickCount() % 1000);
}

/**
 *  정밀 시계 값 얻기
 *
 *  기능   : 실제로는 밀리초 시계에 1000을 곱한 것이다.
 *  입력   : 없음
 *  출력   : c (QWORD*) - 마이크로초 단위의 값
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_QueryPerformanceCounter()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : GetTickCount()
 */
static W32_BOOL WIN32_ABI w32_QueryPerformanceCounter(QWORD* c) { if (c) *c = GetTickCount() * 1000ULL; return 1; }
/**
 *  정밀 시계의 1초당 값 얻기
 *
 *  입력   : 없음
 *  출력   : f (QWORD*) - 1,000,000
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_QueryPerformanceFrequency()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_QueryPerformanceFrequency(QWORD* f) { if (f) *f = 1000000ULL; return 1; }

/**
 *  시작 정보 얻기. 표준 핸들 3개만 채운다
 *
 *  입력   : 없음
 *  출력   : si (W32_STARTUPINFOA*) - 시작 정보
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetStartupInfoA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : memset()
 */
static void WIN32_ABI w32_GetStartupInfoA(W32_STARTUPINFOA* si)
{
    if (!si) return;
    memset(si, 0, sizeof(W32_STARTUPINFOA));
    si->cb = sizeof(W32_STARTUPINFOA);
    si->hStdInput = (W32_HANDLE)1; si->hStdOutput = (W32_HANDLE)2; si->hStdError = (W32_HANDLE)3;
}

/**
 *  Windows 버전 얻기. Windows 10(빌드 19045)이라고 답한다
 *
 *  입력   : 없음
 *  출력   : vi (W32_OSVERSIONINFOA*) - 버전 정보
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetVersionExA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : k_strncpy()
 */
static W32_BOOL WIN32_ABI w32_GetVersionExA(W32_OSVERSIONINFOA* vi)
{
    if (!vi) return 0;
    vi->dwMajorVersion = 10; vi->dwMinorVersion = 0; vi->dwBuildNumber = 19045; vi->dwPlatformId = 2;
    k_strncpy(vi->szCSDVersion, "JG OS Win32", sizeof(vi->szCSDVersion));
    return 1;
}

/**
 *  CPU 수, 쪽 크기 등 얻기
 *
 *  입력   : 없음
 *  출력   : si (W32_SYSTEM_INFO*) - 시스템 정보
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetSystemInfo()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : memset(), GetOnlineProcessorCount()
 */
static void WIN32_ABI w32_GetSystemInfo(W32_SYSTEM_INFO* si)
{
    if (!si) return;
    memset(si, 0, sizeof(W32_SYSTEM_INFO));
    si->wProcessorArchitecture = 9; // PROCESSOR_ARCHITECTURE_AMD64
    si->dwPageSize = 4096;
    int online = GetOnlineProcessorCount();
    si->dwNumberOfProcessors = (DWORD)(online > 0 ? online : 1);
    si->dwAllocationGranularity = 65536;
    si->lpMinimumApplicationAddress = (void*)0x10000ULL;
    si->lpMaximumApplicationAddress = (void*)0x7FFFFFFF0000ULL;
}

/**
 *  디버거가 붙어 있는지 묻기
 *
 *  입력   : 없음
 *  반환   : W32_BOOL - 항상 0 (늘 실패 또는 아니라고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_IsDebuggerPresent()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_IsDebuggerPresent(void) { return 0; }

/**
 *  스레드별 저장소(TLS) 칸 하나 얻기
 *
 *  기능   : 이 구현의 값은 스레드가 아니라 프로그램마다 하나다(모든 스레드가 같은 값을 본다). jgrt.dll은 자기 것을 따로 쓴다.
 *  입력   : 없음
 *  반환   : DWORD - 칸 번호. 자리가 없으면 0xFFFFFFFF
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_TlsAlloc()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static DWORD WIN32_ABI w32_TlsAlloc(void)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return 0xFFFFFFFFU;
    int i;
    for (i = 0; i < WIN32_MAX_TLS; i++)
        if (!pProc->tlsUsed[i]) { pProc->tlsUsed[i] = TRUE; pProc->tlsValues[i] = NULL; return (DWORD)i; }
    return 0xFFFFFFFFU;
}
/**
 *  TLS 칸의 값 읽기
 *
 *  입력   : idx (DWORD) - 칸 번호
 *  반환   : void* - 저장한 값. 얻지 않은 칸이면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_TlsGetValue()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static void* WIN32_ABI w32_TlsGetValue(DWORD idx)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    return (pProc && idx < WIN32_MAX_TLS && pProc->tlsUsed[idx]) ? pProc->tlsValues[idx] : NULL;
}
/**
 *  TLS 칸에 값 쓰기
 *
 *  입력   : idx (DWORD) - 칸 번호
 *           val (void*) - 저장할 값
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_TlsSetValue()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static W32_BOOL WIN32_ABI w32_TlsSetValue(DWORD idx, void* val)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || idx >= WIN32_MAX_TLS) return 0;
    pProc->tlsValues[idx] = val; return 1;
}
/**
 *  TLS 칸 돌려주기
 *
 *  입력   : idx (DWORD) - 칸 번호
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_TlsFree()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static W32_BOOL WIN32_ABI w32_TlsFree(DWORD idx)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (pProc && idx < WIN32_MAX_TLS) pProc->tlsUsed[idx] = FALSE;
    return 1;
}

/**
 *  지금 실행 중인 태스크의 ID 얻기
 *
 *  기능   : 코어가 바뀌지 않도록 인터럽트를 잠깐 끄고 읽는다.
 *  입력   : 없음
 *  반환   : QWORD - 태스크 ID
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_EnterCritSec() → w32_current_task_id()
 *  호출하는 곳 : w32_EnterCritSec(), w32_TryEnterCritSec(), w32_LeaveCritSec(), w32_GetCurrentThreadId(), w32_ExitThread(), w32_TerminateThread(), w32_CreateMutexA(), sync_try_acquire() 외 2곳
 *  호출하는 함수 : SetInterruptFlag(), GetRunningTask(), GetAPICID()
 */
static QWORD w32_current_task_id(void)
{
    BOOL bPrevInt = SetInterruptFlag(FALSE);
    TCB* task = GetRunningTask(GetAPICID());
    QWORD tid = task ? task->stLink.qwID : 0;
    SetInterruptFlag(bPrevInt);
    return tid;
}

/**
 *  임계 구역 준비
 *
 *  기능   : 구조체의 배치 : +8 잠금 상태(-1 비어 있음), +12 같은 스레드가 잡은 횟수, +16 가진 태스크의 ID.
 *  입력   : cs (void*) - 임계 구역. 0으로 채우고 잠금 상태를 -1로 한다
 *  출력   : cs (void*) - 임계 구역. 0으로 채우고 잠금 상태를 -1로 한다
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_InitCritSec()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_InitCritSecAndSpin()
 *  호출하는 함수 : memset()
 */
static void WIN32_ABI w32_InitCritSec(void* cs)
{
    if (!cs) return;
    // Windows x64 CRITICAL_SECTION: LockCount at byte 8, recursion at 12,
    // OwningThread at 16. -1 means unowned.
    memset(cs, 0, 40);
    *(volatile int*)((BYTE*)cs + 8) = -1;
}

/**
 *  임계 구역을 한 번 시도해서 잡기
 *
 *  기능   : 이미 자기가 가지고 있으면 횟수만 늘린다. 아니면 잠금 상태를 -1에서 0으로 원자적으로 바꾼다.
 *  입력   : cs (void*) - 임계 구역(CRITICAL_SECTION) 구조체
 *           tid (QWORD) - 자기 태스크의 ID
 *  반환   : W32_BOOL - 잡았으면 1, 다른 스레드가 가지고 있으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_EnterCritSec() → w32_try_enter_critsec()
 *  호출하는 곳 : w32_EnterCritSec(), w32_TryEnterCritSec()
 */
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

/**
 *  임계 구역 잡기
 *
 *  기능   : 잡힐 때까지 되풀이한다. 처음 256번은 PAUSE로 짧게 기다리고, 그다음부터는 CPU를 다른 태스크에 넘긴다.
 *  입력   : cs (void*) - 임계 구역(CRITICAL_SECTION) 구조체
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_EnterCritSec()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_current_task_id(), w32_try_enter_critsec(), Schedule()
 */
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

/**
 *  임계 구역을 기다리지 않고 잡아 보기
 *
 *  입력   : cs (void*) - 임계 구역(CRITICAL_SECTION) 구조체
 *  반환   : W32_BOOL - 잡았으면 1, 아니면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_TryEnterCritSec()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_try_enter_critsec(), w32_current_task_id()
 */
static W32_BOOL WIN32_ABI w32_TryEnterCritSec(void* cs)
{
    return w32_try_enter_critsec(cs, w32_current_task_id());
}

/**
 *  임계 구역 놓기
 *
 *  기능   : 여러 번 잡았으면 횟수만 줄이고, 마지막이면 주인을 지운 뒤 잠금 상태를 -1로 되돌린다. 주인이 아니면 아무 일도 하지 않는다.
 *  입력   : cs (void*) - 임계 구역(CRITICAL_SECTION) 구조체
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_LeaveCritSec()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_current_task_id()
 */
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

/**
 *  임계 구역 준비(되풀이 횟수 지정)
 *
 *  입력   : cs (void*) - 임계 구역(CRITICAL_SECTION) 구조체
 *           spin (DWORD) - 되풀이 횟수 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - cs가 있으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_InitCritSecAndSpin()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_InitCritSecEx()
 *  호출하는 함수 : w32_InitCritSec()
 */
static W32_BOOL WIN32_ABI w32_InitCritSecAndSpin(void* cs, DWORD spin)
{
    (void)spin;
    w32_InitCritSec(cs);
    return cs ? 1 : 0;
}

/**
 *  임계 구역 준비(확장)
 *
 *  입력   : cs (void*) - 임계 구역(CRITICAL_SECTION) 구조체
 *           spin (DWORD) - 되풀이 횟수
 *           flags (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - cs가 있으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_InitCritSecEx()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_InitCritSecAndSpin()
 */
static W32_BOOL WIN32_ABI w32_InitCritSecEx(void* cs, DWORD spin, DWORD flags)
{
    (void)flags;
    return w32_InitCritSecAndSpin(cs, spin);
}

/**
 *  임계 구역 없애기. 돌려줄 것이 없다
 *
 *  입력   : cs (void*) - 임계 구역(CRITICAL_SECTION) 구조체 (받기만 하고 쓰지 않는다)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteCritSec()
 *  등록된 표 : gs_vWin32Exports
 */
static void WIN32_ABI w32_DeleteCritSec(void* cs)
{
    (void)cs;
}

/**
 *  8비트 글자(UTF-8)를 UTF-16으로 바꾸기
 *
 *  기능   : 코드 페이지에 상관없이 항상 UTF-8로 읽는다. 읽을 수 없는 바이트는 '?'가 된다.
 *  입력   : cp (W32_UINT) - 코드 페이지 번호 (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           src (const char*) - 원본 글자
 *           cchSrc (int) - 원본 글자 수. 음수이면 0으로 끝나는 글자
 *           cchDst (int) - 결과 버퍼의 글자 수. 0이면 필요한 크기만 알려 준다
 *  출력   : dst (W32_WCHAR*) - 결과 버퍼(UTF-16)
 *  반환   : int - 만든 글자 수(cchDst가 0이면 필요한 글자 수). 버퍼가 모자라면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_MultiByteToWideChar()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strlen()
 */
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
        // [비트] UTF-8 2바이트 글자 : 첫 바이트 110xxxxx, 다음 바이트 10xxxxxx
        else if ((b0 & 0xE0u) == 0xC0u && si + 1 < srcLen && ((BYTE)src[si + 1] & 0xC0u) == 0x80u)
        {
            cpVal = ((DWORD)(b0 & 0x1Fu) << 6) | (DWORD)((BYTE)src[si + 1] & 0x3Fu);
            adv = 2;
        }
        // [비트] UTF-8 3바이트 글자 : 첫 바이트 1110xxxx, 나머지 10xxxxxx 두 개
        else if ((b0 & 0xF0u) == 0xE0u && si + 2 < srcLen &&
                 ((BYTE)src[si + 1] & 0xC0u) == 0x80u && ((BYTE)src[si + 2] & 0xC0u) == 0x80u)
        {
            cpVal = ((DWORD)(b0 & 0x0Fu) << 12) |
                    // [비트] 아래 6비트만 쓴다, 6비트 올린다 (64를 곱한 값)
                    ((DWORD)((BYTE)src[si + 1] & 0x3Fu) << 6) |
                    // [비트] 아래 6비트만 쓴다
                    (DWORD)((BYTE)src[si + 2] & 0x3Fu);
            adv = 3;
        }
        // [비트] UTF-8 4바이트 글자 : 첫 바이트 11110xxx, 나머지 10xxxxxx 세 개
        else if ((b0 & 0xF8u) == 0xF0u && si + 3 < srcLen &&
                 ((BYTE)src[si + 1] & 0xC0u) == 0x80u && ((BYTE)src[si + 2] & 0xC0u) == 0x80u &&
                 ((BYTE)src[si + 3] & 0xC0u) == 0x80u)
        {
            // [비트] 아래 3비트만 쓴다, 18비트 올린다 (2의 18제곱을 곱한 값)
            cpVal = ((DWORD)(b0 & 0x07u) << 18) |
                    // [비트] 아래 6비트만 쓴다, 12비트 올린다 (4KB를 곱한 값)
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
                // [비트] 0xFFFF를 넘는 글자는 20비트를 10비트씩 나눠 대리 쌍 두 칸에 싣는다
                dst[out] = (W32_WCHAR)(0xD800u + (v >> 10));
                dst[out + 1] = (W32_WCHAR)(0xDC00u + (v & 0x3FFu));
            }
            out += 2;
        }
    }
    return out;
}

/**
 *  UTF-16 글자를 UTF-8로 바꾸기
 *
 *  입력   : cp (W32_UINT) - 코드 페이지 번호 (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           src (const W32_WCHAR*) - 원본 글자(UTF-16)
 *           cchSrc (int) - 원본 글자 수. 음수이면 0으로 끝나는 글자
 *           cchDst (int) - 결과 버퍼의 글자 수. 0이면 필요한 크기만 알려 준다
 *           def (const char*) - 바꿀 수 없는 글자 대신 쓸 글자 (받기만 하고 쓰지 않는다)
 *  출력   : dst (char*) - 결과 버퍼
 *           usedDef (W32_BOOL*) - 대신 쓴 글자가 있었는지(항상 0)
 *  반환   : int - 만든 바이트 수(cchDst가 0이면 필요한 수). 버퍼가 모자라면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WideCharToMultiByte()
 *  등록된 표 : gs_vWin32Exports
 */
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
            // [비트] 대리 쌍 두 칸의 아래 10비트씩을 합치고 0x10000을 더해 원래 글자 번호를 얻는다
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
                // [비트] UTF-8 2바이트로 만들기 : 110xxxxx 10xxxxxx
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
                // [비트] UTF-8 3바이트로 만들기 : 1110xxxx 10xxxxxx 10xxxxxx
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
                // [비트] UTF-8 4바이트로 만들기 : 11110xxx 10xxxxxx 10xxxxxx 10xxxxxx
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

/**
 *  명령줄 얻기
 *
 *  입력   : 없음
 *  반환   : const char* - 명령줄 글자
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetCommandLineA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static const char* WIN32_ABI w32_GetCommandLineA(void)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    return pProc ? pProc->cmdLine : "";
}
/**
 *  명령줄 얻기(UTF-16)
 *
 *  입력   : 없음
 *  반환   : const W32_WCHAR* - 명령줄 글자
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetCommandLineW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static const W32_WCHAR* WIN32_ABI w32_GetCommandLineW(void)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    return pProc ? pProc->cmdLineW : NULL;
}

/**
 *  올라와 있는 모듈의 핸들 얻기
 *
 *  기능   : 프로그램이 올린 DLL, 커널이 대신하는 DLL, jgrt.dll이 대신하는 DLL 차례로 찾는다.
 *  입력   : lpName (const char*) - 모듈 이름. NULL이면 프로그램 자신
 *  반환   : W32_HMODULE - 모듈 핸들. 없으면 NULL(오류 번호 126)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetModuleHandleA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_GetModuleHandleW()
 *  호출하는 함수 : Win32_GetCurrentProcess(), w32_normalize_module_name(), k_stricmp(), w32_get_builtin_module(), Win32_IsJgrtName()
 */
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
/**
 *  올라와 있는 모듈의 핸들 얻기(UTF-16 이름)
 *
 *  입력   : lpName (const W32_WCHAR*) - 모듈 이름. NULL이면 프로그램 자신
 *  반환   : W32_HMODULE - 모듈 핸들. 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetModuleHandleW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_GetModuleHandleExW()
 *  호출하는 함수 : w32_GetModuleHandleA(), Win32_WideToAscii()
 */
static W32_HMODULE WIN32_ABI w32_GetModuleHandleW(const W32_WCHAR* lpName)
{
    if (!lpName) return w32_GetModuleHandleA(NULL);
    char buf[128];
    Win32_WideToAscii(lpName, buf, sizeof(buf));
    return w32_GetModuleHandleA(buf);
}

/**
 *  DLL 올리기
 *
 *  기능   : 커널이 대신하는 DLL이면 가짜 핸들을, 아니면 파일을 찾아 올린 뒤 그 주소를 준다.
 *  입력   : lpLib (const char*) - DLL 이름이나 경로
 *  반환   : W32_HMODULE - 모듈 핸들. 못 올렸으면 NULL(오류 번호 126)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_LoadLibraryA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_LoadLibraryW(), w32_LoadLibraryExA()
 *  호출하는 함수 : Win32_GetCurrentProcess(), w32_normalize_module_name(), w32_get_builtin_module(), Win32_IsJgrtName(), Win32_LoadExternalDLL()
 */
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
/**
 *  DLL 올리기(UTF-16 이름)
 *
 *  입력   : lpLibW (const W32_WCHAR*) - DLL 이름이나 경로
 *  반환   : W32_HMODULE - 모듈 핸들. 못 올렸으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_LoadLibraryW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_LoadLibraryExW()
 *  호출하는 함수 : w32_LoadLibraryA(), Win32_WideToAscii()
 */
static W32_HMODULE WIN32_ABI w32_LoadLibraryW(const W32_WCHAR* lpLibW)
{
    if (!lpLibW) return w32_LoadLibraryA(NULL);
    char buf[128];
    Win32_WideToAscii(lpLibW, buf, sizeof(buf));
    return w32_LoadLibraryA(buf);
}

/**
 *  모듈에서 함수 주소 찾기
 *
 *  기능   : 커널이 대신하는 DLL이면 jgrt.dll → 커널 표 차례로, 올린 DLL이면 그 내보내기 표에서 찾는다.
 *  입력   : hMod (W32_HMODULE) - 모듈(DLL 또는 프로그램) 핸들
 *           lpProcName (const char*) - 함수 이름. 값이 0xFFFF 이하이면 이름이 아니라 번호다
 *  반환   : void* - 함수 주소. 없으면 NULL(오류 번호 127)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetProcAddress()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), w32_get_builtin_name_from_handle(), Win32_LookupJgrt(), Win32_ResolveImport(), Win32_IsMissingImport(), Win32_LookupPEExportOrdinal(), Win32_LookupPEExport()
 */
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

/**
 *  마지막 오류 번호 얻기
 *
 *  입력   : 없음
 *  반환   : DWORD - 오류 번호(프로그램마다 하나)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetLastError()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static DWORD WIN32_ABI w32_GetLastError(void) { WIN32_PROCESS* p = Win32_GetCurrentProcess(); return p ? p->dwLastError : 0; }
/**
 *  마지막 오류 번호 적기
 *
 *  입력   : e (DWORD) - 오류 번호
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetLastError()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static void  WIN32_ABI w32_SetLastError(DWORD e) { WIN32_PROCESS* p = Win32_GetCurrentProcess(); if (p) p->dwLastError = e; }
/**
 *  지금 프로그램의 번호 얻기
 *
 *  입력   : 없음
 *  반환   : DWORD - 주 태스크 ID의 아래 32비트
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetCurrentProcessId()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
// [비트] 비트 31~0 가운데 켜진 것이 있는지 확인한다
static DWORD WIN32_ABI w32_GetCurrentProcessId(void) { WIN32_PROCESS* p = Win32_GetCurrentProcess(); return p ? (DWORD)(p->qwTaskID & 0xFFFFFFFFULL) : 1; }
/**
 *  지금 스레드의 번호 얻기
 *
 *  입력   : 없음
 *  반환   : DWORD - 태스크 ID의 아래 32비트
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetCurrentThreadId()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_current_task_id()
 */
// [비트] 아래 32비트만 쓴다
static DWORD WIN32_ABI w32_GetCurrentThreadId(void) { return (DWORD)(w32_current_task_id() & 0xFFFFFFFFULL); }
/**
 *  디버그 글자 출력. 콘솔에 쓴다
 *
 *  입력   : s (const char*) - 글자(0으로 끝남)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_OutputDebugStringA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_OutputDebugStringW()
 *  호출하는 함수 : Win32_ConsoleWrite(), Win32_GetCurrentProcess(), strlen()
 */
static void  WIN32_ABI w32_OutputDebugStringA(const char* s) { if (s) Win32_ConsoleWrite(Win32_GetCurrentProcess(), s, (DWORD)strlen(s)); }

/**
 *  프로그램 끝내기
 *
 *  기능   : 콘솔 창이 있으면 끝났다는 글을 보이고 창이 닫히기를 기다린 뒤, 쓰던 것을 모두 돌려주고 태스크를 끝낸다. 돌아오지 않는다.
 *  입력   : uExitCode (W32_UINT) - 종료 코드
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ExitProcess()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_exit(), w32_TerminateProcess()
 *  호출하는 함수 : Win32_GetCurrentProcess(), sprintf(), Win32_ConsoleWrite(), strlen(), ReceiveEventFromWindowQueue(), Sleep(), Win32_CleanupProcess(), ExitTask()
 */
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
            sprintf(footer, "\n[Process exited (code %d) - Close window or press ESC]\n", (int)uExitCode);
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

/**
 *  글자 수 세기
 *
 *  입력   : s (const char*) - 글자(0으로 끝남)
 *  반환   : int - 길이. NULL이면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_lstrlenA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strlen()
 */
static int   WIN32_ABI w32_lstrlenA(const char* s) { return s ? (int)strlen(s) : 0; }
/**
 *  UTF-16 글자 수 세기
 *
 *  입력   : s (const W32_WCHAR*) - 글자(UTF-16)
 *  반환   : int - 길이. NULL이면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_lstrlenW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_GetLongPathNameW(), w32_CompareStringW(), w32_LCMapStringW(), w32_GetStringTypeW()
 */
static int   WIN32_ABI w32_lstrlenW(const W32_WCHAR* s) { int n = 0; if (s) while (s[n]) n++; return n; }
/**
 *  글자 복사
 *
 *  입력   : s (const char*) - 글자(0으로 끝남)
 *  출력   : d (char*) - 결과 버퍼
 *  반환   : char* - d
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_lstrcpyA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strcpy()
 */
static char* WIN32_ABI w32_lstrcpyA(char* d, const char* s) { return strcpy(d, s); }
/**
 *  글자 뒤에 이어 붙이기
 *
 *  입력   : d (char*) - 앞 글자. 뒤에 s가 붙는다
 *           s (const char*) - 글자(0으로 끝남)
 *  출력   : d (char*) - 앞 글자. 뒤에 s가 붙는다
 *  반환   : char* - d
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_lstrcatA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strcat()
 */
static char* WIN32_ABI w32_lstrcatA(char* d, const char* s) { return strcat(d, s); }
/**
 *  두 글자 비교
 *
 *  입력   : a (const char*) - 첫 번째 글자
 *           b (const char*) - 두 번째 글자
 *  반환   : int - 같으면 0, 다르면 0이 아닌 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_lstrcmpA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strcmp()
 */
static int   WIN32_ABI w32_lstrcmpA(const char* a, const char* b) { return strcmp(a, b); }
/**
 *  메모리를 0으로 채우기
 *
 *  입력   : n (QWORD) - 바이트 수
 *  출력   : d (void*) - 복사하거나 채울 곳
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RtlZeroMemory()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : memset()
 */
static void  WIN32_ABI w32_RtlZeroMemory(void* d, QWORD n) { memset(d, 0, (int)n); }
/**
 *  겹쳐도 되는 메모리 복사
 *
 *  기능   : 대상이 원본보다 뒤에 있으면 끝에서부터 한 바이트씩 복사한다.
 *  입력   : s (const void*) - 원본 주소
 *           n (QWORD) - 바이트 수
 *  출력   : d (void*) - 복사하거나 채울 곳
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RtlMoveMemory()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_memmove()
 *  호출하는 함수 : memcpy()
 */
static void  WIN32_ABI w32_RtlMoveMemory(void* d, const void* s, QWORD n)
{
    BYTE* bd = (BYTE*)d; const BYTE* bs = (const BYTE*)s;
    if (bd < bs) memcpy(bd, bs, (int)n);
    else if (bd > bs) { while (n--) bd[n] = bs[n]; }
}

// ============================================================================
// MSVCRT.DLL — Full Stdio FILE*, Stdlib, Strings, Math/Random/Sort
// ============================================================================
/**
 *  서식 글자를 콘솔에 출력
 *
 *  기능   : 한 번에 1023바이트까지 나간다.
 *  입력   : fmt (const char*) - 서식 글자
 *           ... (가변 인자) - 서식에 넣을 값들
 *  반환   : int - 출력한 글자 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_printf()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_vformat(), Win32_ConsoleWrite(), Win32_GetCurrentProcess()
 */
static int WIN32_ABI w32_printf(const char* fmt, ...)
{
    char buf[1024]; __builtin_ms_va_list ap; __builtin_ms_va_start(ap, fmt);
    int n = w32_vformat(buf, sizeof(buf), fmt, ap); __builtin_ms_va_end(ap);
    Win32_ConsoleWrite(Win32_GetCurrentProcess(), buf, (DWORD)n);
    return n;
}
/**
 *  서식 글자를 버퍼에 만들기(최대 2047바이트)
 *
 *  입력   : fmt (const char*) - 서식 글자
 *           ... (가변 인자) - 서식에 넣을 값들
 *  출력   : dst (char*) - 결과 버퍼
 *  반환   : int - 쓴 글자 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_sprintf()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_vformat()
 */
static int WIN32_ABI w32_sprintf(char* dst, const char* fmt, ...)
{
    __builtin_ms_va_list ap; __builtin_ms_va_start(ap, fmt);
    int n = w32_vformat(dst, 2048, fmt, ap); __builtin_ms_va_end(ap);
    return n;
}
/**
 *  서식 글자를 정해진 크기 안에서 만들기
 *
 *  입력   : maxLen (QWORD) - 결과 버퍼의 크기
 *           fmt (const char*) - 서식 글자
 *           ... (가변 인자) - 서식에 넣을 값들
 *  출력   : dst (char*) - 결과 버퍼
 *  반환   : int - 쓴 글자 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_snprintf()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_vformat()
 */
static int WIN32_ABI w32_snprintf(char* dst, QWORD maxLen, const char* fmt, ...)
{
    __builtin_ms_va_list ap; __builtin_ms_va_start(ap, fmt);
    int n = w32_vformat(dst, (int)maxLen, fmt, ap); __builtin_ms_va_end(ap);
    return n;
}
/**
 *  글자 한 줄 출력(줄바꿈을 붙인다)
 *
 *  입력   : s (const char*) - 글자(0으로 끝남)
 *  반환   : int - 항상 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_puts()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), Win32_ConsoleWrite(), strlen()
 */
static int WIN32_ABI w32_puts(const char* s)
{
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    if (s) Win32_ConsoleWrite(p, s, (DWORD)strlen(s));
    Win32_ConsoleWrite(p, "\n", 1); return 1;
}
/**
 *  글자 하나 출력
 *
 *  입력   : c (int) - 글자 하나
 *  반환   : int - 출력한 글자
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_putchar()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_ConsoleWrite(), Win32_GetCurrentProcess()
 */
static int WIN32_ABI w32_putchar(int c)
{
    char ch = (char)c; Win32_ConsoleWrite(Win32_GetCurrentProcess(), &ch, 1); return c;
}

/**
 *  C 언어 방식으로 파일 열기
 *
 *  기능   : FILE 구조체 없이 파일 핸들을 그대로 돌려준다.
 *  입력   : path (const char*) - 파일 경로
 *           mode (const char*) - "r" 읽기, "w" 새로 쓰기, "a" 뒤에 붙이기, "+" 읽고 쓰기
 *  반환   : void* - 파일 핸들. 못 열었으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_fopen()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strchr(), w32_CreateFileA(), w32_SetFilePointer()
 */
static void* WIN32_ABI w32_fopen(const char* path, const char* mode)
{
    if (!path || !mode) return NULL;
    DWORD acc = W32_GENERIC_READ, disp = W32_OPEN_EXISTING;
    // [비트] W32_GENERIC_WRITE, W32_GENERIC_READ 표시를 함께 쓴다
    if (strchr(mode, 'w')) { acc = W32_GENERIC_WRITE | W32_GENERIC_READ; disp = W32_CREATE_ALWAYS; }
    else if (strchr(mode, 'a')) { acc = W32_GENERIC_WRITE | W32_GENERIC_READ; disp = W32_OPEN_ALWAYS; }
    else if (strchr(mode, '+')) { acc = W32_GENERIC_WRITE | W32_GENERIC_READ; }
    W32_HANDLE h = w32_CreateFileA(path, acc, 0, NULL, disp, 0, NULL);
    if (h == W32_INVALID_HANDLE_VALUE) return NULL;
    if (strchr(mode, 'a')) w32_SetFilePointer(h, 0, NULL, W32_FILE_END);
    return (void*)h;
}
/**
 *  파일 닫기
 *
 *  입력   : fp (void*) - FILE 포인터(여기서는 파일 핸들과 같다)
 *  반환   : int - 성공하면 0, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_fclose()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_CloseHandle()
 */
static int WIN32_ABI w32_fclose(void* fp) { return w32_CloseHandle((W32_HANDLE)fp) ? 0 : -1; }
/**
 *  파일에서 항목 단위로 읽기
 *
 *  입력   : sz (QWORD) - 항목 하나의 크기
 *           nm (QWORD) - 항목 수
 *           fp (void*) - FILE 포인터(여기서는 파일 핸들과 같다)
 *  출력   : ptr (void*) - 읽은 내용
 *  반환   : QWORD - 다 읽은 항목 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_fread()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_ReadFile()
 */
static QWORD WIN32_ABI w32_fread(void* ptr, QWORD sz, QWORD nm, void* fp)
{
    DWORD got = 0; if (!sz || !nm) return 0;
    w32_ReadFile((W32_HANDLE)fp, ptr, (DWORD)(sz * nm), &got, NULL);
    return (QWORD)got / sz;
}
/**
 *  파일에 항목 단위로 쓰기
 *
 *  입력   : ptr (const void*) - 쓸 내용
 *           sz (QWORD) - 항목 하나의 크기
 *           nm (QWORD) - 항목 수
 *           fp (void*) - FILE 포인터(여기서는 파일 핸들과 같다)
 *  반환   : QWORD - 쓴 항목 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_fwrite()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_WriteFile()
 */
static QWORD WIN32_ABI w32_fwrite(const void* ptr, QWORD sz, QWORD nm, void* fp)
{
    DWORD wr = 0; if (!sz || !nm) return 0;
    w32_WriteFile((W32_HANDLE)fp, ptr, (DWORD)(sz * nm), &wr, NULL);
    return (QWORD)wr / sz;
}
/**
 *  파일 위치 옮기기
 *
 *  입력   : fp (void*) - FILE 포인터(여기서는 파일 핸들과 같다)
 *           off (long) - 거리
 *           whence (int) - 0 처음, 1 지금, 2 끝
 *  반환   : int - 성공하면 0, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_fseek()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_SetFilePointer()
 */
static int WIN32_ABI w32_fseek(void* fp, long off, int whence)
{
    return (w32_SetFilePointer((W32_HANDLE)fp, (int)off, NULL, (DWORD)whence) == 0xFFFFFFFFU) ? -1 : 0;
}
/**
 *  지금 파일 위치 얻기
 *
 *  입력   : fp (void*) - FILE 포인터(여기서는 파일 핸들과 같다)
 *  반환   : long - 위치(32비트)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ftell()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_SetFilePointer()
 */
static long WIN32_ABI w32_ftell(void* fp)
{
    return (long)w32_SetFilePointer((W32_HANDLE)fp, 0, NULL, W32_FILE_CURRENT);
}
/**
 *  파일에서 한 줄 읽기
 *
 *  기능   : 한 글자씩 읽어 줄바꿈까지(줄바꿈 포함) 모은다.
 *  입력   : n (int) - 버퍼 크기
 *           fp (void*) - FILE 포인터(여기서는 파일 핸들과 같다)
 *  출력   : buf (char*) - 결과 글자를 받을 버퍼
 *  반환   : char* - buf. 파일 끝이면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_fgets()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_ReadFile()
 */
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
/**
 *  파일에 글자 쓰기
 *
 *  입력   : s (const char*) - 글자(0으로 끝남)
 *           fp (void*) - FILE 포인터(여기서는 파일 핸들과 같다)
 *  반환   : int - 성공하면 1, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_fputs()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_WriteFile(), strlen()
 */
static int WIN32_ABI w32_fputs(const char* s, void* fp)
{
    if (!s) return -1;
    DWORD wr = 0;
    return w32_WriteFile((W32_HANDLE)fp, s, (DWORD)strlen(s), &wr, NULL) ? 1 : -1;
}
/**
 *  서식 글자를 파일에 쓰기(한 번에 최대 1023바이트)
 *
 *  입력   : fp (void*) - FILE 포인터(여기서는 파일 핸들과 같다)
 *           fmt (const char*) - 서식 글자
 *           ... (가변 인자) - 서식에 넣을 값들
 *  반환   : int - 만든 글자 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_fprintf()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_vformat(), w32_WriteFile()
 */
static int WIN32_ABI w32_fprintf(void* fp, const char* fmt, ...)
{
    char buf[1024]; __builtin_ms_va_list ap; __builtin_ms_va_start(ap, fmt);
    int n = w32_vformat(buf, sizeof(buf), fmt, ap); __builtin_ms_va_end(ap);
    DWORD wr = 0;
    w32_WriteFile((W32_HANDLE)fp, buf, (DWORD)n, &wr, NULL);
    return n;
}
/**
 *  파일 끝인지 확인
 *
 *  입력   : fp (void*) - FILE 포인터(여기서는 파일 핸들과 같다)
 *  반환   : int - 끝이면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_feof()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), file_to_idx()
 */
static int WIN32_ABI w32_feof(void* fp)
{
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    int idx = file_to_idx((W32_HANDLE)fp);
    return (p && idx >= 0 && p->files[idx].used && p->files[idx].pos >= p->files[idx].size) ? 1 : 0;
}
/**
 *  메모리에 있는 바뀐 내용을 디스크에 쓰기
 *
 *  입력   : fp (void*) - FILE 포인터(여기서는 파일 핸들과 같다)
 *  반환   : int - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_fflush()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), file_to_idx(), VFS_WriteFile()
 */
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
/**
 *  파일 지우기
 *
 *  입력   : path (const char*) - 파일 경로
 *  반환   : int - 성공하면 0, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_remove()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_DeleteFileA()
 */
static int WIN32_ABI w32_remove(const char* path) { return w32_DeleteFileA(path) ? 0 : -1; }

/**
 *  메모리 얻기
 *
 *  입력   : sz (QWORD) - 바이트 수
 *  반환   : void* - 메모리 주소. 모자라면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_malloc()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_app_alloc()
 */
static void* WIN32_ABI w32_malloc(QWORD sz) { return w32_app_alloc(sz ? sz : 16); }
/**
 *  0으로 채운 메모리 얻기
 *
 *  입력   : nm (QWORD) - 항목 수
 *           sz (QWORD) - 항목 하나의 크기
 *  반환   : void* - 메모리 주소. 모자라면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_calloc()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_app_alloc(), w32_zero_mem_qword()
 */
static void* WIN32_ABI w32_calloc(QWORD nm, QWORD sz)
{
    QWORD tot = nm * sz; void* p = w32_app_alloc(tot ? tot : 16);
    if (p) w32_zero_mem_qword(p, tot ? tot : 16); return p;
}
/**
 *  메모리 크기 바꾸기
 *
 *  입력   : ptr (void*) - 메모리 블록
 *           sz (QWORD) - 새 크기
 *  반환   : void* - 새 메모리 주소. 모자라면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_realloc()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_HeapReAlloc()
 */
static void* WIN32_ABI w32_realloc(void* ptr, QWORD sz) { return w32_HeapReAlloc(H_HEAP_MAGIC, 0, ptr, sz); }
/**
 *  메모리 돌려주기
 *
 *  입력   : ptr (void*) - 메모리 블록
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_free()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : FreeMemory()
 */
static void  WIN32_ABI w32_free(void* ptr) { if (ptr) FreeMemory(ptr); }
/**
 *  메모리 복사
 *
 *  입력   : s (const void*) - 원본 주소
 *           n (QWORD) - 바이트 수
 *  출력   : d (void*) - 복사하거나 채울 곳
 *  반환   : void* - d
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_memcpy()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : memcpy()
 */
static void* WIN32_ABI w32_memcpy(void* d, const void* s, QWORD n) { memcpy(d, s, (int)n); return d; }
/**
 *  겹쳐도 되는 메모리 복사
 *
 *  입력   : s (const void*) - 원본 주소
 *           n (QWORD) - 바이트 수
 *  출력   : d (void*) - 복사하거나 채울 곳
 *  반환   : void* - d
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_memmove()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_RtlMoveMemory()
 */
static void* WIN32_ABI w32_memmove(void* d, const void* s, QWORD n) { w32_RtlMoveMemory(d, s, n); return d; }
/**
 *  메모리를 한 값으로 채우기
 *
 *  입력   : v (int) - 채울 값(아래 8비트)
 *           n (QWORD) - 바이트 수
 *  출력   : d (void*) - 복사하거나 채울 곳
 *  반환   : void* - d
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_memset()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : memset()
 */
static void* WIN32_ABI w32_memset(void* d, int v, QWORD n) { memset(d, (BYTE)v, (int)n); return d; }
/**
 *  메모리 비교
 *
 *  입력   : a (const void*) - 첫 번째 메모리
 *           b (const void*) - 두 번째 메모리
 *           n (QWORD) - 바이트 수
 *  반환   : int - 같으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_memcmp()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : memcmp()
 */
static int   WIN32_ABI w32_memcmp(const void* a, const void* b, QWORD n) { return memcmp(a, b, (int)n); }
/**
 *  글자 수 세기
 *
 *  입력   : s (const char*) - 글자(0으로 끝남)
 *  반환   : QWORD - 길이
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_strlen()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strlen()
 */
static QWORD WIN32_ABI w32_strlen(const char* s) { return s ? (QWORD)strlen(s) : 0; }
/**
 *  글자 복사
 *
 *  입력   : s (const char*) - 글자(0으로 끝남)
 *  출력   : d (char*) - 결과 버퍼
 *  반환   : char* - d
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_strcpy()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strcpy()
 */
static char* WIN32_ABI w32_strcpy(char* d, const char* s) { return strcpy(d, s); }
/**
 *  글자를 n바이트까지 복사하고 남은 곳을 0으로 채우기
 *
 *  입력   : s (const char*) - 글자(0으로 끝남)
 *           n (QWORD) - 최대 바이트 수
 *  출력   : d (char*) - 결과 버퍼
 *  반환   : char* - d
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_strncpy()
 *  등록된 표 : gs_vWin32Exports
 */
static char* WIN32_ABI w32_strncpy(char* d, const char* s, QWORD n)
{
    QWORD i; for (i = 0; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = '\0'; return d;
}
/**
 *  글자 뒤에 이어 붙이기
 *
 *  입력   : d (char*) - 앞 글자. 뒤에 s가 붙는다
 *           s (const char*) - 글자(0으로 끝남)
 *  출력   : d (char*) - 앞 글자. 뒤에 s가 붙는다
 *  반환   : char* - d
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_strcat()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strcat()
 */
static char* WIN32_ABI w32_strcat(char* d, const char* s) { return strcat(d, s); }
/**
 *  두 글자 비교
 *
 *  입력   : a (const char*) - 첫 번째 글자
 *           b (const char*) - 두 번째 글자
 *  반환   : int - 같으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_strcmp()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strcmp()
 */
static int   WIN32_ABI w32_strcmp(const char* a, const char* b) { return strcmp(a, b); }
/**
 *  두 글자를 n바이트까지 비교
 *
 *  입력   : a (const char*) - 첫 번째 글자
 *           b (const char*) - 두 번째 글자
 *           n (QWORD) - 비교할 최대 바이트 수
 *  반환   : int - 같으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_strncmp()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strncmp()
 */
static int   WIN32_ABI w32_strncmp(const char* a, const char* b, QWORD n) { return strncmp(a, b, (size_t)n); }
/**
 *  글자 안에서 c가 처음 나오는 곳 찾기
 *
 *  입력   : s (const char*) - 글자(0으로 끝남)
 *           c (int) - 글자 하나
 *  반환   : char* - 그 위치의 주소. 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_strchr()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strchr()
 */
static char* WIN32_ABI w32_strchr(const char* s, int c) { return strchr(s, c); }
/**
 *  글자 안에서 c가 마지막으로 나오는 곳 찾기
 *
 *  입력   : s (const char*) - 글자(0으로 끝남)
 *           c (int) - 글자 하나
 *  반환   : char* - 그 위치의 주소. 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_strrchr()
 *  등록된 표 : gs_vWin32Exports
 */
static char* WIN32_ABI w32_strrchr(const char* s, int c)
{
    const char* last = NULL;
    if (!s) return NULL;
    do { if (*s == (char)c) last = s; } while (*s++);
    return (char*)last;
}
/**
 *  글자 안에서 다른 글자 찾기
 *
 *  입력   : h (char*) - 찾을 곳
 *           n (char*) - 찾을 글자
 *  반환   : char* - 처음 나온 위치의 주소. 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_strstr()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strstr()
 */
static char* WIN32_ABI w32_strstr(char* h, char* n) { return strstr(h, n); }
/**
 *  글자를 정수로 바꾸기
 *
 *  입력   : s (const char*) - 글자(0으로 끝남)
 *  반환   : int - 정수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_atoi()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : atoi()
 */
static int   WIN32_ABI w32_atoi(const char* s) { return atoi(s); }
/**
 *  글자를 진법에 맞춰 정수로 바꾸기
 *
 *  입력   : s (const char*) - 글자(0으로 끝남)
 *           b (int) - 진법. 0이면 글자를 보고 정한다
 *  출력   : e (char**) - 숫자가 끝난 위치(NULL 가능)
 *  반환   : long - 정수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_strtol()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strtol()
 */
static long  WIN32_ABI w32_strtol(const char* s, char** e, int b) { return strtol(s, e, b); }
/**
 *  절댓값
 *
 *  입력   : x (int) - 정수
 *  반환   : int - x의 절댓값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_abs()
 *  등록된 표 : gs_vWin32Exports
 */
static int   WIN32_ABI w32_abs(int x) { return (x < 0) ? -x : x; }
/**
 *  소문자로 바꾸기
 *
 *  입력   : c (int) - 글자 하나
 *  반환   : int - 바꾼 글자
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_tolower_fn()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : k_tolower()
 */
static int   WIN32_ABI w32_tolower_fn(int c) { return k_tolower(c); }
/**
 *  대문자로 바꾸기
 *
 *  입력   : c (int) - 글자 하나
 *  반환   : int - 바꾼 글자
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_toupper_fn()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : k_toupper()
 */
static int   WIN32_ABI w32_toupper_fn(int c) { return k_toupper(c); }
/**
 *  숫자인지 확인
 *
 *  입력   : c (int) - 글자 하나
 *  반환   : int - 숫자이면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_isdigit()
 *  등록된 표 : gs_vWin32Exports
 */
static int   WIN32_ABI w32_isdigit(int c) { return (c >= '0' && c <= '9') ? 1 : 0; }
/**
 *  영문자인지 확인
 *
 *  입력   : c (int) - 글자 하나
 *  반환   : int - 영문자이면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_isalpha()
 *  등록된 표 : gs_vWin32Exports
 */
static int   WIN32_ABI w32_isalpha(int c) { return ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) ? 1 : 0; }
/**
 *  빈칸, 탭, 줄바꿈인지 확인
 *
 *  입력   : c (int) - 글자 하나
 *  반환   : int - 맞으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_isspace()
 *  등록된 표 : gs_vWin32Exports
 */
static int   WIN32_ABI w32_isspace(int c) { return (c == ' ' || c == '\t' || c == '\n' || c == '\r') ? 1 : 0; }
/**
 *  프로그램 끝내기
 *
 *  입력   : code (int) - 종료 코드
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_exit()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_ExitProcess()
 */
static void  WIN32_ABI w32_exit(int code) { w32_ExitProcess((W32_UINT)code); }

static DWORD gs_w32RandSeed = 1234567;
/**
 *  난수의 시작값 정하기
 *
 *  입력   : s (unsigned int) - 시작값. 0이면 1
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_srand()
 *  등록된 표 : gs_vWin32Exports
 */
static void WIN32_ABI w32_srand(unsigned int s) { gs_w32RandSeed = s ? s : 1; }
/**
 *  다음 난수 얻기
 *
 *  기능   : 값 = 값 × 1103515245 + 12345 로 계산한다. 모든 프로그램이 같은 값을 이어 쓴다.
 *  입력   : 없음
 *  반환   : int - 0~32767
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_rand()
 *  등록된 표 : gs_vWin32Exports
 */
static int  WIN32_ABI w32_rand(void)
{
    gs_w32RandSeed = gs_w32RandSeed * 1103515245U + 12345U;
    // [비트] 위쪽 15비트만 쓴다. 이 식은 아래쪽 비트가 짧은 주기로 되풀이되기 때문이다
    return (int)((gs_w32RandSeed >> 16) & 0x7FFF);
}

/**
 *  배열 정렬하기
 *
 *  기능   : 이름과 달리 삽입 정렬이라서, 항목이 많으면 느리다(항목 수의 제곱에 비례).
 *  입력   : base (void*) - 정렬할 배열
 *           nmemb (QWORD) - 항목 수
 *           size (QWORD) - 항목 하나의 크기
 *           compar (int (WIN32_ABI *)(const void*, const void*)) - 두 항목을 비교하는 함수. 앞 항목이 크면 양수를 돌려준다
 *  출력   : base (void*) - 정렬할 배열
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_qsort()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : AllocateMemory(), memcpy(), FreeMemory()
 */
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
        memcpy(tmp, b + i * size, (int)size);
        j = i;
        while (j > 0 && compar(b + (j - 1) * size, tmp) > 0)
        {
            memcpy(b + j * size, b + (j - 1) * size, (int)size);
            j--;
        }
        memcpy(b + j * size, tmp, (int)size);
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

/**
 *  레지스트리 키 만들기 또는 열기
 *
 *  기능   : 레지스트리는 메모리에만 있다(값 32개, 끄면 사라진다). 키 이름을 8칸짜리 목록에 적고 그 번호를 핸들로 준다. 9번째로 연 키는
 *           첫 번째 칸을 덮어쓴다.
 *  입력   : hKey (W32_HKEY) - 레지스트리 키 핸들 (받기만 하고 쓰지 않는다)
 *           sub (const char*) - 키 이름
 *           rsv (DWORD) - 예약된 인자 (받기만 하고 쓰지 않는다)
 *           cls (char*) - 키의 종류 이름 (받기만 하고 쓰지 않는다)
 *           opt (DWORD) - 옵션 (받기만 하고 쓰지 않는다)
 *           sam (DWORD) - 바라는 권한 (받기만 하고 쓰지 않는다)
 *           sec (void*) - 보안 설정 (받기만 하고 쓰지 않는다)
 *  출력   : phk (W32_HKEY*) - 키 핸들(0x7000~)
 *           disp (DWORD*) - 1(새로 만들었다)
 *  반환   : int - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RegCreateKeyExA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_RegOpenKeyExA()
 *  호출하는 함수 : k_strncpy()
 */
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
/**
 *  레지스트리 키 열기
 *
 *  기능   : 만들기와 같다. 없는 키도 열린다.
 *  입력   : hKey (W32_HKEY) - 레지스트리 키 핸들
 *           sub (const char*) - 키 이름
 *           opt (DWORD) - 옵션
 *           sam (DWORD) - 바라는 권한
 *  출력   : phk (W32_HKEY*) - 키 핸들
 *  반환   : int - 항상 0(성공)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RegOpenKeyExA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_RegCreateKeyExA()
 */
static int WIN32_ABI w32_RegOpenKeyExA(W32_HKEY hKey, const char* sub, DWORD opt, DWORD sam, W32_HKEY* phk)
{
    return w32_RegCreateKeyExA(hKey, sub, 0, NULL, opt, sam, NULL, phk, NULL);
}
/**
 *  레지스트리에 값 쓰기
 *
 *  입력   : hKey (W32_HKEY) - 레지스트리 키 핸들
 *           name (const char*) - 이름
 *           rsv (DWORD) - 예약된 인자 (받기만 하고 쓰지 않는다)
 *           type (DWORD) - 값의 종류(1 글자, 4 숫자 등)
 *           data (const BYTE*) - 값(128바이트까지만 기억한다)
 *           cb (DWORD) - 값의 크기
 *  반환   : int - 성공하면 0, 자리가 없으면 5
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RegSetValueExA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strcmp(), k_strncpy(), memcpy()
 */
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
    if (data && n > 0) memcpy(gs_vReg[freeSlot].data, data, (int)n);
    gs_vReg[freeSlot].len = n;
    return 0;
}
/**
 *  레지스트리 값 읽기
 *
 *  입력   : hKey (W32_HKEY) - 레지스트리 키 핸들
 *           name (const char*) - 이름
 *           rsv (DWORD*) - 예약된 인자 (받기만 하고 쓰지 않는다)
 *           cb (DWORD*) - 들어올 때는 버퍼 크기, 나갈 때는 값의 크기
 *  출력   : type (DWORD*) - 값의 종류
 *           data (BYTE*) - 값
 *           cb (DWORD*) - 들어올 때는 버퍼 크기, 나갈 때는 값의 크기
 *  반환   : int - 성공하면 0, 없으면 2
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RegQueryValueExA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strcmp(), memcpy()
 */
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
                if (data && n > 0) memcpy(data, gs_vReg[i].data, (int)n);
                *cb = gs_vReg[i].len;
            }
            return 0;
        }
    }
    return 2; // ERROR_FILE_NOT_FOUND
}
/**
 *  레지스트리 키 닫기
 *
 *  입력   : hKey (W32_HKEY) - 레지스트리 키 핸들 (받기만 하고 쓰지 않는다)
 *  반환   : int - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RegCloseKey()
 *  등록된 표 : gs_vWin32Exports
 */
static int WIN32_ABI w32_RegCloseKey(W32_HKEY hKey) { (void)hKey; return 0; }

// ============================================================================
// SHELL32.DLL — ShellExecuteA
// ============================================================================
static int jg_ends_ci(const char* s, const char* suffix);
static int WIN32_ABI w32_JG_LaunchFile(const char* path, char* errBuf, int errCap);

/**
 *  파일을 알맞은 프로그램으로 열기
 *
 *  기능   : 그림 파일이면 그림 보기 앱으로, 나머지는 실행 파일로 보고 실행한다.
 *  입력   : hwnd (W32_HWND) - 창 핸들 (받기만 하고 쓰지 않는다)
 *           op (const char*) - 할 일("open" 등) (받기만 하고 쓰지 않는다)
 *           file (const char*) - 파일 경로
 *           params (const char*) - 명령줄 인자
 *           dir (const char*) - 시작 폴더 (받기만 하고 쓰지 않는다)
 *           show (int) - 창을 보이는 방법 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HINSTANCE - 성공하면 42(32보다 크면 성공), 실패하면 2
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_NormalizePath(), jg_ends_ci(), w32_JG_LaunchFile(), Win32_ExecutePE()
 */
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
/**
 *  소켓 쓰기 준비. 할 일이 없다
 *
 *  입력   : ver (WORD) - 바라는 버전 (받기만 하고 쓰지 않는다)
 *  출력   : lpData (void*) - 앞의 16바이트를 0으로 채운다
 *  반환   : int - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WSAStartup()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : memset()
 */
static int WIN32_ABI w32_WSAStartup(WORD ver, void* lpData) { (void)ver; if (lpData) memset(lpData, 0, 16); return 0; }
/**
 *  소켓 쓰기 끝. 할 일이 없다
 *
 *  입력   : 없음
 *  반환   : int - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WSACleanup()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 */
static int WIN32_ABI w32_WSACleanup(void) { return 0; }
/**
 *  프로그램이 소켓을 닫지 않고 끝나도 포트가 풀리도록 누가 열었는지 기록한다
 *
 *  입력   : fd (int) - 소켓 번호
 *           add (BOOL) - TRUE이면 기록, FALSE이면 지우기
 *  반환   : int - fd 그대로
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_socket() → w32_sock_note()
 *  호출하는 곳 : w32_socket(), w32_closesocket(), w32_accept()
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static int w32_sock_note(int fd, BOOL add)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (pProc && fd > 0)
        for (int i = 0; i < WIN32_MAX_SOCKETS; i++)
            if (__sync_bool_compare_and_swap(&pProc->socks[i], add ? 0 : fd, add ? fd : 0)) break;
    return fd;
}
/**
 *  프로그램이 닫지 않은 소켓을 모두 닫기
 *
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Win32_CleanupProcess() → win32_free_process() → Win32_CloseSockets()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_RedirectToCrashExit() → (콜백) Win32_CrashExitThunk() → Win32_CleanupProcess() → win32_free_process() → Win32_CloseSockets()
 *  호출하는 곳 : win32_free_process()
 *  호출하는 함수 : sclose()
 */
void Win32_CloseSockets(WIN32_PROCESS* pProc)
{
    for (int i = 0; i < WIN32_MAX_SOCKETS; i++)
        if (pProc->socks[i] > 0) { sclose(pProc->socks[i]); pProc->socks[i] = 0; }
}
/**
 *  소켓 만들기
 *
 *  입력   : af (int) - 주소 종류(2 = IPv4)
 *           type (int) - 소켓 종류(1 TCP, 2 UDP)
 *           proto (int) - 프로토콜 번호
 *  반환   : int - 소켓 번호. 실패하면 음수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_socket()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_WSASocketA(), Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : w32_sock_note(), socket()
 */
static int WIN32_ABI w32_socket(int af, int type, int proto) { return w32_sock_note(socket(af, type, proto), TRUE); }
/**
 *  상대에게 연결하기
 *
 *  입력   : s (int) - 소켓 번호
 *           name (void*) - 상대의 주소(sockaddr_in)
 *           namelen (int) - 주소 구조체의 크기
 *  반환   : int - 성공하면 0, 실패하면 음수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : connect()
 */
static int WIN32_ABI w32_connect(int s, void* name, int namelen) { return connect(s, (sockaddr*)name, (socklen_t)namelen); }
/**
 *  연결된 소켓으로 보내기
 *
 *  입력   : s (int) - 소켓 번호
 *           buf (const char*) - 보낼 자료
 *           len (int) - 길이
 *           flags (int) - 옵션 비트
 *  반환   : int - 보낸 바이트 수. 실패하면 음수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_send()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : send()
 */
static int WIN32_ABI w32_send(int s, const char* buf, int len, int flags) { return send(s, (char*)buf, (size_t)len, flags); }
/**
 *  연결된 소켓에서 받기
 *
 *  입력   : s (int) - 소켓 번호
 *           len (int) - 길이
 *           flags (int) - 옵션 비트
 *  출력   : buf (char*) - 결과 글자를 받을 버퍼
 *  반환   : int - 받은 바이트 수. 연결이 끝났으면 0, 실패하면 음수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_recv()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : recv()
 */
static int WIN32_ABI w32_recv(int s, char* buf, int len, int flags) { return recv(s, buf, (size_t)len, flags); }
/**
 *  소켓 닫기
 *
 *  입력   : s (int) - 소켓 번호
 *  반환   : int - 성공하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_closesocket()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : w32_sock_note(), sclose()
 */
static int WIN32_ABI w32_closesocket(int s) { w32_sock_note(s, FALSE); return sclose(s); }
/**
 *  16비트 값을 네트워크 순서로 바꾸기
 *
 *  입력   : v (WORD) - 값
 *  반환   : WORD - 바꾼 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_htons()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : htons()
 */
static WORD  WIN32_ABI w32_htons(WORD v) { return htons(v); }
/**
 *  32비트 값을 네트워크 순서로 바꾸기
 *
 *  입력   : v (DWORD) - 값
 *  반환   : DWORD - 바꾼 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_htonl()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : htonl()
 */
static DWORD WIN32_ABI w32_htonl(DWORD v) { return htonl(v); }
/**
 *  "1.2.3.4" 글자를 IPv4 주소로 바꾸기
 *
 *  입력   : cp (const char*) - 글자
 *  반환   : DWORD - 주소(네트워크 순서). 잘못된 글자이면 0xFFFFFFFF
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_inet_addr()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : inet_pton()
 */
static DWORD WIN32_ABI w32_inet_addr(const char* cp)
{
    net_ipv4 ip4 = 0;
    return (inet_pton(AF_INET, cp, &ip4) == 1) ? (DWORD)ip4 : 0xFFFFFFFFU;
}

/**
 *  소켓에 내 주소와 포트 붙이기
 *
 *  입력   : s (int) - 소켓 번호
 *           name (void*) - 내 주소(sockaddr_in)
 *           namelen (int) - 주소 구조체의 크기
 *  반환   : int - 성공하면 0, 실패하면 음수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_bind()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : bind()
 */
static int WIN32_ABI w32_bind(int s, void* name, int namelen) { return bind(s, (sockaddr*)name, (socklen_t)namelen); }
/**
 *  상대를 정해서 보내기(UDP)
 *
 *  입력   : s (int) - 소켓 번호
 *           buf (const char*) - 보낼 자료
 *           len (int) - 길이
 *           flags (int) - 옵션 비트
 *           to (void*) - 상대의 주소. NULL이면 send()와 같다
 *           tolen (int) - 주소의 크기
 *  반환   : int - 보낸 바이트 수. 실패하면 음수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_sendto()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : send(), sendto()
 */
static int WIN32_ABI w32_sendto(int s, const char* buf, int len, int flags, void* to, int tolen)
{
    if (!to) return send(s, (char*)buf, (size_t)len, flags);
    return sendto(s, (char*)buf, (size_t)len, flags, (sockaddr*)to, (socklen_t)tolen);
}
/**
 *  받으면서 보낸 쪽의 주소도 얻기(UDP)
 *
 *  입력   : s (int) - 소켓 번호
 *           len (int) - 길이
 *           flags (int) - 옵션 비트
 *           fromlen (int*) - 주소 버퍼의 크기(NULL이면 16)
 *  출력   : buf (char*) - 결과 글자를 받을 버퍼
 *           from (void*) - 보낸 쪽의 주소(NULL 가능)
 *  반환   : int - 받은 바이트 수. 실패하면 음수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_recvfrom()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : recv(), recvfrom()
 */
static int WIN32_ABI w32_recvfrom(int s, char* buf, int len, int flags, void* from, int* fromlen)
{
    if (!from) return recv(s, buf, (size_t)len, flags);
    return recvfrom(s, buf, (size_t)len, flags, (sockaddr*)from, fromlen ? (socklen_t)*fromlen : 16);
}
/**
 *  소켓 옵션 바꾸기. 흉내만 낸다
 *
 *  입력   : s (int) - 소켓 번호 (받기만 하고 쓰지 않는다)
 *           level (int) - 옵션 묶음 번호 (받기만 하고 쓰지 않는다)
 *           optname (int) - 옵션 번호 (받기만 하고 쓰지 않는다)
 *           optval (const char*) - 옵션 값 (받기만 하고 쓰지 않는다)
 *           optlen (int) - 값의 크기 (받기만 하고 쓰지 않는다)
 *  반환   : int - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_setsockopt()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 */
static int WIN32_ABI w32_setsockopt(int s, int level, int optname, const char* optval, int optlen)
{
    (void)s; (void)level; (void)optname; (void)optval; (void)optlen;
    return 0;
}
/**
 *  소켓 옵션 읽기. 항상 0을 준다
 *
 *  입력   : s (int) - 소켓 번호 (받기만 하고 쓰지 않는다)
 *           level (int) - 옵션 묶음 번호 (받기만 하고 쓰지 않는다)
 *           optname (int) - 옵션 번호 (받기만 하고 쓰지 않는다)
 *           optlen (int*) - 값의 크기
 *  출력   : optval (char*) - 옵션 값(0)
 *  반환   : int - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_LoadLibraryA() → Win32_LoadExternalDLL() → pe_map_and_bind() → Win32_ResolveImportEx() → (콜백) w32_getsockopt()
 *           또는 부트로더 → START → Main() → … → Win32_ExecutePE() → Win32_ExecutePEWithError() → pe_map_and_bind() → Win32_ResolveImportEx() → (콜백) w32_getsockopt()
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 */
static int WIN32_ABI w32_getsockopt(int s, int level, int optname, char* optval, int* optlen)
{
    (void)s; (void)level; (void)optname;
    if (optval && optlen && *optlen >= 4) *(int*)optval = 0;
    return 0;
}
/**
 *  소켓의 동작 방식 바꾸기
 *
 *  기능   : FIONBIO(0x8004667E) 하나만 처리한다.
 *  입력   : s (int) - 소켓 번호
 *           cmd (int) - 명령
 *           argp (DWORD*) - 0이 아니면 기다리지 않는 방식으로 한다
 *  반환   : int - 성공하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ioctlsocket()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : sfcntl()
 */
static int WIN32_ABI w32_ioctlsocket(int s, int cmd, DWORD* argp)
{
    // FIONBIO = 0x8004667E (standard Winsock2 non-blocking mode ioctl)
    if ((DWORD)cmd == 0x8004667EU && argp)
        return sfcntl(s, 4 /* F_SETFL */, (*argp != 0) ? O_NONBLOCK : 0);
    return 0;
}
/**
 *  마지막 소켓 오류 번호 얻기
 *
 *  입력   : 없음
 *  반환   : int - 오류 번호
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WSAGetLastError()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static int WIN32_ABI w32_WSAGetLastError(void)
{
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    return p ? (int)p->dwLastError : 0;
}
/**
 *  마지막 소켓 오류 번호 적기
 *
 *  입력   : err (int) - 오류 번호
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WSASetLastError()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static void WIN32_ABI w32_WSASetLastError(int err)
{
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    if (p) p->dwLastError = (DWORD)err;
}
/**
 *  연결을 받을 준비하기
 *
 *  입력   : s (int) - 소켓 번호
 *           backlog (int) - 기다리게 할 연결 수
 *  반환   : int - 성공하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_listen()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : listen()
 */
static int WIN32_ABI w32_listen(int s, int backlog) { return listen(s, backlog); }
/**
 *  들어온 연결 받기
 *
 *  입력   : s (int) - 소켓 번호
 *           addrlen (int*) - 주소 버퍼의 크기(NULL 가능)
 *  출력   : addr (void*) - 상대의 주소
 *           addrlen (int*) - 주소 버퍼의 크기(NULL 가능)
 *  반환   : int - 새 소켓 번호. 실패하면 음수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_accept()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : accept(), w32_sock_note()
 */
static int WIN32_ABI w32_accept(int s, void* addr, int* addrlen)
{
    socklen_t sl = addrlen ? (socklen_t)(*addrlen) : 0;
    int r = accept(s, (struct sockaddr*)addr, addrlen ? &sl : NULL);
    if (addrlen) *addrlen = (int)sl;
    return w32_sock_note(r, TRUE);
}
/**
 *  소켓 만들기(확장)
 *
 *  입력   : af (int) - 주소 종류(2 = IPv4)
 *           type (int) - 소켓 종류(1 TCP, 2 UDP)
 *           proto (int) - 프로토콜 번호
 *           lpProtocolInfo (void*) - 프로토콜 정보 (받기만 하고 쓰지 않는다)
 *           g (DWORD) - 묶음 번호 (받기만 하고 쓰지 않는다)
 *           flags (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : int - 소켓 번호. 실패하면 음수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WSASocketA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_socket()
 */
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

/**
 *  앞쪽의 숫자만 정수로 바꾸기
 *
 *  입력   : s (const char*) - 글자(0으로 끝남)
 *  반환   : int - 정수. 숫자로 시작하지 않으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_getaddrinfo() → parse_atoi_simple()
 *  호출하는 곳 : w32_getaddrinfo()
 */
static int parse_atoi_simple(const char* s)
{
    int v = 0;
    if (!s) return 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    return v;
}

/**
 *  "1.2.3.4" 글자를 IPv4 주소로 바꾸기
 *
 *  기능   : 네 자리가 모두 0~255이고 뒤에 다른 글자가 없어야 한다.
 *  입력   : s (const char*) - 글자(0으로 끝남)
 *  출력   : outNetOrder (DWORD*) - 주소(네트워크 순서)
 *  반환   : int - 맞는 글자이면 1, 아니면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_getaddrinfo() → parse_ipv4_dotted()
 *  호출하는 곳 : w32_getaddrinfo(), w32_inet_pton()
 *  호출하는 함수 : memcpy()
 */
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
    memcpy(outNetOrder, b, 4);
    return 1;
}

/**
 *  이름과 포트를 소켓 주소로 바꾸기
 *
 *  기능   : 점으로 나눈 주소이면 그대로, 아니면 DNS로 찾는다. 결과는 하나뿐이다. 다 쓰면 freeaddrinfo()로 돌려줘야 한다.
 *  입력   : node (const char*) - 상대 이름이나 주소. 비어 있으면 자기 자신(127.0.0.1 또는 0.0.0.0)
 *           service (const char*) - 포트 번호 글자
 *           hints (const W32_ADDRINFOA*) - 바라는 종류(NULL 가능)
 *  출력   : res (W32_ADDRINFOA**) - 결과 목록
 *  반환   : int - 성공하면 0. 이름을 못 찾으면 11001, 메모리가 모자라면 8
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_getaddrinfo()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : memcpy(), parse_ipv4_dotted(), gethostbyname(), FreeMemory(), parse_atoi_simple(), AllocateMemory(), memset(), htons()
 */
static int WIN32_ABI w32_getaddrinfo(const char* node, const char* service,
                                     const W32_ADDRINFOA* hints, W32_ADDRINFOA** res)
{
    if (!res) return -1;
    *res = NULL;
    DWORD ip = 0;
    if (!node || !node[0])
    {
        // [비트] ai_flags 비트 0(AI_PASSIVE) : 서버로 쓸 주소를 원한다는 뜻이므로 0.0.0.0을 준다
        if (hints && (hints->ai_flags & 1)) ip = 0; /* AI_PASSIVE -> INADDR_ANY */
        else { BYTE lo[4] = {127, 0, 0, 1}; memcpy(&ip, lo, 4); }
    }
    else if (!parse_ipv4_dotted(node, &ip))
    {
        hostent* he = gethostbyname((char*)node);
        if (!he || !he->h_addr || he->h_length < 4) return 11001; /* WSAHOST_NOT_FOUND */
        memcpy(&ip, he->h_addr, 4);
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
    memset(ai, 0, sizeof(*ai));
    memset(sa, 0, sizeof(*sa));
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

/**
 *  getaddrinfo()의 결과를 돌려주기
 *
 *  입력   : ai (W32_ADDRINFOA*) - 결과 목록
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_freeaddrinfo()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : FreeMemory()
 */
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
/**
 *  네트워크 순서의 16비트 값을 CPU 순서로 바꾸기
 *
 *  입력   : v (WORD) - 값
 *  반환   : WORD - 바꾼 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ntohs()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : htons()
 */
static WORD  WIN32_ABI w32_ntohs(WORD v) { return ntohs(v); }
/**
 *  네트워크 순서의 32비트 값을 CPU 순서로 바꾸기
 *
 *  입력   : v (DWORD) - 값
 *  반환   : DWORD - 바꾼 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ntohl()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : htonl()
 */
static DWORD WIN32_ABI w32_ntohl(DWORD v) { return ntohl(v); }
/**
 *  소켓의 한쪽 방향 닫기. 흉내만 낸다
 *
 *  입력   : s (int) - 소켓 번호 (받기만 하고 쓰지 않는다)
 *           how (int) - 0 받기, 1 보내기, 2 둘 다 (받기만 하고 쓰지 않는다)
 *  반환   : int - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_shutdown()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 */
static int WIN32_ABI w32_shutdown(int s, int how) { (void)s; (void)how; return 0; }
/**
 *  소켓의 주소나 연결 상태 묻기 (what: 0 내 주소, 1 상대 주소, 2 연결 상태)
 *
 *  기능   : what: 0 내 주소, 1 상대 주소, 2 연결 상태 (1 연결됨, 0 아직, -1 실패)
 *           TCP 소켓에서 찾아보고, 아니면 UDP 소켓으로 다시 묻는다.
 *  입력   : s (int) - 소켓 번호
 *           what (int) - 무엇을 물을지
 *  출력   : name (void*) - 주소(what이 2이면 쓰지 않음)
 *  반환   : int - 연결 상태는 1 연결됨, 0 아직, -1 실패. 주소는 성공이면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JgSockName()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_getpeername(), w32_getsockname()
 *  호출하는 함수 : net_proto_tcp_info(), net_proto_udp_info()
 */
static int WIN32_ABI w32_JgSockName(int s, int what, void* name)
{
    int r = net_proto_tcp_info(s, what, (sockaddr_in*)name);
    return r != -2 ? r : net_proto_udp_info(s, what, (sockaddr_in*)name);
}
/**
 *  소켓을 지금 읽거나 쓸 수 있는지 기다리지 않고 묻기
 *
 *  입력   : s (int) - 소켓 번호
 *           write (int) - 0이면 읽기, 아니면 쓰기
 *  반환   : int - 할 수 있으면 0보다 큰 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JgSockReady()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : sselect()
 */
static int WIN32_ABI w32_JgSockReady(int s, int write) { return write ? sselect(0, s, 0) : sselect(s, 0, 0); }
/**
 *  기다리지 않는 send. 받아들인 바이트 수를 돌려준다 (자리가 없으면 0)
 *
 *  입력   : s (int) - 소켓 번호
 *           buf (const char*) - 보낼 자료
 *           len (int) - 길이
 *  반환   : int - 받아들인 바이트 수. 자리가 없으면 0, 실패하면 음수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JgSockSend()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : net_proto_tcp_info(), send(), net_proto_tcp_send_some()
 */
static int WIN32_ABI w32_JgSockSend(int s, const char* buf, int len)
{
    if (net_proto_tcp_info(s, 2, NULL) == -2) return send(s, (char*)buf, (size_t)len, 0);
    return net_proto_tcp_send_some(s, (char*)buf, (unsigned)len);
}
/**
 *  연결된 상대의 주소 얻기
 *
 *  입력   : s (int) - 소켓 번호
 *           namelen (int*) - 들어올 때는 name의 크기, 나갈 때는 채운 크기(16)
 *  출력   : name (void*) - 상대의 주소
 *           namelen (int*) - 들어올 때는 name의 크기, 나갈 때는 채운 크기(16)
 *  반환   : int - 성공하면 0, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_getpeername()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : w32_JgSockName()
 */
static int WIN32_ABI w32_getpeername(int s, void* name, int* namelen)
{
    if (!name || !namelen || *namelen < 16) return -1;
    *namelen = 16;
    return w32_JgSockName(s, 1, name);
}
/**
 *  내 주소 얻기
 *
 *  입력   : s (int) - 소켓 번호
 *           namelen (int*) - 들어올 때는 name의 크기, 나갈 때는 채운 크기(16)
 *  출력   : name (void*) - 내 주소
 *           namelen (int*) - 들어올 때는 name의 크기, 나갈 때는 채운 크기(16)
 *  반환   : int - 성공하면 0, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_getsockname()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : w32_JgSockName()
 */
static int WIN32_ABI w32_getsockname(int s, void* name, int* namelen)
{
    if (!name || !namelen || *namelen < 16) return -1;
    *namelen = 16;
    return w32_JgSockName(s, 0, name);
}
/**
 *  IPv4 주소를 "1.2.3.4" 글자로 바꾸기
 *
 *  입력   : addr (DWORD) - 주소(네트워크 순서)
 *  반환   : char* - 글자. 다음 호출 때 덮어쓰이는 공용 버퍼다
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_inet_ntoa()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : sprintf()
 */
static char* WIN32_ABI w32_inet_ntoa(DWORD addr)
{
    static char ipBuf[20];
    BYTE* b = (BYTE*)&addr;
    sprintf(ipBuf, "%u.%u.%u.%u", (DWORD)b[0], (DWORD)b[1], (DWORD)b[2], (DWORD)b[3]);
    return ipBuf;
}
/**
 *  여러 소켓을 함께 기다리기. 지금은 구현하지 않았다
 *
 *  기능   : jgrt.dll을 쓰는 프로그램은 그쪽의 select를 쓴다.
 *  입력   : nfds (int) - 소켓 수 (받기만 하고 쓰지 않는다)
 *           r (void*) - 읽기를 기다릴 소켓들 (받기만 하고 쓰지 않는다)
 *           w (void*) - 쓰기를 기다릴 소켓들 (받기만 하고 쓰지 않는다)
 *           e (void*) - 오류를 기다릴 소켓들 (받기만 하고 쓰지 않는다)
 *           tv (void*) - 기다릴 시간 (받기만 하고 쓰지 않는다)
 *  반환   : int - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_select()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 */
static int WIN32_ABI w32_select(int nfds, void* r, void* w, void* e, void* tv)
{
    (void)nfds; (void)r; (void)w; (void)e; (void)tv;
    return 0;
}
/**
 *  이 컴퓨터의 이름 얻기("jg-os-pc")
 *
 *  입력   : namelen (int) - 버퍼 크기
 *  출력   : name (char*) - 이름
 *  반환   : int - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_gethostname()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : k_strncpy()
 */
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

/**
 *  이름으로 IPv4 주소 찾기
 *
 *  기능   : 자기 이름("jg-os-pc")이면 지금 네트워크 장치의 주소를 준다. 결과는 다음 호출 때 덮어쓰이는 공용 구조체다.
 *  입력   : name (const char*) - 이름
 *  반환   : void* - 주소 정보(hostent). 못 찾으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_gethostbyname()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 *  호출하는 함수 : strcmp(), netif_get_default(), sprintf(), memcpy(), gethostbyname(), k_strncpy(), FreeMemory()
 */
static void* WIN32_ABI w32_gethostbyname(const char* name)
{
    if (!name || !name[0]) return NULL;
    if (strcmp(name, "jg-os-pc") == 0)          // 이 컴퓨터 (gethostname이 주는 이름)
    {
        static char own[16];
        netif_t* nif = netif_get_default();
        const BYTE* b = nif ? (const BYTE*)&nif->ip : NULL;
        if (b && nif->ip) sprintf(own, "%d.%d.%d.%d", b[0], b[1], b[2], b[3]);
        else memcpy(own, "127.0.0.1", 10);
        name = own;
    }
    hostent* he = gethostbyname((char*)name);
    if (!he || !he->h_addr || he->h_length < 4) return NULL;
    k_strncpy(gs_w32HostName, name, sizeof(gs_w32HostName));
    memcpy(gs_w32HostAddr, he->h_addr, 4);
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

/**
 *  스레드마다 하나씩 있는 정보 블록(TEB)을 만들고 GS 레지스터로 가리키게 하기
 *
 *  기능   : Windows 프로그램은 GS:[0x30] 같은 주소로 자기 스레드의 정보를 직접 읽는다. 4KB 한 쪽에 이렇게 채운다 :
 *             +0x08 스택의 위쪽 끝, +0x10 스택의 아래쪽 끝, +0x30 TEB 자신, +0x40 프로그램 ID, +0x48 스레드 ID
 *             +0x58 TLS 배열(+0x400)의 주소, +0x60 PEB(+0x800)의 주소, PEB+0x20 실행 인자 블록(+0xA00)의 주소
 *           프로그램에 .tls 섹션이 있으면 처음 값을 복사한 스레드별 메모리도 만들어 TLS 배열의 0번에 적는다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *           task (TCB*) - 스레드의 TCB. qwGSBase가 적힌다(태스크 전환 때 GS를 되돌리는 데 쓴다)
 *           pid (QWORD) - 프로그램 ID
 *           tid (QWORD) - 스레드 ID
 *  출력   : outTebBlock (void**) - 만든 TEB. 스레드가 끝나면 돌려줘야 한다
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateThread() → (태스크) Win32_ChildThreadTrampoline() → Win32_SetupThreadTEB()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] WinExecCmd() → Win32_ExecutePE() → Win32_ExecutePEWithError() → (태스크) Win32_TaskTrampoline() → Win32_SetupThreadTEB()
 *  호출하는 곳 : Win32_ChildThreadTrampoline(), Win32_TaskTrampoline()
 *  호출하는 함수 : AllocateMemory(), memset(), w32_zero_mem_qword(), memcpy(), WriteMSR
 */
void Win32_SetupThreadTEB(WIN32_PROCESS* pProc, TCB* task, QWORD pid, QWORD tid, void** outTebBlock)
{
    if (!task || !outTebBlock) return;
    BYTE* teb = (BYTE*)AllocateMemory(4096);
    if (!teb) return;
    memset(teb, 0, 4096);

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
                memcpy(tlsMem, (const void*)pProc->peTlsRawStart, (int)pProc->peTlsRawSize);
            tlsArray[0] = (QWORD)tlsMem;
        }
    }

    *outTebBlock = teb;
    task->qwGSBase = (QWORD)teb;
    // [비트] MSR 0xC0000101(GS_BASE)에 TEB의 주소를 위 32비트와 아래 32비트로 나눠 쓴다. 그 뒤로 GS:[n]이 TEB를 읽는다
    WriteMSR(0xC0000101ULL, ((QWORD)teb) >> 32, ((QWORD)teb) & 0xFFFFFFFFULL);
}

/**
 *  스레드의 TEB와 TLS 메모리 돌려주기
 *
 *  입력   : task (TCB*) - 태스크의 TCB
 *           ioTebBlock (void**) - TEB. 돌려준 뒤 NULL이 된다
 *  출력   : ioTebBlock (void**) - TEB. 돌려준 뒤 NULL이 된다
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateThread() → (태스크) Win32_ChildThreadTrampoline() → Win32_FreeThreadTEB()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] WinExecCmd() → Win32_ExecutePE() → Win32_ExecutePEWithError() → (태스크) Win32_TaskTrampoline() → Win32_FreeThreadTEB()
 *  호출하는 곳 : Win32_ChildThreadTrampoline(), Win32_TaskTrampoline()
 *  호출하는 함수 : WriteMSR, FreeMemory()
 */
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

/**
 *  CreateThread로 만든 스레드의 시작 함수
 *
 *  기능   : gs_pPendingWin32Thread에서 자기 자리를 받아 태스크 ID를 적고, 64비트이면 TEB를 만든 뒤 스택을 16바이트에 맞춰 프로그램의
 *           함수를 부른다. 32비트 프로그램이면 WoW64_RunThread32()로 넘긴다. 함수가 돌아오면 종료 코드를 적고 태스크를 끝낸다.
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateThread() → CreateTaskWithStack() → (새 태스크) Win32_ChildThreadTrampoline() → 프로그램의 함수
 *  호출하는 곳 : w32_CreateThread()(주소를 넘김)
 *  호출하는 함수 : ExitTask(), SetInterruptFlag(), GetRunningTask(), GetAPICID(), Win32_SetupThreadTEB(), Sleep(), WoW64_RunThread32(), Win32_FreeThreadTEB()
 */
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

/**
 *  스레드 만들기
 *
 *  기능   : 빈 자리를 고르고(끝났고 핸들도 닫힌 것부터 다시 쓴다) 태스크를 만든 뒤, 새 태스크가 자기 자리를 받아 갈 때까지 최대 5초 기다린다.
 *           한 번에 하나만 만들도록 gs_bWin32ThreadLaunchLock을 잡는다.
 *  입력   : lpSec (void*) - 보안 설정 (받기만 하고 쓰지 않는다)
 *           dwStackSize (QWORD) - 스택 크기 (받기만 하고 쓰지 않는다)
 *           lpStart (W32_THREADPROC) - 스레드가 실행할 함수
 *           lpParam (void*) - 그 함수에 넘길 값
 *           dwFlags (DWORD) - 4이면 멈춘 채로 만든다(32비트 프로그램만 지킨다)
 *  출력   : lpThreadId (DWORD*) - 스레드 번호(NULL 가능)
 *  반환   : W32_HANDLE - 스레드 핸들(0x8000~). 자리가 없거나 실패하면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateThread()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), Sleep(), WaitForTaskOffCPU(), WoW64_FreeThreadBlock(), FreeMemory(), memset(), CreateTaskWithStack(), Win32_ChildThreadTrampoline()(주소를 넘김), GetTickCount()
 */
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
    memset(t, 0, sizeof(WIN32_THREAD_ENTRY));
    t->exited = FALSE;
    t->entry = lpStart;
    t->param = lpParam;
    t->ownerProc = pProc;
    // [비트] 비트 2(CREATE_SUSPENDED)가 켜져 있으면 ResumeThread를 부를 때까지 멈춰 있는다
    t->suspended = (pProc->isPE32 && (dwFlags & 4)) ? TRUE : FALSE;
    t->used = TRUE;

    __atomic_store_n(&gs_pPendingWin32Thread, t, __ATOMIC_RELEASE);
    // [비트] 낮은 우선순위로, 부모와 메모리를 함께 쓰는 스레드로 만든다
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
    // [비트] 아래 32비트만 쓴다
    if (lpThreadId) *lpThreadId = (DWORD)(t->qwTaskID & 0xFFFFFFFFULL);
    return (W32_HANDLE)(H_THREAD_BASE + (QWORD)slot);
}

/**
 *  지금 스레드 끝내기
 *
 *  기능   : 종료 코드를 적고 태스크를 끝낸다. 돌아오지 않는다.
 *  입력   : dwExitCode (DWORD) - 종료 코드
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ExitThread()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_FreeLibraryAndExitThread()
 *  호출하는 함수 : Win32_GetCurrentProcess(), w32_current_task_id(), ExitTask()
 */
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

/**
 *  스레드의 종료 코드 얻기
 *
 *  입력   : hThread (W32_HANDLE) - 스레드 핸들
 *  출력   : lpExitCode (DWORD*) - 종료 코드. 아직 돌고 있으면 259(STILL_ACTIVE)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetExitCodeThread()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), thread_to_idx()
 */
static W32_BOOL WIN32_ABI w32_GetExitCodeThread(W32_HANDLE hThread, DWORD* lpExitCode)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = thread_to_idx(hThread);
    if (!pProc || idx < 0 || !pProc->threads[idx].used) return 0;
    if (lpExitCode)
        *lpExitCode = pProc->threads[idx].exited ? pProc->threads[idx].exitCode : W32_STILL_ACTIVE;
    return 1;
}

/**
 *  다른 스레드를 강제로 끝내기
 *
 *  기능   : 자기 자신이면 바로 끝나고, 아니면 커널 잠금을 쥐고 있지 않을 때 안전하게 끝낸다.
 *  입력   : hThread (W32_HANDLE) - 스레드 핸들
 *           dwExitCode (DWORD) - 종료 코드
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_TerminateThread()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), thread_to_idx(), w32_current_task_id(), ExitTask(), EndTaskSafely()
 */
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

/**
 *  스레드 우선순위 바꾸기. 흉내만 낸다
 *
 *  입력   : hThread (W32_HANDLE) - 스레드 핸들 (받기만 하고 쓰지 않는다)
 *           nPriority (int) - 우선순위 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetThreadPriority()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_SetThreadPriority(W32_HANDLE hThread, int nPriority) { (void)hThread; (void)nPriority; return 1; }
/**
 *  멈춘 채로 만든 스레드를 움직이게 하기
 *
 *  입력   : hThread (W32_HANDLE) - 스레드 핸들
 *  반환   : DWORD - 이전에 멈춘 횟수(1). 멈춰 있지 않았으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ResumeThread()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), thread_to_idx()
 */
static DWORD WIN32_ABI w32_ResumeThread(W32_HANDLE hThread)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = thread_to_idx(hThread);
    if (!pProc || idx < 0 || !pProc->threads[idx].suspended) return 0;
    pProc->threads[idx].suspended = FALSE;
    return 1;
}
/**
 *  스레드 멈추기. 지금은 지원하지 않는다
 *
 *  입력   : hThread (W32_HANDLE) - 스레드 핸들 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SuspendThread()
 *  등록된 표 : gs_vWin32Exports
 */
static DWORD WIN32_ABI w32_SuspendThread(W32_HANDLE hThread) { (void)hThread; return 0; }

/**
 *  이벤트, 뮤텍스, 세마포어가 쓸 빈 칸을 원자적으로 하나 잡기
 *
 *  기능   : 여러 스레드가 동시에 만들어도 같은 칸을 잡지 않도록 used를 한 번에 바꾼다. 종류를 뺀 나머지를 비워 준다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *  반환   : int - 칸 번호. 자리가 없으면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateEventA() → sync_new()
 *  호출하는 곳 : w32_CreateEventA(), w32_CreateMutexA(), w32_CreateSemaphoreA()
 */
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

/**
 *  이벤트 만들기
 *
 *  기능   : 같은 이름의 것이 있으면 그 핸들을 준다.
 *  입력   : lpSec (void*) - 보안 설정 (받기만 하고 쓰지 않는다)
 *           bManualReset (W32_BOOL) - 1이면 ResetEvent를 부를 때까지 신호가 남고, 0이면 한 스레드가 깨어날 때 저절로 꺼진다
 *           bInitialState (W32_BOOL) - 처음부터 신호가 켜져 있을지
 *           lpName (const char*) - 이름
 *  반환   : W32_HANDLE - 이벤트 핸들(0x8400~). 자리가 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateEventA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_CreateEventW(), w32_CreateWaitableTimerExW()
 *  호출하는 함수 : Win32_GetCurrentProcess(), strcmp(), sync_new(), k_strncpy()
 */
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

/**
 *  이벤트 만들기(UTF-16 이름)
 *
 *  입력   : lpSec (void*) - 보안 설정
 *           bManual (W32_BOOL) - 직접 끄는 방식인지
 *           bInit (W32_BOOL) - 처음 상태
 *           lpNameW (const W32_WCHAR*) - 이름 또는 경로(UTF-16)
 *  반환   : W32_HANDLE - 이벤트 핸들. 자리가 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateEventW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_WideToAscii(), w32_CreateEventA()
 */
static W32_HANDLE WIN32_ABI w32_CreateEventW(void* lpSec, W32_BOOL bManual, W32_BOOL bInit, const W32_WCHAR* lpNameW)
{
    char nm[64]; nm[0] = '\0';
    if (lpNameW) Win32_WideToAscii(lpNameW, nm, sizeof(nm));
    return w32_CreateEventA(lpSec, bManual, bInit, nm[0] ? nm : NULL);
}

/**
 *  이벤트 신호 켜기
 *
 *  입력   : hEvent (W32_HANDLE) - 이벤트 핸들
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetEvent()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_SetWaitableTimer()
 *  호출하는 함수 : Win32_GetCurrentProcess(), sync_to_idx()
 */
static W32_BOOL WIN32_ABI w32_SetEvent(W32_HANDLE hEvent)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = sync_to_idx(hEvent);
    if (!pProc || idx < 0 || !pProc->syncObjs[idx].used) return 0;
    pProc->syncObjs[idx].signaled = 1;
    return 1;
}

/**
 *  이벤트 신호 끄기
 *
 *  입력   : hEvent (W32_HANDLE) - 이벤트 핸들
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ResetEvent()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), sync_to_idx()
 */
static W32_BOOL WIN32_ABI w32_ResetEvent(W32_HANDLE hEvent)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = sync_to_idx(hEvent);
    if (!pProc || idx < 0 || !pProc->syncObjs[idx].used) return 0;
    pProc->syncObjs[idx].signaled = 0;
    return 1;
}

/**
 *  뮤텍스 만들기
 *
 *  기능   : 같은 이름의 것이 있으면 그 핸들을 준다.
 *  입력   : lpSec (void*) - 보안 설정 (받기만 하고 쓰지 않는다)
 *           bInitialOwner (W32_BOOL) - 1이면 만들자마자 자기가 가진다
 *           lpName (const char*) - 이름
 *  반환   : W32_HANDLE - 뮤텍스 핸들. 자리가 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateMutexA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_CreateMutexW()
 *  호출하는 함수 : Win32_GetCurrentProcess(), strcmp(), sync_new(), w32_current_task_id(), k_strncpy()
 */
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

/**
 *  뮤텍스 만들기(UTF-16 이름)
 *
 *  입력   : lpSec (void*) - 보안 설정
 *           bOwner (W32_BOOL) - 만들자마자 가질지
 *           lpNameW (const W32_WCHAR*) - 이름 또는 경로(UTF-16)
 *  반환   : W32_HANDLE - 뮤텍스 핸들. 자리가 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateMutexW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_WideToAscii(), w32_CreateMutexA()
 */
static W32_HANDLE WIN32_ABI w32_CreateMutexW(void* lpSec, W32_BOOL bOwner, const W32_WCHAR* lpNameW)
{
    char nm[64]; nm[0] = '\0';
    if (lpNameW) Win32_WideToAscii(lpNameW, nm, sizeof(nm));
    return w32_CreateMutexA(lpSec, bOwner, nm[0] ? nm : NULL);
}

/**
 *  뮤텍스 놓기
 *
 *  기능   : 가진 스레드가 아니어도 놓을 수 있고, 여러 번 잡은 횟수는 세지 않는다.
 *  입력   : hMutex (W32_HANDLE) - 뮤텍스 핸들
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReleaseMutex()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), sync_to_idx()
 */
static W32_BOOL WIN32_ABI w32_ReleaseMutex(W32_HANDLE hMutex)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = sync_to_idx(hMutex);
    if (!pProc || idx < 0 || !pProc->syncObjs[idx].used) return 0;
    __atomic_store_n(&pProc->syncObjs[idx].ownerTaskID, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&pProc->syncObjs[idx].signaled, 1, __ATOMIC_RELEASE);
    return 1;
}

/**
 *  세마포어 만들기
 *
 *  입력   : lpSec (void*) - 보안 설정 (받기만 하고 쓰지 않는다)
 *           lInit (int) - 처음 값
 *           lMax (int) - 최대 값
 *           lpName (const char*) - 이름
 *  반환   : W32_HANDLE - 세마포어 핸들. 자리가 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateSemaphoreA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), sync_new(), k_strncpy()
 */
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

/**
 *  세마포어 값 늘리기
 *
 *  입력   : hSem (W32_HANDLE) - 세마포어 핸들
 *           lRel (int) - 늘릴 수
 *  출력   : lpPrev (int*) - 늘리기 전의 값(NULL 가능)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReleaseSemaphore()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), sync_to_idx()
 */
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

/**
 *  기다리는 대상이 준비됐는지 보고, 준비됐으면 바로 잡기
 *
 *  기능   : 스레드는 끝났는지, 이벤트는 신호가 켜졌는지(자동이면 끄면서), 뮤텍스는 비어 있는지(가지면서), 세마포어는 값이 남았는지(하나
 *           줄이면서) 본다. 모르는 핸들은 준비된 것으로 본다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *           hObj (W32_HANDLE) - 핸들
 *  반환   : BOOL - 잡았거나 준비됐으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WaitForSingleObject() → sync_try_acquire()
 *  호출하는 곳 : w32_WaitForSingleObject(), w32_WaitForMultipleObjects()
 *  호출하는 함수 : thread_to_idx(), sync_to_idx(), w32_current_task_id()
 */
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

/**
 *  대상 하나가 준비될 때까지 기다리기
 *
 *  기능   : 1밀리초마다 다시 확인한다.
 *  입력   : hHandle (W32_HANDLE) - 스레드, 이벤트, 뮤텍스, 세마포어 핸들
 *           dwMilliseconds (DWORD) - 기다릴 시간(밀리초). 0xFFFFFFFF이면 끝없이 기다린다
 *  반환   : DWORD - 0 준비됨, 0x102 시간 초과, 0xFFFFFFFF 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WaitForSingleObject()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_WaitForSingleObjectEx()
 *  호출하는 함수 : Win32_GetCurrentProcess(), GetTickCount(), sync_try_acquire(), Sleep()
 */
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

/**
 *  여러 대상을 함께 기다리기
 *
 *  입력   : nCount (DWORD) - 핸들 수
 *           lpHandles (const W32_HANDLE*) - 핸들 배열
 *           bWaitAll (W32_BOOL) - 1이면 모두 준비될 때까지, 0이면 하나라도 준비될 때까지
 *           dwMilliseconds (DWORD) - 기다릴 시간(밀리초). 0xFFFFFFFF이면 끝없이 기다린다
 *  반환   : DWORD - 준비된 대상의 순서(0부터). 시간 초과 0x102, 실패 0xFFFFFFFF
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WaitForMultipleObjects()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), GetTickCount(), sync_try_acquire(), thread_to_idx(), sync_to_idx(), Sleep()
 */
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

/**
 *  원자적으로 1 늘리기
 *
 *  입력   : pAddend (volatile int*) - 변수
 *  출력   : pAddend (volatile int*) - 변수
 *  반환   : int - 늘린 뒤의 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_InterlockedIncrement()
 *  등록된 표 : gs_vWin32Exports
 */
static int WIN32_ABI w32_InterlockedIncrement(volatile int* pAddend)
{
    return __sync_add_and_fetch(pAddend, 1);
}
/**
 *  원자적으로 1 줄이기
 *
 *  입력   : pAddend (volatile int*) - 변수
 *  출력   : pAddend (volatile int*) - 변수
 *  반환   : int - 줄인 뒤의 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_InterlockedDecrement()
 *  등록된 표 : gs_vWin32Exports
 */
static int WIN32_ABI w32_InterlockedDecrement(volatile int* pAddend)
{
    return __sync_sub_and_fetch(pAddend, 1);
}
/**
 *  원자적으로 값 바꾸기
 *
 *  입력   : pTarget (volatile int*) - 변수
 *           val (int) - 새 값
 *  출력   : pTarget (volatile int*) - 변수
 *  반환   : int - 바꾸기 전의 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_InterlockedExchange()
 *  등록된 표 : gs_vWin32Exports
 */
static int WIN32_ABI w32_InterlockedExchange(volatile int* pTarget, int val)
{
    return __sync_lock_test_and_set(pTarget, val);
}
/**
 *  값이 comp일 때만 원자적으로 바꾸기
 *
 *  입력   : pDest (volatile int*) - 변수
 *           exch (int) - 새 값
 *           comp (int) - 비교할 값
 *  출력   : pDest (volatile int*) - 변수
 *  반환   : int - 바꾸기 전의 값(comp와 같으면 바뀐 것이다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_InterlockedCompareExchange()
 *  등록된 표 : gs_vWin32Exports
 */
static int WIN32_ABI w32_InterlockedCompareExchange(volatile int* pDest, int exch, int comp)
{
    return __sync_val_compare_and_swap(pDest, comp, exch);
}

/**
 *  파일을 메모리처럼 쓰는 매핑 만들기
 *
 *  기능   : 파일은 이미 통째로 메모리에 있으므로 그 버퍼를 그대로 보여 준다. 파일이 아니면(-1) 새 메모리를 얻는다. 게임의 자료 파일을 읽는
 *           DLL이 주로 쓴다. 8MB보다 큰 파일은 버퍼가 없어서 볼 수 없다(MapViewOfFile이 NULL을 준다).
 *  입력   : hFile (W32_HANDLE) - 파일 핸들(CreateFile이 돌려준 값)
 *           lpSec (void*) - 보안 설정 (받기만 하고 쓰지 않는다)
 *           flProtect (DWORD) - 보호 방식 (받기만 하고 쓰지 않는다)
 *           dwMaxHigh (DWORD) - 크기의 위 32비트 (받기만 하고 쓰지 않는다)
 *           dwMaxLow (DWORD) - 크기의 아래 32비트. 0이면 파일 크기
 *           lpName (const char*) - 이름 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HANDLE - 매핑 핸들(0x8800~). 실패하면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileMappingA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_CreateFileMappingW()
 *  호출하는 함수 : Win32_GetCurrentProcess(), memset(), file_to_idx(), AllocateMemory()
 */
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
    memset(m, 0, sizeof(WIN32_FILEMAP_ENTRY));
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
    memset(buf, 0, (int)sz);
    m->used = TRUE;
    m->fileIdx = -1;
    m->viewPtr = buf;
    m->size = sz;
    m->ownedBuffer = TRUE;
    return (W32_HANDLE)(H_MAP_BASE + (QWORD)slot);
}

/**
 *  파일 매핑 만들기(UTF-16 이름)
 *
 *  입력   : hFile (W32_HANDLE) - 파일 핸들(CreateFile이 돌려준 값)
 *           lpSec (void*) - 보안 설정
 *           flProtect (DWORD) - 보호 방식
 *           dwMaxHigh (DWORD) - 크기의 위 32비트
 *           dwMaxLow (DWORD) - 크기의 아래 32비트
 *           lpNameW (const W32_WCHAR*) - 이름 또는 경로(UTF-16)
 *  반환   : W32_HANDLE - 매핑 핸들. 실패하면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileMappingW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_WideToAscii(), w32_CreateFileMappingA()
 */
static W32_HANDLE WIN32_ABI w32_CreateFileMappingW(W32_HANDLE hFile, void* lpSec, DWORD flProtect,
                                                   DWORD dwMaxHigh, DWORD dwMaxLow, const W32_WCHAR* lpNameW)
{
    char nm[64]; nm[0] = '\0';
    if (lpNameW) Win32_WideToAscii(lpNameW, nm, sizeof(nm));
    return w32_CreateFileMappingA(hFile, lpSec, flProtect, dwMaxHigh, dwMaxLow, nm[0] ? nm : NULL);
}

/**
 *  매핑의 내용을 볼 주소 얻기
 *
 *  입력   : hMap (W32_HANDLE) - 파일 매핑 핸들
 *           dwAccess (DWORD) - 열 때 바라는 권한 비트 (받기만 하고 쓰지 않는다)
 *           dwOffHigh (DWORD) - 시작 위치의 위 32비트 (받기만 하고 쓰지 않는다)
 *           dwOffLow (DWORD) - 시작 위치의 아래 32비트
 *           dwBytes (QWORD) - 바이트 수 (받기만 하고 쓰지 않는다)
 *  반환   : void* - 내용의 주소. 실패하면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_MapViewOfFile()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_MapViewOfFileEx()
 *  호출하는 함수 : Win32_GetCurrentProcess(), map_to_idx()
 */
static void* WIN32_ABI w32_MapViewOfFile(W32_HANDLE hMap, DWORD dwAccess, DWORD dwOffHigh, DWORD dwOffLow, QWORD dwBytes)
{
    (void)dwAccess; (void)dwOffHigh; (void)dwBytes;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = map_to_idx(hMap);
    if (!pProc || idx < 0 || !pProc->mappings[idx].used || !pProc->mappings[idx].viewPtr) return NULL;
    return pProc->mappings[idx].viewPtr + dwOffLow;
}

/**
 *  매핑 보기 끝내기. 할 일이 없다
 *
 *  입력   : lpBase (const void*) - 매핑된 주소 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_UnmapViewOfFile()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_UnmapViewOfFile(const void* lpBase) { (void)lpBase; return 1; }
/**
 *  매핑의 내용을 디스크에 쓰기. 흉내만 낸다(파일을 닫을 때 쓴다)
 *
 *  입력   : lpBase (const void*) - 매핑된 주소 (받기만 하고 쓰지 않는다)
 *           dwBytes (QWORD) - 바이트 수 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FlushViewOfFile()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_FlushViewOfFile(const void* lpBase, QWORD dwBytes) { (void)lpBase; (void)dwBytes; return 1; }
/**
 *  바뀐 내용을 지금 디스크에 쓰기
 *
 *  입력   : hFile (W32_HANDLE) - 파일 핸들(CreateFile이 돌려준 값)
 *  반환   : W32_BOOL - 성공하면 1, 쓰지 못했으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FlushFileBuffers()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), file_to_idx(), w32_lock_file_io(), VFS_WriteFile(), Unlock()
 */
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
/**
 *  지금 위치를 파일의 끝으로 하기
 *
 *  기능   : 파일이 커지면 버퍼를 늘리고 늘어난 부분을 0으로 채운다. 디스크에서 바로 읽고 쓰는 큰 파일은 크기를 바꿀 수 없다.
 *  입력   : hFile (W32_HANDLE) - 파일 핸들(CreateFile이 돌려준 값)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetEndOfFile()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), file_to_idx(), w32_reserve(), memset()
 */
static W32_BOOL WIN32_ABI w32_SetEndOfFile(W32_HANDLE hFile)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = file_to_idx(hFile);
    if (!pProc || idx < 0 || !pProc->files[idx].used) return 0;
    WIN32_FILE* f = &pProc->files[idx];
    if (f->streaming) return f->pos == f->size ? 1 : 0;
    if (!w32_reserve(f, f->pos)) return 0;
    if (f->pos > f->size) memset(f->data + f->size, 0, (int)(f->pos - f->size));
    f->size = f->pos;
    f->dirty = TRUE;
    return 1;
}
/**
 *  열린 파일의 크기 얻기(64비트)
 *
 *  입력   : hFile (W32_HANDLE) - 파일 핸들(CreateFile이 돌려준 값)
 *  출력   : lpFileSize (QWORD*) - 크기(바이트)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetFileSizeEx()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), file_to_idx()
 */
static W32_BOOL WIN32_ABI w32_GetFileSizeEx(W32_HANDLE hFile, QWORD* lpFileSize)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int idx = file_to_idx(hFile);
    if (!pProc || idx < 0 || !pProc->files[idx].used || !lpFileSize) return 0;
    *lpFileSize = pProc->files[idx].size;
    return 1;
}

/**
 *  시스템 폴더 이름 얻기
 *
 *  입력   : sz (DWORD) - 크기
 *  출력   : buf (char*) - 결과 글자를 받을 버퍼
 *  반환   : DWORD - 이름의 길이
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetSystemDirectoryA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : k_strncpy(), strlen()
 */
static DWORD WIN32_ABI w32_GetSystemDirectoryA(char* buf, DWORD sz)
{
    const char* p = "C:\\Windows\\System32";
    if (buf && sz > 0) k_strncpy(buf, p, (int)sz);
    return (DWORD)strlen(p);
}
/**
 *  Windows 폴더 이름 얻기
 *
 *  입력   : sz (DWORD) - 크기
 *  출력   : buf (char*) - 결과 글자를 받을 버퍼
 *  반환   : DWORD - 이름의 길이
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetWindowsDirectoryA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : k_strncpy(), strlen()
 */
static DWORD WIN32_ABI w32_GetWindowsDirectoryA(char* buf, DWORD sz)
{
    const char* p = "C:\\Windows";
    if (buf && sz > 0) k_strncpy(buf, p, (int)sz);
    return (DWORD)strlen(p);
}
/**
 *  있는 드라이브를 비트로 얻기
 *
 *  입력   : 없음
 *  반환   : DWORD - 비트 0 = A:, 비트 2 = C: … 하나도 없으면 C:와 D:가 있다고 답한다
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetLogicalDrives()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_GetLogicalDriveStringsW()
 *  호출하는 함수 : VFS_CopyVolumeSnapshot()
 */
static DWORD WIN32_ABI w32_GetLogicalDrives(void)
{
    VFS_VOLUME_INFO vols[VFS_MAX_VOLUMES];
    int cnt = VFS_CopyVolumeSnapshot(vols);
    DWORD mask = 0;
    for (int i = 0; i < cnt; i++)
    {
        char ch = vols[i].letter;
        // [비트] 드라이브 글자마다 비트 하나 : A는 비트 0, B는 비트 1, C는 비트 2 …
        if (ch >= 'A' && ch <= 'Z') mask |= (1U << (ch - 'A'));
        else if (ch >= 'a' && ch <= 'z') mask |= (1U << (ch - 'a'));
    }
    // [비트] 하나도 없으면 비트 2(C:)와 비트 3(D:)을 켠다
    return mask ? mask : ((1U << 2) | (1U << 3));
}
/**
 *  드라이브의 종류 얻기
 *
 *  입력   : root (const char*) - 드라이브 경로(비어 있으면 지금 폴더)
 *  반환   : DWORD - 2 USB(이동식), 3 내장 디스크, 4 네트워크 드라이브, 1 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetDriveTypeA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_NormalizePath(), VFS_CopyAllVolumes()
 */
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
/**
 *  드라이브의 남은 공간을 클러스터 수로 얻기
 *
 *  기능   : 수가 32비트에 들어가도록 클러스터 크기를 두 배씩 키운다.
 *  입력   : root (const char*) - 드라이브 경로(비어 있으면 지금 폴더)
 *  출력   : spc (DWORD*) - 클러스터 하나의 섹터 수
 *           bps (DWORD*) - 섹터 크기(512)
 *           freeC (DWORD*) - 남은 클러스터 수
 *           totalC (DWORD*) - 전체 클러스터 수
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetDiskFreeSpaceA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_NormalizePath(), VFS_GetSpace()
 */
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
/**
 *  드라이브의 남은 공간을 바이트로 얻기
 *
 *  입력   : root (const char*) - 드라이브 경로(비어 있으면 지금 폴더)
 *  출력   : avail (QWORD*) - 프로그램이 쓸 수 있는 남은 바이트 수
 *           tot (QWORD*) - 전체 바이트 수
 *           freeB (QWORD*) - 남은 바이트 수
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetDiskFreeSpaceExA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_GetDiskFreeSpaceExW()
 *  호출하는 함수 : Win32_NormalizePath(), VFS_GetSpace()
 */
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
/**
 *  메모리 사용량 얻기
 *
 *  기능   : 4GB 위쪽 메모리까지 더한다. 32비트 값이라 4GB를 넘으면 약 4GB로 적는다.
 *  입력   : 없음
 *  출력   : lpBuf (W32_MEMORYSTATUS*) - 전체, 남은 양, 사용률
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GlobalMemoryStatus()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : GetDynamicMemoryInformation(), GetHighMemoryInformation()
 */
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
/**
 *  전역 메모리의 주소 얻기
 *
 *  입력   : hMem (W32_HANDLE) - 메모리 블록(핸들이 곧 주소다)
 *  반환   : void* - hMem 그대로(핸들이 곧 주소다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GlobalLock()
 *  등록된 표 : gs_vWin32Exports
 */
static void* WIN32_ABI w32_GlobalLock(W32_HANDLE hMem) { return hMem; }
/**
 *  전역 메모리 잠금 풀기. 할 일이 없다
 *
 *  입력   : hMem (W32_HANDLE) - 메모리 블록(핸들이 곧 주소다) (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GlobalUnlock()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_GlobalUnlock(W32_HANDLE hMem) { (void)hMem; return 1; }
/**
 *  전역 메모리의 크기 얻기
 *
 *  기능   : 실제 크기가 아니라 정해진 값을 준다.
 *  입력   : hMem (W32_HANDLE) - 메모리 블록(핸들이 곧 주소다)
 *  반환   : QWORD - 4096. hMem이 NULL이면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GlobalSize()
 *  등록된 표 : gs_vWin32Exports
 */
static QWORD WIN32_ABI w32_GlobalSize(W32_HANDLE hMem) { return hMem ? 4096ULL : 0ULL; }
/**
 *  전역 메모리의 크기 바꾸기
 *
 *  입력   : hMem (W32_HANDLE) - 메모리 블록(핸들이 곧 주소다)
 *           dwBytes (QWORD) - 바이트 수
 *           uFlags (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HANDLE - 새 주소. 모자라면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GlobalReAlloc()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_HeapReAlloc()
 */
static W32_HANDLE WIN32_ABI w32_GlobalReAlloc(W32_HANDLE hMem, QWORD dwBytes, DWORD uFlags)
{
    (void)uFlags;
    return w32_HeapReAlloc(H_HEAP_MAGIC, 0, hMem, dwBytes);
}
/**
 *  지금 시각을 1601년부터의 100나노초 수로 얻기
 *
 *  기능   : 처음 한 번만 메인보드 시계를 읽어 기준을 만들고, 그 뒤에는 밀리초 시계를 더한다. 날짜를 날수로 바꾸는 식은 3월을 한 해의
 *           시작으로 보는 방법이라 2월 29일을 따로 다루지 않아도 된다.
 *  입력   : 없음
 *  출력   : lpFT (QWORD*) - 시각
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetSystemTimeAsFileTime()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : ReadRTCDate(), ReadRTCTime(), GetTickCount()
 */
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
/**
 *  환경 변수 읽기
 *
 *  기능   : PATH, TEMP, TMP, USERNAME, COMPUTERNAME, OS만 정해진 값이 있다.
 *  입력   : lpName (const char*) - 이름
 *           nSize (DWORD) - 버퍼 크기
 *  출력   : lpBuf (char*) - 결과 글자를 받을 버퍼
 *  반환   : DWORD - 값의 길이. 없으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetEnvironmentVariableA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : k_stricmp(), strlen(), k_strncpy()
 */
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
/**
 *  컴퓨터 이름 얻기("JGOS-PC")
 *
 *  입력   : lpnSize (DWORD*) - 들어올 때는 버퍼 크기, 나갈 때는 글자 수
 *  출력   : lpBuf (char*) - 결과 글자를 받을 버퍼
 *           lpnSize (DWORD*) - 들어올 때는 버퍼 크기, 나갈 때는 글자 수
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetComputerNameA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strcpy()
 */
static W32_BOOL WIN32_ABI w32_GetComputerNameA(char* lpBuf, DWORD* lpnSize)
{
    const char* s = "JGOS-PC";
    if (!lpBuf || !lpnSize || *lpnSize < 8) return 0;
    strcpy(lpBuf, s);
    *lpnSize = 7;
    return 1;
}
/**
 *  사용자 이름 얻기("JGUser")
 *
 *  입력   : lpnSize (DWORD*) - 들어올 때는 버퍼 크기, 나갈 때는 글자 수
 *  출력   : lpBuf (char*) - 결과 글자를 받을 버퍼
 *           lpnSize (DWORD*) - 들어올 때는 버퍼 크기, 나갈 때는 글자 수
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetUserNameA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strcpy()
 */
static W32_BOOL WIN32_ABI w32_GetUserNameA(char* lpBuf, DWORD* lpnSize)
{
    const char* s = "JGUser";
    if (!lpBuf || !lpnSize || *lpnSize < 7) return 0;
    strcpy(lpBuf, s);
    *lpnSize = 6;
    return 1;
}
/**
 *  DLL 내리기
 *
 *  기능   : 실제로 내리지는 않는다. 올린 DLL은 프로그램이 끝날 때 함께 내린다.
 *  입력   : hMod (W32_HMODULE) - 모듈(DLL 또는 프로그램) 핸들
 *  반환   : W32_BOOL - 올라와 있는 모듈이면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FreeLibrary()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), w32_get_builtin_name_from_handle()
 */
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
/**
 *  메모리의 보호 방식 바꾸기. 흉내만 낸다
 *
 *  입력   : addr (void*) - 메모리 주소 (받기만 하고 쓰지 않는다)
 *           sz (QWORD) - 크기 (받기만 하고 쓰지 않는다)
 *           newProt (DWORD) - 새 보호 방식 (받기만 하고 쓰지 않는다)
 *  출력   : oldProt (DWORD*) - 옛 보호 방식(0x40, 읽기+쓰기+실행)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_VirtualProtect()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_VirtualProtect(void* addr, QWORD sz, DWORD newProt, DWORD* oldProt)
{
    (void)addr; (void)sz; (void)newProt;
    if (oldProt) *oldProt = 0x40; // PAGE_EXECUTE_READWRITE
    return 1;
}
/**
 *  리소스 찾기. 지금은 지원하지 않는다
 *
 *  입력   : hMod (W32_HMODULE) - 모듈(DLL 또는 프로그램) 핸들 (받기만 하고 쓰지 않는다)
 *           name (const char*) - 이름 (받기만 하고 쓰지 않는다)
 *           type (const char*) - 리소스 종류 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HANDLE - 항상 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FindResourceA()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_HANDLE WIN32_ABI w32_FindResourceA(W32_HMODULE hMod, const char* name, const char* type)
{ (void)hMod; (void)name; (void)type; return NULL; }
/**
 *  리소스 올리기. 지금은 지원하지 않는다
 *
 *  입력   : hMod (W32_HMODULE) - 모듈(DLL 또는 프로그램) 핸들 (받기만 하고 쓰지 않는다)
 *           hRes (W32_HANDLE) - 리소스 핸들 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HANDLE - 항상 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_LoadResource()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_HANDLE WIN32_ABI w32_LoadResource(W32_HMODULE hMod, W32_HANDLE hRes) { (void)hMod; (void)hRes; return NULL; }
/**
 *  리소스의 주소 얻기. 지금은 지원하지 않는다
 *
 *  입력   : hResData (W32_HANDLE) - 리소스 핸들 (받기만 하고 쓰지 않는다)
 *  반환   : void* - 항상 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_LockResource()
 *  등록된 표 : gs_vWin32Exports
 */
static void* WIN32_ABI w32_LockResource(W32_HANDLE hResData) { (void)hResData; return NULL; }
/**
 *  리소스의 크기 얻기. 지금은 지원하지 않는다
 *
 *  입력   : hMod (W32_HMODULE) - 모듈(DLL 또는 프로그램) 핸들 (받기만 하고 쓰지 않는다)
 *           hRes (W32_HANDLE) - 리소스 핸들 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SizeofResource()
 *  등록된 표 : gs_vWin32Exports
 */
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

/**
 *  장치 정보에 드라이버 상태를 채워 목록에 넣기
 *
 *  입력   : d (JG_HW_DEVICE*) - 장치 정보
 *           stride (DWORD) - 한 칸의 크기. 크면 확장 정보(ERROR 글 등)까지 채운다
 *           known (BOOL) - 드라이버 관리자가 아는 장치인지
 *           st (const DRIVER_STATUS*) - 드라이버 관리자가 아는 상태
 *  출력   : out (BYTE*) - 목록의 한 칸
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_EnumHardwareDevices() → jg_enum_devices() → jg_fill_driver()
 *  호출하는 곳 : jg_enum_devices()
 *  호출하는 함수 : k_strncpy(), memset(), memcpy()
 */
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
        memset(ex, 0, sizeof(*ex));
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
    memcpy(out, d, sizeof(*d));
}

typedef struct {
    char  letter;
    BYTE  isUsb;
    BYTE  readOnly;         // VFS_RO_...
    BYTE  pad;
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
static char gs_jgLaunchArgs[VFS_MAX_PATH + 16];
/**
 *  프로그램을 따로 실행하는 태스크
 *
 *  기능   : gs_jgLaunchPath와 gs_jgLaunchArgs를 읽어 실행한다. 부른 앱이 새 프로그램이 뜰 때까지 멈추지 않게 하려는 것이다.
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_LaunchFile() → (태스크) jg_async_launch_task()
 *  호출하는 곳 : w32_JG_LaunchFile()(주소를 넘김)
 *  호출하는 함수 : k_strncpy(), Win32_ExecutePEWithError()
 */
static void jg_async_launch_task(void)
{
    char lp[256], la[sizeof(gs_jgLaunchArgs)], err[128];
    k_strncpy(lp, gs_jgLaunchPath, sizeof(lp));
    k_strncpy(la, gs_jgLaunchArgs, sizeof(la));
    err[0] = '\0';
    Win32_ExecutePEWithError(lp, la, FALSE, err, sizeof(err));
}

/**
 *  붙어 있는 드라이브 목록 얻기
 *
 *  입력   : maxCount (int) - outBuf에 담을 수 있는 최대 개수
 *           bRescan (int) - 0이 아니면 장치를 다시 살핀 뒤 답한다
 *  출력   : outBuf (JG_VOL_INFO*) - 결과를 받을 배열
 *  반환   : int - 드라이브 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : VFS_RescanAll(), VFS_CopyAllVolumes(), memset(), k_strncpy()
 */
static int WIN32_ABI w32_JG_GetVolumes(JG_VOL_INFO* outBuf, int maxCount, int bRescan)
{
    if (bRescan) VFS_RescanAll();
    if (!outBuf || maxCount <= 0) return 0;
    VFS_VOLUME_INFO vols[VFS_MAX_VOLUMES];
    int cnt = VFS_CopyAllVolumes(vols);
    if (cnt > maxCount) cnt = maxCount;
    for (int i = 0; i < cnt; i++)
    {
        memset(&outBuf[i], 0, sizeof(JG_VOL_INFO));
        outBuf[i].letter = vols[i].letter;
        outBuf[i].isUsb  = (vols[i].bus == BLOCKDEV_BUS_USB) ? 1 : 0;
        outBuf[i].readOnly = vols[i].readOnly;
        k_strncpy(outBuf[i].fsName, vols[i].fsTypeName ? vols[i].fsTypeName : "FS", sizeof(outBuf[i].fsName));
        k_strncpy(outBuf[i].busName, vols[i].busName ? vols[i].busName : "DISK", sizeof(outBuf[i].busName));
        k_strncpy(outBuf[i].devName, vols[i].devName, sizeof(outBuf[i].devName));
        outBuf[i].sizeMB = vols[i].sizeMB;
    }
    return cnt;
}

/**
 *  디스크 하나의 상태와 파티션 얻기
 *
 *  입력   : index (int) - 디스크 번호 (0부터)
 *           size (int) - out의 바이트 수. 커널의 구조체와 다르면 거절한다
 *  출력   : out (void*) - VFS_DISK_INFO
 *  반환   : int - 있으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetDisk()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : VFS_GetDisk()
 */
static int WIN32_ABI w32_JG_GetDisk(int index, void* out, int size)
{
    return out && size == (int)sizeof(VFS_DISK_INFO) && VFS_GetDisk(index, (VFS_DISK_INFO*)out);
}

/**
 *  내장 디스크를 보호하는 방법을 얻거나 바꾸기. 설정 파일에도 남는다
 *
 *  입력   : mode (int) - VFS_GUARD_..., 음수면 묻기만 한다
 *  반환   : int - 지금의 방법
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_DiskGuard()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : VFS_SetGuard()
 */
static int WIN32_ABI w32_JG_DiskGuard(int mode)
{
    if (mode >= VFS_GUARD_OFF && mode <= VFS_GUARD_ALL)
    {
        g_stUserSettings.iDiskGuard = mode;
        VFS_SetGuard(mode);
    }
    return g_stUserSettings.iDiskGuard;
}

/**
 *  다른 컴퓨터의 공유 폴더를 드라이브로 연결하기(FS/smb.h). 글자는 모두 UTF-8
 *
 *  입력   : server (const char*) - 서버의 주소나 이름
 *           share (const char*) - 공유 이름
 *           user (const char*) - 사용자 이름
 *           password (const char*) - 비밀번호
 *           remember (int) - 0이 아니면 다음 부팅 때도 연결하도록 저장한다
 *  반환   : int - 드라이브 글자. 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : SMB_Connect()
 */
static int WIN32_ABI w32_JG_SmbConnect(const char* server, const char* share, const char* user, const char* password, int remember)
{
    return server && share && user && password ? SMB_Connect(server, share, user, password, remember != 0) : 0;
}
/**
 *  공유 폴더 드라이브 끊기
 *
 *  입력   : letter (int) - 드라이브 글자
 *  반환   : int - 끊었으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDisconnect()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : SMB_Disconnect()
 */
static int WIN32_ABI w32_JG_SmbDisconnect(int letter) { return SMB_Disconnect((char)letter) ? 1 : 0; }
/**
 *  다른 컴퓨터의 공유 이름 목록 얻기
 *
 *  입력   : server (const char*) - 서버의 주소나 이름
 *           user (const char*) - 사용자 이름
 *           password (const char*) - 비밀번호
 *           cap (int) - 결과 버퍼의 크기
 *  출력   : out (char*) - 이름 목록(줄바꿈으로 나눔)
 *  반환   : int - 공유 수. 실패하면 음수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbShares()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : SMB_ListShares()
 */
static int WIN32_ABI w32_JG_SmbShares(const char* server, const char* user, const char* password, char* out, int cap)
{
    return server && user && password && out && cap > 1 ? SMB_ListShares(server, user, password, out, cap) : -1;
}
/**
 *  연결된 공유 폴더 드라이브 목록 얻기
 *
 *  입력   : cap (int) - 결과 버퍼의 크기
 *  출력   : out (char*) - 드라이브마다 한 줄
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDrives()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : SMB_List()
 */
static void WIN32_ABI w32_JG_SmbDrives(char* out, int cap) { if (out && cap > 1) SMB_List(out, cap); }
/**
 *  마지막 공유 폴더 오류를 글자로 얻기
 *
 *  입력   : cap (int) - 결과 버퍼의 크기
 *  출력   : out (char*) - 오류 글
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbError()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : k_strncpy(), SMB_LastError()
 */
static void WIN32_ABI w32_JG_SmbError(char* out, int cap) { if (out && cap > 1) k_strncpy(out, SMB_LastError(), cap); }

/**
 *  폴더 안의 파일 목록 얻기
 *
 *  입력   : path (const char*) - 파일 경로
 *           maxCount (int) - outBuf에 담을 수 있는 최대 개수
 *  출력   : outBuf (JG_DIR_ENTRY*) - 결과를 받을 배열
 *  반환   : int - 항목 수. 실패하면 음수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ListDir()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : AllocateMemory(), VFS_ListDir(), memset(), k_strncpy(), FreeMemory()
 */
static int WIN32_ABI w32_JG_ListDir(const char* path, JG_DIR_ENTRY* outBuf, int maxCount)
{
    if (!path || !outBuf || maxCount <= 0) return -1;
    if (maxCount > 65536) maxCount = 65536;
    VFS_DIRENTRY* tmp = (VFS_DIRENTRY*)AllocateMemory((QWORD)maxCount * sizeof(VFS_DIRENTRY));
    if (!tmp) return -1;
    int cnt = VFS_ListDir(path, tmp, maxCount);
    for (int i = 0; i < cnt; i++)
    {
        memset(&outBuf[i], 0, sizeof(JG_DIR_ENTRY));
        k_strncpy(outBuf[i].name, tmp[i].name, sizeof(outBuf[i].name));
        outBuf[i].isDir = tmp[i].isDir ? 1U : 0U;
        outBuf[i].size  = tmp[i].size;
    }
    FreeMemory(tmp);
    return cnt;
}

/**
 *  파일 작업 하나 하기
 *
 *  입력   : op (int) - 0 복사, 1 옮기기, 2 지우기, 3 폴더 만들기, 4 이름 바꾸기
 *           src (const char*) - 원본 경로
 *           dst (const char*) - 대상 경로나 새 이름
 *  반환   : int - 성공하면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : VFS_CopyRecursive(), VFS_MoveRecursive(), VFS_IsDirectory(), VFS_DeleteDir(), VFS_DeleteFile(), VFS_CreateDir(), VFS_Rename()
 */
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

/**
 *  글자가 suf로 끝나는지 대소문자를 가리지 않고 확인
 *
 *  입력   : s (const char*) - 글자(0으로 끝남)
 *           suf (const char*) - 끝 글자(예: ".png")
 *  반환   : int - 맞으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → jg_ends_ci()
 *  호출하는 곳 : w32_ShellExecuteA(), w32_JG_LaunchFile()
 */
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

/**
 *  없는 이름으로만 파일을 만들어 쓰기(최대 32MB)
 *
 *  입력   : path (const char*) - 파일 경로
 *           data (const void*) - 내용
 *           size (DWORD) - 바이트 수
 *  반환   : int - 성공하면 1. 같은 이름이 이미 있으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_WriteNewFile()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strlen(), Win32_NormalizePath(), VFS_WriteNewFile()
 */
static int WIN32_ABI w32_JG_WriteNewFile(const char* path, const void* data, DWORD size)
{
    if (!path || !data || strlen(path) >= VFS_MAX_PATH || size > 32U * 1024 * 1024)
        return 0;
    char normalized[VFS_MAX_PATH];
    Win32_NormalizePath(path, normalized, sizeof(normalized));
    return VFS_WriteNewFile(normalized, data, size) ? 1 : 0;
}

/**
 *  정해진 크기의 파일 자리를 미리 잡기
 *
 *  기능   : 내용은 정해져 있지 않으며, JG_OpenUpdate()로 열어 채운다. 같은 이름의 파일은 바뀐다.
 *  입력   : path (const char*) - 파일 경로
 *           size (QWORD) - 바이트 수
 *  반환   : int - 성공하면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ReserveFile()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strlen(), Win32_NormalizePath(), VFS_ReserveFile()
 */
static int WIN32_ABI w32_JG_ReserveFile(const char* path, QWORD size)
{
    if (!path || strlen(path) >= VFS_MAX_PATH) return 0;
    char normalized[VFS_MAX_PATH];
    Win32_NormalizePath(path, normalized, sizeof(normalized));
    return VFS_ReserveFile(normalized, size) ? 1 : 0;
}

/**
 *  64KB보다 큰 파일을 아무 위치에서나 읽고 쓰도록 열기
 *
 *  기능   : 쓴 내용은 메모리에 모으지 않고 디스크에 바로 간다. 크기는 바꿀 수 없다. 토렌트가 받은 조각을 쓸 때 쓴다.
 *  입력   : path (const char*) - 파일 경로
 *  반환   : W32_HANDLE - 파일 핸들. 실패하면 INVALID_HANDLE_VALUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_OpenUpdate()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), strlen(), memset(), Win32_NormalizePath(), AllocateMemory(), VFS_UpdaterOpen(), VFS_UpdaterClose(), FreeMemory()
 */
static W32_HANDLE WIN32_ABI w32_JG_OpenUpdate(const char* path)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int slot;
    if (!pProc || !path || strlen(path) >= VFS_MAX_PATH) return W32_INVALID_HANDLE_VALUE;
    for (slot = 0; slot < WIN32_MAX_FILES && pProc->files[slot].used; slot++) {}
    if (slot == WIN32_MAX_FILES) return W32_INVALID_HANDLE_VALUE;
    WIN32_FILE* f = &pProc->files[slot];
    memset(f, 0, sizeof(WIN32_FILE));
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

/**
 *  없는 이름으로만 폴더 만들기
 *
 *  입력   : path (const char*) - 파일 경로
 *  반환   : int - 성공하면 1. 이미 있으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_CreateNewDirectory()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strlen(), Win32_NormalizePath(), VFS_CreateNewDir()
 */
static int WIN32_ABI w32_JG_CreateNewDirectory(const char* path)
{
    if (!path || strlen(path) >= VFS_MAX_PATH) return 0;
    char normalized[VFS_MAX_PATH];
    Win32_NormalizePath(path, normalized, sizeof(normalized));
    return VFS_CreateNewDir(normalized) ? 1 : 0;
}

/**
 *  파일을 확장자에 맞는 앱으로 열기
 *
 *  기능   : .exe는 그대로 실행하고, 그림/zip/pdf/docx/xlsx/토렌트/영상/소리/글 파일은 WinApps의 해당 앱을 모든 드라이브에서 찾아 연다.
 *           html이나 앱이 없는 그림은 웹 브라우저로, 나머지는 커널의 파일 보기(LaunchFileViewer)로 연다.
 *  입력   : path (const char*) - 파일 경로
 *           errCap (int) - errBuf의 크기
 *  출력   : errBuf (char*) - 오류 글(지금은 비워 두기만 한다)
 *  반환   : int - 열기를 시작했으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_LaunchFile()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_ShellExecuteA()
 *  호출하는 함수 : jg_ends_ci(), k_strncpy(), CreateTask(), jg_async_launch_task()(주소를 넘김), VFS_CopyVolumeSnapshot(), Win32_ResolveAppExePath(), strcmp(), sprintf(), LaunchFileViewer()
 */
static int WIN32_ABI w32_JG_LaunchFile(const char* path, char* errBuf, int errCap)
{
    if (!path || !path[0] || strlen(path) >= VFS_MAX_PATH) return 0;
    if (errBuf && errCap > 0) errBuf[0] = '\0';

    if (jg_ends_ci(path, ".exe"))
    {
        k_strncpy(gs_jgLaunchPath, path, sizeof(gs_jgLaunchPath));
        gs_jgLaunchArgs[0] = '\0';
        // [비트] 낮은 우선순위의 스레드로 만든다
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
                    sprintf(gs_jgLaunchArgs, "\"%s\"", path);
                else
                    k_strncpy(gs_jgLaunchArgs, path, sizeof(gs_jgLaunchArgs));
                // [비트] 낮은 우선순위의 스레드로 만든다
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
                sprintf(gs_jgLaunchArgs, "file://%s", path);
                // [비트] 낮은 우선순위의 스레드로 만든다
                return (CreateTask(TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0,
                                   (QWORD)jg_async_launch_task, TASK_LOADBALANCINGID) != NULL) ? 1 : 0;
            }
        }
    }
    return LaunchFileViewer(path) ? 1 : 0;
}

/**
 *  화면 해상도 얻기
 *
 *  입력   : 없음
 *  출력   : outCurW (int*) - 지금 쓰는 너비
 *           outCurH (int*) - 지금 쓰는 높이
 *           outPhysW (int*) - 모니터의 실제 너비
 *           outPhysH (int*) - 모니터의 실제 높이
 *           outBpp (int*) - 픽셀 하나의 비트 수
 *  반환   : int - 항상 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetDisplayInfo()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : GetScreenArea(), GetPhysicalDisplayResolution(), GetWindowManager(), GetRectangleWidth(), GetRectangleHeight()
 */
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

/**
 *  화면 해상도 바꾸기
 *
 *  입력   : width (int) - 너비
 *           height (int) - 높이
 *  반환   : int - 바꿨으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : SetDisplayResolution()
 */
static int WIN32_ABI w32_JG_SetDisplayResolution(int width, int height)
{
    return SetDisplayResolution(width, height) ? 1 : 0;
}

/**
 *  모니터의 배치 얻기
 *
 *  입력   : count (int) - v의 칸 수 (13 이상)
 *  출력   : v (int*) - 0: 모니터 수, 1: 배치(0 = 1번만, 1 = 복사, 2 = 확장, 3 = 2번만), 2: 다른 모니터의 자리(0 = 오른쪽, 1 = 왼쪽, 2 = 위, 3 = 아래),
 *                      3, 4: 1번과 2번의 회전(90도씩), 5: 주 모니터, 6, 7: 해상도(0 = 모니터 그대로),
 *                      8, 9: 1번의 크기, 10, 11: 2번의 크기, 12: 2번이 화면을 얻는 방법
 *  반환   : int - 성공이면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetDisplayLayout()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Display_GetLayout(), Display_GetCount(), Display_GetSize(), Display_GetKind()
 */
static int WIN32_ABI w32_JG_GetDisplayLayout(int* v, int count)
{
    DISPLAYLAYOUT l;
    if (!v || count < 13) return 0;
    Display_GetLayout(&l);
    v[0] = Display_GetCount();
    v[1] = l.iMode; v[2] = l.iSide; v[3] = l.viRotation[0]; v[4] = l.viRotation[1]; v[5] = l.iMain; v[6] = l.iWidth; v[7] = l.iHeight;
    Display_GetSize(0, &v[8], &v[9]);
    Display_GetSize(1, &v[10], &v[11]);
    v[12] = Display_GetKind();
    return 1;
}

/**
 *  모니터의 배치 바꾸기
 *
 *  입력   : v (const int*) - w32_JG_GetDisplayLayout()의 1~7번 칸
 *           save (int) - 1이면 다음 부팅에도 쓰도록 남긴다
 *  반환   : int - 바꿨으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayLayout()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Display_SetLayout(), Display_Save()
 */
static int WIN32_ABI w32_JG_SetDisplayLayout(const int* v, int save)
{
    if (!v) return 0;
    DISPLAYLAYOUT l = { v[1], v[2], { v[3], v[4] }, v[5], v[6], v[7] };
    DISPLAYLAYOUT now;
    Display_GetLayout(&now);
    // 저장만 할 때는 화면을 다시 만들지 않는다
    if (memcmp(&l, &now, sizeof(l)) != 0 && !Display_SetLayout(&l)) return 0;
    if (save) Display_Save();
    return 1;
}

/**
 *  모니터마다 번호 보이기 (1.5초)
 *
 *  입력   : 없음
 *  반환   : int - 항상 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_IdentifyDisplays()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Display_Identify()
 */
static int WIN32_ABI w32_JG_IdentifyDisplays(void)
{
    Display_Identify();
    return 1;
}

/**
 *  앱의 기록을 JGOSDBG.LOG에 남기기
 *
 *  기능   : 글자가 아닌 것은 빈칸으로 바꾸고 200바이트까지만 남긴다
 *  입력   : s (const char*) - 남길 글
 *  반환   : 없음
 *  콜스택 : Win32 앱 → GetProcAddress("JG_DebugLog") → w32_JG_DebugLog()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : DebugLog_Write()
 */
static void WIN32_ABI w32_JG_DebugLog(const char* s)
{
    char v[201];
    int n = 0;
    if (!s) return;
    for (; s[n] && n < 200; n++) v[n] = (BYTE)s[n] < 32 ? ' ' : s[n];
    v[n] = 0;
    DebugLog_Write("APP", "%s", v);
}

/**
 *  PCI와 USB 장치 목록 만들기
 *
 *  기능   : 장치마다 제조사/제품 번호, 종류, 위치, 드라이버 상태를 채운다.
 *  입력   : maxCount (int) - outBuf에 담을 수 있는 최대 개수
 *           stride (DWORD) - 한 칸의 크기(옛 앱과 새 앱의 구조체 크기가 다르다)
 *  출력   : out (BYTE*) - 장치 목록
 *  반환   : int - 장치 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_EnumHardwareDevices() → jg_enum_devices()
 *  호출하는 곳 : w32_JG_EnumHardwareDevices(), w32_JG_EnumHardwareDevicesEx()
 *  호출하는 함수 : memset(), pci_configRead(), sprintf(), DriverManager_GetPciStatus(), jg_fill_driver(), usb_acquireDevice(), usb_releaseDevice(), k_strncpy(), DriverManager_GetUsbStatus()
 */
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
        memset(d, 0, sizeof(*d));
        d->busType = 1;
        d->vendorId = p->vendorID;
        d->deviceId = p->deviceID;
        DWORD subsys = pci_configRead(p, 0x2C, 4);
        // [비트] PCI 설정 0x2C의 아래 16비트는 하위 제조사 번호, 위 16비트는 하위 제품 번호다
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

        sprintf(d->hwId, "PCI\\VEN_%04X&DEV_%04X", (DWORD)p->vendorID, (DWORD)p->deviceID);
        sprintf(d->compatId, "PCI\\CC_%02X%02X%02X", (DWORD)p->classID, (DWORD)p->subclassID, (DWORD)p->interfaceID);
        BOOL known = DriverManager_GetPciStatus(p, &st);
        jg_fill_driver(d, out + (QWORD)count++ * stride, stride, known, &st);
    }

    // 2. Enumerate all live USB devices (xHCI/EHCI/OHCI/UHCI/Hubs)
    for (int i = 0; i < USB_MAX_REGISTERED_DEVICES && count < maxCount; i++)
    {
        usb_device_t* udev = usb_acquireDevice(i);
        if (!udev) continue;
        if (udev->vendor == 0 && udev->product == 0) { usb_releaseDevice(udev); continue; }
        memset(d, 0, sizeof(*d));
        d->busType = 2;
        d->vendorId = udev->vendor;
        d->deviceId = udev->product;
        // [비트] 아래 8비트만 쓴다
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
        sprintf(d->hwId, "USB\\VID_%04X&PID_%04X", (DWORD)udev->vendor, (DWORD)udev->product);
        sprintf(d->compatId, "USB\\CLASS_%02X&SUBCLASS_%02X", (DWORD)d->classCode, (DWORD)d->subclassCode);
        if (udev->productName[0]) k_strncpy(d->devDesc, udev->productName, sizeof(d->devDesc));
        BOOL known = DriverManager_GetUsbStatus(udev, &st);
        jg_fill_driver(d, out + (QWORD)count++ * stride, stride, known, &st);
        usb_releaseDevice(udev);
    }

    return count;
}

/**
 *  장치 목록 얻기(옛 구조체)
 *
 *  입력   : maxCount (int) - outBuf에 담을 수 있는 최대 개수
 *  출력   : outBuf (JG_HW_DEVICE*) - 결과를 받을 배열
 *  반환   : int - 장치 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_EnumHardwareDevices()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : jg_enum_devices()
 */
static int WIN32_ABI w32_JG_EnumHardwareDevices(JG_HW_DEVICE* outBuf, int maxCount)
{
    return jg_enum_devices((BYTE*)outBuf, maxCount, sizeof(JG_HW_DEVICE));
}

/**
 *  장치 목록 얻기(확장 구조체)
 *
 *  입력   : maxCount (int) - outBuf에 담을 수 있는 최대 개수
 *           structSize (DWORD) - 앱이 아는 구조체의 크기
 *  출력   : outBuf (void*) - 결과를 받을 배열
 *  반환   : int - 장치 수. 구조체가 너무 작으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_EnumHardwareDevicesEx()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : jg_enum_devices()
 */
static int WIN32_ABI w32_JG_EnumHardwareDevicesEx(void* outBuf, int maxCount, DWORD structSize)
{
    return structSize >= sizeof(JG_HW_DEVICE_EX) ? jg_enum_devices((BYTE*)outBuf, maxCount, structSize) : 0;
}

/**
 *  .inf와 딸린 파일을 WinApps/Drivers로 복사하고, 맞는 장치에 드라이버를 시작하기
 *
 *  입력   : infPath (const char*) - .inf 파일의 경로
 *           messageCap (DWORD) - message 버퍼의 크기
 *  출력   : message (char*) - 결과를 설명하는 글
 *  반환   : int - 성공하면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_InstallDriver()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_NormalizePath(), DriverManager_InstallInf()
 */
static int WIN32_ABI w32_JG_InstallDriver(const char* infPath, char* message, DWORD messageCap)
{
    char path[256];
    if (!infPath || !message || messageCap == 0) return 0;
    Win32_NormalizePath(infPath, path, sizeof(path));
    return DriverManager_InstallInf(path, message, (int)messageCap) ? 1 : 0;
}

/**
 *  설치한 드라이버 켜기(1), 끄기(2), 지우기(3)
 *
 *  입력   : op (int) - DRIVER_CONTROL_...
 *           infPath (const char*) - 드라이버 폴더 안의 .inf
 *           messageCap (DWORD) - message 버퍼의 크기
 *  출력   : message (char*) - 결과를 설명하는 글
 *  반환   : int - 성공하면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_DriverControl()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_NormalizePath(), DriverManager_Control()
 */
static int WIN32_ABI w32_JG_DriverControl(int op, const char* infPath, char* message, DWORD messageCap)
{
    char path[256];
    if (!infPath || !message || messageCap == 0) return 0;
    Win32_NormalizePath(infPath, path, sizeof(path));
    return DriverManager_Control(op, path, message, (int)messageCap) ? 1 : 0;
}

/**
 *  드라이버가 JgDeviceRegister()로 등록한 장치를 부르기
 *
 *  입력   : name (const char*) - 드라이버가 정한 이름
 *           code (DWORD) - 드라이버가 정한 명령
 *           in, inLen, outCap - 주는 자료와 받을 버퍼의 크기
 *  출력   : out, returned - 받은 자료와 그 크기
 *  반환   : int - 드라이버의 NTSTATUS (0 이상이면 성공), 그런 장치가 없으면 0xC000000E
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_DriverCall()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : DriverClass_Call()
 */
static int WIN32_ABI w32_JG_DriverCall(const char* name, DWORD code, const void* in, DWORD inLen, void* out, DWORD outCap, DWORD* returned)
{
    if (!name) return (int)0xC000000D;
    return DriverClass_Call(name, code, in, inLen, out, outCap, returned);
}

/**
 *  Drivers 폴더를 다시 읽어 새 드라이버를 찾기
 *
 *  입력   : messageCap (DWORD) - message 버퍼의 크기
 *  출력   : message (char*) - 결과를 설명하는 글
 *  반환   : int - 성공하면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_RescanDrivers()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : DriverManager_Rescan()
 */
static int WIN32_ABI w32_JG_RescanDrivers(char* message, DWORD messageCap)
{
    return (message && messageCap > 0 && DriverManager_Rescan(message, (int)messageCap)) ? 1 : 0;
}

/**
 *  앱이 직접 움직이는 장치라고 표시하기
 *
 *  기능   : wifimgr.exe처럼 드라이버 역할까지 하는 앱이 부른다. 표시만 할 뿐이고, 드라이버 파일이 동작하는지는 드라이버 관리자가 정한다.
 *  입력   : hwId (const char*) - 장치의 하드웨어 ID
 *           devDesc (const char*) - 장치 이름
 *           provider (const char*) - 만든 곳 (받기만 하고 쓰지 않는다)
 *           driverVer (const char*) - 드라이버 버전 (받기만 하고 쓰지 않는다)
 *           infPath (const char*) - .inf 파일의 경로 (받기만 하고 쓰지 않는다)
 *           sysName (const char*) - .sys 파일 이름 (받기만 하고 쓰지 않는다)
 *           sysEntryRva (DWORD) - 시작 함수의 위치 (받기만 하고 쓰지 않는다)
 *           status (DWORD) - 상태 (받기만 하고 쓰지 않는다)
 *  반환   : int - 표시했으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_BindWinDriver()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), DriverManager_SetUserMode()
 */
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

/**
 *  붙어 있는 USB 장치 목록 얻기
 *
 *  입력   : maxCount (int) - outBuf에 담을 수 있는 최대 개수
 *  출력   : outBuf (JG_USB_DEV_INFO*) - 결과를 받을 배열
 *  반환   : int - 장치 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbEnumDevices()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : usb_acquireDevice(), usb_releaseDevice(), memset(), k_strncpy()
 */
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
        memset(d, 0, sizeof(*d));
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

/**
 *  USB 장치의 엔드포인트 목록 얻기
 *
 *  입력   : devIndex (DWORD) - 장치 번호
 *           maxEps (int) - 최대 개수
 *  출력   : outEps (JG_USB_EP_INFO*) - 주소(비트 7 = 입력), 종류, 한 번에 보내는 최대 크기
 *  반환   : int - 엔드포인트 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbGetEndpoints()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : usb_acquireDevice(), usb_releaseDevice()
 */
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
        // [비트] 엔드포인트 번호(비트 0~3)에 방향(비트 7, 1 = 장치에서 컴퓨터로)을 붙여 USB 표준의 주소 모양으로 만든다
        outEps[cnt].epAddr    = (BYTE)((ep->address & 0x0FU) | ((ep->dir == EP_IN) ? 0x80U : 0x00U));
        outEps[cnt].epType    = (BYTE)ep->type;
        outEps[cnt].maxPacket = ep->mps;
        cnt++;
    }
    usb_releaseDevice(u);
    return cnt;
}

/**
 *  USB 컨트롤러가 닿지 못할 수 있는 4GB 위쪽 버퍼의 복사본
 *
 *  입력   : buffer (const void*) - 원래 버퍼
 *           length (DWORD) - 길이(바이트)
 *  반환   : void* - 복사본의 주소. 모자라면 NULL. 다 쓰면 FreeMemory()로 돌려줘야 한다
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → w32_usb_low()
 *  호출하는 곳 : w32_JG_UsbControlTransfer(), w32_JG_UsbBulkTransfer()
 *  호출하는 함수 : AllocateMemory(), memcpy()
 */
static void* w32_usb_low(const void* buffer, DWORD length)
{
    void* p = AllocateMemory(length ? length : 16);
    if (p) memcpy(p, buffer, (int)length);
    return p;
}

/**
 *  USB 제어 전송 하기
 *
 *  기능   : 버퍼가 4GB 위쪽에 있으면 아래쪽 복사본으로 자기 자신을 다시 부른 뒤 결과를 옮긴다.
 *  입력   : req (const JG_USB_CTRL_REQ*) - 장치 번호, 요청 종류, 요청 번호, 값, 버퍼. 입력이면 버퍼가 채워진다
 *  출력   : req (const JG_USB_CTRL_REQ*) - 장치 번호, 요청 종류, 요청 번호, 값, 버퍼. 입력이면 버퍼가 채워진다
 *  반환   : int - 성공하면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : IsHighMemory(), w32_usb_low(), memcpy(), FreeMemory(), usb_acquireDevice(), usb_controlIn(), usb_controlSet(), usb_controlOut(), usb_releaseDevice()
 */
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
        if (req->isIn) memcpy(req->buffer, low.buffer, (int)req->length);
        FreeMemory(low.buffer);
        return done;
    }
    usb_device_t* u = usb_acquireDevice((int)req->devIndex);
    if (!u) return 0; // unplugged
    // [비트] 요청의 16비트 값을 위 8비트와 아래 8비트로 나눈다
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

/**
 *  USB 벌크 전송 하기(최대 64KB)
 *
 *  기능   : 주소와 방향이 맞는 벌크 엔드포인트를 찾아 보낸다.
 *  입력   : req (const JG_USB_BULK_REQ*) - 장치 번호, 엔드포인트 주소, 버퍼, 길이, 방향. 입력이면 버퍼가 채워진다
 *  출력   : req (const JG_USB_BULK_REQ*) - 장치 번호, 엔드포인트 주소, 버퍼, 길이, 방향. 입력이면 버퍼가 채워진다
 *  반환   : int - 옮긴 바이트 수. 실패하면 음수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : IsHighMemory(), w32_usb_low(), memcpy(), FreeMemory(), usb_acquireDevice(), usb_releaseDevice(), usb_bulkIn(), memset(), usb_constructTransfer(), usb_outTransaction() 외 3개
 */
static int WIN32_ABI w32_JG_UsbBulkTransfer(const JG_USB_BULK_REQ* req)
{
    if (!req || !req->buffer || req->length == 0 || req->length > 65536U) return -1;
    if (IsHighMemory(req->buffer))
    {
        JG_USB_BULK_REQ low = *req;
        low.buffer = w32_usb_low(req->buffer, req->length);
        if (!low.buffer) return -1;
        int done = w32_JG_UsbBulkTransfer(&low);
        if (req->isIn && done > 0) memcpy(req->buffer, low.buffer, done);
        FreeMemory(low.buffer);
        return done;
    }
    usb_device_t* u = usb_acquireDevice((int)req->devIndex);
    if (!u) return -1; // unplugged

    usb_endpoint_t* targetEp = NULL;
    usb_endpointDir_t wantDir = req->isIn ? EP_IN : EP_OUT;
    // [비트] 주소의 비트 0~3이 엔드포인트 번호다(방향은 isIn으로 따로 받는다)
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
    memset(&xfer, 0, sizeof(xfer));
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

/**
 *  드라이버 파일(.sys)이 커널에서 도는 내장 무선랜의 정보 얻기(WinApps/jgwlan.h)
 *
 *  입력   : index (DWORD) - 번호(0부터)
 *  출력   : out (DRIVER_WLAN_INFO*) - 무선랜 정보
 *  반환   : int - 있으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_WlanGetInfo()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : DriverKernel_WlanGetInfo()
 */
static int WIN32_ABI w32_JG_WlanGetInfo(DWORD index, DRIVER_WLAN_INFO* out)
{
    return (out && DriverKernel_WlanGetInfo(index, out)) ? 1 : 0;
}

/**
 *  무선랜에 명령 보내기(찾기, 연결 등)
 *
 *  입력   : index (DWORD) - 번호(0부터)
 *           request (const JG_WLAN_REQUEST*) - 명령
 *  반환   : int - 드라이버가 돌려준 상태 값(0 성공)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_WlanControl()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : DriverKernel_WlanControl()
 */
static int WIN32_ABI w32_JG_WlanControl(DWORD index, const JG_WLAN_REQUEST* request)
{
    return request ? DriverKernel_WlanControl(index, request) : STATUS_INVALID_PARAMETER;
}

/**
 *  무선랜으로 802.11 프레임 보내기
 *
 *  입력   : index (DWORD) - 번호(0부터)
 *           frame (const void*) - 보낼 프레임
 *           length (DWORD) - 길이(바이트)
 *  반환   : int - 보냈으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_WlanSend()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : DriverKernel_WlanSend()
 */
static int WIN32_ABI w32_JG_WlanSend(DWORD index, const void* frame, DWORD length)
{
    return (frame && DriverKernel_WlanSend(index, frame, length)) ? 1 : 0;
}

/**
 *  무선랜이 받은 프레임 하나 꺼내기
 *
 *  입력   : index (DWORD) - 번호(0부터)
 *           capacity (DWORD) - buffer의 크기
 *           timeoutMs (DWORD) - 기다릴 시간(밀리초)
 *  출력   : buffer (void*) - 받은 프레임
 *  반환   : int - 프레임 길이. 없으면 0, 오류이면 음수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_WlanReceive()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : DriverKernel_WlanReceive()
 */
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

/**
 *  가상 랜카드의 읽기 함수. 쓰지 않는다(받은 프레임은 큐로 바로 넣는다)
 *
 *  입력   : buf (char*) - 결과 글자를 받을 버퍼 (받기만 하고 쓰지 않는다)
 *           len (unsigned) - 길이 (받기만 하고 쓰지 않는다)
 *  반환   : unsigned - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_NetTapRegister() → (콜백) jg_tap_read_stub()
 *  호출하는 곳 : w32_JG_NetTapRegister()(주소를 넘김)
 */
static unsigned jg_tap_read_stub(char* buf, unsigned len)
{
    (void)buf; (void)len;
    return 0;
}

/**
 *  확인만 하는 TCP 조각인지 판단
 *
 *  기능   : 자료도 옵션(SACK 등)도 없는 IPv4 TCP ACK이면 참이다. 길이 40바이트의 IP 패킷, 프로토콜 6, 머리말 20바이트, 플래그가 ACK
 *           하나인지 본다.
 *  입력   : f (const BYTE*) - 이더넷 프레임
 *           len (unsigned) - 프레임 길이
 *  반환   : int - 맞으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_NetTapRegister() → (콜백) jg_tap_write_cb() → jg_tap_pure_ack()
 *  호출하는 곳 : jg_tap_write_cb()
 */
static int jg_tap_pure_ack(const BYTE* f, unsigned len)
{
    return len >= 54 && f[12] == 0x08 && f[13] == 0x00 && f[14] == 0x45 && f[16] == 0 && f[17] == 40 &&
           // [비트] TCP 머리말 길이(위 4비트, 4바이트 단위)가 5 = 20바이트이고, 플래그가 0x10(ACK) 하나뿐인지 본다
           f[23] == 6 && (f[46] >> 4) == 5 && f[47] == 0x10;
}

/**
 *  커널이 가상 랜카드로 보내는 프레임을 큐에 넣기
 *
 *  기능   : 앞 칸이 아직 나가지 않은 같은 연결의 순수 ACK이면 새 ACK로 덮어쓴다. 무선이 느릴 때 ACK가 큐를 채우지 않게 하려는 것이다.
 *  입력   : buf (char*) - 보낼 프레임
 *           len (unsigned) - 프레임 길이
 *  반환   : unsigned - 넣은 바이트 수. 큐가 가득 찼으면 0
 *  콜스택 : net_send() → netdev_write() → jg_tap_write_cb()  (꺼내는 쪽은 앱의 w32_JG_NetTapTxPop())
 *  호출하는 곳 : w32_JG_NetTapRegister()(주소를 넘김)
 *  호출하는 함수 : LockForSpinLock(), jg_tap_pure_ack(), memcmp(), memcpy(), UnlockForSpinLock(), GetTickCount()
 */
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
        if (jg_tap_pure_ack(o, last->len) && memcmp(n, o, 12) == 0 && memcmp(n + 26, o + 26, 12) == 0)
        {
            // [비트] 네트워크 순서(큰 자리부터)로 온 4바이트를 합쳐 ACK 번호를 만든다
            DWORD an = ((DWORD)n[42] << 24) | ((DWORD)n[43] << 16) | ((DWORD)n[44] << 8) | n[45];
            DWORD ao = ((DWORD)o[42] << 24) | ((DWORD)o[43] << 16) | ((DWORD)o[44] << 8) | o[45];
            if ((int)(an - ao) > 0)     /* equal ones report a loss and have to stay */
            {
                memcpy(last->data, buf, len);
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
    memcpy(gs_tapTxRing[gs_tapTxHead].data, buf, len);
    gs_tapTxHead = next;
    if (gs_tapDev) gs_tapDev->info_tx += len;
    UnlockForSpinLock(&gs_tapLock);
    return len;
}

/**
 *  앱이 움직이는 가상 랜카드를 네트워크에 등록하기
 *
 *  기능   : wifimgr.exe나 usbrndis처럼 앱 안에 드라이버가 있는 장치가 쓴다. 커널이 보내는 프레임은 TxPop으로 가져가고, 받은 프레임은
 *           Rx로 넣는다.
 *  입력   : mac6 (const BYTE*) - 랜카드의 주소. NULL이거나 모두 0이면 정해진 주소를 쓴다
 *           reqName (const char*) - 바라는 이름
 *           outNameCap (DWORD) - outIfName의 크기
 *  출력   : outIfName (char*) - 정해진 장치 이름
 *  반환   : int - 성공하면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_NetTapRegister()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : InitializeSpinLock(), AllocateMemory(), memset(), memcpy(), netdev_create(), jg_tap_read_stub()(주소를 넘김), jg_tap_write_cb()(주소를 넘김), k_strncpy()
 */
static int WIN32_ABI w32_JG_NetTapRegister(const BYTE* mac6, const char* reqName, char* outIfName, DWORD outNameCap)
{
    if (!gs_tapLockInit) { InitializeSpinLock(&gs_tapLock); gs_tapLockInit = 1; }
    if (!gs_tapTxRing)
    {
        gs_tapTxRing = (JG_TAP_SLOT*)AllocateMemory(sizeof(JG_TAP_SLOT) * JG_TAP_TX_SLOTS);
        if (!gs_tapTxRing) return 0;
        memset(gs_tapTxRing, 0, sizeof(JG_TAP_SLOT) * JG_TAP_TX_SLOTS);
    }

    mac_addr_t mac = { 0x02, 0x4A, 0x47, 0x88, 0x12, 0xB2 };
    // [비트] 6바이트를 모두 OR해서 하나라도 0이 아니면 주소를 받은 것이다
    if (mac6 && (mac6[0] | mac6[1] | mac6[2] | mac6[3] | mac6[4] | mac6[5]))
        memcpy(mac, mac6, 6);

    if (!gs_tapDev)
    {
        gs_tapDev = netdev_create(mac, jg_tap_read_stub, jg_tap_write_cb, 0);
        if (!gs_tapDev) return 0;
        if (reqName && reqName[0] && gs_tapDev->name)
            k_strncpy(gs_tapDev->name, reqName, 16);
    }
    else
    {
        memcpy(gs_tapDev->dev_addr, mac, 6);
        if (reqName && reqName[0] && gs_tapDev->name)
            k_strncpy(gs_tapDev->name, reqName, 16);
    }

    if (outIfName && outNameCap > 0 && gs_tapDev->name)
        k_strncpy(outIfName, gs_tapDev->name, (int)outNameCap);
    return 1;
}

/**
 *  앱이 받은 이더넷 프레임을 커널 네트워크에 넣기
 *
 *  입력   : frame (const void*) - 이더넷 프레임
 *           len (DWORD) - 길이
 *  반환   : int - 넣었으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_NetTapRx()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : netdev_rx_add_queue()
 */
static int WIN32_ABI w32_JG_NetTapRx(const void* frame, DWORD len)
{
    if (!gs_tapDev || !frame || len < 14 || len > 1600) return 0;
    return netdev_rx_add_queue(gs_tapDev, (char*)frame, len) ? 1 : 0;
}

/**
 *  커널이 보내려는 프레임 하나를 앱이 꺼내기
 *
 *  기능   : 2초 넘게 밀린 프레임은 쓸모가 없으므로 버린다.
 *  입력   : maxLen (DWORD) - outBuf의 크기
 *  출력   : outBuf (void*) - 결과를 받을 배열
 *  반환   : int - 프레임 길이. 없으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_NetTapTxPop()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : LockForSpinLock(), GetTickCount(), memcpy(), UnlockForSpinLock()
 */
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
            memcpy(outBuf, gs_tapTxRing[gs_tapTxTail].data, l);
            outLen = (int)l;
        }
        gs_tapTxTail = (gs_tapTxTail + 1U) % JG_TAP_TX_SLOTS;
    }
    UnlockForSpinLock(&gs_tapLock);
    return outLen;
}

/**
 *  이름으로 네트워크 장치 찾기
 *
 *  입력   : ifName (const char*) - 네트워크 장치 이름(비어 있으면 기본 장치)
 *  반환   : netif_t* - 장치. 없으면 기본 장치
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_NetGetIfInfo() → jg_find_netif_or_default()
 *  호출하는 곳 : w32_JG_NetGetIfInfo(), w32_JG_NetRunDhcp(), w32_JG_GetSystemStats()
 *  호출하는 함수 : netif_findbyname(), netif_get_default()
 */
static netif_t* jg_find_netif_or_default(const char* ifName)
{
    if (ifName && ifName[0])
    {
        netif_t* nf = netif_findbyname((char*)ifName);
        if (nf) return nf;
    }
    return netif_get_default();
}

/**
 *  네트워크 장치의 주소와 통계를 앱용 구조체에 채우기
 *
 *  입력   : nf (netif_t*) - 네트워크 장치
 *  출력   : out (JG_NET_IF_INFO*) - 이름, MAC, IP, 게이트웨이, DNS, 주고받은 양, 연결 상태
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_NetGetIfInfo() → jg_fill_netif_info()
 *  호출하는 곳 : w32_JG_NetGetIfInfo(), w32_JG_NetRunDhcp()
 *  호출하는 함수 : memset(), k_strncpy(), memcpy(), rtl8169_isAvailable(), rtl8169_isLinkUp(), strcmp(), dns_addr_get(), dns_addr2_get()
 */
static void jg_fill_netif_info(netif_t* nf, JG_NET_IF_INFO* out)
{
    memset(out, 0, sizeof(*out));
    if (!nf || !nf->dev) return;
    if (nf->dev->name) k_strncpy(out->ifName, nf->dev->name, sizeof(out->ifName));
    memcpy(out->mac, nf->dev->dev_addr, 6);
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

/**
 *  네트워크 장치의 정보 얻기
 *
 *  입력   : ifName (const char*) - 네트워크 장치 이름(비어 있으면 기본 장치)
 *  출력   : outInfo (JG_NET_IF_INFO*) - 네트워크 장치의 정보
 *  반환   : int - 장치가 있으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_NetGetIfInfo()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : jg_find_netif_or_default(), memset(), jg_fill_netif_info()
 */
static int WIN32_ABI w32_JG_NetGetIfInfo(const char* ifName, JG_NET_IF_INFO* outInfo)
{
    if (!outInfo) return 0;
    netif_t* nf = jg_find_netif_or_default(ifName);
    if (!nf) { memset(outInfo, 0, sizeof(*outInfo)); return 0; }
    jg_fill_netif_info(nf, outInfo);
    return 1;
}

/**
 *  DHCP로 IP 주소 다시 받기
 *
 *  입력   : ifName (const char*) - 네트워크 장치 이름(비어 있으면 기본 장치)
 *  출력   : outInfo (JG_NET_IF_INFO*) - 네트워크 장치의 정보
 *  반환   : int - 받았으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_NetRunDhcp()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : jg_find_netif_or_default(), dhcp_config_if(), jg_fill_netif_info()
 */
static int WIN32_ABI w32_JG_NetRunDhcp(const char* ifName, JG_NET_IF_INFO* outInfo)
{
    netif_t* nf = jg_find_netif_or_default(ifName);
    if (!nf) return 0;
    int ok = dhcp_config_if(nf);
    if (outInfo) jg_fill_netif_info(nf, outInfo);
    return (ok == 0) ? 1 : 0;
}

/**
 *  소리 크기 얻기
 *
 *  입력   : 없음
 *  출력   : outVol (int*) - 0~100
 *           outMuted (int*) - 1이면 음소거
 *  반환   : int - 항상 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetAudioVolume()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : HDA_GetVolume(), HDA_IsMuted()
 */
static int WIN32_ABI w32_JG_GetAudioVolume(int* outVol, int* outMuted)
{
    if (outVol)   *outVol   = HDA_GetVolume();
    if (outMuted) *outMuted = HDA_IsMuted() ? 1 : 0;
    return 1;
}

/**
 *  소리 크기 바꾸기
 *
 *  입력   : vol (int) - 0~100. 범위 밖이면 바꾸지 않는다
 *           muted (int) - 0 소리 켜기, 1 음소거, 그 밖의 값은 그대로
 *  반환   : int - 항상 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetAudioVolume()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : HDA_SetVolume(), HDA_SetMute()
 */
static int WIN32_ABI w32_JG_SetAudioVolume(int vol, int muted)
{
    if (vol >= 0 && vol <= 100) HDA_SetVolume(vol);
    if (muted == 0) HDA_SetMute(FALSE);
    else if (muted == 1) HDA_SetMute(TRUE);
    return 1;
}

/**
 *  바탕화면 종류 얻기
 *
 *  입력   : 없음
 *  반환   : int - 종류 번호
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetWallpaperStyle()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : GetDesktopWallpaperStyle()
 */
static int WIN32_ABI w32_JG_GetWallpaperStyle(void)
{
    return GetDesktopWallpaperStyle();
}

/**
 *  바탕화면 종류 바꾸기
 *
 *  입력   : style (int) - 종류 번호
 *  반환   : int - 바꿨으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetWallpaperStyle()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : SetDesktopWallpaperStyle()
 */
static int WIN32_ABI w32_JG_SetWallpaperStyle(int style)
{
    return SetDesktopWallpaperStyle(style) ? 1 : 0;
}

/**
 *  보고 있는 사이트 알려 주기 (웹 브라우저). 사용 시간을 사이트별로 나누는 데 쓴다
 *
 *  입력   : host (const char*) - 사이트 주소 (예: "www.youtube.com"). NULL이나 빈 글자면 사이트가 아니다
 *  반환   : int - 1, Windows 프로그램이 아니면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetUsageSite()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static int WIN32_ABI w32_JG_SetUsageSite(const char* host)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int n = 0;
    if (!pProc) return 0;
    // 주소에 쓰는 글자만 받는다
    while (host && n < (int)sizeof(pProc->usageSite) - 1 && host[n] > ' ' && host[n] < 0x7F) { pProc->usageSite[n] = host[n]; n++; }
    pProc->usageSite[n] = '\0';
    return 1;
}

/**
 *  그림을 바탕화면으로 하기
 *
 *  입력   : bgra (const DWORD*) - 픽셀(0xAARRGGBB)
 *           width (int) - 너비
 *           height (int) - 높이
 *  반환   : int - 바꿨으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetWallpaperPixels()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : SetDesktopWallpaperPixels()
 */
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

/**
 *  작업 관리자용 시스템 상태 얻기
 *
 *  기능   : 모든 코어의 사용률 평균, 태스크 수, 메모리, 네트워크, 소리, 한글 입력 상태를 한 번에 채운다.
 *  입력   : 없음
 *  출력   : out (JG_SYS_STATS*) - 시스템 상태
 *  반환   : int - 성공하면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetSystemStats()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : memset(), GetOnlineProcessorCount(), GetProcessorLoad(), GetTaskCount(), GetTickCount(), GetDynamicMemoryInformation(), GetHighMemoryInformation(), jg_find_netif_or_default(), k_strncpy(), HDA_GetVolume() 외 2개
 */
static int WIN32_ABI w32_JG_GetSystemStats(JG_SYS_STATS* out)
{
    if (!out) return 0;
    memset(out, 0, sizeof(*out));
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

/**
 *  태스크 목록 얻기
 *
 *  입력   : maxCount (int) - outBuf에 담을 수 있는 최대 개수
 *  출력   : outBuf (JG_TASK_INFO*) - 결과를 받을 배열
 *  반환   : int - 태스크 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_EnumTasks()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_current_task_id(), GetTCBInTCBPool()
 */
static int WIN32_ABI w32_JG_EnumTasks(JG_TASK_INFO* outBuf, int maxCount)
{
    if (!outBuf || maxCount <= 0) return 0;
    QWORD curTid = w32_current_task_id();
    int cnt = 0;
    for (int i = 0; i < TASK_MAXCOUNT && cnt < maxCount; i++)
    {
        TCB* t = GetTCBInTCBPool(i);
        if (!t || t->stLink.qwID == 0) continue;
        // [비트] ID의 위 32비트는 자리를 다시 쓸 때마다 느는 번호다. 0이면 비어 있는 TCB다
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

/**
 *  프로그램을 실행하고 콘솔에 쓴 글과 끝난 결과 받기 (콘솔 창은 뜨지 않는다)
 *
 *  입력   : path (const char*) - 실행 파일의 경로
 *           args (const char*) - 명령줄 인자 (240바이트까지)
 *           cap (DWORD) - out의 크기 (128바이트 이상, 256KB까지만 쓴다)
 *           waitMs (DWORD) - 가장 오래 기다릴 시간
 *  출력   : out (char*) - 콘솔에 쓴 글. 실행하지 못했으면 그 까닭
 *           exitCode (DWORD*) - 종료 번호
 *  반환   : int - 0 실행 못 함, 1 끝남, 2 창을 띄우고 계속 실행 중, 3 시간이 지나 끝냄, 4 오류로 멈춤
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_RunCapture()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_NormalizePath(), Win32_RunCapture()
 */
static int WIN32_ABI w32_JG_RunCapture(const char* path, const char* args, char* out, DWORD cap, DWORD waitMs, DWORD* exitCode)
{
    char full[256];
    if (!path || !out || cap < 128) return RUNCAPTURE_FAILED;
    Win32_NormalizePath(path, full, sizeof(full));
    return Win32_RunCapture(full, args ? args : "", out, cap > 256 * 1024 ? 256 * 1024 : cap, waitMs, exitCode);
}

/**
 *  태스크 끝내기
 *
 *  기능   : Windows 프로그램에 속한 태스크이면 프로그램 전체를 끝내고, 아니면 그 태스크만 끝낸다. 자기 자신은 끝낼 수 없다.
 *  입력   : taskId (QWORD) - 태스크 ID
 *  반환   : int - 끝냈으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_KillTask()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_current_task_id(), Win32_KillProcessOfTask(), EndTaskSafely()
 */
static int WIN32_ABI w32_JG_KillTask(QWORD taskId)
{
    if (taskId == 0 || taskId == w32_current_task_id()) return 0;
    if (Win32_KillProcessOfTask(taskId)) return 1;
    return EndTaskSafely(taskId) ? 1 : 0;
}

/**
 *  메모리에 있는 디버그 로그의 끝부분 얻기
 *
 *  입력   : cap (DWORD) - 결과 버퍼의 크기
 *  출력   : outBuf (char*) - 로그 글
 *           outLen (DWORD*) - 글의 길이
 *  반환   : int - 성공하면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ReadDebugLog()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : DebugLog_CopyTail()
 */
static int WIN32_ABI w32_JG_ReadDebugLog(char* outBuf, DWORD cap, DWORD* outLen)
{
    if (!outBuf || cap == 0) return 0;
    DWORD n = DebugLog_CopyTail(outBuf, cap);
    if (outLen) *outLen = n;
    return 1;
}

/**
 *  앱의 글 한 줄을 JGOSDBG.LOG에 남기기
 *
 *  입력   : tag (const char*) - 앞에 붙일 이름
 *           text (const char*) - 글자
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_WriteDebugLog()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : k_strncpy(), DebugLog_Write()
 */
static void WIN32_ABI w32_JG_WriteDebugLog(const char* tag, const char* text)
{
    char name[16], line[320];
    if (!tag || !text) return;
    k_strncpy(name, tag, sizeof(name) - 1);
    k_strncpy(line, text, sizeof(line) - 1);
    DebugLog_Write(name, "%s", line);
}

/**
 *  지금 한글 입력 상태인지 묻기
 *
 *  입력   : 없음
 *  반환   : int - 한글이면 1, 영문이면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ImeIsKorean()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : HangulIME_IsKorean()
 */
static int WIN32_ABI w32_JG_ImeIsKorean(void) { return HangulIME_IsKorean() ? 1 : 0; }
/**
 *  한글/영문 입력 바꾸기
 *
 *  입력   : 없음
 *  반환   : int - 바꾼 뒤 한글이면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ImeToggle()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : HangulIME_Toggle()
 */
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

/**
 *  비동기 입출력 완료 포트(IOCP) 만들기
 *
 *  기능   : 커널 표의 것은 아주 단순해서 파일이나 소켓을 묶지 않는다(손으로 넣은 것만 돌려준다). 서버 프로그램은 jgrt.dll의 것을 쓴다.
 *  입력   : fileH (W32_HANDLE) - 묶을 파일이나 소켓 (받기만 하고 쓰지 않는다)
 *           existingPort (W32_HANDLE) - 이미 있는 포트. 있으면 그대로 돌려준다
 *           compKey (QWORD) - 구분 값 (받기만 하고 쓰지 않는다)
 *           maxConc (DWORD) - 동시에 깨울 스레드 수 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HANDLE - 포트 핸들(0x9A00~). 자리가 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateIoCompletionPort()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : memset()
 */
static W32_HANDLE WIN32_ABI w32_CreateIoCompletionPort(W32_HANDLE fileH, W32_HANDLE existingPort,
                                                       QWORD compKey, DWORD maxConc)
{
    (void)fileH; (void)compKey; (void)maxConc;
    if (existingPort) return existingPort;
    for (int i = 0; i < JG_IOCP_MAX_PORTS; i++)
    {
        if (!gs_iocpPorts[i].used)
        {
            memset(&gs_iocpPorts[i], 0, sizeof(JG_IOCP_PORT));
            gs_iocpPorts[i].used = TRUE;
            return (W32_HANDLE)(0x9A00ULL + (QWORD)i);
        }
    }
    return NULL;
}

/**
 *  완료 포트에 항목 하나 넣기
 *
 *  입력   : port (W32_HANDLE) - IOCP 핸들
 *           bytes (DWORD) - 바이트 수
 *           key (QWORD) - 구분 값
 *           ov (void*) - 비동기 입출력 정보(OVERLAPPED)
 *  반환   : W32_BOOL - 넣었으면 1. 가득 찼으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_PostQueuedCompletionStatus()
 *  등록된 표 : gs_vWin32Exports
 */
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

/**
 *  완료 포트에서 항목 하나 꺼내기
 *
 *  기능   : 없으면 1밀리초씩 쉬면서 기다린다.
 *  입력   : port (W32_HANDLE) - IOCP 핸들
 *           ms (DWORD) - 기다릴 시간(밀리초). 0xFFFFFFFF이면 끝없이 기다린다
 *  출력   : lpBytes (DWORD*) - 바이트 수
 *           lpKey (QWORD*) - 구분 값
 *           lpOv (void**) - 넣을 때 준 OVERLAPPED
 *  반환   : W32_BOOL - 꺼냈으면 1, 시간이 지났으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetQueuedCompletionStatus()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : GetTickCount(), Sleep()
 */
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

/**
 *  아직 없는 함수를 대신하는 빈 함수
 *
 *  기능   : 표에 없는 이름은 이 함수의 주소를 받는다. Win32_IsMissingImport()가 이 주소를 보고 "없는 함수"임을 안다.
 *  입력   : 없음
 *  반환   : QWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetProcAddress() → Win32_ResolveImport() → (콜백) w32_StubUnimplemented()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetProcAddress() → wow_module_proc() → wow_get_import() → Win32_ResolveImport() → (콜백) w32_StubUnimplemented()
 *  호출하는 곳 : Win32_IsMissingImport()(주소를 넘김), Win32_ResolveImportEx()(주소를 넘김), Win32_ResolveImport()(주소를 넘김)
 */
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

/**
 *  연결 목록의 머리를 비우기
 *
 *  입력   : 없음
 *  출력   : listHead (void*) - 목록의 머리(16바이트)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_InitializeSListHead()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : memset()
 */
static void WIN32_ABI w32_InitializeSListHead(void* listHead)
{
    if (listHead) memset(listHead, 0, 16);
}
/**
 *  주소를 알아보기 어렵게 바꾸기
 *
 *  입력   : p (void*) - 주소
 *  반환   : void* - 바꾼 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_EncodePointer()
 *  등록된 표 : gs_vWin32Exports
 */
// [비트] 정해진 값과 XOR한다. 같은 값으로 한 번 더 XOR하면 원래 주소가 된다
static void* WIN32_ABI w32_EncodePointer(void* p) { return (void*)((QWORD)p ^ 0x5A3C9E712D4B8F01ULL); }
/**
 *  EncodePointer로 바꾼 주소를 되돌리기
 *
 *  입력   : p (void*) - 바꾼 값
 *  반환   : void* - 원래 주소
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DecodePointer()
 *  등록된 표 : gs_vWin32Exports
 */
static void* WIN32_ABI w32_DecodePointer(void* p) { return (void*)((QWORD)p ^ 0x5A3C9E712D4B8F01ULL); }

/**
 *  파이버별 저장소(FLS) 칸 하나 얻기
 *
 *  입력   : cb (void*) - 칸을 돌려줄 때 부를 함수
 *  반환   : DWORD - 칸 번호. 자리가 없으면 0xFFFFFFFF
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FlsAlloc()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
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
/**
 *  FLS 칸의 값 읽기
 *
 *  입력   : idx (DWORD) - 칸 번호
 *  반환   : void* - 저장한 값. 얻지 않은 칸이면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FlsGetValue()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static void* WIN32_ABI w32_FlsGetValue(DWORD idx)
{
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    if (!p || idx >= WIN32_MAX_TLS || !p->flsUsed[idx]) return NULL;
    return p->flsValues[idx];
}
/**
 *  FLS 칸에 값 쓰기
 *
 *  입력   : idx (DWORD) - 칸 번호
 *           val (void*) - 저장할 값
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FlsSetValue()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static W32_BOOL WIN32_ABI w32_FlsSetValue(DWORD idx, void* val)
{
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    if (!p || idx >= WIN32_MAX_TLS || !p->flsUsed[idx]) return 0;
    p->flsValues[idx] = val;
    return 1;
}
/**
 *  FLS 칸 돌려주기. 값이 있으면 등록된 함수를 부른다
 *
 *  입력   : idx (DWORD) - 칸 번호
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FlsFree()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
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

/**
 *  SRW 잠금 준비
 *
 *  입력   : lock (volatile QWORD*) - SRW 잠금 변수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_InitializeSRWLock()
 *  등록된 표 : gs_vWin32Exports
 */
static void WIN32_ABI w32_InitializeSRWLock(volatile QWORD* lock)
{
    if (lock) *lock = 0ULL;
}
/**
 *  SRW 잠금을 혼자 쓰도록 잡기
 *
 *  기능   : 처음 256번은 PAUSE로 짧게 기다리고, 그다음부터는 CPU를 넘긴다. 같은 스레드가 두 번 잡으면 영원히 멈춘다(Windows와 같다).
 *  입력   : lock (volatile QWORD*) - SRW 잠금 변수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_AcquireSRWLockExclusive()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_AcquireSRWLockShared(), w32_SleepConditionVariableSRW()
 *  호출하는 함수 : Schedule()
 */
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
/**
 *  SRW 잠금을 기다리지 않고 잡아 보기
 *
 *  입력   : lock (volatile QWORD*) - SRW 잠금 변수
 *  반환   : W32_BOOL - 잡았으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_TryAcquireSRWLockExclusive()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_TryAcquireSRWLockExclusive(volatile QWORD* lock)
{
    if (!lock) return 0;
    return (__sync_lock_test_and_set(lock, 1ULL) == 0ULL) ? 1 : 0;
}
/**
 *  SRW 잠금 놓기
 *
 *  입력   : lock (volatile QWORD*) - SRW 잠금 변수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReleaseSRWLockExclusive()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_ReleaseSRWLockShared(), w32_SleepConditionVariableSRW()
 */
static void WIN32_ABI w32_ReleaseSRWLockExclusive(volatile QWORD* lock)
{
    if (lock) __sync_lock_release(lock);
}
/**
 *  SRW 잠금을 함께 읽도록 잡기. 여기서는 혼자 쓰는 것과 같다
 *
 *  입력   : lock (volatile QWORD*) - SRW 잠금 변수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_AcquireSRWLockShared()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_AcquireSRWLockExclusive()
 */
static void WIN32_ABI w32_AcquireSRWLockShared(volatile QWORD* lock)
{ w32_AcquireSRWLockExclusive(lock); }
/**
 *  함께 읽는 잠금 놓기
 *
 *  입력   : lock (volatile QWORD*) - SRW 잠금 변수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReleaseSRWLockShared()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_ReleaseSRWLockExclusive()
 */
static void WIN32_ABI w32_ReleaseSRWLockShared(volatile QWORD* lock)
{ w32_ReleaseSRWLockExclusive(lock); }

/**
 *  조건 변수 준비
 *
 *  입력   : cv (volatile QWORD*) - 조건 변수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_InitializeConditionVariable()
 *  등록된 표 : gs_vWin32Exports
 */
static void WIN32_ABI w32_InitializeConditionVariable(volatile QWORD* cv)
{
    if (cv) *cv = 0ULL;
}
/**
 *  조건 변수에서 기다리는 스레드 깨우기
 *
 *  기능   : 변수의 값을 하나 늘린다. 기다리는 쪽은 값이 바뀐 것을 보고 깨어나므로, 하나만 깨우라는 호출도 모두 깨운다.
 *  입력   : cv (volatile QWORD*) - 조건 변수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WakeConditionVariable()
 *  등록된 표 : gs_vWin32Exports
 */
static void WIN32_ABI w32_WakeConditionVariable(volatile QWORD* cv)
{
    if (cv) __atomic_add_fetch(cv, 1ULL, __ATOMIC_SEQ_CST);
}
/**
 *  조건 변수에서 기다리는 모든 스레드 깨우기
 *
 *  입력   : cv (volatile QWORD*) - 조건 변수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WakeAllConditionVariable()
 *  등록된 표 : gs_vWin32Exports
 */
static void WIN32_ABI w32_WakeAllConditionVariable(volatile QWORD* cv)
{
    if (cv) __atomic_add_fetch(cv, 1ULL, __ATOMIC_SEQ_CST);
}
/**
 *  잠금을 놓고 조건 변수의 신호를 기다린 뒤 다시 잡기
 *
 *  입력   : cv (volatile QWORD*) - 조건 변수
 *           lock (volatile QWORD*) - SRW 잠금 변수
 *           ms (DWORD) - 기다릴 시간(밀리초). 0xFFFFFFFF이면 끝없이 기다린다
 *           flags (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 신호를 받았으면 1, 시간이 지났으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SleepConditionVariableSRW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_ReleaseSRWLockExclusive(), GetTickCount(), Sleep(), w32_AcquireSRWLockExclusive()
 */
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
/**
 *  한 번만 할 준비를 시작해도 되는지 묻기
 *
 *  기능   : 변수의 값 : 0 아직, 1 누가 하는 중(기다린다), 비트 1이 켜짐 = 끝남(나머지 비트는 저장한 주소).
 *  입력   : once (volatile QWORD*) - 한 번만 실행 변수
 *           flags (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  출력   : once (volatile QWORD*) - 한 번만 실행 변수
 *           pending (W32_BOOL*) - 1이면 부른 쪽이 준비를 해야 하고, 0이면 이미 끝났다
 *           ctx (void**) - 끝났을 때 저장된 주소(NULL 가능)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_InitOnceBeginInitialize()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Sleep()
 */
static W32_BOOL WIN32_ABI w32_InitOnceBeginInitialize(volatile QWORD* once, DWORD flags, W32_BOOL* pending, void** ctx)
{
    (void)flags;
    if (!once || !pending) return 0;
    while (1)
    {
        QWORD v = __atomic_load_n(once, __ATOMIC_ACQUIRE);
        // [비트] 비트 1이 켜져 있으면 준비가 끝난 것이다. 아래 2비트를 지우면 저장한 주소가 나온다
        if (v & 2ULL) { *pending = 0; if (ctx) *ctx = (void*)(v & ~3ULL); return 1; }
        if (__sync_bool_compare_and_swap(once, 0ULL, 1ULL)) { *pending = 1; return 1; }
        Sleep(1);
    }
}
/**
 *  한 번만 할 준비가 끝났다고 알리기
 *
 *  입력   : once (volatile QWORD*) - 한 번만 실행 변수
 *           flags (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           ctx (void*) - 함께 저장할 주소
 *  출력   : once (volatile QWORD*) - 한 번만 실행 변수
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_InitOnceComplete()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_InitOnceComplete(volatile QWORD* once, DWORD flags, void* ctx)
{
    (void)flags;
    if (!once) return 0;
    // [비트] 주소의 아래 2비트를 지우고 비트 1(끝남)을 켜서 저장한다
    __atomic_store_n(once, ((QWORD)ctx & ~3ULL) | 2ULL, __ATOMIC_RELEASE);
    return 1;
}

/**
 *  CPU 기능이 있는지 묻기
 *
 *  입력   : feat (DWORD) - 기능 번호(예: 10 = SSE2)
 *  반환   : W32_BOOL - x86-64에 늘 있는 기능이면 1, 아니면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_IsProcessorFeaturePresent()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_IsProcessorFeaturePresent(DWORD feat)
{
    if (feat == 2 || feat == 6 || feat == 8 || feat == 10 || feat == 12 ||
        feat == 13 || feat == 14 || feat == 17 || feat == 23)
        return 1;
    return 0;
}
/**
 *  시작 정보 얻기(UTF-16). 표준 핸들 3개만 채운다
 *
 *  입력   : 없음
 *  출력   : si (W32_STARTUPINFOW*) - 시작 정보
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetStartupInfoW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : memset()
 */
static void WIN32_ABI w32_GetStartupInfoW(W32_STARTUPINFOW* si)
{
    if (!si) return;
    memset(si, 0, sizeof(W32_STARTUPINFOW));
    si->cb = sizeof(W32_STARTUPINFOW);
    si->hStdInput = (W32_HANDLE)1;
    si->hStdOutput = (W32_HANDLE)2;
    si->hStdError = (W32_HANDLE)3;
}
/**
 *  자기 프로그램을 뜻하는 가짜 핸들 얻기
 *
 *  입력   : 없음
 *  반환   : W32_HANDLE - 항상 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetCurrentProcess()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_HANDLE WIN32_ABI w32_GetCurrentProcess(void) { return (W32_HANDLE)(long long)-1; }
/**
 *  자기 스레드를 뜻하는 가짜 핸들 얻기
 *
 *  입력   : 없음
 *  반환   : W32_HANDLE - 항상 -2
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetCurrentThread()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_HANDLE WIN32_ABI w32_GetCurrentThread(void) { return (W32_HANDLE)(long long)-2; }
/**
 *  프로그램 끝내기. 자기 자신(-1)만 끝낼 수 있다
 *
 *  입력   : h (W32_HANDLE) - 핸들
 *           code (W32_UINT) - 종료 코드
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_TerminateProcess()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_ExitProcess()
 */
static W32_BOOL WIN32_ABI w32_TerminateProcess(W32_HANDLE h, W32_UINT code)
{
    if (h == (W32_HANDLE)(long long)-1) w32_ExitProcess(code);
    return 1;
}
/**
 *  프로그램의 종료 코드 얻기. 항상 0을 준다
 *
 *  입력   : h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *  출력   : pCode (DWORD*) - 종료 코드
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetExitCodeProcess()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_GetExitCodeProcess(W32_HANDLE h, DWORD* pCode)
{ (void)h; if (pCode) *pCode = 0; return 1; }
/**
 *  새 프로그램 실행하기. 지금은 항상 실패한다(오류 번호 2)
 *
 *  입력   : a (const W32_WCHAR*) - 실행 파일 (받기만 하고 쓰지 않는다)
 *           c (W32_WCHAR*) - 명령줄 (받기만 하고 쓰지 않는다)
 *           pa (void*) - 프로그램 보안 설정 (받기만 하고 쓰지 않는다)
 *           ta (void*) - 스레드 보안 설정 (받기만 하고 쓰지 않는다)
 *           inh (W32_BOOL) - 핸들을 물려줄지 (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           env (void*) - 환경 변수 (받기만 하고 쓰지 않는다)
 *           cd (const W32_WCHAR*) - 시작 폴더 (받기만 하고 쓰지 않는다)
 *           si (void*) - 시작 정보 (받기만 하고 쓰지 않는다)
 *           pi (void*) - 결과(프로그램과 스레드의 핸들) (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 0 (늘 실패 또는 아니라고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateProcessW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static W32_BOOL WIN32_ABI w32_CreateProcessW(const W32_WCHAR* a, W32_WCHAR* c, void* pa, void* ta,
                                             W32_BOOL inh, DWORD fl, void* env, const W32_WCHAR* cd,
                                             void* si, void* pi)
{
    (void)a;(void)c;(void)pa;(void)ta;(void)inh;(void)fl;(void)env;(void)cd;(void)si;(void)pi;
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    if (p) p->dwLastError = 2;
    return 0;
}
/**
 *  올라와 있는 모듈의 핸들 얻기(확장)
 *
 *  입력   : fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           nameW (const W32_WCHAR*) - 모듈 이름. NULL이면 프로그램 자신
 *  출력   : outMod (W32_HMODULE*) - 모듈 핸들
 *  반환   : W32_BOOL - 있으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetModuleHandleExW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_GetModuleHandleW()
 */
static W32_BOOL WIN32_ABI w32_GetModuleHandleExW(DWORD fl, const W32_WCHAR* nameW, W32_HMODULE* outMod)
{
    (void)fl;
    if (!outMod) return 0;
    *outMod = w32_GetModuleHandleW(nameW);
    return (*outMod != NULL) ? 1 : 0;
}
/**
 *  실행 파일의 경로 얻기(UTF-16)
 *
 *  입력   : hMod (W32_HMODULE) - 모듈(DLL 또는 프로그램) 핸들
 *           nSize (DWORD) - 버퍼 크기(글자 수)
 *  출력   : bufW (W32_WCHAR*) - 경로
 *  반환   : DWORD - 경로의 길이
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetModuleFileNameW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_GetModuleFileNameA(), Win32_AsciiToWide()
 */
static DWORD WIN32_ABI w32_GetModuleFileNameW(W32_HMODULE hMod, W32_WCHAR* bufW, DWORD nSize)
{
    char tmp[256];
    DWORD len = w32_GetModuleFileNameA(hMod, tmp, sizeof(tmp));
    if (bufW && nSize > 0) Win32_AsciiToWide(tmp, bufW, (int)nSize);
    return len;
}
/**
 *  DLL 올리기(확장)
 *
 *  입력   : lib (const char*) - DLL 이름이나 경로
 *           h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HMODULE - 모듈 핸들. 못 올렸으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_LoadLibraryExA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_LoadLibraryA()
 */
static W32_HMODULE WIN32_ABI w32_LoadLibraryExA(const char* lib, W32_HANDLE h, DWORD fl)
{ (void)h;(void)fl; return w32_LoadLibraryA(lib); }
/**
 *  DLL 올리기(확장, UTF-16)
 *
 *  입력   : libW (const W32_WCHAR*) - DLL 이름이나 경로
 *           h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HMODULE - 모듈 핸들. 못 올렸으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_LoadLibraryExW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_LoadLibraryW()
 */
static W32_HMODULE WIN32_ABI w32_LoadLibraryExW(const W32_WCHAR* libW, W32_HANDLE h, DWORD fl)
{ (void)h;(void)fl; return w32_LoadLibraryW(libW); }
/**
 *  DLL을 내리고 지금 스레드 끝내기
 *
 *  입력   : hMod (W32_HMODULE) - 모듈(DLL 또는 프로그램) 핸들 (받기만 하고 쓰지 않는다)
 *           code (DWORD) - 종료 코드
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FreeLibraryAndExitThread()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_ExitThread()
 */
static void WIN32_ABI w32_FreeLibraryAndExitThread(W32_HMODULE hMod, DWORD code)
{ (void)hMod; w32_ExitThread(code); }
/**
 *  CPU를 다른 태스크에 넘기기
 *
 *  입력   : 없음
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SwitchToThread()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Schedule()
 */
static W32_BOOL WIN32_ABI w32_SwitchToThread(void) { Schedule(); return 1; }
/**
 *  대상 하나를 기다리기(확장)
 *
 *  입력   : h (W32_HANDLE) - 핸들
 *           ms (DWORD) - 기다릴 시간(밀리초). 0xFFFFFFFF이면 끝없이 기다린다
 *           alert (W32_BOOL) - 비동기 콜백을 받을지 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 0 준비됨, 0x102 시간 초과, 0xFFFFFFFF 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WaitForSingleObjectEx()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_WaitForSingleObject()
 */
static DWORD WIN32_ABI w32_WaitForSingleObjectEx(W32_HANDLE h, DWORD ms, W32_BOOL alert)
{ (void)alert; return w32_WaitForSingleObject(h, ms); }

/**
 *  메모리 주소의 정보 얻기
 *
 *  기능   : 실제로 살피지 않고 "16MB 크기의 읽기/쓰기/실행 메모리"라고 답한다.
 *  입력   : addr (const void*) - 주소
 *           len (QWORD) - mbi의 크기
 *  출력   : mbi (W32_MEM_BASIC_INFO*) - 메모리 정보
 *  반환   : QWORD - 채운 바이트 수. 버퍼가 작으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_VirtualQuery()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : memset()
 */
static QWORD WIN32_ABI w32_VirtualQuery(const void* addr, W32_MEM_BASIC_INFO* mbi, QWORD len)
{
    if (!mbi || len < sizeof(W32_MEM_BASIC_INFO)) return 0;
    memset(mbi, 0, sizeof(W32_MEM_BASIC_INFO));
    // [비트] 아래 12비트를 지워 4KB 쪽의 시작 주소로 내린다
    mbi->BaseAddress = (void*)((QWORD)addr & ~0xFFFULL);
    mbi->AllocationBase = mbi->BaseAddress;
    mbi->AllocationProtect = 0x40;
    mbi->RegionSize = 16ULL * 1024ULL * 1024ULL;
    mbi->State = 0x1000;
    mbi->Protect = 0x40;
    mbi->Type = 0x20000;
    return sizeof(W32_MEM_BASIC_INFO);
}
/**
 *  매핑의 내용을 바라는 주소에서 보기
 *
 *  입력   : hMap (W32_HANDLE) - 파일 매핑 핸들
 *           acc (DWORD) - 열 때 바라는 권한 비트
 *           hi (DWORD) - 시작 위치의 위 32비트
 *           lo (DWORD) - 시작 위치의 아래 32비트
 *           bytes (QWORD) - 크기
 *           base (void*) - 바라는 주소. 있으면 그 값을 그대로 돌려준다
 *  반환   : void* - 내용의 주소
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_MapViewOfFileEx()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_MapViewOfFile()
 */
static void* WIN32_ABI w32_MapViewOfFileEx(W32_HANDLE hMap, DWORD acc, DWORD hi, DWORD lo, QWORD bytes, void* base)
{
    if (base != NULL) return base;
    return w32_MapViewOfFile(hMap, acc, hi, lo, bytes);
}

/**
 *  처리하지 못한 예외를 받을 함수 등록. 기억하지 않는다
 *
 *  입력   : fn (void*) - 함수 (받기만 하고 쓰지 않는다)
 *  반환   : void* - 항상 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetUnhandledExceptionFilter()
 *  등록된 표 : gs_vWin32Exports
 */
static void* WIN32_ABI w32_SetUnhandledExceptionFilter(void* fn) { (void)fn; return NULL; }
/**
 *  처리하지 못한 예외 처리. 아무 일도 하지 않는다
 *
 *  입력   : ep (void*) - 예외 정보 (받기만 하고 쓰지 않는다)
 *  반환   : long - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_UnhandledExceptionFilter()
 *  등록된 표 : gs_vWin32Exports
 */
static long WIN32_ABI w32_UnhandledExceptionFilter(void* ep) { (void)ep; return 0; }
/**
 *  예외 일으키기. 아무 일도 하지 않는다
 *
 *  기능   : jgrt.dll을 쓰는 프로그램과 32비트 프로그램은 실제로 예외를 일으키는 쪽을 쓴다.
 *  입력   : code (DWORD) - 예외 번호 (받기만 하고 쓰지 않는다)
 *           flags (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           nArgs (DWORD) - 인자 수 (받기만 하고 쓰지 않는다)
 *           args (const QWORD*) - 인자 배열 (받기만 하고 쓰지 않는다)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RaiseException()
 *  등록된 표 : gs_vWin32Exports
 */
static void WIN32_ABI w32_RaiseException(DWORD code, DWORD flags, DWORD nArgs, const QWORD* args)
{ (void)code;(void)flags;(void)nArgs;(void)args; }
/**
 *  디버거에서 멈추기. 아무 일도 하지 않는다
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DebugBreak()
 *  등록된 표 : gs_vWin32Exports
 */
static void WIN32_ABI w32_DebugBreak(void) {}
/**
 *  오류 창을 띄우는 방식 정하기. 기억하지 않는다
 *
 *  입력   : m (DWORD) - 방식 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetErrorMode()
 *  등록된 표 : gs_vWin32Exports
 */
static DWORD WIN32_ABI w32_SetErrorMode(DWORD m) { (void)m; return 0; }
/**
 *  예외 처리 함수 등록. 흉내만 낸다
 *
 *  입력   : first (DWORD) - 맨 앞에 넣을지 (받기만 하고 쓰지 않는다)
 *           h (void*) - 함수 (받기만 하고 쓰지 않는다)
 *  반환   : void* - 항상 1(등록된 것처럼 보이는 핸들)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_AddVectoredExceptionHandler()
 *  등록된 표 : gs_vWin32Exports
 */
static void* WIN32_ABI w32_AddVectoredExceptionHandler(DWORD first, void* h) { (void)first;(void)h; return (void*)1ULL; }
/**
 *  예외 처리 함수 빼기. 흉내만 낸다
 *
 *  입력   : h (void*) - 등록 핸들 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 항상 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RemoveVectoredExceptionHandler()
 *  등록된 표 : gs_vWin32Exports
 */
static DWORD WIN32_ABI w32_RemoveVectoredExceptionHandler(void* h) { (void)h; return 1; }
/**
 *  스택 풀기 정보 등록. 흉내만 낸다
 *
 *  입력   : ft (void*) - 정보 표 (받기만 하고 쓰지 않는다)
 *           cnt (DWORD) - 항목 수 (받기만 하고 쓰지 않는다)
 *           base (QWORD) - 기준 주소 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RtlAddFunctionTable()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_RtlAddFunctionTable(void* ft, DWORD cnt, QWORD base) { (void)ft;(void)cnt;(void)base; return 1; }
/**
 *  스택 풀기 정보 빼기. 흉내만 낸다
 *
 *  입력   : ft (void*) - 정보 표 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RtlDeleteFunctionTable()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_RtlDeleteFunctionTable(void* ft) { (void)ft; return 1; }
/**
 *  지금 레지스터 값 얻기. 0으로만 채운다
 *
 *  입력   : 없음
 *  출력   : ctx (void*) - CONTEXT 구조체(1232바이트)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RtlCaptureContext()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : memset()
 */
static void WIN32_ABI w32_RtlCaptureContext(void* ctx) { if (ctx) memset(ctx, 0, 1232); }
/**
 *  코드 주소가 속한 모듈 찾기. 항상 없다고 답한다
 *
 *  입력   : pc (void*) - 코드 주소 (받기만 하고 쓰지 않는다)
 *  출력   : base (void**) - 모듈의 시작 주소(NULL)
 *  반환   : void* - 항상 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RtlPcToFileHeader()
 *  등록된 표 : gs_vWin32Exports
 */
static void* WIN32_ABI w32_RtlPcToFileHeader(void* pc, void** base) { (void)pc; if (base) *base = NULL; return NULL; }
/**
 *  코드 주소의 스택 풀기 정보 찾기. 항상 없다고 답한다
 *
 *  입력   : pc (QWORD) - 코드 주소 (받기만 하고 쓰지 않는다)
 *           hist (void*) - 찾은 기록 (받기만 하고 쓰지 않는다)
 *  출력   : base (QWORD*) - 모듈의 시작 주소(0)
 *  반환   : void* - 항상 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RtlLookupFunctionEntry()
 *  등록된 표 : gs_vWin32Exports
 */
static void* WIN32_ABI w32_RtlLookupFunctionEntry(QWORD pc, QWORD* base, void* hist) { (void)pc;(void)hist; if (base) *base = 0; return NULL; }
/**
 *  스택을 한 단계 풀기. 흉내만 낸다
 *
 *  입력   : t (DWORD) - 처리 종류 (받기만 하고 쓰지 않는다)
 *           b (QWORD) - 모듈의 시작 주소 (받기만 하고 쓰지 않는다)
 *           pc (QWORD) - 코드 주소 (받기만 하고 쓰지 않는다)
 *           rf (void*) - 스택 풀기 정보 (받기만 하고 쓰지 않는다)
 *           ctx (void*) - 레지스터 값 (받기만 하고 쓰지 않는다)
 *           ed (QWORD*) - 함수의 스택 위치 (받기만 하고 쓰지 않는다)
 *           kp (void*) - 저장된 레지스터의 위치 (받기만 하고 쓰지 않는다)
 *  출력   : hd (void**) - 처리기의 자료(NULL)
 *  반환   : void* - 항상 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RtlVirtualUnwind()
 *  등록된 표 : gs_vWin32Exports
 */
static void* WIN32_ABI w32_RtlVirtualUnwind(DWORD t, QWORD b, QWORD pc, void* rf, void* ctx, void** hd, QWORD* ed, void* kp)
{ (void)t;(void)b;(void)pc;(void)rf;(void)ctx;(void)ed;(void)kp; if (hd) *hd = NULL; return NULL; }
/**
 *  예외 처리 중 스택 풀기. 아무 일도 하지 않는다
 *
 *  입력   : tf (void*) - 멈출 스택 위치 (받기만 하고 쓰지 않는다)
 *           ti (void*) - 돌아갈 주소 (받기만 하고 쓰지 않는다)
 *           er (void*) - 예외 정보 (받기만 하고 쓰지 않는다)
 *           rv (void*) - 돌려줄 값 (받기만 하고 쓰지 않는다)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RtlUnwind()
 *  등록된 표 : gs_vWin32Exports
 */
static void WIN32_ABI w32_RtlUnwind(void* tf, void* ti, void* er, void* rv) { (void)tf;(void)ti;(void)er;(void)rv; }
/**
 *  예외 처리 중 스택 풀기(확장). 아무 일도 하지 않는다
 *
 *  입력   : tf (void*) - 멈출 스택 위치 (받기만 하고 쓰지 않는다)
 *           ti (void*) - 돌아갈 주소 (받기만 하고 쓰지 않는다)
 *           er (void*) - 예외 정보 (받기만 하고 쓰지 않는다)
 *           rv (void*) - 돌려줄 값 (받기만 하고 쓰지 않는다)
 *           ctx (void*) - 레지스터 값 (받기만 하고 쓰지 않는다)
 *           hist (void*) - 찾은 기록 (받기만 하고 쓰지 않는다)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RtlUnwindEx()
 *  등록된 표 : gs_vWin32Exports
 */
static void WIN32_ABI w32_RtlUnwindEx(void* tf, void* ti, void* er, void* rv, void* ctx, void* hist)
{ (void)tf;(void)ti;(void)er;(void)rv;(void)ctx;(void)hist; }
/**
 *  호출 기록 얻기. 항상 0개라고 답한다
 *
 *  입력   : skip (DWORD) - 건너뛸 단계 수 (받기만 하고 쓰지 않는다)
 *           frames (DWORD) - 최대 개수 (받기만 하고 쓰지 않는다)
 *           bt (void**) - 주소 배열 (받기만 하고 쓰지 않는다)
 *  출력   : hash (DWORD*) - 기록의 해시(0)
 *  반환   : WORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RtlCaptureStackBackTrace()
 *  등록된 표 : gs_vWin32Exports
 */
static WORD WIN32_ABI w32_RtlCaptureStackBackTrace(DWORD skip, DWORD frames, void** bt, DWORD* hash)
{ (void)skip;(void)frames;(void)bt; if (hash) *hash = 0; return 0; }

/**
 *  핸들의 종류 묻기
 *
 *  입력   : h (W32_HANDLE) - 핸들
 *  반환   : DWORD - 2 콘솔, 1 디스크 파일, 0 모름
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetFileType()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), file_to_idx()
 */
static DWORD WIN32_ABI w32_GetFileType(W32_HANDLE h)
{
    if (h == (W32_HANDLE)1 || h == (W32_HANDLE)2 || h == (W32_HANDLE)3) return 2; // FILE_TYPE_CHAR
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    int idx = file_to_idx(h);
    if (p && idx >= 0 && p->files[idx].used) return 1; // FILE_TYPE_DISK
    return 0;
}
/**
 *  파일의 속성과 크기 얻기(UTF-16 이름)
 *
 *  입력   : pathW (const W32_WCHAR*) - 이름 또는 경로(UTF-16)
 *           infoLevel (int) - 정보 종류 (받기만 하고 쓰지 않는다)
 *  출력   : lpInfo (void*) - 속성, 크기
 *  반환   : W32_BOOL - 있으면 1, 없으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetFileAttributesExW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_WideToAscii(), Win32_NormalizePath(), memset(), VFS_IsDirectory(), VFS_GetFileSize(), VFS_ReadFileAt()
 */
static W32_BOOL WIN32_ABI w32_GetFileAttributesExW(const W32_WCHAR* pathW, int infoLevel, void* lpInfo)
{
    (void)infoLevel;
    if (!pathW || !lpInfo) return 0;
    char norm[VFS_MAX_PATH], path[VFS_MAX_PATH];
    Win32_WideToAscii(pathW, path, sizeof(path));
    Win32_NormalizePath(path, norm, sizeof(norm));
    W32_FILE_ATTRIBUTE_DATA* d = (W32_FILE_ATTRIBUTE_DATA*)lpInfo;
    memset(d, 0, sizeof(W32_FILE_ATTRIBUTE_DATA));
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
    // [비트] 아래 32비트만 쓴다
    d->nFileSizeLow = (DWORD)(sz & 0xFFFFFFFFULL);
    // [비트] 비트 32 위쪽만 꺼낸다
    d->nFileSizeHigh = (DWORD)(sz >> 32);
    return 1;
}
/**
 *  첫 파일 찾기(확장)
 *
 *  입력   : patW (const W32_WCHAR*) - 찾을 모양
 *           infoLevel (int) - 정보 종류 (받기만 하고 쓰지 않는다)
 *           searchOp (int) - 찾는 방식 (받기만 하고 쓰지 않는다)
 *           filter (void*) - 거르는 조건 (받기만 하고 쓰지 않는다)
 *           flags (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  출력   : lpData (void*) - 찾은 파일의 정보
 *  반환   : W32_HANDLE - 찾기 핸들. 없으면 INVALID_HANDLE_VALUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FindFirstFileExW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_FindFirstFileW()
 */
static W32_HANDLE WIN32_ABI w32_FindFirstFileExW(const W32_WCHAR* patW, int infoLevel, void* lpData,
                                                 int searchOp, void* filter, DWORD flags)
{ (void)infoLevel;(void)searchOp;(void)filter;(void)flags; return w32_FindFirstFileW(patW, (W32_FIND_DATAW*)lpData); }
/**
 *  임시 폴더의 경로 얻기(UTF-16)
 *
 *  입력   : nLen (DWORD) - 버퍼 크기(글자 수)
 *  출력   : bufW (W32_WCHAR*) - 경로
 *  반환   : DWORD - 항상 3
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetTempPathW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_AsciiToWide()
 */
static DWORD WIN32_ABI w32_GetTempPathW(DWORD nLen, W32_WCHAR* bufW)
{ if (bufW && nLen > 0) Win32_AsciiToWide("C:/", bufW, (int)nLen); return 3; }
/**
 *  상대 경로를 전체 경로로 바꾸기
 *
 *  입력   : fnW (const W32_WCHAR*) - 파일 이름
 *           nLen (DWORD) - 버퍼 크기(글자 수)
 *  출력   : bufW (W32_WCHAR*) - 전체 경로
 *           filePart (W32_WCHAR**) - 파일 이름이 시작하는 곳(항상 NULL)
 *  반환   : DWORD - 경로의 길이
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetFullPathNameW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_WideToAscii(), Win32_NormalizePath(), strlen(), Win32_AsciiToWide()
 */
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
/**
 *  짧은 이름을 긴 이름으로 바꾸기. 그대로 복사한다
 *
 *  입력   : sW (const W32_WCHAR*) - 원본 경로나 글자(UTF-16)
 *           nLen (DWORD) - 버퍼 크기(글자 수)
 *  출력   : dW (W32_WCHAR*) - 결과 글자(UTF-16)
 *  반환   : DWORD - 길이
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetLongPathNameW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_lstrlenW()
 */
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
/**
 *  파일 옮기기(확장)
 *
 *  입력   : sW (const W32_WCHAR*) - 원본 경로나 글자(UTF-16)
 *           dW (const W32_WCHAR*) - 대상 경로(UTF-16)
 *           fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_MoveFileExW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_MoveFileW()
 */
static W32_BOOL WIN32_ABI w32_MoveFileExW(const W32_WCHAR* sW, const W32_WCHAR* dW, DWORD fl)
{ (void)fl; return w32_MoveFileW(sW, dW); }
/**
 *  파일 속성 바꾸기. 흉내만 낸다
 *
 *  입력   : pW (const W32_WCHAR*) - 파일 경로 (받기만 하고 쓰지 않는다)
 *           a (DWORD) - 속성 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetFileAttributesW()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_SetFileAttributesW(const W32_WCHAR* pW, DWORD a) { (void)pW;(void)a; return 1; }
/**
 *  열린 파일의 시각 얻기. 정해진 값을 준다
 *
 *  입력   : h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *  출력   : c (W32_FILETIME*) - 만든 시각
 *           a (W32_FILETIME*) - 읽은 시각
 *           w (W32_FILETIME*) - 바꾼 시각
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetFileTime()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_GetFileTime(W32_HANDLE h, W32_FILETIME* c, W32_FILETIME* a, W32_FILETIME* w)
{
    (void)h;
    if (c) { c->dwLowDateTime = 0; c->dwHighDateTime = 0x01DB0000; }
    if (a) { a->dwLowDateTime = 0; a->dwHighDateTime = 0x01DB0000; }
    if (w) { w->dwLowDateTime = 0; w->dwHighDateTime = 0x01DB0000; }
    return 1;
}
/**
 *  날짜와 시각을 100나노초 수로 바꾸기. 정해진 값을 준다
 *
 *  입력   : st (const W32_SYSTEMTIME*) - 날짜와 시각 (받기만 하고 쓰지 않는다)
 *  출력   : ft (W32_FILETIME*) - 결과
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SystemTimeToFileTime()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_SystemTimeToFileTime(const W32_SYSTEMTIME* st, W32_FILETIME* ft)
{ (void)st; if (ft) { ft->dwLowDateTime = 0; ft->dwHighDateTime = 0x01DB0000; } return 1; }
/**
 *  열린 파일의 정보 얻기
 *
 *  입력   : h (W32_HANDLE) - 핸들
 *  출력   : info (void*) - 속성, 크기, 링크 수(1). 나머지는 0
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetFileInformationByHandle()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), file_to_idx(), memset()
 */
static W32_BOOL WIN32_ABI w32_GetFileInformationByHandle(W32_HANDLE h, void* info)
{
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    int idx = file_to_idx(h);
    if (!p || idx < 0 || !p->files[idx].used || !info) return 0;
    DWORD* dw = (DWORD*)info;
    memset(info, 0, 52);
    dw[0] = W32_FILE_ATTRIBUTE_NORMAL;
    // [비트] 비트 32 위쪽만 꺼낸다
    dw[8] = (DWORD)(p->files[idx].size >> 32);
    // [비트] 아래 32비트만 쓴다
    dw[9] = (DWORD)(p->files[idx].size & 0xFFFFFFFFULL);
    dw[10] = 1;
    return 1;
}
/**
 *  열린 파일의 확장 정보 얻기. 지금은 지원하지 않는다
 *
 *  입력   : h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *           cls (int) - 정보 종류 (받기만 하고 쓰지 않는다)
 *           buf (void*) - 버퍼 (받기만 하고 쓰지 않는다)
 *           sz (DWORD) - 크기 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 0 (늘 실패 또는 아니라고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetFileInformationByHandleEx()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_GetFileInformationByHandleEx(W32_HANDLE h, int cls, void* buf, DWORD sz)
{ (void)h;(void)cls;(void)buf;(void)sz; return 0; }
/**
 *  열린 파일의 정보 바꾸기. 흉내만 낸다
 *
 *  입력   : h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *           cls (int) - 정보 종류 (받기만 하고 쓰지 않는다)
 *           buf (void*) - 버퍼 (받기만 하고 쓰지 않는다)
 *           sz (DWORD) - 크기 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetFileInformationByHandle()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_SetFileInformationByHandle(W32_HANDLE h, int cls, void* buf, DWORD sz)
{ (void)h;(void)cls;(void)buf;(void)sz; return 1; }
/**
 *  파일 열기(새 방식)
 *
 *  입력   : nameW (const W32_WCHAR*) - 이름 또는 경로(UTF-16)
 *           acc (DWORD) - 열 때 바라는 권한 비트
 *           sh (DWORD) - 공유 방식
 *           disp (DWORD) - 만들기 방식(새로 만들기, 있는 것 열기 등)
 *           ext (void*) - 확장 인자 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HANDLE - 파일 핸들. 실패하면 INVALID_HANDLE_VALUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFile2()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_CreateFileW()
 */
static W32_HANDLE WIN32_ABI w32_CreateFile2(const W32_WCHAR* nameW, DWORD acc, DWORD sh, DWORD disp, void* ext)
{ (void)ext; return w32_CreateFileW(nameW, acc, sh, NULL, disp, 0, NULL); }
/**
 *  파일 복사(새 방식)
 *
 *  입력   : sW (const W32_WCHAR*) - 원본 경로나 글자(UTF-16)
 *           dW (const W32_WCHAR*) - 대상 경로(UTF-16)
 *           ext (void*) - 확장 인자 (받기만 하고 쓰지 않는다)
 *  반환   : int - 성공하면 0, 실패하면 E_FAIL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CopyFile2()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_CopyFileW()
 */
static int WIN32_ABI w32_CopyFile2(const W32_WCHAR* sW, const W32_WCHAR* dW, void* ext)
{ (void)ext; return w32_CopyFileW(sW, dW, 0) ? 0 : -2147467259; }
/**
 *  드라이브 이름을 이어서 얻기("C:\" 0 "D:\" 0 0)
 *
 *  입력   : nLen (DWORD) - 버퍼 크기(글자 수)
 *  출력   : bufW (W32_WCHAR*) - 이름 목록
 *  반환   : DWORD - 필요한 글자 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetLogicalDriveStringsW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_GetLogicalDrives()
 */
static DWORD WIN32_ABI w32_GetLogicalDriveStringsW(DWORD nLen, W32_WCHAR* bufW)
{
    DWORD mask = w32_GetLogicalDrives();
    int pos = 0;
    for (int i = 0; i < 26; i++)
    {
        // [비트] 비트 i가 켜져 있으면 'A' + i 드라이브가 있다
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
/**
 *  드라이브의 남은 공간 얻기(UTF-16)
 *
 *  입력   : rootW (const W32_WCHAR*) - 드라이브 경로
 *  출력   : avail (QWORD*) - 프로그램이 쓸 수 있는 남은 바이트 수
 *           tot (QWORD*) - 전체 바이트 수
 *           freeB (QWORD*) - 남은 바이트 수
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetDiskFreeSpaceExW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_WideToAscii(), w32_GetDiskFreeSpaceExA()
 */
static W32_BOOL WIN32_ABI w32_GetDiskFreeSpaceExW(const W32_WCHAR* rootW, QWORD* avail, QWORD* tot, QWORD* freeB)
{
    char root[VFS_MAX_PATH];
    root[0] = 0;
    if (rootW) Win32_WideToAscii(rootW, root, sizeof(root));
    return w32_GetDiskFreeSpaceExA(root, avail, tot, freeB);
}

/**
 *  쓸 수 있는 코드 페이지인지 묻기
 *
 *  입력   : cp (W32_UINT) - 코드 페이지 번호 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_IsValidCodePage()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_IsValidCodePage(W32_UINT cp) { (void)cp; return 1; }
/**
 *  기본 코드 페이지 얻기
 *
 *  입력   : 없음
 *  반환   : W32_UINT - 항상 65001(UTF-8)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetACP()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_UINT WIN32_ABI w32_GetACP(void) { return 65001; }
/**
 *  콘솔 코드 페이지 얻기
 *
 *  입력   : 없음
 *  반환   : W32_UINT - 항상 437
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetOEMCP()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_UINT WIN32_ABI w32_GetOEMCP(void) { return 437; }
/**
 *  파일 함수가 ANSI를 쓰는지 묻기
 *
 *  입력   : 없음
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_AreFileApisANSI()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_AreFileApisANSI(void) { return 1; }
/**
 *  코드 페이지의 정보 얻기
 *
 *  입력   : cp (W32_UINT) - 코드 페이지 번호 (받기만 하고 쓰지 않는다)
 *  출력   : cpInfo (BYTE*) - 글자 하나의 최대 바이트 수(4)와 대신 쓸 글자('?')
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetCPInfo()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : memset()
 */
static W32_BOOL WIN32_ABI w32_GetCPInfo(W32_UINT cp, BYTE* cpInfo)
{
    (void)cp;
    if (!cpInfo) return 0;
    memset(cpInfo, 0, 20);
    *(DWORD*)cpInfo = 4; // MaxCharSize
    cpInfo[4] = '?';
    return 1;
}
/**
 *  두 UTF-16 글자의 순서 비교
 *
 *  입력   : loc (DWORD) - 언어 설정(로캘) (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 비트 0이면 영문 대소문자를 가리지 않는다
 *           s1 (const W32_WCHAR*) - 첫 번째 글자
 *           n1 (int) - 글자 수. 음수이면 끝까지
 *           s2 (const W32_WCHAR*) - 두 번째 글자
 *           n2 (int) - 글자 수. 음수이면 끝까지
 *  반환   : int - 1 앞, 2 같음, 3 뒤
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CompareStringW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_CompareStringEx()
 *  호출하는 함수 : w32_lstrlenW()
 */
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
        // [비트] 비트 0(NORM_IGNORECASE)이 켜져 있으면 대문자를 소문자로 바꿔 비교한다
        if (fl & 1) { if (a >= 'A' && a <= 'Z') a += 32; if (b >= 'A' && b <= 'Z') b += 32; }
        if (a < b) return 1;
        if (a > b) return 3;
    }
    if (l1 < l2) return 1;
    if (l1 > l2) return 3;
    return 2;
}
/**
 *  두 UTF-16 글자의 순서 비교(확장)
 *
 *  입력   : loc (const W32_WCHAR*) - 언어 설정(로캘) (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 옵션 비트
 *           s1 (const W32_WCHAR*) - 첫 번째 글자
 *           n1 (int) - 글자 수
 *           s2 (const W32_WCHAR*) - 두 번째 글자
 *           n2 (int) - 글자 수
 *           vi (void*) - 버전 정보 (받기만 하고 쓰지 않는다)
 *           res (void*) - 예약된 인자 (받기만 하고 쓰지 않는다)
 *           p (QWORD) - 예약된 인자 (받기만 하고 쓰지 않는다)
 *  반환   : int - 1 앞, 2 같음, 3 뒤
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CompareStringEx()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_CompareStringW()
 */
static int WIN32_ABI w32_CompareStringEx(const W32_WCHAR* loc, DWORD fl, const W32_WCHAR* s1, int n1,
                                         const W32_WCHAR* s2, int n2, void* vi, void* res, QWORD p)
{ (void)loc;(void)vi;(void)res;(void)p; return w32_CompareStringW(0, fl, s1, n1, s2, n2); }
/**
 *  대문자나 소문자로 바꾸기
 *
 *  입력   : loc (DWORD) - 언어 설정(로캘) (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 0x100 소문자로, 0x200 대문자로
 *           src (const W32_WCHAR*) - 원본 글자(UTF-16)
 *           cchSrc (int) - 원본 글자 수. 음수이면 0으로 끝나는 글자
 *           cchDst (int) - 결과 버퍼의 글자 수. 0이면 필요한 크기만 알려 준다
 *  출력   : dst (W32_WCHAR*) - 결과 버퍼(UTF-16)
 *  반환   : int - 글자 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_LCMapStringW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_LCMapStringEx()
 *  호출하는 함수 : w32_lstrlenW()
 */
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
        // [비트] 비트 8(LCMAP_LOWERCASE)은 소문자로, 비트 9(LCMAP_UPPERCASE)는 대문자로 바꾸라는 뜻이다
        if ((fl & 0x100) && c >= 'A' && c <= 'Z') c += 32;
        else if ((fl & 0x200) && c >= 'a' && c <= 'z') c -= 32;
        dst[i] = c;
    }
    return n;
}
/**
 *  대문자나 소문자로 바꾸기(확장)
 *
 *  입력   : loc (const W32_WCHAR*) - 언어 설정(로캘) (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 옵션 비트
 *           s (const W32_WCHAR*) - 글자(UTF-16)
 *           cs (int) - 원본 글자 수
 *           cd (int) - 버퍼의 글자 수
 *           vi (void*) - 버전 정보 (받기만 하고 쓰지 않는다)
 *           res (void*) - 예약된 인자 (받기만 하고 쓰지 않는다)
 *           p (QWORD) - 예약된 인자 (받기만 하고 쓰지 않는다)
 *  출력   : d (W32_WCHAR*) - 결과 버퍼
 *  반환   : int - 글자 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_LCMapStringEx()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_LCMapStringW()
 */
static int WIN32_ABI w32_LCMapStringEx(const W32_WCHAR* loc, DWORD fl, const W32_WCHAR* s, int cs,
                                       W32_WCHAR* d, int cd, void* vi, void* res, QWORD p)
{ (void)loc;(void)vi;(void)res;(void)p; return w32_LCMapStringW(0, fl, s, cs, d, cd); }
/**
 *  글자마다 종류(대문자, 숫자, 빈칸 등) 얻기
 *
 *  입력   : infoType (DWORD) - 정보 종류 (받기만 하고 쓰지 않는다)
 *           src (const W32_WCHAR*) - 원본 글자(UTF-16)
 *           cch (int) - 글자 수. 음수이면 0으로 끝나는 글자
 *  출력   : charType (WORD*) - 글자마다 한 칸씩의 종류 비트
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetStringTypeW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_lstrlenW()
 */
static W32_BOOL WIN32_ABI w32_GetStringTypeW(DWORD infoType, const W32_WCHAR* src, int cch, WORD* charType)
{
    (void)infoType;
    if (!src || !charType) return 0;
    int len = (cch < 0) ? (w32_lstrlenW(src) + 1) : cch;
    for (int i = 0; i < len; i++)
    {
        W32_WCHAR c = src[i]; WORD t = 0;
        // [비트] 글자 종류 비트 : 0 대문자, 1 소문자, 2 숫자, 3 빈칸, 7 16진수 숫자, 8 영문자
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
/**
 *  언어 설정 얻기. 빈 글자를 준다
 *
 *  입력   : loc (DWORD) - 언어 설정(로캘) (받기만 하고 쓰지 않는다)
 *           lct (DWORD) - 항목 번호 (받기만 하고 쓰지 않는다)
 *           cch (int) - 글자 수. 음수이면 0으로 끝나는 글자
 *  출력   : buf (W32_WCHAR*) - 결과 글자를 받을 버퍼
 *  반환   : int - 항상 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetLocaleInfoW()
 *  등록된 표 : gs_vWin32Exports
 */
static int WIN32_ABI w32_GetLocaleInfoW(DWORD loc, DWORD lct, W32_WCHAR* buf, int cch)
{ (void)loc;(void)lct; if (buf && cch > 0) buf[0] = 0; return 1; }
/**
 *  언어 설정 얻기(확장). 빈 글자를 준다
 *
 *  입력   : loc (const W32_WCHAR*) - 언어 설정(로캘) (받기만 하고 쓰지 않는다)
 *           lct (DWORD) - 항목 번호 (받기만 하고 쓰지 않는다)
 *           cch (int) - 글자 수. 음수이면 0으로 끝나는 글자
 *  출력   : buf (W32_WCHAR*) - 결과 글자를 받을 버퍼
 *  반환   : int - 항상 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetLocaleInfoEx()
 *  등록된 표 : gs_vWin32Exports
 */
static int WIN32_ABI w32_GetLocaleInfoEx(const W32_WCHAR* loc, DWORD lct, W32_WCHAR* buf, int cch)
{ (void)loc;(void)lct; if (buf && cch > 0) buf[0] = 0; return 1; }
/**
 *  있는 언어 설정인지 묻기
 *
 *  입력   : loc (DWORD) - 언어 설정(로캘) (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_IsValidLocale()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_IsValidLocale(DWORD loc, DWORD fl) { (void)loc;(void)fl; return 1; }
/**
 *  사용자의 언어 설정 번호 얻기
 *
 *  입력   : 없음
 *  반환   : DWORD - 항상 0x0409(미국 영어)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetUserDefaultLCID()
 *  등록된 표 : gs_vWin32Exports
 */
static DWORD WIN32_ABI w32_GetUserDefaultLCID(void) { return 0x0409; }
/**
 *  언어 설정 목록 얻기. 콜백을 부르지 않는다
 *
 *  입력   : cb (void*) - 하나마다 부를 함수 (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_EnumSystemLocalesW()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_EnumSystemLocalesW(void* cb, DWORD fl) { (void)cb;(void)fl; return 1; }
/**
 *  날짜를 글자로 만들기. 정해진 글자를 준다
 *
 *  입력   : a (DWORD) - 언어 설정 (받기만 하고 쓰지 않는다)
 *           b (DWORD) - 옵션 (받기만 하고 쓰지 않는다)
 *           c (const void*) - 날짜 (받기만 하고 쓰지 않는다)
 *           d (const void*) - 서식 (받기만 하고 쓰지 않는다)
 *           n (int) - 버퍼 크기
 *  출력   : buf (W32_WCHAR*) - 결과 글자를 받을 버퍼
 *  반환   : int - 항상 11
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetDateFormatW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_AsciiToWide()
 */
static int WIN32_ABI w32_GetDateFormatW(DWORD a, DWORD b, const void* c, const void* d, W32_WCHAR* buf, int n)
{ (void)a;(void)b;(void)c;(void)d; if (buf && n > 0) Win32_AsciiToWide("2026-12-22", buf, n); return 11; }
/**
 *  시각을 글자로 만들기. 정해진 글자를 준다
 *
 *  입력   : a (DWORD) - 언어 설정 (받기만 하고 쓰지 않는다)
 *           b (DWORD) - 옵션 (받기만 하고 쓰지 않는다)
 *           c (const void*) - 시각 (받기만 하고 쓰지 않는다)
 *           d (const void*) - 서식 (받기만 하고 쓰지 않는다)
 *           n (int) - 버퍼 크기
 *  출력   : buf (W32_WCHAR*) - 결과 글자를 받을 버퍼
 *  반환   : int - 항상 9
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetTimeFormatW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_AsciiToWide()
 */
static int WIN32_ABI w32_GetTimeFormatW(DWORD a, DWORD b, const void* c, const void* d, W32_WCHAR* buf, int n)
{ (void)a;(void)b;(void)c;(void)d; if (buf && n > 0) Win32_AsciiToWide("12:00:00", buf, n); return 9; }
/**
 *  시간대 정보 얻기. 0으로 채운다(협정 세계시)
 *
 *  입력   : 없음
 *  출력   : tzi (void*) - 시간대 정보
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetTimeZoneInformation()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : memset()
 */
static DWORD WIN32_ABI w32_GetTimeZoneInformation(void* tzi) { if (tzi) memset(tzi, 0, 172); return 0; }
/**
 *  환경 변수 전체 얻기. 빈 목록을 준다
 *
 *  입력   : 없음
 *  반환   : W32_WCHAR* - 목록의 주소
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetEnvironmentStringsW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : AllocateMemory(), memset()
 */
static W32_WCHAR* WIN32_ABI w32_GetEnvironmentStringsW(void)
{
    W32_WCHAR* env = (W32_WCHAR*)AllocateMemory(64);
    if (env) { memset(env, 0, 64); }
    return env;
}
/**
 *  환경 변수 목록 돌려주기
 *
 *  입력   : env (W32_WCHAR*) - 목록의 주소
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FreeEnvironmentStringsW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : FreeMemory()
 */
static W32_BOOL WIN32_ABI w32_FreeEnvironmentStringsW(W32_WCHAR* env) { if (env) FreeMemory(env); return 1; }
/**
 *  환경 변수 바꾸기. 흉내만 낸다
 *
 *  입력   : n (const W32_WCHAR*) - 이름 (받기만 하고 쓰지 않는다)
 *           v (const W32_WCHAR*) - 값 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetEnvironmentVariableW()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_SetEnvironmentVariableW(const W32_WCHAR* n, const W32_WCHAR* v) { (void)n;(void)v; return 1; }
/**
 *  표준 핸들 바꾸기. 흉내만 낸다
 *
 *  입력   : id (DWORD) - 어느 표준 핸들인지 (받기만 하고 쓰지 않는다)
 *           h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetStdHandle()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_SetStdHandle(DWORD id, W32_HANDLE h) { (void)id;(void)h; return 1; }
/**
 *  콘솔의 코드 페이지 얻기
 *
 *  입력   : 없음
 *  반환   : W32_UINT - 항상 65001(UTF-8)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetConsoleOutputCP()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_UINT WIN32_ABI w32_GetConsoleOutputCP(void) { return 65001; }
/**
 *  콘솔의 동작 방식 얻기
 *
 *  입력   : h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *  출력   : m (DWORD*) - 동작 방식 비트(7)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetConsoleMode()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_GetConsoleMode(W32_HANDLE h, DWORD* m) { (void)h; if (m) *m = 7; return 1; }
/**
 *  콘솔의 크기 얻기. 80칸 25줄이라고 답한다
 *
 *  입력   : h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *  출력   : info (void*) - 크기와 커서 위치
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetConsoleScreenBufferInfo()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : memset()
 */
static W32_BOOL WIN32_ABI w32_GetConsoleScreenBufferInfo(W32_HANDLE h, void* info)
{
    (void)h;
    if (!info) return 0;
    BYTE* b = (BYTE*)info;
    memset(b, 0, 22);
    *(WORD*)(b + 0) = 80; *(WORD*)(b + 2) = 25;
    *(WORD*)(b + 12) = 79; *(WORD*)(b + 14) = 24;
    *(WORD*)(b + 18) = 80; *(WORD*)(b + 20) = 25;
    return 1;
}
/**
 *  프로그램이 쓸 수 있는 코어를 비트로 얻기
 *
 *  입력   : h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *  출력   : lpProcMask (QWORD*) - 프로그램이 쓸 수 있는 코어
 *           lpSysMask (QWORD*) - 켜져 있는 코어
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetProcessAffinityMask()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : GetOnlineProcessorCount()
 */
static W32_BOOL WIN32_ABI w32_GetProcessAffinityMask(W32_HANDLE h, QWORD* lpProcMask, QWORD* lpSysMask)
{
    (void)h;
    int online = GetOnlineProcessorCount();
    if (online < 1) online = 1;
    if (online > 63) online = 63;
    // [비트] 켜진 코어 수만큼 아래쪽 비트를 1로 채운다(예: 4개이면 0xF)
    QWORD mask = (1ULL << online) - 1ULL;
    if (lpProcMask) *lpProcMask = mask;
    if (lpSysMask) *lpSysMask = mask;
    return 1;
}
/**
 *  시스템 폴더 이름 얻기(UTF-16)
 *
 *  입력   : uSize (W32_UINT) - 버퍼 크기
 *  출력   : buf (W32_WCHAR*) - 결과 글자를 받을 버퍼
 *  반환   : W32_UINT - 이름의 길이
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetSystemDirectoryW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : strlen(), Win32_AsciiToWide()
 */
static W32_UINT WIN32_ABI w32_GetSystemDirectoryW(W32_WCHAR* buf, W32_UINT uSize)
{
    const char* sysDir = "C:\\Windows\\System32";
    int len = (int)strlen(sysDir);
    if (buf && uSize > 0) Win32_AsciiToWide(sysDir, buf, (int)uSize);
    return (W32_UINT)len;
}
/**
 *  콘솔에서 읽기(UTF-16). 지금은 0글자를 읽었다고 답한다
 *
 *  입력   : h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *           buf (void*) - 버퍼 (받기만 하고 쓰지 않는다)
 *           n (DWORD) - 버퍼 크기 (받기만 하고 쓰지 않는다)
 *           ov (void*) - 비동기 입출력 정보(OVERLAPPED) (받기만 하고 쓰지 않는다)
 *  출력   : rd (DWORD*) - 실제로 읽은 수
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleW()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_ReadConsoleW(W32_HANDLE h, void* buf, DWORD n, DWORD* rd, void* ov)
{ (void)h;(void)buf;(void)n;(void)ov; if (rd) *rd = 0; return 1; }
/**
 *  콘솔에서 떨어지기. 흉내만 낸다
 *
 *  입력   : 없음
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FreeConsole()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_FreeConsole(void) { return 1; }
/**
 *  콘솔 글자 색 바꾸기. 흉내만 낸다
 *
 *  입력   : h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *           a (WORD) - 색 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTextAttribute()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_SetConsoleTextAttribute(W32_HANDLE h, WORD a) { (void)h;(void)a; return 1; }
/**
 *  힙 메모리 블록의 크기 얻기
 *
 *  입력   : h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *           f (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           m (const void*) - 메모리 블록
 *  반환   : QWORD - 할당된 크기(요청한 크기보다 클 수 있다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_HeapSize()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : GetAllocatedBlockSize()
 */
static QWORD WIN32_ABI w32_HeapSize(W32_HANDLE h, DWORD f, const void* m)
{ (void)h;(void)f; return m ? GetAllocatedBlockSize((void*)m) : 0; }
/**
 *  힙의 정보 얻기. 빈 정보를 준다
 *
 *  입력   : h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *           c (int) - 정보 종류 (받기만 하고 쓰지 않는다)
 *           info (void*) - 결과 버퍼 (받기만 하고 쓰지 않는다)
 *           len (QWORD) - 버퍼 크기 (받기만 하고 쓰지 않는다)
 *  출력   : outLen (QWORD*) - 채운 크기(0)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_HeapQueryInformation()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_HeapQueryInformation(W32_HANDLE h, int c, void* info, QWORD len, QWORD* outLen)
{ (void)h;(void)c;(void)info;(void)len; if (outLen) *outLen = 0; return 1; }
/**
 *  핸들 복제. 같은 핸들을 준다
 *
 *  입력   : sp (W32_HANDLE) - 원본 프로그램 (받기만 하고 쓰지 않는다)
 *           sh (W32_HANDLE) - 원본 핸들
 *           tp (W32_HANDLE) - 대상 프로그램 (받기만 하고 쓰지 않는다)
 *           acc (DWORD) - 열 때 바라는 권한 비트 (받기만 하고 쓰지 않는다)
 *           inh (W32_BOOL) - 물려줄지 (받기만 하고 쓰지 않는다)
 *           opt (DWORD) - 옵션 (받기만 하고 쓰지 않는다)
 *  출력   : th (W32_HANDLE*) - 복제한 핸들
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DuplicateHandle()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_DuplicateHandle(W32_HANDLE sp, W32_HANDLE sh, W32_HANDLE tp, W32_HANDLE* th,
                                              DWORD acc, W32_BOOL inh, DWORD opt)
{ (void)sp;(void)tp;(void)acc;(void)inh;(void)opt; if (th) *th = sh; return 1; }
/**
 *  파이프 만들기. 표준 입력과 출력 핸들을 준다
 *
 *  입력   : sa (void*) - 보안 설정 (받기만 하고 쓰지 않는다)
 *           sz (DWORD) - 크기 (받기만 하고 쓰지 않는다)
 *  출력   : rd (W32_HANDLE*) - 읽는 쪽 핸들
 *           wr (W32_HANDLE*) - 쓰는 쪽 핸들
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreatePipe()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_CreatePipe(W32_HANDLE* rd, W32_HANDLE* wr, void* sa, DWORD sz)
{ (void)sa;(void)sz; if (rd) *rd = (W32_HANDLE)1; if (wr) *wr = (W32_HANDLE)2; return 1; }
/**
 *  스레드 번호로 핸들 얻기
 *
 *  입력   : acc (DWORD) - 열 때 바라는 권한 비트 (받기만 하고 쓰지 않는다)
 *           inh (W32_BOOL) - 물려줄지 (받기만 하고 쓰지 않는다)
 *           tid (DWORD) - 스레드 번호
 *  반환   : W32_HANDLE - 스레드 핸들. 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_OpenThread()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static W32_HANDLE WIN32_ABI w32_OpenThread(DWORD acc, W32_BOOL inh, DWORD tid)
{
    (void)acc;(void)inh;
    WIN32_PROCESS* p = Win32_GetCurrentProcess();
    if (!p) return NULL;
    for (int i = 0; i < WIN32_MAX_THREADS; i++)
        // [비트] 아래 32비트만 쓴다
        if (p->threads[i].used && (DWORD)(p->threads[i].qwTaskID & 0xFFFFFFFFULL) == tid)
            return (W32_HANDLE)(H_THREAD_BASE + (QWORD)i);
    return NULL;
}
/**
 *  다른 스레드의 레지스터 얻기. 0으로만 채운다
 *
 *  입력   : h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *  출력   : ctx (void*) - CONTEXT 구조체
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetThreadContext()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : memset()
 */
static W32_BOOL WIN32_ABI w32_GetThreadContext(W32_HANDLE h, void* ctx) { (void)h; if (ctx) memset(ctx, 0, 1232); return 1; }
/**
 *  기다릴 수 있는 타이머 만들기. 이미 신호가 켜진 이벤트로 대신한다
 *
 *  입력   : sa (void*) - 보안 설정 (받기만 하고 쓰지 않는다)
 *           nm (const W32_WCHAR*) - 이름 (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           acc (DWORD) - 열 때 바라는 권한 비트 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HANDLE - 이벤트 핸들
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateWaitableTimerExW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_CreateEventA()
 */
static W32_HANDLE WIN32_ABI w32_CreateWaitableTimerExW(void* sa, const W32_WCHAR* nm, DWORD fl, DWORD acc)
{ (void)sa;(void)nm;(void)fl;(void)acc; return w32_CreateEventA(NULL, 0, 1, NULL); }
/**
 *  타이머 맞추기. 시간을 기다리지 않고 바로 신호를 켠다
 *
 *  입력   : h (W32_HANDLE) - 핸들
 *           due (const long long*) - 울릴 시각 (받기만 하고 쓰지 않는다)
 *           per (long) - 되풀이 간격 (받기만 하고 쓰지 않는다)
 *           comp (void*) - 울릴 때 부를 함수 (받기만 하고 쓰지 않는다)
 *           arg (void*) - 그 함수에 넘길 값 (받기만 하고 쓰지 않는다)
 *           res (W32_BOOL) - 절전에서 깨울지 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetWaitableTimer()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_SetEvent()
 */
static W32_BOOL WIN32_ABI w32_SetWaitableTimer(W32_HANDLE h, const long long* due, long per, void* comp, void* arg, W32_BOOL res)
{ (void)due;(void)per;(void)comp;(void)arg;(void)res; return w32_SetEvent(h); }
/**
 *  CPU 구성 정보 얻기. 지금은 지원하지 않는다
 *
 *  입력   : buf (void*) - 버퍼 (받기만 하고 쓰지 않는다)
 *  출력   : retLen (DWORD*) - 필요한 크기(0)
 *  반환   : W32_BOOL - 항상 0 (늘 실패 또는 아니라고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetLogicalProcessorInformation()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_GetLogicalProcessorInformation(void* buf, DWORD* retLen)
{ (void)buf; if (retLen) *retLen = 0; return 0; }
/**
 *  버전 비교 조건 만들기. 그대로 돌려준다
 *
 *  입력   : mask (QWORD) - 지금까지의 조건
 *           typeMask (DWORD) - 비교할 항목 (받기만 하고 쓰지 않는다)
 *           cond (BYTE) - 비교 방법 (받기만 하고 쓰지 않는다)
 *  반환   : QWORD - mask 그대로
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_VerSetConditionMask()
 *  등록된 표 : gs_vWin32Exports
 */
static QWORD WIN32_ABI w32_VerSetConditionMask(QWORD mask, DWORD typeMask, BYTE cond) { (void)typeMask;(void)cond; return mask; }
/**
 *  Windows 버전이 조건에 맞는지 묻기. 항상 맞다고 답한다
 *
 *  입력   : vi (void*) - 바라는 버전 (받기만 하고 쓰지 않는다)
 *           typeMask (DWORD) - 비교할 항목 (받기만 하고 쓰지 않는다)
 *           condMask (QWORD) - 조건 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_VerifyVersionInfoW()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_VerifyVersionInfoW(void* vi, DWORD typeMask, QWORD condMask) { (void)vi;(void)typeMask;(void)condMask; return 1; }
/**
 *  디버그 글자 출력(UTF-16). 콘솔에 쓴다
 *
 *  입력   : sW (const W32_WCHAR*) - 원본 경로나 글자(UTF-16)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_OutputDebugStringW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_WideToAscii(), w32_OutputDebugStringA()
 */
static void WIN32_ABI w32_OutputDebugStringW(const W32_WCHAR* sW)
{ char tmp[256]; if (sW) { Win32_WideToAscii(sW, tmp, sizeof(tmp)); w32_OutputDebugStringA(tmp); } }
/**
 *  오류 번호를 글로 바꾸기. "Err 번호" 꼴로 만든다
 *
 *  입력   : fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           src (const void*) - 글의 출처 (받기만 하고 쓰지 않는다)
 *           id (DWORD) - 오류 번호
 *           lang (DWORD) - 언어 (받기만 하고 쓰지 않는다)
 *           sz (DWORD) - 크기
 *           args (void*) - 끼워 넣을 값 (받기만 하고 쓰지 않는다)
 *  출력   : buf (char*) - 결과 글자를 받을 버퍼
 *  반환   : DWORD - 글자 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FormatMessageA()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_FormatMessageW()
 *  호출하는 함수 : sprintf(), strlen()
 */
static DWORD WIN32_ABI w32_FormatMessageA(DWORD fl, const void* src, DWORD id, DWORD lang, char* buf, DWORD sz, void* args)
{ (void)fl;(void)src;(void)lang;(void)args; if (buf && sz > 0) sprintf(buf, "Err %u", id); return buf ? (DWORD)strlen(buf) : 0; }
/**
 *  오류 번호를 글로 바꾸기(UTF-16)
 *
 *  입력   : fl (DWORD) - 옵션 비트
 *           src (const void*) - 글의 출처
 *           id (DWORD) - 오류 번호
 *           lang (DWORD) - 언어
 *           sz (DWORD) - 크기
 *           args (void*) - 끼워 넣을 값
 *  출력   : buf (W32_WCHAR*) - 결과 글자를 받을 버퍼
 *  반환   : DWORD - 글자 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_FormatMessageW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_FormatMessageA(), Win32_AsciiToWide()
 */
static DWORD WIN32_ABI w32_FormatMessageW(DWORD fl, const void* src, DWORD id, DWORD lang, W32_WCHAR* buf, DWORD sz, void* args)
{ char tmp[64]; DWORD n = w32_FormatMessageA(fl, src, id, lang, tmp, sizeof(tmp), args); if (buf && sz > 0) Win32_AsciiToWide(tmp, buf, (int)sz); return n; }

/**
 *  "1.2.3.4" 글자를 IPv4 주소로 바꾸기. IPv6는 지원하지 않는다
 *
 *  입력   : af (int) - 주소 종류(2 = IPv4) (받기만 하고 쓰지 않는다)
 *           src (const char*) - 원본 글자
 *  출력   : dst (void*) - 주소(네트워크 순서)
 *  반환   : int - 맞는 글자이면 1, 아니면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_inet_pton()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : parse_ipv4_dotted()
 */
static int WIN32_ABI w32_inet_pton(int af, const char* src, void* dst)
{ (void)af; return parse_ipv4_dotted(src, (DWORD*)dst) ? 1 : 0; }
/**
 *  IPv4 주소를 글자로 바꾸기
 *
 *  입력   : af (int) - 주소 종류(2 = IPv4) (받기만 하고 쓰지 않는다)
 *           src (const void*) - 주소(네트워크 순서)
 *           cnt (QWORD) - dst의 크기(16 이상)
 *  출력   : dst (char*) - 결과 버퍼
 *  반환   : const char* - dst. 버퍼가 작으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_inet_ntop()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : sprintf()
 */
static const char* WIN32_ABI w32_inet_ntop(int af, const void* src, char* dst, QWORD cnt)
{
    (void)af;
    if (!src || !dst || cnt < 16) return NULL;
    const BYTE* b = (const BYTE*)src;
    sprintf(dst, "%u.%u.%u.%u", (DWORD)b[0], (DWORD)b[1], (DWORD)b[2], (DWORD)b[3]);
    return dst;
}
/**
 *  소켓 주소를 글자로 바꾸기. 항상 "0.0.0.0"을 준다
 *
 *  입력   : sa (void*) - 소켓 주소 (받기만 하고 쓰지 않는다)
 *           slen (DWORD) - 주소의 크기 (받기만 하고 쓰지 않는다)
 *           pi (void*) - 프로토콜 정보 (받기만 하고 쓰지 않는다)
 *           strLen (DWORD*) - 들어올 때는 버퍼 크기, 나갈 때는 글자 수
 *  출력   : str (W32_WCHAR*) - 글자
 *           strLen (DWORD*) - 들어올 때는 버퍼 크기, 나갈 때는 글자 수
 *  반환   : int - 성공하면 0, 버퍼가 작으면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WSAAddressToStringW()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_AsciiToWide()
 */
static int WIN32_ABI w32_WSAAddressToStringW(void* sa, DWORD slen, void* pi, W32_WCHAR* str, DWORD* strLen)
{ (void)sa;(void)slen;(void)pi; if (str && strLen && *strLen > 8) { Win32_AsciiToWide("0.0.0.0", str, (int)*strLen); *strLen = 8; return 0; } return -1; }
typedef struct { QWORD fd; short events, revents; } W32_POLLFD;
/**
 *  여러 소켓이 준비될 때까지 기다리기
 *
 *  입력   : fds (W32_POLLFD*) - 소켓과 바라는 일(events). 준비된 일(revents)이 채워진다
 *           nfds (W32_UINT) - 소켓 수
 *           timeout (int) - 기다릴 시간(밀리초). 음수이면 끝없이
 *  출력   : fds (W32_POLLFD*) - 소켓과 바라는 일(events). 준비된 일(revents)이 채워진다
 *  반환   : int - 준비된 소켓 수. 시간이 지났으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WSAPoll()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : GetTickCount(), sock_ready(), Sleep()
 */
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
            // [비트] sock_ready()의 비트 0 = 읽을 것이 있음 → POLLRDNORM(0x100), POLLRDBAND(0x200)
            if (r & 1) fds[i].revents |= fds[i].events & 0x0300;        // POLLRDNORM | POLLRDBAND
            // [비트] 비트 1 = 연결이 끝났음 → POLLHUP(0x002)
            if (r & 2) fds[i].revents |= 0x0002;                        // POLLHUP
            // [비트] 비트 2 = 쓸 자리가 있음 → POLLWRNORM(0x010)
            if (r & 4) fds[i].revents |= fds[i].events & 0x0010;        // POLLWRNORM
            if (fds[i].revents) hits++;
        }
        if (hits || timeout == 0 || (timeout > 0 && GetTickCount() - start >= (QWORD)timeout)) return hits;
        Sleep(1);
    }
}
/**
 *  소켓에 명령 보내기. 흉내만 낸다
 *
 *  입력   : s (int) - 소켓 번호 (받기만 하고 쓰지 않는다)
 *           code (DWORD) - 명령 (받기만 하고 쓰지 않는다)
 *           inB (void*) - 입력 버퍼 (받기만 하고 쓰지 않는다)
 *           inL (DWORD) - 입력 크기 (받기만 하고 쓰지 않는다)
 *           outB (void*) - 출력 버퍼 (받기만 하고 쓰지 않는다)
 *           outL (DWORD) - 출력 크기 (받기만 하고 쓰지 않는다)
 *           ov (void*) - 비동기 입출력 정보(OVERLAPPED) (받기만 하고 쓰지 않는다)
 *           cr (void*) - 끝나면 부를 함수 (받기만 하고 쓰지 않는다)
 *  출력   : retB (DWORD*) - 출력한 크기(0)
 *  반환   : int - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WSAIoctl()
 *  등록된 표 : gs_vWin32Exports
 */
static int WIN32_ABI w32_WSAIoctl(int s, DWORD code, void* inB, DWORD inL, void* outB, DWORD outL, DWORD* retB, void* ov, void* cr)
{ (void)s;(void)code;(void)inB;(void)inL;(void)outB;(void)outL;(void)ov;(void)cr; if (retB) *retB = 0; return 0; }
/**
 *  보낸 쪽을 알면서 받기(확장). 지금은 지원하지 않는다
 *
 *  입력   : s (int) - 소켓 번호 (받기만 하고 쓰지 않는다)
 *           bufs (void*) - 버퍼 목록 (받기만 하고 쓰지 않는다)
 *           cnt (DWORD) - 버퍼 수 (받기만 하고 쓰지 않는다)
 *           fl (DWORD*) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           from (void*) - 보낸 쪽의 주소 (받기만 하고 쓰지 않는다)
 *           flen (int*) - 주소의 크기 (받기만 하고 쓰지 않는다)
 *           ov (void*) - 비동기 입출력 정보(OVERLAPPED) (받기만 하고 쓰지 않는다)
 *           cr (void*) - 끝나면 부를 함수 (받기만 하고 쓰지 않는다)
 *  출력   : recvd (DWORD*) - 받은 바이트 수(0)
 *  반환   : int - 항상 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WSARecvFrom()
 *  등록된 표 : gs_vWin32Exports
 */
static int WIN32_ABI w32_WSARecvFrom(int s, void* bufs, DWORD cnt, DWORD* recvd, DWORD* fl, void* from, int* flen, void* ov, void* cr)
{ (void)bufs;(void)cnt;(void)fl;(void)ov;(void)cr; (void)s;(void)from;(void)flen; if (recvd) *recvd = 0; return -1; }
/**
 *  상대를 정해 보내기(확장). 지금은 지원하지 않는다
 *
 *  입력   : s (int) - 소켓 번호 (받기만 하고 쓰지 않는다)
 *           bufs (void*) - 버퍼 목록 (받기만 하고 쓰지 않는다)
 *           cnt (DWORD) - 버퍼 수 (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           to (const void*) - 상대의 주소 (받기만 하고 쓰지 않는다)
 *           tlen (int) - 주소의 크기 (받기만 하고 쓰지 않는다)
 *           ov (void*) - 비동기 입출력 정보(OVERLAPPED) (받기만 하고 쓰지 않는다)
 *           cr (void*) - 끝나면 부를 함수 (받기만 하고 쓰지 않는다)
 *  출력   : sent (DWORD*) - 보낸 바이트 수(0)
 *  반환   : int - 항상 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WSASendTo()
 *  등록된 표 : gs_vWin32Exports
 */
static int WIN32_ABI w32_WSASendTo(int s, void* bufs, DWORD cnt, DWORD* sent, DWORD fl, const void* to, int tlen, void* ov, void* cr)
{ (void)bufs;(void)cnt;(void)fl;(void)to;(void)tlen;(void)ov;(void)cr;(void)s; if (sent) *sent = 0; return -1; }
/**
 *  select()에 준 소켓 집합에 이 소켓이 있는지 확인
 *
 *  입력   : fd (int) - 소켓 번호
 *           set (void*) - 소켓 집합(첫 칸은 개수)
 *  반환   : int - 있으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WSAFDIsSet()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : Win32_ResolveImportEx()(주소를 넘김)
 */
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
/**
 *  암호 기능 준비. 정해진 핸들을 준다
 *
 *  입력   : c (const void*) - 이름 (받기만 하고 쓰지 않는다)
 *           p (const void*) - 제공자 (받기만 하고 쓰지 않는다)
 *           t (DWORD) - 종류 (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  출력   : h (void*) - 핸들
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CryptAcquireContextW()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_CryptAcquireContextW(void* h, const void* c, const void* p, DWORD t, DWORD fl)
{ (void)c;(void)p;(void)t;(void)fl; if (h) *(QWORD*)h = 0xA501ULL; return 1; }
/**
 *  난수 채우기
 *
 *  기능   : 시계와 간단한 식으로 만든 값이므로 비밀 키를 만드는 데 쓰면 안 된다.
 *  입력   : h (QWORD) - 암호 핸들 (받기만 하고 쓰지 않는다)
 *           len (DWORD) - 길이
 *  출력   : pb (BYTE*) - 난수
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CryptGenRandom()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 곳 : w32_BCryptGenRandom()
 *  호출하는 함수 : GetTickCount()
 */
static W32_BOOL WIN32_ABI w32_CryptGenRandom(QWORD h, DWORD len, BYTE* pb)
{
    (void)h;
    if (!pb) return 0;
    // [비트] 시작값에 시계를 XOR해서 부를 때마다 다른 값에서 시작하게 한다
    gs_w32CryptoSeed ^= (DWORD)GetTickCount();
    for (DWORD i = 0; i < len; i++)
    {
        gs_w32CryptoSeed = gs_w32CryptoSeed * 1664525U + 1013904223U;
        // [비트] 가장 고르게 섞이는 위쪽 8비트만 쓴다
        pb[i] = (BYTE)(gs_w32CryptoSeed >> 24);
    }
    return 1;
}
/**
 *  암호 기능 끝내기. 할 일이 없다
 *
 *  입력   : h (QWORD) - 암호 핸들 (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CryptReleaseContext()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_CryptReleaseContext(QWORD h, DWORD fl) { (void)h;(void)fl; return 1; }
/**
 *  암호 방식 열기. 정해진 핸들을 준다
 *
 *  입력   : algId (const W32_WCHAR*) - 방식 이름 (받기만 하고 쓰지 않는다)
 *           impl (const W32_WCHAR*) - 제공자 (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  출력   : phAlg (QWORD*) - 핸들
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_BCryptOpenAlgorithmProvider()
 *  등록된 표 : gs_vWin32Exports
 */
static DWORD WIN32_ABI w32_BCryptOpenAlgorithmProvider(QWORD* phAlg, const W32_WCHAR* algId, const W32_WCHAR* impl, DWORD fl)
{
    (void)algId; (void)impl; (void)fl;
    if (phAlg) *phAlg = 0xBC01ULL;
    return 0;
}
/**
 *  암호 방식 닫기. 할 일이 없다
 *
 *  입력   : hAlg (QWORD) - 핸들 (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_BCryptCloseAlgorithmProvider()
 *  등록된 표 : gs_vWin32Exports
 */
static DWORD WIN32_ABI w32_BCryptCloseAlgorithmProvider(QWORD hAlg, DWORD fl)
{
    (void)hAlg; (void)fl;
    return 0;
}
/**
 *  난수 채우기(새 방식). w32_CryptGenRandom()과 같다
 *
 *  입력   : hAlg (QWORD) - 핸들 (받기만 하고 쓰지 않는다)
 *           cbBuf (DWORD) - 바이트 수
 *           fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  출력   : pbBuf (BYTE*) - 난수
 *  반환   : DWORD - 성공하면 0, 실패하면 0xC0000001
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_BCryptGenRandom()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : w32_CryptGenRandom()
 */
static DWORD WIN32_ABI w32_BCryptGenRandom(QWORD hAlg, BYTE* pbBuf, DWORD cbBuf, DWORD fl)
{
    (void)hAlg; (void)fl;
    return w32_CryptGenRandom(0, cbBuf, pbBuf) ? 0 : 0xC0000001U;
}
/**
 *  보안 정보 얻기. 흉내만 낸다
 *
 *  입력   : h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *           t (int) - 대상 종류 (받기만 하고 쓰지 않는다)
 *           si (DWORD) - 정보 종류 (받기만 하고 쓰지 않는다)
 *           a (void*) - 주인 (받기만 하고 쓰지 않는다)
 *           b (void*) - 묶음 (받기만 하고 쓰지 않는다)
 *           c (void*) - 접근 목록 (받기만 하고 쓰지 않는다)
 *           d (void*) - 감사 목록 (받기만 하고 쓰지 않는다)
 *           e (void*) - 보안 설명 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetSecurityInfo()
 *  등록된 표 : gs_vWin32Exports
 */
static DWORD WIN32_ABI w32_GetSecurityInfo(W32_HANDLE h, int t, DWORD si, void* a, void* b, void* c, void* d, void* e)
{ (void)h;(void)t;(void)si;(void)a;(void)b;(void)c;(void)d;(void)e; return 0; }
/**
 *  파일 버전 정보의 크기 얻기. 항상 없다고 답한다
 *
 *  입력   : f (const char*) - 파일 경로 (받기만 하고 쓰지 않는다)
 *  출력   : h (DWORD*) - 0
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetFileVersionInfoSizeA()
 *  등록된 표 : gs_vWin32Exports
 */
static DWORD WIN32_ABI w32_GetFileVersionInfoSizeA(const char* f, DWORD* h) { (void)f; if (h) *h = 0; return 0; }
/**
 *  파일 버전 정보 얻기. 항상 실패한다
 *
 *  입력   : f (const W32_WCHAR*) - 파일 경로 (받기만 하고 쓰지 않는다)
 *           h (DWORD) - 예약된 인자 (받기만 하고 쓰지 않는다)
 *           l (DWORD) - 버퍼 크기 (받기만 하고 쓰지 않는다)
 *           d (void*) - 버퍼 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 0 (늘 실패 또는 아니라고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetFileVersionInfoW()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_GetFileVersionInfoW(const W32_WCHAR* f, DWORD h, DWORD l, void* d) { (void)f;(void)h;(void)l;(void)d; return 0; }
/**
 *  파일 버전 정보에서 값 찾기. 항상 실패한다
 *
 *  입력   : b (const void*) - 버전 정보 (받기만 하고 쓰지 않는다)
 *           s (const W32_WCHAR*) - 값 이름 (받기만 하고 쓰지 않는다)
 *           val (void**) - 값의 주소 (받기만 하고 쓰지 않는다)
 *  출력   : len (W32_UINT*) - 값의 크기(0)
 *  반환   : W32_BOOL - 항상 0 (늘 실패 또는 아니라고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_VerQueryValueW()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_VerQueryValueW(const void* b, const W32_WCHAR* s, void** val, W32_UINT* len)
{ (void)b;(void)s;(void)val; if (len) *len = 0; return 0; }
/**
 *  디버그 기호 준비. 항상 실패한다
 *
 *  입력   : h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *           sp (const char*) - 찾을 경로 (받기만 하고 쓰지 않는다)
 *           inv (W32_BOOL) - 모듈까지 읽을지 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 0 (늘 실패 또는 아니라고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SymInitialize()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_SymInitialize(W32_HANDLE h, const char* sp, W32_BOOL inv) { (void)h;(void)sp;(void)inv; return 0; }
/**
 *  디버그 기호 옵션 정하기. 기억하지 않는다
 *
 *  입력   : opt (DWORD) - 옵션 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SymSetOptions()
 *  등록된 표 : gs_vWin32Exports
 */
static DWORD WIN32_ABI w32_SymSetOptions(DWORD opt) { (void)opt; return 0; }
/**
 *  주소의 함수 이름 얻기. 항상 실패한다
 *
 *  입력   : h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *           addr (QWORD) - 주소 (받기만 하고 쓰지 않는다)
 *           sym (void*) - 결과 (받기만 하고 쓰지 않는다)
 *  출력   : disp (QWORD*) - 함수 시작에서의 거리(0)
 *  반환   : W32_BOOL - 항상 0 (늘 실패 또는 아니라고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SymFromAddr()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_SymFromAddr(W32_HANDLE h, QWORD addr, QWORD* disp, void* sym)
{ (void)h;(void)addr;(void)sym; if (disp) *disp = 0; return 0; }
/**
 *  주소의 소스 줄 번호 얻기. 항상 실패한다
 *
 *  입력   : h (W32_HANDLE) - 핸들 (받기만 하고 쓰지 않는다)
 *           addr (QWORD) - 주소 (받기만 하고 쓰지 않는다)
 *           line (void*) - 결과 (받기만 하고 쓰지 않는다)
 *  출력   : disp (DWORD*) - 줄 시작에서의 거리(0)
 *  반환   : W32_BOOL - 항상 0 (늘 실패 또는 아니라고 답한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SymGetLineFromAddr64()
 *  등록된 표 : gs_vWin32Exports
 */
static W32_BOOL WIN32_ABI w32_SymGetLineFromAddr64(W32_HANDLE h, QWORD addr, DWORD* disp, void* line)
{ (void)h;(void)addr;(void)line; if (disp) *disp = 0; return 0; }
/**
 *  공유 목록 얻기. 항상 거절(5)한다
 *
 *  입력   : a (void*) - 서버 (받기만 하고 쓰지 않는다)
 *           b (DWORD) - 정보 수준 (받기만 하고 쓰지 않는다)
 *           d (DWORD) - 바라는 크기 (받기만 하고 쓰지 않는다)
 *           g (DWORD*) - 이어 읽을 위치 (받기만 하고 쓰지 않는다)
 *  출력   : c (void**) - 목록(NULL)
 *           e (DWORD*) - 읽은 수(0)
 *           f (DWORD*) - 전체 수(0)
 *  반환   : DWORD - 항상 5(접근 거부)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_NetShareEnum()
 *  등록된 표 : gs_vWin32Exports
 */
static DWORD WIN32_ABI w32_NetShareEnum(void* a, DWORD b, void** c, DWORD d, DWORD* e, DWORD* f, DWORD* g)
{ (void)a;(void)b;(void)d;(void)g; if (c) *c = NULL; if (e) *e = 0; if (f) *f = 0; return 5; }
/**
 *  네트워크 함수가 준 메모리 돌려주기. 할 일이 없다
 *
 *  입력   : b (void*) - 메모리 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_NetApiBufferFree()
 *  등록된 표 : gs_vWin32Exports
 */
static DWORD WIN32_ABI w32_NetApiBufferFree(void* b) { (void)b; return 0; }
/**
 *  COM 준비. 할 일이 없다
 *
 *  입력   : res (void*) - 예약된 인자 (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : int - 항상 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CoInitializeEx()
 *  등록된 표 : gs_vWin32Exports
 */
static int WIN32_ABI w32_CoInitializeEx(void* res, DWORD fl) { (void)res;(void)fl; return 0; }
/**
 *  COM 끝내기. 할 일이 없다
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CoUninitialize()
 *  등록된 표 : gs_vWin32Exports
 */
static void WIN32_ABI w32_CoUninitialize(void) {}
/**
 *  COM 메모리 돌려주기
 *
 *  입력   : p (void*) - 메모리
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CoTaskMemFree()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : FreeMemory()
 */
static void WIN32_ABI w32_CoTaskMemFree(void* p) { if (p) FreeMemory(p); }
/**
 *  알려진 폴더 얻기. 항상 실패(E_FAIL)한다
 *
 *  입력   : rfid (const void*) - 폴더 번호 (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           tok (W32_HANDLE) - 사용자 (받기만 하고 쓰지 않는다)
 *           riid (const void*) - 바라는 인터페이스의 번호(GUID) (받기만 하고 쓰지 않는다)
 *  출력   : ppv (void**) - 인터페이스 포인터를 받을 곳
 *  반환   : int - 항상 E_FAIL(0x80004005)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SHGetKnownFolderItem()
 *  등록된 표 : gs_vWin32Exports
 */
static int WIN32_ABI w32_SHGetKnownFolderItem(const void* rfid, DWORD fl, W32_HANDLE tok, const void* riid, void** ppv)
{ (void)rfid;(void)fl;(void)tok;(void)riid; if (ppv) *ppv = NULL; return -2147467259; }
/**
 *  파일 열기(UTF-16). 지금은 열지 않고 32를 돌려준다
 *
 *  입력   : hw (W32_HWND) - 창 핸들 (받기만 하고 쓰지 않는다)
 *           op (const W32_WCHAR*) - 할 일 (받기만 하고 쓰지 않는다)
 *           f (const W32_WCHAR*) - 파일 경로 (받기만 하고 쓰지 않는다)
 *           p (const W32_WCHAR*) - 명령줄 인자 (받기만 하고 쓰지 않는다)
 *           d (const W32_WCHAR*) - 시작 폴더 (받기만 하고 쓰지 않는다)
 *           show (int) - 창을 보이는 방법 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HINSTANCE - 항상 32(32 이하는 실패를 뜻한다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteW()
 *  등록된 표 : gs_vWin32Exports
 */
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
    { "JG_DriverControl",          (void*)w32_JG_DriverControl },
    { "JG_DriverCall",             (void*)w32_JG_DriverCall },
    { "JG_GetDisplayInfo",         (void*)w32_JG_GetDisplayInfo },
    { "JG_SetDisplayResolution",   (void*)w32_JG_SetDisplayResolution },
    { "JG_GetDisplayLayout",       (void*)w32_JG_GetDisplayLayout },
    { "JG_SetDisplayLayout",       (void*)w32_JG_SetDisplayLayout },
    { "JG_IdentifyDisplays",       (void*)w32_JG_IdentifyDisplays },
    { "JG_DebugLog",               (void*)w32_JG_DebugLog },
    { "JG_GetVolumes",             (void*)w32_JG_GetVolumes },
    { "JG_GetDisk",                (void*)w32_JG_GetDisk },
    { "JG_DiskGuard",              (void*)w32_JG_DiskGuard },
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
    { "JG_SetUsageSite",           (void*)w32_JG_SetUsageSite },
    { "JG_EnumTasks",              (void*)w32_JG_EnumTasks },
    { "JG_KillTask",               (void*)w32_JG_KillTask },
    { "JG_RunCapture",             (void*)w32_JG_RunCapture },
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

/**
 *  jgrt.dll이 쓰는 함수: 올라와 있는 모듈(0번이 프로그램)과 커널 표의 함수 주소
 *
 *  입력   : index (DWORD) - 번호(0부터)
 *           cap (DWORD) - 결과 버퍼의 크기
 *  출력   : base (void**) - 모듈의 시작 주소
 *           size (DWORD*) - 모듈의 크기
 *           name (char*) - 모듈 이름
 *  반환   : W32_BOOL - 그 번호의 모듈이 있으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JgModule()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_GetCurrentProcess(), k_strncpy()
 */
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
/**
 *  jgrt.dll이 커널 표에서 함수 주소를 찾을 때 쓰는 함수
 *
 *  입력   : name (const char*) - 이름
 *  반환   : void* - 함수 주소. 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JgProc()
 *  등록된 표 : gs_vWin32Exports
 *  호출하는 함수 : Win32_ResolveImport(), Win32_IsMissingImport()
 */
static void* WIN32_ABI w32_JgProc(const char* name)
{
    void* fn = Win32_ResolveImport("jgkernel.dll", name);
    return Win32_IsMissingImport(fn) ? NULL : fn;
}

/**
 *  찾은 주소가 "없는 함수"를 뜻하는지 확인
 *
 *  입력   : fn (const void*) - Win32_ResolveImport()가 준 주소
 *  반환   : BOOL - NULL이거나 빈 함수(w32_StubUnimplemented)이면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetProcAddress() → Win32_IsMissingImport()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetProcAddress() → wow_module_proc() → wow_get_import() → Win32_IsMissingImport()
 *  호출하는 곳 : w32_GetProcAddress(), w32_JgProc(), pe_map_and_bind(), wow_get_import()
 *  호출하는 함수 : w32_StubUnimplemented()(주소를 넘김)
 */
BOOL Win32_IsMissingImport(const void* fn)
{
    return !fn || fn == (void*)w32_StubUnimplemented;
}

/**
 *  DLL 이름과 함수 이름 또는 번호로 커널 함수의 주소 찾기
 *
 *  기능   : 번호로 들어온 것은 ws2_32.dll의 소켓 함수만 안다. 이름이 있으면 Win32_ResolveImport()로 넘긴다.
 *  입력   : szDllName (const char*) - DLL 이름
 *           szFuncName (const char*) - 함수 이름. 번호로 찾을 때는 NULL
 *           ordinal (DWORD) - 함수 번호
 *  반환   : void* - 함수 주소. 없으면 빈 함수의 주소
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_LoadLibraryA() → Win32_LoadExternalDLL() → pe_map_and_bind() → Win32_ResolveImportEx()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] WinExecCmd() → Win32_ExecutePE() → Win32_ExecutePEWithError() → pe_map_and_bind() → Win32_ResolveImportEx()
 *  호출하는 곳 : pe_map_and_bind()
 *  호출하는 함수 : k_stricmp(), w32_accept()(주소를 넘김), w32_bind()(주소를 넘김), w32_closesocket()(주소를 넘김), w32_connect()(주소를 넘김), w32_getpeername()(주소를 넘김), w32_getsockname()(주소를 넘김), w32_getsockopt()(주소를 넘김), w32_htonl()(주소를 넘김), w32_htons()(주소를 넘김) 외 23개
 */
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

/**
 *  함수 이름으로 커널 함수의 주소 찾기
 *
 *  기능   : gs_vWin32Exports[](이 파일) → 창 함수(Win32GUI.c) → DirectX와 소리 함수(Win32DirectX.c) 차례로 표를 훑는다. DLL 이름은 보지
 *           않으므로, 어느 DLL의 이름으로 물어도 함수 이름만 같으면 찾는다.
 *  입력   : szDllName (const char*) - DLL 이름 (받기만 하고 쓰지 않는다)
 *           szFuncName (const char*) - 함수 이름(대소문자를 가린다)
 *  반환   : void* - 함수 주소. 없으면 빈 함수의 주소
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetProcAddress() → Win32_ResolveImport()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetProcAddress() → wow_module_proc() → wow_get_import() → Win32_ResolveImport()
 *  호출하는 곳 : w32_GetProcAddress(), w32_JgProc(), Win32_ResolveImportEx(), wow_get_import()
 *  호출하는 함수 : w32_StubUnimplemented()(주소를 넘김), strcmp(), Win32_ResolveGUIImport(), Win32_ResolveDirectXImport()
 */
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
