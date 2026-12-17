// Room Monitor (temperature, humidity and noise with graphs), Space Synth (play the air with a finger or the stick)
// and Time-lapse (the camera board's pictures become a film on the SD card, or a guard that snaps everything that moves).
#include "games.h"
#include "theme.h"
#include "touch.h"
#include "ui.h"
#include "syscfg.h"
#include "topbar.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"

void dht_start(void);                        // station/main/dht.c
bool dht_get(float *temp_c, float *hum);
bool dht_missing(void);
#if CONFIG_IDF_TARGET_ESP32P4
bool room_mic_start(void);                   // app_mic.c
void room_mic_stop(void);
float room_mic_db(void);
#endif

static void header(const char *title, uint16_t col, const char *right)
{
    gfx_rect(0, 0, SCREEN_W, 24, th.bar);
    gfx_line_glow(24, col);
    gfx_text(8, 4, title, F_BOLD, col, 0);
    if (right) gfx_text(SCREEN_W - 8 - gfx_text_width(right, F_SMALL), 6, right, F_SMALL, th.dim, 0);
}

// ================================================================== Room Monitor

#define RN 280                               // points in a graph
#define R_EVERY 5                            // seconds between two points
static float *hist[3];                       // temperature, humidity, noise (a ring)
static int hist_n, hist_w;

static void graph(int x, int y, int w, int h, const float *v, float lo, float hi, float min_span, uint16_t col)
{
    if (hi - lo < min_span) { float m = (hi + lo) / 2; lo = m - min_span / 2; hi = m + min_span / 2; }
    for (int k = 1; k < 4; k++) gfx_rect(x, y + h * k / 4, w, 1, gfx_mix(th.card, th.line, 150));
    float px = 0, py = 0;
    for (int i = 0; i < hist_n; i++)
    {
        float q = v[(hist_w - hist_n + i + RN) % RN];
        float gx = x + w - 1 - (float)(hist_n - 1 - i) * w / RN, gy = y + h - 2 - (q - lo) / (hi - lo) * (h - 4);
        gfx_rect((int)gx, (int)gy, 1, y + h - (int)gy, gfx_mix(th.card, col, 70));    // a soft color below the line
        if (i) gfx_line(px, py, gx, gy, 2, col);
        px = gx; py = gy;
    }
    if (hist_n) gfx_circle((int)px, (int)py, 3, th.bright);
}

void app_room(void)
{
    const uint16_t T = HEX(0xFF8A5C), H = HEX(0x4DA3FF), N = HEX(0x4ADE80);
    for (int k = 0; k < 3; k++) if (!hist[k]) hist[k] = heap_caps_calloc(RN, sizeof(float), MALLOC_CAP_8BIT);
    if (!hist[0] || !hist[1] || !hist[2]) return;
    dht_start();
    bool mic = false;
#if CONFIG_IDF_TARGET_ESP32P4
    mic = room_mic_start();
#endif
    hist_n = hist_w = 0;
    int show = 0;                            // which graph is the big one
    bool save = false, save_bad = false;
    float noise = 0, peak = 0, t = 0, h = 0;
    int64_t next = 0, next_save = 0, next_draw = 0;
    int saved = 0, tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        input_event_t ev = game_input();
        int64_t now = millis();
        if (ev == EV_STOP) break;
        if (ev == EV_LEFT || ev == EV_UP) { show = (show + (mic ? 2 : 1)) % (mic ? 3 : 2); SFX_MOVE(); next_draw = 0; }
        if (ev == EV_RIGHT || ev == EV_DOWN || ev == EV_SELECT) { show = (show + 1) % (mic ? 3 : 2); SFX_MOVE(); next_draw = 0; }
        bool toggle = ev == EV_OPTION;
        if (touch_tap(&tx, &ty))
        {
            if (ty >= 212) toggle = true;
            else if (ty >= 30 && ty < 98) { int k = tx / 107; if (k < (mic ? 3 : 2)) { show = k; SFX_MOVE(); } }
            next_draw = 0;
        }
        if (toggle)
        {
            save = !save && sd_mount();
            save_bad = !save && !saved && !sd_mount();
            next_save = 0; next_draw = 0;
            SFX_SELECT();
        }
#if CONFIG_IDF_TARGET_ESP32P4
        if (mic)
        {
            float v = (room_mic_db() + 72) * 1.6f;             // a score from 0 (silence) to 100 (very loud)
            v = v < 0 ? 0 : v > 100 ? 100 : v;
            noise += (v - noise) * (v > noise ? 0.4f : 0.06f);
            if (v > peak) peak = v;
        }
#endif
        bool have = dht_get(&t, &h);
        if (have && now >= next)
        {
            next = now + R_EVERY * 1000;
            hist[0][hist_w] = t; hist[1][hist_w] = h; hist[2][hist_w] = peak;
            peak = 0;
            hist_w = (hist_w + 1) % RN;
            if (hist_n < RN) hist_n++;
            next_draw = 0;
        }
        if (save && have && now >= next_save)                  // one line a minute, Excel can open it
        {
            next_save = now + 60000;
            mkdir("/sd/room", 0777);
            struct stat st;
            bool fresh = stat("/sd/room/room.csv", &st) != 0;
            FILE *f = fopen("/sd/room/room.csv", "a");
            if (f)
            {
                if (fresh) fprintf(f, "time,temperature,humidity,noise\n");
                time_t tt = time(NULL);
                struct tm tm;
                localtime_r(&tt, &tm);
                char when[32];
                if (tm.tm_year > 120) strftime(when, sizeof(when), "%Y-%m-%d %H:%M", &tm);
                else snprintf(when, sizeof(when), "minute %d", (int)(now / 60000));
                fprintf(f, "%s,%.1f,%.0f,%.0f\n", when, t, h, noise);
                fclose(f);
                saved++;
            }
            else save = false, save_bad = true;
        }
        if (now >= next_draw)
        {
            next_draw = now + (mic ? 60 : 500);
            gfx_clear(th.bg);
            header("ROOM MONITOR", T, "left / right = graph");
            char s[48];
            const char *name[3] = {"Temperature", "Humidity", "Noise"};
            const uint16_t col[3] = {T, H, N};
            for (int k = 0; k < 3; k++)
            {
                int x = 8 + k * 103;
                if (k == show) gfx_round_rect(x - 2, 30, 102, 68, 12, col[k]);
                gfx_round_rect(x, 32, 98, 64, 10, k == show ? th.card2 : th.card);
                gfx_text(x + 9, 37, name[k], F_SMALL, th.muted, 0);
                if (k < 2 && have) snprintf(s, sizeof(s), k ? "%.0f%%" : "%.1f\xC2\xB0", k ? h : t);
                else if (k == 2 && mic) snprintf(s, sizeof(s), "%.0f", noise);
                else snprintf(s, sizeof(s), "--");
                gfx_text_big(x + 9, 56, s, F_BOLD, th.bright, gfx_text_width(s, F_BOLD) < 40 ? 2 : 1);
                if (k == 2 && mic) for (int q = 0; q < 8; q++) gfx_round_rect(x + 86, 86 - q * 6, 6, 4, 2, q * 12 < noise ? (q > 5 ? C_RED : q > 3 ? C_YELLOW : N) : th.line);
            }
            gfx_round_rect(8, 104, 304, 84, 12, th.card);
            if (show == 2 && !mic) show = 0;
            if (hist_n > 0)
            {
                float lo = 1e9f, hi = -1e9f;
                for (int i = 0; i < hist_n; i++) { float q = hist[show][(hist_w - hist_n + i + RN) % RN]; if (q < lo) lo = q; if (q > hi) hi = q; }
                graph(16, 122, 288, 58, hist[show], lo, hi, show == 0 ? 4 : 20, col[show]);
                snprintf(s, sizeof(s), show == 0 ? "lowest %.1f, highest %.1f" : "lowest %.0f, highest %.0f", lo, hi);
                gfx_text(18, 107, s, F_SMALL, th.text, 0);
                int min = hist_n * R_EVERY / 60;
                snprintf(s, sizeof(s), min ? "%d min" : "just started", min);
                gfx_text(302 - gfx_text_width(s, F_SMALL), 107, s, F_SMALL, th.dim, 0);
            }
            else gfx_text_center(160, 138, dht_missing() ? "The DHT11 sensor doesn't answer (check its wires)" : "Waiting for the sensor...", F_SMALL, th.muted);
            const char *say = !have ? "" : t < 17 ? "Brrr, cold! Put on a sweater." : t > 27 ? "Hot! Drink enough water." : h > 65 ? "Damp air: open a window." :
                              h < 33 ? "Dry air: a plant or a bowl of water helps." : mic && noise > 75 ? "It's loud here!" : "Nice and comfortable.";
            gfx_text_center(160, 192, say, F_BOLD_S, th.bright);
            if (save) snprintf(s, sizeof(s), "Saving every minute (%d)", saved);
            gfx_button(60, 213, 200, 22, save ? s : save_bad ? "No SD card" : "Save to SD (D)", save, C_RED);
            game_frame();
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
#if CONFIG_IDF_TARGET_ESP32P4
    if (mic) room_mic_stop();
#endif
}

// ================================================================== Space Synth
// Left - right is how high the note is, up - down how bright it sounds. The sound is made sample by sample in sy_render.

enum { V_SPACE, V_THEREMIN, V_ORGAN, V_BUZZ, V_STARS, V_N };
static const char *const V_NAME[V_N] = {"Space", "Theremin", "Organ", "Buzz", "Stars"};
static const char *const S_NAME[] = {"Pentatonic", "Major", "Minor", "Blues", "Free"};
static const int8_t SCALE[4][9] = {{0, 2, 4, 7, 9, -1}, {0, 2, 4, 5, 7, 9, 11, -1}, {0, 2, 3, 5, 7, 8, 10, -1}, {0, 3, 5, 6, 7, 10, -1}};
#define SY_ECHO 8200                         // 0.37 second
static volatile float sy_freq = 220, sy_bright = 0.5f;
static volatile bool sy_on;
static volatile int sy_voice, sy_scale;
static int16_t *sy_echo;
static volatile float sy_level;

static float note_at(int n, int scale)       // note n of the scale, counted from a low C
{
    int len = 0;
    while (SCALE[scale][len] >= 0) len++;
    return 130.81f * powf(2, n / len + SCALE[scale][n % len] / 12.0f);
}

static void sy_render(int16_t *buf, int frames)
{
    static float p1, p2, p3, f_now = 220, env, lp1, lp2, lfo, bright = 0.5f, star_env;
    static int at, star_t;
    static float star_f = 440;
    const float dt = 1.0f / SFX_RATE, TAU = 6.2831853f;
    float want = sy_freq, b_want = sy_bright;
    int v = sy_voice;
    bool on = sy_on;
    float glide = v == V_THEREMIN ? 0.0012f : 0.006f;
    for (int i = 0; i < frames; i++)
    {
        f_now += (want - f_now) * glide;
        bright += (b_want - bright) * 0.001f;
        env += ((on ? 1 : 0) - env) * (on ? 0.0015f : 0.00025f);
        lfo += dt * (v == V_THEREMIN ? 5.5f : 0.4f);
        if (lfo > 1) lfo -= 1;
        float wob = sinf(lfo * TAU), s;
        if (v == V_SPACE)                    // three saws, a tiny bit out of tune with each other
        {
            p1 += f_now * dt; p2 += f_now * 1.0065f * dt; p3 += f_now * 0.4985f * dt;
            p1 -= (int)p1; p2 -= (int)p2; p3 -= (int)p3;
            s = (p1 + p2 + p3) * 0.66f - 1;
            float cut = 0.015f + bright * bright * (0.32f + 0.08f * wob);
            lp1 += (s - lp1) * cut; lp2 += (lp1 - lp2) * cut;
            s = lp2 * 1.5f;
        }
        else if (v == V_THEREMIN)
        {
            p1 += f_now * (1 + wob * 0.012f) * dt; p1 -= (int)p1;
            s = sinf(p1 * TAU);
            s = s * 0.8f + s * s * s * bright * 0.5f;
        }
        else if (v == V_ORGAN)
        {
            p1 += f_now * 0.5f * dt; p1 -= (int)p1;
            float a = p1 * TAU;
            s = (sinf(a) + sinf(a * 2) + bright * (sinf(a * 4) + 0.7f * sinf(a * 6) + 0.5f * sinf(a * 8))) * 0.34f * (1 + 0.08f * wob);
        }
        else if (v == V_BUZZ)
        {
            p1 += f_now * dt; p1 -= (int)p1;
            s = p1 < 0.5f - bright * 0.42f ? 0.5f : -0.5f;
            lp1 += (s - lp1) * 0.35f;
            s = lp1;
        }
        else                                 // stars: little bells around your note
        {
            if (--star_t <= 0)
            {
                star_t = SFX_RATE / (4 + (int)(bright * 9));
                static const float UP[5] = {1, 1.5f, 2, 3, 4};
                star_f = want * UP[rnd(5)];
                star_env = on ? 1 : 0;
            }
            star_env *= 0.99965f;
            p1 += star_f * dt; p2 += star_f * 2.756f * dt; p1 -= (int)p1; p2 -= (int)p2;
            s = (sinf(p1 * TAU) + 0.35f * star_env * sinf(p2 * TAU)) * star_env;
        }
        s *= env * 0.5f;
        float e = sy_echo ? sy_echo[at] / 32768.0f : 0;
        float out = s + e * 0.55f;
        if (sy_echo) { sy_echo[at] = (int16_t)(fmaxf(-0.99f, fminf(0.99f, out)) * 32767 * 0.8f); at = (at + 1) % SY_ECHO; }
        out = out > 0.95f ? 0.95f : out < -0.95f ? -0.95f : out;
        buf[i * 2] = (int16_t)((s + e * 0.35f > 0.95f ? 0.95f : s + e * 0.35f < -0.95f ? -0.95f : s + e * 0.35f) * 26000);   // dry left, echo right: wide sound
        buf[i * 2 + 1] = (int16_t)(out * 26000);
    }
    sy_level = env;
}

void app_synth(void)
{
    if (!sy_echo) sy_echo = heap_caps_calloc(SY_ECHO, 2, MALLOC_CAP_8BIT);
    sy_voice = score_load("sy_voice", 0) % V_N;
    sy_scale = score_load("sy_scale", 0) % 5;
    sy_on = false;
    sfx_set_render(sy_render);
    static EXT_RAM_BSS_ATTR struct { float x, y, r; uint16_t c; } tr[48];      // the glowing trail
    memset(tr, 0, sizeof(tr));
    int tr_w = 0, tx, ty, last_note = -1;
    float cx = 160, cy = 110;
    static EXT_RAM_BSS_ATTR struct { float x, y, v; } star[60];
    for (int i = 0; i < 60; i++) { star[i].x = rnd(320); star[i].y = 26 + rnd(184); star[i].v = 4 + rnd(16); }
    while (touch_tap(&tx, &ty)) {}
    int64_t last = millis();
    bool was_low = false;
    while (1)
    {
        input_event_t ev = game_input();
        if (ev == EV_STOP) break;
        int64_t now = millis();
        float dt = (now - last) / 1000.0f;
        last = now;
        if (dt > 0.1f) dt = 0.1f;
        bool next_voice = ev == EV_SELECT_LONG && !input_click_held(), next_scale = ev == EV_OPTION;
        bool play = input_click_held() || input_btn(BTN_B);
        cx += input_joy_x() * 2.6f * dt;
        cy += input_stick_y() * 2.0f * dt;
        if (touch_enabled() && touch_read(&tx, &ty))
        {
            if (ty < 212 && !was_low) { cx = tx; cy = ty; play = true; }
            else if (!was_low) { was_low = true; if (tx < 160) next_voice = true; else next_scale = true; }
        }
        else was_low = false;
        cx = cx < 2 ? 2 : cx > 317 ? 317 : cx;
        cy = cy < 30 ? 30 : cy > 206 ? 206 : cy;
        if (next_voice) { sy_voice = (sy_voice + 1) % V_N; score_save("sy_voice", sy_voice); }
        if (next_scale) { sy_scale = (sy_scale + 1) % 5; score_save("sy_scale", sy_scale); }
        int scale = sy_scale, len = 0, notes = 0, note = -1;
        if (scale < 4)
        {
            while (SCALE[scale][len] >= 0) len++;
            notes = len * 2 + 1;                  // two octaves
            note = (int)(cx * notes / 320);
            sy_freq = note_at(note, scale);
        }
        else sy_freq = 130.81f * powf(2, cx / 160.0f);
        sy_bright = 1 - (cy - 30) / 176.0f;
        sy_on = play;

        // ---- draw
        gfx_clear(HEX(0x07061A));
        for (int i = 0; i < notes; i++)           // one soft column for every note
        {
            int x0 = i * 320 / notes, x1 = (i + 1) * 320 / notes;
            uint16_t c = gfx_mix(HEX(0x07061A), i % len == 0 ? HEX(0x8A5CFF) : HEX(0x3A6AE0), i == note && play ? 110 : i % len == 0 ? 44 : i % 2 ? 22 : 12);
            gfx_rect(x0, 25, x1 - x0 - 1, 186, c);
        }
        for (int i = 0; i < 60; i++)
        {
            star[i].x -= star[i].v * dt * (play ? 5 : 1);
            if (star[i].x < 0) { star[i].x = 319; star[i].y = 26 + rnd(184); }
            gfx_rect((int)star[i].x, (int)star[i].y, star[i].v > 14 ? 2 : 1, star[i].v > 14 ? 2 : 1, HEX(0x9AA8E8));
        }
        if (play) { tr[tr_w].x = cx; tr[tr_w].y = cy; tr[tr_w].r = 15; tr[tr_w].c = note != last_note ? HEX(0xFFFFFF) : HEX(0xB08CFF); tr_w = (tr_w + 1) % 48; last_note = note; }
        for (int k = 0; k < 48; k++)
        {
            int i = (tr_w + k) % 48;
            if (tr[i].r <= 1) continue;
            tr[i].x -= 70 * dt; tr[i].r -= 13 * dt;
            gfx_circle((int)tr[i].x, (int)tr[i].y, (int)tr[i].r, gfx_mix(HEX(0x2A1A6A), tr[i].c, (int)(tr[i].r * 12)));
        }
        int glow = (int)(sy_level * 10);
        gfx_ring((int)cx, (int)cy, 17 + glow, 2, HEX(0xB08CFF));
        gfx_circle((int)cx, (int)cy, 11, HEX(0x8A5CFF)); gfx_circle((int)cx - 3, (int)cy - 3, 5, HEX(0xE0D0FF));
        header("SPACE SYNTH", HEX(0xB08CFF), "hold A / touch = play");
        char s[48];
        snprintf(s, sizeof(s), "#: %s", V_NAME[sy_voice]);
        gfx_button(6, 214, 150, 22, s, false, HEX(0x8A5CFF));
        snprintf(s, sizeof(s), "D: %s", S_NAME[scale]);
        gfx_button(164, 214, 150, 22, s, false, HEX(0x8A5CFF));
        game_frame();
        vTaskDelay(1);
    }
    sy_on = false;
    vTaskDelay(pdMS_TO_TICKS(60));
    sfx_set_render(NULL);
    free(sy_echo);
    sy_echo = NULL;
}

// ================================================================== Time-lapse
#if CONFIG_IDF_TARGET_ESP32P4
#include "link.h"
#include "esp_jpeg_dec.h"
#define TL_JPG (96 * 1024)
static const uint16_t TL_EVERY[] = {1, 2, 5, 10, 30, 60, 300};
#define TL_N 7

static void every_text(char *o, size_t n, int s) { if (s < 60) snprintf(o, n, "%d s", s); else snprintf(o, n, "%d min", s / 60); }

static int free_number(const char *fmt)      // the first number that isn't used yet
{
    char p[64];
    struct stat st;
    for (int i = 1; i < 9999; i++) { snprintf(p, sizeof(p), fmt, i); if (stat(p, &st) != 0) return i; }
    return 9999;
}

void app_timelapse(void)
{
    bool sd = sd_mount();
    uint16_t *pic = jpeg_calloc_align(SCREEN_W * SCREEN_H * 2, 16);
    uint8_t *jpg = heap_caps_malloc(TL_JPG, MALLOC_CAP_SPIRAM);
    jpeg_dec_handle_t dec = NULL;
    jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
    cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_BE;
    if (!pic || !jpg || jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK) { ui_message("Not enough memory", "for the camera", C_RED); vTaskDelay(pdMS_TO_TICKS(2000)); goto out; }
    int every = score_load("tl_every", 1), count = 0, tx, ty, lost = 0;
    if (every < 0 || every >= TL_N) every = 1;
    bool guard = score_load("tl_guard", 0), run = false, have = false;
    char path[64] = "", note[64] = "";
    FILE *f = NULL;
    uint32_t num = 0;
    lk_frame_t fi;
    int64_t next = 0, begin = 0, note_until = 0, moved_at = -100000;
    static EXT_RAM_BSS_ATTR float back[24 * 32];              // how bright every part of the picture normally is
    int settle = 0;
    topbar_suppress(true);
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        input_event_t ev = game_input();
        int64_t now = millis();
        bool go = ev == EV_SELECT, sw = ev == EV_OPTION;
        int step = ev == EV_RIGHT || ev == EV_UP ? 1 : ev == EV_LEFT || ev == EV_DOWN ? -1 : 0;
        if (touch_tap(&tx, &ty))
        {
            if (ty > 196) { if (tx > 110 && tx < 210) go = true; else if (tx <= 110) sw = true; else step = 1; }
            else if (tx < 50 && ty < 40) ev = EV_STOP;
        }
        if (ev == EV_STOP && run) go = true;                 // C while filming: stop first
        else if (ev == EV_STOP) break;
        if (!run && sw) { guard = !guard; score_save("tl_guard", guard); settle = 0; SFX_MOVE(); }
        if (!run && step && !guard) { every = (every + step + TL_N) % TL_N; score_save("tl_every", every); SFX_MOVE(); }
        if (go && !run)
        {
            if (!sd) { snprintf(note, sizeof(note), "Put an SD card in the board"); note_until = now + 2500; }
            else if (guard) { mkdir("/sd/pictures", 0777); mkdir("/sd/pictures/guard", 0777); run = true; }
            else
            {
                mkdir("/sd/videos", 0777);
                int k = free_number("/sd/videos/LAPSE_%04d.mjpeg");
                snprintf(path, sizeof(path), "/sd/videos/LAPSE_%04d.fps", k);
                FILE *q = fopen(path, "w");                  // the player shows it at 15 pictures a second
                if (q) { fprintf(q, "15\n"); fclose(q); }
                snprintf(path, sizeof(path), "/sd/videos/LAPSE_%04d.mjpeg", k);
                f = fopen(path, "wb");
                run = f != NULL;
                if (!f) { snprintf(note, sizeof(note), "The SD card doesn't want to write"); note_until = now + 2500; }
            }
            if (run) { count = 0; begin = now; next = now; settle = 0; sfx_play((const int[]){880, 50, 1320, 70, 0}); }
        }
        else if (go && run)
        {
            run = false;
            if (f) { fclose(f); f = NULL; }
            if (!guard && count == 0) { unlink(path); }      // (nothing in it: our own empty file)
            if (guard) snprintf(note, sizeof(note), "%d photos in /pictures/guard", count);
            else snprintf(note, sizeof(note), "Saved %s", path + 11);
            note_until = now + 4000;
            sfx_play((const int[]){1320, 50, 880, 70, 0});
        }

        int n = link_cam_frame(jpg, TL_JPG, &num, &fi);
        bool fresh = false;
        if (n > 0)
        {
            jpeg_dec_io_t io = {.inbuf = jpg, .inbuf_len = n, .outbuf = (uint8_t *)pic};
            jpeg_dec_header_info_t hi;
            fresh = jpeg_dec_parse_header(dec, &io, &hi) == JPEG_ERR_OK && hi.width == SCREEN_W && hi.height == SCREEN_H && jpeg_dec_process(dec, &io) == JPEG_ERR_OK;
            if (fresh) { have = true; lost = 0; }
        }
        else if (n < 0) lost++;

        // the guard: which parts are a lot brighter or darker than normal?
        static EXT_RAM_BSS_ATTR uint8_t hot[24 * 32];
        if (guard && fresh)
        {
            int changed = 0;
            float sum = 0;
            static EXT_RAM_BSS_ATTR float nowb[24 * 32];
            for (int y = 0; y < 24; y++)
                for (int x = 0; x < 32; x++)
                {
                    int g = 0;
                    for (int q = 0; q < 4; q++)
                    {
                        uint16_t p = pic[(y * 10 + 2 + (q >> 1) * 5) * SCREEN_W + x * 10 + 2 + (q & 1) * 5];
                        g += (p & 0xF8) / 2 + ((p & 7) << 5 | (p >> 11 & 0x1C));
                    }
                    nowb[y * 32 + x] = g / 4.0f;
                    sum += g / 4.0f - back[y * 32 + x];
                }
            float all = sum / (24 * 32);                     // the light in the whole room changed: not a movement
            for (int i = 0; i < 24 * 32; i++)
            {
                float d = fabsf(nowb[i] - back[i] - all);
                hot[i] = settle >= 12 && d > 22;
                changed += hot[i];
                back[i] = settle < 12 ? nowb[i] : back[i] + (nowb[i] - back[i]) * (hot[i] ? 0.02f : 0.08f);
            }
            settle++;
            if (changed > 14)
            {
                if (run && now - moved_at > 1500)
                {
                    moved_at = now;
                    char p[64];
                    snprintf(p, sizeof(p), "/sd/pictures/guard/G_%04d.jpg", free_number("/sd/pictures/guard/G_%04d.jpg"));
                    FILE *g = fopen(p, "wb");
                    if (g && fwrite(jpg, 1, n, g) == (size_t)n) { count++; sfx_tone(1500, 30); }
                    if (g) fclose(g);
                }
            }
        }
        if (run && !guard && fresh && now >= next)           // time for the next picture of the film
        {
            next += TL_EVERY[every] * 1000;
            if (next < now) next = now + TL_EVERY[every] * 1000;
            if (fwrite(jpg, 1, n, f) == (size_t)n) { count++; fflush(f); fsync(fileno(f)); }     // (safe, also when the power goes away)
            else
            {
                fclose(f); f = NULL; run = false;
                snprintf(note, sizeof(note), "SD card full? %d pictures saved", count);
                note_until = now + 5000;
            }
        }

        // ---- draw
        if (have) memcpy(lcd_framebuffer(), pic, SCREEN_W * SCREEN_H * 2);
        else { gfx_clear(C_BG); gfx_text_center(160, 100, lost > 20 ? "The camera board doesn't answer" : "Waiting for the camera...", F_BOLD, C_WHITE); }
        if (guard && have)
            for (int i = 0; i < 24 * 32; i++) if (hot[i]) gfx_tint(i % 32 * 10, i / 32 * 10, 9, 9, HEX(0xFF3050), 120);
        gfx_shade(0, 0, SCREEN_W, 30, 110);
        gfx_text(10, 7, guard ? "MOTION GUARD" : "TIME-LAPSE", F_BOLD, C_WHITE, 0);
        char s[64], e[16];
        if (run)
        {
            int sec = (int)((now - begin) / 1000);
            if ((now / 500) % 2) gfx_circle(SCREEN_W - 92, 15, 5, C_RED);
            snprintf(s, sizeof(s), "%d:%02d:%02d", sec / 3600, sec / 60 % 60, sec % 60);
            gfx_text(SCREEN_W - 80, 7, s, F_BOLD, C_WHITE, 0);
        }
        gfx_shade(0, 198, SCREEN_W, 42, 110);
        gfx_button(8, 208, 100, 22, "", false, C_ACCENT);
        gfx_text_center(58, 211, guard ? "D: film" : "D: guard", F_SMALL, th.bright);
        gfx_circle(160, 218, 17, C_WHITE); gfx_circle(160, 218, 14, HEX(0x101010));
        if (run) gfx_round_rect(153, 211, 14, 14, 3, C_RED); else gfx_circle(160, 218, 11, C_RED);
        if (run) { snprintf(s, sizeof(s), guard ? "%d photos" : "%d pictures", count); gfx_text_center(260, 211, s, F_BOLD_S, C_WHITE); }
        else if (!guard) { every_text(e, sizeof(e), TL_EVERY[every]); snprintf(s, sizeof(s), "1 every %s", e); gfx_button(212, 208, 100, 22, "", false, C_ACCENT); gfx_text_center(262, 211, s, F_SMALL, th.bright); }
        else gfx_text_center(260, 211, "snaps moves", F_SMALL, C_WHITE);
        if (run && !guard)
        {
            int left = (int)((next - now + 999) / 1000);
            snprintf(s, sizeof(s), "next in %d s   film: %d.%d s", left < 0 ? 0 : left, count / 15, count % 15 * 10 / 15);
            gfx_text_center(160, 178, s, F_BOLD_S, C_WHITE);
        }
        if (now < note_until) { int w = gfx_text_width(note, F_BOLD_S) + 24; gfx_round_rect(160 - w / 2, 92, w, 26, 12, HEX(0x101428)); gfx_text_center(160, 97, note, F_BOLD_S, C_WHITE); }
        game_frame();
        vTaskDelay(pdMS_TO_TICKS(run && !guard && TL_EVERY[every] > 4 ? 120 : 10));     // (calm between pictures: less heat)
    }
    topbar_suppress(false);
out:
    if (dec) jpeg_dec_close(dec);
    if (pic) jpeg_free_align(pic);
    free(jpg);
}
#endif
