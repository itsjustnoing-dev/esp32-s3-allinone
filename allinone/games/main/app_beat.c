// Beat Stars: a rhythm game. Arrows come down, push the stick (or tap the lane) when they reach the ring.
// The music is made by the chip itself: every song is a number (seed) from which the drums, bass, chords and the melody
// are worked out. The arrows ARE the melody: high notes go right, low notes left.
#include "games.h"
#include "theme.h"
#include "touch.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define STEPS (32 * 16)                       // 32 bars of 16 steps
#define HIT_Y 196
static const struct { const char *name; int bpm, seed; int8_t chord[4]; uint32_t c1, c2; } SONG[] = {
    {"Neon Rain", 104, 11, {0, -4, 3, -2}, 0x2A1A5E, 0xC23AA0},
    {"Sunny Robot", 118, 42, {0, 5, -3, 7}, 0x124A6A, 0xF0A030},
    {"Moon Run", 132, 77, {0, 3, -2, 5}, 0x101A4A, 0x3AB0E0},
    {"Pixel Party", 146, 123, {0, 7, 5, -2}, 0x4A1040, 0xF05070},
};
#define SONG_N 4
static int8_t lead[STEPS];                    // the melody: half steps above the root, -100 = no note
static int8_t lane[STEPS];                    // the arrow (0 left, 1 down, 2 up, 3 right), -1 = none
static uint8_t done[STEPS];                   // 0 = still to come, 1 = hit, 2 = missed
static int song;
static volatile uint32_t b_pos;               // how many samples were made
static volatile bool b_run;
static volatile int b_mute;                   // a missed note makes the melody quiet for a moment
static uint32_t rs;
static int rr(int n) { rs = rs * 1664525 + 1013904223; return (rs >> 12) % n; }

static void make_song(int which, int level)
{
    static const int8_t MINOR[5] = {0, 3, 5, 7, 10};
    song = which;
    rs = SONG[which].seed;
    int8_t riff[2][32];                       // two short tunes that come back: that makes it a song
    const int dens[3] = {26, 42, 60};
    for (int r = 0; r < 2; r++)
    {
        int n = rr(5);
        for (int i = 0; i < 32; i++)
        {
            bool strong = i % 4 == 0, mid = i % 2 == 0;
            int p = strong ? 92 : mid ? 55 : 14;
            riff[r][i] = -100;
            if (rr(100) < p)
            {
                n += rr(5) - 2;
                n = n < 0 ? 1 : n > 9 ? 8 : n;
                riff[r][i] = MINOR[n % 5] + 12 * (n / 5);
            }
        }
    }
    int last = 1, gap = 0;
    for (int i = 0; i < STEPS; i++)
    {
        int bar = i / 16;
        lead[i] = -100; lane[i] = -1; done[i] = 0;
        if (bar < 2 || bar >= 30) continue;                                  // a calm start and end
        int8_t v = riff[bar / 4 % 2][i % 32];
        if (bar / 8 == 2 && i % 32 > 23) v = riff[0][i % 8];                 // a small change halfway
        lead[i] = v;
        gap++;
        if (v == -100) continue;
        bool strong = i % 4 == 0;
        int need = level == 0 ? 4 : level == 1 ? 2 : 1;                      // steps between two arrows
        if (gap < need || (!strong && rr(100) > dens[level] + (i % 2 == 0 ? 20 : 0))) continue;
        int l = v < 4 ? 0 : v < 8 ? 1 : v < 13 ? 2 : 3;
        if (l == last && rr(3)) l = (l + 1 + rr(3)) % 4;
        lane[i] = last = l;
        gap = 0;
    }
}

static float step_samples(void) { return SFX_RATE * 60.0f / SONG[song].bpm / 4; }

static void beat_render(int16_t *buf, int frames)
{
    static float kp, bp, lp1, lp2, cp[3], env_l, env_b, env_k, env_s, env_h, f_l = 440, f_b = 55, flt;
    static int last_step = -1;
    static uint32_t ns = 1;
    const float dt = 1.0f / SFX_RATE;
    float spb = step_samples();
    if (!b_run) { memset(buf, 0, frames * 4); last_step = -1; env_l = env_b = env_k = env_s = env_h = 0; return; }
    for (int i = 0; i < frames; i++)
    {
        uint32_t pos = b_pos++;
        int st = (int)(pos / spb);
        int bar = st / 16, root = SONG[song].chord[bar % 4];
        if (st != last_step && st < STEPS)
        {
            last_step = st;
            int s = st % 16;
            if (s % 4 == 0 && bar < 31) { env_k = 1; kp = 0; }
            if ((s == 4 || s == 12) && bar >= 2) env_s = 1;
            if (s % 2 == 0 && bar >= 1) env_h = s % 4 == 2 ? 0.9f : 0.45f;
            if (s % 4 != 1) { env_b = 1; f_b = 55 * powf(2, (root + (s % 8 == 6 ? 12 : 0)) / 12.0f); }
            if (lead[st] != -100) { env_l = 1; f_l = 440 * powf(2, (lead[st]) / 12.0f); }
        }
        ns = ns * 1664525 + 1013904223;
        float noise = (int32_t)ns / 2147483648.0f;
        kp += (42 + 130 * env_k * env_k) * dt; kp -= (int)kp;
        float kick = sinf(kp * 6.2832f) * env_k;
        bp += f_b * dt; bp -= (int)bp;
        flt += ((bp * 2 - 1) - flt) * (0.06f + 0.10f * env_b);
        float pad = 0;
        static const int8_t CH[3] = {0, 7, 12};
        static float pf[3];
        static int pf_bar = -1;
        if (pf_bar != bar) { pf_bar = bar; for (int k = 0; k < 3; k++) pf[k] = 220 * powf(2, (root + CH[k]) / 12.0f); }
        for (int k = 0; k < 3; k++) { cp[k] += pf[k] * dt; cp[k] -= (int)cp[k]; pad += fabsf(cp[k] - 0.5f) * 4 - 1; }
        lp1 += f_l * dt; lp1 -= (int)lp1; lp2 += f_l * 2.003f * dt; lp2 -= (int)lp2;
        float ld = ((lp1 < 0.5f ? 1 : -1) * 0.6f + (lp2 < 0.25f ? 1 : -1) * 0.4f) * env_l;
        if (b_mute > 0) { b_mute--; ld *= 0.12f; }
        float duck = 1 - env_k * 0.5f;                                  // everything makes room for the kick
        float m = kick * 0.75f + noise * env_s * 0.28f + noise * env_h * 0.10f + flt * env_b * 0.42f * duck + pad * 0.045f * duck + ld * 0.20f;
        env_k *= 0.99965f; env_s *= 0.9991f; env_h *= 0.9972f; env_b *= 0.99985f; env_l *= 0.99978f;
        m = m > 1 ? 1 : m < -1 ? -1 : m;
        float side = pad * 0.02f;
        buf[i * 2] = (int16_t)((m * 0.95f + side) * 25000);
        buf[i * 2 + 1] = (int16_t)((m * 0.95f - side) * 25000);
    }
}

static void arrow(int cx, int cy, int dir, int r, uint16_t col, uint16_t in)
{
    gfx_circle(cx, cy, r, col);
    int a = r * 5 / 9;
    if (dir == 0) gfx_triangle(cx + a / 2, cy - a, cx + a / 2, cy + a, cx - a, cy, in);
    else if (dir == 3) gfx_triangle(cx - a / 2, cy - a, cx - a / 2, cy + a, cx + a, cy, in);
    else if (dir == 1) gfx_triangle(cx - a, cy - a / 2, cx + a, cy - a / 2, cx, cy + a, in);
    else gfx_triangle(cx - a, cy + a / 2, cx + a, cy + a / 2, cx, cy - a, in);
}

void game_beat(void)
{
    static const char *const LV[3] = {"Easy", "Medium", "Hard"};
    const char *names[SONG_N];
    for (int i = 0; i < SONG_N; i++) names[i] = SONG[i].name;
    int pick = choose_level("BEAT STARS", C_PINK, names, SONG_N, score_load("beat_song", 0));
    if (pick < 0) return;
    score_save("beat_song", pick);
    int level = choose_level(SONG[pick].name, C_PINK, LV, 3, score_load("beat_lv", 0));
    if (level < 0) return;
    score_save("beat_lv", level);
    static const uint32_t COL[4] = {0xFF5C8A, 0x4DA3FF, 0x4ADE80, 0xFFC93C};
    char key[12];
    snprintf(key, sizeof(key), "beat%d%d", pick, level);
again:
    make_song(pick, level);
    int total = 0;
    for (int i = 0; i < STEPS; i++) total += lane[i] >= 0;
    b_pos = 0; b_mute = 0; b_run = false;
    sfx_set_render(beat_render);
    float lead_in = -1.6f;                             // seconds before the music starts: "get ready"
    int score = 0, combo = 0, top_combo = 0, perfect = 0, good = 0, missed = 0, next = 0;
    const char *word = "";
    uint16_t word_c = C_WHITE;
    float word_t = 0, flash[4] = {0}, clock = lead_in, ring[4] = {0};
    static EXT_RAM_BSS_ATTR struct { float x, y, vx, vy, t; uint16_t c; } sp[50];
    memset(sp, 0, sizeof(sp));
    input_event_t dir_before = EV_NONE;
    bool touched = false;
    int64_t last = millis();
    const float step_s = 60.0f / SONG[pick].bpm / 4, speed = level == 2 ? 150 : level == 1 ? 125 : 100;   // pixels a second
    const int LX = 60, LW = 50;                        // the 4 lanes
    while (1)
    {
        input_event_t ev = game_input();
        if (ev == EV_SELECT_LONG || ev == EV_STOP)
        {
            b_run = false;
            uint32_t keep = b_pos;
            sfx_set_render(NULL);
            pause_result_t r = game_pause_menu("BEAT STARS");
            if (r == PAUSE_QUIT) return;
            if (r == PAUSE_RESTART) goto again;
            uint32_t back = (uint32_t)(SFX_RATE * 1.0f);          // go on one second earlier
            b_pos = keep > back ? keep - back : 0;
            clock = b_pos / (float)SFX_RATE;
            sfx_set_render(beat_render);
            b_run = true;
            last = millis();
            continue;
        }
        int64_t now = millis();
        float dt = (now - last) / 1000.0f;
        last = now;
        if (dt > 0.1f) dt = 0.1f;
        clock += dt;
        if (!b_run && clock >= 0 && clock < 1) { b_pos = 0; b_run = true; }
        if (b_run)
        {
            float heard = b_pos / (float)SFX_RATE - 0.07f;       // (the last 0.07 s is still on its way to the speaker)
            clock += (heard - clock) * fminf(1, dt * 3);          // follow the music softly
        }
        // what was pushed?
        int push = -1;
        input_event_t d = input_dir_now();
        if (d != dir_before && d != EV_NONE) push = d == EV_LEFT ? 0 : d == EV_DOWN ? 1 : d == EV_UP ? 2 : d == EV_RIGHT ? 3 : -1;
        dir_before = d;
        int tx, ty;
        bool t = touch_enabled() && touch_read(&tx, &ty);
        if (t && !touched && tx >= LX && tx < LX + 4 * LW) push = (tx - LX) / LW;
        touched = t;
        if (push >= 0)
        {
            flash[push] = 1;
            int best = -1;
            float bd = 0.16f;
            for (int i = next; i < STEPS && i * step_s < clock + 0.2f; i++)
                if (lane[i] == push && !done[i] && fabsf(i * step_s - clock) < bd) { bd = fabsf(i * step_s - clock); best = i; }
            if (best >= 0)
            {
                done[best] = 1;
                bool p = bd < 0.06f;
                if (p) perfect++; else good++;
                combo++;
                if (combo > top_combo) top_combo = combo;
                score += (p ? 100 : 50) * (combo >= 30 ? 4 : combo >= 15 ? 3 : combo >= 5 ? 2 : 1);
                word = p ? "PERFECT" : "GOOD"; word_c = p ? C_YELLOW : C_GREEN; word_t = 0.6f;
                ring[push] = 1;
                for (int k = 0, n = p ? 10 : 5; k < 50 && n; k++)
                    if (sp[k].t <= 0)
                    {
                        float a = rnd(628) / 100.0f, v = 40 + rnd(90);
                        sp[k].x = LX + push * LW + LW / 2; sp[k].y = HIT_Y; sp[k].vx = cosf(a) * v; sp[k].vy = sinf(a) * v - 40; sp[k].t = 0.5f; sp[k].c = HEX(COL[push]);
                        n--;
                    }
            }
            else if (combo) { combo = 0; word = "OOPS"; word_c = C_DIM; word_t = 0.4f; }
        }
        while (next < STEPS && next * step_s < clock - 0.17f)      // arrows that went by
        {
            if (lane[next] >= 0 && !done[next]) { done[next] = 2; missed++; combo = 0; word = "MISS"; word_c = C_RED; word_t = 0.5f; b_mute = SFX_RATE / 5; }
            next++;
        }

        // ---- draw
        float beat = clock < 0 ? 0 : 1 - fmodf(clock / (step_s * 4), 1);          // 1 right on the beat, then down to 0
        uint16_t c1 = HEX(SONG[pick].c1), c2 = HEX(SONG[pick].c2);
        for (int y = 0; y < SCREEN_H; y += 6) gfx_rect(0, y, SCREEN_W, 6, gfx_mix(HEX(0x05060F), c1, 90 + y * 110 / SCREEN_H + (int)(beat * 40)));
        for (int k = 0; k < 5; k++)                                                // lights on both sides jump with the beat
        {
            int h = 16 + (int)((20 + (k * 37 + (int)(clock * 2) * 23) % 60) * beat);
            gfx_round_rect(4 + k * 10, SCREEN_H - 8 - h, 7, h, 3, gfx_mix(c1, c2, 110 + k * 30));
            gfx_round_rect(SCREEN_W - 11 - k * 10, SCREEN_H - 8 - h, 7, h, 3, gfx_mix(c1, c2, 110 + k * 30));
        }
        gfx_shade(LX - 4, 0, LW * 4 + 8, SCREEN_H, 110);
        for (int l = 0; l < 4; l++)
        {
            int cx = LX + l * LW + LW / 2;
            if (flash[l] > 0) { gfx_tint(LX + l * LW + 2, 0, LW - 4, SCREEN_H, HEX(COL[l]), (int)(flash[l] * 60)); flash[l] -= dt * 5; }
            gfx_rect(cx, 0, 1, SCREEN_H, HEX(0x2A3054));
            gfx_ring(cx, HIT_Y, 20 + (int)(beat * 2), 3, gfx_mix(HEX(COL[l]), HEX(0xFFFFFF), 60));
            if (ring[l] > 0) { gfx_ring(cx, HIT_Y, 20 + (int)((1 - ring[l]) * 18), 2, HEX(COL[l])); ring[l] -= dt * 4; }
        }
        for (int i = STEPS - 1; i >= next; i--)
        {
            if (lane[i] < 0 || done[i]) continue;
            float y = HIT_Y - (i * step_s - clock) * speed;
            if (y < -20 || y > SCREEN_H + 20) continue;
            arrow(LX + lane[i] * LW + LW / 2, (int)y, lane[i], 17, HEX(COL[lane[i]]), HEX(0xFFFFFF));
        }
        for (int k = 0; k < 50; k++)
            if (sp[k].t > 0) { sp[k].t -= dt; sp[k].vy += 220 * dt; sp[k].x += sp[k].vx * dt; sp[k].y += sp[k].vy * dt; gfx_rect((int)sp[k].x, (int)sp[k].y, 3, 3, sp[k].c); }
        char s[48];
        snprintf(s, sizeof(s), "%d", score);
        gfx_text(6, 6, s, F_BOLD, C_WHITE, 0);
        if (combo >= 5)
        {
            snprintf(s, sizeof(s), "x%d", combo >= 30 ? 4 : combo >= 15 ? 3 : 2);
            gfx_text_big(268, 8, s, F_BOLD, C_YELLOW, 2);
            snprintf(s, sizeof(s), "%d", combo);
            gfx_text_center(286, 44, s, F_BOLD, C_WHITE);
            gfx_text_center(286, 60, "in a row", F_SMALL, C_MUTED);
        }
        if (word_t > 0) { gfx_text_center(160, 120, word, F_BOLD, word_c); word_t -= dt; }
        if (clock < 0)
        {
            gfx_popup(60, 60, 200, 60, C_PINK);
            gfx_text_center(160, 70, SONG[pick].name, F_BOLD, C_WHITE);
            gfx_text_center(160, 92, "Hit the arrows in the rings!", F_SMALL, C_MUTED);
        }
        float part = clock / (STEPS * step_s);
        gfx_rect(0, SCREEN_H - 3, SCREEN_W, 3, HEX(0x1A1F38));
        gfx_rect(0, SCREEN_H - 3, (int)(SCREEN_W * (part < 0 ? 0 : part > 1 ? 1 : part)), 3, C_PINK);
        game_frame();
        if (clock > STEPS * step_s + 0.3f)
        {
            b_run = false;
            vTaskDelay(pdMS_TO_TICKS(60));
            sfx_set_render(NULL);
            int best = score_load(key, 0), pct = total ? (perfect * 100 + good * 60) / total : 0;
            bool rec = score > best;
            if (rec) score_save(key, score);
            if (score > score_load("beat", 0)) score_save("beat", score);
            char a1[40], a2[64];
            snprintf(a1, sizeof(a1), "%s  -  %d points", pct >= 95 ? "S" : pct >= 85 ? "A" : pct >= 70 ? "B" : pct >= 50 ? "C" : "D", score);
            snprintf(a2, sizeof(a2), "%d perfect, %d good, %d missed", perfect, good, missed);
            if (!game_over_panel(pct >= 70 ? "GREAT SHOW!" : "SONG DONE", a1, a2, rec)) return;
            goto again;
        }
        vTaskDelay(1);
    }
}
