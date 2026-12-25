/*
 * torrent_core.h - the parts of jgtorrent that only work on memory: SHA-1, bencoding, .torrent contents, magnet links
 * and safe file names. Everything here comes from strangers, so every length is checked.
 * File names are UTF-8, as in the file systems of this system.
 */
#ifndef TORRENT_CORE_H
#define TORRENT_CORE_H

/* ------------------------------------------------------------------ SHA-1 */
typedef struct { DWORD h[5]; QWORD total; BYTE tail[64]; } SHA1;

static inline DWORD sha_rol(DWORD v, int n) { return (v << n) | (v >> (32 - n)); }

static void sha1_block(DWORD* h, const BYTE* p)
{
    DWORD w[16], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; ++i)
    {
        DWORD f, k, x;
        if (i < 16) x = w[i] = (DWORD)p[i * 4] << 24 | (DWORD)p[i * 4 + 1] << 16 | (DWORD)p[i * 4 + 2] << 8 | p[i * 4 + 3];
        else x = w[i & 15] = sha_rol(w[(i + 13) & 15] ^ w[(i + 8) & 15] ^ w[(i + 2) & 15] ^ w[i & 15], 1);
        if (i < 20)      { f = (b & c) | (~b & d);          k = 0x5A827999U; }
        else if (i < 40) { f = b ^ c ^ d;                   k = 0x6ED9EBA1U; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCU; }
        else             { f = b ^ c ^ d;                   k = 0xCA62C1D6U; }
        x += sha_rol(a, 5) + f + e + k;
        e = d; d = c; c = sha_rol(b, 30); b = a; a = x;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}

static void sha1_init(SHA1* s)
{
    s->h[0] = 0x67452301U; s->h[1] = 0xEFCDAB89U; s->h[2] = 0x98BADCFEU; s->h[3] = 0x10325476U; s->h[4] = 0xC3D2E1F0U;
    s->total = 0;
}

static void sha1_add(SHA1* s, const void* data, QWORD len)
{
    const BYTE* p = (const BYTE*)data;
    DWORD have = (DWORD)(s->total & 63);
    s->total += len;
    if (have)
    {
        DWORD n = 64 - have;
        if (n > len) n = (DWORD)len;
        memcpy(s->tail + have, p, n);
        p += n; len -= n;
        if (have + n < 64) return;
        sha1_block(s->h, s->tail);
    }
    for (; len >= 64; p += 64, len -= 64) sha1_block(s->h, p);
    if (len) memcpy(s->tail, p, len);
}

static void sha1_end(SHA1* s, BYTE out[20])
{
    QWORD bits = s->total * 8;
    BYTE pad[72];
    int n = 64 - (int)((s->total + 8) & 63);
    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    for (int i = 0; i < 8; ++i) pad[n + i] = (BYTE)(bits >> (56 - i * 8));
    sha1_add(s, pad, (QWORD)n + 8);
    for (int i = 0; i < 20; ++i) out[i] = (BYTE)(s->h[i / 4] >> (24 - (i & 3) * 8));
}

static void sha1(const void* data, QWORD len, BYTE out[20])
{
    SHA1 s;
    sha1_init(&s); sha1_add(&s, data, len); sha1_end(&s, out);
}

/* -------------------------------------------------------------- bencoding
 * A value is a pointer into the received bytes. bc_skip checks it completely; the others only read what was checked. */
static const BYTE* bc_skip(const BYTE* p, const BYTE* end, int depth)
{
    if (p >= end || depth > 40) return 0;
    if (*p == 'i')
    {
        int digits = 0;
        if (++p < end && *p == '-') ++p;
        while (p < end && *p >= '0' && *p <= '9' && digits < 18) { ++p; ++digits; }
        return digits && p < end && *p == 'e' ? p + 1 : 0;
    }
    if (*p == 'l' || *p == 'd')
    {
        int dict = *p++ == 'd';
        while (p < end && *p != 'e')
        {
            if (dict && (*p < '0' || *p > '9')) return 0;
            if (!(p = bc_skip(p, end, depth + 1))) return 0;
            if (dict && !(p = bc_skip(p, end, depth + 1))) return 0;
        }
        return p < end ? p + 1 : 0;
    }
    QWORD n = 0;
    int digits = 0;
    while (p < end && *p >= '0' && *p <= '9' && digits < 10) { n = n * 10 + (QWORD)(*p++ - '0'); ++digits; }
    if (!digits || p >= end || *p != ':') return 0;
    ++p;
    return n <= (QWORD)(end - p) ? p + n : 0;
}

/* String value: its bytes and length */
static const BYTE* bc_str(const BYTE* p, DWORD* len)
{
    DWORD n = 0;
    *len = 0;
    if (!p || *p < '0' || *p > '9') return 0;
    while (*p != ':') n = n * 10 + (DWORD)(*p++ - '0');
    *len = n;
    return p + 1;
}

static long long bc_int(const BYTE* p, long long none)
{
    long long v = 0;
    int neg = 0;
    if (!p || *p != 'i') return none;
    if (*++p == '-') { neg = 1; ++p; }
    while (*p != 'e') v = v * 10 + (*p++ - '0');
    return neg ? -v : v;
}

/* Next element of a list or dictionary (key, value, key, ...). Start with the container, end is what bc_skip was given. */
static const BYTE* bc_first(const BYTE* p, int kind) { return p && *p == kind && p[1] != 'e' ? p + 1 : 0; }
static const BYTE* bc_next(const BYTE* p, const BYTE* end) { p = bc_skip(p, end, 0); return p && p < end && *p != 'e' ? p : 0; }

static const BYTE* bc_get(const BYTE* dict, const BYTE* end, const char* key)
{
    DWORD want = (DWORD)strlen(key), n;
    for (const BYTE* k = bc_first(dict, 'd'); k; )
    {
        const BYTE *s = bc_str(k, &n), *v = bc_skip(k, end, 0);
        if (!s || !v) return 0;
        if (n == want && !memcmp(s, key, n)) return v;
        k = bc_next(v, end);
    }
    return 0;
}

/* ------------------------------------------------------ growing output buffer */
typedef struct { BYTE* p; DWORD len, cap; int bad; } OUTBUF;

static void ob_add(OUTBUF* o, const void* data, DWORD n)
{
    if (o->bad) return;
    if (o->cap - o->len < n)
    {
        QWORD cap = (QWORD)o->cap * 2 + n + 256;
        BYTE* q = cap > 0x7FFFFFFF ? 0 : (BYTE*)malloc(cap);
        if (!q) { o->bad = 1; return; }
        if (o->len) memcpy(q, o->p, o->len);
        if (o->p) free(o->p);
        o->p = q; o->cap = (DWORD)cap;
    }
    if (n) memcpy(o->p + o->len, data, n);
    o->len += n;
}
static void ob_text(OUTBUF* o, const char* s) { ob_add(o, s, (DWORD)strlen(s)); }
static void ob_num(OUTBUF* o, long long v) { char t[32]; snprintf(t, sizeof(t), "%lld", v); ob_text(o, t); }
static void ob_str(OUTBUF* o, const void* s, DWORD n) { ob_num(o, n); ob_text(o, ":"); ob_add(o, s, n); }
static void ob_key(OUTBUF* o, const char* k) { ob_str(o, k, (DWORD)strlen(k)); }
static void ob_int(OUTBUF* o, const char* k, long long v) { ob_key(o, k); ob_text(o, "i"); ob_num(o, v); ob_text(o, "e"); }
static void ob_free(OUTBUF* o) { if (o->p) free(o->p); memset(o, 0, sizeof(*o)); }

/* ------------------------------------------------------------- file names */
#define NAME_CAP   124      /* one part of a path; the file systems here end at 127 bytes */
#define REL_CAP    172      /* path below the download folder */
#define TOP_CAP     73      /* the folder of a torrent with several files, so that their names keep some room */

static int is_utf8(const BYTE* s, DWORD n)
{
    for (DWORD i = 0; i < n; )
    {
        int more = s[i] < 0x80 ? 0 : (s[i] & 0xE0) == 0xC0 ? 1 : (s[i] & 0xF0) == 0xE0 ? 2 : (s[i] & 0xF8) == 0xF0 ? 3 : -1;
        if (more < 0 || i + (DWORD)more >= n + (more == 0)) return 0;
        for (int k = 1; k <= more; ++k) if ((s[i + k] & 0xC0) != 0x80) return 0;
        i += (DWORD)more + 1;
    }
    return 1;
}

/* Any bytes to UTF-8 that a file name can hold: no control characters, nothing beyond 16 bits. Old Korean torrents are EUC-KR. */
static void to_text(const BYTE* s, DWORD n, char* out, int cap)
{
    int o = 0;
    int utf = is_utf8(s, n);
    for (DWORD i = 0; i < n && o < cap - 3; )
    {
        DWORD c = s[i], used = 1;
        if (c >= 0x80 && utf)
        {
            used = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : 4;
            c = used == 2 ? (c & 31) << 6 | (s[i + 1] & 63U) : used == 3 ? (c & 15) << 12 | (s[i + 1] & 63U) << 6 | (s[i + 2] & 63U) : 0;
            if (c < (used == 2 ? 0xA0U : 0x800U) || (c >= 0xD800 && c < 0xE000) || c >= 0xFFFE) c = '_';
        }
        else if (c >= 0x80)
        {
            c = '_';
            if (i + 1 < n && s[i] >= 0xA1 && s[i] <= 0xFE && s[i + 1] >= 0xA1 && s[i + 1] <= 0xFE)
            {
                c = jg_euckr_to_ucs((unsigned short)(s[i] << 8 | s[i + 1]));
                if (c < 0xA0) c = '_';
                used = 2;
            }
        }
        else if (c < 32 || c == 127) c = '_';
        if (c < 0x80) out[o++] = (char)c;
        else if (c < 0x800) { out[o++] = (char)(0xC0 | c >> 6); out[o++] = (char)(0x80 | (c & 63)); }
        else { out[o++] = (char)(0xE0 | c >> 12); out[o++] = (char)(0x80 | (c >> 6 & 63)); out[o++] = (char)(0x80 | (c & 63)); }
        i += used;
    }
    out[o] = 0;
}

/* The most bytes, up to max, that do not end inside a character */
static int whole_chars(const char* s, int max)
{
    int n = 0;
    while (n < max && s[n]) ++n;
    if (s[n]) while (n > 0 && ((BYTE)s[n] & 0xC0) == 0x80) --n;
    return n < 0 ? 0 : n;
}

static int same_text(const char* a, const char* b)
{
    while (*a && low(*a) == low(*b)) { ++a; ++b; }
    return low(*a) == low(*b);
}

/* One part of a path that is a plain name on every file system */
static void safe_name(const BYTE* s, DWORD n, char* out, int cap)
{
    static const char* const dev[] = { "con", "prn", "aux", "nul", "com", "lpt" };
    char t[1200], stem[8];
    int len, i;
    if (n > 1000) n = 1000;
    to_text(s, n, t + 1, sizeof(t) - 1);
    t[0] = '_';
    char* a = t + 1;
    for (i = 0; a[i]; ++i)
    {
        BYTE c = (BYTE)a[i];
        if (c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' || c == '|' || c == '?' || c == '*') a[i] = '_';
    }
    while (*a == ' ') ++a;
    len = (int)strlen(a);
    if (len >= cap)                                     /* cut in the middle of the name, keep the ending */
    {
        int dot = len;
        while (dot > 0 && len - dot < 12 && a[dot - 1] != '.') --dot;
        const char* ext = dot > 0 && a[dot - 1] == '.' && len - dot < 12 ? a + dot - 1 : "";
        char keep[16];
        str_copy(keep, ext, sizeof(keep));
        len = whole_chars(a, cap - 1 - (int)strlen(keep));
        memmove(a + len, keep, strlen(keep) + 1);
        len += (int)strlen(keep);
    }
    while (len > 0 && (a[len - 1] == ' ' || a[len - 1] == '.')) a[--len] = 0;
    if (!len) { a = t; a[0] = '_'; a[1] = 0; }
    for (i = 0; i < 7 && a[i] && a[i] != '.'; ++i) stem[i] = a[i];
    stem[i] = 0;
    for (int k = 0; k < 6; ++k)
    {
        char c4 = stem[0] ? stem[3] : 0;
        if ((k < 4 && i == 3) || (k > 3 && i == 4 && c4 >= '0' && c4 <= '9'))
        {
            char h[4] = { stem[0], stem[1], stem[2], 0 };
            if (same_text(h, dev[k])) { if (a > t) *--a = '_'; break; }
        }
    }
    str_copy(out, a, cap);
}

/* --------------------------------------------------------------- .torrent */
#define PIECE_MAX   (64U * 1024 * 1024)
#define FILES_MAX   40000
#define INFO_MAX    (24U * 1024 * 1024)

typedef struct {
    char  path[REL_CAP];        /* below the download folder, with / */
    QWORD size, offset;
    BYTE  pad;                  /* filler between files: always zeros, never stored */
    BYTE  want;                 /* the user wants this file */
    BYTE  ours;                 /* this program made or checked the file on the disk */
    BYTE  found;                /* it was there before (needs a check) */
    HANDLE h;                   /* used by the disk thread only */
    BYTE  writable, over;       /* over: the user agreed that the old file is replaced */
    DWORD used;
} TFILE;

typedef struct {
    char   name[NAME_CAP];
    QWORD  size;
    DWORD  pieceLen, pieces;
    const BYTE* hashes;         /* 20 bytes each, inside the info bytes */
    TFILE* files;
    int    fileCount, isPrivate;
} META;

static DWORD name_hash(const char* s) { DWORD h = 2166136261U; while (*s) h = (h ^ (BYTE)low(*s++)) * 16777619U; return h; }

/* Two names that differ only in letters we cannot show or in case must not become one file */
static int unique_paths(META* m)
{
    DWORD size = 64;
    while (size < (DWORD)m->fileCount * 2) size *= 2;
    int* tab = (int*)malloc((QWORD)size * sizeof(int));
    if (!tab) return 0;
    memset(tab, 0, (QWORD)size * sizeof(int));
    for (int i = 0; i < m->fileCount; ++i)
    {
        TFILE* f = &m->files[i];
        if (f->pad) continue;
        for (int attempt = 0; ; ++attempt)
        {
            DWORD at = name_hash(f->path) & (size - 1);
            while (tab[at] && !same_text(m->files[tab[at] - 1].path, f->path)) at = (at + 1) & (size - 1);
            if (!tab[at]) { tab[at] = i + 1; break; }
            if (attempt > 50) { free(tab); return 0; }
            char old[REL_CAP], num[16];
            str_copy(old, f->path, sizeof(old));
            snprintf(num, sizeof(num), "%d_", i + attempt * FILES_MAX);
            const char* b = base_name(old);
            int dir = (int)(b - old), room = REL_CAP - 1 - dir - (int)strlen(num);
            if (room > NAME_CAP - 1 - (int)strlen(num)) room = NAME_CAP - 1 - (int)strlen(num);
            if (room < 1) { free(tab); return 0; }
            snprintf(f->path + dir, (QWORD)(REL_CAP - dir), "%s%.*s", num, whole_chars(b, room), b);
        }
    }
    free(tab);
    return 1;
}

static void meta_free(META* m) { if (m->files) free(m->files); memset(m, 0, sizeof(*m)); }

/* info: the bytes of the info dictionary; they have to stay as long as the result is used */
static int meta_parse(const BYTE* info, DWORD len, META* m, const char** err)
{
    const BYTE *end = info + len, *v, *files;
    char top[TOP_CAP];
    DWORD n;
    memset(m, 0, sizeof(*m));
    *err = "토렌트 내용이 깨졌습니다.";
    if (!len || *info != 'd' || bc_skip(info, end, 0) != end) return 0;
    long long pl = bc_int(bc_get(info, end, "piece length"), 0);
    m->hashes = bc_str(bc_get(info, end, "pieces"), &n);
    if (!m->hashes)
    {
        if (bc_int(bc_get(info, end, "meta version"), 1) == 2) *err = "BitTorrent v2 전용 토렌트는 지원하지 않습니다.";
        return 0;
    }
    if (pl < 1024 || pl > PIECE_MAX) { *err = "조각 크기가 지원 범위를 벗어났습니다."; return 0; }
    if (!n || n % 20) return 0;
    m->pieceLen = (DWORD)pl;
    m->pieces = n / 20;
    m->isPrivate = bc_int(bc_get(info, end, "private"), 0) == 1;

    if (!(v = bc_str(bc_get(info, end, "name.utf-8"), &n))) v = bc_str(bc_get(info, end, "name"), &n);
    safe_name(v ? v : (const BYTE*)"torrent", v ? n : 7, m->name, NAME_CAP);

    safe_name((const BYTE*)m->name, (DWORD)strlen(m->name), top, TOP_CAP);

    files = bc_get(info, end, "files");
    int count = 0;
    if (files) { for (v = bc_first(files, 'l'); v; v = bc_next(v, end)) ++count; }
    else count = 1;
    if (!count || count > FILES_MAX) { *err = "파일 수가 지원 범위를 벗어났습니다."; return 0; }
    m->files = (TFILE*)malloc((QWORD)count * sizeof(TFILE));
    if (!m->files) { *err = "메모리가 부족합니다."; return 0; }
    memset(m->files, 0, (QWORD)count * sizeof(TFILE));
    m->fileCount = count;

    const BYTE* e = files ? bc_first(files, 'l') : info;
    for (int i = 0; i < count; ++i, e = files ? bc_next(e, end) : e)
    {
        TFILE* f = &m->files[i];
        long long size = bc_int(bc_get(e, end, "length"), -1);
        if (size < 0 || size > (1LL << 46)) { meta_free(m); return 0; }
        f->size = (QWORD)size;
        f->offset = m->size;
        m->size += f->size;
        f->want = 1;
        const BYTE* attr = bc_str(bc_get(e, end, "attr"), &n);
        if (files) for (DWORD k = 0; attr && k < n; ++k) if (attr[k] == 'p') f->pad = 1;
        if (!files) { str_copy(f->path, m->name, REL_CAP); break; }
        str_copy(f->path, top, REL_CAP);
        const BYTE* list = bc_get(e, end, "path.utf-8");
        if (!list) list = bc_get(e, end, "path");
        int at = (int)strlen(f->path), parts = 0, tooLong = 0;
        char part[NAME_CAP];
        part[0] = 0;
        for (const BYTE* c = bc_first(list, 'l'); c; c = bc_next(c, end))
        {
            const BYTE* s = bc_str(c, &n);
            if (!s) { meta_free(m); return 0; }
            safe_name(s, n, part, NAME_CAP);
            int pn = (int)strlen(part);
            if (at + 1 + pn >= REL_CAP) tooLong = 1;
            else if (!tooLong) { f->path[at++] = '/'; memcpy(f->path + at, part, (QWORD)pn + 1); at += pn; }
            ++parts;
        }
        if (!parts) { meta_free(m); return 0; }
        if (tooLong)                                    /* deep folders: all such files go side by side */
        {
            char num[TOP_CAP + 16], last[NAME_CAP];
            snprintf(num, sizeof(num), "%s/%d_", top, i);
            int room = REL_CAP - (int)strlen(num);
            safe_name((const BYTE*)part, (DWORD)strlen(part), last, room < NAME_CAP - 8 ? room : NAME_CAP - 8);
            snprintf(f->path, REL_CAP, "%s%s", num, last);
        }
    }
    if (!m->size || (m->size + m->pieceLen - 1) / m->pieceLen != m->pieces) { meta_free(m); return 0; }
    if (!unique_paths(m)) { meta_free(m); *err = "파일 이름을 만들 수 없습니다."; return 0; }
    *err = "";
    return 1;
}

static inline DWORD piece_size(const META* m, DWORD i)
{
    return i + 1 == m->pieces ? (DWORD)(m->size - (QWORD)i * m->pieceLen) : m->pieceLen;
}

/* First file that reaches past this position */
static int file_at(const META* m, QWORD pos)
{
    int lo = 0, hi = m->fileCount - 1;
    while (lo < hi)
    {
        int mid = (lo + hi) / 2;
        if (m->files[mid].offset + m->files[mid].size > pos) hi = mid; else lo = mid + 1;
    }
    return lo;
}

/* ----------------------------------------------------- magnet links, trackers */
#define URL_CAP  400
#define TRACKERS 32

typedef struct { char url[TRACKERS][URL_CAP]; int count; } URLS;

static void urls_add(URLS* u, const BYTE* s, DWORD n)
{
    while (n && (*s == ' ' || *s == '\n' || *s == '\r')) { ++s; --n; }
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\n' || s[n - 1] == '\r')) --n;
    if (u->count >= TRACKERS || n < 10 || n >= URL_CAP) return;
    if (memcmp(s, "http://", 7) && memcmp(s, "https://", 8) && memcmp(s, "udp://", 6)) return;
    for (DWORD i = 0; i < n; ++i) if (s[i] <= 32 || s[i] >= 127) return;
    for (int i = 0; i < u->count; ++i) if (strlen(u->url[i]) == n && !memcmp(u->url[i], s, n)) return;
    memcpy(u->url[u->count], s, n);
    u->url[u->count++][n] = 0;
}

/* A .torrent file: where its info dictionary is, and its trackers */
static const BYTE* torrent_open(const BYTE* p, DWORD len, DWORD* infoLen, URLS* u)
{
    const BYTE *end = p + len, *info, *v, *s;
    DWORD n;
    if (!len || *p != 'd' || !bc_skip(p, end, 0)) return 0;
    info = bc_get(p, end, "info");
    if (!info || *info != 'd') return 0;
    if ((s = bc_str(bc_get(p, end, "announce"), &n))) urls_add(u, s, n);
    for (v = bc_first(bc_get(p, end, "announce-list"), 'l'); v; v = bc_next(v, end))
        for (const BYTE* t = bc_first(v, 'l'); t; t = bc_next(t, end))
            if ((s = bc_str(t, &n))) urls_add(u, s, n);
    *infoLen = (DWORD)(bc_skip(info, end, 0) - info);
    return info;
}

static int hex_val(int c) { c = low((char)c); return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

static int hash_text(const char* s, int n, BYTE out[20])
{
    if (n == 40)
    {
        for (int i = 0; i < 20; ++i)
        {
            int a = hex_val(s[i * 2]), b = hex_val(s[i * 2 + 1]);
            if (a < 0 || b < 0) return 0;
            out[i] = (BYTE)(a * 16 + b);
        }
        return 1;
    }
    if (n != 32) return 0;
    QWORD bits = 0;
    int have = 0, o = 0;
    for (int i = 0; i < 32; ++i)                        /* base32 */
    {
        char c = low(s[i]);
        int v = c >= 'a' && c <= 'z' ? c - 'a' : c >= '2' && c <= '7' ? c - '2' + 26 : -1;
        if (v < 0) return 0;
        bits = bits << 5 | (QWORD)v;
        if ((have += 5) >= 8) { have -= 8; out[o++] = (BYTE)(bits >> have); }
    }
    return 1;
}

typedef struct { BYTE hash[20]; char name[NAME_CAP]; URLS urls; } MAGNET;

static int magnet_parse(const char* s, MAGNET* m)
{
    int ok = 0;
    memset(m, 0, sizeof(*m));
    while (*s == ' ' || *s == '"' || *s == '\r' || *s == '\n') ++s;
    int len = (int)strlen(s);
    while (len && (BYTE)s[len - 1] <= 32) --len;
    if (hash_text(s, len, m->hash)) return 1;           /* the bare number is accepted too */
    const char* head = "magnet:?";
    for (int i = 0; i < 8; ++i) if (low(s[i]) != head[i]) return 0;
    s += 8;
    while (*s)
    {
        char key[16], val[1024];
        int k = 0, n = 0;
        while (*s && *s != '=' && *s != '&') { if (k < 15) key[k++] = low(*s); ++s; }
        key[k] = 0;
        if (*s == '=') ++s;
        while (*s && *s != '&' && *s != '"' && *s != '\r' && *s != '\n')
        {
            int c = (BYTE)*s++;
            if (c == '%' && hex_val(s[0]) >= 0 && hex_val(s[1]) >= 0) { c = hex_val(s[0]) * 16 + hex_val(s[1]); s += 2; }
            else if (c == '+') c = ' ';
            if (n < 1023) val[n++] = (char)c;
        }
        val[n] = 0;
        if (same_text(key, "xt") && n > 9 && !memcmp(val, "urn:btih:", 9)) { if (hash_text(val + 9, n - 9, m->hash)) ok = 1; }
        else if (same_text(key, "dn")) safe_name((const BYTE*)val, (DWORD)n, m->name, NAME_CAP);
        else if (key[0] == 't' && key[1] == 'r') urls_add(&m->urls, (const BYTE*)val, (DWORD)n);
        if (*s != '&') break;
        ++s;
        if (s[0] == 'a' && s[1] == 'm' && s[2] == 'p' && s[3] == ';') s += 4;   /* copied out of a page's source */
    }
    return ok;
}
#endif
