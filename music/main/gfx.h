#pragma once
#include <stdint.h>
#include "font.h"
#include "lcd.h"

void gfx_clear(uint16_t color);
void gfx_rect(int x, int y, int w, int h, uint16_t color);
void gfx_round_rect(int x, int y, int w, int h, int r, uint16_t color);
void gfx_frame(int x, int y, int w, int h, int thickness, uint16_t color);
void gfx_triangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t color);
void gfx_circle(int cx, int cy, int r, uint16_t color);

// Text: UTF-8 input. scale 1 or 2. Returns the x position after the text.
// max_w > 0 cuts long text with "..." so it fits.
int gfx_text(int x, int y, const char *text, const font_t *font, uint16_t color, int max_w);
int gfx_text_width(const char *text, const font_t *font);
void gfx_text_center(int cx, int y, const char *text, const font_t *font, uint16_t color);
void gfx_text_big(int x, int y, const char *text, const font_t *font, uint16_t color, int scale);
