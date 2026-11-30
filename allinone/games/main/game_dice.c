// Dice & Coin: roll 1 to 6 dice, flip a coin, pick a random number, or spin the "who goes first?" wheel.
// Left / right = which tool, click = roll / flip / spin, up / down = how many dice / the biggest number.
// Shake the device to roll too (if the motion sensor is there).
#include "games.h"
#include "mpu.h"
#include "touch.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <math.h>

enum { T_DICE, T_COIN, T_NUMBER, T_WHEEL, T_N };
static const char *TOOL[T_N] = {"Dice", "Coin", "Number", "Wheel"};
static const uint16_t TOOL_COL[T_N] = {C_RED, C_YELLOW, C_BLUE, C_GREEN};

static void die(int cx, int cy, int s, int v, uint16_t c)
{
    gfx_round_rect(cx - s / 2 + 2, cy - s / 2 + 3, s, s, s / 6, HEX(0x05080E));
    gfx_round_rect(cx - s / 2, cy - s / 2, s, s, s / 6, C_WHITE);
    int d = s / 4, r = s / 11 + 1;
    static const int8_t P[7][7][2] = {
        {{0}}, {{0, 0}}, {{-1, -1}, {1, 1}}, {{-1, -1}, {0, 0}, {1, 1}}, {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}},
        {{-1, -1}, {1, -1}, {0, 0}, {-1, 1}, {1, 1}}, {{-1, -1}, {1, -1}, {-1, 0}, {1, 0}, {-1, 1}, {1, 1}},
    };
    for (int k = 0; k < v; k++) gfx_circle(cx + P[v][k][0] * d, cy + P[v][k][1] * d, r, v == 1 ? C_RED : c);
}

void app_dice(void)
{
    int tool = T_DICE, ndice = 2, maxnum = 100, wheel_n = 4;
    int vals[6] = {3, 5, 1, 6, 2, 4}, number = 42, heads = 0, tails = 0, coin = 1, wheel = 0;
    float wheel_a = 0;
    int64_t anim_until = 0;
    int tx, ty;
    while (1)
    {
        int64_t now = millis();
        bool anim = now < anim_until;
        input_event_t ev = game_input();
        bool go = ev == EV_SELECT || (touch_tap(&tx, &ty) && ty > 30);
        if (mpu_ready() && mpu_shaken()) go = true;
        if (ev == EV_LEFT) { tool = (tool + T_N - 1) % T_N; SFX_MOVE(); }
        if (ev == EV_RIGHT) { tool = (tool + 1) % T_N; SFX_MOVE(); }
        if (ev == EV_UP || ev == EV_DOWN)
        {
            int d = ev == EV_UP ? 1 : -1;
            if (tool == T_DICE) { ndice += d; if (ndice < 1) ndice = 1; if (ndice > 6) ndice = 6; }
            if (tool == T_NUMBER) { maxnum = maxnum < 10 ? maxnum + d : maxnum + d * (maxnum < 100 ? 5 : 50); if (maxnum < 2) maxnum = 2; if (maxnum > 1000) maxnum = 1000; }
            if (tool == T_WHEEL) { wheel_n += d; if (wheel_n < 2) wheel_n = 2; if (wheel_n > 8) wheel_n = 8; }
            SFX_MOVE();
        }
        if (ev == EV_STOP) return;
        if (go && !anim)
        {
            anim_until = now + (tool == T_WHEEL ? 2200 : 700);
            if (tool == T_WHEEL) wheel = rnd(wheel_n);
            SFX_SELECT();
        }
        // while it rolls: random faces; at the end: the real answer
        if (anim)
        {
            for (int i = 0; i < 6; i++) vals[i] = 1 + rnd(6);
            coin = rnd(2);
            number = 1 + rnd(maxnum);
            if ((now / 60) % 2) sfx_tone(300 + rnd(400), 8);
        }
        else if (anim_until && now - anim_until < 30)
        {
            if (tool == T_COIN) { if (coin) heads++; else tails++; }
            SFX_POINT();
        }

        gfx_clear(C_BG);
        gfx_rect(0, 0, SCREEN_W, 26, C_HEADER);
        gfx_rect(0, 26, SCREEN_W, 2, TOOL_COL[tool]);
        gfx_text(8, 5, "DICE & COIN", F_BOLD, TOOL_COL[tool], 0);
        int x = 132;
        for (int i = 0; i < T_N; i++)
        {
            int w = gfx_text_width(TOOL[i], F_SMALL) + 12;
            gfx_round_rect(x, 5, w, 16, 8, i == tool ? TOOL_COL[i] : C_CARD2);
            gfx_text(x + 6, 6, TOOL[i], F_SMALL, i == tool ? C_SEL_TEXT : C_MUTED, 0);
            x += w + 3;
        }
        char t[48];
        if (tool == T_DICE)
        {
            int sum = 0;
            for (int i = 0; i < ndice; i++)
            {
                int cols = ndice <= 3 ? ndice : 3, row = i / 3, col = i % 3, rows = (ndice + 2) / 3;
                int n_in_row = row == rows - 1 ? ndice - row * 3 : cols;
                int cx = SCREEN_W / 2 + (col - (n_in_row - 1) / 2.0f) * 78, cy = (rows == 1 ? 110 : 76 + row * 74);
                if (anim) { cx += rnd(7) - 3; cy += rnd(7) - 3; }
                die(cx, cy, 60, vals[i], HEX(0x1A2433));
                sum += vals[i];
            }
            if (anim) snprintf(t, sizeof(t), "Rolling...");
            else if (ndice > 1) snprintf(t, sizeof(t), "Total: %d", sum);
            else snprintf(t, sizeof(t), "You rolled %d", sum);
            gfx_text_center(SCREEN_W / 2, 186, t, F_BOLD, anim ? C_MUTED : C_WHITE);
            snprintf(t, sizeof(t), "%d dice (up/down)   click or shake: roll", ndice);
        }
        else if (tool == T_COIN)
        {
            float squash = anim ? fabsf(cosf(now / 45.0f)) : 1;
            int rx = (int)(48 * squash) + 2;
            for (int k = -rx; k <= rx; k++)
            {
                int hh = (int)sqrtf((float)(48 * 48) * (1 - (float)(k * k) / (rx * rx)));
                gfx_rect(SCREEN_W / 2 + k, 104 - hh, 1, hh * 2, coin ? HEX(0xF2C230) : HEX(0xC9CED6));
            }
            if (!anim || squash > 0.6f)
                gfx_text_big(SCREEN_W / 2 - gfx_text_width(coin ? "H" : "T", F_BOLD), 90, coin ? "H" : "T", F_BOLD, coin ? HEX(0x8A6A10) : HEX(0x5A6070), 2);
            gfx_text_center(SCREEN_W / 2, 166, anim ? "Flipping..." : coin ? "HEADS" : "TAILS", F_BOLD, anim ? C_MUTED : C_YELLOW);
            snprintf(t, sizeof(t), "Heads %d   Tails %d", heads, tails);
            gfx_text_center(SCREEN_W / 2, 190, t, F_SMALL, C_MUTED);
            snprintf(t, sizeof(t), "click or shake: flip");
        }
        else if (tool == T_NUMBER)
        {
            snprintf(t, sizeof(t), "%d", number);
            gfx_text_big(SCREEN_W / 2 - gfx_text_width(t, F_BOLD) * 2, 70, t, F_BOLD, anim ? C_MUTED : C_BLUE, 4);
            snprintf(t, sizeof(t), "from 1 to %d", maxnum);
            gfx_text_center(SCREEN_W / 2, 170, t, F_NORMAL, C_WHITE);
            snprintf(t, sizeof(t), "up/down: biggest number   click: pick");
        }
        else
        {
            // a wheel with numbered slices; it slows down and stops on the answer
            static const uint16_t SL[8] = {C_RED, C_ORANGE, C_YELLOW, C_GREEN, C_ACCENT, C_BLUE, C_PURPLE, C_PINK};
            float target = -(wheel + 0.5f) * 2 * (float)M_PI / wheel_n - (float)M_PI / 2;
            if (anim)
            {
                float p = 1 - (anim_until - now) / 2200.0f;
                wheel_a = target - (1 - p) * (1 - p) * 30;
            }
            else wheel_a = target;
            int cx = SCREEN_W / 2, cy = 112, R = 70;
            for (int yy = -R; yy <= R; yy += 2)
                for (int xx = -R; xx <= R; xx += 2)
                {
                    if (xx * xx + yy * yy > R * R) continue;
                    float a = atan2f(yy, xx) - wheel_a;
                    while (a < 0) a += 2 * (float)M_PI;
                    int s = (int)(a / (2 * (float)M_PI) * wheel_n) % wheel_n;
                    gfx_rect(cx + xx, cy + yy, 2, 2, SL[s]);
                }
            for (int s = 0; s < wheel_n; s++)
            {
                float a = wheel_a + (s + 0.5f) * 2 * (float)M_PI / wheel_n;
                char d[3];
                snprintf(d, sizeof(d), "%d", s + 1);
                gfx_text_center(cx + (int)(48 * cosf(a)), cy + (int)(48 * sinf(a)) - 7, d, F_BOLD, C_SEL_TEXT);
            }
            gfx_circle(cx, cy, 8, C_WHITE);
            gfx_triangle(cx - 9, cy - R - 12, cx + 9, cy - R - 12, cx, cy - R + 6, C_WHITE);   // the pointer
            if (anim) snprintf(t, sizeof(t), "Spinning...");
            else snprintf(t, sizeof(t), "Player %d goes first!", wheel + 1);
            gfx_text_center(SCREEN_W / 2, 190, t, F_BOLD, anim ? C_MUTED : C_GREEN);
            snprintf(t, sizeof(t), "%d players (up/down)   click: spin", wheel_n);
        }
        gfx_rect(0, 222, SCREEN_W, 18, C_HEADER);
        gfx_text_center(SCREEN_W / 2, 224, t, F_SMALL, C_MUTED);
        game_frame();
        vTaskDelay(pdMS_TO_TICKS(anim ? 30 : 15));
    }
}
