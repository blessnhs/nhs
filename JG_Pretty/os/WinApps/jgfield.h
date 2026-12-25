/*
 * jgfield.h - one-line text fields with Korean input, UTF-8 inside. Include after utf8_euckr.h and jgapp.h.
 */
#ifndef JGFIELD_H
#define JGFIELD_H

#define FIELD_CAP 1024
DLLIMP int JG_ImeIsKorean(void);

typedef struct {
    char s[FIELD_CAP];
    int  len, cur, all;                 /* all: everything is selected */
    char part[12]; int partLen, shown;  /* the letter being put together (EUC-KR) and its bytes in s */
    JG_HANGUL_IME ime;
    int  hide;                          /* a password: dots */
    int  ascii;                         /* no Korean: numbers, addresses */
} FIELD;

/* Is it UTF-8 as a whole? Plain ASCII is. */
static inline int utf8_valid(const char* s, int n)
{
    for (int i = 0; i < n; )
    {
        BYTE c = (BYTE)s[i];
        int more = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : -1;
        if (more < 0 || i + more >= n + (more == 0)) return 0;
        for (int k = 1; k <= more; ++k) if (((BYTE)s[i + k] & 0xC0) != 0x80) return 0;
        i += more + 1;
    }
    return 1;
}

static inline int utf8_put(char* out, DWORD c)
{
    if (c < 0x80) { out[0] = (char)c; return 1; }
    if (c < 0x800) { out[0] = (char)(0xC0 | c >> 6); out[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { out[0] = (char)(0xE0 | c >> 12); out[1] = (char)(0x80 | (c >> 6 & 63)); out[2] = (char)(0x80 | (c & 63)); return 3; }
    out[0] = (char)(0xF0 | c >> 18); out[1] = (char)(0x80 | (c >> 12 & 63)); out[2] = (char)(0x80 | (c >> 6 & 63)); out[3] = (char)(0x80 | (c & 63));
    return 4;
}

/* EUC-KR text as UTF-8. Bytes written, without the closing 0. */
static inline int utf8_from_euckr(const char* s, int n, char* out, int cap)
{
    int k = 0;
    for (int i = 0; i < n && k + 5 < cap; )
    {
        BYTE c = (BYTE)s[i];
        if (c < 0x80 || i + 1 >= n) { out[k++] = c < 0x80 ? (char)c : '?'; ++i; continue; }
        DWORD u = jg_euckr_to_ucs((WORD)(c << 8 | (BYTE)s[i + 1]));
        k += utf8_put(out + k, u ? u : '?');
        i += 2;
    }
    out[k] = 0;
    return k;
}

static inline int fd_bytes(const char* s) { BYTE c = (BYTE)*s; return c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4; }
static inline int fd_back(const FIELD* f, int at) { do --at; while (at > 0 && ((BYTE)f->s[at] & 0xC0) == 0x80); return at < 0 ? 0 : at; }
static inline void fd_commit(FIELD* f) { jg_ime_commit(&f->ime); f->partLen = f->shown = 0; f->part[0] = 0; }

static inline void fd_set(FIELD* f, const char* s)
{
    str_copy(f->s, s, FIELD_CAP);
    f->len = f->cur = (int)strlen(f->s);
    f->all = 0;
    fd_commit(f);
}

static inline void fd_cut(FIELD* f, int from, int n)
{
    memmove(f->s + from, f->s + from + n, (QWORD)(f->len - from - n) + 1);
    f->len -= n;
    if (f->cur > from) f->cur = f->cur >= from + n ? f->cur - n : from;
}

static inline int fd_insert(FIELD* f, const char* s, int n)
{
    if (n <= 0 || f->len + n >= FIELD_CAP) return 0;
    memmove(f->s + f->cur + n, f->s + f->cur, (QWORD)(f->len - f->cur) + 1);
    memcpy(f->s + f->cur, s, (QWORD)n);
    f->len += n; f->cur += n;
    return 1;
}

static inline void fd_drop_all(FIELD* f) { if (f->all) { f->s[0] = 0; f->len = f->cur = f->all = 0; fd_commit(f); } }

/* Shows the letters in part in place of the ones shown before, and keeps only the unfinished one */
static inline void fd_show(FIELD* f)
{
    char u[40];
    if (f->shown) fd_cut(f, f->cur - f->shown, f->shown);
    f->shown = 0;
    int done = f->ime.hasComp ? f->ime.compPos : f->partLen;
    if (done) fd_insert(f, u, utf8_from_euckr(f->part, done, u, sizeof(u)));
    if (f->ime.hasComp)
    {
        int n = utf8_from_euckr(f->part + done, f->partLen - done, u, sizeof(u));
        if (fd_insert(f, u, n)) f->shown = n;
        memmove(f->part, f->part + done, (QWORD)(f->partLen - done) + 1);
        f->partLen -= done;
        f->ime.compPos = 0;
    }
    else { f->partLen = 0; f->part[0] = 0; }
}

/* WM_CHAR */
static inline void fd_char(FIELD* f, int c)
{
    if (c < 32 || c > 126) return;
    fd_drop_all(f);
    jg_ime_input_char(&f->ime, f->part, sizeof(f->part), &f->partLen, c, !f->hide && !f->ascii && JG_ImeIsKorean());
    fd_show(f);
}

static inline void fd_paste(FIELD* f)
{
    char* u = 0;
    if (!OpenClipboard(g_win)) return;
    const char* c = (const char*)GetClipboardData(CF_TEXT);
    int n = 0;
    while (c && (*c == '\r' || *c == '\n')) ++c;
    while (c && (BYTE)c[n] >= 32 && n < FIELD_CAP) ++n;
    if (n && !utf8_valid(c, n) && (u = (char*)malloc((QWORD)n * 2 + 8)) != 0) { n = utf8_from_euckr(c, n, u, n * 2 + 8); c = u; }
    fd_drop_all(f); fd_commit(f);
    fd_insert(f, c, n);
    if (u) free(u);
    CloseClipboard();
}

static inline void clip_copy(const char* s)
{
    if (!OpenClipboard(g_win)) return;
    SetClipboardData(CF_TEXT, (HANDLE)s);
    CloseClipboard();
}

/* WM_KEYDOWN. 1 when the field used the key. */
static inline int fd_key(FIELD* f, int vk)
{
    if (key_down(VK_CONTROL))
    {
        if (vk == 'V') fd_paste(f);
        else if (vk == 'A') { fd_commit(f); f->all = f->len > 0; }
        else if ((vk == 'C' || vk == 'X') && !f->hide) { clip_copy(f->s); if (vk == 'X') fd_set(f, ""); }
        else return 0;
        return 1;
    }
    if (vk == VK_BACK && f->shown)
    {
        jg_ime_backspace(&f->ime, f->part, sizeof(f->part), &f->partLen);
        fd_show(f);
        return 1;
    }
    if (vk != VK_BACK && vk != VK_DELETE && vk != VK_LEFT && vk != VK_RIGHT && vk != VK_JGHOME && vk != VK_JGEND) return 0;
    fd_commit(f);
    if (f->all && (vk == VK_BACK || vk == VK_DELETE)) { fd_drop_all(f); return 1; }
    f->all = 0;
    if (vk == VK_LEFT) f->cur = fd_back(f, f->cur);
    else if (vk == VK_RIGHT) { if (f->cur < f->len) f->cur += fd_bytes(f->s + f->cur); }
    else if (vk == VK_JGHOME) f->cur = 0;
    else if (vk == VK_JGEND) f->cur = f->len;
    else if (vk == VK_BACK) { int a = fd_back(f, f->cur); if (a < f->cur) fd_cut(f, a, f->cur - a); }
    else if (f->cur < f->len) fd_cut(f, f->cur, fd_bytes(f->s + f->cur));
    return 1;
}

static inline int fd_width(const char* s, int n, int hide)
{
    int w = 0;
    for (int i = 0; i < n; i += fd_bytes(s + i)) w += hide || (BYTE)s[i] < 0x80 ? 8 : 16;
    return w;
}

/* First byte that is drawn, so that the cursor is always inside */
static inline int fd_first(const FIELD* f, int w)
{
    int a = 0;
    while (a < f->cur && fd_width(f->s + a, f->cur - a, f->hide) > w - 14) a += fd_bytes(f->s + a);
    return a;
}

static inline void fd_draw(const FIELD* f, int x, int y, int w, int focus)
{
    int a = fd_first(f, w), n = a, px = x + 6;
    cv_box(x, y, w, 26, COL_PANEL, focus ? COL_ACCENT : COL_BORDER);
    while (n < f->len && fd_width(f->s + a, n - a + fd_bytes(f->s + n), f->hide) <= w - 12) n += fd_bytes(f->s + n);
    if (f->all && focus) cv_fill(px, y + 4, fd_width(f->s + a, n - a, f->hide), 18, COL_SELECT);
    if (f->hide) for (int i = a; i < n; i += fd_bytes(f->s + i), px += 8) cv_fill(px + 1, y + 11, 5, 5, COL_TEXT);
    else cv_textn(px, y + 5, COL_TEXT, f->s + a, n - a);
    if (focus) cv_fill(x + 6 + fd_width(f->s + a, f->cur - a, f->hide), y + 5, 2, 16, COL_ACCENT);
}

/* Puts the cursor where the mouse is */
static inline void fd_click(FIELD* f, int x, int w, int mx)
{
    int a = fd_first(f, w), at = a;
    fd_commit(f);
    f->all = 0;
    while (at < f->len && x + 6 + fd_width(f->s + a, at - a + fd_bytes(f->s + at), f->hide) - 4 <= mx) at += fd_bytes(f->s + at);
    f->cur = at;
}
#endif
