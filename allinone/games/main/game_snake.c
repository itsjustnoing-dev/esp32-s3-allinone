// Snake: steer with the joystick, eat food to grow. Hold click = pause.
#include "games.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>

#define GW 32
#define GH 21
#define CS 10
#define TOP 30
#define MAXLEN (GW * GH)

static EXT_RAM_BSS_ATTR int16_t sx[MAXLEN], sy[MAXLEN];
static int len, dir_x, dir_y, food_x, food_y, score, best, bonus_x, bonus_y, bonus_left;

static bool on_snake(int x, int y, int from)
{
    for (int i = from; i < len; i++)
        if (sx[i] == x && sy[i] == y) return true;
    return false;
}

static void place(int *fx, int *fy)
{
    do { *fx = rnd(GW); *fy = rnd(GH); } while (on_snake(*fx, *fy, 0));
}

static void reset(void)
{
    len = 4;
    for (int i = 0; i < len; i++) { sx[i] = 8 - i; sy[i] = GH / 2; }
    dir_x = 1; dir_y = 0;
    score = 0;
    bonus_left = 0;
    place(&food_x, &food_y);
}

static void draw(void)
{
    gfx_clear(C_BG);
    gfx_rect(0, 0, SCREEN_W, TOP - 2, C_HEADER);
    gfx_rect(0, TOP - 2, SCREEN_W, 2, C_GREEN);
    char t[48];
    gfx_text(10, 6, "SNAKE", F_BOLD, C_GREEN, 0);
    snprintf(t, sizeof(t), "Score %d   Best %d", score, best > score ? best : score);
    gfx_text(310 - gfx_text_width(t, F_NORMAL), 6, t, F_NORMAL, C_WHITE, 0);
    // food
    gfx_circle(food_x * CS + CS / 2, TOP + food_y * CS + CS / 2, 4, C_RED);
    gfx_rect(food_x * CS + 5, TOP + food_y * CS, 2, 3, C_GREEN);
    if (bonus_left > 0)
        gfx_round_rect(bonus_x * CS, TOP + bonus_y * CS, CS, CS, 3, (bonus_left / 4) % 2 ? C_YELLOW : C_ORANGE);
    // snake (head brighter)
    for (int i = len - 1; i >= 0; i--)
    {
        uint16_t c = i == 0 ? C_WHITE : (i % 2 ? C_GREEN : HEX(0x3FB883));
        gfx_round_rect(sx[i] * CS, TOP + sy[i] * CS, CS - 1, CS - 1, 3, c);
    }
    // eyes
    gfx_rect(sx[0] * CS + 3 + dir_x * 2, TOP + sy[0] * CS + 3 + dir_y * 2, 2, 2, C_BG);
    game_frame();
}

void game_snake(void)
{
    best = score_load("snake", 0);
    reset();
    int64_t next_step = millis() + 500;
    int want_x = dir_x, want_y = dir_y;
    while (1)
    {
        input_event_t ev = game_input();
        if (ev == EV_SELECT_LONG)
        {
            pause_result_t r = game_pause_menu("SNAKE");
            if (r == PAUSE_QUIT) return;
            if (r == PAUSE_RESTART) { reset(); want_x = dir_x; want_y = dir_y; }
            next_step = millis() + 300;
            continue;
        }
        input_event_t d = input_dir_now();
        if (d == EV_UP && dir_y == 0) { want_x = 0; want_y = -1; }
        if (d == EV_DOWN && dir_y == 0) { want_x = 0; want_y = 1; }
        if (d == EV_LEFT && dir_x == 0) { want_x = -1; want_y = 0; }
        if (d == EV_RIGHT && dir_x == 0) { want_x = 1; want_y = 0; }

        if (millis() >= next_step)
        {
            dir_x = want_x; dir_y = want_y;
            int nx = sx[0] + dir_x, ny = sy[0] + dir_y;
            bool eat = nx == food_x && ny == food_y;
            bool eat_bonus = bonus_left > 0 && nx == bonus_x && ny == bonus_y;
            if (nx < 0 || ny < 0 || nx >= GW || ny >= GH || on_snake(nx, ny, 0) && !(nx == sx[len - 1] && ny == sy[len - 1] && !eat))
            {
                draw();
                sfx_play(SFX_LOSE);
                bool nb = score > best;
                if (nb) { best = score; score_save("snake", best); }
                char l1[32], l2[32];
                snprintf(l1, sizeof(l1), "Score %d   Length %d", score, len);
                snprintf(l2, sizeof(l2), nb ? "NEW BEST SCORE!" : "Best %d", best);
                if (!game_over_panel("GAME OVER", l1, l2, nb)) return;
                reset();
                want_x = dir_x; want_y = dir_y;
                next_step = millis() + 500;
                continue;
            }
            int grow = eat ? 1 : eat_bonus ? 3 : 0;
            int newlen = len + grow < MAXLEN ? len + grow : len;
            memmove(sx + 1, sx, (newlen - 1) * sizeof(sx[0]));
            memmove(sy + 1, sy, (newlen - 1) * sizeof(sy[0]));
            sx[0] = nx; sy[0] = ny;
            len = newlen;
            if (eat)
            {
                score += 10;
                SFX_POINT();
                place(&food_x, &food_y);
                if (!bonus_left && rnd(5) == 0) { place(&bonus_x, &bonus_y); bonus_left = 60; }
            }
            if (eat_bonus) { score += 50; bonus_left = 0; sfx_play(SFX_LEVEL); }
            if (bonus_left > 0) bonus_left--;
            int speed = 140 - len * 2;
            next_step = millis() + (speed < 55 ? 55 : speed);
            draw();
        }
        else
            vTaskDelay(pdMS_TO_TICKS(5));
    }
}
