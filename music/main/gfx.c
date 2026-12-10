// Simple drawing on the framebuffer: rectangles, rounded boxes, triangles, text.
#include "gfx.h"
#include "board.h"
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include "emoji.h"

#define FB lcd_framebuffer()
#define FB_W lcd_w
#define FB_H lcd_h
extern int lcd_w, lcd_h;   // the screen size right now (320 x 240, or 240 x 320 when it stands tall)

static inline void px(int x, int y, uint16_t c)
{
    if ((unsigned)x < lcd_w && (unsigned)y < lcd_h)
        FB[y * lcd_w + x] = c;
}

static inline void hline(int x0, int x1, int y, uint16_t c)
{
    if ((unsigned)y >= lcd_h) return;
    if (x0 < 0) x0 = 0;
    if (x1 > lcd_w - 1) x1 = lcd_w - 1;
    uint16_t *p = FB + y * lcd_w;
    for (int x = x0; x <= x1; x++)
        p[x] = c;
}

void gfx_clear(uint16_t color)
{
    uint16_t *p = FB;
    for (int i = 0; i < lcd_w * lcd_h; i++)
        p[i] = color;
}

void gfx_rect(int x, int y, int w, int h, uint16_t color)
{
    for (int yy = y; yy < y + h; yy++)
        hline(x, x + w - 1, yy, color);
}

void gfx_round_rect(int x, int y, int w, int h, int r, uint16_t color)
{
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    for (int yy = 0; yy < h; yy++)
    {
        int inset = 0;
        int dy = (yy < r) ? (r - yy) : (yy >= h - r) ? (yy - (h - r - 1)) : 0;
        if (dy)
        {
            // inset so that (r-inset)^2 + dy^2 <= r^2
            while (inset < r && (r - inset) * (r - inset) + dy * dy > r * r + r)
                inset++;
        }
        hline(x + inset, x + w - 1 - inset, y + yy, color);
    }
}

void gfx_frame(int x, int y, int w, int h, int t, uint16_t color)
{
    gfx_rect(x, y, w, t, color);
    gfx_rect(x, y + h - t, w, t, color);
    gfx_rect(x, y, t, h, color);
    gfx_rect(x + w - t, y, t, h, color);
}

void gfx_circle(int cx, int cy, int r, uint16_t color)
{
    for (int dy = -r; dy <= r; dy++)
    {
        int dx = 0;
        while ((dx + 1) * (dx + 1) + dy * dy <= r * r)
            dx++;
        hline(cx - dx, cx + dx, cy + dy, color);
    }
}

void gfx_triangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t color)
{
    // sort by y
    int t;
#define SWP(a, b) (t = a, a = b, b = t)
    if (y0 > y1) { SWP(y0, y1); SWP(x0, x1); }
    if (y1 > y2) { SWP(y1, y2); SWP(x1, x2); }
    if (y0 > y1) { SWP(y0, y1); SWP(x0, x1); }
#undef SWP
    if (y2 == y0) return;
    for (int y = y0; y <= y2; y++)
    {
        int xa = x0 + (x2 - x0) * (y - y0) / (y2 - y0);
        int xb;
        if (y < y1 || y1 == y2)
            xb = (y1 == y0) ? x1 : x0 + (x1 - x0) * (y - y0) / (y1 - y0);
        else
            xb = x1 + (x2 - x1) * (y - y1) / (y2 - y1);
        if (xa > xb) { t = xa; xa = xb; xb = t; }
        hline(xa, xb, y, color);
    }
}

// ---------------------------------------------------------------- text (UTF-8, with emoji: see emoji.h)

// characters that take no room at all (invisible marks some texts carry)
#define ZERO_WIDTH(c) ((c) == 0x200B || (c) == 0x200C || (c) == 0x200E || (c) == 0x200F || (c) == 0x2060 || (c) == 0xFEFF)

static const font_glyph_t *find_glyph(const font_t *font, uint32_t c)
{
    if (c > 0xFFFF) return NULL;
    const uint8_t *ptr = font->data;
    const font_glyph_t *g = (const font_glyph_t *)ptr;
    while (g->code)
    {
        if (g->code == c)
            return g;
        if (g->width)
            ptr += ((g->width * g->height - 1) / 8) + 1;
        ptr += sizeof(font_glyph_t);
        g = (const font_glyph_t *)ptr;
    }
    return NULL;
}

static int emoji_size(const font_t *font) { return font->height - 2; }

// what to draw for c: a letter of the font, an emoji picture (*emoji = true), or nothing (= a little box)
static const font_glyph_t *look_up(const font_t *font, uint32_t *c, bool *emoji)
{
    *emoji = false;
    const font_glyph_t *g = find_glyph(font, *c);
    if (g) return g;
    uint32_t p = emo_plain(*c);
    if (p && (g = find_glyph(font, p))) { *c = p; return g; }
    if (emo_is(*c)) *emoji = true;
    return NULL;
}

static int glyph_advance(const font_t *font, uint32_t c)
{
    if (ZERO_WIDTH(c)) return 0;
    bool emoji;
    const font_glyph_t *g = look_up(font, &c, &emoji);
    if (emoji) return emoji_size(font) + 2;
    if (!g) return font->height / 2 + 2;
    return g->xDelta > g->width ? g->xDelta : g->width;
}

static int draw_glyph(int x, int y, const font_t *font, uint32_t c, uint16_t color, int scale)
{
    if (ZERO_WIDTH(c)) return 0;
    bool emoji;
    const font_glyph_t *g = look_up(font, &c, &emoji);
    if (emoji)
    {
        int s = emoji_size(font);
        emo_draw(FB, FB_W, FB_H, x + scale, y + scale, c, s * scale);
        return (s + 2) * scale;
    }
    if (!g)   // a character the fonts don't have (Chinese, Arabic...): a little box instead of "?"
    {
        int w = font->height / 2, h = font->height - 6;
        gfx_frame(x + scale, y + 3 * scale, w * scale, h * scale, 1, color);
        return (w + 2) * scale;
    }
    int xoff = g->xOffset < 0x80 ? g->xOffset : -(0xFF - g->xOffset);
    const uint8_t *data = g->data;
    int bit = 0;
    for (int gy = 0; gy < g->height; gy++)
        for (int gx = 0; gx < g->width; gx++, bit++)
            if (data[bit >> 3] & (0x80 >> (bit & 7)))
            {
                int px0 = x + (xoff + gx) * scale, py0 = y + (g->yOffset + gy) * scale;
                for (int sy = 0; sy < scale; sy++)
                    for (int sx = 0; sx < scale; sx++)
                        px(px0 + sx, py0 + sy, color);
            }
    return (g->xDelta > g->width ? g->xDelta : g->width) * scale;
}

int gfx_text_width(const char *text, const font_t *font)
{
    int w = 0;
    while (*text)
        w += glyph_advance(font, emo_next(&text));
    return w;
}

int gfx_text(int x, int y, const char *text, const font_t *font, uint16_t color, int max_w)
{
    int dots_w = glyph_advance(font, '.') * 3;
    bool cut = max_w > 0 && gfx_text_width(text, font) > max_w;
    int limit = x + max_w - (cut ? dots_w : 0);
    while (*text)
    {
        uint32_t c = emo_next(&text);
        if (cut && x + glyph_advance(font, c) > limit)
            break;
        x += draw_glyph(x, y, font, c, color, 1);
    }
    if (cut)
        for (int i = 0; i < 3; i++)
            x += draw_glyph(x, y, font, '.', color, 1);
    return x;
}

void gfx_text_center(int cx, int y, const char *text, const font_t *font, uint16_t color)
{
    gfx_text(cx - gfx_text_width(text, font) / 2, y, text, font, color, 0);
}

void gfx_text_big(int x, int y, const char *text, const font_t *font, uint16_t color, int scale)
{
    while (*text)
        x += draw_glyph(x, y, font, emo_next(&text), color, scale);
}

// ---- see-through and pictures (the modern look: dark glass over a video, picture previews)

// screen pixels are RGB565 with the 2 bytes swapped (see lcd.h)
static inline uint16_t unswap(uint16_t c) { return (uint16_t)((c >> 8) | (c << 8)); }

uint16_t gfx_mix(uint16_t a, uint16_t b, int t)
{
    if (t <= 0) return a;
    if (t >= 256) return b;
    uint16_t x = unswap(a), y = unswap(b);
    int r = ((x >> 11) * (256 - t) + (y >> 11) * t) >> 8;
    int g = (((x >> 5) & 63) * (256 - t) + ((y >> 5) & 63) * t) >> 8;
    int bl = ((x & 31) * (256 - t) + (y & 31) * t) >> 8;
    return unswap((uint16_t)((r << 11) | (g << 5) | bl));
}

void gfx_shade(int x, int y, int w, int h, int keep)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > lcd_w) w = lcd_w - x;
    if (y + h > lcd_h) h = lcd_h - y;
    if (w <= 0 || h <= 0) return;
    for (int yy = y; yy < y + h; yy++)
    {
        uint16_t *p = FB + yy * lcd_w + x;
        for (int i = 0; i < w; i++)
        {
            uint16_t c = unswap(p[i]);
            int r = ((c >> 11) * keep) >> 8, g = (((c >> 5) & 63) * keep) >> 8, b = ((c & 31) * keep) >> 8;
            p[i] = unswap((uint16_t)((r << 11) | (g << 5) | b));
        }
    }
}

void gfx_shade_fade(int x, int y, int w, int h, int keep_top, int keep_bottom)
{
    for (int i = 0; i < h; i++)
        gfx_shade(x, y + i, w, 1, keep_top + (keep_bottom - keep_top) * i / (h > 1 ? h - 1 : 1));
}

void gfx_blit(int x, int y, int w, int h, const uint16_t *src, int corner, uint16_t bg)
{
    for (int yy = 0; yy < h; yy++)
    {
        int sy = y + yy;
        if ((unsigned)sy >= (unsigned)lcd_h) continue;
        // rounded corners: leave the background there
        int inset = 0;
        if (corner)
        {
            int dy = yy < corner ? corner - yy : yy >= h - corner ? yy - (h - corner - 1) : 0;
            while (dy && inset < corner && (corner - inset) * (corner - inset) + dy * dy > corner * corner + corner) inset++;
        }
        for (int xx = 0; xx < w; xx++)
        {
            int sx = x + xx;
            if ((unsigned)sx >= (unsigned)lcd_w) continue;
            FB[sy * lcd_w + sx] = (xx < inset || xx >= w - inset) ? bg : src[yy * w + xx];
        }
    }
}
