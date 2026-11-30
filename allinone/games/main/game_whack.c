// Whack-a-Mole: moles pop out of 9 holes. Move the hammer (joystick) and click, or just tap the hole.
// Gold mole = 3 points, a bomb = don't hit it! 45 seconds, it gets faster. Hits in a row give a combo bonus.
#include "games.h"
#include "touch.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <math.h>

#define HOLES 9
#define ROUND_MS 45000
enum { M_NONE, M_MOLE, M_GOLD, M_BOMB };
typedef struct { int kind; int64_t up_at, until, hit_at; bool hit; } hole_t;
static hole_t h[HOLES];
static int cur = 4, score, combo, best_combo;
static int64_t start, shake_until, pop_text_until;
static char pop_text[16];
static int pop_hole;

static void hole_pos(int i, int *cx, int *cy) { *cx = 64 + (i % 3) * 96; *cy = 78 + (i / 3) * 56; }

static void draw_mole(int cx, int cy, int kind, int rise, bool hit)
{
    // rise 0..20 = how far out of the hole
    int y = cy + 14 - rise;
    if (kind == M_BOMB)
    {
        gfx_circle(cx, y - 4, 12, HEX(0x22222A));
        gfx_circle(cx - 4, y - 8, 3, HEX(0x5A5A66));
        gfx_rect(cx + 6, y - 20, 3, 6, HEX(0x8A6A3A));
        if ((millis() / 100) % 2) gfx_circle(cx + 8, y - 22, 3, C_ORANGE);
        return;
    }
    uint16_t fur = kind == M_GOLD ? HEX(0xF2C230) : HEX(0x8A5A34), nose = HEX(0xFF8AA0);
    gfx_circle(cx, y - 2, 14, fur);
    gfx_rect(cx - 14, y - 2, 29, 14, fur);
    gfx_circle(cx, y + 2, 7, kind == M_GOLD ? HEX(0xFFE48A) : HEX(0xC79A6E));   // snout
    gfx_circle(cx, y - 1, 3, nose);
    if (hit)
    {
        // dizzy X eyes + stars
        for (int k = -2; k <= 2; k++) { gfx_rect(cx - 7 + k, y - 9 + k, 2, 2, C_BG); gfx_rect(cx - 7 + k, y - 9 - k, 2, 2, C_BG); gfx_rect(cx + 6 + k, y - 9 + k, 2, 2, C_BG); gfx_rect(cx + 6 + k, y - 9 - k, 2, 2, C_BG); }
        int a = (int)(millis() / 60);
        for (int s = 0; s < 3; s++) gfx_circle(cx + (int)(16 * cosf(a * 0.3f + s * 2.1f)), y - 22 + (int)(4 * sinf(a * 0.3f + s * 2.1f)), 2, C_YELLOW);
    }
    else
    {
        gfx_circle(cx - 6, y - 8, 3, C_BG);
        gfx_circle(cx + 6, y - 8, 3, C_BG);
        gfx_circle(cx - 5, y - 9, 1, C_WHITE);
        gfx_circle(cx + 7, y - 9, 1, C_WHITE);
    }
    if (kind == M_GOLD) gfx_triangle(cx - 8, y - 15, cx + 8, y - 15, cx, y - 24, C_YELLOW);   // a little crown
}

static void draw(int64_t now)
{
    int sx = now < shake_until ? ((now / 30) % 2 ? 3 : -3) : 0;
    gfx_clear(HEX(0x2F7A3A));
    // stripes of grass
    for (int y = 30; y < SCREEN_H; y += 16) gfx_rect(0, y, SCREEN_W, 8, HEX(0x358A42));
    gfx_rect(0, 0, SCREEN_W, 26, C_HEADER);
    char t[32];
    snprintf(t, sizeof(t), "Score %d", score);
    gfx_text(8, 5, t, F_BOLD, C_WHITE, 0);
    int left = (int)((ROUND_MS - (now - start)) / 1000);
    if (left < 0) left = 0;
    snprintf(t, sizeof(t), "%d s", left);
    gfx_text_center(SCREEN_W / 2, 5, t, F_BOLD, left <= 10 ? C_RED : C_YELLOW);
    if (combo >= 3) { snprintf(t, sizeof(t), "Combo x%d", combo); gfx_text(310 - gfx_text_width(t, F_BOLD_S), 7, t, F_BOLD_S, C_ORANGE, 0); }
    for (int i = 0; i < HOLES; i++)
    {
        int cx, cy;
        hole_pos(i, &cx, &cy);
        cx += sx;
        gfx_circle(cx, cy + 14, 24, HEX(0x5A3A22));   // the dirt
        gfx_rect(cx - 24, cy + 14, 49, 12, HEX(0x5A3A22));
        gfx_circle(cx, cy + 16, 19, HEX(0x1A0F08));    // the hole
        if (h[i].kind)
        {
            int64_t age = now - h[i].up_at, rest = h[i].until - now;
            int rise = age < 120 ? (int)(age * 20 / 120) : rest < 120 ? (int)(rest * 20 / 120) : 20;
            if (h[i].hit) rise = 20 - (int)((now - h[i].hit_at) * 20 / 400);
            if (rise > 0) draw_mole(cx, cy, h[i].kind, rise, h[i].hit);
        }
        gfx_rect(cx - 26, cy + 26, 53, 14, HEX(0x2F7A3A));   // grass in front hides the bottom
        gfx_rect(cx - 26, cy + 26, 53, 4, HEX(0x3E9A4C));
    }
    // the hammer over the chosen hole
    int cx, cy;
    hole_pos(cur, &cx, &cy);
    bool swing = now - h[cur].hit_at < 150;
    int hx = cx + 18 + sx, hy = cy - (swing ? 6 : 22);
    gfx_rect(hx - 2, hy, 5, 26, HEX(0xA8743A));
    gfx_round_rect(hx - 12, hy - 8, 26, 12, 4, HEX(0xC8C8D0));
    if (now < pop_text_until)
    {
        hole_pos(pop_hole, &cx, &cy);
        gfx_text_center(cx, cy - 34 - (int)((pop_text_until - now) / 40 % 10), pop_text, F_BOLD, pop_text[0] == '-' ? C_RED : C_YELLOW);
    }
    game_frame();
}

static void whack(int i, int64_t now)
{
    h[i].hit_at = now;
    if (!h[i].kind || h[i].hit) { combo = 0; sfx_tone(160, 30); return; }
    h[i].hit = true;
    h[i].until = now + 400;
    pop_hole = i;
    pop_text_until = now + 700;
    if (h[i].kind == M_BOMB)
    {
        score = score > 5 ? score - 5 : 0;
        combo = 0;
        shake_until = now + 400;
        snprintf(pop_text, sizeof(pop_text), "-5 BOOM");
        sfx_play(SFX_LOSE);
        return;
    }
    combo++;
    if (combo > best_combo) best_combo = combo;
    int pts = (h[i].kind == M_GOLD ? 3 : 1) + (combo >= 5 ? 2 : combo >= 3 ? 1 : 0);
    score += pts;
    snprintf(pop_text, sizeof(pop_text), "+%d", pts);
    if (h[i].kind == M_GOLD) SFX_POINT(); else SFX_HIT();
}

void game_whack(void)
{
    while (1)
    {
        for (int i = 0; i < HOLES; i++) h[i] = (hole_t){0};
        score = combo = best_combo = 0;
        start = millis();
        int64_t next_pop = start + 600;
        while (millis() - start < ROUND_MS)
        {
            int64_t now = millis();
            float speed = 1.0f + (now - start) / (float)ROUND_MS * 1.4f;   // gets faster
            // moles go down by themselves
            for (int i = 0; i < HOLES; i++)
                if (h[i].kind && now > h[i].until)
                {
                    if (!h[i].hit && h[i].kind != M_BOMB) combo = 0;   // missed one
                    h[i].kind = M_NONE;
                    h[i].hit = false;
                }
            if (now >= next_pop)
            {
                int i = rnd(HOLES);
                if (!h[i].kind)
                {
                    int r = rnd(100);
                    h[i].kind = r < 10 ? M_GOLD : r < 22 ? M_BOMB : M_MOLE;
                    h[i].hit = false;
                    h[i].up_at = now;
                    h[i].until = now + (int)((h[i].kind == M_GOLD ? 650 : 1100) / speed) + 250;
                }
                next_pop = now + (int)((350 + rnd(500)) / speed);
            }
            input_event_t ev = game_input();
            if (ev == EV_LEFT && cur % 3) { cur--; SFX_MOVE(); }
            if (ev == EV_RIGHT && cur % 3 < 2) { cur++; SFX_MOVE(); }
            if (ev == EV_UP && cur >= 3) { cur -= 3; SFX_MOVE(); }
            if (ev == EV_DOWN && cur < 6) { cur += 3; SFX_MOVE(); }
            if (ev == EV_SELECT || ev == EV_STOP) whack(cur, now);
            int tx, ty;
            if (touch_tap(&tx, &ty) && ty > 30)
            {
                int best = 0, bd = 1 << 30;
                for (int i = 0; i < HOLES; i++)
                {
                    int cx, cy;
                    hole_pos(i, &cx, &cy);
                    int d = (cx - tx) * (cx - tx) + (cy - ty) * (cy - ty);
                    if (d < bd) { bd = d; best = i; }
                }
                cur = best;
                whack(cur, now);
            }
            if (ev == EV_SELECT_LONG)
            {
                int64_t p0 = millis();
                pause_result_t r = game_pause_menu("WHACK-A-MOLE");
                if (r == PAUSE_QUIT) return;
                if (r == PAUSE_RESTART) break;
                int64_t paused = millis() - p0;
                start += paused;
                next_pop += paused;
                for (int i = 0; i < HOLES; i++) h[i].until += paused;
            }
            draw(now);
            vTaskDelay(pdMS_TO_TICKS(8));
        }
        if (millis() - start < ROUND_MS) continue;   // restarted from the menu
        int best = score_load("whack", 0);
        bool nb = score > best;
        if (nb) score_save("whack", score);
        sfx_play(nb ? SFX_WIN : SFX_LEVEL);
        char l1[32], l2[40];
        snprintf(l1, sizeof(l1), "Score: %d", score);
        if (nb) snprintf(l2, sizeof(l2), "New best! Longest combo %d", best_combo);
        else snprintf(l2, sizeof(l2), "Best: %d   combo %d", best, best_combo);
        if (!game_over_panel("TIME'S UP!", l1, l2, nb)) return;
    }
}
