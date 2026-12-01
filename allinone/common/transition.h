// Smooth animations between programs: the chip still restarts between apps, but it looks like one smooth move.
#pragma once
#include <stdint.h>
void trans_home(void);                                                   // leaving an app: it darkens, the "Home" card zooms in
void trans_launch(const char *name, uint32_t rgb, void (*glyph)(int cx, int cy));   // opening an app: its tile grows to the full screen
void trans_fade_in(void);                                                // show what's in the framebuffer with a fade-in
