/*
 * filefind.c - finds files by name and by the text in them, with all folders below. The search runs in a thread of
 * its own and only reads.
 */
#include "utf8_euckr.h"
#include "jgapp.h"
#include "jgfield.h"

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define WIN_W  944
#define WIN_H  600
#define LIST_Y 142
#define STAT_H 26
#define HIT_MAX 5000
#define CHUNK  (256 * 1024)

typedef struct { char letter; BYTE isUsb; BYTE pad[2]; char fsName[16], busName[16], devName[24]; QWORD sizeMB; } VOLUME;
DLLIMP int    JG_GetVolumes(VOLUME* out, int max, int rescan);
DLLIMP int    JG_LaunchFile(const char* path, char* err, int cap);
DLLIMP DWORD  GetLastError(void);
DLLIMP void   Sleep(DWORD ms);
DLLIMP HANDLE CreateThread(void* sec, QWORD stack, DWORD (*fn)(void*), void* arg, DWORD flags, DWORD* id);

typedef struct { char* path; QWORD size, time; BYTE dir; } HIT;

static HIT    g_hit[HIT_MAX];
static volatile int g_hits, g_run, g_stop, g_full;
static volatile DWORD g_seen, g_folders, g_missed;
static char   g_now[PATH_CAP];
static int    g_scroll, g_sel = -1, g_focus = 1, g_sub = 1, g_fresh;
static FIELD  g_f[3];                                   /* folder, name, text */
static char   g_status[200] = "이름의 일부, 또는 *.txt 처럼 * 와 ? 를 써서 찾습니다. 내용을 비우면 이름만 봅니다.";
static VOLUME g_vol[16]; static int g_vols;

/* what the thread looks for */
static char  g_root[PATH_CAP], g_name[300], g_text[2][300];
static int   g_textLen[2], g_deep;

static int name_fits(const char* s, const char* p)      /* with * and ?; ? is one character */
{
    const char *star = 0, *back = 0;
    while (*s)
    {
        if (*p == '*') { star = ++p; back = s; }
        else if (*p == '?') { ++p; s += fd_bytes(s); }
        else if (low(*p) == low(*s)) { ++p; ++s; }
        else if (star) { p = star; back += fd_bytes(back); s = back; }
        else return 0;
    }
    while (*p == '*') ++p;
    return !*p;
}

static int name_has(const char* s, const char* part)
{
    for (; ; ++s)
    {
        int i = 0;
        while (part[i] && low(s[i]) == low(part[i])) ++i;
        if (!part[i]) return 1;
        if (!*s) return 0;
    }
}

static int buf_has(const BYTE* b, int n, const char* t, int len)
{
    BYTE a = (BYTE)low(t[0]), c = a >= 'a' && a <= 'z' ? (BYTE)(a - 32) : a;
    for (int i = 0; i + len <= n; ++i)
    {
        int k = 1;
        if (b[i] != a && b[i] != c) continue;
        while (k < len && low((char)b[i + k]) == low(t[k])) ++k;
        if (k == len) return 1;
    }
    return 0;
}

/* The text as UTF-8 or as EUC-KR, small and large letters alike */
static int file_has(const char* path, BYTE* buf)
{
    HANDLE f = CreateFileA(path, GENERIC_READ, 1, 0, OPEN_EXISTING, 0, 0);
    int keep = 0, found = 0;
    if (f == INVALID_HANDLE_VALUE) { ++g_missed; return 0; }
    while (!found && !g_stop)
    {
        DWORD got = 0;
        if (!ReadFile(f, buf + keep, CHUNK, &got, 0)) { ++g_missed; break; }
        if (!got) break;
        int n = keep + (int)got;
        for (int k = 0; k < 2 && !found; ++k) if (g_textLen[k]) found = buf_has(buf, n, g_text[k], g_textLen[k]);
        keep = n > 299 ? 299 : n;
        memmove(buf, buf + n - keep, (QWORD)keep);
    }
    CloseHandle(f);
    return found;
}

static void add_hit(const char* path, const FINDDATA* d, int dir)
{
    int n = (int)strlen(path) + 1;
    if (g_hits >= HIT_MAX) { g_full = 1; g_stop = 1; return; }
    HIT* h = &g_hit[g_hits];
    if (!(h->path = (char*)malloc((QWORD)n))) return;
    memcpy(h->path, path, (QWORD)n);
    h->dir = (BYTE)dir;
    h->size = (QWORD)d->sizeHigh << 32 | d->sizeLow;
    h->time = (QWORD)d->times[5] << 32 | d->times[4];
    ++g_hits;
}

typedef struct FOLDER { struct FOLDER* next; char path[1]; } FOLDER;

static FOLDER* folder_new(const char* path)
{
    QWORD n = strlen(path);
    FOLDER* f = (FOLDER*)malloc(sizeof(FOLDER) + n);
    if (f) { f->next = 0; memcpy(f->path, path, n + 1); }
    return f;
}

static DWORD search(void* arg)
{
    BYTE* buf = (BYTE*)malloc(CHUNK + 300);
    FOLDER *first = folder_new(g_root), *last = first;
    int wild = 0;
    (void)arg;
    for (const char* p = g_name; *p; ++p) wild |= *p == '*' || *p == '?';
    while (first && buf && !g_stop)
    {
        FINDDATA d;
        char path[PATH_CAP + 270];
        FOLDER* f = first;
        str_copy(g_now, f->path, sizeof(g_now));
        ++g_folders;
        snprintf(path, sizeof(path), "%s*", f->path);
        HANDLE h = FindFirstFileA(path, &d);
        if (h != INVALID_HANDLE_VALUE)
        {
            do
            {
                int dir = (d.attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                if (d.name[0] == '.' && (!d.name[1] || (d.name[1] == '.' && !d.name[2]))) continue;
                snprintf(path, sizeof(path), "%s%s", f->path, d.name);
                if (strlen(path) >= PATH_CAP - 2) { ++g_missed; continue; }
                ++g_seen;
                if (!g_name[0] || (wild ? name_fits(d.name, g_name) : name_has(d.name, g_name)))
                    if (!g_textLen[0] || (!dir && file_has(path, buf))) add_hit(path, &d, dir);
                if (dir && g_deep && !(d.attributes & FILE_ATTRIBUTE_REPARSE_POINT))
                {
                    snprintf(path, sizeof(path), "%s%s/", f->path, d.name);
                    FOLDER* n = folder_new(path);
                    if (n) { last->next = n; last = n; } else ++g_missed;
                }
            } while (!g_stop && FindNextFileA(h, &d));
            FindClose(h);
        }
        else if (GetLastError() != 2) ++g_missed;
        first = f->next;
        free(f);
    }
    while (first) { FOLDER* n = first->next; free(first); first = n; }
    if (buf) free(buf);
    g_run = 0;
    return 0;
}

static void begin(void)
{
    if (g_run) { g_stop = 1; return; }
    str_copy(g_root, g_f[0].s, sizeof(g_root) - 1);
    int n = (int)strlen(g_root);
    for (int i = 0; i < n; ++i) if (g_root[i] == '\\') g_root[i] = '/';
    if (n < 2 || g_root[1] != ':') { str_copy(g_status, "찾을 폴더를 C:/ 처럼 적으세요.", sizeof(g_status)); return; }
    if (g_root[n - 1] != '/') { g_root[n] = '/'; g_root[n + 1] = 0; }
    if (!g_f[1].len && !g_f[2].len) { str_copy(g_status, "이름이나 내용을 적으세요.", sizeof(g_status)); return; }
    str_copy(g_name, g_f[1].s, sizeof(g_name));
    str_copy(g_text[0], g_f[2].s, sizeof(g_text[0]));
    g_textLen[0] = (int)strlen(g_text[0]);
    jg_utf8_to_euckr_copy(g_text[0], (unsigned)g_textLen[0], g_text[1], sizeof(g_text[1]));
    g_textLen[1] = (int)strlen(g_text[1]);
    if (g_textLen[1] == g_textLen[0]) g_textLen[1] = 0;
    for (int i = 0; i < g_hits; ++i) free(g_hit[i].path);
    g_hits = 0; g_seen = g_folders = g_missed = 0; g_full = g_stop = 0; g_scroll = 0; g_sel = -1; g_status[0] = 0;
    g_deep = g_sub;
    g_run = g_fresh = 1;
    HANDLE t = CreateThread(0, 512 * 1024, search, 0, 0, 0);
    if (t) CloseHandle(t); else { g_run = 0; str_copy(g_status, "찾기를 시작하지 못했습니다.", sizeof(g_status)); }
}

/* ----------------------------------------------------------------- drawing */
static void size_text(QWORD n, char* s, int cap)
{
    if (n < 10240) snprintf(s, (QWORD)cap, "%u B", (DWORD)n);
    else if (n < 10240 * 1024) snprintf(s, (QWORD)cap, "%u KB", (DWORD)(n >> 10));
    else snprintf(s, (QWORD)cap, "%u MB", (DWORD)(n >> 20));
}

static void time_text(QWORD t, char* s, int cap)
{
    s[0] = 0;
    if (!t) return;
    QWORD sec = t / 10000000 + 9 * 3600, z = sec / 86400 - 134774 + 719468;     /* 1601 to 1970, Korean time */
    DWORD era = (DWORD)(z / 146097), doe = (DWORD)(z % 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    DWORD doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153, m = mp < 10 ? mp + 3 : mp - 9, r = (DWORD)(sec % 86400);
    snprintf(s, (QWORD)cap, "%u-%02u-%02u %02u:%02u", yoe + era * 400 + (m <= 2), m, doy - (153 * mp + 2) / 5 + 1, r / 3600, r / 60 % 60);
}

enum { B_GO = 1, B_SUB, B_OPEN, B_COPY, B_DRIVE = 20 };
static int rows(void) { return (g_h - LIST_Y - 24 - STAT_H) / 22; }

static int buttons(BUTTON* b, char label[16][4])
{
    int n = 0;
    b[n++] = (BUTTON){g_w - 110, 10, 100, 60, B_GO, g_run ? "멈추기" : "찾기"};
    b[n++] = (BUTTON){62, 106, 190, 26, B_SUB, g_sub ? "[v] 아래 폴더까지" : "[ ] 아래 폴더까지"};
    b[n++] = (BUTTON){g_w - 220, 106, 100, 26, B_COPY, "경로 복사"};
    b[n++] = (BUTTON){g_w - 110, 106, 100, 26, B_OPEN, "열기"};
    for (int i = 0; i < g_vols; ++i)
    {
        label[i][0] = g_vol[i].letter; label[i][1] = ':'; label[i][2] = 0;
        b[n++] = (BUTTON){270 + i * 40, 106, 36, 26, B_DRIVE + i, label[i]};
    }
    return n;
}

static void field_place(int i, int* x, int* y, int* w)
{
    int half = (g_w - 110 - 62 - 70) / 2;
    *x = i == 2 ? 62 + half + 60 : 62; *y = i ? 44 : 10; *w = i ? half : g_w - 110 - 72;
}

static void draw(void)
{
    static const char* const name[3] = {"폴더", "이름", "내용"};
    BUTTON b[24];
    char label[16][4], s[200];
    int x, y, w;
    if (!cv_ensure()) return;
    cv_fill(0, 0, g_w, g_h, COL_BG);
    for (int i = 0; i < 3; ++i)
    {
        field_place(i, &x, &y, &w);
        cv_text(x - 44, y + 5, COL_TEXT, name[i]);
        fd_draw(&g_f[i], x, y, w, g_focus == i);
    }
    cv_text_fit(62, 80, g_w - 80, COL_MUTED, g_status);
    int n = buttons(b, label);
    for (int i = 0; i < n; ++i) cv_button(&b[i], b[i].id == B_GO);
    cv_fill(0, LIST_Y, g_w, g_h - LIST_Y - STAT_H, COL_PANEL);
    cv_fill(0, LIST_Y, g_w, 22, COL_BORDER);
    int cPath = 10 + (g_w - 250) * 2 / 5, cSize = g_w - 240, cTime = g_w - 150, hits = g_hits;
    cv_text(10, LIST_Y + 3, COL_TEXT, "이름"); cv_text(cPath, LIST_Y + 3, COL_TEXT, "폴더");
    cv_text(cSize, LIST_Y + 3, COL_TEXT, "크기"); cv_text(cTime, LIST_Y + 3, COL_TEXT, "바뀐 날짜");
    for (int i = 0; i < rows() && g_scroll + i < hits; ++i)
    {
        const HIT* h = &g_hit[g_scroll + i];
        const char* base = base_name(h->path);
        y = LIST_Y + 24 + i * 22;
        if (g_scroll + i == g_sel) cv_fill(0, y - 1, g_w, 22, COL_SELECT);
        cv_text_fit(10, y + 2, cPath - 20, h->dir ? COL_ACCENT : COL_TEXT, base);
        int k = (int)(base - h->path);
        memcpy(s, h->path, (QWORD)(k < 199 ? k : 199)); s[k < 199 ? k : 199] = 0;
        cv_text_fit(cPath, y + 2, cSize - cPath - 10, COL_MUTED, s);
        if (h->dir) str_copy(s, "폴더", sizeof(s)); else size_text(h->size, s, sizeof(s));
        cv_text(cSize, y + 2, COL_TEXT, s);
        time_text(h->time, s, sizeof(s));
        cv_text(cTime, y + 2, COL_MUTED, s);
    }
    if (g_run) snprintf(s, sizeof(s), "%d개 찾음, %u개 확인: ", hits, g_seen);
    else if (g_folders) snprintf(s, sizeof(s), "%d개 찾음%s. 폴더 %u개, 항목 %u개 확인%s", hits, g_full ? " (너무 많아 멈춤)" : g_stop ? " (멈춤)" : "",
                                 g_folders, g_seen, g_missed ? "" : ".");
    else s[0] = 0;
    cv_text(10, g_h - 21, COL_TEXT, s);
    if (g_run) cv_text_fit(20 + text_width(s, (int)strlen(s)), g_h - 21, g_w / 2, COL_MUTED, g_now);
    else if (g_missed) { x = 10 + text_width(s, (int)strlen(s)); snprintf(s, sizeof(s), ", 읽지 못함 %u개.", g_missed); cv_text(x, g_h - 21, COL_DANGER, s); }
}

/* ------------------------------------------------------------------- input */
static void open_sel(void)
{
    char err[120] = "";
    if (g_sel < 0 || g_sel >= g_hits) return;
    if (g_hit[g_sel].dir) { char p[PATH_CAP]; snprintf(p, sizeof(p), "%s/", g_hit[g_sel].path); fd_set(&g_f[0], p); return; }
    if (!JG_LaunchFile(g_hit[g_sel].path, err, sizeof(err))) str_copy(g_status, err[0] ? err : "이 파일을 여는 프로그램이 없습니다.", sizeof(g_status));
}

static void select_row(int i)
{
    if (i < 0) i = 0;
    if (i >= g_hits) i = g_hits - 1;
    g_sel = i;
    if (i < g_scroll) g_scroll = i < 0 ? 0 : i;
    if (i >= g_scroll + rows()) g_scroll = i - rows() + 1;
}

static void click(int mx, int my)
{
    static DWORD lastTime; static int lastRow = -1;
    BUTTON b[24];
    char label[16][4];
    int x, y, w, id = button_hit(b, buttons(b, label), mx, my);
    if (id == B_GO) begin();
    else if (id == B_SUB) g_sub = !g_sub;
    else if (id == B_OPEN) open_sel();
    else if (id == B_COPY) { if (g_sel >= 0 && g_sel < g_hits) { clip_copy(g_hit[g_sel].path); str_copy(g_status, "경로를 복사했습니다.", sizeof(g_status)); } }
    else if (id >= B_DRIVE) { fd_set(&g_f[0], label[id - B_DRIVE]); fd_insert(&g_f[0], "/", 1); }
    if (id) return;
    for (int i = 0; i < 3; ++i)
    {
        field_place(i, &x, &y, &w);
        if (in_box(mx, my, x, y, w, 26)) { fd_commit(&g_f[g_focus]); g_focus = i; fd_click(&g_f[i], x, w, mx); return; }
    }
    int row = my >= LIST_Y + 24 ? g_scroll + (my - LIST_Y - 24) / 22 : -1;
    if (row < 0 || row >= g_hits || my >= LIST_Y + 24 + rows() * 22) return;
    int twice = row == lastRow && GetTickCount() - lastTime < 500;
    g_sel = lastRow = row; lastTime = GetTickCount();
    if (twice) { open_sel(); lastRow = -1; }
}

static LRESULT find_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_PAINT: draw(); cv_present(w); return 0;
        case WM_TIMER:                                  /* once more after the end, however short the work was */
        {
            int run = g_run;
            if (run || g_fresh) redraw();
            if (!run) g_fresh = 0;
            return 0;
        }
        case WM_LBUTTONDOWN: click(LP_X(lp), LP_Y(lp)); redraw(); return 0;
        case WM_MOUSEWHEEL:
            g_scroll -= WP_WHEEL(wp) / 120 * 3;
            if (g_scroll > g_hits - rows()) g_scroll = g_hits - rows();
            if (g_scroll < 0) g_scroll = 0;
            redraw();
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_RETURN) begin();
            else if (wp == VK_TAB) { fd_commit(&g_f[g_focus]); g_focus = (g_focus + 1) % 3; }
            else if (wp == VK_ESCAPE) g_stop = 1;
            else if (wp == VK_UP) select_row(g_sel - 1);
            else if (wp == VK_DOWN) select_row(g_sel + 1);
            else if (wp == VK_JGPGUP) select_row(g_sel - rows());
            else if (wp == VK_JGPGDN) select_row(g_sel + rows());
            else fd_key(&g_f[g_focus], (int)wp);
            redraw();
            return 0;
        case WM_CHAR: if (!key_down(VK_CONTROL)) { fd_char(&g_f[g_focus], (int)wp); redraw(); } return 0;
        case WM_DESTROY:
            g_stop = 1;
            for (int i = 0; i < 100 && g_run; ++i) Sleep(20);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcA(w, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    char arg[PATH_CAP];
    for (int i = 0; i < 3; ++i) fd_commit(&g_f[i]);
    fd_set(&g_f[0], arg_path(arg, sizeof(arg)) ? arg : "C:/");
    g_vols = JG_GetVolumes(g_vol, COUNT(g_vol), 0);
    app_run(find_proc, "JGFileFind", "File Finder", WIN_W, WIN_H);
    app_resizable();
    SetTimer(g_win, 1, 200, 0);
    app_loop();
}
