// Memory: four colored lights, each with its own sound. Watch the pattern, then repeat it by pushing the
// joystick towards the lights (up / right / down / left). Every round the pattern gets one longer.
#include "games.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>

#define MAXSEQ 100
static const int TONES[4] = {392, 523, 659, 784};          // up, right, down, left
static const uint32_t ON[4] = {0x55DB9A, 0xFF6868, 0x5AA9FF, 0xFFE066};
static const uint32_t OFF[4] = {0x1F4A38, 0x4A2328, 0x1E3A5C, 0x4A4220};
static uint8_t seq[MAXSEQ];
static int len, best;

static void draw(int lit, const char *msg, const char *msg2)
{
    gfx_clear(C_BG);
    gfx_rect(0, 0, SCREEN_W, 24, C_HEADER);
    gfx_rect(0, 24, SCREEN_W, 2, C_PINK);
    gfx_text(10, 4, "MEMORY", F_BOLD, C_PINK, 0);
    char t[32];
    snprintf(t, sizeof(t), "Round %d   Best %d", len, best);
    gfx_text(310 - gfx_text_width(t, F_NORMAL), 4, t, F_NORMAL, C_WHITE, 0);
    int cx = 110, cy = 132;
    // the four pads around a middle circle
    static const int dx[4] = {0, 1, 0, -1}, dy[4] = {-1, 0, 1, 0};
    for (int i = 0; i < 4; i++)
    {
        int x = cx + dx[i] * 52, y = cy + dy[i] * 52;
        uint16_t c = HEX(i == lit ? ON[i] : OFF[i]);
        if (i == lit) gfx_circle(x, y, 38, HEX(0xFFFFFF));
        gfx_circle(x, y, 34, c);
    }
    gfx_circle(cx, cy, 20, C_HEADER);
    gfx_triangle(cx, cy - 10, cx - 6, cy - 2, cx + 6, cy - 2, C_DIM);
    gfx_triangle(cx, cy + 10, cx - 6, cy + 2, cx + 6, cy + 2, C_DIM);
    if (msg) gfx_text(222, 100, msg, F_BOLD, C_WHITE, 96);
    if (msg2) gfx_text(222, 124, msg2, F_SMALL, C_MUTED, 96);
    gfx_text(222, 206, "Hold: menu", F_SMALL, C_DIM, 0);
    game_frame();
}

static void flash(int i, int ms, const char *msg, const char *msg2)
{
    draw(i, msg, msg2);
    sfx_tone(TONES[i], ms);
    vTaskDelay(pdMS_TO_TICKS(ms));
    draw(-1, msg, msg2);
}

void game_memory(void)
{
    best = score_load("memory", 0);
restart:
    len = 0;
    draw(-1, "Watch...", NULL);
    vTaskDelay(pdMS_TO_TICKS(700));
    while (1)
    {
        if (len < MAXSEQ) seq[len++] = rnd(4);
        // show the pattern (faster in later rounds)
        int on = len < 6 ? 420 : len < 12 ? 320 : 240;
        draw(-1, "Watch...", NULL);
        vTaskDelay(pdMS_TO_TICKS(450));
        for (int i = 0; i < len; i++)
        {
            flash(seq[i], on, "Watch...", NULL);
            vTaskDelay(pdMS_TO_TICKS(on / 3));
        }
        // your turn
        int pos = 0;
        bool stick_free = false;
        draw(-1, "Your turn!", "Push the stick to each light");
        while (pos < len)
        {
            input_event_t ev = game_input();
            if (input_dir_now() == EV_NONE) stick_free = true;
            if (ev == EV_SELECT_LONG)
            {
                pause_result_t r = game_pause_menu("MEMORY");
                if (r == PAUSE_QUIT) return;
                if (r == PAUSE_RESTART) goto restart;
                draw(-1, "Your turn!", NULL);
                continue;
            }
            int pad = -1;
            if (stick_free && ev == EV_UP) pad = 0;
            if (stick_free && ev == EV_RIGHT) pad = 1;
            if (stick_free && ev == EV_DOWN) pad = 2;
            if (stick_free && ev == EV_LEFT) pad = 3;
            if (pad >= 0)
            {
                stick_free = false;
                if (pad != seq[pos])
                {
                    draw(seq[pos], "Oops!", "That light was next");
                    sfx_play(SFX_LOSE);
                    vTaskDelay(pdMS_TO_TICKS(900));
                    int reached = len - 1;
                    bool nb = reached > best;
                    if (nb) { best = reached; score_save("memory", best); }
                    char l1[32], l2[32];
                    snprintf(l1, sizeof(l1), "You remembered %d", reached);
                    snprintf(l2, sizeof(l2), nb ? "NEW BEST!" : "Best %d", best);
                    if (!game_over_panel("GAME OVER", l1, l2, nb)) return;
                    goto restart;
                }
                flash(pad, 180, "Your turn!", NULL);
                pos++;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        draw(-1, "Good!", NULL);
        if (len % 5 == 0) sfx_play(SFX_LEVEL); else SFX_POINT();
        vTaskDelay(pdMS_TO_TICKS(600));
    }
}
