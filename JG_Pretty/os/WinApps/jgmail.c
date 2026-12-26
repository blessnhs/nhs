/*
 * jgmail.c - JG Mail: reads mail over IMAP and sends it over SMTP, for example with Naver, Gmail or Daum.
 *
 * This file is the window. mail_core.h reads and writes the format of mails, mail_proto.h talks to the servers in a
 * thread that does one job at a time. The window changes what it shows only when a job is over. Pictures and scripts of
 * mails are never loaded, so a sender does not learn that a mail was read.
 */
#include "utf8_euckr.h"
#include "jgapp.h"
#include "jgfield.h"
#include "jgtext.h"
#include "jgnet.h"
#include "mail_core.h"
#include "mail_proto.h"

DLLIMP HANDLE ShellExecuteA(HWND w, const char* op, const char* file, const char* args, const char* dir, int show);

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define WIN_W   1000
#define WIN_H   660
#define BAR_H   44
#define SIDE_W  190
#define STAT_H  26
#define ROW_H   22
#define ROW_MAX 2000
#define FILE_MAX 10
#define SEND_MAX (24 * 1024 * 1024)                     /* all files of one mail; most servers take 25 MB */
#define APP "JG Mail"

enum { V_ACCOUNT, V_MAIN, V_WRITE };
enum { J_NONE, J_OPEN, J_MORE, J_READ, J_DELETE, J_FLAG, J_SEND };
enum { F_NAME, F_MAIL, F_USER, F_PASS, F_IMAP, F_IPORT, F_SMTP, F_SPORT, F_ACCOUNT_END,
       F_TO = F_ACCOUNT_END, F_CC, F_BCC, F_SUBJECT, F_SEARCH, F_COUNT };

typedef struct { int kind, on, quiet; DWORD uid; char folder[200], search[300]; } JOB;

static int      g_view, g_focus = F_MAIL, g_ready, g_fresh;
static ACCOUNT  g_acc;                                  /* what the form holds; the thread has a copy of its own */
static FIELD    g_f[F_COUNT];
static TEXTBOX  g_read, g_write;
static char     g_status[240] = "", g_cfg[PATH_CAP];
static int      g_bad;                                  /* the status is an error */

static FOLDERS  g_folders; static int g_folder, g_folderTop;
static ROW      g_row[ROW_MAX]; static int g_rows, g_total, g_top, g_sel = -1;
static BUF      g_raw; static MAIL g_mail; static DWORD g_openUid; static char g_head[4][400];
static OUTFILE  g_file[FILE_MAX]; static int g_files;
static DWORD    g_replyUid; static char g_replyId[400], g_replyFolder[200];
static int      g_changed, g_drag, g_downX, g_downY;    /* changed: the new mail holds something */
static DWORD    g_lastLook;

/* ------------------------------------------------------------ the thread */
static volatile int g_run;
static JOB      g_job, g_next;                          /* next: a click while another job runs */
static ACCOUNT  g_a;
static NEWMAIL  g_new;
static int      g_jobOk, g_sentOk, g_copyOk;            /* results */
static UIDS     g_uids; static int g_shown; static DWORD g_listValidity;
static ROW      g_page[PAGE_SIZE]; static int g_pageN;
static FOLDERS  g_newFolders;
static BUF      g_newRaw; static MAIL g_newMail;

static int page_load(void)                              /* the next 50 of g_uids, newest first */
{
    int n = g_uids.n - g_shown;
    if (n > PAGE_SIZE) n = PAGE_SIZE;
    if (n < 0) n = 0;
    memset(g_page, 0, sizeof(g_page));
    for (int i = 0; i < n; ++i) g_page[i].uid = g_uids.v[g_uids.n - 1 - g_shown - i];
    int r = imap_rows(g_page, n);
    if (r != 1) return r;
    g_shown += n;
    for (g_pageN = 0; g_pageN < n && g_page[g_pageN].got; ++g_pageN) ;
    return 1;
}

static int same_list(void)                              /* the numbers of the mails are still those of the list */
{
    int r = imap_select(g_job.folder, 0);
    if (r == 1 && g_validity != g_listValidity) { fail("서버의 메일 목록이 바뀌었습니다. 새로 고친 뒤 다시 하세요."); return 0; }
    return r;
}

static int do_job(void)
{
    const FOLDER* f;
    int r;
    if (!imap_connect(&g_a)) return -1;
    switch (g_job.kind)
    {
        case J_OPEN:
            g_newFolders.n = 0;
            if ((r = imap_cmd("LIST \"\" \"*\"", 0, on_list, &g_newFolders)) != 1) return r;
            folder_roles(&g_newFolders);
            if ((r = imap_select(g_job.folder, 1)) != 1) return r;
            g_listValidity = g_validity; g_showTo = 0;
            for (int i = 0; i < g_newFolders.n; ++i) if (g_newFolders.f[i].role == 'S' && same(g_newFolders.f[i].raw, g_job.folder)) g_showTo = 1;
            if ((r = imap_search(g_job.search, &g_uids)) != 1) return r;
            for (int i = 1; i < g_uids.n; ++i)          /* servers send them in order; this makes sure */
            {
                DWORD v = g_uids.v[i]; int k = i;
                while (k > 0 && g_uids.v[k - 1] > v) { g_uids.v[k] = g_uids.v[k - 1]; --k; }
                g_uids.v[k] = v;
            }
            g_shown = 0;
            return page_load();
        case J_MORE: return (r = same_list()) == 1 ? page_load() : r;
        case J_READ:
            if ((r = same_list()) != 1 || (r = imap_read(g_job.uid, &g_newRaw)) != 1) return r;
            mail_parse(g_newRaw.p, g_newRaw.n, &g_newMail);
            if (g_newRaw.bad || g_newMail.text.bad) { fail("메모리가 부족합니다."); return 0; }
            return g_job.on ? 1 : imap_flag(g_job.uid, "\\Seen", 1);
        case J_FLAG: return (r = same_list()) == 1 ? imap_flag(g_job.uid, "\\Seen", g_job.on) : r;
        case J_DELETE:
            f = folder_role(&g_folders, 'T');
            return (r = same_list()) == 1 ? imap_delete(g_job.uid, g_job.on || !f ? 0 : f->raw) : r;
    }
    return 0;
}

static void do_send(void)
{
    BUF mail = {0, 0, 0, 0};
    int total = 0;
    const FOLDER* sent;
    g_sentOk = 0; g_copyOk = 1;
    for (int i = 0; i < g_files; ++i)
    {
        DWORD n = 0;
        if (!g_file[i].data)
        {
            g_file[i].data = (char*)file_load(g_file[i].path, SEND_MAX, &n);
            if (!g_file[i].data) { snprintf(g_err, sizeof(g_err), "파일을 읽을 수 없거나 24MB보다 큽니다: %.120s", base_name(g_file[i].path)); return; }
            g_file[i].n = (int)n;
        }
        if ((total += g_file[i].n) > SEND_MAX) { fail("첨부 파일이 모두 합쳐 24MB를 넘습니다."); return; }
    }
    g_new.file = g_file; g_new.files = g_files;
    GetLocalTime(&g_new.now);
    mail_build(&g_new, &mail);
    if (mail.bad) { fail("메모리가 부족합니다."); buf_free(&mail); return; }
    g_sentOk = smtp_send(&g_a, &g_new, &mail);
    if (g_sentOk == 1)                                  /* from here on nothing can turn it into a failure */
    {
        sent = folder_role(&g_folders, 'S');
        g_err[0] = 0;
        if (g_a.sentCopy && sent) g_copyOk = imap_connect(&g_a) && imap_append(sent->raw, &mail);
        if (g_replyUid && imap_connect(&g_a) && imap_select(g_replyFolder, 0) == 1 && g_validity == g_listValidity) imap_flag(g_replyUid, "\\Answered", 1);
        g_err[0] = 0;
    }
    buf_free(&mail);
}

static DWORD worker(void* arg)
{
    (void)arg;
    if (g_job.kind == J_SEND) { do_send(); g_jobOk = g_sentOk == 1; }
    else for (int i = 0; i < 2; ++i)                    /* a connection that slept too long is opened again, once */
    {
        int was = g_open;
        g_err[0] = 0;
        g_jobOk = do_job() == 1;
        if (g_jobOk || !was || g_open || g_stop) break;
    }
    g_run = 0;
    return 0;
}

/* ---------------------------------------------------------------- helpers */
static void say(const char* s, int bad) { str_copy(g_status, s, sizeof(g_status)); g_bad = bad; }
static int  asks(const char* s) { return MessageBoxA(g_win, s, APP, MB_YESNO) == IDYES; }
static const char* cur_folder(void) { return g_folder < g_folders.n ? g_folders.f[g_folder].raw : "INBOX"; }
static char cur_role(void) { return g_folder < g_folders.n ? g_folders.f[g_folder].role : 'I'; }

static void start(const JOB* j)
{
    if (g_run)
    {
        if (j->kind == J_READ || j->kind == J_OPEN) g_next = *j; else say("앞의 작업이 끝난 뒤 다시 하세요.", 1);
        return;
    }
    if (!j->quiet) say(j->kind == J_OPEN ? "메일을 확인하는 중..." : j->kind == J_READ ? "메일을 여는 중..." : j->kind == J_SEND ? "보내는 중..." : j->kind == J_DELETE ? "지우는 중..." : "잠시 기다리세요...", 0);
    g_job = *j; g_a = g_acc;
    g_err[0] = 0; g_stop = 0; g_moved = 0; g_jobOk = 0;
    g_run = g_fresh = 1;
    HANDLE t = CreateThread(0, 512 * 1024, worker, 0, 0, 0);
    if (t) CloseHandle(t); else { g_run = 0; fail("작업을 시작하지 못했습니다."); }
}

static void open_folder(int i, int quiet)
{
    JOB j;
    memset(&j, 0, sizeof(j));
    if (i >= g_folders.n) i = 0;
    j.kind = J_OPEN; j.quiet = quiet;
    if (g_folders.n) str_copy(j.folder, g_folders.f[i].raw, sizeof(j.folder)); else str_copy(j.folder, "INBOX", sizeof(j.folder));
    str_copy(j.search, g_f[F_SEARCH].s, sizeof(j.search));
    start(&j);
}

static void row_job(int kind, int i, int on)
{
    JOB j;
    if (i < 0 || i >= g_rows) { say("메일을 먼저 고르세요.", 1); return; }
    memset(&j, 0, sizeof(j));
    j.kind = kind; j.uid = g_row[i].uid; j.on = on;
    str_copy(j.folder, cur_folder(), sizeof(j.folder));
    start(&j);
}

/* --------------------------------------------------------------- settings */
static void cfg_save(void)
{
    BUF b = {0, 0, 0, 0};
    char s[400];
    snprintf(s, sizeof(s), "name=%s\r\nmail=%s\r\nuser=%s\r\nimap=%s\r\nimap_port=%d\r\nsmtp=%s\r\nsmtp_port=%d\r\nsent_copy=%d\r\n",
             g_acc.name, g_acc.mail, g_acc.user, g_acc.imap, g_acc.imapPort, g_acc.smtp, g_acc.smtpPort, g_acc.sentCopy);
    buf_str(&b, s);
    if (g_acc.savePass) { buf_str(&b, "pass="); buf_str(&b, g_acc.pass); buf_str(&b, "\r\n"); }
    if (b.bad || !file_save(g_cfg, b.p, (DWORD)b.n)) say("연결했지만 설정을 저장하지 못했습니다.", 1);
    buf_free(&b);
}

static int cfg_line(const char* t, const char* key, char* out, int cap)
{
    int k = (int)strlen(key);
    for (const char* p = t; *p; )
    {
        const char* e = p;
        while (*e && *e != '\n' && *e != '\r') ++e;
        if (e - p > k && !memcmp(p, key, (QWORD)k) && p[k] == '=')
        {
            int n = (int)(e - p) - k - 1;
            if (n >= cap) n = cap - 1;
            memcpy(out, p + k + 1, (QWORD)n); out[n] = 0;
            return 1;
        }
        p = e;
        while (*p == '\n' || *p == '\r') ++p;
    }
    return 0;
}

static void form_from_account(void)
{
    char s[12];
    fd_set(&g_f[F_NAME], g_acc.name); fd_set(&g_f[F_MAIL], g_acc.mail); fd_set(&g_f[F_USER], g_acc.user); fd_set(&g_f[F_PASS], g_acc.pass);
    fd_set(&g_f[F_IMAP], g_acc.imap); fd_set(&g_f[F_SMTP], g_acc.smtp);
    snprintf(s, sizeof(s), "%d", g_acc.imapPort); fd_set(&g_f[F_IPORT], s);
    snprintf(s, sizeof(s), "%d", g_acc.smtpPort); fd_set(&g_f[F_SPORT], s);
}

static void cfg_load(void)
{
    DWORD n;
    char s[200];
    char* t = (char*)file_load(g_cfg, 65536, &n);
    g_acc.imapPort = 993; g_acc.smtpPort = 465; g_acc.sentCopy = 1;
    if (t)
    {
        cfg_line(t, "name", g_acc.name, sizeof(g_acc.name)); cfg_line(t, "mail", g_acc.mail, sizeof(g_acc.mail));
        cfg_line(t, "user", g_acc.user, sizeof(g_acc.user)); cfg_line(t, "imap", g_acc.imap, sizeof(g_acc.imap));
        cfg_line(t, "smtp", g_acc.smtp, sizeof(g_acc.smtp));
        if (cfg_line(t, "imap_port", s, sizeof(s))) g_acc.imapPort = (int)num(s, 5);
        if (cfg_line(t, "smtp_port", s, sizeof(s))) g_acc.smtpPort = (int)num(s, 5);
        if (cfg_line(t, "sent_copy", s, sizeof(s))) g_acc.sentCopy = s[0] == '1';
        g_acc.savePass = cfg_line(t, "pass", g_acc.pass, sizeof(g_acc.pass)) && g_acc.pass[0];
        memset(t, 0, n);
        free(t);
    }
    form_from_account();
}

static void trim(char* s)
{
    int n = (int)strlen(s), k = 0;
    while (n && s[n - 1] == ' ') s[--n] = 0;
    while (s[k] == ' ') ++k;
    if (k) memmove(s, s + k, (QWORD)(n - k) + 1);
}

static void preset(const char* imap, const char* smtp, int port, int copy)
{
    char s[12];
    fd_set(&g_f[F_IMAP], imap); fd_set(&g_f[F_SMTP], smtp); fd_set(&g_f[F_IPORT], "993");
    snprintf(s, sizeof(s), "%d", port);
    fd_set(&g_f[F_SPORT], s);
    g_acc.sentCopy = copy;
}

static void connect_now(void)
{
    ACCOUNT a = g_acc;
    if (g_run) { say("앞의 작업이 끝난 뒤 다시 하세요.", 1); return; }
    for (int i = 0; i < F_ACCOUNT_END; ++i) fd_commit(&g_f[i]);
    str_copy(a.name, g_f[F_NAME].s, sizeof(a.name)); str_copy(a.mail, g_f[F_MAIL].s, sizeof(a.mail)); str_copy(a.user, g_f[F_USER].s, sizeof(a.user));
    str_copy(a.pass, g_f[F_PASS].s, sizeof(a.pass)); str_copy(a.imap, g_f[F_IMAP].s, sizeof(a.imap)); str_copy(a.smtp, g_f[F_SMTP].s, sizeof(a.smtp));
    trim(a.mail); trim(a.user); trim(a.imap); trim(a.smtp);
    a.imapPort = (int)num(g_f[F_IPORT].s, 5); a.smtpPort = (int)num(g_f[F_SPORT].s, 5);
    if (!addr_ok(a.mail)) { say("메일 주소를 확인하세요. 예: name@naver.com", 1); g_focus = F_MAIL; return; }
    if (!a.imap[0] || !a.smtp[0] || !a.imapPort || !a.smtpPort || a.imapPort > 65535 || a.smtpPort > 65535) { say("서버 주소와 포트를 확인하세요. 위의 버튼으로 채울 수 있습니다.", 1); return; }
    if (!a.pass[0]) { say("비밀번호를 입력하세요.", 1); g_focus = F_PASS; return; }
    if (!a.user[0])                                     /* Naver and Daum want the name before the @, others the whole address */
    {
        str_copy(a.user, a.mail, sizeof(a.user));
        if (ends_with(a.mail, "@naver.com") || ends_with(a.mail, "@daum.net") || ends_with(a.mail, "@hanmail.net")) for (char* p = a.user; *p; ++p) if (*p == '@') { *p = 0; break; }
        fd_set(&g_f[F_USER], a.user);
    }
    g_acc = a;
    imap_close();                                       /* no thread runs now */
    g_ready = 0; g_folders.n = 0; g_rows = 0; g_folder = 0; g_sel = -1; g_openUid = 0; g_next.kind = J_NONE;
    fd_set(&g_f[F_SEARCH], ""); tx_set(&g_read, "", 0); mail_free(&g_mail);
    open_folder(0, 0);
}

/* --------------------------------------------------------------- new mail */
static void files_clear(void) { for (int i = 0; i < g_files; ++i) if (g_file[i].data) free(g_file[i].data); g_files = 0; memset(g_file, 0, sizeof(g_file)); }

static int leave_write(void)                            /* 0: the user wants to go on writing */
{
    if (g_view != V_WRITE) return 1;
    if (g_changed && !asks("쓰던 메일이 있습니다.\n보내지 않고 버릴까요?")) return 0;
    files_clear(); g_changed = 0; g_view = V_MAIN; g_focus = F_SEARCH;
    return 1;
}

/* All addresses of a header, without names */
static void head_addrs(const char* head, char* out, int cap)
{
    char raw[4000], bad[8];
    ADDR* a = (ADDR*)malloc(sizeof(ADDR) * ADDR_MAX);
    int n = (int)strlen(out);
    if (!a) return;
    memset(a, 0, sizeof(ADDR) * ADDR_MAX);
    head_raw(g_raw.p, head_end(g_raw.p, g_raw.n), head, raw, sizeof(raw));
    addr_list(raw, a, ADDR_MAX, bad, sizeof(bad));      /* those before a wrong one are there as well */
    for (int i = 0; i < ADDR_MAX && a[i].addr[0] && addr_ok(a[i].addr); ++i)
    {
        int l = (int)strlen(a[i].addr);
        if (same(a[i].addr, g_acc.mail) || n + l + 3 > cap) continue;
        if (n) { memcpy(out + n, ", ", 2); n += 2; }
        memcpy(out + n, a[i].addr, (QWORD)l + 1); n += l;
    }
    free(a);
}

enum { W_NEW, W_REPLY, W_ALL, W_FORWARD };

static void write_open(int how)
{
    char s[FIELD_CAP];
    BUF t = {0, 0, 0, 0};
    if (how != W_NEW && !g_openUid) { say("답장하거나 전달할 메일을 먼저 여세요.", 1); return; }
    if (g_run && g_job.kind == J_SEND) { say("앞의 메일을 보낸 뒤 다시 하세요.", 1); return; }
    files_clear();
    for (int i = F_TO; i <= F_SUBJECT; ++i) fd_set(&g_f[i], "");
    g_replyUid = 0; g_replyId[0] = 0;
    if (how != W_NEW)
    {
        const char* sub = g_head[1];
        const char* pre = how == W_FORWARD ? "Fwd: " : "Re: ";
        int k = (int)strlen(pre);
        if (how != W_FORWARD)
        {
            s[0] = 0; head_addrs("Reply-To", s, sizeof(s));
            if (!s[0]) head_addrs("From", s, sizeof(s));
            if (!s[0]) head_addrs("To", s, sizeof(s));  /* an answer to a mail of one's own */
            fd_set(&g_f[F_TO], s);
            if (how == W_ALL) { s[0] = 0; head_addrs("To", s, sizeof(s)); head_addrs("Cc", s, sizeof(s)); fd_set(&g_f[F_CC], s); }
            head_raw(g_raw.p, head_end(g_raw.p, g_raw.n), "Message-ID", g_replyId, sizeof(g_replyId));
            for (const char* p = g_replyId; *p; ++p) if (*p <= ' ' || *p > 126) { g_replyId[0] = 0; break; }
            g_replyUid = g_openUid; str_copy(g_replyFolder, cur_folder(), sizeof(g_replyFolder));
        }
        snprintf(s, sizeof(s), "%s%.900s", same_n(sub, pre, k - 1) ? "" : pre, sub);
        fd_set(&g_f[F_SUBJECT], s);
        buf_str(&t, "\n\n----- 원래 메일 -----\n보낸 사람: "); buf_str(&t, g_head[0]); buf_str(&t, "\n날짜: "); buf_str(&t, g_head[3]);
        buf_str(&t, "\n제목: "); buf_str(&t, sub); buf_str(&t, "\n\n");
        int n = g_read.len < 200000 ? g_read.len : 200000;
        while (n < g_read.len && n && ((BYTE)g_read.s[n] & 0xC0) == 0x80) --n;
        for (int i = 0, first = 1; i < n; ++i) { if (first && how != W_FORWARD) buf_str(&t, "> "); buf_ch(&t, g_read.s[i]); first = g_read.s[i] == '\n'; }
        for (int i = 0; how == W_FORWARD && i < g_mail.atts && g_files < FILE_MAX; ++i)
        {
            BUF d = {0, 0, 0, 0};
            part_decode(g_mail.att[i].data, g_mail.att[i].n, g_mail.att[i].enc, &d);
            if (d.bad || !buf_room(&d, 0)) { buf_free(&d); continue; }
            str_copy(g_file[g_files].path, g_mail.att[i].name, PATH_CAP);
            g_file[g_files].data = d.p; g_file[g_files++].n = d.n;
        }
    }
    tx_set(&g_write, t.p ? t.p : "", t.n);
    buf_free(&t);
    g_changed = 0; g_view = V_WRITE; g_focus = how == W_REPLY || how == W_ALL ? F_COUNT : F_TO;
    say(how == W_FORWARD && g_mail.atts > g_files ? "첨부 파일이 많아 일부만 넣었습니다." : "", how == W_FORWARD && g_mail.atts > g_files);
}

static void send_now(void)
{
    char bad[130], s[200];
    ADDR* to[3] = {g_new.to, g_new.cc, g_new.bcc};
    int* n[3] = {&g_new.tos, &g_new.ccs, &g_new.bccs};
    JOB j;
    if (g_run) { say("앞의 작업이 끝난 뒤 다시 하세요.", 1); return; }
    for (int i = F_TO; i <= F_SUBJECT; ++i) fd_commit(&g_f[i]);
    tx_commit(&g_write);
    memset(&g_new, 0, sizeof(g_new));
    for (int i = 0; i < 3; ++i)
    {
        *n[i] = addr_list(g_f[F_TO + i].s, to[i], ADDR_MAX, bad, sizeof(bad));
        if (*n[i] < 0) { snprintf(s, sizeof(s), "받는 사람 주소를 확인하세요: %.100s", bad); say(s, 1); g_focus = F_TO + i; return; }
    }
    if (!g_new.tos && !g_new.ccs && !g_new.bccs) { say("받는 사람을 적으세요.", 1); g_focus = F_TO; return; }
    if (!g_f[F_SUBJECT].len && !asks("제목이 없습니다. 그대로 보낼까요?")) { g_focus = F_SUBJECT; return; }
    str_copy(g_new.from.name, g_acc.name, sizeof(g_new.from.name)); str_copy(g_new.from.addr, g_acc.mail, sizeof(g_new.from.addr));
    for (char* p = g_new.from.name; *p; ++p) if (*p == '"' || *p == '\\') *p = '\'';
    str_copy(g_new.subject, g_f[F_SUBJECT].s, sizeof(g_new.subject));
    str_copy(g_new.reply, g_replyId, sizeof(g_new.reply));
    g_new.text = g_write.s; g_new.textLen = g_write.len;    /* the window does not change them while the job runs */
    for (int i = 0; i < 4; ++i)                         /* only has to differ from mail to mail */
    {
        unsigned r = GetTickCount() * 2654435761u; unsigned char ok = 0;
        DWORD regs[4];
        __asm__ volatile ("cpuid" : "=a"(regs[0]), "=b"(regs[1]), "=c"(regs[2]), "=d"(regs[3]) : "a"(1), "c"(0));
        for (int k = 0; (regs[2] >> 30 & 1) && k < 10 && !ok; ++k) __asm__ volatile ("rdrand %0; setc %1" : "=r"(r), "=qm"(ok) : : "cc");
        g_new.rnd[i] = r ^ (GetTickCount() << (i * 7));
    }
    memset(&j, 0, sizeof(j));
    j.kind = J_SEND;
    start(&j);
}

/* ----------------------------------------------------- the end of a job */
static void show_mail(void)
{
    static const char* const h[3] = {"From", "Subject", "To"};
    BUF t = g_raw; MAIL m = g_mail;
    int n;
    g_raw = g_newRaw; g_mail = g_newMail;               /* the parts point into the text that comes with them */
    g_newRaw = t; g_newMail = m;
    n = head_end(g_raw.p, g_raw.n);
    for (int i = 0; i < 3; ++i) head_text(g_raw.p, n, h[i], g_head[i], sizeof(g_head[i]));
    g_head[3][0] = 0;
    g_openUid = g_job.uid;
    for (int i = 0; i < g_rows; ++i) if (g_row[i].uid == g_openUid) { g_row[i].seen = 1; str_copy(g_head[3], g_row[i].date, sizeof(g_head[3])); }
    if (!g_head[1][0]) str_copy(g_head[1], "(제목 없음)", sizeof(g_head[1]));
    tx_set(&g_read, g_mail.text.p ? g_mail.text.p : "", g_mail.text.n);
}

static void finish(void)
{
    int kind = g_job.kind, ok = g_jobOk;
    char s[240];
    g_job.kind = J_NONE;
    if (!kind) return;
    if (kind == J_SEND)
    {
        if (g_sentOk == 1)
        {
            files_clear(); g_changed = 0; g_view = V_MAIN; g_focus = F_SEARCH;
            for (int i = 0; i < g_rows; ++i) if (g_replyUid && g_row[i].uid == g_replyUid) g_row[i].answered = 1;
            say(g_copyOk ? "메일을 보냈습니다." : "메일은 보냈지만 보낸 편지함에 복사하지 못했습니다.", !g_copyOk);
        }
        else if (g_sentOk < 0) say("보냈는지 알 수 없습니다. 다시 보내기 전에 받는 사람이나 보낸 편지함에서 확인하세요.", 1);
        else say(g_err[0] ? g_err : "보내지 못했습니다.", 1);
    }
    else if (!ok) say(g_err[0] ? g_err : "작업을 하지 못했습니다.", 1);
    else if (kind == J_OPEN)
    {
        DWORD keep = g_sel >= 0 && g_sel < g_rows ? g_row[g_sel].uid : 0, newest = g_rows ? g_row[0].uid : 0;
        int fresh = 0, unread = 0, same_folder;
        char old[200];
        str_copy(old, cur_folder(), sizeof(old));
        same_folder = g_ready && strlen(old) == strlen(g_job.folder) && !memcmp(old, g_job.folder, strlen(old));
        g_folders = g_newFolders; g_folder = 0;
        for (int i = 0; i < g_folders.n; ++i) if (same(g_folders.f[i].raw, g_job.folder)) g_folder = i;
        memcpy(g_row, g_page, sizeof(ROW) * (QWORD)g_pageN); g_rows = g_pageN; g_total = g_uids.n;
        g_sel = -1;
        if (!same_folder) { g_top = 0; g_openUid = 0; tx_set(&g_read, "", 0); mail_free(&g_mail); }
        for (int i = 0; i < g_rows; ++i) { if (g_row[i].uid == keep && same_folder) g_sel = i; if (!g_row[i].seen) { ++unread; if (same_folder && newest && g_row[i].uid > newest) ++fresh; } }
        if (!g_ready) { g_ready = 1; cfg_save(); if (g_view == V_ACCOUNT) { g_view = V_MAIN; g_focus = F_SEARCH; } }
        g_lastLook = GetTickCount();
        if (fresh) { snprintf(s, sizeof(s), "새 메일 %d통이 왔습니다.", fresh); if (g_job.quiet) JG_Notify(g_win, "메일", s); }
        else snprintf(s, sizeof(s), "%s %d통%s", g_job.search[0] ? "찾은 메일" : "메일", g_total, unread ? "" : ". 보이는 메일은 모두 읽었습니다.");
        if (!g_job.quiet || fresh) say(s, 0);
    }
    else if (kind == J_MORE)
    {
        int n = g_pageN < ROW_MAX - g_rows ? g_pageN : ROW_MAX - g_rows;
        memcpy(g_row + g_rows, g_page, sizeof(ROW) * (QWORD)n);
        g_rows += n; say("", 0);
    }
    else if (kind == J_READ) { show_mail(); say(g_mail.more ? "첨부 파일이 너무 많아 40개까지만 보입니다." : "", 0); }
    else
    {
        int i = 0;
        while (i < g_rows && g_row[i].uid != g_job.uid) ++i;
        if (kind == J_FLAG) { if (i < g_rows) g_row[i].seen = (BYTE)g_job.on; say("", 0); }
        else
        {
            if (i < g_rows) { memmove(g_row + i, g_row + i + 1, sizeof(ROW) * (QWORD)(g_rows - i - 1)); --g_rows; --g_total; }
            for (int k = 0; k < g_uids.n; ++k) if (g_uids.v[k] == g_job.uid) { memmove(g_uids.v + k, g_uids.v + k + 1, (QWORD)(g_uids.n - k - 1) * 4); --g_uids.n; if (g_shown) --g_shown; break; }
            if (g_openUid == g_job.uid) { g_openUid = 0; tx_set(&g_read, "", 0); mail_free(&g_mail); }
            if (g_sel >= g_rows) g_sel = g_rows - 1;
            say(g_job.on ? "메일을 지웠습니다." : "메일을 휴지통으로 옮겼습니다.", 0);
        }
    }
    if (g_next.kind) { JOB j = g_next; g_next.kind = J_NONE; if (ok || j.kind == J_OPEN) start(&j); }
}

/* ----------------------------------------------------------------- drawing */
enum { B_WRITE = 1, B_REPLY, B_ALL, B_FORWARD, B_DELETE, B_UNREAD, B_LOOK, B_ACCOUNT, B_SEND, B_FILE, B_CANCEL, B_STOP,
       B_NAVER, B_GMAIL, B_DAUM, B_SAVE, B_COPYSENT, B_CONNECT, B_BACK, B_FILES = 100, B_ATTS = 200 };

static int list_y(void) { return BAR_H + 24; }
static int list_rows(void) { int r = (g_h - BAR_H - STAT_H) * 2 / 5 / ROW_H - 1; return r < 4 ? 4 : r; }
static int read_y(void) { return list_y() + list_rows() * ROW_H + 6; }
static int att_rows(void) { return g_openUid && g_mail.atts ? 1 : 0; }

static int form_place(int i, int* x, int* y, int* w)    /* where a field is in the view of now; 0 = not shown */
{
    if (i < F_ACCOUNT_END)
    {
        static const short p[F_ACCOUNT_END][3] = {{170, 110, 300}, {170, 146, 300}, {170, 218, 300}, {170, 254, 300}, {170, 326, 300}, {560, 326, 80}, {170, 362, 300}, {560, 362, 80}};
        *x = p[i][0]; *y = p[i][1]; *w = p[i][2];
        return g_view == V_ACCOUNT;
    }
    if (i == F_SEARCH) { *w = 190; *x = g_w - *w - 10; *y = 9; return g_view == V_MAIN; }
    *x = 100; *y = BAR_H + 6 + (i - F_TO) * 30; *w = g_w - 110;
    return g_view == V_WRITE;
}

static int buttons(BUTTON* b)
{
    static char name[FILE_MAX + ATT_MAX][64];
    int n = 0, x;
    #define ADD(px, py, pw, id, text) b[n++] = (BUTTON){px, py, pw, 26, id, text}
    if (g_run) ADD(g_w - 80, g_h - 26, 74, B_STOP, "멈추기");
    if (g_view == V_ACCOUNT)
    {
        ADD(170, 70, 90, B_NAVER, "네이버"); ADD(266, 70, 90, B_GMAIL, "Gmail"); ADD(362, 70, 90, B_DAUM, "다음");
        ADD(170, 398, 300, B_SAVE, g_acc.savePass ? "[v] 비밀번호 기억하기" : "[ ] 비밀번호 기억하기");
        ADD(170, 458, 300, B_COPYSENT, g_acc.sentCopy ? "[v] 보낸 편지함에 복사" : "[ ] 보낸 편지함에 복사");
        ADD(170, 520, 140, B_CONNECT, "연결");
        if (g_ready) ADD(320, 520, 150, B_BACK, "돌아가기");
        return n;
    }
    if (g_view == V_WRITE)
    {
        ADD(10, 9, 90, B_SEND, "보내기"); ADD(106, 9, 90, B_FILE, "파일 첨부"); ADD(202, 9, 70, B_CANCEL, "취소");
        x = 280;
        for (int i = 0; i < g_files && x < g_w - 60; ++i)
        {
            char* s = name[i];
            str_copy(s, base_name(g_file[i].path), 28);
            int k = (int)strlen(s);
            while (k && ((BYTE)base_name(g_file[i].path)[k] & 0xC0) == 0x80) { --k; s[k] = 0; }
            memcpy(s + k, " x", 3);
            int w = text_width(s, k + 2) + 14;
            ADD(x, 9, w, B_FILES + i, s);
            x += w + 4;
        }
        return n;
    }
    static const struct { short w; int id; const char* s; } t[] = {{80, B_WRITE, "새 메일"}, {60, B_REPLY, "답장"}, {90, B_ALL, "모두 답장"}, {60, B_FORWARD, "전달"}, {60, B_DELETE, "삭제"},
        {110, B_UNREAD, "안 읽음으로"}, {90, B_LOOK, "새로 고침"}, {60, B_ACCOUNT, "계정"}};
    x = 10;
    for (int i = 0; i < COUNT(t); ++i) { ADD(x, 9, t[i].w, t[i].id, t[i].s); x += t[i].w + 6; }
    x = SIDE_W + 8;
    for (int i = 0; att_rows() && i < g_mail.atts && x < g_w - 90; ++i)
    {
        char* s = name[FILE_MAX + i];
        const ATTACH* a = &g_mail.att[i];
        int real = a->enc == ENC_B64 ? a->n / 4 * 3 : a->n;
        snprintf(s, 40, "%.24s", a->name);
        int k = (int)strlen(s);
        while (k && a->name[k] && ((BYTE)a->name[k] & 0xC0) == 0x80) s[--k] = 0;
        snprintf(s + k, 20, " (%d KB)", real / 1024 + 1);
        int w = text_width(s, (int)strlen(s)) + 14;
        ADD(x, read_y() + 68, w, B_ATTS + i, s);
        x += w + 4;
    }
    #undef ADD
    return n;
}

static void draw_main(void)
{
    char s[80];
    int x = SIDE_W, y = BAR_H, w = g_w - SIDE_W, cDate = g_w - 136, cSub = x + 20 + (w > 700 ? 190 : 150), rows = list_rows();
    cv_fill(0, y, SIDE_W, g_h - y - STAT_H, RGB_W32(232, 238, 246));
    for (int i = 0; g_folderTop + i < g_folders.n && y + 6 + (i + 1) * 24 < g_h - STAT_H; ++i)
    {
        int k = g_folderTop + i;
        if (k == g_folder) cv_fill(4, y + 6 + i * 24, SIDE_W - 8, 24, COL_SELECT);
        cv_text_fit(12, y + 10 + i * 24, SIDE_W - 20, COL_TEXT, g_folders.f[k].role == 'I' ? "받은 편지함" : g_folders.f[k].role == 'S' ? "보낸 편지함" : g_folders.f[k].role == 'T' ? "휴지통"
                    : g_folders.f[k].role == 'J' ? "스팸" : g_folders.f[k].role == 'D' ? "임시 보관함" : g_folders.f[k].name);
    }
    cv_fill(x, y, w, 22, COL_BORDER);
    cv_text(x + 20, y + 3, COL_TEXT, cur_role() == 'S' ? "받는 사람" : "보낸 사람"); cv_text(cSub, y + 3, COL_TEXT, "제목"); cv_text(cDate, y + 3, COL_TEXT, "날짜");
    cv_fill(x, list_y() - 2, w, rows * ROW_H + 2, COL_PANEL);
    for (int i = 0; i < rows && g_top + i <= g_rows; ++i)
    {
        int k = g_top + i, ry = list_y() + i * ROW_H;
        if (k == g_rows) { if (g_rows < g_total && g_rows < ROW_MAX) { snprintf(s, sizeof(s), "+ 이전 메일 더 보기 (%d통 남음)", g_total - g_rows); cv_text(x + 20, ry + 2, COL_ACCENT, s); } break; }
        const ROW* r = &g_row[k];
        if (k == g_sel) cv_fill(x, ry - 1, w, ROW_H, COL_SELECT);
        if (!r->seen) cv_fill(x + 7, ry + 6, 7, 7, COL_ACCENT);
        cv_text_fit(x + 20, ry + 2, cSub - x - 30, r->seen ? COL_MUTED : COL_TEXT, r->from);
        int sx = cSub;
        if (r->answered) { cv_text(sx, ry + 2, COL_GOOD, "[답장함]"); sx += 72; }
        if (r->attached) { cv_text(sx, ry + 2, COL_ACCENT, "[첨부]"); sx += 56; }
        cv_text_fit(sx, ry + 2, cDate - sx - 10, r->seen ? COL_MUTED : COL_TEXT, r->subject);
        cv_text(cDate, ry + 2, COL_MUTED, r->date);
    }
    if (!g_rows && g_ready && !g_run) cv_text(x + 20, list_y() + 4, COL_MUTED, g_f[F_SEARCH].len ? "찾는 메일이 없습니다." : "메일이 없습니다.");
    int ry = read_y();
    cv_fill(x, ry - 4, w, 2, COL_BORDER);
    if (!g_openUid) { cv_center(x, ry, w, g_h - STAT_H - ry, COL_MUTED, "메일을 누르면 내용이 여기에 나옵니다."); return; }
    cv_text_fit(x + 10, ry + 4, w - 20, COL_TEXT, g_head[1]);
    cv_text_fit(x + 10, ry + 25, w - 20, COL_MUTED, g_head[0]);
    cv_text(x + 10, ry + 45, COL_MUTED, "받는 사람:"); cv_text_fit(x + 98, ry + 45, w - 260, COL_MUTED, g_head[2]); cv_text(cDate, ry + 45, COL_MUTED, g_head[3]);
    ry += 68 + att_rows() * 32;
    tx_draw(&g_read, x + 4, ry, w - 8, g_h - STAT_H - ry - 4, 0);
}

static void draw(void)
{
    static const char* const label[F_COUNT] = {"보이는 이름", "메일 주소", "아이디", "비밀번호", "받는 서버", "포트", "보내는 서버", "포트", "받는 사람", "참조", "숨은 참조", "제목", ""};
    BUTTON b[FILE_MAX + ATT_MAX + 16];
    char s[80];
    int x, y, w;
    if (!cv_ensure()) return;
    cv_fill(0, 0, g_w, g_h, COL_BG);
    if (g_view == V_ACCOUNT)
    {
        cv_text(30, 26, COL_TEXT, "메일 계정 연결"); cv_text(30, 75, COL_TEXT, "메일 회사");
        cv_text(480, 151, COL_MUTED, "예: name@naver.com"); cv_text(170, 184, COL_MUTED, "아이디를 비워 두면 메일 주소에서 채웁니다.");
        cv_text(170, 290, COL_MUTED, "2단계 인증을 쓰면 메일 사이트에서 만든 '앱 비밀번호'를 넣어야 합니다.");
        cv_text(480, 403, g_acc.savePass ? COL_DANGER : COL_MUTED, "기억하면 이 디스크에 암호화하지 않고 저장합니다.");
        cv_text(170, 430, COL_MUTED, "연결은 항상 암호화하고 서버의 인증서를 확인합니다.");
        cv_text(480, 463, COL_MUTED, "보낸 메일이 두 번씩 보이면 끄세요.");
        cv_text(170, 490, COL_MUTED, "메일 사이트의 환경 설정에서 IMAP 사용을 먼저 켜야 합니다.");
    }
    else if (g_view == V_MAIN) draw_main();
    else tx_draw(&g_write, 8, BAR_H + 130, g_w - 16, g_h - STAT_H - BAR_H - 136, g_focus == F_COUNT);
    for (int i = 0; i < F_COUNT; ++i) if (form_place(i, &x, &y, &w))
    {
        if (i == F_SEARCH) { fd_draw(&g_f[i], x, y, w, g_focus == i); if (!g_f[i].len && g_focus != i) cv_text(x + 8, y + 5, COL_MUTED, "제목, 보낸 사람 찾기"); continue; }
        cv_text(i == F_IPORT || i == F_SPORT ? x - 60 : g_view == V_WRITE ? 12 : 30, y + 5, COL_TEXT, label[i]);
        fd_draw(&g_f[i], x, y, w, g_focus == i);
    }
    cv_fill(0, g_h - STAT_H, g_w, STAT_H, RGB_W32(226, 232, 240));
    int n = buttons(b);
    for (int i = 0; i < n; ++i) cv_button(&b[i], b[i].id == B_WRITE || b[i].id == B_SEND || b[i].id == B_CONNECT);
    cv_text_fit(10, g_h - 21, g_w - 220, g_bad ? COL_DANGER : COL_TEXT, g_status);
    if (g_run && g_moved > 20480) { snprintf(s, sizeof(s), "%u KB", g_moved >> 10); cv_text(g_w - 180, g_h - 21, COL_MUTED, s); }
}

/* ------------------------------------------------------------------- input */
static void select_row(int i, int open)
{
    if (i >= g_rows) i = g_rows - 1;
    if (i < 0) i = 0;
    if (!g_rows) return;
    g_sel = i;
    if (i < g_top) g_top = i;
    if (i >= g_top + list_rows()) g_top = i - list_rows() + 1;
    if (open && g_row[i].uid != g_openUid) row_job(J_READ, i, g_row[i].seen);
}

static void att_save(int i)
{
    char path[PATH_CAP];
    BUF d = {0, 0, 0, 0};
    str_copy(path, g_mail.att[i].name, sizeof(path));
    if (!ask_path(path, "첨부 파일 저장", 1)) return;
    if (file_exists(path) && !asks("같은 이름의 파일이 있습니다.\n덮어쓸까요?")) return;
    part_decode(g_mail.att[i].data, g_mail.att[i].n, g_mail.att[i].enc, &d);
    if (!d.bad && file_save(path, d.p ? d.p : "", (DWORD)d.n)) say("첨부 파일을 저장했습니다.", 0); else say("첨부 파일을 저장하지 못했습니다. 디스크를 확인하세요.", 1);
    buf_free(&d);
}

/* A click on an address in the text: shown in full before anything is opened */
static void link_click(void)
{
    const char* s = g_read.s;
    int a = g_read.cur, b = a, n = 0;
    char url[1200], ask[700], exe[PATH_CAP];
    while (a > 0 && (BYTE)s[a - 1] > 32 && (BYTE)s[a - 1] < 127) --a;
    while (b < g_read.len && (BYTE)s[b] > 32 && (BYTE)s[b] < 127) ++b;
    while (a < b && !same_n(s + a, "http://", 7) && !same_n(s + a, "https://", 8)) ++a;
    if (b - a < 10 || a > g_read.cur || b - a >= (int)sizeof(url)) return;
    for (; a < b && s[a] != '<' && s[a] != '>' && s[a] != '"'; ++a) url[n++] = s[a];
    while (n && (url[n - 1] == ')' || url[n - 1] == '.' || url[n - 1] == ',')) --n;
    url[n] = 0;
    snprintf(ask, sizeof(ask), "이 주소를 웹 브라우저로 열까요?\n\n%.300s%s", url, n > 300 ? "..." : "");
    if (!asks(ask)) return;
    app_dir(exe, sizeof(exe));                          /* .../WinApps/jgmail/ */
    n = (int)strlen(exe) - 1;
    while (n > 0 && exe[n - 1] != '/') --n;
    snprintf(exe + n, sizeof(exe) - (QWORD)n, "webbrowser/webbrowser.exe");
    if (!file_exists(exe) || (long long)ShellExecuteA(g_win, "open", exe, url, 0, 1) <= 32) say("웹 브라우저를 열지 못했습니다.", 1);
}

static void press(int id)
{
    char s[400];
    if (id == B_STOP) { g_stop = 1; g_next.kind = J_NONE; return; }
    if (g_run && g_job.kind == J_SEND) return;          /* the thread is reading what is on the screen */
    if (id == B_WRITE) write_open(W_NEW);
    else if (id == B_REPLY) write_open(W_REPLY);
    else if (id == B_ALL) write_open(W_ALL);
    else if (id == B_FORWARD) write_open(W_FORWARD);
    else if (id == B_LOOK) open_folder(g_folder, 0);
    else if (id == B_ACCOUNT) { form_from_account(); g_view = V_ACCOUNT; g_focus = F_MAIL; say("", 0); }
    else if (id == B_BACK) { form_from_account(); g_view = V_MAIN; g_focus = F_SEARCH; say("", 0); }
    else if (id == B_UNREAD) row_job(J_FLAG, g_sel, 0);
    else if (id == B_DELETE)
    {
        int gone = cur_role() == 'T' || !folder_role(&g_folders, 'T');
        if (g_sel < 0 || g_sel >= g_rows) { say("메일을 먼저 고르세요.", 1); return; }
        snprintf(s, sizeof(s), "%s\n\n%.200s", gone ? "이 메일을 완전히 지울까요? 되돌릴 수 없습니다." : "이 메일을 휴지통으로 옮길까요?", g_row[g_sel].subject);
        if (asks(s)) row_job(J_DELETE, g_sel, gone);
    }
    else if (id == B_SEND) send_now();
    else if (id == B_CANCEL) leave_write();
    else if (id == B_FILE)
    {
        char path[PATH_CAP] = "";
        if (g_files >= FILE_MAX) { say("파일은 10개까지 첨부할 수 있습니다.", 1); return; }
        if (ask_path(path, "첨부할 파일", 0)) { memset(&g_file[g_files], 0, sizeof(OUTFILE)); str_copy(g_file[g_files++].path, path, PATH_CAP); g_changed = 1; say("", 0); }
    }
    else if (id == B_NAVER) preset("imap.naver.com", "smtp.naver.com", 465, 1);
    else if (id == B_GMAIL) preset("imap.gmail.com", "smtp.gmail.com", 465, 0);
    else if (id == B_DAUM) preset("imap.daum.net", "smtp.daum.net", 465, 1);
    else if (id == B_SAVE) g_acc.savePass = !g_acc.savePass;
    else if (id == B_COPYSENT) g_acc.sentCopy = !g_acc.sentCopy;
    else if (id == B_CONNECT) connect_now();
    else if (id >= B_ATTS && id < B_ATTS + g_mail.atts) att_save(id - B_ATTS);
    else if (id >= B_FILES && id < B_FILES + g_files)
    {
        int i = id - B_FILES;
        if (g_file[i].data) free(g_file[i].data);
        memmove(g_file + i, g_file + i + 1, sizeof(OUTFILE) * (QWORD)(g_files - i - 1));
        memset(&g_file[--g_files], 0, sizeof(OUTFILE));
    }
}

static void click(int mx, int my)
{
    BUTTON b[FILE_MAX + ATT_MAX + 16];
    int x, y, w, id = button_hit(b, buttons(b), mx, my);
    g_drag = 0;
    if (id) { press(id); return; }
    for (int i = 0; i < F_COUNT; ++i) if (form_place(i, &x, &y, &w) && in_box(mx, my, x, y, w, 26))
    {
        if (g_focus < F_COUNT) fd_commit(&g_f[g_focus]); else tx_commit(&g_write);
        g_focus = i; fd_click(&g_f[i], x, w, mx);
        return;
    }
    if (g_view == V_WRITE && in_box(mx, my, g_write.x, g_write.y, g_write.w, g_write.h))
    {
        if (g_focus < F_COUNT) fd_commit(&g_f[g_focus]);
        g_focus = F_COUNT; g_drag = 1;
        tx_mouse(&g_write, mx, my, key_down(VK_SHIFT));
        return;
    }
    if (g_view != V_MAIN) return;
    if (mx < SIDE_W)
    {
        int i = g_folderTop + (my - BAR_H - 6) / 24;
        if (my >= BAR_H + 6 && my < g_h - STAT_H && i < g_folders.n) { fd_set(&g_f[F_SEARCH], ""); open_folder(i, 0); }
        return;
    }
    if (my >= list_y() && my < list_y() + list_rows() * ROW_H)
    {
        int i = g_top + (my - list_y()) / ROW_H;
        if (i < g_rows) select_row(i, 1);
        else if (i == g_rows && g_rows < g_total && g_rows < ROW_MAX) { JOB j; memset(&j, 0, sizeof(j)); j.kind = J_MORE; str_copy(j.folder, cur_folder(), sizeof(j.folder)); start(&j); }
        return;
    }
    if (g_openUid && in_box(mx, my, g_read.x, g_read.y, g_read.w, g_read.h)) { g_drag = 2; g_downX = mx; g_downY = my; tx_mouse(&g_read, mx, my, 0); }
}

static void key(int vk)
{
    int typing = g_run && g_job.kind == J_SEND;
    if (vk == VK_ESCAPE && g_view == V_WRITE && !typing) { leave_write(); return; }
    if (vk == VK_TAB && g_view != V_MAIN)
    {
        int first = g_view == V_ACCOUNT ? F_NAME : F_TO, count = g_view == V_ACCOUNT ? F_ACCOUNT_END : 5, at = g_focus == F_COUNT ? 4 : g_focus - first;
        if (g_focus < F_COUNT) fd_commit(&g_f[g_focus]); else tx_commit(&g_write);
        at = (at + (key_down(VK_SHIFT) ? count - 1 : 1)) % count;
        g_focus = g_view == V_WRITE && at == 4 ? F_COUNT : first + at;
        return;
    }
    if (g_view == V_WRITE)
    {
        if (typing) return;
        if (key_down(VK_CONTROL) && vk == VK_RETURN) { send_now(); return; }
        if (g_focus == F_COUNT) { if (tx_key(&g_write, vk) && vk != VK_LEFT && vk != VK_RIGHT && vk != VK_UP && vk != VK_DOWN) g_changed = 1; return; }
        if (vk == VK_RETURN) { g_focus = g_focus == F_SUBJECT ? F_COUNT : g_focus + 1; return; }
        if (fd_key(&g_f[g_focus], vk)) g_changed = 1;
        return;
    }
    if (g_view == V_ACCOUNT) { if (vk == VK_RETURN) connect_now(); else fd_key(&g_f[g_focus], vk); return; }
    if (vk == VK_RETURN) { fd_commit(&g_f[F_SEARCH]); open_folder(g_folder, 0); return; }
    if (key_down(VK_CONTROL) && (vk == 'C' || vk == 'A') && g_openUid && !g_f[F_SEARCH].len) { if (vk == 'C' && !tx_copy(&g_read)) say("한 번에 16KB까지만 복사할 수 있습니다. 필요한 부분을 끌어서 고르세요.", 1); else tx_key(&g_read, vk); return; }
    if (vk == VK_UP) { select_row(g_sel - 1, 1); return; }
    if (vk == VK_DOWN) { select_row(g_sel + 1, 1); return; }
    if (vk == VK_DELETE && !g_f[F_SEARCH].len) { press(B_DELETE); return; }
    if (vk == VK_JGPGUP || vk == VK_JGPGDN) { tx_key(&g_read, vk); return; }
    fd_key(&g_f[F_SEARCH], vk);
}

static void wheel(int step, int mx, int my)
{
    if (g_view == V_WRITE) { tx_layout(&g_write); tx_scroll(&g_write, g_write.top - step * 3); return; }
    if (g_view != V_MAIN) return;
    if (mx >= 0 && mx < SIDE_W)
    {
        g_folderTop -= step;
        if (g_folderTop > g_folders.n - 5) g_folderTop = g_folders.n - 5;
        if (g_folderTop < 0) g_folderTop = 0;
    }
    else if (my >= 0 && my < read_y())
    {
        g_top -= step * 3;
        if (g_top > g_rows + 1 - list_rows()) g_top = g_rows + 1 - list_rows();
        if (g_top < 0) g_top = 0;
    }
    else { tx_layout(&g_read); tx_scroll(&g_read, g_read.top - step * 3); }
}

static LRESULT mail_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    static int mx, my;
    switch (msg)
    {
        case WM_PAINT: draw(); cv_present(w); return 0;
        case WM_TIMER:
            if (g_run) redraw();
            else if (g_fresh) { g_fresh = 0; finish(); redraw(); }
            else if (g_ready && g_view == V_MAIN && g_rows <= PAGE_SIZE && GetTickCount() - g_lastLook > 300000) { g_lastLook = GetTickCount(); open_folder(g_folder, 1); }
            return 0;
        case WM_LBUTTONDOWN: mx = LP_X(lp); my = LP_Y(lp); click(mx, my); redraw(); return 0;
        case WM_MOUSEMOVE:
            mx = LP_X(lp); my = LP_Y(lp);
            if (!(wp & MK_LBUTTON)) return 0;
            if (g_drag == 1) { tx_mouse(&g_write, mx, my, 1); redraw(); }
            if (g_drag == 2) { tx_mouse(&g_read, mx, my, 1); redraw(); }
            return 0;
        case WM_LBUTTONUP:
            if (g_drag == 2 && g_read.cur == g_read.anchor && mx - g_downX < 4 && g_downX - mx < 4) link_click();
            g_drag = 0; redraw();
            return 0;
        case WM_MOUSEWHEEL: wheel(WP_WHEEL(wp) / 120, mx, my); redraw(); return 0;
        case WM_KEYDOWN: key((int)wp); redraw(); return 0;
        case WM_CHAR:
            if (key_down(VK_CONTROL) || (g_run && g_job.kind == J_SEND)) return 0;
            if (g_view == V_WRITE && wp >= 32) g_changed = 1;
            if (g_focus == F_COUNT) tx_char(&g_write, (int)wp); else fd_char(&g_f[g_focus], (int)wp);
            redraw();
            return 0;
        case WM_CLOSE:
            if (g_run && g_job.kind == J_SEND && !asks("메일을 보내는 중입니다.\n그만두고 닫을까요?")) return 0;
            if (!(g_run && g_job.kind == J_SEND) && !leave_write()) { redraw(); return 0; }
            break;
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
    for (int i = 0; i < F_COUNT; ++i) fd_commit(&g_f[i]);
    g_f[F_PASS].hide = 1;
    g_f[F_MAIL].ascii = g_f[F_USER].ascii = g_f[F_IMAP].ascii = g_f[F_IPORT].ascii = g_f[F_SMTP].ascii = g_f[F_SPORT].ascii = 1;
    g_read.ro = 1; g_read.limit = MAIL_LIMIT; g_write.limit = 1024 * 1024;
    tx_set(&g_read, "", 0); tx_set(&g_write, "", 0);
    app_dir(g_cfg, sizeof(g_cfg) - 12);
    memcpy(g_cfg + strlen(g_cfg), "mail.cfg", 9);
    cfg_load();
    if (g_acc.mail[0]) g_focus = F_PASS;
    app_run(mail_proc, "JGMail", APP, WIN_W, WIN_H);
    app_resizable();
    SetTimer(g_win, 1, 100, 0);
    if (g_acc.savePass) connect_now();
    app_loop();
}
