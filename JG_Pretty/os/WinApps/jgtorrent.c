/*
 * jgtorrent.c - JG Torrent, a BitTorrent client in the manner of the small Windows ones: a list of torrents,
 * details below it, .torrent files and magnet links, file choice, speed limits, resume and seeding.
 *
 * This file is the window. torrent_core.h reads the formats, torrent_engine.h moves the data, torrent_net.h asks
 * trackers and DHT. The window copies what it shows while it holds the lock and draws afterwards.
 */
#include "utf8_euckr.h"
#include "jgapp.h"
#include "torrent_core.h"
#include "torrent_mse.h"
#include "torrent_engine.h"
#include "torrent_net.h"

typedef struct { char letter; BYTE isUsb; BYTE pad[2]; char fsName[16], busName[16], devName[24]; QWORD sizeMB; } VOLUME;
DLLIMP int JG_GetVolumes(VOLUME* out, int max, int rescan);
DLLIMP int JG_LaunchFile(const char* path, char* err, int cap);
DLLIMP int SetForegroundWindow(HWND w);
DLLIMP int GetDiskFreeSpaceExA(const char* dir, QWORD* avail, QWORD* total, QWORD* free);

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define WIN_W   984
#define WIN_H   640
#define BAR_H   42
#define SIDE_W  132
#define HEAD_H  24
#define ROW_H   22
#define LIST_Y  (BAR_H + HEAD_H)
#define TABS_Y  (g_h / 2 + 14)
#define NAME_W  (g_cols[0].w + g_w - (WIN_W - 4))      /* the names get what a wider window adds */
#define TAB_H   26
#define BODY_Y  (TABS_Y + TAB_H + 6)
#define STAT_H  24

enum { B_FILE = 1, B_MAGNET, B_START, B_STOP, B_REMOVE, B_CHECK, B_SET };
enum { D_NONE = 0, D_ADD, D_MAGNET, D_REMOVE, D_SET };
enum { X_OK = 100, X_CANCEL, X_FILES, X_ALL, X_NONE, X_PASTE, X_DHT, X_DRIVE = 120 };

typedef struct {
    int   id, state, errKind, run, hasInfo, seeds, peers, checking;
    char  name[NAME_CAP], err[128];
    QWORD size, left, down, up;
    DWORD rd, ru;
} ROW;

typedef struct { char s[2048]; int len, cur; } FIELD;
typedef struct { BYTE* data; DWORD len; int magnet; } INBOX;

static ROW   g_rows[T_MAX];
static int   g_rowCount, g_view[T_MAX], g_viewCount, g_sel, g_scroll, g_cat, g_tab, g_tabScroll, g_selFile = -1;
#define SET_Y (g_dy + g_dh - 134)        /* the switches of the settings */
static int   g_dlg, g_focus, g_closing, g_portOk, g_setDht, g_setNat, g_setCrypt;
static char  g_status[160];
static FIELD g_field[6];
static INBOX g_inbox[8]; static int g_inboxCount;

/* the torrent in the add window */
static BYTE* g_addFile; static DWORD g_addLen;
static BYTE* g_addWant;
static META  g_addMeta;
static int   g_addScroll;

static VOLUME g_vols[12]; static int g_volCount; static QWORD g_volFree[12];     /* ~0: not asked yet */

static const BUTTON g_bar[] = {
    {8, 7, 112, 28, B_FILE, "+ 토렌트 파일"}, {126, 7, 88, 28, B_MAGNET, "+ 마그넷"},
    {226, 7, 60, 28, B_START, "시작"}, {292, 7, 84, 28, B_STOP, "일시정지"}, {382, 7, 60, 28, B_REMOVE, "삭제"},
    {462, 7, 96, 28, B_CHECK, "다시 검사"}, {564, 7, 60, 28, B_SET, "설정"},
};
static const char* const g_cats[] = {"전체", "받는 중", "완료", "일시정지", "오류"};
static const char* const g_tabs[] = {"일반", "파일", "피어", "트래커", "속도"};

/* ------------------------------------------------------------------- texts */
static void size_text(QWORD n, char* out, int cap)
{
    static const char* const unit[] = {"B", "KB", "MB", "GB", "TB"};
    int u = 0;
    QWORD x = n * 10;
    if (n >> 60) { str_copy(out, "-", cap); return; }
    while (x >= 10240 && u < 4) { x = (x + 512) / 1024; ++u; }
    if (!u) snprintf(out, cap, "%llu B", n);
    else if (x >= 1000) snprintf(out, cap, "%llu %s", x / 10, unit[u]);
    else snprintf(out, cap, "%llu.%llu %s", x / 10, x % 10, unit[u]);
}

static void speed_text(DWORD bps, char* out, int cap)
{
    char s[32];
    if (!bps) { out[0] = 0; return; }
    size_text(bps, s, sizeof(s));
    snprintf(out, cap, "%s/s", s);
}

static void time_text(QWORD sec, char* out, int cap)
{
    if (sec >= 86400 * 100) str_copy(out, "-", cap);
    else if (sec >= 86400) snprintf(out, cap, "%llu일 %llu시간", sec / 86400, sec / 3600 % 24);
    else if (sec >= 3600) snprintf(out, cap, "%llu시간 %llu분", sec / 3600, sec / 60 % 60);
    else if (sec >= 60) snprintf(out, cap, "%llu분 %llu초", sec / 60, sec % 60);
    else snprintf(out, cap, "%llu초", sec);
}

static int permille(QWORD part, QWORD all)
{
    if (!all) return 1000;
    if (part >= all) return 1000;
    return (int)(all > ((QWORD)1 << 50) ? part / (all / 1000) : part * 1000 / all);
}

static const char* state_text(const ROW* r)
{
    switch (r->state)
    {
        case TS_CHECK: return "검사 중";
        case TS_META:  return "정보 찾는 중";
        case TS_ERROR: return r->errKind == ERR_CONFLICT ? "확인 필요" : "오류";
        case TS_RUN:   return r->left ? "받는 중" : "보내는 중";
    }
    if (r->checking) return "준비 중";
    return r->hasInfo && !r->left ? "완료" : "일시정지";
}

static DWORD state_color(const ROW* r)
{
    if (r->state == TS_ERROR) return COL_DANGER;
    if (r->state == TS_RUN) return r->left ? COL_ACCENT : COL_GOOD;
    return r->hasInfo && !r->left ? COL_GOOD : COL_MUTED;
}

static int number(const char* s) { int v = 0; while (*s >= '0' && *s <= '9' && v < 100000000) v = v * 10 + *s++ - '0'; return v; }

static void say(const char* s) { str_copy(g_status, s, sizeof(g_status)); }

/* ---------------------------------------------------------------- settings */
static void settings_path(char out[PATH_CAP]) { snprintf(out, PATH_CAP, "%ssettings.txt", g_dataDir); }

static void settings_fix(void)
{
    if (g_set.port < 1024 || g_set.port > 65535) g_set.port = 6881;
    if (g_set.maxPeers < 1) g_set.maxPeers = 1;
    if (g_set.maxPeers > P_MAX - 20) g_set.maxPeers = P_MAX - 20;
    if (g_set.slots < 1) g_set.slots = 1;
    if (g_set.slots > 50) g_set.slots = 50;
    if (g_set.crypt < 0 || g_set.crypt > 2) g_set.crypt = 1;
    if (g_set.maxDown > 1000000) g_set.maxDown = 0;
    if (g_set.maxUp > 1000000) g_set.maxUp = 0;
    if (g_set.ratio > 100000) g_set.ratio = 100000;
}

static void settings_load(void)
{
    char path[PATH_CAP];
    DWORD len;
    settings_path(path);
    char* s = (char*)file_load(path, 65536, &len);
    for (char* p = s; p && *p; )
    {
        char *key = p, *val = 0;
        while (*p && *p != '\n' && *p != '\r') { if (*p == '=' && !val) { *p = 0; val = p + 1; } ++p; }
        if (*p) *p++ = 0;
        if (!val) continue;
        struct { const char* name; int* at; } n[] = {
            {"port", &g_set.port}, {"maxdown", &g_set.maxDown}, {"maxup", &g_set.maxUp}, {"peers", &g_set.maxPeers},
            {"dht", &g_set.dht}, {"ratio", &g_set.ratio}, {"slots", &g_set.slots}, {"encrypt", &g_set.crypt}, {"upnp", &g_set.nat} };
        for (int i = 0; i < COUNT(n); ++i) if (same_text(key, n[i].name)) *n[i].at = number(val);
        if (same_text(key, "folder") && val[0] && val[1] == ':' && val[2] == '/') str_copy(g_set.dir, val, sizeof(g_set.dir));
        if (same_text(key, "bootstrap")) str_copy(g_set.bootstrap, val, sizeof(g_set.bootstrap));
    }
    if (s) free(s);
    settings_fix();
}

static void settings_save(void)
{
    char path[PATH_CAP], s[700];
    settings_path(path);
    int n = snprintf(s, sizeof(s), "port=%d\nmaxdown=%d\nmaxup=%d\npeers=%d\ndht=%d\nratio=%d\nslots=%d\nencrypt=%d\nupnp=%d\nfolder=%s\n", g_set.port,
                     g_set.maxDown, g_set.maxUp, g_set.maxPeers, g_set.dht, g_set.ratio, g_set.slots, g_set.crypt, g_set.nat, g_set.dir);
    if (g_set.bootstrap[0]) n += snprintf(s + n, sizeof(s) - n, "bootstrap=%s\n", g_set.bootstrap);
    if (!file_save(path, s, (DWORD)n)) say("설정을 저장하지 못했습니다.");
}

/* ------------------------------------------------------------ what is shown */
static ROW* row_of(int id) { for (int i = 0; i < g_rowCount; ++i) if (g_rows[i].id == id) return &g_rows[i]; return 0; }

static int in_cat(const ROW* r, int cat)
{
    switch (cat)
    {
        case 1: return r->state != TS_ERROR && r->run && (!r->hasInfo || r->left);
        case 2: return r->hasInfo && !r->left && r->state != TS_ERROR;
        case 3: return r->state != TS_ERROR && !r->run;
        case 4: return r->state == TS_ERROR;
    }
    return 1;
}

static void view_update(void)
{
    int found = 0;
    g_viewCount = 0;
    for (int i = 0; i < g_rowCount; ++i) if (in_cat(&g_rows[i], g_cat)) { found |= g_rows[i].id == g_sel; g_view[g_viewCount++] = i; }
    if (!found) { g_sel = g_viewCount ? g_rows[g_view[0]].id : 0; g_tabScroll = 0; g_selFile = -1; }
}

static void snapshot(void)
{
    lock();
    int n = 0;
    for (int i = 0; i < g_tCount; ++i)
    {
        TORRENT* t = g_t[i];
        if (t->state == TS_GONE) continue;
        ROW* r = &g_rows[n++];
        ROW old = *r;
        r->id = t->id; r->state = t->state; r->errKind = t->errKind; r->run = t->run;
        r->hasInfo = t->have != 0; r->checking = t->prep == 1;
        r->seeds = t->seeds; r->peers = t->peers;
        str_copy(r->name, t->name, NAME_CAP);
        str_copy(r->err, t->err, sizeof(r->err));
        r->size = t->wantSize; r->left = t->left; r->down = t->down; r->up = t->up;
        if (t->state == TS_CHECK && t->have) r->left = t->m.size - (QWORD)t->checkPos * t->m.pieceLen, r->size = t->m.size;
        if (t->state == TS_CHECK && r->left > r->size) r->left = 0;
        r->rd = t->state == TS_RUN || t->state == TS_META ? t->rd.bps : 0;
        r->ru = t->state == TS_RUN ? t->ru.bps : 0;
        if (old.id == r->id && old.state == TS_RUN && old.left && r->state == TS_RUN && !r->left && old.size == r->size)
        {
            snprintf(g_status, sizeof(g_status), "다 받았습니다: %s", r->name);
            JG_Notify(g_win, "다운로드 완료", r->name);
        }
    }
    g_rowCount = n;
    unlock();
    view_update();
}

static int list_rows(void) { return (TABS_Y - LIST_Y) / ROW_H; }
static int body_rows(void) { return (g_h - STAT_H - BODY_Y - HEAD_H) / 20; }

/* ----------------------------------------------------------------- drawing */
static void text_right(int right, int y, DWORD col, const char* s) { cv_text(right - text_width(s, (int)strlen(s)), y, col, s); }

static void progress(int x, int y, int w, int h, int pm, DWORD col)
{
    char s[16];
    cv_box(x, y, w, h, COL_PANEL, COL_BORDER);
    cv_fill(x + 1, y + 1, (w - 2) * pm / 1000, h - 2, col);
    snprintf(s, sizeof(s), "%d.%d%%", pm / 10, pm % 10);
    cv_center(x, y, w, h, pm > 560 ? COL_WHITE : COL_TEXT, s);
}

static const struct { const char* name; int w; } g_cols[] = {
    {"이름", 238}, {"크기", 80}, {"진행", 100}, {"상태", 90}, {"시드/피어", 86}, {"받기", 84}, {"보내기", 84}, {"비율", 84} };

static void draw_list(void)
{
    char s[64];
    int x = SIDE_W;
    cv_fill(SIDE_W, BAR_H, g_w - SIDE_W, TABS_Y - BAR_H, COL_PANEL);
    cv_fill(SIDE_W, BAR_H, g_w - SIDE_W, HEAD_H, COL_BG);
    for (int i = 0; i < COUNT(g_cols); x += i ? g_cols[i].w : NAME_W, ++i)
    {
        cv_text(x + 8, BAR_H + 4, COL_MUTED, g_cols[i].name);
        if (i) cv_fill(x, BAR_H + 4, 1, HEAD_H - 8, COL_BORDER);
    }
    if (g_scroll > g_viewCount - list_rows()) g_scroll = g_viewCount - list_rows();
    if (g_scroll < 0) g_scroll = 0;
    if (!g_viewCount)
        cv_center(SIDE_W, LIST_Y, g_w - SIDE_W, TABS_Y - LIST_Y, COL_MUTED,
                  g_rowCount ? "이 분류에는 토렌트가 없습니다." : "위의 버튼으로 토렌트 파일이나 마그넷 주소를 추가하세요.");
    for (int v = g_scroll; v < g_viewCount && v < g_scroll + list_rows(); ++v)
    {
        const ROW* r = &g_rows[g_view[v]];
        int y = LIST_Y + (v - g_scroll) * ROW_H, pm = r->hasInfo ? permille(r->size - r->left, r->size) : 0;
        if (r->id == g_sel) cv_fill(SIDE_W, y, g_w - SIDE_W, ROW_H, COL_SELECT);
        x = SIDE_W;
        cv_text_fit(x + 8, y + 3, NAME_W - 12, COL_TEXT, r->name); x += NAME_W;
        if (r->hasInfo) { size_text(r->size, s, sizeof(s)); text_right(x + g_cols[1].w - 8, y + 3, COL_TEXT, s); }
        x += g_cols[1].w;
        progress(x + 2, y + 2, g_cols[2].w - 6, ROW_H - 4, pm, state_color(r)); x += g_cols[2].w;
        cv_text_fit(x + 6, y + 3, g_cols[3].w - 6, state_color(r), state_text(r)); x += g_cols[3].w;
        snprintf(s, sizeof(s), "%d / %d", r->seeds, r->peers);
        text_right(x + g_cols[4].w - 12, y + 3, COL_TEXT, s); x += g_cols[4].w;
        speed_text(r->rd, s, sizeof(s)); text_right(x + g_cols[5].w - 4, y + 3, COL_TEXT, s); x += g_cols[5].w;
        speed_text(r->ru, s, sizeof(s)); text_right(x + g_cols[6].w - 4, y + 3, COL_TEXT, s); x += g_cols[6].w;
        QWORD ratio = r->size ? r->up * 100 / r->size : 0;
        snprintf(s, sizeof(s), "%llu.%02llu", ratio / 100, ratio % 100);
        text_right(x + g_cols[7].w - 16, y + 3, COL_TEXT, s);
    }
    if (g_viewCount > list_rows())
    {
        int h = TABS_Y - LIST_Y, k = h * list_rows() / g_viewCount;
        cv_fill(g_w - 6, LIST_Y + (h - k) * g_scroll / (g_viewCount - list_rows()), 4, k, COL_BORDER);
    }
}

static void line_item(int col, int row, const char* name, const char* val)
{
    int x = SIDE_W + 14 + col * 420, y = BODY_Y + 40 + row * 22;
    cv_text(x, y, COL_MUTED, name);
    cv_text_fit(x + 100, y, col ? 300 : 320, COL_TEXT, val);
}

static void draw_general(void)
{
    static BYTE map[800];
    char s[200], a[40], b[40], hash[41], dir[80], msg[128];
    DWORD pieces = 0, full = 0, plen = 0;
    int files = 0, cand = 0, priv = 0;
    ROW* r = row_of(g_sel);
    if (!r) return;
    lock();
    TORRENT* t = t_find(g_sel);
    if (!t) { unlock(); return; }
    hex_text(t->hash, hash);
    str_copy(dir, t->dir, sizeof(dir));
    str_copy(msg, t->err, sizeof(msg));
    cand = t->candCount;
    if (t->have)
    {
        pieces = t->m.pieces; full = t->fullCount; plen = t->m.pieceLen; files = t->m.fileCount; priv = t->m.isPrivate;
        for (int i = 0; i < 800; ++i)                       /* 0..4: how much of this part of the torrent is here */
        {
            DWORD from = (DWORD)((QWORD)i * pieces / 800), to = (DWORD)((QWORD)(i + 1) * pieces / 800), got = 0;
            if (to <= from) to = from + 1;
            for (DWORD k = from; k < to; ++k) got += t->have[k] & HV_FULL ? 1 : 0;
            map[i] = (BYTE)(got * 4 / (to - from));
        }
    }
    unlock();
    int bx = SIDE_W + 14, y = BODY_Y + 6;
    cv_box(bx, y, 802, 20, COL_PANEL, COL_BORDER);
    for (int i = 0; pieces && i < 800; )
    {
        int e = i;
        while (e < 800 && map[e] == map[i]) ++e;
        static const DWORD shade[] = {COL_PANEL, RGB_W32(219, 234, 254), RGB_W32(147, 197, 253), RGB_W32(96, 165, 250), COL_ACCENT};
        cv_fill(bx + 1 + i, y + 1, e - i, 18, shade[map[i]]);
        i = e;
    }
    line_item(0, 0, "이름", r->name);
    line_item(0, 1, "저장 위치", dir);
    size_text(r->size, a, sizeof(a));
    snprintf(s, sizeof(s), "%s, 파일 %d개%s", a, files, priv ? ", 비공개" : "");
    line_item(0, 2, "크기", pieces ? s : "토렌트 정보를 받으면 표시됩니다");
    size_text(plen, a, sizeof(a));
    snprintf(s, sizeof(s), "%u / %u (%s씩)", full, pieces, a);
    line_item(0, 3, "조각", pieces ? s : "-");
    line_item(0, 4, "해시", hash);
    snprintf(s, sizeof(s), "%s", state_text(r));
    line_item(1, 0, "상태", s);
    if (r->state == TS_RUN && r->left && r->rd) time_text(r->left / r->rd, s, sizeof(s)); else str_copy(s, "-", sizeof(s));
    line_item(1, 1, "남은 시간", s);
    size_text(r->down, a, sizeof(a)); size_text(r->up, b, sizeof(b));
    snprintf(s, sizeof(s), "%s / %s", a, b);
    line_item(1, 2, "받음/보냄", s);
    snprintf(s, sizeof(s), "연결 %d (시드 %d), 알고 있는 주소 %d", r->peers, r->seeds, cand);
    line_item(1, 3, "피어", s);
    cv_text_fit(SIDE_W + 14, BODY_Y + 40 + 5 * 22 + 6, 810, COL_DANGER, msg);
    if (r->state == TS_ERROR && r->errKind == ERR_CONFLICT)
        cv_text(SIDE_W + 14, BODY_Y + 40 + 6 * 22 + 6, COL_TEXT, "[시작]을 누르면 그 파일을 덮어쓸지 다시 묻습니다.");
}

/* Bytes of a file that are here; call with the lock held */
static QWORD file_have(const TORRENT* t, const TFILE* f)
{
    QWORD got = 0, end = f->offset + f->size;
    if (!f->size) return 0;
    for (DWORD i = (DWORD)(f->offset / t->m.pieceLen); i <= (end - 1) / t->m.pieceLen; ++i)
        if (t->have[i] & HV_FULL)
        {
            QWORD a = (QWORD)i * t->m.pieceLen, b = a + piece_size(&t->m, i);
            got += (b < end ? b : end) - (a > f->offset ? a : f->offset);
        }
    return got;
}

static void check_box(int x, int y, int on)
{
    cv_box(x, y, 14, 14, on ? COL_ACCENT : COL_PANEL, on ? COL_ACCENT : COL_MUTED);
    if (on) { cv_line(x + 3, y + 7, x + 6, y + 10, 2, COL_WHITE); cv_line(x + 6, y + 10, x + 11, y + 4, 2, COL_WHITE); }
}

/* Fillers between files are not shown. The n-th shown file, or -1 */
static int shown_file(const META* m, int n)
{
    for (int i = 0; i < m->fileCount; ++i) if (!m->files[i].pad && !n--) return i;
    return -1;
}
static int shown_count(const META* m) { int n = 0; for (int i = 0; i < m->fileCount; ++i) n += !m->files[i].pad; return n; }

static int clamp_scroll(int v, int count, int rows) { if (v > count - rows) v = count - rows; return v < 0 ? 0 : v; }

static void head(const char* const* names, const int* xs, int n)
{
    cv_fill(SIDE_W, BODY_Y - 2, g_w - SIDE_W, HEAD_H, COL_BG);
    for (int i = 0; i < n; ++i) cv_text(SIDE_W + xs[i], BODY_Y + 2, COL_MUTED, names[i]);
}

static void draw_files(void)
{
    static const char* const names[] = {"받기", "파일", "크기", "진행"};
    int more = g_w - (WIN_W - 4), xs[] = {10, 54, 640 + more, 724 + more};
    static struct { char path[REL_CAP]; QWORD size, got; int want, index; } f[32];
    int n = 0, rows = body_rows(), any = 0;
    lock();
    TORRENT* t = t_find(g_sel);
    if (t && t->have)
    {
        any = 1;
        g_tabScroll = clamp_scroll(g_tabScroll, shown_count(&t->m), rows);
        int i = shown_file(&t->m, g_tabScroll);
        for (; i >= 0 && i < t->m.fileCount && n < rows && n < 32; ++i)
        {
            const TFILE* x = &t->m.files[i];
            if (x->pad) continue;
            memcpy(f[n].path, x->path, REL_CAP);
            f[n].size = x->size; f[n].want = x->want; f[n].index = i;
            f[n++].got = file_have(t, x);
        }
    }
    unlock();
    head(names, xs, 4);
    if (!any) { cv_text(SIDE_W + 14, BODY_Y + HEAD_H + 6, COL_MUTED, "토렌트 정보를 받으면 파일 목록이 나옵니다."); return; }
    for (int i = 0; i < n; ++i)
    {
        char s[40];
        int y = BODY_Y + HEAD_H + i * 20;
        if (f[i].index == g_selFile) cv_fill(SIDE_W, y, g_w - SIDE_W, 20, COL_SELECT);
        check_box(SIDE_W + 18, y + 3, f[i].want);
        cv_text_fit(SIDE_W + 54, y + 2, 520 + more, f[i].want ? COL_TEXT : COL_MUTED, f[i].path);
        size_text(f[i].size, s, sizeof(s));
        text_right(SIDE_W + 700 + more, y + 2, COL_TEXT, s);
        progress(SIDE_W + 716 + more, y + 2, 116, 16, f[i].size ? permille(f[i].got, f[i].size) : 1000, COL_ACCENT);
    }
}

static void draw_peers(void)
{
    static const char* const names[] = {"주소", "프로그램", "가진 양", "받기", "보내기", "상태"};
    static const int xs[] = {10, 180, 402, 486, 586, 686};
    static struct { DWORD ip, rd, ru; WORD port; int pm, st, cIn, cOut, incoming, crypt; char client[32]; } p[32];
    int n = 0, seen = 0, rows = body_rows(), count = 0;
    lock();
    TORRENT* t = t_find(g_sel);
    for (int i = 0; t && i < g_pCount; ++i) count += g_p[i]->t == t;
    g_tabScroll = clamp_scroll(g_tabScroll, count, rows);
    for (int i = 0; t && i < g_pCount && n < rows && n < 32; ++i)
    {
        const PEER* x = g_p[i];
        if (x->t != t || seen++ < g_tabScroll) continue;
        DWORD have = 0;
        for (DWORD k = 0; k < x->bitsLen; ++k) have += (DWORD)__builtin_popcount(x->bits[k]);
        p[n].ip = x->ip; p[n].port = x->port; p[n].rd = x->rd.bps; p[n].ru = x->ru.bps; p[n].st = x->st;
        p[n].pm = x->seed ? 1000 : t->m.pieces ? permille(have, t->m.pieces) : 0;
        p[n].cIn = !x->peerChoke && x->amInt; p[n].cOut = !x->amChoke && x->peerInt; p[n].incoming = x->incoming; p[n].crypt = x->crypt;
        memcpy(p[n++].client, x->client, 32);
    }
    unlock();
    head(names, xs, 6);
    if (!n) cv_text(SIDE_W + 14, BODY_Y + HEAD_H + 6, COL_MUTED, "연결된 피어가 없습니다.");
    for (int i = 0; i < n; ++i)
    {
        char s[48];
        int y = BODY_Y + HEAD_H + 2 + i * 20;
        const BYTE* b = (const BYTE*)&p[i].ip;
        snprintf(s, sizeof(s), "%d.%d.%d.%d:%d", b[0], b[1], b[2], b[3], swap16(p[i].port));
        cv_text(SIDE_W + xs[0], y, COL_TEXT, s);
        cv_text_fit(SIDE_W + xs[1], y, 214, COL_TEXT, p[i].client);
        snprintf(s, sizeof(s), "%d.%d%%", p[i].pm / 10, p[i].pm % 10);
        if (p[i].st == P_OPEN) cv_text(SIDE_W + xs[2], y, COL_TEXT, s);
        speed_text(p[i].rd, s, sizeof(s)); cv_text(SIDE_W + xs[3], y, COL_TEXT, s);
        speed_text(p[i].ru, s, sizeof(s)); cv_text(SIDE_W + xs[4], y, COL_TEXT, s);
        snprintf(s, sizeof(s), "%s%s", p[i].st != P_OPEN ? "연결 중" : p[i].cIn && p[i].cOut ? "주고받는 중" :
                 p[i].cIn ? "받는 중" : p[i].cOut ? "보내는 중" : "대기", p[i].crypt ? ", 암호화" : "");
        cv_text(SIDE_W + xs[5], y, COL_MUTED, s);
    }
}

static void draw_trackers(void)
{
    static const char* const names[] = {"주소", "상태", "시드", "받는 사람"};
    static const int xs[] = {10, 420, 690, 750};
    static struct { char url[URL_CAP], msg[72]; int seeds, leech, done; } k[32];
    int n = 0, rows = body_rows(), count = 0, dht = 0, priv = 0;
    lock();
    TORRENT* t = t_find(g_sel);
    if (t)
    {
        priv = t->m.isPrivate;
        g_tabScroll = clamp_scroll(g_tabScroll, t->trCount + 1, rows);
        for (int i = g_tabScroll; i < t->trCount && n < rows && n < 32; ++i)
        {
            const TRACKER* x = &t->tr[i];
            memcpy(k[n].url, x->url, URL_CAP); memcpy(k[n].msg, x->msg, 72);
            if (x->busy) str_copy(k[n].msg, "묻는 중", 72);
            k[n].seeds = x->seeds; k[n].leech = x->leechers; k[n++].done = x->asked;
        }
        count = 1;
    }
    dht = g_dht.nodes;
    unlock();
    head(names, xs, 4);
    char s[64];
    for (int i = 0; i < n; ++i)
    {
        int y = BODY_Y + HEAD_H + 2 + i * 20;
        cv_text_fit(SIDE_W + xs[0], y, 400, COL_TEXT, k[i].url);
        cv_text_fit(SIDE_W + xs[1], y, 264, COL_MUTED, k[i].msg);
        if (k[i].done && k[i].seeds >= 0) { snprintf(s, sizeof(s), "%d", k[i].seeds); cv_text(SIDE_W + xs[2], y, COL_TEXT, s); }
        if (k[i].done && k[i].leech >= 0) { snprintf(s, sizeof(s), "%d", k[i].leech); cv_text(SIDE_W + xs[3], y, COL_TEXT, s); }
    }
    if (count && n < rows)
    {
        int y = BODY_Y + HEAD_H + 2 + n * 20;
        cv_text(SIDE_W + xs[0], y, COL_TEXT, "[DHT] 트래커 없이 피어 찾기");
        if (priv) str_copy(s, "비공개 토렌트라 쓰지 않음", sizeof(s));
        else if (!g_set.dht) str_copy(s, "꺼져 있음", sizeof(s));
        else snprintf(s, sizeof(s), "노드 %d개", dht);
        cv_text(SIDE_W + xs[1], y, COL_MUTED, s);
    }
}

static void draw_speed(void)
{
    static DWORD d[HISTORY], u[HISTORY];
    char s[40];
    DWORD top = 10240;
    lock();
    for (int i = 0; i < HISTORY; ++i) { int k = (g_histPos + i) % HISTORY; d[i] = g_histDown[k]; u[i] = g_histUp[k]; }
    unlock();
    for (int i = 0; i < HISTORY; ++i) { if (d[i] > top) top = d[i]; if (u[i] > top) top = u[i]; }
    top += top / 10;
    int x = SIDE_W + 96, y = BODY_Y + 8, w = HISTORY * 2 + 20, h = g_h - STAT_H - y - 34;
    cv_box(x, y, w, h, COL_PANEL, COL_BORDER);
    for (int i = 0; i <= 4; ++i)
    {
        int ly = y + h - 1 - (h - 2) * i / 4;
        if (i && i < 4) cv_fill(x + 1, ly, w - 2, 1, COL_BG);
        speed_text((DWORD)((QWORD)top * i / 4), s, sizeof(s));
        text_right(x - 6, ly - 8, COL_MUTED, i ? s : "0");
    }
    for (int k = 0; k < 2; ++k)
    {
        const DWORD* v = k ? d : u;
        DWORD col = k ? COL_ACCENT : COL_GOOD;
        HGDIOBJ pen = CreatePen(0, 2, col);
        if (!pen) continue;
        SelectObject(g_dc, pen);
        for (int i = 0; i < HISTORY; ++i)
        {
            int px = x + 10 + i * 2, py = y + h - 3 - (int)((QWORD)v[i] * (h - 6) / top);
            if (i) LineTo(g_dc, px, py); else MoveToEx(g_dc, px, py, 0);
        }
        DeleteObject(pen);
    }
    cv_fill(x, y + h + 12, 14, 4, COL_ACCENT); cv_text(x + 20, y + h + 6, COL_TEXT, "받기");
    cv_fill(x + 70, y + h + 12, 14, 4, COL_GOOD); cv_text(x + 90, y + h + 6, COL_TEXT, "보내기");
    cv_text(x + 170, y + h + 6, COL_MUTED, "최근 5분");
}

static void draw_status(void)
{
    char s[200], d[40], u[40], ld[24] = "", lu[24] = "";
    int nodes;
    lock();
    DWORD rd = g_rd.bps, ru = g_ru.bps;
    nodes = g_dht.nodes;
    unlock();
    cv_fill(0, g_h - STAT_H, g_w, STAT_H, COL_BG);
    cv_fill(0, g_h - STAT_H, g_w, 1, COL_BORDER);
    size_text(rd, d, sizeof(d)); size_text(ru, u, sizeof(u));
    if (g_set.maxDown) snprintf(ld, sizeof(ld), " [%dK]", g_set.maxDown);
    if (g_set.maxUp) snprintf(lu, sizeof(lu), " [%dK]", g_set.maxUp);
    snprintf(s, sizeof(s), "받기 %s/s%s   보내기 %s/s%s   DHT %d   포트 %d%s", d, ld, u, lu, nodes, g_set.port, !g_portOk ? " (사용 불가)" : g_nat.state == NAT_OPEN ? " 열림" : "");
    int w = text_width(s, (int)strlen(s));
    cv_text(g_w - 10 - w, g_h - 20, COL_TEXT, s);
    cv_text_fit(10, g_h - 20, g_w - w - 40, COL_MUTED, g_status);
}

/* ----------------------------------------------------------------- windows */
static int g_dx, g_dy, g_dw, g_dh;

static void dlg_frame(int w, int h, const char* title)
{
    g_dw = w; g_dh = h; g_dx = (g_w - w) / 2; g_dy = (g_h - h) / 2;
    cv_fill(g_dx + 5, g_dy + 5, w, h, RGB_W32(148, 163, 184));
    cv_box(g_dx, g_dy, w, h, COL_BG, COL_MUTED);
    cv_fill(g_dx + 1, g_dy + 1, w - 2, 32, COL_ACCENT);
    cv_text_fit(g_dx + 14, g_dy + 9, w - 28, COL_WHITE, title);
}

static void field_set(int i, const char* s) { str_copy(g_field[i].s, s, sizeof(g_field[i].s)); g_field[i].len = g_field[i].cur = (int)strlen(g_field[i].s); }
static void field_num(int i, int v) { char s[16]; snprintf(s, sizeof(s), "%d", v); field_set(i, s); }

typedef struct { int x, y, w, h; } BOX;
static int field_count(void) { return g_dlg == D_SET ? 6 : g_dlg == D_MAGNET ? 2 : g_dlg == D_ADD ? 1 : 0; }
static BOX field_box(int i)
{
    BOX b = {0, 0, 0, 28};
    if (g_dlg == D_ADD)         { b.x = g_dx + 100; b.y = g_dy + g_dh - 116; b.w = g_dw - 116; }
    else if (g_dlg == D_MAGNET) { b.x = g_dx + 100; b.y = g_dy + (i ? 122 : 62); b.w = g_dw - 116 - (i ? 0 : 96); }
    else if (i == 0)            { b.x = g_dx + 130; b.y = g_dy + 50; b.w = g_dw - 150; }
    else                        { b.x = g_dx + 210; b.y = g_dy + 116 + (i - 1) * 34; b.w = 110; }
    return b;
}

static void draw_field(int i)
{
    const FIELD* f = &g_field[i];
    BOX b = field_box(i);
    int room = (b.w - 16) / 8, from = f->cur > room ? f->cur - room : 0;
    if (from && (BYTE)f->s[from] >= 0x80)                 /* do not start inside a character */
    {
        int k = 0;
        while (k < from) k += ch_bytes(f->s + k, f->len - k);
        from = k;
    }
    cv_box(b.x, b.y, b.w, b.h, COL_PANEL, g_focus == i ? COL_ACCENT : COL_BORDER);
    cv_text_fit(b.x + 6, b.y + 6, b.w - 10, COL_TEXT, f->s + from);
    if (g_focus == i) cv_fill(b.x + 6 + text_width(f->s + from, f->cur - from), b.y + 5, 2, 18, COL_ACCENT);
}

static volatile int g_volAsked = 1;                    /* a window with drives opened: volumes_read() by the thread */
static void volumes_ask(void) { g_volAsked = 1; }

/* Waits for the disk, so never from the window */
static void volumes_read(void)
{
    VOLUME v[COUNT(g_vols)];
    QWORD space, total, unused;
    int n = JG_GetVolumes(v, COUNT(v), 0);
    lock();
    for (int i = 0; i < n; ++i) if (i >= g_volCount || g_vols[i].letter != v[i].letter) g_volFree[i] = ~0ULL;
    memcpy(g_vols, v, sizeof(VOLUME) * (QWORD)n);
    g_volCount = n;
    unlock();
    for (int i = 0; i < n; ++i)
    {
        char root[4] = {v[i].letter, ':', '/', 0};
        space = 0;
        GetDiskFreeSpaceExA(root, &space, &total, &unused);
        g_volFree[i] = space;
    }
}

static int dlg_buttons(BUTTON* b)
{
    int n = 0, y = g_dy + g_dh - 40, right = g_dx + g_dw - 14;
    if (g_dlg == D_REMOVE)
    {
        b[n++] = (BUTTON){g_dx + 14, y, 130, 28, X_OK, "목록에서만 삭제"};
        b[n++] = (BUTTON){g_dx + 152, y, 150, 28, X_FILES, "받은 파일도 삭제"};
        b[n++] = (BUTTON){right - 70, y, 70, 28, X_CANCEL, "취소"};
        return n;
    }
    b[n++] = (BUTTON){right - 70, y, 70, 28, X_CANCEL, "취소"};
    b[n++] = (BUTTON){right - 160, y, 82, 28, X_OK, g_dlg == D_SET ? "저장" : "추가"};
    if (g_dlg == D_ADD)
    {
        b[n++] = (BUTTON){g_dx + 14, y, 84, 28, X_ALL, "모두 선택"};
        b[n++] = (BUTTON){g_dx + 104, y, 84, 28, X_NONE, "모두 해제"};
    }
    if (g_dlg == D_MAGNET) b[n++] = (BUTTON){right - 88, g_dy + 62, 88, 28, X_PASTE, "붙여넣기"};
    static char label[12][8];
    BOX f = field_box(g_dlg == D_MAGNET ? 1 : 0);
    for (int i = 0; i < g_volCount && i < 10; ++i)          /* the drives, below the folder */
    {
        snprintf(label[i], sizeof(label[i]), "%c:", g_vols[i].letter);
        b[n++] = (BUTTON){f.x + i * 44, f.y + 34, 38, 24, X_DRIVE + i, label[i]};
    }
    return n;
}

static int add_rows(void) { return (g_dh - 116 - 72) / 20; }

static int read_only_fs(const char* fs) { return same_text(fs, "ext4") || same_text(fs, "ext3") || same_text(fs, "ext2"); }

/* The drive of dir: free space, red if need does not fit */
static void volume_text(int x, int y, const char* dir, QWORD need)
{
    char s[96], a[32];
    for (int i = 0; i < g_volCount; ++i)
        if (low(g_vols[i].letter) == low(dir[0]))
        {
            if (g_volFree[i] == ~0ULL) str_copy(a, "확인 중", sizeof(a)); else size_text(g_volFree[i], a, sizeof(a));
            int bad = read_only_fs(g_vols[i].fsName) || need > g_volFree[i];
            if (read_only_fs(g_vols[i].fsName)) snprintf(s, sizeof(s), "%s: 읽기 전용이라 저장할 수 없음", g_vols[i].fsName);
            else snprintf(s, sizeof(s), "%s, 남은 공간 %s%s", g_vols[i].fsName, a, bad ? ": 모자람" : "");
            text_right(x, y, bad ? COL_DANGER : COL_MUTED, s);
        }
}

static void draw_dialog(void)
{
    BUTTON b[24];
    char s[200], a[40], c[40];
    if (g_dlg == D_ADD)
    {
        dlg_frame(720, 500, "토렌트 추가");
        QWORD want = 0;
        for (int i = 0; i < g_addMeta.fileCount; ++i) if (g_addWant[i] && !g_addMeta.files[i].pad) want += g_addMeta.files[i].size;
        size_text(want, a, sizeof(a)); size_text(g_addMeta.size, c, sizeof(c));
        cv_text_fit(g_dx + 14, g_dy + 44, 440, COL_TEXT, g_addMeta.name);
        snprintf(s, sizeof(s), "선택 %s / 전체 %s", a, c);
        text_right(g_dx + g_dw - 14, g_dy + 44, COL_MUTED, s);
        int total = shown_count(&g_addMeta), n = 0;
        g_addScroll = clamp_scroll(g_addScroll, total, add_rows());
        cv_box(g_dx + 14, g_dy + 66, g_dw - 28, add_rows() * 20 + 4, COL_PANEL, COL_BORDER);
        for (int i = shown_file(&g_addMeta, g_addScroll); i >= 0 && i < g_addMeta.fileCount && n < add_rows(); ++i)
        {
            const TFILE* f = &g_addMeta.files[i];
            if (f->pad) continue;
            int y = g_dy + 68 + n++ * 20;
            check_box(g_dx + 22, y + 3, g_addWant[i]);
            cv_text_fit(g_dx + 44, y + 2, 550, COL_TEXT, f->path);
            size_text(f->size, a, sizeof(a));
            text_right(g_dx + g_dw - 26, y + 2, COL_MUTED, a);
        }
        if (total > add_rows())
        {
            int h = add_rows() * 20, k = h * add_rows() / total;
            if (k < 10) k = 10;
            cv_fill(g_dx + g_dw - 20, g_dy + 68 + (h - k) * g_addScroll / (total - add_rows()), 4, k, COL_MUTED);
        }
        cv_text(g_dx + 14, field_box(0).y + 6, COL_TEXT, "저장 위치");
        volume_text(g_dx + g_dw - 16, field_box(0).y + 38, g_field[0].s, want);
    }
    else if (g_dlg == D_MAGNET)
    {
        dlg_frame(720, 240, "마그넷 추가");
        cv_text(g_dx + 14, g_dy + 68, COL_TEXT, "주소");
        cv_text(g_dx + 100, g_dy + 98, COL_MUTED, "magnet:?xt=urn:btih:... 또는 40자리 해시");
        cv_text(g_dx + 14, g_dy + 128, COL_TEXT, "저장 위치");
        volume_text(g_dx + g_dw - 16, field_box(1).y + 38, g_field[1].s, 0);
    }
    else if (g_dlg == D_REMOVE)
    {
        ROW* r = row_of(g_sel);
        dlg_frame(480, 170, "토렌트 삭제");
        if (r) cv_text_fit(g_dx + 14, g_dy + 50, g_dw - 28, COL_TEXT, r->name);
        cv_text(g_dx + 14, g_dy + 80, COL_MUTED, "받은 파일을 삭제하면 되돌릴 수 없습니다.");
    }
    else
    {
        static const char* const names[] = {"저장 위치", "받기 속도 제한 (KB/s)", "보내기 속도 제한 (KB/s)", "토렌트당 최대 피어", "들어오는 연결 포트", "공유 비율 한도 (%)"};
        static const char* const hint[] = {"", "0: 제한 없음", "0: 제한 없음", "1 ~ 180", "1024 ~ 65535", "이만큼 보내면 멈춤, 0: 계속 보냄"};
        static const char* const crypt[] = {"상대가 원할 때만", "먼저 시도", "암호화만 허용"};
        char s[160];
        dlg_frame(640, 450, "설정");
        for (int i = 0; i < 6; ++i)
        {
            BOX f = field_box(i);
            cv_text(g_dx + 14, f.y + 6, COL_TEXT, names[i]);
            if (i) cv_text(f.x + f.w + 14, f.y + 6, COL_MUTED, hint[i]);
        }
        check_box(g_dx + 14, SET_Y, g_setDht);
        cv_text(g_dx + 36, SET_Y - 1, COL_TEXT, "DHT 사용 (트래커가 없어도 피어를 찾음)");
        check_box(g_dx + 14, SET_Y + 28, g_setNat);
        lock();
        snprintf(s, sizeof(s), "공유기 포트 자동 열기: %s", g_nat.msg);
        unlock();
        cv_text_fit(g_dx + 36, SET_Y + 27, g_dw - 50, COL_TEXT, s);
        cv_text(g_dx + 14, SET_Y + 57, COL_TEXT, "암호화 연결");
        BUTTON c = {g_dx + 130, SET_Y + 52, 160, 26, 0, crypt[g_setCrypt]};
        cv_button(&c, 0);
        cv_text(g_dx + 14, g_dy + g_dh - 34, COL_MUTED, "저작권자가 허락한 파일만 주고받으세요.");
    }
    for (int i = 0; i < field_count(); ++i) draw_field(i);
    int n = dlg_buttons(b);
    for (int i = 0; i < n; ++i) cv_button(&b[i], b[i].id == X_OK && g_dlg != D_REMOVE);
}

static void draw(void)
{
    if (!cv_ensure()) return;
    cv_fill(0, 0, g_w, g_h, COL_BG);
    for (int i = 0; i < COUNT(g_bar); ++i) cv_button(&g_bar[i], 0);
    cv_fill(0, BAR_H - 1, g_w, 1, COL_BORDER);
    for (int i = 0; i < COUNT(g_cats); ++i)
    {
        char s[16];
        int n = 0, y = BAR_H + 8 + i * 28;
        for (int k = 0; k < g_rowCount; ++k) n += in_cat(&g_rows[k], i);
        if (g_cat == i) cv_fill(4, y, SIDE_W - 9, 26, COL_SELECT);
        cv_text(14, y + 5, COL_TEXT, g_cats[i]);
        snprintf(s, sizeof(s), "%d", n);
        text_right(SIDE_W - 14, y + 5, COL_MUTED, s);
    }
    cv_fill(SIDE_W - 1, BAR_H, 1, g_h - BAR_H - STAT_H, COL_BORDER);
    draw_list();
    cv_fill(SIDE_W, TABS_Y, g_w - SIDE_W, g_h - TABS_Y - STAT_H, COL_PANEL);
    cv_fill(SIDE_W, TABS_Y, g_w - SIDE_W, TAB_H, COL_BG);
    cv_fill(SIDE_W, TABS_Y, g_w - SIDE_W, 1, COL_BORDER);
    for (int i = 0; i < COUNT(g_tabs); ++i)
    {
        int x = SIDE_W + 8 + i * 78;
        if (g_tab == i) { cv_fill(x, TABS_Y + 1, 74, TAB_H, COL_PANEL); cv_fill(x, TABS_Y + 1, 74, 2, COL_ACCENT); }
        cv_center(x, TABS_Y + 2, 74, TAB_H - 2, g_tab == i ? COL_ACCENT : COL_TEXT, g_tabs[i]);
    }
    if (g_tab == 4) draw_speed();
    else if (!g_sel) cv_text(SIDE_W + 14, BODY_Y + 8, COL_MUTED, "토렌트를 고르면 자세한 내용이 나옵니다.");
    else if (g_tab == 0) draw_general();
    else if (g_tab == 1) draw_files();
    else if (g_tab == 2) draw_peers();
    else draw_trackers();
    draw_status();
    if (g_dlg) draw_dialog();
    if (g_closing) { dlg_frame(360, 110, "JG Torrent"); cv_center(g_dx, g_dy + 32, g_dw, 78, COL_TEXT, "저장하고 끝내는 중입니다."); }
}

/* ----------------------------------------------------------------- actions */
static void add_clear(void)
{
    if (g_addFile) { meta_free(&g_addMeta); free(g_addFile); }
    if (g_addWant) free(g_addWant);
    g_addFile = g_addWant = 0;
}

static void dlg_close(void) { if (g_dlg == D_ADD) add_clear(); g_dlg = D_NONE; g_focus = 0; }

/* Shows the add window; owns the bytes from here on */
static void add_open(BYTE* file, DWORD len)
{
    const char* err = "토렌트 파일이 아니거나 깨졌습니다.";
    DWORD infoLen;
    URLS* u = (URLS*)zalloc(sizeof(URLS));
    const BYTE* info = u ? torrent_open(file, len, &infoLen, u) : 0;
    if (u) free(u);
    if (!info || infoLen > INFO_MAX || !meta_parse(info, infoLen, &g_addMeta, &err)) { free(file); say(err); return; }
    g_addWant = (BYTE*)malloc((QWORD)g_addMeta.fileCount + 1);
    if (!g_addWant) { meta_free(&g_addMeta); free(file); say("메모리가 부족합니다."); return; }
    memset(g_addWant, 1, (QWORD)g_addMeta.fileCount);
    g_addFile = file; g_addLen = len;
    g_addScroll = 0;
    volumes_ask();
    field_set(0, g_set.dir);
    g_dlg = D_ADD; g_focus = 0;
}

static void magnet_open(const char* text)
{
    volumes_ask();
    field_set(0, text);
    field_set(1, g_set.dir);
    g_dlg = D_MAGNET; g_focus = 0;
}

/* The folder in a field: X:/..., without a / at the end, not too long */
static int folder_ok(FIELD* f)
{
    for (int i = 0; f->s[i]; i += ch_bytes(f->s + i, f->len - i)) if (f->s[i] == '\\') f->s[i] = '/';
    while (f->len > 3 && f->s[f->len - 1] == '/') f->s[--f->len] = 0;
    if (f->cur > f->len) f->cur = f->len;
    int ok = f->len >= 3 && f->len < 78 && f->s[1] == ':' && f->s[2] == '/';
    for (int i = 3; ok && i < f->len; ++i)
        ok = (BYTE)f->s[i] >= 32 && f->s[i] != ':' && f->s[i] != '*' && f->s[i] != '?' && f->s[i] != '"' && f->s[i] != '<' && f->s[i] != '>' &&
             f->s[i] != '|' && !(f->s[i] == '.' && f->s[i - 1] == '/');
    int here = 0;
    for (int i = 0; i < g_volCount; ++i) here |= low(g_vols[i].letter) == low(f->s[0]);
    if (!ok || !here) { say("저장 위치가 올바르지 않습니다. 예: C:/Downloads"); return 0; }
    return 1;
}

static void dir_remember(const char* dir) { if (memcmp(dir, g_set.dir, strlen(dir) + 1)) { str_copy(g_set.dir, dir, sizeof(g_set.dir)); settings_save(); } }

static void paste(void)
{
    if (g_focus >= field_count() || !OpenClipboard(g_win)) return;
    const char* c = (const char*)GetClipboardData(CF_TEXT);
    FIELD* f = &g_field[g_focus];
    while (c && (*c == ' ' || *c == '\r' || *c == '\n')) ++c;
    int n = 0;
    while (c && (BYTE)c[n] >= 32) ++n;
    if (g_dlg == D_MAGNET && !g_focus && n > 6) { f->len = f->cur = 0; f->s[0] = 0; }     /* a link replaces what was there */
    if (n > (int)sizeof(f->s) - 1 - f->len) { n = 0; say("너무 깁니다."); }
    if (n)
    {
        memmove(f->s + f->cur + n, f->s + f->cur, (QWORD)(f->len - f->cur) + 1);
        memcpy(f->s + f->cur, c, (QWORD)n);
        f->cur += n; f->len += n;
    }
    CloseClipboard();
}

static void dlg_ok(void)
{
    const char* err = "";
    if (g_dlg == D_ADD)
    {
        int any = 0;
        if (!folder_ok(&g_field[0])) return;
        for (int i = 0; i < g_addMeta.fileCount; ++i) any |= g_addWant[i] && !g_addMeta.files[i].pad;
        if (!any) { say("받을 파일을 하나 이상 고르세요."); return; }
        int id = engine_add_file(g_addFile, g_addLen, g_field[0].s, g_addWant, &err);
        if (id) { g_cat = 0; g_sel = id; g_selFile = -1; g_tabScroll = 0; dir_remember(g_field[0].s); }
        say(id ? "추가했습니다." : err);
        dlg_close();
    }
    else if (g_dlg == D_MAGNET)
    {
        if (!folder_ok(&g_field[1])) return;
        int id = engine_add_magnet(g_field[0].s, g_field[1].s, &err);
        say(id ? "추가했습니다. 다른 사람에게서 토렌트 정보를 받는 중입니다." : err);
        if (!id && err[0] && !memcmp(err, "마", 3)) return;         /* not a link: let the user correct it */
        if (id) { g_cat = 0; g_sel = id; g_selFile = -1; g_tabScroll = 0; dir_remember(g_field[1].s); }
        dlg_close();
    }
    else if (g_dlg == D_SET)
    {
        int old = g_set.port;
        if (!folder_ok(&g_field[0])) return;
        lock();
        str_copy(g_set.dir, g_field[0].s, sizeof(g_set.dir));
        g_set.maxDown = number(g_field[1].s); g_set.maxUp = number(g_field[2].s);
        g_set.maxPeers = number(g_field[3].s); g_set.port = number(g_field[4].s); g_set.ratio = number(g_field[5].s);
        g_set.dht = g_setDht; g_set.nat = g_setNat; g_set.crypt = g_setCrypt;
        settings_fix();
        unlock();
        say("설정을 저장했습니다.");
        if (g_set.port != old)
        {
            if (listen_on(g_set.port)) g_portOk = 1;
            else { g_set.port = old; say("그 포트는 다른 프로그램이 쓰고 있어 바꾸지 않았습니다."); }
        }
        settings_save();
        dlg_close();
    }
}

static void remove_sel(int files)
{
    lock();
    TORRENT* t = t_find(g_sel);
    if (t) t_remove(t, files);
    unlock();
    dlg_close();
    say(files ? "토렌트와 받은 파일을 삭제합니다." : "목록에서 삭제했습니다.");
}

static void command(int id)
{
    ROW* r = row_of(g_sel);
    char path[PATH_CAP] = "";
    DWORD len;
    if (id == B_FILE)
    {
        if (!ask_path(path, "토렌트 파일 열기", 0)) return;
        BYTE* f = file_load(path, INFO_MAX + 65536, &len);
        if (f) add_open(f, len); else say("파일을 읽지 못했습니다.");
        return;
    }
    if (id == B_MAGNET) { magnet_open(""); return; }
    if (id == B_SET)
    {
        volumes_ask();
        field_set(0, g_set.dir);
        field_num(1, g_set.maxDown); field_num(2, g_set.maxUp); field_num(3, g_set.maxPeers); field_num(4, g_set.port); field_num(5, g_set.ratio);
        g_setDht = g_set.dht != 0; g_setNat = g_set.nat != 0; g_setCrypt = g_set.crypt;
        g_dlg = D_SET; g_focus = 0;
        return;
    }
    if (!r) { say("먼저 목록에서 토렌트를 고르세요."); return; }
    if (id == B_REMOVE) { g_dlg = D_REMOVE; return; }
    if (id == B_START && r->state == TS_ERROR && r->errKind == ERR_CONFLICT &&
        MessageBoxA(g_win, "저장 위치에 같은 이름의 다른 파일이 있습니다.\n그 파일의 내용을 지우고 덮어쓸까요?", "JG Torrent", MB_YESNO) != IDYES) return;
    lock();
    TORRENT* t = t_find(r->id);
    if (t) { if (id == B_START) t_start(t); else if (id == B_STOP) t_stop(t); else if (id == B_CHECK) t_recheck(t); }
    unlock();
}

static void dlg_command(int id)
{
    if (id == X_OK) { if (g_dlg == D_REMOVE) remove_sel(0); else dlg_ok(); }
    else if (id == X_FILES) remove_sel(1);
    else if (id == X_CANCEL) dlg_close();
    else if (id == X_ALL || id == X_NONE) memset(g_addWant, id == X_ALL, (QWORD)g_addMeta.fileCount);
    else if (id == X_PASTE) { g_focus = 0; paste(); }
    else if (id >= X_DRIVE)
    {
        char s[32];
        snprintf(s, sizeof(s), "%c:/Downloads", g_vols[id - X_DRIVE].letter);
        field_set(g_dlg == D_MAGNET ? 1 : 0, s);
    }
}

static void dlg_click(int x, int y)
{
    BUTTON b[24];
    int id = button_hit(b, dlg_buttons(b), x, y);
    if (id) { dlg_command(id); return; }
    for (int i = 0; i < field_count(); ++i)
    {
        BOX f = field_box(i);
        if (in_box(x, y, f.x, f.y, f.w, f.h)) { g_focus = i; g_field[i].cur = g_field[i].len; return; }
    }
    if (g_dlg == D_SET && in_box(x, y, g_dx + 14, SET_Y - 6, 380, 26)) g_setDht ^= 1;
    if (g_dlg == D_SET && in_box(x, y, g_dx + 14, SET_Y + 22, 380, 26)) g_setNat ^= 1;
    if (g_dlg == D_SET && in_box(x, y, g_dx + 130, SET_Y + 52, 160, 26)) g_setCrypt = (g_setCrypt + 1) % 3;
    if (g_dlg == D_ADD && in_box(x, y, g_dx + 14, g_dy + 68, g_dw - 28, add_rows() * 20))
    {
        int i = shown_file(&g_addMeta, g_addScroll + (y - g_dy - 68) / 20);
        if (i >= 0) g_addWant[i] ^= 1;
    }
}

static void file_click(int x, int y)
{
    static DWORD last; static int lastFile = -1;
    char path[PATH_CAP] = "", err[128] = "";
    int full = 0, row = (y - BODY_Y - HEAD_H) / 20;
    if (y < BODY_Y + HEAD_H || row >= body_rows()) return;
    DWORD now = GetTickCount();
    lock();
    TORRENT* t = t_find(g_sel);
    int i = t && t->have ? shown_file(&t->m, g_tabScroll + row) : -1;
    if (i >= 0)
    {
        g_selFile = i;
        if (x < SIDE_W + 48) { t_file_want(t, i, !t->m.files[i].want); t_files_changed(t); }
        else if (lastFile == i && now - last < 500)
        {
            snprintf(path, sizeof(path), "%s/%s", t->dir, t->m.files[i].path);
            full = t->m.files[i].want && t->state != TS_CHECK && file_have(t, &t->m.files[i]) == t->m.files[i].size;
        }
    }
    unlock();
    lastFile = i; last = now;
    if (path[0])
    {
        if (!full) say("다 받은 파일만 열 수 있습니다.");
        else if (!JG_LaunchFile(path, err, sizeof(err))) say(err[0] ? err : "이 파일을 여는 프로그램이 없습니다.");
        lastFile = -1;
    }
}

static void click(int x, int y)
{
    if (g_dlg) { dlg_click(x, y); return; }
    int id = button_hit(g_bar, COUNT(g_bar), x, y);
    if (id) { command(id); return; }
    if (x < SIDE_W && y >= BAR_H + 8 && (y - BAR_H - 8) / 28 < COUNT(g_cats)) { g_cat = (y - BAR_H - 8) / 28; g_scroll = 0; view_update(); return; }
    if (x < SIDE_W) return;
    if (y >= LIST_Y && y < TABS_Y)
    {
        int v = g_scroll + (y - LIST_Y) / ROW_H;
        if (v < g_viewCount && g_rows[g_view[v]].id != g_sel) { g_sel = g_rows[g_view[v]].id; g_tabScroll = 0; g_selFile = -1; }
    }
    else if (y >= TABS_Y && y < TABS_Y + TAB_H && (x - SIDE_W - 8) / 78 < COUNT(g_tabs)) { g_tab = (x - SIDE_W - 8) / 78; g_tabScroll = 0; }
    else if (g_tab == 1 && y < g_h - STAT_H) file_click(x, y);
}

static void select_step(int by)
{
    int at = 0;
    for (int v = 0; v < g_viewCount; ++v) if (g_rows[g_view[v]].id == g_sel) at = v;
    at += by;
    if (at < 0 || at >= g_viewCount) return;
    g_sel = g_rows[g_view[at]].id; g_tabScroll = 0; g_selFile = -1;
    if (at < g_scroll) g_scroll = at;
    if (at >= g_scroll + list_rows()) g_scroll = at - list_rows() + 1;
}

static int char_before(const FIELD* f)
{
    int k = 0, n = 0;
    while (k < f->cur) { n = ch_bytes(f->s + k, f->len - k); k += n; }
    return n;
}

static void key(int vk)
{
    int ctrl = key_down(VK_CONTROL);
    if (g_dlg)
    {
        FIELD* f = g_focus < field_count() ? &g_field[g_focus] : 0;
        int n;
        if (vk == VK_ESCAPE) dlg_close();
        else if (vk == VK_RETURN && g_dlg != D_REMOVE) dlg_ok();
        else if (vk == VK_TAB && field_count()) g_focus = (g_focus + 1) % field_count();
        else if (!f) return;
        else if (ctrl && vk == 'V') paste();
        else if (ctrl && vk == 'A') { f->len = f->cur = 0; f->s[0] = 0; }
        else if (vk == VK_LEFT) f->cur -= char_before(f);
        else if (vk == VK_RIGHT && f->cur < f->len) f->cur += ch_bytes(f->s + f->cur, f->len - f->cur);
        else if (vk == VK_JGHOME) f->cur = 0;
        else if (vk == VK_JGEND) f->cur = f->len;
        else if (vk == VK_BACK && (n = char_before(f))) { memmove(f->s + f->cur - n, f->s + f->cur, (QWORD)(f->len - f->cur) + 1); f->cur -= n; f->len -= n; }
        else if (vk == VK_DELETE && f->cur < f->len) { n = ch_bytes(f->s + f->cur, f->len - f->cur); memmove(f->s + f->cur, f->s + f->cur + n, (QWORD)(f->len - f->cur - n) + 1); f->len -= n; }
        return;
    }
    if (ctrl && vk == 'O') command(B_FILE);
    else if (ctrl && (vk == 'V' || vk == 'U')) { command(B_MAGNET); if (vk == 'V') paste(); }
    else if (vk == VK_UP) select_step(-1);
    else if (vk == VK_DOWN) select_step(1);
    else if (vk == VK_DELETE && g_sel) command(B_REMOVE);
    else if (vk == VK_RETURN || vk == ' ') { ROW* r = row_of(g_sel); if (r) command(r->run && r->state != TS_ERROR ? B_STOP : B_START); }
}

static void type_char(int c)
{
    FIELD* f = &g_field[g_focus];
    if (!g_dlg || g_focus >= field_count() || c < 32 || c > 126 || f->len >= (int)sizeof(f->s) - 1) return;
    if (g_dlg == D_SET && g_focus && (c < '0' || c > '9' || f->len > 8)) return;
    memmove(f->s + f->cur + 1, f->s + f->cur, (QWORD)(f->len - f->cur) + 1);
    f->s[f->cur++] = (char)c; ++f->len;
}

/* ----------------------------------------------------- one program at a time */
/* A second start hands its file to the first one through this folder */
static void inbox_push(BYTE* data, DWORD len, int magnet)
{
    lock();
    int full = g_inboxCount >= COUNT(g_inbox);
    if (!full) g_inbox[g_inboxCount++] = (INBOX){data, len, magnet};
    unlock();
    if (full) free(data);
}

static void inbox_poll(void)
{
    static char again[64]; static int tries;
    char path[PATH_CAP], names[8][64];
    FINDDATA fd;
    int n = 0;
    snprintf(path, sizeof(path), "%sinbox/*", g_dataDir);
    HANDLE h = FindFirstFileA(path, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do if (!(fd.attributes & FILE_ATTRIBUTE_DIRECTORY) && n < 8 && strlen(fd.name) < 64) str_copy(names[n++], fd.name, 64); while (FindNextFileA(h, &fd));
    FindClose(h);
    for (int i = 0; i < n; ++i)
    {
        DWORD len = 0;
        snprintf(path, sizeof(path), "%sinbox/%s", g_dataDir, names[i]);
        BYTE* d = file_load(path, INFO_MAX + 65536, &len);
        int torrent = ends_with(names[i], ".torrent");
        if (torrent && (!d || !len || !bc_skip(d, d + len, 0)))       /* perhaps the other program still writes it */
        {
            if (!same_text(again, names[i])) { str_copy(again, names[i], 64); tries = 0; }
            if (++tries < 3) { if (d) free(d); continue; }
        }
        DeleteFileA(path);
        if (!d) continue;
        if (torrent || ends_with(names[i], ".magnet")) inbox_push(d, len, !torrent);
        else free(d);
    }
}

/* Not in the timer of the window: a slow USB stick would stop all buttons */
static DWORD inbox_main(void* arg)
{
    (void)arg;
    for (int i = 0; !g_closing; ++i)
    {
        if (g_volAsked) { g_volAsked = 0; volumes_read(); }
        if (i % 10 == 0) inbox_poll();
        Sleep(100);
    }
    return 0;
}

static void inbox_show(void)
{
    if (g_dlg) return;
    lock();
    if (!g_inboxCount) { unlock(); return; }
    INBOX b = g_inbox[0];
    memmove(g_inbox, g_inbox + 1, sizeof(INBOX) * (QWORD)--g_inboxCount);
    unlock();
    SetForegroundWindow(g_win);
    if (!b.magnet) { add_open(b.data, b.len); return; }
    char* s = (char*)b.data;
    for (DWORD i = 0; i < b.len; ++i) if ((BYTE)s[i] < 32) { s[i] = 0; break; }
    magnet_open(s);
    free(s);
}

/* Returns 1 when a running program took it */
static int hand_over(const BYTE* data, DWORD len, const char* ext)
{
    char path[PATH_CAP];
    snprintf(path, sizeof(path), "%sinbox/%u.%s", g_dataDir, GetTickCount(), ext);
    if (!file_save(path, data, len)) return 0;
    for (int i = 0; i < 40; ++i) { Sleep(100); if (!file_exists(path)) return 1; }
    DeleteFileA(path);
    return 0;
}

/* The bytes of what the program was started with, and whether it is a link */
static BYTE* start_argument(DWORD* len, int* magnet)
{
    char arg[600];
    *len = 0; *magnet = 0;
    if (!arg_path(arg, sizeof(arg))) return 0;
    for (int i = 0; arg[i]; i += ch_bytes(arg + i, (int)strlen(arg + i))) if (arg[i] == '\\') arg[i] = '/';
    if (low(arg[0]) == 'm' && low(arg[1]) == 'a' && !memcmp(arg + 2, "gnet:", 5))
    {
        BYTE* d = (BYTE*)malloc(sizeof(arg));
        if (d) { memcpy(d, arg, sizeof(arg)); *len = (DWORD)strlen(arg); *magnet = 1; }
        return d;
    }
    *magnet = ends_with(arg, ".magnet");
    BYTE* d = file_load(arg, *magnet ? 4096 : INFO_MAX + 65536, len);
    if (!d) say("파일을 읽지 못했습니다.");
    return d;
}

/* ------------------------------------------------------------------ window */
static LRESULT torrent_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    int x = LP_X(lp), y = LP_Y(lp);
    switch (msg)
    {
        case WM_PAINT: draw(); cv_present(w); return 0;
        case WM_TIMER:
            if (g_closing) return 0;
            snapshot();
            inbox_show();
            redraw();
            return 0;
        case WM_LBUTTONDOWN: click(x, y); snapshot(); redraw(); return 0;
        case WM_MOUSEWHEEL:
        {
            int by = WP_WHEEL(wp) > 0 ? -3 : 3;
            if (g_dlg == D_ADD) g_addScroll += by;
            else if (g_dlg) return 0;
            else
            {
                if (y < TABS_Y) g_scroll += by; else { g_tabScroll += by; if (g_tabScroll < 0) g_tabScroll = 0; }
            }
            redraw();
            return 0;
        }
        case WM_KEYDOWN: key((int)wp); snapshot(); redraw(); return 0;
        case WM_CHAR: if (!key_down(VK_CONTROL)) { type_char((int)wp); redraw(); } return 0;
        case WM_CLOSE:
            if (g_closing) return 0;
            g_closing = 1;
            draw();
            InvalidateRect(w, 0, 0);
            UpdateWindow(w);
            engine_end();
            break;
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(w, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    char path[PATH_CAP];
    DWORD len;
    int magnet;
    app_dir(g_dataDir, sizeof(g_dataDir));
    settings_load();
    snprintf(path, sizeof(path), "%sinbox", g_dataDir);
    CreateDirectoryA(path, 0);
    BYTE* arg = start_argument(&len, &magnet);
    if (listen_on(g_set.port)) g_portOk = 1;
    else
    {
        if (hand_over(arg ? arg : (const BYTE*)"show", arg ? len : 4, !arg ? "show" : magnet ? "magnet" : "torrent"))
        {
            if (!arg) MessageBoxA(0, "이미 실행 중입니다.", "JG Torrent", 0);
            ExitProcess(0);
        }
        for (int p = g_set.port + 1; p < g_set.port + 10 && p < 65536 && !g_portOk; ++p) if (listen_on(p)) { g_portOk = 1; g_set.port = p; }
    }
    engine_begin();
    if (arg) inbox_push(arg, len, magnet);
    app_run(torrent_proc, "JGTorrent", "JG Torrent", WIN_W, WIN_H);
    app_resizable();
    snapshot();
    SetTimer(g_win, 1, 1000, 0);
    CreateThread(0, 0, inbox_main, 0, 0, 0);
    app_loop();
}
