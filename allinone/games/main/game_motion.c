// Motion sensor fun: the tilt setup, a spirit level and the Fortune Ball (shake it for an answer).
#include "games.h"
#include "mpu.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

static bool shake_mode;   // Fortune Ball: shake (true) or click

static void no_sensor_screen(const char *title)
{
    gfx_clear(C_BG);
    gfx_rect(0, 0, SCREEN_W, 24, C_HEADER);
    gfx_text(10, 5, title, F_BOLD_S, C_ORANGE, 0);
    gfx_text_center(SCREEN_W / 2, 40, "No motion sensor found", F_BOLD, C_WHITE);
    gfx_text_center(SCREEN_W / 2, 64, "Connect the MPU6050 like this:", F_SMALL, C_MUTED);
    static const char *pins[4][2] = {{"VCC", "3V3"}, {"GND", "GND"}, {"SDA", "GPIO 38"}, {"SCL", "GPIO 48"}};
    for (int i = 0; i < 4; i++)
    {
        int y = 88 + i * 24;
        gfx_round_rect(70, y, 180, 20, 6, C_CARD);
        gfx_text(84, y + 2, pins[i][0], F_BOLD_S, C_ACCENT, 0);
        gfx_text(140, y + 2, pins[i][1], F_NORMAL, C_WHITE, 0);
    }
    gfx_text_center(SCREEN_W / 2, 194, "Then restart the device.", F_SMALL, C_MUTED);
    gfx_text_center(SCREEN_W / 2, 220, "B: back", F_SMALL, C_DIM);
    game_frame();
    while (game_input() != EV_STOP) vTaskDelay(pdMS_TO_TICKS(10));
}

// A little picture of the device seen from above. pose 0: flat (with a table under it),
// 1: an arrow to the right, 2: an arrow down (towards you) = the way a ball should roll.
static void device_pic(int cx, int cy, int pose)
{
    if (pose == 0)
    {
        gfx_rect(cx - 60, cy + 18, 120, 6, HEX(0x6B4A2E));   // table, seen from the side
        gfx_round_rect(cx - 40, cy + 8, 80, 10, 3, C_ACCENT);
        return;
    }
    gfx_round_rect(cx - 42, cy - 28, 84, 56, 6, C_ACCENT);   // the device from above
    gfx_round_rect(cx - 36, cy - 22, 72, 44, 4, C_SEL_TEXT);  // its screen
    gfx_circle(cx, cy, 6, HEX(0xA8B4C4));                     // a marble in the middle
    if (pose == 1)
    {
        gfx_rect(cx + 46, cy - 4, 22, 8, C_YELLOW);           // arrow to the right
        gfx_triangle(cx + 66, cy - 12, cx + 66, cy + 12, cx + 80, cy, C_YELLOW);
    }
    else
    {
        gfx_rect(cx - 4, cy + 32, 8, 10, C_YELLOW);           // arrow down, towards you
        gfx_triangle(cx - 12, cy + 40, cx + 12, cy + 40, cx, cy + 52, C_YELLOW);
    }
}

// After the setup: a test ball rolls around. If it goes the wrong way, flip that direction.
static void tilt_check(void)
{
    float x = SCREEN_W / 2, y = 110, vx = 0, vy = 0;
    int64_t last = millis();
    while (1)
    {
        input_event_t ev = input_poll();   // not game_input(): SELECT here flips instead of sound on/off
        if (ev == EV_EXIT) exit_to_bootmenu();
        if (ev == EV_SELECT) { SFX_SELECT(); return; }
        if (ev == EV_OPTION) { mpu_flip(true, false); sfx_tone(700, 40); }
        if (ev == EV_SELECT_LONG) { mpu_flip(false, true); sfx_tone(500, 40); }
        int64_t now = millis();
        float dt = (now - last) / 1000.0f;
        last = now;
        float tx, ty;
        mpu_tilt(&tx, &ty);
        vx = (vx + tx * 900 * dt) * 0.96f;
        vy = (vy + ty * 900 * dt) * 0.96f;
        x += vx * dt;
        y += vy * dt;
        if (x < 30) { x = 30; vx = 0; }
        if (x > SCREEN_W - 30) { x = SCREEN_W - 30; vx = 0; }
        if (y < 50) { y = 50; vy = 0; }
        if (y > 168) { y = 168; vy = 0; }

        gfx_clear(C_BG);
        gfx_rect(0, 0, SCREEN_W, 24, C_HEADER);
        gfx_rect(0, 24, SCREEN_W, 2, C_ACCENT);
        gfx_text(10, 5, "TILT SETUP  -  TEST", F_BOLD_S, C_ACCENT, 0);
        gfx_round_rect(20, 38, SCREEN_W - 40, 142, 10, HEX(0xD9B98C));
        gfx_circle((int)x + 1, (int)y + 2, 9, HEX(0x5C4630));
        gfx_circle((int)x, (int)y, 9, HEX(0xA8B4C4));
        gfx_circle((int)x - 2, (int)y - 2, 4, C_WHITE);
        gfx_text_center(SCREEN_W / 2, 186, "Tilt it! Does the ball roll the right way?", F_SMALL, C_WHITE);
        gfx_text_center(SCREEN_W / 2, 202, "Click / A: yes, done!", F_BOLD_S, C_GREEN);
        gfx_text_center(SCREEN_W / 2, 220, "SELECT: flip left/right    START: flip up/down", F_SMALL, C_YELLOW);
        game_frame();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

bool tilt_setup(void)
{
    mpu_on();   // the sensor sleeps until a game needs it
    if (!mpu_present()) { no_sensor_screen("TILT SETUP"); return false; }
    static const char *steps[3][2] = {
        {"Lay the device FLAT on a table,", "screen facing up."},
        {"Tilt it to the RIGHT,", "so a ball would roll to the right."},
        {"Tilt it TOWARDS YOU,", "so a ball would roll down the screen."},
    };
    for (int step = 0; step < 3; step++)
    {
        bool retry = false;
        while (1)
        {
            gfx_clear(C_BG);
            gfx_rect(0, 0, SCREEN_W, 24, C_HEADER);
            gfx_rect(0, 24, SCREEN_W, 2, C_ACCENT);
            char t[32];
            snprintf(t, sizeof(t), "TILT SETUP  %d / 3", step + 1);
            gfx_text(10, 5, t, F_BOLD_S, C_ACCENT, 0);
            gfx_text_center(SCREEN_W / 2, 36, "Teach me which way is which!", F_SMALL, C_MUTED);
            device_pic(SCREEN_W / 2, 82, step);
            gfx_text_center(SCREEN_W / 2, 140, steps[step][0], F_NORMAL, C_WHITE);
            gfx_text_center(SCREEN_W / 2, 160, steps[step][1], F_SMALL, C_MUTED);
            if (retry) gfx_text_center(SCREEN_W / 2, 182, "Tilt it a bit more, then try again", F_BOLD_S, C_ORANGE);
            gfx_text_center(SCREEN_W / 2, 206, "Hold it still and click.   B: cancel", F_SMALL, C_YELLOW);
            game_frame();
            input_event_t ev;
            while ((ev = game_input()) == EV_NONE) vTaskDelay(pdMS_TO_TICKS(10));
            if (ev == EV_STOP) return false;
            if (ev != EV_SELECT) continue;
            gfx_round_rect(90, 176, 140, 24, 8, C_ACCENT);
            gfx_text_center(SCREEN_W / 2, 180, "Measuring...", F_BOLD_S, C_SEL_TEXT);
            game_frame();
            if (mpu_cal_capture(step)) { SFX_SELECT(); break; }
            sfx_play(SFX_LOSE);
            retry = true;
        }
    }
    if (!mpu_cal_finish())
    {
        gfx_clear(C_BG);
        gfx_text_center(SCREEN_W / 2, 100, "Hmm, steps 2 and 3 were the same way.", F_NORMAL, C_ORANGE);
        gfx_text_center(SCREEN_W / 2, 124, "Let's try the setup once more.", F_SMALL, C_MUTED);
        game_frame();
        vTaskDelay(pdMS_TO_TICKS(2200));
        return tilt_setup();
    }
    sfx_play(SFX_LEVEL);
    tilt_check();
    gfx_clear(C_BG);
    gfx_text_center(SCREEN_W / 2, 96, "Tilt setup done!", F_BOLD, C_GREEN);
    gfx_text_center(SCREEN_W / 2, 122, "Now tilt to steer in Marble Maze, Paddle,", F_SMALL, C_MUTED);
    gfx_text_center(SCREEN_W / 2, 138, "Bricks and Star Shooter.", F_SMALL, C_MUTED);
    game_frame();
    vTaskDelay(pdMS_TO_TICKS(2000));
    return true;
}

// ---------------------------------------------------------------- spirit level

void game_level(void)
{
    if (!mpu_present()) { no_sensor_screen("SPIRIT LEVEL"); return; }
    if (!mpu_calibrated() && !tilt_setup()) return;
    bool was_level = false;
    const int CX = 108, CY = 124, R = 84;
    while (1)
    {
        input_event_t ev = game_input();
        if (ev == EV_STOP) return;
        if (ev == EV_SELECT)
        {
            gfx_round_rect(70, 110, 180, 30, 10, C_ACCENT);
            gfx_text_center(SCREEN_W / 2, 117, "Setting zero...", F_BOLD_S, C_SEL_TEXT);
            game_frame();
            mpu_set_flat();
            SFX_SELECT();
        }
        if (ev == EV_SELECT_LONG) tilt_setup();

        float tx, ty;
        mpu_tilt(&tx, &ty);
        float ax = asinf(tx > 1 ? 1 : tx < -1 ? -1 : tx) * 57.2958f;
        float ay = asinf(ty > 1 ? 1 : ty < -1 ? -1 : ty) * 57.2958f;
        bool level = fabsf(ax) < 0.8f && fabsf(ay) < 0.8f;
        if (level && !was_level) sfx_play((const int[]){1046, 60, 1568, 120, 0});
        was_level = level;

        gfx_clear(C_BG);
        gfx_rect(0, 0, SCREEN_W, 24, C_HEADER);
        gfx_rect(0, 24, SCREEN_W, 2, C_GREEN);
        gfx_text(10, 5, "SPIRIT LEVEL", F_BOLD_S, C_GREEN, 0);
        // the round vial
        uint16_t liquid = level ? HEX(0x2F8F5A) : HEX(0x6E8F2A);
        gfx_circle(CX, CY, R + 3, C_LINE);
        gfx_circle(CX, CY, R, liquid);
        gfx_circle(CX, CY, R * 2 / 3, HEX(level ? 0x37A066 : 0x7DA032));
        gfx_circle(CX, CY, R * 2 / 3 - 2, liquid);
        gfx_circle(CX, CY, 16, C_WHITE);
        gfx_circle(CX, CY, 14, liquid);
        gfx_rect(CX - R, CY, 2 * R, 1, HEX(0x4E6A20));
        gfx_rect(CX, CY - R, 1, 2 * R, HEX(0x4E6A20));
        // the bubble floats to the HIGH side (opposite to where it tilts down)
        float bxp = -tx / 0.35f * (R - 12), byp = -ty / 0.35f * (R - 12);
        float d = sqrtf(bxp * bxp + byp * byp);
        if (d > R - 12) { bxp *= (R - 12) / d; byp *= (R - 12) / d; }
        gfx_circle(CX + (int)bxp, CY + (int)byp, 11, HEX(0xF2FFE0));
        gfx_circle(CX + (int)bxp - 3, CY + (int)byp - 3, 3, C_WHITE);

        // numbers on the right
        char s[24];
        gfx_text(214, 40, "Left/right", F_SMALL, C_MUTED, 0);
        snprintf(s, sizeof(s), "%+.1f°", ax);
        gfx_text_big(214, 56, s, F_BOLD, fabsf(ax) < 0.8f ? C_GREEN : C_WHITE, 2);
        gfx_text(214, 100, "Front/back", F_SMALL, C_MUTED, 0);
        snprintf(s, sizeof(s), "%+.1f°", ay);
        gfx_text_big(214, 116, s, F_BOLD, fabsf(ay) < 0.8f ? C_GREEN : C_WHITE, 2);
        if (level)
        {
            gfx_round_rect(214, 160, 96, 26, 10, C_GREEN);
            gfx_text_center(262, 165, "LEVEL!", F_BOLD, C_SEL_TEXT);
        }
        gfx_rect(0, 222, SCREEN_W, 18, C_HEADER);
        gfx_text_center(SCREEN_W / 2, 224, "Click: set zero   Hold: tilt setup   B: back", F_SMALL, C_MUTED);
        game_frame();
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

// ---------------------------------------------------------------- Fortune Ball

static const char *const ANSWERS[] = {
    "Yes - totally!", "Nope, not today.", "Ask me after dinner.", "The stars say YES.", "Hmm... maybe?",
    "Definitely not!", "Only if you do your homework first.", "Ask Sparky, I'm on a break.", "100% yes!",
    "Signs say no.", "Try again, I wasn't listening.", "Yes, but bring an umbrella.", "My crystal is foggy. Shake again!",
    "Absolutely, no doubt!", "I wouldn't bet my pixels on it.", "The cat says yes.", "Too soon to tell.",
    "Of course!", "Not a chance, friend.", "Lucky you - yes!",
};
#define ANSWER_COUNT (int)(sizeof(ANSWERS) / sizeof(ANSWERS[0]))

// text inside the little window of the ball, split into lines of max `w` pixels
static void window_text(int cx, int cy, const char *text, int w)
{
    char lines[4][40];
    int n = 0;
    const char *p = text;
    while (*p && n < 4)
    {
        int len = 0, last_space = -1;
        char tmp[40];
        while (p[len] && len < 38)
        {
            memcpy(tmp, p, len + 1);
            tmp[len + 1] = 0;
            if (gfx_text_width(tmp, F_SMALL) > w) break;
            if (p[len] == ' ') last_space = len;
            len++;
        }
        if (p[len] && last_space > 0) len = last_space;
        memcpy(lines[n], p, len);
        lines[n][len] = 0;
        n++;
        p += len;
        while (*p == ' ') p++;
    }
    int y = cy - n * 13 / 2;
    for (int i = 0; i < n; i++) gfx_text_center(cx, y + i * 13, lines[i], F_SMALL, C_WHITE);
}

static void draw_ball(int ox, int oy, const char *answer, bool hint)
{
    gfx_clear(HEX(0x1B1035));
    gfx_rect(0, 0, SCREEN_W, 24, C_HEADER);
    gfx_rect(0, 24, SCREEN_W, 2, C_PURPLE);
    gfx_text(10, 5, "FORTUNE BALL", F_BOLD_S, C_PURPLE, 0);
    int cx = SCREEN_W / 2 + ox, cy = 122 + oy;
    gfx_circle(cx + 4, cy + 6, 82, HEX(0x0E0820));            // shadow
    gfx_circle(cx, cy, 82, HEX(0x15151C));                    // the ball
    gfx_circle(cx - 26, cy - 30, 22, HEX(0x24242E));          // shine
    gfx_circle(cx - 32, cy - 36, 8, HEX(0x3A3A48));
    gfx_circle(cx, cy, 50, HEX(0x2A2A36));                    // window rim
    gfx_circle(cx, cy, 46, HEX(0x0A0F3A));                    // dark blue liquid
    if (answer)
    {
        gfx_triangle(cx - 44, cy - 26, cx + 44, cy - 26, cx, cy + 44, HEX(0x2F48D6));
        window_text(cx, cy - 6, answer, 70);
    }
    else
        gfx_text_big(cx - gfx_text_width("?", F_BOLD), cy - 18, "?", F_BOLD, HEX(0x4A5AA8), 2);
    if (hint)
    {
        gfx_rect(0, 212, SCREEN_W, 28, C_HEADER);
        gfx_text_center(SCREEN_W / 2, 214, shake_mode ? "Ask a yes/no question, then SHAKE me!" : "Ask a yes/no question, then click!", F_SMALL, C_YELLOW);
        gfx_text_center(SCREEN_W / 2, 227, "B: back", F_SMALL, C_DIM);
    }
    game_frame();
}

void game_fortune(void)
{
    int ctl = control_choose("FORTUNE BALL", "fortune", "shake it for an answer", "click for an answer");
    if (ctl < 0) return;
    shake_mode = ctl == 1;
    const char *answer = NULL;
    draw_ball(0, 0, NULL, true);
    mpu_shaken();   // forget shakes from before
    while (1)
    {
        input_event_t ev = game_input();
        if (ev == EV_STOP) return;
        if (ev == EV_SELECT || (mpu_shaken() && shake_mode))
        {
            // rattle the ball around for a moment
            for (int i = 0; i < 16; i++)
            {
                int ox = rnd(17) - 8, oy = rnd(11) - 5;
                draw_ball(ox, oy, NULL, false);
                sfx_tone(140 + rnd(120), 25);
                vTaskDelay(pdMS_TO_TICKS(45));
            }
            const char *next;
            do next = ANSWERS[rnd(ANSWER_COUNT)]; while (next == answer);
            answer = next;
            // the answer floats up out of the dark liquid
            sfx_play((const int[]){523, 70, 784, 70, 1046, 140, 0});
            draw_ball(0, 0, answer, true);
            mpu_shaken();
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

// ---------------------------------------------------------------- "joystick or tilt?" screen

#include "touch.h"

static void joystick_pic(int cx, int cy, uint16_t c)
{
    gfx_round_rect(cx - 22, cy + 8, 44, 16, 6, HEX(0x3A4656));
    gfx_rect(cx - 3, cy - 14, 6, 24, HEX(0x8896A8));
    gfx_circle(cx, cy - 16, 9, c);
    gfx_circle(cx - 3, cy - 19, 3, C_WHITE);
}

static void tilt_pic(int cx, int cy, uint16_t c, int64_t t)
{
    // a little device rocking left and right
    float a = sinf(t / 300.0f) * 0.35f;
    int dx = (int)(26 * cosf(a)), dy = (int)(26 * sinf(a));
    for (int k = -3; k <= 3; k++) gfx_triangle(cx - dx, cy - dy + k, cx + dx, cy + dy + k, cx + dx, cy + dy + k + 1, c);
    gfx_circle(cx + (int)(a * 50), cy + 8 + (int)(a * 18), 4, C_WHITE);   // a ball rolling on it
    gfx_rect(cx - 30, cy + 22, 60, 3, C_DIM);
}

int control_choose(const char *title, const char *key, const char *tilt_text, const char *joy_text)
{
    tilt_steer = false;
    if (!mpu_present()) return 0;
    char k[16];
    snprintf(k, sizeof(k), "ctl_%s", key);
    int sel = score_load(k, 1);
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        gfx_clear(C_BG);
        gfx_rect(0, 0, SCREEN_W, 24, C_HEADER);
        gfx_rect(0, 24, SCREEN_W, 2, C_ACCENT);
        gfx_text(10, 5, title, F_BOLD_S, C_ACCENT, 0);
        gfx_text_center(SCREEN_W / 2, 36, "How do you want to play?", F_BOLD, C_WHITE);
        for (int i = 0; i < 2; i++)
        {
            int x = 14 + i * 150;
            bool s = sel == i;
            gfx_round_rect(x - 3, 61, 148, 136, 14, s ? C_YELLOW : C_BG);
            gfx_round_rect(x, 64, 142, 130, 12, s ? C_CARD2 : C_CARD);
            if (i == 0) joystick_pic(x + 71, 112, C_RED);
            else tilt_pic(x + 71, 106, C_ACCENT, millis());
            gfx_text_center(x + 71, 146, i == 0 ? "Joystick" : "Tilt it!", F_BOLD, s ? C_YELLOW : C_WHITE);
            gfx_text_center(x + 71, 168, i == 0 ? joy_text : tilt_text, F_SMALL, C_MUTED);
        }
        gfx_text_center(SCREEN_W / 2, 210, "Left/Right + click, or tap a card", F_SMALL, C_DIM);
        gfx_text_center(SCREEN_W / 2, 224, "B: back", F_SMALL, C_DIM);
        game_frame();
        input_event_t ev = game_input();
        int pick = -1;
        if (ev == EV_LEFT || ev == EV_RIGHT) { sel ^= 1; SFX_MOVE(); }
        else if (ev == EV_SELECT) pick = sel;
        else if (ev == EV_STOP) return -1;
        if (touch_tap(&tx, &ty) && ty > 60 && ty < 200) pick = tx < SCREEN_W / 2 ? 0 : 1;
        if (pick >= 0)
        {
            SFX_SELECT();
            score_save(k, pick);
            if (pick == 1)
            {
                mpu_on();
                if (!mpu_calibrated() && !tilt_setup()) continue;   // the setup was cancelled: choose again
                tilt_steer = true;
            }
            return pick;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
