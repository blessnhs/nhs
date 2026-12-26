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

static WOW64_GUI* gui(void) { return wow_state()->gui; }
static GUI_WIN* winx(DWORD hwnd)
{
    DWORD i = hwnd - HWND0;
    return (i < WIN32_MAX_WINDOWS && wow_proc()->windows[i].used) ? &gui()->win[i] : NULL;
}
static WIN32_WINDOW* win64(DWORD hwnd) { return Win32_GetWindowByHwnd(wow_proc(), P32(hwnd)); }
static void copyn(char* d, const char* s, int cap)
{
    int i = 0;
    while (s[i] && i < cap - 1) { d[i] = s[i]; i++; }
    d[i] = '\0';
}

H(ret0)  { (void)a; return 0; }
H(ret1)  { (void)a; return 1; }
H(first) { return a[0]; }

// ============================================================================
// Classes and windows
// ============================================================================
static DWORD reg_class(const DWORD* w)
{
    WOW64_GUI* g = gui();
    int i;
    char nm[64];
    if (!w[9]) { wow_set_error(87); return 0; }
    if (w[9] < 0x10000U) SPrintf(nm, "#%d", w[9]); else copyn(nm, P32(w[9]), sizeof(nm));
    for (i = 0; i < MAX_CLASS; i++)
        if (g->cls[i].used && wow_stricmp(g->cls[i].name, nm) == 0) { wow_set_error(1410); return 0; }
    for (i = 0; i < MAX_CLASS && g->cls[i].used; i++) ;
    if (i == MAX_CLASS) return 0;
    W32_WNDCLASSA c;
    MemSet(&c, 0, sizeof(c));
    c.style = w[0];
    c.lpfnWndProc = (W32_WNDPROC)P32(w[1]);
    c.hInstance = P32(w[4]);
    c.hbrBackground = P32(w[7]);
    c.lpszClassName = nm;
    if (!(WORD)W64("RegisterClassA", &c)) return 0;
    g->cls[i].used = TRUE;
    copyn(g->cls[i].name, nm, 64);
    MemCpy(g->cls[i].w, w, 40);
    return CLASS_ATOM + (DWORD)i;
}
H(RegisterClassA)   { return reg_class(P32(a[0])); }
H(RegisterClassExA) { return reg_class((DWORD*)P32(a[0]) + 1); }
static int find_class(DWORD name)
{
    WOW64_GUI* g = gui();
    int i;
    if (name < 0x10000U) return (name >= CLASS_ATOM && name < CLASS_ATOM + MAX_CLASS && g->cls[name - CLASS_ATOM].used) ? (int)(name - CLASS_ATOM) : -1;
    for (i = 0; i < MAX_CLASS; i++)
        if (g->cls[i].used && wow_stricmp(g->cls[i].name, P32(name)) == 0) return i;
    return -1;
}
H(UnregisterClassA)
{
    int c = find_class(a[0]);
    if (c < 0) return 0;
    W64("UnregisterClassA", gui()->cls[c].name, 0);
    gui()->cls[c].used = FALSE;
    return 1;
}
H(GetClassInfoA)
{
    int c = find_class(a[1]);
    if (c < 0) { wow_set_error(1411); return 0; }
    MemCpy(P32(a[2]), gui()->cls[c].w, 40);
    return CLASS_ATOM + (DWORD)c;
}
H(GetClassInfoExA)
{
    int c = find_class(a[1]);
    if (c < 0) { wow_set_error(1411); return 0; }
    MemCpy((DWORD*)P32(a[2]) + 1, gui()->cls[c].w, 40);
    ((DWORD*)P32(a[2]))[11] = 0;
    return CLASS_ATOM + (DWORD)c;
}
H(GetClassNameA)
{
    GUI_WIN* w = winx(a[0]);
    if (!w || !a[2]) return 0;
    copyn(P32(a[1]), w->cls >= 0 ? gui()->cls[w->cls].name : "Control", (int)a[2]);
    return strlen(P32(a[1]));
}
static int class_index(int n)
{
    // GCL_ constants to positions in WNDCLASS
    switch (n) { case -26: return 0; case -24: return 1; case -20: return 2; case -18: return 3; case -16: return 4;
                 case -14: return 5; case -12: return 6; case -10: return 7; case -8: return 8; }
    return -1;
}
H(GetClassLongA) { GUI_WIN* w = winx(a[0]); int i = class_index((int)a[1]); return (w && w->cls >= 0 && i >= 0) ? gui()->cls[w->cls].w[i] : 0; }
H(SetClassLongA)
{
    GUI_WIN* w = winx(a[0]);
    int i = class_index((int)a[1]);
    if (!w || w->cls < 0 || i < 0) return 0;
    DWORD old = gui()->cls[w->cls].w[i];
    gui()->cls[w->cls].w[i] = a[2];
    return old;
}

static QWORD send_msg(DWORD hwnd, DWORD msg, DWORD wp, DWORD lp) { return W64("SendMessageA", hwnd, msg, wp, S32(lp)); }

// Windows tells a program that its window became the active one; games wait for this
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
    if (win64(hwnd)) send_msg(hwnd, 0x05, 0, ((DWORD)p->clientH << 16) | (DWORD)p->clientW);
}
// Going to the full screen makes the window the active one, also when the program never calls ShowWindow
void wow_activate_window(DWORD hwnd) { WIN32_WINDOW* p = win64(hwnd); if (p) p->visible = TRUE; window_shown(hwnd); }
static void window_active(DWORD hwnd) { WIN32_WINDOW* p = win64(hwnd); if (p && p->visible) window_shown(hwnd); }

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
    MemSet(w, 0, sizeof(*w));
    w->cls = find_class(a[1]);
    w->exStyle = a[0]; w->parent = a[8]; w->id = (a[3] & 0x40000000U) ? a[9] : 0; w->inst = a[10];
    w->isDialog = dlgProc ? TRUE : FALSE;
    w->extra[1] = dlgProc;
    if (w->cls >= 0) cn = g->cls[w->cls].name;
    else if (a[1] < 0x10000U) { SPrintf(nm, "#%d", a[1]); cn = nm; }
    else cn = (const char*)P32(a[1]);
    cs[0] = a[11]; cs[1] = a[10]; cs[2] = a[9]; cs[3] = a[8]; cs[4] = a[7]; cs[5] = a[6]; cs[6] = a[5]; cs[7] = a[4];
    cs[8] = a[3]; cs[9] = a[2]; cs[10] = a[1]; cs[11] = a[0];
    BOOL control = !wow_stricmp(cn, "BUTTON") || !wow_stricmp(cn, "STATIC") || !wow_stricmp(cn, "EDIT") || !wow_stricmp(cn, "LISTBOX");
    if (w->cls < 0 && !control && !dlgProc) DebugLog_Write("WOW64", "Window class %.60s is not known", cn);
    DWORD h = (DWORD)W64("CreateWindowExA", a[0], cn, P32(a[2]), a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], cs);
    if (h && (a[3] & W32_WS_VISIBLE)) window_shown(h);
    return h;
}
H(CreateWindowExA) { return create_window(a, 0); }
H(ShowWindow)
{
    WIN32_WINDOW* w = win64(a[0]);
    BOOL was = w ? w->visible : FALSE;
    if (!w) return 0;
    W64("ShowWindow", a[0], a[1] == 6 || a[1] == 2 ? 1 : a[1]);
    if (a[1]) window_shown(a[0]);
    return was;
}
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
H(SetWindowPos)
{
    WIN32_PROCESS* p = wow_proc();
    if (p->fsW && p->fsHwnd == P32(a[0])) return 1;
    WIN32_WINDOW* w = win64(a[0]);
    if (!w) return 0;
    if (w->isChild) { if (!(a[6] & 1) || !(a[6] & 2)) { WIN32_CONTROL* c = &p->controls[w->ctrlIdx]; if (!(a[6] & 2)) { c->x = (int)a[2]; c->y = (int)a[3]; } if (!(a[6] & 1)) { c->w = (int)a[4]; c->h = (int)a[5]; } } return 1; }
    W64("SetWindowPos", a[0], a[1], a[2], a[3], a[4], a[5], a[6]);
    if (a[6] & 0x40) { W64("ShowWindow", a[0], 1); window_shown(a[0]); }
    else if (!(a[6] & 0x10)) window_active(a[0]);       // without SWP_NOACTIVATE
    return 1;
}
H(MoveWindow)
{
    WIN32_PROCESS* p = wow_proc();
    if (p->fsW && p->fsHwnd == P32(a[0])) return 1;
    return W64("MoveWindow", a[0], a[1], a[2], a[3], a[4], a[5]);
}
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
            if ((a[2] & W32_WS_VISIBLE) && !p->visible) W64("ShowWindow", a[0], 1);
            break;
        case -20: w->exStyle = a[2]; break;
        case -21: p->userData = a[2]; break;
    }
    return old;
}
H(GetWindowWord)  { return h32_GetWindowLongA(a) & 0xFFFF; }
H(SetWindowWord)
{
    GUI_WIN* w = winx(a[0]);
    if (!w || a[1] > 62) return 0;
    WORD* p = (WORD*)((BYTE*)w->extra + a[1]);
    WORD old = *p;
    *p = (WORD)a[2];
    return old;
}
H(GetParent)      { GUI_WIN* w = winx(a[0]); return w ? w->parent : 0; }
H(SetParent)      { GUI_WIN* w = winx(a[0]); DWORD o = w ? w->parent : 0; if (w) w->parent = a[1]; return o; }
H(GetDlgCtrlID)   { GUI_WIN* w = winx(a[0]); return w ? w->id : 0; }
H(IsChild)        { GUI_WIN* w = winx(a[1]); return (w && w->parent == a[0] && a[0]) ? 1 : 0; }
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
H(EnumWindows)
{
    WIN32_PROCESS* p = wow_proc();
    DWORD i, args[2];
    for (i = 0; i < WIN32_MAX_WINDOWS; i++)
        if (p->windows[i].used && !p->windows[i].isChild)
            { args[0] = HWND0 + i; args[1] = a[1]; if (!WoW64_Call32(a[0], 2, args)) break; }
    return 1;
}
H(EnumThreadWindows) { DWORD b[2] = { a[1], a[2] }; return h32_EnumWindows(b); }
H(EnumChildWindows)
{
    WIN32_PROCESS* p = wow_proc();
    DWORD i, args[2];
    for (i = 0; i < WIN32_MAX_WINDOWS; i++)
        if (p->windows[i].used && a[0] && gui()->win[i].parent == a[0])
            { args[0] = HWND0 + i; args[1] = a[2]; if (!WoW64_Call32(a[1], 2, args)) break; }
    return 1;
}
H(GetWindowThreadProcessId) { if (a[1]) *(DWORD*)P32(a[1]) = wow_teb()[8]; return winx(a[0]) ? gui()->uiTid : 0; }
H(GetActiveWindow)  { (void)a; WIN32_WINDOW* w = win64(A32(wow_proc()->activeHwnd)); return w ? A32(wow_proc()->activeHwnd) : 0; }
H(SetForegroundWindow) { QWORD r = W64("SetForegroundWindow", a[0]); window_active(a[0]); return r; }
H(BringWindowToTop) { return h32_SetForegroundWindow(a); }
H(SetFocus)         { QWORD r = W64("SetFocus", (QWORD)(long)(int)a[0]); window_active(a[0]); return r; }
H(SetActiveWindow)  { DWORD o = A32(wow_proc()->activeHwnd); if (win64(a[0])) W64("SetForegroundWindow", a[0]); return o; }
H(GetLastActivePopup) { return a[0]; }
H(GetWindowPlacement)
{
    DWORD* w = (DWORD*)P32(a[1]);
    MemSet(w + 1, 0, 40);
    w[2] = 1;
    return W64("GetWindowRect", a[0], w + 7);
}
H(IsWindowEnabled)  { WIN32_WINDOW* w = win64(a[0]); return (w && !(w->isChild && wow_proc()->controls[w->ctrlIdx].disabled)) ? 1 : 0; }
H(WindowFromPoint)  { (void)a; return A32(wow_proc()->activeHwnd); }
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
H(MapWindowPoints)
{
    W32_POINT z = { 0, 0 };
    DWORD i;
    W32_POINT* p = (W32_POINT*)P32(a[2]);
    if (a[0]) W64("ClientToScreen", a[0], &z);
    if (a[1]) W64("ScreenToClient", a[1], &z);
    for (i = 0; i < a[3]; i++) { p[i].x += z.x; p[i].y += z.y; }
    return ((DWORD)(z.y & 0xFFFF) << 16) | (DWORD)(z.x & 0xFFFF);
}
H(SetPropA)
{
    WOW64_GUI* g = gui();
    char nm[60];
    int i, f = -1;
    if (a[1] < 0x10000U) SPrintf(nm, "#%d", a[1]); else copyn(nm, P32(a[1]), sizeof(nm));
    for (i = 0; i < MAX_PROP; i++)
    {
        if (g->prop[i].hwnd == a[0] && wow_stricmp(g->prop[i].name, nm) == 0) { f = i; break; }
        if (f < 0 && (!g->prop[i].hwnd || !winx(g->prop[i].hwnd))) f = i;
    }
    if (f < 0) return 0;
    g->prop[f].hwnd = a[0]; g->prop[f].val = a[2]; strcpy(g->prop[f].name, nm);
    return 1;
}
static GUI_PROP* prop_of(DWORD* a)
{
    WOW64_GUI* g = gui();
    char nm[60];
    int i;
    if (a[1] < 0x10000U) SPrintf(nm, "#%d", a[1]); else copyn(nm, P32(a[1]), sizeof(nm));
    for (i = 0; i < MAX_PROP; i++)
        if (g->prop[i].hwnd == a[0] && wow_stricmp(g->prop[i].name, nm) == 0) return &g->prop[i];
    return NULL;
}
H(GetPropA)    { GUI_PROP* p = a[0] ? prop_of(a) : NULL; return p ? p->val : 0; }
H(RemovePropA) { GUI_PROP* p = a[0] ? prop_of(a) : NULL; DWORD v = p ? p->val : 0; if (p) p->hwnd = 0; return v; }
H(ValidateRect) { WIN32_WINDOW* w = win64(a[0]); if (w) w->needsPaint = FALSE; return 1; }
H(GetUpdateRect)
{
    WIN32_WINDOW* w = win64(a[0]);
    if (a[1]) MemSet(P32(a[1]), 0, 16);
    if (!w || !w->needsPaint) return 0;
    if (a[1]) W64("GetClientRect", a[0], P32(a[1]));
    return 1;
}
H(RedrawWindow) { return W64("InvalidateRect", a[0], 0, 1); }

H(BeginPaint)
{
    DWORD* o = (DWORD*)P32(a[1]);
    W32_PAINTSTRUCT ps;
    MemSet(&ps, 0, sizeof(ps));
    DWORD hdc = (DWORD)W64("BeginPaint", a[0], &ps);
    if (o)
    {
        MemSet(o, 0, 64);
        o[0] = hdc;
        MemCpy(o + 2, &ps.rcPaint, 16);
    }
    return hdc;
}
H(EndPaint)
{
    W32_PAINTSTRUCT ps;
    MemSet(&ps, 0, sizeof(ps));
    if (a[1]) ps.hdc = P32(*(DWORD*)P32(a[1]));
    W64("EndPaint", a[0], &ps);
    wow_com_expose(wow_state());
    return 1;
}

// ============================================================================
// Messages
// ============================================================================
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

static BOOL msg_match(const W32_MSG* m, const DWORD* f)      // f: hwnd, first, last
{
    if (m->message == W32_WM_QUIT) return TRUE;
    if (f[0] && f[0] != 0xFFFFFFFFU && A32(m->hwnd) != f[0]) return FALSE;
    return (!f[1] && !f[2]) || (m->message >= f[1] && m->message <= f[2]);
}

static void msg_adapt(WOW64_GUI* g, W32_MSG* m)
{
    BYTE* keys = wow_proc()->keyState;
    DWORD vk = (DWORD)m->wParam & 255;
    if (m->message == W32_WM_KEYDOWN || m->message == W32_WM_KEYUP)
    {
        static const BYTE scan[] = "\0\0\0\0\0\0\0\0\x0E\x0F\0\0\0\x1C\0\0\x2A\x1D\x38";
        BOOL up = (m->message == W32_WM_KEYUP) ? TRUE : FALSE, alt = keys[W32_VK_MENU] ? TRUE : FALSE;
        DWORD lp = 1;
        if (vk < sizeof(scan) - 1) lp |= (DWORD)scan[vk] << 16;
        else if (vk == W32_VK_ESCAPE) lp |= 1U << 16;
        if (vk >= 0x21 && vk <= 0x2E) lp |= 1U << 24;
        if (up) lp |= 0xC0000000U;
        else if (g->keyDown[vk]) lp |= 1U << 30;
        g->keyDown[vk] = up ? 0 : 1;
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
        int dx = (short)pos - (short)g->clickPos, dy = (short)(pos >> 16) - (short)(g->clickPos >> 16);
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
        MemSet(m, 0, sizeof(*m));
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
static void msg_out(WOW64_GUI* g, const W32_MSG* m, DWORD out)
{
    DWORD* o = (DWORD*)P32(out);
    int x = 0, y = 0;
    GetCursorPosition(&x, &y);
    if (wow_proc()->fsW) { x = wow_proc()->cursorX; y = wow_proc()->cursorY; }
    g->lastTime = m->time ? m->time : (DWORD)GetTickCount();
    g->lastPos = ((DWORD)(y & 0xFFFF) << 16) | (DWORD)(x & 0xFFFF);
    if (!o) return;
    o[0] = A32(m->hwnd); o[1] = m->message; o[2] = (DWORD)m->wParam; o[3] = (DWORD)m->lParam; o[4] = g->lastTime;
    o[5] = (DWORD)x; o[6] = (DWORD)y;
}
H(PeekMessageA)
{
    W32_MSG m;
    if (!msg_fetch(&m, a + 1, (a[4] & 1) ? TRUE : FALSE)) return 0;
    if ((a[4] & 1) && m.message == W32_WM_MOUSEMOVE) send_msg(A32(m.hwnd), 0x20, A32(m.hwnd), 1 | (W32_WM_MOUSEMOVE << 16));
    msg_out(gui(), &m, a[0]);
    return 1;
}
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
            else if (GetTickCount() - empty > 3000) { MemSet(&m, 0, sizeof(m)); m.message = W32_WM_QUIT; break; }
        }
        else empty = 0;
        Sleep(1);
    }
    if (m.message == W32_WM_MOUSEMOVE) send_msg(A32(m.hwnd), 0x20, A32(m.hwnd), 1 | (W32_WM_MOUSEMOVE << 16));
    msg_out(g, &m, a[0]);
    return m.message == W32_WM_QUIT ? 0 : 1;
}
static BOOL has_message(void)
{
    static const DWORD all[3] = { 0, 0, 0 };
    W32_MSG m;
    return msg_fetch(&m, all, FALSE);
}
H(WaitMessage)      { (void)a; while (!has_message()) Sleep(1); return 1; }
H(GetQueueStatus)   { return has_message() ? (a[0] << 16) | a[0] : 0; }
H(GetInputState)    { (void)a; return has_message(); }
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
H(MsgWaitForMultipleObjectsEx) { DWORD b[5] = { a[0], a[1], FALSE, a[2], a[3] }; return h32_MsgWaitForMultipleObjects(b); }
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
    MemSet(&q, 0, sizeof(q));
    q.hwnd = P32(m[0]); q.message = m[1]; q.wParam = m[2]; q.lParam = (W32_LPARAM)(int)m[3]; q.time = m[4];
    return W64("DispatchMessageA", &q);
}
H(PostThreadMessageA)
{
    WOW64_GUI* g = gui();
    W32_MSG m;
    MemSet(&m, 0, sizeof(m));
    m.message = a[1]; m.wParam = a[2]; m.lParam = (W32_LPARAM)(int)a[3]; m.time = (DWORD)GetTickCount();
    pend_add(g, &m, a[0], FALSE);
    return 1;
}
H(PostQuitMessage)
{
    W32_MSG m;
    MemSet(&m, 0, sizeof(m));
    m.message = W32_WM_QUIT; m.wParam = a[0];
    pend_add(gui(), &m, wow_teb()[9], FALSE);
    return 0;
}
H(PostMessageA) { if (a[0] == 0) { DWORD b[4] = { wow_teb()[9], a[1], a[2], a[3] }; return h32_PostThreadMessageA(b); } return W64("PostMessageA", a[0], a[1], a[2], S32(a[3])); }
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
H(SendMessageTimeoutA) { QWORD r = h32_SendMessageA(a); if (a[6]) *(DWORD*)P32(a[6]) = (DWORD)r; return 1; }
H(CallWindowProcA)     { return a[0] ? WoW64_Call32(a[0], 4, a + 1) : 0; }
H(GetMessagePos)       { (void)a; return gui()->lastPos; }
H(GetMessageTime)      { (void)a; return gui()->lastTime; }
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
H(KillTimer)
{
    WOW64_GUI* g = gui();
    int i;
    for (i = 0; i < WIN32_MAX_TIMERS; i++)
        if (g->timer[i].cb && g->timer[i].hwnd == a[0] && g->timer[i].id == a[1]) g->timer[i].cb = 0;
    return W64("KillTimer", a[0], a[1]);
}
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
H(GetKeyState)      { return (a[0] < 256 && wow_proc()->keyState[a[0]]) ? 0xFFFF8000U : 0; }
H(GetAsyncKeyState)
{
    // The state changes when messages are taken; a loop that only asks for keys must see new ones, too
    if (wow_teb()[9] == gui()->uiTid) has_message();
    return h32_GetKeyState(a);
}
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
H(GetKeyNameTextA)
{
    DWORD q[2] = { (a[0] >> 16) & 255, 1 }, vk = (DWORD)h32_MapVirtualKeyA(q);
    char t[8];
    if (vk >= '0' && vk <= 'Z') SPrintf(t, "%c", vk); else SPrintf(t, "K%d", q[0]);
    copyn(P32(a[1]), t, (int)a[2]);
    return strlen(P32(a[1]));
}
H(ToAscii)
{
    DWORD vk = a[0];
    if (vk >= 'A' && vk <= 'Z' && !(((BYTE*)P32(a[2]))[16] & 0x80)) vk += 32;
    if (vk < 8 || (vk > 0x20 && vk < '0') || vk > 'z') return 0;
    *(WORD*)P32(a[3]) = (WORD)vk;
    return 1;
}
H(VkKeyScanA) { DWORD c = a[0] & 255; if (c >= 'a' && c <= 'z') return c - 32; if (c >= 'A' && c <= 'Z') return c | 0x100; return c; }
H(SetCursor)  { WOW64_GUI* g = gui(); DWORD o = g->cursor; g->cursor = a[0]; wow_proc()->cursorNone = a[0] ? FALSE : TRUE; return o; }
H(GetCursor)  { (void)a; return gui()->cursor; }
H(GetCapture)  { (void)a; return A32(wow_proc()->captureHwnd); }
H(GetClipCursor)
{
    int* r = (int*)P32(a[0]);
    r[0] = r[1] = 0;
    r[2] = (int)W64("GetSystemMetrics", 0); r[3] = (int)W64("GetSystemMetrics", 1);
    return 1;
}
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
H(LoadHandle) { return a[1] ? 0x6800U + (a[1] & 0xFF) : 0; }           // cursors and icons are only numbers
H(LoadImageA) { return a[2] ? 0x6800U + (a[1] & 0xFF) : 0; }

// ============================================================================
// Rectangles
// ============================================================================
#define R(i)  ((int*)P32(a[i]))
H(SetRect)       { int* r = R(0); r[0] = (int)a[1]; r[1] = (int)a[2]; r[2] = (int)a[3]; r[3] = (int)a[4]; return 1; }
H(SetRectEmpty)  { MemSet(R(0), 0, 16); return 1; }
H(CopyRect)      { MemCpy(R(0), R(1), 16); return 1; }
H(InflateRect)   { int* r = R(0); r[0] -= (int)a[1]; r[1] -= (int)a[2]; r[2] += (int)a[1]; r[3] += (int)a[2]; return 1; }
H(OffsetRect)    { int* r = R(0); r[0] += (int)a[1]; r[1] += (int)a[2]; r[2] += (int)a[1]; r[3] += (int)a[2]; return 1; }
H(IsRectEmpty)   { int* r = R(0); return r[0] >= r[2] || r[1] >= r[3]; }
H(EqualRect)     { return MemCmp(R(0), R(1), 16) == 0; }
H(PtInRect)      { int* r = R(0); return (int)a[1] >= r[0] && (int)a[1] < r[2] && (int)a[2] >= r[1] && (int)a[2] < r[3]; }
H(IntersectRect)
{
    int *x = R(1), *y = R(2), r[4];
    r[0] = x[0] > y[0] ? x[0] : y[0]; r[1] = x[1] > y[1] ? x[1] : y[1];
    r[2] = x[2] < y[2] ? x[2] : y[2]; r[3] = x[3] < y[3] ? x[3] : y[3];
    BOOL ok = r[0] < r[2] && r[1] < r[3];
    if (!ok) MemSet(r, 0, 16);
    MemCpy(R(0), r, 16);
    return ok;
}
H(UnionRect)
{
    int *x = R(1), *y = R(2), r[4];
    if (x[0] >= x[2] || x[1] >= x[3]) x = y;
    if (y[0] >= y[2] || y[1] >= y[3]) y = x;
    r[0] = x[0] < y[0] ? x[0] : y[0]; r[1] = x[1] < y[1] ? x[1] : y[1];
    r[2] = x[2] > y[2] ? x[2] : y[2]; r[3] = x[3] > y[3] ? x[3] : y[3];
    MemCpy(R(0), r, 16);
    return r[0] < r[2] && r[1] < r[3];
}
#undef R

// ============================================================================
// Dialogs from templates
// ============================================================================
static const WORD* tpl_text(const WORD* p, char* out, int cap, DWORD* ord)
{
    int n = 0;
    *ord = 0;
    if (*p == 0xFFFF) { *ord = p[1]; out[0] = '\0'; return p + 2; }
    for (; *p; p++) if (n < cap - 1) out[n++] = *p < 256 ? (char)*p : '?';
    out[n] = '\0';
    return p + 1;
}
static DWORD dlg_create(DWORD inst, const void* tpl, DWORD parent, DWORD proc, DWORD param, BOOL modal)
{
    const WORD* p = (const WORD*)tpl;
    char cls[64], title[256];
    DWORD ord, i, style, count, focus = 0;
    short r[4];
    if (!p || !proc) return 0;
    BOOL ex = (p[0] == 1 && p[1] == 0xFFFF) ? TRUE : FALSE;
    if (ex) { style = *(const DWORD*)(p + 6); count = p[8]; MemCpy(r, p + 9, 8); p += 13; }
    else { style = *(const DWORD*)p; count = p[4]; MemCpy(r, p + 5, 8); p += 9; }
    p = tpl_text(p, cls, sizeof(cls), &ord);
    p = tpl_text(p, cls, sizeof(cls), &ord);
    p = tpl_text(p, title, sizeof(title), &ord);
    if (style & 0x40) { p += ex ? 3 : 1; while (*p++) ; }
    int sw = (int)W64("GetSystemMetrics", 0), sh = (int)W64("GetSystemMetrics", 1);
    int w = r[2] * 2 + 4, h = r[3] * 2 + WINDOW_TITLEBAR_HEIGHT + 2;
    static const char dlgClass[] = "JGDIALOG";
    DWORD a[12] = { 0, A32(dlgClass), A32(title), style & ~W32_WS_CHILD & ~W32_WS_VISIBLE, (DWORD)((sw - w) / 2), (DWORD)((sh - h) / 2),
                    (DWORD)w, (DWORD)h, 0, 0, inst, 0 };
    DWORD hwnd = create_window(a, proc);
    if (!hwnd) return 0;
    winx(hwnd)->parent = parent;
    winx(hwnd)->modal = modal;
    for (i = 0; i < count; i++)
    {
        DWORD st, id;
        p = (const WORD*)(((QWORD)p + 3) & ~3ULL);
        if (ex) { st = *(const DWORD*)(p + 4); MemCpy(r, p + 6, 8); id = *(const DWORD*)(p + 10); p += 12; }
        else { st = *(const DWORD*)p; MemCpy(r, p + 4, 8); id = p[8]; p += 9; }
        p = tpl_text(p, cls, sizeof(cls), &ord);
        if (ord) strcpy(cls, ord == 0x80 ? "BUTTON" : ord == 0x81 ? "EDIT" : ord == 0x83 ? "LISTBOX" : "STATIC");
        p = tpl_text(p, title, sizeof(title), &ord);
        p = (const WORD*)((const BYTE*)p + 2 + (ex ? p[0] : (p[0] > 2 ? p[0] - 2 : 0)));
        DWORD c[12] = { 0, A32(cls), A32(title), st | W32_WS_CHILD, (DWORD)(r[0] * 2), (DWORD)(r[1] * 2), (DWORD)(r[2] * 2), (DWORD)(r[3] * 2), hwnd, id, inst, 0 };
        DWORD hc = create_window(c, 0);
        if (hc && !focus && (st & 0x10000)) focus = hc;
    }
    W64("ShowWindow", hwnd, 1);
    window_shown(hwnd);
    DWORD init[4] = { hwnd, 0x110, focus, param };
    WoW64_Call32(proc, 4, init);
    return hwnd;
}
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
static const void* dlg_template(DWORD inst, DWORD name)
{
    return wow_find_resource(wow_module_from_handle(wow_state(), inst), 5, name, NULL, NULL);
}
H(DialogBoxParamA)
{
    DWORD h = dlg_create(a[0], dlg_template(a[0], a[1]), a[2], a[3], a[4], TRUE);
    return h ? dlg_run(h) : 0xFFFFFFFFU;
}
H(DialogBoxIndirectParamA)
{
    DWORD h = dlg_create(a[0], P32(a[1]), a[2], a[3], a[4], TRUE);
    return h ? dlg_run(h) : 0xFFFFFFFFU;
}
H(CreateDialogParamA)         { return dlg_create(a[0], dlg_template(a[0], a[1]), a[2], a[3], a[4], FALSE); }
H(CreateDialogIndirectParamA) { return dlg_create(a[0], P32(a[1]), a[2], a[3], a[4], FALSE); }
H(EndDialog)          { GUI_WIN* w = winx(a[0]); if (!w) return 0; w->result = a[1]; w->ended = TRUE; return 1; }
H(GetDlgItem)
{
    int i;
    for (i = 0; i < WIN32_MAX_WINDOWS; i++)
        if (wow_proc()->windows[i].used && gui()->win[i].parent == a[0] && gui()->win[i].id == a[1] && a[0]) return HWND0 + (DWORD)i;
    return 0;
}
H(SetDlgItemTextA)    { DWORD h = (DWORD)h32_GetDlgItem(a); return h ? W64("SetWindowTextA", h, P32(a[2])) : 0; }
H(GetDlgItemTextA)    { DWORD h = (DWORD)h32_GetDlgItem(a); return h ? W64("GetWindowTextA", h, P32(a[2]), a[3]) : 0; }
H(SetDlgItemInt)      { char t[16]; DWORD b[3] = { a[0], a[1], A32(t) }; SPrintf(t, "%d", (int)a[2]); return h32_SetDlgItemTextA(b); }
H(GetDlgItemInt)
{
    char t[32];
    DWORD b[4] = { a[0], a[1], A32(t), sizeof(t) };
    t[0] = '\0';
    QWORD n = h32_GetDlgItemTextA(b);
    if (a[2]) *(DWORD*)P32(a[2]) = n ? 1 : 0;
    return (DWORD)atoi(t);
}
H(SendDlgItemMessageA){ DWORD b[4] = { (DWORD)h32_GetDlgItem(a), a[2], a[3], a[4] }; return b[0] ? h32_SendMessageA(b) : 0; }
H(CheckDlgButton)     { DWORD b[4] = { (DWORD)h32_GetDlgItem(a), 0xF1, a[2], 0 }; return b[0] ? (h32_SendMessageA(b), 1) : 0; }
H(IsDlgButtonChecked) { DWORD b[4] = { (DWORD)h32_GetDlgItem(a), 0xF0, 0, 0 }; return b[0] ? h32_SendMessageA(b) : 0; }
H(GetDialogBaseUnits) { (void)a; return 8 | (16U << 16); }
H(MapDialogRect)      { int i, *r = (int*)P32(a[1]); for (i = 0; i < 4; i++) r[i] *= 2; return 1; }
H(MessageBoxA)
{
    DebugLog_Write("WOW64", "MESSAGE %.60s: %.180s", a[2] ? (const char*)P32(a[2]) : "", a[1] ? (const char*)P32(a[1]) : "");
    return W64("MessageBoxA", a[0], P32(a[1]), P32(a[2]), a[3]);
}

// ============================================================================
// Bitmaps with their own memory (DIB sections, monochrome bitmaps). The drawing functions work on
// 32-bit pixels, so the memory is converted before and after them.
// ============================================================================
static DWORD dib_get(const GUI_DIB* d, const BYTE* row, int x)
{
    switch (d->bpp)
    {
        case 1:  return d->pal[(row[x >> 3] >> (7 - (x & 7))) & 1];
        case 4:  return d->pal[(row[x >> 1] >> ((x & 1) ? 0 : 4)) & 15];
        case 8:  return d->pal[row[x]];
        case 16: { WORD v = ((const WORD*)row)[x]; return ((DWORD)(v & 0x7C00) << 9) | ((DWORD)(v & 0x3E0) << 6) | ((DWORD)(v & 0x1F) << 3); }
        case 24: return row[x * 3] | ((DWORD)row[x * 3 + 1] << 8) | ((DWORD)row[x * 3 + 2] << 16);
    }
    return ((const DWORD*)row)[x] & 0xFFFFFF;
}
static int nearest(const DWORD* pal, int n, DWORD c)
{
    int i, best = 0, bd = 0x7FFFFFFF;
    for (i = 0; i < n; i++)
    {
        int r = (int)((pal[i] >> 16) & 255) - (int)((c >> 16) & 255), g = (int)((pal[i] >> 8) & 255) - (int)((c >> 8) & 255), b = (int)(pal[i] & 255) - (int)(c & 255);
        int dd = r * r + g * g + b * b;
        if (dd < bd) { bd = dd; best = i; if (!dd) break; }
    }
    return best;
}
static void dib_put_row(const GUI_DIB* d, BYTE* row, const DWORD* src, int w)
{
    int x;
    DWORD last = 0xFFFFFFFFU;
    int idx = 0;
    for (x = 0; x < w; x++)
    {
        DWORD c = src[x] & 0xFFFFFF;
        if (d->bpp <= 8)
        {
            if (c != last) { last = c; idx = nearest(d->pal, 1 << d->bpp, c); }
            if (d->bpp == 8) row[x] = (BYTE)idx;
            else if (d->bpp == 4) row[x >> 1] = (BYTE)((x & 1) ? (row[x >> 1] & 0xF0) | idx : (row[x >> 1] & 0x0F) | (idx << 4));
            else row[x >> 3] = (BYTE)((row[x >> 3] & ~(0x80 >> (x & 7))) | (idx ? 0x80 >> (x & 7) : 0));
        }
        else if (d->bpp == 16) ((WORD*)row)[x] = (WORD)(((c >> 9) & 0x7C00) | ((c >> 6) & 0x3E0) | ((c >> 3) & 0x1F));
        else if (d->bpp == 24) { row[x * 3] = (BYTE)c; row[x * 3 + 1] = (BYTE)(c >> 8); row[x * 3 + 2] = (BYTE)(c >> 16); }
        else ((DWORD*)row)[x] = c;
    }
}
static GUI_DIB* dib_of(DWORD hbm)
{
    int i;
    for (i = 0; hbm && i < MAX_DIB; i++) if (gui()->dib[i].hbm == hbm) return &gui()->dib[i];
    return NULL;
}
static WIN32_BITMAP* bitmap_of(DWORD hbm)
{
    WIN32_PROCESS* p = wow_proc();
    DWORD i = hbm - HGDI0;
    if (i >= WIN32_MAX_GDIOBJS || !p->gdiObjs[i].used || p->gdiObjs[i].objType != 3) return NULL;
    WIN32_BITMAP* b = &p->bitmaps[p->gdiObjs[i].bitmapIdx];
    return b->used ? b : NULL;
}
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
static void dib_from_pixels(GUI_DIB* d, WIN32_BITMAP* b)
{
    int y;
    for (y = 0; y < d->h; y++) dib_put_row(d, d->bits + (long)(d->topDown ? y : d->h - 1 - y) * d->pitch, b->pixels + (long)y * b->w, d->w);
}
static void dib_in(DWORD hdc)  { WIN32_BITMAP* b; GUI_DIB* d = dib_of_dc(hdc, &b); if (d) dib_to_pixels(d, b); }
static void dib_out(DWORD hdc) { WIN32_BITMAP* b; GUI_DIB* d = dib_of_dc(hdc, &b); if (d) dib_from_pixels(d, b); }

static DWORD dib_create(DWORD hdc, int w, int h, int bpp, BOOL topDown, int align)
{
    WOW64_GUI* g = gui();
    int i;
    for (i = 0; i < MAX_DIB && g->dib[i].hbm; i++) ;
    if (i == MAX_DIB || w <= 0 || h <= 0 || w > 8192 || h > 8192) return 0;
    GUI_DIB* d = &g->dib[i];
    MemSet(d, 0, sizeof(*d));
    d->w = w; d->h = h; d->bpp = bpp; d->topDown = topDown;
    d->pitch = ((w * bpp + align * 8 - 1) / (align * 8)) * align;
    d->bits = (BYTE*)wow_heap_alloc(wow_state(), (QWORD)d->pitch * h, TRUE);
    if (!d->bits) return 0;
    d->pal[1] = 0xFFFFFF;
    d->hbm = (DWORD)W64("CreateCompatibleBitmap", hdc, w, h);
    if (!d->hbm) { wow_heap_free(wow_state(), d->bits); return 0; }
    return d->hbm;
}
static void dib_colors(GUI_DIB* d, const DWORD* bmi)
{
    int i, n = d->bpp <= 8 ? 1 << d->bpp : 0;
    const DWORD* c = (const DWORD*)((const BYTE*)bmi + bmi[0]);
    if (bmi[8] && (int)bmi[8] < n) n = (int)bmi[8];
    for (i = 0; i < n; i++) d->pal[i] = c[i] & 0xFFFFFF;
}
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
H(CreateBitmap)
{
    int bpp = (int)(a[2] * a[3]);
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24) bpp = 32;
    DWORD hbm = dib_create(0, (int)a[0], (int)a[1], bpp, TRUE, 2);
    GUI_DIB* d = dib_of(hbm);
    if (d && a[4]) MemCpy(d->bits, P32(a[4]), d->pitch * d->h);
    return hbm;
}
H(CreateBitmapIndirect) { DWORD* b = (DWORD*)P32(a[0]); DWORD c[5] = { b[1], b[2], ((WORD*)b)[8], ((WORD*)b)[9], b[5] }; return h32_CreateBitmap(c); }
static BOOL bits_format(GUI_DIB* t, const DWORD* bmi, void* bits)
{
    int h = (int)bmi[2];
    MemSet(t, 0, sizeof(*t));
    t->w = (int)bmi[1]; t->h = h < 0 ? -h : h; t->topDown = h < 0 ? TRUE : FALSE;
    t->bpp = ((const WORD*)bmi)[7];
    t->pitch = ((t->w * t->bpp + 31) / 32) * 4;
    t->bits = (BYTE*)bits;
    return t->bpp == 1 || t->bpp == 4 || t->bpp == 8 || t->bpp == 16 || t->bpp == 24 || t->bpp == 32;
}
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
        MemSet(bmi + 1, 0, (int)size - 4);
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
            int k, m = 1 << t->bpp;
            for (k = 0; k < m; k++)
                t->pal[k] = own && own->bpp == t->bpp ? own->pal[k] : t->bpp == 1 ? (k ? 0xFFFFFF : 0) :
                            t->bpp == 4 ? (DWORD)k * 0x111111 : (((DWORD)k >> 5) * 36 << 16) | ((((DWORD)k >> 2) & 7) * 36 << 8) | ((k & 3) * 85);
            MemCpy(c, t->pal, m * 4);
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
H(CreateDIBitmap)                                           // (hdc, header, init, bits, info, usage)
{
    DWORD* bmi = (DWORD*)P32(a[1]);
    int h = bmi ? (int)bmi[2] : 0;
    DWORD hbm = bmi ? (DWORD)W64("CreateCompatibleBitmap", a[0], bmi[1], h < 0 ? -h : h) : 0;
    if (hbm && (a[2] & 4)) { DWORD b[7] = { a[0], hbm, 0, (DWORD)(h < 0 ? -h : h), a[3], a[4], a[5] }; h32_SetDIBits(b); }
    return hbm;
}
H(GetBitmapBits)
{
    GUI_DIB* d = dib_of(a[0]);
    if (!d) return 0;
    DWORD n = (DWORD)(d->pitch * d->h);
    if (!a[2]) return n;
    if (n > a[1]) n = a[1];
    MemCpy(P32(a[2]), d->bits, (int)n);
    return n;
}
H(SetBitmapBits)
{
    GUI_DIB* d = dib_of(a[0]);
    if (!d) return 0;
    DWORD n = (DWORD)(d->pitch * d->h);
    if (n > a[1]) n = a[1];
    MemCpy(d->bits, P32(a[2]), (int)n);
    return n;
}
H(SetDIBColorTable)
{
    WIN32_BITMAP* b;
    GUI_DIB* d = dib_of_dc(a[0], &b);
    DWORD i;
    for (i = 0; d && i < a[2] && a[1] + i < 256; i++) d->pal[a[1] + i] = ((DWORD*)P32(a[3]))[i] & 0xFFFFFF;
    return d ? i : 0;
}
H(GetDIBColorTable)
{
    WIN32_BITMAP* b;
    GUI_DIB* d = dib_of_dc(a[0], &b);
    DWORD i;
    for (i = 0; d && i < a[2] && a[1] + i < 256; i++) ((DWORD*)P32(a[3]))[i] = d->pal[a[1] + i];
    return d ? i : 0;
}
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
H(GetObjectA)
{
    GUI_DIB* d = dib_of(a[0]);
    WIN32_BITMAP* b = bitmap_of(a[0]);
    DWORD t[21];
    int i, n = 24;
    MemSet(t, 0, sizeof(t));
    if (b)
    {
        t[1] = (DWORD)b->w; t[2] = (DWORD)b->h; t[3] = (DWORD)(d ? d->pitch : b->w * 4);
        t[4] = 1 | ((DWORD)(d ? d->bpp : 32) << 16);
        t[5] = d ? A32(d->bits) : 0;
        if (d && a[1] >= 84) { t[6] = 40; t[7] = t[1]; t[8] = d->topDown ? (DWORD)-b->h : t[2]; t[9] = t[4]; t[11] = t[3] * t[2]; n = 84; }
    }
    else
    {
        for (i = 0; i < MAX_FONT; i++) if (gui()->font[i].h == a[0] && a[0]) { MemCpy(t, gui()->font[i].lf, 60); n = 60; break; }
        if (i == MAX_FONT) { if (a[0] >= HPAL0 && a[0] < HPAL0 + MAX_PAL) { t[0] = (DWORD)gui()->pal[a[0] - HPAL0].count; n = 2; } else n = 16; }
    }
    if (!a[2]) return (QWORD)n;
    if (n > (int)a[1]) n = (int)a[1];
    MemCpy(P32(a[2]), t, n);
    return (QWORD)n;
}
H(CreateFontIndirectA)
{
    int* f = (int*)P32(a[0]);
    WOW64_GUI* g = gui();
    int i;
    DWORD h = (DWORD)W64("CreateFontA", f[0], f[1], f[2], f[3], f[4], 0, 0, 0, 0, 0, 0, 0, 0, (char*)f + 28);
    for (i = 0; i < MAX_FONT; i++) if (!g->font[i].h || g->font[i].h == h) { g->font[i].h = h; MemCpy(g->font[i].lf, f, 60); break; }
    return h;
}
H(CreateFontA)
{
    BYTE lf[60];
    DWORD* f = (DWORD*)lf, p = A32(lf);
    int i;
    MemSet(lf, 0, 60);
    for (i = 0; i < 5; i++) f[i] = a[i];
    for (i = 0; i < 8; i++) lf[20 + i] = (BYTE)a[5 + i];
    if (a[13]) copyn((char*)lf + 28, P32(a[13]), 32);
    return h32_CreateFontIndirectA(&p);
}

// Functions that draw into a[0]
#define DRAW(fn, ...) H(fn) { dib_in(a[0]); QWORD r = W64(#fn, __VA_ARGS__); dib_out(a[0]); return r; }
DRAW(TextOutA, a[0], a[1], a[2], P32(a[3]), a[4])
DRAW(PatBlt, a[0], a[1], a[2], a[3], a[4], a[5])
DRAW(Rectangle, a[0], a[1], a[2], a[3], a[4])
DRAW(Ellipse, a[0], a[1], a[2], a[3], a[4])
DRAW(RoundRect, a[0], a[1], a[2], a[3], a[4], a[5], a[6])
DRAW(LineTo, a[0], a[1], a[2])
DRAW(Polygon, a[0], P32(a[1]), a[2])
DRAW(Polyline, a[0], P32(a[1]), a[2])
DRAW(SetPixel, a[0], a[1], a[2], a[3])
DRAW(FillRect, a[0], P32(a[1]), a[2])
DRAW(FrameRect, a[0], P32(a[1]), a[2])
DRAW(InvertRect, a[0], P32(a[1]))
DRAW(DrawTextA, a[0], P32(a[1]), a[2], P32(a[3]), a[4])
DRAW(DrawEdge, a[0], P32(a[1]), a[2], a[3])
DRAW(DrawFocusRect, a[0], P32(a[1]))
DRAW(StretchDIBits, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], P32(a[9]), P32(a[10]), a[11], a[12])
DRAW(SetDIBitsToDevice, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], P32(a[9]), P32(a[10]), a[11])
H(SetPixelV)  { h32_SetPixel(a); return 1; }
H(BitBlt)     { dib_in(a[0]); if (a[5] != a[0]) dib_in(a[5]); QWORD r = W64("BitBlt", a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8]); dib_out(a[0]); return r; }
H(StretchBlt) { dib_in(a[0]); if (a[5] != a[0]) dib_in(a[5]); QWORD r = W64("StretchBlt", a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10]); dib_out(a[0]); return r; }
H(GetPixel)   { dib_in(a[0]); return W64("GetPixel", a[0], a[1], a[2]); }
H(ExtTextOutA)
{
    WIN32_PROCESS* p = wow_proc();
    DWORD i = a[0] - HDC0;
    if ((a[3] & 2) && a[4] && i < WIN32_MAX_DCS)
    {
        DWORD br = (DWORD)W64("CreateSolidBrush", p->dcs[i].bkColor), f[3] = { a[0], a[4], br };
        h32_FillRect(f);
        W64("DeleteObject", br);
    }
    DWORD b[5] = { a[0], a[1], a[2], a[5], a[6] };
    return a[6] ? h32_TextOutA(b) : 1;
}
static WIN32_DC* dc_of(DWORD h) { DWORD i = h - HDC0; return (i < WIN32_MAX_DCS && wow_proc()->dcs[i].used) ? &wow_proc()->dcs[i] : NULL; }
H(GetTextColor) { WIN32_DC* d = dc_of(a[0]); return d ? d->textColor : 0xFFFFFFFFU; }
H(GetBkColor)   { WIN32_DC* d = dc_of(a[0]); return d ? d->bkColor : 0xFFFFFFFFU; }
H(GetBkMode)    { WIN32_DC* d = dc_of(a[0]); return d ? (DWORD)d->bkMode : 0; }
H(GetCurrentPositionEx) { WIN32_DC* d = dc_of(a[0]); if (!d) return 0; ((int*)P32(a[1]))[0] = d->penX; ((int*)P32(a[1]))[1] = d->penY; return 1; }
H(CreateDCA)    { (void)a; return W64("GetDC", 0); }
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
// The system font: 8 pixels for one byte
H(GetCharWidthA)    { DWORD i; for (i = a[1]; i <= a[2] && i < 65536; i++) ((DWORD*)P32(a[3]))[i - a[1]] = 8; return 1; }
H(GetCharABCWidthsA){ DWORD i; for (i = a[1]; i <= a[2] && i < 65536; i++) { DWORD* o = (DWORD*)P32(a[3]) + (i - a[1]) * 3; o[0] = 0; o[1] = 8; o[2] = 0; } return 1; }
H(GetTextFaceA)     { static const char f[] = "System"; if (!a[2]) return sizeof(f); copyn(P32(a[2]), f, (int)a[1]); return strlen(P32(a[2])); }
H(GetTextExtentPointA) { return W64("GetTextExtentPoint32A", a[0], P32(a[1]), a[2], P32(a[3])); }
H(GetTextExtentExPointA)
{
    DWORD i, *s = (DWORD*)P32(a[6]);
    if (a[4]) *(DWORD*)P32(a[4]) = a[3] / 8 < a[2] ? a[3] / 8 : a[2];
    for (i = 0; a[5] && i < a[2]; i++) ((DWORD*)P32(a[5]))[i] = (i + 1) * 8;
    s[0] = a[2] * 8; s[1] = 16;
    return 1;
}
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
H(EnumDisplaySettingsA)
{
    static const WORD size[][2] = { { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1280, 1024 } };
    static const BYTE depth[] = { 8, 16, 32 };
    BYTE* d = (BYTE*)P32(a[2]);
    DWORD m[5] = { 32, (DWORD)W64("GetSystemMetrics", 0), (DWORD)W64("GetSystemMetrics", 1), 0, 60 };
    if (a[1] < 12) { m[0] = depth[a[1] / 4]; m[1] = size[a[1] % 4][0]; m[2] = size[a[1] % 4][1]; }
    else if (a[1] < 0xFFFFFFFEU) return 0;
    MemCpy(d + 104, m, 20);
    *(DWORD*)(d + 40) = 0x5C0000;
    return 1;
}
// Palettes
H(CreatePalette)
{
    WOW64_GUI* g = gui();
    WORD* lp = (WORD*)P32(a[0]);
    DWORD i;
    for (i = 0; i < MAX_PAL && g->pal[i].used; i++) ;
    if (i == MAX_PAL || !lp) return 0;
    MemSet(&g->pal[i], 0, sizeof(GUI_PAL));
    g->pal[i].used = TRUE;
    g->pal[i].count = lp[1] > 256 ? 256 : lp[1];
    MemCpy(g->pal[i].e, lp + 2, g->pal[i].count * 4);
    return HPAL0 + i;
}
static GUI_PAL* pal_of(DWORD h) { return (h >= HPAL0 && h < HPAL0 + MAX_PAL && gui()->pal[h - HPAL0].used) ? &gui()->pal[h - HPAL0] : NULL; }
H(SelectPalette)
{
    DWORD i = a[0] - HDC0;
    if (i >= WIN32_MAX_DCS) return 0;
    DWORD o = gui()->curPal[i];
    gui()->curPal[i] = a[1];
    return o ? o : 0x500FU;
}
H(GetPaletteEntries)
{
    GUI_PAL* p = pal_of(a[0]);
    if (!p) { if (a[3] && a[2] <= 256) MemSet(P32(a[3]), 0, (int)a[2] * 4); return a[2]; }
    if (!a[3]) return (DWORD)p->count;
    DWORD n = a[1] >= 256 ? 0 : a[1] + a[2] > 256 ? 256 - a[1] : a[2];
    MemCpy(P32(a[3]), p->e[a[1]], (int)n * 4);
    return n;
}
H(SetPaletteEntries)
{
    GUI_PAL* p = pal_of(a[0]);
    if (!p || a[1] >= 256) return 0;
    DWORD n = a[1] + a[2] > 256 ? 256 - a[1] : a[2];
    MemCpy(p->e[a[1]], P32(a[3]), (int)n * 4);
    return n;
}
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
        if (k < 10) MemCpy(o, sys[k], 3);
        else if (k >= 246) MemCpy(o, sys2[k - 246], 3);
        else o[0] = o[1] = o[2] = (BYTE)k;
    }
    return a[2];
}
H(GetNearestPaletteIndex)
{
    GUI_PAL* p = pal_of(a[0]);
    DWORD t[256];
    int i;
    if (!p) return 0;
    for (i = 0; i < p->count; i++) t[i] = p->e[i][0] | ((DWORD)p->e[i][1] << 8) | ((DWORD)p->e[i][2] << 16);
    return (DWORD)nearest(t, p->count, a[1] & 0xFFFFFF);
}
H(second)       { return a[1]; }
H(CreateRgn)    { static volatile int s_n; (void)a; return HRGN0 + ((DWORD)__sync_fetch_and_add(&s_n, 1) & 255); }
H(CreateBrush)  { DWORD* b = (DWORD*)P32(a[0]); return W64("CreateSolidBrush", b[0] == 1 ? 0xFFFFFF : b[1]); }
H(CreateHatchBrush)   { return W64("CreateSolidBrush", a[1]); }
H(CreatePenIndirect)  { DWORD* p = (DWORD*)P32(a[0]); return W64("CreatePen", p[0], p[1], p[3]); }

// ============================================================================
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
