// Our logo: see logo.h
#include "logo.h"
#include "station.h"
#include <string.h>
#include <stdlib.h>
#include "esp_heap_caps.h"

static const unsigned SQ[4] = {0x3A8EE6, 0xFF5C5C, 0xFFB020, 0x34B86A};       // blue, red, yellow, green
static const unsigned LETTER[6] = {0x3A8EE6, 0xFF5C5C, 0xFFB020, 0x3A8EE6, 0x34B86A, 0xFF5C5C};

void logo_mark(int cx, int cy, int size)
{
    int gap = size > 6 ? 2 : 1, r = size / 3;
    int x0 = cx - size - gap / 2, y0 = cy - size - gap / 2;
    for (int i = 0; i < 4; i++)
        gfx_round_rect(x0 + (i % 2) * (size + gap), y0 + (i / 2) * (size + gap), size, size, r, HEX(SQ[i]));
}

// screen pixels are RGB565 with the bytes swapped
static inline void unpack(uint16_t p, int *r, int *g, int *b)
{
    p = (uint16_t)(p >> 8 | p << 8);
    *r = (p >> 11) << 3;
    *g = ((p >> 5) & 63) << 2;
    *b = (p & 31) << 3;
}

// draw text, then grow it 2x with smoothing (the fonts are small; a plain 2x looks blocky)
static int text_2x(int x, int y, const char *s, const font_t *f, uint16_t col, uint16_t bg)
{
    int w = gfx_text_width(s, f), h = f->height;
    if (w <= 0 || x + 2 * w > SCREEN_W || y + 2 * h > SCREEN_H) return x;
    uint16_t *fb = lcd_framebuffer();
    gfx_rect(x, y, w + 1, h + 1, bg);
    gfx_text(x, y, s, f, col, 0);
    uint16_t *src = heap_caps_malloc((w + 1) * (h + 1) * 2, MALLOC_CAP_SPIRAM);
    if (!src) return x + w;
    for (int r = 0; r <= h; r++) memcpy(src + r * (w + 1), fb + (y + r) * SCREEN_W + x, (w + 1) * 2);
    for (int dy = 0; dy < 2 * h; dy++)
        for (int dx = 0; dx < 2 * w; dx++)
        {
            // the middle of this new pixel, in the small picture
            int fx = dx * 128 - 64, fy = dy * 128 - 64;   // (1/256 steps)
            if (fx < 0) fx = 0;
            if (fy < 0) fy = 0;
            int sx = fx >> 8, sy = fy >> 8, ax = fx & 255, ay = fy & 255;
            int rr = 0, gg = 0, bb = 0;
            for (int k = 0; k < 4; k++)
            {
                int px = sx + (k & 1), py = sy + (k >> 1);
                if (px > w) px = w;
                if (py > h) py = h;
                int wt = ((k & 1) ? ax : 256 - ax) * ((k >> 1) ? ay : 256 - ay);
                int r, g, b;
                unpack(src[py * (w + 1) + px], &r, &g, &b);
                rr += r * wt; gg += g * wt; bb += b * wt;
            }
            fb[(y + dy) * SCREEN_W + x + dx] = RGB(rr >> 16, gg >> 16, bb >> 16);
        }
    free(src);
    return x + 2 * w;
}

void logo_draw(int cx, int top, bool big)
{
    const char *word = "Sparky";
    const font_t *f = F_BOLD;
    int k = big ? 2 : 1;
    int mark = big ? 11 : 6;
    int ww = gfx_text_width(word, f) * k + 2;   // (letters are drawn one by one: a little extra room)
    int total = mark * 2 + 2 + 8 + ww;
    int x = cx - total / 2;
    int h = f->height * k;
    logo_mark(x + mark + 1, top + h / 2 + 1, mark);
    x += mark * 2 + 2 + 8;
    char one[2] = {0, 0};
    for (int i = 0; word[i]; i++)
    {
        one[0] = word[i];
        uint16_t c = HEX(th.light ? theme_mix(LETTER[i], 0x000000, 30) : LETTER[i]);
        if (big) x = text_2x(x, top, one, f, c, C_BG);
        else x = gfx_text(x, top, one, f, c, 0);
    }
}
