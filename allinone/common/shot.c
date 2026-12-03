// Screenshots: see shot.h
#include "shot.h"
#include "png_out.h"
#include "gfx.h"
#include "topbar.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define HOLD_MS 800     // how long both buttons are held before the picture is taken
#define LATE_MS 120     // a single press waits this long (the other button may still come)
#define DIR "/sd/pictures/screenshots"

__attribute__((weak)) bool shot_sd(void) { return true; }

static int pending;              // a single press that waits: 1 MENU, 2 MODE
static int64_t pending_at;
static bool prev_menu, prev_mode;
static bool combo, taken;
static int64_t combo_at;

bool shot_combo_active(void) { return combo; }

int shot_pair(int64_t now, bool menu, bool mode)
{
    int out = 0;
    if (menu && mode)
    {
        if (!combo) { combo = true; taken = false; combo_at = now; pending = 0; }
        if (!taken && now - combo_at >= HOLD_MS) { taken = true; shot_take(); }
    }
    else if (combo)
    {
        if (!menu && !mode) combo = false;   // wait until both are let go
    }
    else
    {
        if (menu && !prev_menu) { pending = 1; pending_at = now; }
        if (mode && !prev_mode) { pending = 2; pending_at = now; }
        if (pending && (now - pending_at >= LATE_MS || (pending == 1 && !menu) || (pending == 2 && !mode)))
        {
            out = pending;
            pending = 0;
        }
    }
    prev_menu = menu;
    prev_mode = mode;
    return out;
}

static void pill(const char *line1, const char *line2, uint16_t col)
{
    int W = lcd_width(), H = lcd_height();
    int w = 220 < W - 20 ? 220 : W - 20, h = line2 ? 40 : 26;
    int x = (W - w) / 2, y = H - h - 14;
    gfx_round_rect(x - 2, y - 2, w + 4, h + 4, 14, HEX(0xFFFFFF));
    gfx_round_rect(x, y, w, h, 12, HEX(0x101826));
    gfx_text_center(W / 2, y + 5, line1, &font_VeraBold11, col);
    if (line2) gfx_text_center(W / 2, y + 21, line2, &font_DejaVu12, HEX(0xB8C6D8));
}

bool shot_take(void)
{
    int W = lcd_width(), H = lcd_height();
    uint16_t *fb = lcd_framebuffer();
    size_t n = (size_t)W * H;
    uint16_t *copy = heap_caps_malloc(n * 2, MALLOC_CAP_SPIRAM);
    if (!copy) return false;
    memcpy(copy, fb, n * 2);

    // the flash
    for (size_t i = 0; i < n; i++) fb[i] = 0xFFFF;
    lcd_flush();
    topbar_beep();
    vTaskDelay(pdMS_TO_TICKS(60));
    memcpy(fb, copy, n * 2);
    lcd_flush();

    char path[64] = "";
    bool ok = shot_sd();
    if (ok)
    {
        mkdir("/sd/pictures", 0775);
        mkdir(DIR, 0775);
        ok = png_next_name(DIR, "shot", path, sizeof(path)) && png_write565(path, copy, W, H, W, 1);
    }
    ESP_LOGI("shot", "screenshot %s: %s", ok ? "saved" : "FAILED", path);

    const char *name = strrchr(path, '/');
    pill(ok ? "Screenshot saved" : "No screenshot: no SD card?", ok && name ? name + 1 : NULL,
         ok ? HEX(0x55DB9A) : HEX(0xFF6868));
    lcd_flush();
    vTaskDelay(pdMS_TO_TICKS(900));
    memcpy(fb, copy, n * 2);
    lcd_flush();
    free(copy);
    return ok;
}
