/* hexedit.c - hex viewer and editor for JG OS (files up to 32 MB, overwrite only). */
#include "jgapp.h"

#define WIN_W 724
#define WIN_H 540
#define MAX_FILE (32U * 1024 * 1024)
#define TOP_Y 66
#define ROW_H 18
#define HEX_X 100
#define ASC_X 500
#define UNDO_MAX 1024

enum { ID_OPEN = 1, ID_SAVE, ID_SAVEAS, ID_UNDO, ID_FIND, ID_GOTO };
enum { BAR_NONE, BAR_FIND, BAR_GOTO };

typedef struct { DWORD pos; BYTE old; } CHANGE;

static BYTE* g_data;
static DWORD g_size, g_pos, g_topRow;
static int g_low, g_ascii, g_dirty;     /* g_low: the second digit of the byte is next */
static char g_path[PATH_CAP], g_status[96] = "파일을 여세요.";
static CHANGE g_undo[UNDO_MAX];
static DWORD g_undoCount;               /* counts all changes; the last UNDO_MAX are kept */
static DWORD g_undoKept;
static int g_bar, g_queryLen;
static char g_query[64];

static const BUTTON g_buttons[] = {
    {8, 7, 60, 26, ID_OPEN, "열기"}, {72, 7, 60, 26, ID_SAVE, "저장"}, {136, 7, 104, 26, ID_SAVEAS, "새 이름 저장"},
    {252, 7, 76, 26, ID_UNDO, "되돌리기"}, {340, 7, 60, 26, ID_FIND, "찾기"}, {404, 7, 60, 26, ID_GOTO, "이동"}
};
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

static DWORD rows(void) { return (DWORD)(g_h - TOP_Y - (g_bar ? 56 : 28)) / ROW_H; }

static void say(const char* s) { str_copy(g_status, s, sizeof(g_status)); }

static int hex_value(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c = low((char)c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static void show_cursor(void)
{
    if (!cv_ensure()) return;
    DWORD row = g_pos / 16, r = rows();
    if (row < g_topRow) g_topRow = row;
    if (row >= g_topRow + r) g_topRow = row - r + 1;
}

static void go(DWORD pos)
{
    if (!g_size) return;
    g_pos = pos < g_size ? pos : g_size - 1;
    g_low = 0;
    show_cursor();
}

static void set_byte(BYTE v)
{
    if (g_data[g_pos] == v) return;
    g_undo[g_undoCount % UNDO_MAX].pos = g_pos;
    g_undo[g_undoCount % UNDO_MAX].old = g_data[g_pos];
    ++g_undoCount;
    if (g_undoKept < UNDO_MAX) ++g_undoKept;
    g_data[g_pos] = v;
    g_dirty = 1;
}

static void undo(void)
{
    if (!g_undoKept) { say("되돌릴 내용이 없습니다."); return; }
    --g_undoCount; --g_undoKept;
    const CHANGE* c = &g_undo[g_undoCount % UNDO_MAX];
    g_data[c->pos] = c->old;
    go(c->pos);
}

static int confirm_discard(void)
{
    return !g_dirty || MessageBoxA(g_win, "바뀐 내용이 있습니다.\n저장하지 않고 계속할까요?", "Hex Editor", MB_YESNO) == IDYES;
}

static void set_title(void)
{
    char t[PATH_CAP + 32];
    snprintf(t, sizeof(t), "%s - Hex Editor", base_name(g_path));
    SetWindowTextA(g_win, t);
}

static void open_file(const char* path)
{
    DWORD size;
    BYTE* d = file_load(path, MAX_FILE, &size);
    if (!d || !size)
    {
        if (d) free(d);
        say("열 수 없습니다 (없음, 빈 파일, 32 MB 초과).");
        return;
    }
    if (g_data) free(g_data);
    g_data = d; g_size = size;
    g_pos = g_topRow = 0;
    g_low = g_dirty = 0;
    g_undoCount = g_undoKept = 0;
    str_copy(g_path, path, sizeof(g_path));
    snprintf(g_status, sizeof(g_status), "열었습니다 (%u 바이트)", size);
    set_title();
}

static void save_file(const char* path)
{
    if (!file_save(path, g_data, g_size)) { say("저장하지 못했습니다. 디스크를 확인하세요."); return; }
    if (path != g_path) str_copy(g_path, path, sizeof(g_path));
    g_dirty = 0;
    snprintf(g_status, sizeof(g_status), "저장했습니다 (%u 바이트)", g_size);
    set_title();
}

static void save_as(void)
{
    char path[PATH_CAP];
    str_copy(path, g_path, sizeof(path));
    if (!ask_path(path, "Save file as", 1)) return;
    if (file_exists(path) && MessageBoxA(g_win, "같은 이름의 파일이 있습니다.\n덮어쓸까요?", "Hex Editor", MB_YESNO) != IDYES) return;
    save_file(path);
}

/* "4D 5A 90" searches bytes; "text" in quotes, or anything that is not hex, searches text */
static int parse_query(BYTE* out)
{
    int n = 0, high = -1, hex = g_queryLen > 0;
    for (int i = 0; i < g_queryLen && hex; ++i)
    {
        int v = hex_value(g_query[i]);
        if (g_query[i] == ' ' && high < 0) continue;
        if (v < 0) hex = 0;
        else if (high < 0) high = v;
        else { out[n++] = (BYTE)(high << 4 | v); high = -1; }
    }
    if (hex && high < 0 && n) return n;
    int from = g_query[0] == '"', to = g_queryLen;
    if (from && to > 1 && g_query[to - 1] == '"') --to;
    for (n = 0; from < to; ++from) out[n++] = (BYTE)g_query[from];
    return n;
}

static void find_next(void)
{
    BYTE q[sizeof(g_query)];
    int n = parse_query(q);
    if (!n || (DWORD)n > g_size) { say("찾지 못했습니다."); return; }
    DWORD last = g_size - (DWORD)n, p = g_pos;
    /* Every offset once, starting behind the cursor and wrapping around */
    for (DWORD i = 0; i <= last; ++i)
    {
        p = p >= last ? 0 : p + 1;
        if (g_data[p] == q[0] && !memcmp(g_data + p, q, (unsigned)n))
        {
            go(p);
            snprintf(g_status, sizeof(g_status), "%08X 에서 찾았습니다.", p);
            return;
        }
    }
    say("찾지 못했습니다.");
}

static void goto_offset(void)
{
    QWORD v = 0;
    int digits = 0;
    for (int i = 0; i < g_queryLen; ++i)
    {
        int h = hex_value(g_query[i]);
        if (h < 0) { if (low(g_query[i]) == 'x' || g_query[i] == ' ') continue; digits = 0; break; }
        if (v < 0x100000000ULL) v = v << 4 | (unsigned)h;
        ++digits;
    }
    if (!digits || v >= g_size) { say("파일 밖의 위치입니다. 16진수로 입력하세요."); return; }
    go((DWORD)v);
}

static void draw(void)
{
    char s[128];
    if (!cv_ensure()) return;
    cv_fill(0, 0, g_w, g_h, COL_BG);
    for (int i = 0; i < COUNT(g_buttons); ++i) cv_button(&g_buttons[i], 0);
    int bottom = g_h - (g_bar ? 56 : 28);
    cv_box(6, 40, g_w - 12, bottom - 42, COL_PANEL, COL_BORDER);
    for (int i = 0; i < 16; ++i)
    {
        snprintf(s, sizeof(s), "%02X", i);
        cv_text(HEX_X + i * 24 + (i > 7 ? 8 : 0), 45, COL_MUTED, s);
    }
    for (DWORD r = 0; r < rows(); ++r)
    {
        DWORD row = g_topRow + r, base = row * 16;
        if (!g_data || base >= g_size) break;
        int y = TOP_Y + (int)r * ROW_H;
        snprintf(s, sizeof(s), "%08X", base);
        cv_text(16, y, row == g_pos / 16 ? COL_ACCENT : COL_MUTED, s);
        for (int i = 0; i < 16 && base + (DWORD)i < g_size; ++i)
        {
            BYTE v = g_data[base + (DWORD)i];
            int x = HEX_X + i * 24 + (i > 7 ? 8 : 0);
            char c = v >= 0x20 && v < 0x7F ? (char)v : '.';
            if (base + (DWORD)i == g_pos)
            {
                cv_fill(x - 2, y - 1, 20, ROW_H, g_ascii ? COL_BORDER : COL_SELECT);
                cv_fill(ASC_X + i * 10, y - 1, 10, ROW_H, g_ascii ? COL_SELECT : COL_BORDER);
                if (!g_ascii) cv_fill(x + g_low * 8, y + 15, 8, 2, COL_ACCENT);
            }
            snprintf(s, sizeof(s), "%02X", v);
            cv_textn(x, y, v ? COL_TEXT : COL_BORDER, s, 2);
            cv_textn(ASC_X + 1 + i * 10, y, c == '.' ? COL_MUTED : COL_TEXT, &c, 1);
        }
    }
    if (g_bar)
    {
        cv_box(6, bottom, g_w - 12, 26, COL_WHITE, COL_BORDER);
        cv_text(14, bottom + 5, COL_ACCENT, g_bar == BAR_FIND ? "찾기:" : "위치:");
        cv_textn(64, bottom + 5, COL_TEXT, g_query, g_queryLen);
        cv_fill(64 + g_queryLen * 8, bottom + 4, 2, 18, COL_ACCENT);
        if (!g_queryLen) cv_text(76, bottom + 5, COL_MUTED, g_bar == BAR_FIND ? "4D 5A 또는 글자, 다음 찾기는 F3" : "16진수 위치, 예: 1F0");
    }
    cv_text_fit(12, g_h - 22, 400, COL_MUTED, g_status);
    if (g_size)
    {
        BYTE v = g_data[g_pos];
        snprintf(s, sizeof(s), "%s%08X / %08X  값 %u", g_dirty ? "* " : "", g_pos, g_size, v);
        cv_text(g_w - 14 - text_width(s, (int)strlen(s)), g_h - 22, COL_MUTED, s);
    }
}

static void open_bar(int bar) { g_bar = g_bar == bar ? BAR_NONE : bar; g_queryLen = 0; g_query[0] = 0; }

static void command(int id)
{
    char path[PATH_CAP] = "";
    if (id == ID_OPEN) { if (confirm_discard() && ask_path(path, "Open any file", 0)) open_file(path); return; }
    if (!g_data) return;
    switch (id)
    {
        case ID_SAVE: if (g_dirty) save_file(g_path); break;
        case ID_SAVEAS: save_as(); break;
        case ID_UNDO: undo(); break;
        case ID_FIND: open_bar(BAR_FIND); break;
        case ID_GOTO: open_bar(BAR_GOTO); break;
    }
}

static void key(int vk)
{
    if (key_down(VK_CONTROL))
    {
        switch (vk)
        {
            case 'O': command(ID_OPEN); break;
            case 'S': command(key_down(VK_SHIFT) ? ID_SAVEAS : ID_SAVE); break;
            case 'Z': command(ID_UNDO); break;
            case 'F': command(ID_FIND); break;
            case 'G': command(ID_GOTO); break;
            case VK_JGHOME: go(0); break;
            case VK_JGEND: if (g_size) go(g_size - 1); break;
        }
        return;
    }
    if (!g_data) return;
    if (g_bar)
    {
        if (vk == VK_ESCAPE) { g_bar = BAR_NONE; return; }
        if (vk == VK_BACK) { if (g_queryLen) g_query[--g_queryLen] = 0; return; }
        if (vk == VK_RETURN) { if (g_bar == BAR_FIND) find_next(); else { goto_offset(); g_bar = BAR_NONE; } return; }
    }
    DWORD page = rows() * 16;
    switch (vk)
    {
        case VK_LEFT: case VK_BACK: if (g_pos) go(g_pos - 1); break;
        case VK_RIGHT: go(g_pos + 1); break;
        case VK_UP: if (g_pos >= 16) go(g_pos - 16); break;
        case VK_DOWN: if (g_size - g_pos > 16) go(g_pos + 16); break;
        case VK_JGPGUP: go(g_pos >= page ? g_pos - page : g_pos % 16); break;
        case VK_JGPGDN: go(g_size - g_pos > page ? g_pos + page : g_size - 1); break;
        case VK_JGHOME: go(g_pos & ~15U); break;
        case VK_JGEND: go(g_pos | 15U); break;
        case VK_TAB: g_ascii = !g_ascii; g_low = 0; break;
        case VK_F3: if (g_queryLen) find_next(); break;
    }
}

static void type_char(int ch)
{
    if (!g_data || key_down(VK_CONTROL)) return;
    if (g_bar)
    {
        if (g_queryLen < (int)sizeof(g_query) - 1) { g_query[g_queryLen++] = (char)ch; g_query[g_queryLen] = 0; }
        return;
    }
    if (g_ascii) { set_byte((BYTE)ch); go(g_pos + 1); return; }
    int v = hex_value(ch);
    if (v < 0) return;
    if (!g_low) { set_byte((BYTE)(v << 4 | (g_data[g_pos] & 15))); g_low = 1; }
    else { set_byte((BYTE)((g_data[g_pos] & 0xF0) | v)); go(g_pos + 1); }
}

static void click(int x, int y)
{
    int id = button_hit(g_buttons, COUNT(g_buttons), x, y);
    if (id) { command(id); return; }
    if (!g_data || y < TOP_Y || (DWORD)(y - TOP_Y) / ROW_H >= rows()) return;
    int i, ascii = x >= ASC_X;
    if (ascii) i = (x - ASC_X) / 10;
    else { int k = x - HEX_X + 4; if (k >= 8 * 24 + 8) k -= 8; i = k < 0 ? -1 : k / 24; }
    DWORD p = (g_topRow + (DWORD)(y - TOP_Y) / ROW_H) * 16 + (DWORD)i;
    if (i < 0 || i > 15 || p >= g_size) return;
    g_ascii = ascii;
    go(p);
}

static LRESULT hex_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_PAINT: draw(); cv_present(w); return 0;
        case WM_LBUTTONDOWN: click(LP_X(lp), LP_Y(lp)); redraw(); return 0;
        case WM_MOUSEWHEEL:
            if (WP_WHEEL(wp) > 0) g_topRow = g_topRow > 3 ? g_topRow - 3 : 0;
            else if (g_size && g_topRow + 3 <= (g_size - 1) / 16) g_topRow += 3;
            redraw();
            return 0;
        case WM_KEYDOWN: key((int)wp); redraw(); return 0;
        case WM_CHAR: type_char((int)wp); redraw(); return 0;
        case WM_CLOSE: if (!confirm_discard()) return 0; break;
        case WM_DESTROY:
            if (g_data) free(g_data);
            g_data = 0; g_size = 0;
            cv_free();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcA(w, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    char path[PATH_CAP];
    app_run(hex_proc, "JGHexEdit", "Hex Editor", WIN_W, WIN_H);
    app_resizable();
    cv_ensure();
    if (arg_path(path, sizeof(path))) open_file(path);
    app_loop();
}
