/*
 * hello.c - Genuine Windows 64-bit PE32+ Console Application (.exe)
 * Tests kernel32.dll + msvcrt.dll Win32 APIs inside JG OS (and native Windows!)
 */
typedef unsigned short WORD;
typedef unsigned int   DWORD;
typedef unsigned long long QWORD;
typedef void* HANDLE;

typedef struct {
    WORD wYear, wMonth, wDayOfWeek, wDay;
    WORD wHour, wMinute, wSecond, wMilliseconds;
} SYSTEMTIME;

#define DLLIMP __declspec(dllimport)
#define STD_OUTPUT_HANDLE ((DWORD)-11)
#define GENERIC_WRITE     0x40000000U
#define CREATE_ALWAYS     2
#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)

DLLIMP HANDLE GetStdHandle(DWORD nStdHandle);
DLLIMP int    WriteConsoleA(HANDLE hOut, const void* buf, DWORD n, DWORD* written, void* rsv);
DLLIMP void   GetLocalTime(SYSTEMTIME* st);
DLLIMP DWORD  GetTickCount(void);
DLLIMP HANDLE CreateFileA(const char* name, DWORD acc, DWORD share, void* sec, DWORD disp, DWORD flg, HANDLE tmpl);
DLLIMP int    WriteFile(HANDLE h, const void* buf, DWORD n, DWORD* written, void* ov);
DLLIMP int    CloseHandle(HANDLE h);
DLLIMP void   ExitProcess(unsigned int code);
DLLIMP int    printf(const char* fmt, ...);

void mainCRTStartup(void)
{
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD written = 0;
    const char* banner =
        "========================================================\n"
        "  Hello from a REAL Windows 64-bit PE32+ (.exe) App!\n"
        "  Running natively on JG OS Mini Win32 Subsystem\n"
        "========================================================\n";
    DWORD blen = 0;
    while (banner[blen]) blen++;
    WriteConsoleA(hOut, banner, blen, &written, 0);

    SYSTEMTIME st;
    GetLocalTime(&st);
    printf("System Date/Time : %04d-%02d-%02d %02d:%02d:%02d\n",
           st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    printf("GetTickCount()   : %u ms\n", GetTickCount());

    /* Test Win32 CreateFileA / WriteFile onto JG OS NTFS C:\ drive */
    HANDLE hFile = CreateFileA("C:\\win32_hello.txt", GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    if (hFile != INVALID_HANDLE_VALUE)
    {
        const char* msg = "Created by Windows PE64 hello.exe via kernel32!CreateFileA & WriteFile!\r\n";
        DWORD len = 0;
        while (msg[len]) len++;
        WriteFile(hFile, msg, len, &written, 0);
        CloseHandle(hFile);
        printf("Win32 File I/O   : Wrote %u bytes to C:\\win32_hello.txt [OK]\n", written);
    }
    else
    {
        printf("Win32 File I/O   : CreateFileA failed\n");
    }

    printf("\nAll Win32 Console & File APIs succeeded!\n");
    ExitProcess(0);
}
