/*
 * winpad.c - Genuine Windows 64-bit PE32+ Notepad (.exe)
 * Uses user32.dll (ES_MULTILINE EDIT), comdlg32.dll (Open/Save dialogs), kernel32.dll (File I/O)
 */
typedef unsigned short     WORD;
typedef unsigned int       DWORD;
typedef unsigned int       UINT;
typedef unsigned long long WPARAM;
typedef long long          LPARAM;
typedef long long          LRESULT;
typedef void* HANDLE; typedef void* HWND; typedef void* HDC;
typedef void* HINSTANCE; typedef void* HICON; typedef void* HCURSOR;
typedef void* HBRUSH; typedef void* HMENU; typedef void* HGDIOBJ;

#define DLLIMP __declspec(dllimport)
#define RGB_W32(r,g,b) ((DWORD)((r) | ((g) << 8) | ((b) << 16)))
#define WM_CREATE 0x0001
#define WM_DESTROY 0x0002
#define WM_COMMAND 0x0111
#define WS_OVERLAPPEDWINDOW 0x00CF0000U
#define WS_CHILD 0x40000000U
#define WS_VISIBLE 0x10000000U
#define ES_MULTILINE 0x0004U
#define CW_USEDEFAULT ((int)0x80000000)
#define GENERIC_READ  0x80000000U
#define GENERIC_WRITE 0x40000000U
#define CREATE_ALWAYS 2
#define OPEN_EXISTING 3
#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)

typedef struct { int left, top, right, bottom; } RECT;
typedef struct { int x, y; } POINT;
typedef struct { HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt; } MSG;
typedef LRESULT (*WNDPROC)(HWND, UINT, WPARAM, LPARAM);
typedef struct {
    UINT style; WNDPROC lpfnWndProc; int cbClsExtra; int cbWndExtra;
    HINSTANCE hInstance; HICON hIcon; HCURSOR hCursor; HBRUSH hbrBackground;
    const char* lpszMenuName; const char* lpszClassName;
} WNDCLASSA;
typedef struct {
    DWORD lStructSize; HWND hwndOwner; HINSTANCE hInstance;
    const char* lpstrFilter; char* lpstrCustomFilter; DWORD nMaxCustFilter; DWORD nFilterIndex;
    char* lpstrFile; DWORD nMaxFile; char* lpstrFileTitle; DWORD nMaxFileTitle;
    const char* lpstrInitialDir; const char* lpstrTitle; DWORD Flags;
    WORD nFileOffset; WORD nFileExtension; const char* lpstrDefExt;
    LPARAM lCustData; void* lpfnHook; const char* lpTemplateName;
} OPENFILENAMEA;

DLLIMP WORD    RegisterClassA(const WNDCLASSA* wc);
DLLIMP HWND    CreateWindowExA(DWORD ex, const char* cls, const char* name, DWORD style,
                               int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, void* param);
DLLIMP int     ShowWindow(HWND hwnd, int cmd);
DLLIMP int     UpdateWindow(HWND hwnd);
DLLIMP int     GetMessageA(MSG* msg, HWND hwnd, UINT fMin, UINT fMax);
DLLIMP int     TranslateMessage(const MSG* msg);
DLLIMP LRESULT DispatchMessageA(const MSG* msg);
DLLIMP LRESULT DefWindowProcA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
DLLIMP int     SetWindowTextA(HWND hwnd, const char* txt);
DLLIMP int     GetWindowTextA(HWND hwnd, char* buf, int maxLen);
DLLIMP HWND    SetFocus(HWND hwnd);
DLLIMP int     MessageBoxA(HWND hwnd, const char* text, const char* cap, UINT type);
DLLIMP void    PostQuitMessage(int code);
DLLIMP int     wsprintfA(char* out, const char* fmt, ...);
DLLIMP HBRUSH  CreateSolidBrush(DWORD color);
DLLIMP int     GetOpenFileNameA(OPENFILENAMEA* ofn);
DLLIMP int     GetSaveFileNameA(OPENFILENAMEA* ofn);
DLLIMP HANDLE  CreateFileA(const char* name, DWORD acc, DWORD share, void* sec, DWORD disp, DWORD flg, HANDLE tmpl);
DLLIMP int     ReadFile(HANDLE h, void* buf, DWORD n, DWORD* rd, void* ov);
DLLIMP int     WriteFile(HANDLE h, const void* buf, DWORD n, DWORD* wr, void* ov);
DLLIMP int     CloseHandle(HANDLE h);
DLLIMP void    ExitProcess(UINT code);

static HWND g_hEdit = 0;
static HWND g_hStatus = 0;
static char g_curFile[256] = "C:/winpad_note.txt";
static char g_buf[4096];

static void zero_mem(void* p, int n) { unsigned char* b = (unsigned char*)p; while (n--) *b++ = 0; }

static LRESULT PadWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CREATE)
    {
        CreateWindowExA(0, "BUTTON", "New",     WS_CHILD|WS_VISIBLE,  10, 8,  66, 26, hwnd, (HMENU)101, 0, 0);
        CreateWindowExA(0, "BUTTON", "Open...", WS_CHILD|WS_VISIBLE,  84, 8,  78, 26, hwnd, (HMENU)102, 0, 0);
        CreateWindowExA(0, "BUTTON", "Save...", WS_CHILD|WS_VISIBLE, 170, 8,  78, 26, hwnd, (HMENU)103, 0, 0);
        CreateWindowExA(0, "BUTTON", "About",   WS_CHILD|WS_VISIBLE, 256, 8,  72, 26, hwnd, (HMENU)104, 0, 0);

        g_hEdit = CreateWindowExA(0, "EDIT",
            "Welcome to WinPad.exe (Windows 64-bit Notepad)!\n"
            "Type directly here, or click [Open...] / [Save...] to edit files on C:/ NTFS.\n",
            WS_CHILD | WS_VISIBLE | ES_MULTILINE,
            10, 42, 540, 310, hwnd, (HMENU)200, 0, 0);

        g_hStatus = CreateWindowExA(0, "STATIC", "Ready | File: C:/winpad_note.txt",
            WS_CHILD | WS_VISIBLE, 10, 358, 540, 22, hwnd, (HMENU)201, 0, 0);
        SetFocus(g_hEdit);
        return 0;
    }
    else if (msg == WM_COMMAND)
    {
        int id = (int)(wp & 0xFFFF);
        if (id == 101) /* New */
        {
            SetWindowTextA(g_hEdit, "");
            SetWindowTextA(g_hStatus, "Cleared document. Type to edit.");
            SetFocus(g_hEdit);
        }
        else if (id == 102) /* Open... */
        {
            OPENFILENAMEA ofn; zero_mem(&ofn, sizeof(ofn));
            char path[256]; zero_mem(path, sizeof(path));
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = hwnd;
            ofn.lpstrFile = path;
            ofn.nMaxFile = sizeof(path);
            ofn.lpstrTitle = "WinPad - Open File";
            if (GetOpenFileNameA(&ofn))
            {
                HANDLE h = CreateFileA(path, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
                if (h != INVALID_HANDLE_VALUE)
                {
                    DWORD got = 0; zero_mem(g_buf, sizeof(g_buf));
                    ReadFile(h, g_buf, sizeof(g_buf) - 1, &got, 0);
                    CloseHandle(h);
                    g_buf[got] = '\0';
                    SetWindowTextA(g_hEdit, g_buf);
                    int i = 0; while (path[i] && i < 255) { g_curFile[i] = path[i]; i++; } g_curFile[i] = 0;
                    char st[300]; wsprintfA(st, "Opened %s (%d bytes)", g_curFile, (int)got);
                    SetWindowTextA(g_hStatus, st);
                }
            }
            SetFocus(g_hEdit);
        }
        else if (id == 103) /* Save... */
        {
            OPENFILENAMEA ofn; zero_mem(&ofn, sizeof(ofn));
            char path[256]; zero_mem(path, sizeof(path));
            int i = 0; while (g_curFile[i] && i < 255) { path[i] = g_curFile[i]; i++; }
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = hwnd;
            ofn.lpstrFile = path;
            ofn.nMaxFile = sizeof(path);
            ofn.lpstrTitle = "WinPad - Save File";
            if (GetSaveFileNameA(&ofn))
            {
                int len = GetWindowTextA(g_hEdit, g_buf, sizeof(g_buf));
                HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
                if (h != INVALID_HANDLE_VALUE)
                {
                    DWORD wr = 0;
                    WriteFile(h, g_buf, (DWORD)len, &wr, 0);
                    CloseHandle(h);
                    i = 0; while (path[i] && i < 255) { g_curFile[i] = path[i]; i++; } g_curFile[i] = 0;
                    char st[300]; wsprintfA(st, "Saved %s (%d bytes)", g_curFile, (int)wr);
                    SetWindowTextA(g_hStatus, st);
                }
            }
            SetFocus(g_hEdit);
        }
        else if (id == 104) /* About */
        {
            MessageBoxA(hwnd,
                "WinPad.exe - Windows 64-bit Notepad\n"
                "Uses ES_MULTILINE EDIT + comdlg32.dll\n"
                "+ kernel32.dll NTFS File I/O!",
                "About WinPad.exe", 0);
            SetFocus(g_hEdit);
        }
        return 0;
    }
    else if (msg == WM_DESTROY)
    {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    WNDCLASSA wc; zero_mem(&wc, sizeof(wc));
    wc.lpfnWndProc = PadWndProc;
    wc.hbrBackground = CreateSolidBrush(RGB_W32(236, 240, 246));
    wc.lpszClassName = "JGWinPadClass";
    RegisterClassA(&wc);

    HWND hwnd = CreateWindowExA(0, "JGWinPadClass", "WinPad.exe - Windows Notepad (PE64)",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, 566, 412, 0, 0, 0, 0);
    ShowWindow(hwnd, 1);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageA(&msg, 0, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    ExitProcess(0);
}
