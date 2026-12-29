/*
 * ai_tools.h - what the AI can do on this computer. Include after ai_api.h.
 *
 * The one rule: nothing happens without the user. tool_run() is the only way in, and every tool in it calls allowed(),
 * which shows exactly what is going to happen and waits for the button. There is no "always allow". Before a file is
 * changed or deleted, a copy goes to jgai/undo; every request and the decision go to jgai/actions.log.
 */
#ifndef AI_TOOLS_H
#define AI_TOOLS_H

typedef struct { char letter; BYTE isUsb; BYTE pad[2]; char fsName[16], busName[16], devName[24]; QWORD sizeMB; } VOLUME;
typedef struct {
    DWORD cpuCount, cpuLoadPct, taskCount, uptimeMs; QWORD memTotal, memUsed, memFree;
    DWORD netLinkUp, netIp, netRx, netTx; char netIfName[16]; int audioVol, audioMuted; BYTE reserve[256];
} STATS;
DLLIMP int    JG_GetVolumes(VOLUME* out, int max, int rescan);
DLLIMP int    JG_GetSystemStats(void* out);
DLLIMP int    JG_ReadDebugLog(char* out, DWORD cap, DWORD* len);
DLLIMP int    JG_RunCapture(const char* path, const char* args, char* out, DWORD cap, DWORD ms, DWORD* code);
DLLIMP int    JG_FileOp(int op, const char* from, const char* to);  /* 1: move */
/* Layout of JG_HW_DEVICE_EX in the kernel (Win32API.c) */
typedef struct {
    DWORD busType; WORD vendorId, deviceId, subsysVendor, subsysDevice; BYTE classCode, subclassCode, progIf, revId, bus, slot, func, irq;
    QWORD bar0; DWORD status, reserved; char hwId[64], compatId[64], kernelDriver[32], devDesc[80], provider[48], driverVer[32], infPath[128], sysName[64];
    DWORD state, problem, ntStatus, pad; char service[32], matchedId[64], detail[160];
} HWDEV;
DLLIMP int    JG_EnumHardwareDevicesEx(void* out, int max, DWORD size);
DLLIMP int    JG_InstallDriver(const char* inf, char* message, DWORD cap);
DLLIMP int    JG_DriverControl(int op, const char* inf, char* message, DWORD cap);     /* 1 on, 2 off, 3 remove */
DLLIMP int    CopyFileA(const char* from, const char* to, int failIfExists);
DLLIMP int    DeleteFileA(const char* path);
DLLIMP int    CreateDirectoryA(const char* path, void* sec);
DLLIMP DWORD  GetFileAttributesA(const char* path);
DLLIMP int    GetDiskFreeSpaceExA(const char* path, QWORD* avail, QWORD* total, QWORD* unused);

#define LOG_CAP     32768
#define READ_MAX    60000                               /* bytes of a file or an output that go to the AI at once */
#define NOT_FOUND   0xFFFFFFFFU

static char g_home[PATH_CAP];                           /* X:/WinApps/jgai/ */
static char g_apps[PATH_CAP];                           /* X:/WinApps/ */
static char g_folders[1024];                            /* where the AI may write: "D:/a/;C:/b/" */
static char g_secret[256];                              /* the API key: never goes out in a result */

/* ---------------------------------------------------------------- approval */
static struct { volatile int state; int yes; char title[400]; BUF text; char why[400]; DWORD since; } g_ask;
enum { ASK_NONE, ASK_OPEN, ASK_YES, ASK_NO };
static volatile int g_stop;

static void now_text(char* out, int cap)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    snprintf(out, (QWORD)cap, "%04d-%02d-%02d %02d:%02d:%02d", t.year, t.month, t.day, t.hour, t.minute, t.second);
}

/* A line at the end of a file in jgai/. The oldest lines go when it gets longer than half a megabyte */
static void note(const char* file, const char* line)
{
    char p[PATH_CAP];
    BUF b = {0, 0, 0, 0};
    DWORD n = 0;
    snprintf(p, sizeof(p), "%s%s", g_home, file);
    char* old = (char*)file_load(p, 2 * 1024 * 1024, &n), *from = old;
    if (n > 512 * 1024) { from = old + n - 256 * 1024; while (*from && *from != '\n') ++from; if (*from) ++from; }
    if (old) buf_str(&b, from);
    buf_str(&b, line);
    buf_ch(&b, '\n');
    if (!b.bad) file_save(p, b.p, (DWORD)b.n);
    buf_free(&b);
    if (old) free(old);
}

static void note_action(const char* what, const char* title)
{
    char t[32], s[500];
    now_text(t, sizeof(t));
    snprintf(s, sizeof(s), "%s  %s  %.400s", t, what, title);
    for (char* c = s; *c; ++c) if (*c == '\n') *c = ' ';
    note("actions.log", s);
}

/* At most n bytes of s, and no half letter at the end */
static int utf8_cut(const char* s, int n)
{
    if ((int)strlen(s) <= n) return (int)strlen(s);
    while (n && ((BYTE)s[n] & 0xC0) == 0x80) --n;
    return n;
}

/* Shows the card and waits for the user. text is the whole of what is about to happen */
static int allowed(const char* title, const char* what, const BUF* text, BUF* out)
{
    int yes;
    if (g_stop) { buf_str(out, "사용자가 멈췄습니다."); return 0; }
    snprintf(g_ask.title, sizeof(g_ask.title), "%s%s%.*s", title, what[0] ? ": " : "", utf8_cut(what, 300), what);
    buf_clear(&g_ask.text);
    if (text && text->n) buf_add(&g_ask.text, text->p, text->n);
    if (g_ask.text.bad || (text && text->bad)) { buf_str(out, "메모리가 부족해서 하지 않았습니다."); return 0; }
    g_ask.why[0] = 0;
    g_ask.since = GetTickCount();
    __sync_synchronize();
    g_ask.state = ASK_OPEN;
    while (g_ask.state == ASK_OPEN && !g_stop) Sleep(20);
    yes = g_ask.state == ASK_YES && !g_stop;
    g_ask.state = ASK_NONE;
    g_ask.yes = yes;
    note_action(yes ? "[승인]" : "[거절]", g_ask.title);
    if (!yes)
    {
        buf_str(out, "사용자가 허락하지 않아서 하지 않았습니다.");
        if (g_ask.why[0]) { buf_str(out, " 사용자의 말: "); buf_str(out, g_ask.why); }
    }
    return yes;
}

/* ------------------------------------------------------------------- paths */
static int starts_ci(const char* s, const char* with) { while (*with && low(*s) == low(*with)) { ++s; ++with; } return !*with; }
static int same_ci(const char* a, const char* b) { while (*a && low(*a) == low(*b)) { ++a; ++b; } return !*a && !*b; }

/* One spelling for every path, so that the checks below cannot be passed by. ~ is refused because FAT has short names */
static int path_clean(const char* in, char* out)
{
    char t[PATH_CAP];
    int n = (int)strlen(in), k = 3;
    if (n < 3 || n >= PATH_CAP - 2 || in[1] != ':' || (in[2] != '/' && in[2] != '\\')) return 0;
    char d = low(in[0]);
    if (d < 'a' || d > 'z') return 0;
    memcpy(t, in, (QWORD)n + 1);
    out[0] = (char)(d - 32); out[1] = ':'; out[2] = '/';
    for (int i = 3; i < n; )
    {
        int e = i;
        while (e < n && t[e] != '/' && t[e] != '\\')
        {
            BYTE c = (BYTE)t[e];
            if (c < 32 || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|' || c == '~') return 0;
            ++e;
        }
        if (e - i == 2 && t[i] == '.' && t[i + 1] == '.') { if (k <= 3) return 0; for (--k; k > 3 && out[k - 1] != '/'; --k) {} }
        else if (e > i && !(e - i == 1 && t[i] == '.'))
        {
            if (t[e - 1] == '.' || t[e - 1] == ' ') return 0;
            while (i < e) out[k++] = t[i++];
            if (e < n) out[k++] = '/';
        }
        i = e + 1;
    }
    out[k] = 0;
    return 1;
}

/* Files with passwords, keys and logins. They are never read, changed, copied or deleted for the AI */
static int path_secret(const char* p)
{
    static const char* const names[] = { "google_oauth.cfg", "google_drive.cfg", "mail.cfg", "cookies.txt", "smb.cfg", "bluetooth.dat",
                                         "jgos_session.dat", "jgos_store.dat", "jgai.cfg" };
    static const char* const parts[] = { "token", "passw", "secret", "oauth", "cookie", "credential", "wifi_prof" };
    const char* b = base_name(p);
    char work[PATH_CAP];
    for (int i = 0; i < (int)(sizeof(names) / sizeof(names[0])); ++i) if (same_ci(b, names[i])) return 1;
    for (int i = 0; i < (int)(sizeof(parts) / sizeof(parts[0])); ++i)
        for (const char* c = b; *c; ++c) if (starts_ci(c, parts[i])) return 1;
    if (ends_with(p, ".key") || ends_with(p, ".pem") || ends_with(p, ".pfx")) return 1;
    snprintf(work, sizeof(work), "%swork/", g_home);
    return starts_ci(p, g_home) && !starts_ci(p, work);     /* its own settings, copies and logs */
}

static int path_writable(const char* p)
{
    char f[PATH_CAP], c[PATH_CAP];
    for (const char* s = g_folders; *s; )
    {
        int n = 0;
        while (*s && *s != ';') { if (n < PATH_CAP - 2) f[n++] = *s; ++s; }
        if (*s) ++s;
        while (n && f[n - 1] == ' ') --n;
        if (n && f[n - 1] != '/' && f[n - 1] != '\\') f[n++] = '/';
        f[n] = 0;
        if (path_clean(f, c) && starts_ci(p, c) && p[strlen(c)]) return !path_secret(p);
    }
    return 0;
}

/* The path of a tool call. write: only inside of the allowed folders */
static int path_of(JV in, const char* name, int write, char* out, BUF* err)
{
    char raw[PATH_CAP];
    if (!js_copy(in, name, raw, sizeof(raw)) || !path_clean(raw, out))
    { buf_str(err, "경로가 올바르지 않습니다. D:/폴더/파일 처럼 드라이브부터 적으세요."); return 0; }
    if (path_secret(out)) { buf_str(err, "비밀번호나 로그인 정보가 들어 있는 파일이라 쓸 수 없습니다: "); buf_str(err, out); return 0; }
    if (write && !path_writable(out)) { buf_str(err, "이 폴더는 바꿀 수 없습니다. 바꿀 수 있는 폴더: "); buf_str(err, g_folders); return 0; }
    return 1;
}

static int is_folder(const char* p) { DWORD a = GetFileAttributesA(p); return a != NOT_FOUND && (a & FILE_ATTRIBUTE_DIRECTORY); }

static void make_folders(const char* file)              /* the folders on the way to file */
{
    char t[PATH_CAP];
    str_copy(t, file, sizeof(t));
    for (int i = 3; t[i]; ++i) if (t[i] == '/') { t[i] = 0; if (GetFileAttributesA(t) == NOT_FOUND) CreateDirectoryA(t, 0); t[i] = '/'; }
}

/* -------------------------------------------------------------------- undo */
/* undo/list.txt: number, what (W changed, N new, D deleted, - taken back), time, path */
typedef struct { int number; char kind, time[20], path[PATH_CAP]; } CHANGE;

static int undo_list(CHANGE** out)
{
    char p[PATH_CAP];
    DWORD n = 0;
    int count = 0, cap = 0;
    *out = 0;
    snprintf(p, sizeof(p), "%sundo/list.txt", g_home);
    char* s = (char*)file_load(p, 4 * 1024 * 1024, &n);
    if (!s) return 0;
    for (DWORD i = 0; i < n; ++i) if (s[i] == '\n') ++cap;
    CHANGE* c = (CHANGE*)malloc(((QWORD)cap + 1) * sizeof(CHANGE));
    for (char* q = s; c && *q && count < cap; )
    {
        char* e = q;
        while (*e && *e != '\n') ++e;
        CHANGE* x = &c[count];
        int k = 0;
        x->number = num_of(q);
        while (*q >= '0' && *q <= '9') ++q;
        if (*q == ' ' && e - q > 24)
        {
            x->kind = q[1];
            memcpy(x->time, q + 3, 19); x->time[19] = 0;
            for (q += 23; q < e && *q != '\r' && k < PATH_CAP - 1; ++q) x->path[k++] = *q;
            x->path[k] = 0;
            ++count;
        }
        q = *e ? e + 1 : e;
    }
    free(s);
    *out = c;
    return c ? count : 0;
}

static void undo_file(int number, char* out) { snprintf(out, PATH_CAP, "%sundo/%06d.bak", g_home, number); }

static int undo_note(int number, char kind, const char* path)
{
    char t[32], s[PATH_CAP + 60];
    now_text(t, sizeof(t));
    snprintf(s, sizeof(s), "%d %c %s %s", number, kind, t, path);
    note("undo/list.txt", s);
    return number;
}

/* Keeps what is there now. 0: that did not work, and then nothing may be changed */
static int undo_keep(const char* path, char kind)
{
    CHANGE* c;
    char bak[PATH_CAP];
    int n = undo_list(&c), number = n ? c[n - 1].number + 1 : 1;
    if (c) free(c);
    if (GetFileAttributesA(path) == NOT_FOUND) kind = 'N';
    undo_file(number, bak);
    make_folders(bak);
    if (kind != 'N' && !CopyFileA(path, bak, 0)) return 0;
    undo_note(number, kind, path);
    return number;
}

/* Takes change i back. Called from the window, after the user said yes there */
static int undo_back(const CHANGE* c)
{
    char bak[PATH_CAP];
    undo_file(c->number, bak);
    if (c->kind == 'N') { if (!DeleteFileA(c->path)) return 0; }
    else { make_folders(c->path); if (!CopyFileA(bak, c->path, 0)) return 0; }
    undo_note(c->number, '-', c->path);
    note_action("[되돌림]", c->path);
    return 1;
}

/* -------------------------------------------------------------- the errors */
static int has(const char* s, const char* e, const char* what)
{
    int n = (int)strlen(what);
    for (; s + n <= e; ++s) if (!memcmp(s, what, (QWORD)n)) return 1;
    return 0;
}

/* The end of the log of the system; errors: only the lines that tell of a failure */
static int log_read(BUF* out, int errors)
{
    static const char* const bad[] = { "[CRASH]", "LAUNCH_ERR", "LAUNCH_FAIL", "MISSING", "DEADLOCK", "FREEZE", "HANG", "ERROR", "FAILED" };
    char* s = (char*)malloc(LOG_CAP + 1);
    DWORD n = 0;
    int count = 0;
    if (!s) return 0;
    if (!JG_ReadDebugLog(s, LOG_CAP, &n)) n = 0;
    if (n > LOG_CAP) n = LOG_CAP;
    s[n] = 0;
    for (char *p = s, *e; p < s + n; p = e + 1)
    {
        e = p;
        while (e < s + n && *e != '\n') ++e;
        int take = !errors;
        for (int i = 0; !take && i < (int)(sizeof(bad) / sizeof(bad[0])); ++i) take = has(p, e, bad[i]);
        int len = (int)(e - p);
        while (len && (p[len - 1] == '\r' || !p[len - 1])) --len;
        if (take && len) { buf_add(out, p, len); buf_ch(out, '\n'); ++count; }
    }
    free(s);
    return count;
}

/* ------------------------------------------------------------- what to clean */
typedef struct { char path[PATH_CAP]; QWORD size; } JUNK;
#define JUNK_MAX 400
static JUNK g_junk[JUNK_MAX];
static int  g_junks;

static void junk_add(const char* path, QWORD size)
{
    if (g_junks == JUNK_MAX || path_secret(path)) return;
    str_copy(g_junk[g_junks].path, path, PATH_CAP);
    g_junk[g_junks++].size = size;
}

static void junk_scan(const char* dir, int all, int depth)
{
    FINDDATA d;
    char p[PATH_CAP + 8];
    HANDLE h;
    if (depth > 5 || strlen(dir) > PATH_CAP - 20) return;
    snprintf(p, sizeof(p), "%s*", dir);
    if ((h = FindFirstFileA(p, &d)) == INVALID_HANDLE_VALUE) return;
    do
    {
        if (!strcmp(d.name, ".") || !strcmp(d.name, "..") || strlen(dir) + strlen(d.name) > PATH_CAP - 4) continue;
        snprintf(p, sizeof(p), "%s%s", dir, d.name);
        if (d.attributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        if (d.attributes & FILE_ATTRIBUTE_DIRECTORY) { str_copy(p + strlen(p), "/", 2); junk_scan(p, all, depth + 1); }
        else if (all || ends_with(d.name, ".tmp") || same_ci(d.name, "yt_dbg.log")) junk_add(p, (QWORD)d.sizeHigh << 32 | d.sizeLow);
    } while (g_junks < JUNK_MAX && FindNextFileA(h, &d));
    FindClose(h);
}

/* What can go without a loss: temporary files of the programs, and what lies in the waste baskets */
static void junk_find(void)
{
    VOLUME v[16];
    char p[PATH_CAP];
    int n = JG_GetVolumes(v, 16, 0);
    g_junks = 0;
    for (int i = 0; i < n; ++i)
    {
        snprintf(p, sizeof(p), "%c:/.jgtrash/", v[i].letter); junk_scan(p, 1, 0);
        snprintf(p, sizeof(p), "%c:/WinApps/", v[i].letter); junk_scan(p, 0, 0);
    }
}

static void size_text(QWORD n, char* out, int cap)
{
    if (n < 10240) snprintf(out, (QWORD)cap, "%d B", (int)n);
    else if (n < 10485760) snprintf(out, (QWORD)cap, "%d KB", (int)(n >> 10));
    else snprintf(out, (QWORD)cap, "%d MB", (int)(n >> 20));
}

static void system_text(BUF* b)
{
    STATS s;
    VOLUME v[16];
    char t[300];
    int n = JG_GetVolumes(v, 16, 0);
    memset(&s, 0, sizeof(s));
    JG_GetSystemStats(&s);
    snprintf(t, sizeof(t), "JG OS (x86-64)\nCPU %d개, 사용 %d%%\n메모리 %dMB 가운데 %dMB 사용\n켜진 지 %d분\n네트워크 %s\n", (int)s.cpuCount, (int)s.cpuLoadPct,
             (int)(s.memTotal >> 20), (int)(s.memUsed >> 20), (int)(s.uptimeMs / 60000), s.netLinkUp ? "연결됨" : "연결 안 됨");
    buf_str(b, t);
    for (int i = 0; i < n; ++i)
    {
        char d[4] = {v[i].letter, ':', '/', 0};
        QWORD avail = 0, total = 0, x = 0;
        GetDiskFreeSpaceExA(d, &avail, &total, &x);
        snprintf(t, sizeof(t), "%c: %s %dMB, 남은 공간 %dMB%s\n", v[i].letter, v[i].fsName, (int)v[i].sizeMB, (int)(avail >> 20), v[i].isUsb ? ", USB" : "");
        buf_str(b, t);
    }
}

/* ---------------------------------------------------------------- jobs.txt */
/* A line is "1 07:30 1111100 backup": on, time, the days from Sunday on, what (backup, clean, log, ask and a text) */
typedef struct { int on, minute; char days[8], kind[8], text[600]; } PLAN;

static int plan_parse(const char* s, PLAN* j)
{
    int k = 0;
    memset(j, 0, sizeof(*j));
    if ((s[0] != '0' && s[0] != '1') || s[1] != ' ' || strlen(s) < 17 || s[4] != ':' || s[7] != ' ' || s[15] != ' ') return 0;
    j->on = s[0] == '1';
    j->minute = ((s[2] - '0') * 10 + s[3] - '0') * 60 + (s[5] - '0') * 10 + s[6] - '0';
    for (int i = 0; i < 7; ++i) { if (s[8 + i] != '0' && s[8 + i] != '1') return 0; j->days[i] = s[8 + i]; }
    for (s += 16; *s && *s != ' ' && k < 7; ++s) j->kind[k++] = *s;
    if (*s == ' ') str_copy(j->text, s + 1, sizeof(j->text));
    return j->minute >= 0 && j->minute < 1440 && (!strcmp(j->kind, "backup") || !strcmp(j->kind, "clean") || !strcmp(j->kind, "log") || (!strcmp(j->kind, "ask") && j->text[0]));
}

static const char* plan_name(const PLAN* j) { return !strcmp(j->kind, "backup") ? "백업" : !strcmp(j->kind, "clean") ? "디스크 정리" : !strcmp(j->kind, "log") ? "오류 점검" : "AI에게 부탁"; }

static void plan_text(const PLAN* j, char* out, int cap)
{
    static const char* const day[] = { "일", "월", "화", "수", "목", "금", "토" };
    char d[40] = "";
    int n = 0;
    for (int i = 0; i < 7; ++i) if (j->days[i] == '1') { str_copy(d + strlen(d), day[i], 8); ++n; }
    snprintf(out, (QWORD)cap, "%02d:%02d  %s  %s%s%.200s", j->minute / 60, j->minute % 60, n == 7 ? "매일" : n ? d : "(요일 없음)", plan_name(j), j->text[0] ? ": " : "", j->text);
}

#define PLAN_MAX 30
static PLAN g_plan[PLAN_MAX];
static int  g_plans;

static void plans_load(void)
{
    char p[PATH_CAP], line[700];
    DWORD n = 0;
    g_plans = 0;
    snprintf(p, sizeof(p), "%sjobs.txt", g_home);
    char* s = (char*)file_load(p, 65536, &n);
    for (DWORD i = 0; s && i < n && g_plans < PLAN_MAX; )
    {
        int k = 0;
        while (i < n && s[i] != '\n') { if (s[i] != '\r' && k < (int)sizeof(line) - 1) line[k++] = s[i]; ++i; }
        ++i; line[k] = 0;
        if (!plan_parse(line, &g_plan[g_plans])) memset(&g_plan[g_plans], 0, sizeof(PLAN));     /* the line numbers count for the kernel */
        ++g_plans;
    }
    if (s) free(s);
}

static int plans_save(void)
{
    char p[PATH_CAP], t[700];
    BUF b = {0, 0, 0, 0};
    snprintf(p, sizeof(p), "%sjobs.txt", g_home);
    for (int i = 0; i < g_plans; ++i)
    {
        PLAN* j = &g_plan[i];
        if (!j->kind[0]) continue;
        snprintf(t, sizeof(t), "%d %02d:%02d %s %s%s%s\n", j->on, j->minute / 60, j->minute % 60, j->days, j->kind, j->text[0] ? " " : "", j->text);
        buf_str(&b, t);
    }
    int ok = !b.bad && file_save(p, b.n ? b.p : "", (DWORD)b.n);
    buf_free(&b);
    return ok;
}

/* ------------------------------------------------------------------- tools */
#define T(name, text, props, req) "{\"name\":\"" name "\",\"description\":\"" text "\",\"eager_input_streaming\":true,\"input_schema\":{\"type\":\"object\",\"properties\":{" props "},\"required\":[" req "],\"additionalProperties\":false}}"
#define P_STR(name, text) "\"" name "\":{\"type\":\"string\",\"description\":\"" text "\"}"
#define P_INT(name, text) "\"" name "\":{\"type\":\"integer\",\"description\":\"" text "\"}"
#define P_LIST(name, text) "\"" name "\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"" text "\"}"
static const char TOOLS[] = "["
    T("list_folder", "Names, sizes and kinds of what is in a folder.", P_STR("path", "Folder, for example D:/WinApps/"), "\"path\"") ","
    T("read_file", "Reads a text file, at most 60000 bytes at once.", P_STR("path", "Full path") "," P_INT("offset", "Byte to start at; 0 when left out"), "\"path\"") ","
    T("write_file", "Writes a whole text file (UTF-8); makes missing folders. The old content is kept so that the user can take the change back.", P_STR("path", "Full path inside of an allowed folder") "," P_STR("content", "The whole new content"), "\"path\",\"content\"") ","
    T("edit_file", "Replaces one piece of a text file. old_text must occur exactly once.", P_STR("path", "Full path inside of an allowed folder") "," P_STR("old_text", "Exact text to replace") "," P_STR("new_text", "What takes its place"), "\"path\",\"old_text\",\"new_text\"") ","
    T("delete_files", "Deletes files. Copies are kept so that the user can take it back.", P_LIST("paths", "Full paths inside of the allowed folders"), "\"paths\"") ","
    T("read_log", "The end of the system log of JG OS (crashes, failed starts, devices).", P_STR("kind", "errors: only failures. all: every line"), "\"kind\"") ","
    T("system_info", "CPU, memory, uptime and drives with their free space.", "", "") ","
    T("build_app", "Compiles C sources with TinyCC into a program (.exe) or a driver (.sys) for JG OS. Returns the messages of the compiler. With WinMain it becomes a window program.", P_LIST("sources", "The .c files") "," P_STR("output", "The .exe or .sys to make, inside of an allowed folder"), "\"sources\",\"output\"") ","
    T("run_app", "Starts a program and returns what it printed and how it ended. There is no keyboard input. A window program stays open.", P_STR("path", "The .exe") "," P_STR("arguments", "Command line, at most 200 bytes") "," P_INT("seconds", "A program without a window is ended after this time; 1 to 60, normally 15"), "\"path\"") ","
    T("list_devices", "The devices of this computer with hardware ID, PCI place, driver, and what is wrong with those that do not work.", "", "") ","
    T("install_driver", "Installs a driver: copies the .inf and the files that it names to WinApps/Drivers and starts the driver at once. An older version of it is stopped and replaced. Returns the result, the state of the devices and the new lines of the log.", P_STR("inf", "The .inf; its .sys lies in the same folder"), "\"inf\"") ","
    T("driver_control", "Turns an installed driver file on or off, or removes it.", P_STR("action", "enable, disable or remove") "," P_STR("inf", "The .inf in WinApps/Drivers, as list_devices shows it"), "\"action\",\"inf\"") ","
    T("find_junk", "Finds files that can be removed: temporary files of programs and what is in the waste baskets. Removes nothing; the user does that in the tab for the disk.", "", "") ","
    T("start_backup", "Starts the backup program with the folders that the user has set there.", "", "") ","
    T("plan_job", "Adds a job that runs at a set time. The user is asked again each time before it runs.", P_STR("time", "HH:MM, 24 hours") "," P_STR("days", "Seven digits 0 or 1 from Sunday to Saturday, 1111111 is every day") "," P_STR("kind", "backup, clean, log (look for errors) or ask") "," P_STR("text", "For ask: what the AI is asked then"), "\"time\",\"days\",\"kind\"")
    "]";

static void t_list(JV in, BUF* out, int* ok)
{
    char p[PATH_CAP], q[PATH_CAP + 8], t[400];
    BUF d = {0, 0, 0, 0};
    FINDDATA f;
    int n = 0;
    if (!path_of(in, "path", 0, p, out)) return;
    if (p[strlen(p) - 1] != '/') str_copy(p + strlen(p), "/", 2);
    snprintf(t, sizeof(t), "폴더의 파일 이름을 봅니다.\n\n%s\n\n이름과 크기가 AI 서버로 갑니다.", p);
    buf_str(&d, t);
    if (allowed("폴더 보기", p, &d, out))
    {
        snprintf(q, sizeof(q), "%s*", p);
        HANDLE h = FindFirstFileA(q, &f);
        if (h == INVALID_HANDLE_VALUE) buf_str(out, is_folder(p) ? "(비어 있음)" : "폴더가 없습니다.");
        else
        {
            do
            {
                if (!strcmp(f.name, ".") || !strcmp(f.name, "..")) continue;
                if (++n > 500) { buf_str(out, "... (500개까지만)\n"); break; }
                buf_str(out, f.name);
                if (f.attributes & FILE_ATTRIBUTE_DIRECTORY) buf_str(out, "/\n");
                else { snprintf(t, sizeof(t), "  %lld\n", (long long)((QWORD)f.sizeHigh << 32 | f.sizeLow)); buf_str(out, t); }
            } while (FindNextFileA(h, &f));
            FindClose(h);
            *ok = 1;
        }
    }
    buf_free(&d);
}

static void t_read(JV in, BUF* out, int* ok)
{
    char p[PATH_CAP], t[500];
    BUF d = {0, 0, 0, 0};
    DWORD n = 0;
    long long from = js_num(in, "offset", 0);
    if (!path_of(in, "path", 0, p, out)) return;
    snprintf(t, sizeof(t), "파일을 읽습니다.\n\n%s\n\n내용이 AI 서버로 갑니다. 개인 정보가 들어 있으면 거절하세요.", p);
    buf_str(&d, t);
    if (allowed("파일 읽기", p, &d, out))
    {
        char* s = (char*)file_load(p, 8 * 1024 * 1024, &n);
        if (!s) buf_str(out, "읽을 수 없습니다(없는 파일이거나 8MB보다 큽니다).");
        else if (from < 0 || from > (long long)n) buf_str(out, "offset이 파일보다 큽니다.");
        else
        {
            int len = (int)((long long)n - from), text = 1;
            const char* q = s + from;
            if (len > READ_MAX) { len = READ_MAX; while (len > READ_MAX - 4000 && q[len - 1] != '\n') --len; }
            for (int i = 0; i < len; ++i) if (!q[i]) text = 0;
            if (!text) buf_str(out, "글자로 된 파일이 아닙니다.");
            else
            {
                snprintf(t, sizeof(t), "[%u바이트 가운데 %lld부터 %d바이트]\n", n, from, len);
                if (from || len < (int)n) buf_str(out, t);
                buf_add(out, q, len);
                *ok = 1;
            }
        }
        if (s) free(s);
    }
    buf_free(&d);
}

static int put_file(const char* p, const char* s, int n, BUF* out)
{
    if (is_folder(p)) { buf_str(out, "폴더와 이름이 같습니다."); return 0; }
    make_folders(p);
    if (!undo_keep(p, 'W')) { buf_str(out, "되돌리기용 복사본을 만들지 못해서 바꾸지 않았습니다."); return 0; }
    if (!file_save(p, s, (DWORD)n)) { buf_str(out, "쓰지 못했습니다(남은 공간이나 쓰기 금지를 확인하세요)."); return 0; }
    buf_str(out, "썼습니다: "); buf_str(out, p);
    return 1;
}

static void t_write(JV in, BUF* out, int* ok)
{
    char p[PATH_CAP], t[400];
    BUF c = {0, 0, 0, 0}, d = {0, 0, 0, 0};
    JV v = js_get(in, "content");
    if (!path_of(in, "path", 1, p, out)) return;
    if (!js_is_str(v)) { buf_str(out, "content가 없습니다."); return; }
    js_text(v, &c);
    snprintf(t, sizeof(t), "%s\n%s\n\n--- 새 내용 (%d바이트) ---\n", GetFileAttributesA(p) == NOT_FOUND ? "새 파일을 만듭니다." : "이미 있는 파일의 내용을 모두 바꿉니다. (되돌릴 수 있습니다)", p, c.n);
    buf_str(&d, t);
    if (c.n) buf_add(&d, c.p, c.n);
    if (c.bad) buf_str(out, "내용이 너무 깁니다.");
    else if (allowed("파일 쓰기", p, &d, out)) *ok = put_file(p, c.n ? c.p : "", c.n, out);
    buf_free(&c); buf_free(&d);
}

static void t_edit(JV in, BUF* out, int* ok)
{
    char p[PATH_CAP], t[400];
    BUF a = {0, 0, 0, 0}, b = {0, 0, 0, 0}, d = {0, 0, 0, 0}, r = {0, 0, 0, 0};
    DWORD n = 0;
    int at = -1, hits = 0;
    if (!path_of(in, "path", 1, p, out)) return;
    js_text(js_get(in, "old_text"), &a);
    js_text(js_get(in, "new_text"), &b);
    char* s = (char*)file_load(p, 8 * 1024 * 1024, &n);
    if (!s) buf_str(out, "파일을 읽을 수 없습니다.");
    else if (!a.n || a.bad || b.bad) buf_str(out, "old_text가 비어 있습니다.");
    else
    {
        for (int i = 0; i + a.n <= (int)n; ++i) if (s[i] == a.p[0] && !memcmp(s + i, a.p, (QWORD)a.n)) { if (!hits++) at = i; }
        if (hits != 1) buf_str(out, hits ? "old_text가 여러 번 나옵니다. 앞뒤를 더 넣어 하나로 정하세요." : "old_text가 파일에 없습니다. 파일을 다시 읽어 보세요.");
        else
        {
            snprintf(t, sizeof(t), "파일의 한 곳을 고칩니다. (되돌릴 수 있습니다)\n%s\n\n--- 지울 글 ---\n", p);
            buf_str(&d, t); buf_add(&d, a.p, a.n);
            buf_str(&d, "\n\n--- 넣을 글 ---\n"); if (b.n) buf_add(&d, b.p, b.n);
            buf_add(&r, s, at); if (b.n) buf_add(&r, b.p, b.n); buf_add(&r, s + at + a.n, (int)n - at - a.n);
            if (r.bad) buf_str(out, "메모리가 부족합니다.");
            else if (allowed("파일 고치기", p, &d, out)) *ok = put_file(p, r.p, r.n, out);
        }
    }
    if (s) free(s);
    buf_free(&a); buf_free(&b); buf_free(&d); buf_free(&r);
}

static void t_delete(JV in, BUF* out, int* ok)
{
    char raw[PATH_CAP], p[PATH_CAP];
    BUF d = {0, 0, 0, 0};
    JV list = js_get(in, "paths"), v;
    int n = 0;
    buf_str(&d, "아래 파일을 지웁니다. (되돌릴 수 있습니다)\n\n");
    int head = d.n;
    for (; (v = js_at(list, n, 0)).n; ++n)
    {
        BUF s = {0, 0, 0, 0};
        js_text(v, &s);
        int good = s.n && s.n < PATH_CAP && path_clean(s.p, p) && path_writable(p) && GetFileAttributesA(p) != NOT_FOUND && !is_folder(p);
        if (!good) { buf_str(out, "지울 수 없는 경로가 있습니다(없는 파일, 폴더, 허용하지 않은 곳): "); if (s.n) buf_str(out, s.p); buf_free(&s); buf_free(&d); return; }
        buf_str(&d, p); buf_ch(&d, '\n');
        buf_free(&s);
    }
    char names[300];
    for (int i = 0, k = 0; ; ++i) { char c = i < d.n && k < (int)sizeof(names) - 1 ? d.p[i] : 0; if (i < head) continue; names[k] = c == '\n' ? ' ' : c; if (!c) break; ++k; }
    if (!n) buf_str(out, "paths가 비어 있습니다.");
    else if (allowed("파일 지우기", names, &d, out))
    {
        *ok = 1;
        for (int i = 0; i < n; ++i)
        {
            BUF s = {0, 0, 0, 0};
            js_text(js_at(list, i, 0), &s);
            str_copy(raw, s.n ? s.p : "", sizeof(raw));
            buf_free(&s);
            if (!path_clean(raw, p)) continue;
            int done = undo_keep(p, 'D') && DeleteFileA(p);
            if (!done) *ok = 0;
            buf_str(out, done ? "지움: " : "지우지 못함: "); buf_str(out, p); buf_ch(out, '\n');
        }
    }
    buf_free(&d);
}

static void t_log(JV in, BUF* out, int* ok)
{
    BUF d = {0, 0, 0, 0}, s = {0, 0, 0, 0};
    int errors = !js_is(in, "kind", "all");
    log_read(&s, errors);
    buf_str(&d, "시스템 기록에서 아래 내용을 AI 서버로 보냅니다.\n\n");
    buf_str(&d, s.n ? s.p : errors ? "(오류 기록 없음)" : "(기록 없음)");
    if (allowed(errors ? "오류 기록 보내기" : "시스템 기록 보내기", "", &d, out)) { buf_str(out, s.n ? s.p : "(없음)"); *ok = 1; }
    buf_free(&d); buf_free(&s);
}

static void t_system(BUF* out, int* ok)
{
    BUF d = {0, 0, 0, 0}, s = {0, 0, 0, 0};
    system_text(&s);
    buf_str(&d, "아래 컴퓨터 상태를 AI 서버로 보냅니다.\n\n");
    if (s.n) buf_add(&d, s.p, s.n);
    if (allowed("컴퓨터 상태 보내기", "", &d, out)) { buf_str(out, s.n ? s.p : ""); *ok = 1; }
    buf_free(&d); buf_free(&s);
}

static void run_result(int r, DWORD code, const char* said, BUF* out)
{
    char t[200];
    int n = (int)strlen(said), from = 0;
    if (r == 0) snprintf(t, sizeof(t), "[실행하지 못했습니다]\n");
    else if (r == 1) snprintf(t, sizeof(t), "[끝남, 종료 번호 %d]\n", (int)code);
    else if (r == 2) snprintf(t, sizeof(t), "[창을 띄우고 실행 중입니다]\n");
    else if (r == 3) snprintf(t, sizeof(t), "[정한 시간 안에 끝나지 않아 끝냈습니다]\n");
    else snprintf(t, sizeof(t), "[오류로 멈췄습니다]\n");
    buf_str(out, t);
    if (n > 20000) { from = n - 20000; while (from < n && ((BYTE)said[from] & 0xC0) == 0x80) ++from; buf_str(out, "(앞부분 생략)\n"); }
    buf_add(out, said + from, n - from);
}

static void t_build(JV in, BUF* out, int* ok)
{
    char exe[PATH_CAP], p[PATH_CAP], q[PATH_CAP], arg[PATH_CAP + 4];
    BUF d = {0, 0, 0, 0}, list = {0, 0, 0, 0};
    JV src = js_get(in, "sources"), v;
    DWORD code = 0;
    int n = 0;
    if (!path_of(in, "output", 1, exe, out)) return;
    int driver = ends_with(exe, ".sys");
    if (!driver && !ends_with(exe, ".exe")) { buf_str(out, "output은 .exe나 .sys여야 합니다."); return; }
    buf_str(&d, driver ? "C 소스로 드라이버 파일을 만듭니다.\n\n소스:\n" : "C 소스로 프로그램을 만듭니다.\n\n소스:\n");
    for (; (v = js_at(src, n, 0)).n; ++n)
    {
        BUF s = {0, 0, 0, 0};
        js_text(v, &s);
        int good = s.n && s.n < PATH_CAP && path_clean(s.p, p) && !path_secret(p) && (ends_with(p, ".c") || ends_with(p, ".s")) && GetFileAttributesA(p) != NOT_FOUND;
        buf_free(&s);
        if (!good) { buf_str(out, "sources에 없는 파일이거나 .c가 아닌 것이 있습니다."); buf_free(&d); buf_free(&list); return; }
        buf_str(&d, "  "); buf_str(&d, p); buf_ch(&d, '\n');
        buf_ch(&list, '"'); buf_str(&list, p); buf_str(&list, "\"\n");
    }
    buf_str(&d, "\n만들 파일:\n  "); buf_str(&d, exe); buf_str(&d, driver ? "\n\n만들기만 하고 설치하지는 않습니다." : "\n\n만들기만 하고 실행하지는 않습니다.");
    buf_str(&list, "-o\n\""); buf_str(&list, exe); buf_str(&list, driver ? "\"\n-Wall\n-Wl,-subsystem=native\n" : "\"\n-Wall\n");
    snprintf(q, sizeof(q), "%stcc/tcc.exe", g_apps);
    snprintf(p, sizeof(p), "%sbuild.txt", g_home);
    if (!n) buf_str(out, "sources가 비어 있습니다.");
    else if (GetFileAttributesA(q) == NOT_FOUND) buf_str(out, "컴파일러(WinApps/tcc)가 이 디스크에 없습니다.");
    else if (allowed(driver ? "드라이버 만들기" : "프로그램 만들기", exe, &d, out))
    {
        char* said = (char*)malloc(65536);
        make_folders(exe);
        if (!said || list.bad || !file_save(p, list.p, (DWORD)list.n) || !undo_keep(exe, 'W')) buf_str(out, "준비하지 못했습니다.");
        else
        {
            snprintf(arg, sizeof(arg), "@%s", p);
            int r = JG_RunCapture(q, arg, said, 65536, 60000, &code);
            *ok = r == 1 && !code;
            if (*ok) { buf_str(out, "만들었습니다: "); buf_str(out, exe); buf_ch(out, '\n'); buf_str(out, said); }
            else run_result(r, code, said, out);
        }
        if (said) free(said);
        DeleteFileA(p);
    }
    buf_free(&d); buf_free(&list);
}

static void t_run(JV in, BUF* out, int* ok)
{
    char p[PATH_CAP], arg[241] = "";
    BUF d = {0, 0, 0, 0};
    long long sec = js_num(in, "seconds", 15);
    DWORD code = 0;
    if (!path_of(in, "path", 0, p, out)) return;
    if (!ends_with(p, ".exe") || GetFileAttributesA(p) == NOT_FOUND) { buf_str(out, "실행 파일이 없습니다."); return; }
    if (js_get(in, "arguments").n && !js_copy(in, "arguments", arg, sizeof(arg))) { buf_str(out, "arguments가 너무 깁니다."); return; }
    if (sec < 1) sec = 1;
    if (sec > 60) sec = 60;
    buf_str(&d, "프로그램을 실행합니다.\n\n"); buf_str(&d, p);
    if (arg[0]) { buf_str(&d, "\n\n명령줄: "); buf_str(&d, arg); }
    buf_str(&d, "\n\n주의: JG OS의 프로그램은 모든 파일과 메모리에 손댈 수 있습니다. 잘못 만든 프로그램은 컴퓨터를 멈출 수 있고, "
                "실행 중에 한 일은 되돌리기로 돌아오지 않습니다. 하던 작업을 저장한 뒤 승인하세요.\n프로그램이 쓴 글은 AI 서버로 갑니다.");
    if (allowed("프로그램 실행", p, &d, out))
    {
        char* said = (char*)malloc(65536);
        if (said) { int r = JG_RunCapture(p, arg, said, 65536, (DWORD)sec * 1000, &code); run_result(r, code, said, out); *ok = r == 1 || r == 2; free(said); }
    }
    buf_free(&d);
}

/* ----------------------------------------------------------------- drivers */
#define DEV_MAX 128

/* file: only the devices of this .inf */
static int devices_text(BUF* b, const char* file)
{
    static const char* const state[] = { "드라이버 없음", "커널의 드라이버로 동작", "드라이버 파일로 동작", "프로그램이 사용", "드라이버가 필요 없음", "문제 있음", "시작을 기다림" };
    HWDEV* v = (HWDEV*)malloc(DEV_MAX * sizeof(HWDEV));
    char t[1000];
    int n = v ? JG_EnumHardwareDevicesEx(v, DEV_MAX, sizeof(HWDEV)) : 0, count = 0;
    for (int i = 0; i < n; ++i)
    {
        HWDEV* d = &v[i];
        if (file && !same_ci(base_name(d->infPath), base_name(file))) continue;
        ++count;
        snprintf(t, sizeof(t), "%s\n  %s, class %02X.%02X.%02X, %s", d->hwId, d->devDesc, d->classCode, d->subclassCode, d->progIf, d->state < 7 ? state[d->state] : "?");
        buf_str(b, t);
        if (d->busType == 1) { snprintf(t, sizeof(t), ", PCI %d:%d.%d", d->bus, d->slot, d->func); buf_str(b, t); }
        if (d->kernelDriver[0]) { snprintf(t, sizeof(t), ", 커널 %s", d->kernelDriver); buf_str(b, t); }
        if (d->infPath[0]) { snprintf(t, sizeof(t), "\n  %s (%s)", d->infPath, d->sysName); buf_str(b, t); }
        if (d->problem) { snprintf(t, sizeof(t), "\n  Code %d, status %08X, %s", (int)d->problem, d->ntStatus, d->detail); buf_str(b, t); }
        buf_ch(b, '\n');
    }
    if (v) free(v);
    return count;
}

/* The number of a line of the log: "[#00015 T:..." */
static int log_number(const char* s) { return s[0] == '[' && s[1] == '#' ? num_of(s + 2) : -1; }

/* What drivers wrote to the log after line from. b 0: only tells the number of the last line */
static int log_drivers(int from, BUF* b)
{
    char* s = (char*)malloc(LOG_CAP + 1);
    DWORD n = 0;
    int last = from;
    if (!s) return from;
    if (!JG_ReadDebugLog(s, LOG_CAP, &n)) n = 0;
    if (n > LOG_CAP) n = LOG_CAP;
    s[n] = 0;
    for (char *p = s, *e; p < s + n; p = e + 1)
    {
        e = p;
        while (e < s + n && *e != '\n') ++e;
        int k = log_number(p), len = (int)(e - p);
        if (k <= from) continue;
        last = k;
        while (len && (p[len - 1] == '\r' || !p[len - 1])) --len;
        if (b && (has(p, e, "[DRIVER]") || has(p, e, "[CRASH]") || has(p, e, "MISSING"))) { buf_add(b, p, len); buf_ch(b, '\n'); }
    }
    free(s);
    return last;
}

static void t_devices(BUF* out, int* ok)
{
    BUF d = {0, 0, 0, 0}, s = {0, 0, 0, 0};
    devices_text(&s, 0);
    buf_str(&d, "이 컴퓨터의 장치 목록을 AI 서버로 보냅니다.\n\n");
    if (s.n) buf_add(&d, s.p, s.n);
    if (allowed("장치 목록 보내기", "", &d, out)) { buf_str(out, s.n ? s.p : "(없음)"); *ok = 1; }
    buf_free(&d); buf_free(&s);
}

/* What the installation or the change of a driver has led to */
static void driver_result(const char* inf, const char* message, int from, BUF* out)
{
    buf_str(out, message); buf_ch(out, '\n');
    Sleep(1500);                                        /* the threads of the driver write their lines */
    if (!devices_text(out, inf)) buf_str(out, "(이 드라이버를 쓰는 장치가 없습니다)\n");
    buf_str(out, "\n시스템 기록:\n");
    log_drivers(from, out);
}

static void t_install(JV in, BUF* out, int* ok)
{
    char p[PATH_CAP], message[256] = "";
    BUF d = {0, 0, 0, 0};
    DWORD n = 0;
    if (!path_of(in, "inf", 0, p, out)) return;
    if (!ends_with(p, ".inf")) { buf_str(out, "inf는 .inf 파일이어야 합니다."); return; }
    char* s = (char*)file_load(p, 1024 * 1024, &n);
    if (!s) { buf_str(out, ".inf 파일을 읽을 수 없습니다."); return; }
    buf_str(&d, "드라이버를 설치하고 바로 시작합니다.\n\n"); buf_str(&d, p);
    buf_str(&d, "\n\n주의: 드라이버는 커널과 같은 권한으로 장치를 직접 다룹니다. 잘못 만든 드라이버는 화면이 꺼지거나 컴퓨터가 멈출 수 있습니다. 하던 작업을 저장한 뒤 승인하세요.\n"
                "멈추면 전원 버튼을 길게 눌러 껐다가 켜세요. 시작하다가 컴퓨터를 멈춘 드라이버는 다음 부팅부터 쓰지 않습니다.\n"
                "결과와 드라이버가 남긴 기록은 AI 서버로 갑니다.\n\n--- .inf의 내용 ---\n");
    for (DWORD i = 0; i < n; ++i) if (s[i] && s[i] != '\r') buf_ch(&d, s[i]);
    free(s);
    if (allowed("드라이버 설치", p, &d, out))
    {
        int from = log_drivers(-1, 0);
        *ok = JG_InstallDriver(p, message, sizeof(message));
        message[sizeof(message) - 1] = 0;
        driver_result(p, message, from, out);
    }
    buf_free(&d);
}

static void t_driver(JV in, BUF* out, int* ok)
{
    static const char* const action[] = { "enable", "disable", "remove" }, *const title[] = { "드라이버 켜기", "드라이버 끄기", "드라이버 지우기" };
    char p[PATH_CAP], message[256] = "";
    BUF d = {0, 0, 0, 0};
    int op = 0;
    if (!path_of(in, "inf", 0, p, out)) return;
    while (op < 3 && !js_is(in, "action", action[op])) ++op;
    if (op == 3) { buf_str(out, "action은 enable, disable, remove 가운데 하나입니다."); return; }
    buf_str(&d, op == 0 ? "꺼 둔 드라이버를 다시 씁니다.\n\n" : op == 1 ? "드라이버를 멈추고, 켤 때까지 쓰지 않습니다. 파일은 남습니다.\n\n" : "드라이버를 멈추고 WinApps/Drivers에서 파일을 지웁니다. 되돌리기로는 돌아오지 않습니다.\n\n");
    buf_str(&d, p);
    if (op) buf_str(&d, "\n\n그 장치는 커널에 드라이버가 있으면 그것으로 돌아가고, 없으면 동작하지 않습니다.");
    if (allowed(title[op], p, &d, out))
    {
        int from = log_drivers(-1, 0);
        *ok = JG_DriverControl(op + 1, p, message, sizeof(message));
        message[sizeof(message) - 1] = 0;
        driver_result(p, message, from, out);
    }
    buf_free(&d);
}

static void t_junk(BUF* out, int* ok)
{
    BUF d = {0, 0, 0, 0};
    char t[60];
    buf_str(&d, "모든 드라이브에서 임시 파일(.tmp)과 휴지통의 파일을 찾습니다. 지우지는 않습니다.\n\n파일 이름과 크기가 AI 서버로 갑니다.");
    if (allowed("정리할 파일 찾기", "", &d, out))
    {
        junk_find();
        for (int i = 0; i < g_junks; ++i) { size_text(g_junk[i].size, t, sizeof(t)); buf_str(out, g_junk[i].path); buf_str(out, "  "); buf_str(out, t); buf_ch(out, '\n'); }
        if (!g_junks) buf_str(out, "정리할 것이 없습니다.");
        *ok = 1;
    }
    buf_free(&d);
}

DLLIMP HANDLE ShellExecuteA(HWND w, const char* op, const char* file, const char* args, const char* dir, int show);
static int backup_start(void)
{
    char p[PATH_CAP];
    snprintf(p, sizeof(p), "%sbackup/backup.exe", g_apps);
    return GetFileAttributesA(p) != NOT_FOUND && (long long)ShellExecuteA(0, "open", p, "--go", 0, 1) > 32;
}

static void t_backup(BUF* out, int* ok)
{
    BUF d = {0, 0, 0, 0};
    buf_str(&d, "백업 앱을 열고, 거기에 정해 둔 폴더로 백업을 시작합니다.\n새 파일과 바뀐 파일만 복사하고, 아무것도 지우지 않습니다.");
    if (allowed("백업 시작", "", &d, out)) { *ok = backup_start(); buf_str(out, *ok ? "백업 앱을 시작했습니다. 결과는 그 창에 나옵니다." : "백업 앱을 시작하지 못했습니다."); }
    buf_free(&d);
}

static void t_plan(JV in, BUF* out, int* ok)
{
    char time[8], days[10], kind[10], text[600], line[700];
    PLAN j;
    BUF d = {0, 0, 0, 0};
    js_copy(in, "time", time, sizeof(time)); js_copy(in, "days", days, sizeof(days));
    js_copy(in, "kind", kind, sizeof(kind)); js_copy(in, "text", text, sizeof(text));
    for (char* c = text; *c; ++c) if (*c == '\n' || *c == '\r') *c = ' ';
    snprintf(line, sizeof(line), "1 %s %s %s%s%s", time, days, kind, text[0] ? " " : "", text);
    if (strlen(time) != 5 || strlen(days) != 7 || !plan_parse(line, &j)) { buf_str(out, "시각, 요일이나 종류가 올바르지 않습니다."); return; }
    plan_text(&j, line, sizeof(line));
    buf_str(&d, "예약 작업을 추가합니다.\n\n"); buf_str(&d, line);
    buf_str(&d, "\n\n시간이 되면 다시 한 번 묻고, 승인해야 진행합니다. '관리 > 예약 작업'에서 지울 수 있습니다.");
    if (allowed("예약 작업 추가", line, &d, out))
    {
        plans_load();
        if (g_plans == PLAN_MAX) buf_str(out, "예약은 30개까지입니다.");
        else { g_plan[g_plans++] = j; *ok = plans_save(); buf_str(out, *ok ? "추가했습니다." : "저장하지 못했습니다."); }
    }
    buf_free(&d);
}

/* One tool call. 1: it was done */
static int tool_run(const char* name, JV in, BUF* out)
{
    int ok = 0;
    if (!strcmp(name, "list_folder")) t_list(in, out, &ok);
    else if (!strcmp(name, "read_file")) t_read(in, out, &ok);
    else if (!strcmp(name, "write_file")) t_write(in, out, &ok);
    else if (!strcmp(name, "edit_file")) t_edit(in, out, &ok);
    else if (!strcmp(name, "delete_files")) t_delete(in, out, &ok);
    else if (!strcmp(name, "read_log")) t_log(in, out, &ok);
    else if (!strcmp(name, "system_info")) t_system(out, &ok);
    else if (!strcmp(name, "build_app")) t_build(in, out, &ok);
    else if (!strcmp(name, "run_app")) t_run(in, out, &ok);
    else if (!strcmp(name, "list_devices")) t_devices(out, &ok);
    else if (!strcmp(name, "install_driver")) t_install(in, out, &ok);
    else if (!strcmp(name, "driver_control")) t_driver(in, out, &ok);
    else if (!strcmp(name, "find_junk")) t_junk(out, &ok);
    else if (!strcmp(name, "start_backup")) t_backup(out, &ok);
    else if (!strcmp(name, "plan_job")) t_plan(in, out, &ok);
    else buf_str(out, "없는 도구입니다.");
    int k = (int)strlen(g_secret);
    if (k > 8 && out->n) for (int i = 0; i + k <= out->n; ++i) if (!memcmp(out->p + i, g_secret, (QWORD)k)) memset(out->p + i, '*', (QWORD)k);
    if (!out->n) buf_str(out, ok ? "(내용 없음)" : "하지 못했습니다.");
    return ok;
}
#endif
