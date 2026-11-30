#pragma once
#include <stdint.h>
#include <stddef.h>

// Bitmap font format from retro-go's font_converter.py
typedef struct __attribute__((packed))
{
    uint16_t code;
    uint8_t yOffset;
    uint8_t width;
    uint8_t height;
    uint8_t xOffset;
    uint8_t xDelta;
    uint8_t data[];
} font_glyph_t;

typedef struct
{
    char name[16];
    uint8_t type;
    uint8_t width;
    uint8_t height;
    size_t chars;
    uint8_t data[];
} font_t;

extern const font_t font_DejaVu12;
extern const font_t font_DejaVu15;
extern const font_t font_VeraBold11;
extern const font_t font_VeraBold14;
