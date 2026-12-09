// Start-up screen, start-up tune, factory reset (osparts.c)
#pragma once
#include <stdbool.h>
bool os_splash_wanted(void);     // Settings > Start-up screen is on, and this is a real power-on
void os_splash(void);            // logo + loading dots (+ the tune), ~2.6 s
void os_logo(int cx, int cy, int size, float brightness);
void os_factory_reset(void);     // erases every setting and save in the ESP (keeps the touch calibration)
