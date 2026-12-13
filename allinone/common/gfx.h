// Drawing on the framebuffer, the same for every program: smooth shapes, smooth text and the "Glass" look.
//
// Glass: some colors are not a flat color but a material: the background (soft glowing colors), cards and bars
// (frosted glass over that background). gfx_materials() says which colors those are. Drawing with such a color always
// gives the same picture at the same place, so painting a piece of background over something wipes it out cleanly.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "font.h"
#include "lcd.h"

void gfx_clear(uint16_t color);
void gfx_rect(int x, int y, int w, int h, uint16_t color);
void gfx_round_rect(int x, int y, int w, int h, int r, uint16_t color);
void gfx_frame(int x, int y, int w, int h, int thickness, uint16_t color);
void gfx_triangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t color);
void gfx_circle(int cx, int cy, int r, uint16_t color);
void gfx_ring(int cx, int cy, int r, int thickness, uint16_t color);
void gfx_arc(int cx, int cy, int r, int thickness, int from_deg, int to_deg, uint16_t color);   // 0 = up, clockwise
void gfx_line(float x0, float y0, float x1, float y1, float thickness, uint16_t color);         // smooth, round ends

// Text: UTF-8 input. scale 1 or 2. Returns the x position after the text.
// max_w > 0 cuts long text with "..." so it fits.
int gfx_text(int x, int y, const char *text, const font_t *font, uint16_t color, int max_w);
int gfx_text_width(const char *text, const font_t *font);
void gfx_text_center(int cx, int y, const char *text, const font_t *font, uint16_t color);
void gfx_text_big(int x, int y, const char *text, const font_t *font, uint16_t color, int scale);

// see-through and pictures
uint16_t gfx_mix(uint16_t a, uint16_t b, int t);                          // t = 0 (a) .. 256 (b)
void gfx_shade(int x, int y, int w, int h, int keep);                     // darken what is there (keep 0..256)
void gfx_shade_fade(int x, int y, int w, int h, int keep_top, int keep_bottom);
void gfx_tint(int x, int y, int w, int h, uint16_t color, int t);         // mix a color over what is there (t 0..256)
void gfx_blit(int x, int y, int w, int h, const uint16_t *src, int corner, uint16_t bg);   // a picture, rounded corners

// the Glass look
void gfx_glow(unsigned rgb);                          // the glow color of the background (0xRRGGBB): every app its own
void gfx_bar(int h, uint16_t color);                  // the title bar at the top (color = its glowing line)
void gfx_line_glow(int y, uint16_t color);            // only that line: bright on the left, fading to the right
void gfx_button(int x, int y, int w, int h, const char *text, bool chosen, uint16_t accent);   // the standard button
void gfx_popup(int x, int y, int w, int h, uint16_t accent);                                   // a window over the rest
