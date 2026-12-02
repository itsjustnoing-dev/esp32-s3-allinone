// Star Shooter: waves of aliens march across the sky. Your ship fires by itself; steer with the joystick.
// Blue stars give a double shot for a while, hearts give an extra life. Hold click = pause.
#include "games.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

#define TOP 26
#define AC 8          // alien columns
#define AR 4          // alien rows
#define MAXB 24       // bullets
#define MAXE 16       // enemy bombs
#define NSTARS 40

typedef struct { float x, y; bool on; } shot_t;
typedef struct { float x, y; int kind; bool on; } drop_t;   // kind 0 = double shot, 1 = life

static bool alive[AR][AC];
static float ax, ay, adir, ship_x, ship_up;   // ship_up: how far above its normal place (0..70)
static shot_t shots[MAXB], bombs[MAXE];
static drop_t drop;
static int score, best, lives, wave, left, double_until_ms;
static int64_t next_fire, hit_flash_until, double_end;
static float star_y[NSTARS];
static uint8_t star_x[NSTARS];

static void new_wave(void)
{
    for (int r = 0; r < AR; r++) for (int c = 0; c < AC; c++) alive[r][c] = true;
    left = AR * AC;
    ax = 40; ay = TOP + 14; adir = 1;
    memset(bombs, 0, sizeof(bombs));
}

static void reset(void)
{
    score = 0; lives = 3; wave = 1;
    ship_x = SCREEN_W / 2;
    ship_up = 0;
    memset(shots, 0, sizeof(shots));
    drop.on = false;
    double_end = 0;
    new_wave();
}

static void draw_alien(int x, int y, int row, bool frame)
{
    static const uint16_t cols[] = {HEX(0xFF7EB6), HEX(0xB98CFF), HEX(0x5AA9FF), HEX(0x55DB9A)};
    uint16_t c = cols[row % 4];
    gfx_round_rect(x - 9, y - 5, 18, 10, 4, c);
    gfx_rect(x - 5, y - 2, 3, 3, C_BG);
    gfx_rect(x + 2, y - 2, 3, 3, C_BG);
    int l = frame ? 2 : 0;
    gfx_rect(x - 9 - l, y + 4, 3, 4, c);
    gfx_rect(x + 6 + l, y + 4, 3, 4, c);
    gfx_rect(x - 6, y - 8, 2, 3, c);
    gfx_rect(x + 4, y - 8, 2, 3, c);
}

static void draw(void)
{
    gfx_clear(HEX(0x05080F));
    for (int i = 0; i < NSTARS; i++)
        gfx_rect(star_x[i] * SCREEN_W / 256, (int)star_y[i], 1 + (i % 3 == 0), 1 + (i % 3 == 0), i % 3 ? C_DIM : C_MUTED);
    bool frame = (millis() / 400) % 2;
    for (int r = 0; r < AR; r++)
        for (int c = 0; c < AC; c++)
            if (alive[r][c]) draw_alien((int)ax + c * 30, (int)ay + r * 22, r, frame);
    for (int i = 0; i < MAXB; i++) if (shots[i].on) gfx_rect((int)shots[i].x - 1, (int)shots[i].y - 5, 2, 8, C_YELLOW);
    for (int i = 0; i < MAXE; i++) if (bombs[i].on) gfx_round_rect((int)bombs[i].x - 2, (int)bombs[i].y - 4, 4, 8, 2, C_RED);
    if (drop.on)
    {
        if (drop.kind == 0) { gfx_circle((int)drop.x, (int)drop.y, 6, C_BLUE); gfx_text((int)drop.x - 3, (int)drop.y - 7, "2", F_BOLD_S, C_WHITE, 0); }
        else { gfx_circle((int)drop.x - 3, (int)drop.y - 2, 4, C_RED); gfx_circle((int)drop.x + 3, (int)drop.y - 2, 4, C_RED); gfx_triangle((int)drop.x - 7, (int)drop.y, (int)drop.x + 7, (int)drop.y, (int)drop.x, (int)drop.y + 7, C_RED); }
    }
    // ship (blinks after a hit)
    if (millis() > hit_flash_until || (millis() / 80) % 2)
    {
        int sx = (int)ship_x, sy = SCREEN_H - 18 - (int)ship_up;
        gfx_triangle(sx, sy - 10, sx - 12, sy + 8, sx + 12, sy + 8, millis() < double_end ? C_BLUE : C_ACCENT);
        gfx_rect(sx - 2, sy - 4, 4, 6, C_WHITE);
        gfx_rect(sx - 6, sy + 8, 4, 3 + (int)(millis() / 60) % 3, C_ORANGE);
        gfx_rect(sx + 2, sy + 8, 4, 3 + (int)(millis() / 70) % 3, C_ORANGE);
    }
    gfx_rect(0, 0, SCREEN_W, TOP - 2, C_HEADER);
    gfx_rect(0, TOP - 2, SCREEN_W, 2, C_PURPLE);
    gfx_text(10, 5, "STAR SHOOTER", F_BOLD, C_PURPLE, 0);
    char t[48];
    snprintf(t, sizeof(t), "Wave %d  %d", wave, score);
    gfx_text(150, 6, t, F_NORMAL, C_WHITE, 0);
    for (int i = 0; i < lives && i < 5; i++)
        gfx_triangle(300 - i * 14, 7, 294 - i * 14, 19, 306 - i * 14, 19, C_ACCENT);
    game_frame();
}

static void fire(float x)
{
    for (int i = 0; i < MAXB; i++)
        if (!shots[i].on) { shots[i] = (shot_t){x, SCREEN_H - 30 - ship_up, true}; return; }
}

void game_shooter(void)
{
    if (control_choose("STAR SHOOTER", "shooter", "tilt to fly the ship", "push left / right") < 0) return;
    best = score_load("shooter", 0);
    for (int i = 0; i < NSTARS; i++) { star_x[i] = rnd(256); star_y[i] = TOP + rnd(SCREEN_H - TOP); }
    reset();
    int64_t last = millis();
    (void)double_until_ms;
    while (1)
    {
        input_event_t ev = game_input();
        if (ev == EV_SELECT_LONG)
        {
            pause_result_t r = game_pause_menu("STAR SHOOTER");
            if (r == PAUSE_QUIT) return;
            if (r == PAUSE_RESTART) reset();
            last = millis();
            continue;
        }
        int64_t now = millis();
        float dt = (now - last) / 16.0f;
        if (dt > 3) dt = 3;
        last = now;

        for (int i = 0; i < NSTARS; i++)
        {
            star_y[i] += (0.3f + (i % 3) * 0.4f) * dt;
            if (star_y[i] > SCREEN_H) { star_y[i] = TOP; star_x[i] = rnd(256); }
        }
        ship_x += input_stick_x() * 0.06f * dt;
        if (ship_x < 12) ship_x = 12;
        if (ship_x > SCREEN_W - 12) ship_x = SCREEN_W - 12;
        ship_up -= input_stick_y() * 0.04f * dt;   // up / down (stick or tilting)
        if (ship_up < 0) ship_up = 0;
        if (ship_up > 70) ship_up = 70;
        if (now >= next_fire) // auto fire
        {
            if (now < double_end) { fire(ship_x - 7); fire(ship_x + 7); }
            else fire(ship_x);
            next_fire = now + 260;
            sfx_tone(1200, 6);
        }
        for (int i = 0; i < MAXB; i++)
            if (shots[i].on && (shots[i].y -= 6 * dt) < TOP) shots[i].on = false;

        // aliens march; they speed up as fewer are left
        float sp = (0.35f + wave * 0.08f + (AR * AC - left) * 0.03f) * dt;
        ax += adir * sp;
        int minc = AC, maxc = -1, maxr = -1;
        for (int r = 0; r < AR; r++) for (int c = 0; c < AC; c++)
            if (alive[r][c]) { if (c < minc) minc = c; if (c > maxc) maxc = c; if (r > maxr) maxr = r; }
        if (ax + minc * 30 < 12 || ax + maxc * 30 > SCREEN_W - 12) { adir = -adir; ay += 8; ax += adir * sp * 2; }
        // bombs
        if (rnd(100) < 2 + wave)
        {
            int c = rnd(AC);
            for (int r = AR - 1; r >= 0; r--)
                if (alive[r][c])
                {
                    for (int i = 0; i < MAXE; i++)
                        if (!bombs[i].on) { bombs[i] = (shot_t){ax + c * 30, ay + r * 22 + 8, true}; break; }
                    break;
                }
        }
        bool ship_hit = false;
        for (int i = 0; i < MAXE; i++)
        {
            if (!bombs[i].on) continue;
            bombs[i].y += (2.2f + wave * 0.2f) * dt;
            if (bombs[i].y > SCREEN_H) bombs[i].on = false;
            else if (fabsf(bombs[i].x - ship_x) < 11 && fabsf(bombs[i].y - (SCREEN_H - 18 - ship_up)) < 10 && now > hit_flash_until) { bombs[i].on = false; ship_hit = true; }
        }
        // shots hit aliens
        for (int i = 0; i < MAXB; i++)
        {
            if (!shots[i].on) continue;
            for (int r = 0; r < AR && shots[i].on; r++)
                for (int c = 0; c < AC; c++)
                {
                    float x = ax + c * 30, y = ay + r * 22;
                    if (alive[r][c] && fabsf(shots[i].x - x) < 10 && fabsf(shots[i].y - y) < 8)
                    {
                        alive[r][c] = false;
                        shots[i].on = false;
                        left--;
                        score += 10 * (AR - r) + wave * 2;
                        SFX_HIT();
                        if (!drop.on && rnd(14) == 0) drop = (drop_t){x, y, rnd(4) == 0, true};
                        break;
                    }
                }
        }
        // power ups
        if (drop.on)
        {
            drop.y += 1.6f * dt;
            if (drop.y > SCREEN_H) drop.on = false;
            else if (fabsf(drop.x - ship_x) < 14 && fabsf(drop.y - (SCREEN_H - 18 - ship_up)) < 14)
            {
                drop.on = false;
                if (drop.kind == 0) double_end = now + 8000; else if (lives < 5) lives++;
                sfx_play(SFX_LEVEL);
            }
        }
        if (left == 0) { wave++; sfx_play(SFX_WIN); new_wave(); }
        if (ship_hit || (maxr >= 0 && ay + maxr * 22 > SCREEN_H - 40))
        {
            lives--;
            sfx_tone(150, 200);
            hit_flash_until = now + 1500;
            if (maxr >= 0 && ay + maxr * 22 > SCREEN_H - 40) ay = TOP + 14;   // they landed: push them back up
            if (lives <= 0)
            {
                draw();
                sfx_play(SFX_LOSE);
                bool nb = score > best;
                if (nb) { best = score; score_save("shooter", best); }
                char l1[40], l2[32];
                snprintf(l1, sizeof(l1), "Score %d   Wave %d", score, wave);
                snprintf(l2, sizeof(l2), nb ? "NEW BEST SCORE!" : "Best %d", best);
                if (!game_over_panel("GAME OVER", l1, l2, nb)) return;
                reset();
                last = millis();
                continue;
            }
        }
        draw();
        vTaskDelay(pdMS_TO_TICKS(3));
    }
}
