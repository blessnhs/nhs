/*
 * musicplayer.c - music player for JG OS: WAV (8/16/24/32-bit PCM) and AAC-LC (.aac, ADTS).
 *
 * waveOutWrite does not report when a buffer has been played, so the player keeps its own
 * clock: it sends short pieces and stays LEAD_MS ahead of the time that has passed.
 */
#include "jgapp.h"
#include "VideoCodecs/helix/aacdec.h"

DLLIMP int JG_GetAudioVolume(int* vol, int* muted);
DLLIMP int JG_SetAudioVolume(int vol, int muted);
DLLIMP void srand(unsigned s);
DLLIMP int rand(void);

typedef struct { WORD tag, channels; DWORD rate, bytesPerSec; WORD align, bits, extra; } WAVEFMT;
typedef struct { char* data; DWORD length, recorded; QWORD user; DWORD flags, loops; void* next; QWORD reserved; } WAVEHDR;
DLLIMP UINT waveOutOpen(HANDLE* out, UINT dev, const WAVEFMT* fmt, QWORD cb, QWORD inst, DWORD flags);
DLLIMP UINT waveOutPrepareHeader(HANDLE h, WAVEHDR* hdr, UINT size);
DLLIMP UINT waveOutWrite(HANDLE h, WAVEHDR* hdr, UINT size);
DLLIMP UINT waveOutUnprepareHeader(HANDLE h, WAVEHDR* hdr, UINT size);
DLLIMP UINT waveOutReset(HANDLE h);
DLLIMP UINT waveOutClose(HANDLE h);

/* Needed by the AAC decoder objects */
int _fltused = 0;
void* helix_malloc(int size) { return size >= 0 ? malloc((unsigned)size) : 0; }
void helix_free(void* p) { free(p); }

#define WIN_W 604
#define WIN_H 470
#define MAX_SONGS 300
#define MAX_AAC (32U * 1024 * 1024)
#define LEAD_MS 300
#define PCM_FRAMES 24000        /* largest piece: 200 ms at 96 kHz plus one AAC frame */
#define LIST_Y 200
#define LIST_ROWS ((g_h - LIST_Y - 28) / ROW_H)    /* 11 in the smallest window */
#define LIST_W (g_w - 40)
#define ROW_H 20
#define BAR_X 20
#define BAR_Y 84
#define BAR_W 560

enum { STOPPED, PLAYING, PAUSED };
enum { REPEAT_ALL, REPEAT_ONE, REPEAT_OFF };
enum { ID_PREV = 1, ID_PLAY, ID_STOP, ID_NEXT, ID_REPEAT, ID_SHUFFLE, ID_OPEN, ID_VOL_DOWN, ID_VOL_UP };

static char g_dir[PATH_CAP], g_song[MAX_SONGS][260];
static int g_songs, g_index = -1, g_sel, g_scroll;
static int g_state, g_repeat, g_shuffle, g_errors;
static int g_volume = 50, g_muted;
static char g_status[96] = "열기를 눌러 WAV 또는 AAC 파일을 고르세요.";

/* Current song. Positions are in sample frames. */
static HANDLE g_file = INVALID_HANDLE_VALUE;    /* WAV: read piece by piece */
static BYTE* g_aacData;                         /* AAC: whole file, one offset per frame */
static DWORD* g_aacFrame;
static DWORD g_aacCount, g_aacNext;
static HAACDecoder g_aac;
static DWORD g_dataStart, g_total, g_pos;
static int g_rate, g_channels, g_srcBits, g_srcAlign;
static HANDLE g_out;

static short g_pcm[PCM_FRAMES * 2];
static int g_pcmFrames;                         /* decoded AAC waiting to be sent */
static BYTE g_raw[PCM_FRAMES * 8];
static DWORD g_clock, g_sentMs;                 /* start of the clock, sound sent since then */
static int g_peak[2];

static DWORD rd16(const BYTE* p) { return p[0] | (DWORD)p[1] << 8; }
static DWORD rd32(const BYTE* p) { return rd16(p) | rd16(p + 2) << 16; }
static void say(const char* s) { str_copy(g_status, s, sizeof(g_status)); }
static int is_song(const char* n) { return ends_with(n, ".wav") || ends_with(n, ".aac"); }

/* --------------------------------------------------------------- loading */
static void song_close(void)
{
    if (g_out) { waveOutReset(g_out); waveOutClose(g_out); g_out = 0; }
    if (g_file != INVALID_HANDLE_VALUE) { CloseHandle(g_file); g_file = INVALID_HANDLE_VALUE; }
    if (g_aac) { AACFreeDecoder(g_aac); g_aac = 0; }
    if (g_aacData) { free(g_aacData); g_aacData = 0; }
    if (g_aacFrame) { free(g_aacFrame); g_aacFrame = 0; }
    g_state = STOPPED;
    g_total = g_pos = 0;
    g_pcmFrames = 0;
    g_peak[0] = g_peak[1] = 0;
}

static int read_at(DWORD pos, void* buf, DWORD n)
{
    int high = 0;
    DWORD done = 0;
    SetFilePointer(g_file, (int)pos, &high, 0);
    while (done < n)
    {
        DWORD got = 0;
        if (!ReadFile(g_file, (BYTE*)buf + done, n - done, &got, 0) || !got) break;
        done += got;
    }
    return (int)done;
}

static int wav_open(const char* path)
{
    BYTE h[40];
    DWORD high = 0, size, p = 12;
    g_file = CreateFileA(path, GENERIC_READ, 1, 0, OPEN_EXISTING, 0, 0);
    if (g_file == INVALID_HANDLE_VALUE) return 0;
    size = GetFileSize(g_file, &high);
    if (high || read_at(0, h, 12) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) return 0;
    g_rate = 0;
    while (p < size && size - p >= 8)
    {
        if (read_at(p, h, 8) != 8) return 0;
        DWORD n = rd32(h + 4), room = size - p - 8;
        if (!memcmp(h, "fmt ", 4))
        {
            DWORD want = n < 40 ? n : 40;
            if (want < 16 || read_at(p + 8, h, want) != (int)want) return 0;
            DWORD tag = rd16(h);
            if (tag == 0xFFFE && want >= 26) tag = rd16(h + 24);
            g_channels = (int)rd16(h + 2); g_rate = (int)rd32(h + 4);
            g_srcAlign = (int)rd16(h + 12); g_srcBits = (int)rd16(h + 14);
            if (tag != 1 || (g_srcBits != 8 && g_srcBits != 16 && g_srcBits != 24 && g_srcBits != 32) ||
                g_channels < 1 || g_channels > 8 || g_srcAlign != g_channels * g_srcBits / 8 ||
                g_rate < 4000 || g_rate > 96000) return 0;
        }
        else if (!memcmp(h, "data", 4))
        {
            if (!g_rate) return 0;
            if (n > room) n = room;         /* unfinished recordings carry a wrong length */
            g_dataStart = p + 8;
            g_total = n / (DWORD)g_srcAlign;
            return g_total > 0;
        }
        if (n > room || n + (n & 1) > room) return 0;
        p += 8 + n + (n & 1);
    }
    return 0;
}

static int aac_open(const char* path)
{
    static const int rates[16] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350, 0, 0, 0};
    DWORD size, p = 0, count = 0;
    g_aacData = file_load(path, MAX_AAC, &size);
    if (!g_aacData) return 0;
    /* An ID3 tag may stand in front of the sound */
    if (size > 10 && !memcmp(g_aacData, "ID3", 3))
        p = 10 + ((g_aacData[6] & 127U) << 21 | (g_aacData[7] & 127U) << 14 | (g_aacData[8] & 127U) << 7 | (g_aacData[9] & 127U));
    DWORD first = p;
    for (int pass = 0; pass < 2; ++pass)
    {
        count = 0;
        for (p = first; p < size && size - p >= 7; )
        {
            const BYTE* h = g_aacData + p;
            DWORD len = (h[3] & 3U) << 11 | (DWORD)h[4] << 3 | h[5] >> 5;
            if (h[0] != 0xFF || (h[1] & 0xF6) != 0xF0 || len < 7) { ++p; continue; }
            if (len > size - p) break;
            if (!count && !pass)
            {
                g_rate = rates[h[2] >> 2 & 15];
                g_channels = (int)((h[2] & 1U) << 2 | h[3] >> 6);
                if (!g_rate || g_channels < 1 || g_channels > 2 || (h[2] >> 6) != 1 || (h[6] & 3)) return 0;
            }
            if (pass) g_aacFrame[count] = p;
            ++count;
            p += len;
        }
        if (!count) return 0;
        if (!pass && !(g_aacFrame = (DWORD*)malloc((QWORD)count * 4))) return 0;
    }
    g_aac = AACInitDecoder();
    if (!g_aac) return 0;
    g_srcBits = 16;
    g_aacCount = count; g_aacNext = 0;
    g_total = count * 1024;
    return 1;
}

static int song_open(int i)
{
    char path[PATH_CAP + 260];
    song_close();
    if (i < 0 || i >= g_songs) return 0;
    g_index = g_sel = i;
    if (g_sel < g_scroll) g_scroll = g_sel;
    if (g_sel >= g_scroll + LIST_ROWS) g_scroll = g_sel - LIST_ROWS + 1;
    snprintf(path, sizeof(path), "%s%s", g_dir, g_song[i]);
    if (!(ends_with(path, ".aac") ? aac_open(path) : wav_open(path)))
    {
        song_close();
        say("재생할 수 없는 형식입니다. PCM WAV와 AAC-LC만 됩니다.");
        return 0;
    }
    int outCh = g_channels > 1 ? 2 : 1;
    WAVEFMT f = {1, (WORD)outCh, (DWORD)g_rate, (DWORD)(g_rate * outCh * 2), (WORD)(outCh * 2), 16, 0};
    if (waveOutOpen(&g_out, 0xFFFFFFFFU, &f, 0, 0, 0))
    {
        g_out = 0;
        song_close();
        say("소리 장치를 찾지 못했습니다.");
        return 0;
    }
    g_state = PLAYING;
    g_clock = GetTickCount(); g_sentMs = 0;
    snprintf(g_status, sizeof(g_status), "%d Hz, %s, %d비트", g_rate, g_channels > 1 ? "스테레오" : "모노", g_srcBits);
    return 1;
}

/* --------------------------------------------------------------- playing */
/* Fills g_pcm; returns sample frames, 0 at the end */
static int next_piece(int want)
{
    int outCh = g_channels > 1 ? 2 : 1;
    if (!g_aac)
    {
        if ((DWORD)want > g_total - g_pos) want = (int)(g_total - g_pos);
        int step = g_srcBits / 8, room = (int)sizeof(g_raw) / g_srcAlign;
        if (want > room) want = room;
        if (want <= 0) return 0;
        int got = read_at(g_dataStart + g_pos * (DWORD)g_srcAlign, g_raw, (DWORD)(want * g_srcAlign)) / g_srcAlign;
        for (int i = 0; i < got; ++i)
            for (int c = 0; c < outCh; ++c)
            {
                /* The top 16 bits of the sample; 8-bit WAV is unsigned */
                const BYTE* s = g_raw + i * g_srcAlign + c * step;
                g_pcm[i * outCh + c] = step == 1 ? (short)((s[0] - 128) * 256) : (short)(WORD)rd16(s + step - 2);
            }
        return got;
    }
    static short frame[AAC_MAX_NSAMPS * AAC_MAX_NCHANS * 2];
    while (g_pcmFrames < want && g_aacNext < g_aacCount)
    {
        DWORD at = g_aacFrame[g_aacNext];
        BYTE* in = g_aacData + at;
        int left = (int)((in[3] & 3U) << 11 | (DWORD)in[4] << 3 | in[5] >> 5);
        int samples = 1024 * outCh;
        ++g_aacNext;
        memset(frame, 0, sizeof(frame));    /* a damaged frame becomes silence and keeps the time right */
        if (!AACDecode(g_aac, &in, &left, frame))
        {
            AACFrameInfo info;
            AACGetLastFrameInfo(g_aac, &info);
            if (info.outputSamps != samples) memset(frame, 0, sizeof(frame));
        }
        else AACFlushCodec(g_aac);
        memcpy(g_pcm + g_pcmFrames * outCh, frame, (unsigned)samples * 2);
        g_pcmFrames += 1024;
    }
    return g_pcmFrames < want ? g_pcmFrames : want;
}

static int lead_ms(void) { return (int)(g_sentMs - (GetTickCount() - g_clock)); }

/* What is heard now, not what has been sent */
static DWORD heard(void)
{
    int lead = g_state == PLAYING ? lead_ms() : 0;
    DWORD back = lead > 0 ? (DWORD)((QWORD)lead * (unsigned)g_rate / 1000) : 0;
    return g_pos > back ? g_pos - back : 0;
}

static void seek(DWORD frame)
{
    if (!g_out) return;
    if (frame >= g_total) frame = g_total - 1;
    waveOutReset(g_out);
    if (g_aac)
    {
        g_aacNext = frame / 1024;
        frame = g_aacNext * 1024;
        g_pcmFrames = 0;
        AACFlushCodec(g_aac);
    }
    g_pos = frame;
    g_clock = GetTickCount(); g_sentMs = 0;
}

static void pause(void)
{
    if (g_state == PLAYING)
    {
        /* The device drops what it has not played, so go back to what was heard */
        DWORD p = heard();
        seek(p);
        g_state = PAUSED;
        g_peak[0] = g_peak[1] = 0;
    }
    else if (g_state == PAUSED) { g_state = PLAYING; g_clock = GetTickCount(); g_sentMs = 0; }
}

static int pick_next(int by)
{
    if (!g_songs) return -1;
    if (g_shuffle && g_songs > 1)
    {
        int i = rand() % (g_songs - 1);
        return i >= g_index ? i + 1 : i;
    }
    return ((g_index < 0 ? 0 : g_index + by) + g_songs) % g_songs;
}

static void advance(void)
{
    int last = g_index == g_songs - 1 && !g_shuffle;
    if (g_repeat == REPEAT_OFF && last) { song_close(); say("재생이 끝났습니다."); return; }
    int next = g_repeat == REPEAT_ONE ? g_index : pick_next(1);
    if (song_open(next)) g_errors = 0;
    /* Skip files that cannot be played, but not for ever */
    else if (g_repeat != REPEAT_ONE && ++g_errors < g_songs) { g_state = PLAYING; g_index = next; }
    else g_errors = 0;
}

static void pump(void)
{
    if (g_state != PLAYING) return;
    if (!g_out) { advance(); return; }      /* the song before this one could not be opened */
    int outCh = g_channels > 1 ? 2 : 1;
    int piece = g_rate % 10 ? g_rate / 5 : g_rate / 10;
    DWORD began = GetTickCount();
    if (lead_ms() < 0) { g_clock = began; g_sentMs = 0; }
    /* USB sound waits until the piece is played: never stay here for long */
    while (lead_ms() < LEAD_MS && GetTickCount() - began < 120)
    {
        int n = next_piece(piece);
        if (n <= 0)
        {
            if (lead_ms() <= 0) advance();
            return;
        }
        WAVEHDR h;
        memset(&h, 0, sizeof(h));
        h.data = (char*)g_pcm;
        h.length = (DWORD)(n * outCh * 2);
        waveOutPrepareHeader(g_out, &h, sizeof(h));
        UINT failed = waveOutWrite(g_out, &h, sizeof(h));
        waveOutUnprepareHeader(g_out, &h, sizeof(h));
        if (failed) { pause(); say("소리 장치가 응답하지 않아 멈췄습니다."); return; }
        g_peak[0] = g_peak[1] = 0;
        for (int i = 0; i < n * outCh; ++i)
        {
            int v = g_pcm[i] < 0 ? -g_pcm[i] : g_pcm[i];
            if (v > g_peak[i % outCh]) g_peak[i % outCh] = v;
        }
        if (outCh == 1) g_peak[1] = g_peak[0];
        if (g_aac)
        {
            g_pcmFrames -= n;
            memmove(g_pcm, g_pcm + n * outCh, (unsigned)(g_pcmFrames * outCh) * 2);
        }
        g_pos += (DWORD)n;
        g_sentMs += (DWORD)(n * 1000LL / g_rate);
    }
}

/* -------------------------------------------------------------- playlist */
static int name_after(const char* a, const char* b)
{
    while (*a && low(*a) == low(*b)) { ++a; ++b; }
    return (BYTE)low(*a) > (BYTE)low(*b);
}

/* All songs of a folder ("C:/Music/"), sorted; returns how many */
static int load_folder(const char* dir)
{
    char spec[PATH_CAP + 4];
    FINDDATA fd;
    song_close();
    g_songs = 0; g_index = -1; g_sel = g_scroll = 0;
    str_copy(g_dir, dir, sizeof(g_dir));
    snprintf(spec, sizeof(spec), "%s*", dir);
    HANDLE h = FindFirstFileA(spec, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do
    {
        if ((fd.attributes & FILE_ATTRIBUTE_DIRECTORY) || !is_song(fd.name)) continue;
        int i = g_songs++;
        for (; i > 0 && name_after(g_song[i - 1], fd.name); --i) memcpy(g_song[i], g_song[i - 1], sizeof(g_song[0]));
        str_copy(g_song[i], fd.name, sizeof(g_song[0]));
    } while (g_songs < MAX_SONGS && FindNextFileA(h, &fd));
    FindClose(h);
    return g_songs;
}

static void open_song_file(const char* path)
{
    char dir[PATH_CAP];
    const char* name = base_name(path);
    str_copy(dir, path, sizeof(dir));
    dir[name - path] = 0;
    if (!is_song(path)) { say("WAV와 AAC 파일만 재생합니다."); return; }
    if (!load_folder(dir[0] ? dir : "C:/")) { say("폴더를 읽지 못했습니다."); return; }
    int i = 0;
    while (i < g_songs && (name_after(g_song[i], name) || name_after(name, g_song[i]))) ++i;
    song_open(i < g_songs ? i : 0);
}

/* --------------------------------------------------------------- drawing */
static const BUTTON g_buttons[] = {
    {20, 130, 56, 30, ID_PREV, "이전"}, {80, 130, 76, 30, ID_PLAY, ""}, {160, 130, 56, 30, ID_STOP, "정지"},
    {220, 130, 56, 30, ID_NEXT, "다음"}, {292, 130, 84, 30, ID_REPEAT, ""}, {380, 130, 56, 30, ID_SHUFFLE, "섞기"},
    {452, 130, 26, 30, ID_VOL_DOWN, "-"}, {554, 130, 26, 30, ID_VOL_UP, "+"}, {520, 12, 60, 28, ID_OPEN, "열기"}
};
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

static void time_text(char* out, int cap, DWORD frames)
{
    DWORD s = g_rate ? frames / (DWORD)g_rate : 0;
    snprintf(out, (unsigned)cap, "%u:%02u", s / 60, s % 60);
}

static void draw(void)
{
    static const char* const repeat[3] = {"전체 반복", "한곡 반복", "반복 안함"};
    char s[64];
    if (!cv_ensure()) return;
    cv_fill(0, 0, g_w, g_h, COL_BG);
    cv_text_fit(20, 18, LIST_W - 70, COL_TEXT, g_index >= 0 && g_index < g_songs ? g_song[g_index] : "Music Player");
    cv_text_fit(20, 42, LIST_W - 70, COL_MUTED, g_status);

    DWORD now = g_out ? heard() : 0;
    cv_fill(BAR_X, BAR_Y, BAR_W, 8, COL_BORDER);
    if (g_total) cv_fill(BAR_X, BAR_Y, (int)((QWORD)now * BAR_W / g_total), 8, COL_ACCENT);
    time_text(s, sizeof(s), now);
    cv_text(BAR_X, BAR_Y + 14, COL_MUTED, s);
    time_text(s, sizeof(s), g_total);
    cv_text(BAR_X + BAR_W - text_width(s, (int)strlen(s)), BAR_Y + 14, COL_MUTED, s);
    for (int c = 0; c < 2; ++c)
    {
        cv_fill(200, BAR_Y + 16 + c * 8, 200, 5, COL_BORDER);
        cv_fill(200, BAR_Y + 16 + c * 8, g_peak[c] * 200 / 32768, 5, g_peak[c] > 29000 ? COL_DANGER : COL_GOOD);
    }
    for (int i = 0; i < COUNT(g_buttons); ++i)
    {
        BUTTON b = g_buttons[i];
        if (b.id == ID_PLAY) b.label = g_state == PLAYING ? "일시정지" : "재생";
        if (b.id == ID_REPEAT) b.label = repeat[g_repeat];
        cv_button(&b, b.id == ID_PLAY || (b.id == ID_SHUFFLE && g_shuffle));
    }
    snprintf(s, sizeof(s), "%d%%", g_volume);
    cv_center(478, 130, 76, 30, COL_TEXT, g_muted ? "음소거" : s);

    snprintf(s, sizeof(s), "%d곡", g_songs);
    cv_text(20, 176, COL_MUTED, s);
    cv_text_fit(80, 176, LIST_W - 60, COL_MUTED, g_dir);
    cv_box(20, LIST_Y - 2, LIST_W, LIST_ROWS * ROW_H + 4, COL_PANEL, COL_BORDER);
    for (int r = 0; r < LIST_ROWS && r + g_scroll < g_songs; ++r)
    {
        int i = r + g_scroll, y = LIST_Y + r * ROW_H;
        if (i == g_sel) cv_fill(21, y, LIST_W - 2, ROW_H, COL_SELECT);
        cv_text_fit(32, y + 2, LIST_W - 20, i == g_index ? COL_ACCENT : COL_TEXT, g_song[i]);
    }
}

/* ----------------------------------------------------------------- input */
static void change_volume(int by)
{
    g_volume += by;
    if (g_volume < 0) g_volume = 0;
    if (g_volume > 100) g_volume = 100;
    g_muted = 0;
    JG_SetAudioVolume(g_volume, 0);
}

static void play_index(int i) { g_errors = 0; song_open(i); }

static void command(int id)
{
    char path[PATH_CAP] = "";
    switch (id)
    {
        case ID_OPEN: if (ask_path(path, "Open a song (its folder becomes the list)", 0)) open_song_file(path); break;
        case ID_PLAY:
            if (g_state == STOPPED || !g_out) { if (g_songs) play_index(g_sel); }
            else pause();
            break;
        case ID_STOP: song_close(); say("정지"); break;
        case ID_PREV:
            if (g_out && heard() > (DWORD)g_rate * 3) seek(0);
            else if (g_songs) play_index(pick_next(-1));
            break;
        case ID_NEXT: if (g_songs) play_index(pick_next(1)); break;
        case ID_REPEAT: g_repeat = (g_repeat + 1) % 3; break;
        case ID_SHUFFLE: g_shuffle = !g_shuffle; break;
        case ID_VOL_DOWN: change_volume(-5); break;
        case ID_VOL_UP: change_volume(5); break;
    }
}

static void click(int x, int y)
{
    static int lastRow = -1;
    static DWORD lastTime;
    int id = button_hit(g_buttons, COUNT(g_buttons), x, y);
    if (id) { command(id); return; }
    if (g_out && in_box(x, y, BAR_X, BAR_Y - 6, BAR_W, 20))
    {
        seek((DWORD)((QWORD)g_total * (unsigned)(x - BAR_X) / BAR_W));
        return;
    }
    if (!in_box(x, y, 20, LIST_Y, LIST_W, LIST_ROWS * ROW_H)) return;
    int row = g_scroll + (y - LIST_Y) / ROW_H;
    if (row >= g_songs) return;
    DWORD t = GetTickCount();
    g_sel = row;
    if (row == lastRow && t - lastTime < 500) { play_index(row); lastRow = -1; }
    else { lastRow = row; lastTime = t; }
}

static void move_sel(int by)
{
    g_sel += by;
    if (g_sel >= g_songs) g_sel = g_songs - 1;
    if (g_sel < 0) g_sel = 0;
    if (g_sel < g_scroll) g_scroll = g_sel;
    if (g_sel >= g_scroll + LIST_ROWS) g_scroll = g_sel - LIST_ROWS + 1;
}

static LRESULT music_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    static DWORD drawn;
    switch (msg)
    {
        case WM_PAINT: draw(); cv_present(w); return 0;
        case WM_TIMER:
            pump();
            if (g_state == PLAYING && GetTickCount() - drawn >= 200) { drawn = GetTickCount(); redraw(); }
            return 0;
        case WM_LBUTTONDOWN: click(LP_X(lp), LP_Y(lp)); redraw(); return 0;
        case WM_MOUSEWHEEL:
            if (LP_Y(lp) < LIST_Y) change_volume(WP_WHEEL(wp) > 0 ? 5 : -5);
            else
            {
                g_scroll += WP_WHEEL(wp) > 0 ? -3 : 3;
                if (g_scroll > g_songs - LIST_ROWS) g_scroll = g_songs - LIST_ROWS;
                if (g_scroll < 0) g_scroll = 0;
            }
            redraw();
            return 0;
        case WM_KEYDOWN:
            switch ((int)wp)
            {
                case ' ': command(ID_PLAY); break;
                case VK_RETURN: if (g_songs) play_index(g_sel); break;
                case VK_UP: move_sel(-1); break;
                case VK_DOWN: move_sel(1); break;
                case VK_LEFT: if (g_out) { DWORD p = heard(), s = (DWORD)g_rate * 5; seek(p > s ? p - s : 0); } break;
                case VK_RIGHT: if (g_out) seek(heard() + (DWORD)g_rate * 5); break;
                case 'N': command(ID_NEXT); break;
                case 'P': command(ID_PREV); break;
                case 'S': command(ID_SHUFFLE); break;
                case 'R': command(ID_REPEAT); break;
                case 'O': command(ID_OPEN); break;
            }
            redraw();
            return 0;
        case WM_DESTROY: song_close(); cv_free(); PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(w, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    char path[PATH_CAP];
    srand(GetTickCount());
    JG_GetAudioVolume(&g_volume, &g_muted);
    app_run(music_proc, "JGMusic", "Music Player", WIN_W, WIN_H);
    app_resizable();
    if (arg_path(path, sizeof(path))) open_song_file(path);
    else if (!load_folder("C:/Music/")) load_folder("C:/");
    SetTimer(g_win, 1, 30, 0);
    app_loop();
}
