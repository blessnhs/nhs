/*
 * print.c - prints texts, pictures and PDF files on a printer in the network, without a driver for the printer:
 * IPP with PWG Raster (IPP Everywhere, Mopria) or Apple Raster (AirPrint). The work is in print_core.h.
 */
#include "utf8_euckr.h"
#include "jgapp.h"
#include "jgfield.h"
#include "jgnet.h"
#include "img_decode.h"
#include "print_core.h"

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define WIN_W   900
#define WIN_H   660
#define LEFT_W  430
#define LIST_Y  118
#define LIST_N  5
#define ROW_H   24
#define OPT_Y   306

typedef struct { DWORD size; int w, h; WORD planes, bits; DWORD compression, imageSize; int xppm, yppm; DWORD used, important, colors[4]; } BMPINFO;
DLLIMP int StretchDIBits(HDC hdc, int xD, int yD, int dW, int dH, int xS, int yS, int sW, int sH, const void* bits, const void* bmi, UINT usage, DWORD rop);
DLLIMP int bind(int s, const void* name, int len);
DLLIMP int sendto(int s, const char* buf, int len, int flags, const void* to, int tolen);
DLLIMP int recvfrom(int s, char* buf, int len, int flags, void* from, int* fromlen);
int _fltused;

enum { F_ADDR, F_FROM, F_TO, FIELDS };
enum { B_OPEN = 1, B_FIND, B_ASK, B_PAPER, B_COLOR, B_SIDES, B_LESS, B_MORE, B_SMALL, B_LARGE, B_FONT, B_PRINT, B_PREV, B_NEXT };
enum { W_NONE, W_FIND, W_ASK, W_PRINT };

static FIELD  g_f[FIELDS];
static int    g_focus = F_ADDR;
static DOC    g_doc;
static PRINTER g_prn;
static FINDER g_find;
static int    g_copies = 1, g_color = 1, g_sides, g_page, g_bad, g_paperSet;
static char   g_status[240] = "프린터 주소를 적거나 [프린터 찾기]를 누르세요.";
static char   g_dir[PATH_CAP];
static volatile int g_run, g_done, g_ok, g_stop, g_sent, g_progress, g_total;
static char   g_result[240];
static char   g_live[160];                              /* what the printer says while it prints */
static BYTE*  g_prev; static int g_prevW, g_prevH, g_prevKey = -1;

static void say(const char* s, int bad) { str_copy(g_status, s, sizeof(g_status)); g_bad = bad; }

/* -------------------------------------------------------------------- network */
static NET g_net;
static int  io_open(void* c, const char* host, int port) { char err[160]; (void)c; return net_open(&g_net, host, port, 0, &g_stop, err, sizeof(err)); }
static int  io_send(void* c, const void* d, int n) { (void)c; return net_send(&g_net, d, n); }
static int  io_recv(void* c, void* d, int cap, DWORD ms) { (void)c; return net_recv(&g_net, d, cap, ms); }
static void io_close(void* c) { (void)c; net_close(&g_net); }
static const PIO g_io = {0, io_open, io_send, io_recv, io_close};

static void find_printers(void)
{
    BYTE buf[2048];
    SOCKADDR_IN a, from;
    DWORD on = 1, start = GetTickCount(), next = 0;
    int fd = socket(2, 2, 0), asked = 0;
    g_find.n = g_find.as = 0;
    if (fd <= 0) return;
    memset(&a, 0, sizeof(a));
    a.family = 2;
    bind(fd, &a, sizeof(a));                            /* the answers come from other addresses than the one that is asked */
    ioctlsocket(fd, (int)0x8004667EU, &on);
    a.ip = inet_addr("224.0.0.251");
    a.port = (WORD)(5353 << 8 | 5353 >> 8);
    while (!g_stop && GetTickCount() - start < 4000)
    {
        int len = sizeof(from), k;
        if (GetTickCount() - start >= next)
        {
            int who = -1;
            for (int i = 0; i < g_find.n && who < 0; ++i) if (!g_find.f[(i + asked) % g_find.n].port || !g_find.f[(i + asked) % g_find.n].answered) who = (i + asked) % g_find.n;
            ++asked;
            k = mdns_question(buf, who < 0 ? 0 : g_find.f[who].id);
            sendto(fd, (const char*)buf, k, 0, &a, sizeof(a));
            next += 400;
        }
        k = recvfrom(fd, (char*)buf, sizeof(buf), 0, &from, &len);
        if (k > 0) { mdns_answer(&g_find, buf, k, from.ip); continue; }
        Sleep(5);
    }
    closesocket(fd);
}

/* "192.168.0.20", "192.168.0.20:631/ipp/print", "ipp://printer/ipp" */
static void read_address(PRINTER* p, const char* s)
{
    int i = 0, k = 0;
    memset(p, 0, sizeof(*p));
    p->port = 631;
    for (int j = 0; s[j]; ++j) if (s[j] == ':' && s[j + 1] == '/' && s[j + 2] == '/') { i = j + 3; break; }
    while (s[i] == ' ') ++i;
    while (s[i] && s[i] != ':' && s[i] != '/' && s[i] != ' ' && k < (int)sizeof(p->host) - 1) p->host[k++] = s[i++];
    if (s[i] == ':') { p->port = pc_num(s + i + 1); while (s[i] && s[i] != '/') ++i; }
    if (s[i] == '/' && s[i + 1]) str_copy(p->path, s + i, sizeof(p->path));
    if (p->port <= 0 || p->port > 65535) p->port = 631;
}

static void cfg_path(char* out) { app_dir(out, PATH_CAP); int n = (int)strlen(out); str_copy(out + n, "print.cfg", PATH_CAP - n); }

static DWORD worker(void* arg)
{
    IPP_RESULT r;
    (void)arg;
    g_ok = 0;
    g_result[0] = 0;
    if (g_run == W_FIND) { find_printers(); g_ok = 1; }
    else if (g_run == W_ASK)
    {
        g_ok = printer_ask(&g_io, &g_prn, &r);
        if (!g_ok) str_copy(g_result, r.message, sizeof(g_result));
    }
    else
    {
        JOB j;
        memset(&j, 0, sizeof(j));
        j.d = &g_doc; j.r.color = g_color; j.r.duplex = g_sides; j.copies = g_copies; j.stop = &g_stop; j.page = &g_progress; j.total = &g_total;
        j.from = pc_num(g_f[F_FROM].s) - 1; j.to = pc_num(g_f[F_TO].s) - 1;
        if (g_doc.kind != DOC_PDF)
        {
            if (j.from < 0) j.from = 0;
            if (j.to < 0 || j.to >= g_doc.pages) j.to = g_doc.pages - 1;
            if (j.from > j.to) j.from = j.to;
        }
        else if (j.from < 0 && j.to < 0) j.from = j.to = 0;
        else { if (j.from < 0) j.from = 0; if (j.to < j.from) j.to = 99998; }
        PRINTER now = g_prn;
        if (printer_ask(&g_io, &now, &r))
        {
            if (now.refuses) str_copy(g_result, "프린터가 지금 인쇄를 받지 않습니다.", sizeof(g_result));
            else if (job_send(&g_io, &now, &j, &r))
            {
                int job = r.jobId, lost = 0;
                g_sent = 1;
                for (DWORD start = GetTickCount(); GetTickCount() - start < 30 * 60000; )
                {
                    if (g_stop)
                    {
                        g_stop = 0;
                        job_ask(&g_io, &now, job, 8, &r);
                        str_copy(g_result, "인쇄를 취소했습니다.", sizeof(g_result));
                        break;
                    }
                    if (job && !job_ask(&g_io, &now, job, 9, &r))
                    {
                        if (r.status == 0x406) { g_ok = 1; break; }     /* finished and forgotten */
                        if (++lost > 5) { str_copy(g_result, "보냈지만 프린터의 상태를 알 수 없습니다.", sizeof(g_result)); break; }
                    }
                    else
                    {
                        lost = 0;
                        if (!job || r.jobState == 9) { g_ok = 1; break; }
                        if (r.jobState == 7 || r.jobState == 8)
                        {
                            const char* t = reason_text(r.reasons);
                            snprintf(g_result, sizeof(g_result), "프린터가 인쇄를 멈췄습니다%s%s.", t ? ": " : "", t ? t : "");
                            break;
                        }
                        PRINTER see = now;
                        IPP_RESULT q;
                        const char* t = printer_ask(&g_io, &see, &q) ? reason_text(see.reasons) : 0;
                        str_copy(g_live, t ? t : r.jobState == 5 ? "프린터가 인쇄하고 있습니다." : "프린터에서 차례를 기다립니다.", sizeof(g_live));
                    }
                    for (int i = 0; i < 40 && !g_stop; ++i) Sleep(50);
                }
            }
            else str_copy(g_result, r.message, sizeof(g_result));
        }
        else str_copy(g_result, r.message, sizeof(g_result));
    }
    g_done = 1;
    return 0;
}

static void start(int what)
{
    if (g_run) return;
    for (int i = 0; i < FIELDS; ++i) fd_commit(&g_f[i]);
    if (what == W_ASK)
    {
        if (!g_f[F_ADDR].len) { say("프린터 주소를 적으세요. 예: 192.168.0.20", 1); g_focus = F_ADDR; return; }
        read_address(&g_prn, g_f[F_ADDR].s);
        say("프린터에 물어보는 중...", 0);
    }
    if (what == W_FIND) say("프린터를 찾는 중... (4초)", 0);
    if (what == W_PRINT)
    {
        if (g_doc.kind == DOC_NONE) { say("인쇄할 파일을 여세요.", 1); return; }
        if (!g_prn.known) { say("먼저 프린터를 고르세요.", 1); return; }
        say("보내는 중...", 0);
    }
    g_done = g_stop = g_sent = g_progress = g_total = 0;
    g_live[0] = 0;
    g_run = what;
    HANDLE t = CreateThread(0, 1024 * 1024, worker, 0, 0, 0);
    if (t) CloseHandle(t); else { g_run = 0; say("시작하지 못했습니다.", 1); }
}

static void finish(void)
{
    char s[240], cfg[PATH_CAP];
    int what = g_run;
    g_run = 0; g_done = 0;
    if (what == W_FIND)
    {
        if (g_find.n) { snprintf(s, sizeof(s), "프린터 %d대를 찾았습니다. 목록에서 고르세요.", g_find.n); say(s, 0); }
        else say("찾지 못했습니다. 프린터 화면에 나오는 IP 주소를 적고 [확인]을 누르세요.", 1);
    }
    else if (what == W_ASK && g_ok)
    {
        const char* t = reason_text(g_prn.reasons);
        if (!g_paperSet) { g_doc.paper = g_prn.paper; }
        g_doc.margin = g_prn.margin;
        doc_layout(&g_doc);
        g_prevKey = -1;
        if (!g_prn.color) g_color = 0;
        if (!g_prn.duplex) g_sides = 0;
        snprintf(s, sizeof(s), "%s%s%s", t ? t : "인쇄할 수 있습니다", t ? " (프린터 상태)" : "", ".");
        say(s, t != 0);
        cfg_path(cfg);
        file_save(cfg, g_f[F_ADDR].s, (DWORD)g_f[F_ADDR].len);
    }
    else if (what == W_PRINT && g_ok)
    {
        say("인쇄를 마쳤습니다.", 0);
        JG_Notify(g_win, "인쇄", g_doc.title);
    }
    else
    {
        say(g_result[0] ? g_result : "실패했습니다.", 1);
        if (what == W_PRINT) JG_Notify(g_win, "인쇄 실패", g_status);
    }
}

/* --------------------------------------------------------------------- the file */
static FONT* load_font(int i)
{
    char p[PATH_CAP];
    DWORD n;
    str_copy(p, g_dir, sizeof(p));                      /* X:/WinApps/ */
    int k = (int)strlen(p);
    snprintf(p + k, sizeof(p) - (QWORD)k, "Fonts/%s", g_fontFile[i]);
    BYTE* d = file_load(p, 64 * 1024 * 1024, &n);
    FONT* f = d ? font_open(d, n) : 0;
    free(d);
    return f;
}

static void open_file(const char* path)
{
    DWORD n;
    char s[240];
    BYTE* d = file_load(path, 200 * 1024 * 1024, &n);
    int paper = g_doc.paper, margin = g_doc.margin;
    doc_free(&g_doc);
    g_doc.paper = paper; g_doc.margin = margin;
    g_page = 0; g_prevKey = -1;
    fd_set(&g_f[F_FROM], ""); fd_set(&g_f[F_TO], "");
    str_copy(g_doc.title, base_name(path), sizeof(g_doc.title));
    if (!d) { say("파일을 열 수 없습니다.", 1); return; }
    if (n > 5 && !memcmp(d, "%PDF-", 5)) { g_doc.kind = DOC_PDF; g_doc.raw = d; g_doc.rawLen = (int)n; }
    else if (img_decode_any(d, n, IMG_ANY_DIM, RGB_W32(255, 255, 255), &g_doc.pw, &g_doc.ph, &g_doc.px, 0)) { g_doc.kind = DOC_IMAGE; free(d); }
    else
    {
        static const char* const no[] = {".docx", ".xlsx", ".pptx", ".hwp", ".hwpx", ".zip", ".exe", ".mp4", ".mp3"};
        int skip = n >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF ? 3 : 0, bad = n > 8 * 1024 * 1024;
        for (int i = 0; i < COUNT(no); ++i) bad |= ends_with(path, no[i]);
        for (DWORD i = 0; i < n && !bad; ++i) bad = !d[i];
        if (bad) { free(d); say("이 파일은 인쇄할 수 없습니다. 글, 그림, PDF 파일만 됩니다.", 1); return; }
        if (utf8_valid((char*)d + skip, (int)n - skip))
        {
            g_doc.text = (char*)d; g_doc.len = (int)n - skip;
            memmove(d, d + skip, (QWORD)(g_doc.len + 1));
        }
        else
        {
            int cap = (int)n * 3 / 2 + 16;
            g_doc.text = (char*)malloc((QWORD)cap);
            if (g_doc.text) g_doc.len = utf8_from_euckr((char*)d, (int)n, g_doc.text, cap);
            free(d);
        }
        g_doc.kind = g_doc.text ? DOC_TEXT : DOC_NONE;
        static const char* const code[] = {".c", ".h", ".cpp", ".py", ".js", ".java", ".sh", ".bat", ".ps1", ".log", ".csv", ".asm"};
        g_doc.mono = 0;
        for (int i = 0; i < COUNT(code); ++i) g_doc.mono |= ends_with(path, code[i]);
    }
    if (g_doc.kind == DOC_NONE || !doc_layout(&g_doc)) { doc_free(&g_doc); say("메모리가 부족합니다.", 1); return; }
    snprintf(s, sizeof(s), "%s 파일을 열었습니다.%s", g_doc.kind == DOC_PDF ? "PDF" : g_doc.kind == DOC_IMAGE ? "그림" : "글", g_prn.known ? "" : " 프린터를 고르세요.");
    say(s, 0);
}

/* The preview is drawn like the page itself, only smaller. Not while the other thread uses the document. */
static void make_preview(int w, int h)
{
    const PAPER* p = &g_paper[g_doc.paper];
    int key = g_page * 64 + (g_color && (!g_prn.known || g_prn.color) ? 1 : 0) + w * 7919 + h * 104729;
    PAGE page;
    if (g_run == W_PRINT || g_doc.kind == DOC_NONE || g_doc.kind == DOC_PDF || key == g_prevKey) return;
    float a = (float)w * 2540.0f / (float)p->w, b = (float)h * 2540.0f / (float)p->h;
    free(g_prev);
    g_prev = 0;
    g_prevKey = key;
    if (!doc_render(&g_doc, g_page, a < b ? a : b, &page)) return;
    g_prev = (BYTE*)malloc((QWORD)page.w * (QWORD)page.h * 4);
    g_prevW = page.w; g_prevH = page.h;
    for (int i = 0; g_prev && i < page.w * page.h; ++i)
    {
        const BYTE* s = page.rgb + i * 3;
        BYTE grey = (BYTE)((s[0] * 77 + s[1] * 150 + s[2] * 29 + 128) >> 8), *o = g_prev + i * 4;
        if (key & 1) { o[0] = s[2]; o[1] = s[1]; o[2] = s[0]; } else o[0] = o[1] = o[2] = grey;
        o[3] = 255;
    }
    free(page.rgb);
}

/* --------------------------------------------------------------------- drawing */
static int field_x(int i) { return i == F_ADDR ? 84 : i == F_FROM ? 84 : 158; }
static int field_y(int i) { return i == F_ADDR ? 50 : OPT_Y + 136; }
static int field_w(int i) { return i == F_ADDR ? LEFT_W - 84 - 76 : 52; }

static int buttons(BUTTON* b)
{
    static char paper[40];
    int n = 0, y = OPT_Y;
    snprintf(paper, sizeof(paper), "%s", g_paper[g_doc.paper].label);
    b[n++] = (BUTTON){LEFT_W - 70, 12, 60, 28, B_OPEN, "열기"};
    b[n++] = (BUTTON){LEFT_W - 70, 49, 60, 28, B_ASK, "확인"};
    b[n++] = (BUTTON){84, 84, 130, 28, B_FIND, "프린터 찾기"};
    b[n++] = (BUTTON){84, y, 110, 28, B_PAPER, paper};
    b[n++] = (BUTTON){284, y, 110, 28, B_COLOR, g_color ? "컬러" : "흑백"};
    b[n++] = (BUTTON){84, y + 34, 110, 28, B_SIDES, g_sides ? "양면" : "한 면"};
    b[n++] = (BUTTON){284, y + 34, 28, 28, B_LESS, "-"};
    b[n++] = (BUTTON){366, y + 34, 28, 28, B_MORE, "+"};
    b[n++] = (BUTTON){84, y + 68, 110, 28, B_FONT, g_doc.mono ? "고정폭" : "보통"};
    b[n++] = (BUTTON){284, y + 68, 28, 28, B_SMALL, "-"};
    b[n++] = (BUTTON){366, y + 68, 28, 28, B_LARGE, "+"};
    b[n++] = (BUTTON){84, OPT_Y + 184, 200, 36, B_PRINT, g_run == W_PRINT ? "취소" : "인쇄"};
    b[n++] = (BUTTON){LEFT_W + 16, 12, 60, 28, B_PREV, "이전"};
    b[n++] = (BUTTON){LEFT_W + 82, 12, 60, 28, B_NEXT, "다음"};
    return n;
}

static void draw(void)
{
    BUTTON b[20];
    char s[200];
    if (!cv_ensure()) return;
    cv_fill(0, 0, g_w, g_h, COL_BG);
    cv_text(12, 18, COL_TEXT, "파일");
    cv_text_fit(84, 18, LEFT_W - 164, g_doc.kind ? COL_TEXT : COL_MUTED, g_doc.kind ? g_doc.title : "글, 그림, PDF 파일을 여세요");
    cv_text(12, 55, COL_TEXT, "프린터");
    fd_draw(&g_f[F_ADDR], field_x(F_ADDR), field_y(F_ADDR), field_w(F_ADDR), g_focus == F_ADDR);
    int n = buttons(b);
    for (int i = 0; i < n; ++i) cv_button(&b[i], b[i].id == B_PRINT && (g_run == W_PRINT || (!g_run && g_doc.kind && g_prn.known)));

    cv_box(12, LIST_Y, LEFT_W - 24, LIST_N * ROW_H + 6, COL_PANEL, COL_BORDER);
    if (!g_find.n || g_run == W_FIND) cv_text(22, LIST_Y + 8, COL_MUTED, "찾은 프린터가 여기에 나옵니다.");
    for (int i = 0; i < g_find.n && i < LIST_N && g_run != W_FIND; ++i)
    {
        const BYTE* ip = (const BYTE*)&g_find.f[i].ip;
        char name[128];
        int k = 0;
        for (const char* p = g_find.f[i].id; *p && k < 126; ++p) { if (pc_begins(p, "._ipp.")) break; if (*p == '\\' && p[1]) ++p; name[k++] = *p; }
        name[k] = 0;
        cv_text_fit(22, LIST_Y + 7 + i * ROW_H, 250, COL_TEXT, name);
        snprintf(s, sizeof(s), "%d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);
        cv_text(284, LIST_Y + 7 + i * ROW_H, COL_MUTED, s);
    }
    if (g_prn.known)
    {
        cv_text_fit(12, LIST_Y + 136, LEFT_W - 24, COL_ACCENT, g_prn.name[0] ? g_prn.name : g_prn.host);
        snprintf(s, sizeof(s), "%s, %s, %s", g_prn.color ? "컬러" : "흑백", g_prn.duplex ? "양면 됨" : "한 면만", g_prn.pwg ? "IPP Everywhere" : g_prn.urf ? "AirPrint" : g_prn.pdf ? "PDF만 됨" : "지원하지 않는 방식");
        cv_text(12, LIST_Y + 156, COL_MUTED, s);
    }
    cv_text(12, OPT_Y + 6, COL_TEXT, "용지"); cv_text(212, OPT_Y + 6, COL_TEXT, "색");
    cv_text(12, OPT_Y + 40, COL_TEXT, "면"); cv_text(212, OPT_Y + 40, COL_TEXT, "부수");
    snprintf(s, sizeof(s), "%d", g_copies); cv_center(312, OPT_Y + 34, 54, 28, COL_TEXT, s);
    cv_text(12, OPT_Y + 74, COL_TEXT, "글꼴"); cv_text(212, OPT_Y + 74, COL_TEXT, "크기");
    snprintf(s, sizeof(s), "%d.%d", (int)(g_doc.size * 2) / 2, (int)(g_doc.size * 2) % 2 * 5); cv_center(312, OPT_Y + 68, 54, 28, COL_TEXT, s);
    cv_text(84, OPT_Y + 108, COL_MUTED, "글꼴과 크기는 글 파일에만 씁니다.");
    cv_text(12, OPT_Y + 141, COL_TEXT, "페이지");
    for (int i = F_FROM; i <= F_TO; ++i) fd_draw(&g_f[i], field_x(i), field_y(i), field_w(i), g_focus == i);
    cv_text(143, OPT_Y + 141, COL_TEXT, "~");
    cv_text(222, OPT_Y + 141, COL_MUTED, "비우면 전체");

    int y = OPT_Y + 236;
    if (g_run == W_PRINT)
    {
        if (g_sent) str_copy(s, g_live[0] ? g_live : "보냈습니다.", sizeof(s));
        else if (g_total) snprintf(s, sizeof(s), "보내는 중: %d / %d 페이지", g_progress > g_total ? g_total : g_progress, g_total);
        else str_copy(s, "보내는 중...", sizeof(s));
        cv_text_fit(12, y, LEFT_W - 20, COL_ACCENT, s);
    }
    else
    {
        /* two lines */
        int k = 0, w = 0, len = (int)strlen(g_status);
        while (k < len) { int c = ch_bytes(g_status + k, len - k), cw = c > 1 ? 16 : 8; if (w + cw > LEFT_W - 24) break; w += cw; k += c; }
        cv_textn(12, y, g_bad ? COL_DANGER : COL_MUTED, g_status, k);
        cv_text_fit(12, y + 20, LEFT_W - 24, g_bad ? COL_DANGER : COL_MUTED, g_status + k);
    }

    int px = LEFT_W + 8, py = 48, pw = g_w - px - 10, ph = g_h - py - 10;
    cv_fill(LEFT_W, 0, 1, g_h, COL_BORDER);
    cv_fill(px, py, pw, ph, RGB_W32(148, 163, 184));
    make_preview(pw - 16, ph - 16);
    if (g_doc.kind == DOC_PDF)
    {
        cv_center(px, py, pw, ph - 24, COL_WHITE, "PDF는 프린터가 직접 그립니다.");
        cv_center(px, py, pw, ph + 24, COL_WHITE, "내용은 PDF 보기 앱에서 보세요.");
    }
    else if (g_doc.kind && g_prev)
    {
        BMPINFO bi;
        memset(&bi, 0, sizeof(bi));
        bi.size = 40; bi.w = g_prevW; bi.h = -g_prevH; bi.planes = 1; bi.bits = 32;
        StretchDIBits(g_dc, px + (pw - g_prevW) / 2, py + (ph - g_prevH) / 2, g_prevW, g_prevH, 0, 0, g_prevW, g_prevH, g_prev, &bi, 0, SRCCOPY);
    }
    if (g_doc.pages) { snprintf(s, sizeof(s), "%d / %d 페이지", g_page + 1, g_doc.pages); cv_text(LEFT_W + 156, 18, COL_TEXT, s); }
}

/* ---------------------------------------------------------------------- input */
static void relayout(void) { doc_layout(&g_doc); g_prevKey = -1; if (g_page >= g_doc.pages) g_page = g_doc.pages ? g_doc.pages - 1 : 0; }

static void command(int id)
{
    static char path[PATH_CAP];
    if (id == B_PRINT && g_run == W_PRINT) { g_stop = 1; return; }
    if (g_run == W_PRINT) return;
    if (id == B_PREV && g_page > 0) --g_page;
    if (id == B_NEXT && g_page + 1 < g_doc.pages) ++g_page;
    if (g_run) return;
    if (id == B_OPEN && ask_path(path, "인쇄할 파일", 0)) open_file(path);
    else if (id == B_FIND) start(W_FIND);
    else if (id == B_ASK) start(W_ASK);
    else if (id == B_PRINT) start(W_PRINT);
    else if (id == B_PAPER)
    {
        for (int i = 0; i < COUNT(g_paper); ++i)
        {
            g_doc.paper = (g_doc.paper + 1) % COUNT(g_paper);
            if (!g_prn.known || g_prn.papers >> g_doc.paper & 1) break;
        }
        g_paperSet = 1;
        relayout();
    }
    else if (id == B_COLOR)
    {
        if (g_prn.known && !g_prn.color) say("이 프린터는 흑백만 됩니다.", 1); else g_color = !g_color;
    }
    else if (id == B_SIDES)
    {
        if (g_prn.known && !g_prn.duplex) say("이 프린터는 양면 인쇄를 하지 못합니다.", 1); else g_sides = !g_sides;
    }
    else if (id == B_LESS && g_copies > 1) --g_copies;
    else if (id == B_MORE && g_copies < 99) ++g_copies;
    else if (id == B_FONT) { g_doc.mono = !g_doc.mono; relayout(); }
    else if (id == B_SMALL && g_doc.size > 6) { g_doc.size -= 0.5f; relayout(); }
    else if (id == B_LARGE && g_doc.size < 40) { g_doc.size += 0.5f; relayout(); }
}

static void click(int mx, int my)
{
    BUTTON b[20];
    int id = button_hit(b, buttons(b), mx, my);
    if (id) { command(id); return; }
    if (g_run) return;
    for (int i = 0; i < FIELDS; ++i)
        if (in_box(mx, my, field_x(i), field_y(i), field_w(i), 26)) { fd_commit(&g_f[g_focus]); g_focus = i; fd_click(&g_f[i], field_x(i), field_w(i), mx); return; }
    int row = in_box(mx, my, 12, LIST_Y + 3, LEFT_W - 24, LIST_N * ROW_H) ? (my - LIST_Y - 3) / ROW_H : -1;
    if (row >= 0 && row < g_find.n)
    {
        char s[200];
        const FOUND* f = &g_find.f[row];
        const BYTE* ip = (const BYTE*)&f->ip;
        snprintf(s, sizeof(s), "%d.%d.%d.%d:%d%s", ip[0], ip[1], ip[2], ip[3], f->port ? f->port : 631, f->path);
        fd_set(&g_f[F_ADDR], s);
        start(W_ASK);
    }
}

static LRESULT print_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_PAINT: draw(); cv_present(w); return 0;
        case WM_TIMER:
            if (g_done) { finish(); redraw(); }
            else if (g_run) redraw();
            return 0;
        case WM_LBUTTONDOWN: click(LP_X(lp), LP_Y(lp)); redraw(); return 0;
        case WM_MOUSEWHEEL: command(WP_WHEEL(wp) > 0 ? B_PREV : B_NEXT); redraw(); return 0;
        case WM_KEYDOWN:
            if (wp == VK_TAB) { fd_commit(&g_f[g_focus]); g_focus = (g_focus + 1) % FIELDS; }
            else if (wp == VK_RETURN) { if (g_focus == F_ADDR) command(B_ASK); }
            else if (wp == VK_JGPGUP) command(B_PREV);
            else if (wp == VK_JGPGDN) command(B_NEXT);
            else if (!g_run) fd_key(&g_f[g_focus], (int)wp);
            redraw();
            return 0;
        case WM_CHAR:
            if (!g_run && !key_down(VK_CONTROL) && wp >= 32) { fd_char(&g_f[g_focus], (int)wp); redraw(); }
            return 0;
        case WM_CLOSE:
            if (g_run == W_PRINT && !g_sent && MessageBoxA(w, "아직 보내는 중입니다. 멈추고 닫을까요?", "인쇄", MB_YESNO) != IDYES) return 0;
            break;
        case WM_DESTROY:
            /* what the printer has already is printed, so the window can go; only the sending is stopped */
            if (!g_sent) { g_stop = 1; while (g_run && !g_done) Sleep(20); }
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcA(w, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    char path[PATH_CAP], cfg[PATH_CAP];
    DWORD n;
    img_webp_decoder = img_webp;
    for (int i = 0; i < FIELDS; ++i) { fd_commit(&g_f[i]); g_f[i].ascii = 1; }
    app_dir(g_dir, sizeof(g_dir));
    int k = (int)strlen(g_dir);
    for (--k; k > 0 && g_dir[k - 1] != '/'; --k) {}
    if (k > 2) g_dir[k] = 0;
    g_doc.size = 10.5f; g_doc.margin = 423; g_doc.loadFont = load_font;
    app_run(print_proc, "JGPrint", "Print", WIN_W, WIN_H);
    app_resizable();
    if (arg_path(path, sizeof(path))) open_file(path);
    cfg_path(cfg);
    BYTE* last = file_load(cfg, 300, &n);
    if (last) { fd_set(&g_f[F_ADDR], (const char*)last); free(last); if (g_f[F_ADDR].len) start(W_ASK); }
    SetTimer(g_win, 1, 200, 0);
    app_loop();
}
