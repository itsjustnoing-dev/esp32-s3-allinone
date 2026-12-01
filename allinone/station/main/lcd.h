#pragma once
#include <stdint.h>

// RGB888 -> RGB565, byte-swapped for the SPI wire format
#define RGB(r, g, b) ((uint16_t)(((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)) >> 8 | \
                                 ((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)) << 8))
#define HEX(c) RGB(((c) >> 16) & 0xFF, ((c) >> 8) & 0xFF, (c) & 0xFF)

void lcd_init(void);
uint16_t *lcd_framebuffer(void);          // 320x240 pixels, draw here
void lcd_flush(void);                     // send whole framebuffer
void lcd_flush_rows(int y0, int y1);      // send only rows y0..y1-1 (faster)
void lcd_set_target(uint16_t *buf);       // draw into another 320x240 buffer (NULL = back to the UI one)
void lcd_push(const uint16_t *buf);       // send any 320x240 buffer (used by the video player)

int lcd_width(void);
int lcd_height(void);
