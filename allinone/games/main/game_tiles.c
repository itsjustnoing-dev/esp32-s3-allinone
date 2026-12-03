// Tiles: push the joystick to slide all tiles. Two equal tiles that bump together merge into one
// (2+2 = 4, 4+4 = 8 ...). Try to make 2048! GPIO3 / B = undo the last move. Hold click = pause.
#include "games.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>

#define N 4
#define CELL 50
#define GAP 5
#define GX 12
#define GY 30

static int g[N][N], undo_g[N][N], score, undo_score, best;
static bool can_undo, won_shown;
static int new_r = -1, new_c = -1;

static uint16_t tile_color(int v)
{
    switch (v)
    {
    case 2: return HEX(0x2B4A6B);
    case 4: return HEX(0x33618A);
    case 8: return HEX(0xFFB454);
    case 16: return HEX(0xFF9548);
    case 32: return HEX(0xFF7360);
    case 64: return HEX(0xFF5050);
    case 128: return HEX(0xFFE066);
    case 256: return HEX(0xF4D35E);
    case 512: return HEX(0x55DB9A);
    case 1024: return HEX(0x39D6C2);
    case 2048: return HEX(0xB98CFF);
    default: return HEX(0xFF7EB6);
    }
}

static void add_random(void)
{
    int free_cells[N * N], n = 0;
    for (int r = 0; r < N; r++) for (int c = 0; c < N; c++) if (!g[r][c]) free_cells[n++] = r * N + c;
    if (!n) return;
    int k = free_cells[rnd(n)];
    new_r = k / N; new_c = k % N;
    g[new_r][new_c] = rnd(10) == 0 ? 4 : 2;
}

static void reset(void)
{
    memset(g, 0, sizeof(g));
    score = 0; can_undo = false; won_shown = false;
    add_random(); add_random();
}

static bool can_move(void)
{
    for (int r = 0; r < N; r++)
        for (int c = 0; c < N; c++)
        {
            if (!g[r][c]) return true;
            if (c + 1 < N && g[r][c] == g[r][c + 1]) return true;
            if (r + 1 < N && g[r][c] == g[r + 1][c]) return true;
        }
    return false;
}

// Slides everything towards (dr, dc). Returns true when something moved.
static bool slide(int dr, int dc, int *merged_best)
{
    bool moved = false, merged[N][N] = {{0}};
    for (int pass = 0; pass < N; pass++)
        for (int i = 0; i < N; i++)
            for (int j = 0; j < N; j++)
            {
                // walk from the far edge so tiles move as far as they can
                int r = dr > 0 ? N - 1 - i : i, c = dc > 0 ? N - 1 - j : j;
                int nr = r + dr, nc = c + dc;
                if (!g[r][c] || nr < 0 || nc < 0 || nr >= N || nc >= N) continue;
                if (!g[nr][nc]) { g[nr][nc] = g[r][c]; g[r][c] = 0; merged[nr][nc] = merged[r][c]; merged[r][c] = false; moved = true; }
                else if (g[nr][nc] == g[r][c] && !merged[nr][nc] && !merged[r][c])
                {
                    g[nr][nc] *= 2; g[r][c] = 0; merged[nr][nc] = true; moved = true;
                    score += g[nr][nc];
                    if (g[nr][nc] > *merged_best) *merged_best = g[nr][nc];
                }
            }
    return moved;
}

static void draw(void)
{
    gfx_clear(C_BG);
    gfx_rect(0, 0, SCREEN_W, 24, C_HEADER);
    gfx_rect(0, 24, SCREEN_W, 2, C_ORANGE);
    gfx_text(10, 4, "TILES", F_BOLD, C_ORANGE, 0);
    gfx_round_rect(GX - 4, GY - 4, N * CELL + (N - 1) * GAP + 8, N * CELL + (N - 1) * GAP + 8, 10, C_HEADER);
    for (int r = 0; r < N; r++)
        for (int c = 0; c < N; c++)
        {
            int x = GX + c * (CELL + GAP), y = GY + r * (CELL + GAP), v = g[r][c];
            if (!v) { gfx_round_rect(x, y, CELL, CELL, 8, C_CARD); continue; }
            bool fresh = r == new_r && c == new_c;
            gfx_round_rect(x + (fresh ? 3 : 0), y + (fresh ? 3 : 0), CELL - (fresh ? 6 : 0), CELL - (fresh ? 6 : 0), 8, tile_color(v));
            char t[8];
            snprintf(t, sizeof(t), "%d", v);
            uint16_t fg = v >= 8 && v <= 256 ? C_SEL_TEXT : C_WHITE;
            if (v < 100)
                gfx_text_big(x + CELL / 2 - gfx_text_width(t, F_BOLD), y + CELL / 2 - F_BOLD->height, t, F_BOLD, fg, 2);
            else
                gfx_text_center(x + CELL / 2, y + CELL / 2 - 8, t, v < 10000 ? F_BOLD : F_SMALL, fg);
        }
    // side panel
    int sx = 236;
    char t[24];
    gfx_round_rect(sx, 32, 76, 46, 8, C_CARD);
    gfx_text(sx + 8, 36, "SCORE", F_SMALL, C_MUTED, 0);
    snprintf(t, sizeof(t), "%d", score);
    gfx_text(sx + 8, 54, t, F_BOLD, C_WHITE, 64);
    gfx_round_rect(sx, 84, 76, 46, 8, C_CARD);
    gfx_text(sx + 8, 88, "BEST", F_SMALL, C_MUTED, 0);
    snprintf(t, sizeof(t), "%d", best > score ? best : score);
    gfx_text(sx + 8, 106, t, F_BOLD, C_YELLOW, 64);
    gfx_text(sx, 146, "Stick: slide", F_SMALL, C_DIM, 0);
    gfx_text(sx, 162, can_undo ? "C: undo" : "C: (undo)", F_SMALL, can_undo ? C_ACCENT : C_DIM, 0);
    gfx_text(sx, 178, "Hold: menu", F_SMALL, C_DIM, 0);
    game_frame();
}

void game_tiles(void)
{
    best = score_load("tiles", 0);
    reset();
    bool stick_free = true;
    draw();
    while (1)
    {
        input_event_t ev = game_input();
        if (input_dir_now() == EV_NONE) stick_free = true;
        if (ev == EV_SELECT_LONG)
        {
            pause_result_t r = game_pause_menu("TILES");
            if (r == PAUSE_QUIT) return;
            if (r == PAUSE_RESTART) reset();
            draw();
            continue;
        }
        if (ev == EV_STOP && can_undo)
        {
            memcpy(g, undo_g, sizeof(g));
            score = undo_score;
            can_undo = false;
            new_r = -1;
            sfx_tone(500, 30);
            draw();
            continue;
        }
        int dr = 0, dc = 0;
        if (stick_free && (ev == EV_UP || ev == EV_DOWN || ev == EV_LEFT || ev == EV_RIGHT))
        {
            stick_free = false;   // one slide per push
            dr = ev == EV_UP ? -1 : ev == EV_DOWN ? 1 : 0;
            dc = ev == EV_LEFT ? -1 : ev == EV_RIGHT ? 1 : 0;
        }
        if (dr || dc)
        {
            int before[N][N], bs = score, top = 0;
            memcpy(before, g, sizeof(g));
            if (slide(dr, dc, &top))
            {
                memcpy(undo_g, before, sizeof(g));
                undo_score = bs;
                can_undo = true;
                add_random();
                if (top >= 8) sfx_tone(400 + top / 4 > 1500 ? 1500 : 400 + top / 4, 40); else SFX_MOVE();
                if (score > best) { best = score; score_save("tiles", best); }
                draw();
                if (top == 2048 && !won_shown)
                {
                    won_shown = true;
                    sfx_play(SFX_WIN);
                    if (!game_over_panel("2048!", "You made the 2048 tile!", "Play again, or Quit to keep it", true)) return;
                    reset();
                    draw();
                }
                else if (!can_move())
                {
                    sfx_play(SFX_LOSE);
                    char l1[32], l2[32];
                    snprintf(l1, sizeof(l1), "Score %d", score);
                    snprintf(l2, sizeof(l2), "Best %d", best);
                    if (!game_over_panel("NO MORE MOVES", l1, l2, score >= best && score > 0)) return;
                    reset();
                    draw();
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
