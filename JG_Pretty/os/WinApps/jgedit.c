/*
 * jgedit.c - text editor for JG OS: Korean input, selection, undo/redo, find, line numbers.
 *
 * The text lives in a gap buffer whose gap always sits at the cursor. In memory Korean is
 * two bytes (KS X 1001), the form the system fonts and the shared input helper use.
 * A file is only editable when every character survives the way back to disk:
 *   ENC_UTF8  ASCII or UTF-8 whose characters can all be converted (saved as UTF-8)
 *   ENC_KR    not valid UTF-8: the original bytes are kept and saved unchanged
 *   ENC_VIEW  UTF-8 with characters this system cannot represent: shown read-only
 */
#include "jgapp.h"
#include "utf8_euckr.h"
#include "run_print.h"

DLLIMP int JG_ImeIsKorean(void);
DLLIMP int JG_ImeToggle(void);

#define WIN_W 804
#define WIN_H 560
#define MAX_TEXT (4U * 1024 * 1024)
#define LINE_H 18
#define TEXT_Y 42
#define GUTTER 56
#define UNDO_MAX 400
#define UNDO_BYTES (16U * 1024 * 1024)
#define CLIP_MAX 16000
#define TAB_COLS 4

enum { ENC_UTF8, ENC_KR, ENC_VIEW };
enum { ID_NEW = 1, ID_OPEN, ID_SAVE, ID_SAVEAS, ID_UNDO, ID_REDO, ID_FIND, ID_PRINT, ID_LANG };
enum { BAR_NONE, BAR_FIND, BAR_GOTO };

typedef struct { int pos, delLen, insLen; char* text; } EDIT;  /* text = removed bytes, then added bytes */

static char* g_buf;                 /* [0, g_cur) text before the cursor, [g_suf, g_cap) text after it */
static int g_cur, g_suf, g_cap;
static int g_anchor = -1;           /* other end of the selection */
static int g_enc, g_bom, g_crlf, g_dirty;
static char g_path[PATH_CAP];
static char g_status[96] = "";
static int g_top, g_topLine, g_left;    /* first visible line (offset, number), first visible column */
static JG_HANGUL_IME g_ime;
static WORD g_toUcs[(0xC9 - 0xA4) * 256];

static EDIT g_undo[UNDO_MAX];
static int g_undoCount, g_undoPos, g_merge;
static DWORD g_undoBytes;

static int g_bar;
static char g_query[96];
static int g_queryLen;

static const BUTTON g_buttons[] = {
    {8, 7, 56, 26, ID_NEW, "새 글"}, {68, 7, 56, 26, ID_OPEN, "열기"}, {128, 7, 56, 26, ID_SAVE, "저장"},
    {188, 7, 104, 26, ID_SAVEAS, "새 이름 저장"}, {304, 7, 72, 26, ID_UNDO, "되돌리기"},
    {380, 7, 72, 26, ID_REDO, "다시하기"}, {464, 7, 56, 26, ID_FIND, "찾기"}, {524, 7, 56, 26, ID_PRINT, "인쇄"}, {736, 7, 56, 26, ID_LANG, ""}
};
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

static int text_len(void) { return g_cur + g_cap - g_suf; }
static BYTE at(int i) { return (BYTE)(i < g_cur ? g_buf[i] : g_buf[g_suf + i - g_cur]); }
static int area_bottom(void) { return g_h - (g_bar ? 52 : 24); }
static int rows(void) { return (area_bottom() - TEXT_Y) / LINE_H; }
static int cols(void) { return (g_w - GUTTER - 8) / 8; }

/* Bytes of the character at offset i, never past the end or a line break */
static int char_len(int i)
{
    BYTE c = at(i);
    int left = text_len() - i;
    if (c < 0x80 || left < 2) return 1;
    if (g_enc == ENC_VIEW)
    {
        int n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
        return n <= left ? n : 1;
    }
    return c >= 0x81 && at(i + 1) >= 0x41 ? 2 : 1;
}

static int char_cols(int i, int n, int col)
{
    if (at(i) == '\t') return TAB_COLS - col % TAB_COLS;
    return n > 1 ? 2 : 1;
}

static int line_start(int i) { while (i > 0 && at(i - 1) != '\n') --i; return i; }
static int line_end(int i) { int n = text_len(); while (i < n && at(i) != '\n') ++i; return i; }

static int prev_char(int i)
{
    if (i <= 0) return 0;
    if (at(i - 1) == '\n') return i - 1;
    int p = line_start(i), last = p;
    while (p < i) { last = p; p += char_len(p); }
    return last;
}

static int col_of(int i)
{
    int p = line_start(i), col = 0;
    while (p < i) { int n = char_len(p); col += char_cols(p, n, col); p += n; }
    return col;
}

/* Offset in the line starting at p that is closest to the column */
static int pos_at_col(int p, int want)
{
    int end = line_end(p), col = 0;
    while (p < end)
    {
        int n = char_len(p), w = char_cols(p, n, col);
        if (col + (w + 1) / 2 > want) break;
        col += w; p += n;
    }
    return p;
}

/* ------------------------------------------------------------ gap buffer */
static void move_to(int pos)
{
    int n = text_len();
    if (pos < 0) pos = 0;
    if (pos > n) pos = n;
    if (pos < g_cur)
    {
        int k = g_cur - pos;
        memmove(g_buf + g_suf - k, g_buf + pos, (unsigned)k);
        g_suf -= k; g_cur = pos;
    }
    else if (pos > g_cur)
    {
        int k = pos - g_cur;
        memmove(g_buf + g_cur, g_buf + g_suf, (unsigned)k);
        g_suf += k; g_cur = pos;
    }
}

static int reserve(int extra)
{
    int len = text_len();
    if ((DWORD)len + (DWORD)extra > MAX_TEXT)
    {
        str_copy(g_status, "글이 4 MB를 넘을 수 없습니다.", sizeof(g_status));
        return 0;
    }
    if (g_suf - g_cur > extra + 8) return 1;
    int cap = (len + extra) * 2 + 4096, tail = g_cap - g_suf;
    char* b = (char*)malloc((unsigned)cap);
    if (!b) { str_copy(g_status, "메모리가 부족합니다.", sizeof(g_status)); return 0; }
    if (g_buf)
    {
        memcpy(b, g_buf, (unsigned)g_cur);
        memcpy(b + cap - tail, g_buf + g_suf, (unsigned)tail);
        free(g_buf);
    }
    g_buf = b; g_suf = cap - tail; g_cap = cap;
    return 1;
}

static void undo_drop(int from)
{
    for (int i = from; i < g_undoCount; ++i)
    {
        g_undoBytes -= (DWORD)(g_undo[i].delLen + g_undo[i].insLen);
        free(g_undo[i].text);
    }
    g_undoCount = from;
    if (g_undoPos > from) g_undoPos = from;
}

static void undo_clear(void) { undo_drop(0); g_merge = 0; }

/* Remember that del bytes at pos were replaced by ins bytes */
static void undo_add(int pos, const char* del, int delLen, const char* ins, int insLen, int typing)
{
    undo_drop(g_undoPos);
    EDIT* e = g_undoCount ? &g_undo[g_undoCount - 1] : 0;
    int keep = 0;
    /* Typing goes on where the last entry ended: extend it, so undo takes back a run of text */
    if (typing && g_merge && e && pos >= e->pos && pos + delLen == e->pos + e->insLen && e->insLen < 200)
        keep = pos - e->pos;
    else e = 0;

    int baseDel = e ? e->delLen : delLen;
    int size = baseDel + keep + insLen;
    char* t = (char*)malloc((unsigned)size + 1);
    if (!t || (DWORD)size > UNDO_BYTES) { if (t) free(t); undo_clear(); return; }
    if (e)
    {
        memcpy(t, e->text, (unsigned)(baseDel + keep));
        g_undoBytes -= (DWORD)(e->delLen + e->insLen);
        free(e->text);
    }
    else
    {
        if (delLen) memcpy(t, del, (unsigned)delLen);
        while (g_undoCount && (g_undoCount == UNDO_MAX || g_undoBytes + (DWORD)size > UNDO_BYTES))
        {
            g_undoBytes -= (DWORD)(g_undo[0].delLen + g_undo[0].insLen);
            free(g_undo[0].text);
            memmove(g_undo, g_undo + 1, sizeof(EDIT) * (unsigned)(--g_undoCount));
        }
        e = &g_undo[g_undoCount++];
        e->pos = pos; e->delLen = delLen;
    }
    if (insLen) memcpy(t + baseDel + keep, ins, (unsigned)insLen);
    e->insLen = keep + insLen;
    e->text = t;
    g_undoBytes += (DWORD)size;
    g_undoPos = g_undoCount;
    g_merge = typing;
}

/* The only way text changes, apart from typed characters. The cursor ends after the new text. */
static int replace(int pos, int delLen, const char* ins, int insLen, int record)
{
    if (!reserve(insLen)) return 0;
    move_to(pos);
    if (record) undo_add(pos, g_buf + g_suf, delLen, ins, insLen, 0);
    g_suf += delLen;
    if (insLen) memcpy(g_buf + g_cur, ins, (unsigned)insLen);
    g_cur += insLen;
    g_dirty = 1;
    g_anchor = -1;
    return 1;
}

static void undo_step(int redo)
{
    jg_ime_commit(&g_ime);
    if (redo ? g_undoPos >= g_undoCount : g_undoPos <= 0) return;
    EDIT* e = &g_undo[redo ? g_undoPos : g_undoPos - 1];
    int ok = redo ? replace(e->pos, e->delLen, e->text + e->delLen, e->insLen, 0)
                  : replace(e->pos, e->insLen, e->text, e->delLen, 0);
    if (ok) g_undoPos += redo ? 1 : -1;
    g_merge = 0;
}

static int selection(int* a, int* b)
{
    if (g_anchor < 0 || g_anchor == g_cur) return 0;
    *a = g_anchor < g_cur ? g_anchor : g_cur;
    *b = g_anchor < g_cur ? g_cur : g_anchor;
    return 1;
}

static int can_edit(void)
{
    if (g_enc != ENC_VIEW) return 1;
    str_copy(g_status, "읽기 전용: 이 시스템이 표시할 수 없는 문자가 있습니다.", sizeof(g_status));
    return 0;
}

static void insert_text(const char* s, int n)
{
    int a = g_cur, b = g_cur;
    if (!can_edit()) return;
    selection(&a, &b);
    if (n || b > a) replace(a, b - a, s, n, 1);
}

/* One typed key, through the Korean input helper */
static void type_char(int ch)
{
    int a, b;
    if (!can_edit() || !reserve(8)) return;
    if (selection(&a, &b)) { jg_ime_commit(&g_ime); replace(a, b - a, "", 0, 1); if (!reserve(8)) return; }
    g_anchor = -1;
    if (g_ime.hasComp && g_ime.compPos + 2 != g_cur) jg_ime_commit(&g_ime);
    int start = g_ime.hasComp ? g_ime.compPos : g_cur, oldLen = g_cur - start;
    char old[4];
    memcpy(old, g_buf + start, (unsigned)oldLen);
    if (jg_ime_input_char(&g_ime, g_buf, g_suf, &g_cur, ch, JG_ImeIsKorean()))
    {
        undo_add(start, old, oldLen, g_buf + start, g_cur - start, 1);
        g_dirty = 1;
    }
}

static void backspace(void)
{
    int a, b;
    if (!can_edit()) return;
    if (selection(&a, &b)) { jg_ime_commit(&g_ime); replace(a, b - a, "", 0, 1); return; }
    if (g_ime.hasComp && g_ime.compPos + 2 == g_cur && reserve(8))
    {
        int start = g_ime.compPos;
        char old[2] = {g_buf[start], g_buf[start + 1]};
        jg_ime_backspace(&g_ime, g_buf, g_suf, &g_cur);
        undo_add(start, old, 2, g_buf + start, g_cur - start, 1);
        g_dirty = 1;
        return;
    }
    if (g_cur > 0) { int p = prev_char(g_cur); replace(p, g_cur - p, "", 0, 1); }
}

/* ------------------------------------------------------------- encodings */
static void build_table(void)
{
    for (int i = 0; i < JG_KSX1001_COUNT; ++i)
        if (g_ksx1001Map[i].euckr >= 0xA400 && g_ksx1001Map[i].euckr < 0xC900)
            g_toUcs[g_ksx1001Map[i].euckr - 0xA400] = g_ksx1001Map[i].ucs;
}

static DWORD to_ucs(BYTE a, BYTE b) { return a >= 0xA4 && a < 0xC9 ? g_toUcs[(a - 0xA4) * 256 + b] : 0; }

/* Length of a valid UTF-8 sequence, or 0 */
static int utf8_seq(const BYTE* p, DWORD left, DWORD* cp)
{
    BYTE c = p[0];
    int n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
    if (!n || (DWORD)n > left) return 0;
    DWORD v = n == 1 ? c : n == 2 ? c & 31U : n == 3 ? c & 15U : c & 7U;
    for (int i = 1; i < n; ++i)
    {
        if ((p[i] & 0xC0) != 0x80) return 0;
        v = v << 6 | (p[i] & 63U);
    }
    if ((n == 3 && (v < 0x800 || (v >= 0xD800 && v < 0xE000))) || (n == 4 && (v < 0x10000 || v > 0x10FFFF))) return 0;
    *cp = v;
    return n;
}

static int utf8_valid(const BYTE* p, DWORD n)
{
    DWORD cp;
    for (DWORD i = 0; i < n; ) { int k = utf8_seq(p + i, n - i, &cp); if (!k) return 0; i += (DWORD)k; }
    return 1;
}

static int utf8_convertible(const BYTE* p, DWORD n)
{
    DWORD cp;
    for (DWORD i = 0; i < n; )
    {
        int k = utf8_seq(p + i, n - i, &cp);
        if (!k || (k > 1 && !jg_ucs_to_euckr(cp))) return 0;
        i += (DWORD)k;
    }
    return 1;
}

/* ----------------------------------------------------------------- files */
static void set_title(void)
{
    char t[PATH_CAP + 32];
    snprintf(t, sizeof(t), "%s - JG Edit", g_path[0] ? base_name(g_path) : "Untitled");
    SetWindowTextA(g_win, t);
}

static void reset_view(void)
{
    g_top = g_topLine = g_left = 0;
    g_anchor = -1;
    jg_ime_commit(&g_ime);
    undo_clear();
    g_dirty = 0;
}

static int confirm_discard(void)
{
    return !g_dirty || MessageBoxA(g_win, "바뀐 내용이 있습니다.\n저장하지 않고 계속할까요?", "JG Edit", MB_YESNO) == IDYES;
}

static void new_text(void)
{
    g_cur = 0; g_suf = g_cap;
    g_enc = ENC_UTF8; g_bom = g_crlf = 0;
    g_path[0] = 0;
    str_copy(g_status, "새 글", sizeof(g_status));
    reset_view();
    set_title();
}

static void open_file(const char* path)
{
    DWORD size;
    BYTE* d = file_load(path, MAX_TEXT, &size);
    FINDDATA fd;
    HANDLE h = d ? INVALID_HANDLE_VALUE : FindFirstFileA(path, &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        FindClose(h);
        if (!fd.sizeLow && !fd.sizeHigh && !(fd.attributes & FILE_ATTRIBUTE_DIRECTORY))
        {
            /* A file that was just created: start writing into it */
            new_text();
            str_copy(g_path, path, sizeof(g_path));
            str_copy(g_status, "빈 파일을 열었습니다.", sizeof(g_status));
            set_title();
            return;
        }
    }
    if (!d) { str_copy(g_status, "열 수 없습니다 (없음, 빈 파일, 4 MB 초과).", sizeof(g_status)); return; }
    DWORD crlf = 0, lf = 0, high = 0;
    for (DWORD i = 0; i < size; ++i)
    {
        if (!d[i])
        {
            free(d);
            str_copy(g_status, "글 파일이 아닙니다. 헥스 편집기로 여세요.", sizeof(g_status));
            return;
        }
        if (d[i] == '\n') { if (i && d[i - 1] == '\r') ++crlf; else ++lf; }
        high |= d[i] & 0x80U;
    }
    DWORD from = size >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF ? 3 : 0;
    int enc = !high ? ENC_UTF8 : !utf8_valid(d + from, size - from) ? ENC_KR
              : utf8_convertible(d + from, size - from) ? ENC_UTF8 : ENC_VIEW;

    /* Text never grows on the way in, so the file size is always enough room */
    int oldCur = g_cur, oldSuf = g_suf;
    g_cur = 0; g_suf = g_cap;
    if (!reserve((int)size)) { g_cur = oldCur; g_suf = oldSuf; free(d); return; }
    int o = 0, stripCr = crlf && !lf;   /* mixed line ends stay exactly as they are */
    for (DWORD i = from; i < size; )
    {
        DWORD cp;
        int k = enc == ENC_UTF8 ? utf8_seq(d + i, size - i, &cp) : 1;
        if (k > 1)
        {
            WORD ek = jg_ucs_to_euckr(cp);
            g_buf[o++] = (char)(ek >> 8); g_buf[o++] = (char)ek;
        }
        else if (!(stripCr && d[i] == '\r' && d[i + 1] == '\n')) g_buf[o++] = (char)d[i];
        i += k > 1 ? (DWORD)k : 1;
    }
    free(d);
    g_cur = o;
    move_to(0);
    g_enc = enc; g_bom = from != 0; g_crlf = stripCr;
    if (path != g_path) str_copy(g_path, path, sizeof(g_path));
    snprintf(g_status, sizeof(g_status), enc == ENC_VIEW ? "읽기 전용으로 열었습니다 (%u 바이트)" : "열었습니다 (%u 바이트)", size);
    reset_view();
    set_title();
}

static int save_file(const char* path)
{
    if (!can_edit()) return 0;
    jg_ime_commit(&g_ime);
    int n = text_len();
    /* Two bytes of Korean become three, a line break becomes two */
    BYTE* out = (BYTE*)malloc((QWORD)n * 2 + 8);
    if (!out) { str_copy(g_status, "메모리가 부족합니다.", sizeof(g_status)); return 0; }
    DWORD o = 0;
    if (g_bom) { out[o++] = 0xEF; out[o++] = 0xBB; out[o++] = 0xBF; }
    for (int i = 0; i < n; )
    {
        int k = char_len(i);
        BYTE a = at(i), b = k > 1 ? at(i + 1) : 0;
        DWORD u = k > 1 && g_enc == ENC_UTF8 ? to_ucs(a, b) : 0;
        if (u)
        {
            out[o++] = (BYTE)(0xE0 | u >> 12); out[o++] = (BYTE)(0x80 | (u >> 6 & 63)); out[o++] = (BYTE)(0x80 | (u & 63));
        }
        else if (g_enc == ENC_UTF8 && a >= 0x80) out[o++] = '?';
        else
        {
            if (a == '\n' && g_crlf) out[o++] = '\r';
            out[o++] = a;
            if (k > 1) out[o++] = b;
        }
        i += k;
    }
    int ok = file_save(path, out, o);
    free(out);
    if (ok)
    {
        if (path != g_path) str_copy(g_path, path, sizeof(g_path));
        g_dirty = 0; g_merge = 0;
        snprintf(g_status, sizeof(g_status), "저장했습니다 (%u 바이트)", o);
        set_title();
    }
    else str_copy(g_status, "저장하지 못했습니다. 디스크를 확인하세요.", sizeof(g_status));
    return ok;
}

static void save_as(void)
{
    char path[PATH_CAP];
    if (!can_edit()) return;
    str_copy(path, g_path[0] ? g_path : "C:/untitled.txt", sizeof(path));
    if (!ask_path(path, "Save text file", 1)) return;
    if (file_exists(path) && MessageBoxA(g_win, "같은 이름의 파일이 있습니다.\n덮어쓸까요?", "JG Edit", MB_YESNO) != IDYES) return;
    save_file(path);
}

/* ------------------------------------------------------------- clipboard */
static void copy_selection(int cut)
{
    int a, b;
    if (!selection(&a, &b)) return;
    if (b - a > CLIP_MAX)
    {
        str_copy(g_status, "한 번에 16 KB까지만 복사할 수 있습니다.", sizeof(g_status));
        return;
    }
    char* t = (char*)malloc((unsigned)(b - a) + 1);
    if (!t) return;
    for (int i = a; i < b; ++i) t[i - a] = (char)at(i);
    t[b - a] = 0;
    if (OpenClipboard(g_win)) { SetClipboardData(CF_TEXT, t); CloseClipboard(); }
    free(t);
    if (cut) insert_text("", 0);
}

static void paste(void)
{
    if (!can_edit() || !OpenClipboard(g_win)) return;
    const char* c = (const char*)GetClipboardData(CF_TEXT);
    DWORD n = c ? (DWORD)strlen(c) : 0;
    char* t = n ? (char*)malloc((QWORD)n * 2 + 4) : 0;
    int o = 0;
    if (t)
    {
        int utf8 = utf8_valid((const BYTE*)c, n);
        for (DWORD i = 0; i < n; )
        {
            BYTE a = (BYTE)c[i];
            if (a < 0x80) { if (a != '\r') t[o++] = (char)a; ++i; }
            else if (utf8)
            {
                int used = 1;
                char tmp[4];
                int w = jg_utf8_step_to_euckr(c + i, n - i, tmp, sizeof(tmp), &used);
                /* A replacement can be longer than its source only for "..." style symbols (3 for 3) */
                for (int k = 0; k < w; ++k) t[o++] = tmp[k];
                i += (DWORD)(used > 0 ? used : 1);
            }
            else if (i + 1 < n && (g_enc == ENC_KR || to_ucs(a, (BYTE)c[i + 1]))) { t[o++] = c[i]; t[o++] = c[i + 1]; i += 2; }
            else { t[o++] = '?'; i += i + 1 < n ? 2 : 1; }
        }
    }
    CloseClipboard();
    if (t) { if (o) insert_text(t, o); free(t); }
}

/* ------------------------------------------------------------- searching */
static void find_next(void)
{
    int n = text_len(), q = g_queryLen;
    if (!q) return;
    if (g_enc == ENC_VIEW)
        for (int i = 0; i < q; ++i) if ((BYTE)g_query[i] >= 0x80)
        {
            str_copy(g_status, "읽기 전용 파일에서는 영문만 찾을 수 있습니다.", sizeof(g_status));
            return;
        }
    int from = g_cur, found = -1;
    /* Walk whole characters so a match never starts inside a two-byte one */
    for (int pass = 0; pass < 2 && found < 0; ++pass)
        for (int i = pass ? 0 : from; i + q <= n && (!pass || i < from); i += char_len(i))
        {
            int k = 0;
            while (k < q && low((char)at(i + k)) == low(g_query[k])) ++k;
            if (k == q) { found = i; break; }
        }
    if (found < 0) { str_copy(g_status, "찾는 글이 없습니다.", sizeof(g_status)); return; }
    g_anchor = found;
    move_to(found + q);
    g_merge = 0;
    g_status[0] = 0;
}

static void goto_line(void)
{
    int want = 0, p = 0, n = text_len();
    for (int i = 0; i < g_queryLen && want < 10000000; ++i)
        if (g_query[i] >= '0' && g_query[i] <= '9') want = want * 10 + g_query[i] - '0';
    for (int line = 1; line < want && p < n; ++p) if (at(p) == '\n') ++line;
    move_to(p);
    g_anchor = -1; g_merge = 0;
}

/* --------------------------------------------------------------- drawing */
static int offset_of_line(int line)
{
    int p = 0, n = text_len();
    for (int l = 0; l < line && p < n; ++p) if (at(p) == '\n') ++l;
    return p;
}

static void scroll_to_line(int line)
{
    int total = 0;
    for (int i = 0, n = text_len(); i < n; ++i) if (at(i) == '\n') ++total;
    if (line > total) line = total;
    if (line < 0) line = 0;
    g_topLine = line;
    g_top = offset_of_line(line);
}

static int cursor_line(void)
{
    int line = 0;
    for (int i = 0; i < g_cur; ++i) if (g_buf[i] == '\n') ++line;
    return line;
}

static void show_cursor(void)
{
    if (!cv_ensure()) return;
    int line = cursor_line(), r = rows(), col = col_of(g_cur), c = cols();
    if (line < g_topLine) g_topLine = line;
    if (line >= g_topLine + r) g_topLine = line - r + 1;
    g_top = offset_of_line(g_topLine);
    if (col < g_left) g_left = col > 8 ? col - 8 : 0;
    if (col >= g_left + c) g_left = col - c + 8;
}

/* The system font only has KS X 1001 Hangul; anything else must still fill its two columns */
static int has_glyph(int p, int k)
{
    DWORD cp;
    if (g_enc == ENC_VIEW)
    {
        BYTE b[4];
        for (int i = 0; i < k; ++i) b[i] = at(p + i);
        return k == 3 && utf8_seq(b, 3, &cp) && jg_ucs_to_euckr(cp);
    }
    return to_ucs(at(p), at(p + 1)) != 0;
}

static void draw(void)
{
    static char text[1024];
    char s[128];
    if (!cv_ensure()) return;
    int bottom = area_bottom(), n = text_len(), c = cols(), a = 0, b = 0, p = g_top, line = g_topLine;
    int cur = cursor_line();
    selection(&a, &b);
    cv_fill(0, 0, g_w, g_h, COL_BG);
    cv_fill(0, TEXT_Y, g_w, bottom - TEXT_Y, COL_PANEL);
    cv_fill(0, TEXT_Y, GUTTER - 6, bottom - TEXT_Y, COL_BG);
    for (int r = 0; r < rows() && p <= n; ++r, ++line)
    {
        int y = TEXT_Y + r * LINE_H, col = 0, o = 0, firstCol = -1, caret = -1, sel0 = -1, sel1 = -1;
        snprintf(s, sizeof(s), "%5d", line + 1);
        cv_text(4, y + 1, line == cur ? COL_ACCENT : COL_MUTED, s);
        while (1)
        {
            if (p == g_cur) caret = col;
            if (p >= a && p < b) { if (sel0 < 0) sel0 = col; }
            if (p >= n || at(p) == '\n') { if (p >= a && p < b) sel1 = col + 1; break; }
            int k = char_len(p), w = char_cols(p, k, col);
            if (p >= a && p < b) sel1 = col + w;
            if (col >= g_left && col + w <= g_left + c && o < (int)sizeof(text) - 8)
            {
                if (firstCol < 0) firstCol = col;
                BYTE ch = at(p);
                if (ch == '\t') for (int i = 0; i < w; ++i) text[o++] = ' ';
                else if (ch < 0x20 || ch == 0x7F || (ch >= 0x80 && k == 1)) text[o++] = '.';
                else if (k > 1 && !has_glyph(p, k)) { text[o++] = '?'; text[o++] = '?'; }
                else for (int i = 0; i < k; ++i) text[o++] = (char)at(p + i);
            }
            col += w; p += k;
            if (col > g_left + c)
            {
                /* The rest of a long line is off screen; only the markers matter */
                int end = line_end(p);
                if (sel0 >= 0 && b > p) sel1 = g_left + c;
                p = end;
                break;
            }
        }
        if (sel0 >= 0 && sel1 > g_left)
        {
            int x0 = sel0 > g_left ? sel0 - g_left : 0, x1 = sel1 - g_left > c ? c : sel1 - g_left;
            cv_fill(GUTTER + x0 * 8, y, (x1 - x0) * 8, LINE_H, COL_SELECT);
        }
        if (o) cv_textn(GUTTER + (firstCol - g_left) * 8, y + 1, COL_TEXT, text, o);
        if (caret >= g_left && caret <= g_left + c) cv_fill(GUTTER + (caret - g_left) * 8, y, 2, LINE_H, COL_ACCENT);
        ++p;    /* over the line break; past n ends the loop */
    }
    for (int i = 0; i < COUNT(g_buttons); ++i)
    {
        BUTTON t = g_buttons[i];
        if (t.id == ID_LANG) t.label = JG_ImeIsKorean() ? "한글" : "영문";
        cv_button(&t, t.id == ID_LANG && JG_ImeIsKorean());
    }
    cv_fill(0, TEXT_Y - 1, g_w, 1, COL_BORDER);
    if (g_bar)
    {
        cv_fill(0, bottom, g_w, 28, COL_WHITE);
        cv_fill(0, bottom, g_w, 1, COL_BORDER);
        cv_text(10, bottom + 6, COL_ACCENT, g_bar == BAR_FIND ? "찾기:" : "줄 번호:");
        cv_textn(84, bottom + 6, COL_TEXT, g_query, g_queryLen);
        cv_fill(84 + text_width(g_query, g_queryLen), bottom + 5, 2, 18, COL_ACCENT);
        cv_text(g_w - 260, bottom + 6, COL_MUTED, "Enter: 이동   Esc: 닫기");
    }
    cv_fill(0, g_h - 24, g_w, 1, COL_BORDER);
    cv_text_fit(10, g_h - 20, 440, COL_MUTED, g_status);
    snprintf(s, sizeof(s), "%s%d:%d   %d B   %s %s", g_dirty ? "* " : "", cur + 1, col_of(g_cur) + 1, n,
             g_enc == ENC_KR ? "KR" : "UTF-8", g_crlf ? "CRLF" : "LF");
    cv_text(g_w - 12 - text_width(s, (int)strlen(s)), g_h - 20, COL_MUTED, s);
}

/* ----------------------------------------------------------------- input */
static int point_to_pos(int mx, int my)
{
    int r = (my - TEXT_Y) / LINE_H, p = g_top, n = text_len();
    if (my < TEXT_Y) r = 0;
    for (; r > 0; --r)
    {
        int e = line_end(p);
        if (e >= n) break;
        p = e + 1;
    }
    int col = g_left + (mx > GUTTER ? (mx - GUTTER) / 8 : 0);
    return pos_at_col(p, col);
}

static void go(int pos, int select)
{
    jg_ime_commit(&g_ime);
    if (select) { if (g_anchor < 0) g_anchor = g_cur; }
    else g_anchor = -1;
    move_to(pos);
    g_merge = 0;
}

static void vertical(int by, int select)
{
    int col = col_of(g_cur), p = line_start(g_cur), n = text_len();
    for (; by < 0 && p > 0; ++by) p = line_start(p - 1);
    for (; by > 0; --by) { int e = line_end(p); if (e >= n) break; p = e + 1; }
    go(pos_at_col(p, col), select);
}

static void command(int id)
{
    char path[PATH_CAP] = "";
    jg_ime_commit(&g_ime);
    switch (id)
    {
        case ID_NEW: if (confirm_discard()) new_text(); break;
        case ID_OPEN: if (confirm_discard() && ask_path(path, "Open text file", 0)) open_file(path); break;
        case ID_SAVE: if (g_path[0]) save_file(g_path); else save_as(); break;
        case ID_SAVEAS: save_as(); break;
        case ID_UNDO: undo_step(0); break;
        case ID_REDO: undo_step(1); break;
        case ID_FIND: g_bar = g_bar == BAR_FIND ? BAR_NONE : BAR_FIND; g_queryLen = 0; g_query[0] = 0; break;
        case ID_PRINT:                  /* what is printed is the file, so it is saved before */
            if (g_dirty || !g_path[0]) { if (g_path[0]) save_file(g_path); else save_as(); }
            if (g_path[0] && !g_dirty && !run_print(g_path)) str_copy(g_status, "인쇄 앱을 열지 못했습니다.", sizeof(g_status));
            break;
        case ID_LANG: JG_ImeToggle(); break;
    }
}

static void key(int vk)
{
    int ctrl = key_down(VK_CONTROL), shift = key_down(VK_SHIFT);
    if (ctrl)
    {
        switch (vk)
        {
            case 'N': command(ID_NEW); break;
            case 'O': command(ID_OPEN); break;
            case 'S': command(shift ? ID_SAVEAS : ID_SAVE); break;
            case 'Z': command(shift ? ID_REDO : ID_UNDO); break;
            case 'Y': command(ID_REDO); break;
            case 'F': command(ID_FIND); break;
            case 'G': command(0); g_bar = BAR_GOTO; g_queryLen = 0; g_query[0] = 0; break;
            case 'A': go(text_len(), 0); g_anchor = 0; break;
            case 'C': copy_selection(0); return;
            case 'X': command(0); if (can_edit()) copy_selection(1); break;
            case 'V': command(0); paste(); break;
            case VK_JGHOME: go(0, shift); break;
            case VK_JGEND: go(text_len(), shift); break;
            default: return;
        }
        show_cursor();
        return;
    }
    if (g_bar)
    {
        if (vk == VK_ESCAPE) { jg_ime_commit(&g_ime); g_bar = BAR_NONE; return; }
        if (vk == VK_BACK) { jg_ime_backspace(&g_ime, g_query, sizeof(g_query), &g_queryLen); return; }
        if (vk == VK_RETURN)
        {
            jg_ime_commit(&g_ime);
            if (g_bar == BAR_FIND) find_next(); else { goto_line(); g_bar = BAR_NONE; }
            show_cursor();
            return;
        }
    }
    switch (vk)
    {
        case VK_LEFT: go(prev_char(g_cur), shift); break;
        case VK_RIGHT: go(g_cur < text_len() ? g_cur + char_len(g_cur) : g_cur, shift); break;
        case VK_UP: vertical(-1, shift); break;
        case VK_DOWN: vertical(1, shift); break;
        case VK_JGPGUP: vertical(-rows() + 1, shift); break;
        case VK_JGPGDN: vertical(rows() - 1, shift); break;
        case VK_JGHOME: go(line_start(g_cur), shift); break;
        case VK_JGEND: go(line_end(g_cur), shift); break;
        case VK_F3: find_next(); break;
        case VK_BACK: backspace(); break;
        case VK_DELETE:
            jg_ime_commit(&g_ime);
            if (g_anchor < 0 || g_anchor == g_cur)
            {
                if (g_cur >= text_len() || !can_edit()) break;
                replace(g_cur, char_len(g_cur), "", 0, 1);
            }
            else insert_text("", 0);
            break;
        case VK_RETURN: jg_ime_commit(&g_ime); insert_text("\n", 1); break;
        case VK_TAB: jg_ime_commit(&g_ime); insert_text("\t", 1); break;
        default: return;
    }
    show_cursor();
}

static LRESULT edit_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    static int drag;
    int x = LP_X(lp), y = LP_Y(lp);
    switch (msg)
    {
        case WM_PAINT: if (g_buf) draw(); cv_present(w); return 0;
        case WM_LBUTTONDOWN:
        {
            int id = button_hit(g_buttons, COUNT(g_buttons), x, y);
            if (id) { command(id); show_cursor(); }
            else if (y >= TEXT_Y && y < area_bottom())
            {
                go(point_to_pos(x, y), key_down(VK_SHIFT));
                if (g_anchor < 0) g_anchor = g_cur;
                drag = 1;
            }
            redraw();
            return 0;
        }
        case WM_MOUSEMOVE:
            if (!(wp & MK_LBUTTON)) drag = 0;
            if (drag)
            {
                move_to(point_to_pos(x, y));
                if (y < TEXT_Y || y >= area_bottom()) show_cursor();
                redraw();
            }
            return 0;
        case WM_LBUTTONUP: drag = 0; return 0;
        case WM_MOUSEWHEEL: scroll_to_line(g_topLine + (WP_WHEEL(wp) > 0 ? -3 : 3)); redraw(); return 0;
        case WM_KEYDOWN: key((int)wp); redraw(); return 0;
        case WM_CHAR:
            if (key_down(VK_CONTROL)) return 0;
            if (g_bar) jg_ime_input_char(&g_ime, g_query, sizeof(g_query), &g_queryLen, (int)wp, g_bar == BAR_FIND && JG_ImeIsKorean());
            else { type_char((int)wp); show_cursor(); }
            redraw();
            return 0;
        case WM_CLOSE:
            if (!confirm_discard()) return 0;
            break;
        case WM_DESTROY:
            undo_clear();
            if (g_buf) free(g_buf);
            g_buf = 0;
            cv_free();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcA(w, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    char path[PATH_CAP];
    build_table();
    jg_ime_commit(&g_ime);
    if (!reserve(1024)) ExitProcess(1);
    app_run(edit_proc, "JGEdit", "JG Edit", WIN_W, WIN_H);
    app_resizable();
    new_text();
    if (arg_path(path, sizeof(path))) open_file(path);
    app_loop();
}
