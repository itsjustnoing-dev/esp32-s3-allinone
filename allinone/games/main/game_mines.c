// Mines: reveal every square that has no mine. Numbers tell how many mines touch a square.
// Joystick = move, Click = open, Stop button = flag, hold Click = pause.
#include "games.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define MW 16
#define MH 10
#define CS 20
#define TOP 38
#define MINES 22

static uint8_t mine[MH][MW], open_[MH][MW], flag[MH][MW], num[MH][MW];
static int cx, cy, opened, flags, best;
static bool placed, dead, won;
static int64_t start_ms, end_ms;

static const uint16_t num_colors[9] = {0, HEX(0x5AA9FF), HEX(0x55DB9A), HEX(0xFF6868), HEX(0xB98CFF),
                                       HEX(0xFFB454), HEX(0x39D6C2), HEX(0xFFFFFF), HEX(0x91A9C2)};

static void reset(void)
{
    memset(mine, 0, sizeof(mine)); memset(open_, 0, sizeof(open_));
    memset(flag, 0, sizeof(flag)); memset(num, 0, sizeof(num));
    cx = MW / 2; cy = MH / 2;
    opened = flags = 0;
    placed = dead = won = false;
    start_ms = end_ms = 0;
}

static void place_mines(int safe_x, int safe_y) // first click is always safe
{
    for (int n = 0; n < MINES;)
    {
        int x = rnd(MW), y = rnd(MH);
        if (mine[y][x] || (abs(x - safe_x) <= 1 && abs(y - safe_y) <= 1)) continue;
        mine[y][x] = 1;
        n++;
    }
    for (int y = 0; y < MH; y++)
        for (int x = 0; x < MW; x++)
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++)
                {
                    int nx = x + dx, ny = y + dy;
                    if (nx >= 0 && ny >= 0 && nx < MW && ny < MH && mine[ny][nx]) num[y][x]++;
                }
    placed = true;
    start_ms = millis();
}

static void reveal(int x, int y)
{
    // flood fill with a small stack
    static EXT_RAM_BSS_ATTR int16_t stack[MW * MH * 2][2];
    int sp = 0;
    stack[sp][0] = x; stack[sp][1] = y; sp++;
    while (sp)
    {
        sp--;
        int px = stack[sp][0], py = stack[sp][1];
        if (px < 0 || py < 0 || px >= MW || py >= MH || open_[py][px] || flag[py][px]) continue;
        open_[py][px] = 1;
        opened++;
        if (num[py][px] == 0 && !mine[py][px])
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++)
                    if ((dx || dy) && sp < MW * MH * 2 - 1) { stack[sp][0] = px + dx; stack[sp][1] = py + dy; sp++; }
    }
}

static void draw(void)
{
    gfx_clear(C_BG);
    gfx_rect(0, 0, SCREEN_W, TOP - 4, C_HEADER);
    gfx_rect(0, TOP - 4, SCREEN_W, 2, C_ACCENT);
    char t[48];
    gfx_text(10, 8, "MINES", F_BOLD, C_ACCENT, 0);
    snprintf(t, sizeof(t), "Mines %d", MINES - flags);
    gfx_text(96, 9, t, F_NORMAL, C_RED, 0);
    int secs = placed ? (int)(((end_ms ? end_ms : millis()) - start_ms) / 1000) : 0;
    snprintf(t, sizeof(t), "Time %d", secs);
    gfx_text(186, 9, t, F_NORMAL, C_WHITE, 0);
    if (best > 0) { snprintf(t, sizeof(t), "Best %d", best); gfx_text(258, 9, t, F_SMALL, C_YELLOW, 0); }

    for (int y = 0; y < MH; y++)
        for (int x = 0; x < MW; x++)
        {
            int px = x * CS, py = TOP + y * CS;
            bool show_mine = (dead || won) && mine[y][x];
            if (open_[y][x] || show_mine)
            {
                gfx_rect(px, py, CS - 1, CS - 1, HEX(0x0D1A2B));
                if (mine[y][x])
                {
                    gfx_circle(px + 9, py + 9, 5, dead && open_[y][x] ? C_RED : C_WHITE);
                    gfx_rect(px + 3, py + 9, 13, 1, C_WHITE); gfx_rect(px + 9, py + 3, 1, 13, C_WHITE);
                }
                else if (num[y][x])
                {
                    char n[2] = {'0' + num[y][x], 0};
                    gfx_text_center(px + 10, py + 1, n, F_BOLD, num_colors[num[y][x]]);
                }
            }
            else
            {
                gfx_round_rect(px, py, CS - 1, CS - 1, 3, C_CARD2);
                gfx_rect(px + 2, py + 1, CS - 6, 1, HEX(0x2A4466));
                if (flag[y][x])
                {
                    gfx_rect(px + 7, py + 4, 2, 12, C_WHITE);
                    gfx_triangle(px + 9, py + 4, px + 9, py + 10, px + 15, py + 7, C_RED);
                }
            }
        }
    // cursor
    gfx_frame(cx * CS - 1, TOP + cy * CS - 1, CS + 1, CS + 1, 2, C_YELLOW);
    game_frame();
}

void game_mines(void)
{
    best = score_load("mines", 0);
    reset();
    while (1)
    {
        input_event_t ev = game_input();
        if (ev == EV_SELECT_LONG)
        {
            int64_t paused = millis();
            pause_result_t r = game_pause_menu("MINES");
            if (r == PAUSE_QUIT) return;
            if (r == PAUSE_RESTART) reset();
            else if (placed) start_ms += millis() - paused;
        }
        if (ev == EV_UP && cy > 0) cy--;
        if (ev == EV_DOWN && cy < MH - 1) cy++;
        if (ev == EV_LEFT && cx > 0) cx--;
        if (ev == EV_RIGHT && cx < MW - 1) cx++;
        if (ev == EV_UP || ev == EV_DOWN || ev == EV_LEFT || ev == EV_RIGHT) SFX_MOVE();
        if (ev == EV_STOP && !open_[cy][cx])
        {
            flag[cy][cx] = !flag[cy][cx];
            flags += flag[cy][cx] ? 1 : -1;
            sfx_tone(flag[cy][cx] ? 1200 : 600, 30);
        }
        if (ev == EV_SELECT && !flag[cy][cx] && !open_[cy][cx])
        {
            if (!placed) place_mines(cx, cy);
            if (mine[cy][cx]) { open_[cy][cx] = 1; dead = true; }
            else { reveal(cx, cy); SFX_HIT(); }
            if (!dead && opened == MW * MH - MINES) won = true;
        }
        if (dead || won)
        {
            end_ms = millis();
            draw();
            int secs = (int)((end_ms - start_ms) / 1000);
            bool nb = won && (best == 0 || secs < best);
            if (nb) { best = secs; score_save("mines", best); }
            sfx_play(won ? SFX_WIN : SFX_LOSE);
            char l1[32], l2[32];
            snprintf(l1, sizeof(l1), won ? "Cleared in %d s" : "Boom! %d s", secs);
            snprintf(l2, sizeof(l2), nb ? "NEW BEST TIME!" : best ? "Best %d s" : "", best);
            if (!game_over_panel(won ? "YOU WIN!" : "GAME OVER", l1, l2, nb)) return;
            reset();
        }
        draw();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
