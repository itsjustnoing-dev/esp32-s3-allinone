// Star Flight (a 3D space flight) and Loud Bird (your voice is the joystick; only on the board with a microphone).
#include "games.h"
#include "theme.h"
#include "touch.h"
#include "fx.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// ================================================================== Star Flight
// You look out of the front of a space ship. Everything has a place in 3D (x, y, z); dividing by z makes far things small.

#define NOBJ 44
#define NST 130
enum { K_ROCK, K_RING, K_GEM };
typedef struct { float x, y, z, r; uint8_t kind, on, look; } obj_t;
static EXT_RAM_BSS_ATTR obj_t ob[NOBJ];
static EXT_RAM_BSS_ATTR struct { float x, y, z; } st3[NST];
static EXT_RAM_BSS_ATTR struct { float x, y, vx, vy, life; uint16_t c; } bit3[60];
static float px, py, cam_cos, cam_sin;      // where the ship is, and how much it leans

static void see(float x, float y, float z, float *ox, float *oy)
{
    float k = 190 / z, a = (x - px) * k, b = (y - py) * k;
    *ox = 160 + a * cam_cos - b * cam_sin;
    *oy = 120 + a * cam_sin + b * cam_cos;
}

static void bits3(float x, float y, int n, uint16_t c)
{
    for (int i = 0; i < 60 && n > 0; i++)
        if (bit3[i].life <= 0)
        {
            float a = rnd(628) / 100.0f, v = 30 + rnd(130);
            bit3[i].x = x; bit3[i].y = y;
            bit3[i].vx = cosf(a) * v; bit3[i].vy = sinf(a) * v;
            bit3[i].life = 0.3f + rnd(50) / 100.0f;
            bit3[i].c = c;
            n--;
        }
}

static uint16_t fog(uint32_t rgb, float z)      // far things are darker
{
    int k = (int)(255 - z * 0.25f);
    return gfx_mix(HEX(0x080A18), HEX(rgb), k < 0 ? 0 : k);
}

static void draw_obj(const obj_t *o, int64_t now)
{
    float X, Y, z = o->z;
    see(o->x, o->y, z, &X, &Y);
    int R = (int)(o->r * 190 / z);
    if (X < -R - 10 || X > 330 + R || Y < -R - 10 || Y > 250 + R) return;
    if (o->kind == K_ROCK)
    {
        if (R < 2) { gfx_rect((int)X, (int)Y, 2, 2, fog(0x8A7A6A, z)); return; }
        float turn = now * 0.0006f * (1 + o->look % 3) + o->look;
        gfx_circle((int)X, (int)Y, R, fog(0x4A3E36, z));
        gfx_circle((int)(X + cosf(o->look) * R * 0.3f), (int)(Y + sinf(o->look) * R * 0.3f), (int)(R * 0.88f), fog(0x4A3E36, z));   // not a perfect ball
        gfx_circle((int)(X - R * 0.14f), (int)(Y - R * 0.16f), (int)(R * 0.82f), fog(0x7A6A5A, z));
        gfx_circle((int)(X - R * 0.28f), (int)(Y - R * 0.32f), (int)(R * 0.52f), fog(0x9A8874, z));
        if (R > 6)
            for (int k = 0; k < 3; k++)         // craters: they turn with the rock
            {
                float q = turn + k * 2.1f;
                gfx_circle((int)(X + cosf(q) * R * 0.5f), (int)(Y + sinf(q * 1.3f) * R * 0.45f), R / 6, fog(0x3C322C, z));
            }
        return;
    }
    if (R < 3) R = 3;
    if (o->kind == K_RING)
    {
        gfx_ring((int)X, (int)Y, R, R / 8 + 1, fog(0xB87A10, z));
        gfx_ring((int)X, (int)Y - R / 24, R, R / 12 + 1, fog(0xFFD84D, z));
        return;
    }
    gfx_triangle((int)(X - R * 0.7f), (int)Y, (int)(X + R * 0.7f), (int)Y, (int)X, (int)Y - R, fog(0x8AE8FF, z));
    gfx_triangle((int)(X - R * 0.7f), (int)Y, (int)(X + R * 0.7f), (int)Y, (int)X, (int)Y + R, fog(0x2A9AE0, z));
    gfx_triangle((int)(X - R * 0.3f), (int)Y, (int)(X + R * 0.1f), (int)Y, (int)X, (int)Y - R, fog(0xFFFFFF, z));
}

static void spawn_wave(int beat, float speed, float *ring_x, float *ring_y)
{
    bool ring = beat % 5 == 0;
    int count = ring || speed > 330 ? 2 : 1;
    for (int n = 0; n < count; n++)
        for (int i = 0; i < NOBJ; i++)
        {
            obj_t *o = &ob[i];
            if (o->on) continue;
            o->on = 1;
            o->z = 900;
            o->look = rnd(250);
            if (ring && n == 0)                 // the rings make a winding road
            {
                *ring_x = fmaxf(-260, fminf(260, *ring_x + rnd(161) - 80));
                *ring_y = fmaxf(-180, fminf(180, *ring_y + rnd(121) - 60));
                o->kind = beat % 55 == 0 ? K_GEM : K_RING;
                o->x = *ring_x; o->y = *ring_y;
                o->r = o->kind == K_GEM ? 14 : 34;
            }
            else
            {
                o->kind = K_ROCK;
                o->r = 14 + rnd(26);
                o->x = px + rnd(640) - 320;
                o->y = py + rnd(460) - 230;
            }
            break;
        }
}

void game_flight(void)
{
    if (control_choose("STAR FLIGHT", "flight", "tilt to steer the ship", "push the stick to steer") < 0) return;
again:
    memset(ob, 0, sizeof(ob));
    memset(bit3, 0, sizeof(bit3));
    for (int i = 0; i < NST; i++) { st3[i].x = rnd(1200) - 600; st3[i].y = rnd(900) - 450; st3[i].z = 30 + rnd(770); }
    px = py = 0;
    float vx = 0, vy = 0, dist = 0, speed = 190, spawn = 0, flash = 0, cool = 0, laser = 0, ring_x = 0, ring_y = 0;
    int shield = 3, rings = 0, rocks = 0, beat = 0, best = score_load("flight", 0);
    int64_t last = millis();
    fx_start();
    while (1)
    {
        input_event_t ev = game_input();
        if ((ev == EV_SELECT_LONG && !input_click_held()) || ev == EV_STOP)     // (holding the click = firing)
        {
            fx_hum(0, 60, 0, 2);
            pause_result_t r = game_pause_menu("STAR FLIGHT");
            if (r == PAUSE_QUIT) break;
            if (r == PAUSE_RESTART) goto again;
            last = millis();
            continue;
        }
        int64_t now = millis();
        float dt = (now - last) / 1000.0f;
        last = now;
        if (dt > 0.08f) dt = 0.08f;

        // steering: the ship leans into the turn
        float sx = input_stick_x() / 100.0f, sy = input_stick_y() / 100.0f;
        bool fire = input_btn(BTN_B) || input_click_held();
        int tx, ty;
        if (touch_enabled() && touch_read(&tx, &ty))
        {
            sx = fmaxf(-1, fminf(1, (tx - 160) / 110.0f));
            sy = fmaxf(-1, fminf(1, (ty - 120) / 80.0f));
            fire = true;
        }
        vx += (sx * 230 - vx) * fminf(1, dt * 5);
        vy += (sy * 170 - vy) * fminf(1, dt * 5);
        px = fmaxf(-300, fminf(300, px + vx * dt));
        py = fmaxf(-220, fminf(220, py + vy * dt));
        speed = fminf(520, 190 + dist * 0.016f);
        dist += speed * dt * 0.5f;
        fx_hum(0, 46 + speed * 0.09f, 0.12f, 2);
        flash -= dt; cool -= dt; laser -= dt;
        spawn -= speed * dt;
        if (spawn <= 0) { spawn = 58; spawn_wave(++beat, speed, &ring_x, &ring_y); }
        float roll = -vx / 230 * 0.22f;
        cam_cos = cosf(roll); cam_sin = sinf(roll);

        if (fire && cool <= 0)
        {
            cool = 0.24f; laser = 0.09f;
            fx_playv(FX_ZAP, 0.35f, 1.6f);
            int hit = -1;
            for (int i = 0; i < NOBJ; i++)        // the closest rock in front of the aim
                if (ob[i].on && ob[i].kind == K_ROCK && ob[i].z < 640 && hypotf(ob[i].x - px, ob[i].y - py) < ob[i].r + 12 + ob[i].z * 0.03f
                    && (hit < 0 || ob[i].z < ob[hit].z)) hit = i;
            if (hit >= 0)
            {
                float X, Y;
                see(ob[hit].x, ob[hit].y, ob[hit].z, &X, &Y);
                bits3(X, Y, 14, C_ORANGE);
                ob[hit].on = 0;
                rocks++;
                fx_playv(FX_BOOM, 0.5f, 1.3f);
            }
        }

        // ---- draw: the sky, a planet with a ring, the stars (as stripes: we are fast)
        gfx_clear(HEX(0x04050E));
        int cx = 232 - (int)(px * 0.09f), cy = 66 - (int)(py * 0.09f);
        gfx_circle(cx, cy, 31, HEX(0x1B2A5A)); gfx_circle(cx - 3, cy - 3, 27, HEX(0x2C4690));
        gfx_circle(cx - 8, cy - 8, 18, HEX(0x4468C0)); gfx_circle(cx - 12, cy - 12, 8, HEX(0x7A9AE8));
        gfx_line(cx - 48, cy + 13, cx + 48, cy - 13, 2, HEX(0xC8A878));
        for (int i = 0; i < NST; i++)
        {
            st3[i].z -= speed * dt;
            if (st3[i].z < 24) { st3[i].z = 800; st3[i].x = px + rnd(1200) - 600; st3[i].y = py + rnd(900) - 450; }
            float x1, y1, x2, y2, z = st3[i].z;
            see(st3[i].x, st3[i].y, z, &x1, &y1);
            if (x1 < 0 || x1 >= 319 || y1 < 0 || y1 >= 239) continue;
            see(st3[i].x, st3[i].y, z + speed * 0.06f, &x2, &y2);
            uint16_t c = gfx_mix(HEX(0x1A2040), HEX(0xE8F0FF), 255 - (int)(z * 0.25f));
            if (z < 420) gfx_line(x1, y1, x2, y2, z < 160 ? 2 : 1, c);
            else gfx_rect((int)x1, (int)y1, 1, 1, c);
        }
        uint8_t order[NOBJ];
        int n = 0;
        for (int i = 0; i < NOBJ; i++) if (ob[i].on) order[n++] = i;
        for (int a = 1; a < n; a++)                // far things first
        {
            int v = order[a], b = a;
            while (b > 0 && ob[order[b - 1]].z < ob[v].z) { order[b] = order[b - 1]; b--; }
            order[b] = v;
        }
        for (int a = 0; a < n; a++)
        {
            obj_t *o = &ob[order[a]];
            o->z -= speed * dt;
            if (o->z >= 26) { draw_obj(o, now); continue; }
            float d = hypotf(o->x - px, o->y - py);   // it passes us now: did we touch it?
            o->on = 0;
            if (o->kind == K_ROCK && d < o->r + 9 && flash <= 0)
            {
                shield--; flash = 1.2f;
                fx_play(FX_BOOM);
                bits3(160, 130, 24, C_RED);
            }
            else if (o->kind == K_RING && d < o->r + 6)
            {
                rings++;
                fx_playv(FX_DING, 0.8f, 1 + (rings % 8) * 0.12f);
                bits3(160, 120, 16, C_YELLOW);
            }
            else if (o->kind == K_GEM && d < o->r + 16)
            {
                if (shield < 5) shield++;
                fx_play(FX_MATCH);
                bits3(160, 120, 20, C_BLUE);
            }
        }
        for (int i = 0; i < 60; i++)
            if (bit3[i].life > 0)
            {
                bit3[i].life -= dt; bit3[i].x += bit3[i].vx * dt; bit3[i].y += bit3[i].vy * dt;
                gfx_rect((int)bit3[i].x, (int)bit3[i].y, 3, 3, bit3[i].c);
            }
        if (laser > 0)
        {
            gfx_line(70, 239, 158, 122, 4, HEX(0x20FFB0)); gfx_line(250, 239, 162, 122, 4, HEX(0x20FFB0));
            gfx_circle(160, 120, 5, HEX(0xC0FFE8));
        }
        // the aim and the cockpit
        gfx_ring(160, 120, 9, 1, HEX(0x7AF0D8)); gfx_rect(160, 118, 1, 5, HEX(0x7AF0D8)); gfx_rect(158, 120, 5, 1, HEX(0x7AF0D8));
        gfx_triangle(0, 239, 0, 196, 96, 239, HEX(0x1A1F38)); gfx_triangle(319, 239, 319, 196, 224, 239, HEX(0x1A1F38));
        gfx_line(0, 196, 96, 239, 2, HEX(0x3D4A80)); gfx_line(319, 196, 224, 239, 2, HEX(0x3D4A80));
        gfx_round_rect(88, 218, 144, 30, 12, HEX(0x1A1F38));
        for (int k = 0; k < 5; k++)
            gfx_round_rect(98 + k * 12, 226, 9, 8, 3, k < shield ? (shield == 1 ? C_RED : HEX(0x2EE6C5)) : HEX(0x30385C));
        char s[48];
        snprintf(s, sizeof(s), "%d", (int)(speed * 10));
        gfx_text(166, 222, s, F_BOLD_S, C_WHITE, 0);
        gfx_text(170 + gfx_text_width(s, F_BOLD_S), 221, "km/h", F_SMALL, C_DIM, 0);
        int score = (int)dist / 10 + rings * 50 + rocks * 10;
        snprintf(s, sizeof(s), "%d", score);
        gfx_text(10, 6, s, F_BOLD, C_WHITE, 0);
        snprintf(s, sizeof(s), "%d", rings);
        gfx_ring(SCREEN_W - 46, 15, 7, 2, C_YELLOW);
        gfx_text(SCREEN_W - 34, 6, s, F_BOLD, C_YELLOW, 0);
        if (dist < 400) gfx_text_center(160, 40, "Fly through the rings!   A = laser", F_BOLD_S, C_WHITE);
        if (flash > 0.9f) gfx_tint(0, 0, SCREEN_W, SCREEN_H, HEX(0xFF2040), (int)((flash - 0.9f) * 400));
        game_frame();
        if (shield <= 0)
        {
            fx_hum(0, 60, 0, 2);
            vTaskDelay(pdMS_TO_TICKS(500));
            fx_stop();
            bool rec = score > best;
            if (rec) score_save("flight", score);
            char a1[40], a2[64];
            snprintf(a1, sizeof(a1), "Score %d", score);
            snprintf(a2, sizeof(a2), "%d rings, %d rocks, best %d", rings, rocks, rec ? score : best);
            if (!game_over_panel("CRASH!", a1, a2, rec)) return;
            goto again;
        }
        vTaskDelay(1);
    }
    fx_hum(0, 60, 0, 2);
    fx_stop();
}

// ================================================================== Loud Bird
#if CONFIG_IDF_TARGET_ESP32P4
bool room_mic_start(void);      // app_mic.c
void room_mic_stop(void);
float room_mic_db(void);        // how loud it is now (a quiet room is about -60, shouting close by about -10)

static void draw_bird(int x, int y, float vy, bool loud, int t)
{
    uint16_t y1 = HEX(0xFFC830), y2 = HEX(0xF09A18);
    int f = loud ? (t / 60) % 3 - 1 : 0;
    gfx_triangle(x - 13, y - 2, x - 24, y - 8 + f, x - 22, y + 5 + f, y2);                          // tail
    gfx_circle(x, y, 14, HEX(0x8A4A08)); gfx_circle(x, y, 13, y1);
    gfx_circle(x + 2, y + 6, 7, HEX(0xFFF0C0));                                                     // belly
    gfx_triangle(x - 9, y - 1, x + 4, y - 1, x - 8, y + (loud ? -14 * f - 2 : 10), y2);             // wing
    gfx_circle(x + 6, y - 5, 5, HEX(0xFFFFFF));
    gfx_circle(x + 8, y - 5 + (vy > 60 ? 2 : vy < -60 ? -2 : 0), 2, HEX(0x101010));
    if (loud)
    {
        gfx_triangle(x + 11, y - 3, x + 25, y - 6, x + 12, y + 2, HEX(0xFF7A30));
        gfx_triangle(x + 11, y + 3, x + 22, y + 9, x + 10, y + 7, HEX(0xE05A18));
    }
    else gfx_triangle(x + 11, y - 2, x + 22, y + 2, x + 11, y + 5, HEX(0xFF7A30));
}

void game_loudbird(void)
{
    int best = score_load("loudbird", 0);
again:
    if (!room_mic_start())
    {
        ui_message("The microphone doesn't answer", "Restart the device and try again", C_RED);
        vTaskDelay(pdMS_TO_TICKS(2500));
        return;
    }
    float y = 120, vy = 0, world = 0, loud = 0, floor_db = -60, quiet = 0;
    int score = 0, quiet_n = 0;
    bool started = false, quit = false;
    static struct { float x, gap; } gate[4];
    for (int i = 0; i < 4; i++) { gate[i].x = 420 + i * 150; gate[i].gap = 70 + rnd(60); }
    int64_t last = millis(), listen_from = last + 500, listen_until = last + 1400;
    while (1)
    {
        input_event_t ev = game_input();
        if (ev == EV_SELECT_LONG || ev == EV_STOP)
        {
            pause_result_t r = game_pause_menu("LOUD BIRD");
            if (r == PAUSE_RESUME) { last = millis(); continue; }
            quit = r == PAUSE_QUIT;
            break;
        }
        int64_t now = millis();
        float dt = (now - last) / 1000.0f;
        last = now;
        if (dt > 0.08f) dt = 0.08f;
        float db = room_mic_db();
        bool listening = now < listen_until;              // how loud is the room itself?
        if (listening && now > listen_from) { quiet += db; quiet_n++; floor_db = quiet / quiet_n; }
        float l = fmaxf(0, fminf(1, (db - floor_db - 7) / 26));   // 0 = quiet, 1 = really loud
        loud += (l - loud) * fminf(1, dt * (l > loud ? 22 : 9));
        if (!started && !listening && loud > 0.15f) started = true;
        float fly = 78 + score * 1.6f, step = started ? dt * fly : 0;
        if (started)
        {
            if (loud > 0.04f) vy += (-60 - loud * 250 - vy) * fminf(1, dt * 9);   // loud = up
            else vy = fminf(190, vy + 330 * dt);                                  // quiet = it falls
            y += vy * dt;
            if (y < 16) { y = 16; vy = 0; }
            world += step;
        }
        else y = 120 + sinf(now * 0.004f) * 6;

        // sky, sun, hills, the gates
        for (int r = 0; r < 53; r++) gfx_rect(0, r * 4, SCREEN_W, 4, gfx_mix(HEX(0x3A2A78), HEX(0xFF9A78), r * 255 / 53));
        gfx_circle(246, 96, 30, HEX(0xFFE0A0)); gfx_circle(246, 96, 24, HEX(0xFFF2D0));
        for (int k = -1; k < 5; k++) gfx_circle(k * 90 - (int)(world * 0.25f) % 90 + 45, 226, 62, HEX(0x6A4A8A));
        for (int k = -1; k < 7; k++) gfx_circle(k * 60 - (int)(world * 0.5f) % 60 + 30, 226, 36, HEX(0x4A3A78));
        bool crash = y > 200;
        int gap_h = 104 - (score > 20 ? 20 : score);
        for (int i = 0; i < 4; i++)
        {
            float before = gate[i].x;
            gate[i].x -= step;
            if (before >= 60 && gate[i].x < 60) { score++; sfx_tone(900 + (score % 8) * 80, 35); }
            if (gate[i].x < -40) { gate[i].x += 600; gate[i].gap = 40 + rnd(70); }
            int gx = (int)gate[i].x, top = (int)gate[i].gap - 10, bot = top + gap_h;
            for (int s = 0; s < 2; s++)
            {
                int yy = s ? bot : 0, hh = s ? 212 - bot : top;
                gfx_rect(gx - 16, yy, 32, hh, HEX(0x2FA86A)); gfx_rect(gx - 16, yy, 7, hh, HEX(0x5AD892)); gfx_rect(gx + 10, yy, 6, hh, HEX(0x1E7A4C));
                gfx_round_rect(gx - 20, s ? bot : top - 12, 40, 12, 4, HEX(0x3CC07C));
            }
            if (fabsf(gate[i].x - 80) < 29 && (y - 12 < top || y + 12 > bot)) crash = true;
        }
        gfx_rect(0, 212, SCREEN_W, 28, HEX(0x2A2148));
        gfx_line_glow(212, HEX(0x8A6AE0));
        draw_bird(80, (int)y, vy, loud > 0.1f, (int)now);
        for (int k = 0; k < 3; k++)
            if (loud > 0.1f + k * 0.28f) gfx_arc(104, (int)y, 12 + k * 9, 2, 62, 118, HEX(0xFFFFFF));     // the sound coming out
        // how loud you are
        gfx_text(10, 217, "You", F_BOLD_S, C_WHITE, 0);
        for (int k = 0; k < 24; k++)
            gfx_round_rect(44 + k * 11, 220, 8, 12, 3, k < loud * 24 ? (k < 14 ? C_GREEN : k < 20 ? C_YELLOW : C_RED) : HEX(0x443A6A));
        char s[40];
        if (started)
        {
            snprintf(s, sizeof(s), "%d", score);
            int w = gfx_text_width(s, F_BOLD) * 2;
            gfx_text_big(161 - w / 2, 9, s, F_BOLD, HEX(0x2A1A50), 2);
            gfx_text_big(160 - w / 2, 8, s, F_BOLD, C_WHITE, 2);
        }
        else
        {
            gfx_popup(40, 26, 240, 58, C_YELLOW);
            gfx_text_center(160, 36, listening ? "Sssh... listening to the room" : "Sing, shout or clap!", F_BOLD, C_WHITE);
            gfx_text_center(160, 58, listening ? "be quiet for a moment" : "loud = fly up, quiet = fall", F_SMALL, C_MUTED);
        }
        game_frame();
        if (crash && started)
        {
            room_mic_stop();
            sfx_play((const int[]){500, 60, 380, 60, 260, 120, 0});
            vTaskDelay(pdMS_TO_TICKS(600));
            bool rec = score > best;
            if (rec) { best = score; score_save("loudbird", best); }
            char a1[40], a2[40];
            snprintf(a1, sizeof(a1), "%d gates", score);
            snprintf(a2, sizeof(a2), "Best %d", best);
            if (!game_over_panel("BONK!", a1, a2, rec)) return;
            goto again;
        }
        vTaskDelay(1);
    }
    room_mic_stop();
    if (!quit) goto again;
}
#endif
