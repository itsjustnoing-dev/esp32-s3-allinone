// Hopper: a little bird hops through the gaps between pillars. Click, A, B or GPIO3 = hop.
// Every pillar you pass is a point; the gaps get smaller the further you go. Hold click = pause.
#include "games.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>

#define TOP 26
#define BIRD_X 80
#define NPIL 3
#define PIL_W 34
#define SPACING 130

static float by, vy, scroll;
static int pil_x[NPIL], pil_gap[NPIL], pil_size[NPIL];
static bool pil_passed[NPIL];
static int score, best;
static bool started;

static void new_pillar(int i, int x)
{
    pil_x[i] = x;
    pil_size[i] = 78 - score / 3 * 2;
    if (pil_size[i] < 54) pil_size[i] = 54;
    pil_gap[i] = TOP + 24 + rnd(SCREEN_H - TOP - 48 - pil_size[i]);
    pil_passed[i] = false;
}

static void reset(void)
{
    by = 120; vy = 0; score = 0; started = false; scroll = 0;
    for (int i = 0; i < NPIL; i++) new_pillar(i, SCREEN_W + 40 + i * SPACING);
}

static void draw(void)
{
    // sky, far hills (move slowly) and ground
    gfx_clear(HEX(0x10243C));
    for (int i = 0; i < 6; i++)
    {
        int hx = (int)(i * 70 - (int)(scroll * 0.3f) % 70) - 20;
        gfx_circle(hx + 35, SCREEN_H + 10, 50, HEX(0x173352));
    }
    for (int i = 0; i < 12; i++) gfx_rect((i * 53 + 17) % SCREEN_W, TOP + 10 + (i * 37) % 120, 2, 2, HEX(0x3A5878));
    for (int i = 0; i < NPIL; i++)
    {
        int x = pil_x[i], g = pil_gap[i], s = pil_size[i];
        gfx_rect(x, TOP, PIL_W, g - TOP, C_GREEN);
        gfx_rect(x - 3, g - 10, PIL_W + 6, 10, HEX(0x3FB883));
        gfx_rect(x, g + s, PIL_W, SCREEN_H - g - s, C_GREEN);
        gfx_rect(x - 3, g + s, PIL_W + 6, 10, HEX(0x3FB883));
        gfx_rect(x + 5, TOP, 4, g - TOP - 10, HEX(0x8BEABC));
        gfx_rect(x + 5, g + s + 10, 4, SCREEN_H - g - s - 10, HEX(0x8BEABC));
    }
    // the bird: body, wing (flaps when going up), eye, beak
    int y = (int)by;
    gfx_circle(BIRD_X, y, 9, C_YELLOW);
    gfx_round_rect(BIRD_X - 9, y + (vy < 0 ? -6 : 0), 10, 6, 3, C_ORANGE);
    gfx_circle(BIRD_X + 4, y - 3, 3, C_WHITE);
    gfx_rect(BIRD_X + 5, y - 3, 2, 2, C_BG);
    gfx_triangle(BIRD_X + 8, y, BIRD_X + 15, y + 2, BIRD_X + 8, y + 4, C_RED);
    // score
    gfx_rect(0, 0, SCREEN_W, TOP - 2, C_HEADER);
    gfx_rect(0, TOP - 2, SCREEN_W, 2, C_YELLOW);
    gfx_text(10, 5, "HOPPER", F_BOLD, C_YELLOW, 0);
    char t[32];
    snprintf(t, sizeof(t), "%d", score);
    gfx_text_big(SCREEN_W / 2 - gfx_text_width(t, F_BOLD), 32, t, F_BOLD, C_WHITE, 2);
    snprintf(t, sizeof(t), "Best %d", best);
    gfx_text(310 - gfx_text_width(t, F_NORMAL), 5, t, F_NORMAL, C_MUTED, 0);
    if (!started) gfx_text_center(SCREEN_W / 2, 150, "Click to hop", F_BOLD, C_WHITE);
    game_frame();
}

void game_hopper(void)
{
    best = score_load("hopper", 0);
    reset();
    int64_t last = millis();
    while (1)
    {
        input_event_t ev = game_input();
        if (ev == EV_SELECT_LONG)
        {
            pause_result_t r = game_pause_menu("HOPPER");
            if (r == PAUSE_QUIT) return;
            if (r == PAUSE_RESTART) reset();
            last = millis();
            continue;
        }
        if (ev == EV_SELECT || ev == EV_STOP || ev == EV_UP)
        {
            started = true;
            vy = -4.6f;
            sfx_tone(740, 18);
        }
        int64_t now = millis();
        float dt = (now - last) / 16.0f;
        if (dt > 3) dt = 3;
        last = now;
        if (started)
        {
            vy += 0.30f * dt;
            if (vy > 7) vy = 7;
            by += vy * dt;
            float sp = (2.0f + score * 0.03f) * dt;
            if (sp > 4 * dt) sp = 4 * dt;
            scroll += sp;
            for (int i = 0; i < NPIL; i++)
            {
                pil_x[i] -= (int)(sp + 0.5f);
                if (pil_x[i] < -PIL_W - 4)
                {
                    int far = pil_x[0];
                    for (int k = 1; k < NPIL; k++) if (pil_x[k] > far) far = pil_x[k];
                    new_pillar(i, far + SPACING);
                }
                if (!pil_passed[i] && pil_x[i] + PIL_W < BIRD_X)
                {
                    pil_passed[i] = true;
                    score++;
                    SFX_POINT();
                }
            }
            // crash?
            bool hit = by > SCREEN_H - 8 || by < TOP + 6;
            for (int i = 0; i < NPIL; i++)
                if (BIRD_X + 8 > pil_x[i] - 3 && BIRD_X - 8 < pil_x[i] + PIL_W + 3 &&
                    (by - 7 < pil_gap[i] || by + 7 > pil_gap[i] + pil_size[i]))
                    hit = true;
            if (hit)
            {
                draw();
                sfx_play(SFX_LOSE);
                bool nb = score > best;
                if (nb) { best = score; score_save("hopper", best); }
                char l1[32], l2[32];
                snprintf(l1, sizeof(l1), "%d pillars", score);
                snprintf(l2, sizeof(l2), nb ? "NEW BEST!" : "Best %d", best);
                if (!game_over_panel("BONK!", l1, l2, nb)) return;
                reset();
                last = millis();
                continue;
            }
        }
        else
            by = 120 + 6 * ((millis() / 300) % 2 ? 1 : -1);   // bob up and down while waiting
        draw();
        vTaskDelay(pdMS_TO_TICKS(4));
    }
}
