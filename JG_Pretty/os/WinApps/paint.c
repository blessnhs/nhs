/*
 * paint.c - draws pictures and writes on them: pen, lines, shapes, filling, Korean text, cutting, taking back.
 * Opens PNG, JPEG, GIF and BMP and saves PNG or BMP. The drawing itself is in paint_core.h.
 */
#include "utf8_euckr.h"
#include "jgapp.h"
#include "jgfield.h"
#include "textmask.h"
#include "img_decode.h"
DLLIMP void* calloc(QWORD n, QWORD size);
#include "paint_core.h"

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define WIN_W  1040
#define WIN_H  720
#define SIDE_W 92
#define TOP_H  78
#define STAT_H 24
#define BAR    12                                       /* width of the scroll bars */
#define FILE_MAX_ (128U << 20)

enum { T_PEN, T_ERASE, T_LINE, T_RECT, T_BOX, T_OVAL, T_DISC, T_FILL, T_TEXT, T_PICK, T_CROP, T_COUNT };
static const char* const g_toolName[T_COUNT] = {"펜", "지우개", "직선", "사각형", "채운 네모", "원", "채운 원", "채우기", "글자", "색 뽑기", "자르기"};
static const int g_sizes[6] = {1, 2, 4, 8, 16, 32};
static const DWORD g_pal[20] = {0x000000, 0x7F7F7F, 0x880015, 0xED1C24, 0xFF7F27, 0xFFF200, 0x22B14C, 0x00A2E8, 0x3F48CC, 0xA349A4,
                                0xFFFFFF, 0xC3C3C3, 0xB97A57, 0xFFAEC9, 0xFFC90E, 0xEFE4B0, 0xB5E61D, 0x99D9EA, 0x7092BE, 0xC8BFE7};
static const int g_newSize[6][2] = {{640, 480}, {800, 600}, {1024, 768}, {1280, 720}, {1920, 1080}, {1080, 1080}};

static int    g_tool, g_size = 2, g_zoom = 1, g_ox, g_oy;    /* zoom: pixels of the screen for one of the picture; negative: the other way round */
static DWORD  g_col;
static char   g_path[PATH_CAP], g_status[160];
static int    g_changed, g_drag, g_dragBar, g_x0, g_y0, g_x1, g_y1, g_newOpen, g_typing, g_tx, g_ty;
static FIELD  g_text;
static DWORD* g_view; static int g_viewW, g_viewH;

/* ---------------------------------------------------------------- the view */
static int area_w(void) { return g_w - SIDE_W - BAR; }
static int area_h(void) { return g_h - TOP_H - STAT_H - BAR; }
static int to_screen(int n) { return g_zoom > 0 ? n * g_zoom : n / -g_zoom; }
static int to_pic(int n) { return g_zoom > 0 ? n / g_zoom : n * -g_zoom; }

static void view_limit(void)
{
    int mx = p_w - to_pic(area_w()), my = p_h - to_pic(area_h());
    if (g_ox > mx) g_ox = mx;
    if (g_oy > my) g_oy = my;
    if (g_ox < 0) g_ox = 0;
    if (g_oy < 0) g_oy = 0;
}

static void view_draw(void)
{
    int w = area_w(), h = area_h(), pw = p_min(w, to_screen(p_w - g_ox)), ph = p_min(h, to_screen(p_h - g_oy));
    if (w <= 0 || h <= 0) return;
    if (w != g_viewW || h != g_viewH)
    {
        if (g_view) free(g_view);
        g_view = (DWORD*)malloc((QWORD)w * (QWORD)h * 4);
        g_viewW = w; g_viewH = h;
    }
    if (!g_view) { g_viewW = 0; return; }
    for (int y = 0; y < h; ++y)
    {
        DWORD* d = g_view + (QWORD)y * (QWORD)w;
        const DWORD* s = y < ph ? p_px + (QWORD)(g_oy + to_pic(y)) * (QWORD)p_w + g_ox : 0;
        int x = 0;
        if (s && g_zoom == 1) { memcpy(d, s, (QWORD)pw * 4); x = pw; }
        else if (s) for (; x < pw; ++x) d[x] = s[to_pic(x)];
        for (; x < w; ++x) d[x] = 0x9AA5B4;
    }
    BMPINFO f = {sizeof(BMPINFO), w, -h, 1, 32, 0, 0, 0, 0, 0, 0};
    StretchDIBits(g_dc, SIDE_W, TOP_H, w, h, 0, 0, w, h, g_view, &f, 0, SRCCOPY);
    if (g_drag && g_tool == T_CROP)
    {
        int x1 = g_x0, x2 = g_x1, y1 = g_y0, y2 = g_y1;
        p_order(&x1, &x2); p_order(&y1, &y2);
        x1 = p_max(SIDE_W, SIDE_W + to_screen(x1 - g_ox)); y1 = p_max(TOP_H, TOP_H + to_screen(y1 - g_oy));
        x2 = p_min(SIDE_W + w, SIDE_W + to_screen(x2 + 1 - g_ox)); y2 = p_min(TOP_H + h, TOP_H + to_screen(y2 + 1 - g_oy));
        if (x2 > x1 && y2 > y1)
        {
            cv_fill(x1, y1, x2 - x1, 2, COL_ACCENT); cv_fill(x1, y2 - 2, x2 - x1, 2, COL_ACCENT);
            cv_fill(x1, y1, 2, y2 - y1, COL_ACCENT); cv_fill(x2 - 2, y1, 2, y2 - y1, COL_ACCENT);
        }
    }
    /* scroll bars */
    int vw = to_pic(w), vh = to_pic(h);
    cv_fill(SIDE_W, TOP_H + h, w + BAR, BAR, COL_BG); cv_fill(SIDE_W + w, TOP_H, BAR, h, COL_BG);
    if (vw < p_w) cv_fill(SIDE_W + (int)((long long)w * g_ox / p_w), TOP_H + h + 2, (int)((long long)w * vw / p_w), BAR - 4, COL_MUTED);
    if (vh < p_h) cv_fill(SIDE_W + w + 2, TOP_H + (int)((long long)h * g_oy / p_h), BAR - 4, (int)((long long)h * vh / p_h), COL_MUTED);
}

/* ------------------------------------------------------------------- files */
static void finish_text(int keep);

static int may_lose(void)
{
    return !g_changed || MessageBoxA(g_win, "저장하지 않은 그림이 있습니다. 버릴까요?", "그림판", MB_YESNO) == IDYES;
}

static void fresh(const char* path) { str_copy(g_path, path, sizeof(g_path)); g_changed = 0; g_ox = g_oy = 0; g_zoom = 1; }

static void open_file(const char* path)
{
    DWORD n;
    int w = 0, h = 0;
    img_u8* px = 0;
    const char* kind = 0;
    BYTE* b = file_load(path, FILE_MAX_, &n);
    int ok = b && img_decode_any(b, n, PIC_MAX, COL_WHITE, &w, &h, &px, &kind) && px;
    if (b) free(b);
    if (!ok) { snprintf(g_status, sizeof(g_status), "열 수 없습니다. PNG, JPEG, GIF, BMP 그림(%d x %d까지)만 됩니다.", PIC_MAX, PIC_MAX); return; }
    DWORD* d = (DWORD*)px;
    for (QWORD i = 0; i < (QWORD)w * (QWORD)h; ++i) d[i] &= 0xFFFFFF;
    if (!p_replace(d, w, h, 0)) { free(px); str_copy(g_status, "메모리가 부족합니다.", sizeof(g_status)); return; }
    fresh(path);
    while (to_screen(p_w) > area_w() || to_screen(p_h) > area_h()) { if (g_zoom == -4) break; g_zoom = g_zoom == 1 ? -2 : g_zoom - 1; }
    g_status[0] = 0;
}

static int save_file(int as)
{
    char path[PATH_CAP];
    DWORD n = 0;
    finish_text(1);
    str_copy(path, g_path, sizeof(path));
    int bmp = ends_with(path, ".bmp");
    if (as || !path[0] || (!bmp && !ends_with(path, ".png")))
    {
        char* dot = 0;
        for (char* p = path; *p; ++p) dot = *p == '.' ? p : *p == '/' || *p == '\\' ? 0 : dot;
        if (dot && !bmp) *dot = 0;
        if (!path[0]) str_copy(path, "그림.png", sizeof(path));
        else if (!bmp) str_copy(path + strlen(path), ".png", (int)(sizeof(path) - strlen(path)));
        if (!ask_path(path, "그림 저장 (.png 또는 .bmp)", 1)) return 0;
        bmp = ends_with(path, ".bmp");
        if (!bmp && !ends_with(path, ".png"))
        {
            if (strlen(path) + 5 > sizeof(path)) { str_copy(g_status, "이름이 너무 깁니다.", sizeof(g_status)); return 0; }
            str_copy(path + strlen(path), ".png", 5);
        }
        if (file_exists(path) && MessageBoxA(g_win, "같은 이름의 파일이 있습니다. 바꿀까요?", "그림판", MB_YESNO) != IDYES) return 0;
    }
    BYTE* b = bmp ? bmp_write(p_px, p_w, p_h, &n) : png_write(p_px, p_w, p_h, &n);
    int ok = b && file_save(path, b, n);
    if (b) free(b);
    if (!ok) { str_copy(g_status, b ? "저장하지 못했습니다. 디스크를 확인하세요." : "메모리가 부족합니다.", sizeof(g_status)); return 0; }
    str_copy(g_path, path, sizeof(g_path));
    g_changed = 0;
    snprintf(g_status, sizeof(g_status), "저장했습니다 (%u KB).", (n + 1023) / 1024);
    return 1;
}

/* ----------------------------------------------------------------- drawing */
static void step_done(void)
{
    if (!p_dirty.w) return;
    g_changed = 1;
    if (!p_done()) str_copy(g_status, "메모리가 부족해 여기까지는 되돌릴 수 없습니다.", sizeof(g_status));
}

static void draw_text(void)
{
    int w;
    p_reset();
    const DWORD* m = text_mask(g_text.s, g_text.len, &w);
    if (m && w) p_text(g_tx, g_ty, m, MASK_W, w, 16, g_size + 1, g_col);
}

static void finish_text(int keep)
{
    if (!g_typing) return;
    g_typing = 0;
    fd_commit(&g_text);
    if (keep) { draw_text(); step_done(); } else p_reset();
}

static void shape(void)
{
    int s = g_sizes[g_size], x = g_x1, y = g_y1;
    if (key_down(VK_SHIFT) && g_tool != T_LINE)         /* a square or a circle */
    {
        int dx = x - g_x0, dy = y - g_y0, n = p_max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy);
        x = g_x0 + (dx < 0 ? -n : n); y = g_y0 + (dy < 0 ? -n : n);
    }
    else if (key_down(VK_SHIFT)) { int dx = x - g_x0, dy = y - g_y0; if ((dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy)) y = g_y0; else x = g_x0; }
    p_reset();
    if (g_tool == T_LINE) p_line(g_x0, g_y0, x, y, s, g_col);
    else if (g_tool == T_RECT || g_tool == T_BOX) p_rect(g_x0, g_y0, x, y, s, g_tool == T_BOX, g_col);
    else if (g_tool == T_OVAL || g_tool == T_DISC) p_ellipse(g_x0, g_y0, x, y, s, g_tool == T_DISC, g_col);
}

static void pic_down(int x, int y)
{
    g_status[0] = 0;
    if (g_typing) { finish_text(1); if (g_tool != T_TEXT) return; }
    g_x0 = g_x1 = x; g_y0 = g_y1 = y;
    if (g_tool == T_FILL)
    {
        if (!p_flood(x, y, g_col)) { p_reset(); str_copy(g_status, "메모리가 부족합니다.", sizeof(g_status)); }
        step_done();
    }
    else if (g_tool == T_PICK) { if (x >= 0 && y >= 0 && x < p_w && y < p_h) g_col = p_px[(QWORD)y * (QWORD)p_w + (QWORD)x]; }
    else if (g_tool == T_TEXT)
    {
        g_typing = 1; g_tx = x; g_ty = y - 8 * (g_size + 1);
        fd_set(&g_text, "");
        str_copy(g_status, "글자를 입력하고 Enter를 누르세요. Esc는 취소입니다.", sizeof(g_status));
    }
    else
    {
        g_drag = 1;
        if (g_tool <= T_ERASE) p_dot(x, y, g_sizes[g_size] * (g_tool == T_ERASE ? 2 : 1), g_tool == T_ERASE ? 0xFFFFFF : g_col);
        else if (g_tool != T_CROP) shape();
    }
}

static void pic_move(int x, int y)
{
    if (g_tool <= T_ERASE) p_line(g_x1, g_y1, x, y, g_sizes[g_size] * (g_tool == T_ERASE ? 2 : 1), g_tool == T_ERASE ? 0xFFFFFF : g_col);
    g_x1 = x; g_y1 = y;
    if (g_tool > T_ERASE && g_tool != T_CROP) shape();
}

static void pic_up(void)
{
    g_drag = 0;
    if (g_tool != T_CROP) { step_done(); return; }
    if (g_x0 == g_x1 || g_y0 == g_y1) return;
    if (!p_crop(g_x0, g_y0, g_x1, g_y1)) str_copy(g_status, "메모리가 부족합니다.", sizeof(g_status));
    else g_changed = 1;
    view_limit();
}

/* ----------------------------------------------------------------- buttons */
enum { B_NEW = 1, B_OPEN, B_SAVE, B_SAVEAS, B_UNDO, B_REDO, B_TURN, B_LESS, B_MORE, B_TOOL = 20, B_SIZE = 40, B_COLOR = 50, B_NEWSIZE = 80 };
static const char* const g_sizeName[6] = {"1", "2", "4", "8", "16", "32"};

static int buttons(BUTTON* b)
{
    static const char* const top[9] = {"새 그림", "열기", "저장", "다른 이름으로", "되돌리기", "다시 하기", "90도 돌리기", "-", "+"};
    static const int width[9] = {76, 56, 56, 120, 84, 84, 104, 30, 30};
    int n = 0, x = 8;
    for (int i = 0; i < 9; ++i) { if (i == 8) x += 56; b[n++] = (BUTTON){x, 6, width[i], 28, i + 1, top[i]}; x += width[i] + 6; }
    for (int i = 0; i < T_COUNT; ++i) b[n++] = (BUTTON){6, TOP_H + i * 30, SIDE_W - 14, 26, B_TOOL + i, g_toolName[i]};
    for (int i = 0; i < 6; ++i) b[n++] = (BUTTON){6 + i % 2 * 40, TOP_H + T_COUNT * 30 + 34 + i / 2 * 30, 36, 26, B_SIZE + i, g_sizeName[i]};
    for (int i = 0; i < 20; ++i) b[n++] = (BUTTON){56 + i * 28, 42, 24, 26, B_COLOR + i, ""};
    return n;
}

static BUTTON new_box(int i)
{
    static char name[6][16];
    snprintf(name[i], sizeof(name[i]), "%d x %d", g_newSize[i][0], g_newSize[i][1]);
    return (BUTTON){8 + i % 2 * 130, 40 + i / 2 * 34, 124, 28, B_NEWSIZE + i, name[i]};
}

#define MIX_X (56 + 20 * 28 + 12)                       /* three bars for red, green and blue */
static int mix_w(void) { int w = (g_w - MIX_X - 20) / 3; return w > 100 ? 100 : w; }

static DWORD to_ref(DWORD c) { return RGB_W32(c >> 16 & 255, c >> 8 & 255, c & 255); }

static void draw(void)
{
    BUTTON b[64];
    char s[PATH_CAP + 100];
    if (!cv_ensure()) return;
    view_limit();
    cv_fill(0, 0, g_w, TOP_H, COL_BG); cv_fill(0, TOP_H, SIDE_W, g_h - TOP_H, COL_BG); cv_fill(0, g_h - STAT_H, g_w, STAT_H, COL_BG);
    int n = buttons(b);
    for (int i = 0; i < n; ++i)
    {
        int id = b[i].id;
        if (id >= B_COLOR) { cv_box(b[i].x, b[i].y, b[i].w, b[i].h, to_ref(g_pal[id - B_COLOR]), g_pal[id - B_COLOR] == g_col ? COL_ACCENT : COL_BORDER); continue; }
        cv_button(&b[i], id == B_TOOL + g_tool || id == B_SIZE + g_size);
        if ((id == B_UNDO && !p_at) || (id == B_REDO && p_at == p_steps))
        { cv_box(b[i].x, b[i].y, b[i].w, b[i].h, COL_BG, COL_BORDER); cv_center(b[i].x, b[i].y, b[i].w, b[i].h, COL_MUTED, b[i].label); }
    }
    snprintf(s, sizeof(s), "%d%%", g_zoom > 0 ? g_zoom * 100 : 100 / -g_zoom);
    cv_center(b[7].x + 30, 6, 62, 28, COL_TEXT, s);
    cv_box(8, 40, 40, 30, to_ref(g_col), COL_TEXT);
    for (int i = 0; i < 3 && mix_w() > 20; ++i)
    {
        int x = MIX_X + i * (mix_w() + 4), v = (int)(g_col >> (16 - 8 * i) & 255);
        cv_box(x, 46, mix_w(), 18, COL_PANEL, COL_BORDER);
        cv_fill(x + 1, 47, (mix_w() - 2) * v / 255, 16, i == 0 ? COL_DANGER : i == 1 ? COL_GOOD : COL_ACCENT);
    }
    cv_text(8, TOP_H + T_COUNT * 30 + 12, COL_TEXT, g_tool == T_TEXT ? "글자 크기" : "굵기");
    view_draw();
    snprintf(s, sizeof(s), "%s%s   %d x %d", g_changed ? "* " : "", g_path[0] ? base_name(g_path) : "새 그림", p_w, p_h);
    cv_text_fit(10, g_h - 20, g_w / 2 - 20, COL_TEXT, s);
    cv_text_fit(g_w / 2, g_h - 20, g_w / 2 - 10, COL_MUTED, g_status);
    if (g_newOpen)
    {
        cv_box(2, 34, 276, 112, COL_PANEL, COL_ACCENT);
        for (int i = 0; i < 6; ++i) { BUTTON k = new_box(i); cv_button(&k, 0); }
    }
}

/* ------------------------------------------------------------------- input */
static void zoom(int by)
{
    static const int z[7] = {-4, -2, 1, 2, 4, 8, 16};
    int i = 0, cx = g_ox + to_pic(area_w() / 2), cy = g_oy + to_pic(area_h() / 2);
    while (i < 6 && z[i] < g_zoom) ++i;
    i += by;
    if (i < 0 || i > 6) return;
    g_zoom = z[i];
    g_ox = cx - to_pic(area_w() / 2); g_oy = cy - to_pic(area_h() / 2);
    view_limit();
}

static void command(int id)
{
    char path[PATH_CAP] = "";
    g_newOpen = 0;
    finish_text(1);
    if (id == B_NEW) g_newOpen = 1;
    else if (id >= B_NEWSIZE)
    {
        if (!may_lose()) return;
        if (p_new(g_newSize[id - B_NEWSIZE][0], g_newSize[id - B_NEWSIZE][1], 0)) { fresh(""); g_status[0] = 0; }
        else str_copy(g_status, "메모리가 부족합니다.", sizeof(g_status));
    }
    else if (id >= B_COLOR) g_col = g_pal[id - B_COLOR];
    else if (id >= B_SIZE) g_size = id - B_SIZE;
    else if (id >= B_TOOL) g_tool = id - B_TOOL;
    else if (id == B_OPEN) { if (may_lose() && ask_path(path, "그림 열기", 0)) open_file(path); }
    else if (id == B_SAVE || id == B_SAVEAS) save_file(id == B_SAVEAS);
    else if (id == B_UNDO || id == B_REDO) { if (p_undo(id == B_REDO)) g_changed = 1; }
    else if (id == B_TURN) { if (p_turn()) g_changed = 1; else str_copy(g_status, "메모리가 부족합니다.", sizeof(g_status)); }
    else if (id == B_LESS) zoom(-1);
    else if (id == B_MORE) zoom(1);
}

static int bar_drag(int mx, int my)
{
    if (g_dragBar == 1) g_ox = (int)((long long)(mx - SIDE_W) * p_w / p_max(area_w(), 1)) - to_pic(area_w()) / 2;
    else if (g_dragBar == 2) g_oy = (int)((long long)(my - TOP_H) * p_h / p_max(area_h(), 1)) - to_pic(area_h()) / 2;
    else if (g_dragBar >= 3)
    {
        int i = g_dragBar - 3, v = (mx - MIX_X - i * (mix_w() + 4)) * 255 / p_max(mix_w() - 1, 1), at = 16 - 8 * i;
        g_col = (g_col & ~(255U << at)) | (DWORD)(v < 0 ? 0 : v > 255 ? 255 : v) << at;
        if (g_typing) draw_text();
    }
    return g_dragBar;
}

static void mouse_down(int mx, int my)
{
    BUTTON b[64];
    if (g_newOpen)
    {
        for (int i = 0; i < 6; ++i) { BUTTON k = new_box(i); if (in_box(mx, my, k.x, k.y, k.w, k.h)) { command(k.id); return; } }
        g_newOpen = 0;
        return;
    }
    int id = button_hit(b, buttons(b), mx, my);
    if (g_typing && ((id >= B_SIZE && id < B_COLOR) || (id >= B_COLOR && id < B_NEWSIZE)))     /* while typing they change the text */
    {
        if (id >= B_COLOR) g_col = g_pal[id - B_COLOR]; else g_size = id - B_SIZE;
        draw_text();
        return;
    }
    if (id) { command(id); return; }
    for (int i = 0; i < 3; ++i) if (in_box(mx, my, MIX_X + i * (mix_w() + 4), 42, mix_w(), 26)) { g_dragBar = 3 + i; bar_drag(mx, my); return; }
    if (mx < SIDE_W || my < TOP_H || my >= g_h - STAT_H) return;
    mx -= SIDE_W; my -= TOP_H;
    if (my >= area_h()) { g_dragBar = 1; bar_drag(mx + SIDE_W, my); return; }
    if (mx >= area_w()) { g_dragBar = 2; bar_drag(mx, my + TOP_H); return; }
    pic_down(g_ox + to_pic(mx), g_oy + to_pic(my));
}

static void mouse_move(int mx, int my, int pressed)
{
    if (g_dragBar) { if (pressed) bar_drag(mx, my); else g_dragBar = 0; return; }
    if (!g_drag) return;
    if (!pressed) { pic_up(); return; }
    mx -= SIDE_W; my -= TOP_H;
    pic_move(g_ox + (mx < 0 ? -to_pic(-mx) : to_pic(mx)), g_oy + (my < 0 ? -to_pic(-my) : to_pic(my)));
}

static void key(int vk)
{
    if (g_drag) return;
    if (g_typing)
    {
        if (vk == VK_RETURN) finish_text(1);
        else if (vk == VK_ESCAPE) { finish_text(0); g_status[0] = 0; }
        else if (fd_key(&g_text, vk)) draw_text();
        return;
    }
    if (vk == VK_ESCAPE) g_newOpen = 0;
    if (!key_down(VK_CONTROL)) return;
    if (vk == 'Z') command(B_UNDO);
    else if (vk == 'Y') command(B_REDO);
    else if (vk == 'S') command(B_SAVE);
    else if (vk == 'O') command(B_OPEN);
    else if (vk == 'N') command(B_NEW);
}

static LRESULT paint_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_PAINT: draw(); cv_present(w); return 0;
        case WM_LBUTTONDOWN: mouse_down(LP_X(lp), LP_Y(lp)); redraw(); return 0;
        case WM_MOUSEMOVE: if (g_drag || g_dragBar) { mouse_move(LP_X(lp), LP_Y(lp), (wp & MK_LBUTTON) != 0); redraw(); } return 0;
        case WM_LBUTTONUP:
            if (g_drag) { mouse_move(LP_X(lp), LP_Y(lp), 1); pic_up(); redraw(); }
            g_dragBar = 0;
            return 0;
        case WM_MOUSEWHEEL:
        {
            int by = WP_WHEEL(wp) / 120;
            if (key_down(VK_CONTROL)) zoom(by > 0 ? 1 : -1);
            else if (key_down(VK_SHIFT)) g_ox -= by * to_pic(80);
            else g_oy -= by * to_pic(80);
            view_limit();
            redraw();
            return 0;
        }
        case WM_KEYDOWN: key((int)wp); redraw(); return 0;
        case WM_CHAR:
            if (g_typing && !key_down(VK_CONTROL)) { fd_char(&g_text, (int)wp); draw_text(); redraw(); }
            return 0;
        case WM_CLOSE: finish_text(1); if (!may_lose()) return 0; break;
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(w, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    char path[PATH_CAP];
    fd_commit(&g_text);
    app_run(paint_proc, "JGPaint", "Paint", WIN_W, WIN_H);
    app_resizable();
    if (!cv_ensure() || !p_new(900, 560, 0)) ExitProcess(1);
    if (arg_path(path, sizeof(path))) open_file(path);
    app_loop();
}
