// Pet: your own little creature. Pick an egg, warm it until it hatches, give it a name.
// It gets hungry, bored, tired and dirty - also while the device is off (it uses the clock).
// Feed it, play the catch game (coins!), wash it, put it to bed, give medicine when it's sick.
// Good care = care points: baby -> kid -> grown-up. It never dies, but it does get sad and sick.
//   Left / right = choose,  click / A = do it,  up or tap the pet = pat it,  B = back
#include "games.h"
#include "touch.h"
#include "mpu.h"
#include "topbar.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

#define PET_MAGIC 0x50455431
typedef struct {
    uint32_t magic;
    uint8_t species, stage, name, sleeping, sick, poops, rsv1, rsv2;
    uint16_t cp, coins;
    float hunger, fun, energy, clean;     // 0..100, 100 = all good
    int64_t rtc_us, epoch;                // when it was saved (two clocks)
    int32_t bad_min;                      // minutes with an empty belly or very dirty (-> sick)
    uint32_t age_min;
    float poop_timer;
} pet_t;
static pet_t pet;

static const char *const NAMES[12] = {"Mochi", "Pixel", "Bubbles", "Nugget", "Biscuit", "Noodle", "Peanut", "Sparky",
                                      "Pebble", "Waffles", "Ziggy", "Luna"};
static const unsigned SPECIES_COL[3] = {0xFF8AC0, 0xFFB050, 0x6AD08A};
static const char *const SPECIES_NAME[3] = {"Blob", "Fluff", "Dino"};
static const char *const STAGE_NAME[4] = {"Egg", "Baby", "Kid", "Grown-up"};

enum { A_FEED, A_PLAY, A_WASH, A_SLEEP, A_HEAL, A_COUNT };
static const char *const ACT_NAME[A_COUNT] = {"Feed", "Play", "Wash", "Sleep", "Heal"};
static int act;
static char say_text[48];
static int64_t say_until, hearts_until, eat_until, wash_until;

// ---------------------------------------------------------------- saving + time

static void pet_save(void)
{
    pet.rtc_us = (int64_t)topbar_now_us();
    pet.epoch = time(NULL) > 1700000000 ? (int64_t)time(NULL) : 0;
    nvs_handle_t h;
    if (nvs_open("pet", NVS_READWRITE, &h) == ESP_OK)
    {
        nvs_set_blob(h, "st", &pet, sizeof(pet));
        nvs_commit(h);
        nvs_close(h);
    }
}

static float clampf(float v) { return v < 0 ? 0 : v > 100 ? 100 : v; }

// time goes by: minutes of real time
static void pass_minutes(float m)
{
    if (pet.stage == 0 || m <= 0) return;
    if (m > 3 * 24 * 60) m = 3 * 24 * 60;   // away for days: it only counts 3
    pet.age_min += (uint32_t)m;
    if (pet.sleeping)
    {
        pet.energy = clampf(pet.energy + m * 1.0f);
        pet.hunger = clampf(pet.hunger - m * 0.06f);
        if (pet.energy >= 100) pet.sleeping = 0;   // slept enough: wakes up
    }
    else
    {
        pet.hunger = clampf(pet.hunger - m * 0.16f);
        pet.fun = clampf(pet.fun - m * 0.2f);
        pet.energy = clampf(pet.energy - m * 0.12f);
        pet.clean = clampf(pet.clean - m * (0.1f + pet.poops * 0.1f));
        pet.poop_timer += m;
        while (pet.poop_timer > 150) { pet.poop_timer -= 150; if (pet.poops < 3) pet.poops++; }
    }
    if (pet.hunger < 10 || pet.clean < 10) pet.bad_min += (int32_t)m;
    else if (pet.bad_min > 0) pet.bad_min -= (int32_t)(m / 2);
    if (pet.bad_min > 60) pet.sick = 1;
}

static void pet_load(void)
{
    nvs_handle_t h;
    size_t len = sizeof(pet);
    memset(&pet, 0, sizeof(pet));
    if (nvs_open("pet", NVS_READONLY, &h) == ESP_OK)
    {
        if (nvs_get_blob(h, "st", &pet, &len) != ESP_OK || len != sizeof(pet) || pet.magic != PET_MAGIC) memset(&pet, 0, sizeof(pet));
        nvs_close(h);
    }
    if (pet.magic != PET_MAGIC) return;
    // how long was I away?
    float mins = 0;
    if (pet.epoch && time(NULL) > 1700000000) mins = (time(NULL) - pet.epoch) / 60.0f;
    else if ((int64_t)topbar_now_us() > pet.rtc_us) mins = ((int64_t)topbar_now_us() - pet.rtc_us) / 60e6f;
    pass_minutes(mins);
}

// ---------------------------------------------------------------- drawing the pet

static int mood(void)   // 0 happy, 1 ok, 2 sad
{
    float low = pet.hunger;
    if (pet.fun < low) low = pet.fun;
    if (pet.energy < low) low = pet.energy;
    if (pet.clean < low) low = pet.clean;
    return pet.sick || low < 20 ? 2 : low < 50 ? 1 : 0;
}

static void draw_creature(int cx, int cy, int64_t now, bool small)
{
    int r = small ? 16 : pet.stage == 1 ? 22 : pet.stage == 2 ? 28 : 33;
    unsigned col = SPECIES_COL[pet.species];
    if (pet.sick) col = 0xB0D080;
    uint16_t body = HEX(col), dark = HEX((col >> 1) & 0x7F7F7F);
    bool asleep = pet.sleeping;
    int bob = asleep ? (int)(2 * sinf(now * 0.002f)) : (int)(3 * fabsf(sinf(now * 0.006f)));
    if (now < eat_until) bob = (int)(4 * fabsf(sinf(now * 0.03f)));
    cy -= bob;
    // shadow
    gfx_round_rect(cx - r, cy + r - 4 + bob, r * 2, 8, 4, HEX(0x3A2A20));
    // species bits behind the body
    if (pet.species == 1)
    {
        gfx_triangle(cx - r + 2, cy - r / 2, cx - r / 2, cy - r - r / 3, cx - 2, cy - r / 2 - 4, body);
        gfx_triangle(cx + r - 2, cy - r / 2, cx + r / 2, cy - r - r / 3, cx + 2, cy - r / 2 - 4, body);
        gfx_triangle(cx - r / 2 - 2, cy - r * 2 / 3, cx - r / 2, cy - r, cx - r / 4, cy - r * 2 / 3, HEX(0xFFD0E0));
        gfx_triangle(cx + r / 2 + 2, cy - r * 2 / 3, cx + r / 2, cy - r, cx + r / 4, cy - r * 2 / 3, HEX(0xFFD0E0));
    }
    if (pet.species == 2)
        for (int k = -2; k <= 2; k++) gfx_triangle(cx + k * r / 3 - 5, cy - r + 6 + abs(k) * 3, cx + k * r / 3 + 5, cy - r + 6 + abs(k) * 3, cx + k * r / 3, cy - r - 6 + abs(k) * 3, HEX(0x2E9A5A));
    if (pet.species == 0) gfx_triangle(cx - r / 3, cy - r + 4, cx + r / 3, cy - r + 4, cx + 2, cy - r - r / 3, body);
    gfx_circle(cx, cy, r, body);
    gfx_circle(cx - r / 2, cy - r / 2, 3, HEX(0xFFFFFF));
    // feet
    gfx_round_rect(cx - r / 2 - 6, cy + r - 6, 12, 7, 3, dark);
    gfx_round_rect(cx + r / 2 - 6, cy + r - 6, 12, 7, 3, dark);
    // grown-up: a little crown
    if (pet.stage == 3)
    {
        int y = cy - r - (pet.species == 1 ? 10 : 4);
        gfx_rect(cx - 9, y, 18, 6, HEX(0xFFD23A));
        for (int k = -1; k <= 1; k++) gfx_triangle(cx + k * 7 - 4, y, cx + k * 7 + 4, y, cx + k * 7, y - 7, HEX(0xFFD23A));
        gfx_circle(cx, y + 3, 1, HEX(0xFF3A5A));
    }
    // face
    int ex = r / 3 + 2, ey = cy - r / 8;
    bool blink = (now / 100) % 40 == 0;
    if (asleep || blink)
    {
        gfx_rect(cx - ex - 4, ey, 8, 2, HEX(0x202030));
        gfx_rect(cx + ex - 4, ey, 8, 2, HEX(0x202030));
    }
    else
    {
        int er = r / 6 + 2;
        gfx_circle(cx - ex, ey, er, HEX(0x202030));
        gfx_circle(cx + ex, ey, er, HEX(0x202030));
        gfx_circle(cx - ex - 1, ey - 2, er / 3 + 1, HEX(0xFFFFFF));
        gfx_circle(cx + ex - 1, ey - 2, er / 3 + 1, HEX(0xFFFFFF));
    }
    gfx_circle(cx - ex - 6, ey + 8, 3, HEX(0xFF7EA6));
    gfx_circle(cx + ex + 6, ey + 8, 3, HEX(0xFF7EA6));
    int m = mood(), my = cy + r / 3;
    if (asleep) gfx_circle(cx, my, 2, HEX(0x202030));
    else if (now < eat_until) { gfx_circle(cx, my, 5, HEX(0x202030)); gfx_rect(cx - 6, my - 6, 12, (now / 120) % 2 ? 6 : 3, body); }
    else if (m == 0) { gfx_circle(cx, my, 6, HEX(0x202030)); gfx_rect(cx - 7, my - 7, 14, 7, body); gfx_circle(cx, my + 2, 3, HEX(0xFF6A8A)); }
    else if (m == 1) gfx_rect(cx - 5, my, 10, 2, HEX(0x202030));
    else { gfx_circle(cx, my + 6, 6, HEX(0x202030)); gfx_rect(cx - 7, my + 6, 14, 7, body); }
    if (pet.sick && !asleep) { gfx_rect(cx + r - 6, cy - 4, 14, 3, HEX(0xFFFFFF)); gfx_rect(cx + r + 6, cy - 4, 3, 3, HEX(0xFF3030)); }
    // dirty: spots and a fly
    if (pet.clean < 40)
    {
        gfx_circle(cx + r / 2, cy + r / 3, 3, HEX(0x7A5A3A));
        gfx_circle(cx - r / 2, cy + r / 2, 2, HEX(0x7A5A3A));
        int fx = cx + (int)(r * 1.2f * cosf(now * 0.004f)), fy = cy - r + (int)(10 * sinf(now * 0.009f));
        gfx_rect(fx, fy, 2, 2, HEX(0x101010));
        gfx_rect(fx - 2, fy - 2, 2, 1, HEX(0xC0C0C0)); gfx_rect(fx + 2, fy - 2, 2, 1, HEX(0xC0C0C0));
    }
    if (asleep)
    {
        int z = (int)(now / 500) % 3;
        for (int k = 0; k <= z; k++) gfx_text(cx + r + k * 8, cy - r - k * 10, "z", k == 2 ? F_BOLD : F_BOLD_S, HEX(0xBFD0FF), 0);
    }
    if (now < hearts_until)
        for (int k = 0; k < 3; k++)
        {
            int hx = cx - 20 + k * 20, hy = cy - r - 10 - (int)((hearts_until - now) / 40 % 20);
            gfx_circle(hx - 3, hy, 4, HEX(0xFF4A7A)); gfx_circle(hx + 3, hy, 4, HEX(0xFF4A7A));
            gfx_triangle(hx - 7, hy + 1, hx + 7, hy + 1, hx, hy + 9, HEX(0xFF4A7A));
        }
    if (now < wash_until)
        for (int k = 0; k < 10; k++)
        {
            int bx = cx + (int)(r * 1.3f * cosf(k * 0.7f + now * 0.004f)), by = cy + (int)(r * 0.9f * sinf(k * 1.3f + now * 0.003f));
            gfx_circle(bx, by, 4 + k % 3, HEX(0xE8F8FF));
            gfx_circle(bx - 1, by - 1, 1, HEX(0xFFFFFF));
        }
}

static void stat_bar(int x, int y, const char *label, float v, uint16_t c)
{
    gfx_text(x, y, label, F_SMALL, C_WHITE, 0);
    gfx_round_rect(x + 38, y + 4, 34, 7, 3, HEX(0x2A2030));
    gfx_round_rect(x + 38, y + 4, (int)(34 * v / 100) + 1, 7, 3, v < 25 ? C_RED : c);
}

static void action_icon(int a, int cx, int cy, uint16_t c)
{
    switch (a)
    {
    case A_FEED: gfx_circle(cx, cy + 1, 7, HEX(0xFF4A4A)); gfx_rect(cx, cy - 9, 2, 5, HEX(0x6A4A2A)); gfx_circle(cx + 4, cy - 7, 3, HEX(0x4AC060)); break;
    case A_PLAY: gfx_circle(cx, cy, 8, HEX(0xFFD23A)); gfx_rect(cx - 8, cy - 1, 16, 2, HEX(0xFF6A3A)); gfx_rect(cx - 1, cy - 8, 2, 16, HEX(0xFF6A3A)); break;
    case A_WASH: gfx_circle(cx - 3, cy + 2, 5, HEX(0xBFE8FF)); gfx_circle(cx + 4, cy - 2, 4, HEX(0xBFE8FF)); gfx_circle(cx + 2, cy + 6, 3, HEX(0xBFE8FF)); break;
    case A_SLEEP: gfx_circle(cx, cy, 8, HEX(0xFFE680)); gfx_circle(cx + 4, cy - 3, 7, c); break;
    case A_HEAL: gfx_round_rect(cx - 8, cy - 4, 16, 8, 4, HEX(0xFFFFFF)); gfx_round_rect(cx, cy - 4, 8, 8, 4, HEX(0xFF4A4A)); break;
    }
}

static void say(const char *t, int ms) { strlcpy(say_text, t, sizeof(say_text)); say_until = millis() + ms; }

static void draw_room(int64_t now)
{
    time_t tt = time(NULL);
    struct tm tm;
    localtime_r(&tt, &tm);
    bool night = tt > 1700000000 && (tm.tm_hour >= 21 || tm.tm_hour < 7);
    bool dark = pet.sleeping;
    gfx_clear(dark ? HEX(0x1A1630) : HEX(0xF6D8C0));
    gfx_rect(0, 150, SCREEN_W, 90, dark ? HEX(0x2A2240) : HEX(0xC89A70));
    for (int i = 0; i < 8; i++) gfx_rect(i * 40 + 4, 150, 2, 90, dark ? HEX(0x221C36) : HEX(0xB08860));
    // window
    gfx_round_rect(220, 34, 80, 62, 6, dark ? HEX(0x3A3050) : HEX(0xFFFFFF));
    gfx_rect(226, 40, 68, 50, night || dark ? HEX(0x0A1030) : HEX(0x8ACBFF));
    if (night || dark) { gfx_circle(278, 54, 8, HEX(0xF2F0D0)); for (int k = 0; k < 6; k++) gfx_rect(232 + k * 10, 46 + (k * 7) % 30, 1, 1, HEX(0xFFFFFF)); }
    else { gfx_circle(278, 54, 9, HEX(0xFFE066)); gfx_circle(240, 78, 7, HEX(0xFFFFFF)); gfx_circle(250, 76, 9, HEX(0xFFFFFF)); }
    gfx_rect(259, 40, 2, 50, dark ? HEX(0x3A3050) : HEX(0xFFFFFF));
    // a little rug + plant
    gfx_round_rect(70, 196, 160, 20, 10, dark ? HEX(0x3A2A5A) : HEX(0x8A6AD0));
    gfx_rect(22, 120, 18, 30, dark ? HEX(0x4A3A2A) : HEX(0xB0603A));
    gfx_circle(31, 112, 12, dark ? HEX(0x1E4A2A) : HEX(0x3AA050));
    // poops
    for (int i = 0; i < pet.poops; i++)
    {
        int x = 250 + i * 22, y = 200;
        gfx_circle(x, y, 7, HEX(0x7A4A22)); gfx_circle(x, y - 6, 5, HEX(0x7A4A22)); gfx_circle(x, y - 10, 3, HEX(0x7A4A22));
        if ((now / 300 + i) % 2) gfx_rect(x - 8, y - 18, 2, 4, HEX(0x90A060));
    }
}

static void draw_main(int64_t now)
{
    draw_room(now);
    if (pet.stage == 0)
    {
        // the egg: wobbles more as it gets ready
        int w = (int)(pet.cp * 0.4f * sinf(now * 0.02f));
        int cx = 150 + w, cy = 140;
        gfx_round_rect(cx - 24, cy - 34, 48, 64, 22, HEX(SPECIES_COL[pet.species]));
        gfx_circle(cx - 8, cy - 14, 5, HEX(0xFFFFFF));
        for (int k = 0; k < pet.cp / 3 && k < 4; k++) gfx_triangle(cx - 16 + k * 8, cy - 4, cx - 12 + k * 8, cy - 12, cx - 8 + k * 8, cy - 4, HEX(0x3A2A20));
        gfx_round_rect(60, 28, 200, 22, 11, HEX(0x0A1424));
        gfx_text_center(SCREEN_W / 2, 31, "Click to keep the egg warm!", F_BOLD_S, C_WHITE);
        game_frame();
        return;
    }
    draw_creature(150, 154, now, false);
    // top: name + stats
    gfx_round_rect(4, 4, 312, 26, 9, HEX(0x0A1424));
    char t[48];
    snprintf(t, sizeof(t), "%s", NAMES[pet.name]);
    gfx_text(10, 7, t, F_BOLD, C_WHITE, 0);
    snprintf(t, sizeof(t), "%s  -  %lu days", STAGE_NAME[pet.stage], (unsigned long)(pet.age_min / 1440));
    gfx_text(12 + gfx_text_width(NAMES[pet.name], F_BOLD) + 8, 11, t, F_SMALL, C_MUTED, 0);
    snprintf(t, sizeof(t), "%d", pet.coins);
    gfx_circle(SCREEN_W - 44, 17, 6, HEX(0xFFD23A));
    gfx_text(SCREEN_W - 34, 9, t, F_BOLD_S, HEX(0xFFD23A), 0);
    gfx_round_rect(4, 34, 80, 70, 9, HEX(0x0A1424));
    stat_bar(8, 36, "Food", pet.hunger, C_GREEN);
    stat_bar(8, 52, "Fun", pet.fun, C_YELLOW);
    stat_bar(8, 68, "Sleep", pet.energy, C_BLUE);
    stat_bar(8, 84, "Clean", pet.clean, HEX(0x5AD8FF));
    // what it says
    const char *line = NULL;
    if (now < say_until) line = say_text;
    else if (!pet.sleeping && (now / 4000) % 3 == 0)
    {
        line = pet.sick ? "I don't feel well..." : pet.hunger < 30 ? "I'm hungry!" : pet.energy < 25 ? "So sleepy..." :
               pet.fun < 30 ? "Play with me!" : pet.clean < 30 ? "I need a bath!" : mood() == 0 ? "I love you!" : NULL;
    }
    if (line)
    {
        int w = gfx_text_width(line, F_BOLD_S) + 16;
        gfx_round_rect(176 - w / 2, 104, w, 20, 10, C_WHITE);
        gfx_triangle(170, 123, 180, 123, 166, 130, C_WHITE);
        gfx_text_center(176, 107, line, F_BOLD_S, HEX(0x202030));
    }
    // the action bar
    gfx_rect(0, 218, SCREEN_W, 22, HEX(0x0A1424));
    for (int a = 0; a < A_COUNT; a++)
    {
        int x = 6 + a * 63;
        bool s = a == act;
        gfx_round_rect(x, 220, 59, 19, 9, s ? C_WHITE : HEX(0x1C2A40));
        action_icon(a, x + 11, 229, s ? C_WHITE : HEX(0x1C2A40));
        gfx_text(x + 22, 222, pet.sleeping && a == A_SLEEP ? "Wake" : ACT_NAME[a], F_BOLD_S, s ? HEX(0x101828) : C_WHITE, 0);
    }
    game_frame();
}

// ---------------------------------------------------------------- the egg, the name

static int choose_egg(void)
{
    int sel = 0;
    while (1)
    {
        gfx_clear(HEX(0xF6D8C0));
        gfx_rect(0, 160, SCREEN_W, 80, HEX(0xC89A70));
        gfx_text_center(SCREEN_W / 2, 18, "Pick an egg!", F_BOLD, HEX(0x3A2A20));
        gfx_text_center(SCREEN_W / 2, 40, "Who will come out?", F_SMALL, HEX(0x6A4A3A));
        for (int i = 0; i < 3; i++)
        {
            int cx = 70 + i * 90, cy = 120 - (i == sel ? (int)(4 * fabsf(sinf(millis() * 0.008f))) : 0);
            if (i == sel) gfx_round_rect(cx - 32, cy - 42, 64, 80, 26, HEX(0xFFFFFF));
            gfx_round_rect(cx - 26, cy - 36, 52, 68, 24, HEX(SPECIES_COL[i]));
            for (int k = 0; k < 3; k++) gfx_circle(cx - 12 + k * 12, cy + (k % 2) * 8, 4, HEX((SPECIES_COL[i] >> 1) & 0x7F7F7F));
            gfx_text_center(cx, 176, SPECIES_NAME[i], F_BOLD_S, i == sel ? HEX(0x101828) : HEX(0x6A4A3A));
        }
        gfx_text_center(SCREEN_W / 2, 216, "Left / right + click", F_SMALL, HEX(0x3A2A20));
        game_frame();
        input_event_t ev = game_input();
        if (ev == EV_LEFT) { sel = (sel + 2) % 3; SFX_MOVE(); }
        if (ev == EV_RIGHT) { sel = (sel + 1) % 3; SFX_MOVE(); }
        if (ev == EV_SELECT) { SFX_SELECT(); return sel; }
        if (ev == EV_STOP) return -1;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static void choose_name(void)
{
    int sel = rnd(12);
    while (1)
    {
        draw_room(millis());
        draw_creature(160, 150, millis(), false);
        gfx_round_rect(40, 14, 240, 54, 14, HEX(0x0A1424));
        gfx_text_center(SCREEN_W / 2, 18, "It hatched! What's its name?", F_BOLD_S, C_MUTED);
        char t[32];
        snprintf(t, sizeof(t), "<   %s   >", NAMES[sel]);
        gfx_text_center(SCREEN_W / 2, 38, t, F_BOLD, C_YELLOW);
        gfx_text_center(SCREEN_W / 2, 222, "Left / right: other name   click: that one!", F_SMALL, HEX(0x3A2A20));
        game_frame();
        input_event_t ev = game_input();
        if (ev == EV_LEFT) { sel = (sel + 11) % 12; SFX_MOVE(); }
        if (ev == EV_RIGHT) { sel = (sel + 1) % 12; SFX_MOVE(); }
        if (ev == EV_SELECT) { pet.name = sel; SFX_SELECT(); return; }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

// ---------------------------------------------------------------- the actions

static void add_cp(int n)
{
    int old = pet.stage;
    pet.cp += n;
    if (pet.stage == 1 && pet.cp >= 25) pet.stage = 2;
    if (pet.stage == 2 && pet.cp >= 90) pet.stage = 3;
    if (pet.stage != old)
    {
        sfx_play((const int[]){523, 90, 659, 90, 784, 90, 1046, 200, 0});
        char t[48];
        snprintf(t, sizeof(t), "%s grew up: %s!", NAMES[pet.name], STAGE_NAME[pet.stage]);
        say(t, 4000);
        hearts_until = millis() + 2500;
    }
}

static void feed(void)
{
    if (pet.sleeping) { say("Shh... sleeping", 1500); return; }
    static const char *const food[3] = {"Apple (free)", "Pizza (free)", "Cake (5 coins)"};
    int f = choose_level("FEED", HEX(0xFF8A5A), food, 3, 0);
    if (f < 0) return;
    if (f == 2 && pet.coins < 5) { say("Not enough coins! Play first", 2200); return; }
    if (pet.hunger > 95) { say("I'm full!", 1500); return; }
    if (f == 0) pet.hunger = clampf(pet.hunger + 25);
    if (f == 1) { pet.hunger = clampf(pet.hunger + 45); pet.clean = clampf(pet.clean - 6); }
    if (f == 2) { pet.coins -= 5; pet.hunger = clampf(pet.hunger + 20); pet.fun = clampf(pet.fun + 25); }
    eat_until = millis() + 1600;
    say(f == 2 ? "CAKE! Best day ever!" : f == 1 ? "Yum, pizza!" : "Crunchy!", 1800);
    sfx_play((const int[]){400, 60, 0, 60, 400, 60, 0, 60, 500, 80, 0});
    add_cp(2);
}

// the catch game: stars fall, move the pet to catch them (stick or tilt)
static void play_catch(void)
{
    if (pet.sleeping) { say("Shh... sleeping", 1500); return; }
    if (pet.energy < 10) { say("Too tired to play...", 1800); return; }
    float x = 160, sx[6], sy[6], sv[6];
    for (int i = 0; i < 6; i++) { sx[i] = 20 + rnd(280); sy[i] = -rnd(200); sv[i] = 1.2f + rnd(100) / 60.0f; }
    int caught = 0;
    int64_t end = millis() + 20000, last = millis();
    bool tilt = mpu_ready();
    while (millis() < end)
    {
        input_event_t ev = game_input();
        if (ev == EV_STOP) break;
        int64_t now = millis();
        float dt = (now - last) / 16.0f;
        if (dt > 3) dt = 3;
        last = now;
        float steer = input_joy_x();
        if (steer == 0 && tilt) { float tx, ty; mpu_tilt(&tx, &ty); steer = tx * 250; }
        x += steer * 0.06f * dt;
        if (x < 20) x = 20;
        if (x > 300) x = 300;
        draw_room(now);
        for (int i = 0; i < 6; i++)
        {
            sy[i] += sv[i] * dt;
            if (sy[i] > 240) { sy[i] = -20; sx[i] = 20 + rnd(280); }
            if (sy[i] > 170 && sy[i] < 200 && fabsf(sx[i] - x) < 24)
            {
                caught++;
                sfx_tone(1200 + (caught % 5) * 100, 30);
                sy[i] = -20; sx[i] = 20 + rnd(280);
            }
            int X = (int)sx[i], Y = (int)sy[i];
            gfx_triangle(X - 8, Y + 2, X + 8, Y + 2, X, Y - 9, HEX(0xFFD23A));
            gfx_triangle(X - 8, Y - 4, X + 8, Y - 4, X, Y + 7, HEX(0xFFD23A));
        }
        draw_creature((int)x, 180, now, true);
        char t[32];
        snprintf(t, sizeof(t), "Stars: %d    %d s", caught, (int)((end - now) / 1000));
        gfx_round_rect(70, 6, 180, 22, 11, HEX(0x0A1424));
        gfx_text_center(SCREEN_W / 2, 9, t, F_BOLD_S, C_YELLOW);
        game_frame();
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    pet.coins += caught;
    pet.fun = clampf(pet.fun + 10 + caught * 2);
    pet.energy = clampf(pet.energy - 8);
    pet.hunger = clampf(pet.hunger - 4);
    char t[48];
    snprintf(t, sizeof(t), "Yay! +%d coins", caught);
    say(t, 2200);
    hearts_until = millis() + 1500;
    sfx_play(SFX_WIN);
    add_cp(3);
}

static void wash(void)
{
    if (pet.sleeping) { say("Shh... sleeping", 1500); return; }
    wash_until = millis() + 2600;
    pet.clean = 100;
    pet.poops = 0;
    say("Splish splash!", 2400);
    sfx_play((const int[]){1500, 30, 1800, 30, 1400, 30, 1900, 30, 1600, 40, 0});
    add_cp(2);
}

// ---------------------------------------------------------------- the app

void game_pet(void)
{
    pet_load();
    if (pet.magic != PET_MAGIC)
    {
        int e = choose_egg();
        if (e < 0) return;
        memset(&pet, 0, sizeof(pet));
        pet.magic = PET_MAGIC;
        pet.species = e;
        pet.hunger = pet.fun = pet.energy = pet.clean = 80;
        pet_save();
    }
    act = 0;
    int64_t last_tick = millis(), last_save = millis();
    while (1)
    {
        input_event_t ev = game_input();
        int64_t now = millis();
        int tx, ty;
        bool tap = touch_tap(&tx, &ty);
        if (ev == EV_STOP || ev == EV_SELECT_LONG) break;
        if (pet.stage == 0)
        {
            if (ev == EV_SELECT || tap)
            {
                pet.cp++;
                sfx_tone(500 + pet.cp * 40, 40);
                if (pet.cp >= 12)
                {
                    sfx_play((const int[]){523, 80, 659, 80, 784, 80, 1046, 240, 0});
                    pet.stage = 1;
                    pet.cp = 0;
                    choose_name();
                    say("Hi! I'm new here!", 3000);
                    hearts_until = millis() + 2000;
                    pet_save();
                }
            }
            draw_main(now);
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (ev == EV_LEFT) { act = (act + A_COUNT - 1) % A_COUNT; SFX_MOVE(); }
        if (ev == EV_RIGHT) { act = (act + 1) % A_COUNT; SFX_MOVE(); }
        if (tap && ty >= 218) { act = tx / 63 < A_COUNT ? tx / 63 : A_COUNT - 1; ev = EV_SELECT; }
        bool pat = ev == EV_UP || (tap && ty > 100 && ty < 210 && tx > 100 && tx < 210);
        if (pat && !pet.sleeping)
        {
            hearts_until = now + 1500;
            pet.fun = clampf(pet.fun + 2);
            sfx_play((const int[]){1046, 50, 1318, 70, 0});
            static const char *const PAT[4] = {"Hihi!", "That tickles!", "More!", "Purrr..."};
            say(PAT[rnd(4)], 1200);
        }
        if (ev == EV_SELECT)
        {
            switch (act)
            {
            case A_FEED: feed(); break;
            case A_PLAY: play_catch(); break;
            case A_WASH: wash(); break;
            case A_SLEEP:
                pet.sleeping = !pet.sleeping;
                say(pet.sleeping ? "Good night..." : "Good morning!", 1500);
                sfx_play(pet.sleeping ? (const int[]){784, 120, 659, 120, 523, 200, 0} : (const int[]){523, 100, 659, 100, 784, 160, 0});
                if (!pet.sleeping && pet.energy > 80) add_cp(2);
                break;
            case A_HEAL:
                if (pet.sick) { pet.sick = 0; pet.bad_min = 0; say("Thank you, I feel better!", 2200); add_cp(1); sfx_play(SFX_LEVEL); }
                else say("I'm not sick!", 1500);
                break;
            }
            pet_save();
            last_tick = millis();
        }
        // time goes by while you watch too
        if (now - last_tick > 5000) { pass_minutes((now - last_tick) / 60000.0f); last_tick = now; }
        if (now - last_save > 30000) { pet_save(); last_save = now; }
        draw_main(now);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    pet_save();
}
