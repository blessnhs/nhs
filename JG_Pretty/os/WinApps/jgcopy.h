/*
 * jgcopy.h - copies a folder with everything in it and reads every copy again to compare it. A file that cannot be read
 * is noted and the rest goes on. Used by backup.c and rescue.c. Include it once, after jgapp.h.
 */
#ifndef JGCOPY_H
#define JGCOPY_H

#ifndef COUNT
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#endif
#define LOG_MAX 4000
#define BLOCK   (1024 * 1024)

typedef struct { char letter; BYTE isUsb, readOnly, pad; char fsName[16], busName[16], devName[24]; QWORD sizeMB; } VOLUME;
DLLIMP int    JG_GetVolumes(VOLUME* out, int max, int rescan);
DLLIMP int    CopyFileA(const char* from, const char* to, int failIfExists);
DLLIMP int    CreateDirectoryA(const char* path, void* sec);
DLLIMP DWORD  GetFileAttributesA(const char* path);
DLLIMP DWORD  GetLastError(void);
DLLIMP void   Sleep(DWORD ms);
DLLIMP int    DeleteFileA(const char* path);
DLLIMP int    JG_ReserveFile(const char* path, QWORD size);
DLLIMP HANDLE JG_OpenUpdate(const char* path);
DLLIMP HANDLE CreateThread(void* sec, QWORD stack, DWORD (*fn)(void*), void* arg, DWORD flags, DWORD* id);

typedef struct { char* text; DWORD col; } LOGLINE;
typedef struct { char* name; QWORD size, time; } ITEM;
typedef struct { ITEM* v; int n, cap; } LIST;

static LOGLINE g_log[LOG_MAX];
static volatile int g_logs, g_stop, g_dry;
static volatile DWORD g_files, g_same, g_copied, g_newer, g_failed;
static volatile QWORD g_bytes;
static int     g_exact, g_force;                        /* compare files of the same size, overwrite newer files */
static int     g_quiet;                                 /* note only what went wrong */
static int     g_salvage;                               /* keep the readable part of a file on a bad disk */
static volatile DWORD g_partly;
static char    g_now[PATH_CAP];                         /* the file being copied */
static BYTE   *g_a, *g_b;

static void log_add(DWORD col, const char* what, const char* path)
{
    char s[PATH_CAP + 100];
    if (g_logs >= LOG_MAX || (g_quiet && col != COL_DANGER)) return;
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

#define SALVAGE_BAD 256                                 /* give up after 1 MB: every bad place can take seconds */

/* n bytes at pos, what cannot be read as zeros. Returns the number of bad 4 KB pieces, -1 after too many */
static int read_around(HANDLE h, QWORD pos, BYTE* out, DWORD n, int badAllowed)
{
    int high = (int)(pos >> 32), bad = 0;
    DWORD got = 0, step = n > 65536 ? 65536 : 4096;
    SetFilePointer(h, (int)(DWORD)pos, &high, 0);
    if (ReadFile(h, out, n, &got, 0) && got == n) return 0;
    if (n <= 4096) { memset(out, 0, n); return 1; }
    for (DWORD at = 0; at < n && !g_stop; at += step)
    {
        int k = read_around(h, pos + at, out + at, n - at < step ? n - at : step, badAllowed - bad);
        if (k < 0 || (bad += k) > badAllowed) return -1;
    }
    return bad;
}

/* Copies what can be read to "[일부] name". Returns the number of KB that are lost, 0 if it did not work */
static int salvage(const char* from, const char* to, QWORD size)
{
    char p[PATH_CAP];
    const char* name = base_name(to);
    int bad = 0, ok = 1;
    if (size <= 65536 || strlen(to) + 12 > PATH_CAP) return 0;
    snprintf(p, sizeof(p), "%.*s[일부] %s", (int)(name - to), to, name);
    HANDLE in = CreateFileA(from, GENERIC_READ, 1, 0, OPEN_EXISTING, 0, 0), out = INVALID_HANDLE_VALUE;
    if (in == INVALID_HANDLE_VALUE) return 0;
    if (JG_ReserveFile(p, size)) out = JG_OpenUpdate(p);
    if (out == INVALID_HANDLE_VALUE) ok = 0;
    for (QWORD pos = 0; ok && pos < size; pos += BLOCK)
    {
        DWORD n = size - pos < BLOCK ? (DWORD)(size - pos) : BLOCK, put = 0;
        int k = read_around(in, pos, g_a, n, SALVAGE_BAD - bad);
        bad += k;
        ok = k >= 0 && !g_stop && WriteFile(out, g_a, n, &put, 0) && put == n;
    }
    CloseHandle(in);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    if (!ok) DeleteFileA(p);
    return ok ? bad * 4 : 0;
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
        if (!CopyFileA(from, to, 0))
        {
            char t[80];
            int lost = g_salvage ? salvage(from, to, s->size) : 0;
            ++g_failed;
            if (lost) { ++g_partly; snprintf(t, sizeof(t), "일부만 꺼냄, %d KB를 읽지 못함", lost); }
            log_add(COL_DANGER, lost ? t : "복사 실패", from);
            return;
        }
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

static void copy_reset(int dry)
{
    for (int i = 0; i < g_logs; ++i) free(g_log[i].text);
    g_logs = 0; g_files = g_same = g_copied = g_newer = g_failed = g_partly = 0; g_bytes = 0; g_stop = 0; g_dry = dry;
}

/* Both paths end with /. Also makes the folders above the new one */
static void copy_tree(const char* from, const char* to)
{
    char p[PATH_CAP];
    int there = is_dir(to), ok = 1;
    g_a = (BYTE*)malloc(BLOCK); g_b = (BYTE*)malloc(BLOCK);
    if (!there && !g_dry)
        for (int i = 3; to[i]; ++i)
            if (to[i] == '/') { memcpy(p, to, (QWORD)i + 1); p[i + 1] = 0; if (!is_dir(p)) { p[i] = 0; ok = CreateDirectoryA(p, 0); } }
    if (!ok) { ++g_failed; log_add(COL_DANGER, "폴더를 만들지 못함", to); }
    else if (g_a && g_b) one_dir(from, to, 0, g_dry ? there : 1);
    else { ++g_failed; log_add(COL_DANGER, "메모리가 부족함", from); }
    if (g_a) free(g_a);
    if (g_b) free(g_b);
    g_a = g_b = 0;
}

#endif /* JGCOPY_H */
