// Photo Booth: the camera board's live picture with a fun filter. Click = 3, 2, 1... four photos in a row,
// then they are put together as a photo strip (2 x 2) and saved as PNG in /pictures/booth (the Media Player
// shows them). Left / right = filter: Normal, Comic, Old film, Pixel, Thermal, Neon, Pop art, Mirror, B&W.
#include "games.h"
#include "touch.h"
#include "ui.h"
#include "link.h"
#include "png_out.h"
#include "topbar.h"
#include "esp_jpeg_dec.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <sys/stat.h>
#include "esp_timer.h"
#include "esp_log.h"

#define W SCREEN_W
#define H SCREEN_H
#define JPG_MAX (96 * 1024)
enum { F_NORMAL_, F_COMIC, F_FILM, F_PIXEL, F_THERMAL, F_NEON, F_POP, F_MIRROR, F_BW, F_COUNT };
static const char *const FNAME[F_COUNT] = {"Normal", "Comic", "Old film", "Pixel", "Thermal", "Neon", "Pop art", "Mirror", "Black & white"};
static const unsigned FCOL[F_COUNT] = {0x39D6C2, 0xFFD23A, 0xC8A070, 0x5AC8FF, 0xFF6A3A, 0xFF4AE0, 0xFF3A8A, 0xA86AF0, 0xC0C0C0};

static uint16_t *pic, *view, *shots[4];
static uint8_t *jpg;
static jpeg_dec_handle_t dec;
static int filt;

// screen pixels are RGB565 with the two bytes swapped
static inline void unpack(uint16_t p, int *r, int *g, int *b)
{
    uint16_t v = (uint16_t)(p >> 8 | p << 8);
    *r = (v >> 8) & 0xF8; *g = (v >> 3) & 0xFC; *b = (v << 3) & 0xF8;
}
static inline uint16_t pack(int r, int g, int b)
{
    r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
    uint16_t v = (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
    return (uint16_t)(v >> 8 | v << 8);
}
static inline int luma(uint16_t p) { int r, g, b; unpack(p, &r, &g, &b); return (r * 77 + g * 150 + b * 29) >> 8; }

static void apply_filter(const uint16_t *in, uint16_t *out, int frame)
{
    switch (filt)
    {
    case F_NORMAL_: memcpy(out, in, W * H * 2); break;
    case F_COMIC:
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
            {
                uint16_t p = in[y * W + x];
                int l = luma(p), lr = x < W - 1 ? luma(in[y * W + x + 1]) : l, ld = y < H - 1 ? luma(in[(y + 1) * W + x]) : l;
                if (abs(l - lr) + abs(l - ld) > 48) { out[y * W + x] = pack(10, 10, 20); continue; }
                int r, g, b;
                unpack(p, &r, &g, &b);
                r = (r / 64) * 85; g = (g / 64) * 85; b = (b / 64) * 85;   // 4 shades per color
                out[y * W + x] = pack(r + 20, g + 20, b + 20);
            }
        break;
    case F_FILM:
    {
        int scratch = (frame * 37) % W;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
            {
                int l = luma(in[y * W + x]);
                int dx = x - W / 2, dy = y - H / 2, v = 255 - (dx * dx + dy * dy) / 180;   // dark corners
                if (v < 90) v = 90;
                l = l * v / 255 + ((x * 7 + y * 13 + frame * 31) % 23) - 11;          // grain
                if (x == scratch && (frame % 3)) l += 60;
                out[y * W + x] = pack(l + 30, l * 9 / 10 + 12, l * 7 / 10);
            }
        break;
    }
    case F_PIXEL:
        for (int y = 0; y < H; y += 8)
            for (int x = 0; x < W; x += 8)
            {
                int r, g, b;
                unpack(in[(y + 4) * W + x + 4], &r, &g, &b);
                uint16_t c = pack(r & 0xE0, g & 0xE0, b & 0xC0);
                for (int k = 0; k < 8; k++)
                    for (int j = 0; j < 8; j++) out[(y + k) * W + x + j] = (k == 7 || j == 7) ? pack((r & 0xE0) * 3 / 4, (g & 0xE0) * 3 / 4, (b & 0xC0) * 3 / 4) : c;
            }
        break;
    case F_THERMAL:
        for (int i = 0; i < W * H; i++)
        {
            int l = luma(in[i]);
            int r = l < 85 ? l * 2 : l < 170 ? 170 + (l - 85) : 255, g = l < 110 ? 0 : l < 200 ? (l - 110) * 2 : 180 + (l - 200), b = l < 60 ? 60 + l * 2 : l < 120 ? 180 - (l - 60) * 3 : (l > 220 ? (l - 220) * 6 : 0);
            out[i] = pack(r, g, b);
        }
        break;
    case F_NEON:
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
            {
                int l = luma(in[y * W + x]), lr = x < W - 1 ? luma(in[y * W + x + 1]) : l, ld = y < H - 1 ? luma(in[(y + 1) * W + x]) : l;
                int e = (abs(l - lr) + abs(l - ld)) * 3;
                if (e > 255) e = 255;
                int hue = (y + frame * 4) % 192;
                int r = hue < 64 ? 255 : hue < 128 ? 80 : 255, g = hue < 64 ? 60 : hue < 128 ? 255 : 80, b = hue < 64 ? 220 : hue < 128 ? 255 : 60;
                out[y * W + x] = pack(r * e / 255, g * e / 255, b * e / 255);
            }
        break;
    case F_POP:
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
            {
                int l = luma(in[y * W + x]);
                bool dot = ((x / 3 + y / 3) % 2) == 0;
                out[y * W + x] = l > 170 ? pack(255, 230, 60) : l > 95 ? (dot ? pack(255, 60, 140) : pack(255, 120, 180)) : pack(30, 40, 160);
            }
        break;
    case F_MIRROR:
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) out[y * W + x] = in[y * W + (x < W / 2 ? x : W - 1 - x)];
        break;
    case F_BW:
        for (int i = 0; i < W * H; i++)
        {
            int l = luma(in[i]);
            l = (l - 128) * 13 / 10 + 128;   // a bit more contrast
            out[i] = pack(l, l, l);
        }
        break;
    }
}

static bool decode(int len)
{
    jpeg_dec_io_t io = {.inbuf = jpg, .inbuf_len = len, .outbuf = (uint8_t *)pic};
    jpeg_dec_header_info_t hi;
    if (jpeg_dec_parse_header(dec, &io, &hi) != JPEG_ERR_OK || hi.width != W || hi.height != H) return false;
    return jpeg_dec_process(dec, &io) == JPEG_ERR_OK;
}

// the newest picture from the camera board, filtered (false = nothing new)
static bool grab(int frame)
{
    static uint32_t num;
    static int64_t t_link, t_dec, t_filt, last_log;
    static int frames, calls;
    lk_frame_t fi;
    int64_t t0 = esp_timer_get_time();
    int n = link_cam_frame(jpg, JPG_MAX, &num, &fi);
    int64_t t1 = esp_timer_get_time();
    bool ok = n > 0 && decode(n);
    int64_t t2 = esp_timer_get_time();
    if (ok) apply_filter(pic, view, frame);
    int64_t t3 = esp_timer_get_time();
    t_link += t1 - t0; t_dec += t2 - t1; t_filt += t3 - t2; calls++; frames += ok;
    if (t3 - last_log > 3000000)
    {
        ESP_LOGI("booth", "%d new pictures in %d tries, per try: link %d ms, decode %d ms, filter %d ms", frames, calls,
                 (int)(t_link / calls / 1000), (int)(t_dec / calls / 1000), (int)(t_filt / calls / 1000));
        t_link = t_dec = t_filt = 0; frames = calls = 0; last_log = t3;
    }
    return ok;
}

static void show_view(void) { memcpy(lcd_framebuffer(), view, W * H * 2); }

static void big_number(const char *t, uint16_t c)
{
    int w = gfx_text_width(t, F_BOLD) * 4;
    gfx_circle(W / 2, H / 2, 44, HEX(0x000000));
    gfx_circle(W / 2, H / 2, 40, c);
    gfx_text_big(W / 2 - w / 2, H / 2 - 30, t, F_BOLD, HEX(0x000000), 4);
}

static void overlay(int taken)
{
    uint16_t fc = HEX(FCOL[filt]);
    gfx_round_rect(6, 6, 110, 20, 10, HEX(0x0A1424));
    gfx_text(14, 8, "PHOTO BOOTH", F_BOLD_S, HEX(0xFF7EB6), 0);
    // filter chip with arrows
    int w = gfx_text_width(FNAME[filt], F_BOLD) + 50;
    gfx_round_rect(W / 2 - w / 2, H - 34, w, 26, 13, HEX(0x0A1424));
    gfx_triangle(W / 2 - w / 2 + 10, H - 21, W / 2 - w / 2 + 18, H - 28, W / 2 - w / 2 + 18, H - 14, fc);
    gfx_triangle(W / 2 + w / 2 - 10, H - 21, W / 2 + w / 2 - 18, H - 28, W / 2 + w / 2 - 18, H - 14, fc);
    gfx_text_center(W / 2, H - 31, FNAME[filt], F_BOLD, fc);
    if (taken < 0)
    {
        gfx_circle(W - 30, H - 30, 20, C_WHITE);
        gfx_circle(W - 30, H - 30, 16, HEX(0xFF3A5A));
        gfx_text(W - 108, 10, "Click = go!", F_BOLD_S, C_WHITE, 0);
    }
    for (int i = 0; i < 4 && taken >= 0; i++)
    {
        int x = W - 4 - (4 - i) * 34;
        gfx_rect(x, 6, 32, 24, i < taken ? C_WHITE : HEX(0x0A1424));
        if (i < taken)
            for (int y = 0; y < 22; y++)
                for (int k = 0; k < 30; k++) gfx_rect(x + 1 + k, 7 + y, 1, 1, shots[i][(y * 120 / 22) * 160 + k * 160 / 30]);
    }
}

// put the 4 photos together (2 x 2) on the screen and save it
static void collage(char *saved, int len)
{
    uint16_t *fb = lcd_framebuffer();
    uint16_t bg = HEX(FCOL[filt]);
    for (int i = 0; i < W * H; i++) fb[i] = bg;
    for (int s = 0; s < 4; s++)
    {
        int ox = s % 2 ? 163 : 7, oy = s / 2 ? 122 : 6;
        gfx_rect(ox - 2, oy - 2, 154, 116, C_WHITE);
        for (int y = 0; y < 112; y++)
            memcpy(fb + (oy + y) * W + ox, shots[s] + (y + 4) * 160 + 5, 150 * 2);
    }
    gfx_circle(W / 2, H / 2, 22, C_WHITE);
    gfx_circle(W / 2, H / 2, 19, bg);
    gfx_text_center(W / 2, H / 2 - 13, "ESP", F_BOLD_S, HEX(0x101828));
    gfx_text_center(W / 2, H / 2 - 1, "BOOTH", F_SMALL, HEX(0x101828));
    saved[0] = 0;
    mkdir("/sd/pictures", 0775);
    mkdir("/sd/pictures/booth", 0775);
    if (png_next_name("/sd/pictures/booth", "booth", saved, len)) png_write565(saved, fb, W, H, W, 1);
}

void app_booth(void)
{
    sd_mount();
    if (!link_ping(NULL))
    {
        ui_message("No camera board", "The Photo Booth needs the camera board.", C_ORANGE);
        vTaskDelay(pdMS_TO_TICKS(2500));
        return;
    }
    topbar_suppress(true);
    pic = jpeg_calloc_align(W * H * 2, 16);
    view = heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    jpg = heap_caps_malloc(JPG_MAX, MALLOC_CAP_SPIRAM);
    for (int i = 0; i < 4; i++) shots[i] = heap_caps_malloc(160 * 120 * 2, MALLOC_CAP_SPIRAM);
    jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
    cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_BE;
    dec = NULL;
    if (!pic || !view || !jpg || !shots[3] || jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK)
    {
        ui_message("Not enough memory", NULL, C_RED);
        vTaskDelay(pdMS_TO_TICKS(2000));
        goto out;
    }
    link_cam_set(LKC_EFFECT, 0);   // our own filters, the camera stays normal
    filt = score_load("booth_f", 0);
    if (filt < 0 || filt >= F_COUNT) filt = 0;
    memset(view, 0, W * H * 2);
    int frame = 0;
    while (1)
    {
        input_event_t ev = game_input();
        int tx, ty;
        bool tap = touch_tap(&tx, &ty);
        if (ev == EV_STOP || ev == EV_EXIT) break;
        if (ev == EV_LEFT || (tap && ty > H - 40 && tx < W / 2 - 20)) { filt = (filt + F_COUNT - 1) % F_COUNT; SFX_MOVE(); score_save("booth_f", filt); }
        else if (ev == EV_RIGHT || (tap && ty > H - 40 && tx > W / 2 + 20 && tx < W - 60)) { filt = (filt + 1) % F_COUNT; SFX_MOVE(); score_save("booth_f", filt); }
        else if (ev == EV_SELECT || (tap && tx >= W - 60 && ty >= H - 60))
        {
            // 4 photos: 3, 2, 1, flash!
            for (int s = 0; s < 4; s++)
            {
                for (int c = 3; c >= 1; c--)
                {
                    int64_t until = millis() + 650;
                    sfx_tone(c == 1 ? 990 : 660, 90);
                    while (millis() < until)
                    {
                        grab(frame++);
                        show_view();
                        overlay(s);
                        char t[4];
                        snprintf(t, sizeof(t), "%d", c);
                        big_number(t, HEX(FCOL[filt]));
                        lcd_flush();
                        vTaskDelay(pdMS_TO_TICKS(5));
                    }
                }
                grab(frame++);
                // keep it (half size), then a white flash
                for (int y = 0; y < 120; y++)
                    for (int x = 0; x < 160; x++) shots[s][y * 160 + x] = view[(y * 2) * W + x * 2];
                sfx_play((const int[]){1800, 30, 1200, 40, 0});
                for (int i = 0; i < W * H; i++) lcd_framebuffer()[i] = 0xFFFF;
                lcd_flush();
                vTaskDelay(pdMS_TO_TICKS(90));
                show_view();
                overlay(s + 1);
                lcd_flush();
                vTaskDelay(pdMS_TO_TICKS(500));
            }
            static char saved[64];
            ui_message("Making your photo strip...", NULL, HEX(FCOL[filt]));
            collage(saved, sizeof(saved));
            char line[64];
            snprintf(line, sizeof(line), saved[0] ? "Saved: pictures/booth/%s" : "Couldn't save (SD card?)", saved[0] ? strrchr(saved, '/') + 1 : "");
            gfx_round_rect(20, H - 30, W - 40, 24, 12, HEX(0x0A1424));
            gfx_text_center(W / 2, H - 27, line, F_BOLD_S, saved[0] ? C_GREEN : C_ORANGE);
            lcd_flush();
            sfx_play(SFX_WIN);
            // wait: click = again, B = back
            vTaskDelay(pdMS_TO_TICKS(600));
            while (1)
            {
                input_event_t e = game_input();
                if (e == EV_SELECT || touch_tap(&tx, &ty)) break;
                if (e == EV_STOP || e == EV_EXIT) goto out;
                vTaskDelay(pdMS_TO_TICKS(20));
            }
        }
        grab(frame++);
        show_view();
        overlay(-1);
        lcd_flush();
        vTaskDelay(pdMS_TO_TICKS(5));
    }
out:
    if (dec) jpeg_dec_close(dec);
    dec = NULL;
    if (pic) jpeg_free_align(pic);
    free(view); free(jpg);
    for (int i = 0; i < 4; i++) { free(shots[i]); shots[i] = NULL; }
    pic = view = NULL; jpg = NULL;
    topbar_suppress(false);
}
