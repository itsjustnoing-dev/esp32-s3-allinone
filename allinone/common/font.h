#pragma once
#include <stdint.h>
#include <stddef.h>

// The letters of every program: made by fonts/make_fonts.py (smooth: 16 shades per pixel)
typedef struct __attribute__((packed))
{
    uint16_t code;
    uint8_t yOffset;
    uint8_t width;
    uint8_t height;
    int8_t xOffset;
    uint8_t xDelta;
    uint8_t data[];      // 4 bits per pixel, no gaps between the rows
} font_glyph_t;

typedef struct
{
    char name[16];
    uint8_t type;        // 4 = 4 bits per pixel
    uint8_t width;
    uint8_t height;
    size_t chars;
    uint8_t data[];
} font_t;

extern const font_t font_small;    // small text
extern const font_t font_normal;   // normal text
extern const font_t font_bold_s;   // small, bold
extern const font_t font_bold;     // titles
extern const font_t font_bold_x2; // font_bold, 2x and 3x as big (gfx_text_big uses them by itself)
extern const font_t font_bold_x3;
