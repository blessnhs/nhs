/*
 * torrent_engine.h - jgtorrent without its window: files on the disk, connections to other clients, metadata of
 * magnet links, resume. torrent_net.h adds trackers and DHT.
 *
 * Threads: net_main (all connections, never waits), disk_main (the only one that touches files), a few that ask
 * trackers and one for DHT. Everything they share is protected by one lock that is held for short moments only.
 * A TORRENT is freed by the disk thread alone; other threads that wait for something keep its id, not the pointer.
 */
#ifndef TORRENT_ENGINE_H
#define TORRENT_ENGINE_H

typedef struct { short family; WORD port; DWORD ip; char zero[8]; } SOCKADDR_IN;
typedef struct { unsigned long long fd; short events, revents; } POLLFD_T;
#define AF_INET     2
#define SOCK_STREAM 1
#define SOCK_DGRAM  2
#define FIONBIO     0x8004667EU

DLLIMP int     socket(int af, int type, int proto);
DLLIMP int     connect(int s, const void* name, int len);
DLLIMP int     bind(int s, const void* name, int len);
DLLIMP int     listen(int s, int backlog);
DLLIMP int     accept(int s, void* name, int* len);
DLLIMP int     recv(int s, char* buf, int len, int flags);
DLLIMP int     recvfrom(int s, char* buf, int len, int flags, void* from, int* fromLen);
DLLIMP int     sendto(int s, const char* buf, int len, int flags, const void* to, int toLen);
DLLIMP int     closesocket(int s);
DLLIMP int     ioctlsocket(int s, int cmd, DWORD* arg);
DLLIMP int     WSAPoll(POLLFD_T* fds, UINT n, int timeout);
DLLIMP int     JgSockName(int s, int what, void* name);     /* what 0: own address, 1: the other one, 2: 1 open, 0 not yet, -1 failed */
DLLIMP int     JgSockSend(int s, const char* buf, int len); /* never waits: bytes taken, 0 when there is no room */
DLLIMP void    Sleep(DWORD ms);
DLLIMP HANDLE  CreateThread(void* sec, QWORD stack, DWORD (*fn)(void*), void* arg, DWORD flags, DWORD* id);
DLLIMP int     DeleteFileA(const char* path);
DLLIMP int     CreateDirectoryA(const char* path, void* sec);
DLLIMP int     RemoveDirectoryA(const char* path);
DLLIMP int     JG_ReserveFile(const char* path, QWORD size);
DLLIMP HANDLE  JG_OpenUpdate(const char* path);

static inline WORD swap16(WORD v) { return (WORD)(v << 8 | v >> 8); }
static inline DWORD be32(const BYTE* p) { return (DWORD)p[0] << 24 | (DWORD)p[1] << 16 | (DWORD)p[2] << 8 | p[3]; }
static inline void put32(BYTE* p, DWORD v) { p[0] = (BYTE)(v >> 24); p[1] = (BYTE)(v >> 16); p[2] = (BYTE)(v >> 8); p[3] = (BYTE)v; }

#define BLOCK      16384U
#define SMALL_FILE 65536U           /* the system writes larger files in place, smaller ones as a whole */
#define T_MAX      64
#define P_MAX      200
#define PIPE_MAX   160              /* requests on their way to one client */
#define SERVE_MAX  256              /* requests one client may have waiting here */
#define CAND_MAX   800
#define OPEN_MAX   20               /* files open at the same time */
#define MEM_MAX    (192U * 1024 * 1024)
#define HISTORY    300

enum { TS_STOP = 0, TS_CHECK, TS_META, TS_RUN, TS_ERROR, TS_GONE };
enum { HV_FULL = 1, HV_PART = 2, HV_BUSY = 4, HV_WANT = 8 };    /* PART: checked, but files nobody wants are not stored */
enum { P_CONNECT = 0, P_HAND, P_OPEN };
enum { DJ_PREP = 1, DJ_WRITE, DJ_READ, DJ_CLOSE, DJ_DELETE };
enum { ERR_OTHER = 0, ERR_CONFLICT };

typedef struct { QWORD part; DWORD bps; } RATE;
static void rate_add(RATE* r, DWORD n) { r->part += n; }
static void rate_second(RATE* r, DWORD ms)
{
    DWORD now = (DWORD)(r->part * 1000 / ms);
    r->bps = (DWORD)(((QWORD)r->bps * 2 + now) / 3);
    if (!now && r->bps < 200) r->bps = 0;
    r->part = 0;
}

typedef struct {
    DWORD idx, len, blocks, got;
    BYTE* buf;
    BYTE* st;                       /* one per block: 0 free, 1.. asked that many clients, 255 here */
    DWORD* who;                     /* address that sent it */
} PIECE;

typedef struct { DWORD ip, next; WORD port; BYTE tries, on, seed, plain; } CAND;      /* plain: no encryption the next time */

typedef struct {
    char  url[URL_CAP], msg[72];
    int   busy, fails, asked, done, seeds, leechers, interval;
    DWORD next;
} TRACKER;

typedef struct TORRENT {
    int      id, state, errKind;
    int      run;                   /* what the user wants */
    BYTE     hash[20];
    char     name[NAME_CAP], dir[80], err[128];
    BYTE*    info; DWORD infoLen;
    META     m;                     /* m.pieces is 0 until the metadata is here */
    BYTE*    have;
    WORD*    avail;
    int      prep, recheck, overwrite, seedOn;  /* seedOn: started by hand after the share ratio stopped it */
    DWORD    checkPos;
    PIECE*   act[64]; int actCount;
    QWORD    down, up, left, wantSize;
    DWORD    fullCount;
    RATE     rd, ru;
    CAND*    cand; int candCount;
    TRACKER* tr; int trCount;
    int      peers, seeds;
    BYTE*    mbuf; DWORD msize, mparts, mgot; BYTE* mst; DWORD* mtick;     /* metadata on its way */
    int      dirty, newInfo;
    DWORD    saveTick, dhtNext, chokeTick, metaTick;
    QWORD    order;
} TORRENT;

typedef struct { DWORD piece, begin, len; } REQ;

/* How far the encrypted start of a connection is. A calls, B is called. */
enum { M_NONE = 0, M_ASK, M_A_KEY, M_A_FIND, M_A_PAD, M_B_KEY, M_B_FIND, M_B_HEAD };
typedef struct { RC4 in, out; BYTE key[20], secret[DH_BYTES], find[20]; DWORD mark; } MSE;

typedef struct {
    int      fd, st, incoming, seed;
    DWORD    serial, ip, listenIp; WORD port, listenPort;
    TORRENT* t;
    DWORD    since, lastRx, lastTx, lastPiece, lastPex, nextPick, idleSince;
    BYTE*    rx; DWORD rxLen, rxCap;
    OUTBUF   tx; DWORD txOff;
    BYTE*    bits; DWORD bitsLen;
    BYTE     amChoke, amInt, peerChoke, peerInt, snubbed, ext, dht, gotBits;
    REQ      out[PIPE_MAX]; int outCount;
    REQ      in[SERVE_MAX]; int inCount, reading;
    int      extMeta, extPex; DWORD metaSize;
    QWORD    down, up;
    RATE     rd, ru;
    char     client[32];
    BYTE     pid[20];
    int      mreq;                  /* metadata part asked for, or -1 */
    int      mst, crypt;            /* M_ state; crypt: everything goes through RC4 now */
    MSE*     mse;
    DWORD    rxDone, txDone;        /* bytes of rx and tx that went through it already */
} PEER;

typedef struct JOB { struct JOB* next; int kind, tid; DWORD piece, begin, len, peer; BYTE* buf; DWORD* who; DWORD whoCount; int flag; } JOB;

static struct {
    int  port, maxDown, maxUp, maxPeers, dht, ratio, slots;     /* speeds in KB/s, 0: no limit; ratio in percent, 0: seed on */
    int  crypt, nat;                /* crypt 0: only when others ask for it, 1: try first, 2: nothing else; nat: open the port of the router */
    char dir[80], bootstrap[128];
} g_set = { 6881, 0, 0, 50, 1, 0, 6, 1, 1, "C:/Downloads", "" };

static TORRENT* g_t[T_MAX];
static int      g_tCount, g_nextId = 1;
static PEER*    g_p[P_MAX];
static int      g_pCount;
static DWORD    g_serial = 1;
static JOB     *g_jobs, *g_jobLast;
static QWORD    g_mem;                      /* bytes of pieces in memory */
static BYTE     g_peerId[20];
static char     g_dataDir[160];
static int      g_listen = -1, g_quit, g_diskIdle, g_saveAll;
static RATE     g_rd, g_ru;
static long long g_downTok, g_upTok;
static DWORD    g_histDown[HISTORY], g_histUp[HISTORY];
static int      g_histPos;
static DWORD    g_banned[64]; static int g_banCount;

static int g_lockWord;
static void lock(void) { while (__atomic_exchange_n(&g_lockWord, 1, __ATOMIC_ACQUIRE)) Sleep(1); }
static void unlock(void) { __atomic_store_n(&g_lockWord, 0, __ATOMIC_RELEASE); }

static QWORD g_seed = 88172645463325252ULL;
static DWORD rnd(void) { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 7; g_seed ^= g_seed << 17; return (DWORD)(g_seed >> 16); }

/* Ticks wrap around after 49 days: only compare differences */
static inline int due(DWORD now, DWORD when) { return (int)(now - when) >= 0; }

static TORRENT* t_find(int id) { for (int i = 0; i < g_tCount; ++i) if (g_t[i]->id == id) return g_t[i]; return 0; }
static TORRENT* t_by_hash(const BYTE* h)
{
    for (int i = 0; i < g_tCount; ++i) if (g_t[i]->state != TS_GONE && !memcmp(g_t[i]->hash, h, 20)) return g_t[i];
    return 0;
}

static void* zalloc(QWORD n) { void* p = malloc(n); if (p) memset(p, 0, n); return p; }

static void hex_text(const BYTE* h, char out[41])
{
    for (int i = 0; i < 20; ++i) { out[i * 2] = "0123456789abcdef"[h[i] >> 4]; out[i * 2 + 1] = "0123456789abcdef"[h[i] & 15]; }
    out[40] = 0;
}

static int job_add(int kind, TORRENT* t, DWORD piece, DWORD begin, DWORD len, BYTE* buf, DWORD peer)
{
    JOB* j = (JOB*)zalloc(sizeof(JOB));
    if (!j) return 0;
    j->kind = kind; j->tid = t->id; j->piece = piece; j->begin = begin; j->len = len; j->buf = buf; j->peer = peer;
    if (g_jobLast) g_jobLast->next = j; else g_jobs = j;
    g_jobLast = j;
    return 1;
}

/* ------------------------------------------------------------------ pieces */
static void t_count(TORRENT* t)
{
    t->left = t->wantSize = 0;
    t->fullCount = 0;
    if (!t->have) return;
    for (DWORD i = 0; i < t->m.pieces; ++i)
    {
        DWORD n = piece_size(&t->m, i);
        if (t->have[i] & HV_FULL) ++t->fullCount;
        if (!(t->have[i] & HV_WANT)) continue;
        t->wantSize += n;
        if (!(t->have[i] & (HV_FULL | HV_PART))) t->left += n;
    }
}

/* Which pieces are needed for the files the user wants */
static void t_want(TORRENT* t)
{
    if (!t->have) return;
    for (DWORD i = 0; i < t->m.pieces; ++i) t->have[i] &= (BYTE)~HV_WANT;
    for (int k = 0; k < t->m.fileCount; ++k)
    {
        const TFILE* f = &t->m.files[k];
        if (!f->want || f->pad || !f->size) continue;
        DWORD a = (DWORD)(f->offset / t->m.pieceLen), b = (DWORD)((f->offset + f->size - 1) / t->m.pieceLen);
        for (DWORD i = a; i <= b; ++i) t->have[i] |= HV_WANT;
    }
    t_count(t);
}

static void piece_free(PIECE* a)
{
    if (a->buf) { free(a->buf); g_mem -= a->len; }
    if (a->st) free(a->st);
    if (a->who) free(a->who);
    free(a);
}

static PIECE* piece_active(TORRENT* t, DWORD idx) { for (int i = 0; i < t->actCount; ++i) if (t->act[i]->idx == idx) return t->act[i]; return 0; }

static void piece_drop(TORRENT* t, PIECE* a)
{
    for (int i = 0; i < t->actCount; ++i)
        if (t->act[i] == a) { t->act[i] = t->act[--t->actCount]; break; }
    piece_free(a);
}

static void t_error(TORRENT* t, const char* msg, int kind)
{
    if (t->state == TS_GONE) return;
    t->state = TS_ERROR;
    t->errKind = kind;
    str_copy(t->err, msg, sizeof(t->err));
    t->dirty = 1;
}

/* ------------------------------------------------------------- disk thread */
static int g_openCount;
static DWORD g_useClock;

static void full_path(const TORRENT* t, const TFILE* f, char out[PATH_CAP]) { snprintf(out, PATH_CAP, "%s/%s", t->dir, f->path); }

static void file_close(TFILE* f) { if (f->h) { CloseHandle(f->h); f->h = 0; --g_openCount; } f->writable = 0; }

static void files_close(TORRENT* t) { for (int i = 0; i < t->m.fileCount; ++i) file_close(&t->m.files[i]); }

/* Folders above the file */
static void make_dirs(const char* path)
{
    static char last[PATH_CAP];
    char d[PATH_CAP];
    int n = (int)(base_name(path) - path);
    if (n < 4) return;
    str_copy(d, path, PATH_CAP);
    d[n - 1] = 0;
    if (same_text(d, last)) return;
    for (int i = 3; i < n; ++i)
        if (d[i] == '/' || !d[i])
        {
            char c = d[i];
            d[i] = 0;
            CreateDirectoryA(d, 0);                     /* fails when it is there already */
            d[i] = c;
        }
    str_copy(last, d, PATH_CAP);
}

static int file_open(TORRENT* t, TFILE* f, int write)
{
    char path[PATH_CAP];
    f->used = ++g_useClock;
    if (f->h && (f->writable || !write)) return 1;
    file_close(f);
    if (g_openCount >= OPEN_MAX)
    {
        TFILE* old = 0;
        for (int k = 0; k < g_tCount; ++k)
            for (int i = 0; i < g_t[k]->m.fileCount; ++i)
            {
                TFILE* x = &g_t[k]->m.files[i];
                if (x->h && (!old || (int)(x->used - old->used) < 0)) old = x;
            }
        if (old) file_close(old);
    }
    full_path(t, f, path);
    if (write && !f->ours)
    {
        if (!f->over && file_exists(path)) return 0;    /* somebody else made it in the meantime */
        make_dirs(path);
        if (!JG_ReserveFile(path, f->size)) return 0;
        f->ours = 1;
        f->found = 0;
    }
    HANDLE h = JG_OpenUpdate(path);
    f->writable = h != INVALID_HANDLE_VALUE;
    if (!f->writable && !write) h = CreateFileA(path, GENERIC_READ, 1, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return 0;
    f->h = h;
    ++g_openCount;
    return 1;
}

static int file_io(TORRENT* t, TFILE* f, QWORD off, BYTE* buf, DWORD n, int write)
{
    if (f->size <= SMALL_FILE)
    {
        char path[PATH_CAP];
        DWORD got = 0;
        BYTE* all = 0;
        int ok = 0;
        full_path(t, f, path);
        if (f->ours || f->found) all = file_load(path, SMALL_FILE, &got);
        if (all && got != (DWORD)f->size) { free(all); all = 0; }
        if (!write)
        {
            if (all) { memcpy(buf, all + off, n); free(all); }
            return all != 0;
        }
        if (!f->ours && !f->over && !all && file_exists(path)) return 0;
        if (!all) all = (BYTE*)zalloc(f->size + 1);
        if (!all) return 0;
        memcpy(all + off, buf, n);
        make_dirs(path);
        ok = file_save(path, all, (DWORD)f->size);
        free(all);
        if (ok) { f->ours = 1; f->found = 0; }
        return ok;
    }
    if (!file_open(t, f, write)) return 0;
    DWORD done = 0;
    int high = (int)(off >> 32);
    SetFilePointer(f->h, (int)(DWORD)off, &high, 0);
    int ok = write ? WriteFile(f->h, buf, n, &done, 0) : ReadFile(f->h, buf, n, &done, 0);
    if (!ok || done != n) { file_close(f); return 0; }
    return 1;
}

/* Bytes of the torrent, across its files. *skipped is set when a file is not stored because nobody wants it. */
static int store_io(TORRENT* t, QWORD pos, BYTE* buf, DWORD len, int write, int* skipped)
{
    META* m = &t->m;
    for (int i = file_at(m, pos); len; ++i)
    {
        if (i >= m->fileCount) return 0;
        TFILE* f = &m->files[i];
        if (pos >= f->offset + f->size) continue;
        QWORD off = pos - f->offset, room = f->size - off;
        DWORD n = room < len ? (DWORD)room : len;
        if (f->pad) { if (!write) memset(buf, 0, n); }
        else if (write && !f->want && !f->ours) { if (skipped) *skipped = 1; }
        else if (!write && !f->ours && !f->found) return 0;
        else if (!file_io(t, f, off, buf, n, write)) return 0;
        pos += n; buf += n; len -= n;
    }
    return 1;
}

/* What is in a folder, so that a torrent with thousands of files does not list it thousands of times */
typedef struct { char dir[PATH_CAP]; FINDDATA* e; int count, cap; } LISTING;

static const FINDDATA* listing_find(LISTING* l, const char* path)
{
    char d[PATH_CAP];
    const char* b = base_name(path);
    str_copy(d, path, PATH_CAP);
    d[b - path] = 0;
    if (!same_text(d, l->dir))
    {
        FINDDATA fd;
        l->count = 0;
        str_copy(l->dir, d, PATH_CAP);
        str_copy(d + (b - path), "*", 2);
        HANDLE h = FindFirstFileA(d, &fd);
        for (int more = h != INVALID_HANDLE_VALUE; more; more = FindNextFileA(h, &fd))
        {
            if (l->count == l->cap)
            {
                int cap = l->cap ? l->cap * 2 : 64;
                FINDDATA* e = (FINDDATA*)malloc((QWORD)cap * sizeof(FINDDATA));
                if (!e) break;
                if (l->e) { memcpy(e, l->e, (QWORD)l->count * sizeof(FINDDATA)); free(l->e); }
                l->e = e; l->cap = cap;
            }
            l->e[l->count++] = fd;
        }
        if (h != INVALID_HANDLE_VALUE) FindClose(h);
    }
    static int hint;                                    /* files usually come in the same order */
    for (int k = 0; k < l->count; ++k)
    {
        int i = (hint + k) % l->count;
        if (same_text(l->e[i].name, b)) { hint = i + 1; return &l->e[i]; }
    }
    return 0;
}

static void clear_range(TORRENT* t, const TFILE* f)
{
    if (!f->size) return;
    DWORD a = (DWORD)(f->offset / t->m.pieceLen), b = (DWORD)((f->offset + f->size - 1) / t->m.pieceLen);
    for (DWORD i = a; i <= b; ++i) t->have[i] &= (BYTE)~(HV_FULL | HV_PART);
}

/* Compare the disk with what we think is there. Never touches a file that is not ours.
 * live: only the choice of files changed, the torrent goes on if nothing special is found */
static void disk_prepare(TORRENT* t, int live)
{
    LISTING l;
    char msg[128];
    int check = t->recheck;
    memset(&l, 0, sizeof(l));
    msg[0] = 0;
    files_close(t);
    for (int i = 0; i < t->m.fileCount && !msg[0] && !g_quit; ++i)
    {
        TFILE* f = &t->m.files[i];
        char path[PATH_CAP];
        if (f->pad) continue;
        full_path(t, f, path);
        const FINDDATA* e = listing_find(&l, path);
        int dir = e && (e->attributes & FILE_ATTRIBUTE_DIRECTORY);
        int same = e && !dir && ((QWORD)e->sizeHigh << 32 | e->sizeLow) == f->size;
        f->found = 0;
        if (f->ours && !same) { f->ours = 0; lock(); clear_range(t, f); unlock(); }
        if (f->ours) continue;
        if (e && f->want && t->overwrite && !dir) { f->over = 1; continue; }
        if (same && f->size) { f->found = 1; check = 1; }
        else if (same) f->ours = 1;
        else if (e && f->want) snprintf(msg, sizeof(msg), "이미 있는 다른 파일과 이름이 같습니다: %.*s", whole_chars(base_name(path), 60), base_name(path));
        else if (!e && f->want && !f->size) { make_dirs(path); f->ours = (BYTE)file_save(path, "", 0); }
    }
    if (l.e) free(l.e);
    lock();
    t->recheck = t->overwrite = 0;
    t->prep = 2;
    if (msg[0]) t_error(t, msg, ERR_CONFLICT);
    else if (live && !check) {}
    else if (t->state != TS_GONE)
    {
        t->state = check ? TS_CHECK : t->run ? TS_RUN : TS_STOP;
        t->checkPos = 0;
    }
    t_count(t);
    t->dirty = 1;
    unlock();
}

/* One piece of a check. Called when nothing else is to be done. */
static void disk_check(TORRENT* t)
{
    DWORD i = t->checkPos, n = piece_size(&t->m, i);
    static BYTE* buf; static DWORD cap;
    BYTE h[20];
    if (cap < n) { if (buf) free(buf); buf = (BYTE*)malloc(n); cap = buf ? n : 0; }
    int ok = buf && store_io(t, (QWORD)i * t->m.pieceLen, buf, n, 0, 0);
    if (ok) { sha1(buf, n, h); ok = !memcmp(h, t->m.hashes + (QWORD)i * 20, 20); }
    lock();
    t->have[i] = (BYTE)((t->have[i] & ~HV_FULL) | (ok ? HV_FULL : 0));
    if (ok) t->have[i] &= (BYTE)~HV_PART;
    t->checkPos = ++i;
    unlock();
    if (i < t->m.pieces) return;

    char msg[128];
    msg[0] = 0;
    for (int k = 0; k < t->m.fileCount; ++k)
    {
        TFILE* f = &t->m.files[k];
        if (!f->found) continue;
        int any = 0;
        for (DWORD a = (DWORD)(f->offset / t->m.pieceLen); a <= (f->offset + f->size - 1) / t->m.pieceLen; ++a)
            any |= t->have[a] & HV_FULL;
        f->found = 0;
        file_close(f);
        if (any) f->ours = 1;                           /* a part of this download from before */
        else if (f->want && !msg[0])
            snprintf(msg, sizeof(msg), "이미 있는 다른 파일과 이름이 같습니다: %.*s", whole_chars(base_name(f->path), 60), base_name(f->path));
    }
    lock();
    if (t->state == TS_CHECK)
    {
        if (msg[0]) { t->prep = 0; t_error(t, msg, ERR_CONFLICT); }
        else t->state = t->run ? TS_RUN : TS_STOP;
    }
    t_count(t);
    t->dirty = 1;
    unlock();
}

static void torrent_free(TORRENT* t)
{
    while (t->actCount) piece_drop(t, t->act[0]);
    meta_free(&t->m);
    if (t->info) free(t->info);
    if (t->have) free(t->have);
    if (t->avail) free(t->avail);
    if (t->cand) free(t->cand);
    if (t->tr) free(t->tr);
    if (t->mbuf) free(t->mbuf);
    if (t->mst) free(t->mst);
    if (t->mtick) free(t->mtick);
    free(t);
}

static void state_path(const BYTE* hash, const char* ext, char out[PATH_CAP])
{
    char hex[41];
    hex_text(hash, hex);
    snprintf(out, PATH_CAP, "%sdata/%s.%s", g_dataDir, hex, ext);
}

static int dir_empty(const char* dir)
{
    char spec[PATH_CAP];
    FINDDATA fd;
    int empty = 1;
    snprintf(spec, sizeof(spec), "%s/*", dir);
    HANDLE h = FindFirstFileA(spec, &fd);
    if (h == INVALID_HANDLE_VALUE) return 1;
    do { if (!same_text(fd.name, ".") && !same_text(fd.name, "..")) empty = 0; } while (empty && FindNextFileA(h, &fd));
    FindClose(h);
    return empty;
}

static void disk_delete(TORRENT* t, int withFiles)
{
    char path[PATH_CAP];
    files_close(t);
    for (int i = 0; withFiles && i < t->m.fileCount; ++i)
        if (t->m.files[i].ours && !t->m.files[i].pad) { full_path(t, &t->m.files[i], path); DeleteFileA(path); }
    for (int i = t->m.fileCount - 1; withFiles && i >= 0; --i)          /* then the folders that are empty now */
    {
        if (t->m.files[i].pad) continue;
        full_path(t, &t->m.files[i], path);
        for (int n = (int)strlen(path); n > (int)strlen(t->dir) + 1; --n)
            if (path[n] == '/') { path[n] = 0; if (!dir_empty(path) || !RemoveDirectoryA(path)) break; }
    }
    state_path(t->hash, "state", path); DeleteFileA(path);
    state_path(t->hash, "torrent", path); DeleteFileA(path);
    lock();
    for (int i = 0; i < g_tCount; ++i)
        if (g_t[i] == t) { for (--g_tCount; i < g_tCount; ++i) g_t[i] = g_t[i + 1]; break; }
    torrent_free(t);
    unlock();
}

/* A .torrent file that this program (and any other) can open again */
static void save_torrent_file(TORRENT* t)
{
    OUTBUF o;
    char path[PATH_CAP];
    memset(&o, 0, sizeof(o));
    ob_text(&o, "d");
    if (t->trCount)
    {
        ob_key(&o, "announce"); ob_str(&o, t->tr[0].url, (DWORD)strlen(t->tr[0].url));
        ob_key(&o, "announce-list"); ob_text(&o, "l");
        for (int i = 0; i < t->trCount; ++i) { ob_text(&o, "l"); ob_str(&o, t->tr[i].url, (DWORD)strlen(t->tr[i].url)); ob_text(&o, "e"); }
        ob_text(&o, "e");
    }
    ob_key(&o, "info"); ob_add(&o, t->info, t->infoLen);
    ob_text(&o, "e");
    state_path(t->hash, "torrent", path);
    if (!o.bad) file_save(path, o.p, o.len);
    ob_free(&o);
}

static void save_state(TORRENT* t)
{
    OUTBUF o;
    char path[PATH_CAP];
    memset(&o, 0, sizeof(o));
    lock();
    t->dirty = 0;
    t->saveTick = GetTickCount();
    ob_text(&o, "d");
    ob_int(&o, "added", (long long)t->order);
    ob_key(&o, "dir"); ob_str(&o, t->dir, (DWORD)strlen(t->dir));
    ob_int(&o, "down", (long long)t->down);
    if (t->have)
    {
        ob_key(&o, "files"); ob_num(&o, t->m.fileCount); ob_text(&o, ":");
        for (int i = 0; i < t->m.fileCount; ++i) { char c = (char)('0' + (t->m.files[i].want | t->m.files[i].ours << 1)); ob_add(&o, &c, 1); }
        ob_key(&o, "have"); ob_num(&o, t->m.pieces); ob_text(&o, ":");
        for (DWORD i = 0; i < t->m.pieces; ++i) { char c = (char)('0' + (t->have[i] & (HV_FULL | HV_PART))); ob_add(&o, &c, 1); }
    }
    ob_key(&o, "name"); ob_str(&o, t->name, (DWORD)strlen(t->name));
    ob_int(&o, "run", t->run);
    ob_key(&o, "trackers"); ob_text(&o, "l");
    for (int i = 0; i < t->trCount; ++i) ob_str(&o, t->tr[i].url, (DWORD)strlen(t->tr[i].url));
    ob_text(&o, "e");
    ob_int(&o, "up", (long long)t->up);
    ob_text(&o, "e");
    unlock();
    state_path(t->hash, "state", path);
    if (!o.bad) file_save(path, o.p, o.len);
    ob_free(&o);
}

static PEER* p_find(DWORD serial) { for (int i = 0; i < g_pCount; ++i) if (g_p[i]->serial == serial) return g_p[i]; return 0; }
static void p_send(PEER* p, int id, const void* data, DWORD len);
static void ban(DWORD ip) { if (g_banCount < 64) g_banned[g_banCount++] = ip; }
static int  is_banned(DWORD ip) { for (int i = 0; i < g_banCount; ++i) if (g_banned[i] == ip) return 1; return 0; }

static void disk_piece(TORRENT* t, JOB* j)
{
    BYTE h[20], num[4];
    int skipped = 0, stored = 0, good;
    sha1(j->buf, j->len, h);
    good = !memcmp(h, t->m.hashes + (QWORD)j->piece * 20, 20);
    if (good) stored = store_io(t, (QWORD)j->piece * t->m.pieceLen, j->buf, j->len, 1, &skipped);
    lock();
    t->have[j->piece] &= (BYTE)~HV_BUSY;
    if (stored)
    {
        t->have[j->piece] |= skipped ? HV_PART : HV_FULL;
        if (t->have[j->piece] & HV_WANT) t->left -= j->len;
        t->down += j->len;
        if (!skipped) ++t->fullCount;
        t->dirty = 1;
        put32(num, j->piece);
        for (int i = 0; i < g_pCount && !skipped; ++i) if (g_p[i]->t == t && g_p[i]->st == P_OPEN) p_send(g_p[i], 4, num, 4);
        if (!t->left && t->state == TS_RUN)
        {
            for (int i = 0; i < t->trCount; ++i) { t->tr[i].done = 1; t->tr[i].next = GetTickCount(); }    /* tell the trackers */
        }
    }
    else if (good) t_error(t, "디스크에 쓰지 못했습니다. 남은 공간과 쓰기 금지를 확인하세요. (FAT32는 파일 하나에 4GB까지)", ERR_OTHER);
    else
    {
        int one = 1;                                    /* wrong data: only one sender means we know who it was */
        for (DWORD i = 1; i < j->whoCount; ++i) one &= j->who[i] == j->who[0];
        if (one && j->whoCount) ban(j->who[0]);
    }
    g_mem -= j->len;
    unlock();
}

static void disk_block(TORRENT* t, JOB* j)
{
    BYTE* b = (BYTE*)malloc(j->len + 8);
    int ok = b && store_io(t, (QWORD)j->piece * t->m.pieceLen + j->begin, b + 8, j->len, 0, 0);
    lock();
    PEER* p = p_find(j->peer);
    if (p)
    {
        --p->reading;
        if (ok && p->t == t && !p->amChoke)
        {
            put32(b, j->piece); put32(b + 4, j->begin);
            p_send(p, 7, b, j->len + 8);
            rate_add(&p->ru, j->len); rate_add(&t->ru, j->len); rate_add(&g_ru, j->len);
            p->up += j->len; t->up += j->len;
            t->dirty = 1;
        }
    }
    if (!ok && b && t->state == TS_RUN) t_error(t, "받은 파일을 읽을 수 없습니다. 다시 검사하세요.", ERR_OTHER);
    unlock();
    if (b) free(b);
}

static DWORD disk_main(void* arg)
{
    (void)arg;
    while (1)
    {
        TORRENT *t = 0, *save = 0, *check = 0;
        DWORD now = GetTickCount();
        lock();
        JOB* j = g_jobs;
        if (j) { g_jobs = j->next; if (!g_jobs) g_jobLast = 0; t = t_find(j->tid); }
        for (int i = 0; i < g_tCount; ++i)
        {
            TORRENT* x = g_t[i];
            if (x->state == TS_GONE) continue;
            if (x->dirty && (g_saveAll || (int)(now - x->saveTick) > 15000)) save = x;
            if (x->state == TS_CHECK && !check) check = x;
        }
        g_diskIdle = !j && !save;
        unlock();
        if (j && t)
        {
            if (j->kind == DJ_PREP) disk_prepare(t, j->flag);
            else if (j->kind == DJ_WRITE) disk_piece(t, j);
            else if (j->kind == DJ_READ) disk_block(t, j);
            else if (j->kind == DJ_CLOSE) files_close(t);
            else if (j->kind == DJ_DELETE) { disk_delete(t, j->flag); save = check = 0; }
        }
        if (j) { if (j->buf) free(j->buf); if (j->who) free(j->who); free(j); }
        if (save)
        {
            if (save->newInfo) { save->newInfo = 0; save_torrent_file(save); }
            save_state(save);
        }
        else if (!j && check && !g_quit) disk_check(check);
        else if (!j) Sleep(g_quit ? 1 : 3);
    }
    return 0;
}

/* ----------------------------------------------------------------- torrents */
#ifndef LOOPBACK_OK
#define LOOPBACK_OK 0               /* tests set it: nobody else can be behind 127.x.x.x */
#endif

static void cand_add(TORRENT* t, DWORD ip, WORD port)
{
    const BYTE* b = (const BYTE*)&ip;
    if (!ip || !port || b[0] == 0 || b[0] >= 224 || (b[0] == 127 && !LOOPBACK_OK) || is_banned(ip)) return;
    for (int i = 0; i < t->candCount; ++i)
    {
        CAND* c = &t->cand[i];
        if (c->ip != ip || c->port != port) continue;
        if (!c->on && c->tries >= 8 && c->tries < 200) { c->tries = 5; c->next = GetTickCount() + 60000; }  /* still around, it seems */
        return;
    }
    if (!t->cand && !(t->cand = (CAND*)zalloc(CAND_MAX * sizeof(CAND)))) return;
    int at = t->candCount;
    if (at == CAND_MAX)                                 /* full: take the place of one that did not answer */
    {
        for (at = 0; at < CAND_MAX && (t->cand[at].on || t->cand[at].tries < 2); ++at) {}
        if (at == CAND_MAX) return;
    }
    else ++t->candCount;
    memset(&t->cand[at], 0, sizeof(CAND));
    t->cand[at].ip = ip; t->cand[at].port = port;
    t->cand[at].next = GetTickCount();
}

static void cand_list(TORRENT* t, const BYTE* s, DWORD n)
{
    for (; n >= 6; s += 6, n -= 6) { DWORD ip; WORD port; memcpy(&ip, s, 4); memcpy(&port, s + 4, 2); cand_add(t, ip, port); }
}

static void tracker_add(TORRENT* t, const char* url)
{
    if (t->trCount >= TRACKERS) return;
    for (int i = 0; i < t->trCount; ++i) if (same_text(t->tr[i].url, url)) return;
    if (!t->tr && !(t->tr = (TRACKER*)zalloc(TRACKERS * sizeof(TRACKER)))) return;
    memset(&t->tr[t->trCount], 0, sizeof(TRACKER));
    t->tr[t->trCount].seeds = t->tr[t->trCount].leechers = -1;
    t->tr[t->trCount].next = GetTickCount();
    str_copy(t->tr[t->trCount++].url, url, URL_CAP);
}

static void p_close(int at, int retrySec);

static void t_peers_off(TORRENT* t) { for (int i = g_pCount - 1; i >= 0; --i) if (g_p[i]->t == t) p_close(i, 30); }

/* Takes over the bytes of the info dictionary */
static int t_set_info(TORRENT* t, BYTE* info, DWORD len, const char** err)
{
    META m;
    if (!meta_parse(info, len, &m, err)) return 0;
    BYTE* have = (BYTE*)zalloc(m.pieces);
    WORD* avail = (WORD*)zalloc((QWORD)m.pieces * 2);
    if (!have || !avail) { if (have) free(have); if (avail) free(avail); meta_free(&m); *err = "메모리가 부족합니다."; return 0; }
    t->info = info; t->infoLen = len;
    t->m = m; t->have = have; t->avail = avail;
    str_copy(t->name, m.name, NAME_CAP);
    t_want(t);
    return 1;
}

static TORRENT* t_new(const BYTE hash[20], const char* dir)
{
    if (g_tCount >= T_MAX) return 0;
    TORRENT* t = (TORRENT*)zalloc(sizeof(TORRENT));
    if (!t) return 0;
    t->id = g_nextId++;
    memcpy(t->hash, hash, 20);
    str_copy(t->dir, dir, sizeof(t->dir));
    int n = (int)strlen(t->dir);
    while (n > 2 && t->dir[n - 1] == '/') t->dir[--n] = 0;
    t->run = 1;
    t->dirty = 1;
    t->saveTick = GetTickCount() - 20000;
    t->chokeTick = t->saveTick;
    SYSTEMTIME st;
    memset(&st, 0, sizeof(st));
    GetLocalTime(&st);
    t->order = ((((QWORD)st.year * 13 + st.month) * 32 + st.day) * 24 + st.hour) * 3600 + st.minute * 60 + st.second;
    g_t[g_tCount++] = t;
    return t;
}

/* Bring a torrent into the state the user wants */
static void t_go(TORRENT* t)
{
    if (t->state == TS_GONE) return;
    if (!t->have) { t->state = t->run ? TS_META : TS_STOP; return; }
    if (!t->run) { t->state = TS_STOP; return; }
    if (t->prep == 2) { t->state = TS_RUN; return; }
    t->state = TS_CHECK;
    t->checkPos = 0;
    if (t->prep == 0) { t->prep = 1; job_add(DJ_PREP, t, 0, 0, 0, 0, 0); }
    if (t->prep == 1) t->state = TS_STOP;               /* disk_prepare sets what comes next */
}

static void t_stopped(TORRENT* t);

static void t_start(TORRENT* t)
{
    if (t->state == TS_GONE || (t->run && t->state != TS_ERROR)) return;
    t->run = 1;
    t->seedOn = t->have && !t->left;
    t->dirty = 1;
    if (t->state == TS_ERROR) { t->prep = 0; if (t->errKind == ERR_CONFLICT) t->overwrite = 1; }
    t->err[0] = 0;
    for (int i = 0; i < t->trCount; ++i) { t->tr[i].next = GetTickCount(); t->tr[i].fails = 0; }
    for (int i = 0; i < t->candCount; ++i) if (!t->cand[i].on) { t->cand[i].next = GetTickCount(); t->cand[i].tries = 0; }
    t->dhtNext = GetTickCount();
    t_go(t);
}

static void t_stop(TORRENT* t)
{
    if (t->state == TS_GONE) return;
    t->run = 0;
    t->dirty = 1;
    if (t->state != TS_ERROR && t->state != TS_CHECK) t->state = TS_STOP;   /* a check goes on to its end */
    t_peers_off(t);
    while (t->actCount) piece_drop(t, t->act[0]);
    t_stopped(t);
    if (t->have) job_add(DJ_CLOSE, t, 0, 0, 0, 0, 0);
}

static void t_recheck(TORRENT* t)
{
    if (!t->have || t->state == TS_GONE || t->state == TS_CHECK || t->prep == 1) return;
    t_peers_off(t);
    while (t->actCount) piece_drop(t, t->act[0]);
    t->err[0] = 0;
    t->state = TS_STOP;
    t->recheck = 1;
    t->prep = 1;
    job_add(DJ_PREP, t, 0, 0, 0, 0, 0);
}

static void t_remove(TORRENT* t, int withFiles)
{
    if (t->state == TS_GONE) return;
    t_stop(t);
    t->state = TS_GONE;
    if (job_add(DJ_DELETE, t, 0, 0, 0, 0, 0)) g_jobLast->flag = withFiles;
}

static void t_file_want(TORRENT* t, int file, int want)
{
    if (!t->have || file < 0 || file >= t->m.fileCount) return;
    TFILE* f = &t->m.files[file];
    if (f->want == want || f->pad) return;
    f->want = (BYTE)want;
    if (want && !f->ours && f->size)                    /* the shared pieces at its ends have to come again */
        for (DWORD i = (DWORD)(f->offset / t->m.pieceLen); i <= (f->offset + f->size - 1) / t->m.pieceLen; ++i) t->have[i] &= (BYTE)~HV_PART;
    t_want(t);
    t->dirty = 1;
}

/* After a change of the wanted files: look at the disk again (a file may be there already, or is empty) */
static void t_files_changed(TORRENT* t)
{
    if (t->prep == 2 && t->state == TS_RUN) { if (job_add(DJ_PREP, t, 0, 0, 0, 0, 0)) g_jobLast->flag = 1; }
    else if (t->state == TS_STOP && t->prep == 2) t->prep = 0;
}

/* ------------------------------------------------------------- connections */
static void p_send(PEER* p, int id, const void* data, DWORD len)
{
    BYTE h[5];
    put32(h, len + 1); h[4] = (BYTE)id;
    ob_add(&p->tx, h, 5);
    if (len) ob_add(&p->tx, data, len);
}

static void p_ext(PEER* p, int id, OUTBUF* o)
{
    BYTE h[6];
    if (o->bad) return;
    put32(h, o->len + 2); h[4] = 20; h[5] = (BYTE)id;
    ob_add(&p->tx, h, 6);
    ob_add(&p->tx, o->p, o->len);
}

static inline int has_bit(const PEER* p, DWORD i) { return i / 8 < p->bitsLen && (p->bits[i / 8] & (0x80 >> (i & 7))); }

static void block_release(PEER* p, const REQ* r)
{
    PIECE* a = piece_active(p->t, r->piece);
    if (a && a->st[r->begin / BLOCK] != 255 && a->st[r->begin / BLOCK]) --a->st[r->begin / BLOCK];
}

static void requests_release(PEER* p)
{
    for (int i = 0; i < p->outCount; ++i) block_release(p, &p->out[i]);
    p->outCount = 0;
}

static CAND* cand_of(PEER* p)
{
    for (int i = 0; p->t && i < p->t->candCount; ++i)
        if (p->t->cand[i].ip == p->ip && p->t->cand[i].port == p->listenPort) return &p->t->cand[i];
    return 0;
}

static void p_close(int at, int retrySec)
{
    PEER* p = g_p[at];
    TORRENT* t = p->t;
    if (t)
    {
        CAND* c = cand_of(p);
        requests_release(p);
        if (p->mreq >= 0 && t->mst && (DWORD)p->mreq < t->mparts && t->mst[p->mreq] == 1) t->mst[p->mreq] = 0;
        if (c)
        {
            c->on = 0;
            if (p->st == P_OPEN) c->tries = 0;
            if (c->tries < 200) ++c->tries;
            c->next = GetTickCount() + (DWORD)(retrySec ? retrySec : 60 * c->tries) * 1000U;
            if (p->st == P_HAND && !p->incoming && g_set.crypt == 1 && c->tries < 200)     /* once more, the other way */
            {
                if (p->mse) { --c->tries; c->next = GetTickCount() + 500; }
                c->plain = p->mse != 0;
            }
        }
        if (t->avail) for (DWORD i = 0; i < t->m.pieces; ++i) if (has_bit(p, i) && t->avail[i]) --t->avail[i];
    }
    closesocket(p->fd);
    if (p->rx) free(p->rx);
    if (p->bits) free(p->bits);
    if (p->mse) free(p->mse);
    ob_free(&p->tx);
    free(p);
    g_p[at] = g_p[--g_pCount];
}

static PEER* p_new(int fd, DWORD ip, WORD port, TORRENT* t)
{
    PEER* p = g_pCount < P_MAX ? (PEER*)zalloc(sizeof(PEER)) : 0;
    if (!p) return 0;
    p->fd = fd; p->ip = ip; p->port = port; p->t = t;
    p->serial = g_serial++;
    p->since = p->lastRx = p->lastTx = p->lastPiece = p->lastPex = p->idleSince = GetTickCount();
    p->amChoke = p->peerChoke = 1;
    p->mreq = -1;
    g_p[g_pCount++] = p;
    return p;
}

static void p_handshake(PEER* p)
{
    BYTE h[68];
    memset(h, 0, sizeof(h));
    h[0] = 19;
    memcpy(h + 1, "BitTorrent protocol", 19);
    h[25] = 0x10;                                       /* extension messages */
    if (g_set.dht) h[27] = 0x01;
    memcpy(h + 28, p->t->hash, 20);
    memcpy(h + 48, g_peerId, 20);
    ob_add(&p->tx, h, 68);
}

/* ------------------------------------------------------- encrypted start */
static void mse_hash(const char* name, const BYTE* d, DWORD n, BYTE out[20])
{
    SHA1 h;
    sha1_init(&h); sha1_add(&h, name, 4); sha1_add(&h, d, n); sha1_end(&h, out);
}

/* Our number and some bytes without a meaning */
static int mse_begin(PEER* p, int state)
{
    BYTE pub[DH_BYTES], pad[512];
    DWORD n = rnd() % 513;
    if (!(p->mse = (MSE*)zalloc(sizeof(MSE)))) return 0;
    for (int i = 0; i < 20; ++i) p->mse->key[i] = (BYTE)rnd();
    for (DWORD i = 0; i < n; ++i) pad[i] = (BYTE)rnd();
    dh_power(0, p->mse->key, pub);
    ob_add(&p->tx, pub, DH_BYTES);
    ob_add(&p->tx, pad, n);
    p->mst = state;
    return 1;
}

static int mse_need(PEER* p, DWORD n)
{
    if (p->rxLen < n) return 0;
    if (p->rxDone < n) { rc4(&p->mse->in, p->rx + p->rxDone, n - p->rxDone); p->rxDone = n; }
    return 1;
}

/* From here on the bytes in rx are the ones of the torrent protocol */
static int mse_ready(PEER* p, DWORD at, int crypt)
{
    if (crypt) mse_need(p, p->rxLen);
    p->rxLen -= at;
    if (p->rxLen) memmove(p->rx, p->rx + at, p->rxLen);
    p->crypt = crypt;
    p->txDone = p->tx.len;
    p->rxDone = 0;
    p->mst = M_NONE;
    return 1;
}

/* 1: the handshake can be read, 0: more bytes are needed, -1: close */
static int mse_step(PEER* p)
{
    static const BYTE plain[21] = "\023BitTorrent protocol";
    MSE* m = p->mse;
    BYTE a[20], b[20], head[14];
    DWORD start;
    if (p->mst == M_ASK)
    {
        DWORD n = p->rxLen < 20 ? p->rxLen : 20;
        if (!memcmp(p->rx, plain, n)) return n < 20 ? 0 : g_set.crypt == 2 ? -1 : (p->mst = M_NONE, 1);
        if (!mse_begin(p, M_B_KEY)) return -1;
        m = p->mse;
    }
    if (p->mst == M_A_KEY || p->mst == M_B_KEY)
    {
        if (p->rxLen < DH_BYTES) return 0;
        if (!dh_power(p->rx, m->key, m->secret)) return -1;
        m->mark = DH_BYTES;
        if (p->mst == M_B_KEY) { mse_hash("req1", m->secret, DH_BYTES, m->find); p->mst = M_B_FIND; }
        else
        {
            mse_hash("req1", m->secret, DH_BYTES, a);
            ob_add(&p->tx, a, 20);
            mse_hash("req2", p->t->hash, 20, a); mse_hash("req3", m->secret, DH_BYTES, b);
            for (int i = 0; i < 20; ++i) a[i] ^= b[i];
            ob_add(&p->tx, a, 20);
            rc4_key(&m->out, "keyA", m->secret, p->t->hash);
            rc4_key(&m->in, "keyB", m->secret, p->t->hash);
            start = p->tx.len;
            memset(head, 0, sizeof(head));              /* eight zeros, what we can do, no padding */
            head[11] = g_set.crypt == 2 ? 2 : 3;
            ob_add(&p->tx, head, 14);
            ob_add(&p->tx, "\0\104", 2);                /* the 68 bytes of the handshake follow */
            p_handshake(p);
            if (p->tx.bad) return -1;
            rc4(&m->out, p->tx.p + start, p->tx.len - start);
            memset(m->find, 0, 8);
            rc4(&m->in, m->find, 8);                    /* what eight zeros look like */
            p->mst = M_A_FIND;
        }
    }
    if (p->mst == M_A_FIND || p->mst == M_B_FIND)
    {
        DWORD n = p->mst == M_A_FIND ? 8 : 20, most = DH_BYTES + 512;
        while (m->mark <= most && m->mark + n <= p->rxLen && memcmp(p->rx + m->mark, m->find, n)) ++m->mark;
        if (m->mark > most) return -1;
        if (m->mark + n > p->rxLen) return 0;
        if (n == 8) { m->mark += 8; p->rxDone = m->mark; p->mst = M_A_PAD; }
        else
        {
            if (p->rxLen < m->mark + 40) return 0;
            mse_hash("req3", m->secret, DH_BYTES, b);
            for (int i = 0; i < 20; ++i) b[i] ^= p->rx[m->mark + 20 + (DWORD)i];
            for (int i = 0; i < g_tCount && !p->t; ++i)
            {
                mse_hash("req2", g_t[i]->hash, 20, a);
                if ((g_t[i]->state == TS_RUN || g_t[i]->state == TS_META) && !memcmp(a, b, 20)) p->t = g_t[i];
            }
            if (!p->t) return -1;
            rc4_key(&m->in, "keyA", m->secret, p->t->hash);
            rc4_key(&m->out, "keyB", m->secret, p->t->hash);
            m->mark += 40;
            p->rxDone = m->mark;
            p->mst = M_B_HEAD;
        }
    }
    const BYTE* h = p->rx + m->mark;
    if (p->mst == M_A_PAD)
    {
        if (!mse_need(p, m->mark + 6)) return 0;
        DWORD way = be32(h), pad = (DWORD)h[4] << 8 | h[5];
        if (pad > 512 || (way != 2 && (way != 1 || g_set.crypt == 2))) return -1;
        return mse_need(p, m->mark + 6 + pad) ? mse_ready(p, m->mark + 6 + pad, way == 2) : 0;
    }
    if (!mse_need(p, m->mark + 14)) return 0;
    DWORD can = be32(h + 8), pad = (DWORD)h[12] << 8 | h[13], first;
    if (be32(h) || be32(h + 4) || pad > 512 || !(can & (g_set.crypt == 2 ? 2 : 3))) return -1;
    if (!mse_need(p, m->mark + 16 + pad)) return 0;
    first = (DWORD)h[14 + pad] << 8 | h[15 + pad];
    if (first > 16384) return -1;
    if (!mse_need(p, m->mark + 16 + pad + first)) return 0;
    start = p->tx.len;
    memset(head, 0, sizeof(head));
    head[11] = can & 2 ? 2 : 1;
    ob_add(&p->tx, head, 14);
    if (p->tx.bad) return -1;
    rc4(&m->out, p->tx.p + start, 14);
    return mse_ready(p, m->mark + 16 + pad, (can & 2) != 0);
}

/* What we say first when both sides know each other */
static void p_hello(PEER* p)
{
    TORRENT* t = p->t;
    if (p->ext)
    {
        OUTBUF o;
        memset(&o, 0, sizeof(o));
        ob_text(&o, "d1:md11:ut_metadatai2e");
        if (!t->m.isPrivate) ob_text(&o, "6:ut_pexi1e");
        ob_text(&o, "e");
        if (t->have) ob_int(&o, "metadata_size", t->infoLen);
        ob_int(&o, "p", g_set.port);
        ob_int(&o, "reqq", SERVE_MAX - 6);
        ob_text(&o, "1:v13:JGTorrent 1.0e");
        p_ext(p, 0, &o);
        ob_free(&o);
    }
    if (t->have && t->fullCount)
    {
        DWORD n = (t->m.pieces + 7) / 8;
        BYTE* b = (BYTE*)zalloc(n);
        if (!b) return;
        for (DWORD i = 0; i < t->m.pieces; ++i) if (t->have[i] & HV_FULL) b[i / 8] |= (BYTE)(0x80 >> (i & 7));
        p_send(p, 5, b, n);
        free(b);
    }
    if (p->dht && g_set.dht) { WORD port = swap16((WORD)g_set.port); p_send(p, 9, &port, 2); }
}

static void p_look(PEER* p)                             /* does the other side have something for us, does it have all? */
{
    TORRENT* t = p->t;
    int want = 0, all = 1;
    if (!t->have) { p->seed = 0; return; }
    for (DWORD i = 0; i < t->m.pieces; ++i)
    {
        if (!has_bit(p, i)) { all = 0; continue; }
        if ((t->have[i] & (HV_WANT | HV_FULL | HV_PART)) == HV_WANT) { want = 1; if (!all) break; }
    }
    p->seed = all;
    if (want != p->amInt) { p->amInt = (BYTE)want; p_send(p, want ? 2 : 3, 0, 0); }
}

static int bits_room(PEER* p, DWORD n)
{
    if (n <= p->bitsLen) return 1;
    if (n > INFO_MAX / 20 / 8 + 1) return 0;
    BYTE* b = (BYTE*)zalloc(n);
    if (!b) return 0;
    if (p->bits) { memcpy(b, p->bits, p->bitsLen); free(p->bits); }
    p->bits = b; p->bitsLen = n;
    return 1;
}

/* The number of pieces is known only now: count what the clients told us before */
static void t_meta_ready(TORRENT* t)
{
    DWORD n = (t->m.pieces + 7) / 8;
    for (int i = 0; i < g_pCount; ++i)
    {
        PEER* p = g_p[i];
        if (p->t != t) continue;
        if (!bits_room(p, n)) continue;
        p->bitsLen = n;
        if (t->m.pieces & 7) p->bits[n - 1] &= (BYTE)(0xFF00 >> (t->m.pieces & 7));
        for (DWORD k = 0; k < t->m.pieces; ++k) if (has_bit(p, k)) ++t->avail[k];
    }
}

/* ---- metadata of magnet links */
#define META_PART 16384U

static void meta_reset(TORRENT* t)
{
    if (t->mbuf) free(t->mbuf);
    if (t->mst) free(t->mst);
    if (t->mtick) free(t->mtick);
    t->mbuf = 0; t->mst = 0; t->mtick = 0; t->msize = t->mparts = t->mgot = 0;
}

static void meta_ask(PEER* p, DWORD now)
{
    TORRENT* t = p->t;
    if (t->have || !p->extMeta || !p->metaSize || p->mreq >= 0) return;
    if (!t->mbuf)
    {
        t->msize = p->metaSize;
        t->mparts = (t->msize + META_PART - 1) / META_PART;
        t->mbuf = (BYTE*)malloc(t->msize);
        t->mst = (BYTE*)zalloc(t->mparts);
        t->mtick = (DWORD*)zalloc((QWORD)t->mparts * 4);
        t->metaTick = now;
        if (!t->mbuf || !t->mst || !t->mtick) { meta_reset(t); return; }
    }
    if (p->metaSize != t->msize) return;
    for (DWORD i = 0; i < t->mparts; ++i)
    {
        if (t->mst[i] == 2 || (t->mst[i] == 1 && (int)(now - t->mtick[i]) < 15000)) continue;
        OUTBUF o;
        memset(&o, 0, sizeof(o));
        t->mst[i] = 1; t->mtick[i] = now;
        p->mreq = (int)i;
        ob_text(&o, "d8:msg_typei0e"); ob_int(&o, "piece", i); ob_text(&o, "e");
        p_ext(p, p->extMeta, &o);
        ob_free(&o);
        return;
    }
}

static void meta_message(PEER* p, const BYTE* d, DWORD len)
{
    TORRENT* t = p->t;
    const BYTE* end = d + len;
    const BYTE* data = bc_skip(d, end, 0);
    if (!data || *d != 'd') return;
    long long type = bc_int(bc_get(d, end, "msg_type"), -1), part = bc_int(bc_get(d, end, "piece"), -1);
    if (part < 0 || part > INFO_MAX / META_PART) return;
    if (type == 0 && p->extMeta)
    {
        OUTBUF o;
        QWORD off = (QWORD)part * META_PART;
        int ok = t->have && off < t->infoLen && p->tx.len - p->txOff < 262144;
        memset(&o, 0, sizeof(o));
        ob_text(&o, ok ? "d8:msg_typei1e" : "d8:msg_typei2e"); ob_int(&o, "piece", part);
        if (ok) ob_int(&o, "total_size", t->infoLen);
        ob_text(&o, "e");
        if (ok) ob_add(&o, t->info + off, t->infoLen - off < META_PART ? (DWORD)(t->infoLen - off) : META_PART);
        p_ext(p, p->extMeta, &o);
        ob_free(&o);
        return;
    }
    if (p->mreq != (int)part || !t->mbuf || (DWORD)part >= t->mparts) return;
    p->mreq = -1;
    if (type == 2) { if (t->mst[part] == 1) t->mst[part] = 0; p->extMeta = 0; return; }
    DWORD off = (DWORD)part * META_PART, want = t->msize - off < META_PART ? t->msize - off : META_PART;
    if (type != 1 || t->mst[part] == 2) return;
    if ((DWORD)(end - data) != want) { t->mst[part] = 0; p->extMeta = 0; return; }
    memcpy(t->mbuf + off, data, want);
    t->mst[part] = 2;
    t->metaTick = GetTickCount();
    if (++t->mgot < t->mparts) return;

    BYTE h[20];
    const char* err;
    sha1(t->mbuf, t->msize, h);
    if (memcmp(h, t->hash, 20)) { meta_reset(t); p->extMeta = 0; return; }
    if (t_set_info(t, t->mbuf, t->msize, &err)) { t->mbuf = 0; t_meta_ready(t); t->newInfo = t->dirty = 1; t_go(t); }
    else t_error(t, err, ERR_OTHER);
    meta_reset(t);
}

static void ext_message(PEER* p, const BYTE* d, DWORD len)
{
    TORRENT* t = p->t;
    if (!len) return;
    int id = *d++;
    const BYTE *end = d + --len, *m, *s;
    DWORD n;
    if (id == 2) { meta_message(p, d, len); return; }
    if (!bc_skip(d, end, 0) || *d != 'd') return;
    if (id == 1)
    {
        if (!t->m.isPrivate && (s = bc_str(bc_get(d, end, "added"), &n))) cand_list(t, s, n > 600 ? 600 : n);
        return;
    }
    if (id) return;
    long long v = bc_int(bc_get(d, end, "metadata_size"), 0);
    if (v > 0 && v <= INFO_MAX) p->metaSize = (DWORD)v;
    m = bc_get(d, end, "m");
    if (m && *m == 'd')
    {
        v = bc_int(bc_get(m, end, "ut_metadata"), 0); p->extMeta = v > 0 && v < 256 ? (int)v : 0;
        v = bc_int(bc_get(m, end, "ut_pex"), 0);      p->extPex = v > 0 && v < 256 ? (int)v : 0;
    }
    if ((s = bc_str(bc_get(d, end, "v"), &n))) to_text(s, n > 26 ? 26 : n, p->client, sizeof(p->client));
    v = bc_int(bc_get(d, end, "p"), 0);
    if (p->incoming && !p->listenPort && v > 0 && v < 65536)
    {
        p->listenPort = swap16((WORD)v);
        cand_add(t, p->ip, p->listenPort);
        CAND* c = cand_of(p);
        if (c) c->on = 1;
    }
}

/* ---- asking for blocks */
static int piece_new(TORRENT* t, DWORD idx)
{
    if (t->actCount >= 64) return 0;
    PIECE* a = (PIECE*)zalloc(sizeof(PIECE));
    if (!a) return 0;
    a->idx = idx;
    a->len = piece_size(&t->m, idx);
    a->blocks = (a->len + BLOCK - 1) / BLOCK;
    if (g_mem + a->len > MEM_MAX && g_mem) { free(a); return 0; }
    a->buf = (BYTE*)malloc(a->len);
    if (a->buf) g_mem += a->len;
    a->st = (BYTE*)zalloc(a->blocks);
    a->who = (DWORD*)zalloc((QWORD)a->blocks * 4);
    if (!a->buf || !a->st || !a->who) { piece_free(a); return 0; }
    t->act[t->actCount++] = a;
    return 1;
}

static int block_take(PEER* p, PIECE* a, DWORD b)
{
    BYTE d[12];
    REQ* r = &p->out[p->outCount++];
    r->piece = a->idx; r->begin = b * BLOCK;
    r->len = a->len - r->begin < BLOCK ? a->len - r->begin : BLOCK;
    if (a->st[b] < 200) ++a->st[b];
    put32(d, r->piece); put32(d + 4, r->begin); put32(d + 8, r->len);
    p_send(p, 6, d, 12);
    return 1;
}

static int pick(PEER* p)
{
    TORRENT* t = p->t;
    for (int k = 0; k < t->actCount; ++k)
    {
        PIECE* a = t->act[k];
        if (!has_bit(p, a->idx)) continue;
        for (DWORD b = 0; b < a->blocks; ++b) if (!a->st[b]) return block_take(p, a, b);
    }
    /* A new piece: the rarest one, the first few by chance */
    DWORD n = t->m.pieces, from = rnd() % n, best = n;
    int others = 0;
    for (DWORD k = 0, i = from; k < n; ++k, i = i + 1 == n ? 0 : i + 1)
    {
        if ((t->have[i] & (HV_WANT | HV_FULL | HV_PART | HV_BUSY)) != HV_WANT || piece_active(t, i)) continue;
        others = 1;
        if (!has_bit(p, i)) continue;
        if (best == n || t->avail[i] < t->avail[best]) best = i;
        if (t->fullCount < 4 || t->avail[best] <= 1) break;
    }
    if (best < n) return piece_new(t, best) ? block_take(p, t->act[t->actCount - 1], 0) : 0;
    /* Everything is on its way: ask a second client for what is still missing */
    if (others || p->outCount > 3) return 0;
    for (int k = 0; k < t->actCount; ++k)
    {
        PIECE* a = t->act[k];
        if (!has_bit(p, a->idx)) continue;
        for (DWORD b = 0; b < a->blocks; ++b)
        {
            int mine = 0;
            for (int i = 0; i < p->outCount; ++i) mine |= p->out[i].piece == a->idx && p->out[i].begin == b * BLOCK;
            if (a->st[b] < 4 && !mine) return block_take(p, a, b);
        }
    }
    return 0;
}

static void ask_blocks(PEER* p, DWORD now)
{
    TORRENT* t = p->t;
    if (p->peerChoke || !p->amInt || t->state != TS_RUN) return;
    int target = 6 + (int)(p->rd.bps / 5000);           /* about three seconds ahead */
    if (g_set.maxDown && target > 4 + g_set.maxDown / 4) target = 4 + g_set.maxDown / 4;
    if (p->snubbed) target = 1;
    if (target > PIPE_MAX) target = PIPE_MAX;
    if (p->outCount >= target || !due(now, p->nextPick)) return;
    while (p->outCount < target) if (!pick(p)) { p->nextPick = now + 150; break; }
}

static void got_block(PEER* p, const BYTE* d, DWORD len)
{
    TORRENT* t = p->t;
    DWORD idx = be32(d), begin = be32(d + 4), b = begin / BLOCK;
    int at = -1;
    d += 8; len -= 8;
    rate_add(&p->rd, len); rate_add(&t->rd, len); rate_add(&g_rd, len);
    p->down += len;
    p->lastPiece = GetTickCount();
    p->snubbed = 0;
    for (int i = 0; i < p->outCount; ++i) if (p->out[i].piece == idx && p->out[i].begin == begin) at = i;
    if (at < 0 || p->out[at].len != len) return;        /* not asked for, or given back in the meantime */
    p->out[at] = p->out[--p->outCount];
    PIECE* a = piece_active(t, idx);
    if (!a || a->st[b] == 255) return;
    if (a->st[b] > 1)                                   /* others are sending the same */
        for (int i = 0; i < g_pCount; ++i)
        {
            PEER* q = g_p[i];
            for (int k = 0; q != p && q->t == t && k < q->outCount; ++k)
                if (q->out[k].piece == idx && q->out[k].begin == begin)
                {
                    BYTE c[12];
                    put32(c, idx); put32(c + 4, begin); put32(c + 8, len);
                    p_send(q, 8, c, 12);
                    q->out[k] = q->out[--q->outCount];
                    break;
                }
        }
    memcpy(a->buf + begin, d, len);
    a->st[b] = 255;
    a->who[b] = p->ip;
    if (++a->got < a->blocks) return;
    if (!job_add(DJ_WRITE, t, idx, 0, a->len, a->buf, 0)) { piece_drop(t, a); return; }
    g_jobLast->who = a->who; g_jobLast->whoCount = a->blocks;
    a->buf = 0; a->who = 0;                             /* disk_piece takes the size off g_mem */
    t->have[idx] |= HV_BUSY;
    piece_drop(t, a);
}

static void dht_hint(DWORD ip, WORD port);

/* One message. 0: the other side breaks the rules */
static int p_message(PEER* p, int id, const BYTE* d, DWORD len)
{
    TORRENT* t = p->t;
    DWORD pieces = t->m.pieces;
    if (id == 0) { p->peerChoke = 1; requests_release(p); }
    else if (id == 1) { p->peerChoke = 0; p->lastPiece = GetTickCount(); }
    else if (id == 2) p->peerInt = 1;
    else if (id == 3) p->peerInt = 0;
    else if (id == 4)
    {
        if (len != 4) return 0;
        DWORD i = be32(d);
        if (t->have ? i >= pieces : i >= INFO_MAX / 20) return 0;
        if (!bits_room(p, t->have ? (pieces + 7) / 8 : i / 8 + 1)) return 0;
        if (!has_bit(p, i))
        {
            p->bits[i / 8] |= (BYTE)(0x80 >> (i & 7));
            if (t->have)
            {
                ++t->avail[i];
                if (!p->amInt && (t->have[i] & (HV_WANT | HV_FULL | HV_PART)) == HV_WANT) { p->amInt = 1; p_send(p, 2, 0, 0); }
            }
        }
    }
    else if (id == 5)
    {
        if (t->have && len != (pieces + 7) / 8) return 0;
        if (!len || p->gotBits) return len != 0;        /* only at the start */
        if (!bits_room(p, len)) return 0;
        p->gotBits = 1;
        for (DWORD i = 0; t->have && i < pieces; ++i) if (has_bit(p, i) && t->avail[i]) --t->avail[i];
        memcpy(p->bits, d, len);
        if (t->have)
        {
            if (pieces & 7) p->bits[len - 1] &= (BYTE)(0xFF00 >> (pieces & 7));
            for (DWORD i = 0; i < pieces; ++i) if (has_bit(p, i)) ++t->avail[i];
            p_look(p);
        }
    }
    else if (id == 6 || id == 8)
    {
        if (len != 12) return 0;
        REQ r = { be32(d), be32(d + 4), be32(d + 8) };
        if (id == 8)
        {
            for (int i = 0; i < p->inCount; ++i)
                if (p->in[i].piece == r.piece && p->in[i].begin == r.begin)
                { --p->inCount; memmove(&p->in[i], &p->in[i + 1], (QWORD)(p->inCount - i) * sizeof(REQ)); break; }
            return 1;
        }
        if (p->amChoke || !t->have) return 1;
        if (r.piece >= pieces || !r.len || r.len > 131072 || r.begin > piece_size(&t->m, r.piece) || r.len > piece_size(&t->m, r.piece) - r.begin) return 0;
        if ((t->have[r.piece] & HV_FULL) && p->inCount < SERVE_MAX) p->in[p->inCount++] = r;
    }
    else if (id == 7) { if (len < 9) return 0; if (t->have) got_block(p, d, len); }
    else if (id == 9) { if (len == 2 && !t->m.isPrivate) { WORD port; memcpy(&port, d, 2); dht_hint(p->ip, port); } }
    else if (id == 20) ext_message(p, d, len);
    return 1;
}

static int handshake_in(PEER* p)
{
    const BYTE* h = p->rx;
    if (h[0] != 19 || memcmp(h + 1, "BitTorrent protocol", 19)) return 0;
    if (p->t && memcmp(h + 28, p->t->hash, 20)) return 0;
    if (p->incoming)
    {
        TORRENT* t = t_by_hash(h + 28);
        if (!t || (t->state != TS_RUN && t->state != TS_META)) return 0;
        int n = 0;
        for (int i = 0; i < g_pCount; ++i) n += g_p[i]->t == t;
        if (n >= g_set.maxPeers + 10) return 0;
        p->t = t;
        p_handshake(p);
    }
    if (!memcmp(h + 48, g_peerId, 20)) { CAND* c = cand_of(p); if (c) c->tries = 200; return 0; }   /* that is us */
    memcpy(p->pid, h + 48, 20);
    for (int i = 0; i < g_pCount; ++i)                  /* the same client twice, once in each direction */
        if (g_p[i] != p && g_p[i]->t == p->t && g_p[i]->st == P_OPEN && !memcmp(g_p[i]->pid, p->pid, 20)) return 0;
    p->ext = (h[25] & 0x10) != 0;
    p->dht = h[27] & 1;
    if (h[48] == '-') { to_text(h + 49, 6, p->client, sizeof(p->client)); }
    p->st = P_OPEN;
    p->lastPiece = GetTickCount();
    p_hello(p);
    return 1;
}

/* All that is there for one connection. 0: close it. */
static int p_step(PEER* p, DWORD now)
{
    TORRENT* t = p->t;
    if (p->st == P_CONNECT)
    {
        int r = JgSockName(p->fd, 2, 0);
        if (r < 0 || (!r && (int)(now - p->since) > 12000)) return 0;
        if (!r) return 1;
        p->st = P_HAND;
        p->since = p->lastRx = now;
        CAND* c = cand_of(p);
        if (g_set.crypt == 2 || (g_set.crypt == 1 && !(c && c->plain))) { if (!mse_begin(p, M_A_KEY)) return 0; }
        else p_handshake(p);
    }
    if (p->st == P_HAND && (int)(now - p->since) > 15000) return 0;
    if ((int)(now - p->lastRx) > 180000) return 0;

    /* receive */
    for (int round = 0, closed = 0; round < 8 && !closed; ++round)
    {
        DWORD need = p->st == P_OPEN ? (p->rxLen >= 4 ? be32(p->rx) + 4 : 4) : 68;
        if (need > 1024 * 1024 + 64) return 0;
        DWORD cap = need > 65536 ? need : 65536;
        if (p->rxCap < cap)
        {
            BYTE* b = (BYTE*)malloc(cap);
            if (!b) return 0;
            if (p->rxLen) memcpy(b, p->rx, p->rxLen);
            if (p->rx) free(p->rx);
            p->rx = b; p->rxCap = cap;
        }
        DWORD room = p->rxCap - p->rxLen;
        if (g_set.maxDown && p->outCount)
        {
            if (g_downTok <= 0) break;
            if (room > g_downTok) room = (DWORD)g_downTok;
        }
        int n = recv(p->fd, (char*)p->rx + p->rxLen, (int)room, 0);
        if (n < 0) return 0;
        if (!n)
        {
            POLLFD_T f = { (unsigned long long)p->fd, 0x0110, 0 };
            if (WSAPoll(&f, 1, 0) > 0 && (f.revents & 0x0002) && !(f.revents & 0x0100)) return 0;
            break;
        }
        g_downTok -= n;
        if (p->crypt) rc4(&p->mse->in, p->rx + p->rxLen, (DWORD)n);
        p->rxLen += (DWORD)n;
        p->lastRx = now;
        if (p->mst)
        {
            int r = mse_step(p);
            if (r < 0) return 0;
            if (!r) continue;
        }
        DWORD at = 0;
        if (p->st == P_HAND)
        {
            if (p->rxLen < 68) continue;
            if (!handshake_in(p)) return 0;
            t = p->t;
            at = 68;
        }
        while (p->rxLen - at >= 4)
        {
            DWORD len = be32(p->rx + at);
            if (len > 1024 * 1024) return 0;
            if (p->rxLen - at - 4 < len) break;
            if (len && !p_message(p, p->rx[at + 4], p->rx + at + 5, len - 1)) return 0;
            at += 4 + len;
        }
        if (at) { p->rxLen -= at; if (p->rxLen) memmove(p->rx, p->rx + at, p->rxLen); }
    }
    if (p->st == P_OPEN)
    {
        if (p->outCount && (int)(now - p->lastPiece) > 40000) { requests_release(p); p->snubbed = 1; p->lastPiece = now; p->nextPick = now + 5000; }
        if (!t->have) meta_ask(p, now);
        else ask_blocks(p, now);
        while (p->inCount && !p->amChoke && t->state == TS_RUN && p->reading < 8 && p->tx.len - p->txOff < 131072 && (!g_set.maxUp || g_upTok > 0))
        {
            REQ r = p->in[0];
            if (!job_add(DJ_READ, t, r.piece, r.begin, r.len, 0, p->serial)) break;
            ++p->reading;
            g_upTok -= r.len;
            --p->inCount;
            memmove(p->in, p->in + 1, (QWORD)p->inCount * sizeof(REQ));
        }
        if ((int)(now - p->lastTx) > 100000 && p->txOff == p->tx.len) { BYTE z[4] = { 0, 0, 0, 0 }; ob_add(&p->tx, z, 4); }
    }

    /* send */
    if (p->tx.bad) return 0;
    if (p->crypt && p->txDone < p->tx.len) { rc4(&p->mse->out, p->tx.p + p->txDone, p->tx.len - p->txDone); p->txDone = p->tx.len; }
    while (p->txOff < p->tx.len)
    {
        int n = JgSockSend(p->fd, (const char*)p->tx.p + p->txOff, (int)(p->tx.len - p->txOff));
        if (n < 0) return 0;
        if (!n) break;
        p->txOff += (DWORD)n;
        p->lastTx = now;
    }
    if (p->txOff == p->tx.len) p->txOff = p->tx.len = p->txDone = 0;
    else if (p->txOff > 262144) { memmove(p->tx.p, p->tx.p + p->txOff, p->tx.len - p->txOff); p->tx.len -= p->txOff; p->txDone = p->tx.len; p->txOff = 0; }
    return (int)(now - p->lastTx) < 180000 || p->txOff == p->tx.len;
}

/* Who may load from us: the clients that give us most (or take most when we have everything), and one by chance */
static void choose_uploads(TORRENT* t, DWORD now)
{
    BYTE on[P_MAX];
    memset(on, 0, sizeof(on));
    for (int s = 0; s < g_set.slots; ++s)
    {
        int best = -1, seen = 0;
        for (int i = 0; i < g_pCount; ++i)
        {
            PEER* p = g_p[i];
            if (p->t != t || p->st != P_OPEN || !p->peerInt || on[i]) continue;
            if (s + 1 == g_set.slots) { if (rnd() % (DWORD)++seen == 0) best = i; continue; }
            DWORD a = t->left ? p->rd.bps : p->ru.bps, b = best < 0 ? 0 : t->left ? g_p[best]->rd.bps : g_p[best]->ru.bps;
            if (best < 0 || a > b) best = i;
        }
        if (best < 0) break;
        on[best] = 1;
    }
    for (int i = 0; i < g_pCount; ++i)
    {
        PEER* p = g_p[i];
        if (p->t != t || p->st != P_OPEN || on[i] == !p->amChoke) continue;
        p->amChoke = !on[i];
        if (p->amChoke) p->inCount = 0;
        p_send(p, on[i] ? 1 : 0, 0, 0);
    }
    t->chokeTick = now;
}

static void send_pex(PEER* p, DWORD now)
{
    BYTE list[300], flags[50];
    DWORD n = 0;
    for (int i = 0; i < g_pCount && n < 50; ++i)
    {
        PEER* q = g_p[i];
        if (q == p || q->t != p->t || q->st != P_OPEN || !q->listenPort || (int)(q->since - p->lastPex) < 0) continue;
        memcpy(list + n * 6, &q->ip, 4); memcpy(list + n * 6 + 4, &q->listenPort, 2);
        flags[n++] = q->seed ? 2 : 0;
    }
    p->lastPex = now;
    if (!n) return;
    OUTBUF o;
    memset(&o, 0, sizeof(o));
    ob_text(&o, "d"); ob_key(&o, "added"); ob_str(&o, list, n * 6);
    ob_key(&o, "added.f"); ob_str(&o, flags, n); ob_text(&o, "e");
    p_ext(p, p->extPex, &o);
    ob_free(&o);
}

static void every_second(DWORD now, DWORD ms)
{
    rate_second(&g_rd, ms); rate_second(&g_ru, ms);
    g_histDown[g_histPos] = g_rd.bps; g_histUp[g_histPos] = g_ru.bps;
    g_histPos = (g_histPos + 1) % HISTORY;
    for (int k = 0; k < g_tCount; ++k)
    {
        TORRENT* t = g_t[k];
        int busy = 0, waiting = 0;
        rate_second(&t->rd, ms); rate_second(&t->ru, ms);
        t->peers = t->seeds = 0;
        if (t->mbuf && (int)(now - t->metaTick) > 45000) meta_reset(t);    /* perhaps the first one told us a wrong size */
        for (int i = g_pCount - 1; i >= 0; --i)
        {
            PEER* p = g_p[i];
            if (p->t != t) continue;
            if (t->state != TS_RUN && t->state != TS_META) { p_close(i, 5); continue; }
            rate_second(&p->rd, ms); rate_second(&p->ru, ms);
            if (p->st != P_OPEN) continue;
            if (is_banned(p->ip)) { p_close(i, 100000); continue; }
            if (t->have) p_look(p);
            if (p->amInt || p->peerInt || !t->have) p->idleSince = now;
            /* Nothing to give each other: make room for others */
            if ((p->seed && t->have && !t->left && (int)(now - p->since) > 10000) || (int)(now - p->idleSince) > 180000) { p_close(i, 1800); continue; }
            ++t->peers; t->seeds += p->seed;
            busy += !p->amChoke; waiting += p->amChoke && p->peerInt;
            if (p->extPex && t->have && !t->m.isPrivate && (int)(now - p->lastPex) > 60000) send_pex(p, now);
            if (p->mreq >= 0 && t->mtick && (DWORD)p->mreq < t->mparts && (int)(now - t->mtick[p->mreq]) > 15000) p->mreq = -1;
        }
        if (t->state == TS_RUN && ((int)(now - t->chokeTick) >= 10000 || (waiting && busy < g_set.slots))) choose_uploads(t, now);
        if (t->state == TS_RUN && !t->left && g_set.ratio && !t->seedOn && t->up * 100 >= t->wantSize * (QWORD)g_set.ratio) t_stop(t);
    }
}

typedef struct { int tid; DWORD ip; WORD port; } TARGET;

/* Addresses to call next */
static int choose_targets(TARGET* out, int max, DWORD now)
{
    int n = 0, half = 0;
    static int turn;
    for (int i = 0; i < g_pCount; ++i) half += g_p[i]->st == P_CONNECT;
    for (int k = 0; k < g_tCount && n < max; ++k)
    {
        TORRENT* t = g_t[(k + turn) % g_tCount];
        int mine = 0;
        if (t->state != TS_META && t->state != TS_RUN) continue;
        for (int i = 0; i < g_pCount; ++i) mine += g_p[i]->t == t;
        for (int i = 0; i < t->candCount && n < max; ++i)
        {
            CAND* c = &t->cand[i];
            if (mine >= g_set.maxPeers || half >= 24 || g_pCount + n >= P_MAX - 20) break;
            if (c->on || c->tries >= 8 || !due(now, c->next)) continue;
            c->on = 1;
            out[n].tid = t->id; out[n].ip = c->ip; out[n++].port = c->port;
            ++mine; ++half;
        }
    }
    ++turn;
    return n;
}

static int sock_open(int type)
{
    DWORD on = 1;
    int fd = socket(AF_INET, type, 0);
    if (fd > 0) ioctlsocket(fd, (int)FIONBIO, &on);
    return fd > 0 ? fd : -1;
}

static void address_in(SOCKADDR_IN* a, DWORD ip, WORD port) { memset(a, 0, sizeof(*a)); a->family = AF_INET; a->ip = ip; a->port = port; }

/* 1 when the port is ours now */
static int listen_on(int port)
{
    SOCKADDR_IN a;
    int fd = sock_open(SOCK_STREAM);
    if (fd < 0) return 0;
    address_in(&a, 0, swap16((WORD)port));
    if (bind(fd, &a, sizeof(a)) || listen(fd, 16)) { closesocket(fd); return 0; }
    lock();
    if (g_listen >= 0) closesocket(g_listen);
    g_listen = fd;
    unlock();
    return 1;
}

static DWORD net_main(void* arg)
{
    (void)arg;
    DWORD second = GetTickCount(), last = second;
    while (!g_quit)
    {
        TARGET go[4];
        DWORD now = GetTickCount();
        int calls;
        lock();
        if (now != last)
        {
            DWORD ms = (int)(now - last) > 1000 ? 1000 : now - last;
            last = now;
            if (!g_set.maxDown) g_downTok = 0;
            if (!g_set.maxUp) g_upTok = 0;
            g_downTok += (long long)ms * g_set.maxDown * 1024 / 1000; if (g_downTok > g_set.maxDown * 256LL + 32768) g_downTok = g_set.maxDown * 256LL + 32768;
            g_upTok += (long long)ms * g_set.maxUp * 1024 / 1000;     if (g_upTok > g_set.maxUp * 256LL + 32768) g_upTok = g_set.maxUp * 256LL + 32768;
        }
        for (int i = 0; i < 4 && g_listen >= 0; ++i)
        {
            SOCKADDR_IN a;
            int len = sizeof(a), fd = accept(g_listen, &a, &len);
            DWORD on = 1;
            if (fd <= 0) break;
            ioctlsocket(fd, (int)FIONBIO, &on);
            PEER* p = is_banned(a.ip) ? 0 : p_new(fd, a.ip, a.port, 0);
            if (!p) { closesocket(fd); break; }
            p->incoming = 1;
            p->st = P_HAND;
            p->mst = M_ASK;
        }
        static int start;                               /* everyone gets a turn at the limited speed */
        for (int n = g_pCount, k = 0; k < n && g_pCount; ++k)
        {
            int i = (start + k) % n;
            if (i < g_pCount && !p_step(g_p[i], now)) p_close(i, 0);
        }
        ++start;
        if ((int)(now - second) >= 1000) { every_second(now, now - second); second = now; }
        calls = choose_targets(go, 4, now);
        unlock();
        for (int i = 0; i < calls; ++i)                 /* outside the lock: the system may look for a neighbour first */
        {
            SOCKADDR_IN a;
            int fd = sock_open(SOCK_STREAM), ok;
            address_in(&a, go[i].ip, go[i].port);
            ok = fd >= 0 && connect(fd, &a, sizeof(a)) == 0;
            lock();
            TORRENT* t = t_find(go[i].tid);
            PEER* p = ok && t && t->state != TS_GONE ? p_new(fd, go[i].ip, go[i].port, t) : 0;
            if (p) p->listenPort = go[i].port;
            else
            {
                if (fd >= 0) closesocket(fd);
                for (int c = 0; t && c < t->candCount; ++c)
                    if (t->cand[c].ip == go[i].ip && t->cand[c].port == go[i].port) { t->cand[c].on = 0; ++t->cand[c].tries; t->cand[c].next = now + 60000; }
            }
            unlock();
        }
        Sleep(1);
    }
    lock();
    while (g_pCount) p_close(g_pCount - 1, 0);
    unlock();
    return 0;
}

/* ------------------------------------------------------------ start and end */
static TORRENT* load_state(const char* hex)
{
    BYTE hash[20], *file, *st;
    DWORD len, slen, n, infoLen = 0;
    char path[PATH_CAP], dir[80];
    const BYTE *s, *end, *info = 0;
    const char* err = "";
    URLS* u = (URLS*)zalloc(sizeof(URLS));
    if (!u || !hash_text(hex, 40, hash) || t_by_hash(hash)) { if (u) free(u); return 0; }
    state_path(hash, "torrent", path);
    if ((file = file_load(path, INFO_MAX + 65536, &len))) info = torrent_open(file, len, &infoLen, u);
    state_path(hash, "state", path);
    st = file_load(path, INFO_MAX, &slen);
    if (st && (*st != 'd' || !bc_skip(st, st + slen, 0))) { free(st); st = 0; }
    end = st + slen;
    if (!st && !info) { if (file) free(file); free(u); return 0; }
    str_copy(dir, g_set.dir, sizeof(dir));
    if (st && (s = bc_str(bc_get(st, end, "dir"), &n)) && n > 1 && n < sizeof(dir)) { memcpy(dir, s, n); dir[n] = 0; }
    TORRENT* t = t_new(hash, dir);
    if (!t) { if (st) free(st); if (file) free(file); free(u); return 0; }
    if (info)
    {
        BYTE h[20], *copy = (BYTE*)malloc(infoLen);
        if (copy) memcpy(copy, info, infoLen);
        sha1(info, infoLen, h);
        if (copy && (memcmp(h, hash, 20) || !t_set_info(t, copy, infoLen, &err))) free(copy);
    }
    t->recheck = !st;
    if (st)
    {
        t->order = (QWORD)bc_int(bc_get(st, end, "added"), (long long)t->order);
        t->down = (QWORD)bc_int(bc_get(st, end, "down"), 0);
        t->up = (QWORD)bc_int(bc_get(st, end, "up"), 0);
        t->run = bc_int(bc_get(st, end, "run"), 1) != 0;
        if (!t->have && (s = bc_str(bc_get(st, end, "name"), &n)) && n < NAME_CAP) { memcpy(t->name, s, n); t->name[n] = 0; }
        for (const BYTE* k = bc_first(bc_get(st, end, "trackers"), 'l'); k; k = bc_next(k, end)) if ((s = bc_str(k, &n))) urls_add(u, s, n);
        if (t->have)
        {
            if ((s = bc_str(bc_get(st, end, "files"), &n)) && n == (DWORD)t->m.fileCount)
                for (DWORD i = 0; i < n; ++i) { t->m.files[i].want = (s[i] - '0') & 1; t->m.files[i].ours = ((s[i] - '0') >> 1) & 1; }
            if ((s = bc_str(bc_get(st, end, "have"), &n)) && n == t->m.pieces)
                for (DWORD i = 0; i < n; ++i) t->have[i] |= (BYTE)((s[i] - '0') & (HV_FULL | HV_PART));
            else t->recheck = 1;
            t_want(t);
        }
        t->dirty = 0;
    }
    for (int i = 0; i < u->count; ++i) tracker_add(t, u->url[i]);
    if (st) free(st);
    if (file) free(file);
    free(u);
    t->dhtNext = GetTickCount();
    if (t->recheck && t->have) { t->recheck = 0; t_recheck(t); }
    else t_go(t);
    return t;
}

static void engine_load(void)
{
    char spec[PATH_CAP], (*names)[44] = (char(*)[44])zalloc(T_MAX * 2 * 44);
    FINDDATA fd;
    int n = 0;
    if (!names) return;
    snprintf(spec, sizeof(spec), "%sdata/*", g_dataDir);
    HANDLE h = FindFirstFileA(spec, &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            int len = (int)strlen(fd.name);
            if (n < T_MAX * 2 && (ends_with(fd.name, ".state") || ends_with(fd.name, ".torrent")) && len > 40 && fd.name[40] == '.') { memcpy(names[n], fd.name, 40); ++n; }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    lock();
    for (int i = 0; i < n; ++i) load_state(names[i]);
    for (int i = 1; i < g_tCount; ++i)                  /* in the order they were added */
        for (int k = i; k > 0 && g_t[k - 1]->order > g_t[k]->order; --k) { TORRENT* x = g_t[k]; g_t[k] = g_t[k - 1]; g_t[k - 1] = x; }
    unlock();
    free(names);
}

/* New torrent from the bytes of a .torrent file. want: one byte per file, or 0 for all. Returns its id or 0. */
static int engine_add_file(const BYTE* file, DWORD len, const char* dir, const BYTE* want, const char** err)
{
    DWORD infoLen;
    BYTE hash[20], *copy = 0;
    int id = 0;
    URLS* u = (URLS*)zalloc(sizeof(URLS));
    const BYTE* info = u ? torrent_open(file, len, &infoLen, u) : 0;
    *err = "토렌트 파일이 아니거나 깨졌습니다.";
    if (info && infoLen <= INFO_MAX && (copy = (BYTE*)malloc(infoLen)))
    {
        memcpy(copy, info, infoLen);
        sha1(copy, infoLen, hash);
        lock();
        TORRENT* t = t_by_hash(hash);
        if (t && (t->have || !t->run))
        {
            *err = "이미 목록에 있는 토렌트입니다. 트래커만 더했습니다.";
            for (int i = 0; i < u->count; ++i) tracker_add(t, u->url[i]);
        }
        else if (!t && !(t = t_new(hash, dir))) *err = "토렌트는 64개까지 넣을 수 있습니다.";
        else if (!t_set_info(t, copy, infoLen, err)) { t_error(t, *err, ERR_OTHER); t_remove(t, 0); }
        else
        {
            copy = 0;
            str_copy(t->dir, dir, sizeof(t->dir));
            for (int i = 0; want && i < t->m.fileCount; ++i) t->m.files[i].want = want[i];
            t_want(t);
            meta_reset(t);
            t_meta_ready(t);
            for (int i = 0; i < u->count; ++i) tracker_add(t, u->url[i]);
            t->newInfo = t->dirty = 1;
            t->dhtNext = GetTickCount();
            t_go(t);
            id = t->id;
            *err = "";
        }
        unlock();
    }
    if (copy) free(copy);
    if (u) free(u);
    return id;
}

static int engine_add_magnet(const char* text, const char* dir, const char** err)
{
    int id = 0;
    MAGNET* m = (MAGNET*)zalloc(sizeof(MAGNET));
    *err = "마그넷 주소가 아닙니다. magnet:?xt=urn:btih: 로 시작해야 합니다.";
    if (m && magnet_parse(text, m))
    {
        lock();
        TORRENT* t = t_by_hash(m->hash);
        if (t) *err = "이미 목록에 있는 토렌트입니다. 트래커만 더했습니다.";
        else if (!(t = t_new(m->hash, dir))) *err = "토렌트는 64개까지 넣을 수 있습니다.";
        else
        {
            char hex[41];
            hex_text(m->hash, hex);
            str_copy(t->name, m->name[0] ? m->name : hex, NAME_CAP);
            t->dhtNext = GetTickCount();
            t_go(t);
            id = t->id;
            *err = "";
        }
        for (int i = 0; t && i < m->urls.count; ++i) tracker_add(t, m->urls.url[i]);
        unlock();
    }
    if (m) free(m);
    return id;
}
#endif
