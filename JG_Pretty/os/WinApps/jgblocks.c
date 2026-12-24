/*
 * jgblocks.c - JG 블록: 떨어지는 네 칸 블록을 쌓아 줄을 지우는 퍼즐 (PE32+)
 */
#define VIEW_W 468
#define VIEW_H 512
#define GAME_TITLE "JG Blocks"
#include "jg_game.h"

#define COLS   10
#define ROWS   20
#define CELL   24
#define BOARD_X 114
#define BOARD_Y 16
#define SIDE_L  12
#define SIDE_R  366
#define SHIFT_DELAY  11     /* 좌우 키를 누르고 있을 때 반복 시작까지 (x16ms) */
#define SHIFT_REPEAT 3
#define LOCK_DELAY   30
#define LOCK_RESETS  15
#define CLEAR_STEPS  14

enum { READY, PLAY, PAUSED, OVER };

/* 블록: 회전 상자 크기와 네 칸의 (x, y) */
typedef struct { int box; signed char c[4][2]; DWORD rgb; } Shape;
static const Shape kShape[7] = {
    { 4, { {0,1},{1,1},{2,1},{3,1} }, 0xE66A8A },
    { 2, { {0,0},{1,0},{0,1},{1,1} }, 0x4FB8A8 },
    { 3, { {1,0},{0,1},{1,1},{2,1} }, 0xF0A04B },
    { 3, { {1,0},{2,0},{0,1},{1,1} }, 0x7C8CF0 },
    { 3, { {0,0},{1,0},{1,1},{2,1} }, 0xA3C14A },
    { 3, { {0,0},{0,1},{1,1},{2,1} }, 0xD9C7A0 },
    { 3, { {2,0},{0,1},{1,1},{2,1} }, 0xC07AD0 }
};
/* 레벨별 한 칸 낙하 간격 (x16ms) */
static const unsigned char kFall[15] = { 50, 43, 37, 31, 26, 21, 17, 13, 10, 8, 6, 5, 4, 3, 2 };

typedef struct { int kind, rot, x, y; } Piece;

static unsigned char g_board[ROWS][COLS];   /* 0 = 빈칸, 아니면 종류+1 */
static Piece g_cur;
static int g_bag[7], g_bagLeft, g_next[3], g_hold, g_canHold;
static int g_state, g_score, g_best, g_lines, g_level;
static int g_fall, g_lock, g_resets, g_shift, g_shiftDir, g_clear;

static void cell_of(const Piece* p, int i, int* x, int* y)
{
    const Shape* s = &kShape[p->kind];
    int cx = s->c[i][0], cy = s->c[i][1];
    for (int r = 0; r < p->rot; ++r) { int t = cx; cx = s->box - 1 - cy; cy = t; }
    *x = p->x + cx;
    *y = p->y + cy;
}

static int fits(const Piece* p)
{
    for (int i = 0; i < 4; ++i)
    {
        int x, y;
        cell_of(p, i, &x, &y);
        if (x < 0 || x >= COLS || y >= ROWS || (y >= 0 && g_board[y][x])) return 0;
    }
    return 1;
}

static int draw_kind(void)              /* 7종을 섞어 한 번씩 꺼낸다 */
{
    if (!g_bagLeft)
    {
        for (int i = 0; i < 7; ++i) g_bag[i] = i;
        for (int i = 6; i > 0; --i) { int j = random_to(i + 1), t = g_bag[i]; g_bag[i] = g_bag[j]; g_bag[j] = t; }
        g_bagLeft = 7;
    }
    return g_bag[--g_bagLeft];
}

static void game_over(void)
{
    g_state = OVER;
    if (g_score > g_best) { g_best = g_score; score_save(g_best); }
}

static void place(int kind)
{
    g_cur.kind = kind; g_cur.rot = 0;
    g_cur.x = (COLS - kShape[kind].box) / 2;
    g_cur.y = kind == 0 ? -1 : 0;
    g_fall = g_lock = g_resets = 0;
    if (!fits(&g_cur)) game_over();
}

static void spawn(void)
{
    int kind = g_next[0];
    g_next[0] = g_next[1]; g_next[1] = g_next[2]; g_next[2] = draw_kind();
    g_canHold = 1;
    place(kind);
}

static void start(void)
{
    for (int y = 0; y < ROWS; ++y) for (int x = 0; x < COLS; ++x) g_board[y][x] = 0;
    g_score = g_lines = g_clear = g_shiftDir = g_bagLeft = 0;
    g_level = 1; g_hold = -1; g_state = PLAY;
    for (int i = 0; i < 3; ++i) g_next[i] = draw_kind();
    spawn();
}

static int try_move(int dx, int dy, int turn)
{
    Piece p = g_cur;
    p.x += dx; p.y += dy; p.rot = (p.rot + turn) & 3;
    if (!fits(&p)) return 0;
    g_cur = p;
    if (g_lock && g_resets < LOCK_RESETS) { g_lock = 0; ++g_resets; }
    return 1;
}

static void rotate(int turn)
{
    static const signed char kick[8][2] = { {0,0},{-1,0},{1,0},{0,-1},{-1,-1},{1,-1},{-2,0},{2,0} };
    for (int i = 0; i < 8; ++i) if (try_move(kick[i][0], kick[i][1], turn)) return;
}

static int row_full(int y)
{
    for (int x = 0; x < COLS; ++x) if (!g_board[y][x]) return 0;
    return 1;
}

static void lock_piece(void)
{
    int above = 0;
    for (int i = 0; i < 4; ++i)
    {
        int x, y;
        cell_of(&g_cur, i, &x, &y);
        if (y < 0) above = 1; else g_board[y][x] = (unsigned char)(g_cur.kind + 1);
    }
    for (int y = 0; y < ROWS; ++y) if (row_full(y)) g_clear = CLEAR_STEPS;
    if (g_clear) return;
    if (above) game_over(); else spawn();
}

static void remove_rows(void)
{
    static const int points[5] = { 0, 100, 300, 500, 800 };
    int n = 0, to = ROWS - 1;
    for (int y = ROWS - 1; y >= 0; --y)
    {
        if (row_full(y)) { ++n; continue; }
        for (int x = 0; x < COLS; ++x) g_board[to][x] = g_board[y][x];
        --to;
    }
    for (; to >= 0; --to) for (int x = 0; x < COLS; ++x) g_board[to][x] = 0;
    g_score += points[n] * g_level;
    g_lines += n;
    g_level = g_lines / 10 + 1;
    if (g_level > 15) g_level = 15;
}

static void game_init(void)
{
    g_best = score_load();
    start();
    g_state = READY;
}

static void game_key(int vk)
{
    if (g_state == READY || g_state == OVER) { if (vk == VK_RETURN) start(); return; }
    if (vk == 'P' || vk == VK_ESCAPE) { g_state = g_state == PLAY ? PAUSED : PLAY; return; }
    if (g_state != PLAY) return;
    if (vk == VK_LEFT || vk == VK_RIGHT)    /* 줄이 지워지는 중에 눌러도 방향은 기억한다 */
    {
        g_shiftDir = vk == VK_LEFT ? -1 : 1;
        g_shift = 0;
        if (!g_clear) try_move(g_shiftDir, 0, 0);
        return;
    }
    if (g_clear) return;
    if (vk == VK_UP || vk == 'X') rotate(1);
    else if (vk == 'Z') rotate(3);
    else if (vk == ' ')
    {
        while (try_move(0, 1, 0)) g_score += 2;
        lock_piece();
    }
    else if (vk == 'C' && g_canHold)
    {
        int old = g_hold;
        g_hold = g_cur.kind;
        if (old < 0) spawn(); else place(old);
        g_canHold = 0;
    }
}

static void game_step(void)
{
    if (g_state != PLAY) return;
    if (g_clear)
    {
        if (!--g_clear) { remove_rows(); spawn(); }
        return;
    }
    if (g_shiftDir && !g_held[g_shiftDir < 0 ? VK_LEFT : VK_RIGHT])
        g_shiftDir = g_held[VK_LEFT] ? -1 : g_held[VK_RIGHT] ? 1 : 0;
    if (g_shiftDir && ++g_shift >= SHIFT_DELAY)
    {
        try_move(g_shiftDir, 0, 0);
        g_shift = SHIFT_DELAY - SHIFT_REPEAT;
    }

    Piece below = g_cur;
    ++below.y;
    if (!fits(&below))
    {
        g_fall = 0;
        if (++g_lock >= LOCK_DELAY) lock_piece();
        return;
    }
    int interval = kFall[g_level - 1], soft = g_held[VK_DOWN];
    if (soft && interval > 2) interval = 2;
    if (++g_fall >= interval)
    {
        g_fall = 0;
        g_lock = 0;
        ++g_cur.y;
        if (soft) ++g_score;
    }
}

/* ---- 그리기 ---- */
static DWORD mix(DWORD c, int add)
{
    int r = (int)(c >> 16 & 255) + add, g = (int)(c >> 8 & 255) + add, b = (int)(c & 255) + add;
    r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
    return (DWORD)(r << 16 | g << 8 | b);
}

static void tile(int x, int y, int size, DWORD c)
{
    fill(x + 1, y + 1, size - 2, size - 2, c);
    fill(x + 1, y + 1, size - 2, 3, mix(c, 45));
    fill(x + 1, y + size - 4, size - 2, 3, mix(c, -50));
}

static void preview(int kind, int cx, int cy, int dim)
{
    Piece p = { kind, 0, 0, 0 };
    if (kind < 0) return;
    int w = kind == 0 ? 4 : kShape[kind].box, h = kind == 0 ? 3 : 2;
    for (int i = 0; i < 4; ++i)
    {
        int x, y;
        cell_of(&p, i, &x, &y);
        tile(cx - w * 9 + x * 18, cy - h * 9 + y * 18, 18, dim ? 0x475569 : kShape[kind].rgb);
    }
}

static void stat(int y, const char* label, int value)
{
    char buf[16];
    wsprintfA(buf, "%d", value);
    text(SIDE_L, y, label, 0x94A3B8);
    text(SIDE_L, y + 18, buf, 0xF8FAFC);
}

static void game_draw(void)
{
    fill(0, 0, VIEW_W, VIEW_H, 0x0F172A);
    fill(BOARD_X - 3, BOARD_Y - 3, COLS * CELL + 6, ROWS * CELL + 6, 0x475569);
    for (int y = 0; y < ROWS; ++y)
    {
        int flash = g_clear && row_full(y);
        for (int x = 0; x < COLS; ++x)
        {
            int px = BOARD_X + x * CELL, py = BOARD_Y + y * CELL;
            fill(px, py, CELL, CELL, (x + y) & 1 ? 0x131C2F : 0x172135);
            if (flash) fill(px, py + (CLEAR_STEPS - g_clear) * CELL / 2 / CLEAR_STEPS, CELL,
                            g_clear * CELL / CLEAR_STEPS, 0xF8FAFC);
            else if (g_board[y][x] && g_state != PAUSED) tile(px, py, CELL, kShape[g_board[y][x] - 1].rgb);
        }
    }
    if ((g_state == PLAY && !g_clear) || g_state == OVER)
    {
        Piece ghost = g_cur;
        int x, y;
        if (g_state == PLAY)
        {
            do ++ghost.y; while (fits(&ghost));
            --ghost.y;
            for (int i = 0; i < 4; ++i)
            {
                cell_of(&ghost, i, &x, &y);
                if (y < 0) continue;
                fill(BOARD_X + x * CELL + 2, BOARD_Y + y * CELL + 2, CELL - 4, CELL - 4, mix(kShape[g_cur.kind].rgb, -80));
                fill(BOARD_X + x * CELL + 4, BOARD_Y + y * CELL + 4, CELL - 8, CELL - 8, 0x172135);
            }
        }
        for (int i = 0; i < 4; ++i)
        {
            cell_of(&g_cur, i, &x, &y);
            if (y >= 0) tile(BOARD_X + x * CELL, BOARD_Y + y * CELL, CELL, kShape[g_cur.kind].rgb);
        }
    }

    text(SIDE_L, 14, "보관 (C)", 0x94A3B8);
    fill(SIDE_L, 34, 90, 64, 0x1E293B);
    preview(g_hold, SIDE_L + 45, 66, !g_canHold);
    stat(116, "점수", g_score);
    stat(166, "최고", g_score > g_best ? g_score : g_best);
    stat(216, "줄", g_lines);
    stat(266, "레벨", g_level);
    text(SIDE_R, 14, "다음", 0x94A3B8);
    fill(SIDE_R, 34, 90, 192, 0x1E293B);
    for (int i = 0; i < 3 && g_state != READY; ++i) preview(g_next[i], SIDE_R + 45, 66 + i * 64, 0);
    text(SIDE_R, 250, "좌우 이동", 0x64748B);
    text(SIDE_R, 270, "위  회전", 0x64748B);
    text(SIDE_R, 290, "Z 역회전", 0x64748B);
    text(SIDE_R, 310, "아래 내림", 0x64748B);
    text(SIDE_R, 330, "Space", 0x64748B);
    text(SIDE_R, 348, " 바로 놓기", 0x64748B);
    text(SIDE_R, 368, "P 일시정지", 0x64748B);

    if (g_state != PLAY)
    {
        int cx = BOARD_X + COLS * CELL / 2;
        shade(BOARD_X, BOARD_Y + 170, COLS * CELL, 110);
        text_center(cx, BOARD_Y + 192, g_state == READY ? "JG 블록" : g_state == PAUSED ? "일시정지" : "게임 끝", 0xFDE047);
        text_center(cx, BOARD_Y + 232, g_state == PAUSED ? "P: 계속하기" : "Enter: 시작하기", 0xF8FAFC);
    }
}
