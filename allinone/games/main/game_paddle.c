// Paddle: table tennis against the CPU. You are the bottom paddle (joystick left/right, push further =
// faster). Where the ball hits your paddle changes its angle. First to 7 points wins. Hold click = pause.
#include "games.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <math.h>

#define TOP 28
#define PW 54
#define PH 7
#define BALL 6
#define WIN_POINTS 7

static float px, cx, bx, by, vx, vy, speed;
static int you, cpu, rally, wins, level, diff = OPP_MEDIUM;
static bool serving, cpu_serves;

static void serve(bool to_cpu)
{
    serving = true;
    cpu_serves = to_cpu;
    rally = 0;
    speed = 3.0f + level * 0.25f;
}

static void reset(void)
{
    you = cpu = 0;
    px = cx = SCREEN_W / 2;
    serve(false);
}

static void draw(const char *msg)
{
    gfx_clear(C_BG);
    gfx_rect(0, 0, SCREEN_W, TOP - 2, C_HEADER);
    gfx_rect(0, TOP - 2, SCREEN_W, 2, C_BLUE);
    gfx_text(10, 5, "PADDLE", F_BOLD, C_BLUE, 0);
    char t[40];
    snprintf(t, sizeof(t), "You %d : %d CPU", you, cpu);
    gfx_text_center(SCREEN_W / 2, 5, t, F_BOLD, C_WHITE);
    snprintf(t, sizeof(t), "Wins %d", wins);
    gfx_text(310 - gfx_text_width(t, F_SMALL), 8, t, F_SMALL, C_MUTED, 0);
    // table: center line
    for (int x = 4; x < SCREEN_W; x += 16) gfx_rect(x, TOP + (SCREEN_H - TOP) / 2 - 1, 8, 2, C_LINE);
    gfx_frame(0, TOP, SCREEN_W, SCREEN_H - TOP, 1, C_LINE);
    // paddles
    gfx_round_rect((int)cx - PW / 2, TOP + 8, PW, PH, 3, C_PINK);
    gfx_round_rect((int)px - PW / 2, SCREEN_H - 8 - PH, PW, PH, 3, C_ACCENT);
    // ball with a little trail
    gfx_circle((int)(bx - vx * 2), (int)(by - vy * 2), BALL / 2 - 1, C_DIM);
    gfx_circle((int)bx, (int)by, BALL / 2 + 1, C_WHITE);
    if (msg) gfx_text_center(SCREEN_W / 2, TOP + (SCREEN_H - TOP) / 2 + 12, msg, F_NORMAL, C_MUTED);
    game_frame();
}

static void bounce_from(float paddle_x, int dir)
{
    float off = (bx - paddle_x) / (PW / 2.0f);          // -1 .. 1
    if (off < -1) off = -1;
    if (off > 1) off = 1;
    float ang = off * 1.0f;                              // up to ~57 degrees
    rally++;
    speed += 0.18f;
    if (speed > 9) speed = 9;
    vx = speed * sinf(ang);
    vy = dir * speed * cosf(ang);
    SFX_HIT();
}

void game_paddle(void)
{
    int d = choose_opponent("PADDLE", C_BLUE, diff, false);
    if (d < 0) return;
    diff = d;
    if (control_choose("PADDLE", "paddle", "tilt to move the bat", "push left / right") < 0) return;
    wins = score_load("paddle", 0);
    level = 0;
    reset();
    int64_t last = millis();
    while (1)
    {
        input_event_t ev = game_input();
        if (ev == EV_SELECT_LONG)
        {
            pause_result_t r = game_pause_menu("PADDLE");
            if (r == PAUSE_QUIT) return;
            if (r == PAUSE_RESTART) reset();
            last = millis();
            continue;
        }
        int64_t now = millis();
        float dt = (now - last) / 16.0f;
        if (dt > 3) dt = 3;
        last = now;

        // you
        px += input_stick_x() * 0.09f * dt;
        if (px < PW / 2) px = PW / 2;
        if (px > SCREEN_W - PW / 2) px = SCREEN_W - PW / 2;

        if (serving)
        {
            bx = cpu_serves ? cx : px;
            by = cpu_serves ? TOP + 8 + PH + BALL : SCREEN_H - 8 - PH - BALL;
            if (cpu_serves) cx += (SCREEN_W / 2 - cx) * 0.05f * dt;
            bool go = cpu_serves ? (rnd(60) == 0) : (ev == EV_SELECT || ev == EV_STOP);
            draw(cpu_serves ? "CPU serves..." : "Click to serve");
            if (go)
            {
                serving = false;
                vx = (rnd(2) ? 1 : -1) * (1 + rnd(20) / 10.0f);
                vy = cpu_serves ? speed : -speed;
                SFX_SELECT();
            }
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        // CPU follows the ball, a bit lazy and with a top speed
        // easy: slow and only looks at the ball, hard: fast and guesses where the ball goes
        float target = vy < 0 ? bx + vx * (diff == OPP_EASY ? 1 : diff == OPP_MEDIUM ? 4 : 8) : SCREEN_W / 2;
        float cpu_max = ((diff == OPP_EASY ? 1.5f : diff == OPP_MEDIUM ? 2.2f : 3.2f) + level * 0.35f) * dt;
        float d = target - cx;
        if (d > cpu_max) d = cpu_max;
        if (d < -cpu_max) d = -cpu_max;
        cx += d;
        if (cx < PW / 2) cx = PW / 2;
        if (cx > SCREEN_W - PW / 2) cx = SCREEN_W - PW / 2;

        // ball (small steps so it can't jump through a paddle)
        for (int step = 0; step < 4; step++)
        {
            bx += vx * dt / 4;
            by += vy * dt / 4;
            if (bx < BALL / 2) { bx = BALL / 2; vx = -vx; sfx_tone(330, 10); }
            if (bx > SCREEN_W - BALL / 2) { bx = SCREEN_W - BALL / 2; vx = -vx; sfx_tone(330, 10); }
            float py = SCREEN_H - 8 - PH, cy = TOP + 8 + PH;
            if (vy > 0 && by + BALL / 2 >= py && by < py + PH && fabsf(bx - px) < PW / 2 + BALL / 2) { by = py - BALL / 2; bounce_from(px, -1); }
            if (vy < 0 && by - BALL / 2 <= cy && by > cy - PH && fabsf(bx - cx) < PW / 2 + BALL / 2) { by = cy + BALL / 2; bounce_from(cx, 1); }
        }
        if (by > SCREEN_H + 4 || by < TOP - 4)
        {
            bool you_scored = by < TOP;
            if (you_scored) { you++; SFX_POINT(); } else { cpu++; sfx_tone(180, 120); }
            if (you >= WIN_POINTS || cpu >= WIN_POINTS)
            {
                bool won = you > cpu;
                draw(NULL);
                sfx_play(won ? SFX_WIN : SFX_LOSE);
                if (won) { wins++; level++; score_save("paddle", wins); }
                char l1[32], l2[40];
                snprintf(l1, sizeof(l1), "You %d : %d CPU", you, cpu);
                snprintf(l2, sizeof(l2), won ? "The CPU gets faster next game!" : "Wins so far: %d", wins);
                if (!game_over_panel(won ? "YOU WIN!" : "CPU WINS", l1, l2, won)) return;
                reset();
                continue;
            }
            serve(!you_scored);
        }
        draw(NULL);
        vTaskDelay(pdMS_TO_TICKS(4));
    }
}
