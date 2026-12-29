/**
 *  파일 : WIN32/Win32GUI.c
 *
 *  전체 기능 : Windows 프로그램의 창과 그리기 함수(user32, gdi32, comdlg32)를 JG OS의 창 관리자로 구현한다
 *    창 하나는 WIN32_WINDOW(pProc->windows[]), 그 안의 버튼/글자/입력칸/목록은 WIN32_CONTROL(pProc->controls[])이다.
 *    제목이 있는 창만 커널의 창(CreateWindow, Window.c)을 가지며, 버튼 등은 이 파일이 부모 창 위에 직접 그린다.
 *
 *    메시지가 흐르는 길 :
 *      키보드/마우스 → 커널 창의 이벤트 큐 → w32_poll_jg_events() → WM_… 메시지로 바꿈 → GetMessage/PeekMessage
 *      → 프로그램이 DispatchMessage를 부름 → 프로그램의 창 프로시저(WndProc)
 *    그리기가 가는 길 :
 *      TextOut, FillRect, BitBlt 등 → DC(WIN32_DC) → 메모리 비트맵(isMemDC)이면 픽셀 배열에, 창이면 커널 창의 버퍼에 그린다
 *
 *    핸들 번호 : 0x2000~ 창, 0x3000~ DC, 0x4000~ 붓/펜/비트맵, 0x5000~ 늘 있는 GDI 개체(stock), 0x7000~ 메뉴
 *    창의 안쪽(client) 좌표는 왼쪽 테두리 2픽셀과 제목 줄(WINDOW_TITLEBAR_HEIGHT)을 뺀 곳에서 시작한다.
 *    창에 바로 그리는 함수들은 세로로 제목 줄 높이만큼만 내려 그린다.
 *
 *  이 파일을 쓰는 곳 : WIN32/WoW64Com.c, Notify.c, Panel.c, SettingsApp.c, WIN32/Win32DirectX.c, WIN32/WoW64Gui.c, PanelPixel.h, WIN32/PELoader.c, WIN32/Win32API.c
 */
#include "Win32API.h"
#include "../Display.h"
#include "../UserSettings.h"
#include "PELoader.h"
#include "WoW64.h"
#include "../GPU/i915_kbl.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Window.h"
#include "../Graphics.h"
#include "../Font.h"
#include "../Task.h"
#include "../Keyboard.h"
#include "../HangulIME.h"
#include "../FS/vfs.h"
#include "../AUDIO/hda.h"
#include "../AUDIO/ac97.h"
#include "../USB/usb_audio.h"
#include "../Synchronization.h"
#include "../Notify.h"
#include "../../../../WinApps/utf8_euckr.h"

#define H_HWND_BASE     0x2000ULL
#define H_HDC_BASE      0x3000ULL
#define H_GDI_BASE      0x4000ULL
#define H_STOCK_BASE    0x5000ULL

/**
 *  영문 대문자를 소문자로 바꾸기
 *
 *  입력   : c (int) - 글자 하나
 *  반환   : int - 바꾼 글자
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreateWindowExA() → g_stricmp() → g_tolower()
 *  호출하는 곳 : g_stricmp()
 */
static int g_tolower(int c) { return (c >= 'A' && c <= 'Z') ? (c + 32) : c; }
/**
 *  대소문자를 가리지 않고 두 글자를 비교
 *
 *  입력   : a (const char*) - 첫 번째 글자
 *           b (const char*) - 두 번째 글자
 *  반환   : int - 같으면 0, a가 앞이면 음수, 뒤이면 양수
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreateWindowExA() → g_stricmp()
 *  호출하는 곳 : w32_CreateWindowExA()
 *  호출하는 함수 : g_tolower()
 */
static int g_stricmp(const char* a, const char* b)
{
    while (*a && *b)
    {
        int d = g_tolower((unsigned char)*a) - g_tolower((unsigned char)*b);
        if (d) return d;
        a++; b++;
    }
    return g_tolower((unsigned char)*a) - g_tolower((unsigned char)*b);
}

/**
 *  글자를 정해진 크기 안에서 복사(늘 0으로 끝낸다)
 *
 *  입력   : src (const char*) - 원본. NULL이면 빈 글자로 한다
 *           maxLen (int) - 결과 버퍼의 크기
 *  출력   : dst (char*) - 결과
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_RegisterClassA() → g_strncpy()
 *  호출하는 곳 : w32_RegisterClassA(), w32_CreateWindowExA(), w32_SetWindowTextA(), w32_GetWindowTextA(), w32_SendMessageA(), dlg_open_dir(), w32_run_file_dialog(), w32_SetClipboardData(), w32_AppendMenuA()
 */
static void g_strncpy(char* dst, const char* src, int maxLen)
{
    if (!dst || maxLen <= 0) return;
    if (!src) { dst[0] = '\0'; return; }
    int i = 0;
    while (i < maxLen - 1 && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

/**
 *  프로그램의 글자(UTF-8 또는 완성형)를 창 관리자가 그리는 2바이트 완성형 한글로 바꾸기
 *
 *  기능   : The window manager draws two-byte Korean only, apps may pass UTF-8. Same rule as TextOutA:
 *           a valid three-byte sequence is UTF-8, any other byte pair is Korean already.
 *           창 관리자는 완성형 한글만 그릴 수 있다. UTF-8 3바이트로 맞는 것은 바꾸고, 나머지 2바이트 짝은 이미 완성형이라고 본다.
 *           글자가 중간에 잘리지 않는다.
 *  입력   : src (const char*) - 원본(NULL이면 빈 글자)
 *           cap (int) - dst의 크기
 *  출력   : dst (char*) - 결과
 *  반환   : const char* - dst
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreateWindowExA() → w32_to_kr()
 *           또는 32비트 앱 → [gs_vWoW64GuiSigs] h32_DestroyWindow() → Win32_SetFullScreen() → resize_top_window() → w32_to_kr()
 *  호출하는 곳 : Win32_Utf8ToKr(), resize_top_window(), Win32_DrawWindowControls(), w32_CreateWindowExA(), w32_SetWindowTextA(), w32_MessageBoxA(), dlg_text(), w32_run_file_dialog()
 */
static const char* w32_to_kr(const char* src, char* dst, int cap)
{
    int o = 0;
    for (const unsigned char* p = (const unsigned char*)(src ? src : ""); *p; )
    {
        char out[4] = { (char)p[0], (char)p[1] };
        int used = (p[0] < 0x80 || !p[1]) ? 1 : 2, n = used;
        // [비트] UTF-8 3바이트 글자(1110xxxx 10xxxxxx 10xxxxxx)인지 확인한다. 한글은 UTF-8에서 3바이트다
        if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80)
            n = jg_utf8_step_to_euckr((const char*)p, 3, out, sizeof(out), &used);
        if (o + n >= cap) break;
        for (int i = 0; i < n; i++) dst[o++] = out[i];
        p += used;
    }
    dst[o] = '\0';
    return dst;
}

/**
 *  w32_to_kr()을 다른 파일에서 쓰기 위한 함수
 *
 *  입력   : src (const char*) - 원본
 *           cap (int) - 결과 버퍼의 크기
 *  출력   : dst (char*) - 결과
 *  반환   : const char* - dst
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_JG_Notify() → Notify_Post() → Win32_Utf8ToKr()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → Win32_Utf8ToKr()
 *  호출하는 곳 : Notify_Post(), OpenList(), CheckCalendar(), ShowLaunchError(), DrawKoreanText(), KoreanTextWidth(), PxText(), Text() 외 2곳
 *  호출하는 함수 : w32_to_kr()
 */
const char* Win32_Utf8ToKr(const char* src, char* dst, int cap) { return w32_to_kr(src, dst, cap); }

/* CreateWindow always copies WINDOW_TITLEMAXLENGTH bytes, so the buffer must not be shorter */
#define W32_TITLE_BUF 128

/**
 *  창 핸들을 pProc->windows[]의 칸 번호로 바꾸기
 *
 *  입력   : h (W32_HWND) - 창 핸들
 *  반환   : int - 칸 번호. 창 핸들이 아니면 -1
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreateWindowExA() → hwnd_to_idx()
 *           또는 32비트 앱 → [gs_dd] h32_dd_CreateSurface() → has_mode_window() → Win32_GetWindowByHwnd() → hwnd_to_idx()
 *  호출하는 곳 : Win32_GetWindowByHwnd(), w32_DefWindowProcA(), w32_CreateWindowExA(), w32_ShowWindow(), w32_UpdateWindow(), w32_DestroyWindow(), w32_SetWindowTextA(), w32_GetWindowTextA() 외 20곳
 */
static int hwnd_to_idx(W32_HWND h)
{
    QWORD v = (QWORD)h;
    if (v >= H_HWND_BASE && v < H_HWND_BASE + WIN32_MAX_WINDOWS)
        return (int)(v - H_HWND_BASE);
    return -1;
}

/**
 *  칸 번호를 창 핸들로 바꾸기
 *
 *  입력   : idx (int) - 칸 번호
 *  반환   : W32_HWND - 창 핸들
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreateWindowExA() → idx_to_hwnd()
 *  호출하는 곳 : w32_CreateWindowExA(), w32_GetDlgItem(), w32_poll_jg_events()
 */
static W32_HWND idx_to_hwnd(int idx) { return (W32_HWND)(H_HWND_BASE + (QWORD)idx); }

/**
 *  DC 핸들을 pProc->dcs[]의 칸 번호로 바꾸기
 *
 *  입력   : h (W32_HDC) - DC 핸들
 *  반환   : int - 칸 번호. DC 핸들이 아니면 -1
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_ReleaseDC() → hdc_to_idx()
 *  호출하는 곳 : w32_DeleteDC(), w32_SelectObject(), w32_BitBlt(), w32_StretchBlt(), w32_PatBlt(), w32_SetTextColor(), w32_SetBkColor(), w32_SetBkMode() 외 12곳
 */
static int hdc_to_idx(W32_HDC h)
{
    QWORD v = (QWORD)h;
    if (v >= H_HDC_BASE && v < H_HDC_BASE + WIN32_MAX_DCS)
        return (int)(v - H_HDC_BASE);
    return -1;
}

/**
 *  커널의 키 값을 Windows 가상 키 번호(VK_…)로 바꾸기
 *
 *  기능   : 영문은 대문자의 값, Shift와 함께 누른 기호는 그 키의 원래 숫자나 기호 키 번호가 된다. 창 메시지, GetAsyncKeyState,
 *           DirectInput이 모두 이 번호를 쓴다.
 *  입력   : ch (BYTE) - 커널의 키 값
 *  반환   : BYTE - 가상 키 번호
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetMessageA() → w32_poll_jg_events() → jg_key_to_vk()
 *  호출하는 곳 : w32_poll_jg_events()
 */
static BYTE jg_key_to_vk(BYTE ch)
{
    if (ch == KEY_BACKSPACE) return W32_VK_BACK;
    if (ch == KEY_TAB)       return W32_VK_TAB;
    if (ch == KEY_ENTER)     return W32_VK_RETURN;
    if (ch == KEY_ESC)       return W32_VK_ESCAPE;
    if (ch == KEY_CTRL)      return W32_VK_CONTROL;
    if (ch == KEY_LSHIFT || ch == KEY_RSHIFT) return W32_VK_SHIFT;
    if (ch == KEY_LALT)      return W32_VK_MENU;
    if (ch == KEY_LEFT)      return W32_VK_LEFT;
    if (ch == KEY_UP)        return W32_VK_UP;
    if (ch == KEY_RIGHT)     return W32_VK_RIGHT;
    if (ch == KEY_DOWN)      return W32_VK_DOWN;
    if (ch == KEY_DEL)       return W32_VK_DELETE;
    if (ch == '.')           return 0xBE; // VK_OEM_PERIOD (must not collide with VK_DELETE=0x2E)
    if (ch == '%')           return '5';  // must not collide with VK_LEFT=0x25
    if (ch == '&')           return '7';  // must not collide with VK_UP=0x26
    if (ch == '\'')          return 0xDE; // VK_OEM_7 (must not collide with VK_RIGHT=0x27)
    if (ch == '(')           return '9';  // must not collide with VK_DOWN=0x28
    if (ch == '!')           return '1';  // must not collide with VK_PRIOR=0x21
    if (ch == '"')           return 0xDE; // must not collide with VK_NEXT=0x22
    if (ch == '#')           return '3';  // must not collide with VK_END=0x23
    if (ch == '$')           return '4';  // must not collide with VK_HOME=0x24
    if (ch >= KEY_F1 && ch <= KEY_F10) return (BYTE)(W32_VK_F1 + (ch - KEY_F1));
    if (ch == KEY_F11)       return W32_VK_F1 + 10;
    if (ch == KEY_F12)       return W32_VK_F1 + 11;
    if (ch >= 'a' && ch <= 'z') return (BYTE)(ch - 32);
    return ch;
}

/**
 *  창 핸들에서 창의 상태 찾기
 *
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *           hwnd (W32_HWND) - 창 핸들
 *  반환   : WIN32_WINDOW* - 창의 상태. 없는 창이면 NULL
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_JG_SetResizable() → Win32_GetWindowByHwnd()
 *           또는 32비트 앱 → [gs_dd] h32_dd_CreateSurface() → has_mode_window() → Win32_GetWindowByHwnd()
 *  호출하는 곳 : Win32_ResizeWindowClient(), Win32_SetFullScreen(), fs_mouse(), w32_JG_SetResizable(), w32_JG_Notify(), w32_SetCursorPos(), w32_ScreenToClient(), w32_ClientToScreen() 외 13곳
 *  호출하는 함수 : hwnd_to_idx()
 */
WIN32_WINDOW* Win32_GetWindowByHwnd(WIN32_PROCESS* pProc, W32_HWND hwnd)
{
    if (!pProc) return NULL;
    int wi = hwnd_to_idx(hwnd);
    if (wi < 0 || !pProc->windows[wi].used) return NULL;
    return &pProc->windows[wi];
}

/**
 *  제목이 있는 창의 위치와 크기 바꾸기
 *
 *  기능   : 커널 창의 크기를 바꾸면 버퍼가 새로 생기므로 제목을 다시 쓰고 안쪽을 검게 칠한다. 프로그램이 다시 그려야 한다.
 *  입력   : pWin (WIN32_WINDOW*) - 창의 상태
 *           x (int) - 새 X
 *           y (int) - 새 Y
 *           w (int) - 너비
 *           h (int) - 높이
 *  반환   : BOOL - 성공하면 TRUE, 실패하면 FALSE
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_MoveWindow() → resize_top_window()
 *           또는 32비트 앱 → [gs_vWoW64GuiSigs] h32_DestroyWindow() → Win32_SetFullScreen() → resize_top_window()
 *  호출하는 곳 : Win32_ResizeWindowClient(), Win32_SetFullScreen(), w32_MoveWindow()
 *  호출하는 함수 : ResizeWindow(), DrawWindowTitle(), w32_to_kr(), DrawRect(), ShowWindow()
 */
static BOOL resize_top_window(WIN32_WINDOW* pWin, int x, int y, int w, int h)
{
    if (!ResizeWindow(pWin->jgWinId, x, y, w, h))
        return FALSE;
    pWin->x = x; pWin->y = y;
    pWin->w = w; pWin->h = h;
    pWin->clientW = w - 4; pWin->clientH = h - WINDOW_TITLEBAR_HEIGHT - 2;
    char title[W32_TITLE_BUF];
    DrawWindowTitle(pWin->jgWinId, w32_to_kr(pWin->title, title, sizeof(title)), TRUE);
    DrawRect(pWin->jgWinId, 2, WINDOW_TITLEBAR_HEIGHT, w - 3, h - 3, RGB(0, 0, 0), TRUE);
    ShowWindow(pWin->jgWinId, TRUE);
    return TRUE;
}

/**
 *  창의 가운데가 있는 모니터의 영역 얻기
 *
 *  입력   : pWin (WIN32_WINDOW*) - 창
 *  출력   : area (RECT*) - 모니터의 영역
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetWindowPos() → Win32_ResizeWindowClient() → window_monitor()
 *  호출하는 곳 : Win32_ResizeWindowClient(), Win32_SetFullScreen()
 *  호출하는 함수 : GetWindowArea(), Display_GetMonitorArea()
 */
static void window_monitor(WIN32_WINDOW* pWin, RECT* area)
{
    RECT r;
    if (!GetWindowArea(pWin->jgWinId, &r)) { GetScreenArea(area); return; }
    Display_GetMonitorArea((r.iX1 + r.iX2) / 2, (r.iY1 + r.iY2) / 2, area);
}

/**
 *  창 안쪽을 정해진 크기로 바꾸고 화면 가운데에 놓기
 *
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *           hwnd (W32_HWND) - 창 핸들
 *           clientW (int) - 안쪽 너비
 *           clientH (int) - 안쪽 높이
 *  반환   : BOOL - 성공하면 TRUE, 실패하면 FALSE
 *  콜스택 : Win32 앱 → [gs_vDDVtbl] dd_SetDisplayMode() → Win32_ResizeWindowClient()
 *           또는 32비트 앱 → [gs_vWoW64GuiSigs] h32_DestroyWindow() → Win32_SetFullScreen() → Win32_ResizeWindowClient()
 *  호출하는 곳 : Win32_SetFullScreen(), w32_SetWindowPos(), dd_SetDisplayMode()
 *  호출하는 함수 : Win32_GetWindowByHwnd(), window_monitor(), GetRectangleWidth(), GetRectangleHeight(), resize_top_window()
 */
BOOL Win32_ResizeWindowClient(WIN32_PROCESS* pProc, W32_HWND hwnd, int clientW, int clientH)
{
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    if (!pWin || pWin->isChild || pWin->jgWinId == WINDOW_INVALIDID) return FALSE;
    int newW = clientW + 4;
    int newH = clientH + WINDOW_TITLEBAR_HEIGHT + 2;
    RECT stScreen;
    window_monitor(pWin, &stScreen);
    int sw = GetRectangleWidth(&stScreen);
    int sh = GetRectangleHeight(&stScreen);
    int nx = (sw - newW) / 2;
    int ny = (sh - newH) / 2;
    if (nx < 8) nx = 8;
    if (ny < 8) ny = 8;
    return resize_top_window(pWin, stScreen.iX1 + nx, stScreen.iY1 + ny, newW, newH);
}

/**
 *  게임의 "전체 화면"을 창 안에서 흉내 내기 시작하거나 끝내기
 *
 *  기능   : The window becomes the screen of a program that changed the display mode: the program sees
 *           w x h pixels, the window shows them enlarged by a whole number.
 *           화면 해상도를 실제로 바꾸지 않고, 화면에 들어가는 가장 큰 정수 배율로 창을 키운다. 프로그램은 w x h 화면을 쓴다고 생각하며,
 *           마우스 좌표와 화면 크기를 물으면 그에 맞춰 답한다(fs_mouse, GetClientRect 등).
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *           hwnd (W32_HWND) - 화면이 될 창. NULL이면 원래 크기로 되돌린다
 *           w (int) - 게임이 바라는 화면 너비
 *           h (int) - 게임이 바라는 화면 높이
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_DestroyWindow() → Win32_SetFullScreen()
 *  호출하는 곳 : has_mode_window(), leave_mode(), h32_DestroyWindow()
 *  호출하는 함수 : Win32_GetWindowByHwnd(), resize_top_window(), window_monitor(), GetWindowArea(), GetRectangleWidth(), GetRectangleHeight(), Win32_ResizeWindowClient()
 */
void Win32_SetFullScreen(WIN32_PROCESS* pProc, W32_HWND hwnd, int w, int h)
{
    WIN32_WINDOW* pWin;
    if (!pProc) return;
    if (!hwnd)
    {
        if (!pProc->fsW) return;
        pWin = Win32_GetWindowByHwnd(pProc, pProc->fsHwnd);
        pProc->fsW = 0;
        if (pWin && pWin->jgWinId != WINDOW_INVALIDID)
            resize_top_window(pWin, pProc->fsSaveX, pProc->fsSaveY, pProc->fsSaveW, pProc->fsSaveH);
        pProc->fsHwnd = NULL;
        return;
    }
    pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    if (!pWin || pWin->isChild || pWin->jgWinId == WINDOW_INVALIDID) return;
    RECT stScreen;
    window_monitor(pWin, &stScreen);
    int scale = (GetRectangleWidth(&stScreen) - 4) / w;
    int scaleY = (GetRectangleHeight(&stScreen) - WINDOW_TITLEBAR_HEIGHT - 2) / h;
    if (scaleY < scale) scale = scaleY;
    if (scale < 1) scale = 1;
    if (!pProc->fsW)
    {
        // 끌어 옮긴 창도 제자리로 되돌리도록 지금 위치를 묻는다
        RECT stNow;
        BOOL known = GetWindowArea(pWin->jgWinId, &stNow);
        pProc->fsSaveX = known ? stNow.iX1 : pWin->x; pProc->fsSaveY = known ? stNow.iY1 : pWin->y;
        pProc->fsSaveW = pWin->w; pProc->fsSaveH = pWin->h;
    }
    pProc->fsW = 0;
    if (!Win32_ResizeWindowClient(pProc, hwnd, w * scale, h * scale)) return;
    pWin->visible = TRUE;
    pProc->fsHwnd = hwnd;
    pProc->fsH = h;
    pProc->fsScale = scale;
    pProc->fsLastX = pProc->fsLastY = -1;
    pProc->cursorX = w / 2; pProc->cursorY = h / 2;
    pProc->fsW = w;
}

/**
 *  게임 화면 안에서의 마우스 위치 구하기
 *
 *  기능   : Position of the mouse on the screen of the program. Outside of the window it stays at the edge.
 *           화면의 실제 위치에서 창의 위치를 빼고 배율로 나눈다. 창 밖이면 가장자리 값이 된다. 창이 맨 앞이 아니면 마지막 값을 준다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *  출력   : px (int*) - X (0 ~ 화면 너비 - 1)
 *           py (int*) - Y (0 ~ 화면 높이 - 1)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetCursorPos() → fs_mouse()
 *  호출하는 곳 : w32_poll_jg_events(), w32_GetCursorPos()
 *  호출하는 함수 : Win32_GetWindowByHwnd(), GetTopWindowID(), GetWindowArea(), GetCursorPosition()
 */
static void fs_mouse(WIN32_PROCESS* pProc, int* px, int* py)
{
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, pProc->fsHwnd);
    RECT a;
    int x = 0, y = 0;
    if (!pWin || pWin->jgWinId == WINDOW_INVALIDID || GetTopWindowID() != pWin->jgWinId ||
        !GetWindowArea(pWin->jgWinId, &a))
    {
        *px = pProc->cursorX; *py = pProc->cursorY;
        return;
    }
    GetCursorPosition(&x, &y);
    x = (x < a.iX1 + 2) ? 0 : (x - a.iX1 - 2) / pProc->fsScale;
    y = (y < a.iY1 + WINDOW_TITLEBAR_HEIGHT) ? 0 : (y - a.iY1 - WINDOW_TITLEBAR_HEIGHT) / pProc->fsScale;
    if (x >= pProc->fsW) x = pProc->fsW - 1;
    if (y >= pProc->fsH) y = pProc->fsH - 1;
    pProc->cursorX = *px = x;
    pProc->cursorY = *py = y;
}

// ============================================================================
// Unified Pixel / Primitive Rendering onto either Window DC or Memory Bitmap DC
// ============================================================================
/**
 *  DC에 픽셀 하나 찍기
 *
 *  기능   : 메모리 비트맵이면 픽셀 배열에, 창이면 커널 창에 찍는다. 범위 밖이면 찍지 않는다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *           dc (WIN32_DC*) - 그리기 대상(DC)의 상태
 *           x (int) - X 좌표
 *           y (int) - Y 좌표
 *           col (COLOR) - 커널 색(COLOR)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_StretchBlt() → dc_put_pixel()
 *  호출하는 곳 : dc_draw_line(), dc_draw_text(), w32_StretchBlt(), w32_Ellipse(), w32_SetPixel(), w32_StretchDIBits()
 *  호출하는 함수 : DrawPixel()
 */
static void dc_put_pixel(WIN32_PROCESS* pProc, WIN32_DC* dc, int x, int y, COLOR col)
{
    if (dc->isMemDC)
    {
        if (dc->bitmapIdx < 0 || dc->bitmapIdx >= WIN32_MAX_BITMAPS) return;
        WIN32_BITMAP* bm = &pProc->bitmaps[dc->bitmapIdx];
        if (!bm->used || !bm->pixels) return;
        if (x >= 0 && x < bm->w && y >= 0 && y < bm->h)
            bm->pixels[y * bm->w + x] = col;
    }
    else
    {
        if (dc->winIdx < 0) return;
        WIN32_WINDOW* pWin = &pProc->windows[dc->winIdx];
        if (!pWin->used || pWin->jgWinId == WINDOW_INVALIDID) return;
        DrawPixel(pWin->jgWinId, x, WINDOW_TITLEBAR_HEIGHT + y, col);
    }
}

/**
 *  DC에서 픽셀 하나 읽기
 *
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *           dc (WIN32_DC*) - 그리기 대상(DC)의 상태
 *           x (int) - X 좌표
 *           y (int) - Y 좌표
 *  반환   : COLOR - 색. 창 DC이거나 범위 밖이면 0(검정)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetPixel() → dc_get_pixel()
 *  호출하는 곳 : dc_draw_text(), w32_GetPixel()
 */
static COLOR dc_get_pixel(WIN32_PROCESS* pProc, WIN32_DC* dc, int x, int y)
{
    if (dc->isMemDC)
    {
        if (dc->bitmapIdx < 0 || dc->bitmapIdx >= WIN32_MAX_BITMAPS) return 0;
        WIN32_BITMAP* bm = &pProc->bitmaps[dc->bitmapIdx];
        if (!bm->used || !bm->pixels) return 0;
        if (x >= 0 && x < bm->w && y >= 0 && y < bm->h)
            return bm->pixels[y * bm->w + x];
    }
    return 0;
}

/**
 *  DC에 채운 사각형 그리기
 *
 *  기능   : 메모리 비트맵이면 범위를 자른 뒤 인텔 내장 그래픽의 채우기를 먼저 써 보고, 안 되면 CPU로 채운다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *           dc (WIN32_DC*) - 그리기 대상(DC)의 상태
 *           x1 (int) - 왼쪽
 *           y1 (int) - 위
 *           x2 (int) - 오른쪽(포함)
 *           y2 (int) - 아래(포함)
 *           col (COLOR) - 커널 색(COLOR)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_FillRect() → dc_fill_rect()
 *  호출하는 곳 : dc_draw_line(), w32_PatBlt(), w32_Rectangle(), w32_FillRect()
 *  호출하는 함수 : I915_KBL_API_FillRect32(), DrawRect()
 */
static void dc_fill_rect(WIN32_PROCESS* pProc, WIN32_DC* dc, int x1, int y1, int x2, int y2, COLOR col)
{
    if (x2 < x1 || y2 < y1) return;
    if (dc->isMemDC)
    {
        if (dc->bitmapIdx < 0 || dc->bitmapIdx >= WIN32_MAX_BITMAPS) return;
        WIN32_BITMAP* bm = &pProc->bitmaps[dc->bitmapIdx];
        if (!bm->used || !bm->pixels) return;
        if (x1 < 0) x1 = 0;
        if (y1 < 0) y1 = 0;
        if (x2 >= bm->w) x2 = bm->w - 1;
        if (y2 >= bm->h) y2 = bm->h - 1;
        if (x1 > x2 || y1 > y2) return;
        if (I915_KBL_API_FillRect32(bm->pixels, (DWORD)bm->w * 4U,
                                    (WORD)x1, (WORD)y1,
                                    (WORD)(x2 - x1 + 1), (WORD)(y2 - y1 + 1), col))
            return;
        int y, x;
        for (y = y1; y <= y2; y++)
        {
            DWORD* row = bm->pixels + y * bm->w;
            for (x = x1; x <= x2; x++)
                row[x] = col;
        }
    }
    else
    {
        if (dc->winIdx < 0) return;
        WIN32_WINDOW* pWin = &pProc->windows[dc->winIdx];
        if (!pWin->used || pWin->jgWinId == WINDOW_INVALIDID) return;
        int oy = WINDOW_TITLEBAR_HEIGHT;
        DrawRect(pWin->jgWinId, x1, oy + y1, x2, oy + y2, col, TRUE);
    }
}

/**
 *  DC에 직선 그리기(브레젠험 방법)
 *
 *  기능   : 나눗셈 없이 오차를 더해 가며 다음 픽셀을 정한다. 굵으면 점마다 작은 사각형을 찍는다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *           dc (WIN32_DC*) - 그리기 대상(DC)의 상태
 *           x0 (int) - 시작 X
 *           y0 (int) - 시작 Y
 *           x1 (int) - 끝 X
 *           y1 (int) - 끝 Y
 *           col (COLOR) - 커널 색(COLOR)
 *           width (int) - 굵기
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_FrameRect() → dc_draw_line()
 *  호출하는 곳 : w32_Rectangle(), w32_LineTo(), w32_FrameRect(), w32_DrawEdge()
 *  호출하는 함수 : dc_put_pixel(), dc_fill_rect()
 */
static void dc_draw_line(WIN32_PROCESS* pProc, WIN32_DC* dc, int x0, int y0, int x1, int y1, COLOR col, int width)
{
    int dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
    int sx = (x0 < x1) ? 1 : -1;
    int dy = -((y1 > y0) ? (y1 - y0) : (y0 - y1));
    int sy = (y0 < y1) ? 1 : -1;
    int err = dx + dy;
    int r = (width > 1) ? (width / 2) : 0;

    while (1)
    {
        if (r == 0)
            dc_put_pixel(pProc, dc, x0, y0, col);
        else
            dc_fill_rect(pProc, dc, x0 - r, y0 - r, x0 + r, y0 + r, col);

        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

extern const unsigned char g_vucEnglishFontAA[];
extern unsigned short g_vusHangulFont[];

/**
 *  글자의 가장자리 픽셀에서 배경색과 글자색을 섞기
 *
 *  입력   : bg (COLOR) - 배경색
 *           fg (COLOR) - 글자색
 *           a (BYTE) - 글자색의 진하기(0~255)
 *  반환   : COLOR - 섞은 색
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_TextOutA() → dc_draw_text() → w32_blend_aa()
 *  호출하는 곳 : dc_draw_text()
 */
static inline COLOR w32_blend_aa(COLOR bg, COLOR fg, BYTE a)
{
    if (a == 0) return bg;
    if (a == 255) return fg;
    DWORD inv = 255U - (DWORD)a;
    // [비트] 색 성분마다 (글자색 × 진하기 + 배경색 × (255 - 진하기) + 127) / 256. 색은 0x00RRGGBB라서 16, 8, 0비트만큼 밀어 꺼낸다
    DWORD r = ((((fg >> 16) & 0xFFU) * (DWORD)a) + (((bg >> 16) & 0xFFU) * inv) + 127U) >> 8;
    DWORD g = ((((fg >> 8)  & 0xFFU) * (DWORD)a) + (((bg >> 8)  & 0xFFU) * inv) + 127U) >> 8;
    DWORD b = (((fg         & 0xFFU) * (DWORD)a) + ((bg         & 0xFFU) * inv) + 127U) >> 8;
    return (COLOR)((r << 16) | (g << 8) | b);
}

/**
 *  DC에 글자 그리기
 *
 *  기능   : 창 DC에 배경을 칠하며 그리면 커널의 DrawText()에 맡긴다. 메모리 비트맵이면 여기서 직접 그린다. 영문은 가장자리가 부드러운
 *           글꼴(g_vucEnglishFontAA, 픽셀마다 진하기 1바이트), 한글은 16x16 비트 글꼴을 쓴다. UTF-8과 완성형을 모두 받고, 글꼴에 없는
 *           글자는 '?'로 그린다. 창 DC에 투명하게 그리면 한 바이트를 한 글자로 보고 그리므로 한글이 나오지 않는다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *           dc (WIN32_DC*) - 그리기 대상(DC)의 상태
 *           x (int) - X 좌표
 *           y (int) - Y 좌표
 *           str (const char*) - 글자
 *           c (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_TextOutA() → dc_draw_text()
 *  호출하는 곳 : w32_TextOutA()
 *  호출하는 함수 : Win32_ColorRefToJG(), DrawText(), w32_blend_aa(), dc_put_pixel(), dc_get_pixel()
 */
static void dc_draw_text(WIN32_PROCESS* pProc, WIN32_DC* dc, int x, int y, const char* str, int c)
{
    if (!str || c <= 0) return;
    COLOR fg = Win32_ColorRefToJG(dc->textColor);
    COLOR bg = Win32_ColorRefToJG(dc->bkColor);
    BOOL transp = (dc->bkMode == W32_TRANSPARENT);

    if (!dc->isMemDC && !transp)
    {
        if (dc->winIdx < 0) return;
        WIN32_WINDOW* pWin = &pProc->windows[dc->winIdx];
        if (pWin->used && pWin->jgWinId != WINDOW_INVALIDID)
        {
            // DrawText()는 완성형만 안다. UTF-8 한글은 완성형으로 바꾸어 조금씩 나누어 그린다
            char part[260];
            int n = 0, penX = x;
            for (int i = 0; i < c; )
            {
                BYTE ch = (BYTE)str[i];
                // [비트] 첫 바이트가 1110xxxx이고 뒤의 두 바이트가 10xxxxxx이면 UTF-8 3바이트 글자다
                if ((ch & 0xF0u) == 0xE0u && i + 2 < c && ((BYTE)str[i + 1] & 0xC0u) == 0x80u && ((BYTE)str[i + 2] & 0xC0u) == 0x80u)
                {
                    // [비트] 4비트, 6비트, 6비트를 이어 붙여 유니코드 번호를 만들고, 완성형의 앞 바이트와 뒤 바이트로 나눈다
                    WORD k = jg_ucs_to_euckr(((DWORD)(ch & 0x0Fu) << 12) | ((DWORD)((BYTE)str[i + 1] & 0x3Fu) << 6) | (DWORD)((BYTE)str[i + 2] & 0x3Fu));
                    if (k) { part[n++] = (char)(k >> 8); part[n++] = (char)(k & 0xFF); }
                    else { part[n++] = ' '; part[n++] = ' '; }
                    i += 3;
                }
                else
                {
                    part[n++] = str[i++];
                    // 완성형 글자는 두 바이트가 한 묶음이다
                    if (ch >= 0x80 && i < c) part[n++] = str[i++];
                }
                if (n >= 256 || i >= c)
                {
                    DrawText(pWin->jgWinId, penX, WINDOW_TITLEBAR_HEIGHT + y, fg, bg, part, n);
                    // 영문은 한 바이트에 8픽셀, 완성형 한글은 두 바이트에 16픽셀이다
                    penX += n * FONT_ENGLISHWIDTH;
                    n = 0;
                }
            }
        }
        return;
    }

    /* Fast direct-buffer Anti-Aliased path for Memory Bitmap DCs (webbrowser, explorer, wifimgr, devmgr, display) */
    if (dc->isMemDC)
    {
        if (dc->bitmapIdx < 0 || dc->bitmapIdx >= WIN32_MAX_BITMAPS) return;
        WIN32_BITMAP* bm = &pProc->bitmaps[dc->bitmapIdx];
        if (!bm->used || !bm->pixels) return;
        int bw = bm->w, bh = bm->h;
        int penX = x;
        for (int i = 0; i < c; i++)
        {
            unsigned char ch = (unsigned char)str[i];
            int cx = penX;
            if (cx >= bw) break;

            if (ch >= 0x20 && ch <= 0x7E)
            {
                if (cx + FONT_ENGLISHWIDTH > 0)
                {
                    const unsigned char* glyph = &g_vucEnglishFontAA[(int)(ch - 0x20) * 128];
                    for (int row = 0; row < FONT_ENGLISHHEIGHT; row++)
                    {
                        int py = y + row;
                        if (py < 0 || py >= bh) continue;
                        COLOR* dstRow = &bm->pixels[py * bw];
                        const unsigned char* gRow = glyph + row * FONT_ENGLISHWIDTH;
                        for (int col = 0; col < FONT_ENGLISHWIDTH; col++)
                        {
                            int px = cx + col;
                            if (px < 0 || px >= bw) continue;
                            BYTE a = gRow[col];
                            if (a == 255) dstRow[px] = fg;
                            else if (a > 0) dstRow[px] = w32_blend_aa(transp ? dstRow[px] : bg, fg, a);
                            else if (!transp) dstRow[px] = bg;
                        }
                    }
                }
                penX += FONT_ENGLISHWIDTH;
                continue;
            }

            WORD wHangul = 0;
            int advanceBytes = 0;
            // [비트] 첫 바이트의 위 4비트가 1110이고, 뒤의 두 바이트가 10으로 시작하면 UTF-8 3바이트 글자(한글)다
            if ((ch & 0xF0u) == 0xE0u && i + 2 < c &&
                ((BYTE)str[i + 1] & 0xC0u) == 0x80u &&
                ((BYTE)str[i + 2] & 0xC0u) == 0x80u)
            {
                // [비트] 앞 바이트의 아래 4비트, 다음 두 바이트의 아래 6비트씩을 이어 붙여 유니코드 번호를 만든다
                DWORD cpVal = ((DWORD)(ch & 0x0Fu) << 12) |
                              ((DWORD)((BYTE)str[i + 1] & 0x3Fu) << 6) |
                              (DWORD)((BYTE)str[i + 2] & 0x3Fu);
                wHangul = jg_ucs_to_euckr(cpVal);
                advanceBytes = 2;
            }
            else if (ch >= 0x80 && i + 1 < c)
            {
                // [비트] 2바이트 완성형(EUC-KR) : 앞 바이트를 위쪽 8비트에, 뒤 바이트를 아래쪽 8비트에 놓는다
                wHangul = ((WORD)ch << 8) | (BYTE)str[i + 1];
                advanceBytes = 1;
            }

            int hIdx = -1;
            if (wHangul >= 0xB0A1 && wHangul <= 0xC8FE)
                // [비트] 완성형은 한 줄에 94글자다. (앞 바이트 차이 × 94 + 뒤 바이트 차이)에 낱자 51개를 더하면 글꼴에서의 순서가 된다
                hIdx = (int)((((wHangul - 0xB0A1) >> 8) & 0xFF) * 94 + ((wHangul - 0xB0A1) & 0xFF) + 51);
            else if (wHangul >= 0xA4A1 && wHangul <= 0xA4D3)
                hIdx = (int)(wHangul - 0xA4A1);

            if (hIdx >= 0 && hIdx < 2401)
            {
                if (cx + FONT_HANGULWIDTH > 0)
                {
                    const unsigned short* hg = &g_vusHangulFont[hIdx * FONT_HANGULHEIGHT];
                    for (int row = 0; row < FONT_HANGULHEIGHT; row++)
                    {
                        int py = y + row;
                        if (py < 0 || py >= bh) continue;
                        COLOR* dstRow = &bm->pixels[py * bw];
                        WORD bits = hg[row];
                        for (int col = 0; col < FONT_HANGULWIDTH; col++)
                        {
                            int px = cx + col;
                            if (px < 0 || px >= bw) continue;
                            // [비트] 한 줄 16픽셀이 16비트다. 가장 위 비트(0x8000)가 맨 왼쪽 픽셀이다
                            if (bits & (0x8000U >> col)) dstRow[px] = fg;
                            else if (!transp) dstRow[px] = bg;
                        }
                    }
                }
                i += advanceBytes;
                penX += FONT_HANGULWIDTH;
                continue;
            }

            // [비트] 비트 7~4만 쓴다
            if ((ch & 0xF0u) == 0xE0u && i + 2 < c) i += 2;
            // [비트] 비트 7~5만 쓴다
            else if ((ch & 0xE0u) == 0xC0u && i + 1 < c) i += 1;

            if (cx + FONT_ENGLISHWIDTH > 0)
            {
                int baseIdx = (int)'?' * FONT_ENGLISHHEIGHT;
                for (int row = 0; row < FONT_ENGLISHHEIGHT; row++)
                {
                    int py = y + row;
                    if (py < 0 || py >= bh) continue;
                    COLOR* dstRow = &bm->pixels[py * bw];
                    unsigned char bits = g_vucEnglishFont[baseIdx + row];
                    for (int col = 0; col < FONT_ENGLISHWIDTH; col++)
                    {
                        int px = cx + col;
                        if (px < 0 || px >= bw) continue;
                        // [비트] 한 줄 8픽셀이 1바이트다. 가장 위 비트(0x80)가 맨 왼쪽 픽셀이다
                        if (bits & (0x80 >> col)) dstRow[px] = fg;
                        else if (!transp) dstRow[px] = bg;
                    }
                }
            }
            penX += FONT_ENGLISHWIDTH;
        }
        return;
    }

    int i, row, col;
    for (i = 0; i < c; i++)
    {
        unsigned char ch = (unsigned char)str[i];
        int cx = x + i * FONT_ENGLISHWIDTH;
        if (ch >= 0x20 && ch <= 0x7E)
        {
            const unsigned char* glyph = &g_vucEnglishFontAA[(int)(ch - 0x20) * 128];
            for (row = 0; row < FONT_ENGLISHHEIGHT; row++)
            {
                const unsigned char* gRow = glyph + row * FONT_ENGLISHWIDTH;
                for (col = 0; col < FONT_ENGLISHWIDTH; col++)
                {
                    BYTE a = gRow[col];
                    if (a == 255) dc_put_pixel(pProc, dc, cx + col, y + row, fg);
                    else if (a > 0)
                    {
                        COLOR dst = transp ? dc_get_pixel(pProc, dc, cx + col, y + row) : bg;
                        dc_put_pixel(pProc, dc, cx + col, y + row, w32_blend_aa(dst, fg, a));
                    }
                    else if (!transp) dc_put_pixel(pProc, dc, cx + col, y + row, bg);
                }
            }
        }
        else
        {
            int baseIdx = (int)ch * FONT_ENGLISHHEIGHT;
            for (row = 0; row < FONT_ENGLISHHEIGHT; row++)
            {
                unsigned char bits = g_vucEnglishFont[baseIdx + row];
                for (col = 0; col < FONT_ENGLISHWIDTH; col++)
                {
                    // [비트] 한 줄 8픽셀이 1바이트다. 가장 위 비트(0x80)가 맨 왼쪽 픽셀이다
                    if (bits & (0x80 >> col))
                        dc_put_pixel(pProc, dc, cx + col, y + row, fg);
                    else if (!transp)
                        dc_put_pixel(pProc, dc, cx + col, y + row, bg);
                }
            }
        }
    }
}

/**
 *  붓 핸들의 색 얻기
 *
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *           hbr (W32_HBRUSH) - 붓 핸들. 0~31이면 시스템 색 번호 + 1
 *           fallback (DWORD) - 모르는 핸들일 때 쓸 색
 *  반환   : DWORD - 색(0x00BBGGRR)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreateWindowExA() → resolve_brush_color()
 *  호출하는 곳 : w32_CreateWindowExA(), w32_FillRect(), w32_FrameRect()
 */
static DWORD resolve_brush_color(WIN32_PROCESS* pProc, W32_HBRUSH hbr, DWORD fallback)
{
    QWORD v = (QWORD)hbr;
    if (v >= H_GDI_BASE && v < H_GDI_BASE + WIN32_MAX_GDIOBJS)
        return pProc->gdiObjs[(int)(v - H_GDI_BASE)].colorRef;
    if (v == H_STOCK_BASE + W32_WHITE_BRUSH)  return 0x00FFFFFF;
    if (v == H_STOCK_BASE + W32_LTGRAY_BRUSH) return 0x00C0C0C0;
    if (v == H_STOCK_BASE + W32_GRAY_BRUSH)   return 0x00808080;
    if (v == H_STOCK_BASE + W32_DKGRAY_BRUSH) return 0x00404040;
    if (v == H_STOCK_BASE + W32_BLACK_BRUSH)  return 0x00000000;
    return fallback;
}

// ============================================================================
// Child Controls Rendering (BUTTON, STATIC, single/multi-line EDIT, LISTBOX)
// ============================================================================
/**
 *  창 안의 버튼, 글자, 입력칸, 목록을 모두 그리기
 *
 *  기능   : 버튼(1), 글자(2), 입력칸(3), 목록(4)을 차례로 그린다. 여러 줄 입력칸은 창 너비에 맞춰 줄을 나누고 마지막 줄들이 보이게 한다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *           winIdx (int) - pProc->windows[]의 칸 번호
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreateWindowExA() → Win32_DrawWindowControls()
 *  호출하는 곳 : w32_CreateWindowExA(), w32_UpdateWindow(), w32_SetWindowTextA(), w32_EnableWindow(), w32_MoveWindow(), w32_SetFocus(), w32_EndPaint(), w32_SendMessageA(), w32_poll_jg_events()
 *  호출하는 함수 : DrawButton(), w32_to_kr(), Win32_ColorRefToJG(), DrawRect(), DrawText(), strlen(), DrawLine()
 */
void Win32_DrawWindowControls(WIN32_PROCESS* pProc, int winIdx)
{
    char kr[256];
    if (!pProc || winIdx < 0 || winIdx >= WIN32_MAX_WINDOWS) return;
    WIN32_WINDOW* pWin = &pProc->windows[winIdx];
    if (!pWin->used || pWin->isChild || pWin->jgWinId == WINDOW_INVALIDID) return;

    int oy = WINDOW_TITLEBAR_HEIGHT;
    int i;
    for (i = 0; i < WIN32_MAX_CONTROLS; i++)
    {
        WIN32_CONTROL* c = &pProc->controls[i];
        if (!c->used || c->parentIdx != winIdx) continue;

        int x1 = c->x;
        int y1 = oy + c->y;
        int x2 = x1 + c->w - 1;
        int y2 = y1 + c->h - 1;

        if (c->ctrlType == 1) // BUTTON (Modern Fluent style)
        {
            RECT r;
            r.iX1 = x1; r.iY1 = y1; r.iX2 = x2; r.iY2 = y2;
            COLOR bg = c->disabled ? RGB(204, 210, 220) : (c->pressed ? RGB(42, 118, 214) : RGB(236, 242, 250));
            COLOR fg = c->disabled ? RGB(130, 138, 148) : (c->pressed ? RGB(255, 255, 255) : RGB(18, 26, 40));
            DrawButton(pWin->jgWinId, &r, bg, w32_to_kr(c->text, kr, sizeof(kr)), fg);
        }
        else if (c->ctrlType == 2) // STATIC
        {
            COLOR bg = Win32_ColorRefToJG(pWin->bgColor);
            DrawRect(pWin->jgWinId, x1, y1, x2, y2, bg, TRUE);
            DrawText(pWin->jgWinId, x1 + 2, y1 + (c->h - FONT_ENGLISHHEIGHT) / 2,
                     RGB(20, 24, 32), COLOR_TRANSPARENT, kr, (int)strlen(w32_to_kr(c->text, kr, sizeof(kr))));
        }
        else if (c->ctrlType == 3) // EDIT (Single-line or Multi-line!)
        {
            DrawRect(pWin->jgWinId, x1, y1, x2, y2, RGB(255, 255, 255), TRUE);
            DrawRect(pWin->jgWinId, x1, y1, x2, y2,
                     c->focused ? RGB(56, 152, 248) : RGB(148, 163, 184), FALSE);
            if (c->focused)
                DrawLine(pWin->jgWinId, x1 + 1, y2 - 1, x2 - 1, y2 - 1, RGB(56, 152, 248));

            // [비트] W32_ES_MULTILINE 표시가 있는지 확인한다
            if ((c->style & W32_ES_MULTILINE) && c->multiText)
            {
                int maxCols = (c->w - 14) / FONT_ENGLISHWIDTH;
                int maxRows = (c->h - 12) / (FONT_ENGLISHHEIGHT + 2);
                if (maxCols < 4) maxCols = 4;
                if (maxRows < 1) maxRows = 1;

                // Count total lines and render visible window
                const char* src = c->multiText;
                int lineStarts[256];
                int lineLens[256];
                int nLines = 0;
                int idx = 0;
                lineStarts[0] = 0;
                while (src[idx] && nLines < 255)
                {
                    int col = 0;
                    int start = idx;
                    while (src[idx] && src[idx] != '\n' && col < maxCols)
                    {
                        if (src[idx] != '\r') col++;
                        idx++;
                    }
                    lineStarts[nLines] = start;
                    lineLens[nLines] = idx - start;
                    if (src[idx] == '\n') idx++;
                    nLines++;
                }
                if (nLines == 0 || (idx > 0 && src[idx - 1] == '\n'))
                {
                    if (nLines < 255)
                    {
                        lineStarts[nLines] = idx;
                        lineLens[nLines] = 0;
                        nLines++;
                    }
                }
                int startLine = (nLines > maxRows) ? (nLines - maxRows) : 0;
                int r;
                for (r = 0; r < maxRows && (startLine + r) < nLines; r++)
                {
                    char lineBuf[128];
                    int sOff = lineStarts[startLine + r];
                    int lLen = lineLens[startLine + r];
                    int outLen = 0, k;
                    for (k = 0; k < lLen && outLen < 126; k++)
                    {
                        char ch = src[sOff + k];
                        if (ch != '\r') lineBuf[outLen++] = ch;
                    }
                    lineBuf[outLen] = '\0';
                    int ly = y1 + 6 + r * (FONT_ENGLISHHEIGHT + 2);
                    if (outLen > 0)
                        DrawText(pWin->jgWinId, x1 + 6, ly, RGB(15, 18, 24), RGB(255, 255, 255), lineBuf, outLen);
                    // Draw blinking-style caret at end of last line when focused
                    if (c->focused && (startLine + r) == (nLines - 1))
                    {
                        int cx = x1 + 6 + outLen * FONT_ENGLISHWIDTH;
                        if (cx < x2 - 4)
                            DrawRect(pWin->jgWinId, cx, ly, cx + 1, ly + FONT_ENGLISHHEIGHT - 1, RGB(0, 120, 215), TRUE);
                    }
                }
            }
            else
            {
                DrawText(pWin->jgWinId, x1 + 6, y1 + (c->h - FONT_ENGLISHHEIGHT) / 2,
                         RGB(15, 18, 24), RGB(255, 255, 255), c->text, (int)strlen(c->text));
            }
        }
        else if (c->ctrlType == 4) // LISTBOX
        {
            DrawRect(pWin->jgWinId, x1, y1, x2, y2, RGB(255, 255, 255), TRUE);
            DrawRect(pWin->jgWinId, x1, y1, x2, y2, RGB(130, 140, 155), FALSE);
            int rowH = 20;
            int maxRows = (c->h - 4) / rowH;
            int r;
            for (r = 0; r < c->lbCount && r < maxRows; r++)
            {
                int ry1 = y1 + 2 + r * rowH;
                int ry2 = ry1 + rowH - 1;
                BOOL sel = (r == c->lbSelected);
                COLOR bg = sel ? RGB(0, 120, 215) : RGB(255, 255, 255);
                COLOR fg = sel ? RGB(255, 255, 255) : RGB(20, 24, 32);
                DrawRect(pWin->jgWinId, x1 + 2, ry1, x2 - 2, ry2, bg, TRUE);
                int len = (int)strlen(w32_to_kr(c->lbItems[r], kr, sizeof(kr)));
                if (len > (c->w - 8) / FONT_ENGLISHWIDTH) len = (c->w - 8) / FONT_ENGLISHWIDTH;
                DrawText(pWin->jgWinId, x1 + 6, ry1 + 2, fg, bg, kr, len);
            }
        }
    }
}

// ============================================================================
// GDI32.DLL Implementations (Full Offscreen Bitmap / Memory DC + Shapes)
// ============================================================================
/**
 *  늘 있는 GDI 개체(흰 붓, 검은 펜 등)의 핸들 얻기
 *
 *  입력   : i (int) - 개체 번호
 *  반환   : W32_HGDIOBJ - 핸들(0x5000 + 번호)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetStockObject()
 *  등록된 표 : gs_vGuiExports
 */
static W32_HGDIOBJ WIN32_ABI w32_GetStockObject(int i)
{
    // [비트] 아래 8비트만 쓴다
    return (W32_HGDIOBJ)(H_STOCK_BASE + (QWORD)(i & 0xFF));
}

/**
 *  단색 붓 만들기
 *
 *  입력   : color (W32_COLORREF) - 색(0x00BBGGRR)
 *  반환   : W32_HBRUSH - 붓 핸들. 자리가 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreateSolidBrush()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static W32_HBRUSH WIN32_ABI w32_CreateSolidBrush(W32_COLORREF color)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return NULL;
    int i;
    for (i = 0; i < WIN32_MAX_GDIOBJS; i++)
    {
        if (!pProc->gdiObjs[i].used)
        {
            pProc->gdiObjs[i].used = TRUE;
            pProc->gdiObjs[i].objType = 1;
            pProc->gdiObjs[i].colorRef = color;
            return (W32_HBRUSH)(H_GDI_BASE + (QWORD)i);
        }
    }
    return NULL;
}

/**
 *  펜 만들기
 *
 *  입력   : iStyle (int) - 선의 종류. 여기서는 늘 실선이다 (받기만 하고 쓰지 않는다)
 *           cWidth (int) - 굵기
 *           color (W32_COLORREF) - 색(0x00BBGGRR)
 *  반환   : W32_HGDIOBJ - 펜 핸들. 자리가 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreatePen()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static W32_HGDIOBJ WIN32_ABI w32_CreatePen(int iStyle, int cWidth, W32_COLORREF color)
{
    (void)iStyle;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return NULL;
    int i;
    for (i = 0; i < WIN32_MAX_GDIOBJS; i++)
    {
        if (!pProc->gdiObjs[i].used)
        {
            pProc->gdiObjs[i].used = TRUE;
            pProc->gdiObjs[i].objType = 2;
            pProc->gdiObjs[i].colorRef = color;
            pProc->gdiObjs[i].penWidth = (cWidth > 0) ? cWidth : 1;
            return (W32_HGDIOBJ)(H_GDI_BASE + (QWORD)i);
        }
    }
    return NULL;
}

/**
 *  글꼴 만들기
 *
 *  기능   : 글꼴은 하나뿐이라 모든 값을 무시하고 정해진 핸들을 준다.
 *  입력   : h (int) - 높이 (받기만 하고 쓰지 않는다)
 *           w (int) - 너비 (받기만 하고 쓰지 않는다)
 *           esc (int) - 줄의 기울기 (받기만 하고 쓰지 않는다)
 *           ori (int) - 글자의 기울기 (받기만 하고 쓰지 않는다)
 *           wt (int) - 굵기 (받기만 하고 쓰지 않는다)
 *           it (DWORD) - 기울임꼴 (받기만 하고 쓰지 않는다)
 *           ul (DWORD) - 밑줄 (받기만 하고 쓰지 않는다)
 *           so (DWORD) - 가운데 줄 (받기만 하고 쓰지 않는다)
 *           cs (DWORD) - 글자 집합 (받기만 하고 쓰지 않는다)
 *           op (DWORD) - 출력 정밀도 (받기만 하고 쓰지 않는다)
 *           cp (DWORD) - 자르기 정밀도 (받기만 하고 쓰지 않는다)
 *           q (DWORD) - 품질 (받기만 하고 쓰지 않는다)
 *           paf (DWORD) - 글꼴 계열 (받기만 하고 쓰지 않는다)
 *           face (const char*) - 글꼴 이름 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HGDIOBJ - 글꼴 핸들
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreateFontA()
 *  등록된 표 : gs_vGuiExports
 */
static W32_HGDIOBJ WIN32_ABI w32_CreateFontA(int h, int w, int esc, int ori, int wt,
                                             DWORD it, DWORD ul, DWORD so, DWORD cs,
                                             DWORD op, DWORD cp, DWORD q, DWORD paf, const char* face)
{
    (void)h;(void)w;(void)esc;(void)ori;(void)wt;(void)it;(void)ul;(void)so;
    (void)cs;(void)op;(void)cp;(void)q;(void)paf;(void)face;
    return (W32_HGDIOBJ)(H_STOCK_BASE + 16);
}

/**
 *  메모리에 그리는 DC 만들기
 *
 *  기능   : 비트맵은 SelectObject로 붙인다.
 *  입력   : hdc (W32_HDC) - 기준 DC (받기만 하고 쓰지 않는다)
 *  반환   : W32_HDC - DC 핸들. 자리가 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreateCompatibleDC()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), memset()
 */
static W32_HDC WIN32_ABI w32_CreateCompatibleDC(W32_HDC hdc)
{
    (void)hdc;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return NULL;
    int i;
    for (i = 0; i < WIN32_MAX_DCS; i++)
    {
        if (!pProc->dcs[i].used)
        {
            memset(&pProc->dcs[i], 0, sizeof(WIN32_DC));
            pProc->dcs[i].used = TRUE;
            pProc->dcs[i].isMemDC = TRUE;
            pProc->dcs[i].winIdx = -1;
            pProc->dcs[i].bitmapIdx = -1;
            pProc->dcs[i].textColor = 0x00000000;
            pProc->dcs[i].bkColor = 0x00FFFFFF;
            pProc->dcs[i].bkMode = W32_OPAQUE;
            pProc->dcs[i].brushColor = 0x00FFFFFF;
            pProc->dcs[i].penColor = 0x00000000;
            pProc->dcs[i].penWidth = 1;
            return (W32_HDC)(H_HDC_BASE + (QWORD)i);
        }
    }
    return NULL;
}

/**
 *  메모리 DC 없애기
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_DeleteDC()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hdc_to_idx()
 */
static W32_BOOL WIN32_ABI w32_DeleteDC(W32_HDC hdc)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (pProc && dci >= 0) pProc->dcs[dci].used = FALSE;
    return 1;
}

/**
 *  비트맵 만들기(픽셀 하나 32비트, 흰색)
 *
 *  기능   : 4096x2160보다 크면 만들지 않는다.
 *  입력   : hdc (W32_HDC) - 기준 DC (받기만 하고 쓰지 않는다)
 *           cx (int) - 너비
 *           cy (int) - 높이
 *  반환   : W32_HBITMAP - 비트맵 핸들. 실패하면 NULL
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreateCompatibleBitmap()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_CreateDIBSection()
 *  호출하는 함수 : Win32_GetCurrentProcess(), AllocateMemory(), memset()
 */
static W32_HBITMAP WIN32_ABI w32_CreateCompatibleBitmap(W32_HDC hdc, int cx, int cy)
{
    (void)hdc;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || cx <= 0 || cy <= 0 || cx > 8192 || cy > 8192 || cx * cy > 4096 * 2160) return NULL;

    int bi = -1, gi = -1, i;
    for (i = 0; i < WIN32_MAX_BITMAPS; i++) if (!pProc->bitmaps[i].used) { bi = i; break; }
    for (i = 0; i < WIN32_MAX_GDIOBJS; i++) if (!pProc->gdiObjs[i].used) { gi = i; break; }
    if (bi < 0 || gi < 0) return NULL;

    DWORD* px = (DWORD*)AllocateMemory((QWORD)cx * (QWORD)cy * 4ULL);
    if (!px) return NULL;
    memset(px, 0xFF, cx * cy * 4);

    pProc->bitmaps[bi].used = TRUE;
    pProc->bitmaps[bi].w = cx;
    pProc->bitmaps[bi].h = cy;
    pProc->bitmaps[bi].pixels = px;

    pProc->gdiObjs[gi].used = TRUE;
    pProc->gdiObjs[gi].objType = 3;
    pProc->gdiObjs[gi].bitmapIdx = bi;
    return (W32_HBITMAP)(H_GDI_BASE + (QWORD)gi);
}

/**
 *  픽셀에 직접 쓸 수 있는 비트맵 만들기
 *
 *  기능   : 늘 32비트이고 위에서 아래로 놓인다. 바라는 색 수나 방향은 보지 않는다.
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           pbmi (const W32_BITMAPINFO*) - 비트맵 정보(너비, 높이)
 *           usage (W32_UINT) - 색의 종류 (받기만 하고 쓰지 않는다)
 *           hSec (W32_HANDLE) - 파일 매핑 (받기만 하고 쓰지 않는다)
 *           off (DWORD) - 파일 매핑 안의 위치 (받기만 하고 쓰지 않는다)
 *  출력   : ppvBits (void**) - 픽셀 배열의 주소
 *  반환   : W32_HBITMAP - 비트맵 핸들. 실패하면 NULL
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreateDIBSection()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : w32_CreateCompatibleBitmap(), Win32_GetCurrentProcess()
 */
static W32_HBITMAP WIN32_ABI w32_CreateDIBSection(W32_HDC hdc, const W32_BITMAPINFO* pbmi,
                                                  W32_UINT usage, void** ppvBits,
                                                  W32_HANDLE hSec, DWORD off)
{
    (void)usage; (void)hSec; (void)off;
    if (!pbmi) return NULL;
    int w = pbmi->bmiHeader.biWidth;
    int h = pbmi->bmiHeader.biHeight;
    if (h < 0) h = -h;
    W32_HBITMAP hbm = w32_CreateCompatibleBitmap(hdc, w, h);
    if (hbm && ppvBits)
    {
        WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
        int gi = (int)((QWORD)hbm - H_GDI_BASE);
        *ppvBits = pProc->bitmaps[pProc->gdiObjs[gi].bitmapIdx].pixels;
    }
    return hbm;
}

/**
 *  DC에 붓, 펜, 비트맵을 붙이기
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           hObj (W32_HGDIOBJ) - 붙일 개체
 *  반환   : W32_HGDIOBJ - 방금 붙인 개체. 실패하면 NULL (Windows는 이전 개체를 돌려준다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SelectObject()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hdc_to_idx()
 */
static W32_HGDIOBJ WIN32_ABI w32_SelectObject(W32_HDC hdc, W32_HGDIOBJ hObj)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0 || !pProc->dcs[dci].used) return NULL;
    WIN32_DC* dc = &pProc->dcs[dci];

    QWORD v = (QWORD)hObj;
    if (v >= H_STOCK_BASE && v < H_STOCK_BASE + 32)
    {
        int stock = (int)(v - H_STOCK_BASE);
        if (stock == W32_WHITE_BRUSH)      { dc->brushColor = 0x00FFFFFF; dc->hasNullBrush = FALSE; }
        else if (stock == W32_LTGRAY_BRUSH){ dc->brushColor = 0x00C0C0C0; dc->hasNullBrush = FALSE; }
        else if (stock == W32_GRAY_BRUSH)  { dc->brushColor = 0x00808080; dc->hasNullBrush = FALSE; }
        else if (stock == W32_DKGRAY_BRUSH){ dc->brushColor = 0x00404040; dc->hasNullBrush = FALSE; }
        else if (stock == W32_BLACK_BRUSH) { dc->brushColor = 0x00000000; dc->hasNullBrush = FALSE; }
        else if (stock == W32_NULL_BRUSH)  { dc->hasNullBrush = TRUE; }
        else if (stock == W32_WHITE_PEN)   { dc->penColor = 0x00FFFFFF; dc->hasNullPen = FALSE; }
        else if (stock == W32_BLACK_PEN)   { dc->penColor = 0x00000000; dc->hasNullPen = FALSE; }
        return hObj;
    }
    if (v >= H_GDI_BASE && v < H_GDI_BASE + WIN32_MAX_GDIOBJS)
    {
        int gi = (int)(v - H_GDI_BASE);
        if (pProc->gdiObjs[gi].used)
        {
            if (pProc->gdiObjs[gi].objType == 1)
            {
                dc->brushColor = pProc->gdiObjs[gi].colorRef;
                dc->hasNullBrush = FALSE;
            }
            else if (pProc->gdiObjs[gi].objType == 2)
            {
                dc->penColor = pProc->gdiObjs[gi].colorRef;
                dc->penWidth = pProc->gdiObjs[gi].penWidth;
                dc->hasNullPen = FALSE;
            }
            else if (pProc->gdiObjs[gi].objType == 3)
            {
                dc->bitmapIdx = pProc->gdiObjs[gi].bitmapIdx;
            }
        }
    }
    return hObj;
}

/**
 *  붓, 펜, 비트맵 없애기. 비트맵이면 픽셀 메모리도 돌려준다
 *
 *  입력   : hObj (W32_HGDIOBJ) - 핸들
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_DeleteObject()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), FreeMemory()
 */
static W32_BOOL WIN32_ABI w32_DeleteObject(W32_HGDIOBJ hObj)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    QWORD v = (QWORD)hObj;
    if (pProc && v >= H_GDI_BASE && v < H_GDI_BASE + WIN32_MAX_GDIOBJS)
    {
        int gi = (int)(v - H_GDI_BASE);
        if (pProc->gdiObjs[gi].used && pProc->gdiObjs[gi].objType == 3)
        {
            int bi = pProc->gdiObjs[gi].bitmapIdx;
            if (bi >= 0 && bi < WIN32_MAX_BITMAPS && pProc->bitmaps[bi].used)
            {
                if (pProc->bitmaps[bi].pixels) FreeMemory(pProc->bitmaps[bi].pixels);
                pProc->bitmaps[bi].pixels = NULL;
                pProc->bitmaps[bi].used = FALSE;
            }
        }
        pProc->gdiObjs[gi].used = FALSE;
    }
    return 1;
}

static int gs_lastSubBltDci = -1;

/**
 *  비트맵의 일부를 다른 DC로 복사하기
 *
 *  기능   : 메모리 비트맵 → 창, 메모리 비트맵 → 메모리 비트맵, 화면 전체 → 메모리 비트맵(화면 캡처)이 된다. 범위를 벗어난 곳은 잘라 낸다.
 *           창에 일부만 그렸으면 그 부분만 화면에 내보내고, ReleaseDC에서 창 전체를 다시 내보내지 않게 표시해 둔다.
 *  입력   : hdcDst (W32_HDC) - 그릴 곳의 DC 핸들
 *           x (int) - X 좌표
 *           y (int) - Y 좌표
 *           cx (int) - 너비
 *           cy (int) - 높이
 *           hdcSrc (W32_HDC) - 가져올 곳의 DC 핸들
 *           x1 (int) - 원본의 왼쪽
 *           y1 (int) - 원본의 위
 *           rop (DWORD) - 섞는 방법(래스터 연산 코드)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_BitBlt()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_StretchBlt()
 *  호출하는 함수 : Win32_GetCurrentProcess(), hdc_to_idx(), CopyScreenRectangle(), BitBlt(), GetWindowWithWindowLock(), memcpy(), Unlock(), UpdateScreenByWindowArea(), I915_KBL_API_CopyRect32()
 */
static W32_BOOL WIN32_ABI w32_BitBlt(W32_HDC hdcDst, int x, int y, int cx, int cy,
                                     W32_HDC hdcSrc, int x1, int y1, DWORD rop)
{
    (void)rop;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dDst = hdc_to_idx(hdcDst);
    int dSrc = hdc_to_idx(hdcSrc);
    if (!pProc || dDst < 0 || dSrc < 0) return 0;
    WIN32_DC* dst = &pProc->dcs[dDst];
    WIN32_DC* src = &pProc->dcs[dSrc];
    if (!src->used || !dst->used || (!dst->isMemDC && dst->winIdx < 0)) return 0;
    if (!src->isMemDC && src->winIdx < 0)
    {
        // [비트] 비트 30(CAPTUREBLT)은 무시하고, 남은 값이 0x00CC0020(SRCCOPY, 그대로 복사)일 때만 화면을 복사한다
        if ((rop & ~0x40000000U) != 0x00CC0020U || !dst->isMemDC ||
            dst->bitmapIdx < 0 || dst->bitmapIdx >= WIN32_MAX_BITMAPS) return 0;
        WIN32_BITMAP* bm = &pProc->bitmaps[dst->bitmapIdx];
        if (!bm->used || !bm->pixels || x < 0 || y < 0 || cx <= 0 || cy <= 0 ||
            x >= bm->w || y >= bm->h || cx > bm->w - x || cy > bm->h - y) return 0;
        return CopyScreenRectangle(bm->pixels + (QWORD)y * bm->w + x, bm->w, x1, y1, cx, cy);
    }
    if (!src->isMemDC || src->bitmapIdx < 0) return 0;
    WIN32_BITMAP* sbm = &pProc->bitmaps[src->bitmapIdx];
    if (!sbm->used || !sbm->pixels) return 0;

    if (!dst->isMemDC)
    {
        WIN32_WINDOW* pWin = &pProc->windows[dst->winIdx];
        if (!pWin->used || pWin->jgWinId == WINDOW_INVALIDID) return 0;
        if (x1 == 0 && y1 == 0 && cx == sbm->w && cy == sbm->h)
        {
            BitBlt(pWin->jgWinId, x, WINDOW_TITLEBAR_HEIGHT + y, (COLOR*)sbm->pixels, cx, cy);
        }
        else
        {
            WINDOW* pstWindow = GetWindowWithWindowLock(pWin->jgWinId);
            if (pstWindow)
            {
                int winW = pstWindow->stArea.iX2 - pstWindow->stArea.iX1 + 1;
                int winH = pstWindow->stArea.iY2 - pstWindow->stArea.iY1 + 1;
                for (int row = 0; row < cy; row++)
                {
                    int sy = y1 + row;
                    int dy = WINDOW_TITLEBAR_HEIGHT + y + row;
                    if (sy < 0 || sy >= sbm->h || dy < 0 || dy >= winH) continue;
                    int sx = x1, dx = x, w = cx;
                    if (sx < 0) { w += sx; dx -= sx; sx = 0; }
                    if (dx < 0) { w += dx; sx -= dx; dx = 0; }
                    if (sx + w > sbm->w) w = sbm->w - sx;
                    if (dx + w > winW)   w = winW - dx;
                    if (w > 0)
                    {
                        memcpy(pstWindow->pstWindowBuffer + (QWORD)dy * (QWORD)winW + dx,
                               sbm->pixels + (QWORD)sy * (QWORD)sbm->w + sx,
                               (QWORD)w * sizeof(COLOR));
                    }
                }
                Unlock(&pstWindow->stLock);
                RECT dirtyArea;
                dirtyArea.iX1 = x;
                dirtyArea.iY1 = WINDOW_TITLEBAR_HEIGHT + y;
                dirtyArea.iX2 = x + cx - 1;
                dirtyArea.iY2 = WINDOW_TITLEBAR_HEIGHT + y + cy - 1;
                UpdateScreenByWindowArea(pWin->jgWinId, &dirtyArea);
                gs_lastSubBltDci = dDst;
            }
        }
        return 1;
    }
    else if (dst->bitmapIdx >= 0)
    {
        WIN32_BITMAP* dbm = &pProc->bitmaps[dst->bitmapIdx];
        if (!dbm->used || !dbm->pixels) return 0;
        int sx = x1, sy = y1, dx = x, dy = y, w = cx, h = cy;
        if (sx < 0) { w += sx; dx -= sx; sx = 0; }
        if (dx < 0) { w += dx; sx -= dx; dx = 0; }
        if (sy < 0) { h += sy; dy -= sy; sy = 0; }
        if (dy < 0) { h += dy; sy -= dy; dy = 0; }
        if (sx + w > sbm->w) w = sbm->w - sx;
        if (dx + w > dbm->w) w = dbm->w - dx;
        if (sy + h > sbm->h) h = sbm->h - sy;
        if (dy + h > dbm->h) h = dbm->h - dy;
        if (w > 0 && h > 0)
        {
            I915_KBL_API_CopyRect32(dbm->pixels, (DWORD)dbm->w * 4U, (WORD)dx, (WORD)dy,
                                    sbm->pixels, (DWORD)sbm->w * 4U, (WORD)sx, (WORD)sy,
                                    (WORD)w, (WORD)h);
        }
        return 1;
    }
    return 0;
}

/**
 *  비트맵을 늘리거나 줄여 복사하기(가장 가까운 픽셀)
 *
 *  입력   : hdcDst (W32_HDC) - 그릴 곳의 DC 핸들
 *           dx (int) - 그릴 곳의 왼쪽
 *           dy (int) - 그릴 곳의 위
 *           dw (int) - 그릴 너비
 *           dh (int) - 그릴 높이
 *           hdcSrc (W32_HDC) - 가져올 곳의 DC 핸들
 *           sx (int) - 원본의 왼쪽
 *           sy (int) - 원본의 위
 *           sw (int) - 원본의 너비
 *           sh (int) - 원본의 높이
 *           rop (DWORD) - 섞는 방법(래스터 연산 코드)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_StretchBlt()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : w32_BitBlt(), Win32_GetCurrentProcess(), hdc_to_idx(), dc_put_pixel()
 */
static W32_BOOL WIN32_ABI w32_StretchBlt(W32_HDC hdcDst, int dx, int dy, int dw, int dh,
                                         W32_HDC hdcSrc, int sx, int sy, int sw, int sh, DWORD rop)
{
    (void)rop;
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return 0;
    if (dw == sw && dh == sh) return w32_BitBlt(hdcDst, dx, dy, dw, dh, hdcSrc, sx, sy, rop);
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dDst = hdc_to_idx(hdcDst), dSrc = hdc_to_idx(hdcSrc);
    if (!pProc || dDst < 0 || dSrc < 0) return 0;
    WIN32_DC* dst = &pProc->dcs[dDst];
    WIN32_DC* src = &pProc->dcs[dSrc];
    if (!src->isMemDC || src->bitmapIdx < 0) return 0;
    WIN32_BITMAP* sbm = &pProc->bitmaps[src->bitmapIdx];
    int r, c;
    for (r = 0; r < dh; r++)
    {
        int py = sy + (r * sh) / dh;
        if (py < 0 || py >= sbm->h) continue;
        for (c = 0; c < dw; c++)
        {
            int px = sx + (c * sw) / dw;
            if (px < 0 || px >= sbm->w) continue;
            dc_put_pixel(pProc, dst, dx + c, dy + r, sbm->pixels[py * sbm->w + px]);
        }
    }
    return 1;
}

/**
 *  지금 붓의 색으로 사각형 채우기
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           x (int) - X 좌표
 *           y (int) - Y 좌표
 *           w (int) - 너비
 *           h (int) - 높이
 *           rop (DWORD) - 섞는 방법(래스터 연산 코드) (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_PatBlt()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hdc_to_idx(), dc_fill_rect(), Win32_ColorRefToJG()
 */
static W32_BOOL WIN32_ABI w32_PatBlt(W32_HDC hdc, int x, int y, int w, int h, DWORD rop)
{
    (void)rop;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0) return 0;
    dc_fill_rect(pProc, &pProc->dcs[dci], x, y, x + w - 1, y + h - 1,
                 Win32_ColorRefToJG(pProc->dcs[dci].brushColor));
    return 1;
}

/**
 *  DC의 글자색 바꾸기
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           color (W32_COLORREF) - 색(0x00BBGGRR)
 *  반환   : W32_COLORREF - 이전 글자색
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetTextColor()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hdc_to_idx()
 */
static W32_COLORREF WIN32_ABI w32_SetTextColor(W32_HDC hdc, W32_COLORREF color)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0) return 0;
    W32_COLORREF prev = pProc->dcs[dci].textColor;
    pProc->dcs[dci].textColor = color;
    return prev;
}

/**
 *  DC의 글자 배경색 바꾸기
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           color (W32_COLORREF) - 색(0x00BBGGRR)
 *  반환   : W32_COLORREF - 이전 배경색
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetBkColor()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hdc_to_idx()
 */
static W32_COLORREF WIN32_ABI w32_SetBkColor(W32_HDC hdc, W32_COLORREF color)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0) return 0;
    W32_COLORREF prev = pProc->dcs[dci].bkColor;
    pProc->dcs[dci].bkColor = color;
    return prev;
}

/**
 *  글자의 배경을 칠할지 정하기
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           mode (int) - 1 투명, 2 배경색으로 칠함
 *  반환   : int - 이전 값
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetBkMode()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hdc_to_idx()
 */
static int WIN32_ABI w32_SetBkMode(W32_HDC hdc, int mode)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0) return W32_OPAQUE;
    int prev = pProc->dcs[dci].bkMode;
    pProc->dcs[dci].bkMode = mode;
    return prev;
}

/**
 *  글자 그리기
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           x (int) - X 좌표
 *           y (int) - Y 좌표
 *           lpStr (const char*) - 글자
 *           c (int) - 바이트 수
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_TextOutA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_TextOutW(), w32_DrawTextA()
 *  호출하는 함수 : Win32_GetCurrentProcess(), hdc_to_idx(), dc_draw_text()
 */
static W32_BOOL WIN32_ABI w32_TextOutA(W32_HDC hdc, int x, int y, const char* lpStr, int c)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0 || !lpStr || c <= 0) return 0;
    dc_draw_text(pProc, &pProc->dcs[dci], x, y, lpStr, c);
    return 1;
}

/**
 *  글자를 그릴 때의 너비 재기
 *
 *  기능   : 영문은 8픽셀, 한글은 16픽셀로 센다. UTF-8과 완성형을 모두 받는다.
 *  입력   : str (const char*) - 글자
 *           len (int) - 바이트 수
 *  반환   : int - 너비(픽셀)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_DrawTextA() → dc_measure_text_width()
 *  호출하는 곳 : w32_GetTextExtentPoint32A(), w32_DrawTextA()
 */
static int dc_measure_text_width(const char* str, int len)
{
    if (!str || len <= 0) return 0;
    int px = 0;
    for (int i = 0; i < len && str[i]; i++)
    {
        unsigned char ch = (unsigned char)str[i];
        if (ch < 0x80u)
        {
            px += FONT_ENGLISHWIDTH;
        }
        // [비트] 비트 7~4만 쓴다
        else if ((ch & 0xF0u) == 0xE0u && i + 2 < len &&
                 // [비트] 비트 7~6만 쓴다
                 ((BYTE)str[i + 1] & 0xC0u) == 0x80u &&
                 ((BYTE)str[i + 2] & 0xC0u) == 0x80u)
        {
            // [비트] 앞 바이트의 아래 4비트와 다음 두 바이트의 아래 6비트씩을 이어 붙여 유니코드 번호를 만든다
            DWORD cpVal = ((DWORD)(ch & 0x0Fu) << 12) |
                          ((DWORD)((BYTE)str[i + 1] & 0x3Fu) << 6) |
                          (DWORD)((BYTE)str[i + 2] & 0x3Fu);
            px += jg_ucs_to_euckr(cpVal) ? FONT_HANGULWIDTH : FONT_ENGLISHWIDTH;
            i += 2;
        }
        // [비트] 비트 7~5만 쓴다
        else if ((ch & 0xE0u) == 0xC0u && i + 1 < len)
        {
            px += FONT_ENGLISHWIDTH;
            i += 1;
        }
        else if (ch >= 0xA4 && ch <= 0xC8 && i + 1 < len)
        {
            px += FONT_HANGULWIDTH;
            i += 1;
        }
        else
        {
            px += FONT_ENGLISHWIDTH;
        }
    }
    return px;
}

/**
 *  UTF-16 글자 그리기(최대 511글자)
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           x (int) - X 좌표
 *           y (int) - Y 좌표
 *           lpStr (const W32_WCHAR*) - 글자
 *           c (int) - 글자 수. 음수이면 끝까지
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_TextOutW()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_WideToAscii(), w32_TextOutA(), strlen()
 */
static W32_BOOL WIN32_ABI w32_TextOutW(W32_HDC hdc, int x, int y, const W32_WCHAR* lpStr, int c)
{
    if (!lpStr) return 0;
    W32_WCHAR tmpW[512];
    int len = 0;
    if (c < 0) { while (lpStr[len]) len++; } else len = c;
    int n = (len < 511) ? len : 511;
    for (int i = 0; i < n; i++) tmpW[i] = lpStr[i];
    tmpW[n] = 0;
    char buf[1024];
    Win32_WideToAscii(tmpW, buf, sizeof(buf));
    return w32_TextOutA(hdc, x, y, buf, (int)strlen(buf));
}

/**
 *  글자의 너비와 높이 재기
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들 (받기만 하고 쓰지 않는다)
 *           lpStr (const char*) - 글자
 *           c (int) - 바이트 수. 음수이면 끝까지
 *  출력   : psizl (W32_SIZE*) - 너비와 높이
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetTextExtentPoint32A()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : strlen(), dc_measure_text_width()
 */
static W32_BOOL WIN32_ABI w32_GetTextExtentPoint32A(W32_HDC hdc, const char* lpStr, int c, W32_SIZE* psizl)
{
    (void)hdc;
    if (!psizl) return 0;
    int len = (c >= 0) ? c : (lpStr ? (int)strlen(lpStr) : 0);
    psizl->cx = dc_measure_text_width(lpStr, len);
    psizl->cy = FONT_ENGLISHHEIGHT;
    return 1;
}

/**
 *  사각형 그리기. 안은 붓, 테두리는 펜으로 칠한다
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           left (int) - 왼쪽
 *           top (int) - 위
 *           right (int) - 오른쪽(제외)
 *           bottom (int) - 아래(제외)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_Rectangle()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_RoundRect()
 *  호출하는 함수 : Win32_GetCurrentProcess(), hdc_to_idx(), dc_fill_rect(), Win32_ColorRefToJG(), dc_draw_line()
 */
static W32_BOOL WIN32_ABI w32_Rectangle(W32_HDC hdc, int left, int top, int right, int bottom)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0) return 0;
    WIN32_DC* dc = &pProc->dcs[dci];
    if (!dc->hasNullBrush)
        dc_fill_rect(pProc, dc, left, top, right - 1, bottom - 1, Win32_ColorRefToJG(dc->brushColor));
    if (!dc->hasNullPen)
    {
        COLOR pc = Win32_ColorRefToJG(dc->penColor);
        dc_draw_line(pProc, dc, left, top, right - 1, top, pc, 1);
        dc_draw_line(pProc, dc, right - 1, top, right - 1, bottom - 1, pc, 1);
        dc_draw_line(pProc, dc, right - 1, bottom - 1, left, bottom - 1, pc, 1);
        dc_draw_line(pProc, dc, left, bottom - 1, left, top, pc, 1);
    }
    return 1;
}

/**
 *  모서리가 둥근 사각형 그리기. 여기서는 둥글리지 않는다
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           l (int) - 왼쪽
 *           t (int) - 위
 *           r (int) - 오른쪽
 *           b (int) - 아래
 *           rw (int) - 모서리의 너비 (받기만 하고 쓰지 않는다)
 *           rh (int) - 모서리의 높이 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_RoundRect()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : w32_Rectangle()
 */
static W32_BOOL WIN32_ABI w32_RoundRect(W32_HDC hdc, int l, int t, int r, int b, int rw, int rh)
{
    (void)rw; (void)rh;
    return w32_Rectangle(hdc, l, t, r, b);
}

/**
 *  타원 그리기
 *
 *  기능   : 타원의 식 x²·ry² + y²·rx² ≤ rx²·ry²에 맞는 픽셀을 칠하고, 경계에 가까운 픽셀은 펜 색으로 칠한다.
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           left (int) - 왼쪽
 *           top (int) - 위
 *           right (int) - 오른쪽
 *           bottom (int) - 아래
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_Ellipse()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hdc_to_idx(), Win32_ColorRefToJG(), dc_put_pixel()
 */
static W32_BOOL WIN32_ABI w32_Ellipse(W32_HDC hdc, int left, int top, int right, int bottom)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0) return 0;
    WIN32_DC* dc = &pProc->dcs[dci];
    int cx = (left + right) / 2;
    int cy = (top + bottom) / 2;
    int rx = (right - left) / 2;
    int ry = (bottom - top) / 2;
    if (rx < 1) rx = 1;
    if (ry < 1) ry = 1;
    COLOR bc = Win32_ColorRefToJG(dc->brushColor);
    COLOR pc = Win32_ColorRefToJG(dc->penColor);
    int y, x;
    long long rx2 = (long long)rx * rx;
    long long ry2 = (long long)ry * ry;
    long long lim = rx2 * ry2;
    for (y = -ry; y <= ry; y++)
    {
        for (x = -rx; x <= rx; x++)
        {
            long long d = (long long)x * x * ry2 + (long long)y * y * rx2;
            if (d <= lim)
            {
                if (!dc->hasNullBrush)
                    dc_put_pixel(pProc, dc, cx + x, cy + y, bc);
                if (!dc->hasNullPen && d >= (lim * 7) / 10)
                    dc_put_pixel(pProc, dc, cx + x, cy + y, pc);
            }
        }
    }
    return 1;
}

/**
 *  펜의 위치 옮기기
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           x (int) - X 좌표
 *           y (int) - Y 좌표
 *  출력   : lpPrev (W32_POINT*) - 이전 위치(NULL 가능)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_MoveToEx()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_Polyline()
 *  호출하는 함수 : Win32_GetCurrentProcess(), hdc_to_idx()
 */
static W32_BOOL WIN32_ABI w32_MoveToEx(W32_HDC hdc, int x, int y, W32_POINT* lpPrev)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0) return 0;
    if (lpPrev) { lpPrev->x = pProc->dcs[dci].penX; lpPrev->y = pProc->dcs[dci].penY; }
    pProc->dcs[dci].penX = x;
    pProc->dcs[dci].penY = y;
    return 1;
}

/**
 *  지금 펜 위치에서 직선을 긋고 펜을 그 끝으로 옮기기
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           x (int) - X 좌표
 *           y (int) - Y 좌표
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_LineTo()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_Polyline(), w32_Polygon()
 *  호출하는 함수 : Win32_GetCurrentProcess(), hdc_to_idx(), dc_draw_line(), Win32_ColorRefToJG()
 */
static W32_BOOL WIN32_ABI w32_LineTo(W32_HDC hdc, int x, int y)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0) return 0;
    WIN32_DC* dc = &pProc->dcs[dci];
    dc_draw_line(pProc, dc, dc->penX, dc->penY, x, y, Win32_ColorRefToJG(dc->penColor), dc->penWidth);
    dc->penX = x;
    dc->penY = y;
    return 1;
}

/**
 *  점들을 차례로 잇는 선 그리기
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           apt (const W32_POINT*) - 점들의 배열
 *           cpt (int) - 점의 수
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_Polyline()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_Polygon()
 *  호출하는 함수 : w32_MoveToEx(), w32_LineTo()
 */
static W32_BOOL WIN32_ABI w32_Polyline(W32_HDC hdc, const W32_POINT* apt, int cpt)
{
    if (!apt || cpt < 2) return 0;
    w32_MoveToEx(hdc, apt[0].x, apt[0].y, NULL);
    int i;
    for (i = 1; i < cpt; i++) w32_LineTo(hdc, apt[i].x, apt[i].y);
    return 1;
}

/**
 *  다각형의 테두리 그리기. 안은 칠하지 않는다
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           apt (const W32_POINT*) - 점들의 배열
 *           cpt (int) - 점의 수
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_Polygon()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : w32_Polyline(), w32_LineTo()
 */
static W32_BOOL WIN32_ABI w32_Polygon(W32_HDC hdc, const W32_POINT* apt, int cpt)
{
    if (!apt || cpt < 3) return 0;
    w32_Polyline(hdc, apt, cpt);
    w32_LineTo(hdc, apt[0].x, apt[0].y);
    return 1;
}

/**
 *  픽셀 하나 찍기
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           x (int) - X 좌표
 *           y (int) - Y 좌표
 *           color (W32_COLORREF) - 색(0x00BBGGRR)
 *  반환   : W32_COLORREF - color 그대로
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetPixel()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hdc_to_idx(), dc_put_pixel(), Win32_ColorRefToJG()
 */
static W32_COLORREF WIN32_ABI w32_SetPixel(W32_HDC hdc, int x, int y, W32_COLORREF color)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0) return color;
    dc_put_pixel(pProc, &pProc->dcs[dci], x, y, Win32_ColorRefToJG(color));
    return color;
}

/**
 *  픽셀 하나 읽기
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           x (int) - X 좌표
 *           y (int) - Y 좌표
 *  반환   : W32_COLORREF - 색(0x00BBGGRR)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetPixel()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hdc_to_idx(), dc_get_pixel()
 */
static W32_COLORREF WIN32_ABI w32_GetPixel(W32_HDC hdc, int x, int y)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0) return 0;
    COLOR c = dc_get_pixel(pProc, &pProc->dcs[dci], x, y);
    // [비트] 커널 색 0x00RRGGBB를 빨강, 초록, 파랑으로 나눠 Windows 색 0x00BBGGRR로 다시 합친다
    BYTE r = (BYTE)((c >> 16) & 0xFF), g = (BYTE)((c >> 8) & 0xFF), b = (BYTE)(c & 0xFF);
    return (DWORD)r | ((DWORD)g << 8) | ((DWORD)b << 16);
}

// ============================================================================
// USER32.DLL Implementations (Full Controls, Unicode *W, Capture, Keyboard)
// ============================================================================
/**
 *  창 종류(이름과 창 프로시저) 등록하기
 *
 *  입력   : lpWC (const W32_WNDCLASSA*) - 창 종류의 정보(이름, 창 프로시저, 배경 등)
 *  반환   : WORD - 등록 번호. 자리가 없으면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_RegisterClassA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_RegisterClassW(), w32_RegisterClassExA(), w32_RegisterClassExW()
 *  호출하는 함수 : Win32_GetCurrentProcess(), g_strncpy()
 */
static WORD WIN32_ABI w32_RegisterClassA(const W32_WNDCLASSA* lpWC)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !lpWC || !lpWC->lpszClassName) return 0;
    int i;
    for (i = 0; i < WIN32_MAX_CLASSES; i++)
    {
        if (!pProc->classes[i].used)
        {
            pProc->classes[i].used = TRUE;
            g_strncpy(pProc->classes[i].className, lpWC->lpszClassName, 64);
            pProc->classes[i].lpfnWndProc = lpWC->lpfnWndProc;
            pProc->classes[i].hbrBackground = lpWC->hbrBackground;
            return (WORD)(i + 1);
        }
    }
    return 0;
}

/**
 *  창 종류 등록하기(UTF-16 이름)
 *
 *  입력   : lpWC (const W32_WNDCLASSW*) - 창 종류의 정보(이름, 창 프로시저, 배경 등)
 *  반환   : WORD - 등록 번호. 자리가 없으면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_RegisterClassW()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_WideToAscii(), memset(), w32_RegisterClassA()
 */
static WORD WIN32_ABI w32_RegisterClassW(const W32_WNDCLASSW* lpWC)
{
    if (!lpWC || !lpWC->lpszClassName) return 0;
    char cls[64];
    Win32_WideToAscii(lpWC->lpszClassName, cls, sizeof(cls));
    W32_WNDCLASSA a;
    memset(&a, 0, sizeof(a));
    a.style = lpWC->style; a.lpfnWndProc = lpWC->lpfnWndProc;
    a.hInstance = lpWC->hInstance; a.hbrBackground = lpWC->hbrBackground;
    a.lpszClassName = cls;
    return w32_RegisterClassA(&a);
}

/**
 *  창 종류 등록하기(확장)
 *
 *  입력   : lpWC (const W32_WNDCLASSEXA*) - 창 종류의 정보(이름, 창 프로시저, 배경 등)
 *  반환   : WORD - 등록 번호. 자리가 없으면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_RegisterClassExA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : memset(), w32_RegisterClassA()
 */
static WORD WIN32_ABI w32_RegisterClassExA(const W32_WNDCLASSEXA* lpWC)
{
    if (!lpWC) return 0;
    W32_WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.style = lpWC->style; wc.lpfnWndProc = lpWC->lpfnWndProc;
    wc.hInstance = lpWC->hInstance; wc.hbrBackground = lpWC->hbrBackground;
    wc.lpszClassName = lpWC->lpszClassName;
    return w32_RegisterClassA(&wc);
}

/**
 *  창 종류 등록하기(확장, UTF-16 이름)
 *
 *  입력   : lpWC (const W32_WNDCLASSEXW*) - 창 종류의 정보(이름, 창 프로시저, 배경 등)
 *  반환   : WORD - 등록 번호. 자리가 없으면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_RegisterClassExW()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_WideToAscii(), memset(), w32_RegisterClassA()
 */
static WORD WIN32_ABI w32_RegisterClassExW(const W32_WNDCLASSEXW* lpWC)
{
    if (!lpWC || !lpWC->lpszClassName) return 0;
    char cls[64];
    Win32_WideToAscii(lpWC->lpszClassName, cls, sizeof(cls));
    W32_WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.style = lpWC->style; wc.lpfnWndProc = lpWC->lpfnWndProc;
    wc.hInstance = lpWC->hInstance; wc.hbrBackground = lpWC->hbrBackground;
    wc.lpszClassName = cls;
    return w32_RegisterClassA(&wc);
}

static W32_LRESULT WIN32_ABI w32_DefWindowProcA(W32_HWND hwnd, W32_UINT msg,
                                                W32_WPARAM wParam, W32_LPARAM lParam);

/**
 *  프로그램의 창 프로시저 부르기
 *
 *  기능   : 32비트 프로그램이면 64비트에서 32비트로 넘어가는 WoW64_CallWndProc32()를 거친다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *           fn (W32_WNDPROC) - 창 프로시저의 주소
 *           hwnd (W32_HWND) - 창 핸들
 *           msg (W32_UINT) - 창 메시지 번호
 *           wParam (W32_WPARAM) - 메시지의 첫 번째 값
 *           lParam (W32_LPARAM) - 메시지의 두 번째 값
 *  반환   : W32_LRESULT - 창 프로시저가 돌려준 값
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreateWindowExA() → invoke_wndproc()
 *  호출하는 곳 : w32_DefWindowProcA(), w32_CreateWindowExA(), w32_UpdateWindow(), w32_DestroyWindow(), w32_MoveWindow(), w32_SendMessageA(), w32_DispatchMessageA()
 *  호출하는 함수 : w32_DefWindowProcA()(주소를 넘김), WoW64_CallWndProc32()
 */
static W32_LRESULT invoke_wndproc(WIN32_PROCESS* pProc, W32_WNDPROC fn, W32_HWND hwnd,
                                  W32_UINT msg, W32_WPARAM wParam, W32_LPARAM lParam)
{
    if (!fn) return 0;
    if (pProc && pProc->isPE32 && fn != w32_DefWindowProcA)
        return WoW64_CallWndProc32((DWORD)(QWORD)fn, hwnd, msg, wParam, lParam);
    return fn(hwnd, msg, wParam, lParam);
}

/**
 *  컨트롤 하나 없애기
 *
 *  기능   : 여러 줄 입력 칸의 글자 버퍼를 돌려주고, 컨트롤과 창 핸들의 자리를 비운다
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램
 *           wi (int) - 컨트롤의 창 칸 번호. 컨트롤이 아니면 아무 일도 하지 않는다
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_DestroyWindow() → free_window_slot() → Win32_FreeControl()
 *  호출하는 곳 : free_window_slot(), h32_DestroyWindow()
 *  호출하는 함수 : FreeMemory()
 */
void Win32_FreeControl(WIN32_PROCESS* pProc, int wi)
{
    if (!pProc || wi < 0 || wi >= WIN32_MAX_WINDOWS || !pProc->windows[wi].used || !pProc->windows[wi].isChild) return;
    WIN32_CONTROL* c = &pProc->controls[pProc->windows[wi].ctrlIdx];
    if (c->multiText) FreeMemory(c->multiText);
    c->multiText = NULL;
    c->used = FALSE;
    pProc->windows[wi].used = FALSE;
}

/**
 *  창이나 컨트롤의 자리 비우기
 *
 *  기능   : 창이면 커널 창을 지우고 안에 있는 컨트롤도 모두 없앤다. 컨트롤이면 있던 자리를 부모 창의 바탕색으로 지우고
 *           부모에게 다시 그리게 한다
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램
 *           wi (int) - 창 칸 번호
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_DestroyWindow() → free_window_slot()
 *  호출하는 곳 : w32_DefWindowProcA(), w32_CreateWindowExA(), w32_DestroyWindow()
 *  호출하는 함수 : Win32_FreeControl(), DrawRect(), Win32_ColorRefToJG(), UpdateScreenByID(), DeleteWindow()
 */
static void free_window_slot(WIN32_PROCESS* pProc, int wi)
{
    WIN32_WINDOW* pWin = &pProc->windows[wi];
    int i;
    if (pWin->isChild)
    {
        WIN32_CONTROL* c = &pProc->controls[pWin->ctrlIdx];
        int pi = c->parentIdx;
        Win32_FreeControl(pProc, wi);
        if (pi < 0 || pi >= WIN32_MAX_WINDOWS) return;
        WIN32_WINDOW* par = &pProc->windows[pi];
        if (!par->used || par->isChild || par->jgWinId == WINDOW_INVALIDID) return;
        DrawRect(par->jgWinId, c->x, WINDOW_TITLEBAR_HEIGHT + c->y, c->x + c->w - 1, WINDOW_TITLEBAR_HEIGHT + c->y + c->h - 1,
                 Win32_ColorRefToJG(par->bgColor), TRUE);
        UpdateScreenByID(par->jgWinId);
        par->needsPaint = TRUE;
        return;
    }
    if (pWin->jgWinId != WINDOW_INVALIDID) DeleteWindow(pWin->jgWinId);
    pWin->jgWinId = WINDOW_INVALIDID;
    for (i = 0; i < WIN32_MAX_WINDOWS; i++)
        if (pProc->windows[i].used && pProc->windows[i].isChild && pProc->controls[pProc->windows[i].ctrlIdx].parentIdx == wi)
            Win32_FreeControl(pProc, i);
    pWin->used = FALSE;
}

/**
 *  창 메시지의 기본 처리
 *
 *  기능   : WM_CLOSE이면 WM_DESTROY를 보낸 뒤 창과 그 안의 컨트롤을 없앤다. 나머지는 아무 일도 하지 않는다.
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           msg (W32_UINT) - 창 메시지 번호
 *           wParam (W32_WPARAM) - 메시지의 첫 번째 값 (받기만 하고 쓰지 않는다)
 *           lParam (W32_LPARAM) - 메시지의 두 번째 값 (받기만 하고 쓰지 않는다)
 *  반환   : W32_LRESULT - 항상 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_DefWindowProcA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : invoke_wndproc()(주소를 넘김), w32_CreateWindowExA()(주소를 넘김), w32_DispatchMessageA()
 *  호출하는 함수 : Win32_GetCurrentProcess(), hwnd_to_idx(), invoke_wndproc(), free_window_slot()
 */
static W32_LRESULT WIN32_ABI w32_DefWindowProcA(W32_HWND hwnd, W32_UINT msg,
                                                W32_WPARAM wParam, W32_LPARAM lParam)
{
    (void)wParam; (void)lParam;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used) return 0;

    if (msg == W32_WM_CLOSE)
    {
        WIN32_WINDOW* pWin = &pProc->windows[wi];
        if (pWin->wndProc) invoke_wndproc(pProc, pWin->wndProc, hwnd, W32_WM_DESTROY, 0, 0);
        if (pWin->used) free_window_slot(pProc, wi);
        return 0;
    }
    return 0;
}

// Smallest window for PPSSPP: twice the PSP picture (480x272) and the two bars of the program
#define PSP_MIN_W   (960 + 16 + 4)
#define PSP_MIN_H   (544 + 72 + WINDOW_TITLEBAR_HEIGHT + 2)

/**
 *  창이나 컨트롤 만들기
 *
 *  기능   : 종류 이름이 BUTTON, STATIC, EDIT, LISTBOX이고 부모가 있으면 컨트롤을 만든다. 아니면 등록된 종류를 찾아 커널 창을 만들고
 *           WM_CREATE를 보낸다(32비트 프로그램에는 그 전에 WM_NCCREATE도 보내고, 거절하면 창을 없앤다). 크기를 정하지 않으면 520x380으로
 *           화면 가운데에 놓는다. "JG PPSSPP" 창은 너무 작으면 PSP 화면의 두 배가 들어가게 키운다.
 *  입력   : dwExStyle (DWORD) - 확장 창 모양 비트 (받기만 하고 쓰지 않는다)
 *           lpClassName (const char*) - 창 종류의 이름
 *           lpWindowName (const char*) - 제목이나 컨트롤의 글자
 *           dwStyle (DWORD) - 창 모양 비트
 *           x (int) - X 좌표
 *           y (int) - Y 좌표
 *           w (int) - 너비
 *           h (int) - 높이
 *           hParent (W32_HWND) - 부모 창
 *           hMenu (W32_HMENU) - 컨트롤이면 ID, 아니면 메뉴
 *           hInst (W32_HINSTANCE) - 프로그램의 인스턴스 핸들 (받기만 하고 쓰지 않는다)
 *           lpParam (void*) - WM_CREATE에 실어 보낼 값
 *  반환   : W32_HWND - 창 핸들. 실패하면 NULL
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreateWindowExA() → CreateWindow() → (창이 생긴 뒤) invoke_wndproc() → 앱의 창 프로시저(WM_CREATE)
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_CreateWindowExW()
 *  호출하는 함수 : Win32_GetCurrentProcess(), g_stricmp(), hwnd_to_idx(), memset(), g_strncpy(), AllocateMemory(), idx_to_hwnd(), w32_DefWindowProcA()(주소를 넘김), resolve_brush_color(), GetScreenArea() 외 11개
 */
static W32_HWND WIN32_ABI w32_CreateWindowExA(DWORD dwExStyle, const char* lpClassName,
                                              const char* lpWindowName, DWORD dwStyle,
                                              int x, int y, int w, int h,
                                              W32_HWND hParent, W32_HMENU hMenu,
                                              W32_HINSTANCE hInst, void* lpParam)
{
    (void)dwExStyle; (void)hInst;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !lpClassName) return NULL;

    int wi = -1, i;
    for (i = 0; i < WIN32_MAX_WINDOWS; i++) if (!pProc->windows[i].used) { wi = i; break; }
    if (wi < 0) return NULL;

    int ctrlType = 0;
    if (g_stricmp(lpClassName, "BUTTON") == 0)       ctrlType = 1;
    else if (g_stricmp(lpClassName, "STATIC") == 0)  ctrlType = 2;
    else if (g_stricmp(lpClassName, "EDIT") == 0)    ctrlType = 3;
    else if (g_stricmp(lpClassName, "LISTBOX") == 0) ctrlType = 4;

    if (ctrlType != 0 && hParent != NULL)
    {
        int pi = hwnd_to_idx(hParent);
        if (pi < 0 || !pProc->windows[pi].used) return NULL;

        int ci = -1;
        for (i = 0; i < WIN32_MAX_CONTROLS; i++) if (!pProc->controls[i].used) { ci = i; break; }
        if (ci < 0) return NULL;

        WIN32_CONTROL* c = &pProc->controls[ci];
        memset(c, 0, sizeof(WIN32_CONTROL));
        c->used = TRUE;
        c->ctrlType = ctrlType;
        c->ctrlId = (int)(QWORD)hMenu;
        c->style = dwStyle;
        c->x = x; c->y = y; c->w = w; c->h = h;
        c->parentIdx = pi;
        c->lbSelected = -1;
        g_strncpy(c->text, lpWindowName ? lpWindowName : "", sizeof(c->text));

        // [비트] W32_ES_MULTILINE 표시가 있는지 확인한다
        if (ctrlType == 3 && (dwStyle & W32_ES_MULTILINE))
        {
            c->multiText = (char*)AllocateMemory(WIN32_EDIT_MAX_BYTES);
            if (c->multiText)
            {
                memset(c->multiText, 0, WIN32_EDIT_MAX_BYTES);
                if (lpWindowName) g_strncpy(c->multiText, lpWindowName, WIN32_EDIT_MAX_BYTES);
            }
            c->focused = TRUE; // auto-focus primary multiline editor (like Notepad!)
        }

        WIN32_WINDOW* pW = &pProc->windows[wi];
        memset(pW, 0, sizeof(WIN32_WINDOW));
        pW->used = TRUE; pW->isChild = TRUE; pW->ctrlIdx = ci; pW->jgWinId = WINDOW_INVALIDID;
        pProc->windows[pi].needsPaint = TRUE;
        return idx_to_hwnd(wi);
    }

    W32_WNDPROC wndProc = w32_DefWindowProcA;
    DWORD bgCol = 0x00F4F2F0;
    for (i = 0; i < WIN32_MAX_CLASSES; i++)
    {
        if (pProc->classes[i].used && g_stricmp(pProc->classes[i].className, lpClassName) == 0)
        {
            if (pProc->classes[i].lpfnWndProc) wndProc = pProc->classes[i].lpfnWndProc;
            bgCol = resolve_brush_color(pProc, pProc->classes[i].hbrBackground, bgCol);
            break;
        }
    }

    RECT stScreen;
    GetScreenArea(&stScreen);
    int sw = GetRectangleWidth(&stScreen), sh = GetRectangleHeight(&stScreen);
    if (w == W32_CW_USEDEFAULT || w <= 0) w = 520;
    if (h == W32_CW_USEDEFAULT || h <= 0) h = 380;
    if (x == W32_CW_USEDEFAULT) x = (sw - w) / 2;
    if (y == W32_CW_USEDEFAULT) y = (sh - h) / 2;
    if (lpWindowName && strncmp(lpWindowName, "JG PPSSPP", 9) == 0 && w < PSP_MIN_W && h < PSP_MIN_H &&
        sw >= PSP_MIN_W + 40 && sh >= PSP_MIN_H + 60)
    {
        w = PSP_MIN_W; h = PSP_MIN_H;
        x = (sw - w) / 2; y = (sh - h - 32) / 2;
    }
    if (x < 10) x = 10;
    if (y < 10) y = 10;

    WIN32_WINDOW* pWin = &pProc->windows[wi];
    memset(pWin, 0, sizeof(WIN32_WINDOW));
    pWin->used = TRUE; pWin->isChild = FALSE; pWin->wndProc = wndProc;
    pWin->x = x; pWin->y = y; pWin->w = w; pWin->h = h;
    pWin->clientW = w - 4; pWin->clientH = h - WINDOW_TITLEBAR_HEIGHT - 2;
    pWin->bgColor = bgCol;
    pWin->style = dwStyle;
    // [비트] W32_WS_VISIBLE 표시가 있는지 확인한다
    pWin->visible = (dwStyle & W32_WS_VISIBLE) ? TRUE : FALSE;
    pWin->needsPaint = TRUE;
    g_strncpy(pWin->title, lpWindowName ? lpWindowName : "Win32 Application", sizeof(pWin->title));

    char title[W32_TITLE_BUF];
    pWin->jgWinId = CreateWindow(x, y, w, h, WINDOW_FLAGS_DEFAULT, w32_to_kr(pWin->title, title, sizeof(title)));
    if (pWin->jgWinId == WINDOW_INVALIDID) { pWin->used = FALSE; return NULL; }

    DrawRect(pWin->jgWinId, 2, WINDOW_TITLEBAR_HEIGHT, w - 3, h - 3, Win32_ColorRefToJG(pWin->bgColor), TRUE);
    W32_HWND hwnd = idx_to_hwnd(wi);
    pProc->activeHwnd = hwnd;
    if (pWin->wndProc && pProc->isPE32)
    {
        // lpParam is the CREATESTRUCT of the 32-bit program (WoW64Gui.c)
        W32_LRESULT made = invoke_wndproc(pProc, pWin->wndProc, hwnd, 0x81, 0, (W32_LPARAM)lpParam);
        if (made && pWin->used) made = invoke_wndproc(pProc, pWin->wndProc, hwnd, W32_WM_CREATE, 0, (W32_LPARAM)lpParam) != -1;
        if (!pWin->used) return NULL;
        if (!made)
        {
            free_window_slot(pProc, wi);
            return NULL;
        }
        // Windows are created hidden unless WS_VISIBLE is given
        if (!pWin->visible) return hwnd;
    }
    else if (pWin->wndProc) invoke_wndproc(pProc, pWin->wndProc, hwnd, W32_WM_CREATE, 0, 0);
    Win32_DrawWindowControls(pProc, wi);
    ShowWindow(pWin->jgWinId, TRUE);
    return hwnd;
}

/**
 *  창이나 컨트롤 만들기(UTF-16 이름)
 *
 *  입력   : ex (DWORD) - 확장 창 모양 비트
 *           clsW (const W32_WCHAR*) - 창 종류의 이름
 *           nameW (const W32_WCHAR*) - 제목
 *           style (DWORD) - 창 모양 비트
 *           x (int) - X 좌표
 *           y (int) - Y 좌표
 *           w (int) - 너비
 *           h (int) - 높이
 *           par (W32_HWND) - 부모 창
 *           menu (W32_HMENU) - 컨트롤의 ID나 메뉴
 *           inst (W32_HINSTANCE) - 프로그램의 인스턴스 핸들
 *           param (void*) - WM_CREATE에 실어 보낼 값
 *  반환   : W32_HWND - 창 핸들. 실패하면 NULL
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreateWindowExW()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_WideToAscii(), w32_CreateWindowExA()
 */
static W32_HWND WIN32_ABI w32_CreateWindowExW(DWORD ex, const W32_WCHAR* clsW, const W32_WCHAR* nameW,
                                              DWORD style, int x, int y, int w, int h,
                                              W32_HWND par, W32_HMENU menu, W32_HINSTANCE inst, void* param)
{
    char cls[64], name[128];
    Win32_WideToAscii(clsW, cls, sizeof(cls));
    Win32_WideToAscii(nameW, name, sizeof(name));
    return w32_CreateWindowExA(ex, cls, name, style, x, y, w, h, par, menu, inst, param);
}

/**
 *  창 보이기 또는 숨기기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           nCmdShow (int) - 0이면 숨기고, 아니면 보인다
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_ShowWindow()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hwnd_to_idx(), ShowWindow()
 */
static W32_BOOL WIN32_ABI w32_ShowWindow(W32_HWND hwnd, int nCmdShow)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used) return 0;
    WIN32_WINDOW* pWin = &pProc->windows[wi];
    if (!pWin->isChild && pWin->jgWinId != WINDOW_INVALIDID)
    {
        pWin->visible = (nCmdShow != 0);
        pWin->needsPaint = TRUE;
        ShowWindow(pWin->jgWinId, pWin->visible);
    }
    return 1;
}

/**
 *  다시 그릴 것이 있으면 WM_PAINT를 바로 보내기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_UpdateWindow()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hwnd_to_idx(), invoke_wndproc(), Win32_DrawWindowControls(), UpdateScreenByID()
 */
static W32_BOOL WIN32_ABI w32_UpdateWindow(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used) return 0;
    WIN32_WINDOW* pWin = &pProc->windows[wi];
    if (!pWin->isChild && pWin->needsPaint && pWin->wndProc)
    {
        pWin->needsPaint = FALSE;
        invoke_wndproc(pProc, pWin->wndProc, hwnd, W32_WM_PAINT, 0, 0);
        Win32_DrawWindowControls(pProc, wi);
        if (pWin->jgWinId != WINDOW_INVALIDID) UpdateScreenByID(pWin->jgWinId);
    }
    return 1;
}

/**
 *  창 없애기. WM_DESTROY를 보낸 뒤 커널 창과 안에 있는 컨트롤을 없앤다. 컨트롤 하나만 없앨 수도 있다
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_DestroyWindow()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hwnd_to_idx(), invoke_wndproc(), free_window_slot()
 */
static W32_BOOL WIN32_ABI w32_DestroyWindow(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used) return 0;
    WIN32_WINDOW* pWin = &pProc->windows[wi];
    if (pWin->wndProc) invoke_wndproc(pProc, pWin->wndProc, hwnd, W32_WM_DESTROY, 0, 0);
    if (pWin->used) free_window_slot(pProc, wi);
    return 1;
}

/**
 *  창의 제목이나 컨트롤의 글자 바꾸기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           lpText (const char*) - 글자
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetWindowTextA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_SetWindowTextW(), w32_SetDlgItemTextA(), w32_SendMessageA()
 *  호출하는 함수 : Win32_GetCurrentProcess(), hwnd_to_idx(), g_strncpy(), Win32_DrawWindowControls(), UpdateScreenByID(), DrawWindowTitle(), w32_to_kr()
 */
static W32_BOOL WIN32_ABI w32_SetWindowTextA(W32_HWND hwnd, const char* lpText)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used) return 0;
    WIN32_WINDOW* pWin = &pProc->windows[wi];
    if (pWin->isChild)
    {
        WIN32_CONTROL* c = &pProc->controls[pWin->ctrlIdx];
        // [비트] W32_ES_MULTILINE 표시가 있는지 확인한다
        if (c->ctrlType == 3 && (c->style & W32_ES_MULTILINE) && c->multiText)
            g_strncpy(c->multiText, lpText ? lpText : "", WIN32_EDIT_MAX_BYTES);
        else
            g_strncpy(c->text, lpText ? lpText : "", sizeof(c->text));
        if (c->parentIdx >= 0 && c->parentIdx < WIN32_MAX_WINDOWS &&
            pProc->windows[c->parentIdx].used &&
            pProc->windows[c->parentIdx].jgWinId != WINDOW_INVALIDID)
        {
            Win32_DrawWindowControls(pProc, c->parentIdx);
            UpdateScreenByID(pProc->windows[c->parentIdx].jgWinId);
        }
    }
    else
    {
        char title[W32_TITLE_BUF];
        g_strncpy(pWin->title, lpText ? lpText : "", sizeof(pWin->title));
        DrawWindowTitle(pWin->jgWinId, w32_to_kr(pWin->title, title, sizeof(title)), TRUE);
        UpdateScreenByID(pWin->jgWinId);
    }
    return 1;
}

/**
 *  창의 제목이나 컨트롤의 글자 바꾸기(UTF-16)
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           lpText (const W32_WCHAR*) - 글자
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetWindowTextW()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_WideToAscii(), w32_SetWindowTextA()
 */
static W32_BOOL WIN32_ABI w32_SetWindowTextW(W32_HWND hwnd, const W32_WCHAR* lpText)
{
    char buf[256];
    Win32_WideToAscii(lpText, buf, sizeof(buf));
    return w32_SetWindowTextA(hwnd, buf);
}

/**
 *  창의 제목이나 컨트롤의 글자 읽기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           nMax (int) - 버퍼 크기
 *  출력   : lpBuf (char*) - 결과 글자를 받을 버퍼
 *  반환   : int - 읽은 바이트 수
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetWindowTextA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_GetWindowTextW(), w32_GetDlgItemTextA(), w32_SendMessageA()
 *  호출하는 함수 : Win32_GetCurrentProcess(), hwnd_to_idx(), g_strncpy(), strlen()
 */
static int WIN32_ABI w32_GetWindowTextA(W32_HWND hwnd, char* lpBuf, int nMax)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used || !lpBuf || nMax <= 0) return 0;
    WIN32_WINDOW* pWin = &pProc->windows[wi];
    const char* src;
    if (pWin->isChild)
    {
        WIN32_CONTROL* c = &pProc->controls[pWin->ctrlIdx];
        // [비트] W32_ES_MULTILINE 표시가 있는지 확인한다
        src = (c->ctrlType == 3 && (c->style & W32_ES_MULTILINE) && c->multiText) ? c->multiText : c->text;
    }
    else src = pWin->title;
    g_strncpy(lpBuf, src, nMax);
    return (int)strlen(lpBuf);
}

/**
 *  창의 제목이나 컨트롤의 글자 읽기(UTF-16)
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           nMax (int) - 버퍼 크기(글자 수)
 *  출력   : lpBuf (W32_WCHAR*) - 결과 글자(UTF-16)를 받을 버퍼
 *  반환   : int - 글자 수
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetWindowTextW()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : w32_GetWindowTextA(), Win32_AsciiToWide()
 */
static int WIN32_ABI w32_GetWindowTextW(W32_HWND hwnd, W32_WCHAR* lpBuf, int nMax)
{
    char tmp[256];
    int n = w32_GetWindowTextA(hwnd, tmp, sizeof(tmp));
    Win32_AsciiToWide(tmp, lpBuf, nMax);
    return (n < nMax) ? n : (nMax - 1);
}

/**
 *  창의 제목이나 컨트롤의 글자 길이 얻기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *  반환   : int - 바이트 수
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetWindowTextLengthA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_SendMessageA()
 *  호출하는 함수 : Win32_GetCurrentProcess(), hwnd_to_idx(), strlen()
 */
static int WIN32_ABI w32_GetWindowTextLengthA(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used) return 0;
    WIN32_WINDOW* pWin = &pProc->windows[wi];
    if (pWin->isChild)
    {
        WIN32_CONTROL* c = &pProc->controls[pWin->ctrlIdx];
        // [비트] W32_ES_MULTILINE 표시가 있는지 확인한다
        const char* s = (c->ctrlType == 3 && (c->style & W32_ES_MULTILINE) && c->multiText) ? c->multiText : c->text;
        return (int)strlen(s);
    }
    return (int)strlen(pWin->title);
}

/**
 *  부모 창에서 ID로 컨트롤 찾기
 *
 *  입력   : hDlg (W32_HWND) - 대화 상자 역할을 하는 창의 핸들
 *           nID (int) - 컨트롤의 ID
 *  반환   : W32_HWND - 컨트롤 핸들. 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetDlgItem()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_SetDlgItemTextA(), w32_GetDlgItemTextA()
 *  호출하는 함수 : Win32_GetCurrentProcess(), hwnd_to_idx(), idx_to_hwnd()
 */
static W32_HWND WIN32_ABI w32_GetDlgItem(W32_HWND hDlg, int nID)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int pi = hwnd_to_idx(hDlg);
    if (!pProc || pi < 0) return NULL;
    int i;
    for (i = 0; i < WIN32_MAX_WINDOWS; i++)
    {
        if (pProc->windows[i].used && pProc->windows[i].isChild)
        {
            WIN32_CONTROL* c = &pProc->controls[pProc->windows[i].ctrlIdx];
            if (c->parentIdx == pi && c->ctrlId == nID)
                return idx_to_hwnd(i);
        }
    }
    return NULL;
}

/**
 *  ID로 찾은 컨트롤의 글자 바꾸기
 *
 *  입력   : hDlg (W32_HWND) - 대화 상자 역할을 하는 창의 핸들
 *           nID (int) - 컨트롤의 ID
 *           lpText (const char*) - 글자
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetDlgItemTextA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : w32_SetWindowTextA(), w32_GetDlgItem()
 */
static W32_BOOL WIN32_ABI w32_SetDlgItemTextA(W32_HWND hDlg, int nID, const char* lpText)
{
    return w32_SetWindowTextA(w32_GetDlgItem(hDlg, nID), lpText);
}

/**
 *  ID로 찾은 컨트롤의 글자 읽기
 *
 *  입력   : hDlg (W32_HWND) - 대화 상자 역할을 하는 창의 핸들
 *           nID (int) - 컨트롤의 ID
 *           nMax (int) - 버퍼 크기
 *  출력   : lpBuf (char*) - 결과 글자를 받을 버퍼
 *  반환   : W32_UINT - 읽은 바이트 수
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetDlgItemTextA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : w32_GetWindowTextA(), w32_GetDlgItem()
 */
static W32_UINT WIN32_ABI w32_GetDlgItemTextA(W32_HWND hDlg, int nID, char* lpBuf, int nMax)
{
    return (W32_UINT)w32_GetWindowTextA(w32_GetDlgItem(hDlg, nID), lpBuf, nMax);
}

/**
 *  컨트롤을 쓸 수 있게 하거나 막기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           bEnable (W32_BOOL) - 1이면 쓸 수 있게
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_EnableWindow()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hwnd_to_idx(), Win32_DrawWindowControls(), UpdateScreenByID()
 */
static W32_BOOL WIN32_ABI w32_EnableWindow(W32_HWND hwnd, W32_BOOL bEnable)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used) return 0;
    if (pProc->windows[wi].isChild)
    {
        WIN32_CONTROL* c = &pProc->controls[pProc->windows[wi].ctrlIdx];
        c->disabled = !bEnable;
        Win32_DrawWindowControls(pProc, c->parentIdx);
        UpdateScreenByID(pProc->windows[c->parentIdx].jgWinId);
    }
    return 1;
}

/**
 *  창이나 컨트롤의 위치와 크기 바꾸기. 창의 크기가 바뀌면 WM_SIZE를 보낸다
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           x (int) - 새 X
 *           y (int) - 새 Y
 *           w (int) - 너비
 *           h (int) - 높이
 *           bRepaint (W32_BOOL) - 바로 다시 그릴지
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_MoveWindow()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hwnd_to_idx(), Win32_DrawWindowControls(), UpdateScreenByID(), resize_top_window(), invoke_wndproc(), MoveWindow()
 */
static W32_BOOL WIN32_ABI w32_MoveWindow(W32_HWND hwnd, int x, int y, int w, int h, W32_BOOL bRepaint)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used) return 0;
    WIN32_WINDOW* pWin = &pProc->windows[wi];
    if (pWin->isChild)
    {
        WIN32_CONTROL* c = &pProc->controls[pWin->ctrlIdx];
        c->x = x; c->y = y; c->w = w; c->h = h;
        if (bRepaint)
        {
            Win32_DrawWindowControls(pProc, c->parentIdx);
            UpdateScreenByID(pProc->windows[c->parentIdx].jgWinId);
        }
    }
    else if (w > 4 && h > WINDOW_TITLEBAR_HEIGHT + 2 && (w != pWin->w || h != pWin->h))
    {
        if (!resize_top_window(pWin, x, y, w, h)) return 0;
        if (pWin->wndProc)
            invoke_wndproc(pProc, pWin->wndProc, hwnd, W32_WM_SIZE, 0,
                           // [비트] 비트를 나누어 하나로 합친다: 비트 16부터 pWin->clientH, 비트 0부터 pWin->clientW
                           (W32_LPARAM)(((pWin->clientH & 0xFFFF) << 16) | (pWin->clientW & 0xFFFF)));
        if (bRepaint) pWin->needsPaint = TRUE;
    }
    else
    {
        pWin->x = x; pWin->y = y;
        MoveWindow(pWin->jgWinId, x, y);
    }
    return 1;
}

/**
 *  사용자가 이 창의 크기를 바꿀 수 있게 하기(JG OS 전용)
 *
 *  기능   : The user may change the size of this window (title buttons, lower right corner). The program gets WM_SIZE.
 *           제목 줄의 버튼과 오른쪽 아래 모서리로 크기를 바꾸면 프로그램이 WM_SIZE를 받는다.
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           minClientW (int) - 안쪽의 최소 너비
 *           minClientH (int) - 안쪽의 최소 높이
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_JG_SetResizable()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetWindowByHwnd(), Win32_GetCurrentProcess(), SetWindowResizable(), UpdateScreenByID()
 */
static W32_BOOL WIN32_ABI w32_JG_SetResizable(W32_HWND hwnd, int minClientW, int minClientH)
{
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(Win32_GetCurrentProcess(), hwnd);
    if (!pWin || pWin->isChild || pWin->jgWinId == WINDOW_INVALIDID) return 0;
    SetWindowResizable(pWin->jgWinId, minClientW + 4, minClientH + WINDOW_TITLEBAR_HEIGHT + 2);
    UpdateScreenByID(pWin->jgWinId);
    return 1;
}

/**
 *  화면 구석에 알림 띄우기(JG OS 전용). 누르면 이 창이 앞으로 나온다
 *
 *  기능   : A message in the corner of the screen. A click brings the window to the front.
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           title (const char*) - 제목
 *           text (const char*) - 내용
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_JG_Notify()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetWindowByHwnd(), Win32_GetCurrentProcess(), Notify_Post()
 */
static W32_BOOL WIN32_ABI w32_JG_Notify(W32_HWND hwnd, const char* title, const char* text)
{
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(Win32_GetCurrentProcess(), hwnd);
    if (!title || !text) return 0;
    Notify_Post(title, text, NULL, pWin && !pWin->isChild ? pWin->jgWinId : WINDOW_INVALIDID);
    return 1;
}

/**
 *  창 안쪽의 크기 얻기. 전체 화면 흉내 중이면 게임의 화면 크기를 준다
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *  출력   : lpRect (W32_RECT*) - 사각형
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetClientRect()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hwnd_to_idx()
 */
static W32_BOOL WIN32_ABI w32_GetClientRect(W32_HWND hwnd, W32_RECT* lpRect)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used || !lpRect) return 0;
    lpRect->left = 0; lpRect->top = 0;
    if (pProc->fsW && pProc->fsHwnd == hwnd) { lpRect->right = pProc->fsW; lpRect->bottom = pProc->fsH; return 1; }
    lpRect->right = pProc->windows[wi].clientW;
    lpRect->bottom = pProc->windows[wi].clientH;
    return 1;
}

/**
 *  창 전체의 화면 위치 얻기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *  출력   : lpRect (W32_RECT*) - 사각형
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetWindowRect()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hwnd_to_idx()
 */
static W32_BOOL WIN32_ABI w32_GetWindowRect(W32_HWND hwnd, W32_RECT* lpRect)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used || !lpRect) return 0;
    if (pProc->fsW && pProc->fsHwnd == hwnd)
    {
        lpRect->left = 0; lpRect->top = 0; lpRect->right = pProc->fsW; lpRect->bottom = pProc->fsH;
        return 1;
    }
    lpRect->left = pProc->windows[wi].x;
    lpRect->top = pProc->windows[wi].y;
    lpRect->right = pProc->windows[wi].x + pProc->windows[wi].w;
    lpRect->bottom = pProc->windows[wi].y + pProc->windows[wi].h;
    return 1;
}

/**
 *  창을 다시 그려야 한다고 표시하기. 늘 창 전체다
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           lpRect (const W32_RECT*) - 사각형 (받기만 하고 쓰지 않는다)
 *           bErase (W32_BOOL) - 배경을 먼저 지울지 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_InvalidateRect()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_InvalidateRgn()
 *  호출하는 함수 : Win32_GetCurrentProcess(), hwnd_to_idx()
 */
static W32_BOOL WIN32_ABI w32_InvalidateRect(W32_HWND hwnd, const W32_RECT* lpRect, W32_BOOL bErase)
{
    (void)lpRect; (void)bErase;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (pProc && wi >= 0 && pProc->windows[wi].used)
        pProc->windows[wi].needsPaint = TRUE;
    return 1;
}

/**
 *  키 입력을 받을 창이나 컨트롤 정하기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *  반환   : W32_HWND - 이전에 받던 창
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetFocus()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hwnd_to_idx(), Win32_DrawWindowControls(), UpdateScreenByID()
 */
static W32_HWND WIN32_ABI w32_SetFocus(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return NULL;
    W32_HWND prev = pProc->focusHwnd;
    pProc->focusHwnd = hwnd;
    int wi = hwnd_to_idx(hwnd);
    if (wi >= 0 && pProc->windows[wi].used && pProc->windows[wi].isChild)
    {
        int ci = pProc->windows[wi].ctrlIdx;
        int pi = pProc->controls[ci].parentIdx;
        int i;
        for (i = 0; i < WIN32_MAX_CONTROLS; i++)
            if (pProc->controls[i].used && pProc->controls[i].parentIdx == pi)
                pProc->controls[i].focused = (i == ci);
        Win32_DrawWindowControls(pProc, pi);
        UpdateScreenByID(pProc->windows[pi].jgWinId);
    }
    return prev;
}

/**
 *  키 입력을 받는 창 얻기
 *
 *  입력   : 없음
 *  반환   : W32_HWND - 창 핸들
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetFocus()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static W32_HWND WIN32_ABI w32_GetFocus(void)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    return pProc ? pProc->focusHwnd : NULL;
}

/**
 *  마우스 입력을 독차지할 창 정하기. 기억만 한다
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *  반환   : W32_HWND - 이전 창
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetCapture()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static W32_HWND WIN32_ABI w32_SetCapture(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return NULL;
    W32_HWND prev = pProc->captureHwnd;
    pProc->captureHwnd = hwnd;
    return prev;
}

/**
 *  마우스 독차지 끝내기
 *
 *  입력   : 없음
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_ReleaseCapture()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static W32_BOOL WIN32_ABI w32_ReleaseCapture(void)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (pProc) pProc->captureHwnd = NULL;
    return 1;
}

/**
 *  키가 지금 눌려 있는지 묻기
 *
 *  입력   : vKey (int) - 가상 키 번호
 *  반환   : short - 눌려 있으면 0x8001, 아니면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetAsyncKeyState()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static short WIN32_ABI w32_GetAsyncKeyState(int vKey)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || vKey < 0 || vKey >= 256) return 0;
    return pProc->keyState[vKey] ? (short)0x8001 : 0;
}

/**
 *  창에 그릴 DC 얻기
 *
 *  기능   : hwnd가 NULL이면 화면 전체의 DC다(화면을 캡처할 때만 쓸 수 있다).
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *  반환   : W32_HDC - DC 핸들. 자리가 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetDC()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_BeginPaint()
 *  호출하는 함수 : Win32_GetCurrentProcess(), hwnd_to_idx(), memset()
 */
static W32_HDC WIN32_ABI w32_GetDC(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || (hwnd && (wi < 0 || !pProc->windows[wi].used))) return NULL;
    int i;
    for (i = 0; i < WIN32_MAX_DCS; i++)
    {
        if (!pProc->dcs[i].used)
        {
            memset(&pProc->dcs[i], 0, sizeof(WIN32_DC));
            pProc->dcs[i].used = TRUE;
            pProc->dcs[i].isMemDC = FALSE;
            pProc->dcs[i].winIdx = wi;
            pProc->dcs[i].bitmapIdx = -1;
            pProc->dcs[i].textColor = 0x00141820;
            pProc->dcs[i].bkColor = wi < 0 ? 0 : pProc->windows[wi].bgColor;
            pProc->dcs[i].bkMode = W32_OPAQUE;
            pProc->dcs[i].brushColor = 0x00FFFFFF;
            pProc->dcs[i].penColor = 0x00000000;
            pProc->dcs[i].penWidth = 1;
            return (W32_HDC)(H_HDC_BASE + (QWORD)i);
        }
    }
    return NULL;
}

/**
 *  DC 돌려주기. 창 DC이면 그린 내용을 화면에 내보낸다
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들 (받기만 하고 쓰지 않는다)
 *           hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *  반환   : int - 항상 1
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_ReleaseDC()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_EndPaint()
 *  호출하는 함수 : Win32_GetCurrentProcess(), hdc_to_idx(), UpdateScreenByID()
 */
static int WIN32_ABI w32_ReleaseDC(W32_HWND hwnd, W32_HDC hdc)
{
    (void)hwnd;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (pProc && dci >= 0 && pProc->dcs[dci].used)
    {
        if (!pProc->dcs[dci].isMemDC)
        {
            if (gs_lastSubBltDci == dci)
            {
                gs_lastSubBltDci = -1;
            }
            else
            {
                int wi = pProc->dcs[dci].winIdx;
                if (wi >= 0 && pProc->windows[wi].used && pProc->windows[wi].jgWinId != WINDOW_INVALIDID)
                    UpdateScreenByID(pProc->windows[wi].jgWinId);
            }
        }
        pProc->dcs[dci].used = FALSE;
    }
    return 1;
}

/**
 *  WM_PAINT 처리 시작하기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *  출력   : lpPaint (W32_PAINTSTRUCT*) - DC와 다시 그릴 범위(창 전체)
 *  반환   : W32_HDC - DC 핸들
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_BeginPaint()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hwnd_to_idx(), memset(), w32_GetDC(), DrawRect(), Win32_ColorRefToJG()
 */
static W32_HDC WIN32_ABI w32_BeginPaint(W32_HWND hwnd, W32_PAINTSTRUCT* lpPaint)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used || !lpPaint) return NULL;
    WIN32_WINDOW* pWin = &pProc->windows[wi];
    memset(lpPaint, 0, sizeof(W32_PAINTSTRUCT));
    lpPaint->hdc = w32_GetDC(hwnd);
    lpPaint->fErase = 1;
    lpPaint->rcPaint.left = 0; lpPaint->rcPaint.top = 0;
    lpPaint->rcPaint.right = pWin->clientW; lpPaint->rcPaint.bottom = pWin->clientH;
    if (pProc->fsW && pProc->fsHwnd == hwnd)
    {
        lpPaint->fErase = 0;
        lpPaint->rcPaint.right = pProc->fsW; lpPaint->rcPaint.bottom = pProc->fsH;
        return lpPaint->hdc;
    }
    DrawRect(pWin->jgWinId, 2, WINDOW_TITLEBAR_HEIGHT, pWin->w - 3, pWin->h - 3,
             Win32_ColorRefToJG(pWin->bgColor), TRUE);
    return lpPaint->hdc;
}

/**
 *  WM_PAINT 처리 끝내기. 컨트롤을 그 위에 그리고 화면에 내보낸다
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           lpPaint (const W32_PAINTSTRUCT*) - 그리기 정보
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_EndPaint()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hwnd_to_idx(), Win32_DrawWindowControls(), w32_ReleaseDC(), UpdateScreenByID()
 */
static W32_BOOL WIN32_ABI w32_EndPaint(W32_HWND hwnd, const W32_PAINTSTRUCT* lpPaint)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (pProc && wi >= 0 && pProc->windows[wi].used)
    {
        Win32_DrawWindowControls(pProc, wi);
        if (lpPaint && lpPaint->hdc) w32_ReleaseDC(hwnd, lpPaint->hdc);
        else if (pProc->windows[wi].jgWinId != WINDOW_INVALIDID)
            UpdateScreenByID(pProc->windows[wi].jgWinId);
    }
    return 1;
}

/**
 *  붓의 색으로 사각형 채우기
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           lprc (const W32_RECT*) - 사각형
 *           hbr (W32_HBRUSH) - 붓 핸들. 0~31이면 시스템 색 번호 + 1
 *  반환   : int - 성공하면 1
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_FillRect()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_InvertRect()
 *  호출하는 함수 : Win32_GetCurrentProcess(), hdc_to_idx(), resolve_brush_color(), dc_fill_rect(), Win32_ColorRefToJG()
 */
static int WIN32_ABI w32_FillRect(W32_HDC hdc, const W32_RECT* lprc, W32_HBRUSH hbr)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0 || !lprc) return 0;
    DWORD colRef = resolve_brush_color(pProc, hbr, pProc->dcs[dci].brushColor);
    dc_fill_rect(pProc, &pProc->dcs[dci], lprc->left, lprc->top, lprc->right - 1, lprc->bottom - 1,
                 Win32_ColorRefToJG(colRef));
    return 1;
}

/**
 *  사각형 안에 글자 그리기
 *
 *  기능   : 줄바꿈에서 줄을 나누고(DT_SINGLELINE이면 나누지 않는다), 가운데/오른쪽/세로 가운데로 맞춘다. DT_CALCRECT이면 그리지 않고
 *           크기만 잰다.
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           lpStr (const char*) - 글자
 *           cch (int) - 바이트 수. 음수이면 끝까지
 *           lprc (W32_RECT*) - 그릴 곳. DT_CALCRECT이면 크기가 채워진다
 *           format (W32_UINT) - 맞추는 방법 비트(DT_…)
 *  출력   : lprc (W32_RECT*) - 그릴 곳. DT_CALCRECT이면 크기가 채워진다
 *  반환   : int - 글자의 전체 높이
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_DrawTextA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_DrawTextW()
 *  호출하는 함수 : strlen(), dc_measure_text_width(), w32_TextOutA()
 */
static int WIN32_ABI w32_DrawTextA(W32_HDC hdc, const char* lpStr, int cch,
                                   W32_RECT* lprc, W32_UINT format)
{
    if (!lpStr || !lprc) return 0;
    int len = (cch < 0) ? (int)strlen(lpStr) : cch;
    int y = lprc->top, maxW = 0, lines = 0, pos = 0;
    while (pos < len || lines == 0)
    {
        int end = pos;
        // [비트] W32_DT_SINGLELINE 표시가 있는지 확인한다
        while (end < len && ((format & W32_DT_SINGLELINE) || (lpStr[end] != '\n' && lpStr[end] != '\r'))) end++;
        int textW = dc_measure_text_width(lpStr + pos, end - pos);
        if (textW > maxW) maxW = textW;
        // [비트] W32_DT_CALCRECT 표시가 없는지 확인한다
        if (!(format & W32_DT_CALCRECT))
        {
            int x = lprc->left;
            // [비트] W32_DT_CENTER 표시가 있는지 확인한다
            if (format & W32_DT_CENTER) x = lprc->left + ((lprc->right - lprc->left) - textW) / 2;
            // [비트] W32_DT_RIGHT 표시가 있는지 확인한다
            else if (format & W32_DT_RIGHT) x = lprc->right - textW;
            // [비트] W32_DT_VCENTER 표시가 있는지 확인한다
            if ((format & W32_DT_VCENTER) && lines == 0 && end >= len)
                y = lprc->top + ((lprc->bottom - lprc->top) - FONT_ENGLISHHEIGHT) / 2;
            w32_TextOutA(hdc, x, y, lpStr + pos, end - pos);
        }
        y += FONT_ENGLISHHEIGHT;
        lines++;
        pos = end + 1;
        if (pos < len && lpStr[end] == '\r' && lpStr[pos] == '\n') pos++;
    }
    // [비트] W32_DT_CALCRECT 표시가 있는지 확인한다
    if (format & W32_DT_CALCRECT)
    {
        lprc->right = lprc->left + maxW;
        lprc->bottom = y;
    }
    return lines * FONT_ENGLISHHEIGHT;
}

/**
 *  사각형 안에 글자 그리기(UTF-16, 최대 511글자)
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           lpStr (const W32_WCHAR*) - 글자
 *           cch (int) - 글자 수. 음수이면 0으로 끝나는 글자
 *           lprc (W32_RECT*) - 그릴 곳
 *           format (W32_UINT) - 맞추는 방법 비트(DT_…)
 *  출력   : lprc (W32_RECT*) - 그릴 곳
 *  반환   : int - 글자의 전체 높이
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_DrawTextW()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_DrawTextExW()
 *  호출하는 함수 : Win32_WideToAscii(), w32_DrawTextA()
 */
static int WIN32_ABI w32_DrawTextW(W32_HDC hdc, const W32_WCHAR* lpStr, int cch,
                                   W32_RECT* lprc, W32_UINT format)
{
    if (!lpStr || !lprc) return 0;
    W32_WCHAR tmpW[512];
    int len = 0;
    if (cch < 0) { while (lpStr[len]) len++; } else len = cch;
    int n = (len < 511) ? len : 511;
    for (int i = 0; i < n; i++) tmpW[i] = lpStr[i];
    tmpW[n] = 0;
    char buf[1024];
    Win32_WideToAscii(tmpW, buf, sizeof(buf));
    return w32_DrawTextA(hdc, buf, -1, lprc, format);
}

/**
 *  메시지 고리를 끝내라는 WM_QUIT 넣기
 *
 *  입력   : nExitCode (int) - 종료 코드
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_PostQuitMessage()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), memset(), Win32_PostQueueMsg()
 */
static void WIN32_ABI w32_PostQuitMessage(int nExitCode)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return;
    W32_MSG m;
    memset(&m, 0, sizeof(m));
    m.message = W32_WM_QUIT; m.wParam = (W32_WPARAM)nExitCode;
    Win32_PostQueueMsg(pProc, &m);
}

/**
 *  메시지를 큐에 넣고 바로 돌아오기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           msg (W32_UINT) - 창 메시지 번호
 *           wParam (W32_WPARAM) - 메시지의 첫 번째 값
 *           lParam (W32_LPARAM) - 메시지의 두 번째 값
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_PostMessageA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_TrackPopupMenu()
 *  호출하는 함수 : Win32_GetCurrentProcess(), memset(), GetTickCount(), Win32_PostQueueMsg()
 */
static W32_BOOL WIN32_ABI w32_PostMessageA(W32_HWND hwnd, W32_UINT msg,
                                           W32_WPARAM wParam, W32_LPARAM lParam)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return 0;
    W32_MSG m;
    memset(&m, 0, sizeof(m));
    m.hwnd = hwnd; m.message = msg; m.wParam = wParam; m.lParam = lParam;
    m.time = (DWORD)GetTickCount();
    Win32_PostQueueMsg(pProc, &m);
    return 1;
}

/**
 *  메시지를 창에 바로 보내고 결과 기다리기
 *
 *  기능   : 컨트롤이면 글자 읽기/쓰기와 목록(LB_ADDSTRING, LB_GETCURSEL 등) 메시지를 여기서 처리하고, 창이면 창 프로시저를 부른다.
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           msg (W32_UINT) - 창 메시지 번호
 *           wParam (W32_WPARAM) - 메시지의 첫 번째 값
 *           lParam (W32_LPARAM) - 메시지의 두 번째 값
 *  반환   : W32_LRESULT - 메시지를 처리한 결과
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SendMessageA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hwnd_to_idx(), w32_SetWindowTextA(), w32_GetWindowTextA(), w32_GetWindowTextLengthA(), g_strncpy(), Win32_DrawWindowControls(), UpdateScreenByID(), strcpy(), strlen(), invoke_wndproc()
 */
static W32_LRESULT WIN32_ABI w32_SendMessageA(W32_HWND hwnd, W32_UINT msg,
                                              W32_WPARAM wParam, W32_LPARAM lParam)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used) return 0;
    WIN32_WINDOW* pWin = &pProc->windows[wi];

    // Handle standard control messages directly (EDIT / LISTBOX)
    if (pWin->isChild)
    {
        WIN32_CONTROL* c = &pProc->controls[pWin->ctrlIdx];
        if (msg == W32_WM_SETTEXT) return w32_SetWindowTextA(hwnd, (const char*)lParam);
        if (msg == W32_WM_GETTEXT) return w32_GetWindowTextA(hwnd, (char*)lParam, (int)wParam);
        if (msg == W32_WM_GETTEXTLENGTH) return w32_GetWindowTextLengthA(hwnd);
        if (c->ctrlType == 4) // LISTBOX
        {
            BOOL validPar = (c->parentIdx >= 0 && c->parentIdx < WIN32_MAX_WINDOWS &&
                             pProc->windows[c->parentIdx].used &&
                             pProc->windows[c->parentIdx].jgWinId != WINDOW_INVALIDID) ? TRUE : FALSE;
            if (msg == W32_LB_ADDSTRING && lParam && c->lbCount < WIN32_MAX_LB_ITEMS)
            {
                g_strncpy(c->lbItems[c->lbCount], (const char*)lParam, WIN32_MAX_LB_TEXT);
                int idx = c->lbCount++;
                if (validPar)
                {
                    Win32_DrawWindowControls(pProc, c->parentIdx);
                    UpdateScreenByID(pProc->windows[c->parentIdx].jgWinId);
                }
                return idx;
            }
            if (msg == W32_LB_RESETCONTENT)
            {
                c->lbCount = 0; c->lbSelected = -1;
                if (validPar)
                {
                    Win32_DrawWindowControls(pProc, c->parentIdx);
                    UpdateScreenByID(pProc->windows[c->parentIdx].jgWinId);
                }
                return 0;
            }
            if (msg == W32_LB_GETCURSEL) return c->lbSelected;
            if (msg == W32_LB_SETCURSEL)
            {
                int idx = (int)wParam;
                c->lbSelected = (idx >= 0 && idx < c->lbCount) ? idx : -1;
                if (validPar)
                {
                    Win32_DrawWindowControls(pProc, c->parentIdx);
                    UpdateScreenByID(pProc->windows[c->parentIdx].jgWinId);
                }
                return c->lbSelected;
            }
            if (msg == W32_LB_GETCOUNT) return c->lbCount;
            if (msg == W32_LB_GETTEXT && lParam)
            {
                int idx = (int)wParam;
                if (idx >= 0 && idx < c->lbCount)
                {
                    strcpy((char*)lParam, c->lbItems[idx]);
                    return (W32_LRESULT)strlen(c->lbItems[idx]);
                }
                return -1;
            }
        }
        return 0;
    }

    if (pWin->wndProc) return invoke_wndproc(pProc, pWin->wndProc, hwnd, msg, wParam, lParam);
    return 0;
}

/**
 *  정해진 시간마다 WM_TIMER를 받도록 하기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           nIDEvent (QWORD) - 타이머 번호
 *           uElapse (W32_UINT) - 간격(밀리초). 0이면 20
 *           lpTimerFunc (void*) - 부를 함수. 지원하지 않는다 (받기만 하고 쓰지 않는다)
 *  반환   : QWORD - 타이머 번호. 자리가 없으면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetTimer()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), GetTickCount()
 */
static QWORD WIN32_ABI w32_SetTimer(W32_HWND hwnd, QWORD nIDEvent, W32_UINT uElapse, void* lpTimerFunc)
{
    (void)lpTimerFunc;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return 0;
    int i;
    for (i = 0; i < WIN32_MAX_TIMERS; i++)
    {
        if (!pProc->timers[i].used || (pProc->timers[i].hwnd == hwnd && pProc->timers[i].idEvent == nIDEvent))
        {
            pProc->timers[i].used = TRUE;
            pProc->timers[i].hwnd = hwnd;
            pProc->timers[i].idEvent = nIDEvent ? nIDEvent : (QWORD)(i + 1);
            pProc->timers[i].elapseMs = uElapse ? uElapse : 20;
            pProc->timers[i].lastTick = GetTickCount();
            return pProc->timers[i].idEvent;
        }
    }
    return 0;
}

/**
 *  타이머 없애기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           nIDEvent (QWORD) - 타이머 번호
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_KillTimer()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static W32_BOOL WIN32_ABI w32_KillTimer(W32_HWND hwnd, QWORD nIDEvent)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return 0;
    int i;
    for (i = 0; i < WIN32_MAX_TIMERS; i++)
    {
        if (pProc->timers[i].used && pProc->timers[i].hwnd == hwnd && pProc->timers[i].idEvent == nIDEvent)
        {
            pProc->timers[i].used = FALSE;
            return 1;
        }
    }
    return 0;
}

/**
 *  다음 창 메시지 하나를 만들어 내기
 *
 *  기능   : 메시지 큐 → 창마다 커널 이벤트(닫기, 크기, 휠, 마우스, 키) → 다시 그리기 → 타이머 차례로 본다. 타이머가 무거워도 입력이 밀리지
 *           않도록 입력을 먼저 본다. 버튼을 누르고 떼면 WM_COMMAND, 입력칸이 선택돼 있으면 글자를 직접 넣어 준다. 글자 키는 WM_KEYDOWN
 *           다음에 WM_CHAR도 큐에 넣는다. 전체 화면 흉내 중에는 이동 이벤트를 모아 한 번만 알리고, 창 밖에서 뗀 버튼도 알아챈다.
 *  입력   : pProc (WIN32_PROCESS*) - 프로그램 하나의 상태(WIN32_PROCESS)
 *           bRemove (BOOL) - FALSE이면 꺼낸 메시지를 큐에 다시 넣는다(다음 호출 때 또 나온다)
 *  출력   : outMsg (W32_MSG*) - 메시지
 *  반환   : BOOL - 메시지가 있으면 TRUE
 *  콜스택 : Win32 앱의 메시지 고리 → [gs_vGuiExports] w32_GetMessageA() 또는 w32_PeekMessageA() → w32_poll_jg_events() → ReceiveEventFromWindowQueue()
 *  호출하는 곳 : w32_GetMessageA(), w32_PeekMessageA()
 *  호출하는 함수 : Win32_PeekQueueMsg(), GetTickCount(), idx_to_hwnd(), ReceiveEventFromWindowQueue(), fs_mouse(), GetWindowManager(), memset(), Win32_PostQueueMsg(), GetWindow(), GetWindowArea() 외 6개
 */
static BOOL w32_poll_jg_events(WIN32_PROCESS* pProc, W32_MSG* outMsg, BOOL bRemove)
{
    if (Win32_PeekQueueMsg(pProc, outMsg, bRemove))
        return TRUE;

    QWORD now = GetTickCount();
    int i;

    /* Drain real user input & window events FIRST so heavy WM_TIMER work can NEVER starve clicks/keys/close! */
    for (i = 0; i < WIN32_MAX_WINDOWS; i++)
    {
        WIN32_WINDOW* pWin = &pProc->windows[i];
        if (!pWin->used || pWin->isChild || pWin->jgWinId == WINDOW_INVALIDID)
            continue;

        EVENT ev;
        BOOL full = (pProc->fsW && pProc->fsHwnd == idx_to_hwnd(i)) ? TRUE : FALSE;
        BOOL got = ReceiveEventFromWindowQueue(pWin->jgWinId, &ev);
        if (full)
        {
            while (got && ev.qwType == EVENT_MOUSE_MOVE) got = ReceiveEventFromWindowQueue(pWin->jgWinId, &ev);
            int fx, fy;
            fs_mouse(pProc, &fx, &fy);
            // A button that was released outside of the window
            // [비트] 비트 0 = 왼쪽 버튼. 프로그램은 눌린 줄 아는데 실제로는 떼어져 있으면 창 밖에서 뗀 것이다
            BOOL up = !got && pProc->keyState[W32_VK_LBUTTON] && !(GetWindowManager()->bPreviousButtonStatus & 1);
            if (!got && (up || fx != pProc->fsLastX || fy != pProc->fsLastY))
            {
                if (up) pProc->keyState[W32_VK_LBUTTON] = 0;
                pProc->fsLastX = fx; pProc->fsLastY = fy;
                memset(outMsg, 0, sizeof(W32_MSG));
                outMsg->hwnd = idx_to_hwnd(i);
                outMsg->message = up ? W32_WM_LBUTTONUP : W32_WM_MOUSEMOVE;
                outMsg->time = (DWORD)now;
                // [비트] 눌린 버튼과 Shift, Ctrl을 MK_… 비트로 합친다
                outMsg->wParam = (pProc->keyState[W32_VK_LBUTTON] ? W32_MK_LBUTTON : 0) | (pProc->keyState[W32_VK_RBUTTON] ? W32_MK_RBUTTON : 0) |
                                 (pProc->keyState[W32_VK_SHIFT] ? W32_MK_SHIFT : 0) | (pProc->keyState[W32_VK_CONTROL] ? W32_MK_CONTROL : 0);
                outMsg->lParam = (W32_LPARAM)((fy << 16) | fx);
                outMsg->pt.x = fx; outMsg->pt.y = fy;
                if (!bRemove) Win32_PostQueueMsg(pProc, outMsg);
                return TRUE;
            }
        }
        if (got)
        {
            memset(outMsg, 0, sizeof(W32_MSG));
            outMsg->hwnd = idx_to_hwnd(i);
            outMsg->time = (DWORD)now;

            if (ev.qwType == EVENT_WINDOW_CLOSE)
            {
                outMsg->message = W32_WM_CLOSE;
                if (!bRemove) Win32_PostQueueMsg(pProc, outMsg);
                return TRUE;
            }
            else if (ev.qwType == EVENT_WINDOW_RESIZE)
            {
                // The user changed the size: the window manager has done it already
                WINDOW* pstWindow = GetWindow(pWin->jgWinId);
                RECT area;
                if (full || !pstWindow || !GetWindowArea(pWin->jgWinId, &area)) continue;
                pWin->x = area.iX1; pWin->y = area.iY1;
                pWin->w = GetRectangleWidth(&area); pWin->h = GetRectangleHeight(&area);
                pWin->clientW = pWin->w - 4; pWin->clientH = pWin->h - WINDOW_TITLEBAR_HEIGHT - 2;
                pWin->needsPaint = TRUE;
                outMsg->message = W32_WM_SIZE;
                // [비트] WINDOW_FLAGS_MAXIMIZED 표시가 있는지 확인한다
                outMsg->wParam = (pstWindow->dwFlags & WINDOW_FLAGS_MAXIMIZED) ? 2 : 0;
                // [비트] lParam에 두 값을 싣는다 : 아래 16비트 = 너비, 위 16비트 = 높이
                outMsg->lParam = (W32_LPARAM)(((pWin->clientH & 0xFFFF) << 16) | (pWin->clientW & 0xFFFF));
                if (!bRemove) Win32_PostQueueMsg(pProc, outMsg);
                return TRUE;
            }
            else if (ev.qwType == EVENT_MOUSE_WHEEL)
            {
                int cx = ev.stMouseEvent.stPoint.iX - 2;
                int cy = ev.stMouseEvent.stPoint.iY - WINDOW_TITLEBAR_HEIGHT;
                if (cx < 0) cx = 0;
                if (cy < 0) cy = 0;
                int delta = ev.stMouseEvent.iWheelDelta * 120;
                if (delta > 3600) delta = 3600;
                if (delta < -3600) delta = -3600;
                outMsg->message = W32_WM_MOUSEWHEEL;
                // [비트] 휠이 돈 양은 wParam의 위 16비트에 부호 있는 값으로 싣는다(한 칸 = 120)
                outMsg->wParam = ((W32_WPARAM)(WORD)(short)delta) << 16;
                outMsg->lParam = (W32_LPARAM)(((cy & 0xFFFF) << 16) | (cx & 0xFFFF));
                outMsg->pt.x = cx; outMsg->pt.y = cy;
                if (!bRemove) Win32_PostQueueMsg(pProc, outMsg);
                return TRUE;
            }
            else if (ev.qwType == EVENT_MOUSE_LBUTTONDOWN || ev.qwType == EVENT_MOUSE_LBUTTONUP ||
                     ev.qwType == EVENT_MOUSE_RBUTTONDOWN || ev.qwType == EVENT_MOUSE_RBUTTONUP ||
                     ev.qwType == EVENT_MOUSE_MOVE)
            {
                int cx = ev.stMouseEvent.stPoint.iX - 2;
                int cy = ev.stMouseEvent.stPoint.iY - WINDOW_TITLEBAR_HEIGHT;
                if (cx < 0) cx = 0;
                if (cy < 0) cy = 0;
                if (full)
                {
                    cx /= pProc->fsScale; cy /= pProc->fsScale;
                    if (cx >= pProc->fsW) cx = pProc->fsW - 1;
                    if (cy >= pProc->fsH) cy = pProc->fsH - 1;
                    pProc->cursorX = pProc->fsLastX = cx;
                    pProc->cursorY = pProc->fsLastY = cy;
                }
                else
                {
                    pProc->cursorX = pWin->x + 2 + cx;
                    pProc->cursorY = pWin->y + WINDOW_TITLEBAR_HEIGHT + cy;
                }
                BYTE bstat = ev.stMouseEvent.bButtonStatus;
                // [비트] 버튼 상태의 비트 0 = 왼쪽, 비트 1 = 오른쪽 버튼
                pProc->keyState[W32_VK_LBUTTON] = (bstat & 1) ? 1 : 0;
                pProc->keyState[W32_VK_RBUTTON] = (bstat & 2) ? 1 : 0;
                W32_WPARAM mk = 0;
                if (bstat & 1) mk |= W32_MK_LBUTTON;
                // [비트] W32_MK_RBUTTON 표시를 켠다 (다른 비트는 그대로)
                if (bstat & 2) mk |= W32_MK_RBUTTON;
                // [비트] W32_MK_SHIFT 표시를 켠다 (다른 비트는 그대로)
                if (pProc->keyState[W32_VK_SHIFT])   mk |= W32_MK_SHIFT;
                // [비트] W32_MK_CONTROL 표시를 켠다 (다른 비트는 그대로)
                if (pProc->keyState[W32_VK_CONTROL]) mk |= W32_MK_CONTROL;
                // [비트] lParam의 아래 16비트 = X, 위 16비트 = Y
                outMsg->lParam = (W32_LPARAM)(((cy & 0xFFFF) << 16) | (cx & 0xFFFF));
                outMsg->wParam = mk;
                outMsg->pt.x = cx; outMsg->pt.y = cy;

                if (ev.qwType == EVENT_MOUSE_LBUTTONDOWN || ev.qwType == EVENT_MOUSE_LBUTTONUP)
                {
                    int ci;
                    for (ci = 0; ci < WIN32_MAX_CONTROLS; ci++)
                    {
                        WIN32_CONTROL* c = &pProc->controls[ci];
                        if (!c->used || c->parentIdx != i || c->disabled) continue;
                        BOOL inside = (cx >= c->x && cx < c->x + c->w && cy >= c->y && cy < c->y + c->h);
                        if (c->ctrlType == 1) // BUTTON
                        {
                            if (ev.qwType == EVENT_MOUSE_LBUTTONDOWN && inside)
                            {
                                c->pressed = TRUE;
                                Win32_DrawWindowControls(pProc, i);
                                UpdateScreenByID(pWin->jgWinId);
                            }
                            else if (ev.qwType == EVENT_MOUSE_LBUTTONUP && c->pressed)
                            {
                                c->pressed = FALSE;
                                Win32_DrawWindowControls(pProc, i);
                                UpdateScreenByID(pWin->jgWinId);
                                if (inside)
                                {
                                    outMsg->message = W32_WM_COMMAND;
                                    // [비트] 아래 16비트만 쓴다
                                    outMsg->wParam = (W32_WPARAM)(c->ctrlId & 0xFFFF);
                                    if (!bRemove) Win32_PostQueueMsg(pProc, outMsg);
                                    return TRUE;
                                }
                            }
                        }
                        else if (c->ctrlType == 3 && ev.qwType == EVENT_MOUSE_LBUTTONDOWN)
                        {
                            c->focused = inside;
                            Win32_DrawWindowControls(pProc, i);
                            UpdateScreenByID(pWin->jgWinId);
                        }
                        else if (c->ctrlType == 4 && ev.qwType == EVENT_MOUSE_LBUTTONDOWN && inside)
                        {
                            int row = (cy - c->y - 2) / 20;
                            if (row >= 0 && row < c->lbCount)
                            {
                                c->lbSelected = row;
                                Win32_DrawWindowControls(pProc, i);
                                UpdateScreenByID(pWin->jgWinId);
                                outMsg->message = W32_WM_COMMAND;
                                // [비트] wParam의 위 16비트 = 알림 종류 1(LBN_SELCHANGE), 아래 16비트 = 목록의 ID
                                outMsg->wParam = (W32_WPARAM)((1 << 16) | (c->ctrlId & 0xFFFF)); // LBN_SELCHANGE
                                if (!bRemove) Win32_PostQueueMsg(pProc, outMsg);
                                return TRUE;
                            }
                        }
                    }
                }

                if (ev.qwType == EVENT_MOUSE_LBUTTONDOWN) outMsg->message = W32_WM_LBUTTONDOWN;
                else if (ev.qwType == EVENT_MOUSE_LBUTTONUP) outMsg->message = W32_WM_LBUTTONUP;
                else if (ev.qwType == EVENT_MOUSE_RBUTTONDOWN) outMsg->message = W32_WM_RBUTTONDOWN;
                else if (ev.qwType == EVENT_MOUSE_RBUTTONUP) outMsg->message = W32_WM_RBUTTONUP;
                else outMsg->message = W32_WM_MOUSEMOVE;
                if (!bRemove) Win32_PostQueueMsg(pProc, outMsg);
                return TRUE;
            }
            else if (ev.qwType == EVENT_KEY_DOWN || ev.qwType == EVENT_KEY_UP)
            {
                BYTE ch = ev.stKeyEvent.bASCIICode;
                BYTE vk = jg_key_to_vk(ch);
                pProc->keyState[vk] = (ev.qwType == EVENT_KEY_DOWN) ? 1 : 0;

                if (ev.qwType == EVENT_KEY_DOWN)
                {
                    int ci;
                    for (ci = 0; ci < WIN32_MAX_CONTROLS; ci++)
                    {
                        WIN32_CONTROL* c = &pProc->controls[ci];
                        // [비트] W32_ES_READONLY 표시가 없는지 확인한다
                        if (c->used && c->parentIdx == i && c->ctrlType == 3 && c->focused && !(c->style & W32_ES_READONLY))
                        {
                            // [비트] W32_ES_MULTILINE에 해당하는 비트만 꺼낸다
                            BOOL isMulti = (c->style & W32_ES_MULTILINE) && c->multiText;
                            char* buf = isMulti ? c->multiText : c->text;
                            int cap = isMulti ? (WIN32_EDIT_MAX_BYTES - 1) : ((int)sizeof(c->text) - 1);
                            int len = (int)strlen(buf);
                            if (ch == KEY_BACKSPACE && len > 0)
                            {
                                buf[len - 1] = '\0';
                            }
                            else if (ch == KEY_ENTER && isMulti && len < cap)
                            {
                                buf[len] = '\n'; buf[len + 1] = '\0';
                            }
                            else if (ch == KEY_TAB && isMulti && len + 4 < cap)
                            {
                                buf[len] = ' '; buf[len+1] = ' '; buf[len+2] = ' '; buf[len+3] = ' '; buf[len+4] = '\0';
                            }
                            else if (ch >= 0x20 && ch < 0x7F && len < cap)
                            {
                                buf[len] = (char)ch; buf[len + 1] = '\0';
                            }
                            Win32_DrawWindowControls(pProc, i);
                            UpdateScreenByID(pWin->jgWinId);
                            break;
                        }
                    }
                    outMsg->message = W32_WM_KEYDOWN;
                    outMsg->wParam = (W32_WPARAM)vk;
                    // [비트] lParam의 비트 16~22 = 키보드 스캔 코드, 아래 16비트 = 되풀이 횟수 1
                    outMsg->lParam = (W32_LPARAM)(((QWORD)(ev.stKeyEvent.bScanCode & 0x7FU) << 16) | 1ULL);
                    if (ch >= 0x20 && ch < 0x7F)
                    {
                        W32_MSG cm = *outMsg;
                        cm.message = W32_WM_CHAR;
                        cm.wParam = (W32_WPARAM)ch;
                        Win32_PostQueueMsg(pProc, &cm);
                    }
                }
                else
                {
                    outMsg->message = W32_WM_KEYUP;
                    outMsg->wParam = (W32_WPARAM)vk;
                    // [비트] 비트 31(뗐다)과 비트 30(전에는 눌려 있었다)을 켜고, 비트 16~22에 스캔 코드를 싣는다
                    outMsg->lParam = (W32_LPARAM)(0xC0000001ULL | ((QWORD)(ev.stKeyEvent.bScanCode & 0x7FU) << 16));
                }
                if (!bRemove) Win32_PostQueueMsg(pProc, outMsg);
                return TRUE;
            }
        }

        if (pWin->needsPaint)
        {
            if (bRemove) pWin->needsPaint = FALSE;
            memset(outMsg, 0, sizeof(W32_MSG));
            outMsg->hwnd = idx_to_hwnd(i);
            outMsg->message = W32_WM_PAINT;
            outMsg->time = (DWORD)now;
            return TRUE;
        }
    }

    /* Low-priority WM_TIMER dispatch (matches real Windows message priority: never starves UI input) */
    for (i = 0; i < WIN32_MAX_TIMERS; i++)
    {
        if (pProc->timers[i].used && (now - pProc->timers[i].lastTick) >= pProc->timers[i].elapseMs)
        {
            if (bRemove) pProc->timers[i].lastTick = now;
            memset(outMsg, 0, sizeof(W32_MSG));
            outMsg->hwnd = pProc->timers[i].hwnd;
            outMsg->message = W32_WM_TIMER;
            outMsg->wParam = pProc->timers[i].idEvent;
            outMsg->time = (DWORD)now;
            return TRUE;
        }
    }
    return FALSE;
}

/**
 *  다음 메시지가 올 때까지 기다리기
 *
 *  기능   : 1밀리초마다 확인한다 (키와 마우스에 바로 반응하게). 만들었던 창이 모두 닫혔으면 WM_QUIT을 만들어 프로그램이 끝나게 한다.
 *  입력   : hwnd (W32_HWND) - 창 핸들 (받기만 하고 쓰지 않는다)
 *           minF (W32_UINT) - 받을 메시지 번호의 범위 (받기만 하고 쓰지 않는다)
 *           maxF (W32_UINT) - 받을 메시지 번호의 범위 (받기만 하고 쓰지 않는다)
 *  출력   : lpMsg (W32_MSG*) - 메시지
 *  반환   : W32_BOOL - WM_QUIT이면 0, 아니면 1
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetMessageA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), w32_poll_jg_events(), memset(), Sleep()
 */
static W32_BOOL WIN32_ABI w32_GetMessageA(W32_MSG* lpMsg, W32_HWND hwnd, W32_UINT minF, W32_UINT maxF)
{
    (void)hwnd; (void)minF; (void)maxF;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !lpMsg) return 0;
    while (1)
    {
        if (w32_poll_jg_events(pProc, lpMsg, TRUE))
            return (lpMsg->message == W32_WM_QUIT) ? 0 : 1;
        // If all top-level windows were already created and closed, avoid spinning forever.
        if (pProc->activeHwnd != NULL)
        {
            BOOL hasTopWin = FALSE;
            int i;
            for (i = 0; i < WIN32_MAX_WINDOWS; i++)
            {
                if (pProc->windows[i].used && !pProc->windows[i].isChild &&
                    pProc->windows[i].jgWinId != WINDOW_INVALIDID)
                {
                    hasTopWin = TRUE;
                    break;
                }
            }
            if (!hasTopWin)
            {
                memset(lpMsg, 0, sizeof(W32_MSG));
                lpMsg->message = W32_WM_QUIT;
                return 0;
            }
        }
        Sleep(1);
    }
}

/**
 *  메시지가 있는지 기다리지 않고 확인하기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들 (받기만 하고 쓰지 않는다)
 *           minF (W32_UINT) - 받을 메시지 번호의 범위 (받기만 하고 쓰지 않는다)
 *           maxF (W32_UINT) - 받을 메시지 번호의 범위 (받기만 하고 쓰지 않는다)
 *           wRemove (W32_UINT) - 비트 0이 켜져 있으면 큐에서 꺼낸다
 *  출력   : lpMsg (W32_MSG*) - 메시지
 *  반환   : W32_BOOL - 있으면 1
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_PeekMessageA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), w32_poll_jg_events()
 */
static W32_BOOL WIN32_ABI w32_PeekMessageA(W32_MSG* lpMsg, W32_HWND hwnd, W32_UINT minF,
                                           W32_UINT maxF, W32_UINT wRemove)
{
    (void)hwnd; (void)minF; (void)maxF;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !lpMsg) return 0;
    // [비트] 비트 0을 확인한다
    return w32_poll_jg_events(pProc, lpMsg, (wRemove & 1) ? TRUE : FALSE) ? 1 : 0;
}

/**
 *  키 메시지에서 글자 메시지 만들기. 이미 만들어 두었으므로 할 일이 없다
 *
 *  입력   : lpMsg (const W32_MSG*) - 메시지 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_TranslateMessage()
 *  등록된 표 : gs_vGuiExports
 */
static W32_BOOL WIN32_ABI w32_TranslateMessage(const W32_MSG* lpMsg) { (void)lpMsg; return 1; }

/**
 *  메시지를 그 창의 창 프로시저로 보내기
 *
 *  입력   : lpMsg (const W32_MSG*) - 메시지
 *  반환   : W32_LRESULT - 창 프로시저가 돌려준 값
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_DispatchMessageA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hwnd_to_idx(), invoke_wndproc(), w32_DefWindowProcA()
 */
static W32_LRESULT WIN32_ABI w32_DispatchMessageA(const W32_MSG* lpMsg)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !lpMsg) return 0;
    int wi = hwnd_to_idx(lpMsg->hwnd);
    if (wi < 0 || !pProc->windows[wi].used) return 0;
    WIN32_WINDOW* pWin = &pProc->windows[wi];
    if (pWin->wndProc) return invoke_wndproc(pProc, pWin->wndProc, lpMsg->hwnd, lpMsg->message, lpMsg->wParam, lpMsg->lParam);
    return w32_DefWindowProcA(lpMsg->hwnd, lpMsg->message, lpMsg->wParam, lpMsg->lParam);
}

/**
 *  알림 창을 띄우고 답 기다리기
 *
 *  기능   : 글은 42칸씩 네 줄까지 보인다. Enter나 빈칸은 첫 번째 버튼, Esc나 닫기는 두 번째 버튼이다.
 *  입력   : hwnd (W32_HWND) - 창 핸들 (받기만 하고 쓰지 않는다)
 *           lpText (const char*) - 글자
 *           lpCaption (const char*) - 제목
 *           uType (W32_UINT) - 버튼 구성(0 확인, 1 확인/취소, 3 예/아니요/취소, 4 예/아니요)
 *  반환   : int - 누른 버튼의 번호(1 확인, 2 취소, 6 예, 7 아니요)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_MessageBoxA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_MessageBoxW()
 *  호출하는 함수 : w32_to_kr(), GetScreenArea(), GetRectangleWidth(), GetRectangleHeight(), CreateWindow(), DrawRect(), DrawLine(), DrawCircle(), DrawText(), SetRectangleData() 외 6개
 */
static int WIN32_ABI w32_MessageBoxA(W32_HWND hwnd, const char* lpText,
                                     const char* lpCaption, W32_UINT uType)
{
    (void)hwnd;
    char title[W32_TITLE_BUF], text[512];
    w32_to_kr(lpCaption ? lpCaption : "Message", title, sizeof(title));
    w32_to_kr(lpText, text, sizeof(text));

    int winW = 420, winH = 175;
    RECT stScreen;
    GetScreenArea(&stScreen);
    int x = (GetRectangleWidth(&stScreen) - winW) / 2;
    int y = (GetRectangleHeight(&stScreen) - winH) / 2;

    // [비트] WINDOW_FLAGS_DEFAULT, WINDOW_FLAGS_MODAL 표시를 함께 쓴다
    QWORD wid = CreateWindow(x, y, winW, winH, WINDOW_FLAGS_DEFAULT | WINDOW_FLAGS_MODAL, title);
    if (wid == WINDOW_INVALIDID) return W32_IDOK;

    DrawRect(wid, 2, WINDOW_TITLEBAR_HEIGHT, winW - 3, winH - 3, RGB(246, 248, 252), TRUE);
    DrawRect(wid, 2, winH - 48, winW - 3, winH - 3, RGB(232, 236, 242), TRUE);
    DrawLine(wid, 2, winH - 48, winW - 3, winH - 48, RGB(200, 208, 220));
    DrawCircle(wid, 36, WINDOW_TITLEBAR_HEIGHT + 38, 16, RGB(0, 120, 215), TRUE);
    DrawText(wid, 32, WINDOW_TITLEBAR_HEIGHT + 30, RGB(255, 255, 255), RGB(0, 120, 215), "i", 1);

    int line = 0;
    const char* p = text;
    while (*p && line < 4)
    {
        char lbuf[48]; int n = 0;
        while (*p && *p != '\n' && n < 42)
        {
            int k = ((unsigned char)p[0] >= 0x80 && p[1]) ? 2 : 1;  /* never half a character */
            if (n + k > 42) break;
            while (k--) lbuf[n++] = *p++;
        }
        if (*p == '\n') p++;
        lbuf[n] = '\0';
        DrawText(wid, 66, WINDOW_TITLEBAR_HEIGHT + 20 + line * 18,
                 RGB(20, 24, 32), RGB(246, 248, 252), lbuf, n);
        line++;
    }

    // [비트] 아래 4비트가 버튼 구성(확인, 확인/취소, 예/아니요 등)이다
    W32_UINT btnType = uType & 0x0F;
    RECT rBtn1, rBtn2;
    BOOL hasBtn2 = FALSE;
    int ret1 = W32_IDOK, ret2 = W32_IDCANCEL;
    if (btnType == W32_MB_YESNO || btnType == W32_MB_YESNOCANCEL)
    {
        SetRectangleData(winW - 196, winH - 38, winW - 110, winH - 12, &rBtn1);
        SetRectangleData(winW - 100, winH - 38, winW - 14,  winH - 12, &rBtn2);
        DrawButton(wid, &rBtn1, RGB(0, 120, 215), "Yes", RGB(255, 255, 255));
        DrawButton(wid, &rBtn2, RGB(220, 226, 236), "No", RGB(20, 24, 32));
        hasBtn2 = TRUE; ret1 = W32_IDYES; ret2 = W32_IDNO;
    }
    else if (btnType == W32_MB_OKCANCEL)
    {
        SetRectangleData(winW - 196, winH - 38, winW - 110, winH - 12, &rBtn1);
        SetRectangleData(winW - 100, winH - 38, winW - 14,  winH - 12, &rBtn2);
        DrawButton(wid, &rBtn1, RGB(0, 120, 215), "OK", RGB(255, 255, 255));
        DrawButton(wid, &rBtn2, RGB(220, 226, 236), "Cancel", RGB(20, 24, 32));
        hasBtn2 = TRUE; ret1 = W32_IDOK; ret2 = W32_IDCANCEL;
    }
    else
    {
        SetRectangleData(winW - 110, winH - 38, winW - 16, winH - 12, &rBtn1);
        DrawButton(wid, &rBtn1, RGB(0, 120, 215), "OK", RGB(255, 255, 255));
    }
    ShowWindow(wid, TRUE);

    int result = ret1;
    EVENT ev;
    while (1)
    {
        if (!ReceiveEventFromWindowQueue(wid, &ev)) { Sleep(8); continue; }
        if (ev.qwType == EVENT_WINDOW_CLOSE) { result = hasBtn2 ? ret2 : ret1; break; }
        if (ev.qwType == EVENT_KEY_DOWN)
        {
            if (ev.stKeyEvent.bASCIICode == KEY_ENTER || ev.stKeyEvent.bASCIICode == ' ') { result = ret1; break; }
            if (ev.stKeyEvent.bASCIICode == KEY_ESC) { result = hasBtn2 ? ret2 : ret1; break; }
        }
        if (ev.qwType == EVENT_MOUSE_LBUTTONDOWN)
        {
            if (IsInRectangle(&rBtn1, ev.stMouseEvent.stPoint.iX, ev.stMouseEvent.stPoint.iY)) { result = ret1; break; }
            if (hasBtn2 && IsInRectangle(&rBtn2, ev.stMouseEvent.stPoint.iX, ev.stMouseEvent.stPoint.iY)) { result = ret2; break; }
        }
    }
    DeleteWindow(wid);
    return result;
}

/**
 *  알림 창을 띄우고 답 기다리기(UTF-16)
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           txtW (const W32_WCHAR*) - 내용
 *           capW (const W32_WCHAR*) - 제목
 *           type (W32_UINT) - 버튼 구성
 *  반환   : int - 누른 버튼의 번호
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_MessageBoxW()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_WideToAscii(), w32_MessageBoxA()
 */
static int WIN32_ABI w32_MessageBoxW(W32_HWND hwnd, const W32_WCHAR* txtW, const W32_WCHAR* capW, W32_UINT type)
{
    char txt[256], cap[128];
    Win32_WideToAscii(txtW, txt, sizeof(txt));
    Win32_WideToAscii(capW, cap, sizeof(cap));
    return w32_MessageBoxA(hwnd, txt, cap, type);
}

/**
 *  화면 크기 등 얻기
 *
 *  입력   : nIndex (int) - 0 화면 너비, 1 화면 높이. 나머지는 0을 준다
 *  반환   : int - 값
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetSystemMetrics()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), GetScreenArea(), GetRectangleWidth(), GetRectangleHeight()
 */
static int WIN32_ABI w32_GetSystemMetrics(int nIndex)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (pProc && pProc->fsW && nIndex == 0) return pProc->fsW;
    if (pProc && pProc->fsW && nIndex == 1) return pProc->fsH;
    RECT r; GetScreenArea(&r);
    if (nIndex == 0) return GetRectangleWidth(&r);
    if (nIndex == 1) return GetRectangleHeight(&r);
    const RECT* all = &GetWindowManager()->stScreenArea;
    if (nIndex == 76) return all->iX1;                          // SM_XVIRTUALSCREEN
    if (nIndex == 77) return all->iY1;                          // SM_YVIRTUALSCREEN
    if (nIndex == 78) return GetRectangleWidth(all);            // SM_CXVIRTUALSCREEN
    if (nIndex == 79) return GetRectangleHeight(all);           // SM_CYVIRTUALSCREEN
    DISPLAYLAYOUT l; Display_GetLayout(&l);
    if (nIndex == 80) return l.iMode == DISPLAY_EXTEND ? 2 : 1; // SM_CMONITORS
    return 0;
}

/**
 *  마우스 모양 얻기. 흉내만 낸다
 *
 *  입력   : h (W32_HINSTANCE) - 프로그램의 인스턴스 핸들 (받기만 하고 쓰지 않는다)
 *           name (const char*) - 이름 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HCURSOR - 정해진 핸들(1)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_LoadCursorA()
 *  등록된 표 : gs_vGuiExports
 */
static W32_HCURSOR WIN32_ABI w32_LoadCursorA(W32_HINSTANCE h, const char* name) { (void)h; (void)name; return (W32_HCURSOR)1; }
/**
 *  아이콘 얻기. 흉내만 낸다
 *
 *  입력   : h (W32_HINSTANCE) - 프로그램의 인스턴스 핸들 (받기만 하고 쓰지 않는다)
 *           name (const char*) - 이름 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HICON - 정해진 핸들(1)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_LoadIconA()
 *  등록된 표 : gs_vGuiExports
 */
static W32_HICON   WIN32_ABI w32_LoadIconA(W32_HINSTANCE h, const char* name)   { (void)h; (void)name; return (W32_HICON)1; }
/**
 *  삑 소리 내기. 있는 사운드 장치로 800Hz를 70밀리초 낸다
 *
 *  입력   : u (W32_UINT) - 소리 종류 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_MessageBeep()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : HDA_IsAvailable(), HDA_PlayTone(), AC97_IsAvailable(), AC97_PlayTone(), USB_Audio_IsAvailable(), USB_Audio_PlayTone()
 */
static W32_BOOL    WIN32_ABI w32_MessageBeep(W32_UINT u)
{
    (void)u;
    if (HDA_IsAvailable()) HDA_PlayTone(800, 70);
    else if (AC97_IsAvailable()) AC97_PlayTone(800, 70);
    else if (USB_Audio_IsAvailable()) USB_Audio_PlayTone(800, 70);
    return 1;
}

// ============================================================================
// COMDLG32.DLL — Interactive VFS File Open / Save Dialogs!
// ============================================================================
// Text of the window manager (two-byte Korean) as UTF-8
/**
 *  창 관리자의 글자(완성형 한글)를 UTF-8로 바꾸기
 *
 *  입력   : s (const char*) - 글자(0으로 끝남)
 *           cap (int) - 결과 버퍼의 크기
 *  출력   : out (char*) - 결과
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetOpenFileNameA() → w32_run_file_dialog() → w32_from_kr()
 *  호출하는 곳 : w32_run_file_dialog()
 */
static void w32_from_kr(const char* s, char* out, int cap)
{
    int o = 0;
    while (*s && o + 4 < cap)
    {
        BYTE c = (BYTE)*s++;
        WORD u = c;
        if (c >= 0x80)
        {
            // [비트] 2바이트 완성형 글자를 유니코드로 바꾼다
            u = *s ? jg_euckr_to_ucs((WORD)(c << 8 | (BYTE)*s++)) : 0;
            if (!u) u = '_';
        }
        if (u < 0x80) out[o++] = (char)u;
        else
        {
            // [비트] UTF-8로 만들기 : 0x800 이상이면 3바이트(1110xxxx 10xxxxxx 10xxxxxx), 아니면 2바이트(110xxxxx 10xxxxxx)
            if (u >= 0x800) { out[o++] = (char)(0xE0 | u >> 12); out[o++] = (char)(0x80 | (u >> 6 & 63)); }
            else out[o++] = (char)(0xC0 | u >> 6);
            out[o++] = (char)(0x80 | (u & 63));
        }
    }
    out[o] = '\0';
}

/**
 *  대화 상자에 한글이 섞인 글자를 정해진 너비만큼만 그리기
 *
 *  기능   : Korean text cut to `width` pixels
 *  입력   : wid (QWORD) - 대화 상자의 커널 창 번호
 *           x (int) - X 좌표
 *           y (int) - Y 좌표
 *           width (int) - 최대 너비(픽셀)
 *           fg (COLOR) - 글자색
 *           bg (COLOR) - 배경색
 *           utf8 (const char*) - 글자
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetOpenFileNameA() → w32_run_file_dialog() → dlg_text()
 *  호출하는 곳 : w32_run_file_dialog()
 *  호출하는 함수 : w32_to_kr(), strlen(), DrawText()
 */
static void dlg_text(QWORD wid, int x, int y, int width, COLOR fg, COLOR bg, const char* utf8)
{
    char kr[VFS_MAX_PATH + 64];
    w32_to_kr(utf8, kr, sizeof(kr));
    int n = (int)strlen(kr);
    if (n > width / 8) n = jg_euckr_safe_len(kr, width / 8);
    DrawText(wid, x, y, fg, bg, kr, n);
}

/**
 *  파일 목록의 순서 비교. 폴더가 먼저이고, 그다음은 이름순(영문 대소문자 무시)
 *
 *  입력   : a (const VFS_DIRENTRY*) - 첫 번째 항목
 *           b (const VFS_DIRENTRY*) - 두 번째 항목
 *  반환   : int - a가 앞이면 음수, 뒤이면 양수
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetOpenFileNameA() → w32_run_file_dialog() → dlg_open_dir() → dlg_sort() → dlg_name_cmp()
 *  호출하는 곳 : dlg_sort()
 */
static int dlg_name_cmp(const VFS_DIRENTRY* a, const VFS_DIRENTRY* b)
{
    if (a->isDir != b->isDir) return a->isDir ? -1 : 1;
    const BYTE *p = (const BYTE*)a->name, *q = (const BYTE*)b->name;
    for (;; p++, q++)
    {
        int x = (*p >= 'A' && *p <= 'Z') ? *p + 32 : *p, y = (*q >= 'A' && *q <= 'Z') ? *q + 32 : *q;
        if (x != y || !x) return x - y;
    }
}

/**
 *  파일 목록 정렬하기(힙 정렬)
 *
 *  기능   : Folders first, then by name (heap sort: folders can hold thousands of files). `order` holds indices.
 *           폴더에 파일이 수천 개 있어도 빠르도록 힙 정렬을 쓴다. 항목 자체는 옮기지 않고 순서 번호만 바꾼다.
 *  입력   : e (const VFS_DIRENTRY*) - 폴더의 항목들
 *           order (int*) - 항목 번호의 순서
 *           n (int) - 항목 수
 *  출력   : order (int*) - 항목 번호의 순서
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetOpenFileNameA() → w32_run_file_dialog() → dlg_open_dir() → dlg_sort()
 *  호출하는 곳 : dlg_open_dir()
 *  호출하는 함수 : dlg_name_cmp()
 */
static void dlg_sort(const VFS_DIRENTRY* e, int* order, int n)
{
    int start = n / 2, end = n;
    while (end > 1)
    {
        int root, child;
        if (start > 0) root = --start;
        else { int t = order[--end]; order[end] = order[0]; order[0] = t; root = 0; }
        while ((child = root * 2 + 1) < end)
        {
            if (child + 1 < end && dlg_name_cmp(&e[order[child]], &e[order[child + 1]]) < 0) child++;
            if (dlg_name_cmp(&e[order[root]], &e[order[child]]) >= 0) break;
            int t = order[root]; order[root] = order[child]; order[child] = t;
            root = child;
        }
    }
}

typedef struct { VFS_DIRENTRY* ents; int* order; int count, top, sel; char dir[VFS_MAX_PATH]; } DLG_LIST;

/**
 *  파일 대화 상자가 보여 줄 폴더 바꾸기
 *
 *  기능   : 옛 목록을 돌려주고 새 폴더의 목록을 읽어 정렬한다.
 *  입력   : l (DLG_LIST*) - 파일 대화 상자의 목록
 *           dir (const char*) - 폴더 경로
 *  출력   : l (DLG_LIST*) - 파일 대화 상자의 목록
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetOpenFileNameA() → w32_run_file_dialog() → dlg_open_dir()
 *  호출하는 곳 : w32_run_file_dialog()
 *  호출하는 함수 : FreeMemory(), g_strncpy(), VFS_ListDirAll(), AllocateMemory(), dlg_sort()
 */
static void dlg_open_dir(DLG_LIST* l, const char* dir)
{
    if (l->ents) FreeMemory(l->ents);
    if (l->order) FreeMemory(l->order);
    if (dir != l->dir) g_strncpy(l->dir, dir, sizeof(l->dir));
    l->count = l->top = 0; l->sel = -1; l->order = NULL;
    l->ents = VFS_ListDirAll(l->dir, &l->count);
    if (l->ents) l->order = (int*)AllocateMemory((QWORD)(l->count + 1) * sizeof(int));
    if (!l->order) { l->count = 0; return; }
    for (int i = 0; i < l->count; i++) l->order[i] = i;
    dlg_sort(l->ents, l->order, l->count);
}

/**
 *  파일 열기/저장 대화 상자 띄우기
 *
 *  기능   : 드라이브 버튼, 위로 버튼, 파일 목록, 이름 입력칸이 있는 창을 열고, 닫힐 때까지 여기서 입력을 처리한다. 이름은 한글로도 칠 수
 *           있다(HangulIME). 열기에서는 있는 파일만 고를 수 있고, 폴더를 고르면 그 안으로 들어간다.
 *  입력   : ofn (W32_OPENFILENAMEA*) - 대화 상자의 설정. 고른 파일의 경로가 lpstrFile에 채워진다
 *           isSave (BOOL) - TRUE이면 저장, FALSE이면 열기
 *  출력   : ofn (W32_OPENFILENAMEA*) - 대화 상자의 설정. 고른 파일의 경로가 lpstrFile에 채워진다
 *  반환   : W32_BOOL - 골랐으면 1, 취소했으면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetOpenFileNameA() → w32_run_file_dialog()
 *  호출하는 곳 : w32_GetOpenFileNameA(), w32_GetSaveFileNameA()
 *  호출하는 함수 : GetScreenArea(), CreateWindow(), GetRectangleWidth(), GetRectangleHeight(), w32_to_kr(), AllocateMemory(), DeleteWindow(), memset(), Win32_NormalizePath(), g_strncpy() 외 21개
 */
static W32_BOOL w32_run_file_dialog(W32_OPENFILENAMEA* ofn, BOOL isSave)
{
    if (!ofn || !ofn->lpstrFile || ofn->nMaxFile < 16) return 0;

    enum { ROW = 20, MAX_DRIVES = 12 };
    const int winW = 640, winH = 470, listY = WINDOW_TITLEBAR_HEIGHT + 66, listH = 270, rows = (listH - 4) / ROW;
    const COLOR back = RGB(242, 245, 250), dark = RGB(18, 24, 34), blue = RGB(0, 120, 215), white = RGB(255, 255, 255);
    RECT scr; GetScreenArea(&scr);
    char title[W32_TITLE_BUF];
    // [비트] WINDOW_FLAGS_DEFAULT, WINDOW_FLAGS_MODAL 표시를 함께 쓴다
    QWORD wid = CreateWindow((GetRectangleWidth(&scr) - winW) / 2, (GetRectangleHeight(&scr) - winH) / 2, winW, winH, WINDOW_FLAGS_DEFAULT | WINDOW_FLAGS_MODAL,
                             w32_to_kr((ofn->lpstrTitle && ofn->lpstrTitle[0]) ? ofn->lpstrTitle : (isSave ? "Save File" : "Open File"), title, sizeof(title)));
    if (wid == WINDOW_INVALIDID) return 0;

    // Where to start: the folder of the name that was given, or the folder that was asked for
    DLG_LIST* list = (DLG_LIST*)AllocateMemory(sizeof(DLG_LIST));
    if (!list) { DeleteWindow(wid); return 0; }
    memset(list, 0, sizeof(*list));
    char start[VFS_MAX_PATH], picked[VFS_MAX_PATH], name[VFS_MAX_PATH], result[VFS_MAX_PATH] = "";
    int nameLen, split = -1, i;
    Win32_NormalizePath((ofn->lpstrInitialDir && ofn->lpstrInitialDir[0]) ? ofn->lpstrInitialDir : "C:/", start, sizeof(start) - 1);
    g_strncpy(picked, ofn->lpstrFile, sizeof(picked));
    for (i = 0; picked[i]; i++) if (picked[i] == '/' || picked[i] == '\\') split = i;
    if (split >= 0)
    {
        char keep = picked[split + 1];
        picked[split + 1] = '\0';
        Win32_NormalizePath(picked, start, sizeof(start) - 1);
        picked[split + 1] = keep;
        for (i = 0; (picked[i] = picked[split + 1 + i]) != 0; i++) {}
    }
    i = (int)strlen(start);
    if (i > 0 && start[i - 1] != '/') { start[i] = '/'; start[i + 1] = '\0'; }
    dlg_open_dir(list, start);
    // `picked` is the exact name of the file in the list; typing makes a new one from what is in the field
    w32_to_kr(picked, name, sizeof(name));
    nameLen = (int)strlen(name);

    VFS_VOLUME_INFO vols[VFS_MAX_VOLUMES];
    int drives = VFS_CopyAllVolumes(vols);
    if (drives > MAX_DRIVES) drives = MAX_DRIVES;
    RECT rDrive[MAX_DRIVES], rUp, rList, rEdit, rOk, rCancel;
    for (i = 0; i < drives; i++) SetRectangleData(14 + i * 46, WINDOW_TITLEBAR_HEIGHT + 8, 54 + i * 46, WINDOW_TITLEBAR_HEIGHT + 30, &rDrive[i]);
    SetRectangleData(winW - 64, WINDOW_TITLEBAR_HEIGHT + 8, winW - 14, WINDOW_TITLEBAR_HEIGHT + 30, &rUp);
    SetRectangleData(14, listY, winW - 14, listY + listH, &rList);
    SetRectangleData(68, winH - 80, winW - 14, winH - 54, &rEdit);
    SetRectangleData(winW - 196, winH - 40, winW - 110, winH - 12, &rOk);
    SetRectangleData(winW - 100, winH - 40, winW - 14, winH - 12, &rCancel);

    HANGUL_IME_STATE ime;
    HangulIME_Init(&ime);
    const char* note = "";
    W32_BOOL accepted = 0;
    BOOL needRedraw = TRUE, whole = (nameLen > 0);       // the whole name is selected: typing replaces it
    QWORD lastClick = 0;
    EVENT ev;
    while (!accepted)
    {
        if (needRedraw)
        {
            needRedraw = FALSE;
            DrawRect(wid, 2, WINDOW_TITLEBAR_HEIGHT, winW - 3, winH - 3, back, TRUE);
            for (i = 0; i < drives; i++)
            {
                char label[4] = { vols[i].letter, ':', '\0' };
                BOOL here = (list->dir[0] == vols[i].letter);
                DrawButton(wid, &rDrive[i], here ? blue : RGB(218, 228, 242), label, here ? white : dark);
            }
            DrawButton(wid, &rUp, RGB(218, 228, 242), "Up", dark);
            dlg_text(wid, 16, WINDOW_TITLEBAR_HEIGHT + 40, winW - 32, RGB(40, 56, 80), back, list->dir);

            DrawRect(wid, rList.iX1, rList.iY1, rList.iX2, rList.iY2, white, TRUE);
            DrawRect(wid, rList.iX1, rList.iY1, rList.iX2, rList.iY2, RGB(150, 160, 175), FALSE);
            if (list->top > list->count - rows) list->top = list->count - rows;
            if (list->top < 0) list->top = 0;
            for (i = 0; i < rows && list->top + i < list->count; i++)
            {
                const VFS_DIRENTRY* e = &list->ents[list->order[list->top + i]];
                int y = rList.iY1 + 2 + i * ROW;
                BOOL sel = (list->top + i == list->sel);
                COLOR bg = sel ? blue : white, fg = sel ? white : (e->isDir ? RGB(18, 92, 180) : RGB(20, 24, 32));
                if (sel) DrawRect(wid, rList.iX1 + 2, y, rList.iX2 - 14, y + ROW - 1, bg, TRUE);
                char size[24] = "[DIR]";
                if (!e->isDir)
                {
                    if (e->size < 10240) sprintf(size, "%d B", (int)e->size);
                    // [비트] 10비트를 밀면 1024로 나눈 값(KB), 20비트를 밀면 1024×1024로 나눈 값(MB)이다
                    else if (e->size < (10240ULL << 10)) sprintf(size, "%d KB", (int)(e->size >> 10));
                    else sprintf(size, "%d MB", (int)(e->size >> 20));
                }
                dlg_text(wid, rList.iX1 + 8, y + 2, winW - 160, fg, bg, e->name);
                DrawText(wid, rList.iX2 - 90, y + 2, fg, bg, size, (int)strlen(size));
            }
            if (list->count > rows)
            {
                int h = listH - 4, barH = h * rows / list->count + 8, y = rList.iY1 + 2 + (int)((long long)(h - barH) * list->top / (list->count - rows));
                DrawRect(wid, rList.iX2 - 11, y, rList.iX2 - 3, y + barH, RGB(150, 160, 175), TRUE);
            }

            DrawText(wid, 14, rEdit.iY1 + 5, dark, back, "File:", 5);
            DrawRect(wid, rEdit.iX1, rEdit.iY1, rEdit.iX2, rEdit.iY2, white, TRUE);
            DrawRect(wid, rEdit.iX1, rEdit.iY1, rEdit.iX2, rEdit.iY2, blue, FALSE);
            int room = (rEdit.iX2 - rEdit.iX1 - 16) / 8, from = 0;
            while (nameLen - from > room) from += ((BYTE)name[from] >= 0x80 && name[from + 1]) ? 2 : 1;     // the end is shown
            DrawText(wid, rEdit.iX1 + 6, rEdit.iY1 + 5, whole ? white : dark, whole ? blue : white, name + from, nameLen - from);
            DrawRect(wid, rEdit.iX1 + 7 + (nameLen - from) * 8, rEdit.iY1 + 5, rEdit.iX1 + 8 + (nameLen - from) * 8, rEdit.iY1 + 20, blue, TRUE);
            DrawText(wid, 16, winH - 34, RGB(200, 30, 30), back, note, (int)strlen(note));
            DrawButton(wid, &rOk, blue, isSave ? "Save" : "Open", white);
            DrawButton(wid, &rCancel, RGB(220, 226, 236), "Cancel", dark);
            ShowWindow(wid, TRUE);
        }

        if (!ReceiveEventFromWindowQueue(wid, &ev)) { Sleep(8); continue; }
        if (ev.qwType == EVENT_WINDOW_CLOSE) break;
        BOOL go = FALSE, up = FALSE;
        int choose = -1;
        if (ev.qwType == EVENT_KEY_DOWN)
        {
            BYTE ch = ev.stKeyEvent.bASCIICode;
            if (ch == KEY_ESC) break;
            if (ch == KEY_ENTER) go = TRUE;
            else if (ch == KEY_UP && list->sel > 0) choose = list->sel - 1;
            else if (ch == KEY_DOWN && list->sel + 1 < list->count) choose = list->sel + 1;
            else if (ch == KEY_PAGEUP) { list->top -= rows; needRedraw = TRUE; }
            else if (ch == KEY_PAGEDOWN) { list->top += rows; needRedraw = TRUE; }
            else if (ch == KEY_BACKSPACE || (ch >= 0x20 && ch < 0x7F))
            {
                if (whole) { HangulIME_Commit(&ime); nameLen = 0; name[0] = '\0'; whole = FALSE; }
                HangulIME_EditBuffer(&ime, name, 200, &nameLen, ch == KEY_BACKSPACE ? 0x08 : ch);
                name[nameLen] = '\0';
                w32_from_kr(name, picked, sizeof(picked));
                list->sel = -1; note = ""; needRedraw = TRUE;
            }
        }
        else if (ev.qwType == EVENT_MOUSE_WHEEL) { list->top -= ev.stMouseEvent.iWheelDelta * 3; needRedraw = TRUE; }
        else if (ev.qwType == EVENT_MOUSE_LBUTTONDOWN)
        {
            int mx = ev.stMouseEvent.stPoint.iX, my = ev.stMouseEvent.stPoint.iY;
            for (i = 0; i < drives; i++)
                if (IsInRectangle(&rDrive[i], mx, my)) { char d[4] = { vols[i].letter, ':', '/', '\0' }; dlg_open_dir(list, d); needRedraw = TRUE; }
            if (IsInRectangle(&rEdit, mx, my) && whole) { whole = FALSE; needRedraw = TRUE; }
            else if (IsInRectangle(&rUp, mx, my)) up = TRUE;
            else if (IsInRectangle(&rOk, mx, my)) go = TRUE;
            else if (IsInRectangle(&rCancel, mx, my)) break;
            else if (IsInRectangle(&rList, mx, my) && my >= rList.iY1 + 2)
            {
                int row = list->top + (my - rList.iY1 - 2) / ROW;
                if (mx >= rList.iX2 - 14)
                {
                    list->top = (int)((long long)(my - rList.iY1) * list->count / listH) - rows / 2;
                    needRedraw = TRUE;
                }
                else if (row < list->count && row < list->top + rows)
                {
                    const VFS_DIRENTRY* e = &list->ents[list->order[row]];
                    if (e->isDir)
                    {
                        if (strlen(list->dir) + strlen(e->name) + 2 < sizeof(start))
                        {
                            sprintf(start, "%s%s/", list->dir, e->name);
                            dlg_open_dir(list, start);
                            needRedraw = TRUE;
                        }
                    }
                    else
                    {
                        if (row == list->sel && GetTickCount() - lastClick < (QWORD)g_stUserSettings.iDoubleClickMs) go = TRUE;
                        choose = row;
                        lastClick = GetTickCount();
                    }
                }
            }
        }
        if (choose >= 0)
        {
            const VFS_DIRENTRY* e = &list->ents[list->order[choose]];
            list->sel = choose;
            if (choose < list->top) list->top = choose;
            if (choose >= list->top + rows) list->top = choose - rows + 1;
            if (!e->isDir)
            {
                HangulIME_Commit(&ime);
                g_strncpy(picked, e->name, sizeof(picked));
                w32_to_kr(picked, name, sizeof(name));
                nameLen = (int)strlen(name);
                whole = TRUE;
            }
            note = "";
            needRedraw = TRUE;
        }
        if (go && list->sel >= 0 && list->ents[list->order[list->sel]].isDir)       // Enter on a folder
        {
            const VFS_DIRENTRY* e = &list->ents[list->order[list->sel]];
            if (strlen(list->dir) + strlen(e->name) + 2 < sizeof(start)) { sprintf(start, "%s%s/", list->dir, e->name); dlg_open_dir(list, start); }
            needRedraw = TRUE;
            continue;
        }
        if (up)
        {
            i = (int)strlen(list->dir) - 1;
            while (i > 3 && list->dir[i - 1] != '/') i--;
            if (i >= 3) { list->dir[i] = '\0'; dlg_open_dir(list, list->dir); }
            needRedraw = TRUE;
        }
        if (!go || !picked[0]) continue;

        // A whole path, or a name in the folder that is shown
        VFS_DIRENTRY st;
        if (picked[1] == ':' || picked[0] == '/' || picked[0] == '\\') Win32_NormalizePath(picked, result, sizeof(result));
        else if (strlen(list->dir) + strlen(picked) < sizeof(result)) sprintf(result, "%s%s", list->dir, picked);
        else { note = "The path is too long."; needRedraw = TRUE; continue; }
        i = (int)strlen(result);
        if (i > 3 && result[i - 1] == '/') result[--i] = '\0';
        BOOL there = (i <= 3) ? VFS_IsDirectory(result) : VFS_Stat(result, &st);
        if (there && (i <= 3 || st.isDir))
        {
            g_strncpy(start, result, sizeof(start) - 1);
            if (start[i - 1] != '/') { start[i] = '/'; start[i + 1] = '\0'; }
            dlg_open_dir(list, start);
            picked[0] = name[0] = '\0'; nameLen = 0;
            HangulIME_Commit(&ime);
            needRedraw = TRUE;
        }
        else if (!isSave && !there) { note = "There is no such file."; needRedraw = TRUE; }
        else if ((DWORD)i >= ofn->nMaxFile) { note = "The path is too long."; needRedraw = TRUE; }
        else accepted = 1;
    }

    if (accepted)
    {
        g_strncpy(ofn->lpstrFile, result, (int)ofn->nMaxFile);
        split = 0;
        for (i = 0; result[i]; i++) if (result[i] == '/') split = i + 1;
        if (ofn->lpstrFileTitle && ofn->nMaxFileTitle) g_strncpy(ofn->lpstrFileTitle, result + split, (int)ofn->nMaxFileTitle);
        ofn->nFileOffset = (WORD)split;
    }
    if (list->ents) FreeMemory(list->ents);
    if (list->order) FreeMemory(list->order);
    FreeMemory(list);
    DeleteWindow(wid);
    return accepted;
}

/**
 *  파일 열기 대화 상자
 *
 *  입력   : ofn (W32_OPENFILENAMEA*) - 대화 상자의 설정. 고른 파일의 경로가 lpstrFile에 채워진다
 *  출력   : ofn (W32_OPENFILENAMEA*) - 대화 상자의 설정. 고른 파일의 경로가 lpstrFile에 채워진다
 *  반환   : W32_BOOL - 골랐으면 1, 취소했으면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetOpenFileNameA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : w32_run_file_dialog()
 */
static W32_BOOL WIN32_ABI w32_GetOpenFileNameA(W32_OPENFILENAMEA* ofn) { return w32_run_file_dialog(ofn, FALSE); }
/**
 *  파일 저장 대화 상자
 *
 *  입력   : ofn (W32_OPENFILENAMEA*) - 대화 상자의 설정. 고른 파일의 경로가 lpstrFile에 채워진다
 *  출력   : ofn (W32_OPENFILENAMEA*) - 대화 상자의 설정. 고른 파일의 경로가 lpstrFile에 채워진다
 *  반환   : W32_BOOL - 골랐으면 1, 취소했으면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetSaveFileNameA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : w32_run_file_dialog()
 */
static W32_BOOL WIN32_ABI w32_GetSaveFileNameA(W32_OPENFILENAMEA* ofn) { return w32_run_file_dialog(ofn, TRUE); }

// ============================================================================
// Game Input & Window Management Extensions (StarCraft / DirectDraw Games)
// ============================================================================
/**
 *  마우스의 화면 위치 얻기. 전체 화면 흉내 중이면 게임 화면 안의 위치다
 *
 *  입력   : 없음
 *  출력   : lpPt (W32_POINT*) - 위치
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetCursorPos()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), fs_mouse(), GetCursorPosition()
 */
static W32_BOOL WIN32_ABI w32_GetCursorPos(W32_POINT* lpPt)
{
    if (!lpPt) return 0;
    int mx = 0, my = 0;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (pProc && pProc->fsW) fs_mouse(pProc, &mx, &my);
    else GetCursorPosition(&mx, &my);
    lpPt->x = mx;
    lpPt->y = my;
    return 1;
}

/**
 *  마우스 옮기기
 *
 *  기능   : 전체 화면 흉내 중이면 게임 좌표를 화면 좌표로 바꾸고, 그 창이 맨 앞이 아니면 옮기지 않는다.
 *  입력   : x (int) - X 좌표
 *           y (int) - Y 좌표
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetCursorPos()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), Win32_GetWindowByHwnd(), GetTopWindowID(), GetWindowArea(), MoveCursor()
 */
static W32_BOOL WIN32_ABI w32_SetCursorPos(int x, int y)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_WINDOW* pWin = (pProc && pProc->fsW) ? Win32_GetWindowByHwnd(pProc, pProc->fsHwnd) : NULL;
    RECT a;
    if (pWin && pWin->jgWinId != WINDOW_INVALIDID)
    {
        if (GetTopWindowID() != pWin->jgWinId || !GetWindowArea(pWin->jgWinId, &a)) return 1;
        x = a.iX1 + 2 + x * pProc->fsScale;
        y = a.iY1 + WINDOW_TITLEBAR_HEIGHT + y * pProc->fsScale;
    }
    MoveCursor(x, y);
    return 1;
}

/**
 *  화면 좌표를 창 안쪽 좌표로 바꾸기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           lpPt (W32_POINT*) - 좌표
 *  출력   : lpPt (W32_POINT*) - 좌표
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_ScreenToClient()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), Win32_GetWindowByHwnd(), GetWindowArea()
 */
static W32_BOOL WIN32_ABI w32_ScreenToClient(W32_HWND hwnd, W32_POINT* lpPt)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    if (!pWin || !lpPt) return 0;
    if (pProc->fsW && pProc->fsHwnd == hwnd) return 1;
    RECT stArea;
    if (pWin->jgWinId != WINDOW_INVALIDID && GetWindowArea(pWin->jgWinId, &stArea))
    {
        lpPt->x -= (stArea.iX1 + 2);
        lpPt->y -= (stArea.iY1 + WINDOW_TITLEBAR_HEIGHT);
    }
    else
    {
        lpPt->x -= (pWin->x + 2);
        lpPt->y -= (pWin->y + WINDOW_TITLEBAR_HEIGHT);
    }
    return 1;
}

/**
 *  창 안쪽 좌표를 화면 좌표로 바꾸기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           lpPt (W32_POINT*) - 좌표
 *  출력   : lpPt (W32_POINT*) - 좌표
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_ClientToScreen()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), Win32_GetWindowByHwnd(), GetWindowArea()
 */
static W32_BOOL WIN32_ABI w32_ClientToScreen(W32_HWND hwnd, W32_POINT* lpPt)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    if (!pWin || !lpPt) return 0;
    if (pProc->fsW && pProc->fsHwnd == hwnd) return 1;
    RECT stArea;
    if (pWin->jgWinId != WINDOW_INVALIDID && GetWindowArea(pWin->jgWinId, &stArea))
    {
        lpPt->x += (stArea.iX1 + 2);
        lpPt->y += (stArea.iY1 + WINDOW_TITLEBAR_HEIGHT);
    }
    else
    {
        lpPt->x += (pWin->x + 2);
        lpPt->y += (pWin->y + WINDOW_TITLEBAR_HEIGHT);
    }
    return 1;
}

/**
 *  마우스 표시 횟수 바꾸기. 횟수만 세고 실제로 숨기지는 않는다
 *
 *  입력   : bShow (W32_BOOL) - 1이면 더하고 0이면 뺀다
 *  반환   : int - 바뀐 횟수
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_ShowCursor()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static int WIN32_ABI w32_ShowCursor(W32_BOOL bShow)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return 0;
    pProc->cursorShowCount += bShow ? 1 : -1;
    return pProc->cursorShowCount;
}

/**
 *  마우스가 움직일 범위 정하기. 흉내만 낸다
 *
 *  입력   : lpRect (const W32_RECT*) - 사각형 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_ClipCursor()
 *  등록된 표 : gs_vGuiExports
 */
static W32_BOOL WIN32_ABI w32_ClipCursor(const W32_RECT* lpRect) { (void)lpRect; return 1; }
/**
 *  마우스 모양 바꾸기. 흉내만 낸다
 *
 *  입력   : hCur (W32_HCURSOR) - 마우스 모양 핸들
 *  반환   : W32_HCURSOR - hCur 그대로
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetCursor()
 *  등록된 표 : gs_vGuiExports
 */
static W32_HCURSOR WIN32_ABI w32_SetCursor(W32_HCURSOR hCur) { return hCur; }

/**
 *  안쪽 크기에서 창 전체의 크기 계산하기
 *
 *  입력   : lpRect (W32_RECT*) - 안쪽 사각형. 창 전체의 사각형으로 바뀐다
 *           dwStyle (DWORD) - 창 모양 비트 (받기만 하고 쓰지 않는다)
 *           bMenu (W32_BOOL) - 메뉴가 있는지 (받기만 하고 쓰지 않는다)
 *  출력   : lpRect (W32_RECT*) - 안쪽 사각형. 창 전체의 사각형으로 바뀐다
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_AdjustWindowRect()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_AdjustWindowRectEx()
 */
static W32_BOOL WIN32_ABI w32_AdjustWindowRect(W32_RECT* lpRect, DWORD dwStyle, W32_BOOL bMenu)
{
    (void)dwStyle; (void)bMenu;
    if (!lpRect) return 0;
    lpRect->left -= 2;
    lpRect->right += 2;
    lpRect->top -= WINDOW_TITLEBAR_HEIGHT;
    lpRect->bottom += 2;
    return 1;
}

/**
 *  안쪽 크기에서 창 전체의 크기 계산하기(확장)
 *
 *  입력   : lpRect (W32_RECT*) - 안쪽 사각형. 창 전체의 사각형으로 바뀐다
 *           dwStyle (DWORD) - 창 모양 비트
 *           bMenu (W32_BOOL) - 메뉴가 있는지
 *           dwExStyle (DWORD) - 확장 창 모양 비트 (받기만 하고 쓰지 않는다)
 *  출력   : lpRect (W32_RECT*) - 안쪽 사각형. 창 전체의 사각형으로 바뀐다
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_AdjustWindowRectEx()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : w32_AdjustWindowRect()
 */
static W32_BOOL WIN32_ABI w32_AdjustWindowRectEx(W32_RECT* lpRect, DWORD dwStyle, W32_BOOL bMenu, DWORD dwExStyle)
{ (void)dwExStyle; return w32_AdjustWindowRect(lpRect, dwStyle, bMenu); }

/**
 *  창에 붙은 값 읽기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           nIndex (int) - -21 프로그램이 붙인 값(GWLP_USERDATA), -16 창 모양(GWL_STYLE)
 *  반환   : long long - 값. 모르는 번호이면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetWindowLongPtrA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), Win32_GetWindowByHwnd()
 */
static long long WIN32_ABI w32_GetWindowLongPtrA(W32_HWND hwnd, int nIndex)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    if (!pWin) return 0;
    if (nIndex == -21) return (long long)pWin->userData; // GWLP_USERDATA
    if (nIndex == -16) return (long long)pWin->style;    // GWL_STYLE
    return 0;
}

/**
 *  창에 붙은 값 바꾸기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           nIndex (int) - -21 프로그램이 붙이는 값, -16 창 모양
 *           dwNew (long long) - 새 값
 *  반환   : long long - 이전 값
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetWindowLongPtrA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), Win32_GetWindowByHwnd()
 */
static long long WIN32_ABI w32_SetWindowLongPtrA(W32_HWND hwnd, int nIndex, long long dwNew)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    if (!pWin) return 0;
    long long prev = 0;
    if (nIndex == -21) { prev = (long long)pWin->userData; pWin->userData = (QWORD)dwNew; }
    else if (nIndex == -16) { prev = (long long)pWin->style; pWin->style = (DWORD)dwNew; }
    return prev;
}

/**
 *  이 프로그램의 활성 창 얻기
 *
 *  입력   : 없음
 *  반환   : W32_HWND - 창 핸들
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetActiveWindow()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static W32_HWND WIN32_ABI w32_GetActiveWindow(void)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    return pProc ? pProc->activeHwnd : NULL;
}

/**
 *  창을 맨 앞으로 가져오기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetForegroundWindow()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_BringWindowToTop()
 *  호출하는 함수 : Win32_GetCurrentProcess(), Win32_GetWindowByHwnd(), MoveWindowToTop()
 */
static W32_BOOL WIN32_ABI w32_SetForegroundWindow(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    if (!pWin || pWin->jgWinId == WINDOW_INVALIDID) return 0;
    MoveWindowToTop(pWin->jgWinId);
    pProc->activeHwnd = hwnd;
    return 1;
}

/**
 *  창의 위치와 크기 바꾸기. 앞뒤 순서는 바꾸지 않는다
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           hAfter (W32_HWND) - 앞뒤 순서의 기준이 될 창 (받기만 하고 쓰지 않는다)
 *           x (int) - X 좌표
 *           y (int) - Y 좌표
 *           cx (int) - 새 너비
 *           cy (int) - 새 높이
 *           flags (W32_UINT) - 옵션 비트
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetWindowPos()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), Win32_GetWindowByHwnd(), MoveWindow(), Win32_ResizeWindowClient()
 */
static W32_BOOL WIN32_ABI w32_SetWindowPos(W32_HWND hwnd, W32_HWND hAfter, int x, int y, int cx, int cy, W32_UINT flags)
{
    (void)hAfter;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    if (!pWin || pWin->isChild || pWin->jgWinId == WINDOW_INVALIDID) return 0;
    // [비트] 비트 0을 확인한다
    BOOL resize = !(flags & 0x0001) && cx > 4 && cy > WINDOW_TITLEBAR_HEIGHT + 2;
    // 크기를 바꾸는 창은 지금 있는 모니터의 가운데에 놓으므로 먼저 옮기지 않는다
    // [비트] 비트 1을 확인한다
    if (!(flags & 0x0002) && !resize) MoveWindow(pWin->jgWinId, x, y); // SWP_NOMOVE
    if (resize)
        Win32_ResizeWindowClient(pProc, hwnd, cx - 4, cy - WINDOW_TITLEBAR_HEIGHT - 2);
    return 1;
}

/**
 *  바탕화면 창 얻기. 항상 NULL(화면 전체)
 *
 *  입력   : 없음
 *  반환   : W32_HWND - 항상 NULL
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetDesktopWindow()
 *  등록된 표 : gs_vGuiExports
 */
static W32_HWND WIN32_ABI w32_GetDesktopWindow(void) { return NULL; }

/**
 *  모든 키의 상태 얻기
 *
 *  입력   : 없음
 *  출력   : lpKeyState (BYTE*) - 키마다 1바이트(눌려 있으면 0x80), 256바이트
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetKeyboardState()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static W32_BOOL WIN32_ABI w32_GetKeyboardState(BYTE* lpKeyState)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !lpKeyState) return 0;
    int i;
    for (i = 0; i < 256; i++) lpKeyState[i] = pProc->keyState[i] ? 0x80 : 0x00;
    return 1;
}

/**
 *  가상 키와 스캔 코드 바꾸기. 바꾸지 않고 그대로 준다
 *
 *  입력   : uCode (W32_UINT) - 키 번호
 *           uMapType (W32_UINT) - 바꾸는 방향 (받기만 하고 쓰지 않는다)
 *  반환   : W32_UINT - uCode 그대로
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_MapVirtualKeyA()
 *  등록된 표 : gs_vGuiExports
 */
static W32_UINT WIN32_ABI w32_MapVirtualKeyA(W32_UINT uCode, W32_UINT uMapType)
{ (void)uMapType; return uCode; }

/**
 *  창을 다시 그려야 한다고 표시하기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           hRgn (void*) - 범위 (받기만 하고 쓰지 않는다)
 *           bErase (W32_BOOL) - 배경을 먼저 지울지
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_InvalidateRgn()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : w32_InvalidateRect()
 */
static W32_BOOL WIN32_ABI w32_InvalidateRgn(W32_HWND hwnd, void* hRgn, W32_BOOL bErase)
{ (void)hRgn; return w32_InvalidateRect(hwnd, NULL, bErase); }

// ============================================================================
// Phase 3 Extensions: Clipboard, Menus, Scrollbars, StretchDIBits & GDI/User32
// ============================================================================

// --- Global Kernel Clipboard (CF_TEXT=1, CF_UNICODETEXT=13) ---
#define W32_CF_TEXT         1
#define W32_CF_UNICODETEXT  13
#define W32_CLIP_MAX_BYTES  16384

static char*     gs_pcClipText = NULL;
static W32_WCHAR* gs_pwClipUni = NULL;
static BOOL      gs_bClipHasData = FALSE;
static BOOL      gs_bClipLockInit = FALSE;
static MUTEX     gs_stClipLock;

/**
 *  클립보드의 잠금을 처음 한 번 만들기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_OpenClipboard() → clip_ensure_init()
 *  호출하는 곳 : w32_OpenClipboard(), w32_EmptyClipboard(), w32_SetClipboardData(), w32_GetClipboardData()
 *  호출하는 함수 : InitializeMutex()
 */
static void clip_ensure_init(void)
{
    if (!gs_bClipLockInit)
    {
        InitializeMutex(&gs_stClipLock);
        gs_bClipLockInit = TRUE;
    }
}

/**
 *  클립보드 열기. 준비만 하고 독차지하지는 않는다
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_OpenClipboard()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : clip_ensure_init()
 */
static W32_BOOL WIN32_ABI w32_OpenClipboard(W32_HWND hwnd)
{
    (void)hwnd;
    clip_ensure_init();
    return 1;
}
/**
 *  클립보드 닫기. 할 일이 없다
 *
 *  입력   : 없음
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CloseClipboard()
 *  등록된 표 : gs_vGuiExports
 */
static W32_BOOL WIN32_ABI w32_CloseClipboard(void) { return 1; }
/**
 *  클립보드 비우기
 *
 *  입력   : 없음
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_EmptyClipboard()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : clip_ensure_init(), Lock(), Unlock()
 */
static W32_BOOL WIN32_ABI w32_EmptyClipboard(void)
{
    clip_ensure_init();
    Lock(&gs_stClipLock);
    gs_bClipHasData = FALSE;
    if (gs_pcClipText) gs_pcClipText[0] = '\0';
    if (gs_pwClipUni)  gs_pwClipUni[0] = 0;
    Unlock(&gs_stClipLock);
    return 1;
}
/**
 *  클립보드에 글자 넣기
 *
 *  기능   : 내용을 복사해 두며, 8비트 글자와 UTF-16 글자를 모두 만들어 둔다. 모든 프로그램이 함께 쓴다.
 *  입력   : uFormat (W32_UINT) - 자료의 종류(1 글자, 13 유니코드 글자)
 *           hMem (W32_HANDLE) - 글자
 *  반환   : W32_HANDLE - hMem. 실패하면 NULL
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetClipboardData()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : clip_ensure_init(), Lock(), AllocateMemory(), g_strncpy(), Win32_AsciiToWide(), Win32_WideToAscii(), Unlock()
 */
static W32_HANDLE WIN32_ABI w32_SetClipboardData(W32_UINT uFormat, W32_HANDLE hMem)
{
    clip_ensure_init();
    if (!hMem) return NULL;
    Lock(&gs_stClipLock);
    if (!gs_pcClipText) gs_pcClipText = (char*)AllocateMemory(W32_CLIP_MAX_BYTES);
    if (!gs_pwClipUni)  gs_pwClipUni  = (W32_WCHAR*)AllocateMemory(W32_CLIP_MAX_BYTES * 2);
    if (gs_pcClipText && gs_pwClipUni)
    {
        if (uFormat == W32_CF_TEXT)
        {
            g_strncpy(gs_pcClipText, (const char*)hMem, W32_CLIP_MAX_BYTES);
            Win32_AsciiToWide(gs_pcClipText, gs_pwClipUni, W32_CLIP_MAX_BYTES);
            gs_bClipHasData = TRUE;
        }
        else if (uFormat == W32_CF_UNICODETEXT)
        {
            Win32_WideToAscii((const W32_WCHAR*)hMem, gs_pcClipText, W32_CLIP_MAX_BYTES);
            Win32_AsciiToWide(gs_pcClipText, gs_pwClipUni, W32_CLIP_MAX_BYTES);
            gs_bClipHasData = TRUE;
        }
    }
    Unlock(&gs_stClipLock);
    return hMem;
}
/**
 *  클립보드의 글자 얻기
 *
 *  입력   : uFormat (W32_UINT) - 자료의 종류(1 글자, 13 유니코드 글자)
 *  반환   : W32_HANDLE - 글자의 주소. 없거나 모르는 종류이면 NULL
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetClipboardData()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : clip_ensure_init()
 */
static W32_HANDLE WIN32_ABI w32_GetClipboardData(W32_UINT uFormat)
{
    clip_ensure_init();
    if (!gs_bClipHasData) return NULL;
    if (uFormat == W32_CF_TEXT) return (W32_HANDLE)gs_pcClipText;
    if (uFormat == W32_CF_UNICODETEXT) return (W32_HANDLE)gs_pwClipUni;
    return NULL;
}
/**
 *  클립보드에 그 종류의 자료가 있는지 묻기
 *
 *  입력   : uFormat (W32_UINT) - 자료의 종류(1 글자, 13 유니코드 글자)
 *  반환   : W32_BOOL - 있으면 1
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_IsClipboardFormatAvailable()
 *  등록된 표 : gs_vGuiExports
 */
static W32_BOOL WIN32_ABI w32_IsClipboardFormatAvailable(W32_UINT uFormat)
{
    if (!gs_bClipHasData) return 0;
    return (uFormat == W32_CF_TEXT || uFormat == W32_CF_UNICODETEXT) ? 1 : 0;
}
/**
 *  클립보드에 있는 자료의 종류를 차례로 얻기
 *
 *  입력   : uFormat (W32_UINT) - 자료의 종류(1 글자, 13 유니코드 글자)
 *  반환   : W32_UINT - 다음 종류. 더 없으면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_EnumClipboardFormats()
 *  등록된 표 : gs_vGuiExports
 */
static W32_UINT WIN32_ABI w32_EnumClipboardFormats(W32_UINT uFormat)
{
    if (!gs_bClipHasData) return 0;
    if (uFormat == 0) return W32_CF_TEXT;
    if (uFormat == W32_CF_TEXT) return W32_CF_UNICODETEXT;
    return 0;
}

// --- Win32 Menus (CreateMenu, CreatePopupMenu, AppendMenu, TrackPopupMenu) ---
#define W32_MAX_MENUS       32
#define W32_MAX_MENU_ITEMS  16
#define H_MENU_BASE         0x7000ULL

typedef struct {
    BOOL  used;
    DWORD flags;
    QWORD idOrSubMenu;
    char  text[48];
} W32_MENU_ITEM;

typedef struct {
    BOOL used;
    BOOL isPopup;
    int  itemCount;
    W32_MENU_ITEM items[W32_MAX_MENU_ITEMS];
} W32_MENU_OBJ;

static W32_MENU_OBJ* gs_pMenuPool = NULL;
static QWORD gs_vWinMenuHandle[WIN32_MAX_WINDOWS];

/**
 *  메뉴 목록 얻기. 처음 부를 때 만든다
 *
 *  입력   : 없음
 *  반환   : W32_MENU_OBJ* - 메뉴 목록. 메모리가 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_DestroyMenu() → menu_pool()
 *  호출하는 곳 : menu_alloc(), w32_DestroyMenu(), w32_AppendMenuA(), w32_GetSubMenu(), w32_EnableMenuItem(), w32_CheckMenuItem(), w32_TrackPopupMenu()
 *  호출하는 함수 : AllocateMemory(), memset()
 */
static W32_MENU_OBJ* menu_pool(void)
{
    if (!gs_pMenuPool)
    {
        gs_pMenuPool = (W32_MENU_OBJ*)AllocateMemory(sizeof(W32_MENU_OBJ) * W32_MAX_MENUS);
        if (gs_pMenuPool) memset(gs_pMenuPool, 0, sizeof(W32_MENU_OBJ) * W32_MAX_MENUS);
    }
    return gs_pMenuPool;
}

/**
 *  메뉴 핸들을 칸 번호로 바꾸기
 *
 *  입력   : hMenu (W32_HANDLE) - 메뉴 핸들
 *  반환   : int - 칸 번호. 메뉴 핸들이 아니면 -1
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_DestroyMenu() → hmenu_to_idx()
 *  호출하는 곳 : w32_DestroyMenu(), w32_AppendMenuA(), w32_GetSubMenu(), w32_EnableMenuItem(), w32_CheckMenuItem(), w32_TrackPopupMenu()
 */
static int hmenu_to_idx(W32_HANDLE hMenu)
{
    QWORD v = (QWORD)hMenu;
    if (v >= H_MENU_BASE && v < H_MENU_BASE + W32_MAX_MENUS)
        return (int)(v - H_MENU_BASE);
    return -1;
}

/**
 *  빈 메뉴 하나 만들기
 *
 *  입력   : isPopup (BOOL) - 튀어나오는 메뉴인지
 *  반환   : W32_HANDLE - 메뉴 핸들. 자리(32개)가 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreateMenu() → menu_alloc()
 *  호출하는 곳 : w32_CreateMenu(), w32_CreatePopupMenu()
 *  호출하는 함수 : menu_pool(), memset()
 */
static W32_HANDLE menu_alloc(BOOL isPopup)
{
    W32_MENU_OBJ* pool = menu_pool();
    if (!pool) return NULL;
    for (int i = 0; i < W32_MAX_MENUS; i++)
    {
        if (!pool[i].used)
        {
            memset(&pool[i], 0, sizeof(W32_MENU_OBJ));
            pool[i].used = TRUE;
            pool[i].isPopup = isPopup;
            return (W32_HANDLE)(H_MENU_BASE + (QWORD)i);
        }
    }
    return NULL;
}

/**
 *  창의 메뉴 줄 만들기
 *
 *  입력   : 없음
 *  반환   : W32_HANDLE - 메뉴 핸들. 실패하면 NULL
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreateMenu()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : menu_alloc()
 */
static W32_HANDLE WIN32_ABI w32_CreateMenu(void)      { return menu_alloc(FALSE); }
/**
 *  튀어나오는 메뉴 만들기
 *
 *  입력   : 없음
 *  반환   : W32_HANDLE - 메뉴 핸들. 실패하면 NULL
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreatePopupMenu()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : menu_alloc()
 */
static W32_HANDLE WIN32_ABI w32_CreatePopupMenu(void) { return menu_alloc(TRUE); }
/**
 *  메뉴 없애기
 *
 *  입력   : hMenu (W32_HANDLE) - 메뉴 핸들
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_DestroyMenu()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : menu_pool(), hmenu_to_idx()
 */
static W32_BOOL WIN32_ABI w32_DestroyMenu(W32_HANDLE hMenu)
{
    W32_MENU_OBJ* pool = menu_pool();
    int idx = hmenu_to_idx(hMenu);
    if (!pool || idx < 0 || !pool[idx].used) return 0;
    pool[idx].used = FALSE;
    return 1;
}
/**
 *  메뉴 끝에 항목 더하기(메뉴 하나에 16개까지)
 *
 *  입력   : hMenu (W32_HANDLE) - 메뉴 핸들
 *           uFlags (W32_UINT) - 옵션 비트
 *           uIDNewItem (QWORD) - 새 항목의 ID나 딸린 메뉴의 핸들
 *           lpNewItem (const char*) - 새 항목의 글자
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_AppendMenuA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_AppendMenuW(), w32_InsertMenuA()
 *  호출하는 함수 : menu_pool(), hmenu_to_idx(), g_strncpy(), strcpy()
 */
static W32_BOOL WIN32_ABI w32_AppendMenuA(W32_HANDLE hMenu, W32_UINT uFlags, QWORD uIDNewItem, const char* lpNewItem)
{
    W32_MENU_OBJ* pool = menu_pool();
    int idx = hmenu_to_idx(hMenu);
    if (!pool || idx < 0 || !pool[idx].used || pool[idx].itemCount >= W32_MAX_MENU_ITEMS) return 0;
    W32_MENU_ITEM* it = &pool[idx].items[pool[idx].itemCount++];
    it->used = TRUE;
    it->flags = uFlags;
    it->idOrSubMenu = uIDNewItem;
    // [비트] 비트 11을 확인한다
    if (lpNewItem && !(uFlags & 0x0800)) // !MF_SEPARATOR
        g_strncpy(it->text, lpNewItem, sizeof(it->text));
    else
        strcpy(it->text, "---");
    return 1;
}
/**
 *  메뉴 끝에 항목 더하기(UTF-16)
 *
 *  입력   : hMenu (W32_HANDLE) - 메뉴 핸들
 *           uFlags (W32_UINT) - 옵션 비트
 *           uIDNewItem (QWORD) - 새 항목의 ID나 딸린 메뉴의 핸들
 *           lpNewItemW (const W32_WCHAR*) - 새 항목의 글자(UTF-16)
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_AppendMenuW()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_WideToAscii(), w32_AppendMenuA()
 */
static W32_BOOL WIN32_ABI w32_AppendMenuW(W32_HANDLE hMenu, W32_UINT uFlags, QWORD uIDNewItem, const W32_WCHAR* lpNewItemW)
{
    char tmp[48];
    tmp[0] = '\0';
    if (lpNewItemW && !(uFlags & 0x0800)) Win32_WideToAscii(lpNewItemW, tmp, sizeof(tmp));
    return w32_AppendMenuA(hMenu, uFlags, uIDNewItem, tmp[0] ? tmp : NULL);
}
/**
 *  메뉴에 항목 끼워 넣기. 여기서는 늘 끝에 더한다
 *
 *  입력   : hMenu (W32_HANDLE) - 메뉴 핸들
 *           uPos (W32_UINT) - 끼워 넣을 위치 (받기만 하고 쓰지 않는다)
 *           uFlags (W32_UINT) - 옵션 비트
 *           uIDNewItem (QWORD) - 새 항목의 ID나 딸린 메뉴의 핸들
 *           lpNewItem (const char*) - 새 항목의 글자
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_InsertMenuA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : w32_AppendMenuA()
 */
static W32_BOOL WIN32_ABI w32_InsertMenuA(W32_HANDLE hMenu, W32_UINT uPos, W32_UINT uFlags, QWORD uIDNewItem, const char* lpNewItem)
{
    (void)uPos;
    return w32_AppendMenuA(hMenu, uFlags, uIDNewItem, lpNewItem);
}
/**
 *  창에 메뉴 붙이기. 기억만 하고 그리지는 않는다
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           hMenu (W32_HANDLE) - 메뉴 핸들
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetMenu()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : hwnd_to_idx()
 */
static W32_BOOL WIN32_ABI w32_SetMenu(W32_HWND hwnd, W32_HANDLE hMenu)
{
    int wi = hwnd_to_idx(hwnd);
    if (wi < 0) return 0;
    gs_vWinMenuHandle[wi] = (QWORD)hMenu;
    return 1;
}
/**
 *  창에 붙은 메뉴 얻기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *  반환   : W32_HANDLE - 메뉴 핸들
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetMenu()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : hwnd_to_idx()
 */
static W32_HANDLE WIN32_ABI w32_GetMenu(W32_HWND hwnd)
{
    int wi = hwnd_to_idx(hwnd);
    return (wi >= 0) ? (W32_HANDLE)gs_vWinMenuHandle[wi] : NULL;
}
/**
 *  메뉴 줄 다시 그리기. 할 일이 없다
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_DrawMenuBar()
 *  등록된 표 : gs_vGuiExports
 */
static W32_BOOL WIN32_ABI w32_DrawMenuBar(W32_HWND hwnd) { (void)hwnd; return 1; }
/**
 *  메뉴 항목에 딸린 메뉴 얻기
 *
 *  입력   : hMenu (W32_HANDLE) - 메뉴 핸들
 *           nPos (int) - 항목의 순서
 *  반환   : W32_HANDLE - 딸린 메뉴의 핸들. 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetSubMenu()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : menu_pool(), hmenu_to_idx()
 */
static W32_HANDLE WIN32_ABI w32_GetSubMenu(W32_HANDLE hMenu, int nPos)
{
    W32_MENU_OBJ* pool = menu_pool();
    int idx = hmenu_to_idx(hMenu);
    if (!pool || idx < 0 || !pool[idx].used || nPos < 0 || nPos >= pool[idx].itemCount) return NULL;
    return (W32_HANDLE)pool[idx].items[nPos].idOrSubMenu;
}
/**
 *  메뉴 항목을 고를 수 있게 하거나 막기
 *
 *  입력   : hMenu (W32_HANDLE) - 메뉴 핸들
 *           uID (W32_UINT) - 메뉴 항목의 ID
 *           uEnable (W32_UINT) - 비트 0이나 1이 켜져 있으면 막는다
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_EnableMenuItem()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : menu_pool(), hmenu_to_idx()
 */
static W32_BOOL WIN32_ABI w32_EnableMenuItem(W32_HANDLE hMenu, W32_UINT uID, W32_UINT uEnable)
{
    W32_MENU_OBJ* pool = menu_pool();
    int idx = hmenu_to_idx(hMenu);
    if (!pool || idx < 0 || !pool[idx].used) return 0;
    for (int i = 0; i < pool[idx].itemCount; i++)
    {
        if (pool[idx].items[i].idOrSubMenu == uID)
        {
            // [비트] 비트 0(MF_GRAYED), 비트 1(MF_DISABLED) : 고를 수 없는 메뉴
            if (uEnable & 0x0003) pool[idx].items[i].flags |= 0x0001; // MF_GRAYED
            else pool[idx].items[i].flags &= ~0x0003U;
            return 1;
        }
    }
    return 0;
}
/**
 *  메뉴 항목에 체크 표시 붙이거나 떼기
 *
 *  입력   : hMenu (W32_HANDLE) - 메뉴 핸들
 *           uID (W32_UINT) - 메뉴 항목의 ID
 *           uCheck (W32_UINT) - 비트 3이 켜져 있으면 붙인다
 *  반환   : DWORD - 이전 상태(8 또는 0). 없는 항목이면 0xFFFFFFFF
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CheckMenuItem()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : menu_pool(), hmenu_to_idx()
 */
static DWORD WIN32_ABI w32_CheckMenuItem(W32_HANDLE hMenu, W32_UINT uID, W32_UINT uCheck)
{
    W32_MENU_OBJ* pool = menu_pool();
    int idx = hmenu_to_idx(hMenu);
    if (!pool || idx < 0 || !pool[idx].used) return 0xFFFFFFFFU;
    for (int i = 0; i < pool[idx].itemCount; i++)
    {
        if (pool[idx].items[i].idOrSubMenu == uID)
        {
            // [비트] 비트 3(MF_CHECKED) : 체크 표시가 붙은 메뉴
            DWORD prev = pool[idx].items[i].flags & 0x0008;
            if (uCheck & 0x0008) pool[idx].items[i].flags |= 0x0008;
            else pool[idx].items[i].flags &= ~0x0008U;
            return prev;
        }
    }
    return 0xFFFFFFFFU;
}
/**
 *  메뉴를 띄우고 고를 때까지 기다리기
 *
 *  기능   : 제목 없는 작은 커널 창을 만들어 직접 그린다. 다른 곳을 누르거나 Esc를 누르면 닫힌다.
 *  입력   : hMenu (W32_HANDLE) - 메뉴 핸들
 *           uFlags (W32_UINT) - 옵션 비트
 *           x (int) - 화면의 X
 *           y (int) - 화면의 Y
 *           nReserved (int) - 예약된 인자 (받기만 하고 쓰지 않는다)
 *           hWnd (W32_HWND) - 창 핸들
 *           prcRect (const W32_RECT*) - 닫지 않을 범위 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 비트 8(TPM_RETURNCMD)이면 고른 ID, 아니면 1(WM_COMMAND를 보냈다). 고르지 않았으면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_TrackPopupMenu()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : menu_pool(), hmenu_to_idx(), GetScreenArea(), CreateWindow(), DrawRect(), DrawLine(), sprintf(), DrawText(), strlen(), UpdateScreenByID() 외 4개
 */
static W32_BOOL WIN32_ABI w32_TrackPopupMenu(W32_HANDLE hMenu, W32_UINT uFlags, int x, int y,
                                             int nReserved, W32_HWND hWnd, const W32_RECT* prcRect)
{
    (void)nReserved; (void)prcRect;
    W32_MENU_OBJ* pool = menu_pool();
    int idx = hmenu_to_idx(hMenu);
    if (!pool || idx < 0 || !pool[idx].used || pool[idx].itemCount <= 0) return 0;

    int count = pool[idx].itemCount;
    int itemH = 22;
    int popW = 180;
    int popH = count * itemH + 6;
    RECT scr; Display_GetMonitorArea(x, y, &scr);
    int bottom = scr.iX1 == 0 && scr.iY1 == 0 ? scr.iY2 - 32 : scr.iY2;      // the task bar is on the main monitor
    if (x + popW > scr.iX2) x = scr.iX2 - popW - 4;
    if (y + popH > bottom) y = bottom - popH;
    if (x < scr.iX1 + 2) x = scr.iX1 + 2;
    if (y < scr.iY1 + 2) y = scr.iY1 + 2;

    QWORD wid = CreateWindow(x, y, popW, popH, WINDOW_FLAGS_SHOW, "SYS_W32MENU");
    if (wid == WINDOW_INVALIDID) return 0;

    int hover = -1;
    DWORD chosenId = 0;
    BOOL redraw = TRUE;
    EVENT ev;
    while (1)
    {
        if (redraw)
        {
            redraw = FALSE;
            DrawRect(wid, 0, 0, popW - 1, popH - 1, RGB(244, 246, 250), TRUE);
            DrawRect(wid, 0, 0, popW - 1, popH - 1, RGB(110, 126, 150), FALSE);
            for (int i = 0; i < count; i++)
            {
                int iy = 3 + i * itemH;
                W32_MENU_ITEM* it = &pool[idx].items[i];
                // [비트] 비트 11을 확인한다
                if (it->flags & 0x0800)
                {
                    DrawLine(wid, 8, iy + itemH / 2, popW - 9, iy + itemH / 2, RGB(190, 198, 210));
                    continue;
                }
                COLOR bg = (i == hover) ? RGB(0, 120, 215) : RGB(244, 246, 250);
                // [비트] 비트 0을 확인한다
                COLOR fg = (it->flags & 0x0001) ? RGB(140, 148, 160) :
                           ((i == hover) ? RGB(255, 255, 255) : RGB(20, 26, 36));
                DrawRect(wid, 2, iy, popW - 3, iy + itemH - 1, bg, TRUE);
                char disp[52];
                // [비트] 비트 3을 확인한다
                sprintf(disp, "%s%s", (it->flags & 0x0008) ? "* " : "  ", it->text);
                DrawText(wid, 6, iy + 3, fg, bg, disp, (int)strlen(disp));
            }
            UpdateScreenByID(wid);
        }
        if (!ReceiveEventFromWindowQueue(wid, &ev)) { Sleep(6); continue; }
        if (ev.qwType == EVENT_WINDOW_DESELECT || ev.qwType == EVENT_WINDOW_CLOSE) break;
        if (ev.qwType == EVENT_KEY_DOWN && ev.stKeyEvent.bASCIICode == KEY_ESC) break;
        if (ev.qwType == EVENT_MOUSE_MOVE)
        {
            int nh = (ev.stMouseEvent.stPoint.iY - 3) / itemH;
            if (nh < 0 || nh >= count) nh = -1;
            if (nh != hover) { hover = nh; redraw = TRUE; }
        }
        else if (ev.qwType == EVENT_MOUSE_LBUTTONDOWN)
        {
            int ci = (ev.stMouseEvent.stPoint.iY - 3) / itemH;
            if (ci >= 0 && ci < count)
            {
                W32_MENU_ITEM* it = &pool[idx].items[ci];
                // [비트] 두 값의 비트를 합친다
                if (!(it->flags & (0x0800 | 0x0001)))
                {
                    chosenId = (DWORD)it->idOrSubMenu;
                    break;
                }
            }
        }
    }
    DeleteWindow(wid);
    if (chosenId != 0)
    {
        // [비트] 비트 8을 확인한다
        if (uFlags & 0x0100) return (W32_BOOL)chosenId; // TPM_RETURNCMD
        if (hWnd) w32_PostMessageA(hWnd, W32_WM_COMMAND, (W32_WPARAM)chosenId, 0);
        return 1;
    }
    return 0;
}

// --- Win32 Scrollbars ---
typedef struct {
    DWORD cbSize;
    DWORD fMask;
    int   nMin;
    int   nMax;
    DWORD nPage;
    int   nPos;
    int   nTrackPos;
} W32_SCROLLINFO;

static W32_SCROLLINFO gs_vWinScroll[WIN32_MAX_WINDOWS][2]; // 0=SB_HORZ, 1=SB_VERT

/**
 *  스크롤 막대의 범위와 위치 바꾸기. 값만 기억하고 그리지는 않는다
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           nBar (int) - 스크롤 막대 종류(0 가로, 1 세로, 2 스크롤 컨트롤)
 *           lpsi (const W32_SCROLLINFO*) - 새 값
 *           redraw (W32_BOOL) - 바로 다시 그릴지 (받기만 하고 쓰지 않는다)
 *  반환   : int - 바뀐 위치
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetScrollInfo()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_SetScrollRange(), w32_SetScrollPos()
 *  호출하는 함수 : hwnd_to_idx()
 */
static int WIN32_ABI w32_SetScrollInfo(W32_HWND hwnd, int nBar, const W32_SCROLLINFO* lpsi, W32_BOOL redraw)
{
    (void)redraw;
    int wi = hwnd_to_idx(hwnd);
    if (wi < 0 || !lpsi || (nBar != 0 && nBar != 1)) return 0;
    W32_SCROLLINFO* s = &gs_vWinScroll[wi][nBar];
    // [비트] fMask는 어느 값을 바꿀지 알려 준다 : 비트 0 범위(SIF_RANGE), 비트 1 쪽 크기(SIF_PAGE), 비트 2 위치(SIF_POS)
    if (lpsi->fMask & 0x0001) { s->nMin = lpsi->nMin; s->nMax = lpsi->nMax; }
    if (lpsi->fMask & 0x0002) { s->nPage = lpsi->nPage; }
    if (lpsi->fMask & 0x0004) { s->nPos = lpsi->nPos; s->nTrackPos = lpsi->nPos; }
    if (s->nPos < s->nMin) s->nPos = s->nMin;
    if (s->nMax > s->nMin && s->nPos > s->nMax) s->nPos = s->nMax;
    return s->nPos;
}
/**
 *  스크롤 막대의 범위와 위치 얻기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           nBar (int) - 스크롤 막대 종류(0 가로, 1 세로, 2 스크롤 컨트롤)
 *           lpsi (W32_SCROLLINFO*) - 원하는 항목(fMask)을 넣으면 값이 채워진다
 *  출력   : lpsi (W32_SCROLLINFO*) - 원하는 항목(fMask)을 넣으면 값이 채워진다
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetScrollInfo()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : hwnd_to_idx()
 */
static W32_BOOL WIN32_ABI w32_GetScrollInfo(W32_HWND hwnd, int nBar, W32_SCROLLINFO* lpsi)
{
    int wi = hwnd_to_idx(hwnd);
    if (wi < 0 || !lpsi || (nBar != 0 && nBar != 1)) return 0;
    W32_SCROLLINFO* s = &gs_vWinScroll[wi][nBar];
    // [비트] fMask는 어느 값을 원하는지 알려 준다 : 비트 0 범위, 비트 1 쪽 크기, 비트 2 위치, 비트 4 끌고 있는 위치(SIF_TRACKPOS)
    if (lpsi->fMask & 0x0001) { lpsi->nMin = s->nMin; lpsi->nMax = s->nMax; }
    if (lpsi->fMask & 0x0002) { lpsi->nPage = s->nPage; }
    if (lpsi->fMask & 0x0004) { lpsi->nPos = s->nPos; }
    if (lpsi->fMask & 0x0010) { lpsi->nTrackPos = s->nTrackPos; }
    return 1;
}
/**
 *  스크롤 막대의 범위 바꾸기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           nBar (int) - 스크롤 막대 종류(0 가로, 1 세로, 2 스크롤 컨트롤)
 *           nMin (int) - 최솟값
 *           nMax (int) - 최댓값
 *           bRedraw (W32_BOOL) - 바로 다시 그릴지
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetScrollRange()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : memset(), w32_SetScrollInfo()
 */
static W32_BOOL WIN32_ABI w32_SetScrollRange(W32_HWND hwnd, int nBar, int nMin, int nMax, W32_BOOL bRedraw)
{
    W32_SCROLLINFO si; memset(&si, 0, sizeof(si));
    si.cbSize = sizeof(si); si.fMask = 0x0001; si.nMin = nMin; si.nMax = nMax;
    w32_SetScrollInfo(hwnd, nBar, &si, bRedraw);
    return 1;
}
/**
 *  스크롤 막대의 범위 얻기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           nBar (int) - 스크롤 막대 종류(0 가로, 1 세로, 2 스크롤 컨트롤)
 *  출력   : lpMin (int*) - 최솟값
 *           lpMax (int*) - 최댓값
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetScrollRange()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : hwnd_to_idx()
 */
static W32_BOOL WIN32_ABI w32_GetScrollRange(W32_HWND hwnd, int nBar, int* lpMin, int* lpMax)
{
    int wi = hwnd_to_idx(hwnd);
    if (wi < 0 || (nBar != 0 && nBar != 1)) return 0;
    if (lpMin) *lpMin = gs_vWinScroll[wi][nBar].nMin;
    if (lpMax) *lpMax = gs_vWinScroll[wi][nBar].nMax;
    return 1;
}
/**
 *  스크롤 막대의 위치 바꾸기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           nBar (int) - 스크롤 막대 종류(0 가로, 1 세로, 2 스크롤 컨트롤)
 *           nPos (int) - 새 위치
 *           bRedraw (W32_BOOL) - 바로 다시 그릴지
 *  반환   : int - 이전 위치
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetScrollPos()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : hwnd_to_idx(), memset(), w32_SetScrollInfo()
 */
static int WIN32_ABI w32_SetScrollPos(W32_HWND hwnd, int nBar, int nPos, W32_BOOL bRedraw)
{
    int wi = hwnd_to_idx(hwnd);
    if (wi < 0 || (nBar != 0 && nBar != 1)) return 0;
    int old = gs_vWinScroll[wi][nBar].nPos;
    W32_SCROLLINFO si; memset(&si, 0, sizeof(si));
    si.cbSize = sizeof(si); si.fMask = 0x0004; si.nPos = nPos;
    w32_SetScrollInfo(hwnd, nBar, &si, bRedraw);
    return old;
}
/**
 *  스크롤 막대의 위치 얻기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *           nBar (int) - 스크롤 막대 종류(0 가로, 1 세로, 2 스크롤 컨트롤)
 *  반환   : int - 위치
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetScrollPos()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : hwnd_to_idx()
 */
static int WIN32_ABI w32_GetScrollPos(W32_HWND hwnd, int nBar)
{
    int wi = hwnd_to_idx(hwnd);
    if (wi < 0 || (nBar != 0 && nBar != 1)) return 0;
    return gs_vWinScroll[wi][nBar].nPos;
}
/**
 *  스크롤 막대 보이기. 흉내만 낸다
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들 (받기만 하고 쓰지 않는다)
 *           wBar (int) - 막대 종류 (받기만 하고 쓰지 않는다)
 *           bShow (W32_BOOL) - 보일지 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_ShowScrollBar()
 *  등록된 표 : gs_vGuiExports
 */
static W32_BOOL WIN32_ABI w32_ShowScrollBar(W32_HWND hwnd, int wBar, W32_BOOL bShow)
{ (void)hwnd; (void)wBar; (void)bShow; return 1; }

/**
 *  두 픽셀의 색 평균을 한 번에 구하기
 *
 *  기능   : --- GDI DIB & Frame / Metrics Additions ---
 *  입력   : a (DWORD) - 첫 번째 색
 *           b (DWORD) - 두 번째 색
 *  반환   : DWORD - 평균 색
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_StretchDIBits() → w32_avg2_swar()
 *  호출하는 곳 : w32_StretchDIBits()
 */
static inline DWORD w32_avg2_swar(DWORD a, DWORD b)
{
    // [비트] 세 색 성분의 평균을 한 번에 구한다. 맨 아래 비트를 지우고 반으로 나눠 이웃 성분을 건드리지 않게 하고, 둘 다 홀수이면 1을 더한다
    return ((a & 0x00FEFEFEU) >> 1) + ((b & 0x00FEFEFEU) >> 1) + (a & b & 0x00010101U);
}

/**
 *  두 픽셀의 색을 비율대로 섞기
 *
 *  기능   : SWAR : 한 레지스터에 든 여러 값을 한 번의 곱셈과 덧셈으로 함께 계산하는 방법이다.
 *  입력   : c0 (DWORD) - 첫 번째 색
 *           c1 (DWORD) - 두 번째 색
 *           f (DWORD) - c1의 비율(0~255, 256이면 전부)
 *  반환   : DWORD - 섞은 색
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_StretchDIBits() → w32_lerp_swar()
 *  호출하는 곳 : w32_StretchDIBits()
 */
static inline DWORD w32_lerp_swar(DWORD c0, DWORD c1, DWORD f)
{
    DWORD inv = 256U - f;
    // [비트] 빨강과 파랑을 한 번에(사이에 8비트씩 비어 있어 넘쳐도 섞이지 않는다), 초록을 따로 섞는다. 0x80은 반올림이다
    DWORD rb = ((((c0 & 0x00FF00FFU) * inv) + ((c1 & 0x00FF00FFU) * f) + 0x00800080U) >> 8) & 0x00FF00FFU;
    DWORD g  = ((((c0 & 0x0000FF00U) * inv) + ((c1 & 0x0000FF00U) * f) + 0x00008000U) >> 8) & 0x0000FF00U;
    return rb | g;
}

/**
 *  메모리의 그림을 늘리거나 줄여 DC에 그리기
 *
 *  기능   : 영상, 게임, 브라우저의 그림이 모두 이 길로 나온다. 상황에 따라 빠른 방법을 고른다 :
 *             1) 32비트 그림 → 메모리 비트맵, 같은 크기 : 줄 단위로 복사
 *             2) 32비트 그림 → 메모리 비트맵, 1.5배 이상 줄임 : 픽셀마다 원본의 네 곳을 읽어 평균(글자와 선이 깨지지 않는다)
 *             3) 32비트 그림 → 메모리 비트맵, 나머지 : 이웃한 네 픽셀을 거리의 비율로 섞음(bilinear)
 *             4) 32비트 그림 → 창 : 창을 한 번만 잠그고 가장 가까운 픽셀로, 같은 원본 줄은 다시 계산하지 않고 복사
 *             5) 8, 16, 24비트 그림 : 픽셀마다 색을 바꿔 찍음
 *           높이가 양수이면 맨 아랫줄부터 저장된 그림이고, 음수이면 윗줄부터다.
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           xDest (int) - 그릴 곳의 왼쪽
 *           yDest (int) - 그릴 곳의 위
 *           dstW (int) - 그릴 너비
 *           dstH (int) - 그릴 높이
 *           xSrc (int) - 원본의 왼쪽
 *           ySrc (int) - 원본의 위
 *           srcW (int) - 원본의 너비
 *           srcH (int) - 원본의 높이
 *           lpBits (const void*) - 픽셀
 *           lpbmi (const W32_BITMAPINFO*) - 그림의 너비, 높이, 색 수, 팔레트
 *           iUsage (W32_UINT) - 팔레트의 종류 (받기만 하고 쓰지 않는다)
 *           rop (DWORD) - 섞는 방법(래스터 연산 코드) (받기만 하고 쓰지 않는다)
 *  반환   : int - 그린 원본의 줄 수. 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_StretchDIBits()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_SetDIBitsToDevice()
 *  호출하는 함수 : Win32_GetCurrentProcess(), hdc_to_idx(), memcpy(), w32_avg2_swar(), w32_lerp_swar(), GetWindowWithWindowLock(), Unlock(), UpdateScreenByWindowArea(), dc_put_pixel()
 */
static int WIN32_ABI w32_StretchDIBits(W32_HDC hdc, int xDest, int yDest, int dstW, int dstH,
                                       int xSrc, int ySrc, int srcW, int srcH,
                                       const void* lpBits, const W32_BITMAPINFO* lpbmi,
                                       W32_UINT iUsage, DWORD rop)
{
    (void)iUsage; (void)rop;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0 || !lpBits || !lpbmi || dstW <= 0 || dstH <= 0 || srcW <= 0 || srcH <= 0) return 0;
    WIN32_DC* dc = &pProc->dcs[dci];

    int bmW = lpbmi->bmiHeader.biWidth;
    int bmH = lpbmi->bmiHeader.biHeight;
    BOOL topDown = (bmH < 0);
    if (bmH < 0) bmH = -bmH;
    int bpp = lpbmi->bmiHeader.biBitCount;
    if (bmW <= 0 || bmH <= 0 || (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32)) return 0;

    int stride = ((bmW * bpp + 31) / 32) * 4;
    const BYTE* bits = (const BYTE*)lpBits;
    const DWORD* pal = (const DWORD*)((const BYTE*)lpbmi + lpbmi->bmiHeader.biSize);
    BOOL isRgb565 = (bpp == 16 && lpbmi->bmiHeader.biCompression == 3 && pal[0] == 0xF800);

    /* High-quality 32-bit BGRA -> MemDC direct row blit:
     * 1) 1:1 exact pixel copy when src == dst
     * 2) 4-tap SWAR supersampled box filter when downscaling >= 1.5x (crisp, zero grass/edge aliasing)
     * 3) Centered 2x2 SWAR bilinear interpolation for mild downscale / upscale */
    if (dc->isMemDC && bpp == 32 && dc->bitmapIdx >= 0 && dc->bitmapIdx < WIN32_MAX_BITMAPS)
    {
        WIN32_BITMAP* bm = &pProc->bitmaps[dc->bitmapIdx];
        if (!bm->used || !bm->pixels) return 0;
        int dyStart = (yDest < 0) ? -yDest : 0;
        int dyEnd = (yDest + dstH > bm->h) ? (bm->h - yDest) : dstH;
        int dxStart = (xDest < 0) ? -xDest : 0;
        int dxEnd = (xDest + dstW > bm->w) ? (bm->w - xDest) : dstW;
        if (dyStart >= dyEnd || dxStart >= dxEnd) return srcH;

        int maxSx = bmW - 1;
        int maxSy = bmH - 1;

        if (dstW == srcW && dstH == srcH)
        {
            for (int dy = dyStart; dy < dyEnd; dy++)
            {
                int sy = ySrc + dy;
                if ((unsigned)sy >= (unsigned)bmH) continue;
                int rowIdx = topDown ? sy : (bmH - 1 - sy);
                const DWORD* srcRow = (const DWORD*)(bits + (QWORD)rowIdx * (QWORD)stride);
                COLOR* dstRow = bm->pixels + (QWORD)(yDest + dy) * (QWORD)bm->w;
                if (xSrc + dxStart >= 0 && xSrc + dxEnd <= bmW)
                {
                    memcpy(dstRow + xDest + dxStart, srcRow + xSrc + dxStart, (QWORD)(dxEnd - dxStart) * 4);
                }
                else
                {
                    for (int dx = dxStart; dx < dxEnd; dx++)
                    {
                        int sx = xSrc + dx;
                        if ((unsigned)sx < (unsigned)bmW)
                            // [비트] 위 8비트(투명도)를 지우고 색 24비트만 쓴다
                            dstRow[xDest + dx] = srcRow[sx] & 0x00FFFFFFU;
                    }
                }
            }
            return srcH;
        }

        if (srcW * 2 >= dstW * 3 || srcH * 2 >= dstH * 3)
        {
            /* 4-tap supersampled box downscaler (samples at 0.25 and 0.75 of each dst pixel's src footprint) */
            // [비트] 16.16 고정 소수점 : 위쪽은 정수, 아래 16비트는 소수. 목적지 한 픽셀마다 원본이 얼마나 나아가는지를 구한다
            QWORD xStep = ((QWORD)srcW << 16) / (QWORD)dstW;
            QWORD yStep = ((QWORD)srcH << 16) / (QWORD)dstH;
            // [비트] 한 걸음의 1/4 지점(>> 2)과 3/4 지점(1/4 + 1/2)에서 원본을 읽는다
            QWORD xQ1 = xStep >> 2;
            QWORD xQ3 = xQ1 + (xStep >> 1);
            QWORD yQ1 = yStep >> 2;
            QWORD yQ3 = yQ1 + (yStep >> 1);
            QWORD uBaseStart = (QWORD)dxStart * xStep;

            for (int dy = dyStart; dy < dyEnd; dy++)
            {
                QWORD vBase = (QWORD)dy * yStep;
                // [비트] 아래 16비트(소수)를 버리고 원본의 줄 번호를 얻는다
                int sy0 = ySrc + (int)((vBase + yQ1) >> 16);
                int sy1 = ySrc + (int)((vBase + yQ3) >> 16);
                if (sy0 < 0) sy0 = 0;
                else if (sy0 > maxSy) sy0 = maxSy;
                if (sy1 < 0) sy1 = 0;
                else if (sy1 > maxSy) sy1 = maxSy;

                int r0 = topDown ? sy0 : (bmH - 1 - sy0);
                int r1 = topDown ? sy1 : (bmH - 1 - sy1);
                const DWORD* srcRow0 = (const DWORD*)(bits + (QWORD)r0 * (QWORD)stride);
                const DWORD* srcRow1 = (const DWORD*)(bits + (QWORD)r1 * (QWORD)stride);
                COLOR* dstRow = bm->pixels + (QWORD)(yDest + dy) * (QWORD)bm->w;

                QWORD uBase = uBaseStart;
                for (int dx = dxStart; dx < dxEnd; dx++)
                {
                    // [비트] 비트 16 위쪽만 꺼낸다
                    int sx0 = xSrc + (int)((uBase + xQ1) >> 16);
                    int sx1 = xSrc + (int)((uBase + xQ3) >> 16);
                    uBase += xStep;
                    if (sx0 < 0) sx0 = 0;
                    else if (sx0 > maxSx) sx0 = maxSx;
                    if (sx1 < 0) sx1 = 0;
                    else if (sx1 > maxSx) sx1 = maxSx;

                    // [비트] 아래 24비트만 쓴다
                    DWORD topAvg = w32_avg2_swar(srcRow0[sx0] & 0x00FFFFFFU, srcRow0[sx1] & 0x00FFFFFFU);
                    DWORD botAvg = w32_avg2_swar(srcRow1[sx0] & 0x00FFFFFFU, srcRow1[sx1] & 0x00FFFFFFU);
                    dstRow[xDest + dx] = w32_avg2_swar(topAvg, botAvg);
                }
            }
            return srcH;
        }

        /* Centered-pixel 2x2 SWAR Bilinear Filter for smooth scaling (branchless interior 32-bit fixed point) */
        // [비트] 비트 16부터의 자리로 올린다
        long long xStep = ((long long)srcW << 16) / (long long)dstW;
        long long yStep = ((long long)srcH << 16) / (long long)dstH;
        // [비트] 픽셀의 가운데끼리 맞추려고 반 걸음을 더하고 0.5(32768)를 뺀다
        long long uStart = ((long long)dxStart * xStep) + (xStep >> 1) - 32768LL;

        int dxLeftEnd = dxStart;
        {
            long long uT = uStart;
            // [비트] 비트 16 위쪽만 꺼낸다
            while (dxLeftEnd < dxEnd && (xSrc + (int)(uT >> 16)) < 0)
            {
                uT += xStep;
                dxLeftEnd++;
            }
        }
        int dxFastEnd = dxEnd;
        while (dxFastEnd > dxLeftEnd)
        {
            long long uLast = uStart + (long long)(dxFastEnd - 1 - dxStart) * xStep;
            if ((xSrc + (int)(uLast >> 16)) < maxSx) break;
            dxFastEnd--;
        }

        for (int dy = dyStart; dy < dyEnd; dy++)
        {
            // [비트] 1비트 내린다 (2로 나눈 몫)
            long long vPos = ((long long)dy * yStep) + (yStep >> 1) - 32768LL;
            // [비트] 위쪽은 줄 번호, 비트 8~15는 다음 줄과 섞는 비율(0~255)이다
            int sy0 = ySrc + (int)(vPos >> 16);
            DWORD fy = (DWORD)((vPos >> 8) & 0xFF);
            if (vPos < 0) { sy0 = ySrc; fy = 0; }
            int sy1 = sy0 + 1;
            if (sy0 < 0) { sy0 = 0; fy = 0; }
            else if (sy0 >= maxSy) { sy0 = maxSy; sy1 = maxSy; fy = 0; }
            if (sy1 > maxSy) sy1 = maxSy;

            int r0 = topDown ? sy0 : (bmH - 1 - sy0);
            int r1 = topDown ? sy1 : (bmH - 1 - sy1);
            const DWORD* srcRow0 = (const DWORD*)(bits + (QWORD)r0 * (QWORD)stride);
            const DWORD* srcRow1 = (const DWORD*)(bits + (QWORD)r1 * (QWORD)stride);
            COLOR* dstRow = bm->pixels + (QWORD)(yDest + dy) * (QWORD)bm->w;

            long long uPos = uStart;
            int dx = dxStart;
            for (; dx < dxLeftEnd; dx++)
            {
                uPos += xStep;
                // [비트] 아래 24비트만 쓴다
                DWORD c0 = srcRow0[0] & 0x00FFFFFFU;
                DWORD c1 = srcRow1[0] & 0x00FFFFFFU;
                dstRow[xDest + dx] = w32_lerp_swar(c0, c1, fy);
            }
            if (dx < dxFastEnd && xSrc >= 0 && uPos >= 0)
            {
                // [비트] 비트 16부터의 자리로 올린다
                DWORD u32 = (DWORD)uPos + ((DWORD)xSrc << 16);
                DWORD xS32 = (DWORD)xStep;
                for (; dx < dxFastEnd; dx++)
                {
                    // [비트] 위 16비트는 픽셀 번호, 비트 8~15는 오른쪽 픽셀과 섞는 비율이다
                    int sx0 = (int)(u32 >> 16);
                    DWORD fx = (u32 >> 8) & 0xFFU;
                    u32 += xS32;
                    DWORD p00 = srcRow0[sx0], p01 = srcRow0[sx0 + 1];
                    DWORD p10 = srcRow1[sx0], p11 = srcRow1[sx0 + 1];
                    DWORD c0 = w32_lerp_swar(p00, p01, fx);
                    DWORD c1 = w32_lerp_swar(p10, p11, fx);
                    // [비트] 아래 24비트만 쓴다
                    dstRow[xDest + dx] = w32_lerp_swar(c0, c1, fy) & 0x00FFFFFFU;
                }
                uPos = (long long)u32 - ((long long)xSrc << 16);
            }
            for (; dx < dxEnd; dx++)
            {
                // [비트] 비트 16 위쪽만 꺼낸다
                int sx0 = xSrc + (int)(uPos >> 16);
                // [비트] 비트 15~8을 꺼낸다
                DWORD fx = (DWORD)((uPos >> 8) & 0xFF);
                uPos += xStep;
                if (sx0 < 0) { sx0 = 0; fx = 0; }
                int sx1 = sx0 + 1;
                if (sx0 >= maxSx) { sx0 = maxSx; sx1 = maxSx; fx = 0; }
                if (sx1 > maxSx) sx1 = maxSx;

                DWORD c0 = w32_lerp_swar(srcRow0[sx0] & 0x00FFFFFFU, srcRow0[sx1] & 0x00FFFFFFU, fx);
                DWORD c1 = w32_lerp_swar(srcRow1[sx0] & 0x00FFFFFFU, srcRow1[sx1] & 0x00FFFFFFU, fx);
                dstRow[xDest + dx] = w32_lerp_swar(c0, c1, fy);
            }
        }
        return srcH;
    }

    /* Fast direct-to-window 32-bit BGRA StretchDIBits: lock window ONCE per frame,
     * reuse scaled rows vertically when sy == prevSy, and step interior pixels with
     * 32-bit 16.16 fixed-point math (no per-pixel lock/divide/bounds check!). */
    if (!dc->isMemDC && bpp == 32 && dc->winIdx >= 0 && dc->winIdx < WIN32_MAX_WINDOWS)
    {
        WIN32_WINDOW* pWin = &pProc->windows[dc->winIdx];
        if (!pWin->used || pWin->jgWinId == WINDOW_INVALIDID) return 0;
        WINDOW* pstWindow = GetWindowWithWindowLock(pWin->jgWinId);
        if (pstWindow && pstWindow->pstWindowBuffer)
        {
            int winW = pstWindow->stArea.iX2 - pstWindow->stArea.iX1 + 1;
            int winH = pstWindow->stArea.iY2 - pstWindow->stArea.iY1 + 1;
            int baseY = WINDOW_TITLEBAR_HEIGHT + yDest;
            int dyStart = (baseY < 0) ? -baseY : 0;
            int dyEnd = (baseY + dstH > winH) ? (winH - baseY) : dstH;
            int dxStart = (xDest < 0) ? -xDest : 0;
            int dxEnd = (xDest + dstW > winW) ? (winW - xDest) : dstW;
            if (dyStart < dyEnd && dxStart < dxEnd)
            {
                // [비트] 16.16 고정 소수점으로 목적지 한 픽셀마다 원본이 나아가는 거리를 구한다
                QWORD xStep64 = ((QWORD)srcW << 16) / (QWORD)dstW;
                QWORD yStep64 = ((QWORD)srcH << 16) / (QWORD)dstH;
                QWORD v = (QWORD)dyStart * yStep64;
                QWORD uStart64 = (QWORD)dxStart * xStep64;
                QWORD uEnd64 = (QWORD)dxEnd * xStep64;
                BOOL exact1to1 = (dstW == srcW && xSrc + dxStart >= 0 && xSrc + dxEnd <= bmW);
                BOOL fastX = (!exact1to1 && srcW > 0 && dstW > 0 &&
                              xSrc >= 0 &&
                              // [비트] 비트 16 위쪽만 꺼낸다
                              xSrc + (int)(((QWORD)(dxEnd - 1) * xStep64) >> 16) < bmW &&
                              xStep64 < 0x10000000ULL &&
                              uStart64 < 0x80000000ULL &&
                              uEnd64 < 0xF0000000ULL);
                DWORD xStep32 = (DWORD)xStep64;
                DWORD uStart32 = (DWORD)uStart64;
                int prevSy = -1;
                const COLOR* prevDstRow = NULL;
                int copyBytes = (dxEnd - dxStart) * 4;
                for (int dy = dyStart; dy < dyEnd; dy++)
                {
                    int sy = ySrc + (int)(v >> 16);
                    v += yStep64;
                    if ((unsigned)sy >= (unsigned)bmH) continue;
                    COLOR* dstRow = pstWindow->pstWindowBuffer + (QWORD)(baseY + dy) * (QWORD)winW + xDest;
                    if (sy == prevSy && prevDstRow)
                    {
                        memcpy(dstRow + dxStart, prevDstRow + dxStart, copyBytes);
                        continue;
                    }
                    int rowIdx = topDown ? sy : (bmH - 1 - sy);
                    const DWORD* srcRow = (const DWORD*)(bits + (QWORD)rowIdx * (QWORD)stride);
                    if (exact1to1)
                    {
                        memcpy(dstRow + dxStart, srcRow + xSrc + dxStart, copyBytes);
                        prevSy = sy;
                        prevDstRow = dstRow;
                    }
                    else if (fastX)
                    {
                        const DWORD* srcBase = srcRow + xSrc;
                        DWORD u = uStart32;
                        int dx = dxStart;
                        /* Align first pixel if odd, then write 2 pixels per 64-bit store */
                        // [비트] 주소의 아래 3비트가 0이 될 때까지(8바이트 경계) 한 픽셀씩 쓴다
                        if (dx < dxEnd && (((QWORD)(dstRow + dx)) & 7ULL))
                        {
                            dstRow[dx++] = srcBase[u >> 16] & 0x00FFFFFFU;
                            u += xStep32;
                        }
                        QWORD* dstQ = (QWORD*)(dstRow + dx);
                        // [비트] 두 픽셀씩 묶는다. 두 픽셀을 64비트 하나로 합쳐 한 번에 쓴다(아래 32비트가 왼쪽 픽셀)
                        int pairs = (dxEnd - dx) >> 1;
                        for (int p = 0; p < pairs; p++)
                        {
                            QWORD p0 = (QWORD)(srcBase[u >> 16] & 0x00FFFFFFU);
                            u += xStep32;
                            // [비트] 아래 24비트만 쓴다, 비트 16 위쪽만 꺼낸다
                            QWORD p1 = (QWORD)(srcBase[u >> 16] & 0x00FFFFFFU);
                            u += xStep32;
                            // [비트] 비트를 나누어 하나로 합친다: 비트 32부터 p1, 비트 0부터 p0
                            dstQ[p] = p0 | (p1 << 32);
                        }
                        // [비트] 1비트 올린다 (2를 곱한 값)
                        dx += pairs << 1;
                        if (dx < dxEnd)
                            dstRow[dx] = srcBase[u >> 16] & 0x00FFFFFFU;
                        prevSy = sy;
                        prevDstRow = dstRow;
                    }
                    else
                    {
                        QWORD u = uStart64;
                        for (int dx = dxStart; dx < dxEnd; dx++)
                        {
                            // [비트] 비트 16 위쪽만 꺼낸다
                            int sx = xSrc + (int)(u >> 16);
                            u += xStep64;
                            if ((unsigned)sx < (unsigned)bmW)
                                // [비트] 아래 24비트만 쓴다
                                dstRow[dx] = srcRow[sx] & 0x00FFFFFFU;
                        }
                    }
                }
                Unlock(&pstWindow->stLock);
                RECT dirtyArea;
                dirtyArea.iX1 = xDest + dxStart;
                dirtyArea.iY1 = baseY + dyStart;
                dirtyArea.iX2 = xDest + dxEnd - 1;
                dirtyArea.iY2 = baseY + dyEnd - 1;
                UpdateScreenByWindowArea(pWin->jgWinId, &dirtyArea);
                return srcH;
            }
            Unlock(&pstWindow->stLock);
            return srcH;
        }
        if (pstWindow) Unlock(&pstWindow->stLock);
    }

    for (int dy = 0; dy < dstH; dy++)
    {
        int sy = ySrc + (dy * srcH) / dstH;
        if (sy < 0 || sy >= bmH) continue;
        int rowIdx = topDown ? sy : (bmH - 1 - sy);
        const BYTE* row = bits + (QWORD)rowIdx * (QWORD)stride;
        for (int dx = 0; dx < dstW; dx++)
        {
            int sx = xSrc + (dx * srcW) / dstW;
            if (sx < 0 || sx >= bmW) continue;
            COLOR col = 0;
            if (bpp == 32)
            {
                const BYTE* p = row + sx * 4;
                col = RGB(p[2], p[1], p[0]);
            }
            else if (bpp == 24)
            {
                const BYTE* p = row + sx * 3;
                col = RGB(p[2], p[1], p[0]);
            }
            else if (bpp == 16)
            {
                WORD px = ((const WORD*)row)[sx];
                if (isRgb565)
                {
                    // [비트] RGB565 : 비트 11~15 빨강, 5~10 초록, 0~4 파랑
                    BYTE r5 = (BYTE)((px >> 11) & 0x1F);
                    BYTE g6 = (BYTE)((px >> 5)  & 0x3F);
                    BYTE b5 = (BYTE)(px & 0x1F);
                    // [비트] 5비트를 8비트로 늘린다. 위쪽에 놓고, 빈 아래쪽에는 자기의 위 비트를 다시 넣어 0x1F가 0xFF가 되게 한다
                    col = RGB((r5 << 3) | (r5 >> 2), (g6 << 2) | (g6 >> 4), (b5 << 3) | (b5 >> 2));
                }
                else
                {
                    // [비트] RGB555 : 비트 10~14 빨강, 5~9 초록, 0~4 파랑
                    BYTE r5 = (BYTE)((px >> 10) & 0x1F);
                    BYTE g5 = (BYTE)((px >> 5)  & 0x1F);
                    BYTE b5 = (BYTE)(px & 0x1F);
                    col = RGB((r5 << 3) | (r5 >> 2), (g5 << 3) | (g5 >> 2), (b5 << 3) | (b5 >> 2));
                }
            }
            else if (bpp == 8)
            {
                DWORD pe = pal[row[sx]];
                // [비트] 팔레트의 색(0x00RRGGBB)을 성분으로 나눈다
                col = RGB((pe >> 16) & 0xFF, (pe >> 8) & 0xFF, pe & 0xFF);
            }
            dc_put_pixel(pProc, dc, xDest + dx, yDest + dy, col);
        }
    }
    return srcH;
}

/**
 *  메모리의 그림을 같은 크기로 DC에 그리기
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           xDest (int) - 그릴 곳의 왼쪽
 *           yDest (int) - 그릴 곳의 위
 *           w (DWORD) - 너비
 *           h (DWORD) - 높이
 *           xSrc (int) - 원본의 왼쪽
 *           ySrc (int) - 원본의 위
 *           startScan (W32_UINT) - 첫 줄 번호 (받기만 하고 쓰지 않는다)
 *           cLines (W32_UINT) - 줄 수 (받기만 하고 쓰지 않는다)
 *           lpvBits (const void*) - 픽셀
 *           lpbmi (const W32_BITMAPINFO*) - 그림의 정보
 *           colUse (W32_UINT) - 팔레트의 종류
 *  반환   : int - 그린 줄 수. 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetDIBitsToDevice()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : w32_StretchDIBits()
 */
static int WIN32_ABI w32_SetDIBitsToDevice(W32_HDC hdc, int xDest, int yDest, DWORD w, DWORD h,
                                           int xSrc, int ySrc, W32_UINT startScan, W32_UINT cLines,
                                           const void* lpvBits, const W32_BITMAPINFO* lpbmi, W32_UINT colUse)
{
    (void)startScan; (void)cLines;
    return w32_StretchDIBits(hdc, xDest, yDest, (int)w, (int)h, xSrc, ySrc, (int)w, (int)h, lpvBits, lpbmi, colUse, 0);
}

/**
 *  붓의 색으로 사각형 테두리 그리기(굵기 1)
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           lprc (const W32_RECT*) - 사각형
 *           hbr (W32_HBRUSH) - 붓 핸들. 0~31이면 시스템 색 번호 + 1
 *  반환   : int - 성공하면 1
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_FrameRect()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 곳 : w32_DrawFocusRect()
 *  호출하는 함수 : Win32_GetCurrentProcess(), hdc_to_idx(), Win32_ColorRefToJG(), resolve_brush_color(), dc_draw_line()
 */
static int WIN32_ABI w32_FrameRect(W32_HDC hdc, const W32_RECT* lprc, W32_HBRUSH hbr)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0 || !lprc) return 0;
    COLOR col = Win32_ColorRefToJG(resolve_brush_color(pProc, hbr, pProc->dcs[dci].brushColor));
    WIN32_DC* dc = &pProc->dcs[dci];
    dc_draw_line(pProc, dc, lprc->left, lprc->top, lprc->right - 1, lprc->top, col, 1);
    dc_draw_line(pProc, dc, lprc->left, lprc->bottom - 1, lprc->right - 1, lprc->bottom - 1, col, 1);
    dc_draw_line(pProc, dc, lprc->left, lprc->top, lprc->left, lprc->bottom - 1, col, 1);
    dc_draw_line(pProc, dc, lprc->right - 1, lprc->top, lprc->right - 1, lprc->bottom - 1, col, 1);
    return 1;
}

/**
 *  튀어나오거나 들어가 보이는 테두리 그리기
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           qrc (W32_RECT*) - 사각형
 *           edge (W32_UINT) - 테두리의 종류 비트
 *           grfFlags (W32_UINT) - 어느 쪽을 그릴지 (받기만 하고 쓰지 않는다)
 *  출력   : qrc (W32_RECT*) - 사각형
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_DrawEdge()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), hdc_to_idx(), dc_draw_line()
 */
static W32_BOOL WIN32_ABI w32_DrawEdge(W32_HDC hdc, W32_RECT* qrc, W32_UINT edge, W32_UINT grfFlags)
{
    (void)grfFlags;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0 || !qrc) return 0;
    WIN32_DC* dc = &pProc->dcs[dci];
    // [비트] 비트 1(BDR_SUNKENOUTER)이나 비트 3(BDR_SUNKENINNER)이 켜져 있으면 들어가 보이는 테두리다
    BOOL sunken = (edge & 0x000A) ? TRUE : FALSE;
    COLOR tl = sunken ? RGB(100, 108, 120) : RGB(242, 246, 252);
    COLOR br = sunken ? RGB(242, 246, 252) : RGB(100, 108, 120);
    dc_draw_line(pProc, dc, qrc->left, qrc->top, qrc->right - 1, qrc->top, tl, 1);
    dc_draw_line(pProc, dc, qrc->left, qrc->top, qrc->left, qrc->bottom - 1, tl, 1);
    dc_draw_line(pProc, dc, qrc->left, qrc->bottom - 1, qrc->right - 1, qrc->bottom - 1, br, 1);
    dc_draw_line(pProc, dc, qrc->right - 1, qrc->top, qrc->right - 1, qrc->bottom - 1, br, 1);
    return 1;
}

/**
 *  선택된 곳을 알리는 테두리 그리기. 회색 실선으로 그린다
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           lprc (const W32_RECT*) - 사각형
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_DrawFocusRect()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : w32_FrameRect()
 */
static W32_BOOL WIN32_ABI w32_DrawFocusRect(W32_HDC hdc, const W32_RECT* lprc)
{
    return w32_FrameRect(hdc, lprc, (W32_HBRUSH)(H_STOCK_BASE + W32_GRAY_BRUSH)) ? 1 : 0;
}

/**
 *  사각형의 색 뒤집기. 여기서는 회색으로 채운다
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           lprc (const W32_RECT*) - 사각형
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_InvertRect()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : w32_FillRect()
 */
static W32_BOOL WIN32_ABI w32_InvertRect(W32_HDC hdc, const W32_RECT* lprc)
{
    return w32_FillRect(hdc, lprc, (W32_HBRUSH)(H_STOCK_BASE + W32_GRAY_BRUSH)) ? 1 : 0;
}

/**
 *  늘려 그릴 때의 방법 정하기. 기억하지 않는다
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들 (받기만 하고 쓰지 않는다)
 *           mode (int) - 방법
 *  반환   : int - mode 그대로
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetStretchBltMode()
 *  등록된 표 : gs_vGuiExports
 */
static int WIN32_ABI w32_SetStretchBltMode(W32_HDC hdc, int mode) { (void)hdc; return mode; }

/**
 *  화면 장치의 성질 얻기
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들 (받기만 하고 쓰지 않는다)
 *           index (int) - 8 너비, 10 높이, 12 픽셀당 비트 수(32), 88/90 인치당 픽셀 수(96)
 *  반환   : int - 값. 모르는 번호이면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetDeviceCaps()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : GetScreenArea(), GetRectangleWidth(), GetRectangleHeight()
 */
static int WIN32_ABI w32_GetDeviceCaps(W32_HDC hdc, int index)
{
    (void)hdc;
    RECT r; GetScreenArea(&r);
    if (index == 8)  return GetRectangleWidth(&r);  // HORZRES
    if (index == 10) return GetRectangleHeight(&r); // VERTRES
    if (index == 12) return 32;                     // BITSPIXEL
    if (index == 14) return 1;                      // PLANES
    if (index == 88 || index == 90) return 96;      // LOGPIXELSX / Y
    return 0;
}

typedef struct {
    int tmHeight, tmAscent, tmDescent, tmInternalLeading, tmExternalLeading;
    int tmAveCharWidth, tmMaxCharWidth, tmWeight, tmOverhang;
    int tmDigitizedAspectX, tmDigitizedAspectY;
    BYTE tmFirstChar, tmLastChar, tmDefaultChar, tmBreakChar;
    BYTE tmItalic, tmUnderlined, tmStruckOut, tmPitchAndFamily, tmCharSet;
} W32_TEXTMETRICA;

/**
 *  글꼴의 크기 얻기. 글꼴이 하나라 늘 같은 값이다
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들 (받기만 하고 쓰지 않는다)
 *  출력   : lptm (W32_TEXTMETRICA*) - 높이, 기준선, 평균 너비 등
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetTextMetricsA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : memset()
 */
static W32_BOOL WIN32_ABI w32_GetTextMetricsA(W32_HDC hdc, W32_TEXTMETRICA* lptm)
{
    (void)hdc;
    if (!lptm) return 0;
    memset(lptm, 0, sizeof(W32_TEXTMETRICA));
    lptm->tmHeight = FONT_ENGLISHHEIGHT;
    lptm->tmAscent = 13;
    lptm->tmDescent = 3;
    lptm->tmAveCharWidth = FONT_ENGLISHWIDTH;
    lptm->tmMaxCharWidth = FONT_ENGLISHWIDTH;
    lptm->tmWeight = 400;
    lptm->tmFirstChar = 32;
    lptm->tmLastChar = 126;
    return 1;
}

/**
 *  있는 창인지 묻기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *  반환   : W32_BOOL - 있으면 1
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_IsWindow()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), Win32_GetWindowByHwnd()
 */
static W32_BOOL WIN32_ABI w32_IsWindow(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    return Win32_GetWindowByHwnd(pProc, hwnd) ? 1 : 0;
}
/**
 *  창이 보이는지 묻기. 여기서는 있기만 하면 1이다
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *  반환   : W32_BOOL - 있으면 1
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_IsWindowVisible()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), Win32_GetWindowByHwnd()
 */
static W32_BOOL WIN32_ABI w32_IsWindowVisible(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    return (pWin && pWin->used) ? 1 : 0;
}
/**
 *  창이 최소화됐는지 묻기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *  반환   : W32_BOOL - 최소화됐으면 1
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_IsIconic()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), Win32_GetWindowByHwnd(), GetWindow()
 */
static W32_BOOL WIN32_ABI w32_IsIconic(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    if (!pWin || pWin->jgWinId == WINDOW_INVALIDID) return 0;
    WINDOW* w = GetWindow(pWin->jgWinId);
    // [비트] WINDOW_FLAGS_MINIMIZED 표시가 있는지 확인한다
    return (w && (w->dwFlags & WINDOW_FLAGS_MINIMIZED)) ? 1 : 0;
}
/**
 *  창이 최대화됐는지 묻기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *  반환   : W32_BOOL - 최대화됐으면 1
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_IsZoomed()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), Win32_GetWindowByHwnd(), GetWindow()
 */
static W32_BOOL WIN32_ABI w32_IsZoomed(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    if (!pWin || pWin->jgWinId == WINDOW_INVALIDID) return 0;
    WINDOW* w = GetWindow(pWin->jgWinId);
    // [비트] WINDOW_FLAGS_MAXIMIZED 표시가 있는지 확인한다
    return (w && (w->dwFlags & WINDOW_FLAGS_MAXIMIZED)) ? 1 : 0;
}
/**
 *  창을 맨 앞으로 가져오기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_BringWindowToTop()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : w32_SetForegroundWindow()
 */
static W32_BOOL WIN32_ABI w32_BringWindowToTop(W32_HWND hwnd) { return w32_SetForegroundWindow(hwnd); }
/**
 *  더블 클릭으로 보는 시간 얻기(설정 앱의 값)
 *
 *  입력   : 없음
 *  반환   : DWORD - 밀리초
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetDoubleClickTime()
 *  등록된 표 : gs_vGuiExports
 */
static DWORD WIN32_ABI w32_GetDoubleClickTime(void) { return (DWORD)g_stUserSettings.iDoubleClickMs; }
/**
 *  시스템 색 얻기
 *
 *  입력   : nIndex (int) - 5 창 배경, 8 창 글자, 13 선택 배경, 14 선택 글자, 15 버튼
 *  반환   : DWORD - 색(0x00BBGGRR)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetSysColor()
 *  등록된 표 : gs_vGuiExports
 */
static DWORD WIN32_ABI w32_GetSysColor(int nIndex)
{
    if (nIndex == 5)  return 0x00FFFFFF; // COLOR_WINDOW
    if (nIndex == 8)  return 0x00000000; // COLOR_WINDOWTEXT
    if (nIndex == 15) return 0x00F0F0F0; // COLOR_BTNFACE
    if (nIndex == 13) return 0x00D77800; // COLOR_HIGHLIGHT
    if (nIndex == 14) return 0x00FFFFFF; // COLOR_HIGHLIGHTTEXT
    return 0x00E0E0E0;
}
/**
 *  시스템 색의 붓 얻기
 *
 *  입력   : nIndex (int) - 색 번호
 *  반환   : W32_HBRUSH - 붓 핸들
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetSysColorBrush()
 *  등록된 표 : gs_vGuiExports
 */
static W32_HBRUSH WIN32_ABI w32_GetSysColorBrush(int nIndex)
{
    if (nIndex == 5) return (W32_HBRUSH)(H_STOCK_BASE + W32_WHITE_BRUSH);
    return (W32_HBRUSH)(H_STOCK_BASE + W32_LTGRAY_BRUSH);
}
/**
 *  시스템 설정 읽기나 바꾸기
 *
 *  기능   : 48(SPI_GETWORKAREA, 작업 표시줄을 뺀 화면)만 처리한다. 나머지는 성공했다고만 답한다.
 *  입력   : uiAction (W32_UINT) - 항목 번호
 *           uiParam (W32_UINT) - 항목마다 다른 값 (받기만 하고 쓰지 않는다)
 *           fWinIni (W32_UINT) - 저장할지 (받기만 하고 쓰지 않는다)
 *  출력   : pvParam (void*) - 결과
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SystemParametersInfoA()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : GetScreenArea(), GetRectangleWidth(), GetRectangleHeight()
 */
static W32_BOOL WIN32_ABI w32_SystemParametersInfoA(W32_UINT uiAction, W32_UINT uiParam, void* pvParam, W32_UINT fWinIni)
{
    (void)uiParam; (void)fWinIni;
    if (uiAction == 48 && pvParam) // SPI_GETWORKAREA
    {
        RECT r; GetScreenArea(&r);
        W32_RECT* wr = (W32_RECT*)pvParam;
        wr->left = 0; wr->top = 0;
        wr->right = GetRectangleWidth(&r);
        wr->bottom = GetRectangleHeight(&r) - 31;
        return 1;
    }
    return 1;
}

/**
 *  창 종류 등록 지우기. 흉내만 낸다
 *
 *  입력   : cls (const char*) - 창 종류의 이름 (받기만 하고 쓰지 않는다)
 *           inst (W32_HINSTANCE) - 프로그램의 인스턴스 핸들 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_UnregisterClassA()
 *  등록된 표 : gs_vGuiExports
 */
static W32_BOOL WIN32_ABI w32_UnregisterClassA(const char* cls, W32_HINSTANCE inst)
{ (void)cls; (void)inst; return 1; }
/**
 *  창 종류 등록 지우기(UTF-16). 흉내만 낸다
 *
 *  입력   : clsW (const W32_WCHAR*) - 창 종류의 이름 (받기만 하고 쓰지 않는다)
 *           inst (W32_HINSTANCE) - 프로그램의 인스턴스 핸들 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_UnregisterClassW()
 *  등록된 표 : gs_vGuiExports
 */
static W32_BOOL WIN32_ABI w32_UnregisterClassW(const W32_WCHAR* clsW, W32_HINSTANCE inst)
{ (void)clsW; (void)inst; return 1; }
/**
 *  사각형 안에 글자 그리기(확장, UTF-16)
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들
 *           txtW (W32_WCHAR*) - 글자
 *           cch (int) - 글자 수. 음수이면 0으로 끝나는 글자
 *           rc (W32_RECT*) - 그릴 곳
 *           fmt (W32_UINT) - 맞추는 방법 비트(DT_…)
 *           dtp (void*) - 탭과 여백 설정 (받기만 하고 쓰지 않는다)
 *  출력   : rc (W32_RECT*) - 그릴 곳
 *  반환   : int - 글자의 전체 높이
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_DrawTextExW()
 *  등록된 표 : gs_vGuiExports
 *  호출하는 함수 : w32_DrawTextW()
 */
static int WIN32_ABI w32_DrawTextExW(W32_HDC hdc, W32_WCHAR* txtW, int cch, W32_RECT* rc, W32_UINT fmt, void* dtp)
{ (void)dtp; return w32_DrawTextW(hdc, txtW, cch, rc, fmt); }
/**
 *  창이 있는 모니터 얻기
 *
 *  입력   : hwnd (W32_HWND) - 창 핸들 (받기만 하고 쓰지 않는다)
 *           flags (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *  반환   : W32_HANDLE - 모니터 핸들(하나뿐이다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_MonitorFromWindow()
 *  등록된 표 : gs_vGuiExports
 */
static W32_HANDLE WIN32_ABI w32_MonitorFromWindow(W32_HWND hwnd, DWORD flags)
{ (void)hwnd; (void)flags; return (W32_HANDLE)0x1001ULL; }
/**
 *  글꼴 파일 더하기. 흉내만 낸다
 *
 *  입력   : p (const W32_WCHAR*) - 글꼴 파일의 경로 (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           res (void*) - 예약된 인자 (받기만 하고 쓰지 않는다)
 *  반환   : int - 항상 1
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_AddFontResourceExW()
 *  등록된 표 : gs_vGuiExports
 */
static int WIN32_ABI w32_AddFontResourceExW(const W32_WCHAR* p, DWORD fl, void* res)
{ (void)p; (void)fl; (void)res; return 1; }
/**
 *  글꼴 파일 빼기. 흉내만 낸다
 *
 *  입력   : p (const W32_WCHAR*) - 글꼴 파일의 경로 (받기만 하고 쓰지 않는다)
 *           fl (DWORD) - 옵션 비트 (받기만 하고 쓰지 않는다)
 *           res (void*) - 예약된 인자 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_RemoveFontResourceExW()
 *  등록된 표 : gs_vGuiExports
 */
static W32_BOOL WIN32_ABI w32_RemoveFontResourceExW(const W32_WCHAR* p, DWORD fl, void* res)
{ (void)p; (void)fl; (void)res; return 1; }
/**
 *  좌표의 단위 정하기. 늘 픽셀이다
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들 (받기만 하고 쓰지 않는다)
 *           mode (int) - 단위 (받기만 하고 쓰지 않는다)
 *  반환   : int - 항상 1
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetMapMode()
 *  등록된 표 : gs_vGuiExports
 */
static int WIN32_ABI w32_SetMapMode(W32_HDC hdc, int mode)
{ (void)hdc; (void)mode; return 1; }
/**
 *  글자를 맞추는 기준 정하기. 기억하지 않는다
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들 (받기만 하고 쓰지 않는다)
 *           align (W32_UINT) - 기준 (받기만 하고 쓰지 않는다)
 *  반환   : W32_UINT - 항상 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetTextAlign()
 *  등록된 표 : gs_vGuiExports
 */
static W32_UINT WIN32_ABI w32_SetTextAlign(W32_HDC hdc, W32_UINT align)
{ (void)hdc; (void)align; return 0; }
/**
 *  글자의 너비와 높이 재기(UTF-16)
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들 (받기만 하고 쓰지 않는다)
 *           sW (const W32_WCHAR*) - 글자
 *           len (int) - 글자 수. 음수이면 끝까지
 *  출력   : lpSz (W32_SIZE*) - 너비와 높이
 *  반환   : W32_BOOL - 성공하면 1, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetTextExtentPoint32W()
 *  등록된 표 : gs_vGuiExports
 */
static W32_BOOL WIN32_ABI w32_GetTextExtentPoint32W(W32_HDC hdc, const W32_WCHAR* sW, int len, W32_SIZE* lpSz)
{
    (void)hdc;
    if (!lpSz) return 0;
    lpSz->cx = 0;
    for (int i = 0; sW && ((len < 0) ? sW[i] != 0 : i < len); i++)
        lpSz->cx += (sW[i] >= 0x80 && jg_ucs_to_euckr(sW[i])) ? FONT_HANGULWIDTH : FONT_ENGLISHWIDTH;
    lpSz->cy = FONT_ENGLISHHEIGHT;
    return 1;
}
/**
 *  DC에 붙은 개체 얻기. 기본 펜, 붓, 글꼴을 준다
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들 (받기만 하고 쓰지 않는다)
 *           objType (W32_UINT) - 1 펜, 2 붓, 나머지 글꼴
 *  반환   : W32_HGDIOBJ - 핸들
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_GetCurrentObject()
 *  등록된 표 : gs_vGuiExports
 */
static W32_HGDIOBJ WIN32_ABI w32_GetCurrentObject(W32_HDC hdc, W32_UINT objType)
{
    (void)hdc;
    if (objType == 1) return (W32_HGDIOBJ)(H_STOCK_BASE + W32_BLACK_PEN);
    if (objType == 2) return (W32_HGDIOBJ)(H_STOCK_BASE + W32_WHITE_BRUSH);
    return (W32_HGDIOBJ)(H_STOCK_BASE + 17);
}
/**
 *  OpenGL의 화면 바꾸기. 할 일이 없다
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SwapBuffers()
 *  등록된 표 : gs_vGuiExports
 */
static W32_BOOL WIN32_ABI w32_SwapBuffers(W32_HDC hdc) { (void)hdc; return 1; }
/**
 *  OpenGL에 쓸 픽셀 형식 고르기. 흉내만 낸다
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들 (받기만 하고 쓰지 않는다)
 *           ppfd (const void*) - 바라는 형식 (받기만 하고 쓰지 않는다)
 *  반환   : int - 항상 1
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_ChoosePixelFormat()
 *  등록된 표 : gs_vGuiExports
 */
static int WIN32_ABI w32_ChoosePixelFormat(W32_HDC hdc, const void* ppfd) { (void)hdc; (void)ppfd; return 1; }
/**
 *  OpenGL에 쓸 픽셀 형식 정하기. 흉내만 낸다
 *
 *  입력   : hdc (W32_HDC) - 그리기 대상(DC) 핸들 (받기만 하고 쓰지 않는다)
 *           fmt (int) - 형식 번호 (받기만 하고 쓰지 않는다)
 *           ppfd (const void*) - 형식 (받기만 하고 쓰지 않는다)
 *  반환   : W32_BOOL - 항상 1 (늘 성공했다고 답한다)
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_SetPixelFormat()
 *  등록된 표 : gs_vGuiExports
 */
static W32_BOOL WIN32_ABI w32_SetPixelFormat(W32_HDC hdc, int fmt, const void* ppfd) { (void)hdc; (void)fmt; (void)ppfd; return 1; }

// ============================================================================
// GUI / GDI / ComDlg32 Export Lookup Table
// ============================================================================
typedef struct { const char* name; void* func; } WIN32_GUI_EXPORT;

static const WIN32_GUI_EXPORT gs_vGuiExports[] = {
    // user32.dll
    { "RegisterClassA",         (void*)w32_RegisterClassA },
    { "RegisterClassW",         (void*)w32_RegisterClassW },
    { "RegisterClassExA",       (void*)w32_RegisterClassExA },
    { "RegisterClassExW",       (void*)w32_RegisterClassExW },
    { "UnregisterClassA",       (void*)w32_UnregisterClassA },
    { "UnregisterClassW",       (void*)w32_UnregisterClassW },
    { "CreateWindowExA",        (void*)w32_CreateWindowExA },
    { "CreateWindowExW",        (void*)w32_CreateWindowExW },
    { "ShowWindow",             (void*)w32_ShowWindow },
    { "UpdateWindow",           (void*)w32_UpdateWindow },
    { "DestroyWindow",          (void*)w32_DestroyWindow },
    { "SetWindowTextA",         (void*)w32_SetWindowTextA },
    { "SetWindowTextW",         (void*)w32_SetWindowTextW },
    { "GetWindowTextA",         (void*)w32_GetWindowTextA },
    { "GetWindowTextW",         (void*)w32_GetWindowTextW },
    { "GetWindowTextLengthA",   (void*)w32_GetWindowTextLengthA },
    { "GetWindowTextLengthW",   (void*)w32_GetWindowTextLengthA },
    { "GetDlgItem",             (void*)w32_GetDlgItem },
    { "SetDlgItemTextA",        (void*)w32_SetDlgItemTextA },
    { "GetDlgItemTextA",        (void*)w32_GetDlgItemTextA },
    { "EnableWindow",           (void*)w32_EnableWindow },
    { "MoveWindow",             (void*)w32_MoveWindow },
    { "GetClientRect",          (void*)w32_GetClientRect },
    { "GetWindowRect",          (void*)w32_GetWindowRect },
    { "JG_SetResizable",        (void*)w32_JG_SetResizable },
    { "JG_Notify",              (void*)w32_JG_Notify },
    { "InvalidateRect",         (void*)w32_InvalidateRect },
    { "SetFocus",               (void*)w32_SetFocus },
    { "GetFocus",               (void*)w32_GetFocus },
    { "SetCapture",             (void*)w32_SetCapture },
    { "ReleaseCapture",         (void*)w32_ReleaseCapture },
    { "GetAsyncKeyState",       (void*)w32_GetAsyncKeyState },
    { "GetKeyState",            (void*)w32_GetAsyncKeyState },
    { "GetDC",                  (void*)w32_GetDC },
    { "ReleaseDC",              (void*)w32_ReleaseDC },
    { "BeginPaint",             (void*)w32_BeginPaint },
    { "EndPaint",               (void*)w32_EndPaint },
    { "FillRect",               (void*)w32_FillRect },
    { "DrawTextA",              (void*)w32_DrawTextA },
    { "DrawTextW",              (void*)w32_DrawTextW },
    { "DrawTextExW",            (void*)w32_DrawTextExW },
    { "MonitorFromWindow",      (void*)w32_MonitorFromWindow },
    { "GetMessageA",            (void*)w32_GetMessageA },
    { "GetMessageW",            (void*)w32_GetMessageA },
    { "PeekMessageA",           (void*)w32_PeekMessageA },
    { "PeekMessageW",           (void*)w32_PeekMessageA },
    { "TranslateMessage",       (void*)w32_TranslateMessage },
    { "DispatchMessageA",       (void*)w32_DispatchMessageA },
    { "DispatchMessageW",       (void*)w32_DispatchMessageA },
    { "DefWindowProcA",         (void*)w32_DefWindowProcA },
    { "DefWindowProcW",         (void*)w32_DefWindowProcA },
    { "PostMessageA",           (void*)w32_PostMessageA },
    { "PostMessageW",           (void*)w32_PostMessageA },
    { "SendMessageA",           (void*)w32_SendMessageA },
    { "SendMessageW",           (void*)w32_SendMessageA },
    { "PostQuitMessage",        (void*)w32_PostQuitMessage },
    { "MessageBoxA",            (void*)w32_MessageBoxA },
    { "MessageBoxW",            (void*)w32_MessageBoxW },
    { "SetTimer",               (void*)w32_SetTimer },
    { "KillTimer",              (void*)w32_KillTimer },
    { "GetSystemMetrics",       (void*)w32_GetSystemMetrics },
    { "LoadCursorA",            (void*)w32_LoadCursorA },
    { "LoadCursorW",            (void*)w32_LoadCursorA },
    { "LoadIconA",              (void*)w32_LoadIconA },
    { "LoadIconW",              (void*)w32_LoadIconA },
    { "MessageBeep",            (void*)w32_MessageBeep },
    { "GetCursorPos",           (void*)w32_GetCursorPos },
    { "SetCursorPos",           (void*)w32_SetCursorPos },
    { "ScreenToClient",         (void*)w32_ScreenToClient },
    { "ClientToScreen",         (void*)w32_ClientToScreen },
    { "ShowCursor",             (void*)w32_ShowCursor },
    { "ClipCursor",             (void*)w32_ClipCursor },
    { "SetCursor",              (void*)w32_SetCursor },
    { "AdjustWindowRect",       (void*)w32_AdjustWindowRect },
    { "AdjustWindowRectEx",     (void*)w32_AdjustWindowRectEx },
    { "GetWindowLongA",         (void*)w32_GetWindowLongPtrA },
    { "SetWindowLongA",         (void*)w32_SetWindowLongPtrA },
    { "GetWindowLongPtrA",      (void*)w32_GetWindowLongPtrA },
    { "SetWindowLongPtrA",      (void*)w32_SetWindowLongPtrA },
    { "GetActiveWindow",        (void*)w32_GetActiveWindow },
    { "GetForegroundWindow",    (void*)w32_GetActiveWindow },
    { "SetForegroundWindow",    (void*)w32_SetForegroundWindow },
    { "SetWindowPos",           (void*)w32_SetWindowPos },
    { "GetDesktopWindow",       (void*)w32_GetDesktopWindow },
    { "GetKeyboardState",       (void*)w32_GetKeyboardState },
    { "MapVirtualKeyA",         (void*)w32_MapVirtualKeyA },
    { "InvalidateRgn",          (void*)w32_InvalidateRgn },
    // Clipboard
    { "OpenClipboard",          (void*)w32_OpenClipboard },
    { "CloseClipboard",         (void*)w32_CloseClipboard },
    { "EmptyClipboard",         (void*)w32_EmptyClipboard },
    { "SetClipboardData",       (void*)w32_SetClipboardData },
    { "GetClipboardData",       (void*)w32_GetClipboardData },
    { "IsClipboardFormatAvailable", (void*)w32_IsClipboardFormatAvailable },
    { "EnumClipboardFormats",   (void*)w32_EnumClipboardFormats },
    // Menus
    { "CreateMenu",             (void*)w32_CreateMenu },
    { "CreatePopupMenu",        (void*)w32_CreatePopupMenu },
    { "DestroyMenu",            (void*)w32_DestroyMenu },
    { "AppendMenuA",            (void*)w32_AppendMenuA },
    { "AppendMenuW",            (void*)w32_AppendMenuW },
    { "InsertMenuA",            (void*)w32_InsertMenuA },
    { "SetMenu",                (void*)w32_SetMenu },
    { "GetMenu",                (void*)w32_GetMenu },
    { "DrawMenuBar",            (void*)w32_DrawMenuBar },
    { "GetSubMenu",             (void*)w32_GetSubMenu },
    { "EnableMenuItem",         (void*)w32_EnableMenuItem },
    { "CheckMenuItem",          (void*)w32_CheckMenuItem },
    { "TrackPopupMenu",         (void*)w32_TrackPopupMenu },
    // Scrollbars
    { "SetScrollInfo",          (void*)w32_SetScrollInfo },
    { "GetScrollInfo",          (void*)w32_GetScrollInfo },
    { "SetScrollRange",         (void*)w32_SetScrollRange },
    { "GetScrollRange",         (void*)w32_GetScrollRange },
    { "SetScrollPos",           (void*)w32_SetScrollPos },
    { "GetScrollPos",           (void*)w32_GetScrollPos },
    { "ShowScrollBar",          (void*)w32_ShowScrollBar },
    // Window query / UI helpers
    { "FrameRect",              (void*)w32_FrameRect },
    { "DrawEdge",               (void*)w32_DrawEdge },
    { "DrawFocusRect",          (void*)w32_DrawFocusRect },
    { "InvertRect",             (void*)w32_InvertRect },
    { "IsWindow",               (void*)w32_IsWindow },
    { "IsWindowVisible",        (void*)w32_IsWindowVisible },
    { "IsIconic",               (void*)w32_IsIconic },
    { "IsZoomed",               (void*)w32_IsZoomed },
    { "BringWindowToTop",       (void*)w32_BringWindowToTop },
    { "GetDoubleClickTime",     (void*)w32_GetDoubleClickTime },
    { "GetSysColor",            (void*)w32_GetSysColor },
    { "GetSysColorBrush",       (void*)w32_GetSysColorBrush },
    { "SystemParametersInfoA",  (void*)w32_SystemParametersInfoA },
    { "GetWindowLongW",         (void*)w32_GetWindowLongPtrA },
    { "SetWindowLongW",         (void*)w32_SetWindowLongPtrA },

    // gdi32.dll
    { "GetStockObject",         (void*)w32_GetStockObject },
    { "CreateSolidBrush",       (void*)w32_CreateSolidBrush },
    { "CreatePen",              (void*)w32_CreatePen },
    { "CreateFontA",            (void*)w32_CreateFontA },
    { "CreateFontW",            (void*)w32_CreateFontA },
    { "CreateCompatibleDC",     (void*)w32_CreateCompatibleDC },
    { "DeleteDC",               (void*)w32_DeleteDC },
    { "CreateCompatibleBitmap", (void*)w32_CreateCompatibleBitmap },
    { "CreateDIBSection",       (void*)w32_CreateDIBSection },
    { "SelectObject",           (void*)w32_SelectObject },
    { "DeleteObject",           (void*)w32_DeleteObject },
    { "BitBlt",                 (void*)w32_BitBlt },
    { "StretchBlt",             (void*)w32_StretchBlt },
    { "StretchDIBits",          (void*)w32_StretchDIBits },
    { "SetDIBitsToDevice",      (void*)w32_SetDIBitsToDevice },
    { "SetStretchBltMode",      (void*)w32_SetStretchBltMode },
    { "GetDeviceCaps",          (void*)w32_GetDeviceCaps },
    { "GetTextMetricsA",        (void*)w32_GetTextMetricsA },
    { "PatBlt",                 (void*)w32_PatBlt },
    { "SetTextColor",           (void*)w32_SetTextColor },
    { "SetBkColor",             (void*)w32_SetBkColor },
    { "SetBkMode",              (void*)w32_SetBkMode },
    { "TextOutA",               (void*)w32_TextOutA },
    { "TextOutW",               (void*)w32_TextOutW },
    { "GetTextExtentPoint32A",  (void*)w32_GetTextExtentPoint32A },
    { "GetTextExtentPoint32W",  (void*)w32_GetTextExtentPoint32W },
    { "AddFontResourceExW",     (void*)w32_AddFontResourceExW },
    { "RemoveFontResourceExW",  (void*)w32_RemoveFontResourceExW },
    { "SetMapMode",             (void*)w32_SetMapMode },
    { "SetTextAlign",           (void*)w32_SetTextAlign },
    { "GetCurrentObject",       (void*)w32_GetCurrentObject },
    { "SwapBuffers",            (void*)w32_SwapBuffers },
    { "ChoosePixelFormat",      (void*)w32_ChoosePixelFormat },
    { "SetPixelFormat",         (void*)w32_SetPixelFormat },
    { "Rectangle",              (void*)w32_Rectangle },
    { "RoundRect",              (void*)w32_RoundRect },
    { "Ellipse",                (void*)w32_Ellipse },
    { "MoveToEx",               (void*)w32_MoveToEx },
    { "LineTo",                 (void*)w32_LineTo },
    { "Polyline",               (void*)w32_Polyline },
    { "Polygon",                (void*)w32_Polygon },
    { "SetPixel",               (void*)w32_SetPixel },
    { "GetPixel",               (void*)w32_GetPixel },

    // comdlg32.dll
    { "GetOpenFileNameA",       (void*)w32_GetOpenFileNameA },
    { "GetSaveFileNameA",       (void*)w32_GetSaveFileNameA },
    { NULL, NULL }
};

/**
 *  함수 이름으로 이 파일에 있는 함수의 주소 찾기
 *
 *  입력   : szFuncName (const char*) - 함수 이름
 *  반환   : void* - 함수 주소. 없으면 NULL
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_RedirectToCrashExit() → (콜백) Win32_CrashExitThunk() → Win32_ResolveGUIImport()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_GetProcAddress() → Win32_ResolveImport() → Win32_ResolveGUIImport()
 *  호출하는 곳 : Win32_CrashExitThunk(), Win32_ResolveImport()
 *  호출하는 함수 : strcmp()
 */
void* Win32_ResolveGUIImport(const char* szFuncName)
{
    if (!szFuncName) return NULL;
    int i;
    for (i = 0; gs_vGuiExports[i].name != NULL; i++)
    {
        if (strcmp(gs_vGuiExports[i].name, szFuncName) == 0)
            return gs_vGuiExports[i].func;
    }
    return NULL;
}
