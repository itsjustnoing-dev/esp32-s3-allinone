// Motion sensor: the tilt setup and the "joystick or tilt?" screen.
#include "games.h"
#include "mpu.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>
#include <math.h>


static void no_sensor_screen(const char *title)
{
    gfx_clear(C_BG);
    gfx_rect(0, 0, SCREEN_W, 24, C_HEADER);
    gfx_text(10, 5, title, F_BOLD_S, C_ORANGE, 0);
    gfx_text_center(SCREEN_W / 2, 40, "No motion sensor found", F_BOLD, C_WHITE);
    gfx_text_center(SCREEN_W / 2, 64, "Connect the MPU6050 like this:", F_SMALL, C_MUTED);
#if CONFIG_IDF_TARGET_ESP32P4
#define MPU_SDA_TXT "GPIO 7"
#define MPU_SCL_TXT "GPIO 8"
#else
#define MPU_SDA_TXT "GPIO 38"
#define MPU_SCL_TXT "GPIO 48"
#endif
    static const char *pins[4][2] = {{"VCC", "3V3"}, {"GND", "GND"}, {"SDA", MPU_SDA_TXT}, {"SCL", MPU_SCL_TXT}};
    for (int i = 0; i < 4; i++)
    {
        int y = 88 + i * 24;
        gfx_round_rect(70, y, 180, 20, 6, C_CARD);
        gfx_text(84, y + 2, pins[i][0], F_BOLD_S, C_ACCENT, 0);
        gfx_text(140, y + 2, pins[i][1], F_NORMAL, C_WHITE, 0);
    }
    gfx_text_center(SCREEN_W / 2, 194, "Then restart the device.", F_SMALL, C_MUTED);
    gfx_text_center(SCREEN_W / 2, 220, "C: back", F_SMALL, C_DIM);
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
        gfx_text_center(SCREEN_W / 2, 202, "Click / B: yes, done!", F_BOLD_S, C_GREEN);
        gfx_text_center(SCREEN_W / 2, 220, "MODE: flip left/right    MENU: flip up/down", F_SMALL, C_YELLOW);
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
            gfx_text_center(SCREEN_W / 2, 206, "Hold it still and click.   C: cancel", F_SMALL, C_YELLOW);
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
    gfx_text_center(SCREEN_W / 2, 122, "Now tilt to steer in Marble Maze, Bricks,", F_SMALL, C_MUTED);
    gfx_text_center(SCREEN_W / 2, 138, "Bricks and Star Shooter.", F_SMALL, C_MUTED);
    game_frame();
    vTaskDelay(pdMS_TO_TICKS(2000));
    return true;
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
        gfx_text_center(SCREEN_W / 2, 224, "C: back", F_SMALL, C_DIM);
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
