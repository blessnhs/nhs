/*
 * recorder.c - records the sound of a USB microphone into WAV files (48000 Hz, 16 bit, mono) and shows how loud it is.
 * A thread takes the sound from winmm (waveIn); the window only shows what the thread does.
 */
#include "jgapp.h"

#define WIN_W     640
#define WIN_H     520
#define ROW_H     22
#define RATE      48000
#define PART      4800                        /* samples of one buffer: a tenth of a second */
#define PARTS     100                         /* ten seconds, for the time that saving a file takes */
#ifndef FILE_MAX
#define FILE_MAX  (RATE * 2 * 600)            /* a new file every ten minutes: the system keeps an open file in memory */
#endif
#define LIST_MAX  200

typedef struct { WORD tag, channels; DWORD rate, bytesPerSec; WORD align, bits, extra; } WAVEFORMAT;
typedef struct WAVEHDR { char* data; DWORD size, used; QWORD user; DWORD flags, loops; struct WAVEHDR* next; QWORD reserved; } WAVEHDR;
DLLIMP DWORD waveInOpen(HANDLE* h, DWORD device, const WAVEFORMAT* f, QWORD callback, QWORD inst, DWORD flags);
DLLIMP DWORD waveInPrepareHeader(HANDLE h, WAVEHDR* b, DWORD size);
DLLIMP DWORD waveInUnprepareHeader(HANDLE h, WAVEHDR* b, DWORD size);
DLLIMP DWORD waveInAddBuffer(HANDLE h, WAVEHDR* b, DWORD size);
DLLIMP DWORD waveInStart(HANDLE h);
DLLIMP DWORD waveInReset(HANDLE h);
DLLIMP DWORD waveInClose(HANDLE h);
DLLIMP int   JG_MicInfo(char* name, int cap, DWORD* rate, int* channels);
DLLIMP int   JG_MicGain(int percent);
DLLIMP int   JG_LaunchFile(const char* path, char* err, int cap);
DLLIMP HANDLE CreateThread(void* sec, QWORD stack, DWORD (*fn)(void*), void* arg, DWORD flags, DWORD* id);
DLLIMP void  Sleep(DWORD ms);
DLLIMP int   CreateDirectoryA(const char* path, void* sec);
DLLIMP int   DeleteFileA(const char* path);

typedef struct { char name[64]; DWORD size; } ITEM;

static short   g_sound[PARTS][PART];
static WAVEHDR g_part[PARTS];
static char    g_dir[64], g_now[128], g_mic[64], g_status[200];
static volatile int g_want, g_rec, g_quit, g_done, g_level, g_hold, g_new;  /* wish and state of recording */
static volatile DWORD g_samples;              /* of this recording, all its files */
static DWORD   g_status_col, g_mic_rate;
static int     g_mic_state, g_gain, g_mic_channels;
static ITEM    g_item[LIST_MAX]; static int g_items, g_sel = -1, g_scroll;

static void say(DWORD col, const char* s) { g_status_col = col; str_copy(g_status, s, sizeof(g_status)); }

/* ------------------------------------------------------------ the sound thread */
static HANDLE g_file;
static DWORD  g_bytes;

static int wav_head(DWORD bytes)
{
    struct { char riff[4]; DWORD size; char wave[8]; DWORD fmt; WORD tag, ch; DWORD rate, bps; WORD align, bits; char data[4]; DWORD bytes; } h =
        {{'R','I','F','F'}, bytes + 36, {'W','A','V','E','f','m','t',' '}, 16, 1, 1, RATE, RATE * 2, 2, 16, {'d','a','t','a'}, bytes};
    DWORD n = 0;
    return WriteFile(g_file, &h, sizeof(h), &n, 0) && n == sizeof(h);
}

static int file_begin(void)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    CreateDirectoryA(g_dir, 0);
    snprintf(g_now, sizeof(g_now), "%s/녹음_%04d%02d%02d_%02d%02d%02d.wav", g_dir, t.year, t.month, t.day, t.hour, t.minute, t.second);
    g_file = CreateFileA(g_now, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    g_bytes = 0;
    if (g_file == INVALID_HANDLE_VALUE || !g_file) { g_file = 0; return 0; }
    return wav_head(0);
}

static int file_end(void)
{
    int ok;
    if (!g_file) return 1;
    SetFilePointer(g_file, 0, 0, 0);
    ok = wav_head(g_bytes);
    ok &= CloseHandle(g_file) != 0;
    g_file = 0;
    g_new = 1;
    return ok;
}

static void failed(void)
{
    if (g_file) { CloseHandle(g_file); g_file = 0; }
    g_want = g_rec = 0;
    say(COL_DANGER, "파일에 쓰지 못했습니다. 드라이브가 읽기 전용이거나 공간이 모자랍니다.");
    g_new = 1;
}

static void take(const short* s, int n)
{
    int peak = 0;
    DWORD put = 0;
    for (int i = 0; i < n; ++i) { int v = s[i] < 0 ? -s[i] : s[i]; if (v > peak) peak = v; }
    g_level = peak;
    if (peak >= g_hold) g_hold = peak; else g_hold -= (g_hold - peak) / 8 + 1;
    if (g_want && !g_rec)
    {
        g_samples = 0;
        if (!file_begin()) { failed(); return; }
        g_rec = 1;
        say(COL_MUTED, "");
    }
    if (!g_rec) return;
    if (!WriteFile(g_file, s, (DWORD)n * 2, &put, 0) || put != (DWORD)n * 2) { failed(); return; }
    g_bytes += put;
    g_samples += (DWORD)n;
    if (g_bytes >= FILE_MAX && (!file_end() || !file_begin())) failed();
}

static void rec_stop(void)
{
    if (!g_rec) return;
    if (file_end()) { char s[160]; snprintf(s, sizeof(s), "저장했습니다: %s", g_now); say(COL_GOOD, s); g_rec = 0; }
    else failed();
}

static DWORD sound_thread(void* arg)
{
    static const WAVEFORMAT f = {1, 1, RATE, RATE * 2, 2, 16, 0};
    HANDLE in = 0;
    int next = 0;
    (void)arg;
    while (!g_quit)
    {
        if (!in)
        {
            if (waveInOpen(&in, 0, &f, 0, 0, 0)) { in = 0; g_level = g_hold = 0; g_want = 0; Sleep(300); continue; }
            for (int i = 0; i < PARTS; ++i)
            {
                memset(&g_part[i], 0, sizeof(g_part[i]));
                g_part[i].data = (char*)g_sound[i]; g_part[i].size = sizeof(g_sound[i]);
                waveInPrepareHeader(in, &g_part[i], sizeof(WAVEHDR));
                waveInAddBuffer(in, &g_part[i], sizeof(WAVEHDR));
            }
            waveInStart(in);
            next = 0;
        }
        if (g_part[next].flags & 1)
        {
            take(g_sound[next], (int)g_part[next].used / 2);
            waveInAddBuffer(in, &g_part[next], sizeof(WAVEHDR));
            next = (next + 1) % PARTS;
        }
        else
        {
            if (g_mic_state == 0) g_level = g_hold = 0;
            Sleep(15);
        }
        if (!g_want) rec_stop();
    }
    if (in)
    {
        waveInReset(in);
        for (int i = 0; i < PARTS && g_rec && (g_part[next].flags & 1); ++i, next = (next + 1) % PARTS) take(g_sound[next], (int)g_part[next].used / 2);
        waveInClose(in);
    }
    rec_stop();
    g_done = 1;
    return 0;
}

/* -------------------------------------------------------------------- the list */
static void read_list(void)
{
    char p[128];
    FINDDATA fd;
    HANDLE h;
    g_items = 0;
    snprintf(p, sizeof(p), "%s/*", g_dir);
    h = FindFirstFileA(p, &fd);
    if (h != INVALID_HANDLE_VALUE && h)
    {
        do
        {
            ITEM it;
            int i;
            if (!ends_with(fd.name, ".wav") || strlen(fd.name) >= sizeof(it.name)) continue;
            str_copy(it.name, fd.name, sizeof(it.name));
            it.size = fd.sizeLow;
            /* newest first: the names hold the time */
            for (i = 0; i < g_items; ++i)
            {
                const char *a = it.name, *b = g_item[i].name;
                while (*a && *a == *b) ++a, ++b;
                if ((BYTE)*a > (BYTE)*b) break;
            }
            if (i >= LIST_MAX) continue;
            if (g_items < LIST_MAX) ++g_items;
            memmove(&g_item[i + 1], &g_item[i], (QWORD)(g_items - 1 - i) * sizeof(ITEM));
            g_item[i] = it;
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    if (g_sel >= g_items) g_sel = -1;
}

/* --------------------------------------------------------------------- drawing */
enum { B_REC = 1, B_LESS, B_MORE, B_PLAY, B_DELETE };
#define LIST_Y 246
static int rows(void) { return (g_h - LIST_Y - 6) / ROW_H; }

static int buttons(BUTTON* b)
{
    int n = 0;
    b[n++] = (BUTTON){14, 132, 150, 34, B_REC, g_want ? "멈추고 저장" : "녹음 시작"};
    b[n++] = (BUTTON){g_w - 150, 52, 30, 26, B_LESS, "-"};
    b[n++] = (BUTTON){g_w - 44, 52, 30, 26, B_MORE, "+"};
    b[n++] = (BUTTON){g_w - 214, 210, 96, 28, B_PLAY, "재생"};
    b[n++] = (BUTTON){g_w - 110, 210, 96, 28, B_DELETE, "지우기"};
    return n;
}

static void draw(void)
{
    static const char* const why[] = {"USB 마이크가 없습니다. PC의 USB 3 포트(파란색이나 SS 표시)에 꽂으세요.", "", "",
        "이 USB 포트에서는 마이크를 쓸 수 없습니다. USB 3 포트에 꽂으세요.", "마이크를 켜지 못했습니다. 뽑았다가 다시 꽂으세요."};
    BUTTON b[8];
    char s[200];
    int bar, w = g_w - 28;
    if (!cv_ensure()) return;
    cv_fill(0, 0, g_w, g_h, COL_BG);
    if (g_mic_state == 1 || g_mic_state == 2)
    {
        snprintf(s, sizeof(s), "%s  (%u Hz, %s)", g_mic, g_mic_rate, g_mic_channels == 1 ? "모노" : g_mic_channels == 2 ? "스테레오" : "여러 채널");
        cv_text_fit(14, 18, w, COL_TEXT, s);
    }
    else cv_text_fit(14, 18, w, COL_DANGER, why[g_mic_state <= 4 ? g_mic_state : 0]);
    cv_text(14, 57, COL_MUTED, "들어오는 소리");
    cv_text(g_w - 252, 57, COL_MUTED, "소리 키우기");
    snprintf(s, sizeof(s), "%d%%", g_gain);
    cv_center(g_w - 120, 52, 76, 26, COL_TEXT, s);

    /* the square root shows quiet speech too */
    for (bar = 0; bar < w && (QWORD)bar * bar * 32767 < (QWORD)g_level * w * w; ++bar) {}
    cv_box(14, 86, w, 20, COL_PANEL, COL_BORDER);
    if (bar > 2) cv_fill(15, 87, bar - 2, 18, g_level > 32000 ? COL_DANGER : g_level > 23000 ? RGB_W32(217, 119, 6) : COL_GOOD);
    for (bar = 0; bar < w && (QWORD)bar * bar * 32767 < (QWORD)g_hold * w * w; ++bar) {}
    if (bar > 4) cv_fill(bar + 10, 87, 2, 18, COL_TEXT);
    if (g_hold > 32000) cv_text(14, 110, COL_DANGER, "소리가 너무 커서 찌그러집니다. 소리 키우기를 줄이세요.");

    int n = buttons(b);
    for (int i = 0; i < n; ++i) cv_button(&b[i], b[i].id == B_REC);
    if (g_rec)
    {
        DWORD t = g_samples / (RATE / 10);
        snprintf(s, sizeof(s), "녹음 중  %02u:%02u:%02u.%u", t / 36000, t / 600 % 60, t / 10 % 60, t % 10);
        cv_text(180, 141, COL_DANGER, s);
        if (g_mic_state == 0) cv_text_fit(350, 141, g_w - 364, COL_DANGER, "마이크가 뽑혔습니다. 꽂으면 이어집니다.");
    }
    cv_text_fit(14, 180, w, g_rec ? COL_MUTED : g_status_col, g_rec ? g_now : g_status[0] ? g_status : "10분마다 새 파일로 나누어 저장합니다.");

    snprintf(s, sizeof(s), "녹음한 파일 %d개  %s", g_items, g_dir);
    cv_text_fit(14, 216, g_w - 240, COL_TEXT, s);
    cv_fill(0, LIST_Y - 4, g_w, g_h - LIST_Y + 4, COL_PANEL);
    if (g_scroll > g_items - rows()) g_scroll = g_items - rows();
    if (g_scroll < 0) g_scroll = 0;
    for (int i = 0; i < rows() && g_scroll + i < g_items; ++i)
    {
        const ITEM* it = &g_item[g_scroll + i];
        DWORD sec = it->size > 44 ? (it->size - 44) / (RATE * 2) : 0;
        int y = LIST_Y + i * ROW_H;
        if (g_scroll + i == g_sel) cv_fill(4, y, g_w - 8, ROW_H, COL_SELECT);
        cv_text_fit(14, y + 3, g_w - 250, COL_TEXT, it->name);
        snprintf(s, sizeof(s), "%u:%02u   %u.%u MB", sec / 60, sec % 60, it->size >> 20, (it->size >> 10) % 1024 * 10 / 1024);
        cv_text(g_w - 220, y + 3, COL_MUTED, s);
    }
}

/* ----------------------------------------------------------------------- input */
static void play(void)
{
    char p[160];
    if (g_sel < 0) { say(COL_MUTED, "재생할 파일을 목록에서 고르세요."); return; }
    snprintf(p, sizeof(p), "%s/%s", g_dir, g_item[g_sel].name);
    if (!JG_LaunchFile(p, 0, 0)) say(COL_DANGER, "음악 재생 앱을 열지 못했습니다.");
}

static void click(int mx, int my)
{
    BUTTON b[8];
    static DWORD last; static int lastRow;
    int id = button_hit(b, buttons(b), mx, my);
    if (id == B_REC)
    {
        if (!g_want && g_mic_state != 2) { say(COL_DANGER, "마이크에서 소리가 들어오지 않아 녹음할 수 없습니다."); return; }
        g_want = !g_want;
    }
    else if (id == B_LESS || id == B_MORE)
    {
        int step = g_gain < 100 || (g_gain == 100 && id == B_LESS) ? 25 : g_gain < 200 || (g_gain == 200 && id == B_LESS) ? 50 : 100;
        g_gain = JG_MicGain(g_gain + (id == B_MORE ? step : g_gain > step ? -step : 0));
    }
    else if (id == B_PLAY) play();
    else if (id == B_DELETE)
    {
        char p[160], q[200];
        if (g_sel < 0) { say(COL_MUTED, "지울 파일을 목록에서 고르세요."); return; }
        snprintf(p, sizeof(p), "%s/%s", g_dir, g_item[g_sel].name);
        snprintf(q, sizeof(q), "%s 파일을 지울까요?", g_item[g_sel].name);
        if (g_rec && !memcmp(p, g_now, strlen(p) + 1)) { say(COL_DANGER, "지금 녹음하는 파일입니다."); return; }
        if (MessageBoxA(g_win, q, "녹음기", MB_YESNO) != IDYES) return;
        if (!DeleteFileA(p)) say(COL_DANGER, "지우지 못했습니다.");
        g_sel = -1;
        read_list();
    }
    else if (my >= LIST_Y && (my - LIST_Y) / ROW_H + g_scroll < g_items)
    {
        g_sel = (my - LIST_Y) / ROW_H + g_scroll;
        if (GetTickCount() - last < 500 && lastRow == g_sel) play();
        last = GetTickCount(); lastRow = g_sel;
    }
}

static LRESULT recorder_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_PAINT: draw(); cv_present(w); return 0;
        case WM_TIMER:
            g_mic_state = JG_MicInfo(g_mic, sizeof(g_mic), &g_mic_rate, &g_mic_channels);
            if (g_new) { g_new = 0; read_list(); }
            redraw();
            return 0;
        case WM_LBUTTONDOWN: click(LP_X(lp), LP_Y(lp)); redraw(); return 0;
        case WM_MOUSEWHEEL: g_scroll -= WP_WHEEL(wp) / 120 * 3; redraw(); return 0;
        case WM_DESTROY:
            g_quit = 1;
            while (!g_done) Sleep(10);                  /* the recording is saved first */
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcA(w, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    app_dir(g_dir, sizeof(g_dir));
    if (g_dir[1] != ':') g_dir[0] = 'C';
    str_copy(g_dir + 1, ":/Recordings", sizeof(g_dir) - 1);
    g_gain = JG_MicGain(-1);
    g_mic_state = JG_MicInfo(g_mic, sizeof(g_mic), &g_mic_rate, &g_mic_channels);
    read_list();
    app_run(recorder_proc, "JGRecorder", "녹음기", WIN_W, WIN_H);
    app_resizable();
    HANDLE t = CreateThread(0, 256 * 1024, sound_thread, 0, 0, 0);
    if (t) CloseHandle(t); else g_done = 1;
    SetTimer(g_win, 1, 80, 0);
    app_loop();
    cv_free();
    ExitProcess(0);
}
