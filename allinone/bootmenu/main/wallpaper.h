// Home screen wallpapers (see wallpaper.c). The choice is saved and stays until you change it.
#pragma once
#include <stdint.h>
#include "gfx.h"
enum { WP_AURORA = 0, WP_WAVES, WP_SUNSET, WP_GALAXY, WP_CRYSTAL, WP_CLASSIC, WP_PHOTO, WP_STYLES };
void wp_load(void);
int wp_style(void);
const uint16_t *wp_get(int w, int h);                     // the wallpaper picture for this screen size
void wp_draw(void);                                       // put it on the screen (the whole framebuffer)
void wp_shade(int x, int y, int w, int h, int k256);      // darker glass over a part (k256: 256 = no change)
void wp_text_center(int cx, int y, const char *t, const font_t *f, uint16_t c);   // text with a shadow
void wp_picker(uint16_t accent);                          // Settings > Wallpaper
