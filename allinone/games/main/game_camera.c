// Camera: the live picture of the camera board (ESP32-S3-CAM) on the screen, and
//   PHOTO       a big photo   -> /pictures/camera/IMG_0001.jpg   (the Media Player shows it)
//   VIDEO       24 pictures a second -> /videos/VID_0001.mjpeg
//   SLOW-MO     every picture, played back slower -> /videos/SLOWMO_0001.mjpeg
//   TIME-LAPSE  one picture every few seconds / minutes, plays fast -> /videos/TIMELAPSE_0001.mjpeg
// The camera board does the saving itself (the SD card is in it); we only show and steer.
//
// Buttons: LEFT / RIGHT = mode, A / click = shutter (start / stop), START or SELECT = settings, B = back.
// Keypad:  1 = flash (off / photos / always on), 3 = microphone on / off.
// Touch:   tap the round button = shutter, tap a mode name or swipe = mode, tap the gear = settings.
#include "games.h"
#include "touch.h"
#include "link.h"
#include "ui.h"
#include "esp_jpeg_dec.h"
#include "topbar.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "board.h"
#include "pad.h"

#if CONFIG_IDF_TARGET_ESP32P4
#define HAVE_MIC 1
bool micrec_start(const char *path);      // app_mic.c: the sound of a video
void micrec_poll(void);
void micrec_stop(void);
int micrec_level(void);
#else
#define HAVE_MIC 0
#define micrec_poll()
#define micrec_stop()
#endif

enum { M_TIMELAPSE, M_PHOTO, M_VIDEO, M_SLOWMO, M_COUNT };
static const char *mode_name[M_COUNT] = {"TIME-LAPSE", "PHOTO", "VIDEO", "SLOW-MO"};
static const int mode_x[M_COUNT] = {48, 124, 196, 270};

// ---- settings (saved)
enum { S_FLASH, S_EFFECT, S_BRIGHT, S_CONTRAST, S_SAT, S_MIRROR, S_FLIP, S_PSIZE, S_TL, S_TIMER, S_GRID, S_MIC, S_COUNT_ };
#define S_COUNT (HAVE_MIC ? S_COUNT_ : S_MIC)
static const char *set_name[S_COUNT_] = {"Flash light", "Effect", "Brightness", "Contrast", "Colors", "Mirror", "Upside down",
                                        "Photo size", "Time-lapse: 1 picture every", "Self-timer", "Grid lines", "Microphone (videos)"};
static const char *set_key[S_COUNT_] = {"cam_fls", "cam_eff", "cam_bri", "cam_con", "cam_sat", "cam_mir", "cam_flp",
                                       "cam_psz", "cam_tl", "cam_tmr", "cam_grd", "cam_mic"};
static const int set_min[S_COUNT_] = {0, 0, -2, -2, -2, 0, 0, 0, 0, 0, 0, 0};
static const int set_max[S_COUNT_] = {2, 6, 2, 2, 2, 1, 1, 3, 9, 2, 1, 1};
static const int set_def[S_COUNT_] = {0, 0, 0, 0, 0, 0, 0, 2, 2, 0, 0, 1};
static int set_val[S_COUNT_];

static const char *flash_txt[] = {"Off", "For photos", "Always on"};
static const char *effect_txt[] = {"Normal", "Negative", "Black & white", "Red", "Green", "Blue", "Old photo"};
// photo size choices, small to big, and what the camera board calls them
static const char *psize_txt[] = {"Small 320x240", "Medium 800x600", "HD 1600x1200", "Max 2048x1536"};
static const int psize_lk[] = {LKP_SMALL, LKP_MEDIUM, LKP_HD, LKP_FULL};
static const int tl_ms[] = {1000, 2000, 5000, 10000, 15000, 30000, 60000, 120000, 300000, 600000};
static const char *tl_txt[] = {"1 second", "2 seconds", "5 seconds", "10 seconds", "15 seconds", "30 seconds",
                               "1 minute", "2 minutes", "5 minutes", "10 minutes"};
static const int timer_s[] = {0, 3, 10};

static int mode = M_PHOTO;
static uint16_t *pic;                 // the decoded live picture
static uint8_t *jpg;                  // the JPEG from the camera board
#define JPG_MAX (96 * 1024)
static jpeg_dec_handle_t dec;
static char toast[64];
static int64_t toast_until;
static uint16_t toast_col;

static void say(const char *t, uint16_t col, int ms)
{
    snprintf(toast, sizeof(toast), "%s", t);
    toast_col = col;
    toast_until = millis() + ms;
}

static void apply(int i)
{
    int v = set_val[i];
    switch (i)
    {
    case S_FLASH: link_cam_set(LKC_FLASH, v); break;
    case S_EFFECT: link_cam_set(LKC_EFFECT, v); break;
    case S_BRIGHT: link_cam_set(LKC_BRIGHTNESS, v); break;
    case S_CONTRAST: link_cam_set(LKC_CONTRAST, v); break;
    case S_SAT: link_cam_set(LKC_SATURATION, v); break;
    case S_MIRROR: link_cam_set(LKC_MIRROR, v); break;
    case S_FLIP: link_cam_set(LKC_FLIP, v); break;
    case S_PSIZE: link_cam_set(LKC_PHOTO_SIZE, psize_lk[v]); break;
    default: break;
    }
}

static void value_text(int i, char *out, int size)
{
    int v = set_val[i];
    switch (i)
    {
    case S_FLASH: snprintf(out, size, "%s", flash_txt[v]); break;
    case S_EFFECT: snprintf(out, size, "%s", effect_txt[v]); break;
    case S_MIRROR: case S_FLIP: case S_GRID: case S_MIC: snprintf(out, size, "%s", v ? "On" : "Off"); break;
    case S_PSIZE: snprintf(out, size, "%s", psize_txt[v]); break;
    case S_TL: snprintf(out, size, "%s", tl_txt[v]); break;
    case S_TIMER: snprintf(out, size, v ? "%d seconds" : "Off", timer_s[v]); break;
    default: snprintf(out, size, "%+d", v); break;
    }
}

// ------------------------------------------------------------------ live picture

static bool decode(int len)
{
    jpeg_dec_io_t io = {.inbuf = jpg, .inbuf_len = len, .outbuf = (uint8_t *)pic};
    jpeg_dec_header_info_t hi;
    if (jpeg_dec_parse_header(dec, &io, &hi) != JPEG_ERR_OK || hi.width != SCREEN_W || hi.height != SCREEN_H) return false;
    return jpeg_dec_process(dec, &io) == JPEG_ERR_OK;
}

// ------------------------------------------------------------------ drawing

static void draw_gear(int cx, int cy, uint16_t col)
{
    gfx_circle(cx, cy, 13, HEX(0x000000));
    for (int i = 0; i < 8; i++)
    {
        static const int dx[8] = {0, 6, 8, 6, 0, -6, -8, -6}, dy[8] = {-8, -6, 0, 6, 8, 6, 0, -6};
        gfx_circle(cx + dx[i], cy + dy[i], 2, col);
    }
    gfx_circle(cx, cy, 6, col);
    gfx_circle(cx, cy, 3, HEX(0x000000));
}

static void draw_shutter(bool recording, bool blink)
{
    int cx = SCREEN_W / 2, cy = 216;
    gfx_circle(cx, cy, 21, C_WHITE);
    gfx_circle(cx, cy, 18, HEX(0x000000));
    if (recording) gfx_round_rect(cx - 8, cy - 8, 16, 16, 3, blink ? C_RED : HEX(0xB03030));
    else if (mode == M_PHOTO) gfx_circle(cx, cy, 15, C_WHITE);
    else gfx_circle(cx, cy, 15, C_RED);
}

// left of the shutter: the flash (key 1). Right: the microphone (key 3)
#define SIDE_X 54
static void side_buttons(bool recording)
{
    int fx = SCREEN_W / 2 - SIDE_X, y = 218, v = set_val[S_FLASH];
    gfx_circle(fx, y, 17, v ? C_YELLOW : HEX(0x2A3038));
    uint16_t c = v ? HEX(0x000000) : C_WHITE;
    gfx_triangle(fx + 2, y - 11, fx - 6, y + 2, fx + 1, y + 1, c);
    gfx_triangle(fx - 1, y + 11, fx + 7, y - 2, fx, y - 1, c);
    if (!v) gfx_line(fx - 10, y - 9, fx + 10, y + 9, 2, C_RED);
    if (v == 1) gfx_text(fx + 6, y + 2, "A", F_BOLD_S, c, 0);          // by itself, for photos
#if HAVE_MIC
    int mx = SCREEN_W / 2 + SIDE_X;
    bool on = set_val[S_MIC];
    gfx_circle(mx, y, 17, on ? C_WHITE : HEX(0x2A3038));
    c = on ? HEX(0x000000) : C_WHITE;
    if (on && recording && mode == M_VIDEO) { int h = micrec_level() * 11 / 100; gfx_rect(mx - 12, y + 6 - h, 3, h + 1, C_GREEN); gfx_rect(mx + 10, y + 6 - h, 3, h + 1, C_GREEN); }
    gfx_round_rect(mx - 4, y - 11, 8, 14, 4, c);
    gfx_arc(mx, y - 3, 8, 2, 95, 265, c);
    gfx_rect(mx - 1, y + 5, 2, 5, c);
    if (!on) gfx_line(mx - 10, y - 10, mx + 10, y + 10, 2, C_RED);
#endif
}

static void fmt_time(char *out, int size, uint32_t ms)
{
    uint32_t s = ms / 1000;
    if (s >= 3600) snprintf(out, size, "%lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
    else snprintf(out, size, "%02lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
}

static void draw_overlay(const lk_rec_t *rec, const lk_frame_t *fi, bool have_pic)
{
    bool recording = rec->mode != LKR_NONE;
    int64_t now = millis();
    bool blink = (now / 500) & 1;
    if (set_val[S_GRID])
    {
        for (int y = 0; y < 184; y += 2) { gfx_rect(106, y, 1, 1, C_WHITE); gfx_rect(213, y, 1, 1, C_WHITE); }
        for (int x = 0; x < SCREEN_W; x += 2) { gfx_rect(x, 61, 1, 1, C_WHITE); gfx_rect(x, 122, 1, 1, C_WHITE); }
    }
    // top: back, what's happening, settings
    gfx_circle(16, 16, 13, HEX(0x000000));
    gfx_triangle(20, 9, 20, 23, 10, 16, C_WHITE);
    draw_gear(SCREEN_W - 16, 16, C_WHITE);
    // (the flash and microphone buttons: next to the shutter, see below)
    char t[64], tt[24];
    if (recording)
    {
        fmt_time(tt, sizeof(tt), rec->ms);
        if (rec->mode == LKR_TIMELAPSE)
        {
            int left = tl_ms[set_val[S_TL]] - (int)(rec->ms % tl_ms[set_val[S_TL]]);
            snprintf(t, sizeof(t), "%s  %lu pics  next %ds", tt, (unsigned long)rec->frames, (left + 999) / 1000);
        }
        else snprintf(t, sizeof(t), "%s  %lu KB", tt, (unsigned long)(rec->bytes / 1024));
        int w = gfx_text_width(t, F_BOLD_S) + 30;
        gfx_round_rect(SCREEN_W / 2 - w / 2, 5, w, 22, 11, HEX(0x000000));
        if (blink) gfx_circle(SCREEN_W / 2 - w / 2 + 12, 16, 5, C_RED);
        gfx_text(SCREEN_W / 2 - w / 2 + 22, 9, t, F_BOLD_S, C_WHITE, 0);
    }
    else if (fi)
    {
        snprintf(t, sizeof(t), "%s  %.0f fps", mode_name[mode], fi->fps10 / 10.0);
        int w = gfx_text_width(t, F_BOLD_S) + 20;
        gfx_round_rect(SCREEN_W / 2 - w / 2, 5, w, 22, 11, HEX(0x000000));
        gfx_text_center(SCREEN_W / 2, 9, t, F_BOLD_S, C_YELLOW);
    }
    // bottom: the modes and the shutter
    gfx_rect(0, 184, SCREEN_W, 56, HEX(0x000000));
    for (int m = 0; m < M_COUNT; m++)
    {
        if (recording && m != mode) continue;
        bool cur = m == mode;
        int x = mode_x[m];
        if (cur) { gfx_text_center(x, 187, mode_name[m], F_BOLD_S, C_YELLOW); }
        else gfx_text_center(x, 187, mode_name[m], F_BOLD_S, C_MUTED);
    }
    draw_shutter(recording, blink);
    side_buttons(recording);
    // a hint left and right of the shutter
    const char *l = "", *r = "";
    char lb[40] = "";
    if (mode == M_PHOTO) { l = psize_txt[set_val[S_PSIZE]]; r = set_val[S_TIMER] ? "self-timer" : ""; }
    else if (mode == M_TIMELAPSE) { snprintf(lb, sizeof(lb), "%s", tl_txt[set_val[S_TL]]); r = "plays fast"; }
    else if (mode == M_SLOWMO) { l = "~28 fps"; r = "plays 3x slower"; }
    else { l = "320x240"; r = HAVE_MIC && set_val[S_MIC] ? "with sound" : "no sound"; }
    if (*lb) { gfx_text_center(43, 204, "every", F_SMALL, C_MUTED); gfx_text_center(43, 218, lb, F_SMALL, C_MUTED); }   // (two lines)
    else gfx_text_center(42, 209, l, F_SMALL, C_MUTED);
    gfx_text_center(278, 209, r, F_SMALL, C_MUTED);
    if (!*lb && effect_txt[set_val[S_EFFECT]] && set_val[S_EFFECT])
        gfx_text_center(42, 223, effect_txt[set_val[S_EFFECT]], F_SMALL, C_PURPLE);
    if (!have_pic) gfx_text_center(SCREEN_W / 2, 90, "waiting for the camera...", F_NORMAL, C_MUTED);
    if (now < toast_until)
    {
        int w = gfx_text_width(toast, F_BOLD_S) + 24;
        gfx_round_rect(SCREEN_W / 2 - w / 2, 150, w, 26, 13, HEX(0x000000));
        gfx_text_center(SCREEN_W / 2, 156, toast, F_BOLD_S, toast_col);
    }
}

// ------------------------------------------------------------------ settings screen

#define ROW_H 17
static void settings_screen(void)
{
    int sel = 0;
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        gfx_clear(C_BG);
        gfx_rect(0, 0, SCREEN_W, 24, C_HEADER);
        gfx_triangle(16, 5, 16, 19, 6, 12, C_WHITE);
        gfx_text(26, 4, "CAMERA SETTINGS", F_BOLD, C_ACCENT, 0);
        gfx_text(SCREEN_W - 8 - gfx_text_width("< > change", F_SMALL), 6, "< > change", F_SMALL, C_DIM, 0);
        for (int i = 0; i < S_COUNT; i++)
        {
            int y = 25 + i * ROW_H;
            bool hl = i == sel;
            if (hl) gfx_round_rect(4, y, SCREEN_W - 8, ROW_H, 6, C_CARD2);
            const char *n = set_name[i];
            if (i == S_TL) n = "Time-lapse every";
            gfx_text(12, y + 1, n, F_SMALL, hl ? C_WHITE : C_MUTED, 0);
            char v[40];
            value_text(i, v, sizeof(v));
            int vw = gfx_text_width(v, F_BOLD_S);
            int vx = SCREEN_W - 26 - vw;
            gfx_text(vx, y + 2, v, F_BOLD_S, hl ? C_YELLOW : C_WHITE, 0);
            if (hl)
            {
                gfx_triangle(vx - 6, y + 4, vx - 6, y + 14, vx - 12, y + 9, C_ACCENT);
                gfx_triangle(SCREEN_W - 18, y + 4, SCREEN_W - 18, y + 14, SCREEN_W - 12, y + 9, C_ACCENT);
            }
        }
        lcd_flush();

        int change = 0;
        input_event_t ev = game_input();
        if (ev == EV_STOP || ev == EV_SELECT_LONG || ev == EV_OPTION || ev == EV_EXIT) break;
        if (ev == EV_UP) sel = (sel + S_COUNT - 1) % S_COUNT;
        if (ev == EV_DOWN) sel = (sel + 1) % S_COUNT;
        if (ev == EV_LEFT) change = -1;
        if (ev == EV_RIGHT || ev == EV_SELECT) change = 1;
        if (touch_tap(&tx, &ty))
        {
            if (ty < 24 && tx < 80) break;
            int row = (ty - 25) / ROW_H;
            if (ty >= 25 && row >= 0 && row < S_COUNT)
            {
                if (row != sel) sel = row;
                else change = tx < SCREEN_W / 2 ? -1 : 1;
            }
        }
        if (change)
        {
            int v = set_val[sel] + change;
            if (v > set_max[sel]) v = set_min[sel];
            if (v < set_min[sel]) v = set_max[sel];
            set_val[sel] = v;
            score_save(set_key[sel], v);
            apply(sel);
            sfx_tone(900 + v * 60, 25);
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

// ------------------------------------------------------------------ no camera board

static bool wait_for_board(void)
{
    while (1)
    {
        if (link_ping(NULL)) return true;
        gfx_clear(C_BG);
        gfx_rect(0, 0, SCREEN_W, 24, C_HEADER);
        gfx_text(10, 4, "CAMERA", F_BOLD, C_ACCENT, 0);
        gfx_text_center(SCREEN_W / 2, 40, "The camera board doesn't answer", F_BOLD, C_ORANGE);
        gfx_text_center(SCREEN_W / 2, 66, "Check the 5 wires (main ESP -> ESP-CAM):", F_SMALL, C_WHITE);
#if CONFIG_IDF_TARGET_ESP32P4
        static const char *w[] = {"GPIO 2  ->  GPIO 21", "GPIO 3  ->  GPIO 47", "5V      ->  5V", "GND     ->  GND", ""};
#else
        static const char *w[] = {"GPIO 8  ->  GPIO 14", "GPIO 15 ->  GPIO 21", "GPIO 46 ->  GPIO 47", "GPIO 18 ->  GPIO 1", "GND     ->  GND"};
#endif
        for (int i = 0; i < 5; i++) gfx_text_center(SCREEN_W / 2, 88 + i * 18, w[i], F_SMALL, C_MUTED);
        gfx_text_center(SCREEN_W / 2, 190, "and that the ESP-CAM has power (USB).", F_SMALL, C_WHITE);
        gfx_text_center(SCREEN_W / 2, 220, "B = back", F_SMALL, C_DIM);
        lcd_flush();
        for (int i = 0; i < 50; i++)
        {
            input_event_t ev = game_input();
            int tx, ty;
            if (ev == EV_STOP || ev == EV_EXIT || touch_tap(&tx, &ty)) return false;
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
}

// ------------------------------------------------------------------ the app

static void show_frame_now(const lk_rec_t *rec, const lk_frame_t *fi, bool have)
{
    uint16_t *fb = lcd_framebuffer();
    if (have) memcpy(fb, pic, SCREEN_W * SCREEN_H * 2);
    else gfx_clear(HEX(0x101418));
    draw_overlay(rec, fi, have);
    lcd_flush();
}

static void take_photo(lk_rec_t *rec, lk_frame_t *fi, bool have)
{
    // self-timer: count down over the live picture
    int secs = timer_s[set_val[S_TIMER]];
    uint32_t num = 0;
    for (int s = secs; s > 0; s--)
    {
        int64_t until = millis() + 1000;
        sfx_tone(s <= 1 ? 1400 : 1000, 60);
        while (millis() < until)
        {
            int n = link_cam_frame(jpg, JPG_MAX, &num, fi);
            if (n > 0 && decode(n)) have = true;
            uint16_t *fb = lcd_framebuffer();
            if (have) memcpy(fb, pic, SCREEN_W * SCREEN_H * 2);
            char b[8];
            snprintf(b, sizeof(b), "%d", s);
            gfx_circle(SCREEN_W / 2, 95, 40, HEX(0x000000));
            gfx_text_big(SCREEN_W / 2 - gfx_text_width(b, F_BOLD) * 2, 70, b, F_BOLD, C_YELLOW, 4);
            lcd_flush();
            if (game_input() == EV_STOP) { say("Self-timer stopped", C_ORANGE, 1500); return; }
        }
    }
    // click! a white flash, then the camera board takes the big photo
    sfx_play((const int[]){2600, 12, 900, 30, 0});
    gfx_clear(C_WHITE);
    lcd_flush();
    vTaskDelay(pdMS_TO_TICKS(70));
    uint16_t *fb = lcd_framebuffer();
    if (have) memcpy(fb, pic, SCREEN_W * SCREEN_H * 2);
    gfx_round_rect(SCREEN_W / 2 - 70, 90, 140, 30, 15, HEX(0x000000));
    gfx_text_center(SCREEN_W / 2, 97, "Saving photo...", F_BOLD_S, C_WHITE);
    lcd_flush();
    char path[96];
    if (link_photo_size(psize_lk[set_val[S_PSIZE]], path, sizeof(path)))
    {
        const char *name = strrchr(path, '/');
        char t[64];
        snprintf(t, sizeof(t), "Saved %s", name ? name + 1 : path);
        say(t, C_GREEN, 2200);
        sfx_tone(1600, 40);
    }
    else
    {
        say("Photo failed (SD card?)", C_RED, 2500);
        sfx_tone(220, 200);
    }
}

void app_camera(void)
{
    sd_mount();   // starts the link to the camera board
    if (!wait_for_board()) return;
    topbar_suppress(true);   // full screen camera: no top bar over the buttons
    pic = jpeg_calloc_align(SCREEN_W * SCREEN_H * 2, 16);
    jpg = heap_caps_malloc(JPG_MAX, MALLOC_CAP_SPIRAM);
    jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
    cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_BE;   // the byte order the screen wants
    dec = NULL;
    if (!pic || !jpg || jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK)
    {
        ui_message("Not enough memory", "for the camera", C_RED);
        vTaskDelay(pdMS_TO_TICKS(2000));
        goto out;
    }
    for (int i = 0; i < S_COUNT; i++)
    {
        set_val[i] = score_load(set_key[i], set_def[i]);
        if (set_val[i] < set_min[i] || set_val[i] > set_max[i]) set_val[i] = set_def[i];
        apply(i);
    }
    mode = score_load("cam_mode", M_PHOTO);
    if (mode < 0 || mode >= M_COUNT) mode = M_PHOTO;

    uint32_t num = 0;
    lk_frame_t fi = {0};
    lk_rec_t rec = {0};
    link_rec_status(&rec);              // maybe it is still recording (time-lapse!)
    bool have = false;
    int fails = 0;
    int64_t next_status = 0;
    bool touching = false;
    int t0x = 0, t0y = 0, tlx = 0, tly = 0;
    toast_until = 0;
    while (1)
    {
        bool recording = rec.mode != LKR_NONE;
        if (!recording) micrec_stop();                // (it stopped by itself: the card is full)
        int action = 0;          // 1 shutter, 2 mode left, 3 mode right, 4 settings, 5 back, 10+m = pick mode m
        input_event_t ev = game_input();
        if (ev == EV_EXIT) { if (recording) { micrec_stop(); link_rec_stop(&rec); } break; }
        if (ev == EV_STOP) action = 5;
        if (ev == EV_SELECT) action = 1;
        if (ev == EV_LEFT) action = 2;
        if (ev == EV_RIGHT) action = 3;
        if (ev == EV_SELECT_LONG || ev == EV_OPTION) action = 4;

        for (int c; (c = pad_char());) { if (c == '1') action = 6; if (c == '3') action = 7; }
        micrec_poll();                                // (the sound of a running video goes to the card)

        // touch: tap or swipe
        int tx, ty;
        bool down = touch_enabled() && touch_read(&tx, &ty);
        if (down) { if (!touching) { touching = true; t0x = tx; t0y = ty; } tlx = tx; tly = ty; }
        else if (touching)
        {
            touching = false;
            int dx = tlx - t0x, dy = tly - t0y;
            if (abs(dx) > 60 && abs(dx) > abs(dy) * 2) action = dx < 0 ? 3 : 2;           // swipe
            else if (t0y < 34 && t0x < 40) action = 5;
            else if (t0y < 34 && t0x > SCREEN_W - 32) action = 4;
            else if (t0y > 198 && abs(t0x - SCREEN_W / 2) < 30) action = 1;
            else if (t0y > 198 && abs(t0x - SCREEN_W / 2 + SIDE_X) < 24) action = 6;
            else if (t0y > 198 && abs(t0x - SCREEN_W / 2 - SIDE_X) < 24) action = 7;
            else if (t0y >= 184 && t0y < 204)
            {
                for (int m = 0; m < M_COUNT; m++) if (abs(t0x - mode_x[m]) < 36) action = 10 + m;
            }
        }

        if (action == 5)
        {
            if (recording) { micrec_stop(); link_rec_stop(&rec); say("Stopped", C_ORANGE, 1200); rec.mode = LKR_NONE; }
            else break;
        }
        if (!recording && (action == 2 || action == 3 || action >= 10))
        {
            int m = action >= 10 ? action - 10 : (mode + (action == 3 ? 1 : M_COUNT - 1)) % M_COUNT;
            if (m != mode) { mode = m; score_save("cam_mode", mode); sfx_tone(700 + mode * 120, 25); }
        }
        if (action == 4 && !recording) { settings_screen(); have = false; num = 0; }
        if (action == 6)
        {
            set_val[S_FLASH] = (set_val[S_FLASH] + 1) % 3;
            score_save(set_key[S_FLASH], set_val[S_FLASH]);
            apply(S_FLASH);
            char t[40];
            snprintf(t, sizeof(t), "Flash: %s", flash_txt[set_val[S_FLASH]]);
            say(t, C_YELLOW, 1200);
            sfx_tone(1200, 25);
        }
        if (action == 7 && HAVE_MIC)
        {
            if (recording && mode == M_VIDEO) say("First stop the video", C_ORANGE, 1200);
            else
            {
                set_val[S_MIC] = !set_val[S_MIC];
                score_save(set_key[S_MIC], set_val[S_MIC]);
                say(set_val[S_MIC] ? "Microphone on (for videos)" : "Microphone off", C_WHITE, 1200);
                sfx_tone(set_val[S_MIC] ? 1200 : 700, 25);
            }
        }
        if (action == 1)
        {
            if (mode == M_PHOTO) take_photo(&rec, &fi, have);
            else if (!recording)
            {
                int lkm = mode == M_VIDEO ? LKR_VIDEO : mode == M_SLOWMO ? LKR_SLOWMO : LKR_TIMELAPSE;
                char path[96];
                sfx_play((const int[]){880, 50, 1320, 70, 0});
                if (mode == M_VIDEO && HAVE_MIC && set_val[S_MIC]) vTaskDelay(pdMS_TO_TICKS(180));   // (the beep isn't part of the film)
                if (link_rec_start(lkm, tl_ms[set_val[S_TL]], path, sizeof(path)))
                {
#if HAVE_MIC
                    char *dot = strrchr(path, '.');
                    if (mode == M_VIDEO && set_val[S_MIC] && dot)
                    {
                        strcpy(dot, ".wav");
                        if (!micrec_start(path)) say("No sound: the microphone doesn't answer", C_ORANGE, 2000);
                    }
#endif
                    link_rec_status(&rec);
                }
                else { say("Can't record (SD card?)", C_RED, 2500); sfx_tone(220, 200); }
            }
            else
            {
                lk_rec_t r;
                micrec_stop();
                if (link_rec_stop(&r))
                {
                    const char *name = strrchr(r.path, '/');
                    char t[64], tt[16];
                    fmt_time(tt, sizeof(tt), r.ms);
                    snprintf(t, sizeof(t), "Saved %s (%s)", name ? name + 1 : r.path, tt);
                    say(t, C_GREEN, 2500);
                }
                sfx_play((const int[]){1320, 50, 880, 70, 0});
                rec.mode = LKR_NONE;
            }
        }

        // the newest picture
        int n = link_cam_frame(jpg, JPG_MAX, &num, &fi);
        if (n < 0)
        {
            if (++fails > 25)
            {
                micrec_stop();
                if (!wait_for_board()) break;
                fails = 0;
            }
        }
        else fails = 0;
        bool fresh = n > 0 && decode(n);
        if (fresh) have = true;
        if (millis() >= next_status)
        {
            next_status = millis() + 400;
            link_rec_status(&rec);
        }
        if (fresh || !have || action || millis() < toast_until + 100) show_frame_now(&rec, &fi, have);
        else vTaskDelay(pdMS_TO_TICKS(4));
    }
out:
    micrec_stop();
    topbar_suppress(false);
    if (set_val[S_FLASH] == 2) link_cam_set(LKC_FLASH, 0);   // don't leave the flashlight on
    if (dec) jpeg_dec_close(dec);
    dec = NULL;
    if (pic) jpeg_free_align(pic);
    pic = NULL;
    free(jpg);
    jpg = NULL;
}
