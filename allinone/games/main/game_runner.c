// Runner: run as far as you can. Jump over crates and spikes, duck under birds, grab coins and shields.
// Click / A / up / GPIO3 = jump (hold = higher, again in the air = double jump), down = duck / drop fast.
// The hero can be your own drawing from Pixel Art ("Use as Runner hero"). Day turns into night as you run.
#include "games.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define GROUND 200
#define HERO_X 56
#define MAXOBS 6
#define MAXCOIN 16
#define MAXDUST 24

enum { O_CRATE, O_TALL, O_SPIKES, O_BIRD_LOW, O_BIRD_HIGH, O_SHIELD };
typedef struct { bool on; int type; float x; int y, w, h; } obs_t;
typedef struct { bool on; float x, y; } coin_t;
typedef struct { float x, y, vx, vy; int life; uint16_t c; } dust_t;

static obs_t obs[MAXOBS];
static coin_t coins[MAXCOIN];
static dust_t dust[MAXDUST];
static float hy, vy, speed, dist, scroll, next_spawn;
static int jumps, ncoins, best, frame;
static bool ducking, shield, on_ground, jump_held;
static int64_t hurt_until;

// the hero: 16 x 16 pixels, drawn 2x
static uint16_t hero_px[256];
static uint8_t hero_a[256];
static bool custom_hero;
static const char *const DEF_HERO[16] = {
    "................",
    ".....KKKKKK.....",
    "....KOOOOOOK....",
    "...KOOOOOOOOK...",
    "...KOWWOOWWOK...",
    "...KOWKOOWKOK...",
    "...KOOOOOOOOK...",
    "...KOOPKKPOOK...",
    "....KOOOOOOK....",
    ".....KKKKKK.....",
    "....KBBBBBBK....",
    "...KBBYBBYBBK...",
    "....KBBBBBBK....",
    ".....KK..KK.....",
    "....KRRK.KRRK...",
    "....KKKK.KKKK...",
};

static uint16_t pal(char c)
{
    switch (c)
    {
    case 'K': return HEX(0x1A1420);
    case 'O': return HEX(0xFF9A3C);
    case 'W': return HEX(0xFFFFFF);
    case 'B': return HEX(0x3A8CFF);
    case 'Y': return HEX(0xFFE066);
    case 'R': return HEX(0xFF4A4A);
    case 'P': return HEX(0xFF7EB6);
    }
    return 0;
}

static void load_hero(void)
{
    custom_hero = sd_mount() && hero_load(hero_px, hero_a);
    if (custom_hero) return;
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++)
        {
            char c = DEF_HERO[y][x];
            hero_a[y * 16 + x] = c != '.';
            hero_px[y * 16 + x] = pal(c);
        }
}

// the hero at (x, y) = top left, 2x size; squash = ducking (half as high); step = running legs
static void draw_hero(int x, int y, bool squash, int step)
{
    for (int r = 0; r < 16; r++)
    {
        int sr = r;
        int dy = squash ? y + 16 + r : y + r * 2;
        int hgt = squash ? 1 : 2;
        for (int c = 0; c < 16; c++)
        {
            int sc = c;
            if (!custom_hero && step && r >= 13) sc = c < 8 ? c + 1 : c - 1;   // feet closer together
            if (sc < 0 || sc > 15 || !hero_a[sr * 16 + sc]) continue;
            gfx_rect(x + c * 2, dy, 2, hgt, hero_px[sr * 16 + sc]);
        }
    }
}

static void puff(float x, float y, int n, uint16_t c)
{
    for (int i = 0; i < MAXDUST && n > 0; i++)
        if (dust[i].life <= 0)
        {
            dust[i] = (dust_t){x, y, (rnd(100) - 50) / 40.0f - speed * 0.3f, -rnd(100) / 60.0f, 14 + rnd(10), c};
            n--;
        }
}

static void reset(void)
{
    memset(obs, 0, sizeof(obs));
    memset(coins, 0, sizeof(coins));
    memset(dust, 0, sizeof(dust));
    hy = GROUND - 32; vy = 0; speed = 3.3f; dist = 0; scroll = 0; next_spawn = 260;
    jumps = 0; ncoins = 0; ducking = false; shield = false; on_ground = true; hurt_until = 0;
}

static void spawn(void)
{
    // what comes: more kinds the further you run
    int kinds = dist < 400 ? 2 : dist < 1200 ? 4 : 5;
    int t = rnd(kinds);
    if (rnd(14) == 0) t = O_SHIELD;
    static const int order[5] = {O_CRATE, O_SPIKES, O_BIRD_LOW, O_TALL, O_BIRD_HIGH};
    if (t != O_SHIELD) t = order[t];
    for (int i = 0; i < MAXOBS; i++)
        if (!obs[i].on)
        {
            obs_t o = {true, t, SCREEN_W + 10, 0, 22, 22};
            if (t == O_CRATE) { o.y = GROUND - 22; }
            if (t == O_TALL) { o.h = 40; o.y = GROUND - 40; }
            if (t == O_SPIKES) { o.w = 36; o.h = 12; o.y = GROUND - 12; }
            if (t == O_BIRD_LOW) { o.w = 24; o.h = 14; o.y = GROUND - 44; }
            if (t == O_BIRD_HIGH) { o.w = 24; o.h = 14; o.y = GROUND - 84; }
            if (t == O_SHIELD) { o.w = 16; o.h = 16; o.y = GROUND - 60; }
            obs[i] = o;
            break;
        }
    // coins: a little arc over the thing, or a line on the ground
    if (rnd(3) && t != O_SHIELD)
    {
        int n = 5, k = 0;
        bool arc = t == O_CRATE || t == O_TALL || t == O_SPIKES;
        for (int i = 0; i < MAXCOIN && k < n; i++)
            if (!coins[i].on)
            {
                float x = SCREEN_W + 10 + (arc ? -36 : 40) + k * 18;
                float y = arc ? GROUND - 60 - (t == O_TALL ? 26 : 0) - (int)(sinf(k * 3.14159f / (n - 1)) * 26) : GROUND - 14;
                coins[i] = (coin_t){true, x, y};
                k++;
            }
    }
    float gap = 150 + rnd(140) + speed * 18;
    next_spawn = gap;
}

// ---------------------------------------------------------------- drawing

static uint16_t lerp_col(unsigned a, unsigned b, float t)
{
    int r = (a >> 16 & 255) + (int)(((int)(b >> 16 & 255) - (int)(a >> 16 & 255)) * t);
    int g = (a >> 8 & 255) + (int)(((int)(b >> 8 & 255) - (int)(a >> 8 & 255)) * t);
    int bl = (a & 255) + (int)(((int)(b & 255) - (int)(a & 255)) * t);
    return HEX(r << 16 | g << 8 | bl);
}

static unsigned mix_rgb(unsigned a, unsigned b, float t)
{
    unsigned r = (a >> 16 & 255) + (int)(((int)(b >> 16 & 255) - (int)(a >> 16 & 255)) * t);
    unsigned g = (a >> 8 & 255) + (int)(((int)(b >> 8 & 255) - (int)(a >> 8 & 255)) * t);
    unsigned bl = (a & 255) + (int)(((int)(b & 255) - (int)(a & 255)) * t);
    return r << 16 | g << 8 | bl;
}

static void draw(void)
{
    // the sky: day -> sunset -> night -> morning, every 1500 m
    static const unsigned TOP[4] = {0x4A9BFF, 0x5A4A9A, 0x070B1E, 0x6A7ACF};
    static const unsigned BOT[4] = {0xBFE6FF, 0xFF9A5A, 0x1A2450, 0xFFC09A};
    float ph = fmodf(dist / 1500.0f, 4.0f);
    int k = (int)ph;
    float f = ph - k;
    f = f < 0.7f ? 0 : (f - 0.7f) / 0.3f;   // stays a while, then changes
    unsigned t0 = TOP[k], t1 = TOP[(k + 1) % 4], b0 = BOT[k], b1 = BOT[(k + 1) % 4];
    bool night = (k == 2 && f < 0.5f) || (k == 1 && f > 0.5f);
    for (int i = 0; i < 12; i++)
    {
        float y = i / 11.0f;
        unsigned now_c = mix_rgb(t0, b0, y), next_c = mix_rgb(t1, b1, y);
        gfx_rect(0, i * (GROUND / 12), SCREEN_W, GROUND / 12 + 1, lerp_col(now_c, next_c, f));
    }
    if (k == 2 || (k == 1 && f > 0.3f) || (k == 3 && f < 0.3f))
        for (int i = 0; i < 24; i++) gfx_rect((i * 97 + 13 - (int)(scroll * 0.05f)) % SCREEN_W, 26 + (i * 53) % 110, 1 + (i % 3 == 0), 1 + (i % 3 == 0), HEX(0xDDE6FF));
    // sun or moon
    if (night) { gfx_circle(250, 52, 13, HEX(0xF2F0D8)); gfx_circle(256, 48, 11, lerp_col(t0, t1, f)); }
    else gfx_circle(250, 56, 15, k == 1 ? HEX(0xFFB860) : HEX(0xFFF2A0));
    // far mountains and near hills (move slower than the ground)
    uint16_t far = night ? HEX(0x1C2448) : k == 1 ? HEX(0x7A4A7A) : HEX(0x7FA6D8);
    uint16_t near = night ? HEX(0x14361E) : k == 1 ? HEX(0x4A6A3A) : HEX(0x5FAE5A);
    for (int i = 0; i < 5; i++)
    {
        int mx = (int)(i * 100 - fmodf(scroll * 0.2f, 100)) - 20;
        gfx_triangle(mx, GROUND - 4, mx + 60, GROUND - 70 - (i * 37) % 30, mx + 120, GROUND - 4, far);
    }
    for (int i = 0; i < 6; i++)
    {
        int hx = (int)(i * 70 - fmodf(scroll * 0.5f, 70)) - 10;
        gfx_circle(hx + 35, GROUND + 18, 44, near);
    }
    // clouds
    for (int i = 0; i < 3; i++)
    {
        int cx = (int)(i * 130 + 40 - fmodf(scroll * 0.12f, 390));
        if (cx < -60) cx += 390;
        uint16_t cc = night ? HEX(0x2A3460) : HEX(0xFFFFFF);
        gfx_circle(cx, 44 + i * 18, 10, cc); gfx_circle(cx + 12, 40 + i * 18, 13, cc); gfx_circle(cx + 26, 45 + i * 18, 9, cc);
    }
    // the ground
    gfx_rect(0, GROUND, SCREEN_W, SCREEN_H - GROUND, night ? HEX(0x3A2A1E) : HEX(0x8A5A32));
    gfx_rect(0, GROUND, SCREEN_W, 6, night ? HEX(0x2A6A34) : HEX(0x4FC060));
    for (int i = 0; i < 12; i++)
    {
        int gx = (int)(i * 32 - fmodf(scroll, 32));
        gfx_rect(gx, GROUND + 14 + (i % 2) * 10, 10, 3, night ? HEX(0x2A1E14) : HEX(0x6A4224));
        gfx_rect(gx + 6, GROUND + 6, 3, 3, night ? HEX(0x2A6A34) : HEX(0x3FA050));
    }

    // coins
    for (int i = 0; i < MAXCOIN; i++)
        if (coins[i].on)
        {
            int w = 1 + (int)(5 * fabsf(sinf((frame + i * 7) * 0.12f)));
            gfx_round_rect((int)coins[i].x - w, (int)coins[i].y - 6, w * 2 + 1, 12, w, HEX(0xFFD23A));
            if (w > 2) gfx_rect((int)coins[i].x - 1, (int)coins[i].y - 3, 2, 6, HEX(0xFFF4B0));
        }
    // obstacles
    for (int i = 0; i < MAXOBS; i++)
    {
        if (!obs[i].on) continue;
        obs_t *o = &obs[i];
        int x = (int)o->x, y = o->y;
        switch (o->type)
        {
        case O_CRATE:
        case O_TALL:
            for (int by = y; by < y + o->h; by += 20)
            {
                int bh = y + o->h - by < 20 ? y + o->h - by : 20;
                gfx_rect(x, by, o->w, bh, HEX(0xB07A3E));
                gfx_frame(x, by, o->w, bh, 2, HEX(0x6B4422));
                gfx_triangle(x + 2, by + 2, x + 6, by + 2, x + o->w - 2, by + bh - 4, HEX(0x8A5A2A));
            }
            break;
        case O_SPIKES:
            for (int s = 0; s < o->w; s += 9) gfx_triangle(x + s, y + o->h, x + s + 4, y, x + s + 9, y + o->h, HEX(0xC8D0DA));
            gfx_rect(x, y + o->h - 2, o->w, 2, HEX(0x6A7280));
            break;
        case O_BIRD_LOW:
        case O_BIRD_HIGH:
        {
            bool up = (frame / 6) % 2;
            gfx_round_rect(x + 2, y + 4, 18, 9, 4, HEX(0x5A4AA8));
            gfx_circle(x + 20, y + 6, 5, HEX(0x5A4AA8));
            gfx_triangle(x + 24, y + 5, x + 30, y + 7, x + 24, y + 9, C_ORANGE);
            gfx_rect(x + 21, y + 4, 2, 2, C_WHITE);
            if (up) gfx_triangle(x + 6, y + 5, x + 16, y + 5, x + 10, y - 6, HEX(0x8A7AE0));
            else gfx_triangle(x + 6, y + 9, x + 16, y + 9, x + 10, y + 18, HEX(0x8A7AE0));
            break;
        }
        case O_SHIELD:
            gfx_circle(x + 8, y + 8 + (int)(3 * sinf(frame * 0.15f)), 9, HEX(0x5AC8FF));
            gfx_circle(x + 8, y + 8 + (int)(3 * sinf(frame * 0.15f)), 6, HEX(0xBFF0FF));
            break;
        }
    }
    // dust / sparkles
    for (int i = 0; i < MAXDUST; i++)
        if (dust[i].life > 0) gfx_rect((int)dust[i].x, (int)dust[i].y, 3, 3, dust[i].c);
    // the hero (blinks after a shield hit)
    bool blink = millis() < hurt_until && (frame / 3) % 2;
    if (!blink) draw_hero(HERO_X, (int)hy - (on_ground && !ducking ? (frame / 4) % 2 : 0), ducking && on_ground, on_ground && (frame / 5) % 2);
    if (shield)
    {
        int cy = (int)hy + (ducking && on_ground ? 24 : 16);
        gfx_frame(HERO_X - 3, cy - 19, 38, 38, 1, HEX(0x5AC8FF));
        gfx_frame(HERO_X - 1, cy - 17, 34, 34, 1, HEX(0xBFF0FF));
    }

    // score
    char t[32];
    gfx_round_rect(6, 4, 92, 20, 10, HEX(0x0A1424));
    snprintf(t, sizeof(t), "%d m", (int)(dist / 10));
    gfx_text(14, 6, t, F_BOLD_S, C_WHITE, 0);
    gfx_round_rect(104, 4, 60, 20, 10, HEX(0x0A1424));
    gfx_circle(116, 14, 6, HEX(0xFFD23A));
    snprintf(t, sizeof(t), "%d", ncoins);
    gfx_text(126, 6, t, F_BOLD_S, HEX(0xFFD23A), 0);
    snprintf(t, sizeof(t), "Best %d m", best);
    gfx_text(SCREEN_W - 8 - gfx_text_width(t, F_SMALL), 7, t, F_SMALL, night ? C_MUTED : HEX(0x0A1424), 0);
    game_frame();
}

// ---------------------------------------------------------------- the game

static bool hits(const obs_t *o)
{
    int hx0 = HERO_X + 6, hx1 = HERO_X + 26;
    int hy0 = (int)hy + (ducking && on_ground ? 18 : 4), hy1 = (int)hy + 32;
    int m = o->type == O_SPIKES ? 3 : 2;
    return hx1 > o->x + m && hx0 < o->x + o->w - m && hy1 > o->y + m && hy0 < o->y + o->h - m;
}

void game_runner(void)
{
    best = score_load("runner", 0);
    load_hero();
    reset();
    bool started = false;
    int64_t last = millis();
    while (1)
    {
        input_event_t ev = game_input();
        if (ev == EV_SELECT_LONG)
        {
            pause_result_t r = game_pause_menu("RUNNER");
            if (r == PAUSE_QUIT) return;
            if (r == PAUSE_RESTART) { reset(); started = false; }
            last = millis();
            continue;
        }
        bool jump_now = ev == EV_SELECT || ev == EV_UP || ev == EV_STOP;
        bool held = input_click_held() || input_fire_held() || input_stick_y() < -50;
        ducking = input_stick_y() > 50;
        if (jump_now)
        {
            started = true;
            if (on_ground || jumps < 2)
            {
                vy = jumps == 0 ? -7.4f : -6.2f;
                jumps++;
                on_ground = false;
                jump_held = true;
                sfx_tone(jumps == 1 ? 620 : 880, 30);
                if (jumps == 2) puff(HERO_X + 16, hy + 32, 6, C_WHITE);
            }
        }
        if (!held) jump_held = false;

        int64_t now = millis();
        float dt = (now - last) / 16.0f;
        if (dt > 3) dt = 3;
        last = now;
        frame++;
        if (started)
        {
            // jump: holding the button makes it go higher, down = drop fast
            float g = (jump_held && vy < 0) ? 0.30f : 0.62f;
            if (ducking && !on_ground) g = 1.4f;
            vy += g * dt;
            hy += vy * dt;
            if (hy >= GROUND - 32)
            {
                if (!on_ground) { puff(HERO_X + 16, GROUND - 2, 5, HEX(0xD9B98C)); }
                hy = GROUND - 32; vy = 0; on_ground = true; jumps = 0;
            }
            speed += 0.0009f * dt;
            if (speed > 8.5f) speed = 8.5f;
            float move = speed * dt;
            dist += move;
            scroll += move;
            next_spawn -= move;
            if (next_spawn <= 0) spawn();
            if (on_ground && frame % 6 == 0) puff(HERO_X + 4, GROUND - 3, 1, HEX(0xD9B98C));
            for (int i = 0; i < MAXOBS; i++)
            {
                if (!obs[i].on) continue;
                obs[i].x -= move * (obs[i].type == O_BIRD_LOW || obs[i].type == O_BIRD_HIGH ? 1.25f : 1.0f);
                if (obs[i].x < -50) { obs[i].on = false; continue; }
                if (!hits(&obs[i])) continue;
                if (obs[i].type == O_SHIELD)
                {
                    obs[i].on = false;
                    shield = true;
                    sfx_play((const int[]){660, 40, 990, 40, 1320, 60, 0});
                    continue;
                }
                if (millis() < hurt_until) continue;
                if (shield)
                {
                    shield = false;
                    hurt_until = millis() + 1200;
                    obs[i].on = false;
                    puff(obs[i].x + 10, obs[i].y + 8, 10, HEX(0x5AC8FF));
                    sfx_tone(300, 120);
                    continue;
                }
                // crash!
                puff(HERO_X + 16, hy + 16, 14, HEX(0xFF6A3A));
                draw();
                sfx_play(SFX_LOSE);
                int m = (int)(dist / 10);
                bool nb = m > best;
                if (nb) { best = m; score_save("runner", best); }
                char l1[40], l2[32];
                snprintf(l1, sizeof(l1), "%d m   +   %d coins", (int)(dist / 10), ncoins);
                snprintf(l2, sizeof(l2), nb ? "NEW BEST: %d m!" : "Best %d m", best);
                if (!game_over_panel("OUCH!", l1, l2, nb)) return;
                reset();
                started = false;
                last = millis();
                break;
            }
            for (int i = 0; i < MAXCOIN; i++)
            {
                if (!coins[i].on) continue;
                coins[i].x -= move;
                if (coins[i].x < -10) { coins[i].on = false; continue; }
                int cy = (int)coins[i].y, cx = (int)coins[i].x;
                int top = (int)hy + (ducking && on_ground ? 18 : 2);
                if (cx > HERO_X && cx < HERO_X + 32 && cy > top - 4 && cy < (int)hy + 34)
                {
                    coins[i].on = false;
                    ncoins++;
                    dist += 10;   // a coin = 1 m extra
                    puff(cx, cy, 4, HEX(0xFFE680));
                    sfx_tone(1320 + (ncoins % 4) * 120, 25);
                }
            }
        }
        for (int i = 0; i < MAXDUST; i++)
            if (dust[i].life > 0)
            {
                dust[i].x += dust[i].vx * dt;
                dust[i].y += dust[i].vy * dt;
                dust[i].vy += 0.08f * dt;
                dust[i].life -= (int)(dt + 0.5f);
            }
        draw();
        if (!started)
        {
            gfx_round_rect(SCREEN_W / 2 - 90, 92, 180, 44, 12, HEX(0x0A1424));
            gfx_text_center(SCREEN_W / 2, 96, "Click to start!", F_BOLD, C_WHITE);
            gfx_text_center(SCREEN_W / 2, 116, custom_hero ? "Your own hero runs!" : "Down = duck", F_SMALL, C_MUTED);
            game_frame();
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}
