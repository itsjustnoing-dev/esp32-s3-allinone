// Tilt Racer: a 3D road (drawn like the old arcade racers: the road is cut in strips that get smaller
// further away). Tilt the device (or push the stick) to steer, A / click = nitro, B / GPIO3 = brake.
// Pass the cars, reach every checkpoint before the time runs out. Fields -> desert -> snow -> night city.
#include "games.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define SEG_LEN 200.0f
#define ROAD_W 2000.0f
#define CAM_H 1100.0f
#define DEPTH 0.84f          // camera depth (field of view ~100 degrees)
#define DRAW_N 90            // how many road strips are drawn
#define MAX_SPEED (SEG_LEN * 56)   // world units per second
#define NCARS 10
#define CHECK_EVERY 360      // segments between checkpoints
#define W SCREEN_W
#define H SCREEN_H

typedef struct { float z, x, speed; unsigned color; } car_t;
static car_t cars[NCARS];
static float pos, px, speed, sky_off, nitro, shake;
static float time_left;
static int next_check, passed, best;
static int64_t banner_until;
static char banner[32];
static int16_t seg_clip[DRAW_N + 1];   // the lowest free screen line when that strip was drawn (for sprites)

// ---------------------------------------------------------------- the endless road

static float curve_at(int i)
{
    float c = 4.2f * sinf(i * 0.0105f) + 2.4f * sinf(i * 0.031f + 1.3f);
    if (fabsf(c) < 1.6f) return 0;               // straight parts
    return c > 0 ? c - 1.6f : c + 1.6f;
}
static float hill_at(int i) { return 1300 * sinf(i * 0.0135f) + 500 * sinf(i * 0.041f + 2.0f); }

// the 4 worlds: sky top, sky bottom, grass 1, grass 2, road 1, road 2, roadside
static const unsigned THEME[4][7] = {
    {0x3A86E8, 0xA8D8FF, 0x3FA34A, 0x369040, 0x6B6E74, 0x63666C, 0x2E7A34},   // fields
    {0xE89A4A, 0xFFE0A0, 0xE0B870, 0xD6AE66, 0x8A7A6A, 0x827262, 0x6A9A3A},   // desert
    {0x8AA8C8, 0xE8F0F8, 0xF2F6FA, 0xE4EAF0, 0x707A86, 0x68727E, 0x2A5A3A},   // snow
    {0x060818, 0x24204A, 0x101826, 0x0C1420, 0x34343E, 0x2E2E38, 0xFFD060},   // night city
};
static int world(void) { return (int)(pos / SEG_LEN / (CHECK_EVERY * 2)) % 4; }

static unsigned mixc(unsigned a, unsigned b, float t)
{
    if (t <= 0) return a;
    if (t >= 1) return b;
    int r = (a >> 16 & 255) + (int)(((int)(b >> 16 & 255) - (int)(a >> 16 & 255)) * t);
    int g = (a >> 8 & 255) + (int)(((int)(b >> 8 & 255) - (int)(a >> 8 & 255)) * t);
    int bl = (a & 255) + (int)(((int)(b & 255) - (int)(a & 255)) * t);
    return r << 16 | g << 8 | bl;
}

// fill a trapezoid between two screen lines (y1 below y2), clipped to the free part of the screen
static void trap(float y1, float xl1, float xr1, float y2, float xl2, float xr2, int maxy, uint16_t c)
{
    int top = (int)ceilf(y2), bot = (int)y1;
    if (bot >= maxy) bot = maxy - 1;
    if (top < 0) top = 0;
    if (bot < top || y1 - y2 < 0.01f) return;
    for (int y = top; y <= bot; y++)
    {
        float t = (y1 - y) / (y1 - y2);
        int xl = (int)(xl1 + (xl2 - xl1) * t), xr = (int)(xr1 + (xr2 - xr1) * t);
        if (xl < 0) xl = 0;
        if (xr > W) xr = W;
        if (xr > xl) gfx_rect(xl, y, xr - xl, 1, c);
    }
}

// ---------------------------------------------------------------- sprites (cars, trees...)

// a rectangle that is cut off below the line "clip" (hills hide things)
static void crect(int x, int y, int w, int h, int clip, uint16_t c)
{
    if (y + h > clip) h = clip - y;
    if (h > 0 && w > 0) gfx_rect(x, y, w, h, c);
}

// a car from behind; (x, y) = the middle of the bottom, w = its width on the screen
static void draw_car(int x, int y, int w, unsigned color, int clip, bool lights)
{
    if (w < 3) return;
    int h = w * 6 / 10;
    uint16_t body = HEX(color), dark = HEX(mixc(color, 0, 0.45f));
    crect(x - w / 2, y - h, w, h * 7 / 10, clip, body);
    crect(x - w * 4 / 10, y - h - h * 3 / 10, w * 8 / 10, h * 4 / 10, clip, dark);
    crect(x - w * 3 / 10, y - h - h / 5, w * 6 / 10, h / 4 + 1, clip, HEX(0x9FD4FF));
    crect(x - w / 2, y - h * 3 / 10, w * 2 / 10, h / 8 + 1, clip, lights ? HEX(0xFF2020) : HEX(0xA02020));
    crect(x + w * 3 / 10, y - h * 3 / 10, w * 2 / 10, h / 8 + 1, clip, lights ? HEX(0xFF2020) : HEX(0xA02020));
    crect(x - w / 2, y - h / 4, w / 5, h / 4, clip, HEX(0x101010));
    crect(x + w * 3 / 10, y - h / 4, w / 5, h / 4, clip, HEX(0x101010));
}

static void draw_side(int kind, int x, int y, int s, int clip)
{
    // s = size on the screen
    if (s < 2) return;
    switch (kind)
    {
    case 0: // tree
        crect(x - s / 10, y - s / 2, s / 5 + 1, s / 2, clip, HEX(0x6A4222));
        if (y - s < clip) gfx_triangle(x, y - s * 3 / 2, x - s / 2, y - s / 3 > clip ? clip : y - s / 3, x + s / 2, y - s / 3 > clip ? clip : y - s / 3, HEX(0x2E8A3A));
        break;
    case 1: // cactus
        crect(x - s / 8, y - s, s / 4 + 1, s, clip, HEX(0x3A8A3A));
        crect(x - s / 2, y - s * 3 / 4, s / 3, s / 8 + 1, clip, HEX(0x3A8A3A));
        crect(x - s / 2, y - s, s / 8 + 1, s / 4, clip, HEX(0x3A8A3A));
        break;
    case 2: // pine with snow
        crect(x - s / 10, y - s / 3, s / 5 + 1, s / 3, clip, HEX(0x5A3A22));
        if (y - s < clip) gfx_triangle(x, y - s * 3 / 2, x - s / 2, y - s / 4 > clip ? clip : y - s / 4, x + s / 2, y - s / 4 > clip ? clip : y - s / 4, HEX(0x1E5A3A));
        if (y - s < clip) gfx_triangle(x, y - s * 3 / 2, x - s / 5, y - s, x + s / 5, y - s, HEX(0xFFFFFF));
        break;
    case 3: // street light / building
        crect(x - s / 2, y - s * 2, s, s * 2, clip, HEX(0x1A1E30));
        for (int k = 0; k < 4; k++)
            for (int j = 0; j < 2; j++)
                if ((k + j + x / 7) % 3) crect(x - s / 3 + j * s / 3, y - s * 2 + s / 6 + k * s / 2, s / 5 + 1, s / 6 + 1, clip, HEX(0xFFD060));
        break;
    }
}

// ---------------------------------------------------------------- drawing

static void project(float wx, float wy, float wz, float cx, float cy, float *sx, float *sy, float *s)
{
    *s = DEPTH / wz;
    *sx = W / 2 + *s * (wx - cx) * W / 2;
    *sy = H / 2 - *s * (wy - cy) * H / 2;
}

static void draw(int64_t now)
{
    int wd = world();
    const unsigned *th = THEME[wd];
    unsigned fogc = th[1];
    // sky + far hills that slide sideways in the curves
    for (int i = 0; i < 10; i++) gfx_rect(0, i * 13, W, 14, HEX(mixc(th[0], th[1], i / 9.0f)));
    gfx_rect(0, 130, W, H - 130, HEX(th[2]));
    uint16_t hillc = HEX(mixc(th[2], th[1], 0.55f));
    for (int i = 0; i < 6; i++)
    {
        int hx = (int)fmodf(i * 90 - sky_off * 160, 540);
        if (hx < -90) hx += 540;
        gfx_circle(hx, 136, 46 + (i * 13) % 24, hillc);
    }
    if (wd == 3) for (int i = 0; i < 20; i++) gfx_rect((i * 71 + 9) % W, 8 + (i * 37) % 70, 1, 1, HEX(0xFFFFFF));

    int base = (int)(pos / SEG_LEN);
    float bp = fmodf(pos, SEG_LEN) / SEG_LEN;
    float cam_y = hill_at(base) + (hill_at(base + 1) - hill_at(base)) * bp + CAM_H;
    float cam_x = px * ROAD_W;
    float x = 0, dx = -curve_at(base) * bp;
    int maxy = H;
    for (int n = 0; n < DRAW_N; n++)
    {
        int i = base + n;
        float z1 = n * SEG_LEN - bp * SEG_LEN, z2 = z1 + SEG_LEN;
        float ax, ay, as, bx, by, bs;
        if (z1 < 1) z1 = 1;
        project(x, hill_at(i), z1, cam_x, cam_y, &ax, &ay, &as);
        project(x + dx, hill_at(i + 1), z2, cam_x, cam_y, &bx, &by, &bs);
        x += dx;
        dx += curve_at(i);
        seg_clip[n] = maxy;
        if (by >= maxy || ay <= by) continue;
        float fog = n < DRAW_N / 3 ? 0 : (n - DRAW_N / 3) / (float)(DRAW_N * 2 / 3);
        bool alt = (i / 3) % 2;
        float aw = as * ROAD_W * W / 2, bw = bs * ROAD_W * W / 2;
        // grass (the whole width), rumble strips, road, lane lines
        trap(ay, 0, W, by, 0, W, maxy, HEX(mixc(alt ? th[2] : th[3], fogc, fog)));
        trap(ay, ax - aw * 1.15f, ax + aw * 1.15f, by, bx - bw * 1.15f, bx + bw * 1.15f, maxy,
             HEX(mixc(alt ? 0xE8E8E8 : 0xD03030, fogc, fog)));
        bool check = i % CHECK_EVERY == 0;
        trap(ay, ax - aw, ax + aw, by, bx - bw, bx + bw, maxy, check ? HEX(mixc(alt ? 0xFFFFFF : 0x202020, fogc, fog)) : HEX(mixc(alt ? th[4] : th[5], fogc, fog)));
        if (alt && !check)
            for (int l = -1; l <= 1; l += 2)
            {
                float la = ax + aw * l / 3.0f, lb = bx + bw * l / 3.0f;
                trap(ay, la - aw * 0.02f, la + aw * 0.02f, by, lb - bw * 0.02f, lb + bw * 0.02f, maxy, HEX(mixc(0xF0F0F0, fogc, fog)));
            }
        maxy = (int)by;
    }

    // sprites, far to near: roadside things and the other cars
    x = 0; dx = -curve_at(base) * bp;
    float seg_x[DRAW_N];
    for (int n = 0; n < DRAW_N; n++) { seg_x[n] = x; x += dx; dx += curve_at(base + n); }
    for (int n = DRAW_N - 1; n >= 1; n--)
    {
        int i = base + n;
        float z = n * SEG_LEN - bp * SEG_LEN;
        if (z < 50) continue;
        float sx, sy, s;
        project(seg_x[n], hill_at(i), z, cam_x, cam_y, &sx, &sy, &s);
        int clip = seg_clip[n];
        if (sy - 2 > clip) continue;
        if (i % 6 == 0)
        {
            int size = (int)(s * 900 * W / 2);
            float off = ((i / 6) % 2 ? 1.5f : -1.5f) * ROAD_W * s * W / 2;
            draw_side(wd, (int)(sx + off), (int)sy, size, clip);
        }
        if (i % CHECK_EVERY == 0)
        {
            // the checkpoint arch
            int aw = (int)(s * ROAD_W * 1.25f * W / 2), ah = (int)(s * 2600 * W / 2);
            crect((int)sx - aw, (int)sy - ah, aw / 14 + 1, ah, clip, HEX(0xFFD23A));
            crect((int)sx + aw - aw / 14, (int)sy - ah, aw / 14 + 1, ah, clip, HEX(0xFFD23A));
            crect((int)sx - aw, (int)sy - ah, aw * 2, ah / 7 + 1, clip, HEX(0x202020));
            if (ah > 30) gfx_text_center((int)sx, (int)sy - ah + ah / 14 - 6, "CHECKPOINT", F_BOLD_S, HEX(0xFFD23A));
        }
        for (int c = 0; c < NCARS; c++)
        {
            int ci = (int)(cars[c].z / SEG_LEN);
            if (ci != i) continue;
            int cw = (int)(s * 560 * W / 2);
            draw_car((int)(sx + cars[c].x * ROAD_W * s * W / 2), (int)sy, cw, cars[c].color, clip, wd == 3);
        }
    }

    // your car (shakes a bit off the road / in a bump)
    int steer = input_stick_x();
    int jx = shake > 0 ? rnd(5) - 2 : 0, jy = (fabsf(px) > 1 && speed > 100) ? rnd(3) : 0;
    int cx = W / 2 + jx + steer / 25, cy = H - 8 + jy;
    gfx_round_rect(cx - 40, cy - 6, 80, 8, 4, HEX(0x0A0A0A));   // shadow
    draw_car(cx, cy, 78, 0xE0344A, H, true);
    if (nitro > 0 && (input_click_held()) && (now / 60) % 2)
    {
        gfx_triangle(cx - 30, cy - 4, cx - 22, cy - 4, cx - 26, cy + 8, HEX(0x5AC8FF));
        gfx_triangle(cx + 22, cy - 4, cx + 30, cy - 4, cx + 26, cy + 8, HEX(0x5AC8FF));
    }

    // the dashboard
    char t[32];
    gfx_round_rect(4, 4, 82, 34, 9, HEX(0x0A1222));
    snprintf(t, sizeof(t), "%d", (int)(speed / MAX_SPEED * 220));
    gfx_text_big(10, 6, t, F_BOLD, C_WHITE, 2);
    gfx_text(60, 22, "km/h", F_SMALL, C_MUTED, 0);
    gfx_round_rect(W / 2 - 34, 4, 68, 30, 9, time_left < 6 ? HEX(0x6A1010) : HEX(0x0A1222));
    snprintf(t, sizeof(t), "%d", (int)ceilf(time_left));
    gfx_text_big(W / 2 - gfx_text_width(t, F_BOLD), 5, t, F_BOLD, time_left < 6 ? C_RED : C_YELLOW, 2);
    gfx_round_rect(W - 90, 4, 86, 34, 9, HEX(0x0A1222));
    snprintf(t, sizeof(t), "%d m", (int)(pos / SEG_LEN * 2));
    gfx_text(W - 84, 6, t, F_BOLD_S, C_WHITE, 0);
    gfx_text(W - 84, 21, "NITRO", F_SMALL, HEX(0x5AC8FF), 0);
    gfx_round_rect(W - 46, 25, 38, 6, 3, C_CARD);
    gfx_round_rect(W - 46, 25, (int)(38 * nitro) + 1, 6, 3, HEX(0x5AC8FF));
    if (now < banner_until)
    {
        gfx_round_rect(W / 2 - 90, 70, 180, 30, 12, HEX(0x0A1222));
        gfx_text_center(W / 2, 76, banner, F_BOLD, C_YELLOW);
    }
    game_frame();
}

// ---------------------------------------------------------------- the game

static void reset(void)
{
    pos = 0; px = 0; speed = 0; sky_off = 0; nitro = 1; shake = 0;
    time_left = 32; next_check = CHECK_EVERY; passed = 0; banner_until = 0;
    static const unsigned COLS[6] = {0x3A86E8, 0xF0C030, 0x30B050, 0xE0E0E0, 0x8A50D0, 0xF07830};
    for (int c = 0; c < NCARS; c++)
    {
        cars[c].z = SEG_LEN * (30 + c * 45 + rnd(30));
        cars[c].x = (rnd(3) - 1) * 0.6f;
        cars[c].speed = MAX_SPEED * (0.35f + rnd(30) / 100.0f);
        cars[c].color = COLS[c % 6];
    }
}

void game_racer(void)
{
    int ctl = control_choose("TILT RACER", "racer", "tilt to steer", "push left / right");
    if (ctl < 0) return;
    best = score_load("racer", 0);
    reset();
    int64_t last = millis();
    int64_t start = millis() + 2600;   // 3, 2, 1, GO!
    int last_count = -1;
    while (1)
    {
        input_event_t ev = game_input();
        if (ev == EV_SELECT_LONG)
        {
            pause_result_t r = game_pause_menu("TILT RACER");
            if (r == PAUSE_QUIT) break;
            if (r == PAUSE_RESTART) { reset(); start = millis() + 2600; }
            last = millis();
            continue;
        }
        int64_t now = millis();
        float dt = (now - last) / 1000.0f;
        if (dt > 0.1f) dt = 0.1f;
        last = now;
        if (now < start)
        {
            int count = (int)((start - now) / 870) + 1;
            if (count != last_count) { last_count = count; sfx_tone(660, 120); }
            draw(now);
            char t[4];
            snprintf(t, sizeof(t), "%d", count);
            gfx_circle(W / 2, 110, 30, HEX(0x0A1222));
            gfx_text_big(W / 2 - gfx_text_width(t, F_BOLD) * 3 / 2, 92, t, F_BOLD, C_YELLOW, 3);
            game_frame();
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        if (last_count != 0) { last_count = 0; sfx_tone(1320, 300); snprintf(banner, sizeof(banner), "GO!"); banner_until = now + 900; }

        // driving
        float sp = speed / MAX_SPEED;
        bool brake = input_fire_held();
        bool boost = input_click_held() && nitro > 0;
        float top = MAX_SPEED * (boost ? 1.35f : 1.0f);
        if (fabsf(px) > 1.0f) top = MAX_SPEED * 0.35f;      // on the grass: slow
        if (brake) speed -= MAX_SPEED * 1.6f * dt;
        else if (speed < top) speed += MAX_SPEED * (boost ? 0.9f : 0.45f) * dt;
        else speed -= MAX_SPEED * 0.8f * dt;
        if (speed < 0) speed = 0;
        if (boost) nitro -= dt / 3.0f;
        else if (nitro < 1) nitro += dt / 14.0f;
        if (nitro < 0) nitro = 0;
        float steer = input_stick_x() / 100.0f;
        px += steer * dt * 2.2f * (sp > 0.1f ? 1 : sp * 10);
        int seg = (int)(pos / SEG_LEN);
        px -= dt * 2.0f * sp * sp * curve_at(seg) * 0.075f;   // the curve pushes you outwards
        if (px < -2.2f) px = -2.2f;
        if (px > 2.2f) px = 2.2f;
        pos += speed * dt;
        sky_off += curve_at(seg) * sp * dt * 0.02f;
        if (shake > 0) shake -= dt;
        time_left -= dt;

        // the other cars: drive on, bump into you
        for (int c = 0; c < NCARS; c++)
        {
            cars[c].z += cars[c].speed * dt;
            float dz = cars[c].z - pos;
            if (dz < -SEG_LEN * 4)
            {
                cars[c].z = pos + SEG_LEN * (DRAW_N + rnd(40));
                cars[c].x = (rnd(3) - 1) * 0.6f;
                passed++;
            }
            if (dz > SEG_LEN * 0.2f && dz < SEG_LEN * 1.2f && fabsf(cars[c].x - px) < 0.42f && speed > cars[c].speed)
            {
                speed = cars[c].speed * 0.6f;
                cars[c].z += SEG_LEN * 0.8f;
                shake = 0.4f;
                sfx_tone(140, 120);
            }
        }
        // a checkpoint
        if (seg >= next_check)
        {
            next_check += CHECK_EVERY;
            float add = 26 - (next_check / CHECK_EVERY) * 0.8f;
            if (add < 14) add = 14;
            time_left += add;
            snprintf(banner, sizeof(banner), "CHECKPOINT  +%d s", (int)add);
            banner_until = now + 1500;
            sfx_play((const int[]){880, 60, 1175, 60, 1568, 120, 0});
        }
        if (time_left <= 0)
        {
            time_left = 0;
            draw(now);
            sfx_play(SFX_LOSE);
            int m = (int)(pos / SEG_LEN * 2);
            bool nb = m > best;
            if (nb) { best = m; score_save("racer", best); }
            char l1[40], l2[32];
            snprintf(l1, sizeof(l1), "%d m, %d cars passed", m, passed);
            snprintf(l2, sizeof(l2), nb ? "NEW BEST: %d m!" : "Best %d m", best);
            if (!game_over_panel("TIME'S UP!", l1, l2, nb)) break;
            reset();
            start = millis() + 2600;
            last_count = -1;
            last = millis();
            continue;
        }
        draw(now);
        vTaskDelay(pdMS_TO_TICKS(1));
    }
}
