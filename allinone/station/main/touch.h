// The touch screen in the Station programs: see touch.c. The setup (calibration) is in the Games program.
#pragma once
#include <stdbool.h>
#include "input.h"
bool touch_init(void);                 // call after lcd_init() and nvs_flash_init()
bool touch_read(int *x, int *y);       // true while pressed (screen pixels)
bool touch_ready(void);                // set up and switched on
void touch_reload(void);
input_event_t touch_gesture(void);     // EV_NONE, EV_TAP (at tap_x, tap_y) or EV_UP / DOWN / LEFT / RIGHT from sliding
extern int tap_x, tap_y;
void tap_clear(void);                  // this tap is used up
static inline bool tap_in(int x, int y, int w, int h) { return tap_x >= x && tap_x < x + w && tap_y >= y && tap_y < y + h; }
