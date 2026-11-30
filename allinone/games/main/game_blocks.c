// Blocks: pieces fall, full rows disappear.
// Left/Right move, Down = faster, Up or Click = rotate, Stop button = drop, hold Click = pause.
#include "games.h"
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define BW 10
#define BH 20
#define CELL 11
#define BX 16
#define BY 10

static uint8_t board[BH][BW];   // 0 = empty, 1..7 = piece color
static const uint16_t colors[8] = {0, HEX(0x39D6C2), HEX(0xFFE066), HEX(0xB98CFF), HEX(0x55DB9A),
                                   HEX(0xFF6868), HEX(0x5AA9FF), HEX(0xFFB454)};

// 7 shapes, each as 4 cells in a 4x4 box (rotation 0)
static const int8_t shapes[7][4][2] = {
    {{0, 1}, {1, 1}, {2, 1}, {3, 1}}, // long
    {{1, 0}, {2, 0}, {1, 1}, {2, 1}}, // square
    {{1, 0}, {0, 1}, {1, 1}, {2, 1}}, // T
    {{1, 0}, {2, 0}, {0, 1}, {1, 1}}, // S
    {{0, 0}, {1, 0}, {1, 1}, {2, 1}}, // Z
    {{0, 0}, {0, 1}, {1, 1}, {2, 1}}, // J
    {{2, 0}, {0, 1}, {1, 1}, {2, 1}}, // L
};

typedef struct { int type, rot, x, y; } piece_t;
static piece_t cur;
static int next_type, bag[7], bag_left;
static int score, lines, level, best;

static void cells(const piece_t *p, int out[4][2])
{
    for (int i = 0; i < 4; i++)
    {
        int x = shapes[p->type][i][0], y = shapes[p->type][i][1];
        int size = p->type == 0 ? 4 : p->type == 1 ? 4 : 3;
        for (int r = 0; r < p->rot; r++) { int t = x; x = size - 1 - y; y = t; }
        if (p->type == 1) { x = shapes[1][i][0]; y = shapes[1][i][1]; } // square doesn't turn
        out[i][0] = p->x + x;
        out[i][1] = p->y + y;
    }
}

static bool fits(const piece_t *p)
{
    int c[4][2];
    cells(p, c);
    for (int i = 0; i < 4; i++)
    {
        if (c[i][0] < 0 || c[i][0] >= BW || c[i][1] >= BH) return false;
        if (c[i][1] >= 0 && board[c[i][1]][c[i][0]]) return false;
    }
    return true;
}

static int take_from_bag(void)
{
    if (bag_left == 0)
    {
        for (int i = 0; i < 7; i++) bag[i] = i;
        for (int i = 6; i > 0; i--) { int j = rnd(i + 1), t = bag[i]; bag[i] = bag[j]; bag[j] = t; }
        bag_left = 7;
    }
    return bag[--bag_left];
}

static bool spawn(void)
{
    cur = (piece_t){.type = next_type, .rot = 0, .x = 3, .y = -1};
    next_type = take_from_bag();
    return fits(&cur);
}

static int drop_interval(void)
{
    int ms = 800 - (level - 1) * 65;
    return ms < 90 ? 90 : ms;
}

static void lock_piece(void)
{
    int c[4][2];
    cells(&cur, c);
    for (int i = 0; i < 4; i++)
        if (c[i][1] >= 0) board[c[i][1]][c[i][0]] = cur.type + 1;
    int cleared = 0;
    for (int y = BH - 1; y >= 0; y--)
    {
        bool full = true;
        for (int x = 0; x < BW; x++) if (!board[y][x]) full = false;
        if (full)
        {
            memmove(board[1], board[0], y * BW);
            memset(board[0], 0, BW);
            cleared++;
            y++;
        }
    }
    static const int pts[5] = {0, 100, 300, 500, 800};
    score += pts[cleared] * level;
    lines += cleared;
    if (cleared)
    {
        if (lines / 10 + 1 > level) { level = lines / 10 + 1; sfx_play(SFX_LEVEL); }
        else sfx_tone(cleared == 4 ? 1318 : 988, 90);
    }
    else
        sfx_tone(220, 20);
}

static void draw_cell(int px, int py, int color)
{
    gfx_round_rect(px, py, CELL - 1, CELL - 1, 2, colors[color]);
    gfx_rect(px + 2, py + 2, 3, 2, C_WHITE);
}

static void draw(void)
{
    gfx_clear(C_BG);
    gfx_frame(BX - 3, BY - 3, BW * CELL + 5, BH * CELL + 5, 2, C_LINE);
    for (int y = 0; y < BH; y++)
        for (int x = 0; x < BW; x++)
            if (board[y][x]) draw_cell(BX + x * CELL, BY + y * CELL, board[y][x]);

    // ghost: where the piece will land
    piece_t g = cur;
    while (1) { g.y++; if (!fits(&g)) { g.y--; break; } }
    int c[4][2];
    cells(&g, c);
    for (int i = 0; i < 4; i++)
        if (c[i][1] >= 0) gfx_frame(BX + c[i][0] * CELL, BY + c[i][1] * CELL, CELL - 1, CELL - 1, 1, C_DIM);
    cells(&cur, c);
    for (int i = 0; i < 4; i++)
        if (c[i][1] >= 0) draw_cell(BX + c[i][0] * CELL, BY + c[i][1] * CELL, cur.type + 1);

    // side panel
    int sx = 150;
    gfx_text(sx, 10, "BLOCKS", F_BOLD, C_ACCENT, 0);
    gfx_round_rect(sx, 34, 74, 50, 8, C_CARD);
    gfx_text(sx + 8, 37, "NEXT", F_SMALL, C_MUTED, 0);
    piece_t n = {.type = next_type, .rot = 0, .x = 0, .y = 0};
    cells(&n, c);
    for (int i = 0; i < 4; i++)
        draw_cell(sx + 16 + c[i][0] * CELL, 52 + c[i][1] * CELL, n.type + 1);
    char t[32];
    const char *labels[] = {"SCORE", "LINES", "LEVEL", "BEST"};
    int vals[] = {score, lines, level, best > score ? best : score};
    for (int i = 0; i < 4; i++)
    {
        gfx_text(sx, 94 + i * 30, labels[i], F_SMALL, C_MUTED, 0);
        snprintf(t, sizeof(t), "%d", vals[i]);
        gfx_text(sx, 106 + i * 30, t, F_BOLD, i == 3 ? C_YELLOW : C_WHITE, 0);
    }
    gfx_text(sx, 214, "Up/Click: turn  Stop: drop", F_SMALL, C_DIM, 0);
    gfx_text(sx, 226, "Hold click: pause", F_SMALL, C_DIM, 0);
    game_frame();
}

static void reset(void)
{
    memset(board, 0, sizeof(board));
    score = lines = 0;
    level = 1;
    bag_left = 0;
    next_type = take_from_bag();
    spawn();
}

static void rotate(void)
{
    piece_t p = cur;
    p.rot = (p.rot + 1) % 4;
    static const int kicks[] = {0, -1, 1, -2, 2};
    for (int k = 0; k < 5; k++)
    {
        piece_t q = p;
        q.x += kicks[k];
        if (fits(&q)) { cur = q; SFX_MOVE(); return; }
    }
}

void game_blocks(void)
{
    best = score_load("blocks", 0);
    reset();
    int64_t next_fall = millis() + drop_interval(), next_shift = 0;
    input_event_t held = EV_NONE;
    while (1)
    {
        int64_t now = millis();
        input_event_t ev = game_input();
        if (ev == EV_SELECT_LONG)
        {
            pause_result_t r = game_pause_menu("BLOCKS");
            if (r == PAUSE_QUIT) return;
            if (r == PAUSE_RESTART) reset();
            next_fall = millis() + drop_interval();
            continue;
        }
        if (ev == EV_SELECT || ev == EV_UP) rotate();
        if (ev == EV_STOP) // hard drop
        {
            while (1) { cur.y++; if (!fits(&cur)) { cur.y--; break; } score += 2; }
            next_fall = 0;
        }

        // move left/right/down with our own fast repeat
        input_event_t d = input_dir_now();
        if (d == EV_LEFT || d == EV_RIGHT || d == EV_DOWN)
        {
            if (d != held) { held = d; next_shift = now; }
            if (now >= next_shift)
            {
                piece_t p = cur;
                if (d == EV_LEFT) p.x--;
                else if (d == EV_RIGHT) p.x++;
                else p.y++;
                if (fits(&p))
                {
                    cur = p;
                    if (d == EV_DOWN) { score += 1; next_fall = now + drop_interval(); }
                    else SFX_MOVE();
                }
                next_shift = now + (next_shift == now && d != EV_DOWN ? 170 : 45);
            }
        }
        else held = EV_NONE;

        if (now >= next_fall)
        {
            piece_t p = cur;
            p.y++;
            if (fits(&p)) cur = p;
            else
            {
                lock_piece();
                if (!spawn())
                {
                    draw();
                    sfx_play(SFX_LOSE);
                    bool nb = score > best;
                    if (nb) { best = score; score_save("blocks", best); }
                    char l1[32], l2[32];
                    snprintf(l1, sizeof(l1), "Score %d   Lines %d", score, lines);
                    snprintf(l2, sizeof(l2), nb ? "NEW BEST SCORE!" : "Best %d", best);
                    if (!game_over_panel("GAME OVER", l1, l2, nb)) return;
                    reset();
                }
            }
            next_fall = millis() + drop_interval();
        }
        draw();
    }
}
