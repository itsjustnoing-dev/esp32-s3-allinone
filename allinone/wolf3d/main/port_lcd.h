// the game's 256-color pictures on the screen (port_lcd.c)
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
void lcd_set_color(int i, uint8_t r, uint8_t g, uint8_t b);   // one of the 256 colors
void lcd_show_frame(const uint8_t *pixels, int pitch);        // a 320x200 picture (sent in the background)
void lcd_clear_black(void);
#ifdef __cplusplus
}
#endif
