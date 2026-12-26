/*
 * netshare.c - shared folders of Windows computers, NAS boxes and Linux (SMB) as drives. The protocol is in the
 * kernel (FS/smb.c); this is only the window.
 */
#include "utf8_euckr.h"
#include "jgapp.h"
#include "jgfield.h"

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define WIN_W   720
#define WIN_H   560
#define LIST_Y  150
#define LIST_H  186
#define DRV_Y   396
#define ROW_H   22
#define F_X     92

DLLIMP HANDLE CreateThread(void* sec, QWORD stack, DWORD (*fn)(void*), void* arg, DWORD flags, DWORD* id);
DLLIMP HANDLE ShellExecuteA(HWND w, const char* op, const char* file, const char* args, const char* dir, int show);
DLLIMP void   Sleep(DWORD ms);
DLLIMP int    JG_SmbConnect(const char* server, const char* share, const char* user, const char* password, int remember);
DLLIMP int    JG_SmbDisconnect(int letter);
DLLIMP int    JG_SmbShares(const char* server, const char* user, const char* password, char* out, int cap);
DLLIMP void   JG_SmbDrives(char* out, int cap);
DLLIMP void   JG_SmbError(char* out, int cap);

enum { F_SERVER, F_USER, F_PASS, F_SHARE, FIELDS };
enum { B_FIND = 1, B_CONNECT, B_KEEP, B_OPEN = 20, B_CUT = 40 };

typedef struct { char* v[5]; } LINE;                    /* the columns of one line */

static FIELD g_f[FIELDS];
static int   g_focus, g_keep, g_scroll, g_bad;
static char  g_status[200] = "주소를 적고 [공유 찾기]를 누르세요. 예: 192.168.0.10";
static char  g_shareText[16384], g_driveText[2400];
static LINE  g_share[256], g_drive[8];
static int   g_shares, g_drives;
static volatile int g_run, g_result, g_done;            /* what the other thread does: a button */
static char  g_answer[16384];

static int split(char* s, LINE* line, int max)
{
    int n = 0;
    while (*s && n < max)
    {
        int k = 0;
        line[n].v[0] = s;
        for (; *s && *s != '\n'; ++s) if (*s == '\t' && k < 4) { *s = 0; line[n].v[++k] = s + 1; }
        if (*s) *s++ = 0;
        while (k < 4) line[n].v[++k] = "";
        ++n;
    }
    return n;
}

static void say(const char* s, int bad) { str_copy(g_status, s, sizeof(g_status)); g_bad = bad; }

static void load_drives(void)
{
    JG_SmbDrives(g_driveText, sizeof(g_driveText));
    g_drives = split(g_driveText, g_drive, COUNT(g_drive));
}

/* A server that is off can take some seconds, so the window goes on meanwhile */
static DWORD worker(void* arg)
{
    (void)arg;
    if (g_run == B_FIND) g_result = JG_SmbShares(g_f[F_SERVER].s, g_f[F_USER].s, g_f[F_PASS].s, g_answer, sizeof(g_answer));
    else if (g_run == B_CONNECT) g_result = JG_SmbConnect(g_f[F_SERVER].s, g_f[F_SHARE].s, g_f[F_USER].s, g_f[F_PASS].s, g_keep);
    else g_result = JG_SmbDisconnect(g_run);
    g_done = 1;
    return 0;
}

static void start(int what)
{
    if (g_run) return;
    for (int i = 0; i < FIELDS; ++i) fd_commit(&g_f[i]);
    if (what <= B_CONNECT && !g_f[F_SERVER].len) { say("서버 주소를 적으세요.", 1); g_focus = F_SERVER; return; }
    if (what == B_CONNECT && !g_f[F_SHARE].len) { say("목록에서 공유 폴더를 고르거나 이름을 적으세요.", 1); g_focus = F_SHARE; return; }
    say(what == B_FIND ? "공유 폴더를 찾는 중..." : what == B_CONNECT ? "연결하는 중..." : "연결을 끊는 중...", 0);
    g_done = 0;
    g_run = what;
    HANDLE t = CreateThread(0, 256 * 1024, worker, 0, 0, 0);
    if (t) CloseHandle(t); else { g_run = 0; say("시작하지 못했습니다.", 1); }
}

static void finish(void)
{
    char s[200];
    int what = g_run;
    g_run = 0; g_done = 0;
    load_drives();
    if (what == B_FIND)
    {
        if (g_result >= 0) str_copy(g_shareText, g_answer, sizeof(g_shareText)); else g_shareText[0] = 0;
        g_shares = split(g_shareText, g_share, COUNT(g_share));
        g_scroll = 0;
        if (g_result > 0) { snprintf(s, sizeof(s), "공유 폴더 %d개를 찾았습니다. 하나를 고르고 [연결]을 누르세요.", g_shares); say(s, 0); }
        else if (!g_result) say("이 계정에 보이는 공유 폴더가 없습니다. 이름을 알면 직접 적으세요.", 1);
    }
    else if (what == B_CONNECT && g_result)
    {
        snprintf(s, sizeof(s), "%c: 드라이브로 연결했습니다. 파일 탐색기와 다른 앱에서 그대로 쓸 수 있습니다.", g_result);
        say(s, 0);
        fd_set(&g_f[F_PASS], g_f[F_PASS].s);
    }
    else if (g_result) say("연결을 끊었습니다.", 0);
    if ((what == B_FIND && g_result < 0) || (what != B_FIND && !g_result)) { JG_SmbError(s, sizeof(s)); say(s, 1); }
}

static void open_drive(char letter)
{
    char exe[PATH_CAP], arg[8];
    app_dir(exe, sizeof(exe));                          /* X:/WinApps/netshare/ */
    int n = (int)strlen(exe);
    for (--n; n > 0 && exe[n - 1] != '/'; --n) {}
    str_copy(exe + n, "explorer/explorer.exe", sizeof(exe) - n);
    snprintf(arg, sizeof(arg), "%c:/", letter);
    if (!file_exists(exe) || (long long)ShellExecuteA(g_win, "open", exe, arg, 0, 1) <= 32) say("파일 탐색기를 열지 못했습니다.", 1);
}

/* ----------------------------------------------------------------- drawing */
static int rows(void) { return LIST_H / ROW_H; }
static int field_x(int i) { return i == F_PASS ? g_w / 2 + 60 : F_X; }
static int field_y(int i) { return i == F_SERVER ? 12 : i == F_SHARE ? LIST_Y + LIST_H + 10 : 46; }
static int field_w(int i) { return i == F_SERVER || i == F_SHARE ? g_w - F_X - 130 : i == F_USER ? g_w / 2 - F_X - 12 : g_w / 2 - 72; }

static int buttons(BUTTON* b)
{
    int n = 0;
    b[n++] = (BUTTON){g_w - 122, 12, 110, 26, B_FIND, "공유 찾기"};
    b[n++] = (BUTTON){g_w - 122, field_y(F_SHARE), 110, 26, B_CONNECT, "연결"};
    b[n++] = (BUTTON){F_X, 80, 22, 22, B_KEEP, ""};
    for (int i = 0; i < g_drives; ++i)
    {
        b[n++] = (BUTTON){g_w - 172, DRV_Y + 24 + i * 24, 76, 22, B_OPEN + i, "열기"};
        b[n++] = (BUTTON){g_w - 90, DRV_Y + 24 + i * 24, 78, 22, B_CUT + i, "끊기"};
    }
    return n;
}

static void draw(void)
{
    static const char* const name[FIELDS] = {"서버 주소", "사용자", "암호", "공유 이름"};
    BUTTON b[24];
    char s[300];
    if (!cv_ensure()) return;
    cv_fill(0, 0, g_w, g_h, COL_BG);
    for (int i = 0; i < FIELDS; ++i)
    {
        cv_text(i == F_PASS ? field_x(i) - 40 : 12, field_y(i) + 5, COL_TEXT, name[i]);
        fd_draw(&g_f[i], field_x(i), field_y(i), field_w(i), g_focus == i);
    }
    int n = buttons(b);
    for (int i = 0; i < n; ++i) if (b[i].id != B_KEEP) cv_button(&b[i], !g_run && b[i].id == (g_f[F_SHARE].len ? B_CONNECT : B_FIND));
    cv_box(F_X, 80, 20, 20, g_keep ? COL_ACCENT : COL_PANEL, g_keep ? COL_ACCENT : COL_BORDER);
    if (g_keep) { cv_line(F_X + 4, 90, F_X + 8, 94, 2, COL_WHITE); cv_line(F_X + 8, 94, F_X + 15, 85, 2, COL_WHITE); }
    cv_text(F_X + 28, 82, COL_TEXT, "켤 때마다 다시 연결 (변환한 암호가 USB의 smb.cfg에 저장됩니다)");
    cv_text_fit(12, 118, g_w - 24, g_bad ? COL_DANGER : g_run ? COL_ACCENT : COL_MUTED, g_status);

    cv_box(12, LIST_Y, g_w - 24, LIST_H, COL_PANEL, COL_BORDER);
    if (!g_shares) cv_text(24, LIST_Y + 10, COL_MUTED, "찾은 공유 폴더가 여기에 나옵니다.");
    for (int i = 0; i < rows() && g_scroll + i < g_shares; ++i)
    {
        LINE* l = &g_share[g_scroll + i];
        int y = LIST_Y + 4 + i * ROW_H;
        if (strlen(l->v[0]) == (QWORD)g_f[F_SHARE].len && !memcmp(l->v[0], g_f[F_SHARE].s, g_f[F_SHARE].len)) cv_fill(14, y, g_w - 28, ROW_H, COL_SELECT);
        cv_text_fit(24, y + 3, 250, COL_TEXT, l->v[0]);
        cv_text_fit(290, y + 3, g_w - 314, COL_MUTED, l->v[1]);
    }

    cv_fill(0, DRV_Y - 10, g_w, 1, COL_BORDER);
    cv_text(12, DRV_Y, COL_TEXT, "연결된 공유 폴더");
    if (!g_drives) cv_text(24, DRV_Y + 28, COL_MUTED, "없음");
    for (int i = 0; i < g_drives; ++i)
    {
        LINE* l = &g_drive[i];
        snprintf(s, sizeof(s), "%s:  \\\\%s\\%s   %s%s", l->v[0], l->v[1], l->v[2], l->v[3][0] ? l->v[3] : "손님", l->v[4][0] == '1' ? "   (자동 연결)" : "");
        cv_text_fit(24, DRV_Y + 27 + i * 24, g_w - 210, COL_TEXT, s);
    }
}

/* ------------------------------------------------------------------- input */
static void focus(int i) { fd_commit(&g_f[g_focus]); g_focus = i; }

static void click(int mx, int my)
{
    BUTTON b[24];
    int id = button_hit(b, buttons(b), mx, my);
    if (g_run) return;
    if (id == B_FIND || id == B_CONNECT) start(id);
    else if (id == B_KEEP) g_keep = !g_keep;
    else if (id >= B_CUT) start(g_drive[id - B_CUT].v[0][0]);
    else if (id >= B_OPEN) open_drive(g_drive[id - B_OPEN].v[0][0]);
    if (id) return;
    for (int i = 0; i < FIELDS; ++i)
        if (in_box(mx, my, field_x(i), field_y(i), field_w(i), 26)) { focus(i); fd_click(&g_f[i], field_x(i), field_w(i), mx); return; }
    int row = in_box(mx, my, 12, LIST_Y + 4, g_w - 24, rows() * ROW_H) ? (my - LIST_Y - 4) / ROW_H + g_scroll : -1;
    if (row >= 0 && row < g_shares) { focus(F_SHARE); fd_set(&g_f[F_SHARE], g_share[row].v[0]); }
}

static LRESULT share_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_PAINT: draw(); cv_present(w); return 0;
        case WM_TIMER: if (g_done) { finish(); redraw(); } return 0;
        case WM_LBUTTONDOWN: click(LP_X(lp), LP_Y(lp)); redraw(); return 0;
        case WM_MOUSEWHEEL:
            g_scroll -= WP_WHEEL(wp) / 120 * 3;
            if (g_scroll > g_shares - rows()) g_scroll = g_shares - rows();
            if (g_scroll < 0) g_scroll = 0;
            redraw();
            return 0;
        case WM_KEYDOWN:
            if (g_run) return 0;
            if (wp == VK_TAB) { int n = (g_focus + (key_down(VK_SHIFT) ? FIELDS - 1 : 1)) % FIELDS; focus(n); }
            else if (wp == VK_RETURN) start(g_focus == F_SHARE ? B_CONNECT : B_FIND);
            else fd_key(&g_f[g_focus], (int)wp);
            redraw();
            return 0;
        case WM_CHAR:
            if (!g_run && !key_down(VK_CONTROL) && wp >= 32) { fd_char(&g_f[g_focus], (int)wp); redraw(); }
            return 0;
        case WM_DESTROY:
            while (g_run && !g_done) Sleep(20);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcA(w, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    for (int i = 0; i < FIELDS; ++i) fd_commit(&g_f[i]);
    g_f[F_PASS].hide = g_f[F_PASS].ascii = 1;
    g_f[F_SERVER].ascii = 1;
    load_drives();
    app_run(share_proc, "JGNetShare", "Shared Folders", WIN_W, WIN_H);
    app_resizable();
    SetTimer(g_win, 1, 100, 0);
    app_loop();
}
