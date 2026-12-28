/**
 *  파일 : WIN32/WoW64Gui.c
 *
 *  전체 기능 : 32비트 프로그램의 user32와 gdi32 : 창, 메시지, 대화 상자, 키보드와 마우스, 비트맵, 글꼴, 팔레트
 *    창 자체는 Win32GUI.c의 것을 함께 쓴다. 여기서는 32비트에서만 다른 것을 다룬다.
 *      - 구조체의 모양 : WNDCLASS, MSG, PAINTSTRUCT, BITMAP 등은 핸들과 포인터가 4바이트라 모양이 다르다
 *      - 창마다 더 필요한 정보(GUI_WIN) : 부모, 번호, 창에 딸린 저장소, 대화 상자 함수
 *      - 메시지 : 스레드마다의 줄(pend)을 따로 두고, 옛 게임이 바라는 키 정보(lParam)와 더블 클릭, WM_ACTIVATEAPP 같은 메시지를 만든다
 *      - 비트맵 : 프로그램이 직접 쓰는 메모리(1, 4, 8, 16, 24비트)를 그리기 전과 뒤에 32비트 픽셀로 바꿔 준다
 *    핸들은 종류마다 시작 번호가 정해져 있다 : 창 0x2000, DC 0x3000, 비트맵·펜·브러시·글꼴 0x4000, 팔레트 0x6000, 영역 0x6100, 아이콘 0x6800
 *    (모두 배열의 순서를 더한 값이다). 표의 매크로 D, C, A_의 뜻은 WoW64Api.c와 같다.
 *
 *  이 파일을 쓰는 곳 : WIN32/WoW64Com.c, WIN32/WoW64.c
 */
#include "WoW64Int.h"
#include "../Window.h"

// ============================================================================
// Functions of user32 and gdi32 for 32-bit programs: windows, messages, dialogs, bitmaps.
// The windows themselves are the ones of Win32GUI.c.
// ============================================================================
#define H(name)      static QWORD h32_##name(DWORD* a)
#define S32(x)       ((QWORD)(long)(int)(x))

#define MAX_CLASS    64
#define MAX_PROP     128
#define MAX_PEND     256
#define MAX_DIB      WIN32_MAX_BITMAPS
#define MAX_PAL      32
#define MAX_FONT     64
#define HWND0        0x2000U
#define HDC0         0x3000U
#define HGDI0        0x4000U
#define HPAL0        0x6000U
#define HRGN0        0x6100U
#define CLASS_ATOM   0xC000U

typedef struct { BOOL used; char name[64]; DWORD w[12]; } GUI_CLASS;       // w: WNDCLASSEXA without the size
typedef struct {
    int   cls;
    DWORD extra[16];                 // window words; dialogs: 0 result of the message, 1 dialog function, 2 user
    DWORD exStyle, parent, id, inst, wndProc;
    BOOL  shown, isDialog, modal, ended;
    DWORD result;
} GUI_WIN;
typedef struct { DWORD hwnd, val; char name[60]; } GUI_PROP;
typedef struct { W32_MSG m; DWORD tid; } GUI_PEND;
typedef struct { DWORD hwnd, id, cb; } GUI_TIMER;
typedef struct { DWORD hbm; int w, h, bpp, pitch; BOOL topDown; BYTE* bits; DWORD pal[256]; } GUI_DIB;   // pal: 0x00RRGGBB
typedef struct { BOOL used; int count; BYTE e[256][4]; } GUI_PAL;

typedef struct WOW64_GUI {
    MUTEX     lock;
    GUI_CLASS cls[MAX_CLASS];
    GUI_WIN   win[WIN32_MAX_WINDOWS];
    GUI_PROP  prop[MAX_PROP];
    GUI_PEND  pend[MAX_PEND];
    int       pendCount;
    DWORD     uiTid, lastPos, lastTime, idleSince;
    GUI_TIMER timer[WIN32_MAX_TIMERS];
    DWORD     clickTime, clickPos, clickMsg, clickHwnd;
    BYTE      keyDown[256];
    GUI_DIB   dib[MAX_DIB];
    GUI_PAL   pal[MAX_PAL];
    struct { DWORD h; BYTE lf[60]; } font[MAX_FONT];
    DWORD     curPal[WIN32_MAX_DCS];
    DWORD     cursor, dlgClassProc, defProc, regMsg;
    char      msgName[32][40];
} WOW64_GUI;

/**
 *  지금 도는 프로그램의 창 상태 얻기
 *
 *  입력   : 없음
 *  반환   : WOW64_GUI* - 상태
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_UnregisterClassA() → gui()
 *  호출하는 곳 : winx(), reg_class(), find_class(), h32_UnregisterClassA(), h32_GetClassInfoA(), h32_GetClassInfoExA(), h32_GetClassNameA(), h32_GetClassLongA() 외 35곳
 *  호출하는 함수 : wow_state()
 */
static WOW64_GUI* gui(void) { return wow_state()->gui; }
/**
 *  창의 32비트 쪽 정보(부모, 번호, 딸린 저장소) 얻기
 *
 *  입력   : hwnd (DWORD) - 창 핸들
 *  반환   : GUI_WIN* - 정보. 없는 창이면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetClassNameA() → winx()
 *  호출하는 곳 : h32_GetClassNameA(), h32_GetClassLongA(), h32_SetClassLongA(), window_shown(), h32_GetWindowLongA(), h32_SetWindowLongA(), h32_SetWindowWord(), h32_GetParent() 외 12곳
 *  호출하는 함수 : wow_proc(), gui()
 */
static GUI_WIN* winx(DWORD hwnd)
{
    DWORD i = hwnd - HWND0;
    return (i < WIN32_MAX_WINDOWS && wow_proc()->windows[i].used) ? &gui()->win[i] : NULL;
}
/**
 *  창의 64비트 쪽 정보(위치, 제목, 창 프로시저) 얻기
 *
 *  입력   : hwnd (DWORD) - 창 핸들
 *  반환   : WIN32_WINDOW* - 정보. 없는 창이면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_ShowWindow() → win64()
 *  호출하는 곳 : window_shown(), wow_activate_window(), window_active(), h32_ShowWindow(), h32_DestroyWindow(), h32_SetWindowPos(), h32_GetWindowLongA(), h32_SetWindowLongA() 외 7곳
 *  호출하는 함수 : Win32_GetWindowByHwnd(), wow_proc()
 */
static WIN32_WINDOW* win64(DWORD hwnd) { return Win32_GetWindowByHwnd(wow_proc(), P32(hwnd)); }
/**
 *  글자를 정해진 크기 안에서 복사(늘 0으로 끝낸다)
 *
 *  입력   : s (const char*) - 원본
 *           cap (int) - d의 크기
 *  출력   : d (char*) - 결과
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetClassNameA() → copyn()
 *  호출하는 곳 : reg_class(), h32_GetClassNameA(), h32_SetPropA(), prop_of(), h32_RegisterWindowMessageA(), h32_GetKeyNameTextA(), h32_CreateFontA(), h32_GetTextFaceA()
 */
static void copyn(char* d, const char* s, int cap)
{
    int i = 0;
    while (s[i] && i < cap - 1) { d[i] = s[i]; i++; }
    d[i] = '\0';
}

/**
 *  늘 0을 돌려주는 처리기. 할 일이 없거나 지원하지 않는 함수에 쓴다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_ret0()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(ret0)  { (void)a; return 0; }
/**
 *  늘 1을 돌려주는 처리기. 성공했다고만 답하면 되는 함수에 쓴다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_ret1()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(ret1)  { (void)a; return 1; }
/**
 *  첫 번째 인자를 그대로 돌려주는 처리기(CopyIcon 등)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - a[0]
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_first()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(first) { return a[0]; }

// ============================================================================
// Classes and windows
// ============================================================================
/**
 *  창 클래스 등록하기의 공통 부분
 *
 *  기능   : 32비트 WNDCLASS를 64비트 모양으로 바꿔 등록하고, 원래 값 10개도 기억해 둔다(GetClassInfo, GetClassLong이 읽는다).
 *  입력   : w (const DWORD*) - WNDCLASS의 내용(크기 필드를 뺀 것)
 *  반환   : DWORD - 클래스 번호(0xC000 + 순서). 같은 이름이 있거나 자리가 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_RegisterClassA() → reg_class()
 *  호출하는 곳 : h32_RegisterClassA(), h32_RegisterClassExA()
 *  호출하는 함수 : gui(), wow_set_error(), sprintf(), copyn(), wow_stricmp(), memset(), memcpy()
 */
static DWORD reg_class(const DWORD* w)
{
    WOW64_GUI* g = gui();
    int i;
    char nm[64];
    if (!w[9]) { wow_set_error(87); return 0; }
    if (w[9] < 0x10000U) sprintf(nm, "#%d", w[9]); else copyn(nm, P32(w[9]), sizeof(nm));
    for (i = 0; i < MAX_CLASS; i++)
        if (g->cls[i].used && wow_stricmp(g->cls[i].name, nm) == 0) { wow_set_error(1410); return 0; }
    for (i = 0; i < MAX_CLASS && g->cls[i].used; i++) ;
    if (i == MAX_CLASS) return 0;
    W32_WNDCLASSA c;
    memset(&c, 0, sizeof(c));
    c.style = w[0];
    c.lpfnWndProc = (W32_WNDPROC)P32(w[1]);
    c.hInstance = P32(w[4]);
    c.hbrBackground = P32(w[7]);
    c.lpszClassName = nm;
    if (!(WORD)W64("RegisterClassA", &c)) return 0;
    g->cls[i].used = TRUE;
    copyn(g->cls[i].name, nm, 64);
    memcpy(g->cls[i].w, w, 40);
    return CLASS_ATOM + (DWORD)i;
}
/**
 *  창 클래스 등록하기. a[0] = WNDCLASS
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 클래스 번호. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_RegisterClassA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : reg_class()
 */
H(RegisterClassA)   { return reg_class(P32(a[0])); }
/**
 *  창 클래스 등록하기. a[0] = WNDCLASSEX(맨 앞의 크기만 다르다)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 클래스 번호. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_RegisterClassExA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : reg_class()
 */
H(RegisterClassExA) { return reg_class((DWORD*)P32(a[0]) + 1); }
/**
 *  이름이나 번호로 창 클래스 찾기
 *
 *  입력   : name (DWORD) - 클래스 번호(0x10000보다 작음)나 이름의 32비트 주소
 *  반환   : int - 순서. 없으면 -1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_UnregisterClassA() → find_class()
 *  호출하는 곳 : h32_UnregisterClassA(), h32_GetClassInfoA(), h32_GetClassInfoExA(), create_window(), h32_FindWindowA()
 *  호출하는 함수 : gui(), wow_stricmp()
 */
static int find_class(DWORD name)
{
    WOW64_GUI* g = gui();
    int i;
    if (name < 0x10000U) return (name >= CLASS_ATOM && name < CLASS_ATOM + MAX_CLASS && g->cls[name - CLASS_ATOM].used) ? (int)(name - CLASS_ATOM) : -1;
    for (i = 0; i < MAX_CLASS; i++)
        if (g->cls[i].used && wow_stricmp(g->cls[i].name, P32(name)) == 0) return i;
    return -1;
}
/**
 *  창 클래스 없애기. a[0] = 이름이나 번호
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_UnregisterClassA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : find_class(), gui()
 */
H(UnregisterClassA)
{
    int c = find_class(a[0]);
    if (c < 0) return 0;
    W64("UnregisterClassA", gui()->cls[c].name, 0);
    gui()->cls[c].used = FALSE;
    return 1;
}
/**
 *  창 클래스의 정보 얻기. a[1] = 이름이나 번호, a[2] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 클래스 번호. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetClassInfoA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : find_class(), wow_set_error(), memcpy(), gui()
 */
H(GetClassInfoA)
{
    int c = find_class(a[1]);
    if (c < 0) { wow_set_error(1411); return 0; }
    memcpy(P32(a[2]), gui()->cls[c].w, 40);
    return CLASS_ATOM + (DWORD)c;
}
/**
 *  창 클래스의 정보 얻기. a[1] = 이름이나 번호, a[2] = 결과(맨 앞에 크기 필드가 있다)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 클래스 번호. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetClassInfoExA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : find_class(), wow_set_error(), memcpy(), gui()
 */
H(GetClassInfoExA)
{
    int c = find_class(a[1]);
    if (c < 0) { wow_set_error(1411); return 0; }
    memcpy((DWORD*)P32(a[2]) + 1, gui()->cls[c].w, 40);
    ((DWORD*)P32(a[2]))[11] = 0;
    return CLASS_ATOM + (DWORD)c;
}
/**
 *  창의 클래스 이름 얻기. a[0] = 창, a[1] = 결과, a[2] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetClassNameA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : winx(), copyn(), gui(), strlen()
 */
H(GetClassNameA)
{
    GUI_WIN* w = winx(a[0]);
    if (!w || !a[2]) return 0;
    copyn(P32(a[1]), w->cls >= 0 ? gui()->cls[w->cls].name : "Control", (int)a[2]);
    return strlen(P32(a[1]));
}
/**
 *  GCL_… 번호를 WNDCLASS 안의 순서로 바꾸기
 *
 *  입력   : n (int) - GCL_… 번호(음수)
 *  반환   : int - 순서. 모르는 번호이면 -1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetClassLongA() → class_index()
 *  호출하는 곳 : h32_GetClassLongA(), h32_SetClassLongA()
 */
static int class_index(int n)
{
    // GCL_ constants to positions in WNDCLASS
    switch (n) { case -26: return 0; case -24: return 1; case -20: return 2; case -18: return 3; case -16: return 4;
                 case -14: return 5; case -12: return 6; case -10: return 7; case -8: return 8; }
    return -1;
}
/**
 *  창 클래스의 값 하나 얻기. a[0] = 창, a[1] = 번호
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetClassLongA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : winx(), class_index(), gui()
 */
H(GetClassLongA) { GUI_WIN* w = winx(a[0]); int i = class_index((int)a[1]); return (w && w->cls >= 0 && i >= 0) ? gui()->cls[w->cls].w[i] : 0; }
/**
 *  창 클래스의 값 하나 바꾸기. a[0] = 창, a[1] = 번호, a[2] = 새 값
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 옛 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetClassLongA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : winx(), class_index(), gui()
 */
H(SetClassLongA)
{
    GUI_WIN* w = winx(a[0]);
    int i = class_index((int)a[1]);
    if (!w || w->cls < 0 || i < 0) return 0;
    DWORD old = gui()->cls[w->cls].w[i];
    gui()->cls[w->cls].w[i] = a[2];
    return old;
}

/**
 *  창에 메시지를 보내고 답 받기
 *
 *  입력   : hwnd (DWORD) - 창 핸들
 *           msg (DWORD) - 메시지 번호
 *           wp (DWORD) - wParam
 *           lp (DWORD) - lParam
 *  반환   : QWORD - 창 프로시저가 돌려준 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetMessageA() → send_msg()
 *  호출하는 곳 : window_shown(), h32_PeekMessageA(), h32_GetMessageA(), h32_SendMessageA()
 */
static QWORD send_msg(DWORD hwnd, DWORD msg, DWORD wp, DWORD lp) { return W64("SendMessageA", hwnd, msg, wp, S32(lp)); }

/**
 *  창이 처음 보이게 됐을 때 Windows가 보내는 메시지들을 차례로 보내기
 *
 *  기능   : WM_SHOWWINDOW → WM_ACTIVATEAPP → WM_NCACTIVATE → WM_ACTIVATE → WM_SETFOCUS → WM_SIZE. 많은 게임이 WM_ACTIVATEAPP을 받아야
 *           그리기를 시작한다. 창마다 한 번만 보낸다.
 *  입력   : hwnd (DWORD) - 창 핸들
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_ShowWindow() → window_shown()
 *  호출하는 곳 : wow_activate_window(), window_active(), create_window(), h32_ShowWindow(), h32_SetWindowPos(), dlg_create()
 *  호출하는 함수 : winx(), win64(), wow_proc(), send_msg()
 */
static void window_shown(DWORD hwnd)
{
    GUI_WIN* w = winx(hwnd);
    WIN32_WINDOW* p = win64(hwnd);
    if (!w || !p || p->isChild || w->shown) return;
    w->shown = TRUE;
    wow_proc()->activeHwnd = wow_proc()->focusHwnd = P32(hwnd);
    send_msg(hwnd, 0x18, 1, 0);
    send_msg(hwnd, 0x1C, 1, 0);
    send_msg(hwnd, 0x86, 1, 0);
    send_msg(hwnd, 0x06, 1, 0);
    send_msg(hwnd, 0x07, 0, 0);
    // [비트] WM_SIZE의 lParam : 아래 16비트 = 너비, 위 16비트 = 높이
    if (win64(hwnd)) send_msg(hwnd, 0x05, 0, ((DWORD)p->clientH << 16) | (DWORD)p->clientW);
}
/**
 *  전체 화면이 된 창을 보이게 하고 활성 창으로 만들기(ShowWindow를 부르지 않는 게임도 있다)
 *
 *  입력   : hwnd (DWORD) - 창 핸들
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_dd] h32_dd_SetMode() → wow_activate_window()
 *  호출하는 곳 : h32_dd_SetMode()
 *  호출하는 함수 : win64(), window_shown()
 */
void wow_activate_window(DWORD hwnd) { WIN32_WINDOW* p = win64(hwnd); if (p) p->visible = TRUE; window_shown(hwnd); }
/**
 *  이미 보이는 창이면 활성 창으로 만들기
 *
 *  입력   : hwnd (DWORD) - 창 핸들
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetWindowPos() → window_active()
 *  호출하는 곳 : h32_SetWindowPos(), h32_SetForegroundWindow(), h32_SetFocus()
 *  호출하는 함수 : win64(), window_shown()
 */
static void window_active(DWORD hwnd) { WIN32_WINDOW* p = win64(hwnd); if (p && p->visible) window_shown(hwnd); }

/**
 *  창 만들기의 공통 부분
 *
 *  기능   : 32비트 쪽 정보를 먼저 채운 뒤 만든다. 만드는 동안 창 프로시저가 WM_CREATE를 받아 이 정보를 읽기 때문이다. WM_CREATE에 넘길
 *           CREATESTRUCT도 32비트 모양으로 만든다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *           dlgProc (DWORD) - 대화 상자 함수. 보통 창이면 0
 *  반환   : DWORD - 창 핸들. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CreateWindowExA() → create_window()
 *  호출하는 곳 : h32_CreateWindowExA(), dlg_create()
 *  호출하는 함수 : gui(), wow_proc(), wow_teb(), memset(), find_class(), sprintf(), wow_stricmp(), DebugLog_Write(), window_shown()
 */
static DWORD create_window(DWORD* a, DWORD dlgProc)
{
    WOW64_GUI* g = gui();
    WIN32_PROCESS* p = wow_proc();
    DWORD i, cs[12];
    char nm[64];
    const char* cn;
    if (!a[1]) return 0;
    for (i = 0; i < WIN32_MAX_WINDOWS && p->windows[i].used; i++) ;
    if (i == WIN32_MAX_WINDOWS) return 0;
    if (!g->uiTid) g->uiTid = wow_teb()[9];
    GUI_WIN* w = &g->win[i];
    memset(w, 0, sizeof(*w));
    w->cls = find_class(a[1]);
    // [비트] 비트 30(WS_CHILD)이 켜진 창만 a[9]가 컨트롤 번호다. 아니면 메뉴 핸들이다
    w->exStyle = a[0]; w->parent = a[8]; w->id = (a[3] & 0x40000000U) ? a[9] : 0; w->inst = a[10];
    w->isDialog = dlgProc ? TRUE : FALSE;
    w->extra[1] = dlgProc;
    if (w->cls >= 0) cn = g->cls[w->cls].name;
    else if (a[1] < 0x10000U) { sprintf(nm, "#%d", a[1]); cn = nm; }
    else cn = (const char*)P32(a[1]);
    cs[0] = a[11]; cs[1] = a[10]; cs[2] = a[9]; cs[3] = a[8]; cs[4] = a[7]; cs[5] = a[6]; cs[6] = a[5]; cs[7] = a[4];
    cs[8] = a[3]; cs[9] = a[2]; cs[10] = a[1]; cs[11] = a[0];
    BOOL control = !wow_stricmp(cn, "BUTTON") || !wow_stricmp(cn, "STATIC") || !wow_stricmp(cn, "EDIT") || !wow_stricmp(cn, "LISTBOX");
    if (w->cls < 0 && !control && !dlgProc) DebugLog_Write("WOW64", "Window class %.60s is not known", cn);
    DWORD h = (DWORD)W64("CreateWindowExA", a[0], cn, P32(a[2]), a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], cs);
    // [비트] WS_VISIBLE이 켜진 채 만든 창은 바로 활성 창이 된다
    if (h && (a[3] & W32_WS_VISIBLE)) window_shown(h);
    return h;
}
/**
 *  창 만들기. a[0] = 확장 모양, a[1] = 클래스, a[2] = 제목, a[3] = 모양, a[4]~a[7] = 위치와 크기, a[8] = 부모, a[9] = 메뉴나 번호, a[10] = 모듈, a[11] = 넘길 값
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 창 핸들. 실패하면 0
 *  콜스택 : 32비트 앱 → CreateWindowExA → WoW64_DispatchAPI() → h32_CreateWindowExA() → create_window() → w32_CreateWindowExA() → invoke_wndproc() → WoW64_CallWndProc32() (WM_CREATE)
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : create_window()
 */
H(CreateWindowExA) { return create_window(a, 0); }
/**
 *  창을 보이거나 숨기기. a[0] = 창, a[1] = 방법. 최소화는 보통 크기로 바꿔 처리한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 앞서 보이고 있었으면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_ShowWindow()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : win64(), window_shown()
 */
H(ShowWindow)
{
    WIN32_WINDOW* w = win64(a[0]);
    BOOL was = w ? w->visible : FALSE;
    if (!w) return 0;
    W64("ShowWindow", a[0], a[1] == 6 || a[1] == 2 ? 1 : a[1]);
    if (a[1]) window_shown(a[0]);
    return was;
}
/**
 *  창 없애기. a[0] = 창. 안에 있는 컨트롤도 함께 없애고, 전체 화면 창이면 보통 상태로 되돌린다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_DestroyWindow()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 곳 : h32_DefWindowProcA(), dlg_run()
 *  호출하는 함수 : wow_proc(), win64(), Win32_SetFullScreen(), gui()
 */
H(DestroyWindow)
{
    WIN32_PROCESS* p = wow_proc();
    int i;
    if (!win64(a[0])) return 0;
    if (p->fsHwnd == P32(a[0])) Win32_SetFullScreen(p, NULL, 0, 0);
    // the controls of the window
    for (i = 0; i < WIN32_MAX_WINDOWS; i++)
        if (p->windows[i].used && p->windows[i].isChild && gui()->win[i].parent == a[0])
        {
            p->controls[p->windows[i].ctrlIdx].used = FALSE;
            p->windows[i].used = FALSE;
        }
    return W64("DestroyWindow", a[0]);
}
/**
 *  창의 위치와 크기 바꾸기. a[0] = 창, a[2]~a[5] = 위치와 크기, a[6] = 옵션. 전체 화면 창은 움직이지 않는다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetWindowPos()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : wow_proc(), win64(), window_shown(), window_active()
 */
H(SetWindowPos)
{
    WIN32_PROCESS* p = wow_proc();
    if (p->fsW && p->fsHwnd == P32(a[0])) return 1;
    WIN32_WINDOW* w = win64(a[0]);
    if (!w) return 0;
    // [비트] 비트 0(SWP_NOSIZE)이면 크기를, 비트 1(SWP_NOMOVE)이면 위치를 그대로 둔다
    if (w->isChild) { if (!(a[6] & 1) || !(a[6] & 2)) { WIN32_CONTROL* c = &p->controls[w->ctrlIdx]; if (!(a[6] & 2)) { c->x = (int)a[2]; c->y = (int)a[3]; } if (!(a[6] & 1)) { c->w = (int)a[4]; c->h = (int)a[5]; } } return 1; }
    W64("SetWindowPos", a[0], a[1], a[2], a[3], a[4], a[5], a[6]);
    // [비트] 비트 6(SWP_SHOWWINDOW)이면 보이게 하고, 비트 4(SWP_NOACTIVATE)가 없으면 활성 창으로 만든다
    if (a[6] & 0x40) { W64("ShowWindow", a[0], 1); window_shown(a[0]); }
    else if (!(a[6] & 0x10)) window_active(a[0]);       // without SWP_NOACTIVATE
    return 1;
}
/**
 *  창의 위치와 크기 바꾸기. a[0] = 창, a[1]~a[4] = 위치와 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_MoveWindow()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : wow_proc()
 */
H(MoveWindow)
{
    WIN32_PROCESS* p = wow_proc();
    if (p->fsW && p->fsHwnd == P32(a[0])) return 1;
    return W64("MoveWindow", a[0], a[1], a[2], a[3], a[4], a[5]);
}
/**
 *  창에 딸린 값 얻기. a[0] = 창, a[1] = 번호. 0 이상이면 창에 딸린 저장소, 음수이면 창의 속성(-4 창 프로시저, -16 모양 등)이다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetWindowLongA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 곳 : h32_SetWindowLongA(), h32_GetWindowWord()
 *  호출하는 함수 : winx(), win64(), wow_set_error(), gui(), wow_proc()
 */
H(GetWindowLongA)
{
    GUI_WIN* w = winx(a[0]);
    WIN32_WINDOW* p = win64(a[0]);
    int n = (int)a[1];
    if (!w) { wow_set_error(1400); return 0; }
    if (n >= 0 && n <= 60) return *(DWORD*)((BYTE*)w->extra + n);
    switch (n)
    {
        case -4:  return p->isChild ? (w->wndProc ? w->wndProc : gui()->defProc) : A32(p->wndProc);
        case -6:  return w->inst;
        case -8:  return w->parent;
        case -12: return w->id;
        case -16: return p->isChild ? wow_proc()->controls[p->ctrlIdx].style : p->style;
        case -20: return w->exStyle;
        case -21: return (DWORD)p->userData;
    }
    return 0;
}
/**
 *  창에 딸린 값 바꾸기. a[0] = 창, a[1] = 번호, a[2] = 새 값. 창 프로시저를 바꿔 끼울 때(subclass)도 쓴다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 옛 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetWindowLongA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : winx(), win64(), h32_GetWindowLongA()
 */
H(SetWindowLongA)
{
    GUI_WIN* w = winx(a[0]);
    WIN32_WINDOW* p = win64(a[0]);
    int n = (int)a[1];
    DWORD old = (DWORD)h32_GetWindowLongA(a);
    if (!w) return 0;
    if (n >= 0 && n <= 60) { *(DWORD*)((BYTE*)w->extra + n) = a[2]; return old; }
    switch (n)
    {
        case -4:  if (p->isChild) w->wndProc = a[2]; else p->wndProc = (W32_WNDPROC)P32(a[2]); break;
        case -6:  w->inst = a[2]; break;
        case -8:  w->parent = a[2]; break;
        case -12: w->id = a[2]; break;
        case -16:
            if (p->isChild) break;
            p->style = a[2];
            // [비트] 새 모양에 WS_VISIBLE이 켜져 있는데 아직 숨어 있으면 보이게 한다
            if ((a[2] & W32_WS_VISIBLE) && !p->visible) W64("ShowWindow", a[0], 1);
            break;
        case -20: w->exStyle = a[2]; break;
        case -21: p->userData = a[2]; break;
    }
    return old;
}
/**
 *  창에 딸린 16비트 값 얻기. a[0] = 창, a[1] = 번호
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetWindowWord()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : h32_GetWindowLongA()
 */
// [비트] 아래 16비트만 쓴다
H(GetWindowWord)  { return h32_GetWindowLongA(a) & 0xFFFF; }
/**
 *  창에 딸린 16비트 값 바꾸기. a[0] = 창, a[1] = 번호, a[2] = 새 값
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 옛 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetWindowWord()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : winx()
 */
H(SetWindowWord)
{
    GUI_WIN* w = winx(a[0]);
    if (!w || a[1] > 62) return 0;
    WORD* p = (WORD*)((BYTE*)w->extra + a[1]);
    WORD old = *p;
    *p = (WORD)a[2];
    return old;
}
/**
 *  부모 창 얻기. a[0] = 창
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 부모 창. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetParent()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : winx()
 */
H(GetParent)      { GUI_WIN* w = winx(a[0]); return w ? w->parent : 0; }
/**
 *  부모 창 바꾸기. a[0] = 창, a[1] = 새 부모. 기억만 한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 옛 부모
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetParent()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : winx()
 */
H(SetParent)      { GUI_WIN* w = winx(a[0]); DWORD o = w ? w->parent : 0; if (w) w->parent = a[1]; return o; }
/**
 *  컨트롤의 번호 얻기. a[0] = 컨트롤
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 번호
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetDlgCtrlID()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : winx()
 */
H(GetDlgCtrlID)   { GUI_WIN* w = winx(a[0]); return w ? w->id : 0; }
/**
 *  창이 다른 창의 안에 있는지 묻기. a[0] = 부모, a[1] = 창
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 맞으면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_IsChild()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : winx()
 */
H(IsChild)        { GUI_WIN* w = winx(a[1]); return (w && w->parent == a[0] && a[0]) ? 1 : 0; }
/**
 *  관계가 있는 창 얻기. a[0] = 창, a[1] = 관계(0 처음, 2 다음, 4 주인, 5 첫 자식)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 창 핸들. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetWindow()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : wow_proc(), winx(), gui()
 */
H(GetWindow)
{
    WIN32_PROCESS* p = wow_proc();
    GUI_WIN* w = winx(a[0]);
    DWORD i;
    if (!w) return 0;
    if (a[1] == 4) return w->parent;
    DWORD par = (a[1] == 5) ? a[0] : w->parent;
    for (i = (a[1] == 5 || a[1] == 0) ? 0 : a[0] - HWND0 + 1; i < WIN32_MAX_WINDOWS && a[1] != 3; i++)
        if (p->windows[i].used && gui()->win[i].parent == par && HWND0 + i != par) return HWND0 + i;
    return 0;
}
/**
 *  클래스나 제목으로 창 찾기. a[0] = 클래스, a[1] = 제목. 자기 프로그램의 창만 찾는다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 창 핸들. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_FindWindowA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : wow_proc(), find_class(), gui(), strcmp()
 */
H(FindWindowA)
{
    WIN32_PROCESS* p = wow_proc();
    int i, c = a[0] ? find_class(a[0]) : -1;
    if (a[0] && c < 0) return 0;
    for (i = 0; i < WIN32_MAX_WINDOWS; i++)
        if (p->windows[i].used && !p->windows[i].isChild && (!a[0] || gui()->win[i].cls == c) &&
            (!a[1] || strcmp(p->windows[i].title, P32(a[1])) == 0)) return HWND0 + (DWORD)i;
    return 0;
}
/**
 *  창마다 함수 부르기. a[0] = 함수, a[1] = 넘길 값
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_EnumWindows()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 곳 : h32_EnumThreadWindows()
 *  호출하는 함수 : wow_proc(), WoW64_Call32
 */
H(EnumWindows)
{
    WIN32_PROCESS* p = wow_proc();
    DWORD i, args[2];
    for (i = 0; i < WIN32_MAX_WINDOWS; i++)
        if (p->windows[i].used && !p->windows[i].isChild)
            { args[0] = HWND0 + i; args[1] = a[1]; if (!WoW64_Call32(a[0], 2, args)) break; }
    return 1;
}
/**
 *  스레드의 창마다 함수 부르기. a[1] = 함수, a[2] = 넘길 값
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_EnumThreadWindows()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : h32_EnumWindows()
 */
H(EnumThreadWindows) { DWORD b[2] = { a[1], a[2] }; return h32_EnumWindows(b); }
/**
 *  안에 있는 창마다 함수 부르기. a[0] = 부모, a[1] = 함수, a[2] = 넘길 값
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_EnumChildWindows()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : wow_proc(), gui(), WoW64_Call32
 */
H(EnumChildWindows)
{
    WIN32_PROCESS* p = wow_proc();
    DWORD i, args[2];
    for (i = 0; i < WIN32_MAX_WINDOWS; i++)
        if (p->windows[i].used && a[0] && gui()->win[i].parent == a[0])
            { args[0] = HWND0 + i; args[1] = a[2]; if (!WoW64_Call32(a[1], 2, args)) break; }
    return 1;
}
/**
 *  창을 만든 스레드 얻기. a[0] = 창, a[1] = 프로그램 ID를 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 스레드 ID
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetWindowThreadProcessId()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : wow_teb(), winx(), gui()
 */
H(GetWindowThreadProcessId) { if (a[1]) *(DWORD*)P32(a[1]) = wow_teb()[8]; return winx(a[0]) ? gui()->uiTid : 0; }
/**
 *  활성 창 얻기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 창 핸들. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetActiveWindow()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : win64(), wow_proc()
 */
H(GetActiveWindow)  { (void)a; WIN32_WINDOW* w = win64(A32(wow_proc()->activeHwnd)); return w ? A32(wow_proc()->activeHwnd) : 0; }
/**
 *  창을 맨 앞으로 가져오기. a[0] = 창
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetForegroundWindow()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 곳 : h32_BringWindowToTop()
 *  호출하는 함수 : window_active()
 */
H(SetForegroundWindow) { QWORD r = W64("SetForegroundWindow", a[0]); window_active(a[0]); return r; }
/**
 *  창을 맨 앞으로 가져오기. a[0] = 창
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_BringWindowToTop()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : h32_SetForegroundWindow()
 */
H(BringWindowToTop) { return h32_SetForegroundWindow(a); }
/**
 *  키보드 입력을 받을 창 정하기. a[0] = 창
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 앞서 받던 창
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetFocus()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : window_active()
 */
H(SetFocus)         { QWORD r = W64("SetFocus", (QWORD)(long)(int)a[0]); window_active(a[0]); return r; }
/**
 *  활성 창 바꾸기. a[0] = 창
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 앞의 활성 창
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetActiveWindow()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : wow_proc(), win64()
 */
H(SetActiveWindow)  { DWORD o = A32(wow_proc()->activeHwnd); if (win64(a[0])) W64("SetForegroundWindow", a[0]); return o; }
/**
 *  마지막에 쓴 뜨는 창 얻기. 그 창 자신을 준다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - a[0]
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetLastActivePopup()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(GetLastActivePopup) { return a[0]; }
/**
 *  창의 상태와 위치 얻기. a[0] = 창, a[1] = 결과. 늘 보통 크기라고 답한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetWindowPlacement()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : memset()
 */
H(GetWindowPlacement)
{
    DWORD* w = (DWORD*)P32(a[1]);
    memset(w + 1, 0, 40);
    w[2] = 1;
    return W64("GetWindowRect", a[0], w + 7);
}
/**
 *  창이 입력을 받을 수 있는지 묻기. a[0] = 창
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 받을 수 있으면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_IsWindowEnabled()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : win64(), wow_proc()
 */
H(IsWindowEnabled)  { WIN32_WINDOW* w = win64(a[0]); return (w && !(w->isChild && wow_proc()->controls[w->ctrlIdx].disabled)) ? 1 : 0; }
/**
 *  화면의 위치에 있는 창 얻기. 위치를 보지 않고 활성 창을 준다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 창 핸들
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_WindowFromPoint()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : wow_proc()
 */
H(WindowFromPoint)  { (void)a; return A32(wow_proc()->activeHwnd); }
/**
 *  창 안의 위치에 있는 컨트롤 얻기. a[0] = 창, a[1] a[2] = 위치
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 컨트롤. 없으면 창 자신
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_ChildWindowFromPoint()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : wow_proc(), gui()
 */
H(ChildWindowFromPoint)
{
    WIN32_PROCESS* p = wow_proc();
    int i;
    for (i = 0; i < WIN32_MAX_WINDOWS; i++)
        if (p->windows[i].used && p->windows[i].isChild && gui()->win[i].parent == a[0])
        {
            WIN32_CONTROL* c = &p->controls[p->windows[i].ctrlIdx];
            if ((int)a[1] >= c->x && (int)a[1] < c->x + c->w && (int)a[2] >= c->y && (int)a[2] < c->y + c->h) return HWND0 + (DWORD)i;
        }
    return a[0];
}
/**
 *  한 창의 좌표를 다른 창의 좌표로 바꾸기. a[0] = 원래 창, a[1] = 대상 창, a[2] = 점들, a[3] = 점의 수
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 옮긴 거리(아래 16비트 가로, 위 16비트 세로)
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_MapWindowPoints()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(MapWindowPoints)
{
    W32_POINT z = { 0, 0 };
    DWORD i;
    W32_POINT* p = (W32_POINT*)P32(a[2]);
    if (a[0]) W64("ClientToScreen", a[0], &z);
    if (a[1]) W64("ScreenToClient", a[1], &z);
    for (i = 0; i < a[3]; i++) { p[i].x += z.x; p[i].y += z.y; }
    // [비트] 아래 16비트 = 옮긴 가로 거리, 위 16비트 = 옮긴 세로 거리
    return ((DWORD)(z.y & 0xFFFF) << 16) | (DWORD)(z.x & 0xFFFF);
}
/**
 *  창에 이름 붙은 값 달아 두기. a[0] = 창, a[1] = 이름, a[2] = 값. 없어진 창의 자리는 다시 쓴다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetPropA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : gui(), sprintf(), copyn(), wow_stricmp(), winx(), strcpy()
 */
H(SetPropA)
{
    WOW64_GUI* g = gui();
    char nm[60];
    int i, f = -1;
    if (a[1] < 0x10000U) sprintf(nm, "#%d", a[1]); else copyn(nm, P32(a[1]), sizeof(nm));
    for (i = 0; i < MAX_PROP; i++)
    {
        if (g->prop[i].hwnd == a[0] && wow_stricmp(g->prop[i].name, nm) == 0) { f = i; break; }
        if (f < 0 && (!g->prop[i].hwnd || !winx(g->prop[i].hwnd))) f = i;
    }
    if (f < 0) return 0;
    g->prop[f].hwnd = a[0]; g->prop[f].val = a[2]; strcpy(g->prop[f].name, nm);
    return 1;
}
/**
 *  창에 달린 이름 붙은 값 찾기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : GUI_PROP* - 값의 자리. 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetPropA() → prop_of()
 *  호출하는 곳 : h32_GetPropA(), h32_RemovePropA()
 *  호출하는 함수 : gui(), sprintf(), copyn(), wow_stricmp()
 */
static GUI_PROP* prop_of(DWORD* a)
{
    WOW64_GUI* g = gui();
    char nm[60];
    int i;
    if (a[1] < 0x10000U) sprintf(nm, "#%d", a[1]); else copyn(nm, P32(a[1]), sizeof(nm));
    for (i = 0; i < MAX_PROP; i++)
        if (g->prop[i].hwnd == a[0] && wow_stricmp(g->prop[i].name, nm) == 0) return &g->prop[i];
    return NULL;
}
/**
 *  창에 달린 값 얻기. a[0] = 창, a[1] = 이름
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 값. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetPropA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : prop_of()
 */
H(GetPropA)    { GUI_PROP* p = a[0] ? prop_of(a) : NULL; return p ? p->val : 0; }
/**
 *  창에 달린 값 떼기. a[0] = 창, a[1] = 이름
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 떼어 낸 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_RemovePropA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : prop_of()
 */
H(RemovePropA) { GUI_PROP* p = a[0] ? prop_of(a) : NULL; DWORD v = p ? p->val : 0; if (p) p->hwnd = 0; return v; }
/**
 *  창을 다시 그릴 필요가 없다고 표시하기. a[0] = 창
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_ValidateRect()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : win64()
 */
H(ValidateRect) { WIN32_WINDOW* w = win64(a[0]); if (w) w->needsPaint = FALSE; return 1; }
/**
 *  다시 그려야 할 범위 얻기. a[0] = 창, a[1] = 결과. 있으면 늘 창 안쪽 전체다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 다시 그려야 하면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetUpdateRect()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : win64(), memset()
 */
H(GetUpdateRect)
{
    WIN32_WINDOW* w = win64(a[0]);
    if (a[1]) memset(P32(a[1]), 0, 16);
    if (!w || !w->needsPaint) return 0;
    if (a[1]) W64("GetClientRect", a[0], P32(a[1]));
    return 1;
}
/**
 *  창을 다시 그리게 하기. a[0] = 창
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_RedrawWindow()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(RedrawWindow) { return W64("InvalidateRect", a[0], 0, 1); }

/**
 *  그리기 시작하기. a[0] = 창, a[1] = 결과(PAINTSTRUCT 64바이트). 32비트 모양으로 다시 담는다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - DC 핸들
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_BeginPaint()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : memset(), memcpy()
 */
H(BeginPaint)
{
    DWORD* o = (DWORD*)P32(a[1]);
    W32_PAINTSTRUCT ps;
    memset(&ps, 0, sizeof(ps));
    DWORD hdc = (DWORD)W64("BeginPaint", a[0], &ps);
    if (o)
    {
        memset(o, 0, 64);
        o[0] = hdc;
        memcpy(o + 2, &ps.rcPaint, 16);
    }
    return hdc;
}
/**
 *  그리기 끝내기. a[0] = 창, a[1] = PAINTSTRUCT. DirectDraw를 쓰는 게임이면 그림도 다시 내보낸다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_EndPaint()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : memset(), wow_com_expose(), wow_state()
 */
H(EndPaint)
{
    W32_PAINTSTRUCT ps;
    memset(&ps, 0, sizeof(ps));
    if (a[1]) ps.hdc = P32(*(DWORD*)P32(a[1]));
    W64("EndPaint", a[0], &ps);
    wow_com_expose(wow_state());
    return 1;
}

// ============================================================================
// Messages
// ============================================================================
/**
 *  프로그램이 받을 메시지 줄에 하나 넣기
 *
 *  기능   : 타이머, 마우스 이동, 다시 그리기는 같은 것이 이미 있으면 새 내용으로 바꾼다. 줄은 256개까지다.
 *  입력   : g (WOW64_GUI*) - 32비트 프로그램 하나의 창 상태(WOW64_GUI)
 *           m (const W32_MSG*) - 메시지
 *           tid (DWORD) - 받을 스레드
 *           front (BOOL) - TRUE이면 맨 앞에 넣는다
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_PostThreadMessageA() → pend_add()
 *  호출하는 곳 : msg_adapt(), msg_fetch(), h32_PostThreadMessageA(), h32_PostQuitMessage(), dlg_run()
 *  호출하는 함수 : Lock(), Unlock()
 */
static void pend_add(WOW64_GUI* g, const W32_MSG* m, DWORD tid, BOOL front)
{
    int i;
    Lock(&g->lock);
    // Of these, one message is enough
    if (m->message == W32_WM_TIMER || m->message == W32_WM_MOUSEMOVE || m->message == W32_WM_PAINT)
        for (i = 0; i < g->pendCount; i++)
            if (g->pend[i].m.message == m->message && g->pend[i].m.hwnd == m->hwnd && g->pend[i].m.wParam == m->wParam && g->pend[i].tid == tid)
            {
                g->pend[i].m = *m;
                Unlock(&g->lock);
                return;
            }
    if (g->pendCount < MAX_PEND)
    {
        if (front) for (i = g->pendCount; i > 0; i--) g->pend[i] = g->pend[i - 1];
        GUI_PEND* p = &g->pend[front ? 0 : g->pendCount];
        p->m = *m;
        p->tid = tid;
        g->pendCount++;
    }
    Unlock(&g->lock);
}

/**
 *  메시지가 받을 조건에 맞는지 확인. WM_QUIT는 늘 맞는다
 *
 *  입력   : m (const W32_MSG*) - 메시지
 *           f (const DWORD*) - 받을 조건 : 창, 첫 번호, 끝 번호(모두 0이면 아무것이나)
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetMessageA() → msg_fetch() → msg_match()
 *  호출하는 곳 : msg_fetch()
 */
static BOOL msg_match(const W32_MSG* m, const DWORD* f)      // f: hwnd, first, last
{
    if (m->message == W32_WM_QUIT) return TRUE;
    if (f[0] && f[0] != 0xFFFFFFFFU && A32(m->hwnd) != f[0]) return FALSE;
    return (!f[1] && !f[2]) || (m->message >= f[1] && m->message <= f[2]);
}

/**
 *  메시지를 옛 프로그램이 바라는 모양으로 고치기
 *
 *  기능   : 키 메시지에는 스캔 코드, 확장 키, 되풀이, Alt 표시를 넣고, Alt와 함께 누른 키는 WM_SYSKEYDOWN으로 바꾼다. Enter, Esc, Tab,
 *           Backspace와 Ctrl+글자는 WM_CHAR도 만든다. 0.5초 안에 5픽셀 안쪽을 다시 누르면 더블 클릭으로 바꾼다.
 *  입력   : g (WOW64_GUI*) - 32비트 프로그램 하나의 창 상태(WOW64_GUI)
 *           m (W32_MSG*) - 메시지
 *  출력   : m (W32_MSG*) - 메시지
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetMessageA() → msg_fetch() → msg_adapt()
 *  호출하는 곳 : msg_fetch()
 *  호출하는 함수 : wow_proc(), pend_add(), winx(), GetTickCount()
 */
static void msg_adapt(WOW64_GUI* g, W32_MSG* m)
{
    BYTE* keys = wow_proc()->keyState;
    // [비트] 가상 키 번호는 아래 8비트만 쓴다
    DWORD vk = (DWORD)m->wParam & 255;
    if (m->message == W32_WM_KEYDOWN || m->message == W32_WM_KEYUP)
    {
        static const BYTE scan[] = "\0\0\0\0\0\0\0\0\x0E\x0F\0\0\0\x1C\0\0\x2A\x1D\x38";
        BOOL up = (m->message == W32_WM_KEYUP) ? TRUE : FALSE, alt = keys[W32_VK_MENU] ? TRUE : FALSE;
        DWORD lp = 1;
        // [비트] lParam의 비트 16~23 = 스캔 코드
        if (vk < sizeof(scan) - 1) lp |= (DWORD)scan[vk] << 16;
        else if (vk == W32_VK_ESCAPE) lp |= 1U << 16;
        // [비트] lParam의 비트 24 = 확장 키(화살표, Home 등). 비트 30 = 앞서 눌려 있었음, 비트 31 = 떼는 것
        if (vk >= 0x21 && vk <= 0x2E) lp |= 1U << 24;
        if (up) lp |= 0xC0000000U;
        else if (g->keyDown[vk]) lp |= 1U << 30;
        g->keyDown[vk] = up ? 0 : 1;
        // [비트] 비트 29 = Alt가 눌려 있음. 메시지 번호에 4를 더하면 WM_SYSKEYDOWN, WM_SYSKEYUP이 된다
        if (alt || vk == W32_VK_MENU || vk == 0x79) { m->message += 4; if (alt) lp |= 1U << 29; }   // Alt combinations, F10
        m->lParam = (W32_LPARAM)(int)lp;
        if (!up && !alt && (vk == 8 || vk == 9 || vk == 13 || vk == 27))
        {
            W32_MSG c = *m;
            c.message = W32_WM_CHAR;
            c.wParam = vk;
            pend_add(g, &c, g->uiTid, TRUE);
        }
        else if (!up && keys[W32_VK_CONTROL] && vk >= 'A' && vk <= 'Z')
        {
            W32_MSG c = *m;
            c.message = W32_WM_CHAR;
            c.wParam = vk - 64;
            pend_add(g, &c, g->uiTid, TRUE);
        }
    }
    else if (m->message == W32_WM_CHAR)
    {
        if (keys[W32_VK_MENU]) m->message = 0x106;
        m->lParam = 1;
    }
    else if (m->message == W32_WM_LBUTTONDOWN || m->message == W32_WM_RBUTTONDOWN)
    {
        GUI_WIN* w = winx(A32(m->hwnd));
        DWORD now = (DWORD)GetTickCount(), pos = (DWORD)m->lParam;
        // [비트] lParam의 아래 16비트 = X, 위 16비트 = Y(둘 다 부호가 있는 값)
        int dx = (short)pos - (short)g->clickPos, dy = (short)(pos >> 16) - (short)(g->clickPos >> 16);
        // [비트] 클래스 모양의 비트 3(CS_DBLCLKS)이 있는 창에만 더블 클릭을 만든다
        if (w && w->cls >= 0 && (g->cls[w->cls].w[0] & 8) && g->clickMsg == m->message && g->clickHwnd == A32(m->hwnd) &&
            now - g->clickTime < 500 && dx > -5 && dx < 5 && dy > -5 && dy < 5)
        {
            m->message += 2;                                // double click
            g->clickMsg = 0;
        }
        else { g->clickMsg = m->message; g->clickHwnd = A32(m->hwnd); }
        g->clickTime = now;
        g->clickPos = pos;
    }
    else if (m->message == W32_WM_TIMER)
    {
        int i;
        for (i = 0; i < WIN32_MAX_TIMERS; i++)
            if (g->timer[i].cb && g->timer[i].hwnd == A32(m->hwnd) && g->timer[i].id == (DWORD)m->wParam) m->lParam = (W32_LPARAM)g->timer[i].cb;
    }
}

/**
 *  조건에 맞는 메시지 하나 얻기
 *
 *  기능   : 이 스레드의 줄을 먼저 보고, 창을 만든 스레드이면 64비트 쪽 큐에서도 가져온다. 조건에 맞지 않는 것은 줄에 넣어 둔다.
 *  입력   : f (const DWORD*) - 받을 조건 : 창, 첫 번호, 끝 번호(모두 0이면 아무것이나)
 *           remove (BOOL) - FALSE이면 줄에 남겨 둔다
 *  출력   : m (W32_MSG*) - 메시지
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetMessageA() → msg_fetch()
 *  호출하는 곳 : h32_PeekMessageA(), h32_GetMessageA(), has_message(), dlg_run()
 *  호출하는 함수 : gui(), wow_teb(), Lock(), msg_match(), Unlock(), memset(), msg_adapt(), pend_add()
 */
static BOOL msg_fetch(W32_MSG* m, const DWORD* f, BOOL remove)
{
    WOW64_GUI* g = gui();
    DWORD tid = wow_teb()[9];
    int i, n;
    Lock(&g->lock);
    for (i = 0; i < g->pendCount; i++)
        if (g->pend[i].tid == tid && msg_match(&g->pend[i].m, f))
        {
            *m = g->pend[i].m;
            if (remove) for (g->pendCount--; i < g->pendCount; i++) g->pend[i] = g->pend[i + 1];
            Unlock(&g->lock);
            return TRUE;
        }
    Unlock(&g->lock);
    if (tid != (g->uiTid ? g->uiTid : wow_teb()[8])) return FALSE;
    for (n = 0; n < 64; n++)
    {
        memset(m, 0, sizeof(*m));
        if (!(DWORD)W64("PeekMessageA", m, 0, 0, 0, 1)) return FALSE;
        if (!g->uiTid) g->uiTid = tid;
        msg_adapt(g, m);
        if (msg_match(m, f))
        {
            if (!remove) pend_add(g, m, tid, TRUE);
            return TRUE;
        }
        pend_add(g, m, tid, FALSE);
    }
    return FALSE;
}
/**
 *  메시지를 프로그램이 준 자리에 32비트 모양으로 담기. 시각과 마우스 위치도 채운다
 *
 *  입력   : g (WOW64_GUI*) - 32비트 프로그램 하나의 창 상태(WOW64_GUI)
 *           m (const W32_MSG*) - 메시지
 *           out (DWORD) - MSG를 받을 곳의 32비트 주소(0 가능)
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetMessageA() → msg_out()
 *  호출하는 곳 : h32_PeekMessageA(), h32_GetMessageA(), dlg_run()
 *  호출하는 함수 : GetCursorPosition(), wow_proc(), GetTickCount()
 */
static void msg_out(WOW64_GUI* g, const W32_MSG* m, DWORD out)
{
    DWORD* o = (DWORD*)P32(out);
    int x = 0, y = 0;
    GetCursorPosition(&x, &y);
    if (wow_proc()->fsW) { x = wow_proc()->cursorX; y = wow_proc()->cursorY; }
    g->lastTime = m->time ? m->time : (DWORD)GetTickCount();
    // [비트] 아래 16비트 = X, 위 16비트 = Y
    g->lastPos = ((DWORD)(y & 0xFFFF) << 16) | (DWORD)(x & 0xFFFF);
    if (!o) return;
    o[0] = A32(m->hwnd); o[1] = m->message; o[2] = (DWORD)m->wParam; o[3] = (DWORD)m->lParam; o[4] = g->lastTime;
    o[5] = (DWORD)x; o[6] = (DWORD)y;
}
/**
 *  기다리지 않고 메시지 얻기. a[0] = 결과, a[1] = 창, a[2] a[3] = 번호 범위, a[4] = 꺼낼지
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 있으면 1
 *  콜스택 : 32비트 앱의 메시지 반복 → PeekMessageA → WoW64_DispatchAPI() → h32_PeekMessageA() → msg_fetch() → w32_PeekMessageA() → pump_events()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : msg_fetch(), send_msg(), msg_out(), gui()
 */
H(PeekMessageA)
{
    W32_MSG m;
    // [비트] 비트 0(PM_REMOVE) : 메시지를 큐에서 꺼낸다
    if (!msg_fetch(&m, a + 1, (a[4] & 1) ? TRUE : FALSE)) return 0;
    // [비트] WM_SETCURSOR의 lParam : 아래 16비트 = 창의 안쪽(HTCLIENT = 1), 위 16비트 = 까닭이 된 메시지
    if ((a[4] & 1) && m.message == W32_WM_MOUSEMOVE) send_msg(A32(m.hwnd), 0x20, A32(m.hwnd), 1 | (W32_WM_MOUSEMOVE << 16));
    msg_out(gui(), &m, a[0]);
    return 1;
}
/**
 *  메시지가 올 때까지 기다려 얻기. a[0] = 결과, a[1] = 창, a[2] a[3] = 번호 범위
 *
 *  기능   : WM_QUIT 없이 마지막 창을 닫은 프로그램은 3초 뒤에 끝나게 한다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - WM_QUIT이면 0, 아니면 1
 *  콜스택 : 32비트 앱의 메시지 반복 → GetMessageA → WoW64_DispatchAPI() → h32_GetMessageA() → msg_fetch() → w32_PeekMessageA() → pump_events()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : gui(), wow_proc(), msg_fetch(), wow_teb(), GetTickCount(), memset(), Sleep(), send_msg(), msg_out()
 */
H(GetMessageA)
{
    WOW64_GUI* g = gui();
    WIN32_PROCESS* p = wow_proc();
    W32_MSG m;
    int i;
    QWORD empty = 0;
    while (!msg_fetch(&m, a + 1, TRUE))
    {
        // A program that closed its last window without WM_QUIT would stay forever
        for (i = 0; i < WIN32_MAX_WINDOWS && !(p->windows[i].used && !p->windows[i].isChild); i++) ;
        if (i == WIN32_MAX_WINDOWS && p->activeHwnd && wow_teb()[9] == g->uiTid)
        {
            if (!empty) empty = GetTickCount();
            else if (GetTickCount() - empty > 3000) { memset(&m, 0, sizeof(m)); m.message = W32_WM_QUIT; break; }
        }
        else empty = 0;
        Sleep(1);
    }
    // [비트] WM_SETCURSOR의 lParam : 아래 16비트 = 창의 안쪽(HTCLIENT = 1), 위 16비트 = 까닭이 된 메시지
    if (m.message == W32_WM_MOUSEMOVE) send_msg(A32(m.hwnd), 0x20, A32(m.hwnd), 1 | (W32_WM_MOUSEMOVE << 16));
    msg_out(g, &m, a[0]);
    return m.message == W32_WM_QUIT ? 0 : 1;
}
/**
 *  받을 메시지가 있는지 확인(꺼내지 않는다)
 *
 *  입력   : 없음
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_WaitMessage() → has_message()
 *  호출하는 곳 : h32_WaitMessage(), h32_GetQueueStatus(), h32_GetInputState(), h32_MsgWaitForMultipleObjects(), h32_GetAsyncKeyState()
 *  호출하는 함수 : msg_fetch()
 */
static BOOL has_message(void)
{
    static const DWORD all[3] = { 0, 0, 0 };
    W32_MSG m;
    return msg_fetch(&m, all, FALSE);
}
/**
 *  메시지가 올 때까지 기다리기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_WaitMessage()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : has_message(), Sleep()
 */
H(WaitMessage)      { (void)a; while (!has_message()) Sleep(1); return 1; }
/**
 *  큐에 있는 메시지의 종류 묻기. a[0] = 알고 싶은 종류. 하나라도 있으면 바라던 것이 모두 있다고 답한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 종류 비트. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetQueueStatus()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : has_message()
 */
// [비트] 위 16비트 = 지금 큐에 있는 종류, 아래 16비트 = 새로 들어온 종류. 둘을 같게 답한다
H(GetQueueStatus)   { return has_message() ? (a[0] << 16) | a[0] : 0; }
/**
 *  입력 메시지가 있는지 묻기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 있으면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetInputState()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : has_message()
 */
H(GetInputState)    { (void)a; return has_message(); }
/**
 *  개체나 메시지를 기다리기. a[0] = 개수, a[1] = 핸들 배열, a[3] = 기다릴 시간
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 개체의 순서. 메시지가 왔으면 개수, 시간이 다 되면 0x102
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_MsgWaitForMultipleObjects()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 곳 : h32_MsgWaitForMultipleObjectsEx()
 *  호출하는 함수 : GetTickCount(), has_message(), Sleep()
 */
H(MsgWaitForMultipleObjects)
{
    DWORD i, *h = (DWORD*)P32(a[1]), n = a[0];
    QWORD start = GetTickCount();
    while (1)
    {
        for (i = 0; i < n; i++) if ((DWORD)W64("WaitForSingleObject", h[i], 0) == 0) return i;
        if (has_message()) return n;
        if (a[3] != 0xFFFFFFFFU && GetTickCount() - start >= a[3]) return 0x102;
        Sleep(1);
    }
}
/**
 *  개체나 메시지를 기다리기(인자의 순서만 다르다). a[2] = 기다릴 시간
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - MsgWaitForMultipleObjects와 같다
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_MsgWaitForMultipleObjectsEx()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : h32_MsgWaitForMultipleObjects()
 */
H(MsgWaitForMultipleObjectsEx) { DWORD b[5] = { a[0], a[1], FALSE, a[2], a[3] }; return h32_MsgWaitForMultipleObjects(b); }
/**
 *  메시지를 창 프로시저에 보내기. a[0] = MSG. 함수가 있는 타이머이면 그 함수를 부른다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 창 프로시저가 돌려준 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_DispatchMessageA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 곳 : dlg_run()
 *  호출하는 함수 : GetTickCount(), WoW64_Call32, memset()
 */
H(DispatchMessageA)
{
    DWORD* m = (DWORD*)P32(a[0]);
    if (!m) return 0;
    if (m[1] == W32_WM_TIMER && m[3])
    {
        DWORD args[4] = { m[0], m[1], m[2], (DWORD)GetTickCount() };
        return WoW64_Call32(m[3], 4, args);
    }
    W32_MSG q;
    memset(&q, 0, sizeof(q));
    q.hwnd = P32(m[0]); q.message = m[1]; q.wParam = m[2]; q.lParam = (W32_LPARAM)(int)m[3]; q.time = m[4];
    return W64("DispatchMessageA", &q);
}
/**
 *  스레드의 줄에 메시지 넣기. a[0] = 스레드 ID, a[1]~a[3] = 메시지
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_PostThreadMessageA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 곳 : h32_PostMessageA()
 *  호출하는 함수 : gui(), memset(), GetTickCount(), pend_add()
 */
H(PostThreadMessageA)
{
    WOW64_GUI* g = gui();
    W32_MSG m;
    memset(&m, 0, sizeof(m));
    m.message = a[1]; m.wParam = a[2]; m.lParam = (W32_LPARAM)(int)a[3]; m.time = (DWORD)GetTickCount();
    pend_add(g, &m, a[0], FALSE);
    return 1;
}
/**
 *  메시지 반복을 끝내라고 알리기. a[0] = 종료 코드
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_PostQuitMessage()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : memset(), pend_add(), gui(), wow_teb()
 */
H(PostQuitMessage)
{
    W32_MSG m;
    memset(&m, 0, sizeof(m));
    m.message = W32_WM_QUIT; m.wParam = a[0];
    pend_add(gui(), &m, wow_teb()[9], FALSE);
    return 0;
}
/**
 *  창의 큐에 메시지 넣기. a[0] = 창(0이면 이 스레드), a[1]~a[3] = 메시지
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_PostMessageA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : wow_teb(), h32_PostThreadMessageA()
 */
H(PostMessageA) { if (a[0] == 0) { DWORD b[4] = { wow_teb()[9], a[1], a[2], a[3] }; return h32_PostThreadMessageA(b); } return W64("PostMessageA", a[0], a[1], a[2], S32(a[3])); }
/**
 *  창에 메시지를 보내고 답 받기. a[0] = 창, a[1]~a[3] = 메시지. 컨트롤이면 바꿔 끼운 창 프로시저를 먼저 부른다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 돌려준 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SendMessageA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 곳 : h32_SendMessageTimeoutA(), h32_SendDlgItemMessageA(), h32_CheckDlgButton(), h32_IsDlgButtonChecked()
 *  호출하는 함수 : win64(), winx(), WoW64_Call32, wow_proc(), send_msg()
 */
H(SendMessageA)
{
    WIN32_WINDOW* w = win64(a[0]);
    if (w && w->isChild)
    {
        GUI_WIN* x = winx(a[0]);
        if (x->wndProc) return WoW64_Call32(x->wndProc, 4, a);
        if (a[1] == 0xF0) return wow_proc()->controls[w->ctrlIdx].pressed;       // BM_GETCHECK
        if (a[1] == 0xF1) { wow_proc()->controls[w->ctrlIdx].pressed = a[2] ? TRUE : FALSE; return 0; }
        return W64("SendMessageA", a[0], a[1], a[2], P32(a[3]));
    }
    return send_msg(a[0], a[1], a[2], a[3]);
}
/**
 *  시간을 정해 메시지 보내기. 시간은 보지 않는다. a[6] = 답을 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SendMessageTimeoutA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : h32_SendMessageA()
 */
H(SendMessageTimeoutA) { QWORD r = h32_SendMessageA(a); if (a[6]) *(DWORD*)P32(a[6]) = (DWORD)r; return 1; }
/**
 *  창 프로시저 직접 부르기. a[0] = 함수, a[1]~a[4] = 창과 메시지
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 돌려준 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CallWindowProcA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : WoW64_Call32
 */
H(CallWindowProcA)     { return a[0] ? WoW64_Call32(a[0], 4, a + 1) : 0; }
/**
 *  마지막 메시지 때의 마우스 위치 얻기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 아래 16비트 X, 위 16비트 Y
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetMessagePos()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : gui()
 */
H(GetMessagePos)       { (void)a; return gui()->lastPos; }
/**
 *  마지막 메시지의 시각 얻기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 밀리초
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetMessageTime()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : gui()
 */
H(GetMessageTime)      { (void)a; return gui()->lastTime; }
/**
 *  이름으로 메시지 번호 만들기(32개까지). a[0] = 이름. 같은 이름이면 같은 번호다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 번호(0xC100부터). 자리가 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_RegisterWindowMessageA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : gui(), copyn(), wow_stricmp()
 */
H(RegisterWindowMessageA)
{
    WOW64_GUI* g = gui();
    DWORD i;
    for (i = 0; i < 32; i++)
    {
        if (!g->msgName[i][0]) copyn(g->msgName[i], P32(a[0]), 40);
        if (wow_stricmp(g->msgName[i], P32(a[0])) == 0) return 0xC100 + i;
    }
    return 0;
}
/**
 *  타이머 만들기. a[0] = 창, a[1] = 번호, a[2] = 간격(10밀리초 이상), a[3] = 부를 함수(0이면 WM_TIMER)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 타이머 번호. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetTimer()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : gui()
 */
H(SetTimer)
{
    WOW64_GUI* g = gui();
    DWORD id = (DWORD)W64("SetTimer", a[0], a[1], a[2] < 10 ? 10 : a[2], 0);
    int i, f = -1;
    for (i = 0; i < WIN32_MAX_TIMERS; i++)
    {
        if (g->timer[i].cb && g->timer[i].hwnd == a[0] && g->timer[i].id == id) { f = i; break; }
        if (!g->timer[i].cb && f < 0) f = i;
    }
    if (id && f >= 0) { g->timer[f].hwnd = a[0]; g->timer[f].id = id; g->timer[f].cb = a[3]; }
    return id;
}
/**
 *  타이머 없애기. a[0] = 창, a[1] = 번호
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_KillTimer()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : gui()
 */
H(KillTimer)
{
    WOW64_GUI* g = gui();
    int i;
    for (i = 0; i < WIN32_MAX_TIMERS; i++)
        if (g->timer[i].cb && g->timer[i].hwnd == a[0] && g->timer[i].id == a[1]) g->timer[i].cb = 0;
    return W64("KillTimer", a[0], a[1]);
}
/**
 *  창 프로시저가 처리하지 않은 메시지의 기본 동작. a[0] = 창, a[1]~a[3] = 메시지
 *
 *  기능   : WM_CLOSE는 창을 없애고, WM_SETTEXT와 WM_GETTEXT는 제목을 다루며, WM_NCCREATE와 WM_ERASEBKGND 등은 1로 답한다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 메시지마다 정해진 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_DefWindowProcA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 곳 : h32_DialogProc(), wow_gui_init()(주소를 넘김)
 *  호출하는 함수 : win64(), h32_DestroyWindow()
 */
H(DefWindowProcA)
{
    WIN32_WINDOW* w = win64(a[0]);
    switch (a[1])
    {
        case 0x10:  return h32_DestroyWindow(a), 0;
        case 0x0C:  W64("SetWindowTextA", a[0], P32(a[3])); return 1;
        case 0x0D:  return W64("GetWindowTextA", a[0], P32(a[3]), a[2]);
        case 0x0E:  return W64("GetWindowTextLengthA", a[0]);
        case 0x0F:  if (w) w->needsPaint = FALSE; return 0;
        case 0x14: case 0x81: case 0x84: case 0x86: return 1;       // erase, create, hit test, activate
    }
    return 0;
}

// ============================================================================
// Input
// ============================================================================
/**
 *  키가 눌려 있는지 묻기. a[0] = 가상 키 번호
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 눌려 있으면 맨 위 비트가 1인 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetKeyState()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 곳 : h32_GetAsyncKeyState()
 *  호출하는 함수 : wow_proc()
 */
H(GetKeyState)      { return (a[0] < 256 && wow_proc()->keyState[a[0]]) ? 0xFFFF8000U : 0; }
/**
 *  지금 키가 눌려 있는지 묻기. a[0] = 가상 키 번호. 키만 묻는 반복에서도 새 입력이 반영되게 메시지를 먼저 받는다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 눌려 있으면 맨 위 비트가 1인 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetAsyncKeyState()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : wow_teb(), gui(), has_message(), h32_GetKeyState()
 */
H(GetAsyncKeyState)
{
    // The state changes when messages are taken; a loop that only asks for keys must see new ones, too
    if (wow_teb()[9] == gui()->uiTid) has_message();
    return h32_GetKeyState(a);
}
/**
 *  스캔 코드와 가상 키를 서로 바꾸기. a[0] = 번호, a[1] = 방향(0 키→스캔, 1 스캔→키, 2 키→글자)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 바꾼 번호. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_MapVirtualKeyA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 곳 : h32_GetKeyNameTextA()
 */
H(MapVirtualKeyA)
{
    static const char row[] = "\0\x1B" "1234567890\xBD\xBB\x08\x09QWERTYUIOP\xDB\xDD\x0D\x11" "ASDFGHJKL\xBA\xDE\xC0\x10\xDCZXCVBNM\xBC\xBE\xBF\0\0\x12 ";
    DWORD i;
    if (a[1] == 1 || a[1] == 3) return a[0] < sizeof(row) - 1 ? (BYTE)row[a[0]] : 0;
    if (a[1] == 2) return a[0];
    for (i = 1; i < sizeof(row) - 1; i++) if ((BYTE)row[i] == a[0]) return i;
    if (a[0] >= 0x70 && a[0] <= 0x79) return a[0] - 0x70 + 0x3B;
    return 0;
}
/**
 *  키의 이름 얻기. a[0] = 키 메시지의 lParam, a[1] = 결과, a[2] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetKeyNameTextA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : h32_MapVirtualKeyA(), sprintf(), copyn(), strlen()
 */
H(GetKeyNameTextA)
{
    // [비트] lParam의 비트 16~23에 있는 스캔 코드를 꺼낸다
    DWORD q[2] = { (a[0] >> 16) & 255, 1 }, vk = (DWORD)h32_MapVirtualKeyA(q);
    char t[8];
    if (vk >= '0' && vk <= 'Z') sprintf(t, "%c", vk); else sprintf(t, "K%d", q[0]);
    copyn(P32(a[1]), t, (int)a[2]);
    return strlen(P32(a[1]));
}
/**
 *  가상 키를 글자로 바꾸기. a[0] = 가상 키, a[2] = 키 상태, a[3] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수(0이나 1)
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_ToAscii()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(ToAscii)
{
    DWORD vk = a[0];
    // [비트] 키 상태의 맨 위 비트(0x80)가 "눌려 있음"이다. 16번은 Shift
    if (vk >= 'A' && vk <= 'Z' && !(((BYTE*)P32(a[2]))[16] & 0x80)) vk += 32;
    if (vk < 8 || (vk > 0x20 && vk < '0') || vk > 'z') return 0;
    *(WORD*)P32(a[3]) = (WORD)vk;
    return 1;
}
/**
 *  글자를 만드는 키 얻기. a[0] = 글자
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 가상 키(비트 8이 켜져 있으면 Shift와 함께)
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_VkKeyScanA()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
// [비트] 비트 8(0x100) = Shift를 함께 눌러야 하는 글자
H(VkKeyScanA) { DWORD c = a[0] & 255; if (c >= 'a' && c <= 'z') return c - 32; if (c >= 'A' && c <= 'Z') return c | 0x100; return c; }
/**
 *  마우스 모양 바꾸기. a[0] = 모양. 0이면 숨긴다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 앞의 모양
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetCursor()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : gui(), wow_proc()
 */
H(SetCursor)  { WOW64_GUI* g = gui(); DWORD o = g->cursor; g->cursor = a[0]; wow_proc()->cursorNone = a[0] ? FALSE : TRUE; return o; }
/**
 *  지금 마우스 모양 얻기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 모양
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetCursor()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : gui()
 */
H(GetCursor)  { (void)a; return gui()->cursor; }
/**
 *  마우스를 잡고 있는 창 얻기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 창. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetCapture()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : wow_proc()
 */
H(GetCapture)  { (void)a; return A32(wow_proc()->captureHwnd); }
/**
 *  마우스가 움직일 수 있는 범위 얻기. 늘 화면 전체다. a[0] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetClipCursor()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(GetClipCursor)
{
    int* r = (int*)P32(a[0]);
    r[0] = r[1] = 0;
    r[2] = (int)W64("GetSystemMetrics", 0); r[3] = (int)W64("GetSystemMetrics", 1);
    return 1;
}
/**
 *  화면 크기 같은 값 얻기. a[0] = 번호
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 값. 모르는 번호이면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetSystemMetrics()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(GetSystemMetrics)
{
    switch (a[0])
    {
        case 0: case 16: return W64("GetSystemMetrics", 0);
        case 1: case 17: return W64("GetSystemMetrics", 1);
        case 2: case 3: case 20: case 21: return 16;
        case 4: return WINDOW_TITLEBAR_HEIGHT;
        case 5: case 6: case 7: case 8: case 32: case 33: return 1;
        case 11: case 12: case 13: case 14: return 32;
        case 19: case 75: return 1;                         // mouse, wheel
        case 36: case 37: return 4;
        case 43: return 2;
        case 49: case 50: return 16;
    }
    return 0;
}
/**
 *  커서나 아이콘 올리기. 그림 없이 핸들만 만든다. a[1] = 이름이나 번호
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 핸들
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_LoadHandle()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
// [비트] 커서와 아이콘은 그림 없이 번호만 만든다 : 0x6800 + 리소스 번호의 아래 8비트
H(LoadHandle) { return a[1] ? 0x6800U + (a[1] & 0xFF) : 0; }           // cursors and icons are only numbers
/**
 *  그림 올리기. 커서와 아이콘만 핸들을 만들고 비트맵(종류 0)은 지원하지 않는다. a[1] = 이름, a[2] = 종류
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 핸들. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_LoadImageA()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(LoadImageA) { return a[2] ? 0x6800U + (a[1] & 0xFF) : 0; }

// ============================================================================
// Rectangles
// ============================================================================
#define R(i)  ((int*)P32(a[i]))
/**
 *  사각형 채우기. a[0] = 사각형, a[1]~a[4] = 왼쪽, 위, 오른쪽, 아래
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetRect()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(SetRect)       { int* r = R(0); r[0] = (int)a[1]; r[1] = (int)a[2]; r[2] = (int)a[3]; r[3] = (int)a[4]; return 1; }
/**
 *  사각형을 비우기. a[0] = 사각형
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetRectEmpty()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : memset()
 */
H(SetRectEmpty)  { memset(R(0), 0, 16); return 1; }
/**
 *  사각형 복사하기. a[0] = 결과, a[1] = 원본
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CopyRect()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : memcpy()
 */
H(CopyRect)      { memcpy(R(0), R(1), 16); return 1; }
/**
 *  사각형을 사방으로 키우기. a[0] = 사각형, a[1] = 가로, a[2] = 세로
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_InflateRect()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(InflateRect)   { int* r = R(0); r[0] -= (int)a[1]; r[1] -= (int)a[2]; r[2] += (int)a[1]; r[3] += (int)a[2]; return 1; }
/**
 *  사각형 옮기기. a[0] = 사각형, a[1] = 가로, a[2] = 세로
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_OffsetRect()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(OffsetRect)    { int* r = R(0); r[0] += (int)a[1]; r[1] += (int)a[2]; r[2] += (int)a[1]; r[3] += (int)a[2]; return 1; }
/**
 *  사각형이 비었는지 묻기. a[0] = 사각형
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 비었으면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_IsRectEmpty()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(IsRectEmpty)   { int* r = R(0); return r[0] >= r[2] || r[1] >= r[3]; }
/**
 *  두 사각형이 같은지 묻기. a[0], a[1]
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 같으면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_EqualRect()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : memcmp()
 */
H(EqualRect)     { return memcmp(R(0), R(1), 16) == 0; }
/**
 *  점이 사각형 안에 있는지 묻기. a[0] = 사각형, a[1] a[2] = 점
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 안에 있으면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_PtInRect()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(PtInRect)      { int* r = R(0); return (int)a[1] >= r[0] && (int)a[1] < r[2] && (int)a[2] >= r[1] && (int)a[2] < r[3]; }
/**
 *  두 사각형이 겹치는 부분 얻기. a[0] = 결과, a[1] a[2] = 사각형
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 겹치면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_IntersectRect()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : memset(), memcpy()
 */
H(IntersectRect)
{
    int *x = R(1), *y = R(2), r[4];
    r[0] = x[0] > y[0] ? x[0] : y[0]; r[1] = x[1] > y[1] ? x[1] : y[1];
    r[2] = x[2] < y[2] ? x[2] : y[2]; r[3] = x[3] < y[3] ? x[3] : y[3];
    BOOL ok = r[0] < r[2] && r[1] < r[3];
    if (!ok) memset(r, 0, 16);
    memcpy(R(0), r, 16);
    return ok;
}
/**
 *  두 사각형을 모두 감싸는 사각형 얻기. a[0] = 결과, a[1] a[2] = 사각형
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 비어 있지 않으면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_UnionRect()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : memcpy()
 */
H(UnionRect)
{
    int *x = R(1), *y = R(2), r[4];
    if (x[0] >= x[2] || x[1] >= x[3]) x = y;
    if (y[0] >= y[2] || y[1] >= y[3]) y = x;
    r[0] = x[0] < y[0] ? x[0] : y[0]; r[1] = x[1] < y[1] ? x[1] : y[1];
    r[2] = x[2] > y[2] ? x[2] : y[2]; r[3] = x[3] > y[3] ? x[3] : y[3];
    memcpy(R(0), r, 16);
    return r[0] < r[2] && r[1] < r[3];
}
#undef R

// ============================================================================
// Dialogs from templates
// ============================================================================
/**
 *  대화 상자 본보기에서 글자 하나 읽기
 *
 *  입력   : p (const WORD*) - 읽을 위치
 *           cap (int) - out의 크기
 *  출력   : out (char*) - 글자
 *           ord (DWORD*) - 글자 대신 번호이면(0xFFFF로 시작) 그 번호, 아니면 0
 *  반환   : const WORD* - 다음에 읽을 위치
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_DialogBoxParamA() → dlg_create() → tpl_text()
 *  호출하는 곳 : dlg_create()
 */
static const WORD* tpl_text(const WORD* p, char* out, int cap, DWORD* ord)
{
    int n = 0;
    *ord = 0;
    if (*p == 0xFFFF) { *ord = p[1]; out[0] = '\0'; return p + 2; }
    for (; *p; p++) if (n < cap - 1) out[n++] = *p < 256 ? (char)*p : '?';
    out[n] = '\0';
    return p + 1;
}
/**
 *  대화 상자 본보기(DLGTEMPLATE)로 창과 컨트롤 만들기
 *
 *  기능   : 옛 모양과 새 모양(DLGTEMPLATEEX)을 모두 읽는다. 대화 상자 단위는 두 배로 늘려 픽셀로 바꾸고 화면 가운데에 둔다. 다 만든 뒤 창을
 *           보이고 WM_INITDIALOG를 보낸다.
 *  입력   : inst (DWORD) - 모듈 핸들
 *           tpl (const void*) - 본보기
 *           parent (DWORD) - 부모 창
 *           proc (DWORD) - 대화 상자 함수
 *           param (DWORD) - WM_INITDIALOG에 넘길 값
 *           modal (BOOL) - 끝날 때까지 기다리는 대화 상자인지
 *  반환   : DWORD - 창 핸들. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_DialogBoxParamA() → dlg_create()
 *  호출하는 곳 : h32_DialogBoxParamA(), h32_DialogBoxIndirectParamA(), h32_CreateDialogParamA(), h32_CreateDialogIndirectParamA()
 *  호출하는 함수 : memcpy(), tpl_text(), create_window(), winx(), strcpy(), window_shown(), WoW64_Call32
 */
static DWORD dlg_create(DWORD inst, const void* tpl, DWORD parent, DWORD proc, DWORD param, BOOL modal)
{
    const WORD* p = (const WORD*)tpl;
    char cls[64], title[256];
    DWORD ord, i, style, count, focus = 0;
    short r[4];
    if (!p || !proc) return 0;
    BOOL ex = (p[0] == 1 && p[1] == 0xFFFF) ? TRUE : FALSE;
    if (ex) { style = *(const DWORD*)(p + 6); count = p[8]; memcpy(r, p + 9, 8); p += 13; }
    else { style = *(const DWORD*)p; count = p[4]; memcpy(r, p + 5, 8); p += 9; }
    p = tpl_text(p, cls, sizeof(cls), &ord);
    p = tpl_text(p, cls, sizeof(cls), &ord);
    p = tpl_text(p, title, sizeof(title), &ord);
    // [비트] 비트 6(DS_SETFONT)이면 글꼴의 크기와 이름이 더 들어 있으므로 건너뛴다
    if (style & 0x40) { p += ex ? 3 : 1; while (*p++) ; }
    int sw = (int)W64("GetSystemMetrics", 0), sh = (int)W64("GetSystemMetrics", 1);
    int w = r[2] * 2 + 4, h = r[3] * 2 + WINDOW_TITLEBAR_HEIGHT + 2;
    static const char dlgClass[] = "JGDIALOG";
    // [비트] 대화 상자는 따로 뜨는 창이므로 WS_CHILD를 끄고, 다 만든 뒤 보이도록 WS_VISIBLE도 끈다
    DWORD a[12] = { 0, A32(dlgClass), A32(title), style & ~W32_WS_CHILD & ~W32_WS_VISIBLE, (DWORD)((sw - w) / 2), (DWORD)((sh - h) / 2),
                    (DWORD)w, (DWORD)h, 0, 0, inst, 0 };
    DWORD hwnd = create_window(a, proc);
    if (!hwnd) return 0;
    winx(hwnd)->parent = parent;
    winx(hwnd)->modal = modal;
    for (i = 0; i < count; i++)
    {
        DWORD st, id;
        // [비트] 컨트롤마다 4바이트 경계에서 시작한다(3을 더하고 아래 2비트를 지운다)
        p = (const WORD*)(((QWORD)p + 3) & ~3ULL);
        if (ex) { st = *(const DWORD*)(p + 4); memcpy(r, p + 6, 8); id = *(const DWORD*)(p + 10); p += 12; }
        else { st = *(const DWORD*)p; memcpy(r, p + 4, 8); id = p[8]; p += 9; }
        p = tpl_text(p, cls, sizeof(cls), &ord);
        if (ord) strcpy(cls, ord == 0x80 ? "BUTTON" : ord == 0x81 ? "EDIT" : ord == 0x83 ? "LISTBOX" : "STATIC");
        p = tpl_text(p, title, sizeof(title), &ord);
        p = (const WORD*)((const BYTE*)p + 2 + (ex ? p[0] : (p[0] > 2 ? p[0] - 2 : 0)));
        // [비트] 컨트롤에는 WS_CHILD를 켠다
        DWORD c[12] = { 0, A32(cls), A32(title), st | W32_WS_CHILD, (DWORD)(r[0] * 2), (DWORD)(r[1] * 2), (DWORD)(r[2] * 2), (DWORD)(r[3] * 2), hwnd, id, inst, 0 };
        DWORD hc = create_window(c, 0);
        // [비트] 비트 16(WS_TABSTOP)이 켜진 첫 컨트롤에 처음 초점을 준다
        if (hc && !focus && (st & 0x10000)) focus = hc;
    }
    W64("ShowWindow", hwnd, 1);
    window_shown(hwnd);
    DWORD init[4] = { hwnd, 0x110, focus, param };
    WoW64_Call32(proc, 4, init);
    return hwnd;
}
/**
 *  모든 대화 상자의 창 프로시저. a[0] = 창, a[1]~a[3] = 메시지
 *
 *  기능   : 프로그램의 대화 상자 함수를 먼저 부르고, 처리하지 않았으면 기본 동작을 한다. 닫기 단추(WM_CLOSE)는 "취소"를 누른 것으로 바꾼다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 메시지의 결과
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_gui_init() → (콜백) h32_DialogProc()
 *           또는 부트로더 → START → Main() → … → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_gui_init() → (콜백) h32_DialogProc()
 *  호출하는 곳 : wow_gui_init()(주소를 넘김)
 *  호출하는 함수 : winx(), h32_DefWindowProcA(), WoW64_Call32
 */
H(DialogProc)                                               // window function of all dialogs
{
    GUI_WIN* w = winx(a[0]);
    if (!w || !w->extra[1]) return a[1] == 0x81 ? 1 : h32_DefWindowProcA(a);
    w->extra[0] = 0;
    DWORD r = (a[1] == 0x81 || a[1] == 1) ? 0 : WoW64_Call32(w->extra[1], 4, a);
    if (r) return (winx(a[0]) && w->extra[0]) ? w->extra[0] : r;
    if (a[1] == 0x10)
    {
        DWORD c[4] = { a[0], 0x111, 2, 0 };
        if (winx(a[0])) WoW64_Call32(w->extra[1], 4, c);
        return 0;
    }
    return h32_DefWindowProcA(a);
}
/**
 *  대화 상자가 끝날 때까지 메시지를 돌리기(modal). Enter는 확인(1), Esc는 취소(2)를 누른 것으로 바꾼다
 *
 *  입력   : hwnd (DWORD) - 창 핸들
 *  반환   : DWORD - EndDialog에 준 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_DialogBoxParamA() → dlg_run()
 *  호출하는 곳 : h32_DialogBoxParamA(), h32_DialogBoxIndirectParamA()
 *  호출하는 함수 : winx(), msg_fetch(), Sleep(), pend_add(), gui(), wow_teb(), msg_out(), h32_DispatchMessageA(), h32_DestroyWindow()
 */
static DWORD dlg_run(DWORD hwnd)
{
    static const DWORD all[3] = { 0, 0, 0 };
    DWORD m[7], r = 0;
    GUI_WIN* w = winx(hwnd);
    W32_MSG q;
    if (!w) return 0xFFFFFFFFU;
    while (winx(hwnd) && !w->ended)
    {
        if (!msg_fetch(&q, all, TRUE)) { Sleep(1); continue; }
        if (q.message == W32_WM_QUIT) { pend_add(gui(), &q, wow_teb()[9], FALSE); break; }
        if (q.message == W32_WM_KEYDOWN && (q.wParam == 27 || q.wParam == 13)) { q.message = W32_WM_COMMAND; q.wParam = q.wParam == 27 ? 2 : 1; q.lParam = 0; q.hwnd = P32(hwnd); }
        msg_out(gui(), &q, A32(m));
        DWORD pm = A32(m);
        h32_DispatchMessageA(&pm);
    }
    r = w->result;
    if (winx(hwnd)) h32_DestroyWindow(&hwnd);
    return r;
}
/**
 *  모듈에서 대화 상자 본보기(리소스 5번) 찾기
 *
 *  입력   : inst (DWORD) - 모듈 핸들
 *           name (DWORD) - 이름이나 번호
 *  반환   : const void* - 본보기. 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_DialogBoxParamA() → dlg_template()
 *  호출하는 곳 : h32_DialogBoxParamA(), h32_CreateDialogParamA()
 *  호출하는 함수 : wow_find_resource(), wow_module_from_handle(), wow_state()
 */
static const void* dlg_template(DWORD inst, DWORD name)
{
    return wow_find_resource(wow_module_from_handle(wow_state(), inst), 5, name, NULL, NULL);
}
/**
 *  리소스로 대화 상자를 띄우고 끝날 때까지 기다리기. a[0] = 모듈, a[1] = 본보기 이름, a[2] = 부모, a[3] = 함수, a[4] = 넘길 값
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EndDialog에 준 값. 실패하면 -1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_DialogBoxParamA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : dlg_create(), dlg_template(), dlg_run()
 */
H(DialogBoxParamA)
{
    DWORD h = dlg_create(a[0], dlg_template(a[0], a[1]), a[2], a[3], a[4], TRUE);
    return h ? dlg_run(h) : 0xFFFFFFFFU;
}
/**
 *  메모리의 본보기로 대화 상자를 띄우고 끝날 때까지 기다리기. a[1] = 본보기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EndDialog에 준 값. 실패하면 -1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_DialogBoxIndirectParamA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : dlg_create(), dlg_run()
 */
H(DialogBoxIndirectParamA)
{
    DWORD h = dlg_create(a[0], P32(a[1]), a[2], a[3], a[4], TRUE);
    return h ? dlg_run(h) : 0xFFFFFFFFU;
}
/**
 *  리소스로 대화 상자를 띄우고 바로 돌아오기. a[1] = 본보기 이름
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 창 핸들. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CreateDialogParamA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : dlg_create(), dlg_template()
 */
H(CreateDialogParamA)         { return dlg_create(a[0], dlg_template(a[0], a[1]), a[2], a[3], a[4], FALSE); }
/**
 *  메모리의 본보기로 대화 상자를 띄우고 바로 돌아오기. a[1] = 본보기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 창 핸들. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CreateDialogIndirectParamA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : dlg_create()
 */
H(CreateDialogIndirectParamA) { return dlg_create(a[0], P32(a[1]), a[2], a[3], a[4], FALSE); }
/**
 *  대화 상자 끝내기. a[0] = 창, a[1] = 돌려줄 값
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_EndDialog()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : winx()
 */
H(EndDialog)          { GUI_WIN* w = winx(a[0]); if (!w) return 0; w->result = a[1]; w->ended = TRUE; return 1; }
/**
 *  번호로 대화 상자 안의 컨트롤 찾기. a[0] = 창, a[1] = 번호
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 컨트롤 핸들. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetDlgItem()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 곳 : h32_SetDlgItemTextA(), h32_GetDlgItemTextA(), h32_SendDlgItemMessageA(), h32_CheckDlgButton(), h32_IsDlgButtonChecked()
 *  호출하는 함수 : wow_proc(), gui()
 */
H(GetDlgItem)
{
    int i;
    for (i = 0; i < WIN32_MAX_WINDOWS; i++)
        if (wow_proc()->windows[i].used && gui()->win[i].parent == a[0] && gui()->win[i].id == a[1] && a[0]) return HWND0 + (DWORD)i;
    return 0;
}
/**
 *  컨트롤의 글자 바꾸기. a[0] = 창, a[1] = 번호, a[2] = 글자
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetDlgItemTextA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 곳 : h32_SetDlgItemInt()
 *  호출하는 함수 : h32_GetDlgItem()
 */
H(SetDlgItemTextA)    { DWORD h = (DWORD)h32_GetDlgItem(a); return h ? W64("SetWindowTextA", h, P32(a[2])) : 0; }
/**
 *  컨트롤의 글자 얻기. a[0] = 창, a[1] = 번호, a[2] = 결과, a[3] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetDlgItemTextA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 곳 : h32_GetDlgItemInt()
 *  호출하는 함수 : h32_GetDlgItem()
 */
H(GetDlgItemTextA)    { DWORD h = (DWORD)h32_GetDlgItem(a); return h ? W64("GetWindowTextA", h, P32(a[2]), a[3]) : 0; }
/**
 *  컨트롤에 숫자 쓰기. a[0] = 창, a[1] = 번호, a[2] = 숫자
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetDlgItemInt()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : sprintf(), h32_SetDlgItemTextA()
 */
H(SetDlgItemInt)      { char t[16]; DWORD b[3] = { a[0], a[1], A32(t) }; sprintf(t, "%d", (int)a[2]); return h32_SetDlgItemTextA(b); }
/**
 *  컨트롤의 글자를 숫자로 읽기. a[0] = 창, a[1] = 번호, a[2] = 성공했는지를 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 숫자
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetDlgItemInt()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : h32_GetDlgItemTextA(), atoi()
 */
H(GetDlgItemInt)
{
    char t[32];
    DWORD b[4] = { a[0], a[1], A32(t), sizeof(t) };
    t[0] = '\0';
    QWORD n = h32_GetDlgItemTextA(b);
    if (a[2]) *(DWORD*)P32(a[2]) = n ? 1 : 0;
    return (DWORD)atoi(t);
}
/**
 *  컨트롤에 메시지 보내기. a[0] = 창, a[1] = 번호, a[2]~a[4] = 메시지
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 돌려준 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SendDlgItemMessageA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : h32_GetDlgItem(), h32_SendMessageA()
 */
H(SendDlgItemMessageA){ DWORD b[4] = { (DWORD)h32_GetDlgItem(a), a[2], a[3], a[4] }; return b[0] ? h32_SendMessageA(b) : 0; }
/**
 *  체크 단추를 켜거나 끄기. a[0] = 창, a[1] = 번호, a[2] = 상태
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CheckDlgButton()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : h32_GetDlgItem(), h32_SendMessageA()
 */
H(CheckDlgButton)     { DWORD b[4] = { (DWORD)h32_GetDlgItem(a), 0xF1, a[2], 0 }; return b[0] ? (h32_SendMessageA(b), 1) : 0; }
/**
 *  체크 단추가 켜져 있는지 묻기. a[0] = 창, a[1] = 번호
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 켜져 있으면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_IsDlgButtonChecked()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : h32_GetDlgItem(), h32_SendMessageA()
 */
H(IsDlgButtonChecked) { DWORD b[4] = { (DWORD)h32_GetDlgItem(a), 0xF0, 0, 0 }; return b[0] ? h32_SendMessageA(b) : 0; }
/**
 *  대화 상자 단위의 바탕이 되는 글자 크기 얻기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 아래 16비트 너비(8), 위 16비트 높이(16)
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetDialogBaseUnits()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
// [비트] 아래 16비트 = 글자 너비(8), 위 16비트 = 글자 높이(16)
H(GetDialogBaseUnits) { (void)a; return 8 | (16U << 16); }
/**
 *  대화 상자 단위를 픽셀로 바꾸기(두 배). a[1] = 사각형
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_MapDialogRect()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(MapDialogRect)      { int i, *r = (int*)P32(a[1]); for (i = 0; i < 4; i++) r[i] *= 2; return 1; }
/**
 *  메시지 창 띄우기. a[0] = 부모, a[1] = 내용, a[2] = 제목, a[3] = 버튼 종류. 내용은 로그에도 남긴다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 누른 버튼의 번호
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_MessageBoxA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : DebugLog_Write()
 */
H(MessageBoxA)
{
    DebugLog_Write("WOW64", "MESSAGE %.60s: %.180s", a[2] ? (const char*)P32(a[2]) : "", a[1] ? (const char*)P32(a[1]) : "");
    return W64("MessageBoxA", a[0], P32(a[1]), P32(a[2]), a[3]);
}

// ============================================================================
// Bitmaps with their own memory (DIB sections, monochrome bitmaps). The drawing functions work on
// 32-bit pixels, so the memory is converted before and after them.
// ============================================================================
/**
 *  비트맵의 한 픽셀을 0x00RRGGBB로 읽기
 *
 *  입력   : d (const GUI_DIB*) - 자기 메모리가 있는 비트맵
 *           row (const BYTE*) - 그 줄의 첫 바이트
 *           x (int) - 가로 위치
 *  반환   : DWORD - 0x00RRGGBB
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetDIBits() → dib_get()
 *  호출하는 곳 : dib_to_pixels(), h32_SetDIBits()
 */
static DWORD dib_get(const GUI_DIB* d, const BYTE* row, int x)
{
    switch (d->bpp)
    {
        // [비트] 1비트 : 한 바이트에 픽셀 8개, 맨 위 비트가 왼쪽이다
        case 1:  return d->pal[(row[x >> 3] >> (7 - (x & 7))) & 1];
        // [비트] 4비트 : 한 바이트에 픽셀 2개, 위 4비트가 왼쪽이다
        case 4:  return d->pal[(row[x >> 1] >> ((x & 1) ? 0 : 4)) & 15];
        case 8:  return d->pal[row[x]];
        // [비트] 16비트는 RGB555다 : 비트 14~10 빨강, 9~5 초록, 4~0 파랑을 8비트 자리의 위쪽으로 옮긴다
        case 16: { WORD v = ((const WORD*)row)[x]; return ((DWORD)(v & 0x7C00) << 9) | ((DWORD)(v & 0x3E0) << 6) | ((DWORD)(v & 0x1F) << 3); }
        // [비트] 24비트 픽셀 : 파랑, 초록, 빨강 3바이트를 한 숫자로 모은다
        case 24: return row[x * 3] | ((DWORD)row[x * 3 + 1] << 8) | ((DWORD)row[x * 3 + 2] << 16);
    }
    // [비트] 맨 위 8비트(투명도 자리)는 버린다
    return ((const DWORD*)row)[x] & 0xFFFFFF;
}
/**
 *  색 표에서 가장 가까운 색 찾기
 *
 *  입력   : pal (const DWORD*) - 색 배열(0x00RRGGBB)
 *           n (int) - 색의 수
 *           c (DWORD) - 찾을 색
 *  반환   : int - 번호
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetNearestPaletteIndex() → nearest()
 *  호출하는 곳 : dib_put_row(), h32_GetNearestPaletteIndex()
 */
static int nearest(const DWORD* pal, int n, DWORD c)
{
    int i, best = 0, bd = 0x7FFFFFFF;
    for (i = 0; i < n; i++)
    {
        // [비트] 비트 23~16을 꺼낸다, 비트 15~8을 꺼낸다, 아래 8비트만 쓴다
        int r = (int)((pal[i] >> 16) & 255) - (int)((c >> 16) & 255), g = (int)((pal[i] >> 8) & 255) - (int)((c >> 8) & 255), b = (int)(pal[i] & 255) - (int)(c & 255);
        int dd = r * r + g * g + b * b;
        if (dd < bd) { bd = dd; best = i; if (!dd) break; }
    }
    return best;
}
/**
 *  32비트 픽셀 한 줄을 비트맵의 형식으로 바꿔 쓰기. 같은 색이 이어지면 앞의 결과를 다시 쓴다
 *
 *  입력   : d (const GUI_DIB*) - 자기 메모리가 있는 비트맵
 *           row (BYTE*) - 그 줄의 첫 바이트
 *           src (const DWORD*) - 32비트 픽셀
 *           w (int) - 너비
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetDIBits() → dib_put_row()
 *  호출하는 곳 : dib_from_pixels(), h32_GetDIBits()
 *  호출하는 함수 : nearest()
 */
static void dib_put_row(const GUI_DIB* d, BYTE* row, const DWORD* src, int w)
{
    int x;
    DWORD last = 0xFFFFFFFFU;
    int idx = 0;
    for (x = 0; x < w; x++)
    {
        // [비트] 맨 위 8비트(투명도 자리)는 버린다
        DWORD c = src[x] & 0xFFFFFF;
        if (d->bpp <= 8)
        {
            // [비트] 색의 수는 2의 비트 수 제곱이다(1을 비트 수만큼 왼쪽으로 민다)
            if (c != last) { last = c; idx = nearest(d->pal, 1 << d->bpp, c); }
            if (d->bpp == 8) row[x] = (BYTE)idx;
            // [비트] 4비트 : 이웃 픽셀이 있는 4비트는 남기고 자기 4비트만 바꾼다
            else if (d->bpp == 4) row[x >> 1] = (BYTE)((x & 1) ? (row[x >> 1] & 0xF0) | idx : (row[x >> 1] & 0x0F) | (idx << 4));
            // [비트] 1비트 : 자기 비트만 지우고, 팔레트 번호가 0이 아니면 켠다
            else row[x >> 3] = (BYTE)((row[x >> 3] & ~(0x80 >> (x & 7))) | (idx ? 0x80 >> (x & 7) : 0));
        }
        // [비트] 0x00RRGGBB를 RGB555로 줄인다 : 색마다 위 5비트를 제자리로 옮긴다
        else if (d->bpp == 16) ((WORD*)row)[x] = (WORD)(((c >> 9) & 0x7C00) | ((c >> 6) & 0x3E0) | ((c >> 3) & 0x1F));
        else if (d->bpp == 24) { row[x * 3] = (BYTE)c; row[x * 3 + 1] = (BYTE)(c >> 8); row[x * 3 + 2] = (BYTE)(c >> 16); }
        else ((DWORD*)row)[x] = c;
    }
}
/**
 *  비트맵 핸들에서 "자기 메모리가 있는 비트맵" 찾기
 *
 *  입력   : hbm (DWORD) - 비트맵 핸들
 *  반환   : GUI_DIB* - 비트맵. 보통 비트맵이면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CreateDIBSection() → dib_of()
 *  호출하는 곳 : h32_CreateDIBSection(), h32_CreateBitmap(), h32_GetDIBits(), h32_SetDIBits(), h32_GetBitmapBits(), h32_SetBitmapBits(), h32_DeleteObject(), h32_GetObjectA()
 *  호출하는 함수 : gui()
 */
static GUI_DIB* dib_of(DWORD hbm)
{
    int i;
    for (i = 0; hbm && i < MAX_DIB; i++) if (gui()->dib[i].hbm == hbm) return &gui()->dib[i];
    return NULL;
}
/**
 *  비트맵 핸들에서 그리기용 32비트 비트맵 찾기
 *
 *  입력   : hbm (DWORD) - 비트맵 핸들
 *  반환   : WIN32_BITMAP* - 비트맵. 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetDIBits() → bitmap_of()
 *  호출하는 곳 : h32_GetDIBits(), h32_SetDIBits(), h32_GetObjectA()
 *  호출하는 함수 : wow_proc()
 */
static WIN32_BITMAP* bitmap_of(DWORD hbm)
{
    WIN32_PROCESS* p = wow_proc();
    DWORD i = hbm - HGDI0;
    if (i >= WIN32_MAX_GDIOBJS || !p->gdiObjs[i].used || p->gdiObjs[i].objType != 3) return NULL;
    WIN32_BITMAP* b = &p->bitmaps[p->gdiObjs[i].bitmapIdx];
    return b->used ? b : NULL;
}
/**
 *  DC에 붙은 "자기 메모리가 있는 비트맵" 찾기
 *
 *  입력   : hdc (DWORD) - 그리기 대상(DC) 핸들
 *  출력   : bm (WIN32_BITMAP**) - 그리기용 32비트 비트맵
 *  반환   : GUI_DIB* - 비트맵. 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetDIBColorTable() → dib_of_dc()
 *  호출하는 곳 : dib_in(), dib_out(), h32_SetDIBColorTable(), h32_GetDIBColorTable()
 *  호출하는 함수 : wow_proc(), gui()
 */
static GUI_DIB* dib_of_dc(DWORD hdc, WIN32_BITMAP** bm)
{
    WIN32_PROCESS* p = wow_proc();
    DWORD i = hdc - HDC0;
    int k;
    if (i >= WIN32_MAX_DCS || !p->dcs[i].used || !p->dcs[i].isMemDC || p->dcs[i].bitmapIdx < 0) return NULL;
    for (k = 0; k < MAX_DIB; k++)
    {
        DWORD o = gui()->dib[k].hbm - HGDI0;
        if (gui()->dib[k].hbm && o < WIN32_MAX_GDIOBJS && p->gdiObjs[o].used && p->gdiObjs[o].bitmapIdx == p->dcs[i].bitmapIdx)
        {
            *bm = &p->bitmaps[p->dcs[i].bitmapIdx];
            return &gui()->dib[k];
        }
    }
    return NULL;
}
/**
 *  비트맵의 메모리를 32비트 픽셀로 옮기기(그리기 전)
 *
 *  입력   : d (GUI_DIB*) - 자기 메모리가 있는 비트맵
 *           b (WIN32_BITMAP*) - 그릴 때 쓰는 32비트 비트맵
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetDIBits() → dib_to_pixels()
 *  호출하는 곳 : dib_in(), h32_GetDIBits(), h32_SetDIBits()
 *  호출하는 함수 : dib_get()
 */
static void dib_to_pixels(GUI_DIB* d, WIN32_BITMAP* b)
{
    int x, y;
    for (y = 0; y < d->h; y++)
    {
        const BYTE* row = d->bits + (long)(d->topDown ? y : d->h - 1 - y) * d->pitch;
        DWORD* o = b->pixels + (long)y * b->w;
        for (x = 0; x < d->w; x++) o[x] = dib_get(d, row, x);
    }
}
/**
 *  32비트 픽셀을 비트맵의 메모리로 옮기기(그린 뒤)
 *
 *  입력   : d (GUI_DIB*) - 자기 메모리가 있는 비트맵
 *           b (WIN32_BITMAP*) - 그릴 때 쓰는 32비트 비트맵
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetDIBits() → dib_from_pixels()
 *  호출하는 곳 : dib_out(), h32_SetDIBits()
 *  호출하는 함수 : dib_put_row()
 */
static void dib_from_pixels(GUI_DIB* d, WIN32_BITMAP* b)
{
    int y;
    for (y = 0; y < d->h; y++) dib_put_row(d, d->bits + (long)(d->topDown ? y : d->h - 1 - y) * d->pitch, b->pixels + (long)y * b->w, d->w);
}
/**
 *  DC에 그리기 전에 준비하기 : 자기 메모리가 있는 비트맵이면 32비트 픽셀로 바꾼다
 *
 *  입력   : hdc (DWORD) - 그리기 대상(DC) 핸들
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_BitBlt() → dib_in()
 *  호출하는 곳 : h32_BitBlt(), h32_StretchBlt(), h32_GetPixel()
 *  호출하는 함수 : dib_of_dc(), dib_to_pixels()
 */
static void dib_in(DWORD hdc)  { WIN32_BITMAP* b; GUI_DIB* d = dib_of_dc(hdc, &b); if (d) dib_to_pixels(d, b); }
/**
 *  DC에 그린 뒤 마무리하기 : 바뀐 픽셀을 비트맵의 메모리에 되돌려 쓴다
 *
 *  입력   : hdc (DWORD) - 그리기 대상(DC) 핸들
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_BitBlt() → dib_out()
 *  호출하는 곳 : h32_BitBlt(), h32_StretchBlt()
 *  호출하는 함수 : dib_of_dc(), dib_from_pixels()
 */
static void dib_out(DWORD hdc) { WIN32_BITMAP* b; GUI_DIB* d = dib_of_dc(hdc, &b); if (d) dib_from_pixels(d, b); }

/**
 *  자기 메모리가 있는 비트맵 만들기
 *
 *  입력   : hdc (DWORD) - 그리기 대상(DC) 핸들
 *           w (int) - 너비
 *           h (int) - 높이
 *           bpp (int) - 픽셀의 비트 수
 *           topDown (BOOL) - TRUE이면 위쪽 줄부터 놓는다
 *           align (int) - 줄 간격을 맞출 단위(DIB는 4바이트, CreateBitmap은 2바이트)
 *  반환   : DWORD - 비트맵 핸들. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CreateDIBSection() → dib_create()
 *  호출하는 곳 : h32_CreateDIBSection(), h32_CreateBitmap()
 *  호출하는 함수 : gui(), memset(), wow_heap_alloc(), wow_state(), wow_heap_free()
 */
static DWORD dib_create(DWORD hdc, int w, int h, int bpp, BOOL topDown, int align)
{
    WOW64_GUI* g = gui();
    int i;
    for (i = 0; i < MAX_DIB && g->dib[i].hbm; i++) ;
    if (i == MAX_DIB || w <= 0 || h <= 0 || w > 8192 || h > 8192) return 0;
    GUI_DIB* d = &g->dib[i];
    memset(d, 0, sizeof(*d));
    d->w = w; d->h = h; d->bpp = bpp; d->topDown = topDown;
    d->pitch = ((w * bpp + align * 8 - 1) / (align * 8)) * align;
    d->bits = (BYTE*)wow_heap_alloc(wow_state(), (QWORD)d->pitch * h, TRUE);
    if (!d->bits) return 0;
    d->pal[1] = 0xFFFFFF;
    d->hbm = (DWORD)W64("CreateCompatibleBitmap", hdc, w, h);
    if (!d->hbm) { wow_heap_free(wow_state(), d->bits); return 0; }
    return d->hbm;
}
/**
 *  비트맵 정보에 있는 색 표 읽기
 *
 *  입력   : d (GUI_DIB*) - 비트맵
 *           bmi (const DWORD*) - 비트맵 정보(BITMAPINFO)
 *  출력   : d (GUI_DIB*) - 비트맵
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CreateDIBSection() → dib_colors()
 *  호출하는 곳 : h32_CreateDIBSection(), h32_SetDIBits()
 */
static void dib_colors(GUI_DIB* d, const DWORD* bmi)
{
    // [비트] 8비트까지는 색 표가 있다. 색의 수 = 1을 비트 수만큼 왼쪽으로 민 값
    int i, n = d->bpp <= 8 ? 1 << d->bpp : 0;
    const DWORD* c = (const DWORD*)((const BYTE*)bmi + bmi[0]);
    if (bmi[8] && (int)bmi[8] < n) n = (int)bmi[8];
    // [비트] 색 표의 넷째 바이트(예약된 자리)는 버린다
    for (i = 0; i < n; i++) d->pal[i] = c[i] & 0xFFFFFF;
}
/**
 *  프로그램이 픽셀에 직접 쓸 수 있는 비트맵 만들기. a[1] = 비트맵 정보, a[2] = 색 표의 종류, a[3] = 픽셀 주소를 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 비트맵 핸들. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CreateDIBSection()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : dib_create(), dib_of(), dib_colors()
 */
H(CreateDIBSection)
{
    const DWORD* bmi = (const DWORD*)P32(a[1]);
    int h = bmi ? (int)bmi[2] : 0, bpp = bmi ? ((const WORD*)bmi)[7] : 0;
    if (a[3]) *(DWORD*)P32(a[3]) = 0;
    if (!bmi || (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32)) return 0;
    DWORD hbm = dib_create(a[0], (int)bmi[1], h < 0 ? -h : h, bpp, h < 0 ? TRUE : FALSE, 4);
    GUI_DIB* d = dib_of(hbm);
    if (!d) return 0;
    if (a[2] == 0) dib_colors(d, bmi);
    if (a[3]) *(DWORD*)P32(a[3]) = A32(d->bits);
    return hbm;
}
/**
 *  비트맵 만들기. a[0] = 너비, a[1] = 높이, a[2] = 면의 수, a[3] = 비트 수, a[4] = 처음 그림
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 비트맵 핸들. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CreateBitmap()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 곳 : h32_CreateBitmapIndirect()
 *  호출하는 함수 : dib_create(), dib_of(), memcpy()
 */
H(CreateBitmap)
{
    int bpp = (int)(a[2] * a[3]);
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24) bpp = 32;
    DWORD hbm = dib_create(0, (int)a[0], (int)a[1], bpp, TRUE, 2);
    GUI_DIB* d = dib_of(hbm);
    if (d && a[4]) memcpy(d->bits, P32(a[4]), d->pitch * d->h);
    return hbm;
}
/**
 *  구조체로 비트맵 만들기. a[0] = BITMAP
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 비트맵 핸들. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CreateBitmapIndirect()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : h32_CreateBitmap()
 */
H(CreateBitmapIndirect) { DWORD* b = (DWORD*)P32(a[0]); DWORD c[5] = { b[1], b[2], ((WORD*)b)[8], ((WORD*)b)[9], b[5] }; return h32_CreateBitmap(c); }
/**
 *  비트맵 정보에서 크기, 비트 수, 줄 간격 읽기
 *
 *  입력   : bmi (const DWORD*) - 비트맵 정보(BITMAPINFO)
 *           bits (void*) - 픽셀이 있는 곳
 *  출력   : t (GUI_DIB*) - 비트맵의 모양
 *  반환   : BOOL - 다룰 수 있는 형식이면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetDIBits() → bits_format()
 *  호출하는 곳 : h32_GetDIBits(), h32_SetDIBits()
 *  호출하는 함수 : memset()
 */
static BOOL bits_format(GUI_DIB* t, const DWORD* bmi, void* bits)
{
    int h = (int)bmi[2];
    memset(t, 0, sizeof(*t));
    t->w = (int)bmi[1]; t->h = h < 0 ? -h : h; t->topDown = h < 0 ? TRUE : FALSE;
    t->bpp = ((const WORD*)bmi)[7];
    t->pitch = ((t->w * t->bpp + 31) / 32) * 4;
    t->bits = (BYTE*)bits;
    return t->bpp == 1 || t->bpp == 4 || t->bpp == 8 || t->bpp == 16 || t->bpp == 24 || t->bpp == 32;
}
/**
 *  비트맵의 픽셀을 바라는 형식으로 얻기. a[1] = 비트맵, a[2] = 첫 줄, a[3] = 줄 수, a[4] = 결과, a[5] = 바라는 형식
 *
 *  기능   : 형식의 비트 수가 0이면 비트맵의 정보만 채워 준다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 옮긴 줄 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetDIBits()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : bitmap_of(), dib_of(), dib_to_pixels(), memset(), AllocateMemory(), bits_format(), memcpy(), dib_put_row(), FreeMemory()
 */
H(GetDIBits)                                                // (hdc, bitmap, start, lines, bits, info, usage)
{
    WIN32_BITMAP* b = bitmap_of(a[1]);
    DWORD* bmi = (DWORD*)P32(a[5]);
    GUI_DIB* own = dib_of(a[1]);
    GUI_DIB* t;
    DWORD i, n = 0;
    if (!b || !bmi) return 0;
    if (own) dib_to_pixels(own, b);
    if (!((WORD*)bmi)[7])
    {
        DWORD size = bmi[0];
        memset(bmi + 1, 0, (int)size - 4);
        bmi[1] = (DWORD)b->w; bmi[2] = (DWORD)b->h; ((WORD*)bmi)[6] = 1; ((WORD*)bmi)[7] = (WORD)(own ? own->bpp : 32);
        bmi[5] = (DWORD)(((b->w * ((WORD*)bmi)[7] + 31) / 32) * 4 * b->h);
        return 1;
    }
    t = (GUI_DIB*)AllocateMemory(sizeof(GUI_DIB));
    if (!t) return 0;
    if (bits_format(t, bmi, P32(a[4])))
    {
        if (t->bpp <= 8)
        {
            DWORD* c = (DWORD*)((BYTE*)bmi + bmi[0]);
            // [비트] t->bpp번째 비트만 1인 값
            int k, m = 1 << t->bpp;
            for (k = 0; k < m; k++)
                t->pal[k] = own && own->bpp == t->bpp ? own->pal[k] : t->bpp == 1 ? (k ? 0xFFFFFF : 0) :
                            // [비트] 색 표가 없으면 고르게 만든다 : 위 3비트 빨강, 가운데 3비트 초록, 아래 2비트 파랑
                            t->bpp == 4 ? (DWORD)k * 0x111111 : (((DWORD)k >> 5) * 36 << 16) | ((((DWORD)k >> 2) & 7) * 36 << 8) | ((k & 3) * 85);
            memcpy(c, t->pal, m * 4);
        }
        if (!a[4]) n = (DWORD)b->h;
        else for (i = 0; i < a[3]; i++)
        {
            int y = t->topDown ? (int)(a[2] + i) : b->h - 1 - (int)(a[2] + i);
            if (y < 0 || y >= b->h) break;
            dib_put_row(t, t->bits + (QWORD)i * t->pitch, b->pixels + (long)y * b->w, t->w < b->w ? t->w : b->w);
            n++;
        }
    }
    FreeMemory(t);
    return n;
}
/**
 *  픽셀을 비트맵에 넣기. a[1] = 비트맵, a[2] = 첫 줄, a[3] = 줄 수, a[4] = 픽셀, a[5] = 픽셀의 형식
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 옮긴 줄 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetDIBits()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 곳 : h32_CreateDIBitmap()
 *  호출하는 함수 : bitmap_of(), dib_of(), AllocateMemory(), dib_to_pixels(), bits_format(), dib_colors(), dib_get(), FreeMemory(), dib_from_pixels()
 */
H(SetDIBits)
{
    WIN32_BITMAP* b = bitmap_of(a[1]);
    DWORD* bmi = (DWORD*)P32(a[5]);
    GUI_DIB *own = dib_of(a[1]), *t;
    DWORD i, n = 0;
    int x;
    if (!b || !bmi || !a[4] || !(t = (GUI_DIB*)AllocateMemory(sizeof(GUI_DIB)))) return 0;
    if (own) dib_to_pixels(own, b);
    if (bits_format(t, bmi, P32(a[4])))
    {
        dib_colors(t, bmi);
        for (i = 0; i < a[3]; i++)
        {
            int y = t->topDown ? (int)(a[2] + i) : b->h - 1 - (int)(a[2] + i);
            if (y < 0 || y >= b->h) break;
            for (x = 0; x < t->w && x < b->w; x++) b->pixels[(long)y * b->w + x] = dib_get(t, t->bits + (QWORD)i * t->pitch, x);
            n++;
        }
    }
    FreeMemory(t);
    if (own) dib_from_pixels(own, b);
    return n;
}
/**
 *  픽셀로 비트맵 만들기. a[0] = DC, a[1] = 크기, a[2] = 옵션, a[3] = 픽셀, a[4] = 픽셀의 형식
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 비트맵 핸들. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CreateDIBitmap()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : h32_SetDIBits()
 */
H(CreateDIBitmap)                                           // (hdc, header, init, bits, info, usage)
{
    DWORD* bmi = (DWORD*)P32(a[1]);
    int h = bmi ? (int)bmi[2] : 0;
    DWORD hbm = bmi ? (DWORD)W64("CreateCompatibleBitmap", a[0], bmi[1], h < 0 ? -h : h) : 0;
    // [비트] 비트 2(CBM_INIT) : 처음 그림이 함께 왔다
    if (hbm && (a[2] & 4)) { DWORD b[7] = { a[0], hbm, 0, (DWORD)(h < 0 ? -h : h), a[3], a[4], a[5] }; h32_SetDIBits(b); }
    return hbm;
}
/**
 *  비트맵의 메모리 그대로 얻기. a[0] = 비트맵, a[1] = 바이트 수, a[2] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 바이트 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetBitmapBits()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : dib_of(), memcpy()
 */
H(GetBitmapBits)
{
    GUI_DIB* d = dib_of(a[0]);
    if (!d) return 0;
    DWORD n = (DWORD)(d->pitch * d->h);
    if (!a[2]) return n;
    if (n > a[1]) n = a[1];
    memcpy(P32(a[2]), d->bits, (int)n);
    return n;
}
/**
 *  비트맵의 메모리에 그대로 쓰기. a[0] = 비트맵, a[1] = 바이트 수, a[2] = 내용
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 바이트 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetBitmapBits()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : dib_of(), memcpy()
 */
H(SetBitmapBits)
{
    GUI_DIB* d = dib_of(a[0]);
    if (!d) return 0;
    DWORD n = (DWORD)(d->pitch * d->h);
    if (n > a[1]) n = a[1];
    memcpy(d->bits, P32(a[2]), (int)n);
    return n;
}
/**
 *  DC에 붙은 비트맵의 색 표 바꾸기. a[0] = DC, a[1] = 첫 번호, a[2] = 개수, a[3] = 색
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 바꾼 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetDIBColorTable()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : dib_of_dc()
 */
H(SetDIBColorTable)
{
    WIN32_BITMAP* b;
    GUI_DIB* d = dib_of_dc(a[0], &b);
    DWORD i;
    // [비트] 색 표의 넷째 바이트(예약된 자리)는 버린다
    for (i = 0; d && i < a[2] && a[1] + i < 256; i++) d->pal[a[1] + i] = ((DWORD*)P32(a[3]))[i] & 0xFFFFFF;
    return d ? i : 0;
}
/**
 *  DC에 붙은 비트맵의 색 표 얻기. a[0] = DC, a[1] = 첫 번호, a[2] = 개수, a[3] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 얻은 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetDIBColorTable()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : dib_of_dc()
 */
H(GetDIBColorTable)
{
    WIN32_BITMAP* b;
    GUI_DIB* d = dib_of_dc(a[0], &b);
    DWORD i;
    for (i = 0; d && i < a[2] && a[1] + i < 256; i++) ((DWORD*)P32(a[3]))[i] = d->pal[a[1] + i];
    return d ? i : 0;
}
/**
 *  비트맵, 펜, 브러시, 글꼴, 팔레트, 영역 없애기. a[0] = 핸들
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_DeleteObject()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : gui(), dib_of(), wow_heap_free(), wow_state()
 */
H(DeleteObject)
{
    WOW64_GUI* g = gui();
    GUI_DIB* d = dib_of(a[0]);
    int i;
    if (d) { wow_heap_free(wow_state(), d->bits); d->hbm = 0; }
    if (a[0] >= HPAL0 && a[0] < HPAL0 + MAX_PAL) { g->pal[a[0] - HPAL0].used = FALSE; return 1; }
    if (a[0] >= HRGN0 && a[0] < HRGN0 + 256) return 1;
    for (i = 0; i < MAX_FONT; i++) if (g->font[i].h == a[0]) g->font[i].h = 0;
    return W64("DeleteObject", a[0]);
}
/**
 *  개체의 정보 얻기. a[0] = 핸들, a[1] = 크기, a[2] = 결과. 비트맵은 BITMAP이나 DIBSECTION, 글꼴은 LOGFONT를 준다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 바이트 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetObjectA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : dib_of(), bitmap_of(), memset(), gui(), memcpy()
 */
H(GetObjectA)
{
    GUI_DIB* d = dib_of(a[0]);
    WIN32_BITMAP* b = bitmap_of(a[0]);
    DWORD t[21];
    int i, n = 24;
    memset(t, 0, sizeof(t));
    if (b)
    {
        t[1] = (DWORD)b->w; t[2] = (DWORD)b->h; t[3] = (DWORD)(d ? d->pitch : b->w * 4);
        // [비트] 아래 16비트 = 면의 수(1), 위 16비트 = 픽셀의 비트 수
        t[4] = 1 | ((DWORD)(d ? d->bpp : 32) << 16);
        t[5] = d ? A32(d->bits) : 0;
        if (d && a[1] >= 84) { t[6] = 40; t[7] = t[1]; t[8] = d->topDown ? (DWORD)-b->h : t[2]; t[9] = t[4]; t[11] = t[3] * t[2]; n = 84; }
    }
    else
    {
        for (i = 0; i < MAX_FONT; i++) if (gui()->font[i].h == a[0] && a[0]) { memcpy(t, gui()->font[i].lf, 60); n = 60; break; }
        if (i == MAX_FONT) { if (a[0] >= HPAL0 && a[0] < HPAL0 + MAX_PAL) { t[0] = (DWORD)gui()->pal[a[0] - HPAL0].count; n = 2; } else n = 16; }
    }
    if (!a[2]) return (QWORD)n;
    if (n > (int)a[1]) n = (int)a[1];
    memcpy(P32(a[2]), t, n);
    return (QWORD)n;
}
/**
 *  구조체로 글꼴 만들기. a[0] = LOGFONT. GetObject가 돌려줄 수 있게 내용을 기억한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글꼴 핸들
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CreateFontIndirectA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 곳 : h32_CreateFontA()
 *  호출하는 함수 : gui(), memcpy()
 */
H(CreateFontIndirectA)
{
    int* f = (int*)P32(a[0]);
    WOW64_GUI* g = gui();
    int i;
    DWORD h = (DWORD)W64("CreateFontA", f[0], f[1], f[2], f[3], f[4], 0, 0, 0, 0, 0, 0, 0, 0, (char*)f + 28);
    for (i = 0; i < MAX_FONT; i++) if (!g->font[i].h || g->font[i].h == h) { g->font[i].h = h; memcpy(g->font[i].lf, f, 60); break; }
    return h;
}
/**
 *  글꼴 만들기. a[0]~a[4] = 높이, 너비, 각도, 굵기, a[13] = 이름
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글꼴 핸들
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CreateFontA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : memset(), copyn(), h32_CreateFontIndirectA()
 */
H(CreateFontA)
{
    BYTE lf[60];
    DWORD* f = (DWORD*)lf, p = A32(lf);
    int i;
    memset(lf, 0, 60);
    for (i = 0; i < 5; i++) f[i] = a[i];
    for (i = 0; i < 8; i++) lf[20 + i] = (BYTE)a[5 + i];
    if (a[13]) copyn((char*)lf + 28, P32(a[13]), 32);
    return h32_CreateFontIndirectA(&p);
}

// DRAW(이름, 인자들)는 "비트맵의 메모리를 32비트 픽셀로 바꿈(dib_in) → 64비트 쪽 그리기 함수 → 바뀐 픽셀을 메모리에 되돌림(dib_out)"을 하는 처리기 h32_이름을 만든다. 보통 창에 그릴 때는 바꿀 것이 없어 바로 그린다. 반환은 64비트 쪽 함수의 값이다
// Functions that draw into a[0]
#define DRAW(fn, ...) H(fn) { dib_in(a[0]); QWORD r = W64(#fn, __VA_ARGS__); dib_out(a[0]); return r; }
// 글자 그리기. a[0] = DC, a[1] a[2] = 위치, a[3] = 글자, a[4] = 바이트 수
DRAW(TextOutA, a[0], a[1], a[2], P32(a[3]), a[4])
// 범위를 붓으로 채우기. a[1] a[2] = 위치, a[3] a[4] = 크기, a[5] = 방법
DRAW(PatBlt, a[0], a[1], a[2], a[3], a[4], a[5])
// 사각형 그리기. a[1]~a[4] = 왼쪽, 위, 오른쪽, 아래
DRAW(Rectangle, a[0], a[1], a[2], a[3], a[4])
// 타원 그리기. a[1]~a[4] = 타원을 감싸는 사각형
DRAW(Ellipse, a[0], a[1], a[2], a[3], a[4])
// 모서리가 둥근 사각형 그리기. a[1]~a[4] = 사각형, a[5] a[6] = 모서리의 너비와 높이
DRAW(RoundRect, a[0], a[1], a[2], a[3], a[4], a[5], a[6])
// 지금 위치에서 선 긋기. a[1] a[2] = 끝 위치
DRAW(LineTo, a[0], a[1], a[2])
// 다각형 그리기. a[1] = 점들, a[2] = 점의 수
DRAW(Polygon, a[0], P32(a[1]), a[2])
// 이어진 선 긋기. a[1] = 점들, a[2] = 점의 수
DRAW(Polyline, a[0], P32(a[1]), a[2])
// 픽셀 하나 찍기. a[1] a[2] = 위치, a[3] = 색
DRAW(SetPixel, a[0], a[1], a[2], a[3])
// 사각형 채우기. a[1] = 사각형, a[2] = 붓
DRAW(FillRect, a[0], P32(a[1]), a[2])
// 사각형의 테두리 그리기. a[1] = 사각형, a[2] = 붓
DRAW(FrameRect, a[0], P32(a[1]), a[2])
// 사각형 안의 색 뒤집기. a[1] = 사각형
DRAW(InvertRect, a[0], P32(a[1]))
// 사각형 안에 글자 그리기. a[1] = 글자, a[2] = 바이트 수, a[3] = 사각형, a[4] = 맞춤
DRAW(DrawTextA, a[0], P32(a[1]), a[2], P32(a[3]), a[4])
// 입체 테두리 그리기. a[1] = 사각형, a[2] = 모양, a[3] = 그릴 변
DRAW(DrawEdge, a[0], P32(a[1]), a[2], a[3])
// 초점 표시 그리기. a[1] = 사각형
DRAW(DrawFocusRect, a[0], P32(a[1]))
// 픽셀 자료를 늘리거나 줄여 그리기. a[1]~a[4] = 그릴 곳, a[5]~a[8] = 가져올 곳, a[9] = 픽셀, a[10] = 형식
DRAW(StretchDIBits, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], P32(a[9]), P32(a[10]), a[11], a[12])
// 픽셀 자료를 그대로 그리기. a[1] a[2] = 그릴 위치, a[3] a[4] = 크기, a[5] a[6] = 가져올 위치, a[7] a[8] = 줄, a[9] = 픽셀, a[10] = 형식
DRAW(SetDIBitsToDevice, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], P32(a[9]), P32(a[10]), a[11])
/**
 *  픽셀 하나 찍기. SetPixel과 같지만 색 대신 1을 돌려준다. a[0] = DC, a[1] a[2] = 위치, a[3] = 색
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetPixelV()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(SetPixelV)  { h32_SetPixel(a); return 1; }
/**
 *  그림 복사하기. a[0] = 그릴 DC, a[1]~a[4] = 위치와 크기, a[5] = 가져올 DC, a[6] a[7] = 가져올 위치, a[8] = 방법
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_BitBlt()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : dib_in(), dib_out()
 */
H(BitBlt)     { dib_in(a[0]); if (a[5] != a[0]) dib_in(a[5]); QWORD r = W64("BitBlt", a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8]); dib_out(a[0]); return r; }
/**
 *  그림을 늘리거나 줄여 복사하기. a[0]~a[4] = 그릴 곳, a[5]~a[9] = 가져올 곳, a[10] = 방법
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_StretchBlt()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : dib_in(), dib_out()
 */
H(StretchBlt) { dib_in(a[0]); if (a[5] != a[0]) dib_in(a[5]); QWORD r = W64("StretchBlt", a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10]); dib_out(a[0]); return r; }
/**
 *  픽셀 하나 읽기. a[0] = DC, a[1] a[2] = 위치
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 색
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetPixel()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : dib_in()
 */
H(GetPixel)   { dib_in(a[0]); return W64("GetPixel", a[0], a[1], a[2]); }
/**
 *  옵션을 정해 글자 그리기. a[0] = DC, a[1] a[2] = 위치, a[3] = 옵션, a[4] = 범위, a[5] = 글자, a[6] = 글자 수
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_ExtTextOutA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : wow_proc()
 */
H(ExtTextOutA)
{
    WIN32_PROCESS* p = wow_proc();
    DWORD i = a[0] - HDC0;
    // [비트] 비트 1(ETO_OPAQUE) : 글자를 그리기 전에 범위를 바탕색으로 채운다
    if ((a[3] & 2) && a[4] && i < WIN32_MAX_DCS)
    {
        DWORD br = (DWORD)W64("CreateSolidBrush", p->dcs[i].bkColor), f[3] = { a[0], a[4], br };
        h32_FillRect(f);
        W64("DeleteObject", br);
    }
    DWORD b[5] = { a[0], a[1], a[2], a[5], a[6] };
    return a[6] ? h32_TextOutA(b) : 1;
}
/**
 *  DC 핸들에서 상태 찾기
 *
 *  입력   : h (DWORD) - DC 핸들
 *  반환   : WIN32_DC* - 상태. 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetTextColor() → dc_of()
 *  호출하는 곳 : h32_GetTextColor(), h32_GetBkColor(), h32_GetBkMode(), h32_GetCurrentPositionEx(), h32_GetClipBox()
 *  호출하는 함수 : wow_proc()
 */
static WIN32_DC* dc_of(DWORD h) { DWORD i = h - HDC0; return (i < WIN32_MAX_DCS && wow_proc()->dcs[i].used) ? &wow_proc()->dcs[i] : NULL; }
/**
 *  글자색 얻기. a[0] = DC
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 색
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetTextColor()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : dc_of()
 */
H(GetTextColor) { WIN32_DC* d = dc_of(a[0]); return d ? d->textColor : 0xFFFFFFFFU; }
/**
 *  바탕색 얻기. a[0] = DC
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 색
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetBkColor()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : dc_of()
 */
H(GetBkColor)   { WIN32_DC* d = dc_of(a[0]); return d ? d->bkColor : 0xFFFFFFFFU; }
/**
 *  바탕을 칠하는지 얻기. a[0] = DC
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 1 투명, 2 바탕색으로 칠함
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetBkMode()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : dc_of()
 */
H(GetBkMode)    { WIN32_DC* d = dc_of(a[0]); return d ? (DWORD)d->bkMode : 0; }
/**
 *  선 그리기의 지금 위치 얻기. a[0] = DC, a[1] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetCurrentPositionEx()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : dc_of()
 */
H(GetCurrentPositionEx) { WIN32_DC* d = dc_of(a[0]); if (!d) return 0; ((int*)P32(a[1]))[0] = d->penX; ((int*)P32(a[1]))[1] = d->penY; return 1; }
/**
 *  화면의 DC 만들기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - DC 핸들
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CreateDCA()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(CreateDCA)    { (void)a; return W64("GetDC", 0); }
/**
 *  그릴 수 있는 범위 얻기. a[0] = DC, a[1] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 2(사각형 하나). 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetClipBox()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : dc_of(), wow_proc()
 */
H(GetClipBox)
{
    WIN32_DC* d = dc_of(a[0]);
    int* r = (int*)P32(a[1]);
    if (!d) return 0;
    r[0] = r[1] = 0;
    if (d->isMemDC && d->bitmapIdx >= 0) { r[2] = wow_proc()->bitmaps[d->bitmapIdx].w; r[3] = wow_proc()->bitmaps[d->bitmapIdx].h; }
    else if (d->winIdx >= 0) W64("GetClientRect", HWND0 + (DWORD)d->winIdx, r);
    else { r[2] = (int)W64("GetSystemMetrics", 0); r[3] = (int)W64("GetSystemMetrics", 1); }
    return 2;
}
/**
 *  글자들의 너비 얻기. a[1] = 첫 글자, a[2] = 끝 글자, a[3] = 결과. 한 바이트가 늘 8픽셀이다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetCharWidthA()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(GetCharWidthA)    { DWORD i; for (i = a[1]; i <= a[2] && i < 65536; i++) ((DWORD*)P32(a[3]))[i - a[1]] = 8; return 1; }
/**
 *  글자들의 왼쪽 여백, 너비, 오른쪽 여백 얻기. a[1] = 첫 글자, a[2] = 끝 글자, a[3] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetCharABCWidthsA()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(GetCharABCWidthsA){ DWORD i; for (i = a[1]; i <= a[2] && i < 65536; i++) { DWORD* o = (DWORD*)P32(a[3]) + (i - a[1]) * 3; o[0] = 0; o[1] = 8; o[2] = 0; } return 1; }
/**
 *  글꼴의 이름 얻기. 늘 "System". a[1] = 크기, a[2] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetTextFaceA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : copyn(), strlen()
 */
H(GetTextFaceA)     { static const char f[] = "System"; if (!a[2]) return sizeof(f); copyn(P32(a[2]), f, (int)a[1]); return strlen(P32(a[2])); }
/**
 *  글자들의 전체 크기 얻기. a[0] = DC, a[1] = 글자, a[2] = 글자 수, a[3] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetTextExtentPointA()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(GetTextExtentPointA) { return W64("GetTextExtentPoint32A", a[0], P32(a[1]), a[2], P32(a[3])); }
/**
 *  정해진 너비에 들어가는 글자 수 얻기. a[2] = 글자 수, a[3] = 최대 너비, a[4] = 들어가는 수, a[5] = 누적 너비, a[6] = 전체 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetTextExtentExPointA()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(GetTextExtentExPointA)
{
    DWORD i, *s = (DWORD*)P32(a[6]);
    if (a[4]) *(DWORD*)P32(a[4]) = a[3] / 8 < a[2] ? a[3] / 8 : a[2];
    for (i = 0; a[5] && i < a[2]; i++) ((DWORD*)P32(a[5]))[i] = (i + 1) * 8;
    s[0] = a[2] * 8; s[1] = 16;
    return 1;
}
/**
 *  화면의 능력 얻기. a[1] = 번호. 256색 방식으로 바꾼 게임에는 8비트 화면이라고 답한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetDeviceCaps()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : wow_proc()
 */
H(GetDeviceCaps)
{
    WIN32_PROCESS* p = wow_proc();
    DWORD bpp = p->fsW ? (DWORD)p->fsBpp : 32;
    switch (a[1])
    {
        case 2:   return 1;
        case 4:   return 320;
        case 6:   return 240;
        case 8:   return W64("GetSystemMetrics", 0);
        case 10:  return W64("GetSystemMetrics", 1);
        case 12:  return bpp;
        case 14:  return 1;
        case 24:  return bpp == 8 ? 256 : 0xFFFFFFFFU;
        case 38:  return bpp == 8 ? 0x7F99 : 0x7E99;        // RASTERCAPS
        case 88: case 90: return 96;
        case 104: return bpp == 8 ? 256 : 0;
        case 106: return bpp == 8 ? 20 : 0;
        case 108: return bpp == 8 ? 18 : 24;
        case 116: return 60;
    }
    return W64("GetDeviceCaps", a[0], a[1]);
}
/**
 *  쓸 수 있는 화면 방식 얻기. a[1] = 순서(0~11, -1이면 지금 방식), a[2] = 결과(DEVMODE)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 있으면 1, 더 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_EnumDisplaySettingsA()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : memcpy()
 */
H(EnumDisplaySettingsA)
{
    static const WORD size[][2] = { { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1280, 1024 } };
    static const BYTE depth[] = { 8, 16, 32 };
    BYTE* d = (BYTE*)P32(a[2]);
    DWORD m[5] = { 32, (DWORD)W64("GetSystemMetrics", 0), (DWORD)W64("GetSystemMetrics", 1), 0, 60 };
    if (a[1] < 12) { m[0] = depth[a[1] / 4]; m[1] = size[a[1] % 4][0]; m[2] = size[a[1] % 4][1]; }
    else if (a[1] < 0xFFFFFFFEU) return 0;
    memcpy(d + 104, m, 20);
    *(DWORD*)(d + 40) = 0x5C0000;
    return 1;
}
/**
 *  팔레트 만들기. a[0] = LOGPALETTE
 *
 *  기능   : Palettes
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 팔레트 핸들. 자리가 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CreatePalette()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : gui(), memset(), memcpy()
 */
H(CreatePalette)
{
    WOW64_GUI* g = gui();
    WORD* lp = (WORD*)P32(a[0]);
    DWORD i;
    for (i = 0; i < MAX_PAL && g->pal[i].used; i++) ;
    if (i == MAX_PAL || !lp) return 0;
    memset(&g->pal[i], 0, sizeof(GUI_PAL));
    g->pal[i].used = TRUE;
    g->pal[i].count = lp[1] > 256 ? 256 : lp[1];
    memcpy(g->pal[i].e, lp + 2, g->pal[i].count * 4);
    return HPAL0 + i;
}
/**
 *  팔레트 핸들에서 팔레트 찾기
 *
 *  입력   : h (DWORD) - 팔레트 핸들
 *  반환   : GUI_PAL* - 팔레트. 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetPaletteEntries() → pal_of()
 *  호출하는 곳 : h32_GetPaletteEntries(), h32_SetPaletteEntries(), h32_GetNearestPaletteIndex()
 *  호출하는 함수 : gui()
 */
static GUI_PAL* pal_of(DWORD h) { return (h >= HPAL0 && h < HPAL0 + MAX_PAL && gui()->pal[h - HPAL0].used) ? &gui()->pal[h - HPAL0] : NULL; }
/**
 *  DC에 팔레트 고르기. a[0] = DC, a[1] = 팔레트
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 앞의 팔레트
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SelectPalette()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : gui()
 */
H(SelectPalette)
{
    DWORD i = a[0] - HDC0;
    if (i >= WIN32_MAX_DCS) return 0;
    DWORD o = gui()->curPal[i];
    gui()->curPal[i] = a[1];
    return o ? o : 0x500FU;
}
/**
 *  팔레트의 색 얻기. a[0] = 팔레트, a[1] = 첫 번호, a[2] = 개수, a[3] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 개수
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetPaletteEntries()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : pal_of(), memset(), memcpy()
 */
H(GetPaletteEntries)
{
    GUI_PAL* p = pal_of(a[0]);
    if (!p) { if (a[3] && a[2] <= 256) memset(P32(a[3]), 0, (int)a[2] * 4); return a[2]; }
    if (!a[3]) return (DWORD)p->count;
    DWORD n = a[1] >= 256 ? 0 : a[1] + a[2] > 256 ? 256 - a[1] : a[2];
    memcpy(P32(a[3]), p->e[a[1]], (int)n * 4);
    return n;
}
/**
 *  팔레트의 색 바꾸기. a[0] = 팔레트, a[1] = 첫 번호, a[2] = 개수, a[3] = 색
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 개수
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_SetPaletteEntries()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : pal_of(), memcpy()
 */
H(SetPaletteEntries)
{
    GUI_PAL* p = pal_of(a[0]);
    if (!p || a[1] >= 256) return 0;
    DWORD n = a[1] + a[2] > 256 ? 256 - a[1] : a[2];
    memcpy(p->e[a[1]], P32(a[3]), (int)n * 4);
    return n;
}
/**
 *  시스템 팔레트의 색 얻기. a[1] = 첫 번호, a[2] = 개수, a[3] = 결과. 앞뒤 10개는 Windows의 정해진 색, 나머지는 회색이다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 개수
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetSystemPaletteEntries()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : memcpy()
 */
H(GetSystemPaletteEntries)
{
    static const BYTE sys[10][3] = { { 0, 0, 0 }, { 128, 0, 0 }, { 0, 128, 0 }, { 128, 128, 0 }, { 0, 0, 128 }, { 128, 0, 128 }, { 0, 128, 128 },
                                     { 192, 192, 192 }, { 192, 220, 192 }, { 166, 202, 240 } };
    static const BYTE sys2[10][3] = { { 255, 251, 240 }, { 160, 160, 164 }, { 128, 128, 128 }, { 255, 0, 0 }, { 0, 255, 0 }, { 255, 255, 0 },
                                      { 0, 0, 255 }, { 255, 0, 255 }, { 0, 255, 255 }, { 255, 255, 255 } };
    DWORD i;
    BYTE* o = (BYTE*)P32(a[3]);
    for (i = 0; o && i < a[2] && a[1] + i < 256; i++, o += 4)
    {
        DWORD k = a[1] + i;
        o[3] = 0;
        if (k < 10) memcpy(o, sys[k], 3);
        else if (k >= 246) memcpy(o, sys2[k - 246], 3);
        else o[0] = o[1] = o[2] = (BYTE)k;
    }
    return a[2];
}
/**
 *  팔레트에서 가장 가까운 색 찾기. a[0] = 팔레트, a[1] = 색
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 번호
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_GetNearestPaletteIndex()
 *  등록된 표 : gs_vWoW64GuiSigs
 *  호출하는 함수 : pal_of(), nearest()
 */
H(GetNearestPaletteIndex)
{
    GUI_PAL* p = pal_of(a[0]);
    DWORD t[256];
    int i;
    if (!p) return 0;
    // [비트] 팔레트 항목의 빨강, 초록, 파랑 바이트를 COLORREF(0x00BBGGRR) 모양으로 모은다
    for (i = 0; i < p->count; i++) t[i] = p->e[i][0] | ((DWORD)p->e[i][1] << 8) | ((DWORD)p->e[i][2] << 16);
    // [비트] 맨 위 8비트(옵션 자리)는 버린다
    return (DWORD)nearest(t, p->count, a[1] & 0xFFFFFF);
}
/**
 *  두 번째 인자를 그대로 돌려주는 처리기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - a[1]
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_second()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(second)       { return a[1]; }
/**
 *  영역 만들기. 모양은 기억하지 않고 핸들만 만든다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 영역 핸들
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CreateRgn()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
// [비트] 영역은 모양 없이 번호만 만든다 : 0x6100 + 순서의 아래 8비트
H(CreateRgn)    { static volatile int s_n; (void)a; return HRGN0 + ((DWORD)__sync_fetch_and_add(&s_n, 1) & 255); }
/**
 *  구조체로 브러시 만들기. a[0] = LOGBRUSH. 무늬는 한 가지 색으로 바꾼다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 브러시 핸들
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CreateBrush()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(CreateBrush)  { DWORD* b = (DWORD*)P32(a[0]); return W64("CreateSolidBrush", b[0] == 1 ? 0xFFFFFF : b[1]); }
/**
 *  빗금 브러시 만들기. a[1] = 색. 한 가지 색으로 칠한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 브러시 핸들
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CreateHatchBrush()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(CreateHatchBrush)   { return W64("CreateSolidBrush", a[1]); }
/**
 *  구조체로 펜 만들기. a[0] = LOGPEN
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 펜 핸들
 *  콜스택 : 32비트 앱 → [gs_vWoW64GuiSigs] h32_CreatePenIndirect()
 *  등록된 표 : gs_vWoW64GuiSigs
 */
H(CreatePenIndirect)  { DWORD* p = (DWORD*)P32(a[0]); return W64("CreatePen", p[0], p[1], p[3]); }

// ============================================================================
/**
 *  32비트 프로그램의 창 상태를 만들고 대화 상자의 창 클래스를 등록하기
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *  반환   : BOOL - 메모리가 있으면 TRUE
 *  콜스택 : Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_gui_init()
 *  호출하는 곳 : WoW64_LoadPE32()
 *  호출하는 함수 : wow_heap_alloc(), InitializeMutex(), wow_alloc_thunk(), h32_DialogProc()(주소를 넘김), h32_DefWindowProcA()(주소를 넘김), strcpy()
 */
BOOL wow_gui_init(WOW64_STATE* st)
{
    WOW64_GUI* g = (WOW64_GUI*)wow_heap_alloc(st, sizeof(WOW64_GUI), TRUE);
    if (!g) return FALSE;
    st->gui = g;
    InitializeMutex(&g->lock);
    g->cursor = 0x6800;
    g->dlgClassProc = wow_alloc_thunk(st, NULL, NULL, h32_DialogProc, 4, 0);
    g->defProc = wow_alloc_thunk(st, "DefWindowProcA", NULL, h32_DefWindowProcA, 4, 0);
    // window class of the dialogs
    WIN32_WNDCLASS_ENTRY* c = &st->proc->classes[0];
    c->used = TRUE;
    strcpy(c->className, "JGDIALOG");
    c->lpfnWndProc = (W32_WNDPROC)P32(g->dlgClassProc);
    return TRUE;
}

#define D(n, c)       { #n, c, 0, NULL, 0 }
#define C(n, c)       { #n, c, 0, h32_##n, 0 }
#define A_(n, c, f)   { #n, c, 0, h32_##f, 0 }

const WOW64_SIG gs_vWoW64GuiSigs[] = {
    // classes and windows
    C(RegisterClassA, 1), C(RegisterClassExA, 1), C(UnregisterClassA, 2), C(GetClassInfoA, 3), C(GetClassInfoExA, 3), C(GetClassNameA, 3),
    C(GetClassLongA, 2), C(SetClassLongA, 3), C(CreateWindowExA, 12), C(ShowWindow, 2), A_(ShowWindowAsync, 2, ShowWindow), D(UpdateWindow, 1),
    C(DestroyWindow, 1), A_(CloseWindow, 1, ret1), D(SetWindowTextA, 2), D(GetWindowTextA, 3), D(GetWindowTextLengthA, 1),
    D(GetClientRect, 2), D(GetWindowRect, 2), D(InvalidateRect, 3), D(InvalidateRgn, 3), C(ValidateRect, 2), A_(ValidateRgn, 2, ValidateRect),
    C(GetUpdateRect, 3), A_(GetUpdateRgn, 3, ret0), C(RedrawWindow, 4), A_(LockWindowUpdate, 1, ret1), C(MoveWindow, 6), C(SetWindowPos, 7),
    A_(BeginDeferWindowPos, 1, ret1), A_(EndDeferWindowPos, 1, ret1), C(GetWindowPlacement, 2), A_(SetWindowPlacement, 2, ret1),
    C(GetWindowLongA, 2), C(SetWindowLongA, 3), C(GetWindowWord, 2), C(SetWindowWord, 3), C(GetParent, 1), C(SetParent, 2), C(IsChild, 2),
    C(GetWindow, 2), A_(GetTopWindow, 1, ret0), C(FindWindowA, 2), A_(FindWindowExA, 4, ret0), C(EnumWindows, 2), C(EnumThreadWindows, 3),
    C(EnumChildWindows, 3), C(GetWindowThreadProcessId, 2), A_(AttachThreadInput, 3, ret1), C(GetActiveWindow, 0), C(SetActiveWindow, 1),
    A_(GetForegroundWindow, 0, GetActiveWindow), C(SetForegroundWindow, 1), C(BringWindowToTop, 1), C(GetLastActivePopup, 1),
    D(IsWindow, 1), D(IsWindowVisible, 1), C(IsWindowEnabled, 1), D(EnableWindow, 2), D(IsIconic, 1), D(IsZoomed, 1), A_(IsWindowUnicode, 1, ret0),
    A_(OpenIcon, 1, ret1), C(WindowFromPoint, 2), C(ChildWindowFromPoint, 3), D(ScreenToClient, 2), D(ClientToScreen, 2), C(MapWindowPoints, 4),
    C(SetPropA, 3), C(GetPropA, 2), C(RemovePropA, 2), D(AdjustWindowRect, 3), D(AdjustWindowRectEx, 4), D(GetDesktopWindow, 0),
    A_(GetShellWindow, 0, ret0), D(GetFocus, 0), C(SetFocus, 1), C(GetCapture, 0), D(SetCapture, 1), D(ReleaseCapture, 0),
    C(BeginPaint, 2), C(EndPaint, 2), D(GetDC, 1), A_(GetDCEx, 3, CreateDCA), D(ReleaseDC, 2), A_(GetWindowDC, 1, CreateDCA),
    A_(WindowFromDC, 1, GetActiveWindow), A_(FlashWindow, 2, ret0), A_(ScrollWindow, 5, ret0), A_(SetWindowRgn, 3, ret1),
    A_(MonitorFromWindow, 2, ret1), A_(MonitorFromPoint, 3, ret1), A_(PaintDesktop, 1, ret1),
    // messages
    C(GetMessageA, 4), C(PeekMessageA, 5), A_(TranslateMessage, 1, ret1), C(DispatchMessageA, 1), C(WaitMessage, 0), C(GetQueueStatus, 1),
    C(GetInputState, 0), C(MsgWaitForMultipleObjects, 5), C(MsgWaitForMultipleObjectsEx, 5), C(PostMessageA, 4), C(PostThreadMessageA, 4), C(PostQuitMessage, 1), C(SendMessageA, 4),
    C(SendMessageTimeoutA, 7), A_(SendNotifyMessageA, 4, SendMessageA), A_(ReplyMessage, 1, ret0), A_(InSendMessage, 0, ret0),
    C(CallWindowProcA, 5), C(DefWindowProcA, 4), C(GetMessagePos, 0), C(GetMessageTime, 0), A_(GetMessageExtraInfo, 0, ret0),
    C(RegisterWindowMessageA, 1), C(SetTimer, 4), C(KillTimer, 2), A_(SetWindowsHookA, 2, ret1), A_(SetWindowsHookExA, 4, ret1),
    A_(UnhookWindowsHookEx, 1, ret1), A_(CallNextHookEx, 4, ret0), A_(BroadcastSystemMessageA, 5, ret0),
    // input
    C(GetKeyState, 1), C(GetAsyncKeyState, 1), D(GetKeyboardState, 1), A_(SetKeyboardState, 1, ret1), C(MapVirtualKeyA, 2), C(GetKeyNameTextA, 3),
    C(ToAscii, 5), C(VkKeyScanA, 1), A_(GetKeyboardLayout, 1, ret0), A_(GetKeyboardType, 1, ret0), A_(GetKBCodePage, 0, ret0),
    A_(ActivateKeyboardLayout, 2, ret0), A_(keybd_event, 4, ret0), A_(mouse_event, 5, ret0),
    A_(RegisterHotKey, 4, ret1), A_(UnregisterHotKey, 2, ret1), C(SetCursor, 1), C(GetCursor, 0), D(ShowCursor, 1), D(GetCursorPos, 1),
    D(SetCursorPos, 2), D(ClipCursor, 1), C(GetClipCursor, 1), A_(LoadCursorA, 2, LoadHandle), A_(LoadIconA, 2, LoadHandle),
    A_(LoadCursorFromFileA, 1, first), C(LoadImageA, 6), A_(CreateCursor, 7, ret1), A_(CreateIconFromResource, 4, ret1), A_(CreateIconIndirect, 1, ret1),
    A_(DestroyCursor, 1, ret1), A_(DestroyIcon, 1, ret1), A_(CopyIcon, 1, first), A_(CopyCursor, 1, first), A_(CopyImage, 5, first), A_(DrawIcon, 4, ret1), A_(DrawIconEx, 9, ret1),
    A_(GetIconInfo, 2, ret0), A_(LoadBitmapA, 2, ret0), A_(CreateCaret, 4, ret1), A_(DestroyCaret, 0, ret1), A_(ShowCaret, 1, ret1),
    A_(HideCaret, 1, ret1), A_(SetCaretPos, 2, ret1), A_(TrackMouseEvent, 1, ret1), A_(_TrackMouseEvent, 1, ret1), D(GetDoubleClickTime, 0),
    C(GetSystemMetrics, 1), D(SystemParametersInfoA, 4), D(GetSysColor, 1), D(GetSysColorBrush, 1), A_(SetSysColors, 3, ret1), D(MessageBeep, 1),
    // rectangles
    C(SetRect, 5), C(SetRectEmpty, 1), C(CopyRect, 2), C(InflateRect, 3), C(OffsetRect, 3), C(IsRectEmpty, 1), C(EqualRect, 2), C(PtInRect, 3),
    C(IntersectRect, 3), C(UnionRect, 3),
    // dialogs
    C(DialogBoxParamA, 5), C(DialogBoxIndirectParamA, 5), C(CreateDialogParamA, 5), C(CreateDialogIndirectParamA, 5), C(EndDialog, 2),
    A_(DefDlgProcA, 4, DefWindowProcA), A_(IsDialogMessageA, 2, ret0), C(GetDlgItem, 2), C(GetDlgCtrlID, 1), C(SetDlgItemTextA, 3),
    C(GetDlgItemTextA, 4), C(SetDlgItemInt, 4), C(GetDlgItemInt, 4), C(SendDlgItemMessageA, 5), C(CheckDlgButton, 3), A_(CheckRadioButton, 4, ret1),
    C(IsDlgButtonChecked, 2), A_(GetNextDlgTabItem, 3, ret0), A_(GetNextDlgGroupItem, 3, ret0), C(GetDialogBaseUnits, 0), C(MapDialogRect, 2),
    C(MessageBoxA, 4), A_(MessageBoxExA, 5, MessageBoxA), A_(GetOpenFileNameA, 1, ret0), A_(GetSaveFileNameA, 1, ret0), A_(CommDlgExtendedError, 0, ret0),
    A_(ChooseColorA, 1, ret0), A_(ChooseFontA, 1, ret0), A_(InitCommonControls, 0, ret0), A_(InitCommonControlsEx, 1, ret1),
    A_(ImageList_Create, 5, ret0), A_(ImageList_Destroy, 1, ret1),
    // clipboard, menus, scroll bars
    D(OpenClipboard, 1), D(CloseClipboard, 0), D(EmptyClipboard, 0), D(SetClipboardData, 2), D(GetClipboardData, 1), D(IsClipboardFormatAvailable, 1),
    D(EnumClipboardFormats, 1), A_(RegisterClipboardFormatA, 1, ret0), D(CreateMenu, 0), D(CreatePopupMenu, 0), D(DestroyMenu, 1), D(AppendMenuA, 4),
    D(AppendMenuW, 4), D(InsertMenuA, 5), D(SetMenu, 2), D(GetMenu, 1), D(DrawMenuBar, 1), D(GetSubMenu, 2), D(EnableMenuItem, 3), D(CheckMenuItem, 3),
    D(TrackPopupMenu, 7), A_(LoadMenuA, 2, ret0), A_(GetSystemMenu, 2, ret0), A_(DeleteMenu, 3, ret1), A_(RemoveMenu, 3, ret1), A_(ModifyMenuA, 5, ret1),
    A_(GetMenuItemCount, 1, ret0), A_(GetMenuItemID, 2, ret0), A_(GetMenuState, 3, ret0), A_(GetMenuStringA, 5, ret0), A_(LoadAcceleratorsA, 2, ret1),
    A_(TranslateAcceleratorA, 3, ret0), A_(DestroyAcceleratorTable, 1, ret1), D(SetScrollInfo, 4), D(GetScrollInfo, 3), D(SetScrollRange, 5),
    D(GetScrollRange, 4), D(SetScrollPos, 4), D(GetScrollPos, 2), D(ShowScrollBar, 3), A_(EnableScrollBar, 3, ret1), A_(WinHelpA, 4, ret0),
    // input method
    A_(ImmGetContext, 1, ret0), A_(ImmReleaseContext, 2, ret1), A_(ImmAssociateContext, 2, ret0), A_(ImmCreateContext, 0, ret0),
    A_(ImmDestroyContext, 1, ret1), A_(ImmGetCompositionStringA, 4, ret0), A_(ImmSetCompositionStringA, 6, ret0), A_(ImmNotifyIME, 4, ret0),
    A_(ImmGetOpenStatus, 1, ret0), A_(ImmSetOpenStatus, 2, ret1), A_(ImmGetConversionStatus, 3, ret0), A_(ImmSetConversionStatus, 3, ret1),
    A_(ImmIsIME, 1, ret0), A_(ImmGetDefaultIMEWnd, 1, ret0), A_(ImmGetVirtualKey, 1, ret0), A_(ImmGetCandidateListA, 4, ret0),
    A_(ImmGetCandidateListCountA, 2, ret0), A_(ImmSetCompositionWindow, 2, ret1), A_(ImmSetCandidateWindow, 2, ret1), A_(ImmGetProperty, 2, ret0), A_(ImmIsUIWindowMessageA, 4, ret0),
    A_(ImmGetDescriptionA, 3, ret0), A_(ImmGetIMEFileNameA, 3, ret0), A_(ImmSimulateHotKey, 2, ret0), A_(ImmIsUIMessageA, 4, ret0),
    A_(ImmGetGuideLineA, 4, ret0), A_(ImmDisableIME, 1, ret1), A_(ImmConfigureIMEA, 4, ret0), A_(ImmEscapeA, 4, ret0), A_(ImmSetCompositionFontA, 2, ret1),
    // display
    C(EnumDisplaySettingsA, 3), A_(ChangeDisplaySettingsA, 2, ret0), A_(ChangeDisplaySettingsExA, 5, ret0), A_(EnumDisplayDevicesA, 4, ret0),
    // drawing
    C(CreateDCA, 4), A_(CreateICA, 4, CreateDCA), D(CreateCompatibleDC, 1), D(DeleteDC, 1), A_(SaveDC, 1, ret1), A_(RestoreDC, 2, ret1),
    D(CreateCompatibleBitmap, 3), A_(CreateDiscardableBitmap, 3, CreateRgn), C(CreateDIBSection, 6), C(CreateBitmap, 5), C(CreateBitmapIndirect, 1), C(CreateDIBitmap, 6),
    C(GetDIBits, 7), C(SetDIBits, 7), C(GetBitmapBits, 3), C(SetBitmapBits, 3), C(SetDIBColorTable, 4), C(GetDIBColorTable, 4),
    D(SelectObject, 2), C(DeleteObject, 1), C(GetObjectA, 3), D(GetCurrentObject, 2), A_(GetObjectType, 1, ret0), D(GetStockObject, 1),
    D(CreateSolidBrush, 1), A_(CreateBrushIndirect, 1, CreateBrush), C(CreateHatchBrush, 2), A_(CreatePatternBrush, 1, ret0), A_(SetBrushOrgEx, 4, ret1),
    D(CreatePen, 3), C(CreatePenIndirect, 1), A_(ExtCreatePen, 5, ret0), C(CreateFontA, 14), C(CreateFontIndirectA, 1), A_(AddFontResourceA, 1, ret1),
    A_(RemoveFontResourceA, 1, ret1), A_(EnumFontFamiliesA, 4, ret1), A_(EnumFontFamiliesExA, 5, ret1), A_(EnumFontsA, 4, ret1),
    C(BitBlt, 9), C(StretchBlt, 11), C(StretchDIBits, 13), C(SetDIBitsToDevice, 12), D(SetStretchBltMode, 2), A_(GetStretchBltMode, 1, ret1),
    C(PatBlt, 6), D(SetTextColor, 2), C(GetTextColor, 1), D(SetBkColor, 2), C(GetBkColor, 1), D(SetBkMode, 2), C(GetBkMode, 1), A_(SetROP2, 2, ret1),
    A_(GetROP2, 1, ret1), A_(SetPolyFillMode, 2, ret1), D(SetTextAlign, 2), A_(GetTextAlign, 1, ret0), A_(SetTextCharacterExtra, 2, ret0),
    A_(SetTextJustification, 3, ret1), A_(SetMapperFlags, 2, ret0), D(SetMapMode, 2), A_(GetMapMode, 1, ret1), A_(SetViewportOrgEx, 4, ret1), A_(SetWindowOrgEx, 4, ret1),
    A_(SetViewportExtEx, 4, ret1), A_(SetWindowExtEx, 4, ret1), A_(OffsetViewportOrgEx, 4, ret1), A_(DPtoLP, 3, ret1), A_(LPtoDP, 3, ret1),
    C(TextOutA, 5), C(ExtTextOutA, 8), C(DrawTextA, 5), D(GetTextExtentPoint32A, 4), C(GetTextExtentPointA, 4), C(GetTextExtentExPointA, 7),
    D(GetTextMetricsA, 2), C(GetCharWidthA, 4), A_(GetCharWidth32A, 4, GetCharWidthA), C(GetCharABCWidthsA, 4), C(GetTextFaceA, 3),
    A_(GetTextCharset, 1, ret0), A_(GetTextCharsetInfo, 3, ret0), A_(GetFontData, 5, ret0), A_(GetGlyphOutlineA, 7, ret0), A_(GetOutlineTextMetricsA, 3, ret0),
    A_(GetKerningPairsA, 3, ret0), C(Rectangle, 5), C(RoundRect, 7), C(Ellipse, 5), D(MoveToEx, 4), C(LineTo, 3), C(Polyline, 3), C(Polygon, 3),
    C(GetCurrentPositionEx, 2), C(SetPixel, 4), C(SetPixelV, 4), C(GetPixel, 3), C(FillRect, 3), C(FrameRect, 3), C(InvertRect, 2), C(DrawEdge, 4), C(DrawFocusRect, 2),
    A_(DrawFrameControl, 4, ret1), A_(ExtFloodFill, 5, ret1), A_(FillRgn, 3, ret1), A_(Arc, 9, ret1), A_(Pie, 9, ret1), C(GetClipBox, 2), C(GetDeviceCaps, 2),
    A_(CreateRectRgn, 4, CreateRgn), A_(CreateRectRgnIndirect, 1, CreateRgn), A_(CreateEllipticRgn, 4, CreateRgn), A_(CombineRgn, 4, ret1), A_(SetRectRgn, 5, ret1),
    A_(OffsetRgn, 3, ret1), A_(GetRgnBox, 2, ret1), A_(PtInRegion, 3, ret0), A_(SelectClipRgn, 2, ret1), A_(ExtSelectClipRgn, 3, ret1), A_(IntersectClipRect, 5, ret1),
    A_(ExcludeClipRect, 5, ret1), A_(PtVisible, 3, ret1), A_(RectVisible, 2, ret1), A_(GdiFlush, 0, ret1), A_(GdiSetBatchLimit, 1, ret1),
    C(CreatePalette, 1), C(SelectPalette, 3), A_(RealizePalette, 1, ret0), A_(UnrealizeObject, 1, ret1), C(GetPaletteEntries, 4), C(SetPaletteEntries, 4),
    A_(ResizePalette, 2, ret1), A_(AnimatePalette, 4, SetPaletteEntries), C(GetSystemPaletteEntries, 4), C(GetNearestPaletteIndex, 2), A_(GetNearestColor, 2, second),
    A_(GetSystemPaletteUse, 1, ret1), A_(SetSystemPaletteUse, 2, ret1), A_(CreateHalftonePalette, 1, ret0), A_(GetGraphicsMode, 1, ret1),
    { NULL, 0, 0, NULL, 0 }
};
