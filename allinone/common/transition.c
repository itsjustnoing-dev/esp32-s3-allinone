// Smooth animations between programs (see transition.h). Every program has the same lcd.h / gfx.h.
#include "transition.h"
#include "lcd.h"
#include "gfx.h"
#undef SCREEN_W
#undef SCREEN_H
#define SCREEN_W lcd_width()
#define SCREEN_H lcd_height()
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"

extern const font_t font_VeraBold14, font_DejaVu12;

// the screen pixels are RGB565 with the bytes swapped (SPI order)
static inline uint16_t scale_px(uint16_t p, int k256)
{
    uint16_t v = (uint16_t)((p >> 8) | (p << 8));
    int r = (v >> 11) * k256 >> 8, g = ((v >> 5) & 63) * k256 >> 8, b = (v & 31) * k256 >> 8;
    v = (uint16_t)(r << 11 | g << 5 | b);
    return (uint16_t)((v >> 8) | (v << 8));
}

static void scaled_copy(uint16_t *dst, const uint16_t *src, int k256)
{
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) dst[i] = scale_px(src[i], k256);
}

static void house(int cx, int cy, uint16_t c, uint16_t bg)
{
    gfx_triangle(cx - 16, cy - 2, cx + 16, cy - 2, cx, cy - 16, c);
    gfx_rect(cx - 11, cy - 2, 22, 16, c);
    gfx_rect(cx - 4, cy + 4, 8, 10, bg);
}

void trans_home(void)
{
    uint16_t *fb = lcd_framebuffer();
    uint16_t *copy = heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    if (!fb) return;
    if (copy) memcpy(copy, fb, SCREEN_W * SCREEN_H * 2);
    uint16_t card = HEX(0x1B2433), acc = HEX(0x39D6C2);
    for (int step = 1; step <= 6; step++)
    {
        if (copy) scaled_copy(fb, copy, 256 - step * 30);   // the app gets darker...
        else gfx_clear(HEX(0x000000));
        int w = 40 + step * 14, h = 30 + step * 10;            // ...and the home card zooms in
        gfx_round_rect(SCREEN_W / 2 - w / 2, SCREEN_H / 2 - h / 2, w, h, 14, card);
        if (step >= 4)
        {
            house(SCREEN_W / 2, SCREEN_H / 2 - 6, acc, card);
            if (step == 6) gfx_text_center(SCREEN_W / 2, SCREEN_H / 2 + 14, "Home", &font_VeraBold14, HEX(0xFFFFFF));
        }
        lcd_flush();
    }
    // three dots while the chip restarts
    for (int i = 0; i < 3; i++) gfx_circle(SCREEN_W / 2 - 10 + i * 10, SCREEN_H / 2 + 38, 2, i == 1 ? acc : HEX(0x6C7A8E));
    lcd_flush();
    free(copy);
}

void trans_launch(const char *name, uint32_t rgb, void (*glyph)(int cx, int cy))
{
    uint16_t c = HEX(rgb);
    for (int step = 1; step <= 7; step++)
    {
        int w = 50 + (SCREEN_W - 50) * step / 7, h = 48 + (SCREEN_H - 48) * step / 7;
        int r = 14 - step;
        gfx_round_rect(SCREEN_W / 2 - w / 2, SCREEN_H / 2 - h / 2, w, h, r < 2 ? 2 : r, c);
        if (glyph) glyph(SCREEN_W / 2, SCREEN_H / 2 - 16);
        lcd_flush();
    }
    gfx_clear(c);
    if (glyph) glyph(SCREEN_W / 2, SCREEN_H / 2 - 22);
    gfx_text_center(SCREEN_W / 2, SCREEN_H / 2 + 8, name, &font_VeraBold14, HEX(0xFFFFFF));
    for (int i = 0; i < 3; i++) gfx_circle(SCREEN_W / 2 - 10 + i * 10, SCREEN_H / 2 + 36, 2, HEX(0xFFFFFF));
    lcd_flush();
}

void trans_fade_in(void)
{
    uint16_t *fb = lcd_framebuffer();
    uint16_t *copy = heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    if (!fb || !copy) { lcd_flush(); free(copy); return; }
    memcpy(copy, fb, SCREEN_W * SCREEN_H * 2);
    for (int step = 1; step <= 5; step++)
    {
        scaled_copy(fb, copy, step * 256 / 6);
        lcd_flush();
    }
    memcpy(fb, copy, SCREEN_W * SCREEN_H * 2);
    lcd_flush();
    free(copy);
}
