// Save screen-format pictures (RGB565, bytes swapped) as PNG files.
#pragma once
#include <stdint.h>
#include <stdbool.h>
// stride = pixels per row in px; scale = make every pixel scale x scale big (pixel art)
bool png_write565(const char *path, const uint16_t *px, int w, int h, int stride, int scale);
bool png_next_name(const char *dir, const char *prefix, char *out, int len);
