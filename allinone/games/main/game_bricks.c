// Bricks: move the paddle with the joystick, click to launch the ball, break all bricks.
#include "games.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

#define COLS 10
#define ROWS 6
#define BRW 30
#define BRH 10
#define BR_X 6
#define BR_Y 36
#define PAD_Y 224
#define PAD_H 6

static uint8_t bricks[ROWS][COLS];   // hits left (0 = gone)
static float bx, by, vx, vy, pad_x;
static int pad_w, lives, score, best, level, left;
static bool stuck;

static const uint16_t row_colors[ROWS] = {HEX(0xFF6868), HEX(0xFFB454), HEX(0xFFE066), HEX(0x55DB9A), HEX(0x39D6C2), HEX(0x5AA9FF)};

static void new_level(void)
{
    left = 0;
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++)
        {
            // later levels: some patterns and tougher top rows
            bool on = level == 1 || ((r + c + level) % (level % 3 + 2)) != 0;
            bricks[r][c] = on ? (r < level / 2 ? 2 : 1) : 0;
            left += bricks[r][c] ? 1 : 0;
        }
    pad_w = 52 - level * 3 > 32 ? 52 - level * 3 : 32;
    stuck = true;
}

static void reset(void)
{
    lives = 3; score = 0; level = 1;
    pad_x = SCREEN_W / 2;
    new_level();
}

static void draw(void)
{
    gfx_clear(C_BG);
    char t[48];
    gfx_text(8, 6, "BRICKS", F_BOLD, C_ORANGE, 0);
    snprintf(t, sizeof(t), "Score %d  Level %d  Best %d", score, level, best > score ? best : score);
    gfx_text(88, 9, t, F_SMALL, C_WHITE, 0);
    for (int i = 0; i < lives; i++) gfx_circle(300 - i * 12, 14, 4, C_PINK);
    gfx_rect(0, 28, SCREEN_W, 2, C_LINE);
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++)
            if (bricks[r][c])
            {
                int x = BR_X + c * (BRW + 1), y = BR_Y + r * (BRH + 3);
                gfx_round_rect(x, y, BRW, BRH, 3, row_colors[r]);
                if (bricks[r][c] > 1) gfx_frame(x + 2, y + 2, BRW - 4, BRH - 4, 1, C_WHITE);
            }
    gfx_round_rect((int)pad_x - pad_w / 2, PAD_Y, pad_w, PAD_H, 3, C_ACCENT);
    gfx_circle((int)bx, (int)by, 3, C_WHITE);
    if (stuck) gfx_text_center(SCREEN_W / 2, 160, "Click to launch", F_NORMAL, C_MUTED);
    game_frame();
}

void game_bricks(void)
{
    if (control_choose("BRICKS", "bricks", "tilt to move the bat", "push left / right") < 0) return;
    best = score_load("bricks", 0);
    reset();
    int64_t last = millis();
    while (1)
    {
        input_event_t ev = game_input();
        if (ev == EV_SELECT_LONG)
        {
            pause_result_t r = game_pause_menu("BRICKS");
            if (r == PAUSE_QUIT) return;
            if (r == PAUSE_RESTART) reset();
            last = millis();
            continue;
        }
        int64_t now = millis();
        float dt = (now - last) / 1000.0f;
        if (dt > 0.05f) dt = 0.05f;
        last = now;

        // paddle follows the stick (faster the further you push)
        pad_x += input_stick_x() * 3.6f * dt * 100 / 100.0f * 1.0f;
        if (pad_x < pad_w / 2) pad_x = pad_w / 2;
        if (pad_x > SCREEN_W - pad_w / 2) pad_x = SCREEN_W - pad_w / 2;

        if (stuck)
        {
            bx = pad_x; by = PAD_Y - 4;
            if (ev == EV_SELECT || ev == EV_STOP)
            {
                float speed = 170 + level * 18;
                vx = (rnd(2) ? 1 : -1) * speed * 0.45f;
                vy = -speed * 0.9f;
                stuck = false;
                SFX_SELECT();
            }
        }
        else
        {
            // move in small steps so the ball never skips through a brick
            int steps = 4;
            for (int s = 0; s < steps; s++)
            {
                bx += vx * dt / steps;
                by += vy * dt / steps;
                if (bx < 3) { bx = 3; vx = fabsf(vx); SFX_HIT(); }
                if (bx > SCREEN_W - 3) { bx = SCREEN_W - 3; vx = -fabsf(vx); SFX_HIT(); }
                if (by < 33) { by = 33; vy = fabsf(vy); SFX_HIT(); }
                // paddle: bounce angle depends on where it hits
                if (vy > 0 && by >= PAD_Y - 3 && by <= PAD_Y + PAD_H && fabsf(bx - pad_x) <= pad_w / 2 + 3)
                {
                    float speed = sqrtf(vx * vx + vy * vy) * 1.01f;
                    float rel = (bx - pad_x) / (pad_w / 2.0f);   // -1 .. 1
                    if (rel > 0.95f) rel = 0.95f;
                    if (rel < -0.95f) rel = -0.95f;
                    vx = speed * rel * 0.8f;
                    vy = -sqrtf(speed * speed - vx * vx);
                    by = PAD_Y - 4;
                    sfx_tone(520, 25);
                }
                // bricks
                int c = (int)((bx - BR_X) / (BRW + 1)), r = (int)((by - BR_Y) / (BRH + 3));
                if (by >= BR_Y && r >= 0 && r < ROWS && c >= 0 && c < COLS && bricks[r][c])
                {
                    float cx0 = BR_X + c * (BRW + 1) + BRW / 2.0f, cy0 = BR_Y + r * (BRH + 3) + BRH / 2.0f;
                    if (fabsf(bx - cx0) / BRW > fabsf(by - cy0) / BRH) vx = -vx;  // hit a side
                    else vy = -vy;                                                // hit top/bottom
                    if (--bricks[r][c] == 0) { left--; score += 10 * (ROWS - r); }
                    else score += 2;
                    SFX_POINT();
                    break;
                }
            }
            if (by > SCREEN_H + 5) // missed
            {
                lives--;
                sfx_play(SFX_LOSE);
                stuck = true;
                if (lives <= 0)
                {
                    draw();
                    bool nb = score > best;
                    if (nb) { best = score; score_save("bricks", best); }
                    char l1[32], l2[32];
                    snprintf(l1, sizeof(l1), "Score %d   Level %d", score, level);
                    snprintf(l2, sizeof(l2), nb ? "NEW BEST SCORE!" : "Best %d", best);
                    if (!game_over_panel("GAME OVER", l1, l2, nb)) return;
                    reset();
                }
            }
            if (left == 0)
            {
                sfx_play(SFX_WIN);
                level++;
                score += 100;
                new_level();
            }
        }
        draw();
    }
}
