/*
 * backup.c - copies what is new or changed in a folder to another folder, for example on a USB drive, and reads
 * every copy again to compare it. Nothing is ever deleted, and a file that is newer in the backup is left alone.
 */
#include "utf8_euckr.h"
#include "jgapp.h"
#include "jgfield.h"

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define WIN_W   860
#define WIN_H   600
#define LIST_Y  182
#define ROW_H   20
#define LOG_MAX 4000
#define BLOCK   (1024 * 1024)

typedef struct { char letter; BYTE isUsb; BYTE pad[2]; char fsName[16], busName[16], devName[24]; QWORD sizeMB; } VOLUME;
DLLIMP int    JG_GetVolumes(VOLUME* out, int max, int rescan);
DLLIMP int    CopyFileA(const char* from, const char* to, int failIfExists);
DLLIMP int    CreateDirectoryA(const char* path, void* sec);
DLLIMP DWORD  GetFileAttributesA(const char* path);
DLLIMP DWORD  GetLastError(void);
DLLIMP void   Sleep(DWORD ms);
DLLIMP HANDLE CreateThread(void* sec, QWORD stack, DWORD (*fn)(void*), void* arg, DWORD flags, DWORD* id);

typedef struct { char* text; DWORD col; } LOGLINE;
typedef struct { char* name; QWORD size, time; } ITEM;
typedef struct { ITEM* v; int n, cap; } LIST;

static FIELD   g_f[2];                                  /* from, to */
static int     g_focus, g_exact, g_force, g_showLog, g_scroll, g_fresh;
static VOLUME  g_vol[16]; static int g_vols;
static LOGLINE g_log[LOG_MAX];
static volatile int g_logs, g_run, g_stop, g_dry;
static volatile DWORD g_files, g_same, g_copied, g_newer, g_failed;
static volatile QWORD g_bytes;
static char    g_now[PATH_CAP], g_status[240];
static char    g_from[PATH_CAP], g_to[PATH_CAP];
static BYTE   *g_a, *g_b;
static LIST    g_dirs;                                  /* the folders shown for choosing */
static char    g_dirsOf[PATH_CAP];

/* ------------------------------------------------------------------ copying */
static void log_add(DWORD col, const char* what, const char* path)
{
    char s[PATH_CAP + 100];
    if (g_logs >= LOG_MAX) return;
    snprintf(s, sizeof(s), "%s  %s", what, path);
    QWORD n = strlen(s) + 1;
    char* p = (char*)malloc(n);
    if (!p) return;
    memcpy(p, s, n);
    g_log[g_logs].text = p; g_log[g_logs].col = col;
    ++g_logs;
}

static void list_free(LIST* l) { for (int i = 0; i < l->n; ++i) free(l->v[i].name); if (l->v) free(l->v); memset(l, 0, sizeof(*l)); }

static int list_add(LIST* l, const FINDDATA* d)
{
    if (l->n == l->cap)
    {
        int cap = l->cap ? l->cap * 2 : 64;
        ITEM* v = (ITEM*)malloc((QWORD)cap * sizeof(ITEM));
        if (!v) return 0;
        if (l->v) { memcpy(v, l->v, (QWORD)l->n * sizeof(ITEM)); free(l->v); }
        l->v = v; l->cap = cap;
    }
    QWORD n = strlen(d->name) + 1;
    ITEM* it = &l->v[l->n];
    if (!(it->name = (char*)malloc(n))) return 0;
    memcpy(it->name, d->name, n);
    it->size = (QWORD)d->sizeHigh << 32 | d->sizeLow;
    it->time = (QWORD)d->times[5] << 32 | d->times[4];
    ++l->n;
    return 1;
}

/* What is in `path` (with / at the end). 0: it cannot be read, or not enough memory */
static int read_dir(const char* path, LIST* files, LIST* dirs)
{
    FINDDATA d;
    char p[PATH_CAP + 4];
    int ok = 1;
    snprintf(p, sizeof(p), "%s*", path);
    HANDLE h = FindFirstFileA(p, &d);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == 2;     /* empty */
    do
    {
        int dir = (d.attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (d.name[0] == '.' && (!d.name[1] || (d.name[1] == '.' && !d.name[2]))) continue;
        if (dir && (d.attributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        if (dir ? dirs != 0 : files != 0) ok = list_add(dir ? dirs : files, &d);
    } while (ok && FindNextFileA(h, &d));
    FindClose(h);
    return ok;
}

static int same_name(const char* a, const char* b) { while (*a && low(*a) == low(*b)) { ++a; ++b; } return !*a && !*b; }

/* The search goes on from the last hit: both folders are mostly in the same order */
static ITEM* list_find(LIST* l, const char* name, int* from)
{
    for (int k = 0; k < l->n; ++k)
    {
        int i = (*from + k) % l->n;
        if (same_name(l->v[i].name, name)) { *from = i + 1; return &l->v[i]; }
    }
    return 0;
}

/* 1 the same, 0 different, -1 one of them cannot be read */
static int same_content(const char* a, const char* b, QWORD size)
{
    HANDLE fa = CreateFileA(a, GENERIC_READ, 1, 0, OPEN_EXISTING, 0, 0);
    HANDLE fb = CreateFileA(b, GENERIC_READ, 1, 0, OPEN_EXISTING, 0, 0);
    int r = fa == INVALID_HANDLE_VALUE || fb == INVALID_HANDLE_VALUE ? -1 : 1;
    QWORD done = 0;
    while (r == 1 && done < size && !g_stop)
    {
        DWORD n = size - done < BLOCK ? (DWORD)(size - done) : BLOCK, x = 0, y = 0;
        if (!ReadFile(fa, g_a, n, &x, 0) || !ReadFile(fb, g_b, n, &y, 0) || x != n || y != n) r = -1;
        else if (memcmp(g_a, g_b, n)) r = 0;
        done += n;
    }
    if (fa != INVALID_HANDLE_VALUE) CloseHandle(fa);
    if (fb != INVALID_HANDLE_VALUE) CloseHandle(fb);
    return r;
}

static void one_file(const char* from, const char* to, const ITEM* s, const ITEM* d)
{
    const QWORD slack = 20000000;                       /* FAT counts in steps of two seconds */
    const char* what = "새 파일";
    ++g_files;
    str_copy(g_now, from, sizeof(g_now));
    if (d)
    {
        int newer = !s->time || !d->time || s->time > d->time + slack;
        if (d->size == s->size && !newer && !g_exact) { ++g_same; return; }
        if (d->size == s->size)
        {
            /* the same time or unknown: look inside. Only a new date: that is enough to copy, but it is often the same */
            int r = same_content(from, to, s->size);
            if (g_stop) return;
            if (r == 1) { ++g_same; return; }
        }
        if (!newer && !g_force) { ++g_newer; log_add(COL_DANGER, "백업이 더 새 파일이라 그대로 둠", to); return; }
        what = "바뀜";
    }
    if (!g_dry)
    {
        if (!CopyFileA(from, to, 0)) { ++g_failed; log_add(COL_DANGER, "복사 실패", from); return; }
        int r = same_content(from, to, s->size);
        if (g_stop) { log_add(COL_MUTED, "멈춤: 복사는 했지만 확인하지 않음", to); return; }
        if (r != 1) { ++g_failed; log_add(COL_DANGER, "복사했지만 내용이 다름", to); return; }
    }
    ++g_copied; g_bytes += s->size;
    log_add(COL_TEXT, what, from);
}

static void one_dir(const char* from, const char* to, int depth, int toThere)
{
    LIST files = {0}, dirs = {0}, there = {0}, thereDirs = {0};
    char *a = (char*)malloc(PATH_CAP * 2), *b = a + PATH_CAP;
    int at = 0;
    if (!a || depth > 40 || !read_dir(from, &files, &dirs) || (toThere && !read_dir(to, &there, &thereDirs)))
    { ++g_failed; log_add(COL_DANGER, "폴더를 읽지 못함", from); goto out; }
    if (!g_dry && !toThere && !CreateDirectoryA(to, 0) && GetFileAttributesA(to) == 0xFFFFFFFFU)
    { ++g_failed; log_add(COL_DANGER, "폴더를 만들지 못함", to); goto out; }
    for (int i = 0; i < files.n && !g_stop; ++i)
    {
        if (strlen(from) + strlen(files.v[i].name) >= PATH_CAP || strlen(to) + strlen(files.v[i].name) >= PATH_CAP)
        { ++g_failed; log_add(COL_DANGER, "경로가 너무 김", files.v[i].name); continue; }
        snprintf(a, PATH_CAP, "%s%s", from, files.v[i].name);
        snprintf(b, PATH_CAP, "%s%s", to, files.v[i].name);
        one_file(a, b, &files.v[i], list_find(&there, files.v[i].name, &at));
    }
    at = 0;
    for (int i = 0; i < dirs.n && !g_stop; ++i)
    {
        if (strlen(from) + strlen(dirs.v[i].name) + 1 >= PATH_CAP || strlen(to) + strlen(dirs.v[i].name) + 1 >= PATH_CAP)
        { ++g_failed; log_add(COL_DANGER, "경로가 너무 김", dirs.v[i].name); continue; }
        snprintf(a, PATH_CAP, "%s%s/", from, dirs.v[i].name);
        snprintf(b, PATH_CAP, "%s%s/", to, dirs.v[i].name);
        one_dir(a, b, depth + 1, toThere && list_find(&thereDirs, dirs.v[i].name, &at) != 0);
    }
out:
    if (a) free(a);
    list_free(&files); list_free(&dirs); list_free(&there); list_free(&thereDirs);
}

static int is_dir(const char* path)                     /* path with / at the end */
{
    char p[PATH_CAP];
    str_copy(p, path, sizeof(p));
    int n = (int)strlen(p);
    if (n <= 3) { VOLUME v[16]; int k = JG_GetVolumes(v, COUNT(v), 0); while (k--) if (low(v[k].letter) == low(p[0])) return 1; return 0; }
    p[n - 1] = 0;
    DWORD a = GetFileAttributesA(p);
    return a != 0xFFFFFFFFU && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static DWORD worker(void* arg)
{
    char p[PATH_CAP];
    int there = is_dir(g_to), ok = 1;
    (void)arg;
    g_a = (BYTE*)malloc(BLOCK); g_b = (BYTE*)malloc(BLOCK);
    if (!there && !g_dry)                               /* the folders above the new one */
        for (int i = 3; g_to[i]; ++i)
            if (g_to[i] == '/') { memcpy(p, g_to, (QWORD)i + 1); p[i + 1] = 0; if (!is_dir(p)) { p[i] = 0; ok = CreateDirectoryA(p, 0); } }
    if (!ok) { ++g_failed; log_add(COL_DANGER, "백업 폴더를 만들지 못함", g_to); }
    else if (g_a && g_b) one_dir(g_from, g_to, 0, g_dry ? there : 1);
    else { ++g_failed; log_add(COL_DANGER, "메모리가 부족함", g_from); }
    if (g_a) free(g_a);
    if (g_b) free(g_b);
    g_a = g_b = 0;
    if (!g_logs) log_add(COL_MUTED, "복사할 것이 없습니다.", "");
    g_run = 0;
    return 0;
}

/* ---------------------------------------------------------------- settings */
static void cfg_path(char* p) { app_dir(p, PATH_CAP); int n = (int)strlen(p); str_copy(p + n, "backup.cfg", PATH_CAP - n); }

static void cfg_save(void)
{
    char p[PATH_CAP], s[FIELD_CAP * 2 + 16];
    cfg_path(p);
    snprintf(s, sizeof(s), "%s\n%s\n%d%d\n", g_f[0].s, g_f[1].s, g_exact, g_force);
    file_save(p, s, (int)strlen(s));
}

static void cfg_load(void)
{
    char p[PATH_CAP]; DWORD n = 0, line = 0;
    cfg_path(p);
    char* s = (char*)file_load(p, 8192, &n);
    for (DWORD i = 0, from = 0; s && i < n; ++i)
        if (s[i] == '\n')
        {
            s[i] = 0;
            if (line < 2) fd_set(&g_f[line], s + from);
            else if (line == 2 && s[from]) { g_exact = s[from] == '1'; g_force = s[from + 1] == '1'; }
            ++line; from = i + 1;
        }
    if (s) free(s);
}

/* The folder in the field as C:/a/b/ */
static int clean_path(const FIELD* f, char* out)
{
    str_copy(out, f->s, PATH_CAP - 1);
    int n = (int)strlen(out);
    for (int i = 0; i < n; ++i) if (out[i] == '\\') out[i] = '/';
    if (f->len >= PATH_CAP - 2 || n < 2 || out[1] != ':' || (n > 2 && out[2] != '/')) return 0;
    if (out[n - 1] != '/') { out[n] = '/'; out[n + 1] = 0; }
    return 1;
}

static int starts_with(const char* s, const char* with) { while (*with && low(*s) == low(*with)) { ++s; ++with; } return !*with; }

static void begin(int dry)
{
    g_status[0] = 0;
    if (!clean_path(&g_f[0], g_from) || !clean_path(&g_f[1], g_to)) { str_copy(g_status, "두 폴더를 C:/내문서 처럼 적거나 아래 목록에서 고르세요.", sizeof(g_status)); return; }
    if (!is_dir(g_from)) { str_copy(g_status, "원본 폴더가 없습니다.", sizeof(g_status)); return; }
    char drive[4] = {g_to[0], ':', '/', 0};
    if (!is_dir(drive)) { str_copy(g_status, "백업할 드라이브가 없습니다.", sizeof(g_status)); return; }
    if (starts_with(g_from, g_to) || starts_with(g_to, g_from)) { str_copy(g_status, "한 폴더가 다른 폴더 안에 있으면 백업할 수 없습니다.", sizeof(g_status)); return; }
    for (int i = 0; i < g_logs; ++i) free(g_log[i].text);
    g_logs = 0; g_files = g_same = g_copied = g_newer = g_failed = 0; g_bytes = 0; g_stop = 0; g_scroll = 0; g_showLog = 1;
    g_dry = dry; g_run = g_fresh = 1;
    if (!dry) cfg_save();
    HANDLE t = CreateThread(0, 1024 * 1024, worker, 0, 0, 0);
    if (t) CloseHandle(t); else { g_run = 0; str_copy(g_status, "시작하지 못했습니다.", sizeof(g_status)); }
}

/* ----------------------------------------------------------------- drawing */
enum { B_DRY = 1, B_GO, B_EXACT, B_FORCE, B_VIEW, B_DRIVE = 20 };
static int rows(void) { return (g_h - LIST_Y - 26 - 30) / ROW_H; }

static int buttons(BUTTON* b, char label[16][4])
{
    int n = 0;
    b[n++] = (BUTTON){g_w - 250, 78, 110, 28, B_DRY, "비교만 하기"};
    b[n++] = (BUTTON){g_w - 130, 78, 120, 28, B_GO, g_run ? "멈추기" : "백업 시작"};
    b[n++] = (BUTTON){72, 112, 250, 26, B_EXACT, g_exact ? "[v] 같은 크기도 내용까지 비교" : "[ ] 같은 크기도 내용까지 비교"};
    b[n++] = (BUTTON){330, 112, 270, 26, B_FORCE, g_force ? "[v] 백업이 더 새 파일도 덮어쓰기" : "[ ] 백업이 더 새 파일도 덮어쓰기"};
    b[n++] = (BUTTON){g_w - 130, 112, 120, 26, B_VIEW, g_showLog ? "폴더 고르기" : "결과 보기"};
    for (int i = 0; i < g_vols && i < 8; ++i)
    {
        label[i][0] = g_vol[i].letter; label[i][1] = ':'; label[i][2] = 0;
        b[n++] = (BUTTON){72 + i * 40, 78, 36, 28, B_DRIVE + i, label[i]};
    }
    return n;
}

static void dirs_update(void)
{
    char p[PATH_CAP];
    if (!clean_path(&g_f[g_focus], p)) p[0] = 0;
    if (!memcmp(p, g_dirsOf, strlen(p) + 1)) return;
    str_copy(g_dirsOf, p, sizeof(g_dirsOf));
    list_free(&g_dirs);
    g_scroll = 0;
    if (!p[0] || !is_dir(p)) return;
    read_dir(p, 0, &g_dirs);
    for (int i = 1; i < g_dirs.n; ++i)
        for (int k = i; k > 0; --k)
        {
            const char *a = g_dirs.v[k - 1].name, *b = g_dirs.v[k].name;
            while (*a && low(*a) == low(*b)) { ++a; ++b; }
            if ((BYTE)low(*a) <= (BYTE)low(*b)) break;
            ITEM t = g_dirs.v[k]; g_dirs.v[k] = g_dirs.v[k - 1]; g_dirs.v[k - 1] = t;
        }
}

static void draw(void)
{
    BUTTON b[16];
    char label[16][4], s[300];
    if (!cv_ensure()) return;
    cv_fill(0, 0, g_w, g_h, COL_BG);
    for (int i = 0; i < 2; ++i)
    {
        cv_text(12, 15 + i * 34, COL_TEXT, i ? "백업" : "원본");
        fd_draw(&g_f[i], 72, 10 + i * 34, g_w - 82, g_focus == i);
    }
    int n = buttons(b, label);
    for (int i = 0; i < n; ++i) cv_button(&b[i], b[i].id == B_GO);
    if (g_status[0]) cv_text_fit(12, 148, g_w - 24, COL_DANGER, g_status);
    else if (g_run) { cv_text(12, 148, COL_ACCENT, g_dry ? "비교 중:" : "백업 중:"); cv_text_fit(90, 148, g_w - 100, COL_MUTED, g_now); }
    else cv_text_fit(12, 148, g_w - 24, COL_MUTED, g_files ? (g_stop ? "멈췄습니다." : g_dry ? "비교를 마쳤습니다. 아직 아무것도 복사하지 않았습니다." :
                     g_failed ? "끝났지만 실패한 파일이 있습니다. 목록을 확인하세요." : "백업을 마쳤습니다. 복사한 파일은 모두 다시 읽어 원본과 같은 것을 확인했습니다.") :
                     "새 파일과 바뀐 파일만 복사합니다. 백업 폴더의 파일은 지우지 않습니다.");
    cv_fill(0, LIST_Y - 6, g_w, g_h - LIST_Y + 6, COL_PANEL);
    cv_fill(0, LIST_Y - 6, g_w, 1, COL_BORDER);
    if (g_showLog)
    {
        int most = g_logs - rows();
        if (g_scroll > most) g_scroll = most;
        if (g_scroll < 0) g_scroll = 0;
        for (int i = 0; i < rows() && g_scroll + i < g_logs; ++i) cv_text_fit(12, LIST_Y + i * ROW_H, g_w - 24, g_log[g_scroll + i].col, g_log[g_scroll + i].text);
    }
    else
    {
        dirs_update();
        cv_text(12, LIST_Y, COL_ACCENT, "[..] 위로 가기");
        cv_text(150, LIST_Y, COL_MUTED, g_focus ? "백업 폴더 고르기: 누르면 그 폴더로 들어갑니다." : "원본 폴더 고르기: 누르면 그 폴더로 들어갑니다.");
        for (int i = 0; i + 1 < rows() && g_scroll + i < g_dirs.n; ++i) cv_text_fit(28, LIST_Y + (i + 1) * ROW_H, g_w - 40, COL_TEXT, g_dirs.v[g_scroll + i].name);
        if (!g_dirs.n) cv_text(28, LIST_Y + ROW_H, COL_MUTED, g_dirsOf[0] ? "(아래 폴더 없음)" : "드라이브를 고르세요.");
    }
    cv_fill(0, g_h - 30, g_w, 30, COL_BG);
    if (g_files || g_run)
    {
        snprintf(s, sizeof(s), "파일 %u개: %s %u개 (%u MB), 같음 %u개, 백업이 더 새 파일 %u개, 실패 %u개", g_files, g_dry ? "복사할 것" : "복사", g_copied,
                 (DWORD)((g_bytes + 524288) >> 20), g_same, g_newer, g_failed);
        cv_text_fit(12, g_h - 23, g_w - 24, g_failed ? COL_DANGER : COL_TEXT, s);
    }
}

/* ------------------------------------------------------------------- input */
static void click(int mx, int my)
{
    BUTTON b[16];
    char label[16][4], p[PATH_CAP];
    int id = button_hit(b, buttons(b, label), mx, my);
    if (id == B_GO && g_run) { g_stop = 1; return; }
    if (id == B_VIEW) { g_showLog = !g_showLog; g_scroll = 0; g_dirsOf[0] = 0; list_free(&g_dirs); return; }
    if (g_run) return;
    if (id == B_GO || id == B_DRY) begin(id == B_DRY);
    else if (id == B_EXACT) g_exact = !g_exact;
    else if (id == B_FORCE) g_force = !g_force;
    else if (id >= B_DRIVE) { fd_set(&g_f[g_focus], label[id - B_DRIVE]); fd_insert(&g_f[g_focus], "/", 1); g_showLog = 0; }
    if (id) return;
    for (int i = 0; i < 2; ++i)
        if (in_box(mx, my, 72, 10 + i * 34, g_w - 82, 26)) { fd_commit(&g_f[g_focus]); g_focus = i; fd_click(&g_f[i], 72, g_w - 82, mx); return; }
    int row = my >= LIST_Y ? (my - LIST_Y) / ROW_H : -1;
    if (g_showLog || row < 0 || row >= rows()) return;
    if (!clean_path(&g_f[g_focus], p)) return;
    int n = (int)strlen(p);
    if (!row)
    {
        if (n <= 3) return;
        for (--n; n > 3 && p[n - 1] != '/'; --n) {}
        p[n] = 0;
        fd_set(&g_f[g_focus], p);
    }
    else if (g_scroll + row - 1 < g_dirs.n && n + (int)strlen(g_dirs.v[g_scroll + row - 1].name) + 2 < PATH_CAP)
    {
        str_copy(p + n, g_dirs.v[g_scroll + row - 1].name, PATH_CAP - n);
        n = (int)strlen(p); p[n] = '/'; p[n + 1] = 0;
        fd_set(&g_f[g_focus], p);
    }
}

static LRESULT backup_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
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
        {
            int most = (g_showLog ? g_logs : g_dirs.n + 1) - rows();
            g_scroll -= WP_WHEEL(wp) / 120 * 3;
            if (g_scroll > most) g_scroll = most;
            if (g_scroll < 0) g_scroll = 0;
            redraw();
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) g_stop = 1;
            else if (g_run) return 0;
            else if (wp == VK_TAB) { fd_commit(&g_f[g_focus]); g_focus = !g_focus; }
            else fd_key(&g_f[g_focus], (int)wp);
            redraw();
            return 0;
        case WM_CHAR: if (!g_run && !key_down(VK_CONTROL)) { fd_char(&g_f[g_focus], (int)wp); redraw(); } return 0;
        case WM_CLOSE:
            if (g_run && !g_dry && MessageBoxA(w, "백업하는 중입니다. 멈추고 닫을까요?", "백업", MB_YESNO) != IDYES) return 0;
            break;
        case WM_DESTROY:
            g_stop = 1;
            while (g_run) Sleep(20);                    /* the file being copied is finished first */
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcA(w, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    char arg[16];
    fd_commit(&g_f[0]); fd_commit(&g_f[1]);
    g_vols = JG_GetVolumes(g_vol, COUNT(g_vol), 0);
    cfg_load();
    app_run(backup_proc, "JGBackup", "Backup", WIN_W, WIN_H);
    app_resizable();
    SetTimer(g_win, 1, 200, 0);
    /* The AI app starts it like this, after the user agreed there. Newer files in the backup stay in any case */
    arg_path(arg, sizeof(arg));
    if (starts_with(arg, "--go")) { g_force = 0; begin(0); }
    app_loop();
}
