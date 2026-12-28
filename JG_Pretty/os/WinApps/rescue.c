/*
 * rescue.c - for a PC that does not start any more: shows how the disks are and what is on them, keeps the built-in
 * disks from being changed, and copies the files of the Windows users to another drive. The disks are only read.
 */
#define PATH_CAP 512         /* the longest path the kernel takes */
#include "utf8_euckr.h"
#include "jgapp.h"
#include "jgcopy.h"

#define WIN_W    900
#define WIN_H    620
#define ROW_H    20
#define USER_MAX 24
#define FOLDER   "JGOS_Rescue"

/* The same as VFS_DISK_INFO of the kernel (FS/vfs.h) */
typedef struct { char letter; BYTE readOnly; char fs[14]; QWORD sizeMB; } PART;
typedef struct { int status, temperature, lifeLeft, ssd; QWORD hours, bad, weak; } HEALTH;
typedef struct { char name[24], model[44], bus[12]; QWORD sizeMB; HEALTH health; int partCount; PART parts[16]; } DISK;
DLLIMP int JG_GetDisk(int index, DISK* out, int size);
DLLIMP int JG_DiskGuard(int mode);
DLLIMP int JG_LaunchFile(const char* path, char* err, int cap);
DLLIMP int GetDiskFreeSpaceExA(const char* root, QWORD* avail, QWORD* total, QWORD* unused);

typedef struct { DWORD col; int x; char text[200]; } LINE;
typedef struct { char path[PATH_CAP], name[160]; char letter; int on; } USER;

static LINE   g_line[160]; static int g_lines;
static USER   g_user[USER_MAX]; static int g_users;
static VOLUME g_vol[16]; static int g_vols;
static QWORD  freeMB;                                   /* on the drive to copy to */
static int    g_tab, g_scroll, g_guard, g_all, g_fresh;
static char   g_target;                                 /* the letter of the drive to copy to */
static volatile int g_run, g_ready = 1;                 /* copying, the disks have been read */
static char   g_status[240];

/* ------------------------------------------------------------------- disks */
static LINE* line(DWORD col, int x)
{
    LINE* l = &g_line[g_lines < COUNT(g_line) - 1 ? g_lines++ : g_lines];
    l->col = col; l->x = x; l->text[0] = 0;
    return l;
}

static void size_text(char* s, int cap, QWORD mb)
{
    if (mb >= 1024) snprintf(s, cap, "%llu.%llu GB", mb / 1024, mb % 1024 * 10 / 1024);
    else snprintf(s, cap, "%llu MB", mb);
}

static const char* ro_text(int why)
{
    return why == 3 ? "읽기 전용: Windows가 빠른 시작이나 최대 절전으로 쉬는 중" : why == 2 ? "읽기 전용: 내장 디스크 보호" : why == 1 ? "읽기 전용 파일 시스템" : "읽기와 쓰기";
}

static void read_disks(void)
{
    static DISK d;
    char size[32];
    g_lines = 0;
    for (int i = 0; JG_GetDisk(i, &d, sizeof(d)); ++i)
    {
        const HEALTH* h = &d.health;
        LINE* l;
        int n;
        size_text(size, sizeof(size), d.sizeMB);
        l = line(COL_TEXT, 0);
        snprintf(l->text, sizeof(l->text), "%s  %s  %s%s", d.model[0] ? d.model : d.name, size, d.bus, h->ssd == 1 ? "  SSD" : h->ssd == 0 ? "  하드 디스크" : "");
        l = line(h->status == 3 ? COL_DANGER : h->status == 2 ? RGB_W32(180, 83, 9) : h->status ? COL_GOOD : COL_MUTED, 20);
        n = snprintf(l->text, sizeof(l->text), "%s", h->status == 3 ? "고장 직전: 다른 일은 하지 말고 중요한 파일부터 꺼내세요." :
                     h->status == 2 ? "주의: 파일을 먼저 다른 곳에 복사해 두세요." : h->status ? "좋음" : "상태 기록을 읽지 못함 (USB, IDE, 가상 디스크는 읽지 않습니다)");
        if (h->status)
        {
            if (h->temperature >= 0) n += snprintf(l->text + n, sizeof(l->text) - n, "  %d도", h->temperature);
            if (h->hours != ~0ULL) n += snprintf(l->text + n, sizeof(l->text) - n, "  켜진 시간 %llu시간", h->hours);
            if (h->lifeLeft >= 0) n += snprintf(l->text + n, sizeof(l->text) - n, "  남은 수명 %d%%", h->lifeLeft);
            if (h->bad) n += snprintf(l->text + n, sizeof(l->text) - n, "  불량 섹터 %llu개", h->bad);
            if (h->weak) snprintf(l->text + n, sizeof(l->text) - n, "  읽기 어려운 섹터 %llu개", h->weak);
        }
        for (int p = 0; p < d.partCount && p < 16; ++p)
        {
            const PART* q = &d.parts[p];
            size_text(size, sizeof(size), q->sizeMB);
            l = line(q->letter ? (q->readOnly ? COL_ACCENT : COL_TEXT) : COL_MUTED, 40);
            if (q->letter) snprintf(l->text, sizeof(l->text), "%c:  %s  %s  %s", q->letter, q->fs, size, ro_text(q->readOnly));
            else if (q->fs[0]) { l->col = COL_DANGER; snprintf(l->text, sizeof(l->text), "%s로 잠긴 파티션  %s  여기서는 열 수 없습니다. 복구 키로 Windows에서 풀어야 합니다.", q->fs, size); }
            else snprintf(l->text, sizeof(l->text), "열 수 없는 파티션  %s", size);
        }
        if (!d.partCount) str_copy(line(COL_MUTED, 40)->text, "파티션을 찾지 못했습니다. 비어 있거나 파티션 표가 깨졌습니다.", sizeof(l->text));
        line(COL_TEXT, 0);
    }
    if (!g_lines) str_copy(line(COL_DANGER, 0)->text, "디스크를 찾지 못했습니다.", sizeof(g_line[0].text));
}

/* ------------------------------------------------------------------- users */
static void find_users(void)
{
    static const char* const roots[] = {"Users", "Documents and Settings"};
    static const char* const skip[] = {"Default", "Default User", "All Users", "LocalService", "NetworkService", "WDAGUtilityAccount", FOLDER};
    char keep = 0;
    g_users = 0;
    for (int v = 0; v < g_vols; ++v)
        for (int r = 0; r < COUNT(roots); ++r)
        {
            LIST dirs = {0};
            char p[64];
            snprintf(p, sizeof(p), "%c:/%s/", g_vol[v].letter, roots[r]);
            if (!is_dir(p) || !read_dir(p, 0, &dirs)) { list_free(&dirs); continue; }
            for (int i = 0; i < dirs.n && g_users < USER_MAX; ++i)
            {
                USER* u = &g_user[g_users];
                int no = strlen(dirs.v[i].name) >= sizeof(u->name);
                for (int k = 0; k < COUNT(skip); ++k) if (same_name(dirs.v[i].name, skip[k])) no = 1;
                if (no) continue;
                snprintf(u->path, sizeof(u->path), "%s%s/", p, dirs.v[i].name);
                str_copy(u->name, dirs.v[i].name, sizeof(u->name));
                u->letter = g_vol[v].letter;
                u->on = !same_name(u->name, "Public");
                ++g_users;
            }
            list_free(&dirs);
        }
    for (int v = 0; v < g_vols; ++v) if (g_vol[v].letter == g_target && !g_vol[v].readOnly) keep = g_target;
    g_target = keep;
}

static DWORD reader(void* arg)
{
    (void)arg;
    read_disks();
    g_vols = JG_GetVolumes(g_vol, COUNT(g_vol), 0);
    find_users();
    g_ready = 1;
    return 0;
}

static void start_thread(DWORD (*fn)(void*), volatile int* flag, int failed)
{
    HANDLE t = CreateThread(0, 1024 * 1024, fn, 0, 0, 0);
    g_fresh = 1;
    if (t) CloseHandle(t);
    else { *flag = failed; str_copy(g_status, "시작하지 못했습니다. 메모리가 모자랍니다.", sizeof(g_status)); }
}

static void reread(void) { if (g_ready && !g_run) { g_ready = 0; start_thread(reader, &g_ready, 1); } }

/* ----------------------------------------------------------------- copying */
static int starts_with(const char* s, const char* with) { while (*with && low(*s) == low(*with)) { ++s; ++with; } return !*with; }

/* Programs keep their own data there: a lot, and of little use on another PC */
static int program_data(const char* name)
{
    return same_name(name, "AppData") || same_name(name, "Application Data") || same_name(name, "Local Settings") || same_name(name, "Cookies");
}

static void one_user(const USER* u)
{
    LIST files = {0}, dirs = {0};
    char *a = (char*)malloc(PATH_CAP * 2), *b = a + PATH_CAP;
    char to[PATH_CAP];
    if (!a) return;
    snprintf(to, sizeof(to), "%c:/" FOLDER "/%c_%s/", g_target, u->letter, u->name);
    if (!read_dir(u->path, &files, &dirs)) { ++g_failed; log_add(COL_DANGER, "폴더를 읽지 못함", u->path); }
    for (int i = 0; i < dirs.n && !g_stop; ++i)
    {
        if (!g_all && program_data(dirs.v[i].name)) continue;
        if (strlen(u->path) + strlen(dirs.v[i].name) + 2 > PATH_CAP || strlen(to) + strlen(dirs.v[i].name) + 2 > PATH_CAP) { ++g_failed; log_add(COL_DANGER, "경로가 너무 김", dirs.v[i].name); continue; }
        snprintf(a, PATH_CAP, "%s%s/", u->path, dirs.v[i].name);
        snprintf(b, PATH_CAP, "%s%s/", to, dirs.v[i].name);
        copy_tree(a, b);
    }
    /* the few files next to the folders, without the registry of the user */
    g_a = (BYTE*)malloc(BLOCK); g_b = (BYTE*)malloc(BLOCK);
    for (int i = 0; i < files.n && g_a && g_b && !g_stop; ++i)
    {
        LIST there = {0};
        int at = 0;
        if (starts_with(files.v[i].name, "ntuser") || strlen(u->path) + strlen(files.v[i].name) >= PATH_CAP || strlen(to) + strlen(files.v[i].name) >= PATH_CAP) continue;
        if (is_dir(to)) read_dir(to, &there, 0);
        else if (!g_dry) { str_copy(a, to, PATH_CAP); a[strlen(a) - 1] = 0; CreateDirectoryA(a, 0); }
        snprintf(a, PATH_CAP, "%s%s", u->path, files.v[i].name);
        snprintf(b, PATH_CAP, "%s%s", to, files.v[i].name);
        one_file(a, b, &files.v[i], list_find(&there, files.v[i].name, &at));
        list_free(&there);
    }
    if (g_a) free(g_a);
    if (g_b) free(g_b);
    g_a = g_b = 0;
    free(a);
    list_free(&files); list_free(&dirs);
}

static void write_report(void)
{
    char p[64];
    SYSTEMTIME t;
    const int cap = 256 * 1024;
    char* s = (char*)malloc(cap);
    int n;
    if (!s) return;
    GetLocalTime(&t);
    n = snprintf(s, cap, "\xEF\xBB\xBFJG OS 구조 도구 %04d-%02d-%02d %02d:%02d\r\n\r\n", t.year, t.month, t.day, t.hour, t.minute);
    for (int i = 0; i < g_users; ++i) if (g_user[i].on) n += snprintf(s + n, cap - n, "원본: %s\r\n", g_user[i].path);
    n += snprintf(s + n, cap - n, "\r\n%s파일 %u개, 복사 %u개 (%llu MB), 이미 있어서 건너뜀 %u개, 실패 %u개\r\n복사한 파일은 모두 다시 읽어 원본과 비교했습니다.\r\n", g_stop ? "중간에 멈췄습니다. " : "",
                  g_files, g_copied, g_bytes >> 20, g_same, g_failed);
    if (g_partly) n += snprintf(s + n, cap - n, "그 가운데 %u개는 읽히는 부분만 \"[일부] 이름\"으로 꺼냈습니다. 읽지 못한 곳은 0으로 채웠습니다.\r\n", g_partly);
    if (g_failed) n += snprintf(s + n, cap - n, "\r\n다 꺼내지 못한 것:\r\n");
    for (int i = 0; i < g_logs && n < cap - 1000; ++i) n += snprintf(s + n, cap - n, "%s\r\n", g_log[i].text);
    if (g_logs >= LOG_MAX || n >= cap - 1000) n += snprintf(s + n, cap - n, "(목록이 길어 여기까지만 적었습니다)\r\n");
    snprintf(p, sizeof(p), "%c:/" FOLDER "/report.txt", g_target);
    if (!file_save(p, s, n)) str_copy(g_status, "파일은 복사했지만 report.txt를 쓰지 못했습니다.", sizeof(g_status));
    free(s);
}

static DWORD worker(void* arg)
{
    (void)arg;
    for (int i = 0; i < g_users && !g_stop; ++i) if (g_user[i].on) one_user(&g_user[i]);
    if (!g_dry) write_report();
    g_run = 0;
    return 0;
}

static void begin(int dry)
{
    int any = 0;
    g_status[0] = 0;
    for (int i = 0; i < g_users; ++i) any |= g_user[i].on;
    if (!any) { str_copy(g_status, "파일을 꺼낼 사용자를 고르세요.", sizeof(g_status)); return; }
    if (!g_target) { str_copy(g_status, "복사할 드라이브를 고르세요. 없으면 USB 디스크를 꽂고 [다시 읽기]를 누르세요.", sizeof(g_status)); return; }
    for (int i = 0; i < g_users; ++i)
        if (g_user[i].on && g_user[i].letter == g_target) { str_copy(g_status, "원본과 같은 드라이브로는 복사하지 않습니다. 다른 드라이브를 고르세요.", sizeof(g_status)); return; }
    copy_reset(dry);
    g_scroll = 0; g_run = 1;
    start_thread(worker, &g_run, 0);
}

/* ----------------------------------------------------------------- drawing */
enum { B_DISKS = 1, B_USERS, B_READ, B_DRY, B_GO, B_ALL, B_AUTO, B_PROTECT, B_FREE, B_TOOL = 20, B_TARGET = 40, B_USER = 60 };
static const struct { const char *label, *exe; } tools[] = {
    {"파일 탐색기", "explorer"}, {"파일 찾기", "filefind"}, {"백업", "backup"}, {"하드웨어 점검", "selftest"}};
static char g_label[16][4];

static int list_y(void) { return g_tab ? 170 + (g_users ? (g_users + 1) / 2 : 1) * 28 + 40 : 146; }
static int rows(void) { return (g_h - list_y() - 34) / ROW_H; }

static int buttons(BUTTON* b)
{
    int n = 0, x = g_w - 10;
    b[n++] = (BUTTON){10, 10, 120, 28, B_DISKS, "디스크 상태"};
    b[n++] = (BUTTON){134, 10, 160, 28, B_USERS, "사용자 파일 구하기"};
    b[n++] = (BUTTON){298, 10, 90, 28, B_READ, "다시 읽기"};
    for (int i = COUNT(tools) - 1; i >= 0; --i) { x -= 114; b[n++] = (BUTTON){x, 10, 110, 28, B_TOOL + i, tools[i].label}; }
    if (!g_tab)
    {
        b[n++] = (BUTTON){10, 78, 230, 28, B_AUTO, "Windows가 쉬고 있으면 보호"};
        b[n++] = (BUTTON){244, 78, 200, 28, B_PROTECT, "내장 디스크 항상 보호"};
        b[n++] = (BUTTON){448, 78, 130, 28, B_FREE, "보호 안 함"};
        return n;
    }
    for (int i = 0, k = 0; i < g_vols; ++i)
    {
        if (g_vol[i].readOnly) continue;
        g_label[i][0] = g_vol[i].letter; g_label[i][1] = ':'; g_label[i][2] = 0;
        b[n++] = (BUTTON){110 + k++ * 44, 52, 40, 28, B_TARGET + i, g_label[i]};
    }
    b[n++] = (BUTTON){110, 88, 330, 28, B_ALL, g_all ? "[v] 프로그램 데이터(AppData)도 복사" : "[ ] 프로그램 데이터(AppData)도 복사"};
    b[n++] = (BUTTON){g_w - 250, 88, 110, 28, B_DRY, "크기만 재기"};
    b[n++] = (BUTTON){g_w - 130, 88, 120, 28, B_GO, g_run ? "멈추기" : "꺼내기 시작"};
    for (int i = 0; i < g_users; ++i) b[n++] = (BUTTON){10 + i % 2 * ((g_w - 20) / 2), 166 + i / 2 * 28, (g_w - 28) / 2, 26, B_USER + i, ""};
    return n;
}

static void draw_disks(void)
{
    static const char* const about[] = {"내장 디스크에도 씁니다. Windows가 쉬고 있는 디스크에 쓰면 파일이 깨질 수 있습니다.",
        "Windows가 빠른 시작이나 최대 절전으로 꺼진 PC의 내장 디스크에는 쓰지 않습니다. 평소에 알맞습니다.",
        "내장 디스크(SATA, NVMe, IDE)에 쓰지 않습니다(JG OS가 부팅한 드라이브 제외). 고장난 PC에서 고르세요."};
    cv_text(12, 54, COL_TEXT, "내장 디스크 쓰기 보호");
    cv_text_fit(12, 114, g_w - 24, g_guard ? COL_MUTED : COL_DANGER, about[g_guard]);
    cv_fill(0, list_y() - 6, g_w, g_h - list_y() + 6, COL_PANEL);
    if (!g_ready) { cv_text(12, list_y(), COL_ACCENT, "디스크를 읽는 중입니다. 고장난 디스크는 오래 걸립니다."); return; }
    if (g_scroll > g_lines - rows()) g_scroll = g_lines - rows();
    if (g_scroll < 0) g_scroll = 0;
    for (int i = 0; i < rows() && g_scroll + i < g_lines; ++i)
    {
        const LINE* l = &g_line[g_scroll + i];
        cv_text_fit(12 + l->x, list_y() + i * ROW_H, g_w - 24 - l->x, l->col, l->text);
    }
    cv_text_fit(12, g_h - 24, g_w - 24, COL_MUTED, g_scroll + rows() < g_lines ? "아래에 더 있습니다. 휠을 돌리세요." : "이 화면은 디스크를 읽기만 합니다.");
}

static void draw_users(void)
{
    char s[400];
    int y = list_y();
    cv_text(12, 58, COL_TEXT, "복사할 곳");
    if (g_target)
    {
        QWORD avail = 0, total = 0, unused = 0;
        char root[4] = {g_target, ':', '/', 0}, size[32];
        static char known; static DWORD when;
        if (known != g_target || GetTickCount() - when > 3000) { GetDiskFreeSpaceExA(root, &avail, &total, &unused); known = g_target; freeMB = avail >> 20; when = GetTickCount(); }
        size_text(size, sizeof(size), freeMB);
        snprintf(s, sizeof(s), "%s" FOLDER ", 남은 공간 %s", root, size);
        cv_text_fit(560, 58, g_w - 570, COL_MUTED, s);
    }
    cv_text(12, 142, COL_TEXT, "꺼낼 사용자");
    if (!g_ready) cv_text(110, 142, COL_ACCENT, "찾는 중입니다.");
    else if (!g_users) cv_text_fit(12, 170, g_w - 24, COL_DANGER, "Windows의 사용자 폴더(Users)를 찾지 못했습니다. 디스크 상태에서 잠긴 파티션이 있는지 보세요.");
    for (int i = 0; i < g_users && g_ready; ++i)
    {
        snprintf(s, sizeof(s), "%s %c:  %s", g_user[i].on ? "[v]" : "[ ]", g_user[i].letter, g_user[i].name);
        cv_text_fit(20 + i % 2 * ((g_w - 20) / 2), 171 + i / 2 * 28, (g_w - 60) / 2, g_user[i].on ? COL_TEXT : COL_MUTED, s);
    }
    if (g_status[0]) cv_text_fit(12, y - 30, g_w - 24, COL_DANGER, g_status);
    else if (g_run) { cv_text(12, y - 30, COL_ACCENT, g_dry ? "재는 중:" : "복사 중:"); cv_text_fit(90, y - 30, g_w - 100, COL_MUTED, g_now); }
    else if (g_files && g_dry && !g_stop && g_bytes >> 20 >= freeMB) cv_text_fit(12, y - 30, g_w - 24, COL_DANGER, "복사할 드라이브의 남은 공간이 모자랍니다.");
    else if (g_files) cv_text_fit(12, y - 30, g_w - 24, g_failed ? COL_DANGER : COL_GOOD, g_stop ? "멈췄습니다. 다시 시작하면 이어서 복사합니다." : g_dry ? "크기를 쟀습니다. 아직 아무것도 복사하지 않았습니다." :
                                  g_failed ? "끝났지만 꺼내지 못한 파일이 있습니다. 아래 목록과 report.txt를 보세요." : "모두 꺼냈고, 복사한 파일을 다시 읽어 원본과 같은 것을 확인했습니다.");
    else cv_text_fit(12, y - 30, g_w - 24, COL_MUTED, "바탕 화면, 문서, 사진, 다운로드 등 사용자의 폴더를 모두 복사합니다. 원본 디스크는 읽기만 합니다.");
    cv_fill(0, y - 6, g_w, g_h - y + 6, COL_PANEL);
    if (g_scroll > g_logs - rows()) g_scroll = g_logs - rows();
    if (g_scroll < 0) g_scroll = 0;
    for (int i = 0; i < rows() && g_scroll + i < g_logs; ++i) cv_text_fit(12, y + i * ROW_H, g_w - 24, g_log[g_scroll + i].col, g_log[g_scroll + i].text);
    if (g_files || g_run)
    {
        snprintf(s, sizeof(s), "파일 %u개: %s %u개 (%llu MB), 이미 있음 %u개, 실패 %u개 (일부 꺼냄 %u개)", g_files, g_dry ? "복사할 것" : "복사", g_copied, (g_bytes + 524288) >> 20, g_same, g_failed, g_partly);
        cv_text_fit(12, g_h - 24, g_w - 24, g_failed ? COL_DANGER : COL_TEXT, s);
    }
}

static void draw(void)
{
    BUTTON b[64];
    if (!cv_ensure()) return;
    cv_fill(0, 0, g_w, g_h, COL_BG);
    int n = buttons(b);
    for (int i = 0; i < n; ++i)
        cv_button(&b[i], b[i].id == (g_tab ? B_USERS : B_DISKS) || b[i].id == B_GO || (!g_tab && b[i].id == (g_guard == 1 ? B_AUTO : g_guard == 2 ? B_PROTECT : B_FREE)) ||
                  (b[i].id >= B_TARGET && b[i].id < B_USER && g_vol[b[i].id - B_TARGET].letter == g_target));
    if (g_tab) draw_users(); else draw_disks();
}

/* ------------------------------------------------------------------- input */
static void set_guard(int mode)
{
    if (mode == g_guard) return;
    if (!mode && MessageBoxA(g_win, "Windows가 쉬고 있는 디스크에 쓰면 Windows가 켜질 때 파일이 깨질 수 있습니다. 보호를 끌까요?", "구조 도구", MB_YESNO) != IDYES) return;
    g_guard = JG_DiskGuard(mode);
    reread();
}

static void launch(const char* name)
{
    char p[PATH_CAP];
    app_dir(p, sizeof(p));
    int n = (int)strlen(p) - 1;
    while (n > 3 && p[n - 1] != '/') --n;               /* the folder above rescue/ */
    snprintf(p + n, sizeof(p) - n, "%s/%s.exe", name, name);
    if (!file_exists(p) || !JG_LaunchFile(p, 0, 0)) snprintf(g_status, sizeof(g_status), "%s를 실행하지 못했습니다.", p);
}

static void click(int mx, int my)
{
    BUTTON b[64];
    int id = button_hit(b, buttons(b), mx, my);
    if (id == B_DISKS || id == B_USERS) { g_tab = id == B_USERS; g_scroll = 0; g_status[0] = 0; }
    else if (id >= B_TOOL && id < B_TARGET) launch(tools[id - B_TOOL].exe);
    else if (id == B_GO && g_run) g_stop = 1;
    else if (g_run || !g_ready) return;
    else if (id == B_READ) { g_status[0] = 0; reread(); }
    else if (id == B_AUTO || id == B_PROTECT || id == B_FREE) set_guard(id == B_AUTO ? 1 : id == B_PROTECT ? 2 : 0);
    else if (id == B_ALL) g_all = !g_all;
    else if (id == B_DRY || id == B_GO) begin(id == B_DRY);
    else if (id >= B_USER) g_user[id - B_USER].on = !g_user[id - B_USER].on;
    else if (id >= B_TARGET) { g_target = g_vol[id - B_TARGET].letter; g_status[0] = 0; }
}

static LRESULT rescue_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_PAINT: draw(); cv_present(w); return 0;
        case WM_TIMER:                                  /* once more after the end, however short the work was */
        {
            int busy = g_run || !g_ready;
            if (busy || g_fresh) redraw();
            if (!busy) g_fresh = 0;
            return 0;
        }
        case WM_LBUTTONDOWN: click(LP_X(lp), LP_Y(lp)); redraw(); return 0;
        case WM_MOUSEWHEEL: g_scroll -= WP_WHEEL(wp) / 120 * 3; redraw(); return 0;
        case WM_KEYDOWN: if (wp == VK_ESCAPE) { g_stop = 1; redraw(); } return 0;
        case WM_CLOSE:
            if (g_run && !g_dry && MessageBoxA(w, "파일을 꺼내는 중입니다. 멈추고 닫을까요?", "구조 도구", MB_YESNO) != IDYES) return 0;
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
    g_quiet = g_salvage = 1;
    g_guard = JG_DiskGuard(-1);
    app_run(rescue_proc, "JGRescue", "구조 도구", WIN_W, WIN_H);
    app_resizable();
    SetTimer(g_win, 1, 200, 0);
    reread();
    app_loop();
}
