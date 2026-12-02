// Party games for 1 or 2 players on one device:
//   Air Hockey  - stick moves your mallet, player 2 drags on the touch screen (or play the CPU)
//   Tug of War  - press your button faster than the other one (player 1 = GPIO3, player 2 = A)
//   Quick Draw  - wait for DRAW!, then press first. Too early = you lose the round. 1 player = reaction test
#include "games.h"
#include "touch.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define P1_COL HEX(0xFF4A4A)
#define P2_COL HEX(0x4AA8FF)

// player 1 = GPIO3 (or the joystick click), player 2 = A (or B)
static bool p1_down(void) { return input_btn(BTN_GPIO3) || input_btn(BTN_CLICK); }
static bool p2_down(void) { return input_btn(BTN_A) || input_btn(BTN_B); }

static void big_text(int cy, const char *t, uint16_t c, int scale)
{
    int w = gfx_text_width(t, F_BOLD) * scale;
    gfx_text_big(SCREEN_W / 2 - w / 2 + 2, cy + 2, t, F_BOLD, HEX(0x000000), scale);
    gfx_text_big(SCREEN_W / 2 - w / 2, cy, t, F_BOLD, c, scale);
}

static bool wait_release(void)
{
    for (int i = 0; i < 100 && (p1_down() || p2_down()); i++) { game_input(); vTaskDelay(pdMS_TO_TICKS(10)); }
    return true;
}

// ================================================================ AIR HOCKEY

#define TX0 8
#define TX1 312
#define TY0 26
#define TY1 234
#define GOAL0 98
#define GOAL1 162
#define MALLET_R 13
#define PUCK_R 8

typedef struct { float x, y, vx, vy; } body_t;

static void hockey_draw(const body_t *m1, const body_t *m2, const body_t *pk, int s1, int s2, const char *msg)
{
    gfx_clear(HEX(0x0A1424));
    // the table: ice blue with lines and goal mouths
    gfx_round_rect(TX0 - 4, TY0 - 4, TX1 - TX0 + 8, TY1 - TY0 + 8, 14, HEX(0x2A3A52));
    gfx_round_rect(TX0, TY0, TX1 - TX0, TY1 - TY0, 10, HEX(0xDDEFFF));
    gfx_rect(SCREEN_W / 2 - 1, TY0, 2, TY1 - TY0, HEX(0xFF8A8A));
    gfx_circle(SCREEN_W / 2, (TY0 + TY1) / 2, 30, HEX(0xFF8A8A));
    gfx_circle(SCREEN_W / 2, (TY0 + TY1) / 2, 28, HEX(0xDDEFFF));
    gfx_circle(TX0, (TY0 + TY1) / 2, 44, HEX(0xA8C8F0));
    gfx_circle(TX0, (TY0 + TY1) / 2, 42, HEX(0xDDEFFF));
    gfx_circle(TX1, (TY0 + TY1) / 2, 44, HEX(0xA8C8F0));
    gfx_circle(TX1, (TY0 + TY1) / 2, 42, HEX(0xDDEFFF));
    gfx_rect(0, GOAL0, TX0 + 2, GOAL1 - GOAL0, P1_COL);
    gfx_rect(TX1 - 2, GOAL0, SCREEN_W - TX1 + 2, GOAL1 - GOAL0, P2_COL);
    // puck + mallets
    gfx_circle((int)pk->x + 2, (int)pk->y + 2, PUCK_R, HEX(0x8A9AB0));
    gfx_circle((int)pk->x, (int)pk->y, PUCK_R, HEX(0x15151C));
    gfx_circle((int)pk->x, (int)pk->y, PUCK_R - 3, HEX(0x2A2A34));
    gfx_circle((int)m1->x, (int)m1->y, MALLET_R, P1_COL);
    gfx_circle((int)m1->x, (int)m1->y, MALLET_R - 4, HEX(0xFF9090));
    gfx_circle((int)m1->x, (int)m1->y, 4, P1_COL);
    gfx_circle((int)m2->x, (int)m2->y, MALLET_R, P2_COL);
    gfx_circle((int)m2->x, (int)m2->y, MALLET_R - 4, HEX(0x9AD0FF));
    gfx_circle((int)m2->x, (int)m2->y, 4, P2_COL);
    // score
    char t[16];
    snprintf(t, sizeof(t), "%d", s1);
    gfx_text_big(SCREEN_W / 2 - 40 - gfx_text_width(t, F_BOLD), 0, t, F_BOLD, P1_COL, 2);
    snprintf(t, sizeof(t), "%d", s2);
    gfx_text_big(SCREEN_W / 2 + 40, 0, t, F_BOLD, P2_COL, 2);
    gfx_text_center(SCREEN_W / 2, 5, "first to 7", F_SMALL, C_DIM);
    if (msg) { gfx_round_rect(SCREEN_W / 2 - 80, 104, 160, 34, 12, HEX(0x0A1424)); gfx_text_center(SCREEN_W / 2, 111, msg, F_BOLD, C_YELLOW); }
    game_frame();
}

static void bounce_off(body_t *pk, const body_t *m)
{
    float dx = pk->x - m->x, dy = pk->y - m->y, d = sqrtf(dx * dx + dy * dy);
    if (d >= MALLET_R + PUCK_R || d < 0.01f) return;
    float nx = dx / d, ny = dy / d;
    pk->x = m->x + nx * (MALLET_R + PUCK_R + 0.5f);
    pk->y = m->y + ny * (MALLET_R + PUCK_R + 0.5f);
    float rv = (pk->vx - m->vx) * nx + (pk->vy - m->vy) * ny;
    if (rv < 0)
    {
        pk->vx -= 1.9f * rv * nx;
        pk->vy -= 1.9f * rv * ny;
    }
    float sp = sqrtf(pk->vx * pk->vx + pk->vy * pk->vy);
    if (sp > 11) { pk->vx *= 11 / sp; pk->vy *= 11 / sp; }
    sfx_tone(900, 12);
}

static void clamp_mallet(body_t *m, bool left)
{
    float x0 = left ? TX0 + MALLET_R : SCREEN_W / 2 + MALLET_R, x1 = left ? SCREEN_W / 2 - MALLET_R : TX1 - MALLET_R;
    if (m->x < x0) m->x = x0;
    if (m->x > x1) m->x = x1;
    if (m->y < TY0 + MALLET_R) m->y = TY0 + MALLET_R;
    if (m->y > TY1 - MALLET_R) m->y = TY1 - MALLET_R;
}

void game_hockey(void)
{
    int opp = choose_opponent("AIR HOCKEY", P2_COL, score_load("hk_opp", 1), true);
    if (opp < 0) return;
    if (opp == OPP_2P && !touch_enabled())
    {
        ui_message("Player 2 plays with touch", "Switch on touch first (Paint > Tools).", C_ORANGE);
        vTaskDelay(pdMS_TO_TICKS(2500));
        return;
    }
    score_save("hk_opp", opp);
    float cpu_speed = opp == OPP_EASY ? 2.2f : opp == OPP_MEDIUM ? 3.4f : 4.8f;
restart:;
    body_t m1 = {60, 130, 0, 0}, m2 = {260, 130, 0, 0}, pk = {SCREEN_W / 2, 130, 0, 0};
    int s1 = 0, s2 = 0;
    int64_t serve_at = millis() + 1200, last = millis();
    int serve_dir = rnd(2) ? 1 : -1;
    const char *msg = "Ready?";
    while (1)
    {
        input_event_t ev = game_input();
        if (ev == EV_SELECT_LONG && input_btn(BTN_START))
        {
            pause_result_t r = game_pause_menu("AIR HOCKEY");
            if (r == PAUSE_QUIT) return;
            if (r == PAUSE_RESTART) goto restart;
            last = millis();
        }
        int64_t now = millis();
        float dt = (now - last) / 16.0f;
        if (dt > 3) dt = 3;
        last = now;
        // player 1: the stick pushes the mallet
        float ox = m1.x, oy = m1.y;
        m1.x += input_joy_x() * 0.07f * dt;
        m1.y += input_stick_y() * 0.07f * dt;
        clamp_mallet(&m1, true);
        m1.vx = (m1.x - ox) / dt; m1.vy = (m1.y - oy) / dt;
        // player 2: touch, or the CPU
        ox = m2.x; oy = m2.y;
        if (opp == OPP_2P)
        {
            int tx, ty;
            if (touch_read(&tx, &ty) && tx > SCREEN_W / 2)
            {
                float dx = tx - m2.x, dy = ty - m2.y, d = sqrtf(dx * dx + dy * dy), mx = 7 * dt;
                if (d > mx) { dx *= mx / d; dy *= mx / d; }
                m2.x += dx; m2.y += dy;
            }
        }
        else
        {
            // go for the puck when it is on my side, else guard the goal
            float gx, gy;
            if (pk.x > SCREEN_W / 2 - 10) { gx = pk.x + 6; gy = pk.y; if (pk.vx > 1 && opp == OPP_HARD) gx = pk.x + 16; }
            else { gx = TX1 - 50; gy = 130 + (pk.y - 130) * 0.5f; }
            if (opp == OPP_EASY && pk.x > SCREEN_W / 2) gy += sinf(now * 0.003f) * 14;   // easy CPU wobbles
            float dx = gx - m2.x, dy = gy - m2.y, d = sqrtf(dx * dx + dy * dy), mx = cpu_speed * dt;
            if (d > mx) { dx *= mx / d; dy *= mx / d; }
            m2.x += dx; m2.y += dy;
        }
        clamp_mallet(&m2, false);
        m2.vx = (m2.x - ox) / dt; m2.vy = (m2.y - oy) / dt;

        if (now < serve_at) { hockey_draw(&m1, &m2, &pk, s1, s2, msg); vTaskDelay(pdMS_TO_TICKS(5)); continue; }
        if (msg) { msg = NULL; pk.vx = serve_dir * 2.0f; pk.vy = (rnd(100) - 50) / 40.0f; }

        // the puck: a few small steps so it never jumps through a mallet
        for (int k = 0; k < 3; k++)
        {
            pk.x += pk.vx * dt / 3; pk.y += pk.vy * dt / 3;
            if (pk.y < TY0 + PUCK_R) { pk.y = TY0 + PUCK_R; pk.vy = -pk.vy; sfx_tone(500, 8); }
            if (pk.y > TY1 - PUCK_R) { pk.y = TY1 - PUCK_R; pk.vy = -pk.vy; sfx_tone(500, 8); }
            bool in_goal = pk.y > GOAL0 + 2 && pk.y < GOAL1 - 2;
            if (pk.x < TX0 + PUCK_R && !in_goal) { pk.x = TX0 + PUCK_R; pk.vx = -pk.vx; sfx_tone(500, 8); }
            if (pk.x > TX1 - PUCK_R && !in_goal) { pk.x = TX1 - PUCK_R; pk.vx = -pk.vx; sfx_tone(500, 8); }
            bounce_off(&pk, &m1);
            bounce_off(&pk, &m2);
        }
        pk.vx *= powf(0.996f, dt); pk.vy *= powf(0.996f, dt);
        int who = pk.x < 0 ? 2 : pk.x > SCREEN_W ? 1 : 0;
        if (who)
        {
            if (who == 1) s1++; else s2++;
            sfx_play((const int[]){660, 70, 880, 70, 1320, 140, 0});
            msg = who == 1 ? (opp == OPP_2P ? "RED scores!" : "GOAL!") : (opp == OPP_2P ? "BLUE scores!" : "CPU scores");
            pk = (body_t){SCREEN_W / 2, 130, 0, 0};
            serve_dir = who == 1 ? 1 : -1;
            serve_at = now + 1400;
            if (s1 >= 7 || s2 >= 7)
            {
                hockey_draw(&m1, &m2, &pk, s1, s2, NULL);
                bool win = s1 > s2;
                if (win && opp != OPP_2P) score_save("hockey", score_load("hockey", 0) + 1);
                sfx_play(win || opp == OPP_2P ? SFX_WIN : SFX_LOSE);
                char l1[32];
                snprintf(l1, sizeof(l1), "%d - %d", s1, s2);
                const char *t = opp == OPP_2P ? (win ? "RED WINS!" : "BLUE WINS!") : (win ? "YOU WIN!" : "CPU WINS");
                if (!game_over_panel(t, l1, NULL, win && opp != OPP_2P)) return;
                goto restart;
            }
        }
        hockey_draw(&m1, &m2, &pk, s1, s2, msg);
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

// ================================================================ TUG OF WAR

static void kid(int x, int y, uint16_t c, int lean, bool flip)
{
    // a little stick kid pulling a rope: head, body leaning back, arms forward, legs
    int d = flip ? -1 : 1;
    gfx_circle(x - d * lean, y - 34, 8, c);
    gfx_circle(x - d * lean + d * 3, y - 36, 2, C_WHITE);
    for (int k = 0; k < 4; k++) gfx_rect(x - d * lean * (4 - k) / 4 - 2, y - 26 + k * 6, 5, 6, c);
    gfx_triangle(x - 2, y, x + 2, y, x + d * 10, y + 16, c);
    gfx_triangle(x - 2, y, x + 2, y, x - d * 6, y + 16, c);
    gfx_rect(x + (flip ? -14 : 0), y - 18, 14, 3, c);
}

void game_tug(void)
{
    int opp = choose_opponent("TUG OF WAR", HEX(0xE0A050), score_load("tug_opp", OPP_2P), true);
    if (opp < 0) return;
    score_save("tug_opp", opp);
    int wins1 = 0, wins2 = 0;
    while (wins1 < 2 && wins2 < 2)
    {
        float rope = 0;   // -100: player 1 (left) wins, +100: player 2 (right) wins
        int taps1 = 0, taps2 = 0;
        bool b1 = false, b2 = false;
        int64_t go_at = millis() + 3000, next_cpu = 0;
        float cpu_rate = opp == OPP_EASY ? 4.5f : opp == OPP_MEDIUM ? 6.5f : 8.5f;   // presses per second
        int last_count = -1;
        while (1)
        {
            input_event_t ev = game_input();
            if (ev == EV_SELECT_LONG && input_btn(BTN_START))
            {
                if (game_pause_menu("TUG OF WAR") == PAUSE_QUIT) return;
                go_at = millis() + 3000;
            }
            int64_t now = millis();
            bool go = now >= go_at;
            bool d1 = p1_down(), d2 = opp == OPP_2P && p2_down();
            if (go && d1 && !b1) { rope -= 3.2f; taps1++; sfx_tone(520, 10); }
            if (go && d2 && !b2) { rope += 3.2f; taps2++; sfx_tone(700, 10); }
            b1 = d1; b2 = d2;
            if (go && opp != OPP_2P && now >= next_cpu)
            {
                rope += 3.2f;
                taps2++;
                next_cpu = now + (int64_t)(1000 / cpu_rate) + rnd(60) - 30;
            }
            // draw: grass, a mud puddle in the middle, the rope and two kids
            gfx_clear(HEX(0x8ACBFF));
            gfx_rect(0, 150, SCREEN_W, 90, HEX(0x5FAE5A));
            gfx_round_rect(SCREEN_W / 2 - 34, 162, 68, 18, 9, HEX(0x6B4A2A));
            int off = (int)(rope * 1.1f);
            int k1 = 90 + off, k2 = 230 + off;
            gfx_rect(k1, 147, k2 - k1, 3, HEX(0xC8A060));
            gfx_triangle(SCREEN_W / 2 + off - 5, 138, SCREEN_W / 2 + off + 5, 138, SCREEN_W / 2 + off, 150, HEX(0xFF2A2A));
            int lean = go ? 6 + (int)(4 * fabsf(sinf(now * 0.02f))) : 4;
            kid(k1 - 10, 166, P1_COL, lean, false);
            kid(k2 + 10, 166, P2_COL, lean, true);
            char t[32];
            snprintf(t, sizeof(t), "%d", wins1);
            gfx_text_big(14, 6, t, F_BOLD, P1_COL, 2);
            snprintf(t, sizeof(t), "%d", wins2);
            gfx_text_big(SCREEN_W - 30, 6, t, F_BOLD, P2_COL, 2);
            gfx_text(14, 40, "GPIO3", F_BOLD_S, P1_COL, 0);
            gfx_text(SCREEN_W - 14 - gfx_text_width(opp == OPP_2P ? "A" : "CPU", F_BOLD_S), 40, opp == OPP_2P ? "A" : "CPU", F_BOLD_S, P2_COL, 0);
            snprintf(t, sizeof(t), "%d taps", taps1);
            gfx_text(14, 206, t, F_SMALL, HEX(0x0A2A10), 0);
            snprintf(t, sizeof(t), "%d taps", taps2);
            gfx_text(SCREEN_W - 14 - gfx_text_width(t, F_SMALL), 206, t, F_SMALL, HEX(0x0A2A10), 0);
            if (!go)
            {
                int c = (int)((go_at - now) / 1000) + 1;
                if (c != last_count) { last_count = c; sfx_tone(660, 100); }
                snprintf(t, sizeof(t), "%d", c);
                big_text(60, t, C_YELLOW, 3);
            }
            else if (now - go_at < 700)
            {
                if (last_count != 0) { last_count = 0; sfx_tone(1320, 250); }
                big_text(64, "PULL!", C_YELLOW, 2);
            }
            game_frame();
            if (rope <= -100 || rope >= 100)
            {
                bool p1 = rope <= -100;
                if (p1) wins1++; else wins2++;
                sfx_play(SFX_WIN);
                big_text(70, p1 ? "RED pulls!" : (opp == OPP_2P ? "BLUE pulls!" : "CPU pulls!"), p1 ? P1_COL : P2_COL, 2);
                game_frame();
                vTaskDelay(pdMS_TO_TICKS(1800));
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(4));
        }
    }
    char l1[32];
    snprintf(l1, sizeof(l1), "%d - %d", wins1, wins2);
    if (game_over_panel(wins1 > wins2 ? "RED WINS!" : (opp == OPP_2P ? "BLUE WINS!" : "CPU WINS"), l1, NULL, false)) game_tug();
}

// ================================================================ QUICK DRAW

static void duel_scene(int64_t now, bool draw_sign, int shot)
{
    // sunset desert, two figures facing each other
    for (int i = 0; i < 8; i++) gfx_rect(0, i * 20, SCREEN_W, 21, HEX(i < 3 ? 0xF08A4A : i < 6 ? 0xF0B060 : 0xF8D080));
    gfx_circle(SCREEN_W / 2, 150, 34, HEX(0xFFE6A0));
    gfx_rect(0, 160, SCREEN_W, 80, HEX(0xC8925A));
    for (int i = 0; i < 6; i++) gfx_rect((i * 61 + 20) % SCREEN_W, 180 + (i * 17) % 50, 14, 2, HEX(0xA8743A));
    // cactus
    gfx_rect(36, 120, 10, 44, HEX(0x3A8A3A)); gfx_rect(24, 132, 12, 6, HEX(0x3A8A3A)); gfx_rect(24, 124, 6, 12, HEX(0x3A8A3A));
    for (int p = 0; p < 2; p++)
    {
        int x = p ? 236 : 84, d = p ? -1 : 1;
        uint16_t c = shot == 2 - p ? HEX(0x6A5A50) : HEX(0x2A1A14);
        bool fell = shot == 2 - p;
        if (fell) { gfx_rect(x - 20, 172, 40, 8, c); gfx_circle(x + d * 24, 174, 6, c); continue; }
        gfx_circle(x, 112, 9, c);
        gfx_rect(x - 14, 102, 28, 4, c);   // hat brim
        gfx_rect(x - 7, 92, 14, 11, c);
        gfx_round_rect(x - 8, 121, 16, 30, 4, c);
        gfx_rect(x - 7, 151, 5, 25, c); gfx_rect(x + 2, 151, 5, 25, c);
        if (shot == p + 1) gfx_rect(x + d * 8, 128, d * 18, 4, c);   // the winner's arm points
        else gfx_rect(x + (d > 0 ? 6 : -10), 126, 4, 18, c);
        gfx_rect(x - 10, 141, 20, 3, p ? P2_COL : P1_COL);   // a colored belt
    }
    if (draw_sign && (now / 120) % 2 == 0) big_text(40, "DRAW!", HEX(0xFFFFFF), 3);
}

void game_quickdraw(void)
{
    static const char *const modes[2] = {"2 players", "1 player: reaction test"};
    int mode = choose_level("QUICK DRAW", HEX(0xE0B070), modes, 2, score_load("qd_mode", 0));
    if (mode < 0) return;
    score_save("qd_mode", mode);
    if (mode == 1)
    {
        // reaction test: 5 tries, the average counts
        int total = 0, tries = 0;
        while (tries < 5)
        {
            wait_release();
            int64_t go = millis() + 1500 + rnd(3500), now;
            bool early = false;
            while ((now = millis()) < go)
            {
                game_input();
                duel_scene(now, false, 0);
                big_text(36, "Wait...", C_WHITE, 2);
                char t[32];
                snprintf(t, sizeof(t), "Try %d of 5", tries + 1);
                gfx_text_center(SCREEN_W / 2, 206, t, F_BOLD_S, HEX(0x2A1A14));
                game_frame();
                if (p1_down() || p2_down()) { early = true; break; }
                vTaskDelay(pdMS_TO_TICKS(5));
            }
            if (early)
            {
                sfx_play(SFX_LOSE);
                big_text(90, "Too early!", C_RED, 2);
                game_frame();
                vTaskDelay(pdMS_TO_TICKS(1300));
                continue;
            }
            sfx_tone(1500, 60);
            int64_t t0 = millis();
            while (!(p1_down() || p2_down()) && millis() - t0 < 3000)
            {
                game_input();
                duel_scene(millis(), true, 0);
                game_frame();
            }
            int ms = (int)(millis() - t0);
            total += ms;
            tries++;
            duel_scene(millis(), false, 1);
            char t[32];
            snprintf(t, sizeof(t), "%d ms", ms);
            big_text(40, t, ms < 250 ? C_GREEN : ms < 400 ? C_YELLOW : C_ORANGE, 2);
            gfx_text_center(SCREEN_W / 2, 206, ms < 220 ? "Lightning fast!" : ms < 300 ? "Very quick!" : ms < 450 ? "Not bad" : "Wake up! :)", F_BOLD_S, HEX(0x2A1A14));
            game_frame();
            sfx_tone(ms < 300 ? 1320 : 880, 80);
            vTaskDelay(pdMS_TO_TICKS(1300));
        }
        int avg = total / 5, best = score_load("quickms", -1);
        bool nb = best < 0 || avg < best;
        if (nb) score_save("quickms", avg);
        char l1[32], l2[32];
        snprintf(l1, sizeof(l1), "Average: %d ms", avg);
        snprintf(l2, sizeof(l2), nb ? "Your fastest ever!" : "Fastest: %d ms", best);
        if (game_over_panel("RESULT", l1, l2, nb)) game_quickdraw();
        return;
    }
    // 2 players, best of 5
    int w1 = 0, w2 = 0;
    while (w1 < 3 && w2 < 3)
    {
        wait_release();
        int64_t go = millis() + 2000 + rnd(4000), now;
        int loser = 0, winner = 0;
        while ((now = millis()) < go)
        {
            game_input();
            duel_scene(now, false, 0);
            big_text(36, (now / 700) % 2 ? "Ready..." : "Steady...", C_WHITE, 2);
            char t[16];
            snprintf(t, sizeof(t), "%d - %d", w1, w2);
            gfx_text_center(SCREEN_W / 2, 206, t, F_BOLD, HEX(0x2A1A14));
            game_frame();
            if (p1_down()) { loser = 1; break; }
            if (p2_down()) { loser = 2; break; }
            vTaskDelay(pdMS_TO_TICKS(5));
        }
        const char *msg;
        if (loser) { winner = 3 - loser; msg = loser == 1 ? "RED was too early!" : "BLUE was too early!"; sfx_play(SFX_LOSE); }
        else
        {
            sfx_tone(1500, 60);
            int64_t t0 = millis();
            while (!winner)
            {
                game_input();
                if (p1_down()) winner = 1;
                else if (p2_down()) winner = 2;
                duel_scene(millis(), true, 0);
                game_frame();
                if (millis() - t0 > 5000) break;
            }
            msg = winner == 1 ? "RED is faster!" : winner == 2 ? "BLUE is faster!" : "Nobody pressed...";
            sfx_tone(180, 160);
        }
        if (winner == 1) w1++;
        if (winner == 2) w2++;
        duel_scene(millis(), false, winner);
        big_text(40, msg, winner == 1 ? P1_COL : winner == 2 ? P2_COL : C_WHITE, 1);
        char t[16];
        snprintf(t, sizeof(t), "%d - %d", w1, w2);
        gfx_text_center(SCREEN_W / 2, 206, t, F_BOLD, HEX(0x2A1A14));
        game_frame();
        vTaskDelay(pdMS_TO_TICKS(1800));
    }
    char l1[16];
    snprintf(l1, sizeof(l1), "%d - %d", w1, w2);
    if (game_over_panel(w1 > w2 ? "RED WINS!" : "BLUE WINS!", l1, NULL, false)) game_quickdraw();
}
