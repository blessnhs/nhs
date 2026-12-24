/*
 * jgrobot.c - JG 로봇: 배터리를 모으며 충전소까지 가는 횡스크롤 점프 게임 (PE32+)
 * 공중에서 점프 키를 한 번 더 누르면 분사로 다시 떠오른다.
 */
#define VIEW_W 720
#define VIEW_H 364
#define GAME_TITLE "JG Robot"
#include "jg_game.h"

#define T      24           /* 타일 크기 */
#define ROWS   14
#define MAXCOL 140
#define HUD    28
#define ENEMY_MAX 24
#define SUB    16           /* 위치와 속도는 1/16 픽셀 */
#define PW     16
#define PH     22
#define EW     22
#define EH     16
#define LEVELS 3

enum { READY, PLAY, DYING, CLEARED, PAUSED, OVER, WON };

/* 맵은 사각형 목록으로 적는다: 종류, x, y, 너비, 높이 (타일 단위) */
typedef struct { char kind; unsigned char x, y, w, h; } Op;
/* # 땅  = 발판  ^ 가시  b 배터리  c 중간 지점  D 충전소  e 순찰 드론 */
static const Op kL1[] = {
    {'#',0,12,25,2},{'#',28,12,22,2},{'#',54,12,26,2},{'#',84,12,26,2},
    {'b',6,11,4,1},{'=',12,9,4,1},{'b',12,8,4,1},{'=',18,7,3,1},{'b',18,6,3,1},{'b',25,9,3,1},
    {'e',21,11,1,1},{'#',33,11,2,1},{'#',35,10,2,2},{'e',42,11,1,1},{'=',40,8,5,1},{'b',40,7,5,1},
    {'=',51,10,2,1},{'b',51,9,2,1},{'c',57,11,1,1},{'^',63,11,2,1},{'b',62,8,4,1},{'e',70,11,1,1},{'e',75,11,1,1},
    {'=',68,8,3,1},{'=',73,6,4,1},{'b',73,5,4,1},{'=',81,10,2,1},{'^',90,11,3,1},{'=',89,8,5,1},{'b',89,7,5,1},
    {'#',97,11,2,1},{'#',99,10,2,2},{'#',101,9,2,3},{'D',107,11,1,1},{0,110,0,0,0}
};
static const Op kL2[] = {
    {'#',0,12,14,2},{'#',18,12,8,2},{'#',30,12,6,2},{'#',54,12,18,2},{'#',77,12,9,2},{'#',105,12,20,2},
    {'b',5,11,4,1},{'=',15,10,2,1},{'b',15,9,2,1},{'e',22,11,1,1},{'=',20,8,4,1},{'b',20,7,4,1},{'b',27,9,2,1},
    {'=',37,10,3,1},{'=',42,8,3,1},{'b',42,7,3,1},{'=',47,9,3,1},{'b',47,8,3,1},{'c',56,11,1,1},
    {'^',61,11,3,1},{'=',60,8,3,1},{'=',65,6,4,1},{'b',65,5,4,1},{'e',68,11,1,1},{'b',73,8,3,1},
    {'#',80,10,2,2},{'e',84,11,1,1},{'=',87,10,3,1},{'b',87,9,3,1},{'=',92,8,3,1},{'b',92,7,3,1},{'=',97,6,3,1},{'b',97,5,3,1},
    {'=',101,9,3,1},{'^',111,11,2,1},{'e',116,11,1,1},{'e',119,11,1,1},{'b',113,9,5,1},{'D',122,11,1,1},{0,125,0,0,0}
};
static const Op kL3[] = {
    {'#',0,12,10,2},{'#',14,12,12,2},{'#',50,12,14,2},{'#',84,12,16,2},{'#',122,12,16,2},
    {'b',4,11,3,1},{'b',11,8,2,1},{'^',18,11,1,1},{'^',22,11,1,1},{'e',20,11,1,1},{'=',17,8,6,1},{'b',17,7,6,1},{'e',19,7,1,1},
    {'=',27,10,2,1},{'=',31,8,2,1},{'=',35,6,2,1},{'b',35,5,2,1},{'=',39,8,2,1},{'=',44,10,3,1},{'b',44,9,3,1},{'c',52,11,1,1},
    {'e',57,11,1,1},{'e',61,11,1,1},{'=',56,8,5,1},{'b',56,7,5,1},{'=',65,10,3,1},{'^',67,9,1,1},{'=',70,8,3,1},{'b',70,7,3,1},
    {'=',75,6,3,1},{'b',75,5,3,1},{'=',80,9,2,1},{'c',86,11,1,1},{'^',90,11,3,1},{'b',90,8,3,1},{'e',96,11,1,1},{'=',94,8,4,1},
    {'=',101,10,3,1},{'=',106,8,4,1},{'e',107,7,1,1},{'b',106,6,4,1},{'=',112,6,2,1},{'b',112,5,2,1},{'=',116,8,3,1},{'b',116,7,3,1},
    {'^',126,11,2,1},{'e',130,11,1,1},{'b',129,9,4,1},{'D',135,11,1,1},{0,138,0,0,0}
};
static const Op* const kLevel[LEVELS] = { kL1, kL2, kL3 };
static const DWORD kSky[LEVELS] = { 0x7FB8D6, 0xE0A080, 0x1B2350 };
static const DWORD kHill[LEVELS] = { 0x6AA3B4, 0xC07F72, 0x2A3570 };
static const DWORD kSoil[LEVELS] = { 0x6B5B4B, 0x5C4A5E, 0x3B4463 };
static const DWORD kTop[LEVELS] = { 0x5FA657, 0xB5566B, 0x4FB3BF };

typedef struct { int x, y, vx, alive, flat; } Enemy;
typedef struct {            /* 진행 상태 전체. 통째로 복사할 수 있다. */
    char map[ROWS][MAXCOL];
    Enemy enemy[ENEMY_MAX];
    int cols, enemies, x, y, vx, vy, ground, boost, face, coyote, wait;
    int state, level, lives, score, got, total, saveX, saveY, timer, tick;
} Game;
static Game g;
static int g_best;

static char tile_at(int cx, int cy)
{
    if (cx < 0 || cx >= g.cols) return '#';     /* 맵 좌우 끝은 벽 */
    if (cy < 0 || cy >= ROWS) return 0;
    return g.map[cy][cx];
}

static int solid(int cx, int cy) { char c = tile_at(cx, cy); return c == '#' || c == '='; }

static int hits_solid(int x, int y, int w, int h)   /* 픽셀 단위 상자 */
{
    for (int cy = (y < 0 ? 0 : y) / T; cy <= (y + h - 1) / T && y + h > 0; ++cy)
        for (int cx = x < 0 ? -1 : x / T; cx <= (x + w - 1) / T; ++cx)
            if (solid(cx, cy)) return 1;
    return 0;
}

static void respawn(void)
{
    g.x = g.saveX * SUB; g.y = g.saveY * SUB;
    g.vx = g.vy = g.ground = g.coyote = g.wait = 0;
    g.boost = 1; g.face = 1;
    g.state = PLAY;
}

static void load_level(int level)
{
    const Op* op = kLevel[level];
    for (int y = 0; y < ROWS; ++y) for (int x = 0; x < MAXCOL; ++x) g.map[y][x] = 0;
    g.level = level; g.enemies = g.got = g.total = 0;
    for (; op->kind; ++op)
        for (int y = op->y; y < op->y + op->h; ++y)
            for (int x = op->x; x < op->x + op->w; ++x)
            {
                if (op->kind == 'e')
                {
                    if (g.enemies >= ENEMY_MAX) continue;
                    Enemy* e = &g.enemy[g.enemies++];
                    e->x = (x * T + 1) * SUB; e->y = (y * T + T - EH) * SUB; e->vx = -14; e->alive = 1; e->flat = 0;
                    continue;
                }
                g.map[y][x] = op->kind;
                if (op->kind == 'b') ++g.total;
            }
    g.cols = op->x;
    g.saveX = 2 * T; g.saveY = 12 * T - PH;
    respawn();
}

static void finish(int state)
{
    g.state = state;
    if (g.score > g_best) { g_best = g.score; score_save(g_best); }
}

static void start(void)
{
    g.score = 0; g.lives = 3; g.tick = 0;
    load_level(0);
}

static void game_init(void)
{
    g_best = score_load();
    start();
    g.state = READY;
}

static void hurt(void)
{
    g.state = DYING; g.timer = 45; g.vy = -80;
}

static void jump(void)
{
    if (g.ground || g.coyote) { g.vy = -124; g.ground = g.coyote = 0; g.wait = 0; }
    else if (g.boost) { g.vy = -98; g.boost = 0; g.wait = 0; }
    else g.wait = 7;                    /* 착지 직전에 누른 점프를 기억한다 */
}

static void game_key(int vk)
{
    int jumpKey = vk == ' ' || vk == VK_UP || vk == 'Z';
    if (g.state == READY || g.state == OVER || g.state == WON) { if (vk == VK_RETURN) start(); return; }
    if (vk == 'P' || vk == VK_ESCAPE)
    {
        if (g.state == PLAY) g.state = PAUSED; else if (g.state == PAUSED) g.state = PLAY;
        return;
    }
    if (g.state == PLAY && jumpKey) jump();
}

static int box_hit(int ax, int ay, int aw, int ah, int bx, int by, int bw, int bh)
{
    return ax < bx + bw && bx < ax + aw && ay < by + bh && by < ay + ah;
}

static void move_enemies(void)
{
    for (int i = 0; i < g.enemies; ++i)
    {
        Enemy* e = &g.enemy[i];
        if (e->flat) --e->flat;
        if (!e->alive) continue;
        int nx = (e->x + e->vx) / SUB, y = e->y / SUB;
        int front = e->vx < 0 ? nx : nx + EW - 1;
        if (front < 0 || solid(front / T, y / T) || tile_at(front / T, y / T) == '^' || !solid(front / T, (y + EH) / T))
            e->vx = -e->vx;
        else e->x += e->vx;
    }
}

static void touch_tiles(void)
{
    int px = g.x / SUB, py = g.y / SUB;
    for (int cy = (py < 0 ? 0 : py) / T; cy <= (py + PH - 1) / T; ++cy)
        for (int cx = px / T; cx <= (px + PW - 1) / T; ++cx)
        {
            char c = tile_at(cx, cy);
            if (c == 'b') { g.map[cy][cx] = 0; ++g.got; g.score += 10; }
            else if (c == 'c') { g.map[cy][cx] = 'C'; g.saveX = cx * T + 4; g.saveY = (cy + 1) * T - PH; g.score += 50; }
            else if (c == '^' && box_hit(px, py, PW, PH, cx * T + 4, cy * T + 10, T - 8, T - 10)) { hurt(); return; }
            else if (c == 'D')
            {
                g.score += 200 + (g.got == g.total ? 300 : 0);  /* 배터리를 모두 모으면 보너스 */
                g.state = CLEARED; g.timer = 110;
                return;
            }
        }
}

static void game_step(void)
{
    ++g.tick;
    if (g.state == DYING)
    {
        g.vy += 6; g.y += g.vy;
        if (--g.timer > 0) return;
        if (--g.lives <= 0) finish(OVER); else respawn();
        return;
    }
    if (g.state == CLEARED)
    {
        if (--g.timer > 0) return;
        if (g.level + 1 >= LEVELS) finish(WON); else load_level(g.level + 1);
        return;
    }
    if (g.state != PLAY) return;

    /* 좌우 */
    int dir = (g_held[VK_RIGHT] ? 1 : 0) - (g_held[VK_LEFT] ? 1 : 0);
    if (dir) { g.vx += dir * (g.vx * dir < 0 ? 6 : 3); g.face = dir; }
    else if (g.vx > 3) g.vx -= 4; else if (g.vx < -3) g.vx += 4; else g.vx = 0;
    if (g.vx > 46) g.vx = 46;
    if (g.vx < -46) g.vx = -46;
    int nx = g.x + g.vx;
    if (nx < 0) { nx = 0; g.vx = 0; }
    if (hits_solid(nx / SUB, g.y / SUB, PW, PH))
    {
        int edge = g.vx > 0 ? (nx / SUB + PW - 1) / T * T - PW : (nx / SUB / T + 1) * T;
        nx = edge * SUB;
        g.vx = 0;
    }
    g.x = nx;

    /* 위아래: 점프 키를 떼면 덜 올라간다 */
    int held = g_held[' '] || g_held[VK_UP] || g_held['Z'];
    int oldBottom = g.y / SUB + PH;
    g.vy += g.vy < 0 && !held ? 14 : 7;
    if (g.vy > 150) g.vy = 150;
    int ny = g.y + g.vy, wasGround = g.ground;
    g.ground = 0;
    if (ny > 0 && hits_solid(g.x / SUB, ny / SUB, PW, PH))
    {
        if (g.vy > 0) { ny = ((ny / SUB + PH - 1) / T * T - PH) * SUB; g.ground = 1; g.boost = 1; }
        else ny = (ny / SUB / T + 1) * T * SUB;
        g.vy = 0;
    }
    g.y = ny;
    if (g.ground) g.coyote = 0;
    else if (wasGround && g.vy > 0) g.coyote = 5;   /* 발판을 막 벗어났을 때의 여유 */
    else if (g.coyote) --g.coyote;
    if (g.wait) { --g.wait; if (g.ground) jump(); }

    if (g.y / SUB > ROWS * T) { hurt(); g.timer = 25; return; }
    move_enemies();
    touch_tiles();
    if (g.state != PLAY) return;
    for (int i = 0; i < g.enemies; ++i)
    {
        Enemy* e = &g.enemy[i];
        int ex = e->x / SUB, ey = e->y / SUB;
        if (!e->alive || !box_hit(g.x / SUB, g.y / SUB, PW, PH, ex + 2, ey + 2, EW - 4, EH - 2)) continue;
        if (g.vy > 0 && oldBottom <= ey + 8)
        {
            e->alive = 0; e->flat = 20;
            g.vy = held ? -110 : -76;
            g.boost = 1;
            g.score += 50;
        }
        else { hurt(); return; }
    }
}

/* ---- 그리기: 문자 하나가 2x2 픽셀 ---- */
static const char* const kRobot[11] = {
    ".....rr.....", ".....gg.....", "..wwwwwwww..", ".wwkkkkkkww.", ".wwkkkcckww.", ".wwkkkcckww.",
    "..wwwwwwww..", "...gggggg...", ".gwwwoowwwg.", ".g.wwoow..g.", "...wwwwww..."
};
static const char* const kDrone[8] = {
    "....pppp...", "..pppppppp.", ".ppykkykkpp", ".ppykkykkpp", ".pppppppppp", "..mmmmmmmm.", "...m.mm.m..", "..m..mm..m."
};
static const char* const kBattery[8] = { "..gg..", ".yyyy.", ".yyyy.", ".yyky.", ".ykky.", ".yyky.", ".yyyy.", ".yyyy." };

static DWORD ink(char c)
{
    switch (c)
    {
        case 'r': return 0xF87171; case 'g': return 0x64748B; case 'w': return 0xE2E8F0;
        case 'k': return 0x0F172A; case 'c': return 0x22D3EE; case 'o': return 0xFB923C;
        case 'p': return 0xA855F7; case 'y': return 0xFDE047; case 'm': return 0x4C1D95;
        default:  return 0;
    }
}

static void sprite(const char* const* rows, int count, int x, int y, int flip)
{
    int w = text_len(rows[0]);
    for (int j = 0; j < count; ++j)
        for (int i = 0; i < w; ++i)
        {
            char c = rows[j][flip ? w - 1 - i : i];
            if (c != '.') fill(x + i * 2, y + j * 2, 2, 2, ink(c));
        }
}

static void game_draw(void)
{
    char buf[64];
    int cam = g.x / SUB + PW / 2 - VIEW_W / 2, max = g.cols * T - VIEW_W;
    if (cam > max) cam = max;
    if (cam < 0) cam = 0;

    /* 배경: 계단식 산과 별/구름을 카메라보다 느리게 움직인다 */
    fill(0, 0, VIEW_W, VIEW_H, kSky[g.level]);
    for (int i = 0; i < 26; ++i)
    {
        int bx = i * 67 % 1200 - cam / 6 % 1200;
        if (bx < -60) bx += 1200;
        if (g.level == 2) fill(bx, HUD + 8 + i * 37 % 170, 2, 2, 0xE2E8F0);
        else if (i % 4 == 0) { fill(bx, HUD + 20 + i * 11 % 80, 56, 10, 0xF1E9E4); fill(bx + 12, HUD + 13 + i * 11 % 80, 28, 8, 0xF1E9E4); }
    }
    for (int i = -1; i < 7; ++i)
    {
        int hx = i * 160 - cam / 3 % 160;
        for (int s = 0; s < 8; ++s) fill(hx + s * 10, HUD + 190 + (7 - s) * 14, 160 - s * 20, 14, kHill[g.level]);
    }
    fill(0, HUD + 302, VIEW_W, 40, kHill[g.level]);

    for (int cx = cam / T; cx <= (cam + VIEW_W) / T; ++cx)      /* 구덩이는 아래로 갈수록 어둡게 */
        if (!solid(cx, ROWS - 1))
            for (int s = 0; s < 4; ++s) fill(cx * T - cam, HUD + 12 * T + s * 12, T, 12, 0x241A2E - s * 0x080609);

    for (int cy = 0; cy < ROWS; ++cy)
        for (int cx = cam / T; cx <= (cam + VIEW_W) / T && cx < g.cols; ++cx)
        {
            char c = g.map[cy][cx];
            int x = cx * T - cam, y = HUD + cy * T;
            if (c == '#')
            {
                fill(x, y, T, T, kSoil[g.level]);
                fill(x + (cx * 7 + cy * 5) % 16, y + 12, 4, 3, kHill[g.level]);
                if (tile_at(cx, cy - 1) != '#') fill(x, y, T, 6, kTop[g.level]);
            }
            else if (c == '=')
            {
                fill(x, y, T, 14, 0x94A3B8); fill(x, y, T, 3, 0xE2E8F0); fill(x + 10, y + 6, 4, 4, 0x475569);
            }
            else if (c == '^')
                for (int s = 0; s < 7; ++s) { fill(x + 6 - s, y + 10 + s * 2, s * 2 - 1, 2, 0xCBD5E1); fill(x + 18 - s, y + 10 + s * 2, s * 2 - 1, 2, 0xCBD5E1); }
            else if (c == 'b') sprite(kBattery, 8, x + 6, y + 4 + (g.tick / 12 + cx & 3) / 2, 0);
            else if (c == 'c' || c == 'C')
            {
                fill(x + 11, y + 4, 3, 20, 0x64748B);
                fill(x + 7, y, 11, 6, c == 'C' ? 0x34D399 : 0xF87171);
            }
            else if (c == 'D')
            {
                fill(x - 12, y - 30, 48, 54, 0x334155); fill(x - 8, y - 26, 40, 50, 0x0F172A);
                for (int s = 0; s < 4; ++s) if ((g.tick / 10) % 5 > s) fill(x + 2, y + 10 - s * 9, 20, 6, 0x34D399);
            }
        }

    for (int i = 0; i < g.enemies; ++i)
    {
        const Enemy* e = &g.enemy[i];
        int x = e->x / SUB - cam, y = HUD + e->y / SUB;
        if (e->alive) sprite(kDrone, 8, x, y + (g.tick / 10 & 1), e->vx > 0);
        else if (e->flat) fill(x, y + 11, EW, 5, 0x7E22CE);
    }

    int rx = g.x / SUB - cam - 4, ry = HUD + g.y / SUB;
    if (g.state != OVER)
    {
        sprite(kRobot, 10, rx, ry, g.face < 0);
        int step = g.ground && g.vx ? g.tick / 5 & 1 : 0;
        fill(rx + 6, ry + 20 - (step ? 2 : 0), 5, 2 + (step ? 2 : 0), 0x64748B);
        fill(rx + 13, ry + 20, 5, step ? 0 : 2, 0x64748B);
        if (!g.boost && g.vy < 0) fill(rx + 9, ry + 22, 6, 5 + (g.tick & 3) * 2, 0xFB923C);     /* 분사 불꽃 */
    }

    fill(0, 0, VIEW_W, HUD, 0x0F172A);
    wsprintfA(buf, "스테이지 %d", g.level + 1); text(10, 6, buf, 0xF8FAFC);
    wsprintfA(buf, "로봇 x%d", g.lives); text(130, 6, buf, 0x22D3EE);
    wsprintfA(buf, "배터리 %d/%d", g.got, g.total); text(230, 6, buf, 0xFDE047);
    wsprintfA(buf, "점수 %d", g.score); text(400, 6, buf, 0xF8FAFC);
    wsprintfA(buf, "최고 %d", g.score > g_best ? g.score : g_best); text(560, 6, buf, 0x94A3B8);

    if (g.state != PLAY && g.state != DYING)
    {
        const char* title = g.state == READY ? "JG 로봇" : g.state == PAUSED ? "일시정지" : g.state == OVER ? "게임 끝" :
                            g.state == WON ? "모든 스테이지 완료!" : "충전 완료!";
        shade(150, 120, 420, 120);
        text_center(VIEW_W / 2, 136, title, 0xFDE047);
        if (g.state == CLEARED)
            text_center(VIEW_W / 2, 170, g.got == g.total ? "배터리를 모두 모았습니다! +300" : "배터리를 모두 모으면 보너스 300점", 0xF8FAFC);
        else
        {
            text_center(VIEW_W / 2, 164, "좌우: 이동   Space: 점프, 공중에서 한 번 더: 분사", 0xF8FAFC);
            text_center(VIEW_W / 2, 186, "드론은 위에서 밟고, 가시와 구덩이는 피하세요", 0xCBD5E1);
            text_center(VIEW_W / 2, 212, g.state == PAUSED ? "P: 계속하기" : "Enter: 시작하기", 0x34D399);
        }
    }
}
