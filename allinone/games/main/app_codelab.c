// Code Lab: program with blocks.
//   ROBOT  - puzzles: lead the robot to every star with Forward / Turn / Repeat blocks.
//   TURTLE - draw with code: Move, Turn, Repeat, Color, Pen. Try the examples (a star, a flower, a spiral...).
// Up / down = place in the program, left / right = choose a block, click = add it there,
// B = delete the block, SELECT = change its number, START = run / stop. Touch: tap blocks and rows.
#include "games.h"
#include "touch.h"
void app_pylab(void);
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"

enum { B_FWD, B_LEFT, B_RIGHT, B_REPEAT, B_END, B_MOVE, B_TURNR, B_TURNL, B_COLOR, B_PEN, B_COUNT };
static const char *const BNAME[B_COUNT] = {"Forward", "Turn left", "Turn right", "Repeat", "End", "Move", "Right", "Left", "Color", "Pen up/down"};
static const unsigned BCOL[B_COUNT] = {0x3A86E8, 0xA86AF0, 0xA86AF0, 0xFFA030, 0xFFA030, 0x3A86E8, 0xA86AF0, 0xA86AF0, 0xFF5A8A, 0x2EB07A};

#define MAXP 48
typedef struct { uint8_t t; int16_t arg; } blk_t;
static blk_t prog[MAXP];
static int plen, cur, top;   // cur = selected row (plen = the empty "add here" row)
static bool turtle;
static int level, pal_sel;

// ---------------------------------------------------------------- robot levels (8 x 6)

#define GW 8
#define GH 6
typedef struct { const char *name, *hint; const char *map[GH]; int best; } level_t;
static const level_t LEVELS[] = {
    {"First steps", "Add Forward 4 times, then press MENU", {"........", "........", ".S...*..", "........", "........", "........"}, 4},
    {"Around the corner", "Forward, then Turn right, then Forward...", {"........", ".S......", "........", "........", "....*...", "........"}, 7},
    {"The wall", "Go up first: Turn left makes the robot look up", {"........", "...#....", "...#....", ".S.#.*..", "...#....", "...#...."}, 13},
    {"Too many blocks!", "Repeat 7 + Forward + End = 7 steps with 3 blocks", {"........", "........", "S......*", "........", "........", "........"}, 3},
    {"Stairs", "Repeat 5: Forward, Turn left, Forward, Turn right", {".....*..", "........", "........", "........", "........", "S......."}, 6},
    {"Square", "Get all 3 stars. Repeat 3: Forward x3, Turn right", {"........", ".S..*...", "........", "........", ".*..*...", "........"}, 6},
    {"Snake path", "Follow the path: long lines = Repeat", {"S.......", "######..", "........", "..######", "........", ".......*"}, 20},
};
#define NLEVELS (int)(sizeof(LEVELS) / sizeof(LEVELS[0]))

static char grid[GH][GW + 1];
static int rx, ry, rdir, stars_left;   // dir 0 right, 1 down, 2 left, 3 up
static bool bumped;

static void level_start(void)
{
    stars_left = 0;
    bumped = false;
    for (int y = 0; y < GH; y++)
    {
        memcpy(grid[y], LEVELS[level].map[y], GW + 1);
        for (int x = 0; x < GW; x++)
        {
            if (grid[y][x] == 'S') { rx = x; ry = y; rdir = 0; grid[y][x] = '.'; }
            if (grid[y][x] == '*') stars_left++;
        }
    }
}

// ---------------------------------------------------------------- turtle

#define SX 134
#define SY 24
#define SW 182
#define SH 176
static uint16_t *canvas;
static float tx_, ty_, tdeg;
static int tcol;
static bool tpen;
static const unsigned TCOLS[8] = {0xFFFFFF, 0xFF4A4A, 0xFFA030, 0xFFE040, 0x3AC060, 0x5AC8FF, 0xA86AF0, 0xFF7EB6};

static void turtle_reset(void)
{
    if (!canvas) canvas = heap_caps_malloc(SW * SH * 2, MALLOC_CAP_SPIRAM);
    if (canvas) for (int i = 0; i < SW * SH; i++) canvas[i] = HEX(0x0A101A);
    tx_ = SW / 2; ty_ = SH / 2 + 10; tdeg = -90; tcol = 0; tpen = true;
}

static void dot(int x, int y, uint16_t c)
{
    for (int dy = 0; dy < 2; dy++)
        for (int dx = 0; dx < 2; dx++)
        {
            int X = x + dx, Y = y + dy;
            if (X >= 0 && Y >= 0 && X < SW && Y < SH) canvas[Y * SW + X] = c;
        }
}

static void turtle_move(float d)
{
    float nx = tx_ + d * cosf(tdeg * 3.14159f / 180), ny = ty_ + d * sinf(tdeg * 3.14159f / 180);
    if (tpen && canvas)
    {
        int steps = (int)(fabsf(d) * 1.5f) + 1;
        uint16_t c = HEX(TCOLS[tcol]);
        for (int i = 0; i <= steps; i++) dot((int)(tx_ + (nx - tx_) * i / steps), (int)(ty_ + (ny - ty_) * i / steps), c);
    }
    tx_ = nx; ty_ = ny;
}

// examples for the turtle
static void example(int e)
{
    static const blk_t EX[5][12] = {
        {{B_REPEAT, 4}, {B_MOVE, 60}, {B_TURNR, 90}, {B_END, 0}},
        {{B_COLOR, 3}, {B_REPEAT, 5}, {B_MOVE, 80}, {B_TURNR, 144}, {B_END, 0}},
        {{B_REPEAT, 12}, {B_COLOR, 8}, {B_REPEAT, 4}, {B_MOVE, 30}, {B_TURNR, 90}, {B_END, 0}, {B_TURNR, 30}, {B_END, 0}},
        {{B_REPEAT, 36}, {B_COLOR, 8}, {B_MOVE, 70}, {B_TURNR, 170}, {B_END, 0}},
        {{B_REPEAT, 6}, {B_COLOR, 8}, {B_REPEAT, 6}, {B_MOVE, 25}, {B_TURNR, 60}, {B_END, 0}, {B_TURNR, 60}, {B_END, 0}},
    };
    static const int LEN[5] = {4, 5, 8, 5, 8};
    memcpy(prog, EX[e], LEN[e] * sizeof(blk_t));
    plen = LEN[e];
    cur = plen;
}

// ---------------------------------------------------------------- the program

static void insert(int t)
{
    if (plen >= MAXP - 1) return;
    int n = t == B_REPEAT ? 2 : 1;
    memmove(&prog[cur + n], &prog[cur], (plen - cur) * sizeof(blk_t));
    static const int16_t DEF[B_COUNT] = {0, 0, 0, 3, 0, 40, 90, 90, 1, 0};
    prog[cur] = (blk_t){t, DEF[t]};
    if (t == B_REPEAT) prog[cur + 1] = (blk_t){B_END, 0};
    plen += n;
    cur++;   // stays on the same place: a Repeat puts the next block inside it
}

static int match_end(int i)   // the End of the Repeat at i (or the Repeat of the End at i)
{
    int depth = 0;
    if (prog[i].t == B_REPEAT)
    {
        for (int k = i; k < plen; k++)
        {
            if (prog[k].t == B_REPEAT) depth++;
            if (prog[k].t == B_END && --depth == 0) return k;
        }
    }
    else
        for (int k = i; k >= 0; k--)
        {
            if (prog[k].t == B_END) depth++;
            if (prog[k].t == B_REPEAT && --depth == 0) return k;
        }
    return -1;
}

static void delete_at(int i)
{
    if (i >= plen) return;
    if (prog[i].t == B_REPEAT || prog[i].t == B_END)
    {
        int j = match_end(i), a = i < j ? i : j, b = i < j ? j : i;
        if (j >= 0)
        {
            memmove(&prog[b], &prog[b + 1], (plen - b - 1) * sizeof(blk_t));
            plen--;
            memmove(&prog[a], &prog[a + 1], (plen - a - 1) * sizeof(blk_t));
            plen--;
            if (cur > plen) cur = plen;
            return;
        }
    }
    memmove(&prog[i], &prog[i + 1], (plen - i - 1) * sizeof(blk_t));
    plen--;
    if (cur > plen) cur = plen;
}

static void change_arg(int i)
{
    if (i >= plen) return;
    blk_t *b = &prog[i];
    static const int16_t REP[] = {2, 3, 4, 5, 6, 7, 8, 10, 12, 18, 24, 36};
    static const int16_t MV[] = {5, 10, 20, 30, 40, 50, 60, 80, 100};
    static const int16_t TR[] = {10, 15, 30, 45, 60, 72, 90, 120, 135, 144, 170, 180};
    const int16_t *list = NULL;
    int n = 0;
    if (b->t == B_REPEAT) { list = REP; n = 12; }
    if (b->t == B_MOVE) { list = MV; n = 9; }
    if (b->t == B_TURNR || b->t == B_TURNL) { list = TR; n = 12; }
    if (b->t == B_COLOR) { b->arg = (b->arg + 1) % 9; return; }
    if (!list) return;
    int k = 0;
    while (k < n && list[k] <= b->arg) k++;
    b->arg = list[k % n];
}

// ---------------------------------------------------------------- running

static int pc, sp, guard;
static struct { int start, left; } loop_st[10];

static void run_reset(void) { pc = 0; sp = 0; guard = 0; }

// the next block that does something (-1 = the end)
static int run_next(void)
{
    while (pc < plen && guard++ < 5000)
    {
        blk_t *b = &prog[pc];
        if (b->t == B_REPEAT)
        {
            if (sp < 10) { loop_st[sp].start = pc + 1; loop_st[sp].left = b->arg; sp++; }
            pc++;
            continue;
        }
        if (b->t == B_END)
        {
            if (sp > 0 && --loop_st[sp - 1].left > 0) pc = loop_st[sp - 1].start;
            else { if (sp > 0) sp--; pc++; }
            continue;
        }
        return pc++;
    }
    return -1;
}

// do one block. Returns false when the robot bumps into something.
static bool exec(int i)
{
    blk_t *b = &prog[i];
    switch (b->t)
    {
    case B_FWD:
    {
        static const int DX[4] = {1, 0, -1, 0}, DY[4] = {0, 1, 0, -1};
        int nx = rx + DX[rdir], ny = ry + DY[rdir];
        if (nx < 0 || ny < 0 || nx >= GW || ny >= GH || grid[ny][nx] == '#') { bumped = true; return false; }
        rx = nx; ry = ny;
        if (grid[ry][rx] == '*') { grid[ry][rx] = '.'; stars_left--; sfx_tone(1320, 60); }
        else sfx_tone(500, 20);
        return true;
    }
    case B_LEFT: rdir = (rdir + 3) % 4; sfx_tone(700, 15); return true;
    case B_RIGHT: rdir = (rdir + 1) % 4; sfx_tone(800, 15); return true;
    case B_MOVE: turtle_move(b->arg); return true;
    case B_TURNR: tdeg += b->arg; return true;
    case B_TURNL: tdeg -= b->arg; return true;
    case B_COLOR: tcol = b->arg >= 8 ? (tcol + 1) % 7 + 1 : b->arg; return true;   // 8 = the next color (rainbow)
    case B_PEN: tpen = !tpen; return true;
    }
    return true;
}

// ---------------------------------------------------------------- drawing

static const int PAL_ROBOT[] = {B_FWD, B_LEFT, B_RIGHT, B_REPEAT};
static const int PAL_TURTLE[] = {B_MOVE, B_TURNR, B_TURNL, B_REPEAT, B_COLOR, B_PEN};
#define EXTRA_EX 100      // palette chips that aren't blocks
#define EXTRA_CLEAR 101
static int pal[10], pal_n;

static void make_palette(void)
{
    pal_n = 0;
    const int *src = turtle ? PAL_TURTLE : PAL_ROBOT;
    int n = turtle ? 6 : 4;
    for (int i = 0; i < n; i++) pal[pal_n++] = src[i];
    if (turtle) pal[pal_n++] = EXTRA_EX;
    pal[pal_n++] = EXTRA_CLEAR;
}

static void block_text(const blk_t *b, char *out, int len)
{
    switch (b->t)
    {
    case B_REPEAT: snprintf(out, len, "Repeat %d", b->arg); break;
    case B_MOVE: snprintf(out, len, "Move %d", b->arg); break;
    case B_TURNR: snprintf(out, len, "Right %d", b->arg); break;
    case B_TURNL: snprintf(out, len, "Left %d", b->arg); break;
    case B_COLOR: snprintf(out, len, b->arg >= 8 ? "Next color" : "Color"); break;
    default: snprintf(out, len, "%s", BNAME[b->t]);
    }
}

static void draw_robot(int x, int y, int dir)
{
    gfx_round_rect(x + 3, y + 3, 16, 16, 5, HEX(0xD8E0EA));
    gfx_rect(x + 9, y, 4, 4, HEX(0xFF4A4A));
    static const int EX[4][4] = {{12, 7, 12, 13}, {7, 12, 13, 12}, {6, 7, 6, 13}, {7, 6, 13, 6}};
    gfx_rect(x + EX[dir][0], y + EX[dir][1], 3, 3, HEX(0x101828));
    gfx_rect(x + EX[dir][2], y + EX[dir][3], 3, 3, HEX(0x101828));
}

static void draw(int running_block, const char *msg, uint16_t msg_col)
{
    gfx_clear(C_BG);
    gfx_rect(0, 0, SCREEN_W, 20, C_HEADER);
    gfx_rect(0, 20, SCREEN_W, 2, HEX(0x2E9E6B));
    char t[64];
    if (turtle) snprintf(t, sizeof(t), "CODE LAB  -  Turtle drawing");
    else snprintf(t, sizeof(t), "CODE LAB  -  %d. %s", level + 1, LEVELS[level].name);
    gfx_text(6, 3, t, F_BOLD_S, HEX(0x6AE0A0), 0);

    // the program
    gfx_round_rect(2, 23, 128, 179, 8, C_HEADER);
    int rows = 11;
    if (cur < top) top = cur;
    if (cur >= top + rows) top = cur - rows + 1;
    int depth = 0;
    for (int i = 0; i < top && i < plen; i++) { if (prog[i].t == B_REPEAT) depth++; if (prog[i].t == B_END) depth--; }
    for (int r = 0; r < rows; r++)
    {
        int i = top + r, y = 26 + r * 16;
        if (i > plen) break;
        if (i == plen)
        {
            bool s = cur == plen;
            gfx_round_rect(6 + depth * 8, y, 60, 14, 5, s ? C_WHITE : C_CARD);
            gfx_text(12 + depth * 8, y, "+ here", F_SMALL, s ? C_SEL_TEXT : C_DIM, 0);
            break;
        }
        if (prog[i].t == B_END) depth--;
        int x = 6 + (depth < 0 ? 0 : depth) * 8;
        bool s = i == cur, run = i == running_block;
        block_text(&prog[i], t, sizeof(t));
        uint16_t bc = HEX(BCOL[prog[i].t]);
        if (s) gfx_round_rect(x - 2, y - 1, 124 - x, 16, 6, C_WHITE);
        gfx_round_rect(x, y, 120 - x, 14, 5, run ? C_YELLOW : bc);
        if (prog[i].t == B_COLOR && prog[i].arg < 8) gfx_round_rect(x + 44, y + 3, 16, 8, 3, HEX(TCOLS[prog[i].arg]));
        gfx_text(x + 4, y, t, F_SMALL, HEX(0x101828), 0);
        if (prog[i].t == B_REPEAT) depth++;
    }
    if (plen > rows) gfx_text(96, 189, top + rows <= plen ? "more v" : "", F_SMALL, C_DIM, 0);

    // the stage
    gfx_round_rect(SX - 2, SY - 1, SW + 4, SH + 2, 8, C_HEADER);
    if (turtle)
    {
        if (canvas)
        {
            uint16_t *fb = lcd_framebuffer();
            for (int y = 0; y < SH; y++) memcpy(fb + (SY + y) * SCREEN_W + SX, canvas + y * SW, SW * 2);
        }
        // the turtle: a little green triangle
        float a = tdeg * 3.14159f / 180;
        int x0 = SX + (int)tx_, y0 = SY + (int)ty_;
        gfx_triangle(x0 + (int)(8 * cosf(a)), y0 + (int)(8 * sinf(a)), x0 + (int)(6 * cosf(a + 2.4f)), y0 + (int)(6 * sinf(a + 2.4f)),
                     x0 + (int)(6 * cosf(a - 2.4f)), y0 + (int)(6 * sinf(a - 2.4f)), tpen ? HEX(0x3AC060) : HEX(0x6A7A6A));
    }
    else
    {
        int ox = SX + 3, oy = SY + 41;
        // the hint, on 2 lines if it's long (cut between two words)
        const char *h = LEVELS[level].hint;
        char l1[64];
        strlcpy(l1, h, sizeof(l1));
        const char *rest = NULL;
        if (gfx_text_width(l1, F_SMALL) > SW - 8)
        {
            for (int k = strlen(l1) - 1; k > 0; k--)
                if (l1[k] == ' ') { l1[k] = 0; if (gfx_text_width(l1, F_SMALL) <= SW - 8) { rest = h + k + 1; break; } }
        }
        gfx_text(SX + 4, SY + 3, l1, F_SMALL, C_MUTED, SW - 6);
        if (rest) gfx_text(SX + 4, SY + 18, rest, F_SMALL, C_MUTED, SW - 6);
        for (int y = 0; y < GH; y++)
            for (int x = 0; x < GW; x++)
            {
                int px = ox + x * 22, py = oy + y * 22;
                char c = grid[y][x];
                if (c == '#') { gfx_round_rect(px, py, 21, 21, 3, HEX(0x5A4A6A)); gfx_rect(px + 3, py + 3, 15, 2, HEX(0x7A6A8A)); }
                else gfx_round_rect(px, py, 21, 21, 3, (x + y) % 2 ? HEX(0x1C2A40) : HEX(0x22324A));
                if (c == '*')
                {
                    gfx_triangle(px + 3, py + 9, px + 18, py + 9, px + 10, py + 1, HEX(0xFFD23A));
                    gfx_triangle(px + 3, py + 7, px + 18, py + 7, px + 10, py + 17, HEX(0xFFD23A));
                }
            }
        draw_robot(ox + rx * 22, oy + ry * 22, rdir);
        if (bumped) gfx_text(ox + rx * 22 + 14, oy + ry * 22 - 8, "!", F_BOLD, C_RED, 0);
    }

    // the palette of blocks
    int x = 4;
    for (int i = 0; i < pal_n; i++)
    {
        const char *name = pal[i] == EXTRA_EX ? "Example" : pal[i] == EXTRA_CLEAR ? "Clear" : BNAME[pal[i]];
        if (pal[i] == B_PEN) name = "Pen";
        if (pal[i] == B_TURNL && turtle) name = "Left";
        if (pal[i] == B_TURNR && turtle) name = "Right";
        if (pal[i] == B_LEFT) name = "Left";
        if (pal[i] == B_RIGHT) name = "Right";
        int w = gfx_text_width(name, F_BOLD_S) + 10;
        uint16_t c = pal[i] >= EXTRA_EX ? C_CARD2 : HEX(BCOL[pal[i]]);
        if (i == pal_sel) gfx_round_rect(x - 2, 203, w + 4, 20, 8, C_WHITE);
        gfx_round_rect(x, 205, w, 16, 7, c);
        gfx_text(x + 5, 206, name, F_BOLD_S, pal[i] >= EXTRA_EX ? C_WHITE : HEX(0x101828), 0);
        x += w + 5;
    }
    gfx_rect(0, 225, SCREEN_W, 15, C_HEADER);
    gfx_text_center(SCREEN_W / 2, 226, msg ? msg : "Click: add   C: delete   MODE: number   MENU: run",
                    F_SMALL, msg ? msg_col : C_MUTED);
    lcd_flush();
}

// ---------------------------------------------------------------- the app

static int choose_mode(void)
{
    static const char *names[NLEVELS + 2];
    static char lines[NLEVELS][40];
    int done = score_load("codelab", 0);
    names[0] = "Turtle: draw with code";
    for (int i = 0; i < NLEVELS; i++)
    {
        snprintf(lines[i], sizeof(lines[i]), i < done ? "%d. %s  (done)" : i == done ? "%d. %s  (next!)" : "%d. %s",
                 i + 1, LEVELS[i].name);
        names[i + 1] = lines[i];
    }
    names[NLEVELS + 1] = "Python: type real code!";
    int sel = done < NLEVELS ? done + 1 : 0;
    return choose_level("CODE LAB", HEX(0x2E9E6B), names, NLEVELS + 2, sel);
}

void app_codelab(void)
{
again:;
    int m = choose_mode();
    if (m < 0) return;
    if (m == NLEVELS + 1) { app_pylab(); goto again; }
    turtle = m == 0;
    level = turtle ? 0 : m - 1;
    plen = 0; cur = 0; top = 0; pal_sel = 0;
    make_palette();
    if (turtle) { turtle_reset(); example(0); }
    else level_start();
    const char *msg = turtle ? "Press MENU to run the example!" : NULL;
    uint16_t msg_col = C_YELLOW;
    int64_t msg_until = millis() + 3000;
    int ex = 0;
    bool dirty = true;
    while (1)
    {
        input_event_t ev = input_poll();
        if (ev == EV_EXIT) exit_to_bootmenu();
        int tx, ty;
        if (touch_tap(&tx, &ty))
        {
            if (tx < 130 && ty >= 26 && ty < 26 + 11 * 16) { int i = top + (ty - 26) / 16; cur = i > plen ? plen : i; dirty = true; }
            else if (ty >= 203 && ty < 224)
            {
                int x = 4;
                for (int i = 0; i < pal_n; i++)
                {
                    const char *name = pal[i] == EXTRA_EX ? "Example" : pal[i] == EXTRA_CLEAR ? "Clear" : BNAME[pal[i]];
                    int w = gfx_text_width(name, F_BOLD_S) + 10;
                    if (tx >= x && tx < x + w) { pal_sel = i; ev = EV_SELECT; }
                    x += w + 5;
                }
            }
            else if (tx >= SX) ev = EV_SELECT_LONG;
        }
        if (ev == EV_UP && cur > 0) { cur--; dirty = true; }
        if (ev == EV_DOWN && cur < plen) { cur++; dirty = true; }
        if (ev == EV_LEFT) { pal_sel = (pal_sel + pal_n - 1) % pal_n; dirty = true; SFX_MOVE(); }
        if (ev == EV_RIGHT) { pal_sel = (pal_sel + 1) % pal_n; dirty = true; SFX_MOVE(); }
        if (ev == EV_OPTION) { change_arg(cur); dirty = true; SFX_MOVE(); }
        if (ev == EV_STOP)
        {
            if (cur < plen) { delete_at(cur); sfx_tone(300, 30); }
            else { if (plen == 0) goto again; msg = "Hold C: back to the levels"; msg_until = millis() + 1500; msg_col = C_MUTED; }
            dirty = true;
        }
        if (ev == EV_SELECT)
        {
            int p = pal[pal_sel];
            if (p == EXTRA_CLEAR) { plen = 0; cur = 0; top = 0; if (turtle) turtle_reset(); else level_start(); }
            else if (p == EXTRA_EX) { ex = (ex + 1) % 5; example(ex); turtle_reset(); msg = "An example: press MENU"; msg_until = millis() + 2000; msg_col = C_YELLOW; }
            else if (plen < MAXP - 2) { insert(p); SFX_SELECT(); }
            dirty = true;
        }
        // hold B = back to the level list
        static int64_t b_since;
        if (input_btn(BTN_B) || input_btn(BTN_GPIO3)) { if (!b_since) b_since = millis(); } else b_since = 0;
        if (b_since && millis() - b_since > 900) { b_since = 0; while (input_btn(BTN_B) || input_btn(BTN_GPIO3)) vTaskDelay(10); input_poll(); goto again; }

        if (ev == EV_SELECT_LONG && plen > 0)
        {
            // run the program, block by block
            if (turtle) turtle_reset(); else level_start();
            run_reset();
            bool ok = true;
            int steps = 0;
            while (1)
            {
                int i = run_next();
                if (i < 0) break;
                ok = exec(i);
                steps++;
                draw(i, NULL, 0);
                input_event_t e2 = input_poll();
                if (e2 == EV_SELECT_LONG || e2 == EV_STOP) { ok = true; msg = "Stopped"; msg_col = C_MUTED; break; }
                if (!ok) break;
                if (!turtle && stars_left == 0) break;
                vTaskDelay(pdMS_TO_TICKS(turtle ? 30 : 300));
                if (steps > 3000) break;
            }
            msg_until = millis() + 3500;
            if (turtle) { if (!msg || strcmp(msg, "Stopped")) { msg = "Done! Change a number and run it again"; msg_col = C_GREEN; } }
            else if (!ok) { msg = "Bump! The robot hit a wall"; msg_col = C_RED; sfx_tone(160, 200); }
            else if (stars_left == 0)
            {
                int blocks = plen;
                int st = blocks <= LEVELS[level].best ? 3 : blocks <= LEVELS[level].best + 3 ? 2 : 1;
                int done = score_load("codelab", 0);
                if (level + 1 > done) score_save("codelab", level + 1);
                sfx_play(SFX_WIN);
                char l1[48], l2[48];
                snprintf(l1, sizeof(l1), "%s  (%d blocks)", st == 3 ? "* * *" : st == 2 ? "* *" : "*", blocks);
                snprintf(l2, sizeof(l2), st == 3 ? "Perfect code!" : "Can you do it with %d blocks?", LEVELS[level].best);
                draw(-1, NULL, 0);
                if (!game_over_panel("LEVEL DONE!", l1, l2, st == 3)) return;
                if (level + 1 < NLEVELS) { level++; plen = 0; cur = 0; top = 0; level_start(); msg = NULL; }
                else { msg = "You finished every level! Try the turtle"; msg_col = C_GREEN; }
            }
            else { msg = "Not there yet... add more blocks"; msg_col = C_ORANGE; }
            dirty = true;
        }
        if (msg && millis() > msg_until) { msg = NULL; dirty = true; }
        if (dirty) { draw(-1, msg, msg_col); dirty = false; }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
